/* bridge：会话工具（022 T035）。合同见 bridge_tools.h。 */
#include "bridge_tools.h"
#include "bridge_groups.h"
#include "bridge_internal.h"
#include "bridge_usersettings.h"

#include <ctype.h>
#include <strings.h>

#define BT_POLLS 48   /* 排版时 mlay_t 保存槽指针，同一帧里用到的投票不能互相淘汰，槽数要大于一屏的投票数 */
#define BT_TRS 128
#define BT_AUTO_TR_INFLIGHT_MAX 4
#define BT_LPS 16
#define BT_PEND_MAX 48
#define BT_RESULTS_MAX 8

enum { PK_POLL_LOAD = 1, PK_POLL_CREATE, PK_POLL_VOTE, PK_POLL_UNVOTE, PK_POLL_CLOSE, PK_SEARCH, PK_SEARCH_MORE, PK_TR_STATUS,
       PK_TRANSLATE, PK_LINK, PK_CLEAR, PK_ROOM_TR, PK_SEND_TR };

struct br_tools {
    uint64_t tick;
    uint64_t frame_tick;   /* 本帧开始时的 tick：used 大于它的投票槽本帧用过，不能淘汰（br_tools_sync 里更新） */
    struct { vm_poll v; cc_req req; uint64_t used; } polls[BT_POLLS];
    struct { cc_req req; int kind; char key[257]; uint64_t serial; } pend[BT_PEND_MAX];
    int npend;
    bridge_tool_result res[BT_RESULTS_MAX];
    int nres;
    /* 搜索 */
    vm_msgsearch sv;
    vm_msgsearch_item *items;
    int cap;
    uint64_t sserial;
    int next_offset;
    /* 翻译 */
    struct { char msg[96]; vm_translation v; uint64_t used; } trs[BT_TRS];
    char vis_room[257];
    int vis_first;      /* 当前可视区（含小缓冲）最小消息下标；-1 无 */
    int vis_last;       /* 当前可视区（含小缓冲）最大消息下标；-1 无 */
    int tr_avail;       /* -1 不知道 */
    bool tr_asked;
    double tr_retry_at; /* 状态探测失败 / 取消后的重试时刻（避免每帧重发） */
    /* 链接预览 */
    struct { vm_link_preview v; uint64_t used; } lps[BT_LPS];
    int lp_enabled;     /* -1 不知道 */
    int tr_auto_acct;   /* 账号设置 translate_receive_auto：-1 不知道 */
    /* 发送前翻译：同时只有一条在途；kind 见 BRIDGE_STX_*，其余字段按 kind 取用 */
    struct {
        bool active;
        int kind;
        char room[257], quote[257];
        char *text;                 /* 译前原文（去首尾空白） */
        char url[512];              /* TEXT：输入栏预览成功的链接（译文里仍包含它才带令牌） */
        char edit_id[96];           /* EDIT */
        char **paths;               /* FILES：附件路径（副本） */
        int npaths;
        bool image_original;
        char **fids;                /* FORWARD：消息 id（副本）、目标会话 */
        int nf;
        char (*ftg)[257];
        int nt;
    } stx;
    char *filled;                   /* FILL 的结果（译文，malloc）：bridge_send_tr_take_filled 取走 */
};

/* ------------------------------------------------------------------ 真实核心的回调表 */
static cc_req c_poll_create(void *c, const char *r, const char *q, const char *const *o, size_t n, bool m) { return cc_poll_create(c, r, q, o, n, m); }
static cc_req c_poll_load(void *c, const char *id) { return cc_poll_load(c, id); }
static cc_req c_poll_vote(void *c, const char *id, const char *const *o, size_t n) { return cc_poll_vote(c, id, o, n); }
static cc_req c_poll_unvote(void *c, const char *id) { return cc_poll_unvote(c, id); }
static cc_req c_poll_close(void *c, const char *id) { return cc_poll_close(c, id); }
static cc_req c_search(void *c, const char *r, const char *q, const char *t, int off, int lim) { return cc_msg_search(c, r, q, t, off, lim); }
static cc_req c_tr_status(void *c) { return cc_translate_status(c); }
static cc_req c_translate(void *c, const char *t, const char *s, const char *g, const char *r, const char *m, bool f) {
    return cc_translate_text(c, t, s, g, r, m, f);
}
static cc_req c_translate_ctx(void *c, const char *t, const char *s, const char *g, const char *r, const char *m, bool f, const char *ctx) {
    return cc_translate_text_ctx(c, t, s, g, r, m, f, ctx);
}
static cc_req c_room_tr(void *c, const char *r, int m, const char *l) { return cc_room_translation_set(c, r, m, l); }
static cc_req c_link(void *c, const char *u) { return cc_link_preview_resolve(c, u); }
static cc_req c_clear(void *c, const char *r) { return cc_chat_clear(c, r); }
static int c_us_get(void *c, char *buf, size_t cap) { return cc_user_settings_get(c, buf, cap); }
static int c_send_tr(void *c, char *src, char *tgt) {
    cc_entitlements e;
    cc_entitlements_get(c, &e);
    if (!e.known) return CC_SEND_TR_OFF;
    snprintf(src, 4, "%s", e.has_default_pair ? e.pair_source : "zh");
    snprintf(tgt, 4, "%s", e.has_default_pair ? e.pair_target : "es");
    return e.send_translation;
}
static cc_req c_send_preview(void *c, const char *room, const char *text, const char *token) {
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    in.link_preview_token = token;
    return cc_send_message(c, room, &in, NULL, 0);
}
const bridge_tool_ops bridge_tool_core_ops = {
    c_poll_create, c_poll_load, c_poll_vote, c_poll_unvote, c_poll_close, c_search, c_tr_status, c_translate, c_room_tr, c_link,
    c_clear, c_us_get, c_send_preview, c_send_tr, c_translate_ctx,
};

/* ------------------------------------------------------------------ 状态 */
static const bridge_tool_ops *ops_of(const bridge *b) { return b ? b->src.tools : NULL; }
static struct br_tools *tl_of(bridge *b) {
    if (!b->tl) {
        b->tl = calloc(1, sizeof *b->tl);
        if (b->tl) {
            b->tl->tr_avail = b->tl->lp_enabled = b->tl->tr_auto_acct = -1;
            b->tl->vis_first = b->tl->vis_last = -1;
        }
    }
    return b->tl;
}
bool bridge_tools_supported(const bridge *b) { return ops_of(b) != NULL; }

static bool add_pend(struct br_tools *t, cc_req req, int kind, const char *key, uint64_t serial) {
    if (!req) return false;
    if (t->npend == BT_PEND_MAX) return false;   /* 满了：不受理（调用方当作失败） */
    t->pend[t->npend].req = req;
    t->pend[t->npend].kind = kind;
    snprintf(t->pend[t->npend].key, sizeof t->pend[0].key, "%s", key ? key : "");
    t->pend[t->npend].serial = serial;
    t->npend++;
    return true;
}
static bool pend_has(const struct br_tools *t, int kind, const char *key) {
    for (int i = 0; i < t->npend; i++)
        if (t->pend[i].kind == kind && (!key || strcmp(t->pend[i].key, key) == 0)) return true;
    return false;
}

static int trim_chars(const char *s, int *a, int *e) {
    if (!s) { *a = *e = 0; return 0; }
    bridge_utf8_trim(s, (int)strlen(s), a, e);
    int n = 0, len;
    for (int i = *a; i < *e; i += len) {
        br_utf8_next((const unsigned char *)s + i, *e - i, &len);
        n++;
    }
    return n;
}

/* ------------------------------------------------------------------ 投票 */
static int poll_slot(struct br_tools *t, const char *id, bool create) {
    int free_i = -1, old = -1;
    for (int i = 0; i < BT_POLLS; i++) {
        if (t->polls[i].v.state != VM_LOAD_NONE && strcmp(t->polls[i].v.id, id) == 0) return i;
        if (t->polls[i].v.state == VM_LOAD_NONE && free_i < 0) free_i = i;
        if (t->polls[i].used <= t->frame_tick && (old < 0 || t->polls[i].used < t->polls[old].used)) old = i;
    }
    if (!create) return -1;
    int s = free_i >= 0 ? free_i : old;
    if (s < 0) return -1;   /* 本帧用到的投票把槽占满了：不淘汰，调用方显示“加载中”，下一帧再取 */
    memset(&t->polls[s], 0, sizeof t->polls[s]);
    br_copy_utf8(t->polls[s].v.id, sizeof t->polls[s].v.id, id);
    t->polls[s].v.state = VM_LOAD_LOADING;
    return s;
}
static void poll_request(bridge *b, int slot) {
    struct br_tools *t = b->tl;
    const bridge_tool_ops *o = ops_of(b);
    t->polls[slot].v.state = VM_LOAD_LOADING;
    cc_req r = o && o->poll_load ? o->poll_load(b->src.core, t->polls[slot].v.id) : 0;
    if (!r || !add_pend(t, r, PK_POLL_LOAD, t->polls[slot].v.id, 0)) {
        t->polls[slot].v.state = VM_LOAD_FAILED;
        t->polls[slot].req = 0;
    } else t->polls[slot].req = r;
}
const vm_poll *bridge_poll(bridge *b, const char *poll_id) {
    static const vm_poll failed = { .state = VM_LOAD_FAILED }, busy = { .state = VM_LOAD_LOADING };
    struct br_tools *t = b && poll_id && poll_id[0] && ops_of(b) ? tl_of(b) : NULL;
    if (!t) return &failed;
    bool had = poll_slot(t, poll_id, false) >= 0;
    int s = poll_slot(t, poll_id, true);
    if (s < 0) return &busy;
    t->polls[s].used = ++t->tick;
    if (!had) poll_request(b, s);
    return &t->polls[s].v;
}
void bridge_poll_reload(bridge *b, const char *poll_id) {
    struct br_tools *t = b && poll_id && ops_of(b) ? tl_of(b) : NULL;
    if (!t) return;
    int s = poll_slot(t, poll_id, true);
    if (s >= 0 && !pend_has(t, PK_POLL_LOAD, poll_id)) poll_request(b, s);
}
bool bridge_poll_can_create(bridge *b) {
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    if (!c || c->type != VM_ROOM_GROUP || !ops_of(b) || !ops_of(b)->poll_create) return false;
    cc_group_policy p;
    return bridge_group_policy(b, c->id, &p) && p.can_create_polls;
}
bool bridge_poll_form_ok(const char *question, const char *const *options, int n, int *n_valid) {
    int a, e, valid = 0;
    int qn = trim_chars(question, &a, &e);
    bool ok = qn >= 1 && qn <= BRIDGE_POLL_Q_MAX;
    for (int i = 0; i < n; i++) {
        int on = trim_chars(options[i], &a, &e);
        if (on > BRIDGE_POLL_OPT_MAX) ok = false;
        if (on > 0) valid++;
    }
    if (n_valid) *n_valid = valid;
    return ok && valid >= 2 && valid <= BRIDGE_POLL_OPTS_MAX;
}
bool bridge_poll_busy(const bridge *b, const char *poll_id) {
    const struct br_tools *t = b ? b->tl : NULL;
    if (!t || !poll_id) return false;
    return pend_has(t, PK_POLL_VOTE, poll_id) || pend_has(t, PK_POLL_UNVOTE, poll_id) || pend_has(t, PK_POLL_CLOSE, poll_id);
}
bool bridge_poll_create_busy(const bridge *b) { return b && b->tl && pend_has(b->tl, PK_POLL_CREATE, NULL); }

bool bridge_poll_create(bridge *b, const char *question, const char *const *options, int n, bool multiple) {
    const bridge_tool_ops *o = ops_of(b);
    if (!o || !o->poll_create || b->blocked || !b->room[0] || n < 1 || n > 64 || bridge_poll_create_busy(b)) return false;
    if (!bridge_poll_form_ok(question, options, n, NULL)) return false;
    struct br_tools *t = tl_of(b);
    if (!t) return false;
    int a, e;
    trim_chars(question, &a, &e);
    char *q = malloc((size_t)(e - a) + 1);
    const char **opts = calloc((size_t)n, sizeof *opts);
    char **own = calloc((size_t)n, sizeof *own);
    int k = 0;
    bool ok = q && opts && own;
    if (ok) {
        memcpy(q, question + a, (size_t)(e - a));
        q[e - a] = 0;
        for (int i = 0; i < n; i++) {
            int oa, oe;
            if (!trim_chars(options[i], &oa, &oe)) continue;
            own[k] = malloc((size_t)(oe - oa) + 1);
            if (!own[k]) { ok = false; break; }
            memcpy(own[k], options[i] + oa, (size_t)(oe - oa));
            own[k][oe - oa] = 0;
            opts[k] = own[k];
            k++;
        }
    }
    cc_req r = ok ? o->poll_create(b->src.core, b->room, q, opts, (size_t)k, multiple) : 0;
    bool sent = r && add_pend(t, r, PK_POLL_CREATE, b->room, 0);
    for (int i = 0; own && i < k; i++) free(own[i]);
    free(own);
    free(opts);
    free(q);
    return sent;
}
static bool poll_cmd(bridge *b, int kind, const char *poll_id, const char *const *ids, int n) {
    const bridge_tool_ops *o = ops_of(b);
    if (!o || b->blocked || !poll_id || !poll_id[0] || bridge_poll_busy(b, poll_id)) return false;
    struct br_tools *t = tl_of(b);
    if (!t) return false;
    int s = poll_slot(t, poll_id, false);
    if (s >= 0 && t->polls[s].v.closed) return false;
    cc_req r = 0;
    if (kind == PK_POLL_VOTE) r = o->poll_vote && n >= 1 ? o->poll_vote(b->src.core, poll_id, ids, (size_t)n) : 0;
    else if (kind == PK_POLL_UNVOTE) r = o->poll_unvote ? o->poll_unvote(b->src.core, poll_id) : 0;
    else if (kind == PK_POLL_CLOSE) r = o->poll_close ? o->poll_close(b->src.core, poll_id) : 0;
    return r && add_pend(t, r, kind, poll_id, 0);
}
bool bridge_poll_vote(bridge *b, const char *poll_id, const char *const *ids, int n) {
    if (!b || !ids || n < 1 || n > BRIDGE_POLL_OPTS_MAX) return false;
    return poll_cmd(b, PK_POLL_VOTE, poll_id, ids, n);
}
bool bridge_poll_unvote(bridge *b, const char *poll_id) { return b && poll_cmd(b, PK_POLL_UNVOTE, poll_id, NULL, 0); }
bool bridge_poll_close(bridge *b, const char *poll_id) { return b && poll_cmd(b, PK_POLL_CLOSE, poll_id, NULL, 0); }

static void poll_apply(bridge *b, int slot, const jl_val *o) {
    struct br_tools *t = b->tl;
    vm_poll *v = &t->polls[slot].v;
    const jl_val *p = jl_get(o, "poll");
    if (!p) { v->state = VM_LOAD_FAILED; return; }
    br_copy_utf8(v->question, sizeof v->question, jl_str(p, "question"));
    v->multiple = jl_bool(p, "multiple", false);
    v->closed = jl_bool(p, "closed", false);
    const char *self = bridge_self_id(b);
    v->creator_me = self && br_same_str(jl_str(p, "creator_id"), self);
    const jl_val *mine = jl_get(o, "my_option_ids");
    const jl_val *opts = jl_get(o, "options");
    v->nopt = 0;
    v->nmine = 0;
    v->total = 0;
    for (size_t i = 0; i < jl_count(opts) && v->nopt < BRIDGE_POLL_OPTS_MAX; i++) {
        const jl_val *x = jl_at(opts, i);
        vm_poll_opt *po = &v->opts[v->nopt++];
        br_copy_utf8(po->id, sizeof po->id, jl_str(x, "id"));
        br_copy_utf8(po->label, sizeof po->label, jl_str(x, "label"));
        po->votes = (int)jl_num(x, "vote_count", 0);
        po->mine = false;
        for (size_t k = 0; k < jl_count(mine); k++) {
            const jl_val *m = jl_at(mine, k);
            if (m && m->type == JL_STR && strcmp(m->str, po->id) == 0) po->mine = true;
        }
        v->nmine += po->mine;
        v->total += po->votes;
    }
    int tv = (int)jl_num(o, "total_votes", -1);
    if (tv >= 0) v->total = tv;
    v->state = v->nopt >= 2 ? VM_LOAD_READY : VM_LOAD_FAILED;
}

/* ------------------------------------------------------------------ 搜索 */
static void search_clear_items(bridge *b) {
    struct br_tools *t = b->tl;
    br_bury(b, GV_MEM, t->items);
    t->items = NULL;
    t->cap = 0;
    t->sv.items = NULL;
    t->sv.count = 0;
}
static bool search_start(bridge *b, const char *query, bool global) {
    const bridge_tool_ops *o = ops_of(b);
    if (!o || !o->msg_search || b->blocked || (!global && !b->room[0]) || !query) return false;
    int a, e;
    bridge_utf8_trim(query, (int)strlen(query), &a, &e);
    if (e - a < 1 || e - a > BRIDGE_SEARCH_Q_MAX) return false;
    struct br_tools *t = tl_of(b);
    if (!t) return false;
    char q[BRIDGE_SEARCH_Q_MAX + 1];
    memcpy(q, query + a, (size_t)(e - a));
    q[e - a] = 0;
    search_clear_items(b);
    t->sserial++;
    memset(&t->sv, 0, sizeof t->sv);
    snprintf(t->sv.query, sizeof t->sv.query, "%s", q);
    t->sv.total = -1;
    t->sv.global = global;
    t->next_offset = 0;
    const char *room = global ? NULL : b->room;
    cc_req r = o->msg_search(b->src.core, room, q, NULL, 0, BRIDGE_MSGSEARCH_PAGE);
    if (!r || !add_pend(t, r, PK_SEARCH, global ? "" : b->room, t->sserial)) {
        t->sv.state = VM_LOAD_FAILED;
        return true;   /* 提交失败也算受理：界面显示失败与“重试” */
    }
    t->sv.state = VM_LOAD_LOADING;
    return true;
}
bool bridge_msgsearch(bridge *b, const char *query) { return search_start(b, query, false); }
bool bridge_msgsearch_global(bridge *b, const char *query) { return search_start(b, query, true); }
bool bridge_msgsearch_more(bridge *b) {
    const bridge_tool_ops *o = ops_of(b);
    struct br_tools *t = b ? b->tl : NULL;
    if (!o || !t || t->sv.state != VM_LOAD_READY || !t->sv.has_more || t->sv.loading_more || (!t->sv.global && !b->room[0])) return false;
    cc_req r = o->msg_search(b->src.core, t->sv.global ? NULL : b->room, t->sv.query, NULL, t->next_offset, BRIDGE_MSGSEARCH_PAGE);
    if (!r || !add_pend(t, r, PK_SEARCH_MORE, t->sv.global ? "" : b->room, t->sserial)) return false;
    t->sv.loading_more = true;
    return true;
}
void bridge_msgsearch_clear(bridge *b) {
    struct br_tools *t = b ? b->tl : NULL;
    if (!t) return;
    search_clear_items(b);
    t->sserial++;   /* 在途的结果作废 */
    memset(&t->sv, 0, sizeof t->sv);
    t->sv.total = -1;
}
const vm_msgsearch *bridge_msgsearch_result(const bridge *b) {
    static const vm_msgsearch none = { .total = -1 };
    return b && b->tl ? &b->tl->sv : &none;
}
static void search_done(bridge *b, const jl_val *o, bool more) {
    struct br_tools *t = b->tl;
    const char *un = jl_str(o, "unavailable");
    if (un) {
        t->sv.unavailable = strcmp(un, "relay_only") == 0 ? VM_SEARCH_RELAY_ONLY : VM_SEARCH_E2EE;
        t->sv.state = VM_LOAD_READY;
        t->sv.loading_more = false;
        t->sv.has_more = false;
        return;
    }
    const jl_val *rs = jl_get(o, "results");
    int add = (int)jl_count(rs);
    int need = t->sv.count + add;
    if (need > t->cap) {
        int nc = need < 64 ? 64 : need * 2;
        vm_msgsearch_item *ni = calloc((size_t)nc, sizeof *ni);
        if (!ni) { t->sv.state = more ? VM_LOAD_READY : VM_LOAD_FAILED; t->sv.loading_more = false; return; }
        if (t->items) memcpy(ni, t->items, sizeof *ni * (size_t)t->sv.count);
        br_bury(b, GV_MEM, t->items);   /* 本帧已拿到的指针在帧末绘制时仍有效 */
        t->items = ni;
        t->cap = nc;
    }
    for (int i = 0; i < add; i++) {
        const jl_val *x = jl_at(rs, (size_t)i);
        vm_msgsearch_item *it = &t->items[t->sv.count++];
        memset(it, 0, sizeof *it);
        br_copy_utf8(it->id, sizeof it->id, jl_str(x, "id"));
        br_copy_utf8(it->room_id, sizeof it->room_id, jl_str(x, "room_id"));
        br_copy_utf8(it->room_name, sizeof it->room_name, jl_str(x, "room_name"));
        br_copy_utf8(it->sender_name, sizeof it->sender_name, jl_str(x, "sender_name"));
        br_copy_utf8(it->type, sizeof it->type, jl_str(x, "message_type"));
        br_copy_utf8(it->content, sizeof it->content, jl_str(x, "content"));
        const char *ts = jl_str(x, "timestamp");
        it->ts_ms = ts ? br_iso_to_ms(ts) : (int64_t)jl_num(x, "timestamp", 0);
    }
    t->sv.items = t->items;
    t->sv.has_more = jl_bool(o, "has_more", false);
    t->sv.total = (int)jl_num(o, "total", -1);
    t->next_offset = (int)jl_num(o, "next_offset", t->next_offset + add);
    t->sv.state = VM_LOAD_READY;
    t->sv.loading_more = false;
}

/* ------------------------------------------------------------------ 翻译 */
static int tr_slot(struct br_tools *t, const char *msg, bool create) {
    int free_i = -1, old = -1;
    for (int i = 0; i < BT_TRS; i++) {
        if (t->trs[i].v.state != VM_TR_NONE && strcmp(t->trs[i].msg, msg) == 0) return i;
        if (t->trs[i].v.state == VM_TR_NONE && free_i < 0) free_i = i;
        /* 不淘汰在途槽，避免覆盖正在加载的请求状态 */
        if (t->trs[i].v.state != VM_TR_NONE && t->trs[i].v.state != VM_TR_LOADING &&
            (old < 0 || t->trs[i].used < t->trs[old].used))
            old = i;
    }
    if (!create) return -1;
    int s = free_i >= 0 ? free_i : old;
    if (s < 0) return -1;
    memset(&t->trs[s], 0, sizeof t->trs[s]);
    br_copy_utf8(t->trs[s].msg, sizeof t->trs[s].msg, msg);
    return s;
}
static const char *default_target(void) {
    ui_lang l = ui_i18n_lang();
    return l == UI_LANG_ZH || l == UI_LANG_ZH_HANT ? "zh" : l == UI_LANG_ES ? "es" : "en";
}
/* 翻译目标语言：设置里选了就用设置（中文需 i18n.translation_zh 权益，同设置页），“跟随界面”才用界面语言 */
static const char *resolve_target(const bridge *b) {
    const vm_usersettings *us = bridge_us(b);
    const char *t = us && us->supported == 1 ? us->tr_target : "";
    if (!strcmp(t, "en") || !strcmp(t, "es")) return t;
    if (!strcmp(t, "zh") && bridge_us_feature(b, CC_FEAT_TRANSLATION_ZH)) return t;
    return default_target();
}
/* 能翻译：文字消息，或带说明文字的图片 / 文件 / 视频（text 已是说明文字，不是“[图片]”占位摘要）；语音、贴纸、投票、系统与已删除的不能 */
bool bridge_msg_translatable(const vm_msg *m) {
    if (!m || !m->text || !m->text[0] || m->sticker) return false;
    return m->kind == VM_K_TEXT || m->kind == VM_K_IMAGE || m->kind == VM_K_FILE;
}
static bool is_ctx_space(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }
/* 接收自动翻译的正文启发式过滤：跳过空白、无字母（纯数字/表情/符号）、纯 URL、邮箱、@handle、
 * 以及不含空白的字母+数字混杂单串（如账号/口令 "susan27"、"YB122204"）；手动翻译不受此限制。 */
bool bridge_auto_translatable_text(const char *text) {
    if (!text) return false;
    int a = 0, e = 0;
    if (trim_chars(text, &a, &e) < 1) return false;
    const char *s = text + a;
    size_t n = (size_t)(e - a);
    bool has_space = false, has_letter = false, all_ascii_tok = true;
    bool has_ascii_alpha = false, has_ascii_digit = false, has_at = false, has_dot = false;
    for (size_t i = 0; i < n;) {
        int len = 1;
        uint32_t cp = br_utf8_next((const unsigned char *)s + i, (int)(n - i), &len);
        if (len < 1) len = 1;
        if (cp <= 0x7F && is_ctx_space((unsigned char)cp)) has_space = true;
        if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z')) {
            has_letter = true;
            has_ascii_alpha = true;
        } else if (cp >= '0' && cp <= '9') {
            has_ascii_digit = true;
        } else if (cp == '@') {
            has_at = true;
            all_ascii_tok = false;
        } else if (cp == '.') {
            has_dot = true;
            all_ascii_tok = false;
        } else if (cp == '_' || cp == '-') {
            /* 常见账号/工号分隔符，仍视为 token */
        } else {
            all_ascii_tok = false;
            if ((cp >= 0x00C0 && cp <= 0x024F) || (cp >= 0x0370 && cp <= 0x1FFF) ||
                (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) ||
                (cp >= 0xF900 && cp <= 0xFAFF))
                has_letter = true;
        }
        i += (size_t)len;
    }
    if (!has_letter) return false;
    if (!has_space) {
        if ((n >= 7 && strncasecmp(s, "http://", 7) == 0) ||
            (n >= 8 && strncasecmp(s, "https://", 8) == 0) ||
            (n >= 4 && strncasecmp(s, "www.", 4) == 0) ||
            s[0] == '@' || (has_at && has_dot))
            return false;
        if (all_ascii_tok && has_ascii_alpha && has_ascii_digit) return false;
    }
    return true;
}
static bool ctx_trim_cap(const char *s, char *out, size_t cap) {
    if (!s || !cap) return false;
    while (*s && is_ctx_space((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && is_ctx_space((unsigned char)s[len - 1])) len--;
    if (!len) return false;
    size_t pos = 0, chars = 0;
    while (pos < len && chars < 240) {
        unsigned char c = (unsigned char)s[pos];
        size_t step = 1;
        if ((c & 0xE0) == 0xC0) step = 2;
        else if ((c & 0xF0) == 0xE0) step = 3;
        else if ((c & 0xF8) == 0xF0) step = 4;
        if (pos + step > len || pos + step >= cap) break;
        memcpy(out + pos, s + pos, step);
        pos += step;
        chars++;
    }
    while (pos > 0 && is_ctx_space((unsigned char)out[pos - 1])) pos--;
    out[pos] = 0;
    return pos > 0;
}
static bool ctx_append_item(char *buf, size_t cap, size_t *len, int *count, const char *role, const char *text) {
    char trimmed[240 * 4 + 1];
    if (!ctx_trim_cap(text, trimmed, sizeof trimmed)) return false;
    if (*len + 32 >= cap) return false;
    if (*count == 0) buf[(*len)++] = '[';
    else buf[(*len)++] = ',';
    int h = snprintf(buf + *len, cap - *len, "{\"role\":\"%s\",\"text\":\"", role);
    if (h < 0 || (size_t)h >= cap - *len) return false;
    *len += (size_t)h;
    for (const unsigned char *p = (const unsigned char *)trimmed; *p; p++) {
        if (*len + 8 >= cap) return false;
        switch (*p) {
        case '"': buf[(*len)++] = '\\'; buf[(*len)++] = '"'; break;
        case '\\': buf[(*len)++] = '\\'; buf[(*len)++] = '\\'; break;
        case '\n': buf[(*len)++] = '\\'; buf[(*len)++] = 'n'; break;
        case '\r': buf[(*len)++] = '\\'; buf[(*len)++] = 'r'; break;
        case '\t': buf[(*len)++] = '\\'; buf[(*len)++] = 't'; break;
        default:
            if (*p < 0x20) {
                *len += (size_t)snprintf(buf + *len, cap - *len, "\\u%04x", *p);
            } else {
                buf[(*len)++] = (char)*p;
            }
            break;
        }
    }
    if (*len + 4 >= cap) return false;
    buf[(*len)++] = '"';
    buf[(*len)++] = '}';
    buf[*len] = 0;
    (*count)++;
    return true;
}
static char *build_translate_context_json(const bridge *b, const char *msg_id) {
    if (!b || !msg_id || !msg_id[0] || !b->msgs.msgs || b->msgs.count <= 0) return NULL;
    int idx = -1;
    for (int i = b->msgs.count - 1; i >= 0; i--) {
        if (b->msgs.msgs[i].id && strcmp(b->msgs.msgs[i].id, msg_id) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) return NULL;
    const vm_msg *target = &b->msgs.msgs[idx];
    const vm_msg *prev[3];
    int nprev = 0;
    for (int i = idx - 1; i >= 0 && nprev < 3; i--) {
        const vm_msg *pm = &b->msgs.msgs[i];
        if (pm->deleted || pm->del_kind != CC_MSG_DEL_NONE || pm->encrypted || !br_server_msg(pm) || !bridge_msg_translatable(pm))
            continue;
        if (target->has_quote && target->quote_id && target->quote_id[0] && pm->id && strcmp(pm->id, target->quote_id) == 0)
            continue;
        char probe[240 * 4 + 1];
        if (!ctx_trim_cap(pm->text, probe, sizeof probe)) continue;
        prev[nprev++] = pm;
    }
    bool use_quote = target->has_quote && !target->quote_deleted && target->quote_text && target->quote_text[0];
    if (use_quote && target->quote_id && target->quote_id[0]) {
        const vm_msg *q = br_msg_by_id(b, target->quote_id);
        if (q && (q->encrypted || q->deleted || q->del_kind != CC_MSG_DEL_NONE)) use_quote = false;
    }
    if (nprev == 0 && !use_quote) return NULL;
    size_t cap = 4096 * 4;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    buf[0] = 0;
    size_t len = 0;
    int count = 0;
    for (int i = nprev - 1; i >= 0; i--) {
        const vm_msg *pm = prev[i];
        ctx_append_item(buf, cap, &len, &count, pm->me ? "self" : "peer", pm->text);
    }
    if (use_quote) ctx_append_item(buf, cap, &len, &count, "reply", target->quote_text);
    if (count == 0 || len + 2 > cap) {
        free(buf);
        return NULL;
    }
    buf[len++] = ']';
    buf[len] = 0;
    return buf;
}
static bool translate_submit(bridge *b, const char *msg_id, const char *text, const char *target, bool refresh, bool automatic) {
    const bridge_tool_ops *o = ops_of(b);
    if (!o || !o->translate_text || b->blocked || !b->room[0] || !msg_id || !msg_id[0] || !text) return false;
    int a, e;
    int n = trim_chars(text, &a, &e);
    if (n < 1 || n > 5000) return false;
    struct br_tools *t = tl_of(b);
    if (!t) return false;
    if (pend_has(t, PK_TRANSLATE, msg_id)) return true;
    int s = tr_slot(t, msg_id, true);
    if (s < 0) return false;   /* 所有槽都在途：本轮不再发，避免发出无槽跟踪的请求 */
    char *src = malloc((size_t)(e - a) + 1);
    if (!src) {
        memset(&t->trs[s], 0, sizeof t->trs[s]);
        return false;
    }
    memcpy(src, text + a, (size_t)(e - a));
    src[e - a] = 0;
    const char *dst = target && target[0] ? target : resolve_target(b);
    char *ctx_json = o->translate_text_ctx ? build_translate_context_json(b, msg_id) : NULL;
    cc_req r = o->translate_text_ctx ? o->translate_text_ctx(b->src.core, src, "auto", dst, b->room, msg_id, refresh, ctx_json)
                                     : o->translate_text(b->src.core, src, "auto", dst, b->room, msg_id, refresh);
    free(ctx_json);
    free(src);
    if (!r || !add_pend(t, r, PK_TRANSLATE, msg_id, automatic ? 1 : 0)) {
        memset(&t->trs[s], 0, sizeof t->trs[s]);
        return false;
    }
    t->trs[s].used = ++t->tick;
    t->trs[s].v.state = VM_TR_LOADING;
    if (!automatic) br_rebuild_msgs(b);
    return true;
}
bool bridge_translate_msg(bridge *b, const char *msg_id, const char *text, const char *target, bool refresh) {
    return translate_submit(b, msg_id, text, target, refresh, false);
}
const vm_translation *bridge_translation(const bridge *b, const char *msg_id) {
    if (!b || !b->tl || !msg_id) return NULL;
    for (int i = 0; i < BT_TRS; i++)
        if (b->tl->trs[i].v.state != VM_TR_NONE && strcmp(b->tl->trs[i].msg, msg_id) == 0)
            return b->tl->trs[i].v.state == VM_TR_HIDDEN ? NULL : &b->tl->trs[i].v;
    return NULL;
}
void bridge_translation_drop(bridge *b, const char *msg_id) {
    if (!b || !b->tl || !msg_id) return;
    int s = tr_slot(b->tl, msg_id, false);
    if (s < 0) return;
    if (b->tl->trs[s].v.state == VM_TR_LOADING) return;   /* 在途的等结果 */
    b->tl->trs[s].v.state = VM_TR_HIDDEN;   /* 留着记录：自动翻译不再翻这条 */
    br_rebuild_msgs(b);
}
int bridge_translate_available(bridge *b) {
    const bridge_tool_ops *o = ops_of(b);
    struct br_tools *t = o && o->translate_status ? tl_of(b) : NULL;
    if (!t) return 0;
    if ((t->tr_avail < 0 || (t->tr_avail == 0 && t->tr_retry_at > 0)) && !t->tr_asked && b->now >= t->tr_retry_at) {
        t->tr_asked = true;
        cc_req r = o->translate_status(b->src.core);
        if (!r || !add_pend(t, r, PK_TR_STATUS, "", 0)) { t->tr_asked = false; t->tr_retry_at = b->now + 2.0; return -1; }
    }
    return t->tr_avail;
}
bool bridge_room_translation_set(bridge *b, int mode) {
    const bridge_tool_ops *o = ops_of(b);
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    if (!o || !o->room_translation_set || !c || b->blocked || mode < 0 || mode > 2 || c->type == VM_ROOM_SAVED) return false;
    struct br_tools *t = tl_of(b);
    if (!t || pend_has(t, PK_ROOM_TR, c->id)) return false;
    cc_req r = o->room_translation_set(b->src.core, c->id, mode, c->translate_peer_lang[0] ? c->translate_peer_lang : NULL);
    return r && add_pend(t, r, PK_ROOM_TR, c->id, 0);
}

/* ------------------------------------------------------------------ 发送前翻译 */
int bridge_send_tr_tier(const bridge *b, char *src, char *tgt) {
    const bridge_tool_ops *o = ops_of(b);
    char s[4] = "zh", g[4] = "es";
    int tier = o && o->send_translation ? o->send_translation(b->src.core, s, g) : CC_SEND_TR_OFF;
    if (tier != CC_SEND_TR_OPTIONAL && tier != CC_SEND_TR_FORCED) tier = CC_SEND_TR_OFF;
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    if (c && c->type == VM_ROOM_SAVED) tier = CC_SEND_TR_OFF;   /* 收藏夹是自己的笔记：不翻译（接收侧同样排除） */
    if (src) snprintf(src, 4, "%s", s);
    if (tgt) snprintf(tgt, 4, "%s", g);
    return tier;
}
bool bridge_send_tr_keep(const bridge *b) {
    const vm_usersettings *us = bridge_us(b);
    return us && us->supported == 1 ? us->tr_keep : true;
}
bool bridge_send_tr_busy(const bridge *b) { return b && b->tl && b->tl->stx.active; }

/* 译文 / 原文 → 要发的正文与译前原文（malloc；*original 没有为 NULL）。译文为空或与原文相同（不需要翻译）时只发原文、不带 original_text；
 * keep_original 关闭时只发译文、不带 original_text。正文不会拼接原文：旧客户端的“译文\n\n原文”拼接已废弃 */
bool bridge_send_tr_split(const char *original, const char *translated, bool keep_original, char **content, char **orig_out) {
    *content = *orig_out = NULL;
    int a = 0, e = 0, ta = 0, te = 0;
    if (original) trim_chars(original, &a, &e);
    if (translated) trim_chars(translated, &ta, &te);
    size_t on = (size_t)(e - a), tn = (size_t)(te - ta);
    bool use_tr = translated && tn > 0 && !(tn == on && memcmp(translated + ta, original + a, on) == 0);
    const char *c = use_tr ? translated + ta : original ? original + a : "";
    size_t cn = use_tr ? tn : on;
    *content = malloc(cn + 1);
    if (!*content) return false;
    memcpy(*content, c, cn);
    (*content)[cn] = 0;
    if (use_tr && keep_original && on) {
        *orig_out = malloc(on + 1);
        if (!*orig_out) {
            free(*content);
            *content = NULL;
            return false;
        }
        memcpy(*orig_out, original + a, on);
        (*orig_out)[on] = 0;
    }
    return true;
}

/* Unicode 字母的近似判断（同服务端 translation_protect 的 char::is_alphabetic 的用途：只用来判断“有没有要翻译的文字”）：
 * ASCII 字母、Latin-1 字母、其余 U+0100 以上扣掉标点 / 符号 / 箭头 / 表情 / 私用区 / 全角标点这些块。数字不算 */
static bool cp_is_letter(uint32_t c) {
    if (c < 0x80) return (c | 0x20) >= 'a' && (c | 0x20) <= 'z';
    if (c < 0x100) return c == 0xAA || c == 0xB5 || c == 0xBA || (c >= 0xC0 && c != 0xD7 && c != 0xF7);
    if (c >= 0x2000 && c <= 0x2BFF) return false;   /* 标点、符号、箭头、数学、几何、装饰符号 */
    if (c >= 0x3000 && c <= 0x303F) return false;   /* CJK 标点 */
    if (c >= 0xFE00 && c <= 0xFE0F) return false;   /* 变体选择符 */
    if (c >= 0xFE30 && c <= 0xFE6F) return false;   /* CJK 兼容标点 */
    if (c >= 0xFF00 && c <= 0xFF20) return false;   /* 全角标点与数字 */
    if (c >= 0xFF3B && c <= 0xFF40) return false;
    if (c >= 0xE000 && c <= 0xF8FF) return false;   /* 私用区 */
    if (c >= 0x1F000 && c <= 0x1FAFF) return false; /* 表情与符号 */
    if (c >= 0x300 && c <= 0x36F) return false;     /* 组合附加符 */
    return true;
}
static bool url_char(unsigned char ch) {
    return ch < 0x80 && (isalnum(ch) || strchr("-._~:/?#[]@!$&()*+,;=%", ch) != NULL);
}
/* 去掉服务端会保护的链接与 @提及后，还有没有要翻译的文字（只剩链接 / 提及 / 数字 / 表情 / 标点时不需要翻译，翻译服务不可用时也照常发）。
 * 判断偏保守：拿不准（邮箱等）按“需要”，宁可多请求一次也不把没翻译的文字发出去 */
bool bridge_send_tr_needed(const char *text) {
    if (!text) return false;
    size_t n = strlen(text);
    for (size_t i = 0; i < n;) {
        const char *p = text + i;
        bool url = !strncasecmp(p, "http://", 7) || !strncasecmp(p, "https://", 8) || !strncmp(p, "ftp://", 6) || !strncmp(p, "www.", 4);
        if (url && (i == 0 || !isalnum((unsigned char)text[i - 1]))) {
            while (i < n && url_char((unsigned char)text[i])) i++;
            continue;
        }
        if (*p == '@' && (i == 0 || !isalnum((unsigned char)text[i - 1]))) {   /* @提及：到空白或标点为止（不含邮箱：前面是字母数字的 @） */
            size_t j = i + 1;
            while (j < n) {
                unsigned char ch = (unsigned char)text[j];
                if (ch <= ' ' || strchr("@<>\"'()[],.;:!?", ch)) break;
                int len;
                uint32_t cp = br_utf8_next((const unsigned char *)text + j, (int)(n - j), &len);
                if (cp == 0x2018 || cp == 0x2019 || cp == 0x201C || cp == 0x201D || cp == 0xFF0C || cp == 0x3002 || cp == 0xFF01 ||
                    cp == 0xFF1F || cp == 0x3001 || cp == 0xFF1B || cp == 0xFF1A || cp == 0xFF08 || cp == 0xFF09 || cp == 0x3010 || cp == 0x3011)
                    break;
                j += (size_t)(len > 0 ? len : 1);
            }
            if (j > i + 1) {
                i = j;
                continue;
            }
        }
        int len;
        uint32_t cp = br_utf8_next((const unsigned char *)p, (int)(n - i), &len);
        if (cp_is_letter(cp)) return true;
        i += (size_t)(len > 0 ? len : 1);
    }
    return false;
}

/* “译到输入框”之后用户改了多少：公共前缀 + 公共后缀（不重叠）达到较长一方的一半以上算小改（沿用暂存的原文），否则算大改 / 重写 */
bool bridge_text_mostly_same(const char *a, const char *b) {
    int a0, a1, b0, b1;
    int na = a ? trim_chars(a, &a0, &a1) : 0, nb = b ? trim_chars(b, &b0, &b1) : 0;
    if (na < 1 || nb < 1) return false;
    size_t la = (size_t)(a1 - a0), lb = (size_t)(b1 - b0);
    const char *pa = a + a0, *pb = b + b0;
    size_t pre = 0;
    while (pre < la && pre < lb && pa[pre] == pb[pre]) pre++;
    size_t suf = 0;
    while (suf < la - pre && suf < lb - pre && pa[la - 1 - suf] == pb[lb - 1 - suf]) suf++;
    size_t longer = la > lb ? la : lb;
    return (pre + suf) * 2 >= longer;
}

static void stx_clear(struct br_tools *t) {
    free(t->stx.text);
    for (int i = 0; i < t->stx.npaths; i++) free(t->stx.paths[i]);
    free(t->stx.paths);
    for (int i = 0; i < t->stx.nf; i++) free(t->stx.fids[i]);
    free(t->stx.fids);
    free(t->stx.ftg);
    memset(&t->stx, 0, sizeof t->stx);
}
static char *dup_n(const char *s, size_t n) {
    char *p = malloc(n + 1);
    if (p) {
        memcpy(p, s, n);
        p[n] = 0;
    }
    return p;
}

bool bridge_send_tr_begin(bridge *b, const bridge_send_tr_job *job) {
    const bridge_tool_ops *o = ops_of(b);
    if (!o || !o->translate_text || !job || b->blocked || !b->room[0] || !job->text) return false;
    char tgt[4];
    if (bridge_send_tr_tier(b, NULL, tgt) == CC_SEND_TR_OFF) return false;
    int a, e;
    int n = trim_chars(job->text, &a, &e);
    if (n < 1 || n > 5000) return false;
    struct br_tools *t = tl_of(b);
    if (!t || t->stx.active) return false;
    if (job->kind < BRIDGE_STX_TEXT || job->kind > BRIDGE_STX_FILL) return false;
    if (job->kind == BRIDGE_STX_EDIT && (!job->edit_id || !job->edit_id[0] || strlen(job->edit_id) >= sizeof t->stx.edit_id)) return false;
    if (job->kind == BRIDGE_STX_FILES && (!job->paths || job->npaths < 1 || job->npaths > BRIDGE_ATTACH_MAX)) return false;
    if (job->kind == BRIDGE_STX_FORWARD && (!job->fwd_ids || job->nfwd < 1 || !job->fwd_targets || job->ntargets < 1)) return false;
    char *src = dup_n(job->text + a, (size_t)(e - a));
    if (!src) return false;
    cc_req r = o->translate_text(b->src.core, src, "auto", tgt, NULL, NULL, false);   /* 不带消息 id：不进译文缓存 */
    if (!r || !add_pend(t, r, PK_SEND_TR, b->room, 0)) {
        free(src);
        return false;
    }
    stx_clear(t);
    t->stx.active = true;
    t->stx.kind = job->kind;
    t->stx.text = src;
    snprintf(t->stx.room, sizeof t->stx.room, "%s", b->room);
    snprintf(t->stx.quote, sizeof t->stx.quote, "%s", job->quote_id ? job->quote_id : "");
    snprintf(t->stx.url, sizeof t->stx.url, "%s", job->link_url ? job->link_url : "");
    snprintf(t->stx.edit_id, sizeof t->stx.edit_id, "%s", job->edit_id ? job->edit_id : "");
    t->stx.image_original = job->image_original;
    /* 附件路径与转发批次复制一份（页面的托盘 / 弹窗在等待期间可能变）；复制失败按不受理处理（翻译请求已发出，结果到了丢弃） */
    bool ok = true;
    if (job->kind == BRIDGE_STX_FILES) {
        t->stx.paths = calloc((size_t)job->npaths, sizeof *t->stx.paths);
        ok = t->stx.paths != NULL;
        for (int i = 0; ok && i < job->npaths; i++) {
            t->stx.paths[i] = dup_n(job->paths[i], strlen(job->paths[i]));
            ok = t->stx.paths[i] != NULL;
            t->stx.npaths = i + 1;
        }
    } else if (job->kind == BRIDGE_STX_FORWARD) {
        t->stx.fids = calloc((size_t)job->nfwd, sizeof *t->stx.fids);
        t->stx.ftg = calloc((size_t)job->ntargets, sizeof *t->stx.ftg);
        ok = t->stx.fids && t->stx.ftg;
        for (int i = 0; ok && i < job->nfwd; i++) {
            t->stx.fids[i] = dup_n(job->fwd_ids[i], strlen(job->fwd_ids[i]));
            ok = t->stx.fids[i] != NULL;
            t->stx.nf = i + 1;
        }
        for (int i = 0; ok && i < job->ntargets; i++) snprintf(t->stx.ftg[i], sizeof t->stx.ftg[i], "%s", job->fwd_targets[i]);
        t->stx.nt = ok ? job->ntargets : 0;
    }
    if (!ok) {
        bridge_cancel(b, r);   /* 结果会以取消到达；pend 里的记录照常消化 */
        stx_clear(t);
        return false;
    }
    return true;
}
bool bridge_send_translated(bridge *b, const char *text, const char *quoted_id) {
    bridge_send_tr_job j = { .kind = BRIDGE_STX_TEXT, .text = text, .quote_id = quoted_id };
    return bridge_send_tr_begin(b, &j);
}
char *bridge_send_tr_take_filled(bridge *b) {
    if (!b || !b->tl) return NULL;
    char *s = b->tl->filled;
    b->tl->filled = NULL;
    return s;
}

static void push_result(struct br_tools *t, const bridge_tool_result *r);
static void send_tr_done(bridge *b, struct br_tools *t, bool done, bool cancelled, const jl_val *o, bridge_tool_result *r) {
    r->stx_kind = t->stx.kind;
    char room[257];
    snprintf(room, sizeof room, "%s", t->stx.room);
    if (done && strcmp(room, b->room) != 0) {   /* 翻译期间换了会话：不发（正文还在原会话的草稿里） */
        r->status = BRIDGE_RES_CANCELLED;
    } else if (done) {
        const char *tr = jl_str(o, "text");
        bool keep = bridge_send_tr_keep(b);
        char *content = NULL, *orig = NULL;
        bool ok = tr && tr[0] && bridge_send_tr_split(t->stx.text, tr, keep, &content, &orig) && content && content[0];
        if (ok) {
            const char *quote = t->stx.quote[0] ? t->stx.quote : NULL;
            switch (t->stx.kind) {
            case BRIDGE_STX_TEXT: ok = bridge_send_text_full(b, content, quote, t->stx.url, orig); break;
            case BRIDGE_STX_FILES:
                ok = bridge_send_files_ex(b, (const char *const *)t->stx.paths, t->stx.npaths, content, quote, t->stx.image_original, orig);
                break;
            case BRIDGE_STX_EDIT: {
                cc_req er = bridge_edit_ex(b, t->stx.edit_id, content, orig);
                r->submit_req = er;
                ok = er != 0;
                break;
            }
            case BRIDGE_STX_FORWARD:
                ok = bridge_forward_ex(b, (const char *const *)t->stx.fids, t->stx.nf, (const char *const *)t->stx.ftg, t->stx.nt, content, orig,
                                       t->stx.text);
                break;
            case BRIDGE_STX_FILL:   /* 译到输入框：不发，交回译文（与原文相同 / 不需要翻译时没有结果，输入框不动） */
                free(t->filled);
                t->filled = strcmp(content, t->stx.text) != 0 ? dup_n(content, strlen(content)) : NULL;
                r->filled = t->filled != NULL;
                break;
            default: ok = false; break;
            }
        }
        if (!ok) {   /* 译文为空 / 核心没受理：不发 */
            r->status = BRIDGE_RES_FAILED;
            r->fail = CC_FAIL_UNKNOWN;
            r->submit_failed = content && content[0];
        }
        free(content);
        free(orig);
    }
    (void)cancelled;
    stx_clear(t);
    push_result(t, r);
}

static bool auto_tr_eligible(const vm_msg *m) {
    /* 己方发送前已翻译的消息（tr_is_orig）保留“原文”不再反译；己方直发外语（如西语）允许自动译回母语 */
    return !(m->me && m->tr_is_orig) && bridge_msg_translatable(m) && br_server_msg(m) && !m->encrypted &&
           bridge_auto_translatable_text(m->text);
}

/* 自动翻译单条尝试：已存在槽时刷新 LRU（避免可视区译文被淘汰），到达并发上限时返回 false。 */
static bool auto_tr_try(bridge *b, struct br_tools *t, const vm_msg *m, int *inflight) {
    if (!auto_tr_eligible(m)) return true;
    int s = tr_slot(t, m->id, false);
    if (s >= 0) {
        t->trs[s].used = ++t->tick;
        return true;
    }
    if (pend_has(t, PK_TRANSLATE, m->id)) return true;
    if (*inflight >= BT_AUTO_TR_INFLIGHT_MAX) return false;
    if (!translate_submit(b, m->id, m->text, NULL, false, true)) return false;
    (*inflight)++;
    return true;
}

static void auto_tr_dispatch(bridge *b, struct br_tools *t) {
    int inflight = 0;
    for (int i = 0; i < t->npend; i++)
        if (t->pend[i].kind == PK_TRANSLATE && t->pend[i].serial != 0) inflight++;
    if (inflight >= BT_AUTO_TR_INFLIGHT_MAX) return;
    /* 1. 优先当前可视区（从下往上，贴近阅读焦点） */
    if (b->msgs.count > 0 && strcmp(t->vis_room, b->room) == 0 && t->vis_first >= 0 && t->vis_last >= t->vis_first) {
        int lo = t->vis_first > 0 ? t->vis_first : 0;
        int hi = t->vis_last < b->msgs.count - 1 ? t->vis_last : b->msgs.count - 1;
        for (int i = hi; i >= lo; i--) {
            if (!auto_tr_try(b, t, &b->msgs.msgs[i], &inflight)) return;
        }
    }
    /* 2. 兜底最新 BRIDGE_AUTO_TR_RECENT 条可自动翻译消息（实时来信/己方直发外语与无可视区上报的单测） */
    int seen = 0;
    for (int i = b->msgs.count - 1; i >= 0 && seen < BRIDGE_AUTO_TR_RECENT; i--) {
        const vm_msg *m = &b->msgs.msgs[i];
        if (!auto_tr_eligible(m)) continue;
        seen++;
        if (!auto_tr_try(b, t, m, &inflight)) return;
    }
}

void bridge_translate_auto_range(bridge *b, int first_idx, int last_idx) {
    if (!b || !b->room[0]) return;
    struct br_tools *t = tl_of(b);
    if (!t) return;
    if (strcmp(t->vis_room, b->room) == 0 && t->vis_first == first_idx && t->vis_last == last_idx) return;
    br_copy_utf8(t->vis_room, sizeof t->vis_room, b->room);
    t->vis_first = first_idx;
    t->vis_last = last_idx;
    br_tools_sync(b);
}

/* 接收自动翻译（bridge_sync 里调用）：对可视区及最近收到的对方文字消息按需分批自动翻译，没有记录的才翻 */
void br_tools_sync(bridge *b) {
    if (b->tl) b->tl->frame_tick = b->tl->tick;   /* 新的一帧：上一帧用过的投票槽可以淘汰了 */
    const bridge_tool_ops *o = ops_of(b);
    const vm_chat *c = b->room[0] ? bridge_current_chat(b) : NULL;
    if (!o || !o->translate_text || !c || b->blocked || c->type == VM_ROOM_SAVED) return;
    struct br_tools *t = tl_of(b);
    if (!t) return;
    bool on = c->translate_mode == 1;
    if (c->translate_mode == 0) {
        if (t->tr_auto_acct < 0) {
            char stack[8192];
            char *heap = NULL;
            char *buf = stack;
            size_t cap = sizeof stack;
            int n = o->user_settings_get ? o->user_settings_get(b->src.core, buf, cap) : 0;
            if (n == CC_ERR_TOO_BIG) {
                cap = 131072;
                heap = malloc(cap);
                if (heap) {
                    buf = heap;
                    n = o->user_settings_get(b->src.core, buf, cap);
                }
            }
            if (n > 0) {
                jl_doc *d = jl_parse(buf, strlen(buf), NULL, 0);
                const char *src = jl_str(jl_root(d), "source");
                if (src && strcmp(src, "none") == 0) {
                    jl_free(d);
                    free(heap);
                    bridge_us_ensure(b);   /* 登录后首次尚未拉回设置：触发加载，不提前锁死关闭 */
                    return;
                }
                const jl_val *s = jl_get(jl_root(d), "settings");
                t->tr_auto_acct = s && jl_bool(s, "translate_receive_auto", false) ? 1 : 0;
                jl_free(d);
                free(heap);
            } else {
                free(heap);
                bridge_us_ensure(b);
                return;   /* 设置尚未拉回：不要提前锁死成关闭，等下一帧或 CC_EV_USER_SETTINGS */
            }
        }
        on = t->tr_auto_acct == 1;
    }
    if (!on || bridge_translate_available(b) != 1) return;
    auto_tr_dispatch(b, t);
}

/* ------------------------------------------------------------------ 链接预览 */
static bool prefix_ci(const char *s, const char *pre) {
    for (; *pre; s++, pre++)
        if (!*s || (*s | 0x20) != *pre) return false;
    return true;
}
bool bridge_first_url(const char *text, char *out, size_t cap) {
    if (!text || !out || cap < 16) return false;
    out[0] = 0;
    for (const char *p = text; *p; p++) {
        size_t skip = 0;
        if (prefix_ci(p, "https://")) skip = 8;
        else if (prefix_ci(p, "http://")) skip = 7;
        else continue;
        if (p > text && ((p[-1] >= 'a' && p[-1] <= 'z') || (p[-1] >= 'A' && p[-1] <= 'Z') || (p[-1] >= '0' && p[-1] <= '9'))) continue;
        const char *e = p + skip;
        while (*e && !(*e == ' ' || *e == '\t' || *e == '\n' || *e == '\r' || *e == '<' || *e == '>' || *e == '"')) e++;
        while (e > p + skip && strchr(".,;:!?)]}'", e[-1])) e--;
        size_t n = (size_t)(e - p);
        if (n <= skip || n > 2048 || n >= cap) return false;
        for (const char *q = p + skip; q < e && *q != '/' && *q != '?' && *q != '#'; q++)
            if (*q == '@') return false;   /* 带用户名密码的不解析（服务端也拒） */
        memcpy(out, p, n);
        out[n] = 0;
        return true;
    }
    return false;
}
static bool lp_enabled(bridge *b) {
    struct br_tools *t = b->tl;
    const bridge_tool_ops *o = ops_of(b);
    if (t->lp_enabled >= 0) return t->lp_enabled == 1;
    t->lp_enabled = 1;
    char buf[2048];
    if (o && o->user_settings_get && o->user_settings_get(b->src.core, buf, sizeof buf) > 0) {
        jl_doc *d = jl_parse(buf, strlen(buf), NULL, 0);
        const jl_val *s = jl_get(jl_root(d), "settings");
        if (s && jl_get(s, "link_preview_enabled") && !jl_bool(s, "link_preview_enabled", true)) t->lp_enabled = 0;
        jl_free(d);
    }
    return t->lp_enabled == 1;
}
static int lp_slot(struct br_tools *t, const char *url, bool create) {
    int free_i = -1, old = 0;
    for (int i = 0; i < BT_LPS; i++) {
        if (t->lps[i].v.state != VM_LP_NONE && strcmp(t->lps[i].v.url, url) == 0) return i;
        if (t->lps[i].v.state == VM_LP_NONE && free_i < 0) free_i = i;
        if (t->lps[i].used < t->lps[old].used) old = i;
    }
    if (!create) return -1;
    int s = free_i >= 0 ? free_i : old;
    memset(&t->lps[s], 0, sizeof t->lps[s]);
    br_copy_utf8(t->lps[s].v.url, sizeof t->lps[s].v.url, url);
    return s;
}
const vm_link_preview *bridge_link_preview(bridge *b, const char *url) {
    const bridge_tool_ops *o = ops_of(b);
    struct br_tools *t = o && o->link_preview && url && url[0] && !b->blocked ? tl_of(b) : NULL;
    if (!t || !lp_enabled(b)) return NULL;
    int s = lp_slot(t, url, false);
    if (s < 0) {
        s = lp_slot(t, url, true);
        cc_req r = o->link_preview(b->src.core, url);
        if (!r || !add_pend(t, r, PK_LINK, url, 0)) { t->lps[s].v.state = VM_LP_NONE_FOUND; return NULL; }
        t->lps[s].v.state = VM_LP_LOADING;
    }
    t->lps[s].used = ++t->tick;
    return t->lps[s].v.state == VM_LP_NONE_FOUND ? NULL : &t->lps[s].v;
}
bool bridge_send_text_preview(bridge *b, const char *text, const char *url) {
    const bridge_tool_ops *o = ops_of(b);
    const struct br_tools *t = b ? b->tl : NULL;
    if (!o || !o->send_text_preview || !t || b->blocked || !b->room[0] || !text || !url || !url[0] || !strstr(text, url)) return false;
    int s = lp_slot((struct br_tools *)t, url, false);
    if (s < 0 || t->lps[s].v.state != VM_LP_OK || !t->lps[s].v.token[0]) return false;
    if (!o->send_text_preview(b->src.core, b->room, text, t->lps[s].v.token)) return false;
    b->sent_pending = true;
    return true;
}

/* 带预览令牌的文字发送；url 对应的预览已 OK、正文仍包含该链接且没有引用时带上令牌，其余退回无预览。original 可为 NULL */
bool bridge_send_text_full(bridge *b, const char *text, const char *quoted_id, const char *url, const char *original) {
    const char *token = NULL;
    const struct br_tools *t = b ? b->tl : NULL;
    if (t && url && url[0] && text && strstr(text, url) && !br_nz(quoted_id)) {
        int s = lp_slot((struct br_tools *)t, url, false);
        if (s >= 0 && t->lps[s].v.state == VM_LP_OK && t->lps[s].v.token[0]) token = t->lps[s].v.token;
    }
    if (token && br_send_text_ex(b, text, quoted_id, token, original)) return true;
    return br_send_text_ex(b, text, quoted_id, NULL, original);   /* 令牌被拒 / 没有预览：普通发送 */
}

/* ------------------------------------------------------------------ 清空聊天记录 */
bool bridge_can_clear_chat(bridge *b) {
    const bridge_tool_ops *o = ops_of(b);
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    if (!o || !o->chat_clear || !c || b->blocked || c->type == VM_ROOM_SAVED) return false;
    if (c->type == VM_ROOM_PRIVATE) return true;
    bridge_group_ensure(b);
    return bridge_group_role(b, NULL) == BRIDGE_ROLE_OWNER;
}
bool bridge_clear_busy(const bridge *b) { return b && b->tl && pend_has(b->tl, PK_CLEAR, NULL); }
bool bridge_clear_chat(bridge *b) {
    const bridge_tool_ops *o = ops_of(b);
    if (!bridge_can_clear_chat(b) || bridge_clear_busy(b)) return false;
    struct br_tools *t = tl_of(b);
    if (!t) return false;
    cc_req r = o->chat_clear(b->src.core, b->room);
    return r && add_pend(t, r, PK_CLEAR, b->room, 0);
}

/* ------------------------------------------------------------------ 事件与结果 */
static void push_result(struct br_tools *t, const bridge_tool_result *r) {
    if (t->nres == BT_RESULTS_MAX) {
        memmove(&t->res[0], &t->res[1], sizeof t->res[0] * (BT_RESULTS_MAX - 1));
        t->nres--;
    }
    t->res[t->nres++] = *r;
}
bool bridge_tools_take_result(bridge *b, bridge_tool_result *out) {
    struct br_tools *t = b ? b->tl : NULL;
    if (!t || !t->nres || !out) return false;
    *out = t->res[0];
    memmove(&t->res[0], &t->res[1], sizeof t->res[0] * (size_t)(t->nres - 1));
    t->nres--;
    return true;
}
static int result_op(int kind) {
    switch (kind) {
    case PK_POLL_CREATE: return BTL_OP_POLL_CREATE;
    case PK_POLL_VOTE: return BTL_OP_POLL_VOTE;
    case PK_POLL_UNVOTE: return BTL_OP_POLL_UNVOTE;
    case PK_POLL_CLOSE: return BTL_OP_POLL_CLOSE;
    case PK_CLEAR: return BTL_OP_CLEAR;
    case PK_ROOM_TR: return BTL_OP_ROOM_TR;
    case PK_TRANSLATE: return BTL_OP_TRANSLATE;
    case PK_SEND_TR: return BTL_OP_SEND_TR;
    default: return 0;
    }
}
static const char *fail_text(int fail, int http) {
    switch (fail) {
    case CC_FAIL_OFFLINE: return TR(searchFailureNetwork);
    case CC_FAIL_TIMEOUT: return TR(searchFailureTimeout);
    case CC_FAIL_UNAUTHORIZED: return TR(searchFailureUnauthorized);
    case CC_FAIL_SERVER: return TR(searchFailureServer);
    case CC_FAIL_FORBIDDEN: return TR(searchFailureRejected);
    default: break;
    }
    if (http == 429) return TR(searchFailureRateLimited);
    return TR(searchFailureUnknown);
}
bool bridge_tool_notice(const bridge_tool_result *r, char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    if (!r || r->status != BRIDGE_RES_FAILED) return false;
    const char *s;
    switch (r->op) {
    case BTL_OP_POLL_CREATE:
        s = r->uncertain ? TR(pollCreateUncertain) : (r->http_status == 403 || r->fail == CC_FAIL_FORBIDDEN) ? TR(pollCreateForbidden) : TR(pollCreateFailed);
        break;
    case BTL_OP_POLL_VOTE: case BTL_OP_POLL_UNVOTE: case BTL_OP_POLL_CLOSE: s = TR(pollActionFailed); break;
    case BTL_OP_CLEAR: s = TR(convClearHistoryFailed); break;
    case BTL_OP_SEND_TR: s = TR(sendTranslationFailed); break;
    case BTL_OP_TRANSLATE:
        s = r->http_status == 503 || r->http_status == 409 || r->http_status == 501 ? TR(msgactTranslationUnavailable) : fail_text(r->fail, r->http_status);
        break;
    default: s = fail_text(r->fail, r->http_status); break;
    }
    snprintf(out, cap, "%s", s);
    return true;
}

void br_tools_reset(bridge *b) {
    struct br_tools *t = b ? b->tl : NULL;
    if (!t) return;
    br_bury(b, GV_MEM, t->items);
    stx_clear(t);
    free(t->filled);
    memset(t, 0, sizeof *t);
    t->tr_avail = t->lp_enabled = t->tr_auto_acct = -1;
    t->vis_first = t->vis_last = -1;
    br_rebuild_msgs(b);
}
void br_tools_free(bridge *b) {
    if (!b || !b->tl) return;
    free(b->tl->items);
    stx_clear(b->tl);
    free(b->tl->filled);
    free(b->tl);
    b->tl = NULL;
}

bool br_tools_on_event(bridge *b, const cc_event *ev) {
    struct br_tools *t = b->tl;
    if (!t) return false;
    if (ev->kind == CC_EV_USER_SETTINGS) { t->lp_enabled = t->tr_auto_acct = -1; return false; }
    if (ev->kind == CC_EV_POLL_UPDATE) {   /* 实时更新：事件带最新结果就直接更新缓存，否则已缓存的投票重新加载 */
        jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
        const char *pid = jl_str(jl_root(d), "poll_id");
        int s = pid ? poll_slot(t, pid, false) : -1;
        const jl_val *res = jl_get(jl_root(d), "result");
        if (s >= 0 && res && res->type == JL_OBJ) poll_apply(b, s, res);
        else if (s >= 0) bridge_poll_reload(b, pid);
        jl_free(d);
        return false;
    }
    if (!ev->req || (ev->kind != CC_EV_DONE && ev->kind != CC_EV_FAILED)) return false;
    int k = -1;
    for (int i = 0; i < t->npend; i++)
        if (t->pend[i].req == ev->req) { k = i; break; }
    if (k < 0) return false;
    int kind = t->pend[k].kind;
    char key[257];
    snprintf(key, sizeof key, "%s", t->pend[k].key);
    uint64_t serial = t->pend[k].serial;
    memmove(&t->pend[k], &t->pend[k + 1], sizeof t->pend[0] * (size_t)(t->npend - k - 1));
    t->npend--;
    bool done = ev->kind == CC_EV_DONE;
    jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
    const jl_val *o = jl_root(d);
    int fail = done ? 0 : (int)jl_num(o, "fail", CC_FAIL_UNKNOWN);
    int http = (int)jl_num(o, "status", 0);
    bool cancelled = !done && fail == CC_FAIL_CANCELLED;

    bridge_tool_result r = { .op = result_op(kind), .req = ev->req, .status = done ? BRIDGE_RES_OK : cancelled ? BRIDGE_RES_CANCELLED : BRIDGE_RES_FAILED,
                             .fail = fail, .http_status = http, .code = (int)jl_num(o, "code", 0) };
    snprintf(r.key, sizeof r.key, "%s", key);
    if (!done) br_copy_utf8(r.server_message, sizeof r.server_message, jl_str(o, "server_message"));
    r.uncertain = !done && !cancelled && br_fail_uncertain(fail, http);

    switch (kind) {
    case PK_POLL_LOAD: {
        int s = poll_slot(t, key, false);
        if (s >= 0) {
            t->polls[s].req = 0;
            if (done) poll_apply(b, s, o);
            else if (t->polls[s].v.state != VM_LOAD_READY) t->polls[s].v.state = VM_LOAD_FAILED;   /* 已有数据的失败保留旧数据 */
        }
        break;
    }
    case PK_POLL_CREATE:
        if (done) {
            br_copy_utf8(r.message_id, sizeof r.message_id, jl_str(o, "message_id"));
            const jl_val *p = jl_get(o, "poll");
            const char *pid = jl_str(p, "id");
            if (pid) {   /* 新投票直接进缓存，气泡出现时不用再取一次 */
                int s = poll_slot(t, pid, true);
                if (s >= 0) {
                    poll_apply(b, s, o);
                    t->polls[s].used = ++t->tick;
                }
            }
        }
        push_result(t, &r);
        break;
    case PK_POLL_VOTE: case PK_POLL_UNVOTE: case PK_POLL_CLOSE:
        if (done || r.uncertain) bridge_poll_reload(b, key);   /* 操作后刷新（实时事件还没接时的兜底） */
        push_result(t, &r);
        break;
    case PK_SEARCH: case PK_SEARCH_MORE:
        if (serial != t->sserial || cancelled) break;   /* 旧搜索的结果作废 */
        if (done) search_done(b, o, kind == PK_SEARCH_MORE);
        else if (kind == PK_SEARCH_MORE) t->sv.loading_more = false;
        else t->sv.state = VM_LOAD_FAILED;
        break;
    case PK_TR_STATUS:
        if (done) {
            bool avail = jl_bool(o, "available", false);
            t->tr_avail = avail ? 1 : 0;
            if (avail) {
                t->tr_asked = true;
                t->tr_retry_at = 0;
            } else {
                t->tr_asked = false;
                t->tr_retry_at = b->now + 60.0;   /* 不可用时 60s 后重探，与移动端一致，不永久锁死 */
            }
        } else {
            t->tr_asked = false;
            t->tr_retry_at = b->now + 2.0;   /* 取消或瞬态失败：退避后重试，不永久锁死 */
        }
        break;
    case PK_TRANSLATE: {
        int s = tr_slot(t, key, false);
        if (s >= 0) {
            vm_translation *v = &t->trs[s].v;
            if (done) {
                v->state = VM_TR_READY;
                br_copy_utf8(v->text, sizeof v->text, jl_str(o, "text"));
                br_copy_utf8(v->target, sizeof v->target, jl_str(o, "target"));
                if (!v->text[0]) v->state = VM_TR_FAILED;
                else if (serial != 0) {   /* 自动翻译：原文语言在“不翻译”列表里、与目标同语或译文与原文相同时不显示（手动翻译照常显示） */
                    const vm_usersettings *us = bridge_us(b);
                    const char *src = jl_str(o, "source");
                    if (src && v->target[0] && strlen(src) >= 2 && strlen(v->target) >= 2 && !strncmp(src, v->target, 2))
                        v->state = VM_TR_HIDDEN;
                    for (int k = 0; us && src && src[0] && k < us->n_skip; k++)
                        if (!strncmp(us->tr_skip[k], src, 2)) v->state = VM_TR_HIDDEN;
                    if (v->state == VM_TR_READY) {
                        for (int mi = 0; mi < b->msgs.count; mi++) {
                            const vm_msg *om = &b->msgs.msgs[mi];
                            if (om->id && strcmp(om->id, key) == 0 && om->text) {
                                int a1 = 0, e1 = 0, a2 = 0, e2 = 0;
                                int l1 = trim_chars(om->text, &a1, &e1), l2 = trim_chars(v->text, &a2, &e2);
                                if (l1 == l2 && e1 - a1 == e2 - a2 && memcmp(om->text + a1, v->text + a2, (size_t)(e1 - a1)) == 0)
                                    v->state = VM_TR_HIDDEN;
                                break;
                            }
                        }
                    }
                }
            } else if (cancelled) {
                memset(&t->trs[s], 0, sizeof t->trs[s]);
            } else {
                v->fail = fail;
                v->state = http == 503 || http == 409 || http == 501 ? VM_TR_UNAVAILABLE : VM_TR_FAILED;
            }
            br_rebuild_msgs(b);
        }
        if (serial == 0 && !cancelled && !done) {   /* 手动翻译失败 / 不可用：给提示（自动翻译的静默） */
            push_result(t, &r);
        }
        break;
    }
    case PK_LINK: {
        int s = lp_slot(t, key, false);
        if (s >= 0) {
            vm_link_preview *v = &t->lps[s].v;
            const char *st = done ? jl_str(o, "status") : NULL;
            if (st && strcmp(st, "ok") == 0) {
                v->state = VM_LP_OK;
                br_copy_utf8(v->title, sizeof v->title, jl_str(o, "title"));
                br_copy_utf8(v->description, sizeof v->description, jl_str(o, "description"));
                br_copy_utf8(v->site, sizeof v->site, jl_str(o, "site_name"));
                br_copy_utf8(v->token, sizeof v->token, jl_str(o, "preview_token"));
                if (!v->title[0] && !v->description[0] && !v->site[0]) v->state = VM_LP_NONE_FOUND;
            } else v->state = VM_LP_NONE_FOUND;
        }
        break;
    }
    case PK_SEND_TR:
        send_tr_done(b, t, done, cancelled, o, &r);
        break;
    case PK_CLEAR:
        if (done) r.deleted_count = (int)jl_num(o, "deleted_count", 0);
        push_result(t, &r);
        break;
    case PK_ROOM_TR:
        push_result(t, &r);
        break;
    default: break;
    }
    jl_free(d);
    return true;
}
