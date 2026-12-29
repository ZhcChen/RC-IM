/* bridge：表情面板的最近使用与贴纸发送（022 T034）。规则见 bridge.h “022 T034” 一节。 */
#include "bridge_internal.h"
#include "theme/v4_emoji.h"

#define STK_REQS_MAX 8

struct br_emoji {
    bool loaded;                                   /* 已从来源读过（本账号） */
    char emoji[BRIDGE_RECENT_EMOJI_MAX][32];
    int nemoji;
    bridge_sticker stk[BRIDGE_RECENT_STICKER_MAX];
    int nstk;
    const char *ptrs[BRIDGE_RECENT_EMOJI_MAX];
    cc_req reqs[STK_REQS_MAX];                     /* 在途的贴纸发送：成功后记入最近使用，确定失败时提示 */
    bridge_sticker req_stk[STK_REQS_MAX];          /* 发的是哪个（room 为发送的会话） */
    int nreqs;
    bool foreign;                                  /* 存的是别的版本（新版客户端写的）：只读，不覆盖（复核 4） */
};

static struct br_emoji *em(bridge *b) {
    if (!b->emoji) b->emoji = calloc(1, sizeof *b->emoji);
    return b->emoji;
}

void br_emoji_reset(bridge *b) {
    if (b->emoji) memset(b->emoji, 0, sizeof *b->emoji);
}
void br_emoji_free(bridge *b) {
    free(b->emoji);
    b->emoji = NULL;
}

/* ---------------------------------------------------------------- 存储格式（纯函数） */

/* 表情清单里面板可用、且有图的那一个（按字符比较，忽略 FE0F）；不在清单里或没有图（面板画不出）为 NULL。
 * 存与去重都用清单里的写法（d->utf8）：带不带 FE0F 的同一个表情只留一条（复核 4） */
static const v4_emoji_def *panel_emoji(const char *s) {
    if (!s || !s[0] || strlen(s) >= 32) return NULL;
    const v4_emoji_def *d = v4_emoji_find(s, (int)strlen(s));
    return d && d->panel && d->has_image && strlen(d->utf8) < 32 ? d : NULL;
}

/* 贴纸条目是否完整：会话、key、包与贴纸 id 都有，且都放得下 */
static bool stk_ok(const bridge_sticker *s) {
    return (s->room[0] || s->packed) && s->key[0] && s->pack[0] && s->item[0];
}

static void copy_field(char *out, size_t cap, const char *s, bool *ok) {
    if (!s || strlen(s) >= cap) {   /* 超长的整条丢掉，不截断（截断的 key / id 发出去必然被拒） */
        out[0] = 0;
        if (s) *ok = false;
        return;
    }
    memcpy(out, s, strlen(s) + 1);
}

bool bridge_recent_parse(const char *json, char emoji[][32], int *nemoji, bridge_sticker *stk, int *nstk) {
    *nemoji = 0;
    *nstk = 0;
    if (!json || !json[0]) return false;
    jl_doc *d = jl_parse(json, strlen(json), NULL, 0);
    const jl_val *root = jl_root(d);
    if (!root || root->type != JL_OBJ || jl_num(root, "v", 0) != 1) {
        jl_free(d);
        return false;
    }
    const jl_val *ea = jl_get(root, "emoji");
    for (size_t i = 0; i < jl_count(ea) && *nemoji < BRIDGE_RECENT_EMOJI_MAX; i++) {
        const jl_val *e = jl_at(ea, i);
        const v4_emoji_def *def = e && e->type == JL_STR ? panel_emoji(e->str) : NULL;
        if (!def) continue;
        bool dup = false;
        for (int k = 0; k < *nemoji && !dup; k++) dup = strcmp(emoji[k], def->utf8) == 0;
        if (dup) continue;
        snprintf(emoji[(*nemoji)++], 32, "%s", def->utf8);
    }
    const jl_val *sa = jl_get(root, "stickers");
    for (size_t i = 0; i < jl_count(sa) && *nstk < BRIDGE_RECENT_STICKER_MAX; i++) {
        const jl_val *o = jl_at(sa, i);
        if (!o || o->type != JL_OBJ) continue;
        bridge_sticker s;
        memset(&s, 0, sizeof s);
        bool ok = true;
        copy_field(s.room, sizeof s.room, jl_str(o, "room"), &ok);
        copy_field(s.key, sizeof s.key, jl_str(o, "key"), &ok);
        copy_field(s.thumb, sizeof s.thumb, jl_str(o, "thumb"), &ok);
        copy_field(s.name, sizeof s.name, jl_str(o, "name"), &ok);
        copy_field(s.mime, sizeof s.mime, jl_str(o, "mime"), &ok);
        copy_field(s.pack, sizeof s.pack, jl_str(o, "pack"), &ok);
        copy_field(s.item, sizeof s.item, jl_str(o, "item"), &ok);
        s.packed = jl_bool(o, "packed", false);   /* 来自我的贴纸包（022 T034） */
        s.size = (int64_t)jl_num(o, "size", 0);
        s.w = (int)jl_num(o, "w", 0);
        s.h = (int)jl_num(o, "h", 0);
        if (!ok || !stk_ok(&s)) continue;
        bool dup = false;
        for (int k = 0; k < *nstk && !dup; k++) dup = strcmp(stk[k].item, s.item) == 0;
        if (!dup) stk[(*nstk)++] = s;
    }
    jl_free(d);
    return true;
}

/* 最小 JSON 写出：字符串转义控制字符、引号与反斜杠 */
typedef struct { char *p; size_t n, cap; bool over; } jw;
static void jw_put(jw *w, const char *s) {
    size_t n = strlen(s);
    if (w->n + n + 1 > w->cap) { w->over = true; return; }
    memcpy(w->p + w->n, s, n + 1);
    w->n += n;
}
static void jw_str(jw *w, const char *s) {
    jw_put(w, "\"");
    for (const unsigned char *p = (const unsigned char *)s; *p && !w->over; p++) {
        char e[8];
        if (*p == '"' || *p == '\\') snprintf(e, sizeof e, "\\%c", *p);
        else if (*p < 0x20) snprintf(e, sizeof e, "\\u%04x", *p);
        else { e[0] = (char)*p; e[1] = 0; }
        jw_put(w, e);
    }
    jw_put(w, "\"");
}
static void jw_kstr(jw *w, const char *k, const char *v, bool *first) {
    jw_put(w, *first ? "\"" : ",\"");
    *first = false;
    jw_put(w, k);
    jw_put(w, "\":");
    jw_str(w, v);
}
static void jw_knum(jw *w, const char *k, long long v, bool *first) {
    char b[64];
    snprintf(b, sizeof b, "%s\"%s\":%lld", *first ? "" : ",", k, v);
    *first = false;
    jw_put(w, b);
}

bool bridge_recent_write(char emoji[][32], int nemoji, const bridge_sticker *stk, int nstk, char *out, size_t cap) {
    if (!out || !cap) return false;
    jw w = { out, 0, cap, false };
    out[0] = 0;
    jw_put(&w, "{\"v\":1,\"emoji\":[");
    for (int i = 0; i < nemoji; i++) {
        if (i) jw_put(&w, ",");
        jw_str(&w, emoji[i]);
    }
    jw_put(&w, "],\"stickers\":[");
    for (int i = 0; i < nstk; i++) {
        const bridge_sticker *s = &stk[i];
        bool first = true;
        jw_put(&w, i ? ",{" : "{");
        jw_kstr(&w, "room", s->room, &first);
        jw_kstr(&w, "key", s->key, &first);
        if (s->packed) { jw_put(&w, ",\"packed\":true"); }
        if (s->thumb[0]) jw_kstr(&w, "thumb", s->thumb, &first);
        if (s->name[0]) jw_kstr(&w, "name", s->name, &first);
        if (s->mime[0]) jw_kstr(&w, "mime", s->mime, &first);
        if (s->size > 0) jw_knum(&w, "size", s->size, &first);
        if (s->w > 0) jw_knum(&w, "w", s->w, &first);
        if (s->h > 0) jw_knum(&w, "h", s->h, &first);
        jw_kstr(&w, "pack", s->pack, &first);
        jw_kstr(&w, "item", s->item, &first);
        jw_put(&w, "}");
    }
    jw_put(&w, "]}");
    if (w.over) out[0] = 0;
    return !w.over;
}

bool bridge_sticker_json(const bridge_sticker *st, char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    if (!st || !st->key[0] || !st->pack[0] || !st->item[0]) return false;
    jw w = { out, 0, cap, false };
    bool first = true;
    jw_put(&w, "[{");
    jw_kstr(&w, "type", "image", &first);
    jw_kstr(&w, "key", st->key, &first);
    if (st->name[0]) jw_kstr(&w, "name", st->name, &first);
    if (st->mime[0]) jw_kstr(&w, "mime", st->mime, &first);
    if (st->size > 0) jw_knum(&w, "size", st->size, &first);
    if (st->w > 0) jw_knum(&w, "width", st->w, &first);
    if (st->h > 0) jw_knum(&w, "height", st->h, &first);
    if (st->thumb[0]) jw_kstr(&w, "thumbnail_key", st->thumb, &first);
    jw_put(&w, ",\"extra\":{\"sticker\":{");
    first = true;
    jw_kstr(&w, "pack_id", st->pack, &first);
    jw_kstr(&w, "item_id", st->item, &first);
    jw_put(&w, "}}}]");
    if (w.over) out[0] = 0;
    return !w.over;
}

/* ---------------------------------------------------------------- 读写来源 */

static void load(bridge *b) {
    struct br_emoji *e = em(b);
    if (!e || e->loaded) return;
    e->loaded = true;
    if (!b->src.chat_state_get) return;
    char *buf = malloc(16 * 1024 + 1);   /* 单条上限 16 KiB（cc_chat_state_get） */
    if (!buf) return;
    if (b->src.chat_state_get(b->src.core, BRIDGE_RECENT_KEY, buf, 16 * 1024 + 1) > 0 &&
        !bridge_recent_parse(buf, e->emoji, &e->nemoji, e->stk, &e->nstk)) {
        /* 版本不认得（新版客户端写的）：本次只在内存里记，不覆盖它；坏的 JSON 照常覆盖 */
        jl_doc *d = jl_parse(buf, strlen(buf), NULL, 0);
        const jl_val *root = jl_root(d);
        e->foreign = root && root->type == JL_OBJ && jl_num(root, "v", 0) != 1;
        jl_free(d);
        if (e->foreign) cc_log(CC_LOG_WARN, "emoji", "recent: unknown version, kept read-only");
    }
    free(buf);
}

static void save(bridge *b) {
    struct br_emoji *e = b->emoji;
    if (!e || !b->src.chat_state_set || e->foreign) return;
    char *buf = malloc(16 * 1024);
    if (!buf) return;
    /* 写不下（不会：16 条贴纸的字段都有上限）或来源失败（没登录等）：只在内存，记一条日志（复核 4） */
    int rc = bridge_recent_write(e->emoji, e->nemoji, e->stk, e->nstk, buf, 16 * 1024) ? b->src.chat_state_set(b->src.core, BRIDGE_RECENT_KEY, buf)
                                                                                         : CC_ERR_TOO_BIG;
    if (rc != 0) cc_log(CC_LOG_WARN, "emoji", "recent: save failed (%d)", rc);
    free(buf);
}

int bridge_recent_emoji(bridge *b, const char **out, int cap) {
    if (!b) return 0;
    load(b);
    struct br_emoji *e = b->emoji;
    if (!e) return 0;
    int n = 0;
    for (int i = 0; i < e->nemoji && n < cap; i++) out[n++] = e->emoji[i];
    return n;
}

bool bridge_recent_emoji_push(bridge *b, const char *utf8) {
    const v4_emoji_def *def = b ? panel_emoji(utf8) : NULL;
    if (!def) return false;
    utf8 = def->utf8;
    load(b);
    struct br_emoji *e = b->emoji;
    if (!e) return false;
    int at = -1;
    for (int i = 0; i < e->nemoji; i++)
        if (strcmp(e->emoji[i], utf8) == 0) at = i;
    if (at == 0) return true;   /* 已在最前：不用写 */
    int last = at >= 0 ? at : (e->nemoji < BRIDGE_RECENT_EMOJI_MAX ? e->nemoji++ : BRIDGE_RECENT_EMOJI_MAX - 1);
    memmove(e->emoji[1], e->emoji[0], sizeof e->emoji[0] * (size_t)last);
    snprintf(e->emoji[0], sizeof e->emoji[0], "%s", utf8);
    save(b);
    return true;
}

static void push_sticker(bridge *b, const bridge_sticker *st) {
    struct br_emoji *e = b->emoji;
    if (!e) return;
    int at = -1;
    for (int i = 0; i < e->nstk; i++)
        if (strcmp(e->stk[i].item, st->item) == 0) at = i;
    int last = at >= 0 ? at : (e->nstk < BRIDGE_RECENT_STICKER_MAX ? e->nstk++ : BRIDGE_RECENT_STICKER_MAX - 1);
    memmove(&e->stk[1], &e->stk[0], sizeof e->stk[0] * (size_t)last);
    e->stk[0] = *st;
    save(b);
}

/* 消息里的贴纸（不看发送状态）：加密的不算（部件拿不到明文 key，复核 4） */
bool br_sticker_of_msg(const bridge *b, const vm_msg *m, bridge_sticker *out) {
    if (!b || !m || !m->sticker || m->deleted || m->encrypted || m->kind != VM_K_IMAGE || !b->room[0]) return false;
    if (!br_nz(m->att_key) || !br_nz(m->stk_pack) || !br_nz(m->stk_item)) return false;
    bridge_sticker s;
    memset(&s, 0, sizeof s);
    bool ok = true;
    copy_field(s.room, sizeof s.room, b->room, &ok);
    copy_field(s.key, sizeof s.key, m->att_key, &ok);
    copy_field(s.thumb, sizeof s.thumb, m->att_thumb, &ok);
    copy_field(s.pack, sizeof s.pack, m->stk_pack, &ok);
    copy_field(s.item, sizeof s.item, m->stk_item, &ok);
    bool soft = true;   /* 名字与类型只是展示用：放不下就不带 */
    copy_field(s.name, sizeof s.name, m->fname, &soft);
    copy_field(s.mime, sizeof s.mime, m->att_mime, &soft);
    s.size = m->att_size > 0 ? m->att_size : 0;
    s.w = m->att_w;
    s.h = m->att_h;
    if (!ok || !stk_ok(&s)) return false;
    *out = s;
    return true;
}

bool bridge_sticker_from_msg(const bridge *b, const vm_msg *m, bridge_sticker *out) {
    /* 还没被服务端收下的（发送中、失败、不确定）不算：被拒的贴纸（没添加该贴纸包等）不该出现在面板里 */
    if (!m || m->status == VM_ST_PENDING || m->status == VM_ST_FAILED || m->status == VM_ST_UNCERTAIN) return false;
    return br_sticker_of_msg(b, m, out);
}

int bridge_stickers(bridge *b, bridge_sticker *out, int cap) {
    if (!b || !out || cap <= 0) return 0;
    load(b);
    int n = 0;
    struct br_emoji *e = b->emoji;
    bool packs_ready = bridge_packs_state(b) == BRIDGE_PK_READY;
    for (int i = 0; e && i < e->nstk && n < cap; i++) {
        /* 来自贴纸包的最近使用：包已被移除（我的贴纸包已加载过）就不再列（022 T034） */
        if (e->stk[i].packed && packs_ready && !bridge_pack_has_item(b, e->stk[i].pack, e->stk[i].item, NULL)) continue;
        out[n++] = e->stk[i];
    }
    /* 当前会话窗口里本人发过的贴纸：新的在前。别人发的不列（可能来自没添加的贴纸包，点了服务端 403；复核 2） */
    for (int i = b->msgs.count - 1; i >= 0 && n < cap; i--) {
        bridge_sticker s;
        if (!b->msgs.msgs[i].me || !bridge_sticker_from_msg(b, &b->msgs.msgs[i], &s)) continue;
        bool dup = false;
        for (int k = 0; k < n && !dup; k++) dup = strcmp(out[k].item, s.item) == 0;
        if (!dup) out[n++] = s;
    }
    return n;
}

bool bridge_can_send_sticker(const bridge *b) {
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    return c && !b->blocked && !c->peer_account_deleted && (b->src.send_sticker || b->src.send_pack_sticker);
}

/* 只能发回它原来的会话：key / 缩略图 key 属于那个会话，发到别的会话服务端拒绝（复核 1；cc_send_sticker 与贴纸包列表
 * 接入 v4 后改为按贴纸包发送） */
bool bridge_sticker_sendable(const bridge *b, const bridge_sticker *st) {
    if (!st || !bridge_can_send_sticker(b)) return false;
    /* 我已添加的贴纸包里的贴纸：任意会话都能发（cc_send_sticker 取包里的原图，022 T034） */
    if (b->src.send_pack_sticker && bridge_pack_has_item((bridge *)b, st->pack, st->item, NULL)) return true;
    return !st->packed && b->src.send_sticker && strcmp(st->room, b->room) == 0;
}

bool bridge_sticker_busy_full(bridge *b) {
    struct br_emoji *e = b ? b->emoji : NULL;
    return e && e->nreqs >= STK_REQS_MAX;
}

static void track_req(bridge *b, cc_req r, const bridge_sticker *st) {
    load(b);
    struct br_emoji *e = b->emoji;
    if (!e || e->nreqs >= STK_REQS_MAX) return;   /* 发送前已查过（bridge_sticker_busy_full），重发满了只是不再记入最近使用 */
    e->reqs[e->nreqs] = r;
    e->req_stk[e->nreqs++] = *st;   /* 服务端收下（DONE）才记入最近使用：被拒的（没添加该贴纸包等）不留在面板里 */
}

/* 重发失败的贴纸待发行：同样等服务端收下再记入最近使用、确定失败时提示（复核 4） */
void br_sticker_retry_track(bridge *b, const bridge_sticker *st, cc_req r) {
    if (r && st) track_req(b, r, st);
}

bool bridge_send_sticker(bridge *b, const bridge_sticker *st, const char *quoted_id) {
    if (!bridge_sticker_sendable(b, st) || !stk_ok(st)) return false;
    if (bridge_sticker_busy_full(b)) return false;   /* 在途满了：拒绝（调用方提示），不顶掉最旧的（复核 4） */
    char lid[CC_SEND_LOCAL_ID_LEN] = "";
    const bridge_pack_item *pit = NULL;
    if (b->src.send_pack_sticker && bridge_pack_has_item(b, st->pack, st->item, &pit)) {   /* 贴纸包里的：cc_send_sticker（022 T034） */
        bridge_sticker ps = *st;
        ps.packed = true;
        snprintf(ps.room, sizeof ps.room, "%s", b->room);
        snprintf(ps.key, sizeof ps.key, "%s", pit->key);
        ps.thumb[0] = 0;
        if (pit->name[0]) snprintf(ps.name, sizeof ps.name, "%s", pit->name);
        cc_req pr = b->src.send_pack_sticker(b->src.core, b->room, st->pack, st->item, br_nz(quoted_id) ? quoted_id : NULL, lid, sizeof lid);
        if (!pr) return false;
        track_req(b, pr, &ps);
        b->sent_pending = true;
        return true;
    }
    char json[2048];
    if (!b->src.send_sticker || !bridge_sticker_json(st, json, sizeof json)) return false;
    cc_req r = b->src.send_sticker(b->src.core, b->room, json, br_nz(quoted_id) ? quoted_id : NULL, lid, sizeof lid);
    if (!r) return false;
    track_req(b, r, st);
    b->sent_pending = true;   /* 自己发的贴底（同 bridge_send_text） */
    return true;
}

/* 贴纸发送的结果：成功不提示；确定失败给出原因（服务端拒绝：没添加该贴纸包、贴纸不存在等），取消、结果不确定不提示 */
bool br_sticker_on_event(bridge *b, const cc_event *ev) {
    struct br_emoji *e = b->emoji;
    int k = -1;
    for (int i = 0; e && i < e->nreqs; i++)
        if (e->reqs[i] == ev->req) { k = i; break; }
    if (k < 0) return false;
    bridge_op_result r;
    memset(&r, 0, sizeof r);
    bridge_sticker st = e->req_stk[k];
    snprintf(r.room, sizeof r.room, "%s", st.room);
    memmove(&e->reqs[k], &e->reqs[k + 1], sizeof e->reqs[0] * (size_t)(e->nreqs - k - 1));
    memmove(&e->req_stk[k], &e->req_stk[k + 1], sizeof e->req_stk[0] * (size_t)(e->nreqs - k - 1));
    e->nreqs--;
    if (ev->kind != CC_EV_FAILED) {
        push_sticker(b, &st);
        return true;
    }
    jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
    const jl_val *o = jl_root(d);
    r.op = BRIDGE_OP_STICKER;
    r.req = ev->req;
    r.total = 1;
    r.status = BRIDGE_RES_FAILED;
    r.fail = d ? (int)jl_num(o, "fail", CC_FAIL_UNKNOWN) : CC_FAIL_UNKNOWN;
    r.http_status = (int)jl_num(o, "status", 0);
    r.code = (int)jl_num(o, "code", 0);
    br_copy_utf8(r.server_message, sizeof r.server_message, jl_str(o, "server_message"));
    br_copy_utf8(r.reason, sizeof r.reason, jl_str(o, "reason"));   /* sticker_not_found / sticker_fetch / sticker_format */
    jl_free(d);
    if (r.fail == CC_FAIL_CANCELLED) return true;
    r.uncertain = !r.reason[0] && br_fail_uncertain(r.fail, r.http_status);   /* 原图取不到：确定没发出，sticker_fetch 可重发 */
    if (!r.uncertain) br_push_result(b, &r);
    return true;
}
