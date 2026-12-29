/* 更新检查与下载（022 T018），说明见 update.h 与 chatly_core.h。
 * 对照：desktop-flutter lib/features/update（update_models.dart 版本比较与发布记录解析、update_source.dart 取下载地址、
 * update_controller.dart 状态机、update_bootstrap.dart 渠道），服务端 api/src/handlers/version.rs latest_version /
 * download_version。 */
#include "update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fileio.h"
#include "json.h"
#include "thread.h"
#include "transfer.h"

#ifdef _WIN32
#define PATH_SEP "\\"
#else
#define PATH_SEP "/"
#endif

enum { JOB_CHECK = 1, JOB_DOWNLOAD = 2 };
enum { DEF_START_DELAY = 8000, DEF_INTERVAL = 6 * 3600 * 1000, DEF_RETRY_MIN = 60000, DEF_RETRY_MAX = 3600 * 1000 };
#define UNKNOWN_SIZE_CAP ((uint64_t)4 << 30) /* 发布记录没给大小时的下载上限 */

typedef struct job {
    struct job *next;
    int kind;
    cc_req req;
} job;

/* 一条发布记录（GET /versions/latest 的 version 字段） */
typedef struct {
    char id[64], version[64];
    int64_t build;
    bool mandatory;
    uint64_t size; /* 0 = 没给 */
    char sha[65];  /* 小写；空串 = 没给或不合法 */
    char ext[16];
    char *url, *key, *notes;
} rel;

struct cc_upd {
    cc_upd_config cfg;
    char *platform, *channel, *version, *dir;
    cc_mutex mu;
    cc_cond cv;
    cc_thread thread;
    bool thread_started, stop;
    job *head, *tail;
    /* 调度 */
    bool scheduled, auto_download;
    int interval, retry_min, retry_max;
    uint64_t next_due; /* 单调时钟毫秒；0 = 没安排 */
    int check_failures;
    /* 状态 */
    int phase, last_result, fail;
    bool checking;
    bool has_rel;
    rel r;
    uint64_t done, total;
    char path[1024];
    char declined[64]; /* 用户取消下载的可选版本：不再自动下载 */
    bool required;     /* 服务端报过 426 / 42601：本次运行里有新版本一律按强制（同 Flutter upgradeRequired） */
    cc_net_cancel *cur; /* 进行中的操作（受 mu 保护；cancel 在锁内 fire） */
    int cur_kind;
};

static const char *const k_fail_names[] = {
    "none", "network", "no_package", "missing_checksum", "size_mismatch", "checksum_mismatch",
    "storage", "cancelled", "rejected", "no_release",
};

const char *cc_upd_fail_name(int fail) {
    if (fail < 0 || fail >= (int)(sizeof k_fail_names / sizeof k_fail_names[0])) return "unknown";
    return k_fail_names[fail];
}

static char *dup_str(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static void rel_free(rel *r) {
    free(r->url);
    free(r->key);
    free(r->notes);
    memset(r, 0, sizeof *r);
}

/* 深拷贝；内存不足时字符串字段为 NULL（下载地址缺失按 no_package 处理） */
static void rel_copy(rel *dst, const rel *src) {
    *dst = *src;
    dst->url = dup_str(src->url);
    dst->key = dup_str(src->key);
    dst->notes = dup_str(src->notes);
}

static bool rel_same(const rel *a, const rel *b) {
    return strcmp(a->id, b->id) == 0 && strcmp(a->version, b->version) == 0 && a->build == b->build &&
           strcmp(a->sha, b->sha) == 0 && a->size == b->size;
}

/* ---------------------------------------------------------------- 纯函数 */

int cc_upd_channel(const char *edition, const char *platform, bool arm64, char *out, size_t cap) {
    const char *base;
    if (!edition || !*edition || strcmp(edition, "normal") == 0) base = "stable";
    else if (strcmp(edition, "zh") == 0) base = "special";
    else if (strcmp(edition, "es") == 0) base = "es";
    else return CC_ERR_INVALID;
    bool mac = platform && strcmp(platform, "macos") == 0;
    int n = snprintf(out, cap, "%s%s", base, mac ? (arm64 ? "-macos-arm64" : "-macos-intel") : "");
    if (n < 0 || (size_t)n >= cap) {
        if (cap) out[0] = 0;
        return CC_ERR_TOO_BIG;
    }
    return 0;
}

bool cc_upd_build_is_arm64(void) {
#if defined(__aarch64__) || defined(__arm64__) || defined(_M_ARM64)
    return true;
#else
    return false;
#endif
}

static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

/* Flutter：value.trim().split(RegExp(r'[+\-]')).first，再按 '.' 切分，每段 int.tryParse 且非负。
 * 这里每段只收十进制数字（Dart 的 tryParse 还收 "0x" 十六进制，发布记录里不会出现），超出 int64 按解析失败。 */
static int parse_version(const char *s, int64_t *parts, int cap) {
    if (!s) return -1;
    const char *b = s, *e = s + strlen(s);
    while (b < e && is_space(*b)) b++;
    while (e > b && is_space(e[-1])) e--;
    const char *cut = b;
    while (cut < e && *cut != '+' && *cut != '-') cut++;
    if (cut == b) return -1;
    int n = 0;
    const char *p = b;
    for (;;) {
        const char *q = p;
        int64_t v = 0;
        while (q < cut && *q != '.') {
            if (*q < '0' || *q > '9') return -1;
            int d = *q - '0';
            if (v > (INT64_MAX - d) / 10) return -1;
            v = v * 10 + d;
            q++;
        }
        if (q == p || n >= cap) return -1;
        parts[n++] = v;
        if (q == cut) break;
        p = q + 1; /* 跳过 '.'；结尾的 '.' 留下空段，下一轮判失败 */
    }
    return n;
}

bool cc_upd_compare_versions(const char *a, const char *b, int *out) {
    int64_t x[32], y[32];
    int na = parse_version(a, x, 32), nb = parse_version(b, y, 32);
    if (na < 0 || nb < 0) return false;
    int n = na > nb ? na : nb;
    for (int i = 0; i < n; i++) {
        int64_t p = i < na ? x[i] : 0, q = i < nb ? y[i] : 0;
        if (p != q) {
            *out = p < q ? -1 : 1;
            return true;
        }
    }
    *out = 0;
    return true;
}

bool cc_upd_is_newer(const char *rel_version, int64_t rel_build, const char *cur_version, int64_t cur_build) {
    int c;
    if (!cc_upd_compare_versions(rel_version, cur_version, &c)) return false;
    if (c != 0) return c > 0;
    return rel_build > cur_build;
}

void cc_upd_package_ext(const char *src, char out[16]) {
    out[0] = 0;
    if (!src) return;
    size_t end = strcspn(src, "?#");
    size_t dot = end, slash = 0;
    bool has_slash = false;
    for (size_t i = 0; i < end; i++) {
        if (src[i] == '.') dot = i;
        if (src[i] == '/') {
            slash = i;
            has_slash = true;
        }
    }
    if (dot == end || (has_slash && dot < slash)) return;
    size_t n = end - dot - 1;
    if (n == 0 || n > 8) return;
    for (size_t i = 0; i < n; i++) {
        char c = src[dot + 1 + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
            out[0] = 0;
            return;
        }
        out[i] = c;
    }
    out[n] = 0;
}

int64_t cc_upd_backoff_ms(int n, int retry_min, int retry_max, int interval) {
    int64_t v = retry_min > 0 ? retry_min : 1;
    for (int i = 1; i < n && v < retry_max; i++) v *= 2;
    if (v > retry_max) v = retry_max;
    if (interval > 0 && v > interval) v = interval;
    return v;
}

/* ---------------------------------------------------------------- 发布记录 */

/* 去首尾空白后非空、且放得下（cap 含结尾 0）的字符串；否则 false */
static bool text_field(const cj_val *v, char *out, size_t cap) {
    const char *s = cj_get_str(v);
    if (!s) return false;
    const char *b = s, *e = s + strlen(s);
    while (b < e && is_space(*b)) b++;
    while (e > b && is_space(e[-1])) e--;
    size_t n = (size_t)(e - b);
    if (n == 0 || n >= cap) return false;
    memcpy(out, b, n);
    out[n] = 0;
    return true;
}

static char *text_dup(const cj_val *v) {
    const char *s = cj_get_str(v);
    if (!s) return NULL;
    const char *b = s, *e = s + strlen(s);
    while (b < e && is_space(*b)) b++;
    while (e > b && is_space(e[-1])) e--;
    if (e == b) return NULL;
    char *p = malloc((size_t)(e - b) + 1);
    if (!p) return NULL;
    memcpy(p, b, (size_t)(e - b));
    p[e - b] = 0;
    return p;
}

/* 同 Flutter UpdateRelease.tryParse：id 与 version 必需；build_number 不是整数按 0；checksum 须为 64 位十六进制 */
static bool parse_release(const cj_val *v, rel *out) {
    memset(out, 0, sizeof *out);
    if (!cj_is_obj(v)) return false;
    if (!text_field(cj_obj_get(v, "id"), out->id, sizeof out->id)) return false;
    if (!text_field(cj_obj_get(v, "version"), out->version, sizeof out->version)) return false;
    const cj_val *b = cj_obj_get(v, "build_number");
    out->build = cj_is_int(b) ? cj_get_sint(b) : 0;
    const cj_val *m = cj_obj_get(v, "mandatory");
    out->mandatory = cj_is_bool(m) && cj_get_bool(m);
    const cj_val *sz = cj_obj_get(v, "file_size");
    out->size = cj_is_int(sz) && cj_get_sint(sz) > 0 ? (uint64_t)cj_get_sint(sz) : 0;
    char sum[80];
    if (text_field(cj_obj_get(v, "checksum"), sum, sizeof sum) && strlen(sum) == 64) {
        bool ok = true;
        for (int i = 0; i < 64 && ok; i++) {
            char c = sum[i];
            if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
            ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            sum[i] = c;
        }
        if (ok) memcpy(out->sha, sum, 65);
    }
    out->url = text_dup(cj_obj_get(v, "download_url"));
    out->key = text_dup(cj_obj_get(v, "download_key"));
    out->notes = text_dup(cj_obj_get(v, "release_notes"));
    cc_upd_package_ext(out->url ? out->url : out->key, out->ext);
    return true;
}

static void write_release(cj_writer *w, const rel *r) {
    cj_w_obj_begin(w);
    cj_w_key(w, "id");
    cj_w_str(w, r->id);
    cj_w_key(w, "version");
    cj_w_str(w, r->version);
    cj_w_key(w, "build_number");
    cj_w_int(w, r->build);
    cj_w_key(w, "mandatory");
    cj_w_bool(w, r->mandatory);
    cj_w_key(w, "file_size");
    if (r->size) cj_w_uint(w, r->size);
    else cj_w_null(w);
    cj_w_key(w, "sha256");
    cj_w_str(w, r->sha[0] ? r->sha : NULL);
    cj_w_key(w, "release_notes");
    cj_w_str(w, r->notes);
    cj_w_key(w, "package_ext");
    cj_w_str(w, r->ext);
    cj_w_obj_end(w);
}

/* ---------------------------------------------------------------- 事件 */

static void emit(cc_upd *u, uint32_t kind, cc_req req, int32_t code, const char *message, cj_writer *w) {
    char *payload = cj_w_finish(w, NULL);
    u->cfg.emit(u->cfg.ctx, kind, req, code, message && *message ? dup_str(message) : NULL, payload);
}

static const char *result_name(int r) {
    switch (r) {
    case CC_UPDATE_RESULT_NONE: return "none";
    case CC_UPDATE_RESULT_OPTIONAL: return "optional";
    case CC_UPDATE_RESULT_MANDATORY: return "mandatory";
    default: return "failed";
    }
}

/* 调用方持 mu */
static int64_t next_in_locked(cc_upd *u) {
    if (!u->scheduled) return -1;
    if (!u->next_due) return u->checking ? 0 : -1; /* 定时检查正在进行：下一次就是现在（复核 #6a） */
    uint64_t now = cc_now_ms();
    return u->next_due > now ? (int64_t)(u->next_due - now) : 0;
}

/* ---------------------------------------------------------------- 检查 */

typedef struct {
    int result;
    int server_has; /* -1 不知道 */
    bool have_rel;
    bool required; /* 发请求时 u->required 的快照 */
    rel r;
    int fail;   /* CC_FAIL_*（检查失败时） */
    long status;
    char message[512];
} check_out;

static void run_request_check(cc_upd *u, cc_net_cancel *cancel, check_out *o) {
    memset(o, 0, sizeof *o);
    o->server_has = -1;
    cc_mutex_lock(&u->mu);
    o->required = u->required;
    cc_mutex_unlock(&u->mu);
    char build[24] = "";
    if (u->cfg.build > 0) snprintf(build, sizeof build, "%d", u->cfg.build);
    cc_api_kv q[4] = {
        { "platform", u->platform },
        { "channel", u->channel },
        { "current_version", u->version && *u->version ? u->version : NULL },
        { "current_build", build[0] ? build : NULL },
    };
    cc_api_req ar;
    memset(&ar, 0, sizeof ar);
    ar.path = "/versions/latest";
    ar.query = q;
    ar.nquery = 4;
    ar.cancel = cancel;
    cc_api_result r;
    int rc = cc_api_call(u->cfg.api, &ar, &r);
    o->status = r.status;
    if (rc != 0 || !cj_is_obj(r.payload)) {
        o->result = CC_UPDATE_RESULT_FAILED;
        o->fail = rc != 0 ? r.fail : CC_FAIL_DECODING;
        snprintf(o->message, sizeof o->message, "%s", rc != 0 ? r.message : "版本信息格式无效");
        cc_api_result_free(&r);
        return;
    }
    const cj_val *hu = cj_obj_get(r.payload, "has_update");
    if (cj_is_bool(hu)) o->server_has = cj_get_bool(hu) ? 1 : 0;
    const cj_val *v = cj_obj_get(r.payload, "version");
    /* 同 Flutter：没有 version 或缺必需字段都按“没有可更新的版本” */
    o->have_rel = v && !cj_is_null(v) && parse_release(v, &o->r);
    if (v && !cj_is_null(v) && !o->have_rel) cc_log(CC_LOG_WARN, "update", "latest version record malformed");
    cc_api_result_free(&r);
    if (o->have_rel && cc_upd_is_newer(o->r.version, o->r.build, u->version, u->cfg.build))
        o->result = o->r.mandatory || o->required ? CC_UPDATE_RESULT_MANDATORY : CC_UPDATE_RESULT_OPTIONAL;
    else
        o->result = CC_UPDATE_RESULT_NONE;
}

static void run_download(cc_upd *u, cc_req req, cc_net_cancel *cancel, bool explicit_req);

static void run_check(cc_upd *u, cc_req req, bool manual, cc_net_cancel *cancel) {
    cc_mutex_lock(&u->mu);
    u->checking = true;
    cc_mutex_unlock(&u->mu);
    check_out o;
    run_request_check(u, cancel, &o);
    bool cancelled = o.result == CC_UPDATE_RESULT_FAILED && o.fail == CC_FAIL_CANCELLED;
    bool want_dl = false;
    cc_mutex_lock(&u->mu);
    u->checking = false;
    u->last_result = o.result;
    if (o.result == CC_UPDATE_RESULT_FAILED) {
        if (!cancelled) u->check_failures++;
    } else {
        u->check_failures = 0;
    }
    if (u->scheduled) {
        int64_t wait = o.result == CC_UPDATE_RESULT_FAILED
                           ? cc_upd_backoff_ms(u->check_failures > 0 ? u->check_failures : 1, u->retry_min,
                                               u->retry_max, u->interval)
                           : u->interval;
        u->next_due = cc_now_ms() + (uint64_t)wait;
    }
    if (o.result == CC_UPDATE_RESULT_NONE) {
        u->phase = CC_UPDATE_UP_TO_DATE;
        if (u->has_rel) rel_free(&u->r);
        u->has_rel = false;
        u->done = u->total = 0;
        u->path[0] = 0;
        u->fail = CC_UPDATE_FAIL_NONE;
    } else if (o.result != CC_UPDATE_RESULT_FAILED) {
        if (u->has_rel && rel_same(&u->r, &o.r) && (u->phase == CC_UPDATE_READY || u->phase == CC_UPDATE_FAILED)) {
            /* 同一个包：保留下载状态，其余字段换成最新的（强制与否由服务端按构建号累计判断，下载地址也可能换了） */
            rel fresh;
            rel_copy(&fresh, &o.r);
            rel_free(&u->r);
            u->r = fresh;
        } else {
            if (u->has_rel) rel_free(&u->r);
            rel_copy(&u->r, &o.r);
            u->has_rel = true;
            u->phase = CC_UPDATE_AVAILABLE;
            u->done = 0;
            u->total = o.r.size;
            u->path[0] = 0;
            u->fail = CC_UPDATE_FAIL_NONE;
        }
        bool must = u->r.mandatory || u->required;
        bool declined = !must && strcmp(u->declined, u->r.id) == 0;
        want_dl = (u->phase == CC_UPDATE_AVAILABLE || u->phase == CC_UPDATE_FAILED) && !u->stop &&
                  (must || (u->auto_download && !declined));
    }
    int64_t next = next_in_locked(u);
    cc_mutex_unlock(&u->mu);

    if (o.result == CC_UPDATE_RESULT_FAILED)
        cc_log(cancelled ? CC_LOG_INFO : CC_LOG_WARN, "update", "check failed kind=%s status=%ld channel=%s",
               cc_api_fail_name(o.fail), o.status, u->channel);
    else
        cc_log(CC_LOG_INFO, "update", "check result=%s channel=%s latest=%s+%lld current=%s+%d", result_name(o.result),
               u->channel, o.have_rel ? o.r.version : "-", o.have_rel ? (long long)o.r.build : 0LL,
               u->version ? u->version : "", u->cfg.build);

    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "result");
    cj_w_str(&w, result_name(o.result));
    cj_w_key(&w, "manual");
    cj_w_bool(&w, manual);
    cj_w_key(&w, "channel");
    cj_w_str(&w, u->channel);
    cj_w_key(&w, "current_version");
    cj_w_str(&w, u->version ? u->version : "");
    cj_w_key(&w, "current_build");
    cj_w_int(&w, u->cfg.build);
    cj_w_key(&w, "server_has_update");
    if (o.server_has < 0) cj_w_null(&w);
    else cj_w_bool(&w, o.server_has == 1);
    cj_w_key(&w, "release");
    if (o.have_rel) write_release(&w, &o.r);
    else cj_w_null(&w);
    cj_w_key(&w, "fail");
    cj_w_str(&w, o.result == CC_UPDATE_RESULT_FAILED ? cc_api_fail_name(o.fail) : NULL);
    cj_w_key(&w, "status");
    cj_w_int(&w, o.status);
    cj_w_key(&w, "next_check_ms");
    cj_w_int(&w, next);
    cj_w_obj_end(&w);
    emit(u, CC_EV_UPDATE_CHECKED, req, o.result, o.result == CC_UPDATE_RESULT_FAILED ? o.message : NULL, &w);
    if (o.have_rel) rel_free(&o.r);
    if (want_dl) run_download(u, 0, cancel, false);
}

/* ---------------------------------------------------------------- 下载 */

typedef struct {
    cc_upd *u;
    cc_req req;
    const rel *r;
} prog_ctx;

static void on_progress(void *p, uint64_t done, uint64_t total) {
    prog_ctx *pc = p;
    cc_upd *u = pc->u;
    cc_mutex_lock(&u->mu);
    u->done = done;
    if (total) u->total = total;
    cc_mutex_unlock(&u->mu);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "done");
    cj_w_uint(&w, done);
    cj_w_key(&w, "total");
    cj_w_uint(&w, total);
    cj_w_key(&w, "version");
    cj_w_str(&w, pc->r->version);
    cj_w_key(&w, "build_number");
    cj_w_int(&w, pc->r->build);
    cj_w_obj_end(&w);
    emit(u, CC_EV_UPDATE_PROGRESS, pc->req, 0, NULL, &w);
}

/* 同 Flutter：有协议且主机非空（这里只收 http / https） */
static bool is_http_url(const char *s) {
    if (!s) return false;
    size_t k = strncmp(s, "https://", 8) == 0 ? 8 : strncmp(s, "http://", 7) == 0 ? 7 : 0;
    return k && s[k] && s[k] != '/' && s[k] != '?' && s[k] != '#';
}

/* 用发布记录 ID 向服务端换下载地址（GET /versions/download?id=…）。成功返回 0 并写 *url（调用方 free）。 */
static int resolve_url(cc_upd *u, const rel *r, cc_net_cancel *cancel, char **url, int *fail, char *msg, size_t cap) {
    cc_api_kv q[1] = { { "id", r->id } };
    cc_api_req ar;
    memset(&ar, 0, sizeof ar);
    ar.path = "/versions/download";
    ar.query = q;
    ar.nquery = 1;
    ar.cancel = cancel;
    cc_api_result res;
    int rc = cc_api_call(u->cfg.api, &ar, &res);
    int out = 0;
    if (rc != 0) {
        *fail = res.fail == CC_FAIL_CANCELLED   ? CC_UPDATE_FAIL_CANCELLED
                : res.fail == CC_FAIL_NOT_FOUND ? CC_UPDATE_FAIL_NO_PACKAGE
                                                : CC_UPDATE_FAIL_NETWORK;
        snprintf(msg, cap, "%s", res.message);
        out = res.net_err ? res.net_err : CC_ERR_REJECTED;
    } else {
        const char *s = cj_get_str(cj_obj_get(res.payload, "download_url"));
        if (is_http_url(s)) {
            *url = dup_str(s);
            if (!*url) {
                *fail = CC_UPDATE_FAIL_STORAGE;
                snprintf(msg, cap, "内存不足");
                out = CC_ERR_NOMEM;
            }
        } else {
            *fail = CC_UPDATE_FAIL_NO_PACKAGE;
            snprintf(msg, cap, "服务端没有给出下载地址");
            out = CC_ERR_PROTOCOL;
        }
    }
    cc_api_result_free(&res);
    return out;
}

typedef struct {
    char keep[160];
    char names[32][160];
    int n;
} sweep_ctx;

static int collect_dir(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)size;
    sweep_ctx *s = user;
    if (is_dir && strcmp(name, s->keep) != 0 && s->n < 32 && strlen(name) < sizeof s->names[0])
        snprintf(s->names[s->n++], sizeof s->names[0], "%s", name);
    return 0;
}

/* 删掉其他版本留下的目录（同 Flutter _cleanOldPackages） */
static void sweep_old(cc_upd *u, const char *keep) {
    sweep_ctx *s = calloc(1, sizeof *s);
    if (!s) return;
    snprintf(s->keep, sizeof s->keep, "%s", keep);
    cc_dir_list(u->dir, collect_dir, s);
    for (int i = 0; i < s->n; i++) {
        char p[1200];
        snprintf(p, sizeof p, "%s" PATH_SEP "%s", u->dir, s->names[i]);
        cc_path_remove_tree(p);
    }
    free(s);
}

/* 目录 <版本>+<构建号> 归属于哪个包：记在 release.sha256 里。同版本同构建号重新发了包（SHA 变了）或没有记录时，
 * 目录里的 .part / 安装包都不是这个包的：清空后再用，避免拿旧前缀续传必然校验失败（复核 #2）。 */
static int bind_dir(const char *subdir, const char *sha) {
    char mk[1300];
    snprintf(mk, sizeof mk, "%s" PATH_SEP "release.sha256", subdir);
    char *d = NULL;
    size_t n = 0;
    bool same = cc_file_read_all(mk, 128, &d, &n) == 0 && n == 64 && memcmp(d, sha, 64) == 0;
    free(d);
    if (same) return 0;
    if (cc_path_remove_tree(subdir) != 0 && cc_path_exists(subdir)) return CC_ERR_IO;
    if (cc_path_mkdirs(subdir) != 0) return CC_ERR_IO;
    cc_file *f = NULL;
    int rc = cc_file_open(mk, &f);
    if (rc == 0) rc = cc_file_write_at(f, 0, sha, 64);
    if (rc == 0) rc = cc_file_truncate(f, 64);
    cc_file_close(f);
    return rc;
}

static void run_download(cc_upd *u, cc_req req, cc_net_cancel *cancel, bool explicit_req) {
    rel r;
    cc_mutex_lock(&u->mu);
    if (!u->has_rel) {
        cc_mutex_unlock(&u->mu);
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "ok");
        cj_w_bool(&w, false);
        cj_w_key(&w, "fail");
        cj_w_str(&w, cc_upd_fail_name(CC_UPDATE_FAIL_NO_RELEASE));
        cj_w_obj_end(&w);
        emit(u, CC_EV_UPDATE_DOWNLOADED, req, CC_ERR_INVALID, "没有可下载的新版本", &w);
        return;
    }
    rel_copy(&r, &u->r);
    u->cur_kind = JOB_DOWNLOAD;
    if (explicit_req) u->declined[0] = 0;
    u->phase = CC_UPDATE_DOWNLOADING;
    u->done = 0;
    u->total = r.size;
    u->fail = CC_UPDATE_FAIL_NONE;
    u->path[0] = 0;
    cc_mutex_unlock(&u->mu);

    int fail = CC_UPDATE_FAIL_NONE, rc = 0;
    char msg[256] = "";
    bool reused = false;
    char sub[160], path[1200] = "";
    uint64_t size = 0;
    char *url = NULL;
    snprintf(sub, sizeof sub, "%s+%lld", r.version, (long long)r.build);
    for (char *p = sub; *p; p++) {
        char c = *p;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
              c == '+' || c == '-'))
            *p = '_';
    }
    if (!r.sha[0]) {
        fail = CC_UPDATE_FAIL_MISSING_CHECKSUM;
        rc = CC_ERR_INVALID;
        snprintf(msg, sizeof msg, "发布记录没有 SHA-256");
    } else if (!u->dir) {
        fail = CC_UPDATE_FAIL_STORAGE;
        rc = CC_ERR_IO;
        snprintf(msg, sizeof msg, "没有数据目录");
    } else {
        char subdir[1200];
        snprintf(subdir, sizeof subdir, "%s" PATH_SEP "%s", u->dir, sub);
        snprintf(path, sizeof path, "%s" PATH_SEP "package%s%s", subdir, r.ext[0] ? "." : "", r.ext);
        if (cc_path_mkdirs(subdir) != 0 || bind_dir(subdir, r.sha) != 0) {
            fail = CC_UPDATE_FAIL_STORAGE;
            rc = CC_ERR_IO;
            snprintf(msg, sizeof msg, "无法创建下载目录");
        }
    }
    /* 已下好的文件：校验通过直接复用，不过删除重下 */
    if (!fail && cc_path_exists(path)) {
        char hex[65];
        uint64_t have = 0;
        if (cc_xfer_file_sha256(path, hex, &have) == 0 && strcmp(hex, r.sha) == 0 && (!r.size || have == r.size)) {
            reused = true;
            size = have;
        } else {
            cc_path_remove(path);
        }
    }
    if (!fail && !reused) {
        bool from_api = false, retried = false;
        if (is_http_url(r.url)) {
            url = dup_str(r.url);
            if (!url) {
                fail = CC_UPDATE_FAIL_STORAGE;
                rc = CC_ERR_NOMEM;
            }
        } else if (r.key) {
            rc = resolve_url(u, &r, cancel, &url, &fail, msg, sizeof msg);
            from_api = true;
        } else {
            fail = CC_UPDATE_FAIL_NO_PACKAGE;
            rc = CC_ERR_INVALID;
            snprintf(msg, sizeof msg, "发布记录没有下载地址");
        }
        while (!fail) {
            prog_ctx pc = { u, req, &r };
            cc_xfer_dl_job job;
            memset(&job, 0, sizeof job);
            job.url = url;
            job.dest_path = path;
            job.expected_size = r.size;
            job.expected_sha256 = r.sha;
            job.max_size = r.size ? r.size : UNKNOWN_SIZE_CAP;
            job.stall_ms = u->cfg.stall_ms > 0 ? u->cfg.stall_ms : 60000;
            job.cancel = cancel;
            job.progress = on_progress;
            job.progress_ctx = &pc;
            job.progress_interval_ms = u->cfg.progress_interval_ms > 0 ? u->cfg.progress_interval_ms : 200;
            cc_xfer_result xr;
            rc = cc_xfer_download(u->cfg.net, &job, &xr);
            snprintf(msg, sizeof msg, "%s", xr.error);
            if (rc == CC_ERR_EXPIRED && !retried && r.key) {
                /* 签名地址过期：换一次新地址再下（.part 保留，续传） */
                retried = true;
                free(url);
                url = NULL;
                rc = resolve_url(u, &r, cancel, &url, &fail, msg, sizeof msg);
                from_api = true;
                continue;
            }
            (void)from_api;
            if (rc == 0) {
                size = r.size;
                if (!size) {
                    char hex[65];
                    cc_xfer_file_sha256(path, hex, &size);
                }
            } else if (rc == CC_ERR_CORRUPT) {
                /* transfer.c 的大小不符说明以“大小不符”开头（test_update_download 守着这个约定） */
                fail = strncmp(xr.error, "大小不符", strlen("大小不符")) == 0 ? CC_UPDATE_FAIL_SIZE_MISMATCH
                                                                                : CC_UPDATE_FAIL_CHECKSUM_MISMATCH;
            } else if (rc == CC_ERR_TOO_BIG) {
                fail = CC_UPDATE_FAIL_SIZE_MISMATCH;
                char part[1300];
                snprintf(part, sizeof part, "%s.part", path);
                cc_path_remove(part);
            } else if (rc == CC_ERR_ABORTED) {
                fail = cc_net_cancel_fired(cancel) ? CC_UPDATE_FAIL_CANCELLED : CC_UPDATE_FAIL_NETWORK;
            } else if (rc == CC_ERR_IO || rc == CC_ERR_NOMEM) {
                fail = CC_UPDATE_FAIL_STORAGE;
            } else if (rc == CC_ERR_EXPIRED || rc == CC_ERR_REJECTED) {
                fail = CC_UPDATE_FAIL_REJECTED;
            } else {
                fail = CC_UPDATE_FAIL_NETWORK;
            }
            break;
        }
    }
    free(url);
    if (fail == CC_UPDATE_FAIL_NONE && rc != 0) fail = CC_UPDATE_FAIL_NETWORK;
    if (fail == CC_UPDATE_FAIL_CANCELLED) {
        rc = CC_ERR_ABORTED;
        snprintf(msg, sizeof msg, "已取消");
    }

    cc_mutex_lock(&u->mu);
    bool mandatory = (u->has_rel ? u->r.mandatory : r.mandatory) || u->required;
    if (!fail) {
        u->phase = CC_UPDATE_READY;
        u->done = u->total = size;
        snprintf(u->path, sizeof u->path, "%s", path);
    } else {
        u->phase = CC_UPDATE_FAILED;
        if (fail == CC_UPDATE_FAIL_CANCELLED && !mandatory) snprintf(u->declined, sizeof u->declined, "%s", r.id);
    }
    u->fail = fail;
    cc_mutex_unlock(&u->mu);

    if (fail)
        cc_log(fail == CC_UPDATE_FAIL_CANCELLED ? CC_LOG_INFO : CC_LOG_WARN, "update", "download %s+%lld failed: %s (%s)",
               r.version, (long long)r.build, cc_upd_fail_name(fail), msg);
    else
        cc_log(CC_LOG_INFO, "update", "download %s+%lld ready size=%llu reused=%d", r.version, (long long)r.build,
               (unsigned long long)size, reused ? 1 : 0);
    if (!fail) sweep_old(u, sub);

    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "ok");
    cj_w_bool(&w, !fail);
    cj_w_key(&w, "fail");
    cj_w_str(&w, fail ? cc_upd_fail_name(fail) : NULL);
    cj_w_key(&w, "path");
    cj_w_str(&w, fail ? NULL : path);
    cj_w_key(&w, "size");
    cj_w_uint(&w, fail ? 0 : size);
    cj_w_key(&w, "sha256");
    cj_w_str(&w, r.sha);
    cj_w_key(&w, "version");
    cj_w_str(&w, r.version);
    cj_w_key(&w, "build_number");
    cj_w_int(&w, r.build);
    cj_w_key(&w, "mandatory");
    cj_w_bool(&w, mandatory);
    cj_w_key(&w, "reused");
    cj_w_bool(&w, reused);
    cj_w_obj_end(&w);
    emit(u, CC_EV_UPDATE_DOWNLOADED, req, fail ? (rc ? rc : CC_ERR_NETWORK) : 0, fail ? msg : NULL, &w);
    rel_free(&r);
}

/* ---------------------------------------------------------------- 线程 */

static void worker(void *p) {
    cc_upd *u = p;
    cc_mutex_lock(&u->mu);
    while (!u->stop) {
        int kind = 0;
        cc_req req = 0;
        uint64_t now = cc_now_ms();
        if (u->head) {
            job *j = u->head;
            u->head = j->next;
            if (!u->head) u->tail = NULL;
            kind = j->kind;
            req = j->req;
            free(j);
        } else if (u->scheduled && u->next_due && now >= u->next_due) {
            kind = JOB_CHECK;
            u->next_due = 0;
        } else {
            if (u->scheduled && u->next_due) {
                uint64_t wait = u->next_due - now;
                cc_cond_timedwait(&u->cv, &u->mu, (uint32_t)(wait > 3600000 ? 3600000 : wait));
            } else {
                cc_cond_wait(&u->cv, &u->mu);
            }
            continue;
        }
        cc_net_cancel *cancel = cc_net_cancel_new(); /* 内存不足时为 NULL：照常执行，只是取消不了 */
        u->cur = cancel;
        u->cur_kind = kind;
        cc_mutex_unlock(&u->mu);
        if (kind == JOB_CHECK) run_check(u, req, req != 0, cancel);
        else run_download(u, req, cancel, true);
        cc_mutex_lock(&u->mu);
        u->cur = NULL; /* 之后 cancel 找不到它，可以释放 */
        u->cur_kind = 0;
        cc_net_cancel_free(cancel);
    }
    cc_mutex_unlock(&u->mu);
}

/* 调用方持 mu */
static int ensure_thread(cc_upd *u) {
    if (u->thread_started) return 0;
    if (cc_thread_start(&u->thread, worker, u) != 0) return CC_ERR_NOMEM;
    u->thread_started = true;
    return 0;
}

cc_upd *cc_upd_create(const cc_upd_config *cfg) {
    if (!cfg || !cfg->net || !cfg->api || !cfg->platform || !cfg->channel || !*cfg->channel || !cfg->emit) return NULL;
    cc_upd *u = calloc(1, sizeof *u);
    if (!u) return NULL;
    u->cfg = *cfg;
    u->platform = dup_str(cfg->platform);
    u->channel = dup_str(cfg->channel);
    u->version = dup_str(cfg->version ? cfg->version : "");
    u->dir = cfg->dir && *cfg->dir ? dup_str(cfg->dir) : NULL;
    if (!u->platform || !u->channel || !u->version || (cfg->dir && *cfg->dir && !u->dir)) {
        free(u->platform);
        free(u->channel);
        free(u->version);
        free(u->dir);
        free(u);
        return NULL;
    }
    u->cfg.platform = u->cfg.channel = u->cfg.version = u->cfg.dir = NULL;
    cc_mutex_init(&u->mu);
    cc_cond_init(&u->cv);
    u->last_result = -1;
    u->auto_download = true;
    u->interval = DEF_INTERVAL;
    u->retry_min = DEF_RETRY_MIN;
    u->retry_max = DEF_RETRY_MAX;
    return u;
}

void cc_upd_destroy(cc_upd *u) {
    if (!u) return;
    cc_mutex_lock(&u->mu);
    u->stop = true;
    if (u->cur) cc_net_cancel_fire(u->cur);
    cc_cond_broadcast(&u->cv);
    bool started = u->thread_started;
    cc_mutex_unlock(&u->mu);
    if (started) cc_thread_join(&u->thread);
    for (job *j = u->head; j;) {
        job *next = j->next;
        free(j);
        j = next;
    }
    if (u->has_rel) rel_free(&u->r);
    cc_cond_destroy(&u->cv);
    cc_mutex_destroy(&u->mu);
    free(u->platform);
    free(u->channel);
    free(u->version);
    free(u->dir);
    free(u);
}

int cc_upd_start(cc_upd *u, const cc_update_opts *opts) {
    if (!u) return CC_ERR_INVALID;
    cc_update_opts o;
    if (opts) o = *opts;
    else cc_update_opts_defaults(&o);
    cc_mutex_lock(&u->mu);
    u->interval = o.interval_ms > 0 ? o.interval_ms : DEF_INTERVAL;
    u->retry_min = o.retry_min_ms > 0 ? o.retry_min_ms : DEF_RETRY_MIN;
    u->retry_max = o.retry_max_ms > 0 ? o.retry_max_ms : DEF_RETRY_MAX;
    if (u->retry_max < u->retry_min) u->retry_max = u->retry_min;
    u->auto_download = o.auto_download;
    u->scheduled = o.start_delay_ms >= 0;
    u->check_failures = 0;
    u->next_due = u->scheduled ? cc_now_ms() + (uint64_t)(o.start_delay_ms > 0 ? o.start_delay_ms : DEF_START_DELAY) : 0;
    int rc = ensure_thread(u);
    cc_cond_signal(&u->cv);
    cc_mutex_unlock(&u->mu);
    return rc;
}

void cc_upd_stop(cc_upd *u) {
    if (!u) return;
    cc_mutex_lock(&u->mu);
    u->scheduled = false;
    u->next_due = 0;
    cc_mutex_unlock(&u->mu);
}

static int enqueue(cc_upd *u, int kind, cc_req req) {
    job *j = calloc(1, sizeof *j);
    if (!j) return CC_ERR_NOMEM;
    j->kind = kind;
    j->req = req;
    cc_mutex_lock(&u->mu);
    int rc = u->stop ? CC_ERR_ABORTED : ensure_thread(u); /* 销毁中不再起线程、不再排任务 */
    if (rc == 0) {
        if (u->tail) u->tail->next = j;
        else u->head = j;
        u->tail = j;
        cc_cond_signal(&u->cv);
    }
    cc_mutex_unlock(&u->mu);
    if (rc != 0) free(j);
    return rc;
}

void cc_upd_set_auto_download(cc_upd *u, bool on) {
    if (!u) return;
    cc_mutex_lock(&u->mu);
    bool was = u->auto_download;
    u->auto_download = on;
    bool start = on && !was && u->has_rel && u->phase == CC_UPDATE_AVAILABLE && strcmp(u->declined, u->r.id) != 0;
    cc_mutex_unlock(&u->mu);
    if (start) enqueue(u, JOB_DOWNLOAD, 0);
}

void cc_upd_upgrade_required(cc_upd *u) {
    if (!u) return;
    cc_mutex_lock(&u->mu);
    bool was = u->required;
    u->required = true;
    cc_mutex_unlock(&u->mu);
    if (!was) {
        cc_log(CC_LOG_WARN, "update", "server requires upgrade, checking now");
        enqueue(u, JOB_CHECK, 0); /* 只在第一次标记时查一次；之后由调度或界面触发 */
    }
}

int cc_upd_check(cc_upd *u, cc_req req) { return u ? enqueue(u, JOB_CHECK, req) : CC_ERR_INVALID; }
int cc_upd_download(cc_upd *u, cc_req req) { return u ? enqueue(u, JOB_DOWNLOAD, req) : CC_ERR_INVALID; }

bool cc_upd_cancel(cc_upd *u) {
    if (!u) return false;
    job *dropped = NULL, **tail = &dropped;
    cc_mutex_lock(&u->mu);
    bool any = false;
    if (u->cur) {
        cc_net_cancel_fire(u->cur);
        /* 结果事件已发出、worker 还没清 cur 的窗口里不算“取消了什么”（复核 #4） */
        any = u->checking || u->phase == CC_UPDATE_DOWNLOADING;
    }
    for (job **pp = &u->head; *pp;) {
        job *j = *pp;
        if (j->kind == JOB_DOWNLOAD) {
            *pp = j->next;
            j->next = NULL;
            *tail = j;
            tail = &j->next;
            any = true;
        } else {
            pp = &j->next;
        }
    }
    u->tail = NULL;
    for (job *j = u->head; j; j = j->next) u->tail = j;
    cc_mutex_unlock(&u->mu);
    while (dropped) {
        job *j = dropped;
        dropped = j->next;
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "ok");
        cj_w_bool(&w, false);
        cj_w_key(&w, "fail");
        cj_w_str(&w, cc_upd_fail_name(CC_UPDATE_FAIL_CANCELLED));
        cj_w_obj_end(&w);
        emit(u, CC_EV_UPDATE_DOWNLOADED, j->req, CC_ERR_ABORTED, "已取消", &w);
        free(j);
    }
    return any;
}

void cc_upd_status(cc_upd *u, cc_update_status *out) {
    memset(out, 0, sizeof *out);
    out->last_result = -1;
    out->next_check_ms = -1;
    if (!u) return;
    cc_mutex_lock(&u->mu);
    out->phase = u->phase;
    out->checking = u->checking;
    out->scheduled = u->scheduled;
    out->last_result = u->last_result;
    out->fail = u->fail;
    out->check_failures = u->check_failures;
    out->next_check_ms = next_in_locked(u);
    snprintf(out->channel, sizeof out->channel, "%s", u->channel);
    out->has_release = u->has_rel;
    if (u->has_rel) {
        snprintf(out->release_id, sizeof out->release_id, "%s", u->r.id);
        snprintf(out->version, sizeof out->version, "%s", u->r.version);
        out->build_number = u->r.build > INT32_MAX ? INT32_MAX : u->r.build < INT32_MIN ? INT32_MIN : (int)u->r.build;
        out->mandatory = u->r.mandatory || u->required; /* 服务端报过 426：按强制 */
        out->file_size = u->r.size;
        memcpy(out->sha256, u->r.sha, sizeof out->sha256);
    }
    out->done = u->done;
    out->total = u->total;
    snprintf(out->path, sizeof out->path, "%s", u->path);
    cc_mutex_unlock(&u->mu);
}

void cc_update_opts_defaults(cc_update_opts *out) {
    if (!out) return;
    out->start_delay_ms = DEF_START_DELAY;
    out->interval_ms = DEF_INTERVAL;
    out->retry_min_ms = DEF_RETRY_MIN;
    out->retry_max_ms = DEF_RETRY_MAX;
    out->auto_download = true;
}
