/* bridge：表情回应、置顶、收藏、@所有人、已读详情、跳转（022 T031）。 */
#include "bridge_internal.h"

static void rx_reset(bridge *b);

/* ------------------------------------------------------------------ 表情回应、置顶、收藏、@所有人、已读详情（022 T031） */

size_t bridge_reaction_keys(const char *const **keys) { return cc_reaction_keys(keys); }
bool bridge_text_mentions_all(const char *text) { return cc_text_mentions_all(text); }

/* 服务端消息（非本地待发行、未删除、非系统 / 日期 / 未读分隔） */
bool br_server_msg(const vm_msg *m) {
    return m && m->id && m->id[0] && !m->local && !m->deleted && m->del_kind == CC_MSG_DEL_NONE && br_row_kind(m) &&
           m->status != VM_ST_FAILED && m->status != VM_ST_PENDING && m->status != VM_ST_UNCERTAIN;
}
static bool op_busy(const bridge *b, int kind, const char *id) {
    for (int i = 0; b && id && i < b->nops; i++)
        if (b->ops[i].kind == kind && b->ops[i].nids > 0 && strcmp(b->ops[i].ids[0], id) == 0 && strcmp(b->ops[i].room, b->room) == 0)
            return true;
    return false;
}

bool bridge_can_react(const bridge *b, const vm_msg *m) { return b && b->src.reaction_toggle && br_server_msg(m); }
bool bridge_can_pin(const bridge *b, const vm_msg *m) {
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    if (!c || !b->src.message_pin || !br_server_msg(m) || op_busy(b, OP_PIN, m->id)) return false;
    if (c->type != VM_ROOM_GROUP) return true;
    if (b->src.message_pin_allowed) {   /* 同 iOS GroupPolicy：群主 / 管理员，或群设置允许成员置顶 */
        int r = b->src.message_pin_allowed(b->src.core, b->room);
        if (r < 0) bridge_group_ensure((bridge *)b);   /* 群资料没加载：按不能处理并加载 */
        return r > 0;
    }
    int role = bridge_group_role(b, NULL);
    return role == BRIDGE_ROLE_OWNER || role == BRIDGE_ROLE_ADMIN;
}
bool bridge_can_favorite(const bridge *b, const vm_msg *m) {
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    return c && c->type != VM_ROOM_SAVED && b->src.message_favorite && br_server_msg(m) && !op_busy(b, OP_FAV, m->id);
}
bool bridge_can_read_details(const bridge *b, const vm_msg *m) {
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    return c && c->type != VM_ROOM_SAVED && b->src.read_details && br_server_msg(m) && m->me;
}
bool bridge_react_busy(const bridge *b, const char *msg_id) { return op_busy(b, OP_REACT, msg_id); }

bool bridge_react(bridge *b, const char *msg_id, const char *key) {
    if (!b || b->blocked || !b->room[0] || !msg_id || !key || !b->src.reaction_toggle || op_busy(b, OP_REACT, msg_id)) return false;
    cc_req r = b->src.reaction_toggle(b->src.core, b->room, msg_id, key);
    br_track_ids(b, r, OP_REACT, b->room, 1, false, &msg_id, 1);
    return r != 0;
}
/* ---- 历史消息回应的惰性加载（T031 独立复核 M1）----
 * 服务端历史接口不带回应，核心只缓存打开过菜单、自己回应过或收到 reaction_update 推送的消息（iOS 同样只靠本地缓存与推送，
 * 不主动拉历史回应）。桌面端在消息进入视口时按条请求 cc_reactions_load：每个会话每条最多一次（失败不重试，菜单打开时会再取），
 * 排队节流（同时最多 RX_INFLIGHT_MAX 个在途、相邻两次至少 RX_GAP 秒）。核心没有批量接口，缺口登记在 T031 证据文档。 */
static bool rx_seen_has(const bridge *b, const char *id) {
    for (int i = 0; i < b->rx_nseen; i++)
        if (strcmp(b->rx_seen[i], id) == 0) return true;
    return false;
}
static bool rx_seen_add(bridge *b, const char *id) {
    if (b->rx_nseen == b->rx_cap) {
        int cap = b->rx_cap ? b->rx_cap * 2 : 64;
        char **ns = realloc(b->rx_seen, sizeof(char *) * (size_t)cap);
        if (!ns) return false;
        b->rx_seen = ns;
        b->rx_cap = cap;
    }
    size_t n = strlen(id);
    char *s = malloc(n + 1);
    if (!s) return false;
    memcpy(s, id, n + 1);
    b->rx_seen[b->rx_nseen++] = s;
    return true;
}
static void rx_reset(bridge *b) {
    for (int i = 0; i < b->rx_nseen; i++) free(b->rx_seen[i]);
    free(b->rx_seen);
    b->rx_seen = NULL;
    b->rx_nseen = b->rx_cap = 0;
    for (int i = 0; i < b->rx_nq; i++) free(b->rx_queue[i]);
    b->rx_nq = 0;
    b->rx_inflight = 0;
    b->rx_next_at = 0;
}
void bridge_reactions_want(bridge *b, const char *msg_id) {
    if (!b || b->blocked || !b->room[0] || !msg_id || !msg_id[0] || !b->src.reactions_load) return;
    if (!bridge_can_react(b, br_msg_by_id(b, msg_id)) || rx_seen_has(b, msg_id)) return;
    if (b->rx_nq == RX_QUEUE_MAX) {   /* 队列满：丢最旧的（多半已滚出视口；它没进 seen，再出现时还会排队） */
        free(b->rx_queue[0]);
        memmove(&b->rx_queue[0], &b->rx_queue[1], sizeof b->rx_queue[0] * (RX_QUEUE_MAX - 1));
        b->rx_nq--;
    }
    size_t n = strlen(msg_id);
    char *s = malloc(n + 1);
    if (!s) return;
    memcpy(s, msg_id, n + 1);
    if (!rx_seen_add(b, msg_id)) { free(s); return; }
    b->rx_queue[b->rx_nq++] = s;
}
int bridge_reactions_queued(const bridge *b) { return b ? b->rx_nq : 0; }
/* bridge_sync 里：按节流从队列取一条请求；还有待请求的时把下一次时间并进唤醒 */
void br_rx_pump(bridge *b, double now) {
    if (b->blocked || !b->room[0] || !b->src.reactions_load) return;
    while (b->rx_nq > 0 && b->rx_inflight < RX_INFLIGHT_MAX && now >= b->rx_next_at) {
        char *id = b->rx_queue[0];
        memmove(&b->rx_queue[0], &b->rx_queue[1], sizeof b->rx_queue[0] * (size_t)(b->rx_nq - 1));
        b->rx_nq--;
        cc_req r = br_msg_by_id(b, id) ? b->src.reactions_load(b->src.core, b->room, id) : 0;   /* 已不在窗口里：跳过 */
        if (r) {
            br_track_ids(b, r, OP_RXLOAD, b->room, 0, false, (const char *const *)&id, 1);
            b->rx_inflight++;
            b->rx_next_at = now + RX_GAP;
        }
        free(id);
    }
    if (b->rx_nq > 0 && b->rx_inflight < RX_INFLIGHT_MAX) {
        double d = b->rx_next_at - now;
        if (d < 0) d = 0;
        if (b->next_deadline < 0 || d < b->next_deadline) b->next_deadline = d;
    }
}

void bridge_reactions_load(bridge *b, const char *msg_id) {
    if (!b || b->blocked || !b->room[0] || !msg_id || !b->src.reactions_load) return;
    if (!rx_seen_has(b, msg_id)) rx_seen_add(b, msg_id);   /* 菜单取过的不再惰性取 */
    b->src.reactions_load(b->src.core, b->room, msg_id);
}

bool bridge_pin(bridge *b, const char *msg_id, bool pinned) {
    if (!b || b->blocked || !b->room[0] || !msg_id || !b->src.message_pin || op_busy(b, OP_PIN, msg_id)) return false;
    cc_req r = b->src.message_pin(b->src.core, b->room, msg_id, pinned);
    br_track_ids(b, r, OP_PIN, b->room, 1, pinned, &msg_id, 1);
    return r != 0;
}

const vm_pins *bridge_pins(bridge *b) {
    static const vm_pins empty;
    if (!b || !b->room[0]) return &empty;
    if (!b->pins_dirty) return &b->pins_vm;
    b->pins_dirty = false;
    br_bury(b, GV_DOC, b->pins_doc);
    br_bury(b, GV_MEM, b->pins);
    b->pins_doc = NULL;
    b->pins = NULL;
    memset(&b->pins_vm, 0, sizeof b->pins_vm);
    b->pins_doc = br_get_doc(b, GJ_PINNED, b->room);
    const jl_val *msgs = jl_get(jl_root(b->pins_doc), "messages");
    size_t n = jl_count(msgs);
    b->pins_vm.state = b->pins_doc ? VM_LOAD_READY : VM_LOAD_NONE;
    b->pins = n ? calloc(n, sizeof(vm_pin)) : NULL;
    int k = 0;
    for (size_t i = 0; b->pins && i < n; i++) {
        const jl_val *m = jl_at(msgs, i);
        if (!br_nz(jl_str(m, "id")) || jl_bool(m, "is_deleted", false)) continue;
        vm_pin *p = &b->pins[k++];
        p->id = jl_str(m, "id");
        const char *sid = jl_str(m, "sender_id"), *self = bridge_self_id(b);
        p->sender = br_nz(sid) && br_nz(self) && strcmp(sid, self) == 0 ? TR(v4GrpYou)   /* 本人发的：服务端不带本人昵称 */
                                                                 : br_member_name(b, b->room, -1, sid, jl_str(m, "sender_nickname"),
                                                                                  jl_str(m, "sender_username"), BRIDGE_ROLE_UNKNOWN);
        const char *t = jl_str(m, "content");
        p->non_text = !br_nz(t);
        p->text = p->non_text ? TR(msgpinNonText) : t;
        br_format_hhmm(br_iso_to_ms(jl_str(m, "created_at")), p->time_buf, sizeof p->time_buf);
    }
    b->pins_vm.items = b->pins;
    b->pins_vm.count = k;
    return &b->pins_vm;
}

int bridge_favorited(const bridge *b, const char *msg_id) {
    if (!b || !msg_id || !b->src.message_favorited) return -1;
    return b->src.message_favorited(b->src.core, msg_id);
}
bool bridge_favorite(bridge *b, const char *msg_id, bool on) {
    if (!b || b->blocked || !b->room[0] || !msg_id || !b->src.message_favorite || op_busy(b, OP_FAV, msg_id)) return false;
    cc_req r = b->src.message_favorite(b->src.core, b->room, msg_id, on);
    br_track_ids(b, r, OP_FAV, b->room, 1, on, &msg_id, 1);
    return r != 0;
}

void br_favs_free(bridge *b) {
    for (int i = 0; i < b->fav_npages; i++) br_bury(b, GV_DOC, b->fav_pages[i]);
    free(b->fav_pages);
    br_bury(b, GV_MEM, b->favs);
    b->fav_pages = NULL;
    b->favs = NULL;
    b->fav_npages = b->fav_n = b->fav_cap = b->fav_next = 0;
    memset(&b->favs_vm, 0, sizeof b->favs_vm);
}
static bool favs_fetch(bridge *b) {
    if (b->blocked || !b->src.favorites_load || b->fav_req) return false;
    b->fav_req = b->src.favorites_load(b->src.core, 50, b->fav_next);
    if (!b->fav_req) return false;
    br_track(b, b->fav_req, OP_FAVS);
    b->favs_vm.state = VM_LOAD_LOADING;
    return true;
}
void bridge_favorites_open(bridge *b) {
    if (!b) return;
    if (b->fav_req) bridge_cancel(b, b->fav_req);
    b->fav_req = 0;
    br_favs_free(b);
    favs_fetch(b);
}
bool bridge_favorites_more(bridge *b) { return b && b->favs_vm.has_more && favs_fetch(b); }
const vm_favs *bridge_favorites(const bridge *b) {
    static const vm_favs empty;
    return b ? &b->favs_vm : &empty;
}
static void favs_page(bridge *b, const cc_event *ev) {
    if (ev->req != b->fav_req) return;   /* 重新打开后旧的一页作废 */
    b->fav_req = 0;
    if (ev->kind != CC_EV_DONE) { b->favs_vm.state = VM_LOAD_FAILED; return; }
    jl_doc *d = jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0);
    const jl_val *o = jl_root(d);
    jl_doc **np = o ? realloc(b->fav_pages, sizeof(jl_doc *) * (size_t)(b->fav_npages + 1)) : NULL;
    if (!np) { jl_free(d); b->favs_vm.state = VM_LOAD_FAILED; return; }
    b->fav_pages = np;
    b->fav_pages[b->fav_npages++] = d;
    const jl_val *items = jl_get(o, "items");
    size_t n = jl_count(items);
    if (b->fav_n + (int)n > b->fav_cap) {
        int cap = b->fav_n + (int)n + 16;
        vm_fav *f = malloc(sizeof(vm_fav) * (size_t)cap);
        if (!f) { b->favs_vm.state = VM_LOAD_FAILED; return; }
        if (b->fav_n) memcpy(f, b->favs, sizeof(vm_fav) * (size_t)b->fav_n);
        br_bury(b, GV_MEM, b->favs);   /* 本帧可能还在用旧数组 */
        b->favs = f;
        b->fav_cap = cap;
    }
    int64_t now = br_now_ms_of(b);
    for (size_t i = 0; i < n; i++) {
        const jl_val *it = jl_at(items, i);
        if (!br_nz(jl_str(it, "message_id"))) continue;
        vm_fav *f = &b->favs[b->fav_n++];
        memset(f, 0, sizeof *f);
        f->message_id = jl_str(it, "message_id");
        f->room_id = jl_str(it, "room_id");
        const char *t = jl_str(it, "content");
        f->non_text = !br_nz(t);
        f->text = f->non_text ? TR(msgpinNonText) : t;
        bridge_day_label((int64_t)jl_num(it, "favorited_at_ms", 0), now, f->time_buf, sizeof f->time_buf);
    }
    b->fav_next = (int)jl_num(o, "next_offset", b->fav_next + (double)n);
    b->favs_vm.state = VM_LOAD_READY;
    b->favs_vm.items = b->favs;
    b->favs_vm.count = b->fav_n;
    b->favs_vm.has_more = jl_bool(o, "has_more", false);
    b->favs_vm.total = (int)jl_num(o, "total", b->fav_n);
}

int bridge_mention_all_allowed(bridge *b) {
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    if (!c) return 0;
    if (c->type != VM_ROOM_GROUP) return 1;
    int r = b->src.mention_all_allowed ? b->src.mention_all_allowed(b->src.core, b->room) : -1;
    if (r < 0) bridge_group_ensure(b);
    return r;
}

static void reads_free(bridge *b) {
    br_bury(b, GV_DOC, b->reads_doc);
    br_bury(b, GV_DOC, b->reads_mem_doc);
    br_bury(b, GV_MEM, b->readers);
    br_bury(b, GV_MEM, b->unread);
    b->reads_doc = b->reads_mem_doc = NULL;
    b->readers = NULL;
    b->unread = NULL;
    memset(&b->reads, 0, sizeof b->reads);
}
bool bridge_read_details(bridge *b, const char *msg_id) {
    if (!b || b->blocked || !b->room[0] || !msg_id || !b->src.read_details) return false;
    if (b->reads_req) bridge_cancel(b, b->reads_req);
    reads_free(b);
    snprintf(b->reads.msg_id, sizeof b->reads.msg_id, "%s", msg_id);
    b->reads_req = b->src.read_details(b->src.core, b->room, msg_id);
    br_track_ids(b, b->reads_req, OP_READS, b->room, 1, false, &msg_id, 1);
    b->reads.state = b->reads_req ? VM_LOAD_LOADING : VM_LOAD_FAILED;
    bridge_group_ensure(b);   /* 群的未读名单要成员 */
    return b->reads_req != 0;
}
const vm_reads *bridge_reads(bridge *b) {
    static const vm_reads empty;
    return b ? &b->reads : &empty;
}
/* 未读名单：群为成员里除本人与已读者之外的（成员没加载时先空着，群资料到了再算）；私聊为对方（没读时） */
static void reads_unread(bridge *b) {
    const vm_chat *c = bridge_current_chat(b);
    br_bury(b, GV_DOC, b->reads_mem_doc);
    br_bury(b, GV_MEM, b->unread);
    b->reads_mem_doc = NULL;
    b->unread = NULL;
    b->reads.nunread = 0;
    if (c && c->type == VM_ROOM_GROUP) {
        b->reads_mem_doc = br_get_doc(b, GJ_MEMBERS, b->room);
        if (b->reads_mem_doc)
            b->reads.nunread = br_parse_members(b, b->room, jl_root(b->reads_mem_doc), &b->unread, true, bridge_self_id(b), b->readers, b->reads.nreaders);
    } else if (c && c->type == VM_ROOM_PRIVATE && b->reads.nreaders == 0) {
        /* 会话行的字符串属于会话列表快照，快照换代就失效（T031 独立复核 H2）：连同条目拷进一块自己持有的内存 */
        const char *s[3] = { c->peer_id ? c->peer_id : c->id, c->name, c->username };
        size_t len[3], total = sizeof(vm_member);
        for (int i = 0; i < 3; i++) total += (len[i] = s[i] ? strlen(s[i]) + 1 : 0);
        b->unread = calloc(1, total);
        if (b->unread) {
            char *q = (char *)(b->unread + 1);
            const char *own[3] = { NULL, NULL, NULL };
            for (int i = 0; i < 3; i++)
                if (s[i]) {
                    memcpy(q, s[i], len[i]);
                    own[i] = q;
                    q += len[i];
                }
            b->unread[0] = (vm_member){ own[0], own[1], own[2], BRIDGE_ROLE_MEMBER, c->av };
            b->reads.nunread = 1;
        }
    }
    b->reads.unread = b->unread;
}
static void reads_result(bridge *b, const char *room, const char *msg_id, const cc_event *ev) {
    if (ev->req != b->reads_req) return;
    b->reads_req = 0;
    if (!br_same_str(room, b->room) || strcmp(msg_id ? msg_id : "", b->reads.msg_id) != 0) return;
    if (ev->kind != CC_EV_DONE) {
        b->reads.state = br_payload_fail(ev->payload_json) == CC_FAIL_CANCELLED ? VM_LOAD_NONE : VM_LOAD_FAILED;
        return;
    }
    b->reads_doc = jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0);
    const jl_val *o = jl_root(b->reads_doc);
    if (!o) { b->reads.state = VM_LOAD_FAILED; return; }
    b->reads.state = VM_LOAD_READY;
    b->reads.restricted = jl_bool(o, "restricted", false);
    b->reads.reason = br_nz(jl_str(o, "restricted_reason")) ? jl_str(o, "restricted_reason") : NULL;
    const jl_val *rs = jl_get(o, "readers");
    size_t n = jl_count(rs);
    b->readers = n ? calloc(n, sizeof(vm_reader)) : NULL;
    int k = 0;
    for (size_t i = 0; b->readers && i < n; i++) {
        const jl_val *r = jl_at(rs, i);
        const char *uid = jl_str(r, "user_id");
        if (!br_nz(uid)) continue;
        vm_reader *x = &b->readers[k++];
        x->user_id = uid;
        x->name = br_member_name(b, b->room, -1, uid, jl_str(r, "nickname"), jl_str(r, "username"), BRIDGE_ROLE_UNKNOWN);
        x->av = br_av_from_id(uid);
        x->approximate = jl_bool(r, "read_at_approximate", false);
        if (!x->approximate) br_format_hhmm((int64_t)jl_num(r, "read_at_ms", 0), x->time_buf, sizeof x->time_buf);
    }
    b->reads.readers = b->readers;
    b->reads.nreaders = k;
    reads_unread(b);
}

bool bridge_jump(bridge *b, const char *msg_id) {
    if (!b || !b->room[0] || !msg_id) return false;
    if (br_msg_by_id(b, msg_id)) return true;
    if (b->blocked || !b->src.jump) return false;
    cc_req r = b->src.jump(b->src.core, b->room, msg_id);
    br_track_ids(b, r, OP_JUMP, b->room, 1, false, &msg_id, 1);
    return r != 0;
}

/* 回应 / 置顶 / 收藏的失败与跳转的结果（换会话作废）：失败给提示；跳转另报成功（界面据此停止等待） */
static void extra_result(bridge *b, int kind, const char *room, bool on, const cc_event *ev, const char *msg_id) {
    if (!br_same_str(room, b->room)) return;
    bool ok = ev->kind == CC_EV_DONE;
    if (ok && kind != OP_JUMP) return;
    bridge_op_result r;
    memset(&r, 0, sizeof r);
    r.op = kind == OP_REACT ? BRIDGE_OP_REACT : kind == OP_PIN ? BRIDGE_OP_PIN : kind == OP_FAV ? BRIDGE_OP_FAVORITE : BRIDGE_OP_JUMP;
    r.req = ev->req;
    r.total = 1;
    r.on = on;
    snprintf(r.msg_id, sizeof r.msg_id, "%s", msg_id ? msg_id : "");
    snprintf(r.room, sizeof r.room, "%s", room);
    if (ok) {
        r.status = BRIDGE_RES_OK;
        r.done = 1;
    } else {
        jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
        const jl_val *o = jl_root(d);
        r.fail = d ? (int)jl_num(o, "fail", CC_FAIL_UNKNOWN) : CC_FAIL_UNKNOWN;
        r.http_status = (int)jl_num(o, "status", 0);
        r.code = (int)jl_num(o, "code", 0);
        br_copy_utf8(r.server_message, sizeof r.server_message, jl_str(o, "server_message"));
        jl_free(d);
        r.status = r.fail == CC_FAIL_CANCELLED ? BRIDGE_RES_CANCELLED : BRIDGE_RES_FAILED;
    }
    br_push_result(b, &r);
}

/* 换会话 / 离开会话：会话级的资料、媒体、置顶、已读详情作废（收藏列表是账号级的，保留） */
void br_room_extras_reset(bridge *b) {
    memset(b->mn_cache, 0, sizeof b->mn_cache);   /* 024：@名字 解析只属于原会话 */
    b->mn_next = 0;
    if (b->prof_req) bridge_cancel(b, b->prof_req);
    br_prof_free(b);
    br_media_reset(b);
    b->prof_room[0] = 0;
    b->prof_req = 0;
    b->prof_failed = false;
    if (b->reads_req) bridge_cancel(b, b->reads_req);
    b->reads_req = 0;
    reads_free(b);
    br_bury(b, GV_DOC, b->pins_doc);
    br_bury(b, GV_MEM, b->pins);
    b->pins_doc = NULL;
    b->pins = NULL;
    memset(&b->pins_vm, 0, sizeof b->pins_vm);
    b->pins_dirty = true;
    b->pres_room[0] = 0;
    /* 群资料加载的在途 / 失败只属于原会话（复核 M2）：切走会话立即取消在途请求，避免堵住新会话开房 */
    if (b->grp.req) bridge_cancel(b, b->grp.req);
    b->grp.room[0] = 0;
    b->grp.req = 0;
    b->grp.failed = false;
    b->grp.backoff = b->grp.retry_at = 0;
    /* 取消旧会话已发出但尚未返回的惰性回应加载，清空 room 防重开同房误减新会话 rx_inflight */
    for (int i = 0; i < b->nops; i++) {
        if (b->ops[i].kind == OP_RXLOAD && b->ops[i].req) {
            bridge_cancel(b, b->ops[i].req);
            b->ops[i].room[0] = 0;
        }
    }
    rx_reset(b);
}

/* 事件里属于资料 / T031 的部分（bridge_on_event 调用）：命令结果返回 true */
bool br_extras_on_result(bridge *b, int kind, const char *room, int total, bool leave, const cc_event *ev, char **ids, int nids) {
    const char *id = nids > 0 ? ids[0] : NULL;
    switch (kind) {
    case OP_GROUP:
        if (ev->req == b->grp.req) {
            b->grp.req = 0;
            b->grp.failed = ev->kind != CC_EV_DONE;
            if (b->grp.failed) {
                b->grp.backoff = b->grp.backoff <= 0 ? GRP_RETRY_MIN : b->grp.backoff * 2 > GRP_RETRY_MAX ? GRP_RETRY_MAX : b->grp.backoff * 2;
                b->grp.retry_at = b->now + b->grp.backoff;
            } else b->grp.backoff = 0;
        }
        if (br_same_str(room, b->room)) b->prof_dirty = true;
        return true;
    case OP_PROFILE:
        if (ev->req == b->prof_req) {
            b->prof_req = 0;
            b->prof_failed = ev->kind != CC_EV_DONE;
            b->prof_dirty = true;
        }
        return true;
    case OP_MEDIA:
        if (br_same_str(room, b->prof_room)) br_media_page(b, total, ev);
        return true;
    case OP_FAVS: favs_page(b, ev); return true;
    case OP_READS: reads_result(b, room, id, ev); return true;
    case OP_RXLOAD:
        if (br_same_str(room, b->room) && b->rx_inflight > 0) b->rx_inflight--;
        return true;
    case OP_REACT: case OP_PIN: case OP_FAV: case OP_JUMP:
        extra_result(b, kind, room, leave, ev, id);
        return true;
    default: return false;
    }
}

/* 资料 / 在线状态 / 群资料 / 置顶的缓存变了（req 0 的事件） */
void br_extras_on_change(bridge *b, const cc_event *ev) {
    const char *msg = ev->message ? ev->message : "";
    switch (ev->kind) {
    case CC_EV_PRESENCE: b->list_dirty = true; break;
    case CC_EV_USER_PROFILE: {
        const vm_chat *c = bridge_current_chat(b);
        if (c && c->peer_id && strcmp(c->peer_id, msg) == 0) b->prof_dirty = true;
        break;
    }
    case CC_EV_GROUP_INFO:
        if (b->room[0] && strcmp(msg, b->room) == 0) {
            b->prof_dirty = true;
            if (strcmp(b->grp.room, b->room) == 0) b->grp.failed = false;   /* 有了（或重拉成功）：以后角色 UNKNOWN 时允许再加载 */
            if (b->reads.state == VM_LOAD_READY && !b->reads.restricted) reads_unread(b);   /* 成员到了 / 变了：未读名单重算 */
        }
        break;
    case CC_EV_PINS:
        if (b->room[0] && strcmp(msg, b->room) == 0) b->pins_dirty = true;
        break;
    default: break;
    }
}
