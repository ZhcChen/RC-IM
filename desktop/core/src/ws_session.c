/* WebSocket 会话（022 T076），规则见 ws_session.h。 */
#include "ws_session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_model.h"
#include "crypto.h"
#include "model_json.h"
#include "thread.h"

#define SLICE_MS 100 /* 收消息的最长一次等待：期间到达的停止、重连、上行请求最晚这么久后处理 */
#define NET_RESET_GAP_MS 5000 /* 网络变化入口清零退避的最小间隔：网络抖动时不让退避失效 */
#define POLICY_ERR_MS 2000    /* 1008 的说明只采用关闭前这么久内收到的 error */

enum { NOW_RESUMED = 1, NOW_NETWORK = 2 }; /* now_flags 位 */

/* join 生效后的静默与等 joined 的时限（毫秒） */
#define JOIN_SETTLE_MS 300
#define JOIN_WAIT_MS 5000
static uint32_t g_join_settle = JOIN_SETTLE_MS, g_join_wait = JOIN_WAIT_MS;

void cc_wss_test_join_timing(uint32_t settle_ms, uint32_t wait_ms) {
    if (settle_ms) g_join_settle = settle_ms;
    if (wait_ms) g_join_wait = wait_ms;
}

void cc_wss_test_reset_join_timing(void) {
    g_join_settle = JOIN_SETTLE_MS;
    g_join_wait = JOIN_WAIT_MS;
}

/* 一次连接的结局 */
enum { O_STOP = 0, O_FAIL = 1, O_FORCED = 2, O_AUTH = 3, O_HALT = 4 };

typedef struct {
    int kind;
    bool was_ready;
    int close_code; /* 对方关闭帧的码 */
    int error;      /* CC_ERR_* 或握手 HTTP 状态（正数） */
    int halt;       /* O_HALT 的 CC_WS_STOP_* */
    char msg[256];
} outcome;

struct cc_wss {
    cc_net *net;
    cc_auth *auth;
    char *ws_url, *platform, *version, *build;
    int channel;
    cc_wss_hooks hooks;
    cc_wss_timing t;

    cc_mutex mu;     /* 保护以下字段 */
    cc_cond cv;
    cc_mutex disp;   /* 回调串行化：持有它检查“这一轮还有效”再回调；stop 持有它改代次，保证 stop 返回后不再有旧回调 */
    cc_thread thread;
    bool started, quit, want;
    uint64_t run_gen;    /* start / stop 各加一 */
    uint64_t bound_sess; /* 鉴权模式：这一轮绑定的会话代次 */
    int now_flags;
    bool fg, fg_dirty;
    char qr_id[40];
    char qr_secret[128]; /* 订阅凭据：只在内存，换订阅或销毁时清零 */
    bool qr_dirty;
    cc_net_cancel *refresh_cancel; /* 正在进行的令牌刷新（stop 时 fire：自己发起的刷新请求也随之结束） */
    uint64_t net_reset_at;         /* 上次因网络变化清零退避的时刻（只由会话线程读写） */
    int fail_sends;                /* 测试用：接下来这么多次发送直接按失败处理 */
    cc_ws_status st;
    /* T080：要订阅的房间（cc_wss_set_rooms）与本连接待发的 join（受 mu 保护）；每次新连接就绪后全部重发。
     * extra：额外订阅（打开的时间线房间，cc_wss_set_extra_rooms），与 rooms 互不覆盖，重连时取并集 */
    char **rooms, **join_q, **extra;
    size_t nrooms, njoin, nextra;
    /* 输入状态上行（cc_wss_send_typing）：待发的 {room, on}，同一房间只留最新一条；新连接与停止时清空（不补发） */
    struct typing_item {
        char *room;
        bool on;
    } tq[16];
    size_t ntq;
    /* join 跟踪（只由会话线程读写）：
     * jw：本连接已发出、还没得到答复的 join，按发送顺序。服务端对一条连接的帧逐个串行处理，答复也按序到达：
     *     joined 带房间，按房间去掉最早的一条；被拒只回不带房间的 error，去掉最早的一条。
     *     orphan：本批等满时限后还没答复的旧 join 不删，标成孤儿留在队首，迟到的答复先消耗它们，不会错剔下一批；
     *     孤儿再等一个时限（orphan_deadline）仍没答复就丢弃（服务端出站队列满会丢帧，答复可能永远不来）。
     *     ghosts：已丢弃、答复可能仍会迟到的孤儿条数（再保留一个时限，ghost_deadline）。没对上号的答复先抵扣它们，
     *     不去剔后来批次的条目——宁可让新批次等满时限，也不提前回调。丢弃时带 resend 的孤儿照样补发一次。
     *     resend：这条还没答复时房间被移出又加回（没重发）；它若被拒，自动补发一次 join。
     * njw_live：jw 里非孤儿的条数，为 0 时本批答复完。
     * jb：本批发出过的房间（去重，回调时交给调用方；记不下时 jb_all 表示“不知道，按全部处理”）。
     * jw_deadline：本批等待时限，从本批第一条起算，后续 join 不顺延。settle_at：“这一批生效后”的回调时刻。
     * amb：有 join 未答复期间又发过 presence。presence 失败也回“连接未认证”，此后这条文案不再当作 join 被拒。 */
    struct jw_item {
        char *room;
        bool orphan, resend;
    } *jw;
    size_t njw, capjw, njw_live;
    char **jb;
    size_t njb, capjb;
    bool jb_all, amb;
    uint64_t jw_deadline, settle_at, orphan_deadline, ghost_deadline;
    size_t ghosts;
};

static void tq_clear_locked(cc_wss *w) {
    for (size_t i = 0; i < w->ntq; i++) free(w->tq[i].room);
    w->ntq = 0;
}

static void rooms_free(char **v, size_t n) {
    for (size_t i = 0; v && i < n; i++) free(v[i]);
    free(v);
}
static void rooms_requeue_all_locked(cc_wss *w);

/* 会话线程：清掉等 joined 的记录（新连接、断开） */
static bool alive(cc_wss *w, uint64_t gen);
static bool session_changed(cc_wss *w);
static char *dup_str(const char *s);
static const char *chan_name(const cc_wss *w);

/* 本批（回调交出的房间）清空 */
static void jb_clear(cc_wss *w) {
    rooms_free(w->jb, w->njb);
    w->jb = NULL;
    w->njb = w->capjb = 0;
    w->jb_all = false;
}

static void jw_clear(cc_wss *w) {
    for (size_t i = 0; i < w->njw; i++) free(w->jw[i].room);
    free(w->jw);
    w->jw = NULL;
    w->njw = w->capjw = w->njw_live = 0;
    w->jw_deadline = w->settle_at = w->orphan_deadline = w->ghost_deadline = 0;
    w->ghosts = 0;
    w->amb = false;
    jb_clear(w);
}

static bool grow(void **v, size_t n, size_t *cap, size_t elem) {
    if (n < *cap) return true;
    size_t nc = *cap ? *cap * 2 : 16;
    void *nv = realloc(*v, nc * elem);
    if (!nv) return false;
    *v = nv;
    *cap = nc;
    return true;
}

static bool rooms_has(char *const *v, size_t n, const char *id);

/* 会话线程：这个房间本批已发出 join、还没答复（非孤儿）的最后一条；没有为 -1 */
static ptrdiff_t jw_live_find(const cc_wss *w, const char *room) {
    for (size_t i = w->njw; i-- > 0;)
        if (!w->jw[i].orphan && strcmp(w->jw[i].room, room) == 0) return (ptrdiff_t)i;
    return -1;
}

/* 会话线程：记一个已发出的 join（接管 room）。本批的等待时限只在本批第一条时设定（后续 join 不顺延）；
 * 记不下时这一条不等（若此时没有别的在等，照样安排回调），回调里的房间清单记不下时按全部处理 */
static void jw_add(cc_wss *w, char *room) {
    uint64_t now = cc_now_ms();
    if (!w->njw_live) w->jw_deadline = now + g_join_wait;
    w->settle_at = 0;
    if (!w->jb_all && !rooms_has(w->jb, w->njb, room)) {
        char *b = grow((void **)&w->jb, w->njb, &w->capjb, sizeof *w->jb) ? dup_str(room) : NULL;
        if (b) w->jb[w->njb++] = b;
        else w->jb_all = true;
    }
    if (!grow((void **)&w->jw, w->njw, &w->capjw, sizeof *w->jw)) {
        cc_log(CC_LOG_WARN, chan_name(w), "join wait: out of memory, not waiting for joined");
        free(room);
        if (!w->njw_live) {
            w->jw_deadline = 0;
            w->settle_at = now + g_join_settle;
        }
        return;
    }
    w->jw[w->njw].room = room;
    w->jw[w->njw].orphan = w->jw[w->njw].resend = false;
    w->njw++;
    w->njw_live++;
}

/* 会话线程：去掉第 i 条（保持发送顺序）。本批的最后一条答复时安排回调；返回被去掉的房间（调用方释放） */
static char *jw_take(cc_wss *w, size_t i, bool *resend) {
    struct jw_item it = w->jw[i];
    memmove(w->jw + i, w->jw + i + 1, (w->njw - i - 1) * sizeof *w->jw);
    w->njw--;
    if (!w->njw) w->amb = false;
    if (resend) *resend = it.resend;
    if (!it.orphan && --w->njw_live == 0) {
        w->jw_deadline = 0;
        w->settle_at = cc_now_ms() + g_join_settle;
    }
    return it.room;
}

/* 会话线程：一条没对上号的答复，若有已丢弃孤儿（时限内）就算它们的、返回 true */
static bool jw_ghost_take(cc_wss *w) {
    if (w->ghosts && cc_now_ms() >= w->ghost_deadline) w->ghosts = 0;
    if (!w->ghosts) return false;
    w->ghosts--;
    return true;
}

/* 会话线程：房间仍在订阅集合里时补发一次 join（接管 room） */
static void jw_requeue(cc_wss *w, char *room) {
    cc_mutex_lock(&w->mu);
    bool want = rooms_has(w->rooms, w->nrooms, room) || rooms_has(w->extra, w->nextra, room);
    char **q = want ? realloc(w->join_q, (w->njoin + 1) * sizeof *q) : NULL;
    if (q) {
        w->join_q = q;
        q[w->njoin++] = room;
        room = NULL;
    }
    cc_mutex_unlock(&w->mu);
    if (want && room) cc_log(CC_LOG_WARN, chan_name(w), "join resend: out of memory");
    free(room);
}

/* 会话线程：收到 joined。去掉这个房间最早的一条（孤儿在前，先消耗）；不在等的 joined 算已丢弃孤儿的迟到答复 */
static void jw_joined(cc_wss *w, const char *room) {
    if (!room) return;
    for (size_t i = 0; i < w->njw; i++)
        if (strcmp(w->jw[i].room, room) == 0) {
            free(jw_take(w, i, NULL));
            return;
        }
    (void)jw_ghost_take(w);
}

/* 会话线程：join 被拒（服务端只回 error、不带房间）：按发送顺序它是最早还没答复的那条（可能是孤儿）。
 * 那条在等答复期间房间被移出又加回、且仍在订阅集合里：补发一次 join（这次被拒的可能是加回之前的成员状态） */
static void jw_rejected(cc_wss *w) {
    if (jw_ghost_take(w)) return; /* 已丢弃孤儿的迟到答复（它们比队里的都早） */
    if (!w->njw) return;
    bool resend = false;
    char *room = jw_take(w, 0, &resend);
    if (resend) jw_requeue(w, room);
    else free(room);
}

/* 会话线程：本批等满时限。还没答复的标成孤儿（留在队首等迟到的答复），孤儿再等一个时限 */
static void jw_expire(cc_wss *w, uint64_t now) {
    cc_log(CC_LOG_WARN, chan_name(w), "join: %zu without reply after %u ms", w->njw_live, (unsigned)g_join_wait);
    for (size_t i = 0; i < w->njw; i++) w->jw[i].orphan = true;
    w->njw_live = 0;
    w->jw_deadline = 0;
    w->orphan_deadline = now + g_join_wait;
    w->settle_at = now + g_join_settle; /* 本批房间清单保留，照常回调 */
}

/* 会话线程：孤儿等满第二个时限：丢弃（孤儿都在队首） */
static void jw_drop_orphans(cc_wss *w) {
    size_t k = 0;
    for (; k < w->njw && w->jw[k].orphan; k++) {
        if (w->jw[k].resend) jw_requeue(w, w->jw[k].room); /* 不知道它被拒没有：补发一次（重复 join 无害） */
        else free(w->jw[k].room);
    }
    uint64_t now = cc_now_ms();
    if (w->ghosts && now >= w->ghost_deadline) w->ghosts = 0; /* 上一轮的已过期 */
    w->ghosts += k;
    w->ghost_deadline = now + g_join_wait;
    memmove(w->jw, w->jw + k, (w->njw - k) * sizeof *w->jw);
    w->njw -= k;
    if (!w->njw) w->amb = false;
    w->orphan_deadline = 0;
}

/* 服务端处理 join 失败时回的 error（api/src/websocket/mod.rs ClientEvent::Join 及其调用的 subscribe_room、
 * PubSubHub::sync_room；Parse error 来自房间 ID 不是 UUID 的 join）。返回 0 不是，1 是，
 * 2 可能是（“连接未认证”：presence 失败也回这句，有 join 未答复期间发过 presence 时不算）。
 * 这是按文案识别：服务端改了文案就退回等满时限；出站队列满时服务端会丢掉答复帧，丢了 joined 的那条等满时限，
 * 丢了 error 则下一条 error 会剔错一条（对应的批次等满时限后照样回调，孤儿再过一个时限丢弃）。 */
static int join_rejection(const char *msg) {
    static const char *const known[] = { "forbidden: not a member of this room", "room authorization unavailable",
                                         "invalid user_id", "pubsub hub unavailable", "pubsub hub sync timed out",
                                         "pubsub hub stopped" };
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++)
        if (strcmp(msg, known[i]) == 0) return 1;
    if (strncmp(msg, "Parse error:", 12) == 0) return 1; /* 本连接只有 join 带外部输入（房间 ID） */
    if (strcmp(msg, "连接未认证") == 0) return 2;
    return 0;
}

static void joined_cb(cc_wss *w, uint64_t gen) {
    cc_mutex_lock(&w->disp);
    cc_mutex_lock(&w->mu);
    uint64_t sess = w->bound_sess;
    cc_mutex_unlock(&w->mu);
    bool ok = alive(w, gen) && !session_changed(w); /* 换了账号或会话：旧批次不回调 */
    if (ok && w->hooks.on_joined)
        w->hooks.on_joined(w->hooks.ctx, w->channel, sess, w->jb_all ? NULL : (const char *const *)w->jb,
                           w->jb_all ? 0 : w->njb);
    cc_mutex_unlock(&w->disp);
    jb_clear(w);
}
static int send_joins(cc_wss *w, cc_net_ws *ws);
static int send_typings(cc_wss *w, cc_net_ws *ws);

/* ---------------------------------------------------------------- 小工具 */

static char *dup_str(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static void wipe_buf(char *p, size_t n) {
    volatile char *v = p;
    while (n--) *v++ = 0;
}

static void wipe_free(char *s) {
    if (!s) return;
    volatile char *v = s;
    while (*v) *v++ = 0;
    free(s);
}

void cc_wss_timing_default(cc_wss_timing *t) {
    t->base_ms = 1000;
    t->max_ms = 30000;
    t->jitter_pct = 20;
    t->heartbeat_ms = 15000;
    t->heartbeat_timeout_ms = 8000;
    t->connect_timeout_ms = 10000;
    t->auth_timeout_ms = 8000;
    t->refresh_timeout_ms = 15000;
    t->max_message_bytes = 0;
}

uint32_t cc_wss_backoff_ms(const cc_wss_timing *t, int attempt, double r01) {
    double base = t->base_ms > 0 ? t->base_ms : 0;
    double max = t->max_ms > base ? t->max_ms : base;
    for (int i = 1; i < attempt && base < max; i++) base *= 2; /* 逐步翻倍到上限，不会溢出 */
    if (base > max) base = max;
    if (r01 < 0) r01 = 0;
    if (r01 > 1) r01 = 1;
    double j = (t->jitter_pct < 0 ? 0 : t->jitter_pct > 100 ? 100 : t->jitter_pct) / 100.0;
    /* 到上限后只向下抖动 [1-j, 1]×max：iOS 是 ±j 再截到上限，一半样本正好落在 max 上，大量客户端在同一时刻重连；
     * 这里让上限附近仍然均匀分散 */
    double d = base >= max ? max * (1.0 - j * r01) : base * (1.0 + j * (2.0 * r01 - 1.0));
    if (d > max) d = max;
    if (d < 0) d = 0;
    return (uint32_t)(d + 0.5);
}

static double rand01(void) {
    uint32_t r = 0;
    if (cc_random_bytes(&r, sizeof r) != 0) return 0.5;
    return r / 4294967296.0;
}

static bool is_uuid(const char *s) {
    if (!s || strlen(s) != 36) return false;
    for (int i = 0; i < 36; i++) {
        char c = s[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
            return false;
        }
    }
    return true;
}

static bool ieq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return false;
    }
    return *a == *b;
}

static const char *state_name(int s) {
    switch (s) {
    case CC_WS_STATE_CONNECTING: return "connecting";
    case CC_WS_STATE_AUTHENTICATING: return "authenticating";
    case CC_WS_STATE_READY: return "ready";
    case CC_WS_STATE_WAITING: return "waiting";
    default: return "stopped";
    }
}

static const char *chan_name(const cc_wss *w) { return w->channel == CC_WS_QR ? "ws-qr" : "ws"; }

/* 查询参数值的百分号编码（非 unreserved 字节都编码） */
static void append_q(char *out, size_t cap, const char *key, const char *val) {
    size_t n = strlen(out);
    if (!val || !*val || n + 1 >= cap) return;
    n += (size_t)snprintf(out + n, cap - n, "&%s=", key);
    for (const unsigned char *p = (const unsigned char *)val; *p && n + 4 < cap; p++) {
        unsigned char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
            c == '~')
            out[n++] = (char)c;
        else
            n += (size_t)snprintf(out + n, cap - n, "%%%02X", c);
    }
    out[n < cap ? n : cap - 1] = 0;
}

/* ---------------------------------------------------------------- 状态与回调 */

static bool alive_locked(const cc_wss *w, uint64_t gen) { return !w->quit && w->want && w->run_gen == gen; }

/* 鉴权模式：登录会话已不是这一轮绑定的那个（退出、会话结束、重新登录） */
static bool session_changed(cc_wss *w) {
    if (!w->auth) return false;
    cc_mutex_lock(&w->mu);
    uint64_t bound = w->bound_sess;
    cc_mutex_unlock(&w->mu);
    return cc_auth_session_id(w->auth) != bound;
}

static bool alive(cc_wss *w, uint64_t gen) {
    cc_mutex_lock(&w->mu);
    bool a = alive_locked(w, gen);
    cc_mutex_unlock(&w->mu);
    return a;
}

/* 更新状态并回调（只在这一轮仍有效时）。msg 可为 NULL（保留不变）或 ""（清空） */
static void set_state(cc_wss *w, uint64_t gen, int state, int attempt, uint32_t delay, const outcome *o, const char *msg) {
    cc_mutex_lock(&w->disp);
    cc_mutex_lock(&w->mu);
    bool ok = alive_locked(w, gen);
    cc_ws_status st;
    if (ok) {
        w->st.state = state;
        w->st.attempt = attempt;
        w->st.delay_ms = delay;
        if (o) {
            w->st.close_code = o->close_code;
            w->st.error = o->error;
        } else if (state == CC_WS_STATE_READY || state == CC_WS_STATE_CONNECTING) {
            w->st.close_code = 0; /* 新的一次连接：上一次的关闭码与错误已过时 */
            w->st.error = 0;
        }
        if (msg) snprintf(w->st.message, sizeof w->st.message, "%s", msg);
        if (state != CC_WS_STATE_READY) w->st.conn_id[0] = 0;
        st = w->st;
    }
    cc_mutex_unlock(&w->mu);
    if (ok) {
        cc_log(CC_LOG_INFO, chan_name(w), "state %s attempt=%d delay_ms=%u close=%d err=%d %s", state_name(state), attempt,
               (unsigned)delay, st.close_code, st.error, st.message);
        if (w->hooks.on_state) w->hooks.on_state(w->hooks.ctx, w->channel, &st);
    }
    cc_mutex_unlock(&w->disp);
}

/* 本轮因停止条件结束（调用方仍是这一轮时才生效） */
static void halt(cc_wss *w, uint64_t gen, int reason, const outcome *o, const char *msg) {
    cc_mutex_lock(&w->disp);
    cc_mutex_lock(&w->mu);
    bool ok = alive_locked(w, gen);
    cc_ws_status st;
    if (ok) {
        w->want = false;
        w->run_gen++;
        w->st.state = CC_WS_STATE_STOPPED;
        w->st.stop_reason = reason;
        w->st.delay_ms = 0;
        w->st.conn_id[0] = 0;
        if (o) {
            w->st.close_code = o->close_code;
            w->st.error = o->error;
        }
        snprintf(w->st.message, sizeof w->st.message, "%s", msg ? msg : "");
        st = w->st;
    }
    cc_mutex_unlock(&w->mu);
    if (ok) {
        cc_log(CC_LOG_WARN, chan_name(w), "stopped reason=%d close=%d err=%d %s", reason, st.close_code, st.error, st.message);
        if (w->hooks.on_state) w->hooks.on_state(w->hooks.ctx, w->channel, &st);
    }
    cc_mutex_unlock(&w->disp);
}

/* 分发一条服务端事件（这一轮仍有效时） */
static void dispatch(cc_wss *w, uint64_t gen, int kind, const char *text, size_t len, const cj_val *root) {
    cc_mutex_lock(&w->disp);
    cc_mutex_lock(&w->mu);
    bool ok = alive_locked(w, gen);
    if (ok) w->st.events++;
    cc_mutex_unlock(&w->mu);
    if (ok && w->hooks.on_event) w->hooks.on_event(w->hooks.ctx, w->channel, kind, text, len, root);
    cc_mutex_unlock(&w->disp);
}

static void ready_cb(cc_wss *w, uint64_t gen, bool reconnect) {
    cc_mutex_lock(&w->disp);
    bool ok = alive(w, gen);
    if (ok && w->hooks.on_ready) w->hooks.on_ready(w->hooks.ctx, w->channel, reconnect);
    cc_mutex_unlock(&w->disp);
}

static void count(cc_wss *w, uint64_t *field) {
    cc_mutex_lock(&w->mu);
    (*field)++;
    cc_mutex_unlock(&w->mu);
}

/* ---------------------------------------------------------------- 一次连接 */

/* 当前会话线程正在用的会话（测试注入发送失败用）；每个会话一个线程，发送只在会话线程里 */
static int ws_send(cc_wss *w, cc_net_ws *ws, const char *data, size_t n) {
    cc_mutex_lock(&w->mu);
    bool fake = w->fail_sends > 0;
    if (fake) w->fail_sends--;
    cc_mutex_unlock(&w->mu);
    return fake ? CC_ERR_NETWORK : cc_net_ws_send(ws, false, data, n);
}

static int send_json(cc_wss *w, cc_net_ws *ws, cj_writer *wr, bool secret) {
    size_t n = 0;
    char *s = cj_w_finish(wr, &n);
    if (!s) return CC_ERR_NOMEM;
    int rc = ws_send(w, ws, s, n);
    if (secret) wipe_free(s);
    else free(s);
    return rc;
}

static int send_type(cc_wss *w, cc_net_ws *ws, const char *type, const char *key, const char *val, bool secret) {
    cj_writer wr;
    cj_w_init(&wr);
    cj_w_obj_begin(&wr);
    cj_w_key(&wr, "type");
    cj_w_str(&wr, type);
    if (key) {
        cj_w_key(&wr, key);
        cj_w_str(&wr, val);
    }
    cj_w_obj_end(&wr);
    return send_json(w, ws, &wr, secret);
}

/* {"type":"qrsubscribe","qr_id":…[,"subscribe_secret":…]}：带 secret 时同 send_auth 一次分配、发完整块清零 */
static int send_qr_subscribe(cc_wss *w, cc_net_ws *ws, const char *qr, const char *secret) {
    if (!secret[0]) return send_type(w, ws, "qrsubscribe", "qr_id", qr, false);
    static const char head[] = "{\"type\":\"qrsubscribe\",\"qr_id\":\"";
    static const char mid[] = "\",\"subscribe_secret\":\"";
    size_t ql = strlen(qr), sl = strlen(secret);
    size_t cap = sizeof head + sizeof mid + ql * 6 + sl * 6 + 4;
    char *buf = malloc(cap);
    if (!buf) return CC_ERR_NOMEM;
    size_t n = 0;
    memcpy(buf, head, sizeof head - 1);
    n += sizeof head - 1;
    for (int part = 0; part < 2; part++) {
        const char *src = part == 0 ? qr : secret;
        for (size_t i = 0; src[i]; i++) {
            unsigned char c = (unsigned char)src[i];
            if (c == '"' || c == '\\') {
                buf[n++] = '\\';
                buf[n++] = (char)c;
            } else if (c < 0x20) {
                n += (size_t)snprintf(buf + n, cap - n, "\\u%04x", c);
            } else {
                buf[n++] = (char)c;
            }
        }
        if (part == 0) {
            memcpy(buf + n, mid, sizeof mid - 1);
            n += sizeof mid - 1;
        }
    }
    buf[n++] = '"';
    buf[n++] = '}';
    int rc = ws_send(w, ws, buf, n);
    volatile char *v = buf;
    for (size_t i = 0; i < cap; i++) v[i] = 0;
    free(buf);
    return rc;
}

/* {"type":"auth","token":…}：按最坏转义长度一次分配，不经可能扩容的 writer（扩容会留下没清零的旧块），发完整块清零 */
static int send_auth(cc_wss *w, cc_net_ws *ws, const char *token) {
    static const char head[] = "{\"type\":\"auth\",\"token\":\"";
    size_t tl = strlen(token);
    size_t cap = sizeof head + tl * 6 + 4;
    char *buf = malloc(cap);
    if (!buf) return CC_ERR_NOMEM;
    size_t n = sizeof head - 1;
    memcpy(buf, head, n);
    for (size_t i = 0; i < tl; i++) {
        unsigned char c = (unsigned char)token[i];
        if (c == '"' || c == '\\') {
            buf[n++] = '\\';
            buf[n++] = (char)c;
        } else if (c < 0x20) {
            n += (size_t)snprintf(buf + n, cap - n, "\\u%04x", c);
        } else {
            buf[n++] = (char)c;
        }
    }
    buf[n++] = '"';
    buf[n++] = '}';
    int rc = ws_send(w, ws, buf, n);
    volatile char *v = buf;
    for (size_t i = 0; i < cap; i++) v[i] = 0;
    free(buf);
    return rc;
}

static void fail(outcome *o, int kind, int error, const char *msg) {
    o->kind = kind;
    o->error = error;
    snprintf(o->msg, sizeof o->msg, "%s", msg ? msg : "");
}

/* 推送的嵌套层数是否在 max 以内（字符串里的括号不算）。服务端事件最多五六层；解析器是递归的（上限 CJ_MAX_DEPTH），
 * 会话线程的栈比主线程小（macOS 512 KB），先用线性扫描挡掉恶意的深层嵌套，不让它进解析器 */
static bool depth_ok(const char *s, size_t n, int max) {
    int d = 0;
    bool str = false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (str) {
            if (c == '\\') i++;
            else if (c == '"') str = false;
        } else if (c == '"') {
            str = true;
        } else if (c == '{' || c == '[') {
            if (++d > max) return false;
        } else if (c == '}' || c == ']') {
            d--;
        }
    }
    return true;
}

/* 处理一帧文本。返回 -1 继续，否则为结局（已写入 o） */
/* 服务端不认识 presence 的回应：新服务端 "unknown presence state: …"，旧服务端解析失败 "… unknown variant `presence` …" */
static bool presence_rejection(const char *msg) {
    return strstr(msg, "unknown presence state") != NULL || (strstr(msg, "unknown variant") && strstr(msg, "presence"));
}

static int on_text(cc_wss *w, uint64_t gen, const char *text, size_t len, bool *ready, const char *uid, bool reconnect,
                   bool *presence_rejected, char *last_err, size_t last_err_cap, uint64_t *last_err_at, outcome *o) {
    cj_doc *d = depth_ok(text, len, 32) ? cj_read(text, len, NULL) : NULL;
    cj_val *root = cj_doc_get_root(d);
    cj_val *tv = cj_is_obj(root) ? cj_obj_get(root, "type") : NULL;
    const char *type = cj_is_str(tv) ? cj_get_str(tv) : NULL;
    int ret = -1;
    if (!type) {
        count(w, &w->st.bad_frames);
        cc_log(CC_LOG_WARN, chan_name(w), "bad frame bytes=%zu", len);
    } else if (strcmp(type, "pong") == 0) {
        /* 心跳回应只用于判活 */
    } else if (strcmp(type, "authed") == 0) {
        if (w->auth && !*ready) {
            cj_val *u = cj_obj_get(root, "user_id"), *c = cj_obj_get(root, "conn_id");
            const char *su = cj_is_str(u) ? cj_get_str(u) : "";
            if (uid && *uid && !ieq(su, uid)) {
                o->kind = O_HALT;
                o->halt = CC_WS_STOP_USER_MISMATCH;
                snprintf(o->msg, sizeof o->msg, "WebSocket 认证账号与当前会话不一致");
                ret = O_HALT;
            } else {
                *ready = true;
                cc_mutex_lock(&w->mu);
                snprintf(w->st.conn_id, sizeof w->st.conn_id, "%s", cj_is_str(c) ? cj_get_str(c) : "");
                w->fg_dirty = true; /* 每次就绪都上报一次前后台 */
                cc_mutex_unlock(&w->mu);
                set_state(w, gen, CC_WS_STATE_READY, 0, 0, NULL, "");
                ready_cb(w, gen, reconnect);
            }
        }
    } else if (strcmp(type, "error") == 0) {
        cj_val *m = cj_obj_get(root, "message");
        const char *msg = cj_is_str(m) ? cj_get_str(m) : "";
        if (w->auth && !*ready && strcmp(msg, "unauthorized") == 0) {
            fail(o, O_AUTH, 0, "WebSocket 认证被拒");
            ret = O_AUTH;
        } else if (presence_rejection(msg)) { /* 服务端不认识 presence：本连接内不再上报，不分发 */
            *presence_rejected = true;
            cc_log(CC_LOG_INFO, chan_name(w), "presence rejected by server");
        } else {
            snprintf(last_err, last_err_cap, "%s", msg);
            *last_err_at = cc_now_ms();
            cc_log(CC_LOG_WARN, chan_name(w), "server error event: %s", msg);
            int jr = join_rejection(msg);
            if (jr == 1 || (jr == 2 && !w->amb)) jw_rejected(w); /* 照常分发 */
            dispatch(w, gen, CC_WSE_ERROR, text, len, root);
        }
    } else {
        cc_ws_event_kind k = cc_ws_event_kind_from(type);
        if (k == CC_WSE_JOINED) {
            cj_val *rv = cj_obj_get(root, "room_id");
            jw_joined(w, cj_is_str(rv) ? cj_get_str(rv) : NULL);
        }
        if (k == CC_WSE_UNKNOWN) {
            count(w, &w->st.unknown_events);
            cc_log(CC_LOG_DEBUG, chan_name(w), "unknown event type dropped");
        } else {
            dispatch(w, gen, (int)k, text, len, root);
        }
    }
    cj_doc_free(d);
    return ret;
}

/* 连接、鉴权并收发，直到断开、被要求停止或重连。*token 的所有权交给本函数：发完 auth 帧（或失败）立即清零释放并置 NULL。
 * 匿名模式（w->auth 为 NULL）不发 auth */
static void session(cc_wss *w, uint64_t gen, char **token, const char *uid, bool reconnect, outcome *o) {
    memset(o, 0, sizeof *o);
    char url[2048];
    snprintf(url, sizeof url, "%s%sformat=json", w->ws_url, strchr(w->ws_url, '?') ? "&" : "?");
    append_q(url, sizeof url, "client_platform", w->platform);
    append_q(url, sizeof url, "client_version", w->version);
    append_q(url, sizeof url, "client_build", w->build);
    char h1[96] = "", h2[96] = "", h3[96] = "";
    const char *headers[4];
    int nh = 0;
    if (w->platform && *w->platform) {
        snprintf(h1, sizeof h1, "X-Client-Platform: %s", w->platform);
        headers[nh++] = h1;
    }
    if (w->version && *w->version) {
        snprintf(h2, sizeof h2, "X-Client-Version: %s", w->version);
        headers[nh++] = h2;
    }
    if (w->build && *w->build) {
        snprintf(h3, sizeof h3, "X-Client-Build: %s", w->build);
        headers[nh++] = h3;
    }
    headers[nh] = NULL;

    cc_mutex_lock(&w->mu);
    w->now_flags = 0; /* 之前的重连请求由这次连接满足 */
    cc_mutex_unlock(&w->mu);

    cc_net_ws *ws = NULL;
    int status = 0;
    char err[256] = "";
    size_t maxm = w->t.max_message_bytes > 0 ? (size_t)w->t.max_message_bytes : 0;
    int rc = cc_net_ws_connect(w->net, url, headers, w->t.connect_timeout_ms, maxm, &ws, &status, err, sizeof err);
    if (rc != 0 || !alive(w, gen)) {
        wipe_free(*token);
        *token = NULL;
    }
    if (!alive(w, gen)) {
        if (ws) {
            cc_net_ws_close(ws, 1000, 300, NULL);
            cc_net_ws_free(ws);
        }
        o->kind = O_STOP;
        return;
    }
    if (rc != 0) {
        if (rc == CC_ERR_HANDSHAKE && status == 401 && w->auth) {
            fail(o, O_AUTH, 401, "握手被拒（401）");
        } else if (rc == CC_ERR_HANDSHAKE && (status == 403 || status == 426)) {
            o->kind = O_HALT;
            o->error = status;
            o->halt = status == 403 ? CC_WS_STOP_FORBIDDEN : CC_WS_STOP_UPGRADE;
            snprintf(o->msg, sizeof o->msg, "%s", status == 403 ? "握手被拒（403）" : "客户端版本过低，请升级后重试");
        } else {
            fail(o, O_FAIL, rc == CC_ERR_HANDSHAKE && status > 0 ? status : rc, err);
        }
        return;
    }
    count(w, &w->st.connects);
    jw_clear(w); /* 新连接上没有任何订阅 */
    cc_mutex_lock(&w->mu);
    tq_clear_locked(w); /* 输入状态不跨连接补发 */
    cc_mutex_unlock(&w->mu);

    bool ready = false, presence_rejected = false;
    char last_err[256] = "";
    uint64_t last_err_at = 0;
    uint64_t now = cc_now_ms();
    uint64_t auth_deadline = 0, next_ping = 0, ping_deadline = 0;
    int src = 0;
    if (w->auth) {
        set_state(w, gen, CC_WS_STATE_AUTHENTICATING, 0, 0, NULL, "");
        src = *token ? send_auth(w, ws, *token) : CC_ERR_INVALID;
        wipe_free(*token);
        *token = NULL;
        auth_deadline = now + (uint64_t)w->t.auth_timeout_ms;
    } else {
        ready = true;
        cc_mutex_lock(&w->mu);
        w->qr_dirty = w->qr_id[0] != 0;
        cc_mutex_unlock(&w->mu);
        set_state(w, gen, CC_WS_STATE_READY, 0, 0, NULL, "");
        ready_cb(w, gen, reconnect);
    }
    bool ready_seen = ready;
    if (ready) next_ping = now + (uint64_t)w->t.heartbeat_ms;
    if (src != 0) {
        fail(o, O_FAIL, src, "发送失败");
        goto done_drop;
    }

    for (;;) {
        now = cc_now_ms();
        cc_mutex_lock(&w->mu);
        bool live = alive_locked(w, gen);
        int flags = w->now_flags;
        w->now_flags = 0;
        bool send_fg = ready && w->auth && w->fg_dirty && !presence_rejected;
        bool fg = w->fg;
        if (send_fg) w->fg_dirty = false;
        char qr[40] = "";
        char qr_sec[128] = "";
        if (ready && w->qr_dirty) {
            snprintf(qr, sizeof qr, "%s", w->qr_id);
            snprintf(qr_sec, sizeof qr_sec, "%s", w->qr_secret);
            w->qr_dirty = false;
        }
        cc_mutex_unlock(&w->mu);
        if (!live) {
            wipe_buf(qr_sec, sizeof qr_sec);
            o->kind = O_STOP;
            goto done_close;
        }
        if (session_changed(w)) { /* 旧会话的连接不能继续收新账号之外的推送 */
            wipe_buf(qr_sec, sizeof qr_sec);
            o->kind = O_HALT;
            o->halt = CC_WS_STOP_SESSION;
            snprintf(o->msg, sizeof o->msg, "登录会话已结束或已变化");
            goto done_close;
        }
        if (flags & NOW_RESUMED) {
            wipe_buf(qr_sec, sizeof qr_sec);
            fail(o, O_FORCED, 0, "立即重连");
            goto done_close;
        }
        int sr = 0;
        if (send_fg) sr = send_type(w, ws, "presence", "state", fg ? "foreground" : "background", false);
        if (send_fg && w->njw) w->amb = true; /* 它的失败与 join 的失败同文案 */
        if (sr == 0 && qr[0]) {
            sr = send_qr_subscribe(w, ws, qr, qr_sec);
        }
        wipe_buf(qr_sec, sizeof qr_sec); /* 无论是否发送（含 presence 失败跳过）都清零 */
        if (sr == 0 && ready && w->auth) sr = send_joins(w, ws); /* T080 */
        if (sr == 0 && ready && w->auth && !w->njw_live) sr = send_typings(w, ws); /* join 答复完再发：避免错认 error 的归属 */
        if (sr == 0 && ready && ((flags & NOW_NETWORK) || now >= next_ping)) {
            sr = send_type(w, ws, "ping", NULL, NULL, false);
            if (!ping_deadline) ping_deadline = now + (uint64_t)w->t.heartbeat_timeout_ms; /* 已在等的不顺延 */
            if (now >= next_ping) next_ping = now + (uint64_t)w->t.heartbeat_ms;
        }
        if (sr != 0) {
            fail(o, O_FAIL, sr, "发送失败");
            goto done_drop;
        }
        if (ping_deadline && now >= ping_deadline) {
            fail(o, O_FAIL, CC_ERR_TIMEOUT, "心跳超时");
            goto done_drop;
        }
        if (w->njw_live && now >= w->jw_deadline) jw_expire(w, now); /* 有的 join 一直没答复：不再等 */
        if (w->orphan_deadline && now >= w->orphan_deadline) jw_drop_orphans(w);
        if (w->settle_at && !w->njw_live && now >= w->settle_at) { /* 这一批 join 已生效：补一次同步 */
            w->settle_at = 0;
            joined_cb(w, gen);
            now = cc_now_ms();
        }
        if (!ready && now >= auth_deadline) {
            fail(o, O_FAIL, CC_ERR_TIMEOUT, "等待 authed 超时");
            goto done_close;
        }
        uint64_t wait = SLICE_MS;
        if (ready && next_ping > now && next_ping - now < wait) wait = next_ping - now;
        if (ping_deadline && ping_deadline > now && ping_deadline - now < wait) wait = ping_deadline - now;
        if (!ready && auth_deadline > now && auth_deadline - now < wait) wait = auth_deadline - now;
        if (w->njw_live && w->jw_deadline > now && w->jw_deadline - now < wait) wait = w->jw_deadline - now;
        if (w->orphan_deadline && w->orphan_deadline > now && w->orphan_deadline - now < wait)
            wait = w->orphan_deadline - now;
        if (w->settle_at && w->settle_at > now && w->settle_at - now < wait) wait = w->settle_at - now;
        if (wait < 1) wait = 1;
        cc_net_ws_msg m;
        int r = cc_net_ws_recv(ws, (int)wait, &m);
        if (r == CC_ERR_TIMEOUT) continue;
        if (r != 0) {
            fail(o, O_FAIL, r, r == CC_ERR_PROTOCOL ? "连接异常断开（协议错误或未知关闭码）" : "连接断开");
            goto done_drop;
        }
        ping_deadline = 0; /* 任何下行帧都证明连接仍通 */
        if (m.type == CC_NET_WS_CLOSE) {
            o->close_code = m.close_code;
            if (m.close_code == 1008) {
                o->kind = O_HALT;
                o->halt = CC_WS_STOP_POLICY;
                bool fresh = last_err[0] && cc_now_ms() - last_err_at <= POLICY_ERR_MS; /* 服务端紧接着关闭前发的说明 */
                snprintf(o->msg, sizeof o->msg, "%s", fresh ? last_err : "服务端终止了连接（1008）");
            } else {
                o->kind = O_FAIL;
                snprintf(o->msg, sizeof o->msg, "服务端关闭（%d）", (int)m.close_code);
            }
            goto done_close;
        }
        if (m.type != CC_NET_WS_TEXT) {
            count(w, &w->st.bad_frames);
            continue;
        }
        int res = on_text(w, gen, (const char *)m.data, m.len, &ready, uid, reconnect, &presence_rejected, last_err,
                          sizeof last_err, &last_err_at, o);
        if (ready && !ready_seen) {
            ready_seen = true;
            cc_mutex_lock(&w->mu); /* T080：新连接上没有任何订阅：全部房间重新 join */
            rooms_requeue_all_locked(w);
            cc_mutex_unlock(&w->mu);
            next_ping = cc_now_ms() + (uint64_t)w->t.heartbeat_ms;
        }
        if (res >= 0) goto done_close;
    }

done_close:
    jw_clear(w);
    o->was_ready = ready_seen;
    cc_net_ws_close(ws, 1000, 300, NULL);
    cc_net_ws_free(ws);
    return;
done_drop: /* 连接已坏：不再发关闭帧（对方可能不读，发送会卡住） */
    jw_clear(w);
    o->was_ready = ready_seen;
    cc_net_ws_free(ws);
}

/* ---------------------------------------------------------------- 会话线程 */

/* 退避等待；被停止返回 false。重连请求到来时提前结束并清零 *attempt；会话变化时提前结束（由 run 停止） */
static bool wait_backoff(cc_wss *w, uint64_t gen, uint32_t ms, int *attempt) {
    uint64_t end = cc_now_ms() + ms;
    for (;;) {
        if (session_changed(w)) return true;
        cc_mutex_lock(&w->mu);
        if (!alive_locked(w, gen)) {
            cc_mutex_unlock(&w->mu);
            return false;
        }
        uint64_t now = cc_now_ms();
        if (w->now_flags & NOW_RESUMED) { /* 睡眠唤醒、代理切换：次数有限，总是立即重连 */
            w->now_flags = 0;
            *attempt = 0;
            cc_mutex_unlock(&w->mu);
            return true;
        }
        if (w->now_flags & NOW_NETWORK) {
            w->now_flags = 0;
            if (!w->net_reset_at || now - w->net_reset_at >= NET_RESET_GAP_MS) {
                w->net_reset_at = now;
                *attempt = 0;
                cc_mutex_unlock(&w->mu);
                return true;
            }
            cc_log(CC_LOG_INFO, chan_name(w), "network change ignored: within %d ms of last reset", NET_RESET_GAP_MS);
        }
        if (now >= end) {
            cc_mutex_unlock(&w->mu);
            return true;
        }
        uint64_t slice = end - now < 200 ? end - now : 200; /* 每 200 ms 看一次会话 */
        cc_cond_timedwait(&w->cv, &w->mu, (uint32_t)slice);
        cc_mutex_unlock(&w->mu);
    }
}

/* 两次“立即重连”之间的最短间隔：服务端持续在就绪后立刻发 1001/1012/1013 时，不退化成零延迟重连。 */
#define IMMEDIATE_RECONNECT_GAP_MS 60000u

static void run(cc_wss *w, uint64_t gen) {
    int attempt = 0;        /* 连续失败次数（就绪后清零） */
    bool refreshed = false; /* 上次就绪之后已为 WS 被拒刷新过令牌 */
    bool hiccup = false;    /* 本轮启动后断过线或连接失败过：下次就绪需要补拉 */
    uint64_t last_immediate_at = 0; /* 上一次“服务端停机后立即重连”的时刻（0 = 还没有过） */
    for (;;) {
        if (!alive(w, gen)) return;
        char *token = NULL;
        uint64_t sess = 0, tgen = 0;
        char uid[64] = "";
        if (w->auth) {
            cc_mutex_lock(&w->mu);
            uint64_t bound = w->bound_sess;
            cc_mutex_unlock(&w->mu);
            if (!cc_auth_token_snapshot(w->auth, &token, &sess, &tgen, uid) || sess != bound) {
                wipe_free(token);
                halt(w, gen, CC_WS_STOP_SESSION, NULL, "登录会话已结束或已变化");
                return;
            }
        }
        set_state(w, gen, CC_WS_STATE_CONNECTING, attempt, 0, NULL, NULL);
        outcome o;
        session(w, gen, &token, uid, hiccup, &o);
        wipe_free(token); /* session 已清零释放；保险 */
        if (o.kind == O_STOP || !alive(w, gen)) return;
        if (o.was_ready) {
            attempt = 0;
            refreshed = false;
        }
        hiccup = true;
        bool immediate = false;
        if (o.kind == O_HALT) {
            halt(w, gen, o.halt, &o, o.msg);
            return;
        }
        if (o.kind == O_FORCED) {
            attempt = 0;
            continue;
        }
        if (o.kind == O_AUTH) {
            if (refreshed) {
                halt(w, gen, CC_WS_STOP_UNAUTHORIZED, &o, "登录已失效，请重新登录");
                return;
            }
            set_state(w, gen, CC_WS_STATE_AUTHENTICATING, attempt, 0, &o, "刷新令牌");
            cc_net_cancel *cancel = cc_net_cancel_new();
            cc_mutex_lock(&w->mu);
            w->refresh_cancel = cancel;
            bool live = alive_locked(w, gen);
            cc_mutex_unlock(&w->mu);
            if (!live && cancel) cc_net_cancel_fire(cancel);
            bool did = false;
            int r = cc_auth_recover_token(w->auth, sess, tgen, cc_now_ms() + (uint64_t)w->t.refresh_timeout_ms, cancel, &did);
            if (did) refreshed = true; /* 只有真的为这一版令牌刷新过才算；进来时令牌已换过不算 */
            cc_mutex_lock(&w->mu);
            w->refresh_cancel = NULL;
            cc_mutex_unlock(&w->mu);
            cc_net_cancel_free(cancel);
            if (!alive(w, gen)) return;
            if (r == 0) continue; /* 换好令牌，立即重连 */
            if (r == 1) {
                halt(w, gen, CC_WS_STOP_SESSION, &o, "登录已失效");
                return;
            }
            refreshed = false; /* 暂时失败：下次被拒还可以再刷新 */
            snprintf(o.msg, sizeof o.msg, "刷新令牌暂时失败");
        } else {
            /* 服务端优雅停机：就绪后的第一次断开立即重连（服务端已错峰），再失败回到退避。
             * 就绪会把 attempt 清零，所以光看 attempt 挡不住“每次就绪后都被 1012/1013 关掉”的循环（会变成零延迟重连风暴）：
             * 立即重连两次之间至少隔 IMMEDIATE_RECONNECT_GAP_MS，期间的断开按普通退避。 */
            uint64_t now = cc_now_ms();
            immediate = o.was_ready && attempt == 0 &&
                        (o.close_code == 1001 || o.close_code == 1012 || o.close_code == 1013) &&
                        (last_immediate_at == 0 || now - last_immediate_at >= IMMEDIATE_RECONNECT_GAP_MS);
            if (immediate) last_immediate_at = now;
        }
        attempt++;
        uint32_t delay = immediate ? 0 : cc_wss_backoff_ms(&w->t, attempt, rand01());
        set_state(w, gen, CC_WS_STATE_WAITING, attempt, delay, &o, o.msg);
        if (!wait_backoff(w, gen, delay, &attempt)) return;
    }
}

static void thread_main(void *p) {
    cc_wss *w = (cc_wss *)p;
    cc_mutex_lock(&w->mu);
    for (;;) {
        while (!w->quit && !w->want) cc_cond_wait(&w->cv, &w->mu);
        if (w->quit) break;
        uint64_t gen = w->run_gen;
        cc_mutex_unlock(&w->mu);
        run(w, gen);
        cc_mutex_lock(&w->mu);
    }
    cc_mutex_unlock(&w->mu);
}

/* ---------------------------------------------------------------- 接口 */

cc_wss *cc_wss_create(const cc_wss_config *cfg) {
    if (!cfg || !cfg->net || !cfg->ws_url || !*cfg->ws_url) return NULL;
    cc_wss *w = calloc(1, sizeof *w);
    if (!w) return NULL;
    w->net = cfg->net;
    w->auth = cfg->auth;
    w->channel = cfg->channel;
    w->hooks = cfg->hooks;
    if (cfg->timing) w->t = *cfg->timing;
    else cc_wss_timing_default(&w->t);
    w->ws_url = dup_str(cfg->ws_url);
    w->platform = dup_str(cfg->platform ? cfg->platform : "");
    w->version = dup_str(cfg->version ? cfg->version : "");
    w->build = dup_str(cfg->build ? cfg->build : "");
    if (!w->ws_url || !w->platform || !w->version || !w->build) {
        free(w->ws_url);
        free(w->platform);
        free(w->version);
        free(w->build);
        free(w);
        return NULL;
    }
    w->fg = true;
    cc_mutex_init(&w->mu);
    cc_mutex_init(&w->disp);
    cc_cond_init(&w->cv);
    return w;
}

void cc_wss_destroy(cc_wss *w) {
    if (!w) return;
    cc_mutex_lock(&w->mu);
    w->quit = true;
    w->run_gen++;
    if (w->refresh_cancel) cc_net_cancel_fire(w->refresh_cancel);
    cc_cond_broadcast(&w->cv);
    bool started = w->started;
    cc_mutex_unlock(&w->mu);
    if (started) cc_thread_join(&w->thread);
    cc_cond_destroy(&w->cv);
    cc_mutex_destroy(&w->disp);
    cc_mutex_destroy(&w->mu);
    {
        volatile char *v = w->qr_secret;
        for (size_t i = 0; i < sizeof w->qr_secret; i++) v[i] = 0;
    }
    free(w->ws_url);
    free(w->platform);
    free(w->version);
    free(w->build);
    rooms_free(w->rooms, w->nrooms);
    rooms_free(w->join_q, w->njoin);
    rooms_free(w->extra, w->nextra);
    tq_clear_locked(w);
    jw_clear(w);
    free(w);
}

/* 调用方持 mu：开始新的一轮（必要时启动线程） */
static int begin_locked(cc_wss *w) {
    if (!w->started) {
        if (cc_thread_start(&w->thread, thread_main, w) != 0) return CC_ERR_NOMEM;
        w->started = true;
    }
    w->want = true;
    w->run_gen++;
    w->now_flags = 0;
    w->st.stop_reason = CC_WS_STOP_NONE;
    w->st.attempt = 0;
    w->st.message[0] = 0;
    cc_cond_broadcast(&w->cv);
    return 0;
}

int cc_wss_start(cc_wss *w) {
    if (!w) return CC_ERR_INVALID;
    uint64_t sess = 0;
    if (w->auth && !cc_auth_logged_in(w->auth, &sess)) return CC_ERR_INVALID;
    cc_mutex_lock(&w->mu);
    int rc = 0;
    if (w->quit) rc = CC_ERR_ABORTED;
    else if (!(w->want && (!w->auth || w->bound_sess == sess))) {
        w->bound_sess = sess;
        rc = begin_locked(w);
    }
    cc_mutex_unlock(&w->mu);
    return rc;
}

/* only_before：只在这一轮绑定的会话代次小于 sess 时停止 */
static void stop_impl(cc_wss *w, int reason, bool only_before, uint64_t sess) {
    if (!w) return;
    cc_mutex_lock(&w->disp);
    cc_mutex_lock(&w->mu);
    bool was = w->want && (!only_before || (w->auth && w->bound_sess < sess));
    cc_ws_status st;
    if (was || (!only_before && !w->auth)) { /* 匿名连接停止：订阅凭据一并清零 */
        volatile char *v = w->qr_secret;
        for (size_t i = 0; i < sizeof w->qr_secret; i++) v[i] = 0;
    }
    if (was) {
        w->want = false;
        w->run_gen++;
        if (w->refresh_cancel) cc_net_cancel_fire(w->refresh_cancel);
        cc_cond_broadcast(&w->cv);
        w->st.state = CC_WS_STATE_STOPPED;
        w->st.stop_reason = reason;
        w->st.delay_ms = 0;
        w->st.conn_id[0] = 0;
        w->st.message[0] = 0;
        st = w->st;
    }
    cc_mutex_unlock(&w->mu);
    if (was) {
        cc_log(CC_LOG_INFO, chan_name(w), "stop reason=%d", reason);
        if (w->hooks.on_state) w->hooks.on_state(w->hooks.ctx, w->channel, &st);
    }
    cc_mutex_unlock(&w->disp);
}

void cc_wss_stop(cc_wss *w, int reason) { stop_impl(w, reason, false, 0); }

void cc_wss_stop_before(cc_wss *w, int reason, uint64_t sess) { stop_impl(w, reason, true, sess); }

void cc_wss_reconnect_now(cc_wss *w, int why) {
    if (!w || (why != CC_WS_NOW_RESUMED && why != CC_WS_NOW_NETWORK)) return;
    cc_mutex_lock(&w->mu);
    if (w->want && !w->quit) {
        w->now_flags |= why == CC_WS_NOW_RESUMED ? NOW_RESUMED : NOW_NETWORK;
        cc_cond_broadcast(&w->cv);
    }
    cc_mutex_unlock(&w->mu);
    cc_log(CC_LOG_INFO, chan_name(w), "reconnect now why=%d", why);
}

int cc_wss_send_typing(cc_wss *w, const char *room_id, bool typing) {
    if (!w || !w->auth || !room_id || !*room_id || strlen(room_id) > 64) return CC_ERR_INVALID;
    cc_mutex_lock(&w->mu);
    if (w->quit || !w->want || w->st.state != CC_WS_STATE_READY) {
        cc_mutex_unlock(&w->mu);
        return CC_ERR_NETWORK; /* 没就绪：不排队（输入状态过时即作废） */
    }
    size_t at = w->ntq;
    for (size_t i = 0; i < w->ntq; i++)
        if (strcmp(w->tq[i].room, room_id) == 0) {
            at = i;
            break;
        }
    int rc = 0;
    if (at < w->ntq) { /* 同一房间只留最新：移到队尾保持相对顺序 */
        free(w->tq[at].room);
        memmove(&w->tq[at], &w->tq[at + 1], (w->ntq - at - 1) * sizeof w->tq[0]);
        w->ntq--;
    }
    if (w->ntq >= sizeof w->tq / sizeof w->tq[0]) rc = CC_ERR_TOO_BIG;
    else {
        char *r = dup_str(room_id);
        if (!r) rc = CC_ERR_NOMEM;
        else {
            w->tq[w->ntq].room = r;
            w->tq[w->ntq].on = typing;
            w->ntq++;
        }
    }
    cc_mutex_unlock(&w->mu);
    return rc;
}

void cc_wss_set_foreground(cc_wss *w, bool foreground) {
    if (!w) return;
    cc_mutex_lock(&w->mu);
    if (w->fg != foreground) {
        w->fg = foreground;
        w->fg_dirty = true;
    }
    cc_mutex_unlock(&w->mu);
}

int cc_wss_set_qr(cc_wss *w, const char *qr_id) { return cc_wss_set_qr_secret(w, qr_id, NULL); }

int cc_wss_set_qr_secret(cc_wss *w, const char *qr_id, const char *secret) {
    if (!w || w->auth || !is_uuid(qr_id)) return CC_ERR_INVALID;
    if (secret && strlen(secret) >= sizeof w->qr_secret) return CC_ERR_INVALID;
    cc_mutex_lock(&w->mu);
    int rc = 0;
    snprintf(w->qr_id, sizeof w->qr_id, "%s", qr_id);
    memset(w->qr_secret, 0, sizeof w->qr_secret);
    if (secret) snprintf(w->qr_secret, sizeof w->qr_secret, "%s", secret);
    w->qr_dirty = true;
    if (w->quit) rc = CC_ERR_ABORTED;
    else if (!w->want) rc = begin_locked(w);
    cc_mutex_unlock(&w->mu);
    return rc;
}

void cc_wss_status(cc_wss *w, cc_ws_status *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!w) return;
    cc_mutex_lock(&w->mu);
    *out = w->st;
    cc_mutex_unlock(&w->mu);
}

void cc_wss_debug_fail_sends(cc_wss *w, int n) {
    if (!w) return;
    cc_mutex_lock(&w->mu);
    w->fail_sends = n;
    cc_mutex_unlock(&w->mu);
}

/* ---------------------------------------------------------------- 房间订阅（T080） */

static bool rooms_has(char *const *v, size_t n, const char *id);

/* 持 mu：待发队列换成全部房间（会话列表 ∪ 额外订阅；新连接就绪时；之前的队列作废） */
static void rooms_requeue_all_locked(cc_wss *w) {
    rooms_free(w->join_q, w->njoin);
    w->join_q = NULL;
    w->njoin = 0;
    size_t want = w->nrooms + w->nextra;
    if (!want) return;
    char **q = malloc(want * sizeof *q);
    size_t k = 0;
    for (size_t i = 0; q && i < w->nrooms; i++) {
        q[k] = dup_str(w->rooms[i]);
        if (q[k]) k++;
    }
    for (size_t i = 0; q && i < w->nextra; i++) {
        if (rooms_has(w->rooms, w->nrooms, w->extra[i])) {
            want--;
            continue;
        }
        q[k] = dup_str(w->extra[i]);
        if (q[k]) k++;
    }
    if (!q || k < want) cc_log(CC_LOG_WARN, chan_name(w), "join queue: out of memory, %zu of %zu", k, want);
    w->join_q = q;
    w->njoin = k;
}

/* 会话线程（就绪后）：发出待发的输入状态（一次取走整个队列）；发送失败返回错误（连接随后重建，状态不补发） */
static int send_typings(cc_wss *w, cc_net_ws *ws) {
    cc_mutex_lock(&w->mu);
    struct typing_item q[16];
    size_t n = w->ntq;
    memcpy(q, w->tq, n * sizeof q[0]);
    w->ntq = 0;
    cc_mutex_unlock(&w->mu);
    int rc = 0;
    for (size_t i = 0; i < n; i++) {
        if (rc == 0) {
            cj_writer wr;
            cj_w_init(&wr);
            cj_w_obj_begin(&wr);
            cj_w_key(&wr, "type");
            cj_w_str(&wr, "typing");
            cj_w_key(&wr, "room_id");
            cj_w_str(&wr, q[i].room);
            cj_w_key(&wr, "is_typing");
            cj_w_bool(&wr, q[i].on);
            cj_w_obj_end(&wr);
            rc = send_json(w, ws, &wr, false);
        }
        free(q[i].room);
    }
    return rc;
}

/* 会话线程（就绪后）：发出待发的 join（一次取走整个队列）；发送失败返回错误（连接随后重建并全部重发） */
static int send_joins(cc_wss *w, cc_net_ws *ws) {
    cc_mutex_lock(&w->mu);
    char **q = w->join_q;
    size_t n = w->njoin;
    w->join_q = NULL;
    w->njoin = 0;
    cc_mutex_unlock(&w->mu);
    int rc = 0;
    for (size_t i = 0; rc == 0 && i < n; i++) {
        ptrdiff_t at = q[i] ? jw_live_find(w, q[i]) : -1;
        if (at >= 0) { /* 本批已发出还没答复（移出后马上又加回）：不重复发；那条若被拒再补发 */
            w->jw[at].resend = true;
            continue;
        }
        if (!q[i]) continue;
        rc = send_type(w, ws, "join", "room_id", q[i], false);
        if (rc == 0) { /* 等它的 joined：这一批全部答复后补一次同步 */
            jw_add(w, q[i]);
            q[i] = NULL;
        }
    }
    rooms_free(q, n);
    return rc;
}

static bool rooms_has(char *const *v, size_t n, const char *id) {
    for (size_t i = 0; i < n; i++)
        if (strcmp(v[i], id) == 0) return true;
    return false;
}

/* 换掉一个订阅集合（extra 为 false 换会话列表，true 换额外订阅）；新增的（两个集合原来都没有的）排进待发队列 */
static int set_list(cc_wss *w, bool extra, const char *const *ids, size_t n) {
    if (!w || !w->auth || (n && !ids)) return CC_ERR_INVALID;
    char **nv = n ? calloc(n, sizeof *nv) : NULL;
    if (n && !nv) return CC_ERR_NOMEM;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (!ids[i] || !*ids[i] || strlen(ids[i]) > 128 || rooms_has(nv, k, ids[i])) continue;
        if (!(nv[k] = dup_str(ids[i]))) {
            rooms_free(nv, k);
            return CC_ERR_NOMEM;
        }
        k++;
    }
    cc_mutex_lock(&w->mu);
    char ***list = extra ? &w->extra : &w->rooms, **other = extra ? w->rooms : w->extra;
    size_t *nlist = extra ? &w->nextra : &w->nrooms, nother = extra ? w->nrooms : w->nextra;
    /* 新增的房间排进待发队列（已就绪的连接下一轮循环就发；没就绪的在就绪时整体重排）。移出的不发 leave：
     * 被移出、解散的房间服务端已不再推送，普通会话留着订阅无害 */
    size_t add = 0;
    for (size_t i = 0; i < k; i++)
        if (!rooms_has(*list, *nlist, nv[i]) && !rooms_has(other, nother, nv[i])) add++;
    int rc = 0;
    if (add) {
        char **q = realloc(w->join_q, (w->njoin + add) * sizeof *q);
        if (!q) {
            rc = CC_ERR_NOMEM;
        } else {
            w->join_q = q;
            for (size_t i = 0; i < k; i++)
                if (!rooms_has(*list, *nlist, nv[i]) && !rooms_has(other, nother, nv[i]) &&
                    (q[w->njoin] = dup_str(nv[i])))
                    w->njoin++;
        }
    }
    if (rc == 0) {
        rooms_free(*list, *nlist);
        *list = nv;
        *nlist = k;
        nv = NULL;
    }
    /* 新 join 不另行唤醒：已就绪的会话线程收消息按 SLICE_MS（100 ms）分片等待，下一片开始时发出；没就绪的在就绪时整体重排 */
    cc_mutex_unlock(&w->mu);
    rooms_free(nv, k);
    return rc;
}

int cc_wss_set_rooms(cc_wss *w, const char *const *ids, size_t n) { return set_list(w, false, ids, n); }

int cc_wss_set_extra_rooms(cc_wss *w, const char *const *ids, size_t n) { return set_list(w, true, ids, n); }

int cc_wss_test_room(cc_wss *w, const char *room) {
    if (!w || !room) return 0;
    cc_mutex_lock(&w->mu);
    int v = (rooms_has(w->rooms, w->nrooms, room) ? 1 : 0) | (rooms_has(w->extra, w->nextra, room) ? 2 : 0);
    cc_mutex_unlock(&w->mu);
    return v;
}

size_t cc_wss_rooms_count(cc_wss *w) {
    if (!w) return 0;
    cc_mutex_lock(&w->mu);
    size_t n = w->nrooms;
    cc_mutex_unlock(&w->mu);
    return n;
}
