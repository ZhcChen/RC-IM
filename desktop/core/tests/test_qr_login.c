/* 扫码登录状态机（022 T074）：创建失败、轮询、WS 加速、过期重取、取消、兑换失败与重试、迟到事件丢弃、
 * 与密码登录交错、取消打断兑换、二维码矩阵。服务端用 testsrv 的 SRV_HTTP_FN（扫码与认证接口）与 wssrv（匿名推送）。 */
#include <stdint.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/api.h"
#include "../src/fileio.h"
#include "../src/net.h"
#include "../src/qr.h"
#include "../src/qr_login.h"
#include "../src/thread.h"
#include "test.h"
#include "wssrv.h"

/* ---------------------------------------------------------------- 假服务端 */

enum { SS_PENDING = 0, SS_CONFIRMED, SS_CANCELLED, SS_EXPIRED, SS_GONE, SS_ERROR };

static struct {
    cc_mutex mu;
    bool inited;
    int next_id;
    int create_status;   /* 非 0：创建回这个状态 */
    int create_bad;      /* 1：200 但 qrId 不是 UUID */
    int create_delay_ms;
    char expires_at[64];
    struct {
        char id[40];
        int st;
        char code[64];
        bool taken;
        char secret[48]; /* secret_mode 时创建返回的 subscribeSecret */
    } s[64];
    int ns;
    int creates, polls, polls_started, poll_delay_ms;
    char cancelled[32][40];
    int ncancelled;
    int refresh_status;     /* 非 0：兑换回这个状态 */
    int refresh_delay_ms;
    int refreshes;
    int ent_gets; /* GET /users/me/entitlements（扫码登录后也要拉权益，同密码登录） */
    char refresh_body[1024];
    int login_delay_ms;
    int logins;
    int empty_code; /* 1：确认但没有码时回 "loginCode":""（而不是不带这个键） */
    char subs[32][40];
    char sub_sec[32][48]; /* 该订阅帧带的 subscribe_secret（无则空串） */
    bool sub_has_key[32];
    int nsubs;
    int secret_mode; /* 1：创建会话响应带 subscribeSecret（"SEC-<序号>"），带 secret 才能取到登录码；0：旧服务端，不返回 */
    struct {         /* 每次 GET 轮询（含取走用的）带的请求头 */
        char id[40];
        char sec[48];
        bool has;
    } gets[128];
    int ngets;
    char pushq[16][256];
    int npush;
    int http_port;           /* T092：头像签名回本服务端的 /obj/ */
    int avatar_signs, obj_gets;
} g_q;

static void q_reset(void) {
    if (!g_q.inited) cc_mutex_init(&g_q.mu);
    cc_mutex_lock(&g_q.mu);
    cc_mutex m = g_q.mu;
    memset(&g_q, 0, sizeof g_q);
    g_q.mu = m;
    g_q.inited = true;
    snprintf(g_q.expires_at, sizeof g_q.expires_at, "2099-01-01T00:00:00.123456789+00:00");
    cc_mutex_unlock(&g_q.mu);
}

static int q_get(int *f) {
    cc_mutex_lock(&g_q.mu);
    int v = *f;
    cc_mutex_unlock(&g_q.mu);
    return v;
}

static void q_set(int *f, int v) {
    cc_mutex_lock(&g_q.mu);
    *f = v;
    cc_mutex_unlock(&g_q.mu);
}

static void qr_id_of(int n, char out[40]) { snprintf(out, 40, "00000000-0000-4000-8000-%012d", n); }

/* 设置某个二维码在服务端的状态 */
static void q_state(const char *id, int st, const char *code) {
    cc_mutex_lock(&g_q.mu);
    for (int i = 0; i < g_q.ns; i++)
        if (strcmp(g_q.s[i].id, id) == 0) {
            g_q.s[i].st = st;
            snprintf(g_q.s[i].code, sizeof g_q.s[i].code, "%s", code ? code : "");
            g_q.s[i].taken = false;
        }
    cc_mutex_unlock(&g_q.mu);
}

static bool q_cancelled(const char *id) {
    bool hit = false;
    cc_mutex_lock(&g_q.mu);
    for (int i = 0; i < g_q.ncancelled; i++) hit |= strcmp(g_q.cancelled[i], id) == 0;
    cc_mutex_unlock(&g_q.mu);
    return hit;
}

static bool q_subscribed(const char *id) {
    bool hit = false;
    cc_mutex_lock(&g_q.mu);
    for (int i = 0; i < g_q.nsubs; i++) hit |= strcmp(g_q.subs[i], id) == 0;
    cc_mutex_unlock(&g_q.mu);
    return hit;
}

/* 排一条推送（下一个 WS 连接循环发出） */
static void q_push(const char *id, const char *status, const char *code) {
    cc_mutex_lock(&g_q.mu);
    if (g_q.npush < 16) {
        if (code)
            snprintf(g_q.pushq[g_q.npush++], sizeof g_q.pushq[0],
                     "{\"type\":\"qr_status_changed\",\"qr_id\":\"%s\",\"status\":\"%s\",\"login_code\":\"%s\"}", id, status, code);
        else
            snprintf(g_q.pushq[g_q.npush++], sizeof g_q.pushq[0],
                     "{\"type\":\"qr_status_changed\",\"qr_id\":\"%s\",\"status\":\"%s\",\"login_code\":null}", id, status);
    }
    cc_mutex_unlock(&g_q.mu);
}

static void user_reply(testsrv_reply *out, const char *uid, const char *name, int n) {
    out->status = 200;
    snprintf(out->body, sizeof out->body,
             "{\"token\":\"T%d\",\"refresh_token\":\"R%d\",\"device_id\":\"dev-%s\",\"user\":{\"id\":\"%s\",\"username\":\"%s\","
             "\"nickname\":\"%s\",\"avatar_url\":null,\"status\":\"active\"}}",
             n, n, uid, uid, name, name);
}

static void qr_http(void *user, const char *method, const char *path, const char *head, const char *body,
                    testsrv_reply *out) {
    (void)user;
    bool post = strcmp(method, "POST") == 0;
    const char *pre = "/auth/qr/sessions";
    char hsec[64] = ""; /* 请求头 X-Qr-Subscribe-Secret */
    bool hhas = false;
    {
        const char *h = head ? strstr(head, "X-Qr-Subscribe-Secret: ") : NULL;
        if (h) {
            hhas = true;
            h += strlen("X-Qr-Subscribe-Secret: ");
            size_t k = strcspn(h, "\r\n");
            if (k >= sizeof hsec) k = sizeof hsec - 1;
            memcpy(hsec, h, k);
            hsec[k] = 0;
        }
    }
    size_t pl = strlen(pre);
    cc_mutex_lock(&g_q.mu);
    if (post && strcmp(path, pre) == 0) {
        g_q.creates++;
        out->delay_ms = g_q.create_delay_ms;
        if (g_q.create_status) {
            out->status = g_q.create_status;
            snprintf(out->body, sizeof out->body, "{\"code\":50000,\"message\":\"boom\"}");
        } else if (g_q.create_bad) {
            out->status = 200;
            snprintf(out->body, sizeof out->body, "{\"qrId\":\"../x\",\"expiresAt\":\"%s\"}", g_q.expires_at);
        } else {
            char id[40];
            qr_id_of(++g_q.next_id, id);
            if (g_q.ns < 64) {
                memset(&g_q.s[g_q.ns], 0, sizeof g_q.s[0]);
                snprintf(g_q.s[g_q.ns].id, sizeof g_q.s[0].id, "%s", id);
                if (g_q.secret_mode) snprintf(g_q.s[g_q.ns].secret, sizeof g_q.s[0].secret, "SEC-%d", g_q.next_id);
                g_q.ns++;
            }
            out->status = 200;
            if (g_q.secret_mode)
                snprintf(out->body, sizeof out->body, "{\"qrId\":\"%s\",\"expiresAt\":\"%s\",\"subscribeSecret\":\"SEC-%d\"}", id,
                         g_q.expires_at, g_q.next_id);
            else
                snprintf(out->body, sizeof out->body, "{\"qrId\":\"%s\",\"expiresAt\":\"%s\"}", id, g_q.expires_at);
        }
    } else if (!post && strncmp(path, pre, pl) == 0 && path[pl] == '/' && !strchr(path + pl + 1, '/')) {
        const char *id = path + pl + 1;
        g_q.polls_started++;
        out->delay_ms = g_q.poll_delay_ms;
        g_q.polls++;
        int ix = -1;
        for (int i = 0; i < g_q.ns; i++)
            if (strcmp(g_q.s[i].id, id) == 0) ix = i;
        if (g_q.ngets < 128) {
            snprintf(g_q.gets[g_q.ngets].id, sizeof g_q.gets[0].id, "%s", id);
            snprintf(g_q.gets[g_q.ngets].sec, sizeof g_q.gets[0].sec, "%s", hsec);
            g_q.gets[g_q.ngets++].has = hhas;
        }
        /* 同服务端：会话有 secret 时，未带正确 secret 的 GET 只看到 {"status":"confirmed"}（不带码、不消费） */
        bool unauth = ix >= 0 && g_q.s[ix].secret[0] && strcmp(g_q.s[ix].secret, hsec) != 0;
        if (ix < 0 || g_q.s[ix].st == SS_GONE) {
            out->status = 404;
            snprintf(out->body, sizeof out->body, "{\"code\":40400,\"message\":\"扫码会话不存在\"}");
        } else if (g_q.s[ix].st == SS_ERROR) {
            out->status = 500;
            snprintf(out->body, sizeof out->body, "{\"message\":\"db\"}");
        } else {
            static const char *const names[] = { "pending", "confirmed", "cancelled", "expired" };
            out->status = 200;
            if (unauth && g_q.s[ix].st == SS_CONFIRMED) {
                snprintf(out->body, sizeof out->body, "{\"status\":\"confirmed\"}");
            } else if (g_q.s[ix].st == SS_CONFIRMED && !g_q.s[ix].taken && g_q.s[ix].code[0]) {
                g_q.s[ix].taken = true; /* 一次性取走（同服务端 consume_login_code） */
                snprintf(out->body, sizeof out->body, "{\"status\":\"confirmed\",\"loginCode\":\"%s\"}", g_q.s[ix].code);
            } else if (g_q.s[ix].st == SS_CONFIRMED && !g_q.s[ix].taken) { /* 确认了但没有码（测“已被取走”） */
                snprintf(out->body, sizeof out->body, g_q.empty_code ? "{\"status\":\"confirmed\",\"loginCode\":\"\"}"
                                                                     : "{\"status\":\"confirmed\"}");
            } else if (g_q.s[ix].st == SS_CONFIRMED) {
                snprintf(out->body, sizeof out->body, "{\"status\":\"expired\"}");
            } else {
                snprintf(out->body, sizeof out->body, "{\"status\":\"%s\"}", names[g_q.s[ix].st]);
            }
        }
    } else if (post && strncmp(path, pre, pl) == 0 && strstr(path, "/cancel")) {
        if (g_q.ncancelled < 32) {
            snprintf(g_q.cancelled[g_q.ncancelled], 40, "%.36s", path + pl + 1);
            g_q.ncancelled++;
        }
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"success\":true}");
    } else if (post && strcmp(path, "/auth/refresh") == 0) {
        g_q.refreshes++;
        snprintf(g_q.refresh_body, sizeof g_q.refresh_body, "%s", body ? body : "");
        out->delay_ms = g_q.refresh_delay_ms;
        if (g_q.refresh_status) {
            out->status = g_q.refresh_status;
            snprintf(out->body, sizeof out->body, "{\"code\":40002,\"message\":\"refresh token invalid\"}");
        } else {
            user_reply(out, "u9", "qruser", 9);
        }
    } else if (!post && strcmp(path, "/users/me/entitlements") == 0) {
        g_q.ent_gets++;
        out->status = 404; /* 旧服务端：按未开通 */
    } else if (post && strcmp(path, "/auth/login") == 0) {
        g_q.logins++;
        out->delay_ms = g_q.login_delay_ms;
        user_reply(out, "u1", "alice", 1);
    } else if (!post && strcmp(path, "/auth/devices") == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[]");
    } else if (!post && strncmp(path, "/users/", 7) == 0 && strstr(path, "/avatar/url?")) { /* T092 头像签名 */
        g_q.avatar_signs++;
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"success\":true,\"message\":\"ok\",\"download_url\":\"http://127.0.0.1:%d/obj/avatar?sig=1\"}", g_q.http_port);
    } else if (!post && strncmp(path, "/obj/", 5) == 0) {
        g_q.obj_gets++;
        out->status = 200;
        snprintf(out->body, sizeof out->body, "PIXELS");
    } else {
        out->status = 404;
    }
    cc_mutex_unlock(&g_q.mu);
}

/* 匿名 WS：记下 qrsubscribe，把排队的推送发出去，直到断开 */
static void qr_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)idx;
    (void)head;
    if (wsc_accept(c) != 0) return;
    char buf[1024];
    for (;;) {
        int r = wsc_recv(c, buf, sizeof buf, 20);
        if (r < 0) return;
        if (r == 1) {
            const char *p = strstr(buf, "\"qr_id\":\"");
            if (strstr(buf, "qrsubscribe") && p) {
                const char *ps = strstr(buf, "\"subscribe_secret\":\"");
                cc_mutex_lock(&g_q.mu);
                if (g_q.nsubs < 32) {
                    if (ps) {
                        ps += strlen("\"subscribe_secret\":\"");
                        size_t k = strcspn(ps, "\"");
                        if (k >= sizeof g_q.sub_sec[0]) k = sizeof g_q.sub_sec[0] - 1;
                        memcpy(g_q.sub_sec[g_q.nsubs], ps, k);
                    }
                    g_q.sub_has_key[g_q.nsubs] = ps != NULL;
                    snprintf(g_q.subs[g_q.nsubs++], 40, "%.36s", p + 9);
                }
                cc_mutex_unlock(&g_q.mu);
            }
        }
        char out[16][256];
        int n = 0;
        cc_mutex_lock(&g_q.mu);
        for (; n < g_q.npush; n++) memcpy(out[n], g_q.pushq[n], sizeof out[n]);
        g_q.npush = 0;
        cc_mutex_unlock(&g_q.mu);
        for (int i = 0; i < n; i++)
            if (wsc_send_text(c, out[i]) != 0) return;
    }
}

/* ---------------------------------------------------------------- 状态机级：记录器与“后台线程” */

typedef struct {
    uint64_t gen;
    int phase;
    char reason[32];
    char qr_id[40];
    bool retryable;
    int fail;
    long status;
    int renewal;
    bool has_extra;
} upd;

static struct {
    cc_mutex mu;
    upd u[256];
    int n;
    uint64_t redeem_gen[32];
    int nredeem;
    bool fail_redeem_hook;
} g_r;

static void r_reset(void) {
    static bool inited;
    if (!inited) cc_mutex_init(&g_r.mu);
    inited = true;
    cc_mutex_lock(&g_r.mu);
    g_r.n = 0;
    g_r.nredeem = 0;
    g_r.fail_redeem_hook = false;
    cc_mutex_unlock(&g_r.mu);
}

static void r_update(void *ctx, const cc_qrl_update *u) {
    (void)ctx;
    cc_mutex_lock(&g_r.mu);
    if (g_r.n < 256) {
        upd *d = &g_r.u[g_r.n++];
        d->gen = u->gen;
        d->phase = u->phase;
        snprintf(d->reason, sizeof d->reason, "%s", u->reason);
        snprintf(d->qr_id, sizeof d->qr_id, "%s", u->qr_id);
        d->retryable = u->retryable;
        d->fail = u->fail;
        d->status = u->status;
        d->renewal = u->renewal;
        d->has_extra = u->extra_json != NULL;
    }
    cc_mutex_unlock(&g_r.mu);
}

static bool r_redeem(void *ctx, uint64_t gen) {
    (void)ctx;
    cc_mutex_lock(&g_r.mu);
    bool ok = !g_r.fail_redeem_hook;
    if (ok && g_r.nredeem < 32) g_r.redeem_gen[g_r.nredeem++] = gen;
    cc_mutex_unlock(&g_r.mu);
    return ok;
}

static int r_n(void) {
    cc_mutex_lock(&g_r.mu);
    int n = g_r.n;
    cc_mutex_unlock(&g_r.mu);
    return n;
}

static upd r_at(int i) {
    upd d;
    cc_mutex_lock(&g_r.mu);
    d = g_r.u[i];
    cc_mutex_unlock(&g_r.mu);
    return d;
}

/* 从 from 起第一条 phase（reason 非 NULL 时也要相符）的更新序号，没有返回 -1 */
static int r_find(int from, int phase, const char *reason) {
    int n = r_n();
    for (int i = from; i < n; i++) {
        upd d = r_at(i);
        if (d.phase == phase && (!reason || strcmp(d.reason, reason) == 0)) return i;
    }
    return -1;
}

static int r_nredeem(void) {
    cc_mutex_lock(&g_r.mu);
    int n = g_r.nredeem;
    cc_mutex_unlock(&g_r.mu);
    return n;
}

static uint64_t r_redeem_gen(int i) {
    cc_mutex_lock(&g_r.mu);
    uint64_t g = g_r.redeem_gen[i];
    cc_mutex_unlock(&g_r.mu);
    return g;
}

#define WAIT_FOR(expr, ms)                                    \
    do {                                                      \
        uint64_t _end = cc_now_ms() + (uint64_t)(ms);         \
        while (!(expr) && cc_now_ms() < _end) cc_sleep_ms(5); \
    } while (0)

typedef struct {
    testsrv *http;
    wssrv *ws;
    cc_net *net;
    cc_api *api;
    cc_qrl *q;
} qenv;

static void fast_timing(cc_qrl_timing *t) {
    cc_qrl_timing_default(t);
    t->poll_ms = 100;
    t->expiry_grace_ms = 200;
    t->max_poll_failures = 3;
    t->max_renewals = 2;
    t->http_timeout_ms = 3000;
    t->min_ttl_ms = 300;
}

static bool qenv_open(qenv *e, const cc_qrl_timing *t, bool with_ws) {
    memset(e, 0, sizeof *e);
    testsrv_handler = qr_http;
    int hp = 0, wp = 0;
    e->http = testsrv_start(SRV_HTTP_FN, &hp);
    if (with_ws) e->ws = wssrv_start(qr_ws, NULL, &wp);
    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "chatly-qr-tests" };
    char err[256], base[64], url[64];
    e->net = cc_net_create(&nc, err, sizeof err);
    snprintf(base, sizeof base, "http://127.0.0.1:%d", hp);
    snprintf(url, sizeof url, "ws://127.0.0.1:%d/ws", wp);
    cc_api_config acfg = { base, "es", "macos", "4.2.0", "131" };
    e->api = e->net ? cc_api_create(e->net, &acfg) : NULL;
    cc_qrl_config qc;
    memset(&qc, 0, sizeof qc);
    qc.api = e->api;
    qc.net = e->net;
    qc.ws_url = with_ws ? url : NULL;
    qc.platform = "macos";
    qc.version = "4.2.0";
    qc.build = "131";
    qc.hooks.on_update = r_update;
    qc.hooks.on_redeem = r_redeem;
    qc.timing = t;
    e->q = e->api ? cc_qrl_create(&qc) : NULL;
    return e->http && (!with_ws || e->ws) && e->q;
}

static void qenv_close(qenv *e) {
    cc_qrl_destroy(e->q);
    cc_api_destroy(e->api);
    cc_net_destroy(e->net);
    if (e->ws) wssrv_stop(e->ws);
    testsrv_stop(e->http, NULL);
}

/* 等第 n 张二维码进入 WAITING，返回该更新的序号 */
static int wait_waiting(int from) {
    WAIT_FOR(r_find(from, CC_QRL_WAITING, NULL) >= 0, 5000);
    return r_find(from, CC_QRL_WAITING, NULL);
}

/* ---------------------------------------------------------------- 状态机用例 */

/* 创建失败（5xx、2xx 但 qrId 不合法）→ FAILED 不可重试；再次开始可以成功 */
void test_qrl_create_failures(void) {
    q_reset();
    r_reset();
    cc_qrl_timing t;
    fast_timing(&t);
    qenv e;
    bool ok = qenv_open(&e, &t, false);
    CHECK(ok);
    if (!ok) goto out;
    q_set(&g_q.create_status, 503);
    uint64_t g1 = cc_qrl_start(e.q);
    CHECK(g1 > 0);
    WAIT_FOR(r_find(0, CC_QRL_FAILED, NULL) >= 0, 5000);
    int i = r_find(0, CC_QRL_FAILED, "create_failed");
    CHECK(i >= 0);
    if (i >= 0) {
        upd d = r_at(i);
        CHECK_INT(d.fail, CC_FAIL_SERVER);
        CHECK_INT(d.status, 503);
        CHECK(!d.retryable);
    }
    CHECK_INT(r_find(0, CC_QRL_CREATING, "start"), 0);
    CHECK_INT(cc_qrl_retry(e.q), CC_ERR_INVALID); /* 没有登录码可重试 */
    /* 2xx 但 qrId 不是 UUID（不能拼进路径） */
    q_set(&g_q.create_status, 0);
    q_set(&g_q.create_bad, 1);
    int at = r_n();
    cc_qrl_start(e.q);
    WAIT_FOR(r_find(at, CC_QRL_FAILED, NULL) >= 0, 5000);
    i = r_find(at, CC_QRL_FAILED, "create_failed");
    CHECK(i >= 0);
    if (i >= 0) CHECK_INT(r_at(i).fail, CC_FAIL_DECODING);
    /* 恢复后再开始 */
    q_set(&g_q.create_bad, 0);
    at = r_n();
    cc_qrl_start(e.q);
    i = wait_waiting(at);
    CHECK(i >= 0);
    upd dw = i >= 0 ? r_at(i) : (upd){ 0 };
    CHECK_STR(dw.qr_id, "00000000-0000-4000-8000-000000000001");
    cc_qr_login_status st;
    cc_qrl_status(e.q, &st);
    CHECK_INT(st.phase, CC_QRL_WAITING);
    CHECK_STR(st.qr_id, "00000000-0000-4000-8000-000000000001");
    CHECK(st.expires_in_ms > 9 * 60 * 1000 && st.expires_in_ms <= 10 * 60 * 1000); /* 远期过期时刻夹到 10 分钟 */
    CHECK_INT(q_get(&g_q.creates), 3);
out:
    qenv_close(&e);
}

/* 轮询：pending 期间按间隔轮询；confirmed 带码 → SIGNING_IN 并请求兑换；兑换成功 → DONE。
 * 连续轮询失败未到上限会恢复，到上限 → FAILED */
void test_qrl_poll_and_redeem(void) {
    q_reset();
    r_reset();
    cc_qrl_timing t;
    fast_timing(&t);
    qenv e;
    bool ok = qenv_open(&e, &t, false);
    CHECK(ok);
    if (!ok) goto out;
    cc_qrl_start(e.q);
    int iw = wait_waiting(0);
    CHECK(iw >= 0);
    char id[40];
    qr_id_of(1, id);
    uint64_t t0 = cc_now_ms();
    WAIT_FOR(q_get(&g_q.polls) >= 3, 3000);
    uint64_t el = cc_now_ms() - t0;
    CHECK(q_get(&g_q.polls) >= 3);
    CHECK(el >= 200); /* 间隔 100 ms：3 次至少 ~300 ms（首轮在创建后 100 ms） */
    /* 两次 500 后恢复（上限 3） */
    q_state(id, SS_ERROR, NULL);
    int p0 = q_get(&g_q.polls);
    WAIT_FOR(q_get(&g_q.polls) >= p0 + 2, 3000);
    q_state(id, SS_PENDING, NULL);
    WAIT_FOR(q_get(&g_q.polls) >= p0 + 4, 3000);
    CHECK_INT(r_find(0, CC_QRL_FAILED, NULL), -1);
    /* 确认 */
    q_state(id, SS_CONFIRMED, "LC-1");
    WAIT_FOR(r_nredeem() >= 1, 3000);
    CHECK_INT(r_nredeem(), 1);
    int is = r_find(0, CC_QRL_SIGNING_IN, "redeem");
    CHECK(is >= 0);
    cc_qr_login_status st;
    cc_qrl_status(e.q, &st);
    CHECK_INT(st.phase, CC_QRL_SIGNING_IN);
    uint64_t g = r_redeem_gen(0);
    CHECK_INT(g, st.gen);
    char code[64];
    cc_net_cancel *tok = NULL;
    CHECK(cc_qrl_redeem_begin(e.q, g, code, sizeof code, &tok));
    CHECK_STR(code, "LC-1");
    CHECK(tok != NULL);
    CHECK(!cc_qrl_redeem_begin(e.q, g, code, sizeof code, &tok)); /* 已在兑换：不重复领取 */
    CHECK(tok == NULL);
    cc_qrl_redeem_end(e.q, g, CC_QRL_REDEEM_OK, NULL, "{\"user\":{\"id\":\"u9\"}}");
    int id_done = r_find(0, CC_QRL_DONE, "signed_in");
    CHECK(id_done >= 0);
    if (id_done >= 0) CHECK(r_at(id_done).has_extra);
    /* 终态后不再轮询；码来自轮询（已被取走），不再额外查询 */
    int p1 = q_get(&g_q.polls);
    cc_sleep_ms(350);
    CHECK_INT(q_get(&g_q.polls), p1);
    cc_qrl_stats sp;
    cc_qrl_get_stats(e.q, &sp);
    CHECK_INT(sp.burns_sent, 0);
    /* 连续失败到上限 → FAILED（poll_failed） */
    int at = r_n();
    cc_qrl_start(e.q);
    CHECK(wait_waiting(at) >= 0);
    qr_id_of(2, id);
    int pe = q_get(&g_q.polls);
    q_state(id, SS_ERROR, NULL);
    WAIT_FOR(r_find(at, CC_QRL_FAILED, NULL) >= 0, 3000);
    int ifl = r_find(at, CC_QRL_FAILED, "poll_failed");
    CHECK(ifl >= 0);
    cc_sleep_ms(250);
    CHECK_INT(q_get(&g_q.polls) - pe, 3); /* 正好第 3 次失败时停下（上限 3） */
    if (ifl >= 0) {
        CHECK_INT(r_at(ifl).fail, CC_FAIL_SERVER);
        CHECK(!r_at(ifl).retryable);
    }
out:
    qenv_close(&e);
}

/* WS 加速：轮询间隔很长时，推送的确认立即生效；订阅的是当前二维码；别的二维码的推送丢弃 */
void test_qrl_ws_accelerates(void) {
    q_reset();
    r_reset();
    cc_qrl_timing t;
    fast_timing(&t);
    t.poll_ms = 20000;
    qenv e;
    bool ok = qenv_open(&e, &t, true);
    CHECK(ok);
    if (!ok) goto out;
    cc_qrl_start(e.q);
    CHECK(wait_waiting(0) >= 0);
    char id[40], other[40];
    qr_id_of(1, id);
    qr_id_of(77, other);
    WAIT_FOR(q_subscribed(id), 5000);
    CHECK(q_subscribed(id));
    q_push(other, "confirmed", "LC-OTHER"); /* 别的二维码：丢弃 */
    q_push(id, "pending", NULL);
    cc_sleep_ms(150);
    cc_qrl_stats sx;
    cc_qrl_get_stats(e.q, &sx);
    CHECK(sx.pushes_dropped >= 1);
    CHECK_INT(r_find(0, CC_QRL_SIGNING_IN, NULL), -1);
    uint64_t t0 = cc_now_ms();
    q_push(id, "confirmed", "LC-WS");
    WAIT_FOR(r_nredeem() >= 1, 3000);
    CHECK_INT(r_nredeem(), 1);
    CHECK(cc_now_ms() - t0 < 2000);
    CHECK_INT(q_get(&g_q.polls), 0); /* 一次都没轮询 */
    cc_qrl_get_stats(e.q, &sx);
    CHECK(sx.pushes_taken >= 1);
    char code[64];
    cc_net_cancel *tok;
    CHECK(cc_qrl_redeem_begin(e.q, r_redeem_gen(0), code, sizeof code, &tok));
    CHECK_STR(code, "LC-WS");
    int pb = q_get(&g_q.polls);
    cc_qrl_redeem_end(e.q, r_redeem_gen(0), CC_QRL_REDEEM_OK, NULL, NULL);
    CHECK(r_find(0, CC_QRL_DONE, NULL) >= 0);
    /* 码来自推送：服务端库里还留着同一个码，兑换后自己匿名查询一次把它取走 */
    WAIT_FOR(q_get(&g_q.polls) > pb, 3000);
    CHECK_INT(q_get(&g_q.polls), pb + 1);
    cc_qrl_get_stats(e.q, &sx);
    CHECK_INT(sx.burns_sent, 1);
    CHECK_INT(sx.cancels_sent, 0);
    /* 推送说 cancelled → CANCELLED（server_cancelled） */
    int at = r_n();
    cc_qrl_start(e.q);
    CHECK(wait_waiting(at) >= 0);
    qr_id_of(2, id);
    WAIT_FOR(q_subscribed(id), 5000);
    q_push(id, "cancelled", NULL);
    WAIT_FOR(r_find(at, CC_QRL_CANCELLED, NULL) >= 0, 3000);
    CHECK(r_find(at, CC_QRL_CANCELLED, "server_cancelled") >= 0);
out:
    qenv_close(&e);
}

/* ---------------------------------------------------------------- 订阅凭据 subscribeSecret */

/* 某二维码的订阅帧：返回是否订阅过；sec 写带的 secret，*has 写帧里有没有 subscribe_secret 键 */
static bool q_sub_of(const char *id, char sec[48], bool *has) {
    bool hit = false;
    sec[0] = 0;
    cc_mutex_lock(&g_q.mu);
    for (int i = 0; i < g_q.nsubs; i++)
        if (strcmp(g_q.subs[i], id) == 0) {
            hit = true;
            snprintf(sec, 48, "%s", g_q.sub_sec[i]);
            *has = g_q.sub_has_key[i];
        }
    cc_mutex_unlock(&g_q.mu);
    return hit;
}

/* 对某二维码的 GET：次数、其中带头的次数、带的头不等于 want 的次数（want 为 NULL 表示要求都不带头） */
static void q_gets_of(const char *id, const char *want, int *n, int *with_hdr, int *wrong) {
    *n = *with_hdr = *wrong = 0;
    cc_mutex_lock(&g_q.mu);
    for (int i = 0; i < g_q.ngets; i++) {
        if (strcmp(g_q.gets[i].id, id) != 0) continue;
        (*n)++;
        if (g_q.gets[i].has) (*with_hdr)++;
        if (want ? (!g_q.gets[i].has || strcmp(g_q.gets[i].sec, want) != 0) : g_q.gets[i].has) (*wrong)++;
    }
    cc_mutex_unlock(&g_q.mu);
}

typedef struct {
    const char *dir, *needle;
    int hits;
} dsc;

static int dsc_fn(void *user, const char *name, uint64_t size, bool is_dir) {
    dsc *d = (dsc *)user;
    (void)size;
    if (is_dir || strncmp(name, "chatly-", 7) != 0) return 0;
    char p[1200];
    snprintf(p, sizeof p, "%s/%s", d->dir, name);
    char *data = NULL;
    size_t n = 0;
    if (cc_file_read_all(p, 0, &data, &n) == 0 && data) {
        char *z = realloc(data, n + 1);
        if (z) {
            z[n] = 0;
            for (const char *q = z; (q = strstr(q, d->needle)) != NULL; q++) d->hits++;
            data = z;
        }
        free(data);
    }
    return 0;
}

/* 日志目录里 needle 出现的总次数 */
static int dir_count(const char *dir, const char *needle) {
    dsc d = { dir, needle, 0 };
    cc_dir_list(dir, dsc_fn, &d);
    return d.hits;
}

/* 服务端返回 subscribeSecret：WS 订阅帧与 GET 头都带它；刷新二维码换用新会话的 secret，旧 secret 不带到新会话；
 * 带 secret 的轮询才能取到登录码；日志里不出现 secret。 */
void test_qrl_subscribe_secret(void) {
    q_reset();
    r_reset();
    q_set(&g_q.secret_mode, 1);
    char logdir[1024];
    snprintf(logdir, sizeof logdir, "%s/../log-test-qrsecret", t_fixtures_dir);
    cc_log_close();
    cc_path_remove_tree(logdir);
    CHECK_INT(cc_path_mkdirs(logdir), 0);
    CHECK_INT(cc_log_open(logdir), 0);
    cc_qrl_timing t;
    fast_timing(&t);
    t.poll_ms = 60;
    qenv e;
    bool ok = qenv_open(&e, &t, true);
    CHECK(ok);
    if (!ok) goto out;
    char id1[40], id2[40], id3[40], sec[48];
    qr_id_of(1, id1);
    qr_id_of(2, id2);
    qr_id_of(3, id3);
    bool has = false;
    cc_qrl_start(e.q);
    CHECK(wait_waiting(0) >= 0);
    WAIT_FOR(q_subscribed(id1), 5000);
    CHECK(q_sub_of(id1, sec, &has));
    CHECK(has);
    CHECK_STR(sec, "SEC-1");
    int n, wh, bad;
    WAIT_FOR((q_gets_of(id1, "SEC-1", &n, &wh, &bad), n >= 2), 5000);
    CHECK(n >= 2);
    CHECK_INT(wh, n);
    CHECK_INT(bad, 0);
    /* 手机确认：只有带正确 secret 的轮询取得到码（假服务端对未授权 GET 不给码） */
    q_state(id1, SS_CONFIRMED, "LC-SEC");
    WAIT_FOR(r_nredeem() >= 1, 5000);
    CHECK_INT(r_nredeem(), 1);
    char code[64];
    cc_net_cancel *tok;
    CHECK(cc_qrl_redeem_begin(e.q, r_redeem_gen(0), code, sizeof code, &tok));
    CHECK_STR(code, "LC-SEC");
    cc_qrl_redeem_end(e.q, r_redeem_gen(0), CC_QRL_REDEEM_OK, NULL, NULL);
    CHECK(r_find(0, CC_QRL_DONE, NULL) >= 0);
    /* 刷新二维码：第 2 张用 SEC-2；再刷新一次，被弃用的第 2 张的取消/取走 GET 仍带 SEC-2，第 3 张只带 SEC-3 */
    int at = r_n();
    cc_qrl_start(e.q);
    CHECK(wait_waiting(at) >= 0);
    WAIT_FOR(q_subscribed(id2), 5000);
    CHECK(q_sub_of(id2, sec, &has) && has);
    CHECK_STR(sec, "SEC-2");
    WAIT_FOR((q_gets_of(id2, "SEC-2", &n, &wh, &bad), n >= 1), 5000);
    at = r_n();
    cc_qrl_start(e.q);
    CHECK(wait_waiting(at) >= 0);
    WAIT_FOR(q_subscribed(id3), 5000);
    CHECK(q_sub_of(id3, sec, &has) && has);
    CHECK_STR(sec, "SEC-3");
    WAIT_FOR(q_cancelled(id2), 5000);
    cc_sleep_ms(300);
    q_gets_of(id2, "SEC-2", &n, &wh, &bad);
    CHECK_INT(bad, 0); /* 对第 2 张的所有 GET（含取走）都只带 SEC-2 */
    q_gets_of(id3, "SEC-3", &n, &wh, &bad);
    CHECK(n >= 1);
    CHECK_INT(bad, 0); /* 第 3 张没有带过旧 secret */
    cc_qrl_cancel(e.q);
    cc_sleep_ms(200);
out:
    qenv_close(&e);
    cc_log_close();
    CHECK_INT(dir_count(logdir, "SEC-"), 0);
    CHECK(dir_count(logdir, "phase waiting") > 0); /* 日志确实写了（上面的 0 不是因为没捕获到） */
}

/* 旧服务端不返回 subscribeSecret：WS 订阅帧没有 subscribe_secret 键，GET 没有 X-Qr-Subscribe-Secret 头，其余行为不变 */
void test_qrl_no_secret_legacy(void) {
    q_reset();
    r_reset();
    cc_qrl_timing t;
    fast_timing(&t);
    t.poll_ms = 60;
    qenv e;
    bool ok = qenv_open(&e, &t, true);
    CHECK(ok);
    if (!ok) goto out;
    char id1[40], id2[40], sec[48];
    qr_id_of(1, id1);
    qr_id_of(2, id2);
    bool has = true;
    cc_qrl_start(e.q);
    CHECK(wait_waiting(0) >= 0);
    WAIT_FOR(q_subscribed(id1), 5000);
    CHECK(q_sub_of(id1, sec, &has));
    CHECK(!has);
    CHECK_STR(sec, "");
    int n, wh, bad;
    WAIT_FOR((q_gets_of(id1, NULL, &n, &wh, &bad), n >= 2), 5000);
    CHECK(n >= 2);
    CHECK_INT(wh, 0);
    CHECK_INT(bad, 0);
    q_state(id1, SS_CONFIRMED, "LC-OLD");
    WAIT_FOR(r_nredeem() >= 1, 5000);
    CHECK_INT(r_nredeem(), 1);
    char code[64];
    cc_net_cancel *tok;
    CHECK(cc_qrl_redeem_begin(e.q, r_redeem_gen(0), code, sizeof code, &tok));
    CHECK_STR(code, "LC-OLD");
    cc_qrl_redeem_end(e.q, r_redeem_gen(0), CC_QRL_REDEEM_OK, NULL, NULL);
    int at = r_n();
    cc_qrl_start(e.q);
    CHECK(wait_waiting(at) >= 0);
    WAIT_FOR(q_subscribed(id2), 5000);
    CHECK(q_sub_of(id2, sec, &has));
    CHECK(!has);
    q_gets_of(id2, NULL, &n, &wh, &bad);
    CHECK_INT(wh, 0);
out:
    qenv_close(&e);
}

/* 过期重取：服务端 expired、404、confirmed 但码已被取走、本地估算超时 → 自动换码（最多 max_renewals 次）→ EXPIRED */
void test_qrl_expiry_renewal(void) {
    q_reset();
    r_reset();
    cc_qrl_timing t;
    fast_timing(&t);
    qenv e;
    bool ok = qenv_open(&e, &t, false);
    CHECK(ok);
    if (!ok) goto out;
    char id[40];
    cc_qrl_start(e.q);
    CHECK(wait_waiting(0) >= 0);
    qr_id_of(1, id);
    q_state(id, SS_EXPIRED, NULL);
    WAIT_FOR(r_find(0, CC_QRL_CREATING, "expired") >= 0, 3000);
    int i1 = r_find(0, CC_QRL_CREATING, "expired");
    CHECK(i1 >= 0);
    if (i1 >= 0) CHECK_INT(r_at(i1).renewal, 1);
    int w2 = wait_waiting(i1 < 0 ? 0 : i1);
    CHECK(w2 >= 0);
    upd d2 = w2 >= 0 ? r_at(w2) : (upd){ 0 };
    CHECK_STR(d2.qr_id, "00000000-0000-4000-8000-000000000002");
    qr_id_of(2, id);
    q_state(id, SS_GONE, NULL); /* 404 */
    WAIT_FOR(r_find(0, CC_QRL_CREATING, "not_found") >= 0, 3000);
    CHECK(r_find(0, CC_QRL_CREATING, "not_found") >= 0);
    int w3 = wait_waiting(w2 + 1);
    CHECK(w3 >= 0);
    qr_id_of(3, id);
    q_set(&g_q.empty_code, 1);
    q_state(id, SS_CONFIRMED, NULL); /* confirmed 但登录码为空串（已被取走） */
    WAIT_FOR(r_find(0, CC_QRL_EXPIRED, NULL) >= 0, 3000);
    int ie = r_find(0, CC_QRL_EXPIRED, "consumed");
    CHECK(ie >= 0); /* 第三次过期：重取次数（2）用完 */
    CHECK_INT(q_get(&g_q.creates), 3);
    CHECK_INT(r_nredeem(), 0);
    /* 本地估算超时：服务端一直 pending，过期时刻在过去 → 有效期按下限 300 ms + 宽限 200 ms */
    snprintf(g_q.expires_at, sizeof g_q.expires_at, "2000-01-01T00:00:00Z");
    int at = r_n();
    uint64_t t0 = cc_now_ms();
    cc_qrl_start(e.q);
    WAIT_FOR(r_find(at, CC_QRL_CREATING, "local_expiry") >= 0, 3000);
    uint64_t el = cc_now_ms() - t0;
    CHECK(r_find(at, CC_QRL_CREATING, "local_expiry") >= 0);
    CHECK(el >= 450 && el < 2500);
    WAIT_FOR(r_find(at, CC_QRL_EXPIRED, "local_expiry") >= 0, 4000);
    CHECK(r_find(at, CC_QRL_EXPIRED, "local_expiry") >= 0);
out:
    qenv_close(&e);
}

static void q_gets_of(const char *id, const char *want, int *n, int *with_hdr, int *wrong);

/* 推送 confirmed 无码只可能是脱敏：不判 consumed，追加一次 GET 由其裁决；只有 GET 也无码才 consumed 换码 */
void test_qrl_consumed_push(void) {
    q_reset();
    r_reset();
    cc_qrl_timing t;
    fast_timing(&t);
    t.poll_ms = 20000;
    qenv e;
    bool ok = qenv_open(&e, &t, true);
    CHECK(ok);
    if (!ok) goto out;
    cc_qrl_start(e.q);
    CHECK(wait_waiting(0) >= 0);
    char id[40];
    qr_id_of(1, id);
    WAIT_FOR(q_subscribed(id), 5000);
    int n, wh, bad;
    q_gets_of(id, NULL, &n, &wh, &bad);
    CHECK_INT(n, 0); /* 轮询间隔 20 s：此刻还没有 GET */
    q_state(id, SS_CONFIRMED, NULL); /* 服务端：已确认，码已被取走（GET 也拿不到） */
    q_push(id, "confirmed", NULL);
    WAIT_FOR(r_find(0, CC_QRL_CREATING, "consumed") >= 0, 3000);
    CHECK(r_find(0, CC_QRL_CREATING, "consumed") >= 0); /* GET 无码 → consumed */
    q_gets_of(id, NULL, &n, &wh, &bad);
    CHECK_INT(n, 1); /* 是推送触发的一次 GET 裁决的，不是轮询 */
    CHECK_INT(r_nredeem(), 0);
    /* 换码后重新订阅新码 */
    qr_id_of(2, id);
    WAIT_FOR(q_subscribed(id), 5000);
    CHECK(q_subscribed(id));
    /* 推送里登录码是空串、GET 也是空串：同样 consumed */
    int at = r_n();
    q_set(&g_q.empty_code, 1);
    q_state(id, SS_CONFIRMED, NULL);
    q_push(id, "confirmed", "");
    WAIT_FOR(r_find(at, CC_QRL_CREATING, "consumed") >= 0, 3000);
    CHECK(r_find(at, CC_QRL_CREATING, "consumed") >= 0);
    CHECK_INT(r_nredeem(), 0);
out:
    qenv_close(&e);
}

/* 推送无码（脱敏）但码还在库里：带 secret 的 GET 取到码 → 进入兑换，不刷新二维码；
 * 连续多次无码推送只追加一次 GET（防风暴） */
void test_qrl_push_redacted_then_get(void) {
    q_reset();
    r_reset();
    q_set(&g_q.secret_mode, 1);
    cc_qrl_timing t;
    fast_timing(&t);
    t.poll_ms = 20000;
    qenv e;
    bool ok = qenv_open(&e, &t, true);
    CHECK(ok);
    if (!ok) goto out;
    cc_qrl_start(e.q);
    CHECK(wait_waiting(0) >= 0);
    char id[40];
    qr_id_of(1, id);
    WAIT_FOR(q_subscribed(id), 5000);
    q_state(id, SS_CONFIRMED, "LC-RED");
    q_push(id, "confirmed", NULL);
    q_push(id, "confirmed", NULL);
    q_push(id, "confirmed", NULL);
    WAIT_FOR(r_nredeem() >= 1, 5000);
    CHECK_INT(r_nredeem(), 1);
    CHECK(r_find(0, CC_QRL_CREATING, "consumed") < 0); /* 没有刷新二维码 */
    int n, wh, bad;
    q_gets_of(id, "SEC-1", &n, &wh, &bad);
    CHECK_INT(n, 1);
    CHECK_INT(bad, 0); /* GET 带的是本会话 secret */
    char code[64];
    cc_net_cancel *tok;
    CHECK(cc_qrl_redeem_begin(e.q, r_redeem_gen(0), code, sizeof code, &tok));
    CHECK_STR(code, "LC-RED");
    cc_qrl_redeem_end(e.q, r_redeem_gen(0), CC_QRL_REDEEM_OK, NULL, NULL);
out:
    qenv_close(&e);
}

/* 多次无码推送、GET 也无码：只有一次 GET，且判 consumed */
void test_qrl_push_no_code_single_get(void) {
    q_reset();
    r_reset();
    cc_qrl_timing t;
    fast_timing(&t);
    t.poll_ms = 20000;
    qenv e;
    bool ok = qenv_open(&e, &t, true);
    CHECK(ok);
    if (!ok) goto out;
    cc_qrl_start(e.q);
    CHECK(wait_waiting(0) >= 0);
    char id[40];
    qr_id_of(1, id);
    WAIT_FOR(q_subscribed(id), 5000);
    /* 服务端仍 pending（推送过早/脱敏），GET 返回 pending：不 consumed，且多次推送只多一次 GET */
    q_push(id, "confirmed", NULL);
    q_push(id, "confirmed", NULL);
    q_push(id, "confirmed", NULL);
    int n = 0, wh, bad;
    WAIT_FOR((q_gets_of(id, NULL, &n, &wh, &bad), n >= 1), 3000);
    cc_sleep_ms(400);
    q_gets_of(id, NULL, &n, &wh, &bad);
    CHECK_INT(n, 1);
    CHECK(r_find(0, CC_QRL_CREATING, "consumed") < 0);
out:
    qenv_close(&e);
}

/* 取消：等待中取消通知服务端；创建中取消，迟到的码也作废且不推 WAITING；重新开始时旧码作废；取消后不再轮询 */
void test_qrl_cancel(void) {
    q_reset();
    r_reset();
    cc_qrl_timing t;
    fast_timing(&t);
    qenv e;
    bool ok = qenv_open(&e, &t, false);
    CHECK(ok);
    if (!ok) goto out;
    char id[40];
    cc_qrl_start(e.q);
    CHECK(wait_waiting(0) >= 0);
    qr_id_of(1, id);
    cc_qrl_cancel(e.q);
    int ic = r_find(0, CC_QRL_CANCELLED, "user_cancelled");
    CHECK(ic >= 0); /* 同步推出 */
    WAIT_FOR(q_cancelled(id), 3000);
    CHECK(q_cancelled(id));
    cc_sleep_ms(150); /* 取消前已发出的那次轮询可能稍后才到服务端：先等它落地再计数（间隔 100 ms） */
    int p0 = q_get(&g_q.polls);
    cc_sleep_ms(300);
    CHECK_INT(q_get(&g_q.polls), p0);
    int n0 = r_n();
    cc_qrl_cancel(e.q); /* 已在终态：什么都不做 */
    CHECK_INT(r_n(), n0);
    /* 创建中取消 */
    q_set(&g_q.create_delay_ms, 300);
    int at = r_n();
    cc_qrl_start(e.q);
    WAIT_FOR(q_get(&g_q.creates) >= 2, 2000);
    uint64_t tc = cc_now_ms();
    cc_qrl_cancel(e.q); /* 在途的创建请求被打断：码没显示过（服务端那张 5 分钟后自然失效） */
    cc_sleep_ms(500);
    CHECK_INT(r_find(at, CC_QRL_WAITING, NULL), -1);
    cc_qr_login_status st0;
    cc_qrl_status(e.q, &st0);
    CHECK_INT(st0.phase, CC_QRL_CANCELLED);
    CHECK(cc_now_ms() - tc < 1000);
    CHECK(r_find(at, CC_QRL_CANCELLED, "user_cancelled") >= 0);
    /* 重新开始：等待中的旧码作废 */
    q_set(&g_q.create_delay_ms, 0);
    at = r_n();
    cc_qrl_start(e.q);
    CHECK(wait_waiting(at) >= 0);
    qr_id_of(3, id);
    at = r_n();
    cc_qrl_start(e.q);
    CHECK(wait_waiting(at) >= 0);
    WAIT_FOR(q_cancelled(id), 3000);
    CHECK(q_cancelled(id));
    cc_qr_login_status st;
    cc_qrl_status(e.q, &st);
    CHECK_STR(st.qr_id, "00000000-0000-4000-8000-000000000004");
    CHECK_INT(st.renewal, 0);
out:
    qenv_close(&e);
}

static bool q_taken(const char *id) {
    bool hit = false;
    cc_mutex_lock(&g_q.mu);
    for (int i = 0; i < g_q.ns; i++)
        if (strcmp(g_q.s[i].id, id) == 0) hit = g_q.s[i].taken;
    cc_mutex_unlock(&g_q.mu);
    return hit;
}

/* 复核 M1：手机刚确认、码还没被取走（轮询在途）时用户取消 → 除了 /cancel，还要匿名查询一次把服务端的码取走；
 * 重新开始同理 */
void test_qrl_cancel_confirmed_burns(void) {
    q_reset();
    r_reset();
    cc_qrl_timing t;
    fast_timing(&t);
    qenv e;
    bool ok = qenv_open(&e, &t, false);
    CHECK(ok);
    if (!ok) goto out;
    char id[40];
    for (int round = 0; round < 2; round++) {
        int at = r_n();
        cc_qrl_start(e.q);
        CHECK(wait_waiting(at) >= 0);
        cc_qr_login_status st;
        cc_qrl_status(e.q, &st);
        snprintf(id, sizeof id, "%s", st.qr_id);
        q_set(&g_q.poll_delay_ms, 1500); /* 之后的轮询都在途很久：确认不会被轮询先取走 */
        int p0 = q_get(&g_q.polls_started);
        WAIT_FOR(q_get(&g_q.polls_started) > p0, 3000);
        q_state(id, SS_CONFIRMED, "LC-ABANDONED");
        if (round == 0) cc_qrl_cancel(e.q); /* 用户取消 */
        else cc_qrl_start(e.q);           /* 重新开始 */
        WAIT_FOR(q_taken(id), 5000);
        CHECK(q_taken(id)); /* 服务端那个码被我们取走了，别人再查拿不到 */
        CHECK(q_cancelled(id));
        q_set(&g_q.poll_delay_ms, 0);
        cc_qrl_cancel(e.q);
        WAIT_FOR(r_find(at, CC_QRL_CANCELLED, NULL) >= 0, 3000);
    }
out:
    qenv_close(&e);
}

/* 兑换失败：可重试（5xx、超时、本地内存不足）保留登录码、cc_qrl_retry 用同一个码；不可重试（401）丢码；
 * 兑换请求排不进后台线程 → FAILED 可重试；取消打断兑换 */
void test_qrl_redeem_failures(void) {
    q_reset();
    r_reset();
    cc_qrl_timing t;
    fast_timing(&t);
    qenv e;
    bool ok = qenv_open(&e, &t, false);
    CHECK(ok);
    if (!ok) goto out;
    char id[40], code[64];
    cc_net_cancel *tok;
    cc_qrl_start(e.q);
    CHECK(wait_waiting(0) >= 0);
    qr_id_of(1, id);
    q_state(id, SS_CONFIRMED, "LC-R");
    WAIT_FOR(r_nredeem() >= 1, 3000);
    uint64_t g = r_redeem_gen(0);
    CHECK(cc_qrl_redeem_begin(e.q, g, code, sizeof code, &tok));
    cc_api_result r;
    memset(&r, 0, sizeof r);
    r.fail = CC_FAIL_SERVER;
    r.status = 503;
    snprintf(r.message, sizeof r.message, "busy");
    cc_qrl_redeem_end(e.q, g, CC_QRL_REDEEM_FAILED, &r, NULL);
    int f1 = r_find(0, CC_QRL_FAILED, "redeem_failed");
    CHECK(f1 >= 0);
    if (f1 >= 0) {
        CHECK(r_at(f1).retryable);
        CHECK_INT(r_at(f1).status, 503);
    }
    cc_qr_login_status st;
    cc_qrl_status(e.q, &st);
    CHECK(st.retryable);
    CHECK_INT(cc_qrl_retry(e.q), 0);
    CHECK_INT(r_nredeem(), 2);
    uint64_t g2 = r_redeem_gen(1);
    CHECK(g2 != g);
    CHECK(!cc_qrl_redeem_begin(e.q, g, code, sizeof code, &tok)); /* 旧代：领不到 */
    CHECK(cc_qrl_redeem_begin(e.q, g2, code, sizeof code, &tok));
    CHECK_STR(code, "LC-R"); /* 同一个码 */
    memset(&r, 0, sizeof r);
    r.fail = CC_FAIL_UNAUTHORIZED;
    r.status = 401;
    cc_qrl_redeem_end(e.q, g2, CC_QRL_REDEEM_FAILED, &r, NULL);
    int f2 = r_find(f1 + 1, CC_QRL_FAILED, "redeem_failed");
    CHECK(f2 >= 0);
    if (f2 >= 0) CHECK(!r_at(f2).retryable);
    CHECK_INT(cc_qrl_retry(e.q), CC_ERR_INVALID); /* 码已丢 */
    /* 429 可重试；本地失败（r 为 NULL）可重试 */
    int at = r_n();
    cc_qrl_start(e.q);
    CHECK(wait_waiting(at) >= 0);
    qr_id_of(2, id);
    q_state(id, SS_CONFIRMED, "LC-S");
    WAIT_FOR(r_nredeem() >= 3, 3000);
    g = r_redeem_gen(2);
    CHECK(cc_qrl_redeem_begin(e.q, g, code, sizeof code, &tok));
    memset(&r, 0, sizeof r);
    r.fail = CC_FAIL_UNKNOWN;
    r.status = 429;
    cc_qrl_redeem_end(e.q, g, CC_QRL_REDEEM_FAILED, &r, NULL);
    cc_qrl_status(e.q, &st);
    CHECK(st.retryable);
    CHECK_INT(cc_qrl_retry(e.q), 0);
    g = r_redeem_gen(3);
    CHECK(cc_qrl_redeem_begin(e.q, g, code, sizeof code, &tok));
    cc_qrl_redeem_end(e.q, g, CC_QRL_REDEEM_FAILED, NULL, NULL);
    cc_qrl_status(e.q, &st);
    CHECK(st.retryable);
    /* 取消打断进行中的兑换：令牌被触发；之后的失败结果属于旧代，被丢弃 */
    CHECK_INT(cc_qrl_retry(e.q), 0);
    g = r_redeem_gen(4);
    CHECK(cc_qrl_redeem_begin(e.q, g, code, sizeof code, &tok));
    cc_qrl_cancel(e.q);
    CHECK(cc_net_cancel_fired(tok));
    int n0 = r_n();
    memset(&r, 0, sizeof r);
    r.fail = CC_FAIL_CANCELLED;
    cc_qrl_redeem_end(e.q, g, CC_QRL_REDEEM_FAILED, &r, NULL);
    CHECK_INT(r_n(), n0);
    cc_qrl_status(e.q, &st);
    CHECK_INT(st.phase, CC_QRL_CANCELLED);
    CHECK_INT(cc_qrl_retry(e.q), CC_ERR_INVALID);
    /* 兑换请求排不进后台线程（内存不足）→ FAILED 可重试 */
    at = r_n();
    cc_qrl_start(e.q);
    CHECK(wait_waiting(at) >= 0);
    qr_id_of(3, id);
    cc_mutex_lock(&g_r.mu);
    g_r.fail_redeem_hook = true;
    cc_mutex_unlock(&g_r.mu);
    q_state(id, SS_CONFIRMED, "LC-T");
    WAIT_FOR(r_find(at, CC_QRL_FAILED, "nomem") >= 0, 3000);
    CHECK(r_find(at, CC_QRL_FAILED, "nomem") >= 0);
    cc_qrl_status(e.q, &st);
    CHECK(st.retryable);
out:
    qenv_close(&e);
}

/* 迟到事件丢弃：取消后才回来的轮询结果、换码后旧码的推送、旧代的兑换领取与失败结果 */
void test_qrl_late_events(void) {
    q_reset();
    r_reset();
    cc_qrl_timing t;
    fast_timing(&t);
    qenv e;
    bool ok = qenv_open(&e, &t, true);
    CHECK(ok);
    if (!ok) goto out;
    char id[40], code[64];
    cc_net_cancel *tok;
    /* 轮询在途时取消：回来的 confirmed（带码）不得触发兑换 */
    q_set(&g_q.poll_delay_ms, 400);
    cc_qrl_start(e.q);
    CHECK(wait_waiting(0) >= 0);
    qr_id_of(1, id);
    WAIT_FOR(q_get(&g_q.polls_started) >= 1, 3000);
    q_state(id, SS_CONFIRMED, "LC-LATE");
    cc_qrl_cancel(e.q);
    cc_sleep_ms(600);
    CHECK_INT(r_nredeem(), 0);
    CHECK_INT(r_find(0, CC_QRL_SIGNING_IN, NULL), -1);
    upd last = r_at(r_n() - 1);
    CHECK_INT(last.phase, CC_QRL_CANCELLED);
    /* 换码后旧码的推送：丢弃 */
    q_set(&g_q.poll_delay_ms, 0);
    int at = r_n();
    cc_qrl_start(e.q);
    CHECK(wait_waiting(at) >= 0);
    qr_id_of(2, id);
    WAIT_FOR(q_subscribed(id), 5000);
    q_state(id, SS_EXPIRED, NULL);
    WAIT_FOR(r_find(at, CC_QRL_CREATING, "expired") >= 0, 3000);
    int w = wait_waiting(r_find(at, CC_QRL_CREATING, "expired") + 1);
    CHECK(w >= 0);
    char id3[40];
    qr_id_of(3, id3);
    WAIT_FOR(q_subscribed(id3), 5000);
    cc_qrl_stats s0, s1;
    cc_qrl_get_stats(e.q, &s0);
    q_push(id, "confirmed", "LC-OLD"); /* 旧码 */
    WAIT_FOR((cc_qrl_get_stats(e.q, &s1), s1.pushes_dropped > s0.pushes_dropped), 3000);
    CHECK(s1.pushes_dropped > s0.pushes_dropped);
    CHECK_INT(r_nredeem(), 0);
    cc_qr_login_status st;
    cc_qrl_status(e.q, &st);
    CHECK_INT(st.phase, CC_QRL_WAITING);
    CHECK_STR(st.qr_id, id3);
    /* 推送与轮询都报 confirmed：只兑换一次 */
    q_state(id3, SS_CONFIRMED, "LC-3");
    q_push(id3, "confirmed", "LC-3");
    WAIT_FOR(r_nredeem() >= 1, 3000);
    cc_sleep_ms(300);
    CHECK_INT(r_nredeem(), 1);
    uint64_t g = r_redeem_gen(0);
    /* 兑换前用户重新开始：旧代领不到 */
    at = r_n();
    cc_qrl_start(e.q);
    CHECK(!cc_qrl_redeem_begin(e.q, g, code, sizeof code, &tok));
    CHECK(wait_waiting(at) >= 0);
    /* 旧代的失败结果：不影响当前 */
    cc_api_result r;
    memset(&r, 0, sizeof r);
    r.fail = CC_FAIL_SERVER;
    int n0 = r_n();
    cc_qrl_redeem_end(e.q, g, CC_QRL_REDEEM_FAILED, &r, NULL);
    CHECK_INT(r_n(), n0);
    cc_qrl_status(e.q, &st);
    CHECK_INT(st.phase, CC_QRL_WAITING);
    /* 但旧代兑换成功（会话已建立）仍如实报告 DONE，并作废等待中的新码 */
    char id4[40];
    qr_id_of(4, id4);
    cc_qrl_redeem_end(e.q, g, CC_QRL_REDEEM_OK, NULL, NULL);
    cc_qrl_status(e.q, &st);
    CHECK_INT(st.phase, CC_QRL_DONE);
    WAIT_FOR(q_cancelled(id4), 3000);
    CHECK(q_cancelled(id4));
out:
    qenv_close(&e);
}

/* ---------------------------------------------------------------- 核心级：兑换、交错、取消打断 */

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char msg[160];
    char payload[1024];
} qev;

typedef struct {
    qev ev[512];
    int n;
} qlog;

static void qpump(cc_core *c, qlog *L) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && L->n < 512; i++) {
        qev *r = &L->ev[L->n++];
        r->kind = e[i].kind;
        r->req = e[i].req;
        r->code = e[i].code;
        snprintf(r->msg, sizeof r->msg, "%s", e[i].message);
        snprintf(r->payload, sizeof r->payload, "%s", e[i].payload_json);
    }
}

static int qfind(const qlog *L, uint32_t kind, int32_t code, const char *needle, int from) {
    for (int i = from; i < L->n; i++)
        if (L->ev[i].kind == kind && (code < 0 || L->ev[i].code == code) && (!needle || strstr(L->ev[i].payload, needle)))
            return i;
    return -1;
}

#define QPUMP_UNTIL(core, L, expr, ms)                \
    do {                                              \
        uint64_t _end = cc_now_ms() + (uint64_t)(ms); \
        for (;;) {                                    \
            qpump(core, L);                           \
            if ((expr) || cc_now_ms() >= _end) break; \
            cc_sleep_ms(5);                           \
        }                                             \
    } while (0)

static cc_core *qcore_open(int hp, int wp) {
    char base[64], url[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", hp);
    snprintf(url, sizeof url, "ws://127.0.0.1:%d/ws", wp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = wp ? url : NULL;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.build_number = 131;
    cfg.ui_language = "es";
    return cc_core_create(&cfg);
}

/* 等 WAITING 事件并取它的二维码内容 */
static bool core_waiting(cc_core *c, qlog *L, int from, char id[40]) {
    QPUMP_UNTIL(c, L, qfind(L, CC_EV_QR_LOGIN, CC_QRL_WAITING, NULL, from) >= 0, 5000);
    int i = qfind(L, CC_EV_QR_LOGIN, CC_QRL_WAITING, NULL, from);
    if (i < 0) return false;
    const char *p = strstr(L->ev[i].payload, "\"qr_content\":\"");
    if (!p) return false;
    snprintf(id, 40, "%.36s", p + 14);
    return true;
}

/* 全流程：开始 → WAITING（带二维码内容）→ 推送确认 → 后台线程兑换（带设备名与平台）→ DONE、会话建立；
 * 已登录时不能再开始；兑换 401 → FAILED 不可重试；503 → 可重试，重试成功 */
void test_qr_login_core_flow(void) {
    static qlog L;
    memset(&L, 0, sizeof L);
    q_reset();
    testsrv_handler = qr_http;
    int hp = 0, wp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    wssrv *ws = wssrv_start(qr_ws, NULL, &wp);
    cc_core *c = qcore_open(hp, wp);
    CHECK(c != NULL);
    char id[40];
    if (!c || !http || !ws) goto out;
    cc_qr_login_status st;
    cc_qr_login_status_get(c, &st);
    CHECK_INT(st.phase, CC_QRL_IDLE);
    CHECK_INT(cc_qr_login_retry(c), CC_ERR_INVALID);
    CHECK_INT(cc_qr_login_start(c), 0);
    CHECK(core_waiting(c, &L, 0, id));
    CHECK_STR(id, "00000000-0000-4000-8000-000000000001");
    int iw = qfind(&L, CC_EV_QR_LOGIN, CC_QRL_WAITING, NULL, 0);
    CHECK(iw >= 0 && strstr(L.ev[iw].payload, "\"phase\":\"waiting\"") && strstr(L.ev[iw].payload, "\"reason\":\"created\""));
    CHECK(iw >= 0 && strstr(L.ev[iw].payload, "\"expires_at\":\"2099-01-01T00:00:00.123456789+00:00\""));
    int ic = qfind(&L, CC_EV_QR_LOGIN, CC_QRL_CREATING, NULL, 0);
    CHECK(ic >= 0 && ic < iw);
    CHECK(ic >= 0 && L.ev[ic].req < L.ev[iw].req + 1);
    WAIT_FOR(q_subscribed(id), 5000);
    /* 兑换 401 */
    q_set(&g_q.refresh_status, 401);
    q_push(id, "confirmed", "LC-CORE-1");
    QPUMP_UNTIL(c, &L, qfind(&L, CC_EV_QR_LOGIN, CC_QRL_FAILED, NULL, 0) >= 0, 5000);
    int f = qfind(&L, CC_EV_QR_LOGIN, CC_QRL_FAILED, "\"reason\":\"redeem_failed\"", 0);
    CHECK(f >= 0 && strstr(L.ev[f].payload, "\"retryable\":false") && strstr(L.ev[f].payload, "\"kind\":\"unauthorized\""));
    CHECK(f >= 0 && strstr(L.ev[f].payload, "\"code\":40002"));
    CHECK(qfind(&L, CC_EV_QR_LOGIN, CC_QRL_SIGNING_IN, NULL, 0) >= 0);
    cc_session_info si;
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    CHECK(strstr(g_q.refresh_body, "\"refresh_token\":\"LC-CORE-1\"") != NULL);
    CHECK(strstr(g_q.refresh_body, "\"device_name\":\"Mac\"") != NULL);
    CHECK(strstr(g_q.refresh_body, "\"platform\":\"macos\"") != NULL);
    CHECK_INT(cc_qr_login_retry(c), CC_ERR_INVALID);
    /* 503 → 可重试；重试成功 */
    q_set(&g_q.refresh_status, 503);
    int at = L.n;
    CHECK_INT(cc_qr_login_start(c), 0);
    CHECK(core_waiting(c, &L, at, id));
    WAIT_FOR(q_subscribed(id), 5000);
    q_push(id, "confirmed", "LC-CORE-2");
    QPUMP_UNTIL(c, &L, qfind(&L, CC_EV_QR_LOGIN, CC_QRL_FAILED, NULL, at) >= 0, 5000);
    f = qfind(&L, CC_EV_QR_LOGIN, CC_QRL_FAILED, NULL, at);
    CHECK(f >= 0 && strstr(L.ev[f].payload, "\"retryable\":true") && strstr(L.ev[f].payload, "\"kind\":\"server\""));
    cc_qr_login_status_get(c, &st);
    CHECK(st.retryable);
    q_set(&g_q.refresh_status, 0);
    int r0 = q_get(&g_q.refreshes);
    CHECK_INT(cc_qr_login_retry(c), 0);
    QPUMP_UNTIL(c, &L, qfind(&L, CC_EV_QR_LOGIN, CC_QRL_DONE, NULL, at) >= 0, 5000);
    int d = qfind(&L, CC_EV_QR_LOGIN, CC_QRL_DONE, NULL, at);
    CHECK(d >= 0 && strstr(L.ev[d].payload, "\"user\":{") && strstr(L.ev[d].payload, "\"id\":\"u9\"") &&
          strstr(L.ev[d].payload, "\"device_id\":\"dev-u9\""));
    CHECK(d >= 0 && !strstr(L.ev[d].payload, "LC-CORE") && !strstr(L.ev[d].payload, "\"token\"")); /* 不含登录码与令牌 */
    CHECK_INT(q_get(&g_q.refreshes), r0 + 1);
    CHECK(strstr(g_q.refresh_body, "\"refresh_token\":\"LC-CORE-2\"") != NULL);
    cc_session_get(c, &si);
    CHECK(si.logged_in);
    CHECK_STR(si.user_id, "u9");
    CHECK_STR(si.device_id, "dev-u9");
    CHECK_INT(cc_qr_login_start(c), CC_ERR_BUSY); /* 已登录 */
    /* 扫码登录与密码登录一样：权益归到新会话并立即拉取（T017 × T074 合并后补） */
    WAIT_FOR(q_get(&g_q.ent_gets) >= 1, 5000);
    CHECK(q_get(&g_q.ent_gets) >= 1);
out:
    cc_core_destroy(c);
    if (ws) wssrv_stop(ws);
    testsrv_stop(http, NULL);
}

/* T092 复核：扫码登录后挂上账号的图片缓存目录（此前只开了账号数据，图片请求全部以“没有缓存目录”失败）；
 * 扫码会话手动退出同样删掉图片缓存 */
static int qr_decode(void *user, const char *path, int max_px, cc_image_pixels *out) {
    (void)user;
    (void)max_px;
    char *data = NULL;
    size_t n = 0;
    memset(out, 0, sizeof *out);
    if (cc_file_read_all(path, 4096, &data, &n) != 0) return CC_IMAGE_FAILED;
    bool ok = n == 6 && memcmp(data, "PIXELS", 6) == 0;
    free(data);
    if (!ok) return CC_IMAGE_CORRUPT;
    out->rgba = calloc(1, 4);
    out->w = out->h = 1;
    return out->rgba ? CC_IMAGE_OK : CC_IMAGE_FAILED;
}

void test_qr_login_core_images(void) {
    static qlog L;
    memset(&L, 0, sizeof L);
    q_reset();
    testsrv_handler = qr_http;
    int hp = 0, wp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    wssrv *ws = wssrv_start(qr_ws, NULL, &wp);
    q_set(&g_q.http_port, hp);
    char dir[1024], media[1100];
    snprintf(dir, sizeof dir, "%s/../qr-img-test", t_fixtures_dir);
    cc_path_remove_tree(dir);
    cc_path_mkdirs(dir);
    char base[64], url[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", hp);
    snprintf(url, sizeof url, "ws://127.0.0.1:%d/ws", wp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = url;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.build_number = 131;
    cfg.ui_language = "es";
    cfg.data_dir = dir;
    cc_core *c = cc_core_create(&cfg);
    CHECK(c != NULL);
    char id[40];
    if (!c || !http || !ws) goto out;
    cc_image_set_decoder(c, qr_decode, NULL);
    CHECK_INT(cc_qr_login_start(c), 0);
    CHECK(core_waiting(c, &L, 0, id));
    WAIT_FOR(q_subscribed(id), 5000);
    q_push(id, "confirmed", "LC-IMG-1");
    QPUMP_UNTIL(c, &L, qfind(&L, CC_EV_QR_LOGIN, CC_QRL_DONE, NULL, 0) >= 0, 5000);
    CHECK(qfind(&L, CC_EV_QR_LOGIN, CC_QRL_DONE, NULL, 0) >= 0);
    cc_image_ref ref = { CC_IMAGE_USER_AVATAR, "u2", "avatars/u2.png", 64, 0 };
    cc_req rq = cc_image_request(c, &ref);
    CHECK(rq != 0);
    int status = -1;
    uint64_t end = cc_now_ms() + 5000;
    while (status < 0 && cc_now_ms() < end) {
        qpump(c, &L);
        const cc_image_result *res = NULL;
        size_t n = cc_image_poll(c, &res);
        for (size_t i = 0; i < n; i++)
            for (size_t k = 0; k < res[i].nreqs; k++)
                if (res[i].reqs[k] == rq) status = res[i].status;
        if (status < 0) cc_sleep_ms(5);
    }
    CHECK_INT(status, CC_IMAGE_OK); /* 修复前：CC_IMAGE_FAILED（code CC_ERR_INVALID），一次签名请求都不发 */
    CHECK_INT(q_get(&g_q.avatar_signs), 1);
    CHECK_INT(q_get(&g_q.obj_gets), 1);
    snprintf(media, sizeof media, "%s/accounts/u9/media", dir);
    CHECK(cc_path_exists(media));
    /* 扫码会话手动退出：图片缓存一起删 */
    cc_req lo = cc_auth_logout(c);
    QPUMP_UNTIL(c, &L, !cc_path_exists(media), 5000);
    CHECK(lo != 0 && !cc_path_exists(media));
out:
    cc_core_destroy(c);
    if (ws) wssrv_stop(ws);
    testsrv_stop(http, NULL);
    cc_path_remove_tree(dir);
}

/* 与密码登录交错：密码登录（慢）排在前面，期间手机确认 → 兑换轮到时已登录 → 不兑换，CANCELLED（superseded），
 * 会话仍是密码登录的；退出后再扫码可以登录；扫码登录后再密码登录 → 换成密码登录的会话 */
void test_qr_login_core_interleave(void) {
    static qlog L;
    memset(&L, 0, sizeof L);
    q_reset();
    testsrv_handler = qr_http;
    int hp = 0, wp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    wssrv *ws = wssrv_start(qr_ws, NULL, &wp);
    cc_core *c = qcore_open(hp, wp);
    CHECK(c != NULL);
    char id[40];
    if (!c || !http || !ws) goto out;
    CHECK_INT(cc_qr_login_start(c), 0);
    CHECK(core_waiting(c, &L, 0, id));
    WAIT_FOR(q_subscribed(id), 5000);
    q_set(&g_q.login_delay_ms, 600);
    cc_req lr = cc_auth_login(c, "alice", "pw");
    CHECK(lr != 0);
    WAIT_FOR(q_get(&g_q.logins) >= 1, 3000);
    q_push(id, "confirmed", "LC-X");
    QPUMP_UNTIL(c, &L, qfind(&L, CC_EV_QR_LOGIN, CC_QRL_CANCELLED, NULL, 0) >= 0, 5000);
    int ix = qfind(&L, CC_EV_QR_LOGIN, CC_QRL_CANCELLED, "\"reason\":\"superseded\"", 0);
    CHECK(ix >= 0);
    int il = -1;
    for (int i = 0; i < L.n; i++)
        if (L.ev[i].kind == CC_EV_DONE && L.ev[i].req == lr) il = i;
    CHECK(il >= 0 && il < ix); /* 先登录成功，后丢弃兑换 */
    CHECK_INT(q_get(&g_q.refreshes), 0);
    cc_session_info si;
    cc_session_get(c, &si);
    CHECK(si.logged_in);
    CHECK_STR(si.user_id, "u1");
    /* 退出后扫码登录 */
    q_set(&g_q.login_delay_ms, 0);
    cc_req lo = cc_auth_logout(c);
    QPUMP_UNTIL(c, &L, qfind(&L, CC_EV_DONE, -1, "revoked", 0) >= 0, 8000);
    CHECK(lo != 0);
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    int at = L.n;
    CHECK_INT(cc_qr_login_start(c), 0);
    CHECK(core_waiting(c, &L, at, id));
    WAIT_FOR(q_subscribed(id), 5000);
    q_push(id, "confirmed", "LC-Y");
    QPUMP_UNTIL(c, &L, qfind(&L, CC_EV_QR_LOGIN, CC_QRL_DONE, NULL, at) >= 0, 5000);
    CHECK(qfind(&L, CC_EV_QR_LOGIN, CC_QRL_DONE, NULL, at) >= 0);
    cc_session_get(c, &si);
    CHECK_STR(si.user_id, "u9");
    /* 扫码登录之后密码登录：换成密码登录的会话（同 A 未退出登录 B） */
    at = L.n;
    cc_req l2 = cc_auth_login(c, "alice", "pw");
    QPUMP_UNTIL(c, &L, qfind(&L, CC_EV_DONE, -1, NULL, at) >= 0, 5000);
    CHECK(l2 != 0);
    cc_session_get(c, &si);
    CHECK_STR(si.user_id, "u1");
out:
    cc_core_destroy(c);
    if (ws) wssrv_stop(ws);
    testsrv_stop(http, NULL);
}

/* 取消打断兑换：兑换请求在途（服务端慢）时取消 → CANCELLED，请求被放弃，没有登录；
 * 只有轮询没有推送（没配 ws_url）也能走通；核心退出时状态机在等待中 */
void test_qr_login_core_cancel_redeem(void) {
    static qlog L;
    memset(&L, 0, sizeof L);
    q_reset();
    testsrv_handler = qr_http;
    int hp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    cc_core *c = qcore_open(hp, 0); /* 没有 WS：只轮询（2 s） */
    CHECK(c != NULL);
    char id[40];
    if (!c || !http) goto out;
    CHECK_INT(cc_qr_login_start(c), 0);
    CHECK(core_waiting(c, &L, 0, id));
    q_set(&g_q.refresh_delay_ms, 1500);
    q_state(id, SS_CONFIRMED, "LC-Z");
    QPUMP_UNTIL(c, &L, q_get(&g_q.refreshes) >= 1, 6000); /* 等轮询拿到码、兑换请求发出 */
    CHECK_INT(q_get(&g_q.refreshes), 1);
    CHECK(qfind(&L, CC_EV_QR_LOGIN, CC_QRL_SIGNING_IN, NULL, 0) >= 0);
    uint64_t t0 = cc_now_ms();
    cc_qr_login_cancel(c);
    QPUMP_UNTIL(c, &L, qfind(&L, CC_EV_QR_LOGIN, CC_QRL_CANCELLED, NULL, 0) >= 0, 3000);
    CHECK(qfind(&L, CC_EV_QR_LOGIN, CC_QRL_CANCELLED, "\"reason\":\"user_cancelled\"", 0) >= 0);
    /* 后台线程很快空出来：后续命令不被卡住 */
    cc_req me = cc_auth_me(c);
    QPUMP_UNTIL(c, &L, qfind(&L, CC_EV_FAILED, -1, NULL, 0) >= 0, 3000);
    CHECK(me != 0);
    CHECK(cc_now_ms() - t0 < 1200);
    cc_sleep_ms(400);
    qpump(c, &L);
    cc_session_info si;
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    CHECK_INT(qfind(&L, CC_EV_QR_LOGIN, CC_QRL_DONE, NULL, 0), -1);
    /* 再开始一张，等待中直接退出核心（状态机线程与在途轮询被放弃） */
    q_set(&g_q.refresh_delay_ms, 0);
    q_set(&g_q.poll_delay_ms, 3000);
    int at = L.n;
    int ps = q_get(&g_q.polls_started);
    CHECK_INT(cc_qr_login_start(c), 0);
    CHECK(core_waiting(c, &L, at, id));
    WAIT_FOR(q_get(&g_q.polls_started) >= ps + 1, 4000);
    CHECK(q_get(&g_q.polls_started) >= ps + 1);
    t0 = cc_now_ms();
    cc_core_destroy(c);
    c = NULL;
    CHECK(cc_now_ms() - t0 < 2000);
out:
    cc_core_destroy(c);
    testsrv_stop(http, NULL);
}

/* 二维码矩阵：与内部编码器一致（纠错 M），放不下与参数无效 */
void test_qr_login_matrix(void) {
    static uint8_t m[CC_QR_MATRIX_MAX];
    int size = -1;
    const char *id = "00000000-0000-4000-8000-000000000001";
    CHECK_INT(cc_qr_matrix(id, m, sizeof m, &size), 0);
    CHECK_INT(size, 29); /* 36 字节、纠错 M → 版本 3 */
    cc_qr *q = malloc(sizeof *q);
    CHECK(q != NULL);
    if (q && cc_qr_encode((const uint8_t *)id, strlen(id), CC_QR_ECC_M, -1, q) == 0) {
        CHECK_INT(q->size, size);
        CHECK(memcmp(q->modules, m, (size_t)size * (size_t)size) == 0);
    }
    free(q);
    CHECK_INT(cc_qr_matrix(id, m, 100, &size), CC_ERR_TOO_BIG);
    CHECK_INT(size, 0);
    CHECK_INT(cc_qr_matrix(NULL, m, sizeof m, &size), CC_ERR_INVALID);
    CHECK_INT(cc_qr_matrix(id, NULL, sizeof m, &size), CC_ERR_INVALID);
}

/* 扫码链路收到 426（创建二维码时服务端要求升级）：FAILED 之外，核心还要标记强制更新并立即检查一次（窄复核 M2） */
void test_qr_login_core_upgrade(void) {
    static qlog L;
    memset(&L, 0, sizeof L);
    q_reset();
    q_set(&g_q.create_status, 426);
    testsrv_handler = qr_http;
    int hp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    cc_core *c = http ? qcore_open(hp, 0) : NULL;
    CHECK(c != NULL);
    if (!c) goto out;
    CHECK_INT(cc_qr_login_start(c), 0);
    QPUMP_UNTIL(c, &L, qfind(&L, CC_EV_QR_LOGIN, CC_QRL_FAILED, NULL, 0) >= 0, 5000);
    int f = qfind(&L, CC_EV_QR_LOGIN, CC_QRL_FAILED, NULL, 0);
    CHECK(f >= 0 && strstr(L.ev[f].payload, "\"kind\":\"upgrade_required\"") != NULL);
    bool checked = false;
    for (int i = 0; i < 100 && !checked; i++) {
        qpump(c, &L);
        for (int k = 0; k < L.n; k++) checked |= L.ev[k].kind == CC_EV_UPDATE_CHECKED;
        if (!checked) cc_sleep_ms(30);
    }
    CHECK(checked); /* 自动检查了一次（假服务端没有版本接口：结果失败也算） */
    cc_update_status st;
    cc_update_status_get(c, &st);
    CHECK(st.channel[0] != 0);
out:
    cc_core_destroy(c);
    testsrv_stop(http, NULL);
}
