/* 撤回、删除与对账（022 T084）：纯函数（标记、引用占位、peer-events 规范化、显示分类）、桩宿主（会话切换、参数），
 * 以及经核心 + 环回假服务端（HTTP 与 WS）驱动的端到端用例：单条 / 批量撤回（分批、旧服务端逐条回落、部分失败）、
 * 仅自己删除（relay_only 本地、40902 回落、他端 messages_hidden）、权益保留原文与管理员撤回占位、对方清空 / 为对方删除、
 * 删除聊天、peer-events、离线对账（重连后删多余行与换内容、可见起点截断、失败退避重试）、取消与并发。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/db.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/msg_delete.h"
#include "../src/policy.h"
#include "../src/thread.h"
#include "../src/timeline.h"
#include "test.h"
#include "wssrv.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

struct cc_md *cc_core_test_md(cc_core *c);
struct cc_tl *cc_core_test_tl(cc_core *c);

/* ---------------------------------------------------------------- 假服务端 */

typedef struct {
    char method[8];
    char path[160]; /* 以 * 结尾时按前缀匹配 */
    int status;
    int delay_ms;
    char body[7000];
} route;

static struct {
    cc_mutex mu;
    bool inited;
    route routes[40];
    int nroutes;
    char log[600][200];
    char logbody[600][400];
    int nlog;
    char ws_out[64][2048];
    int ws_n;
    int ws_drop;
} g;

static void s_reset(void) {
    if (!g.inited) cc_mutex_init(&g.mu);
    g.inited = true;
    cc_mutex_lock(&g.mu);
    g.nroutes = g.nlog = g.ws_n = g.ws_drop = 0;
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
    size_t kl = strlen(key);
    for (int i = 0; i < g.nlog; i++)
        if (strncmp(g.log[i], key, kl) == 0 && (g.log[i][kl] == 0 || g.log[i][kl] == '?')) n++;
    cc_mutex_unlock(&g.mu);
    return n;
}

/* 前缀匹配的请求次数（含查询串） */
static int s_count_prefix(const char *prefix) {
    cc_mutex_lock(&g.mu);
    int n = 0;
    for (int i = 0; i < g.nlog; i++)
        if (strncmp(g.log[i], prefix, strlen(prefix)) == 0) n++;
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
    if (g.nlog < 600) {
        snprintf(g.log[g.nlog], sizeof g.log[0], "%s %s", method, path);
        snprintf(g.logbody[g.nlog], sizeof g.logbody[0], "%s", body ? body : "");
        g.nlog++;
    }
    out->status = 404;
    if (strcmp(method, "POST") == 0 && strcmp(path, "/auth/login") == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A-u1\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\",\"user\":{\"id\":\"u1\",\"username\":\"u1\"}}");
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
    snprintf(m, sizeof m, "{\"type\":\"authed\",\"user_id\":\"u1\",\"conn_id\":\"c%d\"}", idx);
    if (wsc_send_text(c, m) != 0) return;
    static char out[64][2048];
    for (;;) {
        cc_mutex_lock(&g.mu);
        int n = g.ws_n;
        for (int i = 0; i < n; i++) memcpy(out[i], g.ws_out[i], sizeof out[i]);
        g.ws_n = 0;
        bool drop = g.ws_drop > 0;
        if (drop) g.ws_drop--;
        cc_mutex_unlock(&g.mu);
        if (drop) return;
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
    char msg[96];
    char payload[2048];
} rec;

typedef struct {
    rec ev[3000];
    int n;
} elog;

static void pump(cc_core *c, elog *L) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && L->n < 3000; i++) {
        rec *r = &L->ev[L->n++];
        r->kind = e[i].kind;
        r->req = e[i].req;
        r->code = e[i].code;
        snprintf(r->msg, sizeof r->msg, "%s", e[i].message);
        snprintf(r->payload, sizeof r->payload, "%s", e[i].payload_json);
    }
}

static int efind(const elog *L, uint32_t kind, cc_req req, const char *needle, int from) {
    for (int i = from; i < L->n; i++)
        if (L->ev[i].kind == kind && (!req || L->ev[i].req == req) && (!needle || strstr(L->ev[i].payload, needle))) return i;
    return -1;
}

static int ecount(const elog *L, uint32_t kind, const char *needle) {
    int n = 0;
    for (int i = 0; i < L->n; i++)
        if (L->ev[i].kind == kind && (!needle || strstr(L->ev[i].payload, needle))) n++;
    return n;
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

/* 时间线里某行：存在、已删除、原因、正文（复制）、引用是否已删除 */
typedef struct {
    bool found, deleted, quote_deleted, pinned, admin;
    int reason, kind;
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
        mi.deleted = m->is_deleted;
        mi.reason = (int)m->deleted_reason;
        mi.pinned = m->is_pinned;
        mi.admin = m->recalled_by_admin;
        mi.quote_deleted = m->quoted && m->quoted->is_deleted;
        mi.kind = cc_msg_deleted_kind(c, m);
        snprintf(mi.content, sizeof mi.content, "%s", m->content ? m->content : "");
    }
    cc_timeline_release(v);
    return mi;
}

static size_t tl_count(cc_core *c, const char *room) {
    const cc_timeline_view *v = cc_timeline_acquire(c, room);
    size_t n = v ? v->count : 0;
    cc_timeline_release(v);
    return n;
}

static bool row_in_list(cc_core *c, const char *room) {
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    bool hit = false;
    for (size_t i = 0; v && i < v->count && !hit; i++) hit = v->rows[i].chat.room_id && !strcmp(v->rows[i].chat.room_id, room);
    cc_chat_list_release(v);
    return hit;
}

/* ---------------------------------------------------------------- 夹具 */

static char g_dir[1024];

static void fresh(void) {
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "msg-delete-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
}

#define T1 "2026-12-07T10:00:01Z"
#define T2 "2026-12-07T10:00:02Z"
#define T3 "2026-12-07T10:00:03Z"
#define T4 "2026-12-07T10:00:04Z"
#define T5 "2026-12-07T10:00:05Z"

/* 一条消息；quote 非 NULL 时引用该消息（带原文） */
static const char *msg(char *buf, size_t cap, const char *room, const char *id, const char *sender, const char *at,
                       const char *content, const char *quote) {
    char q[300] = "";
    if (quote)
        snprintf(q, sizeof q,
                 ",\"quoted_message\":{\"id\":\"%s\",\"room_id\":\"%s\",\"sender_id\":\"u2\",\"content\":\"secret-%s\","
                 "\"message_type\":\"text\",\"created_at\":\"" T3 "\",\"is_deleted\":false,\"parts\":[]}",
                 quote, room, quote);
    snprintf(buf, cap,
             "{\"id\":\"%s\",\"room_id\":\"%s\",\"sender_id\":\"%s\",\"content\":\"%s\",\"message_type\":\"text\","
             "\"created_at\":\"%s\",\"is_deleted\":false,\"is_pinned\":%s,\"parts\":[{\"type\":\"text\",\"text\":\"%s\"}]%s}",
             id, room, sender, content, at, strcmp(id, "m3") == 0 ? "true" : "false", content, q);
    return buf;
}

static const char *chat(char *buf, size_t cap, const char *room, const char *type, const char *friend_id, const char *extra) {
    char fr[96] = "";
    if (friend_id) snprintf(fr, sizeof fr, ",\"friend_user_id\":\"%s\"", friend_id);
    snprintf(buf, cap,
             "{\"room_id\":\"%s\",\"name\":\"N-%s\",\"room_type\":\"%s\",\"unread_count\":0,\"is_pinned\":false,"
             "\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":false%s%s}",
             room, room, type, fr, extra ? extra : "");
    return buf;
}

static const char *k_settings_persist =
    "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\",\"content_audit_mode\":\"plaintext\"}}";
static const char *k_settings_relay =
    "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"relay_only\",\"content_audit_mode\":\"plaintext\"}}";
/* 开通 msg.view_recalled 与 chat.peer_history_view（服务端 to_response 形状） */
static const char *k_ent_zh =
    "{\"version\":\"0123456789abcdef\",\"entitlements\":{\"chat.peer_history_view\":true,\"msg.view_recalled\":true},"
    "\"details\":{},\"plans\":[],\"next_change_at\":null,\"server_time\":\"2026-12-06T10:00:00+00:00\"}";

/* r1（私聊，对方 u2）：m1(u2) m2(u1 本人) m3(u2，置顶) m4(u2) m5(u2，引用 m3)；r2（群）：n1 n2 */
static void r1_messages(bool drop_m3, const char *m4_content) {
    char m[5][900], body[6000];
    msg(m[0], sizeof m[0], "r1", "m1", "u2", T1, "c-m1", NULL);
    msg(m[1], sizeof m[1], "r1", "m2", "u1", T2, "c-m2", NULL);
    msg(m[2], sizeof m[2], "r1", "m3", "u2", T3, "c-m3", NULL);
    msg(m[3], sizeof m[3], "r1", "m4", "u2", T4, m4_content ? m4_content : "c-m4", NULL);
    msg(m[4], sizeof m[4], "r1", "m5", "u2", T5, "c-m5", "m3");
    if (drop_m3) snprintf(body, sizeof body, "[%s,%s,%s,%s]", m[0], m[1], m[3], m[4]);
    else snprintf(body, sizeof body, "[%s,%s,%s,%s,%s]", m[0], m[1], m[2], m[3], m[4]);
    s_route("GET", "/rooms/r1/messages*", 200, 0, body);
}

static void std_routes(const char *r1_extra) {
    char c1[600], c2[600], all[1400];
    chat(c1, sizeof c1, "r1", "private", "u2", r1_extra);
    chat(c2, sizeof c2, "r2", "group", NULL, NULL);
    snprintf(all, sizeof all, "[%s,%s]", c1, c2);
    s_route("GET", "/chats", 200, 0, all);
    s_route("GET", "/chats/archived", 200, 0, "[]");
    s_route("GET", "/settings/general", 200, 0, k_settings_persist);
    r1_messages(false, NULL);
    char m[2][900], body[2000];
    snprintf(body, sizeof body, "[%s,%s]", msg(m[0], sizeof m[0], "r2", "n1", "u2", T1, "c-n1", NULL),
             msg(m[1], sizeof m[1], "r2", "n2", "u3", T2, "c-n2", NULL));
    s_route("GET", "/rooms/r2/messages*", 200, 0, body);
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
    cc_tl_test_reset_limits();
}

static bool login(env *E, elog *L) {
    cc_req r = cc_auth_login(E->c, "alice", "pw");
    WAIT(E->c, L, efinal(L, r) >= 0, 5000);
    int i = efinal(L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    if (i < 0 || L->ev[i].kind != CC_EV_DONE) return false;
    WAIT(E->c, L, efind(L, CC_EV_CHATS_SYNCED, 0, NULL, 0) >= 0, 5000);
    CHECK(efind(L, CC_EV_CHATS_SYNCED, 0, "\"ok\":true", 0) >= 0);
    return true;
}

/* 带权益登录：等权益生效（CC_EV_ENTITLEMENTS_CHANGED 且功能位已开） */
static bool login_zh(env *E, elog *L) {
    if (!login(E, L)) return false;
    WAIT(E->c, L, cc_feature_enabled(E->c, CC_FEAT_VIEW_RECALLED) && cc_feature_enabled(E->c, CC_FEAT_PEER_HISTORY_VIEW), 5000);
    CHECK(cc_feature_enabled(E->c, CC_FEAT_VIEW_RECALLED));
    return cc_feature_enabled(E->c, CC_FEAT_VIEW_RECALLED);
}

static bool open_room(env *E, elog *L, const char *room) {
    cc_req r = cc_timeline_open(E->c, room);
    CHECK(r != 0);
    WAIT(E->c, L, efinal(L, r) >= 0, 5000);
    int i = efinal(L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    return i >= 0 && L->ev[i].kind == CC_EV_DONE;
}

/* 命令终态 */
static int finish(env *E, elog *L, cc_req r, int ms) {
    WAIT(E->c, L, efinal(L, r) >= 0, ms);
    return efinal(L, r);
}

static bool start_ws(env *E, elog *L) {
    CHECK_INT(cc_ws_start(E->c), 0);
    WAIT(E->c, L, efind(L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    return efind(L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0;
}

/* 关掉核心后直接读本地缓存的一行（存在返回 true，content 复制正文） */
static bool db_row(const char *room, const char *id, char *json_out, size_t cap) {
    cc_db *db = NULL;
    if (json_out && cap) json_out[0] = 0;
    if (cc_db_open(g_dir, "u1", &db) != 0) return false;
    cc_db_msg m;
    bool hit = cc_db_msg_get(db, room, id, &m) == 0;
    if (hit) {
        if (json_out) snprintf(json_out, cap, "%s", m.json);
        cc_db_msg_clear(&m);
    }
    cc_db_close(db);
    return hit;
}

/* ---------------------------------------------------------------- 纯函数 */

static const char *k_row =
    "{\"id\":\"m1\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"hola\",\"parts\":[{\"type\":\"text\",\"text\":\"hola\"}],"
    "\"attachments\":[{\"key\":\"k\"}],\"is_deleted\":false,\"is_pinned\":true,\"pinned_at\":\"" T1 "\","
    "\"created_at\":\"" T1 "\"}";

static bool has(const char *s, const char *needle) { return s && strstr(s, needle) != NULL; }

void test_md_unit_mark(void) {
    uint32_t vr = 1u << CC_FEAT_VIEW_RECALLED, ph = 1u << CC_FEAT_PEER_HISTORY_VIEW;
    bool keeps = true;
    /* 未开通：去掉原文，取消置顶，服务端不再返回 */
    char *s = cc_md_mark_deleted(k_row, CC_DEL_RECALLED, "u2", false, T2, 0, &keeps);
    CHECK(s && has(s, "\"is_deleted\":true") && has(s, "\"deleted_reason\":1") && has(s, "\"content\":\"\"") &&
          has(s, "\"parts\":[]") && !has(s, "attachments") && !has(s, "hola") && has(s, "\"is_pinned\":false") &&
          !has(s, "pinned_at") && has(s, "\"deleted_by\":\"u2\"") && has(s, "\"deleted_at\":\"" T2 "\""));
    CHECK(!keeps);
    free(s);
    /* 开通撤回可见：保留原文 */
    s = cc_md_mark_deleted(k_row, CC_DEL_RECALLED, NULL, false, NULL, vr, &keeps);
    CHECK(s && has(s, "hola") && has(s, "\"is_deleted\":true") && !has(s, "deleted_by"));
    CHECK(keeps);
    free(s);
    /* 管理员撤回：任何权益都去掉原文；开通撤回可见时服务端返回占位 */
    s = cc_md_mark_deleted(k_row, CC_DEL_RECALLED, "admin", true, NULL, vr | ph, &keeps);
    CHECK(s && !has(s, "hola") && has(s, "\"deleted_reason\":2") && has(s, "\"recalled_by_admin\":true"));
    CHECK(keeps);
    free(s);
    s = cc_md_mark_deleted(k_row, CC_DEL_RECALLED_BY_ADMIN, NULL, false, NULL, ph, &keeps);
    CHECK(s && !has(s, "hola") && has(s, "\"recalled_by_admin\":true"));
    CHECK(!keeps);
    free(s);
    /* 为对方删除（4）：两项任一；对方清空（3）：只认 peer_history_view */
    s = cc_md_mark_deleted(k_row, CC_DEL_DELETED_FOR_BOTH, NULL, false, NULL, ph, &keeps);
    CHECK(s && has(s, "hola") && keeps);
    free(s);
    s = cc_md_mark_deleted(k_row, CC_DEL_HISTORY_CLEARED, NULL, false, NULL, vr, &keeps);
    CHECK(s && !has(s, "hola") && !keeps);
    free(s);
    /* 重复标记幂等（键不重复） */
    s = cc_md_mark_deleted(k_row, CC_DEL_RECALLED, "u2", false, NULL, vr, NULL);
    char *s2 = cc_md_mark_deleted(s, CC_DEL_RECALLED, "u2", false, NULL, vr, NULL);
    CHECK(s && s2 && strcmp(s, s2) == 0);
    free(s);
    free(s2);
    CHECK(cc_md_mark_deleted("[1]", 1, NULL, false, NULL, 0, NULL) == NULL);
    CHECK(cc_md_mark_deleted("not json", 1, NULL, false, NULL, 0, NULL) == NULL);
}

void test_md_unit_quote_peer_kind(void) {
    const char *row = "{\"id\":\"m5\",\"content\":\"x\",\"quoted_message\":{\"id\":\"m3\",\"content\":\"secret\",\"is_deleted\":false,"
                      "\"parts\":[{\"type\":\"text\",\"text\":\"secret\"}]}}";
    const char *ids[2] = { "zz", "m3" };
    char *s = cc_md_mark_quote(row, ids, 2);
    CHECK(s && !has(s, "secret") && has(s, "\"is_deleted\":true") && has(s, "\"content\":\"x\"") && has(s, "\"content\":null"));
    free(s);
    CHECK(cc_md_mark_quote(row, ids, 1) == NULL); /* 不引用 zz */
    CHECK(cc_md_mark_quote("{\"id\":\"a\"}", ids, 2) == NULL);

    /* peer-events 规范化：提示取法 */
    struct {
        const char *in, *notice;
    } cases[] = {
        { "{\"events\":[{\"type\":\"history_cleared\",\"at\":\"" T1 "\"},{\"type\":\"chat_deleted\",\"at\":\"" T2 "\"}],"
          "\"removed_by_peer\":false}", "\"notice\":\"chat_deleted\"" },
        { "{\"events\":[{\"type\":\"chat_deleted\",\"at\":\"" T1 "\"},{\"type\":\"friend_removed\",\"at\":\"" T2 "\"}],"
          "\"removed_by_peer\":true}", "\"notice\":\"friend_removed\"" },
        { "{\"events\":[{\"type\":\"friend_removed\",\"at\":\"" T2 "\"}],\"removed_by_peer\":false}", "\"notice\":null" },
        { "{\"events\":[],\"removed_by_peer\":false}", "\"notice\":null" },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        cj_doc *d = cj_read(cases[i].in, strlen(cases[i].in), NULL);
        char *n = cc_md_peer_normalize("r1", cj_doc_get_root(d));
        CHECK(n && has(n, cases[i].notice) && has(n, "\"room_id\":\"r1\""));
        if (i == 0) CHECK(n && has(n, "\"at_ms\":1796637602000"));
        free(n);
        cj_doc_free(d);
    }
    cj_doc *d = cj_read("{\"events\":3}", 12, NULL);
    CHECK(cc_md_peer_normalize("r1", cj_doc_get_root(d)) == NULL);
    cj_doc_free(d);

    /* 显示分类 */
    uint32_t vr = 1u << CC_FEAT_VIEW_RECALLED, ph = 1u << CC_FEAT_PEER_HISTORY_VIEW;
    cc_message m;
    memset(&m, 0, sizeof m);
    m.content = "hola";
    CHECK_INT(cc_md_deleted_kind(vr, &m), CC_MSG_DEL_NONE);
    m.is_deleted = true;
    m.deleted_reason = CC_DEL_RECALLED;
    CHECK_INT(cc_md_deleted_kind(vr, &m), CC_MSG_DEL_RETAINED_RECALLED);
    CHECK_INT(cc_md_deleted_kind(0, &m), CC_MSG_DEL_RECALLED); /* 未开通：有原文也按占位（收窄后还没擦） */
    m.deleted_reason = CC_DEL_DELETED_FOR_BOTH;
    CHECK_INT(cc_md_deleted_kind(ph, &m), CC_MSG_DEL_RETAINED_PEER_DELETED);
    CHECK_INT(cc_md_deleted_kind(0, &m), CC_MSG_DEL_PURGED);
    m.deleted_reason = CC_DEL_HISTORY_CLEARED;
    CHECK_INT(cc_md_deleted_kind(ph, &m), CC_MSG_DEL_RETAINED_PEER_CLEARED);
    CHECK_INT(cc_md_deleted_kind(vr, &m), CC_MSG_DEL_PURGED);
    m.deleted_reason = CC_DEL_RECALLED;
    m.recalled_by_admin = true;
    CHECK_INT(cc_md_deleted_kind(vr | ph, &m), CC_MSG_DEL_ADMIN);
    m.recalled_by_admin = false;
    m.content = "  ";
    CHECK_INT(cc_md_deleted_kind(vr, &m), CC_MSG_DEL_RECALLED); /* 占位（正文已去掉） */
    m.deleted_reason = CC_DEL_NONE;
    CHECK_INT(cc_md_deleted_kind(vr, &m), CC_MSG_DEL_RECALLED);
    m.deleted_reason = CC_DEL_ACCOUNT_PURGED;
    m.content = "x";
    CHECK_INT(cc_md_deleted_kind(vr | ph, &m), CC_MSG_DEL_PURGED);
    CHECK_INT(cc_md_deleted_kind(vr, NULL), CC_MSG_DEL_NONE);
}

/* ---------------------------------------------------------------- 桩宿主（不经网络） */

typedef struct {
    uint64_t sess;
    int calls, emits, fails, fail_kind;
    cc_db *db;
} stub;

static struct cc_db *st_db(void *ctx) { return ((stub *)ctx)->db; }

static int st_call(void *ctx, const cc_api_req *q, cc_api_result *r) {
    (void)q;
    ((stub *)ctx)->calls++;
    memset(r, 0, sizeof *r);
    r->fail = CC_FAIL_OFFLINE;
    return -1;
}
static uint64_t st_session(void *ctx, char *uid, size_t cap) {
    if (uid && cap) snprintf(uid, cap, "u1");
    return ((stub *)ctx)->sess;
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

/* 会话变了：排队时的命令不发请求、以 cancelled 结束；实时事件丢弃；缓存换会话清空；参数不合法 */
void test_md_unit_session(void) {
    stub S = { 2, 0, 0, 0, 0, NULL };
    cc_md_host h;
    memset(&h, 0, sizeof h);
    h.ctx = &S;
    h.db = st_db;
    h.call = st_call;
    h.session = st_session;
    h.emit = st_emit;
    h.emit_fail = st_emit_fail;
    h.fail_local = st_fail_local;
    cc_md *md = cc_md_new(&h);
    CHECK(md != NULL);
    CHECK(cc_md_new(NULL) == NULL);
    cc_md_run(md, CC_MD_CMD_RECALL, 7, "r1", "[\"m1\"]", 0, 1, NULL);
    CHECK_INT(S.calls, 0);
    CHECK_INT(S.fails, 1);
    CHECK_INT(S.fail_kind, CC_FAIL_CANCELLED);
    cc_md_run(md, CC_MD_CMD_HIDE, 8, "r1", "[\"m1\"]", 0, 1, NULL);
    cc_md_run(md, CC_MD_CMD_CHAT_DELETE, 9, "r1", NULL, 0, 1, NULL);
    cc_md_run(md, CC_MD_CMD_PEER, 10, "r1", NULL, 0, 1, NULL);
    CHECK_INT(S.calls, 0);
    CHECK_INT(S.fails, 4);
    /* 参数在执行时再校验一次 */
    cc_md_run(md, CC_MD_CMD_RECALL, 11, "r1", "[\"local-1\"]", 0, 2, NULL);
    cc_md_run(md, CC_MD_CMD_HIDE, 12, "r1", "[]", 0, 2, NULL);
    cc_md_run(md, CC_MD_CMD_HIDE, 13, "r1", "{", 0, 2, NULL);
    CHECK_INT(S.calls, 0);
    CHECK_INT(S.fails, 7);
    CHECK_INT(S.fail_kind, CC_FAIL_UNKNOWN);
    /* 网络失败：一次请求、失败事件 */
    cc_md_run(md, CC_MD_CMD_RECALL, 14, "r1", "[\"m1\",\"m2\"]", 0, 2, NULL);
    CHECK_INT(S.calls, 1);
    CHECK_INT(S.fails, 8);
    CHECK_INT(S.fail_kind, CC_FAIL_OFFLINE);
    /* 旧会话的实时事件、截断点不处理 */
    cc_md_run(md, CC_MD_CMD_WS, 0, "{\"type\":\"chat_deleted\",\"room_id\":\"r1\",\"deleted_at\":\"" T1 "\"}",
              NULL, CC_WSE_CHAT_DELETED, 1, NULL);
    CHECK_INT((int)cc_md_test_cutoffs(md), 0);
    const char *rooms[1] = { "r1" };
    int64_t cut[1] = { 5 };
    cc_md_cutoffs(md, 1, rooms, cut, 1);
    CHECK_INT((int)cc_md_test_cutoffs(md), 0);
    /* 账号数据没打开（db 为 NULL）：没截断成，不记截断点，下次同步再做（复核 A5） */
    cc_md_cutoffs(md, 2, rooms, cut, 1);
    CHECK_INT((int)cc_md_test_cutoffs(md), 0);
    fresh();
    CHECK_INT(cc_db_open(g_dir, "u1", &S.db), 0);
    cc_md_cutoffs(md, 2, rooms, cut, 1);
    CHECK_INT((int)cc_md_test_cutoffs(md), 1);
    cc_md_run(md, CC_MD_CMD_WS, 0, "{\"type\":\"chat_deleted\",\"room_id\":\"r2\",\"deleted_at\":\"" T1 "\"}",
              NULL, CC_WSE_CHAT_DELETED, 2, NULL);
    CHECK_INT((int)cc_md_test_cutoffs(md), 2);
    S.sess = 3; /* 换会话：缓存清掉 */
    cc_md_cutoffs(md, 3, rooms, cut, 1);
    CHECK_INT((int)cc_md_test_cutoffs(md), 1);
    cc_md_reset(md);
    CHECK_INT((int)cc_md_test_cutoffs(md), 0);
    /* 截断失败（库拒绝这个会话 ID）：同样不记；能截断的照记 */
    char longid[CC_DB_ID_MAX + 8];
    memset(longid, 'x', sizeof longid - 1);
    longid[sizeof longid - 1] = 0;
    const char *bad[1] = { longid };
    cc_md_cutoffs(md, 3, bad, cut, 1);
    CHECK_INT((int)cc_md_test_cutoffs(md), 0);
    cc_md_cutoffs(md, 3, rooms, cut, 1);
    CHECK_INT((int)cc_md_test_cutoffs(md), 1);
    cc_md_reset(md);
    cc_db_close(S.db);
    S.db = NULL;
    /* 事件分拣 */
    const char *del = "{\"type\":\"message_update\",\"update_type\":\"deleted\"}";
    const char *edit = "{\"type\":\"message_update\",\"update_type\":\"edited\",\"is_deleted\":true}";
    const char *old = "{\"type\":\"message_update\",\"is_deleted\":true}";
    CHECK(cc_md_wants(CC_WSE_MESSAGE_UPDATE, del, strlen(del)));
    CHECK(!cc_md_wants(CC_WSE_MESSAGE_UPDATE, edit, strlen(edit)));
    CHECK(cc_md_wants(CC_WSE_MESSAGE_UPDATE, old, strlen(old)));
    CHECK(cc_md_wants(CC_WSE_MESSAGES_HIDDEN, "{}", 2));
    CHECK(!cc_md_wants(CC_WSE_MESSAGE, "{}", 2));
    char buf[8];
    CHECK_INT(cc_md_peer_get(md, "r1", buf, sizeof buf), 0);
    cc_md_free(md);
}

/* ---------------------------------------------------------------- 端到端 */

/* 单条撤回：DELETE；窗口行改占位（去原文、取消置顶），引用它的行引用变占位；缓存删掉该行；参数校验 */
void test_md_recall_single(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    s_route("DELETE", "/rooms/r1/messages/m3", 200, 0,
            "{\"id\":\"m3\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"\",\"is_deleted\":true,\"deleted_reason\":2,"
            "\"created_at\":\"" T3 "\"}");
    s_route("DELETE", "/rooms/r1/messages/m2", 200, 0,
            "{\"id\":\"m2\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"content\":\"\",\"is_deleted\":true,\"deleted_reason\":1,"
            "\"created_at\":\"" T2 "\"}");
    env E;
    if (!env_up(&E, false)) goto out;
    const char *one[1] = { "m2" };
    CHECK(cc_msg_recall(E.c, "r1", one, 1) == 0); /* 未登录 */
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) goto out;
    CHECK(tl_msg(E.c, "r1", "m3").pinned);
    /* 参数 */
    const char *bad1[1] = { "local-0000" }, *bad2[1] = { "a/b" }, *bad3[1] = { NULL };
    CHECK(cc_msg_recall(E.c, "r1", bad1, 1) == 0);
    CHECK(cc_msg_recall(E.c, "r1", bad2, 1) == 0);
    CHECK(cc_msg_recall(E.c, "r1", bad3, 1) == 0);
    CHECK(cc_msg_recall(E.c, "r1", one, 0) == 0);
    CHECK(cc_msg_recall(E.c, "r1", NULL, 1) == 0);
    CHECK(cc_msg_recall(E.c, "../x", one, 1) == 0);
    CHECK(cc_msg_recall(E.c, "r1", one, CC_MSG_DELETE_MAX + 1) == 0);
    CHECK(cc_chat_delete(E.c, "r1", true, true) == 0);

    cc_req r = cc_msg_recall(E.c, "r1", one, 1);
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"recalled_ids\":[\"m2\"]") &&
          has(L.ev[i].payload, "\"skipped\":[]"));
    msginfo mi = tl_msg(E.c, "r1", "m2");
    CHECK(mi.found && mi.deleted && mi.reason == 1 && mi.content[0] == 0 && mi.kind == CC_MSG_DEL_RECALLED);
    /* 管理员撤回（服务端回 2）：引用 m3 的 m5 引用变占位 */
    const char *three[1] = { "m3" };
    r = cc_msg_recall(E.c, "r1", three, 1);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    mi = tl_msg(E.c, "r1", "m3");
    CHECK(mi.found && mi.deleted && mi.reason == 2 && mi.admin && !mi.pinned && mi.kind == CC_MSG_DEL_ADMIN);
    CHECK(tl_msg(E.c, "r1", "m5").quote_deleted);
    CHECK_INT(s_count("DELETE", "/rooms/r1/messages/m3"), 1);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/recall-batch"), 0);
    /* 失败（无权限）：行不动 */
    s_route("DELETE", "/rooms/r1/messages/m4", 403, 0, "{\"code\":40301,\"message\":\"no\"}");
    const char *four[1] = { "m4" };
    r = cc_msg_recall(E.c, "r1", four, 1);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"forbidden\""));
    CHECK(!tl_msg(E.c, "r1", "m4").deleted);
    CHECK(!strcmp(tl_msg(E.c, "r1", "m4").content, "c-m4"));
out:
    env_down(&E);
    /* 缓存：普通撤回占位不写回（服务端不再返回），引用占位写回 */
    char j[2048];
    CHECK(!db_row("r1", "m2", NULL, 0));
    CHECK(!db_row("r1", "m3", NULL, 0));
    CHECK(db_row("r1", "m5", j, sizeof j) && !has(j, "secret-m3"));
    CHECK(db_row("r1", "m4", j, sizeof j) && has(j, "c-m4"));
}

/* 批量撤回：分批（>100）、跳过原因、旧服务端逐条回落、中途失败（已成功的落地并列出） */
void test_md_recall_batch(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    s_route("POST", "/rooms/r1/messages/recall-batch", 200, 0,
            "{\"room_id\":\"r1\",\"recalled_ids\":[\"m1\",\"m4\"],\"skipped\":[{\"id\":\"m5\",\"reason\":\"forbidden\"}]}");
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) goto out;
    const char *ids[4] = { "m1", "m4", "m5", "m1" }; /* 重复的去掉 */
    cc_req r = cc_msg_recall(E.c, "r1", ids, 4);
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"recalled_ids\":[\"m1\",\"m4\"]") &&
          has(L.ev[i].payload, "{\"id\":\"m5\",\"reason\":\"forbidden\"}"));
    char body[400];
    s_body("POST", "/rooms/r1/messages/recall-batch", 0, body, sizeof body);
    CHECK_STR(body, "{\"message_ids\":[\"m1\",\"m4\",\"m5\"]}");
    /* 他人的消息由本人撤回：按管理员撤回（原文去掉） */
    msginfo a = tl_msg(E.c, "r1", "m1"), b = tl_msg(E.c, "r1", "m4"), c5 = tl_msg(E.c, "r1", "m5");
    CHECK(a.deleted && a.reason == 2 && a.content[0] == 0);
    CHECK(b.deleted && b.reason == 2);
    CHECK(!c5.deleted);

    /* 分批：150 条 → 100 + 50，第二批失败：第一批的结果落地并列在失败 payload */
    static char idbuf[150][16];
    const char *many[150];
    for (int k = 0; k < 150; k++) {
        snprintf(idbuf[k], sizeof idbuf[k], "x%03d", k);
        many[k] = idbuf[k];
    }
    s_route("POST", "/rooms/r1/messages/recall-batch", 200, 0, "{\"room_id\":\"r1\",\"recalled_ids\":[\"x000\"],\"skipped\":[]}");
    r = cc_msg_recall(E.c, "r1", many, 150);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/recall-batch"), 3);
    s_body("POST", "/rooms/r1/messages/recall-batch", 2, body, sizeof body);
    CHECK(has(body, "\"x100\"") && !has(body, "\"x099\"") && has(body, "\"x149\""));
    /* 中途失败 */
    /* 第一批应答延迟 300ms：请求到达（已记日志）后再把路由换成 503，第二批必然失败 */
    s_route("POST", "/rooms/r1/messages/recall-batch", 200, 300, "{\"room_id\":\"r1\",\"recalled_ids\":[\"x001\"],\"skipped\":[]}");
    cc_req r2 = cc_msg_recall(E.c, "r1", many, 150);
    WAIT(E.c, &L, s_count("POST", "/rooms/r1/messages/recall-batch") >= 4, 3000);
    s_route("POST", "/rooms/r1/messages/recall-batch", 503, 0, "");
    i = finish(&E, &L, r2, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"server\"") &&
          has(L.ev[i].payload, "\"recalled_ids\":[\"x001\"]"));
    /* 响应格式不对 */
    s_route("POST", "/rooms/r1/messages/recall-batch", 200, 0, "{\"room_id\":\"r1\"}");
    const char *two[2] = { "m2", "m3" };
    r = cc_msg_recall(E.c, "r1", two, 2);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"decoding\""));
    CHECK(!tl_msg(E.c, "r1", "m2").deleted);

    /* 旧服务端：批量接口 404（没有业务码）→ 逐条 DELETE；单条 403 记为跳过 */
    s_route("POST", "/rooms/r1/messages/recall-batch", 404, 0, "");
    s_route("DELETE", "/rooms/r1/messages/m2", 200, 0,
            "{\"id\":\"m2\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"content\":\"\",\"is_deleted\":true,\"deleted_reason\":1,"
            "\"created_at\":\"" T2 "\"}");
    s_route("DELETE", "/rooms/r1/messages/m3", 403, 0, "{\"code\":40301}");
    r = cc_msg_recall(E.c, "r1", two, 2);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"recalled_ids\":[\"m2\"]") &&
          has(L.ev[i].payload, "{\"id\":\"m3\",\"reason\":\"forbidden\"}"));
    CHECK(tl_msg(E.c, "r1", "m2").deleted);
    CHECK(!tl_msg(E.c, "r1", "m3").deleted);
    /* 业务 404（带码）不回落 */
    s_route("POST", "/rooms/r1/messages/recall-batch", 404, 0, "{\"code\":40401}");
    int dels = s_count_prefix("DELETE /rooms/r1/messages/");
    r = cc_msg_recall(E.c, "r1", two, 2);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    CHECK_INT(s_count_prefix("DELETE /rooms/r1/messages/"), dels);
out:
    env_down(&E);
}

/* 权益（zh）：撤回保留原文（窗口与缓存），管理员撤回只留占位；relay 冲突 40902 原样失败 */
void test_md_retained_zh(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    s_route("GET", "/users/me/entitlements", 200, 0, k_ent_zh);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login_zh(&E, &L) || !open_room(&E, &L, "r1") || !start_ws(&E, &L)) goto out;
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m4\",\"update_type\":\"deleted\",\"is_deleted\":true,"
           "\"deleted_at\":\"" T5 "\",\"deleted_reason\":1,\"deleted_by\":\"u2\"}");
    WAIT(E.c, &L, tl_msg(E.c, "r1", "m4").deleted, 3000);
    msginfo mi = tl_msg(E.c, "r1", "m4");
    CHECK(mi.deleted && mi.reason == 1 && !strcmp(mi.content, "c-m4") && mi.kind == CC_MSG_DEL_RETAINED_RECALLED);
    /* 管理员撤回：去掉原文；引用它的行引用占位 */
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m3\",\"update_type\":\"deleted\",\"is_deleted\":true,"
           "\"recalled_by_admin\":true,\"recalled_by\":\"u9\",\"deleted_reason\":2,\"deleted_by\":\"u9\"}");
    WAIT(E.c, &L, tl_msg(E.c, "r1", "m3").deleted, 3000);
    mi = tl_msg(E.c, "r1", "m3");
    CHECK(mi.deleted && mi.admin && mi.content[0] == 0 && mi.kind == CC_MSG_DEL_ADMIN);
    CHECK(tl_msg(E.c, "r1", "m5").quote_deleted);
    /* 旧服务端的 message_update（没有 deleted_reason / update_type）按撤回 */
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m1\",\"is_deleted\":true}");
    WAIT(E.c, &L, tl_msg(E.c, "r1", "m1").deleted, 3000);
    mi = tl_msg(E.c, "r1", "m1");
    CHECK(mi.deleted && mi.reason == 1 && !strcmp(mi.content, "c-m1"));
    /* 编辑类 message_update 不归本模块 */
    s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"update_type\":\"edited\",\"content\":\"e\","
           "\"is_deleted\":false}");
    WAIT(E.c, &L, !strcmp(tl_msg(E.c, "r1", "m2").content, "e"), 3000);
    CHECK(!tl_msg(E.c, "r1", "m2").deleted);
    /* relay 冲突：原样失败 */
    s_route("DELETE", "/rooms/r1/messages/m2", 409, 0, "{\"code\":40902,\"message\":\"relay\"}");
    const char *one[1] = { "m2" };
    cc_req r = cc_msg_recall(E.c, "r1", one, 1);
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && L.ev[i].code == 40902);
out:
    env_down(&E);
    char j[2048];
    CHECK(db_row("r1", "m4", j, sizeof j) && has(j, "c-m4") && has(j, "\"is_deleted\":true"));
    CHECK(db_row("r1", "m3", j, sizeof j) && !has(j, "c-m3") && has(j, "\"recalled_by_admin\":true")); /* 开通时服务端返回占位 */
}

/* 仅自己删除：POST hide（skipped 也删）；他端 messages_hidden；40902 与已知 relay_only 只删本地 */
void test_md_hide(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    s_route("POST", "/rooms/r1/messages/hide", 200, 0, "{\"room_id\":\"r1\",\"hidden_ids\":[\"m2\"],\"skipped_ids\":[\"m4\"]}");
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1") || !start_ws(&E, &L)) goto out;
    const char *ids[2] = { "m2", "m4" };
    cc_req r = cc_msg_hide(E.c, "r1", ids, 2);
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"hidden_ids\":[\"m2\"]") &&
          has(L.ev[i].payload, "\"skipped_ids\":[\"m4\"]") && has(L.ev[i].payload, "\"local_only\":false"));
    CHECK(!tl_msg(E.c, "r1", "m2").found);
    CHECK(!tl_msg(E.c, "r1", "m4").found);
    CHECK_INT((int)tl_count(E.c, "r1"), 3);
    /* 他端隐藏 */
    s_push("{\"type\":\"messages_hidden\",\"room_id\":\"r1\",\"message_ids\":[\"m1\",\"bad/id\"]}");
    WAIT(E.c, &L, !tl_msg(E.c, "r1", "m1").found, 3000);
    CHECK(!tl_msg(E.c, "r1", "m1").found);
    /* 40902：剩下的只删本地 */
    s_route("POST", "/rooms/r1/messages/hide", 409, 0, "{\"code\":40902}");
    const char *one[1] = { "m3" };
    r = cc_msg_hide(E.c, "r1", one, 1);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"local_only\":true") &&
          has(L.ev[i].payload, "\"hidden_ids\":[\"m3\"]"));
    CHECK(!tl_msg(E.c, "r1", "m3").found);
    /* 其他失败：行不动 */
    s_route("POST", "/rooms/r1/messages/hide", 403, 0, "{\"code\":40301}");
    const char *five[1] = { "m5" };
    r = cc_msg_hide(E.c, "r1", five, 1);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    CHECK(tl_msg(E.c, "r1", "m5").found);
    /* 运行模式已知为 relay_only：不请求 */
    s_route("GET", "/settings/general", 200, 0, k_settings_relay);
    cc_req sy = cc_chat_list_sync(E.c);
    finish(&E, &L, sy, 5000);
    int posts = s_count("POST", "/rooms/r1/messages/hide");
    r = cc_msg_hide(E.c, "r1", five, 1);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"local_only\":true"));
    CHECK_INT(s_count("POST", "/rooms/r1/messages/hide"), posts);
    CHECK(!tl_msg(E.c, "r1", "m5").found);
out:
    env_down(&E);
    CHECK(!db_row("r1", "m2", NULL, 0));
    CHECK(!db_row("r1", "m4", NULL, 0));
}

/* 对方清空 / 为对方删除：不保留时截断；保留时标记原因并刷新 peer-events；删好友刷新对应私聊 */
void test_md_history_cleared(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    s_route("GET", "/users/me/entitlements", 200, 0, k_ent_zh);
    s_route("GET", "/rooms/r1/peer-events", 200, 0,
            "{\"room_id\":\"r1\",\"events\":[{\"type\":\"chat_deleted\",\"at\":\"" T4 "\"}],\"removed_by_peer\":false}");
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login_zh(&E, &L) || !open_room(&E, &L, "r1") || !open_room(&E, &L, "r2") || !start_ws(&E, &L)) goto out;
    /* 保留（为对方删除，4）：T4 及之前的行标记、原文保留；m5 不动 */
    s_push("{\"type\":\"room_history_cleared\",\"room_id\":\"r1\",\"cleared_by\":\"u2\",\"cleared_at\":\"" T4
           "\",\"deleted_reason\":4,\"for_both\":true,\"retained\":true}");
    WAIT(E.c, &L, tl_msg(E.c, "r1", "m4").deleted && efind(&L, CC_EV_PEER_EVENTS, 0, NULL, 0) >= 0, 3000);
    msginfo m1 = tl_msg(E.c, "r1", "m1"), m2 = tl_msg(E.c, "r1", "m2"), m5 = tl_msg(E.c, "r1", "m5");
    CHECK(m1.deleted && m1.reason == 4 && !strcmp(m1.content, "c-m1") && m1.kind == CC_MSG_DEL_RETAINED_PEER_DELETED);
    CHECK(m2.deleted && m2.reason == 4); /* 本人发的也在内 */
    CHECK(tl_msg(E.c, "r1", "m4").deleted); /* 截断点那一条（等于 cleared_at）也在内 */
    CHECK(!m5.deleted);
    int pe = efind(&L, CC_EV_PEER_EVENTS, 0, NULL, 0);
    CHECK(pe >= 0 && has(L.ev[pe].payload, "\"notice\":\"chat_deleted\"") && !strcmp(L.ev[pe].msg, "r1"));
    char buf[1024];
    CHECK(cc_peer_events_get(E.c, "r1", buf, sizeof buf) > 0 && has(buf, "chat_deleted"));
    CHECK_INT(cc_peer_events_get(E.c, "r1", buf, 4), CC_ERR_TOO_BIG);
    CHECK_INT(cc_peer_events_get(E.c, "r2", buf, sizeof buf), 0);
    /* 删好友：刷新与该好友的私聊（内容没变不重复推事件） */
    int gets = s_count("GET", "/rooms/r1/peer-events");
    s_push("{\"type\":\"friendship_deleted\",\"user_id\":\"u2\"}");
    WAIT(E.c, &L, s_count("GET", "/rooms/r1/peer-events") > gets, 3000);
    idle(E.c, &L, 200);
    CHECK_INT(ecount(&L, CC_EV_PEER_EVENTS, NULL), 1);
    s_push("{\"type\":\"friendship_deleted\",\"user_id\":\"nobody\"}");
    /* 不保留（群主清空 r2）：截断 */
    s_push("{\"type\":\"room_history_cleared\",\"room_id\":\"r2\",\"cleared_by\":\"u3\",\"cleared_at\":\"" T1
           "\",\"deleted_reason\":3}");
    WAIT(E.c, &L, !tl_msg(E.c, "r2", "n1").found, 3000);
    CHECK(!tl_msg(E.c, "r2", "n1").found);
    CHECK(tl_msg(E.c, "r2", "n2").found);
out:
    env_down(&E);
    char j[2048];
    CHECK(db_row("r1", "m1", j, sizeof j) && has(j, "\"deleted_reason\":4") && has(j, "c-m1"));
    CHECK(!db_row("r2", "n1", NULL, 0));
}

/* peer-events：未开通不请求；开通后请求；403 清空；格式不对失败 */
void test_md_peer_events(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    s_route("GET", "/rooms/r1/peer-events", 200, 0,
            "{\"room_id\":\"r1\",\"events\":[{\"type\":\"friend_removed\",\"at\":\"" T2 "\"}],\"removed_by_peer\":true}");
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L)) goto out;
    cc_req r = cc_peer_events_load(E.c, "r1");
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"events\":[]") && has(L.ev[i].payload, "\"notice\":null"));
    CHECK_INT(s_count("GET", "/rooms/r1/peer-events"), 0);
    /* 开通 */
    s_route("GET", "/users/me/entitlements", 200, 0, k_ent_zh);
    cc_req er = cc_entitlements_refresh(E.c);
    finish(&E, &L, er, 5000);
    WAIT(E.c, &L, cc_feature_enabled(E.c, CC_FEAT_PEER_HISTORY_VIEW), 3000);
    r = cc_peer_events_load(E.c, "r1");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"notice\":\"friend_removed\""));
    CHECK_INT(s_count("GET", "/rooms/r1/peer-events"), 1);
    int before = ecount(&L, CC_EV_PEER_EVENTS, NULL);
    /* 403：缓存清空并推事件 */
    s_route("GET", "/rooms/r1/peer-events", 403, 0, "{\"code\":40301}");
    r = cc_peer_events_load(E.c, "r1");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    CHECK_INT(ecount(&L, CC_EV_PEER_EVENTS, NULL), before + 1);
    char buf[512];
    CHECK(cc_peer_events_get(E.c, "r1", buf, sizeof buf) > 0 && has(buf, "\"notice\":null"));
    /* 格式不对 */
    s_route("GET", "/rooms/r1/peer-events", 200, 0, "{\"events\":\"x\"}");
    r = cc_peer_events_load(E.c, "r1");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"decoding\""));
    /* 退出后清空 */
    cc_req lo = cc_auth_logout(E.c);
    finish(&E, &L, lo, 8000);
    CHECK_INT(cc_peer_events_get(E.c, "r1", buf, sizeof buf), 0);
    CHECK(cc_peer_events_load(E.c, "r1") == 0);
out:
    env_down(&E);
}

/* 删除聊天：请求体、截断、会话从列表移除；他端 chat_deleted 截断；失败 */
void test_md_chat_delete(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    s_route("POST", "/chats/r1/delete", 200, 0,
            "{\"room_id\":\"r1\",\"deleted_at\":\"2026-12-07T10:00:09.123456+00:00\",\"for_both\":true,\"left_group\":false,"
            "\"deleted_count\":5}");
    s_route("POST", "/chats/r2/delete", 400, 0, "{\"code\":42201,\"message\":\"群聊不支持同时为对方删除\"}");
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1") || !open_room(&E, &L, "r2") || !start_ws(&E, &L)) goto out;
    CHECK(row_in_list(E.c, "r1"));
    cc_req r = cc_chat_delete(E.c, "r1", true, false);
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"deleted_count\":5"));
    char body[200];
    s_body("POST", "/chats/r1/delete", 0, body, sizeof body);
    CHECK_STR(body, "{\"for_both\":true,\"leave_group\":false}");
    CHECK_INT((int)tl_count(E.c, "r1"), 0);
    WAIT(E.c, &L, !row_in_list(E.c, "r1"), 3000);
    CHECK(!row_in_list(E.c, "r1"));
    /* 失败 */
    r = cc_chat_delete(E.c, "r2", true, false);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && L.ev[i].code == 42201);
    CHECK_INT((int)tl_count(E.c, "r2"), 2);
    /* 他端删除聊天（r2） */
    s_push("{\"type\":\"chat_deleted\",\"room_id\":\"r2\",\"deleted_at\":\"" T1 "\",\"for_both\":false,\"left_group\":false}");
    WAIT(E.c, &L, !tl_msg(E.c, "r2", "n1").found, 3000);
    CHECK(!tl_msg(E.c, "r2", "n1").found);
    CHECK(tl_msg(E.c, "r2", "n2").found);
    /* 响应缺 deleted_at */
    s_route("POST", "/chats/r2/delete", 200, 0, "{\"room_id\":\"r2\"}");
    r = cc_chat_delete(E.c, "r2", false, true);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"decoding\""));
    s_body("POST", "/chats/r2/delete", 1, body, sizeof body);
    CHECK_STR(body, "{\"for_both\":false,\"leave_group\":true}");
out:
    env_down(&E);
    CHECK(!db_row("r1", "m5", NULL, 0));
}

/* 离线对账：断线期间 m3 被撤回（服务端不再返回）、m4 被编辑、m2 被他端隐藏 → 重连后删掉 m2、m3，m4 换内容（窗口与缓存）；
 * 会话列表带 history_cleared_at 时按它截断（缓存里没打开的会话也截断） */
void test_md_offline_reconcile(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1") || !open_room(&E, &L, "r2") || !start_ws(&E, &L)) goto out;
    CHECK_INT((int)tl_count(E.c, "r1"), 5);
    /* 断线期间服务端变化 */
    char m[4][900], body[5000];
    msg(m[0], sizeof m[0], "r1", "m1", "u2", T1, "c-m1", NULL);
    msg(m[1], sizeof m[1], "r1", "m4", "u2", T4, "edited-m4", NULL);
    msg(m[2], sizeof m[2], "r1", "m5", "u2", T5, "c-m5", "m3");
    snprintf(body, sizeof body, "[%s,%s,%s]", m[0], m[1], m[2]);
    s_route("GET", "/rooms/r1/messages*", 200, 0, body);
    char c1[600], c2[600], all[1400];
    chat(c1, sizeof c1, "r1", "private", "u2", NULL);
    chat(c2, sizeof c2, "r2", "group", NULL, ",\"history_cleared_at\":\"" T1 "\"");
    snprintf(all, sizeof all, "[%s,%s]", c1, c2);
    s_route("GET", "/chats", 200, 0, all);
    int ready = ecount(&L, CC_EV_WS_RESYNC, NULL);
    cc_mutex_lock(&g.mu);
    g.ws_drop = 1;
    cc_mutex_unlock(&g.mu);
    WAIT(E.c, &L, ecount(&L, CC_EV_WS_RESYNC, NULL) > ready && !tl_msg(E.c, "r1", "m3").found &&
                      !tl_msg(E.c, "r2", "n1").found, 8000);
    CHECK(efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0);
    CHECK(!tl_msg(E.c, "r1", "m2").found);
    CHECK(!tl_msg(E.c, "r1", "m3").found);
    CHECK(!strcmp(tl_msg(E.c, "r1", "m4").content, "edited-m4"));
    CHECK(tl_msg(E.c, "r1", "m1").found && tl_msg(E.c, "r1", "m5").found);
    CHECK(!tl_msg(E.c, "r2", "n1").found);
    CHECK(tl_msg(E.c, "r2", "n2").found);
    cc_tl_test_state st;
    CHECK(cc_tl_test_state_get(cc_core_test_tl(E.c), "r1", &st) && !st.need_reconcile);
    /* 同一截断点再次同步不重复截断 */
    size_t ncut = cc_md_test_cutoffs(cc_core_test_md(E.c));
    CHECK_INT((int)ncut, 1);
    cc_req sy = cc_chat_list_sync(E.c);
    finish(&E, &L, sy, 5000);
    CHECK_INT((int)cc_md_test_cutoffs(cc_core_test_md(E.c)), 1);
out:
    env_down(&E);
    char j[2048];
    CHECK(!db_row("r1", "m2", NULL, 0));
    CHECK(!db_row("r1", "m3", NULL, 0));
    CHECK(db_row("r1", "m4", j, sizeof j) && has(j, "edited-m4"));
    CHECK(!db_row("r2", "n1", NULL, 0));
}

/* 对账失败：记下待对账，按对账自己的退避到点重试成功（补拉同时失败也不拖住）；空页不对账 */
void test_md_reconcile_retry(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1") || !start_ws(&E, &L)) goto out;
    s_route("GET", "/rooms/r1/messages*", 503, 0, "");
    int ready = ecount(&L, CC_EV_WS_RESYNC, NULL);
    cc_mutex_lock(&g.mu);
    g.ws_drop = 1;
    cc_mutex_unlock(&g.mu);
    cc_tl_test_state st;
    memset(&st, 0, sizeof st);
    WAIT(E.c, &L, ecount(&L, CC_EV_WS_RESYNC, NULL) > ready &&
                      cc_tl_test_state_get(cc_core_test_tl(E.c), "r1", &st) && st.need_reconcile, 5000);
    CHECK(st.need_reconcile);
    CHECK_INT((int)tl_count(E.c, "r1"), 5);
    r1_messages(true, NULL); /* 恢复：m3 已不在 */
    WAIT(E.c, &L, !tl_msg(E.c, "r1", "m3").found, 8000);
    CHECK(!tl_msg(E.c, "r1", "m3").found);
    CHECK(cc_tl_test_state_get(cc_core_test_tl(E.c), "r1", &st) && !st.need_reconcile);
    /* 空页：不对账 */
    s_route("GET", "/rooms/r1/messages*", 200, 0, "[]");
    ready = ecount(&L, CC_EV_WS_RESYNC, NULL);
    cc_mutex_lock(&g.mu);
    g.ws_drop = 1;
    cc_mutex_unlock(&g.mu);
    WAIT(E.c, &L, ecount(&L, CC_EV_WS_RESYNC, NULL) > ready, 5000);
    idle(E.c, &L, 400);
    CHECK_INT((int)tl_count(E.c, "r1"), 4);
out:
    env_down(&E);
}

/* 对账失败的重试分类（318046a20 复核 L1 / L2）：429 记待对账并按退避重试成功；带非令牌业务码的 401、400 不记 */
void test_md_reconcile_retry_kinds(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1") || !start_ws(&E, &L)) goto out;
    static const struct {
        int status;
        const char *body;
        bool retry;
    } k[] = {
        { 429, "{\"code\":42901,\"message\":\"slow down\"}", true },
        { 401, "{\"code\":40004,\"message\":\"nope\"}", false },
        { 400, "{\"code\":42201,\"message\":\"bad\"}", false },
        { 502, "", true },
    };
    for (size_t n = 0; n < sizeof k / sizeof k[0]; n++) {
        s_route("GET", "/rooms/r1/messages*", k[n].status, 0, k[n].body);
        int gets = s_count_prefix("GET /rooms/r1/messages");
        int ready = ecount(&L, CC_EV_WS_RESYNC, NULL);
        cc_mutex_lock(&g.mu);
        g.ws_drop = 1;
        cc_mutex_unlock(&g.mu);
        WAIT(E.c, &L, ecount(&L, CC_EV_WS_RESYNC, NULL) > ready && s_count_prefix("GET /rooms/r1/messages") > gets, 5000);
        idle(E.c, &L, 400);
        cc_tl_test_state st;
        memset(&st, 0, sizeof st);
        CHECK(cc_tl_test_state_get(cc_core_test_tl(E.c), "r1", &st));
        if (st.need_reconcile != k[n].retry) fprintf(stderr, "  status %d: need_reconcile=%d\n", k[n].status, st.need_reconcile);
        CHECK(st.need_reconcile == k[n].retry);
        cc_session_info si;
        cc_session_get(E.c, &si);
        CHECK(si.logged_in); /* 带业务码的 401 不触发刷新、不结束会话 */
        if (k[n].retry) { /* 恢复后按退避（1 s 起）重试成功，标记清除 */
            r1_messages(false, NULL);
            WAIT(E.c, &L, cc_tl_test_state_get(cc_core_test_tl(E.c), "r1", &st) && !st.need_reconcile, 8000);
            CHECK(!st.need_reconcile);
        } else {
            r1_messages(false, NULL);
        }
    }
out:
    env_down(&E);
}

/* 多页对账：窗口比一页大时按 before_id 往前拉，覆盖到窗口最旧一条；页数上限内只对拉到的范围 */
static void pages_routes(bool after) {
    char a[900], b[900], body[2000];
    snprintf(body, sizeof body, "[%s,%s]", msg(a, sizeof a, "r1", "m4", "u2", T4, "c-m4", NULL),
             msg(b, sizeof b, "r1", "m5", "u2", T5, "c-m5", "m3"));
    s_route("GET", "/rooms/r1/messages?limit=2", 200, 0, body);
    if (!after) {
        snprintf(body, sizeof body, "[%s,%s]", msg(a, sizeof a, "r1", "m2", "u1", T2, "c-m2", NULL),
                 msg(b, sizeof b, "r1", "m3", "u2", T3, "c-m3", NULL));
        s_route("GET", "/rooms/r1/messages?limit=2&before_id=m4", 200, 0, body);
        snprintf(body, sizeof body, "[%s]", msg(a, sizeof a, "r1", "m1", "u2", T1, "c-m1", NULL));
        s_route("GET", "/rooms/r1/messages?limit=2&before_id=m2", 200, 0, body);
    } else { /* 断线期间 m3 撤回（不再返回）、m1 编辑 */
        snprintf(body, sizeof body, "[%s,%s]", msg(a, sizeof a, "r1", "m1", "u2", T1, "edited-m1", NULL),
                 msg(b, sizeof b, "r1", "m2", "u1", T2, "c-m2", NULL));
        s_route("GET", "/rooms/r1/messages?limit=2&before_id=m4", 200, 0, body);
        s_route("GET", "/rooms/r1/messages?limit=2&before_id=m1", 200, 0, "[]");
    }
}

static void drop_ws_and_wait(env *E, elog *L) {
    int ready = ecount(L, CC_EV_WS_RESYNC, NULL);
    cc_mutex_lock(&g.mu);
    g.ws_drop = 1;
    cc_mutex_unlock(&g.mu);
    WAIT(E->c, L, ecount(L, CC_EV_WS_RESYNC, NULL) > ready, 5000);
    CHECK(ecount(L, CC_EV_WS_RESYNC, NULL) > ready);
    idle(E->c, L, 400);
}

void test_md_reconcile_pages(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    pages_routes(false); /* 具体分页路由排在通配路由之前 */
    std_routes(NULL);
    cc_tl_test_limits(2, 0, 0, 0, 0); /* 每页 2 条 */
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1") || !start_ws(&E, &L)) goto out;
    for (int k = 0; k < 2; k++) {
        cc_req r = cc_timeline_load_older(E.c, "r1");
        finish(&E, &L, r, 5000);
    }
    CHECK_INT((int)tl_count(E.c, "r1"), 5);
    pages_routes(true);
    /* 页数上限 1：只对最新一页（m4..m5），更早的 m3 不动 */
    cc_tl_test_reconcile_pages(1);
    drop_ws_and_wait(&E, &L);
    CHECK(tl_msg(E.c, "r1", "m3").found);
    CHECK(!strcmp(tl_msg(E.c, "r1", "m1").content, "c-m1"));
    CHECK_INT(s_count("GET", "/rooms/r1/messages?limit=2&before_id=m4"), 1); /* 只有打开后翻页那一次 */
    /* 上限 4：往前拉到窗口最旧 m1 为止 → m3 删除、m1 换内容，不再多拉 */
    cc_tl_test_reconcile_pages(4);
    drop_ws_and_wait(&E, &L);
    CHECK(!tl_msg(E.c, "r1", "m3").found);
    CHECK(!strcmp(tl_msg(E.c, "r1", "m1").content, "edited-m1"));
    CHECK_INT((int)tl_count(E.c, "r1"), 4);
    CHECK_INT(s_count("GET", "/rooms/r1/messages?limit=2&before_id=m4"), 2);
    CHECK_INT(s_count("GET", "/rooms/r1/messages?limit=2&before_id=m1"), 0);
out:
    env_down(&E);
    char j[2048];
    CHECK(!db_row("r1", "m3", NULL, 0));
    CHECK(db_row("r1", "m1", j, sizeof j) && has(j, "edited-m1"));
}

/* T084 独立复核：019 前服务端批量接口 405 回落逐条（A2）；一批里本人与他人的消息分组落地（A3）；中途失败带已收到的
 * skipped（A6）；单条 DELETE 用响应里的 deleted_at（A8，zh 保留原文时写进缓存） */
void test_md_review_recall(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    s_route("GET", "/users/me/entitlements", 200, 0, k_ent_zh);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login_zh(&E, &L) || !open_room(&E, &L, "r1")) goto out;
    /* A3：同一批里 m1（u2，管理员撤回）与 m2（本人） */
    s_route("POST", "/rooms/r1/messages/recall-batch", 200, 0,
            "{\"room_id\":\"r1\",\"recalled_ids\":[\"m1\",\"m2\"],\"skipped\":[]}");
    const char *mix[2] = { "m1", "m2" };
    cc_req r = cc_msg_recall(E.c, "r1", mix, 2);
    int i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    msginfo a = tl_msg(E.c, "r1", "m1"), b = tl_msg(E.c, "r1", "m2");
    CHECK(a.deleted && a.reason == 2 && a.admin && a.content[0] == 0);
    CHECK(b.deleted && b.reason == 1 && !b.admin && !strcmp(b.content, "c-m2")); /* zh：本人撤回保留原文 */
    /* A2：批量接口 405（没有业务码）→ 逐条 DELETE；A8：用响应的 deleted_at */
    s_route("POST", "/rooms/r1/messages/recall-batch", 405, 0, "");
    s_route("DELETE", "/rooms/r1/messages/m4", 200, 0,
            "{\"id\":\"m4\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"\",\"is_deleted\":true,\"deleted_reason\":1,"
            "\"deleted_at\":\"2026-12-07T10:00:09Z\",\"created_at\":\"" T4 "\"}");
    s_route("DELETE", "/rooms/r1/messages/m5", 403, 0, "{\"code\":40301}");
    const char *two[2] = { "m4", "m5" };
    r = cc_msg_recall(E.c, "r1", two, 2);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && has(L.ev[i].payload, "\"recalled_ids\":[\"m4\"]") &&
          has(L.ev[i].payload, "{\"id\":\"m5\",\"reason\":\"forbidden\"}"));
    CHECK_INT(s_count("DELETE", "/rooms/r1/messages/m4"), 1);
    CHECK(tl_msg(E.c, "r1", "m4").deleted);
    /* 405 带业务码：不回落 */
    s_route("POST", "/rooms/r1/messages/recall-batch", 405, 0, "{\"code\":40501}");
    int dels = s_count_prefix("DELETE /rooms/r1/messages/");
    r = cc_msg_recall(E.c, "r1", two, 2);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    CHECK_INT(s_count_prefix("DELETE /rooms/r1/messages/"), dels);
    /* A6：第一批有跳过，第二批 503：失败 payload 带第一批的 recalled_ids 与 skipped */
    static char idbuf[150][16];
    const char *many[150];
    for (int k = 0; k < 150; k++) {
        snprintf(idbuf[k], sizeof idbuf[k], "y%03d", k);
        many[k] = idbuf[k];
    }
    s_route("POST", "/rooms/r1/messages/recall-batch", 200, 300,
            "{\"room_id\":\"r1\",\"recalled_ids\":[\"y000\"],\"skipped\":[{\"id\":\"y001\",\"reason\":\"forbidden\"}]}");
    int posts = s_count("POST", "/rooms/r1/messages/recall-batch");
    r = cc_msg_recall(E.c, "r1", many, 150);
    WAIT(E.c, &L, s_count("POST", "/rooms/r1/messages/recall-batch") > posts, 3000);
    s_route("POST", "/rooms/r1/messages/recall-batch", 503, 0, "");
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && has(L.ev[i].payload, "\"kind\":\"server\"") &&
          has(L.ev[i].payload, "\"recalled_ids\":[\"y000\"]") &&
          has(L.ev[i].payload, "\"skipped\":[{\"id\":\"y001\",\"reason\":\"forbidden\"}]"));
out:
    env_down(&E);
    char j[2048];
    CHECK(db_row("r1", "m4", j, sizeof j) && has(j, "\"deleted_at\":\"2026-12-07T10:00:09Z\"") && has(j, "c-m4"));
    CHECK(db_row("r1", "m2", j, sizeof j) && has(j, "\"is_deleted\":true") && has(j, "c-m2"));
}

/* 本地缓存里有没有这条（在后台线程上查，核心运行时也能看）：1 有，0 没有，-1 超时 */
typedef struct {
    const char *room, *id;
    int found, done;
} dbq;

static void on_worker_dbq(cc_tl *tl, void *u) {
    dbq *q = (dbq *)u;
    struct cc_db *db = cc_tl_test_db(tl);
    cc_db_msg m;
    int rc = db ? cc_db_msg_get(db, q->room, q->id, &m) : -1;
    if (rc == 0) cc_db_msg_clear(&m);
    q->found = rc == 0 ? 1 : 0;
    __atomic_store_n(&q->done, 1, __ATOMIC_RELEASE);
}

static int db_has(env *E, const char *room, const char *id) {
    dbq q = { room, id, -1, 0 };
    cc_tl_test_on_worker(cc_core_test_tl(E->c), on_worker_dbq, &q);
    uint64_t end = cc_now_ms() + 8000;
    while (!__atomic_load_n(&q.done, __ATOMIC_ACQUIRE) && cc_now_ms() < end) cc_sleep_ms(2);
    return __atomic_load_n(&q.done, __ATOMIC_ACQUIRE) ? q.found : -1;
}

/* T084 独立复核 A1：同一 created_at 的消息跨页时，服务端按严格 < 锚点时间往前翻会漏掉它们——满页最旧时间戳上的本地行
 * 不删；不确定之外照常删。A4：对账遇到永久性错误（404）不记待重试、不再请求。A9：服务端只是键顺序不同的行不当作不同 */
static void same_ts_routes(void) {
    char a[900], b[900], body[2000];
    /* 最新页：m5（T4）与 m4（T3）；m3 也在 T3，但服务端这一页给了 m4，下一页按 created_at < T3 不会再给 m3 */
    snprintf(body, sizeof body, "[%s,%s]", msg(a, sizeof a, "r1", "m5", "u2", T4, "c-m5", NULL),
             msg(b, sizeof b, "r1", "m4", "u2", T3, "c-m4", NULL));
    s_route("GET", "/rooms/r1/messages?limit=2", 200, 0, body);
    /* 下一页：m2 已撤回（不再返回），只剩 m1 */
    snprintf(body, sizeof body, "[%s]", msg(a, sizeof a, "r1", "m1", "u2", T1, "c-m1", NULL));
    s_route("GET", "/rooms/r1/messages?limit=2&before_id=m4", 200, 0, body);
}

void test_md_reconcile_review(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    {
        char m[5][900], body[6000];
        msg(m[0], sizeof m[0], "r1", "m1", "u2", T1, "c-m1", NULL);
        msg(m[1], sizeof m[1], "r1", "m2", "u1", T2, "c-m2", NULL);
        msg(m[2], sizeof m[2], "r1", "m3", "u2", T3, "c-m3", NULL);
        msg(m[3], sizeof m[3], "r1", "m4", "u2", T3, "c-m4", NULL);
        msg(m[4], sizeof m[4], "r1", "m5", "u2", T4, "c-m5", NULL);
        snprintf(body, sizeof body, "[%s,%s,%s,%s,%s]", m[0], m[1], m[2], m[3], m[4]);
        s_route("GET", "/rooms/r1/messages*", 200, 0, body);
    }
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1") || !start_ws(&E, &L)) goto out;
    CHECK_INT((int)tl_count(E.c, "r1"), 5);
    /* A1：之后的对账每页 2 条（具体路由排在通配之前：重新登记通配） */
    s_reset();
    same_ts_routes();
    std_routes(NULL);
    s_route("GET", "/rooms/r1/messages*", 200, 0, "[]");
    cc_tl_test_limits(2, 0, 0, 0, 0);
    drop_ws_and_wait(&E, &L);
    WAIT(E.c, &L, !tl_msg(E.c, "r1", "m2").found, 3000);
    CHECK(!tl_msg(E.c, "r1", "m2").found);  /* 确定范围内的多余行照删 */
    CHECK(tl_msg(E.c, "r1", "m3").found);   /* 与 m4 同一时刻、服务端没给：不删 */
    CHECK(tl_msg(E.c, "r1", "m1").found && tl_msg(E.c, "r1", "m4").found && tl_msg(E.c, "r1", "m5").found);
    CHECK_INT(s_count("GET", "/rooms/r1/messages?limit=2&before_id=m4"), 1);
    CHECK_INT(db_has(&E, "r1", "m2"), 0); /* 缓存同样：确定范围内删、不确定时间戳上的留着 */
    CHECK_INT(db_has(&E, "r1", "m3"), 1);
    /* A4：对账 404 → 不记待重试，到点也不再请求 */
    s_route("GET", "/rooms/r1/messages?limit=2", 404, 0, "");
    int before = s_count("GET", "/rooms/r1/messages?limit=2");
    drop_ws_and_wait(&E, &L);
    WAIT(E.c, &L, s_count("GET", "/rooms/r1/messages?limit=2") > before, 3000);
    idle(E.c, &L, 2500); /* 第一档退避 1 s：若记了待重试，这段时间里会再请求 */
    cc_tl_test_state st;
    memset(&st, 0, sizeof st);
    CHECK(cc_tl_test_state_get(cc_core_test_tl(E.c), "r1", &st) && !st.need_reconcile);
    CHECK_INT(s_count("GET", "/rooms/r1/messages?limit=2"), before + 1);
    CHECK_INT((int)tl_count(E.c, "r1"), 4);
    /* A9：内容相同、键顺序不同（room_id 在前）：不换内容（缓存里仍是原来的写法） */
    cc_tl_test_reset_limits();
    {
        char body[5000], m3[900], m4[900];
        msg(m3, sizeof m3, "r1", "m3", "u2", T3, "c-m3", NULL);
        msg(m4, sizeof m4, "r1", "m4", "u2", T3, "c-m4", NULL);
        snprintf(body, sizeof body,
                 "[%s,%s,{\"room_id\":\"r1\",\"id\":\"m1\",\"sender_id\":\"u2\",\"content\":\"c-m1\",\"message_type\":\"text\","
                 "\"created_at\":\"" T1 "\",\"is_deleted\":false,\"is_pinned\":false,\"parts\":[{\"text\":\"c-m1\",\"type\":\"text\"}]},"
                 "{\"id\":\"m5\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"edited-m5\",\"message_type\":\"text\","
                 "\"created_at\":\"" T4 "\",\"is_deleted\":false,\"is_pinned\":false,\"parts\":[{\"type\":\"text\",\"text\":\"c-m5\"}]}]", m3, m4);
        s_reset();
        std_routes(NULL);
        s_route("GET", "/rooms/r1/messages*", 200, 0, body);
    }
    drop_ws_and_wait(&E, &L);
    WAIT(E.c, &L, !strcmp(tl_msg(E.c, "r1", "m5").content, "edited-m5"), 3000);
    CHECK(!strcmp(tl_msg(E.c, "r1", "m5").content, "edited-m5")); /* 真不同的照换 */
out:
    env_down(&E);
    char j[2048];
    CHECK(!db_row("r1", "m2", NULL, 0));
    CHECK(db_row("r1", "m3", j, sizeof j)); /* 缓存里也没删 */
    CHECK(db_row("r1", "m1", j, sizeof j) && !strncmp(j, "{\"id\":\"m1\"", 10));
    CHECK(db_row("r1", "m5", j, sizeof j) && has(j, "edited-m5"));
}

/* 取消：排队中的撤回直接取消；执行中的取消后不落地 */
void test_md_cancel(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    s_route("DELETE", "/rooms/r1/messages/m4", 200, 1500,
            "{\"id\":\"m4\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"\",\"is_deleted\":true,\"deleted_reason\":2}");
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) goto out;
    const char *one[1] = { "m4" };
    cc_req r1 = cc_msg_recall(E.c, "r1", one, 1);
    cc_req r2 = cc_msg_hide(E.c, "r1", one, 1); /* 排在 r1 后面 */
    WAIT(E.c, &L, s_count("DELETE", "/rooms/r1/messages/m4") == 1, 3000);
    CHECK(cc_cancel(E.c, r2));
    CHECK(cc_cancel(E.c, r1));
    int i1 = finish(&E, &L, r1, 5000), i2 = finish(&E, &L, r2, 5000);
    CHECK(i1 >= 0 && L.ev[i1].kind == CC_EV_FAILED && has(L.ev[i1].payload, "\"kind\":\"cancelled\""));
    CHECK(i2 >= 0 && L.ev[i2].kind == CC_EV_FAILED);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/hide"), 0);
    msginfo mi = tl_msg(E.c, "r1", "m4");
    CHECK(mi.found && !mi.deleted);
out:
    env_down(&E);
}

/* 并发：两个线程同时提交隐藏，WS 同时推撤回与隐藏；全部结束后状态一致（TSan 下无报告） */
typedef struct {
    cc_core *c;
    const char *ids[3];
    cc_req reqs[20];
    int n;
} conc_arg;

static void conc_fn(void *p) {
    conc_arg *a = (conc_arg *)p;
    for (int k = 0; k < 20; k++) {
        a->reqs[k] = cc_msg_hide(a->c, "r1", &a->ids[k % 3], 1);
        if (a->reqs[k]) a->n++;
        char buf[256];
        cc_peer_events_get(a->c, "r1", buf, sizeof buf);
    }
}

static bool conc_done(const elog *L, const conc_arg *a, const conc_arg *b) {
    for (int k = 0; k < 20; k++)
        if (efinal(L, a->reqs[k]) < 0 || efinal(L, b->reqs[k]) < 0) return false;
    return true;
}

void test_md_concurrent(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(NULL);
    s_route("POST", "/rooms/r1/messages/hide", 200, 5, "{\"room_id\":\"r1\",\"hidden_ids\":[],\"skipped_ids\":[]}");
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1") || !start_ws(&E, &L)) goto out;
    conc_arg a = { E.c, { "m1", "m2", "m3" }, { 0 }, 0 }, b = { E.c, { "m2", "m3", "m4" }, { 0 }, 0 };
    cc_thread ta, tb;
    CHECK_INT(cc_thread_start(&ta, conc_fn, &a), 0);
    CHECK_INT(cc_thread_start(&tb, conc_fn, &b), 0);
    for (int k = 0; k < 10; k++) {
        s_push("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m5\",\"update_type\":\"deleted\",\"deleted_reason\":1}");
        s_push("{\"type\":\"messages_hidden\",\"room_id\":\"r1\",\"message_ids\":[\"m1\"]}");
        pump(E.c, &L);
    }
    cc_thread_join(&ta);
    cc_thread_join(&tb);
    CHECK_INT(a.n + b.n, 40);
    WAIT(E.c, &L, conc_done(&L, &a, &b), 15000);
    int done = 0;
    for (int k = 0; k < 20; k++) {
        int ia = efinal(&L, a.reqs[k]), ib = efinal(&L, b.reqs[k]);
        done += ia >= 0 && L.ev[ia].kind == CC_EV_DONE;
        done += ib >= 0 && L.ev[ib].kind == CC_EV_DONE;
    }
    CHECK_INT(done, 40);
    WAIT(E.c, &L, tl_msg(E.c, "r1", "m5").deleted && !tl_msg(E.c, "r1", "m1").found, 5000);
    CHECK(tl_msg(E.c, "r1", "m5").deleted);
    CHECK(!tl_msg(E.c, "r1", "m1").found);
out:
    env_down(&E);
}
