/* 假核心：群管理（022 T041）。只有夹具根上有 "groups" 时启用（bridge_source.groups 非 NULL）。
 *
 * 群本身就是夹具里 room_type 为 group 的会话（角色 ui.role、群主 ui.owner_id、成员 entry.members）；“我的群”取没删除、
 * 本人还在里面的群会话。夹具 "groups"：
 *   {"invitations":[{"id","room_id","room_name","inviter_id","inviter_name","message","invited_at","expires_at"}],
 *    "rooms":[{"room_id","settings":{各开关},"rules":[{"id","title","content","is_active"}],
 *              "bans":[{"user_id","username","nickname","reason","banned_by_nickname","banned_at","expires_at"（null / 缺省 = 永久）}],
 *              "logs":[{"id","operator_id","target_user_id","operation_type","created_at"}],"mutes":[{"user_id","hours","muted_at"}],
 *              "approvals":[{"id","invitee_id","invitee_nickname","inviter_id","inviter_nickname","message","status"}],
 *              "join_requests":[{"id","applicant_id","message","status"}],
 *              "links":[{"id","code","expires_at","max_uses","used_count","require_review","status"}]}],
 *    "external":[{"code","room_id","name","member_count","state"}]}   （不在群里的邀请码：state 为预览状态）
 * 命令在 op_delay 秒后完成，推 DONE / FAILED 与缓存变化事件（CC_EV_MY_GROUPS、CC_EV_GROUP_INVITATIONS、CC_EV_GROUP_INFO、
 * CC_EV_GROUP_REMOVED），合同同真实核心（chatly_core.h T041）。建群、接受邀请、经链接加入时往会话列表里加一个群会话。 */
#include "fake_core_internal.h"

#define FG_ROOMS 16
#define FG_ITEMS 24
#define FG_LOGS 64
#define FG_OPS 32
#define FG_BANS_MAX 128

typedef struct { char id[48], title[220], content[400]; bool active; int order; } fg_rule;
typedef struct { char id[48], op[64], target[64], type[48], at[32]; } fg_log;
typedef struct { char uid[64], at[32]; int hours; } fg_mute;
typedef struct { char uid[64], username[64], nickname[96], reason[220], by[96], at[32], exp[32]; } fg_ban;   /* exp 空 = 永久 */
typedef struct { char id[48], who[64], who_name[96], by[64], by_name[96], msg[220]; int status; } fg_req;   /* status 0 待审 1 通过 2 拒绝 */
typedef struct { char id[48], code[32], expires[32]; int max_uses, used; bool review; char status[16]; } fg_link;
typedef struct {
    char room[64];
    bool set[8];              /* 同 cc_group_settings_in 的顺序 */
    bool gmute;
    fg_rule rules[FG_ITEMS];
    int nrules, rule_seq;
    fg_log logs[FG_LOGS];
    int nlogs;
    fg_mute mutes[FG_ITEMS];
    int nmutes;
    fg_ban bans[FG_BANS_MAX];
    int nbans;
    fg_req appr[FG_ITEMS], jr[FG_ITEMS];
    int nappr, njr;
    fg_link links[FG_ITEMS];
    int nlinks, link_seq;
} fg_room;
typedef struct { char id[48], room[64], room_name[96], inviter[64], inviter_name[96], msg[220], at[32], exp[32]; } fg_inv;
typedef struct { char code[32], room[64], name[96], state[24]; int members; } fg_ext;
typedef struct { cc_req req; int kind; char room[64], a[257], b[1200]; int n; bool flag; char ids[8][64]; int nids; double at; } fg_op;

struct fk_groups {
    fg_room rooms[FG_ROOMS];
    int nrooms;
    fg_inv inv[FG_ITEMS];
    int ninv;
    fg_ext ext[FG_ITEMS];
    int next;
    bool my_loaded, inv_loaded, trunc_my, trunc_inv;
    int profile_admin_only;   /* 夹具 "profile_admin_only"（后台开关）：1 开、0 关、-1 不知道 */
    int seq;
    fg_op ops[FG_OPS];
    int nops;
    int fail_n, fail_kind, fail_status, fail_code, fail_loads;
    int bans_page;            /* 封禁名单每页上限（0 按请求） */
    char fail_msg[128];
    int calls[FG_KINDS];
};

static struct fk_groups *G(void *core) { return ((fake_core *)core)->gr; }
static void copy(char *dst, size_t cap, const char *s) { snprintf(dst, cap, "%s", s ? s : ""); }
static const char *const SET_KEYS[8] = { "join_approval_required", "member_can_invite", "invite_requires_approval",
                                         "member_can_pin_messages", "member_can_create_polls", "member_can_contact_admins",
                                         "member_can_add_friends", "require_admin_to_add_friends" };

static fg_room *room_of(struct fk_groups *g, const char *room, bool create) {
    for (int i = 0; room && i < g->nrooms; i++)
        if (!strcmp(g->rooms[i].room, room)) return &g->rooms[i];
    if (!create || !room || g->nrooms >= FG_ROOMS) return NULL;
    fg_room *r = &g->rooms[g->nrooms++];
    memset(r, 0, sizeof *r);
    copy(r->room, sizeof r->room, room);
    r->set[1] = true;   /* 服务端默认：成员可邀请 */
    r->set[3] = true;   /* 成员可置顶 */
    r->set[4] = true;   /* 成员可发起投票 */
    return r;
}
static void req_from(fg_req *q, const jl_val *o, bool appr) {
    memset(q, 0, sizeof *q);
    copy(q->id, sizeof q->id, jl_str(o, "id"));
    copy(q->who, sizeof q->who, jl_str(o, appr ? "invitee_id" : "applicant_id"));
    copy(q->who_name, sizeof q->who_name, jl_str(o, "invitee_nickname"));
    copy(q->by, sizeof q->by, jl_str(o, "inviter_id"));
    copy(q->by_name, sizeof q->by_name, jl_str(o, "inviter_nickname"));
    copy(q->msg, sizeof q->msg, jl_str(o, "message"));
    const jl_val *sv = jl_get(o, "status");   /* 入群申请是数字（0 / 1 / 2），邀请审核是字符串 */
    if (sv && sv->type == JL_NUM) { q->status = (int)sv->num; return; }
    const char *s = jl_str(o, "status");
    q->status = !s || !strcmp(s, "pending") ? 0 : !strcmp(s, "approved") ? 1 : 2;
}

void fki_groups_parse(fake_core *fk, const jl_val *root) {
    const jl_val *gr = jl_get(root, "groups");
    if (!gr || gr->type != JL_OBJ) return;
    struct fk_groups *g = calloc(1, sizeof *g);
    if (!g) return;
    fk->gr = g;
    const jl_val *pao = jl_get(gr, "profile_admin_only");
    g->profile_admin_only = pao && pao->type == JL_BOOL ? (pao->b ? 1 : 0) : pao && pao->type == JL_NULL ? -1 : 0;
    const jl_val *inv = jl_get(gr, "invitations");
    for (size_t i = 0; i < jl_count(inv) && g->ninv < FG_ITEMS; i++) {
        const jl_val *o = jl_at(inv, i);
        fg_inv *x = &g->inv[g->ninv++];
        copy(x->id, sizeof x->id, jl_str(o, "id"));
        copy(x->room, sizeof x->room, jl_str(o, "room_id"));
        copy(x->room_name, sizeof x->room_name, jl_str(o, "room_name"));
        copy(x->inviter, sizeof x->inviter, jl_str(o, "inviter_id"));
        copy(x->inviter_name, sizeof x->inviter_name, jl_str(o, "inviter_name"));
        copy(x->msg, sizeof x->msg, jl_str(o, "message"));
        copy(x->at, sizeof x->at, jl_str(o, "invited_at") ? jl_str(o, "invited_at") : "2026-11-18T09:00:00Z");
        copy(x->exp, sizeof x->exp, jl_str(o, "expires_at") ? jl_str(o, "expires_at") : "2026-11-25T09:00:00Z");
    }
    const jl_val *ext = jl_get(gr, "external");
    for (size_t i = 0; i < jl_count(ext) && g->next < FG_ITEMS; i++) {
        const jl_val *o = jl_at(ext, i);
        fg_ext *x = &g->ext[g->next++];
        copy(x->code, sizeof x->code, jl_str(o, "code"));
        copy(x->room, sizeof x->room, jl_str(o, "room_id"));
        copy(x->name, sizeof x->name, jl_str(o, "name"));
        copy(x->state, sizeof x->state, jl_str(o, "state") ? jl_str(o, "state") : "joinable");
        x->members = (int)jl_num(o, "member_count", 0);
    }
    const jl_val *rooms = jl_get(gr, "rooms");
    for (size_t i = 0; i < jl_count(rooms); i++) {
        const jl_val *o = jl_at(rooms, i);
        fg_room *r = room_of(g, jl_str(o, "room_id"), true);
        if (!r) break;
        const jl_val *s = jl_get(o, "settings");
        for (int k = 0; k < 8; k++) r->set[k] = jl_bool(s, SET_KEYS[k], r->set[k]);
        r->gmute = jl_bool(s, "global_mute_enabled", false);
        const jl_val *a = jl_get(o, "rules");
        for (size_t k = 0; k < jl_count(a) && r->nrules < FG_ITEMS; k++) {
            const jl_val *x = jl_at(a, k);
            fg_rule *u = &r->rules[r->nrules];
            copy(u->id, sizeof u->id, jl_str(x, "id"));
            copy(u->title, sizeof u->title, jl_str(x, "title"));
            copy(u->content, sizeof u->content, jl_str(x, "content"));
            u->active = jl_bool(x, "is_active", true);
            u->order = r->nrules++;
        }
        a = jl_get(o, "logs");
        for (size_t k = 0; k < jl_count(a) && r->nlogs < FG_LOGS; k++) {
            const jl_val *x = jl_at(a, k);
            fg_log *u = &r->logs[r->nlogs++];
            copy(u->id, sizeof u->id, jl_str(x, "id"));
            copy(u->op, sizeof u->op, jl_str(x, "operator_id"));
            copy(u->target, sizeof u->target, jl_str(x, "target_user_id"));
            copy(u->type, sizeof u->type, jl_str(x, "operation_type"));
            copy(u->at, sizeof u->at, jl_str(x, "created_at"));
        }
        a = jl_get(o, "mutes");
        for (size_t k = 0; k < jl_count(a) && r->nmutes < FG_ITEMS; k++) {
            const jl_val *x = jl_at(a, k);
            fg_mute *u = &r->mutes[r->nmutes++];
            copy(u->uid, sizeof u->uid, jl_str(x, "user_id"));
            copy(u->at, sizeof u->at, jl_str(x, "muted_at") ? jl_str(x, "muted_at") : "2026-11-18T09:00:00Z");
            u->hours = (int)jl_num(x, "hours", 0);
        }
        a = jl_get(o, "bans");
        for (size_t k = 0; k < jl_count(a) && r->nbans < FG_BANS_MAX; k++) {
            const jl_val *x = jl_at(a, k);
            fg_ban *u = &r->bans[r->nbans++];
            copy(u->uid, sizeof u->uid, jl_str(x, "user_id"));
            copy(u->username, sizeof u->username, jl_str(x, "username"));
            copy(u->nickname, sizeof u->nickname, jl_str(x, "nickname"));
            copy(u->reason, sizeof u->reason, jl_str(x, "reason"));
            copy(u->by, sizeof u->by, jl_str(x, "banned_by_nickname"));
            copy(u->at, sizeof u->at, jl_str(x, "banned_at") ? jl_str(x, "banned_at") : "2026-11-18T09:00:00Z");
            copy(u->exp, sizeof u->exp, jl_str(x, "expires_at"));
        }
        a = jl_get(o, "approvals");
        for (size_t k = 0; k < jl_count(a) && r->nappr < FG_ITEMS; k++) req_from(&r->appr[r->nappr++], jl_at(a, k), true);
        a = jl_get(o, "join_requests");
        for (size_t k = 0; k < jl_count(a) && r->njr < FG_ITEMS; k++) req_from(&r->jr[r->njr++], jl_at(a, k), false);
        a = jl_get(o, "links");
        for (size_t k = 0; k < jl_count(a) && r->nlinks < FG_ITEMS; k++) {
            const jl_val *x = jl_at(a, k);
            fg_link *u = &r->links[r->nlinks++];
            copy(u->id, sizeof u->id, jl_str(x, "id"));
            copy(u->code, sizeof u->code, jl_str(x, "code"));
            copy(u->expires, sizeof u->expires, jl_str(x, "expires_at"));
            u->max_uses = (int)jl_num(x, "max_uses", 0);
            u->used = (int)jl_num(x, "used_count", 0);
            u->review = jl_bool(x, "require_review", false);
            copy(u->status, sizeof u->status, jl_str(x, "status") ? jl_str(x, "status") : "active");
        }
    }
}
void fki_groups_free(fake_core *fk) {
    free(fk->gr);
    fk->gr = NULL;
}

/* ------------------------------------------------------------------ 群会话 */
static fk_chat *group_chat(fake_core *fk, const char *room) {
    fk_chat *c = fki_find_chat(fk, room);
    return c && c->room_type == CC_ROOM_GROUP && !c->removed ? c : NULL;
}
static bool in_group(const fake_core *fk, const fk_chat *c) {
    (void)fk;
    return c && c->room_type == CC_ROOM_GROUP && !c->removed && c->role != BRIDGE_ROLE_NONE;
}
static int member_count(const fk_chat *c) { return jl_count(c->members) ? (int)jl_count(c->members) : c->ui.members; }
static const char *chat_name(const fk_chat *c) { return jl_str(c->node, "name") ? jl_str(c->node, "name") : c->room_id; }

/* 成员表（可改）：取当前 members 写成数组 JSON，按 fn 改一个人，再换回会话 */
typedef struct { char uid[64], username[64], nickname[96], remark[96], role[12]; } fg_mem;
static int members_read(const fk_chat *c, fg_mem *out, int cap) {
    int n = 0;
    for (size_t i = 0; i < jl_count(c->members) && n < cap; i++) {
        const jl_val *m = jl_at(c->members, i);
        if (!jl_str(m, "user_id")) continue;
        copy(out[n].uid, sizeof out[n].uid, jl_str(m, "user_id"));
        copy(out[n].username, sizeof out[n].username, jl_str(m, "username"));
        copy(out[n].nickname, sizeof out[n].nickname, jl_str(m, "nickname"));
        copy(out[n].remark, sizeof out[n].remark, jl_str(m, "friend_remark"));
        copy(out[n].role, sizeof out[n].role, jl_str(m, "role") ? jl_str(m, "role") : "member");
        n++;
    }
    return n;
}
static void members_write(fake_core *fk, fk_chat *c, const fg_mem *m, int n) {
    sb b = { 0 };
    fki_sb_put(&b, "[");
    for (int i = 0; i < n; i++) {
        bool any = false;
        fki_sb_put(&b, i ? ",{" : "{");
        fki_kv_str(&b, &any, "user_id", m[i].uid);
        if (m[i].username[0]) fki_kv_str(&b, &any, "username", m[i].username);
        if (m[i].nickname[0]) fki_kv_str(&b, &any, "nickname", m[i].nickname);
        if (m[i].remark[0]) fki_kv_str(&b, &any, "friend_remark", m[i].remark);
        fki_kv_str(&b, &any, "role", m[i].role);
        fki_sb_put(&b, "}");
    }
    fki_sb_put(&b, "]");
    fki_sb_putn(&b, "", 1);
    if (!b.oom) fki_chat_set_members(fk, c, b.p);
    free(b.p);
}
static void info_changed(fake_core *fk, fk_chat *c, bool members) {
    fki_push_event_ex(fk, 0, CC_EV_GROUP_INFO, members ? 1 : 0, c->room_id, "");
}

/* ------------------------------------------------------------------ 读接口 */
static int s_my_get(void *core, char *buf, size_t cap) {
    fake_core *fk = core;
    struct fk_groups *g = G(core);
    if (cap) buf[0] = 0;
    if (!g->my_loaded) return 0;
    sb b = { 0 };
    fki_sb_put(&b, g->trunc_my ? "{\"loaded_at_ms\":1,\"truncated\":true,\"items\":[" : "{\"loaded_at_ms\":1,\"truncated\":false,\"items\":[");
    int k = 0;
    for (int i = 0; i < fk->nchat; i++) {
        const fk_chat *c = &fk->chats[i];
        if (!in_group(fk, c)) continue;
        bool any = false;
        fki_sb_put(&b, k++ ? ",{" : "{");
        fki_kv_str(&b, &any, "room_id", c->room_id);
        fki_kv_str(&b, &any, "name", chat_name(c));
        if (jl_str(c->node, "description")) fki_kv_str(&b, &any, "description", jl_str(c->node, "description"));
        fki_kv_int(&b, &any, "member_count", member_count(c));
        fki_kv_bool(&b, &any, "is_favorited", c->pinned);
        fki_kv_int(&b, &any, "my_role", c->group_loaded ? c->role : BRIDGE_ROLE_UNKNOWN);
        fki_sb_put(&b, "}");
    }
    fki_sb_put(&b, "]}");
    return fki_copy_out(&b, buf, cap);
}
static int s_inv_get(void *core, char *buf, size_t cap) {
    struct fk_groups *g = G(core);
    if (cap) buf[0] = 0;
    if (!g->inv_loaded) return 0;
    sb b = { 0 };
    fki_sb_put(&b, g->trunc_inv ? "{\"truncated\":true,\"items\":[" : "{\"truncated\":false,\"items\":[");
    for (int i = 0; i < g->ninv; i++) {
        const fg_inv *x = &g->inv[i];
        bool any = false;
        fki_sb_put(&b, i ? ",{" : "{");
        fki_kv_str(&b, &any, "id", x->id);
        fki_kv_str(&b, &any, "room_id", x->room);
        fki_kv_str(&b, &any, "room_name", x->room_name);
        fki_kv_str(&b, &any, "inviter_id", x->inviter);
        fki_kv_str(&b, &any, "inviter_name", x->inviter_name);
        if (x->msg[0]) fki_kv_str(&b, &any, "message", x->msg);
        fki_kv_str(&b, &any, "status", "pending");
        fki_kv_str(&b, &any, "invited_at", x->at);
        fki_kv_str(&b, &any, "expires_at", x->exp);
        fki_sb_put(&b, "}");
    }
    fki_sb_put(&b, "]}");
    return fki_copy_out(&b, buf, cap);
}
static int s_inv_pending(void *core) {
    struct fk_groups *g = G(core);
    return g->inv_loaded ? g->ninv : -1;
}
/* 权限：同核心 cc_group_policy_get（iOS GroupPolicy） */
static int s_policy(void *core, const char *room, cc_group_policy *out) {
    fake_core *fk = core;
    memset(out, 0, sizeof *out);
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || c->room_type != CC_ROOM_GROUP) return CC_ERR_INVALID;
    if (!c->group_loaded) return 1;
    out->role = c->removed ? BRIDGE_ROLE_NONE : c->role;
    fg_room *r = room_of(G(core), room, false);
    out->settings_known = r != NULL;
    if (r) {
        out->join_approval_required = r->set[0];
        out->member_can_invite = r->set[1];
        out->invite_requires_approval = r->set[2];
        out->member_can_pin_messages = r->set[3];
        out->member_can_create_polls = r->set[4];
        out->member_can_contact_admins = r->set[5];
        out->member_can_add_friends = r->set[6];
        out->require_admin_to_add_friends = r->set[7];
        out->global_mute_enabled = r->gmute;
        for (int i = 0; fk->self_id && i < r->nmutes; i++)
            if (!strcmp(r->mutes[i].uid, fk->self_id)) out->my_muted = true;
    }
    bool mgr = out->role == BRIDGE_ROLE_OWNER || out->role == BRIDGE_ROLE_ADMIN;
    out->can_manage = mgr;
    out->can_invite = mgr || (out->settings_known && out->member_can_invite);
    out->can_pin = mgr || out->member_can_pin_messages;
    out->can_create_polls = mgr || out->member_can_create_polls;
    out->can_mention_all = out->can_edit_info = mgr;
    out->can_transfer = out->can_dissolve = out->role == BRIDGE_ROLE_OWNER;
    out->can_send = mgr || (!out->global_mute_enabled && !out->my_muted);
    return 0;
}
/* 能否置顶：同核心 cc_message_pin_allowed（私聊 1；群未加载或普通成员没取到设置 -1） */
int fki_s_pin_allowed(void *core, const char *room) {
    fk_chat *c = fki_find_chat(core, room);
    if (!c) return 0;
    if (c->room_type != CC_ROOM_GROUP) return 1;
    if (!G(core)) return c->group_loaded ? (c->role == BRIDGE_ROLE_OWNER || c->role == BRIDGE_ROLE_ADMIN ? 1 : -1) : -1;   /* 夹具没有 groups 根：设置没取到 */
    cc_group_policy p;
    int rc = s_policy(core, room, &p);
    if (rc == 1) return -1;
    if (rc != 0) return 0;
    if (p.can_manage) return 1;
    return p.settings_known ? (p.can_pin ? 1 : 0) : -1;
}
/* 成员操作位：同核心 cc_gp_member_actions */
static unsigned s_actions(void *core, const char *room, const char *uid) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || !uid || !c->group_loaded) return 0;
    int mine = c->removed ? BRIDGE_ROLE_NONE : c->role, target = fki_s_group_member_role(core, room, uid);
    bool self = fk->self_id && !strcmp(fk->self_id, uid);
    /* 同核心（bb0fa1cae）：目标角色未知按普通成员；本人、群主、不在成员表（NONE）没有操作 */
    if (self || target == BRIDGE_ROLE_OWNER || target == BRIDGE_ROLE_NONE) return 0;
    if (mine == BRIDGE_ROLE_OWNER) {
        unsigned a = CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_TRANSFER;
        return target == BRIDGE_ROLE_ADMIN ? a | CC_GROUP_ACT_REVOKE_ADMIN
                                           : a | CC_GROUP_ACT_APPOINT_ADMIN | CC_GROUP_ACT_MUTE | CC_GROUP_ACT_BAN;
    }
    if (mine == BRIDGE_ROLE_ADMIN && (target == BRIDGE_ROLE_MEMBER || target == BRIDGE_ROLE_UNKNOWN))
        return CC_GROUP_ACT_REMOVE | CC_GROUP_ACT_MUTE | CC_GROUP_ACT_BAN;
    return 0;
}

/* ------------------------------------------------------------------ 命令（op_delay 后完成） */
static cc_req queue(void *core, int kind, const char *room, const char *a, const char *b2, int n, bool flag) {
    fake_core *fk = core;
    struct fk_groups *g = fk->gr;
    if (g->nops >= FG_OPS) return 0;
    g->calls[kind]++;
    cc_req req = ++fk->next_req;
    memset(&g->ops[g->nops], 0, sizeof g->ops[0]);
    g->ops[g->nops].req = req;
    g->ops[g->nops].kind = kind;
    copy(g->ops[g->nops].room, sizeof g->ops[0].room, room);
    copy(g->ops[g->nops].a, sizeof g->ops[0].a, a);
    copy(g->ops[g->nops].b, sizeof g->ops[0].b, b2);
    g->ops[g->nops].n = n;
    g->ops[g->nops].flag = flag;
    g->ops[g->nops].at = fk->now + fk->op_delay;
    return g->ops[g->nops++].req;
}
static void put_ids(struct fk_groups *g, const char *const *ids, size_t n) {
    int k = g->nops - 1;
    for (size_t i = 0; i < n && i < 8; i++) copy(g->ops[k].ids[i], sizeof g->ops[k].ids[0], ids[i]);
    g->ops[k].nids = n < 8 ? (int)n : 8;
}
static int chars(const char *s) { return bridge_group_text_chars(s); }
static bool blank(const char *s) {
    if (!s) return true;
    int a, e;
    bridge_utf8_trim(s, (int)strlen(s), &a, &e);
    return e <= a;
}
static bool ids_ok(const char *const *ids, size_t n) {
    if (!ids || n < 1 || n > 199) return false;
    for (size_t i = 0; i < n; i++)
        if (!ids[i] || !ids[i][0]) return false;
    return true;
}
static cc_req s_my_load(void *core) { return queue(core, FG_MY, NULL, NULL, NULL, 0, false); }
static cc_req s_inv_load(void *core) { return queue(core, FG_INV, NULL, NULL, NULL, 0, false); }
static cc_req s_create(void *core, const cc_group_create_in *in) {
    /* 同核心：名称 1–64、简介 ≤255、成员 1–199 */
    if (!in || chars(in->name) < 1 || chars(in->name) > 64 || chars(in->description) > 255 || !ids_ok(in->member_ids, in->member_count)) return 0;
    cc_req r = queue(core, FG_CREATE, NULL, in->name, in->avatar_path, 0, false);
    if (r) put_ids(G(core), in->member_ids, in->member_count);
    return r;
}
static cc_req s_update(void *core, const char *room, const char *name, const char *desc) {
    if (!room || (!name && !desc) || (name && (chars(name) < 1 || chars(name) > 64)) || chars(desc) > 255) return 0;
    return queue(core, FG_UPDATE, room, name ? name : "\x01", desc ? desc : "\x01", 0, false);
}
static cc_req s_avatar(void *core, const char *room, const char *path) { return room && path ? queue(core, FG_AVATAR, room, path, NULL, 0, false) : 0; }
static cc_req s_ann(void *core, const char *room, const char *text) {
    if (!room || (text && (blank(text) || chars(text) > 500))) return 0;
    return queue(core, FG_ANN, room, text, NULL, 0, text != NULL);
}
static cc_req s_rules(void *core, const char *room) { return room ? queue(core, FG_RULES, room, NULL, NULL, 0, false) : 0; }
static cc_req s_rule_save(void *core, const char *room, const char *id, const char *title, const char *content, int order, int active) {
    (void)order;
    if (!room || (!id && (!title || !content)) || (title && (chars(title) < 1 || chars(title) > 200)) || (content && blank(content))) return 0;
    /* b = 标题 \x1f 正文（没有正文时不带分隔符，表示不改） */
    char tc[1200];
    if (content) snprintf(tc, sizeof tc, "%s\x1f%s", title ? title : "", content);
    else snprintf(tc, sizeof tc, "%s", title ? title : "");
    return queue(core, FG_RULE_SAVE, room, id, tc, active, id != NULL);
}
static cc_req s_rule_del(void *core, const char *room, const char *id) { return room && id ? queue(core, FG_RULE_DEL, room, id, NULL, 0, false) : 0; }
static cc_req s_settings(void *core, const char *room, const cc_group_settings_in *in) {
    if (!room || !in) return 0;
    const int v[8] = { in->join_approval_required, in->member_can_invite, in->invite_requires_approval, in->member_can_pin_messages,
                       in->member_can_create_polls, in->member_can_contact_admins, in->member_can_add_friends,
                       in->require_admin_to_add_friends };
    char enc[9];
    bool any = false;
    for (int i = 0; i < 8; i++) {
        enc[i] = (char)(v[i] < 0 ? '-' : v[i] ? '1' : '0');
        any |= v[i] >= 0;
    }
    enc[8] = 0;
    return any ? queue(core, FG_SETTINGS, room, enc, NULL, 0, false) : 0;
}
static cc_req s_gmute(void *core, const char *room, bool on, int minutes) {
    if (!room || minutes < 0 || minutes > 525600) return 0;
    return queue(core, FG_GMUTE, room, NULL, NULL, minutes, on);
}
static cc_req s_logs(void *core, const char *room, const char *cursor, int limit) {
    if (!room || limit < 0) return 0;
    return queue(core, FG_LOGS, room, cursor, NULL, limit <= 0 ? 20 : limit > 100 ? 100 : limit, false);
}
static cc_req s_transfer(void *core, const char *room, const char *uid) { return room && uid ? queue(core, FG_TRANSFER, room, uid, NULL, 0, false) : 0; }
static cc_req s_leave(void *core, const char *room) { return room ? queue(core, FG_LEAVE, room, NULL, NULL, 0, false) : 0; }
static cc_req s_dissolve(void *core, const char *room) { return room ? queue(core, FG_DISSOLVE, room, NULL, NULL, 0, false) : 0; }
static cc_req s_admin(void *core, const char *room, const char *uid, bool admin) { return room && uid ? queue(core, FG_ADMIN, room, uid, NULL, 0, admin) : 0; }
static cc_req s_remove(void *core, const char *room, const char *uid) { return room && uid ? queue(core, FG_REMOVE, room, uid, NULL, 0, false) : 0; }
static cc_req s_ban(void *core, const char *room, const char *uid, const char *reason, int days) {
    (void)reason;
    if (!room || !uid || days < 0) return 0;
    return queue(core, FG_BAN, room, uid, NULL, days, false);
}
static cc_req s_unban(void *core, const char *room, const char *uid) { return room && uid ? queue(core, FG_UNBAN, room, uid, NULL, 0, false) : 0; }
static cc_req s_bans(void *core, const char *room, const char *cursor, int limit) {
    if (!room || limit < 0) return 0;
    return queue(core, FG_BANS, room, cursor, NULL, limit <= 0 ? 50 : limit > 100 ? 100 : limit, false);
}
static cc_req s_mute(void *core, const char *room, const char *uid, int hours) {
    if (!room || !uid || (hours != CC_GROUP_UNMUTE && (hours < 0 || hours > 87600))) return 0;
    return queue(core, FG_MUTE, room, uid, NULL, hours, false);
}
static cc_req s_mutes(void *core, const char *room) { return room ? queue(core, FG_MUTES, room, NULL, NULL, 0, false) : 0; }
static cc_req s_add(void *core, const char *room, const char *const *ids, size_t n) {
    if (!room || !ids_ok(ids, n)) return 0;
    cc_req r = queue(core, FG_ADD, room, NULL, NULL, 0, false);
    if (r) put_ids(G(core), ids, n);
    return r;
}
static cc_req s_invite(void *core, const char *room, const char *const *ids, size_t n, const char *msg) {
    if (!room || !ids_ok(ids, n) || chars(msg) > 200) return 0;
    cc_req r = queue(core, FG_INVITE, room, NULL, msg, 0, false);
    if (r) put_ids(G(core), ids, n);
    return r;
}
static cc_req s_approvals(void *core, const char *room, const char *status) { return room ? queue(core, FG_APPROVALS, room, status, NULL, 0, false) : 0; }
static cc_req s_appr_review(void *core, const char *room, const char *id, bool ok, const char *why) {
    if (!room || !id || chars(why) > 200) return 0;
    return queue(core, FG_APPR_REVIEW, room, id, why, 0, ok);
}
static cc_req s_inv_respond(void *core, const char *id, const char *room, bool ok) { return id ? queue(core, FG_INV_RESPOND, room, id, NULL, 0, ok) : 0; }
static cc_req s_jr(void *core, const char *room) { return room ? queue(core, FG_JR, room, NULL, NULL, 0, false) : 0; }
static cc_req s_jr_review(void *core, const char *room, const char *id, bool ok, const char *why) {
    if (!room || !id || chars(why) > 200) return 0;
    return queue(core, FG_JR_REVIEW, room, id, why, 0, ok);
}
static cc_req s_apply(void *core, const char *room, const char *msg) {
    if (!room || chars(msg) > 200) return 0;
    return queue(core, FG_APPLY, room, NULL, msg, 0, false);
}
static cc_req s_join(void *core, const char *room) { return room ? queue(core, FG_JOIN, room, NULL, NULL, 0, false) : 0; }
static cc_req s_links(void *core, const char *room) { return room ? queue(core, FG_LINKS, room, NULL, NULL, 0, false) : 0; }
static cc_req s_link_create(void *core, const char *room, int64_t exp, int max_uses, bool review) {
    if (!room || (exp != 0 && (exp < 60 || exp > 31536000)) || max_uses < 0 || max_uses > 100000) return 0;
    char e[24];
    snprintf(e, sizeof e, "%lld", (long long)exp);
    return queue(core, FG_LINK_CREATE, room, e, NULL, max_uses, review);
}
static cc_req s_link_reset(void *core, const char *room, const char *id) { return room && id ? queue(core, FG_LINK_RESET, room, id, NULL, 0, false) : 0; }
static cc_req s_link_delete(void *core, const char *room, const char *id) { return room && id ? queue(core, FG_LINK_DELETE, room, id, NULL, 0, false) : 0; }
static cc_req s_preview(void *core, const char *text) {
    char code[32];
    if (!text || cc_group_invite_code_parse(text, code, sizeof code) <= 0) return 0;
    return queue(core, FG_PREVIEW, NULL, code, NULL, 0, false);
}
static cc_req s_link_join(void *core, const char *text) {
    char code[32];
    if (!text || cc_group_invite_code_parse(text, code, sizeof code) <= 0) return 0;
    return queue(core, FG_LINK_JOIN, NULL, code, NULL, 0, false);
}

/* ------------------------------------------------------------------ 完成 */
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
static void forbidden(fake_core *fk, cc_req req) { fail_event(fk, req, CC_FAIL_FORBIDDEN, 403, 40301, NULL); }
static void not_found(fake_core *fk, cc_req req) { fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40401, NULL); }
static void emit_my(fake_core *fk) {
    struct fk_groups *g = fk->gr;
    if (!g->my_loaded) return;
    char p[64];
    int n = 0;
    for (int i = 0; i < fk->nchat; i++) n += in_group(fk, &fk->chats[i]);
    snprintf(p, sizeof p, "{\"count\":%d,\"truncated\":%s}", n, g->trunc_my ? "true" : "false");
    fki_push_event(fk, 0, CC_EV_MY_GROUPS, p);
}
static void emit_inv(fake_core *fk) {
    struct fk_groups *g = fk->gr;
    char p[64];
    snprintf(p, sizeof p, "{\"count\":%d,\"truncated\":%s}", g->ninv, g->trunc_inv ? "true" : "false");
    fki_push_event(fk, 0, CC_EV_GROUP_INVITATIONS, p);
}
static void emit_removed(fake_core *fk, const char *room, const char *reason) {
    char p[160];
    snprintf(p, sizeof p, "{\"room_id\":\"%s\",\"reason\":\"%s\"}", room, reason);
    fki_push_event(fk, 0, CC_EV_GROUP_REMOVED, p);
}
static void done_room(fake_core *fk, cc_req req, const char *room, const char *extra) {
    char p[400];
    snprintf(p, sizeof p, "{\"room_id\":\"%s\"%s%s}", room, extra ? "," : "", extra ? extra : "");
    fki_push_event(fk, req, CC_EV_DONE, p);
}
static bool mgr(const fk_chat *c) { return c->role == BRIDGE_ROLE_OWNER || c->role == BRIDGE_ROLE_ADMIN; }
/* 新群会话（建群、接受邀请、加入）：加到会话列表最前，资料已加载 */
static fk_chat *add_chat(fake_core *fk, const char *room, const char *name, int role, const char *owner, const fg_mem *mem, int nmem) {
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{\"chat\":{");
    fki_kv_str(&b, &any, "room_id", room);
    fki_kv_str(&b, &any, "room_type", "group");
    fki_kv_str(&b, &any, "name", name);
    fki_sb_put(&b, "},\"ui\":{");
    any = false;
    fki_kv_str(&b, &any, "role", role == BRIDGE_ROLE_OWNER ? "owner" : "member");
    if (owner) fki_kv_str(&b, &any, "owner_id", owner);
    fki_kv_int(&b, &any, "members", nmem);
    fki_sb_put(&b, "},\"history\":[]}");
    fki_sb_putn(&b, "", 1);
    fk_chat *c = b.oom ? NULL : fki_chat_add(fk, b.p);
    free(b.p);
    if (c && mem) members_write(fk, c, mem, nmem);
    fki_touch_list(fk);
    return c;
}
static void w_settings(sb *b, const fg_room *r) {
    bool any = false;
    fki_sb_put(b, "{");
    for (int k = 0; k < 8; k++) fki_kv_bool(b, &any, SET_KEYS[k], r->set[k]);
    fki_kv_bool(b, &any, "global_mute_enabled", r->gmute);
    fki_sb_put(b, "}");
}
static void w_req(sb *b, const fg_req *q, bool appr, const char *room) {
    bool any = false;
    fki_sb_put(b, "{");
    fki_kv_str(b, &any, "id", q->id);
    fki_kv_str(b, &any, "room_id", room);
    if (appr) {
        fki_kv_str(b, &any, "invitee_id", q->who);
        if (q->who_name[0]) fki_kv_str(b, &any, "invitee_nickname", q->who_name);
        fki_kv_str(b, &any, "inviter_id", q->by);
        if (q->by_name[0]) fki_kv_str(b, &any, "inviter_nickname", q->by_name);
        fki_kv_str(b, &any, "status", q->status == 0 ? "pending" : q->status == 1 ? "approved" : "rejected");
    } else {
        fki_kv_str(b, &any, "applicant_id", q->who);
        fki_kv_int(b, &any, "status", q->status);
    }
    if (q->msg[0]) fki_kv_str(b, &any, "message", q->msg);
    fki_kv_str(b, &any, "created_at", "2026-11-18T09:30:00Z");
    fki_sb_put(b, "}");
}
static void w_link(sb *b, const fg_link *l, const char *room) {
    bool any = false;
    fki_sb_put(b, "{");
    fki_kv_str(b, &any, "id", l->id);
    fki_kv_str(b, &any, "room_id", room);
    fki_kv_str(b, &any, "code", l->code);
    if (l->expires[0]) fki_kv_str(b, &any, "expires_at", l->expires);
    if (l->max_uses) fki_kv_int(b, &any, "max_uses", l->max_uses);
    fki_kv_int(b, &any, "used_count", l->used);
    fki_kv_bool(b, &any, "require_review", l->review);
    fki_kv_str(b, &any, "status", l->status);
    fki_sb_put(b, "}");
}
static void new_code(struct fk_groups *g, char *out, size_t cap) {
    snprintf(out, cap, "FakeCode%014d", ++g->seq);   /* 22 个字符 */
}
static int active_links(const fg_room *r) {
    int n = 0;
    for (int i = 0; i < r->nlinks; i++) n += !strcmp(r->links[i].status, "active");
    return n;
}
/* 邀请码 → 预览状态（同核心 cc_gp_link_state 的顺序） */
static const char *code_state(fake_core *fk, const char *code, const char **room, const char **name, int *members, bool *review) {
    struct fk_groups *g = fk->gr;
    *room = *name = NULL;
    *members = 0;
    *review = false;
    for (int i = 0; i < g->nrooms; i++)
        for (int k = 0; k < g->rooms[i].nlinks; k++) {
            const fg_link *l = &g->rooms[i].links[k];
            if (strcmp(l->code, code) != 0) continue;
            fk_chat *c = fki_find_chat(fk, g->rooms[i].room);
            *room = g->rooms[i].room;
            *name = c ? chat_name(c) : NULL;
            *members = c ? member_count(c) : 0;
            *review = l->review || g->rooms[i].set[0];
            if (in_group(fk, c)) return "member";
            if (!c || c->removed) return "dissolved";
            /* 同核心 cc_gp_link_state（bb0fa1cae）：只按 status；未知状态归为 revoked */
            if (!strcmp(l->status, "expired") || !strcmp(l->status, "full") || !strcmp(l->status, "dissolved")) return l->status;
            if (strcmp(l->status, "active") != 0) return "revoked";
            return *review ? "require_review" : "joinable";
        }
    for (int i = 0; i < g->next; i++)
        if (!strcmp(g->ext[i].code, code)) {
            *room = g->ext[i].room;
            *name = g->ext[i].name;
            *members = g->ext[i].members;
            *review = !strcmp(g->ext[i].state, "require_review");
            fk_chat *c = fki_find_chat(fk, g->ext[i].room);
            if (in_group(fk, c)) return "member";
            return g->ext[i].state;
        }
    return NULL;
}
static fg_ext *ext_of(struct fk_groups *g, const char *room) {
    for (int i = 0; room && i < g->next; i++)
        if (!strcmp(g->ext[i].room, room)) return &g->ext[i];
    return NULL;
}

static void complete(fake_core *fk, int k) {
    struct fk_groups *g = fk->gr;
    fg_op op = g->ops[k];
    memmove(&g->ops[k], &g->ops[k + 1], sizeof g->ops[0] * (size_t)(g->nops - k - 1));
    g->nops--;
    cc_req req = op.req;
    bool load = op.kind == FG_MY || op.kind == FG_INV || op.kind == FG_RULES || op.kind == FG_LOGS || op.kind == FG_BANS || op.kind == FG_MUTES ||
                op.kind == FG_APPROVALS || op.kind == FG_JR || op.kind == FG_LINKS || op.kind == FG_PREVIEW;
    if (load ? g->fail_loads > 0 : g->fail_n > 0) {   /* 失败注入 */
        if (load) g->fail_loads--;
        else g->fail_n--;
        fail_event(fk, req, g->fail_kind, g->fail_status, g->fail_code, g->fail_msg);
        return;
    }
    char buf[600];
    sb b = { 0 };
    bool any = false;
    fk_chat *c = op.room[0] ? group_chat(fk, op.room) : NULL;
    fg_room *r = op.room[0] ? room_of(g, op.room, c != NULL) : NULL;
    bool needs_room = op.kind != FG_MY && op.kind != FG_INV && op.kind != FG_CREATE && op.kind != FG_PREVIEW && op.kind != FG_LINK_JOIN &&
                      op.kind != FG_INV_RESPOND && op.kind != FG_APPLY && op.kind != FG_JOIN;
    if (needs_room && (!c || !r || !in_group(fk, c))) { not_found(fk, req); return; }
    switch (op.kind) {
    case FG_MY: {
        g->my_loaded = true;
        emit_my(fk);
        int n = 0;
        for (int i = 0; i < fk->nchat; i++) n += in_group(fk, &fk->chats[i]);
        snprintf(buf, sizeof buf, "{\"count\":%d,\"truncated\":%s}", n, g->trunc_my ? "true" : "false");
        fki_push_event(fk, req, CC_EV_DONE, buf);
        return;
    }
    case FG_INV:
        g->inv_loaded = true;
        emit_inv(fk);
        snprintf(buf, sizeof buf, "{\"count\":%d,\"truncated\":%s}", g->ninv, g->trunc_inv ? "true" : "false");
        fki_push_event(fk, req, CC_EV_DONE, buf);
        return;
    case FG_CREATE: {
        char room[64];
        snprintf(room, sizeof room, "grp-new-%d", ++g->seq);
        fg_mem mem[9];
        int nm = 0;
        memset(mem, 0, sizeof mem);
        copy(mem[nm].uid, sizeof mem[0].uid, fk->self_id ? fk->self_id : "me");
        copy(mem[nm].nickname, sizeof mem[0].nickname, fk->self_name);
        copy(mem[nm++].role, sizeof mem[0].role, "owner");
        for (int i = 0; i < op.nids && nm < 9; i++, nm++) {
            copy(mem[nm].uid, sizeof mem[0].uid, op.ids[i]);
            copy(mem[nm].role, sizeof mem[0].role, "member");
        }
        char name[260];
        {
            int a, e;
            bridge_utf8_trim(op.a, (int)strlen(op.a), &a, &e);
            snprintf(name, sizeof name, "%.*s", e - a, op.a + a);
        }
        fk_chat *nc = add_chat(fk, room, name, BRIDGE_ROLE_OWNER, fk->self_id, mem, nm);
        if (!nc) { fail_event(fk, req, CC_FAIL_SERVER, 500, 0, NULL); return; }
        room_of(g, room, true);
        fki_sb_put(&b, "{\"room\":{");
        fki_kv_str(&b, &any, "id", room);
        fki_kv_str(&b, &any, "name", name);
        fki_sb_put(&b, "},\"added_user_ids\":[");
        for (int i = 0; i < op.nids; i++) {
            if (i) fki_sb_put(&b, ",");
            fki_sb_qstr(&b, op.ids[i]);
        }
        fki_sb_put(&b, "],\"invited_user_ids\":[],\"rejected_user_ids\":[],\"rejected\":[],\"avatar\":");
        if (!op.b[0]) fki_sb_put(&b, "null");
        else if (strstr(op.b, "fail")) fki_sb_put(&b, "{\"ok\":false,\"stage\":\"upload\",\"message\":\"upload failed\",\"status\":500}");
        else fki_sb_put(&b, "{\"ok\":true,\"avatar_url\":\"https://example.invalid/a.jpg\"}");
        fki_sb_put(&b, "}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        emit_my(fk);
        return;
    }
    case FG_UPDATE:
        if (!mgr(c)) { forbidden(fk, req); return; }
        if (strcmp(op.a, "\x01") != 0) {
            int a, e;
            bridge_utf8_trim(op.a, (int)strlen(op.a), &a, &e);
            snprintf(buf, sizeof buf, "%.*s", e - a, op.a + a);
            fki_chat_set_str(fk, c, "name", buf);
        }
        if (strcmp(op.b, "\x01") != 0) {
            int a, e;
            bridge_utf8_trim(op.b, (int)strlen(op.b), &a, &e);
            snprintf(buf, sizeof buf, "%.*s", e - a, op.b + a);
            fki_chat_set_str(fk, c, "description", buf[0] ? buf : NULL);
        }
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "id", c->room_id);
        fki_kv_str(&b, &any, "name", chat_name(c));
        fki_sb_put(&b, "}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        fki_touch_list(fk);
        info_changed(fk, c, false);
        emit_my(fk);
        return;
    case FG_AVATAR:
        if (!mgr(c)) { forbidden(fk, req); return; }
        if (strstr(op.a, "fail")) {
            sb f = { 0 };
            bool a2 = false;
            fki_sb_put(&f, "{");
            fki_kv_int(&f, &a2, "fail", CC_FAIL_SERVER);
            fki_kv_int(&f, &a2, "status", 500);
            fki_kv_str(&f, &a2, "stage", "upload");
            fki_sb_put(&f, "}");
            fki_push_sb(fk, req, CC_EV_FAILED, &f);
            return;
        }
        done_room(fk, req, c->room_id, "\"avatar_url\":\"https://example.invalid/g.jpg\"");
        info_changed(fk, c, false);
        return;
    case FG_ANN:
        if (!mgr(c)) { forbidden(fk, req); return; }
        if (!op.flag && !c->announcement) { not_found(fk, req); return; }
        if (op.flag) {
            int a, e;
            bridge_utf8_trim(op.a, (int)strlen(op.a), &a, &e);
            snprintf(buf, sizeof buf, "%.*s", e - a, op.a + a);
            c->announcement = fki_pool_strdup(fk, buf);
        } else c->announcement = NULL;
        done_room(fk, req, c->room_id, op.flag ? "\"content\":\"…\"" : "\"content\":null");
        info_changed(fk, c, false);
        return;
    case FG_RULES:
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "room_id", c->room_id);
        fki_sb_put(&b, ",\"rules\":[");
        for (int i = 0; i < r->nrules; i++) {
            const fg_rule *u = &r->rules[i];
            bool a2 = false;
            fki_sb_put(&b, i ? ",{" : "{");
            fki_kv_str(&b, &a2, "id", u->id);
            fki_kv_str(&b, &a2, "room_id", c->room_id);
            fki_kv_str(&b, &a2, "title", u->title);
            fki_kv_str(&b, &a2, "content", u->content);
            fki_kv_int(&b, &a2, "order_index", u->order);
            fki_kv_bool(&b, &a2, "is_active", u->active);
            fki_sb_put(&b, "}");
        }
        fki_sb_put(&b, "]}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        return;
    case FG_RULE_SAVE: {
        if (!mgr(c)) { forbidden(fk, req); return; }
        char *sep = strchr(op.b, '\x1f');
        const char *title = op.b, *content = sep ? sep + 1 : NULL;
        if (sep) *sep = 0;
        fg_rule *u = NULL;
        if (op.flag) {
            for (int i = 0; i < r->nrules; i++)
                if (!strcmp(r->rules[i].id, op.a)) u = &r->rules[i];
            if (!u) { not_found(fk, req); return; }
        } else {
            if (r->nrules >= FG_ITEMS) { fail_event(fk, req, CC_FAIL_UNKNOWN, 400, 42201, "too many rules"); return; }
            u = &r->rules[r->nrules];
            memset(u, 0, sizeof *u);
            snprintf(u->id, sizeof u->id, "rule-new-%d", ++r->rule_seq);
            u->active = true;
            u->order = r->nrules++;
        }
        if (title[0]) copy(u->title, sizeof u->title, title);
        if (content) copy(u->content, sizeof u->content, content);
        if (op.n >= 0 && op.flag) u->active = op.n == 1;
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "id", u->id);
        fki_kv_str(&b, &any, "title", u->title);
        fki_sb_put(&b, "}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        return;
    }
    case FG_RULE_DEL: {
        if (!mgr(c)) { forbidden(fk, req); return; }
        int at = -1;
        for (int i = 0; i < r->nrules; i++)
            if (!strcmp(r->rules[i].id, op.a)) at = i;
        if (at < 0) { not_found(fk, req); return; }
        memmove(&r->rules[at], &r->rules[at + 1], sizeof r->rules[0] * (size_t)(r->nrules - at - 1));
        r->nrules--;
        snprintf(buf, sizeof buf, "\"rule_id\":\"%s\"", op.a);
        done_room(fk, req, c->room_id, buf);
        return;
    }
    case FG_SETTINGS:
    case FG_GMUTE:
        if (!mgr(c)) { forbidden(fk, req); return; }
        if (op.kind == FG_SETTINGS)
            for (int i = 0; i < 8; i++)
                if (op.a[i] != '-') r->set[i] = op.a[i] == '1';
        if (op.kind == FG_GMUTE) r->gmute = op.flag;
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "room_id", c->room_id);
        fki_sb_key(&b, &any, "settings");
        w_settings(&b, r);
        fki_sb_put(&b, "}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        info_changed(fk, c, false);
        return;
    case FG_LOGS: {
        if (!mgr(c)) { forbidden(fk, req); return; }
        int from = op.a[0] ? atoi(op.a) : 0, to = from + op.n;
        if (to > r->nlogs) to = r->nlogs;
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "room_id", c->room_id);
        fki_sb_put(&b, ",\"logs\":[");
        for (int i = from; i < to; i++) {
            const fg_log *u = &r->logs[i];
            bool a2 = false;
            fki_sb_put(&b, i > from ? ",{" : "{");
            fki_kv_str(&b, &a2, "id", u->id);
            fki_kv_str(&b, &a2, "room_id", c->room_id);
            fki_kv_str(&b, &a2, "operator_id", u->op);
            if (u->target[0]) fki_kv_str(&b, &a2, "target_user_id", u->target);
            fki_kv_str(&b, &a2, "operation_type", u->type);
            fki_kv_str(&b, &a2, "created_at", u->at[0] ? u->at : "2026-11-18T09:00:00Z");
            fki_sb_put(&b, "}");
        }
        snprintf(buf, sizeof buf, "],\"total\":%d,\"has_more\":%s,\"next_cursor\":", r->nlogs, to < r->nlogs ? "true" : "false");
        fki_sb_put(&b, buf);
        if (to < r->nlogs) {
            snprintf(buf, sizeof buf, "\"%d\"", to);
            fki_sb_put(&b, buf);
        } else fki_sb_put(&b, "null");
        fki_sb_put(&b, "}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        return;
    }
    case FG_TRANSFER:
    case FG_ADMIN:
    case FG_BAN:
    case FG_REMOVE: {
        if (op.kind == FG_TRANSFER || op.kind == FG_ADMIN ? c->role != BRIDGE_ROLE_OWNER : !mgr(c)) { forbidden(fk, req); return; }
        fg_mem mem[64];
        int n = members_read(c, mem, 64), at = -1;
        for (int i = 0; i < n; i++)
            if (!strcmp(mem[i].uid, op.a)) at = i;
        if (at < 0) { not_found(fk, req); return; }
        if (op.kind == FG_REMOVE && c->role == BRIDGE_ROLE_ADMIN && strcmp(mem[at].role, "member") != 0) { forbidden(fk, req); return; }
        if (op.kind == FG_BAN && strcmp(mem[at].role, "member") != 0) { forbidden(fk, req); return; }   /* 同服务端：不能封禁群主 / 管理员 */
        if (op.kind == FG_TRANSFER) {
            for (int i = 0; i < n; i++)
                if (fk->self_id && !strcmp(mem[i].uid, fk->self_id)) copy(mem[i].role, sizeof mem[0].role, "member");
            copy(mem[at].role, sizeof mem[0].role, "owner");
            c->role = BRIDGE_ROLE_MEMBER;
            c->owner_id = fki_pool_strdup(fk, op.a);
            snprintf(buf, sizeof buf, "\"owner_id\":\"%s\"", op.a);
        } else if (op.kind == FG_ADMIN) {
            copy(mem[at].role, sizeof mem[0].role, op.flag ? "admin" : "member");
            snprintf(buf, sizeof buf, "\"result\":null");
        } else {
            if (op.kind == FG_BAN && r->nbans < FG_BANS_MAX) {   /* 封禁名单最前面加一条（最新在前） */
                memmove(&r->bans[1], &r->bans[0], sizeof r->bans[0] * (size_t)r->nbans);
                fg_ban *u = &r->bans[0];
                memset(u, 0, sizeof *u);
                r->nbans++;
                copy(u->uid, sizeof u->uid, mem[at].uid);
                copy(u->username, sizeof u->username, mem[at].username);
                copy(u->nickname, sizeof u->nickname, mem[at].nickname);
                copy(u->by, sizeof u->by, fk->self_name);
                copy(u->at, sizeof u->at, "2026-12-09T10:00:00Z");
                if (op.n > 0) copy(u->exp, sizeof u->exp, "2027-01-01T00:00:00Z");
            }
            memmove(&mem[at], &mem[at + 1], sizeof mem[0] * (size_t)(n - at - 1));
            n--;
            for (int i = 0; i < r->nmutes; i++)   /* 移出后禁言记录作废 */
                if (!strcmp(r->mutes[i].uid, op.a)) r->mutes[i--] = r->mutes[--r->nmutes];
            snprintf(buf, sizeof buf, "\"result\":null");
        }
        members_write(fk, c, mem, n);
        done_room(fk, req, c->room_id, buf);
        info_changed(fk, c, true);
        if (op.kind == FG_REMOVE || op.kind == FG_BAN) emit_my(fk);
        return;
    }
    case FG_UNBAN: {
        if (!mgr(c)) { forbidden(fk, req); return; }
        int at = -1;
        for (int i = 0; i < r->nbans; i++)
            if (!strcmp(r->bans[i].uid, op.a)) at = i;
        if (at < 0) { not_found(fk, req); return; }   /* 同服务端：未被封禁 404 */
        memmove(&r->bans[at], &r->bans[at + 1], sizeof r->bans[0] * (size_t)(r->nbans - at - 1));
        r->nbans--;
        done_room(fk, req, c->room_id, "\"result\":null");
        return;
    }
    case FG_BANS: {
        if (!mgr(c)) { forbidden(fk, req); return; }
        int from = op.a[0] ? atoi(op.a) : 0, lim = g->bans_page > 0 && g->bans_page < op.n ? g->bans_page : op.n, to = from + lim;
        if (from < 0) from = 0;
        if (to > r->nbans) to = r->nbans;
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "room_id", c->room_id);
        fki_sb_put(&b, ",\"bans\":[");
        for (int i = from; i < to; i++) {
            const fg_ban *u = &r->bans[i];
            bool a2 = false;
            fki_sb_put(&b, i > from ? ",{" : "{");
            fki_kv_str(&b, &a2, "user_id", u->uid);
            fki_kv_str(&b, &a2, "username", u->username);
            fki_kv_str(&b, &a2, "nickname", u->nickname);
            if (u->reason[0]) fki_kv_str(&b, &a2, "reason", u->reason);
            fki_kv_str(&b, &a2, "banned_by_nickname", u->by);
            fki_kv_str(&b, &a2, "banned_at", u->at);
            if (u->exp[0]) fki_kv_str(&b, &a2, "expires_at", u->exp);
            else {
                fki_sb_key(&b, &a2, "expires_at");
                fki_sb_put(&b, "null");
            }
            fki_sb_put(&b, "}");
        }
        snprintf(buf, sizeof buf, "],\"total\":%d,\"has_more\":%s,\"next_cursor\":", r->nbans, to < r->nbans ? "true" : "false");
        fki_sb_put(&b, buf);
        if (to < r->nbans) {
            snprintf(buf, sizeof buf, "\"%d\"", to);
            fki_sb_put(&b, buf);
        } else fki_sb_put(&b, "null");
        fki_sb_put(&b, "}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        return;
    }
    case FG_MUTE: {
        if (!mgr(c)) { forbidden(fk, req); return; }
        int at = -1;
        for (int i = 0; i < r->nmutes; i++)
            if (!strcmp(r->mutes[i].uid, op.a)) at = i;
        if (op.n == CC_GROUP_UNMUTE) {
            if (at >= 0) r->mutes[at] = r->mutes[--r->nmutes];
        } else {
            if (at < 0 && r->nmutes < FG_ITEMS) at = r->nmutes++;
            if (at >= 0) {
                copy(r->mutes[at].uid, sizeof r->mutes[0].uid, op.a);
                copy(r->mutes[at].at, sizeof r->mutes[0].at, "2026-11-18T16:00:00Z");
                r->mutes[at].hours = op.n;
            }
        }
        done_room(fk, req, c->room_id, "\"result\":null");
        return;
    }
    case FG_MUTES:
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "room_id", c->room_id);
        fki_sb_put(&b, ",\"result\":{\"mutes\":[");
        for (int i = 0; i < r->nmutes; i++) {
            bool a2 = false;
            fki_sb_put(&b, i ? ",{" : "{");
            fki_kv_str(&b, &a2, "user_id", r->mutes[i].uid);
            fki_kv_int(&b, &a2, "mute_duration_hours", r->mutes[i].hours);
            fki_kv_str(&b, &a2, "muted_at", r->mutes[i].at);
            fki_kv_bool(&b, &a2, "is_active", true);
            fki_sb_put(&b, "}");
        }
        fki_sb_put(&b, "]}}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        return;
    case FG_ADD:
    case FG_INVITE: {
        cc_group_policy p;
        s_policy(fk, c->room_id, &p);
        if (op.kind == FG_ADD ? !p.can_manage : !p.can_invite) { forbidden(fk, req); return; }
        fg_mem mem[64];
        int n = members_read(c, mem, 64);
        const char *ok[8], *skip[8];
        int nok = 0, nsk = 0;
        for (int i = 0; i < op.nids; i++) {
            bool member = false;
            for (int k2 = 0; k2 < n; k2++) member |= !strcmp(mem[k2].uid, op.ids[i]);
            if (member) skip[nsk++] = op.ids[i];
            else ok[nok++] = op.ids[i];
        }
        bool review = op.kind == FG_INVITE && !p.can_manage && p.invite_requires_approval;
        if (op.kind == FG_ADD)
            for (int i = 0; i < nok && n < 64; i++, n++) {
                memset(&mem[n], 0, sizeof mem[n]);
                copy(mem[n].uid, sizeof mem[0].uid, ok[i]);
                copy(mem[n].role, sizeof mem[0].role, "member");
            }
        if (review)
            for (int i = 0; i < nok && r->nappr < FG_ITEMS; i++) {
                fg_req *q = &r->appr[r->nappr++];
                memset(q, 0, sizeof *q);
                snprintf(q->id, sizeof q->id, "appr-new-%d", ++g->seq);
                copy(q->who, sizeof q->who, ok[i]);
                copy(q->by, sizeof q->by, fk->self_id);
                copy(q->by_name, sizeof q->by_name, fk->self_name);
                copy(q->msg, sizeof q->msg, op.b);
            }
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "room_id", c->room_id);
        fki_sb_put(&b, ",\"result\":{");
        if (op.kind == FG_ADD) {
            fki_sb_put(&b, "\"added_user_ids\":[");
            for (int i = 0; i < nok; i++) { if (i) fki_sb_put(&b, ","); fki_sb_qstr(&b, ok[i]); }
            fki_sb_put(&b, "],\"skipped_user_ids\":[");
            for (int i = 0; i < nsk; i++) { if (i) fki_sb_put(&b, ","); fki_sb_qstr(&b, skip[i]); }
            fki_sb_put(&b, "],\"invited_user_ids\":[],\"rejected_user_ids\":[],\"rejected\":[]}}");
        } else {
            fki_sb_put(&b, review ? "\"invitations\":[],\"pending_approvals\":[" : "\"invitations\":[");
            for (int i = 0; i < nok; i++) {
                if (i) fki_sb_put(&b, ",");
                snprintf(buf, sizeof buf, "{\"invitee_id\":\"%s\"}", ok[i]);
                fki_sb_put(&b, buf);
            }
            fki_sb_put(&b, review ? "],\"skipped\":[" : "],\"pending_approvals\":[],\"skipped\":[");
            for (int i = 0; i < nsk; i++) {
                if (i) fki_sb_put(&b, ",");
                snprintf(buf, sizeof buf, "{\"user_id\":\"%s\",\"reason\":\"already_member\"}", skip[i]);
                fki_sb_put(&b, buf);
            }
            fki_sb_put(&b, "]}}");
        }
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        if (op.kind == FG_ADD && nok) {
            members_write(fk, c, mem, n);
            info_changed(fk, c, true);
            emit_my(fk);
        }
        return;
    }
    case FG_APPROVALS:
    case FG_JR: {
        bool ap = op.kind == FG_APPROVALS;
        if (!ap && !mgr(c)) { forbidden(fk, req); return; }
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "room_id", c->room_id);
        fki_sb_put(&b, ap ? ",\"result\":{\"approvals\":[" : ",\"result\":{\"requests\":[");
        int n = ap ? r->nappr : r->njr, k2 = 0;
        for (int i = 0; i < n; i++) {
            const fg_req *q = ap ? &r->appr[i] : &r->jr[i];
            if (ap && strcmp(op.a[0] ? op.a : "pending", "all") != 0 && q->status != (!strcmp(op.a[0] ? op.a : "pending", "pending") ? 0
                                                                                       : !strcmp(op.a, "approved") ? 1 : 2))
                continue;
            if (k2++) fki_sb_put(&b, ",");
            w_req(&b, q, ap, c->room_id);
        }
        fki_sb_put(&b, "]}}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        return;
    }
    case FG_APPR_REVIEW:
    case FG_JR_REVIEW: {
        if (!mgr(c)) { forbidden(fk, req); return; }
        bool ap = op.kind == FG_APPR_REVIEW;
        fg_req *q = NULL;
        int n = ap ? r->nappr : r->njr;
        for (int i = 0; i < n; i++)
            if (!strcmp(ap ? r->appr[i].id : r->jr[i].id, op.a)) q = ap ? &r->appr[i] : &r->jr[i];
        if (!q) { not_found(fk, req); return; }
        if (q->status != 0) { fail_event(fk, req, CC_FAIL_UNKNOWN, 409, 40901, "已处理"); return; }
        q->status = op.flag ? 1 : 2;
        done_room(fk, req, c->room_id, "\"result\":{}");
        return;
    }
    case FG_INV_RESPOND: {
        int at = -1;
        for (int i = 0; i < g->ninv; i++)
            if (!strcmp(g->inv[i].id, op.a)) at = i;
        if (at < 0) {
            fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40401, NULL);
            emit_inv(fk);   /* 同核心：失败（过期、已处理）重拉列表 */
            return;
        }
        fg_inv x = g->inv[at];
        memmove(&g->inv[at], &g->inv[at + 1], sizeof g->inv[0] * (size_t)(g->ninv - at - 1));
        g->ninv--;
        if (op.flag && !in_group(fk, fki_find_chat(fk, x.room))) {
            fg_mem me[2];
            memset(me, 0, sizeof me);
            copy(me[0].uid, sizeof me[0].uid, x.inviter);
            copy(me[0].nickname, sizeof me[0].nickname, x.inviter_name);
            copy(me[0].role, sizeof me[0].role, "owner");
            copy(me[1].uid, sizeof me[1].uid, fk->self_id ? fk->self_id : "me");
            copy(me[1].nickname, sizeof me[1].nickname, fk->self_name);
            copy(me[1].role, sizeof me[1].role, "member");
            add_chat(fk, x.room, x.room_name, BRIDGE_ROLE_MEMBER, x.inviter, me, 2);
        }
        done_room(fk, req, x.room, "\"result\":null");
        emit_inv(fk);
        if (op.flag) emit_my(fk);
        return;
    }
    case FG_APPLY:
    case FG_JOIN: {
        fg_ext *e = ext_of(g, op.room);
        if (!e) { not_found(fk, req); return; }
        if (op.kind == FG_APPLY) {
            copy(e->state, sizeof e->state, "pending");
            done_room(fk, req, op.room, "\"result\":{\"request\":{\"status\":0}}");
            return;
        }
        if (strcmp(e->state, "approved") != 0) { fail_event(fk, req, CC_FAIL_FORBIDDEN, 403, 40301, NULL); return; }
        add_chat(fk, e->room, e->name, BRIDGE_ROLE_MEMBER, NULL, NULL, 0);
        done_room(fk, req, op.room, "\"result\":{\"ok\":true}");
        emit_my(fk);
        return;
    }
    case FG_LINKS:
        if (!mgr(c)) { forbidden(fk, req); return; }
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "room_id", c->room_id);
        fki_sb_put(&b, ",\"result\":{\"links\":[");
        for (int i = 0; i < r->nlinks; i++) {
            if (i) fki_sb_put(&b, ",");
            w_link(&b, &r->links[i], c->room_id);
        }
        fki_sb_put(&b, "],\"max_active_links\":20}}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        return;
    case FG_LINK_CREATE:
    case FG_LINK_RESET: {
        if (!mgr(c)) { forbidden(fk, req); return; }
        fg_link *old = NULL;
        if (op.kind == FG_LINK_RESET) {
            for (int i = 0; i < r->nlinks; i++)
                if (!strcmp(r->links[i].id, op.a)) old = &r->links[i];
            if (!old) { not_found(fk, req); return; }
        } else if (active_links(r) >= 20 || r->nlinks >= FG_ITEMS) {
            fail_event(fk, req, CC_FAIL_UNKNOWN, 409, 40901, "invite link limit reached");
            return;
        }
        fg_link nl;
        memset(&nl, 0, sizeof nl);
        snprintf(nl.id, sizeof nl.id, "link-new-%d", ++r->link_seq);
        new_code(g, nl.code, sizeof nl.code);
        copy(nl.status, sizeof nl.status, "active");
        if (old) {
            copy(old->status, sizeof old->status, "revoked");
            copy(nl.expires, sizeof nl.expires, old->expires);
            nl.max_uses = old->max_uses;
            nl.review = old->review;
            if (r->nlinks >= FG_ITEMS) *old = nl;   /* 满了：就地换 */
            else r->links[r->nlinks++] = nl;
        } else {
            long long exp = atoll(op.a);
            if (exp) copy(nl.expires, sizeof nl.expires, "2026-11-25T09:00:00Z");
            nl.max_uses = op.n;
            nl.review = op.flag;
            r->links[r->nlinks++] = nl;
        }
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "room_id", c->room_id);
        fki_sb_put(&b, op.kind == FG_LINK_RESET ? ",\"result\":{\"revoked\":true,\"link\":" : ",\"result\":");
        w_link(&b, &nl, c->room_id);
        fki_sb_put(&b, op.kind == FG_LINK_RESET ? "}}" : "}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        return;
    }
    case FG_LINK_DELETE: {
        if (!mgr(c)) { forbidden(fk, req); return; }
        int at = -1;
        for (int i = 0; i < r->nlinks; i++)
            if (!strcmp(r->links[i].id, op.a)) at = i;
        if (at < 0) { not_found(fk, req); return; }
        memmove(&r->links[at], &r->links[at + 1], sizeof r->links[0] * (size_t)(r->nlinks - at - 1));
        r->nlinks--;
        done_room(fk, req, c->room_id, "\"result\":null");
        return;
    }
    case FG_PREVIEW: {
        const char *room, *name;
        int members;
        bool review;
        const char *st = code_state(fk, op.a, &room, &name, &members, &review);
        if (!st) { fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40401, NULL); return; }
        fki_sb_put(&b, "{");
        fki_kv_str(&b, &any, "code", op.a);
        fki_kv_str(&b, &any, "state", st);
        if (room && strcmp(st, "revoked") != 0 && strcmp(st, "expired") != 0 && strcmp(st, "dissolved") != 0 && strcmp(st, "banned") != 0)
            fki_kv_str(&b, &any, "room_id", room);
        fki_sb_put(&b, ",\"preview\":{");
        bool a2 = false;
        fki_kv_str(&b, &a2, "code", op.a);
        fki_kv_bool(&b, &a2, "require_review", review);
        fki_kv_bool(&b, &a2, "is_member", !strcmp(st, "member"));
        fki_sb_key(&b, &a2, "room");
        /* 服务端只在链接 active / full 时带 room（失效链接 room 为 null，同核心头文件） */
        bool with_room = room && strcmp(st, "dissolved") != 0 && strcmp(st, "revoked") != 0 && strcmp(st, "expired") != 0 &&
                         strcmp(st, "banned") != 0;
        if (with_room) {
            bool a3 = false;
            fki_sb_put(&b, "{");
            fki_kv_str(&b, &a3, "id", room);
            fki_kv_str(&b, &a3, "name", name ? name : room);
            fki_kv_int(&b, &a3, "member_count", members);
            fki_sb_put(&b, "}");
        } else fki_sb_put(&b, "null");
        fki_sb_put(&b, "},\"join_request\":null}");
        fki_push_sb(fk, req, CC_EV_DONE, &b);
        return;
    }
    case FG_LINK_JOIN: {
        const char *room, *name;
        int members;
        bool review;
        const char *st = code_state(fk, op.a, &room, &name, &members, &review);
        if (!st) { fail_event(fk, req, CC_FAIL_NOT_FOUND, 404, 40401, NULL); return; }
        if (!strcmp(st, "member")) { fail_event(fk, req, CC_FAIL_UNKNOWN, 409, 40903, NULL); return; }
        if (!strcmp(st, "banned")) { fail_event(fk, req, CC_FAIL_FORBIDDEN, 403, 40304, NULL); return; }
        int code = !strcmp(st, "expired") ? 41001 : !strcmp(st, "full") ? 41002 : !strcmp(st, "revoked") ? 41003 : !strcmp(st, "dissolved") ? 41004 : 0;
        if (code) { fail_event(fk, req, CC_FAIL_UNKNOWN, 410, code, NULL); return; }
        fg_ext *e = ext_of(g, room);
        if (review || !strcmp(st, "pending")) {
            if (e) copy(e->state, sizeof e->state, "pending");
            snprintf(buf, sizeof buf, "{\"result\":\"pending_review\",\"room_id\":\"%s\",\"join_request\":{\"status\":0}}", room);
            fki_push_event(fk, req, CC_EV_DONE, buf);
            return;
        }
        fk_chat *old = fki_find_chat(fk, room);
        if (old) {   /* 退过的群：重新出现在列表里 */
            old->removed = false;
            old->role = BRIDGE_ROLE_MEMBER;
            fki_touch_list(fk);
        } else add_chat(fk, room, name ? name : room, BRIDGE_ROLE_MEMBER, NULL, NULL, 0);
        snprintf(buf, sizeof buf, "{\"result\":\"joined\",\"room_id\":\"%s\"}", room);
        fki_push_event(fk, req, CC_EV_DONE, buf);
        emit_my(fk);
        return;
    }
    case FG_LEAVE:
    case FG_DISSOLVE:
        if (op.kind == FG_LEAVE && c->role == BRIDGE_ROLE_OWNER) {   /* 同核心：群主本地拒绝（先转让或解散），不发请求 */
            fail_event(fk, req, CC_FAIL_FORBIDDEN, 0, 0, NULL);
            return;
        }
        if (op.kind == FG_DISSOLVE && c->role != BRIDGE_ROLE_OWNER) { forbidden(fk, req); return; }
        c->removed = true;
        fki_touch_list(fk);
        done_room(fk, req, c->room_id, NULL);
        emit_my(fk);
        emit_removed(fk, c->room_id, op.kind == FG_LEAVE ? "left" : "dissolved");
        return;
    }
}

double fki_tick_groups(fake_core *fk, double now) {
    struct fk_groups *g = fk->gr;
    if (!g) return -1;
    double next = -1;
    for (int k = 0; k < g->nops;) {
        if (now < g->ops[k].at) {
            double d = g->ops[k].at - now;
            if (next < 0 || d < next) next = d;
            k++;
            continue;
        }
        complete(fk, k);   /* 删掉了 k，k 处是下一个 */
    }
    return next;
}

static int s_profile_admin_only(void *core) {
    fake_core *fk = core;
    return fk->gr ? fk->gr->profile_admin_only : 0;
}
void fake_core_gr_set_profile_admin_only(fake_core *fk, int v) {
    if (!fk || !fk->gr) return;
    fk->gr->profile_admin_only = v;
    fki_push_event(fk, 0, CC_EV_CHAT_SETTINGS, "{}");   /* 同真实核心：通用设置变了 */
}
static const bridge_group_ops FAKE_OPS = {
    s_my_load, s_my_get, s_create, s_update, s_avatar, s_ann, s_rules, s_rule_save, s_rule_del, s_settings, s_gmute, s_logs,
    s_transfer, s_leave, s_dissolve, s_policy, s_actions, s_admin, s_remove, s_mute, s_mutes, s_add, s_invite, s_approvals,
    s_appr_review, s_inv_load, s_inv_get, s_inv_pending, s_inv_respond, s_jr, s_jr_review, s_apply, s_join, s_links,
    s_link_create, s_link_reset, s_link_delete, s_preview, s_link_join, s_profile_admin_only, s_ban, s_unban, s_bans,
};
const bridge_group_ops *fki_group_ops(const fake_core *fk) { return fk && fk->gr ? &FAKE_OPS : NULL; }

/* ------------------------------------------------------------------ 测试开关与观察 */
void fake_core_gr_fail(fake_core *fk, int n, int fail, int status, int code, const char *server_message) {
    struct fk_groups *g = fk ? fk->gr : NULL;
    if (!g) return;
    g->fail_n = n;
    g->fail_kind = fail;
    g->fail_status = status;
    g->fail_code = code;
    copy(g->fail_msg, sizeof g->fail_msg, server_message);
}
void fake_core_gr_fail_loads(fake_core *fk, int n, int fail, int status) {
    struct fk_groups *g = fk ? fk->gr : NULL;
    if (!g) return;
    g->fail_loads = n;
    g->fail_kind = fail;
    g->fail_status = status;
    g->fail_code = 0;
    g->fail_msg[0] = 0;
}
int fake_core_gr_calls(const fake_core *fk, int kind) { return fk && fk->gr && kind >= 0 && kind < FG_KINDS ? fk->gr->calls[kind] : 0; }
void fake_core_gr_bans_page(fake_core *fk, int n) {
    if (fk && fk->gr) fk->gr->bans_page = n < 0 ? 0 : n;
}
bool fake_core_gr_banned(const fake_core *fk, const char *room, const char *user_id) {
    const struct fk_groups *g = fk ? fk->gr : NULL;
    for (int i = 0; g && room && user_id && i < g->nrooms; i++)
        if (!strcmp(g->rooms[i].room, room))
            for (int k = 0; k < g->rooms[i].nbans; k++)
                if (!strcmp(g->rooms[i].bans[k].uid, user_id)) return true;
    return false;
}
int fake_core_gr_pending_ops(const fake_core *fk) { return fk && fk->gr ? fk->gr->nops : 0; }
void fake_core_gr_set_truncated(fake_core *fk, char which, bool on) {
    struct fk_groups *g = fk ? fk->gr : NULL;
    if (!g) return;
    if (which == 'g') g->trunc_my = on;
    else if (which == 'i') g->trunc_inv = on;
}
/* 模拟服务端推来“本人已不在某群”（被移出 / 解散）：会话从列表去掉，推 CC_EV_GROUP_REMOVED（times 次，测去重） */
bool fake_core_gr_removed(fake_core *fk, const char *room, const char *reason, int times) {
    fk_chat *c = fk && fk->gr ? fki_find_chat(fk, room) : NULL;
    if (!c) return false;
    c->removed = true;
    fki_touch_list(fk);
    emit_my(fk);
    for (int i = 0; i < times; i++) emit_removed(fk, room, reason);
    return true;
}
/* 外部群（夹具 external）的预览状态（模拟入群申请被通过等） */
bool fake_core_gr_set_external_state(fake_core *fk, const char *code, const char *state) {
    struct fk_groups *g = fk ? fk->gr : NULL;
    for (int i = 0; g && code && i < g->next; i++)
        if (!strcmp(g->ext[i].code, code)) {
            copy(g->ext[i].state, sizeof g->ext[i].state, state);
            return true;
        }
    return false;
}
/* 模拟 WS 推来一条群邀请 */
bool fake_core_gr_incoming_invite(fake_core *fk, const char *id, const char *room, const char *room_name, const char *inviter_name) {
    struct fk_groups *g = fk ? fk->gr : NULL;
    if (!g || g->ninv >= FG_ITEMS) return false;
    fg_inv *x = &g->inv[g->ninv++];
    memset(x, 0, sizeof *x);
    copy(x->id, sizeof x->id, id);
    copy(x->room, sizeof x->room, room);
    copy(x->room_name, sizeof x->room_name, room_name);
    copy(x->inviter, sizeof x->inviter, "u-inviter");
    copy(x->inviter_name, sizeof x->inviter_name, inviter_name);
    copy(x->at, sizeof x->at, "2026-11-18T16:00:00Z");
    copy(x->exp, sizeof x->exp, "2026-11-25T16:00:00Z");
    g->inv_loaded = true;
    emit_inv(fk);
    return true;
}
bool fake_core_gr_add_join_request(fake_core *fk, const char *room, const char *id, const char *applicant) {
    struct fk_groups *g = fk ? fk->gr : NULL;
    fg_room *r = g ? room_of(g, room, false) : NULL;
    if (!r || r->njr >= FG_ITEMS) return false;
    fg_req *q = &r->jr[r->njr++];
    memset(q, 0, sizeof *q);
    copy(q->id, sizeof q->id, id);
    copy(q->who, sizeof q->who, applicant);
    q->status = 0;
    return true;
}
/* 观察：某群当前的禁言人数、规则数、有效链接数、某申请状态（-1 没有） */
int fake_core_gr_count(const fake_core *fk, const char *room, char what) {
    fg_room *r = fk && fk->gr ? room_of(fk->gr, room, false) : NULL;
    if (!r) return -1;
    return what == 'm' ? r->nmutes : what == 'r' ? r->nrules : what == 'l' ? active_links(r) : what == 'a' ? r->nappr : what == 'j' ? r->njr : -1;
}
int fake_core_gr_setting(const fake_core *fk, const char *room, int index) {
    fg_room *r = fk && fk->gr ? room_of(fk->gr, room, false) : NULL;
    if (!r || index < -1 || index > 7) return -1;
    return index < 0 ? r->gmute : r->set[index];
}
/* 测试用：直接改某群的某项开关（index 同 cc_group_settings_in 的顺序），不经审批；群没有设置表时建一份 */
bool fake_core_gr_force_setting(fake_core *fk, const char *room, int index, bool on) {
    fg_room *r = fk && fk->gr && index >= 0 && index < 8 ? room_of(fk->gr, room, true) : NULL;
    if (!r) return false;
    r->set[index] = on;
    return true;
}
