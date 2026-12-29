/* 假核心：发送、引用、转发、撤回与删除、对方操作记录、编辑与草稿（022 T022/T023/T030）。 */
#include "fake_core_internal.h"

cc_req fki_s_send_text(void *core, const char *room, const char *text) {
    fake_core *fk = core;
    fk->text_calls++;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || c->peer_deleted || !text || fk->send_ck != CC_SEND_OK) return 0;   /* FR-027：同核心，不受理也不保留 */
    while (*text == ' ') text++;
    if (!*text) return 0;
    if (fk->fail_send > 0) { /* 模拟核心不受理（返回 0） */
        fk->fail_send--;
        return 0;
    }
    fk_msg *m = fki_push_new_msg(fk, c);
    if (!m) return 0;
    m->content = fki_pool_strdup(fk, text);
    m->sender_id = fk->self_id;
    m->delivery = CC_DELIVERY_SENDING;
    m->status_at = fk->now + fk->sent_after;
    if (fk->fail_deliver > 0) { /* 发出后状态推进时变成失败（列表行 last_delivery FAILED） */
        fk->fail_deliver--;
        m->will_fail = true;
    } else if (fk->fail_txt > 0) {
        fk->fail_txt--;
        m->will_fail = true;
        m->fail_code = fk->fail_txt_kind;
        m->fail_status = fk->fail_txt_status;
    }
    fki_set_last(c, m, NULL);
    c->last_status_ui = VM_ST_NONE;
    if (c->room_type != CC_ROOM_FAVORITE) {
        /* 只模拟一个待回复的会话：后发的覆盖前一个（与原型一致） */
        if (fk->reply_chat >= 0) fk->chats[fk->reply_chat].typing = false;
        fk->reply_chat = (int)(c - fk->chats);
        fk->reply_at = fk->now + fk->reply_delay;
        c->typing = true;
    }
    m->send_req = ++fk->next_req;   /* 状态推进时推 DONE / FAILED（同核心；转发的附言按它汇总） */
    fki_touch_tl(fk, c);
    fki_touch_list(fk);
    return m->send_req;
}
cc_req fki_s_retry(void *core, const char *room, const char *id) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    fk_msg *m = fki_find_msg(c, id);
    if (!m || (m->delivery != CC_DELIVERY_FAILED && m->delivery != CC_DELIVERY_UNCERTAIN)) return 0;
    m->delivery = CC_DELIVERY_SENDING;
    m->status_at = fk->now + fk->sent_after;
    m->will_fail = false;
    cc_req req = ++fk->next_req;   /* 同核心 cc_send_retry：新的请求号，结果事件按它推 */
    if (m->up_n > 0 && fki_up_restart(fk, c, m, req)) m->status_at = 0;   /* 附件还没传完：重新上传（同核心：重发从上传开始） */
    else m->send_req = req;   /* 文字、贴纸等同样按新请求号推结果（T033/T034 复核：重发的贴纸要能认出结果） */
    c->fix_delivery = CC_DELIVERY_SENT;   /* 之后以消息自己的状态为准 */
    fki_touch_tl(fk, c);
    if (m == &c->msgs[c->n - 1]) fki_touch_list(fk);   /* 列表行 last_delivery 变成发送中 */
    return req;
}

/* 022 T030：引用回复（同 s_send_text，另记被引用消息的快照）与转发（复制来源消息的正文、类型、部件，记 forward_message）。
 * 状态推进到已发出 / 失败时按请求号推 DONE / FAILED（同核心 cc_send_message 的结果事件） */
static const char *msg_type_of(const fk_msg *m) {
    const char *t = m->node ? jl_str(m->node, "message_type") : m->type_raw;
    return t ? t : "text";
}
static const char *nick_of(const fake_core *fk, const fk_chat *c, const fk_msg *m) {
    if (m->sender_nickname) return m->sender_nickname;
    if (m->sender_id && fk->self_id && strcmp(m->sender_id, fk->self_id) == 0) return fk->self_name;
    return c->room_type == CC_ROOM_PRIVATE ? jl_str(c->node, "friend_nickname") : NULL;
}
cc_req fki_s_send_quoted(void *core, const char *room, const char *text, const char *quoted_id) {
    fake_core *fk = core;
    fk->quote_calls++;
    fk_chat *c = fki_find_chat(fk, room);
    fk_msg *q = fki_find_msg(c, quoted_id);
    /* 被引用的不在了：同真实核心照常受理，服务端裁决后异步以 400 失败（42201，带服务端说明） */
    bool gone = quoted_id && (!q || q->deleted);
    if (gone) q = NULL;
    /* 先记快照：发送会给消息数组扩容，q 之后可能失效 */
    const char *qid = q ? q->id : NULL, *qs = q ? q->sender_id : NULL, *qn = q ? nick_of(fk, c, q) : NULL;
    const char *qt = q ? msg_type_of(q) : NULL, *qc = q ? q->content : NULL;
    cc_req r = fki_s_send_text(core, room, text);
    if (!r) return 0;
    fk_msg *m = &c->msgs[c->n - 1];
    m->q_id = qid;
    m->q_sender_id = qs;
    m->q_sender_nick = qn;
    m->q_type = qt;
    m->q_content = qc;
    if (gone) {
        m->q_id = fki_pool_strdup(fk, quoted_id);
        m->will_fail = true;
        m->fail_code = CC_FAIL_UNKNOWN;
        m->fail_status = 400;
        m->fail_api_code = 42201;
        m->fail_msg = "引用的消息已被删除";
    }
    fki_touch_tl(fk, c);
    return r;
}
cc_req fki_s_send_text_lid(void *core, const char *room, const char *text, char *lid, size_t cap) {
    fake_core *fk = core;
    cc_req r = fki_s_send_text(core, room, text);
    fk_chat *c = fki_find_chat(fk, room);
    if (r && lid && cap) snprintf(lid, cap, "%s", c->msgs[c->n - 1].id);
    return r;
}
int fki_s_e2ee_active(void *core) { return ((fake_core *)core)->e2ee; }
int fki_s_send_check(void *core, const char *room) {
    fake_core *fk = core;
    return fki_find_chat(fk, room) ? fk->send_ck : CC_SEND_DENY_NO_SESSION;
}
void fake_core_set_send_check(fake_core *fk, int v, bool sync_fixes) {
    if (!fk) return;
    fk->send_ck = v;
    fk->sync_fixes_mode = sync_fixes;
    fki_push_event(fk, 0, CC_EV_CHAT_SETTINGS, "{}");   /* 同真实核心：取到设置后推 */
}
void fake_core_push_synced(fake_core *fk, int code) {
    if (fk) fki_push_event_ex(fk, 0, CC_EV_CHATS_SYNCED, code, "", "{}");
}
int fake_core_sync_calls(const fake_core *fk) { return fk ? fk->sync_calls : 0; }
cc_req fki_s_send_forward(void *core, const char *room, const char *id, const char *from, char *lid, size_t cap) {
    fake_core *fk = core;
    fk->fwd_calls++;
    fk_chat *c = fki_find_chat(fk, room), *src = fki_find_chat(fk, from);
    fk_msg *s = fki_find_msg(src, id);
    if (!c || c->removed || c->peer_deleted || !s || s->deleted || s->delivery != CC_DELIVERY_SENT) return 0;
    const char *content = s->content, *type = msg_type_of(s), *sid = s->sender_id, *nick = nick_of(fk, src, s);
    const jl_val *parts = s->node ? jl_get(s->node, "parts") : s->parts;
    const char *fid = s->fwd_id ? s->fwd_id : s->id;   /* 转发的再转发：来源仍是原消息 */
    const char *froom = s->fwd_id ? s->fwd_room : src->room_id;
    if (s->fwd_id) { sid = s->fwd_sender_id; nick = s->fwd_sender_nick; }
    fk_msg *m = fki_push_new_msg(fk, c);   /* 之后 s 可能失效（转发到同一会话时扩容） */
    if (!m) return 0;
    m->content = content;
    m->type_raw = strcmp(type, "text") == 0 ? NULL : type;
    m->parts = parts;
    m->fwd_id = fid;
    m->fwd_room = froom;
    m->fwd_sender_id = sid;
    m->fwd_sender_nick = nick;
    m->sender_id = fk->self_id;
    m->delivery = CC_DELIVERY_SENDING;
    m->status_at = fk->now + fk->sent_after;
    if (fk->fail_fwd > 0) {
        fk->fail_fwd--;
        m->will_fail = true;
        m->fail_code = fk->fail_fwd_kind;
        m->fail_status = fk->fail_fwd_status;
        m->fail_sess = fk->fail_fwd_kind == CC_FAIL_CANCELLED && fk->fail_fwd_status < 0;
        if (m->fail_sess) m->fail_status = 0;
    }
    if (lid && cap) snprintf(lid, cap, "%s", m->id);
    fki_set_last(c, m, NULL);
    c->last_status_ui = VM_ST_NONE;
    m->send_req = ++fk->next_req;
    fki_touch_tl(fk, c);
    fki_touch_list(fk);
    return m->send_req;
}


/* ------------------------------------------------------------------ 撤回、删除、对方操作记录（022 T030） */

int fki_s_deleted_kind(void *core, const cc_message *m) {
    fake_core *fk = core;
    return bridge_deleted_kind(m, fk->ent_view_recalled, fk->ent_peer_history);
}

cc_req fki_s_peer_events_load(void *core, const char *room) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || c->room_type != CC_ROOM_PRIVATE) return 0;
    cc_req req = ++fk->next_req;
    if (fk->ent_peer_history && !c->peer_loaded) { /* 同核心：未开通不请求；内容变化时推 CC_EV_PEER_EVENTS */
        c->peer_loaded = true;
        if (c->peer_notice) fki_push_event_ex(fk, 0, CC_EV_PEER_EVENTS, 0, c->room_id, "");
    }
    return fki_push_event(fk, req, CC_EV_DONE, "{}");
}

int fki_s_peer_events_get(void *core, const char *room, char *buf, size_t cap) {
    fake_core *fk = core;
    fk_chat *c = fki_find_chat(fk, room);
    if (cap) buf[0] = 0;
    if (!c || !fk->ent_peer_history || !c->peer_loaded) return 0;
    int n = snprintf(buf, cap, "{\"room_id\":\"%s\",\"events\":[],\"removed_by_peer\":%s,\"notice\":%s%s%s}", c->room_id,
                     c->peer_notice && strcmp(c->peer_notice, "friend_removed") == 0 ? "true" : "false", c->peer_notice ? "\"" : "",
                     c->peer_notice ? c->peer_notice : "null", c->peer_notice ? "\"" : "");
    if (n < 0 || (size_t)n >= cap) {
        if (cap) buf[0] = 0;
        return CC_ERR_TOO_BIG;
    }
    return n;
}

enum { MOP_RECALL = 1, MOP_HIDE = 2, MOP_CHAT_DEL = 3 };

static cc_req queue_mop(fake_core *fk, int kind, fk_chat *c, const char *const *ids, size_t n, bool both, bool leave) {
    fk->mop_calls++;
    if (!c || fk->nmops >= (int)(sizeof fk->mops / sizeof fk->mops[0])) return 0;
    const char **cp = NULL;
    if (n) {
        cp = fki_pool_alloc(fk, sizeof(char *) * n);
        if (!cp) return 0;
        for (size_t i = 0; i < n; i++) cp[i] = fki_pool_strdup(fk, ids[i]);
    }
    cc_req req = ++fk->next_req;
    fk->mops[fk->nmops].req = req;
    fk->mops[fk->nmops].kind = kind;
    fk->mops[fk->nmops].chat = (int)(c - fk->chats);
    fk->mops[fk->nmops].ids = cp;
    fk->mops[fk->nmops].n = (int)n;
    fk->mops[fk->nmops].both = both;
    fk->mops[fk->nmops].leave = leave;
    fk->mops[fk->nmops].at = fk->now + fk->op_delay;
    fk->nmops++;
    return req;
}

cc_req fki_s_msg_recall(void *core, const char *room, const char *const *ids, size_t n) {
    fake_core *fk = core;
    if (!ids || n == 0 || n > CC_MSG_DELETE_MAX) return 0;
    return queue_mop(fk, MOP_RECALL, fki_find_chat(fk, room), ids, n, false, false);
}
cc_req fki_s_msg_hide(void *core, const char *room, const char *const *ids, size_t n) {
    fake_core *fk = core;
    if (!ids || n == 0 || n > CC_MSG_DELETE_MAX) return 0;
    return queue_mop(fk, MOP_HIDE, fki_find_chat(fk, room), ids, n, false, false);
}
cc_req fki_s_chat_delete(void *core, const char *room, bool for_both, bool leave_group) {
    fake_core *fk = core;
    fk->del_calls++;
    fk->del_both = for_both;
    return queue_mop(fk, MOP_CHAT_DEL, fki_find_chat(fk, room), NULL, 0, for_both, leave_group);
}

static void remove_msg(fk_chat *c, fk_msg *m) {
    int i = (int)(m - c->msgs);
    bool was_last = c->has_last && c->last.id && m->id && strcmp(c->last.id, m->id) == 0;
    memmove(&c->msgs[i], &c->msgs[i + 1], sizeof(fk_msg) * (size_t)(c->n - i - 1));
    c->n--;
    if (i < c->start) c->start--;
    if (was_last) {   /* 列表预览换成新的最后一条（同核心整表对账后的结果） */
        if (c->n > 0) fki_set_last(c, &c->msgs[c->n - 1], c->msgs[c->n - 1].sender_nickname);
        else c->has_last = false;
    }
}

/* 撤回一条：返回 NULL 表示成功，否则为 skipped 的 reason（同服务端批量撤回） */
static const char *recall_one(fake_core *fk, fk_chat *c, const char *id) {
    fk_msg *m = fki_find_msg(c, id);
    if (!m) return "not_found";
    if (m->deleted) return "already_deleted";
    bool own = m->sender_id && fk->self_id && strcmp(m->sender_id, fk->self_id) == 0;
    if (!own) {
        if (c->role == BRIDGE_ROLE_ADMIN && c->owner_id && m->sender_id && strcmp(c->owner_id, m->sender_id) == 0) return "owner_message";
        if (c->role != BRIDGE_ROLE_OWNER && c->role != BRIDGE_ROLE_ADMIN) return "forbidden";
    }
    m->deleted = true;
    m->del_reason = own ? CC_DEL_RECALLED : CC_DEL_RECALLED_BY_ADMIN;
    m->by_admin = !own;
    m->nreact = 0;
    m->pinned = false;
    if (!own || !fk->ent_view_recalled) m->content = "";   /* 未开通保留：核心去掉原文；管理员撤回一律不保留 */
    return NULL;
}

static void sb_ids(sb *b, const char *key, const char *const *ids, int n, bool *any) {
    fki_sb_key(b, any, key);
    fki_sb_put(b, "[");
    for (int i = 0; i < n; i++) {
        if (i) fki_sb_put(b, ",");
        fki_sb_qstr(b, ids[i]);
    }
    fki_sb_put(b, "]");
}

/* 完成一次撤回 / 删除：注入失败时只让前 fail_apply 条生效，并在失败 payload 里列出（同核心） */
static void finish_mop(fake_core *fk, int k) {
    fk_chat *c = &fk->chats[fk->mops[k].chat];
    int kind = fk->mops[k].kind, n = fk->mops[k].n;
    const char **ids = fk->mops[k].ids;
    bool fail = fk->fail_mops > 0;
    int limit = fail ? fk->fail_apply : n;
    if (fail) fk->fail_mops--;
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "{");
    if (fail) {
        static const char *const KIND[] = { "none", "offline", "timeout", "cancelled", "unauthorized", "forbidden", "not_found", "server" };
        int fk_kind = fk->fail_kind >= 0 && fk->fail_kind < 8 ? fk->fail_kind : CC_FAIL_OFFLINE;
        fki_kv_int(&b, &any, "fail", fk_kind);
        fki_kv_str(&b, &any, "kind", KIND[fk_kind]);
        fki_kv_int(&b, &any, "status", fk_kind == CC_FAIL_FORBIDDEN ? 403 : fk_kind == CC_FAIL_SERVER ? 500 : 0);
        fki_sb_key(&b, &any, "code");
        fki_sb_put(&b, "null");
    }
    fki_kv_str(&b, &any, "room_id", c->room_id);
    const char **ok = n ? calloc((size_t)n, sizeof(char *)) : NULL;
    int nok = 0;
    if (kind == MOP_RECALL) {
        const char **skip_id = n ? calloc((size_t)n, sizeof(char *)) : NULL, **skip_why = n ? calloc((size_t)n, sizeof(char *)) : NULL;
        int nskip = 0;
        for (int i = 0; i < n && nok < limit; i++) {
            const char *why = recall_one(fk, c, ids[i]);
            if (!why) ok[nok++] = ids[i];
            else if (skip_id && skip_why) { skip_id[nskip] = ids[i]; skip_why[nskip++] = why; }
        }
        sb_ids(&b, "recalled_ids", ok, nok, &any);
        if (!fail) {
            fki_sb_key(&b, &any, "skipped");
            fki_sb_put(&b, "[");
            for (int i = 0; i < nskip; i++) {
                bool a2 = false;
                fki_sb_put(&b, i ? ",{" : "{");
                fki_kv_str(&b, &a2, "id", skip_id[i]);
                fki_kv_str(&b, &a2, "reason", skip_why[i]);
                fki_sb_put(&b, "}");
            }
            fki_sb_put(&b, "]");
        }
        free(skip_id);
        free(skip_why);
    } else if (kind == MOP_HIDE) {
        const char **skipped = n ? calloc((size_t)n, sizeof(char *)) : NULL;
        int nsk = 0;
        for (int i = 0; i < n && nok + nsk < limit; i++) {
            fk_msg *m = fki_find_msg(c, ids[i]);
            if (!m) { if (skipped) skipped[nsk++] = ids[i]; continue; }
            ok[nok++] = ids[i];   /* ids 来自 pool，删掉消息后仍有效 */
            remove_msg(c, m);
        }
        sb_ids(&b, "hidden_ids", ok, nok, &any);
        if (!fail) {
            sb_ids(&b, "skipped_ids", skipped, nsk, &any);
            fki_kv_bool(&b, &any, "local_only", fk->relay_only);
        }
        free(skipped);
    } else if (!fail) {
        c->removed = true;
        fki_kv_str(&b, &any, "deleted_at", "2026-11-20T15:00:00Z");
        fki_kv_bool(&b, &any, "for_both", fk->mops[k].both);
        fki_kv_bool(&b, &any, "left_group", fk->mops[k].leave);
        fki_kv_int(&b, &any, "deleted_count", c->n);
    }
    free(ok);
    fki_sb_put(&b, "}");
    if (!b.oom) fki_push_event_ex(fk, fk->mops[k].req, fail ? CC_EV_FAILED : CC_EV_DONE, fail ? CC_ERR_NETWORK : 0, "", b.p);
    free(b.p);
    fki_touch_tl(fk, c);
    fki_touch_list(fk);
    fk->mops[k] = fk->mops[--fk->nmops];
}

double fki_tick_mops(fake_core *fk, double now) {
    double next = -1;
    for (int k = 0; k < fk->nmops;) {
        if (now < fk->mops[k].at) {
            double d = fk->mops[k].at - now;
            if (next < 0 || d < next) next = d;
            k++;
            continue;
        }
        finish_mop(fk, k);   /* 与末尾交换后，k 处是下一个 */
    }
    return next;
}

void fake_core_fail_msg_ops(fake_core *fk, int n, int fail_kind, int apply_first) {
    if (!fk) return;
    fk->fail_mops = n;
    fk->fail_kind = fail_kind;
    fk->fail_apply = apply_first;
}
int fake_core_read_all_calls(const fake_core *fk) { return fk ? fk->read_all_calls : 0; }
int fake_core_msg_op_calls(const fake_core *fk) { return fk ? fk->mop_calls : 0; }
bool fake_core_chat_removed(const fake_core *fk, const char *room) {
    const fk_chat *c = fk ? fki_find_chat((fake_core *)fk, room) : NULL;
    return c && c->removed;
}
bool fake_core_msg_state(const fake_core *fk, const char *room, const char *id, bool *deleted, int *reason) {
    fk_msg *m = fk ? fki_find_msg(fki_find_chat((fake_core *)fk, room), id) : NULL;
    if (!m) return false;
    if (deleted) *deleted = m->deleted;
    if (reason) *reason = m->del_reason;
    return true;
}

/* 列表操作的撤回、向前翻页的完成；返回距下一个定时点的秒数，没有为负数 */
/* ------------------------------------------------------------------ 编辑与草稿（022 T030） */

static bool is_blank(const char *t) {
    for (; t && *t; t++)
        if (*t != ' ' && *t != '\t' && *t != '\n' && *t != '\r') return false;
    return true;
}

/* 同核心 cc_msg_edit_check（假核心按夹具：本人、已发出、未删除、纯文本、非加密、非 relay_only、非空） */
int fki_s_edit_check(void *core, const cc_timeline_item *it) {
    fake_core *fk = core;
    if (!it || !fk->self_id) return CC_EDIT_DENY_NO_SESSION;
    if (fk->send_ck == CC_SEND_DENY_MODE_UNKNOWN) return CC_EDIT_DENY_MODE_UNKNOWN;   /* FR-027 */
    const cc_message *m = &it->msg;
    if (!m->sender_id || strcmp(m->sender_id, fk->self_id) != 0) return CC_EDIT_DENY_NOT_OWN;
    /* 假核心发出后不换服务端 id（真实核心会换）：本地 id 的行以 delivery 为准 */
    if (it->delivery != CC_DELIVERY_SENT || !m->id) return CC_EDIT_DENY_NOT_SENT;
    if (m->is_deleted) return CC_EDIT_DENY_DELETED;
    if (m->type != CC_MSG_TEXT || m->part_count > 0) return CC_EDIT_DENY_TYPE;
    if (m->encrypted_content) return CC_EDIT_DENY_ENCRYPTED;
    if (fk->relay_only) return CC_EDIT_DENY_RELAY_ONLY;
    if (is_blank(m->content)) return CC_EDIT_DENY_EMPTY;
    return CC_EDIT_OK;
}

const cc_timeline_item *fki_s_last_editable(void *core, const cc_timeline_view *v) {
    for (size_t i = v ? v->count : 0; i-- > 0;)
        if (fki_s_edit_check(core, &v->items[i]) == CC_EDIT_OK) return &v->items[i];
    return NULL;
}

static void edit_done_payload(sb *b, const fk_chat *c, const char *id, bool unchanged, const char *content) {
    bool any = false;
    fki_sb_put(b, "{");
    fki_kv_str(b, &any, "room_id", c->room_id);
    fki_kv_str(b, &any, "message_id", id);
    fki_kv_bool(b, &any, "unchanged", unchanged);
    fki_kv_str(b, &any, "content", content);
    fki_sb_key(b, &any, "edited_at");
    fki_sb_put(b, "null}");
}

static bool same_str(const char *a, const char *b) { return (!a || !a[0]) ? (!b || !b[0]) : (b && !strcmp(a, b)); }
cc_req fki_s_msg_edit(void *core, const char *room, const char *id, const char *text, const char *original_text) {
    fake_core *fk = core;
    fk->edit_calls++;
    fk_chat *c = fki_find_chat(fk, room);
    fk_msg *lm = fki_find_msg(c, id);
    if (!c || !id || !id[0] || !text || (strncmp(id, "local-", 6) == 0 && (!lm || lm->delivery != CC_DELIVERY_SENT))) return 0;
    while (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r') text++;
    size_t n = strlen(text);
    while (n > 0 && (text[n - 1] == ' ' || text[n - 1] == '\t' || text[n - 1] == '\n' || text[n - 1] == '\r')) n--;
    if (n == 0 || n > CC_MSG_EDIT_MAX) return 0;   /* 同核心：去空白后为空或超长不受理 */
    char *t = fki_pool_alloc(fk, n + 1);
    if (!t) return 0;
    memcpy(t, text, n);
    t[n] = 0;
    fk_msg *m = fki_find_msg(c, id);
    cc_req req = ++fk->next_req;
    if (m && m->content && strcmp(m->content, t) == 0 && same_str(m->orig, original_text) && fk->fail_edits == 0) { /* 正文没变：不发请求，直接 DONE unchanged */
        sb b = { 0 };
        edit_done_payload(&b, c, id, true, t);
        if (!b.oom) fki_push_event(fk, req, CC_EV_DONE, b.p);
        free(b.p);
        return req;
    }
    if (fk->nedits == (int)(sizeof fk->edits / sizeof fk->edits[0])) return 0;
    fk->edits[fk->nedits].req = req;
    fk->edits[fk->nedits].chat = (int)(c - fk->chats);
    fk->edits[fk->nedits].id = fki_pool_strdup(fk, id);
    fk->edits[fk->nedits].text = t;
    fk->edits[fk->nedits].orig = original_text && original_text[0] ? fki_pool_strdup(fk, original_text) : NULL;
    fk->edits[fk->nedits].at = fk->now + fk->op_delay;
    fk->nedits++;
    return req;
}

double fki_tick_edits(fake_core *fk, double now) {
    double next = -1;
    for (int k = 0; k < fk->nedits;) {
        if (now < fk->edits[k].at) {
            double d = fk->edits[k].at - now;
            if (next < 0 || d < next) next = d;
            k++;
            continue;
        }
        fk_chat *c = &fk->chats[fk->edits[k].chat];
        fk_msg *m = fki_find_msg(c, fk->edits[k].id);
        cc_req req = fk->edits[k].req;
        sb b = { 0 };
        if (fk->fail_edits > 0 || !m || m->deleted) {
            int fail = CC_FAIL_UNKNOWN, status = 400, code = 42201;
            const char *msg = "";
            if (fk->fail_edits > 0) {
                fk->fail_edits--;
                fail = fk->fail_edit_kind;
                status = fk->fail_edit_status;
                code = fk->fail_edit_code;
                msg = fk->fail_edit_msg;
            }
            bool any = false;
            fki_sb_put(&b, "{");
            fki_kv_int(&b, &any, "fail", fail);
            fki_kv_str(&b, &any, "kind", fail == CC_FAIL_FORBIDDEN ? "forbidden" : fail == CC_FAIL_OFFLINE ? "offline" : "unknown");
            fki_kv_int(&b, &any, "status", status);
            fki_sb_key(&b, &any, "code");
            if (code) {
                char num[24];
                snprintf(num, sizeof num, "%d", code);
                fki_sb_put(&b, num);
            } else fki_sb_put(&b, "null");
            fki_kv_str(&b, &any, "server_message", msg);
            fki_sb_put(&b, "}");
            if (!b.oom) fki_push_event_ex(fk, req, CC_EV_FAILED, CC_ERR_NETWORK, "", b.p);
        } else {
            m->content = fk->edits[k].text;
            m->orig = fk->edits[k].orig;   /* 同服务端：编辑请求没带原文就是清空 */
            m->edited = true;
            fki_touch_tl(fk, c);
            if (c->has_last && c->last.id && strcmp(c->last.id, m->id) == 0) { /* 末条：列表预览同改（同核心） */
                c->last.content = m->content;
                fki_touch_list(fk);
            }
            edit_done_payload(&b, c, m->id, false, m->content);
            if (!b.oom) fki_push_event(fk, req, CC_EV_DONE, b.p);
        }
        free(b.p);
        memmove(&fk->edits[k], &fk->edits[k + 1], sizeof fk->edits[0] * (size_t)(fk->nedits - k - 1));
        fk->nedits--;
    }
    return next;
}

/* 同 cc_cancel：在途的编辑取消（不生效），推 FAILED cancelled；没有这个请求返回 false */
bool fki_s_cancel(void *core, cc_req req) {
    fake_core *fk = core;
    fk->cancel_calls++;
    if (fki_att_cancel(fk, req)) return true;
    for (int k = 0; k < fk->nedits; k++) {
        if (fk->edits[k].req != req) continue;
        memmove(&fk->edits[k], &fk->edits[k + 1], sizeof fk->edits[0] * (size_t)(fk->nedits - k - 1));
        fk->nedits--;
        fki_push_event_ex(fk, req, CC_EV_FAILED, CC_ERR_NETWORK, "", "{\"fail\":3,\"kind\":\"cancelled\"}");
        return true;
    }
    return false;
}
int fake_core_cancel_calls(const fake_core *fk) { return fk ? fk->cancel_calls : 0; }
void fake_core_set_op_delay(fake_core *fk, double seconds) { if (fk) fk->op_delay = seconds; }

bool fake_core_remote_edit(fake_core *fk, const char *room, const char *id, const char *text) {
    fk_chat *c = fk ? fki_find_chat(fk, room) : NULL;
    fk_msg *m = fki_find_msg(c, id);
    if (!m || !text) return false;
    m->content = fki_pool_strdup(fk, text);
    m->edited = true;
    fki_touch_tl(fk, c);
    if (c->has_last && c->last.id && strcmp(c->last.id, m->id) == 0) {
        c->last.content = m->content;
        fki_touch_list(fk);
    }
    return true;
}

bool fake_core_remote_delete(fake_core *fk, const char *room, const char *id, int reason) {
    fk_chat *c = fk ? fki_find_chat(fk, room) : NULL;
    fk_msg *m = fki_find_msg(c, id);
    if (!m) return false;
    if (reason < 0) remove_msg(c, m);   /* 本机“仅自己删除”（别的设备同步过来）：行消失 */
    else {
        m->deleted = true;
        m->del_reason = reason;
        m->nreact = 0;
    m->pinned = false;
        if (!fk->ent_view_recalled) m->content = "";   /* 有保留权益时留原文（保留占位） */
    }
    fki_touch_tl(fk, c);
    fki_touch_list(fk);
    return true;
}

void fake_core_fail_edits(fake_core *fk, int n, int fail_kind, int http_status, int code, const char *server_message) {
    if (!fk) return;
    fk->fail_edits = n;
    fk->fail_edit_kind = fail_kind;
    fk->fail_edit_status = http_status;
    fk->fail_edit_code = code;
    snprintf(fk->fail_edit_msg, sizeof fk->fail_edit_msg, "%s", server_message ? server_message : "");
}
int fake_core_edit_calls(const fake_core *fk) { return fk ? fk->edit_calls : 0; }
bool fake_core_msg_text(const fake_core *fk, const char *room, const char *id, const char **text, bool *edited) {
    fk_msg *m = fk ? fki_find_msg(fki_find_chat((fake_core *)fk, room), id) : NULL;
    if (!m) return false;
    if (text) *text = m->content;
    if (edited) *edited = m->edited;
    return true;
}

int fki_s_draft_get(void *core, const char *room, char *buf, size_t cap, uint64_t *epoch) {
    fake_core *fk = core;
    if (epoch) *epoch = fk->draft_epoch;
    if (!buf || !cap || !room || !room[0]) return CC_ERR_INVALID;
    buf[0] = 0;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || !c->draft) return 0;
    size_t n = strlen(c->draft);
    if (n + 1 > cap) return CC_ERR_TOO_BIG;
    memcpy(buf, c->draft, n + 1);
    return (int)n;
}

/* 同核心 cc_draft_set：代次不符 ABORTED 不写；空白等于删除；摘要变了才重新发布会话列表 */
int fki_s_draft_set(void *core, uint64_t epoch, const char *room, const char *text) {
    fake_core *fk = core;
    fk->draft_calls++;
    if (!room || !room[0]) return CC_ERR_INVALID;
    if (epoch != fk->draft_epoch) return CC_ERR_ABORTED;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c) return CC_ERR_INVALID;
    if (text && strlen(text) > CC_DRAFT_MAX) return CC_ERR_TOO_BIG;
    char was[CC_VIEW_DRAFT_PREVIEW + 1], now[CC_VIEW_DRAFT_PREVIEW + 1];
    bridge_draft_summary(c->draft, was, sizeof was);
    if (!text || is_blank(text)) {
        free(c->draft);
        c->draft = NULL;
    } else {
        if (c->draft && strcmp(c->draft, text) == 0) return 0;
        size_t n = strlen(text);
        char *t = malloc(n + 1);
        if (!t) return CC_ERR_NOMEM;
        memcpy(t, text, n + 1);
        free(c->draft);
        c->draft = t;
    }
    bridge_draft_summary(c->draft, now, sizeof now);
    if (strcmp(was, now) != 0) fki_touch_list(fk);
    return 0;
}

void fake_core_bump_draft_epoch(fake_core *fk) { if (fk) fk->draft_epoch++; }
uint64_t fake_core_draft_epoch(const fake_core *fk) { return fk ? fk->draft_epoch : 0; }
const char *fake_core_draft(const fake_core *fk, const char *room) {
    const fk_chat *c = fk ? fki_find_chat((fake_core *)fk, room) : NULL;
    return c ? c->draft : NULL;
}
int fake_core_draft_calls(const fake_core *fk) { return fk ? fk->draft_calls : 0; }

/* D14 正在输入：只记录调用（真实核心的节流与收尾由核心单测覆盖）；对方“正在输入”由自动回复模拟（c->typing） */
static void typing_log(fake_core *fk, const char *fmt, const char *room, int v) {
    if (fk->typing_nlog < 16) snprintf(fk->typing_log[fk->typing_nlog++], sizeof fk->typing_log[0], fmt, room ? room : "*", v);
}
void fki_s_typing_input(void *core, const char *room, bool has_text) { typing_log(core, "in:%s:%d", room, has_text ? 1 : 0); }
void fki_s_typing_stop(void *core, const char *room) { typing_log(core, "stop:%s", room, 0); }
int fki_s_typing_users(void *core, const char *room, size_t n, char *buf, size_t cap) {
    fake_core *fk = core;
    fk_chat *c = room ? fki_find_chat(fk, room) : NULL;
    const char *uid = !c || !c->typing ? NULL : c->room_type == CC_ROOM_GROUP ? fk->grp_sender_id : c->friend_user_id;
    int rc = uid && n ? 1 : 0;
    int w = snprintf(buf, cap, rc ? "[\"%s\"]" : "[]", uid ? uid : "");
    return w < 0 || (size_t)w >= cap ? CC_ERR_TOO_BIG : rc;
}
int fake_core_typing_count(const fake_core *fk) { return fk ? fk->typing_nlog : 0; }
const char *fake_core_typing_at(const fake_core *fk, int i) { return fk && i >= 0 && i < fk->typing_nlog ? fk->typing_log[i] : NULL; }
void fake_core_fail_delivery(fake_core *fk, int n) { if (fk) fk->fail_deliver = n; }
void fake_core_fail_forward(fake_core *fk, int n, int fail_kind, int http_status) {
    if (!fk) return;
    fk->fail_fwd = n;
    fk->fail_fwd_kind = fail_kind;
    fk->fail_fwd_status = http_status;
}
void fake_core_fail_text(fake_core *fk, int n, int fail_kind, int http_status) {
    if (!fk) return;
    fk->fail_txt = n;
    fk->fail_txt_kind = fail_kind;
    fk->fail_txt_status = http_status;
}
void fake_core_set_e2ee(fake_core *fk, bool on) { if (fk) fk->e2ee = on ? 1 : 0; }
int fake_core_text_calls(const fake_core *fk) { return fk ? fk->text_calls : 0; }
int fake_core_forward_calls(const fake_core *fk) { return fk ? fk->fwd_calls : 0; }
int fake_core_quote_calls(const fake_core *fk) { return fk ? fk->quote_calls : 0; }
bool fake_core_msg_forward(const fake_core *fk, const char *room, const char *id, const char **fwd_id, const char **quoted_id) {
    fk_msg *m = fk ? fki_find_msg(fki_find_chat((fake_core *)fk, room), id) : NULL;
    if (!m) return false;
    if (fwd_id) *fwd_id = m->fwd_id;
    if (quoted_id) *quoted_id = m->q_id;
    return true;
}
int fake_core_msg_count(const fake_core *fk, const char *room) {
    const fk_chat *c = fk ? fki_find_chat((fake_core *)fk, room) : NULL;
    return c ? c->n : -1;
}
const char *fake_core_last_msg_id(const fake_core *fk, const char *room) {
    const fk_chat *c = fk ? fki_find_chat((fake_core *)fk, room) : NULL;
    return c && c->n > 0 ? c->msgs[c->n - 1].id : NULL;
}

/* 会话里是否有消息引用了这个 key（附件 key 或缩略图 key）：服务端只认本会话里已有的贴纸附件（T033/T034 复核 1） */
static bool room_has_key(fake_core *fk, const fk_chat *c, const char *key) {
    if (!key || !key[0]) return false;
    char pat[300];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    for (int i = 0; i < c->n; i++) {
        sb b = { 0 };
        fki_write_msg(&b, c, &c->msgs[i]);
        bool hit = !b.oom && b.p && strstr(b.p, pat);
        free(b.p);
        if (hit) return true;
    }
    (void)fk;
    return false;
}
/* 贴纸包是否已添加：显式添加的（fake_core_own_pack），或本人发过其中的贴纸（T033/T034 复核 2：没添加的包服务端 403） */
static bool pack_owned(fake_core *fk, const char *pack) {
    if (!pack || !pack[0]) return false;
    for (int i = 0; i < fk->nowned; i++)
        if (strcmp(fk->owned_packs[i], pack) == 0) return true;
    char pat[160];
    snprintf(pat, sizeof pat, "\"pack_id\":\"%s\"", pack);
    for (int k = 0; k < fk->nchat; k++) {
        const fk_chat *c = &fk->chats[k];
        for (int i = 0; i < c->n; i++) {
            const fk_msg *m = &c->msgs[i];
            if (!m->sender_id || !fk->self_id || strcmp(m->sender_id, fk->self_id) != 0) continue;
            if (m->will_fail || m->delivery != CC_DELIVERY_SENT) continue;
            sb b = { 0 };
            fki_write_msg(&b, c, m);
            bool hit = !b.oom && b.p && strstr(b.p, pat);
            free(b.p);
            if (hit) return true;
        }
    }
    return false;
}

/* ---- 022 T034：贴纸与账号级本机偏好 ----
 * 贴纸：同核心 cc_send_message 只带 attachments_json（一个图片部件，extra.sticker）：写成服务端 parts 形状（part_type + attachment
 * + extra），消息类型 image、正文空；状态推进同发送文字。fake_core_fail_sticker 模拟服务端拒绝（没添加该贴纸包等，HTTP 4xx）。 */
cc_req fki_send_sticker_impl(fake_core *fk, const char *room, const char *atts, const char *quoted_id, char *lid, size_t cap, bool pack) {
    fk->stk_calls++;
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || c->removed || c->peer_deleted || !atts) return 0;
    snprintf(fk->last_stk, sizeof fk->last_stk, "%s", atts);
    jl_doc *d = jl_parse(atts, strlen(atts), NULL, 0);
    const jl_val *arr = jl_root(d), *a = jl_at(arr, 0);
    const char *key = jl_str(a, "key"), *type = jl_str(a, "type");
    const jl_val *st = jl_get(jl_get(a, "extra"), "sticker");
    if (jl_count(arr) != 1 || !type || strcmp(type, "image") != 0 || !key || !key[0] || !jl_str(st, "pack_id") || !jl_str(st, "item_id")) {
        jl_free(d);   /* 同核心：附件 JSON 不合法时不受理 */
        return 0;
    }
    /* 服务端校验（发出后才知道，按 403 失败）：key / 缩略图 key 是别的会话的、贴纸包没添加 */
    const char *thumb = jl_str(a, "thumbnail_key");
    /* 贴纸包路径（cc_send_sticker）：原图取自包，不看会话附件；包没添加的由调用方（fake_stkpack.c）拒绝 */
    bool refused = !pack && (!room_has_key(fk, c, key) || (thumb && thumb[0] && !room_has_key(fk, c, thumb)) || !pack_owned(fk, jl_str(st, "pack_id")));
    sb b = { 0 };
    bool any = false;
    fki_sb_put(&b, "[{\"position\":0,\"part_type\":\"image\",\"attachment\":{");
    fki_kv_str(&b, &any, "key", key);
    fki_kv_str(&b, &any, "name", jl_str(a, "name"));
    fki_kv_str(&b, &any, "mime", jl_str(a, "mime"));
    if (jl_num(a, "size", 0) > 0) fki_kv_int(&b, &any, "size", (long long)jl_num(a, "size", 0));
    if (jl_num(a, "width", 0) > 0) fki_kv_int(&b, &any, "width", (long long)jl_num(a, "width", 0));
    if (jl_num(a, "height", 0) > 0) fki_kv_int(&b, &any, "height", (long long)jl_num(a, "height", 0));
    fki_kv_str(&b, &any, "thumbnail_key", jl_str(a, "thumbnail_key"));
    fki_sb_put(&b, "},\"extra\":{\"sticker\":{");
    any = false;
    fki_kv_str(&b, &any, "pack_id", jl_str(st, "pack_id"));
    fki_kv_str(&b, &any, "item_id", jl_str(st, "item_id"));
    fki_sb_put(&b, "}}}]");
    jl_free(d);
    if (b.oom) {
        free(b.p);
        return 0;
    }
    fk_msg *m = fki_push_new_msg(fk, c);
    if (!m) {
        free(b.p);
        return 0;
    }
    m->parts_raw = fki_pool_strdup(fk, b.p);
    free(b.p);
    m->type_raw = "image";
    m->content = "";
    m->sender_id = fk->self_id;
    if (quoted_id) m->q_id = fki_pool_strdup(fk, quoted_id);
    m->delivery = CC_DELIVERY_SENDING;
    m->status_at = fk->now + fk->sent_after;
    if (refused) {
        fk->stk_refused++;
        m->will_fail = true;
        m->fail_code = CC_FAIL_FORBIDDEN;
        m->fail_status = 403;
        m->fail_api_code = 40301;
        m->fail_msg = "sticker not available";
    } else if (pack && fk->pk_send_fail > 0) {   /* 原图取不到：sticker_not_found / sticker_fetch / sticker_format */
        fk->pk_send_fail--;
        m->will_fail = true;
        m->fail_reason = fki_pool_strdup(fk, fk->pk_send_reason);
        m->fail_code = strcmp(fk->pk_send_reason, "sticker_not_found") == 0 ? CC_FAIL_NOT_FOUND : CC_FAIL_UNKNOWN;
        m->fail_status = strcmp(fk->pk_send_reason, "sticker_not_found") == 0 ? 404 : 0;
    } else if (fk->fail_stk > 0) {
        fk->fail_stk--;
        m->will_fail = true;
        m->fail_code = fk->fail_stk_status == 0     ? CC_FAIL_CANCELLED   /* 状态 0：模拟发送中被取消 */
                       : fk->fail_stk_status == 404 ? CC_FAIL_NOT_FOUND
                       : fk->fail_stk_status == 403 ? CC_FAIL_FORBIDDEN
                                                    : CC_FAIL_UNKNOWN;
        m->fail_status = fk->fail_stk_status;
        m->fail_api_code = fk->fail_stk_code;
        m->fail_msg = fk->fail_stk_msg[0] ? fki_pool_strdup(fk, fk->fail_stk_msg) : NULL;
    }
    fki_set_last(c, m, NULL);
    c->last_status_ui = VM_ST_NONE;
    m->send_req = ++fk->next_req;
    if (lid && cap) snprintf(lid, cap, "%s", m->id);
    fki_touch_tl(fk, c);
    fki_touch_list(fk);
    return m->send_req;
}

cc_req fki_s_send_sticker(void *core, const char *room, const char *atts, const char *quoted_id, char *lid, size_t cap) {
    return fki_send_sticker_impl(core, room, atts, quoted_id, lid, cap, false);
}

/* 按账号分开存（同核心：chat_state 在账号目录下） */
static const char *acct_of(const fake_core *fk) { return fk->self_id ? fk->self_id : ""; }
static int cstate_find(fake_core *fk, const char *key) {
    for (int i = 0; i < (int)(sizeof fk->cstate / sizeof fk->cstate[0]); i++)
        if (fk->cstate[i].json && strcmp(fk->cstate[i].key, key) == 0 && strcmp(fk->cstate[i].acct, acct_of(fk)) == 0) return i;
    return -1;
}
int fki_s_chat_state_get(void *core, const char *key, char *buf, size_t cap) {
    fake_core *fk = core;
    fk->cstate_gets++;
    if (buf && cap) buf[0] = 0;
    if (fk->cstate_off || !key || !buf || !cap) return CC_ERR_INVALID;
    int k = cstate_find(fk, key);
    if (k < 0) return 0;
    size_t n = strlen(fk->cstate[k].json);
    if (n + 1 > cap) return CC_ERR_TOO_BIG;
    memcpy(buf, fk->cstate[k].json, n + 1);
    return (int)n;
}
int fki_s_chat_state_set(void *core, const char *key, const char *json) {
    fake_core *fk = core;
    fk->cstate_sets++;
    if (fk->cstate_off || !key || strlen(key) >= sizeof fk->cstate[0].key) return CC_ERR_INVALID;
    if (json && json[0] != '{') return CC_ERR_INVALID;
    if (json && strlen(json) > 16 * 1024) return CC_ERR_TOO_BIG;
    int k = cstate_find(fk, key);
    if (!json) {
        if (k >= 0) {
            free(fk->cstate[k].json);
            fk->cstate[k].json = NULL;
        }
        return 0;
    }
    for (int i = 0; i < (int)(sizeof fk->cstate / sizeof fk->cstate[0]) && k < 0; i++)
        if (!fk->cstate[i].json) k = i;
    if (k < 0) return CC_ERR_TOO_BIG;
    size_t n = strlen(json) + 1;
    char *dup = malloc(n);
    if (!dup) return CC_ERR_NOMEM;
    memcpy(dup, json, n);
    free(fk->cstate[k].json);
    fk->cstate[k].json = dup;
    snprintf(fk->cstate[k].key, sizeof fk->cstate[k].key, "%s", key);
    snprintf(fk->cstate[k].acct, sizeof fk->cstate[k].acct, "%s", acct_of(fk));
    return 0;
}

void fake_core_fail_sticker(fake_core *fk, int n, int http_status, int code, const char *msg) {
    fk->fail_stk = n;
    fk->fail_stk_status = http_status;
    fk->fail_stk_code = code;
    snprintf(fk->fail_stk_msg, sizeof fk->fail_stk_msg, "%s", msg ? msg : "");
}
int fake_core_sticker_calls(const fake_core *fk) { return fk->stk_calls; }
const char *fake_core_last_sticker(const fake_core *fk) { return fk->last_stk; }
void fake_core_chat_state_off(fake_core *fk, bool off) { fk->cstate_off = off; }
const char *fake_core_chat_state(const fake_core *fk, const char *key) {
    for (int i = 0; key && i < (int)(sizeof fk->cstate / sizeof fk->cstate[0]); i++)
        if (fk->cstate[i].json && strcmp(fk->cstate[i].key, key) == 0 && strcmp(fk->cstate[i].acct, acct_of(fk)) == 0) return fk->cstate[i].json;
    return NULL;
}
void fake_core_set_self(fake_core *fk, const char *self_id) { fk->self_id = self_id ? fki_pool_strdup(fk, self_id) : NULL; }
void fake_core_own_pack(fake_core *fk, const char *pack) {
    if (pack && fk->nowned < (int)(sizeof fk->owned_packs / sizeof fk->owned_packs[0]))
        snprintf(fk->owned_packs[fk->nowned++], sizeof fk->owned_packs[0], "%s", pack);
}
int fake_core_sticker_refused(const fake_core *fk) { return fk->stk_refused; }
void fake_core_set_server_ids(fake_core *fk, bool on) { fk->server_ids = on; }
void fake_core_set_window(fake_core *fk, const char *room, int n) {
    fk_chat *c = fki_find_chat(fk, room);
    if (!c || n <= 0 || c->n <= n) return;
    c->start = c->n - n;
    fki_touch_tl(fk, c);
}
void fake_core_set_older_delay(fake_core *fk, double seconds) { fk->older_delay = seconds; }
void fake_core_set_server_delay(fake_core *fk, double seconds) { fk->server_delay = seconds; }

int fake_core_delete_calls(const fake_core *fk, bool *last_for_both) {
    if (last_for_both) *last_for_both = fk && fk->del_both;
    return fk ? fk->del_calls : 0;
}
