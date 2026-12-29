/* 假核心：会话工具（022 T035）——投票、会话内搜索、翻译、链接预览、清空聊天记录。只有夹具根上有 "tools" 对象时启用
 * （bridge_source.tools 非 NULL）。命令立即以 DONE / FAILED 事件完成（下一次 poll 取到），合同同 chatly_core.h “会话工具”。
 *
 * 夹具 "tools"：{"polls":[{"id","room_id","question","multiple","closed","creator_id","options":[{"id","label","votes"}],
 * "mine":["选项 id"]}]}（没有 polls 时放一个 poll-13：夹具里 g67 的投票消息，三个选项，本人是创建者）。
 * 译文为 “[目标语言] 原文”；链接预览：网址含 "nopreview" 时为 no_preview，含 "blocked" 为 blocked，否则 ok（标题 “Example · 域名”）；
 * 搜索按内容不分大小写包含，每页最多 12 条（payload 缓冲有限）。 */
#include "fake_core_internal.h"

#define FT_POLLS 16
#define FT_OPTS 12
typedef struct {
    char id[64], room[128], question[512], creator[64];
    bool multiple, closed;
    int n;
    struct { char id[64], label[256]; int votes; bool mine; } o[FT_OPTS];
} ft_poll;

struct fk_tools {
    ft_poll polls[FT_POLLS];
    int np, seq;
    int fail_n, fail_kind, fail_status;   /* 接下来几次命令失败 */
    int tr_available;                     /* translate_status：1 可用 0 不可用 */
    int tr_fail_status;                   /* 翻译失败的 HTTP 状态（0 正常） */
    int search_unavail;                   /* 0 正常，1 e2ee，2 relay_only */
    int send_tier;                        /* 发送前翻译档位（CC_SEND_TR_*，默认 off） */
    char pair_src[4], pair_tgt[4];        /* 默认语言对，空为 zh → es */
    char last_token[160], last_send[256];
    char last_tr_ctx[2048];
    int calls[16];
};
enum { FT_POLL_CREATE, FT_POLL_LOAD, FT_POLL_VOTE, FT_POLL_UNVOTE, FT_POLL_CLOSE, FT_SEARCH, FT_TR_STATUS, FT_TRANSLATE, FT_ROOM_TR,
       FT_LINK, FT_CLEAR, FT_SEND_PREVIEW };

static void copy(char *dst, size_t cap, const char *s) { snprintf(dst, cap, "%s", s ? s : ""); }

static void seed_poll(fake_core *fk, struct fk_tools *t, const jl_val *p) {
    if (t->np >= FT_POLLS) return;
    ft_poll *q = &t->polls[t->np++];
    memset(q, 0, sizeof *q);
    copy(q->id, sizeof q->id, jl_str(p, "id"));
    copy(q->room, sizeof q->room, jl_str(p, "room_id"));
    copy(q->question, sizeof q->question, jl_str(p, "question"));
    copy(q->creator, sizeof q->creator, jl_str(p, "creator_id") ? jl_str(p, "creator_id") : fk->self_id);
    q->multiple = jl_bool(p, "multiple", false);
    q->closed = jl_bool(p, "closed", false);
    const jl_val *os = jl_get(p, "options");
    const jl_val *mine = jl_get(p, "mine");
    for (size_t i = 0; i < jl_count(os) && q->n < FT_OPTS; i++) {
        const jl_val *x = jl_at(os, i);
        copy(q->o[q->n].id, sizeof q->o[0].id, jl_str(x, "id"));
        copy(q->o[q->n].label, sizeof q->o[0].label, jl_str(x, "label"));
        q->o[q->n].votes = (int)jl_num(x, "votes", 0);
        for (size_t k = 0; k < jl_count(mine); k++) {
            const jl_val *m = jl_at(mine, k);
            if (m && m->type == JL_STR && !strcmp(m->str, q->o[q->n].id)) q->o[q->n].mine = true;
        }
        q->n++;
    }
}

void fki_tools_parse(fake_core *fk, const jl_val *root) {
    const jl_val *tl = jl_get(root, "tools");
    if (!tl || tl->type != JL_OBJ) return;
    struct fk_tools *t = calloc(1, sizeof *t);
    if (!t) return;
    fk->tl = t;
    t->tr_available = 1;
    const jl_val *ps = jl_get(tl, "polls");
    for (size_t i = 0; i < jl_count(ps); i++) seed_poll(fk, t, jl_at(ps, i));
    if (!jl_count(ps)) {
        ft_poll *q = &t->polls[t->np++];
        copy(q->id, sizeof q->id, "poll-13");
        copy(q->room, sizeof q->room, "g67");
        copy(q->question, sizeof q->question, "¿Qué categoría quieren ver la próxima semana?");
        copy(q->creator, sizeof q->creator, fk->self_id);
        static const char *const L[3] = { "Electrónica", "Hogar", "Belleza" };
        static const int V[3] = { 90, 70, 52 };
        for (int k = 0; k < 3; k++) {
            snprintf(q->o[k].id, sizeof q->o[k].id, "opt-%d", k + 1);
            copy(q->o[k].label, sizeof q->o[k].label, L[k]);
            q->o[k].votes = V[k];
        }
        q->n = 3;
    }
}
void fki_tools_free(fake_core *fk) {
    free(fk->tl);
    fk->tl = NULL;
}

/* ---- 事件 ---- */
static void fail_event(fake_core *fk, cc_req req, int fail, int status, int code, const char *msg) {
    static const char *const kinds[] = { "none", "offline", "timeout", "cancelled", "unauthorized", "forbidden", "not_found", "server",
                                         "decoding", "invalid_response", "upgrade_required", "unknown" };
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    fki_kv_int(&b, &any, "fail", fail);
    fki_kv_str(&b, &any, "kind", fail >= 0 && fail <= 11 ? kinds[fail] : "unknown");
    fki_kv_int(&b, &any, "status", status);
    if (code) fki_kv_int(&b, &any, "code", code);
    if (msg && msg[0]) fki_kv_str(&b, &any, "server_message", msg);
    fki_sb_put(&b, "}");
    fki_push_sb(fk, req, CC_EV_FAILED, &b);
}
/* 注入失败：返回是否已失败 */
static bool injected(fake_core *fk, cc_req req) {
    struct fk_tools *t = fk->tl;
    if (t->fail_n <= 0) return false;
    t->fail_n--;
    fail_event(fk, req, t->fail_kind ? t->fail_kind : CC_FAIL_OFFLINE, t->fail_status, 0, NULL);
    return true;
}
static cc_req begin(void *core, int kind) {
    fake_core *fk = core;
    fk->tl->calls[kind]++;
    return ++fk->next_req;
}
static ft_poll *find_poll(struct fk_tools *t, const char *id) {
    for (int i = 0; id && i < t->np; i++)
        if (!strcmp(t->polls[i].id, id)) return &t->polls[i];
    return NULL;
}
static void poll_json(sb *b, const ft_poll *p, const char *msg_id) {
    bool any = false, a2 = false;
    fki_sb_put(b, "{");
    if (msg_id) fki_kv_str(b, &any, "message_id", msg_id);
    fki_sb_key(b, &any, "poll");
    fki_sb_put(b, "{");
    fki_kv_str(b, &a2, "id", p->id);
    fki_kv_str(b, &a2, "room_id", p->room);
    fki_kv_str(b, &a2, "creator_id", p->creator);
    fki_kv_str(b, &a2, "question", p->question);
    fki_kv_bool(b, &a2, "multiple", p->multiple);
    fki_kv_bool(b, &a2, "closed", p->closed);
    fki_sb_put(b, "}");
    fki_sb_key(b, &any, "options");
    fki_sb_put(b, "[");
    int total = 0;
    for (int i = 0; i < p->n; i++) {
        bool a3 = false;
        if (i) fki_sb_put(b, ",");
        fki_sb_put(b, "{");
        fki_kv_str(b, &a3, "id", p->o[i].id);
        fki_kv_str(b, &a3, "label", p->o[i].label);
        fki_kv_int(b, &a3, "position", i);
        fki_kv_int(b, &a3, "vote_count", p->o[i].votes);
        fki_sb_put(b, "}");
        total += p->o[i].votes;
    }
    fki_sb_put(b, "]");
    fki_sb_key(b, &any, "my_option_ids");
    fki_sb_put(b, "[");
    bool first = true;
    for (int i = 0; i < p->n; i++)
        if (p->o[i].mine) {
            if (!first) fki_sb_put(b, ",");
            first = false;
            fki_sb_qstr(b, p->o[i].id);
        }
    fki_sb_put(b, "]");
    fki_kv_int(b, &any, "total_votes", total);
    fki_sb_put(b, "}");
}
static void poll_done(fake_core *fk, cc_req req, const ft_poll *p, const char *msg_id) {
    sb b = { 0 };
    poll_json(&b, p, msg_id);
    fki_push_sb(fk, req, CC_EV_DONE, &b);
}
static void poll_id_done(fake_core *fk, cc_req req, const char *id) {
    char js[160];
    snprintf(js, sizeof js, "{\"poll_id\":\"%s\"}", id);
    fki_push_event(fk, req, CC_EV_DONE, js);
}

/* ---- 投票 ---- */
static cc_req s_poll_create(void *core, const char *room, const char *q, const char *const *opts, size_t n, bool multiple) {
    fake_core *fk = core;
    struct fk_tools *t = fk->tl;
    cc_req req = begin(core, FT_POLL_CREATE);
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || c->room_type != CC_ROOM_GROUP || n < 2 || n > FT_OPTS || t->np >= FT_POLLS) return 0;
    if (injected(fk, req)) return req;
    ft_poll *p = &t->polls[t->np++];
    memset(p, 0, sizeof *p);
    snprintf(p->id, sizeof p->id, "poll-new-%d", ++t->seq);
    copy(p->room, sizeof p->room, room);
    copy(p->question, sizeof p->question, q);
    copy(p->creator, sizeof p->creator, fk->self_id);
    p->multiple = multiple;
    p->n = (int)n;
    for (size_t i = 0; i < n; i++) {
        snprintf(p->o[i].id, sizeof p->o[i].id, "%s-o%zu", p->id, i + 1);
        copy(p->o[i].label, sizeof p->o[i].label, opts[i]);
    }
    char mid[64];
    snprintf(mid, sizeof mid, "pm-%d", t->seq);
    fk_msg *m = fki_push_new_msg(fk, c);
    if (m) {   /* 服务端新建的投票消息：本人发出、已发送 */
        sb b = { 0 };
        fki_sb_put(&b, "[{\"part_type\":\"text\",\"text\":");
        fki_sb_qstr(&b, q);
        fki_sb_put(&b, ",\"extra\":{\"poll_id\":");
        fki_sb_qstr(&b, p->id);
        fki_sb_put(&b, "}}]");
        m->parts_raw = fki_pool_strdup(fk, b.p ? b.p : "[]");
        free(b.p);
        m->id = fki_pool_strdup(fk, mid);
        m->content = fki_pool_strdup(fk, q);
        m->sender_id = fk->self_id;
        m->delivery = CC_DELIVERY_SENT;
        fki_set_last(c, m, NULL);
        fki_touch_tl(fk, c);
        fki_touch_list(fk);
    }
    poll_done(fk, req, p, mid);
    return req;
}
static cc_req s_poll_load(void *core, const char *id) {
    fake_core *fk = core;
    cc_req req = begin(core, FT_POLL_LOAD);
    if (injected(fk, req)) return req;
    ft_poll *p = find_poll(fk->tl, id);
    if (!p) fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40401, NULL);
    else poll_done(fk, req, p, NULL);
    return req;
}
static cc_req s_poll_vote(void *core, const char *id, const char *const *oids, size_t n) {
    fake_core *fk = core;
    cc_req req = begin(core, FT_POLL_VOTE);
    if (injected(fk, req)) return req;
    ft_poll *p = find_poll(fk->tl, id);
    if (!p) { fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40401, NULL); return req; }
    if (p->closed || n < 1 || (!p->multiple && n > 1)) { fail_event(fk, req, CC_FAIL_UNKNOWN, 409, 40901, NULL); return req; }
    for (int i = 0; i < p->n; i++) {   /* 整体替换本人的选择 */
        if (p->o[i].mine) p->o[i].votes--;
        p->o[i].mine = false;
        for (size_t k = 0; k < n; k++)
            if (!strcmp(p->o[i].id, oids[k])) { p->o[i].mine = true; p->o[i].votes++; }
    }
    poll_id_done(fk, req, id);
    return req;
}
static cc_req s_poll_unvote(void *core, const char *id) {
    fake_core *fk = core;
    cc_req req = begin(core, FT_POLL_UNVOTE);
    if (injected(fk, req)) return req;
    ft_poll *p = find_poll(fk->tl, id);
    if (!p) { fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40401, NULL); return req; }
    for (int i = 0; i < p->n; i++) {
        if (p->o[i].mine) p->o[i].votes--;
        p->o[i].mine = false;
    }
    poll_id_done(fk, req, id);
    return req;
}
static cc_req s_poll_close(void *core, const char *id) {
    fake_core *fk = core;
    cc_req req = begin(core, FT_POLL_CLOSE);
    if (injected(fk, req)) return req;
    ft_poll *p = find_poll(fk->tl, id);
    if (!p) fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40401, NULL);
    else if (strcmp(p->creator, fk->self_id ? fk->self_id : "") != 0) fail_event(fk, req, CC_FAIL_FORBIDDEN, 403, 40301, NULL);
    else {
        p->closed = true;
        poll_id_done(fk, req, id);
    }
    return req;
}

/* ---- 搜索 ---- */
static bool contains_ci(const char *h, const char *q) {
    if (!h || !q || !q[0]) return false;
    size_t nq = strlen(q);
    for (; *h; h++) {
        size_t i = 0;
        while (i < nq && h[i] && ((h[i] | 0x20) == (q[i] | 0x20) || h[i] == q[i])) i++;
        if (i == nq) return true;
    }
    return false;
}
static cc_req s_search(void *core, const char *room, const char *query, const char *type, int offset, int limit) {
    fake_core *fk = core;
    struct fk_tools *t = fk->tl;
    (void)type;
    cc_req req = begin(core, FT_SEARCH);
    if (injected(fk, req)) return req;
    if (t->search_unavail) {
        char js[120];
        snprintf(js, sizeof js, "{\"unavailable\":\"%s\",\"results\":[],\"has_more\":false}", t->search_unavail == 2 ? "relay_only" : "e2ee");
        fki_push_event(fk, req, CC_EV_DONE, js);
        return req;
    }
    int page = limit > 0 && limit < 12 ? limit : 12;
    sb b = { 0 };
    fki_sb_put(&b, "{\"results\":[");
    int hit = 0, out = 0;
    bool more = false;
    /* room 为 NULL：全部会话（先按会话顺序，每个会话新的在前）；否则只搜这个会话 */
    for (int ci = 0; ci < fk->nchat && !more; ci++) {
        fk_chat *c = &fk->chats[ci];
        if (room ? strcmp(c->room_id, room) != 0 : c->removed) continue;
        const char *rname = jl_str(c->node, "name") ? jl_str(c->node, "name") : jl_str(c->node, "friend_nickname") ? jl_str(c->node, "friend_nickname") : c->room_id;
        for (int i = c->n - 1; i >= 0; i--) {   /* 新的在前 */
            const fk_msg *m = &c->msgs[i];
            if (m->deleted || !m->content || !contains_ci(m->content, query)) continue;
            if (hit++ < offset) continue;
            if (out >= page) { more = true; break; }
            char content[160];
            copy(content, sizeof content, m->content);
            bool a3 = false;
            if (out++) fki_sb_put(&b, ",");
            fki_sb_put(&b, "{");
            fki_kv_str(&b, &a3, "id", m->id);
            fki_kv_str(&b, &a3, "room_id", c->room_id);
            fki_kv_str(&b, &a3, "room_name", rname);
            fki_kv_str(&b, &a3, "sender_id", m->sender_id);
            fki_kv_str(&b, &a3, "sender_name", m->sender_nickname ? m->sender_nickname : m->sender_id);
            fki_kv_str(&b, &a3, "content", content);
            fki_kv_str(&b, &a3, "message_type", "text");
            fki_kv_str(&b, &a3, "timestamp", m->created_at ? m->created_at : "2026-11-18T16:00:00Z");
            fki_sb_put(&b, "}");
        }
    }
    char tail[96];
    snprintf(tail, sizeof tail, "],\"has_more\":%s,\"next_offset\":%d,\"total\":null}", more ? "true" : "false", offset + out);
    fki_sb_put(&b, tail);
    fki_push_sb(fk, req, CC_EV_DONE, &b);
    return req;
}

/* ---- 翻译 ---- */
static cc_req s_tr_status(void *core) {
    fake_core *fk = core;
    cc_req req = begin(core, FT_TR_STATUS);
    if (injected(fk, req)) return req;
    fki_push_event(fk, req, CC_EV_DONE, fk->tl->tr_available ? "{\"available\":true,\"provider\":\"fake\"}" : "{\"available\":false,\"provider\":null}");
    return req;
}
static cc_req s_translate(void *core, const char *text, const char *src, const char *target, const char *room, const char *mid, bool refresh) {
    fake_core *fk = core;
    (void)src;
    (void)room;
    (void)mid;
    (void)refresh;
    cc_req req = begin(core, FT_TRANSLATE);
    if (injected(fk, req)) return req;
    if (fk->tl->tr_fail_status) {
        fail_event(fk, req, fk->tl->tr_fail_status >= 500 ? CC_FAIL_SERVER : CC_FAIL_UNKNOWN, fk->tl->tr_fail_status, 0, "translation.unavailable");
        return req;
    }
    sb b = { 0 };
    char head[48];
    snprintf(head, sizeof head, "[%s] ", target ? target : "?");
    bool any = false;
    fki_sb_put(&b, "{");
    char buf[1200];
    snprintf(buf, sizeof buf, "%s%.1000s", head, text ? text : "");
    fki_kv_str(&b, &any, "text", buf);
    fki_kv_str(&b, &any, "source", "auto");
    fki_kv_str(&b, &any, "target", target);
    fki_kv_bool(&b, &any, "cached", false);
    fki_sb_put(&b, "}");
    fki_push_sb(fk, req, CC_EV_DONE, &b);
    return req;
}
static cc_req s_translate_ctx(void *core, const char *text, const char *src, const char *target, const char *room, const char *mid,
                              bool refresh, const char *context_json) {
    fake_core *fk = core;
    copy(fk->tl->last_tr_ctx, sizeof fk->tl->last_tr_ctx, context_json);
    return s_translate(core, text, src, target, room, mid, refresh);
}
static cc_req s_room_tr(void *core, const char *room, int mode, const char *peer) {
    fake_core *fk = core;
    cc_req req = begin(core, FT_ROOM_TR);
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return 0;
    if (injected(fk, req)) return req;
    c->translate_mode = mode;
    copy(c->translate_peer, sizeof c->translate_peer, peer);
    fki_touch_list(fk);   /* 同核心：成功后会话列表重同步，摘要里的 translate_mode 随之更新 */
    char js[160];
    snprintf(js, sizeof js, "{\"room_id\":\"%s\",\"translate_mode\":%d,\"translate_peer_lang\":null}", room, mode);
    fki_push_event(fk, req, CC_EV_DONE, js);
    return req;
}

/* ---- 链接预览、清空 ---- */
static cc_req s_link(void *core, const char *url) {
    fake_core *fk = core;
    cc_req req = begin(core, FT_LINK);
    if (injected(fk, req)) return req;
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    if (strstr(url, "nopreview")) fki_kv_str(&b, &any, "status", "no_preview");
    else if (strstr(url, "blocked")) fki_kv_str(&b, &any, "status", "blocked");
    else {
        fki_kv_str(&b, &any, "status", "ok");
        fki_kv_str(&b, &any, "url", url);
        fki_kv_str(&b, &any, "title", "Example Domain");
        fki_kv_str(&b, &any, "description", "This domain is for use in illustrative examples in documents.");
        fki_kv_str(&b, &any, "site_name", "example.com");
        char tok[64];
        snprintf(tok, sizeof tok, "tok-%d", fk->tl->calls[FT_LINK]);
        fki_kv_str(&b, &any, "preview_token", tok);
    }
    fki_sb_put(&b, "}");
    fki_push_sb(fk, req, CC_EV_DONE, &b);
    return req;
}
static cc_req s_clear(void *core, const char *room) {
    fake_core *fk = core;
    cc_req req = begin(core, FT_CLEAR);
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return 0;
    if (injected(fk, req)) return req;
    int n = c->n;
    c->n = 0;
    c->start = 0;
    c->has_last = false;
    c->unread = 0;
    fki_touch_tl(fk, c);
    fki_touch_list(fk);
    char js[96];
    snprintf(js, sizeof js, "{\"room_id\":\"%s\",\"deleted_count\":%d}", room, n);
    fki_push_event(fk, req, CC_EV_DONE, js);
    return req;
}
static int s_us_get(void *core, char *buf, size_t cap) {
    (void)core;
    return snprintf(buf, cap, "{\"settings\":{\"link_preview_enabled\":true}}");
}
static cc_req s_send_preview(void *core, const char *room, const char *text, const char *token) {
    fake_core *fk = core;
    cc_req r = fki_s_send_text(core, room, text);
    if (r) {
        fk->tl->calls[FT_SEND_PREVIEW]++;
        copy(fk->tl->last_token, sizeof fk->tl->last_token, token);
        copy(fk->tl->last_send, sizeof fk->tl->last_send, text);
    }
    return r;
}

cc_req fki_s_send_text_ex(void *core, const char *room, const char *text, const char *quoted_id, const char *token, const char *original_text,
                          char *lid, size_t cap) {
    fake_core *fk = core;
    cc_req r = quoted_id && quoted_id[0] ? fki_s_send_quoted(core, room, text, quoted_id) : fki_s_send_text(core, room, text);
    fk_chat *c = r ? fki_find_chat(fk, room) : NULL;
    if (!c) return r;
    fk_msg *m = &c->msgs[c->n - 1];
    if (original_text && original_text[0]) m->orig = fki_pool_strdup(fk, original_text);
    if (lid && cap) snprintf(lid, cap, "%s", m->id);
    if (token && token[0] && fk->tl) {
        fk->tl->calls[FT_SEND_PREVIEW]++;
        copy(fk->tl->last_token, sizeof fk->tl->last_token, token);
        copy(fk->tl->last_send, sizeof fk->tl->last_send, text);
    }
    return r;
}

static int s_send_tr(void *core, char *src, char *tgt) {
    fake_core *fk = core;
    snprintf(src, 4, "%s", fk->tl->pair_src[0] ? fk->tl->pair_src : "zh");
    snprintf(tgt, 4, "%s", fk->tl->pair_tgt[0] ? fk->tl->pair_tgt : "es");
    return fk->tl->send_tier;
}

static const bridge_tool_ops FAKE_OPS = {
    s_poll_create, s_poll_load, s_poll_vote, s_poll_unvote, s_poll_close, s_search, s_tr_status, s_translate, s_room_tr, s_link, s_clear,
    s_us_get, s_send_preview, s_send_tr, s_translate_ctx,
};
const bridge_tool_ops *fki_tool_ops(const fake_core *fk) { return fk && fk->tl ? &FAKE_OPS : NULL; }

/* ---- 测试开关 ---- */
void fake_core_tools_fail(fake_core *fk, int n, int fail_kind, int http_status) {
    if (!fk || !fk->tl) return;
    fk->tl->fail_n = n;
    fk->tl->fail_kind = fail_kind;
    fk->tl->fail_status = http_status;
}
void fake_core_tools_config(fake_core *fk, int translate_available, int translate_fail_status, int search_unavailable) {
    if (!fk || !fk->tl) return;
    fk->tl->tr_available = translate_available;
    fk->tl->tr_fail_status = translate_fail_status;
    fk->tl->search_unavail = search_unavailable;
}
void fake_core_tools_send_translation(fake_core *fk, int tier, const char *src, const char *tgt) {
    if (!fk || !fk->tl) return;
    fk->tl->send_tier = tier;
    copy(fk->tl->pair_src, sizeof fk->tl->pair_src, src);
    copy(fk->tl->pair_tgt, sizeof fk->tl->pair_tgt, tgt);
}
int fake_core_tools_calls(const fake_core *fk, const char *what) {
    static const char *const names[] = { "poll_create", "poll_load", "poll_vote", "poll_unvote", "poll_close", "search", "tr_status", "translate",
                                         "room_tr", "link", "clear", "send_preview" };
    if (!fk || !fk->tl || !what) return 0;
    for (int i = 0; i < 12; i++)
        if (!strcmp(names[i], what)) return fk->tl->calls[i];
    return 0;
}
const char *fake_core_tools_last_token(const fake_core *fk) { return fk && fk->tl ? fk->tl->last_token : ""; }
const char *fake_core_tools_last_tr_ctx(const fake_core *fk) { return fk && fk->tl ? fk->tl->last_tr_ctx : ""; }
bool fake_core_poll_state(const fake_core *fk, const char *id, int *votes_total, bool *closed, int *nmine) {
    ft_poll *p = fk && fk->tl ? find_poll(fk->tl, id) : NULL;
    if (!p) return false;
    int v = 0, m = 0;
    for (int i = 0; i < p->n; i++) {
        v += p->o[i].votes;
        m += p->o[i].mine;
    }
    if (votes_total) *votes_total = v;
    if (closed) *closed = p->closed;
    if (nmine) *nmine = m;
    return true;
}
