/* 视图快照（022 T079）：见 snapshot.h。 */
#include "snapshot.h"

#include <stdlib.h>
#include <string.h>

#include "arena.h"
#include "db.h"
#include "json.h"
#include "model_json.h"
#include "thread.h"
#include "utf8.h"

/* ---------------------------------------------------------------- 原子操作 */

#if defined(__GNUC__) || defined(__clang__)
#define AT_LOAD_U64(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define AT_STORE_U64(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#define AT_INC(p) __atomic_add_fetch((p), 1, __ATOMIC_RELAXED)
#define AT_DEC(p) __atomic_sub_fetch((p), 1, __ATOMIC_ACQ_REL)
#elif defined(_MSC_VER)
#include <intrin.h>
#define AT_LOAD_U64(p) ((uint64_t)_InterlockedCompareExchange64((volatile __int64 *)(p), 0, 0))
#define AT_STORE_U64(p, v) ((void)_InterlockedExchange64((volatile __int64 *)(p), (__int64)(v)))
#define AT_INC(p) _InterlockedIncrement((volatile long *)(p))
#define AT_DEC(p) _InterlockedDecrement((volatile long *)(p))
#else
#error "需要 GCC/Clang __atomic 或 MSVC Interlocked"
#endif

static long g_live; /* 活着的快照个数（测试用） */

long cc_snap_test_live(void) {
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(&g_live, __ATOMIC_ACQUIRE);
#else
    return _InterlockedCompareExchange((volatile long *)&g_live, 0, 0);
#endif
}

/* ---------------------------------------------------------------- 快照对象
 * 容器本身也放在快照的 arena 里：view 是第一个成员，release 时把 view 指针直接转回容器。 */

typedef struct {
    cc_chat_list_view view;
    long refs;
    cc_arena *arena;
} snap_chats;

typedef struct {
    cc_timeline_view view;
    long refs;
    cc_arena *arena;
} snap_tl;

static void arena_drop(cc_arena *a, void *obj, size_t n) {
    memset(obj, 0xDD, n); /* 回收前把头部填坏：释放后仍被读到时尽早暴露（ASan 下直接报） */
    cc_arena_free(a);
    AT_DEC(&g_live);
}

void cc_chat_list_release(const cc_chat_list_view *view) {
    if (!view) return;
    snap_chats *s = (snap_chats *)(void *)view;
    if (AT_DEC(&s->refs) == 0) arena_drop(s->arena, s, sizeof *s);
}

void cc_timeline_release(const cc_timeline_view *view) {
    if (!view) return;
    snap_tl *s = (snap_tl *)(void *)view;
    if (AT_DEC(&s->refs) == 0) arena_drop(s->arena, s, sizeof *s);
}

/* ---------------------------------------------------------------- 装配 */

static int g_fail_decode, g_fail_draft; /* 测试注入（单线程用例里设置） */

void cc_snap_test_faults(int decode_at, int draft_at) {
    g_fail_decode = decode_at;
    g_fail_draft = draft_at;
}

static bool fault(int *n) { return *n > 0 && --*n == 0; }

/* 草稿摘要：首个非空行，去首尾空白，最多 CC_VIEW_DRAFT_PREVIEW 字节（不截断多字节字符）。*out 为 NULL 表示没有草稿
 * （没给或全是空白）。返回 0；内存不足 CC_ERR_NOMEM（不能当成没有草稿）。 */
static int draft_preview(cc_arena *a, const char *draft, const char **out_p) {
    *out_p = NULL;
    char tmp[CC_VIEW_DRAFT_PREVIEW + 1];
    if (!cc_utf8_line_preview(draft, CC_VIEW_DRAFT_PREVIEW, tmp)) return 0;
    char *out = fault(&g_fail_draft) ? NULL : cc_arena_alloc(a, CC_VIEW_DRAFT_PREVIEW + 1);
    if (!out) return CC_ERR_NOMEM;
    memcpy(out, tmp, strlen(tmp) + 1);
    *out_p = out;
    return 0;
}

static bool has_str(cj_val *o, const char *k) { return cj_is_str(cj_obj_get(o, k)); }

/* 必须与 model.c 的 cc_json_chat / cc_json_message 必需字段保持一致（改那边的必需字段时同步这里，否则坏数据会被
 * 当成内存不足、整个装配失败；test_snap_r_required_fields 逐字段核对）。
 * model.c 的解码器只在不是对象或缺必需字符串字段时返回 false。必需字段都在却失败，只能是 arena 分配失败：
 * 这时整个装配按内存不足失败，不能把这一行当成“坏数据”跳过。 */
static bool chat_decodable(cj_val *v) { return cj_is_obj(v) && (has_str(v, "room_id") || has_str(v, "id")); }
static bool msg_decodable(cj_val *v) {
    return cj_is_obj(v) && (has_str(v, "id") || has_str(v, "message_id")) && has_str(v, "room_id") &&
           has_str(v, "sender_id");
}

/* 解析一段 JSON：内容不合法返回 NULL 且 *nomem = false；内存不足返回 NULL 且 *nomem = true。 */
static cj_doc *parse(const char *json, bool *nomem) {
    *nomem = false;
    if (!json) return NULL;
    cj_err err = {0, NULL};
    cj_doc *d = cj_read(json, strlen(json), &err);
    if (!d && err.msg == cj_err_nomem) *nomem = true;
    return d;
}

/* Rust char::is_whitespace（Unicode White_Space）：服务端 trim 用的集合 */
static bool rust_space(uint32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) ||
           c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

/* 整串是否只有 Rust 空白（不合法的 UTF-8 字节当作非空白） */
static bool rust_blank(const char *s, size_t n) {
    for (size_t i = 0; i < n;) {
        size_t k = cc_utf8_seq_len((const uint8_t *)s + i, n - i);
        if (!k) return false;
        const unsigned char *b = (const unsigned char *)s + i;
        uint32_t c = k == 1 ? b[0] : k == 2 ? (uint32_t)(b[0] & 0x1F) << 6 | (b[1] & 0x3F)
                   : k == 3 ? (uint32_t)(b[0] & 0x0F) << 12 | (uint32_t)(b[1] & 0x3F) << 6 | (b[2] & 0x3F)
                            : (uint32_t)(b[0] & 0x07) << 18 | (uint32_t)(b[1] & 0x3F) << 12 | (uint32_t)(b[2] & 0x3F) << 6 |
                                  (b[3] & 0x3F);
        if (!rust_space(c)) return false;
        i += k;
    }
    return true;
}

/* 服务端 summarize_message_parts 的同款摘要（api/src/handlers/message.rs）：文字原文，附件按类型占位，按段 join(" ")
 * （空文字段也算一段，前后照样加空格）；整串 trim 后为空（Unicode 空白）时 [消息]。没有 parts 时取 content。
 * arena 字符串，内存不足返回 NULL。 */
static const char *msg_summary(cc_arena *a, const cc_message *m) {
    size_t cap = 1;
    for (size_t i = 0; i < m->part_count; i++) cap += (m->parts[i].text ? strlen(m->parts[i].text) : 0) + 16;
    if (!m->part_count) cap += m->content ? strlen(m->content) : 0;
    char *out = cc_arena_alloc(a, cap + 16);
    if (!out) return NULL;
    size_t k = 0, nseg = 0;
    if (!m->part_count && m->content) {
        memcpy(out, m->content, strlen(m->content));
        k = strlen(m->content);
    }
    for (size_t i = 0; i < m->part_count; i++) {
        const cc_part *p = &m->parts[i];
        const char *seg = NULL;
        switch (p->type) {
        case CC_MSG_TEXT: seg = p->text; break;
        case CC_MSG_IMAGE: seg = "[图片]"; break;
        case CC_MSG_VIDEO: seg = "[视频]"; break;
        case CC_MSG_AUDIO: seg = "[语音]"; break;
        case CC_MSG_FILE: seg = "[文件]"; break;
        default: break;
        }
        if (!seg) continue;
        if (nseg++) out[k++] = ' ';
        memcpy(out + k, seg, strlen(seg));
        k += strlen(seg);
    }
    out[k] = 0;
    if (rust_blank(out, k)) memcpy(out, "[消息]", sizeof "[消息]");
    return out;
}

/* 待发预览：本地待发行（消息对象 JSON）→ 会话列表摘要。坏数据 *out 为 NULL 并返回 0；内存不足 CC_ERR_NOMEM。 */
static int pending_preview(cc_arena *a, const char *json, const cc_message_preview **out) {
    *out = NULL;
    if (!json) return 0;
    bool nomem = false;
    cj_doc *d = parse(json, &nomem);
    if (nomem) return CC_ERR_NOMEM;
    cj_val *root = cj_doc_get_root(d);
    cc_message m;
    if (!d || !cc_json_message(root, a, &m)) {
        bool oom = d && msg_decodable(root);
        cj_doc_free(d);
        return oom ? CC_ERR_NOMEM : 0;
    }
    cj_doc_free(d);
    cc_message_preview *p = cc_arena_alloc(a, sizeof *p);
    const char *sum = p ? msg_summary(a, &m) : NULL;
    if (!p || !sum) return CC_ERR_NOMEM;
    memset(p, 0, sizeof *p);
    p->id = m.id;
    p->content = sum;
    p->type = m.type;
    p->type_raw = m.type_raw;
    p->created_at = m.created_at;
    p->created_at_ms = m.created_at_ms;
    p->sender_id = m.sender_id;
    p->sender_username = m.sender_username;
    p->sender_nickname = m.sender_nickname;
    *out = p;
    return 0;
}

int cc_snap_chats_build(const cc_snap_chat_in *in, size_t n, const cc_snap_chats_meta *meta, cc_chat_list_view **out) {
    if (!out) return CC_ERR_INVALID;
    *out = NULL;
    if (n && !in) return CC_ERR_INVALID;
    if (n > SIZE_MAX / sizeof(cc_chat_row)) return CC_ERR_NOMEM;
    cc_arena *a = cc_arena_new();
    if (!a) return CC_ERR_NOMEM;
    snap_chats *s = cc_arena_alloc(a, sizeof *s);
    cc_chat_row *rows = n ? cc_arena_alloc(a, n * sizeof *rows) : NULL;
    if (!s || (n && !rows)) {
        cc_arena_free(a);
        return CC_ERR_NOMEM;
    }
    s->arena = a;
    s->refs = 1;
    cc_chat_list_view *v = &s->view;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        bool nomem = false;
        cj_doc *d = parse(in[i].json, &nomem);
        if (nomem) {
            cc_arena_free(a);
            return CC_ERR_NOMEM;
        }
        cc_chat_row *r = &rows[k];
        cj_val *root = cj_doc_get_root(d);
        if (!d || fault(&g_fail_decode) || !cc_json_chat(root, a, &r->chat)) {
            bool oom = d && chat_decodable(root);
            cj_doc_free(d);
            if (oom) {
                cc_arena_free(a);
                return CC_ERR_NOMEM;
            }
            v->skipped++;
            continue;
        }
        cj_doc_free(d);
        r->pos = in[i].pos;
        if (draft_preview(a, in[i].draft, &r->draft) != 0) {
            cc_arena_free(a);
            return CC_ERR_NOMEM;
        }
        r->last_delivery = in[i].last_delivery >= CC_DELIVERY_SENT && in[i].last_delivery <= CC_DELIVERY_UNCERTAIN
                               ? in[i].last_delivery
                               : CC_DELIVERY_SENT;
        if (pending_preview(a, in[i].pending_json, &r->pending) != 0) {
            cc_arena_free(a);
            return CC_ERR_NOMEM;
        }
        r->last_receipt = !r->pending && in[i].last_receipt >= CC_RECEIPT_NONE && in[i].last_receipt <= CC_RECEIPT_READ
                              ? in[i].last_receipt
                              : CC_RECEIPT_NONE;
        r->flags = in[i].flags & ~(uint32_t)CC_CHAT_ROW_DRAFT;
        if (r->draft) r->flags |= CC_CHAT_ROW_DRAFT;
        /* 已归档会话不计入 Dock/托盘总未读（与主会话列表及归档分组角标 0 保持一致） */
        if (!(r->flags & CC_CHAT_ROW_ARCHIVED)) {
            v->unread_total += r->chat.unread_count > 0 ? r->chat.unread_count : 0;
            if (!r->chat.is_muted) v->unread_unmuted += r->chat.unread_count > 0 ? r->chat.unread_count : 0;
            if (r->chat.unread_count > 0 || r->chat.marked_unread) v->unread_chats++;
        }
        k++;
    }
    v->rows = k ? rows : NULL;
    v->count = k;
    if (meta) {
        v->source = meta->source;
        v->flags = meta->flags;
        v->error = meta->error;
        v->validated_at_ms = meta->validated_at_ms;
        if (meta->folders_json) {
            v->folders_json = cc_arena_strdup(a, meta->folders_json);
            if (!v->folders_json) {
                cc_arena_free(a);
                return CC_ERR_NOMEM;
            }
        }
    }
    AT_INC(&g_live);
    *out = v;
    return 0;
}

/* sort_us 为 0 时是否回落到 created_at：只给公开的夹具构造用。核心路径照搬 db 的排序键（db 只按 created_at 算，
 * 没有 created_at 的行键为 0）：回落会让快照的 sort_us 与库里的键不一致，破坏“按 (sort_us, id) 升序”和翻页游标 */
static int timeline_build(const char *room_id, const cc_snap_msg_in *in, size_t n, const cc_snap_timeline_meta *meta,
                          bool sort_fallback, cc_timeline_view **out);

int cc_snap_timeline_build(const char *room_id, const cc_snap_msg_in *in, size_t n, const cc_snap_timeline_meta *meta,
                           cc_timeline_view **out) {
    return timeline_build(room_id, in, n, meta, false, out);
}

static int timeline_build(const char *room_id, const cc_snap_msg_in *in, size_t n, const cc_snap_timeline_meta *meta,
                          bool sort_fallback, cc_timeline_view **out) {
    if (!out) return CC_ERR_INVALID;
    *out = NULL;
    if (!room_id || !*room_id || strlen(room_id) > CC_DB_ID_MAX || (n && !in)) return CC_ERR_INVALID;
    if (n > SIZE_MAX / sizeof(cc_timeline_item)) return CC_ERR_NOMEM;
    cc_arena *a = cc_arena_new();
    if (!a) return CC_ERR_NOMEM;
    snap_tl *s = cc_arena_alloc(a, sizeof *s);
    cc_timeline_item *items = n ? cc_arena_alloc(a, n * sizeof *items) : NULL;
    char *rid = cc_arena_strdup(a, room_id);
    if (!s || (n && !items) || !rid) {
        cc_arena_free(a);
        return CC_ERR_NOMEM;
    }
    s->arena = a;
    s->refs = 1;
    cc_timeline_view *v = &s->view;
    v->room_id = rid;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        bool nomem = false;
        cj_doc *d = parse(in[i].json, &nomem);
        if (nomem) {
            cc_arena_free(a);
            return CC_ERR_NOMEM;
        }
        cc_timeline_item *it = &items[k];
        cj_val *root = cj_doc_get_root(d);
        if (!d || fault(&g_fail_decode) || !cc_json_message(root, a, &it->msg)) {
            bool oom = d && msg_decodable(root);
            cj_doc_free(d);
            if (oom) {
                cc_arena_free(a);
                return CC_ERR_NOMEM;
            }
            v->skipped++;
            continue;
        }
        cj_doc_free(d);
        it->sort_us = in[i].sort_us || !sort_fallback ? in[i].sort_us : it->msg.created_at_ms * 1000;
        it->delivery = in[i].delivery;
        it->flags = in[i].flags;
        if (in[i].local_id) {
            it->local_id = cc_arena_strdup(a, in[i].local_id);
            if (!it->local_id) {
                cc_arena_free(a);
                return CC_ERR_NOMEM;
            }
        }
        if (it->delivery != CC_DELIVERY_SENT) v->pending++;
        k++;
    }
    v->items = k ? items : NULL;
    v->count = k;
    if (meta) {
        v->source = meta->source;
        v->flags = meta->flags;
        v->error = meta->error;
        v->validated_at_ms = meta->validated_at_ms;
        v->has_more_before = meta->has_more_before;
        v->has_more_after = meta->has_more_after;
        if (meta->anchor_id) {
            v->anchor_id = cc_arena_strdup(a, meta->anchor_id);
            if (!v->anchor_id) {
                cc_arena_free(a);
                return CC_ERR_NOMEM;
            }
        }
    }
    AT_INC(&g_live);
    *out = v;
    return 0;
}

/* ---------------------------------------------------------------- 集线器 */

struct cc_snap_hub {
    cc_mutex mu;
    uint64_t gen;       /* 全局代号：只在 mu 内递增，原子写；任何线程可无锁原子读 */
    uint64_t chats_gen; /* 会话列表槽的代号（同上） */
    uint64_t reset_gen; /* 最近一次重置时的代号（受 mu 保护） */
    snap_chats *chats;  /* 受 mu 保护 */
    struct {
        snap_tl *snap;   /* NULL 为空槽；键是 snap->view.room_id */
        uint64_t used;   /* 最近发布、acquire 或读代号的时刻（tick），淘汰用 */
        bool prev_held;  /* 替换时上一版仍被读方持有，之后还没人 acquire 新版（读方大概率马上来取） */
        bool cache_only; /* true = 仅由异步本地缓存预显填入，尚未被权威时间线覆盖 */
    } tl[CC_SNAP_TIMELINES];
    uint64_t tick;
    /* 关闭或淘汰过的会话及其代号（环形，最近 CC_SNAP_GONE 个）；挤出环的取最大代号合并进 gone_floor。受 mu 保护 */
    struct {
        char *room_id;
        uint64_t gen;
    } gone[CC_SNAP_GONE];
    int gone_next;
    uint64_t gone_floor;
    void (*notify)(void *);
    void *user;
};

cc_snap_hub *cc_snap_hub_new(void (*notify)(void *), void *user) {
    cc_snap_hub *h = calloc(1, sizeof *h);
    if (!h) return NULL;
    cc_mutex_init(&h->mu);
    h->notify = notify;
    h->user = user;
    return h;
}

void cc_snap_hub_free(cc_snap_hub *h) {
    if (!h) return;
    cc_chat_list_release(h->chats ? &h->chats->view : NULL);
    for (int i = 0; i < CC_SNAP_TIMELINES; i++)
        if (h->tl[i].snap) cc_timeline_release(&h->tl[i].snap->view);
    for (int i = 0; i < CC_SNAP_GONE; i++) free(h->gone[i].room_id);
    cc_mutex_destroy(&h->mu);
    free(h);
}

uint64_t cc_snap_hub_gen(cc_snap_hub *h) { return h ? AT_LOAD_U64(&h->gen) : 0; }

/* 持 mu 调用：下一个全局代号，先不公布（子代号要先写好，见 publish_gen） */
static uint64_t peek_gen(cc_snap_hub *h) { return AT_LOAD_U64(&h->gen) + 1; }

/* 持 mu 调用：公布全局代号。必须在写完对应的子代号（chats_gen 等）之后：界面无锁地先读全局代号、再读子代号，
 * 看到新的全局代号时子代号一定也是新的（release / acquire）；反过来会在两次写入之间读到“全局新、子旧”，
 * 界面记下新全局代号后就再也不会去取这份列表（T087 复核 M-1，压测复现） */
static void publish_gen(cc_snap_hub *h, uint64_t g) { AT_STORE_U64(&h->gen, g); }

/* 持 mu 调用：不涉及无锁子代号的场合（时间线代号在锁内读） */
static uint64_t next_gen(cc_snap_hub *h) {
    uint64_t g = AT_LOAD_U64(&h->gen) + 1;
    AT_STORE_U64(&h->gen, g);
    return g;
}

static void notify(cc_snap_hub *h) {
    if (h->notify) h->notify(h->user);
}

void cc_snap_hub_reset(cc_snap_hub *h) {
    if (!h) return;
    snap_tl *old_tl[CC_SNAP_TIMELINES];
    cc_mutex_lock(&h->mu);
    snap_chats *old = h->chats;
    h->chats = NULL;
    for (int i = 0; i < CC_SNAP_TIMELINES; i++) {
        old_tl[i] = h->tl[i].snap;
        h->tl[i].snap = NULL;
        h->tl[i].used = 0;
        h->tl[i].prev_held = false;
        h->tl[i].cache_only = false;
    }
    for (int i = 0; i < CC_SNAP_GONE; i++) { /* reset_gen 已覆盖这些记录 */
        free(h->gone[i].room_id);
        h->gone[i].room_id = NULL;
        h->gone[i].gen = 0;
    }
    h->gone_floor = 0;
    uint64_t rg = peek_gen(h);
    h->reset_gen = rg;
    AT_STORE_U64(&h->chats_gen, 0);
    publish_gen(h, rg);
    cc_mutex_unlock(&h->mu);
    cc_chat_list_release(old ? &old->view : NULL);
    for (int i = 0; i < CC_SNAP_TIMELINES; i++)
        if (old_tl[i]) cc_timeline_release(&old_tl[i]->view);
    notify(h);
}

/* 持 mu 调用：base 之后该槽发布过（cur > base）或 hub 重置过，本次作废 */
static bool stale(cc_snap_hub *h, uint64_t cur, uint64_t base) {
    return base != CC_SNAP_ANY && (cur > base || h->reset_gen > base);
}

uint64_t cc_snap_chats_publish(cc_snap_hub *h, cc_chat_list_view *v, uint64_t base) {
    if (!v) return 0;
    if (!h) {
        cc_chat_list_release(v);
        return 0;
    }
    snap_chats *s = (snap_chats *)(void *)v;
    cc_mutex_lock(&h->mu);
    if (stale(h, AT_LOAD_U64(&h->chats_gen), base)) {
        cc_mutex_unlock(&h->mu);
        cc_chat_list_release(v);
        return 0;
    }
    snap_chats *old = h->chats;
    uint64_t g = peek_gen(h);
    v->generation = g; /* 发布前写好：读方只能经 mu 拿到指针 */
    h->chats = s;
    AT_STORE_U64(&h->chats_gen, g);
    publish_gen(h, g);
    cc_mutex_unlock(&h->mu);
    cc_chat_list_release(old ? &old->view : NULL);
    notify(h);
    return g;
}

const cc_chat_list_view *cc_snap_chats_acquire(cc_snap_hub *h) {
    if (!h) return NULL;
    cc_mutex_lock(&h->mu);
    snap_chats *s = h->chats;
    if (s) AT_INC(&s->refs);
    cc_mutex_unlock(&h->mu);
    return s ? &s->view : NULL;
}

uint64_t cc_snap_chats_gen(cc_snap_hub *h) { return h ? AT_LOAD_U64(&h->chats_gen) : 0; }

/* 持 mu 调用 */
static int tl_find(cc_snap_hub *h, const char *room_id) {
    if (!room_id) return -1;
    for (int i = 0; i < CC_SNAP_TIMELINES; i++)
        if (h->tl[i].snap && strcmp(h->tl[i].snap->view.room_id, room_id) == 0) return i;
    return -1;
}

static long refs_of(snap_tl *t) {
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(&t->refs, __ATOMIC_ACQUIRE);
#else
    return _InterlockedCompareExchange((volatile long *)&t->refs, 0, 0);
#endif
}

/* 持 mu 调用：记下会话被关闭或淘汰时的代号 */
static void gone_add(cc_snap_hub *h, const char *room_id, uint64_t gen) {
    for (int i = 0; i < CC_SNAP_GONE; i++)
        if (h->gone[i].room_id && strcmp(h->gone[i].room_id, room_id) == 0) {
            h->gone[i].gen = gen;
            return;
        }
    int i = h->gone_next;
    h->gone_next = (i + 1) % CC_SNAP_GONE;
    if (h->gone[i].room_id && h->gone[i].gen > h->gone_floor) h->gone_floor = h->gone[i].gen;
    free(h->gone[i].room_id);
    h->gone[i].room_id = NULL;
    size_t n = strlen(room_id);
    char *copy = malloc(n + 1);
    if (!copy) { /* 记不下：保守地当作所有不在环里的会话都在此时关闭过 */
        h->gone_floor = gen;
        h->gone[i].gen = 0;
        return;
    }
    memcpy(copy, room_id, n + 1);
    h->gone[i].room_id = copy;
    h->gone[i].gen = gen;
}

/* 持 mu 调用：该会话最近一次被关闭或淘汰的代号（没有记录时为环外下界） */
static uint64_t gone_gen(cc_snap_hub *h, const char *room_id) {
    for (int i = 0; i < CC_SNAP_GONE; i++)
        if (h->gone[i].room_id && strcmp(h->gone[i].room_id, room_id) == 0) return h->gone[i].gen;
    return h->gone_floor;
}

/* 持 mu 调用：读方持有该槽（当前版引用数 > 1，或上一版被持有且还没取新版） */
static bool tl_held(cc_snap_hub *h, int i) { return h->tl[i].prev_held || refs_of(h->tl[i].snap) > 1; }

static uint64_t timeline_publish_ex(cc_snap_hub *h, cc_timeline_view *v, uint64_t base, bool precache) {
    if (!v) return 0;
    if (!h) {
        cc_timeline_release(v);
        return 0;
    }
    snap_tl *s = (snap_tl *)(void *)v;
    cc_mutex_lock(&h->mu);
    int i = tl_find(h, v->room_id);
    if (precache && i >= 0 && !h->tl[i].cache_only) {
        /* 权威时间线（LOADING / SERVER）已发布：异步缓存预显绝不覆盖、也不推高槽位代号 */
        cc_mutex_unlock(&h->mu);
        cc_timeline_release(v);
        return 0;
    }
    /* 有槽且非 cache_only：比该槽代号；空槽或仅有异步缓存预显时比最近关闭/淘汰代号：
     * 避免并发的 cache_worker 预显把主 worker 正在拉取的服务端页判成过期并静默丢弃。 */
    uint64_t cur = (i >= 0 && (precache || !h->tl[i].cache_only)) ? h->tl[i].snap->view.generation : gone_gen(h, v->room_id);
    if (stale(h, cur, base)) {
        cc_mutex_unlock(&h->mu);
        cc_timeline_release(v);
        return 0;
    }
    uint64_t g = next_gen(h);
    snap_tl *old = NULL;
    bool prev_held = false;
    if (i >= 0) {
        old = h->tl[i].snap;
        prev_held = h->tl[i].prev_held || refs_of(old) > 1; /* 连续替换两次：上一次记下的“持有”不能丢 */
    } else { /* 空槽优先；否则在没被持有的槽里挑最久未用的，都被持有时在全部里挑 */
        int pick = -1, pick_any = 0;
        for (int j = 0; j < CC_SNAP_TIMELINES; j++) {
            if (!h->tl[j].snap) {
                pick = j;
                break;
            }
            if (h->tl[j].used < h->tl[pick_any].used) pick_any = j;
            if (!tl_held(h, j) && (pick < 0 || h->tl[j].used < h->tl[pick].used)) pick = j;
        }
        i = pick >= 0 ? pick : pick_any;
        old = h->tl[i].snap;
        if (old) gone_add(h, old->view.room_id, g);
    }
    v->generation = g;
    h->tl[i].snap = s;
    h->tl[i].used = ++h->tick;
    h->tl[i].prev_held = prev_held;
    h->tl[i].cache_only = precache;
    cc_mutex_unlock(&h->mu);
    if (old) cc_timeline_release(&old->view);
    notify(h);
    return g;
}

uint64_t cc_snap_timeline_publish(cc_snap_hub *h, cc_timeline_view *v, uint64_t base) {
    return timeline_publish_ex(h, v, base, false);
}

const cc_timeline_view *cc_snap_timeline_acquire(cc_snap_hub *h, const char *room_id) {
    if (!h) return NULL;
    cc_mutex_lock(&h->mu);
    int i = tl_find(h, room_id);
    snap_tl *s = i >= 0 ? h->tl[i].snap : NULL;
    if (s) {
        AT_INC(&s->refs);
        h->tl[i].used = ++h->tick;
        h->tl[i].prev_held = false; /* 读方已取到新版：之后看当前版的引用数 */
    }
    cc_mutex_unlock(&h->mu);
    return s ? &s->view : NULL;
}

uint64_t cc_snap_timeline_gen(cc_snap_hub *h, const char *room_id) {
    if (!h) return 0;
    cc_mutex_lock(&h->mu);
    int i = tl_find(h, room_id);
    uint64_t g = 0;
    if (i >= 0) {
        g = h->tl[i].snap->view.generation;
        h->tl[i].used = ++h->tick; /* 界面每帧读正在看的会话的代号：算“用过”，不被 LRU 淘汰 */
    }
    cc_mutex_unlock(&h->mu);
    return g;
}

void cc_snap_timeline_drop(cc_snap_hub *h, const char *room_id) {
    if (!h) return;
    cc_mutex_lock(&h->mu);
    int i = tl_find(h, room_id);
    snap_tl *old = i >= 0 ? h->tl[i].snap : NULL;
    if (old) {
        h->tl[i].snap = NULL;
        h->tl[i].used = 0;
        h->tl[i].prev_held = false;
        h->tl[i].cache_only = false;
        gone_add(h, old->view.room_id, next_gen(h));
    } else if (room_id && *room_id) {
        /* 还没有槽也记下（T081 复核）：关闭前已开始、还没发布的命令（base 早于此刻）晚到的发布同样作废，不把关掉的会话放回来 */
        gone_add(h, room_id, next_gen(h));
    }
    cc_mutex_unlock(&h->mu);
    if (!old) return;
    cc_timeline_release(&old->view);
    notify(h);
}

/* ---------------------------------------------------------------- 从账号本地数据装配 */

int cc_snap_load_chats(cc_snap_hub *h, cc_db *db, uint64_t base, cc_snap_load_result *res) {
    if (res) memset(res, 0, sizeof *res);
    if (!h || !db) return CC_ERR_INVALID;
    cc_db_chat *rows = NULL;
    size_t n = 0;
    int64_t validated = 0;
    int rc = cc_db_chats_load(db, &rows, &n, &validated);
    if (rc != 0) return rc;
    cc_snap_chat_in *in = n ? calloc(n, sizeof *in) : NULL;
    char **drafts = n ? calloc(n, sizeof *drafts) : NULL;
    if (n && (!in || !drafts)) {
        free(in);
        free(drafts);
        cc_db_chats_free(rows, n);
        return CC_ERR_NOMEM;
    }
    for (size_t i = 0; i < n; i++) {
        in[i].json = rows[i].json;
        in[i].pos = rows[i].pos;
        drafts[i] = cc_db_draft_preview(db, rows[i].room_id); /* 内存镜像里的摘要，不读盘、不复制全文 */
        in[i].draft = drafts[i];
    }
    cc_snap_chats_meta meta = {CC_VIEW_SRC_CACHE, CC_VIEW_STALE, 0, validated, NULL};
    cc_chat_list_view *v = NULL;
    rc = cc_snap_chats_build(in, n, &meta, &v);
    for (size_t i = 0; i < n; i++) free(drafts[i]);
    free(drafts);
    free(in);
    cc_db_chats_free(rows, n);
    if (rc != 0) return rc;
    if (res) {
        res->count = v->count;
        res->skipped = v->skipped;
    }
    uint64_t g = cc_snap_chats_publish(h, v, base); /* 交出引用：之后不再读 v */
    if (res) res->gen = g;
    return 0;
}

static int load_timeline_ex(cc_snap_hub *h, cc_db *db, const char *room_id, size_t limit, uint64_t base, bool precache,
                            cc_snap_load_result *res) {
    if (res) memset(res, 0, sizeof *res);
    if (!h || !db || !room_id || !*room_id) return CC_ERR_INVALID;
    if (limit == 0) limit = 50;
    if (limit > CC_DB_MAX_MSGS) limit = CC_DB_MAX_MSGS;
    cc_db_msg *rows = NULL;
    size_t n = 0;
    cc_db_room_info info;
    memset(&info, 0, sizeof info);
    int rc = cc_db_msgs_latest(db, room_id, limit, &rows, &n, &info);
    if (rc != 0) return rc;
    if (precache && n == 0) {
        /* 未缓存的会话本地没有可预显内容：不发布空 CACHE 快照，交由主 worker 的 LOADING -> SERVER 接管 */
        cc_db_msgs_free(rows, n);
        return 0;
    }
    cc_snap_msg_in *in = n ? calloc(n, sizeof *in) : NULL;
    if (n && !in) {
        cc_db_msgs_free(rows, n);
        return CC_ERR_NOMEM;
    }
    for (size_t i = 0; i < n; i++) {
        in[i].json = rows[i].json;
        in[i].sort_us = rows[i].sort_us;
        in[i].delivery = rows[i].state; /* CC_DB_* 与 CC_DELIVERY_* 取值相同 */
        in[i].local_id = rows[i].local_id;
    }
    cc_snap_timeline_meta meta;
    memset(&meta, 0, sizeof meta);
    meta.source = CC_VIEW_SRC_CACHE;
    meta.flags = CC_VIEW_STALE;
    meta.validated_at_ms = info.validated_at_ms;
    /* 窗口只取最新 limit 条：缓存里还有更早的（缓存行数多于取到的）时也算“还有更早的”，否则界面看不到本地更早的消息 */
    meta.has_more_before = info.has_more || info.confirmed + info.pending > n;
    cc_timeline_view *v = NULL;
    rc = cc_snap_timeline_build(room_id, in, n, &meta, &v);
    free(in);
    cc_db_msgs_free(rows, n);
    if (rc != 0) return rc;
    if (res) {
        res->count = v->count;
        res->skipped = v->skipped;
    }
    uint64_t g = timeline_publish_ex(h, v, base, precache);
    if (res) res->gen = g;
    return 0;
}

int cc_snap_load_timeline(cc_snap_hub *h, cc_db *db, const char *room_id, size_t limit, uint64_t base,
                          cc_snap_load_result *res) {
    return load_timeline_ex(h, db, room_id, limit, base, false, res);
}

int cc_snap_load_timeline_precache(cc_snap_hub *h, cc_db *db, const char *room_id, size_t limit, uint64_t base,
                                   cc_snap_load_result *res) {
    return load_timeline_ex(h, db, room_id, limit, base, true, res);
}

/* CC_DB_* 与 CC_DELIVERY_* 必须一致 */
typedef char cc_snap_delivery_check[(CC_DB_SENT == CC_DELIVERY_SENT && CC_DB_SENDING == CC_DELIVERY_SENDING &&
                                     CC_DB_FAILED == CC_DELIVERY_FAILED && CC_DB_UNCERTAIN == CC_DELIVERY_UNCERTAIN)
                                        ? 1
                                        : -1];

/* ---------------------------------------------------------------- 公开的夹具构造（chatly_core.h） */

int cc_chat_list_view_create(const cc_chat_row_in *rows, size_t n, const cc_chat_list_meta *meta, uint64_t generation,
                             const cc_chat_list_view **out) {
    if (!out || !generation) return CC_ERR_INVALID; /* 0 对外表示“没有快照” */
    cc_chat_list_view *v = NULL;
    int rc = cc_snap_chats_build(rows, n, meta, &v);
    if (v) v->generation = generation; /* 还没交给任何人：可以写 */
    *out = v;
    return rc;
}

int cc_timeline_view_create(const char *room_id, const cc_timeline_item_in *items, size_t n, const cc_timeline_meta *meta,
                            uint64_t generation, const cc_timeline_view **out) {
    if (!out || !generation) return CC_ERR_INVALID; /* 0 对外表示“没有快照” */
    cc_timeline_view *v = NULL;
    int rc = timeline_build(room_id, items, n, meta, true, &v);
    if (v) v->generation = generation;
    *out = v;
    return rc;
}
