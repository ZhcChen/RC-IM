/* 编辑消息与会话草稿（022 T030 核心接口）：编辑补丁纯函数（乱序保护）、可编辑判定与 ↑ 编辑选行、
 * 经核心 + 环回假服务端（HTTP 与 WS）驱动的端到端用例：编辑成功（窗口、缓存、会话列表预览、DONE payload、正文未变不发请求）、
 * 失败（403 / 400 带 server_message、本地不动）、参数校验、取消与会话结束、连改两次与乱序推送、他端编辑；
 * 草稿（读写、摘要与 DRAFT 位、持久化、手动退出 / 被动结束 / 换账号清除、并发写入与发布）；会话列表行的本机发送状态。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/db.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/msg_delete.h"
#include "../src/thread.h"
#include "../src/timeline.h"
#include "test.h"
#include "wssrv.h"

struct cc_db *cc_core_test_db(cc_core *c);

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
    char body[6000];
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
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "msg-edit-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
}

#define T1 "2026-12-08T10:00:01Z"
#define T2 "2026-12-08T10:00:02Z"
#define TE1 "2026-12-08T11:00:00.100000Z"
#define TE2 "2026-12-08T11:00:00.200000Z"
#define TE3 "2026-12-08T11:00:00.300000Z"

static const char *msg(char *buf, size_t cap, const char *room, const char *id, const char *sender, const char *at,
                       const char *content) {
    snprintf(buf, cap,
             "{\"id\":\"%s\",\"room_id\":\"%s\",\"sender_id\":\"%s\",\"content\":\"%s\",\"message_type\":\"text\","
             "\"created_at\":\"%s\",\"is_deleted\":false,\"is_edited\":false,\"is_pinned\":false,"
             "\"parts\":[{\"type\":\"text\",\"text\":\"%s\"}]}",
             id, room, sender, content, at, content);
    return buf;
}

/* PATCH 回执（MessageInfo）：正文与编辑时间 */
static const char *edited(char *buf, size_t cap, const char *id, const char *content, const char *at) {
    snprintf(buf, cap,
             "{\"id\":\"%s\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"content\":\"%s\",\"message_type\":\"text\","
             "\"created_at\":\"" T2 "\",\"is_deleted\":false,\"is_edited\":true,\"edited_at\":\"%s\",\"is_pinned\":false,"
             "\"status\":\"sent\",\"parts\":[{\"type\":\"text\",\"text\":\"c-m2\"}]}",
             id, content, at);
    return buf;
}

static const char *k_persist =
    "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\",\"content_audit_mode\":\"plaintext\"}}";
static const char *k_relay =
    "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"relay_only\",\"content_audit_mode\":\"plaintext\"}}";
static const char *k_e2ee =
    "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\",\"content_audit_mode\":\"e2ee\"}}";

/* r1（私聊，对方 u2）：m1(u2) m2(u1，本人，会话末条)；r2（群） */
static void std_routes(const char *settings) {
    s_route("GET", "/chats", 200, 0,
            "[{\"room_id\":\"r1\",\"name\":\"N-r1\",\"room_type\":\"private\",\"friend_user_id\":\"u2\",\"unread_count\":0,"
            "\"is_pinned\":false,\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":false,"
            "\"last_message\":{\"id\":\"m2\",\"content\":\"c-m2\",\"message_type\":\"text\",\"created_at\":\"" T2 "\","
            "\"sender_id\":\"u1\"}},"
            "{\"room_id\":\"r2\",\"name\":\"N-r2\",\"room_type\":\"group\",\"unread_count\":0,\"is_pinned\":false,"
            "\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":false}]");
    s_route("GET", "/chats/archived", 200, 0, "[]");
    s_route("GET", "/settings/general", 200, 0, settings ? settings : k_persist);
    char m[2][900], body[2000];
    snprintf(body, sizeof body, "[%s,%s]", msg(m[0], sizeof m[0], "r1", "m1", "u2", T1, "c-m1"),
             msg(m[1], sizeof m[1], "r1", "m2", "u1", T2, "c-m2"));
    s_route("GET", "/rooms/r1/messages*", 200, 0, body);
    s_route("GET", "/rooms/r2/messages*", 200, 0, "[]");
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

/* 只换核心（同一数据目录、同一假服务端）：模拟重启 */
static bool core_restart(env *E) {
    cc_core_destroy(E->c);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = E->base;
    cfg.ws_url = E->ws ? E->url : NULL;
    cfg.data_dir = g_dir;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    E->c = cc_core_create(&cfg);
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

static bool open_room(env *E, elog *L, const char *room) {
    cc_req r = cc_timeline_open(E->c, room);
    CHECK(r != 0);
    WAIT(E->c, L, efinal(L, r) >= 0, 5000);
    int i = efinal(L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    return i >= 0 && L->ev[i].kind == CC_EV_DONE;
}

static int finish(env *E, elog *L, cc_req r, int ms) {
    WAIT(E->c, L, efinal(L, r) >= 0, ms);
    return efinal(L, r);
}

static bool start_ws(env *E, elog *L) {
    CHECK_INT(cc_ws_start(E->c), 0);
    WAIT(E->c, L, efind(L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    return efind(L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0;
}

typedef struct {
    bool found, edited;
    int64_t edited_ms;
    char content[128];
} msginfo;

static msginfo tl_msg(cc_core *c, const char *room, const char *id) {
    msginfo mi;
    memset(&mi, 0, sizeof mi);
    const cc_timeline_view *v = cc_timeline_acquire(c, room);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_message *m = &v->items[i].msg;
        if (!m->id || strcmp(m->id, id) != 0) continue;
        mi.found = true;
        mi.edited = m->is_edited;
        mi.edited_ms = m->edited_at_ms;
        snprintf(mi.content, sizeof mi.content, "%s", m->content ? m->content : "");
    }
    cc_timeline_release(v);
    return mi;
}

static bool tl_is(cc_core *c, const char *room, const char *id, const char *want) {
    msginfo mi = tl_msg(c, room, id);
    if (strcmp(mi.content, want) != 0) fprintf(stderr, "  %s/%s content \"%s\" != \"%s\"\n", room, id, mi.content, want);
    return mi.found && strcmp(mi.content, want) == 0;
}

/* 会话列表行：末条预览正文、草稿摘要、标志位、本机发送状态 */
typedef struct {
    bool found;
    char last[128], draft[200];
    uint32_t flags;
    int delivery;
    int receipt;
    bool pend;
    char pend_id[64], pend_content[128], pend_sender[64];
    int pend_type;
    int64_t pend_ms;
} rowinfo;

static rowinfo row_of(cc_core *c, const char *room) {
    rowinfo ri;
    memset(&ri, 0, sizeof ri);
    ri.delivery = -1;
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_chat_row *r = &v->rows[i];
        if (!r->chat.room_id || strcmp(r->chat.room_id, room) != 0) continue;
        ri.found = true;
        snprintf(ri.last, sizeof ri.last, "%s",
                 r->chat.last_message && r->chat.last_message->content ? r->chat.last_message->content : "");
        snprintf(ri.draft, sizeof ri.draft, "%s", r->draft ? r->draft : "");
        ri.flags = r->flags;
        ri.delivery = r->last_delivery;
        ri.receipt = r->last_receipt;
        if (r->pending) {
            ri.pend = true;
            snprintf(ri.pend_id, sizeof ri.pend_id, "%s", r->pending->id ? r->pending->id : "");
            snprintf(ri.pend_content, sizeof ri.pend_content, "%s", r->pending->content ? r->pending->content : "");
            snprintf(ri.pend_sender, sizeof ri.pend_sender, "%s", r->pending->sender_id ? r->pending->sender_id : "");
            ri.pend_type = (int)r->pending->type;
            ri.pend_ms = r->pending->created_at_ms;
        }
    }
    cc_chat_list_release(v);
    return ri;
}

static bool row_last_is(cc_core *c, const char *room, const char *want) {
    rowinfo ri = row_of(c, room);
    if (strcmp(ri.last, want) != 0) fprintf(stderr, "  %s last \"%s\" != \"%s\"\n", room, ri.last, want);
    return ri.found && strcmp(ri.last, want) == 0;
}

static bool row_draft_is(cc_core *c, const char *room, const char *want) {
    rowinfo ri = row_of(c, room);
    if (strcmp(ri.draft, want) != 0) fprintf(stderr, "  %s draft \"%s\" != \"%s\"\n", room, ri.draft, want);
    return ri.found && strcmp(ri.draft, want) == 0;
}

static bool db_row(const char *acct, const char *room, const char *id, char *json_out, size_t cap) {
    cc_db *db = NULL;
    if (json_out && cap) json_out[0] = 0;
    if (cc_db_open(g_dir, acct, &db) != 0) return false;
    cc_db_msg m;
    bool hit = cc_db_msg_get(db, room, id, &m) == 0;
    if (hit) {
        if (json_out) snprintf(json_out, cap, "%s", m.json);
        cc_db_msg_clear(&m);
    }
    cc_db_close(db);
    return hit;
}

static bool has(const char *s, const char *needle) { return s && strstr(s, needle) != NULL; }

/* ---------------------------------------------------------------- 纯函数 */

void test_edit_unit_patch(void) {
    const char *row = "{\"id\":\"m2\",\"content\":\"old\",\"is_edited\":false,\"parts\":[{\"type\":\"text\",\"text\":\"old\"}]}";
    char *s = cc_tl_edit_patch(row, "new", TE2);
    CHECK(s && has(s, "\"content\":\"new\"") && has(s, "\"is_edited\":true") && has(s, "\"edited_at\":\"" TE2 "\"") &&
          has(s, "\"id\":\"m2\"") && has(s, "\"parts\":[{\"type\":\"text\",\"text\":\"old\"}]") && !has(s, "\"content\":\"old\""));
    /* 较早的编辑（乱序到达）不覆盖较晚的 */
    char *t = s ? cc_tl_edit_patch(s, "older", TE1) : NULL;
    CHECK(t == NULL);
    free(t);
    /* 同一时刻（重复推送）照样写；更晚的覆盖 */
    t = s ? cc_tl_edit_patch(s, "same", TE2) : NULL;
    CHECK(t && has(t, "\"content\":\"same\""));
    free(t);
    t = s ? cc_tl_edit_patch(s, "newer", TE3) : NULL;
    CHECK(t && has(t, "\"content\":\"newer\"") && has(t, TE3));
    free(t);
    /* 没有时间：只改正文与 is_edited，保留原 edited_at */
    t = s ? cc_tl_edit_patch(s, "x", NULL) : NULL;
    CHECK(t && has(t, "\"content\":\"x\"") && has(t, TE2));
    free(t);
    /* 正文 NULL：只标已编辑 */
    t = cc_tl_edit_patch(row, NULL, TE1);
    CHECK(t && has(t, "\"content\":\"old\"") && has(t, "\"is_edited\":true"));
    free(t);
    free(s);
    CHECK(cc_tl_edit_patch("[1]", "x", NULL) == NULL);
    CHECK(cc_tl_edit_patch("{bad", "x", NULL) == NULL);
    CHECK(cc_tl_edit_patch(NULL, "x", NULL) == NULL);
}

/* 一条测试用时间线条目 JSON */
static void item_json(char *buf, size_t cap, const char *id, const char *sender, const char *type, const char *content,
                      const char *extra) {
    snprintf(buf, cap,
             "{\"id\":\"%s\",\"room_id\":\"r1\",\"sender_id\":\"%s\",\"content\":\"%s\",\"message_type\":\"%s\","
             "\"created_at\":\"" T1 "\",\"is_deleted\":false%s}",
             id, sender, content, type, extra ? extra : "");
}

void test_edit_check(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    /* 未登录 */
    char j[16][700];
    item_json(j[0], sizeof j[0], "a0", "u1", "text", "mio", NULL);
    cc_timeline_item_in in1[1] = { { j[0], 0, CC_DELIVERY_SENT, NULL, 0 } };
    const cc_timeline_view *v = NULL;
    CHECK_INT(cc_timeline_view_create("r1", in1, 1, NULL, 1, &v), 0);
    CHECK_INT(cc_msg_edit_check(E.c, v ? &v->items[0] : NULL), CC_EDIT_DENY_NO_SESSION);
    CHECK_INT(cc_msg_edit_check(E.c, NULL), CC_EDIT_DENY_NO_SESSION);
    CHECK_INT(cc_msg_edit_check(NULL, v ? &v->items[0] : NULL), CC_EDIT_DENY_NO_SESSION);
    CHECK(cc_timeline_last_editable(E.c, v) == NULL);
    cc_timeline_release(v);
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    item_json(j[0], sizeof j[0], "a0", "u1", "text", "mio", NULL);
    item_json(j[1], sizeof j[1], "a1", "u2", "text", "ajeno", NULL);
    item_json(j[2], sizeof j[2], "local-0000", "u1", "text", "pendiente", NULL);
    item_json(j[3], sizeof j[3], "a3", "u1", "text", "fallido", NULL);
    item_json(j[4], sizeof j[4], "a4", "u1", "text", "borrado", ",\"is_deleted\":true,\"deleted_reason\":1");
    item_json(j[5], sizeof j[5], "a5", "u1", "image", "", ",\"parts\":[{\"type\":\"image\",\"key\":\"k\"}]");
    item_json(j[6], sizeof j[6], "a6", "u1", "text", "con adjunto",
              ",\"parts\":[{\"type\":\"text\",\"text\":\"con adjunto\"},{\"type\":\"file\",\"key\":\"k\",\"name\":\"a.pdf\"}]");
    item_json(j[7], sizeof j[7], "a7", "u1", "text", "encuesta",
              ",\"parts\":[{\"type\":\"text\",\"text\":\"encuesta\",\"extra\":{\"poll_id\":\"p1\"}}]");
    item_json(j[8], sizeof j[8], "a8", "u1", "text", "", ",\"encrypted_content\":\"zzz\",\"encryption_metadata\":{\"v\":1}");
    item_json(j[9], sizeof j[9], "a9", "u1", "text", " \\n\\t ", NULL);
    item_json(j[10], sizeof j[10], "a10", "u1", "mixed", "mixto", NULL);
    item_json(j[11], sizeof j[11], "a11", "u1", "weird_new_type", "x", NULL);
    item_json(j[12], sizeof j[12], "a12", "u1", "text", "retenido", ",\"is_deleted\":false,\"deleted_reason\":3");
    cc_timeline_item_in in[13];
    memset(in, 0, sizeof in);
    for (int i = 0; i < 13; i++) {
        in[i].json = j[i];
        in[i].sort_us = 1000 + i;
        in[i].delivery = CC_DELIVERY_SENT;
    }
    in[2].delivery = CC_DELIVERY_SENDING;
    in[3].delivery = CC_DELIVERY_FAILED;
    CHECK_INT(cc_timeline_view_create("r1", in, 13, NULL, 2, &v), 0);
    if (!v || v->count != 13) {
        CHECK(false);
        cc_timeline_release(v);
        env_down(&E);
        return;
    }
    static const int want[13] = { CC_EDIT_OK,         CC_EDIT_DENY_NOT_OWN,  CC_EDIT_DENY_NOT_SENT,    CC_EDIT_DENY_NOT_SENT,
                                  CC_EDIT_DENY_DELETED, CC_EDIT_DENY_TYPE,   CC_EDIT_DENY_TYPE,        CC_EDIT_DENY_TYPE,
                                  CC_EDIT_DENY_ENCRYPTED, CC_EDIT_DENY_EMPTY, CC_EDIT_DENY_TYPE,       CC_EDIT_DENY_TYPE,
                                  CC_EDIT_DENY_DELETED };
    for (int i = 0; i < 13; i++) {
        int got = cc_msg_edit_check(E.c, &v->items[i]);
        if (got != want[i]) fprintf(stderr, "  item %d (%s): got %d want %d\n", i, v->items[i].msg.id, got, want[i]);
        CHECK_INT(got, want[i]);
        CHECK(cc_msg_can_edit(E.c, &v->items[i]) == (want[i] == CC_EDIT_OK));
    }
    /* ↑ 编辑：最新的可编辑本人消息（跳过更新的不可编辑行） */
    const cc_timeline_item *last = cc_timeline_last_editable(E.c, v);
    CHECK(last == &v->items[0]);
    CHECK(cc_timeline_last_editable(E.c, NULL) == NULL);
    CHECK(cc_timeline_last_editable(NULL, v) == NULL);
    cc_timeline_release(v);
    /* 再加一条更新的可编辑消息 → 选它 */
    item_json(j[13], sizeof j[13], "a13", "u1", "text", "ultimo", NULL);
    cc_timeline_item_in in2[3] = { { j[0], 1, CC_DELIVERY_SENT, NULL, 0 },
                                   { j[13], 2, CC_DELIVERY_SENT, NULL, 0 },
                                   { j[1], 3, CC_DELIVERY_SENT, NULL, 0 } };
    CHECK_INT(cc_timeline_view_create("r1", in2, 3, NULL, 3, &v), 0);
    last = cc_timeline_last_editable(E.c, v);
    CHECK(last && last->msg.id && !strcmp(last->msg.id, "a13"));
    /* 运行模式：relay_only 与 e2ee */
    cc_auth_logout(E.c);
    idle(E.c, &L, 100);
    CHECK_INT(cc_msg_edit_check(E.c, &v->items[1]), CC_EDIT_DENY_NO_SESSION);
    s_route("GET", "/settings/general", 200, 0, k_relay);
    if (login(&E, &L)) {
        WAIT(E.c, &L, cc_msg_edit_check(E.c, &v->items[1]) == CC_EDIT_DENY_RELAY_ONLY, 3000);
        CHECK_INT(cc_msg_edit_check(E.c, &v->items[1]), CC_EDIT_DENY_RELAY_ONLY);
        CHECK(cc_timeline_last_editable(E.c, v) == NULL);
    }
    cc_auth_logout(E.c);
    idle(E.c, &L, 100);
    s_route("GET", "/settings/general", 200, 0, k_e2ee);
    if (login(&E, &L)) {
        WAIT(E.c, &L, cc_msg_edit_check(E.c, &v->items[1]) == CC_EDIT_DENY_ENCRYPTED, 3000);
        CHECK_INT(cc_msg_edit_check(E.c, &v->items[1]), CC_EDIT_DENY_ENCRYPTED);
        CHECK(cc_timeline_last_editable(E.c, v) == NULL);
        CHECK_INT((int)cc_msg_edit(E.c, "r1", "a13", "nuevo"), 0); /* 入口同样拒绝 */
    }
    /* 运行模式未知（FR-027）：不能编辑，入口拒绝 */
    cc_auth_logout(E.c);
    idle(E.c, &L, 100);
    s_route("GET", "/settings/general", 200, 0, "{\"app_name\":\"Chatly\"}"); /* 没有 message_runtime */
    CHECK(login(&E, &L));
    {
        idle(E.c, &L, 200);
        CHECK_INT(cc_msg_edit_check(E.c, &v->items[1]), CC_EDIT_DENY_MODE_UNKNOWN);
        CHECK(cc_timeline_last_editable(E.c, v) == NULL);
        CHECK_INT((int)cc_msg_edit(E.c, "r1", "a13", "nuevo"), 0);
    }
    /* 未登录时 ↑ 编辑也没有目标 */
    cc_auth_logout(E.c);
    idle(E.c, &L, 100);
    CHECK(cc_timeline_last_editable(E.c, v) == NULL);
    cc_timeline_release(v);
    env_down(&E);
}

/* ---------------------------------------------------------------- 编辑：端到端 */

void test_edit_success(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !start_ws(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    char body[1500];
    s_route("PATCH", "/rooms/r1/messages/m2", 200, 0, edited(body, sizeof body, "m2", "nuevo texto", TE2));
    cc_req r = cc_msg_edit(E.c, "r1", "m2", "  nuevo texto \n");
    CHECK(r != 0);
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (i >= 0) {
        const char *p = L.ev[i].payload;
        CHECK(has(p, "\"room_id\":\"r1\"") && has(p, "\"message_id\":\"m2\"") && has(p, "\"unchanged\":false") &&
              has(p, "\"content\":\"nuevo texto\"") && has(p, "\"edited_at\":\"" TE2 "\"") && has(p, "\"message\":{"));
    }
    char sent[500];
    s_body("PATCH", "/rooms/r1/messages/m2", 0, sent, sizeof sent);
    CHECK_STR(sent, "{\"content\":\"nuevo texto\"}");
    msginfo mi = tl_msg(E.c, "r1", "m2");
    CHECK(mi.found && mi.edited && mi.edited_ms > 0);
    CHECK_STR(mi.content, "nuevo texto");
    /* 会话列表末条预览跟着改 */
    WAIT(E.c, &L, !strcmp(row_of(E.c, "r1").last, "nuevo texto"), 3000);
    CHECK(row_last_is(E.c, "r1", "nuevo texto"));
    /* 正文没变：不发请求 */
    int before = s_count("PATCH", "/rooms/r1/messages/m2");
    r = cc_msg_edit(E.c, "r1", "m2", "nuevo texto");
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"unchanged\":true") &&
          has(L.ev[i].payload, "\"edited_at\":null") && !has(L.ev[i].payload, "\"message\""));
    CHECK_INT(s_count("PATCH", "/rooms/r1/messages/m2"), before);
    /* 服务端广播的本次编辑（同一时刻）与乱序到达的更早编辑：不回退 */
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"update_type\":\"edited\","
           "\"is_deleted\":false,\"content\":\"nuevo texto\",\"edited_at\":\"" TE2 "\"}");
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"update_type\":\"edited\","
           "\"is_deleted\":false,\"content\":\"viejo\",\"edited_at\":\"" TE1 "\"}");
    idle(E.c, &L, 400);
    CHECK(tl_is(E.c, "r1", "m2", "nuevo texto"));
    CHECK(row_last_is(E.c, "r1", "nuevo texto")); /* 会话列表预览也不回退（复核 1） */
    /* 他端编辑（更晚）：窗口与预览都换 */
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"update_type\":\"edited\","
           "\"is_deleted\":false,\"content\":\"desde otro\",\"edited_at\":\"" TE3 "\"}");
    WAIT(E.c, &L, !strcmp(tl_msg(E.c, "r1", "m2").content, "desde otro"), 3000);
    CHECK(tl_is(E.c, "r1", "m2", "desde otro"));
    WAIT(E.c, &L, !strcmp(row_of(E.c, "r1").last, "desde otro"), 3000);
    CHECK(row_last_is(E.c, "r1", "desde otro"));
    /* 缓存（关核心后读盘） */
    env_down(&E);
    char row[2000];
    CHECK(db_row("u1", "r1", "m2", row, sizeof row));
    CHECK(has(row, "\"content\":\"desde otro\"") && has(row, "\"is_edited\":true") && has(row, TE3));
}

/* 译前原文 original_text：编辑请求带 / 不带原文（不带 = 清空）、回执与窗口、缓存同步、WS 回声不冲掉、别处的新编辑让原文过期 */
static const char *tl_orig(cc_core *c, const char *room, const char *id, char *out, size_t cap) {
    out[0] = 0;
    const cc_timeline_view *v = cc_timeline_acquire(c, room);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_message *m = &v->items[i].msg;
        if (m->id && !strcmp(m->id, id) && m->original_text) snprintf(out, cap, "%s", m->original_text);
    }
    cc_timeline_release(v);
    return out;
}
static const char *edited_orig(char *buf, size_t cap, const char *content, const char *orig, const char *at) {
    snprintf(buf, cap,
             "{\"id\":\"m2\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"content\":\"%s\",\"message_type\":\"text\","
             "\"created_at\":\"" T2 "\",\"is_deleted\":false,\"is_edited\":true,\"edited_at\":\"%s\",\"is_pinned\":false,"
             "\"status\":\"sent\"%s%s%s,\"parts\":[{\"type\":\"text\",\"text\":\"%s\"}]}",
             content, at, orig ? ",\"original_text\":\"" : "", orig ? orig : "", orig ? "\"" : "", content);
    return buf;
}
void test_edit_original_text(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !start_ws(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    char body[1500], sent[500], o[200];
    /* 带原文：请求体 content = 译文、original_text = 原文；窗口与缓存同步 */
    s_route("PATCH", "/rooms/r1/messages/m2", 200, 0, edited_orig(body, sizeof body, "Hola", "你好", TE1));
    cc_req r = cc_msg_edit_ex(E.c, "r1", "m2", " Hola ", "  你好 \n");
    CHECK(r != 0);
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_body("PATCH", "/rooms/r1/messages/m2", 0, sent, sizeof sent);
    CHECK_STR(sent, "{\"content\":\"Hola\",\"original_text\":\"你好\"}");
    CHECK_STR(tl_orig(E.c, "r1", "m2", o, sizeof o), "你好");
    /* 本次编辑的 WS 回声（同一 edited_at，不带原文）：原文保留 */
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"update_type\":\"edited\","
           "\"is_deleted\":false,\"content\":\"Hola\",\"edited_at\":\"" TE1 "\"}");
    idle(E.c, &L, 400);
    CHECK_STR(tl_orig(E.c, "r1", "m2", o, sizeof o), "你好");
    CHECK(tl_is(E.c, "r1", "m2", "Hola"));
    /* 内容相同但原文变了：照常提交（不当作“没变化”） */
    int before = s_count("PATCH", "/rooms/r1/messages/m2");
    s_route("PATCH", "/rooms/r1/messages/m2", 200, 0, edited_orig(body, sizeof body, "Hola", "你好呀", TE2));
    r = cc_msg_edit_ex(E.c, "r1", "m2", "Hola", "你好呀");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"unchanged\":false"));
    CHECK_INT(s_count("PATCH", "/rooms/r1/messages/m2"), before + 1);
    CHECK_STR(tl_orig(E.c, "r1", "m2", o, sizeof o), "你好呀");
    /* 内容与原文都没变：不发请求 */
    r = cc_msg_edit_ex(E.c, "r1", "m2", "Hola", "你好呀");
    i = finish(&E, &L, r, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"unchanged\":true"));
    CHECK_INT(s_count("PATCH", "/rooms/r1/messages/m2"), before + 1);
    /* 别处更晚的编辑（WS 不带原文）：原文已过期，清掉 */
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"update_type\":\"edited\","
           "\"is_deleted\":false,\"content\":\"desde otro\",\"edited_at\":\"" TE3 "\"}");
    WAIT(E.c, &L, !strcmp(tl_msg(E.c, "r1", "m2").content, "desde otro"), 3000);
    CHECK(tl_is(E.c, "r1", "m2", "desde otro"));
    CHECK_STR(tl_orig(E.c, "r1", "m2", o, sizeof o), "");
    /* 不带原文的编辑：请求体没有 original_text（服务端据此清空），本地行也不留旧原文 */
    s_route("PATCH", "/rooms/r1/messages/m2", 200, 0, edited_orig(body, sizeof body, "sin origen", NULL, "2026-12-08T11:00:00.400000Z"));
    r = cc_msg_edit(E.c, "r1", "m2", "sin origen");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_body("PATCH", "/rooms/r1/messages/m2", 2, sent, sizeof sent);
    CHECK_STR(sent, "{\"content\":\"sin origen\"}");
    CHECK_STR(tl_orig(E.c, "r1", "m2", o, sizeof o), "");
    /* 非法原文与超长不受理 */
    CHECK(cc_msg_edit_ex(E.c, "r1", "m2", "x", "\xff") == 0);
    env_down(&E);
    /* 缓存（关核心后读盘）：编辑回执不带原文，缓存行没有 original_text */
    char row[2000];
    CHECK(db_row("u1", "r1", "m2", row, sizeof row));
    CHECK(has(row, "\"content\":\"sin origen\"") && !has(row, "original_text"));
}

void test_edit_unit_patch_original(void) {
    const char *row = "{\"id\":\"m2\",\"content\":\"old\",\"original_text\":\"viejo\",\"is_edited\":true,\"edited_at\":\"" TE2 "\"}";
    /* KEEP：原文不动 */
    char *s = cc_tl_edit_patch_ex(row, "new", TE3, CC_TL_ORIG_KEEP, NULL);
    CHECK(s && has(s, "\"original_text\":\"viejo\"") && has(s, "\"content\":\"new\""));
    free(s);
    /* SET：换成新原文 / NULL 清掉 */
    s = cc_tl_edit_patch_ex(row, "new", TE3, CC_TL_ORIG_SET, "nuevo");
    CHECK(s && has(s, "\"original_text\":\"nuevo\"") && !has(s, "viejo"));
    free(s);
    s = cc_tl_edit_patch_ex(row, "new", TE3, CC_TL_ORIG_SET, NULL);
    CHECK(s && !has(s, "original_text"));
    free(s);
    /* DROP_IF_NEWER：同一次编辑保留，更晚的清掉，更早的整体不动（返回 NULL） */
    s = cc_tl_edit_patch_ex(row, "new", TE2, CC_TL_ORIG_DROP_IF_NEWER, NULL);
    CHECK(s && has(s, "\"original_text\":\"viejo\""));
    free(s);
    s = cc_tl_edit_patch_ex(row, "new", TE3, CC_TL_ORIG_DROP_IF_NEWER, NULL);
    CHECK(s && !has(s, "original_text"));
    free(s);
    CHECK(cc_tl_edit_patch_ex(row, "older", TE1, CC_TL_ORIG_DROP_IF_NEWER, NULL) == NULL);
}

/* 窗口没打开时编辑：只改缓存里已有的行 */
void test_edit_closed_room(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    cc_timeline_close(E.c, "r1");
    char body[1500];
    s_route("PATCH", "/rooms/r1/messages/m2", 200, 0, edited(body, sizeof body, "m2", "cerrado", TE1));
    cc_req r = cc_msg_edit(E.c, "r1", "m2", "cerrado");
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"unchanged\":false"));
    /* 缓存里没有的行（m9）：服务端成功也不建 */
    s_route("PATCH", "/rooms/r1/messages/m9", 200, 0, edited(body, sizeof body, "m9", "fantasma", TE1));
    r = cc_msg_edit(E.c, "r1", "m9", "fantasma");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    env_down(&E);
    char row[2000];
    CHECK(db_row("u1", "r1", "m2", row, sizeof row) && has(row, "\"content\":\"cerrado\"") && has(row, TE1));
    CHECK(!db_row("u1", "r1", "m9", NULL, 0));
}

void test_edit_fail(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    /* 未登录 */
    CHECK(cc_msg_edit(E.c, "r1", "m2", "x") == 0);
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    /* 参数 */
    CHECK(cc_msg_edit(NULL, "r1", "m2", "x") == 0);
    CHECK(cc_msg_edit(E.c, NULL, "m2", "x") == 0);
    CHECK(cc_msg_edit(E.c, "r/1", "m2", "x") == 0);
    CHECK(cc_msg_edit(E.c, "r1", NULL, "x") == 0);
    CHECK(cc_msg_edit(E.c, "r1", "", "x") == 0);
    CHECK(cc_msg_edit(E.c, "r1", "m2?x=1", "x") == 0);
    CHECK(cc_msg_edit(E.c, "r1", "local-abc", "x") == 0);
    CHECK(cc_msg_edit(E.c, "r1", "m2", NULL) == 0);
    CHECK(cc_msg_edit(E.c, "r1", "m2", "") == 0);
    CHECK(cc_msg_edit(E.c, "r1", "m2", " \n\t\xe3\x80\x80 ") == 0); /* 含全角空格 */
    CHECK(cc_msg_edit(E.c, "r1", "m2", "\xff\xfe") == 0);
    static char big[CC_MSG_EDIT_MAX + 8];
    memset(big, 'a', CC_MSG_EDIT_MAX + 1);
    big[CC_MSG_EDIT_MAX + 1] = 0;
    CHECK(cc_msg_edit(E.c, "r1", "m2", big) == 0);
    /* 正好上限（两端空白不计）可以提交 */
    big[0] = ' ';
    big[CC_MSG_EDIT_MAX + 1] = ' ';
    big[CC_MSG_EDIT_MAX + 2] = 0;
    s_route("PATCH", "/rooms/r1/messages/m2", 400, 0,
            "{\"code\":42201,\"message\":\"relay_only 模式暂不支持编辑消息\"}");
    cc_req r = cc_msg_edit(E.c, "r1", "m2", big);
    CHECK(r != 0);
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) {
        CHECK_INT(L.ev[i].code, 42201);
        CHECK(has(L.ev[i].payload, "\"status\":400") && has(L.ev[i].payload, "\"code\":42201") &&
              has(L.ev[i].payload, "\"server_message\":\"relay_only 模式暂不支持编辑消息\""));
    }
    CHECK(tl_is(E.c, "r1", "m2", "c-m2"));
    CHECK(!tl_msg(E.c, "r1", "m2").edited);
    /* 他人消息：403 */
    s_route("PATCH", "/rooms/r1/messages/m1", 403, 0, "{\"code\":40301,\"message\":\"仅支持编辑自己发送的消息\"}");
    r = cc_msg_edit(E.c, "r1", "m1", "hack");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && L.ev[i].code == 40301 && has(L.ev[i].payload, "\"kind\":\"forbidden\"") &&
          has(L.ev[i].payload, "仅支持编辑自己发送的消息"));
    CHECK(tl_is(E.c, "r1", "m1", "c-m1"));
    /* 回执不对（ID 不符 / 不是对象）：decoding，本地不动 */
    s_route("PATCH", "/rooms/r1/messages/m2", 200, 0, "{\"id\":\"zz\",\"content\":\"otro\"}");
    r = cc_msg_edit(E.c, "r1", "m2", "otro");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"decoding\""));
    CHECK(tl_is(E.c, "r1", "m2", "c-m2"));
    /* 5xx：server，本地不动；之后恢复成功 */
    s_route("PATCH", "/rooms/r1/messages/m2", 503, 0, "{\"message\":\"busy\"}");
    r = cc_msg_edit(E.c, "r1", "m2", "otro");
    i = finish(&E, &L, r, 8000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"server\""));
    CHECK(tl_is(E.c, "r1", "m2", "c-m2"));
    char body[1500];
    s_route("PATCH", "/rooms/r1/messages/m2", 200, 0, edited(body, sizeof body, "m2", "otro", TE1));
    r = cc_msg_edit(E.c, "r1", "m2", "otro");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK(tl_is(E.c, "r1", "m2", "otro"));
    env_down(&E);
}

/* 取消（排队中 / 进行中）与会话结束：结果不落地 */
void test_edit_cancel(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    char body[1500];
    s_route("PATCH", "/rooms/r1/messages/m2", 200, 600, edited(body, sizeof body, "m2", "tarde", TE1));
    cc_req r1 = cc_msg_edit(E.c, "r1", "m2", "tarde");
    cc_req r2 = cc_msg_edit(E.c, "r1", "m2", "tarde 2"); /* 排在 r1 后面 */
    CHECK(r1 && r2);
    WAIT(E.c, &L, s_count("PATCH", "/rooms/r1/messages/m2") >= 1, 3000);
    CHECK(cc_cancel(E.c, r2)); /* 排队中 */
    CHECK(cc_cancel(E.c, r1)); /* 进行中 */
    int i1 = finish(&E, &L, r1, 5000), i2 = finish(&E, &L, r2, 5000);
    CHECK(i1 >= 0 && L.ev[i1].kind == CC_EV_FAILED && has(L.ev[i1].payload, "\"kind\":\"cancelled\""));
    CHECK(i2 >= 0 && L.ev[i2].kind == CC_EV_FAILED && has(L.ev[i2].payload, "\"kind\":\"cancelled\""));
    idle(E.c, &L, 800);
    CHECK_INT(s_count("PATCH", "/rooms/r1/messages/m2"), 1);
    CHECK(tl_is(E.c, "r1", "m2", "c-m2"));
    /* 被动结束排在进行中的编辑之后：进行中的照常完成并落地（服务端已改）；结束之后才轮到的编辑不发请求、以 cancelled 结束 */
    cc_req r3 = cc_msg_edit(E.c, "r1", "m2", "tarde");
    WAIT(E.c, &L, s_count("PATCH", "/rooms/r1/messages/m2") >= 2, 3000);
    cc_req pe = cc_auth_end_passive(E.c, CC_SESSION_KICKED);
    cc_req r4 = cc_msg_edit(E.c, "r1", "m2", "nunca");
    CHECK(pe != 0 && r4 != 0);
    int i3 = finish(&E, &L, r3, 5000), i4 = finish(&E, &L, r4, 5000);
    CHECK(i3 >= 0 && L.ev[i3].kind == CC_EV_DONE);
    CHECK(i4 >= 0 && L.ev[i4].kind == CC_EV_FAILED && has(L.ev[i4].payload, "\"kind\":\"cancelled\""));
    WAIT(E.c, &L, efinal(&L, pe) >= 0, 3000);
    idle(E.c, &L, 300);
    CHECK_INT(s_count("PATCH", "/rooms/r1/messages/m2"), 2);
    env_down(&E);
    char row[2000];
    CHECK(db_row("u1", "r1", "m2", row, sizeof row) && has(row, "\"content\":\"tarde\"") && !has(row, "nunca"));
}

/* 桩宿主：执行时会话已变、请求期间会话结束（令牌刷新被拒）——都不落地、不改会话列表 */
typedef struct {
    uint64_t sess;
    bool end_in_call, ok_in_call;
    int calls, fails, fail_kind, emits, edits;
} stub;

static uint64_t st_session(void *ctx, char *uid, size_t cap) {
    if (uid && cap) snprintf(uid, cap, "u1");
    return ((stub *)ctx)->sess;
}
static int st_call(void *ctx, const cc_api_req *q, cc_api_result *r) {
    (void)q;
    stub *S = (stub *)ctx;
    S->calls++;
    memset(r, 0, sizeof *r);
    if (S->end_in_call) S->sess++;
    if (S->ok_in_call) { /* 服务端已改成功，但请求期间会话变了 */
        static const char k[] = "{\"id\":\"m1\",\"room_id\":\"r1\",\"content\":\"x\",\"edited_at\":\"2026-12-08T11:00:00Z\"}";
        r->status = 200;
        r->doc = cj_read(k, sizeof k - 1, NULL);
        r->payload = cj_doc_get_root(r->doc);
        return 0;
    }
    r->fail = CC_FAIL_CANCELLED;
    return -1;
}
static void st_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    (void)kind;
    (void)req;
    (void)code;
    ((stub *)ctx)->emits++;
    free(message);
    free(payload);
}
static void st_emit_fail(void *ctx, cc_req req, const cc_api_result *r, const char *extra) {
    (void)req;
    (void)extra;
    ((stub *)ctx)->fails++;
    ((stub *)ctx)->fail_kind = r->fail;
}
static void st_fail_local(void *ctx, cc_req req, int fail, int code, const char *msg) {
    (void)req;
    (void)code;
    (void)msg;
    ((stub *)ctx)->fails++;
    ((stub *)ctx)->fail_kind = fail;
}
static void st_edited(void *ctx, uint64_t sess, const char *room, const char *id, const char *content, const char *at) {
    (void)sess;
    (void)room;
    (void)id;
    (void)content;
    (void)at;
    ((stub *)ctx)->edits++;
}

void test_edit_unit_session(void) {
    stub S;
    memset(&S, 0, sizeof S);
    S.sess = 2;
    cc_md_host h;
    memset(&h, 0, sizeof h);
    h.ctx = &S;
    h.call = st_call;
    h.session = st_session;
    h.emit = st_emit;
    h.emit_fail = st_emit_fail;
    h.fail_local = st_fail_local;
    h.edited = st_edited;
    cc_md *md = cc_md_new(&h);
    CHECK(md != NULL);
    /* 提交时的会话已不是当前会话：不发请求 */
    cc_md_run(md, CC_MD_CMD_EDIT, 7, "r1", "{\"id\":\"m1\",\"content\":\"x\"}", 0, 1, NULL);
    CHECK_INT(S.calls, 0);
    CHECK_INT(S.fails, 1);
    CHECK_INT(S.fail_kind, CC_FAIL_CANCELLED);
    /* 参数在执行时再校验 */
    cc_md_run(md, CC_MD_CMD_EDIT, 8, "r1", "{\"id\":\"local-1\",\"content\":\"x\"}", 0, 2, NULL);
    cc_md_run(md, CC_MD_CMD_EDIT, 9, "r1", "{\"id\":\"m1\",\"content\":\"\"}", 0, 2, NULL);
    cc_md_run(md, CC_MD_CMD_EDIT, 10, "r1", "{", 0, 2, NULL);
    cc_md_run(md, CC_MD_CMD_EDIT, 11, "r1", NULL, 0, 2, NULL);
    cc_md_run(md, CC_MD_CMD_EDIT, 12, "r/1", "{\"id\":\"m1\",\"content\":\"x\"}", 0, 2, NULL);
    CHECK_INT(S.calls, 0);
    CHECK_INT(S.fails, 6);
    CHECK_INT(S.fail_kind, CC_FAIL_UNKNOWN);
    /* 请求期间会话结束：cancelled，不改会话列表 */
    S.end_in_call = true;
    cc_md_run(md, CC_MD_CMD_EDIT, 13, "r1", "{\"id\":\"m1\",\"content\":\"x\"}", 0, 2, NULL);
    CHECK_INT(S.calls, 1);
    CHECK_INT(S.fails, 7);
    CHECK_INT(S.fail_kind, CC_FAIL_CANCELLED);
    CHECK_INT(S.edits, 0);
    CHECK_INT(S.emits, 0);
    /* 请求成功返回时会话已结束：不落地、不发 DONE，以 cancelled 结束 */
    S.ok_in_call = true;
    S.fail_kind = 0;
    cc_md_run(md, CC_MD_CMD_EDIT, 14, "r1", "{\"id\":\"m1\",\"content\":\"x\"}", 0, 3, NULL);
    CHECK_INT(S.calls, 2);
    CHECK_INT(S.fails, 8);
    CHECK_INT(S.fail_kind, CC_FAIL_CANCELLED);
    CHECK_INT(S.edits, 0);
    CHECK_INT(S.emits, 0);
    cc_md_free(md);
}

/* 连改两次（回执先后与推送乱序）、并发的他端推送：最终为最后一次 */
void test_edit_concurrent(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !start_ws(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    char body[1500];
    s_route("PATCH", "/rooms/r1/messages/m2", 200, 50, edited(body, sizeof body, "m2", "uno", TE1));
    cc_req a = cc_msg_edit(E.c, "r1", "m2", "uno");
    int ia = finish(&E, &L, a, 5000);
    CHECK(ia >= 0 && L.ev[ia].kind == CC_EV_DONE);
    s_route("PATCH", "/rooms/r1/messages/m2", 200, 50, edited(body, sizeof body, "m2", "dos", TE2));
    cc_req b = cc_msg_edit(E.c, "r1", "m2", "dos");
    /* 第一次编辑的推送在第二次回执前后到达 */
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"update_type\":\"edited\","
           "\"is_deleted\":false,\"content\":\"uno\",\"edited_at\":\"" TE1 "\"}");
    int ib = finish(&E, &L, b, 5000);
    CHECK(ib >= 0 && L.ev[ib].kind == CC_EV_DONE);
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"update_type\":\"edited\","
           "\"is_deleted\":false,\"content\":\"uno\",\"edited_at\":\"" TE1 "\"}");
    idle(E.c, &L, 400);
    CHECK(tl_is(E.c, "r1", "m2", "dos"));
    CHECK(row_last_is(E.c, "r1", "dos")); /* 第一次编辑的广播晚到：预览不回退（复核 1） */
    /* 晚到的新建广播（WS message，不带编辑）不回退已编辑的行；撤回后的晚到广播不复活 */
    s_push("{\"type\":\"message\",\"message_id\":\"m2\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"content\":\"c-m2\","
           "\"message_type\":\"text\",\"timestamp\":\"" T2 "\"}");
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m1\",\"update_type\":\"deleted\","
           "\"is_deleted\":true,\"deleted_reason\":1,\"deleted_by\":\"u2\",\"deleted_at\":\"" TE1 "\"}");
    s_push("{\"type\":\"message\",\"message_id\":\"m1\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"c-m1\","
           "\"message_type\":\"text\",\"timestamp\":\"" T1 "\"}");
    idle(E.c, &L, 500);
    CHECK(tl_is(E.c, "r1", "m2", "dos"));
    CHECK(tl_msg(E.c, "r1", "m2").edited);
    {
        const cc_timeline_view *v = cc_timeline_acquire(E.c, "r1");
        bool del = false;
        for (size_t k = 0; v && k < v->count; k++)
            if (v->items[k].msg.id && !strcmp(v->items[k].msg.id, "m1")) del = v->items[k].msg.is_deleted;
        cc_timeline_release(v);
        CHECK(del);
    }
    /* 末条已删除（服务端预览带 is_deleted）：晚到的编辑广播不把原文写回预览（复核 1） */
    s_route("GET", "/chats", 200, 0,
            "[{\"room_id\":\"r1\",\"name\":\"N-r1\",\"room_type\":\"private\",\"friend_user_id\":\"u2\",\"unread_count\":0,"
            "\"is_pinned\":false,\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":false,"
            "\"last_message\":{\"id\":\"m2\",\"content\":\"\",\"is_deleted\":true,\"message_type\":\"text\","
            "\"created_at\":\"" T2 "\",\"sender_id\":\"u1\"}}]");
    uint64_t g0 = cc_chat_list_generation(E.c);
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"update_type\":\"deleted\","
           "\"is_deleted\":true,\"deleted_reason\":1,\"deleted_by\":\"u1\",\"deleted_at\":\"" TE3 "\"}");
    WAIT(E.c, &L, cc_chat_list_generation(E.c) != g0, 3000);
    idle(E.c, &L, 300);
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"update_type\":\"edited\","
           "\"is_deleted\":false,\"content\":\"zombie\",\"edited_at\":\"2026-12-08T12:00:00Z\"}");
    idle(E.c, &L, 400);
    CHECK(!row_last_is(E.c, "r1", "zombie"));
    /* 多条命令并发提交（不同消息与同一消息），全部以终态结束 */
    s_route("PATCH", "/rooms/r1/messages/m1", 403, 0, "{\"code\":40301,\"message\":\"no\"}");
    cc_req rs[12];
    for (int k = 0; k < 12; k++) rs[k] = cc_msg_edit(E.c, "r1", k % 2 ? "m1" : "m2", k % 3 ? "dos" : "tres");
    for (int k = 0; k < 12; k++) {
        CHECK(rs[k] != 0);
        CHECK(finish(&E, &L, rs[k], 5000) >= 0);
    }
    env_down(&E);
}

/* 复核 4：已撤回 / 删除的行不被编辑结果写回原文（补丁函数与命令落地两处） */
void test_edit_deleted_patch(void) {
    const char *del = "{\"id\":\"m2\",\"content\":\"\",\"is_deleted\":true,\"deleted_reason\":1}";
    char *t = cc_tl_edit_patch(del, "revivido", TE2);
    CHECK(t == NULL);
    free(t);
    const char *ret = "{\"id\":\"m2\",\"content\":\"orig\",\"is_deleted\":false,\"deleted_reason\":3}"; /* 保留原文的占位 */
    t = cc_tl_edit_patch(ret, "revivido", TE2);
    CHECK(t == NULL);
    free(t);
    const char *ok = "{\"id\":\"m2\",\"content\":\"orig\",\"is_deleted\":false,\"deleted_reason\":0}";
    t = cc_tl_edit_patch(ok, "nuevo", TE2);
    CHECK(t && has(t, "\"content\":\"nuevo\""));
    free(t);
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !start_ws(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    /* 他端撤回了 m2，随后本机迟到的编辑回执成功 */
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"update_type\":\"deleted\","
           "\"is_deleted\":true,\"deleted_reason\":1,\"deleted_by\":\"u1\",\"deleted_at\":\"" TE1 "\"}");
    WAIT(E.c, &L, !tl_is(E.c, "r1", "m2", "c-m2"), 3000);
    char body[1500];
    s_route("PATCH", "/rooms/r1/messages/m2", 200, 0, edited(body, sizeof body, "m2", "revivido", TE2));
    cc_req r = cc_msg_edit(E.c, "r1", "m2", "revivido");
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    idle(E.c, &L, 300);
    msginfo mi = tl_msg(E.c, "r1", "m2");
    CHECK(mi.found && strcmp(mi.content, "revivido") != 0 && !mi.edited);
    CHECK(!row_last_is(E.c, "r1", "revivido"));
    env_down(&E);
}

/* 复核 5：不在窗口里的行（被挤出窗口）收到晚到的新建广播：缓存里已编辑的内容不回退 */
void test_edit_out_of_window(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !start_ws(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    char body[1500];
    s_route("PATCH", "/rooms/r1/messages/m1", 200, 0, edited(body, sizeof body, "m1", "editado", TE1));
    cc_req r = cc_msg_edit(E.c, "r1", "m1", "editado");
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    /* 窗口只留 2 条：新消息 m3 把 m1 挤出窗口（缓存里还在） */
    cc_tl_test_limits(0, 2, 0, 0, 0);
    s_push("{\"type\":\"message\",\"message_id\":\"m3\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"c-m3\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-08T10:00:03Z\"}");
    WAIT(E.c, &L, !tl_msg(E.c, "r1", "m1").found && tl_msg(E.c, "r1", "m3").found, 3000);
    CHECK(!tl_msg(E.c, "r1", "m1").found);
    /* m1 的新建广播晚到（原文、未编辑） */
    s_push("{\"type\":\"message\",\"message_id\":\"m1\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"c-m1\","
           "\"message_type\":\"text\",\"timestamp\":\"" T1 "\"}");
    idle(E.c, &L, 500);
    cc_tl_test_reset_limits();
    env_down(&E);
    char row[2000];
    CHECK(db_row("u1", "r1", "m1", row, sizeof row) && has(row, "\"content\":\"editado\"") && has(row, TE1));
}

/* ---------------------------------------------------------------- 草稿 */

void test_draft_basic(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    char buf[300];
    /* 未登录 */
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "x"), CC_ERR_CLOSED);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), CC_ERR_CLOSED);
    CHECK_INT(cc_draft_set(NULL, cc_draft_epoch(NULL), "r1", "x"), CC_ERR_INVALID);
    CHECK_INT(cc_draft_get(NULL, "r1", buf, sizeof buf, NULL), CC_ERR_INVALID);
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r1").found, 3000);
    uint64_t g0 = cc_chat_list_generation(E.c);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), 0);
    CHECK_STR(buf, "");
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "  hola\nmundo  "), 0);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), (int)strlen("  hola\nmundo  "));
    CHECK_STR(buf, "  hola\nmundo  "); /* 原样保存 */
    WAIT(E.c, &L, cc_chat_list_generation(E.c) != g0 && (row_of(E.c, "r1").flags & CC_CHAT_ROW_DRAFT), 3000);
    rowinfo ri = row_of(E.c, "r1");
    CHECK(ri.flags & CC_CHAT_ROW_DRAFT);
    CHECK_STR(ri.draft, "hola");
    CHECK(!(row_of(E.c, "r2").flags & CC_CHAT_ROW_DRAFT));
    /* 相同内容不重新发布 */
    uint64_t g1 = cc_chat_list_generation(E.c);
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "  hola\nmundo  "), 0);
    idle(E.c, &L, 150);
    CHECK_INT(cc_chat_list_generation(E.c), g1);
    /* 复核 3：全文变了但摘要（首个非空行）没变：不重新发布；摘要变了才发布 */
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "  hola\nmundo cambiado"), 0);
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "\n hola \n otra linea"), 0);
    idle(E.c, &L, 150);
    CHECK_INT(cc_chat_list_generation(E.c), g1);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), (int)strlen("\n hola \n otra linea"));
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "  hola\nmundo  "), 0);
    idle(E.c, &L, 150);
    CHECK_INT(cc_chat_list_generation(E.c), g1);
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "hola!\nmundo"), 0);
    WAIT(E.c, &L, row_draft_is(E.c, "r1", "hola!"), 3000);
    CHECK(row_draft_is(E.c, "r1", "hola!"));
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "  hola\nmundo  "), 0);
    WAIT(E.c, &L, row_draft_is(E.c, "r1", "hola"), 3000);
    g1 = cc_chat_list_generation(E.c);
    /* 复核 7：只有零宽空格（U+200B）与空白的草稿等同删除（同 cc_utf8_trim_space） */
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r2", "\xe2\x80\x8b \xe2\x80\x8b"), 0);
    CHECK_INT(cc_draft_get(E.c, "r2", buf, sizeof buf, NULL), 0);
    idle(E.c, &L, 150);
    CHECK_INT(cc_chat_list_generation(E.c), g1);
    /* 缓冲不够 */
    char tiny[4];
    CHECK_INT(cc_draft_get(E.c, "r1", tiny, sizeof tiny, NULL), CC_ERR_TOO_BIG);
    CHECK_STR(tiny, "");
    /* 边界：缓冲正好等于长度（放不下结尾 0）不够，多 1 字节够 */
    {
        size_t dl = strlen("  hola\nmundo  ");
        char edge[32];
        memset(edge, 'z', sizeof edge);
        CHECK_INT(cc_draft_get(E.c, "r1", edge, dl, NULL), CC_ERR_TOO_BIG);
        CHECK_STR(edge, "");
        CHECK_INT(cc_draft_get(E.c, "r1", edge, dl + 1, NULL), (int)dl);
        CHECK_STR(edge, "  hola\nmundo  ");
    }
    CHECK_INT(cc_draft_get(E.c, "r1", NULL, 0, NULL), CC_ERR_INVALID);
    /* 参数 */
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "", "x"), CC_ERR_INVALID);
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r/1", "x"), CC_ERR_INVALID);
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), NULL, "x"), CC_ERR_INVALID);
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r2", "\xc3\x28"), CC_ERR_INVALID);
    char *huge = malloc(CC_DRAFT_MAX + 2);
    if (huge) {
        memset(huge, 'b', CC_DRAFT_MAX + 1);
        huge[CC_DRAFT_MAX + 1] = 0;
        CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r2", huge), CC_ERR_TOO_BIG);
        huge[CC_DRAFT_MAX] = 0;
        CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r2", huge), 0);
        CHECK_INT(cc_draft_get(E.c, "r2", buf, sizeof buf, NULL), CC_ERR_TOO_BIG);
        CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r2", NULL), 0);
        free(huge);
    }
    CHECK_INT(cc_draft_get(E.c, "r2", buf, sizeof buf, NULL), 0);
    /* 列表里没有的会话也可以存 */
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r-unknown", "solo"), 0);
    /* 持久化：重启同一账号后恢复，列表照样带草稿 */
    idle(E.c, &L, 100);
    if (!core_restart(&E)) {
        env_down(&E);
        return;
    }
    L.n = 0;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), (int)strlen("  hola\nmundo  "));
    CHECK_INT(cc_draft_get(E.c, "r-unknown", buf, sizeof buf, NULL), 4);
    WAIT(E.c, &L, row_of(E.c, "r1").flags & CC_CHAT_ROW_DRAFT, 3000);
    CHECK(row_draft_is(E.c, "r1", "hola"));
    /* 空白 / NULL 等同删除 */
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", " \n\xe3\x80\x80\t"), 0);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), 0);
    WAIT(E.c, &L, !(row_of(E.c, "r1").flags & CC_CHAT_ROW_DRAFT), 3000);
    CHECK(!(row_of(E.c, "r1").flags & CC_CHAT_ROW_DRAFT));
    CHECK(row_draft_is(E.c, "r1", ""));
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r-unknown", NULL), 0);
    CHECK_INT(cc_draft_get(E.c, "r-unknown", buf, sizeof buf, NULL), 0);
    env_down(&E);
}

/* 手动退出、被动结束、换账号：清掉该账号的草稿（与 iOS ChatDraftStore 一致）；被动结束保留消息缓存 */
void test_draft_lifecycle(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    char buf[100];
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    /* 手动退出 */
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "uno"), 0);
    cc_req lo = cc_auth_logout(E.c);
    WAIT(E.c, &L, efinal(&L, lo) >= 0, 3000);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), CC_ERR_CLOSED);
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "tras salir"), CC_ERR_CLOSED);
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), 0);
    /* 被动结束：草稿删、消息缓存留 */
    if (!open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "dos"), 0);
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r2", "dos-b"), 0);
    cc_req pe = cc_auth_end_passive(E.c, CC_SESSION_KICKED);
    WAIT(E.c, &L, efinal(&L, pe) >= 0, 3000);
    CHECK(efind(&L, CC_EV_SESSION_ENDED, 0, NULL, 0) >= 0);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), CC_ERR_CLOSED);
    idle(E.c, &L, 200);
    CHECK(db_row("u1", "r1", "m2", NULL, 0)); /* 账号数据已关闭，可以直接打开核对 */
    {
        cc_db *db = NULL;
        CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
        CHECK_INT(cc_db_drafts_count(db), 0);
        cc_db_close(db);
    }
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    uint64_t ea = 0;
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, &ea), 0);
    CHECK(ea != 0 && ea == cc_draft_epoch(E.c));
    CHECK_INT(cc_draft_get(E.c, "r2", buf, sizeof buf, NULL), 0);
    /* 换账号（没退出就登录 bob）：bob 看不到 alice 的草稿，alice 的随被动收尾删除 */
    CHECK_INT(cc_draft_set(E.c, ea, "r1", "de alice"), 0);
    if (!login_as(&E, &L, "bob")) {
        env_down(&E);
        return;
    }
    cc_session_info si;
    cc_session_get(E.c, &si);
    CHECK_STR(si.user_id, "u9");
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), 0);
    /* 复核 2：alice 界面迟到的写入（拿的还是 alice 的代次）不落进 bob 的库；两人同在 r1 */
    CHECK(cc_draft_epoch(E.c) != ea);
    CHECK_INT(cc_draft_set(E.c, ea, "r1", "tarde de alice"), CC_ERR_ABORTED);
    CHECK_INT(cc_draft_set(E.c, ea, "r1", NULL), CC_ERR_ABORTED);
    CHECK_INT(cc_draft_set(E.c, 0, "r1", "x"), CC_ERR_ABORTED);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), 0);
    CHECK(!(row_of(E.c, "r1").flags & CC_CHAT_ROW_DRAFT));
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "de bob"), 0);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), 6);
    uint64_t eb = cc_draft_epoch(E.c);
    if (!login_as(&E, &L, "alice")) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), 0);
    CHECK_INT(cc_draft_set(E.c, eb, "r1", "tarde de bob"), CC_ERR_ABORTED);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), 0);
    /* 同一账号被动结束后重登：代次也变，旧界面迟到的写入不复活已清掉的草稿 */
    uint64_t e1 = cc_draft_epoch(E.c);
    cc_req pe2 = cc_auth_end_passive(E.c, CC_SESSION_KICKED);
    WAIT(E.c, &L, efinal(&L, pe2) >= 0, 3000);
    CHECK_INT(cc_draft_epoch(E.c), 0);
    CHECK_INT(cc_draft_set(E.c, e1, "r1", "x"), CC_ERR_CLOSED);
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK(cc_draft_epoch(E.c) != e1);
    CHECK_INT(cc_draft_set(E.c, e1, "r1", "revive"), CC_ERR_ABORTED);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), 0);
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "nuevo"), 0);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), 5);
    env_down(&E);
}

/* 并发：界面线程连续写草稿，同时后台不停同步与发布（TSan 覆盖草稿镜像与发布线程） */
typedef struct {
    cc_core *c;
    cc_mutex mu;
    bool stop;
} spin_ctx;

static bool spin_stopped(spin_ctx *s) {
    cc_mutex_lock(&s->mu);
    bool v = s->stop;
    cc_mutex_unlock(&s->mu);
    return v;
}

static void reader(void *p) {
    spin_ctx *s = (spin_ctx *)p;
    while (!spin_stopped(s)) {
        const cc_chat_list_view *v = cc_chat_list_acquire(s->c);
        for (size_t i = 0; v && i < v->count; i++)
            if (v->rows[i].draft) (void)strlen(v->rows[i].draft);
        cc_chat_list_release(v);
        cc_sleep_ms(1);
    }
}

void test_draft_concurrent(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    spin_ctx sc;
    sc.c = E.c;
    sc.stop = false;
    cc_mutex_init(&sc.mu);
    cc_thread th;
    bool started = cc_thread_start(&th, reader, &sc) == 0;
    CHECK(started);
    char text[64];
    for (int k = 0; k < 400; k++) {
        snprintf(text, sizeof text, "borrador %d\nresto", k);
        CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), k % 2 ? "r1" : "r2", text), 0);
        if (k % 50 == 0) cc_chat_list_sync(E.c);
        if (k % 7 == 0) pump(E.c, &L);
    }
    WAIT(E.c, &L, !strcmp(row_of(E.c, "r1").draft, "borrador 399"), 3000);
    CHECK(row_draft_is(E.c, "r1", "borrador 399"));
    CHECK(row_draft_is(E.c, "r2", "borrador 398"));
    cc_mutex_lock(&sc.mu);
    sc.stop = true;
    cc_mutex_unlock(&sc.mu);
    if (started) cc_thread_join(&th);
    cc_mutex_destroy(&sc.mu);
    /* 写完立即退出：落盘顺序 = 调用顺序，退出把草稿全清（重开账号确认没有残留） */
    for (int k = 0; k < 50; k++) cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", k % 2 ? "a" : "b");
    cc_req lo = cc_auth_logout(E.c);
    WAIT(E.c, &L, efinal(&L, lo) >= 0, 3000);
    env_down(&E);
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
    CHECK_INT(cc_db_drafts_count(db), 0);
    cc_db_close(db);
}

/* ---------------------------------------------------------------- 会话列表行的本机发送状态 */

static const char *chats_with(char *buf, size_t cap, const char *r1_at, const char *r2_last) {
    snprintf(buf, cap,
             "[{\"room_id\":\"r1\",\"name\":\"N-r1\",\"room_type\":\"private\",\"friend_user_id\":\"u2\",\"unread_count\":0,"
             "\"is_pinned\":false,\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":false,"
             "\"last_message\":{\"id\":\"m2\",\"content\":\"c-m2\",\"message_type\":\"text\",\"created_at\":\"%s\","
             "\"sender_id\":\"u1\"}},"
             "{\"room_id\":\"r2\",\"name\":\"N-r2\",\"room_type\":\"group\",\"unread_count\":0,\"is_pinned\":false,"
             "\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":false%s}]",
             r1_at, r2_last ? r2_last : "");
    return buf;
}

void test_chat_row_delivery(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    /* r1 末条放在过去：别的会话的待发（时间为当前）不能算到 r1 头上 */
    char cl[1500];
    s_route("GET", "/chats", 200, 0, chats_with(cl, sizeof cl, "2020-01-01T00:00:00Z", NULL));
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r2").found, 3000);
    CHECK_INT(row_of(E.c, "r2").delivery, CC_DELIVERY_SENT);
    /* 发送中 → 失败（明确拒绝）→ 丢弃 */
    s_route("POST", "/rooms/r2/messages", 403, 400, "{\"code\":40301,\"message\":\"muted\"}");
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = "hola";
    char lid[CC_SEND_LOCAL_ID_LEN];
    cc_req r = cc_send_message(E.c, "r2", &in, lid, sizeof lid);
    CHECK(r != 0);
    WAIT(E.c, &L, row_of(E.c, "r2").delivery == CC_DELIVERY_SENDING, 3000);
    CHECK_INT(row_of(E.c, "r2").delivery, CC_DELIVERY_SENDING);
    CHECK_INT(row_of(E.c, "r1").delivery, CC_DELIVERY_SENT);
    WAIT(E.c, &L, efinal(&L, r) >= 0, 5000);
    WAIT(E.c, &L, row_of(E.c, "r2").delivery == CC_DELIVERY_FAILED, 3000);
    CHECK_INT(row_of(E.c, "r2").delivery, CC_DELIVERY_FAILED);
    /* 重启后恢复（待发索引）仍显示失败；会话列表接口很慢，靠恢复待发后的重新发布，不等整表同步 */
    if (!core_restart(&E)) {
        env_down(&E);
        return;
    }
    s_route("GET", "/chats", 200, 1500, cl);
    L.n = 0;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r2").delivery == CC_DELIVERY_FAILED, 1000);
    CHECK_INT(row_of(E.c, "r2").delivery, CC_DELIVERY_FAILED);
    s_route("GET", "/chats", 200, 0, cl);
    cc_req d = cc_send_discard(E.c, "r2", lid);
    WAIT(E.c, &L, efinal(&L, d) >= 0, 3000);
    WAIT(E.c, &L, row_of(E.c, "r2").delivery == CC_DELIVERY_SENT, 3000);
    CHECK_INT(row_of(E.c, "r2").delivery, CC_DELIVERY_SENT);
    /* 失败的待发早于会话末条（之后又有新消息）：行按末条显示为已发送 */
    r = cc_send_message(E.c, "r2", &in, lid, sizeof lid);
    CHECK(r != 0);
    WAIT(E.c, &L, efinal(&L, r) >= 0, 5000);
    WAIT(E.c, &L, row_of(E.c, "r2").delivery == CC_DELIVERY_FAILED, 3000);
    CHECK_INT(row_of(E.c, "r2").delivery, CC_DELIVERY_FAILED);
    s_route("GET", "/chats", 200, 0,
            chats_with(cl, sizeof cl, "2020-01-01T00:00:00Z",
                       ",\"last_message\":{\"id\":\"m9\",\"content\":\"despues\",\"message_type\":\"text\","
                       "\"created_at\":\"2099-01-01T00:00:00Z\",\"sender_id\":\"u2\"}"));
    if (!core_restart(&E)) {
        env_down(&E);
        return;
    }
    L.n = 0;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_last_is(E.c, "r2", "despues"), 3000);
    CHECK(row_last_is(E.c, "r2", "despues"));
    idle(E.c, &L, 200);
    CHECK_INT(row_of(E.c, "r2").delivery, CC_DELIVERY_SENT);
    /* 夹具构造：取值之外按 SENT */
    cc_chat_row_in rows[2] = { { "{\"room_id\":\"x1\",\"room_type\":\"group\"}", 0, 0, NULL, CC_DELIVERY_UNCERTAIN },
                               { "{\"room_id\":\"x2\",\"room_type\":\"group\"}", 1, 0, NULL, 99 } };
    const cc_chat_list_view *v = NULL;
    CHECK_INT(cc_chat_list_view_create(rows, 2, NULL, 1, &v), 0);
    CHECK(v && v->count == 2 && v->rows[0].last_delivery == CC_DELIVERY_UNCERTAIN && v->rows[1].last_delivery == CC_DELIVERY_SENT);
    cc_chat_list_release(v);
    env_down(&E);
}

/* 复核 6：本机时钟落后于服务端（会话末条的服务端时间晚于本机现在）时，新待发行仍算末条之后 */
void test_chat_row_delivery_skew(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    char cl[1500];
    s_route("GET", "/chats", 200, 0, chats_with(cl, sizeof cl, "2099-01-01T00:00:00Z", NULL));
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r1").found, 3000);
    CHECK_INT(row_of(E.c, "r1").delivery, CC_DELIVERY_SENT);
    s_route("POST", "/rooms/r1/messages", 403, 300, "{\"code\":40301,\"message\":\"muted\"}");
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = "adelantado";
    char lid[CC_SEND_LOCAL_ID_LEN];
    cc_req r = cc_send_message(E.c, "r1", &in, lid, sizeof lid);
    CHECK(r != 0);
    WAIT(E.c, &L, row_of(E.c, "r1").delivery == CC_DELIVERY_SENDING, 3000);
    CHECK_INT(row_of(E.c, "r1").delivery, CC_DELIVERY_SENDING);
    WAIT(E.c, &L, efinal(&L, r) >= 0, 5000);
    WAIT(E.c, &L, row_of(E.c, "r1").delivery == CC_DELIVERY_FAILED, 3000);
    CHECK_INT(row_of(E.c, "r1").delivery, CC_DELIVERY_FAILED);
    env_down(&E);
}

/* ---------------------------------------------------------------- 会话列表行的待发预览与本人末条的勾 */

/* 夹具构造：待发预览的摘要规则（同服务端 summarize_message_parts）、坏数据、勾的取值范围 */
void test_chat_row_pending_unit(void) {
    static const char *const pj[] = {
        "{\"id\":\"local-a\",\"room_id\":\"x1\",\"sender_id\":\"u1\",\"content\":\"hola\",\"message_type\":\"mixed\","
        "\"created_at\":\"2026-12-08T10:00:05Z\",\"parts\":[{\"part_type\":\"text\",\"text\":\"hola\"},"
        "{\"part_type\":\"image\",\"attachment\":{\"key\":\"k\"}},{\"part_type\":\"file\",\"attachment\":{\"key\":\"f\"}}]}",
        "{\"id\":\"local-b\",\"room_id\":\"x2\",\"sender_id\":\"u1\",\"content\":\"  \",\"message_type\":\"text\","
        "\"created_at\":\"2026-12-08T10:00:06Z\"}",
        "{\"room_id\":\"x3\"}",
        "{\"id\":\"local-d\",\"room_id\":\"x4\",\"sender_id\":\"u1\",\"content\":\"solo\",\"message_type\":\"text\","
        "\"created_at\":\"2026-12-08T10:00:07Z\"}",
        "{\"id\":\"local-e\",\"room_id\":\"x5\",\"sender_id\":\"u1\",\"content\":\"\",\"message_type\":\"video\","
        "\"created_at\":\"2026-12-08T10:00:08Z\",\"parts\":[{\"part_type\":\"video\",\"attachment\":{\"key\":\"v\"}},"
        "{\"part_type\":\"audio\",\"attachment\":{\"key\":\"a\"}}]}",
    };
    cc_chat_row_in rows[7];
    memset(rows, 0, sizeof rows);
    static const char *const cj[] = { "{\"room_id\":\"x1\",\"room_type\":\"group\"}", "{\"room_id\":\"x2\",\"room_type\":\"group\"}",
                                      "{\"room_id\":\"x3\",\"room_type\":\"group\"}", "{\"room_id\":\"x4\",\"room_type\":\"group\"}",
                                      "{\"room_id\":\"x5\",\"room_type\":\"group\"}", "{\"room_id\":\"x6\",\"room_type\":\"group\"}",
                                      "{\"room_id\":\"x7\",\"room_type\":\"group\"}" };
    for (int i = 0; i < 7; i++) {
        rows[i].json = cj[i];
        rows[i].pos = i;
        rows[i].pending_json = i < 5 ? pj[i] : NULL;
        rows[i].last_delivery = i < 5 ? CC_DELIVERY_FAILED : CC_DELIVERY_SENT;
    }
    rows[0].last_receipt = CC_RECEIPT_READ; /* 有待发预览：勾恒为 NONE */
    rows[2].last_receipt = CC_RECEIPT_SENT; /* 待发 JSON 坏：没有预览，勾照传入 */
    rows[5].last_receipt = CC_RECEIPT_READ;
    rows[6].last_receipt = 7; /* 取值之外按 NONE */
    const cc_chat_list_view *v = NULL;
    CHECK_INT(cc_chat_list_view_create(rows, 7, NULL, 1, &v), 0);
    CHECK(v && v->count == 7);
    if (!v || v->count != 7) {
        cc_chat_list_release(v);
        return;
    }
    CHECK(v->rows[0].pending != NULL);
    if (v->rows[0].pending) {
        CHECK_STR(v->rows[0].pending->content, "hola [图片] [文件]");
        CHECK_STR(v->rows[0].pending->id, "local-a");
        CHECK_STR(v->rows[0].pending->sender_id, "u1");
        CHECK_INT(v->rows[0].pending->type, CC_MSG_MIXED);
        CHECK(v->rows[0].pending->created_at_ms > 0);
        CHECK(!v->rows[0].pending->is_sticker);
    }
    CHECK_INT(v->rows[0].last_receipt, CC_RECEIPT_NONE);
    CHECK(v->rows[1].pending && v->rows[1].pending->content && strcmp(v->rows[1].pending->content, "[消息]") == 0);
    CHECK(v->rows[2].pending == NULL);
    CHECK_INT(v->rows[2].last_receipt, CC_RECEIPT_SENT);
    CHECK_INT(v->rows[2].last_delivery, CC_DELIVERY_FAILED);
    CHECK(v->rows[3].pending && v->rows[3].pending->content && strcmp(v->rows[3].pending->content, "solo") == 0);
    CHECK(v->rows[4].pending && v->rows[4].pending->content && strcmp(v->rows[4].pending->content, "[视频] [语音]") == 0);
    CHECK(v->rows[5].pending == NULL);
    CHECK_INT(v->rows[5].last_receipt, CC_RECEIPT_READ);
    CHECK_INT(v->rows[6].last_receipt, CC_RECEIPT_NONE);
    cc_chat_list_release(v);
}

/* 复核 3：待发摘要与服务端 summarize_message_parts 一致——join(" ") 时空文字段也算一段；trim 按 Rust Unicode 空白
 * （U+3000、U+2003 是空白，U+200B 不是） */
void test_chat_row_summary_server(void) {
    static const char *const pj[] = {
        "{\"id\":\"local-a\",\"room_id\":\"x1\",\"sender_id\":\"u1\",\"content\":\"\",\"message_type\":\"image\","
        "\"created_at\":\"2026-12-08T10:00:05Z\",\"parts\":[{\"part_type\":\"text\",\"text\":\"\"},"
        "{\"part_type\":\"image\",\"attachment\":{\"key\":\"k\"}}]}",
        "{\"id\":\"local-b\",\"room_id\":\"x2\",\"sender_id\":\"u1\",\"content\":\"\u3000\u2003\\n\",\"message_type\":\"text\","
        "\"created_at\":\"2026-12-08T10:00:06Z\"}",
        "{\"id\":\"local-c\",\"room_id\":\"x3\",\"sender_id\":\"u1\",\"content\":\"\u200b\",\"message_type\":\"text\","
        "\"created_at\":\"2026-12-08T10:00:07Z\"}",
        "{\"id\":\"local-d\",\"room_id\":\"x4\",\"sender_id\":\"u1\",\"content\":\"\",\"message_type\":\"text\","
        "\"created_at\":\"2026-12-08T10:00:08Z\",\"parts\":[{\"part_type\":\"text\",\"text\":\"\u00a0\"},"
        "{\"part_type\":\"text\",\"text\":\"\u3000\"}]}",
    };
    static const char *const cj[] = { "{\"room_id\":\"x1\",\"room_type\":\"group\"}", "{\"room_id\":\"x2\",\"room_type\":\"group\"}",
                                      "{\"room_id\":\"x3\",\"room_type\":\"group\"}", "{\"room_id\":\"x4\",\"room_type\":\"group\"}" };
    cc_chat_row_in rows[4];
    memset(rows, 0, sizeof rows);
    for (int i = 0; i < 4; i++) {
        rows[i].json = cj[i];
        rows[i].pos = i;
        rows[i].pending_json = pj[i];
        rows[i].last_delivery = CC_DELIVERY_FAILED;
    }
    const cc_chat_list_view *v = NULL;
    CHECK_INT(cc_chat_list_view_create(rows, 4, NULL, 1, &v), 0);
    CHECK(v && v->count == 4);
    if (!v || v->count != 4) {
        cc_chat_list_release(v);
        return;
    }
    for (int i = 0; i < 4; i++) CHECK(v->rows[i].pending && v->rows[i].pending->content);
    if (v->rows[0].pending) CHECK_STR(v->rows[0].pending->content, " [图片]");
    if (v->rows[1].pending) CHECK_STR(v->rows[1].pending->content, "[消息]");
    if (v->rows[2].pending) CHECK_STR(v->rows[2].pending->content, "\xE2\x80\x8B");
    if (v->rows[3].pending) CHECK_STR(v->rows[3].pending->content, "[消息]"); /* NBSP + 空格 + U+3000 */
    cc_chat_list_release(v);
}

/* 核心路径：群里末条是别人的、我后发的失败了 → 行按我的待发显示；丢弃后回到服务端末条。
 * 本人末条的勾：他人水位（WS message_read）推进为双勾，本人水位不算；重启后靠本地缓存的 status "read"；换账号不串 */
void test_chat_row_pending_receipt(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    char cl[1600];
    s_route("GET", "/chats", 200, 0,
            chats_with(cl, sizeof cl, T2,
                       ",\"last_message\":{\"id\":\"m9\",\"content\":\"de-otro\",\"message_type\":\"text\","
                       "\"created_at\":\"2020-01-01T00:00:00Z\",\"sender_id\":\"u2\"}"));
    env E;
    if (!env_up(&E, true)) return;
    static elog L;
    L.n = 0;
    if (!login(&E, &L) || !start_ws(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r2").found && row_of(E.c, "r1").found, 3000);
    CHECK_INT(row_of(E.c, "r1").receipt, CC_RECEIPT_SENT); /* 末条是我的，还没人读 */
    CHECK_INT(row_of(E.c, "r2").receipt, CC_RECEIPT_NONE); /* 末条是别人的 */
    CHECK(!row_of(E.c, "r2").pend);
    /* 发送中 → 失败：预览、类型、时间、发送者都按我的待发 */
    s_route("POST", "/rooms/r2/messages", 403, 400, "{\"code\":40301,\"message\":\"muted\"}");
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = "mio";
    char lid[CC_SEND_LOCAL_ID_LEN];
    cc_req r = cc_send_message(E.c, "r2", &in, lid, sizeof lid);
    CHECK(r != 0);
    WAIT(E.c, &L, row_of(E.c, "r2").pend, 3000);
    {
        rowinfo ri = row_of(E.c, "r2");
        CHECK(ri.pend);
        CHECK_STR(ri.pend_content, "mio");
        CHECK_STR(ri.pend_sender, "u1");
        CHECK_STR(ri.pend_id, lid);
        CHECK_INT(ri.pend_type, CC_MSG_TEXT);
        CHECK(ri.pend_ms > 1577836800000LL);
        CHECK_STR(ri.last, "de-otro"); /* 服务端末条原样保留 */
        CHECK_INT(ri.receipt, CC_RECEIPT_NONE);
    }
    WAIT(E.c, &L, efinal(&L, r) >= 0, 5000);
    WAIT(E.c, &L, row_of(E.c, "r2").delivery == CC_DELIVERY_FAILED, 3000);
    {
        rowinfo ri = row_of(E.c, "r2");
        CHECK_INT(ri.delivery, CC_DELIVERY_FAILED);
        CHECK(ri.pend);
        CHECK_STR(ri.pend_content, "mio");
    }
    CHECK(!row_of(E.c, "r1").pend); /* 别的会话不受影响 */
    /* 丢弃（取消）：回到服务端末条 */
    cc_req d = cc_send_discard(E.c, "r2", lid);
    WAIT(E.c, &L, efinal(&L, d) >= 0, 3000);
    WAIT(E.c, &L, !row_of(E.c, "r2").pend, 3000);
    CHECK(!row_of(E.c, "r2").pend);
    CHECK_INT(row_of(E.c, "r2").delivery, CC_DELIVERY_SENT);
    /* WS：本人水位不算；他人水位早于末条不算；到达末条 → 双勾 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"reader_id\":\"u1\","
           "\"read_until_at\":\"" T2 "\"}");
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m1\",\"reader_id\":\"u2\","
           "\"read_until_at\":\"" T1 "\"}");
    WAIT(E.c, &L, efind(&L, CC_EV_READ_PEER, 0, "\"reader_id\":\"u2\"", 0) >= 0, 3000);
    idle(E.c, &L, 150);
    CHECK_INT(row_of(E.c, "r1").receipt, CC_RECEIPT_SENT);
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"reader_id\":\"u2\","
           "\"read_until_at\":\"" T2 "\"}");
    WAIT(E.c, &L, row_of(E.c, "r1").receipt == CC_RECEIPT_READ, 3000);
    CHECK_INT(row_of(E.c, "r1").receipt, CC_RECEIPT_READ);
    CHECK_INT(row_of(E.c, "r2").receipt, CC_RECEIPT_NONE);
    /* 换账号：bob（u9）看同一份列表，末条不是他的 → 不给勾；水位不串 */
    if (!login_as(&E, &L, "bob")) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r1").found, 3000);
    CHECK_INT(row_of(E.c, "r1").receipt, CC_RECEIPT_NONE);
    /* 回到 alice：本次登录没有水位、本地缓存的 m2 不是 read → 单勾 */
    if (!login(&E, &L) || !start_ws(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r1").found, 3000);
    idle(E.c, &L, 150);
    CHECK_INT(row_of(E.c, "r1").receipt, CC_RECEIPT_SENT);
    /* 历史接口回 status "read" 并写进本地缓存 → 顺带记进内存镜像，发布为双勾；发布路径不读 db（复核 1） */
    char m[2][900], body[2000];
    msg(m[0], sizeof m[0], "r1", "m1", "u2", T1, "c-m1");
    msg(m[1], sizeof m[1], "r1", "m2", "u1", T2, "c-m2");
    char *p = strstr(m[1], "\"is_pinned\":false,");
    CHECK(p != NULL);
    if (p) {
        char tail[900];
        snprintf(tail, sizeof tail, "%s", p);
        snprintf(p, sizeof m[1] - (size_t)(p - m[1]), "\"status\":\"read\",%s", tail);
    }
    snprintf(body, sizeof body, "[%s,%s]", m[0], m[1]);
    s_route("GET", "/rooms/r1/messages*", 200, 0, body);
    if (!open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r1").receipt == CC_RECEIPT_READ, 3000);
    CHECK_INT(row_of(E.c, "r1").receipt, CC_RECEIPT_READ);
    idle(E.c, &L, 100);
    cc_db_test_counters c0, c1;
    cc_db_test_counters_get(cc_core_test_db(E.c), &c0);
    /* 再推几次发布（输入状态、未读变化同理）：一次 cc_db_msg_get 都没有 */
    for (int i = 0; i < 5; i++) {
        s_push("{\"type\":\"room_marked_unread_update\",\"room_ids\":[\"r2\"],\"marked_unread\":true}");
        idle(E.c, &L, 30);
    }
    cc_db_test_counters_get(cc_core_test_db(E.c), &c1);
    CHECK_INT((int)(c1.msg_gets - c0.msg_gets), 0);
    /* 本人关闭已读回执（复核 4）：服务端不再投递水位、历史回 sent → 一律单勾；重新打开恢复 */
    s_push("{\"type\":\"user_settings_update\",\"read_receipts_enabled\":false}");
    WAIT(E.c, &L, row_of(E.c, "r1").receipt == CC_RECEIPT_SENT, 3000);
    CHECK_INT(row_of(E.c, "r1").receipt, CC_RECEIPT_SENT);
    s_push("{\"type\":\"user_settings_update\",\"notify_private\":true}"); /* 不带这个字段：不变 */
    idle(E.c, &L, 100);
    CHECK_INT(row_of(E.c, "r1").receipt, CC_RECEIPT_SENT);
    s_push("{\"type\":\"user_settings_update\",\"read_receipts_enabled\":true}");
    WAIT(E.c, &L, row_of(E.c, "r1").receipt == CC_RECEIPT_READ, 3000);
    CHECK_INT(row_of(E.c, "r1").receipt, CC_RECEIPT_READ);
    /* 关闭状态只属于本次登录：关掉后重启，按镜像重新判断（镜像也是内存的：重启后要再打开会话才知道） */
    s_push("{\"type\":\"user_settings_update\",\"read_receipts_enabled\":false}");
    WAIT(E.c, &L, row_of(E.c, "r1").receipt == CC_RECEIPT_SENT, 3000);
    if (!core_restart(&E)) {
        env_down(&E);
        return;
    }
    L.n = 0;
    if (!login(&E, &L) || !start_ws(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r1").found, 3000);
    idle(E.c, &L, 150);
    CHECK_INT(row_of(E.c, "r1").receipt, CC_RECEIPT_SENT); /* 重启后镜像是空的 */
    if (!open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r1").receipt == CC_RECEIPT_READ, 3000);
    CHECK_INT(row_of(E.c, "r1").receipt, CC_RECEIPT_READ);
    /* 同一条再写入时不是 read（本人关了回执后服务端回 sent）→ 镜像忘掉；删掉这条同样忘掉 */
    struct cc_db *db = cc_core_test_db(E.c);
    CHECK(cc_db_msg_read_known(db, "r1", "m2"));
    CHECK(!cc_db_msg_read_known(db, "r1", "m1"));
    p = strstr(m[1], "\"status\":\"read\"");
    CHECK(p != NULL);
    if (p) memcpy(p, "\"status\":\"sent\"", strlen("\"status\":\"sent\""));
    const char *up[1] = { m[1] };
    CHECK_INT(cc_db_msgs_apply(db, "r1", up, 1, NULL, 0, -1), 0);
    CHECK(!cc_db_msg_read_known(db, "r1", "m2"));
    if (p) memcpy(p, "\"status\":\"read\"", strlen("\"status\":\"read\""));
    CHECK_INT(cc_db_msgs_apply(db, "r1", up, 1, NULL, 0, -1), 0);
    CHECK(cc_db_msg_read_known(db, "r1", "m2"));
    /* 不带 status 的写入（实时推送、本地改写）不说明什么：不忘 */
    p = strstr(m[1], "\"status\":");
    CHECK(p != NULL);
    if (p) memcpy(p, "\"xstatu\":", strlen("\"xstatu\":"));
    CHECK_INT(cc_db_msgs_apply(db, "r1", up, 1, NULL, 0, -1), 0);
    CHECK(cc_db_msg_read_known(db, "r1", "m2"));
    if (p) memcpy(p, "\"status\":", strlen("\"status\":"));
    const char *del[1] = { "m2" };
    CHECK_INT(cc_db_msgs_apply(db, "r1", NULL, 0, del, 1, -1), 0);
    CHECK(!cc_db_msg_read_known(db, "r1", "m2"));
    /* 关闭回执只属于本次登录：关掉后换账号再换回，打开会话后恢复双勾 */
    s_push("{\"type\":\"user_settings_update\",\"read_receipts_enabled\":false}");
    idle(E.c, &L, 100);
    if (!login_as(&E, &L, "bob")) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r1").found, 3000);
    if (!login(&E, &L) || !start_ws(&E, &L)) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r1").found, 3000);
    if (!open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    WAIT(E.c, &L, row_of(E.c, "r1").receipt == CC_RECEIPT_READ, 3000);
    CHECK_INT(row_of(E.c, "r1").receipt, CC_RECEIPT_READ);
    env_down(&E);
}

/* ---------------------------------------------------------------- 318046a20 窄范围复核：对账重试分类、不确定集合、JSON 比较 */

static cc_api_result fail_of(int fail, long status, int net_err, bool has_code, int64_t code) {
    cc_api_result r;
    memset(&r, 0, sizeof r);
    r.fail = fail;
    r.status = status;
    r.net_err = net_err;
    r.has_code = has_code;
    r.code = code;
    return r;
}

void test_tl_rec_retryable(void) {
    struct {
        cc_api_result r;
        bool want;
    } k[] = {
        { fail_of(CC_FAIL_OFFLINE, 0, CC_ERR_NETWORK, false, 0), true },
        { fail_of(CC_FAIL_TIMEOUT, 0, CC_ERR_TIMEOUT, false, 0), true },
        { fail_of(CC_FAIL_CANCELLED, 0, CC_ERR_ABORTED, false, 0), true },
        { fail_of(CC_FAIL_SERVER, 500, 0, false, 0), true },
        { fail_of(CC_FAIL_SERVER, 503, 0, true, 50302), true },
        /* L1：api.c 归为 UNKNOWN 的可重试类 */
        { fail_of(CC_FAIL_UNKNOWN, 429, 0, true, 42901), true },
        { fail_of(CC_FAIL_UNKNOWN, 429, 0, false, 0), true },
        { fail_of(CC_FAIL_UNKNOWN, 408, 0, false, 0), true },
        { fail_of(CC_FAIL_UNKNOWN, 0, CC_ERR_TLS, false, 0), true },
        { fail_of(CC_FAIL_UNKNOWN, 0, CC_ERR_CLOSED, false, 0), true },
        /* L2：401 只有令牌被拒（无业务码或 40001–40003）才重试 */
        { fail_of(CC_FAIL_UNAUTHORIZED, 401, 0, false, 0), true },
        { fail_of(CC_FAIL_UNAUTHORIZED, 401, 0, true, 40001), true },
        { fail_of(CC_FAIL_UNAUTHORIZED, 401, 0, true, 40003), true },
        { fail_of(CC_FAIL_UNAUTHORIZED, 401, 0, true, 40004), false },
        { fail_of(CC_FAIL_UNAUTHORIZED, 401, 0, true, 42201), false },
        { fail_of(CC_FAIL_UNAUTHORIZED, 0, 0, false, 0), false }, /* 未登录（本地，status 0） */
        /* 永久性 */
        { fail_of(CC_FAIL_UNKNOWN, 400, 0, true, 42201), false },
        { fail_of(CC_FAIL_UNKNOWN, 409, 0, true, 40902), false },
        { fail_of(CC_FAIL_UNKNOWN, 0, CC_ERR_INVALID, false, 0), false },
        { fail_of(CC_FAIL_FORBIDDEN, 403, 0, true, 40301), false },
        { fail_of(CC_FAIL_NOT_FOUND, 404, 0, false, 0), false },
        { fail_of(CC_FAIL_DECODING, 200, 0, false, 0), false },
        { fail_of(CC_FAIL_INVALID_RESPONSE, 0, CC_ERR_TOO_BIG, false, 0), false },
        { fail_of(CC_FAIL_UPGRADE_REQUIRED, 426, 0, false, 0), false },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        bool got = cc_tl_test_rec_retryable(&k[i].r);
        if (got != k[i].want)
            fprintf(stderr, "  case %zu fail=%d status=%ld net=%d code=%lld\n", i, k[i].r.fail, k[i].r.status, k[i].r.net_err,
                    (long long)k[i].r.code);
        CHECK(got == k[i].want);
    }
    CHECK(!cc_tl_test_rec_retryable(NULL));
}

void test_tl_unc_and_json(void) {
    /* L3：16 个以内照常只认记下的；超过就全部算不确定 */
    CHECK(cc_tl_test_unc(16, 16000));
    CHECK(!cc_tl_test_unc(16, 17000));
    CHECK(!cc_tl_test_unc(0, 1000));
    CHECK(cc_tl_test_unc(17, 999999));
    CHECK(cc_tl_test_unc(40, 7));
    /* L4：键序无关；重复键不误判；整数与实数不同 */
    CHECK(cc_tl_test_json_same("{\"a\":1,\"b\":[1,2]}", "{\"b\":[1,2],\"a\":1}"));
    CHECK(!cc_tl_test_json_same("{\"x\":1,\"x\":1}", "{\"x\":1,\"y\":2}"));
    CHECK(!cc_tl_test_json_same("{\"x\":1,\"y\":2}", "{\"x\":1,\"x\":1}"));
    CHECK(!cc_tl_test_json_same("{\"n\":1}", "{\"n\":1.0}"));
    CHECK(!cc_tl_test_json_same("[1]", "[1.0]"));
    CHECK(cc_tl_test_json_same("{\"n\":1.5}", "{\"n\":1.50}"));
    CHECK(cc_tl_test_json_same("{\"n\":10}", "{\"n\":1e1}") == false); /* 1e1 是实数 */
    CHECK(!cc_tl_test_json_same("{\"a\":1}", "{\"a\":1,\"b\":null}"));
    CHECK(!cc_tl_test_json_same(NULL, "{}"));
}

/* 被动结束后：同一账号重新登录，失败的待发消息还在、可以重发成功；换账号登录看不到上一账号的缓存、待发与草稿 */
void test_passive_relogin_and_switch(void) {
    fresh();
    s_reset();
    std_routes(NULL);
    env E;
    if (!env_up(&E, false)) return;
    static elog L;
    L.n = 0;
    char buf[100];
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) {
        env_down(&E);
        return;
    }
    s_route("POST", "/rooms/r2/messages", 403, 0, "{\"code\":40301,\"message\":\"muted\"}");
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = "pendiente";
    char lid[CC_SEND_LOCAL_ID_LEN];
    cc_req r = cc_send_message(E.c, "r2", &in, lid, sizeof lid);
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    CHECK_INT(cc_draft_set(E.c, cc_draft_epoch(E.c), "r1", "borrador"), 0);
    cc_req pe = cc_auth_end_passive(E.c, CC_SESSION_KICKED);
    WAIT(E.c, &L, efinal(&L, pe) >= 0, 3000);
    /* 换账号：bob 看不到 alice 的缓存、待发与草稿 */
    if (!login_as(&E, &L, "bob")) {
        env_down(&E);
        return;
    }
    cc_req lc = cc_timeline_load_cached(E.c, "r1", 50);
    int il = finish(&E, &L, lc, 3000);
    CHECK(il >= 0 && L.ev[il].kind == CC_EV_DONE && has(L.ev[il].payload, "\"count\":0"));
    if (open_room(&E, &L, "r2")) {
        const cc_timeline_view *v = cc_timeline_acquire(E.c, "r2");
        CHECK(v && v->count == 0 && v->pending == 0);
        cc_timeline_release(v);
    }
    CHECK_INT(row_of(E.c, "r2").delivery, CC_DELIVERY_SENT);
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), 0);
    CHECK(cc_send_retry(E.c, "r2", lid) != 0); /* 提交得了，但 bob 没有这条：not_found */
    WAIT(E.c, &L, false, 300);
    /* 回到 alice（bob 没退出就换回：bob 按被动收尾）：待发还在、可重发成功；草稿已随被动结束删除 */
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_draft_get(E.c, "r1", buf, sizeof buf, NULL), 0);
    if (!open_room(&E, &L, "r2")) {
        env_down(&E);
        return;
    }
    bool pend = false;
    {
        const cc_timeline_view *v = cc_timeline_acquire(E.c, "r2");
        for (size_t k = 0; v && k < v->count; k++)
            if (v->items[k].local_id && !strcmp(v->items[k].local_id, lid)) pend = v->items[k].delivery == CC_DELIVERY_FAILED;
        cc_timeline_release(v);
    }
    CHECK(pend);
    WAIT(E.c, &L, row_of(E.c, "r2").delivery == CC_DELIVERY_FAILED, 3000);
    CHECK_INT(row_of(E.c, "r2").delivery, CC_DELIVERY_FAILED);
    s_route("POST", "/rooms/r2/messages", 200, 0,
            "{\"message\":{\"id\":\"srv-1\",\"room_id\":\"r2\",\"sender_id\":\"u1\",\"content\":\"pendiente\","
            "\"message_type\":\"text\",\"created_at\":\"2026-12-08T12:00:00Z\",\"is_deleted\":false,\"is_edited\":false,"
            "\"is_pinned\":false,\"parts\":[]}}");
    r = cc_send_retry(E.c, "r2", lid);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"state\":\"sent\"") &&
          has(L.ev[i].payload, "srv-1"));
    char body[600];
    s_body("POST", "/rooms/r2/messages", 1, body, sizeof body);
    CHECK(has(body, "pendiente") && has(body, "idempotency_key"));
    WAIT(E.c, &L, row_of(E.c, "r2").delivery == CC_DELIVERY_SENT, 3000);
    CHECK_INT(row_of(E.c, "r2").delivery, CC_DELIVERY_SENT);
    env_down(&E);
}
