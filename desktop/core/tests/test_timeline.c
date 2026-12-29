/* 时间线同步（022 T081）：打开（缓存先显、最新页合并与对账）、向前翻页（本地缓存、服务端、失败保留窗口、服务端不认锚点）、
 * 跳转与向后翻页（接回最新、窗口上限）、迟到结果作废（关闭、重新打开、跳转取代翻页、退出登录）、截断边界、实时消息并入与
 * 缺口检测（room_seq 跳号、未确认连接）、断线补拉（sync 多页、超页重载、积压阈值、sync 不可用回落 since_id、无序号）、
 * 编辑推送、挂点。服务端用 testsrv 的 SRV_HTTP_FN（消息接口按 api/src/handlers/message.rs 的语义模拟）与 wssrv。 */
#include <stdint.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/db.h"
#include "../src/fileio.h"
#include "../src/thread.h"
#include "../src/snapshot.h"
#include "../src/timeline.h"
#include "test.h"
#include "wssrv.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

struct cc_tl *cc_core_test_tl(cc_core *c);

/* ---------------------------------------------------------------- 假服务端：一个会话 r1，消息 m0001… */

#define MAXM 400

static struct {
    cc_mutex mu;
    bool inited;
    int n;                 /* 消息 1..n */
    bool hidden[MAXM + 1]; /* 对本人不可见（撤回、清空）：列表不返回，sync 计入 through_seq */
    bool edited[MAXM + 1];
    bool bad[MAXM + 1];    /* 017：消息 i 的 created_at 无法解析（客户端解析失败，序号仍是 i） */
    bool seq_on;           /* 消息带 room_seq */
    bool sync_on;          /* 有 /messages/sync */
    bool ignore_before;    /* 不认识 before_id（退回最新页） */
    int list_fail, sync_fail; /* 之后这么多次回 500 */
    int list_delay_ms, media_delay_ms;
    int n_latest, n_before, n_since, n_around, n_sync, n_media;
    int tover[MAXM + 1];   /* 复核用：消息 i 的时间改成 tover[i] 秒（0 = 默认 i 秒）；序号仍是 i */
    bool relay_only;       /* 复核用：消息运行模式 relay_only（列表恒为空，/settings/general 如实返回） */
} S;

static void s_reset(void) {
    if (!S.inited) cc_mutex_init(&S.mu);
    cc_mutex_lock(&S.mu);
    S.inited = true;
    S.n = 0;
    memset(S.hidden, 0, sizeof S.hidden);
    memset(S.edited, 0, sizeof S.edited);
    memset(S.bad, 0, sizeof S.bad);
    S.seq_on = true;
    S.sync_on = true;
    S.ignore_before = false;
    S.list_fail = S.sync_fail = 0;
    S.list_delay_ms = S.media_delay_ms = 0;
    S.n_latest = S.n_before = S.n_since = S.n_around = S.n_sync = S.n_media = 0;
    memset(S.tover, 0, sizeof S.tover);
    S.relay_only = false;
    cc_mutex_unlock(&S.mu);
}

#define S_SET(field, v)        \
    do {                       \
        cc_mutex_lock(&S.mu);  \
        S.field = (v);         \
        cc_mutex_unlock(&S.mu); \
    } while (0)

static int s_get(const int *f) {
    cc_mutex_lock(&S.mu);
    int v = *f;
    cc_mutex_unlock(&S.mu);
    return v;
}

/* 消息 i 的时间：2026-12-07 00:00:00 + i 秒 */
static void msg_time(int i, char *out, size_t cap) {
    int t = i >= 0 && i <= MAXM && S.tover[i] ? S.tover[i] : i;
    snprintf(out, cap, "2026-12-07T%02d:%02d:%02d.000000Z", t / 3600, (t / 60) % 60, t % 60);
}

static int msg_json(int i, char *out, size_t cap) {
    char t[40];
    msg_time(i, t, sizeof t);
    if (i >= 0 && i <= MAXM && S.bad[i]) snprintf(t, sizeof t, "not-a-time");
    char seq[24] = "";
    if (S.seq_on) snprintf(seq, sizeof seq, ",\"room_seq\":%d", i);
    return snprintf(out, cap,
                    "{\"id\":\"m%04d\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"%c%d\",\"message_type\":\"text\","
                    "\"created_at\":\"%s\"%s}",
                    i, S.edited[i] ? 'e' : 'c', i, t, seq);
}

static bool qget(const char *path, const char *key, char *out, size_t cap) {
    const char *q = strchr(path, '?');
    size_t kl = strlen(key);
    while (q) {
        q++;
        if (strncmp(q, key, kl) == 0 && q[kl] == '=') {
            const char *v = q + kl + 1, *e = strchr(v, '&');
            size_t n = e ? (size_t)(e - v) : strlen(v);
            if (n >= cap) n = cap - 1;
            memcpy(out, v, n);
            out[n] = 0;
            return true;
        }
        q = strchr(q, '&');
    }
    return false;
}

static int idx_of(const char *id) { return id[0] == 'm' ? atoi(id + 1) : 0; }

/* 降序写出 [list] */
static void reply_list(testsrv_reply *out, const int *ids, int n) {
    size_t at = 0;
    at += (size_t)snprintf(out->body + at, sizeof out->body - at, "[");
    for (int k = 0; k < n; k++) {
        if (k) at += (size_t)snprintf(out->body + at, sizeof out->body - at, ",");
        at += (size_t)msg_json(ids[k], out->body + at, sizeof out->body - at);
        if (at >= sizeof out->body) break;
    }
    snprintf(out->body + (at < sizeof out->body ? at : sizeof out->body - 1),
             sizeof out->body - (at < sizeof out->body ? at : sizeof out->body - 1), "]");
    out->status = 200;
}

static void srv_r1(void *user, const char *method, const char *path, const char *head, const char *body,
                   testsrv_reply *out);

/* 房间 r2（复核补测：多个房间先后补拉失败）：与 r1 共用数据，消息 ID 前缀 n（路径里换回 m），room_id 换成 r2 */
static void str_replace_all(char *s, size_t cap, const char *from, const char *to) {
    size_t fl = strlen(from), tl = strlen(to);
    char *p = s;
    while ((p = strstr(p, from)) != NULL) {
        size_t rest = strlen(p + fl);
        if ((size_t)(p - s) + tl + rest + 1 > cap) return;
        memmove(p + tl, p + fl, rest + 1);
        memcpy(p, to, tl);
        p += tl;
    }
}

static void srv(void *user, const char *method, const char *path, const char *head, const char *body,
                testsrv_reply *out) {
    if (strncmp(path, "/rooms/r2/", 10) != 0) {
        srv_r1(user, method, path, head, body, out);
        return;
    }
    char p1[1024];
    snprintf(p1, sizeof p1, "/rooms/r1/%s", path + 10);
    str_replace_all(p1, sizeof p1, "=n0", "=m0");
    srv_r1(user, method, p1, head, body, out);
    str_replace_all(out->body, sizeof out->body, "\"room_id\":\"r1\"", "\"room_id\":\"r2\"");
    str_replace_all(out->body, sizeof out->body, "\"m0", "\"n0");
}

static void srv_r1(void *user, const char *method, const char *path, const char *head, const char *body,
                   testsrv_reply *out) {
    (void)user;
    (void)head;
    (void)body;
    if (strcmp(method, "POST") == 0 && strcmp(path, "/auth/login") == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A1\",\"refresh_token\":\"R1\",\"device_id\":\"d1\",\"user\":{\"id\":\"u1\",\"username\":\"alice\"}}");
        return;
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/auth/logout") == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{}");
        return;
    }
    cc_mutex_lock(&S.mu);
    char v[64], lim[16];
    int limit = qget(path, "limit", lim, sizeof lim) ? atoi(lim) : 50;
    if (strcmp(method, "GET") == 0 && strcmp(path, "/settings/general") == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"%s\","
                 "\"content_audit_mode\":\"plaintext\"}}",
                 S.relay_only ? "relay_only" : "persist");
        cc_mutex_unlock(&S.mu);
        return;
    }
    if (strncmp(path, "/rooms/r1/messages/sync", 23) == 0) {
        S.n_sync++;
        if (S.relay_only) { /* relay_only：空结果，through = latest = after（message.rs sync_messages） */
            int after = qget(path, "after_seq", v, sizeof v) ? atoi(v) : 0;
            snprintf(out->body, sizeof out->body, "{\"messages\":[],\"through_seq\":%d,\"latest_seq\":%d,\"has_more\":false}",
                     after, after);
            out->status = 200;
        } else if (!S.sync_on) {
            out->status = 404;
        } else if (S.sync_fail > 0) {
            S.sync_fail--;
            out->status = 500;
        } else {
            int after = qget(path, "after_seq", v, sizeof v) ? atoi(v) : 0;
            int through = after, cnt = 0;
            size_t at = (size_t)snprintf(out->body, sizeof out->body, "{\"messages\":[");
            bool first = true;
            for (int i = after + 1; i <= S.n && cnt < limit; i++, cnt++) {
                through = i;
                if (S.hidden[i]) continue;
                if (!first) at += (size_t)snprintf(out->body + at, sizeof out->body - at, ",");
                first = false;
                at += (size_t)msg_json(i, out->body + at, sizeof out->body - at);
            }
            snprintf(out->body + at, sizeof out->body - at, "],\"through_seq\":%d,\"latest_seq\":%d,\"has_more\":%s}", through,
                     S.n, through < S.n ? "true" : "false");
            out->status = 200;
        }
        cc_mutex_unlock(&S.mu);
        return;
    }
    if (strncmp(path, "/rooms/r1/messages", 18) == 0 && (path[18] == '?' || path[18] == 0)) {
        out->delay_ms = S.list_delay_ms;
        if (S.list_fail > 0) {
            S.list_fail--;
            out->status = 500;
            snprintf(out->body, sizeof out->body, "{\"code\":50001,\"message\":\"boom\"}");
            cc_mutex_unlock(&S.mu);
            return;
        }
        int ids[MAXM], n = 0;
        if (S.relay_only) { /* relay_only：list_messages 恒为空数组 */
            reply_list(out, ids, 0);
            cc_mutex_unlock(&S.mu);
            return;
        }
        if (qget(path, "around_id", v, sizeof v)) {
            S.n_around++;
            int t = idx_of(v);
            if (t < 1 || t > S.n || S.hidden[t]) {
                out->status = 404;
                snprintf(out->body, sizeof out->body, "{\"code\":40401,\"message\":\"消息不存在\"}");
                cc_mutex_unlock(&S.mu);
                return;
            }
            int ol = limit / 2 > 0 ? limit / 2 : 1, nl = limit - ol - 1 > 0 ? limit - ol - 1 : 1;
            int newer[MAXM], nn = 0;
            for (int i = t + 1; i <= S.n && nn < nl; i++)
                if (!S.hidden[i]) newer[nn++] = i;
            for (int k = nn - 1; k >= 0; k--) ids[n++] = newer[k];
            ids[n++] = t;
            for (int i = t - 1, c = 0; i >= 1 && c < ol; i--)
                if (!S.hidden[i]) {
                    ids[n++] = i;
                    c++;
                }
        } else if (qget(path, "since_id", v, sizeof v)) {
            S.n_since++;
            int a = idx_of(v);
            if (a < 1 || a > S.n) a = -1;
            if (a > 0) {
                int asc[MAXM], na = 0;
                for (int i = a + 1; i <= S.n && na < limit; i++)
                    if (!S.hidden[i]) asc[na++] = i;
                for (int k = na - 1; k >= 0; k--) ids[n++] = asc[k];
            } else {
                for (int i = S.n; i >= 1 && n < limit; i--)
                    if (!S.hidden[i]) ids[n++] = i;
            }
        } else if (qget(path, "before_id", v, sizeof v)) {
            S.n_before++;
            int a = S.ignore_before ? -1 : idx_of(v);
            if (a < 1 || a > S.n) a = S.n + 1; /* 锚点不存在：退回最新页 */
            for (int i = a - 1; i >= 1 && n < limit; i--)
                if (!S.hidden[i]) ids[n++] = i;
        } else {
            S.n_latest++;
            for (int i = S.n; i >= 1 && n < limit; i--)
                if (!S.hidden[i]) ids[n++] = i;
        }
        reply_list(out, ids, n);
    } else if (strncmp(path, "/rooms/r1/media", 15) == 0 && (path[15] == '?' || path[15] == 0)) {
        S.n_media++;
        out->delay_ms = S.media_delay_ms;
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"kind\":\"media\",\"available\":true,\"items\":[],\"has_more\":false,\"next_cursor\":null}");
    }
    cc_mutex_unlock(&S.mu);
}

/* ---------------------------------------------------------------- 假 WS 服务端 */

static struct {
    cc_mutex mu;
    bool inited;
    char out[64][600];
    int nout;
    int drop;    /* 断开当前连接 */
    int authed;  /* 已鉴权的连接数 */
} W;

static void w_reset(void) {
    if (!W.inited) cc_mutex_init(&W.mu);
    cc_mutex_lock(&W.mu);
    W.inited = true;
    W.nout = 0;
    W.drop = 0;
    W.authed = 0;
    cc_mutex_unlock(&W.mu);
}

static void w_send(const char *text) {
    cc_mutex_lock(&W.mu);
    if (W.nout < 64) snprintf(W.out[W.nout++], sizeof W.out[0], "%s", text);
    cc_mutex_unlock(&W.mu);
}

/* 服务端推一条消息 i（按 WS 的形状：type、message_id、timestamp） */
static void w_push_msg_room(const char *room, char pfx, int i, bool with_seq) {
    char t[40], m[600], seq[24] = "";
    cc_mutex_lock(&S.mu);
    msg_time(i, t, sizeof t);
    cc_mutex_unlock(&S.mu);
    if (with_seq) snprintf(seq, sizeof seq, ",\"room_seq\":%d", i);
    snprintf(m, sizeof m,
             "{\"type\":\"message\",\"id\":\"%c%04d\",\"message_id\":\"%c%04d\",\"room_id\":\"%s\",\"sender_id\":\"u2\","
             "\"content\":\"c%d\",\"message_type\":\"text\",\"timestamp\":\"%s\"%s}",
             pfx, i, pfx, i, room, i, t, seq);
    w_send(m);
}

static void w_push_msg(int i, bool with_seq) {
    char t[40], m[600], seq[24] = "";
    cc_mutex_lock(&S.mu);
    msg_time(i, t, sizeof t);
    cc_mutex_unlock(&S.mu);
    if (with_seq) snprintf(seq, sizeof seq, ",\"room_seq\":%d", i);
    snprintf(m, sizeof m,
             "{\"type\":\"message\",\"id\":\"m%04d\",\"message_id\":\"m%04d\",\"room_id\":\"r1\",\"sender_id\":\"u2\","
             "\"content\":\"c%d\",\"message_type\":\"text\",\"timestamp\":\"%s\"%s}",
             i, i, i, t, seq);
    w_send(m);
}

static int w_authed(void) {
    cc_mutex_lock(&W.mu);
    int v = W.authed;
    cc_mutex_unlock(&W.mu);
    return v;
}

static void ws_fn(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (wsc_accept(c) != 0) return;
    char buf[2048];
    if (wsc_wait_text(c, "\"type\":\"auth\"", buf, sizeof buf, 3000) != 1) return;
    char m[160];
    snprintf(m, sizeof m, "{\"type\":\"authed\",\"user_id\":\"u1\",\"conn_id\":\"c%d\"}", idx);
    wsc_send_text(c, m);
    cc_mutex_lock(&W.mu);
    W.authed++;
    cc_mutex_unlock(&W.mu);
    for (;;) {
        char out[64][600];
        int n = 0;
        cc_mutex_lock(&W.mu);
        bool drop = W.drop > 0;
        if (drop) W.drop--;
        else {
            n = W.nout;
            memcpy(out, W.out, sizeof out[0] * (size_t)n);
            W.nout = 0;
        }
        cc_mutex_unlock(&W.mu);
        if (drop) return;
        for (int k = 0; k < n; k++) wsc_send_text(c, out[k]);
        int r = wsc_recv(c, buf, sizeof buf, 20);
        if (r < 0) return;
        if (r == 1 && strstr(buf, "\"type\":\"ping\"")) wsc_send_text(c, "{\"type\":\"pong\"}");
    }
}

/* ---------------------------------------------------------------- 测试环境 */

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char msg[160];
    char payload[512];
} evr;

typedef struct {
    testsrv *http;
    wssrv *ws;
    cc_core *c;
    char dir[1024];
    evr ev[1024];
    int nev;
    long live0;
} env;

static void pump(env *e) {
    const cc_event *v;
    size_t n = cc_events_poll(e->c, &v);
    for (size_t i = 0; i < n && e->nev < 1024; i++) {
        evr *r = &e->ev[e->nev++];
        r->kind = v[i].kind;
        r->req = v[i].req;
        r->code = v[i].code;
        snprintf(r->msg, sizeof r->msg, "%s", v[i].message);
        snprintf(r->payload, sizeof r->payload, "%s", v[i].payload_json);
    }
}

#define UNTIL(e, expr, ms)                                    \
    do {                                                      \
        uint64_t _end = cc_now_ms() + (uint64_t)(ms);         \
        for (;;) {                                            \
            pump(e);                                          \
            if ((expr) || cc_now_ms() >= _end) break;         \
            cc_sleep_ms(3);                                   \
        }                                                     \
    } while (0)

static int find_req(env *e, cc_req req) {
    for (int i = 0; i < e->nev; i++)
        if (e->ev[i].req == req && (e->ev[i].kind == CC_EV_DONE || e->ev[i].kind == CC_EV_FAILED)) return i;
    return -1;
}

/* 等命令结束；返回事件下标（-1 超时） */
static int wait_req(env *e, cc_req req) {
    if (!req) return -1;
    UNTIL(e, find_req(e, req) >= 0, 8000);
    return find_req(e, req);
}

static bool done_ok(env *e, cc_req req) {
    int i = wait_req(e, req);
    return i >= 0 && e->ev[i].kind == CC_EV_DONE;
}

static int count_ev(env *e, uint32_t kind, int32_t code) {
    int n = 0;
    for (int i = 0; i < e->nev; i++)
        if (e->ev[i].kind == kind && (code < 0 || e->ev[i].code == code)) n++;
    return n;
}

/* 窗口内容："1,2,3|5"（| 表示下一条带缺口标记，* 跟在锚点后） */
static void ids_of(cc_core *c, char *out, size_t cap, const cc_timeline_view **keep) {
    out[0] = 0;
    const cc_timeline_view *v = cc_timeline_acquire(c, "r1");
    if (!v) {
        snprintf(out, cap, "<none>");
        return;
    }
    size_t at = 0;
    for (size_t i = 0; i < v->count && at + 16 < cap; i++) {
        const cc_timeline_item *it = &v->items[i];
        const char *id = it->msg.id ? it->msg.id : "?";
        char sep = i == 0 ? 0 : (it->flags & CC_TL_GAP_BEFORE) ? '|' : ',';
        if (sep) out[at++] = sep;
        if (id[0] == 'm') at += (size_t)snprintf(out + at, cap - at, "%d", atoi(id + 1));
        else at += (size_t)snprintf(out + at, cap - at, "%s", id);
        if (it->flags & CC_TL_ANCHOR) out[at++] = '*';
        out[at] = 0;
    }
    if (keep) *keep = v;
    else cc_timeline_release(v);
}

/* 复核 L4：唤醒回调里按需睡一会儿（在推事件的线程上），把“推事件”与其后的动作拉开，测试才看得到先后 */
static volatile int g_wake_sleep_ms;
static void test_wake(void *user) {
    (void)user;
    int ms = __atomic_load_n(&g_wake_sleep_ms, __ATOMIC_ACQUIRE);
    if (ms > 0) cc_sleep_ms((uint32_t)ms);
}

static bool env_open(env *e, bool with_ws) {
    memset(e, 0, sizeof *e);
    e->live0 = cc_snap_test_live();
    s_reset();
    w_reset();
    cc_tl_test_reset_limits();
    cc_tl_test_limits(5, 0, 0, 0, 20);
    snprintf(e->dir, sizeof e->dir, "%s" SEP ".." SEP "tl-test", t_fixtures_dir);
    cc_path_remove_tree(e->dir);
    CHECK_INT(cc_path_mkdirs(e->dir), 0);
    testsrv_handler = srv;
    testsrv_handler_user = NULL;
    int hp = 0, wp = 0;
    e->http = testsrv_start(SRV_HTTP_FN, &hp);
    if (with_ws) e->ws = wssrv_start(ws_fn, NULL, &wp);
    CHECK(e->http != NULL);
    char base[64], url[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", hp);
    snprintf(url, sizeof url, "ws://127.0.0.1:%d/ws", wp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.ws_url = with_ws ? url : NULL;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    cfg.data_dir = e->dir;
    cfg.wake = test_wake;
    __atomic_store_n(&g_wake_sleep_ms, 0, __ATOMIC_RELEASE);
    e->c = cc_core_create(&cfg);
    CHECK(e->c != NULL);
    return e->http && e->c && (!with_ws || e->ws);
}

static bool env_login(env *e) {
    cc_req r = cc_auth_login(e->c, "alice", "pw");
    return done_ok(e, r);
}

static void env_close(env *e) {
    if (e->c) cc_core_destroy(e->c);
    CHECK_INT(cc_snap_test_live(), e->live0); /* 核心发布的快照都已回收（测试没有持有） */
    if (e->ws) wssrv_stop(e->ws);
    if (e->http) testsrv_stop(e->http, NULL);
    cc_tl_test_reset_limits();
}

/* 直接写缓存（核心没打开账号数据时） */
static void seed_cache(const char *dir, int from, int to, bool has_more) {
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(dir, "u1", &db), 0);
    if (!db) return;
    static char bufs[MAXM][400];
    const char *p[MAXM];
    int n = 0;
    cc_mutex_lock(&S.mu);
    for (int i = from; i <= to; i++, n++) {
        msg_json(i, bufs[n], sizeof bufs[n]);
        p[n] = bufs[n];
    }
    cc_mutex_unlock(&S.mu);
    CHECK_INT(cc_db_msgs_replace(db, "r1", p, (size_t)n, has_more, 1), 0);
    cc_db_close(db);
}

static cc_tl_test_state tl_state(env *e) {
    cc_tl_test_state st;
    cc_tl_test_state_get(cc_core_test_tl(e->c), "r1", &st);
    return st;
}

static const char *tl_cursor(env *e) {
    static char buf[128];
    cc_tl_test_state st = tl_state(e);
    snprintf(buf, sizeof buf, "%s", st.cursor);
    return buf;
}

/* 本地缓存里有没有这条（在后台线程上查）：1 有，0 没有，-1 超时 */
typedef struct {
    const char *id;
    int found;
    int done;
} dbq;

static void on_worker_dbq(cc_tl *tl, void *u) {
    dbq *q = (dbq *)u;
    struct cc_db *db = cc_tl_test_db(tl);
    cc_db_msg m;
    int rc = db ? cc_db_msg_get(db, "r1", q->id, &m) : -1;
    if (rc == 0) cc_db_msg_clear(&m);
    q->found = rc == 0 ? 1 : 0;
    __atomic_store_n(&q->done, 1, __ATOMIC_RELEASE);
}

static int db_has(env *e, const char *id) {
    dbq q = { id, -1, 0 };
    cc_tl_test_on_worker(cc_core_test_tl(e->c), on_worker_dbq, &q);
    uint64_t end = cc_now_ms() + 8000;
    while (!__atomic_load_n(&q.done, __ATOMIC_ACQUIRE) && cc_now_ms() < end) cc_sleep_ms(2);
    return __atomic_load_n(&q.done, __ATOMIC_ACQUIRE) ? q.found : -1;
}

static uint32_t snap_flags(env *e) {
    const cc_timeline_view *v = cc_timeline_acquire(e->c, "r1");
    uint32_t f = v ? v->flags : 0xFFFFFFFFu;
    cc_timeline_release(v);
    return f;
}

/* ---------------------------------------------------------------- 打开 */

void test_tl_open_cache_then_server(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 8);
    seed_cache(e.dir, 1, 3, false);
    CHECK(env_login(&e));
    /* 未打开：翻页、跳转返回 0；非法参数返回 0 */
    CHECK_INT(cc_timeline_load_older(e.c, "r1"), 0);
    CHECK_INT(cc_timeline_jump(e.c, "r1", "m0001"), 0);
    CHECK_INT(cc_timeline_open(e.c, ""), 0);
    CHECK_INT(cc_timeline_open(e.c, NULL), 0);
    CHECK_INT(cc_timeline_open(NULL, "r1"), 0);
    /* 服务端慢：先看到缓存（source CACHE，STALE + LOADING） */
    S_SET(list_delay_ms, 400);
    cc_req r = cc_timeline_open(e.c, "r1");
    CHECK(r != 0);
    char ids[512];
    bool saw_cache = false;
    uint64_t end = cc_now_ms() + 3000;
    while (cc_now_ms() < end && !saw_cache) {
        const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
        if (v && v->source == CC_VIEW_SRC_CACHE) {
            saw_cache = v->count == 3 && (v->flags & CC_VIEW_STALE) && (v->flags & CC_VIEW_LOADING);
        }
        cc_timeline_release(v);
        cc_sleep_ms(2);
    }
    CHECK(saw_cache);
    CHECK(done_ok(&e, r));
    /* 缓存游标 m0003 不在满页（4..8）里：从游标补拉（带序号走 sync），连上 */
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3,4,5,6,7,8");
    CHECK_INT(s_get(&S.n_latest), 1);
    CHECK_INT(s_get(&S.n_sync), 1);
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->source == CC_VIEW_SRC_SERVER && !(v->flags & (CC_VIEW_STALE | CC_VIEW_LOADING)) && !v->has_more_before &&
          !v->has_more_after && v->error == 0 && v->validated_at_ms > 0);
    cc_timeline_release(v);
    cc_tl_test_state st = tl_state(&e);
    CHECK_INT(st.synced_seq, 8);
    CHECK_STR(st.cursor, "m0008");
    CHECK(st.db_ok);
    int i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"room_id\":\"r1\"") && strstr(e.ev[i].payload, "\"added\":5") &&
          strstr(e.ev[i].payload, "\"mode\":\"latest\""));
    /* 已写入缓存：关闭后重开，缓存最新 5 条是 4..8，服务端没变 → 一个请求就确认（游标在页内） */
    cc_timeline_close(e.c, "r1");
    CHECK(cc_timeline_acquire(e.c, "r1") == NULL);
    S_SET(list_delay_ms, 0);
    /* 服务端删掉了 6（不可见）：重开时对账删掉本地多出的行 */
    cc_mutex_lock(&S.mu);
    S.hidden[6] = true;
    cc_mutex_unlock(&S.mu);
    r = cc_timeline_open(e.c, "r1");
    CHECK(done_ok(&e, r));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "3,4,5,7,8"); /* 缓存 4..8 + 页 3,4,5,7,8（满页下界 3） */
    CHECK_INT(s_get(&S.n_sync), 1);
    /* 再开一次时缓存里已没有 6 */
    cc_timeline_close(e.c, "r1");
    S_SET(list_delay_ms, 300);
    r = cc_timeline_open(e.c, "r1");
    end = cc_now_ms() + 3000;
    bool cache_ok = false;
    while (cc_now_ms() < end && !cache_ok) {
        const cc_timeline_view *cv = cc_timeline_acquire(e.c, "r1");
        cache_ok = cv && cv->source == CC_VIEW_SRC_CACHE;
        cc_timeline_release(cv);
        if (!cache_ok) cc_sleep_ms(2);
    }
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK(cache_ok);
    CHECK(strstr(ids, ",6,") == NULL);
    CHECK(done_ok(&e, r));
    env_close(&e);
}

void test_tl_open_no_cache_and_short_page(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 3);
    CHECK(env_login(&e));
    cc_req r = cc_timeline_open(e.c, "r1");
    CHECK(done_ok(&e, r));
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3");
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && !v->has_more_before); /* 不满一页：没有更早的 */
    cc_timeline_release(v);
    /* 没有更早的：向前翻页不发请求 */
    r = cc_timeline_load_older(e.c, "r1");
    CHECK(done_ok(&e, r));
    CHECK_INT(s_get(&S.n_before), 0);
    /* 失败：窗口保留，error 记下，FAILED */
    cc_timeline_close(e.c, "r1");
    S_SET(list_fail, 1);
    r = cc_timeline_open(e.c, "r1");
    int i = wait_req(&e, r);
    CHECK(i >= 0 && e.ev[i].kind == CC_EV_FAILED && e.ev[i].code == 50001);
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count == 3 && v->source == CC_VIEW_SRC_CACHE && v->error == 50001 && !(v->flags & CC_VIEW_LOADING) &&
          (v->flags & CC_VIEW_STALE));
    cc_timeline_release(v);
    /* 重新打开（已打开时等于刷新）恢复 */
    r = cc_timeline_open(e.c, "r1");
    CHECK(done_ok(&e, r));
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->error == 0 && v->source == CC_VIEW_SRC_SERVER && !(v->flags & CC_VIEW_STALE));
    cc_timeline_release(v);
    env_close(&e);
}

/* 会话列表缓存里写一条 r1，带未读数 */
static void seed_chat_unread(const char *dir, int unread) {
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(dir, "u1", &db), 0);
    if (!db) return;
    char chat[256];
    snprintf(chat, sizeof chat, "{\"room_id\":\"r1\",\"room_type\":\"group\",\"name\":\"R\",\"unread_count\":%d}", unread);
    cc_db_chat_in in = { "r1", chat };
    CHECK_INT(cc_db_chats_replace(db, &in, 1, 1, NULL), 0);
    cc_db_close(db);
}

/* 打开首页按未读数取（未读 + 20，夹在 [页大小, 上限]），让第一条未读在首页里；向前翻页用自己的页大小 */
void test_tl_open_page_covers_unread(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 60);
    seed_chat_unread(e.dir, 3);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_chat_list_load_cached(e.c)));
    cc_tl_test_open_older(40, 4);   /* 页大小 5（env_open）、首页上限 40、向前翻页每页 4 */
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count == 23 && v->has_more_before);   /* 3 + 20 = 23：38..60 */
    cc_timeline_release(v);
    char ids[1024];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK(strncmp(ids, "38,39,", 6) == 0);
    /* 向前翻页每页 4：34..37 */
    CHECK(done_ok(&e, cc_timeline_load_older(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK(strncmp(ids, "34,35,36,37,38,", 15) == 0);
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count == 27 && v->has_more_before);   /* 满页（4）：还有更早的 */
    cc_timeline_release(v);
    cc_timeline_close(e.c, "r1");
    env_close(&e);

    /* 未读超过上限：首页取上限条数 */
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 60);
    seed_chat_unread(e.dir, 50);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_chat_list_load_cached(e.c)));
    cc_tl_test_open_older(40, 0);
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count == 40 && v->has_more_before);
    cc_timeline_release(v);
    cc_timeline_close(e.c, "r1");
    env_close(&e);

    /* 没有未读：仍按页大小 */
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 60);
    seed_chat_unread(e.dir, 0);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_chat_list_load_cached(e.c)));
    cc_tl_test_open_older(40, 0);
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count == 5);
    cc_timeline_release(v);
    cc_timeline_close(e.c, "r1");
    env_close(&e);
}

/* ---------------------------------------------------------------- 向前翻页 */

void test_tl_older_paging(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 23);
    CHECK(env_login(&e));
    cc_req r = cc_timeline_open(e.c, "r1");
    CHECK(done_ok(&e, r));
    char ids[512];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "19,20,21,22,23");
    /* 合并：连发两次只排一个 */
    cc_req a = cc_timeline_load_older(e.c, "r1");
    cc_req b = cc_timeline_load_older(e.c, "r1");
    CHECK(a != 0 && a == b);
    CHECK(done_ok(&e, a));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "14,15,16,17,18,19,20,21,22,23");
    for (int k = 0; k < 4; k++) CHECK(done_ok(&e, cc_timeline_load_older(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23");
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && !v->has_more_before && !(v->flags & CC_VIEW_LOADING_OLDER));
    cc_timeline_release(v);
    int before_reqs = s_get(&S.n_before);
    CHECK_INT(before_reqs, 4); /* 14..18、9..13、4..8、1..3（不满）；第 5 次 has_more 已为 false，不请求 */
    /* 更早的已写进缓存：重开后向前翻页先读本地 */
    cc_timeline_close(e.c, "r1");
    r = cc_timeline_open(e.c, "r1");
    CHECK(done_ok(&e, r));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "19,20,21,22,23");
    CHECK(done_ok(&e, cc_timeline_load_older(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "14,15,16,17,18,19,20,21,22,23");
    CHECK_INT(s_get(&S.n_before), before_reqs); /* 没有请求服务端 */
    env_close(&e);
}

void test_tl_older_failure_and_fallback(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 12);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    /* 失败：窗口不变、标志清掉、error 记下 */
    S_SET(list_fail, 1);
    cc_req r = cc_timeline_load_older(e.c, "r1");
    int i = wait_req(&e, r);
    CHECK(i >= 0 && e.ev[i].kind == CC_EV_FAILED && strstr(e.ev[i].payload, "\"kind\":\"server\""));
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "8,9,10,11,12");
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->error == 50001 && v->has_more_before && !(v->flags & CC_VIEW_LOADING_OLDER));
    cc_timeline_release(v);
    /* 重试成功，error 清零 */
    CHECK(done_ok(&e, cc_timeline_load_older(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "3,4,5,6,7,8,9,10,11,12");
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->error == 0);
    cc_timeline_release(v);
    /* 服务端不认识 before_id、退回最新页：不重复插入，判定没有更早的（不无限翻页） */
    S_SET(ignore_before, true);
    cc_timeline_close(e.c, "r1");
    /* 换一个没有缓存的起点：清掉缓存 */
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "8,9,10,11,12");
    /* 本地缓存里还有 3..7：先读本地 */
    CHECK(done_ok(&e, cc_timeline_load_older(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "3,4,5,6,7,8,9,10,11,12");
    r = cc_timeline_load_older(e.c, "r1"); /* 本地没有更早的：问服务端，得到最新页 */
    CHECK(done_ok(&e, r));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "3,4,5,6,7,8,9,10,11,12");
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && !v->has_more_before);
    cc_timeline_release(v);
    i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"added\":0"));
    env_close(&e);
}

/* ---------------------------------------------------------------- 跳转与向后翻页 */

void test_tl_jump_and_newer(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 30);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    char ids[512];
    /* 已在窗口里：不发请求 */
    cc_req r = cc_timeline_jump(e.c, "r1", "m0028");
    CHECK(done_ok(&e, r));
    int i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"in_window\":true"));
    CHECK_INT(s_get(&S.n_around), 0);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "26,27,28*,29,30");
    /* 不存在：not_found，窗口不变 */
    r = cc_timeline_jump(e.c, "r1", "m0999");
    i = wait_req(&e, r);
    CHECK(i >= 0 && e.ev[i].kind == CC_EV_FAILED && strstr(e.ev[i].payload, "\"kind\":\"not_found\""));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "26,27,28*,29,30");
    /* 远处：换成跳转窗口（前 2 条、后 2 条），RESET JUMP */
    int resets = count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_JUMP);
    r = cc_timeline_jump(e.c, "r1", "m0010");
    CHECK(done_ok(&e, r));
    CHECK_INT(count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_JUMP), resets + 1);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "8,9,10*,11,12");
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->has_more_before && v->has_more_after && v->anchor_id && strcmp(v->anchor_id, "m0010") == 0);
    cc_timeline_release(v);
    CHECK_INT(tl_state(&e).mode, 1);
    /* 向后翻页直到接回最新 */
    CHECK(done_ok(&e, cc_timeline_load_newer(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "8,9,10*,11,12,13,14,15,16,17");
    for (int k = 0; k < 4 && tl_state(&e).mode == 1; k++) CHECK(done_ok(&e, cc_timeline_load_newer(e.c, "r1")));
    CHECK_INT(tl_state(&e).mode, 0);
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && !v->has_more_after && v->count == 23 && v->has_more_before);
    cc_timeline_release(v);
    /* 已接回最新：没有更新的，向后翻页不请求 */
    int since = s_get(&S.n_since);
    CHECK(done_ok(&e, cc_timeline_load_newer(e.c, "r1")));
    CHECK_INT(s_get(&S.n_since), since);
    /* 跳转窗口与当前窗口重叠：并入，仍贴着最新 */
    r = cc_timeline_jump(e.c, "r1", "m0006");
    CHECK(done_ok(&e, r));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "4,5,6*,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30");
    CHECK_INT(tl_state(&e).mode, 0);
    /* 跳到最新附近（后面不满）：直接接回最新 */
    cc_timeline_close(e.c, "r1");
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(done_ok(&e, cc_timeline_jump(e.c, "r1", "m0012")));
    CHECK_INT(tl_state(&e).mode, 1);
    r = cc_timeline_jump(e.c, "r1", "m0029");
    CHECK(done_ok(&e, r));
    CHECK_INT(tl_state(&e).mode, 0);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "27,28,29*,30");
    /* 跳转窗口里再打开：回到最新（RESET LATEST） */
    CHECK(done_ok(&e, cc_timeline_jump(e.c, "r1", "m0005")));
    CHECK_INT(tl_state(&e).mode, 1);
    int lat = count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_LATEST);
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK_INT(count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_LATEST), lat + 1);
    CHECK_INT(tl_state(&e).mode, 0);
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->anchor_id == NULL && !v->has_more_after);
    cc_timeline_close(e.c, "r1");
    cc_timeline_release(v);
    env_close(&e);
}

void test_tl_window_limit(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    cc_tl_test_limits(5, 12, 0, 0, 0);
    S_SET(n, 40);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    for (int k = 0; k < 3; k++) CHECK(done_ok(&e, cc_timeline_load_older(e.c, "r1")));
    /* 向前超出上限：从新的一端截掉，进入跳转窗口 */
    char ids[512];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "21,22,23,24,25,26,27,28,29,30,31,32");
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->has_more_after && v->has_more_before && v->count == 12);
    cc_timeline_release(v);
    CHECK_INT(tl_state(&e).mode, 1);
    /* 向后翻：从旧的一端截掉；接回最新 */
    CHECK(done_ok(&e, cc_timeline_load_newer(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "26,27,28,29,30,31,32,33,34,35,36,37");
    CHECK(done_ok(&e, cc_timeline_load_newer(e.c, "r1")));
    CHECK(done_ok(&e, cc_timeline_load_newer(e.c, "r1")));
    CHECK_INT(tl_state(&e).mode, 0);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "29,30,31,32,33,34,35,36,37,38,39,40");
    env_close(&e);
}

/* ---------------------------------------------------------------- 迟到结果作废 */

void test_tl_late_results(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 20);
    CHECK(env_login(&e));
    /* 打开进行中关闭：结果作废（CANCELLED），快照不复活 */
    S_SET(list_delay_ms, 300);
    cc_req r = cc_timeline_open(e.c, "r1");
    cc_sleep_ms(80);
    cc_timeline_close(e.c, "r1");
    int i = wait_req(&e, r);
    CHECK(i >= 0 && e.ev[i].kind == CC_EV_FAILED && strstr(e.ev[i].payload, "\"kind\":\"cancelled\""));
    cc_sleep_ms(50);
    CHECK(cc_timeline_acquire(e.c, "r1") == NULL);
    /* 重复打开：前一次作废，后一次生效 */
    cc_req r1 = cc_timeline_open(e.c, "r1");
    cc_req r2 = cc_timeline_open(e.c, "r1");
    i = wait_req(&e, r1);
    CHECK(i >= 0 && e.ev[i].kind == CC_EV_FAILED);
    CHECK(done_ok(&e, r2));
    /* 向前翻页进行中跳转：翻页作废，窗口是跳转结果 */
    cc_req o = cc_timeline_load_older(e.c, "r1");
    cc_sleep_ms(80);
    cc_req j = cc_timeline_jump(e.c, "r1", "m0005");
    i = wait_req(&e, o);
    CHECK(i >= 0 && e.ev[i].kind == CC_EV_FAILED);
    CHECK(done_ok(&e, j));
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "3,4,5*,6,7");
    /* 排队中的翻页在重新打开后作废（之后的翻页重新提交、不复用旧请求号） */
    S_SET(list_delay_ms, 200);
    cc_req slow = cc_timeline_open(e.c, "r1");
    cc_req o2 = cc_timeline_load_older(e.c, "r1");
    cc_req r3 = cc_timeline_open(e.c, "r1");
    cc_req o3 = cc_timeline_load_older(e.c, "r1");
    CHECK(o3 != o2);
    CHECK(wait_req(&e, slow) >= 0);
    i = wait_req(&e, o2);
    CHECK(i >= 0 && e.ev[i].kind == CC_EV_FAILED);
    CHECK(done_ok(&e, r3));
    CHECK(done_ok(&e, o3));
    /* 退出登录：进行中的结果作废、快照撤下、之后不能再打开 */
    S_SET(list_delay_ms, 300);
    cc_req p = cc_timeline_load_older(e.c, "r1");
    cc_req lo = cc_auth_logout(e.c);
    CHECK(wait_req(&e, p) >= 0);
    CHECK(done_ok(&e, lo));
    CHECK(cc_timeline_acquire(e.c, "r1") == NULL);
    CHECK_INT(cc_timeline_open(e.c, "r1"), 0);
    CHECK_INT(cc_timeline_load_older(e.c, "r1"), 0);
    env_close(&e);
}

/* ---------------------------------------------------------------- 截断 */

typedef struct {
    int64_t cutoff;
    bool ok;
    volatile int done;
} cut_arg;

static void on_worker_cut(cc_tl *tl, void *u) {
    cut_arg *a = (cut_arg *)u;
    a->ok = cc_tl_apply_cutoff(tl, "r1", a->cutoff);
    __atomic_store_n(&a->done, 1, __ATOMIC_RELEASE);
}

void test_tl_cutoff(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 10);
    /* 会话列表缓存里的截断点：history_cleared_at = 消息 4 的时间 → 4 及更早的不显示（<= cutoff） */
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(e.dir, "u1", &db), 0);
    if (db) {
        char t[40], chat[256];
        msg_time(4, t, sizeof t);
        snprintf(chat, sizeof chat, "{\"room_id\":\"r1\",\"room_type\":\"group\",\"name\":\"R\",\"history_cleared_at\":\"%s\"}", t);
        cc_db_chat_in in = { "r1", chat };
        CHECK_INT(cc_db_chats_replace(db, &in, 1, 1, NULL), 0);
        cc_db_close(db);
    }
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_chat_list_load_cached(e.c)));
    cc_tl_test_limits(8, 0, 0, 0, 0);
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "5,6,7,8,9,10"); /* 服务端（模拟器不过滤）给了 3..10，客户端按截断点删掉 3、4 */
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->has_more_before); /* 满页 */
    cc_timeline_release(v);
    /* 挂点：截断点推进到消息 7 的时间（边界：7 删除、8 保留），has_more_before 置 false */
    char t7[40];
    msg_time(7, t7, sizeof t7);
    cut_arg a = { cc_db_time_us(t7), false, 0 };
    cc_tl_test_on_worker(cc_core_test_tl(e.c), on_worker_cut, &a);
    UNTIL(&e, __atomic_load_n(&a.done, __ATOMIC_ACQUIRE), 8000);
    CHECK(a.ok);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "8,9,10");
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && !v->has_more_before);
    cc_timeline_release(v);
    /* 截断点比消息 8 早 1 微秒：8 保留 */
    char t8[40];
    msg_time(8, t8, sizeof t8);
    cut_arg b = { cc_db_time_us(t8) - 1, false, 0 };
    cc_tl_test_on_worker(cc_core_test_tl(e.c), on_worker_cut, &b);
    UNTIL(&e, __atomic_load_n(&b.done, __ATOMIC_ACQUIRE), 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "8,9,10");
    /* 向前翻页：没有更早的，不请求 */
    int before = s_get(&S.n_before);
    CHECK(done_ok(&e, cc_timeline_load_older(e.c, "r1")));
    CHECK_INT(s_get(&S.n_before), before);
    /* 没打开的会话：挂点返回 false */
    cut_arg c2 = { 1, true, 0 };
    cc_timeline_close(e.c, "r1");
    cc_tl_test_on_worker(cc_core_test_tl(e.c), on_worker_cut, &c2);
    UNTIL(&e, __atomic_load_n(&c2.done, __ATOMIC_ACQUIRE), 8000);
    CHECK(!c2.ok);
    env_close(&e);
}

/* ---------------------------------------------------------------- 实时、缺口、补拉 */

static bool wait_synced(env *e, int ms) {
    UNTIL(e, tl_state(e).synced && !(snap_flags(e) & (CC_VIEW_LOADING | CC_VIEW_STALE)), ms);
    return tl_state(e).synced;
}

static bool ws_up(env *e) {
    CHECK_INT(cc_ws_start(e->c), 0);
    UNTIL(e, w_authed() >= 1, 5000);
    return w_authed() >= 1;
}

/* 已让服务端断开（W.drop）：催客户端重连（每 300 ms 最多一次，避免把刚连上的又断掉），等到第 want 个连接鉴权、客户端就绪 */
static void ws_bounce(env *e, int want) {
    uint64_t end = cc_now_ms() + 8000, last = 0;
    while (w_authed() < want && cc_now_ms() < end) {
        pump(e);
        if (cc_now_ms() - last >= 300) {
            cc_ws_reconnect_now(e->c, CC_WS_NOW_RESUMED);
            last = cc_now_ms();
        }
        cc_sleep_ms(5);
    }
    CHECK(w_authed() >= want);
    cc_ws_status st;
    UNTIL(e, (cc_ws_status_get(e->c, CC_WS_SESSION, &st), st.state == CC_WS_STATE_READY), 8000);
}

void test_tl_realtime_and_seq_gap(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    S_SET(n, 10);
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(wait_synced(&e, 8000));
    char ids[512];
    /* 连续的序号：直接并入、写缓存、推 INCOMING、游标前进 */
    int inc = count_ev(&e, CC_EV_TIMELINE_INCOMING, -1);
    S_SET(n, 11);
    w_push_msg(11, true);
    UNTIL(&e, tl_state(&e).count == 6, 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10,11");
    CHECK(count_ev(&e, CC_EV_TIMELINE_INCOMING, -1) > inc);
    CHECK_INT(tl_state(&e).synced_seq, 11);
    CHECK_STR(tl_cursor(&e), "m0011");
    int sync0 = s_get(&S.n_sync);
    /* 重复推送：不重复 */
    w_push_msg(11, true);
    cc_sleep_ms(100);
    pump(&e);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10,11");
    /* 跳号：13 先到（12 漏了）→ 13 标缺口，排 sync 补拉，补齐后清缺口 */
    S_SET(list_delay_ms, 0);
    cc_mutex_lock(&S.mu);
    S.n = 13;
    S.sync_fail = 1; /* 第一次补拉失败：缺口保留 */
    cc_mutex_unlock(&S.mu);
    w_push_msg(13, true);
    UNTIL(&e, s_get(&S.n_sync) >= sync0 + 1 && !(snap_flags(&e) & CC_VIEW_LOADING), 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10,11|13");
    CHECK_INT(tl_state(&e).synced_seq, 11);
    CHECK_INT(tl_state(&e).fails, 1);
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->error != 0);
    cc_timeline_release(v);
    /* WS 重新就绪时补拉不受退避限制 */
    cc_mutex_lock(&W.mu);
    W.drop = 1;
    cc_mutex_unlock(&W.mu);
    ws_bounce(&e, 2);
    CHECK(w_authed() >= 2);
    UNTIL(&e, tl_state(&e).synced_seq == 13 && wait_synced(&e, 0), 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10,11,12,13");
    CHECK_INT(tl_state(&e).synced_seq, 13);
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->error == 0);
    cc_timeline_release(v);
    /* 乱序：15 先于 14 到（都在服务端）；15 触发补拉，补齐后顺序正确、无缺口 */
    S_SET(n, 15);
    w_push_msg(15, true);
    w_push_msg(14, true);
    UNTIL(&e, tl_state(&e).count == 10 && tl_state(&e).synced_seq == 15 && !(snap_flags(&e) & CC_VIEW_LOADING), 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10,11,12,13,14,15");
    /* 关闭后再开：缓存里 6..15 连续（13 是补拉后写的） */
    cc_timeline_close(e.c, "r1");
    S_SET(list_delay_ms, 300);
    cc_req r = cc_timeline_open(e.c, "r1");
    bool cached = false;
    uint64_t end = cc_now_ms() + 3000;
    while (!cached && cc_now_ms() < end) {
        const cc_timeline_view *cv = cc_timeline_acquire(e.c, "r1");
        cached = cv && cv->source == CC_VIEW_SRC_CACHE;
        cc_timeline_release(cv);
        if (!cached) cc_sleep_ms(2);
    }
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK(cached);
    CHECK_STR(ids, "11,12,13,14,15");
    CHECK(done_ok(&e, r));
    /* 没打开的会话的推送：不处理（不进队列） */
    cc_timeline_close(e.c, "r1");
    w_push_msg(16, true);
    cc_sleep_ms(100);
    pump(&e);
    CHECK(cc_timeline_acquire(e.c, "r1") == NULL);
    env_close(&e);
}

/* 017：补拉页里有解析不了的消息——不静默推进 synced_seq，退避重试，同一位置超限后才放弃并记 WARN */
static int find_log_file(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)size;
    if (!is_dir && strncmp(name, "chatly-", 7) == 0) snprintf((char *)user, 128, "%s", name);
    return 0;
}

void test_tl_catchup_undecodable(void) {
    char logdir[1024];
    cc_log_close();
    snprintf(logdir, sizeof logdir, "%s" SEP ".." SEP "tl-seq-log-test", t_fixtures_dir);
    cc_path_remove_tree(logdir);
    CHECK_INT(cc_path_mkdirs(logdir), 0);
    CHECK_INT(cc_log_open(logdir), 0);
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        cc_log_close();
        return;
    }
    cc_tl_test_drop_retries(2); /* 第 1、2 次失败重试，第 3 次放弃 */
    S_SET(n, 10);
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(wait_synced(&e, 8000));
    CHECK_INT(tl_state(&e).synced_seq, 10);
    int sync0 = s_get(&S.n_sync);
    /* 11..14 在服务端，12 的 created_at 坏了；14 经实时推送先到 → 跳号补拉 */
    cc_mutex_lock(&S.mu);
    S.n = 14;
    S.bad[12] = true;
    cc_mutex_unlock(&S.mu);
    w_push_msg(14, true);
    UNTIL(&e, s_get(&S.n_sync) >= sync0 + 1 && !(snap_flags(&e) & CC_VIEW_LOADING) && tl_state(&e).drop_n == 1, 8000);
    CHECK_INT(tl_state(&e).synced_seq, 10); /* 不越过失败序号 12（只能推进到 11，但这一轮整页不并入） */
    CHECK_INT(tl_state(&e).fails, 1);       /* 走退避 */
    CHECK_INT(tl_state(&e).drop_n, 1);
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->error != 0);
    cc_timeline_release(v);
    char ids[512];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10|14"); /* 14 是实时帧带缺口标记，没有因补拉越过 12 */
    /* 重连补拉不受退避限制：第 2 次仍失败，第 3 次放弃 */
    cc_mutex_lock(&W.mu);
    W.drop = 1;
    cc_mutex_unlock(&W.mu);
    ws_bounce(&e, 2);
    UNTIL(&e, tl_state(&e).drop_n == 2 && !(snap_flags(&e) & CC_VIEW_LOADING), 8000);
    CHECK_INT(tl_state(&e).synced_seq, 10);
    cc_mutex_lock(&W.mu);
    W.drop = 1;
    cc_mutex_unlock(&W.mu);
    ws_bounce(&e, 3);
    UNTIL(&e, tl_state(&e).synced_seq == 14 && wait_synced(&e, 0), 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10,11,13,14"); /* 12 补不回来，其余并入 */
    CHECK_INT(tl_state(&e).drop_n, 0);
    CHECK_INT(tl_state(&e).fails, 0);
    /* 正常页不受影响：之后的消息照常连续推进 */
    S_SET(n, 15);
    w_push_msg(15, true);
    UNTIL(&e, tl_state(&e).synced_seq == 15, 8000);
    CHECK_INT(tl_state(&e).drop_n, 0);
    env_close(&e);
    cc_log_close();
    char name[128] = "";
    cc_dir_list(logdir, find_log_file, name);
    CHECK(name[0] != 0);
    char path[1300];
    snprintf(path, sizeof path, "%s" SEP "%s", logdir, name);
    char *data = NULL;
    size_t len = 0;
    CHECK_INT(cc_file_read_all(path, 0, &data, &len), 0);
    if (data) {
        CHECK(strstr(data, "undecodable message(s) room=r1 seq=(10,14] attempt=1") != NULL);
        CHECK(strstr(data, "attempt=2") != NULL);
        CHECK(strstr(data, "giving up undecodable message(s) room=r1 from_seq=12") != NULL);
        CHECK(strstr(data, "not-a-time") == NULL); /* 日志不含消息内容 */
        free(data);
    }
}

void test_tl_reconnect_overflow(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    cc_tl_test_limits(5, 0, 2, 30, 5); /* 补拉最多 2 页、每页 5 个序号；积压阈值 30 */
    S_SET(n, 10);
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(wait_synced(&e, 8000));
    CHECK(done_ok(&e, cc_timeline_load_older(e.c, "r1")));
    char ids[512];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3,4,5,6,7,8,9,10");
    /* 断线期间来了 8 条（在 2 页 × 5 之内）：多页补拉补齐，保留窗口 */
    S_SET(n, 18);
    int sync0 = s_get(&S.n_sync);
    cc_mutex_lock(&W.mu);
    W.drop = 1;
    cc_mutex_unlock(&W.mu);
    ws_bounce(&e, 2);
    CHECK(wait_synced(&e, 8000));
    UNTIL(&e, tl_state(&e).synced_seq == 18, 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18");
    CHECK_INT(s_get(&S.n_sync) - sync0, 2);
    /* 断线期间来了 12 条（超过 2 页）：只保留最新一页，RESET RELOAD */
    int reloads = count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD);
    S_SET(n, 30);
    cc_mutex_lock(&W.mu);
    W.drop = 1;
    cc_mutex_unlock(&W.mu);
    ws_bounce(&e, 3);
    UNTIL(&e, count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD) > reloads, 8000);
    CHECK(wait_synced(&e, 8000));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "26,27,28,29,30");
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->has_more_before && !v->has_more_after);
    cc_timeline_release(v);
    CHECK_INT(tl_state(&e).synced_seq, 30);
    /* 积压超过阈值：第一页就判定，不逐页追 */
    S_SET(n, 70);
    sync0 = s_get(&S.n_sync);
    reloads = count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD);
    cc_mutex_lock(&W.mu);
    W.drop = 1;
    cc_mutex_unlock(&W.mu);
    ws_bounce(&e, 4);
    UNTIL(&e, count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD) > reloads, 8000);
    CHECK(wait_synced(&e, 8000));
    CHECK_INT(s_get(&S.n_sync) - sync0, 1);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "66,67,68,69,70");
    env_close(&e);
}

void test_tl_since_fallback(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    cc_tl_test_limits(5, 0, 3, 0, 0);
    S_SET(n, 10);
    S_SET(sync_on, false); /* 旧服务端：/messages/sync 404 */
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(wait_synced(&e, 8000));
    S_SET(n, 22);
    int since0 = s_get(&S.n_since);
    cc_mutex_lock(&W.mu);
    W.drop = 1;
    cc_mutex_unlock(&W.mu);
    ws_bounce(&e, 2);
    UNTIL(&e, tl_state(&e).synced && tl_state(&e).count == 17, 8000);
    char ids[512];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22");
    CHECK(cc_tl_test_sync_unsupported(cc_core_test_tl(e.c)));
    CHECK_INT(s_get(&S.n_since) - since0, 3); /* 11..15、16..20、21..22（不满） */
    CHECK_STR(tl_cursor(&e), "m0022");
    /* 超过页数（3 页 × 5）：重载最新页 */
    S_SET(n, 40);
    int reloads = count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD);
    cc_mutex_lock(&W.mu);
    W.drop = 1;
    cc_mutex_unlock(&W.mu);
    ws_bounce(&e, 3);
    UNTIL(&e, count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD) > reloads, 8000);
    CHECK(wait_synced(&e, 8000));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "36,37,38,39,40");
    env_close(&e);
}

void test_tl_unsynced_gap_noseq(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    S_SET(seq_on, false); /* 消息没有序号：按连接确认判断缺口，补拉走 since_id */
    S_SET(n, 10);
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(wait_synced(&e, 8000));
    CHECK_INT(tl_state(&e).synced_seq, -1);
    char ids[256];
    /* 已确认的连接上：无序号的实时消息并入、不标缺口，但游标不前进（017 FR-023） */
    S_SET(n, 11);
    w_push_msg(11, false);
    UNTIL(&e, tl_state(&e).count == 6, 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10,11");
    CHECK_STR(tl_cursor(&e), "m0010");
    /* 重连后补拉失败：这条连接没确认，新消息标缺口、不写缓存 */
    cc_mutex_lock(&S.mu);
    S.n = 14;
    S.list_fail = 1;
    cc_mutex_unlock(&S.mu);
    cc_mutex_lock(&W.mu);
    W.drop = 1;
    cc_mutex_unlock(&W.mu);
    ws_bounce(&e, 2);
    UNTIL(&e, tl_state(&e).fails == 1, 8000);
    CHECK(!tl_state(&e).synced);
    w_push_msg(14, false);
    UNTIL(&e, tl_state(&e).count == 7, 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10,11|14");
    CHECK(snap_flags(&e) & CC_VIEW_STALE);
    /* 缓存：已确认连接上的 11 写了，未确认连接上的 14 没写 */
    CHECK_INT(db_has(&e, "m0011"), 1);
    CHECK_INT(db_has(&e, "m0014"), 0);
    /* 退避期内再来一条（重复的不算新缺口）：不立即重试 */
    int since0 = s_get(&S.n_since);
    w_push_msg(14, false);
    cc_sleep_ms(150);
    pump(&e);
    CHECK_INT(s_get(&S.n_since), since0);
    /* 退避到点：没有新消息也自动重试（复核 L1），补齐、清缺口、游标前进 */
    UNTIL(&e, tl_state(&e).synced && tl_state(&e).count == 9, 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10,11,12,13,14");
    CHECK_STR(tl_cursor(&e), "m0014");
    CHECK(!(snap_flags(&e) & CC_VIEW_STALE));
    CHECK_INT(db_has(&e, "m0014"), 1); /* 补拉成功后连同补齐的一起写 */
    CHECK_INT(db_has(&e, "m0012"), 1);
    /* 已确认的连接上：无序号的实时消息并入，游标不前进（017 FR-023） */
    S_SET(n, 15);
    w_push_msg(15, false);
    UNTIL(&e, tl_state(&e).count == 10, 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10,11,12,13,14,15");
    CHECK_STR(tl_cursor(&e), "m0014");
    env_close(&e);
}

/* 多个会话：互不影响；打开超过 16 个时最久没用的自动关闭 */
void test_tl_rooms(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 6);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    /* 别的会话失败（假服务端只认 r1）：r1 的窗口不受影响 */
    cc_req r = cc_timeline_open(e.c, "x1");
    int i = wait_req(&e, r);
    CHECK(i >= 0 && e.ev[i].kind == CC_EV_FAILED);
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "2,3,4,5,6");
    struct cc_tl *tl = cc_core_test_tl(e.c);
    CHECK(cc_tl_is_open(tl, "x1"));
    for (int k = 2; k <= 16; k++) {
        char room[16];
        snprintf(room, sizeof room, "x%d", k);
        CHECK(cc_timeline_open(e.c, room) != 0);
    }
    /* 第 17 个：最久没用的 x1 被关闭（r1 在 x1 之后被界面 acquire 过，复核 M3） */
    CHECK(!cc_tl_is_open(tl, "x1"));
    CHECK(cc_tl_is_open(tl, "r1") && cc_tl_is_open(tl, "x16"));
    CHECK_INT(cc_timeline_load_older(e.c, "x1"), 0);
    /* 重新打开 x1：r1 刚被 acquire 过，挤掉的是最久没用的 x2 */
    ids_of(e.c, ids, sizeof ids, NULL);
    r = cc_timeline_open(e.c, "x1");
    CHECK(wait_req(&e, r) >= 0);
    CHECK(!cc_tl_is_open(tl, "x2"));
    CHECK(cc_tl_is_open(tl, "r1"));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "2,3,4,5,6");
    cc_timeline_close(e.c, "x1");
    for (int k = 3; k <= 16; k++) {
        char room[16];
        snprintf(room, sizeof room, "x%d", k);
        cc_timeline_close(e.c, room);
    }
    env_close(&e);
}

void test_tl_open_gap_catchup_fail(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 20);
    seed_cache(e.dir, 1, 4, false);
    S_SET(sync_fail, 1); /* 缓存 1..4，最新页 16..20，补拉失败 */
    CHECK(env_login(&e));
    cc_req r = cc_timeline_open(e.c, "r1");
    CHECK(done_ok(&e, r));
    int i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"gap\":true"));
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3,4|16,17,18,19,20");
    CHECK_STR(tl_cursor(&e), "m0004");
    CHECK(!tl_state(&e).synced);
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->error != 0 && (v->flags & CC_VIEW_STALE));
    cc_timeline_release(v);
    /* 再打开（刷新）：从缓存游标补齐（20 条在 sync 页 20 内） */
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20");
    CHECK(tl_state(&e).synced);
    /* 补拉超页：只保留最新页 */
    cc_timeline_close(e.c, "r1");
    env_close(&e);

    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    cc_tl_test_limits(5, 0, 2, 0, 5);
    S_SET(n, 40);
    seed_cache(e.dir, 1, 4, false);
    CHECK(env_login(&e));
    r = cc_timeline_open(e.c, "r1");
    CHECK(done_ok(&e, r));
    i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"reset\":true"));
    CHECK_INT(count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD), 1);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "36,37,38,39,40");
    /* 缓存被最新页整体替换：旧的 1..4 不再出现 */
    cc_timeline_close(e.c, "r1");
    S_SET(list_fail, 1);
    r = cc_timeline_open(e.c, "r1");
    CHECK(wait_req(&e, r) >= 0);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "36,37,38,39,40");
    env_close(&e);
}

/* ---------------------------------------------------------------- 编辑推送与挂点 */

typedef struct {
    int step;
    bool r1, r2, r3, r4, r5;
    volatile int done;
} hook_arg;

static void on_worker_hooks(cc_tl *tl, void *u) {
    hook_arg *a = (hook_arg *)u;
    char t[40], j[400];
    if (a->step == 0) {
        msg_time(30, t, sizeof t);
        snprintf(j, sizeof j,
                 "{\"id\":\"local-11111111-1111-4111-8111-111111111111\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"content\":\"hola\","
                 "\"message_type\":\"text\",\"created_at\":\"%s\"}",
                 t);
        a->r1 = cc_tl_hook_local(tl, "r1", "local-11111111-1111-4111-8111-111111111111", CC_DELIVERY_SENDING, j);
        a->r2 = !cc_tl_hook_local(tl, "r1", "bad-id", CC_DELIVERY_SENDING, j);
        a->r3 = !cc_tl_hook_local(tl, "zz", "local-11111111-1111-4111-8111-111111111111", CC_DELIVERY_SENDING, j);
    } else if (a->step == 1) {
        cc_mutex_lock(&S.mu);
        msg_json(6, j, sizeof j);
        cc_mutex_unlock(&S.mu);
        a->r1 = cc_tl_hook_confirm(tl, "r1", "local-11111111-1111-4111-8111-111111111111", j);
    } else if (a->step == 2) {
        snprintf(j, sizeof j,
                 "{\"id\":\"m0003\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"\",\"is_deleted\":true,"
                 "\"message_type\":\"text\",\"created_at\":\"2026-12-07T00:00:03.000000Z\",\"room_seq\":3}");
        a->r1 = cc_tl_hook_replace(tl, "r1", j);
        snprintf(j, sizeof j,
                 "{\"id\":\"m0099\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"content\":\"x\",\"message_type\":\"text\","
                 "\"created_at\":\"2026-12-07T00:00:03.000000Z\"}");
        a->r2 = !cc_tl_hook_replace(tl, "r1", j);
        const char *ids[2] = { "m0002", "m0777" };
        a->r3 = cc_tl_hook_remove(tl, "r1", ids, 2);
        a->r4 = !cc_tl_hook_remove(tl, "r1", ids + 1, 1);
    }
    __atomic_store_n(&a->done, 1, __ATOMIC_RELEASE);
}

static void run_hook(env *e, hook_arg *a, int step) {
    a->step = step;
    __atomic_store_n(&a->done, 0, __ATOMIC_RELEASE);
    cc_tl_test_on_worker(cc_core_test_tl(e->c), on_worker_hooks, a);
    UNTIL(e, __atomic_load_n(&a->done, __ATOMIC_ACQUIRE), 8000);
}

void test_tl_edit_and_hooks(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    S_SET(n, 5);
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(wait_synced(&e, 8000));
    /* 编辑推送：改正文与 is_edited，缓存同步改 */
    w_send("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m0004\",\"update_type\":\"edited\",\"content\":\"nuevo\","
           "\"edited_at\":\"2026-12-07T01:00:00Z\",\"is_deleted\":false}");
    bool edited = false;
    uint64_t end = cc_now_ms() + 3000;
    while (!edited && cc_now_ms() < end) {
        pump(&e);
        const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
        for (size_t i = 0; v && i < v->count; i++)
            if (v->items[i].msg.id && !strcmp(v->items[i].msg.id, "m0004"))
                edited = v->items[i].msg.is_edited && v->items[i].msg.content && !strcmp(v->items[i].msg.content, "nuevo");
        cc_timeline_release(v);
        if (!edited) cc_sleep_ms(3);
    }
    CHECK(edited);
    /* deleted 类的更新归 T084：时间线不动 */
    w_send("{\"type\":\"message_update\",\"room_id\":\"r1\",\"message_id\":\"m0005\",\"update_type\":\"deleted\",\"is_deleted\":true}");
    cc_sleep_ms(100);
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3,4,5");
    /* 挂点：本地待发行、回执、替换、删除 */
    hook_arg a;
    memset(&a, 0, sizeof a);
    run_hook(&e, &a, 0);
    CHECK(a.r1 && a.r2 && a.r3);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3,4,5,local-11111111-1111-4111-8111-111111111111");
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->pending == 1 && v->items[5].delivery == CC_DELIVERY_SENDING && v->items[5].local_id);
    cc_timeline_release(v);
    S_SET(n, 6);
    run_hook(&e, &a, 1);
    CHECK(a.r1);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3,4,5,6");
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->pending == 0 && v->items[5].local_id &&
          !strcmp(v->items[5].local_id, "local-11111111-1111-4111-8111-111111111111"));
    cc_timeline_release(v);
    CHECK_INT(tl_state(&e).synced_seq, 6);
    run_hook(&e, &a, 2);
    CHECK(a.r1 && a.r2 && a.r3 && a.r4);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,3,4,5,6");
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->items[1].msg.is_deleted);
    cc_timeline_release(v);
    env_close(&e);
}

void test_tl_normalize_ws(void) {
    const char *in = "{\"type\":\"message\",\"id\":\"m1\",\"message_id\":\"m1\",\"room_id\":\"r1\",\"sender_id\":\"u2\","
                     "\"content\":\"hi\",\"timestamp\":\"2026-12-07T00:00:01.5Z\",\"room_seq\":7}";
    char *o = cc_tl_normalize_ws_message(in, strlen(in));
    CHECK(o != NULL);
    if (o) {
        CHECK(strstr(o, "\"type\"") == NULL);
        CHECK(strstr(o, "\"timestamp\"") == NULL);
        CHECK(strstr(o, "\"message_id\"") == NULL);
        CHECK(strstr(o, "\"created_at\":\"2026-12-07T00:00:01.5Z\"") != NULL);
        CHECK(strstr(o, "\"room_seq\":7") != NULL);
        CHECK(strstr(o, "\"is_deleted\":false") != NULL);
        CHECK(strstr(o, "\"id\":\"m1\"") != NULL);
    }
    free(o);
    /* 只有 message_id 也行；缺 room_id / sender_id、不是对象：NULL */
    const char *b = "{\"type\":\"message\",\"message_id\":\"m2\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"timestamp\":\"x\"}";
    o = cc_tl_normalize_ws_message(b, strlen(b));
    CHECK(o && strstr(o, "\"id\":\"m2\""));
    free(o);
    CHECK(cc_tl_normalize_ws_message("{\"id\":\"m1\",\"sender_id\":\"u\"}", 30) == NULL);
    CHECK(cc_tl_normalize_ws_message("{\"id\":\"m1\",\"room_id\":\"r\"}", 28) == NULL);
    CHECK(cc_tl_normalize_ws_message("[1]", 3) == NULL);
    CHECK(cc_tl_normalize_ws_message(NULL, 0) == NULL);
}

/* 服务端最新页为空（全部对本人不可见）而本地有缓存：页不满即视为连续，不从游标补拉，也不标缺口 */
void test_tl_open_empty_page(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 3);
    seed_cache(e.dir, 1, 3, false);
    cc_mutex_lock(&S.mu);
    for (int i = 1; i <= 3; i++) S.hidden[i] = true;
    cc_mutex_unlock(&S.mu);
    CHECK(env_login(&e));
    cc_req r = cc_timeline_open(e.c, "r1");
    CHECK(done_ok(&e, r));
    int i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"gap\":false"));
    CHECK_INT(s_get(&S.n_latest), 1);
    CHECK_INT(s_get(&S.n_sync), 0);
    CHECK_INT(s_get(&S.n_since), 0);
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->source == CC_VIEW_SRC_SERVER && !v->has_more_before);
    cc_timeline_release(v);
    /* 复核 M5：空页可信（不是 relay_only）→ 窗口与缓存一起清空，推 RESET RELOAD */
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "");
    CHECK_INT(count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD), 1);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"reset\":true"));
    CHECK_INT(db_has(&e, "m0001"), 0);
    CHECK_INT(db_has(&e, "m0003"), 0);
    env_close(&e);
}

/* 跳转窗口（DETACHED）上的实时消息：只推 INCOMING，不并入窗口；回到最新后才看到 */
void test_tl_detached_incoming(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    S_SET(n, 30);
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(wait_synced(&e, 8000));
    CHECK(done_ok(&e, cc_timeline_jump(e.c, "r1", "m0010")));
    CHECK_INT(tl_state(&e).mode, 1);
    char ids[512];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "8,9,10*,11,12");
    int inc = count_ev(&e, CC_EV_TIMELINE_INCOMING, -1);
    S_SET(n, 31);
    w_push_msg(31, true);
    UNTIL(&e, count_ev(&e, CC_EV_TIMELINE_INCOMING, -1) > inc, 8000);
    CHECK(count_ev(&e, CC_EV_TIMELINE_INCOMING, -1) > inc);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "8,9,10*,11,12");
    CHECK_INT(tl_state(&e).mode, 1);
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK_INT(tl_state(&e).mode, 0);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK(strstr(ids, "30,31") != NULL);
    env_close(&e);
}

/* ---------------------------------------------------------------- T081 复核修复 */

/* 后台线程上睡 *u 毫秒：占住它，之后提交的命令都在排队 */
static void on_worker_sleep(cc_tl *tl, void *u) {
    (void)tl;
    cc_sleep_ms((uint32_t)*(const int *)u);
}

static bool is_failed_cancelled(env *e, cc_req req) {
    int i = wait_req(e, req);
    return i >= 0 && e->ev[i].kind == CC_EV_FAILED && strstr(e->ev[i].payload, "\"kind\":\"cancelled\"") != NULL;
}

/* H1：跳转结果与窗口重叠（并入、仍贴着最新）后向前翻页，不在缓存里留空洞；重开后翻页中间不丢消息 */
void test_tl_r_jump_overlap_no_hole(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 30);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    char ids[512];
    /* around 22..26 与窗口 26..30 重叠：并入（22..25 不在缓存里） */
    CHECK(done_ok(&e, cc_timeline_jump(e.c, "r1", "m0024")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "22,23,24*,25,26,27,28,29,30");
    CHECK_INT(tl_state(&e).mode, 0);
    /* 向前翻页：锚点 22 不在缓存里 → 结果不写缓存 */
    CHECK(done_ok(&e, cc_timeline_load_older(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "17,18,19,20,21,22,23,24*,25,26,27,28,29,30");
    CHECK_INT(db_has(&e, "m0017"), 0);
    CHECK_INT(db_has(&e, "m0021"), 0);
    /* 关闭重开再向前翻页：接着缓存最旧一条（26）往前，21..25 不丢 */
    cc_timeline_close(e.c, "r1");
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(done_ok(&e, cc_timeline_load_older(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "21,22,23,24,25,26,27,28,29,30");
    env_close(&e);
}

/* M1：排队中的翻页被 cc_cancel 取消后，合并槽不再指向它 */
void test_tl_r_cancel_queued_older(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 20);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    int ms = 300;
    cc_tl_test_on_worker(cc_core_test_tl(e.c), on_worker_sleep, &ms);
    cc_req o = cc_timeline_load_older(e.c, "r1");
    CHECK(o != 0);
    CHECK_INT(cc_timeline_load_older(e.c, "r1"), o); /* 排队中：合并 */
    CHECK(cc_cancel(e.c, o));
    CHECK(is_failed_cancelled(&e, o));
    cc_req o2 = cc_timeline_load_older(e.c, "r1");
    CHECK(o2 != 0 && o2 != o);
    CHECK(done_ok(&e, o2));
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "11,12,13,14,15,16,17,18,19,20");
    env_close(&e);
}

/* M2：被取代的翻页 / 刷新设的 loading 位不残留在之后发布的快照里 */
void test_tl_r_superseded_loading(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    const uint32_t busy = CC_VIEW_LOADING | CC_VIEW_LOADING_OLDER | CC_VIEW_LOADING_NEWER;
    S_SET(n, 20);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    S_SET(list_delay_ms, 300);
    /* 向前翻页进行中跳到窗口内的消息 */
    cc_req o = cc_timeline_load_older(e.c, "r1");
    cc_sleep_ms(80);
    cc_req j = cc_timeline_jump(e.c, "r1", "m0018");
    CHECK(is_failed_cancelled(&e, o));
    CHECK(done_ok(&e, j));
    CHECK_INT(snap_flags(&e) & busy, 0);
    /* 刷新（再次打开）进行中跳到窗口内的消息 */
    cc_req op = cc_timeline_open(e.c, "r1");
    cc_sleep_ms(80);
    j = cc_timeline_jump(e.c, "r1", "m0019");
    CHECK(is_failed_cancelled(&e, op));
    CHECK(done_ok(&e, j));
    CHECK_INT(snap_flags(&e) & busy, 0);
    /* 跳转窗口上向后翻页进行中跳到窗口内的消息 */
    S_SET(list_delay_ms, 0);
    CHECK(done_ok(&e, cc_timeline_jump(e.c, "r1", "m0005")));
    CHECK_INT(tl_state(&e).mode, 1);
    S_SET(list_delay_ms, 300);
    cc_req nw = cc_timeline_load_newer(e.c, "r1");
    cc_sleep_ms(80);
    j = cc_timeline_jump(e.c, "r1", "m0006");
    CHECK(is_failed_cancelled(&e, nw));
    CHECK(done_ok(&e, j));
    CHECK_INT(snap_flags(&e) & busy, 0);
    env_close(&e);
}

/* 切会话：旧会话的打开请求还在等网络时关闭它，新会话（本地缓存）的首屏不能排在它后面（后台线程只有一条）。
 * 反馈 2026-12-15：Windows 在会话间切换，历史消息要等一会才显示 */
void test_tl_close_cancels_inflight_open(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 8);
    seed_cache(e.dir, 1, 3, false);
    CHECK(env_login(&e));
    S_SET(list_delay_ms, 2500);
    CHECK(cc_timeline_open(e.c, "r2") != 0);   /* 旧会话：没有缓存，服务端慢 */
    cc_sleep_ms(150);                          /* 让后台线程进入它的网络请求 */
    cc_timeline_close(e.c, "r2");
    uint64_t t0 = cc_now_ms();
    CHECK(cc_timeline_open(e.c, "r1") != 0);   /* 新会话：缓存里有 3 条 */
    bool saw_cache = false;
    while (cc_now_ms() < t0 + 6000 && !saw_cache) {
        const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
        saw_cache = v && v->count == 3;
        cc_timeline_release(v);
        cc_sleep_ms(2);
    }
    uint64_t took = cc_now_ms() - t0;
    CHECK(saw_cache);
    CHECK(took < 1500);   /* 不取消时要等旧请求的 2500ms 走完 */
    S_SET(list_delay_ms, 0);
    env_close(&e);
}

/* M3：LRU 按界面实际在用的会话（acquire 刷新）；被关闭的撤快照、推 RESET CLOSED；仍打开的快照不被 hub 淘汰 */
void test_tl_r_lru_follows_view(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 6);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    struct cc_tl *tl = cc_core_test_tl(e.c);
    char ids[256];
    for (int k = 1; k <= 16; k++) {
        ids_of(e.c, ids, sizeof ids, NULL); /* 界面一直在看 r1 */
        char room[16];
        snprintf(room, sizeof room, "x%d", k);
        cc_req r = cc_timeline_open(e.c, room);
        CHECK(wait_req(&e, r) >= 0);
    }
    CHECK(cc_tl_is_open(tl, "r1"));
    CHECK(!cc_tl_is_open(tl, "x1"));
    CHECK(cc_tl_is_open(tl, "x2") && cc_tl_is_open(tl, "x16"));
    CHECK(cc_timeline_acquire(e.c, "x1") == NULL);
    bool closed_ev = false;
    for (int i = 0; i < e.nev && !closed_ev; i++)
        closed_ev = e.ev[i].kind == CC_EV_TIMELINE_RESET && e.ev[i].code == CC_TL_RESET_CLOSED && !strcmp(e.ev[i].msg, "x1");
    CHECK(closed_ev);
    for (int k = 2; k <= 16; k++) {
        char room[16];
        snprintf(room, sizeof room, "x%d", k);
        const cc_timeline_view *v = cc_timeline_acquire(e.c, room);
        CHECK(v != NULL);
        cc_timeline_release(v);
    }
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "2,3,4,5,6");
    for (int k = 2; k <= 16; k++) {
        char room[16];
        snprintf(room, sizeof room, "x%d", k);
        cc_timeline_close(e.c, room);
    }
    env_close(&e);
}

/* M4：关闭后重开，关闭前排队的命令不会在新房间上执行（epoch 全局单调） */
void test_tl_r_reopen_epoch(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 30);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    cc_timeline_close(e.c, "r1");
    int around0 = s_get(&S.n_around);
    int ms = 300;
    cc_tl_test_on_worker(cc_core_test_tl(e.c), on_worker_sleep, &ms);
    cc_req o1 = cc_timeline_open(e.c, "r1");
    cc_req j1 = cc_timeline_jump(e.c, "r1", "m0005");
    cc_timeline_close(e.c, "r1");
    cc_req o2 = cc_timeline_open(e.c, "r1");
    cc_req j2 = cc_timeline_jump(e.c, "r1", "m0015");
    CHECK(is_failed_cancelled(&e, o1));
    CHECK(is_failed_cancelled(&e, j1));
    CHECK(is_failed_cancelled(&e, o2)); /* 被 j2 取代 */
    CHECK(done_ok(&e, j2));
    CHECK_INT(s_get(&S.n_around) - around0, 1);
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "13,14,15*,16,17");
    env_close(&e);
}

/* M5：relay_only 下服务端列表恒为空，刷新不能据此清掉窗口（实时到达的消息保留） */
void test_tl_r_empty_page_relay(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    S_SET(n, 3);
    S_SET(seq_on, false); /* relay_only 的消息不落库、没有序号 */
    S_SET(relay_only, true);
    CHECK(env_login(&e));
    char sb[512];
    UNTIL(&e, cc_chat_general_settings(e.c, sb, sizeof sb) > 0, 5000);
    CHECK(strstr(sb, "relay_only") != NULL);
    CHECK(ws_up(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(wait_synced(&e, 8000));
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "");
    S_SET(n, 4);
    w_push_msg(4, false);
    UNTIL(&e, tl_state(&e).count == 1, 8000);
    int resets = count_ev(&e, CC_EV_TIMELINE_RESET, -1);
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "4");
    CHECK_INT(count_ev(&e, CC_EV_TIMELINE_RESET, -1), resets);
    env_close(&e);
}

/* L1 + M17：补拉失败后有缺口时快照 STALE；缺口只标一处；不靠新消息或重连，退避到点自动重试补齐 */
void test_tl_r_gap_stale_retry(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    S_SET(n, 10);
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(wait_synced(&e, 8000));
    char ids[512];
    cc_mutex_lock(&S.mu);
    S.n = 13;
    S.sync_fail = 1000;
    cc_mutex_unlock(&S.mu);
    w_push_msg(13, true);
    UNTIL(&e, tl_state(&e).fails >= 1 && !(snap_flags(&e) & CC_VIEW_LOADING), 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10|13");
    CHECK(tl_state(&e).synced); /* 连接本身已确认 */
    CHECK(snap_flags(&e) & CC_VIEW_STALE);
    S_SET(n, 14);
    w_push_msg(14, true);
    UNTIL(&e, tl_state(&e).count == 7, 8000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10|13,14");
    S_SET(sync_fail, 0);
    UNTIL(&e, tl_state(&e).count == 9 && !(snap_flags(&e) & (CC_VIEW_STALE | CC_VIEW_LOADING)), 15000);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10,11,12,13,14");
    CHECK_INT(tl_state(&e).synced_seq, 14);
    env_close(&e);
}

static cc_tl_test_state tl_state_room(env *e, const char *room) {
    cc_tl_test_state st;
    cc_tl_test_state_get(cc_core_test_tl(e->c), room, &st);
    return st;
}

/* 增量复核 M-1：两个房间先后补拉失败（退避到点时刻不同）。定时器只记最早的一个，r1 到点重试后
 * r2 还在退避期内被跳过；r2 必须重新排期，之后自己到点重试成功，而不是一直挂着缺口 */
void test_tl_r_retry_two_rooms(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    S_SET(n, 10);
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r2")));
    UNTIL(&e, tl_state_room(&e, "r1").synced && tl_state_room(&e, "r2").synced, 8000);
    CHECK(tl_state_room(&e, "r2").synced);
    cc_mutex_lock(&S.mu);
    S.n = 13;
    S.sync_fail = 2; /* r1、r2 各失败一次 */
    cc_mutex_unlock(&S.mu);
    w_push_msg_room("r1", 'm', 13, true);
    UNTIL(&e, tl_state_room(&e, "r1").fails >= 1, 5000);
    uint64_t pause = cc_now_ms() + 300;
    UNTIL(&e, cc_now_ms() >= pause, 1000);
    w_push_msg_room("r2", 'n', 13, true);
    UNTIL(&e, tl_state_room(&e, "r2").fails >= 1, 5000);
    CHECK(tl_state_room(&e, "r2").fails >= 1);
    UNTIL(&e, tl_state_room(&e, "r1").synced_seq == 13 && tl_state_room(&e, "r2").synced_seq == 13, 12000);
    CHECK_INT(tl_state_room(&e, "r1").synced_seq, 13);
    CHECK_INT(tl_state_room(&e, "r2").synced_seq, 13);
    CHECK_INT(tl_state_room(&e, "r2").count, 8);
    env_close(&e);
}

/* L3：since_id 的结果按 room_seq 判断在锚点之后（created_at 与序号顺序不一致时不丢） */
void test_tl_r_since_by_seq(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    /* 补拉回落 since_id：缓存 1..4，m0005 的时间早于 m0004（序号仍是 5） */
    S_SET(sync_on, false);
    S_SET(n, 12);
    cc_mutex_lock(&S.mu);
    S.tover[5] = 3;
    cc_mutex_unlock(&S.mu);
    seed_cache(e.dir, 1, 4, false);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    char ids[512];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3,5,4,6,7,8,9,10,11,12");
    env_close(&e);
    /* 向后翻页：跳转窗口 3..7，m0008 的时间早于 m0007 */
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 20);
    cc_mutex_lock(&S.mu);
    S.tover[8] = 6;
    cc_mutex_unlock(&S.mu);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(done_ok(&e, cc_timeline_jump(e.c, "r1", "m0005")));
    CHECK_INT(tl_state(&e).mode, 1);
    CHECK(done_ok(&e, cc_timeline_load_newer(e.c, "r1")));
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "3,4,5*,6,8,7,9,10,11,12");
    env_close(&e);
}

/* 等 code 类的 RESET 事件，在看到它的那一刻读窗口 */
static bool reset_view(env *e, int32_t code, char *ids, size_t cap, int ms) {
    int from = e->nev;
    uint64_t end = cc_now_ms() + (uint64_t)ms;
    while (cc_now_ms() < end) {
        pump(e);
        for (int i = from; i < e->nev; i++)
            if (e->ev[i].kind == CC_EV_TIMELINE_RESET && e->ev[i].code == code) {
                ids_of(e->c, ids, cap, NULL);
                return true;
            }
        from = e->nev;
        cc_sleep_ms(1);
    }
    snprintf(ids, cap, "<timeout>");
    return false;
}

/* L4：RESET 在新快照发布之后推出（打开超页、跳转、回到最新） */
void test_tl_r_reset_after_publish(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    cc_tl_test_limits(5, 0, 2, 0, 5);
    S_SET(n, 40);
    seed_cache(e.dir, 1, 4, false);
    CHECK(env_login(&e));
    __atomic_store_n(&g_wake_sleep_ms, 80, __ATOMIC_RELEASE);
    char ids[512];
    cc_req r = cc_timeline_open(e.c, "r1");
    CHECK(reset_view(&e, CC_TL_RESET_RELOAD, ids, sizeof ids, 8000));
    CHECK_STR(ids, "36,37,38,39,40");
    CHECK(done_ok(&e, r));
    cc_req j = cc_timeline_jump(e.c, "r1", "m0010");
    CHECK(reset_view(&e, CC_TL_RESET_JUMP, ids, sizeof ids, 8000));
    CHECK_STR(ids, "8,9,10*,11,12");
    CHECK(done_ok(&e, j));
    r = cc_timeline_open(e.c, "r1");
    CHECK(reset_view(&e, CC_TL_RESET_LATEST, ids, sizeof ids, 8000));
    CHECK_STR(ids, "36,37,38,39,40");
    CHECK(done_ok(&e, r));
    __atomic_store_n(&g_wake_sleep_ms, 0, __ATOMIC_RELEASE);
    env_close(&e);
}

/* M15 + L4：补拉超页（积压过多）而最新页不满：has_more_before 为 false；RESET 在发布之后 */
void test_tl_r_overflow_short_page(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    cc_tl_test_limits(5, 0, 2, 30, 5);
    S_SET(n, 10);
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(wait_synced(&e, 8000));
    cc_mutex_lock(&S.mu);
    S.n = 70;
    for (int i = 1; i <= 68; i++) S.hidden[i] = true;
    cc_mutex_unlock(&S.mu);
    __atomic_store_n(&g_wake_sleep_ms, 80, __ATOMIC_RELEASE);
    w_push_msg(70, true); /* 跳号 → 补拉：积压 60 > 30 → 换成最新页（只有 69、70） */
    char ids[256];
    CHECK(reset_view(&e, CC_TL_RESET_RELOAD, ids, sizeof ids, 8000));
    CHECK_STR(ids, "69,70");
    __atomic_store_n(&g_wake_sleep_ms, 0, __ATOMIC_RELEASE);
    CHECK(wait_synced(&e, 8000));
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && !v->has_more_before && v->count == 2);
    cc_timeline_release(v);
    env_close(&e);
}

/* room_id 拼进路径：只收服务端 ID 字符集 */
void test_tl_r_room_id_chars(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e));
    CHECK_INT(cc_timeline_open(e.c, "../auth/logout"), 0);
    CHECK_INT(cc_timeline_open(e.c, "r1/x"), 0);
    CHECK_INT(cc_timeline_open(e.c, "r1?limit=1"), 0);
    CHECK_INT(cc_timeline_open(e.c, "r 1"), 0);
    CHECK_INT(cc_timeline_open(e.c, "r1%2F"), 0);
    cc_req r = cc_timeline_open(e.c, "Ab-9_z");
    CHECK(r != 0);
    CHECK(wait_req(&e, r) >= 0);
    cc_timeline_close(e.c, "Ab-9_z");
    env_close(&e);
}

/* M3：核心按 LRU 关闭的会话即使界面还持有旧快照，hub 里的槽也要撤掉（不能等 hub 自己淘汰别的会话） */
void test_tl_r_lru_drop_held(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 6);
    CHECK(env_login(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    for (int k = 1; k <= 15; k++) {
        char room[16];
        snprintf(room, sizeof room, "x%d", k);
        CHECK(wait_req(&e, cc_timeline_open(e.c, room)) >= 0);
    }
    const cc_timeline_view *held = cc_timeline_acquire(e.c, "x1"); /* 界面持有 x1 的旧快照 */
    CHECK(held != NULL);
    (void)cc_timeline_generation(e.c, "r1"); /* 其余会话都比 x1 新：核心的 LRU 是 x1 */
    for (int k = 2; k <= 15; k++) {
        char room[16];
        snprintf(room, sizeof room, "x%d", k);
        (void)cc_timeline_generation(e.c, room);
    }
    CHECK(wait_req(&e, cc_timeline_open(e.c, "x16")) >= 0);
    struct cc_tl *tl = cc_core_test_tl(e.c);
    CHECK(!cc_tl_is_open(tl, "x1"));
    const cc_timeline_view *again = cc_timeline_acquire(e.c, "x1");
    CHECK(again == NULL); /* 关闭的会话不再有快照 */
    if (again) cc_timeline_release(again);
    if (held) {
        CHECK(held->room_id && !strcmp(held->room_id, "x1")); /* 已持有的照常有效 */
        cc_timeline_release(held);
    }
    const cc_timeline_view *r1 = cc_timeline_acquire(e.c, "r1"); /* 没被关闭的会话快照还在 */
    CHECK(r1 != NULL);
    if (r1) cc_timeline_release(r1);
    for (int k = 2; k <= 16; k++) {
        char room[16];
        snprintf(room, sizeof room, "x%d", k);
        cc_timeline_close(e.c, room);
    }
    env_close(&e);
}

/* 补拉积压过多整页换掉（reload）时：由待发行合并来的服务端行保留 local_id（与实时推送、普通补拉合并一致） */
void test_tl_r_reload_keeps_local_id(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    cc_tl_test_limits(5, 0, 2, 3, 5); /* 每页 5；积压超过 3 个序号就整页换 */
    S_SET(n, 5);
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    CHECK(wait_synced(&e, 8000));
    hook_arg a;
    memset(&a, 0, sizeof a);
    run_hook(&e, &a, 0); /* 本地待发行 */
    CHECK(a.r1);
    S_SET(n, 6);
    run_hook(&e, &a, 1); /* 回执：确认成 6 */
    CHECK(a.r1);
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count && v->items[v->count - 1].local_id);
    cc_timeline_release(v);
    /* 断线期间又来了 4 条（积压 4 > 3）：整页换成 6..10 */
    int reloads = count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD);
    S_SET(n, 10);
    cc_mutex_lock(&W.mu);
    W.drop = 1;
    cc_mutex_unlock(&W.mu);
    ws_bounce(&e, 2);
    UNTIL(&e, count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD) > reloads, 8000);
    CHECK(count_ev(&e, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD) > reloads);
    CHECK(wait_synced(&e, 8000));
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "6,7,8,9,10");
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count == 5 && v->items[0].local_id &&
          !strcmp(v->items[0].local_id, "local-11111111-1111-4111-8111-111111111111"));
    for (size_t i = 1; v && i < v->count; i++) CHECK(v->items[i].local_id == NULL);
    cc_timeline_release(v);
    env_close(&e);
}

/* 2026-12-29：开房请求遇可重试 5xx/超时，不能静默卡在旧缓存上；应自动按退避补拉并恢复最新消息 */
void test_tl_open_fail_autoretry(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 8);
    seed_cache(e.dir, 1, 3, false);
    CHECK(env_login(&e));
    S_SET(list_fail, 1);
    cc_req r = cc_timeline_open(e.c, "r1");
    int idx = wait_req(&e, r);
    CHECK(idx >= 0 && e.ev[idx].kind == CC_EV_FAILED);
    char ids[256];
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3");
    CHECK(tl_state(&e).fails >= 1);
    /* 无需用户切房或重开：到点自动触发 CC_TL_CMD_CATCHUP(CC_TL_WHY_RETRY) 追齐到 8 */
    UNTIL(&e, tl_state(&e).synced_seq == 8 && tl_state(&e).fails == 0, 12000);
    CHECK_INT(tl_state(&e).synced_seq, 8);
    CHECK_INT(tl_state(&e).fails, 0);
    ids_of(e.c, ids, sizeof ids, NULL);
    CHECK_STR(ids, "1,2,3,4,5,6,7,8");
    env_close(&e);
}

/* 2026-12-29：高优先级开房插队排在积压的低优先级共享媒体前，且切房立即取消旧房在途低优请求 */
void test_tl_priority_and_cancel_low_prio(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(n, 5);
    CHECK(env_login(&e));
    /* 1) 旧房 r2 的共享媒体正在慢请求中：关闭 r2 并打开 r1，不能干等 2500ms */
    S_SET(media_delay_ms, 2500);
    cc_req m2 = cc_room_media_load(e.c, "r2", "media", NULL, 50);
    CHECK(m2 != 0);
    cc_sleep_ms(150);
    cc_timeline_close(e.c, "r2");
    uint64_t t0 = cc_now_ms();
    CHECK(done_ok(&e, cc_timeline_open(e.c, "r1")));
    uint64_t took = cc_now_ms() - t0;
    CHECK(took < 1500);
    CHECK(is_failed_cancelled(&e, m2));

    /* 2) worker 正忙时队列里积压 4 条慢媒体请求（累计 3200ms），后提交的高优开房必须先出队完成 */
    cc_timeline_close(e.c, "r1");
    int hold_ms = 250;
    cc_tl_test_on_worker(cc_core_test_tl(e.c), on_worker_sleep, &hold_ms);
    CHECK(cc_timeline_open(e.c, "r2") != 0);
    cc_sleep_ms(50); /* worker 已进入 on_worker_sleep(250ms) */
    S_SET(media_delay_ms, 800);
    cc_req qm[4];
    qm[0] = cc_room_media_load(e.c, "r1", "media", NULL, 50);
    qm[1] = cc_room_media_load(e.c, "r1", "file", NULL, 50);
    qm[2] = cc_room_media_load(e.c, "r1", "link", NULL, 50);
    qm[3] = cc_room_media_load(e.c, "r1", "voice", NULL, 50);
    uint64_t t1 = cc_now_ms();
    cc_req open1 = cc_timeline_open(e.c, "r1");
    CHECK(done_ok(&e, open1));
    uint64_t took_prio = cc_now_ms() - t1;
    CHECK(took_prio < 1200); /* 4 条媒体未取消共 3200ms；插队只需等 hold_ms 剩余 + 快速 list */
    for (int i = 0; i < 4; i++) cc_cancel(e.c, qm[i]);
    S_SET(media_delay_ms, 0);
    env_close(&e);
}
