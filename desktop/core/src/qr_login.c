/* 扫码登录状态机（022 T074），规则见 qr_login.h。 */
#include "qr_login.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/time.h>
#endif

#include "chatly_model.h"
#include "json.h"
#include "log.h"
#include "model_json.h"
#include "thread.h"
#include "ws_session.h"

enum { ST_PENDING = 0, ST_CONFIRMED, ST_CANCELLED, ST_EXPIRED, ST_UNKNOWN };

#define MAX_CANCELS 16 /* 放弃一张码占两条（取消 + 取走） */
#define SECRET_CAP 128 /* subscribeSecret 的缓冲（含结尾 0）；更长的当作没有 */

static void wipe_buf(char *p, size_t n) {
    volatile char *v = p;
    for (size_t i = 0; i < n; i++) v[i] = 0;
}

struct cc_qrl {
    cc_api *api;
    cc_wss *ws; /* 匿名推送连接；没配 ws_url 或创建失败时为 NULL（只轮询） */
    cc_qrl_hooks hooks;
    cc_qrl_timing t;
    cc_thread thread;
    bool started;

    cc_mutex mu;
    cc_cond cv;
    bool quit;
    uint64_t gen;
    int phase;
    bool want_create;
    char qr_id[40];
    char secret[SECRET_CAP]; /* 当前会话的订阅凭据（只在内存；换代、终态、销毁时清零；空 = 服务端没返回） */
    char expires_at[64];
    uint64_t expire_mono; /* 本地估算的过期时刻（单调时钟，不含宽限） */
    uint64_t next_poll;
    int poll_failures;
    bool push_polled; /* 本二维码已因推送“confirmed 无码”追加过一次 GET（防风暴） */
    int renewal;
    /* 推送槽：WS 线程收下、状态机线程处理（只留一条：终态覆盖 pending，pending 不覆盖终态） */
    bool push_has;
    uint64_t push_gen;
    int push_status;
    char *push_code;
    /* 推送连接的目标订阅（空串 = 停止）：只在状态机线程里锁外调用 cc_wss_*（WS 回调与停止互斥） */
    char ws_want[40];
    char ws_want_secret[SECRET_CAP];
    bool ws_dirty;
    /* 兑换 */
    char *code;       /* 登录码（等同刷新令牌）：不写日志、不进事件，释放前清零 */
    bool retryable;   /* FAILED 时能否用 code 重试 */
    bool redeeming;
    cc_net_cancel *redeem_cancel;
    /* 状态机线程在途请求：http_cancel 绑定当前代的创建 / 轮询（换代即打断），aux_cancel 是取消请求（只在退出时打断） */
    cc_net_cancel *http_cancel, *aux_cancel;
    char cancel_ids[MAX_CANCELS][40];
    char cancel_secrets[MAX_CANCELS][SECRET_CAP]; /* 各条请求所属旧会话的凭据（取走登录码的 GET 要带它） */
    bool cancel_burn[MAX_CANCELS]; /* true：不是取消，而是匿名查询一次把服务端留着的登录码取走（见 drop_code_locked） */
    int ncancel;
    char code_qr[40];  /* code 所属的二维码 */
    char code_secret[SECRET_CAP]; /* code 所属会话的凭据（推送来的码由我们自己取走时要带） */
    bool code_push;    /* code 来自推送（服务端库里还留着同一个码，匿名查询仍能取走） */
    /* 最近一次失败（状态查询用） */
    int fail;
    cc_qrl_stats stats;
};

static const char *const k_phase_names[] = { "idle", "creating", "waiting", "signing_in", "done", "cancelled", "expired", "failed" };

static const char *phase_name(int p) {
    return p >= 0 && p < (int)(sizeof k_phase_names / sizeof k_phase_names[0]) ? k_phase_names[p] : "idle";
}

static void wipe_free(char *s) {
    if (!s) return;
    volatile char *p = s;
    while (*p) *p++ = 0;
    free(s);
}

static char *dup_str(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static int64_t wall_ms(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t t = (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime; /* 100 ns，自 1601 年 */
    return (int64_t)(t / 10000u) - 11644473600000LL;
#else
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
#endif
}

static bool is_uuid(const char *s) {
    if (!s || strlen(s) != 36) return false;
    for (int i = 0; i < 36; i++) {
        char c = s[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
            return false;
        }
    }
    return true;
}

static int parse_status(const char *s) {
    if (!s) return ST_UNKNOWN;
    if (strcmp(s, "pending") == 0) return ST_PENDING;
    if (strcmp(s, "confirmed") == 0) return ST_CONFIRMED;
    if (strcmp(s, "cancelled") == 0) return ST_CANCELLED;
    if (strcmp(s, "expired") == 0) return ST_EXPIRED;
    return ST_UNKNOWN; /* 契约只有四种；不认识的按 pending 处理（不自造 scanned） */
}

static const char *obj_str(const cj_val *o, const char *k1, const char *k2) {
    cj_val *v = cj_obj_get(o, k1);
    if (!cj_is_str(v) && k2) v = cj_obj_get(o, k2);
    return cj_is_str(v) ? cj_get_str(v) : NULL;
}

void cc_qrl_timing_default(cc_qrl_timing *t) {
    t->poll_ms = 2000;
    t->expiry_grace_ms = 30000;
    t->max_poll_failures = 5;
    t->max_renewals = 3;
    t->http_timeout_ms = 10000;
    t->min_ttl_ms = 60000;
}

/* ---------------------------------------------------------------- 事件（持锁） */

typedef struct {
    int fail, net_err;
    long status;
    bool has_code;
    int64_t code;
    const char *message;
} failinfo;

static void fail_from(failinfo *f, const cc_api_result *r) {
    memset(f, 0, sizeof *f);
    f->message = "";
    if (!r) {
        f->fail = CC_FAIL_UNKNOWN;
        f->net_err = CC_ERR_NOMEM;
        f->message = "内存不足";
        return;
    }
    f->fail = r->fail;
    f->net_err = r->net_err;
    f->status = r->status;
    f->has_code = r->has_code;
    f->code = r->code;
    f->message = r->message;
}

static void emit_locked(cc_qrl *q, const char *reason, const failinfo *f, const char *extra) {
    cc_qrl_update u;
    memset(&u, 0, sizeof u);
    u.gen = q->gen;
    u.phase = q->phase;
    u.qr_id = q->phase == CC_QRL_WAITING ? q->qr_id : "";
    u.expires_at = q->phase == CC_QRL_WAITING ? q->expires_at : "";
    if (q->phase == CC_QRL_WAITING) {
        uint64_t now = cc_now_ms();
        u.expires_in_ms = q->expire_mono > now ? (int64_t)(q->expire_mono - now) : 0;
    }
    u.renewal = q->renewal;
    u.reason = reason ? reason : "";
    u.message = "";
    if (f) {
        u.fail = f->fail;
        u.net_err = f->net_err;
        u.status = f->status;
        u.has_code = f->has_code;
        u.code = f->code;
        u.message = f->message ? f->message : "";
    }
    u.retryable = q->phase == CC_QRL_FAILED && q->retryable;
    u.extra_json = extra;
    cc_log(CC_LOG_INFO, "qr", "phase %s gen=%llu reason=%s renewal=%d fail=%d", phase_name(q->phase),
           (unsigned long long)q->gen, u.reason, q->renewal, u.fail);
    if (q->hooks.on_update) q->hooks.on_update(q->hooks.ctx, &u);
}

/* ---------------------------------------------------------------- 状态转换（持锁） */

static void set_ws_locked(cc_qrl *q, const char *qr_id, const char *secret) {
    if (!q->ws) return;
    snprintf(q->ws_want, sizeof q->ws_want, "%s", qr_id ? qr_id : "");
    wipe_buf(q->ws_want_secret, sizeof q->ws_want_secret);
    if (secret && qr_id) snprintf(q->ws_want_secret, sizeof q->ws_want_secret, "%s", secret);
    q->ws_dirty = true;
    cc_cond_broadcast(&q->cv);
}

static void queue_req_locked(cc_qrl *q, const char *qr_id, const char *secret, bool burn) {
    if (!qr_id || !qr_id[0] || q->quit) return;
    if (q->ncancel >= MAX_CANCELS) { /* 尽力而为：满了就丢（二维码 5 分钟后自然失效） */
        if (!burn) return;
        /* 取走比取消要紧（码一旦在库里就是可被查走的刷新令牌）：挤掉最早的一条取消 */
        int k = 0;
        while (k < q->ncancel && q->cancel_burn[k]) k++;
        if (k == q->ncancel) return;
        wipe_buf(q->cancel_secrets[k], SECRET_CAP);
        memmove(&q->cancel_ids[k], &q->cancel_ids[k + 1], (size_t)(q->ncancel - k - 1) * sizeof q->cancel_ids[0]);
        memmove(&q->cancel_secrets[k], &q->cancel_secrets[k + 1], (size_t)(q->ncancel - k - 1) * sizeof q->cancel_secrets[0]);
        wipe_buf(q->cancel_secrets[q->ncancel - 1], SECRET_CAP);
        memmove(&q->cancel_burn[k], &q->cancel_burn[k + 1], (size_t)(q->ncancel - k - 1) * sizeof q->cancel_burn[0]);
        q->ncancel--;
    }
    q->cancel_burn[q->ncancel] = burn;
    snprintf(q->cancel_secrets[q->ncancel], SECRET_CAP, "%s", secret ? secret : "");
    snprintf(q->cancel_ids[q->ncancel++], sizeof q->cancel_ids[0], "%s", qr_id);
    cc_cond_broadcast(&q->cv);
}

/* 放弃一张还在等待确认的二维码：先取消（服务端只对 pending 生效），再匿名查询一次（若手机已确认、码还在库里就取走）。
 * 只取消不够：手机可能刚确认（推送还在推送槽里、或下一次轮询还没到），这时 /cancel 报业务错误，码会一直留在库里，
 * 而 qr_id 公开显示过（复核 M1）。 */
static void queue_cancel_locked(cc_qrl *q, const char *qr_id, const char *secret) {
    queue_req_locked(q, qr_id, secret, false);
    queue_req_locked(q, qr_id, secret, true);
}

/* 丢弃登录码。码来自推送时，服务端库里还留着同一个码（推送不消费它，只有匿名查询会一次性取走），
 * 而二维码内容（qr_id）是公开显示过的：任何人此时查询都能拿到它——它就是这台桌面会话的刷新令牌。
 * 所以由我们自己匿名查询一次把它取走（结果丢弃）。（022 T074 本机联调发现，服务端问题另报） */
static void drop_code_locked(cc_qrl *q) {
    if (q->code && q->code_push) queue_req_locked(q, q->code_qr, q->code_secret, true);
    wipe_free(q->code);
    q->code = NULL;
    q->code_push = false;
    q->code_qr[0] = 0;
    wipe_buf(q->code_secret, sizeof q->code_secret);
}

static void drop_push_locked(cc_qrl *q) {
    q->push_has = false;
    wipe_free(q->push_code);
    q->push_code = NULL;
}

/* 作废当前代的在途请求与推送（不改阶段） */
static void bump_locked(cc_qrl *q) {
    q->gen++;
    q->want_create = false;
    drop_push_locked(q);
    if (q->http_cancel) cc_net_cancel_fire(q->http_cancel);
    if (q->redeeming && q->redeem_cancel) cc_net_cancel_fire(q->redeem_cancel);
    cc_cond_broadcast(&q->cv);
}

/* 到达终态：换代、停推送、清二维码；登录码只在“可重试的兑换失败”时保留 */
static void finish_locked(cc_qrl *q, int phase, const char *reason, const failinfo *f, bool retryable, const char *extra) {
    bump_locked(q);
    q->phase = phase;
    q->qr_id[0] = 0;
    wipe_buf(q->secret, sizeof q->secret);
    q->expires_at[0] = 0;
    q->retryable = phase == CC_QRL_FAILED && retryable && q->code;
    if (!q->retryable) drop_code_locked(q);
    q->fail = f ? f->fail : 0;
    set_ws_locked(q, NULL, NULL);
    emit_locked(q, reason, f, extra);
}

/* 开始一张新二维码（开始、重新开始、过期重取） */
static void begin_create_locked(cc_qrl *q, const char *reason) {
    bump_locked(q);
    q->phase = CC_QRL_CREATING;
    q->want_create = true;
    q->qr_id[0] = 0;
    wipe_buf(q->secret, sizeof q->secret);
    q->expires_at[0] = 0;
    q->poll_failures = 0;
    q->retryable = false;
    q->fail = 0;
    drop_code_locked(q);
    emit_locked(q, reason, NULL, NULL);
}

static void expire_locked(cc_qrl *q, const char *reason) {
    if (q->renewal < q->t.max_renewals) {
        q->renewal++;
        begin_create_locked(q, reason);
    } else {
        finish_locked(q, CC_QRL_EXPIRED, reason, NULL, false, NULL);
    }
}

static void enter_redeem_locked(cc_qrl *q, const char *reason) {
    q->phase = CC_QRL_SIGNING_IN;
    q->retryable = false;
    q->fail = 0;
    q->qr_id[0] = 0;
    wipe_buf(q->secret, sizeof q->secret);
    set_ws_locked(q, NULL, NULL);
    emit_locked(q, reason, NULL, NULL);
    if (!q->hooks.on_redeem || !q->hooks.on_redeem(q->hooks.ctx, q->gen)) {
        failinfo f;
        fail_from(&f, NULL);
        finish_locked(q, CC_QRL_FAILED, "nomem", &f, true, NULL);
    }
}

/* 一次状态观察（轮询或推送），只在 WAITING 时调用 */
static void observe_locked(cc_qrl *q, int st, const char *code, bool from_push) {
    switch (st) {
    case ST_CANCELLED: finish_locked(q, CC_QRL_CANCELLED, "server_cancelled", NULL, false, NULL); break;
    case ST_EXPIRED: expire_locked(q, "expired"); break;
    case ST_CONFIRMED:
        if (code && *code) {
            char *c = dup_str(code);
            if (!c) {
                failinfo f;
                fail_from(&f, NULL);
                finish_locked(q, CC_QRL_FAILED, "nomem", &f, false, NULL);
                break;
            }
            drop_code_locked(q);
            q->code = c;
            q->code_push = from_push;
            snprintf(q->code_qr, sizeof q->code_qr, "%s", q->qr_id);
            snprintf(q->code_secret, sizeof q->code_secret, "%s", q->secret);
            drop_push_locked(q);
            if (q->http_cancel) cc_net_cancel_fire(q->http_cancel); /* 在途的轮询不再需要（结果按阶段丢弃） */
            enter_redeem_locked(q, "redeem");
        } else if (from_push) {
            /* 推送里的无码 confirmed 可能只是脱敏（旧节点 / 未判为已校验订阅者）：码仍在库里，
             * 交给带 secret 的 GET 裁决；每个二维码只追加一次，避免推送反复到达造成 GET 风暴 */
            if (!q->push_polled) {
                q->push_polled = true;
                q->next_poll = cc_now_ms();
            }
        } else {
            expire_locked(q, "consumed"); /* GET 也无码：登录码已被取走，会话已消费，只能换新二维码 */
        }
        break;
    default: break; /* pending / 未知：等下次轮询或本地过期 */
    }
}

/* ---------------------------------------------------------------- 请求（锁外） */

/* secret 非空时带请求头 X-Qr-Subscribe-Secret（头缓冲用后清零） */
static int http(cc_qrl *q, const char *method, const char *path, const char *secret, cc_net_cancel *tok, cc_api_result *r) {
    cc_api_req req;
    memset(&req, 0, sizeof req);
    char hdr[SECRET_CAP + 32];
    hdr[0] = 0;
    if (secret && secret[0]) {
        snprintf(hdr, sizeof hdr, "X-Qr-Subscribe-Secret: %s", secret);
        req.extra_header = hdr;
    }
    req.method = method;
    req.path = path;
    if (method && strcmp(method, "POST") == 0) req.json = "{}";
    req.timeout_ms = q->t.http_timeout_ms;
    req.cancel = tok;
    int rc = cc_api_call(q->api, &req, r);
    wipe_buf(hdr, sizeof hdr);
    return rc;
}

/* ---------------------------------------------------------------- 状态机线程 */

static void do_ws(cc_qrl *q) { /* 持锁进、持锁出 */
    q->ws_dirty = false;
    char id[40], sec[SECRET_CAP];
    snprintf(id, sizeof id, "%s", q->ws_want);
    snprintf(sec, sizeof sec, "%s", q->ws_want_secret);
    cc_mutex_unlock(&q->mu);
    if (id[0]) cc_wss_set_qr_secret(q->ws, id, sec);
    else cc_wss_stop(q->ws, CC_WS_STOP_REQUESTED);
    wipe_buf(sec, sizeof sec);
    cc_mutex_lock(&q->mu);
}

static void do_cancel_request(cc_qrl *q) {
    char id[40], sec[SECRET_CAP];
    snprintf(id, sizeof id, "%s", q->cancel_ids[0]);
    snprintf(sec, sizeof sec, "%s", q->cancel_secrets[0]);
    bool burn = q->cancel_burn[0];
    memmove(q->cancel_secrets[0], q->cancel_secrets[1], (size_t)(q->ncancel - 1) * sizeof q->cancel_secrets[0]);
    wipe_buf(q->cancel_secrets[q->ncancel - 1], SECRET_CAP);
    memmove(q->cancel_ids[0], q->cancel_ids[1], (size_t)(q->ncancel - 1) * sizeof q->cancel_ids[0]);
    memmove(&q->cancel_burn[0], &q->cancel_burn[1], (size_t)(q->ncancel - 1) * sizeof q->cancel_burn[0]);
    q->ncancel--;
    cc_net_cancel *tok = cc_net_cancel_new();
    q->aux_cancel = tok;
    if (burn) q->stats.burns_sent++;
    else q->stats.cancels_sent++;
    cc_mutex_unlock(&q->mu);
    char path[96];
    snprintf(path, sizeof path, burn ? "/auth/qr/sessions/%s" : "/auth/qr/sessions/%s/cancel", id);
    cc_api_result r;
    http(q, burn ? "GET" : "POST", path, burn ? sec : NULL, tok, &r); /* 尽力而为：已处理或网络问题都不管 */
    wipe_buf(sec, sizeof sec);
    cc_api_result_free_secret(&r); /* 取走的登录码随响应清零丢弃 */
    cc_mutex_lock(&q->mu);
    q->aux_cancel = NULL;
    cc_net_cancel_free(tok);
}

static void do_create(cc_qrl *q) {
    q->want_create = false;
    uint64_t g = q->gen;
    cc_net_cancel *tok = cc_net_cancel_new();
    if (!tok) {
        failinfo f;
        fail_from(&f, NULL);
        finish_locked(q, CC_QRL_FAILED, "nomem", &f, false, NULL);
        return;
    }
    q->http_cancel = tok;
    q->stats.creates++;
    cc_mutex_unlock(&q->mu);
    cc_api_result r;
    int rc = http(q, "POST", "/auth/qr/sessions", NULL, tok, &r);
    const char *id = rc == 0 ? obj_str(r.payload, "qrId", "qr_id") : NULL;
    const char *exp = rc == 0 ? obj_str(r.payload, "expiresAt", "expires_at") : NULL;
    bool ok = rc == 0 && is_uuid(id);
    /* subscribeSecret：旧服务端不返回，缺失、过长或含控制字符都当没有（完全按旧行为，不带 secret） */
    char secret[SECRET_CAP];
    secret[0] = 0;
    const char *sv = rc == 0 ? obj_str(r.payload, "subscribeSecret", "subscribe_secret") : NULL;
    if (sv && strlen(sv) < sizeof secret) {
        bool clean = true;
        for (const char *c = sv; *c; c++)
            if ((unsigned char)*c <= 0x20 || (unsigned char)*c >= 0x7f) clean = false;
        if (clean) snprintf(secret, sizeof secret, "%s", sv);
    }
    int64_t exp_ms = ok && exp ? cc_parse_time_ms(exp) : 0;
    int64_t wall = wall_ms();
    cc_mutex_lock(&q->mu);
    q->http_cancel = NULL;
    cc_net_cancel_free(tok);
    if (g != q->gen || q->quit) { /* 创建期间已取消或重新开始：迟到的码也尽力作废 */
        if (ok) queue_cancel_locked(q, id, secret);
        wipe_buf(secret, sizeof secret);
        cc_api_result_free_secret(&r);
        return;
    }
    if (rc != 0 || !ok) {
        failinfo f;
        fail_from(&f, &r);
        if (rc == 0) { /* 2xx 但缺字段或 qrId 不是 UUID */
            f.fail = CC_FAIL_DECODING;
            f.message = "扫码会话响应缺少 qrId";
        }
        finish_locked(q, CC_QRL_FAILED, "create_failed", &f, false, NULL);
        wipe_buf(secret, sizeof secret);
        cc_api_result_free_secret(&r);
        return;
    }
    /* 本地过期估算：服务端过期时刻减本机时钟，夹在 [min_ttl, 10 分钟]（防本机时钟偏差把它算成立即过期或很久以后） */
    int64_t ttl = exp_ms > 0 ? exp_ms - wall : 5 * 60 * 1000;
    if (ttl < q->t.min_ttl_ms) ttl = q->t.min_ttl_ms;
    if (ttl > 10 * 60 * 1000) ttl = 10 * 60 * 1000;
    uint64_t now = cc_now_ms();
    snprintf(q->qr_id, sizeof q->qr_id, "%s", id);
    snprintf(q->secret, sizeof q->secret, "%s", secret);
    snprintf(q->expires_at, sizeof q->expires_at, "%s", exp ? exp : "");
    q->expire_mono = now + (uint64_t)ttl;
    q->next_poll = now + (uint64_t)q->t.poll_ms;
    q->poll_failures = 0;
    q->push_polled = false;
    q->phase = CC_QRL_WAITING;
    set_ws_locked(q, q->qr_id, q->secret);
    emit_locked(q, "created", NULL, NULL);
    wipe_buf(secret, sizeof secret);
    cc_api_result_free_secret(&r);
}

static void do_poll(cc_qrl *q) {
    uint64_t g = q->gen;
    char id[40], sec[SECRET_CAP];
    snprintf(id, sizeof id, "%s", q->qr_id);
    snprintf(sec, sizeof sec, "%s", q->secret);
    cc_net_cancel *tok = cc_net_cancel_new();
    if (!tok) {
        wipe_buf(sec, sizeof sec);
        q->next_poll = cc_now_ms() + (uint64_t)q->t.poll_ms;
        return;
    }
    q->http_cancel = tok;
    q->stats.polls++;
    cc_mutex_unlock(&q->mu);
    char path[64];
    snprintf(path, sizeof path, "/auth/qr/sessions/%s", id);
    cc_api_result r;
    int rc = http(q, "GET", path, sec, tok, &r);
    wipe_buf(sec, sizeof sec);
    int st = rc == 0 ? parse_status(obj_str(r.payload, "status", NULL)) : ST_UNKNOWN;
    const char *code = rc == 0 ? obj_str(r.payload, "loginCode", "login_code") : NULL;
    cc_mutex_lock(&q->mu);
    q->http_cancel = NULL;
    cc_net_cancel_free(tok);
    if (g != q->gen || q->quit || q->phase != CC_QRL_WAITING) { /* 迟到：已换代、取消或推送已先确认 */
        cc_api_result_free_secret(&r);
        return;
    }
    if (rc != 0) {
        if (r.fail == CC_FAIL_NOT_FOUND) {
            expire_locked(q, "not_found"); /* 会话在服务端已不存在，等同过期 */
        } else if (++q->poll_failures >= q->t.max_poll_failures) {
            failinfo f;
            fail_from(&f, &r);
            finish_locked(q, CC_QRL_FAILED, "poll_failed", &f, false, NULL);
        } else {
            q->next_poll = cc_now_ms() + (uint64_t)q->t.poll_ms;
        }
        cc_api_result_free(&r);
        return;
    }
    q->poll_failures = 0;
    observe_locked(q, st, code, false);
    if (g == q->gen && q->phase == CC_QRL_WAITING) q->next_poll = cc_now_ms() + (uint64_t)q->t.poll_ms;
    cc_api_result_free_secret(&r); /* 响应里可能有登录码 */
}

static void run(void *p) {
    cc_qrl *q = (cc_qrl *)p;
    cc_mutex_lock(&q->mu);
    while (!q->quit) {
        if (q->ws_dirty) {
            do_ws(q);
            continue;
        }
        if (q->phase == CC_QRL_CREATING && q->want_create) {
            do_create(q);
            continue;
        }
        if (q->phase == CC_QRL_WAITING && q->push_has) {
            int st = q->push_status;
            char *code = q->push_code;
            bool cur = q->push_gen == q->gen;
            q->push_code = NULL;
            q->push_has = false;
            if (cur) {
                q->stats.pushes_taken++;
                observe_locked(q, st, code, true);
            } else {
                q->stats.pushes_dropped++;
            }
            wipe_free(code);
            continue;
        }
        if (q->ncancel > 0) {
            do_cancel_request(q);
            continue;
        }
        if (q->phase == CC_QRL_WAITING) {
            uint64_t now = cc_now_ms();
            uint64_t hard = q->expire_mono + (uint64_t)q->t.expiry_grace_ms;
            if (now >= hard) {
                expire_locked(q, "local_expiry");
                continue;
            }
            if (now >= q->next_poll) {
                do_poll(q);
                continue;
            }
            uint64_t until = q->next_poll < hard ? q->next_poll : hard;
            cc_cond_timedwait(&q->cv, &q->mu, (uint32_t)(until - now));
            continue;
        }
        cc_cond_wait(&q->cv, &q->mu);
    }
    cc_mutex_unlock(&q->mu);
}

/* ---------------------------------------------------------------- 推送（WS 会话线程） */

static void ws_event(void *ctx, int channel, int kind, const char *text, size_t len, const cj_val *root) {
    (void)channel;
    (void)text;
    (void)len;
    cc_qrl *q = (cc_qrl *)ctx;
    if (kind != CC_WSE_QR_STATUS_CHANGED || !cj_is_obj(root)) return;
    const char *id = obj_str(root, "qr_id", "qrId");
    int st = parse_status(obj_str(root, "status", NULL));
    const char *code = obj_str(root, "login_code", "loginCode");
    cc_mutex_lock(&q->mu);
    if (q->phase != CC_QRL_WAITING || !id || strcmp(id, q->qr_id) != 0) { /* 旧二维码或别的会话：丢弃 */
        q->stats.pushes_dropped++;
    } else if (!q->push_has || q->push_status == ST_PENDING || q->push_status == ST_UNKNOWN) {
        char *c = code && *code ? dup_str(code) : NULL;
        if (code && *code && !c) { /* 内存不足：丢掉这条推送，由轮询拿同一个码（轮询是登录码的第一个取用方） */
            q->stats.pushes_dropped++;
        } else {
            drop_push_locked(q);
            q->push_has = true;
            q->push_gen = q->gen;
            q->push_status = st;
            q->push_code = c;
            cc_cond_broadcast(&q->cv);
        }
    } else {
        q->stats.pushes_dropped++;
    }
    cc_mutex_unlock(&q->mu);
}

/* ---------------------------------------------------------------- 公开（核心内部） */

cc_qrl *cc_qrl_create(const cc_qrl_config *cfg) {
    if (!cfg || !cfg->api) return NULL;
    cc_qrl *q = calloc(1, sizeof *q);
    if (!q) return NULL;
    q->api = cfg->api;
    q->hooks = cfg->hooks;
    if (cfg->timing) q->t = *cfg->timing;
    else cc_qrl_timing_default(&q->t);
    cc_mutex_init(&q->mu);
    cc_cond_init(&q->cv);
    if (cfg->ws_url && *cfg->ws_url && cfg->net) {
        cc_wss_config wc;
        memset(&wc, 0, sizeof wc);
        wc.net = cfg->net;
        wc.ws_url = cfg->ws_url;
        wc.platform = cfg->platform;
        wc.version = cfg->version;
        wc.build = cfg->build;
        wc.channel = CC_WS_QR;
        wc.hooks.on_event = ws_event;
        wc.hooks.ctx = q;
        q->ws = cc_wss_create(&wc); /* 失败时只轮询 */
    }
    return q;
}

void cc_qrl_destroy(cc_qrl *q) {
    if (!q) return;
    cc_mutex_lock(&q->mu);
    q->quit = true;
    if (q->http_cancel) cc_net_cancel_fire(q->http_cancel);
    if (q->aux_cancel) cc_net_cancel_fire(q->aux_cancel);
    if (q->redeem_cancel) cc_net_cancel_fire(q->redeem_cancel);
    cc_cond_broadcast(&q->cv);
    cc_mutex_unlock(&q->mu);
    if (q->started) cc_thread_join(&q->thread);
    cc_wss_destroy(q->ws);
    wipe_free(q->code);
    wipe_free(q->push_code);
    wipe_buf(q->secret, sizeof q->secret);
    wipe_buf(q->ws_want_secret, sizeof q->ws_want_secret);
    wipe_buf(&q->cancel_secrets[0][0], sizeof q->cancel_secrets);
    wipe_buf(q->code_secret, sizeof q->code_secret);
    cc_net_cancel_free(q->redeem_cancel);
    cc_cond_destroy(&q->cv);
    cc_mutex_destroy(&q->mu);
    free(q);
}

uint64_t cc_qrl_start(cc_qrl *q) {
    if (!q) return 0;
    cc_mutex_lock(&q->mu);
    if (q->quit) {
        cc_mutex_unlock(&q->mu);
        return 0;
    }
    if (!q->started) {
        if (cc_thread_start(&q->thread, run, q) != 0) {
            cc_mutex_unlock(&q->mu);
            return 0;
        }
        q->started = true;
    }
    if (q->phase == CC_QRL_WAITING) queue_cancel_locked(q, q->qr_id, q->secret); /* 旧码尽力作废，免得手机还能确认一个弃用的码 */
    q->renewal = 0;
    begin_create_locked(q, "start");
    uint64_t g = q->gen;
    cc_mutex_unlock(&q->mu);
    return g;
}

void cc_qrl_cancel(cc_qrl *q) {
    if (!q) return;
    cc_mutex_lock(&q->mu);
    int p = q->phase;
    if (p == CC_QRL_CREATING || p == CC_QRL_WAITING || p == CC_QRL_SIGNING_IN || (p == CC_QRL_FAILED && q->code)) {
        if (p == CC_QRL_WAITING) queue_cancel_locked(q, q->qr_id, q->secret);
        finish_locked(q, CC_QRL_CANCELLED, "user_cancelled", NULL, false, NULL);
    }
    cc_mutex_unlock(&q->mu);
}

int cc_qrl_retry(cc_qrl *q) {
    if (!q) return CC_ERR_INVALID;
    cc_mutex_lock(&q->mu);
    int rc = CC_ERR_INVALID;
    if (q->phase == CC_QRL_FAILED && q->retryable && q->code && !q->redeeming && !q->quit) {
        bump_locked(q);
        enter_redeem_locked(q, "retry");
        rc = 0;
    }
    cc_mutex_unlock(&q->mu);
    return rc;
}

void cc_qrl_status(cc_qrl *q, cc_qr_login_status *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!q) return;
    cc_mutex_lock(&q->mu);
    out->phase = q->phase;
    out->gen = q->gen;
    if (q->phase == CC_QRL_WAITING) {
        snprintf(out->qr_id, sizeof out->qr_id, "%s", q->qr_id);
        snprintf(out->expires_at, sizeof out->expires_at, "%s", q->expires_at);
        uint64_t now = cc_now_ms();
        out->expires_in_ms = q->expire_mono > now ? (int64_t)(q->expire_mono - now) : 0;
    }
    out->renewal = q->renewal;
    out->retryable = q->phase == CC_QRL_FAILED && q->retryable;
    out->fail = q->fail;
    cc_mutex_unlock(&q->mu);
    if (q->ws) {
        cc_ws_status st;
        cc_wss_status(q->ws, &st);
        out->push_ready = st.state == CC_WS_STATE_READY;
    }
}

bool cc_qrl_redeem_begin(cc_qrl *q, uint64_t gen, char *code, size_t cap, cc_net_cancel **cancel) {
    if (code && cap) code[0] = 0;
    *cancel = NULL;
    if (!q || !code) return false;
    cc_mutex_lock(&q->mu);
    bool ok = !q->quit && gen == q->gen && q->phase == CC_QRL_SIGNING_IN && q->code && !q->redeeming &&
              strlen(q->code) < cap;
    if (ok) {
        cc_net_cancel *tok = cc_net_cancel_new();
        if (!tok) {
            failinfo f;
            fail_from(&f, NULL);
            finish_locked(q, CC_QRL_FAILED, "nomem", &f, true, NULL);
            ok = false;
        } else {
            memcpy(code, q->code, strlen(q->code) + 1);
            q->redeeming = true;
            q->redeem_cancel = tok;
            *cancel = tok;
        }
    } else if (!q->quit && gen == q->gen && q->phase == CC_QRL_SIGNING_IN && !q->redeeming) {
        /* 登录码放不下（服务端格式变了）：不卡在 SIGNING_IN */
        failinfo f;
        fail_from(&f, NULL);
        f.fail = CC_FAIL_DECODING;
        f.net_err = 0;
        f.message = "登录码格式不对";
        finish_locked(q, CC_QRL_FAILED, "redeem_failed", &f, false, NULL);
    }
    cc_mutex_unlock(&q->mu);
    return ok;
}

static bool redeem_retryable(const cc_api_result *r) {
    if (!r) return true;
    switch (r->fail) {
    case CC_FAIL_OFFLINE:
    case CC_FAIL_TIMEOUT:
    case CC_FAIL_SERVER:
    case CC_FAIL_DECODING:
    case CC_FAIL_INVALID_RESPONSE: return true;
    default: return r->status == 429;
    }
}

void cc_qrl_redeem_end(cc_qrl *q, uint64_t gen, int outcome, const cc_api_result *r, const char *extra_json) {
    if (!q) return;
    cc_mutex_lock(&q->mu);
    q->redeeming = false;
    cc_net_cancel_free(q->redeem_cancel);
    q->redeem_cancel = NULL;
    if (outcome == CC_QRL_REDEEM_OK) {
        /* 会话已经建立：即使期间被取消或重新开始也如实报告（等待中的新码尽力作废） */
        if (q->phase == CC_QRL_WAITING) queue_cancel_locked(q, q->qr_id, q->secret);
        finish_locked(q, CC_QRL_DONE, "signed_in", NULL, false, extra_json);
    } else if (gen == q->gen && q->phase == CC_QRL_SIGNING_IN) {
        if (outcome == CC_QRL_REDEEM_SUPERSEDED) {
            finish_locked(q, CC_QRL_CANCELLED, "superseded", NULL, false, NULL);
        } else {
            failinfo f;
            fail_from(&f, r);
            finish_locked(q, CC_QRL_FAILED, "redeem_failed", &f, redeem_retryable(r), NULL);
        }
    }
    cc_mutex_unlock(&q->mu);
}

void cc_qrl_get_stats(cc_qrl *q, cc_qrl_stats *out) {
    memset(out, 0, sizeof *out);
    if (!q) return;
    cc_mutex_lock(&q->mu);
    *out = q->stats;
    cc_mutex_unlock(&q->mu);
}
