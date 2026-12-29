/* 好友、申请、黑名单、举报、我的二维码（022 T040 核心接口）：经核心 + 环回假服务端（API：SRV_HTTP_FN + WS；截图直传：SRV_PUT）
 * 驱动：备注规范化、好友列表（显示名、缓存落盘与下次登录先显示、坏缓存忽略、上限、手动退出删除）、搜索（去空白、limit、
 * is_friend）、申请（两张表、发出 / 接受 / 拒绝 / 撤回、409 带 server_message、接受后重拉好友）、备注 / 删除（404 也删缓存）/
 * 私聊、黑名单（分页取全、拉黑非好友后重取、解除 404）、我的二维码与扫码名片（令牌校验、pending_direction 归一）、举报（入参
 * 校验、截图签名 → 过期重签 → PUT → commit → 提交、失败阶段、限流、取消）、WS（待处理数、删好友、好友资料、重连重拉）、
 * 会话隔离（进行中的结果在退出 / 换账号后作废）。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/fileio.h"
#include "../src/friends.h"
#include "../src/json.h"
#include "../src/thread.h"
#include "test.h"
#include "wssrv.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

/* ---------------------------------------------------------------- 假服务端 */

typedef struct {
    char method[8];
    char path[160]; /* 以 * 结尾时按前缀匹配 */
    int status;
    int delay_ms;
    char body[8000];
} route;

static struct {
    cc_mutex mu;
    bool inited;
    route routes[40];
    int nroutes;
    char log[400][200];
    char logbody[400][8192];
    int nlog;
    char ws_out[64][2048];
    int ws_n;
    char ws_user[16];
    int put_port;
    int sign_n;     /* 举报截图签名次数 */
    int sign_expired; /* 前这么多次签名给过期地址 */
    bool sign_bad;    /* 签名给 PUT 回 400 的地址（不可重试） */
} g;

static void s_reset(void) {
    if (!g.inited) cc_mutex_init(&g.mu);
    g.inited = true;
    cc_mutex_lock(&g.mu);
    g.nroutes = g.nlog = g.ws_n = 0;
    g.sign_n = g.sign_expired = 0;
    g.sign_bad = false;
    snprintf(g.ws_user, sizeof g.ws_user, "u1");
    cc_mutex_unlock(&g.mu);
}

static void s_route(const char *method, const char *path, int status, int delay, const char *body) {
    cc_mutex_lock(&g.mu);
    int i = 0;
    while (i < g.nroutes && !(strcmp(g.routes[i].method, method) == 0 && strcmp(g.routes[i].path, path) == 0)) i++;
    if (i == g.nroutes && g.nroutes < 40) g.nroutes++;
    if (i < 40) {
        route *r = &g.routes[i];
        snprintf(r->method, sizeof r->method, "%s", method);
        snprintf(r->path, sizeof r->path, "%s", path);
        r->status = status;
        r->delay_ms = delay;
        snprintf(r->body, sizeof r->body, "%s", body ? body : "");
    }
    cc_mutex_unlock(&g.mu);
}

/* 以 prefix 开头的请求（"GET /path?..."）个数 */
static int s_count(const char *prefix) {
    cc_mutex_lock(&g.mu);
    int n = 0;
    for (int i = 0; i < g.nlog; i++)
        if (strncmp(g.log[i], prefix, strlen(prefix)) == 0) n++;
    cc_mutex_unlock(&g.mu);
    return n;
}

/* 最近一次以 prefix 开头的请求行与请求体 */
static void s_last(const char *prefix, char *line, size_t lcap, char *body, size_t bcap) {
    if (line) line[0] = 0;
    if (body) body[0] = 0;
    cc_mutex_lock(&g.mu);
    for (int i = g.nlog - 1; i >= 0; i--)
        if (strncmp(g.log[i], prefix, strlen(prefix)) == 0) {
            if (line) snprintf(line, lcap, "%s", g.log[i]);
            if (body) snprintf(body, bcap, "%s", g.logbody[i]);
            break;
        }
    cc_mutex_unlock(&g.mu);
}

static void s_http(void *user, const char *method, const char *path, const char *head, const char *body, testsrv_reply *out) {
    (void)user;
    (void)head;
    cc_mutex_lock(&g.mu);
    if (g.nlog < 400) {
        snprintf(g.log[g.nlog], sizeof g.log[0], "%s %s", method, path);
        snprintf(g.logbody[g.nlog], sizeof g.logbody[0], "%s", body ? body : "");
        g.nlog++;
    }
    out->status = 404;
    if (strcmp(method, "POST") == 0 && strcmp(path, "/auth/login") == 0) {
        bool bob = body && strstr(body, "bob");
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A-%s\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\",\"user\":{\"id\":\"%s\",\"username\":\"%s\"}}",
                 bob ? "u9" : "u1", bob ? "u9" : "u1", bob ? "u9" : "u1");
        snprintf(g.ws_user, sizeof g.ws_user, "%s", bob ? "u9" : "u1");
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/auth/devices") == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[]");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/reports/attachments/signature") == 0 &&
               !strstr(body ? body : "", "\"filename\":\"fail")) {
        int n = ++g.sign_n;
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"success\":true,\"message\":\"ok\",\"key\":\"reports/u1/k%d.png\",\"signature\":{\"url\":"
                 "\"http://127.0.0.1:%d/obj/%s%d\",\"method\":\"PUT\",\"headers\":{\"x-amz-meta-t\":\"1\"},\"key\":\"k\"}}",
                 n, g.put_port, n <= g.sign_expired ? "expired" : g.sign_bad ? "bad" : "ok", n);
    } else {
        for (int i = 0; i < g.nroutes; i++) {
            route *r = &g.routes[i];
            size_t pl = strlen(r->path);
            bool pre = pl && r->path[pl - 1] == '*';
            bool hit = strcmp(r->method, method) == 0 &&
                       (pre ? strncmp(r->path, path, pl - 1) == 0 : strcmp(r->path, path) == 0);
            if (!hit) continue;
            out->status = r->status;
            out->delay_ms = r->delay_ms;
            snprintf(out->body, sizeof out->body, "%s", r->body);
            break;
        }
    }
    cc_mutex_unlock(&g.mu);
}

static void s_push(const char *text) {
    cc_mutex_lock(&g.mu);
    if (g.ws_n < 64) snprintf(g.ws_out[g.ws_n++], sizeof g.ws_out[0], "%s", text);
    cc_mutex_unlock(&g.mu);
}

static void s_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (wsc_accept(c) != 0) return;
    char buf[2048];
    if (wsc_wait_text(c, "\"type\":\"auth\"", buf, sizeof buf, 3000) != 1) return;
    char m[160];
    cc_mutex_lock(&g.mu);
    snprintf(m, sizeof m, "{\"type\":\"authed\",\"user_id\":\"%s\",\"conn_id\":\"c%d\"}", g.ws_user, idx);
    cc_mutex_unlock(&g.mu);
    if (wsc_send_text(c, m) != 0) return;
    static char out[64][2048];
    for (;;) {
        cc_mutex_lock(&g.mu);
        int n = g.ws_n;
        for (int i = 0; i < n; i++) memcpy(out[i], g.ws_out[i], sizeof out[i]);
        g.ws_n = 0;
        cc_mutex_unlock(&g.mu);
        for (int i = 0; i < n; i++) wsc_send_text(c, out[i]);
        int r = wsc_recv(c, buf, sizeof buf, 20);
        if (r < 0) return;
        if (r == 1 && strstr(buf, "\"type\":\"ping\"")) wsc_send_text(c, "{\"type\":\"pong\"}");
    }
}

/* ---------------------------------------------------------------- 事件 */

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char message[160];
    char payload[2048];
} rec;

typedef struct {
    rec ev[2000];
    int n;
} elog;

static void pump(cc_core *c, elog *L) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && L->n < 2000; i++) {
        rec *r = &L->ev[L->n++];
        r->kind = e[i].kind;
        r->req = e[i].req;
        r->code = e[i].code;
        snprintf(r->message, sizeof r->message, "%s", e[i].message ? e[i].message : "");
        snprintf(r->payload, sizeof r->payload, "%s", e[i].payload_json);
    }
}

static int efind(const elog *L, uint32_t kind, cc_req req, const char *needle, int from) {
    for (int i = from; i < L->n; i++)
        if (L->ev[i].kind == kind && (!req || L->ev[i].req == req) && (!needle || strstr(L->ev[i].payload, needle))) return i;
    return -1;
}

static int efinal(const elog *L, cc_req req) {
    for (int i = 0; i < L->n; i++)
        if (L->ev[i].req == req && (L->ev[i].kind == CC_EV_DONE || L->ev[i].kind == CC_EV_FAILED)) return i;
    return -1;
}

/* 同一请求号的终态个数（恰好一个） */
static int efinals(const elog *L, cc_req req) {
    int n = 0;
    for (int i = 0; i < L->n; i++)
        if (L->ev[i].req == req && (L->ev[i].kind == CC_EV_DONE || L->ev[i].kind == CC_EV_FAILED)) n++;
    return n;
}

static int ecount(const elog *L, uint32_t kind, int from) {
    int n = 0;
    for (int i = from; i < L->n; i++) n += L->ev[i].kind == kind;
    return n;
}

#define WAIT(c, L, expr, ms)                                                   \
    do {                                                                       \
        uint64_t _end = cc_now_ms() + (uint64_t)(ms);                          \
        for (;;) {                                                             \
            pump(c, L);                                                        \
            if ((expr) || cc_now_ms() >= _end) break;                          \
            cc_sleep_ms(5);                                                    \
        }                                                                      \
    } while (0)

static void idle(cc_core *c, elog *L, int ms) { WAIT(c, L, false, ms); }

/* ---------------------------------------------------------------- 夹具 */

static char g_dir[1024];

static void fresh(void) {
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "friends-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
}

typedef struct {
    testsrv *http, *put;
    wssrv *ws;
    cc_core *c;
    char base[64], url[64];
} env;

static bool env_up(env *E, bool with_ws) {
    memset(E, 0, sizeof *E);
    testsrv_handler = s_http;
    testsrv_handler_user = NULL;
    testsrv_blob_reset();
    int hp = 0, wp = 0, pp = 0;
    E->http = testsrv_start(SRV_HTTP_FN, &hp);
    E->put = testsrv_start(SRV_PUT, &pp);
    cc_mutex_lock(&g.mu);
    g.put_port = pp;
    cc_mutex_unlock(&g.mu);
    if (with_ws) E->ws = wssrv_start(s_ws, NULL, &wp);
    snprintf(E->base, sizeof E->base, "http://127.0.0.1:%d", hp);
    snprintf(E->url, sizeof E->url, "ws://127.0.0.1:%d/ws", wp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = E->base;
    cfg.ws_url = with_ws ? E->url : NULL;
    cfg.data_dir = g_dir;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    E->c = E->http && E->put && (!with_ws || E->ws) ? cc_core_create(&cfg) : NULL;
    CHECK(E->c != NULL);
    return E->c != NULL;
}

static void env_down(env *E) {
    cc_core_destroy(E->c);
    if (E->ws) wssrv_stop(E->ws);
    if (E->put) testsrv_stop(E->put, NULL);
    if (E->http) testsrv_stop(E->http, NULL);
}

static bool login_as(env *E, elog *L, const char *account) {
    int from = L->n;
    cc_req r = cc_auth_login(E->c, account, "pw");
    WAIT(E->c, L, efinal(L, r) >= 0, 5000);
    int i = efinal(L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    if (i < 0 || L->ev[i].kind != CC_EV_DONE) return false;
    WAIT(E->c, L, efind(L, CC_EV_CHATS_SYNCED, 0, NULL, from) >= 0, 5000);
    return true;
}

static bool login(env *E, elog *L) { return login_as(E, L, "alice"); }

static int finish(env *E, elog *L, cc_req r, int ms) {
    WAIT(E->c, L, efinal(L, r) >= 0, ms);
    return efinal(L, r);
}

/* 请求完成且为 DONE（payload 含 needle）；返回事件下标 */
static int done_ok(env *E, elog *L, cc_req r, const char *needle) {
    CHECK(r != 0);
    int i = finish(E, L, r, 5000);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    if (needle) CHECK(i >= 0 && strstr(L->ev[i].payload, needle) != NULL);
    if (i >= 0 && L->ev[i].kind != CC_EV_DONE) fprintf(stderr, "  unexpected: %s %s\n", L->ev[i].message, L->ev[i].payload);
    return i;
}

/* 请求完成且为 FAILED（payload 含 needle） */
static int failed(env *E, elog *L, cc_req r, const char *needle) {
    CHECK(r != 0);
    int i = finish(E, L, r, 5000);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_FAILED);
    if (needle) CHECK(i >= 0 && strstr(L->ev[i].payload, needle) != NULL);
    if (i >= 0 && needle && !strstr(L->ev[i].payload, needle)) fprintf(stderr, "  payload: %s\n", L->ev[i].payload);
    return i;
}

static bool has(const char *s, const char *needle) { return s && needle && strstr(s, needle) != NULL; }

static int occurrences(const char *s, const char *needle) {
    int n = 0;
    for (const char *p = s; p && (p = strstr(p, needle)) != NULL; p += strlen(needle)) n++;
    return n;
}

/* 请求行恰好为 line 的个数（查询串不同的不算） */
static int s_exact(const char *line) {
    cc_mutex_lock(&g.mu);
    int n = 0;
    for (int i = 0; i < g.nlog; i++) n += strcmp(g.log[i], line) == 0;
    cc_mutex_unlock(&g.mu);
    return n;
}

/* 最近一次请求行恰好为 line 的请求体 */
static void s_exact_body(const char *line, char *out, size_t cap) {
    out[0] = 0;
    cc_mutex_lock(&g.mu);
    for (int i = g.nlog - 1; i >= 0; i--)
        if (!strcmp(g.log[i], line)) {
            snprintf(out, cap, "%s", g.logbody[i]);
            break;
        }
    cc_mutex_unlock(&g.mu);
}

#define T1 "2026-12-08T10:00:01Z"
#define T2 "2026-12-08T10:00:02Z"

static void std_routes(void) {
    s_route("GET", "/chats", 200, 0, "[]");
    s_route("GET", "/chats/archived", 200, 0, "[]");
    s_route("GET", "/settings/general", 200, 0,
            "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\",\"content_audit_mode\":\"plaintext\"}}");
    s_route("POST", "/auth/logout", 200, 0, "{}");
}

/* u2：备注两边带空白、昵称带空白；u3：已注销、没昵称 */
static const char *k_friends =
    "[{\"id\":\"f1\",\"user\":{\"id\":\"u2\",\"username\":\"bea\",\"email\":\"b@x\",\"nickname\":\" Bea \",\"status\":\"online\","
    "\"avatar_url\":\"https://a/u2.png\",\"avatar_object_key\":\"avatars/u2\"},\"created_at\":\"" T2 "\",\"friend_remark\":\"  Bestie  \"},"
    "{\"id\":\"f2\",\"user\":{\"id\":\"u3\",\"username\":\"carl\",\"email\":\"c@x\",\"status\":\"offline\",\"account_deleted\":true},"
    "\"created_at\":\"" T1 "\"},"
    "{\"id\":\"f3\",\"user\":{\"id\":\"bad id\",\"username\":\"x\"},\"created_at\":\"" T1 "\"}]";

static bool load_friends(env *E, elog *L) {
    s_route("GET", "/friends", 200, 0, k_friends);
    int i = done_ok(E, L, cc_friends_load(E->c), "\"count\":2");
    return i >= 0 && L->ev[i].kind == CC_EV_DONE;
}

static void write_file(const char *path, const char *data, size_t n) {
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f) return;
    fwrite(data, 1, n, f);
    fclose(f);
}

/* ---------------------------------------------------------------- 纯函数 */

void test_fr_remark_norm(void) {
    char *r = cc_fr_remark_norm("  Bestie  ");
    CHECK_STR(r, "Bestie");
    free(r);
    CHECK(cc_fr_remark_norm(NULL) == NULL);
    CHECK(cc_fr_remark_norm("   ") == NULL);
    CHECK(cc_fr_remark_norm("\xE3\x80\x80\xC2\xA0") == NULL); /* U+3000、NBSP 也是空白 */
    r = cc_fr_remark_norm("\xE3\x80\x80" "amigo\xC2\xA0");
    CHECK_STR(r, "amigo");
    free(r);
    /* 24 个字符：多字节按码点截，不截半个字符 */
    char in[256] = "", want[256] = "";
    for (int i = 0; i < 30; i++) strcat(in, "\xE5\xA5\xBD"); /* 好 */
    for (int i = 0; i < 24; i++) strcat(want, "\xE5\xA5\xBD");
    r = cc_fr_remark_norm(in);
    CHECK_STR(r, want);
    free(r);
    /* 截断后尾部是空白：再去一次 */
    char in2[64];
    snprintf(in2, sizeof in2, "%s", "abcdefghijklmnopqrstuvw xyz");
    r = cc_fr_remark_norm(in2);
    CHECK_STR(r, "abcdefghijklmnopqrstuvw");
    free(r);
    char exact[32] = "abcdefghijklmnopqrstuvwx"; /* 正好 24 */
    r = cc_fr_remark_norm(exact);
    CHECK_STR(r, exact);
    free(r);
    CHECK(!cc_fr_wants(CC_WSE_MESSAGE_READ));
    CHECK(cc_fr_wants(CC_WSE_FRIEND_REQUEST_UPDATE) && cc_fr_wants(CC_WSE_FRIENDSHIP_DELETED) &&
          cc_fr_wants(CC_WSE_FRIEND_PROFILE_UPDATED));
}

/* ---------------------------------------------------------------- 好友列表与缓存 */

void test_fr_friends_cache(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    static char buf[16384];
    /* 未登录：命令返回 0，读接口没有 */
    CHECK_INT((int)cc_friends_load(E.c), 0);
    CHECK_INT(cc_friends_get(E.c, buf, sizeof buf), 0);
    CHECK_INT(cc_friend_is(E.c, "u2"), -1);
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_friend_is(E.c, "u2"), -1); /* 没有本机缓存、没加载过 */
    CHECK_INT(cc_friend_is(E.c, "bad id"), -1);
    CHECK_INT(cc_friend_get(E.c, "bad id", buf, sizeof buf), CC_ERR_INVALID);
    int from = L.n;
    if (!load_friends(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK(efind(&L, CC_EV_FRIENDS, 0, "\"source\":\"server\"", from) >= 0);
    CHECK(efind(&L, CC_EV_DONE, 0, "\"truncated\":false", from) >= 0);
    int n = cc_friends_get(E.c, buf, sizeof buf);
    CHECK(n > 0);
    CHECK(has(buf, "\"source\":\"server\""));
    CHECK(has(buf, "\"user_id\":\"u2\",\"username\":\"bea\",\"nickname\":\" Bea \",\"display_name\":\"Bestie\""));
    CHECK(has(buf, "\"remark\":\"Bestie\",\"status\":\"online\",\"since\":\"" T2 "\""));
    CHECK(has(buf, "\"user_id\":\"u3\",\"username\":\"carl\",\"nickname\":null,\"display_name\":\"carl\""));
    CHECK(has(buf, "\"account_deleted\":true"));
    CHECK(!has(buf, "bad id"));
    CHECK(strstr(buf, "\"u2\"") < strstr(buf, "\"u3\"")); /* 服务端顺序 */
    CHECK(!has(buf, "email")); /* 不带邮箱 */
    CHECK_INT(cc_friend_is(E.c, "u2"), 1);
    CHECK_INT(cc_friend_is(E.c, "U2"), 1); /* 大写 ID 转小写 */
    CHECK_INT(cc_friend_is(E.c, "u7"), 0);
    CHECK(cc_friend_get(E.c, "u3", buf, sizeof buf) > 0 && has(buf, "\"user_id\":\"u3\""));
    CHECK_INT(cc_friend_get(E.c, "u7", buf, sizeof buf), 0);
    char small[16];
    CHECK_INT(cc_friends_get(E.c, small, sizeof small), CC_ERR_TOO_BIG);
    CHECK_STR(small, "");

    /* 500：缓存不动，FAILED 带 server_message */
    s_route("GET", "/friends", 500, 0, "{\"code\":50001,\"message\":\"ocupado\"}");
    failed(&E, &L, cc_friends_load(E.c), "\"server_message\":\"ocupado\"");
    CHECK_INT(cc_friend_is(E.c, "u2"), 1);
    /* 格式不对：decoding */
    s_route("GET", "/friends", 200, 0, "{\"x\":1}");
    failed(&E, &L, cc_friends_load(E.c), "\"kind\":\"decoding\"");
    CHECK_INT(cc_friend_is(E.c, "u2"), 1);

    /* 重启：登录后先从 friends.dat 显示（source cache），不发请求 */
    env_down(&E);
    if (!env_up(&E, false)) return;
    L.n = 0;
    int nf = s_count("GET /friends");
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, efind(&L, CC_EV_FRIENDS, 0, "\"source\":\"cache\"", 0) >= 0, 3000);
    CHECK(efind(&L, CC_EV_FRIENDS, 0, "\"count\":2,\"source\":\"cache\"", 0) >= 0);
    CHECK(cc_friends_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"source\":\"cache\"") && has(buf, "\"display_name\":\"Bestie\""));
    CHECK_INT(cc_friend_is(E.c, "u3"), 1);
    CHECK_INT(s_count("GET /friends"), nf);

    /* 手动退出：内存清空、friends.dat 删掉 */
    cc_req lo = cc_auth_logout(E.c);
    WAIT(E.c, &L, efinal(&L, lo) >= 0, 3000);
    CHECK_INT(cc_friends_get(E.c, buf, sizeof buf), 0);
    CHECK_INT(cc_friend_is(E.c, "u2"), -1);
    env_down(&E);
    if (!env_up(&E, false)) return;
    L.n = 0;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    idle(E.c, &L, 200);
    CHECK_INT(cc_friends_get(E.c, buf, sizeof buf), 0);
    CHECK_INT(ecount(&L, CC_EV_FRIENDS, 0), 0);

    /* 被动结束：内存清空，缓存文件保留（同账号下次登录照常先显示） */
    if (!load_friends(&E, &L)) {
        env_down(&E);
        return;
    }
    cc_req pe = cc_auth_end_passive(E.c, CC_SESSION_KICKED);
    CHECK(pe != 0);
    WAIT(E.c, &L, efind(&L, CC_EV_SESSION_ENDED, 0, NULL, 0) >= 0, 3000);
    CHECK_INT(cc_friends_get(E.c, buf, sizeof buf), 0);
    from = L.n;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, efind(&L, CC_EV_FRIENDS, 0, "\"source\":\"cache\"", from) >= 0, 3000);
    CHECK(efind(&L, CC_EV_FRIENDS, 0, "\"count\":2,\"source\":\"cache\"", from) >= 0);
    env_down(&E);

    /* 截断标记随 friends.dat 写回与读入（界面重启后仍能提示） */
    char path[1200];
    snprintf(path, sizeof path, "%s" SEP "accounts" SEP "u1" SEP "friends.dat", g_dir);
    bool exists = cc_path_exists(path);
    CHECK(exists);
    {
        static char dat[8192];
        FILE *fp = fopen(path, "rb");
        size_t nr = fp ? fread(dat, 1, sizeof dat - 1, fp) : 0;
        if (fp) fclose(fp);
        dat[nr] = 0;
        CHECK(has(dat, "\"truncated\":false"));
        const char *tr = "{\"v\":1,\"loaded_at_ms\":5,\"truncated\":true,\"items\":[{\"user_id\":\"u2\",\"username\":\"bea\","
                         "\"display_name\":\"bea\"}]}";
        if (exists) write_file(path, tr, strlen(tr));
        if (!env_up(&E, false)) return;
        L.n = 0;
        if (!login(&E, &L)) {
            env_down(&E);
            return;
        }
        WAIT(E.c, &L, efind(&L, CC_EV_FRIENDS, 0, "\"source\":\"cache\"", 0) >= 0, 3000);
        CHECK(efind(&L, CC_EV_FRIENDS, 0, "{\"count\":1,\"source\":\"cache\",\"truncated\":true}", 0) >= 0);
        CHECK(cc_friends_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"source\":\"cache\",\"loaded_at_ms\":5,\"truncated\":true"));
        env_down(&E);
    }
    /* 坏缓存：当没有（不当成“没有好友”） */
    if (exists) write_file(path, "{\"v\":1,\"items\":5}", 17);
    if (!env_up(&E, false)) return;
    L.n = 0;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    idle(E.c, &L, 200);
    CHECK_INT(cc_friends_get(E.c, buf, sizeof buf), 0);
    CHECK_INT(cc_friend_is(E.c, "u2"), -1);
    env_down(&E);
}

/* 会话隔离：
 *   - 退出排在进行中的加载之后：进行中的照常完成（命令串行），排在退出之后的作废（cancelled），退出后缓存全清；
 *   - 请求途中会话结束（401 且刷新被拒，后台线程上同步收尾）：该请求以 cancelled 结束、结果不进缓存；
 *   - 换账号：上一账号的内存缓存不出现，切回来先显示自己账号目录里的缓存。 */
void test_fr_session_isolation(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    static char buf[16384];
    if (!login(&E, &L) || !load_friends(&E, &L)) {
        env_down(&E);
        return;
    }
    s_route("GET", "/users/blocked*", 200, 0, "{\"items\":[{\"userId\":\"u5\",\"username\":\"eve\",\"blockedAt\":\"" T1 "\"}],\"total\":1}");
    done_ok(&E, &L, cc_blocked_load(E.c), "\"count\":1");
    s_route("GET", "/users/me/qr-token", 200, 0, "{\"token\":\"tk1\",\"created_at\":\"" T1 "\",\"url\":\"https://x/q/tk1\",\"qr_content\":\"chatly://q/tk1\"}");
    done_ok(&E, &L, cc_my_qr_load(E.c, false), "\"token\":\"tk1\"");
    s_route("GET", "/friends/requests*", 200, 0, "[]");
    done_ok(&E, &L, cc_friend_requests_load(E.c), NULL);
    /* 进行中的加载 + 退出 + 排在退出之后的加载 */
    s_route("GET", "/friends", 200, 400, "[]");
    int nf = s_exact("GET /friends");
    cc_req r1 = cc_friends_load(E.c);
    WAIT(E.c, &L, s_exact("GET /friends") > nf, 3000);
    cc_req lo = cc_auth_logout(E.c);
    cc_req r2 = cc_friend_requests_load(E.c);
    CHECK(r1 && r2 && lo);
    done_ok(&E, &L, r1, "\"count\":0");
    failed(&E, &L, r2, "\"kind\":\"cancelled\"");
    WAIT(E.c, &L, efinal(&L, lo) >= 0, 3000);
    idle(E.c, &L, 100);
    CHECK_INT(efinals(&L, r1), 1);
    CHECK_INT(efinals(&L, r2), 1);
    CHECK_INT(cc_friends_get(E.c, buf, sizeof buf), 0);
    CHECK_INT(cc_blocked_get(E.c, buf, sizeof buf), 0);
    CHECK_INT(cc_my_qr_get(E.c, buf, sizeof buf), 0);
    CHECK_INT(cc_friend_requests_get(E.c, buf, sizeof buf), 0);
    CHECK_INT(cc_friend_requests_pending(E.c), -1);
    CHECK_INT(cc_user_is_blocked(E.c, "u5"), -1);
    CHECK_INT((int)cc_friends_load(E.c), 0); /* 未登录 */

    /* 请求途中会话结束：401 且刷新被拒 */
    if (!login(&E, &L) || !load_friends(&E, &L)) {
        env_down(&E);
        return;
    }
    s_route("GET", "/friends", 401, 0, "{\"code\":40001,\"message\":\"token expired\"}");
    s_route("POST", "/auth/refresh", 401, 0, "{\"code\":40102,\"message\":\"refresh rejected\"}");
    int from = L.n;
    cc_req r3 = cc_friends_load(E.c);
    failed(&E, &L, r3, "\"kind\":\"cancelled\"");
    WAIT(E.c, &L, efind(&L, CC_EV_SESSION_ENDED, 0, NULL, from) >= 0, 3000);
    CHECK(efind(&L, CC_EV_SESSION_ENDED, 0, NULL, from) >= 0);
    CHECK_INT(efinals(&L, r3), 1);
    CHECK_INT(cc_friends_get(E.c, buf, sizeof buf), 0);
    CHECK_INT(cc_friend_is(E.c, "u2"), -1);

    /* 换账号：bob 看不到 alice 的；不退出直接切回 alice，先显示 alice 自己的缓存 */
    s_route("GET", "/friends", 200, 0, "[]");
    if (!login_as(&E, &L, "bob")) {
        env_down(&E);
        return;
    }
    idle(E.c, &L, 150);
    CHECK_INT(cc_friends_get(E.c, buf, sizeof buf), 0);
    CHECK_INT(cc_friend_is(E.c, "u2"), -1);
    done_ok(&E, &L, cc_friends_load(E.c), "\"count\":0");
    CHECK_INT(cc_friend_is(E.c, "u2"), 0);
    from = L.n;
    if (!login_as(&E, &L, "alice")) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, efind(&L, CC_EV_FRIENDS, 0, "\"source\":\"cache\"", from) >= 0, 3000);
    CHECK(efind(&L, CC_EV_FRIENDS, 0, "\"count\":2,\"source\":\"cache\"", from) >= 0);
    CHECK_INT(cc_friend_is(E.c, "u2"), 1);
    env_down(&E);
}

/* 举报的 context_messages：最新 20 条（已删除、系统、待发行不计）按时间正序；正文按码点截 2000；附件只记类型与名字、≤10；
 * sender_name 昵称去空白优先；码点前缀不截半个字符；注销占位用户名 */
void test_fr_context_json(void) {
    static char m[30][2048];
    const char *ms[30];
    for (int i = 0; i < 26; i++) {
        snprintf(m[i], sizeof m[i],
                 "{\"id\":\"m%02d\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"sender_username\":\"bea\","
                 "\"sender_nickname\":\"  Bea \",\"content\":\"t%02d\",\"message_type\":\"text\",\"created_at\":\"" T1 "\"}",
                 i, i);
        ms[i] = m[i];
    }
    snprintf(m[23], sizeof m[23], "{\"id\":\"m23\",\"sender_id\":\"u2\",\"content\":\"x\",\"message_type\":\"system\"}");
    snprintf(m[24], sizeof m[24], "{\"id\":\"m24\",\"sender_id\":\"u2\",\"content\":\"\",\"is_deleted\":true}");
    snprintf(m[25], sizeof m[25], "{\"id\":\"local-9\",\"sender_id\":\"u1\",\"content\":\"draft\"}");
    /* m22：图片 + 文件附件，没有昵称 */
    snprintf(m[22], sizeof m[22],
             "{\"id\":\"m22\",\"sender_id\":\"u1\",\"sender_username\":\"me\",\"content\":\"\",\"message_type\":\"image\","
             "\"created_at\":\"" T2 "\",\"parts\":[{\"part_type\":\"image\",\"attachment\":{\"key\":\"k1\",\"name\":\"a.png\"}},"
             "{\"type\":\"text\",\"text\":\"hi\"},{\"part_type\":\"file\",\"attachment\":{\"key\":\"k2\",\"name\":\"b.pdf\"}}]}");
    char *j = cc_fr_context_json(ms, 26);
    CHECK(j != NULL);
    if (j) {
        CHECK(!has(j, "\"m02\"") && has(j, "[{\"message_id\":\"m03\"")); /* m03..m22 共 20 条 */
        CHECK(!has(j, "m23") && !has(j, "m24") && !has(j, "local-9") && !has(j, "draft"));
        CHECK(has(j, "{\"message_id\":\"m03\",\"sender_id\":\"u2\",\"sender_name\":\"Bea\",\"message_type\":\"text\","
                     "\"text\":\"t03\",\"created_at\":\"" T1 "\",\"attachments\":[]}"));
        CHECK(has(j, "{\"message_id\":\"m22\",\"sender_id\":\"u1\",\"sender_name\":\"me\",\"message_type\":\"image\",\"text\":\"\","
                     "\"created_at\":\"" T2 "\",\"attachments\":[{\"type\":\"image\",\"name\":\"a.png\"},"
                     "{\"type\":\"file\",\"name\":\"b.pdf\"}]}]"));
        int n = 0;
        for (const char *q = j; (q = strstr(q, "\"message_id\"")) != NULL; q++) n++;
        CHECK_INT(n, 20);
    }
    free(j);
    /* 正文 2100 个“é”：截到 2000 个；附件 12 个只留 10 个 */
    static char big[16384];
    size_t o = (size_t)snprintf(big, sizeof big, "{\"id\":\"m1\",\"sender_id\":\"u2\",\"content\":\"");
    for (int i = 0; i < 2100; i++) o += (size_t)snprintf(big + o, sizeof big - o, "\xC3\xA9");
    o += (size_t)snprintf(big + o, sizeof big - o, "\",\"parts\":[");
    for (int i = 0; i < 12; i++)
        o += (size_t)snprintf(big + o, sizeof big - o, "%s{\"part_type\":\"file\",\"attachment\":{\"key\":\"k\",\"name\":\"f%d\"}}",
                              i ? "," : "", i);
    snprintf(big + o, sizeof big - o, "]}");
    const char *one[1] = { big };
    j = cc_fr_context_json(one, 1);
    CHECK(j != NULL);
    if (j) {
        const char *t = strstr(j, "\"text\":\"");
        size_t cnt = 0;
        if (t)
            for (t += 8; t[0] == '\xC3' && t[1] == '\xA9'; t += 2) cnt++;
        CHECK_INT((int)cnt, 2000);
        CHECK(t && *t == '"');
        CHECK(has(j, "\"name\":\"f9\"") && !has(j, "\"name\":\"f10\""));
        CHECK(has(j, "\"sender_name\":null")); /* 没昵称也没用户名 */
    }
    free(j);
    j = cc_fr_context_json(NULL, 0);
    CHECK_STR(j, "[]");
    free(j);
    /* 加密消息（正文空或不是明文）、空白正文且没附件：不算上下文，全是这种时为 []（举报仍要截图） */
    const char *enc[4] = { "{\"id\":\"e1\",\"sender_id\":\"u2\",\"content\":\"?\",\"encrypted_content\":\"AAEC\"}",
                           "{\"id\":\"e2\",\"sender_id\":\"u2\",\"content\":\"zz\",\"encryption_metadata\":{\"v\":1}}",
                           "{\"id\":\"e3\",\"sender_id\":\"u2\",\"content\":\" \\n \",\"parts\":[]}",
                           "{\"id\":\"e4\",\"sender_id\":\"u2\",\"content\":\"\",\"encrypted_content\":[1,2]}" };
    j = cc_fr_context_json(enc, 4);
    CHECK_STR(j, "[]");
    free(j);
    const char *mix[2] = { enc[0], "{\"id\":\"p1\",\"sender_id\":\"u2\",\"content\":\"hola\",\"encrypted_content\":\"\"}" };
    j = cc_fr_context_json(mix, 2);
    CHECK(j && has(j, "\"message_id\":\"p1\"") && !has(j, "e1"));
    free(j);
    /* 码点前缀 */
    CHECK_INT((int)cc_fr_cp_prefix("ab\xE5\xA5\xBD" "c", 6, 3), 5);
    CHECK_INT((int)cc_fr_cp_prefix("ab", 2, 9), 2);
    CHECK_INT((int)cc_fr_cp_prefix("\xE5\xA5", 2, 1), 1); /* 不完整的按 1 字节算 */
    /* 注销占位 */
    CHECK(cc_fr_deleted_placeholder("deleted_ab12"));
    CHECK(!cc_fr_deleted_placeholder("deleted_"));
    CHECK(!cc_fr_deleted_placeholder("deleted"));
    CHECK(!cc_fr_deleted_placeholder("bea"));
    CHECK(!cc_fr_deleted_placeholder(NULL));
}

/* ---------------------------------------------------------------- 桩宿主：上限与会话代次（不经核心） */

static struct {
    uint64_t sess;
    int calls, blocked_total, friends_n;
    int blocked_mode; /* 1：500；2：格式不对 */
    int blocked_mod;  /* >0：ID 按 (off + i) % mod 取（重复项） */
    int req_in_n;     /* 收到的申请条数 */
    int qr_mode;      /* 0：404；1：格式不对 */
    int dones, fails;
    char last_done[256];
    char last_friends_ev[256];
    char last_fail[512];
    int enq;
} U;

static int u_call(void *ctx, const cc_api_req *q, cc_api_result *r) {
    (void)ctx;
    U.calls++;
    size_t cap = 0, o = 0;
    char *body = NULL;
    if (!strcmp(q->path, "/friends")) {
        cap = (size_t)U.friends_n * 96 + 16;
        body = malloc(cap);
        if (!body) return -1;
        o += (size_t)snprintf(body + o, cap - o, "[");
        for (int i = 0; i < U.friends_n; i++)
            o += (size_t)snprintf(body + o, cap - o, "%s{\"id\":\"f%d\",\"user\":{\"id\":\"x%d\",\"username\":\"n%d\"}}",
                                  i ? "," : "", i, i, i);
        snprintf(body + o, cap - o, "]");
    } else if (!strcmp(q->path, "/users/blocked") && U.blocked_mode == 1) {
        r->fail = CC_FAIL_SERVER;
        r->status = 500;
        return -1;
    } else if (!strcmp(q->path, "/users/blocked") && U.blocked_mode == 2) {
        body = malloc(16);
        if (!body) return -1;
        snprintf(body, 16, "{\"items\":7}");
    } else if (!strcmp(q->path, "/users/blocked")) {
        int off = 0;
        for (size_t i = 0; i < q->nquery; i++)
            if (!strcmp(q->query[i].key, "offset")) off = atoi(q->query[i].value);
        int n = U.blocked_total - off;
        if (n > 100) n = 100;
        if (n < 0) n = 0;
        cap = (size_t)n * 64 + 64;
        body = malloc(cap);
        if (!body) return -1;
        o += (size_t)snprintf(body + o, cap - o, "{\"items\":[");
        for (int i = 0; i < n; i++)
            o += (size_t)snprintf(body + o, cap - o, "%s{\"userId\":\"b%d\",\"username\":\"b\"}", i ? "," : "",
                                  U.blocked_mod > 0 ? (off + i) % U.blocked_mod : off + i);
        snprintf(body + o, cap - o, "],\"total\":%d}", U.blocked_total);
    } else if (!strcmp(q->path, "/friends/requests")) {
        int n = U.req_in_n;
        cap = (size_t)n * 128 + 16;
        body = malloc(cap);
        if (!body) return -1;
        o += (size_t)snprintf(body + o, cap - o, "[");
        for (int i = 0; i < n; i++)
            o += (size_t)snprintf(body + o, cap - o,
                                  "%s{\"id\":\"q%d\",\"status\":\"pending\",\"requester\":{\"id\":\"p%d\",\"username\":\"p\"},\"is_incoming\":true}",
                                  i ? "," : "", i, i);
        snprintf(body + o, cap - o, "]");
    } else if (!strcmp(q->path, "/users/me/qr-token") && U.qr_mode == 1) {
        body = malloc(16);
        if (!body) return -1;
        snprintf(body, 16, "{\"token\":7}");
    } else {
        r->fail = CC_FAIL_NOT_FOUND;
        r->status = 404;
        return -1;
    }
    r->status = 200;
    r->body = body;
    r->len = strlen(body);
    r->doc = cj_read(body, r->len, NULL);
    r->payload = (cj_val *)cj_doc_get_root(r->doc);
    return 0;
}

static uint64_t u_session(void *ctx, char *uid, size_t cap) {
    (void)ctx;
    if (uid && cap) snprintf(uid, cap, "u1");
    return U.sess;
}

static void u_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    (void)ctx;
    (void)code;
    if (kind == CC_EV_DONE && req) {
        U.dones++;
        snprintf(U.last_done, sizeof U.last_done, "%s", payload ? payload : "");
    }
    if (kind == CC_EV_FRIENDS) snprintf(U.last_friends_ev, sizeof U.last_friends_ev, "%s", payload ? payload : "");
    free(message);
    free(payload);
}

static void u_emit_fail(void *ctx, cc_req req, const cc_api_result *r, const char *extra) {
    (void)ctx;
    (void)req;
    U.fails++;
    snprintf(U.last_fail, sizeof U.last_fail, "fail=%d %s", r->fail, extra ? extra : "");
}

static void u_fail_local(void *ctx, cc_req req, int fail, int code, const char *msg) {
    (void)ctx;
    (void)req;
    (void)code;
    U.fails++;
    snprintf(U.last_fail, sizeof U.last_fail, "fail=%d %s", fail, msg ? msg : "");
}

static bool u_enqueue(void *ctx, int kind, const char *a, int code, uint64_t sess) {
    (void)ctx;
    (void)kind;
    (void)a;
    (void)code;
    (void)sess;
    U.enq++;
    return true;
}

void test_fr_unit_limits(void) {
    memset(&U, 0, sizeof U);
    U.sess = 1;
    cc_fr_host h;
    memset(&h, 0, sizeof h);
    h.call = u_call;
    h.session = u_session;
    h.emit = u_emit;
    h.emit_fail = u_emit_fail;
    h.fail_local = u_fail_local;
    h.enqueue = u_enqueue;
    cc_fr *fr = cc_fr_new(&h);
    CHECK(fr != NULL);
    if (!fr) return;
    CHECK_INT(cc_fr_pending(fr), -1);
    CHECK(!cc_fr_loaded(fr));
    /* 好友超过 5000：只留前 5000，DONE 标 truncated */
    U.friends_n = FR_FRIENDS_MAX + 1;
    cc_fr_run(fr, CC_FR_CMD_FRIENDS, 7, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.dones, 1);
    CHECK_STR(U.last_done, "{\"count\":5000,\"truncated\":true}");
    CHECK_INT(cc_fr_is_friend(fr, "x4999"), 1);
    CHECK_INT(cc_fr_is_friend(fr, "x5000"), 0);
    CHECK(cc_fr_loaded(fr));
    /* 截断标记也在事件与列表里（界面不只看 DONE） */
    CHECK_STR(U.last_friends_ev, "{\"count\":5000,\"source\":\"server\",\"truncated\":true}");
    static char big[4 << 20];
    CHECK(cc_fr_friends_get(fr, big, sizeof big) > 0 && has(big, "\"source\":\"server\"") && has(big, "\"truncated\":true"));
    /* 正好 5000：不标 */
    U.friends_n = FR_FRIENDS_MAX;
    cc_fr_run(fr, CC_FR_CMD_FRIENDS, 8, NULL, NULL, 0, 1, NULL);
    CHECK_STR(U.last_done, "{\"count\":5000,\"truncated\":false}");
    CHECK(cc_fr_friends_get(fr, big, sizeof big) > 0 && has(big, "\"truncated\":false"));
    /* 申请某个方向超过 5000：只留前 5000，标出来，待处理数取服务端条数 */
    U.req_in_n = FR_FRIENDS_MAX + 1;
    cc_fr_run(fr, CC_FR_CMD_REQUESTS, 30, NULL, NULL, 0, 1, NULL);
    CHECK_STR(U.last_done, "{\"incoming\":5000,\"outgoing\":0,\"truncated\":true}");
    CHECK_INT(cc_fr_pending(fr), FR_FRIENDS_MAX + 1);
    CHECK(cc_fr_requests_get(fr, big, sizeof big) > 0 && has(big, "\"pending_incoming\":5001,\"truncated\":true"));
    U.req_in_n = 3;
    cc_fr_run(fr, CC_FR_CMD_REQUESTS, 31, NULL, NULL, 0, 1, NULL);
    CHECK_STR(U.last_done, "{\"incoming\":3,\"outgoing\":0,\"truncated\":false}");
    CHECK_INT(cc_fr_pending(fr), 3);
    CHECK(cc_fr_requests_get(fr, big, sizeof big) > 0 && has(big, "\"truncated\":false"));
    /* 黑名单 2500 条：取到 2000 条为止（20 页），标 truncated */
    U.blocked_total = 2500;
    int c0 = U.calls;
    cc_fr_run(fr, CC_FR_CMD_BLOCKED, 9, NULL, NULL, 0, 1, NULL);
    CHECK_STR(U.last_done, "{\"count\":2000,\"total\":2500,\"truncated\":true}");
    CHECK(cc_fr_blocked_get(fr, big, sizeof big) > 0 && has(big, "\"truncated\":true"));
    CHECK_INT(U.calls - c0, 20);
    CHECK_INT(cc_fr_is_blocked(fr, "b1999"), 1);
    CHECK_INT(cc_fr_is_blocked(fr, "b2000"), 0);
    /* 正好 2000：21 次请求不会发生，第 20 页后按 total 停 */
    U.blocked_total = 2000;
    c0 = U.calls;
    cc_fr_run(fr, CC_FR_CMD_BLOCKED, 10, NULL, NULL, 0, 1, NULL);
    CHECK_STR(U.last_done, "{\"count\":2000,\"total\":2000,\"truncated\":false}");
    CHECK(cc_fr_blocked_get(fr, big, sizeof big) > 0 && has(big, "\"truncated\":false"));
    CHECK_INT(U.calls - c0, 20);
    /* 2050 条里有重复（只有 1990 个不同的）：取完了没到上限，不算截断（不按 total 比） */
    U.blocked_total = 2050;
    U.blocked_mod = 1990;
    cc_fr_run(fr, CC_FR_CMD_BLOCKED, 32, NULL, NULL, 0, 1, NULL);
    CHECK_STR(U.last_done, "{\"count\":1990,\"total\":2050,\"truncated\":false}");
    /* 正好到上限的那一页后面还有：算截断（这一页读完、下一页没取） */
    U.blocked_mod = 0;
    U.blocked_total = 2100;
    cc_fr_run(fr, CC_FR_CMD_BLOCKED, 33, NULL, NULL, 0, 1, NULL);
    CHECK_STR(U.last_done, "{\"count\":2000,\"total\":2100,\"truncated\":true}");
    /* 250 条：3 页（最后一页不满 100 就停） */
    U.blocked_total = 250;
    c0 = U.calls;
    cc_fr_run(fr, CC_FR_CMD_BLOCKED, 11, NULL, NULL, 0, 1, NULL);
    CHECK_STR(U.last_done, "{\"count\":250,\"total\":250,\"truncated\":false}");
    CHECK_INT(U.calls - c0, 3);
    /* 内部重取（req 0）失败不报终态 */
    int f0 = U.fails, d0 = U.dones;
    U.blocked_total = 1;
    cc_fr_run(fr, CC_FR_CMD_BLOCKED, 0, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.fails, f0);
    CHECK_INT(U.dones, d0);
    CHECK_INT(cc_fr_is_blocked(fr, "b0"), 1);
    CHECK_INT(cc_fr_is_blocked(fr, "b1"), 0);
    U.blocked_mode = 1; /* 500 */
    cc_fr_run(fr, CC_FR_CMD_BLOCKED, 0, NULL, NULL, 0, 1, NULL);
    U.blocked_mode = 2; /* 格式不对 */
    cc_fr_run(fr, CC_FR_CMD_BLOCKED, 0, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.fails, f0);
    CHECK_INT(U.dones, d0);
    CHECK_INT(cc_fr_is_blocked(fr, "b0"), 1); /* 失败不动缓存 */
    /* 同样的失败对公开请求要报 FAILED */
    U.blocked_mode = 1;
    cc_fr_run(fr, CC_FR_CMD_BLOCKED, 15, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.fails, f0 + 1);
    U.blocked_mode = 2;
    cc_fr_run(fr, CC_FR_CMD_BLOCKED, 16, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.fails, f0 + 2);
    CHECK(has(U.last_fail, "黑名单响应格式不对"));
    U.blocked_mode = 0;
    /* 二维码内部重取（req 0，WS 重连后）：404、格式不对都不报终态；公开请求照报 */
    f0 = U.fails;
    d0 = U.dones;
    U.qr_mode = 0;
    cc_fr_run(fr, CC_FR_CMD_QR, 0, NULL, NULL, 0, 1, NULL);
    U.qr_mode = 1;
    cc_fr_run(fr, CC_FR_CMD_QR, 0, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.fails, f0);
    CHECK_INT(U.dones, d0);
    cc_fr_run(fr, CC_FR_CMD_QR, 34, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.fails, f0 + 1);
    CHECK(has(U.last_fail, "二维码响应格式不对"));
    U.qr_mode = 0;
    cc_fr_run(fr, CC_FR_CMD_QR, 35, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.fails, f0 + 2);
    CHECK(has(U.last_fail, "fail=6"));
    /* 举报入参不是对象：参数错误（不是内存不足） */
    cc_fr_run(fr, CC_FR_CMD_REPORT, 36, NULL, "[1]", 0, 1, NULL);
    CHECK_INT(U.fails, f0 + 3);
    CHECK(has(U.last_fail, "fail=11 举报参数不对"));
    cc_fr_run(fr, CC_FR_CMD_REPORT, 37, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.fails, f0 + 4);
    CHECK(has(U.last_fail, "举报参数不对"));
    f0 = U.fails;
    /* 会话代次变了：命令作废（cancelled），缓存在下一次写入时换主 */
    U.sess = 2;
    f0 = U.fails;
    cc_fr_run(fr, CC_FR_CMD_FRIENDS, 12, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.fails, f0 + 1);
    CHECK(has(U.last_fail, "fail=3"));
    U.friends_n = 1;
    cc_fr_run(fr, CC_FR_CMD_FRIENDS, 13, NULL, NULL, 0, 2, NULL);
    CHECK_STR(U.last_done, "{\"count\":1,\"truncated\":false}");
    CHECK_INT(cc_fr_is_blocked(fr, "b0"), -1); /* 上一会话的黑名单丢掉 */
    CHECK_INT(cc_fr_is_friend(fr, "x0"), 1);
    /* 未知命令：FAILED */
    f0 = U.fails;
    cc_fr_run(fr, CC_FR_CMD_LAST, 14, NULL, NULL, 0, 2, NULL);
    CHECK_INT(U.fails, f0 + 1);
    cc_fr_reset(fr);
    CHECK_INT(cc_fr_is_friend(fr, "x0"), -1);
    CHECK(!cc_fr_loaded(fr));
    /* 只加载过黑名单也算加载过（WS 重连要补拉黑名单） */
    cc_fr_run(fr, CC_FR_CMD_BLOCKED, 0, NULL, NULL, 0, U.sess, NULL);
    CHECK(cc_fr_loaded(fr));
    cc_fr_reset(fr);
    CHECK(!cc_fr_loaded(fr));
    cc_fr_free(fr);
    cc_fr_free(NULL);
    cc_fr_reset(NULL);
}

/* ---------------------------------------------------------------- 搜索 */

void test_fr_search(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK_INT((int)cc_user_search(E.c, "   ", 0), 0);
    CHECK_INT((int)cc_user_search(E.c, "\xE3\x80\x80", 0), 0);
    CHECK_INT((int)cc_user_search(E.c, NULL, 0), 0);
    CHECK_INT((int)cc_user_search(E.c, "bea", -1), 0);
    s_route("GET", "/users/search*", 200, 0,
            "[{\"id\":\"u2\",\"username\":\"bea\",\"nickname\":\"Bea\",\"status\":\"online\"},"
            "{\"id\":\"u8\",\"username\":\"bel\",\"status\":\"offline\",\"account_deleted\":true},{\"username\":\"noid\"}]");
    /* 好友列表没有：is_friend null */
    int i = done_ok(&E, &L, cc_user_search(E.c, "\xE3\x80\x80 bea \xC2\xA0", 0), "\"keyword\":\"bea\"");
    char line[200];
    s_last("GET /users/search", line, sizeof line, NULL, 0);
    CHECK_STR(line, "GET /users/search?keyword=bea&limit=20");
    if (i >= 0) {
        CHECK(has(L.ev[i].payload, "\"user_id\":\"u2\",\"username\":\"bea\",\"nickname\":\"Bea\",\"display_name\":\"Bea\""));
        CHECK(has(L.ev[i].payload, "\"is_friend\":null"));
        CHECK(!has(L.ev[i].payload, "noid"));
    }
    done_ok(&E, &L, cc_user_search(E.c, "bea", 99), NULL);
    s_last("GET /users/search", line, sizeof line, NULL, 0);
    CHECK_STR(line, "GET /users/search?keyword=bea&limit=50");
    /* 加载好友后：is_friend 与备注显示名 */
    if (!load_friends(&E, &L)) {
        env_down(&E);
        return;
    }
    i = done_ok(&E, &L, cc_user_search(E.c, "be", 5), NULL);
    s_last("GET /users/search", line, sizeof line, NULL, 0);
    CHECK_STR(line, "GET /users/search?keyword=be&limit=5");
    if (i >= 0) {
        CHECK(has(L.ev[i].payload, "\"display_name\":\"Bestie\""));
        CHECK(has(L.ev[i].payload, "\"account_deleted\":false,\"is_friend\":true"));
        CHECK(has(L.ev[i].payload, "\"account_deleted\":true,\"is_friend\":false"));
    }
    /* 400：FAILED 带服务端原文 */
    s_route("GET", "/users/search*", 400, 0, "{\"code\":40001,\"message\":\"keyword vacio\"}");
    i = failed(&E, &L, cc_user_search(E.c, "x", 0), "\"server_message\":\"keyword vacio\"");
    if (i >= 0) CHECK_INT(L.ev[i].code, 40001);
    s_route("GET", "/users/search*", 200, 0, "{}");
    failed(&E, &L, cc_user_search(E.c, "x", 0), "\"kind\":\"decoding\"");
    env_down(&E);
}

/* ---------------------------------------------------------------- 申请 */

#define RQ_IN                                                                                                    \
    "{\"id\":\"q1\",\"requester\":{\"id\":\"u4\",\"username\":\"dan\",\"nickname\":\"Dan\"},\"addressee\":{\"id\":\"u1\"," \
    "\"username\":\"alice\"},\"status\":\"pending\",\"message\":\"hola\",\"created_at\":\"" T1 "\",\"is_incoming\":true}"
#define RQ_OUT                                                                                                    \
    "{\"id\":\"q2\",\"requester\":{\"id\":\"u1\",\"username\":\"alice\"},\"addressee\":{\"id\":\"u5\",\"username\":\"eve\"},"     \
    "\"status\":\"pending\",\"created_at\":\"" T2 "\",\"is_incoming\":false}"

void test_fr_requests(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    static char buf[16384];
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_friend_requests_pending(E.c), -1);
    CHECK_INT(cc_friend_requests_get(E.c, buf, sizeof buf), 0);
    s_route("GET", "/friends/requests", 200, 0,
            "[" RQ_IN "," RQ_OUT ",{\"id\":\"q9\"},{\"id\":\"qh1\",\"requester\":{\"id\":\"u7\",\"username\":\"g\"},"
            "\"addressee\":{\"id\":\"u1\",\"username\":\"alice\"},\"status\":\"accepted\",\"is_incoming\":true,"
            "\"created_at\":\"" T1 "\",\"responded_at\":\"" T2 "\"}]");
    int from = L.n;
    done_ok(&E, &L, cc_friend_requests_load(E.c), "{\"incoming\":1,\"outgoing\":1,\"truncated\":false}");
    CHECK(efind(&L, CC_EV_FRIEND_REQUESTS, 0, "\"pending_incoming\":1", from) >= 0);
    char line[200];
    s_last("GET /friends/requests", line, sizeof line, NULL, 0);
    CHECK_STR(line, "GET /friends/requests");
    CHECK_INT(cc_friend_requests_pending(E.c), 1);
    CHECK(cc_friend_requests_get(E.c, buf, sizeof buf) > 0);
    CHECK(has(buf, "\"pending_incoming\":1,\"truncated\":false,\"incoming\":[{\"id\":\"q1\",\"status\":\"pending\",\"message\":\"hola\""));
    CHECK(has(buf, "\"is_incoming\":true,\"user\":{\"user_id\":\"u4\",\"username\":\"dan\""));
    CHECK(has(buf, "\"outgoing\":[{\"id\":\"q2\""));
    CHECK(has(buf, "\"user\":{\"user_id\":\"u5\""));
    CHECK(has(buf, "\"history\":[{\"id\":\"qh1\",\"status\":\"accepted\""));
    CHECK(has(buf, "\"responded_at\":\"" T2 "\""));
    CHECK(!has(buf, "q9"));

    /* 发申请：留言去空白；成功插到发出表最前 */
    CHECK_INT((int)cc_friend_request_send(E.c, "bad id", NULL), 0);
    s_route("POST", "/friends/requests", 200, 0,
            "{\"id\":\"q3\",\"requester\":{\"id\":\"u1\",\"username\":\"alice\"},\"addressee\":{\"id\":\"u6\",\"username\":\"fay\"},"
            "\"status\":\"pending\",\"message\":\"hi\",\"created_at\":\"" T2 "\",\"is_incoming\":false}");
    done_ok(&E, &L, cc_friend_request_send(E.c, "U6", "  hi \xE3\x80\x80"), "\"id\":\"q3\"");
    char body[600];
    s_last("POST /friends/requests", NULL, 0, body, sizeof body);
    CHECK_STR(body, "{\"target_user_id\":\"u6\",\"message\":\"hi\"}");
    CHECK(cc_friend_requests_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"outgoing\":[{\"id\":\"q3\""));
    done_ok(&E, &L, cc_friend_request_send(E.c, "u6", "   "), NULL); /* 空留言不带 */
    s_last("POST /friends/requests", NULL, 0, body, sizeof body);
    CHECK_STR(body, "{\"target_user_id\":\"u6\"}");
    CHECK(cc_friend_requests_get(E.c, buf, sizeof buf) > 0);
    CHECK_INT(occurrences(buf, "\"id\":\"q3\""), 1); /* 同一申请不重复 */
    /* 409 40901：FAILED 带业务码与服务端原文，缓存不动 */
    s_route("POST", "/friends/requests", 409, 0, "{\"code\":40901,\"message\":\"ya enviada\"}");
    int i = failed(&E, &L, cc_friend_request_send(E.c, "u6", NULL), "\"server_message\":\"ya enviada\"");
    if (i >= 0) CHECK_INT(L.ev[i].code, 40901);
    s_route("POST", "/friends/requests", 403, 0, "{\"code\":40303,\"message\":\"no permite\"}");
    i = failed(&E, &L, cc_friend_request_send(E.c, "u6", NULL), "\"code\":40303");
    s_route("POST", "/friends/requests", 200, 0, "{\"id\":\"q3\"}");
    failed(&E, &L, cc_friend_request_send(E.c, "u6", NULL), "\"kind\":\"decoding\"");

    /* 接受：从收到表去掉，待处理数归零；好友列表加载过时重拉 */
    if (!load_friends(&E, &L)) {
        env_down(&E);
        return;
    }
    int nfl = s_exact("GET /friends");
    s_route("POST", "/friends/requests/q1/respond", 200, 0,
            "{\"id\":\"q1\",\"requester\":{\"id\":\"u4\",\"username\":\"dan\"},\"addressee\":{\"id\":\"u1\",\"username\":\"alice\"},"
            "\"status\":\"accepted\",\"created_at\":\"" T1 "\",\"responded_at\":\"" T2 "\",\"is_incoming\":true}");
    from = L.n;
    done_ok(&E, &L, cc_friend_request_respond(E.c, "q1", true), "\"status\":\"accepted\"");
    s_last("POST /friends/requests/q1/respond", NULL, 0, body, sizeof body);
    CHECK_STR(body, "{\"action\":\"accept\"}");
    CHECK_INT(cc_friend_requests_pending(E.c), 0);
    CHECK(efind(&L, CC_EV_FRIEND_REQUESTS, 0, "\"pending_incoming\":0", from) >= 0);
    CHECK(cc_friend_requests_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"incoming\":[]"));
    WAIT(E.c, &L, efind(&L, CC_EV_FRIENDS, 0, "\"source\":\"server\"", from) >= 0, 3000);
    int nfl2 = s_exact("GET /friends");
    CHECK_INT(nfl2, nfl + 1);
    /* 拒绝：请求体 decline，不重拉好友 */
    s_route("POST", "/friends/requests/q7/respond", 200, 0,
            "{\"id\":\"q7\",\"requester\":{\"id\":\"u4\",\"username\":\"dan\"},\"addressee\":{\"id\":\"u1\",\"username\":\"alice\"},"
            "\"status\":\"declined\",\"created_at\":\"" T1 "\",\"is_incoming\":true}");
    done_ok(&E, &L, cc_friend_request_respond(E.c, "q7", false), "\"status\":\"declined\"");
    s_last("POST /friends/requests/q7/respond", NULL, 0, body, sizeof body);
    CHECK_STR(body, "{\"action\":\"decline\"}");
    idle(E.c, &L, 100);
    CHECK_INT(s_exact("GET /friends"), nfl2);
    /* 撤回：从发出表去掉，移入历史 */
    s_route("POST", "/friends/requests/q2/withdraw", 200, 0,
            "{\"id\":\"q2\",\"requester\":{\"id\":\"u1\",\"username\":\"alice\"},\"addressee\":{\"id\":\"u5\",\"username\":\"eve\"},"
            "\"status\":\"withdrawn\",\"created_at\":\"" T2 "\",\"is_incoming\":false}");
    done_ok(&E, &L, cc_friend_request_withdraw(E.c, "q2"), "\"status\":\"withdrawn\"");
    CHECK(cc_friend_requests_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"outgoing\":[{\"id\":\"q3\"") &&
          has(buf, "\"history\":[{\"id\":\"q2\",\"status\":\"withdrawn\""));
    s_route("POST", "/friends/requests/q8/withdraw", 404, 0, "{\"code\":40401,\"message\":\"no existe\"}");
    failed(&E, &L, cc_friend_request_withdraw(E.c, "q8"), "\"kind\":\"not_found\"");
    CHECK_INT((int)cc_friend_request_respond(E.c, "", true), 0);
    CHECK_INT((int)cc_friend_request_withdraw(E.c, "a/b"), 0);
    /* 加载失败：整体 FAILED，缓存不动 */
    s_route("GET", "/friends/requests", 500, 0, "{\"code\":50001,\"message\":\"x\"}");
    failed(&E, &L, cc_friend_requests_load(E.c), "\"status\":500");
    CHECK(cc_friend_requests_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"q3\""));
    env_down(&E);
}

/* ---------------------------------------------------------------- 备注、删除、私聊 */

void test_fr_remark_delete_chat(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    static char buf[16384];
    if (!login(&E, &L) || !load_friends(&E, &L)) {
        env_down(&E);
        return;
    }
    /* 改备注：去空白、24 字符；缓存就地改，display_name 跟着变，写回 friends.dat */
    s_route("PATCH", "/friends/u3/remark", 200, 0, "{\"remark\":\"Carlitos\"}");
    int from = L.n;
    done_ok(&E, &L, cc_friend_remark_set(E.c, "u3", "  Carlitos \xE3\x80\x80"), "{\"user_id\":\"u3\",\"remark\":\"Carlitos\"}");
    char body[600];
    s_last("PATCH /friends/u3/remark", NULL, 0, body, sizeof body);
    CHECK_STR(body, "{\"remark\":\"Carlitos\"}");
    CHECK(efind(&L, CC_EV_FRIENDS, 0, NULL, from) >= 0);
    CHECK(cc_friend_get(E.c, "u3", buf, sizeof buf) > 0 && has(buf, "\"display_name\":\"Carlitos\"") &&
          has(buf, "\"remark\":\"Carlitos\""));
    /* 用户资料的备注取好友列表（会话列表里没有这个私聊） */
    s_route("GET", "/users/u3/card", 200, 0,
            "{\"id\":\"u3\",\"username\":\"carl\",\"is_friend\":true,\"is_self\":false,\"has_pending_request\":false}");
    s_route("GET", "/users/u3", 200, 0, "{\"id\":\"u3\",\"username\":\"carl\",\"status\":\"offline\"}");
    s_route("POST", "/users/presence", 200, 0, "{\"presence\":[]}");
    done_ok(&E, &L, cc_user_profile_load(E.c, "u3"), "\"display_name\":\"Carlitos\"");
    /* 清空备注：null；显示名回到昵称 / 用户名 */
    s_route("PATCH", "/friends/u2/remark", 200, 0, "{\"remark\":null}");
    done_ok(&E, &L, cc_friend_remark_set(E.c, "u2", "  "), "\"remark\":null");
    s_last("PATCH /friends/u2/remark", NULL, 0, body, sizeof body);
    CHECK_STR(body, "{\"remark\":null}");
    CHECK(cc_friend_get(E.c, "u2", buf, sizeof buf) > 0 && has(buf, "\"display_name\":\"Bea\"") && has(buf, "\"remark\":null"));
    done_ok(&E, &L, cc_friend_remark_set(E.c, "u2", NULL), "\"remark\":null");
    /* 不是好友：400，缓存不动 */
    s_route("PATCH", "/friends/u7/remark", 400, 0, "{\"code\":40001,\"message\":\"no es amigo\"}");
    failed(&E, &L, cc_friend_remark_set(E.c, "u7", "x"), "\"server_message\":\"no es amigo\"");
    /* 重启后备注仍在（写回了 friends.dat） */
    env_down(&E);
    if (!env_up(&E, false)) return;
    L.n = 0;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, efind(&L, CC_EV_FRIENDS, 0, "\"source\":\"cache\"", 0) >= 0, 3000);
    CHECK(cc_friend_get(E.c, "u3", buf, sizeof buf) > 0 && has(buf, "\"display_name\":\"Carlitos\""));

    /* 删除：成功从缓存删掉 */
    s_route("DELETE", "/friends/u3", 200, 0, "{\"success\":true,\"message\":\"ok\"}");
    from = L.n;
    done_ok(&E, &L, cc_friend_delete(E.c, "u3"), "{\"user_id\":\"u3\"}");
    CHECK_INT(cc_friend_is(E.c, "u3"), 0);
    CHECK(efind(&L, CC_EV_FRIENDS, 0, "\"count\":1", from) >= 0);
    /* 404（已不是好友）：FAILED，但缓存也删掉 */
    s_route("DELETE", "/friends/u2", 404, 0, "{\"code\":40401,\"message\":\"no es amigo\"}");
    failed(&E, &L, cc_friend_delete(E.c, "u2"), "\"kind\":\"not_found\"");
    CHECK_INT(cc_friend_is(E.c, "u2"), 0);
    /* 500：缓存不动 */
    if (!load_friends(&E, &L)) {
        env_down(&E);
        return;
    }
    s_route("DELETE", "/friends/u2", 500, 0, "{\"code\":50001,\"message\":\"x\"}");
    failed(&E, &L, cc_friend_delete(E.c, "u2"), "\"status\":500");
    CHECK_INT(cc_friend_is(E.c, "u2"), 1);

    /* 私聊 */
    s_route("POST", "/friends/u2/chat", 200, 0,
            "{\"room_id\":\"r5\",\"room_name\":\"bea\",\"room_type\":\"private\",\"friend_id\":\"u2\",\"friend_name\":\"bea\"}");
    done_ok(&E, &L, cc_friend_chat(E.c, "u2"), "\"room_id\":\"r5\",\"room_name\":\"bea\"");
    s_route("POST", "/friends/u2/chat", 200, 0, "{\"room_name\":\"bea\"}");
    failed(&E, &L, cc_friend_chat(E.c, "u2"), "\"kind\":\"decoding\"");
    /* 群关闭“成员联系群主/管理员”：服务端 403 + 说明，失败 payload 带原话与状态码（界面照原话提示） */
    s_route("POST", "/friends/u2/chat", 403, 0, "{\"code\":40301,\"message\":\"该群不允许成员私聊群主或管理员\"}");
    failed(&E, &L, cc_friend_chat(E.c, "u2"), "\"server_message\":\"该群不允许成员私聊群主或管理员\"");
    failed(&E, &L, cc_friend_chat(E.c, "u2"), "\"status\":403");
    CHECK_INT((int)cc_friend_chat(E.c, NULL), 0);
    CHECK_INT((int)cc_friend_delete(E.c, "u 2"), 0);
    CHECK_INT((int)cc_friend_remark_set(E.c, "", "x"), 0);
    env_down(&E);
}

/* ---------------------------------------------------------------- 黑名单 */

static void blocked_page(char *out, size_t cap, int from, int n, int total) {
    size_t o = (size_t)snprintf(out, cap, "{\"items\":[");
    for (int i = 0; i < n && o < cap; i++)
        o += (size_t)snprintf(out + o, cap - o, "%s{\"userId\":\"b%d\",\"username\":\"user%d\",\"blockedAt\":\"" T1 "\"}",
                              i ? "," : "", from + i, from + i);
    if (o < cap) snprintf(out + o, cap - o, "],\"total\":%d}", total);
}

void test_fr_blocked(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    static char buf[32768];
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_user_is_blocked(E.c, "b1"), -1);
    /* 两页：第一页 100 条（路由正文放得下的短项），第二页 2 条 */
    static char page[8000];
    blocked_page(page, sizeof page, 0, 100, 102);
    CHECK(strlen(page) < sizeof page - 1);
    s_route("GET", "/users/blocked?limit=100&offset=0", 200, 0, page);
    s_route("GET", "/users/blocked?limit=100&offset=100", 200, 0,
            "{\"items\":[{\"userId\":\"b100\",\"username\":\"z\",\"nickname\":\"  Zed \",\"avatarUrl\":\"https://a/z\","
            "\"signature\":\"hey\",\"blockedAt\":\"" T2 "\"},{\"userId\":\"b0\",\"username\":\"dup\"},{\"username\":\"noid\"}],"
            "\"total\":102}");
    int from = L.n;
    /* 重复项与没 ID 的项让条数少于 total，但服务端的都取完了：不算截断（不按 total 比） */
    done_ok(&E, &L, cc_blocked_load(E.c), "{\"count\":101,\"total\":102,\"truncated\":false}");
    CHECK(efind(&L, CC_EV_BLOCKED, 0, "\"user_id\":null", from) >= 0);
    CHECK_INT(cc_user_is_blocked(E.c, "b0"), 1);
    CHECK_INT(cc_user_is_blocked(E.c, "b100"), 1);
    CHECK_INT(cc_user_is_blocked(E.c, "u2"), 0);
    CHECK(cc_blocked_get(E.c, buf, sizeof buf) > 0);
    CHECK(has(buf, "{\"user_id\":\"b100\",\"username\":\"z\",\"nickname\":\"  Zed \",\"display_name\":\"Zed\","
                   "\"avatar_url\":\"https://a/z\",\"signature\":\"hey\",\"blocked_at\":\"" T2 "\"}"));
    CHECK(!has(buf, "noid") && !has(buf, "\"dup\""));
    /* 单页、total 与条数相同：truncated false */
    s_route("GET", "/users/blocked?limit=100&offset=0", 200, 0,
            "{\"items\":[{\"userId\":\"u5\",\"username\":\"eve\",\"blockedAt\":\"" T1 "\"}],\"total\":1}");
    done_ok(&E, &L, cc_blocked_load(E.c), "{\"count\":1,\"total\":1,\"truncated\":false}");
    CHECK_INT(cc_user_is_blocked(E.c, "b0"), 0);

    /* 拉黑好友：用好友资料放进最前，不删好友；推 CC_EV_BLOCKED */
    if (!load_friends(&E, &L)) {
        env_down(&E);
        return;
    }
    s_route("POST", "/users/blocked", 200, 0, "{\"success\":true}");
    from = L.n;
    done_ok(&E, &L, cc_user_block(E.c, "u2", true), "{\"user_id\":\"u2\",\"blocked\":true}");
    char body[600];
    s_last("POST /users/blocked", NULL, 0, body, sizeof body);
    CHECK_STR(body, "{\"user_id\":\"u2\"}");
    CHECK(efind(&L, CC_EV_BLOCKED, 0, "{\"user_id\":\"u2\",\"blocked\":true}", from) >= 0);
    CHECK_INT(cc_user_is_blocked(E.c, "u2"), 1);
    CHECK_INT(cc_friend_is(E.c, "u2"), 1);
    CHECK(cc_blocked_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"items\":[{\"user_id\":\"u2\",\"username\":\"bea\""));
    int nb = s_count("GET /users/blocked");
    idle(E.c, &L, 100);
    CHECK_INT(s_count("GET /users/blocked"), nb); /* 好友有名字：不重取 */
    /* 拉黑非好友：先占位，随后整表重取 */
    s_route("GET", "/users/blocked?limit=100&offset=0", 200, 0,
            "{\"items\":[{\"userId\":\"u7\",\"username\":\"gus\",\"blockedAt\":\"" T2 "\"},"
            "{\"userId\":\"u2\",\"username\":\"bea\",\"blockedAt\":\"" T2 "\"},"
            "{\"userId\":\"u5\",\"username\":\"eve\",\"blockedAt\":\"" T1 "\"}],\"total\":3}");
    from = L.n;
    done_ok(&E, &L, cc_user_block(E.c, "u7", true), "\"blocked\":true");
    WAIT(E.c, &L, efind(&L, CC_EV_BLOCKED, 0, "\"user_id\":null", from) >= 0, 3000);
    CHECK_INT(s_count("GET /users/blocked"), nb + 1);
    CHECK(cc_blocked_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"user_id\":\"u7\",\"username\":\"gus\""));
    /* 解除 */
    s_route("DELETE", "/users/blocked/u5", 200, 0, "{\"success\":true}");
    done_ok(&E, &L, cc_user_block(E.c, "u5", false), "{\"user_id\":\"u5\",\"blocked\":false}");
    CHECK_INT(cc_user_is_blocked(E.c, "u5"), 0);
    /* 解除没拉黑过的（404）：FAILED，缓存里有也删掉并推事件 */
    s_route("DELETE", "/users/blocked/u7", 404, 0, "{\"code\":40401,\"message\":\"no bloqueado\"}");
    from = L.n;
    failed(&E, &L, cc_user_block(E.c, "u7", false), "\"server_message\":\"no bloqueado\"");
    CHECK_INT(cc_user_is_blocked(E.c, "u7"), 0);
    CHECK(efind(&L, CC_EV_BLOCKED, 0, "{\"user_id\":\"u7\",\"blocked\":false}", from) >= 0);
    /* 失败与格式不对 */
    s_route("POST", "/users/blocked", 500, 0, "{\"code\":50001,\"message\":\"x\"}");
    failed(&E, &L, cc_user_block(E.c, "u3", true), "\"status\":500");
    CHECK_INT(cc_user_is_blocked(E.c, "u3"), 0);
    s_route("GET", "/users/blocked?limit=100&offset=0", 200, 0, "[]");
    failed(&E, &L, cc_blocked_load(E.c), "\"kind\":\"decoding\"");
    CHECK_INT(cc_user_is_blocked(E.c, "u2"), 1); /* 缓存不动 */
    CHECK_INT((int)cc_user_block(E.c, "bad id", true), 0);
    env_down(&E);
}

/* ---------------------------------------------------------------- 二维码 */

void test_fr_qr(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    static char buf[4096];
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_my_qr_get(E.c, buf, sizeof buf), 0);
    s_route("GET", "/users/me/qr-token", 200, 0,
            "{\"token\":\"tk1\",\"created_at\":\"" T1 "\",\"url\":\"https://x/q/tk1\",\"qr_content\":\"chatly://q/tk1\"}");
    done_ok(&E, &L, cc_my_qr_load(E.c, false),
            "{\"token\":\"tk1\",\"created_at\":\"" T1 "\",\"url\":\"https://x/q/tk1\",\"qr_content\":\"chatly://q/tk1\"}");
    CHECK(cc_my_qr_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"qr_content\":\"chatly://q/tk1\""));
    CHECK(efind(&L, CC_EV_MY_QR, 0, "\"token\":\"tk1\"", 0) >= 0);
    int nq = ecount(&L, CC_EV_MY_QR, 0);
    done_ok(&E, &L, cc_my_qr_load(E.c, false), "\"token\":\"tk1\"");
    CHECK_INT(ecount(&L, CC_EV_MY_QR, 0), nq); /* 没变不推 */
    s_route("POST", "/users/me/qr-token/reset", 200, 0,
            "{\"token\":\"tk2\",\"created_at\":\"" T2 "\",\"url\":\"https://x/q/tk2\",\"qr_content\":\"chatly://q/tk2\"}");
    done_ok(&E, &L, cc_my_qr_load(E.c, true), "\"token\":\"tk2\"");
    CHECK(cc_my_qr_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"token\":\"tk2\""));
    /* 格式不对 / 失败：保留旧的 */
    s_route("GET", "/users/me/qr-token", 200, 0, "{\"token\":\"tk3\"}");
    failed(&E, &L, cc_my_qr_load(E.c, false), "\"kind\":\"decoding\"");
    s_route("POST", "/users/me/qr-token/reset", 500, 0, "{\"code\":50001,\"message\":\"x\"}");
    nq = ecount(&L, CC_EV_MY_QR, 0);
    failed(&E, &L, cc_my_qr_load(E.c, true), "\"status\":500");
    CHECK(cc_my_qr_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"token\":\"tk2\""));
    CHECK_INT(ecount(&L, CC_EV_MY_QR, 0), nq);

    /* 名片：令牌校验 */
    CHECK_INT((int)cc_qr_card_load(E.c, NULL), 0);
    CHECK_INT((int)cc_qr_card_load(E.c, ""), 0);
    CHECK_INT((int)cc_qr_card_load(E.c, "a/b"), 0);
    CHECK_INT((int)cc_qr_card_load(E.c, "a b"), 0);
    char longtok[200];
    memset(longtok, 'a', 129);
    longtok[129] = 0;
    CHECK_INT((int)cc_qr_card_load(E.c, longtok), 0);
    longtok[128] = 0;
    char qpath[200];
    snprintf(qpath, sizeof qpath, "/users/qr/%s/card", longtok);
    s_route("GET", qpath, 404, 0, "{\"code\":40401,\"message\":\"codigo invalido\"}");
    failed(&E, &L, cc_qr_card_load(E.c, longtok), "\"server_message\":\"codigo invalido\"");
    /* 有待处理申请：incoming 原样，其余按 outgoing；没有申请为 null；令牌大小写原样 */
    s_route("GET", "/users/qr/Tk_A-1/card", 200, 0,
            "{\"id\":\"u4\",\"username\":\"dan\",\"nickname\":\"Dan\",\"is_friend\":false,\"is_self\":false,"
            "\"has_pending_request\":true,\"pending_direction\":\"incoming\"}");
    done_ok(&E, &L, cc_qr_card_load(E.c, "Tk_A-1"),
            "{\"user_id\":\"u4\",\"username\":\"dan\",\"nickname\":\"Dan\",\"display_name\":\"Dan\",\"avatar_url\":null,"
            "\"is_friend\":false,\"is_self\":false,\"pending_direction\":\"incoming\",\"account_deleted\":false}");
    s_route("GET", "/users/qr/tk2/card", 200, 0,
            "{\"id\":\"u4\",\"username\":\"dan\",\"is_friend\":false,\"has_pending_request\":true,\"pending_direction\":\"sent\"}");
    done_ok(&E, &L, cc_qr_card_load(E.c, "tk2"), "\"pending_direction\":\"outgoing\"");
    s_route("GET", "/users/qr/tk3/card", 200, 0,
            "{\"id\":\"u1\",\"username\":\"alice\",\"is_self\":true,\"has_pending_request\":false,\"pending_direction\":\"incoming\"}");
    done_ok(&E, &L, cc_qr_card_load(E.c, "tk3"), "\"is_self\":true,\"pending_direction\":null");
    s_route("GET", "/users/qr/tk4/card", 200, 0, "{\"username\":\"x\"}");
    failed(&E, &L, cc_qr_card_load(E.c, "tk4"), "\"kind\":\"decoding\"");
    env_down(&E);
}

/* ---------------------------------------------------------------- 举报 */

void test_fr_report(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    char png[1200], txt[1200], big[1200], gone[1200];
    snprintf(png, sizeof png, "%s" SEP "shot.png", g_dir);
    snprintf(txt, sizeof txt, "%s" SEP "notes.txt", g_dir);
    snprintf(big, sizeof big, "%s" SEP "big.jpg", g_dir);
    snprintf(gone, sizeof gone, "%s" SEP "gone.png", g_dir);
    write_file(png, "\x89PNG-fake-shot", 14);
    write_file(txt, "x", 1);
    const char *one[1] = { png };
    const char *bad[1] = { txt };
    const char *five[5] = { png, png, png, png, png };
    cc_report_in in;
    /* 入参校验 */
    memset(&in, 0, sizeof in);
    CHECK_INT((int)cc_report_submit(E.c, NULL), 0);
    in.target_type = 9;
    in.target_id = "u2";
    in.content = "spam";
    in.screenshots = one;
    in.screenshot_count = 1;
    CHECK_INT((int)cc_report_submit(E.c, &in), 0); /* 类型不对 */
    in.target_type = CC_REPORT_USER;
    in.target_id = "u 2";
    CHECK_INT((int)cc_report_submit(E.c, &in), 0); /* ID 不对 */
    in.target_id = "u2";
    in.reason = "rude";
    CHECK_INT((int)cc_report_submit(E.c, &in), 0); /* 原因不在列表 */
    in.reason = "spam";
    in.content = " \xE3\x80\x80 ";
    CHECK_INT((int)cc_report_submit(E.c, &in), 0); /* 用户 / 会话要说明 */
    in.content = "spam";
    in.screenshot_count = 0;
    CHECK_INT((int)cc_report_submit(E.c, &in), 0); /* 至少一张截图 */
    in.screenshots = bad;
    in.screenshot_count = 1;
    CHECK_INT((int)cc_report_submit(E.c, &in), 0); /* 不是图片 */
    in.screenshots = five;
    in.screenshot_count = 5;
    CHECK_INT((int)cc_report_submit(E.c, &in), 0); /* 超过 4 张（同 iOS） */
    in.screenshots = one;
    in.screenshot_count = 1;
    in.target_type = CC_REPORT_MESSAGE;
    in.room_id = NULL;
    CHECK_INT((int)cc_report_submit(E.c, &in), 0); /* 消息要 room_id */

    /* 用户举报：签名第一次给过期地址 → 重签 → PUT → commit → 提交 */
    cc_mutex_lock(&g.mu);
    g.sign_expired = 1;
    cc_mutex_unlock(&g.mu);
    s_route("POST", "/reports/attachments/commit", 200, 0, "{\"success\":true}");
    s_route("POST", "/reports", 200, 0, "{\"success\":true,\"message\":\"recibido\",\"report_id\":\"rp1\"}");
    in.target_type = CC_REPORT_USER;
    in.target_id = "U2";
    in.room_id = "r1";
    in.reason = "spam";
    in.content = "  molesta \xC2\xA0";
    in.screenshots = one;
    in.screenshot_count = 1;
    done_ok(&E, &L, cc_report_submit(E.c, &in), "{\"report_id\":\"rp1\",\"message\":\"recibido\",\"screenshots\":1}");
    cc_mutex_lock(&g.mu);
    int signs = g.sign_n;
    cc_mutex_unlock(&g.mu);
    CHECK_INT(signs, 2);
    char body[600];
    s_last("POST /reports/attachments/signature", NULL, 0, body, sizeof body);
    CHECK(has(body, "\"filename\":\"shot.png\",\"content_type\":\"image/png\",\"file_size\":14,\"hash_value\":\""));
    CHECK(has(body, "\"hash_alg\":2"));
    s_last("POST /reports/attachments/commit", NULL, 0, body, sizeof body);
    CHECK(has(body, "{\"key\":\"reports/u1/k2.png\",\"hash_value\":\""));
    CHECK(has(body, "\"file_size\":14}"));
    s_last("POST /reports", NULL, 0, body, sizeof body);
    char want[600];
    snprintf(want, sizeof want, "%s",
             "{\"target_type\":\"user\",\"target_id\":\"u2\",\"content\":\"molesta\",\"attachment_keys\":[\"reports/u1/k2.png\"],"
             "\"room_id\":\"r1\",\"reason\":\"spam\",\"include_recent_messages\":false}");
    s_exact_body("POST /reports", body, sizeof body);
    CHECK_STR(body, want);

    /* 消息举报：不要截图，带快照；会话举报：带最近消息时截图可选，room_id 不带 */
    memset(&in, 0, sizeof in);
    in.target_type = CC_REPORT_MESSAGE;
    in.target_id = "m1";
    in.room_id = "r1";
    in.snapshot_text = "texto";
    in.snapshot_type = "text";
    int nsign = 0;
    cc_mutex_lock(&g.mu);
    nsign = g.sign_n;
    cc_mutex_unlock(&g.mu);
    done_ok(&E, &L, cc_report_submit(E.c, &in), "\"screenshots\":0");
    s_exact_body("POST /reports", body, sizeof body);
    cc_mutex_lock(&g.mu);
    CHECK_INT(g.sign_n, nsign);
    cc_mutex_unlock(&g.mu);
    CHECK_STR(body, "{\"target_type\":\"message\",\"target_id\":\"m1\",\"content\":\"\",\"attachment_keys\":[],\"room_id\":\"r1\","
                    "\"message_snapshot\":{\"text\":\"texto\",\"message_type\":\"text\"},\"include_recent_messages\":false}");
    memset(&in, 0, sizeof in);
    in.target_type = CC_REPORT_ROOM;
    in.target_id = "r2";
    in.room_id = "r2";
    in.content = "grupo de spam";
    in.include_recent_messages = true;
    done_ok(&E, &L, cc_report_submit(E.c, &in), NULL);
    s_exact_body("POST /reports", body, sizeof body);
    CHECK_STR(body, "{\"target_type\":\"room\",\"target_id\":\"r2\",\"content\":\"grupo de spam\",\"attachment_keys\":[],"
                    "\"include_recent_messages\":true}");

    /* 限流：FAILED 带 42901 与服务端原文 */
    s_route("POST", "/reports", 429, 0, "{\"code\":42901,\"message\":\"demasiados\"}");
    int i = failed(&E, &L, cc_report_submit(E.c, &in), "\"server_message\":\"demasiados\"");
    if (i >= 0) CHECK_INT(L.ev[i].code, 42901);

    /* 截图阶段失败：带 stage 与 index */
    memset(&in, 0, sizeof in);
    in.target_type = CC_REPORT_USER;
    in.target_id = "u2";
    in.content = "x";
    const char *two_gone[2] = { png, gone };
    in.screenshots = two_gone;
    in.screenshot_count = 2;
    s_route("POST", "/reports", 200, 0, "{\"success\":true,\"message\":\"ok\",\"report_id\":\"rp2\"}");
    i = failed(&E, &L, cc_report_submit(E.c, &in), "\"stage\":\"prepare\",\"index\":1");
    if (i >= 0) CHECK_INT(L.ev[i].code, CC_ERR_IO);
    s_route("POST", "/reports/attachments/commit", 400, 0, "{\"code\":40001,\"message\":\"no encontrado\"}");
    in.screenshot_count = 1;
    i = failed(&E, &L, cc_report_submit(E.c, &in), "\"stage\":\"commit\",\"index\":0");
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"server_message\":\"no encontrado\""));
    s_route("POST", "/reports/attachments/commit", 200, 0, "{\"success\":true}");
    cc_mutex_lock(&g.mu);
    g.sign_bad = true; /* PUT 400 不可重试（5xx 会按退避重试 3 次，约 4 秒） */
    cc_mutex_unlock(&g.mu);
    i = failed(&E, &L, cc_report_submit(E.c, &in), "\"stage\":\"upload\",\"index\":0");
    cc_mutex_lock(&g.mu);
    g.sign_bad = false;
    cc_mutex_unlock(&g.mu);
    /* 签名两次都过期：不再重签，upload 阶段失败 */
    cc_mutex_lock(&g.mu);
    g.sign_expired = g.sign_n + 2;
    int s0 = g.sign_n;
    cc_mutex_unlock(&g.mu);
    failed(&E, &L, cc_report_submit(E.c, &in), "\"stage\":\"upload\"");
    cc_mutex_lock(&g.mu);
    CHECK_INT(g.sign_n, s0 + 2);
    cc_mutex_unlock(&g.mu);
    /* 签名被拒：sign 阶段 */
    char failpng[1200];
    snprintf(failpng, sizeof failpng, "%s" SEP "fail.png", g_dir);
    write_file(failpng, "\x89PNG", 4);
    const char *fl[1] = { failpng };
    in.screenshots = fl;
    s_route("POST", "/reports/attachments/signature", 400, 0, "{\"code\":40001,\"message\":\"tipo no permitido\"}");
    failed(&E, &L, cc_report_submit(E.c, &in), "\"stage\":\"sign\",\"index\":0");
    CHECK_INT(s_exact("POST /reports"), 4); /* 截图失败都没有提交举报：只有用户、消息、会话、限流各一次 */

    /* 取消：提交进行中 cc_cancel → cancelled，恰好一个终态 */
    in.screenshots = NULL;
    in.screenshot_count = 0;
    in.include_recent_messages = true;
    s_route("POST", "/reports", 200, 800, "{\"success\":true,\"message\":\"ok\",\"report_id\":\"rp3\"}");
    cc_req r = cc_report_submit(E.c, &in);
    CHECK(r != 0);
    WAIT(E.c, &L, s_exact("POST /reports") >= 5, 3000);
    CHECK(cc_cancel(E.c, r));
    failed(&E, &L, r, "\"kind\":\"cancelled\"");
    idle(E.c, &L, 900);
    CHECK_INT(efinals(&L, r), 1);
    s_route("POST", "/reports", 200, 0, "{\"success\":true,\"message\":\"ok\",\"report_id\":\"rp4\"}");

    /* 消息快照正文超过 2000 个字符：按码点截到 2000（服务端超过整次 400） */
    static char longtxt[8000];
    size_t lo = 0;
    for (int k = 0; k < 2100; k++) lo += (size_t)snprintf(longtxt + lo, sizeof longtxt - lo, "\xC3\xA9");
    memset(&in, 0, sizeof in);
    in.target_type = CC_REPORT_MESSAGE;
    in.target_id = "m1";
    in.room_id = "r1";
    in.snapshot_text = longtxt;
    in.snapshot_type = "text-type-that-is-way-longer-than-32-chars";
    done_ok(&E, &L, cc_report_submit(E.c, &in), "\"report_id\":\"rp4\"");
    static char lbody[8192];
    s_exact_body("POST /reports", lbody, sizeof lbody);
    {
        const char *t = strstr(lbody, "\"message_snapshot\":{\"text\":\"");
        size_t cnt = 0;
        if (t)
            for (t += strlen("\"message_snapshot\":{\"text\":\""); t[0] == '\xC3' && t[1] == '\xA9'; t += 2) cnt++;
        CHECK_INT((int)cnt, 2000);
        CHECK(t && *t == '"');
        CHECK(has(lbody, "\"message_type\":\"text-type-that-is-way-longer-tha\"}"));
    }

    /* relay_only（服务端没有明文）：带最近消息时从打开着的会话窗口取，作为 context_messages 提交（同 iOS） */
    s_route("GET", "/settings/general", 200, 0,
            "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"relay_only\",\"content_audit_mode\":\"plaintext\"}}");
    done_ok(&E, &L, cc_chat_list_sync(E.c), NULL);
    s_route("GET", "/rooms/r1/messages?*", 200, 0,
            "[{\"id\":\"m3\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"sender_username\":\"me\",\"content\":\"\","
            "\"message_type\":\"image\",\"created_at\":\"2026-12-08T10:00:03Z\",\"is_deleted\":false,\"status\":\"sent\","
            "\"parts\":[{\"part_type\":\"image\",\"attachment\":{\"key\":\"att/k3\",\"name\":\"foto.jpg\"}}]},"
            "{\"id\":\"m2\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"X se unió\",\"message_type\":\"system\","
            "\"created_at\":\"" T2 "\",\"is_deleted\":false,\"status\":\"sent\"},"
            "{\"id\":\"m1\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"sender_username\":\"bea\",\"sender_nickname\":\" Bea \","
            "\"content\":\"hola\",\"message_type\":\"text\",\"created_at\":\"" T1 "\",\"is_deleted\":false,\"status\":\"sent\"}]");
    i = done_ok(&E, &L, cc_timeline_open(E.c, "r1"), NULL);
    memset(&in, 0, sizeof in);
    in.target_type = CC_REPORT_ROOM;
    in.target_id = "r1";
    in.content = "spam";
    in.include_recent_messages = true;
    done_ok(&E, &L, cc_report_submit(E.c, &in), "\"report_id\":\"rp4\"");
    s_exact_body("POST /reports", lbody, sizeof lbody);
    CHECK(has(lbody, "\"include_recent_messages\":true,\"context_messages\":["
                     "{\"message_id\":\"m1\",\"sender_id\":\"u2\",\"sender_name\":\"Bea\",\"message_type\":\"text\",\"text\":\"hola\","
                     "\"created_at\":\"" T1 "\",\"attachments\":[]},"
                     "{\"message_id\":\"m3\",\"sender_id\":\"u1\",\"sender_name\":\"me\",\"message_type\":\"image\",\"text\":\"\","
                     "\"created_at\":\"2026-12-08T10:00:03Z\",\"attachments\":[{\"type\":\"image\",\"name\":\"foto.jpg\"}]}]}"));
    CHECK(!has(lbody, "m2"));
    /* 用户举报给了共同会话：同样带上 */
    memset(&in, 0, sizeof in);
    in.target_type = CC_REPORT_USER;
    in.target_id = "u2";
    in.room_id = "r1";
    in.content = "spam";
    in.include_recent_messages = true;
    done_ok(&E, &L, cc_report_submit(E.c, &in), "\"report_id\":\"rp4\"");
    s_exact_body("POST /reports", lbody, sizeof lbody);
    CHECK(has(lbody, "\"context_messages\":[{\"message_id\":\"m1\""));
    /* 没截图又取不到最近消息（用户举报没给会话、会话没打开）：服务端会拒绝，本地先拦下、不发请求 */
    int nrep = s_exact("POST /reports");
    in.room_id = NULL;
    i = failed(&E, &L, cc_report_submit(E.c, &in), "\"kind\":\"unknown\"");
    if (i >= 0) CHECK(L.ev[i].code == CC_ERR_INVALID && has(L.ev[i].message, "请至少附一张截图"));
    memset(&in, 0, sizeof in);
    in.target_type = CC_REPORT_ROOM;
    in.target_id = "r2";
    in.content = "spam";
    in.include_recent_messages = true;
    i = failed(&E, &L, cc_report_submit(E.c, &in), "\"kind\":\"unknown\"");
    if (i >= 0) CHECK(L.ev[i].code == CC_ERR_INVALID && has(L.ev[i].message, "请至少附一张截图"));
    CHECK_INT(s_exact("POST /reports"), nrep);
    /* 有截图时照常提交（不带空的 context_messages） */
    in.screenshots = one;
    in.screenshot_count = 1;
    done_ok(&E, &L, cc_report_submit(E.c, &in), "\"report_id\":\"rp4\"");
    s_exact_body("POST /reports", lbody, sizeof lbody);
    CHECK(!has(lbody, "context_messages") && has(lbody, "\"include_recent_messages\":true"));
    /* 消息举报不要截图：取不到最近消息也照常提交 */
    memset(&in, 0, sizeof in);
    in.target_type = CC_REPORT_MESSAGE;
    in.target_id = "m9";
    in.room_id = "r2";
    in.include_recent_messages = true;
    done_ok(&E, &L, cc_report_submit(E.c, &in), "\"report_id\":\"rp4\"");
    CHECK_INT(s_exact("POST /reports"), nrep + 2);
    env_down(&E);
}

/* ---------------------------------------------------------------- WS 与重连 */

void test_fr_ws(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    static char buf[16384];
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    /* 什么都没加载：待处理数照记，不重拉 */
    int nreq = s_count("GET /friends/requests");
    s_push("{\"type\":\"friend_request_update\",\"pending_count\":3}");
    WAIT(E.c, &L, efind(&L, CC_EV_FRIEND_REQUESTS, 0, "\"pending_incoming\":3", 0) >= 0, 3000);
    CHECK_INT(cc_friend_requests_pending(E.c), 3);
    CHECK(efind(&L, CC_EV_FRIEND_REQUESTS, 0, "\"pending_incoming\":3", 0) >= 0);
    idle(E.c, &L, 100);
    CHECK_INT(s_count("GET /friends/requests"), nreq);
    /* 加载过好友与申请：申请更新时两者都重拉 */
    if (!load_friends(&E, &L)) {
        env_down(&E);
        return;
    }
    s_route("GET", "/friends/requests", 200, 0, "[" RQ_IN "]");
    done_ok(&E, &L, cc_friend_requests_load(E.c), NULL);
    int nf = s_exact("GET /friends");
    nreq = s_count("GET /friends/requests");
    int from = L.n;
    s_push("{\"type\":\"friend_request_update\",\"pending_count\":0}");
    WAIT(E.c, &L, s_count("GET /friends/requests") > nreq &&
                      efind(&L, CC_EV_FRIENDS, 0, "\"source\":\"server\"", from) >= 0, 3000);
    CHECK_INT(s_count("GET /friends/requests"), nreq + 1);
    int nf2 = s_exact("GET /friends");
    CHECK_INT(nf2, nf + 1);
    WAIT(E.c, &L, cc_friend_requests_pending(E.c) == 1, 2000);
    CHECK_INT(cc_friend_requests_pending(E.c), 1); /* 重拉结果为准 */
    /* 好友资料：昵称、头像就地改；备注优先的显示名不变 */
    from = L.n;
    s_push("{\"type\":\"friend_profile_updated\",\"user_id\":\"u3\",\"username\":\"carl\",\"nickname\":\"Carlos\","
           "\"avatar_url\":\"https://a/c2\",\"avatar_object_key\":\"avatars/c2\"}");
    s_push("{\"type\":\"friend_profile_updated\",\"user_id\":\"u2\",\"username\":\"bea\",\"nickname\":\"Beatriz\"}");
    s_push("{\"type\":\"friend_profile_updated\",\"user_id\":\"u7\",\"username\":\"gus\",\"nickname\":\"Gus\"}");
    WAIT(E.c, &L, ecount(&L, CC_EV_FRIENDS, from) >= 2, 3000);
    CHECK(cc_friend_get(E.c, "u3", buf, sizeof buf) > 0 && has(buf, "\"nickname\":\"Carlos\",\"display_name\":\"Carlos\"") &&
          has(buf, "\"avatar_url\":\"https://a/c2\",\"avatar_object_key\":\"avatars/c2\""));
    CHECK(cc_friend_get(E.c, "u2", buf, sizeof buf) > 0 && has(buf, "\"nickname\":\"Beatriz\",\"display_name\":\"Bestie\"") &&
          has(buf, "\"avatar_url\":\"https://a/u2.png\"") && has(buf, "\"status\":\"online\"")); /* 没给的键不动 */
    CHECK_INT(cc_friend_is(E.c, "u7"), 0);
    idle(E.c, &L, 100);
    CHECK_INT(ecount(&L, CC_EV_FRIENDS, from), 2); /* 非好友不推 */
    /* 删号：服务端把用户名改成 deleted_<id> 占位推给好友，没带 account_deleted 也按已注销（同 iOS） */
    CHECK(cc_friend_get(E.c, "u2", buf, sizeof buf) > 0 && has(buf, "\"account_deleted\":false"));
    from = L.n;
    s_push("{\"type\":\"friend_profile_updated\",\"user_id\":\"u2\",\"username\":\"deleted_u2\"}");
    WAIT(E.c, &L, ecount(&L, CC_EV_FRIENDS, from) >= 1, 3000);
    CHECK(cc_friend_get(E.c, "u2", buf, sizeof buf) > 0 && has(buf, "\"username\":\"deleted_u2\"") &&
          has(buf, "\"account_deleted\":true"));
    /* 删好友 */
    from = L.n;
    s_push("{\"type\":\"friendship_deleted\",\"user_id\":\"u3\"}");
    s_push("{\"type\":\"friendship_deleted\",\"user_id\":\"bad id\"}");
    WAIT(E.c, &L, efind(&L, CC_EV_FRIENDS, 0, "\"count\":1", from) >= 0, 3000);
    CHECK_INT(cc_friend_is(E.c, "u3"), 0);
    CHECK(efind(&L, CC_EV_FRIENDS, 0, "\"count\":1", from) >= 0);
    /* 别的设备重置了二维码：没加载过也换上新的并推事件；缺令牌的忽略 */
    CHECK_INT(cc_my_qr_get(E.c, buf, sizeof buf), 0);
    from = L.n;
    s_push("{\"type\":\"user_qr_token_update\",\"token\":\"\",\"created_at\":\"" T1 "\",\"url\":\"u\",\"qr_content\":\"c\"}");
    s_push("{\"type\":\"user_qr_token_update\",\"token\":\"tk9\",\"created_at\":\"" T2 "\",\"url\":\"https://x/u/tk9\","
           "\"qr_content\":\"chatly://u/tk9\"}");
    WAIT(E.c, &L, efind(&L, CC_EV_MY_QR, 0, NULL, from) >= 0, 3000);
    CHECK(efind(&L, CC_EV_MY_QR, 0, "{\"token\":\"tk9\",\"created_at\":\"" T2 "\",\"url\":\"https://x/u/tk9\","
                                    "\"qr_content\":\"chatly://u/tk9\"}", from) >= 0);
    CHECK_INT(ecount(&L, CC_EV_MY_QR, from), 1);
    CHECK(cc_my_qr_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"token\":\"tk9\""));
    /* 重连：加载过的好友、申请、黑名单与二维码重取（拉黑不推送，二维码推送可能在断线期间丢了） */
    s_route("GET", "/users/blocked?limit=100&offset=0", 200, 0,
            "{\"items\":[{\"userId\":\"u5\",\"username\":\"eve\",\"blockedAt\":\"" T1 "\"}],\"total\":1}");
    done_ok(&E, &L, cc_blocked_load(E.c), "\"count\":1");
    s_route("GET", "/users/me/qr-token", 200, 0,
            "{\"token\":\"tk10\",\"created_at\":\"" T2 "\",\"url\":\"https://x/u/tk10\",\"qr_content\":\"chatly://u/tk10\"}");
    s_route("GET", "/users/blocked?limit=100&offset=0", 200, 0,
            "{\"items\":[{\"userId\":\"u6\",\"username\":\"fay\",\"blockedAt\":\"" T2 "\"}],\"total\":1}");
    nf = s_exact("GET /friends");
    nreq = s_count("GET /friends/requests");
    int nbl = s_count("GET /users/blocked"), nqr = s_exact("GET /users/me/qr-token");
    from = L.n;
    cc_ws_reconnect_now(E.c, CC_WS_NOW_RESUMED);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, from) >= 0 && s_exact("GET /friends") > nf &&
                      s_count("GET /friends/requests") > nreq && cc_user_is_blocked(E.c, "u6") == 1 &&
                      efind(&L, CC_EV_MY_QR, 0, "\"token\":\"tk10\"", from) >= 0, 5000);
    int ri = efind(&L, CC_EV_WS_RESYNC, 0, NULL, from);
    CHECK(ri >= 0 && L.ev[ri].code == 1); /* 重连 */
    CHECK_INT(s_exact("GET /friends"), nf + 1);
    CHECK_INT(s_count("GET /friends/requests"), nreq + 1);
    CHECK_INT(s_count("GET /users/blocked"), nbl + 1);
    CHECK_INT(s_exact("GET /users/me/qr-token"), nqr + 1);
    CHECK_INT(cc_user_is_blocked(E.c, "u5"), 0);
    CHECK_INT(cc_user_is_blocked(E.c, "u6"), 1);
    CHECK(cc_my_qr_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"token\":\"tk10\""));
    CHECK(efind(&L, CC_EV_FAILED, 0, NULL, from) < 0); /* 内部重取不报终态 */
    env_down(&E);
}
