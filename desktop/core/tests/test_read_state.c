/* 已读与未读（022 T083）：经核心 + 环回假服务端（HTTP 与 WS）驱动。覆盖上报条件、节流合并、水位只前进、失败重试与恢复
 * （含实时连接重新就绪立即重试、不重试的失败）、换会话与退出时丢弃没发出的上报、本人与他人 message_read（未读、对方水位）、
 * 标未读与已读的交互、会话列表“标为已读”、已读详情成功与失败、relay_only 不上报。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/chat_sync.h"
#include "../src/db.h"
#include "../src/fileio.h"
#include "../src/read_state.h"
#include "../src/thread.h"
#include "../src/timeline.h"
#include "../src/ws_session.h"
#include "test.h"
#include "wssrv.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

struct cc_rs *cc_core_test_rs(cc_core *c);

/* ---------------------------------------------------------------- 假服务端 */

typedef struct {
    char method[8];
    char path[160]; /* 以 * 结尾时按前缀匹配 */
    int status;
    int delay_ms;
    char body[6144];
} route;

static struct {
    cc_mutex mu;
    bool inited;
    route routes[40];
    int nroutes;
    char log[400][200]; /* "METHOD path" */
    char logbody[400][200];
    int nlog;
    char ws_out[64][2048];
    int ws_n;
    int ws_drop;
    /* 真实订阅语义（join_mode）：房间消息只投给已 join 的连接；join 处理有延迟并回 joined；join_hold 时先不处理 */
    bool join_mode, join_hold;
    int join_delay;
    char room_out[16][2048], room_of[16][64];
    int room_n, room_dropped, room_sent, joins_seen;
} g;

static void s_reset(void) {
    if (!g.inited) cc_mutex_init(&g.mu);
    g.inited = true;
    cc_mutex_lock(&g.mu);
    g.nroutes = g.nlog = g.ws_n = g.ws_drop = 0;
    g.join_mode = g.join_hold = false;
    g.join_delay = 0;
    g.room_n = g.room_dropped = g.room_sent = g.joins_seen = 0;
    cc_mutex_unlock(&g.mu);
}

/* 设置（或替换）一条路由；按登记顺序匹配 */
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

/* 请求次数（method + 路径，忽略查询串） */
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

/* 第 k 次（从 0 起）匹配请求的体 */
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

static bool s_logged(const char *full) {
    cc_mutex_lock(&g.mu);
    bool hit = false;
    for (int i = 0; i < g.nlog && !hit; i++) hit = strcmp(g.log[i], full) == 0;
    cc_mutex_unlock(&g.mu);
    return hit;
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

/* 发布一条房间消息（join_mode：只投给已 join 该房间的连接，否则丢弃并计数） */
static void s_publish(const char *room, const char *text) {
    cc_mutex_lock(&g.mu);
    if (g.room_n < 16) {
        snprintf(g.room_of[g.room_n], sizeof g.room_of[0], "%s", room);
        snprintf(g.room_out[g.room_n++], sizeof g.room_out[0], "%s", text);
    }
    cc_mutex_unlock(&g.mu);
}

static int s_get(const int *field) {
    cc_mutex_lock(&g.mu);
    int v = *field;
    cc_mutex_unlock(&g.mu);
    return v;
}

static void s_hold(bool hold) {
    cc_mutex_lock(&g.mu);
    g.join_hold = hold;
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
    char pend[32][64], joined[32][64];
    uint64_t due[32];
    int np = 0, nj = 0;
    for (;;) {
        static char out[64][2048];
        if (g.join_mode) { /* 处理到点的 join、投递房间消息（只给已 join 的） */
            static char rout[16][2048], rof[16][64];
            cc_mutex_lock(&g.mu);
            bool hold = g.join_hold;
            int rn = g.room_n;
            for (int i = 0; i < rn; i++) {
                memcpy(rout[i], g.room_out[i], sizeof rout[i]);
                memcpy(rof[i], g.room_of[i], sizeof rof[i]);
            }
            g.room_n = 0;
            cc_mutex_unlock(&g.mu);
            uint64_t now = cc_now_ms();
            for (int i = 0; i < np;) {
                if (hold || now < due[i]) {
                    i++;
                    continue;
                }
                if (nj < 32) snprintf(joined[nj++], sizeof joined[0], "%s", pend[i]);
                char jm[160];
                snprintf(jm, sizeof jm, "{\"type\":\"joined\",\"room_id\":\"%s\"}", pend[i]);
                wsc_send_text(c, jm);
                memmove(pend[i], pend[i + 1], (size_t)(np - i - 1) * sizeof pend[0]);
                memmove(&due[i], &due[i + 1], (size_t)(np - i - 1) * sizeof due[0]);
                np--;
            }
            for (int i = 0; i < rn; i++) {
                bool sub = false;
                for (int k = 0; k < nj && !sub; k++) sub = strcmp(joined[k], rof[i]) == 0;
                if (sub) wsc_send_text(c, rout[i]);
                cc_mutex_lock(&g.mu);
                if (sub) g.room_sent++;
                else g.room_dropped++;
                cc_mutex_unlock(&g.mu);
            }
        }
        cc_mutex_lock(&g.mu);
        int n = g.ws_n;
        for (int i = 0; i < n; i++) memcpy(out[i], g.ws_out[i], sizeof out[i]);
        g.ws_n = 0;
        bool drop = g.ws_drop > 0;
        if (drop) g.ws_drop--;
        cc_mutex_unlock(&g.mu);
        if (drop) return; /* 直接断开 TCP（模拟断线） */
        for (int i = 0; i < n; i++) wsc_send_text(c, out[i]);
        int r = wsc_recv(c, buf, sizeof buf, 20);
        if (r < 0) return;
        if (r == 1 && strstr(buf, "\"type\":\"ping\"")) wsc_send_text(c, "{\"type\":\"pong\"}");
        const char *jr = r == 1 && g.join_mode && strstr(buf, "\"type\":\"join\"") ? strstr(buf, "\"room_id\":\"") : NULL;
        if (jr && np < 32) {
            jr += 11;
            size_t n = 0;
            while (jr[n] && jr[n] != '"' && n < 63) n++;
            memcpy(pend[np], jr, n);
            pend[np][n] = 0;
            cc_mutex_lock(&g.mu);
            due[np] = cc_now_ms() + (uint64_t)g.join_delay;
            g.joins_seen++;
            cc_mutex_unlock(&g.mu);
            np++;
        }
    }
}

/* ---------------------------------------------------------------- 事件 */

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char payload[1536];
} rec;

typedef struct {
    rec ev[2048];
    int n;
} elog;

static void pump(cc_core *c, elog *L) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && L->n < 2048; i++) {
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

/* 等 ms 毫秒（期间照常取事件） */
static void idle(cc_core *c, elog *L, int ms) { WAIT(c, L, false, ms); }

typedef struct {
    bool found, marked;
    int32_t unread, mention;
    char lr_id[64], lm_id[64], first_mention[64];
} rowinfo;

static rowinfo row_of(cc_core *c, const char *room) {
    rowinfo ri;
    memset(&ri, 0, sizeof ri);
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_chat *ch = &v->rows[i].chat;
        if (!ch->room_id || strcmp(ch->room_id, room) != 0) continue;
        ri.found = true;
        ri.marked = ch->marked_unread;
        ri.unread = ch->unread_count;
        ri.mention = ch->unread_mention_count;
        snprintf(ri.first_mention, sizeof ri.first_mention, "%s", ch->first_unread_mention_message_id ? ch->first_unread_mention_message_id : "");
        snprintf(ri.lr_id, sizeof ri.lr_id, "%s", ch->last_read_message_id ? ch->last_read_message_id : "");
        snprintf(ri.lm_id, sizeof ri.lm_id, "%s", ch->last_message && ch->last_message->id ? ch->last_message->id : "");
    }
    cc_chat_list_release(v);
    return ri;
}

static cc_rs_test_state rs_state(cc_core *c) {
    cc_rs_test_state st;
    cc_rs_test_state_get(cc_core_test_rs(c), &st);
    return st;
}

/* 字符串字段的副本（各自的静态缓冲，断言里直接用） */
#define RS_STR_FN(name, field)                                                 \
    static const char *name(cc_core *c) {                                      \
        static char buf[CC_RS_TEST_ID];                                        \
        cc_rs_test_state st = rs_state(c);                                     \
        snprintf(buf, sizeof buf, "%s", st.field);                             \
        return buf;                                                            \
    }
RS_STR_FN(rs_room, room)
RS_STR_FN(rs_acked, acked)
RS_STR_FN(rs_pending, pending)
RS_STR_FN(rs_sending, sending)

static const char *row_lr(cc_core *c, const char *room) {
    static char buf[64];
    snprintf(buf, sizeof buf, "%s", row_of(c, room).lr_id);
    return buf;
}

static const char *row_fm(cc_core *c, const char *room) {
    static char buf[64];
    snprintf(buf, sizeof buf, "%s", row_of(c, room).first_mention);
    return buf;
}

static const char *row_lm(cc_core *c, const char *room) {
    static char buf[64];
    snprintf(buf, sizeof buf, "%s", row_of(c, room).lm_id);
    return buf;
}

/* ---------------------------------------------------------------- 夹具 */

static char g_dir[1024];

static void fresh(void) {
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "read-state-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
}

static const char *msg(char *buf, size_t cap, const char *room, const char *id, const char *sender, const char *at) {
    snprintf(buf, cap,
             "{\"id\":\"%s\",\"room_id\":\"%s\",\"sender_id\":\"%s\",\"content\":\"c-%s\",\"message_type\":\"text\","
             "\"created_at\":\"%s\"}",
             id, room, sender, id, at);
    return buf;
}

static const char *chat(char *buf, size_t cap, const char *room, int unread, bool marked, const char *lr, const char *lr_at,
                        const char *lm, const char *lm_at) {
    char lrs[160] = "";
    if (lr) snprintf(lrs, sizeof lrs, ",\"last_read_message_id\":\"%s\",\"last_read_at\":\"%s\"", lr, lr_at);
    snprintf(buf, cap,
             "{\"room_id\":\"%s\",\"name\":\"N-%s\",\"room_type\":\"group\",\"unread_count\":%d,\"is_pinned\":false,"
             "\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":%s%s,\"last_message\":{\"id\":\"%s\","
             "\"content\":\"c-%s\",\"message_type\":\"text\",\"created_at\":\"%s\",\"sender_id\":\"u2\"}}",
             room, room, unread, marked ? "true" : "false", lrs, lm, lm, lm_at);
    return buf;
}

#define T1 "2026-12-07T10:00:01Z"
#define T2 "2026-12-07T10:00:02Z"
#define T3 "2026-12-07T10:00:03Z"
#define T4 "2026-12-07T10:00:04Z"
#define T5 "2026-12-07T10:00:05Z"

static const char *k_settings_persist =
    "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\",\"content_audit_mode\":\"plaintext\"}}";

/* r1：m1(u2) m2(u1 本人) m3 m4 m5(u2)，未读 4；r2：n1 n2，未读 2；r3：k1，已读到 k1、没有未读。
 * r1_marked：r1 被标未读（未读 0、水位在 m5）。 */
static void std_routes(bool r1_marked) {
    char c1[600], c2[600], c3[600], all[2048];
    if (r1_marked) chat(c1, sizeof c1, "r1", 0, true, "m5", T5, "m5", T5);
    else chat(c1, sizeof c1, "r1", 4, false, "m0", "2026-12-07T09:00:00Z", "m5", T5);
    chat(c2, sizeof c2, "r2", 2, false, NULL, NULL, "n2", "2026-12-07T10:01:02Z");
    chat(c3, sizeof c3, "r3", 0, false, "k1", "2026-12-07T10:02:01Z", "k1", "2026-12-07T10:02:01Z");
    snprintf(all, sizeof all, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 0, all);
    s_route("GET", "/chats/archived", 200, 0, "[]");
    s_route("GET", "/settings/general", 200, 0, k_settings_persist);
    /* 已读详情放在消息列表前缀之前 */
    s_route("GET", "/rooms/r1/messages/m2/reads*", 404, 0, "{\"code\":40401}");
    char m[5][300], body[2048];
    snprintf(body, sizeof body, "[%s,%s,%s,%s,%s]", msg(m[0], 300, "r1", "m1", "u2", T1), msg(m[1], 300, "r1", "m2", "u1", T2),
             msg(m[2], 300, "r1", "m3", "u2", T3), msg(m[3], 300, "r1", "m4", "u2", T4), msg(m[4], 300, "r1", "m5", "u2", T5));
    s_route("GET", "/rooms/r1/messages*", 200, 0, body);
    snprintf(body, sizeof body, "[%s,%s]", msg(m[0], 300, "r2", "n1", "u2", "2026-12-07T10:01:01Z"),
             msg(m[1], 300, "r2", "n2", "u3", "2026-12-07T10:01:02Z"));
    s_route("GET", "/rooms/r2/messages*", 200, 0, body);
    snprintf(body, sizeof body, "[%s]", msg(m[0], 300, "r3", "k1", "u2", "2026-12-07T10:02:01Z"));
    s_route("GET", "/rooms/r3/messages*", 200, 0, body);
    s_route("POST", "/rooms/r1/messages/read_until", 200, 0, "{\"success\":true,\"message\":\"ok\",\"count\":3}");
    s_route("POST", "/rooms/r2/messages/read_until", 200, 0, "{\"success\":true,\"message\":\"ok\",\"count\":2}");
    s_route("POST", "/rooms/r3/messages/read_until", 200, 0, "{\"success\":true,\"message\":\"ok\",\"count\":0}");
    s_route("PUT", "/rooms/r1/marked-unread", 200, 0, "{\"room_id\":\"r1\",\"marked_unread\":true}");
    s_route("DELETE", "/rooms/r1/marked-unread", 200, 0, "{\"room_id\":\"r1\",\"marked_unread\":false}");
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
    cc_rs_test_reset_timing();
}

static bool login(env *E, elog *L) {
    cc_req r = cc_auth_login(E->c, "alice", "pw");
    WAIT(E->c, L, efinal(L, r) >= 0, 5000);
    int i = efinal(L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    if (i < 0 || L->ev[i].kind != CC_EV_DONE) return false;
    WAIT(E->c, L, efind(L, CC_EV_CHATS_SYNCED, 0, NULL, 0) >= 0, 5000); /* 会话列表已同步 */
    CHECK(efind(L, CC_EV_CHATS_SYNCED, 0, "\"ok\":true", 0) >= 0);
    return true;
}

static bool open_room(env *E, elog *L, const char *room) {
    cc_req r = cc_timeline_open(E->c, room);
    CHECK(r != 0);
    WAIT(E->c, L, efinal(L, r) >= 0, 5000);
    int i = efinal(L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    return i >= 0 && L->ev[i].kind == CC_EV_DONE;
}

static cc_read_cond cond_ok(const char *visible) {
    cc_read_cond c;
    memset(&c, 0, sizeof c);
    c.window_active = true;
    c.visible = true;
    c.visible_latest_id = visible;
    c.at_latest = true; /* 视口贴着最新（visible 为 NULL 时取窗口最新） */
    return c;
}

#define R1_REPORTS() s_count("POST", "/rooms/r1/messages/read_until")
#define R2_REPORTS() s_count("POST", "/rooms/r2/messages/read_until")

/* ---------------------------------------------------------------- 用例 */

/* 上报条件：任一不满足不报；满足后报视口内（或最新）一条他人消息；成功后会话列表清未读与标记 */
void test_rs_conditions(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    env E;
    if (!env_up(&E, false)) goto out;
    cc_read_cond ok = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r1", &ok), CC_ERR_CLOSED); /* 未登录 */
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) goto out;
    CHECK_INT(cc_read_update(E.c, "../x", &ok), CC_ERR_INVALID);
    CHECK_INT(cc_read_update(E.c, "r1/x", &ok), CC_ERR_INVALID);
    /* 条件逐项不满足 */
    cc_read_cond c = ok;
    c.window_active = false;
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    c = ok;
    c.visible = false;
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    c = ok;
    c.viewing_context = true; /* 定位窗口不给视口 ID（即使声明 at_latest） */
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    c = ok;
    c.at_latest = false; /* 没声明视口含最新又不给视口 ID：不把整窗当已读 */
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    CHECK_INT(cc_read_update(E.c, "r1", NULL), 0);
    c = cond_ok("nope"); /* 快照里没有的消息 */
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    idle(E.c, &L, 500);
    CHECK_INT(R1_REPORTS(), 0);
    CHECK_INT(rs_state(E.c).reports, 0);
    /* 015 FR-021：不要求在底部，按视口推进；视口最新是本人的 m2 → 报它之前的 m1 */
    c = cond_ok("m2");
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_READ_REPORTED, 0, "\"m1\"", 0) >= 0, 3000);
    CHECK_INT(R1_REPORTS(), 1);
    char b[256];
    s_body("POST", "/rooms/r1/messages/read_until", 0, b, sizeof b);
    CHECK_STR(b, "{\"message_id\":\"m1\"}");
    int ei = efind(&L, CC_EV_READ_REPORTED, 0, "\"m1\"", 0);
    CHECK(ei >= 0 && strstr(L.ev[ei].payload, "\"ok\":true") && strstr(L.ev[ei].payload, "\"count\":3") &&
          strstr(L.ev[ei].payload, "\"stale\":false"));
    CHECK(row_of(E.c, "r1").unread == 4); /* 没读到末条：未读以服务端推送为准 */
    /* 视口跟随最新 → m5；会话列表就地清零 */
    c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_READ_REPORTED, 0, "\"m5\"", 0) >= 0, 3000);
    CHECK_INT(R1_REPORTS(), 2);
    s_body("POST", "/rooms/r1/messages/read_until", 1, b, sizeof b);
    CHECK_STR(b, "{\"message_id\":\"m5\"}");
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 0, 2000);
    rowinfo ri = row_of(E.c, "r1");
    CHECK_INT(ri.unread, 0);
    CHECK(!ri.marked);
    CHECK_STR(row_lr(E.c, "r1"), "m5");
    CHECK_STR(rs_acked(E.c), "m5");
    /* 已报过：再次满足条件不重复上报；可见更早的也不后退 */
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    c = cond_ok("m3");
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    idle(E.c, &L, 500);
    CHECK_INT(R1_REPORTS(), 2);
    /* 本地会话表也写回了 */
    env_down(&E);
    E.c = NULL;
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
    if (db) {
        cc_db_chat *rows = NULL;
        size_t n = 0;
        int64_t v = 0;
        CHECK_INT(cc_db_chats_load(db, &rows, &n, &v), 0);
        bool hit = false;
        for (size_t i = 0; i < n; i++)
            if (strcmp(rows[i].room_id, "r1") == 0)
                hit = strstr(rows[i].json, "\"unread_count\":0") && strstr(rows[i].json, "\"last_read_message_id\":\"m5\"");
        CHECK(hit);
        cc_db_chats_free(rows, n);
        cc_db_close(db);
    }
    return;
out:
    env_down(&E);
}

/* 节流：第一次立即发，间隔内的变化合并成一次（取最新），水位只前进 */
void test_rs_throttle_coalesce(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    cc_rs_test_timing(600, NULL);
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) goto out;
    cc_read_cond c = cond_ok("m1");
    uint64_t t0 = cc_now_ms();
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, R1_REPORTS() == 1, 2000);
    CHECK_INT(R1_REPORTS(), 1);
    CHECK(cc_now_ms() - t0 < 400); /* 第一次不等间隔 */
    const char *seq[] = { "m3", "m4", "m2", "m5", "m5", "m4" };
    for (size_t i = 0; i < sizeof seq / sizeof seq[0]; i++) {
        c = cond_ok(seq[i]);
        CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    }
    CHECK_STR(rs_pending(E.c), "m5");
    idle(E.c, &L, 250);
    CHECK_INT(R1_REPORTS(), 1); /* 还在间隔内 */
    WAIT(E.c, &L, R1_REPORTS() == 2, 2000);
    idle(E.c, &L, 900);
    CHECK_INT(R1_REPORTS(), 2); /* 合并成一次 */
    char b[256];
    s_body("POST", "/rooms/r1/messages/read_until", 1, b, sizeof b);
    CHECK_STR(b, "{\"message_id\":\"m5\"}");
    CHECK(cc_now_ms() - t0 >= 600);
    CHECK_INT(rs_state(E.c).reports, 2);
    /* 已读到 m5 后看更早的不报 */
    c = cond_ok("m1");
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    idle(E.c, &L, 300);
    CHECK_INT(R1_REPORTS(), 2);
out:
    env_down(&E);
}

/* 失败：5xx 退避重试直到成功；403 不重试且同一目标不再报 */
void test_rs_retry_recover(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    static const uint32_t bo[4] = { 300, 600, 900, 1200 };
    cc_rs_test_timing(50, bo);
    s_route("POST", "/rooms/r1/messages/read_until", 500, 0, "{\"code\":50000,\"message\":\"boom\"}");
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    if (!open_room(&E, &L, "r1")) goto out;
    cc_read_cond c = cond_ok("m3");
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, R1_REPORTS() >= 2, 3000); /* 第一次失败后 300 ms 再试 */
    CHECK_INT(R1_REPORTS(), 2);
    int ei = efind(&L, CC_EV_READ_REPORTED, 0, "\"retry_ms\":300", 0);
    CHECK(ei >= 0 && strstr(L.ev[ei].payload, "\"ok\":false") && strstr(L.ev[ei].payload, "\"kind\":\"server\""));
    CHECK(efind(&L, CC_EV_READ_REPORTED, 0, "\"retry_ms\":600", 0) >= 0 || R1_REPORTS() == 2);
    CHECK(rs_state(E.c).fails >= 1);
    /* 恢复：下一次重试成功 */
    s_route("POST", "/rooms/r1/messages/read_until", 200, 0, "{\"success\":true,\"count\":2}");
    WAIT(E.c, &L, efind(&L, CC_EV_READ_REPORTED, 0, "\"ok\":true", 0) >= 0, 3000);
    CHECK(efind(&L, CC_EV_READ_REPORTED, 0, "\"ok\":true", 0) >= 0);
    CHECK_INT(rs_state(E.c).fails, 0);
    CHECK_STR(rs_acked(E.c), "m3");
    CHECK_STR(rs_pending(E.c), "");
    int after_ok = R1_REPORTS();
    idle(E.c, &L, 800);
    CHECK_INT(R1_REPORTS(), after_ok); /* 成功后不再发 */
    char b[256];
    for (int i = 0; i < after_ok; i++) {
        s_body("POST", "/rooms/r1/messages/read_until", i, b, sizeof b);
        CHECK_STR(b, "{\"message_id\":\"m3\"}");
    }

    /* 不重试的失败（403）：只发一次，同一目标之后不再报 */
    int base = R1_REPORTS();
    s_route("POST", "/rooms/r1/messages/read_until", 403, 0, "{\"code\":40301,\"message\":\"no\"}");
    c = cond_ok("m5");
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_READ_REPORTED, 0, "\"kind\":\"forbidden\"", 0) >= 0, 3000);
    ei = efind(&L, CC_EV_READ_REPORTED, 0, "\"kind\":\"forbidden\"", 0);
    CHECK(ei >= 0 && strstr(L.ev[ei].payload, "\"retry_ms\":-1"));
    for (int i = 0; i < 5; i++) CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    idle(E.c, &L, 600);
    CHECK_INT(R1_REPORTS(), base + 1);
    CHECK_STR(rs_pending(E.c), "");
out:
    env_down(&E);
}

/* 退避等待中实时连接重新就绪：立即重试，不等退避 */
void test_rs_retry_ws_ready(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    static const uint32_t slow[4] = { 8000, 8000, 8000, 8000 };
    cc_rs_test_timing(50, slow);
    s_route("POST", "/rooms/r1/messages/read_until", 503, 0, "");
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    if (!open_room(&E, &L, "r1")) goto out;
    cc_read_cond c = cond_ok("m4");
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, R1_REPORTS() == 1 && rs_state(E.c).retry_wait, 3000);
    CHECK_INT(R1_REPORTS(), 1);
    CHECK(rs_state(E.c).retry_wait);
    CHECK_STR(rs_pending(E.c), "m4");
    idle(E.c, &L, 500);
    CHECK_INT(R1_REPORTS(), 1); /* 退避中 */
    s_route("POST", "/rooms/r1/messages/read_until", 200, 0, "{\"success\":true,\"count\":1}");
    int ready_before = ecount(&L, CC_EV_WS_RESYNC, NULL);
    uint64_t t0 = cc_now_ms();
    cc_mutex_lock(&g.mu);
    g.ws_drop = 1;
    cc_mutex_unlock(&g.mu);
    WAIT(E.c, &L, ecount(&L, CC_EV_WS_RESYNC, NULL) > ready_before && R1_REPORTS() == 2, 6000);
    CHECK_INT(R1_REPORTS(), 2);
    CHECK(cc_now_ms() - t0 < 6000); /* 没等 8 s 退避 */
    WAIT(E.c, &L, strcmp(rs_acked(E.c), "m4") == 0, 2000);
    CHECK_STR(rs_acked(E.c), "m4");
    CHECK_INT(rs_state(E.c).fails, 0);
out:
    env_down(&E);
}

/* 换会话：旧会话没发出的（排队中、等节流）丢弃，在途的立即取消（不占住后台线程）；退出：排队中的不发 */
void test_rs_switch_drops(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    cc_rs_test_timing(300, NULL);
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1") || !open_room(&E, &L, "r2")) goto out;
    /* 1. 在途 + 待发：在途的 m1（服务端要 8 s 才回）换会话时取消、不挡 r2 的上报，待发的 m5 丢弃 */
    s_route("POST", "/rooms/r1/messages/read_until", 200, 8000, "{\"success\":true,\"count\":1}");
    cc_read_cond c = cond_ok("m1");
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, strcmp(rs_sending(E.c), "m1") == 0 && R1_REPORTS() == 1, 2000);
    c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    CHECK_STR(rs_pending(E.c), "m5");
    c = cond_ok(NULL);
    uint64_t t_sw = cc_now_ms();
    CHECK_INT(cc_read_update(E.c, "r2", &c), 0); /* 换到 r2 */
    CHECK_STR(rs_room(E.c), "r2");
    CHECK_STR(rs_pending(E.c), "n2");
    WAIT(E.c, &L, R2_REPORTS() == 1, 3000);
    CHECK(cc_now_ms() - t_sw < 3000); /* 没等旧请求的 8 s */
    idle(E.c, &L, 700);
    CHECK_INT(R1_REPORTS(), 1); /* m5 没发 */
    CHECK_INT(R2_REPORTS(), 1);
    int ei = efind(&L, CC_EV_READ_REPORTED, 0, "\"m1\"", 0);
    CHECK(ei >= 0 && strstr(L.ev[ei].payload, "\"ok\":false") && strstr(L.ev[ei].payload, "\"kind\":\"cancelled\"") &&
          strstr(L.ev[ei].payload, "\"stale\":true") && strstr(L.ev[ei].payload, "\"retry_ms\":-1"));
    CHECK_INT(row_of(E.c, "r2").unread, 0);
    CHECK_STR(rs_acked(E.c), "n2");

    /* 2. 排队中（后台线程被慢同步占住）就换会话：r1 的不发 */
    char c1[600], c2[600], c3[600], all[2048];
    chat(c1, sizeof c1, "r1", 4, false, "m0", "2026-12-07T09:00:00Z", "m5", T5);
    chat(c2, sizeof c2, "r2", 0, false, "n2", "2026-12-07T10:01:02Z", "n2", "2026-12-07T10:01:02Z");
    chat(c3, sizeof c3, "r3", 0, false, "k1", "2026-12-07T10:02:01Z", "k1", "2026-12-07T10:02:01Z");
    snprintf(all, sizeof all, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 800, all); /* 慢同步占住后台线程 */
    int r1_before = R1_REPORTS();
    cc_req sr = cc_chat_list_sync(E.c);
    CHECK(sr != 0);
    idle(E.c, &L, 100); /* 同步已在执行 */
    c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, strcmp(rs_sending(E.c), "m5") == 0, 1000); /* 已排进后台线程 */
    CHECK_STR(rs_sending(E.c), "m5");
    CHECK_INT(cc_read_update(E.c, NULL, NULL), 0); /* 离开会话 */
    CHECK_STR(rs_room(E.c), "");
    WAIT(E.c, &L, efinal(&L, sr) >= 0 && rs_sending(E.c)[0] == 0, 3000);
    idle(E.c, &L, 300);
    CHECK_INT(R1_REPORTS(), r1_before);

    /* 3. 排队中退出登录：不替旧会话发 */
    sr = cc_chat_list_sync(E.c);
    idle(E.c, &L, 100);
    cc_req lo = cc_auth_logout(E.c);
    c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, efinal(&L, lo) >= 0, 5000);
    idle(E.c, &L, 400);
    CHECK_INT(R1_REPORTS(), r1_before);
    CHECK_INT(cc_read_update(E.c, "r1", &c), CC_ERR_CLOSED);
out:
    env_down(&E);
}

/* message_read：他人水位只前进、推 CC_EV_READ_PEER、计数；本人（其他设备）水位让当前会话不再重复上报并更新列表 */
void test_rs_ws_watermarks(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    if (!open_room(&E, &L, "r1")) goto out;
    int64_t t1 = cc_db_time_us(T1), t2 = cc_db_time_us(T2), t3 = cc_db_time_us(T3), t4 = cc_db_time_us(T4),
            t5 = cc_db_time_us(T5);
    CHECK_INT(cc_read_peer_until_us(E.c, "r1", NULL), 0);
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m2\",\"reader_id\":\"u2\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T2 "\"}");
    WAIT(E.c, &L, ecount(&L, CC_EV_READ_PEER, NULL) == 1, 3000);
    CHECK(efind(&L, CC_EV_READ_PEER, 0, "\"reader_id\":\"u2\"", 0) >= 0);
    CHECK_INT(cc_read_peer_until_us(E.c, "r1", NULL), t2);
    CHECK_INT(cc_read_peer_until_us(E.c, "r1", "u2"), t2);
    CHECK_INT(cc_read_peer_count(E.c, "r1", t2), 1);
    CHECK_INT(cc_read_peer_count(E.c, "r1", t1), 1);
    CHECK_INT(cc_read_peer_count(E.c, "r1", t3), 0);
    /* 迟到的旧回执不后退、不推事件 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m1\",\"reader_id\":\"u2\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T1 "\"}");
    /* 另一个读者 u3 读到 m4；旧服务端格式（没有 read_until_at）的 u4 按快照里 m3 的时间 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m4\",\"reader_id\":\"u3\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T4 "\"}");
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m3\",\"reader_id\":\"u4\",\"read_at\":\"" T5 "\"}");
    /* 旧服务端格式、快照里没有的消息：忽略 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"zz\",\"reader_id\":\"u5\",\"read_at\":\"" T5 "\"}");
    WAIT(E.c, &L, ecount(&L, CC_EV_READ_PEER, NULL) == 3, 3000);
    idle(E.c, &L, 200);
    CHECK_INT(ecount(&L, CC_EV_READ_PEER, NULL), 3);
    CHECK_INT(cc_read_peer_until_us(E.c, "r1", "u2"), t2);
    CHECK_INT(cc_read_peer_until_us(E.c, "r1", "u4"), t3);
    CHECK_INT(cc_read_peer_until_us(E.c, "r1", "u5"), 0);
    CHECK_INT(cc_read_peer_until_us(E.c, "r1", NULL), t4);
    CHECK_INT(cc_read_peer_count(E.c, "r1", t2), 3);
    CHECK_INT(cc_read_peer_count(E.c, "r1", t3), 2);
    CHECK_INT(cc_read_peer_count(E.c, "r1", t4), 1);
    CHECK_INT(cc_read_peer_count(E.c, "r1", t5), 0);
    CHECK_INT(cc_read_peer_count(E.c, "r2", t1), 0);

    /* 本人在其他设备读到 m3（还剩 2 条）：列表未读按 unread_count 覆盖；当前会话不再报 m3 及更早 */
    cc_read_cond c = cond_ok(NULL);
    c.window_active = false; /* 进入会话但不可读 */
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m3\",\"reader_id\":\"u1\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T3 "\",\"unread_count\":2}");
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 2 && strcmp(rs_acked(E.c), "m3") == 0, 3000);
    CHECK_INT(row_of(E.c, "r1").unread, 2);
    CHECK_STR(row_lr(E.c, "r1"), "m3");
    CHECK_STR(rs_acked(E.c), "m3");
    CHECK_INT(ecount(&L, CC_EV_READ_PEER, NULL), 3); /* 本人的不算对方水位 */
    c = cond_ok("m3");
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    idle(E.c, &L, 500);
    CHECK_INT(R1_REPORTS(), 0);
    /* 待发的被其他设备的水位覆盖：撤掉 */
    s_route("POST", "/rooms/r1/messages/read_until", 200, 600, "{\"success\":true,\"count\":1}");
    c = cond_ok("m4");
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0); /* m4 在途（慢） */
    WAIT(E.c, &L, strcmp(rs_sending(E.c), "m4") == 0, 2000);
    c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0); /* m5 待发 */
    CHECK_STR(rs_pending(E.c), "m5");
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m5\",\"reader_id\":\"u1\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T5 "\",\"unread_count\":0}");
    WAIT(E.c, &L, rs_pending(E.c)[0] == 0, 3000);
    CHECK_STR(rs_pending(E.c), "");
    WAIT(E.c, &L, efind(&L, CC_EV_READ_REPORTED, 0, "\"m4\"", 0) >= 0, 3000);
    idle(E.c, &L, 500);
    CHECK_INT(R1_REPORTS(), 1); /* 只有 m4 */
    CHECK_INT(row_of(E.c, "r1").unread, 0);
    CHECK_STR(rs_acked(E.c), "m5"); /* m4 的成功不让水位后退 */
    /* 退出后对方水位清空 */
    cc_req lo = cc_auth_logout(E.c);
    WAIT(E.c, &L, efinal(&L, lo) >= 0, 5000);
    CHECK_INT(cc_read_peer_until_us(E.c, "r1", NULL), 0);
out:
    env_down(&E);
}

/* 标未读与已读：被标未读时进入会话照常上报（服务端清标记）；停留期间手动标未读不被自动上报清掉；
 * 重新进入再报；没有未读、没被标记、水位已到时进入不报；会话列表“标为已读”乐观更新与回滚 */
void test_rs_marked_unread(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(true);
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1") || !open_room(&E, &L, "r3")) goto out;
    CHECK(row_of(E.c, "r1").marked);
    CHECK_INT(row_of(E.c, "r1").unread, 0);
    /* 1. 被标未读：进入就报（未读为 0、水位已到也报） */
    cc_read_cond c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, R1_REPORTS() == 1 && !row_of(E.c, "r1").marked, 3000);
    CHECK_INT(R1_REPORTS(), 1);
    CHECK(!row_of(E.c, "r1").marked);
    /* 2. 停留期间手动标未读：之后的条件变化不自动清掉 */
    cc_req mr = cc_chat_set_marked_unread(E.c, "r1", true);
    WAIT(E.c, &L, efinal(&L, mr) >= 0, 3000);
    CHECK(efinal(&L, mr) >= 0 && L.ev[efinal(&L, mr)].kind == CC_EV_DONE);
    CHECK(row_of(E.c, "r1").marked);
    for (int i = 0; i < 3; i++) CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    idle(E.c, &L, 500);
    CHECK_INT(R1_REPORTS(), 1);
    CHECK(row_of(E.c, "r1").marked);
    /* 3. 离开再进入：再报一次，清掉标记 */
    CHECK_INT(cc_read_update(E.c, NULL, NULL), 0);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, R1_REPORTS() == 2 && !row_of(E.c, "r1").marked, 3000);
    CHECK_INT(R1_REPORTS(), 2);
    CHECK(!row_of(E.c, "r1").marked);
    /* 4. r3：没有未读、没被标记、服务端水位已在 k1：进入不报 */
    CHECK_INT(cc_read_update(E.c, "r3", &c), 0);
    idle(E.c, &L, 500);
    CHECK_INT(s_count("POST", "/rooms/r3/messages/read_until"), 0);
    CHECK_STR(rs_acked(E.c), "k1");

    /* 5. 会话列表“标为已读”：r2 有未读 → 乐观清零、读到末条 n2；失败回滚 */
    s_route("POST", "/rooms/r2/messages/read_until", 403, 400, "{\"code\":40301,\"message\":\"no\"}");
    CHECK_INT(row_of(E.c, "r2").unread, 2);
    cc_req r = cc_chat_mark_read(E.c, "r2");
    CHECK(r != 0);
    WAIT(E.c, &L, row_of(E.c, "r2").unread == 0, 300); /* 乐观 */
    CHECK_INT(row_of(E.c, "r2").unread, 0);
    WAIT(E.c, &L, efinal(&L, r) >= 0, 3000);
    int i = efinal(&L, r);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && strstr(L.ev[i].payload, "\"op\":\"read\"") &&
          strstr(L.ev[i].payload, "\"rolled_back\":true"));
    WAIT(E.c, &L, row_of(E.c, "r2").unread == 2, 2000);
    CHECK_INT(row_of(E.c, "r2").unread, 2); /* 回滚 */
    char b[256];
    s_body("POST", "/rooms/r2/messages/read_until", 0, b, sizeof b);
    CHECK_STR(b, "{\"message_id\":\"n2\"}");
    s_route("POST", "/rooms/r2/messages/read_until", 200, 0, "{\"success\":true,\"count\":2}");
    r = cc_chat_mark_read(E.c, "r2");
    WAIT(E.c, &L, efinal(&L, r) >= 0, 3000);
    i = efinal(&L, r);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && strstr(L.ev[i].payload, "\"op\":\"read\""));
    CHECK_INT(row_of(E.c, "r2").unread, 0);
    CHECK_STR(row_lr(E.c, "r2"), "n2");
    /* 6. 没有未读、被标未读：取消标记 */
    mr = cc_chat_set_marked_unread(E.c, "r1", true);
    WAIT(E.c, &L, efinal(&L, mr) >= 0, 3000);
    CHECK(row_of(E.c, "r1").marked);
    int dels = s_count("DELETE", "/rooms/r1/marked-unread");
    r = cc_chat_mark_read(E.c, "r1");
    WAIT(E.c, &L, efinal(&L, r) >= 0, 3000);
    i = efinal(&L, r);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && strstr(L.ev[i].payload, "\"op\":\"marked_unread\""));
    CHECK_INT(s_count("DELETE", "/rooms/r1/marked-unread"), dels + 1);
    CHECK(!row_of(E.c, "r1").marked);
    CHECK_INT(cc_chat_mark_read(E.c, "nope"), 0);
    CHECK_INT(cc_chat_mark_read(E.c, "../x"), 0);
out:
    env_down(&E);
}

/* 已读详情：带 meta=1；成功、受限、旧服务端数组、403、格式不对；参数不合法 */
void test_rs_details(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    s_route("GET", "/rooms/r1/messages/m2/reads*", 200, 0,
            "{\"readers\":[{\"user_id\":\"u2\",\"username\":\"bob\",\"nickname\":\"Bob\",\"avatar_url\":null,"
            "\"read_at\":\"2026-12-07T10:00:09Z\"},{\"user_id\":\"u3\",\"username\":\"\",\"nickname\":null,"
            "\"avatar_url\":\"https://x/a.png\",\"read_at\":\"2026-12-07T10:00:10+00:00\",\"read_at_approximate\":true},"
            "{\"username\":\"no-id\"}],\"restricted\":false,\"restricted_reason\":null,\"member_limit\":100,"
            "\"expire_seconds\":604800}");
    env E;
    if (!env_up(&E, false)) goto out;
    CHECK_INT(cc_read_details(E.c, "r1", "m2"), 0); /* 未登录 */
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_read_details(E.c, "r1", NULL), 0);
    CHECK_INT(cc_read_details(E.c, "r1", "a/b"), 0);
    CHECK_INT(cc_read_details(E.c, "../r1", "m2"), 0);
    cc_req r = cc_read_details(E.c, "r1", "m2");
    CHECK(r != 0);
    WAIT(E.c, &L, efinal(&L, r) >= 0, 3000);
    int i = efinal(&L, r);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK(s_logged("GET /rooms/r1/messages/m2/reads?meta=1"));
    if (i >= 0) {
        const char *p = L.ev[i].payload;
        CHECK(strstr(p, "\"room_id\":\"r1\",\"message_id\":\"m2\"") != NULL);
        CHECK(strstr(p, "\"count\":2") != NULL); /* 缺 user_id 的跳过 */
        CHECK(strstr(p, "{\"user_id\":\"u2\",\"username\":\"bob\",\"nickname\":\"Bob\",\"avatar_url\":null,"
                        "\"read_at\":\"2026-12-07T10:00:09Z\",\"read_at_ms\":") != NULL);
        CHECK(strstr(p, "\"read_at_approximate\":false") != NULL);
        CHECK(strstr(p, "\"read_at_approximate\":true") != NULL);
        char ms[64];
        snprintf(ms, sizeof ms, "\"read_at_ms\":%lld", (long long)(cc_db_time_us("2026-12-07T10:00:09Z") / 1000));
        CHECK(strstr(p, ms) != NULL);
        CHECK(strstr(p, "\"restricted\":false,\"restricted_reason\":null,\"member_limit\":100,\"expire_seconds\":604800") !=
              NULL);
    }
    /* 受限 */
    s_route("GET", "/rooms/r1/messages/m2/reads*", 200, 0,
            "{\"readers\":[],\"restricted\":true,\"restricted_reason\":\"group_too_large\",\"member_limit\":100,"
            "\"expire_seconds\":604800}");
    r = cc_read_details(E.c, "r1", "m2");
    WAIT(E.c, &L, efinal(&L, r) >= 0, 3000);
    i = efinal(&L, r);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE &&
          strstr(L.ev[i].payload, "\"readers\":[],\"count\":0,\"restricted\":true,\"restricted_reason\":\"group_too_large\""));
    /* 旧服务端：数组 */
    s_route("GET", "/rooms/r1/messages/m2/reads*", 200, 0,
            "[{\"user_id\":\"u2\",\"username\":\"bob\",\"read_at\":\"2026-12-07T10:00:09Z\"}]");
    r = cc_read_details(E.c, "r1", "m2");
    WAIT(E.c, &L, efinal(&L, r) >= 0, 3000);
    i = efinal(&L, r);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && strstr(L.ev[i].payload, "\"count\":1") &&
          strstr(L.ev[i].payload, "\"restricted\":false,\"restricted_reason\":null,\"member_limit\":null,\"expire_seconds\":null"));
    /* 失败：403 */
    s_route("GET", "/rooms/r1/messages/m2/reads*", 403, 0, "{\"code\":40301,\"message\":\"no member\"}");
    r = cc_read_details(E.c, "r1", "m2");
    WAIT(E.c, &L, efinal(&L, r) >= 0, 3000);
    i = efinal(&L, r);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && strstr(L.ev[i].payload, "\"kind\":\"forbidden\""));
    /* 2xx 但格式不对 */
    s_route("GET", "/rooms/r1/messages/m2/reads*", 200, 0, "{\"restricted\":false}");
    r = cc_read_details(E.c, "r1", "m2");
    WAIT(E.c, &L, efinal(&L, r) >= 0, 3000);
    i = efinal(&L, r);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED && strstr(L.ev[i].payload, "\"kind\":\"decoding\""));
    /* 恢复 */
    s_route("GET", "/rooms/r1/messages/m2/reads*", 200, 0, "{\"readers\":[],\"restricted\":false}");
    r = cc_read_details(E.c, "r1", "m2");
    WAIT(E.c, &L, efinal(&L, r) >= 0, 3000);
    i = efinal(&L, r);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE && strstr(L.ev[i].payload, "\"count\":0"));
out:
    env_down(&E);
}

/* relay_only：服务端不保存消息状态，不上报 */
void test_rs_relay_only(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    s_route("GET", "/settings/general", 200, 0,
            "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"relay_only\","
            "\"content_audit_mode\":\"plaintext\"}}");
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) goto out;
    cc_read_cond c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    idle(E.c, &L, 500);
    CHECK_INT(R1_REPORTS(), 0);
    /* 切回 persist 后照常上报 */
    s_route("GET", "/settings/general", 200, 0, k_settings_persist);
    cc_req sr = cc_chat_list_sync(E.c);
    WAIT(E.c, &L, efinal(&L, sr) >= 0, 3000);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, R1_REPORTS() == 1, 3000);
    CHECK_INT(R1_REPORTS(), 1);
out:
    env_down(&E);
}

/* 定位窗口（快照 has_more_after）：没给视口 ID 时不报（界面即使漏传 viewing_context）；给了视口 ID 按视口推进
 * （015 US5 / FR-021） */
void test_rs_detached_window(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    cc_tl_test_limits(3, 0, 0, 0, 0);
    char m[6][300], body[2048];
    /* 定位 x1：目标 + 更新 1 条（页 3：更早 1、更新 1）→ 后面还有，窗口脱离最新 */
    snprintf(body, sizeof body, "[%s,%s]", msg(m[0], 300, "r4", "x1", "u2", T1), msg(m[1], 300, "r4", "x2", "u2", T2));
    s_route("GET", "/rooms/r4/messages?limit=3&around_id=x1", 200, 0, body);
    snprintf(body, sizeof body, "[%s,%s,%s]", msg(m[2], 300, "r4", "x4", "u2", T4), msg(m[3], 300, "r4", "x5", "u2", T5),
             msg(m[4], 300, "r4", "x6", "u2", "2026-12-07T10:00:06Z"));
    s_route("GET", "/rooms/r4/messages*", 200, 0, body);
    s_route("POST", "/rooms/r4/messages/read_until", 200, 0, "{\"success\":true,\"count\":1}");
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r4")) goto out;
    cc_req j = cc_timeline_jump(E.c, "r4", "x1");
    CHECK(j != 0);
    WAIT(E.c, &L, efinal(&L, j) >= 0, 5000);
    CHECK(efinal(&L, j) >= 0 && L.ev[efinal(&L, j)].kind == CC_EV_DONE);
    CHECK(s_logged("GET /rooms/r4/messages?limit=3&around_id=x1"));
    cc_read_cond c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r4", &c), 0);
    c.viewing_context = true;
    CHECK_INT(cc_read_update(E.c, "r4", &c), 0);
    idle(E.c, &L, 400);
    CHECK_INT(s_count("POST", "/rooms/r4/messages/read_until"), 0);
    CHECK_STR(rs_pending(E.c), "");
    CHECK_STR(rs_room(E.c), "r4");
    /* 视口滚到 x1：定位窗口里照样按视口上报 */
    c = cond_ok("x1");
    c.viewing_context = true;
    CHECK_INT(cc_read_update(E.c, "r4", &c), 0);
    WAIT(E.c, &L, s_count("POST", "/rooms/r4/messages/read_until") == 1, 3000);
    char b[256];
    s_body("POST", "/rooms/r4/messages/read_until", 0, b, sizeof b);
    CHECK_STR(b, "{\"message_id\":\"x1\"}");
out:
    env_down(&E);
    cc_tl_test_reset_limits();
}

/* 退避等待中：本人其他设备读到更新位置 → 撤掉待发不再重试；离开会话 → 待发清掉不再重试；再进入恢复 */
void test_rs_retry_cleared(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    static const uint32_t bo[4] = { 600, 600, 600, 600 };
    cc_rs_test_timing(50, bo);
    s_route("POST", "/rooms/r1/messages/read_until", 500, 0, "{\"code\":50000,\"message\":\"boom\"}");
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    if (!open_room(&E, &L, "r1")) goto out;
    /* 1. m3 失败进入退避；其他设备读到 m4：撤掉 m3 */
    cc_read_cond c = cond_ok("m3");
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, ecount(&L, CC_EV_READ_REPORTED, "\"ok\":false") == 1, 3000);
    CHECK_STR(rs_pending(E.c), "m3");
    CHECK(rs_state(E.c).retry_wait);
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m4\",\"reader_id\":\"u1\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T4 "\",\"unread_count\":1}");
    WAIT(E.c, &L, rs_pending(E.c)[0] == 0, 3000);
    CHECK_STR(rs_pending(E.c), "");
    CHECK_STR(rs_acked(E.c), "m4");
    CHECK_INT(rs_state(E.c).fails, 0);
    idle(E.c, &L, 900);
    CHECK_INT(R1_REPORTS(), 1);
    /* 2. m5 失败进入退避；离开会话：待发清掉、不再重试 */
    c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, ecount(&L, CC_EV_READ_REPORTED, "\"ok\":false") == 2, 3000);
    CHECK_STR(rs_pending(E.c), "m5");
    CHECK_INT(cc_read_update(E.c, NULL, NULL), 0);
    CHECK_STR(rs_pending(E.c), "");
    CHECK_STR(rs_room(E.c), "");
    CHECK(!rs_state(E.c).retry_wait);
    idle(E.c, &L, 900);
    CHECK_INT(R1_REPORTS(), 2);
    /* 3. 恢复：服务端好了，再进入报 m5 */
    s_route("POST", "/rooms/r1/messages/read_until", 200, 0, "{\"success\":true,\"count\":1}");
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_READ_REPORTED, 0, "\"ok\":true", 0) >= 0, 3000);
    CHECK_INT(R1_REPORTS(), 3);
    char b[256];
    s_body("POST", "/rooms/r1/messages/read_until", 2, b, sizeof b);
    CHECK_STR(b, "{\"message_id\":\"m5\"}");
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 0, 2000);
    CHECK_INT(row_of(E.c, "r1").unread, 0);
out:
    env_down(&E);
}

/* 上报成功回写会话列表：列表末条比时间线旧时按时间判读到末条；没读到末条也清掉标未读、不动未读与水位 */
void test_rs_applied_list(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    char c1[600], c2[600], c3[600], all[2048];
    chat(c1, sizeof c1, "r1", 4, false, "m0", "2026-12-07T09:00:00Z", "m4", T4); /* 列表还停在 m4 */
    chat(c2, sizeof c2, "r2", 2, false, NULL, NULL, "n2", "2026-12-07T10:01:02Z");
    chat(c3, sizeof c3, "r3", 0, false, "k1", "2026-12-07T10:02:01Z", "k1", "2026-12-07T10:02:01Z");
    snprintf(all, sizeof all, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 0, all);
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) goto out;
    CHECK_STR(row_lm(E.c, "r1"), "m4");
    /* 1. 报 m5（比列表末条 m4 新）：未读清零、水位 m5 */
    cc_read_cond c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_READ_REPORTED, 0, "\"ok\":true", 0) >= 0, 3000);
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 0, 2000);
    CHECK_INT(row_of(E.c, "r1").unread, 0);
    CHECK_STR(row_lr(E.c, "r1"), "m5");
    /* 2. 停留中标未读；离开再进入只看到 m3：报 m3 成功后取消标记，未读与水位不变 */
    cc_req mr = cc_chat_set_marked_unread(E.c, "r1", true);
    WAIT(E.c, &L, efinal(&L, mr) >= 0, 3000);
    CHECK(row_of(E.c, "r1").marked);
    CHECK_INT(cc_read_update(E.c, NULL, NULL), 0);
    c = cond_ok("m3");
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, ecount(&L, CC_EV_READ_REPORTED, "\"ok\":true") == 2, 3000);
    char b[256];
    s_body("POST", "/rooms/r1/messages/read_until", 1, b, sizeof b);
    CHECK_STR(b, "{\"message_id\":\"m3\"}");
    WAIT(E.c, &L, !row_of(E.c, "r1").marked, 2000);
    CHECK(!row_of(E.c, "r1").marked);
    CHECK_INT(row_of(E.c, "r1").unread, 0);
    CHECK_STR(row_lr(E.c, "r1"), "m5");
out:
    env_down(&E);
}

/* ---------------------------------------------------------------- 单元：假 host 直接驱动已读模块 */

static struct {
    cc_mutex mu;
    bool inited;
    uint64_t sess;
    int fail, net_err;
    long status;
    int ncalls;
    char path[256];
    int nenq;
    char enq_id[64], enq_c[64], enq_room[64];
    int enq_code;
    int nev;
    char ev[64][512];
    int nfails;
    int fail_kind[16];
} U;

static void u_reset(void) {
    if (!U.inited) cc_mutex_init(&U.mu);
    U.inited = true;
    cc_mutex_lock(&U.mu);
    U.sess = 1;
    U.fail = CC_FAIL_NONE;
    U.net_err = 0;
    U.status = 0;
    U.ncalls = U.nenq = U.nev = U.nfails = 0;
    U.path[0] = U.enq_id[0] = U.enq_c[0] = U.enq_room[0] = 0;
    cc_mutex_unlock(&U.mu);
}

static void u_result(int fail, long status, int net_err) {
    cc_mutex_lock(&U.mu);
    U.fail = fail;
    U.status = status;
    U.net_err = net_err;
    cc_mutex_unlock(&U.mu);
}

static void u_set_sess(uint64_t s) {
    cc_mutex_lock(&U.mu);
    U.sess = s;
    cc_mutex_unlock(&U.mu);
}

static int u_calls(void) {
    cc_mutex_lock(&U.mu);
    int n = U.ncalls;
    cc_mutex_unlock(&U.mu);
    return n;
}

static int u_call(void *ctx, const cc_api_req *q, cc_api_result *r) {
    (void)ctx;
    memset(r, 0, sizeof *r);
    cc_mutex_lock(&U.mu);
    U.ncalls++;
    snprintf(U.path, sizeof U.path, "%s", q->path);
    r->fail = U.fail;
    r->status = U.fail == CC_FAIL_NONE ? 200 : U.status;
    r->net_err = U.net_err;
    cc_mutex_unlock(&U.mu);
    return r->fail == CC_FAIL_NONE ? 0 : -1;
}

static uint64_t u_session(void *ctx, char *uid, size_t cap) {
    (void)ctx;
    if (uid && cap) snprintf(uid, cap, "u1");
    cc_mutex_lock(&U.mu);
    uint64_t s = U.sess;
    cc_mutex_unlock(&U.mu);
    return s;
}

static cc_snap_hub *u_hub(void *ctx) {
    (void)ctx;
    return NULL;
}

static void u_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    (void)ctx;
    (void)req;
    (void)code;
    cc_mutex_lock(&U.mu);
    if (U.nev < 64) snprintf(U.ev[U.nev++], sizeof U.ev[0], "%u %s", (unsigned)kind, payload ? payload : "");
    cc_mutex_unlock(&U.mu);
    free(message);
    free(payload);
}

static void u_emit_fail(void *ctx, cc_req req, const cc_api_result *r) {
    (void)ctx;
    (void)req;
    cc_mutex_lock(&U.mu);
    if (U.nfails < 16) U.fail_kind[U.nfails++] = r->fail;
    cc_mutex_unlock(&U.mu);
}

static bool u_enqueue(void *ctx, const char *room, const char *msg_id, const char *c, int code, uint64_t sess) {
    (void)ctx;
    (void)sess;
    cc_mutex_lock(&U.mu);
    U.nenq++;
    snprintf(U.enq_room, sizeof U.enq_room, "%s", room);
    snprintf(U.enq_id, sizeof U.enq_id, "%s", msg_id);
    snprintf(U.enq_c, sizeof U.enq_c, "%s", c);
    U.enq_code = code;
    cc_mutex_unlock(&U.mu);
    return true;
}

static int u_relay(void *ctx) {
    (void)ctx;
    return 0;
}

static void u_applied(void *ctx, uint64_t sess, const char *room, const char *msg_id, int64_t sort_us) {
    (void)ctx;
    (void)sess;
    (void)room;
    (void)msg_id;
    (void)sort_us;
}

static cc_rs *u_new(void) {
    cc_rs_host h = { NULL, u_call, u_session, u_hub, u_emit, u_emit_fail, u_enqueue, u_relay, u_applied };
    cc_rs *rs = cc_rs_new(&h);
    CHECK(rs != NULL);
    return rs;
}

static cc_rs_test_state u_state(cc_rs *rs) {
    cc_rs_test_state st;
    cc_rs_test_state_get(rs, &st);
    return st;
}

/* 直接执行一条上报命令（当前激活、会话代次 sess），返回事件里的 retry_ms（没有事件为 -2） */
static long u_report(cc_rs *rs, const char *room, const char *id, const char *at, uint64_t sess) {
    char c[64];
    snprintf(c, sizeof c, "99:%lld", (long long)cc_db_time_us(at));
    cc_mutex_lock(&U.mu);
    int before = U.nev;
    cc_mutex_unlock(&U.mu);
    cc_rs_run(rs, CC_RS_CMD_REPORT, 0, room, id, c, (int)u_state(rs).epoch, sess, NULL);
    cc_mutex_lock(&U.mu);
    long v = -2;
    if (U.nev > before) {
        const char *p = strstr(U.ev[U.nev - 1], "\"retry_ms\":");
        if (p) v = strtol(p + 11, NULL, 10);
    }
    cc_mutex_unlock(&U.mu);
    return v;
}

#define U_STR_FN(name, field)                                                  \
    static const char *name(cc_rs *rs) {                                       \
        static char buf[CC_RS_TEST_ID];                                        \
        cc_rs_test_state st = u_state(rs);                                     \
        snprintf(buf, sizeof buf, "%s", st.field);                             \
        return buf;                                                            \
    }
U_STR_FN(u_pending, pending)
U_STR_FN(u_acked, acked)
U_STR_FN(u_sending, sending)

static void u_read(cc_rs *rs, const char *room, const char *mid, const char *reader, const char *until) {
    char t[512];
    snprintf(t, sizeof t,
             "{\"type\":\"message_read\",\"room_id\":\"%s\",\"message_id\":\"%s\",\"reader_id\":\"%s\",\"read_until_at\":\"%s\"}",
             room, mid, reader, until);
    cc_rs_ws_read(rs, t, strlen(t));
}

/* 失败分类：退避逐档（1/2/5/10 → 封顶）、429 / 408 / TLS 等网络层失败 / 执行中被取消重试；403、400 不重试 */
void test_rs_unit_retry_policy(void) {
    u_reset();
    static const uint32_t bo[4] = { 11000, 12000, 15000, 20000 }; /* 足够长：定时线程不会在用例里自己发 */
    cc_rs_test_timing(10, bo);
    cc_rs *rs = u_new();
    if (!rs) goto out;
    CHECK_INT(cc_rs_update(rs, "r1", NULL), 0);
    u_result(CC_FAIL_SERVER, 503, 0);
    CHECK_INT(u_report(rs, "r1", "m1", T1, 1), 11000);
    CHECK_INT(u_report(rs, "r1", "m1", T1, 1), 12000);
    CHECK_INT(u_report(rs, "r1", "m1", T1, 1), 15000);
    CHECK_INT(u_report(rs, "r1", "m1", T1, 1), 20000);
    CHECK_INT(u_report(rs, "r1", "m1", T1, 1), 20000);
    CHECK_INT(u_state(rs).fails, 5);
    CHECK_STR(u_pending(rs), "m1");
    u_result(CC_FAIL_NONE, 200, 0);
    CHECK_INT(u_report(rs, "r1", "m1", T1, 1), -1);
    CHECK_INT(u_state(rs).fails, 0);
    CHECK_STR(u_pending(rs), "");
    CHECK_STR(u_acked(rs), "m1");
    static const struct {
        int fail;
        long status;
        int net_err;
        const char *id, *at;
        bool retry;
    } cases[] = {
        { CC_FAIL_UNKNOWN, 429, 0, "m2", T2, true },              /* 限流 */
        { CC_FAIL_UNKNOWN, 0, CC_ERR_TLS, "m3", T3, true },       /* TLS 握手 / 证书 */
        { CC_FAIL_CANCELLED, 0, CC_ERR_ABORTED, "m4", T4, true }, /* 执行中被取消（会话没变） */
        { CC_FAIL_UNKNOWN, 408, 0, "m5", T5, true },
        { CC_FAIL_FORBIDDEN, 403, 0, "m6", "2026-12-07T10:00:06Z", false },
        { CC_FAIL_UNKNOWN, 400, 0, "m7", "2026-12-07T10:00:07Z", false },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        u_result(cases[i].fail, cases[i].status, cases[i].net_err);
        long rm = u_report(rs, "r1", cases[i].id, cases[i].at, 1);
        CHECK_INT(rm, cases[i].retry ? 11000 : -1);
        CHECK_STR(u_pending(rs), cases[i].retry ? cases[i].id : "");
        u_result(CC_FAIL_NONE, 200, 0);
        if (cases[i].retry) CHECK_INT(u_report(rs, "r1", cases[i].id, cases[i].at, 1), -1); /* 恢复，fails 清零 */
    }
out:
    cc_rs_free(rs);
    cc_rs_test_reset_timing();
}

/* 失败放回待发：保留更新的待发目标；已被本人回执覆盖的不放回、不再重试；本人回执不让水位后退 */
void test_rs_unit_retry_targets(void) {
    u_reset();
    static const uint32_t bo[4] = { 11000, 12000, 15000, 20000 };
    cc_rs_test_timing(10, bo);
    cc_rs *rs = u_new();
    if (!rs) goto out;
    CHECK_INT(cc_rs_update(rs, "r1", NULL), 0);
    u_result(CC_FAIL_SERVER, 500, 0);
    CHECK_INT(u_report(rs, "r1", "m5", T5, 1), 11000);
    CHECK_STR(u_pending(rs), "m5");
    CHECK_INT(u_report(rs, "r1", "m3", T3, 1), 12000); /* 更早的在途失败：待发仍是 m5 */
    CHECK_STR(u_pending(rs), "m5");
    /* 换到 r2：其他设备读到 n2；在途的 n1 失败不放回 */
    CHECK_INT(cc_rs_update(rs, "r2", NULL), 0);
    u_read(rs, "r2", "n2", "u1", T2);
    CHECK_STR(u_acked(rs), "n2");
    CHECK_INT(u_report(rs, "r2", "n1", T1, 1), -1);
    CHECK_STR(u_pending(rs), "");
    CHECK(!u_state(rs).retry_wait);
    CHECK_INT(u_state(rs).fails, 0);
    /* 迟到的更早回执不让已确认水位后退 */
    u_read(rs, "r2", "n1", "u1", T1);
    CHECK_STR(u_acked(rs), "n2");
    u_read(rs, "r2", "n3", "u1", T3);
    CHECK_STR(u_acked(rs), "n3");
out:
    cc_rs_free(rs);
    cc_rs_test_reset_timing();
}

/* 换账号：回执先到也清掉旧账号的对方水位；上报 / 详情命令执行时会话已变则不发（不替新身份请求） */
void test_rs_unit_session(void) {
    u_reset();
    cc_rs *rs = u_new();
    if (!rs) goto out;
    u_read(rs, "r9", "x2", "u2", T2);
    CHECK(cc_rs_peer_until(rs, "r9", NULL) == cc_db_time_us(T2));
    u_set_sess(2);
    u_read(rs, "r8", "y3", "u3", T3);
    CHECK(cc_rs_peer_until(rs, "r9", NULL) == 0);
    CHECK(cc_rs_peer_until(rs, "r8", "u3") == cc_db_time_us(T3));
    CHECK_INT((int)u_state(rs).sess, 2);
    /* 状态仍属会话 2，host 已换成 3：上报不发 */
    CHECK_INT(cc_rs_update(rs, "r1", NULL), 0);
    u_set_sess(3);
    u_result(CC_FAIL_NONE, 200, 0);
    u_report(rs, "r1", "m1", T1, 2);
    CHECK_INT(u_calls(), 0);
    /* 详情：提交时的会话 2 已结束 → CANCELLED，不发；会话一致时发 */
    cc_rs_run(rs, CC_RS_CMD_DETAILS, 7, "r1", "m1", NULL, 0, 2, NULL);
    CHECK_INT(u_calls(), 0);
    CHECK(U.nfails == 1 && U.fail_kind[0] == CC_FAIL_CANCELLED);
    cc_rs_run(rs, CC_RS_CMD_DETAILS, 8, "r1", "m1", NULL, 0, 3, NULL);
    CHECK_INT(u_calls(), 1);
    CHECK_STR(U.path, "/rooms/r1/messages/m1/reads");
out:
    cc_rs_free(rs);
}

static int u_nenq(void) {
    cc_mutex_lock(&U.mu);
    int n = U.nenq;
    cc_mutex_unlock(&U.mu);
    return n;
}

static void u_wait_enq(int n, int ms) {
    for (int t = 0; t < ms && u_nenq() < n; t += 5) cc_sleep_ms(5);
}

/* 旧会话的请求还在执行时换到新会话：新会话的上报照常排出，旧请求执行时不发、不清新会话的在途标记 */
void test_rs_unit_cross_activation(void) {
    u_reset();
    static const uint32_t bo[4] = { 30, 30, 30, 30 };
    cc_rs_test_timing(10, bo);
    cc_rs *rs = u_new();
    if (!rs) goto out;
    CHECK_INT(cc_rs_update(rs, "r1", NULL), 0);
    u_result(CC_FAIL_SERVER, 500, 0);
    CHECK_INT(u_report(rs, "r1", "m1", T1, 1), 30);
    u_wait_enq(1, 3000); /* 30 ms 后定时线程排出 m1（这里不执行，当作在途） */
    CHECK_INT(u_nenq(), 1);
    char old_c[64];
    int old_code;
    cc_mutex_lock(&U.mu);
    snprintf(old_c, sizeof old_c, "%s", U.enq_c);
    old_code = U.enq_code;
    cc_mutex_unlock(&U.mu);
    CHECK_STR(u_sending(rs), "m1");
    CHECK_INT(cc_rs_update(rs, "r2", NULL), 0); /* 换会话 */
    CHECK_INT(u_report(rs, "r2", "n1", T1, 1), 30);
    u_wait_enq(2, 3000);
    CHECK_INT(u_nenq(), 2);
    char room[64], id[64];
    cc_mutex_lock(&U.mu);
    snprintf(room, sizeof room, "%s", U.enq_room);
    snprintf(id, sizeof id, "%s", U.enq_id);
    cc_mutex_unlock(&U.mu);
    CHECK_STR(room, "r2");
    CHECK_STR(id, "n1");
    /* 旧的 m1 这时才执行：不发，也不清 n1 的在途 */
    int calls = u_calls();
    cc_rs_run(rs, CC_RS_CMD_REPORT, 0, "r1", "m1", old_c, old_code, 1, NULL);
    CHECK_INT(u_calls(), calls);
    CHECK_STR(u_sending(rs), "n1");
out:
    cc_rs_free(rs);
    cc_rs_test_reset_timing();
}

/* 对方水位索引：多房间多读者的查询与暴力结果一致、只前进、总数上限 */
void test_rs_unit_peer_index(void) {
    u_reset();
    cc_rs *rs = u_new();
    if (!rs) goto out;
    enum { NR = 40, NU = 50 };
    static int64_t want[NR][NU];
    memset(want, 0, sizeof want);
    unsigned x = 12345;
    for (int k = 0; k < 3 * NR * NU; k++) { /* 伪随机顺序、可能后退的回执 */
        x = x * 1103515245u + 12345u;
        int r = (int)((x >> 8) % NR), u = (int)((x >> 16) % NU);
        int sec = (int)((x >> 4) % 50), usec = (int)(x % 1000000);
        char room[16], rd[16], mid[16], at[64];
        snprintf(room, sizeof room, "room%02d", r);
        snprintf(rd, sizeof rd, "user%02d", u + 2);
        snprintf(mid, sizeof mid, "m%d", k);
        snprintf(at, sizeof at, "2026-12-07T10:00:%02d.%06dZ", sec, usec);
        u_read(rs, room, mid, rd, at);
        int64_t us = cc_db_time_us(at);
        if (us > want[r][u]) want[r][u] = us;
    }
    bool all_ok = true;
    for (int r = 0; r < NR; r++) {
        char room[16];
        snprintf(room, sizeof room, "room%02d", r);
        int64_t mx = 0;
        for (int u = 0; u < NU; u++) {
            char rd[16];
            snprintf(rd, sizeof rd, "user%02d", u + 2);
            if (cc_rs_peer_until(rs, room, rd) != want[r][u]) all_ok = false;
            if (want[r][u] > mx) mx = want[r][u];
        }
        if (cc_rs_peer_until(rs, room, NULL) != mx) all_ok = false;
        for (int u = 0; u < NU; u++) { /* 以各读者的水位为界计数（含边界） */
            int64_t edge = want[r][u];
            if (!edge) continue;
            int n = 0, n1 = 0;
            for (int v = 0; v < NU; v++) {
                if (want[r][v] && want[r][v] >= edge) n++;
                if (want[r][v] && want[r][v] >= edge + 1) n1++;
            }
            if (cc_rs_peer_count(rs, room, edge) != n || cc_rs_peer_count(rs, room, edge + 1) != n1) all_ok = false;
        }
    }
    CHECK(all_ok);
    CHECK_INT(cc_rs_peer_count(rs, "nope", 0), 0);
    CHECK(cc_rs_peer_until(rs, "nope", NULL) == 0);
    CHECK(cc_rs_peer_until(rs, "room00", "nobody") == 0);
    cc_rs_reset(rs);
    CHECK(cc_rs_peer_until(rs, "room00", NULL) == 0);
    /* 上限 20000：满了以后新读者不记，已有读者照常前进 */
    for (int k = 0; k < 20000; k++) {
        char room[16], rd[16];
        snprintf(room, sizeof room, "big%03d", k / 100);
        snprintf(rd, sizeof rd, "r%05d", k);
        u_read(rs, room, "m", rd, T1);
    }
    CHECK_INT(cc_rs_peer_count(rs, "big000", 0), 100);
    CHECK_INT(cc_rs_peer_count(rs, "big199", 0), 100);
    u_read(rs, "big000", "m", "late", T2);
    CHECK(cc_rs_peer_until(rs, "big000", "late") == 0);
    u_read(rs, "big000", "m9", "r00007", T3);
    CHECK(cc_rs_peer_until(rs, "big000", "r00007") == cc_db_time_us(T3));
    CHECK_INT(cc_rs_peer_count(rs, "big000", cc_db_time_us(T2)), 1);
out:
    cc_rs_free(rs);
}

/* ---------------------------------------------------------------- 复核补充：核心集成 */

struct cc_cs *cc_core_test_cs(cc_core *c);

/* 首次上报的跳过判断：水位时间与目标同一毫秒但 ID 不同 → 照报；水位就是目标但列表还有未读 → 照报 */
void test_rs_first_skip_edges(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    char c1[600], c2[600], c3[600], all[2048];
    chat(c1, sizeof c1, "r1", 4, false, "m0", "2026-12-07T09:00:00Z", "m5", T5);
    chat(c2, sizeof c2, "r2", 2, false, "n2", "2026-12-07T10:01:02Z", "n2", "2026-12-07T10:01:02Z"); /* 水位在 n2 但未读 2 */
    chat(c3, sizeof c3, "r3", 0, false, "kx", "2026-12-07T10:02:01Z", "k1", "2026-12-07T10:02:01Z"); /* 同一毫秒、另一条 */
    snprintf(all, sizeof all, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 0, all);
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r2") || !open_room(&E, &L, "r3")) goto out;
    cc_read_cond c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r3", &c), 0);
    WAIT(E.c, &L, s_count("POST", "/rooms/r3/messages/read_until") == 1, 3000);
    CHECK_INT(s_count("POST", "/rooms/r3/messages/read_until"), 1);
    CHECK_INT(cc_read_update(E.c, "r2", &c), 0);
    WAIT(E.c, &L, R2_REPORTS() == 1, 3000);
    CHECK_INT(R2_REPORTS(), 1);
    WAIT(E.c, &L, row_of(E.c, "r2").unread == 0, 2000);
    CHECK_INT(row_of(E.c, "r2").unread, 0);
out:
    env_down(&E);
}

/* 上报目标跳过已删除的消息 */
void test_rs_target_skips_deleted(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    char m[2][400], body[1024];
    msg(m[0], 400, "r5", "p1", "u2", T1);
    snprintf(m[1], 400,
             "{\"id\":\"p2\",\"room_id\":\"r5\",\"sender_id\":\"u2\",\"content\":\"\",\"message_type\":\"text\","
             "\"created_at\":\"" T2 "\",\"is_deleted\":true}");
    snprintf(body, sizeof body, "[%s,%s]", m[0], m[1]);
    s_route("GET", "/rooms/r5/messages*", 200, 0, body);
    s_route("POST", "/rooms/r5/messages/read_until", 200, 0, "{\"success\":true,\"count\":1}");
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r5")) goto out;
    cc_read_cond c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r5", &c), 0);
    WAIT(E.c, &L, s_count("POST", "/rooms/r5/messages/read_until") == 1, 3000);
    char b[256];
    s_body("POST", "/rooms/r5/messages/read_until", 0, b, sizeof b);
    CHECK_STR(b, "{\"message_id\":\"p1\"}");
out:
    env_down(&E);
}

/* 上报成功回写列表：目标与列表末条同一时刻（ID 不同）也算读到末条 */
void test_rs_applied_same_time(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    char c1[600], c2[600], c3[600], all[2048];
    chat(c1, sizeof c1, "r1", 4, false, "m0", "2026-12-07T09:00:00Z", "mx", T5); /* 末条 mx 与 m5 同一时刻 */
    chat(c2, sizeof c2, "r2", 2, false, NULL, NULL, "n2", "2026-12-07T10:01:02Z");
    chat(c3, sizeof c3, "r3", 0, false, "k1", "2026-12-07T10:02:01Z", "k1", "2026-12-07T10:02:01Z");
    snprintf(all, sizeof all, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 0, all);
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) goto out;
    cc_read_cond c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_READ_REPORTED, 0, "\"ok\":true", 0) >= 0, 3000);
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 0, 2000);
    CHECK_INT(row_of(E.c, "r1").unread, 0);
    CHECK_STR(row_lr(E.c, "r1"), "m5");
out:
    env_down(&E);
}

static bool tl_has(cc_core *c, const char *room, const char *id);

static uint32_t tl_flags(cc_core *c, const char *room) {
    const cc_timeline_view *v = cc_timeline_acquire(c, room);
    uint32_t f = v ? v->flags : CC_VIEW_STALE;
    cc_timeline_release(v);
    return f;
}

#define PUSH_MSG(id, at)                                                                                              \
    s_push("{\"type\":\"message\",\"id\":\"" id "\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"c-" id      \
           "\",\"message_type\":\"text\",\"timestamp\":\"" at "\"}")
#define PUSH_OWN_READ(mid, until, uc)                                                                                  \
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"" mid "\",\"reader_id\":\"u1\",\"read_at\":\"" \
           until "\",\"read_until_at\":\"" until "\",\"unread_count\":" uc "}")
#define TR6 "2026-12-07T10:00:06Z"
#define TR7 "2026-12-07T10:00:07Z"

/* 015 FR-024 R8：本人回执的 unread_count 在服务端提交后单独计数，之后才到的新消息本地已 +1，直接覆盖会少计。
 * 时间线打开且与服务端确认连续时按它精确数 read_until 之后的他人消息（两种到达顺序；本人消息不计；不整表同步） */
void test_cs_receipt_r8(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    if (!open_room(&E, &L, "r1")) goto out;
    WAIT(E.c, &L, !(tl_flags(E.c, "r1") & CC_VIEW_STALE) && !(tl_flags(E.c, "r1") & CC_VIEW_LOADING), 3000);
    CHECK(!(tl_flags(E.c, "r1") & CC_VIEW_STALE));
    idle(E.c, &L, 200);
    int chats0 = s_count("GET", "/chats");
    /* 0. 读到 m1 的回执（列表水位在 m0）：数 m3 m4 m5，本人的 m2 不计 */
    PUSH_OWN_READ("m1", T1, "0");
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 3, 3000);
    CHECK_INT(row_of(E.c, "r1").unread, 3);
    CHECK_STR(row_lr(E.c, "r1"), "m1");
    /* 1. 回执先到（读到 m5，服务端数 0），新消息 m6 后到：0 → 1 */
    PUSH_OWN_READ("m5", T5, "0");
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 0, 3000);
    CHECK_INT(row_of(E.c, "r1").unread, 0);
    CHECK_STR(row_lr(E.c, "r1"), "m5");
    PUSH_MSG("m6", TR6);
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 1 && tl_has(E.c, "r1", "m6"), 3000);
    CHECK_INT(row_of(E.c, "r1").unread, 1);
    /* 2. 新消息 m7 先到（本地 +1 → 2），读到 m6 的回执后到、服务端计数早于 m7（0）：覆盖后补上 m7 → 1 */
    PUSH_MSG("m7", TR7);
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 2 && tl_has(E.c, "r1", "m7"), 3000);
    CHECK_INT(row_of(E.c, "r1").unread, 2);
    PUSH_OWN_READ("m6", TR6, "0");
    WAIT(E.c, &L, strcmp(row_lr(E.c, "r1"), "m6") == 0, 3000);
    idle(E.c, &L, 200);
    CHECK_STR(row_lr(E.c, "r1"), "m6");
    CHECK_INT(row_of(E.c, "r1").unread, 1);
    /* 3. 迟到的更早回执（读到 m1，计数 0）：服务端按它保存的水位（m6）数，下界取较晚的 m6 → 只数 m7；水位不后退 */
    PUSH_OWN_READ("m1", T1, "3");
    idle(E.c, &L, 500);
    CHECK_INT(row_of(E.c, "r1").unread, 1);
    CHECK_STR(row_lr(E.c, "r1"), "m6");
    idle(E.c, &L, 200);
    CHECK_INT(s_count("GET", "/chats"), chats0); /* 都能精确数：不整表同步 */
out:
    env_down(&E);
}

/* R8：时间线没打开（数不准）、列表末条晚于回执水位：先用服务端值，再整表同步以服务端为准 */
void test_cs_receipt_r8_sync(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    idle(E.c, &L, 300);
    PUSH_MSG("m6", TR6);
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 5, 3000);
    CHECK_INT(row_of(E.c, "r1").unread, 5);
    int chats0 = s_count("GET", "/chats");
    char c1[600], c2[600], c3[600], all[2048];
    chat(c1, sizeof c1, "r1", 1, false, "m5", T5, "m6", TR6); /* 服务端此刻：读到 m5，之后还有 m6 */
    chat(c2, sizeof c2, "r2", 2, false, NULL, NULL, "n2", "2026-12-07T10:01:02Z");
    chat(c3, sizeof c3, "r3", 0, false, "k1", "2026-12-07T10:02:01Z", "k1", "2026-12-07T10:02:01Z");
    snprintf(all, sizeof all, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 0, all);
    PUSH_OWN_READ("m5", T5, "0"); /* 计数早于 m6 */
    WAIT(E.c, &L, s_count("GET", "/chats") == chats0 + 1 && row_of(E.c, "r1").unread == 1, 3000);
    CHECK_INT(s_count("GET", "/chats"), chats0 + 1);
    CHECK_INT(row_of(E.c, "r1").unread, 1);
    /* 回执水位不早于列表末条：服务端值就是准的，不同步 */
    PUSH_OWN_READ("m6", TR6, "0");
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 0, 3000);
    idle(E.c, &L, 300);
    CHECK_INT(row_of(E.c, "r1").unread, 0);
    CHECK_INT(s_count("GET", "/chats"), chats0 + 1);
out:
    env_down(&E);
}

/* 本人 message_read：带 unread_count 时直接覆盖（列表末条已过时也不清零）；水位字段只前进 */
void test_cs_own_receipt_override(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    /* 回执点名的就是列表末条 m5，但服务端说还有 2 条（列表末条已过时） */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m5\",\"reader_id\":\"u1\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T5 "\",\"unread_count\":2}");
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 2, 3000);
    idle(E.c, &L, 150);
    CHECK_INT(row_of(E.c, "r1").unread, 2);
    CHECK_STR(row_lr(E.c, "r1"), "m5");
    /* 迟到的更早回执：服务端按它保存的水位（m5）数，下界取较晚的 m5，列表末条不晚于它 → 服务端值可信，不同步；水位不后退 */
    int chats0 = s_count("GET", "/chats");
    char c1[600], c2[600], c3[600], all[2048];
    chat(c1, sizeof c1, "r1", 3, false, "m5", T5, "m5", T5);
    chat(c2, sizeof c2, "r2", 2, false, NULL, NULL, "n2", "2026-12-07T10:01:02Z");
    chat(c3, sizeof c3, "r3", 0, false, "k1", "2026-12-07T10:02:01Z", "k1", "2026-12-07T10:02:01Z");
    snprintf(all, sizeof all, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 0, all);
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m3\",\"reader_id\":\"u1\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T3 "\",\"unread_count\":3}");
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 3, 3000);
    idle(E.c, &L, 300);
    CHECK_INT(s_count("GET", "/chats"), chats0);
    CHECK_INT(row_of(E.c, "r1").unread, 3);
    CHECK_STR(row_lr(E.c, "r1"), "m5");
    /* 旧服务端（没有 unread_count）读到末条：清零 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m5\",\"reader_id\":\"u1\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T5 "\"}");
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 0, 3000);
    CHECK_INT(row_of(E.c, "r1").unread, 0);
out:
    env_down(&E);
}

/* 会话列表“标为已读”：同会话合并、看覆盖层、请求期间来了新消息不清零、末条是本地待发 ID 时不报它 */
void test_rs_mark_read_ops(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    s_route("DELETE", "/rooms/r2/marked-unread", 200, 0, "{\"room_id\":\"r2\",\"marked_unread\":false}");
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    idle(E.c, &L, 300);
    char c1[600], c2[600], c3[600], all[2048];
    /* 1. 后台线程被慢同步占住时连提交两次同会话的已读操作：只发一次（合并） */
    chat(c1, sizeof c1, "r1", 4, false, "m0", "2026-12-07T09:00:00Z", "m5", T5);
    chat(c2, sizeof c2, "r2", 2, false, NULL, NULL, "n2", "2026-12-07T10:01:02Z");
    chat(c3, sizeof c3, "r3", 0, false, "k1", "2026-12-07T10:02:01Z", "k1", "2026-12-07T10:02:01Z");
    snprintf(all, sizeof all, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 600, all);
    cc_req sr = cc_chat_list_sync(E.c);
    idle(E.c, &L, 100);
    cc_req a = cc_cs_op(cc_core_test_cs(E.c), CC_CS_OP_READ, "r2", 0, "n2");
    cc_req b = cc_cs_op(cc_core_test_cs(E.c), CC_CS_OP_READ, "r2", 0, "n2");
    CHECK(a != 0 && b != 0);
    WAIT(E.c, &L, efinal(&L, sr) >= 0 && efinal(&L, b) >= 0, 5000);
    idle(E.c, &L, 200);
    CHECK_INT(R2_REPORTS(), 1);
    /* 2. 已有排队的“标为已读”时再点：看覆盖层（未读已是 0）→ 取消标记，不再报一次 */
    s_route("GET", "/chats", 200, 0, all); /* r2 回到未读 2 */
    sr = cc_chat_list_sync(E.c);
    WAIT(E.c, &L, efinal(&L, sr) >= 0 && row_of(E.c, "r2").unread == 2, 3000);
    s_route("GET", "/chats", 200, 600, all);
    sr = cc_chat_list_sync(E.c);
    idle(E.c, &L, 100);
    int dels = s_count("DELETE", "/rooms/r2/marked-unread"), reps = R2_REPORTS();
    a = cc_chat_mark_read(E.c, "r2");
    b = cc_chat_mark_read(E.c, "r2");
    WAIT(E.c, &L, efinal(&L, a) >= 0 && efinal(&L, b) >= 0, 5000);
    CHECK_INT(R2_REPORTS(), reps + 1);
    CHECK_INT(s_count("DELETE", "/rooms/r2/marked-unread"), dels + 1);
    /* 3. 提交后、执行前列表已更新出新消息 n3（排在前面的慢同步带回来的）：读到 n2 成功后不清零（末条已不是 n2）。
     *    WS 推送与操作在同一后台线程串行处理，推送只会在操作完成后并入，所以用同步来制造“提交后末条变了” */
    s_route("GET", "/chats", 200, 0, all);
    sr = cc_chat_list_sync(E.c);
    WAIT(E.c, &L, efinal(&L, sr) >= 0 && row_of(E.c, "r2").unread == 2, 3000);
    char c2n[600], alln[2048];
    chat(c2n, sizeof c2n, "r2", 3, false, NULL, NULL, "n3", "2026-12-07T10:01:03Z");
    snprintf(alln, sizeof alln, "[%s,%s,%s]", c1, c2n, c3);
    s_route("GET", "/chats", 200, 500, alln);
    sr = cc_chat_list_sync(E.c);
    idle(E.c, &L, 100);
    a = cc_chat_mark_read(E.c, "r2"); /* 提交时末条还是 n2 */
    WAIT(E.c, &L, efinal(&L, a) >= 0, 3000);
    CHECK(efinal(&L, a) >= 0 && L.ev[efinal(&L, a)].kind == CC_EV_DONE);
    char bn[256];
    s_body("POST", "/rooms/r2/messages/read_until", R2_REPORTS() - 1, bn, sizeof bn);
    CHECK_STR(bn, "{\"message_id\":\"n2\"}");
    idle(E.c, &L, 100);
    CHECK_INT(row_of(E.c, "r2").unread, 3); /* 精确值以服务端随后推送的本人 message_read 为准 */
    CHECK_STR(row_lm(E.c, "r2"), "n3");
    s_route("GET", "/chats", 200, 0, all);
    /* 4. 末条是本地待发 ID：没打开时间线 → 不报它（改为取消标记）；打开后取最新一条已确认的 m5 */
    chat(c1, sizeof c1, "r1", 4, false, "m0", "2026-12-07T09:00:00Z", "local-zz", T5);
    snprintf(all, sizeof all, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 0, all);
    sr = cc_chat_list_sync(E.c);
    WAIT(E.c, &L, efinal(&L, sr) >= 0 && strcmp(row_lm(E.c, "r1"), "local-zz") == 0, 3000);
    CHECK_STR(row_lm(E.c, "r1"), "local-zz");
    int r1 = R1_REPORTS();
    a = cc_chat_mark_read(E.c, "r1");
    WAIT(E.c, &L, efinal(&L, a) >= 0, 3000);
    CHECK_INT(R1_REPORTS(), r1);
    CHECK(efinal(&L, a) >= 0 && strstr(L.ev[efinal(&L, a)].payload, "\"op\":\"marked_unread\""));
    if (!open_room(&E, &L, "r1")) goto out;
    a = cc_chat_mark_read(E.c, "r1");
    WAIT(E.c, &L, efinal(&L, a) >= 0, 3000);
    CHECK_INT(R1_REPORTS(), r1 + 1);
    char bd[256];
    s_body("POST", "/rooms/r1/messages/read_until", r1, bd, sizeof bd);
    CHECK_STR(bd, "{\"message_id\":\"m5\"}");
out:
    env_down(&E);
}

static bool tl_has(cc_core *c, const char *room, const char *id) {
    const cc_timeline_view *v = cc_timeline_acquire(c, room);
    bool hit = false;
    for (size_t i = 0; v && i < v->count && !hit; i++) hit = v->items[i].msg.id && strcmp(v->items[i].msg.id, id) == 0;
    cc_timeline_release(v);
    return hit;
}

/* join 竞态（真实订阅语义）：就绪后的列表同步早于 join 生效，中间发布的消息推送收不到；
 * join 全部生效（joined）后静默一会儿再同步列表、补拉打开的时间线，补上这条 */
void test_ws_join_settle_resync(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    g.join_mode = true;
    g.join_hold = true; /* 先不处理 join：确定地落在“已就绪、未订阅”的窗口里 */
    g.join_delay = 30;
    cc_wss_test_join_timing(300, 60000);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) goto out;
    int synced0 = ecount(&L, CC_EV_CHATS_SYNCED, NULL);
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0 && ecount(&L, CC_EV_CHATS_SYNCED, NULL) > synced0, 5000);
    WAIT(E.c, &L, s_get(&g.joins_seen) >= 3, 3000);
    CHECK(s_get(&g.joins_seen) >= 3); /* r1 r2 r3 已发 join，服务端还没处理 */
    idle(E.c, &L, 200);
    int chats_before = s_count("GET", "/chats");
    /* 这时 B 发了 m6：服务端更新未读与消息列表，推送因还没订阅而丢 */
    char m[6][300], body[2048], c1[600], c2[600], c3[600], all[2048];
    const char *T6 = "2026-12-07T10:00:06Z";
    chat(c1, sizeof c1, "r1", 5, false, "m0", "2026-12-07T09:00:00Z", "m6", T6);
    chat(c2, sizeof c2, "r2", 2, false, NULL, NULL, "n2", "2026-12-07T10:01:02Z");
    chat(c3, sizeof c3, "r3", 0, false, "k1", "2026-12-07T10:02:01Z", "k1", "2026-12-07T10:02:01Z");
    snprintf(all, sizeof all, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 0, all);
    snprintf(body, sizeof body, "[%s,%s,%s,%s,%s,%s]", msg(m[0], 300, "r1", "m1", "u2", T1), msg(m[1], 300, "r1", "m2", "u1", T2),
             msg(m[2], 300, "r1", "m3", "u2", T3), msg(m[3], 300, "r1", "m4", "u2", T4), msg(m[4], 300, "r1", "m5", "u2", T5),
             msg(m[5], 300, "r1", "m6", "u2", T6));
    s_route("GET", "/rooms/r1/messages*", 200, 0, body);
    s_publish("r1", "{\"type\":\"message\",\"id\":\"m6\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"c-m6\","
                    "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:00:06Z\"}");
    WAIT(E.c, &L, s_get(&g.room_dropped) == 1, 2000);
    CHECK_INT(s_get(&g.room_dropped), 1);
    idle(E.c, &L, 500);
    CHECK_INT(row_of(E.c, "r1").unread, 4); /* 还没补上 */
    CHECK_INT(s_count("GET", "/chats"), chats_before);
    /* join 生效：joined 后静默 300 ms 补同步与补拉 */
    s_hold(false);
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 5 && tl_has(E.c, "r1", "m6"), 3000);
    CHECK_INT(row_of(E.c, "r1").unread, 5);
    CHECK_STR(row_lm(E.c, "r1"), "m6");
    CHECK(tl_has(E.c, "r1", "m6"));
    CHECK_INT(s_count("GET", "/chats"), chats_before + 1);
    /* 订阅生效后的推送照常送达 */
    s_publish("r2", "{\"type\":\"message\",\"id\":\"n3\",\"room_id\":\"r2\",\"sender_id\":\"u3\",\"content\":\"c-n3\","
                    "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:01:03Z\"}");
    WAIT(E.c, &L, row_of(E.c, "r2").unread == 3, 3000);
    CHECK_INT(row_of(E.c, "r2").unread, 3);
    CHECK_INT(s_get(&g.room_sent), 1);
    /* 列表同步发现新房间 r4：只 join 它一个，生效后同样再补一次同步 */
    char c4[600], all4[2600];
    chat(c4, sizeof c4, "r4", 0, false, NULL, NULL, "q1", T1);
    snprintf(all4, sizeof all4, "[%s,%s,%s,%s]", c1, c2, c3, c4);
    s_route("GET", "/chats", 200, 0, all4);
    int joins = s_get(&g.joins_seen);
    int r1_fetch = s_count("GET", "/rooms/r1/messages");
    cc_req sr = cc_chat_list_sync(E.c);
    WAIT(E.c, &L, efinal(&L, sr) >= 0, 3000);
    int after_sync = s_count("GET", "/chats");
    WAIT(E.c, &L, s_get(&g.joins_seen) == joins + 1, 2000);
    CHECK_INT(s_get(&g.joins_seen), joins + 1);
    WAIT(E.c, &L, s_count("GET", "/chats") == after_sync + 1, 3000);
    CHECK_INT(s_count("GET", "/chats"), after_sync + 1);
    idle(E.c, &L, 300);
    CHECK_INT(s_count("GET", "/rooms/r1/messages"), r1_fetch); /* 只补拉这一批里的房间（r4 没打开）：r1 不再拉 */
out:
    env_down(&E);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS); /* 回到 test_main 的设置 */
}

/* join 一直没回 joined（例如被拒只回 error）：等满时限后照样补一次同步 */
void test_ws_join_timeout_resync(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    g.join_mode = true;
    g.join_hold = true;
    cc_wss_test_join_timing(100, 600);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    int synced0 = ecount(&L, CC_EV_CHATS_SYNCED, NULL);
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, ecount(&L, CC_EV_CHATS_SYNCED, NULL) > synced0, 5000);
    int n = s_count("GET", "/chats");
    idle(E.c, &L, 300);
    CHECK_INT(s_count("GET", "/chats"), n); /* 还在等 joined */
    WAIT(E.c, &L, s_count("GET", "/chats") == n + 1, 3000);
    CHECK_INT(s_count("GET", "/chats"), n + 1);
    idle(E.c, &L, 900);
    CHECK_INT(s_count("GET", "/chats"), n + 1); /* 只补一次 */
out:
    env_down(&E);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS); /* 回到 test_main 的设置 */
}

/* join 生效后的列表同步不放大：一次同步正在执行时又生效了两批 join，只在它之后再同步一次（合并成单个“完成后再同步”） */
void test_ws_join_sync_coalesce(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    s_route("GET", "/rooms/r7/messages*", 200, 0, "[]");
    s_route("GET", "/rooms/r8/messages*", 200, 0, "[]");
    s_route("GET", "/rooms/r9/messages*", 200, 0, "[]");
    g.join_mode = true;
    cc_wss_test_join_timing(50, 60000);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0 && s_get(&g.joins_seen) >= 3, 5000);
    idle(E.c, &L, 1200); /* 第一批（r1 r2 r3）生效后的那次同步做完 */
    char c1[600], c2[600], c3[600], all[2048];
    chat(c1, sizeof c1, "r1", 4, false, "m0", "2026-12-07T09:00:00Z", "m5", T5);
    chat(c2, sizeof c2, "r2", 2, false, NULL, NULL, "n2", "2026-12-07T10:01:02Z");
    chat(c3, sizeof c3, "r3", 0, false, "k1", "2026-12-07T10:02:01Z", "k1", "2026-12-07T10:02:01Z");
    snprintf(all, sizeof all, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 1500, all); /* 慢同步 */
    int c0 = s_count("GET", "/chats");
    int j0 = s_get(&g.joins_seen);
    CHECK(cc_timeline_open(E.c, "r7") != 0); /* 不在列表里：额外订阅，单独一批 */
    WAIT(E.c, &L, s_count("GET", "/chats") == c0 + 1, 3000);
    CHECK_INT(s_count("GET", "/chats"), c0 + 1); /* 同步 A 在执行 */
    CHECK(cc_timeline_open(E.c, "r8") != 0);
    WAIT(E.c, &L, s_get(&g.joins_seen) == j0 + 2, 2000);
    idle(E.c, &L, 300); /* r8 这批生效：排一次 */
    CHECK(cc_timeline_open(E.c, "r9") != 0);
    WAIT(E.c, &L, s_get(&g.joins_seen) == j0 + 3, 2000);
    CHECK_INT(s_get(&g.joins_seen), j0 + 3);
    idle(E.c, &L, 300); /* r9 这批生效：并进排着的那次 */
    CHECK_INT(s_count("GET", "/chats"), c0 + 1); /* A 还没完 */
    WAIT(E.c, &L, s_count("GET", "/chats") == c0 + 2, 5000);
    CHECK_INT(s_count("GET", "/chats"), c0 + 2);
    idle(E.c, &L, 2500);
    CHECK_INT(s_count("GET", "/chats"), c0 + 2); /* 不是 +3 */
out:
    env_down(&E);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS);
}

/* R8：时间线比列表新（补拉来的 m6，列表还不知道）：只数到列表末条，再整表同步以服务端为准；
 * 本机待发行比列表末条新时不算“时间线比列表新”（不触发同步） */
void test_cs_receipt_r8_tl_ahead(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    char m[6][300], body[2048];
    snprintf(body, sizeof body, "[%s,%s,%s,%s,%s,%s]", msg(m[0], 300, "r1", "m1", "u2", T1), msg(m[1], 300, "r1", "m2", "u1", T2),
             msg(m[2], 300, "r1", "m3", "u2", T3), msg(m[3], 300, "r1", "m4", "u2", T4), msg(m[4], 300, "r1", "m5", "u2", T5),
             msg(m[5], 300, "r1", "m6", "u2", TR6));
    s_route("GET", "/rooms/r1/messages*", 200, 0, body); /* 服务端已有 m6，列表末条还是 m5 */
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    if (!open_room(&E, &L, "r1")) goto out;
    WAIT(E.c, &L, !(tl_flags(E.c, "r1") & (CC_VIEW_STALE | CC_VIEW_LOADING)) && tl_has(E.c, "r1", "m6"), 3000);
    CHECK(tl_has(E.c, "r1", "m6"));
    idle(E.c, &L, 300);
    CHECK_STR(row_lm(E.c, "r1"), "m5");
    CHECK_INT(row_of(E.c, "r1").unread, 4);
    int chats0 = s_count("GET", "/chats");
    char c1[600], c2[600], c3[600], all[2048];
    chat(c1, sizeof c1, "r1", 1, false, "m5", T5, "m6", TR6);
    chat(c2, sizeof c2, "r2", 2, false, NULL, NULL, "n2", "2026-12-07T10:01:02Z");
    chat(c3, sizeof c3, "r3", 0, false, "k1", "2026-12-07T10:02:01Z", "k1", "2026-12-07T10:02:01Z");
    snprintf(all, sizeof all, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 800, all); /* 慢：先看到本地按列表末条数的结果 */
    PUSH_OWN_READ("m5", T5, "0");
    WAIT(E.c, &L, strcmp(row_lr(E.c, "r1"), "m5") == 0, 2000);
    CHECK_STR(row_lr(E.c, "r1"), "m5");
    CHECK_INT(row_of(E.c, "r1").unread, 0); /* m6 不在列表里：不计（之后由同步补上） */
    WAIT(E.c, &L, s_count("GET", "/chats") == chats0 + 1 && row_of(E.c, "r1").unread == 1, 3000);
    CHECK_INT(s_count("GET", "/chats"), chats0 + 1);
    CHECK_INT(row_of(E.c, "r1").unread, 1);
    CHECK_STR(row_lm(E.c, "r1"), "m6");
out:
    env_down(&E);
}

struct cc_tl *cc_core_test_tl(cc_core *c);

typedef struct {
    volatile int done;
    bool ok;
} pend_arg;

static void add_pending(cc_tl *tl, void *u) {
    pend_arg *a = (pend_arg *)u;
    a->ok = cc_tl_hook_local(tl, "r1", "local-22222222-2222-4222-8222-222222222222", CC_DELIVERY_SENDING,
                             "{\"id\":\"local-22222222-2222-4222-8222-222222222222\",\"room_id\":\"r1\",\"sender_id\":\"u1\","
                             "\"content\":\"hola\",\"message_type\":\"text\",\"created_at\":\"2026-12-07T10:00:09Z\"}");
    __atomic_store_n(&a->done, 1, __ATOMIC_RELEASE);
}

void test_cs_receipt_r8_pending(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    if (!open_room(&E, &L, "r1")) goto out;
    WAIT(E.c, &L, !(tl_flags(E.c, "r1") & (CC_VIEW_STALE | CC_VIEW_LOADING)), 3000);
    pend_arg a;
    memset(&a, 0, sizeof a);
    cc_tl_test_on_worker(cc_core_test_tl(E.c), add_pending, &a);
    WAIT(E.c, &L, __atomic_load_n(&a.done, __ATOMIC_ACQUIRE), 3000);
    CHECK(a.ok);
    WAIT(E.c, &L, tl_has(E.c, "r1", "local-22222222-2222-4222-8222-222222222222"), 2000);
    idle(E.c, &L, 300);
    int chats0 = s_count("GET", "/chats");
    PUSH_OWN_READ("m5", T5, "0"); /* 待发行（10:00:09）比列表末条 m5 新，但不是“时间线比列表新” */
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 0, 2000);
    idle(E.c, &L, 500);
    CHECK_INT(row_of(E.c, "r1").unread, 0);
    CHECK_INT(s_count("GET", "/chats"), chats0);
out:
    env_down(&E);
}

/* 024 T030：@ 提及的本地计数。冷启动用服务端给的数；实时新消息按 mentioned_user_ids / mention_all 增量计入（他人发的、@ 本人；
 * 自己发的、没 @ 我的不算；正在读的会话不算）；本人水位推进（message_read 带 unread_count）时按本地时间线重算，
 * 时间线数不准时不超过未读数并整表同步；未读清零时 @ 一并清零 */
static char k_mention_chats[2400];
static void mention_routes(void) {
    std_routes(false);
    char c1[900], c2[600], c3[600], *all = k_mention_chats, body[2400];
    snprintf(c1, sizeof c1,
             "{\"room_id\":\"r1\",\"name\":\"N-r1\",\"room_type\":\"group\",\"unread_count\":4,\"is_pinned\":false,"
             "\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":false,"
             "\"last_read_message_id\":\"m0\",\"last_read_at\":\"2026-12-07T09:00:00Z\","
             "\"unread_mention_count\":3,\"first_unread_mention_message_id\":\"m3\","
             "\"last_message\":{\"id\":\"m5\",\"content\":\"c-m5\",\"message_type\":\"text\",\"created_at\":\"" T5 "\",\"sender_id\":\"u2\"}}");
    chat(c2, sizeof c2, "r2", 2, false, NULL, NULL, "n2", "2026-12-07T10:01:02Z");
    chat(c3, sizeof c3, "r3", 0, false, "k1", "2026-12-07T10:02:01Z", "k1", "2026-12-07T10:02:01Z");
    snprintf(all, sizeof k_mention_chats, "[%s,%s,%s]", c1, c2, c3);
    s_route("GET", "/chats", 200, 0, all);
    /* r1 时间线：m3（@ 我）m4（@所有人）m5（@ 我）在水位之后；m2 是我自己发的并 @ 了自己，不算 */
    snprintf(body, sizeof body,
             "[{\"id\":\"m1\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"c-m1\",\"message_type\":\"text\",\"created_at\":\"" T1 "\"},"
             "{\"id\":\"m2\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"content\":\"c-m2\",\"message_type\":\"text\",\"created_at\":\"" T2 "\",\"mentioned_user_ids\":[\"u1\"]},"
             "{\"id\":\"m3\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"c-m3\",\"message_type\":\"text\",\"created_at\":\"" T3 "\",\"mentioned_user_ids\":[\"u1\",\"u9\"]},"
             "{\"id\":\"m4\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"c-m4\",\"message_type\":\"text\",\"created_at\":\"" T4 "\",\"mention_all\":true},"
             "{\"id\":\"m5\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"c-m5\",\"message_type\":\"text\",\"created_at\":\"" T5 "\",\"mentioned_user_ids\":[\"u1\"]}]");
    s_route("GET", "/rooms/r1/messages*", 200, 0, body);
}

void test_rs_mentions(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    mention_routes();
    env E;
    if (!env_up(&E, true)) goto out;
    if (!login(&E, &L)) goto out;
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_WS_RESYNC, 0, NULL, 0) >= 0, 5000);
    /* 冷启动：服务端的数 */
    WAIT(E.c, &L, row_of(E.c, "r1").found, 3000);
    CHECK_INT(row_of(E.c, "r1").mention, 3);
    CHECK_STR(row_fm(E.c, "r1"), "m3");
    CHECK_INT(row_of(E.c, "r2").mention, 0);
    CHECK_STR(row_fm(E.c, "r2"), "");

    /* 实时：r2 来了 @ 我的他人消息 → 未读 3、@ 1、落点是它 */
    s_push("{\"type\":\"message\",\"id\":\"n3\",\"room_id\":\"r2\",\"sender_id\":\"u2\",\"content\":\"@alice\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:01:03Z\",\"mentioned_user_ids\":[\"u1\"]}");
    WAIT(E.c, &L, row_of(E.c, "r2").mention == 1, 3000);
    CHECK_INT(row_of(E.c, "r2").unread, 3);
    CHECK_INT(row_of(E.c, "r2").mention, 1);
    CHECK_STR(row_fm(E.c, "r2"), "n3");
    /* 再来 @所有人：@ 2，落点仍是最早的 n3 */
    s_push("{\"type\":\"message\",\"id\":\"n4\",\"room_id\":\"r2\",\"sender_id\":\"u3\",\"content\":\"@all\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:01:04Z\",\"mention_all\":true}");
    WAIT(E.c, &L, row_of(E.c, "r2").mention == 2, 3000);
    CHECK_INT(row_of(E.c, "r2").mention, 2);
    CHECK_STR(row_fm(E.c, "r2"), "n3");
    /* 不算：自己发的（即使 @ 自己）、@ 了别人的、没有字段的旧格式 */
    s_push("{\"type\":\"message\",\"id\":\"n5\",\"room_id\":\"r2\",\"sender_id\":\"u1\",\"content\":\"yo\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:01:05Z\",\"mentioned_user_ids\":[\"u1\"],\"mention_all\":true}");
    s_push("{\"type\":\"message\",\"id\":\"n6\",\"room_id\":\"r2\",\"sender_id\":\"u2\",\"content\":\"@bob\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:01:06Z\",\"mentioned_user_ids\":[\"u9\"]}");
    s_push("{\"type\":\"message\",\"id\":\"n7\",\"room_id\":\"r2\",\"sender_id\":\"u2\",\"content\":\"plain\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:01:07Z\"}");
    WAIT(E.c, &L, strcmp(row_lm(E.c, "r2"), "n7") == 0, 3000);
    CHECK_INT(row_of(E.c, "r2").unread, 6); /* 2 + n3 n4 n6 n7（n5 自己发的不计） */
    CHECK_INT(row_of(E.c, "r2").mention, 2);
    /* 乱序 / 重复的 @ 消息不重复计 */
    s_push("{\"type\":\"message\",\"id\":\"n4\",\"room_id\":\"r2\",\"sender_id\":\"u3\",\"content\":\"@all\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:01:04Z\",\"mention_all\":true}");
    idle(E.c, &L, 200);
    CHECK_INT(row_of(E.c, "r2").mention, 2);

    /* 编辑事件只带新正文、不带 mentioned_user_ids（服务端已知缺口）：@ 计数不动，以服务端下次返回为准 */
    s_push("{\"type\":\"message_update\",\"room_id\":\"r2\",\"message_id\":\"n7\",\"update_type\":\"edited\","
           "\"content\":\"plain editado\",\"is_deleted\":false}");
    idle(E.c, &L, 200);
    CHECK_INT(row_of(E.c, "r2").mention, 2);
    CHECK_STR(row_fm(E.c, "r2"), "n3");

    /* 正在读 r3（前台、可见）：来的 @ 不计（未读照常 +1，由已读上报清掉） */
    cc_read_cond c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r3", &c), 0);
    s_push("{\"type\":\"message\",\"id\":\"k2\",\"room_id\":\"r3\",\"sender_id\":\"u2\",\"content\":\"@alice\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:02:02Z\",\"mentioned_user_ids\":[\"u1\"]}");
    WAIT(E.c, &L, strcmp(row_lm(E.c, "r3"), "k2") == 0, 3000);
    CHECK_INT(row_of(E.c, "r3").mention, 0);
    CHECK_STR(row_fm(E.c, "r3"), "");
    /* 窗口失焦（不可读）：照常计 */
    c.window_active = false;
    CHECK_INT(cc_read_update(E.c, "r3", &c), 0);
    s_push("{\"type\":\"message\",\"id\":\"k3\",\"room_id\":\"r3\",\"sender_id\":\"u2\",\"content\":\"@alice\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:02:03Z\",\"mentioned_user_ids\":[\"u1\"]}");
    WAIT(E.c, &L, row_of(E.c, "r3").mention == 1, 3000);
    CHECK_INT(row_of(E.c, "r3").mention, 1);
    CHECK_STR(row_fm(E.c, "r3"), "k3");
    CHECK_INT(cc_read_update(E.c, NULL, NULL), 0);
    /* 旧格式的已读回执（没有 unread_count）读到末条：未读与 @ 一起清零 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r3\",\"message_id\":\"k3\",\"reader_id\":\"u1\",\"read_at\":\"" T5 "\"}");
    WAIT(E.c, &L, row_of(E.c, "r3").unread == 0, 3000);
    CHECK_INT(row_of(E.c, "r3").unread, 0);
    CHECK_INT(row_of(E.c, "r3").mention, 0);
    CHECK_STR(row_fm(E.c, "r3"), "");

    /* 水位推进（他端已读）：r1 的时间线先打开，本地能精确数 */
    if (!open_room(&E, &L, "r1")) goto out;
    CHECK_INT(cc_read_update(E.c, NULL, NULL), 0);
    /* 读到 m3：还剩 m4（@所有人）、m5（@ 我）→ @ 2、落点 m4 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m3\",\"reader_id\":\"u1\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T3 "\",\"unread_count\":2}");
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 2 && row_of(E.c, "r1").mention == 2, 3000);
    CHECK_INT(row_of(E.c, "r1").unread, 2);
    CHECK_INT(row_of(E.c, "r1").mention, 2);
    CHECK_STR(row_fm(E.c, "r1"), "m4");
    /* 读到 m4：剩 m5 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m4\",\"reader_id\":\"u1\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T4 "\",\"unread_count\":1}");
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 1 && row_of(E.c, "r1").mention == 1, 3000);
    CHECK_INT(row_of(E.c, "r1").mention, 1);
    CHECK_STR(row_fm(E.c, "r1"), "m5");
    /* 迟到的旧回执（水位不后退）：计数下界取本地已知水位，仍是 1 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m3\",\"reader_id\":\"u1\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T3 "\",\"unread_count\":1}");
    idle(E.c, &L, 300);
    CHECK_INT(row_of(E.c, "r1").mention, 1);
    CHECK_STR(row_fm(E.c, "r1"), "m5");
    /* 全部读完：未读与 @ 一起清零，落点没有 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r1\",\"message_id\":\"m5\",\"reader_id\":\"u1\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"" T5 "\",\"unread_count\":0}");
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 0, 3000);
    CHECK_INT(row_of(E.c, "r1").mention, 0);
    CHECK_STR(row_fm(E.c, "r1"), "");

    /* 本地时间线数不准（r2 没打开）：@ 不超过未读数；会话列表以服务端下次返回为准 */
    s_route("GET", "/chats", 200, 1500, k_mention_chats); /* 整表同步慢一点：先看到本地的结果 */
    int gets = s_count("GET", "/chats");
    s_push("{\"type\":\"message_read\",\"room_id\":\"r2\",\"message_id\":\"n3\",\"reader_id\":\"u1\",\"read_at\":\"" T5
           "\",\"read_until_at\":\"2026-12-07T10:01:03Z\",\"unread_count\":1}");
    WAIT(E.c, &L, row_of(E.c, "r2").unread == 1, 3000);
    CHECK_INT(row_of(E.c, "r2").unread, 1);
    CHECK_INT(row_of(E.c, "r2").mention, 1); /* 2 → 不超过未读数 1 */
    WAIT(E.c, &L, s_count("GET", "/chats") > gets, 3000);
    CHECK(s_count("GET", "/chats") > gets); /* 数不准：再整表同步一次 */
out:
    env_down(&E);
}

/* 上报成功回写列表：msg_id 之后只有已删除 / 本人消息时，本地权威时间线确认无未读他人消息，清零未读与旧 @ 落点；
 * 若之后仍有他人未读消息，则不清零未读 */
void test_rs_applied_trailing_own_sys(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(false);
    char c1[700], c2[600], all[2048];
    snprintf(c1, sizeof c1,
             "{\"room_id\":\"r1\",\"name\":\"N-r1\",\"room_type\":\"group\",\"unread_count\":2,\"unread_mention_count\":1,"
             "\"first_unread_mention_message_id\":\"m2\",\"is_pinned\":false,\"notification_settings\":0,\"is_muted\":false,"
             "\"marked_unread\":false,\"last_read_message_id\":\"m0\",\"last_read_at\":\"2026-12-07T09:00:00Z\","
             "\"last_message\":{\"id\":\"m4\",\"content\":\"c-m4\",\"message_type\":\"text\",\"created_at\":\"" T4 "\",\"sender_id\":\"u1\"}}");
    chat(c2, sizeof c2, "r2", 2, false, NULL, NULL, "n2", "2026-12-07T10:01:02Z");
    snprintf(all, sizeof all, "[%s,%s]", c1, c2);
    s_route("GET", "/chats", 200, 0, all);
    char m[4][360], body[2048];
    snprintf(body, sizeof body, "[%s,"
             "{\"id\":\"m2\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"@u1 hi\",\"message_type\":\"text\","
             "\"mentioned_user_ids\":[\"u1\"],\"created_at\":\"" T2 "\"},"
             "{\"id\":\"m3\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"\",\"message_type\":\"text\","
             "\"is_deleted\":true,\"deleted_reason\":1,\"created_at\":\"" T3 "\"},"
             "%s]",
             msg(m[0], 360, "r1", "m1", "u2", T1), msg(m[3], 360, "r1", "m4", "u1", T4));
    s_route("GET", "/rooms/r1/messages*", 200, 0, body);
    env E;
    if (!env_up(&E, false)) goto out;
    if (!login(&E, &L) || !open_room(&E, &L, "r1")) goto out;
    WAIT(E.c, &L, !(tl_flags(E.c, "r1") & CC_VIEW_STALE) && !(tl_flags(E.c, "r1") & CC_VIEW_LOADING), 3000);
    cc_read_cond c = cond_ok(NULL);
    CHECK_INT(cc_read_update(E.c, "r1", &c), 0);
    WAIT(E.c, &L, efind(&L, CC_EV_READ_REPORTED, 0, "\"ok\":true", 0) >= 0, 3000);
    WAIT(E.c, &L, row_of(E.c, "r1").unread == 0, 2000);
    CHECK_INT(row_of(E.c, "r1").unread, 0);
    CHECK_INT(row_of(E.c, "r1").mention, 0);
    CHECK_STR(row_fm(E.c, "r1"), "");
    CHECK_STR(row_lr(E.c, "r1"), "m2");

    /* 负向：r2 之后还有他人消息 n2，只报 n1 不得清零未读 */
    if (!open_room(&E, &L, "r2")) goto out;
    WAIT(E.c, &L, !(tl_flags(E.c, "r2") & CC_VIEW_STALE) && !(tl_flags(E.c, "r2") & CC_VIEW_LOADING), 3000);
    c = cond_ok("n1");
    CHECK_INT(cc_read_update(E.c, "r2", &c), 0);
    WAIT(E.c, &L, ecount(&L, CC_EV_READ_REPORTED, "\"ok\":true") == 2, 3000);
    idle(E.c, &L, 150);
    CHECK_INT(row_of(E.c, "r2").unread, 2);
out:
    env_down(&E);
}
