/* 假核心：JSON 夹具 → 服务端形状的 JSON 行 → 核心公开的快照构造接口（cc_chat_list_view_create /
 * cc_timeline_view_create）；命令在内存里模拟。说明见 fake_core.h，文件划分见 fake_core_internal.h。
 *
 * 夹具里的 chat / message 对象原样保留（DOM），装配快照时写回 JSON，只覆盖会变的字段
 * （会话：unread_count、is_muted、last_message；消息：status、reactions），运行中新产生的消息整条由字段写出。 */
#include "fake_core_internal.h"

/* ------------------------------------------------------------------ 字符串池（随假核心释放） */

void *fki_pool_alloc(fake_core *fk, size_t n) {
    pool_blk *b = calloc(1, sizeof(pool_blk) + n);
    if (!b) return NULL;
    b->next = fk->pool;
    fk->pool = b;
    return b + 1;
}
const char *fki_pool_strdup(fake_core *fk, const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *o = fki_pool_alloc(fk, n + 1);
    if (o) memcpy(o, s, n + 1);
    return o;
}

/* ------------------------------------------------------------------ JSON 写出 */


void fki_sb_putn(sb *b, const char *s, size_t n) {
    if (b->oom) return;
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 1024;
        while (cap < b->n + n + 1) cap *= 2;
        char *np = realloc(b->p, cap);
        if (!np) { b->oom = true; return; }
        b->p = np;
        b->cap = cap;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}
void fki_sb_put(sb *b, const char *s) { fki_sb_putn(b, s, strlen(s)); }

void fki_sb_qstr(sb *b, const char *s) {
    fki_sb_put(b, "\"");
    for (const unsigned char *q = (const unsigned char *)s; *q; q++) {
        char esc[8];
        if (*q == '"') fki_sb_put(b, "\\\"");
        else if (*q == '\\') fki_sb_put(b, "\\\\");
        else if (*q < 0x20) { snprintf(esc, sizeof esc, "\\u%04x", *q); fki_sb_put(b, esc); }
        else fki_sb_putn(b, (const char *)q, 1);
    }
    fki_sb_put(b, "\"");
}

static void sb_value(sb *b, const jl_val *v) {
    char num[64];
    switch (v ? v->type : JL_NULL) {
    case JL_NULL: fki_sb_put(b, "null"); break;
    case JL_BOOL: fki_sb_put(b, v->b ? "true" : "false"); break;
    case JL_NUM:
        if (v->num == (double)(long long)v->num) snprintf(num, sizeof num, "%lld", (long long)v->num);
        else snprintf(num, sizeof num, "%.17g", v->num);
        fki_sb_put(b, num);
        break;
    case JL_STR: fki_sb_qstr(b, v->str); break;
    case JL_ARR:
        fki_sb_put(b, "[");
        for (size_t i = 0; i < v->len; i++) { if (i) fki_sb_put(b, ","); sb_value(b, v->items[i]); }
        fki_sb_put(b, "]");
        break;
    case JL_OBJ:
        fki_sb_put(b, "{");
        for (size_t i = 0; i < v->len; i++) {
            if (i) fki_sb_put(b, ",");
            fki_sb_qstr(b, v->keys[i]);
            fki_sb_put(b, ":");
            sb_value(b, v->items[i]);
        }
        fki_sb_put(b, "}");
        break;
    }
}

/* 对象写出：先写 node 里除 skip 之外的键，再由调用方追加覆盖字段（以逗号开头的 kv 系列函数） */
static bool sb_obj_begin(sb *b, const jl_val *node, const char *const *skip) {
    fki_sb_put(b, "{");
    bool any = false;
    for (size_t i = 0; node && node->type == JL_OBJ && i < node->len; i++) {
        bool skipped = false;
        for (const char *const *s = skip; s && *s; s++)
            if (strcmp(*s, node->keys[i]) == 0) skipped = true;
        if (skipped) continue;
        if (any) fki_sb_put(b, ",");
        fki_sb_qstr(b, node->keys[i]);
        fki_sb_put(b, ":");
        sb_value(b, node->items[i]);
        any = true;
    }
    return any;
}
void fki_sb_key(sb *b, bool *any, const char *k) {
    if (*any) fki_sb_put(b, ",");
    *any = true;
    fki_sb_qstr(b, k);
    fki_sb_put(b, ":");
}
void fki_kv_str(sb *b, bool *any, const char *k, const char *v) {
    if (!v) return;
    fki_sb_key(b, any, k);
    fki_sb_qstr(b, v);
}
void fki_kv_int(sb *b, bool *any, const char *k, long long v) {
    char num[32];
    snprintf(num, sizeof num, "%lld", v);
    fki_sb_key(b, any, k);
    fki_sb_put(b, num);
}
void fki_kv_bool(sb *b, bool *any, const char *k, bool v) {
    fki_sb_key(b, any, k);
    fki_sb_put(b, v ? "true" : "false");
}

static void write_chat(sb *b, const fk_chat *c) {
    static const char *const skip[] = { "unread_count", "is_muted", "last_message", "is_pinned", "marked_unread",
                                        "notification_settings", "muted_until", "translate_mode", "translate_peer_lang",
                                        "unread_mention_count", "first_unread_mention_message_id", NULL };
    bool any = sb_obj_begin(b, c->node, skip);
    fki_kv_int(b, &any, "unread_count", c->unread);
    fki_kv_int(b, &any, "unread_mention_count", c->mention_n);   /* 024：同服务端，没有时 0 / null */
    fki_sb_key(b, &any, "first_unread_mention_message_id");
    if (c->mention_first[0]) fki_sb_qstr(b, c->mention_first);
    else fki_sb_put(b, "null");
    fki_kv_int(b, &any, "notification_settings", c->notify_mode);
    fki_kv_int(b, &any, "translate_mode", c->translate_mode);
    if (c->translate_peer[0]) fki_kv_str(b, &any, "translate_peer_lang", c->translate_peer);
    fki_kv_bool(b, &any, "is_muted", c->muted);
    if (c->muted && c->muted_until_ms > 0) {
        char iso[40];
        fki_iso_from_ms(c->muted_until_ms, iso, sizeof iso);
        fki_kv_str(b, &any, "muted_until", iso);
    }
    fki_kv_bool(b, &any, "is_pinned", c->pinned);
    fki_kv_bool(b, &any, "marked_unread", c->marked_unread);
    if (c->has_last) {
        fki_sb_key(b, &any, "last_message");
        bool a2 = false;
        fki_sb_put(b, "{");
        fki_kv_str(b, &a2, "id", c->last.id);
        fki_kv_str(b, &a2, "content", c->last.content);
        fki_kv_str(b, &a2, "message_type", c->last.type_raw);
        fki_kv_str(b, &a2, "created_at", c->last.created_at);
        fki_kv_str(b, &a2, "sender_id", c->last.sender_id);
        fki_kv_str(b, &a2, "sender_nickname", c->last.sender_nickname);
        fki_sb_put(b, "}");
    }
    fki_sb_put(b, "}");
}

void fki_write_msg(sb *b, const fk_chat *c, const fk_msg *m) {
    static const char *const skip[] = { "status", "reactions", "content", "is_deleted", "deleted_reason", "recalled_by_admin", "is_edited",
                                        "is_pinned", "favorited", "reads", NULL };
    bool any = sb_obj_begin(b, m->node, skip);
    if (!m->node) {
        fki_kv_str(b, &any, "id", m->id);
        fki_kv_str(b, &any, "room_id", c->room_id);
        fki_kv_str(b, &any, "sender_id", m->sender_id);
        fki_kv_str(b, &any, "sender_nickname", m->sender_nickname);
        fki_kv_str(b, &any, "message_type", m->type_raw ? m->type_raw : "text");
        fki_kv_str(b, &any, "created_at", m->created_at);
        if (m->parts) {
            fki_sb_key(b, &any, "parts");
            sb_value(b, m->parts);
        }
    }
    if (m->parts_raw) {
        fki_sb_key(b, &any, "parts");
        fki_sb_put(b, m->parts_raw);
    }
    if (m->fwd_id) {
        fki_sb_key(b, &any, "forward_message");
        bool a2 = false;
        fki_sb_put(b, "{");
        fki_kv_str(b, &a2, "message_id", m->fwd_id);
        fki_kv_str(b, &a2, "room_id", m->fwd_room);
        fki_kv_str(b, &a2, "sender_id", m->fwd_sender_id);
        fki_kv_str(b, &a2, "sender_nickname", m->fwd_sender_nick);
        fki_sb_put(b, "}");
    }
    if (m->q_id) {
        const fk_msg *q = NULL;   /* 被引用的还在本会话：按它当前的删除状态写（撤回后显示占位） */
        for (int i = 0; i < c->n && !q; i++)
            if (c->msgs[i].id && strcmp(c->msgs[i].id, m->q_id) == 0) q = &c->msgs[i];
        fki_sb_key(b, &any, "quoted_message");
        bool a2 = false;
        fki_sb_put(b, "{");
        fki_kv_str(b, &a2, "id", m->q_id);
        fki_kv_str(b, &a2, "sender_id", m->q_sender_id);
        fki_kv_str(b, &a2, "sender_nickname", m->q_sender_nick);
        fki_kv_str(b, &a2, "message_type", m->q_type ? m->q_type : "text");
        fki_kv_str(b, &a2, "content", q && q->deleted ? "" : m->q_content);
        if (!q || q->deleted) fki_kv_bool(b, &a2, "is_deleted", true);
        fki_sb_put(b, "}");
    }
    fki_kv_str(b, &any, "content", m->content);
    if (m->orig && m->orig[0]) fki_kv_str(b, &any, "original_text", m->orig);
    if (m->deleted) {
        fki_kv_bool(b, &any, "is_deleted", true);
        fki_kv_int(b, &any, "deleted_reason", m->del_reason);
        if (m->by_admin) fki_kv_bool(b, &any, "recalled_by_admin", true);
    }
    if (m->edited) fki_kv_bool(b, &any, "is_edited", true);
    fki_kv_str(b, &any, "status", m->status);
    if (m->pinned) fki_kv_bool(b, &any, "is_pinned", true);
    if (m->nreact && m->rx_loaded) {
        fki_sb_key(b, &any, "reactions");
        fki_sb_put(b, "[");
        for (int k = 0; k < m->nreact; k++) {
            bool a2 = false;
            fki_sb_put(b, k ? ",{" : "{");
            fki_kv_str(b, &a2, "reaction_key", m->reacts[k].key);
            fki_kv_int(b, &a2, "count", m->reacts[k].n);
            fki_kv_bool(b, &a2, "has_self", m->reacts[k].self);
            fki_sb_put(b, "}");
        }
        fki_sb_put(b, "]");
    }
    fki_sb_put(b, "}");
}

/* ------------------------------------------------------------------ 快照 */

fk_chat *fki_find_chat(fake_core *fk, const char *room) {
    if (!room) return NULL;
    for (int i = 0; i < fk->nchat; i++)
        if (strcmp(fk->chats[i].room_id, room) == 0) return &fk->chats[i];
    return NULL;
}
fk_msg *fki_find_msg(fk_chat *c, const char *id) {
    if (!c || !id) return NULL;
    for (int i = 0; i < c->n; i++)
        if (c->msgs[i].id && strcmp(c->msgs[i].id, id) == 0) return &c->msgs[i];
    return NULL;
}

/* 列表行的本机发送状态（同核心 cc_chat_row.last_delivery）：末条是本人的待发行时取它的状态，否则夹具给的 */
static int last_delivery_of(const fake_core *fk, const fk_chat *c) {
    if (c->n > 0) {
        const fk_msg *m = &c->msgs[c->n - 1];
        if (m->delivery != CC_DELIVERY_SENT && m->sender_id && fk->self_id && strcmp(m->sender_id, fk->self_id) == 0) return m->delivery;
    }
    return c->fix_delivery;
}

static bool last_is_out(const fake_core *fk, const fk_chat *c);
/* 待发预览（MessageResponse 形状）：末条是本人待发行时取它，否则取夹具末条（夹具 ui.last_status 为 pending / failed / uncertain） */
static void write_pending(sb *b, const fake_core *fk, const fk_chat *c) {
    const fk_msg *m = c->n > 0 ? &c->msgs[c->n - 1] : NULL;
    bool own = m && m->delivery != CC_DELIVERY_SENT && m->sender_id && fk->self_id && strcmp(m->sender_id, fk->self_id) == 0;
    bool any = false;
    fki_sb_put(b, "{");
    fki_kv_str(b, &any, "id", own ? m->id : "local-fixture");
    fki_kv_str(b, &any, "room_id", c->room_id);
    fki_kv_str(b, &any, "sender_id", fk->self_id ? fk->self_id : "me");
    fki_kv_str(b, &any, "content", own ? m->content : c->has_last ? c->last.content : "");
    fki_kv_str(b, &any, "message_type", "text");
    if (!own && c->has_last && c->last.created_at) fki_kv_str(b, &any, "created_at", c->last.created_at);
    fki_sb_put(b, "}");
}

/* 写出一组 JSON 行：所有行写进同一个缓冲区，offs 记每行起点（缓冲区扩容后再换成指针） */
static const cc_chat_list_view *build_list(fake_core *fk) {
    sb b = { 0 };
    size_t *offs = calloc(fk->nchat ? (size_t)fk->nchat : 1, sizeof(size_t));
    cc_chat_row_in *rows = calloc(fk->nchat ? (size_t)fk->nchat : 1, sizeof(cc_chat_row_in));
    size_t *poffs = calloc(fk->nchat ? (size_t)fk->nchat : 1, sizeof(size_t));
    int *src = calloc(fk->nchat ? (size_t)fk->nchat : 1, sizeof(int));
    const cc_chat_list_view *v = NULL;
    if (offs && rows && poffs && src) {
        for (int i = 0; i < fk->nchat; i++) {
            offs[i] = b.n;
            write_chat(&b, &fk->chats[i]);
            fki_sb_putn(&b, "", 1); /* 行之间留 0 */
        }
        if (!b.oom) {
            /* 同核心：未归档在前（置顶 → 其余，各自保持夹具顺序），已归档在后；已删除的聊天不出现。待发预览写在后面，
             * 缓冲区可能扩容：先记偏移，最后再换成指针 */
            int k = 0;
            for (int pass = 0; pass < 3; pass++)
                for (int i = 0; i < fk->nchat; i++) {
                    const fk_chat *c = &fk->chats[i];
                    if (c->removed) continue;
                    int want = c->archived ? 2 : c->pinned ? 0 : 1;
                    if (want != pass) continue;
                    src[k] = i;   /* JSON 指针最后再取（待发预览追加时缓冲区可能搬走） */
                    rows[k].pos = k;
                    rows[k].flags = (c->typing ? CC_CHAT_ROW_TYPING : 0) | (c->archived ? CC_CHAT_ROW_ARCHIVED : 0);
                    rows[k].draft = c->draft;   /* 快照只留首行摘要，DRAFT 位按摘要非空（同核心） */
                    rows[k].last_delivery = last_delivery_of(fk, c);
                    /* 022 T031：待发预览与本人末条的勾（同核心 cc_chat_row.pending / last_receipt） */
                    if (rows[k].last_delivery != CC_DELIVERY_SENT) {
                        poffs[k] = b.n + 1;   /* 0 表示没有；写在会话 JSON 之后 */
                        write_pending(&b, fk, c);
                        fki_sb_putn(&b, "", 1);
                    } else if (last_is_out(fk, c)) rows[k].last_receipt = c->last_status_ui == VM_ST_READ ? CC_RECEIPT_READ : CC_RECEIPT_SENT;
                    k++;
                }
            for (int i = 0; i < k && !b.oom; i++) {
                rows[i].json = b.p + offs[src[i]];
                if (poffs[i]) rows[i].pending_json = b.p + poffs[i] - 1;
            }
            cc_chat_list_meta meta = { CC_VIEW_SRC_CACHE, fk->list_flags, fk->list_error, 0, fk->folders_json };
            if (b.oom || cc_chat_list_view_create(rows, (size_t)k, &meta, fk->list_gen, &v) != CC_OK) v = NULL;
        }
    }
    free(offs);
    free(rows);
    free(poffs);
    free(src);
    free(b.p);
    return v;
}

static const cc_timeline_view *build_tl(fake_core *fk, fk_chat *c) {
    sb b = { 0 };
    /* 只装配窗口里的：start 之前的是“更早还有”，hidden_after 是定位窗口之后的，缓存阶段不含离线期间到的 offline_n 条 */
    int n = c->n - c->start - c->hidden_after - (c->cached ? c->offline_n : 0);
    if (n < 0) n = 0;
    size_t *offs = calloc(n > 0 ? (size_t)n : 1, sizeof(size_t));
    cc_timeline_item_in *items = calloc(n > 0 ? (size_t)n : 1, sizeof(cc_timeline_item_in));
    const cc_timeline_view *v = NULL;
    if (offs && items) {
        for (int i = 0; i < n; i++) {
            offs[i] = b.n;
            fki_write_msg(&b, c, &c->msgs[c->start + i]);
            fki_sb_putn(&b, "", 1);
        }
        if (!b.oom) {
            for (int i = 0; i < n; i++) {
                const fk_msg *m = &c->msgs[c->start + i];
                items[i].json = b.p + offs[i];
                items[i].delivery = m->delivery;
                items[i].local_id = m->lid ? m->lid : m->node || strncmp(m->id, "local-", 6) != 0 ? NULL : m->id;
            }
            uint32_t fl = (c->older_at > 0 ? CC_VIEW_LOADING_OLDER : 0u) | (c->newer_at > 0 ? CC_VIEW_LOADING_NEWER : 0u) |
                          (c->cached ? CC_VIEW_STALE | CC_VIEW_LOADING : 0u);
            cc_timeline_meta meta = { c->cached ? CC_VIEW_SRC_CACHE : CC_VIEW_SRC_SERVER, fl,
                                      c->older_req || c->newer_req ? 0 : c->tl_error, 0, c->start > 0, c->detached, NULL };
            if (cc_timeline_view_create(c->room_id, items, (size_t)n, &meta, c->tl_gen, &v) != CC_OK) v = NULL;
        }
    }
    free(offs);
    free(items);
    free(b.p);
    return v;
}

/* 改动后发布：代号递增（快照在 acquire 时按当前状态装配，代号原样写入） */
void fki_touch_list(fake_core *fk) { fk->list_gen = fk->views_gen = ++fk->counter; }
void fki_touch_tl(fake_core *fk, fk_chat *c) { c->tl_gen = fk->views_gen = ++fk->counter; }

/* ------------------------------------------------------------------ bridge_source 回调 */

static uint64_t s_views_gen(void *core) { return ((fake_core *)core)->views_gen; }
static uint64_t s_list_gen(void *core) { return ((fake_core *)core)->list_gen; }
static const cc_chat_list_view *s_list_acquire(void *core) { return build_list(core); }
static uint64_t s_tl_gen(void *core, const char *room) {
    fk_chat *c = fki_find_chat(core, room);
    return c ? c->tl_gen : 0;
}
static const cc_timeline_view *s_tl_acquire(void *core, const char *room) {
    fk_chat *c = fki_find_chat(core, room);
    return c ? build_tl(core, c) : NULL;
}

static void s_self(void *core, const char **id, const char **name) {
    fake_core *fk = core;
    *id = fk->self_id;
    *name = fk->self_name;
}
static void s_self_names(void *core, const char **username, const char **nickname) {
    fake_core *fk = core;
    *username = fk->self_username;
    *nickname = fk->self_name;
}
static bool s_chat_extra(void *core, const char *room, bridge_chat_extra *out) {
    fk_chat *c = fki_find_chat(core, room);
    if (!c) return false;
    *out = c->ui;
    return true;
}
static bool s_msg_extra(void *core, const char *room, const char *id, bridge_msg_extra *out) {
    fk_msg *m = fki_find_msg(fki_find_chat(core, room), id);
    if (!m) return false;
    *out = m->ui;
    return true;
}

static void clock_label(fake_core *fk, char *out, size_t cap) {
    int mins = fk->clock_start_min + (int)(fk->now / 60.0);
    snprintf(out, cap, "%02d:%02d", (mins / 60) % 24, mins % 60);
}

static fk_msg *push_msg(fk_chat *c) {
    if (c->n == c->cap) {
        int cap = c->cap ? c->cap * 2 : 16;
        fk_msg *nm = realloc(c->msgs, sizeof(fk_msg) * (size_t)cap);
        if (!nm) return NULL;
        c->msgs = nm;
        c->cap = cap;
    }
    fk_msg *m = &c->msgs[c->n++];
    memset(m, 0, sizeof *m);
    return m;
}

/* 运行中新产生的消息：本地 id + 演示时钟的时间标签 */
fk_msg *fki_push_new_msg(fake_core *fk, fk_chat *c) {
    fk_msg *m = push_msg(c);
    if (!m) return NULL;
    char buf[32];
    snprintf(buf, sizeof buf, "local-%d", ++fk->local_seq);
    m->id = fki_pool_strdup(fk, buf);
    clock_label(fk, buf, sizeof buf);
    m->ui.time = fki_pool_strdup(fk, buf);
    return m;
}

void fki_set_last(fk_chat *c, const fk_msg *m, const char *sender_nickname) {
    c->has_last = true;
    c->last.id = m->id;
    c->last.content = m->content;
    c->last.type_raw = "text";
    c->last.sender_id = m->sender_id;
    c->last.sender_nickname = sender_nickname;
    c->last.created_at = NULL;
    c->ui.last_time = m->ui.time;
    c->fix_delivery = CC_DELIVERY_SENT;
}

static int vm_status_of(const fk_msg *m) {
    if (m->delivery == CC_DELIVERY_SENDING) return VM_ST_PENDING;
    if (m->delivery == CC_DELIVERY_FAILED) return VM_ST_FAILED;
    if (m->delivery == CC_DELIVERY_UNCERTAIN) return VM_ST_UNCERTAIN;
    if (m->status && strcmp(m->status, "read") == 0) return VM_ST_READ;
    if (m->status && strcmp(m->status, "sent") == 0) return VM_ST_SENT;
    return VM_ST_NONE;
}

static bool last_is_out(const fake_core *fk, const fk_chat *c) {
    return c->has_last && c->last.sender_id && fk->self_id && strcmp(c->last.sender_id, fk->self_id) == 0;
}

/* ------------------------------------------------------------------ 列表操作、翻页、事件（022 T022 / T023） */

cc_req fki_push_event_ex(fake_core *fk, cc_req req, int type, int32_t code, const char *msg, const char *payload) {
    if (fk->npend < (int)(sizeof fk->pend / sizeof fk->pend[0])) {
        fk->pend[fk->npend].req = req;
        fk->pend[fk->npend].type = type;
        fk->pend[fk->npend].code = code;
        snprintf(fk->pend[fk->npend].msg, sizeof fk->pend[0].msg, "%s", msg ? msg : "");
        snprintf(fk->pend[fk->npend].payload, sizeof fk->pend[0].payload, "%s", payload ? payload : "");
        fk->npend++;
    }
    return req;
}
cc_req fki_push_event(fake_core *fk, cc_req req, int type, const char *payload) {
    return fki_push_event_ex(fk, req, type, type == CC_EV_FAILED ? CC_ERR_NETWORK : 0, "", payload);
}

static size_t s_poll_events(void *core, const cc_event **out) {
    fake_core *fk = core;
    int n = fk->npend;
    memcpy(fk->out, fk->pend, sizeof fk->pend[0] * (size_t)n);   /* 本次取走的在下一次取之前有效 */
    fk->npend = 0;
    for (int i = 0; i < n; i++) {
        memset(&fk->evs[i], 0, sizeof fk->evs[i]);
        fk->evs[i].kind = (uint32_t)fk->out[i].type;
        fk->evs[i].req = fk->out[i].req;
        fk->evs[i].code = fk->out[i].code;
        fk->evs[i].message = fk->out[i].msg;
        fk->evs[i].payload_json = fk->out[i].payload;
    }
    *out = fk->evs;
    return (size_t)n;
}

enum { RB_PIN, RB_ARCHIVE, RB_MUTE, RB_READ, RB_MARK };

/* 乐观生效：成功立即推 DONE；注入失败时 0.2 秒后撤回并推 FAILED（同核心：rolled_back） */
static cc_req list_op(fake_core *fk, fk_chat *c, int kind) {
    cc_req req = ++fk->next_req;
    if (fk->fail_ops > 0 && fk->nrollback < (int)(sizeof fk->rollback / sizeof fk->rollback[0])) {
        fk->fail_ops--;
        fk->rollback[fk->nrollback].kind = kind;
        fk->rollback[fk->nrollback].c = c;
        fk->rollback[fk->nrollback].at = fk->now + 0.2;
        fk->rollback[fk->nrollback].req = req;
        fk->nrollback++;
    } else {
        fki_push_event(fk, req, CC_EV_DONE, "{\"superseded\":false}");
    }
    fki_touch_list(fk);
    return req;
}

static void remember(fake_core *fk, fk_chat *c) {
    /* 记下改之前的状态（list_op 之前调用：rollback 数组的下一个空位） */
    int k = fk->nrollback;
    if (k >= (int)(sizeof fk->rollback / sizeof fk->rollback[0])) return;
    fk->rollback[k].old_pinned = c->pinned;
    fk->rollback[k].old_archived = c->archived;
    fk->rollback[k].old_marked = c->marked_unread;
    fk->rollback[k].old_muted = c->muted;
    fk->rollback[k].old_mode = c->notify_mode;
    fk->rollback[k].old_until = c->muted_until_ms;
    fk->rollback[k].old_unread = c->unread;
}

static cc_req s_set_muted(void *core, const char *room, bool muted) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return 0;
    remember(fk, c);
    c->muted = muted;
    c->muted_until_ms = 0;
    c->notify_mode = muted ? CC_NOTIFY_MUTED : CC_NOTIFY_ALL;
    return list_op(fk, c, RB_MUTE);
}
static cc_req s_set_notify_mode(void *core, const char *room, int mode, int64_t mute_seconds) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return 0;
    remember(fk, c);
    c->notify_mode = mode;
    c->muted = mode == CC_NOTIFY_MUTED;
    c->muted_until_ms = c->muted && mute_seconds > 0 ? fki_s_now_ms(fk) + mute_seconds * 1000 : 0;
    return list_op(fk, c, RB_MUTE);
}
static cc_req s_set_notify(void *core, const char *room, bool on) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return 0;
    c->ui.notify_off = !on;
    fki_touch_list(fk);
    return fki_push_event(fk, ++fk->next_req, CC_EV_DONE, "{}");
}
static cc_req s_set_pinned(void *core, const char *room, bool on) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return 0;
    remember(fk, c);
    c->pinned = on;
    return list_op(fk, c, RB_PIN);
}
static cc_req s_set_archived(void *core, const char *room, bool on) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return 0;
    remember(fk, c);
    c->archived = on;
    return list_op(fk, c, RB_ARCHIVE);
}
static cc_req s_mark_read(void *core, const char *room) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return 0;
    remember(fk, c);
    c->unread = 0;
    c->mention_n = 0;
    c->mention_first[0] = 0;
    c->marked_unread = false;
    c->ui.mention = false;
    return list_op(fk, c, RB_READ);
}
static cc_req s_read_all(void *core) {
    fake_core *fk = core;
    for (int i = 0; i < fk->nchat; i++) {
        fk->chats[i].unread = 0;
        fk->chats[i].mention_n = 0;
        fk->chats[i].mention_first[0] = 0;
        fk->chats[i].marked_unread = false;
        fk->chats[i].ui.mention = false;
    }
    fk->read_all_calls++;
    fki_touch_list(fk);
    return fki_push_event(fk, ++fk->next_req, CC_EV_DONE, "{}");
}
static cc_req s_set_marked_unread(void *core, const char *room, bool on) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return 0;
    remember(fk, c);
    c->marked_unread = on;
    return list_op(fk, c, RB_MARK);
}
static cc_req s_list_sync(void *core) {
    fake_core *fk = core;
    fk->sync_calls++;
    fk->list_flags &= ~(uint32_t)CC_VIEW_STALE;
    fk->list_error = 0;
    fki_touch_list(fk);
    if (fk->sync_fixes_mode && fk->send_ck == CC_SEND_DENY_MODE_UNKNOWN) {   /* 同步成功：取到设置，模式已知 */
        fk->send_ck = CC_SEND_OK;
        fki_push_event(fk, 0, CC_EV_CHAT_SETTINGS, "{}");
    }
    fki_push_event_ex(fk, 0, CC_EV_CHATS_SYNCED, 0, "", "{}");
    return fki_push_event(fk, ++fk->next_req, CC_EV_DONE, "{\"ok\":true}");
}

static void s_discard(void *core, const char *room, const char *id) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    fk_msg *m = fki_find_msg(c, id);
    if (!m || (m->delivery != CC_DELIVERY_FAILED && m->delivery != CC_DELIVERY_UNCERTAIN)) return;
    int i = (int)(m - c->msgs);
    memmove(&c->msgs[i], &c->msgs[i + 1], sizeof(fk_msg) * (size_t)(c->n - i - 1));
    c->n--;
    if (c->start > c->n) c->start = c->n;
    c->fix_delivery = CC_DELIVERY_SENT;   /* 夹具给的失败状态随丢弃消失 */
    fki_touch_tl(fk, c);
    fki_touch_list(fk);   /* 末条的发送状态可能变了 */
}

static cc_req s_load_older(void *core, const char *room) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || c->start <= 0) return 0;
    if (c->older_req) return c->older_req;   /* 同方向还在排队：返回它的请求号（同核心） */
    c->older_req = ++fk->next_req;
    c->older_at = fk->now + fk->older_delay;
    fki_touch_tl(fk, c);
    return c->older_req;
}

static cc_req s_load_newer(void *core, const char *room) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || !c->detached) return 0;
    if (c->newer_req) return c->newer_req;
    c->newer_req = ++fk->next_req;
    c->newer_at = fk->now + fk->older_delay;
    fki_touch_tl(fk, c);
    return c->newer_req;
}

/* 定位窗口回到最新：同核心异步（older_delay 后换成最新窗口）；已在最新处立即完成 */
static cc_req s_open_latest(void *core, const char *room) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return 0;
    if (!c->detached) return fki_push_event(fk, ++fk->next_req, CC_EV_DONE, "{}");
    if (!c->latest_req) {
        c->latest_req = ++fk->next_req;
        c->latest_at = fk->now + fk->older_delay;
    }
    return c->latest_req;
}

static int64_t s_read_peer_until(void *core, const char *room) {
    fk_chat *c = fki_find_chat((fake_core *)core, room);
    return c ? c->peer_until_us : 0;
}

/* 024：夹具消息是否 @ 了本人（mentioned_user_ids 含本人或 mention_all，发送者不是本人） */
static bool msg_hits_self(const fake_core *fk, const fk_msg *m) {
    if (!m->node || m->deleted) return false;
    const jl_val *ids = jl_get(m->node, "mentioned_user_ids");
    size_t n = jl_count(ids);
    const char **v = n ? calloc(n, sizeof *v) : NULL;
    size_t k = 0;
    for (size_t i = 0; v && i < n; i++) {
        const jl_val *e = jl_at(ids, i);
        if (e && e->type == JL_STR) v[k++] = e->str;
    }
    bool hit = cc_mention_hits(v, k, jl_bool(m->node, "mention_all", false), m->sender_id, fk->self_id);
    free(v);
    return hit;
}

static void s_read_update(void *core, const char *room, const cc_read_cond *cond) {
    fake_core *fk = core;
    fk->rd.calls++;
    if (!room) { fk->rd.room_null++; fk->rd.room[0] = 0; return; }
    fk->rd.room_set++;
    snprintf(fk->rd.room, sizeof fk->rd.room, "%s", room);
    fk->rd.active = cond && cond->window_active;
    fk->rd.visible = cond && cond->visible;
    fk->rd.context = cond && cond->viewing_context;
    fk->rd.latest = cond && cond->at_latest;
    snprintf(fk->rd.vis, sizeof fk->rd.vis, "%s", cond && cond->visible_latest_id ? cond->visible_latest_id : "");
    /* 打开着的会话的未读数（同核心：视口已读递减，到最新处清零；015 FR-023） */
    fk_chat *c = fki_find_chat(fk, room);
    if (c && c->unread > 0 && cond && cond->window_active && cond->visible) {
        int want = c->unread;
        if (cond->at_latest) want = 0;
        else if (cond->visible_latest_id) {
            int vi = -1;
            for (int i = 0; i < c->n; i++)
                if (c->msgs[i].id && !strcmp(c->msgs[i].id, cond->visible_latest_id)) { vi = i; break; }
            if (vi >= 0) {
                int after = 0;
                for (int i = vi + 1; i < c->n - c->hidden_after; i++)
                    if (!c->msgs[i].deleted && c->msgs[i].sender_id && strcmp(c->msgs[i].sender_id, fk->self_id ? fk->self_id : "") != 0) after++;
                if (after < want) want = after;
            }
        }
        if (want != c->unread) {
            c->unread = want;
            fki_touch_list(fk);
        }
    }
    /* 024：未读 @ 随视口已读下降（同核心 message_read 后按本地时间线重算）：视口内最新一条及之前的算已读 */
    if (c && c->mention_n > 0 && cond && cond->window_active && cond->visible) {
        int vi = -1, last = c->n - c->hidden_after - 1;
        if (cond->at_latest) vi = last;
        else if (cond->visible_latest_id)
            for (int i = 0; i <= last; i++)
                if (c->msgs[i].id && !strcmp(c->msgs[i].id, cond->visible_latest_id)) { vi = i; break; }
        if (vi >= 0) {
            int n = 0;
            const char *first = NULL;
            for (int i = vi + 1; i <= last; i++)
                if (msg_hits_self(fk, &c->msgs[i])) { n++; if (!first) first = c->msgs[i].id; }
            if (n < c->mention_n) {
                c->mention_n = n;
                snprintf(c->mention_first, sizeof c->mention_first, "%s", first ? first : "");
                fki_touch_list(fk);
            }
        }
    }
}

int64_t fki_s_now_ms(void *core) {
    fake_core *fk = core;
    return fk->today_ms > 0 ? fk->today_ms : (int64_t)time(NULL) * 1000;
}

static double tick_ops(fake_core *fk, double now) {
    double next = -1;
    for (int i = 0; i < fk->nrollback;) {
        if (now < fk->rollback[i].at) {
            double d = fk->rollback[i].at - now;
            if (next < 0 || d < next) next = d;
            i++;
            continue;
        }
        fk_chat *c = fk->rollback[i].c;
        switch (fk->rollback[i].kind) {
        case RB_PIN: c->pinned = fk->rollback[i].old_pinned; break;
        case RB_ARCHIVE: c->archived = fk->rollback[i].old_archived; break;
        case RB_MUTE: c->muted = fk->rollback[i].old_muted; c->notify_mode = fk->rollback[i].old_mode; c->muted_until_ms = fk->rollback[i].old_until; break;
        case RB_READ: c->unread = fk->rollback[i].old_unread; c->marked_unread = fk->rollback[i].old_marked; break;
        case RB_MARK: c->marked_unread = fk->rollback[i].old_marked; break;
        default: break;
        }
        fki_push_event(fk, fk->rollback[i].req, CC_EV_FAILED,
                   "{\"fail\":1,\"kind\":\"offline\",\"status\":0,\"code\":null,\"rolled_back\":true}");
        fki_touch_list(fk);
        fk->rollback[i] = fk->rollback[--fk->nrollback];
    }
    for (int ci = 0; ci < fk->nchat; ci++) {
        fk_chat *c = &fk->chats[ci];
        double at[3] = { c->newer_at, c->latest_at, c->cached ? c->server_at : 0 };
        for (int k = 0; k < 3; k++) {
            if (at[k] <= 0) continue;
            if (now < at[k]) {
                double d = at[k] - now;
                if (next < 0 || d < next) next = d;
                continue;
            }
            if (k == 0 && fk->fail_older > 0) { /* 翻页失败注入同样作用于向后翻页 */
                fk->fail_older--;
                c->tl_error = CC_ERR_NETWORK;
                fki_push_event(fk, c->newer_req, CC_EV_FAILED, "{\"fail\":1,\"kind\":\"offline\",\"status\":0,\"code\":null}");
                c->newer_at = 0;
                c->newer_req = 0;
            } else if (k == 0) { /* 向后翻一页：没有更多时回到贴着最新 */
                c->hidden_after = c->hidden_after > fk->page ? c->hidden_after - fk->page : 0;
                if (!c->hidden_after) c->detached = false;
                c->tl_error = 0;
                fki_push_event(fk, c->newer_req, CC_EV_DONE, "{\"mode\":\"detached\"}");
                c->newer_at = 0;
                c->newer_req = 0;
            } else if (k == 1) {
                c->hidden_after = 0;
                c->detached = false;
                fki_push_event(fk, c->latest_req, CC_EV_DONE, "{\"mode\":\"latest\",\"reset\":true}");
                c->latest_at = 0;
                c->latest_req = 0;
            } else { /* 服务端页到了：合并离线期间的消息 */
                c->cached = false;
                c->offline_n = 0;
                c->server_at = 0;
            }
            fki_touch_tl(fk, c);
        }
        if (c->older_at <= 0) continue;
        if (now < c->older_at) {
            double d = c->older_at - now;
            if (next < 0 || d < next) next = d;
            continue;
        }
        if (fk->fail_older > 0) {
            fk->fail_older--;
            c->tl_error = CC_ERR_NETWORK;
            fki_push_event(fk, c->older_req, CC_EV_FAILED, "{\"fail\":1,\"kind\":\"offline\",\"status\":0,\"code\":null}");
        } else {
            c->start = c->start > fk->page ? c->start - fk->page : 0;
            c->tl_error = 0;
            fki_push_event(fk, c->older_req, CC_EV_DONE, "{\"mode\":\"latest\"}");
        }
        c->older_at = 0;
        c->older_req = 0;
        fki_touch_tl(fk, c);
    }
    return next;
}

/* ISO 8601（YYYY-MM-DDTHH:MM[:SS]Z）→ Unix 毫秒；不认识为 0 */
static int64_t iso_ms(const char *s) {
    int y, mo, d, h = 0, mi = 0, se = 0;
    if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) < 5) return 0;
    /* days_from_civil（Howard Hinnant） */
    y -= mo <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = era * 146097 + doe - 719468;
    return ((days * 24 + h) * 60 + mi) * 60000 + (int64_t)se * 1000;
}

void fki_iso_from_ms(int64_t ms, char *out, size_t cap) {
    int64_t z = ms / 86400000 + 719468, secs = (ms % 86400000) / 1000;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1, m = mp + (mp < 10 ? 3 : -9);
    snprintf(out, cap, "%04d-%02d-%02dT%02d:%02d:%02dZ", (int)(y + (m <= 2)), (int)m, (int)d, (int)(secs / 3600),
             (int)(secs / 60 % 60), (int)(secs % 60));
}

/* 夹具 "history"：{"count":n,"from":"ISO","step_min":m,"peer":"id"} 在夹具消息之前生成 n 条历史（双方交替、跨多天），
 * 供向前翻页与日期分隔场景用 */
static bool gen_history(fake_core *fk, fk_chat *c, const jl_val *h, char *err, size_t cap) {
    if (!h || h->type != JL_OBJ) return true;
    int count = (int)jl_num(h, "count", 0);
    int64_t t = iso_ms(jl_str(h, "from"));
    int64_t step = (int64_t)(jl_num(h, "step_min", 60) * 60000.0);
    const char *peer = jl_str(h, "peer") ? jl_str(h, "peer") : (c->friend_user_id ? c->friend_user_id : "peer");
    static const char *const TXT[] = { "Hola, ¿cómo va el pedido?", "Ya salió del almacén.", "¿Llega esta semana?",
                                       "Sí, entre martes y miércoles.", "Perfecto, gracias.", "Te aviso cuando llegue." };
    for (int i = 0; i < count; i++) {
        fk_msg *m = push_msg(c);
        if (!m) { snprintf(err, cap, "内存不足"); return false; }
        char buf[48];
        snprintf(buf, sizeof buf, "h%s-%03d", c->room_id, i + 1);
        m->id = fki_pool_strdup(fk, buf);
        m->sender_id = i % 2 ? fk->self_id : peer;
        snprintf(buf, sizeof buf, "#%d %s", i + 1, TXT[i % 6]);
        m->content = fki_pool_strdup(fk, buf);
        fki_iso_from_ms(t + step * i, buf, sizeof buf);
        m->created_at = fki_pool_strdup(fk, buf);
        m->status = i % 2 ? "read" : NULL;
        m->delivery = CC_DELIVERY_SENT;
    }
    return true;
}

/* ---- 测试与截图用的开关 ---- */
void fake_core_fail_ops(fake_core *fk, int n) { if (fk) fk->fail_ops = n; }
void fake_core_fail_older(fake_core *fk, int n) { if (fk) fk->fail_older = n; }
void fake_core_set_list_state(fake_core *fk, uint32_t flags, int32_t error) {
    if (!fk) return;
    fk->list_flags = flags;
    fk->list_error = error;
    fki_touch_list(fk);
}
void fake_core_read_state(const fake_core *fk, fake_read_state *out) {
    memset(out, 0, sizeof *out);
    if (!fk) return;
    out->calls = fk->rd.calls;
    out->left = fk->rd.room_null;
    snprintf(out->room, sizeof out->room, "%s", fk->rd.room);
    snprintf(out->visible_id, sizeof out->visible_id, "%s", fk->rd.vis);
    out->active = fk->rd.active;
    out->visible = fk->rd.visible;
    out->context = fk->rd.context;
    out->at_latest = fk->rd.latest;
}
bool fake_core_incoming(fake_core *fk, const char *room, const char *text) {
    fk_chat *c = fk ? fki_find_chat(fk, room) : NULL;
    if (!c || !text) return false;
    fk_msg *m = fki_push_new_msg(fk, c);
    if (!m) return false;
    char buf[32];
    snprintf(buf, sizeof buf, "in-%d", fk->local_seq);   /* 服务端消息 id（不是 local-） */
    m->id = fki_pool_strdup(fk, buf);
    m->content = fki_pool_strdup(fk, text);
    m->sender_id = c->friend_user_id ? c->friend_user_id : "peer";
    fki_set_last(c, m, NULL);
    c->last_status_ui = VM_ST_NONE;
    if (strcmp(fk->active, c->room_id) != 0 || (!fk->rd.latest && fk->rd.visible && !strcmp(fk->rd.room, c->room_id))) c->unread++;   /* 打开着但没在最新处：计未读（同核心） */
    if (c->detached) { /* 定位窗口：新消息在窗口之外，推 INCOMING（同核心） */
        c->hidden_after++;
        fki_push_event_ex(fk, 0, CC_EV_TIMELINE_INCOMING, 1, c->room_id, "");
    }
    fki_touch_tl(fk, c);
    fki_touch_list(fk);
    return true;
}
bool fake_core_incoming_link(fake_core *fk, const char *room, const char *text, const char *lp_json) {
    fk_chat *c = fk ? fki_find_chat(fk, room) : NULL;
    if (!c || !text || !lp_json || !fake_core_incoming(fk, room, text) || c->n <= 0) return false;
    sb b = { 0 };
    fki_sb_put(&b, "[{\"part_type\":\"text\",\"text\":");
    fki_sb_qstr(&b, text);
    fki_sb_put(&b, ",\"extra\":{\"link_preview\":");
    fki_sb_put(&b, lp_json);
    fki_sb_put(&b, "}}]");
    c->msgs[c->n - 1].parts_raw = fki_pool_strdup(fk, b.p ? b.p : "[]");
    free(b.p);
    fki_touch_tl(fk, c);
    return true;
}
void fake_core_fail_send(fake_core *fk, int n) { if (fk) fk->fail_send = n; }
int fake_core_notify_mode(const fake_core *fk, const char *room) {
    const fk_chat *c = fk ? fki_find_chat((fake_core *)fk, room) : NULL;
    return c ? c->notify_mode : -1;
}
int64_t fake_core_muted_until(const fake_core *fk, const char *room) {
    const fk_chat *c = fk ? fki_find_chat((fake_core *)fk, room) : NULL;
    return c && c->muted ? c->muted_until_ms : 0;
}
bool fake_core_own_from_other_device(fake_core *fk, const char *room, const char *text) {
    fk_chat *c = fk ? fki_find_chat(fk, room) : NULL;
    if (!c || !text) return false;
    fk_msg *m = fki_push_new_msg(fk, c);
    if (!m) return false;
    char buf[32];
    snprintf(buf, sizeof buf, "od-%d", fk->local_seq);   /* 服务端 id：本人在别的设备发的 */
    m->id = fki_pool_strdup(fk, buf);
    m->content = fki_pool_strdup(fk, text);
    m->sender_id = fk->self_id;
    m->status = "sent";
    fki_set_last(c, m, NULL);
    fki_touch_tl(fk, c);
    fki_touch_list(fk);
    return true;
}
bool fake_core_peer_read(fake_core *fk, const char *room, const char *iso) {
    fk_chat *c = fk ? fki_find_chat(fk, room) : NULL;
    if (!c) return false;
    c->peer_until_us = iso_ms(iso) * 1000;
    fki_push_event_ex(fk, 0, CC_EV_READ_PEER, 0, c->room_id, "");
    return true;
}
bool fake_core_timeline_source(const fake_core *fk, const char *room, int *source) {
    const fk_chat *c = fk ? fki_find_chat((fake_core *)fk, room) : NULL;
    if (!c) return false;
    *source = c->cached ? CC_VIEW_SRC_CACHE : CC_VIEW_SRC_SERVER;
    return true;
}
bool fake_core_window_after(fake_core *fk, const char *room, const char *id) {
    fk_chat *c = fk ? fki_find_chat(fk, room) : NULL;
    for (int i = 0; c && id && i < c->n; i++)
        if (c->msgs[i].id && strcmp(c->msgs[i].id, id) == 0) {
            c->start = i + 1;
            fki_touch_tl(fk, c);
            return true;
        }
    return false;
}

static void s_open_room(void *core, const char *room) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return;
    snprintf(fk->active, sizeof fk->active, "%s", room);
    if (c->cached && c->server_at <= 0) c->server_at = fk->now + fk->server_delay;
    if (c->unread || c->ui.mention) {
        if (c->mention_n <= 0) c->unread = 0;   /* 024：有未读 @ 的会话，未读数与 @ 计数都随视口已读下降（s_read_update），同核心 */
        c->ui.mention = false;
        fki_touch_list(fk);
    }
}
static double s_tick(void *core, double now) {
    fake_core *fk = core;
    fk->now = now;
    double next = 1e9;
    double t = tick_ops(fk, now);
    if (t >= 0 && t < next) next = t;
    t = fki_tick_mops(fk, now);
    if (t >= 0 && t < next) next = t;
    t = fki_tick_edits(fk, now);
    if (t >= 0 && t < next) next = t;
    t = fki_tick_xops(fk, now);
    if (t >= 0 && t < next) next = t;
    t = fki_tick_att(fk, now);
    if (t >= 0 && t < next) next = t;
    t = fki_tick_friends(fk, now);
    if (t >= 0 && t < next) next = t;
    t = fki_tick_groups(fk, now);
    if (t >= 0 && t < next) next = t;
    t = fki_tick_us(fk, now);
    if (t >= 0 && t < next) next = t;
    t = fki_tick_sub(fk, now);
    if (t >= 0 && t < next) next = t;
    t = fki_tick_acct(fk, now);
    if (t >= 0 && t < next) next = t;
    t = fki_tick_storage(fk, now);
    if (t >= 0 && t < next) next = t;
    for (int ci = 0; ci < fk->nchat; ci++) {
        fk_chat *c = &fk->chats[ci];
        for (int i = 0; i < c->n; i++) {
            fk_msg *m = &c->msgs[i];
            if (m->status_at <= 0) continue;
            if (now >= m->status_at) {
                if (m->delivery == CC_DELIVERY_SENDING && m->will_fail) {
                    /* 转发失败注入：超时 / 断线 / 5xx 不知道服务端收没收到（UNCERTAIN），其余确定没发出（同核心三态） */
                    bool unc = m->fail_code == CC_FAIL_TIMEOUT || m->fail_code == CC_FAIL_OFFLINE || m->fail_status >= 500 || m->fail_sess;
                    m->delivery = unc ? CC_DELIVERY_UNCERTAIN : CC_DELIVERY_FAILED;
                    m->will_fail = false;
                    m->status_at = 0;
                    if (m->fail_sess) { /* 同核心 OUT_SESSION_SENT：先发布不确定状态 */
                        char sp[300];
                        snprintf(sp, sizeof sp, "{\"room_id\":\"%s\",\"local_id\":\"%s\",\"state\":\"uncertain\"}", c->room_id, m->id);
                        fki_push_event_ex(fk, 0, CC_EV_SEND_STATE, CC_DELIVERY_UNCERTAIN, m->id, sp);
                    }
                    if (m->send_req) {
                        static const char *kinds[] = {"none", "offline", "timeout", "cancelled", "unauthorized", "forbidden", "not_found",
                                                      "server", "decoding", "invalid_response", "upgrade_required", "unknown"};
                        int fc = m->fail_code ? m->fail_code : CC_FAIL_SERVER;
                        char code[24] = "null", sm[300] = "null";
                        if (m->fail_api_code) snprintf(code, sizeof code, "%d", m->fail_api_code);
                        if (m->fail_msg) snprintf(sm, sizeof sm, "\"%s\"", m->fail_msg);
                        char pl[760], rs[64] = "";
                        if (m->fail_reason) snprintf(rs, sizeof rs, ",\"reason\":\"%s\"", m->fail_reason);
                        snprintf(pl, sizeof pl, "{\"fail\":%d,\"kind\":\"%s\",\"status\":%d,\"code\":%s,\"server_message\":%s,\"room_id\":\"%s\"%s}", fc,
                                 fc >= 0 && fc <= CC_FAIL_UNKNOWN ? kinds[fc] : "unknown", m->fail_status, code, sm, c->room_id, rs);
                        fki_push_event_ex(fk, m->send_req, CC_EV_FAILED, m->fail_api_code ? m->fail_api_code : m->fail_status, NULL, pl);
                        m->send_req = 0;
                    }
                } else if (m->delivery == CC_DELIVERY_SENDING) {
                    m->delivery = CC_DELIVERY_SENT;
                    m->status = "sent";
                    if (fk->server_ids && !m->lid && strncmp(m->id, "local-", 6) == 0) {   /* 同核心：换成服务端行，本地 ID 保留 */
                        char sid[32];
                        snprintf(sid, sizeof sid, "srv-%d", ++fk->srv_seq);
                        bool last = c->has_last && c->last.id == m->id;
                        m->lid = m->id;
                        m->id = fki_pool_strdup(fk, sid);
                        if (last) c->last.id = m->id;
                    }
                    m->status_at = c->room_type == CC_ROOM_FAVORITE ? 0 : now + fk->read_after;
                    if (m->send_req) {
                        char pl[400];
                        snprintf(pl, sizeof pl, "{\"room_id\":\"%s\",\"local_id\":\"%s\",\"state\":\"sent\",\"message_id\":\"%s\"}", c->room_id,
                                 m->lid ? m->lid : m->id, m->id);
                        fki_push_event(fk, m->send_req, CC_EV_DONE, pl);
                        m->send_req = 0;
                    }
                } else if (m->status && strcmp(m->status, "sent") == 0) {
                    m->status = "read";
                    m->status_at = 0;
                }
                fki_touch_tl(fk, c);
                if (i == c->n - 1 && last_is_out(fk, c)) {
                    int st = vm_status_of(m);   /* 已发出 / 已读勾走展示字段；失败走 last_delivery */
                    c->last_status_ui = st == VM_ST_SENT || st == VM_ST_READ ? st : VM_ST_NONE;
                    fki_touch_list(fk);
                }
            }
            if (m->status_at > 0 && m->status_at - now < next) next = m->status_at - now;
        }
    }
    if (fk->reply_chat >= 0 && fk->reply_at > 0) {
        if (now >= fk->reply_at) {
            fk_chat *c = &fk->chats[fk->reply_chat];
            fk_msg *m = fk->nreplies ? fki_push_new_msg(fk, c) : NULL;
            if (m) {
                int k = fk->reply_idx++ % fk->nreplies;
                m->content = fk->replies[k].text;
                m->ui.tr = fk->replies[k].tr;
                const char *nick = NULL;
                if (c->room_type == CC_ROOM_GROUP) {
                    m->sender_id = fk->grp_sender_id;
                    m->sender_nickname = nick = fk->grp_sender_name;
                    m->ui.sender_av = fk->grp_sender_av;
                } else {
                    m->sender_id = c->friend_user_id ? c->friend_user_id : "peer";
                }
                fki_set_last(c, m, nick);
                c->last_status_ui = VM_ST_NONE;
                if (strcmp(fk->active, c->room_id) != 0 || (!fk->rd.latest && fk->rd.visible && !strcmp(fk->rd.room, c->room_id))) c->unread++;
                fki_touch_tl(fk, c);
            }
            c->typing = false;
            fk->reply_at = 0;
            fk->reply_chat = -1;
            fki_touch_list(fk);
        } else if (fk->reply_at - now < next) next = fk->reply_at - now;
    }
    return next < 1e8 ? next : -1;
}

void fake_core_source(fake_core *fk, bridge_source *out) {
    memset(out, 0, sizeof *out);
    out->core = fk;
    out->views_generation = s_views_gen;
    out->chat_list_acquire = s_list_acquire;
    out->chat_list_generation = s_list_gen;
    out->chat_list_release = cc_chat_list_release;
    out->timeline_acquire = s_tl_acquire;
    out->timeline_generation = s_tl_gen;
    out->timeline_release = cc_timeline_release;
    out->self = s_self;
    out->self_names = s_self_names;
    out->chat_extra = s_chat_extra;
    out->msg_extra = s_msg_extra;
    out->open_room = s_open_room;
    out->send_text = fki_s_send_text;
    out->send_quoted = fki_s_send_quoted;
    out->send_forward = fki_s_send_forward;
    out->send_text_lid = fki_s_send_text_lid;
    out->send_text_ex = fki_s_send_text_ex;
    out->e2ee_active = fki_s_e2ee_active;
    out->send_check = fki_s_send_check;   /* FR-027 */
    out->send_files = fki_s_send_files;
    out->download = fki_s_download;
    out->send_sticker = fki_s_send_sticker;
    out->sticker_packs_load = fki_s_sp_load;
    out->sticker_packs_get = fki_s_sp_get;
    out->sticker_packs_available = fki_s_sp_available;
    out->sticker_packs_search = fki_s_sp_search;
    out->sticker_pack_add = fki_s_sp_add;
    out->sticker_pack_remove = fki_s_sp_remove;
    out->send_pack_sticker = fki_s_send_pack_sticker;
    out->auto_download_path = fki_s_adl_path;
    out->cache_stats = fki_s_cache_stats;
    out->cache_clear = fki_s_cache_clear;
    out->chat_state_get = fki_s_chat_state_get;
    out->chat_state_set = fki_s_chat_state_set;
    out->retry = fki_s_retry;
    out->set_muted = s_set_muted;
    out->set_notify = s_set_notify;
    out->set_notify_mode = s_set_notify_mode;
    out->load_newer = s_load_newer;
    out->read_peer_until = s_read_peer_until;
    out->set_pinned = s_set_pinned;
    out->set_archived = s_set_archived;
    out->read_all = s_read_all;
    out->mark_read = s_mark_read;
    out->set_marked_unread = s_set_marked_unread;
    out->list_sync = s_list_sync;
    out->folder_create = fki_s_folder_create;
    out->folder_update = fki_s_folder_update;
    out->folder_delete = fki_s_folder_delete;
    out->folders_reorder = fki_s_folders_reorder;
    out->discard = s_discard;
    out->load_older = s_load_older;
    out->open_latest = s_open_latest;
    out->read_update = s_read_update;
    out->poll_events = s_poll_events;
    out->now_ms = fki_s_now_ms;
    out->auto_dates = fk->auto_dates;
    out->tick = s_tick;
    out->deleted_kind = fki_s_deleted_kind;
    out->msg_recall = fki_s_msg_recall;
    out->msg_hide = fki_s_msg_hide;
    out->chat_delete = fki_s_chat_delete;
    out->peer_events_load = fki_s_peer_events_load;
    out->peer_events_get = fki_s_peer_events_get;
    out->group_role = fki_s_group_role;
    out->group_member_role = fki_s_group_member_role;
    out->msg_edit = fki_s_msg_edit;
    out->cancel = fki_s_cancel;
    out->edit_check = fki_s_edit_check;
    out->last_editable = fki_s_last_editable;
    out->draft_get = fki_s_draft_get;
    out->draft_set = fki_s_draft_set;
    out->typing_input = fki_s_typing_input;
    out->typing_stop = fki_s_typing_stop;
    out->typing_users = fki_s_typing_users;
    out->user_profile_load = fki_s_user_profile_load;
    out->user_profile_get = fki_s_user_profile_get;
    out->presence_query = fki_s_presence_query;
    out->presence_get = fki_s_presence_get;
    out->group_load = fki_s_group_load;
    out->group_info_get = fki_s_group_info_get;
    out->group_members_get = fki_s_group_members_get;
    out->room_media_load = fki_s_room_media_load;
    out->reaction_toggle = fki_s_reaction_toggle;
    out->reactions_load = fki_s_reactions_load;
    out->message_pin = fki_s_message_pin;
    out->pinned_load = fki_s_pinned_load;
    out->pinned_get = fki_s_pinned_get;
    out->message_favorite = fki_s_message_favorite;
    out->favorites_load = fki_s_favorites_load;
    out->message_favorited = fki_s_message_favorited;
    out->mention_all_allowed = fki_s_mention_all_allowed;
    out->message_pin_allowed = fki_s_pin_allowed;
    out->read_details = fki_s_read_details;
    out->jump = fki_s_jump;
    out->tools = fki_tool_ops(fk);   /* 022 T035：夹具没有 "tools" 时为 NULL */
    out->friends = fki_friend_ops(fk);   /* 022 T040：夹具没有 "friends" 时为 NULL */
    out->subscription = fki_sub_ops(fk);  /* 023：夹具没有 "subscription" 时为 NULL */
    out->account = fki_acct_ops(fk);      /* 022 T050：夹具没有 "account" 时为 NULL */
    out->usersettings = fki_us_ops(fk);   /* 022 T050：夹具没有 "user_settings" 时为 NULL */
    out->groups = fki_group_ops(fk);     /* 022 T041：夹具没有 "groups" 时为 NULL */
}

const char *fake_core_initial_room(const fake_core *fk) { return fk ? fk->initial_room : NULL; }

/* ------------------------------------------------------------------ 夹具解析 */

static int vm_status_from(const char *s) {
    if (!s) return VM_ST_NONE;
    if (strcmp(s, "read") == 0) return VM_ST_READ;
    if (strcmp(s, "sent") == 0) return VM_ST_SENT;
    if (strcmp(s, "pending") == 0) return VM_ST_PENDING;
    if (strcmp(s, "failed") == 0) return VM_ST_FAILED;
    return VM_ST_NONE;
}

static bool parse_message(fk_chat *c, const jl_val *entry, char *err, size_t cap) {
    const jl_val *m = jl_get(entry, "message");
    fk_msg *o = push_msg(c);
    if (!o) { snprintf(err, cap, "内存不足"); return false; }
    o->node = m;
    o->id = jl_str(m, "id");
    o->sender_id = jl_str(m, "sender_id");
    if (!o->id || !o->sender_id || !jl_str(m, "room_id")) {
        snprintf(err, cap, "会话 %s 的消息缺少 id、room_id 或 sender_id", c->room_id);
        return false;
    }
    o->sender_nickname = jl_str(m, "sender_nickname");
    o->content = jl_str(m, "content");
    o->deleted = jl_bool(m, "is_deleted", false);
    o->del_reason = (int)jl_num(m, "deleted_reason", 0);
    o->by_admin = jl_bool(m, "recalled_by_admin", false);
    o->edited = jl_bool(m, "is_edited", false);
    o->status = jl_str(m, "status");
    const jl_val *rs = jl_get(m, "reactions");
    for (size_t k = 0; k < jl_count(rs) && o->nreact < (int)(sizeof o->reacts / sizeof o->reacts[0]); k++) {
        const jl_val *r = jl_at(rs, k);
        if (!jl_str(r, "reaction_key")) continue;
        o->reacts[o->nreact].key = jl_str(r, "reaction_key");
        o->reacts[o->nreact].n = (int)jl_num(r, "count", 0);
        o->reacts[o->nreact].self = jl_bool(r, "has_self", false);
        o->nreact++;
    }
    o->pinned = jl_bool(m, "is_pinned", false);
    o->fav = jl_get(m, "favorited") ? (jl_bool(m, "favorited", false) ? 1 : 0) : -1;
    o->reads = jl_get(m, "reads");
    const char *dl = jl_str(entry, "delivery");
    o->delivery = !dl ? CC_DELIVERY_SENT : strcmp(dl, "failed") == 0 ? CC_DELIVERY_FAILED
                : strcmp(dl, "sending") == 0 ? CC_DELIVERY_SENDING : strcmp(dl, "uncertain") == 0 ? CC_DELIVERY_UNCERTAIN
                : CC_DELIVERY_SENT;
    const jl_val *u = jl_get(entry, "ui");
    o->ui.date_before = jl_str(u, "date_before");
    o->ui.time = jl_str(u, "time");
    o->ui.tr = jl_str(u, "tr");
    o->ui.sender_av = (int)jl_num(u, "sender_av", 0);
    o->ui.admin = jl_bool(u, "admin", false);
    o->ui.danger = jl_bool(u, "danger", false);
    const jl_val *poll = jl_get(u, "poll");
    if (poll) {
        const jl_val *opts = jl_get(poll, "options");
        for (size_t k = 0; k < 4 && k < jl_count(opts); k++) {
            const jl_val *s = jl_at(opts, k);
            o->ui.poll_opts[k] = s && s->type == JL_STR ? s->str : NULL;
        }
        o->ui.poll_votes = (int)jl_num(poll, "votes", 0);
    }
    return true;
}

static bool parse_chat(fake_core *fk, fk_chat *c, const jl_val *entry, char *err, size_t cap) {
    const jl_val *ch = jl_get(entry, "chat");
    memset(c, 0, sizeof *c);
    c->node = ch;
    c->room_id = jl_str(ch, "room_id");
    if (!c->room_id) { snprintf(err, cap, "会话缺少 room_id"); return false; }
    const char *t = jl_str(ch, "room_type") ? jl_str(ch, "room_type") : "private";
    c->room_type = strcmp(t, "group") == 0 || strcmp(t, "public") == 0 ? CC_ROOM_GROUP
                 : strcmp(t, "favorite") == 0 ? CC_ROOM_FAVORITE : CC_ROOM_PRIVATE;
    c->friend_user_id = jl_str(ch, "friend_user_id");
    c->unread = (int)jl_num(ch, "unread_count", 0);
    c->mention_n = (int)jl_num(ch, "unread_mention_count", 0);
    snprintf(c->mention_first, sizeof c->mention_first, "%s", jl_str(ch, "first_unread_mention_message_id") ? jl_str(ch, "first_unread_mention_message_id") : "");
    c->muted = jl_bool(ch, "is_muted", false);
    c->pinned = jl_bool(ch, "is_pinned", false);
    c->marked_unread = jl_bool(ch, "marked_unread", false);
    c->peer_deleted = jl_bool(ch, "peer_deleted", false);
    const jl_val *lm = jl_get(ch, "last_message");
    if (lm && lm->type == JL_OBJ) {
        c->has_last = true;
        c->last.id = jl_str(lm, "id");
        c->last.content = jl_str(lm, "content");
        c->last.type_raw = jl_str(lm, "message_type");
        c->last.sender_id = jl_str(lm, "sender_id");
        c->last.sender_nickname = jl_str(lm, "sender_nickname");
        c->last.created_at = jl_str(lm, "created_at");
    }
    const jl_val *u = jl_get(entry, "ui");
    c->ui.av = (int)jl_num(u, "av", 0);
    c->ui.online = jl_bool(u, "online", false);
    c->ui.customer = jl_bool(u, "customer", false);
    c->ui.mention = jl_bool(u, "mention", false);
    c->ui.notify_off = jl_bool(u, "notify_off", false);
    c->ui.members = (int)jl_num(u, "members", 0);
    c->ui.online_n = (int)jl_num(u, "online_n", 0);
    c->ui.last_seen = jl_str(u, "last_seen");
    c->ui.phone = jl_str(u, "phone");
    c->ui.bio = jl_str(u, "bio");
    c->ui.invite_link = jl_str(u, "invite_link");
    c->pinned_preview = jl_str(u, "pinned_preview");
    c->group_loaded = !jl_bool(u, "group_lazy", false);
    c->members = jl_get(entry, "members");
    c->announcement = jl_str(u, "announcement");
    c->last_seen_min = (int)jl_num(u, "last_seen_min", 0);
    c->presence_lazy = jl_bool(u, "presence_lazy", false);
    c->ui.last_time = jl_str(u, "last_time");
    /* 发送中 / 失败 / 不确定是本机待发行状态，走快照的 last_delivery（同核心）；已发出 / 已读走展示字段 */
    const char *ls = jl_str(u, "last_status");
    c->fix_delivery = !ls ? CC_DELIVERY_SENT : strcmp(ls, "pending") == 0 ? CC_DELIVERY_SENDING
                    : strcmp(ls, "failed") == 0 ? CC_DELIVERY_FAILED : strcmp(ls, "uncertain") == 0 ? CC_DELIVERY_UNCERTAIN
                    : CC_DELIVERY_SENT;
    c->last_status_ui = c->fix_delivery == CC_DELIVERY_SENT ? vm_status_from(ls) : VM_ST_NONE;
    const char *dr = jl_str(u, "draft");
    if (dr && dr[0]) {
        size_t dn = strlen(dr);
        c->draft = malloc(dn + 1);
        if (c->draft) memcpy(c->draft, dr, dn + 1);
    }
    c->archived = jl_bool(u, "archived", false);
    const char *role = jl_str(u, "role");
    c->role = !role ? BRIDGE_ROLE_UNKNOWN : strcmp(role, "owner") == 0 ? BRIDGE_ROLE_OWNER
            : strcmp(role, "admin") == 0 ? BRIDGE_ROLE_ADMIN : strcmp(role, "member") == 0 ? BRIDGE_ROLE_MEMBER : BRIDGE_ROLE_UNKNOWN;
    c->owner_id = jl_str(u, "owner_id");
    c->peer_notice = jl_str(u, "peer_notice");
    c->detached = jl_bool(u, "detached", false);
    c->notify_mode = (int)jl_num(ch, "notification_settings", c->muted ? CC_NOTIFY_MUTED : CC_NOTIFY_ALL);
    if (jl_str(ch, "muted_until")) c->muted_until_ms = iso_ms(jl_str(ch, "muted_until"));
    c->translate_mode = (int)jl_num(ch, "translate_mode", 0);
    if (jl_str(u, "peer_read_until")) c->peer_until_us = iso_ms(jl_str(u, "peer_read_until")) * 1000;
    if (!gen_history(fk, c, jl_get(entry, "history"), err, cap)) return false;
    const jl_val *ms = jl_get(entry, "messages");
    for (size_t i = 0; i < jl_count(ms); i++)
        if (!parse_message(c, jl_at(ms, i), err, cap)) return false;
    int window = (int)jl_num(u, "window", 0);   /* 初始只显示最近 window 条（0 = 全部） */
    if (window > 0 && c->n > window) c->start = c->n - window;
    c->hidden_after = c->detached ? (int)jl_num(u, "newer", 0) : 0;   /* 定位窗口之后还有几条 */
    if (c->hidden_after > c->n - c->start) c->hidden_after = c->n - c->start;
    c->offline_n = (int)jl_num(u, "offline", 0);
    if (c->offline_n > c->n - c->start) c->offline_n = c->n - c->start;
    c->cached = c->offline_n > 0;
    return true;
}

/* ---- 022 T041：运行中改写会话（群改名、成员变动、新建 / 加入的群） ---- */
static bool keep_doc(fake_core *fk, jl_doc *d) {
    jl_doc **nd = realloc(fk->xdocs, sizeof(jl_doc *) * (size_t)(fk->nxdocs + 1));
    if (!nd) return false;
    fk->xdocs = nd;
    fk->xdocs[fk->nxdocs++] = d;
    return true;
}
static const jl_val *parse_keep(fake_core *fk, const char *json) {
    char err[128];
    jl_doc *d = jl_parse(json, strlen(json), err, sizeof err);
    if (!d) return NULL;
    if (!keep_doc(fk, d)) { jl_free(d); return NULL; }
    return jl_root(d);
}
bool fki_chat_set_str(fake_core *fk, fk_chat *c, const char *key, const char *val) {
    const char *skip[2] = { key, NULL };
    sb b = { 0 };
    bool any = sb_obj_begin(&b, c->node, skip);
    fki_kv_str(&b, &any, key, val);
    fki_sb_put(&b, "}");
    fki_sb_putn(&b, "", 1);
    const jl_val *v = b.oom ? NULL : parse_keep(fk, b.p);
    free(b.p);
    if (!v) return false;
    c->node = v;
    c->room_id = jl_str(v, "room_id");
    c->friend_user_id = jl_str(v, "friend_user_id");
    return true;
}
bool fki_chat_set_members(fake_core *fk, fk_chat *c, const char *json) {
    const jl_val *v = parse_keep(fk, json);
    if (!v || v->type != JL_ARR) return false;
    c->members = v;
    return true;
}
fk_chat *fki_chat_add(fake_core *fk, const char *entry_json) {
    if (fk->nchat >= fk->chat_cap) return NULL;
    const jl_val *v = parse_keep(fk, entry_json);
    if (!v) return NULL;
    char err[128];
    fk_chat *c = &fk->chats[fk->nchat];
    if (!parse_chat(fk, c, v, err, sizeof err)) {
        free(c->msgs);
        free(c->draft);
        memset(c, 0, sizeof *c);
        return NULL;
    }
    fk->nchat++;
    c->tl_gen = ++fk->counter;
    return c;
}

fake_core *fake_core_parse(const char *json, size_t len, char *err, size_t cap) {
    char dummy[8];
    if (!err || !cap) { err = dummy; cap = sizeof dummy; }
    err[0] = 0;
    fake_core *fk = calloc(1, sizeof *fk);
    if (!fk) { snprintf(err, cap, "内存不足"); return NULL; }
    fk->reply_chat = -1;
    fk->draft_epoch = 1;   /* 账号代次（fake_core_bump_draft_epoch 模拟换账号） */
    fk->next_req = (cc_req)1 << 40;   /* 与假服务（fake_backend）的请求号错开：bridge 按请求号认自己的命令 */
    fk->doc = jl_parse(json, len, err, cap);
    const jl_val *root = jl_root(fk->doc);
    if (!root || root->type != JL_OBJ) {
        if (!err[0]) snprintf(err, cap, "夹具根节点必须是对象");
        fake_core_destroy(fk);
        return NULL;
    }
    if ((int)jl_num(root, "format", 0) != 1) {
        snprintf(err, cap, "不支持的夹具格式（format 须为 1）");
        fake_core_destroy(fk);
        return NULL;
    }
    const jl_val *self = jl_get(root, "self");
    fk->self_id = jl_str(self, "id");
    fk->self_name = jl_str(self, "name");
    fk->self_username = jl_str(self, "username");
    fk->initial_room = jl_str(root, "open");
    fk->auto_dates = jl_bool(root, "auto_dates", false);
    fk->today_ms = iso_ms(jl_str(root, "today"));
    fk->folders_json = jl_str(root, "folders_json");
    fki_folders_parse(fk);   /* 之后 folders_json 指向 fake_folders.c 维护的字符串 */
    fk->page = (int)jl_num(root, "page", 20);
    fk->older_delay = jl_num(root, "older_delay", 0.3);
    fk->server_delay = jl_num(root, "server_delay", 0.3);
    const jl_val *ent = jl_get(root, "entitlements");   /* 022 T030：撤回原文 / 对方清空保留 */
    fk->ent_view_recalled = jl_bool(ent, "view_recalled", false);
    fk->ent_peer_history = jl_bool(ent, "peer_history", false);
    fk->relay_only = jl_bool(root, "relay_only", false);
    fk->op_delay = jl_num(root, "op_delay", 0.2);
    const char *clock = jl_str(root, "clock");
    int hh = 0, mm = 0;
    if (clock && sscanf(clock, "%d:%d", &hh, &mm) == 2) fk->clock_start_min = hh * 60 + mm;
    const jl_val *send = jl_get(root, "send");
    fk->sent_after = jl_num(send, "sent_after", 0.6);
    fk->read_after = jl_num(send, "read_after", 1.2);
    const jl_val *ar = jl_get(root, "auto_reply");
    fk->reply_delay = jl_num(ar, "delay", 3.2);
    const jl_val *gs = jl_get(ar, "group_sender");
    fk->grp_sender_id = jl_str(gs, "id") ? jl_str(gs, "id") : "peer";
    fk->grp_sender_name = jl_str(gs, "name");
    fk->grp_sender_av = (int)jl_num(gs, "av", 0);
    const jl_val *reps = jl_get(ar, "replies");
    for (size_t i = 0; i < jl_count(reps) && fk->nreplies < 8; i++) {
        const jl_val *r = jl_at(reps, i);
        if (!jl_str(r, "text")) continue;
        fk->replies[fk->nreplies].text = jl_str(r, "text");
        fk->replies[fk->nreplies].tr = jl_str(r, "tr");
        fk->nreplies++;
    }
    fk->shared = jl_get(root, "shared");
    fk->fav_page = (int)jl_num(root, "fav_page", 50);
    const jl_val *chats = jl_get(root, "chats");
    size_t n = jl_count(chats);
    fk->chats = calloc(n + 8, sizeof(fk_chat));   /* 多 8 个空位：运行中新建 / 加入的群（022 T041） */
    if (!fk->chats) { snprintf(err, cap, "内存不足"); fake_core_destroy(fk); return NULL; }
    fk->chat_cap = (int)n + 8;
    for (size_t i = 0; i < n; i++) {
        fk->nchat = (int)i + 1;
        if (!parse_chat(fk, &fk->chats[i], jl_at(chats, i), err, cap)) { fake_core_destroy(fk); return NULL; }
    }
    /* 初始发布：会话列表与每个会话的时间线各有一个代号 */
    fk->list_gen = ++fk->counter;
    for (int i = 0; i < fk->nchat; i++) fk->chats[i].tl_gen = ++fk->counter;
    fk->views_gen = fk->counter;
    fki_friends_parse(fk, root);   /* 022 T040 */
    fki_tools_parse(fk, root);     /* 022 T035 */
    fki_groups_parse(fk, root);    /* 022 T041 */
    fki_us_parse(fk, root);        /* 022 T050 */
    fki_sub_parse(fk, root);       /* 023 */
    fki_acct_parse(fk, root);      /* 022 T050 */
    return fk;
}

fake_core *fake_core_load(const char *path, char *err, size_t cap) {
    char dummy[8];
    if (!err || !cap) { err = dummy; cap = sizeof dummy; }
    err[0] = 0;
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(err, cap, "打不开夹具 %s", path); return NULL; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = n >= 0 ? malloc((size_t)n + 1) : NULL;
    size_t got = buf ? fread(buf, 1, (size_t)n, f) : 0;
    fclose(f);
    if (!buf || got != (size_t)n) { free(buf); snprintf(err, cap, "读取夹具 %s 失败", path); return NULL; }
    fake_core *fk = fake_core_parse(buf, got, err, cap);
    free(buf);
    return fk;
}

void fake_core_destroy(fake_core *fk) {
    if (!fk) return;
    for (int i = 0; i < fk->nchat; i++) {
        free(fk->chats[i].msgs);
        free(fk->chats[i].draft);
    }
    for (int i = 0; i < (int)(sizeof fk->cstate / sizeof fk->cstate[0]); i++) free(fk->cstate[i].json);
    free(fk->chats);
    fki_tools_free(fk);
    fki_friends_free(fk);
    fki_folders_free(fk);
    fki_us_free(fk);
    fki_sub_free(fk);
    fki_acct_free(fk);
    fki_groups_free(fk);
    for (int i = 0; i < fk->nxdocs; i++) jl_free(fk->xdocs[i]);
    free(fk->xdocs);
    for (pool_blk *b = fk->pool; b;) {
        pool_blk *n = b->next;
        free(b);
        b = n;
    }
    jl_free(fk->doc);
    free(fk);
}
