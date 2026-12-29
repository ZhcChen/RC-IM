/* bridge：群管理（022 T041）。接口说明见 bridge_groups.h。 */
#include "bridge_groups.h"
#include "bridge_internal.h"
#include "bridge_friends.h"

#define GR_OPS_MAX 24
#define GR_RESULTS_MAX 16
#define GR_GONE_MAX 8
#define GR_GONE_DEDUP_S 30.0
#define GR_LOGS_PAGE 20
#define GR_BANS_PAGE 50

struct br_groups {
    bool ensured;
    struct { cc_req req; bool dirty, after_done; jl_doc *doc; bool truncated; } my, inv;
    vm_groups gv;
    vm_group *gitems;
    vm_ginvites iv;
    vm_ginvite *iitems;
    /* 管理页选定的群与各列表（结果 JSON 文档按页留着，界面拿到的字符串指向它们） */
    char room[CC_DB_ID_MAX_UI + 1];
    struct {
        cc_req req;
        bool more;              /* 在途的是“下一页”（日志） */
        bool reload;            /* 在途期间又要求重取（批量审批等）：在途的回来后补一次，列表不停在过期状态 */
        jl_doc **docs;
        int ndocs;
        void *items;
        int n;
        char cursor[512];
        vm_glist v;
    } ls[BGR_L_N];
    /* 预览 */
    vm_gpreview pv;
    cc_req pv_req;
    jl_doc *pv_doc;
    /* 群资料加载（权限要用）：同时只一个在途 */
    cc_req load_req;
    char load_room[CC_DB_ID_MAX_UI + 1];
    struct { cc_req req; int op; char key[257]; char room[257]; char name[128]; } ops[GR_OPS_MAX];
    int nops;
    bridge_gr_result res[GR_RESULTS_MAX];
    int nres;
    struct { char room[CC_DB_ID_MAX_UI + 1]; int reason; } gone[GR_GONE_MAX];
    int ngone;
    struct { char room[CC_DB_ID_MAX_UI + 1]; double at; } seen[GR_GONE_MAX];   /* 最近给过的（去重） */
};

/* ------------------------------------------------------------------ 真实核心的回调表 */
static cc_req c_my_load(void *c) { return cc_my_groups_load(c); }
static int c_my_get(void *c, char *buf, size_t cap) { return cc_my_groups_get(c, buf, cap); }
static cc_req c_create(void *c, const cc_group_create_in *in) { return cc_group_create(c, in); }
static cc_req c_update(void *c, const char *r, const char *n, const char *d) { return cc_group_update(c, r, n, d); }
static cc_req c_avatar(void *c, const char *r, const char *p) { return cc_group_avatar_set(c, r, p); }
static cc_req c_ann(void *c, const char *r, const char *t) { return cc_group_announcement_set(c, r, t); }
static cc_req c_rules(void *c, const char *r) { return cc_group_rules_load(c, r); }
static cc_req c_rule_save(void *c, const char *r, const char *id, const char *t, const char *x, int o, int a) { return cc_group_rule_save(c, r, id, t, x, o, a); }
static cc_req c_rule_del(void *c, const char *r, const char *id) { return cc_group_rule_delete(c, r, id); }
static cc_req c_settings(void *c, const char *r, const cc_group_settings_in *in) { return cc_group_settings_set(c, r, in); }
static cc_req c_gmute(void *c, const char *r, bool on, int m) { return cc_group_global_mute(c, r, on, m); }
static cc_req c_logs(void *c, const char *r, const char *cur, int lim) { return cc_group_logs_load(c, r, cur, lim); }
static cc_req c_transfer(void *c, const char *r, const char *u) { return cc_group_transfer(c, r, u); }
static cc_req c_leave(void *c, const char *r) { return cc_group_leave(c, r); }
static cc_req c_dissolve(void *c, const char *r) { return cc_group_dissolve(c, r); }
static int c_policy(void *c, const char *r, cc_group_policy *o) { return cc_group_policy_get(c, r, o); }
static unsigned c_actions(void *c, const char *r, const char *u) { return cc_group_member_actions(c, r, u); }
static cc_req c_admin(void *c, const char *r, const char *u, bool a) { return cc_group_admin_set(c, r, u, a); }
static cc_req c_remove(void *c, const char *r, const char *u) { return cc_group_member_remove(c, r, u); }
static cc_req c_mute(void *c, const char *r, const char *u, int h) { return cc_group_member_mute(c, r, u, h); }
static cc_req c_mutes(void *c, const char *r) { return cc_group_mutes_load(c, r); }
static cc_req c_unban(void *c, const char *r, const char *u) { return cc_group_unban(c, r, u); }
static cc_req c_bans(void *c, const char *r, const char *cur, int lim) { return cc_group_bans_list(c, r, cur, lim); }
static cc_req c_add(void *c, const char *r, const char *const *u, size_t n) { return cc_group_members_add(c, r, u, n); }
static cc_req c_invite(void *c, const char *r, const char *const *u, size_t n, const char *m) { return cc_group_invite(c, r, u, n, m); }
static cc_req c_approvals(void *c, const char *r, const char *s) { return cc_group_invite_approvals_load(c, r, s); }
static cc_req c_approval_review(void *c, const char *r, const char *id, bool ok, const char *why) { return cc_group_invite_approval_review(c, r, id, ok, why); }
static cc_req c_inv_load(void *c) { return cc_group_invitations_load(c); }
static int c_inv_get(void *c, char *buf, size_t cap) { return cc_group_invitations_get(c, buf, cap); }
static int c_inv_pending(void *c) { return cc_group_invitations_pending(c); }
static cc_req c_inv_respond(void *c, const char *id, const char *r, bool ok) { return cc_group_invitation_respond(c, id, r, ok); }
static cc_req c_jr(void *c, const char *r) { return cc_group_join_requests_load(c, r); }
static cc_req c_jr_review(void *c, const char *r, const char *id, bool ok, const char *why) { return cc_group_join_request_review(c, r, id, ok, why); }
static cc_req c_apply(void *c, const char *r, const char *m) { return cc_group_join_apply(c, r, m); }
static cc_req c_join(void *c, const char *r) { return cc_group_join(c, r); }
static cc_req c_links(void *c, const char *r) { return cc_group_invite_links_load(c, r); }
static cc_req c_link_create(void *c, const char *r, int64_t e, int m, bool rv) { return cc_group_invite_link_create(c, r, e, m, rv); }
static cc_req c_link_reset(void *c, const char *r, const char *id) { return cc_group_invite_link_reset(c, r, id); }
static cc_req c_link_delete(void *c, const char *r, const char *id) { return cc_group_invite_link_delete(c, r, id); }
static cc_req c_preview(void *c, const char *t) { return cc_group_invite_link_preview(c, t); }
static cc_req c_link_join(void *c, const char *t) { return cc_group_invite_link_join(c, t); }
static cc_req c_ban(void *c, const char *r, const char *u, const char *why, int d) { return cc_group_ban(c, r, u, why, d); }
/* 通用设置原文里的 group_member_profile_admin_only（核心只给原文） */
static int c_profile_admin_only(void *c) {
    size_t cap = 64 * 1024;
    char *buf = malloc(cap);
    if (!buf) return -1;
    int len = cc_chat_general_settings(c, buf, cap);
    int r = -1;
    if (len > 0) {
        jl_doc *d = jl_parse(buf, (size_t)len, NULL, 0);
        const jl_val *root = d ? jl_root(d) : NULL;
        const jl_val *data = root ? jl_get(root, "data") : NULL;   /* 原文可能带信封 */
        const jl_val *v = root ? jl_get(root, "group_member_profile_admin_only") : NULL;
        if (!v && data) v = jl_get(data, "group_member_profile_admin_only");
        r = v && v->type == JL_BOOL ? (v->b ? 1 : 0) : root ? 0 : -1;
        jl_free(d);
    }
    free(buf);
    return r;
}
const bridge_group_ops bridge_group_core_ops = {
    c_my_load, c_my_get, c_create, c_update, c_avatar, c_ann, c_rules, c_rule_save, c_rule_del, c_settings, c_gmute, c_logs,
    c_transfer, c_leave, c_dissolve, c_policy, c_actions, c_admin, c_remove, c_mute, c_mutes, c_add, c_invite, c_approvals,
    c_approval_review, c_inv_load, c_inv_get, c_inv_pending, c_inv_respond, c_jr, c_jr_review, c_apply, c_join, c_links,
    c_link_create, c_link_reset, c_link_delete, c_preview, c_link_join, c_profile_admin_only, c_ban, c_unban, c_bans,
};

/* ------------------------------------------------------------------ 状态 */
static const bridge_group_ops *ops_of(const bridge *b) { return b ? b->src.groups : NULL; }
static struct br_groups *gr_of(bridge *b) {
    if (!b->gr) b->gr = calloc(1, sizeof *b->gr);
    return b->gr;
}
bool bridge_groups_supported(const bridge *b) {
    const bridge_group_ops *o = ops_of(b);
    return o && o->my_groups_load && o->my_groups_get && o->invitations_load && o->invitations_get;
}

int bridge_group_text_chars(const char *s) {
    if (!s) return 0;
    int a, e, n = 0, len;
    bridge_utf8_trim(s, (int)strlen(s), &a, &e);
    for (int i = a; i < e; i += len) {
        br_utf8_next((const unsigned char *)s + i, e - i, &len);
        n++;
    }
    return n;
}
static bool blank(const char *s) {
    if (!s) return true;
    int a, e;
    bridge_utf8_trim(s, (int)strlen(s), &a, &e);
    return e <= a;
}

/* 复制核心缓存 JSON（放不下换大缓冲区，16 KB 起每次 ×8，最多 8 MB）；没有或失败为 NULL */
static jl_doc *get_doc(bridge *b, int (*get)(void *, char *, size_t)) {
    if (!get) return NULL;
    size_t cap = 16384;
    for (int tries = 0; tries < 4; tries++, cap *= 8) {
        char *buf = malloc(cap);
        if (!buf) return NULL;
        buf[0] = 0;
        int rc = get(b->src.core, buf, cap);
        if (rc > 0) {
            jl_doc *d = jl_parse(buf, (size_t)rc, NULL, 0);
            free(buf);
            return d;
        }
        free(buf);
        if (rc != CC_ERR_TOO_BIG) return NULL;
    }
    return NULL;
}
static const char *nzs(const jl_val *o, const char *k) {
    const char *s = jl_str(o, k);
    return br_nz(s) ? s : NULL;
}

/* ------------------------------------------------------------------ 我的群、收到的邀请 */
static void bury_my(bridge *b) {
    struct br_groups *g = b->gr;
    br_bury(b, GV_DOC, g->my.doc);
    br_bury(b, GV_MEM, g->gitems);
    g->my.doc = NULL;
    g->gitems = NULL;
    g->gv.items = NULL;
    g->gv.count = 0;
}
static void bury_inv(bridge *b) {
    struct br_groups *g = b->gr;
    br_bury(b, GV_DOC, g->inv.doc);
    br_bury(b, GV_MEM, g->iitems);
    g->inv.doc = NULL;
    g->iitems = NULL;
    g->iv.items = NULL;
    g->iv.count = 0;
}
static void rebuild_my(bridge *b, bool after_done) {
    struct br_groups *g = b->gr;
    jl_doc *d = get_doc(b, ops_of(b)->my_groups_get);
    const jl_val *root = jl_root(d);
    if (!root) {
        jl_free(d);
        if (after_done && g->gv.state != VM_LOAD_READY) g->gv.state = VM_LOAD_FAILED;   /* 加载成功却读不出缓存：失败态与重试 */
        return;
    }
    bury_my(b);
    g->my.doc = d;
    g->gv.truncated = jl_bool(root, "truncated", false);
    const jl_val *items = jl_get(root, "items");
    size_t n = jl_count(items);
    g->gitems = n ? calloc(n, sizeof(vm_group)) : NULL;
    int k = 0;
    for (size_t i = 0; g->gitems && i < n; i++) {
        const jl_val *o = jl_at(items, i);
        vm_group *x = &g->gitems[k];
        x->room_id = nzs(o, "room_id");
        if (!x->room_id) continue;
        x->name = nzs(o, "name");
        x->description = nzs(o, "description");
        x->member_count = (int)jl_num(o, "member_count", 0);
        x->favorited = jl_bool(o, "is_favorited", false);
        x->my_role = (int)jl_num(o, "my_role", BRIDGE_ROLE_UNKNOWN);
        x->av = br_av_from_id(x->room_id);
        k++;
    }
    g->gv.items = g->gitems;
    g->gv.count = k;
    g->gv.state = VM_LOAD_READY;
}
static void rebuild_inv(bridge *b, bool after_done) {
    struct br_groups *g = b->gr;
    jl_doc *d = get_doc(b, ops_of(b)->invitations_get);
    const jl_val *root = jl_root(d);
    if (!root) {
        jl_free(d);
        if (after_done && g->iv.state != VM_LOAD_READY) g->iv.state = VM_LOAD_FAILED;
        return;
    }
    bury_inv(b);
    g->inv.doc = d;
    g->iv.truncated = jl_bool(root, "truncated", false);
    const jl_val *items = jl_get(root, "items");
    size_t n = jl_count(items);
    g->iitems = n ? calloc(n, sizeof(vm_ginvite)) : NULL;
    int k = 0;
    for (size_t i = 0; g->iitems && i < n; i++) {
        const jl_val *o = jl_at(items, i);
        vm_ginvite *x = &g->iitems[k];
        x->id = nzs(o, "id");
        x->room_id = nzs(o, "room_id");
        if (!x->id || !x->room_id) continue;   /* 缺 id 的没法处理 */
        const char *st = jl_str(o, "status");
        if (st && strcmp(st, "pending") != 0 && strcmp(st, "0") != 0) continue;   /* 只列待处理的 */
        x->room_name = nzs(o, "room_name");
        x->inviter_id = nzs(o, "inviter_id");
        x->inviter_name = nzs(o, "inviter_name");
        x->message = nzs(o, "message");
        x->invited_ms = br_iso_to_ms(jl_str(o, "invited_at"));
        x->expires_ms = br_iso_to_ms(jl_str(o, "expires_at"));
        x->av = br_av_from_id(x->room_id);
        k++;
    }
    g->iv.items = g->iitems;
    g->iv.count = k;
    g->iv.state = VM_LOAD_READY;
}

void br_groups_sync(bridge *b) {
    struct br_groups *g = b->gr;
    if (!g || !bridge_groups_supported(b)) return;
    if (g->my.dirty) {
        bool after = g->my.after_done;
        g->my.dirty = g->my.after_done = false;
        rebuild_my(b, after);
    }
    if (g->inv.dirty) {
        bool after = g->inv.after_done;
        g->inv.dirty = g->inv.after_done = false;
        rebuild_inv(b, after);
    }
}

static void load_my(bridge *b) {
    const bridge_group_ops *o = ops_of(b);
    struct br_groups *g = gr_of(b);
    if (!g || b->blocked || g->my.req) return;
    cc_req r = o->my_groups_load(b->src.core);
    if (!r) return;
    g->my.req = r;
    if (g->gv.state != VM_LOAD_READY) g->gv.state = VM_LOAD_LOADING;
}
static void load_inv(bridge *b) {
    const bridge_group_ops *o = ops_of(b);
    struct br_groups *g = gr_of(b);
    if (!g || b->blocked || g->inv.req) return;
    cc_req r = o->invitations_load(b->src.core);
    if (!r) return;
    g->inv.req = r;
    if (g->iv.state != VM_LOAD_READY) g->iv.state = VM_LOAD_LOADING;
}
void bridge_groups_ensure(bridge *b) {
    if (!bridge_groups_supported(b) || b->blocked || !bridge_self_id(b)) return;
    struct br_groups *g = gr_of(b);
    if (!g || g->ensured) return;
    g->ensured = true;
    g->inv.dirty = true;   /* 核心已有的先显示 */
    load_inv(b);
}
void bridge_my_groups_reload(bridge *b) {
    if (!bridge_groups_supported(b)) return;
    struct br_groups *g = gr_of(b);
    if (g && g->gv.state == VM_LOAD_NONE) g->my.dirty = true;
    load_my(b);
}
void bridge_group_invitations_reload(bridge *b) {
    if (bridge_groups_supported(b)) load_inv(b);
}

static const vm_groups empty_groups;
static const vm_ginvites empty_inv;
static const vm_glist empty_list;
static const vm_gpreview empty_pv;
const vm_groups *bridge_my_groups(const bridge *b) { return b && b->gr ? &b->gr->gv : &empty_groups; }
const vm_ginvites *bridge_group_invitations(const bridge *b) { return b && b->gr ? &b->gr->iv : &empty_inv; }
int bridge_group_invitations_pending(const bridge *b) {
    const bridge_group_ops *o = ops_of(b);
    if (!o) return 0;
    int n = o->invitations_pending ? o->invitations_pending(b->src.core) : -1;
    if (n >= 0) return n;
    const vm_ginvites *v = bridge_group_invitations(b);
    return v->state == VM_LOAD_READY ? v->count : 0;
}
const vm_group *bridge_my_group_find(const bridge *b, const char *room_id) {
    const vm_groups *v = bridge_my_groups(b);
    for (int i = 0; room_id && i < v->count; i++)
        if (br_same_str(v->items[i].room_id, room_id)) return &v->items[i];
    return NULL;
}
bool bridge_group_match(const vm_group *g, const char *q) {
    if (!g) return false;
    if (!q) return true;
    int a, e;
    bridge_utf8_trim(q, (int)strlen(q), &a, &e);
    if (e <= a) return true;
    uint32_t fq[256];
    int nq = br_fold_str(q + a, e - a, fq, 256);
    return br_fold_contains(g->name, fq, nq);
}

/* ------------------------------------------------------------------ 权限 */
static void want_group(bridge *b, const char *room_id) {
    struct br_groups *g = gr_of(b);
    if (!g || g->load_req || !b->src.group_load || b->blocked || !br_nz(room_id)) return;
    cc_req r = b->src.group_load(b->src.core, room_id);
    if (!r) return;
    g->load_req = r;
    br_copy_utf8(g->load_room, sizeof g->load_room, room_id);
}
bool bridge_group_policy(bridge *b, const char *room_id, cc_group_policy *out) {
    const bridge_group_ops *o = ops_of(b);
    memset(out, 0, sizeof *out);
    if (!o || !o->policy_get || !br_nz(room_id)) return false;
    int rc = o->policy_get(b->src.core, room_id, out);
    if (rc == 0 && out->role != BRIDGE_ROLE_UNKNOWN) return true;
    memset(out, 0, sizeof *out);   /* 群没加载：按无权限，并请求加载 */
    if (rc == 1 || rc == 0) want_group(b, room_id);
    return false;
}
bool bridge_group_can_message_member(bridge *b, const char *room_id, const char *user_id, int target_role) {
    if (!br_nz(room_id) || !br_nz(user_id)) return false;
    const char *self = bridge_self_id(b);
    if (self && !strcmp(self, user_id)) return false;
    cc_group_policy p;
    if (!bridge_group_policy(b, room_id, &p)) return false;   /* 群资料没加载：按无权限 */
    if (p.can_manage) return true;
    return p.settings_known && p.member_can_contact_admins && (target_role == BRIDGE_ROLE_OWNER || target_role == BRIDGE_ROLE_ADMIN);
}
bool bridge_profile_show_message(bool is_friend, bool group_can_message) { return is_friend || group_can_message; }
unsigned bridge_group_member_actions(bridge *b, const char *room_id, const char *user_id) {
    const bridge_group_ops *o = ops_of(b);
    if (!o || !o->member_actions || !br_nz(room_id) || !br_nz(user_id)) return 0;
    return o->member_actions(b->src.core, room_id, user_id);
}

/* ------------------------------------------------------------------ 管理页的列表 */
static void list_clear(bridge *b, int w) {
    struct br_groups *g = b->gr;
    for (int i = 0; i < g->ls[w].ndocs; i++) br_bury(b, GV_DOC, g->ls[w].docs[i]);
    br_bury(b, GV_MEM, g->ls[w].docs);
    br_bury(b, GV_MEM, g->ls[w].items);
    memset(&g->ls[w], 0, sizeof g->ls[w]);
}
void bridge_gr_room(bridge *b, const char *room_id) {
    struct br_groups *g = b ? gr_of(b) : NULL;
    if (!g) return;
    if (room_id && !strcmp(g->room, room_id)) return;
    for (int w = 0; w < BGR_L_N; w++) list_clear(b, w);   /* 在途的结果到了也不再认（请求号清了） */
    br_copy_utf8(g->room, sizeof g->room, room_id ? room_id : "");
}
const char *bridge_gr_current(const bridge *b) { return b && b->gr && b->gr->room[0] ? b->gr->room : NULL; }
const vm_glist *bridge_gr_list(const bridge *b, int which) {
    if (!b || !b->gr || which < 0 || which >= BGR_L_N) return &empty_list;
    return &b->gr->ls[which].v;
}
void bridge_gr_list_load(bridge *b, int which, bool more) {
    const bridge_group_ops *o = ops_of(b);
    struct br_groups *g = b ? b->gr : NULL;
    if (!o || !g || !g->room[0] || which < 0 || which >= BGR_L_N || b->blocked) return;
    if (g->ls[which].req) {
        if (!more) g->ls[which].reload = true;
        return;
    }
    if (more && ((which != BGR_L_LOGS && which != BGR_L_BANS) || !g->ls[which].v.has_more || !g->ls[which].cursor[0])) return;
    void *c = b->src.core;
    const char *r = g->room;
    cc_req q = 0;
    switch (which) {
    case BGR_L_RULES: q = o->rules_load ? o->rules_load(c, r) : 0; break;
    case BGR_L_LOGS: q = o->logs_load ? o->logs_load(c, r, more ? g->ls[which].cursor : NULL, GR_LOGS_PAGE) : 0; break;
    case BGR_L_MUTES: q = o->mutes_load ? o->mutes_load(c, r) : 0; break;
    case BGR_L_BANS: q = o->bans_load ? o->bans_load(c, r, more ? g->ls[which].cursor : NULL, GR_BANS_PAGE) : 0; break;
    case BGR_L_APPROVALS: q = o->approvals_load ? o->approvals_load(c, r, "pending") : 0; break;
    case BGR_L_JOINREQS: q = o->join_requests_load ? o->join_requests_load(c, r) : 0; break;
    case BGR_L_LINKS: q = o->links_load ? o->links_load(c, r) : 0; break;
    }
    if (!q) return;
    g->ls[which].req = q;
    g->ls[which].more = more;
    g->ls[which].v.more_failed = false;
    if (g->ls[which].v.state != VM_LOAD_READY) g->ls[which].v.state = VM_LOAD_LOADING;
}

static int req_status(const jl_val *o) {
    const jl_val *s = jl_get(o, "status");
    if (s && s->type == JL_NUM) return s->num == 0 ? VM_GREQ_PENDING : s->num == 1 ? VM_GREQ_APPROVED : s->num == 2 ? VM_GREQ_REJECTED : VM_GREQ_OTHER;
    const char *t = jl_str(o, "status");
    if (!t || !strcmp(t, "pending")) return VM_GREQ_PENDING;
    if (!strcmp(t, "approved")) return VM_GREQ_APPROVED;
    if (!strcmp(t, "rejected")) return VM_GREQ_REJECTED;
    return VM_GREQ_OTHER;
}
static int link_status(const char *s) {
    if (!s || !strcmp(s, "active")) return VM_GLINK_ACTIVE;
    if (!strcmp(s, "revoked")) return VM_GLINK_REVOKED;
    if (!strcmp(s, "expired")) return VM_GLINK_EXPIRED;
    if (!strcmp(s, "full")) return VM_GLINK_FULL;
    return VM_GLINK_OTHER;
}
static size_t item_size(int w) {
    switch (w) {
    case BGR_L_RULES: return sizeof(vm_grule);
    case BGR_L_LOGS: return sizeof(vm_glog);
    case BGR_L_MUTES: return sizeof(vm_gmute);
    case BGR_L_BANS: return sizeof(vm_gban);
    case BGR_L_LINKS: return sizeof(vm_glink);
    default: return sizeof(vm_greq);
    }
}
static void point_view(struct br_groups *g, int w) {
    vm_glist *v = &g->ls[w].v;
    v->count = g->ls[w].n;
    v->rules = w == BGR_L_RULES ? g->ls[w].items : NULL;
    v->logs = w == BGR_L_LOGS ? g->ls[w].items : NULL;
    v->mutes = w == BGR_L_MUTES ? g->ls[w].items : NULL;
    v->bans = w == BGR_L_BANS ? g->ls[w].items : NULL;
    v->reqs = w == BGR_L_APPROVALS || w == BGR_L_JOINREQS ? g->ls[w].items : NULL;
    v->links = w == BGR_L_LINKS ? g->ls[w].items : NULL;
}
/* 一页结果 → 视图（日志的“下一页”追加，其余整表替换） */
static void list_done(bridge *b, int w, bool more, jl_doc *d) {
    struct br_groups *g = b->gr;
    const jl_val *root = jl_root(d);
    const jl_val *res = jl_get(root, "result");
    const jl_val *arr = w == BGR_L_RULES ? jl_get(root, "rules") : w == BGR_L_LOGS ? jl_get(root, "logs")
                      : w == BGR_L_BANS ? jl_get(root, "bans")
                      : w == BGR_L_MUTES ? jl_get(res, "mutes") : w == BGR_L_APPROVALS ? jl_get(res, "approvals")
                      : w == BGR_L_JOINREQS ? jl_get(res, "requests") : jl_get(res, "links");
    if (!root || !arr || arr->type != JL_ARR) {
        jl_free(d);
        if (more) g->ls[w].v.more_failed = true;
        if (!more && g->ls[w].v.state != VM_LOAD_READY) g->ls[w].v.state = VM_LOAD_FAILED;
        return;
    }
    if (!more) {   /* 整表替换：旧文档与数组延迟释放 */
        int keep_state = g->ls[w].v.state;
        list_clear(b, w);
        g->ls[w].v.state = keep_state;
    }
    jl_doc **nd = malloc(sizeof(jl_doc *) * (size_t)(g->ls[w].ndocs + 1));
    size_t add = jl_count(arr), sz = item_size(w);
    char *ni = calloc((size_t)g->ls[w].n + add + 1, sz);
    if (!nd || !ni) {
        free(nd);
        free(ni);
        jl_free(d);
        if (g->ls[w].v.state != VM_LOAD_READY) g->ls[w].v.state = VM_LOAD_FAILED;
        return;
    }
    if (g->ls[w].ndocs) memcpy(nd, g->ls[w].docs, sizeof(jl_doc *) * (size_t)g->ls[w].ndocs);
    nd[g->ls[w].ndocs] = d;
    br_bury(b, GV_MEM, g->ls[w].docs);
    g->ls[w].docs = nd;
    g->ls[w].ndocs++;
    if (g->ls[w].n) memcpy(ni, g->ls[w].items, sz * (size_t)g->ls[w].n);
    br_bury(b, GV_MEM, g->ls[w].items);   /* 本帧拿到的旧数组到下一次 sync 前仍有效 */
    g->ls[w].items = ni;
    int k = g->ls[w].n;
    for (size_t i = 0; i < add; i++) {
        const jl_val *o = jl_at(arr, i);
        const char *id = nzs(o, w == BGR_L_MUTES || w == BGR_L_BANS ? "user_id" : "id");
        if (!id) continue;   /* 缺 id 的跳过（没法处理） */
        if (w == BGR_L_RULES) {
            vm_grule *x = (vm_grule *)ni + k;
            x->id = id;
            x->title = nzs(o, "title");
            x->content = nzs(o, "content");
            x->active = jl_bool(o, "is_active", true);
            x->order = (int)jl_num(o, "order_index", 0);
        } else if (w == BGR_L_LOGS) {
            vm_glog *x = (vm_glog *)ni + k;
            x->id = id;
            x->operator_id = nzs(o, "operator_id");
            x->target_id = nzs(o, "target_user_id");
            x->type = nzs(o, "operation_type");
            x->at_ms = br_iso_to_ms(jl_str(o, "created_at"));
        } else if (w == BGR_L_MUTES) {
            if (!jl_bool(o, "is_active", true)) continue;
            vm_gmute *x = (vm_gmute *)ni + k;
            x->user_id = id;
            int h = (int)jl_num(o, "mute_duration_hours", 0);
            int64_t at = br_iso_to_ms(jl_str(o, "muted_at"));
            x->forever = h <= 0;
            x->until_ms = x->forever || !at ? 0 : at + (int64_t)h * 3600000;
        } else if (w == BGR_L_BANS) {
            vm_gban *x = (vm_gban *)ni + k;
            x->user_id = id;
            x->name = br_first_nz(nzs(o, "nickname"), nzs(o, "username"), NULL);
            x->reason = nzs(o, "reason");
            x->by_name = br_first_nz(nzs(o, "banned_by_nickname"), nzs(o, "banned_by_username"), NULL);
            x->at_ms = br_iso_to_ms(jl_str(o, "banned_at"));
            x->expires_ms = br_iso_to_ms(jl_str(o, "expires_at"));
            x->forever = x->expires_ms <= 0;   /* expires_at 为 null（或读不出）= 永久 */
        } else if (w == BGR_L_LINKS) {
            vm_glink *x = (vm_glink *)ni + k;
            x->id = id;
            x->code = nzs(o, "code");
            if (x->code) snprintf(x->url, sizeof x->url, "%s%s", BRIDGE_GROUP_LINK_HOST, x->code);
            x->expires_ms = br_iso_to_ms(jl_str(o, "expires_at"));
            x->max_uses = (int)jl_num(o, "max_uses", 0);
            x->used = (int)jl_num(o, "used_count", 0);
            x->require_review = jl_bool(o, "require_review", false);
            x->status = link_status(jl_str(o, "status"));
        } else {
            vm_greq *x = (vm_greq *)ni + k;
            x->id = id;
            x->message = nzs(o, "message");
            x->status = req_status(o);
            x->at_ms = br_iso_to_ms(jl_str(o, "created_at"));
            if (w == BGR_L_JOINREQS) x->who = nzs(o, "applicant_id");
            else {
                x->who = nzs(o, "invitee_id");
                x->who_name = br_first_nz(nzs(o, "invitee_nickname"), nzs(o, "invitee_username"), NULL);
                x->by = nzs(o, "inviter_id");
                x->by_name = br_first_nz(nzs(o, "inviter_nickname"), nzs(o, "inviter_username"), NULL);
            }
        }
        k++;
    }
    g->ls[w].n = k;
    if (w == BGR_L_BANS) g->ls[w].v.total = (int)jl_num(root, "total", 0);
    if (w == BGR_L_LOGS || w == BGR_L_BANS) {
        g->ls[w].v.has_more = jl_bool(root, "has_more", false);
        br_copy_utf8(g->ls[w].cursor, sizeof g->ls[w].cursor, jl_str(root, "next_cursor"));
        if (!g->ls[w].cursor[0]) g->ls[w].v.has_more = false;
    }
    if (w == BGR_L_LINKS) g->ls[w].v.max_links = (int)jl_num(res, "max_active_links", 0);
    point_view(g, w);
    g->ls[w].v.state = VM_LOAD_READY;
}
bool bridge_gr_muted(const bridge *b, const char *user_id, int64_t *until_ms) {
    const vm_glist *v = bridge_gr_list(b, BGR_L_MUTES);
    for (int i = 0; user_id && v->state == VM_LOAD_READY && i < v->count; i++)
        if (br_same_str(v->mutes[i].user_id, user_id)) {
            if (until_ms) *until_ms = v->mutes[i].forever ? 0 : v->mutes[i].until_ms;
            return true;
        }
    return false;
}

/* ------------------------------------------------------------------ 预览 */
static int jstate_of(const char *s) {
    static const char *const N[] = { "joinable", "require_review", "pending", "approved", "member", "banned", "dissolved", "revoked",
                                     "expired", "full", "unknown" };
    for (int i = 0; s && i < (int)(sizeof N / sizeof N[0]); i++)
        if (!strcmp(s, N[i])) return i;
    return VM_GJ_UNKNOWN;
}
bool bridge_group_preview(bridge *b, const char *text) {
    const bridge_group_ops *o = ops_of(b);
    if (!o || !o->link_preview || !text || b->blocked) return false;
    char code[32];
    if (cc_group_invite_code_parse(text, code, sizeof code) <= 0) return false;
    struct br_groups *g = gr_of(b);
    if (!g) return false;
    cc_req r = o->link_preview(b->src.core, text);
    if (!r) return false;
    g->pv_req = r;   /* 旧的预览结果到了也不再认 */
    br_bury(b, GV_DOC, g->pv_doc);
    g->pv_doc = NULL;
    memset(&g->pv, 0, sizeof g->pv);
    snprintf(g->pv.code_text, sizeof g->pv.code_text, "%s", code);
    g->pv.state = VM_LOAD_LOADING;
    return true;
}
const vm_gpreview *bridge_group_preview_result(const bridge *b) { return b && b->gr ? &b->gr->pv : &empty_pv; }
void bridge_group_preview_clear(bridge *b) {
    if (!b || !b->gr) return;
    br_bury(b, GV_DOC, b->gr->pv_doc);
    b->gr->pv_doc = NULL;
    b->gr->pv_req = 0;
    memset(&b->gr->pv, 0, sizeof b->gr->pv);
}
static void preview_done(bridge *b, jl_doc *d) {
    struct br_groups *g = b->gr;
    const jl_val *root = jl_root(d);
    const char *st = jl_str(root, "state");
    if (!root || !st) {
        jl_free(d);
        g->pv.state = VM_LOAD_FAILED;
        g->pv.fail = CC_FAIL_DECODING;
        return;
    }
    g->pv_doc = d;
    g->pv.jstate = jstate_of(st);
    const jl_val *room = jl_get(jl_get(root, "preview"), "room");
    g->pv.room_id = br_first_nz(nzs(root, "room_id"), nzs(room, "id"), NULL);
    g->pv.name = nzs(room, "name");
    g->pv.member_count = (int)jl_num(room, "member_count", 0);
    g->pv.av = br_av_from_id(g->pv.room_id ? g->pv.room_id : g->pv.code_text);
    g->pv.state = VM_LOAD_READY;
}

/* ------------------------------------------------------------------ 命令 */
bool bridge_gr_busy(const bridge *b, const char *key) {
    for (int i = 0; b && b->gr && key && i < b->gr->nops; i++) {
        const char *k = b->gr->ops[i].key;
        if (!strcmp(k, key)) return true;
        /* 内部前缀的 key（\001xx:对象）：按对象本身也算在途（改资料时群也算忙，离开 / 解散等它结束） */
        const char *c = k[0] == '\001' && key[0] != '\001' ? strchr(k, ':') : NULL;
        if (c && !strcmp(c + 1, key)) return true;
    }
    return false;
}
bool bridge_gr_op_running(const bridge *b, int op) {
    for (int i = 0; b && b->gr && i < b->gr->nops; i++)
        if (b->gr->ops[i].op == op) return true;
    return false;
}
static struct br_groups *can_submit(bridge *b, const char *key) {
    if (!ops_of(b) || b->blocked || !br_nz(key) || strlen(key) > CC_DB_ID_MAX_UI) return NULL;
    struct br_groups *g = gr_of(b);
    if (!g || g->nops >= GR_OPS_MAX || bridge_gr_busy(b, key)) return NULL;
    return g;
}
static bool track(bridge *b, cc_req r, int op, const char *key, const char *room, const char *name) {
    if (!r) return false;
    struct br_groups *g = b->gr;
    g->ops[g->nops].req = r;
    g->ops[g->nops].op = op;
    snprintf(g->ops[g->nops].key, sizeof g->ops[0].key, "%s", key);
    snprintf(g->ops[g->nops].room, sizeof g->ops[0].room, "%s", room ? room : "");
    br_copy_utf8(g->ops[g->nops].name, sizeof g->ops[0].name, name ? name : "");
    g->nops++;
    return true;
}
#define OPF(f) const bridge_group_ops *o = ops_of(b); if (!o || !o->f) return false

static bool ids_ok(const char *const *ids, int n) {
    if (!ids || n < 1 || n > BRIDGE_GROUP_PICK_MAX) return false;
    for (int i = 0; i < n; i++)
        if (!br_nz(ids[i]) || strlen(ids[i]) > CC_DB_ID_MAX_UI) return false;
    return true;
}
bool bridge_group_create(bridge *b, const char *name, const char *description, const char *const *member_ids, int n,
                         const char *avatar_path) {
    OPF(create);
    int nc = bridge_group_text_chars(name);
    if (nc < 1 || nc > BRIDGE_GROUP_NAME_MAX || bridge_group_text_chars(description) > BRIDGE_GROUP_DESC_MAX || !ids_ok(member_ids, n) ||
        bridge_gr_op_running(b, BGR_OP_CREATE) || !can_submit(b, "\001create"))
        return false;
    cc_group_create_in in = { .name = name, .description = blank(description) ? NULL : description, .member_ids = member_ids,
                              .member_count = (size_t)n, .avatar_path = br_nz(avatar_path) ? avatar_path : NULL };
    return track(b, o->create(b->src.core, &in), BGR_OP_CREATE, "\001create", NULL, name);
}
bool bridge_group_update(bridge *b, const char *room_id, const char *name, const char *description) {
    OPF(update);
    if (!name && !description) return false;
    int nc = name ? bridge_group_text_chars(name) : 1;
    if (nc < 1 || nc > BRIDGE_GROUP_NAME_MAX || bridge_group_text_chars(description) > BRIDGE_GROUP_DESC_MAX) return false;
    char key[CC_DB_ID_MAX_UI + 8];
    snprintf(key, sizeof key, "\001up:%s", room_id ? room_id : "");
    if (!br_nz(room_id) || !can_submit(b, key)) return false;
    return track(b, o->update(b->src.core, room_id, name, description), BGR_OP_UPDATE, key, room_id, name);
}
bool bridge_group_avatar(bridge *b, const char *room_id, const char *path) {
    OPF(avatar_set);
    char key[CC_DB_ID_MAX_UI + 8];
    snprintf(key, sizeof key, "\001av:%s", room_id ? room_id : "");
    if (!br_nz(room_id) || !br_nz(path) || !can_submit(b, key)) return false;
    return track(b, o->avatar_set(b->src.core, room_id, path), BGR_OP_AVATAR, key, room_id, NULL);
}
bool bridge_group_announce(bridge *b, const char *room_id, const char *content) {
    OPF(announcement_set);
    if (content && (blank(content) || bridge_group_text_chars(content) > BRIDGE_GROUP_ANN_MAX)) return false;
    char key[CC_DB_ID_MAX_UI + 8];
    snprintf(key, sizeof key, "\001an:%s", room_id ? room_id : "");
    if (!br_nz(room_id) || !can_submit(b, key)) return false;
    return track(b, o->announcement_set(b->src.core, room_id, content), content ? BGR_OP_ANNOUNCE : BGR_OP_ANN_DELETE, key, room_id, NULL);
}
bool bridge_group_rule_save(bridge *b, const char *room_id, const char *rule_id, const char *title, const char *content) {
    OPF(rule_save);
    int tc = bridge_group_text_chars(title);
    if (tc < 1 || tc > BRIDGE_GROUP_RULE_TITLE_MAX || blank(content)) return false;
    char key[CC_DB_ID_MAX_UI + 8];
    snprintf(key, sizeof key, "\001rl:%s", br_nz(rule_id) ? rule_id : "new");
    if (!br_nz(room_id) || !can_submit(b, key)) return false;
    return track(b, o->rule_save(b->src.core, room_id, br_nz(rule_id) ? rule_id : NULL, title, content, -1, -1), BGR_OP_RULE_SAVE, key,
                 room_id, title);
}
bool bridge_group_rule_delete(bridge *b, const char *room_id, const char *rule_id) {
    OPF(rule_delete);
    char key[CC_DB_ID_MAX_UI + 8];
    snprintf(key, sizeof key, "\001rl:%s", rule_id ? rule_id : "");
    if (!br_nz(room_id) || !br_nz(rule_id) || !can_submit(b, key)) return false;
    return track(b, o->rule_delete(b->src.core, room_id, rule_id), BGR_OP_RULE_DELETE, key, room_id, NULL);
}
bool bridge_group_settings(bridge *b, const char *room_id, const cc_group_settings_in *in) {
    OPF(settings_set);
    char key[CC_DB_ID_MAX_UI + 8];
    snprintf(key, sizeof key, "\001st:%s", room_id ? room_id : "");
    if (!in || !br_nz(room_id) || !can_submit(b, key)) return false;
    return track(b, o->settings_set(b->src.core, room_id, in), BGR_OP_SETTINGS, key, room_id, NULL);
}
bool bridge_group_mute_all(bridge *b, const char *room_id, bool enabled) {
    OPF(global_mute);
    char key[CC_DB_ID_MAX_UI + 8];
    snprintf(key, sizeof key, "\001st:%s", room_id ? room_id : "");   /* 与权限开关同一把锁：都改群设置 */
    if (!br_nz(room_id) || !can_submit(b, key)) return false;
    return track(b, o->global_mute(b->src.core, room_id, enabled, 0), BGR_OP_MUTE_ALL, key, room_id, NULL);
}
/* 针对某个群（退群、解散、转让）：key 为 room_id，同一个群同时只一个 */
bool bridge_group_transfer(bridge *b, const char *room_id, const char *user_id, const char *name) {
    OPF(transfer);
    if (!br_nz(user_id) || !can_submit(b, room_id)) return false;
    return track(b, o->transfer(b->src.core, room_id, user_id), BGR_OP_TRANSFER, room_id, room_id, name);
}
bool bridge_group_leave(bridge *b, const char *room_id, const char *name) {
    OPF(leave);
    if (!can_submit(b, room_id)) return false;
    return track(b, o->leave(b->src.core, room_id), BGR_OP_LEAVE, room_id, room_id, name);
}
bool bridge_group_dissolve(bridge *b, const char *room_id, const char *name) {
    OPF(dissolve);
    if (!can_submit(b, room_id)) return false;
    return track(b, o->dissolve(b->src.core, room_id), BGR_OP_DISSOLVE, room_id, room_id, name);
}
/* 针对成员：key 为 user_id（同一个人同时只一个操作） */
bool bridge_group_admin(bridge *b, const char *room_id, const char *user_id, bool admin, const char *name) {
    OPF(admin_set);
    if (!br_nz(room_id) || !can_submit(b, user_id)) return false;
    return track(b, o->admin_set(b->src.core, room_id, user_id, admin), admin ? BGR_OP_ADMIN : BGR_OP_UNADMIN, user_id, room_id, name);
}
bool bridge_group_remove(bridge *b, const char *room_id, const char *user_id, const char *name) {
    OPF(member_remove);
    if (!br_nz(room_id) || !can_submit(b, user_id)) return false;
    return track(b, o->member_remove(b->src.core, room_id, user_id), BGR_OP_REMOVE, user_id, room_id, name);
}
bool bridge_group_ban(bridge *b, const char *room_id, const char *user_id, const char *name) {
    OPF(member_ban);
    if (!br_nz(room_id) || !br_nz(user_id) || !can_submit(b, user_id)) return false;
    return track(b, o->member_ban(b->src.core, room_id, user_id, NULL, 0), BGR_OP_BAN, user_id, room_id, name);
}
bool bridge_group_unban(bridge *b, const char *room_id, const char *user_id, const char *name) {
    OPF(member_unban);
    if (!br_nz(room_id) || !br_nz(user_id) || !can_submit(b, user_id)) return false;
    return track(b, o->member_unban(b->src.core, room_id, user_id), BGR_OP_UNBAN, user_id, room_id, name);
}
bool bridge_group_mute(bridge *b, const char *room_id, const char *user_id, int hours, const char *name) {
    OPF(member_mute);
    if (hours != CC_GROUP_UNMUTE && (hours < 0 || hours > 87600)) return false;
    if (!br_nz(room_id) || !can_submit(b, user_id)) return false;
    return track(b, o->member_mute(b->src.core, room_id, user_id, hours), hours == CC_GROUP_UNMUTE ? BGR_OP_UNMUTE : BGR_OP_MUTE, user_id,
                 room_id, name);
}
bool bridge_group_add_members(bridge *b, const char *room_id, const char *const *user_ids, int n, const char *message) {
    const bridge_group_ops *o = ops_of(b);
    if (!o || !ids_ok(user_ids, n) || bridge_group_text_chars(message) > BRIDGE_GROUP_NOTE_MAX) return false;
    cc_group_policy p;
    if (!bridge_group_policy(b, room_id, &p)) return false;   /* 群没加载：不知道该拉人还是邀请 */
    bool add = p.can_manage;
    if (add ? !o->members_add : !o->invite || (!add && !p.can_invite)) return false;
    char key[CC_DB_ID_MAX_UI + 8];
    snprintf(key, sizeof key, "\001ad:%s", room_id);
    if (!can_submit(b, key)) return false;
    cc_req r = add ? o->members_add(b->src.core, room_id, user_ids, (size_t)n)
                   : o->invite(b->src.core, room_id, user_ids, (size_t)n, blank(message) ? NULL : message);
    return track(b, r, add ? BGR_OP_ADD : BGR_OP_INVITE, key, room_id, NULL);
}
bool bridge_group_review(bridge *b, int which, const char *room_id, const char *id, bool approve, const char *reason) {
    const bridge_group_ops *o = ops_of(b);
    if (!o || (which != BGR_L_APPROVALS && which != BGR_L_JOINREQS) || bridge_group_text_chars(reason) > BRIDGE_GROUP_NOTE_MAX) return false;
    if (which == BGR_L_APPROVALS ? !o->approval_review : !o->join_request_review) return false;
    if (!br_nz(room_id) || !can_submit(b, id)) return false;
    const char *why = blank(reason) ? NULL : reason;
    cc_req r = which == BGR_L_APPROVALS ? o->approval_review(b->src.core, room_id, id, approve, why)
                                        : o->join_request_review(b->src.core, room_id, id, approve, why);
    return track(b, r, BGR_OP_REVIEW, id, room_id, which == BGR_L_APPROVALS ? "a" : "j");
}
bool bridge_group_invitation_respond(bridge *b, const char *invitation_id, const char *room_id, bool accept, const char *name) {
    OPF(invitation_respond);
    if (!can_submit(b, invitation_id)) return false;
    return track(b, o->invitation_respond(b->src.core, invitation_id, br_nz(room_id) ? room_id : NULL, accept),
                 accept ? BGR_OP_INV_ACCEPT : BGR_OP_INV_DECLINE, invitation_id, room_id, name);
}
bool bridge_group_join_apply(bridge *b, const char *room_id, const char *message) {
    OPF(join_apply);
    if (bridge_group_text_chars(message) > BRIDGE_GROUP_NOTE_MAX || !can_submit(b, room_id)) return false;
    return track(b, o->join_apply(b->src.core, room_id, blank(message) ? NULL : message), BGR_OP_JOIN_APPLY, room_id, room_id, NULL);
}
bool bridge_group_join(bridge *b, const char *room_id) {
    OPF(join);
    if (!can_submit(b, room_id)) return false;
    return track(b, o->join(b->src.core, room_id), BGR_OP_JOIN, room_id, room_id, NULL);
}
bool bridge_group_link_join(bridge *b, const char *text) {
    OPF(link_join);
    char code[32];
    if (!text || cc_group_invite_code_parse(text, code, sizeof code) <= 0 || !can_submit(b, code)) return false;
    return track(b, o->link_join(b->src.core, code), BGR_OP_LINK_JOIN, code, NULL, NULL);
}
bool bridge_group_link_create(bridge *b, const char *room_id, int64_t expires_in_seconds, int max_uses, bool require_review) {
    OPF(link_create);
    if (expires_in_seconds != 0 && (expires_in_seconds < 60 || expires_in_seconds > 31536000)) return false;
    if (max_uses < 0 || max_uses > 100000) return false;
    char key[CC_DB_ID_MAX_UI + 8];
    snprintf(key, sizeof key, "\001lk:%s", room_id ? room_id : "");
    if (!br_nz(room_id) || !can_submit(b, key)) return false;
    return track(b, o->link_create(b->src.core, room_id, expires_in_seconds, max_uses, require_review), BGR_OP_LINK_CREATE, key, room_id, NULL);
}
bool bridge_group_link_reset(bridge *b, const char *room_id, const char *link_id) {
    OPF(link_reset);
    if (!br_nz(room_id) || !can_submit(b, link_id)) return false;
    return track(b, o->link_reset(b->src.core, room_id, link_id), BGR_OP_LINK_RESET, link_id, room_id, NULL);
}
bool bridge_group_link_delete(bridge *b, const char *room_id, const char *link_id) {
    OPF(link_delete);
    if (!br_nz(room_id) || !can_submit(b, link_id)) return false;
    return track(b, o->link_delete(b->src.core, room_id, link_id), BGR_OP_LINK_DELETE, link_id, room_id, NULL);
}

/* ------------------------------------------------------------------ 结果与事件 */
static void push_result(struct br_groups *g, const bridge_gr_result *r) {
    if (g->nres == GR_RESULTS_MAX) {   /* 界面每帧取，正常不会满；满了丢最旧的（只是提示） */
        memmove(&g->res[0], &g->res[1], sizeof g->res[0] * (GR_RESULTS_MAX - 1));
        g->nres--;
    }
    g->res[g->nres++] = *r;
}
bool bridge_groups_take_result(bridge *b, bridge_gr_result *out) {
    struct br_groups *g = b ? b->gr : NULL;
    if (!g || !g->nres) return false;
    *out = g->res[0];
    memmove(&g->res[0], &g->res[1], sizeof g->res[0] * (size_t)(g->nres - 1));
    g->nres--;
    return true;
}
bool bridge_group_take_removed(bridge *b, char *room_id, size_t cap, int *reason) {
    struct br_groups *g = b ? b->gr : NULL;
    if (!g || !g->ngone) return false;
    if (room_id && cap) snprintf(room_id, cap, "%s", g->gone[0].room);
    if (reason) *reason = g->gone[0].reason;
    memmove(&g->gone[0], &g->gone[1], sizeof g->gone[0] * (size_t)(g->ngone - 1));
    g->ngone--;
    return true;
}

/* 列表跟着操作走：成功后（或结果不确定时）重取管理页里受影响的表 */
static void refresh_lists(bridge *b, int op, const char *room, const char *tag) {
    struct br_groups *g = b->gr;
    bool here = room && room[0] && !strcmp(room, g->room);
    if (here && (op == BGR_OP_RULE_SAVE || op == BGR_OP_RULE_DELETE)) bridge_gr_list_load(b, BGR_L_RULES, false);
    if (here && (op == BGR_OP_MUTE || op == BGR_OP_UNMUTE || op == BGR_OP_REMOVE || op == BGR_OP_BAN)) bridge_gr_list_load(b, BGR_L_MUTES, false);
    /* 封禁名单：只刷新加载过的；解除封禁成功时本地去掉那一行（ban_remove），不重取，已翻开的页与滚动位置保留 */
    if (here && (op == BGR_OP_BAN || op == BGR_OP_UNBAN) && g->ls[BGR_L_BANS].v.state != VM_LOAD_NONE) bridge_gr_list_load(b, BGR_L_BANS, false);
    if (here && op == BGR_OP_REVIEW) bridge_gr_list_load(b, tag && tag[0] == 'a' ? BGR_L_APPROVALS : BGR_L_JOINREQS, false);
    if (here && (op == BGR_OP_LINK_CREATE || op == BGR_OP_LINK_RESET || op == BGR_OP_LINK_DELETE)) bridge_gr_list_load(b, BGR_L_LINKS, false);
    if (here && op == BGR_OP_INVITE) bridge_gr_list_load(b, BGR_L_APPROVALS, false);
    if (op == BGR_OP_INV_ACCEPT || op == BGR_OP_INV_DECLINE) load_inv(b);
    if ((op == BGR_OP_CREATE || op == BGR_OP_JOIN || op == BGR_OP_LINK_JOIN || op == BGR_OP_INV_ACCEPT || op == BGR_OP_LEAVE ||
         op == BGR_OP_DISSOLVE || op == BGR_OP_UPDATE) && g->gv.state != VM_LOAD_NONE)
        load_my(b);
}

/* 解除封禁成功（或服务端说本来就不在名单）：从已加载的封禁名单里去掉这个人；条目的字符串仍指向留着的 JSON 文档 */
static void ban_remove(bridge *b, const char *room, const char *user_id) {
    struct br_groups *g = b->gr;
    if (!room || !user_id || strcmp(room, g->room) != 0 || !g->ls[BGR_L_BANS].items) return;
    vm_gban *a = g->ls[BGR_L_BANS].items;
    for (int i = 0; i < g->ls[BGR_L_BANS].n; i++) {
        if (!br_same_str(a[i].user_id, user_id)) continue;
        memmove(&a[i], &a[i + 1], sizeof a[0] * (size_t)(g->ls[BGR_L_BANS].n - i - 1));
        g->ls[BGR_L_BANS].n--;
        if (g->ls[BGR_L_BANS].v.total > 0) g->ls[BGR_L_BANS].v.total--;
        point_view(g, BGR_L_BANS);
        return;
    }
}

static void fill_fail(bridge_gr_result *r, const jl_val *o) {
    r->fail = (int)jl_num(o, "fail", CC_FAIL_UNKNOWN);
    r->http_status = (int)jl_num(o, "status", 0);
    r->code = (int)jl_num(o, "code", 0);
    br_copy_utf8(r->server_message, sizeof r->server_message, jl_str(o, "server_message"));
    br_copy_utf8(r->stage, sizeof r->stage, jl_str(o, "stage"));
}
static int gone_reason(const char *s) {
    return s && !strcmp(s, "dissolved") ? BGR_GONE_DISSOLVED : s && !strcmp(s, "kicked") ? BGR_GONE_KICKED : BGR_GONE_LEFT;
}
static void on_removed(bridge *b, const jl_val *o) {
    struct br_groups *g = b->gr;
    const char *room = nzs(o, "room_id");
    if (!room || strlen(room) > CC_DB_ID_MAX_UI) return;
    for (int i = 0; i < GR_GONE_MAX; i++)   /* 同一群 30 秒内只给一次（核心对同一件事可能推多次） */
        if (g->seen[i].room[0] && !strcmp(g->seen[i].room, room) && b->now - g->seen[i].at < GR_GONE_DEDUP_S) return;
    int slot = 0;
    for (int i = 1; i < GR_GONE_MAX; i++)
        if (g->seen[i].at < g->seen[slot].at) slot = i;
    snprintf(g->seen[slot].room, sizeof g->seen[slot].room, "%s", room);
    g->seen[slot].at = b->now;
    if (!strcmp(g->room, room)) bridge_gr_room(b, NULL);   /* 管理页数据作废 */
    if (g->ngone == GR_GONE_MAX) {
        memmove(&g->gone[0], &g->gone[1], sizeof g->gone[0] * (GR_GONE_MAX - 1));
        g->ngone--;
    }
    snprintf(g->gone[g->ngone].room, sizeof g->gone[0].room, "%s", room);
    g->gone[g->ngone++].reason = gone_reason(jl_str(o, "reason"));
}

static void op_done(bridge_gr_result *r, const jl_val *o) {
    const jl_val *res = jl_get(o, "result");
    switch (r->op) {
    case BGR_OP_CREATE: {
        const jl_val *room = jl_get(o, "room");
        br_copy_utf8(r->room, sizeof r->room, br_first_nz(nzs(room, "id"), nzs(room, "room_id"), NULL));
        r->count = (int)jl_count(jl_get(o, "added_user_ids"));
        const jl_val *av = jl_get(o, "avatar");
        bool av_bad = av && av->type == JL_OBJ && !jl_bool(av, "ok", true);
        if (av_bad) br_copy_utf8(r->stage, sizeof r->stage, jl_str(av, "stage"));
        r->partial = av_bad || jl_count(jl_get(o, "rejected_user_ids")) > 0 || jl_count(jl_get(o, "invited_user_ids")) > 0;
        if (!r->room[0]) {   /* 合同要求 room：没有按失败（不确定）处理 */
            r->status = BRIDGE_RES_FAILED;
            r->fail = CC_FAIL_DECODING;
            r->uncertain = true;
        }
        break;
    }
    case BGR_OP_ADD:
        r->count = (int)jl_count(jl_get(res, "added_user_ids"));
        r->readded_count = (int)jl_count(jl_get(res, "readded_user_ids"));
        r->partial = jl_count(jl_get(res, "rejected_user_ids")) > 0 || jl_count(jl_get(res, "skipped_user_ids")) > 0 ||
                     jl_count(jl_get(res, "invited_user_ids")) > 0;
        break;
    case BGR_OP_INVITE: {
        int inv = (int)jl_count(jl_get(res, "invitations")), pend = (int)jl_count(jl_get(res, "pending_approvals"));
        r->count = inv;
        r->pending_review = pend > 0 && inv == 0;
        r->partial = jl_count(jl_get(res, "skipped")) > 0;
        break;
    }
    case BGR_OP_LINK_JOIN: {
        const char *t = jl_str(o, "result");
        r->pending_review = t && !strcmp(t, "pending_review");
        br_copy_utf8(r->room, sizeof r->room, jl_str(o, "room_id"));
        break;
    }
    case BGR_OP_INV_ACCEPT:
    case BGR_OP_JOIN:
        if (!r->room[0]) br_copy_utf8(r->room, sizeof r->room, jl_str(o, "room_id"));
        break;
    }
}

bool br_groups_on_event(bridge *b, const cc_event *ev) {
    struct br_groups *g = b->gr;
    if (!bridge_groups_supported(b)) return false;
    if (!ev->req) {
        if (ev->kind == CC_EV_MY_GROUPS) {
            if ((g = gr_of(b))) g->my.dirty = g->gv.state != VM_LOAD_NONE;   /* 没打开过我的群不重建 */
            return true;
        }
        if (ev->kind == CC_EV_GROUP_INVITATIONS) {
            if ((g = gr_of(b))) g->inv.dirty = true;
            return true;
        }
        if (ev->kind == CC_EV_GROUP_REMOVED) {
            if (!(g = gr_of(b))) return true;
            jl_doc *d = ev->payload_json ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
            on_removed(b, jl_root(d));
            jl_free(d);
            return true;
        }
        return false;
    }
    if (!g || (ev->kind != CC_EV_DONE && ev->kind != CC_EV_FAILED)) return false;
    bool done = ev->kind == CC_EV_DONE;
    if (ev->req == g->load_req) {   /* 群资料加载：结果走 CC_EV_GROUP_INFO，这里只清在途 */
        g->load_req = 0;
        return false;   /* 资料面板也可能在等同一个请求号以外的事件，不吞 */
    }
    jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
    const jl_val *o = jl_root(d);
    if (ev->req == g->my.req || ev->req == g->inv.req) {
        bool my = ev->req == g->my.req;
        if (my) g->my.req = 0;
        else g->inv.req = 0;
        int *st = my ? &g->gv.state : &g->iv.state;
        if (done) {
            if (my) g->my.dirty = g->my.after_done = true;
            else g->inv.dirty = g->inv.after_done = true;
        } else if (*st != VM_LOAD_READY)
            *st = (int)jl_num(o, "fail", 0) == CC_FAIL_CANCELLED ? VM_LOAD_NONE : VM_LOAD_FAILED;
        jl_free(d);
        return true;
    }
    if (ev->req == g->pv_req) {
        g->pv_req = 0;
        if (done) {
            preview_done(b, d);
            return true;
        }
        g->pv.state = VM_LOAD_FAILED;
        g->pv.fail = (int)jl_num(o, "fail", CC_FAIL_UNKNOWN);
        g->pv.http_status = (int)jl_num(o, "status", 0);
        g->pv.code = (int)jl_num(o, "code", 0);
        if (g->pv.fail == CC_FAIL_CANCELLED) g->pv.state = VM_LOAD_NONE;
        jl_free(d);
        return true;
    }
    for (int w = 0; w < BGR_L_N; w++) {
        if (!g->ls[w].req || g->ls[w].req != ev->req) continue;
        g->ls[w].req = 0;
        bool more = g->ls[w].more;
        bool again = g->ls[w].reload;
        g->ls[w].reload = false;
        if (done) {
            list_done(b, w, more, d);
            if (again) bridge_gr_list_load(b, w, false);
            return true;
        }
        int fail = (int)jl_num(o, "fail", 0);
        if (more && fail != CC_FAIL_CANCELLED) g->ls[w].v.more_failed = true;
        if (!more && g->ls[w].v.state != VM_LOAD_READY) g->ls[w].v.state = fail == CC_FAIL_CANCELLED ? VM_LOAD_NONE : VM_LOAD_FAILED;
        jl_free(d);
        if (again && fail != CC_FAIL_CANCELLED) bridge_gr_list_load(b, w, false);
        return true;
    }
    for (int k = 0; k < g->nops; k++) {
        if (g->ops[k].req != ev->req) continue;
        bridge_gr_result r = { .op = g->ops[k].op, .req = ev->req, .status = BRIDGE_RES_OK };
        snprintf(r.key, sizeof r.key, "%s", g->ops[k].key);
        snprintf(r.room, sizeof r.room, "%s", g->ops[k].room);
        snprintf(r.name, sizeof r.name, "%s", g->ops[k].name);
        char tag[2] = { g->ops[k].name[0], 0 };
        memmove(&g->ops[k], &g->ops[k + 1], sizeof g->ops[0] * (size_t)(g->nops - k - 1));
        g->nops--;
        if (done) {
            op_done(&r, o);
            if (r.op == BGR_OP_UNBAN) ban_remove(b, r.room, r.key);
            else refresh_lists(b, r.op, r.room, tag);
        } else {
            fill_fail(&r, o);
            if (r.fail == CC_FAIL_CANCELLED) r.status = BRIDGE_RES_CANCELLED;
            else if (r.op == BGR_OP_UNBAN && (r.http_status == 404 || r.fail == CC_FAIL_NOT_FOUND)) {
                r.status = BRIDGE_RES_OK;   /* 不在封禁名单（别处已解除 / 已到期）：目的已达成，按已解除 */
                ban_remove(b, r.room, r.key);
            } else {
                r.status = BRIDGE_RES_FAILED;
                r.uncertain = br_fail_uncertain(r.fail, r.http_status);
                /* 不确定，或邀请 / 申请已过期 / 已处理（核心已重拉邀请列表）：重取受影响的表 */
                if (r.uncertain || r.op == BGR_OP_REVIEW || r.op == BGR_OP_LINK_RESET || r.op == BGR_OP_LINK_DELETE) refresh_lists(b, r.op, r.room, tag);
            }
        }
        if (r.op == BGR_OP_REVIEW) r.name[0] = 0;   /* 内部标记（a / j），不是名字 */
        if (r.key[0] == '\x01') {   /* 内部前缀的 key（\x01xx:）：只留对象本身 */
            const char *c = strchr(r.key, ':');
            if (c) memmove(r.key, c + 1, strlen(c + 1) + 1);
            else r.key[0] = 0;
        }
        push_result(g, &r);
        jl_free(d);
        return true;
    }
    jl_free(d);
    return false;
}

bool bridge_gr_notice(const bridge_gr_result *r, char *out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    if (!r || r->status == BRIDGE_RES_CANCELLED) return false;
    const char *nm = r->name[0] ? r->name : "";
    if (r->status == BRIDGE_RES_OK) {
        switch (r->op) {
        case BGR_OP_CREATE: snprintf(out, cap, "%s", r->partial ? TR(v4GrpCreatedPartial) : TR(v4GrpCreated)); break;
        case BGR_OP_UPDATE:
        case BGR_OP_RULE_SAVE:
        case BGR_OP_SETTINGS:
        case BGR_OP_MUTE_ALL:
        case BGR_OP_ANN_DELETE:
        case BGR_OP_RULE_DELETE: snprintf(out, cap, "%s", TR(v4GrpSaved)); break;   /* 删除公告 / 群规缺专用文案（已登记） */
        case BGR_OP_AVATAR: snprintf(out, cap, "%s", TR(groupAvatarChanged)); break;
        case BGR_OP_ANNOUNCE: snprintf(out, cap, "%s", TR(v4GrpAnnPublished)); break;
        case BGR_OP_BAN: ui_trf(out, cap, I18N_groupBannedToast, (ui_arg[]){ UI_ARG_STR("name", nm) }, 1); break;
        case BGR_OP_UNBAN: ui_trf(out, cap, I18N_groupBansUnbanToast, (ui_arg[]){ UI_ARG_STR("name", nm) }, 1); break;
        case BGR_OP_MUTE: ui_trf(out, cap, I18N_v4GrpMutedToast, (ui_arg[]){ UI_ARG_STR("name", nm) }, 1); break;
        case BGR_OP_TRANSFER:
        case BGR_OP_ADMIN:
        case BGR_OP_UNADMIN:
        case BGR_OP_REMOVE:
        case BGR_OP_UNMUTE:
        case BGR_OP_REVIEW: snprintf(out, cap, "%s", TR(v4GrpDone)); break;
        case BGR_OP_ADD:
            ui_trf(out, cap, I18N_v4GrpAdded, (ui_arg[]){ UI_ARG_INT("count", r->count) }, 1);
            if (r->readded_count > 0) {
                char extra[160];
                ui_trf(extra, sizeof extra, I18N_v4GrpAddReadded, (ui_arg[]){ UI_ARG_INT("count", r->readded_count) }, 1);
                size_t l = strlen(out);
                if (l < cap) snprintf(out + l, cap - l, " · %s", extra);
            }
            if (r->partial) {
                size_t l = strlen(out);
                if (l < cap) snprintf(out + l, cap - l, " · %s", TR(groupdirInviteSkipUnknown));
            }
            break;
        case BGR_OP_INVITE:
            if (r->pending_review) snprintf(out, cap, "%s", TR(groupdirInvitePendingApproval));
            else ui_trf(out, cap, I18N_groupdirInviteSent, (ui_arg[]){ UI_ARG_INT("count", r->count) }, 1);
            if (r->partial) {
                size_t l = strlen(out);
                snprintf(out + l, cap - l, " · %s", TR(groupdirInviteSkipUnknown));
            }
            break;
        case BGR_OP_INV_ACCEPT: snprintf(out, cap, "%s", TR(groupdirJoinDone)); break;
        case BGR_OP_INV_DECLINE: snprintf(out, cap, "%s", TR(groupdirInviteDeclined)); break;
        case BGR_OP_JOIN_APPLY: snprintf(out, cap, "%s", TR(v4GrpApplied)); break;
        case BGR_OP_JOIN: snprintf(out, cap, "%s", TR(v4GrpJoined)); break;
        case BGR_OP_LINK_JOIN: snprintf(out, cap, "%s", r->pending_review ? TR(v4GrpJoinPending) : TR(v4GrpJoined)); break;
        case BGR_OP_LINK_CREATE: snprintf(out, cap, "%s", TR(v4GrpLinkCreated)); break;
        case BGR_OP_LINK_RESET: snprintf(out, cap, "%s", TR(v4GrpResetDone)); break;
        case BGR_OP_LINK_DELETE: snprintf(out, cap, "%s", TR(v4GrpDeleted)); break;
        default: return false;   /* 退群、解散：由“已不在群里”统一提示 */
        }
        return true;
    }
    const char *t;
    if (r->op == BGR_OP_CREATE && r->uncertain) t = TR(groupCreateUncertain);
    else if (r->uncertain) t = TR(groupFailureUncertain);
    else if (r->fail == CC_FAIL_UNAUTHORIZED) t = TR(groupFailureSignedOut);
    else if (r->http_status == 429 || r->code == 42901) t = TR(groupFailureRateLimited);
    else if (r->code == 40903) t = TR(v4GrpErrAlreadyMember);
    else if (r->code == 40304) t = TR(v4GrpErrBanned);
    else if (r->code == 41001) t = TR(v4GrpErrExpired);
    else if (r->code == 41002) t = TR(v4GrpErrFull);
    else if (r->code == 41003) t = TR(v4GrpErrRevoked);
    else if (r->code == 41004) t = TR(v4GrpErrDissolved);
    else if (r->fail == CC_FAIL_FORBIDDEN && !r->http_status) t = r->op == BGR_OP_LEAVE ? TR(v4GrpOwnerLeaveBody) : TR(groupFailureBlockedLocally);
    else if (r->fail == CC_FAIL_SERVER) t = TR(groupFailureServer);
    else if (r->server_message[0] && r->http_status >= 400 && r->http_status < 500) {   /* 服务端给了原因：照原话 */
        ui_trf(out, cap, I18N_contactsErrorRejectedWithReason, (ui_arg[]){ UI_ARG_STR("reason", r->server_message) }, 1);
        return true;
    } else if (r->http_status == 403 || r->fail == CC_FAIL_FORBIDDEN) t = TR(groupFailureRejectedPermission);
    else if (r->http_status == 404 || r->fail == CC_FAIL_NOT_FOUND) t = TR(groupFailureRejectedNotFound);
    else if (r->http_status == 409) t = TR(groupFailureRejectedStateChanged);
    else if (r->http_status == 400 || r->http_status == 422) t = TR(groupFailureRejectedInvalidInput);
    else if (r->http_status >= 400 && r->http_status < 500) t = TR(groupFailureRejected);
    else if (r->op == BGR_OP_AVATAR && r->stage[0]) t = TR(groupFailureNetwork);
    else t = TR(groupFailureUnexpected);
    snprintf(out, cap, "%s", t);
    return true;
}

/* ------------------------------------------------------------------ 生命周期 */
void br_groups_reset(bridge *b) {
    struct br_groups *g = b ? b->gr : NULL;
    if (!g) return;
    bury_my(b);
    bury_inv(b);
    for (int w = 0; w < BGR_L_N; w++) list_clear(b, w);
    br_bury(b, GV_DOC, g->pv_doc);
    memset(g, 0, sizeof *g);
}
void br_groups_free(bridge *b) {
    br_groups_reset(b);
    if (b) {
        free(b->gr);
        b->gr = NULL;
    }
}

/* ------------------------------------------------------------------ 群成员显示名（后台开关 group_member_profile_admin_only） */
struct br_names { char **s; int n, cap; };
void br_names_free(bridge *b) {
    if (!b || !b->names) return;
    for (int i = 0; i < b->names->n; i++) free(b->names->s[i]);
    free(b->names->s);
    free(b->names);
    b->names = NULL;
}
/* 占位串入池（同一文本只存一份，到换账号或销毁前有效）；内存不够返回 NULL */
static const char *names_intern(const bridge *cb, const char *t) {
    bridge *b = (bridge *)cb;   /* 池是 bridge 的缓存，读路径上也可能新增 */
    if (!b->names && !(b->names = calloc(1, sizeof *b->names))) return NULL;
    struct br_names *p = b->names;
    for (int i = 0; i < p->n; i++)
        if (!strcmp(p->s[i], t)) return p->s[i];
    if (p->n == p->cap) {
        int nc = p->cap ? p->cap * 2 : 32;
        char **ns = realloc(p->s, sizeof(char *) * (size_t)nc);
        if (!ns) return NULL;
        p->s = ns;
        p->cap = nc;
    }
    size_t l = strlen(t) + 1;
    char *c = malloc(l);
    if (!c) return NULL;
    memcpy(c, t, l);
    return p->s[p->n++] = c;
}
void br_pao_refresh(bridge *b) {
    if (!b) return;
    b->pao_dirty = false;
    const bridge_group_ops *o = b->src.groups;
    int v = o && o->profile_admin_only ? o->profile_admin_only(b->src.core) : 0;
    v = v == 1;
    if (v != b->pao) {   /* 名字是转换时定的：会话列表、时间线、资料、置顶都重建 */
        b->pao = v;
        b->stale_text = true;
        b->prof_dirty = true;
        b->pins_dirty = true;
    }
}
bool bridge_member_profile_admin_only(const bridge *b) { return b && b->pao == 1; }
static bool is_mgr(int role) { return role == BRIDGE_ROLE_OWNER || role == BRIDGE_ROLE_ADMIN; }
static int viewer_role(const bridge *b, const char *room_id) {
    const bridge_group_ops *o = b->src.groups;
    cc_group_policy p;
    memset(&p, 0, sizeof p);
    if (o && o->policy_get && o->policy_get(b->src.core, room_id, &p) == 0 && p.role != BRIDGE_ROLE_UNKNOWN) return p.role;
    if (!strcmp(b->room, room_id) && b->prof.state == VM_LOAD_READY) return b->prof.my_role;
    return BRIDGE_ROLE_UNKNOWN;
}
static const char *placeholder(const bridge *b, const char *user_id) {
    if (!br_nz(user_id)) return "";
    size_t l = strlen(user_id);
    char tail[16], t[128];
    snprintf(tail, sizeof tail, "%s", user_id + (l > 8 ? l - 8 : 0));   /* 同 iOS：ID 后 8 位 */
    ui_trf(t, sizeof t, I18N_groupreqUnknownUser, (ui_arg[]){ UI_ARG_STR("id", tail) }, 1);
    const char *r = names_intern(b, t);
    return r ? r : "";
}
static bool nonblank(const char *s) {
    for (; s && *s; s++)
        if (*s != ' ' && *s != '\t' && *s != '\n' && *s != '\r') return true;
    return false;
}
const char *br_member_name(const bridge *b, const char *room_id, int is_group, const char *user_id, const char *nickname,
                           const char *username, int target_role) {
    const char *nick = nonblank(nickname) ? nickname : NULL;
    const char *raw = nick ? nick : nonblank(username) ? username : NULL;
    if (!b) return raw ? raw : "";
    if (br_nz(user_id)) {   /* 好友备注是自己设的，任何会话里都优先显示（v3 V23-31） */
        const vm_user *f = bridge_friend_find(b, user_id);
        if (f && nonblank(f->remark)) return f->remark;
        /* 群成员备注（成员列表的 friend_remark，非好友也可能有）：当前会话的成员表里查 */
        if (br_nz(room_id) && b->room[0] && !strcmp(b->room, room_id) && b->prof.state == VM_LOAD_READY)
            for (int i = 0; i < b->prof.nmembers; i++)
                if (br_same_str(b->prof.members[i].id, user_id)) {
                    if (nonblank(b->prof.members[i].remark)) return b->prof.members[i].remark;
                    break;
                }
    }
    if (b->pao != 1 || !br_nz(room_id) || !br_nz(user_id)) return raw ? raw : placeholder(b, user_id);
    if (is_group < 0) {   /* 调用方不知道：查会话列表（重建会话列表的过程中不能这样查） */
        const vm_chat *c = bridge_find_chat(b, room_id);
        is_group = c && c->type == VM_ROOM_GROUP;
    }
    const char *self = bridge_self_id(b);
    if (!is_group || (self && !strcmp(self, user_id)) || bridge_friend_find(b, user_id))
        return raw ? raw : placeholder(b, user_id);
    if (target_role == BRIDGE_ROLE_UNKNOWN && !strcmp(b->room, room_id))   /* 当前会话：从成员表补对方角色 */
        for (int i = 0; i < b->prof.nmembers; i++)
            if (br_same_str(b->prof.members[i].id, user_id)) {
                target_role = b->prof.members[i].role;
                break;
            }
    if (is_mgr(target_role) || is_mgr(viewer_role(b, room_id))) return raw ? raw : placeholder(b, user_id);
    return nick ? nick : placeholder(b, user_id);   /* 受限：不回落用户名（可能是手机号） */
}
const char *bridge_member_display_name(const bridge *b, const char *room_id, const char *user_id, const char *nickname,
                                       const char *username, int target_role) {
    return br_member_name(b, room_id, -1, user_id, nickname, username, target_role);
}
const char *bridge_display_name(const bridge *b, const char *room_id, const char *user_id, const char *nickname, const char *username) {
    return br_member_name(b, room_id, -1, user_id, nickname, username, BRIDGE_ROLE_UNKNOWN);
}
