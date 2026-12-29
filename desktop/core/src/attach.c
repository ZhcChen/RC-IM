/* 附件上传与下载（022 T032 核心部分）。规则、协议与线程约定见 attach.h。 */
#include "attach.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <winsock2.h> /* thread.h 经 net.h 要它先于 windows.h */
#include <windows.h>
#include <shlobj.h>
#include <knownfolders.h>
#else
#include <sys/time.h>
#endif

#include "db.h"
#include "fileio.h"
#include "imgcodec.h"
#include "json.h"
#include "log.h"
#include "send.h"
#include "thread.h"
#include "timeline.h"
#include "transfer.h"
#include "utf8.h"

#define TAG "attach"

static uint64_t g_threshold = CC_AT_MULTIPART_THRESHOLD;
void cc_at_test_threshold(uint64_t bytes) { g_threshold = bytes ? bytes : CC_AT_MULTIPART_THRESHOLD; }

/* ---------------------------------------------------------------- 数据 */

enum { UP_QUEUED, UP_RUNNING, UP_FAILED, UP_DONE };
enum { T_UP, T_DL, T_ABORT };

typedef struct {
    char *path, *name, *mime; /* mime 可为 NULL：不发 content_type / mime */
    char kind[8];
    uint64_t src_size;
    /* 以下只由工作线程在任务进行中读写（任务不在跑时后台线程可读） */
    bool prepared;
    char *up_path; /* 实际上传的文件：压缩出的临时文件或 path */
    bool tmp;
    uint64_t size;
    char sha[65];
    int w, h;
    char *key;
    bool uploaded;  /* 对象已在存储里（PUT / 合并完成或秒传），只差提交 */
    bool committed;
    char *mp_session; /* 分片会话（续传） */
    uint64_t mp_part;
    int mp_total;
    uint64_t st_size;  /* 准备时源文件的大小与修改时间：重发前核对，变了就重新准备 */
    int64_t st_mtime;
    bool renamed;      /* 压缩改过名字与 mime：name0 / mime0 是原来的（重新准备时恢复） */
    char *name0, *mime0;
    bool thumb;        /* 这是一张缩略图（签名带 purpose thumbnail） */
    bool thumb_done;   /* 缩略图已处理（已提交，或生成不了不带） */
    char *thumb_key;   /* 已提交的缩略图 key */
    int64_t dur_ms;    /* 语音 / 视频时长（T095，平台层 probe；0 不知道） */
    bool src_tmp;      /* path 是本模块取来的临时文件（贴纸原图，在账号临时目录）：释放时删 */
} at_file;

typedef struct {
    bool api;        /* true：来自接口 / 传输（fail、status…）；false：本地规则（reason） */
    int fail;
    long status;
    bool has_code;
    int64_t code;
    int net_err;
    char msg[512];
    bool server_msg;
    char stage[24];  /* sign / put / initiate / part / complete / commit / policy / prepare */
    char reason[32]; /* 本地规则：too_many_attachments / file_too_large / total_too_large / unreadable / empty_file */
    int64_t limit;
    int index;
} at_err;

typedef struct at_up {
    struct at_up *next;
    char room[CC_DB_ID_MAX + 1];
    char lid[CC_SEND_LOCAL_ID_LEN];
    cc_req req;
    uint64_t sess;
    char *text, *quote, *orig; /* orig：说明文字的译前原文 */
    bool original;
    at_file *f;
    size_t n;
    int state;
    int64_t sort_us;
    char *row; /* 时间线待发行 JSON（提交时生成；贴纸取到原图、语音重定类型时重建） */
    char *stk_pack, *stk_item, *stk_key; /* 贴纸（T034）：包、贴纸 ID 与原图对象键；普通附件为 NULL */
    cc_net_cancel *cancel;
    bool cancel_user, discard, dead;
    cc_req discard_req;
    /* 进度（mu） */
    uint64_t base, cur, total;
    cc_xfer_throttle th;
} at_up;

typedef struct at_dl {
    struct at_dl *next;
    cc_req req;
    uint64_t sess;
    char *room, *key, *name, *dest;
    uint64_t size;
    char *path; /* 选定的最终路径（工作线程写，mu） */
    cc_net_cancel *cancel;
    bool running, dead;
    bool bg; /* 自动下载（后台）：同时进行的不超过 CC_AT_BG_MAX，给上传与手动下载留线程 */
} at_dl;

typedef struct {
    char *room, *key, *path;
    bool save_as; /* 另存为的记录只给同一另存为路径用；下载目录的只给下载目录用 */
    char etag[128];
    uint64_t part_size; /* 记下时临时文件的大小与修改时间：续传前核对，被别的实例改过就不续传 */
    int64_t part_mtime;
} at_resume;

typedef struct at_task {
    struct at_task *next;
    int type;
    at_up *up;
    at_dl *dl;
    char **sessions; /* T_ABORT */
    size_t ns;
    uint64_t sess;
} at_task;

typedef struct {
    bool known;
    uint64_t sess;
    int64_t max_count;     /* < 0 不限 */
    int64_t max_total_mb;  /* <= 0 不限 */
    int64_t max_mb[4];     /* image video audio file；<= 0 不限 */
    bool has_mimes;        /* 有 mime_by_part_type */
    char *mimes[4];        /* "\n" 包起来的小写名单（"\nimage/png\nimage/jpeg\n"）；缺键为 NULL（该类型不收带 mime 的） */
    bool ao_enabled, ao_single, ao_text; /* audio_only（没给时为默认 true / true / false） */
} at_policy;

static void policy_clear(at_policy *p) {
    for (int i = 0; i < 4; i++) free(p->mimes[i]);
    memset(p, 0, sizeof *p);
}

struct cc_at {
    cc_at_host h;
    cc_mutex mu;
    cc_cond cv;
    at_up *ups;
    at_dl *dls;
    at_task *head, *tail;
    at_resume res[CC_AT_RESUME_MAX];
    size_t nres;
    cc_thread th[CC_AT_THREADS];
    int nth;
    int bg_running; /* 正在执行的后台下载数（mu） */
    bool stop;
    bool hold_send; /* 测试用：交接命令停住 */
    uint64_t gen;
    at_policy pol;
    /* 语音 / 视频元数据与视频缩略图（T095，cc_media_set_probe；创建后、第一次发送前设置，之后只读） */
    cc_media_probe_fn m_probe;
    cc_media_thumb_fn m_thumb;
    void *m_user;
};

static char *dupz(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static const char *const k_kinds[] = { "image", "video", "audio", "file" };

/* MB → 字节（饱和，不溢出） */
static uint64_t mb_bytes(int64_t mb) {
    if (mb <= 0) return 0;
    if ((uint64_t)mb > (UINT64_MAX >> 20)) return UINT64_MAX;
    return (uint64_t)mb << 20;
}
static int kind_index(const char *k) {
    for (int i = 0; i < 4; i++)
        if (!strcmp(k, k_kinds[i])) return i;
    return 3;
}

/* ---------------------------------------------------------------- 纯逻辑 */

static const struct { const char *ext, *mime; } k_mimes[] = {
    { "jpg", "image/jpeg" },  { "jpeg", "image/jpeg" }, { "png", "image/png" },   { "gif", "image/gif" },
    { "webp", "image/webp" }, { "heic", "image/heic" }, { "heif", "image/heif" }, { "bmp", "image/bmp" },
    { "tif", "image/tiff" },  { "tiff", "image/tiff" }, { "svg", "image/svg+xml" },
    { "mp4", "video/mp4" },   { "m4v", "video/mp4" },   { "mov", "video/quicktime" }, { "webm", "video/webm" },
    { "mkv", "video/x-matroska" }, { "avi", "video/x-msvideo" }, { "ogv", "video/ogg" },
    { "mp3", "audio/mpeg" },  { "m4a", "audio/mp4" },   { "aac", "audio/aac" },   { "wav", "audio/wav" },
    { "ogg", "audio/ogg" },   { "oga", "audio/ogg" },   { "flac", "audio/flac" },
    { "weba", "audio/webm" },
    { "pdf", "application/pdf" }, { "txt", "text/plain" }, { "csv", "text/csv" },
    { "doc", "application/msword" },
    { "docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document" },
    { "xls", "application/vnd.ms-excel" },
    { "xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet" },
    { "ppt", "application/vnd.ms-powerpoint" },
    { "pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation" },
    { "zip", "application/zip" }, { "rar", "application/vnd.rar" }, { "7z", "application/x-7z-compressed" },
    { "tar", "application/x-tar" }, { "gz", "application/gzip" },
};

const char *cc_at_mime_of(const char *filename) {
    const char *dot = filename ? strrchr(filename, '.') : NULL;
    const char *sep = filename ? strpbrk(dot ? dot : filename, "/\\") : NULL;
    if (!dot || sep || !dot[1] || strlen(dot + 1) > 8) return NULL;
    char ext[10];
    size_t i = 0;
    for (const char *p = dot + 1; *p && i < sizeof ext - 1; p++) ext[i++] = (char)tolower((unsigned char)*p);
    ext[i] = 0;
    for (size_t k = 0; k < sizeof k_mimes / sizeof k_mimes[0]; k++)
        if (!strcmp(ext, k_mimes[k].ext)) return k_mimes[k].mime;
    return NULL;
}

const char *cc_at_kind_of(const char *mime) {
    if (!mime) return "file";
    if (!strncmp(mime, "image/", 6)) return "image";
    if (!strncmp(mime, "video/", 6)) return "video";
    if (!strncmp(mime, "audio/", 6)) return "audio";
    return "file";
}

/* Windows 保留设备名：按第一个点之前的部分（去掉结尾空格）判断，不分大小写——CON、PRN、AUX、NUL、CONIN$、CONOUT$、
 * COM / LPT 后跟 0–9 或上标 ¹ ² ³（“CON.tar.gz”“con .txt”“COM¹.log” 都算） */
static bool reserved_name(const char *s) {
    size_t n = 0;
    while (s[n] && s[n] != '.') n++;
    while (n && s[n - 1] == ' ') n--;
    if (!n || n > 7) return false;
    char up[8];
    for (size_t i = 0; i < n; i++) up[i] = (char)toupper((unsigned char)s[i]);
    up[n] = 0;
    static const char *const names[] = { "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!strcmp(up, names[i])) return true;
    if (strncmp(up, "COM", 3) != 0 && strncmp(up, "LPT", 3) != 0) return false;
    if (n == 4) return up[3] >= '0' && up[3] <= '9';
    /* 上标 ¹ ² ³：UTF-8 C2 B9 / C2 B2 / C2 B3 */
    return n == 5 && (unsigned char)up[3] == 0xC2 &&
           ((unsigned char)up[4] == 0xB9 || (unsigned char)up[4] == 0xB2 || (unsigned char)up[4] == 0xB3);
}

void cc_at_safe_name(const char *name, const char *fallback, char *out, size_t cap) {
    if (!out || !cap) return;
    out[0] = 0;
    const char *s = name ? name : "";
    for (const char *p = s; *p; p++)
        if (*p == '/' || *p == '\\') s = p + 1; /* 只要最后一段 */
    char buf[1024];
    size_t k = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p && k < sizeof buf - 1; p++) {
        unsigned char ch = *p;
        if (ch < 0x20 || ch == 0x7F || strchr("<>:\"/\\|?*", ch)) ch = '_';
        buf[k++] = (char)ch;
    }
    buf[k] = 0;
    size_t len = 0, off = cc_utf8_trim_space(buf, k, &len);
    char *t = buf + off;
    t[len] = 0;
    while (len && (t[len - 1] == '.' || t[len - 1] == ' ')) t[--len] = 0;
    if (!len || !strcmp(t, ".") || !strcmp(t, "..")) {
        snprintf(out, cap, "%s", fallback ? fallback : "file");
        return;
    }
    const char *dot = strrchr(t, '.');
    size_t stem = dot && dot != t ? (size_t)(dot - t) : len;
    bool rsv = reserved_name(t);
    /* 最多 200 字节：截主名，保留扩展名（扩展名过长就整体截） */
    size_t ext = len - stem, lim = 200;
    if (ext > 32) {
        ext = 0;
        stem = len;
    }
    if (stem + ext > lim) {
        size_t keep = lim - ext;
        char tmp[256];
        size_t n = cc_utf8_safe_prefix((const uint8_t *)t, stem, keep, tmp);
        snprintf(out, cap, "%s%.*s%s", rsv ? "_" : "", (int)n, tmp, ext ? t + (len - ext) : "");
        return;
    }
    snprintf(out, cap, "%s%s", rsv ? "_" : "", t);
}

void cc_at_numbered(const char *name, int n, char *out, size_t cap) {
    if (n <= 0) {
        snprintf(out, cap, "%s", name);
        return;
    }
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name) snprintf(out, cap, "%s (%d)", name, n);
    else snprintf(out, cap, "%.*s (%d)%s", (int)(dot - name), name, n, dot);
}

/* ---------------------------------------------------------------- 系统下载目录 */

bool cc_at_system_download_dir(char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
#ifdef _WIN32
    PWSTR w = NULL;
    bool ok = false;
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_Downloads, 0, NULL, &w)) && w) {
        int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL);
        ok = n > 1;
    }
    CoTaskMemFree(w);
    return ok;
#else
    const char *home = getenv("HOME");
    if (!home || !*home) return false;
    int n = snprintf(out, cap, "%s/Downloads", home);
    return n > 0 && (size_t)n < cap;
#endif
}

/* ---------------------------------------------------------------- 时间 */

static int64_t wall_us(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t t = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (int64_t)(t / 10 - 11644473600000000ULL);
#else
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
#endif
}

static void iso_us(int64_t us, char out[40]) {
    int64_t secs = us / 1000000, frac = us % 1000000;
    int64_t days = secs / 86400, rem = secs % 86400;
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1;
    int64_t m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    snprintf(out, 40, "%04d-%02d-%02dT%02d:%02d:%02d.%06dZ", (int)y, (int)m, (int)d, (int)(rem / 3600),
             (int)(rem / 60 % 60), (int)(rem % 60), (int)frac);
}

/* ---------------------------------------------------------------- 释放 */

static void file_clear(at_file *f) {
    if (f->tmp && f->up_path) cc_path_remove(f->up_path);
    if (f->src_tmp && f->path) cc_path_remove(f->path);
    free(f->thumb_key);
    free(f->path);
    free(f->name);
    free(f->mime);
    free(f->up_path);
    free(f->key);
    free(f->mp_session);
    free(f->name0);
    free(f->mime0);
    memset(f, 0, sizeof *f);
}

static void up_free(at_up *u) {
    if (!u) return;
    for (size_t i = 0; i < u->n; i++) file_clear(&u->f[i]);
    free(u->f);
    free(u->text);
    free(u->quote);
    free(u->orig);
    free(u->row);
    free(u->stk_pack);
    free(u->stk_item);
    free(u->stk_key);
    cc_net_cancel_free(u->cancel);
    free(u);
}

static void dl_free(at_dl *d) {
    if (!d) return;
    free(d->room);
    free(d->key);
    free(d->name);
    free(d->dest);
    free(d->path);
    cc_net_cancel_free(d->cancel);
    free(d);
}

static void task_free(at_task *t) {
    if (!t) return;
    for (size_t i = 0; i < t->ns; i++) free(t->sessions[i]);
    free(t->sessions);
    free(t);
}

static void res_clear(at_resume *r) {
    free(r->room);
    free(r->key);
    free(r->path);
    memset(r, 0, sizeof *r);
}

/* 持 mu */
static void up_unlink_locked(cc_at *a, at_up *u) {
    for (at_up **pp = &a->ups; *pp; pp = &(*pp)->next)
        if (*pp == u) {
            *pp = u->next;
            return;
        }
}

static void dl_unlink_locked(cc_at *a, at_dl *d) {
    for (at_dl **pp = &a->dls; *pp; pp = &(*pp)->next)
        if (*pp == d) {
            *pp = d->next;
            return;
        }
}

/* ---------------------------------------------------------------- 工作线程 */

static void worker(void *p);

/* 持 mu：排一个任务，需要时起线程 */
static bool push_task_locked(cc_at *a, at_task *t) {
    if (a->stop) return false;
    if (a->tail) a->tail->next = t;
    else a->head = t;
    a->tail = t;
    /* 要做的（进行中 + 排队）多于线程时再起一个，最多 CC_AT_THREADS 个 */
    int work = 0;
    for (at_up *u = a->ups; u; u = u->next) work += u->state == UP_RUNNING;
    for (at_dl *d = a->dls; d; d = d->next) work += d->running;
    for (at_task *q = a->head; q; q = q->next) work++;
    if (a->nth < CC_AT_THREADS && work > a->nth) {
        if (cc_thread_start(&a->th[a->nth], worker, a) == 0) a->nth++;
        else cc_log(CC_LOG_ERROR, TAG, "thread start failed");
    }
    cc_cond_broadcast(&a->cv);
    return a->nth > 0;
}

static bool queue_up_locked(cc_at *a, at_up *u) {
    at_task *t = calloc(1, sizeof *t);
    if (!t) return false;
    t->type = T_UP;
    t->up = u;
    if (!push_task_locked(a, t)) {
        free(t);
        return false;
    }
    return true;
}

/* 中止分片会话（用户取消 / 丢弃）：交给工作线程发请求；sessions 所有权转入 */
static void queue_abort_locked(cc_at *a, char **sessions, size_t n, uint64_t sess) {
    if (!n) {
        free(sessions);
        return;
    }
    at_task *t = calloc(1, sizeof *t);
    if (t) {
        t->type = T_ABORT;
        t->sessions = sessions;
        t->ns = n;
        t->sess = sess;
        if (push_task_locked(a, t)) return;
        t->sessions = NULL;
        t->ns = 0;
        free(t);
    }
    for (size_t i = 0; i < n; i++) free(sessions[i]);
    free(sessions);
}

/* 收集并清掉没完成文件的分片会话（持 mu 或任务不在跑） */
static char **take_sessions(at_up *u, size_t *n) {
    *n = 0;
    char **v = u->n ? calloc(u->n, sizeof *v) : NULL;
    for (size_t i = 0; v && i < u->n; i++) {
        at_file *f = &u->f[i];
        if (f->mp_session && !f->committed) {
            v[(*n)++] = f->mp_session;
            f->mp_session = NULL;
            f->mp_part = 0;
            f->mp_total = 0;
        }
    }
    return v;
}

/* ---------------------------------------------------------------- 事件 */

static void err_from_api(at_err *e, const cc_api_result *r, const char *stage) {
    memset(e, 0, sizeof *e);
    e->api = true;
    e->fail = r->fail;
    e->status = r->status;
    e->has_code = r->has_code;
    e->code = r->code;
    e->net_err = r->net_err;
    e->server_msg = r->server_message;
    snprintf(e->msg, sizeof e->msg, "%s", r->message);
    snprintf(e->stage, sizeof e->stage, "%s", stage);
}

static int fail_of_xfer(int rc, long status) {
    switch (rc) {
    case CC_ERR_ABORTED: return CC_FAIL_CANCELLED;
    case CC_ERR_TIMEOUT: return CC_FAIL_TIMEOUT;
    case CC_ERR_NETWORK: return CC_FAIL_OFFLINE;
    default: break;
    }
    if (status == 401) return CC_FAIL_UNAUTHORIZED;
    if (status == 403) return CC_FAIL_FORBIDDEN;
    if (status == 404) return CC_FAIL_NOT_FOUND;
    if (status >= 500) return CC_FAIL_SERVER;
    return CC_FAIL_UNKNOWN;
}

static void err_from_xfer(at_err *e, int rc, const cc_xfer_result *r, const char *stage) {
    memset(e, 0, sizeof *e);
    e->api = true;
    e->fail = fail_of_xfer(rc, r ? r->status : 0);
    e->status = r ? r->status : 0;
    e->net_err = rc;
    snprintf(e->msg, sizeof e->msg, "%s", r && r->error[0] ? r->error : "传输失败");
    snprintf(e->stage, sizeof e->stage, "%s", stage);
}

static void err_local(at_err *e, const char *reason, int64_t limit, int index, int net_err, const char *msg) {
    memset(e, 0, sizeof *e);
    e->fail = CC_FAIL_UNKNOWN;
    e->net_err = net_err;
    e->limit = limit;
    e->index = index;
    snprintf(e->reason, sizeof e->reason, "%s", reason);
    snprintf(e->msg, sizeof e->msg, "%s", msg);
    snprintf(e->stage, sizeof e->stage, "prepare");
}

static void w_err_fields(cj_writer *w, const at_err *e) {
    cj_w_key(w, "fail");
    cj_w_int(w, e->fail);
    cj_w_key(w, "kind");
    cj_w_str(w, cc_api_fail_name(e->fail));
    cj_w_key(w, "status");
    cj_w_int(w, e->status);
    cj_w_key(w, "code");
    if (e->has_code) cj_w_int(w, e->code);
    else cj_w_null(w);
    cj_w_key(w, "server_message");
    cj_w_str(w, e->server_msg && e->msg[0] ? e->msg : NULL);
    cj_w_key(w, "stage");
    cj_w_str(w, e->stage);
    if (e->reason[0]) {
        cj_w_key(w, "reason");
        cj_w_str(w, e->reason);
        cj_w_key(w, "limit");
        cj_w_int(w, e->limit);
        cj_w_key(w, "file_index");
        cj_w_int(w, e->index);
    }
}

/* CC_EV_FAILED：payload 同 CC_FAIL_*，另带 stage 与（本地规则时）reason / limit / file_index */
static void emit_err_ex(cc_at *a, cc_req req, const at_err *e, const char *extra_key, const char *extra_val, bool bg) {
    if (!req) return;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    w_err_fields(&w, e);
    if (extra_key) {
        cj_w_key(&w, extra_key);
        cj_w_str(&w, extra_val);
    }
    if (bg) { /* 后台（自动）下载：不是用户发起的，界面不据此提示 */
        cj_w_key(&w, "bg");
        cj_w_bool(&w, true);
    }
    cj_w_obj_end(&w);
    int32_t ec = e->has_code && e->code != 0 && e->code >= INT32_MIN && e->code <= INT32_MAX ? (int32_t)e->code
                 : e->net_err ? e->net_err : (int32_t)e->status;
    a->h.emit(a->h.ctx, CC_EV_FAILED, req, ec, dupz(e->msg), cj_w_finish(&w, NULL));
}

static void emit_err(cc_at *a, cc_req req, const at_err *e, const char *extra_key, const char *extra_val) {
    emit_err_ex(a, req, e, extra_key, extra_val, false);
}

/* CC_EV_SEND_STATE（同发送管线的形状，另带 "upload":true） */
static void emit_state(cc_at *a, const char *room, const char *lid, int code, const char *state, const at_err *e) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "local_id");
    cj_w_str(&w, lid);
    cj_w_key(&w, "state");
    cj_w_str(&w, state);
    cj_w_key(&w, "message_id");
    cj_w_null(&w);
    cj_w_key(&w, "upload");
    cj_w_bool(&w, true);
    if (e) {
        cj_w_key(&w, "fail");
        cj_w_int(&w, e->fail);
        cj_w_key(&w, "status");
        cj_w_int(&w, e->status);
        cj_w_key(&w, "error");
        cj_w_str(&w, e->msg);
        if (e->reason[0]) {
            cj_w_key(&w, "reason");
            cj_w_str(&w, e->reason);
        }
    }
    cj_w_obj_end(&w);
    a->h.emit(a->h.ctx, CC_EV_SEND_STATE, 0, code, dupz(lid), cj_w_finish(&w, NULL));
}

static void emit_progress(cc_at *a, uint32_t kind, cc_req req, const char *room, const char *id_key, const char *id,
                          uint64_t done, uint64_t total) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, id_key);
    cj_w_str(&w, id);
    cj_w_key(&w, "done");
    cj_w_int(&w, (int64_t)done);
    cj_w_key(&w, "total");
    cj_w_int(&w, (int64_t)total);
    cj_w_obj_end(&w);
    a->h.emit(a->h.ctx, kind, req, 0, NULL, cj_w_finish(&w, NULL));
}

static void rows_changed(cc_at *a, const char *room, const char *lid, uint64_t sess) {
    if (!a->h.enqueue(a->h.ctx, CC_AT_CMD_ROWS, 0, room, lid, sess))
        cc_log(CC_LOG_ERROR, TAG, "rows: enqueue failed");
}

/* ---------------------------------------------------------------- 接口调用 */

typedef struct {
    cc_at *a;
    at_up *u;
    uint64_t sess;
} up_ctx;

/* 会话已变：按取消失败，不发请求（旧任务不能带新账号的令牌） */
static int stale(cc_api_result *r) {
    memset(r, 0, sizeof *r);
    r->fail = CC_FAIL_CANCELLED;
    r->net_err = CC_ERR_ABORTED;
    snprintf(r->message, sizeof r->message, "会话已变化");
    return -1;
}

/* 带令牌的请求：任务所属会话 sess 与当前会话前后都核对（host call 只核对调用期间有没有变） */
static int call_json(cc_at *a, uint64_t sess, const char *method, const char *path, const char *body,
                     const cc_api_kv *q, size_t nq, cc_net_cancel *cancel, cc_api_result *r) {
    if (!sess || a->h.session(a->h.ctx, NULL) != sess) return stale(r);
    cc_api_req rq;
    memset(&rq, 0, sizeof rq);
    rq.method = method;
    rq.path = path;
    rq.json = body;
    rq.query = q;
    rq.nquery = nq;
    rq.cancel = cancel;
    int rc = a->h.call(a->h.ctx, &rq, r);
    if (a->h.session(a->h.ctx, NULL) != sess) {
        cc_api_result_free(r);
        return stale(r);
    }
    return rc;
}

static const char *jstr(const cj_val *o, const char *k) { return cj_get_str(cj_obj_get(o, k)); }

/* 上传前预检用的策略（每个会话取一次；取不到不预检，交给服务端） */
static void policy_load(cc_at *a, uint64_t sess, cc_net_cancel *cancel) {
    cc_mutex_lock(&a->mu);
    bool have = a->pol.known && a->pol.sess == sess;
    cc_mutex_unlock(&a->mu);
    if (have) return;
    cc_api_result r;
    int rc = call_json(a, sess, "GET", "/system/upload-policy", NULL, NULL, 0, cancel, &r);
    at_policy p;
    memset(&p, 0, sizeof p);
    if (rc == 0 && cj_is_obj(r.payload)) {
        const cj_val *v = r.payload;
        const cj_val *mc = cj_obj_get(v, "max_attachments_per_message"), *mt = cj_obj_get(v, "max_total_size_mb");
        const cj_val *by = cj_obj_get(v, "max_size_mb_by_part_type");
        p.known = true;
        p.sess = sess;
        p.max_count = cj_is_int(mc) ? cj_get_sint(mc) : -1;
        p.max_total_mb = cj_is_int(mt) ? cj_get_sint(mt) : 0;
        for (int i = 0; i < 4; i++) {
            const cj_val *x = cj_obj_get(by, k_kinds[i]);
            p.max_mb[i] = cj_is_int(x) ? cj_get_sint(x) : 0;
        }
        const cj_val *mb = cj_obj_get(v, "mime_by_part_type");
        bool ok = true;
        if (cj_is_obj(mb)) {
            p.has_mimes = true;
            for (int i = 0; i < 4 && ok; i++) {
                const cj_val *arr = cj_obj_get(mb, k_kinds[i]);
                if (!cj_is_arr(arr)) continue;
                size_t len = 2, n = cj_arr_size(arr);
                for (size_t k = 0; k < n; k++) {
                    const char *m = cj_get_str(cj_arr_get(arr, k));
                    if (m) len += strlen(m) + 1;
                }
                char *s = malloc(len);
                if (!s) {
                    ok = false;
                    break;
                }
                size_t o = 0;
                s[o++] = '\n';
                for (size_t k = 0; k < n; k++) {
                    const char *m = cj_get_str(cj_arr_get(arr, k));
                    if (!m) continue;
                    while (*m == ' ' || *m == '\t') m++; /* 服务端 trim 后比较 */
                    size_t ml = strlen(m);
                    while (ml && (m[ml - 1] == ' ' || m[ml - 1] == '\t')) ml--;
                    for (size_t j = 0; j < ml; j++) s[o++] = (char)tolower((unsigned char)m[j]);
                    s[o++] = '\n';
                }
                s[o] = 0;
                p.mimes[i] = s;
            }
        }
        const cj_val *ao = cj_obj_get(v, "audio_only");
        const cj_val *ae = cj_obj_get(ao, "enabled"), *af = cj_obj_get(ao, "force_single_attachment"),
                     *at = cj_obj_get(ao, "allow_text");
        p.ao_enabled = cj_is_bool(ae) ? cj_get_bool(ae) : true;
        p.ao_single = cj_is_bool(af) ? cj_get_bool(af) : true;
        p.ao_text = cj_is_bool(at) ? cj_get_bool(at) : false;
        cc_mutex_lock(&a->mu);
        if (ok && a->h.session(a->h.ctx, NULL) == sess) {
            policy_clear(&a->pol);
            a->pol = p;
            memset(&p, 0, sizeof p);
        }
        cc_mutex_unlock(&a->mu);
        policy_clear(&p);
    }
    cc_api_result_free(&r);
}

/* 持 mu：mime 是否在该类型名单里（没有名单不限） */
static bool mime_allowed_locked(const at_policy *p, const char *kind, const char *mime) {
    if (!p->has_mimes || !mime || !*mime) return true;
    const char *list = p->mimes[kind_index(kind)];
    if (!list) return false;
    char key[200];
    size_t n = strlen(mime);
    if (n + 3 > sizeof key) return false;
    key[0] = '\n';
    for (size_t i = 0; i < n; i++) key[i + 1] = (char)tolower((unsigned char)mime[i]);
    key[n + 1] = '\n';
    key[n + 2] = 0;
    return strstr(list, key) != NULL;
}

/* 语音能否按 audio 发（策略没取到按默认值）：只有它一个附件、没有正文 */
static bool audio_ok(const at_policy *p, size_t count, bool text) {
    bool known = p && p->known;
    bool en = known ? p->ao_enabled : true, single = known ? p->ao_single : true, txt = known ? p->ao_text : false;
    if (!en) return true;
    return (!single || count == 1) && (txt || !text);
}

/* 签名 / 初始化的公共请求体 */
static char *sign_body(const at_file *f, bool with_purpose) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "part_type");
    cj_w_str(&w, f->kind);
    if (with_purpose) {
        cj_w_key(&w, "purpose");
        cj_w_str(&w, f->thumb ? "thumbnail" : "attachment");
    }
    cj_w_key(&w, "filename");
    cj_w_str(&w, f->name);
    if (f->mime) {
        cj_w_key(&w, "content_type");
        cj_w_str(&w, f->mime);
    }
    cj_w_key(&w, "file_size");
    cj_w_int(&w, (int64_t)f->size);
    cj_w_key(&w, "hash_value");
    cj_w_str(&w, f->sha);
    cj_w_key(&w, "hash_alg");
    cj_w_int(&w, 2);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

/* ---- 进度 ---- */
static void up_progress(void *ctx, uint64_t done, uint64_t total) {
    (void)total;
    up_ctx *x = (up_ctx *)ctx;
    cc_at *a = x->a;
    at_up *u = x->u;
    cc_mutex_lock(&a->mu);
    if (done > u->cur) u->cur = done;
    uint64_t all = u->base + u->cur, tot = u->total, out = 0;
    bool report = !u->dead && cc_xfer_throttle_next(&u->th, all, tot, cc_now_ms(), &out);
    /* 持锁推：作废（kill_all_locked 持同一把锁置 dead）之后不会再有进度 */
    if (report && out < tot) emit_progress(a, CC_EV_UPLOAD_PROGRESS, u->req, u->room, "local_id", u->lid, out, tot);
    cc_mutex_unlock(&a->mu);
}

/* 一个文件传完：计入 base（完成时的最后一次进度由 up_run 结尾统一报） */
static void up_file_done(cc_at *a, at_up *u, uint64_t size) {
    cc_mutex_lock(&a->mu);
    u->base += size;
    u->cur = 0;
    cc_mutex_unlock(&a->mu);
}

/* ---- 准备：压缩、哈希 ---- */
/* 这个文件准备过的结果作废（源文件变了）：临时文件、哈希、已上传的对象与分片会话都不再用（会话交给 sessions 去中止） */
static void unprepare(at_file *f, char ***sessions, size_t *ns) {
    if (f->renamed) { /* 压缩时改的名字与 mime 恢复：这次可能不压缩（复核二轮 4） */
        free(f->name);
        free(f->mime);
        f->name = f->name0;
        f->mime = f->mime0;
        f->name0 = f->mime0 = NULL;
        f->renamed = false;
    }
    f->w = f->h = 0;
    f->dur_ms = 0;
    if (f->tmp && f->up_path) cc_path_remove(f->up_path);
    free(f->up_path);
    f->up_path = NULL;
    f->tmp = false;
    free(f->key);
    f->key = NULL;
    if (f->mp_session) {
        char **v = realloc(*sessions, (*ns + 1) * sizeof *v);
        if (v) {
            *sessions = v;
            v[(*ns)++] = f->mp_session;
        } else {
            free(f->mp_session);
        }
        f->mp_session = NULL;
    }
    f->mp_part = 0;
    f->mp_total = 0;
    f->uploaded = false;
    f->prepared = false;
    f->sha[0] = 0;
    f->size = 0;
    free(f->thumb_key); /* 缩略图也按新文件重新生成 */
    f->thumb_key = NULL;
    f->thumb_done = false;
}

/* 会被压缩的图片（压缩前不知道最后多大：预检不看它的大小，同 iOS 按压缩后的判断） */
static bool will_compress(const at_up *u, const at_file *f) {
    return !u->original && !strcmp(f->kind, "image") && f->mime && strcmp(f->mime, "image/gif") != 0 &&
           strcmp(f->mime, "image/svg+xml") != 0;
}

/* 0 准备好；-1 失败（e）；1 已取消 */
static int prepare_file(cc_at *a, at_up *u, size_t i, at_err *e) {
    at_file *f = &u->f[i];
    if (f->prepared) return 0;
    if (f->up_path) { /* 上次准备到一半失败：留下的临时文件先清掉 */
        if (f->tmp) cc_path_remove(f->up_path);
        free(f->up_path);
        f->up_path = NULL;
        f->tmp = false;
    }
    uint64_t st_size = 0;
    int64_t st_mtime = 0;
    if (cc_path_stat(f->path, &st_size, &st_mtime) != 0) { /* 提交后文件被删、移走或换成了目录 */
        err_local(e, "file_missing", 0, (int)i, CC_ERR_IO, "文件不存在");
        return -1;
    }
    if (cc_net_cancel_fired(u->cancel)) return 1;
    char tmpd[1024];
    bool compressible = will_compress(u, f);
    if (compressible && a->h.tmp_dir && a->h.tmp_dir(a->h.ctx, tmpd, sizeof tmpd) && cc_path_mkdirs(tmpd) == 0) {
        char dst[1200];
        snprintf(dst, sizeof dst, "%s/%s-%u.img", tmpd, u->lid, (unsigned)i);
        cc_imgc_result ir;
        int rc = cc_imgc_compress_file(f->path, dst, CC_IMGC_MAX_EDGE, CC_IMGC_JPEG_QUALITY, &ir);
        if (rc == CC_IMGC_NOMEM) {
            err_local(e, "nomem", 0, (int)i, CC_ERR_NOMEM, "内存不足");
            return -1;
        }
        if (cc_net_cancel_fired(u->cancel)) { /* 压缩不可中断：前后各查一次 */
            if (rc == 0 && ir.compressed) cc_path_remove(dst);
            return 1;
        }
        f->w = ir.width;
        f->h = ir.height;
        if (rc == 0 && ir.compressed) {
            f->up_path = dupz(dst);
            if (!f->up_path) {
                cc_path_remove(dst);
                err_local(e, "nomem", 0, (int)i, CC_ERR_NOMEM, "内存不足");
                return -1;
            }
            f->tmp = true;
            /* 名字与 mime 跟着新格式走（同 iOS：改成 .jpg / .png） */
            const char *ext = ir.png ? ".png" : ".jpg";
            const char *dot = strrchr(f->name, '.');
            size_t stem = dot && dot != f->name ? (size_t)(dot - f->name) : strlen(f->name);
            char *nn = malloc(stem + 5);
            char *nm = dupz(ir.png ? "image/png" : "image/jpeg");
            if (!nn || !nm) {
                free(nn);
                free(nm);
                err_local(e, "nomem", 0, (int)i, CC_ERR_NOMEM, "内存不足");
                return -1;
            }
            memcpy(nn, f->name, stem);
            memcpy(nn + stem, ext, 5);
            if (!f->renamed) { /* 记下原来的（重新准备时恢复） */
                f->name0 = f->name;
                f->mime0 = f->mime;
                f->renamed = true;
            } else {
                free(f->name);
                free(f->mime);
            }
            f->name = nn;
            f->mime = nm;
        }
    } else if ((!strcmp(f->kind, "video") || !strcmp(f->kind, "audio")) && a->m_probe) { /* T095：时长与视频宽高 */
        cc_media_info mi = { -1, 0, 0 };
        if (a->m_probe(a->m_user, f->path, &mi) == 0) {
            f->dur_ms = mi.duration_ms > 0 ? mi.duration_ms : 0;
            if (!strcmp(f->kind, "video") && mi.width > 0 && mi.height > 0) {
                f->w = mi.width;
                f->h = mi.height;
            }
        }
    } else if (!strcmp(f->kind, "image")) {
        cc_imgc_info inf;
        if (cc_imgc_probe(f->path, &inf) == CC_IMGC_OK) {
            f->w = inf.width;
            f->h = inf.height;
        }
    }
    if (!f->up_path) {
        f->up_path = dupz(f->path);
        if (!f->up_path) {
            err_local(e, "nomem", 0, (int)i, CC_ERR_NOMEM, "内存不足");
            return -1;
        }
    }
    uint64_t size = 0;
    int rc = cc_xfer_file_sha256_c(f->up_path, u->cancel, f->sha, &size);
    if (rc == CC_ERR_ABORTED) return 1;
    if (rc != 0) {
        err_local(e, "unreadable", 0, (int)i, rc, "文件读取失败");
        return -1;
    }
    if (!size) {
        err_local(e, "empty_file", 0, (int)i, CC_ERR_INVALID, "文件是空的");
        return -1;
    }
    f->size = size;
    f->st_size = st_size;
    f->st_mtime = st_mtime;
    f->src_size = st_size;
    f->prepared = true;
    return 0;
}

/* 重发前：准备过、还没提交的文件，源文件大小或修改时间变了就作废重来（不然会把新旧内容拼起来、哈希却是旧的） */
static void recheck_sources(cc_at *a, at_up *u, uint64_t sess) {
    char **ss = NULL;
    size_t ns = 0;
    for (size_t i = 0; i < u->n; i++) {
        at_file *f = &u->f[i];
        if (!f->prepared || f->committed) continue;
        uint64_t sz = 0;
        int64_t mt = 0;
        if (cc_path_stat(f->path, &sz, &mt) == 0 && sz == f->st_size && mt == f->st_mtime) continue;
        cc_log(CC_LOG_INFO, TAG, "source changed or gone, re-prepare file %zu", i);
        unprepare(f, &ss, &ns);
    }
    if (!ns) {
        free(ss);
        return;
    }
    cc_mutex_lock(&a->mu);
    queue_abort_locked(a, ss, ns, sess);
    cc_mutex_unlock(&a->mu);
}

/* ---- 单次 PUT ---- */
static int read_whole(const char *path, uint64_t size, char **out) {
    *out = NULL;
    if (size > (uint64_t)SIZE_MAX / 2) return CC_ERR_TOO_BIG;
    char *data = NULL;
    size_t n = 0;
    int rc = cc_file_read_all(path, (size_t)size, &data, &n);
    if (rc != 0) return rc;
    if (n != size) {
        free(data);
        return CC_ERR_IO;
    }
    *out = data;
    return 0;
}

static int upload_direct(up_ctx *x, at_file *f, at_err *e) {
    cc_at *a = x->a;
    at_up *u = x->u;
    char path[256];
    snprintf(path, sizeof path, "/rooms/%s/messages/attachments/signature", u->room);
    char *data = NULL;
    for (int attempt = 0; attempt < 2; attempt++) { /* 签名过期（403）重新申请一次 */
        char *body = sign_body(f, true);
        if (!body) {
            free(data);
            err_local(e, "nomem", 0, 0, CC_ERR_NOMEM, "内存不足");
            return -1;
        }
        cc_api_result r;
        int rc = call_json(a, x->sess, "POST", path, body, NULL, 0, u->cancel, &r);
        free(body);
        if (rc != 0) {
            err_from_api(e, &r, "sign");
            cc_api_result_free(&r);
            free(data);
            return -1;
        }
        const char *key = jstr(r.payload, "key");
        const cj_val *sv = cj_obj_get(r.payload, "signature");
        if (!key || !*key) {
            cc_api_result_free(&r);
            free(data);
            err_local(e, "bad_response", 0, 0, CC_ERR_PROTOCOL, "签名响应缺 key");
            e->api = true;
            e->fail = CC_FAIL_DECODING;
            return -1;
        }
        free(f->key);
        f->key = dupz(key);
        if (!sv || cj_is_null(sv)) { /* 秒传：对象已在 */
            cc_api_result_free(&r);
            free(data);
            return f->key ? 0 : -1;
        }
        cc_xfer_sig sig;
        rc = cc_xfer_sig_parse(sv, &sig);
        cc_api_result_free(&r);
        if (rc != 0) {
            free(data);
            err_local(e, "bad_response", 0, 0, rc, "签名不合法");
            e->api = true;
            e->fail = CC_FAIL_DECODING;
            return -1;
        }
        if (!data && (rc = read_whole(f->up_path, f->size, &data)) != 0) {
            cc_xfer_sig_free(&sig);
            err_local(e, "unreadable", 0, 0, rc, "文件读取失败");
            return -1;
        }
        cc_xfer_put_job job;
        memset(&job, 0, sizeof job);
        job.sig = &sig;
        job.content_type = f->mime;
        job.data = data;
        job.len = (size_t)f->size;
        job.cancel = u->cancel;
        job.progress = up_progress;
        job.progress_ctx = x;
        cc_xfer_result xr;
        rc = cc_xfer_put(a->h.net, &job, &xr);
        cc_xfer_sig_free(&sig);
        if (rc == 0) {
            free(data);
            return 0;
        }
        if (rc == CC_ERR_EXPIRED && attempt == 0) continue;
        err_from_xfer(e, rc, &xr, "put");
        free(data);
        return -1;
    }
    free(data);
    return -1;
}

/* ---- 分片 ---- */
typedef struct {
    up_ctx *x;
    at_file *f;
} mp_ctx;

static int api_status_rc(int rc, const cc_api_result *r) {
    if (rc == 0) return 0;
    if (r->net_err) return r->net_err;
    return r->status > 0 ? (int)r->status : CC_ERR_PROTOCOL;
}

static int mp_sign(void *ctx, int part, cc_net_cancel *cancel, cc_xfer_sig *out) {
    mp_ctx *m = (mp_ctx *)ctx;
    char path[256], body[64];
    snprintf(path, sizeof path, "/uploads/multipart/sessions/%s/parts/signature", m->f->mp_session);
    snprintf(body, sizeof body, "{\"part_number\":%d}", part);
    cc_api_result r;
    int rc = call_json(m->x->a, m->x->sess, "POST", path, body, NULL, 0, cancel, &r);
    int out_rc = api_status_rc(rc, &r);
    if (rc == 0) out_rc = cc_xfer_sig_parse(cj_obj_get(r.payload, "signature"), out) == 0 ? 0 : CC_ERR_PROTOCOL;
    cc_api_result_free(&r);
    return out_rc;
}

static int mp_commit_part(void *ctx, int part, const char *etag) {
    mp_ctx *m = (mp_ctx *)ctx;
    char path[256];
    snprintf(path, sizeof path, "/uploads/multipart/sessions/%s/parts/commit", m->f->mp_session);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "part_number");
    cj_w_int(&w, part);
    cj_w_key(&w, "etag");
    cj_w_str(&w, etag);
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    if (!body) return CC_ERR_NOMEM;
    cc_api_result r;
    int rc = call_json(m->x->a, m->x->sess, "POST", path, body, NULL, 0, m->x->u->cancel, &r);
    free(body);
    int out = api_status_rc(rc, &r);
    cc_api_result_free(&r);
    return out;
}

static int mp_complete(void *ctx, const cc_xfer_part *parts, int n, cc_net_cancel *cancel) {
    mp_ctx *m = (mp_ctx *)ctx;
    char path[256];
    snprintf(path, sizeof path, "/uploads/multipart/sessions/%s/complete", m->f->mp_session);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "parts");
    cj_w_arr_begin(&w);
    for (int i = 0; i < n; i++) {
        cj_w_obj_begin(&w);
        cj_w_key(&w, "part_number");
        cj_w_int(&w, parts[i].part);
        cj_w_key(&w, "etag");
        cj_w_str(&w, parts[i].etag);
        cj_w_obj_end(&w);
    }
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    if (!body) return CC_ERR_NOMEM;
    cc_api_result r;
    int rc = call_json(m->x->a, m->x->sess, "POST", path, body, NULL, 0, cancel, &r);
    free(body);
    int out = api_status_rc(rc, &r);
    cc_api_result_free(&r);
    return out;
}

/* 会话查询：status（0 进行中 / 1 完成 / 2 中止）、计划与已传分片（etags 长度 total，调用方释放） */
static int mp_query(cc_at *a, uint64_t sess, const char *sid, cc_net_cancel *cancel, int *status, uint64_t *part_size,
                    int *total, char ***etags) {
    char path[256];
    snprintf(path, sizeof path, "/uploads/multipart/sessions/%s", sid);
    cc_api_result r;
    int rc = call_json(a, sess, "GET", path, NULL, NULL, 0, cancel, &r);
    if (rc != 0) {
        int out = api_status_rc(rc, &r);
        cc_api_result_free(&r);
        return out;
    }
    const cj_val *s = cj_obj_get(r.payload, "session");
    const cj_val *st = cj_obj_get(s, "status"), *ps = cj_obj_get(s, "part_size"), *tp = cj_obj_get(s, "total_parts");
    if (!cj_is_int(st) || !cj_is_int(ps) || !cj_is_int(tp)) {
        cc_api_result_free(&r);
        return CC_ERR_PROTOCOL;
    }
    *status = (int)cj_get_sint(st);
    *part_size = (uint64_t)cj_get_sint(ps);
    *total = (int)cj_get_sint(tp);
    if (etags) {
        *etags = NULL;
        if (*total > 0 && *total <= 10000) {
            char **v = calloc((size_t)*total, sizeof *v);
            const cj_val *up = cj_obj_get(s, "uploaded_parts");
            for (size_t i = 0; v && cj_is_obj(up) && i < cj_obj_size(up); i++) {
                const char *k = cj_get_str(cj_obj_key_at(up, i));
                const char *et = cj_get_str(cj_obj_val_at(up, i));
                long n = k ? strtol(k, NULL, 10) : 0;
                if (n >= 1 && n <= *total && et && *et) v[n - 1] = dupz(et);
            }
            *etags = v;
        }
    }
    cc_api_result_free(&r);
    return 0;
}

static int mp_done(void *ctx, cc_net_cancel *cancel, bool *done) {
    mp_ctx *m = (mp_ctx *)ctx;
    int st = 0, total = 0;
    uint64_t ps = 0;
    int rc = mp_query(m->x->a, m->x->sess, m->f->mp_session, cancel, &st, &ps, &total, NULL);
    if (rc == 0) *done = st == 1;
    return rc;
}

static void free_etags(char **v, int n) {
    for (int i = 0; v && i < n; i++) free(v[i]);
    free(v);
}

static int upload_multipart(up_ctx *x, at_file *f, at_err *e) {
    cc_at *a = x->a;
    at_up *u = x->u;
    char **etags = NULL;
    /* 续传：上次的会话还在进行中且计划一致就接着传；已完成直接用；否则重新开始 */
    if (f->mp_session) {
        int st = 0, total = 0;
        uint64_t ps = 0;
        int rc = mp_query(a, x->sess, f->mp_session, u->cancel, &st, &ps, &total, &etags);
        if (rc == CC_ERR_ABORTED || cc_net_cancel_fired(u->cancel)) {
            free_etags(etags, total);
            err_from_xfer(e, CC_ERR_ABORTED, NULL, "resume");
            return -1;
        }
        if (rc == 0 && st == 1 && f->key) {
            free_etags(etags, total);
            return 0;
        }
        if (rc != 0 || st != 0 || ps != f->mp_part || total != f->mp_total) {
            free_etags(etags, total);
            etags = NULL;
            free(f->mp_session);
            f->mp_session = NULL;
        }
    }
    if (!f->mp_session) {
        char path[256];
        snprintf(path, sizeof path, "/rooms/%s/messages/attachments/multipart/initiate", u->room);
        char *body = sign_body(f, false);
        if (!body) {
            err_local(e, "nomem", 0, 0, CC_ERR_NOMEM, "内存不足");
            return -1;
        }
        cc_api_result r;
        int rc = call_json(a, x->sess, "POST", path, body, NULL, 0, u->cancel, &r);
        free(body);
        if (rc != 0) {
            err_from_api(e, &r, "initiate");
            cc_api_result_free(&r);
            return -1;
        }
        const char *key = jstr(r.payload, "key"), *sid = jstr(r.payload, "session_id");
        const cj_val *ps = cj_obj_get(r.payload, "part_size"), *tp = cj_obj_get(r.payload, "total_parts");
        if (!key || !*key) {
            cc_api_result_free(&r);
            err_local(e, "bad_response", 0, 0, CC_ERR_PROTOCOL, "初始化响应缺 key");
            e->api = true;
            e->fail = CC_FAIL_DECODING;
            return -1;
        }
        free(f->key);
        f->key = dupz(key);
        if (!sid) { /* 秒传 */
            cc_api_result_free(&r);
            return f->key ? 0 : -1;
        }
        f->mp_session = dupz(sid);
        f->mp_part = cj_is_int(ps) ? (uint64_t)cj_get_sint(ps) : 0;
        f->mp_total = cj_is_int(tp) ? (int)cj_get_sint(tp) : 0;
        cc_api_result_free(&r);
        if (!f->mp_session || !f->key) {
            err_local(e, "nomem", 0, 0, CC_ERR_NOMEM, "内存不足");
            return -1;
        }
    }
    if (!f->mp_part || f->mp_part > CC_AT_PART_MAX) {
        free_etags(etags, f->mp_total);
        err_local(e, "bad_plan", (int64_t)f->mp_part, 0, CC_ERR_PROTOCOL, "分片计划不合法");
        e->api = true;
        e->fail = CC_FAIL_DECODING;
        e->reason[0] = 0;
        return -1;
    }
    mp_ctx m = { x, f };
    cc_xfer_mp_ops ops = { &m, mp_sign, mp_commit_part, mp_complete, mp_done };
    cc_xfer_mp_job job;
    memset(&job, 0, sizeof job);
    job.path = f->up_path;
    job.file_size = f->size;
    job.part_size = f->mp_part;
    job.total_parts = f->mp_total;
    job.done_etags = (const char *const *)etags;
    job.cancel = u->cancel;
    job.progress = up_progress;
    job.progress_ctx = x;
    cc_xfer_result xr;
    int rc = cc_xfer_multipart(a->h.net, &job, &ops, &xr);
    free_etags(etags, f->mp_total);
    if (rc == 0) return 0;
    err_from_xfer(e, rc, &xr, "part");
    if (rc == CC_ERR_INVALID) { /* 计划不合法：会话没用了 */
        free(f->mp_session);
        f->mp_session = NULL;
    }
    return -1;
}

static int commit_file(up_ctx *x, at_file *f, at_err *e) {
    char path[256];
    snprintf(path, sizeof path, "/rooms/%s/messages/attachments/commit", x->u->room);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "key");
    cj_w_str(&w, f->key);
    cj_w_key(&w, "hash_value");
    cj_w_str(&w, f->sha);
    cj_w_key(&w, "hash_alg");
    cj_w_int(&w, 2);
    cj_w_key(&w, "file_size");
    cj_w_int(&w, (int64_t)f->size);
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    if (!body) {
        err_local(e, "nomem", 0, 0, CC_ERR_NOMEM, "内存不足");
        return -1;
    }
    cc_api_result r;
    int rc = call_json(x->a, x->sess, "POST", path, body, NULL, 0, x->u->cancel, &r);
    free(body);
    if (rc != 0) err_from_api(e, &r, "commit");
    cc_api_result_free(&r);
    return rc == 0 ? 0 : -1;
}

/* 预检（策略取到时）：数量、单个大小、总大小。pre 为 true 时是准备之前：还没压缩的图片不计大小 */
static bool policy_check(cc_at *a, at_up *u, uint64_t sess, bool pre, at_err *e) {
    cc_mutex_lock(&a->mu);
    at_policy p = a->pol;
    cc_mutex_unlock(&a->mu);
    if (!p.known || p.sess != sess) return true;
    if (p.max_count >= 0 && (int64_t)u->n > p.max_count) {
        err_local(e, "too_many_attachments", p.max_count, -1, CC_ERR_TOO_BIG, "附件太多");
        return false;
    }
    cc_mutex_lock(&a->mu);
    int bad = -1;
    if (a->pol.known && a->pol.sess == sess)
        for (size_t i = 0; i < u->n && bad < 0; i++)
            if (!mime_allowed_locked(&a->pol, u->f[i].kind, u->f[i].mime)) bad = (int)i;
    cc_mutex_unlock(&a->mu);
    if (bad >= 0) {
        err_local(e, "mime_not_allowed", 0, bad, CC_ERR_INVALID, "不支持的文件类型");
        return false;
    }
    uint64_t total = 0;
    for (size_t i = 0; i < u->n; i++) {
        const at_file *f = &u->f[i];
        if (pre && !f->prepared && will_compress(u, f)) continue;
        uint64_t sz = f->prepared ? f->size : f->src_size;
        int64_t mb = p.max_mb[kind_index(f->kind)];
        if (mb > 0 && sz > mb_bytes(mb)) {
            err_local(e, "file_too_large", mb, (int)i, CC_ERR_TOO_BIG, "文件太大");
            return false;
        }
        total += sz;
    }
    if (p.max_total_mb > 0 && total > mb_bytes(p.max_total_mb)) {
        err_local(e, "total_too_large", p.max_total_mb, -1, CC_ERR_TOO_BIG, "附件总大小超出限制");
        return false;
    }
    return true;
}

static char *build_row(const at_up *u, const cc_session_info *me);

/* 策略取到后重新定语音的类型（提交时策略可能还没取到）；变了就重建待发行 */
static void reclassify(cc_at *a, at_up *u, uint64_t sess) {
    cc_mutex_lock(&a->mu);
    bool aok = audio_ok(a->pol.known && a->pol.sess == sess ? &a->pol : NULL, u->n, u->text != NULL);
    cc_mutex_unlock(&a->mu);
    bool changed = false;
    for (size_t i = 0; i < u->n; i++) {
        at_file *f = &u->f[i];
        if (f->prepared || f->uploaded) continue;
        const char *mime = cc_at_mime_of(f->name);
        if (strcmp(cc_at_kind_of(mime), "audio") != 0) continue;
        const char *kind = aok ? "audio" : "file";
        const char *want = aok ? mime : NULL;
        if (!strcmp(f->kind, kind) && ((!want && !f->mime) || (want && f->mime && !strcmp(want, f->mime)))) continue;
        char *nm = want ? dupz(want) : NULL;
        if (want && !nm) continue;
        snprintf(f->kind, sizeof f->kind, "%s", kind);
        free(f->mime);
        f->mime = nm;
        changed = true;
    }
    if (!changed) return;
    cc_session_info me;
    memset(&me, 0, sizeof me);
    if (a->h.session(a->h.ctx, &me) != sess) return;
    char *row = build_row(u, &me);
    if (!row) return;
    cc_mutex_lock(&a->mu);
    free(u->row);
    u->row = row;
    cc_mutex_unlock(&a->mu);
    rows_changed(a, u->room, u->lid, sess);
}

/* 缩略图：生成（480 / 0.7 JPEG）→ 签名（purpose thumbnail）→ PUT → 提交。0 成功或不带缩略图，-1 失败（e） */
static int upload_thumb(up_ctx *x, at_file *f, size_t index, at_err *e) {
    cc_at *a = x->a;
    at_up *u = x->u;
    f->thumb_done = true;
    if (!a->h.thumbs || a->h.thumbs(a->h.ctx) != 1) return 0;
    char tmpd[1024];
    if (!a->h.tmp_dir || !a->h.tmp_dir(a->h.ctx, tmpd, sizeof tmpd) || cc_path_mkdirs(tmpd) != 0) return 0;
    char dst[1200];
    snprintf(dst, sizeof dst, "%s/%s-%u.thumb.jpg", tmpd, u->lid, (unsigned)index);
    uint64_t size = 0;
    bool video = !strcmp(f->kind, "video");
    int rc = video ? (a->m_thumb && a->m_thumb(a->m_user, f->path, dst, &size) == 0 ? 0 : -1) /* T095 视频首帧 */
                   : cc_imgc_thumbnail_file(f->path, dst, &size);
    if (rc == CC_IMGC_NOMEM && !video) {
        f->thumb_done = false;
        err_local(e, "nomem", 0, (int)index, CC_ERR_NOMEM, "内存不足");
        return -1;
    }
    if (rc == 0 && video) { /* 平台回调说成功也要核对：文件在、非空、不超缩略图上限（图片路径 cc_imgc_thumbnail_file 已自检） */
        uint64_t vsz = 0;
        int64_t vmt = 0;
        if (cc_path_stat(dst, &vsz, &vmt) != 0 || vsz == 0 || vsz > CC_IMGC_THUMB_MAX_BYTES) {
            cc_log(CC_LOG_WARN, TAG, "video thumbnail rejected: size=%llu", (unsigned long long)vsz);
            rc = -1;
        } else {
            size = vsz; /* 以磁盘上的大小为准，不信回调填的 */
        }
    }
    if (rc != 0) {
        cc_path_remove(dst); /* 生成不了：不带缩略图 */
        return 0;
    }
    at_file t;
    memset(&t, 0, sizeof t);
    t.thumb = true;
    snprintf(t.kind, sizeof t.kind, "image");
    t.path = dst;
    t.up_path = dst;
    t.name = (char *)"thumbnail.jpg";
    t.mime = (char *)"image/jpeg";
    t.size = size;
    uint64_t hs = 0;
    rc = cc_xfer_file_sha256(dst, t.sha, &hs);
    if (rc == 0 && hs == size) {
        rc = upload_direct(x, &t, e);
        if (rc == 0) rc = commit_file(x, &t, e);
    } else {
        err_local(e, "unreadable", 0, (int)index, rc ? rc : CC_ERR_IO, "缩略图读取失败");
        rc = -1;
    }
    cc_path_remove(dst);
    cc_mutex_lock(&a->mu);
    u->cur = 0; /* 缩略图的字节不算进进度 */
    cc_mutex_unlock(&a->mu);
    if (rc != 0) {
        free(t.key);
        f->thumb_done = false;
        snprintf(e->stage, sizeof e->stage, "thumbnail");
        return -1;
    }
    free(f->thumb_key);
    f->thumb_key = t.key;
    return 0;
}

/* 文件头认图片格式（贴纸原图）：PNG / GIF / WebP / JPEG。认不出返回 false */
static bool sniff_image(const char *path, const char **ext, const char **mime) {
    cc_file *fp = NULL;
    uint8_t b[12];
    memset(b, 0, sizeof b);
    uint64_t size = 0;
    if (cc_file_open_read(path, &fp) != 0) return false;
    bool ok = cc_file_size(fp, &size) == 0 && size >= sizeof b && cc_file_read_at(fp, 0, b, sizeof b) == 0;
    cc_file_close(fp);
    if (!ok) return false;
    if (!memcmp(b, "\x89PNG\r\n\x1a\n", 8)) {
        *ext = "png";
        *mime = "image/png";
    } else if (!memcmp(b, "GIF87a", 6) || !memcmp(b, "GIF89a", 6)) {
        *ext = "gif";
        *mime = "image/gif";
    } else if (!memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WEBP", 4)) {
        *ext = "webp";
        *mime = "image/webp";
    } else if (b[0] == 0xff && b[1] == 0xd8 && b[2] == 0xff) {
        *ext = "jpg";
        *mime = "image/jpeg";
    } else {
        return false;
    }
    return true;
}

/* 贴纸：原图不在（首发，或重启后临时目录已清）就取一次（磁盘缓存 7 天 → 签名 → 下载，经 host.sticker_fetch），
 * 按文件头定名字与 mime 并重建待发行。原样上传（不压缩），字节与原图一致。0 好了；-1 失败（e）；1 已取消 */
static int sticker_prepare(cc_at *a, at_up *u, uint64_t sess, at_err *e) {
    if (!u->stk_key) return 0;
    at_file *f = &u->f[0];
    if (f->committed) return 0; /* 已提交（交接前被取消后重发）：不再需要原图 */
    uint64_t sz = 0;
    int64_t mt = 0;
    /* 取过了（重发）：不再下载，但仍要识别格式——上次可能在取到之后、识别之前被取消，name / mime 还是占位值。
     * 源文件内容核对交给 recheck_sources */
    bool have = cc_path_stat(f->path, &sz, &mt) == 0 && sz > 0;
    if (!have) {
        char tmpd[1024];
        if (!a->h.sticker_fetch || !a->h.tmp_dir || !a->h.tmp_dir(a->h.ctx, tmpd, sizeof tmpd) ||
            cc_path_mkdirs(tmpd) != 0) {
            err_local(e, "sticker_fetch", 0, 0, CC_ERR_IO, "贴纸原图暂时取不到");
            return -1;
        }
        f->prepared = false; /* 原图换了：之前算的哈希、上传都作废 */
        int32_t code = 0;
        int st = a->h.sticker_fetch(a->h.ctx, u->stk_pack, u->stk_key, u->cancel, f->path, &code);
        if (st == CC_IMAGE_CANCELLED || cc_net_cancel_fired(u->cancel)) return 1;
        if (st == CC_IMAGE_NOT_FOUND) {
            err_local(e, "sticker_not_found", 0, 0, CC_ERR_REJECTED, "贴纸原图不存在或无权访问");
            return -1;
        }
        if (st != CC_IMAGE_OK) {
            err_local(e, "sticker_fetch", 0, 0, code ? code : CC_ERR_IO, "贴纸原图下载失败");
            return -1;
        }
    }
    const char *ext = NULL, *mime = NULL;
    if (!sniff_image(f->path, &ext, &mime) || cc_path_stat(f->path, &sz, &mt) != 0) {
        cc_path_remove(f->path);
        err_local(e, "sticker_format", 0, 0, CC_ERR_FORMAT, "贴纸原图格式不认识");
        return -1;
    }
    char nm[32];
    snprintf(nm, sizeof nm, "sticker.%s", ext);
    if (!strcmp(f->name, nm) && f->mime && !strcmp(f->mime, mime) && f->src_size == sz) return 0;
    char *nn = dupz(nm), *nmime = dupz(mime);
    if (!nn || !nmime) {
        free(nn);
        free(nmime);
        err_local(e, "nomem", 0, 0, CC_ERR_NOMEM, "内存不足");
        return -1;
    }
    free(f->name);
    free(f->mime);
    f->name = nn;
    f->mime = nmime;
    f->src_size = sz;
    cc_session_info me;
    memset(&me, 0, sizeof me);
    if (a->h.session(a->h.ctx, &me) != sess) return 1;
    char *row = build_row(u, &me);
    if (row) {
        cc_mutex_lock(&a->mu);
        free(u->row);
        u->row = row;
        cc_mutex_unlock(&a->mu);
        rows_changed(a, u->room, u->lid, sess);
    }
    return 0;
}

/* 整个上传：0 成功，-1 失败（e），1 已取消 */
static int up_run(cc_at *a, at_up *u, uint64_t sess, at_err *e) {
    up_ctx x = { a, u, sess };
    int mode = a->h.send_mode ? a->h.send_mode(a->h.ctx) : CC_SEND_OK;
    if (mode == CC_SEND_DENY_E2EE) { /* 加密运行模式：桌面端不能加密附件，明文文件一个也不传 */
        err_local(e, "e2ee_unsupported", 0, -1, CC_ERR_INVALID, "当前为端到端加密模式，桌面端暂不支持发送附件");
        return -1;
    }
    if (mode != CC_SEND_OK) {
        err_local(e, "runtime_unknown", 0, -1, CC_ERR_INVALID, "还不知道消息运行模式（可能要求加密），附件暂不上传，请稍后重发");
        return -1;
    }
    policy_load(a, sess, u->cancel);
    if (cc_net_cancel_fired(u->cancel)) return 1;
    int sp = sticker_prepare(a, u, sess, e);
    if (sp) return sp;
    recheck_sources(a, u, sess);
    reclassify(a, u, sess);
    if (!policy_check(a, u, sess, true, e)) return -1;
    for (size_t i = 0; i < u->n; i++) {
        if (cc_net_cancel_fired(u->cancel)) return 1;
        int prc = prepare_file(a, u, i, e);
        if (prc == 1 || (prc != 0 && cc_net_cancel_fired(u->cancel))) return 1;
        if (prc != 0) {
            e->index = (int)i;
            return -1;
        }
    }
    if (!policy_check(a, u, sess, false, e)) return -1; /* 压缩后的大小 */
    uint64_t total = 0, base = 0;
    for (size_t i = 0; i < u->n; i++) {
        total += u->f[i].size;
        if (u->f[i].committed) base += u->f[i].size;
    }
    cc_mutex_lock(&a->mu);
    u->total = total;
    u->base = base;
    u->cur = 0;
    cc_xfer_throttle_init(&u->th, CC_AT_PROGRESS_MS);
    cc_mutex_unlock(&a->mu);
    for (size_t i = 0; i < u->n; i++) {
        at_file *f = &u->f[i];
        if (f->committed) continue;
        if (cc_net_cancel_fired(u->cancel)) return 1;
        bool thumbable = !strcmp(f->kind, "image") || (!strcmp(f->kind, "video") && a->m_thumb);
        if (!f->thumb_done && thumbable && upload_thumb(&x, f, i, e) != 0) {
            if (cc_net_cancel_fired(u->cancel) || (e->api && e->fail == CC_FAIL_CANCELLED)) return 1;
            e->index = (int)i;
            return -1;
        }
        if (cc_net_cancel_fired(u->cancel)) return 1;
        int rc = f->uploaded ? 0 : f->size > g_threshold ? upload_multipart(&x, f, e) : upload_direct(&x, f, e);
        if (rc == 0) {
            f->uploaded = true;
            free(f->mp_session); /* 已合并的会话不再需要（也不再中止） */
            f->mp_session = NULL;
            rc = commit_file(&x, f, e);
        }
        if (rc != 0) {
            if (cc_net_cancel_fired(u->cancel) || (e->api && e->fail == CC_FAIL_CANCELLED)) return 1;
            e->index = (int)i;
            return -1;
        }
        f->committed = true;
        up_file_done(a, u, f->size);
    }
    cc_mutex_lock(&a->mu);
    if (!u->dead) emit_progress(a, CC_EV_UPLOAD_PROGRESS, u->req, u->room, "local_id", u->lid, total, total);
    cc_mutex_unlock(&a->mu);
    return 0;
}

/* 丢弃收尾：原请求（还没结束时）以取消结束，行转 discarded，丢弃请求回 DONE */
static void emit_discarded(cc_at *a, cc_req req, cc_req dreq, const char *room, const char *lid) {
    if (req) {
        at_err c;
        err_from_xfer(&c, CC_ERR_ABORTED, NULL, "cancel");
        snprintf(c.msg, sizeof c.msg, "已取消");
        emit_err(a, req, &c, NULL, NULL);
    }
    emit_state(a, room, lid, CC_SEND_DISCARDED, "discarded", NULL);
    if (!dreq) return;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "local_id");
    cj_w_str(&w, lid);
    cj_w_key(&w, "state");
    cj_w_str(&w, "discarded");
    cj_w_key(&w, "message_id");
    cj_w_null(&w);
    cj_w_obj_end(&w);
    a->h.emit(a->h.ctx, CC_EV_DONE, dreq, 0, NULL, cj_w_finish(&w, NULL));
}

/* 作废（换账号、退出、销毁）的上传：请求以取消结束，和下载一致 */
static void emit_killed(cc_at *a, cc_req req) {
    if (req) a->h.fail_local(a->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "已取消");
}

static void run_up_task(cc_at *a, at_up *u, uint64_t sess) {
    at_err e;
    memset(&e, 0, sizeof e);
    int rc = up_run(a, u, sess, &e);
    cc_mutex_lock(&a->mu);
    /* 会话变了但 reset 还没执行到：同样按作废处理，不发旧账号的状态与行（与下载一致） */
    bool dead = u->dead || a->h.session(a->h.ctx, NULL) != sess;
    if (dead) {
        cc_req kreq = u->req, kd = u->discard ? u->discard_req : 0;
        up_unlink_locked(a, u);
        cc_mutex_unlock(&a->mu);
        up_free(u);
        emit_killed(a, kreq);
        emit_killed(a, kd); /* 先被丢弃、随后作废：丢弃请求也要有终态 */
        return;
    }
    char room[CC_DB_ID_MAX + 1], lid[CC_SEND_LOCAL_ID_LEN];
    snprintf(room, sizeof room, "%s", u->room);
    snprintf(lid, sizeof lid, "%s", u->lid);
    cc_req req = u->req;
    if (u->discard) {
        cc_req dreq = u->discard_req;
        up_unlink_locked(a, u);
        size_t ns = 0;
        char **ss = take_sessions(u, &ns);
        queue_abort_locked(a, ss, ns, sess);
        cc_mutex_unlock(&a->mu);
        emit_discarded(a, req, dreq, room, lid);
        rows_changed(a, room, lid, sess);
        up_free(u);
        return;
    }
    if (rc == 0) {
        /* 持锁交接：解锁后 u 可能被 reset 释放，失败分支不能再碰它（锁序 a->mu → 核心队列锁） */
        bool queued = a->h.enqueue(a->h.ctx, CC_AT_CMD_SEND, req, room, lid, sess);
        u->state = queued ? UP_DONE : UP_FAILED;
        cc_mutex_unlock(&a->mu);
        if (!queued) {
            err_local(&e, "nomem", 0, -1, CC_ERR_NOMEM, "内存不足");
            emit_state(a, room, lid, CC_DELIVERY_FAILED, "failed", &e);
            emit_err(a, req, &e, NULL, NULL);
            rows_changed(a, room, lid, sess);
        }
        return;
    }
    u->state = UP_FAILED;
    if (rc == 1) { /* 用户取消（cc_cancel）：中止服务端分片会话，重发时从头来 */
        size_t ns = 0;
        char **ss = u->cancel_user ? take_sessions(u, &ns) : NULL;
        if (ss) queue_abort_locked(a, ss, ns, sess);
        err_from_xfer(&e, CC_ERR_ABORTED, NULL, "cancel");
        snprintf(e.msg, sizeof e.msg, "已取消");
    }
    cc_mutex_unlock(&a->mu);
    emit_state(a, room, lid, CC_DELIVERY_FAILED, "failed", &e);
    emit_err(a, req, &e, NULL, NULL);
    rows_changed(a, room, lid, sess);
}

/* ---- 中止分片会话 ---- */
static void run_abort_task(cc_at *a, at_task *t) {
    for (size_t i = 0; i < t->ns; i++) {
        if (a->h.session(a->h.ctx, NULL) != t->sess) break; /* 换了账号：令牌已不是那个账号的 */
        char path[256];
        snprintf(path, sizeof path, "/uploads/multipart/sessions/%s/abort", t->sessions[i]);
        cc_api_result r;
        if (call_json(a, t->sess, "POST", path, NULL, NULL, 0, NULL, &r) != 0)
            cc_log(CC_LOG_WARN, TAG, "abort multipart failed status=%ld", r.status);
        cc_api_result_free(&r);
    }
}

/* ---------------------------------------------------------------- 下载 */

static void dl_progress(void *ctx, uint64_t done, uint64_t total) {
    void **p = (void **)ctx;
    cc_at *a = (cc_at *)p[0];
    at_dl *d = (at_dl *)p[1];
    if (total && done >= total) return; /* 完成由 DONE 表示 */
    cc_mutex_lock(&a->mu);
    if (!d->dead) emit_progress(a, CC_EV_DOWNLOAD_PROGRESS, d->req, d->room, "key", d->key, done, total);
    cc_mutex_unlock(&a->mu);
}

/* 持 mu：路径是否被别的进行中的下载或续传记录占用 */
static bool path_taken_locked(cc_at *a, const at_dl *self, const char *path) {
    for (at_dl *d = a->dls; d; d = d->next)
        if (d != self && !d->dead && d->path && !strcmp(d->path, path)) return true;
    for (size_t i = 0; i < a->nres; i++)
        if (a->res[i].path && !strcmp(a->res[i].path, path)) return true;
    return false;
}

static void part_of(const char *path, char *out, size_t cap) { snprintf(out, cap, "%s%s", path, CC_AT_PART_SUFFIX); }

/* 临时文件是不是没人要的崩溃残留：本进程没人占用（调用方已核对），且 CC_AT_PART_STALE_S 秒没写过
 * （别的实例正在写的不碰） */
static bool part_stale(const char *part) {
    uint64_t sz = 0;
    int64_t mt = 0;
    if (cc_path_stat(part, &sz, &mt) != 0) return false;
    int64_t now_ns = (int64_t)time(NULL) * 1000000000LL;
    return now_ns - mt > (int64_t)CC_AT_PART_STALE_S * 1000000000LL;
}

/* 下载目录 + 安全文件名：从第 start 个序号起找一个空位并占下（d->path）。磁盘检查在锁外，占位在锁内。 */
static int claim_free_name(cc_at *a, at_dl *d, int start) {
    char dir[1024];
    if (!a->h.download_dir || !a->h.download_dir(a->h.ctx, dir, sizeof dir)) return CC_ERR_IO;
    if (cc_path_mkdirs(dir) != 0) return CC_ERR_IO;
    const char *base = d->name && *d->name ? d->name : d->key;
    char safe[256];
    cc_at_safe_name(base, "file", safe, sizeof safe);
    /* 用本机分隔符：最终路径原样交给界面（显示所在位置等） */
#ifdef _WIN32
    const char *sep = "\\";
#else
    const char *sep = "/";
#endif
    size_t dl = strlen(dir);
    if (dl && (dir[dl - 1] == '/' || dir[dl - 1] == '\\')) sep = "";
    for (int n = start; n < 1000; n++) {
        char cand[300], full[1400], part[1430];
        cc_at_numbered(safe, n, cand, sizeof cand);
        snprintf(full, sizeof full, "%s%s%s", dir, sep, cand);
        part_of(full, part, sizeof part);
        /* 锁外看磁盘：目标已存在不用；我们的临时文件在、又不是残留（别的实例在写）也不用 */
        if (cc_path_exists(full) || (cc_path_exists(part) && !part_stale(part))) continue;
        char *mine = dupz(full);
        if (!mine) return CC_ERR_NOMEM;
        cc_mutex_lock(&a->mu);
        bool taken = path_taken_locked(a, d, full);
        if (!taken) {
            free(d->path);
            d->path = mine;
            mine = NULL;
        }
        cc_mutex_unlock(&a->mu);
        free(mine);
        if (!taken) return 0;
    }
    return CC_ERR_IO;
}

/* 选目标路径：记得的续传记录优先（另存为与下载目录分开记）；另存为原样；否则下载目录 + 安全文件名 + 序号 */
static int pick_path(cc_at *a, at_dl *d, char *etag, size_t ecap) {
    etag[0] = 0;
    bool save_as = d->dest != NULL;
    cc_mutex_lock(&a->mu);
    for (size_t i = 0; i < a->nres; i++) {
        at_resume *r = &a->res[i];
        if (strcmp(r->room, d->room) != 0 || strcmp(r->key, d->key) != 0 || r->save_as != save_as) continue;
        if (save_as && strcmp(d->dest, r->path) != 0) continue;
        d->path = r->path;
        r->path = NULL;
        snprintf(etag, ecap, "%s", r->etag);
        uint64_t psz = r->part_size;
        int64_t pmt = r->part_mtime;
        res_clear(r);
        a->res[i] = a->res[--a->nres];
        memset(&a->res[a->nres], 0, sizeof a->res[0]);
        cc_mutex_unlock(&a->mu);
        /* 锁外核对：临时文件被别的实例当残留复用（大小或修改时间变了）就不能拼接续传 */
        char part[1430];
        part_of(d->path, part, sizeof part);
        uint64_t sz = 0;
        int64_t mt = 0;
        int src = cc_path_stat(part, &sz, &mt);
        if (src == 0 && sz == psz && mt / 1000000000 == pmt / 1000000000) return 0; /* 按秒比（各文件系统精度不同） */
        etag[0] = 0;
        if (src != 0 || save_as) return 0; /* 不在了：原路径从头下；另存为：用户选的路径，从头下 */
        cc_log(CC_LOG_WARN, TAG, "resume part changed by someone else, pick another name");
        free(d->path);
        d->path = NULL;
        return claim_free_name(a, d, 0); /* 别人正在用：换名字，不碰它 */
    }
    cc_mutex_unlock(&a->mu);
    if (save_as) {
        d->path = dupz(d->dest);
        return d->path ? 0 : CC_ERR_NOMEM;
    }
    return claim_free_name(a, d, 0);
}

/* 持 mu：记下可续传的下载；满了挤掉最早的，它的临时文件路径经 *evict 交给调用方在锁外删 */
static void remember_locked(cc_at *a, at_dl *d, const char *etag, uint64_t psz, int64_t pmt, char **evict) {
    *evict = NULL;
    if (!d->path) return;
    if (a->nres == CC_AT_RESUME_MAX) {
        *evict = a->res[0].path;
        a->res[0].path = NULL;
        res_clear(&a->res[0]);
        memmove(&a->res[0], &a->res[1], (a->nres - 1) * sizeof a->res[0]);
        a->nres--;
        memset(&a->res[a->nres], 0, sizeof a->res[0]);
    }
    at_resume *r = &a->res[a->nres];
    r->room = dupz(d->room);
    r->key = dupz(d->key);
    r->save_as = d->dest != NULL;
    r->path = d->path;
    d->path = NULL;
    snprintf(r->etag, sizeof r->etag, "%s", etag ? etag : "");
    r->part_size = psz;
    r->part_mtime = pmt;
    if (!r->room || !r->key) {
        res_clear(r);
        return;
    }
    a->nres++;
}

static void remove_part(const char *path) {
    if (!path) return;
    char part[1430];
    part_of(path, part, sizeof part);
    cc_path_remove(part);
}

/* 下完、校验过，但目标名在改名前被别的进程占了（exclusive 改名返回 CC_ERR_BUSY）：换下一个空位再改名 */
static int rename_to_free(cc_at *a, at_dl *d) {
    char part[1430];
    part_of(d->path, part, sizeof part);
    for (int n = 1; n < 1000;) {
        int rc = claim_free_name(a, d, n);
        if (rc != 0) break;
        rc = cc_path_rename_noreplace(part, d->path);
        if (rc == 0) return 0;
        if (rc != CC_ERR_BUSY) break;
        n++; /* 又被抢了：再往后找 */
    }
    cc_path_remove(part); /* d->path 已换成新候选，临时文件不会再被找到：现在删 */
    return CC_ERR_IO;
}

/* 目标文件所在目录可能在排队或换下载地址期间被清掉（清理缓存、手动删除）：开始写之前补建 */
static int ensure_parent_dir(const char *path) {
    char dir[1430];
    snprintf(dir, sizeof dir, "%s", path);
    char *sl = strrchr(dir, '/');
    char *bs = strrchr(dir, '\\');
    if (bs && (!sl || bs > sl)) sl = bs;
    if (!sl || sl == dir) return 0;
    *sl = 0;
    return cc_path_mkdirs(dir);
}

static void run_dl_task(cc_at *a, at_dl *d, uint64_t sess) {
    char etag[128];
    at_err e;
    memset(&e, 0, sizeof e);
    int out = -1; /* 0 成功，-1 失败（e），1 取消 */
    int rc = pick_path(a, d, etag, sizeof etag);
    if (rc != 0) err_local(&e, "dest_unavailable", 0, -1, rc, "下载目录不可用");
    for (int refresh = 0; rc == 0 && refresh <= CC_AT_URL_REFRESH; refresh++) {
        if (cc_net_cancel_fired(d->cancel)) {
            out = 1;
            break;
        }
        char path[256], exp[16];
        snprintf(path, sizeof path, "/rooms/%s/messages/attachments/download", d->room);
        snprintf(exp, sizeof exp, "%d", CC_AT_DOWNLOAD_EXPIRES);
        cc_api_kv q[2] = { { "key", d->key }, { "expires_in_seconds", exp } };
        cc_api_result r;
        int crc = call_json(a, sess, "GET", path, NULL, q, 2, d->cancel, &r);
        const char *url = crc == 0 ? jstr(r.payload, "download_url") : NULL;
        if (!url || !*url) {
            if (crc == 0) {
                err_local(&e, "bad_response", 0, -1, CC_ERR_PROTOCOL, "缺 download_url");
                e.api = true;
                e.fail = CC_FAIL_DECODING;
                e.reason[0] = 0;
            } else {
                err_from_api(&e, &r, "url");
                if (r.fail == CC_FAIL_CANCELLED) out = 1;
            }
            cc_api_result_free(&r);
            break;
        }
        cc_xfer_dl_job job;
        memset(&job, 0, sizeof job);
        job.url = url;
        job.dest_path = d->path;
        job.part_suffix = CC_AT_PART_SUFFIX;
        job.exclusive = d->dest == NULL; /* 下载目录：不覆盖别人刚建的同名文件；另存为：用户选的，覆盖 */
        job.expected_size = d->size;
        /* 声明了大小就把它当上限：自动下载按声明大小过的上限闸门，服务端/CDN 不能再回一个更大的响应体把磁盘写满
         * （原先没设上限，到下载完才比对大小，那时已经写完了）；大小未知（0）时无从设限。 */
        job.max_size = d->size;
        job.resume_tag = etag[0] ? etag : NULL;
        job.cancel = d->cancel;
        void *pc[2] = { a, d };
        job.progress = dl_progress;
        job.progress_ctx = pc;
        cc_xfer_result xr;
        memset(&xr, 0, sizeof xr);
        int xrc = ensure_parent_dir(d->path) != 0 ? CC_ERR_IO : cc_xfer_download(a->h.net, &job, &xr);
        cc_api_result_free(&r);
        if (xr.etag[0]) snprintf(etag, sizeof etag, "%s", xr.etag);
        if (xrc == CC_ERR_BUSY && !d->dest) xrc = rename_to_free(a, d);
        if (xrc == 0) {
            out = 0;
            break;
        }
        if (xrc == CC_ERR_ABORTED) {
            out = 1;
            break;
        }
        err_from_xfer(&e, xrc, &xr, "download");
        if (xrc != CC_ERR_EXPIRED) break;
    }
    char *drop = NULL, *evict = NULL;
    uint64_t psz = 0;
    int64_t pmt = 0;
    if (out == -1 && d->path) { /* 失败：记下临时文件现在的样子（锁外），续传前核对 */
        char part[1430];
        part_of(d->path, part, sizeof part);
        if (cc_path_stat(part, &psz, &pmt) != 0) psz = 0, pmt = 0;
    }
    cc_mutex_lock(&a->mu);
    /* 会话变了但还没被标记（reset 还没执行到）：同样按作废处理，不推 DONE、不留临时文件 */
    bool dead = d->dead || a->h.session(a->h.ctx, NULL) != sess;
    d->dead = true; /* 之后不再推进度 */
    dl_unlink_locked(a, d);
    bool landed = dead && out == 0; /* 已改名到最终路径才发现作废：文件删掉，与以取消结束一致 */
    if (out == 1 || dead) {
        drop = d->path;
        d->path = NULL;
    } else if (out == -1) {
        remember_locked(a, d, etag, psz, pmt, &evict);
    }
    cc_mutex_unlock(&a->mu);
    if (landed && drop) cc_path_remove(drop);
    remove_part(drop); /* 文件 IO 一律在锁外 */
    remove_part(evict);
    free(drop);
    free(evict);
    if (dead) { /* 换账号、退出、核心销毁：以取消结束 */
        a->h.fail_local(a->h.ctx, d->req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "已取消");
    } else if (out == 0) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "room_id");
        cj_w_str(&w, d->room);
        cj_w_key(&w, "key");
        cj_w_str(&w, d->key);
        cj_w_key(&w, "path");
        cj_w_str(&w, d->path);
        cj_w_obj_end(&w);
        a->h.emit(a->h.ctx, CC_EV_DONE, d->req, 0, NULL, cj_w_finish(&w, NULL));
    } else if (out == 1) {
        a->h.fail_local(a->h.ctx, d->req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "已取消");
    } else {
        emit_err_ex(a, d->req, &e, NULL, NULL, d->bg);
    }
    dl_free(d);
}

/* ---------------------------------------------------------------- 线程主循环 */

/* 取队列里第一个能跑的任务（mu 内）：后台下载已满 CC_AT_BG_MAX 时跳过它们，后面的上传与手动下载不被挡住 */
static at_task *take_runnable_locked(cc_at *a) {
    at_task *prev = NULL;
    for (at_task *t = a->head; t; prev = t, t = t->next) {
        bool bg = t->type == T_DL && t->dl->bg;
        if (bg && a->bg_running >= CC_AT_BG_MAX) continue;
        if (prev) prev->next = t->next;
        else a->head = t->next;
        if (a->tail == t) a->tail = prev;
        t->next = NULL;
        if (bg) a->bg_running++;
        return t;
    }
    return NULL;
}

static void worker(void *p) {
    cc_at *a = (cc_at *)p;
    cc_mutex_lock(&a->mu);
    for (;;) {
        at_task *t = NULL;
        while (!a->stop && !(t = take_runnable_locked(a))) cc_cond_wait(&a->cv, &a->mu);
        if (a->stop) break;
        uint64_t sess = 0;
        if (t->type == T_UP) {
            at_up *u = t->up;
            if (u->dead) { /* 排队期间作废：请求（与排着的丢弃请求）以取消结束 */
                cc_req kreq = u->req, kd = u->discard ? u->discard_req : 0;
                up_unlink_locked(a, u);
                cc_mutex_unlock(&a->mu);
                up_free(u);
                emit_killed(a, kreq);
                emit_killed(a, kd);
                task_free(t);
                cc_mutex_lock(&a->mu);
                continue;
            }
            u->state = UP_RUNNING;
            sess = u->sess;
            cc_mutex_unlock(&a->mu);
            run_up_task(a, u, sess);
        } else if (t->type == T_DL) {
            at_dl *d = t->dl;
            d->running = true;
            sess = d->sess;
            bool bg = d->bg;
            cc_mutex_unlock(&a->mu);
            run_dl_task(a, d, sess);
            if (bg) {
                cc_mutex_lock(&a->mu);
                a->bg_running--;
                cc_cond_broadcast(&a->cv); /* 让出名额：排着的后台下载可以开始 */
                cc_mutex_unlock(&a->mu);
            }
        } else {
            cc_mutex_unlock(&a->mu);
            run_abort_task(a, t);
        }
        task_free(t);
        cc_mutex_lock(&a->mu);
    }
    cc_mutex_unlock(&a->mu);
}

/* ---------------------------------------------------------------- 创建与销毁 */

void cc_at_set_media(cc_at *a, cc_media_probe_fn probe, cc_media_thumb_fn thumb, void *user) {
    if (!a) return;
    a->m_probe = probe;
    a->m_thumb = thumb;
    a->m_user = user;
}

cc_at *cc_at_new(const cc_at_host *h) {
    if (!h) return NULL;
    cc_at *a = calloc(1, sizeof *a);
    if (!a) return NULL;
    a->h = *h;
    cc_mutex_init(&a->mu);
    cc_cond_init(&a->cv);
    return a;
}

/* 持 mu 作废全部任务；续传记录搬到 olds（调用方在锁外删临时文件，见 drop_resumes） */
static void kill_all_locked(cc_at *a, at_up **free_ups, at_dl **free_dls, at_resume *olds, size_t *nolds) {
    *free_ups = NULL;
    *free_dls = NULL;
    for (at_up **pp = &a->ups; *pp;) {
        at_up *u = *pp;
        u->dead = true;
        cc_net_cancel_fire(u->cancel);
        if (u->state != UP_RUNNING) { /* 排队中的由工作线程取到时释放（任务还引用它）；不在队列里的现在释放 */
            bool queued = false;
            for (at_task *t = a->head; t && !queued; t = t->next) queued = t->type == T_UP && t->up == u;
            if (!queued) {
                *pp = u->next;
                u->next = *free_ups;
                *free_ups = u;
                continue;
            }
        }
        pp = &u->next;
    }
    for (at_dl **pp = &a->dls; *pp;) {
        at_dl *d = *pp;
        d->dead = true;
        cc_net_cancel_fire(d->cancel);
        if (!d->running) {
            /* 排队中的下载：从队列摘掉并释放 */
            for (at_task **tp = &a->head, *prev = NULL; *tp; prev = *tp, tp = &(*tp)->next)
                if ((*tp)->type == T_DL && (*tp)->dl == d) {
                    at_task *t = *tp;
                    *tp = t->next;
                    if (a->tail == t) a->tail = prev;
                    task_free(t);
                    break;
                }
            *pp = d->next;
            d->next = *free_dls;
            *free_dls = d;
            continue;
        }
        pp = &d->next;
    }
    /* 中止任务属于旧会话：丢掉 */
    for (at_task **tp = &a->head, *prev = NULL; *tp;) {
        if ((*tp)->type == T_ABORT) {
            at_task *t = *tp;
            *tp = t->next;
            if (a->tail == t) a->tail = prev;
            task_free(t);
            continue;
        }
        prev = *tp;
        tp = &(*tp)->next;
    }
    memcpy(olds, a->res, a->nres * sizeof a->res[0]);
    *nolds = a->nres;
    memset(a->res, 0, sizeof a->res);
    a->nres = 0;
    policy_clear(&a->pol);
    a->gen++;
}

static void drop_resumes(at_resume *r, size_t n) {
    for (size_t i = 0; i < n; i++) {
        remove_part(r[i].path);
        res_clear(&r[i]);
    }
}

void cc_at_stop(cc_at *a) {
    if (!a) return;
    at_up *fu;
    at_dl *fd;
    at_resume olds[CC_AT_RESUME_MAX];
    size_t nolds = 0;
    cc_mutex_lock(&a->mu);
    kill_all_locked(a, &fu, &fd, olds, &nolds);
    a->stop = true;
    cc_cond_broadcast(&a->cv);
    int n = a->nth;
    a->nth = 0;
    cc_mutex_unlock(&a->mu);
    drop_resumes(olds, nolds);
    for (int i = 0; i < n; i++) cc_thread_join(&a->th[i]);
    while (fu) {
        at_up *x = fu->next;
        up_free(fu);
        fu = x;
    }
    while (fd) {
        at_dl *x = fd->next;
        dl_free(fd);
        fd = x;
    }
    /* 线程已停：剩下的（排队中被作废的）直接释放 */
    cc_mutex_lock(&a->mu);
    while (a->head) {
        at_task *t = a->head;
        a->head = t->next;
        task_free(t);
    }
    a->tail = NULL;
    at_up *u = a->ups;
    a->ups = NULL;
    at_dl *d = a->dls;
    a->dls = NULL;
    cc_mutex_unlock(&a->mu);
    while (u) {
        at_up *x = u->next;
        up_free(u);
        u = x;
    }
    while (d) {
        at_dl *x = d->next;
        dl_free(d);
        d = x;
    }
}

void cc_at_free(cc_at *a) {
    if (!a) return;
    cc_at_stop(a);
    policy_clear(&a->pol);
    cc_cond_destroy(&a->cv);
    cc_mutex_destroy(&a->mu);
    free(a);
}

void cc_at_reset(cc_at *a) {
    if (!a) return;
    at_up *fu;
    at_dl *fd;
    at_resume olds[CC_AT_RESUME_MAX];
    size_t nolds = 0;
    cc_mutex_lock(&a->mu);
    kill_all_locked(a, &fu, &fd, olds, &nolds);
    cc_mutex_unlock(&a->mu);
    drop_resumes(olds, nolds);
    while (fu) {
        at_up *x = fu->next;
        if (fu->state == UP_DONE) { /* 已交接、发送命令还没执行：请求（和排着的丢弃请求）以取消结束 */
            emit_killed(a, fu->req);
            emit_killed(a, fu->discard ? fu->discard_req : 0);
        }
        up_free(fu);
        fu = x;
    }
    while (fd) {
        at_dl *x = fd->next;
        if (fd->req) a->h.fail_local(a->h.ctx, fd->req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "已取消");
        dl_free(fd);
        fd = x;
    }
}

/* ---------------------------------------------------------------- 提交（界面线程） */

static bool room_ok(const char *s) {
    if (!s || !*s || strlen(s) > CC_DB_ID_MAX) return false;
    for (; *s; s++)
        if (!isalnum((unsigned char)*s) && *s != '-' && *s != '_') return false;
    return true;
}

/* 普通文件的大小；不是普通文件或打不开返回 false */
static bool regular_file(const char *path, uint64_t *size) {
    if (!path || !*path || cc_path_probe(path) != 1) return false;
    cc_file *f = NULL;
    if (cc_file_open_read(path, &f) != 0) return false;
    bool ok = cc_file_size(f, size) == 0;
    char b;
    if (ok && *size) ok = cc_file_read_at(f, 0, &b, 1) == 0; /* 目录在 POSIX 上也打得开，读不了 */
    cc_file_close(f);
    return ok;
}

static const char *base_name(const char *p) {
    const char *b = p;
    for (const char *s = p; *s; s++)
        if (*s == '/' || *s == '\\') b = s + 1;
    return b;
}

/* 贴纸标记："extra":{"sticker":{"pack_id","item_id"}}（服务端要求恰好这一个键，见 stickers.h） */
static void w_sticker(cj_writer *w, const at_up *u) {
    cj_w_key(w, "extra");
    cj_w_obj_begin(w);
    cj_w_key(w, "sticker");
    cj_w_obj_begin(w);
    cj_w_key(w, "pack_id");
    cj_w_str(w, u->stk_pack);
    cj_w_key(w, "item_id");
    cj_w_str(w, u->stk_item);
    cj_w_obj_end(w);
    cj_w_obj_end(w);
}

/* 待发行 JSON：本地行公共字段 + 正文 + 附件（key 为空串，local_path 为本机文件） */
static char *build_row(const at_up *u, const cc_session_info *me) {
    char iso[40];
    iso_us(u->sort_us, iso);
    size_t tl = u->text ? strlen(u->text) : 0;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "id");
    cj_w_str(&w, u->lid);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, u->room);
    cj_w_key(&w, "sender_id");
    cj_w_str(&w, me->user_id);
    cj_w_key(&w, "sender_username");
    cj_w_str(&w, me->username);
    cj_w_key(&w, "sender_nickname");
    cj_w_str(&w, me->nickname[0] ? me->nickname : NULL);
    cj_w_key(&w, "sender_avatar_url");
    cj_w_str(&w, me->avatar_url[0] ? me->avatar_url : NULL);
    cj_w_key(&w, "created_at");
    cj_w_str(&w, iso);
    cj_w_key(&w, "is_deleted");
    cj_w_bool(&w, false);
    cj_w_key(&w, "is_edited");
    cj_w_bool(&w, false);
    cj_w_key(&w, "is_pinned");
    cj_w_bool(&w, false);
    cj_w_key(&w, "content");
    cj_w_str(&w, u->text ? u->text : "");
    /* 类型推断同服务端 infer_message_type */
    const char *type = NULL;
    bool uniform = true, audio = false;
    for (size_t i = 0; i < u->n; i++) {
        audio |= !strcmp(u->f[i].kind, "audio");
        if (!type) type = u->f[i].kind;
        else if (strcmp(type, u->f[i].kind) != 0) uniform = false;
    }
    cj_w_key(&w, "message_type");
    cj_w_str(&w, audio ? "audio" : !uniform || tl ? "mixed" : type);
    cj_w_key(&w, "parts");
    cj_w_arr_begin(&w);
    int pos = 0;
    if (tl) {
        cj_w_obj_begin(&w);
        cj_w_key(&w, "position");
        cj_w_int(&w, pos++);
        cj_w_key(&w, "part_type");
        cj_w_str(&w, "text");
        cj_w_key(&w, "text");
        cj_w_str(&w, u->text);
        cj_w_obj_end(&w);
    }
    for (size_t i = 0; i < u->n; i++) {
        const at_file *f = &u->f[i];
        cj_w_obj_begin(&w);
        cj_w_key(&w, "position");
        cj_w_int(&w, pos++);
        cj_w_key(&w, "part_type");
        cj_w_str(&w, f->kind);
        cj_w_key(&w, "attachment");
        cj_w_obj_begin(&w);
        cj_w_key(&w, "key");
        cj_w_str(&w, "");
        cj_w_key(&w, "name");
        cj_w_str(&w, f->name);
        if (f->mime) {
            cj_w_key(&w, "mime");
            cj_w_str(&w, f->mime);
        }
        cj_w_key(&w, "size");
        cj_w_int(&w, (int64_t)f->src_size);
        cj_w_key(&w, "local_path");
        cj_w_str(&w, f->path);
        cj_w_obj_end(&w);
        if (u->stk_pack) w_sticker(&w, u);
        cj_w_obj_end(&w);
    }
    cj_w_arr_end(&w);
    if (u->quote) {
        cj_w_key(&w, "quoted_message");
        cj_w_obj_begin(&w);
        cj_w_key(&w, "id");
        cj_w_str(&w, u->quote);
        cj_w_obj_end(&w);
    }
    if (u->orig) {
        cj_w_key(&w, "original_text");
        cj_w_str(&w, u->orig);
    }
    cj_w_key(&w, "_upload"); /* 重启后恢复用（见 cc_at_restore）；界面与模型忽略 */
    cj_w_obj_begin(&w);
    cj_w_key(&w, "original");
    cj_w_bool(&w, u->original);
    if (u->stk_pack) {
        cj_w_key(&w, "sticker");
        cj_w_obj_begin(&w);
        cj_w_key(&w, "pack_id");
        cj_w_str(&w, u->stk_pack);
        cj_w_key(&w, "item_id");
        cj_w_str(&w, u->stk_item);
        cj_w_key(&w, "key");
        cj_w_str(&w, u->stk_key);
        cj_w_obj_end(&w);
    }
    cj_w_obj_end(&w);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static cc_req submit_up(cc_at *a, at_up *u, bool ok, const char *room, const char *lid, uint64_t sess,
                        const cc_session_info *me);

cc_req cc_at_send_files(cc_at *a, const char *room, const cc_send_files_in *in, const char *lid, uint64_t sess) {
    if (!a || !in || !room_ok(room) || !lid || !cc_send_local_id_ok(lid) || !in->paths || in->count < 1 ||
        in->count > CC_ATTACH_MAX)
        return 0;
    /* 正文与引用：沿用发送管线的校验（去首尾空白、长度、引用 ID） */
    cc_send_in si;
    memset(&si, 0, sizeof si);
    si.text = in->text;
    si.quoted_message_id = in->quoted_message_id;
    si.original_text = in->original_text;
    si.attachments_json = "[{\"type\":\"file\",\"key\":\"x\"}]";
    char *probe = cc_send_input_json(&si);
    if (!probe) return 0;
    cj_doc *pd = cj_read(probe, strlen(probe), NULL);
    const cj_val *pr = cj_doc_get_root(pd);
    const char *text = cj_get_str(cj_obj_get(pr, "text"));
    const char *quote = cj_get_str(cj_obj_get(pr, "quote"));
    const char *orig = cj_get_str(cj_obj_get(pr, "orig"));
    cc_session_info me;
    memset(&me, 0, sizeof me);
    at_up *u = calloc(1, sizeof *u);
    bool ok = u && a->h.session(a->h.ctx, &me) == sess && sess;
    if (ok) {
        snprintf(u->room, sizeof u->room, "%s", room);
        snprintf(u->lid, sizeof u->lid, "%s", lid);
        u->sess = sess;
        u->original = in->original;
        u->text = text && *text ? dupz(text) : NULL;
        u->quote = quote ? dupz(quote) : NULL;
        u->orig = orig && *orig ? dupz(orig) : NULL;
        u->f = calloc(in->count, sizeof *u->f);
        u->cancel = cc_net_cancel_new();
        ok = u->f && u->cancel && (!text || !*text || u->text) && (!quote || u->quote) && (!orig || !*orig || u->orig);
    }
    cj_doc_free(pd);
    free(probe);
    /* 文件：普通文件、可读；语音只在单独一个且没有正文时按 audio，否则按 file 且不带 mime */
    for (size_t i = 0; ok && i < in->count; i++) {
        at_file *f = &u->f[i];
        const char *p = in->paths[i];
        uint64_t size = 0;
        if (!p || strlen(p) > 4000 || !cc_utf8_valid((const uint8_t *)p, strlen(p)) || !regular_file(p, &size)) {
            ok = false;
            break;
        }
        u->n = i + 1;
        f->path = dupz(p);
        char nm[256];
        cc_at_safe_name(base_name(p), "file", nm, sizeof nm);
        f->name = dupz(nm);
        const char *mime = cc_at_mime_of(nm);
        const char *kind = cc_at_kind_of(mime);
        cc_mutex_lock(&a->mu);
        bool aok = audio_ok(a->pol.known && a->pol.sess == sess ? &a->pol : NULL, in->count, u->text != NULL);
        cc_mutex_unlock(&a->mu);
        if (!strcmp(kind, "audio") && !aok) {
            kind = "file";
            mime = NULL;
        }
        snprintf(f->kind, sizeof f->kind, "%s", kind);
        f->mime = mime ? dupz(mime) : NULL;
        f->src_size = size;
        if (!f->path || !f->name || (mime && !f->mime)) ok = false;
    }
    return submit_up(a, u, ok, room, lid, sess, &me);
}

/* 提交的公共部分：定时间、生成待发行、排进上传队列（ok 为假时释放 u 返回 0） */
static cc_req submit_up(cc_at *a, at_up *u, bool ok, const char *room, const char *lid, uint64_t sess,
                        const cc_session_info *me) {
    if (ok) {
        u->sort_us = wall_us();
        int64_t lm = a->h.room_lm ? a->h.room_lm(a->h.ctx, room) : 0;
        if (lm > 0 && u->sort_us <= lm) u->sort_us = lm + 1;
        u->row = build_row(u, me);
        ok = u->row != NULL;
    }
    if (!ok) {
        up_free(u);
        return 0;
    }
    cc_req req = a->h.new_req(a->h.ctx);
    cc_mutex_lock(&a->mu);
    u->req = req;
    u->state = UP_QUEUED;
    u->next = a->ups;
    a->ups = u;
    if (!queue_up_locked(a, u)) {
        up_unlink_locked(a, u);
        cc_mutex_unlock(&a->mu);
        up_free(u);
        return 0;
    }
    cc_mutex_unlock(&a->mu);
    emit_state(a, room, lid, CC_DELIVERY_SENDING, "sending", NULL);
    rows_changed(a, room, lid, sess);
    return req;
}

cc_req cc_at_send_sticker(cc_at *a, const char *room, const cc_at_sticker_in *in, const char *lid, uint64_t sess) {
    if (!a || !in || !room_ok(room) || !room_ok(in->pack_id) || !room_ok(in->item_id) || !in->object_key ||
        !*in->object_key || strlen(in->object_key) > 1024 || !lid || !cc_send_local_id_ok(lid))
        return 0;
    char tmpd[1024];
    if (!a->h.tmp_dir || !a->h.tmp_dir(a->h.ctx, tmpd, sizeof tmpd)) return 0;
    const char *quote = NULL;
    char *probe = NULL;
    cj_doc *pd = NULL;
    if (in->quoted_message_id) { /* 引用：沿用发送管线的校验 */
        cc_send_in si;
        memset(&si, 0, sizeof si);
        si.quoted_message_id = in->quoted_message_id;
        si.attachments_json = "[{\"type\":\"file\",\"key\":\"x\"}]";
        probe = cc_send_input_json(&si);
        if (!probe) return 0;
        pd = cj_read(probe, strlen(probe), NULL);
        quote = cj_get_str(cj_obj_get(cj_doc_get_root(pd), "quote"));
    }
    cc_session_info me;
    memset(&me, 0, sizeof me);
    at_up *u = calloc(1, sizeof *u);
    bool ok = u && sess && a->h.session(a->h.ctx, &me) == sess;
    if (ok) {
        snprintf(u->room, sizeof u->room, "%s", room);
        snprintf(u->lid, sizeof u->lid, "%s", lid);
        u->sess = sess;
        u->original = true; /* 原样上传：服务端按 ETag / SHA-256 比对原图 */
        u->quote = quote ? dupz(quote) : NULL;
        u->stk_pack = dupz(in->pack_id);
        u->stk_item = dupz(in->item_id);
        u->stk_key = dupz(in->object_key);
        u->f = calloc(1, sizeof *u->f);
        u->cancel = cc_net_cancel_new();
        ok = u->f && u->cancel && (!quote || u->quote) && u->stk_pack && u->stk_item && u->stk_key;
    }
    cj_doc_free(pd);
    free(probe);
    if (ok) {
        at_file *f = &u->f[0];
        u->n = 1;
        size_t pl = strlen(tmpd) + strlen(lid) + 32;
        f->path = malloc(pl);
        if (f->path) snprintf(f->path, pl, "%s/%s-sticker.img", tmpd, lid);
        f->src_tmp = true;
        snprintf(f->kind, sizeof f->kind, "image");
        /* 取到原图前先按对象键的扩展名猜（取到后按文件头改正、重建待发行） */
        const char *mime = cc_at_mime_of(base_name(in->object_key));
        if (strcmp(cc_at_kind_of(mime), "image") != 0) mime = "image/png";
        const char *ext = strrchr(base_name(in->object_key), '.');
        char nm[32];
        snprintf(nm, sizeof nm, "sticker%s", ext && strlen(ext) < 8 && !strcmp(cc_at_mime_of(base_name(in->object_key)), mime) ? ext : ".png");
        f->name = dupz(nm);
        f->mime = dupz(mime);
        ok = f->path && f->name && f->mime;
    }
    return submit_up(a, u, ok, room, lid, sess, &me);
}

cc_req cc_at_download_ex(cc_at *a, const cc_download_in *in, uint64_t sess, bool background) {
    if (!a || !in || !room_ok(in->room_id) || !in->key || !*in->key || strlen(in->key) > 1024) return 0;
    if (in->dest_path && (!*in->dest_path || strlen(in->dest_path) > CC_AT_DEST_MAX)) return 0;
    if (!sess || a->h.session(a->h.ctx, NULL) != sess) return 0;
    at_dl *d = calloc(1, sizeof *d);
    at_task *t = calloc(1, sizeof *t);
    if (!d || !t) {
        free(d);
        free(t);
        return 0;
    }
    d->sess = sess;
    d->room = dupz(in->room_id);
    d->key = dupz(in->key);
    d->name = in->name && *in->name ? dupz(in->name) : NULL;
    d->dest = in->dest_path ? dupz(in->dest_path) : NULL;
    d->size = in->size;
    d->bg = background;
    d->cancel = cc_net_cancel_new();
    if (!d->room || !d->key || (in->name && *in->name && !d->name) || (in->dest_path && !d->dest) || !d->cancel) {
        dl_free(d);
        free(t);
        return 0;
    }
    cc_req req = a->h.new_req(a->h.ctx);
    d->req = req;
    t->type = T_DL;
    t->dl = d;
    cc_mutex_lock(&a->mu);
    if (background) {   /* 总量上限：未结束的后台下载（进行中 + 排队，已取消的不算）达到上限就不再排 */
        int live = 0;
        for (at_dl *o = a->dls; o; o = o->next)
            if (o->bg && !o->dead && !cc_net_cancel_fired(o->cancel)) live++;
        if (live >= CC_AT_BG_QUEUE_MAX) {
            cc_mutex_unlock(&a->mu);
            dl_free(d);
            free(t);
            cc_log(CC_LOG_DEBUG, TAG, "background download queue full (%d), skip room=%s", CC_AT_BG_QUEUE_MAX, in->room_id);
            return 0;
        }
    }
    d->next = a->dls;
    a->dls = d;
    if (!push_task_locked(a, t)) {
        dl_unlink_locked(a, d);
        cc_mutex_unlock(&a->mu);
        dl_free(d);
        free(t);
        return 0;
    }
    cc_mutex_unlock(&a->mu);
    return req;
}

cc_req cc_at_download(cc_at *a, const cc_download_in *in, uint64_t sess) { return cc_at_download_ex(a, in, sess, false); }

bool cc_at_download_active(cc_at *a, const char *room, const char *key) {
    if (!a || !room || !key) return false;
    bool r = false;
    cc_mutex_lock(&a->mu);
    for (at_dl *d = a->dls; d && !r; d = d->next) r = !d->dead && !cc_net_cancel_fired(d->cancel) && !strcmp(d->room, room) && !strcmp(d->key, key);
    cc_mutex_unlock(&a->mu);
    return r;
}

int cc_at_cancel_background(cc_at *a, const char *room) {
    if (!a || !room) return 0;
    int n = 0;
    cc_mutex_lock(&a->mu);
    for (at_dl *d = a->dls; d; d = d->next)
        if (d->bg && !d->dead && !strcmp(d->room, room)) {
            cc_net_cancel_fire(d->cancel);
            n++;
        }
    cc_mutex_unlock(&a->mu);
    return n;
}

int cc_at_cancel_all_background(cc_at *a) {
    if (!a) return 0;
    int n = 0;
    cc_mutex_lock(&a->mu);
    for (at_dl *d = a->dls; d; d = d->next)
        if (d->bg && !d->dead && !cc_net_cancel_fired(d->cancel)) {
            cc_net_cancel_fire(d->cancel);
            n++;
        }
    cc_mutex_unlock(&a->mu);
    return n;
}

bool cc_at_cancel(cc_at *a, cc_req req) {
    if (!a || !req) return false;
    bool hit = false;
    cc_mutex_lock(&a->mu);
    for (at_up *u = a->ups; u && !hit; u = u->next)
        if (u->req == req && !u->dead && u->state != UP_FAILED) { /* UP_DONE：发送命令执行时转 FAILED */
            u->cancel_user = true;
            cc_net_cancel_fire(u->cancel);
            hit = true;
        }
    for (at_dl *d = a->dls; d && !hit; d = d->next)
        if (d->req == req && !d->dead) {
            cc_net_cancel_fire(d->cancel);
            hit = true;
        }
    cc_mutex_unlock(&a->mu);
    return hit;
}

bool cc_at_owns(cc_at *a, const char *room, const char *lid) {
    if (!a || !room || !lid) return false;
    bool r = false;
    cc_mutex_lock(&a->mu);
    for (at_up *u = a->ups; u && !r; u = u->next) r = !u->dead && !strcmp(u->room, room) && !strcmp(u->lid, lid);
    cc_mutex_unlock(&a->mu);
    return r;
}

/* ---------------------------------------------------------------- 后台线程 */

static at_up *find_locked(cc_at *a, const char *room, const char *lid) {
    for (at_up *u = a->ups; u; u = u->next)
        if (!u->dead && !strcmp(u->room, room) && !strcmp(u->lid, lid)) return u;
    return NULL;
}

/* 时间线窗口里的上传待发行跟上当前状态（后台线程）：还在本模块就写入 / 改状态，不在了（丢弃、作废）就删掉。
 * 交给发送管线之后由发送管线用同一 local_id 接着写。 */
/* 本模块写的待发行（行里有 "_upload"、没有 "_send"） */
static bool upload_row(const char *json) {
    cj_doc *d = json ? cj_read(json, strlen(json), NULL) : NULL;
    const cj_val *v = cj_doc_get_root(d);
    bool r = cj_is_obj(cj_obj_get(v, "_upload")) && !cj_obj_get(v, "_send");
    cj_doc_free(d);
    return r;
}

/* 账号数据里的这一行跟上当前状态：还在本模块就写入（覆盖），不在了且 db 里还是本模块写的那行就删掉 */
static void sync_db(cc_at *a, const char *room, const char *lid, bool mine, int delivery, const char *row) {
    struct cc_db *db = a->h.db ? a->h.db(a->h.ctx) : NULL;
    if (!db) return;
    if (mine) {
        int rc = cc_db_msg_put_pending(db, room, lid, delivery, row);
        if (rc != 0) cc_log(CC_LOG_WARN, TAG, "put pending failed rc=%d", rc);
        return;
    }
    cc_db_msg m;
    memset(&m, 0, sizeof m);
    if (cc_db_msg_get(db, room, lid, &m) != 0) return;
    bool ours = m.state != CC_DB_SENT && upload_row(m.json);
    cc_db_msg_clear(&m);
    if (!ours) return;
    const char *ids[1] = { lid };
    int rc = cc_db_msgs_apply(db, room, NULL, 0, ids, 1, -1);
    if (rc != 0) cc_log(CC_LOG_WARN, TAG, "remove pending failed rc=%d", rc);
}

static void sync_row(cc_at *a, const char *room, const char *lid) {
    if (!room || !lid) return;
    struct cc_tl *tl = a->h.tl ? a->h.tl(a->h.ctx) : NULL;
    char *row = NULL;
    int delivery = CC_DELIVERY_SENDING;
    bool mine = false, handed = false;
    cc_mutex_lock(&a->mu);
    at_up *u = find_locked(a, room, lid);
    if (u) {
        mine = true;
        handed = u->state == UP_DONE;
        delivery = u->state == UP_FAILED ? CC_DELIVERY_FAILED : CC_DELIVERY_SENDING;
        row = dupz(u->row);
    }
    cc_mutex_unlock(&a->mu);
    if (handed) {
        free(row);
        return;
    }
    if (!mine || row) sync_db(a, room, lid, mine, delivery, row);
    if (tl && mine && row) {
        cc_tl_hook_local(tl, room, lid, delivery, row);
    } else if (tl && !mine) {
        const char *ids[1] = { lid };
        cc_tl_hook_remove(tl, room, ids, 1);
    }
    free(row);
}

/* 上传完成：附件 JSON → 发送管线输入 → 交给发送管线（同一 local_id、同一请求号），删上传待发行 */
static void run_send(cc_at *a, cc_req req, const char *room, const char *lid, uint64_t sess) {
    if (!room || !lid || a->h.session(a->h.ctx, NULL) != sess) return;
    cc_mutex_lock(&a->mu);
    while (a->hold_send && !a->stop) { /* 测试用 */
        cc_mutex_unlock(&a->mu);
        cc_sleep_ms(2);
        cc_mutex_lock(&a->mu);
    }
    at_up *u = find_locked(a, room, lid);
    if (!u || u->state != UP_DONE) {
        cc_mutex_unlock(&a->mu);
        return;
    }
    if (u->discard) { /* 交接期间被丢弃 */
        cc_req dreq = u->discard_req;
        up_unlink_locked(a, u);
        cc_mutex_unlock(&a->mu);
        emit_discarded(a, req, dreq, room, lid);
        up_free(u);
        sync_row(a, room, lid);
        return;
    }
    if (u->cancel_user) { /* 交接期间被取消：转 FAILED，可重发（已上传的文件重发时不再上传） */
        u->state = UP_FAILED;
        cc_mutex_unlock(&a->mu);
        at_err c;
        err_from_xfer(&c, CC_ERR_ABORTED, NULL, "cancel");
        snprintf(c.msg, sizeof c.msg, "已取消");
        emit_state(a, room, lid, CC_DELIVERY_FAILED, "failed", &c);
        emit_err(a, req, &c, NULL, NULL);
        sync_row(a, room, lid);
        return;
    }
    up_unlink_locked(a, u);
    cc_mutex_unlock(&a->mu);
    /* 重发时带的是上次提交的缩略图：运行模式可能已变（同 iOS requireThumbnailRuntime），不允许时不带 */
    bool thumbs_ok = a->h.thumbs && a->h.thumbs(a->h.ctx) == 1;
    cj_writer w;
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < u->n; i++) {
        const at_file *f = &u->f[i];
        cj_w_obj_begin(&w);
        cj_w_key(&w, "type");
        cj_w_str(&w, f->kind);
        cj_w_key(&w, "key");
        cj_w_str(&w, f->key);
        cj_w_key(&w, "name");
        cj_w_str(&w, f->name);
        if (f->mime) {
            cj_w_key(&w, "mime");
            cj_w_str(&w, f->mime);
        }
        cj_w_key(&w, "size");
        cj_w_int(&w, (int64_t)f->size);
        if (thumbs_ok && f->thumb_key && (!strcmp(f->kind, "image") || !strcmp(f->kind, "video"))) {
            cj_w_key(&w, "thumbnail_key");
            cj_w_str(&w, f->thumb_key);
        }
        if (f->w > 0 && f->h > 0 && (!strcmp(f->kind, "image") || !strcmp(f->kind, "video"))) {
            cj_w_key(&w, "width");
            cj_w_int(&w, f->w);
            cj_w_key(&w, "height");
            cj_w_int(&w, f->h);
        }
        if (f->dur_ms > 0 && (!strcmp(f->kind, "audio") || !strcmp(f->kind, "video"))) {
            cj_w_key(&w, "duration_ms");
            cj_w_int(&w, f->dur_ms);
        }
        if (u->stk_pack) w_sticker(&w, u);
        cj_w_obj_end(&w);
    }
    cj_w_arr_end(&w);
    char *atts = cj_w_finish(&w, NULL);
    cc_send_in si;
    memset(&si, 0, sizeof si);
    si.text = u->text;
    si.quoted_message_id = u->quote;
    si.original_text = u->orig;
    si.attachments_json = atts;
    char *input = atts ? cc_send_input_json(&si) : NULL;
    free(atts);
    if (!input) {
        at_err e;
        err_local(&e, "nomem", 0, -1, CC_ERR_NOMEM, "内存不足");
        u->state = UP_FAILED;
        cc_mutex_lock(&a->mu);
        u->next = a->ups;
        a->ups = u;
        cc_mutex_unlock(&a->mu);
        emit_state(a, room, lid, CC_DELIVERY_FAILED, "failed", &e);
        emit_err(a, req, &e, NULL, NULL);
        sync_row(a, room, lid);
        return;
    }
    a->h.send(a->h.ctx, req, room, lid, input, sess); /* 发送管线用同一 local_id 接着写这一行 */
    free(input);
    up_free(u);
}

void cc_at_run(cc_at *a, int kind, cc_req req, const char *x, const char *y, uint64_t sess) {
    if (!a) return;
    switch (kind) {
    case CC_AT_CMD_ROWS:
        if (sess && a->h.session(a->h.ctx, NULL) == sess) sync_row(a, x, y);
        break;
    case CC_AT_CMD_SEND: run_send(a, req, x, y, sess); break;
    default: break;
    }
}

bool cc_at_retry(cc_at *a, cc_req req, const char *room, const char *lid, uint64_t sess) {
    if (!a || !room || !lid) return false;
    cc_mutex_lock(&a->mu);
    at_up *u = find_locked(a, room, lid);
    if (!u) {
        cc_mutex_unlock(&a->mu);
        return false;
    }
    if (u->state != UP_FAILED) { /* 正在上传 / 已交接 */
        cc_mutex_unlock(&a->mu);
        a->h.fail_local(a->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_BUSY, "正在上传");
        return true;
    }
    cc_net_cancel *nc = cc_net_cancel_new();
    if (!nc) {
        cc_mutex_unlock(&a->mu);
        a->h.fail_local(a->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return true;
    }
    cc_net_cancel_free(u->cancel);
    u->cancel = nc;
    u->cancel_user = false;
    u->req = req;
    u->sess = sess;
    u->state = UP_QUEUED;
    bool ok = queue_up_locked(a, u);
    if (!ok) u->state = UP_FAILED;
    cc_mutex_unlock(&a->mu);
    if (!ok) {
        a->h.fail_local(a->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return true;
    }
    emit_state(a, room, lid, CC_DELIVERY_SENDING, "sending", NULL);
    sync_row(a, room, lid);
    return true;
}

bool cc_at_discard(cc_at *a, cc_req req, const char *room, const char *lid, uint64_t sess) {
    if (!a || !room || !lid) return false;
    cc_mutex_lock(&a->mu);
    at_up *u = find_locked(a, room, lid);
    if (!u) {
        cc_mutex_unlock(&a->mu);
        return false;
    }
    if (u->state == UP_DONE) { /* 交接命令还排着：记下，发送命令执行时丢弃，不交给发送管线 */
        u->discard = true;
        u->discard_req = req;
        cc_mutex_unlock(&a->mu);
        return true;
    }
    bool queued = false;
    for (at_task *t = a->head; t && !queued; t = t->next) queued = t->type == T_UP && t->up == u;
    if (u->state == UP_RUNNING || queued) { /* 停下后由工作线程收尾（中止会话、删行、回 DONE） */
        u->discard = true;
        u->discard_req = req;
        cc_net_cancel_fire(u->cancel);
        cc_mutex_unlock(&a->mu);
        return true;
    }
    up_unlink_locked(a, u);
    size_t ns = 0;
    char **ss = take_sessions(u, &ns);
    queue_abort_locked(a, ss, ns, sess);
    cc_mutex_unlock(&a->mu);
    emit_state(a, room, lid, CC_SEND_DISCARDED, "discarded", NULL);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "local_id");
    cj_w_str(&w, lid);
    cj_w_key(&w, "state");
    cj_w_str(&w, "discarded");
    cj_w_key(&w, "message_id");
    cj_w_null(&w);
    cj_w_obj_end(&w);
    a->h.emit(a->h.ctx, CC_EV_DONE, req, 0, NULL, cj_w_finish(&w, NULL));
    up_free(u);
    sync_row(a, room, lid);
    return true;
}

/* 一行待发行 → FAILED 的上传（文件不检查：重发时 prepare_file 再看） */
static at_up *restore_one(const char *room, const char *lid, int64_t sort_us, const char *json, uint64_t sess) {
    cj_doc *d = cj_read(json, strlen(json), NULL);
    const cj_val *v = cj_doc_get_root(d);
    const cj_val *parts = cj_obj_get(v, "parts");
    const cj_val *upl = cj_obj_get(v, "_upload");
    size_t np = cj_is_arr(parts) ? cj_arr_size(parts) : 0;
    at_up *u = cj_is_obj(upl) && !cj_obj_get(v, "_send") && np ? calloc(1, sizeof *u) : NULL;
    bool ok = u != NULL;
    if (ok) {
        snprintf(u->room, sizeof u->room, "%s", room);
        snprintf(u->lid, sizeof u->lid, "%s", lid);
        u->sess = sess;
        u->original = cj_get_bool(cj_obj_get(upl, "original"));
        const cj_val *stk = cj_obj_get(upl, "sticker");
        if (cj_is_obj(stk)) {
            const char *sp = jstr(stk, "pack_id"), *si = jstr(stk, "item_id"), *sk = jstr(stk, "key");
            if (!room_ok(sp) || !room_ok(si) || !sk || !*sk || np != 1 || !(u->stk_pack = dupz(sp)) ||
                !(u->stk_item = dupz(si)) || !(u->stk_key = dupz(sk)))
                ok = false;
        }
        u->state = UP_FAILED;
        u->sort_us = sort_us;
        u->f = calloc(np, sizeof *u->f);
        u->cancel = cc_net_cancel_new();
        u->row = dupz(json);
        ok = u->f && u->cancel && u->row;
    }
    for (size_t i = 0; ok && i < np; i++) {
        const cj_val *p = cj_arr_get(parts, i);
        const char *pt = jstr(p, "part_type");
        if (pt && !strcmp(pt, "text")) {
            const char *t = jstr(p, "text");
            if (t && *t && !u->text && !(u->text = dupz(t))) ok = false;
            continue;
        }
        const cj_val *at = cj_obj_get(p, "attachment");
        const char *path = jstr(at, "local_path"), *name = jstr(at, "name"), *mime = jstr(at, "mime");
        const cj_val *sz = cj_obj_get(at, "size");
        if (!pt || !path || !*path || !name || !*name || strlen(pt) >= sizeof u->f[0].kind) {
            ok = false;
            break;
        }
        at_file *f = &u->f[u->n++];
        snprintf(f->kind, sizeof f->kind, "%s", pt);
        f->path = dupz(path);
        f->name = dupz(name);
        f->mime = mime ? dupz(mime) : NULL;
        f->src_size = cj_is_int(sz) && cj_get_sint(sz) > 0 ? (uint64_t)cj_get_sint(sz) : 0;
        f->src_tmp = u->stk_key != NULL; /* 贴纸原图是本模块的临时文件（重启后已随临时目录清掉，重发时再取） */
        if (!f->path || !f->name || (mime && !f->mime)) ok = false;
    }
    if (ok && !u->n) ok = false;
    if (ok) {
        const char *q = jstr(cj_obj_get(v, "quoted_message"), "id");
        if (q && !(u->quote = dupz(q))) ok = false;
        const char *o = jstr(v, "original_text");
        if (ok && o && *o && !(u->orig = dupz(o))) ok = false;
    }
    cj_doc_free(d);
    if (!ok) {
        up_free(u);
        return NULL;
    }
    return u;
}

size_t cc_at_restore(cc_at *a, struct cc_db *db, uint64_t sess) {
    if (!a || !db || !sess) return 0;
    char **v = NULL;
    size_t n = 0, got = 0;
    if (cc_db_outbox(db, &v, &n) != 0) return 0;
    for (size_t i = 0; i < n; i++) {
        const char *room = v[2 * i], *lid = v[2 * i + 1];
        if (!room || !lid || !room_ok(room) || !cc_send_local_id_ok(lid)) continue;
        cc_mutex_lock(&a->mu);
        bool have = find_locked(a, room, lid) != NULL;
        cc_mutex_unlock(&a->mu);
        if (have) continue;
        cc_db_msg m;
        memset(&m, 0, sizeof m);
        if (cc_db_msg_get(db, room, lid, &m) != 0) continue;
        at_up *u = m.state != CC_DB_SENT && m.json ? restore_one(room, lid, m.sort_us, m.json, sess) : NULL;
        if (u && m.state != CC_DB_FAILED) cc_db_msg_set_state(db, room, lid, CC_DB_FAILED); /* 上次停在上传中 */
        cc_db_msg_clear(&m);
        if (!u) continue;
        cc_mutex_lock(&a->mu);
        bool ok = a->h.session(a->h.ctx, NULL) == sess;
        if (ok) {
            u->next = a->ups;
            a->ups = u;
        }
        cc_mutex_unlock(&a->mu);
        if (!ok) {
            up_free(u);
            break;
        }
        got++;
    }
    cc_db_strings_free(v, 2 * n);
    if (got) cc_log(CC_LOG_INFO, TAG, "restored %zu upload rows", got);
    return got;
}

void cc_at_each_pending(cc_at *a, const char *room,
                        void (*fn)(void *u, const char *local_id, int delivery, int64_t sort_us, const char *json), void *ud) {
    if (!a || !room || !fn) return;
    cc_mutex_lock(&a->mu);
    for (at_up *u = a->ups; u; u = u->next) {
        if (u->dead || strcmp(u->room, room) != 0) continue;
        fn(ud, u->lid, u->state == UP_FAILED ? CC_DELIVERY_FAILED : CC_DELIVERY_SENDING, u->sort_us, u->row);
    }
    cc_mutex_unlock(&a->mu);
}

int cc_at_room_latest(cc_at *a, const char *room, int64_t after_us, int64_t *sort_us, char **json) {
    if (json) *json = NULL;
    if (sort_us) *sort_us = 0;
    if (!a || !room) return -1;
    int best = -1;
    int64_t bs = 0;
    cc_mutex_lock(&a->mu);
    const at_up *bu = NULL;
    for (at_up *u = a->ups; u; u = u->next) {
        if (u->dead || strcmp(u->room, room) != 0 || u->sort_us <= after_us) continue;
        if (!bu || u->sort_us > bs) {
            bu = u;
            bs = u->sort_us;
            best = u->state == UP_FAILED ? CC_DELIVERY_FAILED : CC_DELIVERY_SENDING;
        }
    }
    if (bu && json) *json = dupz(bu->row);
    cc_mutex_unlock(&a->mu);
    if (sort_us) *sort_us = bs;
    return best;
}

void cc_at_test_hold_send(cc_at *a, bool on) {
    if (!a) return;
    cc_mutex_lock(&a->mu);
    a->hold_send = on;
    cc_mutex_unlock(&a->mu);
}

void cc_at_test_stats(cc_at *a, cc_at_stats *out) {
    memset(out, 0, sizeof *out);
    if (!a) return;
    cc_mutex_lock(&a->mu);
    for (at_up *u = a->ups; u; u = u->next) {
        if (u->dead) {
            out->dead++;
            continue;
        }
        if (u->state == UP_FAILED) out->failed_uploads++;
        else out->uploads++;
        out->handed += u->state == UP_DONE;
    }
    for (at_dl *d = a->dls; d; d = d->next) {
        out->downloads += !d->dead;
        out->dead += d->dead;
    }
    out->resumable = (int)a->nres;
    out->threads = a->nth;
    cc_mutex_unlock(&a->mu);
}
