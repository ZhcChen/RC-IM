/* 时间线同步（022 T081）。规则与线程约定见 timeline.h。
 *
 * 协议依据（不改服务端，以 api/src 为准）：
 *   - GET /rooms/{id}/messages?limit=&before_id=|since_id=|around_id=：裸数组、新到旧；limit 默认 50、夹到 1–200；三个游标互斥。
 *     before_id 按 created_at 比较，锚点不存在时退回最新一页（所以更早页只保留严格早于锚点的行，并以“有新增且满页”判断还有更早）；
 *     since_id 按 room_seq（锚点之后最早的 limit 条，再反转成新到旧），锚点不存在或没有序号时退回最新一页；
 *     around_id 返回目标、更早 limit/2 条、更新 limit - limit/2 - 1 条（两边至少 1），目标不可见时 404。
 *   - GET /rooms/{id}/messages/sync?after_seq=&limit=：{messages（room_seq 升序）, through_seq, latest_seq, has_more}，limit 默认 100、
 *     上限 200；(after_seq, through_seq] 里没返回的序号是合法空号。旧服务端没有这个路由（404）。
 *   - WS "message"：顶层平铺，时间字段是 timestamp，有序号才带 room_seq；"message_update"：update_type edited / deleted。
 *   - 服务端按 visible_from（入群、本人清空、删除聊天）过滤；客户端另按会话的截断点过滤缓存（db.h 的规则：<= cutoff 删除）。 */
#include "timeline.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "db.h"
#include "json.h"
#include "snapshot.h"
#include "thread.h"

/* ---------------------------------------------------------------- 常量（测试可改） */

#define TL_PAGE 50
#define TL_WINDOW 1000
#define TL_PAGES 10
#define TL_BACKLOG 500
#define TL_SYNC_PAGE 100
/* 向前翻页每页条数：桌面滚轮 / 拖动滚动条翻得快，50 条容易顶到头等加载（同 Android OLDER_HISTORY_PAGE_SIZE） */
#define TL_OLDER_PAGE 100
/* 打开会话首页上限（服务端单页上限 200）：未读多时首页取“未读 + 20”，让第一条未读在首页里 */
#define TL_OPEN_MAX 200
#define TL_OPEN_EXTRA 20

#define TL_DROP_RETRIES 4 /* 017：同一位置的补拉页持续有解析不了的消息，重试这么多次后放弃（与 Android 对齐） */
static int g_drop_retries = TL_DROP_RETRIES;
static int g_page = TL_PAGE, g_window = TL_WINDOW, g_pages = TL_PAGES, g_backlog = TL_BACKLOG, g_sync_page = TL_SYNC_PAGE;
static int g_older_page = TL_OLDER_PAGE, g_open_max = TL_OPEN_MAX;
#define TL_REC_PAGES 4 /* T084 对账：每次最多拉的页数 */
static int g_rec_pages = TL_REC_PAGES;

void cc_tl_test_reconcile_pages(int pages) {
    if (pages > 0) g_rec_pages = pages;
}

/* 测试改页大小时，向前翻页与打开首页也用同一大小（既有用例按“每页 N 条”写）；要测它们各自的大小用 cc_tl_test_open_older */
void cc_tl_test_limits(int page, int window_max, int catchup_pages, int backlog, int sync_page) {
    if (page > 0) g_page = g_older_page = g_open_max = page;
    if (window_max > 0) g_window = window_max;
    if (catchup_pages > 0) g_pages = catchup_pages;
    if (backlog > 0) g_backlog = backlog;
    if (sync_page > 0) g_sync_page = sync_page;
}

void cc_tl_test_open_older(int open_max, int older_page) {
    if (open_max > 0) g_open_max = open_max;
    if (older_page > 0) g_older_page = older_page;
}

void cc_tl_test_drop_retries(int n) {
    if (n > 0) g_drop_retries = n;
}

/* 打开会话首页大小：没有未读按页大小；有未读取“未读 + 20”，夹在 [页大小, 上限] */
static int open_page_size(int unread) {
    if (unread <= 0) return g_page;
    int want = unread > g_open_max ? g_open_max : unread + TL_OPEN_EXTRA;
    if (want > g_open_max) want = g_open_max;
    return want < g_page ? g_page : want;
}

void cc_tl_test_reset_limits(void) {
    g_drop_retries = TL_DROP_RETRIES;
    g_older_page = TL_OLDER_PAGE;
    g_open_max = TL_OPEN_MAX;
    g_page = TL_PAGE;
    g_window = TL_WINDOW;
    g_pages = TL_PAGES;
    g_backlog = TL_BACKLOG;
    g_sync_page = TL_SYNC_PAGE;
    g_rec_pages = TL_REC_PAGES;
}

static const uint32_t k_backoff_ms[] = { 1000, 2000, 5000, 10000 };

/* ---------------------------------------------------------------- 结构 */

typedef struct {
    char *id, *json, *local_id;
    int64_t sort; /* created_at 微秒（与 db 的排序键相同） */
    int64_t seq;  /* room_seq，-1 没有 */
    int delivery; /* CC_DELIVERY_* */
    uint32_t flags; /* CC_TL_GAP_BEFORE */
} tl_item;

typedef struct {
    tl_item *v;
    size_t n, cap;
} tl_rows;

enum { MODE_LATEST = 0, MODE_DETACHED = 1 };

typedef struct tl_room {
    struct tl_room *next;
    char *id;
    /* 以下受 tl->mu 保护 */
    uint64_t epoch, use;
    bool closed;
    cc_req older_req, newer_req;
    bool catchup_queued;
    bool rejoin;           /* join 刚生效：下一次补拉不按“已确认连续”跳过 */
    /* 以下只由后台线程读写 */
    bool loaded;           /* 已装配过（缓存或服务端） */
    tl_rows w;             /* 窗口，按 (sort, id) 升序 */
    int mode;
    bool has_before, has_after;
    bool db_cached;        /* db 里有这个会话的消息缓存 */
    bool db_more;          /* db 缓存状态：缓存最旧一条之前服务端还有 */
    char *anchor;
    int source;
    uint32_t loading;      /* CC_VIEW_LOADING* */
    int32_t error;
    int64_t validated_ms;
    char *cursor;          /* 补拉游标：已与服务端确认连续的最新一条已确认消息 */
    int64_t cursor_sort;
    int64_t synced_seq;    /* 连续已同步序号，-1 不知道 */
    bool synced_ever;
    uint64_t sync_ws;      /* 确认连续时的连接 epoch */
    int64_t cutoff;
    int fails;
    int drop_n;            /* 017：同一位置补拉页解析失败的连续次数（0 = 没有） */
    int64_t drop_key;      /* 上面计数对应的位置：本轮最多可推进到的序号 */
    uint64_t retry_at;
    bool need_reconcile;   /* T084：对账失败，到点重试 */
    int rec_fails;         /* 对账自己的退避（不与补拉共用：补拉一直失败时不拖住对账） */
    uint64_t rec_retry_at;
    uint64_t base;         /* 快照条件发布的 base */
    cc_tl_test_state mirror; /* 测试用：每次发布时在 mu 内抄一份（测试线程读它，不碰后台线程的字段） */
} tl_room;

struct cc_tl {
    cc_mutex mu;
    tl_room *rooms, *grave;
    uint64_t ws_epoch, clock;
    uint64_t epochs; /* 房间 epoch 的全局单调计数（关闭后重开的房间不与旧命令撞号） */
    bool sync_unsupported; /* 后台线程写、测试读：受 mu 保护 */
    cc_tl_ops ops;
    void (*test_fn)(cc_tl *, void *); /* 测试用：CC_TL_CMD_TEST 在后台线程上调用（受 mu 保护） */
    void *test_user;
};

/* ---------------------------------------------------------------- 小工具 */

static char *dupz(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static void item_free(tl_item *it) {
    free(it->id);
    free(it->json);
    free(it->local_id);
    memset(it, 0, sizeof *it);
}

static void rows_free(tl_rows *r) {
    for (size_t i = 0; i < r->n; i++) item_free(&r->v[i]);
    free(r->v);
    memset(r, 0, sizeof *r);
}

static bool rows_push(tl_rows *r, tl_item *it) { /* 拿走 it 的内容 */
    if (r->n == r->cap) {
        size_t nc = r->cap ? r->cap * 2 : 16;
        tl_item *nv = realloc(r->v, nc * sizeof *nv);
        if (!nv) {
            item_free(it);
            return false;
        }
        r->v = nv;
        r->cap = nc;
    }
    r->v[r->n++] = *it;
    memset(it, 0, sizeof *it);
    return true;
}

static int cmp_key(int64_t sa, const char *ia, int64_t sb, const char *ib) {
    if (sa != sb) return sa < sb ? -1 : 1;
    return strcmp(ia, ib);
}

static bool is_local(const tl_item *it) { return strncmp(it->id, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX)) == 0; }

static ptrdiff_t rows_find(const tl_rows *r, const char *id) {
    for (size_t i = 0; i < r->n; i++)
        if (strcmp(r->v[i].id, id) == 0) return (ptrdiff_t)i;
    return -1;
}

static void rows_remove_at(tl_rows *r, size_t i) {
    item_free(&r->v[i]);
    memmove(&r->v[i], &r->v[i + 1], (r->n - i - 1) * sizeof *r->v);
    r->n--;
}

static size_t rows_lower(const tl_rows *r, int64_t sort, const char *id) {
    size_t lo = 0, hi = r->n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (cmp_key(r->v[mid].sort, r->v[mid].id, sort, id) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* 并入一行（拿走 it）：同 ID 的覆盖正文、序号、排序键（保留缺口标记，local_id 没给时保留原值），否则按序插入。
 * *added 在新插入时 +1。内存不足返回 false。 */
static bool rows_upsert(tl_rows *r, tl_item *it, size_t *added) {
    ptrdiff_t at = rows_find(r, it->id);
    if (at >= 0) {
        tl_item *old = &r->v[at];
        if (!it->local_id && old->local_id) {
            it->local_id = old->local_id;
            old->local_id = NULL;
        }
        it->flags |= old->flags;
        rows_remove_at(r, (size_t)at);
    } else if (added) {
        (*added)++;
    }
    size_t pos = rows_lower(r, it->sort, it->id);
    if (r->n == r->cap) {
        size_t nc = r->cap ? r->cap * 2 : 16;
        tl_item *nv = realloc(r->v, nc * sizeof *nv);
        if (!nv) {
            item_free(it);
            return false;
        }
        r->v = nv;
        r->cap = nc;
    }
    memmove(&r->v[pos + 1], &r->v[pos], (r->n - pos) * sizeof *r->v);
    r->v[pos] = *it;
    r->n++;
    memset(it, 0, sizeof *it);
    return true;
}

static const tl_item *oldest_confirmed(const tl_rows *r) {
    for (size_t i = 0; i < r->n; i++)
        if (!is_local(&r->v[i])) return &r->v[i];
    return NULL;
}

static const tl_item *newest_confirmed(const tl_rows *r) {
    for (size_t i = r->n; i > 0; i--)
        if (!is_local(&r->v[i - 1])) return &r->v[i - 1];
    return NULL;
}

static int64_t max_seq(const tl_rows *r) {
    int64_t m = -1;
    for (size_t i = 0; i < r->n; i++)
        if (r->v[i].seq > m) m = r->v[i].seq;
    return m;
}

/* 服务端消息对象 → 行。缺 id、room_id 与会话不符、时间无法解析的返回 false。 */
static bool item_from_val(const cj_val *v, const char *room, tl_item *out) {
    memset(out, 0, sizeof *out);
    if (!cj_is_obj(v)) return false;
    const cj_val *idv = cj_obj_get(v, "id");
    if (!cj_is_str(idv) || !cj_get_len(idv)) idv = cj_obj_get(v, "message_id");
    if (!cj_is_str(idv) || !cj_get_len(idv) || cj_get_len(idv) > CC_DB_ID_MAX) return false;
    const cj_val *rv = cj_obj_get(v, "room_id");
    if (cj_is_str(rv) && room && strcmp(cj_get_str(rv), room) != 0) return false;
    int64_t sort = cc_db_time_us(cj_get_str(cj_obj_get(v, "created_at")));
    if (sort == 0) return false;
    const cj_val *sv = cj_obj_get(v, "room_seq");
    out->seq = cj_is_int(sv) && cj_get_sint(sv) > 0 ? cj_get_sint(sv) : -1;
    out->sort = sort;
    out->id = dupz(cj_get_str(idv));
    out->json = cj_val_write(v, NULL);
    out->delivery = CC_DELIVERY_SENT;
    if (!out->id || !out->json) {
        item_free(out);
        return false;
    }
    return true;
}

static bool item_from_json(const char *json, const char *room, tl_item *out) {
    memset(out, 0, sizeof *out);
    if (!json) return false;
    cj_doc *d = cj_read(json, strlen(json), NULL);
    bool ok = d && item_from_val(cj_doc_get_root(d), room, out);
    cj_doc_free(d);
    return ok;
}

/* 数组（服务端顺序任意）→ 升序去重的行；*raw 为数组长度（含解析不了的） */
static void rows_from_arr(const cj_val *arr, const char *room, tl_rows *out, size_t *raw) {
    memset(out, 0, sizeof *out);
    size_t n = cj_is_arr(arr) ? cj_arr_size(arr) : 0;
    if (raw) *raw = n;
    for (size_t i = 0; i < n; i++) {
        tl_item it;
        if (item_from_val(cj_arr_get(arr, i), room, &it)) rows_upsert(out, &it, NULL);
    }
}

/* 截断点之前（<= cutoff）的已确认行删掉；返回删掉的条数 */
static size_t rows_cut(tl_rows *r, int64_t cutoff) {
    if (cutoff <= 0) return 0;
    size_t removed = 0;
    for (size_t i = 0; i < r->n;) {
        if (!is_local(&r->v[i]) && r->v[i].sort <= cutoff) {
            rows_remove_at(r, i);
            removed++;
        } else {
            i++;
        }
    }
    return removed;
}

static void clear_gaps(tl_rows *r) {
    for (size_t i = 0; i < r->n; i++) r->v[i].flags &= ~(uint32_t)CC_TL_GAP_BEFORE;
}

static bool has_gap(const tl_rows *r) {
    for (size_t i = 0; i < r->n; i++)
        if (r->v[i].flags & CC_TL_GAP_BEFORE) return true;
    return false;
}

static void set_str(char **dst, const char *s) {
    char *p = dupz(s);
    free(*dst);
    *dst = p;
}

/* ---------------------------------------------------------------- 房间表（任意线程，持 mu） */

static tl_room *find_room_locked(cc_tl *tl, const char *room) {
    for (tl_room *r = tl->rooms; r; r = r->next)
        if (strcmp(r->id, room) == 0) return r;
    return NULL;
}

static void room_free(tl_room *r) {
    rows_free(&r->w);
    free(r->id);
    free(r->anchor);
    free(r->cursor);
    free(r);
}

/* 从打开表移进待回收表（持 mu） */
static void bury_locked(cc_tl *tl, tl_room *r) {
    for (tl_room **pp = &tl->rooms; *pp; pp = &(*pp)->next)
        if (*pp == r) {
            *pp = r->next;
            break;
        }
    r->closed = true;
    r->epoch = ++tl->epochs;
    r->next = tl->grave;
    tl->grave = r;
}

cc_tl *cc_tl_new(const cc_tl_ops *ops) {
    if (!ops) return NULL;
    cc_tl *tl = calloc(1, sizeof *tl);
    if (!tl) return NULL;
    tl->ops = *ops;
    cc_mutex_init(&tl->mu);
    return tl;
}

void cc_tl_free(cc_tl *tl) {
    if (!tl) return;
    for (tl_room *r = tl->rooms; r;) {
        tl_room *n = r->next;
        room_free(r);
        r = n;
    }
    for (tl_room *r = tl->grave; r;) {
        tl_room *n = r->next;
        room_free(r);
        r = n;
    }
    cc_mutex_destroy(&tl->mu);
    free(tl);
}

static bool room_id_ok(const char *room) { return room && *room && strlen(room) <= CC_DB_ID_MAX; }

int cc_tl_register(cc_tl *tl, const char *room, uint64_t *epoch) {
    if (!tl || !room_id_ok(room)) return CC_ERR_INVALID;
    bool gc = false;
    char *victim = NULL; /* 被 LRU 关闭的会话（锁外撤快照、推事件） */
    cc_mutex_lock(&tl->mu);
    tl_room *r = find_room_locked(tl, room);
    if (!r) {
        r = calloc(1, sizeof *r);
        char *id = r ? dupz(room) : NULL;
        if (!id) {
            cc_mutex_unlock(&tl->mu);
            free(r);
            return CC_ERR_NOMEM;
        }
        r->id = id;
        r->synced_seq = -1;
        /* 打开的会话最多与快照槽数相同：超出时关闭最久没用的 */
        size_t count = 0;
        tl_room *lru = NULL;
        for (tl_room *x = tl->rooms; x; x = x->next) {
            count++;
            if (!lru || x->use < lru->use) lru = x;
        }
        if (count >= CC_SNAP_TIMELINES && lru) {
            victim = dupz(lru->id); /* 内存不足时快照留给 hub 自己淘汰 */
            bury_locked(tl, lru);
            gc = true;
        }
        r->next = tl->rooms;
        tl->rooms = r;
    }
    r->epoch = ++tl->epochs;
    r->use = ++tl->clock;
    r->older_req = r->newer_req = 0; /* 旧 epoch 的翻页随之作废：之后的翻页重新提交 */
    if (epoch) *epoch = r->epoch;
    cc_mutex_unlock(&tl->mu);
    if (victim) {
        /* 停同步之后再撤快照：被关闭的房间之后的发布都带着更早的 base，hub 按关闭代号作废（不会放回来） */
        cc_snap_hub *h = tl->ops.hub ? tl->ops.hub(tl->ops.ctx) : NULL;
        if (h) cc_snap_timeline_drop(h, victim);
        if (tl->ops.emit) tl->ops.emit(tl->ops.ctx, CC_EV_TIMELINE_RESET, 0, CC_TL_RESET_CLOSED, victim, NULL);
        else free(victim);
    }
    if (gc && tl->ops.enqueue) tl->ops.enqueue(tl->ops.ctx, CC_TL_CMD_GC, NULL, 0, 0);
    return 0;
}

int cc_tl_bump(cc_tl *tl, const char *room, uint64_t *epoch) {
    if (!tl || !room_id_ok(room)) return CC_ERR_INVALID;
    cc_mutex_lock(&tl->mu);
    tl_room *r = find_room_locked(tl, room);
    if (r) {
        r->epoch = ++tl->epochs;
        r->use = ++tl->clock;
        r->older_req = r->newer_req = 0;
        if (epoch) *epoch = r->epoch;
    }
    cc_mutex_unlock(&tl->mu);
    return r ? 0 : CC_ERR_CLOSED;
}

bool cc_tl_close(cc_tl *tl, const char *room) {
    if (!tl || !room_id_ok(room)) return false;
    cc_mutex_lock(&tl->mu);
    tl_room *r = find_room_locked(tl, room);
    if (r) bury_locked(tl, r);
    cc_mutex_unlock(&tl->mu);
    if (r && tl->ops.enqueue) tl->ops.enqueue(tl->ops.ctx, CC_TL_CMD_GC, NULL, 0, 0);
    return r != NULL;
}

cc_req cc_tl_coalesce(cc_tl *tl, const char *room, bool older,
                      cc_req (*submit)(void *ctx, int kind, const char *room, uint64_t epoch), void *ctx) {
    if (!tl || !room_id_ok(room) || !submit) return 0;
    cc_mutex_lock(&tl->mu);
    tl_room *r = find_room_locked(tl, room);
    cc_req req = 0;
    if (r) {
        cc_req *slot = older ? &r->older_req : &r->newer_req;
        if (*slot) req = *slot;
        else req = *slot = submit(ctx, older ? CC_TL_CMD_OLDER : CC_TL_CMD_NEWER, room, r->epoch);
    }
    cc_mutex_unlock(&tl->mu);
    return req;
}

void cc_tl_cancelled(cc_tl *tl, const char *room, cc_req req) {
    if (!tl || !room || !req) return;
    cc_mutex_lock(&tl->mu);
    tl_room *r = find_room_locked(tl, room);
    if (r && r->older_req == req) r->older_req = 0;
    if (r && r->newer_req == req) r->newer_req = 0;
    cc_mutex_unlock(&tl->mu);
}

void cc_tl_touch(cc_tl *tl, const char *room) {
    if (!tl || !room) return;
    cc_mutex_lock(&tl->mu);
    tl_room *r = find_room_locked(tl, room);
    if (r) r->use = ++tl->clock;
    cc_mutex_unlock(&tl->mu);
}

char **cc_tl_open_rooms(cc_tl *tl, size_t *n) {
    *n = 0;
    if (!tl) return NULL;
    cc_mutex_lock(&tl->mu);
    size_t cnt = 0;
    for (tl_room *r = tl->rooms; r; r = r->next) cnt++;
    char **v = calloc(cnt ? cnt : 1, sizeof *v);
    size_t k = 0;
    for (tl_room *r = tl->rooms; v && r; r = r->next)
        if ((v[k] = dupz(r->id))) k++;
    cc_mutex_unlock(&tl->mu);
    *n = k;
    return v;
}

bool cc_tl_is_open(cc_tl *tl, const char *room) {
    if (!tl || !room) return false;
    cc_mutex_lock(&tl->mu);
    bool open = find_room_locked(tl, room) != NULL;
    cc_mutex_unlock(&tl->mu);
    return open;
}

void cc_tl_ws_ready(cc_tl *tl) {
    if (!tl) return;
    cc_mutex_lock(&tl->mu);
    tl->ws_epoch++;
    bool any = tl->rooms != NULL;
    cc_mutex_unlock(&tl->mu);
    if (any && tl->ops.enqueue) tl->ops.enqueue(tl->ops.ctx, CC_TL_CMD_CATCHUP, NULL, CC_TL_WHY_READY, 0);
}

void cc_tl_joined(cc_tl *tl, const char *const *rooms, size_t n) {
    if (!tl || !tl->ops.enqueue) return;
    char **ids = NULL;
    size_t k = 0;
    bool oom = false;
    cc_mutex_lock(&tl->mu);
    size_t cnt = 0;
    for (tl_room *r = tl->rooms; r; r = r->next) cnt++;
    ids = cnt ? calloc(cnt, sizeof *ids) : NULL;
    for (tl_room *r = tl->rooms; r; r = r->next) {
        bool hit = !rooms;
        for (size_t i = 0; rooms && i < n && !hit; i++) hit = rooms[i] && strcmp(rooms[i], r->id) == 0;
        if (!hit || r->closed) continue;
        r->rejoin = true;
        if (ids && (ids[k] = dupz(r->id))) k++;
        else oom = true;
    }
    cc_mutex_unlock(&tl->mu);
    for (size_t i = 0; i < k; i++) {
        tl->ops.enqueue(tl->ops.ctx, CC_TL_CMD_CATCHUP, ids[i], CC_TL_WHY_JOINED, 0);
        free(ids[i]);
    }
    free(ids);
    /* 记不下房间清单：排一条全部打开会话的（已标 rejoin 的照样补，其余按已确认连续跳过） */
    if (oom) tl->ops.enqueue(tl->ops.ctx, CC_TL_CMD_CATCHUP, NULL, CC_TL_WHY_JOINED, 0);
}

void cc_tl_reset(cc_tl *tl) {
    if (!tl) return;
    cc_mutex_lock(&tl->mu);
    bool any = tl->rooms != NULL;
    while (tl->rooms) bury_locked(tl, tl->rooms);
    tl->sync_unsupported = false; /* 换账号或重新登录可能换了服务端：重新探测 */
    cc_mutex_unlock(&tl->mu);
    if (any && tl->ops.enqueue) tl->ops.enqueue(tl->ops.ctx, CC_TL_CMD_GC, NULL, 0, 0); /* 不在命令里释放：可能正被使用 */
}

static void gc(cc_tl *tl) {
    cc_mutex_lock(&tl->mu);
    tl_room *g = tl->grave;
    tl->grave = NULL;
    cc_mutex_unlock(&tl->mu);
    while (g) {
        tl_room *n = g->next;
        room_free(g);
        g = n;
    }
}

/* 房间仍打开且 epoch 未变 */
static bool alive(cc_tl *tl, tl_room *r, uint64_t epoch) {
    cc_mutex_lock(&tl->mu);
    bool ok = !r->closed && r->epoch == epoch;
    cc_mutex_unlock(&tl->mu);
    return ok;
}

static uint64_t ws_epoch(cc_tl *tl) {
    cc_mutex_lock(&tl->mu);
    uint64_t e = tl->ws_epoch;
    cc_mutex_unlock(&tl->mu);
    return e;
}

static bool synced_now(cc_tl *tl, const tl_room *r) { return r->synced_ever && r->sync_ws == ws_epoch(tl); }

/* ---------------------------------------------------------------- 快照与事件 */

static void mirror(cc_tl *tl, tl_room *r) {
    cc_tl_test_state m;
    memset(&m, 0, sizeof m);
    m.mode = r->mode;
    m.count = r->w.n;
    m.synced_seq = r->synced_seq;
    snprintf(m.cursor, sizeof m.cursor, "%s", r->cursor ? r->cursor : "");
    m.synced = r->synced_ever; /* 读取时再与当前连接 epoch 比较 */
    m.sync_ws = r->sync_ws;
    m.db_ok = r->db_cached;
    m.fails = r->fails;
    m.drop_n = r->drop_n;
    m.need_reconcile = r->need_reconcile;
    cc_mutex_lock(&tl->mu);
    r->mirror = m;
    cc_mutex_unlock(&tl->mu);
}

/* 先发布快照再抄 mirror：读到 mirror 新状态的一方随后读快照一定不旧（测试依赖这个顺序）。 */
static void publish_snap(cc_tl *tl, tl_room *r);
static void publish(cc_tl *tl, tl_room *r) {
    publish_snap(tl, r);
    mirror(tl, r);
}

static void publish_snap(cc_tl *tl, tl_room *r) {
    cc_snap_hub *h = tl->ops.hub ? tl->ops.hub(tl->ops.ctx) : NULL;
    if (!h) return;
    cc_snap_msg_in *in = r->w.n ? calloc(r->w.n, sizeof *in) : NULL;
    char **deco = r->w.n && tl->ops.decorate ? calloc(r->w.n, sizeof *deco) : NULL;
    if (r->w.n && (!in || (tl->ops.decorate && !deco))) {
        free(in);
        free(deco);
        return;
    }
    for (size_t i = 0; i < r->w.n; i++) {
        const tl_item *it = &r->w.v[i];
        if (deco && strncmp(it->id, CC_DB_LOCAL_PREFIX, 6) != 0) /* 本地待发行没有服务端 ID，不会有回应 */
            deco[i] = tl->ops.decorate(tl->ops.ctx, r->id, it->id, it->json);
        in[i].json = deco && deco[i] ? deco[i] : it->json;
        in[i].sort_us = it->sort;
        in[i].delivery = it->delivery;
        in[i].local_id = it->local_id;
        in[i].flags = it->flags | (r->anchor && strcmp(r->anchor, it->id) == 0 ? CC_TL_ANCHOR : 0);
    }
    cc_snap_timeline_meta meta;
    memset(&meta, 0, sizeof meta);
    meta.source = r->source;
    meta.flags = r->loading |
                 (r->source != CC_VIEW_SRC_SERVER || !synced_now(tl, r) || has_gap(&r->w) ? CC_VIEW_STALE : 0);
    meta.error = r->error;
    meta.validated_at_ms = r->validated_ms;
    meta.has_more_before = r->has_before;
    meta.has_more_after = r->has_after;
    meta.anchor_id = r->anchor;
    cc_timeline_view *v = NULL;
    if (cc_snap_timeline_build(r->id, in, r->w.n, &meta, &v) == 0) {
        uint64_t g = cc_snap_timeline_publish(h, v, r->base);
        if (g) r->base = g;
    }
    for (size_t i = 0; deco && i < r->w.n; i++) free(deco[i]);
    free(deco);
    free(in);
}

static void emit_room(cc_tl *tl, uint32_t kind, int32_t code, const tl_room *r) {
    if (tl->ops.emit) tl->ops.emit(tl->ops.ctx, kind, 0, code, dupz(r->id), NULL);
}

static void done(cc_tl *tl, cc_req req, const tl_room *r, size_t added, bool reset, bool gap, bool in_window) {
    if (!req || !tl->ops.emit) return;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, r->id);
    cj_w_key(&w, "generation");
    cj_w_uint(&w, r->base);
    cj_w_key(&w, "added");
    cj_w_uint(&w, added);
    cj_w_key(&w, "count");
    cj_w_uint(&w, r->w.n);
    cj_w_key(&w, "has_more_before");
    cj_w_bool(&w, r->has_before);
    cj_w_key(&w, "has_more_after");
    cj_w_bool(&w, r->has_after);
    cj_w_key(&w, "mode");
    cj_w_str(&w, r->mode == MODE_LATEST ? "latest" : "detached");
    cj_w_key(&w, "reset");
    cj_w_bool(&w, reset);
    cj_w_key(&w, "gap");
    cj_w_bool(&w, gap);
    if (in_window) {
        cj_w_key(&w, "in_window");
        cj_w_bool(&w, true);
    }
    cj_w_obj_end(&w);
    char *p = cj_w_finish(&w, NULL);
    if (p) tl->ops.emit(tl->ops.ctx, CC_EV_DONE, req, 0, NULL, p);
    else if (tl->ops.fail_local) tl->ops.fail_local(tl->ops.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
}

static void superseded(cc_tl *tl, cc_req req) {
    if (req && tl->ops.fail_local)
        tl->ops.fail_local(tl->ops.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已关闭或已被新的操作取代");
}

static int32_t err_code(const cc_api_result *res) {
    if (res->has_code && res->code != 0 && res->code >= INT32_MIN && res->code <= INT32_MAX) return (int32_t)res->code;
    if (res->net_err) return res->net_err;
    return res->status ? (int32_t)res->status : CC_ERR_PROTOCOL;
}

/* ---------------------------------------------------------------- 请求 */

/* since_id 的结果是否在锚点之后：服务端按 room_seq 取，两边都有序号时按序号，否则按 (created_at, id) */
static bool after_anchor(const tl_item *it, int64_t a_sort, const char *a_id, int64_t a_seq) {
    if (it->seq >= 0 && a_seq >= 0) return it->seq > a_seq;
    return cmp_key(it->sort, it->id, a_sort, a_id) > 0;
}

/* since_id 的锚点：有序号的行里序号最大的一条，都没有序号时取最新的已确认行 */
static const tl_item *since_anchor(const tl_rows *r) {
    const tl_item *best = NULL;
    for (size_t i = 0; i < r->n; i++)
        if (!is_local(&r->v[i]) && r->v[i].seq >= 0 && (!best || r->v[i].seq > best->seq)) best = &r->v[i];
    return best ? best : newest_confirmed(r);
}

/* 窗口里某条的序号（不在窗口或没有序号为 -1） */
static int64_t seq_of(const tl_rows *r, const char *id) {
    ptrdiff_t at = id ? rows_find(r, id) : -1;
    return at >= 0 ? r->v[at].seq : -1;
}

static void res_fail(cc_api_result *res, int fail, const char *msg) {
    res->fail = fail;
    snprintf(res->message, sizeof res->message, "%s", msg);
}

/* GET /rooms/{room}/messages[?key=val]&limit=。成功返回 0 并给出升序行与数组长度；失败 -1（res 留给调用方报告并释放）。 */
static int fetch_list(cc_tl *tl, const tl_room *r, const char *key, const char *val, int limit, cc_net_cancel *cancel,
                      tl_rows *out, size_t *raw, cc_api_result *res) {
    memset(out, 0, sizeof *out);
    *raw = 0;
    char path[CC_DB_ID_MAX + 32], lim[16];
    snprintf(path, sizeof path, "/rooms/%s/messages", r->id);
    snprintf(lim, sizeof lim, "%d", limit);
    cc_api_kv q[2] = { { "limit", lim }, { key, val } };
    cc_api_req rq;
    memset(&rq, 0, sizeof rq);
    rq.path = path;
    rq.query = q;
    rq.nquery = key ? 2 : 1;
    rq.cancel = cancel;
    if (tl->ops.call(tl->ops.ctx, &rq, res) != 0) return -1;
    if (!cj_is_arr(res->payload)) {
        res_fail(res, CC_FAIL_DECODING, "消息列表格式不对");
        return -1;
    }
    rows_from_arr(res->payload, r->id, out, raw);
    return 0;
}

typedef struct {
    tl_rows rows;
    bool overflow;
    int64_t seq;          /* 带序号补拉推进到的 through_seq（-1 = 没走序号） */
} catchup_out;

/* 从游标补拉到最新。返回 0（out->overflow 表示超页或积压过多，要重载最新页）或 -1（res 待报告并释放）。 */
static int catchup_fetch(cc_tl *tl, tl_room *r, uint64_t epoch, cc_net_cancel *cancel, catchup_out *out,
                         cc_api_result *res) {
    memset(out, 0, sizeof *out);
    out->seq = -1;
    if (!tl->sync_unsupported && r->synced_seq >= 0) {
        int64_t after = r->synced_seq;
        char path[CC_DB_ID_MAX + 40];
        snprintf(path, sizeof path, "/rooms/%s/messages/sync", r->id);
        bool fallback = false;
        for (int page = 0;; page++) {
            if (page >= g_pages) {
                out->overflow = true;
                break;
            }
            char as[24], lim[16];
            snprintf(as, sizeof as, "%lld", (long long)after);
            snprintf(lim, sizeof lim, "%d", g_sync_page);
            cc_api_kv q[2] = { { "after_seq", as }, { "limit", lim } };
            cc_api_req rq;
            memset(&rq, 0, sizeof rq);
            rq.path = path;
            rq.query = q;
            rq.nquery = 2;
            rq.cancel = cancel;
            int rc = tl->ops.call(tl->ops.ctx, &rq, res);
            if (rc != 0 && res->fail == CC_FAIL_NOT_FOUND && !res->has_code && page == 0 && alive(tl, r, epoch)) {
                /* 旧服务端没有 /messages/sync（017 之前）：本次登录内回落 since_id */
                cc_log(CC_LOG_INFO, "timeline", "messages/sync not available, falling back to since_id");
                cc_mutex_lock(&tl->mu);
                tl->sync_unsupported = true;
                cc_mutex_unlock(&tl->mu);
                cc_api_result_free(res);
                memset(res, 0, sizeof *res);
                fallback = true;
                break;
            }
            if (rc != 0) {
                rows_free(&out->rows);
                return -1;
            }
            const cj_val *p = res->payload;
            const cj_val *ts = cj_obj_get(p, "through_seq"), *ls = cj_obj_get(p, "latest_seq");
            const cj_val *msgs = cj_obj_get(p, "messages"), *hm = cj_obj_get(p, "has_more");
            if (!cj_is_obj(p) || !cj_is_int(ts) || !cj_is_arr(msgs)) {
                res_fail(res, CC_FAIL_DECODING, "补拉结果格式不对");
                rows_free(&out->rows);
                return -1;
            }
            int64_t through = cj_get_sint(ts), latest = cj_is_int(ls) ? cj_get_sint(ls) : through;
            if (page == 0 && latest - after > g_backlog) { /* 017 D4：积压过多不逐页追平 */
                out->overflow = true;
                cc_api_result_free(res);
                memset(res, 0, sizeof *res);
                break;
            }
            size_t n = cj_arr_size(msgs), dropped = 0;
            int64_t drop_min = -1; /* 解析不了的消息里最小的 room_seq（-1 = 一条也读不出序号） */
            bool drop_unknown = false;
            for (size_t i = 0; i < n; i++) {
                tl_item it;
                const cj_val *mv = cj_arr_get(msgs, i);
                if (item_from_val(mv, r->id, &it)) {
                    rows_upsert(&out->rows, &it, NULL);
                    continue;
                }
                const cj_val *sv = cj_is_obj(mv) ? cj_obj_get(mv, "room_seq") : NULL;
                int64_t sq = cj_is_int(sv) ? cj_get_sint(sv) : -1;
                dropped++;
                if (sq <= 0) drop_unknown = true;
                else if (drop_min < 0 || sq < drop_min) drop_min = sq;
            }
            if (dropped) {
                /* 017：不静默丢消息。序号只能推进到第一条解析不了的消息之前（读不出序号则一步不推进），
                 * 本轮按失败走退避；同一位置超过重试次数才放弃：照常越过并记 WARN（该条补不回来）。 */
                int64_t safe = r->synced_seq;
                if (!drop_unknown && drop_min - 1 > safe) safe = drop_min - 1;
                if (r->drop_n > 0 && r->drop_key == safe) r->drop_n++;
                else r->drop_n = 1, r->drop_key = safe;
                cc_log(CC_LOG_WARN, "timeline", "catch-up page has %zu undecodable message(s) room=%s seq=(%lld,%lld] attempt=%d",
                       dropped, r->id, (long long)after, (long long)through, r->drop_n);
                if (r->drop_n <= g_drop_retries) {
                    rows_free(&out->rows);
                    res_fail(res, CC_FAIL_DECODING, "补拉页含无法解析的消息");
                    return -1;
                }
                cc_log(CC_LOG_WARN, "timeline", "catch-up giving up undecodable message(s) room=%s from_seq=%lld", r->id,
                       (long long)safe + 1);
                r->drop_n = 0;
            }
            bool more = cj_is_bool(hm) ? cj_get_bool(hm) : through < latest;
            bool progressed = through > after;
            if (through > after) after = through;
            cc_api_result_free(res);
            memset(res, 0, sizeof *res);
            if (!more || !progressed) break;
            if (!alive(tl, r, epoch)) break;
        }
        if (!fallback) {
            if (!out->overflow) r->drop_n = 0; /* 走到头：这一段里没有（或已放弃）解析不了的消息 */
            out->seq = after;
            return 0;
        }
        rows_free(&out->rows);
        memset(&out->rows, 0, sizeof out->rows);
    }
    /* since_id：游标之后的行；满页且游标前进时续拉 */
    if (!r->cursor) {
        out->overflow = true; /* 没有锚点：直接拉最新页 */
        return 0;
    }
    char *cur = dupz(r->cursor);
    int64_t cur_sort = r->cursor_sort, cur_seq = seq_of(&r->w, r->cursor);
    if (!cur) {
        res_fail(res, CC_FAIL_UNKNOWN, "内存不足");
        return -1;
    }
    for (int page = 0;; page++) {
        if (page >= g_pages) {
            out->overflow = true;
            break;
        }
        tl_rows got;
        size_t raw = 0;
        if (fetch_list(tl, r, "since_id", cur, g_page, cancel, &got, &raw, res) != 0) {
            free(cur);
            rows_free(&out->rows);
            return -1;
        }
        cc_api_result_free(res);
        memset(res, 0, sizeof *res);
        for (size_t i = 0; i < got.n; i++) {
            tl_item *it = &got.v[i];
            if (!after_anchor(it, cur_sort, cur, cur_seq)) continue; /* 服务端退回最新页等情况下不往回 */
            rows_upsert(&out->rows, it, NULL);
        }
        rows_free(&got);
        const tl_item *nw = since_anchor(&out->rows);
        bool advanced = nw && after_anchor(nw, cur_sort, cur, cur_seq);
        if (advanced) {
            char *n2 = dupz(nw->id);
            if (n2) {
                free(cur);
                cur = n2;
                cur_sort = nw->sort;
                cur_seq = nw->seq;
            } else {
                advanced = false;
            }
        }
        if (raw < (size_t)g_page || !advanced) break;
        if (!alive(tl, r, epoch)) break;
    }
    free(cur);
    return 0;
}

/* ---------------------------------------------------------------- 本地数据 */

static struct cc_db *cur_db(cc_tl *tl) { return tl->ops.db ? tl->ops.db(tl->ops.ctx) : NULL; }

/* 发送管线内存里的待发行（T082）并入窗口：同 ID 覆盖（内存里的状态比 db 新） */
static void mem_pending_one(void *u, const char *local_id, int delivery, int64_t sort_us, const char *json) {
    tl_room *r = (tl_room *)u;
    tl_item it;
    if (!local_id || strncmp(local_id, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX)) != 0) return;
    if (!item_from_json(json, r->id, &it)) return;
    set_str(&it.id, local_id);
    free(it.local_id);
    it.local_id = dupz(local_id);
    if (sort_us > 0) it.sort = sort_us;
    it.delivery = delivery;
    it.seq = -1;
    if (it.id) rows_upsert(&r->w, &it, NULL);
    else item_free(&it);
}

static void merge_mem_pending(cc_tl *tl, tl_room *r) {
    if (tl->ops.pending) tl->ops.pending(tl->ops.ctx, r->id, mem_pending_one, r);
}

/* 缓存：最新 limit 条（含待发行） */
static void load_cache(cc_tl *tl, tl_room *r, int limit) {
    struct cc_db *db = cur_db(tl);
    r->db_cached = false;
    r->db_more = false;
    cc_db_msg *rows = NULL;
    size_t n = 0;
    cc_db_room_info info;
    memset(&info, 0, sizeof info);
    size_t want = limit > 0 ? (size_t)limit : (size_t)g_page;
    if (!db || cc_db_msgs_latest(db, r->id, want, &rows, &n, &info) != 0) {
        merge_mem_pending(tl, r); /* 没有账号数据（或 relay_only 不落盘）时待发行只在内存里 */
        return;
    }
    for (size_t i = 0; i < n; i++) {
        tl_item it;
        if (!item_from_json(rows[i].json, NULL, &it)) continue;
        /* 键与排序键以 db 为准（待发行的 ID 是 local-…） */
        set_str(&it.id, rows[i].id);
        it.sort = rows[i].sort_us;
        it.delivery = rows[i].state;
        if (rows[i].local_id) it.local_id = dupz(rows[i].local_id);
        if (it.id) rows_upsert(&r->w, &it, NULL);
        else item_free(&it);
    }
    cc_db_msgs_free(rows, n);
    merge_mem_pending(tl, r);
    r->db_cached = info.cached;
    r->db_more = info.has_more;
    size_t cut = rows_cut(&r->w, r->cutoff);
    r->has_before = !cut && (info.has_more || info.confirmed + info.pending > n);
    const tl_item *nw = newest_confirmed(&r->w);
    if (nw) {
        set_str(&r->cursor, nw->id);
        r->cursor_sort = nw->sort;
    }
    int64_t s = max_seq(&r->w);
    if (s > r->synced_seq) r->synced_seq = s;
    if (r->w.n) r->source = CC_VIEW_SRC_CACHE;
}

/* 已确认行的 JSON 指针数组（借用） */
static const char **confirmed_jsons(const tl_rows *rows, size_t *n) {
    *n = 0;
    const char **v = rows->n ? malloc(rows->n * sizeof *v) : NULL;
    if (!v) return NULL;
    for (size_t i = 0; i < rows->n; i++)
        if (!is_local(&rows->v[i])) v[(*n)++] = rows->v[i].json;
    return v;
}

static void db_replace(cc_tl *tl, tl_room *r, const tl_rows *rows, bool has_more) {
    struct cc_db *db = cur_db(tl);
    if (!db) return;
    size_t n = 0;
    const char **v = confirmed_jsons(rows, &n);
    if (rows->n && !v) return;
    int rc = cc_db_msgs_replace(db, r->id, v, n, has_more, (int64_t)cc_now_ms());
    free(v);
    if (rc != 0) cc_log(CC_LOG_WARN, "timeline", "cache replace failed rc=%d", rc);
    else {
        r->db_cached = n > 0;
        r->db_more = has_more;
    }
}

static void db_apply(cc_tl *tl, tl_room *r, const tl_rows *rows, const char *const *dels, size_t nd, int has_more) {
    if (!r->db_cached) return;
    struct cc_db *db = cur_db(tl);
    if (!db) return;
    size_t n = 0;
    const char **v = confirmed_jsons(rows, &n);
    if (rows->n && !v) return;
    if (n || nd) {
        int rc = cc_db_msgs_apply(db, r->id, v, n, dels, nd, has_more);
        if (rc != 0) cc_log(CC_LOG_WARN, "timeline", "cache apply failed rc=%d", rc);
        else if (has_more >= 0) r->db_more = has_more != 0;
    }
    free(v);
}

/* 待发行（打开或接回最新时从 db 补进窗口） */
static void merge_pending(cc_tl *tl, tl_room *r) {
    struct cc_db *db = cur_db(tl);
    cc_db_msg *rows = NULL;
    size_t n = 0;
    if (!db || cc_db_msgs_latest(db, r->id, (size_t)g_page, &rows, &n, NULL) != 0) {
        merge_mem_pending(tl, r);
        return;
    }
    for (size_t i = 0; i < n; i++) {
        if (rows[i].state == CC_DB_SENT) continue;
        tl_item it;
        if (!item_from_json(rows[i].json, NULL, &it)) continue;
        set_str(&it.id, rows[i].id);
        it.sort = rows[i].sort_us;
        it.delivery = rows[i].state;
        if (rows[i].local_id) it.local_id = dupz(rows[i].local_id);
        if (it.id) rows_upsert(&r->w, &it, NULL);
        else item_free(&it);
    }
    cc_db_msgs_free(rows, n);
    merge_mem_pending(tl, r);
}

/* ---------------------------------------------------------------- 窗口操作 */

static void trim_oldest(tl_room *r) {
    while (r->w.n > (size_t)g_window) {
        size_t i = 0;
        while (i < r->w.n && is_local(&r->w.v[i])) i++;
        if (i == r->w.n) break;
        rows_remove_at(&r->w, i);
        r->has_before = true;
    }
}

static void trim_newest(tl_room *r) {
    while (r->w.n > (size_t)g_window) {
        rows_remove_at(&r->w, r->w.n - 1);
        r->mode = MODE_DETACHED;
        r->has_after = true;
    }
}

static void mark_synced(cc_tl *tl, tl_room *r, uint64_t wsep, int64_t seq_hint) {
    const tl_item *nw = newest_confirmed(&r->w);
    if (nw && (!r->cursor || cmp_key(nw->sort, nw->id, r->cursor_sort, r->cursor) > 0)) {
        set_str(&r->cursor, nw->id);
        r->cursor_sort = nw->sort;
    }
    int64_t s = max_seq(&r->w);
    if (seq_hint > s) s = seq_hint;
    if (s > r->synced_seq) r->synced_seq = s;
    r->synced_ever = true;
    r->sync_ws = wsep;
    r->source = CC_VIEW_SRC_SERVER;
    r->validated_ms = (int64_t)cc_now_ms();
    r->error = 0;
    r->fails = 0;
    r->retry_at = 0;
    clear_gaps(&r->w);
    (void)tl;
}

/* 只保留待发行，换成最新一页（超页、积压过多、跳转后接回） */
static void reload_with(cc_tl *tl, tl_room *r, tl_rows *page, bool full, uint64_t wsep) {
    /* 由待发行合并来的服务端行：换页前把 local_id 接到新页的同 ID 行上（实时推送与普通补拉合并都保留它，
     * 界面靠它把发送中的气泡与确认后的行对上） */
    for (size_t i = 0; i < page->n; i++) {
        tl_item *it = &page->v[i];
        if (it->local_id) continue;
        ptrdiff_t at = rows_find(&r->w, it->id);
        if (at < 0 || is_local(&r->w.v[at]) || !r->w.v[at].local_id) continue;
        it->local_id = r->w.v[at].local_id;
        r->w.v[at].local_id = NULL;
    }
    for (size_t i = 0; i < r->w.n;) {
        if (is_local(&r->w.v[i])) i++;
        else rows_remove_at(&r->w, i);
    }
    for (size_t i = 0; i < page->n; i++) rows_upsert(&r->w, &page->v[i], NULL);
    page->n = 0;
    rows_cut(&r->w, r->cutoff);
    r->mode = MODE_LATEST;
    r->has_before = full;
    r->has_after = false;
    free(r->cursor);
    r->cursor = NULL;
    mark_synced(tl, r, wsep, -1);
    db_replace(tl, r, &r->w, full); /* 只写已确认行 */
}

/* 拉最新页并按超页规则整体换掉（补拉超页时用）。返回 0 或 -1（res 待报告）。 */
static int reload_latest(cc_tl *tl, tl_room *r, uint64_t epoch, uint64_t wsep, cc_net_cancel *cancel,
                         cc_api_result *res) {
    tl_rows page;
    size_t raw = 0;
    if (fetch_list(tl, r, NULL, NULL, g_page, cancel, &page, &raw, res) != 0) return -1;
    cc_api_result_free(res);
    memset(res, 0, sizeof *res);
    if (!alive(tl, r, epoch)) {
        rows_free(&page);
        return 1;
    }
    rows_cut(&page, r->cutoff);
    reload_with(tl, r, &page, raw >= (size_t)g_page, wsep);
    rows_free(&page);
    free(r->anchor);
    r->anchor = NULL;
    return 0; /* RESET 由调用方在发布之后推 */
}

static bool rec_retryable(const cc_api_result *r);

static void fail_req(cc_tl *tl, cc_req req, tl_room *r, cc_api_result *res, uint32_t clear_flag) {
    r->loading &= ~clear_flag;
    r->error = err_code(res);
    publish(tl, r);
    if (req && tl->ops.fail) tl->ops.fail(tl->ops.ctx, req, res);
    cc_api_result_free(res);
}

/* 补拉失败：退避计数，并请核心到点排一次重试 */
static void note_catchup_fail(cc_tl *tl, tl_room *r) {
    r->fails++;
    size_t k = (size_t)(r->fails - 1);
    if (k >= sizeof k_backoff_ms / sizeof k_backoff_ms[0]) k = sizeof k_backoff_ms / sizeof k_backoff_ms[0] - 1;
    r->retry_at = cc_now_ms() + k_backoff_ms[k];
    if (tl->ops.schedule) tl->ops.schedule(tl->ops.ctx, r->retry_at);
}

/* 补拉结果并入（LATEST）：清缺口、推进游标、写 db。返回新增条数。 */
static size_t apply_catchup(cc_tl *tl, tl_room *r, catchup_out *co, uint64_t wsep) {
    rows_cut(&co->rows, r->cutoff);
    size_t added = 0;
    tl_rows copy;
    memset(&copy, 0, sizeof copy);
    /* db 用一份副本（并入窗口会拿走行） */
    for (size_t i = 0; i < co->rows.n; i++) {
        tl_item c = co->rows.v[i];
        c.id = dupz(c.id);
        c.json = dupz(c.json);
        c.local_id = dupz(c.local_id);
        if (c.id && c.json) rows_push(&copy, &c);
        else item_free(&c);
    }
    for (size_t i = 0; i < co->rows.n; i++) rows_upsert(&r->w, &co->rows.v[i], &added);
    co->rows.n = 0;
    mark_synced(tl, r, wsep, co->seq);
    db_apply(tl, r, &copy, NULL, 0, -1);
    rows_free(&copy);
    trim_oldest(r);
    return added;
}

/* ---------------------------------------------------------------- 打开 / 回到最新 */

static void run_open(cc_tl *tl, tl_room *r, cc_req req, uint64_t epoch, cc_net_cancel *cancel) {
    uint64_t wsep = ws_epoch(tl);
    int open_n = open_page_size(tl->ops.unread ? tl->ops.unread(tl->ops.ctx, r->id) : 0);
    bool was_detached = r->loaded && r->mode == MODE_DETACHED;
    if (!r->loaded || was_detached) {
        rows_free(&r->w);
        r->mode = MODE_LATEST;
        r->has_before = r->has_after = false;
        free(r->anchor);
        r->anchor = NULL;
        free(r->cursor);
        r->cursor = NULL;
        r->synced_seq = -1;
        r->synced_ever = false;
        r->source = CC_VIEW_SRC_NONE;
        r->cutoff = tl->ops.cutoff ? tl->ops.cutoff(tl->ops.ctx, r->id) : 0;
        load_cache(tl, r, open_n);
        r->loaded = true;
    }
    r->loading |= CC_VIEW_LOADING;
    publish(tl, r);
    if (was_detached) emit_room(tl, CC_EV_TIMELINE_RESET, CC_TL_RESET_LATEST, r); /* 先发布再推 */

    tl_rows page;
    size_t raw = 0;
    cc_api_result res;
    memset(&res, 0, sizeof res);
    int rc = fetch_list(tl, r, NULL, NULL, open_n, cancel, &page, &raw, &res);
    if (!alive(tl, r, epoch)) {
        rows_free(&page);
        cc_api_result_free(&res);
        superseded(tl, req);
        return;
    }
    if (rc != 0) {
        /* 首次打开遇到可重试网络失败 / 超时时，自动按退避排一次补拉重试，
         * 避免窗口在已有本地旧缓存时静默卡在旧消息上，直到用户切走再切回。 */
        if (rec_retryable(&res) && res.fail != CC_FAIL_CANCELLED) note_catchup_fail(tl, r);
        fail_req(tl, req, r, &res, CC_VIEW_LOADING);
        return;
    }
    cc_api_result_free(&res);
    memset(&res, 0, sizeof res);
    bool full = raw >= (size_t)open_n;
    rows_cut(&page, r->cutoff);

    bool contiguous = !r->cursor || !full || rows_find(&page, r->cursor) >= 0 ||
                      (page.n && cmp_key(page.v[0].sort, page.v[0].id, r->cursor_sort, r->cursor) <= 0);
    bool reset = false, gap = false;
    size_t added = 0;
    catchup_out co;
    memset(&co, 0, sizeof co);
    co.seq = -1;
    if (!contiguous) {
        int crc = catchup_fetch(tl, r, epoch, cancel, &co, &res);
        if (!alive(tl, r, epoch)) {
            rows_free(&page);
            rows_free(&co.rows);
            cc_api_result_free(&res);
            superseded(tl, req);
            return;
        }
        if (crc != 0) { /* 补拉失败：最新页照样显示，标缺口；游标留在缓存处；到点自动重试 */
            r->error = err_code(&res);
            note_catchup_fail(tl, r);
            cc_api_result_free(&res);
            memset(&res, 0, sizeof res);
            size_t first = page.n ? 0 : (size_t)-1;
            char *gap_id = first == 0 ? dupz(page.v[0].id) : NULL;
            for (size_t i = 0; i < page.n; i++) rows_upsert(&r->w, &page.v[i], &added);
            page.n = 0;
            if (gap_id) {
                ptrdiff_t at = rows_find(&r->w, gap_id);
                if (at > 0) r->w.v[at].flags |= CC_TL_GAP_BEFORE;
                gap = at > 0;
            }
            free(gap_id);
            r->source = CC_VIEW_SRC_SERVER;
            r->loading &= ~(uint32_t)CC_VIEW_LOADING;
            trim_oldest(r);
            publish(tl, r);
            rows_free(&page);
            done(tl, req, r, added, false, gap, false);
            return;
        }
        if (co.overflow) {
            reload_with(tl, r, &page, full, wsep);
            rows_free(&page);
            rows_free(&co.rows);
            free(r->anchor);
            r->anchor = NULL;
            r->loading &= ~(uint32_t)CC_VIEW_LOADING;
            publish(tl, r);
            emit_room(tl, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD, r);
            done(tl, req, r, 0, true, false, false);
            return;
        }
        rows_cut(&co.rows, r->cutoff);
    }
    if (!page.n && !co.rows.n) { /* 服务端对本人没有可见消息 */
        int relay = tl->ops.relay_only ? tl->ops.relay_only(tl->ops.ctx) : -1;
        size_t removed = 0;
        if (relay == 0) { /* 仅确认非 relay_only 时才清空（未知 -1 或 relay_only=1 时不动窗口与缓存，避免设置未拉到误清） */
            for (size_t i = 0; i < r->w.n;) {
                if (is_local(&r->w.v[i])) {
                    i++;
                } else {
                    rows_remove_at(&r->w, i);
                    removed++;
                }
            }
            free(r->cursor);
            r->cursor = NULL;
            free(r->anchor);
            r->anchor = NULL;
            r->has_before = false;
            db_replace(tl, r, &r->w, false);
        }
        mark_synced(tl, r, wsep, -1);
        rows_free(&page);
        r->loading &= ~(uint32_t)CC_VIEW_LOADING;
        publish(tl, r);
        if (removed) emit_room(tl, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD, r);
        done(tl, req, r, 0, removed > 0, false, false);
        return;
    }
    /* 连续：对账（页时间范围内本地多出的已确认行删除；页不满时下界放开；空页不对账）并合并 */
    const char **gone = NULL;
    size_t ngone = 0;
    if (page.n) {
        int64_t lo_s = full ? page.v[0].sort : INT64_MIN;
        const char *lo_id = full ? page.v[0].id : "";
        const tl_item *hi = &page.v[page.n - 1];
        gone = r->w.n ? malloc(r->w.n * sizeof *gone) : NULL;
        for (size_t i = 0; i < r->w.n;) {
            tl_item *it = &r->w.v[i];
            bool in_range = !is_local(it) && cmp_key(it->sort, it->id, lo_s, lo_id) >= 0 &&
                            cmp_key(it->sort, it->id, hi->sort, hi->id) <= 0;
            if (in_range && rows_find(&page, it->id) < 0 && rows_find(&co.rows, it->id) < 0) {
                if (gone) {
                    gone[ngone++] = it->id;
                    it->id = NULL; /* 借给 gone，稍后释放 */
                }
                rows_remove_at(&r->w, i);
            } else {
                i++;
            }
        }
    }
    bool had_cache = r->db_cached;
    tl_rows all; /* 写 db 的副本：补拉结果 + 最新页 */
    memset(&all, 0, sizeof all);
    for (int pass = 0; pass < 2; pass++) {
        tl_rows *src = pass == 0 ? &co.rows : &page;
        for (size_t i = 0; i < src->n; i++) {
            tl_item c = src->v[i];
            c.id = dupz(c.id);
            c.json = dupz(c.json);
            c.local_id = dupz(c.local_id);
            if (c.id && c.json) rows_upsert(&all, &c, NULL);
            else item_free(&c);
        }
    }
    const tl_item *old_oldest = oldest_confirmed(&r->w);
    int64_t oo_s = old_oldest ? old_oldest->sort : INT64_MAX;
    char *oo_id = old_oldest ? dupz(old_oldest->id) : NULL;
    for (size_t i = 0; i < co.rows.n; i++) rows_upsert(&r->w, &co.rows.v[i], &added);
    co.rows.n = 0;
    for (size_t i = 0; i < page.n; i++) rows_upsert(&r->w, &page.v[i], &added);
    const tl_item *now_oldest = oldest_confirmed(&r->w);
    /* 最旧一条来自服务端页时以“满页”判断还有更早；否则沿用缓存的判断 */
    if (!now_oldest || !oo_id || cmp_key(now_oldest->sort, now_oldest->id, oo_s, oo_id) < 0 || !full)
        r->has_before = full && now_oldest != NULL;
    free(oo_id);
    page.n = 0;
    mark_synced(tl, r, wsep, co.seq);
    if (!had_cache || !full) db_replace(tl, r, &all, full);
    else db_apply(tl, r, &all, gone, ngone, -1);
    rows_free(&all);
    for (size_t i = 0; i < ngone; i++) free((char *)gone[i]);
    free(gone);
    rows_free(&page);
    rows_free(&co.rows);
    r->loading &= ~(uint32_t)CC_VIEW_LOADING;
    trim_oldest(r);
    publish(tl, r);
    done(tl, req, r, added, reset, gap, false);
}

/* ---------------------------------------------------------------- 翻页 */

static void clear_slot(cc_tl *tl, tl_room *r, cc_req req, bool older) {
    cc_mutex_lock(&tl->mu);
    cc_req *slot = older ? &r->older_req : &r->newer_req;
    if (*slot == req) *slot = 0;
    cc_mutex_unlock(&tl->mu);
}

static void run_older(cc_tl *tl, tl_room *r, cc_req req, uint64_t epoch, cc_net_cancel *cancel) {
    const tl_item *oc = oldest_confirmed(&r->w);
    if (!r->loaded || !r->has_before || !oc) {
        if (r->loaded && !oc && r->has_before) {
            r->has_before = false;
            publish(tl, r);
        }
        done(tl, req, r, 0, false, false, false);
        return;
    }
    char *anchor_id = dupz(oc->id);
    int64_t anchor_sort = oc->sort;
    if (!anchor_id) {
        if (tl->ops.fail_local) tl->ops.fail_local(tl->ops.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    r->loading |= CC_VIEW_LOADING_OLDER;
    publish(tl, r);
    size_t added = 0;
    /* 锚点在 db 里时窗口与 db 缓存相连：先读本地，服务端结果也写回。跳转并入（重叠）带进来的更早行不在 db：
     * 这时从 db 读会跳过中间一段，写进去会在缓存里留空洞（重开后翻页丢消息），两样都不做 */
    bool anchor_in_db = false;
    if (r->mode == MODE_LATEST && r->db_cached) {
        struct cc_db *db = cur_db(tl);
        cc_db_msg m;
        if (db && cc_db_msg_get(db, r->id, anchor_id, &m) == 0) {
            cc_db_msg_clear(&m);
            anchor_in_db = true;
        }
    }
    if (anchor_in_db) {
        struct cc_db *db = cur_db(tl);
        cc_db_msg *rows = NULL;
        size_t n = 0;
        if (db && cc_db_msgs_before(db, r->id, anchor_sort, anchor_id, (size_t)g_older_page, &rows, &n) == 0 && n) {
            size_t got = 0;
            for (size_t i = 0; i < n; i++) {
                if (rows[i].state != CC_DB_SENT) continue;
                tl_item it;
                if (!item_from_json(rows[i].json, NULL, &it)) continue;
                set_str(&it.id, rows[i].id);
                it.sort = rows[i].sort_us;
                if (rows[i].local_id) it.local_id = dupz(rows[i].local_id);
                if (it.id && it.sort > r->cutoff) {
                    got++;
                    rows_upsert(&r->w, &it, &added);
                } else {
                    item_free(&it);
                }
            }
            cc_db_msgs_free(rows, n);
            if (got) {
                r->has_before = n >= (size_t)g_older_page || r->db_more;
                free(anchor_id);
                r->loading &= ~(uint32_t)CC_VIEW_LOADING_OLDER;
                trim_newest(r);
                publish(tl, r);
                done(tl, req, r, added, false, false, false);
                return;
            }
        } else if (rows) {
            cc_db_msgs_free(rows, n);
        }
    }
    tl_rows got;
    size_t raw = 0;
    cc_api_result res;
    memset(&res, 0, sizeof res);
    int rc = fetch_list(tl, r, "before_id", anchor_id, g_older_page, cancel, &got, &raw, &res);
    if (!alive(tl, r, epoch)) {
        free(anchor_id);
        rows_free(&got);
        cc_api_result_free(&res);
        superseded(tl, req);
        return;
    }
    if (rc != 0) {
        free(anchor_id);
        fail_req(tl, req, r, &res, CC_VIEW_LOADING_OLDER);
        return;
    }
    cc_api_result_free(&res);
    /* 只要严格早于锚点、晚于截断点的（服务端不认识锚点时会退回最新页） */
    tl_rows keep;
    memset(&keep, 0, sizeof keep);
    for (size_t i = 0; i < got.n; i++) {
        tl_item *it = &got.v[i];
        if (cmp_key(it->sort, it->id, anchor_sort, anchor_id) < 0 && it->sort > r->cutoff) rows_push(&keep, it);
    }
    rows_free(&got);
    free(anchor_id);
    bool contiguous_db = r->mode == MODE_LATEST && anchor_in_db;
    tl_rows copy;
    memset(&copy, 0, sizeof copy);
    for (size_t i = 0; i < keep.n; i++) {
        tl_item c = keep.v[i];
        c.id = dupz(c.id);
        c.json = dupz(c.json);
        c.local_id = NULL;
        if (c.id && c.json) rows_push(&copy, &c);
        else item_free(&c);
    }
    for (size_t i = 0; i < keep.n; i++) rows_upsert(&r->w, &keep.v[i], &added);
    keep.n = 0;
    rows_free(&keep);
    r->has_before = added > 0 && raw >= (size_t)g_older_page;
    if (contiguous_db) db_apply(tl, r, &copy, NULL, 0, r->has_before ? 1 : 0);
    rows_free(&copy);
    r->error = 0;
    r->loading &= ~(uint32_t)CC_VIEW_LOADING_OLDER;
    trim_newest(r);
    publish(tl, r);
    done(tl, req, r, added, false, false, false);
}

/* DETACHED 窗口接回最新（窗口最新一条就是服务端当前最新） */
static void attach_latest(cc_tl *tl, tl_room *r, uint64_t wsep) {
    r->mode = MODE_LATEST;
    r->has_after = false;
    mark_synced(tl, r, wsep, -1);
    merge_pending(tl, r);
    db_replace(tl, r, &r->w, r->has_before);
}

static void run_newer(cc_tl *tl, tl_room *r, cc_req req, uint64_t epoch, cc_net_cancel *cancel) {
    const tl_item *nc = newest_confirmed(&r->w);
    if (!r->loaded || !r->has_after || !nc) {
        done(tl, req, r, 0, false, false, false);
        return;
    }
    uint64_t wsep = ws_epoch(tl);
    nc = since_anchor(&r->w); /* 服务端 since_id 按 room_seq：锚点取序号最大的一条 */
    char *anchor_id = dupz(nc->id);
    int64_t anchor_sort = nc->sort, anchor_seq = nc->seq;
    if (!anchor_id) {
        if (tl->ops.fail_local) tl->ops.fail_local(tl->ops.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, "内存不足");
        return;
    }
    r->loading |= CC_VIEW_LOADING_NEWER;
    publish(tl, r);
    tl_rows got;
    size_t raw = 0;
    cc_api_result res;
    memset(&res, 0, sizeof res);
    int rc = fetch_list(tl, r, "since_id", anchor_id, g_page, cancel, &got, &raw, &res);
    if (!alive(tl, r, epoch)) {
        free(anchor_id);
        rows_free(&got);
        cc_api_result_free(&res);
        superseded(tl, req);
        return;
    }
    if (rc != 0) {
        free(anchor_id);
        fail_req(tl, req, r, &res, CC_VIEW_LOADING_NEWER);
        return;
    }
    cc_api_result_free(&res);
    size_t added = 0;
    for (size_t i = 0; i < got.n; i++) {
        tl_item *it = &got.v[i];
        if (after_anchor(it, anchor_sort, anchor_id, anchor_seq) && it->sort > r->cutoff) rows_upsert(&r->w, it, &added);
    }
    rows_free(&got);
    free(anchor_id);
    r->error = 0;
    r->loading &= ~(uint32_t)CC_VIEW_LOADING_NEWER;
    if (raw < (size_t)g_page) attach_latest(tl, r, wsep);
    trim_oldest(r);
    publish(tl, r);
    done(tl, req, r, added, false, false, false);
}

/* ---------------------------------------------------------------- 跳转 */

static void run_around(cc_tl *tl, tl_room *r, cc_req req, uint64_t epoch, const char *target, cc_net_cancel *cancel) {
    if (!target || !*target || strlen(target) > CC_DB_ID_MAX) {
        if (tl->ops.fail_local) tl->ops.fail_local(tl->ops.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "消息 ID 无效");
        return;
    }
    ptrdiff_t at = rows_find(&r->w, target);
    if (r->loaded && at >= 0) {
        set_str(&r->anchor, target);
        publish(tl, r);
        done(tl, req, r, 0, false, false, true);
        return;
    }
    uint64_t wsep = ws_epoch(tl);
    r->loading |= CC_VIEW_LOADING;
    if (r->loaded) publish(tl, r);
    tl_rows got;
    size_t raw = 0;
    cc_api_result res;
    memset(&res, 0, sizeof res);
    int rc = fetch_list(tl, r, "around_id", target, g_page, cancel, &got, &raw, &res);
    if (!alive(tl, r, epoch)) {
        rows_free(&got);
        cc_api_result_free(&res);
        superseded(tl, req);
        return;
    }
    if (rc != 0) {
        fail_req(tl, req, r, &res, CC_VIEW_LOADING);
        return;
    }
    cc_api_result_free(&res);
    ptrdiff_t ti = rows_find(&got, target);
    if (ti < 0) { /* 服务端忽略了 around_id（旧服务端）：当作不支持定位 */
        rows_free(&got);
        r->loading &= ~(uint32_t)CC_VIEW_LOADING;
        if (r->loaded) publish(tl, r);
        if (tl->ops.fail_local)
            tl->ops.fail_local(tl->ops.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, "定位结果里没有目标消息");
        return;
    }
    size_t older = (size_t)ti, newer = got.n - (size_t)ti - 1;
    size_t older_limit = (size_t)g_page / 2 ? (size_t)g_page / 2 : 1;
    size_t newer_limit = (size_t)g_page > older_limit + 1 ? (size_t)g_page - older_limit - 1 : 1;
    bool more_before = older >= older_limit, more_after = newer >= newer_limit;
    rows_cut(&got, r->cutoff);
    bool overlap = false;
    if (r->loaded && r->mode == MODE_LATEST)
        for (size_t i = 0; i < got.n && !overlap; i++) overlap = rows_find(&r->w, got.v[i].id) >= 0;
    size_t added = 0;
    bool reset = false;
    if (overlap) { /* 与当前窗口重叠：并入，仍贴着最新 */
        const tl_item *oo = oldest_confirmed(&r->w);
        int64_t oo_s = oo ? oo->sort : INT64_MAX;
        char *oo_id = oo ? dupz(oo->id) : NULL;
        for (size_t i = 0; i < got.n; i++) rows_upsert(&r->w, &got.v[i], &added);
        got.n = 0;
        const tl_item *no = oldest_confirmed(&r->w);
        if (no && oo_id && cmp_key(no->sort, no->id, oo_s, oo_id) < 0) r->has_before = more_before;
        free(oo_id);
        trim_newest(r);
    } else {
        rows_free(&r->w);
        for (size_t i = 0; i < got.n; i++) rows_upsert(&r->w, &got.v[i], &added);
        got.n = 0;
        r->mode = MODE_DETACHED;
        r->has_before = more_before;
        r->has_after = more_after;
        r->source = CC_VIEW_SRC_SERVER;
        r->validated_ms = (int64_t)cc_now_ms();
        r->loaded = true;
        if (!more_after) attach_latest(tl, r, wsep);
        reset = true;
    }
    rows_free(&got);
    set_str(&r->anchor, target);
    r->error = 0;
    r->loading &= ~(uint32_t)CC_VIEW_LOADING;
    publish(tl, r);
    if (reset) emit_room(tl, CC_EV_TIMELINE_RESET, CC_TL_RESET_JUMP, r); /* 先发布再推 */
    done(tl, req, r, added, reset, false, false);
}

/* ---------------------------------------------------------------- 补拉 */

static void run_catchup_room(cc_tl *tl, tl_room *r, int why, cc_net_cancel *cancel) {
    cc_mutex_lock(&tl->mu);
    uint64_t epoch = r->epoch;
    if (why == CC_TL_WHY_GAP) r->catchup_queued = false;
    bool rejoin = r->rejoin;
    r->rejoin = false;
    cc_mutex_unlock(&tl->mu);
    if (!r->loaded || r->mode != MODE_LATEST) return; /* 跳转窗口：回到最新时再补 */
    uint64_t wsep = ws_epoch(tl);
    /* 已确认连续；join 刚生效的照样补（确认可能早于 join 生效） */
    if (!rejoin && r->synced_ever && r->sync_ws == wsep && !has_gap(&r->w)) return;
    if ((why == CC_TL_WHY_GAP || why == CC_TL_WHY_RETRY) && cc_now_ms() < r->retry_at) {
        /* 退避期内：重新排本房间的到点时刻。定时器只记最早的一个，别的房间到点触发后会清掉它，
         * 不重排的话本房间就再没人叫醒（多个房间先后补拉失败时） */
        if (tl->ops.schedule) tl->ops.schedule(tl->ops.ctx, r->retry_at);
        return;
    }
    r->loading |= CC_VIEW_LOADING;
    publish(tl, r);
    catchup_out co;
    cc_api_result res;
    memset(&res, 0, sizeof res);
    int rc = 0;
    memset(&co, 0, sizeof co);
    co.seq = -1;
    if (!r->cursor && r->synced_seq < 0) co.overflow = true; /* 没有任何锚点：直接换成最新页 */
    else rc = catchup_fetch(tl, r, epoch, cancel, &co, &res);
    if (!alive(tl, r, epoch)) {
        rows_free(&co.rows);
        cc_api_result_free(&res);
        return;
    }
    if (rc == 0 && co.overflow) {
        rows_free(&co.rows);
        rc = reload_latest(tl, r, epoch, wsep, cancel, &res);
        if (rc > 0) return;
        if (rc == 0) {
            r->loading &= ~(uint32_t)CC_VIEW_LOADING;
            publish(tl, r);
            emit_room(tl, CC_EV_TIMELINE_RESET, CC_TL_RESET_RELOAD, r); /* 先发布再推 */
            return;
        }
    }
    if (rc != 0) {
        note_catchup_fail(tl, r);
        cc_log(CC_LOG_WARN, "timeline", "catch-up failed fail=%d status=%ld", res.fail, res.status);
        fail_req(tl, 0, r, &res, CC_VIEW_LOADING);
        return;
    }
    const tl_item *before = newest_confirmed(&r->w);
    int64_t b_s = before ? before->sort : INT64_MIN;
    char *b_id = before ? dupz(before->id) : NULL;
    size_t added = apply_catchup(tl, r, &co, wsep);
    rows_free(&co.rows);
    const tl_item *after = newest_confirmed(&r->w);
    bool newer = after && (!b_id || cmp_key(after->sort, after->id, b_s, b_id) > 0);
    free(b_id);
    r->loading &= ~(uint32_t)CC_VIEW_LOADING;
    publish(tl, r);
    if (added && newer) emit_room(tl, CC_EV_TIMELINE_INCOMING, (int32_t)added, r);
}

static void run_catchup(cc_tl *tl, const char *room, int why, cc_net_cancel *cancel) {
    /* 打开的房间快照（指针在本命令内有效：只在 cc_tl_run 的入口与出口回收） */
    tl_room *list[CC_SNAP_TIMELINES * 2];
    size_t n = 0;
    cc_mutex_lock(&tl->mu);
    for (tl_room *r = tl->rooms; r && n < sizeof list / sizeof list[0]; r = r->next)
        if (!room || strcmp(r->id, room) == 0) list[n++] = r;
    cc_mutex_unlock(&tl->mu);
    for (size_t i = 0; i < n; i++) run_catchup_room(tl, list[i], why, cancel);
}

/* ---------------------------------------------------------------- 实时推送 */

/* 退避不在这里判断：run_catchup_room 按 retry_at 过滤（同一房间只排一条，退避期内的那条执行时直接返回），到点由定时重试补 */
static void queue_gap_catchup(cc_tl *tl, tl_room *r) {
    cc_mutex_lock(&tl->mu);
    bool q = !r->catchup_queued && !r->closed;
    if (q) r->catchup_queued = true;
    cc_mutex_unlock(&tl->mu);
    if (q && tl->ops.enqueue) tl->ops.enqueue(tl->ops.ctx, CC_TL_CMD_CATCHUP, r->id, CC_TL_WHY_GAP, 0);
}

/* 一条服务端消息（实时推送或发送回执）。it 被拿走。 */
/* 窗口里已有的行比这次到达的“新建”版本（WS message、发送回执）更新：已撤回 / 删除、已编辑，或编辑时间更晚。
 * 新建广播与回执不会带回之后的编辑与撤回，覆盖会把它们回退（T030：发出后很快编辑，广播晚到） */
static bool row_newer(const char *cur, const char *inc) {
    cj_doc *a = cj_read(cur, strlen(cur), NULL), *b = cj_read(inc, strlen(inc), NULL);
    const cj_val *x = cj_doc_get_root(a), *y = cj_doc_get_root(b);
    bool newer = false;
    if (cj_is_obj(x) && cj_is_obj(y)) {
        const cj_val *xd = cj_obj_get(x, "is_deleted"), *yd = cj_obj_get(y, "is_deleted");
        const cj_val *xe = cj_obj_get(x, "is_edited"), *ye = cj_obj_get(y, "is_edited");
        bool x_del = cj_is_bool(xd) && cj_get_bool(xd), y_del = cj_is_bool(yd) && cj_get_bool(yd);
        bool x_ed = cj_is_bool(xe) && cj_get_bool(xe), y_ed = cj_is_bool(ye) && cj_get_bool(ye);
        int64_t xt = cc_db_time_us(cj_get_str(cj_obj_get(x, "edited_at")));
        int64_t yt = cc_db_time_us(cj_get_str(cj_obj_get(y, "edited_at")));
        newer = (x_del && !y_del) || (!y_del && x_ed && !y_ed) || (!y_del && x_ed && y_ed && xt > 0 && yt > 0 && xt > yt);
    }
    cj_doc_free(a);
    cj_doc_free(b);
    return newer;
}

/* 译前原文（original_text）只有发送人自己的行带，WS 帧（含本人其他设备）不带：已有的同一行有原文而新到的这一版没带时，
 * 把原文并进新版，免得气泡里的原文闪没。新版的 edited_at 严格晚于已有的（别处又编辑过，原文已过期）不并；新版带了就以它为准。
 * 没有要改的返回 NULL；否则返回 malloc 的新 JSON。 */
static char *carry_original(const char *old_json, const char *new_json) {
    if (!old_json || !new_json) return NULL;
    cj_doc *a = cj_read(old_json, strlen(old_json), NULL), *b = cj_read(new_json, strlen(new_json), NULL);
    const cj_val *x = cj_doc_get_root(a), *y = cj_doc_get_root(b);
    char *out = NULL;
    const cj_val *ov = cj_is_obj(x) ? cj_obj_get(x, "original_text") : NULL;
    if (cj_is_obj(y) && cj_is_str(ov) && cj_get_len(ov) && !cj_obj_get(y, "original_text")) {
        int64_t xt = cc_db_time_us(cj_get_str(cj_obj_get(x, "edited_at")));
        int64_t yt = cc_db_time_us(cj_get_str(cj_obj_get(y, "edited_at")));
        if (!(xt > 0 && yt > xt)) {
            cj_writer w;
            cj_w_init(&w);
            cj_w_obj_begin(&w);
            size_t n = cj_obj_size(y);
            for (size_t i = 0; i < n; i++) {
                const char *k = cj_get_str(cj_obj_key_at(y, i));
                if (!k) continue;
                cj_w_key(&w, k);
                cj_w_val(&w, cj_obj_val_at(y, i));
            }
            cj_w_key(&w, "original_text");
            cj_w_strn(&w, cj_get_str(ov), cj_get_len(ov));
            cj_w_obj_end(&w);
            out = cj_w_finish(&w, NULL);
        }
    }
    cj_doc_free(a);
    cj_doc_free(b);
    return out;
}
/* it->json 缺原文时按 old_json 补上（it->json 被换成新的） */
static void carry_original_into(tl_item *it, const char *old_json) {
    char *nj = carry_original(old_json, it->json);
    if (nj) {
        free(it->json);
        it->json = nj;
    }
}

static void incoming(cc_tl *tl, tl_room *r, tl_item *it) {
    if (it->sort <= r->cutoff) {
        item_free(it);
        return;
    }
    ptrdiff_t at = rows_find(&r->w, it->id);
    if (at >= 0) carry_original_into(it, r->w.v[at].json);
    bool synced = synced_now(tl, r);
    bool contig;
    if (it->seq >= 0 && r->synced_seq >= 0 && synced) {
        if (it->seq <= r->synced_seq) {
            contig = true;
        } else if (it->seq == r->synced_seq + 1) {
            contig = true;
            r->synced_seq = it->seq;
            if (!r->cursor || cmp_key(it->sort, it->id, r->cursor_sort, r->cursor) > 0) {
                set_str(&r->cursor, it->id);
                r->cursor_sort = it->sort;
            }
        } else {
            contig = false;
        }
    } else {
        contig = synced;
    }
    /* 序号照常推进（上面）；内容不回退（窗口与缓存都不写），回执的本地 ID 记到已有行上 */
    if (at >= 0 && row_newer(r->w.v[at].json, it->json)) {
        if (it->local_id && !r->w.v[at].local_id) {
            r->w.v[at].local_id = it->local_id;
            it->local_id = NULL;
            publish(tl, r);
        }
        item_free(it);
        return;
    }
    /* 不在窗口里：缓存里同 ID 的行更新（已编辑 / 已删除）时同样不回退——改用缓存的内容，不写缓存 */
    bool db_newer = false;
    if (at < 0 && contig && r->db_cached) {
        struct cc_db *db = cur_db(tl);
        cc_db_msg m;
        if (db && cc_db_msg_get(db, r->id, it->id, &m) == 0) {
            if (m.state == CC_DB_SENT && m.json) carry_original_into(it, m.json);
            if (m.state == CC_DB_SENT && m.json && row_newer(m.json, it->json)) {
                char *nj = dupz(m.json);
                if (nj) {
                    free(it->json);
                    it->json = nj;
                    db_newer = true;
                }
            }
            cc_db_msg_clear(&m);
        }
    }
    tl_rows one;
    memset(&one, 0, sizeof one);
    tl_item c = *it;
    c.id = dupz(it->id);
    c.json = dupz(it->json);
    c.local_id = NULL;
    if (c.id && c.json) rows_push(&one, &c);
    else item_free(&c);
    if (contig && !db_newer) db_apply(tl, r, &one, NULL, 0, -1);
    rows_free(&one);
    if (at >= 0) { /* 已有：覆盖正文（重复推送、回执先到） */
        rows_upsert(&r->w, it, NULL);
        publish(tl, r);
        return;
    }
    if (r->mode != MODE_LATEST) {
        item_free(it);
        emit_room(tl, CC_EV_TIMELINE_INCOMING, 1, r);
        return;
    }
    const tl_item *nw = newest_confirmed(&r->w);
    bool newest = !nw || cmp_key(it->sort, it->id, nw->sort, nw->id) > 0;
    if (!contig && newest) {
        bool flagged = false; /* 游标之后已有缺口标记的就不再标（缺口只有一处：游标到最新之间） */
        for (size_t i = 0; i < r->w.n && !flagged; i++)
            flagged = (r->w.v[i].flags & CC_TL_GAP_BEFORE) &&
                      (!r->cursor || cmp_key(r->w.v[i].sort, r->w.v[i].id, r->cursor_sort, r->cursor) > 0);
        if (!flagged && r->w.n) it->flags |= CC_TL_GAP_BEFORE;
    }
    size_t added = 0;
    rows_upsert(&r->w, it, &added);
    trim_oldest(r);
    publish(tl, r);
    if (added) emit_room(tl, CC_EV_TIMELINE_INCOMING, 1, r);
    if (!contig) queue_gap_catchup(tl, r);
}

static tl_room *lookup(cc_tl *tl, const char *room) {
    cc_mutex_lock(&tl->mu);
    tl_room *r = room ? find_room_locked(tl, room) : NULL;
    cc_mutex_unlock(&tl->mu);
    return r;
}

char *cc_tl_normalize_ws_message(const char *text, size_t len) {
    if (!text) return NULL;
    cj_doc *d = cj_read(text, len, NULL);
    const cj_val *root = cj_doc_get_root(d);
    if (!cj_is_obj(root)) {
        cj_doc_free(d);
        return NULL;
    }
    const cj_val *idv = cj_obj_get(root, "id");
    if (!cj_is_str(idv) || !cj_get_len(idv)) idv = cj_obj_get(root, "message_id");
    const cj_val *rv = cj_obj_get(root, "room_id"), *sv = cj_obj_get(root, "sender_id");
    if (!cj_is_str(idv) || !cj_get_len(idv) || !cj_is_str(rv) || !cj_get_len(rv) || !cj_is_str(sv) || !cj_get_len(sv)) {
        cj_doc_free(d);
        return NULL;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "id");
    cj_w_str(&w, cj_get_str(idv));
    bool has_created = false, has_del = false, has_edit = false, has_pin = false;
    size_t n = cj_obj_size(root);
    for (size_t i = 0; i < n; i++) {
        const char *k = cj_get_str(cj_obj_key_at(root, i));
        if (!k || !strcmp(k, "type") || !strcmp(k, "id") || !strcmp(k, "message_id") || !strcmp(k, "timestamp")) continue;
        if (!strcmp(k, "created_at")) has_created = true;
        if (!strcmp(k, "is_deleted")) has_del = true;
        if (!strcmp(k, "is_edited")) has_edit = true;
        if (!strcmp(k, "is_pinned")) has_pin = true;
        cj_w_key(&w, k);
        cj_w_val(&w, cj_obj_val_at(root, i));
    }
    if (!has_created) {
        cj_w_key(&w, "created_at");
        const cj_val *ts = cj_obj_get(root, "timestamp");
        cj_w_str(&w, cj_is_str(ts) ? cj_get_str(ts) : NULL);
    }
    if (!has_del) {
        cj_w_key(&w, "is_deleted");
        cj_w_bool(&w, false);
    }
    if (!has_edit) {
        cj_w_key(&w, "is_edited");
        cj_w_bool(&w, false);
    }
    if (!has_pin) {
        cj_w_key(&w, "is_pinned");
        cj_w_bool(&w, false);
    }
    cj_w_obj_end(&w);
    cj_doc_free(d);
    return cj_w_finish(&w, NULL);
}

/* message_update（edited）与本机编辑成功（T030）：改正文、is_edited、edited_at。deleted 归 T084（撤回删除对账）。
 * 行上的 edited_at 晚于这次的（编辑先后到达乱序：本机连改两次，第一次的推送晚于第二次的回执）时不动，返回 NULL。 */
char *cc_tl_edit_patch(const char *json, const char *content, const char *edited_at) {
    return cc_tl_edit_patch_ex(json, content, edited_at, CC_TL_ORIG_KEEP, NULL);
}

char *cc_tl_edit_patch_ex(const char *json, const char *content, const char *edited_at, int orig_mode, const char *orig) {
    if (!json) return NULL;
    cj_doc *d = cj_read(json, strlen(json), NULL);
    const cj_val *root = cj_doc_get_root(d);
    if (!cj_is_obj(root)) {
        cj_doc_free(d);
        return NULL;
    }
    /* 已撤回 / 删除的行不写回原文（窗口与缓存都不改） */
    const cj_val *dv = cj_obj_get(root, "is_deleted"), *rv = cj_obj_get(root, "deleted_reason");
    bool deleted = (cj_is_bool(dv) && cj_get_bool(dv)) || (cj_is_int(rv) && cj_get_sint(rv) != 0);
    int64_t cur = cc_db_time_us(cj_get_str(cj_obj_get(root, "edited_at")));
    int64_t inc = edited_at ? cc_db_time_us(edited_at) : 0;
    if (deleted || (cur > 0 && inc > 0 && cur > inc)) {
        cj_doc_free(d);
        return NULL;
    }
    bool drop_orig = orig_mode == CC_TL_ORIG_SET || (orig_mode == CC_TL_ORIG_DROP_IF_NEWER && inc > 0 && inc > cur);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    size_t n = cj_obj_size(root);
    for (size_t i = 0; i < n; i++) {
        const char *k = cj_get_str(cj_obj_key_at(root, i));
        if (!k || (content && !strcmp(k, "content")) || !strcmp(k, "is_edited") || (edited_at && !strcmp(k, "edited_at")) ||
            (drop_orig && !strcmp(k, "original_text")))
            continue;
        cj_w_key(&w, k);
        cj_w_val(&w, cj_obj_val_at(root, i));
    }
    if (orig_mode == CC_TL_ORIG_SET && orig && *orig) {
        cj_w_key(&w, "original_text");
        cj_w_str(&w, orig);
    }
    if (content) {
        cj_w_key(&w, "content");
        cj_w_str(&w, content);
    }
    cj_w_key(&w, "is_edited");
    cj_w_bool(&w, true);
    if (edited_at) {
        cj_w_key(&w, "edited_at");
        cj_w_str(&w, edited_at);
    }
    cj_w_obj_end(&w);
    cj_doc_free(d);
    return cj_w_finish(&w, NULL);
}

static void run_ws(cc_tl *tl, int kind, const char *text) {
    if (!text) return;
    if (kind == CC_WSE_MESSAGE) {
        char *norm = cc_tl_normalize_ws_message(text, strlen(text));
        tl_item it;
        bool ok = norm && item_from_json(norm, NULL, &it);
        free(norm);
        if (!ok) return;
        cj_doc *d = cj_read(it.json, strlen(it.json), NULL);
        const char *room = cj_get_str(cj_obj_get(cj_doc_get_root(d), "room_id"));
        tl_room *r = room ? lookup(tl, room) : NULL;
        cj_doc_free(d);
        if (!r || !r->loaded) { /* 没打开（或还没装配）：打开时从游标补 */
            item_free(&it);
            return;
        }
        incoming(tl, r, &it);
        return;
    }
    if (kind != CC_WSE_MESSAGE_UPDATE) return;
    cj_doc *d = cj_read(text, strlen(text), NULL);
    const cj_val *root = cj_doc_get_root(d);
    const char *room = cj_get_str(cj_obj_get(root, "room_id"));
    const char *mid = cj_get_str(cj_obj_get(root, "message_id"));
    const char *ut = cj_get_str(cj_obj_get(root, "update_type"));
    tl_room *r = room && mid && ut && !strcmp(ut, "edited") ? lookup(tl, room) : NULL;
    ptrdiff_t at = r && r->loaded ? rows_find(&r->w, mid) : -1;
    if (at >= 0) {
        const cj_val *content = cj_obj_get(root, "content");
        const cj_val *ea = cj_obj_get(root, "edited_at");
        char *nj = cc_tl_edit_patch_ex(r->w.v[at].json, cj_is_str(content) ? cj_get_str(content) : NULL,
                                       cj_is_str(ea) ? cj_get_str(ea) : NULL, CC_TL_ORIG_DROP_IF_NEWER, NULL);
        if (nj) {
            free(r->w.v[at].json);
            r->w.v[at].json = nj;
            /* db 里有这一行时同步改（没有就不建：避免零星行） */
            struct cc_db *db = cur_db(tl);
            cc_db_msg m;
            if (db && !is_local(&r->w.v[at]) && cc_db_msg_get(db, r->id, mid, &m) == 0) {
                cc_db_msg_clear(&m);
                const char *one[1] = { nj };
                cc_db_msgs_apply(db, r->id, one, 1, NULL, 0, -1);
            }
            publish(tl, r);
        }
    }
    cj_doc_free(d);
}

/* ---------------------------------------------------------------- 离线对账（T084） */

/* 对账的不确定时间戳（T084 复核 A1）：服务端分页只按 created_at DESC 排序，before_id 用严格的 created_at < 锚点时间。
 * 一个满页最旧那条的时间戳 T 上若还有别的消息（同一时刻多条），它们可能没在这一页、下一页也不会再给（被 < T 排除），
 * 客户端按 (时间, ID) 比较时却落在已对账范围内。所以每个满页（最新页的下界与每个中间页的边界）的最旧时间戳都算不确定：
 * 本地 sort == T 的行不删、不补（服务端给了的照常换内容）。服务端改成 (created_at, id) 游标后仍兼容。 */
typedef struct {
    int64_t v[16];
    size_t n;
    bool full; /* 记不下了（页数上限被调到 16 以上）：本轮任何时间戳都算不确定——不删、不补，只换内容（318046a20 复核 L3） */
} rec_uncertain;

static void unc_add(rec_uncertain *u, int64_t t) {
    for (size_t i = 0; i < u->n; i++)
        if (u->v[i] == t) return;
    if (u->n < sizeof u->v / sizeof u->v[0]) u->v[u->n++] = t;
    else u->full = true;
}

static bool unc_has(const rec_uncertain *u, int64_t t) {
    if (u && u->full) return true;
    for (size_t i = 0; u && i < u->n; i++)
        if (u->v[i] == t) return true;
    return false;
}

/* 两段 JSON 语义相同（对象键顺序无关、数字按值比较；T084 复核 A9：等价内容不当作不同而重写、重发布） */
static bool jv_equal(const cj_val *a, const cj_val *b) {
    cj_type ta = cj_get_type(a), tb = cj_get_type(b);
    if (cj_is_num(a) && cj_is_num(b)) {
        if (cj_is_int(a) != cj_is_int(b)) return false; /* 整数与实数（1 与 1.0）算不同（318046a20 复核 L4） */
        if (cj_is_int(a)) return cj_get_sint(a) == cj_get_sint(b);
        return cj_get_num(a) == cj_get_num(b);
    }
    if (ta != tb) return false;
    if (cj_is_null(a)) return true;
    if (cj_is_bool(a)) return cj_get_bool(a) == cj_get_bool(b);
    if (cj_is_str(a)) return cj_get_len(a) == cj_get_len(b) && memcmp(cj_get_str(a), cj_get_str(b), cj_get_len(a)) == 0;
    if (cj_is_arr(a)) {
        if (cj_arr_size(a) != cj_arr_size(b)) return false;
        for (size_t i = 0; i < cj_arr_size(a); i++)
            if (!jv_equal(cj_arr_get(a, i), cj_arr_get(b, i))) return false;
        return true;
    }
    if (cj_is_obj(a)) {
        /* 双向查找：键数相同但一方有重复键时（{"x":1,"x":1} 对 {"x":1,"y":2}）单向会误判相等（318046a20 复核 L4） */
        if (cj_obj_size(a) != cj_obj_size(b)) return false;
        for (int dir = 0; dir < 2; dir++) {
            const cj_val *p = dir ? b : a, *q = dir ? a : b;
            for (size_t i = 0; i < cj_obj_size(p); i++) {
                const cj_val *qv = cj_obj_get(q, cj_get_str(cj_obj_key_at(p, i)));
                if (!qv || !jv_equal(cj_obj_get(p, cj_get_str(cj_obj_key_at(p, i))), qv)) return false;
            }
        }
        return true;
    }
    return false;
}

static bool json_same(const char *a, const char *b) {
    if (strcmp(a, b) == 0) return true;
    cj_doc *da = cj_read(a, strlen(a), NULL), *db = da ? cj_read(b, strlen(b), NULL) : NULL;
    bool same = da && db && jv_equal(cj_doc_get_root(da), cj_doc_get_root(db));
    cj_doc_free(da);
    cj_doc_free(db);
    return same;
}

/* 对账请求失败后是否值得到点重试（T084 复核 A4；318046a20 复核 L1 / L2）：网络类（断网、超时、取消、TLS 握手与连接被关，
 * 后两者在 api.c 里归 CC_FAIL_UNKNOWN，按 net_err 认）、5xx、408 / 429，以及令牌被拒的 401（cc_api_token_rejected：
 * 不带业务码或 40001–40003，令牌刷新中或会话将结束，结束时房间随之关闭）才记待对账；带其他业务码的 401、403 / 404 /
 * 其他 4xx、解析失败、响应超限、需要升级都是永久性的，重试只会在房间打开期间每 10 秒再失败一次，等下一次重连或打开再对 */
static bool rec_retryable(const cc_api_result *r) {
    switch (r->fail) {
    case CC_FAIL_OFFLINE:
    case CC_FAIL_TIMEOUT:
    case CC_FAIL_CANCELLED:
    case CC_FAIL_SERVER: return true;
    case CC_FAIL_UNAUTHORIZED: return cc_api_token_rejected(r);
    case CC_FAIL_UNKNOWN:
        return r->status == 408 || r->status == 429 || r->net_err == CC_ERR_TLS || r->net_err == CC_ERR_CLOSED ||
               r->net_err == CC_ERR_NETWORK || r->net_err == CC_ERR_TIMEOUT;
    default: return false;
    }
}

bool cc_tl_test_rec_retryable(const cc_api_result *r) { return r && rec_retryable(r); }

bool cc_tl_test_json_same(const char *a, const char *b) { return a && b && json_same(a, b); }

bool cc_tl_test_unc(size_t n_add, int64_t probe) {
    rec_uncertain u;
    memset(&u, 0, sizeof u);
    for (size_t i = 0; i < n_add; i++) unc_add(&u, (int64_t)(i + 1) * 1000);
    return unc_has(&u, probe);
}

/* 本地数据的对账：db 里落在 [lo, hi] 的已确认行与服务端结果比较（lo_open 时下界放开）。删多余行，改内容不同的行，补 db 已缓存
 * 范围之内缺的行（db 是一段贴着最新的连续缓存：只补在它最旧与最新之间的，不在边缘外造零星行）。 */
static void reconcile_db(cc_tl *tl, tl_room *r, const tl_rows *got, bool lo_open, int64_t lo_s, const char *lo_id,
                         const rec_uncertain *unc) {
    struct cc_db *db = cur_db(tl);
    if (!db || !got->n) return;
    cc_db_msg *rows = NULL;
    size_t n = 0;
    cc_db_room_info info;
    memset(&info, 0, sizeof info);
    if (cc_db_msgs_latest(db, r->id, CC_DB_MAX_MSGS, &rows, &n, &info) != 0) return;
    if (!info.cached) {
        cc_db_msgs_free(rows, n);
        return;
    }
    const tl_item *hi = &got->v[got->n - 1];
    const char **dels = n ? malloc(n * sizeof *dels) : NULL;
    const char **ups = malloc(got->n * sizeof *ups);
    size_t nd = 0, nu = 0;
    int64_t db_lo_s = INT64_MAX, db_hi_s = INT64_MIN;
    const char *db_lo_id = "", *db_hi_id = "";
    for (size_t i = 0; i < n; i++) {
        if (rows[i].state != CC_DB_SENT || !strncmp(rows[i].id, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX))) continue;
        if (cmp_key(rows[i].sort_us, rows[i].id, db_lo_s, db_lo_id) < 0) {
            db_lo_s = rows[i].sort_us;
            db_lo_id = rows[i].id;
        }
        if (cmp_key(rows[i].sort_us, rows[i].id, db_hi_s, db_hi_id) > 0) {
            db_hi_s = rows[i].sort_us;
            db_hi_id = rows[i].id;
        }
        bool in_range = (lo_open || cmp_key(rows[i].sort_us, rows[i].id, lo_s, lo_id) >= 0) &&
                        cmp_key(rows[i].sort_us, rows[i].id, hi->sort, hi->id) <= 0;
        if (!in_range) continue;
        ptrdiff_t at = rows_find(got, rows[i].id);
        if (at < 0) {
            if (dels && !unc_has(unc, rows[i].sort_us)) dels[nd++] = rows[i].id;
        } else if (!json_same(got->v[at].json, rows[i].json)) {
            if (ups) ups[nu++] = got->v[at].json;
        }
    }
    for (size_t i = 0; ups && db_hi_s != INT64_MIN && i < got->n; i++) {
        const tl_item *it = &got->v[i];
        if (cmp_key(it->sort, it->id, db_lo_s, db_lo_id) <= 0 || cmp_key(it->sort, it->id, db_hi_s, db_hi_id) >= 0) continue;
        if (unc_has(unc, it->sort)) continue;
        bool have = false;
        for (size_t k = 0; k < n && !have; k++) have = strcmp(rows[k].id, it->id) == 0;
        if (!have) ups[nu++] = it->json;
    }
    if (nd || nu) {
        int rc = cc_db_msgs_apply(db, r->id, ups, nu, dels, nd, -1);
        if (rc != 0) cc_log(CC_LOG_WARN, "timeline", "reconcile cache apply failed rc=%d", rc);
    }
    free(dels);
    free(ups);
    cc_db_msgs_free(rows, n);
}

/* 一个房间的对账；only_pending：只处理此前失败待重试的（定时重试）。返回是否改动了窗口。 */
static bool run_reconcile_room(cc_tl *tl, tl_room *r, bool only_pending, cc_net_cancel *cancel) {
    cc_mutex_lock(&tl->mu);
    uint64_t epoch = r->epoch;
    bool closed = r->closed;
    cc_mutex_unlock(&tl->mu);
    if (closed || !r->loaded) return false; /* 还没装配：打开时会对账最新页 */
    if (only_pending && !r->need_reconcile) return false;
    if (r->mode != MODE_LATEST) { /* 跳转窗口：回到最新（打开）时对账 */
        r->need_reconcile = false, r->rec_fails = 0;
        return false;
    }
    if (only_pending && cc_now_ms() < r->rec_retry_at) {
        if (tl->ops.schedule) tl->ops.schedule(tl->ops.ctx, r->rec_retry_at);
        return false;
    }
    int relay = tl->ops.relay_only ? tl->ops.relay_only(tl->ops.ctx) : -1;
    const tl_item *wo = oldest_confirmed(&r->w);
    if (relay == 1 || !wo) { /* relay_only 服务端没有历史；窗口里没有已确认行：没什么可对 */
        r->need_reconcile = false, r->rec_fails = 0;
        return false;
    }
    int64_t wo_s = wo->sort;
    char *wo_id = dupz(wo->id);
    const tl_item *wn = newest_confirmed(&r->w);
    int64_t wn_s = wn->sort;
    char *wn_id = dupz(wn->id);
    tl_rows got;
    memset(&got, 0, sizeof got);
    bool lo_open = false, ok = wo_id && wn_id;
    char *anchor = NULL;
    int64_t anchor_s = 0;
    rec_uncertain unc;
    memset(&unc, 0, sizeof unc);
    for (int p = 0; ok && p < g_rec_pages; p++) {
        tl_rows page;
        size_t raw = 0;
        cc_api_result res;
        memset(&res, 0, sizeof res);
        int rc = fetch_list(tl, r, anchor ? "before_id" : NULL, anchor, g_page, cancel, &page, &raw, &res);
        if (!alive(tl, r, epoch)) {
            rows_free(&page);
            cc_api_result_free(&res);
            ok = false;
            break;
        }
        if (rc != 0) {
            if (rec_retryable(&res)) {
                r->need_reconcile = true;
                r->rec_fails++;
                size_t k = (size_t)(r->rec_fails - 1);
                if (k >= sizeof k_backoff_ms / sizeof k_backoff_ms[0]) k = sizeof k_backoff_ms / sizeof k_backoff_ms[0] - 1;
                r->rec_retry_at = cc_now_ms() + k_backoff_ms[k];
                if (tl->ops.schedule) tl->ops.schedule(tl->ops.ctx, r->rec_retry_at);
            } else { /* 永久性失败：不排重试 */
                r->need_reconcile = false, r->rec_fails = 0;
            }
            cc_log(CC_LOG_WARN, "timeline", "reconcile failed fail=%d status=%ld", res.fail, res.status);
            cc_api_result_free(&res);
            rows_free(&page);
            ok = false;
            break;
        }
        cc_api_result_free(&res);
        size_t added = 0;
        if (raw >= (size_t)g_page && page.n) unc_add(&unc, page.v[0].sort); /* 满页：最旧时间戳不确定（A1） */
        for (size_t i = 0; i < page.n; i++) {
            tl_item *it = &page.v[i];
            if (!anchor || cmp_key(it->sort, it->id, anchor_s, anchor) < 0) rows_upsert(&got, it, &added);
            else item_free(it);
        }
        page.n = 0;
        rows_free(&page);
        if (raw < (size_t)g_page) {
            lo_open = true; /* 服务端到头了 */
            break;
        }
        if (!added || !got.n) break; /* 服务端不认识锚点（退回最新页）：只对已拿到的范围 */
        if (cmp_key(got.v[0].sort, got.v[0].id, wo_s, wo_id) <= 0) break; /* 已覆盖到窗口最旧一条 */
        set_str(&anchor, got.v[0].id);
        anchor_s = got.v[0].sort;
        if (!anchor) ok = false;
    }
    free(anchor);
    bool changed = false;
    if (ok && got.n) {
        int64_t lo_s = got.v[0].sort;
        char *lo_id = dupz(got.v[0].id);
        const tl_item *hi = &got.v[got.n - 1];
        int64_t hi_s = hi->sort;
        char *hi_id = dupz(hi->id);
        rows_cut(&got, r->cutoff);
        if (lo_id && hi_id) {
            /* 窗口：多余的删（不确定时间戳上的不删），不同的换。替换先收集、扫完再并入（并入会挪位置，不在扫描中途
             * 从头重扫；A9），规范化后相同的不算不同 */
            tl_rows repl;
            memset(&repl, 0, sizeof repl);
            for (size_t i = 0; i < r->w.n;) {
                tl_item *it = &r->w.v[i];
                bool in_range = !is_local(it) && (lo_open || cmp_key(it->sort, it->id, lo_s, lo_id) >= 0) &&
                                cmp_key(it->sort, it->id, hi_s, hi_id) <= 0;
                if (!in_range) {
                    i++;
                    continue;
                }
                ptrdiff_t at = rows_find(&got, it->id);
                if (at < 0) {
                    if (unc_has(&unc, it->sort)) {
                        i++;
                        continue;
                    }
                    rows_remove_at(&r->w, i);
                    changed = true;
                    continue;
                }
                if (!json_same(got.v[at].json, it->json)) {
                    tl_item c = got.v[at];
                    c.id = dupz(c.id);
                    c.json = dupz(c.json);
                    c.local_id = NULL;
                    c.flags = 0;
                    if (c.id && c.json) rows_upsert(&repl, &c, NULL);
                    else item_free(&c);
                }
                i++;
            }
            for (size_t i = 0; i < repl.n; i++) {
                if (rows_upsert(&r->w, &repl.v[i], NULL)) changed = true; /* 保留 local_id 与缺口标记 */
            }
            repl.n = 0;
            rows_free(&repl);
            /* 服务端有、窗口没有，且在窗口原有的已确认范围内：补进来（之外的交给补拉与翻页） */
            for (size_t i = 0; i < got.n; i++) {
                const tl_item *g = &got.v[i];
                if (rows_find(&r->w, g->id) >= 0) continue;
                if (cmp_key(g->sort, g->id, wo_s, wo_id) <= 0 || cmp_key(g->sort, g->id, wn_s, wn_id) >= 0) continue;
                if (unc_has(&unc, g->sort)) continue;
                tl_item c = *g;
                c.id = dupz(c.id);
                c.json = dupz(c.json);
                c.local_id = NULL;
                c.flags = 0;
                if (c.id && c.json) {
                    rows_upsert(&r->w, &c, NULL);
                    changed = true;
                } else {
                    item_free(&c);
                }
            }
            reconcile_db(tl, r, &got, lo_open, lo_s, lo_id, &unc);
            if (lo_open) r->has_before = false;
            r->need_reconcile = false, r->rec_fails = 0;
        }
        free(lo_id);
        free(hi_id);
    } else if (ok) {
        r->need_reconcile = false, r->rec_fails = 0; /* 空页：不对账（保守，同 iOS） */
    }
    rows_free(&got);
    free(wo_id);
    free(wn_id);
    if (changed) publish(tl, r);
    else mirror(tl, r); /* need_reconcile / 退避状态给测试镜像 */
    return changed;
}

static void run_reconcile(cc_tl *tl, const char *room, bool only_pending, cc_net_cancel *cancel) {
    tl_room *list[CC_SNAP_TIMELINES * 2];
    size_t n = 0;
    cc_mutex_lock(&tl->mu);
    for (tl_room *r = tl->rooms; r && n < sizeof list / sizeof list[0]; r = r->next)
        if (!room || strcmp(r->id, room) == 0) list[n++] = r;
    cc_mutex_unlock(&tl->mu);
    for (size_t i = 0; i < n; i++) run_reconcile_room(tl, list[i], only_pending, cancel);
}

void cc_tl_reconcile(cc_tl *tl) {
    if (!tl) return;
    cc_mutex_lock(&tl->mu);
    bool any = tl->rooms != NULL;
    cc_mutex_unlock(&tl->mu);
    if (any && tl->ops.enqueue) tl->ops.enqueue(tl->ops.ctx, CC_TL_CMD_RECONCILE, NULL, 0, 0);
}

/* ---------------------------------------------------------------- 命令入口 */

/* 命令结束时不该有 loading 位（命令串行执行，loading 只在执行期间有意义）：被取代、提前返回的路径设过的位在这里统一清掉并重新发布 */
static void settle_loading(cc_tl *tl) {
    tl_room *list[CC_SNAP_TIMELINES * 2];
    size_t n = 0;
    cc_mutex_lock(&tl->mu);
    for (tl_room *r = tl->rooms; r && n < sizeof list / sizeof list[0]; r = r->next) list[n++] = r;
    cc_mutex_unlock(&tl->mu);
    for (size_t i = 0; i < n; i++) {
        if (!list[i]->loading) continue;
        list[i]->loading = 0;
        if (list[i]->loaded) publish(tl, list[i]);
    }
}

void cc_tl_run(cc_tl *tl, int kind, cc_req req, const char *a, const char *b, int code, uint64_t epoch,
               cc_net_cancel *cancel) {
    if (!tl) return;
    gc(tl);
    cc_snap_hub *h = tl->ops.hub ? tl->ops.hub(tl->ops.ctx) : NULL;
    uint64_t base = h ? cc_snap_hub_gen(h) : 0;
    switch (kind) {
    case CC_TL_CMD_OPEN:
    case CC_TL_CMD_OLDER:
    case CC_TL_CMD_NEWER:
    case CC_TL_CMD_AROUND: {
        tl_room *r = lookup(tl, a);
        if (kind == CC_TL_CMD_OLDER || kind == CC_TL_CMD_NEWER) {
            if (r) clear_slot(tl, r, req, kind == CC_TL_CMD_OLDER);
        }
        if (!r || !alive(tl, r, epoch)) {
            superseded(tl, req);
            break;
        }
        r->base = base;
        if (kind == CC_TL_CMD_OPEN) run_open(tl, r, req, epoch, cancel);
        else if (kind == CC_TL_CMD_OLDER) run_older(tl, r, req, epoch, cancel);
        else if (kind == CC_TL_CMD_NEWER) run_newer(tl, r, req, epoch, cancel);
        else run_around(tl, r, req, epoch, b, cancel);
        break;
    }
    case CC_TL_CMD_CATCHUP: {
        cc_mutex_lock(&tl->mu);
        for (tl_room *r = tl->rooms; r; r = r->next) r->base = base;
        cc_mutex_unlock(&tl->mu);
        run_catchup(tl, a, code, cancel);
        if (code == CC_TL_WHY_RETRY) run_reconcile(tl, a, true, cancel); /* T084：失败的对账到点重试 */
        break;
    }
    case CC_TL_CMD_RECONCILE: {
        cc_mutex_lock(&tl->mu);
        for (tl_room *r = tl->rooms; r; r = r->next) r->base = base;
        cc_mutex_unlock(&tl->mu);
        run_reconcile(tl, a, false, cancel);
        break;
    }
    case CC_TL_CMD_WS: {
        cc_mutex_lock(&tl->mu);
        for (tl_room *r = tl->rooms; r; r = r->next) r->base = base;
        cc_mutex_unlock(&tl->mu);
        run_ws(tl, code, a);
        break;
    }
    case CC_TL_CMD_TEST: {
        cc_mutex_lock(&tl->mu);
        void (*fn)(cc_tl *, void *) = tl->test_fn;
        void *user = tl->test_user;
        tl->test_fn = NULL;
        cc_mutex_unlock(&tl->mu);
        if (fn) fn(tl, user);
        break;
    }
    default: break;
    }
    settle_loading(tl);
    gc(tl);
}

/* ---------------------------------------------------------------- 挂点 */

static tl_room *hook_room(cc_tl *tl, const char *room) {
    if (!tl || !room_id_ok(room)) return NULL;
    tl_room *r = lookup(tl, room);
    if (!r || !r->loaded) return NULL;
    cc_snap_hub *h = tl->ops.hub ? tl->ops.hub(tl->ops.ctx) : NULL;
    if (h) r->base = cc_snap_hub_gen(h);
    return r;
}

bool cc_tl_apply_cutoff(cc_tl *tl, const char *room, int64_t cutoff_us) {
    tl_room *r = hook_room(tl, room);
    if (!r) return false;
    if (cutoff_us > r->cutoff) r->cutoff = cutoff_us;
    if (rows_cut(&r->w, r->cutoff)) r->has_before = false;
    if (r->cursor && r->cursor_sort <= r->cutoff) { /* 游标被截掉：之后从序号或最新页重新确认 */
        free(r->cursor);
        r->cursor = NULL;
    }
    publish(tl, r);
    return true;
}

bool cc_tl_hook_local(cc_tl *tl, const char *room, const char *local_id, int delivery, const char *json) {
    tl_room *r = hook_room(tl, room);
    if (!r || r->mode != MODE_LATEST || !local_id || strncmp(local_id, CC_DB_LOCAL_PREFIX, strlen(CC_DB_LOCAL_PREFIX)))
        return false;
    tl_item it;
    if (!item_from_json(json, room, &it)) return false;
    set_str(&it.id, local_id);
    it.local_id = dupz(local_id);
    it.delivery = delivery;
    it.seq = -1;
    if (!it.id) {
        item_free(&it);
        return false;
    }
    rows_upsert(&r->w, &it, NULL);
    publish(tl, r);
    return true;
}

bool cc_tl_hook_confirm(cc_tl *tl, const char *room, const char *local_id, const char *server_json) {
    tl_room *r = hook_room(tl, room);
    if (!r) return false;
    tl_item it;
    if (!item_from_json(server_json, room, &it)) return false;
    if (local_id) {
        ptrdiff_t at = rows_find(&r->w, local_id);
        if (at >= 0) rows_remove_at(&r->w, (size_t)at);
        it.local_id = dupz(local_id);
    }
    incoming(tl, r, &it);
    publish(tl, r);
    return true;
}

bool cc_tl_hook_republish(cc_tl *tl, const char *room) {
    tl_room *r = hook_room(tl, room);
    if (!r) return false;
    publish(tl, r);
    return true;
}

bool cc_tl_hook_replace(cc_tl *tl, const char *room, const char *json) {
    tl_room *r = hook_room(tl, room);
    if (!r) return false;
    tl_item it;
    if (!item_from_json(json, room, &it)) return false;
    ptrdiff_t at = rows_find(&r->w, it.id);
    if (at < 0) {
        item_free(&it);
        return false;
    }
    it.delivery = r->w.v[at].delivery;
    rows_upsert(&r->w, &it, NULL);
    publish(tl, r);
    return true;
}

bool cc_tl_hook_remove(cc_tl *tl, const char *room, const char *const *ids, size_t n) {
    tl_room *r = hook_room(tl, room);
    if (!r || (n && !ids)) return false;
    bool any = false;
    for (size_t i = 0; i < n; i++) {
        ptrdiff_t at = ids[i] ? rows_find(&r->w, ids[i]) : -1;
        if (at >= 0) {
            rows_remove_at(&r->w, (size_t)at);
            any = true;
        }
    }
    if (any) publish(tl, r);
    return any;
}

size_t cc_tl_hook_rewrite(cc_tl *tl, const char *room, cc_tl_rewrite_fn fn, void *u) {
    tl_room *r = hook_room(tl, room);
    if (!r || !fn) return 0;
    size_t changed = 0;
    for (size_t i = 0; i < r->w.n; i++) {
        tl_item *it = &r->w.v[i];
        char *nj = fn(u, it->id, it->sort, is_local(it), it->json);
        if (!nj) continue;
        free(it->json);
        it->json = nj;
        changed++;
    }
    if (changed) publish(tl, r);
    return changed;
}

char *cc_tl_hook_get(cc_tl *tl, const char *room, const char *id) {
    tl_room *r = id ? hook_room(tl, room) : NULL;
    ptrdiff_t at = r ? rows_find(&r->w, id) : -1;
    return at >= 0 ? dupz(r->w.v[at].json) : NULL;
}

/* ---------------------------------------------------------------- 测试 */

bool cc_tl_test_state_get(cc_tl *tl, const char *room, cc_tl_test_state *out) {
    memset(out, 0, sizeof *out);
    if (!tl || !room) return false;
    cc_mutex_lock(&tl->mu);
    tl_room *r = find_room_locked(tl, room);
    if (r) {
        *out = r->mirror;
        out->synced = out->synced && out->sync_ws == tl->ws_epoch;
    }
    cc_mutex_unlock(&tl->mu);
    return r != NULL;
}

bool cc_tl_test_sync_unsupported(cc_tl *tl) {
    if (!tl) return false;
    cc_mutex_lock(&tl->mu);
    bool v = tl->sync_unsupported;
    cc_mutex_unlock(&tl->mu);
    return v;
}

void cc_tl_test_on_worker(cc_tl *tl, void (*fn)(cc_tl *, void *), void *user) {
    if (!tl) return;
    cc_mutex_lock(&tl->mu);
    tl->test_fn = fn;
    tl->test_user = user;
    cc_mutex_unlock(&tl->mu);
    if (tl->ops.enqueue) tl->ops.enqueue(tl->ops.ctx, CC_TL_CMD_TEST, NULL, 0, 0);
}

struct cc_db *cc_tl_test_db(cc_tl *tl) { return tl ? cur_db(tl) : NULL; }
