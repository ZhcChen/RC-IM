/* 撤回删除联调探针（022 T084，命令行，不开窗口）：对本机 API 走一遍单条 / 批量撤回、对方撤回的实时更新、仅自己删除、
 * 离线期间对方撤回后重连对账、peer-events（未开通）、删除聊天。
 * 用法：core_md_probe <API 基址> <数据目录>
 *   例：core_md_probe http://127.0.0.1:8010 .claude/scratch/md-probe
 * 注册两个一次性账号（t084a / t084b + 随机数字），密码随机生成、不打印。核心登录 A（WS 经探针内的 TCP 中继，断开中继 = 断网）；
 * A 的另一设备会话建群并发消息，B 的会话发消息、撤回。只用于本项目自己的开发环境（本机 API）。全部通过时退出码 0。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/api.h"
#include "../src/auth.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/net.h"
#include "../src/thread.h"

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

static void relay_pump(void *p) {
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
        if (cc_thread_start(&r->th[r->nth], relay_pump, pp) == 0)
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

/* ---- 核心事件 ---- */

static cc_core *g_c;
static char g_room[64];

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char payload[2048];
} evr;
static evr g_ev[4096];
static int g_nev;

static void ev_pump(void) {
    const cc_event *v;
    size_t n = cc_events_poll(g_c, &v);
    for (size_t i = 0; i < n && g_nev < 4096; i++) {
        evr *e = &g_ev[g_nev++];
        e->kind = v[i].kind;
        e->req = v[i].req;
        e->code = v[i].code;
        snprintf(e->payload, sizeof e->payload, "%s", v[i].payload_json ? v[i].payload_json : "");
        if (v[i].kind == CC_EV_FAILED)
            printf("        失败事件 req=%llu code=%d %s\n", (unsigned long long)v[i].req, v[i].code, v[i].message ? v[i].message : "");
    }
}

#define UNTIL(expr, ms)                               \
    do {                                              \
        uint64_t end_ = cc_now_ms() + (uint64_t)(ms); \
        for (;;) {                                    \
            ev_pump();                                \
            if ((expr) || cc_now_ms() >= end_) break; \
            cc_sleep_ms(10);                          \
        }                                             \
    } while (0)

static int find_req(cc_req r) {
    for (int i = 0; i < g_nev; i++)
        if (g_ev[i].req == r && (g_ev[i].kind == CC_EV_DONE || g_ev[i].kind == CC_EV_FAILED)) return i;
    return -1;
}

static int wait_req(cc_req r) {
    if (!r) return -1;
    UNTIL(find_req(r) >= 0, 15000);
    return find_req(r);
}

static bool done_ok(cc_req r) {
    int i = wait_req(r);
    return i >= 0 && g_ev[i].kind == CC_EV_DONE;
}

static int count_resync(int code) {
    int n = 0;
    for (int i = 0; i < g_nev; i++)
        if (g_ev[i].kind == CC_EV_WS_RESYNC && g_ev[i].req == CC_WS_SESSION && g_ev[i].code == code) n++;
    return n;
}

typedef struct {
    bool found, deleted;
    int kind;
    char content[128];
} mi;

static mi tl(const char *id) {
    mi m;
    memset(&m, 0, sizeof m);
    const cc_timeline_view *v = cc_timeline_acquire(g_c, g_room);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_message *x = &v->items[i].msg;
        if (!x->id || strcmp(x->id, id) != 0) continue;
        m.found = true;
        m.deleted = x->is_deleted;
        m.kind = cc_msg_deleted_kind(g_c, x);
        snprintf(m.content, sizeof m.content, "%s", x->content ? x->content : "");
    }
    cc_timeline_release(v);
    return m;
}

static size_t tl_n(void) {
    const cc_timeline_view *v = cc_timeline_acquire(g_c, g_room);
    size_t n = v ? v->count : 0;
    cc_timeline_release(v);
    return n;
}

static bool call(cc_auth *a, const char *method, const char *path, const char *json, const char *key, char *out, size_t cap,
                 char *body_out, size_t bcap) {
    cc_api_req rq;
    memset(&rq, 0, sizeof rq);
    rq.method = method;
    rq.path = path;
    rq.json = json;
    cc_api_kv lim = { "limit", "50" };
    if (strcmp(method, "GET") == 0) {
        rq.query = &lim;
        rq.nquery = 1;
    }
    cc_api_result r;
    bool ok = cc_auth_call(a, &rq, &r, 0) == 0;
    if (ok && key) {
        const cj_val *obj = cj_obj_get(r.payload, "room") ? cj_obj_get(r.payload, "room")
                            : cj_obj_get(r.payload, "message") ? cj_obj_get(r.payload, "message")
                                                               : r.payload;
        const char *id = cj_get_str(cj_obj_get(obj, key));
        ok = id != NULL;
        if (id) snprintf(out, cap, "%s", id);
    }
    if (ok && body_out) snprintf(body_out, bcap, "%s", r.body ? r.body : "");
    if (!ok) printf("        请求失败 %s %s：HTTP %ld %s\n", method, path, r.status, r.message);
    cc_api_result_free(&r);
    return ok;
}

static bool send_msg(cc_auth *a, const char *text, char *id, size_t cap) {
    char path[128], body[128];
    snprintf(path, sizeof path, "/rooms/%s/messages", g_room);
    snprintf(body, sizeof body, "{\"content\":\"%s\"}", text);
    bool ok = call(a, "POST", path, body, "id", id, cap, NULL, 0);
    cc_sleep_ms(300);
    return ok;
}

static void on_end(void *ctx, int reason, const char *msg) {
    (void)ctx;
    printf("        旁路会话结束 reason=%d %s\n", reason, msg ? msg : "");
}

static bool reg_login(cc_auth *a, const char *acc, char *uid) {
    uint8_t rnd[8];
    char pw[40];
    cc_random_bytes(rnd, sizeof rnd);
    cc_hex_lower(rnd, 8, pw);
    strcat(pw, "Aa1");
    cc_api_result r;
    bool ok = cc_auth_do_register(a, acc, pw, NULL, NULL, &r) == 0;
    cc_api_result_free(&r);
    if (ok) {
        ok = cc_auth_do_login(a, acc, pw, NULL, &r) == 0;
        cc_api_result_free(&r);
    }
    memset(pw, 0, sizeof pw);
    char *tok = NULL;
    uint64_t sess = 0, gen = 0;
    if (ok && cc_auth_token_snapshot(a, &tok, &sess, &gen, uid) && tok) {
        memset(tok, 0, strlen(tok));
        free(tok);
    }
    return ok && uid[0];
}

/* 旁路会话（A 的另一设备）看到的消息列表 */
static bool server_list(cc_auth *a, char *out, size_t cap) {
    char path[160];
    snprintf(path, sizeof path, "/rooms/%s/messages", g_room);
    return call(a, "GET", path, NULL, NULL, NULL, 0, out, cap);
}

int main(int argc, char **argv) {
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    if (argc < 3) {
        fprintf(stderr, "用法：%s <API 基址> <数据目录>\n", argv[0]);
        return 2;
    }
    const char *base = argv[1];
    int up_port = strncmp(base, "http://127.0.0.1:", 17) == 0 ? atoi(base + 17) : 0;
    if (up_port <= 0) {
        fprintf(stderr, "只支持本机 API：http://127.0.0.1:<端口>\n");
        return 2;
    }
    relay rl;
    if (!relay_start(&rl, up_port)) return 2;
    char ws[128];
    snprintf(ws, sizeof ws, "ws://127.0.0.1:%d/ws", rl.port); /* WS 走中继（断开中继 = 断网），HTTP 直连 */
    printf("%s\nAPI %s，WS %s（中继 → %d）\n", cc_version(), base, ws, up_port);
    cc_path_remove_tree(argv[2]);
    if (cc_path_mkdirs(argv[2]) != 0) return 2;

    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = ws;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "zh-Hans";
    cfg.data_dir = argv[2];
    g_c = cc_core_create(&cfg);
    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "Chatly-probe/0" };
    char err[256] = "";
    cc_net *n = cc_net_create(&nc, err, sizeof err);
    cc_api_config acfg = { base, "zh-Hans", "macos", "4.2.0", NULL };
    cc_api *api = n ? cc_api_create(n, &acfg) : NULL;
    cc_auth *adev = api ? cc_auth_create(api, "Mac", "macos", on_end, NULL) : NULL; /* A 的另一设备 */
    cc_auth *bdev = api ? cc_auth_create(api, "Mac", "macos", on_end, NULL) : NULL; /* B */
    if (!g_c || !adev || !bdev) {
        fprintf(stderr, "初始化失败：%s %s\n", cc_last_error(), err);
        return 2;
    }

    uint8_t rnd[12];
    cc_random_bytes(rnd, sizeof rnd);
    unsigned tag = (unsigned)((rnd[0] << 16 | rnd[1] << 8 | rnd[2]) % 1000000);
    char acc_a[64], acc_b[64], pw[40], uid_b[64] = "";
    snprintf(acc_a, sizeof acc_a, "t084a%u", tag);
    snprintf(acc_b, sizeof acc_b, "t084b%u", tag);
    printf("账号 %s / %s\n", acc_a, acc_b);
    cc_hex_lower(rnd + 3, 8, pw);
    strcat(pw, "Aa1");
    EXPECT(done_ok(cc_auth_register(g_c, acc_a, pw, acc_a)), "核心注册并登录 A");
    cc_api_result r;
    EXPECT(cc_auth_do_login(adev, acc_a, pw, NULL, &r) == 0, "A 的另一设备登录");
    cc_api_result_free(&r);
    memset(pw, 0, sizeof pw);
    EXPECT(reg_login(bdev, acc_b, uid_b), "注册并登录 B");
    char body[512], resp[16384];
    snprintf(body, sizeof body, "{\"name\":\"t084 probe\",\"room_type\":\"group\",\"member_ids\":[\"%s\"]}", uid_b);
    EXPECT(call(adev, "POST", "/rooms", body, "id", g_room, sizeof g_room, NULL, 0), "A 建群拉 B");
    printf("        房间 %s\n", g_room);
    EXPECT(cc_ws_start(g_c) == 0, "核心启动 WS（经中继）");
    UNTIL(count_resync(0) > 0, 10000);
    EXPECT(count_resync(0) > 0, "WS 就绪");
    EXPECT(done_ok(cc_chat_list_sync(g_c)), "同步会话列表");

    char a1[64], a2[64], a3[64], b1[64], b2[64], b3[64], b4[64], a4[64];
    EXPECT(send_msg(adev, "t084 a1", a1, sizeof a1) && send_msg(adev, "t084 a2", a2, sizeof a2) &&
               send_msg(adev, "t084 a3", a3, sizeof a3),
           "A（另一设备）发 3 条");
    EXPECT(send_msg(bdev, "t084 b1", b1, sizeof b1) && send_msg(bdev, "t084 b2", b2, sizeof b2) &&
               send_msg(bdev, "t084 b3", b3, sizeof b3) && send_msg(bdev, "t084 b4", b4, sizeof b4),
           "B 发 4 条");
    EXPECT(done_ok(cc_timeline_open(g_c, g_room)), "A 打开会话");
    UNTIL(tl(b4).found && tl(a1).found, 8000);
    EXPECT(tl(a1).found && tl(b4).found, "时间线里有 a1..b4");

    /* 1. 单条撤回（自己的消息） */
    const char *one[1] = { a1 };
    cc_req q = cc_msg_recall(g_c, g_room, one, 1);
    int i = wait_req(q);
    EXPECT(i >= 0 && g_ev[i].kind == CC_EV_DONE && strstr(g_ev[i].payload, a1), "单条撤回 a1 完成");
    if (i >= 0) printf("        %s\n", g_ev[i].payload);
    mi m = tl(a1);
    EXPECT(m.found && m.deleted && !m.content[0] && m.kind == CC_MSG_DEL_RECALLED, "a1 变占位（无原文，分类 RECALLED）");
    EXPECT(server_list(adev, resp, sizeof resp) && !strstr(resp, "t084 a1"), "服务端：A 的另一设备拿不到 a1 原文");

    /* 2. 批量撤回：自己的 a2 + 成员 b1（群主） */
    const char *two[2] = { a2, b1 };
    q = cc_msg_recall(g_c, g_room, two, 2);
    i = wait_req(q);
    EXPECT(i >= 0 && g_ev[i].kind == CC_EV_DONE && strstr(g_ev[i].payload, a2), "批量撤回完成，a2 已撤回");
    if (i >= 0) printf("        %s\n", g_ev[i].payload);
    bool b1_recalled = i >= 0 && strstr(g_ev[i].payload, "\"recalled_ids\":[") &&
                       strstr(strstr(g_ev[i].payload, "\"recalled_ids\":["), b1) &&
                       (!strstr(g_ev[i].payload, "\"skipped\":[") ||
                        strstr(g_ev[i].payload, b1) < strstr(g_ev[i].payload, "\"skipped\":["));
    EXPECT(tl(a2).deleted, "a2 变占位");
    EXPECT(b1_recalled ? tl(b1).deleted : !tl(b1).deleted, b1_recalled ? "b1 被群主撤回，变占位" : "b1 跳过，未改动");

    /* 3. B 撤回 b2 → A 实时收到 message_update */
    char path[256];
    snprintf(path, sizeof path, "/rooms/%s/messages/%s", g_room, b2);
    EXPECT(call(bdev, "DELETE", path, NULL, NULL, NULL, 0, NULL, 0), "B 撤回 b2");
    UNTIL(tl(b2).deleted, 8000);
    m = tl(b2);
    EXPECT(m.deleted && !m.content[0], "A 实时收到：b2 变占位、无原文");

    /* 4. 仅自己删除 b3 */
    const char *three[1] = { b3 };
    q = cc_msg_hide(g_c, g_room, three, 1);
    i = wait_req(q);
    EXPECT(i >= 0 && g_ev[i].kind == CC_EV_DONE && strstr(g_ev[i].payload, b3) && strstr(g_ev[i].payload, "\"local_only\":false"),
           "隐藏 b3 完成（服务端）");
    if (i >= 0) printf("        %s\n", g_ev[i].payload);
    EXPECT(!tl(b3).found, "A 的时间线没有 b3");
    EXPECT(server_list(adev, resp, sizeof resp) && !strstr(resp, b3), "服务端：A 的另一设备列表里也没有 b3");
    EXPECT(server_list(bdev, resp, sizeof resp) && strstr(resp, b3), "服务端：B 仍能看到 b3");

    /* 5. 离线对账：断开中继 → B 撤回 b4、A 另一设备发 a4 → 恢复 → 重连补拉 + 对账 */
    int rs1 = count_resync(1);
    st(&rl.listen_on, 0);
    __atomic_add_fetch(&rl.kill_gen, 1, __ATOMIC_ACQ_REL);
    cc_sleep_ms(1500);
    snprintf(path, sizeof path, "/rooms/%s/messages/%s", g_room, b4);
    EXPECT(call(bdev, "DELETE", path, NULL, NULL, NULL, 0, NULL, 0), "断线期间 B 撤回 b4");
    EXPECT(send_msg(adev, "t084 a4", a4, sizeof a4), "断线期间 A 另一设备发 a4");
    cc_sleep_ms(500);
    ev_pump();
    EXPECT(tl(b4).found && !tl(b4).deleted && !tl(a4).found, "断线期间核心没有收到推送（b4 原样、没有 a4）");
    st(&rl.listen_on, 1);
    cc_sleep_ms(200);
    cc_ws_reconnect_now(g_c, CC_WS_NOW_NETWORK);
    UNTIL(count_resync(1) > rs1, 15000);
    EXPECT(count_resync(1) > rs1, "重连就绪（需要补拉）");
    UNTIL(tl(a4).found && (!tl(b4).found || tl(b4).deleted), 10000);
    EXPECT(tl(a4).found, "补拉拿到 a4");
    m = tl(b4);
    printf("        b4：found=%d deleted=%d\n", m.found, m.deleted);
    EXPECT(!m.found || (m.deleted && !m.content[0]), "对账：b4 从窗口删除或变占位");

    /* 6. peer-events：未开通不请求，显示为空 */
    q = cc_peer_events_load(g_c, g_room);
    i = wait_req(q);
    EXPECT(i >= 0 && g_ev[i].kind == CC_EV_DONE && strstr(g_ev[i].payload, "\"events\":[]"), "peer-events（未开通）为空");

    /* 7. 删除聊天：群聊为对方删除被拒；仅自己删除成功并清空窗口 */
    q = cc_chat_delete(g_c, g_room, true, false);
    i = wait_req(q);
    EXPECT(i >= 0 && g_ev[i].kind == CC_EV_FAILED, "群聊“同时为对方删除”被拒");
    if (i >= 0) printf("        code=%d %s\n", g_ev[i].code, g_ev[i].payload);
    q = cc_chat_delete(g_c, g_room, false, false);
    i = wait_req(q);
    EXPECT(i >= 0 && g_ev[i].kind == CC_EV_DONE && strstr(g_ev[i].payload, "\"deleted_at\""), "删除聊天（仅自己）完成");
    if (i >= 0) printf("        %s\n", g_ev[i].payload);
    UNTIL(tl_n() == 0, 3000);
    EXPECT(tl_n() == 0, "窗口清空");
    EXPECT(server_list(adev, resp, sizeof resp) && !strstr(resp, "t084 a3"), "服务端：A 的另一设备也看不到删除前的消息");
    EXPECT(server_list(bdev, resp, sizeof resp) && strstr(resp, "t084 a3"), "服务端：B 仍能看到");

    EXPECT(done_ok(cc_auth_logout(g_c)), "核心退出登录");
    cc_core_destroy(g_c);
    cc_auth_destroy(adev);
    cc_auth_destroy(bdev);
    cc_api_destroy(api);
    cc_net_destroy(n);
    relay_stop(&rl);
    printf("%s：%d 项失败\n", g_fail ? "未通过" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}
