/* 发送管线（022 T082），规则见 send.h。 */
#include "send.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/time.h>
#endif

#include "crypto.h"
#include "db.h"
#include "json.h"
#include "thread.h"
#include "timeline.h"
#include "utf8.h"

/* ---------------------------------------------------------------- 常量 */

#define SEND_TIMEOUT_MS 15000
#define SEND_BACKOFF_MS 500
#define SEND_ATTEMPTS 3
#define SEND_AUTO_MAX_AGE_US (24LL * 3600 * 1000000) /* 超过这么久的不确定待发行不在就绪时自动重发 */
#define SEND_MAX_THREADS 16  /* 发送线程上限：按需启动（有可发的作业而没有空闲线程时），空闲 SEND_IDLE_MS 后退出 */
#define SEND_IDLE_MS 30000
#define SEND_AUTO_INFLIGHT 1 /* 对账作业同时最多发几条（其余线程留给用户新发的消息） */
#define SEND_TEXT_MAX (64 * 1024)  /* 正文上限（字节，保护本地；服务端另有校验） */
#define SEND_ATT_MAX 32            /* 附件个数上限（同上） */
#define SEND_STR_MAX 1024          /* 附件 key、name、mime、token 等单个字符串上限 */

static int g_timeout = SEND_TIMEOUT_MS, g_backoff = SEND_BACKOFF_MS, g_attempts = SEND_ATTEMPTS, g_idle = SEND_IDLE_MS;

void cc_send_test_idle_ms(int ms) { g_idle = ms > 0 ? ms : SEND_IDLE_MS; }

void cc_send_test_limits(int timeout_ms, int backoff_ms, int max_attempts) {
    if (timeout_ms > 0) g_timeout = timeout_ms;
    if (backoff_ms > 0) g_backoff = backoff_ms;
    if (max_attempts > 0) g_attempts = max_attempts;
}

void cc_send_test_reset_limits(void) {
    g_timeout = SEND_TIMEOUT_MS;
    g_backoff = SEND_BACKOFF_MS;
    g_attempts = SEND_ATTEMPTS;
    g_idle = SEND_IDLE_MS;
}

enum { KIND_MESSAGE = 0, KIND_FORWARD = 1 };

/* ---------------------------------------------------------------- 结构 */

typedef struct snd_item {
    struct snd_item *next;
    char *room, *lid;
    int kind;       /* KIND_* */
    char *body;     /* 请求体（不含幂等键） */
    char *json;     /* 本地行（MessageResponse 形状，带 "_send"） */
    int64_t sort;   /* created_at 微秒 */
    int state;      /* CC_DELIVERY_SENDING / FAILED / UNCERTAIN */
    int prev;       /* 进入 SENDING 之前的状态（请求没发出就因会话失效结束时退回它） */
    bool amb;       /* 曾经不确定过：之后任何结果（拒绝也一样）都不能证明没落库，不再记 FAILED */
    bool idem;      /* 首发时已知服务端认幂等键（persist）：只有这样的条目就绪对账时才自动重提 */
    bool autoj;     /* 当前（SENDING 时）的作业是就绪对账发起的：用户重发 / 丢弃时取消它，不报 BUSY */
    uint64_t seq;   /* 当前作业的序号：落地时对不上（作业已被取消替换）的结果丢弃 */
} snd_item;

/* 发送线程上的一次发送（含自动重试）。只带副本，不碰条目、db、时间线；结果交回后台线程落地。 */
enum { OUT_FINAL = 0, OUT_CONFIRMED, OUT_SESSION_UNSENT, OUT_SESSION_SENT };

typedef struct snd_job {
    struct snd_job *next;
    cc_req req;
    uint64_t sess, gen, seq;
    char *room, *lid, *path, *payload;
    bool idem;
    bool autoj; /* 就绪对账发起的（优先级低于用户新发的消息） */
    cc_net_cancel *cancel; /* 本次发送自己的取消令牌：cc_send_cancel、reset、退出时触发 */
    /* 结果（发送线程写，交回后后台线程读） */
    int outcome;
    bool sent, amb;
    bool fell_back; /* 贴纸被拒（400/403）后已去掉贴纸标记、按普通图片重发过（同一幂等键）：落地时条目跟着改 */
    cc_api_result res;
    char *server_json;
    char mid[CC_DB_ID_MAX + 1];
} snd_job;

enum { W_EMPTY = 0, W_LIVE, W_EXITED }; /* 线程槽：没用过 / 线程在跑 / 线程已退出、待 join */

typedef struct {
    struct cc_send *s;
    int i;
    int state; /* W_*（受 qmu 保护） */
    cc_thread th;
} snd_worker;

struct cc_send {
    cc_mutex mu;
    snd_item *items;  /* 受 mu 保护：只由后台线程增删改，其他线程（时间线装配、测试）只读 */
    uint64_t gen;     /* reset 一次 + 1（受 mu 保护） */
    bool recon_wait;  /* 就绪对账时还不知道运行模式：模式变为已知后补一次（受 mu 保护） */
    int recon_runs;   /* 就绪对账执行过的次数（测试观察用，受 mu 保护） */
    int64_t last_us;  /* 本地 created_at 严格递增（后台线程） */
    uint64_t seq;     /* 作业序号（后台线程） */
    cc_send_ops ops;
    /* 发送线程：同一房间内按提交顺序逐个发送（用户发的与对账的各成一列），不同房间互不阻塞；用户发的优先于对账。
     * 线程按需启动（最多 SEND_MAX_THREADS 个），空闲一段时间后退出。qmu 保护下面全部 */
    cc_mutex qmu;
    cc_cond qcv;
    snd_job *jobs, *jobs_tail;      /* 排队中（提交顺序） */
    snd_job *run[SEND_MAX_THREADS]; /* 各线程正在发送的 */
    snd_job *done, *done_tail;      /* 发完、等后台线程落地 */
    bool stop;
    int live, idle; /* 在跑的线程数、其中正空闲等作业的 */
    int test_wake_delay; /* 测试：空闲线程被唤醒后、计回非空闲前先放锁停这么久（ms），撑开“入队仍看到 idle > 0”的窗口 */
    snd_worker w[SEND_MAX_THREADS];
};

static char *dupz(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static void item_free(snd_item *it) {
    if (!it) return;
    free(it->room);
    free(it->lid);
    free(it->body);
    free(it->json);
    free(it);
}

static void job_free(snd_job *j) {
    if (!j) return;
    free(j->room);
    free(j->lid);
    free(j->path);
    free(j->payload);
    cc_net_cancel_free(j->cancel);
    cc_api_result_free(&j->res);
    free(j->server_json);
    free(j);
}

static void jobs_free(snd_job *j) {
    while (j) {
        snd_job *n = j->next;
        job_free(j);
        j = n;
    }
}

static void sender_main(void *arg);

cc_send *cc_send_new(const cc_send_ops *ops) {
    if (!ops) return NULL;
    cc_send *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->ops = *ops;
    cc_mutex_init(&s->mu);
    cc_mutex_init(&s->qmu);
    cc_cond_init(&s->qcv);
    for (int i = 0; i < SEND_MAX_THREADS; i++) {
        s->w[i].s = s;
        s->w[i].i = i;
    }
    return s;
}

/* 有作业入队而没有空闲线程时启动一个（持 qmu）。返回此刻是否有线程会来取（在跑的线程数 > 0）。 */
static bool spawn_locked(cc_send *s) {
    if (s->stop || s->idle > 0 || s->live >= SEND_MAX_THREADS) return s->live > 0;
    for (int i = 0; i < SEND_MAX_THREADS; i++) {
        snd_worker *w = &s->w[i];
        if (w->state == W_LIVE) continue;
        if (w->state == W_EXITED) cc_thread_join(&w->th); /* 已返回（退出前已放开 qmu），立即结束 */
        w->state = W_EMPTY;
        if (cc_thread_start(&w->th, sender_main, w) != 0) {
            cc_log(CC_LOG_ERROR, "send", "start send thread failed (live=%d)", s->live);
            break;
        }
        w->state = W_LIVE;
        s->live++;
        break;
    }
    return s->live > 0;
}

void cc_send_test_wake_delay(cc_send *s, int ms) {
    if (!s) return;
    cc_mutex_lock(&s->qmu);
    s->test_wake_delay = ms;
    cc_mutex_unlock(&s->qmu);
}

int cc_send_test_threads(cc_send *s) {
    if (!s) return 0;
    cc_mutex_lock(&s->qmu);
    int n = s->live;
    cc_mutex_unlock(&s->qmu);
    return n;
}

/* 停发送线程：取消排队与在途的发送并等线程结束。之后提交的发送不再执行（结果不落地，db 里 SENDING 的下次登录恢复）。 */
void cc_send_stop(cc_send *s) {
    if (!s) return;
    cc_mutex_lock(&s->qmu);
    s->stop = true; /* 之后不再启动线程 */
    for (snd_job *j = s->jobs; j; j = j->next) cc_net_cancel_fire(j->cancel);
    for (int i = 0; i < SEND_MAX_THREADS; i++)
        if (s->run[i]) cc_net_cancel_fire(s->run[i]->cancel);
    cc_cond_broadcast(&s->qcv);
    cc_mutex_unlock(&s->qmu);
    for (int i = 0; i < SEND_MAX_THREADS; i++) { /* 槽的状态只在启动时（已停）与这里改 */
        cc_mutex_lock(&s->qmu);
        int st = s->w[i].state;
        s->w[i].state = W_EMPTY;
        cc_mutex_unlock(&s->qmu);
        if (st != W_EMPTY) cc_thread_join(&s->w[i].th);
    }
}

void cc_send_free(cc_send *s) {
    if (!s) return;
    cc_send_stop(s);
    for (snd_item *it = s->items; it;) {
        snd_item *n = it->next;
        item_free(it);
        it = n;
    }
    jobs_free(s->jobs);
    jobs_free(s->done);
    cc_cond_destroy(&s->qcv);
    cc_mutex_destroy(&s->qmu);
    cc_mutex_destroy(&s->mu);
    free(s);
}

/* 取消一次发送（任意线程）。在锁内 fire：被取消的发送在锁外不会被释放（发完才移到 done，只有后台线程释放）。 */
bool cc_send_cancel(cc_send *s, cc_req req) {
    if (!s || !req) return false;
    bool hit = false;
    cc_mutex_lock(&s->qmu);
    for (snd_job *j = s->jobs; j; j = j->next)
        if (j->req == req) {
            cc_net_cancel_fire(j->cancel);
            hit = true;
        }
    for (int i = 0; i < SEND_MAX_THREADS; i++)
        if (s->run[i] && s->run[i]->req == req) {
            cc_net_cancel_fire(s->run[i]->cancel);
            hit = true;
        }
    cc_mutex_unlock(&s->qmu);
    return hit;
}

/* 取消某条待发行当前的作业（按序号；排队中或在途都算）。任意线程。 */
static void cancel_seq(cc_send *s, uint64_t seq) {
    if (!seq) return;
    cc_mutex_lock(&s->qmu);
    for (snd_job *j = s->jobs; j; j = j->next)
        if (j->seq == seq) cc_net_cancel_fire(j->cancel);
    for (int i = 0; i < SEND_MAX_THREADS; i++)
        if (s->run[i] && s->run[i]->seq == seq) cc_net_cancel_fire(s->run[i]->cancel);
    cc_mutex_unlock(&s->qmu);
}

static uint64_t gen_get(cc_send *s) {
    cc_mutex_lock(&s->mu);
    uint64_t g = s->gen;
    cc_mutex_unlock(&s->mu);
    return g;
}

/* 后台线程：只有本线程增删，读不加锁；增删在锁内（其他线程读） */
static snd_item *find_item(cc_send *s, const char *lid) {
    for (snd_item *it = s->items; it; it = it->next)
        if (strcmp(it->lid, lid) == 0) return it;
    return NULL;
}

static void add_item(cc_send *s, snd_item *it) {
    cc_mutex_lock(&s->mu);
    it->next = s->items;
    s->items = it;
    cc_mutex_unlock(&s->mu);
}

static void remove_item(cc_send *s, snd_item *it) {
    cc_mutex_lock(&s->mu);
    for (snd_item **pp = &s->items; *pp; pp = &(*pp)->next)
        if (*pp == it) {
            *pp = it->next;
            break;
        }
    cc_mutex_unlock(&s->mu);
    item_free(it);
}

static void set_item_state(cc_send *s, snd_item *it, int state) {
    cc_mutex_lock(&s->mu);
    it->state = state;
    cc_mutex_unlock(&s->mu);
}

void cc_send_reset(cc_send *s) {
    if (!s) return;
    cc_mutex_lock(&s->mu);
    snd_item *list = s->items;
    s->items = NULL;
    s->gen++;
    s->recon_wait = false;
    cc_mutex_unlock(&s->mu);
    /* 排队与在途的发送立即取消（结果回来时代次已变，直接丢弃） */
    cc_mutex_lock(&s->qmu);
    for (snd_job *j = s->jobs; j; j = j->next) cc_net_cancel_fire(j->cancel);
    for (int i = 0; i < SEND_MAX_THREADS; i++)
        if (s->run[i]) cc_net_cancel_fire(s->run[i]->cancel);
    cc_mutex_unlock(&s->qmu);
    while (list) {
        snd_item *n = list->next;
        item_free(list);
        list = n;
    }
}

size_t cc_send_test_count(cc_send *s) {
    if (!s) return 0;
    size_t n = 0;
    cc_mutex_lock(&s->mu);
    for (snd_item *it = s->items; it; it = it->next) n++;
    cc_mutex_unlock(&s->mu);
    return n;
}

int cc_send_test_reconciles(cc_send *s) {
    if (!s) return 0;
    cc_mutex_lock(&s->mu);
    int n = s->recon_runs;
    cc_mutex_unlock(&s->mu);
    return n;
}

int cc_send_test_state(cc_send *s, const char *lid) {
    if (!s || !lid) return -1;
    int st = -1;
    cc_mutex_lock(&s->mu);
    for (snd_item *it = s->items; it; it = it->next)
        if (!strcmp(it->lid, lid)) st = it->state;
    cc_mutex_unlock(&s->mu);
    return st;
}

int cc_send_room_latest(cc_send *s, const char *room, int64_t after_us, char **json) {
    if (json) *json = NULL;
    if (!s || !room) return -1;
    int st = -1;
    int64_t best = 0;
    const snd_item *top = NULL;
    cc_mutex_lock(&s->mu);
    for (snd_item *it = s->items; it; it = it->next)
        if (!strcmp(it->room, room) && it->sort > after_us && (st < 0 || it->sort > best)) {
            st = it->state;
            best = it->sort;
            top = it;
        }
    if (json && top && top->json) *json = dupz(top->json);
    cc_mutex_unlock(&s->mu);
    return st;
}

void cc_send_each_pending(cc_send *s, const char *room,
                          void (*fn)(void *u, const char *local_id, int delivery, int64_t sort_us, const char *json),
                          void *u) {
    if (!s || !room || !fn) return;
    cc_mutex_lock(&s->mu); /* fn 只动时间线窗口，不回调本模块 */
    for (snd_item *it = s->items; it; it = it->next)
        if (!strcmp(it->room, room)) fn(u, it->lid, it->state, it->sort, it->json);
    cc_mutex_unlock(&s->mu);
}

/* ---------------------------------------------------------------- 本地 ID 与时间 */

bool cc_send_new_local_id(char *out, size_t cap) {
    if (!out || cap < CC_SEND_LOCAL_ID_LEN) return false;
    uint8_t b[16];
    if (cc_random_bytes(b, sizeof b) != 0) return false;
    b[6] = (uint8_t)((b[6] & 0x0F) | 0x40); /* v4 */
    b[8] = (uint8_t)((b[8] & 0x3F) | 0x80);
    char hex[33];
    cc_hex_lower(b, sizeof b, hex);
    snprintf(out, cap, "local-%.8s-%.4s-%.4s-%.4s-%.12s", hex, hex + 8, hex + 12, hex + 16, hex + 20);
    return cc_send_local_id_ok(out);
}

bool cc_send_local_id_ok(const char *lid) {
    if (!lid || strncmp(lid, CC_DB_LOCAL_PREFIX, 6) != 0 || strlen(lid) != 6 + 36) return false;
    const char *u = lid + 6;
    bool nonzero = false;
    for (int i = 0; i < 36; i++) {
        char c = u[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) {
            if (c != '0') nonzero = true;
        } else {
            return false;
        }
    }
    return nonzero;
}

static int64_t wall_us(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t t = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime; /* 100 ns，自 1601 */
    return (int64_t)(t / 10 - 11644473600000000ULL);
#else
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
#endif
}

/* 微秒 → "YYYY-MM-DDTHH:MM:SS.ffffffZ"（UTC，自写换算，不依赖 gmtime 的线程安全性） */
static void iso_us(int64_t us, char out[40]) {
    int64_t secs = us / 1000000, frac = us % 1000000;
    int64_t days = secs / 86400, rem = secs % 86400;
    /* Howard Hinnant civil_from_days */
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

static int64_t next_us(cc_send *s) {
    int64_t t = wall_us();
    if (t <= s->last_us) t = s->last_us + 1;
    s->last_us = t;
    return t;
}

/* 新待发行的时间：本机时钟，但不早于会话末条的服务端时间 + 1 µs（复核 6） */
static int64_t next_us_after(cc_send *s, const char *room) {
    int64_t t = next_us(s);
    int64_t lm = s->ops.room_lm ? s->ops.room_lm(s->ops.ctx, room) : 0;
    if (lm > 0 && t <= lm) {
        t = lm + 1;
        if (t > s->last_us) s->last_us = t;
    }
    return t;
}

/* ---------------------------------------------------------------- 输入（界面线程） */

static bool id_chars_ok(const char *s) {
    if (!s || !*s || strlen(s) > CC_DB_ID_MAX) return false;
    for (; *s; s++) {
        char ch = *s;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'))
            return false;
    }
    return true;
}

static bool str_ok(const cj_val *v) {
    return cj_is_str(v) && cj_get_len(v) > 0 && cj_get_len(v) <= SEND_STR_MAX &&
           cc_utf8_valid((const uint8_t *)cj_get_str(v), cj_get_len(v)) && !memchr(cj_get_str(v), 0, cj_get_len(v));
}

static const char *const k_att_types[] = { "image", "video", "audio", "file" };

/* 一个已上传的附件 → 服务端 MessagePartPayload（白名单字段）。不合法返回 false。 */
static bool write_att(cj_writer *w, const cj_val *a) {
    if (!cj_is_obj(a)) return false;
    const cj_val *t = cj_obj_get(a, "type");
    const char *type = cj_get_str(t);
    bool known = false;
    for (size_t i = 0; type && i < sizeof k_att_types / sizeof k_att_types[0]; i++) known |= !strcmp(type, k_att_types[i]);
    if (!known || !str_ok(cj_obj_get(a, "key"))) return false;
    cj_w_obj_begin(w);
    cj_w_key(w, "type");
    cj_w_str(w, type);
    static const char *const sk[] = { "key", "name", "mime", "thumbnail_key" };
    for (size_t i = 0; i < sizeof sk / sizeof sk[0]; i++) {
        const cj_val *v = cj_obj_get(a, sk[i]);
        if (!v || cj_is_null(v)) continue;
        if (!str_ok(v)) return false;
        cj_w_key(w, sk[i]);
        cj_w_str(w, cj_get_str(v));
    }
    static const char *const ik[] = { "size", "width", "height", "duration_ms" };
    for (size_t i = 0; i < sizeof ik / sizeof ik[0]; i++) {
        const cj_val *v = cj_obj_get(a, ik[i]);
        if (!v || cj_is_null(v)) continue;
        if (!cj_is_int(v) || cj_get_sint(v) < 0 || (i > 0 && cj_get_sint(v) > INT32_MAX)) return false;
        cj_w_key(w, ik[i]);
        cj_w_int(w, cj_get_sint(v));
    }
    const cj_val *ex = cj_obj_get(a, "extra"); /* 贴纸（011 FR-020）：只允许图片，原样交给服务端校验 */
    if (ex && !cj_is_null(ex)) {
        if (!cj_is_obj(ex) || strcmp(type, "image") != 0) return false;
        cj_w_key(w, "extra");
        cj_w_val(w, ex);
    }
    cj_w_obj_end(w);
    return true;
}

/* 译前原文是否超过上限（按 UTF-8 字符数；调用方已核对是合法 UTF-8） */
bool cc_original_too_long(const char *s, size_t n) {
    size_t chars = 0;
    for (size_t i = 0; i < n; i++)
        if (((unsigned char)s[i] & 0xC0) != 0x80) chars++;
    return chars > CC_SEND_ORIGINAL_MAX;
}

char *cc_send_input_json(const cc_send_in *in) {
    if (!in) return NULL;
    const char *text = in->text ? in->text : "";
    size_t tn = strlen(text);
    if (tn > SEND_TEXT_MAX || !cc_utf8_valid((const uint8_t *)text, tn)) return NULL;
    size_t tl = 0, off = cc_utf8_trim_space(text, tn, &tl);
    const char *tok = in->link_preview_token && *in->link_preview_token ? in->link_preview_token : NULL;
    if (tok && (strlen(tok) > SEND_STR_MAX || !cc_utf8_valid((const uint8_t *)tok, strlen(tok)) || !tl)) return NULL;
    const char *quote = in->quoted_message_id && *in->quoted_message_id ? in->quoted_message_id : NULL;
    if (quote && !id_chars_ok(quote)) return NULL;
    size_t ol = 0, ooff = 0;
    const char *orig = in->original_text;
    if (orig) {
        size_t on = strlen(orig);
        if (!cc_utf8_valid((const uint8_t *)orig, on)) return NULL;
        ooff = cc_utf8_trim_space(orig, on, &ol);
        if (ol && cc_original_too_long(orig + ooff, ol)) return NULL;
    }
    cj_doc *ad = NULL;
    const cj_val *atts = NULL;
    if (in->attachments_json && *in->attachments_json) {
        ad = cj_read(in->attachments_json, strlen(in->attachments_json), NULL);
        atts = cj_doc_get_root(ad);
        if (!cj_is_arr(atts) || cj_arr_size(atts) > SEND_ATT_MAX) {
            cj_doc_free(ad);
            return NULL;
        }
    }
    size_t na = cj_arr_size(atts);
    if (!tl && !na) {
        cj_doc_free(ad);
        return NULL;
    }
    if (!tl) ol = 0; /* 没有正文就没有译文：原文无处可挂 */
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "text");
    cj_w_strn(&w, text + off, tl);
    cj_w_key(&w, "token");
    cj_w_str(&w, tok);
    cj_w_key(&w, "quote");
    cj_w_str(&w, quote);
    if (ol) { /* 没带（或只有空白）时不写这个键 */
        cj_w_key(&w, "orig");
        cj_w_strn(&w, orig + ooff, ol);
    }
    cj_w_key(&w, "atts");
    cj_w_arr_begin(&w);
    bool ok = true;
    for (size_t i = 0; i < na && ok; i++) ok = write_att(&w, cj_arr_get(atts, i));
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    cj_doc_free(ad);
    if (!ok) {
        cj_w_free(&w);
        return NULL;
    }
    return cj_w_finish(&w, NULL);
}

/* ---------------------------------------------------------------- 组装（后台线程） */

/* 服务端 infer_message_type 的同款推断（本地行显示用；以服务端回执为准） */
static const char *infer_type(bool has_text, const cj_val *atts) {
    size_t n = cj_arr_size(atts);
    if (!n) return "text";
    const char *first = NULL;
    bool uniform = true;
    for (size_t i = 0; i < n; i++) {
        const char *t = cj_get_str(cj_obj_get(cj_arr_get(atts, i), "type"));
        if (t && !strcmp(t, "audio")) return "audio";
        if (!first) first = t;
        else if (t && strcmp(t, first) != 0) uniform = false;
    }
    if (!first || !uniform) return "mixed";
    if (!has_text) return first;
    return "mixed";
}

/* 本地行公共字段：id、room_id、发送者、created_at、默认布尔 */
static void w_local_head(cj_writer *w, const char *room, const char *lid, const cc_session_info *me, const char *iso) {
    cj_w_key(w, "id");
    cj_w_str(w, lid);
    cj_w_key(w, "room_id");
    cj_w_str(w, room);
    cj_w_key(w, "sender_id");
    cj_w_str(w, me->user_id);
    cj_w_key(w, "sender_username");
    cj_w_str(w, me->username);
    cj_w_key(w, "sender_nickname");
    cj_w_str(w, me->nickname[0] ? me->nickname : NULL);
    cj_w_key(w, "sender_avatar_url");
    cj_w_str(w, me->avatar_url[0] ? me->avatar_url : NULL);
    cj_w_key(w, "created_at");
    cj_w_str(w, iso);
    cj_w_key(w, "is_deleted");
    cj_w_bool(w, false);
    cj_w_key(w, "is_edited");
    cj_w_bool(w, false);
    cj_w_key(w, "is_pinned");
    cj_w_bool(w, false);
}

/* 引用：本地有原消息时带上它的摘要（界面显示引用块），否则只带 ID */
static void w_quote(cj_writer *w, struct cc_db *db, const char *room, const char *qid) {
    cj_w_key(w, "quoted_message");
    cc_db_msg m;
    memset(&m, 0, sizeof m);
    cj_doc *d = NULL;
    if (db && cc_db_msg_get(db, room, qid, &m) == 0 && m.json) d = cj_read(m.json, strlen(m.json), NULL);
    const cj_val *src = cj_doc_get_root(d);
    cj_w_obj_begin(w);
    cj_w_key(w, "id");
    cj_w_str(w, qid);
    static const char *const keys[] = { "room_id", "sender_id", "sender_username", "sender_nickname", "sender_avatar_url",
                                        "content", "message_type", "created_at", "is_deleted", "parts" };
    for (size_t i = 0; cj_is_obj(src) && i < sizeof keys / sizeof keys[0]; i++) {
        const cj_val *v = cj_obj_get(src, keys[i]);
        if (!v) continue;
        cj_w_key(w, keys[i]);
        cj_w_val(w, v);
    }
    cj_w_obj_end(w);
    cj_doc_free(d);
    cc_db_msg_clear(&m);
}

/* 附件输入 → 服务端 MessageInfo 的 parts 形状（part_type + attachment） */
static void w_part_att(cj_writer *w, const cj_val *a, int pos) {
    cj_w_obj_begin(w);
    cj_w_key(w, "position");
    cj_w_int(w, pos);
    cj_w_key(w, "part_type");
    cj_w_str(w, cj_get_str(cj_obj_get(a, "type")));
    cj_w_key(w, "attachment");
    cj_w_obj_begin(w);
    for (size_t i = 0; i < cj_obj_size(a); i++) {
        const char *k = cj_get_str(cj_obj_key_at(a, i));
        if (!k || !strcmp(k, "type") || !strcmp(k, "extra")) continue;
        cj_w_key(w, k);
        cj_w_val(w, cj_obj_val_at(a, i));
    }
    cj_w_obj_end(w);
    const cj_val *ex = cj_obj_get(a, "extra");
    if (cj_is_obj(ex)) {
        cj_w_key(w, "extra");
        cj_w_val(w, ex);
    }
    cj_w_obj_end(w);
}

/* 消息：input → body（不含幂等键）与本地行 */
static bool build_message(cc_send *s, const char *room, const char *lid, const char *input, const cc_session_info *me,
                          bool idem, char **body, char **json, int64_t *sort) {
    *body = *json = NULL;
    cj_doc *d = input ? cj_read(input, strlen(input), NULL) : NULL;
    const cj_val *root = cj_doc_get_root(d);
    if (!cj_is_obj(root)) {
        cj_doc_free(d);
        return false;
    }
    const char *text = cj_get_str(cj_obj_get(root, "text"));
    size_t tlen = cj_get_len(cj_obj_get(root, "text"));
    const char *tok = cj_get_str(cj_obj_get(root, "token"));
    const char *quote = cj_get_str(cj_obj_get(root, "quote"));
    const char *orig = cj_get_str(cj_obj_get(root, "orig"));
    size_t olen = orig ? cj_get_len(cj_obj_get(root, "orig")) : 0;
    const cj_val *atts = cj_obj_get(root, "atts");
    size_t na = cj_arr_size(atts);
    bool use_parts = na > 0 || tok;
    /* 请求体 */
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    if (!use_parts) {
        cj_w_key(&w, "content");
        cj_w_strn(&w, text, tlen);
    } else {
        cj_w_key(&w, "parts");
        cj_w_arr_begin(&w);
        if (tlen) {
            cj_w_obj_begin(&w);
            cj_w_key(&w, "type");
            cj_w_str(&w, "text");
            cj_w_key(&w, "text");
            cj_w_strn(&w, text, tlen);
            if (tok) {
                cj_w_key(&w, "link_preview_token");
                cj_w_str(&w, tok);
            }
            cj_w_obj_end(&w);
        }
        for (size_t i = 0; i < na; i++) cj_w_val(&w, cj_arr_get(atts, i));
        cj_w_arr_end(&w);
    }
    if (quote) {
        cj_w_key(&w, "quoted_message_id");
        cj_w_str(&w, quote);
    }
    if (olen) {
        cj_w_key(&w, "original_text");
        cj_w_strn(&w, orig, olen);
    }
    cj_w_obj_end(&w);
    *body = cj_w_finish(&w, NULL);
    /* 本地行 */
    char iso[40];
    *sort = next_us_after(s, room);
    iso_us(*sort, iso);
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    w_local_head(&w, room, lid, me, iso);
    cj_w_key(&w, "content");
    cj_w_strn(&w, text ? text : "", tlen);
    cj_w_key(&w, "message_type");
    cj_w_str(&w, infer_type(tlen > 0, atts));
    cj_w_key(&w, "parts");
    cj_w_arr_begin(&w);
    int pos = 0;
    if (tlen) {
        cj_w_obj_begin(&w);
        cj_w_key(&w, "position");
        cj_w_int(&w, pos++);
        cj_w_key(&w, "part_type");
        cj_w_str(&w, "text");
        cj_w_key(&w, "text");
        cj_w_strn(&w, text, tlen);
        cj_w_obj_end(&w);
    }
    for (size_t i = 0; i < na; i++) w_part_att(&w, cj_arr_get(atts, i), pos++);
    cj_w_arr_end(&w);
    if (quote) w_quote(&w, s->ops.db ? s->ops.db(s->ops.ctx) : NULL, room, quote);
    if (olen) {
        cj_w_key(&w, "original_text");
        cj_w_strn(&w, orig, olen);
    }
    cj_w_key(&w, "_send");
    cj_w_obj_begin(&w);
    cj_w_key(&w, "v");
    cj_w_int(&w, 1);
    cj_w_key(&w, "kind");
    cj_w_str(&w, "message");
    cj_w_key(&w, "idem");
    cj_w_bool(&w, idem);
    cj_w_key(&w, "body");
    if (*body) cj_w_raw(&w, *body, strlen(*body));
    else cj_w_null(&w);
    cj_w_obj_end(&w);
    cj_w_obj_end(&w);
    *json = cj_w_finish(&w, NULL);
    cj_doc_free(d);
    if (!*body || !*json) {
        free(*body);
        free(*json);
        *body = *json = NULL;
        return false;
    }
    return true;
}

/* 转发：input = {"message_id","room_id"?}；本地有原消息时照搬它的正文与部件 */
static bool build_forward(cc_send *s, const char *room, const char *lid, const char *input, const cc_session_info *me,
                          bool idem, char **body, char **json, int64_t *sort) {
    *body = *json = NULL;
    cj_doc *d = input ? cj_read(input, strlen(input), NULL) : NULL;
    const cj_val *root = cj_doc_get_root(d);
    const char *mid = cj_get_str(cj_obj_get(root, "message_id"));
    const char *from = cj_get_str(cj_obj_get(root, "room_id"));
    if (!mid) {
        cj_doc_free(d);
        return false;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "original_message_id");
    cj_w_str(&w, mid);
    cj_w_obj_end(&w);
    *body = cj_w_finish(&w, NULL);

    struct cc_db *db = s->ops.db ? s->ops.db(s->ops.ctx) : NULL;
    cc_db_msg m;
    memset(&m, 0, sizeof m);
    cj_doc *od = NULL;
    if (db && from && cc_db_msg_get(db, from, mid, &m) == 0 && m.json) od = cj_read(m.json, strlen(m.json), NULL);
    const cj_val *orig = cj_doc_get_root(od);
    char iso[40];
    *sort = next_us_after(s, room);
    iso_us(*sort, iso);
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    w_local_head(&w, room, lid, me, iso);
    const cj_val *content = cj_obj_get(orig, "content"), *mt = cj_obj_get(orig, "message_type"),
                 *parts = cj_obj_get(orig, "parts");
    cj_w_key(&w, "content");
    if (cj_is_str(content)) cj_w_val(&w, content);
    else cj_w_str(&w, "");
    cj_w_key(&w, "message_type");
    if (cj_is_str(mt)) cj_w_val(&w, mt);
    else cj_w_str(&w, "text");
    if (cj_is_arr(parts)) {
        cj_w_key(&w, "parts");
        cj_w_val(&w, parts);
    }
    /* 来源：与服务端一致（database/message_store.rs 转发）——原消息本身是转发时记最早的源消息（它的 forward_message），
     * 缺的字段用原消息补；否则记原消息 */
    const cj_val *src = cj_obj_get(orig, "forward_message");
    if (!cj_is_obj(src) || !cj_is_str(cj_obj_get(src, "message_id"))) src = NULL;
    cj_w_key(&w, "forward_message");
    cj_w_obj_begin(&w);
    cj_w_key(&w, "message_id");
    if (src) cj_w_val(&w, cj_obj_get(src, "message_id"));
    else cj_w_str(&w, mid);
    const cj_val *srid = src ? cj_obj_get(src, "room_id") : NULL;
    if (cj_is_str(srid) || from) {
        cj_w_key(&w, "room_id");
        if (cj_is_str(srid)) cj_w_val(&w, srid);
        else cj_w_str(&w, from);
    }
    static const char *const fk[] = { "sender_id", "sender_username", "sender_nickname" };
    for (size_t i = 0; cj_is_obj(orig) && i < sizeof fk / sizeof fk[0]; i++) {
        const cj_val *v = src ? cj_obj_get(src, fk[i]) : NULL;
        if (!cj_is_str(v)) v = cj_obj_get(orig, fk[i]);
        if (!cj_is_str(v)) continue;
        cj_w_key(&w, fk[i]);
        cj_w_val(&w, v);
    }
    cj_w_obj_end(&w);
    cj_w_key(&w, "_send");
    cj_w_obj_begin(&w);
    cj_w_key(&w, "v");
    cj_w_int(&w, 1);
    cj_w_key(&w, "kind");
    cj_w_str(&w, "forward");
    cj_w_key(&w, "idem");
    cj_w_bool(&w, idem);
    cj_w_key(&w, "body");
    if (*body) cj_w_raw(&w, *body, strlen(*body));
    else cj_w_null(&w);
    cj_w_obj_end(&w);
    cj_w_obj_end(&w);
    *json = cj_w_finish(&w, NULL);
    cj_doc_free(od);
    cc_db_msg_clear(&m);
    cj_doc_free(d);
    if (!*body || !*json) {
        free(*body);
        free(*json);
        *body = *json = NULL;
        return false;
    }
    return true;
}

/* 请求体 + 幂等键（本地 ID 去掉 "local-" 前缀） */
static char *body_with_key(const char *body, const char *lid) {
    size_t n = strlen(body);
    if (n < 2 || body[n - 1] != '}') return NULL;
    char *out = malloc(n + 64);
    if (!out) return NULL;
    memcpy(out, body, n - 1);
    snprintf(out + n - 1, 64, "%s\"idempotency_key\":\"%s\"}", n > 2 ? "," : "", lid + 6);
    return out;
}

/* 贴纸回退（T034，同 iOS ChatDetailController.sendRichMessageFallingBackFromSticker）：去掉 "parts" 数组元素里的
 * "extra"（其中有 "sticker" 的），其余原样。请求体与本地行（含 _send.body）都用它。 */
static bool w_strip_sticker(cj_writer *w, const cj_val *v, bool part) {
    bool hit = false;
    if (cj_is_obj(v)) {
        cj_w_obj_begin(w);
        for (size_t i = 0; i < cj_obj_size(v); i++) {
            const char *k = cj_get_str(cj_obj_key_at(v, i));
            const cj_val *x = cj_obj_val_at(v, i);
            if (!k) continue;
            if (part && !strcmp(k, "extra") && cj_obj_get(x, "sticker")) {
                hit = true;
                continue;
            }
            cj_w_key(w, k);
            if (!strcmp(k, "parts") && cj_is_arr(x)) {
                cj_w_arr_begin(w);
                for (size_t j = 0; j < cj_arr_size(x); j++) hit |= w_strip_sticker(w, cj_arr_get(x, j), true);
                cj_w_arr_end(w);
            } else {
                hit |= w_strip_sticker(w, x, false);
            }
        }
        cj_w_obj_end(w);
    } else if (cj_is_arr(v)) {
        cj_w_arr_begin(w);
        for (size_t j = 0; j < cj_arr_size(v); j++) hit |= w_strip_sticker(w, cj_arr_get(v, j), false);
        cj_w_arr_end(w);
    } else {
        cj_w_val(w, v);
    }
    return hit;
}

/* 去掉贴纸标记：有贴纸标记时把 *json 换成去掉后的（malloc）并返回 true；没有或内存不足返回 false、不动 */
static bool strip_sticker(char **json) {
    if (!json || !*json || !strstr(*json, "\"sticker\"")) return false;
    cj_doc *d = cj_read(*json, strlen(*json), NULL);
    if (!d) return false;
    cj_writer w;
    cj_w_init(&w);
    bool hit = w_strip_sticker(&w, cj_doc_get_root(d), false);
    cj_doc_free(d);
    char *out = cj_w_finish(&w, NULL);
    if (!hit || !out) {
        free(out);
        return false;
    }
    free(*json);
    *json = out;
    return true;
}

/* ---------------------------------------------------------------- 事件 */

static const char *state_name(int st) {
    switch (st) {
    case CC_DELIVERY_SENT: return "sent";
    case CC_DELIVERY_SENDING: return "sending";
    case CC_DELIVERY_FAILED: return "failed";
    case CC_DELIVERY_UNCERTAIN: return "uncertain";
    case CC_SEND_DISCARDED: return "discarded";
    default: return "unknown";
    }
}

/* why：失败 / 不确定时最近一次失败的原因（界面显示用），其他状态为 NULL */
static char *state_payload(const char *room, const char *lid, int st, const char *server_json, const char *mid,
                           const cc_api_result *why) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "local_id");
    cj_w_str(&w, lid);
    cj_w_key(&w, "state");
    cj_w_str(&w, state_name(st));
    cj_w_key(&w, "message_id");
    cj_w_str(&w, mid);
    if (why) {
        cj_w_key(&w, "fail");
        cj_w_int(&w, why->fail);
        cj_w_key(&w, "status");
        cj_w_int(&w, why->status);
        cj_w_key(&w, "error");
        cj_w_str(&w, why->message);
    }
    if (server_json) {
        cj_w_key(&w, "message");
        cj_w_raw(&w, server_json, strlen(server_json));
    }
    cj_w_obj_end(&w);
    return cj_w_finish(&w, NULL);
}

static void emit_state(cc_send *s, const char *room, const char *lid, int st, const char *mid, const cc_api_result *why) {
    if (!s->ops.emit) return;
    s->ops.emit(s->ops.ctx, CC_EV_SEND_STATE, 0, st, dupz(lid), state_payload(room, lid, st, NULL, mid, why));
}

static void emit_done(cc_send *s, cc_req req, const char *room, const char *lid, int st, const char *server_json,
                      const char *mid) {
    if (!req || !s->ops.emit) return;
    char *p = state_payload(room, lid, st, server_json, mid, NULL);
    if (p) s->ops.emit(s->ops.ctx, CC_EV_DONE, req, 0, NULL, p);
    else if (s->ops.fail_local) s->ops.fail_local(s->ops.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
}

static void fail_local(cc_send *s, cc_req req, int fail, int code, const char *msg) {
    if (req && s->ops.fail_local) s->ops.fail_local(s->ops.ctx, req, fail, code, msg);
}

/* ---------------------------------------------------------------- 状态落地（后台线程：db、时间线、内存、事件） */

static struct cc_db *cur_db(cc_send *s) { return s->ops.db ? s->ops.db(s->ops.ctx) : NULL; }
static struct cc_tl *cur_tl(cc_send *s) { return s->ops.tl ? s->ops.tl(s->ops.ctx) : NULL; }

static void apply_state(cc_send *s, snd_item *it, int st, const cc_api_result *why) {
    set_item_state(s, it, st);
    if (st == CC_DELIVERY_UNCERTAIN) it->amb = true;
    struct cc_db *db = cur_db(s);
    if (db) {
        int rc = cc_db_msg_set_state(db, it->room, it->lid, st);
        if (rc < 0) cc_log(CC_LOG_WARN, "send", "set state failed rc=%d", rc);
    }
    cc_tl_hook_local(cur_tl(s), it->room, it->lid, st, it->json);
    emit_state(s, it->room, it->lid, st, NULL, st == CC_DELIVERY_FAILED || st == CC_DELIVERY_UNCERTAIN ? why : NULL);
}

/* 回执：本地行换成服务端行，内存移除。server_json 为 MessageResponse。 */
static void confirm(cc_send *s, snd_item *it, cc_req req, const char *server_json, const char *mid) {
    struct cc_db *db = cur_db(s);
    if (db) {
        int rc = cc_db_msg_confirm(db, it->room, it->lid, server_json);
        if (rc < 0) cc_log(CC_LOG_WARN, "send", "confirm failed rc=%d", rc);
    }
    cc_tl_hook_confirm(cur_tl(s), it->room, it->lid, server_json);
    char *room = dupz(it->room), *lid = dupz(it->lid);
    remove_item(s, it);
    if (room && lid) {
        emit_state(s, room, lid, CC_DELIVERY_SENT, mid, NULL);
        emit_done(s, req, room, lid, CC_DELIVERY_SENT, server_json, mid);
    }
    free(room);
    free(lid);
}

/* ---------------------------------------------------------------- 发送（发送线程） */

/* 不知道落没落库的失败。500 也算：服务端可能在提交之后才出错（persist 下同键重发安全，由用户或对账重发）。 */
static bool ambiguous(const cc_api_result *r) {
    switch (r->fail) {
    case CC_FAIL_TIMEOUT:
    case CC_FAIL_OFFLINE:
    case CC_FAIL_CANCELLED:
    case CC_FAIL_INVALID_RESPONSE:
    case CC_FAIL_DECODING: return true;
    default: break;
    }
    return r->status == 408 || r->status == 500 || r->status == 502 || r->status == 503 || r->status == 504;
}

/* 自动重试（只在幂等可用时）：与 iOS MessageSendRetryPolicy 一致——网络层失败、超时、408/429/502/503/504；500 不自动重试 */
static bool retryable(const cc_api_result *r) {
    if (r->fail == CC_FAIL_CANCELLED || r->status == 500) return false;
    return ambiguous(r) || r->status == 429;
}

static bool session_ok(cc_send *s, uint64_t sess, cc_session_info *me) {
    uint64_t cur = 0;
    if (!s->ops.session || !s->ops.session(s->ops.ctx, &cur, me)) return false;
    return !sess || cur == sess;
}

/* 回执里的消息对象（{"message":{…}}，兼容直接返回消息）。合法返回 malloc 的 JSON 并写 mid（≤ CC_DB_ID_MAX）。
 * room_id 必须是本房间（缺省视为不合法）。 */
static char *receipt_json(const cc_api_result *r, const char *room, char *mid, size_t cap) {
    const cj_val *p = r->payload;
    const cj_val *m = cj_obj_get(p, "message");
    if (!cj_is_obj(m)) m = p;
    const cj_val *id = cj_obj_get(m, "id");
    const char *rid = cj_get_str(cj_obj_get(m, "room_id"));
    if (!cj_is_str(id) || !cj_get_len(id) || cj_get_len(id) > CC_DB_ID_MAX || !rid || strcmp(rid, room) != 0 ||
        !strncmp(cj_get_str(id), CC_DB_LOCAL_PREFIX, 6) || !cc_db_time_us(cj_get_str(cj_obj_get(m, "created_at"))))
        return NULL;
    snprintf(mid, cap, "%s", cj_get_str(id));
    return cj_val_write(m, NULL);
}

static void set_res(cc_api_result *r, int fail, int net_err, long status, const char *msg) {
    cc_api_result_free(r);
    memset(r, 0, sizeof *r);
    r->fail = fail;
    r->net_err = net_err;
    r->status = status;
    snprintf(r->message, sizeof r->message, "%s", msg);
}

/* FR-027：运行模式不允许明文发送时返回原因（静态字符串），允许或不核对时 NULL。任意线程。 */
static const char *mode_deny(cc_send *s) {
    int m = s->ops.send_mode ? s->ops.send_mode(s->ops.ctx) : CC_SEND_OK;
    if (m == CC_SEND_OK) return NULL;
    return m == CC_SEND_DENY_E2EE ? "当前为端到端加密模式，桌面端暂不支持发送" : "还不知道消息运行模式（可能要求加密），暂不发送";
}

/* 一次发送（含幂等可用时的自动重试）。只读写 j。 */
static void run_job(cc_send *s, snd_job *j) {
    int max = j->idem ? g_attempts : 1;
    bool reauth = false;
    j->outcome = OUT_FINAL;
    for (int n = 1; n <= max; n++) {
        if (n > 1) {
            int wait = g_backoff << (n - 2 > 3 ? 3 : n - 2);
            if (!s->ops.nap || !s->ops.nap(s->ops.ctx, j->cancel, wait)) break; /* 取消或退出：按已有结果定态 */
        }
        if (cc_net_cancel_fired(j->cancel)) {
            if (!j->sent) set_res(&j->res, CC_FAIL_CANCELLED, CC_ERR_ABORTED, 0, "已取消"); /* 还没发过：确定没落库 */
            break;
        }
        if (gen_get(s) != j->gen || !session_ok(s, j->sess, NULL)) {
            j->outcome = j->sent ? OUT_SESSION_SENT : OUT_SESSION_UNSENT;
            return;
        }
        const char *deny = mode_deny(s);
        if (deny) { /* FR-027：期间运行模式变成加密或未知，明文不再发出（发出过的保留上一次结果） */
            if (!j->sent) set_res(&j->res, CC_FAIL_UNKNOWN, CC_ERR_INVALID, 0, deny);
            break;
        }
        cc_api_result_free(&j->res);
        memset(&j->res, 0, sizeof j->res);
        cc_api_req q;
        memset(&q, 0, sizeof q);
        q.method = "POST";
        q.path = j->path;
        q.json = j->payload;
        q.timeout_ms = g_timeout;
        q.cancel = j->cancel;
        int rc = s->ops.call(s->ops.ctx, &q, &j->res);
        j->sent = true;
        /* 请求期间会话结束或换了账号：结果不属于当前会话 */
        if (gen_get(s) != j->gen || !session_ok(s, j->sess, NULL)) {
            j->outcome = OUT_SESSION_SENT;
            return;
        }
        if (rc == 0) {
            j->server_json = receipt_json(&j->res, j->room, j->mid, sizeof j->mid);
            if (j->server_json) {
                j->outcome = OUT_CONFIRMED;
                return;
            }
            /* 2xx 但回执解析不了（或不是本房间）：服务端已处理，结果未知 */
            set_res(&j->res, CC_FAIL_DECODING, 0, 200, "发送回执格式不对");
            j->amb = true;
            break;
        }
        j->amb |= ambiguous(&j->res);
        /* 401 且是令牌被拒：服务端在鉴权时就拒了（没落库），令牌已由 cc_auth_call 换好：立即再试一次（不计次数）。
         * 其他 401（不是令牌问题）不会因换令牌而改变，不再试 */
        if (cc_api_token_rejected(&j->res) && !reauth) {
            reauth = true;
            n--;
            continue;
        }
        /* 贴纸被拒（贴纸不在包里、包已停用或没添加、原图对不上：400 / 403，服务端没落库）：去掉贴纸标记，按普通图片
         * 用同一幂等键立即再发一次（不计次数，只回退一次）。按这一次的结果判断（同 iOS）：之前某次超时不影响——同一幂等键
         * 若之前那次已落库，服务端会回那一条而不是 400 / 403；之前的不确定照样保留到最终定态 */
        if (!j->fell_back && (j->res.status == 400 || j->res.status == 403) && strip_sticker(&j->payload)) {
            j->fell_back = true;
            cc_log(CC_LOG_INFO, "send", "sticker rejected status=%ld, resend as plain image", j->res.status);
            n--;
            continue;
        }
        if (!j->idem || !retryable(&j->res)) break;
    }
}

/* 同一列（同一房间、同为用户发的或同为对账的）已有在途的：这一列等它发完，保持提交顺序（持 qmu） */
static bool lane_busy(cc_send *s, const snd_job *j) {
    for (int i = 0; i < SEND_MAX_THREADS; i++) {
        const snd_job *r = s->run[i];
        if (r && r->autoj == j->autoj && !strcmp(r->room, j->room)) return true;
    }
    return false;
}

/* 找下一个可发的作业（持 qmu）：先用户发的，再对账的（同时最多 SEND_AUTO_INFLIGHT 条）；各列内按提交顺序。
 * remove 为真时从队列摘下。 */
static snd_job *find_locked(cc_send *s, bool remove) {
    int autos = 0;
    for (int i = 0; i < SEND_MAX_THREADS; i++) autos += s->run[i] && s->run[i]->autoj;
    for (int pass = 0; pass < 2; pass++) {
        bool autoj = pass == 1;
        if (autoj && autos >= SEND_AUTO_INFLIGHT) break;
        for (snd_job **pp = &s->jobs, *prev = NULL; *pp; prev = *pp, pp = &(*pp)->next) {
            snd_job *j = *pp;
            if (j->autoj != autoj || lane_busy(s, j)) continue;
            if (!remove) return j;
            *pp = j->next;
            if (s->jobs_tail == j) s->jobs_tail = prev;
            j->next = NULL;
            return j;
        }
    }
    return NULL;
}

static snd_job *take_locked(cc_send *s) { return find_locked(s, true); }

/* 发送线程：取可发的作业逐个发；没有可发的就等，空闲满 g_idle 仍没有就退出（槽留给下次按需启动时 join） */
static void sender_main(void *arg) {
    snd_worker *w = (snd_worker *)arg;
    cc_send *s = w->s;
    bool expired = false;
    cc_mutex_lock(&s->qmu);
    while (!s->stop) {
        snd_job *j = take_locked(s);
        if (!j) {
            if (expired) break; /* 等满了又看了一次仍没有：退出 */
            s->idle++;
            expired = !cc_cond_timedwait(&s->qcv, &s->qmu, (uint32_t)g_idle);
            if (s->test_wake_delay > 0 && !expired) {
                int ms = s->test_wake_delay;
                cc_mutex_unlock(&s->qmu);
                cc_sleep_ms(ms);
                cc_mutex_lock(&s->qmu);
            }
            s->idle--;
            continue;
        }
        expired = false;
        s->run[w->i] = j;
        /* 连续入队的几条作业可能都被同一个空闲线程“认领”（入队时看到 idle > 0 就没起新线程）：
         * 取走一条后若仍有可发的、又没有空闲线程，补起一个，免得别的房间等这条发完 */
        if (s->idle == 0 && find_locked(s, false)) spawn_locked(s);
        cc_mutex_unlock(&s->qmu);
        run_job(s, j);
        cc_mutex_lock(&s->qmu);
        s->run[w->i] = NULL;
        if (s->done_tail) s->done_tail->next = j;
        else s->done = j;
        s->done_tail = j;
        cc_cond_broadcast(&s->qcv); /* 这一列空出来了 */
        cc_mutex_unlock(&s->qmu);
        if (s->ops.wake) s->ops.wake(s->ops.ctx); /* 交后台线程落地（CC_SEND_CMD_DONE） */
        cc_mutex_lock(&s->qmu);
    }
    s->live--;
    if (w->state == W_LIVE) w->state = W_EXITED; /* stop 时槽已被 cc_send_stop 接管（它来 join） */
    cc_mutex_unlock(&s->qmu);
}

/* ---------------------------------------------------------------- 提交与落地（后台线程） */

/* 把一条待发行交给发送线程。it 已是 SENDING，it->prev 已设。cmd_cancel 为命令的令牌（已触发则这次发送随之取消）。
 * autoj：就绪对账发起的。 */
static void start_job(cc_send *s, snd_item *it, cc_req req, uint64_t sess, cc_net_cancel *cmd_cancel, bool autoj) {
    snd_job *j = calloc(1, sizeof *j);
    it->seq = ++s->seq;
    it->autoj = autoj;
    if (j) {
        j->req = req;
        j->seq = it->seq;
        j->autoj = autoj;
        j->sess = sess;
        j->gen = gen_get(s);
        j->room = dupz(it->room);
        j->lid = dupz(it->lid);
        j->payload = it->body ? body_with_key(it->body, it->lid) : NULL;
        j->path = malloc(CC_DB_ID_MAX + 64);
        if (j->path)
            snprintf(j->path, CC_DB_ID_MAX + 64, "/rooms/%s/messages%s", it->room, it->kind == KIND_FORWARD ? "/forward" : "");
        /* 自动重试要两头都认键：首发时服务端认（否则首发那次无法去重），且此刻运行模式确知是 persist
         * （relay_only 或尚不知道时服务端不认键，自动重提会重复落库）——与对账同一口径 */
        j->idem = it->idem && s->ops.relay_only && s->ops.relay_only(s->ops.ctx) == 0;
        j->cancel = cc_net_cancel_new();
    }
    if (!j || !j->room || !j->lid || !j->payload || !j->path || !j->cancel) {
        job_free(j);
        cc_api_result why;
        memset(&why, 0, sizeof why);
        why.fail = CC_FAIL_UNKNOWN;
        snprintf(why.message, sizeof why.message, "内存不足");
        apply_state(s, it, it->amb ? CC_DELIVERY_UNCERTAIN : it->prev, &why);
        fail_local(s, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    cc_mutex_lock(&s->qmu);
    if (s->stop) cc_net_cancel_fire(j->cancel); /* 已退出：留在队里，随模块释放 */
    if (s->jobs_tail) s->jobs_tail->next = j;
    else s->jobs = j;
    s->jobs_tail = j;
    /* 入队之后、仍在锁内看命令令牌：cc_cancel 先 fire 命令令牌再到这里（cc_send_cancel 取同一把锁）找作业，
     * 两边必有一边看到对方——cc_cancel 返回 true 时这次发送一定被取消 */
    if (cmd_cancel && cc_net_cancel_fired(cmd_cancel)) cc_net_cancel_fire(j->cancel);
    bool runner = s->stop || spawn_locked(s);
    if (!runner) { /* 一个发送线程都起不来：撤回这条，按没发出处理 */
        for (snd_job **pp = &s->jobs, *prev = NULL; *pp; prev = *pp, pp = &(*pp)->next)
            if (*pp == j) {
                *pp = j->next;
                if (s->jobs_tail == j) s->jobs_tail = prev;
                break;
            }
    }
    cc_cond_broadcast(&s->qcv);
    cc_mutex_unlock(&s->qmu);
    if (!runner) {
        job_free(j);
        cc_api_result why;
        memset(&why, 0, sizeof why);
        why.fail = CC_FAIL_UNKNOWN;
        snprintf(why.message, sizeof why.message, "发送线程启动失败");
        apply_state(s, it, it->amb ? CC_DELIVERY_UNCERTAIN : it->prev, &why);
        fail_local(s, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "发送线程启动失败");
    }
}

static void apply_job(cc_send *s, snd_job *j) {
    if (j->gen != gen_get(s)) { /* 期间退出 / 会话结束 / 换了账号：模块已 reset，什么都不写 */
        fail_local(s, j->req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
        return;
    }
    snd_item *it = find_item(s, j->lid);
    if (!it || it->seq != j->seq || it->state != CC_DELIVERY_SENDING) { /* 已丢弃，或对账作业被用户重发取代 */
        if (!it && j->outcome == OUT_CONFIRMED) {
            /* 对账请求在用户丢弃时已在途，取消前服务端已收下：本地行已删，保留服务端行（写 db 与时间线），并推一次
             * “已发送”状态告诉界面这条其实发出去了。条目还在（用户重发取代）时不动：用户那次带同一个键，服务端回同一条。 */
            struct cc_db *db = cur_db(s);
            if (db) {
                int rc = cc_db_msg_confirm(db, j->room, j->lid, j->server_json);
                if (rc < 0) cc_log(CC_LOG_WARN, "send", "late confirm failed rc=%d", rc);
            }
            cc_tl_hook_confirm(cur_tl(s), j->room, j->lid, j->server_json);
            emit_state(s, j->room, j->lid, CC_DELIVERY_SENT, j->mid, NULL);
        }
        fail_local(s, j->req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "待发消息已不在");
        return;
    }
    if (j->fell_back) { /* 已按普通图片发过：条目（重发、对账、重启后恢复都用它）同样去掉贴纸标记，保持同一请求体 */
        strip_sticker(&it->body);
        strip_sticker(&it->json);
    }
    cc_api_result why;
    memset(&why, 0, sizeof why);
    switch (j->outcome) {
    case OUT_CONFIRMED: confirm(s, it, j->req, j->server_json, j->mid); return;
    case OUT_SESSION_UNSENT:
        /* 会话已失效、请求没发出：退回原状态（新消息原状态是“结果未知”：db 里停在 SENDING，原账号下次登录恢复为
         * UNCERTAIN；内存里同样记 UNCERTAIN，免得收尾被丢弃时卡在 SENDING） */
        why.fail = CC_FAIL_CANCELLED;
        snprintf(why.message, sizeof why.message, "会话已变化");
        apply_state(s, it, it->amb ? CC_DELIVERY_UNCERTAIN : it->prev, &why);
        fail_local(s, j->req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
        return;
    case OUT_SESSION_SENT:
        /* 会话变了但模块还没 reset（WS 线程上的被动结束把收尾排在队尾）：挂着的仍是本账号的数据（换账号一定先在后台
         * 线程上 reset）。请求已发出、结果未知。 */
        why.fail = CC_FAIL_CANCELLED;
        snprintf(why.message, sizeof why.message, "会话已变化");
        apply_state(s, it, CC_DELIVERY_UNCERTAIN, &why);
        fail_local(s, j->req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
        return;
    default: break;
    }
    /* 曾经不确定过（这次或之前）：拒绝也不能证明没落库（服务端的成员 / 拉黑 / 禁言检查在幂等重放之前） */
    int st = j->amb || it->amb ? CC_DELIVERY_UNCERTAIN : CC_DELIVERY_FAILED;
    apply_state(s, it, st, &j->res);
    if (j->req && s->ops.fail) s->ops.fail(s->ops.ctx, j->req, &j->res);
}

static void run_done(cc_send *s) {
    cc_mutex_lock(&s->qmu);
    snd_job *list = s->done;
    s->done = s->done_tail = NULL;
    cc_mutex_unlock(&s->qmu);
    while (list) {
        snd_job *n = list->next;
        apply_job(s, list);
        job_free(list);
        list = n;
    }
}

/* ---------------------------------------------------------------- 命令（后台线程） */

static void run_new(cc_send *s, int kind, cc_req req, const char *room, const char *lid, const char *input, uint64_t sess,
                    cc_net_cancel *cancel) {
    cc_session_info me;
    memset(&me, 0, sizeof me);
    if (!session_ok(s, sess, &me) || !me.user_id[0]) {
        fail_local(s, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
        return;
    }
    if (!id_chars_ok(room) || !cc_send_local_id_ok(lid) || find_item(s, lid)) {
        fail_local(s, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "参数无效");
        return;
    }
    if (cancel && cc_net_cancel_fired(cancel)) { /* 执行前已取消：什么都不做 */
        fail_local(s, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "已取消");
        return;
    }
    const char *deny = mode_deny(s);
    if (deny && kind != CC_SEND_CMD_HANDOFF) { /* FR-027：提交后、执行前运行模式变了（界面线程上已核对过一次）：不建待发行、不发 */
        fail_local(s, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, deny);
        return;
    }
    snd_item *it = calloc(1, sizeof *it);
    if (!it) {
        fail_local(s, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    it->room = dupz(room);
    it->lid = dupz(lid);
    it->kind = kind == CC_SEND_CMD_FORWARD ? KIND_FORWARD : KIND_MESSAGE;
    it->state = CC_DELIVERY_SENDING;
    it->prev = CC_DELIVERY_UNCERTAIN; /* 见 apply_job OUT_SESSION_UNSENT */
    it->idem = s->ops.relay_only && s->ops.relay_only(s->ops.ctx) == 0;
    bool ok = it->room && it->lid &&
              (it->kind == KIND_FORWARD
                   ? build_forward(s, room, lid, input, &me, it->idem, &it->body, &it->json, &it->sort)
                   : build_message(s, room, lid, input, &me, it->idem, &it->body, &it->json, &it->sort));
    if (!ok) {
        item_free(it);
        fail_local(s, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "消息内容无效");
        return;
    }
    int st = deny ? CC_DELIVERY_FAILED : CC_DELIVERY_SENDING; /* deny 只剩附件交接：建 FAILED 待发行，模式恢复后可重发 */
    it->state = st;
    add_item(s, it);
    struct cc_db *db = cur_db(s);
    if (db) {
        int rc = cc_db_msg_put_pending(db, room, lid, st, it->json);
        if (rc != 0) cc_log(CC_LOG_WARN, "send", "put pending failed rc=%d", rc);
    }
    cc_tl_hook_local(cur_tl(s), room, lid, st, it->json);
    emit_state(s, room, lid, st, NULL, NULL);
    if (deny) {
        fail_local(s, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, deny);
        return;
    }
    start_job(s, it, req, sess, cancel, false);
}

/* 取出某个作业已发完、等落地的成功结果（没有返回 NULL） */
static snd_job *take_done_confirmed(cc_send *s, uint64_t seq) {
    snd_job *hit = NULL;
    cc_mutex_lock(&s->qmu);
    for (snd_job **pp = &s->done, *prev = NULL; *pp; prev = *pp, pp = &(*pp)->next) {
        snd_job *j = *pp;
        if (j->seq != seq || j->outcome != OUT_CONFIRMED) continue;
        *pp = j->next;
        if (s->done_tail == j) s->done_tail = prev;
        j->next = NULL;
        hit = j;
        break;
    }
    cc_mutex_unlock(&s->qmu);
    if (hit && hit->gen != gen_get(s)) { /* 不会发生（reset 会清掉条目），保险 */
        job_free(hit);
        hit = NULL;
    }
    return hit;
}

/* 找本房间的一条可操作（FAILED / UNCERTAIN，或正由就绪对账重发）待发行；不行时以失败结束并返回 NULL。
 * 对账作业让位给用户：
 *   - 它已经发成功、结果还在等落地：采用这个结果——这条已发送，重发与丢弃都以 DONE（state "sent"，带服务端消息）结束，
 *     服务端行保留（丢弃不再删除已落库的消息，也不再发一次）；返回 NULL。
 *   - 否则取消它（排队中的不再发，在途的立即中断），之后它的结果因序号对不上而丢弃。在途请求恰好在取消前已被服务端收下
 *     时：重发带同一个键，服务端回首次那条（不重复）；丢弃则本地删掉，服务端那条随实时推送或补拉出现。 */
static snd_item *pick_local(cc_send *s, cc_req req, const char *room, const char *lid, uint64_t sess) {
    if (!session_ok(s, sess, NULL)) {
        fail_local(s, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
        return NULL;
    }
    snd_item *it = lid ? find_item(s, lid) : NULL;
    if (!it || !room || strcmp(it->room, room) != 0) {
        fail_local(s, req, CC_FAIL_NOT_FOUND, CC_ERR_INVALID, "没有这条待发消息");
        return NULL;
    }
    if (it->state == CC_DELIVERY_SENDING) {
        if (!it->autoj) {
            fail_local(s, req, CC_FAIL_UNKNOWN, CC_ERR_BUSY, "正在发送");
            return NULL;
        }
        snd_job *ok = take_done_confirmed(s, it->seq);
        if (ok) {
            confirm(s, it, req, ok->server_json, ok->mid);
            job_free(ok);
            return NULL;
        }
        cancel_seq(s, it->seq);
        it->seq = 0;
        it->autoj = false;
    }
    return it;
}

static void run_retry(cc_send *s, cc_req req, const char *room, const char *lid, uint64_t sess, cc_net_cancel *cancel) {
    const char *deny = mode_deny(s);
    if (deny) { /* FR-027：同 run_new；待发行保持原状态（可等模式允许后再重发或丢弃） */
        fail_local(s, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, deny);
        return;
    }
    snd_item *it = pick_local(s, req, room, lid, sess);
    if (!it) return;
    if (it->state != CC_DELIVERY_SENDING) it->prev = it->state; /* 取代对账作业时保留它之前的状态 */
    apply_state(s, it, CC_DELIVERY_SENDING, NULL);
    start_job(s, it, req, sess, cancel, false);
}

static void run_discard(cc_send *s, cc_req req, const char *room, const char *lid, uint64_t sess) {
    snd_item *it = pick_local(s, req, room, lid, sess);
    if (!it) return;
    struct cc_db *db = cur_db(s);
    if (db) {
        const char *ids[1] = { it->lid };
        int rc = cc_db_msgs_apply(db, it->room, NULL, 0, ids, 1, -1);
        if (rc != 0) cc_log(CC_LOG_WARN, "send", "discard delete failed rc=%d", rc);
    }
    const char *ids[1] = { it->lid };
    cc_tl_hook_remove(cur_tl(s), it->room, ids, 1);
    char *r = dupz(it->room), *l = dupz(it->lid);
    remove_item(s, it);
    if (r && l) {
        emit_state(s, r, l, CC_SEND_DISCARDED, NULL, NULL);
        emit_done(s, req, r, l, CC_SEND_DISCARDED, NULL, NULL);
    }
    free(r);
    free(l);
}

static int cmp_items(const void *a, const void *b) {
    const snd_item *x = *(const snd_item *const *)a, *y = *(const snd_item *const *)b;
    if (x->sort != y->sort) return x->sort < y->sort ? -1 : 1;
    return strcmp(x->lid, y->lid);
}

/* 就绪对账自动重提的条件：不确定、首发时就是 persist（服务端认键）、不太旧 */
static bool auto_ok(const snd_item *it, int64_t oldest) {
    return it->state == CC_DELIVERY_UNCERTAIN && it->idem && it->sort >= oldest;
}

static void set_recon_wait(cc_send *s, bool v) {
    cc_mutex_lock(&s->mu);
    s->recon_wait = v;
    s->recon_runs++;
    cc_mutex_unlock(&s->mu);
}

/* WS 就绪：幂等可用时，把此刻不确定的按时间先后各自动重发一次（同一个键；服务端回首次那条即确认）。只重提首发时就是
 * persist 的条目（首发时服务端不认键的，重提可能重复）。重发期间它们是 SENDING，下一次就绪不会重复提交；重发后仍不确定的
 * 等下一次就绪。超过 SEND_AUTO_MAX_AGE_US 的不自动重发，交给用户（很久以前没发出去的消息突然出现在会话里不合适）。
 * 此刻还不知道运行模式时记下，模式变为已知后（CC_SEND_CMD_MODE）补一次。 */
static void run_reconcile(cc_send *s, cc_net_cancel *cancel) {
    int mode = s->ops.relay_only ? s->ops.relay_only(s->ops.ctx) : -1;
    set_recon_wait(s, mode < 0);
    if (mode != 0) return;
    uint64_t sess = 0;
    if (!s->ops.session || !s->ops.session(s->ops.ctx, &sess, NULL)) return;
    if (cancel && cc_net_cancel_fired(cancel)) return;
    int64_t oldest = wall_us() - SEND_AUTO_MAX_AGE_US;
    size_t n = 0;
    for (snd_item *it = s->items; it; it = it->next) n += auto_ok(it, oldest);
    if (!n) return;
    snd_item **v = malloc(n * sizeof *v);
    if (!v) return;
    size_t k = 0;
    for (snd_item *it = s->items; it && k < n; it = it->next)
        if (auto_ok(it, oldest)) v[k++] = it;
    qsort(v, k, sizeof *v, cmp_items);
    /* 两段：先把这一批全部标为 SENDING，再统一开作业（T082 复核）。边标边开时，第一条的请求可能在后面几条还没标完时
     * 就已发出，界面与观察者会看到半批 SENDING、半批仍不确定 */
    for (size_t i = 0; i < k; i++) {
        v[i]->prev = v[i]->state;
        apply_state(s, v[i], CC_DELIVERY_SENDING, NULL);
    }
    for (size_t i = 0; i < k; i++) start_job(s, v[i], 0, sess, cancel, true);
    free(v);
}

void cc_send_run(cc_send *s, int kind, cc_req req, const char *a, const char *b, const char *c, uint64_t sess,
                 cc_net_cancel *cancel) {
    if (!s) return;
    switch (kind) {
    case CC_SEND_CMD_MESSAGE:
    case CC_SEND_CMD_HANDOFF:
    case CC_SEND_CMD_FORWARD: run_new(s, kind, req, a, b, c, sess, cancel); break;
    case CC_SEND_CMD_RETRY: run_retry(s, req, a, b, sess, cancel); break;
    case CC_SEND_CMD_DISCARD: run_discard(s, req, a, b, sess); break;
    case CC_SEND_CMD_RECONCILE: run_reconcile(s, cancel); break;
    case CC_SEND_CMD_MODE: { /* 运行模式可能变了：就绪对账因模式未知跳过过的，现在补一次 */
        cc_mutex_lock(&s->mu);
        bool wait = s->recon_wait;
        cc_mutex_unlock(&s->mu);
        if (wait && s->ops.relay_only && s->ops.relay_only(s->ops.ctx) >= 0) run_reconcile(s, cancel);
        break;
    }
    case CC_SEND_CMD_DONE: run_done(s); break;
    default: fail_local(s, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "未知命令"); break;
    }
}

/* ---------------------------------------------------------------- 恢复 */

void cc_send_on_login(cc_send *s) {
    if (!s) return;
    struct cc_db *db = cur_db(s);
    if (!db) return;
    char **v = NULL;
    size_t n = 0;
    if (cc_db_outbox(db, &v, &n) != 0) return;
    for (size_t i = 0; i < n; i++) {
        const char *room = v[2 * i], *lid = v[2 * i + 1];
        if (!room || !lid || find_item(s, lid)) continue;
        cc_db_msg m;
        memset(&m, 0, sizeof m);
        if (cc_db_msg_get(db, room, lid, &m) != 0) continue;
        cj_doc *d = m.json ? cj_read(m.json, strlen(m.json), NULL) : NULL;
        const cj_val *snd = cj_obj_get(cj_doc_get_root(d), "_send");
        const char *k = cj_get_str(cj_obj_get(snd, "kind"));
        const cj_val *body = cj_obj_get(snd, "body");
        snd_item *it = NULL;
        if (m.state != CC_DB_SENT && k && cj_is_obj(body) && cc_send_local_id_ok(lid)) it = calloc(1, sizeof *it);
        if (it) {
            it->room = dupz(room);
            it->lid = dupz(lid);
            it->kind = !strcmp(k, "forward") ? KIND_FORWARD : KIND_MESSAGE;
            it->body = cj_val_write(body, NULL);
            it->json = dupz(m.json);
            it->sort = m.sort_us;
            /* 上次停在发送中：进程在请求中途退出，结果未知 */
            it->state = m.state == CC_DB_SENDING ? CC_DELIVERY_UNCERTAIN : m.state;
            it->amb = it->state == CC_DELIVERY_UNCERTAIN;
            it->idem = cj_get_bool(cj_obj_get(snd, "idem")); /* 旧数据没有这个字段：按首发时不认幂等键处理 */
            if (!it->room || !it->lid || !it->body || !it->json) {
                item_free(it);
            } else {
                if (m.state != it->state) cc_db_msg_set_state(db, room, lid, it->state);
                add_item(s, it);
            }
        }
        cj_doc_free(d);
        cc_db_msg_clear(&m);
    }
    cc_db_strings_free(v, 2 * n);
}
