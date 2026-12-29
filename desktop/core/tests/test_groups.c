/* 群管理（022 T041 核心接口）：经核心 + 环回假服务端（API：SRV_HTTP_FN + WS；群头像直传：SRV_PUT）驱动：纯函数（文本规范化、
 * 成员操作位、邀请码解析、链接预览状态）、我的群（去重、缓存、WS 改名 / 被移出 / 解散 / 退群、重连重拉、退出清空）、建群（入参、
 * 带头像：签名 → PUT → commit，头像失败不影响建群）、资料 / 公告 / 群规 / 权限开关 / 全员禁言 / 日志（游标）、转让、退群（群主本地
 * 拦下、404 也当已退）、解散、成员管理（管理员、移出、禁言）、拉人与邀请、邀请审核、收到的群邀请（缓存、WS 推送重拉、接受 / 拒绝）、
 * 入群申请与审核、邀请链接（增删重置、预览、加入）、上限与内部重取（桩宿主）。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/fileio.h"
#include "../src/groups.h"
#include "../src/imgcodec.h"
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

/* 最近一次路径等于 prefix（可带 ?查询）的请求行与请求体；"/rooms" 不会配上 "/rooms/g8/..." */
static void s_last(const char *prefix, char *line, size_t lcap, char *body, size_t bcap) {
    if (line) line[0] = 0;
    if (body) body[0] = 0;
    size_t pl = strlen(prefix);
    cc_mutex_lock(&g.mu);
    for (int i = g.nlog - 1; i >= 0; i--)
        if (strncmp(g.log[i], prefix, pl) == 0 && (g.log[i][pl] == 0 || g.log[i][pl] == '?')) {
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
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "groups-test", t_fixtures_dir);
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

/* 会话列表里有没有这个房间 */
static bool chat_has(cc_core *c, const char *room) {
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    bool f = false;
    for (size_t i = 0; v && i < v->count && !f; i++) f = v->rows[i].chat.room_id && !strcmp(v->rows[i].chat.room_id, room);
    cc_chat_list_release(v);
    return f;
}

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

#define T1 "2026-12-08T10:00:01Z"
#define T2 "2026-12-08T10:00:02Z"
#define CODE22 "AbCdEfGhIjKlMnOpQrSt_-"

static void write_file(const char *path, const char *data, size_t n) {
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f) return;
    fwrite(data, 1, n, f);
    fclose(f);
}

static void std_routes(void) {
    s_route("GET", "/chats", 200, 0, "[]");
    s_route("GET", "/chats/archived", 200, 0, "[]");
    s_route("GET", "/settings/general", 200, 0,
            "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\",\"content_audit_mode\":\"plaintext\"}}");
    s_route("POST", "/auth/logout", 200, 0, "{}");
}

/* g1：群主 u3，本人 u1 管理员，u4 管理员，u5 成员；g2：群主是本人，u4 管理员，u5 成员 */
static void group_routes(void) {
    s_route("GET", "/rooms/g1", 200, 0,
            "{\"success\":true,\"room\":{\"id\":\"g1\",\"name\":\"Uno\",\"room_type\":\"group\",\"owner_id\":\"u3\"}}");
    s_route("GET", "/rooms/g1/members", 200, 0,
            "[{\"user_id\":\"u3\",\"username\":\"carol\",\"role\":\"owner\"},{\"user_id\":\"u1\",\"username\":\"alice\","
            "\"role\":\"admin\"},{\"user_id\":\"u4\",\"username\":\"dave\",\"role\":\"admin\"},{\"user_id\":\"u5\","
            "\"username\":\"eve\",\"role\":\"member\"}]");
    s_route("GET", "/rooms/g1/announcement", 404, 0, "{\"code\":40401,\"message\":\"x\"}");
    s_route("GET", "/rooms/g1/settings", 404, 0, "{\"code\":40401,\"message\":\"x\"}");
    s_route("GET", "/rooms/g2", 200, 0,
            "{\"success\":true,\"room\":{\"id\":\"g2\",\"name\":\"Dos\",\"room_type\":\"group\",\"owner_id\":\"u1\"}}");
    s_route("GET", "/rooms/g2/members", 200, 0,
            "[{\"user_id\":\"u1\",\"username\":\"alice\",\"role\":\"owner\"},{\"user_id\":\"u4\",\"username\":\"dave\","
            "\"role\":\"admin\"},{\"user_id\":\"u5\",\"username\":\"eve\",\"role\":\"member\"}]");
    s_route("GET", "/rooms/g2/announcement", 404, 0, "{\"code\":40401,\"message\":\"x\"}");
    s_route("GET", "/rooms/g2/settings", 404, 0, "{\"code\":40401,\"message\":\"x\"}");
}

static const char *k_dir =
    "[{\"room_id\":\"g1\",\"name\":\"Uno\",\"description\":\"d1\",\"avatar_url\":null,\"avatar_object_key\":\"rooms/g1.png\","
    "\"member_count\":4,\"is_favorited\":true,\"favorited_at\":\"" T1 "\"},"
    "{\"room_id\":\"g2\",\"name\":\"Dos\",\"member_count\":3,\"is_favorited\":false},"
    "{\"room_id\":\"g1\",\"name\":\"dup\"},{\"name\":\"sin id\"},7,{\"room_id\":\"bad id\"}]";
static const char *k_dir_g2 = "[{\"room_id\":\"g2\",\"name\":\"Dos\",\"member_count\":3,\"is_favorited\":false}]";

/* 登录并连上 WS（同步完成） */
static bool up(env *E, elog *L, bool ws) {
    if (!env_up(E, ws)) return false;
    L->n = 0;
    if (!login(E, L)) {
        env_down(E);
        return false;
    }
    if (ws) {
        CHECK_INT(cc_ws_start(E->c), 0);
        WAIT(E->c, L, efind(L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    }
    return true;
}

static int groups_get(env *E, char *buf, size_t cap) { return cc_my_groups_get(E->c, buf, cap); }

/* ---------------------------------------------------------------- 纯函数 */

void test_gp_pure(void) {
    bool tl = true;
    char *s = cc_gp_text_norm(" \xE3\x80\x80 Hola \t\n", 64, &tl);
    CHECK(s && !strcmp(s, "Hola") && !tl);
    free(s);
    tl = true;
    CHECK(cc_gp_text_norm(" \t\xE3\x80\x80", 64, &tl) == NULL && !tl);
    CHECK(cc_gp_text_norm(NULL, 64, &tl) == NULL);
    char b[256];
    size_t o = 0;
    for (int i = 0; i < 64; i++) o += (size_t)snprintf(b + o, sizeof b - o, "\xC3\xA9");
    s = cc_gp_text_norm(b, 64, &tl);
    CHECK(s && strlen(s) == 128 && !tl); /* 64 个字符正好 */
    free(s);
    snprintf(b + o, sizeof b - o, "x");
    CHECK(cc_gp_text_norm(b, 64, &tl) == NULL && tl); /* 65 个超长：不截，报不合法 */

    /* 成员操作位（同 iOS GroupPolicy.memberActions） */
    const unsigned O_M = CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_TRANSFER | CC_GROUP_ACT_APPOINT_ADMIN | CC_GROUP_ACT_MUTE | CC_GROUP_ACT_BAN;
    const unsigned O_A = CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_TRANSFER | CC_GROUP_ACT_REVOKE_ADMIN;
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_OWNER, CC_GROUP_ROLE_MEMBER, false), (int)O_M);
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_OWNER, CC_GROUP_ROLE_ADMIN, false), (int)O_A);
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_ADMIN, CC_GROUP_ROLE_MEMBER, false),
              (int)(CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_MUTE | CC_GROUP_ACT_BAN));
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_ADMIN, CC_GROUP_ROLE_ADMIN, false), 0);
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_ADMIN, CC_GROUP_ROLE_OWNER, false), 0);
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_OWNER, CC_GROUP_ROLE_OWNER, false), 0);
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_MEMBER, CC_GROUP_ROLE_MEMBER, false), 0);
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_OWNER, CC_GROUP_ROLE_MEMBER, true), 0); /* 本人 */
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_OWNER, CC_GROUP_ROLE_NONE, false), 0);
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_OWNER, CC_GROUP_ROLE_UNKNOWN, false), (int)O_M); /* 同 iOS */
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_ADMIN, CC_GROUP_ROLE_UNKNOWN, false),
              (int)(CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_MUTE | CC_GROUP_ACT_BAN));
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_MEMBER, CC_GROUP_ROLE_UNKNOWN, false), 0);
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_ADMIN, CC_GROUP_ROLE_UNKNOWN, true), 0);
    CHECK_INT((int)cc_gp_member_actions(CC_GROUP_ROLE_UNKNOWN, CC_GROUP_ROLE_MEMBER, false), 0);

    /* 邀请码 */
    char code[GP_CODE_LEN + 1];
    static const char *const ok[] = {
        CODE22,
        " \n" CODE22 "\t",
        "https://www.imchatly.com/g/" CODE22,
        "HTTPS://WWW.IMCHATLY.COM/g/" CODE22,
        "http://a.imchatly.com/g/" CODE22 "/",
        "https://www.imchatly.com/g/" CODE22 "?from=qr",
        "https://www.imchatly.com/g/" CODE22 "#x",
        "https://a.imchatly.com/g/" CODE22 "/?x=1",
    };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        bool r = cc_gp_invite_code(ok[i], code);
        CHECK(r && !strcmp(code, CODE22));
        if (!r) fprintf(stderr, "  should parse: %s\n", ok[i]);
    }
    static const char *const bad[] = {
        "https://evil.com/g/" CODE22,
        "https://www.imchatly.com.evil.com/g/" CODE22,
        "https://www.imchatly.com@evil.com/g/" CODE22,
        "https://www.imchatly.com/g/" CODE22 "/extra",
        "https://www.imchatly.com/u/" CODE22,
        "ftp://www.imchatly.com/g/" CODE22,
        "https://www.imchatly.com/g/",
        "AbCdEfGhIjKlMnOpQrSt_",   /* 21 */
        "AbCdEfGhIjKlMnOpQrSt_-x", /* 23 */
        "AbCdEfGhIjKlMnOpQrSt_!",
        "https://www.imchatly.com/g/" CODE22 "x",
        "",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        bool r = cc_gp_invite_code(bad[i], code);
        CHECK(!r && code[0] == 0);
        if (r) fprintf(stderr, "  should reject: %s\n", bad[i]);
    }
    CHECK(!cc_gp_invite_code(NULL, code));
    char out[GP_CODE_LEN + 1];
    CHECK_INT(cc_group_invite_code_parse("https://www.imchatly.com/g/" CODE22, out, GP_CODE_LEN), 0); /* 放不下 */
    CHECK_INT(cc_group_invite_code_parse("https://www.imchatly.com/g/" CODE22, out, sizeof out), GP_CODE_LEN);
    CHECK_STR(out, CODE22);
    CHECK_INT(cc_group_invite_code_parse("nope", out, sizeof out), 0);
    CHECK_STR(out, "");

    /* 预览状态顺序 */
    /* 服务端真实组合：只有 active / full 带 room；revoked / expired / dissolved 的 room 为 null，不再看 room */
    CHECK_STR(cc_gp_link_state("revoked", true, true, true, 1, true), "member");
    CHECK_STR(cc_gp_link_state("revoked", false, true, true, 1, true), "banned");
    CHECK_STR(cc_gp_link_state("dissolved", false, false, false, -1, false), "dissolved");
    CHECK_STR(cc_gp_link_state("revoked", false, false, false, -1, false), "revoked"); /* room 为 null 也不是解散 */
    CHECK_STR(cc_gp_link_state("expired", false, false, false, -1, true), "expired");
    CHECK_STR(cc_gp_link_state("full", false, false, true, 1, true), "full");
    CHECK_STR(cc_gp_link_state("weird", false, false, true, 1, true), "revoked"); /* 未知状态同 iOS 归为 revoked */
    CHECK_STR(cc_gp_link_state(NULL, false, false, false, -1, false), "revoked");
    CHECK_STR(cc_gp_link_state("active", false, false, true, 1, true), "approved");
    CHECK_STR(cc_gp_link_state("active", false, false, true, -1, true), "pending");
    CHECK_STR(cc_gp_link_state("active", false, false, false, 0, true), "pending");
    CHECK_STR(cc_gp_link_state("active", false, false, false, 2, true), "require_review"); /* 被拒可再申请 */
    CHECK_STR(cc_gp_link_state("active", false, false, false, -1, false), "joinable");
}

/* ---------------------------------------------------------------- 我的群 */

void test_gp_my_groups(void) {
    fresh();
    s_reset();
    std_routes();
    group_routes();
    env E;
    static elog L;
    static char buf[16384];
    if (!up(&E, &L, true)) return;
    CHECK_INT(groups_get(&E, buf, sizeof buf), 0); /* 没加载过 */
    CHECK_INT(cc_my_groups_get(NULL, buf, sizeof buf), CC_ERR_INVALID);
    s_route("GET", "/groups/directory", 200, 0, k_dir);
    int from = L.n;
    done_ok(&E, &L, cc_my_groups_load(E.c), "{\"count\":2,\"truncated\":false}");
    CHECK(efind(&L, CC_EV_MY_GROUPS, 0, "{\"count\":2,\"truncated\":false}", from) >= 0);
    CHECK(groups_get(&E, buf, sizeof buf) > 0);
    CHECK(has(buf, "\"truncated\":false,\"items\":[{\"room_id\":\"g1\",\"name\":\"Uno\",\"description\":\"d1\",\"avatar_url\":null,"
                   "\"avatar_object_key\":\"rooms/g1.png\",\"member_count\":4,\"is_favorited\":true,\"favorited_at\":\"" T1
                   "\",\"my_role\":0}"));
    CHECK(has(buf, "{\"room_id\":\"g2\",\"name\":\"Dos\",\"description\":null,\"avatar_url\":null,\"avatar_object_key\":null,"
                   "\"member_count\":3,\"is_favorited\":false,\"favorited_at\":null,\"my_role\":0}]}"));
    CHECK_INT(occurrences(buf, "\"room_id\""), 2); /* 重复、没 ID、非对象、ID 不合法的丢掉 */
    char small[16];
    CHECK_INT(groups_get(&E, small, sizeof small), CC_ERR_TOO_BIG);
    CHECK_STR(small, "");
    /* 群资料加载后带本人角色 */
    done_ok(&E, &L, cc_group_load(E.c, "g1"), NULL);
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && has(buf, "\"favorited_at\":\"" T1 "\",\"my_role\":2}"));

    /* 本人被禁言 / 解禁（WS group_member_changed muted / unmuted）：群资料里的本人禁言状态就地改；别人的不动 */
    cc_group_policy pol;
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g1\",\"member_id\":\"u5\",\"change_type\":\"muted\","
           "\"until\":null}");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g1\",\"member_id\":\"u1\",\"change_type\":\"muted\","
           "\"until\":\"2099-01-01T00:00:00Z\"}");
    WAIT(E.c, &L, cc_group_policy_get(E.c, "g1", &pol) == 0 && pol.my_muted, 3000);
    CHECK(cc_group_policy_get(E.c, "g1", &pol) == 0 && pol.my_muted && pol.my_mute_until_ms == 4070908800000LL);
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g1\",\"member_id\":\"u5\",\"change_type\":\"unmuted\"}");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g1\",\"member_id\":\"u1\",\"change_type\":\"unmuted\"}");
    WAIT(E.c, &L, cc_group_policy_get(E.c, "g1", &pol) == 0 && !pol.my_muted, 3000);
    CHECK(cc_group_policy_get(E.c, "g1", &pol) == 0 && !pol.my_muted && pol.my_mute_until_ms == 0);
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g1\",\"member_id\":\"u5\",\"change_type\":\"muted\"}");
    idle(E.c, &L, 150);
    CHECK(cc_group_policy_get(E.c, "g1", &pol) == 0 && !pol.my_muted); /* 别人被禁言：本人状态不变 */
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g1\",\"member_id\":\"u1\",\"change_type\":\"muted\"}");
    WAIT(E.c, &L, cc_group_policy_get(E.c, "g1", &pol) == 0 && pol.my_muted, 3000);
    CHECK(pol.my_muted && pol.my_mute_until_ms == 0); /* 不带 until：永久 */
    /* 已禁言再禁言（改时长，member_id 大写）：截止时间要跟着改 */
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g1\",\"member_id\":\"U1\",\"change_type\":\"muted\","
           "\"until\":\"2099-01-01T00:00:00Z\"}");
    WAIT(E.c, &L, cc_group_policy_get(E.c, "g1", &pol) == 0 && pol.my_mute_until_ms == 4070908800000LL, 3000);
    CHECK(pol.my_muted && pol.my_mute_until_ms == 4070908800000LL);

    /* WS 改名改头像：就地改 */
    from = L.n;
    s_push("{\"type\":\"room_updated\",\"room_id\":\"g1\",\"room_name\":\"Uno bis\",\"avatar_url\":\"https://x/a.png\","
           "\"description\":null}");
    /* 缓存先改、事件随后入队：两者都等 */
    WAIT(E.c, &L, groups_get(&E, buf, sizeof buf) > 0 && has(buf, "Uno bis") && efind(&L, CC_EV_MY_GROUPS, 0, NULL, from) >= 0,
         3000);
    CHECK(has(buf, "\"name\":\"Uno bis\",\"description\":null,\"avatar_url\":\"https://x/a.png\","
                   "\"avatar_object_key\":\"rooms/g1.png\",\"member_count\":4"));
    CHECK(efind(&L, CC_EV_MY_GROUPS, 0, NULL, from) >= 0);

    /* 有人入群：重拉（人数） */
    int nd = s_exact("GET /groups/directory");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g2\",\"member_id\":\"u7\",\"change_type\":\"joined\"}");
    WAIT(E.c, &L, s_exact("GET /groups/directory") > nd, 3000);
    CHECK_INT(s_exact("GET /groups/directory"), nd + 1);

    /* 本人被移出：删掉，推 CC_EV_GROUP_REMOVED */
    s_route("GET", "/groups/directory", 200, 0, k_dir_g2);
    idle(E.c, &L, 100);
    from = L.n;
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g1\",\"member_id\":\"U1\",\"change_type\":\"kicked\"}");
    WAIT(E.c, &L, efind(&L, CC_EV_GROUP_REMOVED, 0, "\"room_id\":\"g1\"", from) >= 0, 3000);
    CHECK(efind(&L, CC_EV_GROUP_REMOVED, 0, "{\"room_id\":\"g1\",\"reason\":\"kicked\"}", from) >= 0);
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && !has(buf, "\"g1\"") && has(buf, "\"g2\""));
    /* 别人被移出：只重拉 */
    nd = s_exact("GET /groups/directory");
    from = L.n;
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g2\",\"member_id\":\"u5\",\"change_type\":\"kicked\"}");
    WAIT(E.c, &L, s_exact("GET /groups/directory") > nd, 3000);
    CHECK(efind(&L, CC_EV_GROUP_REMOVED, 0, NULL, from) < 0);

    /* 解散 */
    from = L.n;
    s_push("{\"type\":\"group_dissolved\",\"room_id\":\"g2\"}");
    WAIT(E.c, &L, efind(&L, CC_EV_GROUP_REMOVED, 0, "\"reason\":\"dissolved\"", from) >= 0, 3000);
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && !has(buf, "\"g2\"") && has(buf, "\"items\":[]"));

    /* 别的设备删聊天并退群；不退群的删聊天不动 */
    s_route("GET", "/groups/directory", 200, 0, k_dir);
    done_ok(&E, &L, cc_my_groups_load(E.c), "\"count\":2");
    from = L.n;
    s_push("{\"type\":\"chat_deleted\",\"room_id\":\"g1\",\"left_group\":false}");
    s_push("{\"type\":\"chat_deleted\",\"room_id\":\"g2\",\"left_group\":true}");
    WAIT(E.c, &L, efind(&L, CC_EV_GROUP_REMOVED, 0, "{\"room_id\":\"g2\",\"reason\":\"left\"}", from) >= 0, 3000);
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && has(buf, "\"g1\"") && !has(buf, "\"g2\""));
    CHECK_INT(ecount(&L, CC_EV_GROUP_REMOVED, from), 1);
    /* 同一群随后再来移除事件（本机退群后服务端也推）：不重复推；本人重新入群后再被移出照常推 */
    s_push("{\"type\":\"group_dissolved\",\"room_id\":\"G2\"}");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g2\",\"member_id\":\"U1\",\"change_type\":\"kicked\"}");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g1\",\"member_id\":\"u1\",\"change_type\":\"left\"}");
    WAIT(E.c, &L, efind(&L, CC_EV_GROUP_REMOVED, 0, "\"room_id\":\"g1\"", from) >= 0, 3000); /* 前两条已处理完 */
    CHECK_INT(ecount(&L, CC_EV_GROUP_REMOVED, from), 2);
    CHECK(efind(&L, CC_EV_GROUP_REMOVED, 0, "\"reason\":\"dissolved\"", from) < 0);
    from = L.n;
    s_route("GET", "/groups/directory", 200, 0, "[]"); /* 重拉里没有 g2：只靠本人入群事件清掉去重记录 */
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g2\",\"member_id\":\"u1\",\"change_type\":\"joined\"}");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g2\",\"member_id\":\"u1\",\"change_type\":\"kicked\"}");
    WAIT(E.c, &L, efind(&L, CC_EV_GROUP_REMOVED, 0, "{\"room_id\":\"g2\",\"reason\":\"kicked\"}", from) >= 0, 3000);
    CHECK_INT(ecount(&L, CC_EV_GROUP_REMOVED, from), 1);
    /* bb0fa1cae 复核：10 秒去重期间被重新拉进群（推给本人的 room_created）也清掉去重记录，再被移出照常推 */
    from = L.n;
    s_push("{\"type\":\"room_created\",\"room_id\":\"G2\",\"room_type\":\"group\"}");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"g2\",\"member_id\":\"u1\",\"change_type\":\"kicked\"}");
    WAIT(E.c, &L, efind(&L, CC_EV_GROUP_REMOVED, 0, "{\"room_id\":\"g2\",\"reason\":\"kicked\"}", from) >= 0, 3000);
    CHECK_INT(ecount(&L, CC_EV_GROUP_REMOVED, from), 1);
    s_route("GET", "/groups/directory", 200, 0, k_dir);
    done_ok(&E, &L, cc_my_groups_load(E.c), "\"count\":2");

    /* 有人把我拉进新群：重拉 */
    nd = s_exact("GET /groups/directory");
    s_push("{\"type\":\"room_created\",\"room_id\":\"g9\",\"room_type\":\"group\"}");
    WAIT(E.c, &L, s_exact("GET /groups/directory") > nd, 3000);

    /* 重连：加载过的重拉；拉取失败（内部）不报终态 */
    idle(E.c, &L, 100);
    s_route("GET", "/groups/directory", 500, 0, "{\"code\":50000,\"message\":\"x\"}");
    nd = s_exact("GET /groups/directory");
    from = L.n;
    cc_ws_reconnect_now(E.c, CC_WS_NOW_RESUMED);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, from) >= 0 && s_exact("GET /groups/directory") > nd, 5000);
    idle(E.c, &L, 100);
    CHECK_INT(s_exact("GET /groups/directory"), nd + 1);
    CHECK(efind(&L, CC_EV_FAILED, 0, NULL, from) < 0);
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && has(buf, "\"g1\"")); /* 失败保留旧表 */
    /* 公开加载失败：FAILED，表不变 */
    failed(&E, &L, cc_my_groups_load(E.c), "\"status\":500");
    s_route("GET", "/groups/directory", 200, 0, "{\"items\":[]}");
    failed(&E, &L, cc_my_groups_load(E.c), "\"kind\":\"decoding\"");
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && has(buf, "\"g1\""));

    /* 目录里 ID 是大写、推送里是小写：照样就地改（ID 不分大小写） */
    s_route("GET", "/groups/directory", 200, 0, "[{\"room_id\":\"AB1\",\"name\":\"Mayus\",\"member_count\":2}]");
    done_ok(&E, &L, cc_my_groups_load(E.c), "\"count\":1");
    s_push("{\"type\":\"room_updated\",\"room_id\":\"ab1\",\"room_name\":\"Cambiado\"}");
    WAIT(E.c, &L, groups_get(&E, buf, sizeof buf) > 0 && has(buf, "Cambiado"), 3000);
    CHECK(has(buf, "\"name\":\"Cambiado\""));

    /* 退出：清空 */
    cc_req lo = cc_auth_logout(E.c);
    WAIT(E.c, &L, efinal(&L, lo) >= 0, 3000);
    CHECK_INT(groups_get(&E, buf, sizeof buf), 0);
    CHECK_INT((int)cc_my_groups_load(E.c), 0); /* 未登录 */
    env_down(&E);
}

/* ---------------------------------------------------------------- 建群 */

/* 目录树里名字含 needle 的文件个数 */
typedef struct {
    const char *dir, *needle;
    int n;
} cnt_ctx;

static int count_named(const char *dir, const char *needle);

static int cnt_fn(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)size;
    cnt_ctx *x = (cnt_ctx *)user;
    char p[1400];
    snprintf(p, sizeof p, "%s" SEP "%s", x->dir, name);
    if (is_dir) x->n += count_named(p, x->needle);
    else if (strstr(name, x->needle)) x->n++;
    return 0;
}

static int count_named(const char *dir, const char *needle) {
    cnt_ctx x = { dir, needle, 0 };
    cc_dir_list(dir, cnt_fn, &x);
    return x.n;
}

static bool make_jpeg(const char *path, int w, int h) {
    cc_imgc_px px;
    memset(&px, 0, sizeof px);
    px.w = w;
    px.h = h;
    px.rgba = malloc((size_t)w * (size_t)h * 4);
    if (!px.rgba) return false;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *p = px.rgba + ((size_t)y * (size_t)w + (size_t)x) * 4;
            p[0] = (uint8_t)(x * 255 / w);
            p[1] = (uint8_t)(y * 255 / h);
            p[2] = (uint8_t)((x ^ y) & 0xFF);
            p[3] = 255;
        }
    int rc = cc_imgc_encode(&px, false, 95, path);
    free(px.rgba);
    return rc == CC_IMGC_OK;
}

static void avatar_routes(const char *room, bool dedup) {
    char path[96], body[512];
    cc_mutex_lock(&g.mu);
    int pp = g.put_port;
    cc_mutex_unlock(&g.mu);
    snprintf(path, sizeof path, "/rooms/%s/avatar/direct-upload", room);
    if (dedup)
        snprintf(body, sizeof body, "{\"success\":true,\"message\":\"ok\",\"key\":\"rooms/%s/a.jpg\",\"signature\":null}", room);
    else
        snprintf(body, sizeof body,
                 "{\"success\":true,\"message\":\"ok\",\"key\":\"rooms/%s/a.jpg\",\"signature\":{\"url\":"
                 "\"http://127.0.0.1:%d/obj/ok-%s\",\"method\":\"PUT\",\"headers\":{},\"key\":\"rooms/%s/a.jpg\"}}",
                 room, pp, room, room);
    s_route("POST", path, 200, 0, body);
    snprintf(path, sizeof path, "/rooms/%s/avatar/commit", room);
    snprintf(body, sizeof body, "{\"success\":true,\"message\":\"ok\",\"avatar_url\":\"https://cdn/%s.jpg\"}", room);
    s_route("POST", path, 200, 0, body);
}

void test_gp_create(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    static elog L;
    static char buf[16384], line[256], body[8192];
    if (!up(&E, &L, false)) return;
    const char *two[] = { "U4", "u5", "u4" };
    cc_group_create_in in;
    memset(&in, 0, sizeof in);
    in.name = "  Equipo  ";
    in.description = "  ";
    in.member_ids = two;
    in.member_count = 3;
    /* 入参 */
    CHECK_INT((int)cc_group_create(E.c, NULL), 0);
    cc_group_create_in x = in;
    x.name = " \t ";
    CHECK_INT((int)cc_group_create(E.c, &x), 0);
    char longname[200];
    size_t o = 0;
    for (int i = 0; i < 65; i++) o += (size_t)snprintf(longname + o, sizeof longname - o, "n");
    x = in;
    x.name = longname; /* 65 个 */
    CHECK_INT((int)cc_group_create(E.c, &x), 0);
    longname[64] = 0;
    x.member_count = 0;
    CHECK_INT((int)cc_group_create(E.c, &x), 0);
    x = in;
    const char *badid[] = { "u4", "bad id" };
    x.member_ids = badid;
    x.member_count = 2;
    CHECK_INT((int)cc_group_create(E.c, &x), 0);
    static const char *many[200];
    for (int i = 0; i < 200; i++) many[i] = "u4";
    x = in;
    x.member_ids = many;
    x.member_count = 200; /* 超过 199（去重前就拦） */
    CHECK_INT((int)cc_group_create(E.c, &x), 0);
    x.avatar_path = "";
    x.member_count = 1;
    CHECK_INT((int)cc_group_create(E.c, &x), 0);
    CHECK_INT(s_count("POST /rooms"), 0);

    /* 不带头像：名称去空白、简介空不带、成员去重转小写；加载过的我的群插到最前 */
    s_route("GET", "/groups/directory", 200, 0, k_dir_g2);
    done_ok(&E, &L, cc_my_groups_load(E.c), "\"count\":1");
    s_route("POST", "/rooms", 200, 0,
            "{\"room\":{\"id\":\"g7\",\"name\":\"Equipo\",\"room_type\":\"group\",\"owner_id\":\"u1\"},"
            "\"added_user_ids\":[\"u4\"],\"invited_user_ids\":[\"u5\"],\"rejected_user_ids\":[],\"rejected\":[]}");
    int nchats = s_exact("GET /chats");
    int from = L.n;
    int i = done_ok(&E, &L, cc_group_create(E.c, &in), "\"room\":{\"id\":\"g7\"");
    CHECK(i >= 0 && has(L.ev[i].payload, "\"added_user_ids\":[\"u4\"],\"invited_user_ids\":[\"u5\"],\"rejected_user_ids\":[],"
                                         "\"rejected\":[],\"avatar\":null}"));
    s_last("POST /rooms", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"name\":\"Equipo\",\"room_type\":\"group\",\"member_ids\":[\"u4\",\"u5\"]}");
    /* 先就地插入（count 2），随后重拉以服务端为准（这里目录只回 g2，count 1） */
    int ins = efind(&L, CC_EV_MY_GROUPS, 0, "\"count\":2", from);
    CHECK(ins >= 0);
    WAIT(E.c, &L, efind(&L, CC_EV_MY_GROUPS, 0, "\"count\":1", ins + 1) >= 0, 3000);
    CHECK(efind(&L, CC_EV_MY_GROUPS, 0, "\"count\":1", ins + 1) >= 0);
    WAIT(E.c, &L, s_exact("GET /chats") > nchats, 3000); /* 会话列表重同步 */
    CHECK(s_exact("GET /chats") > nchats);

    /* 带头像（大图压缩成 1024 JPEG）：签名 → PUT → commit；DONE 带 avatar_url */
    char img[1200];
    snprintf(img, sizeof img, "%s" SEP "pick.jpg", g_dir);
    bool real = strcmp(cc_imgc_backend(), "无") != 0;
    if (real) CHECK(make_jpeg(img, 2000, 1500));
    else write_file(img, "\xFF\xD8\xFF-fake", 8);
    avatar_routes("g8", false);
    /* 建完的重拉失败（内部、不报终态）保留就地插入并补上头像的那项，便于核对 */
    s_route("GET", "/groups/directory", 500, 0, "{\"code\":50000,\"message\":\"x\"}");
    s_route("POST", "/rooms", 200, 0,
            "{\"room\":{\"id\":\"g8\",\"name\":\"Foto\",\"room_type\":\"group\"},\"added_user_ids\":[\"u4\"]}");
    in.name = "Foto";
    in.description = " Hola ";
    in.member_count = 1;
    in.avatar_path = img;
    i = done_ok(&E, &L, cc_group_create(E.c, &in), "\"avatar\":{\"ok\":true,\"avatar_url\":\"https://cdn/g8.jpg\"}");
    CHECK(i >= 0 && has(L.ev[i].payload, "\"invited_user_ids\":[],\"rejected_user_ids\":[],\"rejected\":[]")); /* 缺省补空表 */
    s_last("POST /rooms", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"name\":\"Foto\",\"description\":\"Hola\",\"room_type\":\"group\",\"member_ids\":[\"u4\"]}");
    s_last("POST /rooms/g8/avatar/direct-upload", line, sizeof line, body, sizeof body);
    CHECK(has(body, "\"filename\":\"") && has(body, "\"content_type\":\"image/jpeg\"") && has(body, "\"hash_alg\":2") &&
          has(body, "\"hash_value\":\""));
    if (real) {
        CHECK(has(body, "\"filename\":\"group-avatar.jpg\""));
        uint64_t osz = 0;
        int64_t omt = 0;
        char fs[64];
        CHECK(cc_path_stat(img, &osz, &omt) == 0 && osz > 0);
        snprintf(fs, sizeof fs, "\"file_size\":%llu,", (unsigned long long)osz);
        CHECK(!has(body, fs)); /* 压缩过：传的不是原图 */
    }
    s_last("POST /rooms/g8/avatar/commit", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"key\":\"rooms/g8/a.jpg\"}");
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && has(buf, "{\"room_id\":\"g8\",\"name\":\"Foto\",\"description\":null," /* 按响应 room */
                                                         "\"avatar_url\":\"https://cdn/g8.jpg\""));
    /* 临时压缩文件不留 */
    char tmpd[1200];
    snprintf(tmpd, sizeof tmpd, "%s" SEP "accounts", g_dir);
    CHECK_INT(count_named(tmpd, "gp-avatar"), 0);

    /* 头像签名被拒（200 + success false）：建群照样成功，avatar 标出失败阶段 */
    s_route("POST", "/rooms/g8/avatar/direct-upload", 200, 0, "{\"success\":false,\"message\":\"tipo no permitido\",\"key\":\"rooms/g8/x.jpg\"}");
    int nc = s_count("POST /rooms/g8/avatar/commit");
    i = done_ok(&E, &L, cc_group_create(E.c, &in), "\"avatar\":{\"ok\":false,\"stage\":\"sign\",\"message\":\"tipo no permitido\"");
    CHECK_INT(s_count("POST /rooms/g8/avatar/commit"), nc);
    /* 头像文件不存在：prepare */
    in.avatar_path = "/nonexistent/x.jpg";
    done_ok(&E, &L, cc_group_create(E.c, &in), "\"stage\":\"prepare\"");
    /* 建群被拒：FAILED，不传头像 */
    in.avatar_path = img;
    s_route("POST", "/rooms", 403, 0, "{\"code\":40301,\"message\":\"bloqueado\"}");
    int ns = s_count("POST /rooms/g8/avatar/direct-upload");
    failed(&E, &L, cc_group_create(E.c, &in), "\"code\":40301");
    CHECK_INT(s_count("POST /rooms/g8/avatar/direct-upload"), ns);
    /* 响应没有 room.id：格式错误 */
    s_route("POST", "/rooms", 200, 0, "{\"room\":{\"name\":\"x\"}}");
    failed(&E, &L, cc_group_create(E.c, &in), "\"kind\":\"decoding\"");
    env_down(&E);
}

/* ---------------------------------------------------------------- 资料、公告、群规、设置、日志、转让 */

void test_gp_manage(void) {
    fresh();
    s_reset();
    std_routes();
    group_routes();
    env E;
    static elog L;
    static char buf[16384], line[512], body[8192];
    if (!up(&E, &L, false)) return;
    s_route("GET", "/groups/directory", 200, 0, k_dir);
    done_ok(&E, &L, cc_my_groups_load(E.c), "\"count\":2");
    done_ok(&E, &L, cc_group_load(E.c, "g1"), NULL);

    /* 改名 / 简介 */
    CHECK_INT((int)cc_group_update(E.c, "g1", NULL, NULL), 0);
    CHECK_INT((int)cc_group_update(E.c, "g1", "  ", NULL), 0); /* 群名不能为空 */
    CHECK_INT((int)cc_group_update(E.c, "bad id", "x", NULL), 0);
    s_route("PATCH", "/rooms/g1", 200, 0,
            "{\"success\":true,\"message\":\"ok\",\"room\":{\"id\":\"g1\",\"name\":\"Nuevo\",\"description\":\"\","
            "\"avatar_url\":null,\"room_type\":\"group\"}}");
    int ng = s_exact("GET /rooms/g1");
    int i = done_ok(&E, &L, cc_group_update(E.c, "G1", " Nuevo ", " \t"), "\"name\":\"Nuevo\"");
    s_last("PATCH /rooms/g1", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"name\":\"Nuevo\",\"description\":\"\"}"); /* 清空传空串 */
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && has(buf, "{\"room_id\":\"g1\",\"name\":\"Nuevo\",\"description\":\"\",\"avatar_url\":null,"
                                                         "\"avatar_object_key\":\"rooms/g1.png\""));
    WAIT(E.c, &L, s_exact("GET /rooms/g1") > ng, 3000); /* 群资料加载过：重拉 */
    CHECK(s_exact("GET /rooms/g1") > ng);
    (void)i;
    done_ok(&E, &L, cc_group_update(E.c, "g1", NULL, "Solo desc"), NULL);
    s_last("PATCH /rooms/g1", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"description\":\"Solo desc\"}");
    s_route("PATCH", "/rooms/g1", 200, 0, "{\"success\":true}");
    failed(&E, &L, cc_group_update(E.c, "g1", "A", NULL), "\"kind\":\"decoding\"");
    s_route("PATCH", "/rooms/g1", 403, 0, "{\"code\":40301,\"message\":\"no\"}");
    failed(&E, &L, cc_group_update(E.c, "g1", "A", NULL), "\"code\":40301");

    /* 头像 */
    avatar_routes("g1", true); /* 同内容传过：不 PUT 直接提交 */
    char img[1200];
    snprintf(img, sizeof img, "%s" SEP "a.png", g_dir);
    write_file(img, "\x89PNG-fake", 9);
    i = done_ok(&E, &L, cc_group_avatar_set(E.c, "g1", img), "{\"room_id\":\"g1\",\"avatar_url\":\"https://cdn/g1.jpg\"}");
    s_last("POST /rooms/g1/avatar/direct-upload", line, sizeof line, body, sizeof body);
    CHECK(has(body, "\"filename\":\"group-avatar.png\",\"content_type\":\"image/png\",\"file_size\":9"));
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && has(buf, "\"avatar_url\":\"https://cdn/g1.jpg\""));
    char txt[1200];
    snprintf(txt, sizeof txt, "%s" SEP "a.txt", g_dir);
    write_file(txt, "x", 1);
    failed(&E, &L, cc_group_avatar_set(E.c, "g1", txt), "\"stage\":\"prepare\"");
    s_route("POST", "/rooms/g1/avatar/commit", 500, 0, "{\"code\":50000,\"message\":\"x\"}");
    failed(&E, &L, cc_group_avatar_set(E.c, "g1", img), "\"stage\":\"commit\"");
    s_route("POST", "/rooms/g1/avatar/direct-upload", 403, 0, "{\"code\":40301,\"message\":\"no\"}");
    failed(&E, &L, cc_group_avatar_set(E.c, "g1", img), "\"stage\":\"sign\"");
    CHECK_INT((int)cc_group_avatar_set(E.c, "g1", ""), 0);

    /* 公告 */
    char ann[2100];
    size_t o = 0;
    for (int k = 0; k < 501; k++) o += (size_t)snprintf(ann + o, sizeof ann - o, "\xC3\xB1");
    CHECK_INT((int)cc_group_announcement_set(E.c, "g1", ann), 0); /* 501 个 */
    CHECK_INT((int)cc_group_announcement_set(E.c, "g1", "  "), 0);
    s_route("PUT", "/rooms/g1/announcement", 200, 0, "{\"roomId\":\"g1\",\"content\":\"Hola\"}");
    s_route("DELETE", "/rooms/g1/announcement", 204, 0, "");
    done_ok(&E, &L, cc_group_announcement_set(E.c, "g1", " Hola "), "{\"room_id\":\"g1\",\"content\":\"Hola\"}");
    s_last("PUT /rooms/g1/announcement", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"content\":\"Hola\"}");
    done_ok(&E, &L, cc_group_announcement_set(E.c, "g1", NULL), "{\"room_id\":\"g1\",\"content\":null}");
    CHECK_INT(s_count("DELETE /rooms/g1/announcement"), 1);
    s_route("DELETE", "/rooms/g1/announcement", 404, 0, "{\"code\":40401,\"message\":\"x\"}");
    failed(&E, &L, cc_group_announcement_set(E.c, "g1", NULL), "\"code\":40401");

    /* 群规 */
    s_route("GET", "/rooms/g1/rules", 200, 0, "{\"rules\":[{\"id\":\"r1\",\"title\":\"T\",\"content\":\"C\",\"order_index\":0}]}");
    done_ok(&E, &L, cc_group_rules_load(E.c, "g1"), "{\"room_id\":\"g1\",\"rules\":[{\"id\":\"r1\"");
    s_route("GET", "/rooms/g1/rules", 200, 0, "{\"rules\":{}}");
    failed(&E, &L, cc_group_rules_load(E.c, "g1"), "\"kind\":\"decoding\"");
    CHECK_INT((int)cc_group_rule_save(E.c, "g1", NULL, "T", NULL, -1, -1), 0); /* 新建要 content */
    CHECK_INT((int)cc_group_rule_save(E.c, "g1", NULL, " ", "C", -1, -1), 0);
    CHECK_INT((int)cc_group_rule_save(E.c, "g1", "r1", NULL, NULL, -1, -1), 0); /* 什么都不改 */
    CHECK_INT((int)cc_group_rule_save(E.c, "g1", "r1", NULL, NULL, -1, 2), 0);
    s_route("POST", "/rooms/g1/rules", 200, 0, "{\"rule\":{\"id\":\"r2\",\"title\":\"T2\"}}");
    done_ok(&E, &L, cc_group_rule_save(E.c, "g1", NULL, " T2 ", " C2 ", 3, -1), "{\"id\":\"r2\",\"title\":\"T2\"}");
    s_last("POST /rooms/g1/rules", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"title\":\"T2\",\"content\":\"C2\",\"order_index\":3}");
    s_route("PATCH", "/rooms/g1/rules/r2", 200, 0, "{\"rule\":{\"id\":\"r2\",\"is_active\":false}}");
    done_ok(&E, &L, cc_group_rule_save(E.c, "g1", "r2", NULL, NULL, -1, 0), "\"is_active\":false");
    s_last("PATCH /rooms/g1/rules/r2", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"is_active\":false}");
    s_route("PATCH", "/rooms/g1/rules/r2", 200, 0, "{\"rule\":{}}");
    failed(&E, &L, cc_group_rule_save(E.c, "g1", "r2", "x", NULL, -1, -1), "\"kind\":\"decoding\"");
    s_route("DELETE", "/rooms/g1/rules/r2", 204, 0, "");
    done_ok(&E, &L, cc_group_rule_delete(E.c, "g1", "r2"), "{\"room_id\":\"g1\",\"rule_id\":\"r2\"}");

    /* 权限开关与全员禁言：之后群资料重拉 */
    cc_group_settings_in st;
    cc_group_settings_in_init(&st);
    CHECK_INT((int)cc_group_settings_set(E.c, "g1", &st), 0); /* 全不改 */
    st.member_can_invite = 2;
    CHECK_INT((int)cc_group_settings_set(E.c, "g1", &st), 0);
    cc_group_settings_in_init(&st);
    st.member_can_invite = 0;
    st.invite_requires_approval = 1;
    st.require_admin_to_add_friends = 1;
    s_route("PATCH", "/rooms/g1/settings", 200, 0, "{\"settings\":{\"member_can_invite\":false}}");
    ng = s_exact("GET /rooms/g1/settings");
    done_ok(&E, &L, cc_group_settings_set(E.c, "g1", &st), "{\"room_id\":\"g1\",\"settings\":{\"member_can_invite\":false}}");
    s_last("PATCH /rooms/g1/settings", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"member_can_invite\":false,\"invite_requires_approval\":true,\"require_admin_to_add_friends\":true}");
    WAIT(E.c, &L, s_exact("GET /rooms/g1/settings") > ng, 3000);
    CHECK(s_exact("GET /rooms/g1/settings") > ng);
    CHECK_INT((int)cc_group_global_mute(E.c, "g1", true, -1), 0);
    CHECK_INT((int)cc_group_global_mute(E.c, "g1", true, 525601), 0);
    s_route("POST", "/rooms/g1/mutes/global", 200, 0, "{\"settings\":{\"global_mute_enabled\":true}}");
    done_ok(&E, &L, cc_group_global_mute(E.c, "g1", true, 60), "\"global_mute_enabled\":true");
    s_last("POST /rooms/g1/mutes/global", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"enabled\":true,\"reason\":null,\"duration_minutes\":60}");
    done_ok(&E, &L, cc_group_global_mute(E.c, "g1", true, 0), NULL);
    s_last("POST /rooms/g1/mutes/global", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"enabled\":true,\"reason\":null,\"duration_minutes\":null}");
    done_ok(&E, &L, cc_group_global_mute(E.c, "g1", false, 60), NULL);
    s_last("POST /rooms/g1/mutes/global", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"enabled\":false,\"reason\":null,\"duration_minutes\":null}");
    s_route("POST", "/rooms/g1/mutes/global", 200, 0, "{\"ok\":true}");
    failed(&E, &L, cc_group_global_mute(E.c, "g1", false, 0), "\"kind\":\"decoding\"");

    /* 日志：游标翻页 */
    s_route("GET", "/rooms/g1/operation-logs?limit=20", 200, 0,
            "{\"logs\":[{\"id\":\"l1\",\"operation_type\":\"mute\"}],\"total\":2,\"next_cursor\":\"Y3Vy\",\"has_more\":true}");
    done_ok(&E, &L, cc_group_logs_load(E.c, "g1", NULL, 0),
            "{\"room_id\":\"g1\",\"logs\":[{\"id\":\"l1\",\"operation_type\":\"mute\"}],\"total\":2,\"has_more\":true,"
            "\"next_cursor\":\"Y3Vy\"}");
    s_route("GET", "/rooms/g1/operation-logs?limit=100&cursor=Y3Vy", 200, 0,
            "{\"logs\":[{\"id\":\"l2\"}],\"total\":2,\"has_more\":false}");
    done_ok(&E, &L, cc_group_logs_load(E.c, "g1", "Y3Vy", 500), "\"has_more\":false,\"next_cursor\":null}");
    s_route("GET", "/rooms/g1/operation-logs?limit=20&cursor=Y3Vy", 200, 0,
            "{\"logs\":[],\"total\":2,\"next_cursor\":\"Y3Vy\",\"has_more\":true}");
    failed(&E, &L, cc_group_logs_load(E.c, "g1", "Y3Vy", 0), "\"kind\":\"decoding\""); /* 游标不前进 */
    s_route("GET", "/rooms/g1/operation-logs?limit=20", 200, 0, "{\"logs\":[],\"total\":0,\"has_more\":true}");
    failed(&E, &L, cc_group_logs_load(E.c, "g1", NULL, 0), "\"kind\":\"decoding\""); /* has_more 却没游标 */
    CHECK_INT((int)cc_group_logs_load(E.c, "g1", "a b", 0), 0);
    CHECK_INT((int)cc_group_logs_load(E.c, "g1", "", 0), 0);
    CHECK_INT((int)cc_group_logs_load(E.c, "g1", NULL, -1), 0);

    /* 转让 */
    s_route("POST", "/rooms/g1/transfer", 200, 0, "{\"room_id\":\"g1\",\"owner_id\":\"u4\"}");
    done_ok(&E, &L, cc_group_transfer(E.c, "g1", "U4"), "{\"room_id\":\"g1\",\"owner_id\":\"u4\"}");
    s_last("POST /rooms/g1/transfer", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"new_owner_id\":\"u4\"}");
    s_route("POST", "/rooms/g1/transfer", 200, 0, "{\"room_id\":\"g1\"}");
    failed(&E, &L, cc_group_transfer(E.c, "g1", "u4"), "\"kind\":\"decoding\"");
    env_down(&E);
}

/* ---------------------------------------------------------------- 退群、解散 */

void test_gp_leave_dissolve(void) {
    fresh();
    s_reset();
    std_routes();
    group_routes();
    env E;
    static elog L;
    static char buf[16384];
    /* 会话列表里有 g1、g2（本机退群 / 解散后要删行） */
    s_route("GET", "/chats", 200, 0,
            "[{\"room_id\":\"g1\",\"name\":\"Uno\",\"room_type\":\"group\",\"unread_count\":0},"
            "{\"room_id\":\"g2\",\"name\":\"Dos\",\"room_type\":\"group\",\"unread_count\":0}]");
    if (!up(&E, &L, false)) return;
    WAIT(E.c, &L, chat_has(E.c, "g1") && chat_has(E.c, "g2"), 3000);
    CHECK(chat_has(E.c, "g1") && chat_has(E.c, "g2"));
    s_route("GET", "/groups/directory", 200, 0, k_dir);
    done_ok(&E, &L, cc_my_groups_load(E.c), "\"count\":2");
    done_ok(&E, &L, cc_group_load(E.c, "g1"), NULL);
    done_ok(&E, &L, cc_group_load(E.c, "g2"), NULL);
    CHECK_INT(cc_group_my_role(E.c, "g2", NULL, 0), CC_GROUP_ROLE_OWNER);

    /* 群主退群：本地拦下，不发请求 */
    int nl = s_count("POST /rooms/g2/leave");
    int i = failed(&E, &L, cc_group_leave(E.c, "g2"), NULL);
    CHECK(i >= 0 && has(L.ev[i].message, "群主不能退群"));
    CHECK_INT(s_count("POST /rooms/g2/leave"), nl);
    CHECK_INT(efinals(&L, L.ev[i].req), 1);

    /* 成员退群：我的群、会话列表、群资料都删掉，推 CC_EV_GROUP_REMOVED */
    s_route("POST", "/rooms/g1/leave", 200, 0, "{\"ok\":true}");
    int from = L.n;
    done_ok(&E, &L, cc_group_leave(E.c, "g1"), "{\"room_id\":\"g1\"}");
    CHECK(efind(&L, CC_EV_GROUP_REMOVED, 0, "{\"room_id\":\"g1\",\"reason\":\"left\"}", from) >= 0);
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && !has(buf, "\"g1\""));
    WAIT(E.c, &L, cc_group_my_role(E.c, "g1", NULL, 0) == CC_GROUP_ROLE_UNKNOWN, 3000); /* 群资料缓存删掉 */
    CHECK_INT(cc_group_my_role(E.c, "g1", NULL, 0), CC_GROUP_ROLE_UNKNOWN);
    CHECK_INT(cc_group_info_get(E.c, "g1", buf, sizeof buf), 0);
    WAIT(E.c, &L, !chat_has(E.c, "g1"), 3000); /* 会话列表删行（服务端退群不推送，靠本机合成事件） */
    CHECK(!chat_has(E.c, "g1") && chat_has(E.c, "g2"));

    /* 服务端说已不是成员（404）：FAILED，本地也当已退 */
    s_route("GET", "/groups/directory", 200, 0, k_dir);
    done_ok(&E, &L, cc_my_groups_load(E.c), "\"count\":2");
    s_route("POST", "/rooms/g1/leave", 404, 0, "{\"code\":40401,\"message\":\"no eres miembro\"}");
    from = L.n;
    failed(&E, &L, cc_group_leave(E.c, "g1"), "\"code\":40401");
    CHECK(efind(&L, CC_EV_GROUP_REMOVED, 0, "\"room_id\":\"g1\"", from) >= 0);
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && !has(buf, "\"g1\""));
    /* 别的失败（500）：不动 */
    s_route("GET", "/groups/directory", 200, 0, k_dir);
    done_ok(&E, &L, cc_my_groups_load(E.c), "\"count\":2");
    s_route("POST", "/rooms/g1/leave", 500, 0, "{\"code\":50000,\"message\":\"x\"}");
    from = L.n;
    failed(&E, &L, cc_group_leave(E.c, "g1"), "\"status\":500");
    CHECK(efind(&L, CC_EV_GROUP_REMOVED, 0, NULL, from) < 0);
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && has(buf, "\"g1\""));

    /* 解散 */
    s_route("DELETE", "/rooms/g2", 200, 0, "{\"success\":true}");
    from = L.n;
    done_ok(&E, &L, cc_group_dissolve(E.c, "g2"), "{\"room_id\":\"g2\"}");
    CHECK(efind(&L, CC_EV_GROUP_REMOVED, 0, "{\"room_id\":\"g2\",\"reason\":\"dissolved\"}", from) >= 0);
    CHECK(groups_get(&E, buf, sizeof buf) > 0 && !has(buf, "\"g2\""));
    WAIT(E.c, &L, cc_group_my_role(E.c, "g2", NULL, 0) == CC_GROUP_ROLE_UNKNOWN, 3000);
    CHECK_INT(cc_group_my_role(E.c, "g2", NULL, 0), CC_GROUP_ROLE_UNKNOWN);
    WAIT(E.c, &L, !chat_has(E.c, "g2"), 3000);
    CHECK(!chat_has(E.c, "g2"));
    s_route("DELETE", "/rooms/g1", 403, 0, "{\"code\":40301,\"message\":\"solo el propietario\"}");
    from = L.n;
    failed(&E, &L, cc_group_dissolve(E.c, "g1"), "\"code\":40301");
    CHECK(efind(&L, CC_EV_GROUP_REMOVED, 0, NULL, from) < 0);
    CHECK_INT((int)cc_group_leave(E.c, "bad id"), 0);
    CHECK_INT((int)cc_group_dissolve(E.c, NULL), 0);
    env_down(&E);
}

/* ---------------------------------------------------------------- 成员管理 */

void test_gp_members(void) {
    fresh();
    s_reset();
    std_routes();
    group_routes();
    env E;
    static elog L;
    static char line[512], body[8192];
    if (!up(&E, &L, false)) return;
    /* 操作位：没加载群资料时 0 */
    CHECK_INT((int)cc_group_member_actions(E.c, "g1", "u5"), 0);
    done_ok(&E, &L, cc_group_load(E.c, "g1"), NULL);
    done_ok(&E, &L, cc_group_load(E.c, "g2"), NULL);
    CHECK_INT((int)cc_group_member_actions(E.c, "g1", "U5"), (int)(CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_MUTE | CC_GROUP_ACT_BAN)); /* 管理员对成员 */
    CHECK_INT((int)cc_group_member_actions(E.c, "g1", "u4"), 0); /* 管理员对管理员 */
    CHECK_INT((int)cc_group_member_actions(E.c, "g1", "u3"), 0); /* 对群主 */
    CHECK_INT((int)cc_group_member_actions(E.c, "g1", "u1"), 0); /* 本人 */
    CHECK_INT((int)cc_group_member_actions(E.c, "g1", "u9"), 0); /* 不在群里 */
    CHECK_INT((int)cc_group_member_actions(E.c, "g2", "u4"),
              (int)(CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_TRANSFER | CC_GROUP_ACT_REVOKE_ADMIN));
    CHECK_INT((int)cc_group_member_actions(E.c, "g2", "u5"),
              (int)(CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_TRANSFER | CC_GROUP_ACT_APPOINT_ADMIN | CC_GROUP_ACT_MUTE | CC_GROUP_ACT_BAN));
    CHECK_INT((int)cc_group_member_actions(E.c, "bad id", "u5"), 0);

    /* 设 / 撤管理员：成功后群资料重拉 */
    s_route("POST", "/rooms/g2/admins", 200, 0, "{\"admin\":{\"user_id\":\"u5\",\"role\":\"admin\"}}");
    s_route("DELETE", "/rooms/g2/admins/u4", 204, 0, "");
    int nm = s_exact("GET /rooms/g2/members");
    done_ok(&E, &L, cc_group_admin_set(E.c, "g2", "U5", true), "{\"room_id\":\"g2\",\"result\":{\"admin\":");
    s_last("POST /rooms/g2/admins", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"user_id\":\"u5\",\"role\":\"admin\"}");
    WAIT(E.c, &L, s_exact("GET /rooms/g2/members") > nm, 3000);
    CHECK(s_exact("GET /rooms/g2/members") > nm);
    done_ok(&E, &L, cc_group_admin_set(E.c, "g2", "u4", false), "{\"room_id\":\"g2\",\"result\":null}");
    CHECK_INT(s_count("DELETE /rooms/g2/admins/u4"), 1);
    /* 移出 */
    s_route("DELETE", "/rooms/g2/members/u5", 200, 0, "{\"success\":true}");
    s_route("GET", "/groups/directory", 200, 0, k_dir);
    done_ok(&E, &L, cc_my_groups_load(E.c), NULL);
    int nd = s_exact("GET /groups/directory");
    done_ok(&E, &L, cc_group_member_remove(E.c, "g2", "u5"), "{\"room_id\":\"g2\",\"result\":{\"success\":true}}");
    WAIT(E.c, &L, s_exact("GET /groups/directory") > nd, 3000); /* 人数 */
    CHECK(s_exact("GET /groups/directory") > nd);
    s_route("DELETE", "/rooms/g1/members/u4", 403, 0, "{\"code\":40301,\"message\":\"no\"}");
    failed(&E, &L, cc_group_member_remove(E.c, "g1", "u4"), "\"code\":40301");
    /* 禁言 / 解禁 */
    CHECK_INT((int)cc_group_member_mute(E.c, "g1", "u5", -2), 0);
    CHECK_INT((int)cc_group_member_mute(E.c, "g1", "u5", 87601), 0);
    s_route("POST", "/rooms/g1/mutes", 200, 0, "{\"mute\":{\"user_id\":\"u5\"}}");
    done_ok(&E, &L, cc_group_member_mute(E.c, "g1", "u5", 24), "\"result\":{\"mute\":");
    s_last("POST /rooms/g1/mutes", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"user_id\":\"u5\",\"mute_duration_hours\":24}");
    done_ok(&E, &L, cc_group_member_mute(E.c, "g1", "u5", 0), NULL); /* 永久 */
    s_last("POST /rooms/g1/mutes", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"user_id\":\"u5\",\"mute_duration_hours\":0}");
    s_route("POST", "/rooms/g1/mutes", 200, 0, "{\"ok\":true}");
    failed(&E, &L, cc_group_member_mute(E.c, "g1", "u5", 1), "\"kind\":\"decoding\"");
    s_route("DELETE", "/rooms/g1/mutes/u5", 204, 0, "");
    done_ok(&E, &L, cc_group_member_mute(E.c, "g1", "u5", CC_GROUP_UNMUTE), "\"result\":null");
    CHECK_INT(s_count("DELETE /rooms/g1/mutes/u5"), 1);
    s_route("GET", "/rooms/g1/mutes", 200, 0, "{\"mutes\":[{\"user_id\":\"u5\"}]}");
    done_ok(&E, &L, cc_group_mutes_load(E.c, "g1"), "{\"room_id\":\"g1\",\"result\":{\"mutes\":[{\"user_id\":\"u5\"}]}}");
    s_route("GET", "/rooms/g1/mutes", 200, 0, "[]");
    failed(&E, &L, cc_group_mutes_load(E.c, "g1"), "\"kind\":\"decoding\"");

    /* 封禁 / 解封（D15）：正文、204 成功、服务端拒绝、参数校验 */
    CHECK_INT((int)cc_group_ban(E.c, "bad id", "u5", NULL, 0), 0);
    CHECK_INT((int)cc_group_ban(E.c, "g1", "bad id", NULL, 0), 0);
    CHECK_INT((int)cc_group_ban(E.c, "g1", "u5", NULL, -1), 0);
    CHECK_INT((int)cc_group_ban(E.c, "g1", "u5", NULL, 36501), 0);
    CHECK_INT((int)cc_group_unban(E.c, "g1", "bad id"), 0);
    s_route("POST", "/rooms/g1/bans", 204, 0, "");
    nm = s_exact("GET /rooms/g1/members");
    done_ok(&E, &L, cc_group_ban(E.c, "g1", "U5", NULL, 0), "{\"room_id\":\"g1\",\"result\":null}");
    s_last("POST /rooms/g1/bans", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"user_id\":\"u5\"}");
    WAIT(E.c, &L, s_exact("GET /rooms/g1/members") > nm, 3000); /* 成功后群资料重拉 */
    CHECK(s_exact("GET /rooms/g1/members") > nm);
    done_ok(&E, &L, cc_group_ban(E.c, "g1", "u5", " spam ", 7), NULL);
    s_last("POST /rooms/g1/bans", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"user_id\":\"u5\",\"reason\":\"spam\",\"duration_days\":7}");
    s_route("POST", "/rooms/g1/bans", 403, 0, "{\"code\":40301,\"message\":\"no\"}");
    failed(&E, &L, cc_group_ban(E.c, "g1", "u4", NULL, 0), "\"code\":40301");
    s_route("DELETE", "/rooms/g1/bans/u5", 204, 0, "");
    done_ok(&E, &L, cc_group_unban(E.c, "g1", "U5"), "{\"room_id\":\"g1\",\"result\":null}");
    CHECK_INT(s_count("DELETE /rooms/g1/bans/u5"), 1);
    s_route("DELETE", "/rooms/g1/bans/u6", 404, 0, "{\"code\":40401,\"message\":\"not banned\"}");
    failed(&E, &L, cc_group_unban(E.c, "g1", "u6"), "\"code\":40401");

    /* 封禁名单：分页、空态、403、404 解封、网络失败 */
    CHECK_INT((int)cc_group_bans_list(E.c, "bad id", NULL, 0), 0);
    CHECK_INT((int)cc_group_bans_list(E.c, "g1", "a b", 0), 0);
    CHECK_INT((int)cc_group_bans_list(E.c, "g1", "", 0), 0);
    CHECK_INT((int)cc_group_bans_list(E.c, "g1", NULL, -1), 0);
    s_route("GET", "/rooms/g1/bans?limit=50", 200, 0,
            "{\"bans\":[{\"user_id\":\"u5\",\"username\":\"bob\",\"nickname\":\"Bob\",\"avatar_url\":null,"
            "\"banned_by\":\"u1\",\"reason\":\"spam\",\"banned_at\":\"2026-12-09T10:00:00Z\",\"expires_at\":null}],"
            "\"total\":2,\"next_cursor\":\"Y3Vy\",\"has_more\":true}");
    done_ok(&E, &L, cc_group_bans_list(E.c, "g1", NULL, 0),
            "{\"room_id\":\"g1\",\"bans\":[{\"user_id\":\"u5\",\"username\":\"bob\",\"nickname\":\"Bob\","
            "\"avatar_url\":null,\"banned_by\":\"u1\",\"reason\":\"spam\",\"banned_at\":\"2026-12-09T10:00:00Z\","
            "\"expires_at\":null}],\"total\":2,\"has_more\":true,\"next_cursor\":\"Y3Vy\"}");
    s_route("GET", "/rooms/g1/bans?limit=100&cursor=Y3Vy", 200, 0,
            "{\"bans\":[{\"user_id\":\"u6\",\"expires_at\":\"2027-01-01T00:00:00Z\"}],\"total\":2,\"has_more\":false}");
    done_ok(&E, &L, cc_group_bans_list(E.c, "g1", "Y3Vy", 500),
            "\"expires_at\":\"2027-01-01T00:00:00Z\"}],\"total\":2,\"has_more\":false,\"next_cursor\":null}");
    s_route("GET", "/rooms/g1/bans?limit=20", 200, 0, "{\"bans\":[],\"total\":0,\"next_cursor\":null,\"has_more\":false}");
    done_ok(&E, &L, cc_group_bans_list(E.c, "g1", NULL, 20),
            "{\"room_id\":\"g1\",\"bans\":[],\"total\":0,\"has_more\":false,\"next_cursor\":null}");
    s_route("GET", "/rooms/g1/bans?limit=50&cursor=Y3Vy", 200, 0,
            "{\"bans\":[],\"total\":2,\"next_cursor\":\"Y3Vy\",\"has_more\":true}");
    failed(&E, &L, cc_group_bans_list(E.c, "g1", "Y3Vy", 0), "\"kind\":\"decoding\""); /* 游标不前进 */
    s_route("GET", "/rooms/g1/bans?limit=50", 200, 0, "{\"total\":0,\"has_more\":false}");
    failed(&E, &L, cc_group_bans_list(E.c, "g1", NULL, 0), "\"kind\":\"decoding\""); /* 没有 bans 数组 */
    s_route("GET", "/rooms/g1/bans?limit=50", 403, 0, "{\"code\":40301,\"message\":\"no\"}");
    failed(&E, &L, cc_group_bans_list(E.c, "g1", NULL, 0), "\"code\":40301");

    /* 拉人 / 邀请 */
    const char *ids[] = { "u6", "U6", "u7" };
    CHECK_INT((int)cc_group_members_add(E.c, "g1", ids, 0), 0);
    CHECK_INT((int)cc_group_members_add(E.c, "g1", NULL, 1), 0);
    s_route("POST", "/rooms/g1/members/add", 200, 0,
            "{\"success\":true,\"added_user_ids\":[\"u6\"],\"invited_user_ids\":[\"u7\"],\"rejected_user_ids\":[],\"rejected\":[],\"readded_user_ids\":[\"u6\"]}");
    done_ok(&E, &L, cc_group_members_add(E.c, "g1", ids, 3), "\"readded_user_ids\":[\"u6\"]");
    s_last("POST /rooms/g1/members/add", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"user_ids\":[\"u6\",\"u7\"]}");
    char longmsg[1000];
    size_t o = 0;
    for (int k = 0; k < 201; k++) o += (size_t)snprintf(longmsg + o, sizeof longmsg - o, "m");
    CHECK_INT((int)cc_group_invite(E.c, "g1", ids, 3, longmsg), 0);
    s_route("POST", "/rooms/g1/invitations", 200, 0,
            "{\"invitations\":[],\"pending_approvals\":[{\"id\":\"ap1\"}],\"skipped\":[{\"user_id\":\"u7\",\"reason\":\"already_member\"}]}");
    done_ok(&E, &L, cc_group_invite(E.c, "g1", ids, 3, " ven "), "\"pending_approvals\":[{\"id\":\"ap1\"}]");
    s_last("POST /rooms/g1/invitations", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"user_ids\":[\"u6\",\"u7\"],\"message\":\"ven\"}");
    done_ok(&E, &L, cc_group_invite(E.c, "g1", ids, 1, NULL), NULL);
    s_last("POST /rooms/g1/invitations", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"user_ids\":[\"u6\"]}");
    s_route("POST", "/rooms/g1/invitations", 200, 0, "{\"pending_approvals\":[]}");
    failed(&E, &L, cc_group_invite(E.c, "g1", ids, 1, NULL), "\"kind\":\"decoding\"");

    /* 邀请审核 */
    CHECK_INT((int)cc_group_invite_approvals_load(E.c, "g1", "maybe"), 0);
    s_route("GET", "/rooms/g1/invite-approvals?status=pending", 200, 0, "{\"approvals\":[{\"id\":\"ap1\"}]}");
    done_ok(&E, &L, cc_group_invite_approvals_load(E.c, "g1", NULL), "\"approvals\":[{\"id\":\"ap1\"}]");
    s_route("GET", "/rooms/g1/invite-approvals?status=all", 200, 0, "{\"approvals\":[]}");
    done_ok(&E, &L, cc_group_invite_approvals_load(E.c, "g1", "all"), "\"approvals\":[]");
    s_route("POST", "/rooms/g1/invite-approvals/ap1/approve", 200, 0, "{\"approval\":{\"id\":\"ap1\"},\"invitation\":{\"id\":\"i1\"}}");
    s_route("POST", "/rooms/g1/invite-approvals/ap1/reject", 200, 0, "{\"approval\":{\"id\":\"ap1\"},\"invitation\":null}");
    done_ok(&E, &L, cc_group_invite_approval_review(E.c, "g1", "AP1", true, NULL), "\"invitation\":{\"id\":\"i1\"}");
    s_last("POST /rooms/g1/invite-approvals/ap1/approve", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"reason\":null}");
    done_ok(&E, &L, cc_group_invite_approval_review(E.c, "g1", "ap1", false, " spam "), "\"invitation\":null");
    s_last("POST /rooms/g1/invite-approvals/ap1/reject", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"reason\":\"spam\"}");
    CHECK_INT((int)cc_group_invite_approval_review(E.c, "g1", "ap1", false, longmsg), 0);

    /* 网络失败：服务停掉后名单与解封都是 FAILED（界面不能移除该行） */
    testsrv_stop(E.http, NULL);
    E.http = NULL;
    failed(&E, &L, cc_group_bans_list(E.c, "g1", NULL, 0), "\"kind\":\"offline\"");
    failed(&E, &L, cc_group_unban(E.c, "g1", "u5"), "\"kind\":\"offline\"");
    env_down(&E);
}

/* ---------------------------------------------------------------- 收到的群邀请 */

static const char *k_inv =
    "{\"invitations\":[{\"id\":\"i1\",\"room_id\":\"g5\",\"room_name\":\"Cinco\",\"inviter_id\":\"u3\",\"inviter_name\":\"carol\","
    "\"invitee_id\":\"u1\",\"status\":0,\"invited_at\":\"" T1 "\",\"expires_at\":\"" T2 "\"},"
    "{\"id\":\"i2\",\"room_id\":\"g6\",\"room_name\":\"Seis\"},{\"id\":\"i1\",\"room_id\":\"g5\"},{\"id\":\"i3\"},\"x\"]}";

void test_gp_invitations(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    static elog L;
    static char buf[16384], line[512], body[8192];
    if (!up(&E, &L, true)) return;
    CHECK_INT(cc_group_invitations_pending(E.c), -1);
    CHECK_INT(cc_group_invitations_get(E.c, buf, sizeof buf), 0);
    s_route("GET", "/group-invitations?status=pending", 200, 0, k_inv);
    /* 没加载过也拉：WS group_invitation 到来时界面要角标 */
    s_push("{\"type\":\"group_invitation\",\"invitation_id\":\"i1\",\"room_id\":\"g5\"}");
    WAIT(E.c, &L, cc_group_invitations_pending(E.c) == 2, 3000);
    CHECK_INT(cc_group_invitations_pending(E.c), 2);
    int from = L.n;
    done_ok(&E, &L, cc_group_invitations_load(E.c), "{\"count\":2,\"truncated\":false}");
    CHECK(efind(&L, CC_EV_GROUP_INVITATIONS, 0, "{\"count\":2,\"truncated\":false}", from) >= 0);
    CHECK_INT(cc_group_invitations_pending(E.c), 2);
    CHECK(cc_group_invitations_get(E.c, buf, sizeof buf) > 0);
    CHECK(has(buf, "{\"truncated\":false,\"items\":[{\"id\":\"i1\",\"room_id\":\"g5\",\"room_name\":\"Cinco\""));
    CHECK_INT(occurrences(buf, "\"id\":"), 2);

    /* 接受：从缓存去掉，会话列表重同步、我的群重拉 */
    s_route("GET", "/groups/directory", 200, 0, k_dir_g2);
    done_ok(&E, &L, cc_my_groups_load(E.c), NULL);
    s_route("PATCH", "/rooms/g5/invitations/i1/respond", 204, 0, "");
    int nchats = s_exact("GET /chats"), nd = s_exact("GET /groups/directory");
    from = L.n;
    done_ok(&E, &L, cc_group_invitation_respond(E.c, "I1", NULL, true), "{\"room_id\":\"g5\",\"result\":null}");
    s_last("PATCH /rooms/g5/invitations/i1/respond", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"status\":\"accepted\"}");
    CHECK_INT(cc_group_invitations_pending(E.c), 1);
    CHECK(efind(&L, CC_EV_GROUP_INVITATIONS, 0, "\"count\":1", from) >= 0);
    WAIT(E.c, &L, s_exact("GET /chats") > nchats && s_exact("GET /groups/directory") > nd, 3000);
    CHECK(s_exact("GET /chats") > nchats && s_exact("GET /groups/directory") > nd);
    /* 拒绝 */
    s_route("PATCH", "/rooms/g6/invitations/i2/respond", 204, 0, "");
    nchats = s_exact("GET /chats");
    done_ok(&E, &L, cc_group_invitation_respond(E.c, "i2", NULL, false), NULL);
    s_last("PATCH /rooms/g6/invitations/i2/respond", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"status\":\"declined\"}");
    CHECK_INT(cc_group_invitations_pending(E.c), 0);
    idle(E.c, &L, 100);
    CHECK_INT(s_exact("GET /chats"), nchats); /* 拒绝不同步 */
    /* 缓存里没有、也没给 room：本地 FAILED，不发请求 */
    int i = failed(&E, &L, cc_group_invitation_respond(E.c, "i9", NULL, true), NULL);
    CHECK(i >= 0 && has(L.ev[i].message, "找不到这条群邀请"));
    /* 给了 room：照发；失败（已过期）后重拉列表 */
    s_route("PATCH", "/rooms/g9/invitations/i9/respond", 410, 0, "{\"code\":41001,\"message\":\"expirada\"}");
    int ni = s_count("GET /group-invitations");
    failed(&E, &L, cc_group_invitation_respond(E.c, "i9", "G9", true), "\"code\":41001");
    WAIT(E.c, &L, s_count("GET /group-invitations") > ni, 3000);
    CHECK_INT(s_count("GET /group-invitations"), ni + 1);
    CHECK_INT((int)cc_group_invitation_respond(E.c, "bad id", NULL, true), 0);

    /* WS group_invitation：重拉 */
    s_route("GET", "/group-invitations?status=pending", 200, 0,
            "{\"invitations\":[{\"id\":\"i4\",\"room_id\":\"g4\",\"room_name\":\"Cuatro\"}]}");
    from = L.n;
    s_push("{\"type\":\"group_invitation\",\"invitation_id\":\"i4\",\"room_id\":\"g4\",\"room_name\":\"Cuatro\","
           "\"inviter_id\":\"u3\",\"inviter_name\":\"carol\"}");
    WAIT(E.c, &L, cc_group_invitations_pending(E.c) == 1 && efind(&L, CC_EV_GROUP_INVITATIONS, 0, NULL, from) >= 0, 3000);
    CHECK(cc_group_invitations_get(E.c, buf, sizeof buf) > 0 && has(buf, "\"id\":\"i4\""));
    /* 重连：加载过的重拉 */
    ni = s_count("GET /group-invitations");
    from = L.n;
    cc_ws_reconnect_now(E.c, CC_WS_NOW_RESUMED);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, from) >= 0 && s_count("GET /group-invitations") > ni, 5000);
    CHECK(s_count("GET /group-invitations") > ni);
    /* 格式不对 */
    s_route("GET", "/group-invitations?status=pending", 200, 0, "{\"invitations\":{}}");
    failed(&E, &L, cc_group_invitations_load(E.c), "\"kind\":\"decoding\"");
    CHECK_INT(cc_group_invitations_pending(E.c), 1);
    env_down(&E);
}

/* ---------------------------------------------------------------- 入群申请、邀请链接 */

void test_gp_join_links(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    static elog L;
    static char line[512], body[8192];
    if (!up(&E, &L, false)) return;
    /* 入群申请（管理端） */
    s_route("GET", "/rooms/g1/join-requests", 200, 0, "{\"requests\":[{\"id\":\"q1\",\"applicant_id\":\"u8\",\"status\":0}]}");
    done_ok(&E, &L, cc_group_join_requests_load(E.c, "g1"), "\"requests\":[{\"id\":\"q1\"");
    s_route("POST", "/rooms/g1/join-requests/q1/review", 200, 0, "{\"request\":{\"id\":\"q1\",\"status\":1}}");
    done_ok(&E, &L, cc_group_join_request_review(E.c, "g1", "q1", true, NULL), "\"status\":1");
    s_last("POST /rooms/g1/join-requests/q1/review", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"status\":\"approved\",\"review_message\":null}");
    done_ok(&E, &L, cc_group_join_request_review(E.c, "g1", "q1", false, " lleno "), NULL);
    s_last("POST /rooms/g1/join-requests/q1/review", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"status\":\"rejected\",\"review_message\":\"lleno\"}");
    s_route("POST", "/rooms/g1/join-requests/q1/review", 200, 0, "{}");
    failed(&E, &L, cc_group_join_request_review(E.c, "g1", "q1", true, NULL), "\"kind\":\"decoding\"");
    /* 申请人：申请、通过后进群 */
    s_route("POST", "/rooms/g3/join-requests", 200, 0, "{\"request\":{\"id\":\"q3\",\"status\":0}}");
    done_ok(&E, &L, cc_group_join_apply(E.c, "g3", " hola "), "\"request\":{\"id\":\"q3\"");
    s_last("POST /rooms/g3/join-requests", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"message\":\"hola\"}");
    done_ok(&E, &L, cc_group_join_apply(E.c, "g3", NULL), NULL);
    s_last("POST /rooms/g3/join-requests", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"message\":null}");
    s_route("POST", "/rooms/g3/join", 200, 0, "{\"ok\":true}");
    s_route("GET", "/groups/directory", 200, 0, k_dir_g2);
    done_ok(&E, &L, cc_my_groups_load(E.c), NULL);
    int nchats = s_exact("GET /chats"), nd = s_exact("GET /groups/directory");
    done_ok(&E, &L, cc_group_join(E.c, "g3"), "{\"room_id\":\"g3\",\"result\":{\"ok\":true}}");
    WAIT(E.c, &L, s_exact("GET /chats") > nchats && s_exact("GET /groups/directory") > nd, 3000);
    CHECK(s_exact("GET /chats") > nchats && s_exact("GET /groups/directory") > nd);
    s_route("POST", "/rooms/g3/join", 403, 0, "{\"code\":40301,\"message\":\"Join request not approved\"}");
    failed(&E, &L, cc_group_join(E.c, "g3"), "\"code\":40301");

    /* 链接管理 */
    s_route("GET", "/rooms/g1/invite-links", 200, 0, "{\"links\":[{\"id\":\"k1\",\"code\":\"" CODE22 "\"}],\"max_active_links\":20}");
    done_ok(&E, &L, cc_group_invite_links_load(E.c, "g1"), "\"max_active_links\":20");
    CHECK_INT((int)cc_group_invite_link_create(E.c, "g1", 59, 0, false), 0);
    CHECK_INT((int)cc_group_invite_link_create(E.c, "g1", 31536001, 0, false), 0);
    CHECK_INT((int)cc_group_invite_link_create(E.c, "g1", 0, 100001, false), 0);
    CHECK_INT((int)cc_group_invite_link_create(E.c, "g1", 0, -1, false), 0);
    s_route("POST", "/rooms/g1/invite-links", 200, 0, "{\"id\":\"k2\",\"code\":\"" CODE22 "\",\"status\":\"active\"}");
    done_ok(&E, &L, cc_group_invite_link_create(E.c, "g1", 3600, 10, true), "\"code\":\"" CODE22 "\"");
    s_last("POST /rooms/g1/invite-links", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"expires_in_seconds\":3600,\"max_uses\":10,\"require_review\":true}");
    done_ok(&E, &L, cc_group_invite_link_create(E.c, "g1", 0, 0, false), NULL);
    s_last("POST /rooms/g1/invite-links", line, sizeof line, body, sizeof body);
    CHECK_STR(body, "{\"expires_in_seconds\":null,\"max_uses\":null,\"require_review\":false}");
    s_route("POST", "/rooms/g1/invite-links", 409, 0, "{\"code\":40901,\"message\":\"max 20\"}");
    failed(&E, &L, cc_group_invite_link_create(E.c, "g1", 0, 0, false), "\"code\":40901");
    s_route("POST", "/rooms/g1/invite-links/k2/reset", 200, 0, "{\"revoked\":{\"id\":\"k2\"},\"link\":{\"id\":\"k3\"}}");
    done_ok(&E, &L, cc_group_invite_link_reset(E.c, "g1", "K2"), "\"link\":{\"id\":\"k3\"}");
    s_route("DELETE", "/rooms/g1/invite-links/k3", 204, 0, "");
    done_ok(&E, &L, cc_group_invite_link_delete(E.c, "g1", "k3"), "\"result\":null");

    /* 预览：可加入 */
    CHECK_INT((int)cc_group_invite_link_preview(E.c, "https://evil.com/g/" CODE22), 0);
    s_route("GET", "/invite-links/" CODE22, 200, 0,
            "{\"code\":\"" CODE22 "\",\"status\":\"active\",\"require_review\":false,\"room\":{\"id\":\"g4\",\"name\":\"Cuatro\","
            "\"avatar_url\":null,\"member_count\":3},\"is_member\":false,\"is_banned\":false,\"pending_review\":false}");
    int njs = s_count("GET /rooms/g4/join-status");
    int i = done_ok(&E, &L, cc_group_invite_link_preview(E.c, " https://www.imchatly.com/g/" CODE22 "?s=1 "),
                    "{\"code\":\"" CODE22 "\",\"state\":\"joinable\",\"room_id\":\"g4\",\"preview\":{");
    CHECK(i >= 0 && has(L.ev[i].payload, "\"join_request\":null}"));
    CHECK_INT(s_count("GET /rooms/g4/join-status"), njs); /* 不要审核、没申请：不查 */
    /* 要审核且已申请：查 join-status，已通过 → approved */
    s_route("GET", "/invite-links/" CODE22, 200, 0,
            "{\"code\":\"" CODE22 "\",\"status\":\"active\",\"require_review\":true,\"room\":{\"id\":\"g4\",\"name\":\"Cuatro\"},"
            "\"is_member\":false,\"is_banned\":false,\"pending_review\":false}");
    s_route("GET", "/rooms/g4/join-status", 200, 0,
            "{\"is_member\":false,\"join_approval_required\":true,\"request\":{\"id\":\"q4\",\"status\":1}}");
    i = done_ok(&E, &L, cc_group_invite_link_preview(E.c, CODE22), "\"state\":\"approved\"");
    CHECK(i >= 0 && has(L.ev[i].payload, "\"join_request\":{\"id\":\"q4\",\"status\":1}}"));
    s_route("GET", "/rooms/g4/join-status", 200, 0, "{\"is_member\":false,\"request\":{\"id\":\"q4\",\"status\":0}}");
    done_ok(&E, &L, cc_group_invite_link_preview(E.c, CODE22), "\"state\":\"pending\"");
    s_route("GET", "/rooms/g4/join-status", 200, 0, "{\"is_member\":false,\"request\":null}");
    done_ok(&E, &L, cc_group_invite_link_preview(E.c, CODE22), "\"state\":\"require_review\"");
    s_route("GET", "/rooms/g4/join-status", 200, 0, "{\"is_member\":true,\"request\":null}");
    done_ok(&E, &L, cc_group_invite_link_preview(E.c, CODE22), "\"state\":\"member\"");
    /* join-status 失败：不算预览失败 */
    s_route("GET", "/rooms/g4/join-status", 500, 0, "{\"code\":50000,\"message\":\"x\"}");
    done_ok(&E, &L, cc_group_invite_link_preview(E.c, CODE22), "\"state\":\"require_review\"");
    /* 失效 / 群没了 */
    s_route("GET", "/invite-links/" CODE22, 200, 0,
            "{\"code\":\"" CODE22 "\",\"status\":\"dissolved\",\"require_review\":false,\"room\":null}");
    done_ok(&E, &L, cc_group_invite_link_preview(E.c, CODE22), "\"state\":\"dissolved\",\"room_id\":null");
    /* 撤销 / 过期：服务端同样不带 room，不能误判成解散 */
    s_route("GET", "/invite-links/" CODE22, 200, 0,
            "{\"code\":\"" CODE22 "\",\"status\":\"revoked\",\"require_review\":false,\"room\":null,"
            "\"is_member\":false,\"is_banned\":false,\"pending_review\":false}");
    done_ok(&E, &L, cc_group_invite_link_preview(E.c, CODE22), "\"state\":\"revoked\",\"room_id\":null");
    s_route("GET", "/invite-links/" CODE22, 200, 0,
            "{\"code\":\"" CODE22 "\",\"status\":\"expired\",\"require_review\":true,\"room\":null,"
            "\"is_member\":false,\"is_banned\":false,\"pending_review\":true}");
    done_ok(&E, &L, cc_group_invite_link_preview(E.c, CODE22), "\"state\":\"expired\",\"room_id\":null");
    s_route("GET", "/invite-links/" CODE22, 200, 0, "{\"code\":\"" CODE22 "\"}");
    failed(&E, &L, cc_group_invite_link_preview(E.c, CODE22), "\"kind\":\"decoding\"");
    s_route("GET", "/invite-links/" CODE22, 404, 0, "{\"code\":40401,\"message\":\"x\"}");
    failed(&E, &L, cc_group_invite_link_preview(E.c, CODE22), "\"code\":40401");

    /* 加入 */
    s_route("POST", "/invite-links/" CODE22 "/join", 200, 0, "{\"result\":\"joined\",\"room_id\":\"g4\"}");
    nchats = s_exact("GET /chats");
    nd = s_exact("GET /groups/directory");
    done_ok(&E, &L, cc_group_invite_link_join(E.c, CODE22), "{\"result\":\"joined\",\"room_id\":\"g4\"}");
    WAIT(E.c, &L, s_exact("GET /chats") > nchats && s_exact("GET /groups/directory") > nd, 3000);
    CHECK(s_exact("GET /chats") > nchats && s_exact("GET /groups/directory") > nd);
    s_route("POST", "/invite-links/" CODE22 "/join", 200, 0,
            "{\"result\":\"pending_review\",\"room_id\":\"g4\",\"join_request\":{\"id\":\"q5\"}}");
    nchats = s_exact("GET /chats");
    done_ok(&E, &L, cc_group_invite_link_join(E.c, CODE22), "\"result\":\"pending_review\"");
    idle(E.c, &L, 100);
    CHECK_INT(s_exact("GET /chats"), nchats); /* 待审核不同步 */
    s_route("POST", "/invite-links/" CODE22 "/join", 200, 0, "{\"result\":\"maybe\",\"room_id\":\"g4\"}");
    failed(&E, &L, cc_group_invite_link_join(E.c, CODE22), "\"kind\":\"decoding\"");
    s_route("POST", "/invite-links/" CODE22 "/join", 410, 0, "{\"code\":41002,\"message\":\"caducado\"}");
    failed(&E, &L, cc_group_invite_link_join(E.c, CODE22), "\"code\":41002");
    CHECK_INT((int)cc_group_invite_link_join(E.c, "nope"), 0);
    env_down(&E);
}

/* ---------------------------------------------------------------- 上限、内部重取、会话（桩宿主） */

static struct {
    uint64_t sess;
    int groups_n, inv_n;
    int dir_mode; /* 1：500 */
    int leave_ok; /* 1：POST /rooms/{id}/leave 回 200 {} */
    int dones, fails, enq, removed;
    char last_done[256], last_ev[256], last_fail[256];
    int last_enq_kind;
} U;

static int u_call(void *ctx, const cc_api_req *q, cc_api_result *r) {
    (void)ctx;
    size_t cap = 0, o = 0;
    char *body = NULL;
    if (!strcmp(q->path, "/groups/directory") && U.dir_mode == 0) {
        cap = (size_t)U.groups_n * 64 + 16;
        body = malloc(cap);
        if (!body) return -1;
        o += (size_t)snprintf(body + o, cap - o, "[");
        for (int i = 0; i < U.groups_n; i++)
            o += (size_t)snprintf(body + o, cap - o, "%s{\"room_id\":\"g%d\",\"name\":\"n\",\"member_count\":1}", i ? "," : "", i);
        snprintf(body + o, cap - o, "]");
    } else if (!strcmp(q->path, "/group-invitations")) {
        cap = (size_t)U.inv_n * 64 + 32;
        body = malloc(cap);
        if (!body) return -1;
        o += (size_t)snprintf(body + o, cap - o, "{\"invitations\":[");
        for (int i = 0; i < U.inv_n; i++)
            o += (size_t)snprintf(body + o, cap - o, "%s{\"id\":\"i%d\",\"room_id\":\"g%d\"}", i ? "," : "", i, i);
        snprintf(body + o, cap - o, "]}");
    } else if (U.leave_ok && strstr(q->path, "/leave")) {
        body = malloc(4);
        if (!body) return -1;
        snprintf(body, 4, "{}");
    } else {
        r->fail = CC_FAIL_SERVER;
        r->status = 500;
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
    if (kind == CC_EV_GROUP_REMOVED) U.removed++;
    if (kind == CC_EV_MY_GROUPS || kind == CC_EV_GROUP_INVITATIONS)
        snprintf(U.last_ev, sizeof U.last_ev, "%u %s", kind, payload ? payload : "");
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
    U.fails++;
    snprintf(U.last_fail, sizeof U.last_fail, "fail=%d code=%d %s", fail, code, msg ? msg : "");
}

static bool u_enqueue(void *ctx, int kind, const char *a, int code, uint64_t sess) {
    (void)ctx;
    (void)a;
    (void)code;
    (void)sess;
    U.enq++;
    U.last_enq_kind = kind;
    return true;
}

void test_gp_unit_limits(void) {
    memset(&U, 0, sizeof U);
    U.sess = 1;
    cc_gp_host h;
    memset(&h, 0, sizeof h);
    h.call = u_call;
    h.session = u_session;
    h.emit = u_emit;
    h.emit_fail = u_emit_fail;
    h.fail_local = u_fail_local;
    h.enqueue = u_enqueue;
    cc_gp *gp = cc_gp_new(&h);
    CHECK(gp != NULL);
    if (!gp) return;
    CHECK(!cc_gp_loaded(gp));
    CHECK_INT(cc_gp_invitations_count(gp), -1);
    static char big[1 << 20];
    /* 超过 2000 个群：只留前 2000，DONE、事件、读接口都标出 */
    U.groups_n = GP_GROUPS_MAX + 1;
    cc_gp_run(gp, CC_GP_CMD_MY, 7, NULL, NULL, 0, 1, NULL);
    CHECK_STR(U.last_done, "{\"count\":2000,\"truncated\":true}");
    CHECK_STR(U.last_ev, "119 {\"count\":2000,\"truncated\":true}");
    CHECK(cc_gp_groups_get(gp, big, sizeof big) > 0 && has(big, "\"truncated\":true") && has(big, "\"g1999\"") &&
          !has(big, "\"g2000\""));
    CHECK(cc_gp_loaded(gp));
    U.groups_n = 2;
    cc_gp_run(gp, CC_GP_CMD_MY, 8, NULL, NULL, 0, 1, NULL);
    CHECK_STR(U.last_done, "{\"count\":2,\"truncated\":false}");
    CHECK(cc_gp_groups_get(gp, big, sizeof big) > 0 && has(big, "\"truncated\":false"));
    /* 群邀请同样 */
    U.inv_n = GP_GROUPS_MAX + 1;
    cc_gp_run(gp, CC_GP_CMD_INVITATIONS, 9, NULL, NULL, 0, 1, NULL);
    CHECK_STR(U.last_done, "{\"count\":2000,\"truncated\":true}");
    CHECK_STR(U.last_ev, "120 {\"count\":2000,\"truncated\":true}");
    CHECK_INT(cc_gp_invitations_count(gp), 2000);
    CHECK(cc_gp_invitations_get(gp, big, sizeof big) > 0 && has(big, "{\"truncated\":true,\"items\":["));
    /* 内部重拉（req 0）失败：不报终态，表不变 */
    int f0 = U.fails, d0 = U.dones;
    U.dir_mode = 1;
    cc_gp_run(gp, CC_GP_CMD_MY, 0, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.fails, f0);
    CHECK_INT(U.dones, d0);
    CHECK(cc_gp_groups_get(gp, big, sizeof big) > 0 && has(big, "\"g1\""));
    cc_gp_run(gp, CC_GP_CMD_MY, 10, NULL, NULL, 0, 1, NULL); /* 公开的报 */
    CHECK_INT(U.fails, f0 + 1);
    U.dir_mode = 0;
    /* 重连重拉：加载过的两张表各排一次；排着没执行时不重复排 */
    int e0 = U.enq;
    cc_gp_run(gp, CC_GP_CMD_RELOAD, 0, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.enq, e0 + 2);
    cc_gp_run(gp, CC_GP_CMD_RELOAD, 0, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.enq, e0 + 2);
    cc_gp_run(gp, CC_GP_CMD_MY, 0, NULL, NULL, 0, 1, NULL); /* 执行后可再排 */
    cc_gp_run(gp, CC_GP_CMD_RELOAD, 0, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.enq, e0 + 3);
    CHECK_INT(U.last_enq_kind, CC_GP_CMD_MY);
    /* 会话变了：取消（公开的报 cancelled，内部的不报） */
    f0 = U.fails;
    U.sess = 2;
    cc_gp_run(gp, CC_GP_CMD_MY, 11, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.fails, f0 + 1);
    CHECK(has(U.last_fail, "已变化"));
    cc_gp_run(gp, CC_GP_CMD_MY, 0, NULL, NULL, 0, 1, NULL);
    CHECK_INT(U.fails, f0 + 1);
    /* 封禁 / 解封在会话结束后也取消，不发请求 */
    cc_gp_run(gp, CC_GP_CMD_BAN, 21, "g1", "{\"user_id\":\"u5\"}", 0, 1, NULL);
    CHECK_INT(U.fails, f0 + 2);
    CHECK(has(U.last_fail, "已变化"));
    cc_gp_run(gp, CC_GP_CMD_UNBAN, 22, "g1", "u5", 0, 1, NULL);
    CHECK_INT(U.fails, f0 + 3);
    CHECK(has(U.last_fail, "已变化"));
    f0 += 2;
    /* 新会话第一次加载：上一会话的表丢掉 */
    cc_gp_run(gp, CC_GP_CMD_MY, 12, NULL, NULL, 0, 2, NULL);
    CHECK_INT(cc_gp_invitations_count(gp), -1);
    CHECK(cc_gp_groups_get(gp, big, sizeof big) > 0 && has(big, "\"g1\""));
    /* 未知命令、参数不对 */
    f0 = U.fails;
    cc_gp_run(gp, CC_GP_CMD_LAST, 13, NULL, NULL, 0, 2, NULL);
    CHECK_INT(U.fails, f0 + 1);
    cc_gp_run(gp, CC_GP_CMD_CREATE, 14, NULL, "[1]", 0, 2, NULL);
    CHECK(has(U.last_fail, "建群参数不对"));
    cc_gp_run(gp, CC_GP_CMD_RULE_SAVE, 15, "g1", "7", 0, 2, NULL);
    CHECK(has(U.last_fail, "群规参数不对"));
    cc_gp_run(gp, CC_GP_CMD_JOIN_REVIEW, 16, "g1", "{\"id\":\"bad id\"}", 1, 2, NULL);
    CHECK(has(U.last_fail, "审核参数不对"));
    cc_gp_run(gp, CC_GP_CMD_LINK_SAVE, 17, "g1", NULL, 0, 2, NULL);
    CHECK(has(U.last_fail, "邀请链接参数不对"));
    CHECK_INT(U.fails, f0 + 5);
    /* 退群：没有角色宿主时按未知，照发请求（桩 500 → FAILED） */
    cc_gp_run(gp, CC_GP_CMD_LEAVE, 18, "g1", NULL, 0, 2, NULL);
    CHECK_INT(U.fails, f0 + 6);
    /* bb0fa1cae 复核：旧会话（1）的移除事件在锁外核对通过、锁内发现本模块已归新会话（2）——丢弃，不 reset 新会话的表 */
    CHECK(cc_gp_groups_get(gp, big, sizeof big) > 0 && has(big, "\"g1\""));
    U.sess = 1; /* 宿主此刻说是会话 1（模拟锁外 sess_ok 之后会话才换） */
    U.last_ev[0] = 0;
    cc_gp_run(gp, CC_GP_CMD_WS, 0, "{\"type\":\"group_dissolved\",\"room_id\":\"g1\"}", NULL, CC_WSE_GROUP_DISSOLVED, 1, NULL);
    cc_gp_run(gp, CC_GP_CMD_WS, 0, "{\"type\":\"room_created\",\"room_id\":\"g5\"}", NULL, CC_WSE_ROOM_CREATED, 1, NULL);
    /* 本机退群成功后的收尾（gone）同样：锁内发现已归新会话就放弃 */
    U.leave_ok = 1;
    cc_gp_run(gp, CC_GP_CMD_LEAVE, 0, "g1", NULL, 0, 1, NULL);
    U.leave_ok = 0;
    U.sess = 2;
    CHECK(cc_gp_groups_get(gp, big, sizeof big) > 0 && has(big, "\"g1\""));
    CHECK_STR(U.last_ev, "");
    /* 旧会话的 room_created 也不动新会话的移除去重：会话 2 里 g7 刚被移出（推过一次），旧会话的 room_created(g7) 丢弃，
     * 会话 2 随后的重复移除仍去重 */
    int rm0 = U.removed;
    cc_gp_run(gp, CC_GP_CMD_WS, 0, "{\"type\":\"group_dissolved\",\"room_id\":\"g7\"}", NULL, CC_WSE_GROUP_DISSOLVED, 2, NULL);
    CHECK_INT(U.removed, rm0 + 1);
    U.sess = 1;
    cc_gp_run(gp, CC_GP_CMD_WS, 0, "{\"type\":\"room_created\",\"room_id\":\"g7\"}", NULL, CC_WSE_ROOM_CREATED, 1, NULL);
    U.sess = 2;
    cc_gp_run(gp, CC_GP_CMD_WS, 0, "{\"type\":\"group_dissolved\",\"room_id\":\"g7\"}", NULL, CC_WSE_GROUP_DISSOLVED, 2, NULL);
    CHECK_INT(U.removed, rm0 + 1);
    /* 932899a92 复核（低）：复位后 sess 为 0，旧会话（2）锁外核对通过的移除不能把模块认回会话 2 */
    cc_gp_reset(gp, 3);
    rm0 = U.removed;
    cc_gp_run(gp, CC_GP_CMD_WS, 0, "{\"type\":\"group_dissolved\",\"room_id\":\"g8\"}", NULL, CC_WSE_GROUP_DISSOLVED, 2, NULL);
    CHECK_INT(U.removed, rm0);
    U.sess = 3;
    cc_gp_run(gp, CC_GP_CMD_WS, 0, "{\"type\":\"group_dissolved\",\"room_id\":\"g8\"}", NULL, CC_WSE_GROUP_DISSOLVED, 3, NULL);
    CHECK_INT(U.removed, rm0 + 1); /* 新会话照常，也没被旧会话占着去重 */
    cc_gp_reset(gp, 0);
    CHECK(!cc_gp_loaded(gp));
    CHECK_INT(cc_gp_groups_get(gp, big, sizeof big), 0);
    CHECK_INT(cc_gp_groups_get(NULL, big, sizeof big), CC_ERR_INVALID);
    cc_gp_reset(NULL, 0);
    cc_gp_free(gp);
    cc_gp_free(NULL);
}
