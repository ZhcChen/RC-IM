/* WebSocket 会话（022 T076）：退避抖动范围、鉴权与 client_* 参数、事件解码与串行分发、未知事件与坏帧、
 * 关闭码与断线重连、心跳超时、401 刷新后重连、403/426/1008/用户不符停止、立即重连入口、匿名扫码订阅、
 * 退出与会话结束时停止、核心退出时握手中的连接。服务端用 wssrv（可编排的 WS 假服务端）与 testsrv 的 SRV_HTTP_FN。 */
#include <stdint.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../include/chatly_model.h"
#include "../src/api.h"
#include "../src/auth.h"
#include "../src/db.h"
#include "../src/fileio.h"
#include "../src/net.h"
#include "../src/thread.h"
#include "../src/ws_session.h"
#include "test.h"
#include "wsframe.h"
#include "wssrv.h"

/* ---------------------------------------------------------------- 假认证服务端（HTTP） */

static struct {
    cc_mutex mu;
    bool inited;
    int token_n;           /* 服务端认的访问令牌是 "A<token_n>" */
    int refresh_status;    /* 非 0：刷新一律回这个状态 */
    int refresh_fail_times; /* 前几次刷新回 503 */
    int refreshes, logins;
    int refresh_delay_ms; /* 刷新回应前停这么久（T076 复核：刷新进行中停止） */
    int slow_ms;          /* GET /slow 回应前停这么久（让核心后台线程忙着） */
} g_h;

static void h_reset(void) {
    if (!g_h.inited) cc_mutex_init(&g_h.mu);
    cc_mutex_lock(&g_h.mu);
    g_h.inited = true;
    g_h.token_n = 0;
    g_h.refresh_status = 0;
    g_h.refresh_fail_times = 0;
    g_h.refreshes = g_h.logins = 0;
    g_h.refresh_delay_ms = 0;
    g_h.slow_ms = 0;
    cc_mutex_unlock(&g_h.mu);
}

static int h_get(int *f) {
    cc_mutex_lock(&g_h.mu);
    int v = *f;
    cc_mutex_unlock(&g_h.mu);
    return v;
}

static void h_set(int *f, int v) {
    cc_mutex_lock(&g_h.mu);
    *f = v;
    cc_mutex_unlock(&g_h.mu);
}

static void token_reply(testsrv_reply *out) {
    out->status = 200;
    snprintf(out->body, sizeof out->body,
             "{\"token\":\"A%d\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\",\"user\":{\"id\":\"u1\",\"username\":\"alice\","
             "\"nickname\":\"Alice\",\"avatar_url\":null,\"status\":\"active\"}}",
             g_h.token_n);
}

static void http_fn(void *user, const char *method, const char *path, const char *head, const char *body,
                    testsrv_reply *out) {
    (void)user;
    (void)head;
    (void)body;
    cc_mutex_lock(&g_h.mu);
    if (strcmp(method, "POST") == 0 && strcmp(path, "/auth/login") == 0) {
        g_h.logins++;
        g_h.token_n++;
        token_reply(out);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/auth/refresh") == 0) {
        g_h.refreshes++;
        out->delay_ms = g_h.refresh_delay_ms;
        if (g_h.refresh_fail_times > 0) {
            g_h.refresh_fail_times--;
            out->status = 503;
        } else if (g_h.refresh_status) {
            out->status = g_h.refresh_status;
            snprintf(out->body, sizeof out->body, "{\"code\":40002,\"message\":\"refresh token revoked\"}");
        } else {
            g_h.token_n++;
            token_reply(out);
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/auth/devices") == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[]");
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/slow") == 0) {
        out->status = 200;
        out->delay_ms = g_h.slow_ms;
        snprintf(out->body, sizeof out->body, "{}");
    }
    cc_mutex_unlock(&g_h.mu);
}

/* ---------------------------------------------------------------- 假 WS 服务端的常用动作 */

/* 等 auth 帧：返回其中的令牌序号（"A<n>"），没等到或格式不对返回 -1 */
static int srv_auth_token(wsconn *c) {
    char buf[1024];
    if (wsc_wait_text(c, "\"type\":\"auth\"", buf, sizeof buf, 3000) != 1) return -1;
    const char *t = strstr(buf, "\"token\":\"A");
    return t ? atoi(t + 10) : -1;
}

/* 握手 + 鉴权：令牌有效回 authed（user_id 为 uid），否则回 error unauthorized。返回是否已鉴权 */
static bool srv_authed(wsconn *c, int idx, const char *uid) {
    if (wsc_accept(c) != 0) return false;
    int n = srv_auth_token(c);
    if (n < 0 || n != h_get(&g_h.token_n)) {
        wsc_send_text(c, "{\"type\":\"error\",\"message\":\"unauthorized\"}");
        return false;
    }
    char m[160];
    snprintf(m, sizeof m, "{\"type\":\"authed\",\"user_id\":\"%s\",\"conn_id\":\"conn_%d\"}", uid, idx);
    return wsc_send_text(c, m) == 0;
}

/* 一直读到断开或服务端停止（顺手回 ping 的 pong 由 wsc_recv 处理；应用层 ping 回 pong） */
static void srv_hold(wsconn *c, bool answer_ping) {
    char buf[1024];
    for (;;) {
        int r = wsc_recv(c, buf, sizeof buf, 200);
        if (r < 0) return;
        if (r == 1 && answer_ping && strstr(buf, "\"type\":\"ping\"")) wsc_send_text(c, "{\"type\":\"pong\"}");
    }
}

/* ---------------------------------------------------------------- 内部会话的记录器 */

typedef struct {
    int state, attempt, stop, close, err;
    uint32_t delay;
    char msg[160];
} st_rec;

typedef struct {
    cc_mutex mu;
    st_rec st[512];
    int nst;
    int kinds[1024];
    char texts[1024][96];
    int nev;
    int ready[64];
    int nready;
    int ended;
    int null_root;
    int joined_n;           /* on_joined 次数 */
    char joined_rooms[256]; /* 最近一次的房间（逗号分隔，按回调给的顺序；NULL 记为 "*"） */
    uint64_t joined_sess;
} sink;

static void sk_state(void *ctx, int ch, const cc_ws_status *s) {
    (void)ch;
    sink *k = (sink *)ctx;
    cc_mutex_lock(&k->mu);
    if (k->nst < 512) {
        st_rec *r = &k->st[k->nst++];
        r->state = s->state;
        r->attempt = s->attempt;
        r->stop = s->stop_reason;
        r->close = s->close_code;
        r->err = s->error;
        r->delay = s->delay_ms;
        snprintf(r->msg, sizeof r->msg, "%s", s->message);
    }
    cc_mutex_unlock(&k->mu);
}

static void sk_event(void *ctx, int ch, int kind, const char *text, size_t len, const cj_val *root) {
    (void)ch;
    (void)len;
    sink *k = (sink *)ctx;
    cc_mutex_lock(&k->mu);
    if (!root) k->null_root++; /* 回调在会话线程里：不在这里断言（断言计数不是线程安全的） */
    if (k->nev < 1024) {
        k->kinds[k->nev] = kind;
        snprintf(k->texts[k->nev], sizeof k->texts[0], "%s", text);
        k->nev++;
    }
    cc_mutex_unlock(&k->mu);
}

static void sk_ready(void *ctx, int ch, bool reconnect) {
    (void)ch;
    sink *k = (sink *)ctx;
    cc_mutex_lock(&k->mu);
    if (k->nready < 64) k->ready[k->nready++] = reconnect ? 1 : 0;
    cc_mutex_unlock(&k->mu);
}

static void sk_joined(void *ctx, int ch, uint64_t sess, const char *const *rooms, size_t n) {
    (void)ch;
    sink *k = (sink *)ctx;
    cc_mutex_lock(&k->mu);
    k->joined_n++;
    k->joined_sess = sess;
    k->joined_rooms[0] = 0;
    if (!rooms) snprintf(k->joined_rooms, sizeof k->joined_rooms, "*");
    for (size_t i = 0; rooms && i < n; i++) {
        size_t l = strlen(k->joined_rooms);
        snprintf(k->joined_rooms + l, sizeof k->joined_rooms - l, "%s%s", i ? "," : "", rooms[i]);
    }
    cc_mutex_unlock(&k->mu);
}

static int sk_n(sink *k, int *field) {
    cc_mutex_lock(&k->mu);
    int v = *field;
    cc_mutex_unlock(&k->mu);
    return v;
}

/* 最近一条状态 */
static st_rec sk_last(sink *k) {
    st_rec r;
    memset(&r, 0, sizeof r);
    cc_mutex_lock(&k->mu);
    if (k->nst) r = k->st[k->nst - 1];
    cc_mutex_unlock(&k->mu);
    return r;
}

/* 已有状态记录且最近一条是 state */
static bool sk_is(sink *k, int state) {
    cc_mutex_lock(&k->mu);
    bool ok = k->nst > 0 && k->st[k->nst - 1].state == state;
    cc_mutex_unlock(&k->mu);
    return ok;
}

/* 第 nth 个（从 0 开始）处于 state 的记录；没有返回 false */
static bool sk_nth(sink *k, int state, int nth, st_rec *out) {
    bool ok = false;
    cc_mutex_lock(&k->mu);
    for (int i = 0; i < k->nst && !ok; i++)
        if (k->st[i].state == state && nth-- == 0) {
            *out = k->st[i];
            ok = true;
        }
    cc_mutex_unlock(&k->mu);
    return ok;
}

static int sk_count(sink *k, int state) {
    int n = 0;
    cc_mutex_lock(&k->mu);
    for (int i = 0; i < k->nst; i++) n += k->st[i].state == state;
    cc_mutex_unlock(&k->mu);
    return n;
}

#define WAIT_FOR(expr, ms)                                                \
    do {                                                                  \
        uint64_t _end = cc_now_ms() + (uint64_t)(ms);                     \
        while (!(expr) && cc_now_ms() < _end) cc_sleep_ms(5);             \
    } while (0)

/* ---------------------------------------------------------------- 内部会话的测试夹具 */

typedef struct {
    testsrv *http;
    wssrv *ws;
    int http_port, ws_port;
    cc_net *net;
    cc_api *api;
    cc_auth *auth;
    cc_wss *w;
    sink sk;
} hx;

static void hx_on_end(void *ctx, int reason, const char *msg) {
    (void)msg;
    hx *h = (hx *)ctx;
    cc_mutex_lock(&h->sk.mu);
    h->sk.ended = reason;
    cc_mutex_unlock(&h->sk.mu);
    cc_wss_stop(h->w, CC_WS_STOP_SESSION); /* 与核心一致 */
}

static void fast_timing(cc_wss_timing *t) {
    cc_wss_timing_default(t);
    t->base_ms = 40;
    t->max_ms = 400;
    t->connect_timeout_ms = 3000;
    t->auth_timeout_ms = 2000;
}

static bool hx_open(hx *h, wssrv_fn fn, void *user, const cc_wss_timing *t, bool authed) {
    memset(h, 0, sizeof *h);
    cc_mutex_init(&h->sk.mu);
    h_reset();
    testsrv_handler = http_fn;
    testsrv_handler_user = NULL;
    h->http = testsrv_start(SRV_HTTP_FN, &h->http_port);
    h->ws = wssrv_start(fn, user, &h->ws_port);
    CHECK(h->http != NULL);
    CHECK(h->ws != NULL);
    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "chatly-core-tests" };
    char err[256], base[64], url[64];
    h->net = cc_net_create(&nc, err, sizeof err);
    snprintf(base, sizeof base, "http://127.0.0.1:%d", h->http_port);
    snprintf(url, sizeof url, "ws://127.0.0.1:%d/ws", h->ws_port);
    cc_api_config ac = { base, "es", "macos", "4.2.0", "131" };
    h->api = h->net ? cc_api_create(h->net, &ac) : NULL;
    if (authed && h->api) {
        h->auth = cc_auth_create(h->api, "Mac", "macos", hx_on_end, h);
        cc_api_result r;
        CHECK_INT(cc_auth_do_login(h->auth, "alice", "pw", NULL, &r), 0);
        cc_api_result_free_secret(&r);
    }
    cc_wss_config wc;
    memset(&wc, 0, sizeof wc);
    wc.net = h->net;
    wc.auth = h->auth;
    wc.ws_url = url;
    wc.platform = "macos";
    wc.version = "4.2.0";
    wc.build = "131";
    wc.channel = authed ? CC_WS_SESSION : CC_WS_QR;
    wc.hooks.on_state = sk_state;
    wc.hooks.on_event = sk_event;
    wc.hooks.on_ready = sk_ready;
    wc.hooks.on_joined = sk_joined;
    wc.hooks.ctx = &h->sk;
    wc.timing = t;
    h->w = h->net ? cc_wss_create(&wc) : NULL;
    CHECK(h->w != NULL);
    return h->http && h->ws && h->w && (!authed || h->auth);
}

static void hx_close(hx *h) {
    if (h->net) cc_net_abort_all(h->net);
    cc_wss_destroy(h->w);
    wssrv_stop(h->ws);
    cc_auth_destroy(h->auth);
    cc_api_destroy(h->api);
    cc_net_destroy(h->net);
    testsrv_stop(h->http, NULL);
    cc_mutex_destroy(&h->sk.mu);
}

/* ---------------------------------------------------------------- 退避 */

void test_ws_backoff_policy(void) {
    cc_wss_timing t;
    cc_wss_timing_default(&t);
    static const uint32_t want[] = { 1000, 2000, 4000, 8000, 16000, 27000, 27000, 27000 }; /* 到上限：[0.8,1.0] 的中点 */
    for (int i = 0; i < 8; i++) CHECK_INT(cc_wss_backoff_ms(&t, i + 1, 0.5), want[i]);
    CHECK_INT(cc_wss_backoff_ms(&t, 0, 0.5), 1000);       /* 0 与负数按第 1 次 */
    CHECK_INT(cc_wss_backoff_ms(&t, 1000000, 0.5), 27000); /* 不溢出 */
    CHECK_INT(cc_wss_backoff_ms(&t, 1, 0.0), 800);
    CHECK_INT(cc_wss_backoff_ms(&t, 1, 1.0), 1200);
    CHECK_INT(cc_wss_backoff_ms(&t, 5, 0.0), 12800);
    CHECK_INT(cc_wss_backoff_ms(&t, 5, 1.0), 19200);
    CHECK_INT(cc_wss_backoff_ms(&t, 6, 0.0), 30000);  /* 到上限后只向下抖动：[0.8, 1.0] × 上限 */
    CHECK_INT(cc_wss_backoff_ms(&t, 6, 1.0), 24000);
    CHECK_INT(cc_wss_backoff_ms(&t, 5, 0.999), 19194); /* 没到上限的仍是 ±20% */
    CHECK_INT(cc_wss_backoff_ms(&t, 1, -3.0), 800);   /* 越界的随机数夹到 [0,1] */
    CHECK_INT(cc_wss_backoff_ms(&t, 1, 7.0), 1200);
    /* 抖动范围：每个 attempt 取 2000 个随机点都落在 [0.8, 1.2] × 基准内（且不超过上限） */
    uint32_t base = 1000;
    for (int a = 1; a <= 8; a++) {
        uint32_t lo = UINT32_MAX, hi = 0;
        for (int i = 0; i < 2000; i++) {
            double r = (double)rand() / ((double)RAND_MAX + 1.0);
            uint32_t d = cc_wss_backoff_ms(&t, a, r);
            if (d < lo) lo = d;
            if (d > hi) hi = d;
        }
        uint32_t want_lo = base * 8 / 10, want_hi = base * 12 / 10 > 30000 ? 30000 : base * 12 / 10;
        CHECK(lo >= want_lo);
        CHECK(hi <= want_hi);
        CHECK(lo < base);             /* 真有向下抖动 */
        CHECK(hi > base || base == 30000); /* 真有向上抖动（到上限的除外） */
        base = base * 2 > 30000 ? 30000 : base * 2;
    }
    /* 到上限后不会大批落在同一个值上（iOS 的做法一半样本正好是上限） */
    int at_max = 0;
    for (int i = 0; i < 2000; i++) at_max += cc_wss_backoff_ms(&t, 9, (double)rand() / ((double)RAND_MAX + 1.0)) == 30000;
    CHECK(at_max < 20);
}

/* ---------------------------------------------------------------- 核心级：鉴权、参数、事件、退出 */

/* 请求头原文里有没有这一行（名字大小写不敏感，值精确） */
static bool head_has(const char *head, const char *name, const char *value) {
    size_t nl = strlen(name), vl = strlen(value);
    for (const char *p = head; p && *p;) {
        const char *e = strstr(p, "\r\n");
        size_t ll = e ? (size_t)(e - p) : strlen(p);
        if (ll == nl + 2 + vl && p[nl] == ':' && p[nl + 1] == ' ' && memcmp(p + nl + 2, value, vl) == 0) {
            bool same = true;
            for (size_t i = 0; i < nl && same; i++) {
                char a = p[i], b = name[i];
                if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
                if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
                same = a == b;
            }
            if (same) return true;
        }
        p = e ? e + 2 : NULL;
    }
    return false;
}

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char msg[160];
    char payload[256];
} evrec;

typedef struct {
    evrec ev[2048];
    int n;
} evlog;

static void pump(cc_core *c, evlog *L) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && L->n < 2048; i++) {
        evrec *r = &L->ev[L->n++];
        r->kind = e[i].kind;
        r->req = e[i].req;
        r->code = e[i].code;
        snprintf(r->msg, sizeof r->msg, "%s", e[i].message);
        snprintf(r->payload, sizeof r->payload, "%s", e[i].payload_json);
    }
}

static int ev_find(const evlog *L, uint32_t kind, int32_t code, int from) {
    for (int i = from; i < L->n; i++)
        if (L->ev[i].kind == kind && (code < 0 || L->ev[i].code == code)) return i;
    return -1;
}

#define PUMP_UNTIL(core, L, expr, ms)                                     \
    do {                                                                  \
        uint64_t _end = cc_now_ms() + (uint64_t)(ms);                     \
        for (;;) {                                                        \
            pump(core, L);                                                \
            if ((expr) || cc_now_ms() >= _end) break;                     \
            cc_sleep_ms(5);                                               \
        }                                                                 \
    } while (0)

static cc_core *core_open(int http_port, int ws_port, const char *ws_host) {
    char base[64], url[96];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", http_port);
    snprintf(url, sizeof url, "ws://%s:%d/ws", ws_host ? ws_host : "127.0.0.1", ws_port);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = url;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0 beta";
    cfg.build_number = 131;
    cfg.ui_language = "es";
    return cc_core_create(&cfg);
}

static bool core_login(cc_core *c, evlog *L) {
    cc_req r = cc_auth_login(c, "alice", "pw");
    int at = L->n;
    PUMP_UNTIL(c, L, ev_find(L, CC_EV_DONE, -1, at) >= 0 || ev_find(L, CC_EV_FAILED, -1, at) >= 0, 5000);
    int i = ev_find(L, CC_EV_DONE, -1, at);
    return r && i >= 0 && L->ev[i].req == r;
}

static struct {
    cc_mutex mu;
    char head[8192];
    char texts[64][256];
    int ntexts;
    int peer_close;
    int phase; /* 测试线程推进：1 发事件，2 发 300 条顺序事件 */
} g_flow;

static void flow_note(const char *t) {
    cc_mutex_lock(&g_flow.mu);
    if (g_flow.ntexts < 64) snprintf(g_flow.texts[g_flow.ntexts++], sizeof g_flow.texts[0], "%s", t);
    cc_mutex_unlock(&g_flow.mu);
}

static bool flow_has(const char *needle) {
    bool hit = false;
    cc_mutex_lock(&g_flow.mu);
    for (int i = 0; i < g_flow.ntexts && !hit; i++) hit = strstr(g_flow.texts[i], needle) != NULL;
    cc_mutex_unlock(&g_flow.mu);
    return hit;
}

static void flow_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    cc_mutex_lock(&g_flow.mu);
    snprintf(g_flow.head, sizeof g_flow.head, "%s", head);
    cc_mutex_unlock(&g_flow.mu);
    if (!srv_authed(c, idx, "U1")) return; /* 大写：服务端小写化，客户端应不分大小写比较 */
    flow_note("authed");
    char buf[1024];
    /* 先等 presence 再发事件，保证事件在就绪之后 */
    if (wsc_wait_text(c, "\"presence\"", buf, sizeof buf, 3000) == 1) flow_note(buf);
    wsc_send_text(c, "{\"type\":\"message\",\"room_id\":\"r1\",\"seq\":1}");
    wsc_send_text(c, "{\"type\":\"zzz_future_event\",\"x\":1}");          /* 未知事件：计数、不分发 */
    wsc_send_text(c, "not json at all");                                 /* 坏帧 */
    wsc_send_text(c, "[1,2,3]");                                         /* 不是对象 */
    wsc_send_text(c, "{\"type\":5}");                                    /* type 不是字符串 */
    wsc_send_frame(c, CC_WS_BINARY, true, "\x01\x02", 2, NULL);          /* json 连接不该有二进制帧 */
    wsc_send_text(c, "{\"type\":\"typing_update\",\"room_id\":\"r1\",\"seq\":2}");
    wsc_send_text(c, "{\"type\":\"pong\"}");                             /* 不分发 */
    wsc_send_text(c, "{\"type\":\"error\",\"message\":\"boom\"}");
    for (int i = 0; i < 300; i++) {
        char m[96];
        snprintf(m, sizeof m, "{\"type\":\"message\",\"room_id\":\"r2\",\"seq\":%d}", 1000 + i);
        wsc_send_text(c, m);
    }
    for (;;) {
        int r = wsc_recv(c, buf, sizeof buf, 200);
        if (r < 0) break;
        if (r != 1) continue;
        flow_note(buf);
        /* 旧服务端不认识 presence 时回的 error：客户端不分发，本连接内不再上报 */
        if (strstr(buf, "background"))
            wsc_send_text(c, "{\"type\":\"error\",\"message\":\"Parse error: unknown variant `presence`\"}");
    }
    cc_mutex_lock(&g_flow.mu);
    g_flow.peer_close = wsc_peer_close(c);
    cc_mutex_unlock(&g_flow.mu);
}

void test_ws_session_core_flow(void) {
    static evlog L;
    memset(&L, 0, sizeof L);
    memset(&g_flow, 0, sizeof g_flow);
    cc_mutex_init(&g_flow.mu);
    h_reset();
    testsrv_handler = http_fn;
    int hp = 0, wp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    wssrv *ws = wssrv_start(flow_ws, NULL, &wp);
    cc_core *c = core_open(hp, wp, NULL);
    CHECK(c != NULL);
    if (!c || !http || !ws) goto out;

    CHECK_INT(cc_ws_start(c), CC_ERR_INVALID); /* 未登录 */
    cc_ws_status st;
    cc_ws_status_get(c, CC_WS_SESSION, &st);
    CHECK_INT(st.state, CC_WS_STATE_STOPPED);
    CHECK_INT(st.stop_reason, CC_WS_STOP_NONE);
    CHECK(core_login(c, &L));
    CHECK_INT(cc_ws_start(c), 0);
    CHECK_INT(cc_ws_start(c), 0); /* 同一会话重复启动：不另起连接 */

    /* 300 条顺序事件 + 前面 3 条可分发的 */
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_WS_EVENT, -1, 0) >= 0 && strstr(L.ev[L.n - 1].payload, "\"seq\":1299"), 8000);
    int i_conn = ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_CONNECTING, 0);
    int i_auth = ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_AUTHENTICATING, 0);
    int i_ready = ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, 0);
    int i_resync = ev_find(&L, CC_EV_WS_RESYNC, -1, 0);
    CHECK(i_conn >= 0 && i_auth > i_conn && i_ready > i_auth && i_resync > i_ready);
    if (i_resync >= 0) {
        CHECK_INT(L.ev[i_resync].code, 0); /* 本轮第一次连上 */
        CHECK_INT(L.ev[i_resync].req, CC_WS_SESSION);
    }
    if (i_ready >= 0) CHECK_INT(L.ev[i_ready].req, CC_WS_SESSION);
    /* 分发顺序：message、typing_update、error(boom)、300 条 message 按 seq 递增 */
    int kinds[400], nk = 0, seq_ok = 1, last_seq = 999;
    for (int i = 0; i < L.n; i++) {
        if (L.ev[i].kind != CC_EV_WS_EVENT) continue;
        CHECK_INT(L.ev[i].req, CC_WS_SESSION);
        if (nk < 400) kinds[nk++] = L.ev[i].code;
        const char *sq = strstr(L.ev[i].payload, "\"seq\":1");
        if (sq && strstr(L.ev[i].payload, "\"r2\"")) {
            int s = atoi(sq + 6);
            if (s != last_seq + 1) seq_ok = 0;
            last_seq = s;
        }
    }
    CHECK_INT(nk, 303);
    if (nk >= 3) {
        CHECK_INT(kinds[0], CC_WSE_MESSAGE);
        CHECK_INT(kinds[1], CC_WSE_TYPING_UPDATE);
        CHECK_INT(kinds[2], CC_WSE_ERROR);
    }
    CHECK(seq_ok);
    CHECK_INT(last_seq, 1299);
    int i_boom = ev_find(&L, CC_EV_WS_EVENT, CC_WSE_ERROR, 0);
    CHECK(i_boom >= 0 && strstr(L.ev[i_boom].payload, "boom"));
    cc_ws_status_get(c, CC_WS_SESSION, &st);
    CHECK_INT(st.state, CC_WS_STATE_READY);
    CHECK_INT(st.unknown_events, 1);
    CHECK_INT(st.bad_frames, 4);
    CHECK_INT(st.events, 303);
    CHECK_INT(st.connects, 1);
    CHECK_STR(st.conn_id, "conn_0");

    /* 握手参数：format=json 与 client_*（版本里的空格要编码），请求头也带；令牌不进 URL */
    cc_mutex_lock(&g_flow.mu);
    char head[8192];
    snprintf(head, sizeof head, "%s", g_flow.head);
    cc_mutex_unlock(&g_flow.mu);
    const char *want_line = "GET /ws?format=json&client_platform=macos&client_version=4.2.0%20beta&client_build=131 HTTP/1.1";
    CHECK(strncmp(head, want_line, strlen(want_line)) == 0);
    CHECK(head_has(head, "X-Client-Platform", "macos"));
    CHECK(head_has(head, "X-Client-Version", "4.2.0 beta"));
    CHECK(head_has(head, "X-Client-Build", "131"));
    /* 令牌只在 auth 帧里：URL 与请求头都没有 */
    CHECK(strstr(head, "token") == NULL);
    CHECK(strstr(head, "Authorization") == NULL && strstr(head, "authorization") == NULL);
    CHECK(strstr(head, "\"A1\"") == NULL);
    CHECK(flow_has("{\"type\":\"presence\",\"state\":\"foreground\"}"));
    CHECK(!flow_has("\"A1\""));

    /* 前后台变化立即上报 */
    cc_ws_set_foreground(c, false);
    WAIT_FOR(flow_has("\"background\""), 2000);
    CHECK(flow_has("{\"type\":\"presence\",\"state\":\"background\"}"));
    cc_sleep_ms(300); /* 服务端回了 presence 拒绝：之后的变化本连接内不再上报，也不分发那条 error */
    cc_ws_set_foreground(c, true);
    cc_sleep_ms(400);
    cc_mutex_lock(&g_flow.mu);
    int fg_reports = 0;
    for (int k = 0; k < g_flow.ntexts; k++) fg_reports += strstr(g_flow.texts[k], "\"foreground\"") != NULL;
    cc_mutex_unlock(&g_flow.mu);
    CHECK_INT(fg_reports, 1);
    pump(c, &L);
    int nerr = 0;
    for (int k = 0; k < L.n; k++) nerr += L.ev[k].kind == CC_EV_WS_EVENT && L.ev[k].code == CC_WSE_ERROR;
    CHECK_INT(nerr, 1); /* 只有 boom */

    /* 退出：先停 WS（状态 STOPPED / LOGOUT），服务端看到关闭帧 */
    int at = L.n;
    cc_auth_logout(c);
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_DONE, -1, at) >= 0, 6000);
    int i_stop = ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_STOPPED, at);
    CHECK(i_stop >= 0 && i_stop < ev_find(&L, CC_EV_DONE, -1, at));
    if (i_stop >= 0) CHECK(strstr(L.ev[i_stop].payload, "\"stop\":2") != NULL);
    cc_ws_status_get(c, CC_WS_SESSION, &st);
    CHECK_INT(st.state, CC_WS_STATE_STOPPED);
    CHECK_INT(st.stop_reason, CC_WS_STOP_LOGOUT);
    int pc = 0;
    for (int k = 0; k < 300 && !pc; k++) {
        cc_mutex_lock(&g_flow.mu);
        pc = g_flow.peer_close;
        cc_mutex_unlock(&g_flow.mu);
        if (!pc) cc_sleep_ms(10);
    }
    CHECK_INT(pc, 1000);
    /* 停止后：立即重连入口不会重新开始 */
    cc_ws_reconnect_now(c, CC_WS_NOW_RESUMED);
    cc_sleep_ms(300);
    CHECK_INT(wssrv_conns(ws), 1);
out:
    cc_core_destroy(c);
    wssrv_stop(ws);
    testsrv_stop(http, NULL);
    cc_mutex_destroy(&g_flow.mu);
}

/* ---------------------------------------------------------------- 关闭码、断线与退避 */

static void reconnect_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    switch (idx) {
    case 0: /* 就绪后服务端停机 1012：立即重连 */
        if (srv_authed(c, idx, "u1")) {
            cc_sleep_ms(100);
            wsc_close(c, 1012, "server restarting");
            cc_sleep_ms(200);
        }
        break;
    case 1: /* 还没就绪又是 1012：回到退避 */
        wsc_accept(c);
        srv_auth_token(c);
        wsc_close(c, 1012, "server restarting");
        cc_sleep_ms(200);
        break;
    case 2: /* 发完 auth 直接断 TCP（没有关闭帧） */
        wsc_accept(c);
        srv_auth_token(c);
        break;
    case 3: /* 应用自定义关闭码 4000 */
        wsc_accept(c);
        srv_auth_token(c);
        wsc_close(c, 4000, "bye");
        cc_sleep_ms(200);
        break;
    case 4: /* 握手 503（节点排空中） */
        wsc_reject(c, 503);
        break;
    default: /* 恢复正常 */
        if (srv_authed(c, idx, "u1")) srv_hold(c, true);
        break;
    }
}

void test_ws_session_reconnect(void) {
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    if (!hx_open(&h, reconnect_ws, NULL, &t, true)) goto out;
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(wssrv_conns(h.ws) >= 6 && sk_count(&h.sk, CC_WS_STATE_READY) >= 2, 8000);
    CHECK_INT(wssrv_conns(h.ws), 6);
    CHECK_INT(sk_count(&h.sk, CC_WS_STATE_READY), 2);
    st_rec r[5];
    bool have = true;
    for (int i = 0; i < 5; i++) have = sk_nth(&h.sk, CC_WS_STATE_WAITING, i, &r[i]) && have;
    CHECK(have);
    if (have) {
        for (int i = 0; i < 5; i++) CHECK_INT(r[i].attempt, i + 1);
#ifdef _WIN32
        /* WinHTTP 不认 1012：表现为协议错误，按普通断开退避（见 net.h） */
        CHECK_INT(r[0].err, CC_ERR_PROTOCOL);
        CHECK(r[0].delay >= 32 && r[0].delay <= 48);
        CHECK_INT(r[1].err, CC_ERR_PROTOCOL);
#else
        CHECK_INT(r[0].close, 1012);
        CHECK_INT(r[0].delay, 0); /* 就绪后的第一次 1012：立即 */
        CHECK_INT(r[1].close, 1012);
#endif
        CHECK(r[1].delay >= 64 && r[1].delay <= 96); /* 连续第二次：退避 80 ±20% */
        CHECK(r[2].delay >= 128 && r[2].delay <= 192);
        CHECK(r[2].err != 0);
        CHECK_INT(r[3].close, 4000);
        CHECK(r[3].delay >= 256 && r[3].delay <= 384);
        CHECK_INT(r[4].err, 503);
        CHECK(r[4].delay >= 320 && r[4].delay <= 400); /* 上限 400 */
    }
    CHECK_INT(sk_n(&h.sk, &h.sk.nready), 2);
    CHECK_INT(h.sk.ready[0], 0);
    CHECK_INT(h.sk.ready[1], 1); /* 重连后就绪：需要补拉 */
    /* 新的一次连接（CONNECTING）与就绪（READY）不带上一次的关闭码与错误 */
    int stale = 0;
    cc_mutex_lock(&h.sk.mu);
    for (int i = 0; i < h.sk.nst; i++)
        if ((h.sk.st[i].state == CC_WS_STATE_CONNECTING || h.sk.st[i].state == CC_WS_STATE_READY) &&
            (h.sk.st[i].close || h.sk.st[i].err))
            stale++;
    cc_mutex_unlock(&h.sk.mu);
    CHECK_INT(stale, 0);
    cc_ws_status s;
    cc_wss_status(h.w, &s);
    CHECK_INT(s.state, CC_WS_STATE_READY);
    CHECK_INT(s.attempt, 0);
    CHECK_INT(s.connects, 5); /* 503 那次握手没成功 */
    CHECK_INT(h_get(&g_h.refreshes), 0);
out:
    hx_close(&h);
}

/* 服务端每次就绪后都立刻发 1012：只有第一次立即重连，之后按退避（就绪会清零 attempt，不能靠它挡零延迟重连风暴） */
static void restart_loop_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (idx < 4) {
        if (srv_authed(c, idx, "u1")) {
            cc_sleep_ms(60);
            wsc_close(c, 1012, "server restarting");
            cc_sleep_ms(100);
        }
    } else if (srv_authed(c, idx, "u1")) {
        srv_hold(c, true);
    }
}

void test_ws_session_restart_loop_not_instant(void) {
#ifdef _WIN32
    return; /* WinHTTP 不认 1012（见上一个用例），这里没有“立即重连”可测 */
#else
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    if (!hx_open(&h, restart_loop_ws, NULL, &t, true)) goto out;
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(wssrv_conns(h.ws) >= 5 && sk_count(&h.sk, CC_WS_STATE_READY) >= 5, 10000);
    st_rec r[4];
    bool have = true;
    for (int i = 0; i < 4; i++) have = sk_nth(&h.sk, CC_WS_STATE_WAITING, i, &r[i]) && have;
    CHECK(have);
    if (have) {
        CHECK_INT(r[0].delay, 0); /* 第一次：立即 */
        for (int i = 1; i < 4; i++) {
            CHECK_INT(r[i].close, 1012);
            CHECK(r[i].delay >= 32); /* 之后：按退避，不再是 0 */
        }
    }
out:
    hx_close(&h);
#endif
}

/* ---------------------------------------------------------------- 心跳 */

static struct {
    cc_mutex mu;
    int pings0, pings1;
} g_hb;

static void hb_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (!srv_authed(c, idx, "u1")) return;
    char buf[1024];
    for (;;) {
        int r = wsc_recv(c, buf, sizeof buf, 200);
        if (r < 0) return;
        if (r != 1 || !strstr(buf, "\"type\":\"ping\"")) continue;
        cc_mutex_lock(&g_hb.mu);
        int n = idx == 0 ? ++g_hb.pings0 : ++g_hb.pings1;
        cc_mutex_unlock(&g_hb.mu);
        if (idx == 0 && n <= 3) wsc_send_text(c, "{\"type\":\"pong\"}");
        /* 第 1 个连接从第 4 个 ping 起不回：客户端应在超时后断开重连。之后的连接用别的推送代替 pong：任何下行帧都算活着 */
        if (idx >= 1) wsc_send_text(c, "{\"type\":\"typing_update\",\"room_id\":\"r\"}");
    }
}

void test_ws_session_heartbeat(void) {
    memset(&g_hb, 0, sizeof g_hb);
    cc_mutex_init(&g_hb.mu);
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    t.heartbeat_ms = 150;
    t.heartbeat_timeout_ms = 250;
    if (!hx_open(&h, hb_ws, NULL, &t, true)) goto out;
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(wssrv_conns(h.ws) >= 2 && sk_count(&h.sk, CC_WS_STATE_READY) >= 2, 5000);
    CHECK_INT(wssrv_conns(h.ws), 2);
    st_rec r;
    CHECK(sk_nth(&h.sk, CC_WS_STATE_WAITING, 0, &r));
    CHECK_INT(r.err, CC_ERR_TIMEOUT);
    CHECK(strstr(r.msg, "心跳") != NULL);
    cc_mutex_lock(&g_hb.mu);
    int p0 = g_hb.pings0;
    cc_mutex_unlock(&g_hb.mu);
    CHECK(p0 >= 4);
    CHECK(p0 <= 6); /* 超时按第一个没回应的 ping 计，后续 ping 不顺延 */
    /* 第二个连接：ping 的回应换成别的推送，1.2 秒内不该再断 */
    cc_sleep_ms(1200);
    CHECK_INT(wssrv_conns(h.ws), 2);
    cc_mutex_lock(&g_hb.mu);
    int p1 = g_hb.pings1;
    cc_mutex_unlock(&g_hb.mu);
    CHECK(p1 >= 5);
    CHECK_INT(sk_last(&h.sk).state, CC_WS_STATE_READY);
out:
    hx_close(&h);
    cc_mutex_destroy(&g_hb.mu);
}

/* ---------------------------------------------------------------- 401 刷新后重连 */

static void auth_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    switch (idx) {
    case 0: /* 握手 401：刷新后立即重连 */
        wsc_reject(c, 401);
        break;
    case 1: /* 用刷新后的令牌鉴权成功；随后正常关闭 */
    case 3:
        if (srv_authed(c, idx, "u1")) {
            cc_sleep_ms(80);
            wsc_close(c, 1000, "");
            cc_sleep_ms(200);
        }
        break;
    case 2: /* 服务端判定令牌已失效（auth 回 unauthorized）：刷新后再连 */
        h_set(&g_h.token_n, h_get(&g_h.token_n) + 1);
        srv_authed(c, idx, "u1");
        cc_sleep_ms(200);
        break;
    case 4: /* 再被拒：刷新一次 */
        h_set(&g_h.token_n, h_get(&g_h.token_n) + 1);
        srv_authed(c, idx, "u1");
        cc_sleep_ms(200);
        break;
    default: /* 刷新后仍被拒：停止（401） */
        wsc_accept(c);
        srv_auth_token(c);
        wsc_send_text(c, "{\"type\":\"error\",\"message\":\"unauthorized\"}");
        cc_sleep_ms(200);
        break;
    }
}

void test_ws_session_auth_refresh(void) {
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    if (!hx_open(&h, auth_ws, NULL, &t, true)) goto out;
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(sk_is(&h.sk, CC_WS_STATE_STOPPED), 8000);
    st_rec last = sk_last(&h.sk);
    CHECK_INT(last.state, CC_WS_STATE_STOPPED);
    CHECK_INT(last.stop, CC_WS_STOP_UNAUTHORIZED);
    CHECK_INT(wssrv_conns(h.ws), 6);
    CHECK_INT(h_get(&g_h.refreshes), 3); /* conn0、conn2、conn4 各刷新一次；conn5 不再刷新 */
    CHECK_INT(sk_count(&h.sk, CC_WS_STATE_READY), 2);
    /* 刷新成功后立即重连：conn0→conn1 与 conn2→conn3 之间没有退避等待 */
    st_rec w0;
    CHECK(sk_nth(&h.sk, CC_WS_STATE_WAITING, 0, &w0));
    CHECK_INT(w0.attempt, 1); /* 第一次等待来自 conn1 的正常关闭 */
    CHECK_INT(sk_count(&h.sk, CC_WS_STATE_WAITING), 2);
    cc_session_info si;
    cc_auth_get(h.auth, &si);
    CHECK(si.logged_in); /* 刷新都成功：会话还在，只是 WS 停了 */
    CHECK_INT(sk_n(&h.sk, &h.sk.ended), 0);
    cc_sleep_ms(300);
    CHECK_INT(wssrv_conns(h.ws), 6); /* 停止后不再连 */
out:
    hx_close(&h);
}

static void refresh_transient_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (idx < 2) {
        wsc_reject(c, 401);
        return;
    }
    if (srv_authed(c, idx, "u1")) srv_hold(c, true);
}

void test_ws_session_refresh_transient(void) {
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    if (!hx_open(&h, refresh_transient_ws, NULL, &t, true)) goto out;
    h_set(&g_h.refresh_fail_times, 1); /* 第一次刷新 503（暂时失败）：退避后再被拒时允许再刷新 */
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(sk_count(&h.sk, CC_WS_STATE_READY) >= 1, 5000);
    CHECK_INT(sk_count(&h.sk, CC_WS_STATE_READY), 1);
    CHECK_INT(wssrv_conns(h.ws), 3);
    CHECK_INT(h_get(&g_h.refreshes), 2);
    st_rec w;
    CHECK(sk_nth(&h.sk, CC_WS_STATE_WAITING, 0, &w));
    CHECK_INT(w.attempt, 1);
    CHECK(strstr(w.msg, "刷新") != NULL);
    CHECK_INT(sk_count(&h.sk, CC_WS_STATE_WAITING), 1);
    cc_session_info si;
    cc_auth_get(h.auth, &si);
    CHECK(si.logged_in);
out:
    hx_close(&h);
}

/* ---------------------------------------------------------------- 停止条件 */

static void stop_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    switch (idx) {
    case 0:
        wsc_reject(c, 403);
        break;
    case 1: /* 设备被撤销：先 error 再 1008（服务端 handle_socket 的顺序） */
        if (srv_authed(c, idx, "u1")) {
            cc_sleep_ms(100);
            wsc_send_text(c, "{\"type\":\"error\",\"message\":\"设备已被撤销，连接即将关闭\"}");
            wsc_close(c, 1008, "device revoked");
            cc_sleep_ms(200);
        }
        break;
    case 2:
        wsc_reject(c, 426);
        break;
    case 3: /* authed 的用户不是当前会话 */
        srv_authed(c, idx, "someone-else");
        cc_sleep_ms(300);
        break;
    default:
        if (srv_authed(c, idx, "u1")) srv_hold(c, true);
        break;
    }
}

static void expect_stop(hx *h, int reason, int conns) {
    WAIT_FOR(sk_is(&h->sk, CC_WS_STATE_STOPPED) && wssrv_conns(h->ws) >= conns, 5000);
    st_rec r = sk_last(&h->sk);
    CHECK_INT(r.state, CC_WS_STATE_STOPPED);
    CHECK_INT(r.stop, reason);
    cc_wss_reconnect_now(h->w, CC_WS_NOW_RESUMED); /* 停止后不会被立即重连入口唤醒 */
    cc_wss_reconnect_now(h->w, CC_WS_NOW_NETWORK);
    cc_sleep_ms(250);
    CHECK_INT(wssrv_conns(h->ws), conns);
    cc_ws_status s;
    cc_wss_status(h->w, &s);
    CHECK_INT(s.state, CC_WS_STATE_STOPPED);
    CHECK_INT(s.stop_reason, reason);
}

void test_ws_session_stop_conditions(void) {
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    if (!hx_open(&h, stop_ws, NULL, &t, true)) goto out;
    CHECK_INT(cc_wss_start(h.w), 0);
    expect_stop(&h, CC_WS_STOP_FORBIDDEN, 1);
    CHECK_INT(sk_last(&h.sk).err, 403);
    CHECK_INT(cc_wss_start(h.w), 0); /* 停止后可重新开始 */
    expect_stop(&h, CC_WS_STOP_POLICY, 2);
    CHECK(strstr(sk_last(&h.sk).msg, "设备已被撤销") != NULL);
    CHECK_INT(sk_last(&h.sk).close, 1008);
    /* 那条 error 推送照常分发 */
    cc_mutex_lock(&h.sk.mu);
    bool err_seen = h.sk.nev > 0 && h.sk.kinds[h.sk.nev - 1] == CC_WSE_ERROR;
    cc_mutex_unlock(&h.sk.mu);
    CHECK(err_seen);
    CHECK_INT(cc_wss_start(h.w), 0);
    expect_stop(&h, CC_WS_STOP_UPGRADE, 3);
    CHECK_INT(cc_wss_start(h.w), 0);
    expect_stop(&h, CC_WS_STOP_USER_MISMATCH, 4);
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(sk_is(&h.sk, CC_WS_STATE_READY), 3000);
    CHECK_INT(sk_last(&h.sk).state, CC_WS_STATE_READY);
    CHECK_INT(h_get(&g_h.refreshes), 0); /* 403/426/1008 都不刷新 */
    /* 手动停止 */
    cc_wss_stop(h.w, CC_WS_STOP_REQUESTED);
    st_rec r = sk_last(&h.sk);
    CHECK_INT(r.state, CC_WS_STATE_STOPPED); /* stop 返回时已报告 */
    CHECK_INT(r.stop, CC_WS_STOP_REQUESTED);
    int nst = sk_n(&h.sk, &h.sk.nst);
    cc_sleep_ms(300);
    CHECK_INT(sk_n(&h.sk, &h.sk.nst), nst); /* stop 之后没有旧一轮的回调 */
out:
    hx_close(&h);
}

/* ---------------------------------------------------------------- 恶意帧与未知关闭码 */

static void evil_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (!srv_authed(c, idx, "u1")) return;
    cc_sleep_ms(50);
    switch (idx) {
    case 0:
        wsc_send_frame(c, CC_WS_TEXT, true, "{\"type\":\"x\xC0\xAF\"}", 13, NULL); /* 非法 UTF-8 */
        break;
    case 1: {
        static const unsigned char mask[4] = { 1, 2, 3, 4 };
        wsc_send_frame(c, CC_WS_TEXT, true, "{\"type\":\"pong\"}", 15, mask); /* 服务端帧带掩码 */
        break;
    }
    case 2:
        wsc_send_frame(c, CC_WS_CONT, true, "zz", 2, NULL); /* 没有起始帧的续帧 */
        break;
    case 3: {
        /* 深层嵌套（解析前就挡掉）、33 层的合法对象（同样算坏帧）、超长 type、字段类型全错的已知事件、空对象 */
        static char deep[20010];
        memset(deep, '[', 10000);
        memset(deep + 10000, ']', 10000);
        deep[20000] = 0;
        wsc_send_text(c, deep);
        char nest[200] = "{\"type\":\"message\",\"a\":";
        size_t nl = strlen(nest);
        for (int i = 0; i < 32; i++) nest[nl++] = '[';
        for (int i = 0; i < 32; i++) nest[nl++] = ']';
        nest[nl++] = '}';
        nest[nl] = 0;
        wsc_send_text(c, nest);
        wsc_send_text(c, "{\"type\":\"message\",\"s\":\"[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[\\\"[[[[\",\"seq\":7}");
        static char longtype[9000];
        memcpy(longtype, "{\"type\":\"", 9);
        memset(longtype + 9, 'q', 8000);
        memcpy(longtype + 8009, "\"}", 3);
        wsc_send_text(c, longtype);
        wsc_send_text(c, "{\"type\":\"message\",\"room_id\":7,\"content\":{\"a\":[null]},\"seq\":\"x\"}");
        wsc_send_text(c, "{}");
        wsc_send_text(c, "{\"type\":\"authed\",\"user_id\":\"evil\"}"); /* 就绪后重复的 authed：忽略 */
        cc_sleep_ms(100);
        wsc_close(c, 1013, "reconnect required");
        cc_sleep_ms(200);
        return;
    }
    default:
        srv_hold(c, true);
        return;
    }
    cc_sleep_ms(300);
}

void test_ws_session_malicious(void) {
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    if (!hx_open(&h, evil_ws, NULL, &t, true)) goto out;
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(wssrv_conns(h.ws) >= 5 && sk_count(&h.sk, CC_WS_STATE_READY) >= 5, 8000);
    CHECK_INT(wssrv_conns(h.ws), 5);
    CHECK_INT(sk_count(&h.sk, CC_WS_STATE_READY), 5);
    for (int i = 0; i < 3; i++) {
        st_rec r;
        CHECK(sk_nth(&h.sk, CC_WS_STATE_WAITING, i, &r));
        CHECK(r.err < 0); /* 协议错误一类，按退避重连 */
        CHECK_INT(r.attempt, 1);
    }
    st_rec r3;
    CHECK(sk_nth(&h.sk, CC_WS_STATE_WAITING, 3, &r3));
#ifdef _WIN32
    CHECK_INT(r3.err, CC_ERR_PROTOCOL); /* WinHTTP 不认 1013 */
#else
    CHECK_INT(r3.close, 1013);
    CHECK_INT(r3.delay, 0);
#endif
    cc_ws_status s;
    cc_wss_status(h.w, &s);
    CHECK_INT(s.bad_frames, 3);     /* 深层嵌套、33 层、{} */
    CHECK_INT(s.unknown_events, 1); /* 超长 type */
    CHECK_INT(s.events, 2);         /* 字符串里的括号不算层数；字段类型全错的 message 照常分发，由上层宽松解码 */
    CHECK_INT(s.state, CC_WS_STATE_READY);
    CHECK_STR(s.conn_id, "conn_4");
out:
    hx_close(&h);
}

/* ---------------------------------------------------------------- 立即重连入口 */

static struct {
    cc_mutex mu;
    int pings2, close2;
    bool silent2;
} g_now;

static void now_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (idx <= 1) { /* 前两次握手都失败 */
        wsc_reject(c, 503);
        return;
    }
    if (!srv_authed(c, idx, "u1")) return;
    char buf[1024];
    for (;;) {
        int r = wsc_recv(c, buf, sizeof buf, 100);
        if (r < 0) break;
        if (r == 1 && strstr(buf, "\"ping\"")) {
            cc_mutex_lock(&g_now.mu);
            bool silent = idx == 2;
            if (idx == 3) g_now.pings2++;
            cc_mutex_unlock(&g_now.mu);
            if (!silent) wsc_send_text(c, "{\"type\":\"pong\"}");
        }
    }
    if (idx == 3) {
        cc_mutex_lock(&g_now.mu);
        g_now.close2 = wsc_peer_close(c);
        cc_mutex_unlock(&g_now.mu);
    }
}

void test_ws_session_reconnect_now(void) {
    memset(&g_now, 0, sizeof g_now);
    cc_mutex_init(&g_now.mu);
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    t.base_ms = 3000; /* 退避很长：只有立即重连入口能让它尽快重连 */
    t.max_ms = 30000;
    t.heartbeat_ms = 60000; /* 定时心跳不干扰：探测只来自入口 */
    t.heartbeat_timeout_ms = 300;
    if (!hx_open(&h, now_ws, NULL, &t, true)) goto out;
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(sk_is(&h.sk, CC_WS_STATE_WAITING), 3000);
    st_rec w = sk_last(&h.sk);
    CHECK_INT(w.state, CC_WS_STATE_WAITING);
    CHECK(w.delay >= 2400);
    /* 退避等待中的入口：立即重连并把计数清零——下一次握手仍失败时 attempt 从 1 重新算（退避仍是 base） */
    uint64_t t0 = cc_now_ms();
    cc_wss_reconnect_now(h.w, CC_WS_NOW_NETWORK);
    WAIT_FOR(sk_count(&h.sk, CC_WS_STATE_WAITING) >= 2, 3000);
    CHECK(cc_now_ms() - t0 < 2000);
    w = sk_last(&h.sk);
    CHECK_INT(w.state, CC_WS_STATE_WAITING);
    CHECK_INT(w.attempt, 1);
    CHECK(w.delay >= 2400 && w.delay <= 3600);
    /* 5 秒内再来一次网络变化：忽略（网络抖动不让退避失效），仍在等原来的退避 */
    int nst0 = sk_n(&h.sk, &h.sk.nst);
    cc_wss_reconnect_now(h.w, CC_WS_NOW_NETWORK);
    cc_sleep_ms(500);
    CHECK_INT(wssrv_conns(h.ws), 2);
    CHECK_INT(sk_n(&h.sk, &h.sk.nst), nst0);
    CHECK_INT(sk_last(&h.sk).state, CC_WS_STATE_WAITING);
    /* 睡眠唤醒（RESUMED）不受间隔限制：退避等待立即结束 */
    t0 = cc_now_ms();
    cc_wss_reconnect_now(h.w, CC_WS_NOW_RESUMED);
    WAIT_FOR(sk_is(&h.sk, CC_WS_STATE_READY), 3000);
    CHECK_INT(sk_last(&h.sk).state, CC_WS_STATE_READY);
    CHECK(cc_now_ms() - t0 < 2000);
    /* 就绪时网络变化：发 ping 探测；conn2 不回应 → 300 ms 后判定失效 → 退避（3 s）→ 再用入口跳过 */
    t0 = cc_now_ms();
    cc_wss_reconnect_now(h.w, CC_WS_NOW_NETWORK);
    WAIT_FOR(sk_is(&h.sk, CC_WS_STATE_WAITING), 2000);
    st_rec w2 = sk_last(&h.sk);
    CHECK_INT(w2.state, CC_WS_STATE_WAITING);
    CHECK_INT(w2.err, CC_ERR_TIMEOUT);
    CHECK_INT(w2.attempt, 1); /* 就绪过：从头计数 */
    CHECK(cc_now_ms() - t0 < 2500);
    cc_wss_reconnect_now(h.w, CC_WS_NOW_RESUMED);
    WAIT_FOR(wssrv_conns(h.ws) >= 4 && sk_is(&h.sk, CC_WS_STATE_READY), 2000);
    CHECK_INT(wssrv_conns(h.ws), 4);
    /* conn3 回应 ping：探测后保持连接 */
    cc_wss_reconnect_now(h.w, CC_WS_NOW_NETWORK);
    cc_sleep_ms(600);
    cc_mutex_lock(&g_now.mu);
    int p2 = g_now.pings2;
    cc_mutex_unlock(&g_now.mu);
    CHECK_INT(p2, 1);
    CHECK_INT(wssrv_conns(h.ws), 4);
    CHECK_INT(sk_last(&h.sk).state, CC_WS_STATE_READY);
    /* 睡眠唤醒：已连接的断开重连（立即，不退避） */
    int waits = sk_count(&h.sk, CC_WS_STATE_WAITING);
    t0 = cc_now_ms();
    cc_wss_reconnect_now(h.w, CC_WS_NOW_RESUMED);
    WAIT_FOR(wssrv_conns(h.ws) >= 5 && sk_count(&h.sk, CC_WS_STATE_READY) >= 3, 3000);
    CHECK_INT(wssrv_conns(h.ws), 5);
    CHECK(cc_now_ms() - t0 < 2500);
    CHECK_INT(sk_count(&h.sk, CC_WS_STATE_WAITING), waits);
    int pc = 0;
    for (int k = 0; k < 100 && !pc; k++) {
        cc_mutex_lock(&g_now.mu);
        pc = g_now.close2;
        cc_mutex_unlock(&g_now.mu);
        if (!pc) cc_sleep_ms(10);
    }
    CHECK_INT(pc, 1000);
    /* 重连就绪后：需要补拉 */
    cc_mutex_lock(&h.sk.mu);
    int nr = h.sk.nready, lastr = nr ? h.sk.ready[nr - 1] : -1;
    cc_mutex_unlock(&h.sk.mu);
    CHECK_INT(nr, 3);
    CHECK_INT(lastr, 1);
    CHECK_INT(sk_n(&h.sk, &h.sk.null_root), 0);
out:
    hx_close(&h);
    cc_mutex_destroy(&g_now.mu);
}

/* ---------------------------------------------------------------- 匿名扫码订阅（核心级） */

static struct {
    cc_mutex mu;
    char texts[32][256];
    int n;
    int conn1_close;
} g_qr;

static void qr_note(const char *t) {
    cc_mutex_lock(&g_qr.mu);
    if (g_qr.n < 32) snprintf(g_qr.texts[g_qr.n++], sizeof g_qr.texts[0], "%s", t);
    cc_mutex_unlock(&g_qr.mu);
}

static int qr_count(const char *needle) {
    int k = 0;
    cc_mutex_lock(&g_qr.mu);
    for (int i = 0; i < g_qr.n; i++) k += strstr(g_qr.texts[i], needle) != NULL;
    cc_mutex_unlock(&g_qr.mu);
    return k;
}

#define QR_A "01920000-0000-7000-8000-00000000000a"
#define QR_B "01920000-0000-7000-8000-00000000000b"

static void qr_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (wsc_accept(c) != 0) return;
    char buf[1024];
    if (idx == 0) {
        if (wsc_recv(c, buf, sizeof buf, 3000) != 1) return;
        qr_note(buf); /* 第一条必须是 qrsubscribe，不能有 auth */
        wsc_send_text(c, "{\"type\":\"qr_status_changed\",\"qr_id\":\"" QR_A "\",\"status\":\"scanned\",\"login_code\":null}");
        if (wsc_wait_text(c, QR_B, buf, sizeof buf, 3000) == 1) qr_note(buf);
        wsc_close(c, 1000, "");
        cc_sleep_ms(200);
        return;
    }
    for (;;) {
        int r = wsc_recv(c, buf, sizeof buf, 200);
        if (r < 0) break;
        if (r == 1) qr_note(buf);
    }
    cc_mutex_lock(&g_qr.mu);
    g_qr.conn1_close = wsc_peer_close(c);
    cc_mutex_unlock(&g_qr.mu);
}

void test_ws_session_qr_anonymous(void) {
    static evlog L;
    memset(&L, 0, sizeof L);
    memset(&g_qr, 0, sizeof g_qr);
    cc_mutex_init(&g_qr.mu);
    h_reset();
    testsrv_handler = http_fn;
    int hp = 0, wp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    wssrv *ws = wssrv_start(qr_ws, NULL, &wp);
    cc_core *c = core_open(hp, wp, NULL);
    CHECK(c != NULL);
    if (!c || !http || !ws) goto out;
    CHECK_INT(cc_ws_qr_subscribe(c, "not-a-uuid"), CC_ERR_INVALID);
    CHECK_INT(cc_ws_qr_subscribe(c, NULL), CC_ERR_INVALID);
    CHECK_INT(cc_ws_qr_subscribe(c, "01920000-0000-7000-8000-00000000000g"), CC_ERR_INVALID);
    CHECK_INT(wssrv_conns(ws), 0);
    CHECK_INT(cc_ws_qr_subscribe(c, QR_A), 0);
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_WS_EVENT, CC_WSE_QR_STATUS_CHANGED, 0) >= 0, 5000);
    int i = ev_find(&L, CC_EV_WS_EVENT, CC_WSE_QR_STATUS_CHANGED, 0);
    CHECK(i >= 0);
    if (i >= 0) {
        CHECK_INT(L.ev[i].req, CC_WS_QR);
        CHECK(strstr(L.ev[i].payload, "scanned") != NULL);
    }
    CHECK_INT(qr_count("{\"type\":\"qrsubscribe\",\"qr_id\":\"" QR_A "\"}"), 1);
    CHECK_INT(qr_count("auth"), 0);
    /* 换订阅：已就绪时立即发送；服务端随后 1000 关闭 → 退避重连（默认 1 s ±20%）→ 重发当前订阅 */
    CHECK_INT(cc_ws_qr_subscribe(c, QR_B), 0);
    PUMP_UNTIL(c, &L, qr_count(QR_B) >= 2, 5000);
    CHECK_INT(qr_count(QR_B), 2);
    CHECK_INT(wssrv_conns(ws), 2);
    int iw = ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_WAITING, 0);
    CHECK(iw >= 0 && L.ev[iw].req == CC_WS_QR);
    int ir = ev_find(&L, CC_EV_WS_RESYNC, 1, 0);
    CHECK(ir >= 0 && L.ev[ir].req == CC_WS_QR);
    cc_ws_status st;
    cc_ws_status_get(c, CC_WS_QR, &st);
    CHECK_INT(st.state, CC_WS_STATE_READY);
    cc_ws_status_get(c, CC_WS_SESSION, &st);
    CHECK_INT(st.state, CC_WS_STATE_STOPPED); /* 登录通道没动 */
    cc_ws_qr_stop(c);
    cc_ws_status_get(c, CC_WS_QR, &st);
    CHECK_INT(st.state, CC_WS_STATE_STOPPED);
    CHECK_INT(st.stop_reason, CC_WS_STOP_REQUESTED);
    int pc = 0;
    for (int k = 0; k < 200 && !pc; k++) {
        cc_mutex_lock(&g_qr.mu);
        pc = g_qr.conn1_close;
        cc_mutex_unlock(&g_qr.mu);
        if (!pc) cc_sleep_ms(10);
    }
    CHECK_INT(pc, 1000);
out:
    cc_core_destroy(c);
    wssrv_stop(ws);
    testsrv_stop(http, NULL);
    cc_mutex_destroy(&g_qr.mu);
}

/* 订阅凭据：qrsubscribe 帧带 subscribe_secret；换订阅（不带 secret）后旧 secret 不会带到新订阅，重连也不重发旧值 */
#define QRS_SECRET "S3cr3t-Value_abc.def"
static void qrs_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (wsc_accept(c) != 0) return;
    char buf[1024];
    if (idx == 0) {
        if (wsc_recv(c, buf, sizeof buf, 3000) != 1) return;
        qr_note(buf);
        if (wsc_wait_text(c, QR_B, buf, sizeof buf, 3000) == 1) qr_note(buf);
        wsc_close(c, 1000, "");
        cc_sleep_ms(200);
        return;
    }
    for (;;) {
        int r = wsc_recv(c, buf, sizeof buf, 200);
        if (r < 0) break;
        if (r == 1) qr_note(buf);
    }
}

void test_ws_session_qr_secret(void) {
    memset(&g_qr, 0, sizeof g_qr);
    cc_mutex_init(&g_qr.mu);
    cc_wss_timing t;
    fast_timing(&t);
    hx h;
    if (!hx_open(&h, qrs_ws, NULL, &t, false)) goto out;
    CHECK_INT(cc_wss_set_qr_secret(h.w, QR_A, QRS_SECRET), 0);
    WAIT_FOR(qr_count("subscribe_secret") >= 1, 5000);
    CHECK_INT(qr_count("{\"type\":\"qrsubscribe\",\"qr_id\":\"" QR_A "\",\"subscribe_secret\":\"" QRS_SECRET "\"}"), 1);
    /* 换成不带 secret 的订阅（兼容旧服务端）：帧里没有 subscribe_secret，旧值不残留 */
    CHECK_INT(cc_wss_set_qr_secret(h.w, QR_B, NULL), 0);
    WAIT_FOR(qr_count(QR_B) >= 2, 5000); /* 立即发送一次 + 服务端关闭后重连重发一次 */
    CHECK_INT(qr_count("{\"type\":\"qrsubscribe\",\"qr_id\":\"" QR_B "\"}"), 2);
    CHECK_INT(qr_count(QRS_SECRET), 1);
    CHECK_INT(cc_wss_set_qr_secret(h.w, QR_A, "bad\"secret\\x"), 0); /* 转义 */
    WAIT_FOR(qr_count("bad\\\"secret\\\\x") >= 1, 5000);
    CHECK_INT(qr_count("\"subscribe_secret\":\"bad\\\"secret\\\\x\""), 1);
    char longs[200];
    memset(longs, 'a', sizeof longs - 1);
    longs[sizeof longs - 1] = 0;
    CHECK_INT(cc_wss_set_qr_secret(h.w, QR_A, longs), CC_ERR_INVALID);
out:
    hx_close(&h);
    cc_mutex_destroy(&g_qr.mu);
}

/* ---------------------------------------------------------------- 核心级：刷新被拒、代理切换、退出时握手中 */

static void ended_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (idx == 0) { /* 正常就绪，等测试切代理 */
        if (srv_authed(c, idx, "u1")) srv_hold(c, true);
        return;
    }
    if (idx == 1) { /* 代理切换后的重连 */
        if (srv_authed(c, idx, "u1")) {
            cc_sleep_ms(100);
            wsc_close(c, 1000, "");
            cc_sleep_ms(200);
        }
        return;
    }
    if (idx == 2) {
        wsc_reject(c, 401); /* 握手 401 → 刷新被拒 → 会话结束 */
        return;
    }
    if (srv_authed(c, idx, "u1")) srv_hold(c, true); /* 重新登录之后 */
}

void test_ws_session_core_ended(void) {
    static evlog L;
    memset(&L, 0, sizeof L);
    h_reset();
    testsrv_handler = http_fn;
    int hp = 0, wp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    wssrv *ws = wssrv_start(ended_ws, NULL, &wp);
    cc_core *c = core_open(hp, wp, NULL);
    CHECK(c != NULL);
    if (!c || !http || !ws) goto out;
    CHECK(core_login(c, &L));
    CHECK_INT(cc_ws_start(c), 0);
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, 0) >= 0, 5000);
    CHECK(ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, 0) >= 0);
    /* 切换代理（跟随系统 → 直连）：已建立的连接断开重连 */
    cc_app_prefs p;
    cc_prefs_get(c, &p);
    p.proxy_mode = CC_PROXY_MODE_DIRECT;
    CHECK_INT(cc_prefs_set(c, &p), 0);
    int at = L.n;
    PUMP_UNTIL(c, &L, wssrv_conns(ws) >= 2 && ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, at) >= 0, 5000);
    CHECK_INT(wssrv_conns(ws), 2);
    CHECK(ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, at) >= 0);
    /* conn1 正常关闭 → 退避后 conn2 握手 401 → 刷新被拒（401）→ 会话结束 + WS 停止 */
    h_set(&g_h.refresh_status, 401);
    at = L.n;
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_SESSION_ENDED, -1, at) >= 0, 8000);
    int ie = ev_find(&L, CC_EV_SESSION_ENDED, -1, at);
    CHECK(ie >= 0);
    if (ie >= 0) CHECK_INT(L.ev[ie].code, CC_SESSION_REVOKED);
    int is = ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_STOPPED, at);
    CHECK(is >= 0 && is < ie); /* 先停 WS，再推会话结束 */
    if (is >= 0) CHECK(strstr(L.ev[is].payload, "\"stop\":3") != NULL);
    cc_ws_status st;
    cc_ws_status_get(c, CC_WS_SESSION, &st);
    CHECK_INT(st.state, CC_WS_STATE_STOPPED);
    CHECK_INT(st.stop_reason, CC_WS_STOP_SESSION);
    cc_session_info si;
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    CHECK_INT(cc_ws_start(c), CC_ERR_INVALID);
    cc_sleep_ms(300);
    CHECK_INT(wssrv_conns(ws), 3);
    CHECK_INT(h_get(&g_h.refreshes), 1);
    /* 重新登录后再开始；再登录一次（换了会话）：旧会话的连接停止（原因 3），不拿旧令牌继续收推送 */
    h_set(&g_h.refresh_status, 0);
    CHECK(core_login(c, &L));
    CHECK_INT(cc_ws_start(c), 0);
    at = L.n;
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, at) >= 0, 5000);
    CHECK(ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, at) >= 0);
    at = L.n;
    CHECK(core_login(c, &L));
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_STOPPED, at) >= 0, 3000);
    is = ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_STOPPED, at);
    CHECK(is >= 0);
    if (is >= 0) CHECK(strstr(L.ev[is].payload, "\"stop\":3") != NULL);
    cc_sleep_ms(300);
    CHECK_INT(wssrv_conns(ws), 4);
out:
    cc_core_destroy(c);
    wssrv_stop(ws);
    testsrv_stop(http, NULL);
}

void test_ws_session_destroy_inflight(void) {
    static evlog L;
    memset(&L, 0, sizeof L);
    h_reset();
    testsrv_handler = http_fn;
    int hp = 0, sp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    testsrv *silent = testsrv_start(SRV_SILENT, &sp); /* 接受连接后什么都不回：握手一直挂着 */
    cc_core *c = core_open(hp, sp, NULL);
    CHECK(c != NULL);
    if (c && http && silent) {
        CHECK(core_login(c, &L));
        CHECK_INT(cc_ws_start(c), 0);
        WAIT_FOR(testsrv_requests(silent) >= 1, 3000);
        cc_sleep_ms(100);
        cc_ws_stop(c); /* 握手中停止：立即报告已停止，不阻塞 */
        cc_ws_status st;
        cc_ws_status_get(c, CC_WS_SESSION, &st);
        CHECK_INT(st.state, CC_WS_STATE_STOPPED);
        CHECK_INT(cc_ws_start(c), 0); /* 立即重新开始：旧握手返回后由新一轮接手 */
        uint64_t t0 = cc_now_ms();
        cc_core_destroy(c); /* 握手还挂着：核心退出放弃网络，会话线程很快结束 */
        c = NULL;
        CHECK(cc_now_ms() - t0 < 3000);
    }
    cc_core_destroy(c);
    testsrv_stop(silent, NULL);
    testsrv_stop(http, NULL);
}

/* ================================================================ T076 复核修复的用例 */

/* 鉴权：不核对令牌，直接回 authed（令牌版本在这些用例里无关紧要） */
static bool srv_authed_any(wsconn *c, int idx) {
    if (wsc_accept(c) != 0 || srv_auth_token(c) < 0) return false;
    char m[160];
    snprintf(m, sizeof m, "{\"type\":\"authed\",\"user_id\":\"u1\",\"conn_id\":\"conn_%d\"}", idx);
    return wsc_send_text(c, m) == 0;
}

static char g_rdir[1024];

static const char *review_dir(void) {
#ifdef _WIN32
    snprintf(g_rdir, sizeof g_rdir, "%s\\..\\ws-review-db", t_fixtures_dir);
#else
    snprintf(g_rdir, sizeof g_rdir, "%s/../ws-review-db", t_fixtures_dir);
#endif
    cc_path_remove_tree(g_rdir);
    CHECK_INT(cc_path_mkdirs(g_rdir), 0);
    return g_rdir;
}

/* 账号 u1 的本地数据：草稿与会话各一条（登录前写好） */
static void seed_u1(void) {
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_rdir, "u1", &db), 0);
    if (!db) return;
    CHECK_INT(cc_db_draft_set(db, "r1", "hola", NULL), 0);
    cc_db_chat_in in[1] = { { "r1", "{\"room_id\":\"r1\"}" } };
    CHECK_INT(cc_db_chats_replace(db, in, 1, 1, NULL), 0);
    cc_db_close(db);
}

/* 读 u1 的本地数据：草稿数与会话数（账号目录被占用时返回 false） */
static bool read_u1(size_t *drafts, size_t *chats) {
    cc_db *db = NULL;
    if (cc_db_open(g_rdir, "u1", &db) != 0 || !db) return false;
    *drafts = cc_db_drafts_count(db);
    cc_db_chat *rows = NULL;
    size_t n = 0;
    cc_db_chats_load(db, &rows, &n, NULL);
    cc_db_chats_free(rows, n);
    *chats = n;
    cc_db_close(db);
    return true;
}

static cc_core *core_open_dir(int http_port, int ws_port, const char *dir) {
    char base[64], url[96];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", http_port);
    snprintf(url, sizeof url, "ws://127.0.0.1:%d/ws", ws_port);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = url;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.build_number = 131;
    cfg.ui_language = "es";
    cfg.data_dir = dir;
    return cc_core_create(&cfg);
}

static int ev_count(const evlog *L, uint32_t kind, int from) {
    int n = 0;
    for (int i = from; i < L->n; i++) n += L->ev[i].kind == kind;
    return n;
}

static bool ev_req_done(const evlog *L, cc_req req) {
    for (int i = 0; i < L->n; i++)
        if (L->ev[i].req == req && (L->ev[i].kind == CC_EV_DONE || L->ev[i].kind == CC_EV_FAILED)) return true;
    return false;
}

/* 偶数连接正常鉴权并保持；奇数连接握手 401（配合刷新被拒 → 会话结束） */
static void alt401_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (idx % 2 == 1) {
        wsc_reject(c, 401);
        return;
    }
    if (srv_authed_any(c, idx)) srv_hold(c, true);
}

/* M1：WS 线程发起的刷新被拒 → 会话结束的收尾（关库：删草稿、保留缓存）在后台线程执行；
 * 迟到的会话结束（之后已排着新的登录）被丢弃：不关新账号的库、不推过期事件、新会话的 WS 照常 */
void test_ws_review_session_end_db(void) {
    static evlog L;
    memset(&L, 0, sizeof L);
    h_reset();
    testsrv_handler = http_fn;
    review_dir();
    seed_u1();
    int hp = 0, wp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    wssrv *ws = wssrv_start(alt401_ws, NULL, &wp);
    cc_core *c = core_open_dir(hp, wp, g_rdir);
    CHECK(c != NULL);
    if (!c || !http || !ws) goto out;
    CHECK(core_login(c, &L));
    cc_user_prefs up;
    CHECK_INT(cc_user_prefs_get(c, &up), 0); /* 库已打开 */
    CHECK_INT(cc_ws_start(c), 0);
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, 0) >= 0, 5000);
    CHECK(ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, 0) >= 0);

    /* 1. conn1 握手 401 → WS 线程刷新 → 被拒（401）→ 会话结束 */
    h_set(&g_h.refresh_status, 401);
    int at = L.n;
    cc_ws_reconnect_now(c, CC_WS_NOW_RESUMED);
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_SESSION_ENDED, -1, at) >= 0, 5000);
    int ie = ev_find(&L, CC_EV_SESSION_ENDED, -1, at);
    int is = ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_STOPPED, at);
    CHECK(ie >= 0);
    CHECK(is >= 0 && is < ie);
    if (ie >= 0) CHECK_INT(L.ev[ie].code, CC_SESSION_REVOKED);
    CHECK_INT(cc_user_prefs_get(c, &up), CC_ERR_CLOSED); /* 库已关 */
    size_t drafts = 9, chats = 9;
    CHECK(read_u1(&drafts, &chats));
    CHECK_INT(drafts, 0); /* 被动结束：删草稿 */
    CHECK_INT(chats, 1);  /* 保留会话缓存 */

    /* 2. 重新登录（conn2 正常）；后台线程忙着时排一个登录，再让 WS 刷新被拒：会话结束排在登录之后，迟到而被丢弃 */
    h_set(&g_h.refresh_status, 0);
    {
        cc_db *db = NULL; /* 新会话要保留的草稿 */
        CHECK_INT(cc_db_open(g_rdir, "u1", &db), 0);
        if (db) CHECK_INT(cc_db_draft_set(db, "r2", "keep", NULL), 0);
        cc_db_close(db);
    }
    CHECK(core_login(c, &L));
    CHECK_INT(cc_ws_start(c), 0);
    at = L.n;
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, at) >= 0, 5000);
    CHECK(ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, at) >= 0);
    h_set(&g_h.slow_ms, 1500);
    at = L.n;
    cc_req slow = cc_diag_api_get(c, "/slow", NULL);
    cc_req login = cc_auth_login(c, "alice", "pw");
    CHECK(slow && login);
    h_set(&g_h.refresh_status, 401);
    int ref0 = h_get(&g_h.refreshes);
    cc_ws_reconnect_now(c, CC_WS_NOW_RESUMED); /* conn3 握手 401 → 刷新被拒 */
    cc_session_info si;
    uint64_t end = cc_now_ms() + 1200;
    do {
        cc_session_get(c, &si);
        if (!si.logged_in) break;
        cc_sleep_ms(5);
    } while (cc_now_ms() < end);
    CHECK(!si.logged_in);                      /* 会话已在 WS 线程上结束 */
    CHECK_INT(h_get(&g_h.refreshes), ref0 + 1);
    pump(c, &L);
    CHECK(!ev_req_done(&L, slow));             /* 后台线程还忙着：会话结束的收尾排在登录之后 */
    h_set(&g_h.refresh_status, 0);
    PUMP_UNTIL(c, &L, ev_req_done(&L, login), 6000);
    CHECK(ev_req_done(&L, login));
    PUMP_UNTIL(c, &L, false, 300);
    CHECK_INT(ev_count(&L, CC_EV_SESSION_ENDED, at), 0); /* 过期的会话结束不推 */
    cc_session_get(c, &si);
    CHECK(si.logged_in);
    CHECK_INT(cc_user_prefs_get(c, &up), 0); /* 新登录的库没有被关 */
    int at2 = L.n;
    CHECK_INT(cc_ws_start(c), 0); /* 新会话的 WS 照常 */
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, at2) >= 0, 5000);
    CHECK(ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, at2) >= 0);
    PUMP_UNTIL(c, &L, false, 300);
    cc_ws_status st;
    cc_ws_status_get(c, CC_WS_SESSION, &st);
    CHECK_INT(st.state, CC_WS_STATE_READY);

    /* 3. WS 线程的刷新还在途（回应 1.5 s 后才到、会被拒）时，后台线程完成新登录：被拒的结果属于旧会话，丢弃 */
    h_set(&g_h.refresh_status, 401);
    h_set(&g_h.refresh_delay_ms, 1500);
    ref0 = h_get(&g_h.refreshes);
    at = L.n;
    cc_ws_reconnect_now(c, CC_WS_NOW_RESUMED); /* conn5 握手 401 → 刷新（慢） */
    WAIT_FOR(h_get(&g_h.refreshes) > ref0, 3000);
    CHECK_INT(h_get(&g_h.refreshes), ref0 + 1);
    CHECK(core_login(c, &L)); /* 刷新回应到达之前完成 */
    PUMP_UNTIL(c, &L, false, 1800);
    h_set(&g_h.refresh_status, 0);
    h_set(&g_h.refresh_delay_ms, 0);
    CHECK_INT(ev_count(&L, CC_EV_SESSION_ENDED, at), 0);
    cc_session_get(c, &si);
    CHECK(si.logged_in);
    CHECK_INT(cc_user_prefs_get(c, &up), 0);
    CHECK_INT(cc_chat_state_set(c, "r2", "{\"k\":1}"), 0); /* 新会话的库可写 */
    at2 = L.n;
    CHECK_INT(cc_ws_start(c), 0);
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, at2) >= 0, 5000);
    CHECK(ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, at2) >= 0);
    cc_core_destroy(c); /* 关库（不清理）后核对：新会话的草稿还在 */
    c = NULL;
    drafts = chats = 9;
    CHECK(read_u1(&drafts, &chats));
    CHECK_INT(drafts, 1);
    CHECK_INT(chats, 1);
out:
    cc_core_destroy(c);
    wssrv_stop(ws);
    testsrv_stop(http, NULL);
}

/* M1：手动退出排着时 WS 线程的刷新被拒：退出照常做手动清理（删缓存与草稿），那次会话结束被退出取代 */
void test_ws_review_logout_race(void) {
    static evlog L;
    memset(&L, 0, sizeof L);
    h_reset();
    testsrv_handler = http_fn;
    review_dir();
    seed_u1();
    int hp = 0, wp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    wssrv *ws = wssrv_start(alt401_ws, NULL, &wp);
    cc_core *c = core_open_dir(hp, wp, g_rdir);
    CHECK(c != NULL);
    if (!c || !http || !ws) goto out;
    CHECK(core_login(c, &L));
    CHECK_INT(cc_ws_start(c), 0);
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, 0) >= 0, 5000);
    CHECK(ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, 0) >= 0);
    h_set(&g_h.slow_ms, 1500);
    int at = L.n;
    cc_req slow = cc_diag_api_get(c, "/slow", NULL);
    cc_req out_req = cc_auth_logout(c);
    CHECK(slow && out_req);
    int rf0 = h_get(&g_h.refreshes);
    h_set(&g_h.refresh_status, 401);
    cc_ws_reconnect_now(c, CC_WS_NOW_RESUMED); /* conn1 握手 401 → WS 线程刷新被拒 */
    uint64_t end = cc_now_ms() + 1200;
    while (h_get(&g_h.refreshes) == rf0 && cc_now_ms() < end) cc_sleep_ms(5);
    CHECK(h_get(&g_h.refreshes) > rf0);
    cc_sleep_ms(50); /* 让刷新的回应落地 */
    /* 退出调用那一刻起就算手动退出：刷新被拒只标记失效、不清会话（不报被动结束），清理交给排着的退出 */
    cc_session_info si;
    cc_session_get(c, &si);
    CHECK(si.logged_in);
    pump(c, &L);
    CHECK(!ev_req_done(&L, slow)); /* 退出还排在后面：会话结束的收尾在它之后 */
    PUMP_UNTIL(c, &L, ev_req_done(&L, out_req), 8000);
    CHECK(ev_req_done(&L, out_req));
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    PUMP_UNTIL(c, &L, false, 300);
    CHECK_INT(ev_count(&L, CC_EV_SESSION_ENDED, at), 0); /* 被退出取代 */
    size_t drafts = 9, chats = 9;
    CHECK(read_u1(&drafts, &chats));
    CHECK_INT(drafts, 0);
    CHECK_INT(chats, 0); /* 手动退出的缓存清理没有丢 */
out:
    cc_core_destroy(c);
    wssrv_stop(ws);
    testsrv_stop(http, NULL);
}

/* ---------------------------------------------------------------- M2：发起者被取消 */

static void cancel_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (idx == 0) {
        wsc_reject(c, 401); /* 触发刷新（刷新回应很慢） */
        return;
    }
    if (srv_authed_any(c, idx)) srv_hold(c, true);
}

typedef struct {
    cc_auth *a;
    uint64_t sess, gen;
    cc_net_cancel *cancel;
    int rc;
    bool did;
    uint64_t ms;
} rec_arg;

static void rec_thread(void *p) {
    rec_arg *r = (rec_arg *)p;
    uint64_t t0 = cc_now_ms();
    r->rc = cc_auth_recover_token(r->a, r->sess, r->gen, 0, r->cancel, &r->did);
    r->ms = cc_now_ms() - t0;
}

void test_ws_review_refresh_cancel(void) {
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    if (!hx_open(&h, cancel_ws, NULL, &t, true)) goto out;
    h_set(&g_h.refresh_delay_ms, 3000);
    /* WS 线程是刷新发起者：stop 打断刷新请求，立即重新开始不被拖延 */
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(h_get(&g_h.refreshes) >= 1, 3000);
    CHECK_INT(h_get(&g_h.refreshes), 1);
    cc_sleep_ms(100);
    uint64_t t0 = cc_now_ms();
    cc_wss_stop(h.w, CC_WS_STOP_REQUESTED);
    CHECK(cc_now_ms() - t0 < 500);
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(sk_is(&h.sk, CC_WS_STATE_READY), 5000);
    uint64_t dt = cc_now_ms() - t0;
    CHECK_INT(sk_last(&h.sk).state, CC_WS_STATE_READY);
    CHECK(dt < 1500); /* 刷新回应要 3 s：没被打断就要等满 */
    cc_wss_stop(h.w, CC_WS_STOP_REQUESTED);

    /* 等待者不采信被发起者取消的那一轮：自己重新发起 */
    h_set(&g_h.refresh_delay_ms, 1000);
    char *tok = NULL;
    rec_arg A, B;
    memset(&A, 0, sizeof A);
    memset(&B, 0, sizeof B);
    A.a = B.a = h.auth;
    CHECK(cc_auth_token_snapshot(h.auth, &tok, &A.sess, &A.gen, NULL));
    free(tok);
    B.sess = A.sess;
    B.gen = A.gen;
    A.cancel = cc_net_cancel_new();
    int ref0 = h_get(&g_h.refreshes);
    cc_thread ta, tb;
    CHECK_INT(cc_thread_start(&ta, rec_thread, &A), 0);
    WAIT_FOR(h_get(&g_h.refreshes) >= ref0 + 1, 3000);
    CHECK_INT(cc_thread_start(&tb, rec_thread, &B), 0);
    cc_sleep_ms(150); /* B 在等 A 那一轮 */
    cc_net_cancel_fire(A.cancel);
    cc_thread_join(&ta);
    cc_thread_join(&tb);
    CHECK_INT(A.rc, 2);       /* 被取消：暂时失败 */
    CHECK(A.ms < 900);        /* 没等满 1 s 的刷新回应 */
    CHECK_INT(B.rc, 0);       /* 自己重新刷新并成功 */
    CHECK(B.did);
    CHECK_INT(h_get(&g_h.refreshes), ref0 + 2);
    cc_net_cancel_free(A.cancel);
out:
    hx_close(&h);
}

/* M2（核心级）：WS 刷新进行中退出 → 马上重新登录并开始，WS 不被拖延 */
void test_ws_review_relogin_fast(void) {
    static evlog L;
    memset(&L, 0, sizeof L);
    h_reset();
    testsrv_handler = http_fn;
    int hp = 0, wp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    wssrv *ws = wssrv_start(alt401_ws, NULL, &wp);
    cc_core *c = core_open(hp, wp, NULL);
    CHECK(c != NULL);
    if (!c || !http || !ws) goto out;
    CHECK(core_login(c, &L));
    CHECK_INT(cc_ws_start(c), 0);
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, 0) >= 0, 5000);
    h_set(&g_h.refresh_delay_ms, 4000);
    cc_ws_reconnect_now(c, CC_WS_NOW_RESUMED); /* conn1 握手 401 → 刷新（很慢） */
    WAIT_FOR(h_get(&g_h.refreshes) >= 1, 3000);
    CHECK_INT(h_get(&g_h.refreshes), 1);
    uint64_t t0 = cc_now_ms();
    int at = L.n;
    cc_req lo = cc_auth_logout(c);
    PUMP_UNTIL(c, &L, ev_req_done(&L, lo), 6000);
    CHECK(ev_req_done(&L, lo));
    CHECK(core_login(c, &L));
    CHECK_INT(cc_ws_start(c), 0);
    int at2 = L.n;
    PUMP_UNTIL(c, &L, ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, at2) >= 0, 6000);
    CHECK(ev_find(&L, CC_EV_WS_STATE, CC_WS_STATE_READY, at2) >= 0);
    CHECK(cc_now_ms() - t0 < 2500); /* 刷新回应要 4 s */
    CHECK_INT(ev_count(&L, CC_EV_SESSION_ENDED, at), 0);
out:
    cc_core_destroy(c);
    wssrv_stop(ws);
    testsrv_stop(http, NULL);
}

/* ---------------------------------------------------------------- L2：只有真的刷新过才算 */

static void flag_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)head;
    hx *h = (hx *)user;
    if (idx == 0) {
        /* 收到 auth（令牌 A1）后，别的请求先把令牌刷新成 A2；服务端随后拒绝 A1 */
        if (wsc_accept(c) != 0 || srv_auth_token(c) != 1) return;
        char *tok = NULL;
        uint64_t sess = 0, gen = 0;
        if (cc_auth_token_snapshot(h->auth, &tok, &sess, &gen, NULL))
            cc_auth_recover_token(h->auth, sess, gen, 0, NULL, NULL);
        free(tok);
        wsc_send_text(c, "{\"type\":\"error\",\"message\":\"unauthorized\"}");
        cc_sleep_ms(200);
        return;
    }
    if (idx == 1) h_set(&g_h.token_n, h_get(&g_h.token_n) + 1); /* A2 也被服务端判失效 */
    if (srv_authed(c, idx, "u1")) srv_hold(c, true);
}

void test_ws_review_refreshed_flag(void) {
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    if (!hx_open(&h, flag_ws, &h, &t, true)) goto out;
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(sk_is(&h.sk, CC_WS_STATE_READY) || sk_is(&h.sk, CC_WS_STATE_STOPPED), 6000);
    CHECK_INT(sk_last(&h.sk).state, CC_WS_STATE_READY); /* 第一次被拒时令牌已被别人换过：不算刷新过，第二次被拒照常刷新 */
    CHECK_INT(wssrv_conns(h.ws), 3);
    CHECK_INT(h_get(&g_h.refreshes), 2); /* 别的请求 1 次 + WS 1 次 */
    CHECK_INT(sk_count(&h.sk, CC_WS_STATE_STOPPED), 0);
out:
    hx_close(&h);
}

/* ---------------------------------------------------------------- L4：1008 只采用紧挨着的 error */

static void stale1008_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (!srv_authed_any(c, idx)) return;
    wsc_send_text(c, "{\"type\":\"error\",\"message\":\"rate limited\"}");
    cc_sleep_ms(2400);
    wsc_close(c, 1008, "policy");
    cc_sleep_ms(200);
}

void test_ws_review_policy_msg(void) {
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    if (!hx_open(&h, stale1008_ws, NULL, &t, true)) goto out;
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(sk_is(&h.sk, CC_WS_STATE_STOPPED), 6000);
    st_rec r = sk_last(&h.sk);
    CHECK_INT(r.state, CC_WS_STATE_STOPPED);
    CHECK_INT(r.stop, CC_WS_STOP_POLICY);
    CHECK(strstr(r.msg, "rate limited") == NULL); /* 2.4 s 前的 error 不是这次关闭的原因 */
    CHECK(strstr(r.msg, "1008") != NULL);
out:
    hx_close(&h);
}

/* ---------------------------------------------------------------- 测试缺口：authed 超时、握手中 RESUMED、1001、
 * 就绪前 1012、超大消息、发送失败、presence 拒绝的判断收窄 */

static void gaps_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    char big[100 * 1024 + 64];
    switch (idx) {
    case 0: /* 收了 auth 不回 */
        wsc_accept(c);
        srv_auth_token(c);
        srv_hold(c, false);
        break;
    case 1: /* 第一次连接、就绪前 1012：不立即重连 */
        wsc_accept(c);
        srv_auth_token(c);
        wsc_close(c, 1012, "restart");
        cc_sleep_ms(200);
        break;
    case 2: /* 就绪后 1001：立即重连 */
        if (srv_authed_any(c, idx)) {
            cc_sleep_ms(100);
            wsc_close(c, 1001, "going away");
            cc_sleep_ms(200);
        }
        break;
    case 4: /* 握手慢：测试在握手中调用 RESUMED */
        cc_sleep_ms(500);
        if (srv_authed_any(c, idx)) srv_hold(c, true);
        break;
    case 6: /* 超过上限的消息 */
        if (srv_authed_any(c, idx)) {
            memset(big, 'x', sizeof big);
            memcpy(big, "{\"type\":\"message\",\"x\":\"", 23);
            memcpy(big + sizeof big - 3, "\"}", 3);
            wsc_send_text(c, big);
            srv_hold(c, true);
        }
        break;
    case 8: /* presence 的拒绝判断收窄 */
        if (srv_authed_any(c, idx)) {
            wsc_send_text(c, "{\"type\":\"error\",\"message\":\"presence service degraded\"}"); /* 普通 error：分发 */
            wsc_send_text(c, "{\"type\":\"error\",\"message\":\"unknown presence state: idle\"}"); /* 拒绝：不分发 */
            srv_hold(c, true);
        }
        break;
    default:
        if (srv_authed_any(c, idx)) srv_hold(c, true);
        break;
    }
}

static int sk_errors(sink *k, const char *needle) {
    int n = 0;
    cc_mutex_lock(&k->mu);
    for (int i = 0; i < k->nev; i++) n += k->kinds[i] == CC_WSE_ERROR && (!needle || strstr(k->texts[i], needle));
    cc_mutex_unlock(&k->mu);
    return n;
}

void test_ws_review_gaps(void) {
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    t.base_ms = 2000; /* 退避长：每一步结束后由测试停止或用 RESUMED 跳过，连接序号不会被退避后的重连抢走 */
    t.max_ms = 30000;
    t.auth_timeout_ms = 300;
    t.max_message_bytes = 64 * 1024;
    if (!hx_open(&h, gaps_ws, NULL, &t, true)) goto out;
    st_rec r;
    /* conn0：authed 超时 */
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(sk_count(&h.sk, CC_WS_STATE_WAITING) >= 1, 3000);
    CHECK(sk_nth(&h.sk, CC_WS_STATE_WAITING, 0, &r));
    CHECK_INT(r.err, CC_ERR_TIMEOUT);
    CHECK(strstr(r.msg, "authed") != NULL);
    cc_wss_stop(h.w, CC_WS_STOP_REQUESTED);
    /* conn1：第一次连接、就绪前 1012 → 退避（不立即） */
    WAIT_FOR(wssrv_conns(h.ws) >= 1, 1000);
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(sk_count(&h.sk, CC_WS_STATE_WAITING) >= 2, 3000);
    CHECK(sk_nth(&h.sk, CC_WS_STATE_WAITING, 1, &r));
    CHECK_INT(r.attempt, 1);
    CHECK(r.delay >= 1600 && r.delay <= 2400);
    cc_wss_stop(h.w, CC_WS_STOP_REQUESTED);
    /* conn2：就绪后 1001 → 立即重连到 conn3 */
    WAIT_FOR(wssrv_conns(h.ws) >= 2, 1000);
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(wssrv_conns(h.ws) >= 4 && sk_is(&h.sk, CC_WS_STATE_READY) && sk_count(&h.sk, CC_WS_STATE_READY) >= 2, 4000);
    CHECK(sk_nth(&h.sk, CC_WS_STATE_WAITING, 2, &r));
    CHECK_INT(r.close, 1001);
    CHECK_INT(r.delay, 0);
    cc_wss_stop(h.w, CC_WS_STOP_REQUESTED);
    /* conn4：握手中 RESUMED → 握手完成后断开重连（conn5），不经退避 */
    int waits = sk_count(&h.sk, CC_WS_STATE_WAITING);
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(wssrv_conns(h.ws) >= 5, 2000);
    cc_wss_reconnect_now(h.w, CC_WS_NOW_RESUMED);
    WAIT_FOR(wssrv_conns(h.ws) >= 6 && sk_is(&h.sk, CC_WS_STATE_READY), 4000);
    CHECK_INT(wssrv_conns(h.ws), 6);
    CHECK_INT(sk_last(&h.sk).state, CC_WS_STATE_READY);
    CHECK_INT(sk_count(&h.sk, CC_WS_STATE_WAITING), waits);
    cc_wss_stop(h.w, CC_WS_STOP_REQUESTED);
    /* conn6：超大消息（100 KB > 64 KB）→ 退避；RESUMED 跳过等待，重连到 conn7 */
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(sk_count(&h.sk, CC_WS_STATE_WAITING) > waits, 4000);
    CHECK(sk_nth(&h.sk, CC_WS_STATE_WAITING, waits, &r));
#ifdef __APPLE__
    CHECK(r.err < 0 && r.err != CC_ERR_TIMEOUT); /* NSURLSession 超限时报的错误码不固定（实测 CC_ERR_NETWORK） */
    printf("  超大消息：err=%d %s\n", r.err, r.msg);
#else
    CHECK_INT(r.err, CC_ERR_TOO_BIG);
#endif
    CHECK(r.delay >= 1600 && r.delay <= 2400);
    cc_wss_reconnect_now(h.w, CC_WS_NOW_RESUMED);
    WAIT_FOR(wssrv_conns(h.ws) >= 8 && sk_is(&h.sk, CC_WS_STATE_READY), 4000);
    CHECK_INT(wssrv_conns(h.ws), 8);
    /* conn7 就绪后发送失败（ping）→ 退避重连到 conn8 */
    cc_wss_debug_fail_sends(h.w, 1);
    cc_wss_reconnect_now(h.w, CC_WS_NOW_NETWORK);
    WAIT_FOR(sk_count(&h.sk, CC_WS_STATE_WAITING) > waits + 1, 3000);
    CHECK(sk_nth(&h.sk, CC_WS_STATE_WAITING, waits + 1, &r));
    CHECK_INT(r.err, CC_ERR_NETWORK);
    CHECK(strstr(r.msg, "发送失败") != NULL);
    cc_wss_reconnect_now(h.w, CC_WS_NOW_RESUMED);
    WAIT_FOR(wssrv_conns(h.ws) >= 9 && sk_is(&h.sk, CC_WS_STATE_READY), 4000);
    CHECK_INT(wssrv_conns(h.ws), 9);
    /* conn8：普通 error 里提到 presence 照常分发；真正的拒绝不分发 */
    WAIT_FOR(sk_errors(&h.sk, NULL) >= 1, 2000);
    cc_sleep_ms(200);
    CHECK_INT(sk_errors(&h.sk, "degraded"), 1);
    CHECK_INT(sk_errors(&h.sk, NULL), 1);
out:
    hx_close(&h);
}

/* ---------------------------------------------------------------- L8：事件队列上限 */

static struct {
    cc_mutex mu;
    int go2;
} g_cap;

static void cap_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (!srv_authed_any(c, idx)) return;
    char m[96];
    for (int i = 0; i < CC_WS_EVENT_QUEUE_MAX + 200; i++) {
        snprintf(m, sizeof m, "{\"type\":\"message\",\"room_id\":\"r\",\"seq\":%d}", i);
        wsc_send_text(c, m);
    }
    char buf[256];
    for (;;) {
        int r = wsc_recv(c, buf, sizeof buf, 100);
        if (r < 0) return;
        cc_mutex_lock(&g_cap.mu);
        int go = g_cap.go2;
        if (go == 1) g_cap.go2 = 2;
        cc_mutex_unlock(&g_cap.mu);
        if (go == 1)
            for (int i = 0; i < 10; i++) wsc_send_text(c, "{\"type\":\"message\",\"room_id\":\"r\",\"seq\":-1}");
    }
}

void test_ws_review_event_cap(void) {
    static evlog L;
    memset(&L, 0, sizeof L);
    memset(&g_cap, 0, sizeof g_cap);
    cc_mutex_init(&g_cap.mu);
    h_reset();
    testsrv_handler = http_fn;
    int hp = 0, wp = 0;
    testsrv *http = testsrv_start(SRV_HTTP_FN, &hp);
    wssrv *ws = wssrv_start(cap_ws, NULL, &wp);
    cc_core *c = core_open(hp, wp, NULL);
    CHECK(c != NULL);
    if (!c || !http || !ws) goto out;
    CHECK(core_login(c, &L));
    CHECK_INT(cc_ws_start(c), 0);
    /* 界面不取事件：等会话线程把全部推送分发完 */
    cc_ws_status st;
    uint64_t end = cc_now_ms() + 8000;
    do {
        cc_ws_status_get(c, CC_WS_SESSION, &st);
        if (st.events >= (uint64_t)CC_WS_EVENT_QUEUE_MAX + 200) break;
        cc_sleep_ms(10);
    } while (cc_now_ms() < end);
    CHECK_INT((int)st.events, CC_WS_EVENT_QUEUE_MAX + 200);
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    int evs = 0, over = 0, last_seq = -1, over_at = -1, after_over = 0;
    bool order = true;
    for (size_t i = 0; i < n; i++) {
        if (e[i].kind == CC_EV_WS_EVENT) {
            const char *sq = strstr(e[i].payload_json, "\"seq\":");
            int sv = sq ? atoi(sq + 6) : -2;
            if (sv != last_seq + 1) order = false;
            last_seq = sv;
            evs++;
            if (over_at >= 0) after_over++;
        } else if (e[i].kind == CC_EV_WS_RESYNC && e[i].code == 1) {
            over++;
            over_at = (int)i;
            CHECK(e[i].message[0] != 0);
        }
    }
    CHECK_INT(evs, CC_WS_EVENT_QUEUE_MAX); /* 超出的丢弃 */
    CHECK(order);                          /* 留下的是最早的那些，按顺序 */
    CHECK_INT(over, 1);                    /* 合并成一条“需要补拉” */
    CHECK_INT(after_over, 0);
    /* 取走之后恢复正常 */
    cc_mutex_lock(&g_cap.mu);
    g_cap.go2 = 1;
    cc_mutex_unlock(&g_cap.mu);
    cc_ws_set_foreground(c, false); /* 让服务端的读循环醒来 */
    int got = 0, over2 = 0;
    end = cc_now_ms() + 3000;
    while (got < 10 && cc_now_ms() < end) {
        n = cc_events_poll(c, &e);
        for (size_t i = 0; i < n; i++) {
            got += e[i].kind == CC_EV_WS_EVENT;
            over2 += e[i].kind == CC_EV_WS_RESYNC && e[i].code == 1;
        }
        cc_sleep_ms(5);
    }
    CHECK_INT(got, 10);
    CHECK_INT(over2, 0);
out:
    cc_core_destroy(c);
    wssrv_stop(ws);
    testsrv_stop(http, NULL);
    cc_mutex_destroy(&g_cap.mu);
}

/* ---------------------------------------------------------------- cc_wss_stop_before */

static void hold_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (srv_authed_any(c, idx)) srv_hold(c, true);
}

void test_ws_review_stop_before(void) {
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    if (!hx_open(&h, hold_ws, NULL, &t, true)) goto out;
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(sk_is(&h.sk, CC_WS_STATE_READY), 3000);
    uint64_t sess = cc_auth_session_id(h.auth);
    cc_wss_stop_before(h.w, CC_WS_STOP_SESSION, sess); /* 这一轮就绑在 sess 上：不是更早的会话，不停 */
    cc_wss_stop_before(h.w, CC_WS_STOP_SESSION, sess - 1);
    CHECK_INT(sk_last(&h.sk).state, CC_WS_STATE_READY);
    cc_wss_stop_before(h.w, CC_WS_STOP_SESSION, sess + 1); /* 结束的是之后的代次：这一轮属于更早的会话，停 */
    st_rec r = sk_last(&h.sk);
    CHECK_INT(r.state, CC_WS_STATE_STOPPED);
    CHECK_INT(r.stop, CC_WS_STOP_SESSION);
out:
    hx_close(&h);
}

/* ---------------------------------------------------------------- RESUMED 在退避等待中清零计数（变异 N17 存活后补） */

static void reject_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    (void)idx;
    wsc_reject(c, 503);
}

void test_ws_review_resumed_resets(void) {
    hx h;
    cc_wss_timing t;
    fast_timing(&t);
    t.base_ms = 3000;
    t.max_ms = 30000;
    if (!hx_open(&h, reject_ws, NULL, &t, true)) goto out;
    CHECK_INT(cc_wss_start(h.w), 0);
    WAIT_FOR(sk_count(&h.sk, CC_WS_STATE_WAITING) >= 1, 3000);
    CHECK_INT(sk_last(&h.sk).attempt, 1);
    cc_wss_reconnect_now(h.w, CC_WS_NOW_RESUMED); /* 立即重连；握手仍失败时从 1 重新计数 */
    WAIT_FOR(sk_count(&h.sk, CC_WS_STATE_WAITING) >= 2, 3000);
    st_rec r = sk_last(&h.sk);
    CHECK_INT(r.state, CC_WS_STATE_WAITING);
    CHECK_INT(r.attempt, 1);
    CHECK(r.delay >= 2400 && r.delay <= 3600);
    CHECK_INT(wssrv_conns(h.ws), 2);
out:
    hx_close(&h);
}

/* ---------------------------------------------------------------- join 跟踪（T083 复核） */

/* 由用例逐条编排的服务端：记下收到的 join（按顺序），把用例排的帧发出去；drop 时断开当前连接 */
static struct {
    cc_mutex mu;
    char joins[64][64];
    int nj, conns;
    char out[32][256];
    int nout;
    bool drop;
} g_j;

static void j_reset(void) {
    static bool inited;
    if (!inited) cc_mutex_init(&g_j.mu);
    inited = true;
    cc_mutex_lock(&g_j.mu);
    g_j.nj = g_j.conns = g_j.nout = 0;
    g_j.drop = false;
    cc_mutex_unlock(&g_j.mu);
}

static int j_get(int *f) {
    cc_mutex_lock(&g_j.mu);
    int v = *f;
    cc_mutex_unlock(&g_j.mu);
    return v;
}

static void j_send(const char *text) {
    cc_mutex_lock(&g_j.mu);
    if (g_j.nout < 32) snprintf(g_j.out[g_j.nout++], sizeof g_j.out[0], "%s", text);
    cc_mutex_unlock(&g_j.mu);
}

static void j_joined(const char *room) {
    char m[160];
    snprintf(m, sizeof m, "{\"type\":\"joined\",\"room_id\":\"%s\"}", room);
    j_send(m);
}

static void j_reject(void) { j_send("{\"type\":\"error\",\"message\":\"forbidden: not a member of this room\"}"); }

/* 第 k 个收到的 join 的房间（没有为 ""） */
static const char *j_join(int k) {
    static char buf[64];
    cc_mutex_lock(&g_j.mu);
    snprintf(buf, sizeof buf, "%s", k < g_j.nj ? g_j.joins[k] : "");
    cc_mutex_unlock(&g_j.mu);
    return buf;
}

static int j_count(const char *room) {
    int n = 0;
    cc_mutex_lock(&g_j.mu);
    for (int i = 0; i < g_j.nj; i++) n += strcmp(g_j.joins[i], room) == 0;
    cc_mutex_unlock(&g_j.mu);
    return n;
}

static void join_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (!srv_authed(c, idx, "u1")) return;
    cc_mutex_lock(&g_j.mu);
    g_j.conns++;
    cc_mutex_unlock(&g_j.mu);
    char buf[1024];
    for (;;) {
        static char out[32][256];
        cc_mutex_lock(&g_j.mu);
        int n = g_j.nout;
        for (int i = 0; i < n; i++) memcpy(out[i], g_j.out[i], sizeof out[i]);
        g_j.nout = 0;
        bool drop = g_j.drop;
        g_j.drop = false;
        cc_mutex_unlock(&g_j.mu);
        if (drop) return;
        for (int i = 0; i < n; i++) wsc_send_text(c, out[i]);
        int r = wsc_recv(c, buf, sizeof buf, 10);
        if (r < 0) return;
        if (r == 1 && strstr(buf, "\"type\":\"ping\"")) wsc_send_text(c, "{\"type\":\"pong\"}");
        const char *jr = r == 1 && strstr(buf, "\"type\":\"join\"") ? strstr(buf, "\"room_id\":\"") : NULL;
        if (jr) {
            jr += 11;
            size_t l = 0;
            while (jr[l] && jr[l] != '"' && l < 63) l++;
            cc_mutex_lock(&g_j.mu);
            if (g_j.nj < 64) {
                memcpy(g_j.joins[g_j.nj], jr, l);
                g_j.joins[g_j.nj++][l] = 0;
            }
            cc_mutex_unlock(&g_j.mu);
        }
    }
}

static void set_rooms(cc_wss *w, const char *a, const char *b, const char *c3) {
    const char *v[3];
    size_t n = 0;
    if (a) v[n++] = a;
    if (b) v[n++] = b;
    if (c3) v[n++] = c3;
    CHECK_INT(cc_wss_set_rooms(w, v, n), 0);
}

static const char *sk_rooms(sink *k) {
    static char buf[256];
    cc_mutex_lock(&k->mu);
    snprintf(buf, sizeof buf, "%s", k->joined_rooms);
    cc_mutex_unlock(&k->mu);
    return buf;
}

static bool j_open(hx *h) {
    j_reset();
    cc_wss_timing t;
    fast_timing(&t);
    if (!hx_open(h, join_ws, NULL, &t, true)) return false;
    CHECK_INT(cc_wss_start(h->w), 0);
    WAIT_FOR(sk_n(&h->sk, &h->sk.nready) >= 1, 3000);
    CHECK_INT(sk_n(&h->sk, &h->sk.nready), 1);
    return sk_n(&h->sk, &h->sk.nready) >= 1;
}

/* 同一批部分被拒（服务端只回不带房间的 error）、部分 joined：按发送顺序剔除被拒的，不等满时限；被拒在中间、在前都对 */
void test_ws_join_partial_reject(void) {
    cc_wss_test_join_timing(50, 60000);
    hx h;
    if (!j_open(&h)) goto out;
    set_rooms(h.w, "a", "b", "c");
    WAIT_FOR(j_get(&g_j.nj) == 3, 2000);
    CHECK_INT(j_get(&g_j.nj), 3);
    CHECK_STR(j_join(0), "a");
    j_joined("a");
    j_reject(); /* b 被拒 */
    cc_sleep_ms(300);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 0); /* c 还没答复 */
    j_joined("c");
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 1, 2000);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 1);
    CHECK_STR(sk_rooms(&h.sk), "a,b,c");
    CHECK(h.sk.joined_sess == cc_auth_session_id(h.auth));
    /* 第二批：第一条就被拒，后面的 joined 照样把这批收尾 */
    const char *v[5] = { "a", "b", "c", "d", "e" };
    CHECK_INT(cc_wss_set_rooms(h.w, v, 5), 0);
    WAIT_FOR(j_get(&g_j.nj) == 5, 2000);
    CHECK_INT(j_get(&g_j.nj), 5);
    j_reject(); /* d 被拒 */
    j_joined("e");
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 2, 2000);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 2);
    CHECK_STR(sk_rooms(&h.sk), "d,e");
out:
    hx_close(&h);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS);
}

/* 时限从本批第一条 join 起算，后发的 join 不顺延；超时后照样回调（带上整批房间） */
void test_ws_join_deadline_batch(void) {
    cc_wss_test_join_timing(50, 1000);
    hx h;
    if (!j_open(&h)) goto out;
    set_rooms(h.w, "a", NULL, NULL);
    WAIT_FOR(j_get(&g_j.nj) == 1, 2000);
    uint64_t t0 = cc_now_ms();
    cc_sleep_ms(600);
    set_rooms(h.w, "a", "b", NULL);
    WAIT_FOR(j_get(&g_j.nj) == 2, 2000);
    j_joined("b"); /* a 一直不回 */
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 1, 3000);
    uint64_t dt = cc_now_ms() - t0;
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 1);
    CHECK(dt >= 950 && dt < 1450); /* 按 a 的时限（约 1050 ms），不是 b 发出后再等 1 s（约 1650 ms） */
    CHECK_STR(sk_rooms(&h.sk), "a,b");
out:
    hx_close(&h);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS);
}

/* 批次没完成就断线重连：旧批次作废、不回调；新连接上的一批照常 */
void test_ws_join_reconnect_drops(void) {
    cc_wss_test_join_timing(50, 400);
    hx h;
    if (!j_open(&h)) goto out;
    set_rooms(h.w, "a", NULL, NULL);
    WAIT_FOR(j_get(&g_j.nj) == 1, 2000);
    cc_mutex_lock(&g_j.mu);
    g_j.drop = true;
    cc_mutex_unlock(&g_j.mu);
    WAIT_FOR(j_get(&g_j.conns) == 2 && j_get(&g_j.nj) == 2, 3000); /* 新连接重新 join */
    CHECK_INT(j_count("a"), 2);
    j_joined("a"); /* 新连接上的答复 */
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 1, 2000);
    cc_sleep_ms(600); /* 旧批次的时限也过了：不会再补一次 */
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 1);
    CHECK_STR(sk_rooms(&h.sk), "a");
    /* 新连接上没答复就再断：同样不回调 */
    set_rooms(h.w, "a", "b", NULL);
    WAIT_FOR(j_count("b") == 1, 2000);
    cc_mutex_lock(&g_j.mu);
    g_j.drop = true;
    cc_mutex_unlock(&g_j.mu);
    WAIT_FOR(j_get(&g_j.conns) == 3 && j_count("b") == 2, 3000);
    CHECK_INT(j_count("b"), 2);
    cc_sleep_ms(250); /* 第三条连接的这批还没到时限 */
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 1);
out:
    hx_close(&h);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS);
}

/* 会话变化（重新登录）后：旧连接上没完成的批次不回调 */
void test_ws_join_session_switch(void) {
    cc_wss_test_join_timing(50, 60000);
    hx h;
    if (!j_open(&h)) goto out;
    set_rooms(h.w, "a", NULL, NULL);
    WAIT_FOR(j_get(&g_j.nj) == 1, 2000);
    uint64_t s0 = cc_auth_session_id(h.auth);
    cc_api_result r;
    CHECK_INT(cc_auth_do_login(h.auth, "alice", "pw", NULL, &r), 0);
    cc_api_result_free_secret(&r);
    CHECK(cc_auth_session_id(h.auth) != s0);
    j_joined("a");
    cc_sleep_ms(500);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 0);
out:
    hx_close(&h);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS);
}

/* 移出后马上加回（还没答复）：不重复发；重复与乱序的 joined 不打乱计数；答复后再加回的照常发、单独一批 */
void test_ws_join_readd_dup(void) {
    cc_wss_test_join_timing(50, 60000);
    hx h;
    if (!j_open(&h)) goto out;
    set_rooms(h.w, "a", "b", NULL);
    WAIT_FOR(j_get(&g_j.nj) == 2, 2000);
    set_rooms(h.w, "b", NULL, NULL);
    set_rooms(h.w, "a", "b", NULL); /* a 加回：它的 join 还没答复 */
    cc_sleep_ms(300);
    CHECK_INT(j_count("a"), 1);
    j_joined("b"); /* 乱序 */
    cc_sleep_ms(200);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 0);
    j_joined("a");
    j_joined("a"); /* 重复 */
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 1, 2000);
    cc_sleep_ms(200);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 1);
    CHECK_STR(sk_rooms(&h.sk), "a,b");
    /* 答复过的再移出加回：照常发，单独一批 */
    set_rooms(h.w, "b", NULL, NULL);
    set_rooms(h.w, "a", "b", NULL);
    WAIT_FOR(j_count("a") == 2, 2000);
    CHECK_INT(j_count("a"), 2);
    j_joined("b"); /* 迟到的重复：不在等，不算 */
    cc_sleep_ms(200);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 1);
    j_joined("a");
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 2, 2000);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 2);
    CHECK_STR(sk_rooms(&h.sk), "a");
out:
    hx_close(&h);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS);
}

/* 本批里答复过的房间在回调前又被移出加回：再发一次 join，但交出的房间清单去重 */
void test_ws_join_batch_dedup(void) {
    cc_wss_test_join_timing(600, 60000);
    hx h;
    if (!j_open(&h)) goto out;
    set_rooms(h.w, "a", NULL, NULL);
    WAIT_FOR(j_get(&g_j.nj) == 1, 2000);
    j_joined("a"); /* 这批答复完，静默 600 ms 后回调 */
    cc_sleep_ms(150);
    set_rooms(h.w, NULL, NULL, NULL);
    set_rooms(h.w, "a", NULL, NULL); /* 静默期内加回：再发，并入本批 */
    WAIT_FOR(j_count("a") == 2, 2000);
    CHECK_INT(j_count("a"), 2);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 0);
    j_joined("a");
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 1, 3000);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 1);
    CHECK_STR(sk_rooms(&h.sk), "a");
out:
    hx_close(&h);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS);
}

static void j_error(const char *msg) {
    char m[256];
    snprintf(m, sizeof m, "{\"type\":\"error\",\"message\":\"%s\"}", msg);
    j_send(m);
}

/* 本批等满时限后，迟到的答复先消耗旧 join（孤儿），不剔下一批；孤儿再过一个时限丢弃 */
void test_ws_join_late_reply_orphan(void) {
    cc_wss_test_join_timing(50, 600);
    hx h;
    if (!j_open(&h)) goto out;
    set_rooms(h.w, "a", NULL, NULL);
    WAIT_FOR(j_get(&g_j.nj) == 1, 2000);
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 1, 3000); /* a 没答复：等满时限后照样回调 */
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 1);
    set_rooms(h.w, "a", "b", NULL);
    WAIT_FOR(j_get(&g_j.nj) == 2, 2000);
    j_reject(); /* a 迟到的拒绝：消耗孤儿 */
    cc_sleep_ms(250);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 1); /* b 这批还在等 */
    j_joined("b");
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 2, 2000);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 2);
    CHECK_STR(sk_rooms(&h.sk), "b");
    /* 迟到的 joined 同样先对孤儿：c 超时成孤儿，d 的批次里 c 的 joined 到了不算 d 的 */
    set_rooms(h.w, "a", "b", "c");
    WAIT_FOR(j_count("c") == 1, 2000);
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 3, 3000);
    const char *v4[4] = { "a", "b", "c", "d" };
    CHECK_INT(cc_wss_set_rooms(h.w, v4, 4), 0);
    WAIT_FOR(j_count("d") == 1, 2000);
    j_joined("c");
    cc_sleep_ms(250);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 3);
    j_joined("d");
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 4, 2000);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 4);
    /* 孤儿等满第二个时限后丢弃（e）；丢弃后再一个时限内，没对上号的拒绝仍算 e 的迟到答复，不剔新一批的 f
     * （否则 f 这批提前回调，回调后、f 真正订阅前的消息就漏了） */
    const char *v5[5] = { "a", "b", "c", "d", "e" };
    CHECK_INT(cc_wss_set_rooms(h.w, v5, 5), 0);
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 5, 3000);
    cc_sleep_ms(800); /* 回调后约 600 ms 丢弃孤儿 e；此刻在丢弃后的那个时限内 */
    const char *v6[6] = { "a", "b", "c", "d", "e", "f" };
    CHECK_INT(cc_wss_set_rooms(h.w, v6, 6), 0);
    WAIT_FOR(j_count("f") == 1, 2000);
    j_reject(); /* e 迟到的拒绝 */
    cc_sleep_ms(250);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 5); /* f 这批还在等 */
    j_joined("f");
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 6, 2000);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 6);
    /* 已丢弃孤儿的答复都已到（或时限已过）：之后的拒绝算新一批的 */
    const char *v7[7] = { "a", "b", "c", "d", "e", "f", "g" };
    CHECK_INT(cc_wss_set_rooms(h.w, v7, 7), 0);
    WAIT_FOR(j_count("g") == 1, 2000);
    j_reject(); /* g 被拒 */
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 7, 400);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 7);
out:
    hx_close(&h);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS);
}

/* 拒绝文案：sync_room 失败的文案也算；“连接未认证”在 join 未答复期间发过 presence 时不算（presence 失败同文案） */
void test_ws_join_ambiguous_text(void) {
    cc_wss_test_join_timing(50, 60000);
    hx h;
    if (!j_open(&h)) goto out;
    set_rooms(h.w, "a", NULL, NULL);
    WAIT_FOR(j_get(&g_j.nj) == 1, 2000);
    j_error("pubsub hub sync timed out");
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 1, 2000);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 1);
    set_rooms(h.w, "a", "b", NULL);
    WAIT_FOR(j_get(&g_j.nj) == 2, 2000);
    j_error("连接未认证"); /* 没发过 presence：是 b 的 */
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 2, 2000);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 2);
    set_rooms(h.w, "a", "b", "c");
    WAIT_FOR(j_get(&g_j.nj) == 3, 2000);
    cc_wss_set_foreground(h.w, false); /* c 未答复期间发 presence */
    cc_sleep_ms(300);
    j_error("连接未认证"); /* 可能是 presence 的：不剔 c */
    cc_sleep_ms(300);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 2);
    j_joined("c");
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 3, 2000);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 3);
    j_error("presence rejected?"); /* 无关的 error：不影响 */
    set_rooms(h.w, "a", "b", "c");
out:
    hx_close(&h);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS);
}

/* 标了补发的 join 一直没答复（答复帧丢了，或它的拒绝被别的答复抵扣）：孤儿丢弃时房间仍在订阅集合里就补发一次 */
void test_ws_join_orphan_resend_on_drop(void) {
    cc_wss_test_join_timing(50, 400);
    hx h;
    if (!j_open(&h)) goto out;
    set_rooms(h.w, "a", NULL, NULL);
    WAIT_FOR(j_get(&g_j.nj) == 1, 2000);
    set_rooms(h.w, "b", NULL, NULL);
    set_rooms(h.w, "a", "b", NULL); /* a 加回：旧 join 去重跳过，标补发 */
    WAIT_FOR(j_count("b") == 1, 2000);
    j_joined("b");
    CHECK_INT(j_count("a"), 1);
    /* a 一直没答复：本批 400 ms 后成孤儿，再 400 ms 丢弃并补发 */
    WAIT_FOR(j_count("a") == 2, 3000);
    CHECK_INT(j_count("a"), 2);
    j_joined("a");
    /* 没标补发的孤儿丢弃时不补发 */
    set_rooms(h.w, "a", "b", "c");
    WAIT_FOR(j_count("c") == 1, 2000);
    cc_sleep_ms(1200);
    CHECK_INT(j_count("c"), 1);
out:
    hx_close(&h);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS);
}

/* 移出后加回、旧 join 还没答复（没重发）：旧 join 被拒时自动补发一次；没加回的被拒不补发 */
void test_ws_join_readd_resend(void) {
    cc_wss_test_join_timing(50, 60000);
    hx h;
    if (!j_open(&h)) goto out;
    set_rooms(h.w, "a", "b", NULL);
    WAIT_FOR(j_get(&g_j.nj) == 2, 2000);
    set_rooms(h.w, "b", NULL, NULL);
    set_rooms(h.w, "a", "b", NULL); /* a 加回 */
    cc_sleep_ms(300);
    CHECK_INT(j_count("a"), 1);
    j_reject(); /* a 的旧 join 被拒 → 补发 */
    WAIT_FOR(j_count("a") == 2, 2000);
    CHECK_INT(j_count("a"), 2);
    j_joined("b");
    j_joined("a");
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 1, 2000);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 1);
    CHECK_STR(sk_rooms(&h.sk), "a,b");
    /* 移出后没加回：被拒不补发 */
    set_rooms(h.w, "a", "b", "c");
    WAIT_FOR(j_count("c") == 1, 2000);
    set_rooms(h.w, "a", "b", NULL);
    j_reject();
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 2, 2000);
    cc_sleep_ms(300);
    CHECK_INT(j_count("c"), 1);
    /* 加回后再被拒一次（补发的那条也被拒）：不再补发 */
    set_rooms(h.w, "a", "b", "c");
    WAIT_FOR(j_count("c") == 2, 2000);
    set_rooms(h.w, "a", "b", NULL);
    set_rooms(h.w, "a", "b", "c");
    cc_sleep_ms(200);
    j_reject(); /* → 补发第 3 次 */
    WAIT_FOR(j_count("c") == 3, 2000);
    CHECK_INT(j_count("c"), 3);
    j_reject(); /* 补发的那条被拒：没有再加回，不再发 */
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 3, 2000);
    cc_sleep_ms(300);
    CHECK_INT(j_count("c"), 3);
    /* 加回后（标了补发）又被移出：被拒时已不在订阅集合里，不补发 */
    set_rooms(h.w, "a", "b", NULL);
    set_rooms(h.w, "a", "b", "c");
    WAIT_FOR(j_count("c") == 4, 2000);
    CHECK_INT(j_count("c"), 4);
    set_rooms(h.w, "a", "b", NULL);
    set_rooms(h.w, "a", "b", "c"); /* 去重跳过，标补发 */
    cc_sleep_ms(200);
    set_rooms(h.w, "a", "b", NULL); /* 又移出 */
    cc_sleep_ms(200);
    j_reject();
    WAIT_FOR(sk_n(&h.sk, &h.sk.joined_n) == 4, 2000);
    cc_sleep_ms(300);
    CHECK_INT(sk_n(&h.sk, &h.sk.joined_n), 4);
    CHECK_INT(j_count("c"), 4);
out:
    hx_close(&h);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS);
}
