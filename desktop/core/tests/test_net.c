/* 网络层端到端：系统网络栈（macOS NSURLSession / Windows WinHTTP）与核心命令队列跑在进程内环回假服务端上，
 * 覆盖成功与失败路径（022 T098）。协议细节（掩码、分片、控制帧、UTF-8）由系统栈负责，恶意服务端用例只断言
 * “按时以错误结束、之后连接作废”，不断言系统栈具体回送哪个关闭码（实际值打印出来，记录在 review 里）。 */
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/json.h"
#include "../src/net.h"
#include "../src/thread.h"
#include "test.h"

static void url_for(char *out, size_t cap, const char *scheme, int port, const char *path) {
    snprintf(out, cap, "%s://127.0.0.1:%d%s", scheme, port, path);
}

/* 找一个当前没有监听的端口：开服务拿到端口后立即关掉 */
static int closed_port(void) {
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_OK, &port);
    testsrv_stop(s, NULL);
    return port;
}

static cc_net *new_net(void) {
    cc_net_config cfg = { CC_PROXY_DIRECT, NULL, 0, "chatly-core-tests" };
    char err[256];
    cc_net *n = cc_net_create(&cfg, err, sizeof err);
    CHECK(n != NULL);
    return n;
}

/* 我方先发起关闭（服务端总回 1000）：Windows 等到对方的 1000；macOS 立即返回 CLOSED（见 net.h） */
static void check_local_close(cc_net_ws *ws, uint16_t code) {
    uint16_t peer = 0;
    int rc = cc_net_ws_close(ws, code, 3000, &peer);
#ifdef __APPLE__
    CHECK_INT(rc, CC_ERR_CLOSED);
    CHECK_INT(peer, 0);
#else
    CHECK_INT(rc, 0);
    CHECK_INT(peer, 1000);
#endif
}

/* ---- HTTP ---- */

void test_net_http(void) {
    cc_net *n = new_net();
    if (!n) return;
    int port = 0;
    char url[128];

    /* 方法、请求头、请求体原样到达；状态与正文返回 */
    testsrv *s = testsrv_start(SRV_HTTP_ECHO, &port);
    url_for(url, sizeof url, "http", port, "/api/echo?x=1");
    const char *hdrs[] = { "X-Chatly: hello value", "Content-Type: application/json", NULL };
    cc_net_req q = { 0 };
    q.method = "POST";
    q.url = url;
    q.headers = hdrs;
    q.body = "{\"a\":1}";
    q.body_len = 7;
    cc_net_resp r;
    CHECK_INT(cc_net_http(n, &q, &r), 0);
    CHECK_INT(r.status, 200);
    CHECK_STR(r.body, "POST /api/echo?x=1\nhello value\n{\"a\":1}");
    CHECK_INT(r.len, strlen(r.body));
    cc_net_resp_free(&r);
    testsrv_stop(s, NULL);

    /* 3xx 不跟随，原样返回 */
    s = testsrv_start(SRV_HTTP_REDIRECT, &port);
    url_for(url, sizeof url, "http", port, "/old");
    memset(&q, 0, sizeof q);
    q.url = url;
    CHECK_INT(cc_net_http(n, &q, &r), 0);
    CHECK_INT(r.status, 302);
    CHECK_STR(r.body, "moved");
    cc_net_resp_free(&r);
    testsrv_stats st;
    testsrv_stop(s, &st);
    CHECK_INT(st.requests, 1);

    /* 响应体超过上限 */
    s = testsrv_start(SRV_HTTP_BIG, &port);
    url_for(url, sizeof url, "http", port, "/big");
    q.max_body = 1 << 20;
    CHECK_INT(cc_net_http(n, &q, &r), CC_ERR_TOO_BIG);
    CHECK(r.body != NULL && r.body[0] == 0);
    cc_net_resp_free(&r);
    q.max_body = 4 << 20; /* 上限足够时完整收下 */
    CHECK_INT(cc_net_http(n, &q, &r), 0);
    CHECK_INT(r.len, 2 << 20);
    cc_net_resp_free(&r);
    testsrv_stop(s, NULL);

    /* 连接被拒、超时、地址无效、请求头无效 */
    url_for(url, sizeof url, "http", closed_port(), "/");
    q.max_body = 0;
    CHECK_INT(cc_net_http(n, &q, &r), CC_ERR_NETWORK);
    CHECK(r.error[0] != 0);
    cc_net_resp_free(&r);

    s = testsrv_start(SRV_SILENT, &port);
    url_for(url, sizeof url, "http", port, "/slow");
    q.timeout_ms = 500;
    uint64_t t0 = cc_now_ms();
    CHECK_INT(cc_net_http(n, &q, &r), CC_ERR_TIMEOUT);
    uint64_t spent = cc_now_ms() - t0;
    printf("  HTTP 超时 500 ms：实际 %llu ms\n", (unsigned long long)spent);
    CHECK(spent >= 400 && spent < 3000);
    cc_net_resp_free(&r);
    testsrv_stop(s, NULL);

    q.timeout_ms = 0;
    q.url = "ftp://127.0.0.1/";
    CHECK_INT(cc_net_http(n, &q, &r), CC_ERR_INVALID);
    cc_net_resp_free(&r);
    q.url = "not a url";
    CHECK_INT(cc_net_http(n, &q, &r), CC_ERR_INVALID);
    cc_net_resp_free(&r);
    static const char *bad_hdrs[] = { "NoColon", ": empty-name", "Bad Name: x", "X-Ok: 你好", "X-Ok: a\r\nInjected: 1" };
    q.url = url;
    for (size_t i = 0; i < sizeof bad_hdrs / sizeof bad_hdrs[0]; i++) {
        const char *one[] = { bad_hdrs[i], NULL };
        q.headers = one;
        CHECK_INT(cc_net_http(n, &q, &r), CC_ERR_INVALID);
        cc_net_resp_free(&r);
    }
    cc_net_destroy(n);
}

/* ---- WebSocket ---- */

void test_ws_loopback(void) {
    cc_net *n = new_net();
    int port = 0;
    testsrv *s = testsrv_start(SRV_WS_ECHO, &port);
    CHECK(s != NULL);
    if (!s || !n) {
        testsrv_stop(s, NULL);
        cc_net_destroy(n);
        return;
    }
    char url[128], err[256];
    url_for(url, sizeof url, "ws", port, "/ws?token=abc&format=json");
    cc_net_ws *ws = NULL;
    int status = 0;
    CHECK_INT(cc_net_ws_connect(n, url, NULL, 5000, 0, &ws, &status, err, sizeof err), 0);
    CHECK_INT(status, 101);
    if (!ws) {
        fprintf(stderr, "  连接失败：%s\n", err);
        testsrv_stop(s, NULL);
        cc_net_destroy(n);
        return;
    }
    cc_net_ws_msg m;
    /* 握手响应后紧跟的帧 */
    CHECK_INT(cc_net_ws_recv(ws, 3000, &m), 0);
    CHECK_INT(m.type, CC_NET_WS_TEXT);
    CHECK_STR((const char *)m.data, "hello");

    const char *text = "hola 你好 👋 echo";
    CHECK_INT(cc_net_ws_send(ws, false, text, strlen(text)), 0);
    CHECK_INT(cc_net_ws_recv(ws, 3000, &m), 0);
    CHECK_INT(m.type, CC_NET_WS_TEXT); /* 两个分片中间插了 ping，系统栈拼回完整消息并自动回 pong */
    CHECK_STR((const char *)m.data, text);
    const uint8_t bin[3] = { 0, 0xFF, 7 };
    CHECK_INT(cc_net_ws_send(ws, true, bin, 3), 0); /* 假服务端不回显二进制，只验证可发 */
    CHECK_INT(cc_net_ws_recv(ws, 200, &m), CC_ERR_TIMEOUT);
    CHECK_INT(cc_net_ws_recv(ws, 0, &m), CC_ERR_TIMEOUT);
    /* 参数校验：不发出非法消息，连接保持可用 */
    CHECK_INT(cc_net_ws_send(ws, false, "\xC0\xAF", 2), CC_ERR_INVALID);
    CHECK_INT(cc_net_ws_close(ws, 1005, 100, NULL), CC_ERR_INVALID);
    CHECK_INT(cc_net_ws_send(ws, false, "again", 5), 0);
    CHECK_INT(cc_net_ws_recv(ws, 3000, &m), 0);
    CHECK_STR((const char *)m.data, "again");
    /* 用 4001 关闭，服务端回 1000：能区分拿到的是对方的码还是我方自己的码 */
    check_local_close(ws, 4001);
    CHECK_INT(cc_net_ws_send(ws, false, "x", 1), CC_ERR_CLOSED);
    cc_net_ws_free(ws);
    testsrv_stats st;
    testsrv_wait_close(s, 3000);
    testsrv_stop(s, &st);
    CHECK_INT(st.pong_ok, 1);       /* 服务端插入的 ping 已被系统栈自动回 pong */
    CHECK_INT(st.client_masked, 1); /* 客户端帧全部带掩码 */
    CHECK_INT(st.close_code, 4001);
    CHECK_STR(st.last_path, "/ws?token=abc&format=json");
    cc_net_destroy(n);
}

void test_ws_handshake_failures(void) {
    cc_net *n = new_net();
    if (!n) return;
    int port = 0;
    char url[128], err[256];
    int status = 0;
    cc_net_ws *ws = NULL;

    testsrv *s = testsrv_start(SRV_WS_REJECT, &port);
    url_for(url, sizeof url, "ws", port, "/ws");
    CHECK_INT(cc_net_ws_connect(n, url, NULL, 5000, 0, &ws, &status, err, sizeof err), CC_ERR_HANDSHAKE);
    CHECK_INT(status, 401);
    CHECK(ws == NULL);
    testsrv_stop(s, NULL);

    /* 101 但 Accept 错误：系统栈拒绝 */
    s = testsrv_start(SRV_WS_BAD_ACCEPT, &port);
    url_for(url, sizeof url, "ws", port, "/ws");
    int rc = cc_net_ws_connect(n, url, NULL, 5000, 0, &ws, &status, err, sizeof err);
    printf("  错误 Accept：rc=%d status=%d %s\n", rc, status, err);
    bool late = false;
#ifdef __APPLE__
    /* NSURLSession 偶尔先报告打开、再校验失败（审查实测约 2%）：允许连接成功，但随后必须作废 */
    if (rc == 0) {
        cc_net_ws_msg m;
        int r1 = 0;
        for (int i = 0; i < 3 && r1 == 0; i++) r1 = cc_net_ws_recv(ws, 3000, &m);
        CHECK(r1 < 0 && r1 != CC_ERR_TIMEOUT);
        cc_net_ws_free(ws);
        ws = NULL;
        late = true;
    }
#endif
    CHECK(rc < 0 || late);
    CHECK(ws == NULL);
    testsrv_stop(s, NULL);

    url_for(url, sizeof url, "ws", closed_port(), "/ws");
    CHECK_INT(cc_net_ws_connect(n, url, NULL, 5000, 0, &ws, &status, err, sizeof err), CC_ERR_NETWORK);
    CHECK(err[0] != 0);

    CHECK_INT(cc_net_ws_connect(n, "ftp://127.0.0.1/", NULL, 0, 0, &ws, &status, err, sizeof err), CC_ERR_INVALID);
    CHECK(err[0] != 0);
    CHECK_INT(cc_net_ws_connect(n, "not a url", NULL, 0, 0, &ws, &status, err, sizeof err), CC_ERR_INVALID);
    cc_net_destroy(n);
}

/* 连到恶意服务端，读掉 "hello"，返回连接（失败返回 NULL） */
static cc_net_ws *evil_connect(cc_net *n, int mode, testsrv **srv, size_t max_message) {
    int port = 0;
    *srv = testsrv_start(mode, &port);
    CHECK(*srv != NULL);
    if (!*srv) return NULL;
    char url[128], err[256];
    url_for(url, sizeof url, "ws", port, "/ws");
    cc_net_ws *ws = NULL;
    int status = 0;
    CHECK_INT(cc_net_ws_connect(n, url, NULL, 5000, max_message, &ws, &status, err, sizeof err), 0);
    CHECK(ws != NULL);
    if (!ws) return NULL;
    cc_net_ws_msg m;
    CHECK_INT(cc_net_ws_recv(ws, 3000, &m), 0);
    CHECK_STR(m.type == CC_NET_WS_TEXT ? (const char *)m.data : "", "hello");
    return ws;
}

/* 服务端持续发控制帧：recv 仍须在超时附近返回，不能被无限拖住 */
void test_ws_flood_honors_deadline(void) {
    cc_net *n = new_net();
    if (!n) return;
    testsrv *s = NULL;
    cc_net_ws *ws = evil_connect(n, SRV_WS_FLOOD, &s, 0);
    if (ws) {
        cc_net_ws_msg m;
        uint64_t t0 = cc_now_ms();
        int rc = cc_net_ws_recv(ws, 300, &m);
        uint64_t spent = cc_now_ms() - t0;
        CHECK(rc == CC_ERR_TIMEOUT || rc < 0);
        CHECK(spent < 1500);
        cc_net_ws_free(ws);
    }
    testsrv_stop(s, NULL);
    cc_net_destroy(n);
}

/* 协议违规：recv 以错误结束（不是消息、不是超时），之后连接作废 */
static void expect_violation(cc_net *n, int mode, const char *name) {
    testsrv *s = NULL;
    cc_net_ws *ws = evil_connect(n, mode, &s, 0);
    int rc = 1;
    if (ws) {
        cc_net_ws_msg m;
        rc = cc_net_ws_recv(ws, 3000, &m);
        int type = rc == 0 ? m.type : 0;
        int code = rc == 0 ? m.close_code : 0;
        /* 关闭帧违规（1005、原因非法 UTF-8）时，系统栈可能把它当普通关闭交上来，这也接受（连接随之结束） */
        CHECK(rc < 0 && rc != CC_ERR_TIMEOUT ? 1 : (rc == 0 && type == CC_NET_WS_CLOSE));
        int rc2 = cc_net_ws_recv(ws, 100, &m);
        CHECK_INT(rc2, CC_ERR_CLOSED);
        CHECK_INT(cc_net_ws_send(ws, false, "x", 1), CC_ERR_CLOSED);
        cc_net_ws_free(ws);
        testsrv_stats st;
        testsrv_stop(s, &st);
        printf("  %s：recv=%d（type=%d code=%d），服务端收到关闭码 %d\n", name, rc, type, code, st.close_code);
        return;
    }
    testsrv_stop(s, NULL);
}

void test_ws_protocol_violations(void) {
    cc_net *n = new_net();
    if (!n) return;
    expect_violation(n, SRV_WS_BAD_UTF8, "文本非法 UTF-8");
    expect_violation(n, SRV_WS_BAD_REASON, "关闭原因非法 UTF-8");
    expect_violation(n, SRV_WS_MASKED, "服务端帧带掩码");
    expect_violation(n, SRV_WS_ORPHAN_CONT, "孤立续帧");
    expect_violation(n, SRV_WS_BAD_CLOSE, "关闭码 1005");
    cc_net_destroy(n);
}

/* 逐字节到达的握手与分片多字节文本应正确拼接 */
void test_ws_trickle(void) {
    cc_net *n = new_net();
    if (!n) return;
    testsrv *s = NULL;
    cc_net_ws *ws = evil_connect(n, SRV_WS_TRICKLE, &s, 0);
    if (ws) {
        cc_net_ws_msg m;
        CHECK_INT(cc_net_ws_recv(ws, 5000, &m), 0);
        CHECK_INT(m.type, CC_NET_WS_TEXT);
        CHECK_STR((const char *)m.data, "trickle 你好");
        check_local_close(ws, 4001);
        cc_net_ws_free(ws);
    }
    testsrv_stats st;
    testsrv_wait_close(s, 3000);
    testsrv_stop(s, &st);
    CHECK_INT(st.close_code, 4001);
    CHECK_INT(st.client_masked, 1);
    cc_net_destroy(n);
}

/* 对方不回关闭帧直接断开：close 不能报成功 */
void test_ws_close_without_reply(void) {
    cc_net *n = new_net();
    if (!n) return;
    testsrv *s = NULL;
    cc_net_ws *ws = evil_connect(n, SRV_WS_DROP, &s, 0);
    if (ws) {
        uint16_t peer = 0;
        int rc = cc_net_ws_close(ws, 1000, 3000, &peer);
        printf("  对方直接断开：close=%d\n", rc);
        CHECK(rc == CC_ERR_CLOSED || rc == CC_ERR_TIMEOUT);
        cc_net_ws_free(ws);
    }
    testsrv_stats st;
    testsrv_wait_close(s, 3000);
    testsrv_stop(s, &st);
    CHECK_INT(st.close_code, 1000);
    cc_net_destroy(n);
}

/* 对方先关（1008 设备撤销）：返回 CLOSE 消息与原因；之后 close 直接成功 */
void test_ws_peer_close(void) {
    cc_net *n = new_net();
    if (!n) return;
    testsrv *s = NULL;
    testsrv_close_code = 1008;
    cc_net_ws *ws = evil_connect(n, SRV_WS_CLOSE_1012, &s, 0);
    if (ws) {
        cc_net_ws_msg m;
        CHECK_INT(cc_net_ws_recv(ws, 3000, &m), 0);
        CHECK_INT(m.type, CC_NET_WS_CLOSE);
        CHECK_INT(m.close_code, 1008);
        CHECK_INT(m.len, 7);
        CHECK_STR((const char *)m.data, "restart");
        CHECK_INT(cc_net_ws_recv(ws, 100, &m), CC_ERR_CLOSED);
        uint16_t peer = 0;
        CHECK_INT(cc_net_ws_close(ws, 1000, 1000, &peer), 0);
        CHECK_INT(peer, 1008);
        cc_net_ws_free(ws);
    }
    testsrv_close_code = 1012;
    testsrv_stats st;
    testsrv_stop(s, &st);
    printf("  对方 1008 关闭：服务端收到回送关闭码 %d\n", st.close_code);
    cc_net_destroy(n);
}

/* 单条消息超过上限：以错误结束（TOO_BIG 或系统栈给出的错误），之后连接作废 */
void test_ws_message_limit(void) {
    cc_net *n = new_net();
    if (!n) return;
    testsrv *s = NULL;
    cc_net_ws *ws = evil_connect(n, SRV_WS_BIG, &s, 1 << 20);
    if (ws) {
        cc_net_ws_msg m;
        int rc = cc_net_ws_recv(ws, 5000, &m);
        CHECK(rc < 0 && rc != CC_ERR_TIMEOUT);
        CHECK_INT(cc_net_ws_recv(ws, 100, &m), CC_ERR_CLOSED);
        cc_net_ws_free(ws);
        testsrv_stats st;
        testsrv_stop(s, &st);
        printf("  超过 1 MiB：recv=%d，服务端收到关闭码 %d\n", rc, st.close_code);
    } else {
        testsrv_stop(s, NULL);
    }
    /* 上限足够时完整收下 */
    ws = evil_connect(n, SRV_WS_BIG, &s, 4 << 20);
    if (ws) {
        cc_net_ws_msg m;
        CHECK_INT(cc_net_ws_recv(ws, 5000, &m), 0);
        CHECK_INT(m.type, CC_NET_WS_BINARY);
        CHECK_INT(m.len, 2 << 20);
        CHECK(m.len == (2u << 20) && m.data[0] == 'z' && m.data[m.len - 1] == 'z');
        cc_net_ws_free(ws);
    }
    testsrv_stop(s, NULL);
    cc_net_destroy(n);
}

/* 空续帧洪泛（单条消息永不结束）：recv 按时返回，不卡死 */
void test_ws_fragment_flood(void) {
    cc_net *n = new_net();
    if (!n) return;
    testsrv *s = NULL;
    cc_net_ws *ws = evil_connect(n, SRV_WS_CONT_FLOOD, &s, 0);
    if (ws) {
        cc_net_ws_msg m;
        uint64_t t0 = cc_now_ms();
        int rc = cc_net_ws_recv(ws, 2000, &m);
        uint64_t spent = cc_now_ms() - t0;
        printf("  空续帧洪泛：recv=%d，用时 %llu ms\n", rc, (unsigned long long)spent);
        CHECK(rc < 0);
        CHECK(spent < 4000);
        cc_net_ws_free(ws);
    }
    testsrv_stop(s, NULL);
    cc_net_destroy(n);
}

void test_ws_timeout(void) {
    cc_net *n = new_net();
    if (!n) return;
    int port = 0;
    testsrv *s = testsrv_start(SRV_SILENT, &port);
    char url[128], err[256];
    url_for(url, sizeof url, "ws", port, "/ws");
    cc_net_ws *ws = NULL;
    int status = 0;
    uint64_t t0 = cc_now_ms();
    CHECK_INT(cc_net_ws_connect(n, url, NULL, 500, 0, &ws, &status, err, sizeof err), CC_ERR_TIMEOUT);
    uint64_t spent = cc_now_ms() - t0;
    CHECK(spent >= 400 && spent < 3000);
    testsrv_stop(s, NULL);
    cc_net_destroy(n);
}

typedef struct {
    cc_net *net;
    uint32_t after_ms;
} abort_job;

static void abort_later(void *p) {
    abort_job *j = (abort_job *)p;
    cc_sleep_ms(j->after_ms);
    cc_net_abort_all(j->net);
}

/* 另一线程 abort_all：进行中的连接立即以 ABORTED 结束，之后的新操作也立即 ABORTED */
void test_ws_abort(void) {
    cc_net *n = new_net();
    if (!n) return;
    int port = 0;
    testsrv *s = testsrv_start(SRV_SILENT, &port);
    char url[128], err[256];
    url_for(url, sizeof url, "ws", port, "/ws");
    abort_job job = { n, 300 };
    cc_thread t;
    cc_thread_start(&t, abort_later, &job);
    cc_net_ws *ws = NULL;
    int status = 0;
    uint64_t t0 = cc_now_ms();
    CHECK_INT(cc_net_ws_connect(n, url, NULL, 10000, 0, &ws, &status, err, sizeof err), CC_ERR_ABORTED);
    CHECK(cc_now_ms() - t0 < 2000);
    cc_thread_join(&t);
    url_for(url, sizeof url, "http", port, "/after-abort");
    cc_net_req q = { 0 };
    q.url = url;
    cc_net_resp r;
    t0 = cc_now_ms();
    CHECK_INT(cc_net_http(n, &q, &r), CC_ERR_ABORTED);
    CHECK(cc_now_ms() - t0 < 500);
    cc_net_resp_free(&r);
    testsrv_stop(s, NULL);
    cc_net_destroy(n);

    /* 已连接、正在 recv 的 WebSocket 也被放弃 */
    n = new_net();
    if (!n) return;
    cc_net_ws *w2 = evil_connect(n, SRV_WS_DROP, &s, 0);
    if (w2) {
        job.net = n;
        cc_thread_start(&t, abort_later, &job);
        cc_net_ws_msg m;
        t0 = cc_now_ms();
        int rc = cc_net_ws_recv(w2, 10000, &m);
        printf("  已连接时放弃：recv=%d\n", rc);
        CHECK(rc < 0 && rc != CC_ERR_TIMEOUT);
        CHECK(cc_now_ms() - t0 < 2000);
        cc_thread_join(&t);
        cc_net_ws_free(w2);
    }
    testsrv_stop(s, NULL);
    cc_net_destroy(n);
}

/* ---- 核心：命令 → 后台线程 → 事件 + 唤醒 ---- */

typedef struct {
    cc_mutex mu;
    cc_cond cv;
    int wakes;
} waker;

static void on_wake(void *p) {
    waker *w = (waker *)p;
    cc_mutex_lock(&w->mu);
    w->wakes++;
    cc_cond_broadcast(&w->cv);
    cc_mutex_unlock(&w->mu);
}

static cc_core *core_for_test(waker *w) {
    cc_mutex_init(&w->mu);
    cc_cond_init(&w->cv);
    w->wakes = 0;
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = "http://127.0.0.1";
    cfg.platform = "test";
    cfg.wake = on_wake;
    cfg.wake_user = w;
    return cc_core_create(&cfg);
}

/* 等到至少一个事件，返回事件数组（下一次 poll 前有效） */
static size_t wait_events(cc_core *c, waker *w, const cc_event **ev, uint32_t ms) {
    uint64_t deadline = cc_now_ms() + ms;
    for (;;) {
        size_t n = cc_events_poll(c, ev);
        if (n) return n;
        uint64_t now = cc_now_ms();
        if (now >= deadline) return 0;
        cc_mutex_lock(&w->mu);
        int before = w->wakes;
        while (w->wakes == before && cc_now_ms() < deadline) cc_cond_timedwait(&w->cv, &w->mu, 50);
        cc_mutex_unlock(&w->mu);
    }
}

static void waker_free(waker *w) {
    cc_cond_destroy(&w->cv);
    cc_mutex_destroy(&w->mu);
}

void test_core_http_and_events(void) {
    waker w;
    cc_core *c = core_for_test(&w);
    CHECK(c != NULL);
    if (!c) return;
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_OK, &port);
    char url[128];
    url_for(url, sizeof url, "http", port, "/healthz");
    cc_req r1 = cc_diag_http_get(c, url);
    CHECK(r1 != 0);
    const cc_event *ev = NULL;
    size_t n = wait_events(c, &w, &ev, 5000);
    CHECK_INT(n, 1);
    if (n == 1) {
        CHECK_INT(ev[0].kind, CC_EV_DONE);
        CHECK(ev[0].req == r1);
        CHECK_INT(ev[0].code, 200);
        cj_doc *d = cj_read(ev[0].payload_json, strlen(ev[0].payload_json), NULL);
        CHECK(d != NULL);
        if (d) {
            cj_val *root = cj_doc_get_root(d);
            CHECK_INT(cj_get_sint(cj_obj_get(root, "status")), 200);
            CHECK_STR(cj_get_str(cj_obj_get(root, "body_prefix")), "ok");
            cj_doc_free(d);
        }
    }
    cc_mutex_lock(&w.mu);
    int wakes = w.wakes;
    cc_mutex_unlock(&w.mu);
    CHECK(wakes >= 1);
    testsrv_stats st;
    testsrv_stop(s, &st);
    CHECK_STR(st.last_path, "/healthz");

    /* 正文含非法 UTF-8：body_prefix 仍是合法 JSON 字符串（非法字节换成 '?'） */
    s = testsrv_start(SRV_HTTP_BAD_UTF8, &port);
    url_for(url, sizeof url, "http", port, "/bad");
    cc_req r3 = cc_diag_http_get(c, url);
    n = wait_events(c, &w, &ev, 5000);
    CHECK_INT(n, 1);
    if (n == 1) {
        CHECK_INT(ev[0].kind, CC_EV_DONE);
        CHECK(ev[0].req == r3);
        cj_doc *d = cj_read(ev[0].payload_json, strlen(ev[0].payload_json), NULL);
        CHECK(d != NULL);
        if (d) {
            CHECK_STR(cj_get_str(cj_obj_get(cj_doc_get_root(d), "body_prefix")), "ok??end");
            cj_doc_free(d);
        }
    }
    testsrv_stop(s, NULL);

    /* 失败路径：连接被拒 → FAILED 事件 */
    url_for(url, sizeof url, "http", closed_port(), "/healthz");
    cc_req r2 = cc_diag_http_get(c, url);
    n = wait_events(c, &w, &ev, 5000);
    CHECK_INT(n, 1);
    if (n == 1) {
        CHECK_INT(ev[0].kind, CC_EV_FAILED);
        CHECK(ev[0].req == r2);
        CHECK_INT(ev[0].code, CC_ERR_NETWORK);
        CHECK(ev[0].message[0] != 0);
    }
    CHECK(cc_diag_http_get(c, "") == 0); /* 参数无效：提交失败 */
    cc_core_destroy(c);
    waker_free(&w);
}

void test_core_ws_echo(void) {
    waker w;
    cc_core *c = core_for_test(&w);
    CHECK(c != NULL);
    if (!c) return;
    int port = 0;
    testsrv *s = testsrv_start(SRV_WS_ECHO, &port);
    char url[128];
    url_for(url, sizeof url, "ws", port, "/ws");
    cc_req r = cc_diag_ws_echo(c, url, "{\"type\":\"ping\"}");
    const cc_event *ev = NULL;
    size_t n = wait_events(c, &w, &ev, 8000);
    CHECK_INT(n, 1);
    if (n == 1) {
        CHECK_INT(ev[0].kind, CC_EV_DONE);
        CHECK(ev[0].req == r);
        cj_doc *d = cj_read(ev[0].payload_json, strlen(ev[0].payload_json), NULL);
        CHECK(d != NULL);
        cj_val *root = cj_doc_get_root(d);
        CHECK_STR(cj_get_str(cj_obj_get(root, "first_text")), "hello");
#ifdef __APPLE__
        /* 我方先发起关闭，macOS 分辨不了对方是否回应（见 net.h） */
        CHECK_INT(cj_get_sint(cj_obj_get(root, "close_code")), 0);
        CHECK_INT(cj_get_sint(cj_obj_get(root, "close_result")), CC_ERR_CLOSED);
#else
        CHECK_INT(cj_get_sint(cj_obj_get(root, "close_code")), 1000);
        CHECK_INT(cj_get_sint(cj_obj_get(root, "close_result")), 0);
#endif
        cj_doc_free(d);
    }
    testsrv_stats st;
    testsrv_wait_close(s, 3000);
    testsrv_stop(s, &st);
    CHECK_INT(st.close_code, 1000);
    cc_core_destroy(c);
    waker_free(&w);
}

void test_core_destroy_aborts_inflight(void) {
    waker w;
    cc_core *c = core_for_test(&w);
    CHECK(c != NULL);
    if (!c) return;
    int port = 0;
    testsrv *s = testsrv_start(SRV_SILENT, &port);
    char url[128];
    url_for(url, sizeof url, "http", port, "/slow");
    cc_diag_http_get(c, url);
    cc_diag_http_get(c, url); /* 排队中的命令在退出时直接丢弃 */
    cc_sleep_ms(300);
    uint64_t t0 = cc_now_ms();
    cc_core_destroy(c); /* 进行中的请求（超时 15 s）应被放弃 */
    uint64_t spent = cc_now_ms() - t0;
    CHECK(spent < 3000);
    testsrv_stop(s, NULL);
    waker_free(&w);
}

/* 对方关闭码逐个核对。服务端实际使用 1008（撤销/封禁）、1012（停机）、1013（请重连并补拉）。
 * Windows WinHTTP 只认 RFC 6455 最初的码表：1012–1014 的关闭帧报 ERROR_WINHTTP_INVALID_SERVER_RESPONSE、拿不到码
 * （2026-12-06 Windows CI 实测），表现为 CC_ERR_PROTOCOL 断开；上层把未知原因断开按“退避重连 + 补拉”处理。 */
void test_ws_close_codes(void) {
    static const int codes[] = { 1000, 1001, 1002, 1003, 1007, 1008, 1009, 1010, 1011, 1012, 1013, 1014, 3000, 4000, 4999 };
    cc_net *n = new_net();
    if (!n) return;
    for (size_t i = 0; i < sizeof codes / sizeof codes[0]; i++) {
        testsrv_close_code = codes[i];
        testsrv *s = NULL;
        cc_net_ws *ws = evil_connect(n, SRV_WS_CLOSE_1012, &s, 0);
        if (!ws) {
            testsrv_stop(s, NULL);
            continue;
        }
        cc_net_ws_msg m;
        int rc = cc_net_ws_recv(ws, 3000, &m);
#ifdef _WIN32
        if (codes[i] >= 1012 && codes[i] <= 1014) {
            CHECK_INT(rc, CC_ERR_PROTOCOL);
            CHECK_INT(cc_net_ws_recv(ws, 100, &m), CC_ERR_CLOSED);
            cc_net_ws_free(ws);
            testsrv_stop(s, NULL);
            continue;
        }
#endif
        CHECK_INT(rc, 0);
        if (rc == 0) {
            CHECK_INT(m.type, CC_NET_WS_CLOSE);
            CHECK_INT(m.close_code, codes[i]);
            CHECK_STR((const char *)m.data, "restart");
        }
        cc_net_ws_free(ws);
        testsrv_stop(s, NULL);
    }
    testsrv_close_code = 1012;
    cc_net_destroy(n);
}

/* 握手超时设得很短（500 ms），之后空闲 2.5 秒：连接不能因请求超时设置被系统栈断开（长连接要求） */
void test_ws_idle_beyond_timeout(void) {
    cc_net *n = new_net();
    if (!n) return;
    int port = 0;
    testsrv *s = testsrv_start(SRV_WS_ECHO, &port);
    char url[128], err[256];
    url_for(url, sizeof url, "ws", port, "/ws");
    cc_net_ws *ws = NULL;
    int status = 0;
    CHECK_INT(cc_net_ws_connect(n, url, NULL, 500, 0, &ws, &status, err, sizeof err), 0);
    if (ws) {
        cc_net_ws_msg m;
        CHECK_INT(cc_net_ws_recv(ws, 3000, &m), 0); /* hello */
        CHECK_INT(cc_net_ws_recv(ws, 2500, &m), CC_ERR_TIMEOUT);
        CHECK_INT(cc_net_ws_send(ws, false, "still here", 10), 0);
        CHECK_INT(cc_net_ws_recv(ws, 3000, &m), 0);
        CHECK_STR(m.type == CC_NET_WS_TEXT ? (const char *)m.data : "", "still here");
        check_local_close(ws, 1000);
        cc_net_ws_free(ws);
    }
    testsrv_stop(s, NULL);
    cc_net_destroy(n);
}

/* 单个请求的取消（T070）：未开始就取消、进行中取消（对方不回应）、只影响自己那个请求、完成后再取消无影响 */
typedef struct {
    cc_net_cancel *c;
    int delay_ms;
} cancel_job;

static void cancel_later(void *p) {
    cancel_job *j = (cancel_job *)p;
    cc_sleep_ms((uint32_t)j->delay_ms);
    cc_net_cancel_fire(j->c);
}

typedef struct {
    cc_net *n;
    const char *url;
    int rc;
    uint64_t ms;
} silent_job;

static void silent_request(void *p) {
    silent_job *j = (silent_job *)p;
    cc_net_req q = { 0 };
    q.url = j->url;
    q.timeout_ms = 1500;
    cc_net_resp r;
    uint64_t t0 = cc_now_ms();
    j->rc = cc_net_http(j->n, &q, &r);
    j->ms = cc_now_ms() - t0;
    cc_net_resp_free(&r);
}

void test_net_cancel(void) {
    cc_net *n = new_net();
    if (!n) return;
    int port = 0;
    char url[128];
    testsrv *s = testsrv_start(SRV_SILENT, &port);
    url_for(url, sizeof url, "http", port, "/hang");

    /* 已取消的令牌：不发请求，立即返回 */
    cc_net_cancel *c = cc_net_cancel_new();
    CHECK(c != NULL);
    cc_net_cancel_fire(c);
    cc_net_cancel_fire(c); /* 可重复 */
    CHECK(cc_net_cancel_fired(c));
    cc_net_req q = { 0 };
    q.url = url;
    q.timeout_ms = 10000;
    q.cancel = c;
    cc_net_resp r;
    uint64_t t0 = cc_now_ms();
    CHECK_INT(cc_net_http(n, &q, &r), CC_ERR_ABORTED);
    CHECK(cc_now_ms() - t0 < 200);
    cc_net_resp_free(&r);
    cc_net_cancel_free(c);

    /* 进行中取消：对方一直不回应，300 ms 后取消；同时另一个没有令牌的请求按自己的 1.5 s 超时结束 */
    silent_job other = { n, url, 0, 0 };
    cc_thread ot;
    CHECK_INT(cc_thread_start(&ot, silent_request, &other), 0);
    c = cc_net_cancel_new();
    cancel_job job = { c, 300 };
    cc_thread t;
    CHECK_INT(cc_thread_start(&t, cancel_later, &job), 0);
    q.cancel = c;
    t0 = cc_now_ms();
    int rc = cc_net_http(n, &q, &r);
    uint64_t ms = cc_now_ms() - t0;
    printf("  进行中取消：rc=%d，用时 %llu ms（%s）\n", rc, (unsigned long long)ms, r.error);
    CHECK_INT(rc, CC_ERR_ABORTED);
    CHECK_STR(r.error, "已取消");
    CHECK(ms >= 250 && ms < 3000);
    cc_net_resp_free(&r);
    cc_thread_join(&t);
    cc_net_cancel_free(c);
    cc_thread_join(&ot);
    CHECK_INT(other.rc, CC_ERR_TIMEOUT); /* 另一个请求不受影响 */
    CHECK(other.ms >= 1200);
    testsrv_stop(s, NULL);

    /* 完成之后再取消：无影响；同一个网络会话之后照常可用 */
    s = testsrv_start(SRV_HTTP_OK, &port);
    url_for(url, sizeof url, "http", port, "/ok");
    c = cc_net_cancel_new();
    q.url = url;
    q.cancel = c;
    CHECK_INT(cc_net_http(n, &q, &r), 0);
    CHECK_INT(r.status, 200);
    cc_net_resp_free(&r);
    cc_net_cancel_fire(c);
    q.cancel = NULL;
    CHECK_INT(cc_net_http(n, &q, &r), 0);
    CHECK_INT(r.status, 200);
    cc_net_resp_free(&r);
    cc_net_cancel_free(c);
    testsrv_stop(s, NULL);
    cc_net_cancel_free(NULL);
    CHECK(!cc_net_cancel_fired(NULL));
    cc_net_destroy(n);
}
