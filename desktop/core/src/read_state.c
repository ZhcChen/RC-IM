/* 已读与未读（022 T083）：见 read_state.h。 */
#include "read_state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "db.h"
#include "json.h"
#include "log.h"
#include "thread.h"

#define TAG "read"
#define PEERS_MAX 20000 /* 对方水位记录上限（本次登录内）；超出时不再记新的读者 */

static uint32_t g_interval = 300;
static uint32_t g_backoff[4] = { 1000, 2000, 5000, 10000 };

void cc_rs_test_timing(uint32_t interval_ms, const uint32_t *backoff4) {
    if (interval_ms) g_interval = interval_ms;
    if (backoff4)
        for (int i = 0; i < 4; i++) g_backoff[i] = backoff4[i];
}

void cc_rs_test_reset_timing(void) {
    static const uint32_t def[4] = { 1000, 2000, 5000, 10000 };
    g_interval = 300;
    memcpy(g_backoff, def, sizeof g_backoff);
}

/* ---------------------------------------------------------------- 结构 */

/* 水位键：服务端水位按 created_at（微秒）比较，同一时刻的消息一并算读到；id 只用于请求与展示 */
typedef struct {
    bool on;
    int64_t us;
    char id[CC_DB_ID_MAX + 1];
} rkey;

/* 对方水位：按房间分组（房间按 ID 有序），每个房间里读者按 ID 有序，另有一份按水位升序的数组。
 * 设 R 为房间数、k 为该房间读者数：查某读者 / 取最大 / 数“不早于某条的人数”都是 O(log R + log k)
 * （界面可能每帧每个气泡调用）；收到回执更新是 O(log R + k)（有序数组插入或移动），回执远比查询少。 */
typedef struct {
    char *reader, *msg;
    int64_t us;
} preader;

typedef struct {
    char *room;
    preader *rd; /* 按 reader 有序 */
    int64_t *us; /* 同一批水位，升序 */
    size_t n, cap;
} proom;

struct cc_rs {
    cc_rs_host h;
    cc_mutex mu; /* 保护以下全部字段 */
    cc_cond cv;  /* 定时线程等待 */
    cc_thread th;
    bool started, stop;
    uint64_t sess;                /* 状态所属的会话代次 */
    char room[CC_DB_ID_MAX + 1];  /* 当前会话（空串 = 不在会话页） */
    bool readable;                /* 最近一次 cc_rs_update 说可读（窗口前台且会话区可见；换会话、离开清零） */
    uint32_t epoch;               /* 激活代次：换会话、离开、换账号时加一 */
    rkey acked;                   /* 本次激活里已确认的水位（本机上报成功或本人 message_read） */
    rkey pending;                 /* 待发 */
    rkey sending;                 /* 已排进后台线程或正在执行（同一时刻最多一条，跨激活也是） */
    uint32_t sending_epoch;       /* sending 发出时的激活代次 */
    rkey rejected;                /* 本次激活里被服务端拒绝（403/404 等不重试）的最新目标：不比它新的不再报 */
    uint64_t send_seq;            /* sending 的发出序号 */
    uint64_t last_send, retry_at; /* 单调毫秒 */
    int fails;
    uint64_t reports;
    proom *pr; /* 按 room 有序 */
    size_t npr, cappr;
    size_t np; /* 全部读者数（上限 PEERS_MAX） */
};

/* ---------------------------------------------------------------- 小工具 */

static char *dups(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static const char *jstr(const cj_val *o, const char *k) { return cj_get_str(cj_obj_get(o, k)); }

/* 服务端 ID 字符集（会拼进路径）：只收 [A-Za-z0-9_-]，非空且不超过 CC_DB_ID_MAX */
static bool id_ok(const char *id) {
    if (!id || !*id || strlen(id) > CC_DB_ID_MAX) return false;
    for (const char *s = id; *s; s++) {
        char ch = *s;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'))
            return false;
    }
    return true;
}

static void key_set(rkey *k, const char *id, int64_t us) {
    k->on = true;
    k->us = us;
    snprintf(k->id, sizeof k->id, "%s", id ? id : "");
}

/* 持 mu：t 已被已确认、待发或在途（本次激活）的水位覆盖 */
static bool covered_locked(const cc_rs *rs, int64_t us) {
    if (rs->acked.on && us <= rs->acked.us) return true;
    if (rs->pending.on && us <= rs->pending.us) return true;
    if (rs->sending.on && rs->sending_epoch == rs->epoch && us <= rs->sending.us) return true;
    if (rs->rejected.on && us <= rs->rejected.us) return true; /* 被拒的不反复重报（界面每次滚动都会调用） */
    return false;
}

/* 持 mu：清掉当前会话的上报状态并换新激活代次（在途的一条照常完成，只按发出序号清 sending） */
static void deactivate_locked(cc_rs *rs) {
    rs->epoch++;
    rs->room[0] = 0;
    rs->readable = false;
    rs->acked.on = rs->pending.on = rs->rejected.on = false;
    rs->fails = 0;
    rs->retry_at = 0;
}

static void peers_clear_locked(cc_rs *rs) {
    for (size_t i = 0; i < rs->npr; i++) {
        proom *p = &rs->pr[i];
        for (size_t j = 0; j < p->n; j++) {
            free(p->rd[j].reader);
            free(p->rd[j].msg);
        }
        free(p->rd);
        free(p->us);
        free(p->room);
    }
    free(rs->pr);
    rs->pr = NULL;
    rs->npr = rs->cappr = 0;
    rs->np = 0;
}

/* 有序房间表里找 room：找到返回下标；没有返回 -1，*at 为插入位置 */
static ptrdiff_t room_find(const cc_rs *rs, const char *room, size_t *at) {
    size_t lo = 0, hi = rs->npr;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(rs->pr[mid].room, room);
        if (c == 0) return (ptrdiff_t)mid;
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    if (at) *at = lo;
    return -1;
}

static ptrdiff_t reader_find(const proom *p, const char *reader, size_t *at) {
    size_t lo = 0, hi = p->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(p->rd[mid].reader, reader);
        if (c == 0) return (ptrdiff_t)mid;
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    if (at) *at = lo;
    return -1;
}

/* 升序数组里第一个 >= v 的位置 */
static size_t us_lower(const int64_t *a, size_t n, int64_t v) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (a[mid] < v) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static void us_remove(proom *p, int64_t v) { /* 调用方保证 v 在数组里 */
    size_t i = us_lower(p->us, p->n, v);
    memmove(p->us + i, p->us + i + 1, (p->n - i - 1) * sizeof *p->us);
}

static void us_insert(proom *p, size_t count, int64_t v) { /* count 为插入前的个数，容量已够 */
    size_t i = us_lower(p->us, count, v);
    memmove(p->us + i + 1, p->us + i, (count - i) * sizeof *p->us);
    p->us[i] = v;
}

/* 持 mu：记 (room, reader) 的水位（只前进）；前进返回 true */
static bool peer_set_locked(cc_rs *rs, const char *room, const char *reader, const char *mid, int64_t us) {
    size_t at = 0;
    ptrdiff_t ri = room_find(rs, room, &at);
    if (ri >= 0) {
        proom *p = &rs->pr[ri];
        ptrdiff_t k = reader_find(p, reader, &at);
        if (k >= 0) {
            preader *x = &p->rd[k];
            if (us <= x->us) return false;
            char *nm = dups(mid);
            if (!nm) return false;
            free(x->msg);
            x->msg = nm;
            us_remove(p, x->us);
            us_insert(p, p->n - 1, us);
            x->us = us;
            return true;
        }
        if (rs->np >= PEERS_MAX) return false;
        if (p->n == p->cap) {
            size_t nc = p->cap ? p->cap * 2 : 4;
            preader *nr = realloc(p->rd, nc * sizeof *nr);
            if (!nr) return false;
            p->rd = nr;
            int64_t *nu = realloc(p->us, nc * sizeof *nu);
            if (!nu) return false;
            p->us = nu;
            p->cap = nc;
        }
        preader x = { dups(reader), dups(mid), us };
        if (!x.reader || !x.msg) {
            free(x.reader);
            free(x.msg);
            return false;
        }
        memmove(p->rd + at + 1, p->rd + at, (p->n - at) * sizeof *p->rd);
        p->rd[at] = x;
        us_insert(p, p->n, us);
        p->n++;
        rs->np++;
        return true;
    }
    if (rs->np >= PEERS_MAX) return false;
    if (rs->npr == rs->cappr) {
        size_t nc = rs->cappr ? rs->cappr * 2 : 8;
        proom *np = realloc(rs->pr, nc * sizeof *np);
        if (!np) return false;
        rs->pr = np;
        rs->cappr = nc;
    }
    proom p;
    memset(&p, 0, sizeof p);
    p.room = dups(room);
    p.rd = malloc(4 * sizeof *p.rd);
    p.us = malloc(4 * sizeof *p.us);
    preader x = { dups(reader), dups(mid), us };
    if (!p.room || !p.rd || !p.us || !x.reader || !x.msg) {
        free(p.room);
        free(p.rd);
        free(p.us);
        free(x.reader);
        free(x.msg);
        return false;
    }
    p.cap = 4;
    p.rd[0] = x;
    p.us[0] = us;
    p.n = 1;
    memmove(rs->pr + at + 1, rs->pr + at, (rs->npr - at) * sizeof *rs->pr);
    rs->pr[at] = p;
    rs->npr++;
    rs->np++;
    return true;
}

/* 持 mu：状态属于另一个会话（换了账号或重新登录）时整体清空 */
static void adopt_locked(cc_rs *rs, uint64_t sess) {
    if (rs->sess == sess) return;
    deactivate_locked(rs);
    peers_clear_locked(rs);
    rs->sess = sess;
}

/* ---------------------------------------------------------------- 定时线程 */

static void timer_main(void *p) {
    cc_rs *rs = (cc_rs *)p;
    cc_mutex_lock(&rs->mu);
    while (!rs->stop) {
        uint64_t now = cc_now_ms();
        /* 在途的只拦同一次激活（换了会话，旧会话的请求仍在执行时新会话照常发） */
        bool busy = rs->sending.on && rs->sending_epoch == rs->epoch;
        if (rs->pending.on && !busy && rs->room[0]) {
            uint64_t due = rs->last_send + g_interval;
            if (rs->retry_at > due) due = rs->retry_at;
            if (now < due) {
                uint64_t w = due - now;
                cc_cond_timedwait(&rs->cv, &rs->mu, (uint32_t)(w > 60000 ? 60000 : w));
                continue;
            }
            /* 到点：待发 → 在途，排进后台线程 */
            rs->sending = rs->pending;
            rs->sending_epoch = rs->epoch;
            rs->pending.on = false;
            uint64_t seq = ++rs->send_seq;
            rs->last_send = now;
            rs->reports++;
            char room[CC_DB_ID_MAX + 1], id[CC_DB_ID_MAX + 1], c[64];
            snprintf(room, sizeof room, "%s", rs->room);
            snprintf(id, sizeof id, "%s", rs->sending.id);
            snprintf(c, sizeof c, "%llu:%lld", (unsigned long long)seq, (long long)rs->sending.us);
            int code = (int)rs->epoch;
            uint64_t sess = rs->sess;
            cc_mutex_unlock(&rs->mu);
            bool ok = rs->h.enqueue(rs->h.ctx, room, id, c, code, sess);
            cc_mutex_lock(&rs->mu);
            if (!ok && rs->sending.on && rs->send_seq == seq) { /* 内存不足：放回待发，1 s 后再试 */
                cc_log(CC_LOG_WARN, TAG, "enqueue report: out of memory");
                if ((uint32_t)code == rs->epoch && (!rs->pending.on || rs->pending.us < rs->sending.us))
                    rs->pending = rs->sending;
                rs->sending.on = false;
                rs->retry_at = cc_now_ms() + 1000;
            }
            continue;
        }
        cc_cond_wait(&rs->cv, &rs->mu);
    }
    cc_mutex_unlock(&rs->mu);
}

cc_rs *cc_rs_new(const cc_rs_host *host) {
    cc_rs *rs = calloc(1, sizeof *rs);
    if (!rs) return NULL;
    rs->h = *host;
    cc_mutex_init(&rs->mu);
    cc_cond_init(&rs->cv);
    if (cc_thread_start(&rs->th, timer_main, rs) != 0) {
        cc_cond_destroy(&rs->cv);
        cc_mutex_destroy(&rs->mu);
        free(rs);
        return NULL;
    }
    rs->started = true;
    return rs;
}

void cc_rs_free(cc_rs *rs) {
    if (!rs) return;
    cc_mutex_lock(&rs->mu);
    rs->stop = true;
    cc_cond_broadcast(&rs->cv);
    cc_mutex_unlock(&rs->mu);
    if (rs->started) cc_thread_join(&rs->th);
    peers_clear_locked(rs);
    cc_cond_destroy(&rs->cv);
    cc_mutex_destroy(&rs->mu);
    free(rs);
}

/* ---------------------------------------------------------------- 界面线程 */

/* 从时间线快照取上报目标：visible_id（NULL = 最新一条）及之前最新的一条他人、已确认、未删除的消息 */
static bool pick_target(const cc_timeline_view *tv, const char *visible_id, const char *uid, rkey *out) {
    size_t end = tv->count;
    if (visible_id) {
        size_t i = 0;
        while (i < tv->count && !(tv->items[i].msg.id && strcmp(tv->items[i].msg.id, visible_id) == 0)) i++;
        if (i == tv->count) return false; /* 快照里没有（界面拿的是旧快照）：这次不上报 */
        end = i + 1;
    }
    for (size_t i = end; i-- > 0;) {
        const cc_timeline_item *it = &tv->items[i];
        const cc_message *m = &it->msg;
        if (it->delivery != CC_DELIVERY_SENT || !m->id || !id_ok(m->id)) continue;
        if (strncmp(m->id, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX)) == 0) continue;
        if (m->is_deleted) continue;
        if (m->sender_id && uid[0] && strcmp(m->sender_id, uid) == 0) continue;
        key_set(out, m->id, it->sort_us);
        return true;
    }
    return false;
}

typedef struct {
    bool found;
    int32_t unread;
    bool marked;
    char lr_id[CC_DB_ID_MAX + 1];
    int64_t lr_ms;
} rowinfo;

static rowinfo row_info(cc_snap_hub *hub, const char *room) {
    rowinfo ri;
    memset(&ri, 0, sizeof ri);
    const cc_chat_list_view *v = hub ? cc_snap_chats_acquire(hub) : NULL;
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_chat *ch = &v->rows[i].chat;
        if (!ch->room_id || strcmp(ch->room_id, room) != 0) continue;
        ri.found = true;
        ri.unread = ch->unread_count;
        ri.marked = ch->marked_unread;
        snprintf(ri.lr_id, sizeof ri.lr_id, "%s", ch->last_read_message_id ? ch->last_read_message_id : "");
        ri.lr_ms = ch->last_read_at_ms;
        break;
    }
    cc_chat_list_release(v);
    return ri;
}

bool cc_rs_reading(cc_rs *rs, const char *room) {
    if (!rs || !room || !*room) return false;
    cc_mutex_lock(&rs->mu);
    bool r = rs->readable && strcmp(rs->room, room) == 0;
    cc_mutex_unlock(&rs->mu);
    return r;
}

int cc_rs_update(cc_rs *rs, const char *room, const cc_read_cond *cond) {
    if (!rs) return CC_ERR_INVALID;
    bool leave = !room || !*room;
    if (!leave && !id_ok(room)) return CC_ERR_INVALID;
    char uid[64];
    uint64_t sess = rs->h.session(rs->h.ctx, uid, sizeof uid);
    if (!sess) return CC_ERR_CLOSED;
    cc_mutex_lock(&rs->mu);
    uint32_t ep0 = rs->epoch;
    adopt_locked(rs, sess);
    if (leave) {
        if (rs->room[0]) deactivate_locked(rs);
        uint32_t ep1 = rs->epoch;
        cc_mutex_unlock(&rs->mu);
        if (ep1 != ep0 && rs->h.cancel_stale) rs->h.cancel_stale(rs->h.ctx, ep1); /* 旧会话在途的请求取消 */
        return 0;
    }
    if (strcmp(rs->room, room) != 0) { /* 换会话：旧会话没发出的上报与重试作废，新会话重新开始一次激活 */
        deactivate_locked(rs);
        snprintf(rs->room, sizeof rs->room, "%s", room);
    }
    uint32_t ep = rs->epoch;
    rs->readable = cond && cond->window_active && cond->visible;
    cc_mutex_unlock(&rs->mu);
    if (ep != ep0 && rs->h.cancel_stale) rs->h.cancel_stale(rs->h.ctx, ep); /* 旧会话在途的请求不占住后台线程 */

    /* 015 FR-021：视口已读，不要求停在底部；仍要求窗口激活（前台）与会话区可见 */
    bool readable = cond && cond->window_active && cond->visible;
    if (!readable) return 0;
    if (rs->h.relay_only && rs->h.relay_only(rs->h.ctx) == 1) return 0; /* 服务端不保存消息状态，上报会被拒绝 */
    cc_snap_hub *hub = rs->h.hub ? rs->h.hub(rs->h.ctx) : NULL;
    const cc_timeline_view *tv = hub ? cc_snap_timeline_acquire(hub, room) : NULL;
    rkey t;
    memset(&t, 0, sizeof t);
    /* visible_latest_id 为 NULL 只在界面声明视口含窗口最新一条（at_latest）且不在定位窗口（界面标出或快照
     * has_more_after）时取窗口最新；否则视口可能停在中间，取最新会把整窗标成已读 */
    bool detached = cond->viewing_context || (tv && tv->has_more_after);
    bool null_ok = cond->at_latest && !detached;
    bool have = tv && (cond->visible_latest_id || null_ok) && pick_target(tv, cond->visible_latest_id, uid, &t);
    cc_timeline_release(tv);
    if (!have) return 0;
    rowinfo ri = row_info(hub, room);

    cc_mutex_lock(&rs->mu);
    if (rs->sess != sess || rs->epoch != ep || covered_locked(rs, t.us)) {
        cc_mutex_unlock(&rs->mu);
        return 0;
    }
    bool first = !rs->acked.on && !rs->pending.on;
    if (first && ri.found && ri.unread == 0 && !ri.marked &&
        ((ri.lr_id[0] && strcmp(ri.lr_id, t.id) == 0) || (ri.lr_ms > 0 && t.us / 1000 < ri.lr_ms))) {
        rs->acked = t; /* 服务端已读到这里、也没被标未读：这次进入不必再报 */
        cc_mutex_unlock(&rs->mu);
        return 0;
    }
    rs->pending = t;
    cc_cond_signal(&rs->cv);
    cc_mutex_unlock(&rs->mu);
    return 0;
}

int64_t cc_rs_peer_until(cc_rs *rs, const char *room, const char *reader) {
    if (!rs || !room) return 0;
    int64_t best = 0;
    cc_mutex_lock(&rs->mu);
    ptrdiff_t ri = room_find(rs, room, NULL);
    if (ri >= 0) {
        const proom *p = &rs->pr[ri];
        if (!reader) {
            best = p->n ? p->us[p->n - 1] : 0;
        } else {
            ptrdiff_t k = reader_find(p, reader, NULL);
            if (k >= 0) best = p->rd[k].us;
        }
    }
    cc_mutex_unlock(&rs->mu);
    return best;
}

int cc_rs_peer_count(cc_rs *rs, const char *room, int64_t sort_us) {
    if (!rs || !room) return 0;
    int n = 0;
    cc_mutex_lock(&rs->mu);
    ptrdiff_t ri = room_find(rs, room, NULL);
    if (ri >= 0) {
        const proom *p = &rs->pr[ri];
        n = (int)(p->n - us_lower(p->us, p->n, sort_us));
    }
    cc_mutex_unlock(&rs->mu);
    return n;
}

/* ---------------------------------------------------------------- WS 会话线程 */

/* 时间线快照里某条消息的 sort_us（没有为 0） */
static int64_t snap_msg_us(cc_rs *rs, const char *room, const char *id) {
    cc_snap_hub *hub = rs->h.hub ? rs->h.hub(rs->h.ctx) : NULL;
    const cc_timeline_view *tv = hub ? cc_snap_timeline_acquire(hub, room) : NULL;
    int64_t us = 0;
    for (size_t i = 0; tv && i < tv->count; i++)
        if (tv->items[i].msg.id && strcmp(tv->items[i].msg.id, id) == 0) {
            us = tv->items[i].sort_us;
            break;
        }
    cc_timeline_release(tv);
    return us;
}

void cc_rs_ws_read(cc_rs *rs, const char *text, size_t len) {
    if (!rs || !text) return;
    char uid[64];
    uint64_t sess = rs->h.session(rs->h.ctx, uid, sizeof uid);
    if (!sess || !uid[0]) return;
    cj_doc *d = cj_read(text, len, NULL);
    cj_val *v = cj_doc_get_root(d);
    const char *room = jstr(v, "room_id"), *reader = jstr(v, "reader_id"), *mid = jstr(v, "message_id");
    const char *until = jstr(v, "read_until_at");
    if (!room || !reader || !*reader || !mid || !id_ok(room) || strlen(reader) > CC_DB_ID_MAX || !id_ok(mid)) {
        cj_doc_free(d);
        return;
    }
    int64_t us = until ? cc_db_time_us(until) : 0;
    if (us <= 0) us = snap_msg_us(rs, room, mid); /* 旧服务端没有 read_until_at：按被点名的消息 */
    if (us <= 0) {
        cc_log(CC_LOG_DEBUG, TAG, "message_read without time and message not in timeline");
        cj_doc_free(d);
        return;
    }
    bool own = strcmp(reader, uid) == 0;
    char *payload = NULL;
    cc_mutex_lock(&rs->mu);
    adopt_locked(rs, sess);
    if (own) {
        /* 本人（其他设备或本机）读到这里：当前会话不再上报不比它新的目标 */
        if (strcmp(rs->room, room) == 0 && (!rs->acked.on || us > rs->acked.us)) {
            key_set(&rs->acked, mid, us);
            if (rs->pending.on && rs->pending.us <= us) {
                rs->pending.on = false;
                rs->fails = 0;
                rs->retry_at = 0;
            }
        }
    } else {
        if (peer_set_locked(rs, room, reader, mid, us)) {
            cj_writer w;
            cj_w_init(&w);
            cj_w_obj_begin(&w);
            cj_w_key(&w, "room_id");
            cj_w_str(&w, room);
            cj_w_key(&w, "reader_id");
            cj_w_str(&w, reader);
            cj_w_key(&w, "message_id");
            cj_w_str(&w, mid);
            cj_w_key(&w, "read_until_us");
            cj_w_int(&w, us);
            cj_w_obj_end(&w);
            payload = cj_w_finish(&w, NULL);
        }
    }
    cc_mutex_unlock(&rs->mu);
    if (payload) rs->h.emit(rs->h.ctx, CC_EV_READ_PEER, 0, 0, dups(room), payload);
    cj_doc_free(d);
}

void cc_rs_ws_ready(cc_rs *rs) {
    if (!rs) return;
    cc_mutex_lock(&rs->mu);
    if (rs->pending.on && rs->retry_at) {
        rs->retry_at = 0;
        cc_cond_signal(&rs->cv);
    }
    cc_mutex_unlock(&rs->mu);
}

/* ---------------------------------------------------------------- 后台线程 */

void cc_rs_reset(cc_rs *rs) {
    if (!rs) return;
    cc_mutex_lock(&rs->mu);
    deactivate_locked(rs);
    peers_clear_locked(rs);
    rs->sess = 0;
    cc_mutex_unlock(&rs->mu);
}

/* 会重试的失败：请求可能没到、结果不确定或服务端暂时不收（上报幂等，重发无害）。对照 Swift：任何失败都在下一次评估时
 * 重报；这里只把明确的业务拒绝（401/403/404/426 与其他 4xx）排除在外。
 * 429（限流）、408 与没有 HTTP 状态的网络层失败（TLS 握手、证书、代理等归为 CC_FAIL_UNKNOWN）也重试。 */
static bool retryable(const cc_api_result *r) {
    if (r->fail == CC_FAIL_OFFLINE || r->fail == CC_FAIL_TIMEOUT || r->fail == CC_FAIL_SERVER ||
        r->fail == CC_FAIL_INVALID_RESPONSE || r->fail == CC_FAIL_DECODING || r->fail == CC_FAIL_CANCELLED)
        return true;
    return r->fail == CC_FAIL_UNKNOWN && (r->status == 429 || r->status == 408 || (r->status == 0 && r->net_err != 0));
}

static void run_report(cc_rs *rs, const char *room, const char *id, const char *c, uint32_t epoch, uint64_t sess,
                       cc_net_cancel *cancel) {
    unsigned long long seq = 0;
    long long us = 0;
    if (!room || !id || !c || sscanf(c, "%llu:%lld", &seq, &us) != 2) return;
    uint64_t now_sess = rs->h.session(rs->h.ctx, NULL, 0); /* 排队期间退出或换了账号：不替新身份发 */
    cc_mutex_lock(&rs->mu);
    bool live = now_sess == sess && rs->sess == sess && rs->epoch == epoch && strcmp(rs->room, room) == 0;
    if (!live) { /* 排队期间换了会话或账号：不发 */
        if (rs->sending.on && rs->send_seq == seq) rs->sending.on = false;
        cc_cond_signal(&rs->cv);
        cc_mutex_unlock(&rs->mu);
        cc_log(CC_LOG_DEBUG, TAG, "report dropped (switched)");
        return;
    }
    cc_mutex_unlock(&rs->mu);

    char path[CC_DB_ID_MAX + 48];
    snprintf(path, sizeof path, "/rooms/%s/messages/read_until", room);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "message_id");
    cj_w_str(&w, id);
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    cc_api_result r;
    memset(&r, 0, sizeof r);
    int rc;
    if (!body) {
        r.fail = CC_FAIL_UNKNOWN;
        r.net_err = CC_ERR_NOMEM;
        rc = -1;
    } else {
        cc_api_req q;
        memset(&q, 0, sizeof q);
        q.method = "POST";
        q.path = path;
        q.json = body;
        q.cancel = cancel;
        rc = rs->h.call(rs->h.ctx, &q, &r);
    }
    free(body);
    bool ok = rc == 0;
    int64_t count = ok ? cj_get_sint(cj_obj_get(r.payload, "count")) : 0;
    int64_t retry_ms = -1;
    cc_mutex_lock(&rs->mu);
    if (rs->sending.on && rs->send_seq == seq) rs->sending.on = false;
    bool cur = rs->sess == sess && rs->epoch == epoch;
    if (cur && ok) {
        if (!rs->acked.on || us > rs->acked.us) key_set(&rs->acked, id, us);
        if (rs->pending.on && rs->pending.us <= rs->acked.us) rs->pending.on = false;
        rs->fails = 0;
        rs->retry_at = 0;
    } else if (cur && retryable(&r)) {
        /* 放回待发：已被本人回执（其他设备）覆盖的不放；已有更新的待发目标时保留更新的 */
        bool covered = rs->acked.on && us <= rs->acked.us;
        if (!covered && (!rs->pending.on || rs->pending.us < us)) key_set(&rs->pending, id, us);
        if (rs->pending.on) {
            int i = rs->fails < 4 ? rs->fails : 3;
            rs->fails++;
            retry_ms = g_backoff[i];
            rs->retry_at = cc_now_ms() + (uint64_t)retry_ms;
        }
    } else if (cur) {
        if (!rs->rejected.on || us > rs->rejected.us) key_set(&rs->rejected, id, us);
    }
    cc_cond_signal(&rs->cv);
    cc_mutex_unlock(&rs->mu);
    if (ok) rs->h.applied(rs->h.ctx, sess, room, id, us); /* 会话列表：清标未读、读到末条时未读清零 */
    else cc_log(CC_LOG_INFO, TAG, "report failed fail=%d status=%ld retry_ms=%lld", r.fail, r.status, (long long)retry_ms);

    w = (cj_writer){ 0 };
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "message_id");
    cj_w_str(&w, id);
    cj_w_key(&w, "ok");
    cj_w_bool(&w, ok);
    if (ok) {
        cj_w_key(&w, "count");
        cj_w_int(&w, count);
    }
    cj_w_key(&w, "fail");
    cj_w_int(&w, r.fail);
    cj_w_key(&w, "kind");
    cj_w_str(&w, cc_api_fail_name(r.fail));
    cj_w_key(&w, "retry_ms");
    cj_w_int(&w, retry_ms);
    cj_w_key(&w, "stale");
    cj_w_bool(&w, !cur);
    cj_w_obj_end(&w);
    int32_t code = ok ? 0 : r.net_err ? r.net_err : (int32_t)r.status;
    rs->h.emit(rs->h.ctx, CC_EV_READ_REPORTED, 0, code, dups(room), cj_w_finish(&w, NULL));
    cc_api_result_free(&r);
}

static void write_reader(cj_writer *w, const cj_val *x) {
    cj_w_obj_begin(w);
    static const char *const keys[] = { "user_id", "username", "nickname", "avatar_url", "read_at" };
    for (size_t k = 0; k < sizeof keys / sizeof keys[0]; k++) {
        cj_w_key(w, keys[k]);
        cj_w_str(w, jstr(x, keys[k]));
    }
    const char *at = jstr(x, "read_at");
    cj_w_key(w, "read_at_ms");
    cj_w_int(w, at ? cc_db_time_us(at) / 1000 : 0);
    cj_val *ap = cj_obj_get(x, "read_at_approximate");
    cj_w_key(w, "read_at_approximate");
    cj_w_bool(w, cj_is_bool(ap) && cj_get_bool(ap));
    cj_w_obj_end(w);
}

static void run_details(cc_rs *rs, cc_req req, const char *room, const char *id, uint64_t sess, cc_net_cancel *cancel) {
    if (!sess || rs->h.session(rs->h.ctx, NULL, 0) != sess) { /* 提交后退出或换了账号：不替新身份查 */
        cc_api_result r;
        memset(&r, 0, sizeof r);
        r.fail = CC_FAIL_CANCELLED;
        r.net_err = CC_ERR_ABORTED;
        snprintf(r.message, sizeof r.message, "会话已变化");
        rs->h.emit_fail(rs->h.ctx, req, &r);
        return;
    }
    char path[2 * CC_DB_ID_MAX + 48];
    snprintf(path, sizeof path, "/rooms/%s/messages/%s/reads", room ? room : "", id ? id : "");
    cc_api_kv q1 = { "meta", "1" };
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.method = "GET";
    q.path = path;
    q.query = &q1;
    q.nquery = 1;
    q.cancel = cancel;
    cc_api_result r;
    memset(&r, 0, sizeof r);
    if (rs->h.call(rs->h.ctx, &q, &r) != 0) {
        rs->h.emit_fail(rs->h.ctx, req, &r);
        cc_api_result_free(&r);
        return;
    }
    const cj_val *p = r.payload;
    const cj_val *readers = cj_is_arr(p) ? p : cj_obj_get(p, "readers");
    if (!cj_is_arr(readers)) { /* 2xx 但既不是数组也没有 readers 数组 */
        cc_api_result_free(&r);
        memset(&r, 0, sizeof r);
        r.fail = CC_FAIL_DECODING;
        r.status = 200;
        snprintf(r.message, sizeof r.message, "已读详情格式不对");
        rs->h.emit_fail(rs->h.ctx, req, &r);
        return;
    }
    bool meta = cj_is_obj(p);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, room);
    cj_w_key(&w, "message_id");
    cj_w_str(&w, id);
    cj_w_key(&w, "readers");
    cj_w_arr_begin(&w);
    size_t n = 0;
    for (size_t i = 0; i < cj_arr_size(readers); i++) {
        const cj_val *x = cj_arr_get(readers, i);
        if (!cj_is_obj(x) || !jstr(x, "user_id")) continue; /* 缺用户 ID 的项跳过 */
        write_reader(&w, x);
        n++;
    }
    cj_w_arr_end(&w);
    cj_w_key(&w, "count");
    cj_w_uint(&w, n);
    cj_val *rv = meta ? cj_obj_get(p, "restricted") : NULL;
    cj_w_key(&w, "restricted");
    cj_w_bool(&w, cj_is_bool(rv) && cj_get_bool(rv));
    cj_w_key(&w, "restricted_reason");
    cj_w_str(&w, meta ? jstr(p, "restricted_reason") : NULL);
    static const char *const lims[] = { "member_limit", "expire_seconds" };
    for (int k = 0; k < 2; k++) {
        cj_val *x = meta ? cj_obj_get(p, lims[k]) : NULL;
        cj_w_key(&w, lims[k]);
        if (cj_is_int(x)) cj_w_int(&w, cj_get_sint(x));
        else cj_w_null(&w);
    }
    cj_w_obj_end(&w);
    char *out = cj_w_finish(&w, NULL);
    if (out) rs->h.emit(rs->h.ctx, CC_EV_DONE, req, (int32_t)r.status, NULL, out);
    else rs->h.emit(rs->h.ctx, CC_EV_FAILED, req, CC_ERR_NOMEM, dups("内存不足"), NULL);
    cc_api_result_free(&r);
}

void cc_rs_run(cc_rs *rs, int kind, cc_req req, const char *a, const char *b, const char *c, int code, uint64_t sess,
               cc_net_cancel *cancel) {
    if (!rs) return;
    if (kind == CC_RS_CMD_REPORT) run_report(rs, a, b, c, (uint32_t)code, sess, cancel);
    else if (kind == CC_RS_CMD_DETAILS) run_details(rs, req, a, b, sess, cancel);
}

/* ---------------------------------------------------------------- 测试 */

void cc_rs_test_state_get(cc_rs *rs, cc_rs_test_state *out) {
    memset(out, 0, sizeof *out);
    if (!rs) return;
    cc_mutex_lock(&rs->mu);
    snprintf(out->room, sizeof out->room, "%s", rs->room);
    if (rs->acked.on) snprintf(out->acked, sizeof out->acked, "%s", rs->acked.id);
    if (rs->pending.on) snprintf(out->pending, sizeof out->pending, "%s", rs->pending.id);
    if (rs->sending.on) snprintf(out->sending, sizeof out->sending, "%s", rs->sending.id);
    out->fails = rs->fails;
    out->retry_wait = rs->pending.on && rs->retry_at > cc_now_ms();
    out->reports = rs->reports;
    out->epoch = rs->epoch;
    out->sess = rs->sess;
    cc_mutex_unlock(&rs->mu);
}
