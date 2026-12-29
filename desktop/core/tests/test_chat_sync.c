/* 会话列表同步（022 T080）：经核心 + 环回假服务端（HTTP 与 WS）驱动。覆盖缓存先显、服务端结果写回本地并重新发布、
 * 网络失败保留缓存、乐观操作与失败回滚、作废（同属性更新的操作、退出 / 换账号、cc_cancel）、列表类 WS 事件
 * （去重、乱序、未知会话重拉）、join 订阅、分组增量与编辑、已归档、全部已读、通用设置与本地落盘。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/db.h"
#include "../src/fileio.h"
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
    char ws_in[600][200];
    int ws_in_n;
    int ws_drop; /* >0：断开当前连接（模拟断线） */
    bool reply_joined; /* 对每条 join 回 joined（输入状态上行要等 join 答复完才发） */
    const char *uid;
} g;

static void s_reset(void) {
    if (!g.inited) cc_mutex_init(&g.mu);
    g.inited = true;
    cc_mutex_lock(&g.mu);
    g.nroutes = g.nlog = g.ws_n = g.ws_in_n = g.ws_drop = 0;
    g.reply_joined = false;
    g.uid = "u1";
    cc_mutex_unlock(&g.mu);
}

/* 设置（或替换）一条路由 */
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
static int s_count(const char *method, const char *prefix) {
    cc_mutex_lock(&g.mu);
    int n = 0;
    char key[220];
    snprintf(key, sizeof key, "%s %s", method, prefix);
    for (int i = 0; i < g.nlog; i++) {
        size_t kl = strlen(key);
        if (strncmp(g.log[i], key, kl) == 0 && (g.log[i][kl] == 0 || g.log[i][kl] == '?')) n++;
    }
    cc_mutex_unlock(&g.mu);
    return n;
}

/* 最近一次匹配请求的体 */
static void s_last_body(const char *method, const char *prefix, char *out, size_t cap) {
    out[0] = 0;
    cc_mutex_lock(&g.mu);
    char key[220];
    snprintf(key, sizeof key, "%s %s", method, prefix);
    for (int i = g.nlog; i-- > 0;)
        if (strncmp(g.log[i], key, strlen(key)) == 0) {
            snprintf(out, cap, "%s", g.logbody[i]);
            break;
        }
    cc_mutex_unlock(&g.mu);
}

/* 完全相同的 "METHOD path"（含查询串）的次数 */
static int s_count_full(const char *full) {
    cc_mutex_lock(&g.mu);
    int n = 0;
    for (int i = 0; i < g.nlog; i++) n += strcmp(g.log[i], full) == 0;
    cc_mutex_unlock(&g.mu);
    return n;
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
                 "{\"token\":\"A-%s\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\",\"user\":{\"id\":\"%s\",\"username\":\"%s\"}}",
                 g.uid, g.uid, g.uid);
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

static int s_ws_in(const char *needle) {
    cc_mutex_lock(&g.mu);
    int n = 0;
    for (int i = 0; i < g.ws_in_n; i++)
        if (strstr(g.ws_in[i], needle)) n++;
    cc_mutex_unlock(&g.mu);
    return n;
}

static void s_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (wsc_accept(c) != 0) return;
    char buf[2048];
    if (wsc_wait_text(c, "\"type\":\"auth\"", buf, sizeof buf, 3000) != 1) return;
    char m[160];
    cc_mutex_lock(&g.mu);
    snprintf(m, sizeof m, "{\"type\":\"authed\",\"user_id\":\"%s\",\"conn_id\":\"c%d\"}", g.uid, idx);
    cc_mutex_unlock(&g.mu);
    if (wsc_send_text(c, m) != 0) return;
    for (;;) {
        cc_mutex_lock(&g.mu);
        int n = g.ws_n;
        static char out[64][2048];
        for (int i = 0; i < n; i++) memcpy(out[i], g.ws_out[i], sizeof out[i]);
        g.ws_n = 0;
        bool drop = g.ws_drop > 0;
        if (drop) g.ws_drop--;
        cc_mutex_unlock(&g.mu);
        if (drop) return; /* 直接断开 TCP */
        for (int i = 0; i < n; i++) wsc_send_text(c, out[i]);
        int r = wsc_recv(c, buf, sizeof buf, 20);
        if (r < 0) return;
        if (r == 1) {
            if (strstr(buf, "\"type\":\"ping\"")) wsc_send_text(c, "{\"type\":\"pong\"}");
            cc_mutex_lock(&g.mu);
            bool rj = g.reply_joined;
            cc_mutex_unlock(&g.mu);
            const char *jp = rj ? strstr(buf, "\"type\":\"join\"") : NULL;
            const char *rp = jp ? strstr(buf, "\"room_id\":\"") : NULL;
            if (rp) {
                char room[80] = "", jm[200];
                sscanf(rp + 11, "%79[^\"]", room);
                snprintf(jm, sizeof jm, "{\"type\":\"joined\",\"room_id\":\"%s\"}", room);
                wsc_send_text(c, jm);
            }
            cc_mutex_lock(&g.mu);
            if (g.ws_in_n < 600) snprintf(g.ws_in[g.ws_in_n++], sizeof g.ws_in[0], "%s", buf);
            cc_mutex_unlock(&g.mu);
        }
    }
}

/* ---------------------------------------------------------------- 事件与快照 */

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char payload[1024];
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

/* 命令 req 的终态事件下标 */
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

/* 当前快照里某会话的行（复制关心的字段）；没有返回 false */
typedef struct {
    bool found;
    size_t idx;
    uint32_t flags;
    bool pinned, muted, marked, lm_sticker;
    int32_t unread, notify;
    int64_t muted_until;
    char name[64], lm_id[64], lm_content[128];
} rowinfo;

static rowinfo row_of(cc_core *c, const char *room) {
    rowinfo ri;
    memset(&ri, 0, sizeof ri);
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_chat *ch = &v->rows[i].chat;
        if (!ch->room_id || strcmp(ch->room_id, room) != 0) continue;
        ri.found = true;
        ri.idx = i;
        ri.flags = v->rows[i].flags;
        ri.pinned = ch->is_pinned;
        ri.muted = ch->is_muted;
        ri.marked = ch->marked_unread;
        ri.unread = ch->unread_count;
        ri.notify = ch->notification_settings;
        ri.muted_until = ch->muted_until_ms;
        snprintf(ri.name, sizeof ri.name, "%s", ch->room_name ? ch->room_name : "");
        if (ch->last_message) {
            snprintf(ri.lm_id, sizeof ri.lm_id, "%s", ch->last_message->id ? ch->last_message->id : "");
            snprintf(ri.lm_content, sizeof ri.lm_content, "%s", ch->last_message->content ? ch->last_message->content : "");
            ri.lm_sticker = ch->last_message->is_sticker;
        }
    }
    cc_chat_list_release(v);
    return ri;
}

typedef struct {
    bool has;
    int source;
    uint32_t flags;
    int32_t error;
    size_t count;
    int64_t validated;
    char folders[2048];
} listinfo;

static listinfo list_of(cc_core *c) {
    listinfo li;
    memset(&li, 0, sizeof li);
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    if (v) {
        li.has = true;
        li.source = v->source;
        li.flags = v->flags;
        li.error = v->error;
        li.count = v->count;
        li.validated = v->validated_at_ms;
        snprintf(li.folders, sizeof li.folders, "%s", v->folders_json ? v->folders_json : "");
    }
    cc_chat_list_release(v);
    return li;
}

/* 分组里 "B" 排在 "A" 前 */
static bool b_before_a(cc_core *c) {
    listinfo li = list_of(c);
    const char *a = strstr(li.folders, "\"A\""), *b = strstr(li.folders, "\"B\"");
    return a && b && b < a;
}

/* ---------------------------------------------------------------- 夹具 */

static char g_dir[1024];

static void fresh(void) {
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "chat-sync-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
}

/* 会话对象；lm_sec < 0 表示没有末条 */
static const char *chat(char *buf, size_t cap, const char *room, const char *name, int unread, bool pinned, const char *lm,
                        int lm_sec) {
    if (lm_sec < 0)
        snprintf(buf, cap,
                 "{\"room_id\":\"%s\",\"name\":\"%s\",\"room_type\":\"group\",\"unread_count\":%d,\"is_pinned\":%s,"
                 "\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":false}",
                 room, name, unread, pinned ? "true" : "false");
    else
        snprintf(buf, cap,
                 "{\"room_id\":\"%s\",\"name\":\"%s\",\"room_type\":\"group\",\"unread_count\":%d,\"is_pinned\":%s,"
                 "\"notification_settings\":0,\"is_muted\":false,\"marked_unread\":false,\"last_message\":{\"id\":\"%s\","
                 "\"content\":\"text-%s\",\"message_type\":\"text\",\"created_at\":\"2026-12-07T10:00:%02dZ\","
                 "\"sender_id\":\"u2\"}}",
                 room, name, unread, pinned ? "true" : "false", lm, lm, lm_sec);
    return buf;
}

static void seed_cache(void) {
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
    if (!db) return;
    char a[512], b[512];
    cc_db_chat_in in[2] = { { "c1", chat(a, sizeof a, "c1", "Cache1", 1, false, "m1", 1) },
                            { "c2", chat(b, sizeof b, "c2", "Cache2", 0, false, "m2", 2) } };
    CHECK_INT(cc_db_chats_replace(db, in, 2, 777, NULL), 0);
    cc_db_close(db);
}

/* 服务端标准数据：r1（置顶、无末条）、r2（末条 10 s）、r3（末条 20 s、2 条未读）；已归档 a1；一个分组 */
static char k_chats[4096], k_archived[1024];
static const char *k_folders =
    "{\"folders\":[{\"id\":\"f1\",\"name\":\"Work\",\"position\":1,\"created_at\":\"2026-12-01T00:00:00Z\","
    "\"updated_at\":\"2026-12-01T00:00:00Z\",\"include_types\":0,\"include_room_ids\":[],\"exclude_flags\":0,"
    "\"exclude_room_ids\":[],\"deleted_at\":null},{\"id\":\"f2\",\"name\":\"Home\",\"position\":0,"
    "\"created_at\":\"2026-12-01T00:00:00Z\",\"updated_at\":\"2026-12-01T00:00:00Z\",\"include_types\":0,"
    "\"include_room_ids\":[],\"exclude_flags\":0,\"exclude_room_ids\":[],\"deleted_at\":null}],"
    "\"server_time\":\"2026-12-07T10:00:00+00:00\",\"max_folders\":20}";
static const char *k_settings =
    "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\",\"content_audit_mode\":\"plaintext\","
    "\"updated_at\":null,\"updated_by\":null},\"group_max_members\":500}";

static void std_routes(int chats_delay) {
    char a[512], b[512], d[512], e[512];
    snprintf(k_chats, sizeof k_chats, "[%s,%s,%s]", chat(a, sizeof a, "r1", "Uno", 0, true, NULL, -1),
             chat(b, sizeof b, "r2", "Dos", 0, false, "m20", 10), chat(d, sizeof d, "r3", "Tres", 2, false, "m30", 20));
    snprintf(k_archived, sizeof k_archived, "[%s]", chat(e, sizeof e, "a1", "Arch", 0, false, "ma", 5));
    s_route("GET", "/chats", 200, chats_delay, k_chats);
    s_route("GET", "/chats/archived", 200, 0, k_archived);
    s_route("GET", "/chat-folders*", 200, 0, k_folders);
    s_route("GET", "/settings/general", 200, 0, k_settings);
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

static bool login(env *E, elog *L) {
    cc_req r = cc_auth_login(E->c, "alice", "pw");
    WAIT(E->c, L, efinal(L, r) >= 0, 5000);
    int i = efinal(L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    return i >= 0 && L->ev[i].kind == CC_EV_DONE;
}

/* 等一次自动同步结束（from 之后的第 k 条 CHATS_SYNCED） */
static int wait_synced(env *E, elog *L, int from, int ms) {
    WAIT(E->c, L, efind(L, CC_EV_CHATS_SYNCED, 0, NULL, from) >= 0, ms);
    return efind(L, CC_EV_CHATS_SYNCED, 0, NULL, from);
}

/* ---------------------------------------------------------------- 用例 */

/* 缓存先显 → 服务端结果写回并重新发布；排序、已归档、分组、设置；本地落盘 */
void test_cs_cache_then_server(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    seed_cache();
    std_routes(400); /* /chats 故意慢：先看到缓存 */
    env E;
    if (!env_up(&E, false)) goto out;
    CHECK(login(&E, &L));
    /* 1. 缓存先显：source CACHE、STALE（+ LOADING），两行来自本地 */
    WAIT(E.c, &L, list_of(E.c).has, 2000);
    listinfo li = list_of(E.c);
    CHECK(li.has);
    CHECK_INT(li.source, CC_VIEW_SRC_CACHE);
    CHECK(li.flags & CC_VIEW_STALE);
    CHECK_INT(li.count, 2);
    CHECK_INT(li.validated, 777);
    CHECK(row_of(E.c, "c1").found && row_of(E.c, "c2").found);
    CHECK(row_of(E.c, "c2").idx < row_of(E.c, "c1").idx); /* 末条更新的在前 */
    /* 2. 服务端结果 */
    int si = wait_synced(&E, &L, 0, 5000);
    CHECK(si >= 0);
    if (si >= 0) {
        CHECK_INT(L.ev[si].code, 0);
        CHECK(strstr(L.ev[si].payload, "\"ok\":true") != NULL);
        CHECK(strstr(L.ev[si].payload, "\"count\":3") != NULL);
        CHECK(strstr(L.ev[si].payload, "\"archived\":1") != NULL);
    }
    WAIT(E.c, &L, list_of(E.c).source == CC_VIEW_SRC_SERVER && !(list_of(E.c).flags & CC_VIEW_LOADING), 2000);
    li = list_of(E.c);
    CHECK_INT(li.source, CC_VIEW_SRC_SERVER);
    CHECK_INT(li.flags & (CC_VIEW_STALE | CC_VIEW_LOADING), 0);
    CHECK_INT(li.error, 0);
    CHECK(li.validated > 777);
    CHECK_INT(li.count, 4);
    CHECK(!row_of(E.c, "c1").found); /* 服务端没有的缓存行去掉 */
    rowinfo r1 = row_of(E.c, "r1"), r2 = row_of(E.c, "r2"), r3 = row_of(E.c, "r3"), a1 = row_of(E.c, "a1");
    CHECK(r1.found && r1.idx == 0); /* 置顶在前 */
    CHECK(r3.found && r3.idx == 1); /* 再按末条时间倒序 */
    CHECK(r2.found && r2.idx == 2);
    CHECK(a1.found && a1.idx == 3 && (a1.flags & CC_CHAT_ROW_ARCHIVED)); /* 已归档在最后 */
    CHECK_INT(r3.unread, 2);
    /* 分组按 position：Home 在前 */
    const char *fh = strstr(li.folders, "\"Home\""), *fw = strstr(li.folders, "\"Work\"");
    CHECK(fh && fw && fh < fw);
    CHECK(strstr(li.folders, "\"supported\":true") != NULL);
    CHECK(strstr(li.folders, "\"max_folders\":20") != NULL);
    /* 设置事件与读取 */
    CHECK(efind(&L, CC_EV_CHAT_SETTINGS, 0, "Chatly", 0) >= 0);
    char sb[1024];
    CHECK(cc_chat_general_settings(E.c, sb, sizeof sb) > 0);
    CHECK(strstr(sb, "\"group_max_members\":500") != NULL);
    CHECK_INT(cc_chat_general_settings(E.c, sb, 8), CC_ERR_TOO_BIG);
    /* 3. 再从缓存加载（cc_chat_list_load_cached）：按已同步的模型发布，不退回旧缓存 */
    cc_req lr = cc_chat_list_load_cached(E.c);
    WAIT(E.c, &L, efinal(&L, lr) >= 0, 3000);
    CHECK(efinal(&L, lr) >= 0 && L.ev[efinal(&L, lr)].kind == CC_EV_DONE);
    CHECK(efinal(&L, lr) >= 0 && strstr(L.ev[efinal(&L, lr)].payload, "\"count\":4") != NULL);
    CHECK_INT(list_of(E.c).source, CC_VIEW_SRC_SERVER);
    env_down(&E);
    E.c = NULL;
    /* 4. 本地落盘：会话表是服务端的未归档三行，分组与设置在 chatlist */
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
    if (db) {
        cc_db_chat *rows = NULL;
        size_t n = 0;
        int64_t v = 0;
        CHECK_INT(cc_db_chats_load(db, &rows, &n, &v), 0);
        CHECK_INT(n, 3);
        CHECK(v > 777);
        cc_db_chats_free(rows, n);
        char *blob = NULL;
        CHECK_INT(cc_db_chatlist_get(db, &blob), 0);
        CHECK(blob && strstr(blob, "\"Work\"") && strstr(blob, "\"since\":\"2026-12-07T10:00:00+00:00\"") &&
              strstr(blob, "group_max_members"));
        free(blob);
        cc_db_close(db);
    }
    return;
out:
    env_down(&E);
}

/* 网络失败保留缓存（error、STALE），恢复后手动同步成功；只拉一次设置失败不影响会话 */
void test_cs_fail_keeps_cache(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    seed_cache();
    std_routes(0);
    s_route("GET", "/chats", 500, 0, "{\"code\":50000,\"message\":\"boom\"}");
    s_route("GET", "/settings/general", 503, 0, "");
    env E;
    if (!env_up(&E, false)) goto out;
    CHECK(login(&E, &L));
    int si = wait_synced(&E, &L, 0, 5000);
    CHECK(si >= 0);
    if (si >= 0) {
        CHECK(strstr(L.ev[si].payload, "\"ok\":false") != NULL);
        CHECK(strstr(L.ev[si].payload, "\"failed\":[\"chats\",\"settings\"]") != NULL);
        CHECK(L.ev[si].code != 0);
    }
    WAIT(E.c, &L, !(list_of(E.c).flags & CC_VIEW_LOADING), 2000);
    listinfo li = list_of(E.c);
    CHECK_INT(li.source, CC_VIEW_SRC_CACHE);
    CHECK(li.flags & CC_VIEW_STALE);
    CHECK_INT(li.error, 50000);
    CHECK_INT(li.count, 3); /* 缓存两行 + 已归档 a1（已归档接口成功） */
    CHECK(row_of(E.c, "c1").found);
    /* 恢复 */
    std_routes(0);
    cc_req sr = cc_chat_list_sync(E.c);
    CHECK(sr != 0);
    WAIT(E.c, &L, efinal(&L, sr) >= 0, 5000);
    CHECK(efinal(&L, sr) >= 0 && L.ev[efinal(&L, sr)].kind == CC_EV_DONE);
    CHECK(efind(&L, CC_EV_CHATS_SYNCED, sr, "\"trigger\":\"manual\"", 0) >= 0);
    WAIT(E.c, &L, list_of(E.c).source == CC_VIEW_SRC_SERVER, 2000);
    li = list_of(E.c);
    CHECK_INT(li.error, 0);
    CHECK_INT(li.flags & CC_VIEW_STALE, 0);
    CHECK(!row_of(E.c, "c1").found && row_of(E.c, "r3").found);
    /* 未登录：同步以失败结束 */
    cc_req lo = cc_auth_logout(E.c);
    WAIT(E.c, &L, efinal(&L, lo) >= 0, 5000);
    CHECK(!list_of(E.c).has);
    cc_req s2 = cc_chat_list_sync(E.c);
    WAIT(E.c, &L, efinal(&L, s2) >= 0, 3000);
    CHECK(efinal(&L, s2) >= 0 && L.ev[efinal(&L, s2)].kind == CC_EV_FAILED);
out:
    env_down(&E);
}

/* 乐观操作：立即生效；成功按响应写回并落盘；失败回滚（rolled_back）；结果不确定的失败重拉 */
void test_cs_ops_optimistic(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(0);
    env E;
    if (!env_up(&E, false)) goto out;
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    WAIT(E.c, &L, row_of(E.c, "r2").found, 2000);
    /* 置顶成功（服务端慢 300 ms：期间快照已是置顶） */
    s_route("POST", "/rooms/r2/pin", 200, 300, "{\"is_pinned\":true,\"pinned_at\":\"2026-12-07T10:01:00Z\"}");
    cc_req p1 = cc_chat_set_pinned(E.c, "r2", true);
    CHECK(p1 != 0);
    WAIT(E.c, &L, row_of(E.c, "r2").pinned, 1000);
    CHECK(row_of(E.c, "r2").pinned);
    CHECK(efinal(&L, p1) < 0); /* 还没完成就已生效 */
    CHECK(row_of(E.c, "r2").idx < row_of(E.c, "r3").idx); /* 置顶后排到 r3 前 */
    WAIT(E.c, &L, efinal(&L, p1) >= 0, 3000);
    CHECK(efinal(&L, p1) >= 0 && L.ev[efinal(&L, p1)].kind == CC_EV_DONE);
    CHECK(efinal(&L, p1) >= 0 && strstr(L.ev[efinal(&L, p1)].payload, "\"op\":\"pin\""));
    CHECK(row_of(E.c, "r2").pinned);
    /* 静音（带时长）：请求体、响应写回 */
    s_route("POST", "/rooms/r3/notification-settings", 200, 0,
            "{\"notification_settings\":2,\"muted_until\":\"2026-12-08T10:00:00Z\"}");
    cc_req n1 = cc_chat_set_notify(E.c, "r3", CC_NOTIFY_MUTED, 3600);
    WAIT(E.c, &L, efinal(&L, n1) >= 0, 3000);
    char body[256];
    s_last_body("POST", "/rooms/r3/notification-settings", body, sizeof body);
    CHECK(strstr(body, "\"notification_settings\":2") && strstr(body, "\"mute_duration_seconds\":3600"));
    WAIT(E.c, &L, row_of(E.c, "r3").muted, 1000);
    rowinfo r3 = row_of(E.c, "r3");
    CHECK(r3.muted && r3.notify == CC_NOTIFY_MUTED);
    CHECK(r3.muted_until > 0); /* 按响应写回 muted_until */
    /* 失败回滚：标未读 403（确定的失败，不重拉） */
    s_route("PUT", "/rooms/r2/marked-unread", 403, 200, "{\"code\":40301,\"message\":\"no\"}");
    int gets = s_count("GET", "/chats");
    cc_req u1 = cc_chat_set_marked_unread(E.c, "r2", true);
    WAIT(E.c, &L, row_of(E.c, "r2").marked, 1000);
    CHECK(row_of(E.c, "r2").marked); /* 乐观 */
    WAIT(E.c, &L, efinal(&L, u1) >= 0, 3000);
    int fi = efinal(&L, u1);
    CHECK(fi >= 0 && L.ev[fi].kind == CC_EV_FAILED && L.ev[fi].code == 40301);
    CHECK(fi >= 0 && strstr(L.ev[fi].payload, "\"rolled_back\":true") && strstr(L.ev[fi].payload, "\"op\":\"marked_unread\""));
    WAIT(E.c, &L, !row_of(E.c, "r2").marked, 1000);
    CHECK(!row_of(E.c, "r2").marked); /* 回滚 */
    cc_sleep_ms(100);
    pump(E.c, &L);
    CHECK_INT(s_count("GET", "/chats"), gets);
    /* 结果不确定（5xx）：回滚并重拉一次；重拉以服务端为准（服务端此时已是 r2 置顶、r3 静音） */
    s_route("DELETE", "/rooms/r1/pin", 502, 0, "");
    {
        char a[512], b[512], d[512], tmp[4096];
        snprintf(tmp, sizeof tmp, "[%s,%s,%s]", chat(a, sizeof a, "r1", "Uno", 0, true, NULL, -1),
                 chat(b, sizeof b, "r2", "Dos", 0, true, "m20", 10), chat(d, sizeof d, "r3", "Tres", 2, false, "m30", 20));
        /* r3 改成静音（chat() 生成的固定片段） */
        char *p3 = strstr(tmp, "\"room_id\":\"r3\"");
        char *ns = p3 ? strstr(p3, "\"notification_settings\":0,\"is_muted\":false") : NULL;
        if (ns) memcpy(ns, "\"notification_settings\":2,\"is_muted\":true,", strlen("\"notification_settings\":2,\"is_muted\":true,"));
        s_route("GET", "/chats", 200, 0, tmp);
    }
    int synced_before = L.n;
    cc_req p2 = cc_chat_set_pinned(E.c, "r1", false);
    WAIT(E.c, &L, efinal(&L, p2) >= 0 && efind(&L, CC_EV_CHATS_SYNCED, 0, NULL, synced_before) >= 0, 3000);
    CHECK(efinal(&L, p2) >= 0 && L.ev[efinal(&L, p2)].kind == CC_EV_FAILED);
    CHECK(s_count("GET", "/chats") > gets);
    WAIT(E.c, &L, row_of(E.c, "r1").pinned, 1000);
    CHECK(row_of(E.c, "r1").pinned);
    /* 归档成功：会话表里去掉这一行（已归档只在内存） */
    s_route("DELETE", "/chats/r1", 200, 0, "{\"success\":true,\"archived_at\":\"2026-12-07T12:00:00Z\"}");
    cc_req ar = cc_chat_set_archived(E.c, "r1", true);
    WAIT(E.c, &L, efinal(&L, ar) >= 0, 3000);
    CHECK(efinal(&L, ar) >= 0 && L.ev[efinal(&L, ar)].kind == CC_EV_DONE);
    CHECK(row_of(E.c, "r1").flags & CC_CHAT_ROW_ARCHIVED);
    CHECK_INT(cc_chat_set_pinned(E.c, "", true), 0);
    CHECK_INT(cc_chat_set_pinned(E.c, NULL, true), 0);
    CHECK_INT(cc_chat_set_notify(E.c, "r1", 3, 0), 0);
    CHECK_INT(cc_chat_set_notify(E.c, "r1", CC_NOTIFY_MUTED, -1), 0);
    env_down(&E);
    E.c = NULL;
    /* 置顶、静音已写回会话表 */
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
    if (db) {
        cc_db_chat *rows = NULL;
        size_t n = 0;
        CHECK_INT(cc_db_chats_load(db, &rows, &n, NULL), 0);
        bool r2p = false, r3m = false, r1 = false;
        for (size_t i = 0; i < n; i++) {
            if (strcmp(rows[i].room_id, "r1") == 0) r1 = true;
            if (strcmp(rows[i].room_id, "r2") == 0) r2p = strstr(rows[i].json, "\"is_pinned\":true") != NULL;
            if (strcmp(rows[i].room_id, "r3") == 0) r3m = strstr(rows[i].json, "\"is_muted\":true") != NULL;
        }
        CHECK(r2p);
        CHECK(r3m);
        CHECK(!r1);
        cc_db_chats_free(rows, n);
        cc_db_close(db);
    }
    return;
out:
    env_down(&E);
}

/* 同一属性在执行前又改了：旧的不发请求（superseded）；排队中被 cc_cancel 的撤掉乐观结果；乐观结果叠在后续同步之上 */
void test_cs_ops_superseded_cancel(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(0);
    env E;
    if (!env_up(&E, false)) goto out;
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    WAIT(E.c, &L, row_of(E.c, "r2").found, 2000);
    /* 后台线程先被一次慢同步占住 */
    std_routes(600);
    s_route("DELETE", "/rooms/r2/pin", 200, 0, "{\"is_pinned\":false,\"pinned_at\":null}");
    s_route("POST", "/rooms/r2/pin", 200, 0, "{\"is_pinned\":true}");
    s_route("PUT", "/rooms/r3/marked-unread", 200, 0, "{\"room_id\":\"r3\",\"marked_unread\":true}");
    cc_req busy = cc_chat_list_sync(E.c);
    cc_sleep_ms(50);
    cc_req a = cc_chat_set_pinned(E.c, "r2", true);
    cc_req b = cc_chat_set_pinned(E.c, "r2", false);
    cc_req u = cc_chat_set_marked_unread(E.c, "r3", true);
    WAIT(E.c, &L, row_of(E.c, "r3").marked, 500);
    CHECK(row_of(E.c, "r3").marked);
    CHECK(!row_of(E.c, "r2").pinned); /* 最后一次是取消置顶 */
    CHECK(cc_cancel(E.c, u)); /* 还在排队：移出并撤掉乐观结果 */
    WAIT(E.c, &L, !row_of(E.c, "r3").marked, 1000);
    CHECK(!row_of(E.c, "r3").marked);
    WAIT(E.c, &L, efinal(&L, a) >= 0 && efinal(&L, b) >= 0 && efinal(&L, busy) >= 0, 5000);
    CHECK(efinal(&L, a) >= 0 && L.ev[efinal(&L, a)].kind == CC_EV_DONE &&
          strstr(L.ev[efinal(&L, a)].payload, "\"superseded\":true"));
    CHECK(efinal(&L, b) >= 0 && L.ev[efinal(&L, b)].kind == CC_EV_DONE &&
          strstr(L.ev[efinal(&L, b)].payload, "\"superseded\":false"));
    CHECK_INT(s_count("POST", "/rooms/r2/pin"), 0); /* 被取代的那次没发 */
    CHECK_INT(s_count("DELETE", "/rooms/r2/pin"), 1);
    CHECK_INT(s_count("PUT", "/rooms/r3/marked-unread"), 0);
    CHECK(efinal(&L, u) >= 0 && L.ev[efinal(&L, u)].kind == CC_EV_FAILED);
    /* 覆盖层在同步结果之上：慢同步期间提交的置顶，在同步返回（服务端仍是未置顶）后依然显示为置顶，直到操作完成 */
    s_route("POST", "/rooms/r3/pin", 200, 400, "{\"is_pinned\":true}");
    cc_req busy2 = cc_chat_list_sync(E.c);
    cc_sleep_ms(30);
    cc_req p = cc_chat_set_pinned(E.c, "r3", true);
    WAIT(E.c, &L, efinal(&L, busy2) >= 0, 3000);
    cc_sleep_ms(50);
    pump(E.c, &L);
    CHECK(row_of(E.c, "r3").pinned); /* 同步结果（未置顶）没有盖掉进行中的操作 */
    WAIT(E.c, &L, efinal(&L, p) >= 0, 3000);
    CHECK(row_of(E.c, "r3").pinned);
out:
    env_down(&E);
}

/* 退出作废：慢同步期间退出，结果不发布；退出后执行的操作不替新会话发请求；换账号后看不到上一账号的列表 */
void test_cs_logout_invalidates(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(0);
    env E;
    if (!env_up(&E, false)) goto out;
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    WAIT(E.c, &L, row_of(E.c, "r1").found, 2000);
    /* 后台线程被慢同步占住；排队：退出 → 置顶 → 以 u9 登录 */
    std_routes(500);
    s_route("POST", "/rooms/r1/pin", 200, 0, "{\"is_pinned\":true}");
    cc_req busy = cc_chat_list_sync(E.c);
    cc_sleep_ms(50);
    cc_req lo = cc_auth_logout(E.c);
    cc_req op = cc_chat_set_archived(E.c, "r2", true);
    WAIT(E.c, &L, row_of(E.c, "r2").flags & CC_CHAT_ROW_ARCHIVED, 500); /* 乐观 */
    cc_mutex_lock(&g.mu);
    g.uid = "u9";
    cc_mutex_unlock(&g.mu);
    std_routes(0);
    s_route("GET", "/chats", 200, 0, "[{\"room_id\":\"z1\",\"name\":\"Nuevo\",\"room_type\":\"group\",\"unread_count\":0}]");
    cc_req li2 = cc_auth_login(E.c, "bob", "pw");
    /* 提交时仍是上一会话（退出还在排队），执行时已是新会话：同样作废 */
    cc_req op2 = cc_chat_set_pinned(E.c, "r1", true);
    WAIT(E.c, &L, efinal(&L, li2) >= 0 && efinal(&L, op) >= 0 && efinal(&L, op2) >= 0, 5000);
    int oi2 = efinal(&L, op2);
    CHECK(oi2 >= 0 && L.ev[oi2].kind == CC_EV_FAILED && strstr(L.ev[oi2].payload, "\"kind\":\"cancelled\""));
    CHECK_INT(s_count("POST", "/rooms/r1/pin"), 0);
    CHECK(efinal(&L, busy) >= 0);
    CHECK(efinal(&L, lo) >= 0 && L.ev[efinal(&L, lo)].kind == CC_EV_DONE);
    int oi = efinal(&L, op);
    CHECK(oi >= 0 && L.ev[oi].kind == CC_EV_FAILED && strstr(L.ev[oi].payload, "\"kind\":\"cancelled\""));
    CHECK_INT(s_count("DELETE", "/chats/r2"), 0); /* 没替新账号发请求 */
    WAIT(E.c, &L, row_of(E.c, "z1").found, 5000);
    CHECK(row_of(E.c, "z1").found);
    CHECK(!row_of(E.c, "r1").found && !row_of(E.c, "r2").found); /* 上一账号的数据没有回来 */
    cc_sleep_ms(150);
    pump(E.c, &L);
    CHECK(!row_of(E.c, "r1").found);
out:
    env_down(&E);
}

/* 022 T050：新消息的附件自动下载：按 媒体类型 × 群聊 与大小上限；自己发的、重复的不下；落在账号目录 dl-cache，
 * cc_auto_download_path 能找到，清理缓存后消失 */
static void ad_push(const char *id, const char *sender, const char *type, int64_t size, int sec) {
    char m[900];
    snprintf(m, sizeof m,
             "{\"type\":\"message\",\"id\":\"%s\",\"message_id\":\"%s\",\"room_id\":\"r2\",\"sender_id\":\"%s\","
             "\"content\":\"\",\"message_type\":\"%s\",\"timestamp\":\"2026-12-07T10:02:%02dZ\",\"room_seq\":%d,"
             "\"parts\":[{\"part_type\":\"%s\",\"position\":0,\"attachment\":{\"key\":\"att/%s\",\"name\":\"%s.bin\","
             "\"size\":%lld}}]}",
             id, id, sender, type, sec, 20 + sec, type, id, id, (long long)size);
    s_push(m);
}

void test_cs_auto_download(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    testsrv_blob_reset();
    static uint8_t blob[100];
    memset(blob, 'z', sizeof blob);
    testsrv_blob = blob;
    testsrv_blob_len = sizeof blob;
    std_routes(0);
    env E;
    int bp = 0;
    testsrv *blobsrv = NULL;
    if (!env_up(&E, true)) goto out;
    blobsrv = testsrv_start(SRV_BLOB, &bp);
    CHECK(blobsrv != NULL);
    char url[200];
    snprintf(url, sizeof url, "{\"download_url\":\"http://127.0.0.1:%d/blob?sig=1\"}", bp);
    s_route("GET", "/rooms/r2/messages/attachments/download*", 200, 0, url);
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, s_ws_in("\"type\":\"join\"") >= 4, 5000);
    CHECK(wait_synced(&E, &L, efind(&L, CC_EV_CHATS_SYNCED, 0, NULL, 0) + 1, 5000) >= 0);
    /* 判断函数：默认群聊图片、语音开，视频、文件关；上限 20 MB；大小未知不自动下 */
    CHECK(cc_auto_download_should(E.c, CC_AD_IMAGE, true, 100));
    CHECK(cc_auto_download_should(E.c, CC_AD_VIDEO, false, 100));
    CHECK(!cc_auto_download_should(E.c, CC_AD_VIDEO, true, 100));
    CHECK(!cc_auto_download_should(E.c, CC_AD_FILE, true, 100));
    CHECK(!cc_auto_download_should(E.c, CC_AD_IMAGE, true, 21u * 1024 * 1024));
    CHECK(!cc_auto_download_should(E.c, CC_AD_IMAGE, true, 0));
    CHECK(!cc_auto_download_should(E.c, 9, true, 100));
    /* 1. 群聊图片：自动下载 */
    ad_push("p1", "u2", "image", 100, 1);
    char path[1200];
    uint64_t end = cc_now_ms() + 5000;
    while (!cc_auto_download_path(E.c, "r2", "att/p1", "p1.bin", path, sizeof path) && cc_now_ms() < end) {
        pump(E.c, &L);
        cc_sleep_ms(5);
    }
    CHECK(cc_auto_download_path(E.c, "r2", "att/p1", "p1.bin", path, sizeof path));
    CHECK(strstr(path, "dl-cache") != NULL && strstr(path, "files") != NULL);
    uint64_t sz = 0;
    CHECK(cc_path_stat(path, &sz, NULL) == 0 && sz == 100);
    CHECK_INT(s_count("GET", "/rooms/r2/messages/attachments/download"), 1);
    /* 2. 群聊视频（默认关）、超限的图片、自己发的图片、重复的图片：都不下 */
    ad_push("v1", "u2", "video", 100, 2);
    ad_push("p2", "u2", "image", 30 * 1024 * 1024, 3);
    ad_push("p3", "u1", "image", 100, 4);
    ad_push("p1", "u2", "image", 100, 1);
    WAIT(E.c, &L, strcmp(row_of(E.c, "r2").lm_id, "p3") == 0, 3000);
    cc_sleep_ms(300);
    pump(E.c, &L);
    CHECK_INT(s_count("GET", "/rooms/r2/messages/attachments/download"), 1);
    CHECK(!cc_auto_download_path(E.c, "r2", "att/v1", "v1.bin", path, sizeof path));
    /* 3. 打开群聊视频后：语音视频类别 */
    cc_app_prefs p;
    cc_prefs_get(E.c, &p);
    p.auto_dl[CC_AD_VIDEO][1] = true;
    CHECK_INT(cc_prefs_set(E.c, &p), 0);
    ad_push("v2", "u2", "video", 100, 5);
    end = cc_now_ms() + 5000;
    while (!cc_auto_download_path(E.c, "r2", "att/v2", "v2.bin", path, sizeof path) && cc_now_ms() < end) {
        pump(E.c, &L);
        cc_sleep_ms(5);
    }
    CHECK(strstr(path, "media") != NULL);
    cc_req st = cc_cache_stats(E.c);
    WAIT(E.c, &L, efinal(&L, st) >= 0, 5000);
    int si = efinal(&L, st);
    CHECK(si >= 0 && L.ev[si].kind == CC_EV_DONE && strstr(L.ev[si].payload, "\"downloads\":100,\"media\":100") != NULL);
    /* 4. 清理“下载”：图片没了，视频还在 */
    cc_req cl = cc_cache_clear(E.c, CC_CACHE_DOWNLOADS);
    WAIT(E.c, &L, efinal(&L, cl) >= 0, 5000);
    CHECK(!cc_auto_download_path(E.c, "r2", "att/p1", "p1.bin", path, sizeof path));
    CHECK(cc_auto_download_path(E.c, "r2", "att/v2", "v2.bin", path, sizeof path));
out:
    if (blobsrv) testsrv_stop(blobsrv, NULL);
    env_down(&E);
}

/* 022 T050：打开会话时补下载（cc_auto_download_room）：偏好矩阵与大小上限、跳过已缓存与自己发的、同一会话不重复排队、
 * 命令排队时取消、后台下载同时最多 CC_AT_BG_MAX 个、cc_auto_download_cancel_room 取消排队与进行中的 */
static char *ad_msg(char *buf, size_t cap, const char *id, const char *sender, const char *type, int64_t size, int sec) {
    snprintf(buf, cap,
             "{\"id\":\"%s\",\"room_id\":\"r2\",\"sender_id\":\"%s\",\"content\":\"\",\"message_type\":\"%s\","
             "\"created_at\":\"2026-12-07T10:02:%02dZ\",\"room_seq\":%d,\"parts\":[{\"part_type\":\"%s\",\"position\":0,"
             "\"attachment\":{\"key\":\"att/%s\",\"name\":\"%s.bin\",\"size\":%lld}}]}",
             id, sender, type, sec, 20 + sec, type, id, id, (long long)size);
    return buf;
}

static int ad_done_queued(const elog *L, cc_req req) {
    int i = efinal(L, req);
    if (i < 0 || L->ev[i].kind != CC_EV_DONE) return -1;
    const char *q = strstr(L->ev[i].payload, "\"queued\":");
    return q ? atoi(q + 9) : -1;
}

void test_cs_auto_download_room(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    testsrv_blob_reset();
    static uint8_t blob[100];
    memset(blob, 'z', sizeof blob);
    testsrv_blob = blob;
    testsrv_blob_len = sizeof blob;
    std_routes(0);
    env E;
    int bp = 0;
    testsrv *blobsrv = NULL;
    if (!env_up(&E, true)) goto out;
    blobsrv = testsrv_start(SRV_BLOB, &bp);
    CHECK(blobsrv != NULL);
    char url[200], b1[500], b2[500], b3[500], b4[500], b5[500], b6[500], list[3200];
    snprintf(url, sizeof url, "{\"download_url\":\"http://127.0.0.1:%d/blob?sig=1\"}", bp);
    s_route("GET", "/rooms/r2/messages/attachments/download*", 200, 0, url);
    /* r2 的历史：图片 a1、a2、超限图片 big、自己发的图片 me、群聊默认关闭的视频 vd、文件 fl */
    snprintf(list, sizeof list, "[%s,%s,%s,%s,%s,%s]", ad_msg(b1, sizeof b1, "a1", "u2", "image", 100, 1),
             ad_msg(b2, sizeof b2, "a2", "u2", "image", 100, 2), ad_msg(b3, sizeof b3, "big", "u2", "image", 30 * 1024 * 1024, 3),
             ad_msg(b4, sizeof b4, "me", "u1", "image", 100, 4), ad_msg(b5, sizeof b5, "vd", "u2", "video", 100, 5),
             ad_msg(b6, sizeof b6, "fl", "u2", "file", 100, 6));
    s_route("GET", "/rooms/r2/messages*", 200, 0, list);
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    CHECK(cc_auto_download_room(E.c, "", true) == 0 && cc_auto_download_room(NULL, "r2", true) == 0);
    cc_req to = cc_timeline_open(E.c, "r2");
    CHECK(to != 0);
    const cc_timeline_view *tv = NULL;
    uint64_t end = cc_now_ms() + 5000;
    while (cc_now_ms() < end) {
        pump(E.c, &L);
        tv = cc_timeline_acquire(E.c, "r2");
        if (tv && tv->count >= 6) break;
        cc_timeline_release(tv);
        tv = NULL;
        cc_sleep_ms(10);
    }
    CHECK(tv != NULL);
    cc_timeline_release(tv);
    char path[1200];
    /* 1. 同一会话重复触发：命令排在慢同步后面时，第二次返回同一个请求号 */
    std_routes(400);
    cc_req busy = cc_chat_list_sync(E.c);
    cc_sleep_ms(60);
    cc_req r1 = cc_auto_download_room(E.c, "r2", true);
    CHECK(r1 != 0);
    cc_req r1b = cc_auto_download_room(E.c, "r2", true);
    CHECK(r1b == r1);
    WAIT(E.c, &L, efinal(&L, r1) >= 0 && efinal(&L, busy) >= 0, 5000);
    CHECK_INT(ad_done_queued(&L, r1), 2); /* a1、a2；超限、自己发的、视频、文件不排 */
    end = cc_now_ms() + 5000;
    while ((!cc_auto_download_path(E.c, "r2", "att/a1", "a1.bin", path, sizeof path) ||
            !cc_auto_download_path(E.c, "r2", "att/a2", "a2.bin", path, sizeof path)) && cc_now_ms() < end) {
        pump(E.c, &L);
        cc_sleep_ms(5);
    }
    CHECK(cc_auto_download_path(E.c, "r2", "att/a1", "a1.bin", path, sizeof path));
    CHECK(strstr(path, "dl-cache") != NULL);
    CHECK_INT(s_count("GET", "/rooms/r2/messages/attachments/download"), 2);
    CHECK(!cc_auto_download_path(E.c, "r2", "att/big", "big.bin", path, sizeof path));
    CHECK(!cc_auto_download_path(E.c, "r2", "att/me", "me.bin", path, sizeof path));
    CHECK(!cc_auto_download_path(E.c, "r2", "att/vd", "vd.bin", path, sizeof path));
    /* 2. 已缓存：再来一次什么都不排；一次触发结束后可以再触发 */
    cc_req r2 = cc_auto_download_room(E.c, "r2", true);
    CHECK(r2 != 0 && r2 != r1);
    WAIT(E.c, &L, efinal(&L, r2) >= 0, 5000);
    CHECK_INT(ad_done_queued(&L, r2), 0);
    CHECK_INT(s_count("GET", "/rooms/r2/messages/attachments/download"), 2);
    /* 3. 偏好：群聊图片关闭 → 不排；打开视频与文件后，视频、文件被排（清掉“下载”缓存后图片也重新下） */
    cc_app_prefs p;
    cc_prefs_get(E.c, &p);
    p.auto_dl[CC_AD_IMAGE][1] = false;
    CHECK_INT(cc_prefs_set(E.c, &p), 0);
    cc_req cl = cc_cache_clear(E.c, CC_CACHE_DOWNLOADS);
    WAIT(E.c, &L, efinal(&L, cl) >= 0, 5000);
    cc_req r3 = cc_auto_download_room(E.c, "r2", true);
    WAIT(E.c, &L, efinal(&L, r3) >= 0, 5000);
    CHECK_INT(ad_done_queued(&L, r3), 0); /* 图片关、视频关、文件关 */
    cc_prefs_get(E.c, &p);
    p.auto_dl[CC_AD_VIDEO][1] = true;
    p.auto_dl[CC_AD_FILE][1] = true;
    CHECK_INT(cc_prefs_set(E.c, &p), 0);
    cc_req r4 = cc_auto_download_room(E.c, "r2", true);
    WAIT(E.c, &L, efinal(&L, r4) >= 0, 5000);
    CHECK_INT(ad_done_queued(&L, r4), 2); /* vd、fl */
    end = cc_now_ms() + 5000;
    while ((!cc_auto_download_path(E.c, "r2", "att/vd", "vd.bin", path, sizeof path) ||
            !cc_auto_download_path(E.c, "r2", "att/fl", "fl.bin", path, sizeof path)) && cc_now_ms() < end) {
        pump(E.c, &L);
        cc_sleep_ms(5);
    }
    CHECK(cc_auto_download_path(E.c, "r2", "att/vd", "vd.bin", path, sizeof path));
    CHECK(cc_auto_download_path(E.c, "r2", "att/fl", "fl.bin", path, sizeof path));
    /* 4. 命令排队时取消：不排任何下载 */
    cl = cc_cache_clear(E.c, CC_CACHE_ALL);
    WAIT(E.c, &L, efinal(&L, cl) >= 0, 5000);
    cc_prefs_get(E.c, &p);
    p.auto_dl[CC_AD_IMAGE][1] = true;
    CHECK_INT(cc_prefs_set(E.c, &p), 0);
    int before = s_count("GET", "/rooms/r2/messages/attachments/download");
    busy = cc_chat_list_sync(E.c);
    cc_sleep_ms(60);
    cc_req r5 = cc_auto_download_room(E.c, "r2", true);
    CHECK(r5 != 0 && cc_cancel(E.c, r5));
    WAIT(E.c, &L, efinal(&L, r5) >= 0 && efinal(&L, busy) >= 0, 5000);
    CHECK(L.ev[efinal(&L, r5)].kind == CC_EV_FAILED);
    CHECK_INT(s_count("GET", "/rooms/r2/messages/attachments/download"), before);
    /* 5. 并发上限与取消：换取下载地址很慢（700 ms）时，4 个附件（图片 a1、a2 + 视频 vd + 文件 fl）只同时开始 CC_AT_BG_MAX 个；
     *    cc_auto_download_cancel_room 取消排队与进行中的，排队的不再请求地址 */
    s_route("GET", "/rooms/r2/messages/attachments/download*", 200, 700, url);
    p.auto_dl[CC_AD_IMAGE][1] = true;
    CHECK_INT(cc_prefs_set(E.c, &p), 0);
    cc_req r6 = cc_auto_download_room(E.c, "r2", true);
    WAIT(E.c, &L, efinal(&L, r6) >= 0, 5000);
    CHECK_INT(ad_done_queued(&L, r6), 4);
    cc_sleep_ms(250);
    CHECK_INT(s_count("GET", "/rooms/r2/messages/attachments/download"), before + 2); /* 只有 2 个在换地址 */
    CHECK_INT(cc_auto_download_cancel_room(E.c, "r2"), 4);
    CHECK_INT(cc_auto_download_cancel_room(E.c, "nope"), 0);
    cc_sleep_ms(1200);
    pump(E.c, &L);
    CHECK_INT(s_count("GET", "/rooms/r2/messages/attachments/download"), before + 2); /* 排队的被取消后没有再请求 */
    CHECK(!cc_auto_download_path(E.c, "r2", "att/a1", "a1.bin", path, sizeof path));
    CHECK(!cc_auto_download_path(E.c, "r2", "att/fl", "fl.bin", path, sizeof path));
    /* 6. 取消后立刻重进会话：已取消、还没出队的条目不算“已在下载”，补下载要把它们重新排上（M2） */
    cc_req r7 = cc_auto_download_room(E.c, "r2", true);
    WAIT(E.c, &L, efinal(&L, r7) >= 0, 5000);
    CHECK_INT(ad_done_queued(&L, r7), 4);
    CHECK_INT(cc_auto_download_cancel_room(E.c, "r2"), 4);
    /* 7. 清理缓存先取消后台下载（M1）：换地址很慢时排了 4 个（2 个进行中），清理“下载”后排队的不再开始 */
    int b7 = s_count("GET", "/rooms/r2/messages/attachments/download");
    cc_req r8 = cc_auto_download_room(E.c, "r2", true);
    WAIT(E.c, &L, efinal(&L, r8) >= 0, 5000);
    CHECK_INT(ad_done_queued(&L, r8), 4);
    cc_sleep_ms(250);
    cl = cc_cache_clear(E.c, CC_CACHE_DOWNLOADS);
    WAIT(E.c, &L, efinal(&L, cl) >= 0, 5000);
    cc_sleep_ms(1200);
    pump(E.c, &L);
    CHECK_INT(s_count("GET", "/rooms/r2/messages/attachments/download"), b7 + 2);
    /* 8. 排队期间下载目录被整个删掉：开始时补建，4 个都落盘（M1） */
    s_route("GET", "/rooms/r2/messages/attachments/download*", 200, 0, url);
    cc_req r10 = cc_auto_download_room(E.c, "r2", true);
    WAIT(E.c, &L, efinal(&L, r10) >= 0, 5000);
    end = cc_now_ms() + 5000;
    while (!cc_auto_download_path(E.c, "r2", "att/fl", "fl.bin", path, sizeof path) && cc_now_ms() < end) {
        pump(E.c, &L);
        cc_sleep_ms(5);
    }
    CHECK(cc_auto_download_path(E.c, "r2", "att/fl", "fl.bin", path, sizeof path));
    char *dc = strstr(path, "dl-cache");
    CHECK(dc != NULL);
    if (dc) {
        char root[1200];
        snprintf(root, sizeof root, "%.*s", (int)(dc - path) + 8, path);
        cl = cc_cache_clear(E.c, CC_CACHE_ALL);
        WAIT(E.c, &L, efinal(&L, cl) >= 0, 5000);
        s_route("GET", "/rooms/r2/messages/attachments/download*", 200, 400, url);
        cc_req r11 = cc_auto_download_room(E.c, "r2", true);
        WAIT(E.c, &L, efinal(&L, r11) >= 0, 5000);
        CHECK_INT(ad_done_queued(&L, r11), 4);
        cc_path_remove_tree(root); /* 排队与换地址期间，整个 dl-cache 被删 */
        end = cc_now_ms() + 8000;
        while ((!cc_auto_download_path(E.c, "r2", "att/a1", "a1.bin", path, sizeof path) ||
                !cc_auto_download_path(E.c, "r2", "att/a2", "a2.bin", path, sizeof path) ||
                !cc_auto_download_path(E.c, "r2", "att/vd", "vd.bin", path, sizeof path) ||
                !cc_auto_download_path(E.c, "r2", "att/fl", "fl.bin", path, sizeof path)) && cc_now_ms() < end) {
            pump(E.c, &L);
            cc_sleep_ms(10);
        }
        CHECK(cc_auto_download_path(E.c, "r2", "att/a1", "a1.bin", path, sizeof path));
        CHECK(cc_auto_download_path(E.c, "r2", "att/fl", "fl.bin", path, sizeof path));
    }
    /* 9. 后台下载失败的 CC_EV_FAILED 带 "bg":true，界面据此不对用户没发起的下载提示（L8） */
    cl = cc_cache_clear(E.c, CC_CACHE_ALL);
    WAIT(E.c, &L, efinal(&L, cl) >= 0, 5000);
    s_route("GET", "/rooms/r2/messages/attachments/download*", 500, 0, "{\"error\":\"boom\"}");
    int from9 = L.n;
    cc_req r12 = cc_auto_download_room(E.c, "r2", true);
    WAIT(E.c, &L, efinal(&L, r12) >= 0, 5000);
    WAIT(E.c, &L, efind(&L, CC_EV_FAILED, 0, "\"bg\":true", from9) >= 0, 5000);
    CHECK(efind(&L, CC_EV_FAILED, 0, "\"bg\":true", from9) >= 0);
    CHECK(efind(&L, CC_EV_FAILED, 0, "\"bg\":false", from9) < 0);
out:
    if (blobsrv) testsrv_stop(blobsrv, NULL);
    env_down(&E);
}

/* 自动下载的目标路径超过 CC_AT_DEST_MAX：不排、记日志，计入 skipped（L8）。数据目录嵌套到约 900 字节，使目标路径超过 1000 */
void test_cs_auto_download_long_path(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    char top[1024], deep[1024];
    snprintf(top, sizeof top, "%s", g_dir);
    size_t n = strlen(top);
    snprintf(deep, sizeof deep, "%s", top);
    /* 数据目录长度定为 DEEP_TARGET 字节：账号目录 + dl-cache/…/<32 位哈希>/文件名 要稳定超过 CC_AT_DEST_MAX（1000），同时账号库文件
     * 路径仍低于常见系统上限（1024）。原先按 150 字节一段补到 ≥880，落点随测试目录前缀长度在 880–1030 之间浮动：前缀较短
     * （例如并行分片目录 test-shards/core-k）时总长不到 1000，路径并不超限，核心照常排下载，用例误报失败 */
    enum { DEEP_TARGET = 960 };
    if (n + 2 > (size_t)DEEP_TARGET) {
        fprintf(stderr, "  （测试目录前缀已有 %zu 字节，凑不出目标长度：跳过）\n", n);
        return;
    }
    while (n < (size_t)DEEP_TARGET) {
        size_t seg = (size_t)DEEP_TARGET - n - 1; /* 分隔符占 1 字节 */
        if (seg > 150) seg = 150;
        snprintf(deep + n, sizeof deep - n, SEP "%.*s", (int)seg,
                 "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
        n = strlen(deep);
    }
    if (cc_path_mkdirs(deep) != 0) {
        fprintf(stderr, "  （本平台建不了这么长的路径：跳过）\n");
        return;
    }
    snprintf(g_dir, sizeof g_dir, "%s", deep);
    testsrv_blob_reset();
    static uint8_t blob[100];
    memset(blob, 'z', sizeof blob);
    testsrv_blob = blob;
    testsrv_blob_len = sizeof blob;
    std_routes(0);
    env E;
    int bp = 0;
    testsrv *blobsrv = NULL;
    if (!env_up(&E, true)) goto out;
    blobsrv = testsrv_start(SRV_BLOB, &bp);
    char url[200], b1[500], list[800];
    snprintf(url, sizeof url, "{\"download_url\":\"http://127.0.0.1:%d/blob?sig=1\"}", bp);
    s_route("GET", "/rooms/r2/messages/attachments/download*", 200, 0, url);
    snprintf(list, sizeof list, "[%s]", ad_msg(b1, sizeof b1, "a1", "u2", "image", 100, 1));
    s_route("GET", "/rooms/r2/messages*", 200, 0, list);
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    CHECK(cc_timeline_open(E.c, "r2") != 0);
    const cc_timeline_view *tv = NULL;
    uint64_t end = cc_now_ms() + 5000;
    while (cc_now_ms() < end) {
        pump(E.c, &L);
        tv = cc_timeline_acquire(E.c, "r2");
        if (tv && tv->count >= 1) break;
        cc_timeline_release(tv);
        tv = NULL;
        cc_sleep_ms(10);
    }
    CHECK(tv != NULL);
    cc_timeline_release(tv);
    cc_req r = cc_auto_download_room(E.c, "r2", true);
    WAIT(E.c, &L, efinal(&L, r) >= 0, 5000);
    CHECK_INT(ad_done_queued(&L, r), 0); /* 路径超限：不排 */
    CHECK_INT(s_count("GET", "/rooms/r2/messages/attachments/download"), 0);
out:
    if (blobsrv) testsrv_stop(blobsrv, NULL);
    env_down(&E);
    cc_path_remove_tree(top);
}

/* WS：join 订阅；新消息（未读、置顶外按时间排、去重、乱序）、已读、编辑、清空、改群名、解散、退群、标未读、
 * 分组推送（合并、删除、迟到的旧变化）、未知会话与好友事件触发重拉；断线标 STALE，重连后重拉并重新 join */
void test_cs_ws_events(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(0);
    env E;
    if (!env_up(&E, true)) goto out;
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    CHECK_INT(cc_ws_start(E.c), 0);
    /* 就绪后：重拉一次并 join 全部会话 */
    WAIT(E.c, &L, s_ws_in("\"type\":\"join\"") >= 4, 5000);
    CHECK(s_ws_in("\"room_id\":\"r1\"") >= 1 && s_ws_in("\"room_id\":\"a1\"") >= 1);
    CHECK(wait_synced(&E, &L, efind(&L, CC_EV_CHATS_SYNCED, 0, NULL, 0) + 1, 5000) >= 0);
    int base_gets = s_count("GET", "/chats");
    CHECK_INT(base_gets, 2);
    /* 1. r2 来新消息（对方）：预览、未读 +1，排到 r3 前 */
    s_push("{\"type\":\"message\",\"id\":\"m21\",\"message_id\":\"m21\",\"room_id\":\"r2\",\"sender_id\":\"u2\","
           "\"sender_nickname\":\"Bob\",\"content\":\"hola\",\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:00:30Z\","
           "\"parts\":[],\"room_seq\":7}");
    WAIT(E.c, &L, strcmp(row_of(E.c, "r2").lm_id, "m21") == 0, 3000);
    rowinfo r2 = row_of(E.c, "r2");
    CHECK_STR(r2.lm_id, "m21");
    CHECK_STR(r2.lm_content, "hola");
    CHECK_INT(r2.unread, 1);
    CHECK(r2.idx < row_of(E.c, "r3").idx);
    CHECK(efind(&L, CC_EV_WS_EVENT, CC_WS_SESSION, "\"m21\"", 0) >= 0); /* 原文照常推给界面 */
    /* 2. 重复与更旧的（乱序）：不变；自己发的：预览变、未读不加 */
    s_push("{\"type\":\"message\",\"id\":\"m21\",\"room_id\":\"r2\",\"sender_id\":\"u2\",\"content\":\"dup\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:00:30Z\"}");
    s_push("{\"type\":\"message\",\"id\":\"m19\",\"room_id\":\"r2\",\"sender_id\":\"u2\",\"content\":\"old\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:00:29Z\"}");
    s_push("{\"type\":\"message\",\"id\":\"m22\",\"room_id\":\"r2\",\"sender_id\":\"u1\",\"content\":\"mine\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:00:31Z\"}");
    WAIT(E.c, &L, strcmp(row_of(E.c, "r2").lm_id, "m22") == 0, 3000);
    r2 = row_of(E.c, "r2");
    CHECK_STR(r2.lm_content, "mine");
    CHECK_INT(r2.unread, 1);
    /* 3. 自己在别的设备读到末条：未读清零；编辑末条：预览更新 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r2\",\"message_id\":\"m22\",\"reader_id\":\"u1\","
           "\"read_at\":\"2026-12-07T10:00:32Z\"}");
    s_push("{\"type\":\"message_update\",\"room_id\":\"r2\",\"message_id\":\"m22\",\"update_type\":\"edited\","
           "\"content\":\"mine2\",\"is_deleted\":false}");
    WAIT(E.c, &L, strcmp(row_of(E.c, "r2").lm_content, "mine2") == 0, 3000);
    r2 = row_of(E.c, "r2");
    CHECK_INT(r2.unread, 0);
    CHECK_STR(r2.lm_content, "mine2");
    /* 对方已读：列表不变 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r3\",\"message_id\":\"m30\",\"reader_id\":\"u2\"}");
    /* 4. 清空 r3：预览去掉、未读清零；改群名 r1；标未读 r1 */
    s_push("{\"type\":\"room_history_cleared\",\"room_id\":\"r3\",\"cleared_by\":\"u2\","
           "\"cleared_at\":\"2026-12-07T10:00:40Z\"}");
    s_push("{\"type\":\"room_updated\",\"room_id\":\"r1\",\"room_name\":\"Uno bis\",\"room_type\":\"group\","
           "\"avatar_url\":null,\"avatar_object_key\":null,\"description\":\"d\"}");
    s_push("{\"type\":\"room_marked_unread_update\",\"room_ids\":[\"r1\"],\"marked_unread\":true,"
           "\"marked_unread_at\":\"2026-12-07T10:00:41Z\",\"read_all\":false}");
    WAIT(E.c, &L, row_of(E.c, "r1").marked, 3000);
    rowinfo r1 = row_of(E.c, "r1"), r3 = row_of(E.c, "r3");
    CHECK(r1.marked);
    CHECK_STR(r1.name, "Uno bis");
    CHECK_STR(r3.lm_id, "");
    CHECK_INT(r3.unread, 0);
    /* 5. 分组：更新 f1、删除 f2、f1 迟到的旧变化（忽略） */
    s_push("{\"type\":\"chat_folders_update\",\"folders\":[{\"id\":\"f1\",\"name\":\"Work2\",\"position\":1,"
           "\"created_at\":\"2026-12-01T00:00:00Z\",\"updated_at\":\"2026-12-07T10:00:00Z\",\"deleted_at\":null},"
           "{\"id\":\"f2\",\"name\":\"Home\",\"position\":0,\"created_at\":\"2026-12-01T00:00:00Z\","
           "\"updated_at\":\"2026-12-07T10:00:00Z\",\"deleted_at\":\"2026-12-07T10:00:00Z\"}]}");
    s_push("{\"type\":\"chat_folders_update\",\"folders\":[{\"id\":\"f1\",\"name\":\"Stale\",\"position\":1,"
           "\"created_at\":\"2026-12-01T00:00:00Z\",\"updated_at\":\"2026-12-02T00:00:00Z\",\"deleted_at\":null}]}");
    WAIT(E.c, &L, strstr(list_of(E.c).folders, "Work2") != NULL && !strstr(list_of(E.c).folders, "Home"), 3000);
    cc_sleep_ms(100);
    pump(E.c, &L);
    listinfo li = list_of(E.c);
    CHECK(strstr(li.folders, "Work2") != NULL);
    CHECK(strstr(li.folders, "Home") == NULL);
    CHECK(strstr(li.folders, "Stale") == NULL);
    /* 6. 解散 r1、自己退出 r3：移除 */
    s_push("{\"type\":\"group_dissolved\",\"room_id\":\"r1\"}");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"r3\",\"member_id\":\"u1\",\"change_type\":\"left\"}");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"r2\",\"member_id\":\"u5\",\"change_type\":\"left\"}");
    WAIT(E.c, &L, !row_of(E.c, "r1").found && !row_of(E.c, "r3").found, 3000);
    CHECK(!row_of(E.c, "r1").found && !row_of(E.c, "r3").found);
    CHECK(row_of(E.c, "r2").found);
    CHECK_INT(s_count("GET", "/chats"), base_gets); /* 以上都就地处理，没有重拉 */
    /* 7. 归档会话来新消息：回到未归档 */
    s_push("{\"type\":\"message\",\"id\":\"mb\",\"room_id\":\"a1\",\"sender_id\":\"u2\",\"content\":\"back\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:00:50Z\"}");
    WAIT(E.c, &L, row_of(E.c, "a1").found && !(row_of(E.c, "a1").flags & CC_CHAT_ROW_ARCHIVED), 3000);
    CHECK(!(row_of(E.c, "a1").flags & CC_CHAT_ROW_ARCHIVED));
    CHECK_INT(row_of(E.c, "a1").idx, 0);
    /* 8. 未知会话的消息、好友资料：合并成重拉 */
    s_push("{\"type\":\"message\",\"id\":\"mx\",\"room_id\":\"rx\",\"sender_id\":\"u2\",\"content\":\"?\","
           "\"message_type\":\"text\",\"timestamp\":\"2026-12-07T10:00:51Z\"}");
    s_push("{\"type\":\"friend_profile_updated\",\"user_id\":\"u2\",\"nickname\":\"B\"}");
    WAIT(E.c, &L, s_count("GET", "/chats") > base_gets, 3000);
    CHECK(s_count("GET", "/chats") > base_gets);
    WAIT(E.c, &L, row_of(E.c, "r1").found, 3000); /* 重拉后以服务端为准 */
    CHECK(row_of(E.c, "r1").found);
    /* 9. 断线：STALE；重连就绪后重拉并重新 join */
    WAIT(E.c, &L, !(list_of(E.c).flags & (CC_VIEW_STALE | CC_VIEW_LOADING)), 3000);
    int joins = s_ws_in("\"type\":\"join\"");
    int gets = s_count("GET", "/chats");
    cc_mutex_lock(&g.mu);
    g.ws_drop = 1;
    cc_mutex_unlock(&g.mu);
    WAIT(E.c, &L, list_of(E.c).flags & CC_VIEW_STALE, 3000);
    CHECK(list_of(E.c).flags & CC_VIEW_STALE);
    WAIT(E.c, &L, s_ws_in("\"type\":\"join\"") >= joins + 4 && s_count("GET", "/chats") > gets &&
                      !(list_of(E.c).flags & CC_VIEW_STALE), 8000);
    CHECK(s_ws_in("\"type\":\"join\"") >= joins + 4);
    CHECK(s_count("GET", "/chats") > gets);
    CHECK(s_count("GET", "/chats/archived") >= 2);
    CHECK_INT(list_of(E.c).flags & CC_VIEW_STALE, 0);
out:
    env_down(&E);
}

/* 分组：首次全量、之后 ?since= 增量（含删除）；编辑乐观 + 404 回滚并全量重拉；排序乐观成功；新建；
 * 已归档：归档 / 取消归档的乐观与落盘；全部已读乐观、失败回滚、成功后重拉；不支持分组（404）的服务端 */
void test_cs_folders_archive_readall(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(0);
    env E;
    if (!env_up(&E, false)) goto out;
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    CHECK(s_logged("GET /chat-folders"));
    /* 增量：带 since（server_time 原样，+ 编码），返回 f2 已删除 */
    s_route("GET", "/chat-folders*", 200, 0,
            "{\"folders\":[{\"id\":\"f2\",\"name\":\"Home\",\"position\":0,\"created_at\":\"2026-12-01T00:00:00Z\","
            "\"updated_at\":\"2026-12-07T11:00:00Z\",\"deleted_at\":\"2026-12-07T11:00:00Z\"}],"
            "\"server_time\":\"2026-12-07T11:00:00+00:00\",\"max_folders\":20}");
    cc_req s1 = cc_chat_list_sync(E.c);
    WAIT(E.c, &L, efinal(&L, s1) >= 0, 3000);
    CHECK(s_logged("GET /chat-folders?since=2026-12-07T10%3A00%3A00%2B00%3A00"));
    WAIT(E.c, &L, !strstr(list_of(E.c).folders, "Home"), 2000);
    CHECK(strstr(list_of(E.c).folders, "Home") == NULL && strstr(list_of(E.c).folders, "Work") != NULL);
    /* 编辑 f1：乐观改名；服务端 404（已在别处删掉）→ 回滚并全量重拉 */
    s_route("PATCH", "/chat-folders/f1", 404, 200, "{\"code\":40401,\"message\":\"gone\"}");
    s_route("GET", "/chat-folders*", 200, 0, "{\"folders\":[],\"server_time\":\"2026-12-07T12:00:00+00:00\",\"max_folders\":20}");
    int full_before = s_count_full("GET /chat-folders");
    cc_req fu = cc_chat_folder_update(E.c, "f1", "{\"name\":\"Renamed\"}");
    CHECK(fu != 0);
    WAIT(E.c, &L, strstr(list_of(E.c).folders, "Renamed") != NULL, 1000);
    CHECK(strstr(list_of(E.c).folders, "Renamed") != NULL);
    WAIT(E.c, &L, efinal(&L, fu) >= 0 && !strstr(list_of(E.c).folders, "\"id\":\"f1\""), 3000);
    CHECK(efinal(&L, fu) >= 0 && L.ev[efinal(&L, fu)].kind == CC_EV_FAILED);
    CHECK(strstr(list_of(E.c).folders, "Renamed") == NULL);
    CHECK_INT(s_count_full("GET /chat-folders"), full_before + 1); /* 全量：不带 since */
    CHECK(strstr(list_of(E.c).folders, "\"id\":\"f1\"") == NULL);
    /* 新建与排序 */
    s_route("POST", "/chat-folders", 200, 0,
            "{\"id\":\"f3\",\"name\":\"A\",\"position\":0,\"created_at\":\"2026-12-07T12:00:00Z\","
            "\"updated_at\":\"2026-12-07T12:00:00Z\",\"deleted_at\":null}");
    cc_req fc = cc_chat_folder_create(E.c, "{\"name\":\"A\"}");
    WAIT(E.c, &L, efinal(&L, fc) >= 0, 3000);
    s_route("POST", "/chat-folders", 200, 0,
            "{\"id\":\"f4\",\"name\":\"B\",\"position\":1,\"created_at\":\"2026-12-07T12:00:01Z\","
            "\"updated_at\":\"2026-12-07T12:00:01Z\",\"deleted_at\":null}");
    cc_req fc2 = cc_chat_folder_create(E.c, "{\"name\":\"B\"}");
    WAIT(E.c, &L, efinal(&L, fc2) >= 0, 3000);
    listinfo li = list_of(E.c);
    CHECK(strstr(li.folders, "\"A\"") && strstr(li.folders, "\"B\"") && strstr(li.folders, "\"A\"") < strstr(li.folders, "\"B\""));
    s_route("PUT", "/chat-folders/order", 200, 300,
            "{\"folders\":[{\"id\":\"f4\",\"name\":\"B\",\"position\":0,\"created_at\":\"2026-12-07T12:00:01Z\","
            "\"updated_at\":\"2026-12-07T12:00:02Z\"},{\"id\":\"f3\",\"name\":\"A\",\"position\":1,"
            "\"created_at\":\"2026-12-07T12:00:00Z\",\"updated_at\":\"2026-12-07T12:00:02Z\"}]}");
    const char *ord[2] = { "f4", "f3" };
    cc_req fo = cc_chat_folders_reorder(E.c, ord, 2);
    WAIT(E.c, &L, b_before_a(E.c), 1000);
    CHECK(efinal(&L, fo) < 0); /* 乐观：请求还没回来 */
    li = list_of(E.c);
    CHECK(strstr(li.folders, "\"B\"") < strstr(li.folders, "\"A\""));
    WAIT(E.c, &L, efinal(&L, fo) >= 0, 3000);
    char body[256];
    s_last_body("PUT", "/chat-folders/order", body, sizeof body);
    CHECK_STR(body, "{\"folder_ids\":[\"f4\",\"f3\"]}");
    li = list_of(E.c);
    CHECK(strstr(li.folders, "\"B\"") < strstr(li.folders, "\"A\""));
    CHECK_INT(cc_chat_folder_create(E.c, "{}"), 0);
    CHECK_INT(cc_chat_folder_create(E.c, "[1]"), 0);
    CHECK_INT(cc_chat_folders_reorder(E.c, ord, 0), 0);
    /* 归档 r2：乐观移到已归档；成功后会话表里没有它 */
    s_route("DELETE", "/chats/r2", 200, 200, "{\"success\":true,\"archived_at\":\"2026-12-07T12:00:00Z\"}");
    cc_req ar = cc_chat_set_archived(E.c, "r2", true);
    WAIT(E.c, &L, row_of(E.c, "r2").flags & CC_CHAT_ROW_ARCHIVED, 1000);
    CHECK(row_of(E.c, "r2").flags & CC_CHAT_ROW_ARCHIVED);
    WAIT(E.c, &L, efinal(&L, ar) >= 0, 3000);
    CHECK(efinal(&L, ar) >= 0 && L.ev[efinal(&L, ar)].kind == CC_EV_DONE);
    CHECK(row_of(E.c, "r2").flags & CC_CHAT_ROW_ARCHIVED);
    /* 取消归档 a1 失败：回滚 */
    s_route("POST", "/chats/a1/restore", 500, 0, "");
    cc_req rs = cc_chat_set_archived(E.c, "a1", false);
    WAIT(E.c, &L, efinal(&L, rs) >= 0, 3000);
    WAIT(E.c, &L, row_of(E.c, "a1").flags & CC_CHAT_ROW_ARCHIVED, 2000);
    CHECK(row_of(E.c, "a1").flags & CC_CHAT_ROW_ARCHIVED);
    /* 全部已读：失败回滚，成功清零并重拉 */
    WAIT(E.c, &L, row_of(E.c, "r3").unread == 2, 2000);
    s_route("POST", "/rooms/read-all", 500, 200, "");
    cc_req ra = cc_chat_read_all(E.c);
    WAIT(E.c, &L, row_of(E.c, "r3").unread == 0, 1000);
    CHECK_INT(row_of(E.c, "r3").unread, 0);
    WAIT(E.c, &L, efinal(&L, ra) >= 0, 3000);
    WAIT(E.c, &L, row_of(E.c, "r3").unread == 2, 2000);
    CHECK_INT(row_of(E.c, "r3").unread, 2);
    s_route("POST", "/rooms/read-all", 200, 0, "{\"success\":true,\"rooms_read\":1,\"marked_unread_cleared\":0}");
    char a[512], b2[512], d[512];
    snprintf(k_chats, sizeof k_chats, "[%s,%s,%s]", chat(a, sizeof a, "r1", "Uno", 0, true, NULL, -1),
             chat(b2, sizeof b2, "r4", "Cuatro", 1, false, "m40", 30), chat(d, sizeof d, "r3", "Tres", 0, false, "m30", 20));
    s_route("GET", "/chats", 200, 0, k_chats);
    int gets = s_count("GET", "/chats");
    cc_req ra2 = cc_chat_read_all(E.c);
    WAIT(E.c, &L, efinal(&L, ra2) >= 0 && s_count("GET", "/chats") > gets && row_of(E.c, "r4").unread == 1, 3000);
    CHECK(efinal(&L, ra2) >= 0 && L.ev[efinal(&L, ra2)].kind == CC_EV_DONE);
    CHECK(s_count("GET", "/chats") > gets);
    CHECK_INT(row_of(E.c, "r4").unread, 1); /* 成功后的重拉以服务端剩余未读为准 */
    /* 不支持分组的服务端 */
    s_route("GET", "/chat-folders*", 404, 0, "");
    cc_req s3 = cc_chat_list_sync(E.c);
    WAIT(E.c, &L, efinal(&L, s3) >= 0, 3000);
    WAIT(E.c, &L, strstr(list_of(E.c).folders, "\"supported\":false") != NULL, 2000);
    CHECK(strstr(list_of(E.c).folders, "\"supported\":false") != NULL);
    env_down(&E);
    E.c = NULL;
    /* r2（已归档）不在会话表 */
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
    if (db) {
        cc_db_chat *rows = NULL;
        size_t n = 0;
        CHECK_INT(cc_db_chats_load(db, &rows, &n, NULL), 0);
        bool has_r2 = false;
        for (size_t i = 0; i < n; i++) has_r2 = has_r2 || strcmp(rows[i].room_id, "r2") == 0;
        CHECK(!has_r2);
        cc_db_chats_free(rows, n);
        /* 手动退出的缓存清理删掉 chatlist */
        CHECK_INT(cc_db_chatlist_put(db, "{\"v\":1}"), 0);
        CHECK_INT(cc_db_chatlist_put(db, "[1]"), CC_ERR_INVALID);
        CHECK_INT(cc_db_clear_caches(db), 0);
        char *blob = NULL;
        CHECK_INT(cc_db_chatlist_get(db, &blob), 1);
        CHECK(blob == NULL);
        cc_db_close(db);
    }
    return;
out:
    env_down(&E);
}

/* 消息运行模式：settings/general 说 relay_only 时本地消息不落盘（cc_db_set_persist(false)） */
void test_cs_settings_runtime(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(0);
    s_route("GET", "/settings/general", 200, 0,
            "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"relay_only\","
            "\"content_audit_mode\":\"plaintext\"}}");
    env E;
    if (!env_up(&E, false)) goto out;
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    env_down(&E);
    E.c = NULL;
    {
        cc_db *db = NULL;
        CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
        if (db) {
            CHECK(!cc_db_persist(db));
            cc_db_close(db);
        }
    }
    /* 不认识的取值：不动 */
    s_route("GET", "/settings/general", 200, 0,
            "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"weird\",\"content_audit_mode\":\"plaintext\"}}");
    if (!env_up(&E, false)) goto out;
    CHECK(login(&E, &L));
    wait_synced(&E, &L, L.n, 5000);
    env_down(&E);
    E.c = NULL;
    {
        cc_db *db = NULL;
        CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
        if (db) {
            CHECK(!cc_db_persist(db));
            cc_db_close(db);
        }
    }
    s_route("GET", "/settings/general", 200, 0, k_settings);
    if (!env_up(&E, false)) goto out;
    CHECK(login(&E, &L));
    wait_synced(&E, &L, L.n, 5000);
    env_down(&E);
    E.c = NULL;
    {
        cc_db *db = NULL;
        CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
        if (db) {
            CHECK(cc_db_persist(db));
            cc_db_close(db);
        }
    }
    return;
out:
    env_down(&E);
}

/* ---------------------------------------------------------------- T080 复核修复 */

int cc_core_test_ws_room(cc_core *c, const char *room);

static int count_kind(const elog *L, uint32_t kind) {
    int n = 0;
    for (int i = 0; i < L->n; i++) n += L->ev[i].kind == kind;
    return n;
}

/* 中1：打开不在会话列表里的房间也 join（额外订阅），关闭后移出；重连时一并重新 join，关闭后不再 join */
void test_cs_r_open_room_joined(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(0);
    env E;
    if (!env_up(&E, true)) goto out;
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, s_ws_in("\"type\":\"join\"") >= 4, 5000);
    CHECK_INT(s_ws_in("\"room_id\":\"zz\""), 0);
    CHECK_INT(cc_core_test_ws_room(E.c, "r1"), 1);
    /* 打开不在列表里的 zz：立即 join */
    cc_req o = cc_timeline_open(E.c, "zz");
    CHECK(o != 0);
    WAIT(E.c, &L, s_ws_in("\"room_id\":\"zz\"") >= 1, 3000);
    CHECK_INT(s_ws_in("\"room_id\":\"zz\""), 1);
    CHECK_INT(cc_core_test_ws_room(E.c, "zz"), 2);
    /* 已在列表里的 r2 也打开：两边都有，不重复 join */
    int r2 = s_ws_in("\"room_id\":\"r2\"");
    cc_req o2 = cc_timeline_open(E.c, "r2");
    CHECK(o2 != 0);
    CHECK_INT(cc_core_test_ws_room(E.c, "r2"), 3);
    /* 断线重连：zz 随全部房间重新 join */
    cc_mutex_lock(&g.mu);
    g.ws_drop = 1;
    cc_mutex_unlock(&g.mu);
    WAIT(E.c, &L, s_ws_in("\"room_id\":\"zz\"") >= 2, 8000);
    CHECK_INT(s_ws_in("\"room_id\":\"zz\""), 2);
    CHECK_INT(s_ws_in("\"room_id\":\"r2\""), r2 + 1);
    /* 关闭 zz：移出集合；再重连不再 join */
    cc_timeline_close(E.c, "zz");
    CHECK_INT(cc_core_test_ws_room(E.c, "zz"), 0);
    cc_timeline_close(E.c, "r2");
    CHECK_INT(cc_core_test_ws_room(E.c, "r2"), 1);
    int r1 = s_ws_in("\"room_id\":\"r1\"");
    cc_mutex_lock(&g.mu);
    g.ws_drop = 1;
    cc_mutex_unlock(&g.mu);
    WAIT(E.c, &L, s_ws_in("\"room_id\":\"r1\"") > r1, 8000);
    CHECK(s_ws_in("\"room_id\":\"r1\"") > r1);
    cc_sleep_ms(100);
    CHECK_INT(s_ws_in("\"room_id\":\"zz\""), 2);
    /* 退出：额外订阅也清空 */
    o = cc_timeline_open(E.c, "zz");
    CHECK(o != 0);
    CHECK_INT(cc_core_test_ws_room(E.c, "zz"), 2);
    cc_req lo = cc_auth_logout(E.c);
    WAIT(E.c, &L, efinal(&L, lo) >= 0, 5000);
    CHECK_INT(cc_core_test_ws_room(E.c, "zz"), 0);
out:
    env_down(&E);
}

/* 中2、低6 与测试缺口（M06、M07、M13、M14、M15、M16）：列表类 WS 事件 */
void test_cs_r_ws_events_more(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(0);
    env E;
    if (!env_up(&E, true)) goto out;
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, s_ws_in("\"type\":\"join\"") >= 4, 5000);
    CHECK(wait_synced(&E, &L, efind(&L, CC_EV_CHATS_SYNCED, 0, NULL, 0) + 1, 5000) >= 0);
    WAIT(E.c, &L, !(list_of(E.c).flags & CC_VIEW_LOADING), 2000);
    /* 中2：贴纸（服务端真实格式 parts[].extra.sticker{pack_id,item_id}） */
    s_push("{\"type\":\"message\",\"id\":\"m24\",\"room_id\":\"r2\",\"sender_id\":\"u2\",\"content\":\"\","
           "\"message_type\":\"image\",\"timestamp\":\"2026-12-07T10:00:30Z\",\"parts\":[{\"part_type\":\"image\","
           "\"extra\":{\"sticker\":{\"pack_id\":\"6f1d2c3b-0000-4000-8000-000000000001\","
           "\"item_id\":\"6f1d2c3b-0000-4000-8000-000000000002\"}}}]}");
    WAIT(E.c, &L, strcmp(row_of(E.c, "r2").lm_id, "m24") == 0, 3000);
    CHECK(row_of(E.c, "r2").lm_sticker);
    /* 普通图片、旧的错误格式（extra.sticker_pack_id）：不是贴纸 */
    s_push("{\"type\":\"message\",\"id\":\"m25\",\"room_id\":\"r2\",\"sender_id\":\"u2\",\"content\":\"\","
           "\"message_type\":\"image\",\"timestamp\":\"2026-12-07T10:00:31Z\",\"parts\":[{\"part_type\":\"image\","
           "\"extra\":{\"sticker_pack_id\":\"p\"}}]}");
    WAIT(E.c, &L, strcmp(row_of(E.c, "r2").lm_id, "m25") == 0, 3000);
    {
        rowinfo ri = row_of(E.c, "r2");
        CHECK_STR(ri.lm_id, "m25");
    }
    CHECK(!row_of(E.c, "r2").lm_sticker);
    int gets = s_count("GET", "/chats");
    /* M07：对方已读（reader 不是我）不动我的未读 */
    s_push("{\"type\":\"message_read\",\"room_id\":\"r3\",\"message_id\":\"m30\",\"reader_id\":\"u2\","
           "\"read_until_at\":\"2026-12-07T10:00:20Z\"}");
    s_push("{\"type\":\"room_updated\",\"room_id\":\"r3\",\"room_name\":\"Tres bis\",\"room_type\":\"group\"}");
    WAIT(E.c, &L, strcmp(row_of(E.c, "r3").name, "Tres bis") == 0, 3000);
    {
        rowinfo ri = row_of(E.c, "r3");
        CHECK_STR(ri.name, "Tres bis");
    }
    CHECK_INT(row_of(E.c, "r3").unread, 2);
    /* M15：保留原文的清空（retained）不就地删预览，以服务端为准重拉（这里重拉失败：预览保持） */
    s_route("GET", "/chats", 500, 0, "{\"code\":50000,\"message\":\"boom\"}");
    s_push("{\"type\":\"room_history_cleared\",\"room_id\":\"r3\",\"cleared_by\":\"u2\",\"retained\":true,"
           "\"cleared_at\":\"2026-12-07T10:00:40Z\"}");
    WAIT(E.c, &L, s_count("GET", "/chats") > gets, 3000);
    CHECK(s_count("GET", "/chats") > gets);
    WAIT(E.c, &L, !(list_of(E.c).flags & CC_VIEW_LOADING), 2000);
    {
        rowinfo ri = row_of(E.c, "r3");
        CHECK_STR(ri.lm_id, "m30");
    }
    /* M14：末条被隐藏 → 重拉 */
    gets = s_count("GET", "/chats");
    s_push("{\"type\":\"messages_hidden\",\"room_id\":\"r2\",\"message_ids\":[\"m25\"]}");
    WAIT(E.c, &L, s_count("GET", "/chats") > gets, 3000);
    CHECK(s_count("GET", "/chats") > gets);
    WAIT(E.c, &L, !(list_of(E.c).flags & CC_VIEW_LOADING), 2000);
    /* M16：通知设置被重置 → 重拉 */
    gets = s_count("GET", "/chats");
    s_push("{\"type\":\"user_settings_update\",\"room_notifications_reset\":true}");
    WAIT(E.c, &L, s_count("GET", "/chats") > gets, 3000);
    CHECK(s_count("GET", "/chats") > gets);
    WAIT(E.c, &L, !(list_of(E.c).flags & CC_VIEW_LOADING), 2000);
    /* M13：删除聊天 → 删行；低6：订阅集合同步移出（不等整表同步） */
    gets = s_count("GET", "/chats");
    CHECK_INT(cc_core_test_ws_room(E.c, "r2"), 1);
    s_push("{\"type\":\"chat_deleted\",\"room_id\":\"r2\"}");
    /* 删行与订阅集合更新在同一后台步骤里先后发生（删行后才推订阅集合），两者都等 */
    WAIT(E.c, &L, !row_of(E.c, "r2").found && cc_core_test_ws_room(E.c, "r2") == 0, 3000);
    CHECK(!row_of(E.c, "r2").found);
    CHECK_INT(cc_core_test_ws_room(E.c, "r2"), 0);
    /* M06：解散、自己退出 → 删行，会话表里也删掉 */
    s_push("{\"type\":\"group_dissolved\",\"room_id\":\"r1\"}");
    s_push("{\"type\":\"group_member_changed\",\"room_id\":\"r3\",\"member_id\":\"u1\",\"change_type\":\"kicked\"}");
    WAIT(E.c, &L,
         !row_of(E.c, "r1").found && !row_of(E.c, "r3").found && cc_core_test_ws_room(E.c, "r1") == 0 &&
             cc_core_test_ws_room(E.c, "r3") == 0,
         3000); /* 同上：删行先于推订阅集合 */
    CHECK(!row_of(E.c, "r1").found && !row_of(E.c, "r3").found);
    CHECK_INT(cc_core_test_ws_room(E.c, "r1"), 0);
    CHECK_INT(cc_core_test_ws_room(E.c, "r3"), 0);
    CHECK_INT(s_count("GET", "/chats"), gets); /* 都就地处理 */
    env_down(&E);
    E.c = NULL;
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(g_dir, "u1", &db), 0);
    if (db) {
        cc_db_chat *rows = NULL;
        size_t n = 0;
        CHECK_INT(cc_db_chats_load(db, &rows, &n, NULL), 0);
        for (size_t i = 0; i < n; i++) {
            CHECK(strcmp(rows[i].room_id, "r1") != 0);
            CHECK(strcmp(rows[i].room_id, "r2") != 0);
            CHECK(strcmp(rows[i].room_id, "r3") != 0);
        }
        cc_db_chats_free(rows, n);
        cc_db_close(db);
    }
    return;
out:
    env_down(&E);
}

/* 低3、低4、低7：归档结果不确定时连已归档一起重拉；执行中被取消按不确定重拉；ID 字符集 */
void test_cs_r_ops_more(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(0);
    env E;
    if (!env_up(&E, false)) goto out;
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    WAIT(E.c, &L, row_of(E.c, "r2").found && !(list_of(E.c).flags & CC_VIEW_LOADING), 2000);
    /* 低3：归档 502 → 回滚，重拉会话与已归档 */
    s_route("DELETE", "/chats/r2", 502, 0, "");
    int arch = s_count("GET", "/chats/archived"), gets = s_count("GET", "/chats");
    cc_req a = cc_chat_set_archived(E.c, "r2", true);
    WAIT(E.c, &L, efinal(&L, a) >= 0 && s_count("GET", "/chats/archived") > arch, 3000);
    CHECK(efinal(&L, a) >= 0 && L.ev[efinal(&L, a)].kind == CC_EV_FAILED);
    CHECK(s_count("GET", "/chats/archived") > arch);
    CHECK(s_count("GET", "/chats") > gets);
    WAIT(E.c, &L, !(list_of(E.c).flags & CC_VIEW_LOADING), 2000);
    /* 低4：执行中的置顶被 cc_cancel：回滚并重拉确认（请求可能已生效） */
    s_route("POST", "/rooms/r2/pin", 200, 600, "{\"is_pinned\":true}");
    gets = s_count("GET", "/chats");
    cc_req p = cc_chat_set_pinned(E.c, "r2", true);
    WAIT(E.c, &L, s_count("POST", "/rooms/r2/pin") >= 1, 2000);
    cc_sleep_ms(50);
    CHECK(cc_cancel(E.c, p));
    WAIT(E.c, &L, efinal(&L, p) >= 0 && s_count("GET", "/chats") > gets, 3000);
    CHECK(efinal(&L, p) >= 0 && L.ev[efinal(&L, p)].kind == CC_EV_FAILED);
    CHECK(s_count("GET", "/chats") > gets);
    /* 低7：ID 拼进路径，只收服务端 ID 字符集 */
    int nlog = 0;
    cc_mutex_lock(&g.mu);
    nlog = g.nlog;
    cc_mutex_unlock(&g.mu);
    CHECK_INT(cc_chat_set_pinned(E.c, "../auth/logout", true), 0);
    CHECK_INT(cc_chat_set_pinned(E.c, "r2/pin", true), 0);
    CHECK_INT(cc_chat_set_archived(E.c, "r2?x=1", true), 0);
    CHECK_INT(cc_chat_set_marked_unread(E.c, "r 2", true), 0);
    CHECK_INT(cc_chat_set_notify(E.c, "r2%2F", CC_NOTIFY_ALL, 0), 0);
    CHECK_INT(cc_chat_folder_update(E.c, "f1/..", "{\"name\":\"x\"}"), 0);
    CHECK_INT(cc_chat_folder_delete(E.c, ".."), 0);
    CHECK(cc_chat_set_pinned(E.c, "6f1d2c3b-0000-4000-8000-00000000000A_b", true) != 0);
    cc_sleep_ms(100);
    cc_mutex_lock(&g.mu);
    bool bad = false;
    for (int i = nlog; i < g.nlog; i++) bad = bad || strstr(g.log[i], "..") || strstr(g.log[i], "/auth/logout");
    cc_mutex_unlock(&g.mu);
    CHECK(!bad);
out:
    env_down(&E);
}

/* 测试缺口 M05、M18、M22、M24：退出清订阅；首次 /chats 失败时缓存会话照样 join；已归档 404 按不支持；设置没变不推事件 */
void test_cs_r_login_rooms_settings(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    seed_cache();
    std_routes(0);
    s_route("GET", "/chats", 500, 800, "{\"code\":50000,\"message\":\"boom\"}");
    s_route("GET", "/chats/archived", 404, 0, "");
    env E;
    if (!env_up(&E, true)) goto out;
    CHECK(login(&E, &L));
    /* M18：登录加载缓存后立即进订阅集合（不等首次 /chats；它这次又慢又失败） */
    CHECK_INT(cc_core_test_ws_room(E.c, "c1"), 1);
    CHECK_INT(cc_core_test_ws_room(E.c, "c2"), 1);
    int si = wait_synced(&E, &L, 0, 5000);
    CHECK(si >= 0);
    if (si >= 0) {
        CHECK(strstr(L.ev[si].payload, "\"failed\":[\"chats\"]") != NULL); /* 已归档 404：不支持，不算失败 */
        CHECK(strstr(L.ev[si].payload, "\"archived\"") != NULL);
    }
    /* 缓存里的会话 WS 就绪后 join */
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, s_ws_in("\"room_id\":\"c1\"") >= 1 && s_ws_in("\"room_id\":\"c2\"") >= 1, 5000);
    CHECK(s_ws_in("\"room_id\":\"c1\"") >= 1 && s_ws_in("\"room_id\":\"c2\"") >= 1);
    /* 设置两次相同：CHAT_SETTINGS 只推一次 */
    WAIT(E.c, &L, count_kind(&L, CC_EV_CHAT_SETTINGS) >= 1, 3000);
    cc_req s1 = cc_chat_list_sync(E.c);
    WAIT(E.c, &L, efinal(&L, s1) >= 0, 3000);
    cc_req s2 = cc_chat_list_sync(E.c);
    WAIT(E.c, &L, efinal(&L, s2) >= 0, 3000);
    cc_sleep_ms(50);
    pump(E.c, &L);
    CHECK_INT(count_kind(&L, CC_EV_CHAT_SETTINGS), 1);
    /* 退出：订阅集合清空 */
    cc_req lo = cc_auth_logout(E.c);
    WAIT(E.c, &L, efinal(&L, lo) >= 0, 5000);
    CHECK_INT(cc_core_test_ws_room(E.c, "c1"), 0);
    CHECK_INT(cc_core_test_ws_room(E.c, "a1"), 0);
out:
    env_down(&E);
}

/* ---------------------------------------------------------------- 输入状态（D14） */

static int count_in(const char *a, const char *b) {
    cc_mutex_lock(&g.mu);
    int n = 0;
    for (int i = 0; i < g.ws_in_n; i++)
        if (strstr(g.ws_in[i], a) && strstr(g.ws_in[i], b)) n++;
    cc_mutex_unlock(&g.mu);
    return n;
}

#define TYPING_ON "\"is_typing\":true"
#define TYPING_OFF "\"is_typing\":false"
#define TYPING_T "\"type\":\"typing\""

/* 显示：typing_update → 会话行 CC_CHAT_ROW_TYPING、过期自动清、本人忽略、false 立即清；
 * 上报：true 节流、false 收尾、切会话、隐私开关、重连后补 false；上行只在 join 答复完后发出 */
void test_cs_typing(void) {
    static elog L;
    memset(&L, 0, sizeof L);
    s_reset();
    fresh();
    std_routes(0);
    g.reply_joined = true;
    env E;
    if (!env_up(&E, true)) goto out;
    CHECK(login(&E, &L));
    wait_synced(&E, &L, 0, 5000);
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, &L, s_ws_in("\"type\":\"join\"") >= 4, 5000);
    cc_sleep_ms(500); /* joined 答复与随后的补同步 */
    pump(E.c, &L);
    CHECK((row_of(E.c, "r2").flags & CC_CHAT_ROW_TYPING) == 0);
    char buf[256];
    CHECK_INT(cc_chat_typing_users(E.c, "r2", 4, buf, sizeof buf), 0);
    CHECK_STR(buf, "[]");
    /* 显示：他人输入 */
    s_push("{\"type\":\"typing_update\",\"room_id\":\"r2\",\"user_id\":\"u2\",\"is_typing\":true,\"expires_in_ms\":700}");
    WAIT(E.c, &L, (row_of(E.c, "r2").flags & CC_CHAT_ROW_TYPING) != 0, 3000);
    CHECK((row_of(E.c, "r2").flags & CC_CHAT_ROW_TYPING) != 0);
    CHECK((row_of(E.c, "r3").flags & CC_CHAT_ROW_TYPING) == 0);
    CHECK_INT(cc_chat_typing_users(E.c, "r2", 4, buf, sizeof buf), 1);
    CHECK_STR(buf, "[\"u2\"]");
    CHECK(efind(&L, CC_EV_WS_EVENT, CC_WS_SESSION, "typing_update", 0) >= 0); /* 原文照常推给界面 */
    /* 过期：核心定时清除并重新发布（没有任何新事件） */
    WAIT(E.c, &L, (row_of(E.c, "r2").flags & CC_CHAT_ROW_TYPING) == 0, 3000);
    CHECK((row_of(E.c, "r2").flags & CC_CHAT_ROW_TYPING) == 0);
    CHECK_INT(cc_chat_typing_users(E.c, "r2", 4, buf, sizeof buf), 0);
    /* 本人忽略；他人 true 后 false 立即清 */
    s_push("{\"type\":\"typing_update\",\"room_id\":\"r2\",\"user_id\":\"u1\",\"is_typing\":true,\"expires_in_ms\":6000}");
    s_push("{\"type\":\"typing_update\",\"room_id\":\"r3\",\"user_id\":\"u2\",\"is_typing\":true,\"expires_in_ms\":6000}");
    WAIT(E.c, &L, (row_of(E.c, "r3").flags & CC_CHAT_ROW_TYPING) != 0, 3000);
    CHECK((row_of(E.c, "r3").flags & CC_CHAT_ROW_TYPING) != 0);
    CHECK((row_of(E.c, "r2").flags & CC_CHAT_ROW_TYPING) == 0); /* 本人的不算 */
    s_push("{\"type\":\"typing_update\",\"room_id\":\"r3\",\"user_id\":\"u2\",\"is_typing\":false,\"expires_in_ms\":0}");
    WAIT(E.c, &L, (row_of(E.c, "r3").flags & CC_CHAT_ROW_TYPING) == 0, 3000);
    CHECK((row_of(E.c, "r3").flags & CC_CHAT_ROW_TYPING) == 0);
    /* 上报：第一次输入发 true，节流内不重发；清空发 false */
    cc_chat_typing_input(E.c, "r2", true);
    WAIT(E.c, &L, count_in(TYPING_T, TYPING_ON) >= 1, 3000);
    CHECK_INT(count_in("\"room_id\":\"r2\"", TYPING_ON), 1);
    cc_chat_typing_input(E.c, "r2", true);
    cc_chat_typing_input(E.c, "r2", true);
    cc_sleep_ms(300);
    CHECK_INT(count_in(TYPING_T, TYPING_ON), 1);
    cc_chat_typing_input(E.c, "r2", false);
    WAIT(E.c, &L, count_in(TYPING_T, TYPING_OFF) >= 1, 3000);
    CHECK_INT(count_in("\"room_id\":\"r2\"", TYPING_OFF), 1);
    /* 没宣告过的 stop 什么都不发 */
    cc_chat_typing_stop(E.c, NULL);
    cc_sleep_ms(300);
    CHECK_INT(count_in(TYPING_T, TYPING_OFF), 1);
    /* 切会话：先给旧会话 false */
    cc_chat_typing_input(E.c, "r2", true);
    cc_chat_typing_input(E.c, "r3", true);
    WAIT(E.c, &L, count_in("\"room_id\":\"r3\"", TYPING_ON) >= 1, 3000);
    WAIT(E.c, &L, count_in("\"room_id\":\"r2\"", TYPING_OFF) >= 2, 3000);
    CHECK_INT(count_in("\"room_id\":\"r2\"", TYPING_OFF), 2);
    /* 隐私开关：输入途中关闭补发一次 false；关闭后不再发 true；再开恢复 */
    cc_app_prefs ap;
    cc_prefs_get(E.c, &ap);
    CHECK(ap.typing_status); /* 默认开 */
    ap.typing_status = false;
    CHECK_INT(cc_prefs_set(E.c, &ap), 0);
    WAIT(E.c, &L, count_in("\"room_id\":\"r3\"", TYPING_OFF) >= 1, 3000);
    CHECK_INT(count_in("\"room_id\":\"r3\"", TYPING_OFF), 1);
    int trues = count_in(TYPING_T, TYPING_ON);
    cc_chat_typing_input(E.c, "r3", true);
    cc_sleep_ms(300);
    CHECK_INT(count_in(TYPING_T, TYPING_ON), trues);
    ap.typing_status = true;
    CHECK_INT(cc_prefs_set(E.c, &ap), 0);
    cc_chat_typing_input(E.c, "r3", true);
    WAIT(E.c, &L, count_in(TYPING_T, TYPING_ON) > trues, 3000);
    CHECK_INT(count_in(TYPING_T, TYPING_ON), trues + 1);
    /* 重连就绪后补发 false（输入状态不跨连接） */
    int falses = count_in("\"room_id\":\"r3\"", TYPING_OFF);
    cc_mutex_lock(&g.mu);
    g.ws_drop = 1;
    cc_mutex_unlock(&g.mu);
    WAIT(E.c, &L, count_in("\"room_id\":\"r3\"", TYPING_OFF) > falses, 15000);
    CHECK_INT(count_in("\"room_id\":\"r3\"", TYPING_OFF), falses + 1);
out:
    env_down(&E);
}
