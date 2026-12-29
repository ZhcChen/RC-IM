/* WebSocket 会话联调探针（022 T076，命令行，不开窗口）：对真实 API 走一遍 WS 鉴权就绪、服务端推送分发、空闲保活（心跳）、
 * 令牌失效后 auth 被拒 → 单飞刷新 → 重连、断网退避与恢复（含“需要补拉”）、静默断网的心跳超时检测、
 * 匿名扫码订阅收 qr_status_changed，以及撤销当前设备后服务端 1008 关闭 → 停止。
 * 用法：core_ws_probe <API 基址> [macos|windows]
 *   例：core_ws_probe http://127.0.0.1:8010 macos
 * 只注册一个一次性账号（t076p + 随机数字），密码随机生成、不打印；只用于本项目自己的开发环境（本机 API）。
 * 断网用探针内部的 TCP 中继模拟（关监听与连接 = 断网，继续连着但不转发 = 静默断网），不改系统网络与代理设置。
 * 全部通过时退出码 0。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../include/chatly_model.h"
#include "../src/api.h"
#include "../src/auth.h"
#include "../src/crypto.h"
#include "../src/net.h"
#include "../src/thread.h"
#include "../src/ws_session.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define close_sock closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define close_sock close
#endif

static int g_fail;
#define EXPECT(cond, what)                                  \
    do {                                                    \
        bool ok_ = (cond);                                  \
        printf("%s %s\n", ok_ ? "[ok]  " : "[FAIL]", what); \
        fflush(stdout);                                     \
        if (!ok_) g_fail++;                                 \
    } while (0)

static int ld(int *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void st(int *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }

/* ---- TCP 中继：127.0.0.1:随机端口 → API ---- */

#define RELAY_MAX 64
typedef struct {
    int up_port;
    int port;
    int stop;
    int listen_on; /* 1 监听，0 关掉监听（断网） */
    int hole;      /* 1：连接保持但数据丢弃（静默断网） */
    int kill_gen;  /* 加一：断开现有连接 */
    int c2s_bytes; /* 客户端 → 服务端累计字节 */
    int accepted;
    cc_thread acc;
    cc_thread th[RELAY_MAX];
    int nth;
} relay;

typedef struct {
    relay *r;
    sock_t a, b;
    int gen;
} pipe_t;

static sock_t listen_on(int *port) {
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == BAD_SOCK) return BAD_SOCK;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((unsigned short)*port);
    if (bind(s, (struct sockaddr *)&sa, sizeof sa) != 0 || listen(s, 16) != 0) {
        close_sock(s);
        return BAD_SOCK;
    }
    socklen_t sl = sizeof sa;
    getsockname(s, (struct sockaddr *)&sa, &sl);
    *port = ntohs(sa.sin_port);
    return s;
}

static sock_t dial(int port) {
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == BAD_SOCK) return BAD_SOCK;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((unsigned short)port);
    if (connect(s, (struct sockaddr *)&sa, sizeof sa) != 0) {
        close_sock(s);
        return BAD_SOCK;
    }
    return s;
}

static void pump(void *p) {
    pipe_t *pp = (pipe_t *)p;
    relay *r = pp->r;
    char buf[16384];
    for (;;) {
        if (ld(&r->stop) || ld(&r->kill_gen) != pp->gen) break;
        fd_set set;
        FD_ZERO(&set);
        FD_SET(pp->a, &set);
        FD_SET(pp->b, &set);
        struct timeval tv = { 0, 50000 };
        int mx = (int)(pp->a > pp->b ? pp->a : pp->b);
        int n = select(mx + 1, &set, NULL, NULL, &tv);
        if (n < 0) break;
        if (n == 0) continue;
        bool done = false;
        for (int dir = 0; dir < 2 && !done; dir++) {
            sock_t from = dir == 0 ? pp->a : pp->b, to = dir == 0 ? pp->b : pp->a;
            if (!FD_ISSET(from, &set)) continue;
            int k = (int)recv(from, buf, sizeof buf, 0);
            if (k <= 0) {
                done = true;
                break;
            }
            if (ld(&r->hole)) continue; /* 静默断网：读走丢掉 */
            if (dir == 0) __atomic_add_fetch(&r->c2s_bytes, k, __ATOMIC_ACQ_REL);
            int off = 0;
            while (off < k) {
                int w = (int)send(to, buf + off, k - off, 0);
                if (w <= 0) {
                    done = true;
                    break;
                }
                off += w;
            }
        }
        if (done) break;
    }
    close_sock(pp->a);
    close_sock(pp->b);
    free(pp);
}

static void acceptor(void *p) {
    relay *r = (relay *)p;
    sock_t lst = BAD_SOCK;
    while (!ld(&r->stop)) {
        if (ld(&r->listen_on) && lst == BAD_SOCK) {
            int port = r->port;
            lst = listen_on(&port);
            if (lst == BAD_SOCK) {
                cc_sleep_ms(50);
                continue;
            }
        } else if (!ld(&r->listen_on) && lst != BAD_SOCK) {
            close_sock(lst);
            lst = BAD_SOCK;
        }
        if (lst == BAD_SOCK) {
            cc_sleep_ms(50);
            continue;
        }
        fd_set set;
        FD_ZERO(&set);
        FD_SET(lst, &set);
        struct timeval tv = { 0, 50000 };
        if (select((int)lst + 1, &set, NULL, NULL, &tv) <= 0) continue;
        sock_t a = accept(lst, NULL, NULL);
        if (a == BAD_SOCK) continue;
        sock_t b = dial(r->up_port);
        pipe_t *pp = (pipe_t *)malloc(sizeof *pp);
        if (b == BAD_SOCK || !pp || r->nth >= RELAY_MAX) {
            close_sock(a);
            if (b != BAD_SOCK) close_sock(b);
            free(pp);
            continue;
        }
        pp->r = r;
        pp->a = a;
        pp->b = b;
        pp->gen = ld(&r->kill_gen);
        __atomic_add_fetch(&r->accepted, 1, __ATOMIC_ACQ_REL);
        if (cc_thread_start(&r->th[r->nth], pump, pp) == 0)
            r->nth++;
        else {
            close_sock(a);
            close_sock(b);
            free(pp);
        }
    }
    if (lst != BAD_SOCK) close_sock(lst);
}

static bool relay_start(relay *r, int up_port) {
    memset(r, 0, sizeof *r);
    r->up_port = up_port;
    sock_t probe = listen_on(&r->port); /* 先拿一个空闲端口，再交给接收线程 */
    if (probe == BAD_SOCK) return false;
    close_sock(probe);
    r->listen_on = 1;
    return cc_thread_start(&r->acc, acceptor, r) == 0;
}

static void relay_stop(relay *r) {
    st(&r->stop, 1);
    cc_thread_join(&r->acc);
    for (int i = 0; i < r->nth; i++) cc_thread_join(&r->th[i]);
}

/* ---- 会话回调记录 ---- */

#define LOG_MAX 512
typedef struct {
    int what; /* 0 状态，1 事件，2 就绪 */
    int channel, a, b;
    char text[200];
} rec;

static cc_mutex g_mu;
static rec g_log[LOG_MAX];
static int g_n;

static void add(int what, int ch, int a, int b, const char *text) {
    cc_mutex_lock(&g_mu);
    if (g_n < LOG_MAX) {
        rec *x = &g_log[g_n++];
        x->what = what;
        x->channel = ch;
        x->a = a;
        x->b = b;
        snprintf(x->text, sizeof x->text, "%s", text ? text : "");
    }
    cc_mutex_unlock(&g_mu);
}

static void h_state(void *ctx, int ch, const cc_ws_status *s) {
    (void)ctx;
    printf("        [ch%d] state=%d attempt=%d delay=%u stop=%d close=%d err=%d %s\n", ch, s->state, s->attempt,
           (unsigned)s->delay_ms, s->stop_reason, s->close_code, s->error, s->message);
    fflush(stdout);
    add(0, ch, s->state, s->state == CC_WS_STATE_STOPPED ? s->stop_reason : s->attempt, s->message);
}
static void h_event(void *ctx, int ch, int kind, const char *text, size_t len, const cj_val *root) {
    (void)ctx;
    (void)root;
    char t[200];
    snprintf(t, sizeof t, "%.*s", (int)(len < 190 ? len : 190), text);
    printf("        [ch%d] event %s %s\n", ch, cc_ws_event_kind_name((cc_ws_event_kind)kind), t);
    fflush(stdout);
    add(1, ch, kind, 0, text);
}
static void h_ready(void *ctx, int ch, bool reconnect) {
    (void)ctx;
    printf("        [ch%d] ready reconnect=%d\n", ch, reconnect);
    fflush(stdout);
    add(2, ch, reconnect, 0, NULL);
}

/* 从下标 from 起找一条记录；b < -1 表示不比较 b。找到返回下标，否则 -1 */
static int find(int from, int what, int ch, int a, int b) {
    int r = -1;
    cc_mutex_lock(&g_mu);
    for (int i = from; i < g_n && r < 0; i++)
        if (g_log[i].what == what && g_log[i].channel == ch && g_log[i].a == a && (b < -1 || g_log[i].b == b)) r = i;
    cc_mutex_unlock(&g_mu);
    return r;
}
static int mark(void) {
    cc_mutex_lock(&g_mu);
    int n = g_n;
    cc_mutex_unlock(&g_mu);
    return n;
}
/* 最多等 ms 直到 find 命中 */
static int wait_rec(int from, int what, int ch, int a, int b, int ms) {
    uint64_t end = cc_now_ms() + (uint64_t)ms;
    int i;
    while ((i = find(from, what, ch, a, b)) < 0 && cc_now_ms() < end) cc_sleep_ms(50);
    return i;
}
static int count(int from, int what, int ch, int a) {
    int k = 0;
    cc_mutex_lock(&g_mu);
    for (int i = from; i < g_n; i++) k += g_log[i].what == what && g_log[i].channel == ch && g_log[i].a == a;
    cc_mutex_unlock(&g_mu);
    return k;
}

static int g_end_calls;
static void on_end(void *ctx, int reason, const char *msg) {
    (void)ctx;
    printf("        会话结束回调 reason=%d %s\n", reason, msg);
    g_end_calls++;
}

/* GET /auth/devices 里当前未撤销的设备 */
static bool current_device(cc_auth *a, char *id, size_t cap) {
    cc_api_req q = { 0 };
    q.path = "/auth/devices";
    cc_api_result r;
    bool found = false;
    if (cc_auth_call(a, &q, &r, 0) == 0 && cj_is_arr(r.payload)) {
        for (size_t i = 0; i < cj_arr_size(r.payload); i++) {
            cj_val *d = cj_arr_get(r.payload, i);
            cj_val *rev = cj_obj_get(d, "revokedAt");
            const char *did = cj_get_str(cj_obj_get(d, "deviceId"));
            if (cj_get_bool(cj_obj_get(d, "isCurrent")) && (!rev || cj_is_null(rev)) && did) {
                snprintf(id, cap, "%s", did);
                found = true;
            }
        }
    }
    cc_api_result_free(&r);
    return found;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "用法：%s <API 基址> [macos|windows]\n", argv[0]);
        return 2;
    }
#ifdef _WIN32
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    cc_mutex_init(&g_mu);
    const char *base = argv[1];
    const char *plat = argc > 2 ? argv[2] : "macos";
    const char *devname = strcmp(plat, "windows") == 0 ? "Windows" : "Mac";
    const char *hp = strstr(base, "://");
    const char *colon = hp ? strrchr(hp + 3, ':') : NULL;
    int up_port = colon ? atoi(colon + 1) : 0;
    if (strncmp(base, "http://127.0.0.1:", 17) != 0 || up_port <= 0) {
        fprintf(stderr, "只支持本机 API：http://127.0.0.1:<端口>\n");
        return 2;
    }
    printf("%s\nAPI %s，平台 %s\n", cc_version(), base, plat);

    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "Chatly-probe/0" };
    char err[256] = "";
    cc_net *n = cc_net_create(&nc, err, sizeof err);
    cc_api_config acfg = { base, "zh-Hans", plat, "4.2.0", NULL };
    cc_api *api = n ? cc_api_create(n, &acfg) : NULL;
    cc_auth *a = api ? cc_auth_create(api, devname, plat, on_end, NULL) : NULL;
    relay rl;
    if (!a || !relay_start(&rl, up_port)) {
        fprintf(stderr, "初始化失败：%s\n", err);
        return 2;
    }
    printf("中继 127.0.0.1:%d → %d\n", rl.port, up_port);

    /* 一次性账号 */
    uint8_t rnd[12];
    cc_random_bytes(rnd, sizeof rnd);
    char acc[64], pw[64];
    snprintf(acc, sizeof acc, "t076p%u", (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000));
    cc_hex_lower(rnd + 3, 8, pw);
    strcat(pw, "Aa1");
    printf("账号 %s\n", acc);
    cc_api_result r;
    EXPECT(cc_auth_do_register(a, acc, pw, NULL, NULL, &r) == 0, "注册一次性账号");
    cc_api_result_free(&r);
    EXPECT(cc_auth_do_login(a, acc, pw, NULL, &r) == 0, "登录");
    cc_api_result_free(&r);
    memset(pw, 0, sizeof pw);

    char ws_url[128];
    snprintf(ws_url, sizeof ws_url, "ws://127.0.0.1:%d/ws", rl.port);
    cc_wss_config wc;
    memset(&wc, 0, sizeof wc);
    wc.net = n;
    wc.auth = a;
    wc.ws_url = ws_url;
    wc.platform = plat;
    wc.version = "4.2.0";
    wc.build = "1";
    wc.channel = CC_WS_SESSION;
    wc.hooks.on_state = h_state;
    wc.hooks.on_event = h_event;
    wc.hooks.on_ready = h_ready;
    cc_wss *w = cc_wss_create(&wc);
    cc_ws_status s;

    /* 1. 鉴权就绪 */
    int m = mark();
    uint64_t t0 = cc_now_ms();
    EXPECT(cc_wss_start(w) == 0, "开始连接");
    EXPECT(wait_rec(m, 2, CC_WS_SESSION, 0, -2, 10000) >= 0, "鉴权就绪（第一次连上，不需要补拉）");
    printf("        用时 %llu ms\n", (unsigned long long)(cc_now_ms() - t0));
    cc_wss_status(w, &s);
    EXPECT(s.state == CC_WS_STATE_READY && s.conn_id[0] && s.connects == 1, "状态 READY，有 conn_id");

    /* 2. 服务端推送：新建聊天分组 → chat_folders_update */
    m = mark();
    cc_api_req fq = { 0 };
    fq.method = "POST";
    fq.path = "/chat-folders";
    fq.json = "{\"name\":\"t076\"}";
    EXPECT(cc_auth_call(a, &fq, &r, 0) == 0, "POST /chat-folders");
    if (r.fail) printf("        status=%ld %s\n", r.status, r.message);
    cc_api_result_free(&r);
    EXPECT(wait_rec(m, 1, CC_WS_SESSION, CC_WSE_CHAT_FOLDERS_UPDATE, -2, 5000) >= 0, "收到 chat_folders_update 推送");

    /* 3. 空闲 20 s：心跳保活（15 s 一次 ping），连接不断 */
    cc_wss_set_foreground(w, false);
    cc_sleep_ms(500);
    cc_wss_set_foreground(w, true);
    m = mark();
    int b0 = ld(&rl.c2s_bytes);
    cc_sleep_ms(20000);
    int b1 = ld(&rl.c2s_bytes);
    cc_wss_status(w, &s);
    printf("        空闲 20 s 内客户端上行 %d 字节\n", b1 - b0);
    EXPECT(s.state == CC_WS_STATE_READY && s.connects == 1 && count(m, 0, CC_WS_SESSION, CC_WS_STATE_WAITING) == 0,
           "空闲 20 s 仍就绪、没有重连");
    EXPECT(b1 - b0 > 0, "空闲期间发出了心跳帧");
    EXPECT(count(0, 1, CC_WS_SESSION, CC_WSE_ERROR) == 0, "presence 前后台切换没有引起服务端 error");

    /* 4. 令牌失效 → auth 被拒 → 单飞刷新 → 重连 */
    m = mark();
    int ref0 = cc_auth_refresh_count(a);
    cc_auth_debug_break_token(a);
    cc_wss_reconnect_now(w, CC_WS_NOW_RESUMED);
    EXPECT(wait_rec(m, 2, CC_WS_SESSION, 1, -2, 15000) >= 0, "令牌失效：刷新后重新就绪（需要补拉）");
    EXPECT(cc_auth_refresh_count(a) == ref0 + 1, "刷新了 1 次");
    cc_wss_status(w, &s);
    EXPECT(s.state == CC_WS_STATE_READY && count(m, 0, CC_WS_SESSION, CC_WS_STATE_STOPPED) == 0, "没有停止");

    /* 5. 断网（关中继监听与连接）→ 退避；恢复 → 网络变化入口立即重连 */
    m = mark();
    st(&rl.listen_on, 0);
    __atomic_add_fetch(&rl.kill_gen, 1, __ATOMIC_ACQ_REL);
    EXPECT(wait_rec(m, 0, CC_WS_SESSION, CC_WS_STATE_WAITING, 3, 20000) >= 0, "断网后退避重连到第 3 次");
    cc_mutex_lock(&g_mu);
    for (int i = m; i < g_n; i++)
        if (g_log[i].what == 0 && g_log[i].a == CC_WS_STATE_WAITING) printf("        退避 attempt=%d\n", g_log[i].b);
    cc_mutex_unlock(&g_mu);
    st(&rl.listen_on, 1);
    cc_sleep_ms(200);
    int m2 = mark();
    uint64_t t1 = cc_now_ms();
    cc_wss_reconnect_now(w, CC_WS_NOW_NETWORK);
    EXPECT(wait_rec(m2, 2, CC_WS_SESSION, 1, -2, 5000) >= 0, "网络恢复 + reconnect_now(NETWORK)：立即重新就绪（需要补拉）");
    printf("        恢复用时 %llu ms\n", (unsigned long long)(cc_now_ms() - t1));
    EXPECT(cc_now_ms() - t1 < 3000, "没有等完退避");

    /* 6. 静默断网（连接还在、数据被丢）→ 心跳超时检测 → 重连 */
    m = mark();
    uint64_t t2 = cc_now_ms();
    st(&rl.hole, 1);
    int iw = wait_rec(m, 0, CC_WS_SESSION, CC_WS_STATE_WAITING, -2, 30000);
    uint64_t dt = cc_now_ms() - t2;
    st(&rl.hole, 0);
    __atomic_add_fetch(&rl.kill_gen, 1, __ATOMIC_ACQ_REL);
    printf("        静默断网后 %llu ms 判定失效\n", (unsigned long long)dt);
    EXPECT(iw >= 0 && dt >= 8000 && dt <= 25000, "心跳超时判定失效（15 s 间隔 + 8 s 超时内）");
    EXPECT(wait_rec(m, 2, CC_WS_SESSION, 1, -2, 15000) >= 0, "恢复后重新就绪（需要补拉）");

    /* 7. 匿名扫码订阅（直连 API） */
    char direct[128];
    snprintf(direct, sizeof direct, "ws://127.0.0.1:%d/ws", up_port);
    cc_wss_config qc = wc;
    qc.auth = NULL;
    qc.ws_url = direct;
    qc.channel = CC_WS_QR;
    cc_wss *q = cc_wss_create(&qc);
    cc_api_req sq = { 0 };
    sq.method = "POST";
    sq.path = "/auth/qr/sessions";
    sq.json = "{}";
    char qr_id[64] = "";
    if (cc_api_call(api, &sq, &r) == 0 && r.payload) {
        const char *v = cj_get_str(cj_obj_get(r.payload, "qrId")); /* 响应是 camelCase */
        if (!v) v = cj_get_str(cj_obj_get(r.payload, "qr_id"));
        if (v) snprintf(qr_id, sizeof qr_id, "%s", v);
    } else {
        printf("        status=%ld %s\n", r.status, r.message);
    }
    cc_api_result_free(&r);
    EXPECT(qr_id[0], "创建扫码会话");
    m = mark();
    EXPECT(q && cc_wss_set_qr(q, qr_id) == 0, "匿名连接订阅 qr_id");
    EXPECT(wait_rec(m, 2, CC_WS_QR, 0, -2, 10000) >= 0, "匿名连接就绪");
    cc_sleep_ms(300); /* qrsubscribe 在就绪后发出，等服务端登记 */
    char cpath[128];
    snprintf(cpath, sizeof cpath, "/auth/qr/sessions/%s/cancel", qr_id);
    cc_api_req cq = { 0 };
    cq.method = "POST";
    cq.path = cpath;
    cq.json = "{}";
    EXPECT(cc_api_call(api, &cq, &r) == 0, "取消扫码会话");
    cc_api_result_free(&r);
    int iq = wait_rec(m, 1, CC_WS_QR, CC_WSE_QR_STATUS_CHANGED, -2, 5000);
    EXPECT(iq >= 0 && strstr(g_log[iq].text, "cancelled") != NULL, "匿名连接收到 qr_status_changed(cancelled)");
    cc_wss_stop(q, CC_WS_STOP_REQUESTED);
    cc_wss_destroy(q);

    /* 8. 撤销当前设备 → 服务端 error + 1008 关闭 → 停止 */
    char dev[80] = "";
    EXPECT(current_device(a, dev, sizeof dev), "取当前设备");
    char vpath[160];
    snprintf(vpath, sizeof vpath, "/auth/devices/%s/revoke", dev);
    cc_api_req vq = { 0 };
    vq.method = "POST";
    vq.path = vpath;
    m = mark();
    EXPECT(cc_auth_call(a, &vq, &r, 0) == 0, "撤销当前设备");
    cc_api_result_free(&r);
    int is = wait_rec(m, 0, CC_WS_SESSION, CC_WS_STATE_STOPPED, CC_WS_STOP_POLICY, 10000);
    EXPECT(is >= 0, "WS 以 1008 停止");
    if (is >= 0) printf("        原因说明：%s\n", g_log[is].text);
    cc_sleep_ms(3000);
    cc_wss_status(w, &s);
    EXPECT(s.state == CC_WS_STATE_STOPPED && count(is >= 0 ? is : m, 0, CC_WS_SESSION, CC_WS_STATE_CONNECTING) == 0,
           "停止后不再重连");

    /* 清理：清空本地会话（设备已撤销） */
    cc_wss_destroy(w);
    cc_auth_clear(a);
    relay_stop(&rl);
    cc_auth_destroy(a);
    cc_api_destroy(api);
    cc_net_destroy(n);
    printf("%s：%d 项失败（会话结束回调 %d 次）\n", g_fail ? "未通过" : "全部通过", g_fail, g_end_calls);
    return g_fail ? 1 : 0;
}
