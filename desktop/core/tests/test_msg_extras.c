/* 表情回应、置顶与置顶列表、收藏、@所有人（022 T031 核心接口）：经核心 + 环回假服务端（HTTP 与 WS）驱动：
 * 回应切换（POST / DELETE query、大小写、汇总进时间线快照、失败带 server_message、缓存过期自动校正、格式不对、取回规整）、
 * WS 回应增量（去重、本人、名单完整不多减、减到 0、没缓存时合并取一次、不在窗口不取）、取消 / 换账号 / 退出、
 * 置顶（窗口与本地缓存、置顶列表就地增删、403、他端 pin_update 重取、格式不对）、收藏（offset 分页、规整、取消没收藏的、
 * 失败、换账号清空）、@所有人记号与权限判定、纯函数。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/msg_extras.h"
#include "../src/thread.h"
#include "test.h"
#include "wssrv.h"

struct cc_mx *cc_core_test_mx(cc_core *c);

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
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "mx-test", t_fixtures_dir);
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
#define THUMB "\xF0\x9F\x91\x8D"           /* 👍 */
#define HEART "\xE2\x9D\xA4\xEF\xB8\x8F"   /* ❤️ */
#define THUMB_Q "%F0%9F%91%8D"

static bool has(const char *s, const char *needle) { return s && needle && strstr(s, needle) != NULL; }

static void s_last_pre(const char *method, const char *prefix, char *out, size_t cap) {
    out[0] = 0;
    cc_mutex_lock(&g.mu);
    char key[220];
    snprintf(key, sizeof key, "%s %s", method, prefix);
    for (int i = 0; i < g.nlog; i++)
        if (strncmp(g.log[i], key, strlen(key)) == 0) snprintf(out, cap, "%s|%s", g.log[i], g.logbody[i]);
    cc_mutex_unlock(&g.mu);
}

static const char *msg(char *buf, size_t cap, const char *room, const char *id, const char *sender, const char *at) {
    snprintf(buf, cap,
             "{\"id\":\"%s\",\"room_id\":\"%s\",\"sender_id\":\"%s\",\"content\":\"c-%s\",\"message_type\":\"text\","
             "\"created_at\":\"%s\",\"is_deleted\":false,\"is_edited\":false,\"is_pinned\":false,\"status\":\"sent\","
             "\"parts\":[{\"type\":\"text\",\"text\":\"c-%s\"}]}",
             id, room, sender, id, at, id);
    return buf;
}

/* r1（私聊，对方 u2）：m1(u2) m2(u1)；r2（群） */
static void std_routes(void) {
    s_route("GET", "/chats", 200, 0,
            "[{\"room_id\":\"r1\",\"name\":\"N-r1\",\"room_type\":\"private\",\"friend_user_id\":\"u2\","
            "\"unread_count\":0,\"is_pinned\":false,\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":false},"
            "{\"room_id\":\"r2\",\"name\":\"N-r2\",\"room_type\":\"group\",\"unread_count\":0,\"is_pinned\":false,"
            "\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":false}]");
    s_route("GET", "/chats/archived", 200, 0, "[]");
    s_route("GET", "/settings/general", 200, 0,
            "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\",\"content_audit_mode\":\"plaintext\"}}");
    s_route("POST", "/auth/logout", 200, 0, "{}");
    char m[2][700], body[1600];
    snprintf(body, sizeof body, "[%s,%s]", msg(m[0], sizeof m[0], "r1", "m1", "u2", T1),
             msg(m[1], sizeof m[1], "r1", "m2", "u1", T2));
    s_route("GET", "/rooms/r1/messages?*", 200, 0, body);
    s_route("GET", "/rooms/r2/messages?*", 200, 0, "[]");
}

static bool open_room(env *E, elog *L, const char *room) {
    cc_req r = cc_timeline_open(E->c, room);
    CHECK(r != 0);
    int i = finish(E, L, r, 5000);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    return i >= 0 && L->ev[i].kind == CC_EV_DONE;
}

/* 时间线快照里某条消息：回应（"key:count:self,…"）与置顶 */
typedef struct {
    bool found, pinned;
    int64_t pinned_ms;
    char pinned_by[32];
    char rx[200];
} tlmsg;

static tlmsg tl_of(cc_core *c, const char *room, const char *id) {
    tlmsg t;
    memset(&t, 0, sizeof t);
    const cc_timeline_view *v = cc_timeline_acquire(c, room);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_message *m = &v->items[i].msg;
        if (!m->id || strcmp(m->id, id) != 0) continue;
        t.found = true;
        t.pinned = m->is_pinned;
        t.pinned_ms = m->pinned_at_ms;
        snprintf(t.pinned_by, sizeof t.pinned_by, "%s", m->pinned_by ? m->pinned_by : "");
        size_t k = 0;
        for (size_t j = 0; j < m->reaction_count && k + 40 < sizeof t.rx; j++)
            k += (size_t)snprintf(t.rx + k, sizeof t.rx - k, "%s%s:%d:%d", j ? "," : "", m->reactions[j].reaction_key,
                                  (int)m->reactions[j].count, m->reactions[j].has_self ? 1 : 0);
    }
    cc_timeline_release(v);
    return t;
}

static bool rx_eq(cc_core *c, const char *room, const char *id, const char *want) {
    tlmsg t = tl_of(c, room, id);
    return t.found && strcmp(t.rx, want) == 0;
}

static bool rx_is(cc_core *c, const char *room, const char *id, const char *want) {
    tlmsg t = tl_of(c, room, id);
    if (strcmp(t.rx, want) != 0) fprintf(stderr, "  %s/%s rx \"%s\" != \"%s\"\n", room, id, t.rx, want);
    return t.found && strcmp(t.rx, want) == 0;
}

static int ecount(const elog *L, uint32_t kind, const char *message) {
    int n = 0;
    for (int i = 0; i < L->n; i++)
        if (L->ev[i].kind == kind && (!message || !strcmp(L->ev[i].message, message))) n++;
    return n;
}

static const char *sum1(char *buf, size_t cap, const char *key, int count, const char *uids, bool self) {
    snprintf(buf, cap,
             "{\"success\":true,\"message\":\"ok\",\"summaries\":[{\"reaction_key\":\"%s\",\"count\":%d,\"user_ids\":[%s],"
             "\"has_self\":%s}]}",
             key, count, uids, self ? "true" : "false");
    return buf;
}

/* ---------------------------------------------------------------- 纯函数 */

void test_mx_pure(void) {
    CHECK(cc_text_mentions_all("@all hola"));
    CHECK(cc_text_mentions_all("hola @ALL"));
    CHECK(cc_text_mentions_all("ojo @everyone!"));
    CHECK(cc_text_mentions_all("(@here)"));
    CHECK(cc_text_mentions_all("请 @所有人 看"));
    CHECK(cc_text_mentions_all("@全体成员"));
    CHECK(cc_text_mentions_all("x @bob @all"));
    CHECK(!cc_text_mentions_all("@所有人们"));
    CHECK(!cc_text_mentions_all("所有人"));
    CHECK(!cc_text_mentions_all("mail a@all"));
    CHECK(!cc_text_mentions_all("x.@all"));
    CHECK(!cc_text_mentions_all("@allison"));
    CHECK(cc_text_mentions_all("@所有人，看"));      /* 全角标点结束 token */
    CHECK(cc_text_mentions_all("@全体成员。"));
    CHECK(cc_text_mentions_all("@all\xF0\x9F\x98\x80")); /* 表情结束 token */
    CHECK(cc_text_mentions_all("@all.x"));           /* . 不是 token 字符 */
    CHECK(!cc_text_mentions_all("@all-x"));          /* - 是 token 字符：整体 all-x */
    CHECK(!cc_text_mentions_all("@all_x"));
    CHECK(!cc_text_mentions_all("@\xC3\xA9" "all"));   /* é 是字母：éall */
    CHECK(!cc_text_mentions_all("@\xFF\xFE" "all"));   /* 坏 UTF-8 结束 token：空 token */
    /* 复核 5：与 Rust is_alphanumeric 逐字符一致（区段表） */
    CHECK(!cc_text_mentions_all("@all\xC2\xB9"));      /* ¹ U+00B9 是数字（No） */
    CHECK(!cc_text_mentions_all("@all\xC2\xAA"));      /* ª U+00AA 是字母（Lo） */
    CHECK(cc_text_mentions_all("@all\xD8\x9F"));       /* 阿拉伯问号 U+061F 是标点 */
    CHECK(!cc_text_mentions_all("@all\xE3\x80\x85"));  /* 々 U+3005 是字母（Lm） */
    CHECK(!cc_text_mentions_all("@all\xE3\x80\x87"));  /* 〇 U+3007 是数字（Nl） */
    CHECK(cc_text_mentions_all("@all\xC2\xA0x"));      /* NBSP 结束 token */
    CHECK(cc_text_mentions_all("@all\xCC\x81"));       /* 组合重音 U+0301（Mn）不是字母数字：结束 token */
    CHECK(!cc_text_mentions_all("@all\xCD\x85"));      /* U+0345（Other_Alphabetic）是字母 */
    CHECK(!cc_text_mentions_all("@"));
    CHECK(!cc_text_mentions_all(NULL));
    const char *const *keys = NULL;
    CHECK_INT((int)cc_reaction_keys(&keys), 6);
    for (int i = 0; keys && i < 6; i++) CHECK(cc_mx_reaction_key_ok(keys[i]));
    CHECK(!cc_mx_reaction_key_ok("x"));
    CHECK(!cc_mx_reaction_key_ok(NULL));
    char *p = cc_mx_pin_patch("{\"id\":\"m1\",\"is_pinned\":false,\"pinned_by\":\"old\"}", true, T2, "u1");
    CHECK(p && has(p, "\"id\":\"m1\"") && has(p, "\"is_pinned\":true") && has(p, "\"pinned_at\":\"" T2 "\"") &&
          has(p, "\"pinned_by\":\"u1\"") && !has(p, "old"));
    free(p);
    p = cc_mx_pin_patch("{\"id\":\"m1\",\"is_pinned\":true,\"pinned_at\":\"" T1 "\",\"pinned_by\":\"u2\"}", false, T2, "u1");
    CHECK(p && has(p, "\"is_pinned\":false") && !has(p, "pinned_at") && !has(p, "pinned_by"));
    free(p);
    CHECK(cc_mx_pin_patch("[1]", true, NULL, NULL) == NULL);
    p = cc_mx_with_reactions("{\"id\":\"m1\"} ", "[]");
    CHECK(p && strcmp(p, "{\"id\":\"m1\",\"reactions\":[]}") == 0);
    free(p);
    p = cc_mx_with_reactions("{}", "[1]");
    CHECK(p && strcmp(p, "{\"reactions\":[1]}") == 0);
    free(p);
    p = cc_mx_with_reactions("{\"reactions\":[9],\"id\":\"m1\"}", "[2]");
    CHECK(p && has(p, "\"reactions\":[2]") && !has(p, "[9]") && has(p, "\"id\":\"m1\""));
    free(p);
}

/* ---------------------------------------------------------------- 回应 */

/* 切换：没回应 → POST（快照带上汇总）→ 再切换 DELETE（query 传 key）→ 失败带 server_message、缓存过期自动校正 */
void test_mx_reaction_toggle(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    CHECK(rx_is(E.c, "r1", "m2", ""));
    CHECK(cc_reaction_toggle(E.c, "r1", "m2", "x") == 0);
    CHECK(cc_reaction_toggle(E.c, "r1", "local-abc", THUMB) == 0);
    CHECK(cc_reaction_toggle(E.c, "r1/x", "m2", THUMB) == 0);
    char b[600];
    s_route("POST", "/rooms/r1/messages/m2/reactions", 200, 0, sum1(b, sizeof b, THUMB, 2, "\"u2\",\"u1\"", true));
    cc_req r = cc_reaction_toggle(E.c, "R1", "M2", THUMB); /* 大写 ID 转小写 */
    CHECK(r != 0);
    int i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (i >= 0) {
        CHECK(has(L.ev[i].payload, "\"added\":true"));
        CHECK(has(L.ev[i].payload, "\"user_ids\":[\"u2\",\"u1\"]"));
    }
    char last[400];
    s_last_pre("POST", "/rooms/r1/messages/m2/reactions", last, sizeof last);
    CHECK(has(last, "\"reaction_key\":\"" THUMB "\""));
    WAIT(E.c, &L, rx_eq(E.c, "r1", "m2", THUMB ":2:1"), 2000);
    CHECK(rx_is(E.c, "r1", "m2", THUMB ":2:1"));
    CHECK(rx_is(E.c, "r1", "m1", ""));
    CHECK(efind(&L, CC_EV_REACTIONS, 0, "\"message_id\":\"m2\"", 0) >= 0);
    CHECK(cc_reactions_get(E.c, "r1", "m2", b, sizeof b) > 0 && has(b, "\"count\":2"));
    CHECK_INT(cc_reactions_get(E.c, "r1", "m1", b, sizeof b), 0);
    CHECK_INT(cc_reactions_get(E.c, "r1", "m2", b, 8), CC_ERR_TOO_BIG);
    /* 再切换：本人已有 → DELETE ?reaction_key= */
    s_route("DELETE", "/rooms/r1/messages/m2/reactions*", 200, 0,
            sum1(b, sizeof b, THUMB, 1, "\"u2\"", false));
    r = cc_reaction_toggle(E.c, "r1", "m2", THUMB);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"added\":false"));
    CHECK_INT(s_count("DELETE", "/rooms/r1/messages/m2/reactions?reaction_key=" THUMB_Q), 1);
    WAIT(E.c, &L, rx_eq(E.c, "r1", "m2", THUMB ":1:0"), 2000);
    CHECK(rx_is(E.c, "r1", "m2", THUMB ":1:0"));
    /* 失败：403 带 server_message，缓存不动 */
    s_route("POST", "/rooms/r1/messages/m2/reactions", 403, 0, "{\"code\":40301,\"message\":\"no eres miembro\"}");
    r = cc_reaction_toggle(E.c, "r1", "m2", HEART);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "no eres miembro") &&
          has(L.ev[i].payload, "\"server_message\""));
    CHECK(rx_is(E.c, "r1", "m2", THUMB ":1:0"));
    /* 缓存说本人有、服务端说没有：失败并自动 GET 校正 */
    s_route("POST", "/rooms/r1/messages/m2/reactions", 200, 0, sum1(b, sizeof b, HEART, 1, "\"u1\"", true));
    r = cc_reaction_toggle(E.c, "r1", "m2", HEART);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_route("DELETE", "/rooms/r1/messages/m2/reactions*", 400, 0, "{\"code\":42201,\"message\":\"reaccion no existe\"}");
    s_route("GET", "/rooms/r1/messages/m2/reactions", 200, 0, "{\"success\":true,\"summaries\":[]}");
    r = cc_reaction_toggle(E.c, "r1", "m2", HEART);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "reaccion no existe"));
    WAIT(E.c, &L, s_count("GET", "/rooms/r1/messages/m2/reactions") == 1 && rx_eq(E.c, "r1", "m2", ""), 3000);
    CHECK_INT(s_count("GET", "/rooms/r1/messages/m2/reactions"), 1);
    CHECK(rx_is(E.c, "r1", "m2", ""));
    /* 格式不对 */
    s_route("POST", "/rooms/r1/messages/m2/reactions", 200, 0, "{\"success\":true}");
    r = cc_reaction_toggle(E.c, "r1", "m2", THUMB);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "decoding"));
    /* 取回：不认识的 key、count 0 的去掉；顺序 count 降序、key 升序 */
    s_route("GET", "/rooms/r1/messages/m1/reactions", 200, 0,
            "{\"success\":true,\"summaries\":[{\"reaction_key\":\"" THUMB "\",\"count\":1,\"user_ids\":[\"u2\"],\"has_self\":false},"
            "{\"reaction_key\":\"zz\",\"count\":5,\"user_ids\":[],\"has_self\":false},"
            "{\"reaction_key\":\"" HEART "\",\"count\":3,\"user_ids\":[\"u1\",\"u2\",\"u3\"],\"has_self\":true},"
            "{\"reaction_key\":\"\xF0\x9F\x98\x82\",\"count\":0,\"user_ids\":[],\"has_self\":false}]}");
    r = cc_reactions_load(E.c, "r1", "m1");
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && !has(L.ev[i].payload, "zz"));
    CHECK(rx_is(E.c, "r1", "m1", HEART ":3:1," THUMB ":1:0"));
    CHECK(cc_reactions_load(E.c, "r1", NULL) == 0);
    env_down(&E);
}

/* 实时增量：已缓存的就地改（去重、本人、名单完整时不多减、减到 0 删掉）；没缓存而在窗口里 → 合并取一次 */
void test_mx_reaction_ws(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !start_ws(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    char b[600];
    s_route("GET", "/rooms/r1/messages/m2/reactions", 200, 0, sum1(b, sizeof b, THUMB, 1, "\"u2\"", false));
    cc_req r = cc_reactions_load(E.c, "r1", "m2");
    CHECK(finish(&E, &L, r, 3000) >= 0);
    CHECK(rx_is(E.c, "r1", "m2", THUMB ":1:0"));
#define RU(user, act, key, mid)                                                                                     \
    "{\"type\":\"reaction_update\",\"room_id\":\"r1\",\"message_id\":\"" mid "\",\"reaction_key\":\"" key "\","   \
    "\"user_id\":\"" user "\",\"action\":\"" act "\"}"
    s_push(RU("u3", "add", THUMB, "m2"));
    s_push(RU("u3", "add", THUMB, "m2")); /* 重复：不再 +1 */
    WAIT(E.c, &L, ecount(&L, CC_EV_REACTIONS, "r1") >= 3, 3000);
    CHECK(rx_is(E.c, "r1", "m2", THUMB ":2:0"));
    s_push(RU("u1", "add", HEART, "m2")); /* 本人其他设备 */
    WAIT(E.c, &L, rx_eq(E.c, "r1", "m2", THUMB ":2:0," HEART ":1:1"), 3000);
    CHECK(rx_is(E.c, "r1", "m2", THUMB ":2:0," HEART ":1:1"));
    s_push(RU("u9", "remove", THUMB, "m2")); /* 名单完整（2 人 = 计数）且不在里面：不减 */
    s_push(RU("u1", "remove", HEART, "m2")); /* 本人取消：减到 0 删掉 */
    WAIT(E.c, &L, rx_eq(E.c, "r1", "m2", THUMB ":2:0"), 3000);
    CHECK(rx_is(E.c, "r1", "m2", THUMB ":2:0"));
    s_push(RU("u2", "remove", THUMB, "m2"));
    s_push(RU("u3", "remove", THUMB, "m2"));
    WAIT(E.c, &L, rx_eq(E.c, "r1", "m2", ""), 3000);
    CHECK(rx_is(E.c, "r1", "m2", ""));
    /* 坏事件忽略 */
    s_push(RU("u3", "add", "zz", "m2"));
    s_push(RU("u3", "toggle", THUMB, "m2"));
    s_push("{\"type\":\"reaction_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"reaction_key\":\"" THUMB "\"}");
    /* 没缓存的 m1 在窗口里：两次推送合并成一次 GET。先用一个慢请求占住后台线程，两条推送都排在它后面，
     * 第一条排的 GET 在第二条之后执行——第二条执行时取回还没做，须合并 */
    s_route("GET", "/rooms/r1/messages/m1/reactions", 200, 400, sum1(b, sizeof b, THUMB, 2, "\"u2\",\"u3\"", false));
    s_route("GET", "/rooms/r1/messages/m2/reactions", 200, 600, "{\"success\":true,\"summaries\":[]}");
    cc_req slow = cc_reactions_load(E.c, "r1", "m2");
    WAIT(E.c, &L, s_count("GET", "/rooms/r1/messages/m2/reactions") >= 2, 3000);
    s_push(RU("u2", "add", THUMB, "m1"));
    s_push(RU("u3", "add", THUMB, "m1"));
    CHECK(finish(&E, &L, slow, 3000) >= 0);
    WAIT(E.c, &L, rx_eq(E.c, "r1", "m1", THUMB ":2:0"), 3000);
    CHECK(rx_is(E.c, "r1", "m1", THUMB ":2:0"));
    idle(E.c, &L, 200);
    CHECK_INT(s_count("GET", "/rooms/r1/messages/m1/reactions"), 1);
    CHECK_INT((int)cc_mx_test_fetch_pending(cc_core_test_mx(E.c)), 0);
    CHECK(rx_is(E.c, "r1", "m2", ""));
    /* 不在窗口里的消息：不取 */
    s_push(RU("u2", "add", THUMB, "m77"));
    idle(E.c, &L, 300);
    CHECK_INT(s_count("GET", "/rooms/r1/messages/m77/reactions"), 0);
#undef RU
    env_down(&E);
}

/* 取消、会话结束与换账号：在途切换以 CANCELLED 结束、不写缓存；换账号后缓存清空 */
void test_mx_session(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    char b[600];
    s_route("GET", "/rooms/r1/messages/m2/reactions", 200, 0, sum1(b, sizeof b, THUMB, 1, "\"u1\"", true));
    CHECK(finish(&E, &L, cc_reactions_load(E.c, "r1", "m2"), 3000) >= 0);
    CHECK(cc_reactions_get(E.c, "r1", "m2", b, sizeof b) > 0);
    /* cc_cancel */
    s_route("POST", "/rooms/r1/messages/m1/reactions", 200, 800, sum1(b, sizeof b, THUMB, 1, "\"u1\"", true));
    cc_req r = cc_reaction_toggle(E.c, "r1", "m1", THUMB);
    idle(E.c, &L, 100);
    CHECK(cc_cancel(E.c, r));
    int i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "cancelled"));
    CHECK_INT(cc_reactions_get(E.c, "r1", "m1", b, sizeof b), 0);
    /* 被动结束排在进行中的切换之后：进行中的照常完成，排在结束之后的不发请求、cancelled，结束时缓存清空 */
    r = cc_reaction_toggle(E.c, "r1", "m1", THUMB);
    WAIT(E.c, &L, s_count("POST", "/rooms/r1/messages/m1/reactions") >= 1, 3000);
    cc_req pe = cc_auth_end_passive(E.c, CC_SESSION_KICKED);
    cc_req p = cc_message_pin(E.c, "r1", "m1", true);
    cc_req f = cc_message_favorite(E.c, "r1", "m1", true);
    CHECK(pe && p && f);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    i = finish(&E, &L, p, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "cancelled"));
    i = finish(&E, &L, f, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "cancelled"));
    WAIT(E.c, &L, efinal(&L, pe) >= 0, 3000);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/m1/pin"), 0);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/m1/favorite"), 0);
    CHECK_INT(cc_reactions_get(E.c, "r1", "m1", b, sizeof b), 0);
    CHECK_INT(cc_reactions_get(E.c, "r1", "m2", b, sizeof b), 0);
    CHECK_INT((int)cc_mx_test_rx_count(cc_core_test_mx(E.c)), 0);
    /* 换账号：alice 的缓存 bob 看不到 */
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    s_route("POST", "/rooms/r1/messages/m1/reactions", 200, 0, sum1(b, sizeof b, THUMB, 1, "\"u1\"", true));
    CHECK(finish(&E, &L, cc_reaction_toggle(E.c, "r1", "m1", THUMB), 3000) >= 0);
    CHECK(cc_reactions_get(E.c, "r1", "m1", b, sizeof b) > 0);
    if (!login_as(&E, &L, "bob")) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_reactions_get(E.c, "r1", "m1", b, sizeof b), 0);
    CHECK_INT((int)cc_mx_test_rx_count(cc_core_test_mx(E.c)), 0);
    /* 退出后：命令提交不了 */
    cc_req lo = cc_auth_logout(E.c);
    finish(&E, &L, lo, 3000);
    CHECK(cc_reaction_toggle(E.c, "r1", "m2", THUMB) == 0);
    CHECK(cc_favorites_load(E.c, 0, 0) == 0);
    CHECK(cc_pinned_load(E.c, "r1") == 0);
    env_down(&E);
}

/* ---------------------------------------------------------------- 置顶 */

void test_mx_pins(void) {
    fresh();
    s_reset();
    std_routes();
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !start_ws(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    char b[4000], m2[700];
    msg(m2, sizeof m2, "r1", "m2", "u1", T2);
    /* 置顶列表：已删除的去掉 */
    snprintf(b, sizeof b,
             "[{\"id\":\"m9\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"\",\"is_deleted\":true,\"created_at\":\"" T1 "\"},"
             "{\"id\":\"m1\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"c-m1\",\"is_pinned\":true,\"created_at\":\"" T1 "\"}]");
    s_route("GET", "/rooms/r1/pinned-messages", 200, 0, b);
    char out[4000];
    CHECK_INT(cc_pinned_get(E.c, "r1", out, sizeof out), 0);
    cc_req r = cc_pinned_load(E.c, "r1");
    int i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"id\":\"m1\"") && !has(L.ev[i].payload, "m9"));
    CHECK(cc_pinned_get(E.c, "r1", out, sizeof out) > 0 && has(out, "\"id\":\"m1\"") && has(out, "loaded_at_ms"));
    CHECK(efind(&L, CC_EV_PINS, 0, "\"message_id\":null", 0) >= 0);
    /* 置顶 m2：窗口与列表都改 */
    snprintf(b, sizeof b, "{\"room_id\":\"r1\",\"is_pinned\":true,\"message\":%.*s,\"pinned_at\":\"" T2 "\",\"pinned_by\":\"u1\"}",
             (int)(strlen(m2)), m2);
    s_route("POST", "/rooms/r1/messages/m2/pin", 200, 0, b);
    r = cc_message_pin(E.c, "r1", "m2", true);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"is_pinned\":true") &&
          has(L.ev[i].payload, "\"pinned_by\":\"u1\""));
    {
        tlmsg t = tl_of(E.c, "r1", "m2");
        CHECK(t.pinned && t.pinned_ms > 0);
        CHECK_STR(t.pinned_by, "u1");
    }
    CHECK(cc_pinned_get(E.c, "r1", out, sizeof out) > 0);
    CHECK(has(out, "\"id\":\"m2\"") && has(out, "\"id\":\"m1\"") && strstr(out, "m2") < strstr(out, "\"id\":\"m1\""));
    CHECK(efind(&L, CC_EV_PINS, 0, "\"is_pinned\":true", 0) >= 0);
    /* 本地缓存（db）也改了：关掉再开，从缓存装配的那一刻就是置顶 */
    cc_timeline_close(E.c, "r1");
    s_route("GET", "/rooms/r1/messages?*", 200, 3000, "[]");
    r = cc_timeline_open(E.c, "r1");
    WAIT(E.c, &L, tl_of(E.c, "r1", "m2").found, 2000);
    CHECK(tl_of(E.c, "r1", "m2").pinned);
    CHECK(cc_cancel(E.c, r));
    finish(&E, &L, r, 4000);
    std_routes();
    CHECK(open_room(&E, &L, "r1"));
    /* 失败：403 带 server_message，本地不动 */
    s_route("DELETE", "/rooms/r1/messages/m2/pin", 403, 0, "{\"code\":40301,\"message\":\"solo admins\"}");
    r = cc_message_pin(E.c, "r1", "m2", false);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "solo admins"));
    /* 取消置顶 */
    s_route("DELETE", "/rooms/r1/messages/m2/pin", 200, 0, "{\"room_id\":\"r1\",\"is_pinned\":false}");
    r = cc_message_pin(E.c, "r1", "m2", false);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"pinned_at\":null"));
    CHECK(!tl_of(E.c, "r1", "m2").pinned);
    CHECK(cc_pinned_get(E.c, "r1", out, sizeof out) > 0 && !has(out, "\"id\":\"m2\"") && has(out, "\"id\":\"m1\""));
    /* 他端 pin_update：行改掉，已缓存的列表重取 */
    int gets = s_count("GET", "/rooms/r1/pinned-messages");
    s_push("{\"type\":\"pin_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"is_pinned\":true,\"pinned_at\":\"" T2 "\","
           "\"pinned_by\":\"u2\"}");
    WAIT(E.c, &L, tl_of(E.c, "r1", "m2").pinned && s_count("GET", "/rooms/r1/pinned-messages") > gets, 3000);
    {
        tlmsg t = tl_of(E.c, "r1", "m2");
        CHECK(t.pinned);
        CHECK_STR(t.pinned_by, "u2");
    }
    CHECK_INT(s_count("GET", "/rooms/r1/pinned-messages"), gets + 1);
    /* 没缓存列表的会话：只改行，不重取 */
    s_push("{\"type\":\"pin_update\",\"room_id\":\"r2\",\"message_id\":\"m5\",\"is_pinned\":true,\"pinned_at\":null,\"pinned_by\":null}");
    WAIT(E.c, &L, efind(&L, CC_EV_PINS, 0, "\"message_id\":\"m5\"", 0) >= 0, 3000);
    CHECK(efind(&L, CC_EV_PINS, 0, "\"message_id\":\"m5\"", 0) >= 0);
    CHECK_INT(s_count("GET", "/rooms/r2/pinned-messages"), 0);
    /* 格式不对 */
    s_route("POST", "/rooms/r1/messages/m1/pin", 200, 0, "{\"room_id\":\"r1\"}");
    r = cc_message_pin(E.c, "r1", "m1", true);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "decoding"));
    s_route("GET", "/rooms/r2/pinned-messages", 200, 0, "{\"x\":1}");
    r = cc_pinned_load(E.c, "r2");
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    CHECK_INT(cc_pinned_get(E.c, "r2", out, sizeof out), 0);
    CHECK_INT(cc_pinned_get(E.c, "r1", out, 4), CC_ERR_TOO_BIG);
    env_down(&E);
}

/* ---------------------------------------------------------------- 收藏 */

void test_mx_favorites(void) {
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
    CHECK_INT(cc_message_favorited(E.c, "m2"), -1);
    CHECK(cc_favorites_load(E.c, 101, 0) == 0);
    CHECK(cc_favorites_load(E.c, 10, -1) == 0);
    s_route("GET", "/messages/favorites*", 200, 0,
            "{\"items\":[{\"messageId\":\"m2\",\"roomId\":\"r1\",\"senderId\":\"u1\",\"content\":\"c-m2\",\"messageType\":\"text\","
            "\"messageCreatedAt\":\"" T2 "\",\"favoritedAt\":\"" T2 "\"},"
            "{\"messageId\":\"bad id\",\"roomId\":\"r1\"},"
            "{\"messageId\":\"m7\",\"roomId\":\"r2\",\"senderId\":\"u3\",\"content\":\"[图片]\",\"messageType\":\"image\","
            "\"messageCreatedAt\":\"" T1 "\",\"favoritedAt\":\"" T1 "\"}],\"total\":45}");
    cc_req r = cc_favorites_load(E.c, 20, 40);
    int i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (i >= 0) {
        const char *p = L.ev[i].payload;
        CHECK(has(p, "\"message_id\":\"m2\"") && has(p, "\"room_id\":\"r1\"") && has(p, "\"message_type\":\"image\""));
        CHECK(has(p, "\"favorited_at_ms\":") && !has(p, "bad id") && has(p, "\"total\":45"));
        CHECK(has(p, "\"next_offset\":43") && has(p, "\"has_more\":true"));
    }
    CHECK_INT(s_count("GET", "/messages/favorites?limit=20&offset=40"), 1);
    CHECK_INT(cc_message_favorited(E.c, "m2"), 1);
    CHECK_INT(cc_message_favorited(E.c, "M7"), 1);
    CHECK(efind(&L, CC_EV_FAVORITES, 0, NULL, 0) >= 0);
    /* 默认页大小；最后一页（offset + 条数 = total）has_more 为 false */
    s_route("GET", "/messages/favorites*", 200, 0,
            "{\"items\":[{\"messageId\":\"m2\",\"roomId\":\"r1\"},{\"messageId\":\"m7\",\"roomId\":\"r2\"}],\"total\":2}");
    r = cc_favorites_load(E.c, 0, 0);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"has_more\":false"));
    CHECK_INT(s_count("GET", "/messages/favorites?limit=50&offset=0"), 1);
    /* 复核 2：一条都没回、total 却更大（期间有人取消收藏等）→ has_more false，不让界面原地翻页 */
    s_route("GET", "/messages/favorites*", 200, 0, "{\"items\":[],\"total\":45}");
    r = cc_favorites_load(E.c, 20, 40);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"has_more\":false") &&
          has(L.ev[i].payload, "\"next_offset\":40"));
    /* 取消收藏 */
    s_route("DELETE", "/rooms/r1/messages/m2/favorite", 200, 0, "{\"success\":true}");
    r = cc_message_favorite(E.c, "r1", "m2", false);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"favorited\":false") &&
          has(L.ev[i].payload, "\"unchanged\":false"));
    CHECK_INT(cc_message_favorited(E.c, "m2"), 0);
    /* 取消一条没收藏的：404/40401 视为已取消 */
    s_route("DELETE", "/rooms/r1/messages/m1/favorite", 404, 0, "{\"code\":40401,\"message\":\"未收藏该消息\"}");
    r = cc_message_favorite(E.c, "r1", "m1", false);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"unchanged\":true"));
    CHECK_INT(cc_message_favorited(E.c, "m1"), 0);
    /* 收藏：404 消息不存在是失败（带 server_message），状态不动 */
    s_route("POST", "/rooms/r1/messages/m3/favorite", 404, 0, "{\"code\":40401,\"message\":\"mensaje no existe\"}");
    r = cc_message_favorite(E.c, "r1", "m3", true);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "mensaje no existe"));
    CHECK_INT(cc_message_favorited(E.c, "m3"), -1);
    /* 404 没有业务码：不是“未收藏”，按失败 */
    s_route("DELETE", "/rooms/r1/messages/m4/favorite", 404, 0, "");
    r = cc_message_favorite(E.c, "r1", "m4", false);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    s_route("POST", "/rooms/r1/messages/m2/favorite", 200, 0, "{\"success\":true}");
    r = cc_message_favorite(E.c, "r1", "m2", true);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"favorited\":true"));
    CHECK_INT(cc_message_favorited(E.c, "m2"), 1);
    CHECK(cc_message_favorite(E.c, "r1", "local-x", true) == 0);
    /* 列表格式不对 */
    s_route("GET", "/messages/favorites*", 200, 0, "{\"total\":1}");
    r = cc_favorites_load(E.c, 10, 0);
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "decoding"));
    /* 换账号清空 */
    if (!login_as(&E, &L, "bob")) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_message_favorited(E.c, "m2"), -1);
    env_down(&E);
}

/* ---------------------------------------------------------------- @所有人 */

static const char *k_room_r2 =
    "{\"success\":true,\"room\":{\"id\":\"r2\",\"name\":\"Grupo\",\"room_type\":\"group\",\"owner_id\":\"u3\"}}";

void test_mx_mention_all(void) {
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
    CHECK_INT(cc_mention_all_allowed(E.c, "r1"), 1);  /* 私聊 */
    CHECK_INT(cc_mention_all_allowed(E.c, "r2"), -1); /* 群资料没加载 */
    CHECK_INT(cc_mention_all_allowed(E.c, NULL), -1);
    s_route("GET", "/rooms/r2", 200, 0, k_room_r2);
    s_route("GET", "/rooms/r2/announcement", 404, 0, "");
    s_route("GET", "/rooms/r2/members", 200, 0,
            "[{\"user_id\":\"u3\",\"username\":\"c\",\"role\":\"owner\"},{\"user_id\":\"u1\",\"username\":\"a\",\"role\":\"member\"}]");
    cc_req r = cc_group_load(E.c, "r2");
    CHECK(finish(&E, &L, r, 3000) >= 0);
    CHECK_INT(cc_mention_all_allowed(E.c, "r2"), 0);
    s_route("GET", "/rooms/r2/members", 200, 0,
            "[{\"user_id\":\"u3\",\"username\":\"c\",\"role\":\"owner\"},{\"user_id\":\"u1\",\"username\":\"a\",\"role\":\"admin\"}]");
    r = cc_group_load(E.c, "r2");
    CHECK(finish(&E, &L, r, 3000) >= 0);
    CHECK_INT(cc_mention_all_allowed(E.c, "R2"), 1);
    s_route("GET", "/rooms/r2/members", 200, 0, "[{\"user_id\":\"u3\",\"username\":\"c\",\"role\":\"owner\"}]");
    r = cc_group_load(E.c, "r2");
    CHECK(finish(&E, &L, r, 3000) >= 0);
    CHECK_INT(cc_mention_all_allowed(E.c, "r2"), 0); /* 不在群里 */
    env_down(&E);
}
