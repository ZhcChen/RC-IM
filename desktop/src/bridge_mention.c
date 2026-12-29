/* bridge：@成员候选与本人被 @ 的名字（022 D13）。规则见 bridge.h “@成员候选”一节与服务端 api/src/services/push.rs
 * scan_mention_tokens / normalize_mention_token：正文里 @ 之后连续的“记号字符”（ASCII 字母数字、_、-、非 ASCII 的字母数字）
 * 小写后与成员的 username / nickname 小写后整段相等才算提到，所以插入的记号必须是不含空格与标点的 username。 */
#include <stdlib.h>
#include <string.h>

#include "bridge_internal.h"
#include "unicode_mention.h"

#define PAGE 100             /* 每次从核心缓存取的成员数（本地内存分页，不请求网络） */
#define PAGE_CAP_START 65536 /* 起始缓冲；放不下时 ×4（最多 4 MB） */
#define TOKEN_CAP 130

bool bridge_mention_token_ok(const char *token) { return um_token_ok(token); }   /* 服务端 is_mention_char，见 unicode_mention.h */

static char *page_json(const bridge *b, size_t offset, bool *too_big) {
    size_t cap = PAGE_CAP_START;
    *too_big = false;
    for (int tries = 0; tries < 3; tries++, cap *= 4) {
        char *buf = malloc(cap);
        if (!buf) return NULL;
        buf[0] = 0;
        int rc = b->src.group_members_get(b->src.core, b->room, offset, PAGE, buf, cap);
        if (rc > 0) return buf;
        free(buf);
        if (rc != CC_ERR_TOO_BIG) return NULL;
    }
    *too_big = true;
    return NULL;
}

/* name 以 q 开头（折叠后按码点） */
static bool fold_prefix(const char *s, const uint32_t *q, int nq) {
    if (!s || !nq) return false;
    uint32_t h[256];
    int nh = br_fold_str(s, (int)strlen(s), h, 256);
    if (nh < nq) return false;
    for (int i = 0; i < nq; i++)
        if (h[i] != q[i]) return false;
    return true;
}

typedef struct {
    vm_mention_cand c;
    bool prefix;
} cand_t;

static void fill(const bridge *b, cand_t *x, const char *uid, const char *username, const char *nickname, const char *display,
                 const char *token, int role, bool prefix) {
    memset(x, 0, sizeof *x);
    br_copy_utf8(x->c.id, sizeof x->c.id, uid);
    if (br_nz(username)) br_copy_utf8(x->c.username, sizeof x->c.username, username);
    const char *nm = br_member_name(b, b->room, 1, uid, br_first_nz(display, nickname, NULL), username, role);
    br_copy_utf8(x->c.name, sizeof x->c.name, br_nz(nm) ? nm : uid);
    snprintf(x->c.token, sizeof x->c.token, "%s", token);   /* 调用方已确认 token 合法且放得下 */
    x->c.av = br_av_from_id(uid);
    x->prefix = prefix;
}

int bridge_mention_candidates(bridge *b, const char *query, vm_mention_cand *out, int max) {
    if (!b || !out || max <= 0 || b->blocked || !b->room[0] || !b->src.group_members_get) return 0;
    const vm_chat *chat = bridge_current_chat(b);
    if (!chat || chat->type != VM_ROOM_GROUP) return 0;
    uint32_t fq[128];
    int nq = 0;
    if (query) {
        int a, e;
        bridge_utf8_trim(query, (int)strlen(query), &a, &e);
        if (e - a > 256) return 0;   /* 过长的前缀不可能是用户名 */
        nq = br_fold_str(query + a, e - a, fq, 128);
    }
    if (max > BRIDGE_MENTION_MAX) max = BRIDGE_MENTION_MAX;
    cand_t pre[BRIDGE_MENTION_MAX], rest[BRIDGE_MENTION_MAX];
    int np = 0, nr = 0;
    const char *self = bridge_self_id(b);
    bool loaded = false;
    for (size_t offset = 0;; offset += PAGE) {
        bool too_big;
        char *js = page_json(b, offset, &too_big);
        if (!js) break;
        jl_doc *d = jl_parse(js, strlen(js), NULL, 0);
        free(js);
        const jl_val *root = d ? jl_root(d) : NULL;
        const jl_val *items = root ? jl_get(root, "items") : NULL;
        size_t n = jl_count(items);
        size_t total = (size_t)jl_num(root, "total", 0);
        loaded = true;
        for (size_t i = 0; i < n && np < max; i++) {
            const jl_val *it = jl_at(items, i);
            const char *uid = jl_str(it, "user_id");
            if (!br_nz(uid) || br_same_str(uid, self)) continue;
            const char *username = jl_str(it, "username"), *nick = jl_str(it, "nickname"), *disp = jl_str(it, "display_name");
            /* 插入的记号：用户名优先，否则昵称；必须整段是服务端认得的记号字符，且放得下（不截断）。都不行的成员不进候选 */
            const char *t = bridge_mention_token_ok(username) ? username : bridge_mention_token_ok(nick) ? nick : NULL;
            if (!t || strlen(t) >= TOKEN_CAP) continue;
            bool hit = nq == 0, is_pre = false;
            if (nq > 0) {
                is_pre = fold_prefix(username, fq, nq) || fold_prefix(nick, fq, nq) || fold_prefix(disp, fq, nq);
                hit = is_pre || br_fold_contains(username, fq, nq) || br_fold_contains(nick, fq, nq) || br_fold_contains(disp, fq, nq);
            }
            if (!hit) continue;
            int role = BRIDGE_ROLE_MEMBER;
            const char *rs = jl_str(it, "role");
            if (rs && !strcmp(rs, "owner")) role = BRIDGE_ROLE_OWNER;
            else if (rs && !strcmp(rs, "admin")) role = BRIDGE_ROLE_ADMIN;
            if (is_pre || nq == 0) fill(b, &pre[np++], uid, username, nick, disp, t, role, true);
            else if (nr < max) fill(b, &rest[nr++], uid, username, nick, disp, t, role, false);
        }
        jl_free(d);
        if ((np >= max && nr >= max) || np >= max || n == 0 || offset + PAGE >= total) break;   /* 前缀命中已满（其余排在后面，用不上了），或翻完 */
    }
    if (!loaded) {
        bridge_group_ensure(b);   /* 群资料没加载：触发加载，调用方稍后再取 */
        return -1;
    }
    int k = 0;
    for (int i = 0; i < np && k < max; i++) out[k++] = pre[i].c;
    for (int i = 0; i < nr && k < max; i++) out[k++] = rest[i].c;
    return k;
}

int bridge_mention_self_names(bridge *b, const char **out, int max) {
    if (!b || !out || max <= 0) return 0;
    const char *un = NULL, *nick = NULL;
    if (b->src.self_names) b->src.self_names(b->src.core, &un, &nick);
    else {
        const char *id;
        br_self_of(b, &id, &nick);
    }
    int n = 0;
    if (n < max && bridge_mention_token_ok(un)) out[n++] = un;
    if (n < max && bridge_mention_token_ok(nick) && (n == 0 || strcmp(out[0], nick) != 0)) out[n++] = nick;
    return n;
}

/* 成员缓存的版本：群成员总数（-1 = 没加载）。变了说明成员有增减，候选缓存要重取 */
int bridge_mention_members_rev(bridge *b) {
    if (!b || b->blocked || !b->room[0] || !b->src.group_members_get) return -1;
    char buf[2048];
    buf[0] = 0;
    int rc = b->src.group_members_get(b->src.core, b->room, 0, 1, buf, sizeof buf);
    if (rc <= 0) return -1;
    jl_doc *d = jl_parse(buf, strlen(buf), NULL, 0);
    int total = (int)jl_num(d ? jl_root(d) : NULL, "total", -1);
    jl_free(d);
    return total;
}

/* ---- 气泡里的 @名字 → 成员（024） ---- */
#define MN_IDS 24

static bool eq_server(const char *tok, size_t n, const char *name) { return um_name_matches(tok, (int)n, name); }

typedef struct {
    char id[64], username[130], nickname[130], display[130];
    int role;
} mn_row;

bool bridge_mention_resolve(bridge *b, const vm_msg *m, const char *token, int ntoken, vm_mention_who *out) {
    if (!b || !m || !token || ntoken <= 0 || ntoken >= (int)sizeof b->mn_cache[0].tok || !m->id || !m->mention_ids || m->nmention_ids <= 0 ||
        b->blocked || !b->room[0] || !b->src.group_members_get)
        return false;
    const vm_chat *chat = bridge_current_chat(b);
    if (!chat || chat->type != VM_ROOM_GROUP) return false;
    char tok[64];
    memcpy(tok, token, (size_t)ntoken);
    tok[ntoken] = 0;
    for (int i = 0; i < 32; i++) {   /* 命中缓存（同一条消息里同一个记号） */
        if (!b->mn_cache[i].used || strcmp(b->mn_cache[i].msg, m->id) != 0 || strcmp(b->mn_cache[i].tok, tok) != 0) continue;
        if (b->mn_cache[i].found) {
            if (out) *out = b->mn_cache[i].who;
            return true;
        }
        if (b->now < b->mn_cache[i].until) return false;
        b->mn_cache[i].used = false;   /* 负结果过期：重查（成员可能刚加载完） */
    }
    /* 取被 @ 的成员：分页翻核心的成员缓存，凑齐 mention_ids 里的成员就停 */
    const char *ids[MN_IDS];
    int nid = 0;
    for (int i = 0; i < m->nmention_ids && nid < MN_IDS; i++)
        if (br_nz(m->mention_ids[i])) ids[nid++] = m->mention_ids[i];
    mn_row rows[MN_IDS];
    cc_mention_member mem[MN_IDS];
    int nrow = 0;
    bool loaded = false;
    for (size_t offset = 0; nrow < nid; offset += PAGE) {
        bool too_big;
        char *js = page_json(b, offset, &too_big);
        if (!js) break;
        jl_doc *d = jl_parse(js, strlen(js), NULL, 0);
        free(js);
        const jl_val *root = d ? jl_root(d) : NULL;
        const jl_val *items = root ? jl_get(root, "items") : NULL;
        size_t n = jl_count(items), total = (size_t)jl_num(root, "total", 0);
        loaded = true;
        for (size_t i = 0; i < n && nrow < nid; i++) {
            const jl_val *it = jl_at(items, i);
            const char *uid = jl_str(it, "user_id");
            bool want = false;
            for (int k = 0; k < nid && br_nz(uid) && !want; k++) want = strcmp(ids[k], uid) == 0;
            if (!want) continue;
            mn_row *r = &rows[nrow];
            memset(r, 0, sizeof *r);
            br_copy_utf8(r->id, sizeof r->id, uid);
            br_copy_utf8(r->username, sizeof r->username, jl_str(it, "username"));
            br_copy_utf8(r->nickname, sizeof r->nickname, jl_str(it, "nickname"));
            br_copy_utf8(r->display, sizeof r->display, jl_str(it, "display_name"));
            const char *rs = jl_str(it, "role");
            r->role = rs && !strcmp(rs, "owner") ? BRIDGE_ROLE_OWNER : rs && !strcmp(rs, "admin") ? BRIDGE_ROLE_ADMIN : BRIDGE_ROLE_MEMBER;
            mem[nrow] = (cc_mention_member){ r->id, r->username, r->nickname };
            nrow++;
        }
        jl_free(d);
        if (n == 0 || offset + PAGE >= total) break;
    }
    if (!loaded) {
        bridge_group_ensure(b);   /* 成员还没加载：触发加载，下一帧再来；不缓存 */
        return false;
    }
    int hit = cc_mention_match_member(tok, (size_t)ntoken, mem, (size_t)nrow, ids, (size_t)nid, eq_server);
    int slot = b->mn_next++ % 32;
    b->mn_cache[slot].used = true;
    snprintf(b->mn_cache[slot].msg, sizeof b->mn_cache[slot].msg, "%s", m->id);
    snprintf(b->mn_cache[slot].tok, sizeof b->mn_cache[slot].tok, "%s", tok);
    b->mn_cache[slot].found = hit >= 0;
    b->mn_cache[slot].until = b->now + 5;
    if (hit < 0) return false;
    vm_mention_who *w = &b->mn_cache[slot].who;
    memset(w, 0, sizeof *w);
    const mn_row *r = &rows[hit];
    br_copy_utf8(w->id, sizeof w->id, r->id);
    br_copy_utf8(w->username, sizeof w->username, r->username);
    w->role = r->role;
    const char *nm = br_member_name(b, b->room, 1, r->id, br_first_nz(r->display, r->nickname, NULL), r->username, r->role);
    br_copy_utf8(w->name, sizeof w->name, br_nz(nm) ? nm : r->id);
    if (out) *out = *w;
    return true;
}
