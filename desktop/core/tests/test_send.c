/* 发送管线（022 T082）：成功（文字、引用、链接预览令牌、图文 parts）、服务端错误（失败态、不重试；500 与回执异常为不确定）、
 * 超时（不确定态；幂等不可用时不自动重提、可用时同键自动重试）、不确定之后被拒仍不确定、重发与丢弃、回执先于广播与广播先于
 * 回执、重复广播、广播不当回执（其他设备同内容）、断线重连后对账（同键自动重发、一轮一次、24 小时以上不自动发）、取消、
 * 会话切换（进行中的结果丢弃、排队的命令作废、换账号不串数据）、发送不占核心后台线程、重启恢复、转发（含转发的转发）、
 * relay_only 下待发行只在内存。服务端用 testsrv 的 SRV_HTTP_FN（发送接口按 api/src/handlers/message.rs 的幂等语义模拟）与 wssrv。 */
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#include "../include/chatly_core.h"
#include "../src/db.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/send.h"
#include "../src/snapshot.h"
#include "../src/thread.h"
#include "../src/timeline.h"
#include "test.h"
#include "wssrv.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

struct cc_send *cc_core_test_send(cc_core *c);
void cc_wss_test_join_timing(uint32_t settle_ms, uint32_t wait_ms);
void cc_wss_test_reset_join_timing(void);

/* ---------------------------------------------------------------- 假服务端 */

#define SMAX 64
#define KMAX 64
#define STEPS 16

typedef struct {
    int status;    /* 0 = 200 */
    int delay_ms;  /* 回应前停这么久（超过客户端超时即“超时”） */
    bool no_create;/* 不落库（明确拒绝时自然不落库；超时时按需） */
    bool push_ws;  /* 落库后、回应前先推 WS 广播（广播先于回执） */
} step;

static struct {
    cc_mutex mu;
    bool inited;
    int n;                  /* 消息 s0001..s000n */
    char msg[SMAX + 1][1200];
    char keys[KMAX][40];
    int key_idx[KMAX];
    int nkeys;
    step steps[STEPS];
    int nsteps, used;
    int posts, forwards;
    char bodies[16][2048];  /* 最近的请求体（按收到顺序，最多 16 个） */
    int nbodies;
    int mode;               /* 0 不回 /settings/general（运行模式未知），1 persist，2 relay_only，3 persist + e2ee */
    int refresh_status;     /* /auth/refresh 回的状态（0 = 401：会话结束） */
    int login_user;         /* 0 = u1 alice，1 = u9 bob */
    int list_delay;         /* 消息列表 GET 回应前停这么久（占住核心后台线程用） */
    int bad;                /* 下一次发消息的回执：1 = 2xx 但没有消息对象，2 = 消息的 room_id 不是本房间（之后复原） */
    char slow[32];          /* 非空：正文是它的消息不落库、2.5 s 后才回（不占 steps） */
} S;

static void s_reset(void) {
    if (!S.inited) cc_mutex_init(&S.mu);
    cc_mutex_lock(&S.mu);
    S.inited = true;
    S.n = 0;
    S.nkeys = 0;
    S.nsteps = S.used = 0;
    S.posts = S.forwards = 0;
    S.nbodies = 0;
    S.mode = 1;
    S.refresh_status = 0;
    S.login_user = 0;
    S.list_delay = 0;
    S.bad = 0;
    S.slow[0] = 0;
    cc_mutex_unlock(&S.mu);
}

#define S_SET(field, v)         \
    do {                        \
        cc_mutex_lock(&S.mu);   \
        S.field = (v);          \
        cc_mutex_unlock(&S.mu); \
    } while (0)

static int s_get(const int *f) {
    cc_mutex_lock(&S.mu);
    int v = *f;
    cc_mutex_unlock(&S.mu);
    return v;
}

static void s_step(int status, int delay_ms, bool no_create, bool push_ws) {
    cc_mutex_lock(&S.mu);
    if (S.nsteps < STEPS) S.steps[S.nsteps++] = (step){ status, delay_ms, no_create, push_ws };
    cc_mutex_unlock(&S.mu);
}

static void body_at(int i, char *out, size_t cap) {
    cc_mutex_lock(&S.mu);
    snprintf(out, cap, "%s", i >= 0 && i < S.nbodies ? S.bodies[i] : "");
    cc_mutex_unlock(&S.mu);
}

static void msg_time(int i, char *out, size_t cap) {
    snprintf(out, cap, "2020-01-01T08:%02d:%02d.000000Z", i / 60, i % 60);
}

/* 别人发的一条文字消息 */
static void s_add_peer(const char *content) {
    cc_mutex_lock(&S.mu);
    int i = ++S.n;
    char t[40];
    msg_time(i, t, sizeof t);
    snprintf(S.msg[i], sizeof S.msg[i],
             "{\"id\":\"s%04d\",\"room_id\":\"r1\",\"sender_id\":\"u2\",\"sender_username\":\"bob\",\"content\":\"%s\","
             "\"message_type\":\"text\",\"created_at\":\"%s\",\"room_seq\":%d,\"is_deleted\":false,\"is_edited\":false,"
             "\"is_pinned\":false,\"parts\":[{\"position\":0,\"part_type\":\"text\",\"text\":\"%s\"}]}",
             i, content, t, i, content);
    cc_mutex_unlock(&S.mu);
}

/* 另一台设备上本人发的一条文字消息（可带引用） */
static void s_add_self(const char *content, const char *quote) {
    cc_mutex_lock(&S.mu);
    int i = ++S.n;
    char t[40], q[96] = "";
    msg_time(i, t, sizeof t);
    if (quote) snprintf(q, sizeof q, ",\"quoted_message\":{\"id\":\"%s\"}", quote);
    snprintf(S.msg[i], sizeof S.msg[i],
             "{\"id\":\"s%04d\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"sender_username\":\"alice\",\"content\":\"%s\","
             "\"message_type\":\"text\",\"created_at\":\"%s\",\"room_seq\":%d,\"is_deleted\":false,"
             "\"parts\":[{\"position\":0,\"part_type\":\"text\",\"text\":\"%s\"}]%s}",
             i, content, t, i, content, q);
    cc_mutex_unlock(&S.mu);
}

/* 按请求体落一条本人消息（调用方持锁）：返回下标 */
static int create_locked(const char *room, const cj_val *body, bool forward) {
    int i = ++S.n;
    char t[40];
    msg_time(i, t, sizeof t);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    char id[16];
    snprintf(id, sizeof id, "s%04d", i);
    cj_w_key(&w, "id");
    cj_w_str(&w, id);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "sender_id");
    cj_w_str(&w, S.login_user ? "u9" : "u1");
    cj_w_key(&w, "sender_username");
    cj_w_str(&w, S.login_user ? "bob9" : "alice");
    const char *text = "";
    const cj_val *content = cj_obj_get(body, "content"), *parts = cj_obj_get(body, "parts");
    if (cj_is_str(content)) text = cj_get_str(content);
    cj_w_key(&w, "parts");
    cj_w_arr_begin(&w);
    int pos = 0;
    if (forward) {
        cj_w_obj_begin(&w);
        cj_w_key(&w, "position");
        cj_w_int(&w, 0);
        cj_w_key(&w, "part_type");
        cj_w_str(&w, "text");
        cj_w_key(&w, "text");
        cj_w_str(&w, "fwd");
        cj_w_obj_end(&w);
        text = "fwd";
    } else if (cj_is_str(content)) {
        cj_w_obj_begin(&w);
        cj_w_key(&w, "position");
        cj_w_int(&w, pos++);
        cj_w_key(&w, "part_type");
        cj_w_str(&w, "text");
        cj_w_key(&w, "text");
        cj_w_val(&w, content);
        cj_w_obj_end(&w);
    }
    for (size_t k = 0; cj_is_arr(parts) && k < cj_arr_size(parts); k++) {
        const cj_val *p = cj_arr_get(parts, k);
        const char *ty = cj_get_str(cj_obj_get(p, "type"));
        cj_w_obj_begin(&w);
        cj_w_key(&w, "position");
        cj_w_int(&w, pos++);
        cj_w_key(&w, "part_type");
        cj_w_str(&w, ty);
        if (ty && !strcmp(ty, "text")) {
            cj_w_key(&w, "text");
            cj_w_val(&w, cj_obj_get(p, "text"));
            if (!*text) text = cj_get_str(cj_obj_get(p, "text"));
            if (cj_obj_get(p, "link_preview_token")) {
                cj_w_key(&w, "extra");
                cj_w_raw(&w, "{\"link_preview\":{\"url\":\"https://x\"}}", 36);
            }
        } else {
            cj_w_key(&w, "attachment");
            cj_w_obj_begin(&w);
            cj_w_key(&w, "key");
            cj_w_val(&w, cj_obj_get(p, "key"));
            cj_w_obj_end(&w);
        }
        cj_w_obj_end(&w);
    }
    cj_w_arr_end(&w);
    cj_w_key(&w, "content");
    cj_w_str(&w, text);
    cj_w_key(&w, "message_type");
    cj_w_str(&w, "text");
    cj_w_key(&w, "created_at");
    cj_w_str(&w, t);
    cj_w_key(&w, "room_seq");
    cj_w_int(&w, i);
    cj_w_key(&w, "is_deleted");
    cj_w_bool(&w, false);
    const char *otx = cj_get_str(cj_obj_get(body, "original_text"));
    if (otx && *otx && !forward) { /* 服务端语义：回执（发送人视角）带 original_text，WS 帧不带（w_push_locked 去掉） */
        cj_w_key(&w, "original_text");
        cj_w_str(&w, otx);
    }
    const char *q = cj_get_str(cj_obj_get(body, "quoted_message_id"));
    if (q) {
        cj_w_key(&w, "quoted_message");
        cj_w_obj_begin(&w);
        cj_w_key(&w, "id");
        cj_w_str(&w, q);
        cj_w_obj_end(&w);
    }
    const char *orig = cj_get_str(cj_obj_get(body, "original_message_id"));
    if (forward && orig) {
        /* 与服务端一致：原消息本身是转发时记最早的源消息 */
        char src[16];
        snprintf(src, sizeof src, "%s", orig);
        int oi = orig[0] == 's' ? atoi(orig + 1) : 0;
        cj_doc *od = oi > 0 && oi <= SMAX && S.msg[oi][0] ? cj_read(S.msg[oi], strlen(S.msg[oi]), NULL) : NULL;
        const char *early = cj_get_str(cj_obj_get(cj_obj_get(cj_doc_get_root(od), "forward_message"), "message_id"));
        if (early) snprintf(src, sizeof src, "%s", early);
        cj_doc_free(od);
        cj_w_key(&w, "forward_message");
        cj_w_obj_begin(&w);
        cj_w_key(&w, "message_id");
        cj_w_str(&w, src);
        cj_w_key(&w, "room_id");
        cj_w_str(&w, "r1");
        cj_w_key(&w, "sender_id");
        cj_w_str(&w, "u2");
        cj_w_obj_end(&w);
    }
    cj_w_obj_end(&w);
    char *j = cj_w_finish(&w, NULL);
    snprintf(S.msg[i], sizeof S.msg[i], "%s", j ? j : "{}");
    free(j);
    return i;
}

/* ---------------------------------------------------------------- 假 WS 服务端 */

static struct {
    cc_mutex mu;
    bool inited;
    char out[16][1500];
    int nout;
    int drop;
    int authed;
    int join_reply;    /* 1：按真实语义回 joined（默认不回：测试进程把等 joined 的时限放宽到 1 小时） */
    int join_hold;     /* join_reply 时先不回，放开后再回（制造“已就绪、join 未生效”的窗口） */
    char jpend[8][64]; /* 收到、还没回 joined 的房间 */
    int njp;
} W;

static void w_reset(void) {
    if (!W.inited) cc_mutex_init(&W.mu);
    cc_mutex_lock(&W.mu);
    W.inited = true;
    W.nout = 0;
    W.drop = 0;
    W.authed = 0;
    W.join_reply = W.join_hold = W.njp = 0;
    cc_mutex_unlock(&W.mu);
}

static int w_authed(void) {
    cc_mutex_lock(&W.mu);
    int v = W.authed;
    cc_mutex_unlock(&W.mu);
    return v;
}

static int w_pending(void) {
    cc_mutex_lock(&W.mu);
    int v = W.nout;
    cc_mutex_unlock(&W.mu);
    return v;
}

/* 消息 i 按 WS 推送形状（type、message_id、timestamp）推出（调用方持 S.mu） */
static void w_push_locked(int i) {
    cj_doc *d = cj_read(S.msg[i], strlen(S.msg[i]), NULL);
    const cj_val *m = cj_doc_get_root(d);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "type");
    cj_w_str(&w, "message");
    for (size_t k = 0; k < cj_obj_size(m); k++) {
        const char *key = cj_get_str(cj_obj_key_at(m, k));
        if (!strcmp(key, "original_text")) continue; /* WS 帧不带译前原文 */
        if (!strcmp(key, "created_at")) key = "timestamp";
        cj_w_key(&w, key);
        cj_w_val(&w, cj_obj_val_at(m, k));
        if (!strcmp(key, "id")) {
            cj_w_key(&w, "message_id");
            cj_w_val(&w, cj_obj_val_at(m, k));
        }
    }
    cj_w_obj_end(&w);
    char *j = cj_w_finish(&w, NULL);
    cj_doc_free(d);
    cc_mutex_lock(&W.mu);
    if (j && W.nout < 16) snprintf(W.out[W.nout++], sizeof W.out[0], "%s", j);
    cc_mutex_unlock(&W.mu);
    free(j);
}

static void w_push(int i) {
    cc_mutex_lock(&S.mu);
    w_push_locked(i);
    cc_mutex_unlock(&S.mu);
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
        static char out[16][1500]; /* 同一时刻只有一个连接在推（前一个已断开） */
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
        char jr[8][64];
        int nj = 0;
        cc_mutex_lock(&W.mu);
        if (W.join_reply && !W.join_hold) {
            nj = W.njp;
            memcpy(jr, W.jpend, sizeof jr[0] * (size_t)nj);
            W.njp = 0;
        }
        cc_mutex_unlock(&W.mu);
        for (int k = 0; k < nj; k++) {
            char jm[128];
            snprintf(jm, sizeof jm, "{\"type\":\"joined\",\"room_id\":\"%s\"}", jr[k]);
            wsc_send_text(c, jm);
        }
        int r = wsc_recv(c, buf, sizeof buf, 20);
        if (r < 0) return;
        if (r == 1 && strstr(buf, "\"type\":\"ping\"")) wsc_send_text(c, "{\"type\":\"pong\"}");
        if (r == 1 && strstr(buf, "\"type\":\"join\"")) {
            cj_doc *d = cj_read(buf, strlen(buf), NULL);
            const char *room = cj_get_str(cj_obj_get(cj_doc_get_root(d), "room_id"));
            cc_mutex_lock(&W.mu);
            if (room && W.join_reply && W.njp < 8) snprintf(W.jpend[W.njp++], sizeof W.jpend[0], "%s", room);
            cc_mutex_unlock(&W.mu);
            cj_doc_free(d);
        }
    }
}

/* ---------------------------------------------------------------- HTTP 处理 */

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

static void reply_list_locked(testsrv_reply *out, int from_excl, int to_incl, int limit) {
    size_t at = (size_t)snprintf(out->body, sizeof out->body, "[");
    int k = 0;
    for (int i = to_incl; i > from_excl && k < limit; i--) {
        if (!S.msg[i][0] || !strstr(S.msg[i], "\"room_id\":\"r1\"")) continue;
        at += (size_t)snprintf(out->body + at, sizeof out->body - at, "%s%s", k ? "," : "", S.msg[i]);
        k++;
        if (at >= sizeof out->body) break;
    }
    if (at < sizeof out->body) snprintf(out->body + at, sizeof out->body - at, "]");
    out->status = 200;
}

static void on_post(const char *room, bool forward, const char *body, testsrv_reply *out) {
    cc_mutex_lock(&S.mu);
    if (forward) S.forwards++;
    else S.posts++;
    if (S.nbodies < 16) snprintf(S.bodies[S.nbodies++], sizeof S.bodies[0], "%s", body ? body : "");
    cj_doc *d = body ? cj_read(body, strlen(body), NULL) : NULL;
    const cj_val *b = cj_doc_get_root(d);
    const char *ct = cj_get_str(cj_obj_get(b, "content"));
    step st = S.slow[0] && ct && !strcmp(ct, S.slow) ? (step){ 200, 2500, true, false }
              : S.used < S.nsteps                    ? S.steps[S.used++]
                                                     : (step){ 0, 0, false, false };
    const char *key = cj_get_str(cj_obj_get(b, "idempotency_key"));
    bool relay = S.mode == 2;
    int idx = 0;
    for (int k = 0; key && !relay && k < S.nkeys; k++)
        if (!strcmp(S.keys[k], key)) idx = S.key_idx[k];
    bool replay = idx > 0;
    if (forward && relay) {
        st.status = 400;
        st.no_create = true;
    }
    if (!replay && !st.no_create && (st.status == 0 || st.status >= 500 || st.status == 408 || st.delay_ms > 0)) {
        idx = create_locked(room, b, forward);
        if (key && !relay && S.nkeys < KMAX) {
            snprintf(S.keys[S.nkeys], sizeof S.keys[0], "%s", key);
            S.key_idx[S.nkeys++] = idx;
        }
        if (st.push_ws) w_push_locked(idx);
    }
    cj_doc_free(d);
    out->delay_ms = st.delay_ms;
    if (st.status && st.status != 200) {
        /* 401 带 40001（令牌被拒）：核心会去刷新；4010 = 401 带别的业务码（不是令牌问题） */
        out->status = st.status == 4010 ? 401 : st.status;
        snprintf(out->body, sizeof out->body, "{\"code\":%d,\"message\":\"boom\"}",
                 st.status == 401 ? 40001 : st.status == 4010 ? 40101 : st.status * 100 + 1);
    } else if (idx && S.bad == 1) { /* 服务端处理了，但回执里没有消息对象 */
        S.bad = 0;
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"ok\":true}");
    } else if (idx && S.bad == 2) { /* 回执的 room_id 不是本房间 */
        S.bad = 0;
        out->status = 200;
        char t[40];
        msg_time(idx, t, sizeof t);
        snprintf(out->body, sizeof out->body,
                 "{\"message\":{\"id\":\"s%04d\",\"room_id\":\"r9\",\"sender_id\":\"u1\",\"content\":\"x\",\"created_at\":\"%s\"}}",
                 idx, t);
    } else if (idx) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"message\":%s}", S.msg[idx]);
    } else {
        out->status = 500;
        snprintf(out->body, sizeof out->body, "{\"message\":\"no\"}");
    }
    cc_mutex_unlock(&S.mu);
}

static void srv(void *user, const char *method, const char *path, const char *head, const char *body,
                testsrv_reply *out) {
    (void)user;
    (void)head;
    if (!strcmp(method, "POST") && !strcmp(path, "/auth/login")) {
        out->status = 200;
        bool bob = body && strstr(body, "\"bob9\"");
        S_SET(login_user, bob ? 1 : 0);
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A1\",\"refresh_token\":\"R1\",\"device_id\":\"d1\",\"user\":{\"id\":\"%s\",\"username\":\"%s\"}}",
                 bob ? "u9" : "u1", bob ? "bob9" : "alice");
        return;
    }
    if (!strcmp(method, "POST") && !strcmp(path, "/auth/refresh")) {
        int st = s_get(&S.refresh_status);
        out->status = st ? st : 401;
        if (st == 200)
            snprintf(out->body, sizeof out->body,
                     "{\"token\":\"A2\",\"refresh_token\":\"R1\",\"device_id\":\"d1\",\"user\":{\"id\":\"u1\",\"username\":\"alice\"}}");
        else snprintf(out->body, sizeof out->body, "{\"code\":40001,\"message\":\"revoked\"}");
        return;
    }
    if (!strcmp(method, "POST") && !strcmp(path, "/auth/logout")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{}");
        return;
    }
    if (!strcmp(method, "GET") && !strcmp(path, "/settings/general")) {
        int mode = s_get(&S.mode);
        if (!mode) {
            out->status = 404;
            return;
        }
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"%s\",\"content_audit_mode\":\"%s\"}}",
                 mode == 2 ? "relay_only" : "persist", mode == 3 ? "e2ee" : "plaintext");
        return;
    }
    if (!strcmp(method, "GET") && (!strcmp(path, "/chats") || !strcmp(path, "/chats/archived") ||
                                   !strncmp(path, "/chat-folders", 13))) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[]");
        return;
    }
    char room[64] = "";
    const char *p = !strncmp(path, "/rooms/", 7) ? path + 7 : NULL;
    const char *slash = p ? strchr(p, '/') : NULL;
    if (slash && (size_t)(slash - p) < sizeof room) {
        memcpy(room, p, (size_t)(slash - p));
        room[slash - p] = 0;
    }
    if (room[0] && !strcmp(method, "POST") && !strcmp(slash, "/messages")) {
        on_post(room, false, body, out);
        return;
    }
    if (room[0] && !strcmp(method, "POST") && !strcmp(slash, "/messages/forward")) {
        on_post(room, true, body, out);
        return;
    }
    if (!strcmp(room, "r1") && !strcmp(method, "GET") && !strncmp(slash, "/messages/sync", 14)) {
        out->status = 404; /* 不支持 sync：补拉回落 since_id */
        return;
    }
    if (!strcmp(room, "r1") && !strcmp(method, "GET") && !strncmp(slash, "/messages", 9) &&
        (slash[9] == '?' || slash[9] == 0)) {
        char v[64], lim[16];
        int limit = qget(path, "limit", lim, sizeof lim) ? atoi(lim) : 50;
        out->delay_ms = s_get(&S.list_delay);
        cc_mutex_lock(&S.mu);
        if (qget(path, "since_id", v, sizeof v) && v[0] == 's') reply_list_locked(out, atoi(v + 1), S.n, limit);
        else if (qget(path, "before_id", v, sizeof v) && v[0] == 's') reply_list_locked(out, 0, atoi(v + 1) - 1, limit);
        else if (qget(path, "around_id", v, sizeof v) && v[0] == 's') { /* 目标、更早 limit/2 条、更新其余（两边至少 1） */
            int t = atoi(v + 1), older = limit / 2 > 1 ? limit / 2 : 1, newer = limit - older - 1 > 1 ? limit - older - 1 : 1;
            int top = t + newer > S.n ? S.n : t + newer;
            reply_list_locked(out, t - older - 1 > 0 ? t - older - 1 : 0, top, older + newer + 1);
        } else reply_list_locked(out, 0, S.n, limit);
        cc_mutex_unlock(&S.mu);
        return;
    }
    out->status = 404;
}

/* ---------------------------------------------------------------- 测试环境 */

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char msg[160];
    char payload[2048];
} evr;

typedef struct {
    testsrv *http;
    wssrv *ws;
    cc_core *c;
    char dir[1024];
    char base[64], url[64];
    evr ev[512];
    int nev;
    long live0;
} env;

static void pump(env *e) {
    const cc_event *v;
    size_t n = cc_events_poll(e->c, &v);
    for (size_t i = 0; i < n && e->nev < 512; i++) {
        evr *r = &e->ev[e->nev++];
        r->kind = v[i].kind;
        r->req = v[i].req;
        r->code = v[i].code;
        snprintf(r->msg, sizeof r->msg, "%s", v[i].message);
        snprintf(r->payload, sizeof r->payload, "%s", v[i].payload_json);
    }
}

#define UNTIL(e, expr, ms)                            \
    do {                                              \
        uint64_t _end = cc_now_ms() + (uint64_t)(ms); \
        for (;;) {                                    \
            pump(e);                                  \
            if ((expr) || cc_now_ms() >= _end) break; \
            cc_sleep_ms(3);                           \
        }                                             \
    } while (0)

static int find_req(env *e, cc_req req) {
    for (int i = 0; i < e->nev; i++)
        if (e->ev[i].req == req && (e->ev[i].kind == CC_EV_DONE || e->ev[i].kind == CC_EV_FAILED)) return i;
    return -1;
}

static int wait_req(env *e, cc_req req) {
    if (!req) return -1;
    UNTIL(e, find_req(e, req) >= 0, 8000);
    return find_req(e, req);
}

static bool done_ok(env *e, cc_req req) {
    int i = wait_req(e, req);
    return i >= 0 && e->ev[i].kind == CC_EV_DONE;
}

/* from 之后有没有 CC_EV_CHAT_SETTINGS（通用设置变了） */
static bool settings_event(env *e, int from) {
    for (int k = from; k < e->nev; k++)
        if (e->ev[k].kind == CC_EV_CHAT_SETTINGS) return true;
    return false;
}

static bool failed(env *e, cc_req req) {
    int i = wait_req(e, req);
    return i >= 0 && e->ev[i].kind == CC_EV_FAILED;
}

/* local_id 的状态事件序列（"sending,failed,…"） */
static void states_of(env *e, const char *lid, char *out, size_t cap) {
    size_t at = 0;
    out[0] = 0;
    for (int i = 0; i < e->nev && at + 16 < cap; i++) {
        if (e->ev[i].kind != CC_EV_SEND_STATE || strcmp(e->ev[i].msg, lid) != 0) continue;
        static const char *const nm[] = { "sent", "sending", "failed", "uncertain", "discarded" };
        int c = e->ev[i].code;
        at += (size_t)snprintf(out + at, cap - at, "%s%s", at ? "," : "", c >= 0 && c <= 4 ? nm[c] : "?");
    }
}

/* 窗口："s0001,s0002,local:sending"（待发行写 "local:<状态>"） */
static void rows_of(env *e, char *out, size_t cap) {
    out[0] = 0;
    const cc_timeline_view *v = cc_timeline_acquire(e->c, "r1");
    if (!v) {
        snprintf(out, cap, "<none>");
        return;
    }
    size_t at = 0;
    for (size_t i = 0; i < v->count && at + 24 < cap; i++) {
        const cc_timeline_item *it = &v->items[i];
        static const char *const nm[] = { "sent", "sending", "failed", "uncertain" };
        if (it->msg.id && !strncmp(it->msg.id, "local-", 6))
            at += (size_t)snprintf(out + at, cap - at, "%slocal:%s", i ? "," : "",
                                   it->delivery >= 0 && it->delivery <= 3 ? nm[it->delivery] : "?");
        else
            at += (size_t)snprintf(out + at, cap - at, "%s%s", i ? "," : "", it->msg.id ? it->msg.id : "?");
    }
    cc_timeline_release(v);
}

/* 窗口里某条的 local_id 与 delivery（找不到返回 false） */
static bool row_get(env *e, const char *id, char *lid, size_t cap, int *delivery) {
    const cc_timeline_view *v = cc_timeline_acquire(e->c, "r1");
    bool hit = false;
    for (size_t i = 0; v && i < v->count && !hit; i++) {
        const cc_timeline_item *it = &v->items[i];
        if (!it->msg.id || strcmp(it->msg.id, id) != 0) continue;
        hit = true;
        if (lid) snprintf(lid, cap, "%s", it->local_id ? it->local_id : "");
        if (delivery) *delivery = it->delivery;
    }
    cc_timeline_release(v);
    return hit;
}

static bool env_open_at(env *e, bool with_ws, bool fresh) {
    memset(e, 0, sizeof *e);
    e->live0 = cc_snap_test_live();
    w_reset();
    cc_tl_test_reset_limits();
    cc_send_test_reset_limits();
    cc_send_test_limits(1500, 30, 0); /* 超时留足余量：300 ms 的慢回执在负载下也不能误判为超时 */
    snprintf(e->dir, sizeof e->dir, "%s" SEP ".." SEP "send-test", t_fixtures_dir);
    if (fresh) {
        s_reset();
        cc_path_remove_tree(e->dir);
        CHECK_INT(cc_path_mkdirs(e->dir), 0);
    }
    testsrv_handler = srv;
    testsrv_handler_user = NULL;
    int hp = 0, wp = 0;
    e->http = testsrv_start(SRV_HTTP_FN, &hp);
    if (with_ws) e->ws = wssrv_start(ws_fn, NULL, &wp);
    CHECK(e->http != NULL);
    snprintf(e->base, sizeof e->base, "http://127.0.0.1:%d", hp);
    snprintf(e->url, sizeof e->url, "ws://127.0.0.1:%d/ws", wp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = e->base;
    cfg.ws_url = with_ws ? e->url : NULL;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    cfg.data_dir = e->dir;
    e->c = cc_core_create(&cfg);
    CHECK(e->c != NULL);
    return e->http && e->c && (!with_ws || e->ws);
}

static bool env_open(env *e, bool with_ws) { return env_open_at(e, with_ws, true); }

/* 登录并等会话列表同步（拿到消息运行模式） */
static bool env_login_as(env *e, const char *acct) {
    cc_req r = cc_auth_login(e->c, acct, "pw");
    if (!done_ok(e, r)) return false;
    if (s_get(&S.mode) == 0) return true;
    char buf[512];
    UNTIL(e, cc_chat_general_settings(e->c, buf, sizeof buf) > 0, 5000);
    UNTIL(e, false, 50); /* 让同步命令跑完 */
    return cc_chat_general_settings(e->c, buf, sizeof buf) > 0;
}

static bool env_login(env *e) { return env_login_as(e, "alice"); }

static void env_close(env *e) {
    if (e->c) cc_core_destroy(e->c);
    e->c = NULL;
    CHECK_INT(cc_snap_test_live(), e->live0);
    if (e->ws) wssrv_stop(e->ws);
    if (e->http) testsrv_stop(e->http, NULL);
    cc_tl_test_reset_limits();
    cc_send_test_reset_limits();
}

static bool ws_up(env *e) {
    CHECK_INT(cc_ws_start(e->c), 0);
    UNTIL(e, w_authed() >= 1, 5000);
    cc_ws_status st;
    UNTIL(e, (cc_ws_status_get(e->c, CC_WS_SESSION, &st), st.state == CC_WS_STATE_READY), 5000);
    return w_authed() >= 1;
}

static void ws_bounce(env *e, int want) {
    cc_mutex_lock(&W.mu);
    W.drop = 1;
    cc_mutex_unlock(&W.mu);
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

static bool open_r1(env *e) { return done_ok(e, cc_timeline_open(e->c, "r1")); }

static int send_count(env *e) { return (int)cc_send_test_count(cc_core_test_send(e->c)); }
static int send_state(env *e, const char *lid) { return cc_send_test_state(cc_core_test_send(e->c), lid); }

static cc_req send_text(env *e, const char *text, char *lid) {
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    return cc_send_message(e->c, "r1", &in, lid, CC_SEND_LOCAL_ID_LEN);
}

static cc_req send_text_to(env *e, const char *room, const char *text, char *lid) {
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    return cc_send_message(e->c, room, &in, lid, CC_SEND_LOCAL_ID_LEN);
}

static bool starts(const char *s, const char *prefix) { return strncmp(s, prefix, strlen(prefix)) == 0; }

/* 现在（墙钟，微秒） */
static int64_t now_us(void) { return (int64_t)time(NULL) * 1000000; }

/* 现在往前 secs 秒的 UTC 时间 "YYYY-MM-DDTHH:MM:SS.000000Z" */
static void iso_ago(int64_t secs, char out[40]) {
    int64_t t = (int64_t)time(NULL) - secs;
    int64_t days = t / 86400, rem = t % 86400;
    int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    snprintf(out, 40, "%04d-%02d-%02dT%02d:%02d:%02d.000000Z", (int)y, (int)m, (int)d, (int)(rem / 3600), (int)(rem / 60 % 60),
             (int)(rem % 60));
}

/* 请求体里的幂等键 */
static void key_of(const char *body, char *out, size_t cap) {
    out[0] = 0;
    cj_doc *d = cj_read(body, strlen(body), NULL);
    const char *k = cj_get_str(cj_obj_get(cj_doc_get_root(d), "idempotency_key"));
    if (k) snprintf(out, cap, "%s", k);
    cj_doc_free(d);
}

/* ---------------------------------------------------------------- 成功 */

void test_send_text_ok(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    s_add_peer("hola");
    s_add_peer("que tal");
    CHECK(env_login(&e));
    CHECK(open_r1(&e));
    char rows[512], lid[CC_SEND_LOCAL_ID_LEN], st[256], body[2048], key[64];
    /* 文字 + 引用 + 链接预览令牌：走 parts；请求进行中窗口里是发送中的本地行 */
    s_step(200, 300, false, false);
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = "  mira https://x  ";
    in.quoted_message_id = "s0001";
    in.link_preview_token = "tok1";
    cc_req r = cc_send_message(e.c, "r1", &in, lid, sizeof lid);
    CHECK(r != 0);
    CHECK(cc_send_local_id_ok(lid));
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), strstr(rows, "local:sending") != NULL), 3000);
    CHECK_STR(rows, "s0001,s0002,local:sending");
    /* 本地行带引用摘要（本地缓存里有原消息） */
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count == 3 && v->pending == 1 && v->items[2].msg.quoted && v->items[2].msg.quoted->content &&
          !strcmp(v->items[2].msg.quoted->content, "hola") && v->items[2].local_id && !strcmp(v->items[2].local_id, lid) &&
          !strcmp(v->items[2].msg.content, "mira https://x") && v->items[2].msg.sender_id &&
          !strcmp(v->items[2].msg.sender_id, "u1"));
    /* 本地 created_at 是现在（UTC 换算正确，不偏一天） */
    int64_t skew = v ? v->items[2].sort_us - now_us() : INT64_MAX;
    CHECK(skew > -120 * 1000000LL && skew < 120 * 1000000LL);
    cc_timeline_release(v);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_SENDING);
    CHECK(done_ok(&e, r));
    int i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"state\":\"sent\"") && strstr(e.ev[i].payload, "\"message_id\":\"s0003\"") &&
          strstr(e.ev[i].payload, lid));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001,s0002,s0003");
    char got[64];
    int dl = -1;
    CHECK(row_get(&e, "s0003", got, sizeof got, &dl));
    CHECK_STR(got, lid); /* 服务端行保留本地 ID（界面保持同一行） */
    CHECK_INT(dl, CC_DELIVERY_SENT);
    states_of(&e, lid, st, sizeof st);
    CHECK_STR(st, "sending,sent");
    CHECK_INT(send_count(&e), 0);
    body_at(0, body, sizeof body);
    CHECK(strstr(body, "\"parts\":[{\"type\":\"text\",\"text\":\"mira https://x\",\"link_preview_token\":\"tok1\"}]") != NULL);
    CHECK(strstr(body, "\"quoted_message_id\":\"s0001\"") != NULL);
    CHECK(strstr(body, "\"content\"") == NULL);
    key_of(body, key, sizeof key);
    CHECK_STR(key, lid + 6); /* 幂等键 = 本地 ID 的 UUID */
    /* 纯文字：用 content */
    r = send_text(&e, "solo", lid);
    CHECK(done_ok(&e, r));
    body_at(1, body, sizeof body);
    CHECK(starts(body, "{\"content\":\"solo\",\"idempotency_key\":\""));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001,s0002,s0003,s0004");
    CHECK_INT(s_get(&S.posts), 2);
    /* 本地数据里本地行已换成服务端行：重开会话（先读缓存）没有残留的待发行 */
    cc_timeline_close(e.c, "r1");
    CHECK(open_r1(&e));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001,s0002,s0003,s0004");
    env_close(&e);
}

/* 译前原文 original_text：请求体与本地行带原文、回执保留、WS 广播（不带原文）不冲掉、失败重发沿用同一原文、非法输入不受理 */
static const cc_message *msg_in(const cc_timeline_view *v, const char *id) {
    for (size_t i = 0; v && i < v->count; i++)
        if (v->items[i].msg.id && !strcmp(v->items[i].msg.id, id)) return &v->items[i].msg;
    return NULL;
}
void test_send_original_text(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(open_r1(&e));
    char lid[CC_SEND_LOCAL_ID_LEN], rows[512], body[2048];
    /* 请求进行中：本地行已带原文；请求体 content = 译文、original_text = 原文（去首尾空白） */
    s_step(200, 300, false, false);
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = "Hola amigo";
    in.original_text = "  你好朋友\n ";
    cc_req r = cc_send_message(e.c, "r1", &in, lid, sizeof lid);
    CHECK(r != 0);
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), strstr(rows, "local:sending") != NULL), 3000);
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    const cc_message *m = v && v->count ? &v->items[v->count - 1].msg : NULL;
    CHECK(m && m->original_text && !strcmp(m->original_text, "你好朋友") && !strcmp(m->content, "Hola amigo"));
    cc_timeline_release(v);
    CHECK(done_ok(&e, r));
    body_at(0, body, sizeof body);
    CHECK(starts(body, "{\"content\":\"Hola amigo\",\"original_text\":\"你好朋友\",\"idempotency_key\":\""));
    /* 回执（发送人视角）带原文 */
    v = cc_timeline_acquire(e.c, "r1");
    m = msg_in(v, "s0001");
    CHECK(m && m->original_text && !strcmp(m->original_text, "你好朋友"));
    cc_timeline_release(v);
    /* 回执之后 WS 广播（不带 original_text）到达：窗口里的原文保留，译文照常 */
    w_push(1);
    UNTIL(&e, w_pending() == 0, 3000);
    UNTIL(&e, false, 300);
    v = cc_timeline_acquire(e.c, "r1");
    m = msg_in(v, "s0001");
    CHECK(m && m->original_text && !strcmp(m->original_text, "你好朋友") && !strcmp(m->content, "Hola amigo"));
    cc_timeline_release(v);
    /* 广播先于回执：回执换掉本地行后原文仍在（回执带原文） */
    s_step(200, 300, false, true);
    memset(&in, 0, sizeof in);
    in.text = "Adios";
    in.original_text = "再见";
    r = cc_send_message(e.c, "r1", &in, lid, sizeof lid);
    UNTIL(&e, w_pending() == 0 && s_get(&S.posts) == 2, 3000);
    CHECK(done_ok(&e, r));
    UNTIL(&e, false, 200);
    v = cc_timeline_acquire(e.c, "r1");
    m = msg_in(v, "s0002");
    CHECK(m && m->original_text && !strcmp(m->original_text, "再见"));
    cc_timeline_release(v);
    /* 关闭再打开（读本地缓存）：原文持久化在缓存行里 */
    cc_timeline_close(e.c, "r1");
    CHECK(open_r1(&e));
    v = cc_timeline_acquire(e.c, "r1");
    m = msg_in(v, "s0002");
    CHECK(m && m->original_text && !strcmp(m->original_text, "再见"));
    cc_timeline_release(v);
    /* 失败后重发：请求体沿用同一原文与幂等键 */
    s_step(403, 0, true, false);
    memset(&in, 0, sizeof in);
    in.text = "Gracias";
    in.original_text = "谢谢";
    r = cc_send_message(e.c, "r1", &in, lid, sizeof lid);
    CHECK(failed(&e, r));
    v = cc_timeline_acquire(e.c, "r1");
    m = v && v->count ? &v->items[v->count - 1].msg : NULL;
    CHECK(m && m->original_text && !strcmp(m->original_text, "谢谢")); /* 失败的本地行仍带原文（气泡不闪没） */
    cc_timeline_release(v);
    CHECK(done_ok(&e, cc_send_retry(e.c, "r1", lid)));
    char b3[2048], b4[2048];
    body_at(2, b3, sizeof b3);
    body_at(3, b4, sizeof b4);
    CHECK(strstr(b3, "\"original_text\":\"谢谢\"") != NULL);
    CHECK_STR(b3, b4);
    /* 空白原文 = 没带；没有正文时原文无处可挂；非法 UTF-8 与超长不受理 */
    int posts = s_get(&S.posts);
    memset(&in, 0, sizeof in);
    in.text = "Solo";
    in.original_text = " \t\n ";
    CHECK(done_ok(&e, cc_send_message(e.c, "r1", &in, lid, sizeof lid)));
    body_at(4, body, sizeof body);
    CHECK(starts(body, "{\"content\":\"Solo\",\"idempotency_key\"") && strstr(body, "original_text") == NULL);
    in.original_text = "\xff\xfe";
    CHECK(cc_send_message(e.c, "r1", &in, lid, sizeof lid) == 0);
    static char big[CC_SEND_ORIGINAL_MAX * 3 + 16];
    size_t at = 0;
    for (int k = 0; k < CC_SEND_ORIGINAL_MAX; k++) at += (size_t)snprintf(big + at, sizeof big - at, "中");
    in.original_text = big; /* 恰好上限：受理 */
    CHECK(cc_send_message(e.c, "r1", &in, lid, sizeof lid) != 0);
    snprintf(big + at, sizeof big - at, "中");
    CHECK(cc_send_message(e.c, "r1", &in, lid, sizeof lid) == 0); /* 超过一个字符 */
    UNTIL(&e, s_get(&S.posts) >= posts + 2, 3000);
    env_close(&e);
}

void test_send_parts_and_validation(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    char lid[CC_SEND_LOCAL_ID_LEN], rows[512], body[2048];
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = "x";
    /* 未登录 */
    CHECK_INT(cc_send_message(e.c, "r1", &in, lid, sizeof lid), 0);
    CHECK(env_login(&e));
    CHECK(open_r1(&e));
    /* 参数不合法 */
    CHECK_INT(cc_send_message(e.c, "r/1", &in, lid, sizeof lid), 0);
    CHECK_INT(cc_send_message(e.c, "", &in, lid, sizeof lid), 0);
    CHECK_INT(cc_send_message(e.c, "r1", NULL, lid, sizeof lid), 0);
    CHECK_INT(cc_send_message(e.c, "r1", &in, lid, 10), 0);
    in.text = "   \n";
    CHECK_INT(cc_send_message(e.c, "r1", &in, lid, sizeof lid), 0); /* 空正文且没附件 */
    in.text = "\xff\xfe";
    CHECK_INT(cc_send_message(e.c, "r1", &in, lid, sizeof lid), 0); /* 非法 UTF-8 */
    in.text = NULL;
    in.link_preview_token = "tok";
    in.attachments_json = "[{\"type\":\"image\",\"key\":\"k1\"}]";
    CHECK_INT(cc_send_message(e.c, "r1", &in, lid, sizeof lid), 0); /* 令牌没有正文可挂 */
    in.link_preview_token = NULL;
    in.attachments_json = "[{\"type\":\"sticker\",\"key\":\"k1\"}]";
    CHECK_INT(cc_send_message(e.c, "r1", &in, lid, sizeof lid), 0);
    in.attachments_json = "[{\"type\":\"image\"}]";
    CHECK_INT(cc_send_message(e.c, "r1", &in, lid, sizeof lid), 0);
    in.attachments_json = "{\"type\":\"image\",\"key\":\"k\"}";
    CHECK_INT(cc_send_message(e.c, "r1", &in, lid, sizeof lid), 0);
    in.attachments_json = "[{\"type\":\"file\",\"key\":\"k\",\"extra\":{}}]";
    CHECK_INT(cc_send_message(e.c, "r1", &in, lid, sizeof lid), 0); /* extra 只给图片 */
    in.attachments_json = "[{\"type\":\"image\",\"key\":\"k\",\"size\":-1}]";
    CHECK_INT(cc_send_message(e.c, "r1", &in, lid, sizeof lid), 0);
    in.quoted_message_id = "a/b";
    in.attachments_json = "[{\"type\":\"image\",\"key\":\"k\"}]";
    CHECK_INT(cc_send_message(e.c, "r1", &in, lid, sizeof lid), 0);
    CHECK_INT(cc_send_forward(e.c, "r1", "", NULL, lid, sizeof lid), 0);
    CHECK_INT(cc_send_forward(e.c, "r1", "s1", "x?y", lid, sizeof lid), 0);
    CHECK_INT(cc_send_retry(e.c, "r1", "local-x"), 0);
    CHECK_INT(cc_send_discard(e.c, "r1", "s0001"), 0);
    /* 图文：正文在前，附件按顺序，白名单字段，未知字段丢弃 */
    s_step(200, 300, false, false);
    in.quoted_message_id = NULL;
    in.text = "caption";
    in.attachments_json = "[{\"type\":\"image\",\"key\":\"k/img1\",\"width\":640,\"height\":480,\"mime\":\"image/png\","
                          "\"bogus\":1,\"extra\":{\"sticker\":{\"pack_id\":\"p\",\"item_id\":\"i\"}}},"
                          "{\"type\":\"file\",\"key\":\"k/f2\",\"name\":\"a.pdf\",\"size\":12}]";
    cc_req r = cc_send_message(e.c, "r1", &in, lid, sizeof lid);
    CHECK(r != 0);
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), strstr(rows, "local:sending") != NULL), 3000);
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count == 1);
    if (v && v->count == 1) {
        const cc_message *m = &v->items[0].msg;
        CHECK_INT(m->part_count, 3);
        CHECK(m->type == CC_MSG_MIXED);
        CHECK(m->part_count == 3 && m->parts[0].text && !strcmp(m->parts[0].text, "caption") && m->parts[1].attachment &&
              !strcmp(m->parts[1].attachment->key, "k/img1") && m->parts[1].attachment->width == 640 &&
              m->parts[1].sticker_pack_id && m->parts[2].attachment && !strcmp(m->parts[2].attachment->key, "k/f2") &&
              m->parts[2].attachment->size == 12);
    }
    cc_timeline_release(v);
    CHECK(done_ok(&e, r));
    body_at(0, body, sizeof body);
    CHECK(strstr(body, "{\"parts\":[{\"type\":\"text\",\"text\":\"caption\"},{\"type\":\"image\",\"key\":\"k/img1\","
                       "\"mime\":\"image/png\",\"width\":640,\"height\":480,\"extra\":{\"sticker\":") == body);
    CHECK(strstr(body, "{\"type\":\"file\",\"key\":\"k/f2\",\"name\":\"a.pdf\",\"size\":12}]") != NULL);
    CHECK(strstr(body, "bogus") == NULL);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001");
    /* 只有附件 */
    in.text = NULL;
    in.attachments_json = "[{\"type\":\"video\",\"key\":\"v1\",\"duration_ms\":1500}]";
    r = cc_send_message(e.c, "r1", &in, lid, sizeof lid);
    CHECK(done_ok(&e, r));
    body_at(1, body, sizeof body);
    CHECK(starts(body, "{\"parts\":[{\"type\":\"video\",\"key\":\"v1\",\"duration_ms\":1500}],\"idempotency_key\":"));
    env_close(&e);
}

/* ---------------------------------------------------------------- 失败、重发、丢弃 */

void test_send_server_error_retry_discard(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e)); /* persist：幂等可用，但明确拒绝不重试 */
    CHECK(open_r1(&e));
    char lid[CC_SEND_LOCAL_ID_LEN], rows[512], st[256], b0[2048], b1[2048], k0[64], k1[64];
    s_step(403, 0, true, false);
    cc_req r = send_text(&e, "no", lid);
    CHECK(failed(&e, r));
    int i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"kind\":\"forbidden\"") && e.ev[i].code == 40301);
    CHECK_INT(s_get(&S.posts), 1);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "local:failed");
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_FAILED);
    /* 重发：同一个键，成功 */
    r = cc_send_retry(e.c, "r1", lid);
    CHECK(done_ok(&e, r));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001");
    states_of(&e, lid, st, sizeof st);
    CHECK_STR(st, "sending,failed,sending,sent");
    body_at(0, b0, sizeof b0);
    body_at(1, b1, sizeof b1);
    key_of(b0, k0, sizeof k0);
    key_of(b1, k1, sizeof k1);
    CHECK(k0[0] && !strcmp(k0, k1));
    CHECK_STR(b0, b1);
    /* 400：失败（不重试）；丢弃 */
    s_step(400, 0, true, false);
    r = send_text(&e, "drop me", lid);
    CHECK(failed(&e, r));
    CHECK_INT(s_get(&S.posts), 3);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001,local:failed");
    /* 别的会话、不存在的 ID：not_found（重发与丢弃都核对房间） */
    char other[CC_SEND_LOCAL_ID_LEN];
    CHECK(cc_send_new_local_id(other, sizeof other));
    r = cc_send_retry(e.c, "r1", other);
    CHECK(failed(&e, r));
    i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"kind\":\"not_found\""));
    r = cc_send_retry(e.c, "r2", lid);
    CHECK(failed(&e, r));
    i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"kind\":\"not_found\""));
    CHECK_INT(s_get(&S.posts), 3);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_FAILED);
    r = cc_send_discard(e.c, "r2", lid);
    CHECK(failed(&e, r));
    r = cc_send_discard(e.c, "r1", lid);
    CHECK(done_ok(&e, r));
    i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"state\":\"discarded\""));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001");
    states_of(&e, lid, st, sizeof st);
    CHECK_STR(st, "sending,failed,discarded");
    CHECK_INT(send_count(&e), 0);
    /* 丢弃后再丢、再重发：not_found；服务端没再收到请求 */
    CHECK(failed(&e, cc_send_discard(e.c, "r1", lid)));
    CHECK(failed(&e, cc_send_retry(e.c, "r1", lid)));
    CHECK_INT(s_get(&S.posts), 3);
    /* 重开会话：丢弃的不会从本地数据回来 */
    cc_timeline_close(e.c, "r1");
    CHECK(open_r1(&e));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001");
    /* 500（服务端可能提交后才出错）：不确定，不自动重试 */
    s_step(500, 0, false, false); /* 落库了，但回 500 */
    r = send_text(&e, "medio", lid);
    CHECK(failed(&e, r));
    CHECK_INT(s_get(&S.posts), 4);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    /* 不确定之后重发被拒（服务端的成员 / 禁言检查在幂等重放之前）：仍是不确定，状态事件带这次的失败原因 */
    s_step(403, 0, true, false);
    r = cc_send_retry(e.c, "r1", lid);
    CHECK(failed(&e, r));
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    int last = -1;
    for (int k = 0; k < e.nev; k++)
        if (e.ev[k].kind == CC_EV_SEND_STATE && !strcmp(e.ev[k].msg, lid)) last = k;
    CHECK(last >= 0 && strstr(e.ev[last].payload, "\"state\":\"uncertain\"") &&
          strstr(e.ev[last].payload, "\"status\":403") && strstr(e.ev[last].payload, "\"error\":\"boom\""));
    /* 再重发：同键重放拿到首次那条，只留一条 */
    r = cc_send_retry(e.c, "r1", lid);
    CHECK(done_ok(&e, r));
    CHECK_INT(s_get(&S.n), 2);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001,s0002");
    /* 发送中不能重发、不能丢弃（CC_ERR_BUSY），之后照常 */
    s_step(200, 300, false, false);
    r = send_text(&e, "lento", lid);
    UNTIL(&e, s_get(&S.posts) == 7, 3000);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_SENDING);
    cc_req rd = cc_send_discard(e.c, "r1", lid), rr = cc_send_retry(e.c, "r1", lid);
    CHECK(failed(&e, rd));
    CHECK(failed(&e, rr));
    i = find_req(&e, rd);
    CHECK(i >= 0 && e.ev[i].code == CC_ERR_BUSY);
    CHECK(done_ok(&e, r));
    CHECK_INT(s_get(&S.posts), 7);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001,s0002,s0003");
    env_close(&e);
}

/* ---------------------------------------------------------------- 超时与不确定 */

void test_send_timeout_nonidempotent(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    S_SET(mode, 2); /* relay_only：服务端不认幂等键 */
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(open_r1(&e));
    char lid[CC_SEND_LOCAL_ID_LEN], rows[512], st[256];
    s_step(200, 2500, false, false); /* 服务端落库了，但回执超时（客户端 1500 ms） */
    cc_req r = send_text(&e, "tal vez", lid);
    CHECK(failed(&e, r));
    int i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"kind\":\"timeout\""));
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "local:uncertain");
    UNTIL(&e, false, 800);
    CHECK_INT(s_get(&S.posts), 1); /* 不自动重提 */
    /* 重连：幂等不可用，对账不重发 */
    ws_bounce(&e, 2);
    UNTIL(&e, false, 600);
    CHECK_INT(s_get(&S.posts), 1);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    /* 实时广播不当回执：别人发的同内容、本人（其他设备）发的同内容，甚至服务端真正落库的那条（广播不带幂等键与来源
     * 设备，无从区分），都不改本机这条不确定待发行——交给用户重发或丢弃 */
    s_add_peer("tal vez"); /* s0002：发送者不是本人 */
    s_add_self("tal vez", NULL); /* s0003：本人其他设备发的同内容 */
    w_push(2);
    w_push(3);
    w_push(1);
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), strstr(rows, "s0003") != NULL && strstr(rows, "s0001") != NULL), 3000);
    UNTIL(&e, false, 300);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    CHECK_INT(send_count(&e), 1);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001,s0002,s0003,local:uncertain");
    char got[64];
    CHECK(row_get(&e, "s0003", got, sizeof got, NULL));
    CHECK_STR(got, ""); /* 其他设备那条没被认作本机这条 */
    states_of(&e, lid, st, sizeof st);
    CHECK_STR(st, "sending,uncertain");
    /* 用户选择丢弃（界面提示“可能已发送”） */
    CHECK(done_ok(&e, cc_send_discard(e.c, "r1", lid)));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001,s0002,s0003");
    CHECK_INT(s_get(&S.posts), 1);
    /* FR-027：运行模式未知时文字也不发（本地拒绝，不发请求、不建待发行）；取到设置后自动放行 */
    env_close(&e);
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(mode, 0);
    CHECK(env_login(&e));
    s_step(200, 2500, false, false);
    CHECK_INT(cc_send_check(e.c, "r1", false), CC_SEND_DENY_MODE_UNKNOWN);
    CHECK_INT((int)send_text(&e, "x", lid), 0);
    CHECK_STR(lid, "");
    UNTIL(&e, false, 300);
    CHECK_INT(s_get(&S.posts), 0);
    S_SET(mode, 2);
    int from = e.nev;
    CHECK(wait_req(&e, cc_chat_list_sync(e.c)) >= 0); /* 整体结果不论（假服务端不全）；只要通用设置取到了 */
    CHECK(settings_event(&e, from)); /* 界面据此重新调 cc_send_check */
    CHECK_INT(cc_send_check(e.c, "r1", false), CC_SEND_OK);
    r = send_text(&e, "x", lid);
    CHECK(failed(&e, r));
    UNTIL(&e, false, 800);
    CHECK_INT(s_get(&S.posts), 1); /* relay_only：不自动重提 */
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    /* 用户决定重发：同一个键（服务端不认，所以多一条——这是用户的选择） */
    r = cc_send_retry(e.c, "r1", lid);
    CHECK(done_ok(&e, r));
    CHECK_INT(s_get(&S.posts), 2);
    env_close(&e);
}

void test_send_timeout_idempotent_autoretry(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e)); /* persist */
    CHECK(ws_up(&e));
    CHECK(open_r1(&e));
    char lid[CC_SEND_LOCAL_ID_LEN], rows[512], st[256], b[2048], k[3][64];
    /* 第一次超时（已落库，广播在发送中就到了），第二次同键重放：回首次那条（原 id），只留一条 */
    s_step(200, 2500, false, true);
    cc_req r = send_text(&e, "uno", lid);
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), !strcmp(rows, "s0001,local:sending")), 3000);
    CHECK_STR(rows, "s0001,local:sending");
    CHECK(done_ok(&e, r));
    CHECK_INT(s_get(&S.posts), 2);
    CHECK_INT(s_get(&S.n), 1);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001");
    for (int j = 0; j < 2; j++) {
        body_at(j, b, sizeof b);
        key_of(b, k[j], sizeof k[j]);
    }
    CHECK(k[0][0] && !strcmp(k[0], k[1]));
    states_of(&e, lid, st, sizeof st);
    CHECK_STR(st, "sending,sent");
    /* 502 / 429 也自动重试；明确拒绝（400）不重试 */
    s_step(502, 0, true, false);
    s_step(429, 0, true, false);
    r = send_text(&e, "dos", lid);
    CHECK(done_ok(&e, r));
    CHECK_INT(s_get(&S.posts), 5);
    /* 每次都超时：最多 3 次，不确定 */
    s_step(200, 2500, false, false);
    s_step(200, 2500, true, false);
    s_step(200, 2500, true, false);
    r = send_text(&e, "tres", lid);
    CHECK(failed(&e, r));
    CHECK_INT(s_get(&S.posts), 8);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001,s0002,local:uncertain");
    UNTIL(&e, false, 600);
    CHECK_INT(s_get(&S.posts), 8);
    /* 断线重连后对账：幂等可用，自动重发一次（同一个键），服务端回首次那条 */
    ws_bounce(&e, 2);
    UNTIL(&e, send_count(&e) == 0, 5000);
    CHECK_INT(s_get(&S.posts), 9);
    CHECK_INT(s_get(&S.n), 3);
    /* 窗口换上服务端那条与 SEND_STATE sent 事件是两次发布，先后不定：两者都等 */
    UNTIL(&e,
          (rows_of(&e, rows, sizeof rows), states_of(&e, lid, st, sizeof st),
           strstr(rows, "local") == NULL && !strcmp(st, "sending,uncertain,sending,sent")),
          3000);
    CHECK_STR(rows, "s0001,s0002,s0003");
    states_of(&e, lid, st, sizeof st);
    CHECK_STR(st, "sending,uncertain,sending,sent");
    /* 一次超时后得到明确拒绝：仍算不确定（首次可能已落库） */
    s_step(200, 2500, true, false);
    s_step(400, 0, true, false);
    r = send_text(&e, "cuatro", lid);
    CHECK(failed(&e, r));
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    /* 对账重发仍然超时：一次就绪只重发一轮（含自动重试），之后不反复重提，等下一次就绪 */
    int p0 = s_get(&S.posts);
    s_step(200, 2500, true, false);
    s_step(200, 2500, true, false);
    s_step(200, 2500, true, false);
    ws_bounce(&e, 3);
    UNTIL(&e, s_get(&S.posts) == p0 + 3 && send_state(&e, lid) == CC_DELIVERY_UNCERTAIN, 9000);
    CHECK_INT(s_get(&S.posts), p0 + 3);
    UNTIL(&e, false, 1500);
    CHECK_INT(s_get(&S.posts), p0 + 3);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    /* 运行模式变成加密：就绪对账不自动重提明文，停在不确定，由用户决定（重发也被拒，只能丢弃） */
    S_SET(mode, 3);
    int from = e.nev;
    CHECK(wait_req(&e, cc_chat_list_sync(e.c)) >= 0);
    CHECK(settings_event(&e, from));
    CHECK_INT(cc_send_check(e.c, "r1", false), CC_SEND_DENY_E2EE);
    int p1 = s_get(&S.posts), rc0 = cc_send_test_reconciles(cc_core_test_send(e.c));
    ws_bounce(&e, 4);
    UNTIL(&e, cc_send_test_reconciles(cc_core_test_send(e.c)) > rc0, 5000); /* 这次就绪的对账已经跑过 */
    CHECK(cc_send_test_reconciles(cc_core_test_send(e.c)) > rc0);
    UNTIL(&e, false, 300);
    CHECK_INT(s_get(&S.posts), p1);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    CHECK_INT((int)cc_send_retry(e.c, "r1", lid), 0);
    CHECK(done_ok(&e, cc_send_discard(e.c, "r1", lid)));
    env_close(&e);
}

/* ---------------------------------------------------------------- 回执与广播 */

void test_send_broadcast_before_receipt(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    s_add_peer("a");
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(open_r1(&e));
    char lid[CC_SEND_LOCAL_ID_LEN], rows[512];
    /* 落库后先推广播，停 300 ms 再回回执：广播先到客户端 */
    s_step(200, 300, false, true);
    cc_req r = send_text(&e, "b", lid);
    UNTIL(&e, w_pending() == 0 && s_get(&S.posts) == 1, 3000);
    /* 发送中广播先到：广播的服务端行照常并入，本地行仍是发送中（不按内容认领） */
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), !strcmp(rows, "s0001,s0002,local:sending")), 3000);
    CHECK_STR(rows, "s0001,s0002,local:sending");
    CHECK(done_ok(&e, r));
    /* 广播确实先于回执到达客户端（WS 原文事件在命令结果之前） */
    int ws_at = -1;
    for (int k = 0; k < e.nev && ws_at < 0; k++)
        if (e.ev[k].kind == CC_EV_WS_EVENT && strstr(e.ev[k].payload, "\"id\":\"s0002\"")) ws_at = k;
    CHECK(ws_at >= 0 && ws_at < find_req(&e, r));
    /* 回执按消息 ID 换掉本地行：只留一条 */
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001,s0002");
    char got[64];
    int dl = -1;
    CHECK(row_get(&e, "s0002", got, sizeof got, &dl));
    CHECK_STR(got, lid);
    CHECK_INT(dl, CC_DELIVERY_SENT);
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count == 2 && v->pending == 0);
    cc_timeline_release(v);
    env_close(&e);
}

void test_send_receipt_before_broadcast(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(open_r1(&e));
    char lid[CC_SEND_LOCAL_ID_LEN], rows[512];
    cc_req r = send_text(&e, "c", lid);
    CHECK(done_ok(&e, r));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001");
    /* 回执之后广播才到，而且重复两次 */
    w_push(1);
    w_push(1);
    UNTIL(&e, w_pending() == 0, 3000);
    UNTIL(&e, false, 300);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001");
    char got[64];
    CHECK(row_get(&e, "s0001", got, sizeof got, NULL));
    CHECK_STR(got, lid); /* 广播覆盖正文，本地 ID 留着 */
    /* 别人的新消息照常并入 */
    s_add_peer("x");
    w_push(2);
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), strcmp(rows, "s0001,s0002") == 0), 3000);
    CHECK_STR(rows, "s0001,s0002");
    env_close(&e);
}

/* ---------------------------------------------------------------- 取消 */

void test_send_cancel(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e));
    CHECK(open_r1(&e));
    char lid[CC_SEND_LOCAL_ID_LEN], lid2[CC_SEND_LOCAL_ID_LEN], rows[512];
    cc_send_test_limits(3000, 0, 0);
    s_step(200, 600, true, false);
    cc_req r = send_text(&e, "slow", lid);
    cc_req r2 = send_text(&e, "queued", lid2); /* 在发送线程上排在后面 */
    UNTIL(&e, s_get(&S.posts) == 1 && send_state(&e, lid2) == CC_DELIVERY_SENDING, 3000);
    /* 排队中的取消：请求没发出，确定没落库 → 失败 */
    CHECK(cc_cancel(e.c, r2));
    /* 进行中的取消：请求已发出，结果未知 */
    CHECK(cc_cancel(e.c, r));
    CHECK(failed(&e, r));
    CHECK(failed(&e, r2));
    UNTIL(&e, false, 800);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    CHECK_INT(send_state(&e, lid2), CC_DELIVERY_FAILED);
    CHECK_INT(s_get(&S.posts), 1);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "local:uncertain,local:failed");
    /* 不确定的那条重发时排队中被取消：没发出，但曾经不确定 → 仍是不确定 */
    s_step(200, 600, true, false);
    char lid3[CC_SEND_LOCAL_ID_LEN];
    cc_req r3 = send_text(&e, "blocker", lid3);
    UNTIL(&e, s_get(&S.posts) == 2, 3000);
    cc_req r4 = cc_send_retry(e.c, "r1", lid);
    UNTIL(&e, send_state(&e, lid) == CC_DELIVERY_SENDING, 3000);
    CHECK(cc_cancel(e.c, r4));
    CHECK(failed(&e, r4));
    CHECK(wait_req(&e, r3) >= 0);
    UNTIL(&e, send_state(&e, lid) != CC_DELIVERY_SENDING, 3000);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    CHECK_INT(s_get(&S.posts), 2);
    env_close(&e);
}

/* ---------------------------------------------------------------- 会话切换 */

void test_send_session_switch(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e));
    CHECK(open_r1(&e));
    char lid[CC_SEND_LOCAL_ID_LEN], lid2[CC_SEND_LOCAL_ID_LEN], rows[512], st[256];
    /* 1) 请求中会话结束（401 → 刷新被拒）：结果丢弃，不写状态；db 里停在 SENDING */
    s_step(401, 0, true, false);
    cc_req r = send_text(&e, "revoked", lid);
    CHECK(failed(&e, r));
    int i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"kind\":\"cancelled\""));
    UNTIL(&e, false, 200);
    CHECK(cc_timeline_acquire(e.c, "r1") == NULL);
    CHECK_INT(send_count(&e), 0);
    states_of(&e, lid, st, sizeof st);
    CHECK_STR(st, "sending"); /* 之后没有失败 / 不确定事件 */
    bool ended = false;
    for (int k = 0; k < e.nev; k++) ended |= e.ev[k].kind == CC_EV_SESSION_ENDED;
    CHECK(ended);
    /* 2) 换成另一个账号：看不到上一个账号的待发行 */
    CHECK(env_login_as(&e, "bob9"));
    CHECK_INT(send_count(&e), 0);
    CHECK(open_r1(&e));
    rows_of(&e, rows, sizeof rows);
    CHECK(strstr(rows, "local") == NULL);
    CHECK(failed(&e, cc_send_retry(e.c, "r1", lid)));
    /* 3) 再登录回原账号：恢复为不确定（上次停在发送中） */
    CHECK(env_login(&e));
    CHECK_INT(send_count(&e), 1);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    CHECK(open_r1(&e));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "local:uncertain");
    /* 4) 提交时已登录、执行时已退出（退出排在前面）：以取消结束，什么都不写 */
    cc_req out = cc_auth_logout(e.c);
    r = send_text(&e, "late", lid2);
    CHECK(r != 0);
    CHECK(done_ok(&e, out));
    CHECK(failed(&e, r));
    i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"kind\":\"cancelled\""));
    states_of(&e, lid2, st, sizeof st);
    CHECK_STR(st, "");
    int posts = s_get(&S.posts);
    CHECK_INT(posts, 1);
    /* 手动退出连同待发行一起清除 */
    CHECK(env_login(&e));
    CHECK_INT(send_count(&e), 0);
    /* 5) 提交时是 alice、执行时已换成 bob（退出与登录排在前面）：以取消结束，不替 bob 发、不写 bob 的数据 */
    char lid4[CC_SEND_LOCAL_ID_LEN];
    CHECK(open_r1(&e));
    cc_timeline_close(e.c, "r1");
    S_SET(list_delay, 400);
    cc_req slow = cc_timeline_open(e.c, "r1"); /* 拉最新页慢 400 ms：占住后台线程 */
    UNTIL(&e, false, 100);
    cc_req out2 = cc_auth_logout(e.c);
    cc_req in2 = cc_auth_login(e.c, "bob9", "pw");
    r = send_text(&e, "for alice", lid4);
    CHECK(r != 0);
    CHECK(wait_req(&e, slow) >= 0);
    CHECK(done_ok(&e, out2));
    CHECK(done_ok(&e, in2));
    CHECK(failed(&e, r));
    S_SET(list_delay, 0);
    i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"kind\":\"cancelled\""));
    CHECK_INT(s_get(&S.posts), posts);
    CHECK_INT(send_count(&e), 0);
    states_of(&e, lid4, st, sizeof st);
    CHECK_STR(st, "");
    env_close(&e);
}

/* ---------------------------------------------------------------- 重启恢复 */

void test_send_restore_after_restart(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e));
    CHECK(open_r1(&e));
    char lid[CC_SEND_LOCAL_ID_LEN], lid2[CC_SEND_LOCAL_ID_LEN], lid5[CC_SEND_LOCAL_ID_LEN], rows[512];
    s_step(403, 0, true, false);
    CHECK(failed(&e, send_text(&e, "f", lid)));
    /* persist 下发出、回执超时：本地数据里记着首发时 persist（idem），重启后就绪时会自动重提 */
    cc_send_test_limits(1500, 30, 1);
    s_step(200, 2500, true, false);
    CHECK(failed(&e, send_text(&e, "t", lid5)));
    CHECK_INT(send_state(&e, lid5), CC_DELIVERY_UNCERTAIN);
    env_close(&e);
    /* 直接往本地数据写一条停在 SENDING 的待发行（模拟进程在请求中途退出） */
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(e.dir, "u1", &db), 0);
    CHECK(cc_send_new_local_id(lid2, sizeof lid2));
    char lid3[CC_SEND_LOCAL_ID_LEN], lid4[CC_SEND_LOCAL_ID_LEN];
    CHECK(cc_send_new_local_id(lid3, sizeof lid3));
    CHECK(cc_send_new_local_id(lid4, sizeof lid4));
    char j[1024], t1[40], t2[40];
    iso_ago(3600, t1);      /* 一小时前 */
    iso_ago(2 * 86400, t2); /* 两天前：超过自动重发时限 */
    snprintf(j, sizeof j,
             "{\"id\":\"%s\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"content\":\"crash\",\"created_at\":\"%s\","
             "\"_send\":{\"v\":1,\"kind\":\"message\",\"idem\":true,\"body\":{\"content\":\"crash\"}}}",
             lid2, t1);
    if (db) {
        CHECK_INT(cc_db_msg_put_pending(db, "r1", lid2, CC_DB_SENDING, j), 0);
        snprintf(j, sizeof j,
                 "{\"id\":\"%s\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"content\":\"viejo\",\"created_at\":\"%s\","
                 "\"_send\":{\"v\":1,\"kind\":\"message\",\"idem\":true,\"body\":{\"content\":\"viejo\"}}}",
                 lid3, t2);
        CHECK_INT(cc_db_msg_put_pending(db, "r1", lid3, CC_DB_UNCERTAIN, j), 0);
        /* 首发时服务端不认幂等键（relay_only / 模式未知；旧数据没有 idem 字段同样处理）：就绪时不自动重提 */
        snprintf(j, sizeof j,
                 "{\"id\":\"%s\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"content\":\"relay\",\"created_at\":\"%s\","
                 "\"_send\":{\"v\":1,\"kind\":\"message\",\"body\":{\"content\":\"relay\"}}}",
                 lid4, t1);
        CHECK_INT(cc_db_msg_put_pending(db, "r1", lid4, CC_DB_UNCERTAIN, j), 0);
        cc_db_close(db);
    }
    /* 登录恢复：SENDING 改为 UNCERTAIN 并写回本地数据（再重启也一样） */
    if (!env_open_at(&e, false, false)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e));
    CHECK_INT(send_count(&e), 5);
    CHECK_INT(send_state(&e, lid2), CC_DELIVERY_UNCERTAIN);
    env_close(&e);
    db = NULL;
    CHECK_INT(cc_db_open(e.dir, "u1", &db), 0);
    if (db) {
        cc_db_msg m;
        memset(&m, 0, sizeof m);
        CHECK_INT(cc_db_msg_get(db, "r1", lid2, &m), 0);
        CHECK_INT(m.state, CC_DB_UNCERTAIN);
        cc_db_msg_clear(&m);
        cc_db_close(db);
    }
    if (!env_open_at(&e, true, false)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e));
    CHECK_INT(send_count(&e), 5);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_FAILED);
    CHECK_INT(send_state(&e, lid2), CC_DELIVERY_UNCERTAIN);
    CHECK_INT(send_state(&e, lid3), CC_DELIVERY_UNCERTAIN);
    CHECK(open_r1(&e));
    rows_of(&e, rows, sizeof rows);
    CHECK(strstr(rows, "local:failed") && strstr(rows, "local:uncertain"));
    /* WS 就绪（幂等可用）：一小时前不确定的那条与上次会话超时的那条按时间先后自动重发（同一个键），失败的、两天前的、
     * 首发时不认键的不动 */
    int posts = s_get(&S.posts);
    CHECK(ws_up(&e));
    UNTIL(&e, send_state(&e, lid2) == -1 && send_state(&e, lid5) == -1, 5000);
    UNTIL(&e, false, 300);
    CHECK_INT(send_state(&e, lid2), -1);
    CHECK_INT(send_state(&e, lid5), -1);
    CHECK_INT(s_get(&S.posts), posts + 2);
    char b[2048], k[64];
    body_at(s_get(&S.nbodies) - 2, b, sizeof b);
    key_of(b, k, sizeof k);
    CHECK_STR(k, lid2 + 6);
    CHECK(strstr(b, "\"content\":\"crash\"") != NULL);
    body_at(s_get(&S.nbodies) - 1, b, sizeof b);
    key_of(b, k, sizeof k);
    CHECK_STR(k, lid5 + 6);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_FAILED);
    CHECK_INT(send_state(&e, lid3), CC_DELIVERY_UNCERTAIN);
    CHECK_INT(send_state(&e, lid4), CC_DELIVERY_UNCERTAIN); /* 首发时不认键的不自动重提 */
    /* 两天前那条由用户决定。恢复来的不确定条目重发被拒：仍是不确定（拒绝不能证明当初没落库） */
    s_step(403, 0, true, false);
    CHECK(failed(&e, cc_send_retry(e.c, "r1", lid3)));
    CHECK_INT(send_state(&e, lid3), CC_DELIVERY_UNCERTAIN);
    /* 再手动重发照常（同一个键） */
    CHECK(done_ok(&e, cc_send_retry(e.c, "r1", lid3)));
    CHECK_INT(s_get(&S.posts), posts + 4);
    body_at(s_get(&S.nbodies) - 1, b, sizeof b);
    key_of(b, k, sizeof k);
    CHECK_STR(k, lid3 + 6);
    CHECK(done_ok(&e, cc_send_discard(e.c, "r1", lid4)));
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), strstr(rows, "uncertain") == NULL), 3000);
    CHECK(strstr(rows, "local:failed") != NULL);
    env_close(&e);
}

/* ---------------------------------------------------------------- 转发 */

void test_send_forward(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    s_add_peer("orig");
    CHECK(env_login(&e));
    CHECK(ws_up(&e));
    CHECK(open_r1(&e));
    char lid[CC_SEND_LOCAL_ID_LEN], rows[512], b[2048], k[64];
    s_step(200, 300, false, false);
    cc_req r = cc_send_forward(e.c, "r1", "s0001", "r1", lid, sizeof lid);
    CHECK(r != 0);
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), strstr(rows, "local:sending") != NULL), 3000);
    const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count == 2 && v->items[1].msg.forward && !strcmp(v->items[1].msg.forward->message_id, "s0001") &&
          !strcmp(v->items[1].msg.content, "orig")); /* 本地行照搬原消息 */
    cc_timeline_release(v);
    CHECK(done_ok(&e, r));
    CHECK_INT(s_get(&S.forwards), 1);
    body_at(0, b, sizeof b);
    key_of(b, k, sizeof k);
    CHECK_STR(k, lid + 6);
    CHECK(starts(b, "{\"original_message_id\":\"s0001\",\"idempotency_key\":"));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001,s0002");
    /* 转发一条转发来的消息：本地行的来源与服务端一致，记最早的源消息 */
    s_step(200, 300, false, false);
    r = cc_send_forward(e.c, "r1", "s0002", "r1", lid, sizeof lid);
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), strstr(rows, "local:sending") != NULL), 3000);
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count == 3 && v->items[2].msg.forward && !strcmp(v->items[2].msg.forward->message_id, "s0001"));
    cc_timeline_release(v);
    CHECK(done_ok(&e, r));
    v = cc_timeline_acquire(e.c, "r1");
    CHECK(v && v->count == 3 && v->items[2].msg.forward && !strcmp(v->items[2].msg.forward->message_id, "s0001"));
    cc_timeline_release(v);
    /* 超时后（只试一次）：广播（同一个原消息）不当回执；断线重连后对账同键重放，服务端回首次那条 */
    cc_send_test_limits(0, 0, 1);
    s_step(200, 2500, false, false);
    r = cc_send_forward(e.c, "r1", "s0001", NULL, lid, sizeof lid);
    CHECK(failed(&e, r));
    CHECK_INT(s_get(&S.forwards), 3);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    w_push(4);
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), strstr(rows, "s0004") != NULL), 3000);
    UNTIL(&e, false, 200);
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    ws_bounce(&e, 2);
    UNTIL(&e, send_count(&e) == 0, 5000);
    CHECK_INT(s_get(&S.forwards), 4);
    CHECK_INT(s_get(&S.n), 4);
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), strstr(rows, "local") == NULL), 3000);
    CHECK_STR(rows, "s0001,s0002,s0003,s0004");
    env_close(&e);
}

/* ---------------------------------------------------------------- relay_only：待发行只在内存 */

void test_send_relay_pending_in_memory(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(mode, 2);
    CHECK(env_login(&e));
    CHECK(open_r1(&e));
    char lid[CC_SEND_LOCAL_ID_LEN], rows[512];
    s_step(403, 0, true, false);
    CHECK(failed(&e, send_text(&e, "mem", lid)));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "local:failed");
    /* 关闭再打开：db 不落盘，待发行从内存并回窗口 */
    cc_timeline_close(e.c, "r1");
    CHECK(open_r1(&e));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "local:failed");
    CHECK(done_ok(&e, cc_send_discard(e.c, "r1", lid)));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "");
    /* 2xx 但回执里没有消息、回执的 room_id 不是本房间：服务端已处理、结果未知 → 不确定（relay_only 不自动重提） */
    char lid2[CC_SEND_LOCAL_ID_LEN];
    S_SET(bad, 1);
    CHECK(failed(&e, send_text(&e, "raro", lid)));
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    S_SET(bad, 2);
    CHECK(failed(&e, send_text(&e, "ajeno", lid2)));
    CHECK_INT(send_state(&e, lid2), CC_DELIVERY_UNCERTAIN);
    CHECK_INT(s_get(&S.posts), 3);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "local:uncertain,local:uncertain");
    CHECK(done_ok(&e, cc_send_discard(e.c, "r1", lid)));
    CHECK(done_ok(&e, cc_send_discard(e.c, "r1", lid2)));
    env_close(&e);
    /* 跳转窗口接回最新：内存里的待发行照样并回（relay_only 下 db 里没有它） */
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(mode, 2);
    for (int k = 0; k < 12; k++) s_add_peer("p"); /* s0001..s0012 */
    cc_tl_test_limits(5, 0, 0, 0, 0);
    CHECK(env_login(&e));
    CHECK(open_r1(&e));
    s_step(403, 0, true, false);
    CHECK(failed(&e, send_text(&e, "mem", lid)));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0008,s0009,s0010,s0011,s0012,local:failed");
    CHECK(done_ok(&e, cc_timeline_jump(e.c, "r1", "s0002")));
    rows_of(&e, rows, sizeof rows);
    CHECK(strstr(rows, "s0002") != NULL && strstr(rows, "local") == NULL);
    for (int k = 0; k < 5; k++) {
        const cc_timeline_view *v = cc_timeline_acquire(e.c, "r1");
        bool after = v && v->has_more_after;
        cc_timeline_release(v);
        if (!after) break;
        CHECK(done_ok(&e, cc_timeline_load_newer(e.c, "r1")));
    }
    rows_of(&e, rows, sizeof rows);
    CHECK(strstr(rows, "s0012,local:failed") != NULL);
    env_close(&e);
}

/* ---------------------------------------------------------------- 本地 ID */

void test_send_local_id(void) {
    char a[CC_SEND_LOCAL_ID_LEN], b[CC_SEND_LOCAL_ID_LEN];
    CHECK(cc_send_new_local_id(a, sizeof a));
    CHECK(cc_send_new_local_id(b, sizeof b));
    CHECK(strcmp(a, b) != 0);
    CHECK_INT(strlen(a), 42);
    CHECK(a[6 + 14] == '4'); /* v4 */
    CHECK(strchr("89ab", a[6 + 19]) != NULL);
    CHECK(!cc_send_new_local_id(a, 10));
    CHECK(!cc_send_local_id_ok("local-00000000-0000-0000-0000-000000000000"));
    CHECK(!cc_send_local_id_ok("local-ABCDEF00-0000-4000-8000-000000000000"));
    CHECK(!cc_send_local_id_ok("s0001"));
    CHECK(cc_send_local_id_ok("local-abcdef00-0000-4000-8000-000000000000"));
}

/* ---------------------------------------------------------------- 401 后刷新成功：立即再试一次 */

void test_send_reauth_401(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    S_SET(mode, 2); /* 幂等不可用也重试：401 是鉴权时就被拒，确定没落库 */
    CHECK(env_login(&e));
    CHECK(open_r1(&e));
    S_SET(refresh_status, 200);
    s_step(401, 0, true, false);
    char lid[CC_SEND_LOCAL_ID_LEN], rows[256];
    cc_req r = send_text(&e, "again", lid);
    CHECK(done_ok(&e, r));
    CHECK_INT(s_get(&S.posts), 2);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001");
    /* 只再试一次：第二次仍 401 就失败（确定没落库） */
    s_step(401, 0, true, false);
    s_step(401, 0, true, false);
    s_step(401, 0, true, false);
    r = send_text(&e, "nope", lid);
    CHECK(failed(&e, r));
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_FAILED);
    /* 401 但不是令牌被拒（业务码不是 40001–40003）：换令牌也不会变，不做那次免计数的再试 */
    int ns = s_get(&S.nsteps);
    S_SET(used, ns); /* 丢掉上面没用完的 401 */
    int posts = s_get(&S.posts);
    s_step(4010, 0, true, false);
    s_step(4010, 0, true, false);
    r = send_text(&e, "denied", lid);
    CHECK(failed(&e, r));
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_FAILED);
    CHECK_INT(s_get(&S.posts), posts + 1);
    env_close(&e);
}

/* ---------------------------------------------------------------- 模块直测：请求期间会话变化 */

typedef struct {
    cc_mutex mu;
    uint64_t sess;
    int on_call; /* 1 = 请求期间换会话（模块未 reset），2 = 请求期间 reset（后台线程上的会话结束） */
    int flip;    /* > 0：第 flip 次核对会话时换会话 */
    int mode;    /* ops.relay_only 的返回：1 relay_only，0 persist，-1 不知道 */
    cc_net_cancel *fire_on_db; /* 非 NULL：命令执行中取 db 时触发它（模拟 cc_cancel 恰在命令执行中到达） */
    int block;    /* 1：下一次请求挂住，直到它的取消令牌触发（最多 3 s）；之后的请求停 100 ms 回 403 */
    int hold;     /* 1：每个请求都挂住，直到 hold 清零或它的取消令牌触发（回“已取消”；hold_ok 时回成功：服务端已收下） */
    int hold_ok;
    int tmo;      /* 1：请求以超时失败（否则以“已取消”失败） */
    int ok;       /* 1：请求成功，回执为本房间的服务端消息 s<序号> */
    int deny;       /* ops.send_mode 的返回（CC_SEND_*）；0 = 允许 */
    int deny_call;  /* > 0：第 deny_call 次请求期间把 deny 改成 CC_SEND_DENY_E2EE（模拟发送中运行模式切到加密） */
    int deny_on_db; /* 1：命令执行中取 db 时把 deny 改成 CC_SEND_DENY_E2EE（后台线程核对之后、发送线程发出之前） */
    cc_req done_req;        /* 最近一个 CC_EV_DONE 的 req 与 payload */
    char done_payload[1024];
    cc_send *s;
    int calls, wakes, states, last_state, last_fail;
} dt_ctx;

static int dt_get(dt_ctx *d, const int *f) {
    cc_mutex_lock(&d->mu);
    int v = *f;
    cc_mutex_unlock(&d->mu);
    return v;
}

static int dt_call(void *ctx, const cc_api_req *q, cc_api_result *res) {
    dt_ctx *d = (dt_ctx *)ctx;
    cc_mutex_lock(&d->mu);
    d->calls++;
    if (d->deny_call && d->calls == d->deny_call) d->deny = CC_SEND_DENY_E2EE;
    int oc = d->on_call;
    d->on_call = 0;
    if (oc == 1) d->sess++;
    int blk = d->block;
    if (blk == 1) d->block = 2;
    cc_mutex_unlock(&d->mu);
    if (oc == 2) cc_send_reset(d->s);
    memset(res, 0, sizeof *res);
    cc_mutex_lock(&d->mu);
    int hold = d->hold, ok = d->ok, n = d->calls;
    cc_mutex_unlock(&d->mu);
    if (hold) {
        while (dt_get(d, &d->hold) && !cc_net_cancel_fired(q->cancel)) cc_sleep_ms(2);
        /* 被取消：hold_ok 时算服务端已收下；被放开：按此刻的 ok */
        ok = cc_net_cancel_fired(q->cancel) ? dt_get(d, &d->hold_ok) : dt_get(d, &d->ok);
        if (!ok) {
            res->fail = CC_FAIL_CANCELLED;
            res->net_err = CC_ERR_ABORTED;
            return -1;
        }
    }
    if (ok) {
        const char *room = q->path + 7; /* "/rooms/<room>/messages…" */
        const char *e = strchr(room, '/');
        char body[256];
        snprintf(body, sizeof body,
                 "{\"message\":{\"id\":\"s%04d\",\"room_id\":\"%.*s\",\"created_at\":\"2020-01-01T00:00:00.000000Z\"}}", n,
                 e ? (int)(e - room) : 0, room);
        res->doc = cj_read(body, strlen(body), NULL);
        res->payload = cj_doc_get_root(res->doc);
        res->status = 200;
        return 0;
    }
    if (blk == 1) {
        uint64_t end = cc_now_ms() + 3000;
        while (!cc_net_cancel_fired(q->cancel) && cc_now_ms() < end) cc_sleep_ms(2);
    } else if (blk == 2) {
        cc_sleep_ms(100);
        res->fail = CC_FAIL_FORBIDDEN;
        res->status = 403;
        snprintf(res->message, sizeof res->message, "forbidden");
        return -1;
    }
    if (dt_get(d, &d->tmo)) { /* 超时：可自动重试的那类 */
        res->fail = CC_FAIL_TIMEOUT;
        res->net_err = CC_ERR_TIMEOUT;
        return -1;
    }
    res->fail = CC_FAIL_CANCELLED;
    res->net_err = CC_ERR_ABORTED;
    return -1;
}

static bool dt_session(void *ctx, uint64_t *sess, cc_session_info *me) {
    dt_ctx *d = (dt_ctx *)ctx;
    cc_mutex_lock(&d->mu);
    if (d->flip > 0 && --d->flip == 0) d->sess++; /* 第 N 次核对会话时已换了 */
    if (sess) *sess = d->sess;
    cc_mutex_unlock(&d->mu);
    if (me) {
        memset(me, 0, sizeof *me);
        me->logged_in = true;
        snprintf(me->user_id, sizeof me->user_id, "u1");
        snprintf(me->username, sizeof me->username, "alice");
    }
    return true;
}

static struct cc_db *dt_db(void *ctx) {
    dt_ctx *d = (dt_ctx *)ctx;
    cc_mutex_lock(&d->mu);
    cc_net_cancel *t = d->fire_on_db;
    d->fire_on_db = NULL;
    if (d->deny_on_db) {
        d->deny_on_db = 0;
        d->deny = CC_SEND_DENY_E2EE;
    }
    cc_mutex_unlock(&d->mu);
    if (t) cc_net_cancel_fire(t);
    return NULL;
}

static struct cc_tl *dt_tl(void *ctx) {
    (void)ctx;
    return NULL;
}

static int dt_relay(void *ctx) {
    dt_ctx *d = (dt_ctx *)ctx;
    cc_mutex_lock(&d->mu);
    int m = d->mode;
    cc_mutex_unlock(&d->mu);
    return m;
}

static void dt_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    dt_ctx *d = (dt_ctx *)ctx;
    if (kind == CC_EV_SEND_STATE) {
        cc_mutex_lock(&d->mu);
        d->states++;
        d->last_state = code;
        cc_mutex_unlock(&d->mu);
    } else if (kind == CC_EV_DONE) {
        cc_mutex_lock(&d->mu);
        d->done_req = req;
        snprintf(d->done_payload, sizeof d->done_payload, "%s", payload ? payload : "");
        cc_mutex_unlock(&d->mu);
    }
    free(message);
    free(payload);
}

static void dt_fail(void *ctx, cc_req req, const cc_api_result *r) {
    dt_ctx *d = (dt_ctx *)ctx;
    (void)req;
    cc_mutex_lock(&d->mu);
    d->last_fail = r->fail;
    cc_mutex_unlock(&d->mu);
}

static void dt_fail_local(void *ctx, cc_req req, int fail, int code, const char *msg) {
    dt_ctx *d = (dt_ctx *)ctx;
    (void)req, (void)code, (void)msg;
    cc_mutex_lock(&d->mu);
    d->last_fail = fail;
    cc_mutex_unlock(&d->mu);
}

static int dt_send_mode(void *ctx) {
    dt_ctx *d = (dt_ctx *)ctx;
    return dt_get(d, &d->deny);
}

static bool dt_nap(void *ctx, cc_net_cancel *cancel, int ms) {
    (void)ctx, (void)cancel, (void)ms;
    return true;
}

static void dt_wake(void *ctx) {
    dt_ctx *d = (dt_ctx *)ctx;
    cc_mutex_lock(&d->mu);
    d->wakes++;
    cc_mutex_unlock(&d->mu);
}

/* 等发送线程发完第 n 条，再在本线程（充当核心后台线程）落地 */
static void dt_land(dt_ctx *d, int n) {
    uint64_t end = cc_now_ms() + 3000;
    while (dt_get(d, &d->wakes) < n && cc_now_ms() < end) cc_sleep_ms(2);
    CHECK(dt_get(d, &d->wakes) >= n);
    cc_send_run(d->s, CC_SEND_CMD_DONE, 0, NULL, NULL, NULL, 0, NULL);
}

void test_send_session_changed_in_flight(void) {
    dt_ctx d;
    memset(&d, 0, sizeof d);
    cc_mutex_init(&d.mu);
    d.sess = 1;
    d.mode = 1; /* relay_only：不自动重试，每条恰好一次请求 */
    cc_send_ops ops = { &d, dt_call, dt_session, dt_db, dt_tl, dt_relay, dt_emit, dt_fail, dt_fail_local, dt_nap, dt_wake };
    d.s = cc_send_new(&ops);
    CHECK(d.s != NULL);
    if (!d.s) {
        cc_mutex_destroy(&d.mu);
        return;
    }
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = "hola";
    char *input = cc_send_input_json(&in);
    CHECK(input != NULL);
    char lid[CC_SEND_LOCAL_ID_LEN], lid2[CC_SEND_LOCAL_ID_LEN], lid3[CC_SEND_LOCAL_ID_LEN];
    CHECK(cc_send_new_local_id(lid, sizeof lid));
    CHECK(cc_send_new_local_id(lid2, sizeof lid2));
    CHECK(cc_send_new_local_id(lid3, sizeof lid3));
    /* 1) 请求期间换了会话，但模块没 reset（WS 线程上的被动结束把收尾排在队尾）：结果丢弃、以取消结束，这条记为
     *    UNCERTAIN——之后（例如同账号重新登录、收尾被丢弃）仍能丢弃或重发，不会卡在 SENDING */
    d.on_call = 1;
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 7, "r1", lid, input, 1, NULL);
    dt_land(&d, 1);
    CHECK_INT(dt_get(&d, &d.calls), 1);
    CHECK_INT(dt_get(&d, &d.last_fail), CC_FAIL_CANCELLED);
    CHECK_INT(cc_send_test_state(d.s, lid), CC_DELIVERY_UNCERTAIN);
    CHECK_INT(dt_get(&d, &d.last_state), CC_DELIVERY_UNCERTAIN);
    cc_send_run(d.s, CC_SEND_CMD_DISCARD, 8, "r1", lid, NULL, d.sess, NULL);
    CHECK_INT(cc_send_test_state(d.s, lid), -1);
    CHECK_INT(dt_get(&d, &d.last_state), CC_SEND_DISCARDED);
    /* 2) 请求期间模块被 reset（后台线程上会话结束 / 换账号）：条目已释放，什么都不写、不推状态 */
    d.on_call = 2;
    int states0 = dt_get(&d, &d.states);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 9, "r1", lid2, input, d.sess, NULL);
    dt_land(&d, 2);
    CHECK_INT(dt_get(&d, &d.calls), 2);
    CHECK_INT(dt_get(&d, &d.states), states0 + 1); /* 只有发送前的 SENDING */
    CHECK_INT(dt_get(&d, &d.last_state), CC_DELIVERY_SENDING);
    CHECK_INT(dt_get(&d, &d.last_fail), CC_FAIL_CANCELLED);
    CHECK_INT((int)cc_send_test_count(d.s), 0);
    /* 3) 发送前会话已失效（模块没 reset）：请求没发出，不记 FAILED、不用空结果报失败。新消息记 UNCERTAIN（与 db 里
     *    SENDING 的恢复结果一致）。核对顺序：run_new 一次（后台线程）、发送线程发请求前一次 → 第 2 次时换会话 */
    cc_mutex_lock(&d.mu);
    d.last_fail = 0;
    d.flip = 2;
    uint64_t sess_now = d.sess;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 10, "r1", lid3, input, sess_now, NULL);
    dt_land(&d, 3);
    CHECK_INT(dt_get(&d, &d.calls), 2); /* 没发请求 */
    CHECK_INT(cc_send_test_state(d.s, lid3), CC_DELIVERY_UNCERTAIN);
    CHECK_INT(dt_get(&d, &d.last_fail), CC_FAIL_CANCELLED);
    /* 重发 FAILED 以外的原状态同理：先让它被明确拒绝前的状态是 UNCERTAIN，重发时发送线程核对会话已变 → 退回 UNCERTAIN */
    cc_mutex_lock(&d.mu);
    d.last_fail = 0;
    d.flip = 2; /* pick_local 一次、发送线程一次 */
    sess_now = d.sess;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_RETRY, 11, "r1", lid3, NULL, sess_now, NULL);
    dt_land(&d, 4);
    CHECK_INT(dt_get(&d, &d.calls), 2); /* 没发请求 */
    CHECK_INT(cc_send_test_state(d.s, lid3), CC_DELIVERY_UNCERTAIN);
    CHECK_INT(dt_get(&d, &d.last_fail), CC_FAIL_CANCELLED);
    CHECK_INT(dt_get(&d, &d.last_state), CC_DELIVERY_UNCERTAIN);
    free(input);
    cc_send_free(d.s);
    cc_mutex_destroy(&d.mu);
}

/* 模块直测：命令执行中被取消、重发 FAILED 时会话失效、首发时的运行模式与模式变为已知后的补对账 */
void test_send_unit_rules(void) {
    dt_ctx d;
    memset(&d, 0, sizeof d);
    cc_mutex_init(&d.mu);
    d.sess = 1;
    d.mode = 0; /* persist */
    cc_send_test_limits(1000, 1, 1); /* 不自动重试：每次发送恰好一次请求 */
    cc_send_ops ops = { &d, dt_call, dt_session, dt_db, dt_tl, dt_relay, dt_emit, dt_fail, dt_fail_local, dt_nap, dt_wake };
    d.s = cc_send_new(&ops);
    CHECK(d.s != NULL);
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = "hola";
    char *input = cc_send_input_json(&in);
    cc_net_cancel *tok = cc_net_cancel_new();
    if (!d.s || !input || !tok) {
        free(input);
        cc_net_cancel_free(tok);
        cc_send_free(d.s);
        cc_mutex_destroy(&d.mu);
        cc_send_test_reset_limits();
        return;
    }
    char la[CC_SEND_LOCAL_ID_LEN], lb[CC_SEND_LOCAL_ID_LEN], lc[CC_SEND_LOCAL_ID_LEN];
    CHECK(cc_send_new_local_id(la, sizeof la));
    CHECK(cc_send_new_local_id(lb, sizeof lb));
    CHECK(cc_send_new_local_id(lc, sizeof lc));
    /* 1) 发送命令在后台线程执行中被取消（cc_cancel 先 fire 命令令牌）：这次发送随之取消——没发请求，确定没落库 → FAILED */
    cc_mutex_lock(&d.mu);
    d.fire_on_db = tok;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 20, "r1", la, input, 1, tok);
    dt_land(&d, 1);
    CHECK_INT(dt_get(&d, &d.calls), 0);
    CHECK_INT(cc_send_test_state(d.s, la), CC_DELIVERY_FAILED);
    CHECK_INT(dt_get(&d, &d.last_fail), CC_FAIL_CANCELLED);
    /* 2) 重发 FAILED 的条目，发送线程发请求前发现会话已失效：没发出，退回 FAILED（pick_local 一次、发送线程一次） */
    cc_mutex_lock(&d.mu);
    d.flip = 2;
    d.last_fail = 0;
    uint64_t sess = d.sess;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_RETRY, 21, "r1", la, NULL, sess, NULL);
    dt_land(&d, 2);
    CHECK_INT(dt_get(&d, &d.calls), 0);
    CHECK_INT(cc_send_test_state(d.s, la), CC_DELIVERY_FAILED);
    CHECK_INT(dt_get(&d, &d.last_state), CC_DELIVERY_FAILED);
    CHECK_INT(dt_get(&d, &d.last_fail), CC_FAIL_CANCELLED);
    /* 3) 首发时 relay_only（服务端不认键）：之后模式变成 persist，就绪对账也不自动重提（可能重复） */
    cc_mutex_lock(&d.mu);
    d.mode = 1;
    sess = d.sess;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 22, "r1", lb, input, sess, NULL);
    dt_land(&d, 3);
    CHECK_INT(dt_get(&d, &d.calls), 1);
    CHECK_INT(cc_send_test_state(d.s, lb), CC_DELIVERY_UNCERTAIN);
    cc_mutex_lock(&d.mu);
    d.mode = 0;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_RECONCILE, 0, NULL, NULL, NULL, 0, NULL);
    cc_sleep_ms(100);
    CHECK_INT(dt_get(&d, &d.calls), 1);
    CHECK_INT(cc_send_test_state(d.s, lb), CC_DELIVERY_UNCERTAIN);
    /* 4) 首发时 persist 的不确定条目；就绪时还不知道运行模式：跳过并记下，模式变为已知（CC_SEND_CMD_MODE）后补一次 */
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 23, "r1", lc, input, sess, NULL);
    dt_land(&d, 4);
    CHECK_INT(dt_get(&d, &d.calls), 2);
    CHECK_INT(cc_send_test_state(d.s, lc), CC_DELIVERY_UNCERTAIN);
    cc_mutex_lock(&d.mu);
    d.mode = -1;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_RECONCILE, 0, NULL, NULL, NULL, 0, NULL);
    cc_send_run(d.s, CC_SEND_CMD_MODE, 0, NULL, NULL, NULL, 0, NULL); /* 仍不知道：不动 */
    cc_sleep_ms(100);
    CHECK_INT(dt_get(&d, &d.calls), 2);
    cc_mutex_lock(&d.mu);
    d.mode = 0;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_MODE, 0, NULL, NULL, NULL, 0, NULL);
    dt_land(&d, 5);
    CHECK_INT(dt_get(&d, &d.calls), 3); /* 只有首发时 persist 的那条 */
    CHECK_INT(cc_send_test_state(d.s, lc), CC_DELIVERY_UNCERTAIN);
    CHECK_INT(cc_send_test_state(d.s, lb), CC_DELIVERY_UNCERTAIN);
    /* 补过一次就清掉：之后设置再变不再自动重提（等下一次就绪） */
    cc_send_run(d.s, CC_SEND_CMD_MODE, 0, NULL, NULL, NULL, 0, NULL);
    cc_sleep_ms(100);
    CHECK_INT(dt_get(&d, &d.calls), 3);
    /* 5) 对账作业在途时用户重发：在途的对账请求被取消；它的结果（已发出、取消 → 不确定）落地时因序号对不上而丢弃，
     *    不会把用户这次发送挤掉。用户这次被拒（403）：这条曾不确定，仍是 UNCERTAIN，失败原因是这次的 403 */
    cc_mutex_lock(&d.mu);
    d.block = 1;
    d.last_fail = 0;
    sess = d.sess;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_RECONCILE, 0, NULL, NULL, NULL, 0, NULL);
    uint64_t end = cc_now_ms() + 2000;
    while (dt_get(&d, &d.calls) < 4 && cc_now_ms() < end) cc_sleep_ms(2);
    CHECK_INT(dt_get(&d, &d.calls), 4);
    CHECK_INT(cc_send_test_state(d.s, lc), CC_DELIVERY_SENDING);
    cc_send_run(d.s, CC_SEND_CMD_RETRY, 30, "r1", lc, NULL, sess, NULL); /* 对账中的不报 BUSY */
    dt_land(&d, 7); /* 两个作业都发完再一起落地：先落的是被取消的对账作业 */
    CHECK_INT(dt_get(&d, &d.calls), 5);
    CHECK_INT(dt_get(&d, &d.last_fail), CC_FAIL_FORBIDDEN);
    CHECK_INT(cc_send_test_state(d.s, lc), CC_DELIVERY_UNCERTAIN);
    free(input);
    cc_net_cancel_free(tok);
    cc_send_free(d.s);
    cc_mutex_destroy(&d.mu);
    cc_send_test_reset_limits();
}

/* FR-027 复核（bb0fa1cae）：运行模式在后台线程与发送线程上再核对——执行前不允许不建待发行；发送中切到加密时自动重试停下；
 * 重发被拦时待发行保持原状态；后台线程核对之后、第一次发出之前切到加密：没发出，FAILED */
void test_send_unit_mode_gate(void) {
    dt_ctx d;
    memset(&d, 0, sizeof d);
    cc_mutex_init(&d.mu);
    d.sess = 1;
    d.mode = 0;                      /* persist：幂等可用，超时会自动重试 */
    cc_send_test_limits(1000, 1, 3); /* 最多 3 次 */
    cc_send_ops ops = { &d, dt_call, dt_session, dt_db, dt_tl, dt_relay, dt_emit, dt_fail, dt_fail_local, dt_nap, dt_wake,
                        NULL, dt_send_mode };
    d.s = cc_send_new(&ops);
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = "hola";
    char *input = cc_send_input_json(&in);
    char la[CC_SEND_LOCAL_ID_LEN], lb[CC_SEND_LOCAL_ID_LEN], lc[CC_SEND_LOCAL_ID_LEN];
    if (!d.s || !input || !cc_send_new_local_id(la, sizeof la) || !cc_send_new_local_id(lb, sizeof lb) ||
        !cc_send_new_local_id(lc, sizeof lc)) {
        CHECK(false);
        free(input);
        cc_send_free(d.s);
        cc_mutex_destroy(&d.mu);
        cc_send_test_reset_limits();
        return;
    }
    /* 1) 执行前已是加密模式：不建待发行、不发请求，以失败结束 */
    cc_mutex_lock(&d.mu);
    d.deny = CC_SEND_DENY_E2EE;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 40, "r1", la, input, 1, NULL);
    CHECK_INT(cc_send_test_state(d.s, la), -1);
    CHECK_INT(dt_get(&d, &d.calls), 0);
    CHECK_INT(dt_get(&d, &d.last_fail), CC_FAIL_UNKNOWN);
    /* 2) 第一次超时、请求期间模式切到加密：不再自动重试（只发 1 次），已发出过 → 不确定 */
    cc_mutex_lock(&d.mu);
    d.deny = CC_SEND_OK;
    d.deny_call = 1;
    d.tmo = 1;
    d.last_fail = 0;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 41, "r1", lb, input, 1, NULL);
    dt_land(&d, 1);
    CHECK_INT(dt_get(&d, &d.calls), 1);
    CHECK_INT(cc_send_test_state(d.s, lb), CC_DELIVERY_UNCERTAIN);
    CHECK_INT(dt_get(&d, &d.last_fail), CC_FAIL_TIMEOUT);
    /* 3) 加密模式下重发：后台线程拦下，待发行保持不确定、不发请求 */
    cc_mutex_lock(&d.mu);
    d.last_fail = 0;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_RETRY, 42, "r1", lb, NULL, 1, NULL);
    CHECK_INT(dt_get(&d, &d.calls), 1);
    CHECK_INT(cc_send_test_state(d.s, lb), CC_DELIVERY_UNCERTAIN);
    CHECK_INT(dt_get(&d, &d.last_fail), CC_FAIL_UNKNOWN);
    /* 4) 后台线程核对通过之后、发送线程第一次发出之前切到加密：一次都没发，确定没落库 → FAILED */
    cc_mutex_lock(&d.mu);
    d.deny = CC_SEND_OK;
    d.deny_call = 0;
    d.deny_on_db = 1;
    d.last_fail = 0;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 43, "r1", lc, input, 1, NULL);
    dt_land(&d, 2);
    CHECK_INT(dt_get(&d, &d.calls), 1);
    CHECK_INT(cc_send_test_state(d.s, lc), CC_DELIVERY_FAILED);
    CHECK_INT(dt_get(&d, &d.last_fail), CC_FAIL_UNKNOWN);
    /* 5) 运行模式还不知道（MODE_UNKNOWN）同样拦下 */
    char ld[CC_SEND_LOCAL_ID_LEN];
    CHECK(cc_send_new_local_id(ld, sizeof ld));
    cc_mutex_lock(&d.mu);
    d.deny = CC_SEND_DENY_MODE_UNKNOWN;
    d.last_fail = 0;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 44, "r1", ld, input, 1, NULL);
    CHECK_INT(cc_send_test_state(d.s, ld), -1);
    CHECK_INT(dt_get(&d, &d.calls), 1);
    CHECK_INT(dt_get(&d, &d.last_fail), CC_FAIL_UNKNOWN);
    free(input);
    cc_send_free(d.s);
    cc_mutex_destroy(&d.mu);
    cc_send_test_reset_limits();
}

static cc_req dt_done_req(dt_ctx *d) {
    cc_mutex_lock(&d->mu);
    cc_req r = d->done_req;
    cc_mutex_unlock(&d->mu);
    return r;
}

/* 等发送线程发完第 n 条（只等，不落地） */
static void dt_wait_wakes(dt_ctx *d, int n) {
    uint64_t end = cc_now_ms() + 3000;
    while (dt_get(d, &d->wakes) < n && cc_now_ms() < end) cc_sleep_ms(2);
    CHECK(dt_get(d, &d->wakes) >= n);
}

/* 模块直测（第三次窄复核）：线程按需扩到上限、上限打满时排队、空闲退出；对账已成功未落地时用户重发 / 丢弃采用该结果；
 * 自动重试看首发时的模式 */
void test_send_unit_threads_and_takeover(void) {
    dt_ctx d;
    memset(&d, 0, sizeof d);
    cc_mutex_init(&d.mu);
    d.sess = 1;
    d.mode = 0; /* persist */
    cc_send_test_limits(1000, 1, 1);
    cc_send_test_idle_ms(200);
    cc_send_ops ops = { &d, dt_call, dt_session, dt_db, dt_tl, dt_relay, dt_emit, dt_fail, dt_fail_local, dt_nap, dt_wake };
    d.s = cc_send_new(&ops);
    CHECK(d.s != NULL);
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = "hola";
    char *input = cc_send_input_json(&in);
    if (!d.s || !input) {
        free(input);
        cc_send_free(d.s);
        cc_mutex_destroy(&d.mu);
        cc_send_test_reset_limits();
        return;
    }
    CHECK_INT(cc_send_test_threads(d.s), 0); /* 按需启动：还没有作业就没有线程 */
    /* 1) 17 个房间各发一条，请求全部挂住：前 16 个房间各占一个线程同时在发，第 17 个房间等上限空出；放开后它照常发出 */
    cc_mutex_lock(&d.mu);
    d.hold = 1;
    cc_mutex_unlock(&d.mu);
    char lids[17][CC_SEND_LOCAL_ID_LEN];
    for (int k = 0; k < 17; k++) {
        char room[8];
        snprintf(room, sizeof room, "r%d", k + 1);
        CHECK(cc_send_new_local_id(lids[k], sizeof lids[k]));
        cc_send_run(d.s, CC_SEND_CMD_MESSAGE, (cc_req)(100 + k), room, lids[k], input, 1, NULL);
    }
    uint64_t end = cc_now_ms() + 3000;
    while (dt_get(&d, &d.calls) < 16 && cc_now_ms() < end) cc_sleep_ms(2);
    cc_sleep_ms(100);
    CHECK_INT(dt_get(&d, &d.calls), 16);
    CHECK_INT(cc_send_test_threads(d.s), 16);
    cc_mutex_lock(&d.mu);
    d.hold = 0;
    cc_mutex_unlock(&d.mu);
    dt_wait_wakes(&d, 17);
    cc_send_run(d.s, CC_SEND_CMD_DONE, 0, NULL, NULL, NULL, 0, NULL);
    CHECK_INT(dt_get(&d, &d.calls), 17);
    for (int k = 0; k < 17; k++) CHECK_INT(cc_send_test_state(d.s, lids[k]), CC_DELIVERY_UNCERTAIN);
    /* 空闲后线程退出 */
    end = cc_now_ms() + 3000;
    while (cc_send_test_threads(d.s) > 0 && cc_now_ms() < end) cc_sleep_ms(5);
    CHECK_INT(cc_send_test_threads(d.s), 0);
    /* 2) 对账作业已发成功、结果还在等落地时用户重发：采用这个结果（已发送），不再发一次 */
    for (int k = 2; k < 17; k++) {
        char room[8];
        snprintf(room, sizeof room, "r%d", k + 1);
        cc_send_run(d.s, CC_SEND_CMD_DISCARD, 0, room, lids[k], NULL, 1, NULL);
    }
    CHECK_INT((int)cc_send_test_count(d.s), 2); /* 留 r1、r2 两条 */
    cc_mutex_lock(&d.mu);
    d.ok = 1;
    cc_mutex_unlock(&d.mu);
    int calls = dt_get(&d, &d.calls), wakes = dt_get(&d, &d.wakes);
    cc_send_run(d.s, CC_SEND_CMD_RECONCILE, 0, NULL, NULL, NULL, 0, NULL); /* 对账同时只发一条：先发较早的 r1 */
    dt_wait_wakes(&d, wakes + 1);
    CHECK_INT(cc_send_test_state(d.s, lids[0]), CC_DELIVERY_SENDING); /* 已发成功，还没落地 */
    cc_send_run(d.s, CC_SEND_CMD_RETRY, 50, "r1", lids[0], NULL, 1, NULL);
    CHECK_INT(cc_send_test_state(d.s, lids[0]), -1);
    CHECK_INT((int)dt_done_req(&d), 50);
    cc_mutex_lock(&d.mu);
    CHECK(strstr(d.done_payload, "\"state\":\"sent\"") != NULL);
    CHECK(strstr(d.done_payload, "\"message_id\":\"s") != NULL);
    cc_mutex_unlock(&d.mu);
    /* 对账接着发 r2 那条；它已成功未落地时用户丢弃：同样采用（已落库，以“已发送”结束，不删服务端行） */
    dt_wait_wakes(&d, wakes + 2);
    CHECK_INT(dt_get(&d, &d.calls), calls + 2);
    cc_send_run(d.s, CC_SEND_CMD_DISCARD, 51, "r2", lids[1], NULL, 1, NULL);
    CHECK_INT(cc_send_test_state(d.s, lids[1]), -1);
    CHECK_INT((int)dt_done_req(&d), 51);
    cc_mutex_lock(&d.mu);
    CHECK(strstr(d.done_payload, "\"state\":\"sent\"") != NULL);
    cc_mutex_unlock(&d.mu);
    CHECK_INT(dt_get(&d, &d.last_state), CC_DELIVERY_SENT);
    cc_send_run(d.s, CC_SEND_CMD_DONE, 0, NULL, NULL, NULL, 0, NULL); /* 已被取走：没有可落的 */
    CHECK_INT(dt_get(&d, &d.calls), calls + 2);
    CHECK_INT((int)cc_send_test_count(d.s), 0);
    /* 3) 对账请求在途时用户丢弃，但取消前服务端已收下：丢弃照常完成；结果落地时保留服务端行，并推“已发送”提示 */
    char lq[CC_SEND_LOCAL_ID_LEN];
    CHECK(cc_send_new_local_id(lq, sizeof lq));
    cc_mutex_lock(&d.mu);
    d.ok = 0;
    cc_mutex_unlock(&d.mu);
    wakes = dt_get(&d, &d.wakes);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 70, "r1", lq, input, 1, NULL); /* persist 下超时 → 不确定 */
    dt_land(&d, wakes + 1);
    CHECK_INT(cc_send_test_state(d.s, lq), CC_DELIVERY_UNCERTAIN);
    cc_mutex_lock(&d.mu);
    d.hold = 1;
    d.hold_ok = 1;
    cc_mutex_unlock(&d.mu);
    calls = dt_get(&d, &d.calls);
    cc_send_run(d.s, CC_SEND_CMD_RECONCILE, 0, NULL, NULL, NULL, 0, NULL);
    end = cc_now_ms() + 2000;
    while (dt_get(&d, &d.calls) < calls + 1 && cc_now_ms() < end) cc_sleep_ms(2);
    CHECK_INT(cc_send_test_state(d.s, lq), CC_DELIVERY_SENDING);
    cc_send_run(d.s, CC_SEND_CMD_DISCARD, 71, "r1", lq, NULL, 1, NULL);
    CHECK_INT(cc_send_test_state(d.s, lq), -1);
    CHECK_INT((int)dt_done_req(&d), 71);
    cc_mutex_lock(&d.mu);
    CHECK(strstr(d.done_payload, "\"state\":\"discarded\"") != NULL);
    cc_mutex_unlock(&d.mu);
    CHECK_INT(dt_get(&d, &d.last_state), CC_SEND_DISCARDED);
    dt_land(&d, wakes + 2);
    CHECK_INT(dt_get(&d, &d.last_state), CC_DELIVERY_SENT);
    /* 3b) 同样的在途成功，但用户是重发（条目还在、用户这次在发）：旧结果落地时不动条目、不推“已发送”，等用户这次的回执 */
    char lp[CC_SEND_LOCAL_ID_LEN];
    CHECK(cc_send_new_local_id(lp, sizeof lp));
    cc_mutex_lock(&d.mu);
    d.hold = 0;
    d.hold_ok = 0;
    cc_mutex_unlock(&d.mu);
    wakes = dt_get(&d, &d.wakes);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 72, "r1", lp, input, 1, NULL);
    dt_land(&d, wakes + 1);
    CHECK_INT(cc_send_test_state(d.s, lp), CC_DELIVERY_UNCERTAIN);
    cc_mutex_lock(&d.mu);
    d.hold = 1;
    d.hold_ok = 1;
    cc_mutex_unlock(&d.mu);
    calls = dt_get(&d, &d.calls);
    cc_send_run(d.s, CC_SEND_CMD_RECONCILE, 0, NULL, NULL, NULL, 0, NULL);
    end = cc_now_ms() + 2000;
    while (dt_get(&d, &d.calls) < calls + 1 && cc_now_ms() < end) cc_sleep_ms(2);
    cc_send_run(d.s, CC_SEND_CMD_RETRY, 73, "r1", lp, NULL, 1, NULL); /* 取消对账（它回成功），用户这次仍挂着 */
    dt_land(&d, wakes + 2);
    CHECK_INT(cc_send_test_state(d.s, lp), CC_DELIVERY_SENDING);
    CHECK_INT(dt_get(&d, &d.last_state), CC_DELIVERY_SENDING);
    cc_mutex_lock(&d.mu);
    d.hold = 0;
    d.hold_ok = 0;
    d.ok = 1;
    cc_mutex_unlock(&d.mu);
    dt_land(&d, wakes + 3);
    CHECK_INT(cc_send_test_state(d.s, lp), -1);
    CHECK_INT((int)dt_done_req(&d), 73);
    /* 3c) 对账作业已发完但没成功（不确定）、结果还没落地时用户重发：不采用它，照常再发一次 */
    char lu[CC_SEND_LOCAL_ID_LEN];
    CHECK(cc_send_new_local_id(lu, sizeof lu));
    cc_mutex_lock(&d.mu);
    d.ok = 0;
    cc_mutex_unlock(&d.mu);
    wakes = dt_get(&d, &d.wakes);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 74, "r1", lu, input, 1, NULL);
    dt_land(&d, wakes + 1);
    calls = dt_get(&d, &d.calls);
    cc_send_run(d.s, CC_SEND_CMD_RECONCILE, 0, NULL, NULL, NULL, 0, NULL);
    dt_wait_wakes(&d, wakes + 2); /* 对账发完（不确定），未落地 */
    CHECK_INT(cc_send_test_state(d.s, lu), CC_DELIVERY_SENDING);
    cc_send_run(d.s, CC_SEND_CMD_RETRY, 75, "r1", lu, NULL, 1, NULL);
    CHECK_INT(cc_send_test_state(d.s, lu), CC_DELIVERY_SENDING);
    dt_land(&d, wakes + 3);
    CHECK_INT(dt_get(&d, &d.calls), calls + 2);
    CHECK_INT(cc_send_test_state(d.s, lu), CC_DELIVERY_UNCERTAIN);
    cc_send_run(d.s, CC_SEND_CMD_DISCARD, 76, "r1", lu, NULL, 1, NULL);
    /* 4) 自动重试看首发时的模式：relay_only 下首发的条目，之后在 persist 下重发遇超时也不自动重试 */
    cc_send_test_limits(1000, 1, 3);
    cc_mutex_lock(&d.mu);
    d.ok = 0;
    d.mode = 1;
    d.tmo = 1; /* 超时可自动重试：首发时 persist 的会重试到 3 次 */
    cc_mutex_unlock(&d.mu);
    char lr[CC_SEND_LOCAL_ID_LEN];
    CHECK(cc_send_new_local_id(lr, sizeof lr));
    wakes = dt_get(&d, &d.wakes);
    calls = dt_get(&d, &d.calls);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 60, "r1", lr, input, 1, NULL);
    dt_land(&d, wakes + 1);
    CHECK_INT(dt_get(&d, &d.calls), calls + 1);
    cc_mutex_lock(&d.mu);
    d.mode = 0;
    cc_mutex_unlock(&d.mu);
    cc_send_run(d.s, CC_SEND_CMD_RETRY, 61, "r1", lr, NULL, 1, NULL);
    dt_land(&d, wakes + 2);
    CHECK_INT(dt_get(&d, &d.calls), calls + 2); /* 只一次，不自动重试 */
    CHECK_INT(cc_send_test_state(d.s, lr), CC_DELIVERY_UNCERTAIN);
    /* 对照：persist 下首发的条目重发遇超时会自动重试（3 次） */
    char lt[CC_SEND_LOCAL_ID_LEN];
    CHECK(cc_send_new_local_id(lt, sizeof lt));
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 62, "r1", lt, input, 1, NULL);
    dt_land(&d, wakes + 3);
    CHECK_INT(dt_get(&d, &d.calls), calls + 5);
    CHECK_INT(cc_send_test_state(d.s, lt), CC_DELIVERY_UNCERTAIN);
    /* 5) 首发时 persist（认键）的条目，重发时运行模式已变 relay_only 或还不知道：服务端此刻不认键，不自动重试 */
    for (int m = 1; m >= -1; m -= 2) {
        cc_mutex_lock(&d.mu);
        d.mode = m;
        cc_mutex_unlock(&d.mu);
        int w0 = dt_get(&d, &d.wakes), c0 = dt_get(&d, &d.calls);
        cc_send_run(d.s, CC_SEND_CMD_RETRY, (cc_req)(63 + m), "r1", lt, NULL, 1, NULL);
        dt_land(&d, w0 + 1);
        CHECK_INT(dt_get(&d, &d.calls), c0 + 1); /* 只一次 */
        CHECK_INT(cc_send_test_state(d.s, lt), CC_DELIVERY_UNCERTAIN);
    }
    cc_send_run(d.s, CC_SEND_CMD_DISCARD, 66, "r1", lt, NULL, 1, NULL);
    cc_send_run(d.s, CC_SEND_CMD_DISCARD, 67, "r1", lr, NULL, 1, NULL);
    /* 6) 只剩一个空闲线程时连着交两个房间的作业：入队时都看到 idle > 0 而没起新线程，
     *    取走第一条的线程须补起一个，第二个房间不能等第一条（挂住）发完 */
    cc_send_test_limits(1000, 1, 1);
    cc_mutex_lock(&d.mu);
    d.mode = 0;
    d.tmo = 0;
    d.ok = 1;
    cc_mutex_unlock(&d.mu);
    end = cc_now_ms() + 3000;
    while (cc_send_test_threads(d.s) > 0 && cc_now_ms() < end) cc_sleep_ms(5);
    char lw[CC_SEND_LOCAL_ID_LEN], lx[CC_SEND_LOCAL_ID_LEN], ly[CC_SEND_LOCAL_ID_LEN];
    CHECK(cc_send_new_local_id(lw, sizeof lw));
    CHECK(cc_send_new_local_id(lx, sizeof lx));
    CHECK(cc_send_new_local_id(ly, sizeof ly));
    wakes = dt_get(&d, &d.wakes);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 80, "r1", lw, input, 1, NULL);
    dt_land(&d, wakes + 1);
    CHECK_INT(cc_send_test_threads(d.s), 1); /* 一个线程，正空闲等作业 */
    cc_mutex_lock(&d.mu);
    d.ok = 0;
    d.hold = 1;
    cc_mutex_unlock(&d.mu);
    calls = dt_get(&d, &d.calls);
    cc_send_test_wake_delay(d.s, 100); /* 被唤醒的空闲线程晚 100 ms 才来取：两次入队都看到 idle > 0 */
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 81, "r2", lx, input, 1, NULL);
    cc_send_run(d.s, CC_SEND_CMD_MESSAGE, 82, "r3", ly, input, 1, NULL);
    end = cc_now_ms() + 1000;
    while (dt_get(&d, &d.calls) < calls + 2 && cc_now_ms() < end) cc_sleep_ms(2);
    CHECK_INT(dt_get(&d, &d.calls), calls + 2); /* 两个房间同时在发 */
    cc_send_test_wake_delay(d.s, 0);
    cc_mutex_lock(&d.mu);
    d.hold = 0;
    cc_mutex_unlock(&d.mu);
    dt_land(&d, wakes + 3);
    free(input);
    cc_send_free(d.s);
    cc_mutex_destroy(&d.mu);
    cc_send_test_reset_limits();
}

/* ---------------------------------------------------------------- 发送不占核心后台线程 */

void test_send_worker_not_blocked(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    s_add_peer("hola");
    CHECK(env_login(&e)); /* persist：超时会自动重试 */
    CHECK(open_r1(&e));
    /* 客户端超时 5 s、服务端 6 s 才回：下面的退出若不立即取消在途请求，结果至少要等 5 s 才回来 */
    cc_send_test_limits(5000, 30, 0);
    char lid[CC_SEND_LOCAL_ID_LEN], rows[256];
    s_step(200, 6000, true, false);
    s_step(200, 6000, true, false);
    s_step(200, 6000, true, false);
    cc_req r = send_text(&e, "lento", lid);
    UNTIL(&e, s_get(&S.posts) == 1, 3000);
    /* 发送超时期间：已读详情、时间线翻页（关闭再打开拉最新页）都照常很快完成 */
    uint64_t t0 = cc_now_ms();
    cc_req rd = cc_read_details(e.c, "r1", "s0001");
    CHECK(rd != 0);
    CHECK(wait_req(&e, rd) >= 0);
    CHECK(cc_now_ms() - t0 < 1000);
    t0 = cc_now_ms();
    cc_timeline_close(e.c, "r1");
    CHECK(open_r1(&e));
    CHECK(cc_now_ms() - t0 < 1000);
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001,local:sending");
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_SENDING);
    /* 退出也不被挡：立即取消在途发送，结果丢弃，不再重试 */
    t0 = cc_now_ms();
    cc_req out = cc_auth_logout(e.c);
    CHECK(done_ok(&e, out));
    CHECK(cc_now_ms() - t0 < 1000);
    CHECK(failed(&e, r));
    CHECK(cc_now_ms() - t0 < 1500);
    int i = find_req(&e, r);
    CHECK(i >= 0 && strstr(e.ev[i].payload, "\"kind\":\"cancelled\""));
    UNTIL(&e, false, 2000);
    CHECK_INT(s_get(&S.posts), 1);
    CHECK_INT(send_count(&e), 0);
    /* 销毁核心也不被在途发送挡住 */
    CHECK(env_login(&e));
    s_step(200, 6000, true, false);
    r = send_text(&e, "otro", lid);
    UNTIL(&e, s_get(&S.posts) == 2, 3000);
    t0 = cc_now_ms();
    cc_core_destroy(e.c);
    e.c = NULL;
    CHECK(cc_now_ms() - t0 < 1000);
    env_close(&e);
}

/* ---------------------------------------------------------------- 发送线程池：房间互不阻塞、对账让位给用户 */

/* 房间 A 的发送挂住时，房间 B 的新消息照常发出；同一房间内仍按提交顺序 */
void test_send_rooms_independent(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e)); /* persist */
    cc_send_test_limits(1500, 30, 1); /* 不自动重试：每条一次请求 */
    char la[CC_SEND_LOCAL_ID_LEN], lb[CC_SEND_LOCAL_ID_LEN], lc[CC_SEND_LOCAL_ID_LEN], b[2048];
    s_step(200, 2500, true, false); /* r2 的第一条：服务端迟迟不回，客户端 1.5 s 超时 */
    cc_req ra = send_text_to(&e, "r2", "uno", la);
    UNTIL(&e, s_get(&S.posts) == 1, 3000);
    cc_req rb = send_text_to(&e, "r2", "dos", lb); /* 同一房间：排在第一条之后 */
    uint64_t t0 = cc_now_ms();
    cc_req rc = send_text_to(&e, "r3", "tres", lc); /* 另一个房间：不等 */
    CHECK(done_ok(&e, rc));
    CHECK(cc_now_ms() - t0 < 1000);
    CHECK_INT(s_get(&S.posts), 2);
    body_at(1, b, sizeof b);
    CHECK(strstr(b, "\"content\":\"tres\"") != NULL);
    CHECK_INT(send_state(&e, lb), CC_DELIVERY_SENDING);
    CHECK(failed(&e, ra));
    CHECK_INT(send_state(&e, la), CC_DELIVERY_UNCERTAIN);
    CHECK(done_ok(&e, rb));
    CHECK_INT(s_get(&S.posts), 3);
    body_at(2, b, sizeof b);
    CHECK(strstr(b, "\"content\":\"dos\"") != NULL);
    env_close(&e);
}

static void s_slow(const char *text) {
    cc_mutex_lock(&S.mu);
    snprintf(S.slow, sizeof S.slow, "%s", text ? text : "");
    cc_mutex_unlock(&S.mu);
}

/* 重连对账积压（每条都要等到超时，且分布在多个房间）时：用户新发的消息不被挡（对账同时只发一条，不占满线程池）；对账中的
 * 条目可以丢弃、可以由用户重发（取消对应的对账作业） */
void test_send_reconcile_yields(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e)); /* persist */
    CHECK(ws_up(&e));
    CHECK(open_r1(&e));
    cc_send_test_limits(1500, 30, 1);
    char la[CC_SEND_LOCAL_ID_LEN], lb[CC_SEND_LOCAL_ID_LEN], lc[CC_SEND_LOCAL_ID_LEN], ld[CC_SEND_LOCAL_ID_LEN];
    char lx[3][CC_SEND_LOCAL_ID_LEN], rows[512];
    s_slow("lento"); /* 服务端对 "lento" 一律不落库、2.5 s 后才回：客户端超时，记为不确定 */
    cc_req ra = send_text(&e, "lento", la), rb = send_text(&e, "lento", lb), rc = send_text(&e, "lento", lc);
    cc_req rx[3];
    static const char *const rooms[3] = { "r2", "r3", "r4" };
    for (int k = 0; k < 3; k++) rx[k] = send_text_to(&e, rooms[k], "lento", lx[k]);
    CHECK(failed(&e, ra) && failed(&e, rb) && failed(&e, rc));
    for (int k = 0; k < 3; k++) CHECK(failed(&e, rx[k]));
    CHECK_INT(send_state(&e, lc), CC_DELIVERY_UNCERTAIN);
    int base = s_get(&S.posts);
    CHECK_INT(base, 6);
    /* 重连：六条都进入对账（SENDING），对账同时只发一条（最早的 a），又挂住 */
    ws_bounce(&e, 2);
    UNTIL(&e, s_get(&S.posts) == base + 1, 3000);
    CHECK_INT(send_state(&e, la), CC_DELIVERY_SENDING);
    CHECK_INT(send_state(&e, lb), CC_DELIVERY_SENDING);
    CHECK_INT(send_state(&e, lx[2]), CC_DELIVERY_SENDING);
    UNTIL(&e, false, 200);
    CHECK_INT(s_get(&S.posts), base + 1);
    /* 用户新发的消息不等对账 */
    uint64_t t0 = cc_now_ms();
    CHECK(done_ok(&e, send_text(&e, "nuevo", ld)));
    CHECK(cc_now_ms() - t0 < 1000);
    CHECK_INT(s_get(&S.posts), base + 2);
    /* 排队中的对账条目：丢弃成功（不报 BUSY），之后也不会再发 */
    CHECK(done_ok(&e, cc_send_discard(e.c, "r1", lc)));
    CHECK_INT(send_state(&e, lc), -1);
    /* 排队中的对账条目：用户重发——取消对账作业，按用户的发送立即发出（同一个键） */
    s_slow(NULL);
    t0 = cc_now_ms();
    CHECK(done_ok(&e, cc_send_retry(e.c, "r1", lb)));
    CHECK(cc_now_ms() - t0 < 1000);
    CHECK_INT(send_state(&e, lb), -1);
    CHECK_INT(s_get(&S.posts), base + 3);
    /* 在途的对账条目：丢弃成功，在途请求被取消 */
    t0 = cc_now_ms();
    CHECK(done_ok(&e, cc_send_discard(e.c, "r1", la)));
    CHECK(cc_now_ms() - t0 < 1000);
    CHECK_INT(send_state(&e, la), -1);
    /* 其余房间的对账条目随后逐条发出并确认；被取消的对账作业落地时什么都不改、不再发 */
    UNTIL(&e, send_count(&e) == 0, 5000);
    UNTIL(&e, false, 300);
    CHECK_INT(send_count(&e), 0);
    CHECK_INT(s_get(&S.posts), base + 6);
    rows_of(&e, rows, sizeof rows);
    CHECK(strstr(rows, "local") == NULL);
    env_close(&e);
}

/* T083 的 join 生效后补拉与发送：真实 join 时限下，persist 补拉先带回服务端行、回执后到，只留一行且状态正确 */
void test_send_join_backfill(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    cc_wss_test_reset_join_timing(); /* 真实时限：静默 300 ms、等 joined 5 s（不用测试进程的 1 小时） */
    cc_mutex_lock(&W.mu);
    W.join_reply = 1;
    W.join_hold = 1;
    cc_mutex_unlock(&W.mu);
    CHECK(env_login(&e)); /* persist */
    CHECK(ws_up(&e));
    CHECK(open_r1(&e)); /* 打开的时间线房间发出 join，服务端暂不回 joined */
    cc_send_test_limits(5000, 30, 1);
    char lid[CC_SEND_LOCAL_ID_LEN], rows[256], st[128];
    s_step(200, 2500, false, false); /* 服务端立即落库，回执 2.5 s 后才到 */
    cc_req r = send_text(&e, "cruzado", lid);
    UNTIL(&e, s_get(&S.posts) == 1, 3000);
    /* join 生效 → 静默 300 ms → 补拉带回 s0001，此时回执还没到：服务端行与发送中的本地行并存 */
    cc_mutex_lock(&W.mu);
    W.join_hold = 0;
    cc_mutex_unlock(&W.mu);
    UNTIL(&e, (rows_of(&e, rows, sizeof rows), strstr(rows, "s0001") != NULL), 2000);
    CHECK_STR(rows, "s0001,local:sending");
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_SENDING);
    /* 回执到：本地行换成服务端行，按 ID 去重只留一行 */
    CHECK(done_ok(&e, r));
    rows_of(&e, rows, sizeof rows);
    CHECK_STR(rows, "s0001");
    CHECK_INT(send_state(&e, lid), -1);
    states_of(&e, lid, st, sizeof st);
    CHECK_STR(st, "sending,sent");
    char got[64] = "";
    int dl = -1;
    CHECK(row_get(&e, "s0001", got, sizeof got, &dl));
    CHECK_STR(got, lid);
    CHECK_INT(dl, CC_DELIVERY_SENT);
    env_close(&e);
    cc_wss_test_join_timing(300, T_JOIN_WAIT_MS); /* 回到 test_main 的设置 */
}

/* 就绪时还不知道运行模式（通用设置没拉到）：对账先跳过；之后设置拉到、确认是 persist，补一次对账（只此一次） */
void test_send_mode_known_late(void) {
    env e;
    if (!env_open(&e, true)) {
        env_close(&e);
        return;
    }
    S_SET(mode, 0); /* /settings/general 404：运行模式未知 */
    CHECK(env_login(&e));
    env_close(&e);
    cc_db *db = NULL;
    CHECK_INT(cc_db_open(e.dir, "u1", &db), 0);
    char lid[CC_SEND_LOCAL_ID_LEN], j[1024], t1[40];
    CHECK(cc_send_new_local_id(lid, sizeof lid));
    iso_ago(600, t1);
    snprintf(j, sizeof j,
             "{\"id\":\"%s\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"content\":\"tarde\",\"created_at\":\"%s\","
             "\"_send\":{\"v\":1,\"kind\":\"message\",\"idem\":true,\"body\":{\"content\":\"tarde\"}}}",
             lid, t1);
    if (db) {
        CHECK_INT(cc_db_msg_put_pending(db, "r1", lid, CC_DB_UNCERTAIN, j), 0);
        cc_db_close(db);
    }
    if (!env_open_at(&e, true, false)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e));
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    CHECK(ws_up(&e));
    UNTIL(&e, false, 600);
    CHECK_INT(s_get(&S.posts), 0); /* 模式未知：不自动重提 */
    CHECK_INT(send_state(&e, lid), CC_DELIVERY_UNCERTAIN);
    /* 设置拉到了（persist）：补一次对账，同键重发得到回执 */
    S_SET(mode, 1);
    CHECK(cc_chat_list_sync(e.c) != 0);
    UNTIL(&e, send_state(&e, lid) == -1, 3000);
    CHECK_INT(send_state(&e, lid), -1);
    CHECK_INT(s_get(&S.posts), 1);
    char b[2048], k[64];
    body_at(0, b, sizeof b);
    key_of(b, k, sizeof k);
    CHECK_STR(k, lid + 6);
    env_close(&e);
}

/* 5 个房间的发送同时挂住时，新房间的消息照常发出（线程按需扩，上限 16；旧的 4 线程池下第 5 个房间就要等）。
 * 只挂 5 个：macOS 的 NSURLSession 对 HTTP/1.1 每个主机默认最多 6 条并发连接（测试服务端是 HTTP/1.1），第 7 条请求会在
 * 系统网络层排队，与本模块无关；16 个以上房间的上限行为由 test_send_unit_threads_and_takeover 直测。 */
void test_send_many_rooms_hung(void) {
    env e;
    if (!env_open(&e, false)) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e)); /* persist */
    cc_send_test_limits(1500, 30, 1);
    s_slow("lento");
    char lid[5][CC_SEND_LOCAL_ID_LEN], ln[CC_SEND_LOCAL_ID_LEN];
    cc_req r[5];
    for (int k = 0; k < 5; k++) {
        char room[8];
        snprintf(room, sizeof room, "r%d", k + 2);
        r[k] = send_text_to(&e, room, "lento", lid[k]);
    }
    UNTIL(&e, s_get(&S.posts) == 5, 1000); /* 五个房间同时在发 */
    CHECK_INT(s_get(&S.posts), 5);
    uint64_t t0 = cc_now_ms();
    CHECK(done_ok(&e, send_text_to(&e, "r20", "rapido", ln)));
    CHECK(cc_now_ms() - t0 < 700); /* 远早于挂住的那些超时（1.5 s） */
    for (int k = 0; k < 5; k++) CHECK(failed(&e, r[k]));
    for (int k = 0; k < 5; k++) CHECK_INT(send_state(&e, lid[k]), CC_DELIVERY_UNCERTAIN);
    env_close(&e);
}
