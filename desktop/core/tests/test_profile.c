/* 用户资料、在线状态、群资料与成员、共享媒体（022 T025 / T030 核心接口）：经核心 + 环回假服务端（HTTP 与 WS）驱动：
 * 好友 / 陌生人资料（备注、手机号、简介、在线状态）、失败（404 删缓存、403 40305 受限、500、格式不对）、在线状态（去重、上限、
 * 缺席删除、旧服务端 404）、群资料与成员（顺序、分页、二分查找角色、公告、403 删缓存）、取消 / 会话结束 / 换账号隔离、
 * WS 增量（角色、移出、加入重拉、转让、改资料、公告、好友资料、本人被移出、解散）、重连重拉、共享媒体分页与参数、
 * 桩宿主的会话代次检查、界面线程并发读取。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/profile.h"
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
    char logbody[400][400];
    int nlog;
    char ws_out[64][2048];
    int ws_n;
    char ws_user[16]; /* authed 回的用户 */
} g;

static void s_reset(void) {
    if (!g.inited) cc_mutex_init(&g.mu);
    g.inited = true;
    cc_mutex_lock(&g.mu);
    g.nroutes = g.nlog = g.ws_n = 0;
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

static int s_count(const char *method, const char *path) {
    cc_mutex_lock(&g.mu);
    int n = 0;
    char key[220];
    snprintf(key, sizeof key, "%s %s", method, path);
    for (int i = 0; i < g.nlog; i++)
        if (strcmp(g.log[i], key) == 0) n++;
    cc_mutex_unlock(&g.mu);
    return n;
}

static void s_body(const char *method, const char *path, int k, char *out, size_t cap) {
    out[0] = 0;
    cc_mutex_lock(&g.mu);
    char key[220];
    snprintf(key, sizeof key, "%s %s", method, path);
    for (int i = 0; i < g.nlog; i++)
        if (strcmp(g.log[i], key) == 0 && k-- == 0) {
            snprintf(out, cap, "%s", g.logbody[i]);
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
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "profile-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
}

typedef struct {
    testsrv *http;
    wssrv *ws;
    cc_core *c;
    char base[64], url[64];
} env;

static bool env_up(env *E, bool with_ws) {
    memset(E, 0, sizeof *E);
    testsrv_handler = s_http;
    testsrv_handler_user = NULL;
    int hp = 0, wp = 0;
    E->http = testsrv_start(SRV_HTTP_FN, &hp);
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
    E->c = E->http && (!with_ws || E->ws) ? cc_core_create(&cfg) : NULL;
    CHECK(E->c != NULL);
    return E->c != NULL;
}

static void env_down(env *E) {
    cc_core_destroy(E->c);
    if (E->ws) wssrv_stop(E->ws);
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
    CHECK(efind(L, CC_EV_CHATS_SYNCED, 0, "\"ok\":true", from) >= 0);
    return true;
}

static bool login(env *E, elog *L) { return login_as(E, L, "alice"); }

static int finish(env *E, elog *L, cc_req r, int ms) {
    WAIT(E->c, L, efinal(L, r) >= 0, ms);
    return efinal(L, r);
}

static bool start_ws(env *E, elog *L) {
    CHECK_INT(cc_ws_start(E->c), 0);
    WAIT(E->c, L, efind(L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    return efind(L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0;
}


#define T1 "2026-12-08T10:00:01Z"
#define T2 "2026-12-08T10:00:02Z"

static bool has(const char *s, const char *needle) { return s && needle && strstr(s, needle) != NULL; }

/* r1（私聊，对方 u2，好友备注 "Bea R"）；r2（群） */
static void std_routes(void) {
    s_route("GET", "/chats", 200, 0,
            "[{\"room_id\":\"r1\",\"name\":\"N-r1\",\"room_type\":\"private\",\"friend_user_id\":\"u2\","
            "\"friend_remark\":\"Bea R\",\"unread_count\":0,\"is_pinned\":false,\"notification_settings\":0,"
            "\"is_muted\":false,\"marked_unread\":false},"
            "{\"room_id\":\"r2\",\"name\":\"N-r2\",\"room_type\":\"group\",\"unread_count\":0,\"is_pinned\":false,"
            "\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":false}]");
    s_route("GET", "/chats/archived", 200, 0, "[]");
    s_route("GET", "/settings/general", 200, 0,
            "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\",\"content_audit_mode\":\"plaintext\"}}");
    s_route("POST", "/auth/logout", 200, 0, "{}");
}

static const char *k_card_u2 =
    "{\"id\":\"u2\",\"nickname\":\"Bea\",\"username\":\"bea\",\"avatar_url\":\"/users/u2/avatar\",\"is_friend\":true,"
    "\"is_self\":false,\"has_pending_request\":false,\"pending_direction\":null,\"signature\":\"sig card\"}";
static const char *k_user_u2 =
    "{\"id\":\"u2\",\"username\":\"bea\",\"nickname\":\"Bea\",\"signature\":\"hola mundo\",\"avatar_url\":\"https://x/a.png\","
    "\"avatar_object_key\":\"avatars/u2.png\",\"status\":\"online\",\"phone\":\"+34*****789\"}";
static const char *k_card_u3 =
    "{\"id\":\"u3\",\"nickname\":\"C***l\",\"username\":\"c***l\",\"avatar_url\":null,\"is_friend\":false,"
    "\"is_self\":false,\"has_pending_request\":true,\"pending_direction\":\"outgoing\"}";
static const char *k_pres_u2 =
    "{\"presence\":[{\"user_id\":\"u2\",\"online\":false,\"last_seen_at\":\"2026-12-08T09:00:00Z\",\"last_seen_bucket\":null}]}";

static const char *k_room_r2 =
    "{\"success\":true,\"room\":{\"id\":\"r2\",\"name\":\"Grupo\",\"description\":\"desc\",\"avatar_url\":null,"
    "\"avatar_object_key\":\"rooms/r2.png\",\"room_type\":\"group\",\"owner_id\":\"u3\"}}";
/* 服务端按入群先后：u3(owner) u1(member，本人) u5(member) u4(admin) → 显示顺序 u3 u4 u1 u5 */
static const char *k_members_r2 =
    "[{\"user_id\":\"u3\",\"username\":\"carol\",\"nickname\":\"Carol\",\"role\":\"owner\",\"joined_at\":\"" T1 "\"},"
    "{\"user_id\":\"u1\",\"username\":\"alice\",\"role\":\"member\",\"avatar_object_key\":\"avatars/u1.png\",\"friend_remark\":\"   \"},"
    "{\"user_id\":\"u5\",\"username\":\"eve\",\"nickname\":\"Eve\",\"role\":\"member\",\"friend_remark\":\"Evita\"},"
    "{\"user_id\":\"u4\",\"username\":\"dave\",\"role\":\"admin\"}]";
static const char *k_ann_r2 =
    "{\"roomId\":\"r2\",\"content\":\"hola grupo\",\"createdBy\":\"u3\",\"updatedBy\":\"u3\",\"createdAt\":\"" T1 "\","
    "\"updatedAt\":\"" T2 "\"}";

static void group_routes(void) {
    s_route("GET", "/rooms/r2", 200, 0, k_room_r2);
    s_route("GET", "/rooms/r2/members", 200, 0, k_members_r2);
    s_route("GET", "/rooms/r2/announcement", 200, 0, k_ann_r2);
}

static int ecount(const elog *L, uint32_t kind, const char *message) {
    int n = 0;
    for (int i = 0; i < L->n; i++)
        if (L->ev[i].kind == kind && (!message || !strcmp(L->ev[i].message, message))) n++;
    return n;
}

static bool load_group(env *E, elog *L, const char *room) {
    cc_req r = cc_group_load(E->c, room);
    CHECK(r != 0);
    int i = finish(E, L, r, 5000);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    return i >= 0 && L->ev[i].kind == CC_EV_DONE;
}

/* 成员显示顺序（逗号分隔的 user_id） */
static void member_order(cc_core *c, const char *room, char *out, size_t cap) {
    static char buf[16384];
    out[0] = 0;
    if (cc_group_members_get(c, room, 0, 500, buf, sizeof buf) <= 0) return;
    cj_doc *d = cj_read(buf, strlen(buf), NULL);
    const cj_val *items = cj_obj_get(cj_doc_get_root(d), "items");
    size_t len = 0;
    for (size_t i = 0; i < cj_arr_size(items); i++) {
        const char *id = cj_get_str(cj_obj_get(cj_arr_get(items, i), "user_id"));
        len += (size_t)snprintf(out + len, cap - len, "%s%s", i ? "," : "", id ? id : "?");
        if (len >= cap) break;
    }
    cj_doc_free(d);
}

/* ---------------------------------------------------------------- 纯函数 */

void test_pf_role_from(void) {
    CHECK_INT(cc_pf_role_from("owner"), CC_GROUP_ROLE_OWNER);
    CHECK_INT(cc_pf_role_from("admin"), CC_GROUP_ROLE_ADMIN);
    CHECK_INT(cc_pf_role_from("member"), CC_GROUP_ROLE_MEMBER);
    CHECK_INT(cc_pf_role_from("Owner"), CC_GROUP_ROLE_MEMBER);
    CHECK_INT(cc_pf_role_from(NULL), CC_GROUP_ROLE_MEMBER);
    /* 与界面 BRIDGE_ROLE_* 的值一致（bridge.h：UNKNOWN 0、MEMBER 1、ADMIN 2、OWNER 3） */
    CHECK_INT(CC_GROUP_ROLE_UNKNOWN, 0);
    CHECK_INT(CC_GROUP_ROLE_MEMBER, 1);
    CHECK_INT(CC_GROUP_ROLE_ADMIN, 2);
    CHECK_INT(CC_GROUP_ROLE_OWNER, 3);
}

/* ---------------------------------------------------------------- 用户资料 */

/* 好友：资料卡 + 详情 + 备注 + 在线状态；陌生人：只有资料卡（不请求详情，没有手机号与简介） */
void test_pf_user_friend_and_stranger(void) {
    fresh();
    s_reset();
    std_routes();
    s_route("GET", "/users/u2/card", 200, 0, k_card_u2);
    s_route("GET", "/users/u2", 200, 0, k_user_u2);
    s_route("GET", "/users/u3/card", 200, 0, k_card_u3);
    s_route("POST", "/users/presence", 200, 0, k_pres_u2);
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    char buf[4096];
    /* 未登录 */
    CHECK(cc_user_profile_load(E.c, "u2") == 0);
    CHECK_INT(cc_user_profile_get(E.c, "u2", buf, sizeof buf), 0);
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    /* 参数 */
    CHECK(cc_user_profile_load(NULL, "u2") == 0);
    CHECK(cc_user_profile_load(E.c, NULL) == 0);
    CHECK(cc_user_profile_load(E.c, "") == 0);
    CHECK(cc_user_profile_load(E.c, "u/2") == 0);
    CHECK(cc_user_profile_load(E.c, "../me") == 0);
    CHECK_INT(cc_user_profile_get(E.c, "u/2", buf, sizeof buf), CC_ERR_INVALID);
    CHECK_INT(cc_user_profile_get(E.c, "u2", NULL, 10), CC_ERR_INVALID);

    cc_req r = cc_user_profile_load(E.c, "u2");
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    const char *p = i >= 0 ? L.ev[i].payload : "";
    CHECK(has(p, "\"user_id\":\"u2\""));
    CHECK(has(p, "\"display_name\":\"Bea R\"")); /* 备注优先 */
    CHECK(has(p, "\"remark\":\"Bea R\""));
    CHECK(has(p, "\"nickname\":\"Bea\""));
    CHECK(has(p, "\"signature\":\"hola mundo\"")); /* 详情覆盖资料卡 */
    CHECK(has(p, "\"phone\":\"+34*****789\""));
    CHECK(has(p, "\"avatar_object_key\":\"avatars/u2.png\""));
    CHECK(has(p, "\"is_friend\":true"));
    CHECK(has(p, "\"restricted\":false"));
    CHECK(has(p, "\"presence\":{\"online\":false,\"last_seen_at\":\"2026-12-08T09:00:00Z\""));
    CHECK(!has(p, "\"last_seen_ms\":0"));
    CHECK(efind(&L, CC_EV_USER_PROFILE, 0, NULL, 0) >= 0);
    CHECK(efind(&L, CC_EV_PRESENCE, 0, "\"u2\"", 0) >= 0);
    CHECK_INT(s_count("GET", "/users/u2/card"), 1);
    CHECK_INT(s_count("GET", "/users/u2"), 1);
    cc_presence pr;
    CHECK_INT(s_count("POST", "/users/presence"), 1);
    char pb[400];
    s_body("POST", "/users/presence", 0, pb, sizeof pb);
    CHECK_STR(pb, "{\"user_ids\":[\"u2\"]}");
    int n = cc_user_profile_get(E.c, "u2", buf, sizeof buf);
    CHECK(n > 0 && (size_t)n == strlen(buf));
    CHECK(has(buf, "\"display_name\":\"Bea R\"") && has(buf, "\"loaded_at_ms\":"));
    CHECK_INT(cc_user_profile_get(E.c, "u2", buf, 20), CC_ERR_TOO_BIG);
    CHECK_STR(buf, "");
    CHECK_INT(cc_presence_get(E.c, "u2", &pr), 0);
    CHECK(!pr.online && pr.last_seen_ms > 0 && pr.fetched_ms > 0);
    /* 入参大写：同一条缓存、请求路径小写 */
    CHECK(cc_user_profile_get(E.c, "U2", buf, sizeof buf) > 0 && has(buf, "\"user_id\":\"u2\""));
    CHECK_INT(cc_presence_get(E.c, "U2", &pr), 0);
    r = cc_user_profile_load(E.c, "U2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(s_count("GET", "/users/u2/card"), 2);
    CHECK_INT(s_count("GET", "/users/U2/card"), 0);
    /* 资料没变：再加载不推 CC_EV_USER_PROFILE */
    int nev = ecount(&L, CC_EV_USER_PROFILE, "u2");
    r = cc_user_profile_load(E.c, "u2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(ecount(&L, CC_EV_USER_PROFILE, "u2"), nev);

    /* 陌生人：不请求 /users/u3，服务端在线状态里没有 u3 → presence null */
    r = cc_user_profile_load(E.c, "u3");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    p = i >= 0 ? L.ev[i].payload : "";
    CHECK(has(p, "\"display_name\":\"C***l\"") && has(p, "\"remark\":null") && has(p, "\"phone\":null"));
    CHECK(has(p, "\"signature\":null") && has(p, "\"is_friend\":false") && has(p, "\"pending_direction\":\"outgoing\""));
    CHECK(has(p, "\"presence\":null"));
    CHECK_INT(s_count("GET", "/users/u3"), 0);
    CHECK_INT(cc_presence_get(E.c, "u3", &pr), 1);

    /* 详情失败：资料卡照常给出（没有手机号） */
    s_route("GET", "/users/u2", 500, 0, "{\"code\":50000,\"message\":\"boom\"}");
    r = cc_user_profile_load(E.c, "u2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    p = i >= 0 ? L.ev[i].payload : "";
    CHECK(has(p, "\"signature\":\"sig card\"") && has(p, "\"phone\":null"));
    /* 在线状态失败不影响资料 */
    s_route("POST", "/users/presence", 500, 0, "{\"code\":50000,\"message\":\"boom\"}");
    r = cc_user_profile_load(E.c, "u3");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    env_down(&E);
}

/* 失败：404 删缓存并推事件；403 40305 受限；500 缓存不动；格式不对 */
void test_pf_user_fail(void) {
    fresh();
    s_reset();
    std_routes();
    s_route("GET", "/users/u2/card", 200, 0, k_card_u2);
    s_route("GET", "/users/u2", 200, 0, k_user_u2);
    s_route("POST", "/users/presence", 200, 0, k_pres_u2);
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    char buf[4096];
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    cc_req r = cc_user_profile_load(E.c, "u2");
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    /* 500：缓存不动，失败带服务端说明 */
    s_route("GET", "/users/u2/card", 500, 0, "{\"code\":50001,\"message\":\"caido\"}");
    r = cc_user_profile_load(E.c, "u2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && L.ev[i].code == 50001 && has(L.ev[i].payload, "\"kind\":\"server\""));
    CHECK(cc_user_profile_get(E.c, "u2", buf, sizeof buf) > 0);
    /* 404 没有 40401（网关 / 路由不存在）：缓存不动、不推事件 */
    int nev0 = ecount(&L, CC_EV_USER_PROFILE, "u2");
    s_route("GET", "/users/u2/card", 404, 0, "");
    r = cc_user_profile_load(E.c, "u2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"not_found\""));
    CHECK(cc_user_profile_get(E.c, "u2", buf, sizeof buf) > 0);
    CHECK_INT(ecount(&L, CC_EV_USER_PROFILE, "u2"), nev0);
    /* 404 40401：缓存删除并推 CC_EV_USER_PROFILE */
    int nev = ecount(&L, CC_EV_USER_PROFILE, "u2");
    s_route("GET", "/users/u2/card", 404, 0, "{\"code\":40401,\"message\":\"no existe\"}");
    r = cc_user_profile_load(E.c, "u2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && L.ev[i].code == 40401 && has(L.ev[i].payload, "\"kind\":\"not_found\""));
    CHECK_INT(cc_user_profile_get(E.c, "u2", buf, sizeof buf), 0);
    CHECK_INT(ecount(&L, CC_EV_USER_PROFILE, "u2"), nev + 1);
    /* 403 40305：受限资料（只剩 ID），DONE；不查在线状态，缓存里有 u7 的在线状态也不给 */
    s_route("POST", "/users/presence", 200, 0, "{\"presence\":[{\"user_id\":\"u7\",\"online\":true,\"last_seen_at\":null}]}");
    const char *u7[1] = { "u7" };
    r = cc_presence_query(E.c, u7, 1);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    int npres = s_count("POST", "/users/presence");
    s_route("GET", "/users/u7/card", 403, 0, "{\"code\":40305,\"message\":\"restringido\"}");
    r = cc_user_profile_load(E.c, "u7");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"restricted\":true") &&
          has(L.ev[i].payload, "\"display_name\":\"\"") && has(L.ev[i].payload, "\"presence\":null"));
    CHECK_INT(s_count("POST", "/users/presence"), npres);
    CHECK(cc_user_profile_get(E.c, "u7", buf, sizeof buf) > 0 && has(buf, "\"presence\":null"));
    /* 其他 403：失败 */
    s_route("GET", "/users/u8/card", 403, 0, "{\"code\":40301,\"message\":\"no\"}");
    r = cc_user_profile_load(E.c, "u8");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && L.ev[i].code == 40301);
    CHECK_INT(cc_user_profile_get(E.c, "u8", buf, sizeof buf), 0);
    /* 资料卡 id 对不上：decoding */
    s_route("GET", "/users/u9/card", 200, 0, "{\"id\":\"u2\",\"nickname\":\"x\"}");
    r = cc_user_profile_load(E.c, "u9");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"decoding\""));
    CHECK_INT(cc_user_profile_get(E.c, "u9", buf, sizeof buf), 0);
    env_down(&E);
}

/* 在线状态：去重、上限、缺席的删除、404 视为不支持（之后不再请求） */
void test_pf_presence(void) {
    fresh();
    s_reset();
    std_routes();
    s_route("POST", "/users/presence", 200, 0,
            "{\"presence\":[{\"user_id\":\"u2\",\"online\":true,\"last_seen_at\":null},"
            "{\"user_id\":\"u3\",\"online\":false,\"last_seen_at\":null,\"last_seen_bucket\":\"within_week\"}]}");
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    const char *ids[] = { "u2", "u3", "u2", "u4" };
    CHECK(cc_presence_query(E.c, ids, 4) == 0); /* 未登录 */
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK(cc_presence_query(E.c, NULL, 1) == 0);
    CHECK(cc_presence_query(E.c, ids, 0) == 0);
    const char *bad[] = { "u2", "u 3" };
    CHECK(cc_presence_query(E.c, bad, 2) == 0);
    cc_req r = cc_presence_query(E.c, ids, 4);
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"supported\":true") &&
          has(L.ev[i].payload, "\"count\":3"));
    char pb[400];
    s_body("POST", "/users/presence", s_count("POST", "/users/presence") - 1, pb, sizeof pb);
    CHECK_STR(pb, "{\"user_ids\":[\"u2\",\"u3\",\"u4\"]}");
    cc_presence pr;
    CHECK_INT(cc_presence_get(E.c, "u2", &pr), 0);
    CHECK(pr.online && pr.last_seen_ms == 0 && pr.bucket == CC_LAST_SEEN_NONE);
    CHECK_INT(cc_presence_get(E.c, "u3", &pr), 0);
    CHECK(!pr.online && pr.bucket == CC_LAST_SEEN_WITHIN_WEEK);
    CHECK_INT(cc_presence_get(E.c, "u4", &pr), 1);
    CHECK_INT(cc_presence_get(E.c, "u/4", &pr), CC_ERR_INVALID);
    CHECK_INT(cc_presence_get(E.c, "u4", NULL), CC_ERR_INVALID);
    int ip = efind(&L, CC_EV_PRESENCE, 0, "\"u2\",\"u3\",\"u4\"", 0);
    CHECK(ip >= 0);
    /* 没变化：不推 CC_EV_PRESENCE */
    int np = ecount(&L, CC_EV_PRESENCE, NULL);
    r = cc_presence_query(E.c, ids, 4);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(ecount(&L, CC_EV_PRESENCE, NULL), np);
    /* u3 缺席（不再可见）：从缓存删除并推事件 */
    s_route("POST", "/users/presence", 200, 0, "{\"presence\":[{\"user_id\":\"u2\",\"online\":true,\"last_seen_at\":null}]}");
    r = cc_presence_query(E.c, ids, 4);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(cc_presence_get(E.c, "u3", &pr), 1);
    CHECK_INT(ecount(&L, CC_EV_PRESENCE, NULL), np + 1);
    /* 响应格式不对 */
    s_route("POST", "/users/presence", 200, 0, "{\"items\":[]}");
    r = cc_presence_query(E.c, ids, 1);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && L.ev[i].code == CC_ERR_PROTOCOL);
    /* 500：失败，缓存不动 */
    s_route("POST", "/users/presence", 500, 0, "{\"code\":50000,\"message\":\"x\"}");
    r = cc_presence_query(E.c, ids, 1);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && L.ev[i].code == 50000);
    CHECK_INT(cc_presence_get(E.c, "u2", &pr), 0);
    /* 404（旧服务端没有这个接口）：supported false，之后不再请求 */
    s_route("POST", "/users/presence", 404, 0, "");
    r = cc_presence_query(E.c, ids, 1);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"supported\":false"));
    int nreq = s_count("POST", "/users/presence");
    r = cc_presence_query(E.c, ids, 1);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"supported\":false"));
    CHECK_INT(s_count("POST", "/users/presence"), nreq);
    /* 上限：去重后最多 200 个 */
    static char many_s[201][8];
    const char *many[201];
    for (int k = 0; k < 201; k++) {
        snprintf(many_s[k], sizeof many_s[k], "x%d", k);
        many[k] = many_s[k];
    }
    CHECK(cc_presence_query(E.c, many, 201) == 0);
    CHECK(cc_presence_query(E.c, many, 200) != 0); /* 200 个正好 */
    const char *dup[201];
    for (int k = 0; k < 201; k++) dup[k] = k < 200 ? many[k] : many[0]; /* 去重后 200 */
    CHECK(cc_presence_query(E.c, dup, 201) != 0);
    env_down(&E);
}

/* ---------------------------------------------------------------- 群资料与成员 */

void test_pf_group_load(void) {
    fresh();
    s_reset();
    std_routes();
    group_routes();
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    static char buf[16384];
    CHECK(cc_group_load(E.c, "r2") == 0); /* 未登录 */
    CHECK_INT(cc_group_member_role(E.c, "r2", "u1"), CC_GROUP_ROLE_UNKNOWN);
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK(cc_group_load(E.c, "r/2") == 0);
    CHECK(cc_group_load(E.c, NULL) == 0);
    CHECK_INT(cc_group_info_get(E.c, "r2", buf, sizeof buf), 0); /* 没加载 */
    CHECK_INT(cc_group_members_get(E.c, "r2", 0, 0, buf, sizeof buf), 0);
    CHECK_INT(cc_group_my_role(E.c, "r2", NULL, 0), CC_GROUP_ROLE_UNKNOWN);

    cc_req r = cc_group_load(E.c, "r2");
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    const char *p = i >= 0 ? L.ev[i].payload : "";
    CHECK(has(p, "\"room_id\":\"r2\"") && has(p, "\"name\":\"Grupo\"") && has(p, "\"description\":\"desc\""));
    CHECK(has(p, "\"avatar_object_key\":\"rooms/r2.png\"") && has(p, "\"owner_id\":\"u3\""));
    CHECK(has(p, "\"member_count\":4") && has(p, "\"my_role\":1"));
    CHECK(has(p, "\"announcement\":{\"content\":\"hola grupo\",\"updated_by\":\"u3\",\"updated_at\":\"" T2 "\"}"));
    CHECK(efind(&L, CC_EV_GROUP_INFO, 0, NULL, 0) >= 0 && ecount(&L, CC_EV_GROUP_INFO, "r2") == 1);
    /* 角色查询 */
    CHECK_INT(cc_group_member_role(E.c, "r2", "u3"), CC_GROUP_ROLE_OWNER);
    CHECK_INT(cc_group_member_role(E.c, "r2", "u4"), CC_GROUP_ROLE_ADMIN);
    CHECK_INT(cc_group_member_role(E.c, "r2", "u1"), CC_GROUP_ROLE_MEMBER);
    CHECK_INT(cc_group_member_role(E.c, "r2", "u5"), CC_GROUP_ROLE_MEMBER);
    CHECK_INT(cc_group_member_role(E.c, "r2", "u6"), CC_GROUP_ROLE_NONE);
    CHECK_INT(cc_group_member_role(E.c, "r9", "u1"), CC_GROUP_ROLE_UNKNOWN);
    CHECK_INT(cc_group_member_role(E.c, NULL, "u1"), CC_GROUP_ROLE_UNKNOWN);
    CHECK_INT(cc_group_member_role(E.c, "R2", "U3"), CC_GROUP_ROLE_OWNER); /* 入参不区分大小写 */
    CHECK_INT(cc_group_my_role(E.c, "R2", NULL, 0), CC_GROUP_ROLE_MEMBER);
    char owner[64] = "x";
    CHECK_INT(cc_group_my_role(E.c, "r2", owner, sizeof owner), CC_GROUP_ROLE_MEMBER);
    CHECK_STR(owner, "u3");
    /* 成员顺序与分页 */
    char order[256];
    member_order(E.c, "r2", order, sizeof order);
    CHECK_STR(order, "u3,u4,u1,u5");
    int n = cc_group_members_get(E.c, "r2", 1, 2, buf, sizeof buf);
    CHECK(n > 0 && has(buf, "\"total\":4") && has(buf, "\"offset\":1"));
    CHECK(has(buf, "\"user_id\":\"u4\"") && has(buf, "\"user_id\":\"u1\"") && !has(buf, "\"user_id\":\"u3\"") &&
          !has(buf, "\"user_id\":\"u5\""));
    CHECK(has(buf, "{\"user_id\":\"u4\",\"username\":\"dave\",\"nickname\":null,\"display_name\":\"dave\""));
    CHECK(has(buf, "\"role\":\"admin\""));
    CHECK(has(buf, "\"avatar_object_key\":\"avatars/u1.png\""));
    /* 成员备注（服务端 friend_remark）：非空备注优先于昵称；空白备注当没有；缺字段（u3）解码为 null */
    n = cc_group_members_get(E.c, "r2", 0, 0, buf, sizeof buf);
    CHECK(n > 0 && has(buf, "\"friend_remark\":\"Evita\",\"display_name\":\"Evita\""));
    CHECK(has(buf, "\"username\":\"alice\",\"nickname\":null,\"display_name\":\"alice\""));
    CHECK(has(buf, "\"nickname\":\"Carol\",\"display_name\":\"Carol\""));
    CHECK(!has(buf, "\"friend_remark\":null") && !has(buf, "\"friend_remark\":\"   \""));
    n = cc_group_members_get(E.c, "r2", 9, 0, buf, sizeof buf);
    CHECK(n > 0 && has(buf, "\"items\":[]"));
    CHECK_INT(cc_group_members_get(E.c, "r2", 0, 0, buf, 30), CC_ERR_TOO_BIG);
    CHECK_STR(buf, "");
    CHECK_INT(cc_group_members_get(E.c, "r/2", 0, 0, buf, sizeof buf), CC_ERR_INVALID);
    n = cc_group_info_get(E.c, "r2", buf, sizeof buf);
    CHECK(n > 0 && has(buf, "\"member_count\":4") && has(buf, "\"loaded_at_ms\":"));
    CHECK_INT(cc_group_info_get(E.c, "r2", buf, 10), CC_ERR_TOO_BIG);

    /* 公告接口 500：沿用上次；404：没有公告 */
    s_route("GET", "/rooms/r2/announcement", 500, 0, "{\"code\":50000,\"message\":\"x\"}");
    r = cc_group_load(E.c, "r2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"content\":\"hola grupo\""));
    s_route("GET", "/rooms/r2/announcement", 404, 0, "{\"code\":40401,\"message\":\"sin anuncio\"}");
    r = cc_group_load(E.c, "r2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"announcement\":null"));

    /* 群资料没有 owner_id：从成员里的群主补 */
    s_route("GET", "/rooms/r2", 200, 0, "{\"success\":true,\"room\":{\"id\":\"r2\",\"name\":\"G\",\"room_type\":\"group\"}}");
    r = cc_group_load(E.c, "r2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"owner_id\":\"u3\""));

    /* 成员列表格式不对：decoding，缓存不动 */
    s_route("GET", "/rooms/r2/members", 200, 0, "{\"items\":[]}");
    r = cc_group_load(E.c, "r2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"decoding\""));
    CHECK_INT(cc_group_member_role(E.c, "r2", "u3"), CC_GROUP_ROLE_OWNER);
    /* 群资料 id 对不上：decoding */
    s_route("GET", "/rooms/r2/members", 200, 0, k_members_r2);
    s_route("GET", "/rooms/r2", 200, 0, "{\"success\":true,\"room\":{\"id\":\"r3\",\"name\":\"G\",\"owner_id\":\"u3\"}}");
    r = cc_group_load(E.c, "r2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"decoding\""));

    /* 500：失败，缓存不动 */
    s_route("GET", "/rooms/r2", 500, 0, "{\"code\":50000,\"message\":\"x\"}");
    r = cc_group_load(E.c, "r2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && L.ev[i].code == 50000);
    CHECK_INT(cc_group_member_role(E.c, "r2", "u4"), CC_GROUP_ROLE_ADMIN);
    /* 403（已不是成员）：缓存删除并推事件 */
    int nev = ecount(&L, CC_EV_GROUP_INFO, "r2");
    s_route("GET", "/rooms/r2", 200, 0, k_room_r2);
    s_route("GET", "/rooms/r2/members", 403, 0, "{\"code\":40301,\"message\":\"no eres miembro\"}");
    r = cc_group_load(E.c, "r2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && L.ev[i].code == 40301 && has(L.ev[i].payload, "\"kind\":\"forbidden\""));
    CHECK_INT(cc_group_member_role(E.c, "r2", "u4"), CC_GROUP_ROLE_UNKNOWN);
    CHECK_INT(cc_group_info_get(E.c, "r2", buf, sizeof buf), 0);
    CHECK_INT(ecount(&L, CC_EV_GROUP_INFO, "r2"), nev + 1);
    env_down(&E);
}

/* 成员较多：二分查找与顺序（含重复 user_id、无效项跳过） */
void test_pf_group_large(void) {
    fresh();
    s_reset();
    std_routes();
    static char body[8000];
    size_t len = (size_t)snprintf(body, sizeof body, "[");
    /* 倒序的 ID，混合角色：每 7 个一个管理员，第 50 个是群主 */
    for (int k = 99; k >= 0; k--) {
        const char *role = k == 50 ? "owner" : k % 7 == 0 ? "admin" : "member";
        len += (size_t)snprintf(body + len, sizeof body - len, "%s{\"user_id\":\"m%02d\",\"username\":\"n%d\",\"role\":\"%s\"}",
                                k == 99 ? "" : ",", k, k, role);
    }
    len += (size_t)snprintf(body + len, sizeof body - len,
                            ",{\"user_id\":\"m10\",\"username\":\"dup\",\"role\":\"owner\"},{\"user_id\":\"m10\",\"username\":\"dup2\",\"role\":\"admin\"},{\"user_id\":\"bad id\",\"role\":\"admin\"},"
                            "{\"username\":\"sin id\"},{\"user_id\":\"u1\",\"username\":\"alice\",\"role\":\"member\"}]");
    CHECK(len < sizeof body);
    s_route("GET", "/rooms/r2", 200, 0, k_room_r2);
    s_route("GET", "/rooms/r2/members", 200, 0, body);
    s_route("GET", "/rooms/r2/announcement", 404, 0, "{\"code\":40401,\"message\":\"x\"}");
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    static char buf[16384];
    CHECK(cc_group_info_get(E.c, "r2", buf, sizeof buf) > 0 && has(buf, "\"member_count\":101"));
    for (int k = 0; k < 100; k++) {
        char id[8];
        snprintf(id, sizeof id, "m%02d", k);
        int want = k == 50 ? CC_GROUP_ROLE_OWNER : k % 7 == 0 ? CC_GROUP_ROLE_ADMIN : CC_GROUP_ROLE_MEMBER;
        CHECK_INT(cc_group_member_role(E.c, "r2", id), want);
    }
    CHECK_INT(cc_group_member_role(E.c, "r2", "bad id"), CC_GROUP_ROLE_UNKNOWN); /* 不合法的 ID */
    CHECK_INT(cc_group_member_role(E.c, "r2", "m100"), CC_GROUP_ROLE_NONE);
    CHECK(cc_group_members_get(E.c, "r2", 0, 500, buf, sizeof buf) > 0 && has(buf, "\"username\":\"n10\"") &&
          !has(buf, "\"dup") && has(buf, "\"total\":101"));
    CHECK_INT(cc_group_member_role(E.c, "r2", "u1"), CC_GROUP_ROLE_MEMBER);
    /* 顺序：群主 m50、管理员按服务端顺序（m98 m91 … m00）、成员 */
    char order[2048];
    member_order(E.c, "r2", order, sizeof order);
    const char *want = "m50,m98,m91,m84,m77,m70,m63,m56,m49,m42,m35,m28,m21,m14,m07,m00,m99,m97,m96";
    CHECK(!strncmp(order, want, strlen(want)));
    CHECK(strlen(order) > 3 && !strcmp(order + strlen(order) - 3, ",u1"));
    /* 分页拼起来与整页相同；limit 超过 500 按 500 */
    static char page[16384];
    int n = cc_group_members_get(E.c, "r2", 100, 1, page, sizeof page);
    CHECK(n > 0 && has(page, "\"user_id\":\"u1\""));
    n = cc_group_members_get(E.c, "r2", 0, 100000, page, sizeof page);
    CHECK(n > 0 && has(page, "\"total\":101"));
    env_down(&E);
}

/* 取消（排队中 / 进行中）、会话结束、换账号：结果不落地，缓存互不可见 */
void test_pf_cancel_and_isolation(void) {
    fresh();
    s_reset();
    std_routes();
    group_routes();
    s_route("GET", "/users/u2/card", 200, 600, k_card_u2);
    s_route("GET", "/users/u2", 200, 0, k_user_u2);
    s_route("POST", "/users/presence", 200, 0, k_pres_u2);
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    char buf[4096];
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    cc_req r1 = cc_user_profile_load(E.c, "u2");
    cc_req r2 = cc_group_load(E.c, "r2");
    CHECK(r1 && r2);
    WAIT(E.c, &L, s_count("GET", "/users/u2/card") >= 1, 3000);
    CHECK(cc_cancel(E.c, r2)); /* 排队中 */
    CHECK(cc_cancel(E.c, r1)); /* 进行中 */
    int i1 = finish(&E, &L, r1, 5000), i2 = finish(&E, &L, r2, 5000);
    CHECK(i1 >= 0 && L.ev[i1].kind == CC_EV_FAILED && has(L.ev[i1].payload, "\"kind\":\"cancelled\""));
    CHECK(i2 >= 0 && L.ev[i2].kind == CC_EV_FAILED && has(L.ev[i2].payload, "\"kind\":\"cancelled\""));
    idle(E.c, &L, 800);
    CHECK_INT(cc_user_profile_get(E.c, "u2", buf, sizeof buf), 0);
    CHECK_INT(s_count("GET", "/rooms/r2"), 0);
    CHECK_INT(s_count("GET", "/users/u2"), 0);

    /* 加载好资料、群、在线状态后手动退出：全部清空 */
    s_route("GET", "/users/u2/card", 200, 0, k_card_u2);
    cc_req r = cc_user_profile_load(E.c, "u2");
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    cc_req lo = cc_auth_logout(E.c);
    WAIT(E.c, &L, efinal(&L, lo) >= 0, 3000);
    cc_presence pr;
    CHECK_INT(cc_user_profile_get(E.c, "u2", buf, sizeof buf), 0);
    CHECK_INT(cc_presence_get(E.c, "u2", &pr), 1);
    CHECK_INT(cc_group_member_role(E.c, "r2", "u3"), CC_GROUP_ROLE_UNKNOWN);
    CHECK_INT(cc_group_info_get(E.c, "r2", buf, sizeof buf), 0);

    /* 被动结束排在进行中的加载之后：进行中的照常完成，结束时缓存清空 */
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    s_route("GET", "/rooms/r2/members", 200, 600, k_members_r2);
    int nm = s_count("GET", "/rooms/r2/members");
    r = cc_group_load(E.c, "r2");
    WAIT(E.c, &L, s_count("GET", "/rooms/r2/members") > nm, 3000);
    cc_req pe = cc_auth_end_passive(E.c, CC_SESSION_KICKED);
    cc_req r5 = cc_group_load(E.c, "r2"); /* 排在被动结束之后：不发请求、cancelled */
    CHECK(pe != 0 && r5 != 0);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    i = finish(&E, &L, r5, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"cancelled\""));
    WAIT(E.c, &L, efinal(&L, pe) >= 0, 3000);
    idle(E.c, &L, 200);
    CHECK_INT(cc_group_member_role(E.c, "r2", "u3"), CC_GROUP_ROLE_UNKNOWN);

    /* 换账号（bob = u9）：alice 的缓存看不到；bob 在 r2 不是成员 → my_role NONE */
    s_route("GET", "/rooms/r2/members", 200, 0, k_members_r2);
    if (!login(&E, &L) || !load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    r = cc_user_profile_load(E.c, "u2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(cc_group_my_role(E.c, "r2", NULL, 0), CC_GROUP_ROLE_MEMBER);
    if (!login_as(&E, &L, "bob")) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_user_profile_get(E.c, "u2", buf, sizeof buf), 0);
    CHECK_INT(cc_presence_get(E.c, "u2", &pr), 1);
    CHECK_INT(cc_group_member_role(E.c, "r2", "u3"), CC_GROUP_ROLE_UNKNOWN);
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_group_my_role(E.c, "r2", NULL, 0), CC_GROUP_ROLE_NONE);
    /* bob 不是 u2 的好友：资料没有备注 */
    s_route("GET", "/users/u2/card", 200, 0,
            "{\"id\":\"u2\",\"nickname\":\"Bea\",\"username\":\"bea\",\"is_friend\":false,\"is_self\":false}");
    r = cc_user_profile_load(E.c, "u2");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"remark\":null") &&
          has(L.ev[i].payload, "\"display_name\":\"Bea\""));
    env_down(&E);
}

/* ---------------------------------------------------------------- WS 增量 */

static int role_of(env *E, const char *uid) { return cc_group_member_role(E->c, "r2", uid); }

/* 推一条 WS 事件，等 r2 的 CC_EV_GROUP_INFO（或 CC_EV_USER_PROFILE）多一条 */
static bool push_wait(env *E, elog *L, const char *json, uint32_t kind, const char *msg) {
    int before = ecount(L, kind, msg);
    s_push(json);
    WAIT(E->c, L, ecount(L, kind, msg) > before, 3000);
    CHECK(ecount(L, kind, msg) > before);
    return ecount(L, kind, msg) > before;
}

void test_pf_group_ws(void) {
    fresh();
    s_reset();
    std_routes();
    group_routes();
    s_route("GET", "/users/u2/card", 200, 0, k_card_u2);
    s_route("GET", "/users/u2", 200, 0, k_user_u2);
    s_route("POST", "/users/presence", 200, 0, k_pres_u2);
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    char order[256], owner[64];
    static char buf[16384];
    if (!login(&E, &L) || !start_ws(&E, &L) || !load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    cc_req r = cc_user_profile_load(E.c, "u2");
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);

    /* 没缓存的群：忽略（不建缓存、不推事件） */
    int nr3 = ecount(&L, CC_EV_GROUP_INFO, "r3");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"r3\",\"member_id\":\"u5\",\"change_type\":\"role_changed\","
           "\"new_role\":\"admin\"}");
    /* role_changed：u5 → admin，顺序跟着变 */
    push_wait(&E, &L,
              "{\"type\":\"group_member_changed\",\"room_id\":\"r2\",\"member_id\":\"u5\",\"change_type\":\"role_changed\","
              "\"new_role\":\"admin\"}",
              CC_EV_GROUP_INFO, "r2");
    CHECK_INT(ecount(&L, CC_EV_GROUP_INFO, "r3"), nr3);
    CHECK_INT(cc_group_member_role(E.c, "r3", "u5"), CC_GROUP_ROLE_UNKNOWN);
    CHECK_INT(role_of(&E, "u5"), CC_GROUP_ROLE_ADMIN);
    member_order(E.c, "r2", order, sizeof order);
    CHECK_STR(order, "u3,u4,u5,u1");
    i = efind(&L, CC_EV_GROUP_INFO, 0, NULL, L.n - 1);
    CHECK(i >= 0 && L.ev[i].code == 1);
    /* kicked：u4 移除 */
    push_wait(&E, &L,
              "{\"type\":\"group_member_changed\",\"room_id\":\"r2\",\"member_id\":\"u4\",\"change_type\":\"kicked\"}",
              CC_EV_GROUP_INFO, "r2");
    CHECK_INT(role_of(&E, "u4"), CC_GROUP_ROLE_NONE);
    CHECK(cc_group_info_get(E.c, "r2", buf, sizeof buf) > 0 && has(buf, "\"member_count\":3"));
    /* muted：不改成员 */
    int nev = ecount(&L, CC_EV_GROUP_INFO, "r2");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"r2\",\"member_id\":\"u5\",\"change_type\":\"muted\"}");
    /* joined：先插入占位（member），再整表重拉补资料 */
    int nmem = s_count("GET", "/rooms/r2/members");
    s_route("GET", "/rooms/r2/members", 200, 300,
            "[{\"user_id\":\"u3\",\"username\":\"carol\",\"role\":\"owner\"},{\"user_id\":\"u1\",\"username\":\"alice\",\"role\":\"member\"},"
            "{\"user_id\":\"u5\",\"username\":\"eve\",\"role\":\"admin\"},{\"user_id\":\"u6\",\"username\":\"fran\",\"nickname\":\"Fran\","
            "\"role\":\"member\"}]");
    push_wait(&E, &L,
              "{\"type\":\"group_member_changed\",\"room_id\":\"r2\",\"member_id\":\"u6\",\"change_type\":\"joined\"}",
              CC_EV_GROUP_INFO, "r2");
    CHECK_INT(ecount(&L, CC_EV_GROUP_INFO, "r2"), nev + 1); /* muted 没推事件 */
    CHECK_INT(role_of(&E, "u6"), CC_GROUP_ROLE_MEMBER);
    WAIT(E.c, &L, s_count("GET", "/rooms/r2/members") > nmem && ecount(&L, CC_EV_GROUP_INFO, "r2") >= nev + 2, 3000);
    CHECK_INT(s_count("GET", "/rooms/r2/members"), nmem + 1);
    CHECK(cc_group_members_get(E.c, "r2", 0, 0, buf, sizeof buf) > 0 && has(buf, "\"display_name\":\"Fran\""));
    /* owner_transferred：u3 → u1（本人）；旧群主降为 member；之后以服务端为准重拉一次 */
    s_route("GET", "/rooms/r2/members", 200, 0,
            "[{\"user_id\":\"u3\",\"username\":\"carol\",\"role\":\"member\"},{\"user_id\":\"u1\",\"username\":\"alice\",\"role\":\"owner\"},"
            "{\"user_id\":\"u5\",\"username\":\"eve\",\"role\":\"admin\"},{\"user_id\":\"u6\",\"username\":\"fran\",\"nickname\":\"Fran\","
            "\"role\":\"member\"}]");
    s_route("GET", "/rooms/r2", 200, 0,
            "{\"success\":true,\"room\":{\"id\":\"r2\",\"name\":\"Grupo\",\"description\":\"desc\",\"avatar_url\":null,"
            "\"avatar_object_key\":\"rooms/r2.png\",\"room_type\":\"group\",\"owner_id\":\"u1\"}}");
    nmem = s_count("GET", "/rooms/r2/members");
    push_wait(&E, &L, "{\"type\":\"group_owner_transferred\",\"room_id\":\"r2\",\"old_owner_id\":\"u3\",\"new_owner_id\":\"u1\"}",
              CC_EV_GROUP_INFO, "r2");
    CHECK_INT(role_of(&E, "u1"), CC_GROUP_ROLE_OWNER);
    CHECK_INT(role_of(&E, "u3"), CC_GROUP_ROLE_MEMBER);
    CHECK_INT(cc_group_my_role(E.c, "r2", owner, sizeof owner), CC_GROUP_ROLE_OWNER);
    CHECK_STR(owner, "u1");
    member_order(E.c, "r2", order, sizeof order);
    CHECK_STR(order, "u1,u5,u3,u6");
    WAIT(E.c, &L, s_count("GET", "/rooms/r2/members") > nmem, 3000);
    CHECK_INT(s_count("GET", "/rooms/r2/members"), nmem + 1);
    idle(E.c, &L, 200);
    CHECK_INT(role_of(&E, "u1"), CC_GROUP_ROLE_OWNER);
    /* room_updated：改名、描述 */
    push_wait(&E, &L,
              "{\"type\":\"room_updated\",\"room_id\":\"r2\",\"room_name\":\"Nuevo\",\"room_type\":\"group\","
              "\"description\":null,\"avatar_url\":\"https://x/g.png\"}",
              CC_EV_GROUP_INFO, "r2");
    CHECK(cc_group_info_get(E.c, "r2", buf, sizeof buf) > 0 && has(buf, "\"name\":\"Nuevo\"") &&
          has(buf, "\"description\":null") && has(buf, "\"avatar_url\":\"https://x/g.png\"") &&
          has(buf, "\"avatar_object_key\":\"rooms/r2.png\""));
    i = efind(&L, CC_EV_GROUP_INFO, 0, NULL, L.n - 1);
    CHECK(i >= 0 && L.ev[i].code == 0); /* 成员没变 */
    /* 公告：更新与清空 */
    push_wait(&E, &L,
              "{\"type\":\"group_announcement_updated\",\"room_id\":\"r2\",\"content\":\"nuevo aviso\",\"updated_by\":\"u1\","
              "\"updated_at\":\"" T2 "\"}",
              CC_EV_GROUP_INFO, "r2");
    CHECK(cc_group_info_get(E.c, "r2", buf, sizeof buf) > 0 && has(buf, "\"content\":\"nuevo aviso\"") &&
          has(buf, "\"updated_by\":\"u1\""));
    push_wait(&E, &L, "{\"type\":\"group_announcement_updated\",\"room_id\":\"r2\",\"content\":null}", CC_EV_GROUP_INFO, "r2");
    CHECK(cc_group_info_get(E.c, "r2", buf, sizeof buf) > 0 && has(buf, "\"announcement\":null"));
    /* friend_profile_updated：资料缓存与群成员一起改 */
    int nu = ecount(&L, CC_EV_USER_PROFILE, "u2");
    s_push("{\"type\":\"friend_profile_updated\",\"user_id\":\"u2\",\"username\":\"bea\",\"nickname\":\"Beatriz\","
           "\"avatar_url\":\"https://x/b.png\",\"avatar_object_key\":\"avatars/u2b.png\"}");
    WAIT(E.c, &L, ecount(&L, CC_EV_USER_PROFILE, "u2") > nu, 3000);
    CHECK(cc_user_profile_get(E.c, "u2", buf, sizeof buf) > 0 && has(buf, "\"nickname\":\"Beatriz\"") &&
          has(buf, "\"avatar_object_key\":\"avatars/u2b.png\"") && has(buf, "\"display_name\":\"Bea R\"") &&
          has(buf, "\"phone\":\"+34*****789\""));
    push_wait(&E, &L,
              "{\"type\":\"friend_profile_updated\",\"user_id\":\"u6\",\"username\":\"fran\",\"nickname\":\"Francisca\","
              "\"avatar_url\":null,\"avatar_object_key\":null}",
              CC_EV_GROUP_INFO, "r2");
    CHECK(cc_group_members_get(E.c, "r2", 0, 0, buf, sizeof buf) > 0 && has(buf, "\"display_name\":\"Francisca\""));
    /* 删好友：u2 的资料缓存整条删掉（简介、手机号、备注不能留） */
    nu = ecount(&L, CC_EV_USER_PROFILE, "u2");
    s_push("{\"type\":\"friendship_deleted\",\"user_id\":\"u2\"}");
    WAIT(E.c, &L, ecount(&L, CC_EV_USER_PROFILE, "u2") > nu, 3000);
    CHECK_INT(cc_user_profile_get(E.c, "u2", buf, sizeof buf), 0);
    /* chat_deleted 不是退群（只删聊天记录）：群缓存不动 */
    int ng = ecount(&L, CC_EV_GROUP_INFO, "r2");
    s_push("{\"type\":\"chat_deleted\",\"room_id\":\"r2\",\"deleted_at\":\"" T2 "\",\"for_both\":false,\"left_group\":false}");
    idle(E.c, &L, 400);
    CHECK_INT(ecount(&L, CC_EV_GROUP_INFO, "r2"), ng);
    CHECK_INT(role_of(&E, "u5"), CC_GROUP_ROLE_ADMIN);
    /* 本人被移出：成员清空，my_role NONE */
    push_wait(&E, &L,
              "{\"type\":\"group_member_changed\",\"room_id\":\"r2\",\"member_id\":\"u1\",\"change_type\":\"kicked\"}",
              CC_EV_GROUP_INFO, "r2");
    CHECK_INT(cc_group_my_role(E.c, "r2", NULL, 0), CC_GROUP_ROLE_NONE);
    CHECK_INT(role_of(&E, "u5"), CC_GROUP_ROLE_NONE);
    CHECK(cc_group_info_get(E.c, "r2", buf, sizeof buf) > 0 && has(buf, "\"member_count\":0") && has(buf, "\"my_role\":4"));
    /* 解散：缓存删除 */
    push_wait(&E, &L, "{\"type\":\"group_dissolved\",\"room_id\":\"r2\"}", CC_EV_GROUP_INFO, "r2");
    CHECK_INT(cc_group_info_get(E.c, "r2", buf, sizeof buf), 0);
    CHECK_INT(cc_group_my_role(E.c, "r2", NULL, 0), CC_GROUP_ROLE_UNKNOWN);
    /* 他端退群（chat_deleted left_group）：缓存删除 */
    s_route("GET", "/rooms/r2/members", 200, 0, k_members_r2);
    if (load_group(&E, &L, "r2")) {
        push_wait(&E, &L,
                  "{\"type\":\"chat_deleted\",\"room_id\":\"r2\",\"deleted_at\":\"" T2 "\",\"for_both\":false,\"left_group\":true}",
                  CC_EV_GROUP_INFO, "r2");
        CHECK_INT(cc_group_my_role(E.c, "r2", NULL, 0), CC_GROUP_ROLE_UNKNOWN);
    }
    /* 本机退群（cc_chat_delete leave_group）：同样删除 */
    s_route("POST", "/chats/r2/delete", 200, 0,
            "{\"room_id\":\"r2\",\"deleted_at\":\"" T2 "\",\"for_both\":false,\"left_group\":true,\"deleted_count\":0}");
    if (load_group(&E, &L, "r2")) {
        int nb = ecount(&L, CC_EV_GROUP_INFO, "r2");
        cc_req dr = cc_chat_delete(E.c, "r2", false, true);
        i = finish(&E, &L, dr, 5000);
        CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
        WAIT(E.c, &L, ecount(&L, CC_EV_GROUP_INFO, "r2") > nb, 3000);
        CHECK_INT(cc_group_my_role(E.c, "r2", NULL, 0), CC_GROUP_ROLE_UNKNOWN);
    }
    env_down(&E);
}

/* 批量入群（邀请链接、一次拉多人）一人一条 joined：整表重拉合并，成员接口只请求一两次 */
void test_pf_reload_coalesce(void) {
    fresh();
    s_reset();
    std_routes();
    group_routes();
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !start_ws(&E, &L) || !load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    s_route("GET", "/rooms/r2/members", 200, 300, k_members_r2);
    int nmem = s_count("GET", "/rooms/r2/members");
    for (int k = 0; k < 12; k++) {
        char ev[200];
        snprintf(ev, sizeof ev,
                 "{\"type\":\"group_member_changed\",\"room_id\":\"r2\",\"member_id\":\"j%02d\",\"change_type\":\"joined\"}", k);
        s_push(ev);
    }
    WAIT(E.c, &L, role_of(&E, "j11") == CC_GROUP_ROLE_MEMBER || s_count("GET", "/rooms/r2/members") > nmem, 3000);
    idle(E.c, &L, 1500);
    int got = s_count("GET", "/rooms/r2/members") - nmem;
    CHECK(got >= 1 && got <= 2);
    /* 重拉之后的又一条：再排一次 */
    int before = s_count("GET", "/rooms/r2/members");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"r2\",\"member_id\":\"j99\",\"change_type\":\"joined\"}");
    WAIT(E.c, &L, s_count("GET", "/rooms/r2/members") > before, 3000);
    CHECK_INT(s_count("GET", "/rooms/r2/members"), before + 1);
    env_down(&E);
}

/* 重连：重拉已缓存的群（离线期间的退群服务端不广播） */
void test_pf_group_reconnect(void) {
    fresh();
    s_reset();
    std_routes();
    group_routes();
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !start_ws(&E, &L) || !load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    int nmem = s_count("GET", "/rooms/r2/members");
    /* 离线期间 u5 自己退群（没有推送） */
    s_route("GET", "/rooms/r2/members", 200, 0,
            "[{\"user_id\":\"u3\",\"username\":\"carol\",\"role\":\"owner\"},{\"user_id\":\"u1\",\"username\":\"alice\",\"role\":\"member\"},"
            "{\"user_id\":\"u4\",\"username\":\"dave\",\"role\":\"admin\"}]");
    int from = L.n;
    cc_ws_reconnect_now(E.c, CC_WS_NOW_RESUMED);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, from) >= 0 && s_count("GET", "/rooms/r2/members") > nmem &&
                      cc_group_member_role(E.c, "r2", "u5") == CC_GROUP_ROLE_NONE,
         8000);
    CHECK_INT(cc_group_member_role(E.c, "r2", "u5"), CC_GROUP_ROLE_NONE);
    CHECK_INT(cc_group_member_role(E.c, "r2", "u4"), CC_GROUP_ROLE_ADMIN);
    env_down(&E);
}

/* ---------------------------------------------------------------- 群设置与权限（GroupPolicy） */

static cc_group_policy pol(env *E) {
    cc_group_policy p;
    memset(&p, 0xab, sizeof p);
    if (cc_group_policy_get(E->c, "r2", &p) != 0) CHECK_INT(p.role, CC_GROUP_ROLE_UNKNOWN);
    return p;
}

static bool chat_listed(cc_core *c, const char *room) {
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    bool ok = false;
    for (size_t i = 0; v && i < v->count; i++)
        if (v->rows[i].chat.room_id && !strcmp(v->rows[i].chat.room_id, room)) ok = true;
    cc_chat_list_release(v);
    return ok;
}

#define K_SET(pin, inv, polls, gm, gm_until, mymute)                                                          \
    "{\"settings\":{\"room_id\":\"r2\",\"join_approval_required\":true,\"member_can_invite\":" inv               \
    ",\"member_can_add_friends\":false,\"require_admin_to_add_friends\":true,\"member_can_pin_messages\":" pin    \
    ",\"invite_requires_approval\":false,\"member_can_create_polls\":" polls ",\"member_can_contact_admins\":true," \
    "\"global_mute_enabled\":" gm ",\"global_mute_until\":" gm_until "}" mymute "}"

/* 设置接口：权限按角色 + 开关派生（同 iOS GroupPolicy）；没取到时按不知道；失败沿用；WS 就地改全员禁言再重拉；
 * 私聊不请求；退出后清空 */
void test_pf_group_policy(void) {
    fresh();
    s_reset();
    std_routes();
    group_routes();
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    static char buf[16384];
    cc_group_policy p;
    CHECK_INT(cc_group_policy_get(E.c, "r2", NULL), CC_ERR_INVALID);
    CHECK_INT(cc_group_policy_get(E.c, "r/2", &p), CC_ERR_INVALID);
    CHECK_INT(cc_group_policy_get(NULL, "r2", &p), CC_ERR_INVALID);
    if (!login(&E, &L) || !start_ws(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, chat_listed(E.c, "r1") && chat_listed(E.c, "r2"), 3000);
    /* 没加载：不知道 */
    CHECK_INT(cc_group_policy_get(E.c, "r2", &p), 1);
    CHECK_INT(p.role, CC_GROUP_ROLE_UNKNOWN);
    CHECK(!p.can_pin && !p.can_send && !p.settings_known);
    CHECK_INT(cc_message_pin_allowed(E.c, "r2"), -1);
    CHECK_INT(cc_message_pin_allowed(E.c, "r1"), 1); /* 私聊恒可 */
    CHECK_INT(cc_message_pin_allowed(E.c, "r/1"), -1);

    /* 设置接口 404（没有路由）：设置不知道 → 只看角色 */
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    CHECK_INT(s_count("GET", "/rooms/r2/settings"), 1);
    CHECK(cc_group_info_get(E.c, "r2", buf, sizeof buf) > 0 && has(buf, "\"settings\":null"));
    p = pol(&E);
    CHECK_INT(p.role, CC_GROUP_ROLE_MEMBER);
    CHECK(!p.settings_known && !p.can_manage && !p.can_pin && !p.can_invite && !p.can_create_polls);
    CHECK(p.can_send && !p.can_mention_all && !p.can_edit_info && !p.can_transfer && !p.can_dissolve);
    CHECK_INT(cc_message_pin_allowed(E.c, "r2"), -1);

    /* 允许成员置顶、发投票，不允许邀请；未禁言 */
    s_route("GET", "/rooms/r2/settings", 200, 0, K_SET("true", "false", "true", "false", "null", ""));
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    CHECK(cc_group_info_get(E.c, "r2", buf, sizeof buf) > 0);
    CHECK(has(buf, "\"settings\":{\"member_can_invite\":false,\"member_can_pin_messages\":true,"
                   "\"member_can_create_polls\":true,\"member_can_contact_admins\":true,\"member_can_add_friends\":false,"
                   "\"require_admin_to_add_friends\":true,\"join_approval_required\":true,"
                   "\"invite_requires_approval\":false,\"global_mute_enabled\":false,\"my_muted\":false,"
                   "\"global_mute_until_ms\":0,\"my_mute_until_ms\":0}"));
    p = pol(&E);
    CHECK(p.settings_known && p.member_can_pin_messages && !p.member_can_invite && p.join_approval_required);
    CHECK(p.can_pin && !p.can_invite && p.can_create_polls && p.can_send && !p.can_manage);
    CHECK_INT(cc_message_pin_allowed(E.c, "r2"), 1);

    /* 全员禁言（不限期）：普通成员不能发言；缺键按 iOS 默认（置顶不允许、邀请允许） */
    s_route("GET", "/rooms/r2/settings", 200, 0,
            "{\"settings\":{\"global_mute_enabled\":true,\"global_mute_until\":null}}");
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    p = pol(&E);
    CHECK(p.settings_known && !p.member_can_pin_messages && !p.can_pin && p.can_invite && !p.can_create_polls && !p.can_send);
    CHECK(p.member_can_add_friends && !p.member_can_contact_admins);
    CHECK_INT(cc_message_pin_allowed(E.c, "r2"), 0);
    /* 全员禁言已到期：按解除；本人被单独禁言到将来：不能发言 */
    s_route("GET", "/rooms/r2/settings", 200, 0,
            K_SET("false", "true", "false", "true", "\"2020-01-01T00:00:00Z\"",
                  ",\"my_mute\":{\"is_muted\":true,\"reason\":\"spam\",\"muted_at\":\"" T1
                  "\",\"mute_until\":\"2099-01-01T00:00:00Z\"}"));
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    p = pol(&E);
    CHECK(p.global_mute_enabled && p.global_mute_until_ms == 1577836800000LL);
    CHECK(p.my_muted && p.my_mute_until_ms == 4070908800000LL);
    CHECK(!p.can_send);
    s_route("GET", "/rooms/r2/settings", 200, 0,
            K_SET("false", "true", "false", "true", "\"2020-01-01T00:00:00Z\"",
                  ",\"my_mute\":{\"is_muted\":true,\"mute_until\":\"2020-01-01T00:00:00Z\"}"));
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    CHECK(pol(&E).can_send); /* 两种禁言都到期了 */

    /* 设置接口失败 / 格式不对：沿用上次，整体仍 DONE */
    s_route("GET", "/rooms/r2/settings", 500, 0, "{\"code\":50000,\"message\":\"x\"}");
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    p = pol(&E);
    CHECK(p.settings_known && p.my_muted && !p.member_can_pin_messages);
    s_route("GET", "/rooms/r2/settings", 200, 0, "{\"settings\":[]}");
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    p = pol(&E);
    CHECK(p.settings_known && p.my_muted);

    /* 管理员：开关不影响，禁言下也能发言；群主才能转让、解散 */
    s_route("GET", "/rooms/r2/settings", 200, 0, K_SET("false", "false", "false", "true", "null", ""));
    s_route("GET", "/rooms/r2/members", 200, 0,
            "[{\"user_id\":\"u3\",\"username\":\"carol\",\"role\":\"owner\"},{\"user_id\":\"u1\",\"username\":\"alice\","
            "\"role\":\"admin\"}]");
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    p = pol(&E);
    CHECK_INT(p.role, CC_GROUP_ROLE_ADMIN);
    CHECK(p.can_manage && p.can_pin && p.can_invite && p.can_create_polls && p.can_send && p.can_mention_all);
    CHECK(p.can_edit_info && !p.can_transfer && !p.can_dissolve);
    CHECK_INT(cc_message_pin_allowed(E.c, "r2"), 1);
    s_route("GET", "/rooms/r2/members", 200, 0,
            "[{\"user_id\":\"u1\",\"username\":\"alice\",\"role\":\"owner\"},{\"user_id\":\"u3\",\"username\":\"carol\","
            "\"role\":\"member\"}]");
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    p = pol(&E);
    CHECK(p.role == CC_GROUP_ROLE_OWNER && p.can_transfer && p.can_dissolve && p.can_send);
    /* 已不在成员里：NONE，不能置顶、不能发言 */
    s_route("GET", "/rooms/r2/members", 200, 0, "[{\"user_id\":\"u3\",\"username\":\"carol\",\"role\":\"owner\"}]");
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    p = pol(&E);
    CHECK(p.role == CC_GROUP_ROLE_NONE && !p.can_pin && !p.can_send && !p.can_invite && !p.can_create_polls);
    CHECK_INT(cc_message_pin_allowed(E.c, "r2"), 0);

    /* WS group_settings_updated：先就地改全员禁言（事件），再整表重拉取其余开关 */
    s_route("GET", "/rooms/r2/members", 200, 0, k_members_r2);
    s_route("GET", "/rooms/r2/settings", 200, 0, K_SET("false", "true", "false", "false", "null", ""));
    if (!load_group(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    CHECK(pol(&E).can_send);
    int nset = s_count("GET", "/rooms/r2/settings");
    s_route("GET", "/rooms/r2/settings", 200, 400, K_SET("true", "true", "false", "true", "null", ""));
    int nev = ecount(&L, CC_EV_GROUP_INFO, "r2");
    if (push_wait(&E, &L,
                  "{\"type\":\"group_settings_updated\",\"room_id\":\"r2\",\"global_mute_enabled\":true,"
                  "\"global_mute_reason\":null,\"global_mute_until\":null,\"global_mute_set_by\":\"u3\"}",
                  CC_EV_GROUP_INFO, "r2")) {
        p = pol(&E);
        CHECK(p.global_mute_enabled && !p.can_send && !p.member_can_pin_messages); /* 置顶开关等重拉 */
    }
    WAIT(E.c, &L, s_count("GET", "/rooms/r2/settings") > nset && ecount(&L, CC_EV_GROUP_INFO, "r2") >= nev + 2, 3000);
    CHECK_INT(s_count("GET", "/rooms/r2/settings"), nset + 1);
    p = pol(&E);
    CHECK(p.member_can_pin_messages && p.can_pin && !p.can_send);
    /* 没缓存的群：忽略 */
    int nr3 = ecount(&L, CC_EV_GROUP_INFO, "r3");
    s_push("{\"type\":\"group_settings_updated\",\"room_id\":\"r3\",\"global_mute_enabled\":false}");
    idle(E.c, &L, 200);
    CHECK_INT(ecount(&L, CC_EV_GROUP_INFO, "r3"), nr3);
    CHECK_INT(s_count("GET", "/rooms/r3/settings"), 0);

    /* 私聊不请求设置 */
    s_route("GET", "/rooms/r1", 200, 0,
            "{\"success\":true,\"room\":{\"id\":\"r1\",\"name\":\"P\",\"room_type\":\"private\",\"owner_id\":null}}");
    s_route("GET", "/rooms/r1/members", 200, 0,
            "[{\"user_id\":\"u1\",\"username\":\"alice\",\"role\":\"member\"},{\"user_id\":\"u2\",\"username\":\"bea\","
            "\"role\":\"member\"}]");
    load_group(&E, &L, "r1");
    CHECK_INT(s_count("GET", "/rooms/r1/settings"), 0);

    /* 退出：清空 */
    cc_req lo = cc_auth_logout(E.c);
    WAIT(E.c, &L, efinal(&L, lo) >= 0, 3000);
    CHECK_INT(cc_group_policy_get(E.c, "r2", &p), 1);
    CHECK(!p.settings_known && !p.can_pin);
    env_down(&E);
}

/* ---------------------------------------------------------------- 共享媒体 */

static void s_last_path(const char *prefix, char *out, size_t cap) {
    out[0] = 0;
    cc_mutex_lock(&g.mu);
    size_t pl = strlen(prefix);
    for (int i = g.nlog - 1; i >= 0; i--)
        if (!strncmp(g.log[i], prefix, pl)) {
            snprintf(out, cap, "%s", g.log[i]);
            break;
        }
    cc_mutex_unlock(&g.mu);
}

void test_pf_room_media(void) {
    fresh();
    s_reset();
    std_routes();
    s_route("GET", "/rooms/r2/media*", 200, 0,
            "{\"kind\":\"file\",\"available\":true,\"items\":[{\"message_id\":\"m1\",\"kind\":\"file\",\"file_name\":\"a.pdf\"}],"
            "\"has_more\":true,\"next_cursor\":\"MTcz-OjA_\"}");
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    CHECK(cc_room_media_load(E.c, "r2", "file", NULL, 0) == 0); /* 未登录 */
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK(cc_room_media_load(E.c, "r2", "photo", NULL, 0) == 0);
    CHECK(cc_room_media_load(E.c, "r2", NULL, NULL, 0) == 0);
    CHECK(cc_room_media_load(E.c, "r/2", "file", NULL, 0) == 0);
    CHECK(cc_room_media_load(E.c, "r2", "file", "", 0) == 0);
    CHECK(cc_room_media_load(E.c, "r2", "file", "a+b", 0) == 0);
    CHECK(cc_room_media_load(E.c, "r2", "file", NULL, -1) == 0);
    char path[300];
    cc_req r = cc_room_media_load(E.c, "r2", "file", NULL, 0);
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"next_cursor\":\"MTcz-OjA_\"") &&
          has(L.ev[i].payload, "\"file_name\":\"a.pdf\""));
    s_last_path("GET /rooms/r2/media", path, sizeof path);
    CHECK_STR(path, "GET /rooms/r2/media?kind=file&limit=50");
    r = cc_room_media_load(E.c, "r2", "media", "MTcz-OjA_", 500);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_last_path("GET /rooms/r2/media", path, sizeof path);
    CHECK_STR(path, "GET /rooms/r2/media?kind=media&limit=100&before=MTcz-OjA_");
    /* link 的游标带整条 URL，可以很长：4096 以内照常发出，超过拒绝 */
    static char cur[CC_ROOM_MEDIA_CURSOR_MAX + 2];
    for (int k = 0; k < CC_ROOM_MEDIA_CURSOR_MAX + 1; k++) cur[k] = "AbZ09-_x"[k % 8];
    cur[CC_ROOM_MEDIA_CURSOR_MAX + 1] = 0;
    CHECK(cc_room_media_load(E.c, "r2", "link", cur, 0) == 0); /* 4097 */
    cur[CC_ROOM_MEDIA_CURSOR_MAX] = 0;
    r = cc_room_media_load(E.c, "r2", "link", cur, 0); /* 4096 */
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    cur[3000] = 0;
    r = cc_room_media_load(E.c, "r2", "link", cur, 0);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_last_path("GET /rooms/r2/media", path, sizeof path);
    CHECK(has(path, "GET /rooms/r2/media?kind=link&limit=50&before=AbZ09-_x")); /* 假服务端只记前 200 字节 */
    /* e2ee 房间：available false 照常给出 */
    s_route("GET", "/rooms/r2/media*", 200, 0,
            "{\"kind\":\"media\",\"available\":false,\"unavailable_reason\":\"e2ee\",\"items\":[],\"has_more\":false,"
            "\"next_cursor\":null}");
    r = cc_room_media_load(E.c, "r2", "voice", NULL, 10);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"unavailable_reason\":\"e2ee\""));
    /* 403 / 格式不对 / 取消 */
    s_route("GET", "/rooms/r2/media*", 403, 0, "{\"code\":40301,\"message\":\"no\"}");
    r = cc_room_media_load(E.c, "r2", "link", NULL, 0);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && L.ev[i].code == 40301);
    s_route("GET", "/rooms/r2/media*", 200, 0, "{\"kind\":\"link\"}");
    r = cc_room_media_load(E.c, "r2", "link", NULL, 0);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"decoding\""));
    s_route("GET", "/rooms/r2/media*", 200, 600, "{\"kind\":\"link\",\"items\":[]}");
    int n0 = s_count("GET", "/rooms/r2/media?kind=link&limit=50");
    r = cc_room_media_load(E.c, "r2", "link", NULL, 0);
    WAIT(E.c, &L, s_count("GET", "/rooms/r2/media?kind=link&limit=50") > n0, 3000);
    CHECK(cc_cancel(E.c, r));
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"cancelled\""));
    env_down(&E);
}

/* ---------------------------------------------------------------- 桩宿主：执行期间会话变了 */

typedef struct {
    uint64_t sess;
    const char *members; /* NULL = 只有 u1 */
    char evlog[16384];   /* "kind:message:code;" */
    bool bump_in_call;
    int calls, fails, fail_kind, emits;
} stub;

static uint64_t st_session(void *ctx, char *uid, size_t cap) {
    if (uid && cap) snprintf(uid, cap, "u1");
    return ((stub *)ctx)->sess;
}
/* 路径里第 n 段（"/rooms/X/members" 第 1 段为 X） */
static void seg(const char *path, int n, char *out, size_t cap) {
    out[0] = 0;
    const char *p = path;
    for (int i = 0; i <= n; i++) {
        p = strchr(p, '/');
        if (!p) return;
        p++;
    }
    size_t k = 0;
    while (p[k] && p[k] != '/' && p[k] != '?' && k + 1 < cap) {
        out[k] = p[k];
        k++;
    }
    out[k] = 0;
}

static int st_call(void *ctx, const cc_api_req *q, cc_api_result *r) {
    stub *S = (stub *)ctx;
    S->calls++;
    memset(r, 0, sizeof *r);
    if (S->bump_in_call) S->sess++;
    static const char mem1[] = "[{\"user_id\":\"u1\",\"role\":\"member\"}]";
    static char b[60000];
    char id[64];
    seg(q->path, 1, id, sizeof id);
    if (!strcmp(q->path, "/users/presence")) { /* 回显：全部在线 */
        cj_doc *d = q->json ? cj_read(q->json, strlen(q->json), NULL) : NULL;
        const cj_val *ids = cj_obj_get(cj_doc_get_root(d), "user_ids");
        size_t len = (size_t)snprintf(b, sizeof b, "{\"presence\":[");
        for (size_t i = 0; i < cj_arr_size(ids); i++)
            len += (size_t)snprintf(b + len, sizeof b - len, "%s{\"user_id\":\"%s\",\"online\":true,\"last_seen_at\":null}", i ? "," : "",
                                    cj_get_str(cj_arr_get(ids, i)));
        snprintf(b + len, sizeof b - len, "]}");
        cj_doc_free(d);
    } else if (strstr(q->path, "/members")) {
        snprintf(b, sizeof b, "%s", S->members ? S->members : mem1);
    } else if (!strncmp(q->path, "/rooms/", 7)) {
        snprintf(b, sizeof b, "{\"room\":{\"id\":\"%s\",\"owner_id\":\"u3\"}}", id);
    } else {
        snprintf(b, sizeof b, "{\"id\":\"%s\",\"nickname\":\"x\",\"is_friend\":false}", id);
    }
    r->status = 200;
    r->doc = cj_read(b, strlen(b), NULL);
    r->payload = cj_doc_get_root(r->doc);
    return 0;
}
static void st_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    (void)req;
    stub *S = (stub *)ctx;
    S->emits++;
    size_t l = strlen(S->evlog);
    if (l + 100 < sizeof S->evlog)
        snprintf(S->evlog + l, sizeof S->evlog - l, "%u:%s:%d;", (unsigned)kind, message ? message : "", (int)code);
    free(message);
    free(payload);
}
static void st_emit_fail(void *ctx, cc_req req, const cc_api_result *r, const char *extra) {
    (void)req;
    (void)extra;
    stub *S = (stub *)ctx;
    S->fails++;
    S->fail_kind = r->fail;
}
static void st_fail_local(void *ctx, cc_req req, int fail, int code, const char *msg) {
    (void)req;
    (void)code;
    (void)msg;
    stub *S = (stub *)ctx;
    S->fails++;
    S->fail_kind = fail;
}
static bool st_enqueue(void *ctx, int kind, const char *a, int code, uint64_t sess) {
    (void)ctx;
    (void)kind;
    (void)a;
    (void)code;
    (void)sess;
    return true;
}

void test_pf_unit_session(void) {
    stub S;
    memset(&S, 0, sizeof S);
    S.sess = 5;
    cc_pf_host h = { &S, st_call, st_session, st_emit, st_emit_fail, st_fail_local, st_enqueue, NULL };
    cc_pf *pf = cc_pf_new(&h);
    CHECK(pf != NULL);
    if (!pf) return;
    /* 提交时的会话（4）已不是当前（5）：不请求、cancelled */
    cc_pf_run(pf, CC_PF_CMD_GROUP, 1, "r2", NULL, 0, 4, NULL);
    CHECK_INT(S.calls, 0);
    CHECK(S.fails == 1 && S.fail_kind == CC_FAIL_CANCELLED);
    /* 请求期间会话变了：结果不落地 */
    S.bump_in_call = true;
    cc_pf_run(pf, CC_PF_CMD_GROUP, 2, "r2", NULL, 0, 5, NULL);
    CHECK(S.calls >= 1);
    CHECK(S.fails == 2 && S.fail_kind == CC_FAIL_CANCELLED);
    CHECK_INT(cc_pf_member_role(pf, "r2", "u1"), CC_GROUP_ROLE_UNKNOWN);
    cc_pf_run(pf, CC_PF_CMD_USER, 3, "u2", NULL, 0, S.sess, NULL);
    CHECK(S.fails == 3 && S.fail_kind == CC_FAIL_CANCELLED);
    char buf[2048];
    CHECK_INT(cc_pf_user_get(pf, "u2", buf, sizeof buf), 0);
    /* 正常：落地；之后换会话的 WS 事件丢弃、换会话的写入先清空旧缓存 */
    S.bump_in_call = false;
    cc_pf_run(pf, CC_PF_CMD_GROUP, 4, "r2", NULL, 0, S.sess, NULL);
    CHECK_INT(cc_pf_member_role(pf, "r2", "u1"), CC_GROUP_ROLE_MEMBER);
    cc_pf_run(pf, CC_PF_CMD_WS, 0, "{\"room_id\":\"r2\",\"member_id\":\"u1\",\"change_type\":\"role_changed\",\"new_role\":\"admin\"}",
              NULL, CC_WSE_GROUP_MEMBER_CHANGED, S.sess - 1, NULL);
    CHECK_INT(cc_pf_member_role(pf, "r2", "u1"), CC_GROUP_ROLE_MEMBER);
    cc_pf_run(pf, CC_PF_CMD_WS, 0, "{\"room_id\":\"r2\",\"member_id\":\"u1\",\"change_type\":\"role_changed\",\"new_role\":\"admin\"}",
              NULL, CC_WSE_GROUP_MEMBER_CHANGED, S.sess, NULL);
    CHECK_INT(cc_pf_member_role(pf, "r2", "u1"), CC_GROUP_ROLE_ADMIN);
    /* 新会话还没写过缓存：旧会话的群缓存不受新会话的 WS 事件影响 */
    S.sess++;
    cc_pf_run(pf, CC_PF_CMD_WS, 0, "{\"room_id\":\"r2\",\"member_id\":\"u1\",\"change_type\":\"role_changed\",\"new_role\":\"member\"}",
              NULL, CC_WSE_GROUP_MEMBER_CHANGED, S.sess, NULL);
    CHECK_INT(cc_pf_member_role(pf, "r2", "u1"), CC_GROUP_ROLE_ADMIN);
    cc_pf_run(pf, CC_PF_CMD_USER, 5, "u2", NULL, 0, S.sess, NULL);
    CHECK(cc_pf_user_get(pf, "u2", buf, sizeof buf) > 0);
    CHECK_INT(cc_pf_member_role(pf, "r2", "u1"), CC_GROUP_ROLE_UNKNOWN); /* 旧会话的群缓存随之清空 */
    /* 未知命令 */
    int f = S.fails;
    cc_pf_run(pf, 218, 6, NULL, NULL, 0, S.sess, NULL);
    CHECK_INT(S.fails, f + 1);
    /* 成员分页上限：600 人的群，limit 0 取 50、超大取 500 */
    static char big[40000];
    size_t bl = (size_t)snprintf(big, sizeof big, "[{\"user_id\":\"u1\",\"role\":\"owner\"}");
    for (int k = 0; k < 599; k++) bl += (size_t)snprintf(big + bl, sizeof big - bl, ",{\"user_id\":\"x%03d\",\"role\":\"member\"}", k);
    snprintf(big + bl, sizeof big - bl, "]");
    S.members = big;
    cc_pf_run(pf, CC_PF_CMD_GROUP, 7, "r2", NULL, 0, S.sess, NULL);
    static char page[200000];
    size_t counts[2] = { 0, 0 };
    size_t limits[2] = { 0, 100000 };
    for (int k = 0; k < 2; k++) {
        CHECK(cc_pf_members_get(pf, "r2", 0, limits[k], page, sizeof page) > 0);
        cj_doc *d = cj_read(page, strlen(page), NULL);
        counts[k] = cj_arr_size(cj_obj_get(cj_doc_get_root(d), "items"));
        CHECK(has(page, "\"total\":600"));
        cj_doc_free(d);
    }
    CHECK_INT(counts[0], 50);
    CHECK_INT(counts[1], 500);
    S.members = NULL;
    cc_pf_reset(pf);
    CHECK_INT(cc_pf_user_get(pf, "u2", buf, sizeof buf), 0);
    CHECK(cc_pf_wants(CC_WSE_GROUP_MEMBER_CHANGED) && cc_pf_wants(CC_WSE_FRIEND_PROFILE_UPDATED) &&
          !cc_pf_wants(CC_WSE_MESSAGE));
    cc_pf_free(pf);
}

static bool st_has(stub *S, uint32_t kind, const char *msg, int code) {
    char k[100];
    snprintf(k, sizeof k, "%u:%s:%d;", (unsigned)kind, msg, code);
    return strstr(S->evlog, k) != NULL;
}

/* 缓存上限：群满 32 个时丢最久没用的（角色查询算用过）并推 CC_EV_GROUP_INFO code 1；用户资料读取算用过；
 * 在线状态满 2048 丢最旧的；内存不足时缓存保持完整（不留空槽） */
void test_pf_unit_limits(void) {
    stub S;
    memset(&S, 0, sizeof S);
    S.sess = 7;
    cc_pf_host h = { &S, st_call, st_session, st_emit, st_emit_fail, st_fail_local, st_enqueue, NULL };
    cc_pf *pf = cc_pf_new(&h);
    CHECK(pf != NULL);
    if (!pf) return;
    char id[16];
    for (int k = 0; k < PF_GROUPS_MAX; k++) {
        snprintf(id, sizeof id, "g%02d", k);
        cc_pf_run(pf, CC_PF_CMD_GROUP, 1, id, NULL, 0, S.sess, NULL);
    }
    CHECK_INT(S.fails, 0);
    for (int k = 0; k < PF_GROUPS_MAX; k++) {
        snprintf(id, sizeof id, "g%02d", k);
        CHECK_INT(cc_pf_member_role(pf, id, "u1"), CC_GROUP_ROLE_MEMBER);
    }
    /* g00 刚被查过角色（上面的循环从 g00 开始，g00 最旧）：再查一次 g00、g01 用 my_role，g02 最旧 */
    CHECK_INT(cc_pf_member_role(pf, "g00", "u1"), CC_GROUP_ROLE_MEMBER);
    CHECK_INT(cc_pf_my_role(pf, "g01", NULL, 0), CC_GROUP_ROLE_MEMBER);
    S.evlog[0] = 0;
    cc_pf_run(pf, CC_PF_CMD_GROUP, 2, "gnew", NULL, 0, S.sess, NULL);
    CHECK_INT(cc_pf_member_role(pf, "gnew", "u1"), CC_GROUP_ROLE_MEMBER);
    CHECK_INT(cc_pf_member_role(pf, "g02", "u1"), CC_GROUP_ROLE_UNKNOWN);
    CHECK_INT(cc_pf_member_role(pf, "g00", "u1"), CC_GROUP_ROLE_MEMBER);
    CHECK_INT(cc_pf_my_role(pf, "g01", NULL, 0), CC_GROUP_ROLE_MEMBER);
    CHECK(st_has(&S, CC_EV_GROUP_INFO, "g02", 1));
    CHECK(!st_has(&S, CC_EV_GROUP_INFO, "g03", 1));
    /* 内存不足：第 k 次复制字符串失败，缓存仍是 32 个完整的群（不留空槽，查询不崩） */
    int round = 0;
    for (int k = 1; k <= 6; k++) {
        snprintf(id, sizeof id, "h%02d", k);
        cc_pf_test_dup_fail = k;
        cc_pf_run(pf, CC_PF_CMD_GROUP, 3, id, NULL, 0, S.sess, NULL);
        cc_pf_test_dup_fail = 0;
        int cached = 0;
        char gid[16];
        for (int j = 0; j < PF_GROUPS_MAX; j++) {
            snprintf(gid, sizeof gid, "g%02d", j);
            if (cc_pf_member_role(pf, gid, "u1") != CC_GROUP_ROLE_UNKNOWN) cached++;
        }
        if (cc_pf_member_role(pf, "gnew", "u1") != CC_GROUP_ROLE_UNKNOWN) cached++;
        for (int j = 1; j <= k; j++) {
            snprintf(gid, sizeof gid, "h%02d", j);
            if (cc_pf_member_role(pf, gid, "u1") != CC_GROUP_ROLE_UNKNOWN) cached++;
        }
        CHECK_INT(cached, PF_GROUPS_MAX);
        round++;
    }
    CHECK_INT(round, 6);
    /* 用户资料：满 256 个，读过的不先丢 */
    char buf[2048];
    for (int k = 0; k < PF_USERS_MAX; k++) {
        snprintf(id, sizeof id, "p%03d", k);
        cc_pf_run(pf, CC_PF_CMD_USER, 4, id, NULL, 0, S.sess, NULL);
    }
    CHECK(cc_pf_user_get(pf, "p000", buf, sizeof buf) > 0); /* p000 最旧，读一次 */
    cc_pf_run(pf, CC_PF_CMD_USER, 5, "pnew", NULL, 0, S.sess, NULL);
    CHECK(cc_pf_user_get(pf, "pnew", buf, sizeof buf) > 0);
    CHECK(cc_pf_user_get(pf, "p000", buf, sizeof buf) > 0);
    CHECK_INT(cc_pf_user_get(pf, "p001", buf, sizeof buf), 0);
    /* 用户资料内存不足：同样不留空槽 */
    for (int k = 1; k <= 4; k++) {
        snprintf(id, sizeof id, "q%02d", k);
        cc_pf_test_dup_fail = k;
        cc_pf_run(pf, CC_PF_CMD_USER, 6, id, NULL, 0, S.sess, NULL);
        cc_pf_test_dup_fail = 0;
        int cached = 0;
        char uid2[16];
        for (int j = 0; j < PF_USERS_MAX; j++) {
            snprintf(uid2, sizeof uid2, "p%03d", j);
            if (cc_pf_user_get(pf, uid2, buf, sizeof buf) > 0) cached++;
        }
        if (cc_pf_user_get(pf, "pnew", buf, sizeof buf) > 0) cached++;
        for (int j = 1; j <= k; j++) {
            snprintf(uid2, sizeof uid2, "q%02d", j);
            if (cc_pf_user_get(pf, uid2, buf, sizeof buf) > 0) cached++;
        }
        CHECK_INT(cached, PF_USERS_MAX);
    }
    /* 在线状态：查 2200 个（每次 200），满 2048 后丢最旧的 */
    static char arg[200 * 12 + 16];
    for (int b = 0; b < 11; b++) {
        size_t len = (size_t)snprintf(arg, sizeof arg, "[");
        for (int k = 0; k < 200; k++) len += (size_t)snprintf(arg + len, sizeof arg - len, "%s\"o%04d\"", k ? "," : "", b * 200 + k);
        snprintf(arg + len, sizeof arg - len, "]");
        cc_pf_run(pf, CC_PF_CMD_PRESENCE, 7, NULL, arg, 0, S.sess, NULL);
    }
    cc_presence pr;
    CHECK_INT(cc_pf_presence_get(pf, "o2199", &pr), 0);
    CHECK(pr.online);
    CHECK_INT(cc_pf_presence_get(pf, "o0152", &pr), 0);
    CHECK_INT(cc_pf_presence_get(pf, "o0151", &pr), 1);
    CHECK_INT(cc_pf_presence_get(pf, "o0000", &pr), 1);
    cc_pf_free(pf);
}

/* 并发：后台线程不断加载与改成员时，界面线程读角色与分页（TSan 下检查数据竞争） */
typedef struct {
    cc_core *c;
    cc_mutex mu;
    bool stop;
    int reads;
} reader;

static bool reader_stopped(reader *R) {
    cc_mutex_lock(&R->mu);
    bool v = R->stop;
    cc_mutex_unlock(&R->mu);
    return v;
}

static void reader_main(void *u) {
    reader *R = (reader *)u;
    static char buf[16384];
    while (!reader_stopped(R)) {
        (void)cc_group_member_role(R->c, "r2", "u5");
        (void)cc_group_my_role(R->c, "r2", NULL, 0);
        (void)cc_group_members_get(R->c, "r2", 0, 0, buf, sizeof buf);
        (void)cc_group_info_get(R->c, "r2", buf, sizeof buf);
        (void)cc_user_profile_get(R->c, "u2", buf, sizeof buf);
        cc_presence pr;
        (void)cc_presence_get(R->c, "u2", &pr);
        R->reads++;
    }
}

void test_pf_concurrent(void) {
    fresh();
    s_reset();
    std_routes();
    group_routes();
    s_route("GET", "/users/u2/card", 200, 0, k_card_u2);
    s_route("GET", "/users/u2", 200, 0, k_user_u2);
    s_route("POST", "/users/presence", 200, 0, k_pres_u2);
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !start_ws(&E, &L)) {
        env_down(&E);
        return;
    }
    reader R;
    memset(&R, 0, sizeof R);
    R.c = E.c;
    cc_mutex_init(&R.mu);
    cc_thread th;
    bool started = cc_thread_start(&th, reader_main, &R) == 0;
    CHECK(started);
    cc_req last = 0;
    for (int k = 0; k < 6; k++) {
        cc_group_load(E.c, "r2");
        last = cc_user_profile_load(E.c, "u2");
        s_push(k % 2 ? "{\"type\":\"group_member_changed\",\"room_id\":\"r2\",\"member_id\":\"u5\",\"change_type\":\"role_changed\","
                       "\"new_role\":\"admin\"}"
                     : "{\"type\":\"group_member_changed\",\"room_id\":\"r2\",\"member_id\":\"u4\",\"change_type\":\"kicked\"}");
        idle(E.c, &L, 30);
    }
    finish(&E, &L, last, 5000);
    idle(E.c, &L, 200);
    cc_mutex_lock(&R.mu);
    R.stop = true;
    cc_mutex_unlock(&R.mu);
    if (started) cc_thread_join(&th);
    cc_mutex_destroy(&R.mu);
    CHECK(R.reads > 0);
    CHECK(efinal(&L, last) >= 0);
    env_down(&E);
}
