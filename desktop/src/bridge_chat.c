/* bridge：草稿、时间线转换、撤回 / 删除 / 多选、编辑消息、引用回复（022 T022/T023/T030）。 */
#include "bridge_internal.h"
#include "bridge_tools.h"

/* ------------------------------------------------------------------ 草稿（022 T030：核心 cc_draft_*） */

char *bridge_draft_load(bridge *b, const char *room, uint64_t *epoch) {
    if (epoch) *epoch = 0;
    if (!b || !room || !room[0] || !b->src.draft_get) return NULL;
    /* 防抖中的同一会话还没写进核心：以它为准（换会话再回来、写入前重新打开） */
    if (b->dpend.on && strcmp(b->dpend.room, room) == 0) {
        if (epoch) *epoch = b->dpend.epoch;
        size_t n = strlen(b->dpend.text);
        char *t = malloc(n + 1);
        if (t) memcpy(t, b->dpend.text, n + 1);
        return t;
    }
    size_t cap = 4096;
    for (;;) {
        char *buf = malloc(cap);
        if (!buf) return NULL;
        uint64_t ep = 0;
        int r = b->src.draft_get(b->src.core, room, buf, cap, &ep);
        if (epoch) *epoch = ep;
        if (r > 0) return buf;
        free(buf);
        if (r != CC_ERR_TOO_BIG || cap > CC_DRAFT_MAX) return NULL;   /* 没有、未登录或读不了：当没有 */
        cap = CC_DRAFT_MAX + 1;
    }
}

int br_dpend_write(bridge *b) {
    if (!b->dpend.on) return 0;
    b->dpend.on = false;
    int r = CC_ERR_INVALID;
    if (b->blocked) r = CC_ERR_ABORTED;   /* 正在退出登录：核心要清空该账号的草稿，不再写（复核 L4） */
    else if (b->src.draft_set) {
        b->draft_writes++;
        const char *t = b->dpend.text;
        r = b->src.draft_set(b->src.core, b->dpend.epoch, b->dpend.room, t && t[0] ? t : NULL);
    }
    free(b->dpend.text);
    b->dpend.text = NULL;
    return r;   /* CC_ERR_ABORTED（代次不符：期间换过账号）等一律丢弃，不重试 */
}

int bridge_draft_put(bridge *b, uint64_t epoch, const char *room, const char *text, double delay) {
    if (!b || !room || !room[0]) return CC_ERR_INVALID;
    if (b->dpend.on && strcmp(b->dpend.room, room) != 0) br_dpend_write(b);   /* 别的会话的先落下 */
    size_t n = text ? strlen(text) : 0;
    char *t = malloc(n + 1);
    if (!t) return CC_ERR_NOMEM;
    if (n) memcpy(t, text, n);
    t[n] = 0;
    free(b->dpend.text);
    b->dpend.text = t;
    b->dpend.on = true;
    b->dpend.epoch = epoch;
    snprintf(b->dpend.room, sizeof b->dpend.room, "%s", room);
    b->dpend.due = b->now + (delay > 0 ? delay : 0);
    if (delay > 0) {
        if (b->next_deadline < 0 || delay < b->next_deadline) b->next_deadline = delay;
        return 0;
    }
    return br_dpend_write(b);
}

int bridge_draft_flush(bridge *b) { return b ? br_dpend_write(b) : 0; }

/* ------------------------------------------------------------------ 正在输入上报（D14：核心 cc_chat_typing_*） */

void bridge_typing_input(bridge *b, const char *room, const char *text) {
    if (!b || !room || !room[0] || !b->src.typing_input) return;
    bool has = false;
    for (const char *p = text; p && *p && !has; p++) has = !(*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n');
    b->src.typing_input(b->src.core, room, has);
}

void bridge_typing_stop(bridge *b, const char *room) {
    if (b && b->src.typing_stop) b->src.typing_stop(b->src.core, room && room[0] ? room : NULL);
}

void bridge_draft_drop(bridge *b) {
    if (!b) return;
    b->dpend.on = false;
    free(b->dpend.text);
    b->dpend.text = NULL;
}

bool bridge_draft_pending(const bridge *b, double *due) {
    if (due) *due = b && b->dpend.on ? b->dpend.due : 0;
    return b && b->dpend.on;
}

int bridge_draft_writes(const bridge *b) { return b ? b->draft_writes : 0; }

/* ------------------------------------------------------------------ 时间线转换 */

static bool blank(const char *s) {
    for (; s && *s; s++)
        if (*s != ' ' && *s != '\t' && *s != '\r' && *s != '\n') return false;
    return true;
}

/* 同核心 cc_md_deleted_kind（msg_delete.c）与 cc_policy_retains（policy.c）：管理员撤回一律不显示原文；
 * 有原文且权益允许保留时显示原文 + 标注，否则为占位（本人 / 对方撤回、其他删除） */
int bridge_deleted_kind(const cc_message *m, bool view_recalled, bool peer_history) {
    if (!m || !m->is_deleted) return CC_MSG_DEL_NONE;
    if (m->recalled_by_admin || m->deleted_reason == CC_DEL_RECALLED_BY_ADMIN) return CC_MSG_DEL_ADMIN;
    bool has = !blank(m->content) || m->part_count > 0 || (m->encrypted_content && *m->encrypted_content);
    int reason = (int)m->deleted_reason;
    bool retains = reason == CC_DEL_NONE || reason == CC_DEL_RECALLED ? view_recalled
                 : reason == CC_DEL_DELETED_FOR_BOTH ? (view_recalled || peer_history)
                 : reason == CC_DEL_HISTORY_CLEARED ? peer_history : false;
    if (has && retains) {
        if (reason == CC_DEL_DELETED_FOR_BOTH) return CC_MSG_DEL_RETAINED_PEER_DELETED;
        if (reason == CC_DEL_HISTORY_CLEARED) return CC_MSG_DEL_RETAINED_PEER_CLEARED;
        return CC_MSG_DEL_RETAINED_RECALLED;
    }
    return reason == CC_DEL_NONE || reason == CC_DEL_RECALLED ? CC_MSG_DEL_RECALLED : CC_MSG_DEL_PURGED;
}

int bridge_peer_notice_parse(const char *json) {
    if (!json || !json[0]) return VM_PEER_NONE;
    jl_doc *d = jl_parse(json, strlen(json), NULL, 0);
    const char *n = jl_str(jl_root(d), "notice");
    int r = !n ? VM_PEER_NONE : strcmp(n, "friend_removed") == 0 ? VM_PEER_FRIEND_REMOVED
          : strcmp(n, "chat_deleted") == 0 ? VM_PEER_CHAT_DELETED : strcmp(n, "history_cleared") == 0 ? VM_PEER_HISTORY_CLEARED
          : VM_PEER_NONE;
    jl_free(d);
    return r;
}

static int msg_kind(const cc_message *m, int del_kind) {
    if (del_kind == CC_MSG_DEL_RECALLED || del_kind == CC_MSG_DEL_ADMIN || del_kind == CC_MSG_DEL_PURGED) return VM_K_DELETED;
    if (del_kind != CC_MSG_DEL_NONE) return VM_K_RECALLED;   /* 保留原文（权益）：原文 + 标注 */
    switch (m->type) {
    case CC_MSG_SYSTEM: return VM_K_SYSTEM;
    case CC_MSG_IMAGE: return VM_K_IMAGE;
    case CC_MSG_AUDIO: return VM_K_VOICE;
    case CC_MSG_FILE: return VM_K_FILE;
    default: break;
    }
    for (size_t i = 0; i < m->part_count; i++)
        if (m->parts[i].poll_id) return VM_K_POLL;
    /* 正文 + 附件的混合消息（022 T032，L3 实测：服务端 message_type 为 text）：全是图片按图片，否则按文件 */
    int natt = 0;
    bool all_img = true;
    for (size_t i = 0; i < m->part_count; i++) {
        if (!m->parts[i].attachment) continue;
        natt++;
        if (m->parts[i].type != CC_MSG_IMAGE) all_img = false;
    }
    if (natt) return all_img ? VM_K_IMAGE : VM_K_FILE;
    return VM_K_TEXT;
}

/* 服务端的 content 是 parts 摘要（“正文 [图片] [图片]”，见核心 snapshot.c msg_summary）：有文字段时正文取文字段；
 * 没有文字段而 content 只由附件占位组成时正文为空（不把“[图片]”当说明文字显示） */
static bool only_placeholders(const char *s) {
    static const char *const ph[] = { "[图片]", "[视频]", "[语音]", "[文件]", "[消息]" };
    bool any = false;
    while (*s) {
        if (*s == ' ') { s++; continue; }
        bool hit = false;
        for (size_t i = 0; i < sizeof ph / sizeof ph[0] && !hit; i++) {
            size_t n = strlen(ph[i]);
            if (strncmp(s, ph[i], n) == 0) { s += n; hit = any = true; }
        }
        if (!hit) return false;
    }
    return any;
}
/* 取正文；需要去占位时结果写进 v->text_buf（放不下就保持原样） */
static const char *msg_body(const cc_message *m, vm_msg *v) {
    bool att = false;
    for (size_t i = 0; i < m->part_count; i++) att = att || m->parts[i].attachment != NULL;
    bool media = att || m->type == CC_MSG_IMAGE || m->type == CC_MSG_VIDEO || m->type == CC_MSG_AUDIO || m->type == CC_MSG_FILE;
    if (!media) return m->content ? m->content : "";   /* 纯文字消息照旧用 content（片段标记等都在里面） */
    for (size_t i = 0; i < m->part_count; i++)
        if (m->parts[i].type == CC_MSG_TEXT && !m->parts[i].attachment && m->parts[i].text && m->parts[i].text[0]) return m->parts[i].text;
    if (!m->content) return "";
    if (strlen(m->content) >= sizeof v->text_buf) return only_placeholders(m->content) ? "" : m->content;
    br_ph_apply(m->content, v->text_buf, sizeof v->text_buf, true);   /* “你好 [图片]”→“你好”（没有文字段的图文消息） */
    return v->text_buf;
}

static int quote_kind(cc_message_type t) {
    return t == CC_MSG_IMAGE ? VM_K_IMAGE : t == CC_MSG_AUDIO ? VM_K_VOICE : t == CC_MSG_FILE ? VM_K_FILE : t == CC_MSG_SYSTEM ? VM_K_SYSTEM : VM_K_TEXT;
}

static const cc_attachment *first_attachment(const cc_part *parts, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (parts[i].attachment) return parts[i].attachment;
    return NULL;
}
static const cc_part *first_att_part(const cc_part *parts, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (parts[i].attachment) return &parts[i];
    return NULL;
}

static int delivery_status(const cc_timeline_item *it) {
    switch (it->delivery) {
    case CC_DELIVERY_SENDING: return VM_ST_PENDING;
    case CC_DELIVERY_UNCERTAIN: return VM_ST_UNCERTAIN;
    case CC_DELIVERY_FAILED: return VM_ST_FAILED;
    default: break;
    }
    const char *s = it->msg.status;
    if (!s) return VM_ST_NONE;
    if (strcmp(s, "read") == 0) return VM_ST_READ;
    if (strcmp(s, "sent") == 0 || strcmp(s, "delivered") == 0) return VM_ST_SENT;
    return VM_ST_NONE;
}

static void convert_msg(const bridge *b, const cc_timeline_item *it, const char *self_id, const char *room,
                        const bridge_msg_extra *x, vm_msg *v) {
    const cc_message *m = &it->msg;
    memset(v, 0, sizeof *v);
    v->id = m->id;
    v->del_kind = b->src.deleted_kind ? b->src.deleted_kind(b->src.core, m) : bridge_deleted_kind(m, false, false);
    if (!m->is_deleted) v->del_kind = CC_MSG_DEL_NONE;
    v->kind = msg_kind(m, v->del_kind);
    v->me = br_same_str(m->sender_id, self_id);
    v->sender_id = m->sender_id;
    v->sender_avs = bridge_avsrc(CC_IMAGE_USER_AVATAR, m->sender_id, m->sender_avatar_object_key, m->sender_avatar_url);
    v->sender = br_member_name(b, room, -1, m->sender_id, m->sender_nickname, m->sender_username, BRIDGE_ROLE_UNKNOWN);   /* 后台开关（022 T041） */
    if (m->sender_account_deleted && v->sender && v->sender[0] && !v->me) {   /* 群聊发送者已注销：名字后加“（已注销）”（同移动端） */
        char t[256];
        TRF(t, v4NameAccountDeleted, UI_ARG_STR("name", v->sender));
        br_copy_utf8(v->sender_buf, sizeof v->sender_buf, t);
        v->sender = v->sender_buf;
    }
    v->sender_av = x->sender_av;
    v->admin = x->admin;
    v->danger = x->danger;
    v->text = v->kind == VM_K_DELETED ? "" : msg_body(m, v);   /* 占位不显示原文（核心对未保留的也已去掉）；混合消息取文字段 */
    v->tr = v->kind == VM_K_DELETED ? NULL : x->tr;
    v->tr_is_orig = false;
    /* 发送前翻译的译前原文：服务端只给发送人自己（别人的行没有该字段），气泡里译文在上、原文在下；绝不显示在对方的消息上 */
    if (!v->tr && v->me && v->kind != VM_K_DELETED && br_nz(m->original_text)) {
        v->tr = m->original_text;
        v->tr_is_orig = true;
    }
    const vm_translation *trn = v->kind == VM_K_DELETED ? NULL : bridge_translation(b, m->id);   /* 022 T035：翻译结果 */
    if (trn && trn->state == VM_TR_READY && !(v->me && v->tr_is_orig)) {
        v->tr = trn->text;
        v->tr_is_orig = false;
    }
    if (v->kind != VM_K_SYSTEM) {
        if (x->time) v->time = x->time;
        else {
            br_format_hhmm(m->created_at_ms, v->time_buf, sizeof v->time_buf);
            v->time = v->time_buf;
        }
    }
    v->status = v->me ? delivery_status(it) : VM_ST_NONE;
    v->local = m->id && strncmp(m->id, "local-", 6) == 0;
    v->local_id = br_nz(it->local_id) ? it->local_id : NULL;
    v->created_ms = m->created_at_ms;
    v->mention_ids = m->mentioned_user_count ? m->mentioned_user_ids : NULL;   /* 024 */
    v->nmention_ids = (int)m->mentioned_user_count;
    v->mention_me = !m->is_deleted && m->type != CC_MSG_SYSTEM && cc_message_mentions_me(m, self_id);
    v->deleted = m->is_deleted;
    v->edited = m->is_edited;
    if (m->quoted && v->kind != VM_K_DELETED) {
        const cc_message_quote *q = m->quoted;
        v->has_quote = true;
        v->quote_me = br_same_str(q->sender_id, self_id);
        v->quote_kind = quote_kind(q->type);
        v->quote_sender = br_member_name(b, room, -1, q->sender_id, q->sender_nickname, q->sender_username, BRIDGE_ROLE_UNKNOWN);
        const cc_attachment *qa = first_attachment(q->parts, q->part_count);
        if (!q->is_deleted && q->content) br_ph_apply(q->content, v->quote_buf, sizeof v->quote_buf, true);   /* 去掉中文占位 */
        const char *qtag = q->type == CC_MSG_IMAGE ? TR(convImage) : q->type == CC_MSG_VIDEO ? TR(convVideo) : q->type == CC_MSG_AUDIO ? TR(convAudio)
                         : q->type == CC_MSG_FILE ? TR(convFile) : NULL;
        v->quote_text = q->is_deleted ? TR(msgactQuoteDeleted)   /* 引用的消息已删除（复核 L4） */
                      : v->quote_buf[0] ? v->quote_buf : qa && qa->name && q->type != CC_MSG_IMAGE ? qa->name : qtag ? qtag : "";
        v->quote_id = br_nz(q->id) ? q->id : NULL;
        v->quote_deleted = q->is_deleted;
    }
    /* 转发来源（022 T030）：显示“转发自 某人”；名字取来源发送者的昵称，没有用用户名 */
    if (m->forward && v->kind != VM_K_DELETED) {
        v->forwarded = true;
        v->fwd_from = br_nz(m->forward->sender_nickname) ? m->forward->sender_nickname : br_nz(m->forward->sender_username) ? m->forward->sender_username : NULL;
    }
    v->encrypted = br_nz(m->encrypted_content) || br_nz(m->encryption_metadata_json);
    /* 表情回应（022 T031：时间线快照只有缓存过的消息带，来自核心回应缓存；不做乐观更新） */
    for (size_t k = 0; !m->is_deleted && k < m->reaction_count && v->nreact < VM_REACT_MAX; k++) {
        const cc_reaction *rc = &m->reactions[k];
        if (rc->count <= 0 || !br_nz(rc->reaction_key)) continue;
        v->reacts[v->nreact++] = (vm_react){ rc->reaction_key, rc->count, rc->has_self };
    }
    v->pinned = m->is_pinned && !m->is_deleted;
    const cc_attachment *a = v->kind == VM_K_DELETED ? NULL : first_attachment(m->parts, m->part_count);
    if (a) {
        v->img = a->key;
        v->fname = a->name;
        bridge_format_size(a->size, v->fsize, sizeof v->fsize);
        bridge_format_duration(a->duration_ms, v->duration, sizeof v->duration);
        /* 022 T032：附件字段与个数；上传中的待发行（key 为空串、发送中）显示进度 */
        for (size_t k = 0; k < m->part_count; k++) v->natt += m->parts[k].attachment != NULL;
        v->att_key = a->key ? a->key : "";
        v->att_thumb = br_nz(a->thumbnail_key) ? a->thumbnail_key : NULL;
        v->att_mime = br_nz(a->mime) ? a->mime : NULL;
        v->att_local = br_nz(a->local_path) ? a->local_path : NULL;
        v->att_size = a->size;
        v->att_w = a->width > 0 ? a->width : 0;
        v->att_h = a->height > 0 ? a->height : 0;
        v->uploading = v->me && !v->att_key[0] && it->delivery == CC_DELIVERY_SENDING;
        if (v->kind == VM_K_IMAGE && v->natt >= 2) {   /* 相册（022 B4）：全部图片附件（贴纸不成相册） */
            for (size_t k = 0; k < m->part_count && v->nmedia < VM_MEDIA_MAX; k++) {
                const cc_attachment *x = m->parts[k].attachment;
                if (!x || m->parts[k].type != CC_MSG_IMAGE) continue;
                v->media[v->nmedia++] = (vm_album_item){ .key = x->key ? x->key : "", .thumb = br_nz(x->thumbnail_key) ? x->thumbnail_key : NULL,
                                                    .mime = br_nz(x->mime) ? x->mime : NULL, .local = br_nz(x->local_path) ? x->local_path : NULL,
                                                    .name = x->name, .size = x->size, .w = x->width > 0 ? x->width : 0, .h = x->height > 0 ? x->height : 0 };
            }
        }
        /* 022 T033 / T034：视频（部件类型或 mime）、贴纸（图片部件的 extra.sticker 两个 id 都有） */
        const cc_part *p = first_att_part(m->parts, m->part_count);
        v->att_video = (p && p->type == CC_MSG_VIDEO) || (v->att_mime && strncmp(v->att_mime, "video/", 6) == 0);
        if (p && p->type == CC_MSG_IMAGE && br_nz(p->sticker_pack_id) && br_nz(p->sticker_item_id) && v->kind == VM_K_IMAGE) {
            v->sticker = true;
            v->stk_pack = p->sticker_pack_id;
            v->stk_item = p->sticker_item_id;
            v->nmedia = 0;
        }
        if (v->nmedia < 2) v->nmedia = 0;
    }
    for (size_t k = 0; v->kind == VM_K_POLL && k < m->part_count; k++)
        if (br_nz(m->parts[k].poll_id)) { v->poll_id = m->parts[k].poll_id; break; }
    for (size_t k = 0; v->kind != VM_K_DELETED && k < m->part_count; k++) {   /* 链接预览快照（022 T035） */
        const cc_part *p = &m->parts[k];
        if (!p->has_link_preview || !br_nz(p->extra_json)) continue;
        jl_doc *d = jl_parse(p->extra_json, strlen(p->extra_json), NULL, 0);
        const jl_val *lp = jl_get(jl_root(d), "link_preview");
        if (lp && (br_nz(jl_str(lp, "title")) || br_nz(jl_str(lp, "description")) || br_nz(jl_str(lp, "site_name")))) {
            v->has_lp = true;
            br_copy_utf8(v->lp_url, sizeof v->lp_url, jl_str(lp, "url"));
            br_copy_utf8(v->lp_title, sizeof v->lp_title, jl_str(lp, "title"));
            br_copy_utf8(v->lp_desc, sizeof v->lp_desc, jl_str(lp, "description"));
            br_copy_utf8(v->lp_site, sizeof v->lp_site, jl_str(lp, "site_name"));
            br_copy_utf8(v->lp_image, sizeof v->lp_image, jl_str(lp, "image_key"));
        }
        jl_free(d);
        if (v->has_lp) break;
    }
    for (int k = 0; k < 4; k++) v->poll_opts[k] = x->poll_opts[k];
    v->poll_votes = x->poll_votes;
    (void)b;
    (void)room;
}

/* 私聊对方操作记录（核心缓存，不做 IO）：放不下时换大缓冲区再取一次 */
static int peer_notice_of(const bridge *b) {
    if (!b->room[0] || !b->src.peer_events_get) return VM_PEER_NONE;
    const vm_chat *c = bridge_find_chat(b, b->room);
    if (c && c->type != VM_ROOM_PRIVATE) return VM_PEER_NONE;
    char small[2048];
    int rc = b->src.peer_events_get(b->src.core, b->room, small, sizeof small);
    if (rc >= 0) return bridge_peer_notice_parse(small);
    size_t cap = 256 * 1024;
    char *big = malloc(cap);
    int r = VM_PEER_NONE;
    if (big && b->src.peer_events_get(b->src.core, b->room, big, cap) >= 0) r = bridge_peer_notice_parse(big);
    free(big);
    return r;
}

const vm_msg *br_msg_by_id(const bridge *b, const char *id) {
    for (int i = 0; id && i < b->msgs.count; i++)
        if (b->msgs.msgs[i].id && strcmp(b->msgs.msgs[i].id, id) == 0) return &b->msgs.msgs[i];
    return NULL;
}

/* 时间线换了：只去掉还在窗口里、但已不可选的（被撤回、变占位）。不在窗口里的保留——窗口裁剪、快照短暂为空时
 * 不静默清掉选择（复核 L11）；自己删掉 / 丢弃的由 op_result、bridge_hide 显式去掉；计数、动作与提交只算窗口里的 */
static void sel_prune(bridge *b) {
    for (int i = 0; i < b->nsel;) {
        const vm_msg *m = br_msg_by_id(b, b->sel[i]);
        if (!m || bridge_msg_selectable(m)) { i++; continue; }
        free(b->sel[i]);
        b->sel[i] = b->sel[--b->nsel];
    }
}

void br_sel_remove(bridge *b, const char *id) {
    for (int i = 0; id && i < b->nsel; i++)
        if (strcmp(b->sel[i], id) == 0) {
            free(b->sel[i]);
            b->sel[i] = b->sel[--b->nsel];
            return;
        }
}

void br_sel_clear(bridge *b) {
    for (int i = 0; i < b->nsel; i++) free(b->sel[i]);
    b->nsel = 0;
    b->sel_on = false;
}

void br_msgs_free(msg_store *s) {
    free(s->msgs);
    s->msgs = NULL;
    s->count = 0;
}

static int64_t item_ms(const cc_timeline_item *it) {
    return it->msg.created_at_ms > 0 ? it->msg.created_at_ms : it->sort_us / 1000;
}

int64_t br_now_ms_of(const bridge *b) {
    if (b->src.now_ms) return b->src.now_ms(b->src.core);
    return (int64_t)time(NULL) * 1000;
}

void br_rebuild_msgs(bridge *b) {
    /* 旧数组退役到下一帧再释放：翻译 / 收起译文这类菜单动作在页面构建阶段就会重建，本帧的页面还拿着旧 vm_msg 的指针
     * （time_buf 等内联缓冲也在里面），当场 free 会让本帧绘制读到已释放内存（与 bridge_open_room 同一规则）。 */
    br_bury(b, GV_MEM, b->msgs.msgs);
    b->msgs.msgs = NULL;
    b->msgs.count = 0;
    const cc_timeline_view *v = b->tl_view;
    if (v && v->count) {
        /* 每条消息最多额外插入一个日期分隔 */
        b->msgs.msgs = calloc(v->count * 2, sizeof(vm_msg));
        if (b->msgs.msgs) {
            const char *sid, *sname;
            br_self_of(b, &sid, &sname);
            int64_t now = b->src.auto_dates ? br_now_ms_of(b) : 0;
            int64_t peer = b->src.read_peer_until && b->room[0] ? b->src.read_peer_until(b->src.core, b->room) : 0;
            int n = 0;
            for (size_t i = 0; i < v->count; i++) {
                bridge_msg_extra x;
                memset(&x, 0, sizeof x);
                if (b->src.msg_extra) b->src.msg_extra(b->src.core, b->room, v->items[i].msg.id, &x);
                vm_msg *d = NULL;
                if (x.date_before) {
                    d = &b->msgs.msgs[n++];
                    memset(d, 0, sizeof *d);
                    d->text = x.date_before;
                } else if (b->src.auto_dates) {
                    /* 窗口第一条、与前一条不在同一本地日：插入日期分隔（022 T023） */
                    int64_t ms = item_ms(&v->items[i]);
                    if (ms > 0 && (i == 0 || !bridge_same_day(item_ms(&v->items[i - 1]), ms))) {
                        d = &b->msgs.msgs[n++];
                        memset(d, 0, sizeof *d);
                        bridge_day_label(ms, now, d->time_buf, sizeof d->time_buf);
                        d->text = d->time_buf;
                    }
                }
                if (d) d->kind = VM_K_DATE;
                vm_msg *cm = &b->msgs.msgs[n++];
                convert_msg(b, &v->items[i], sid, b->room, &x, cm);
                /* 双勾：status 为 read，或不晚于对方已读水位（chatly_core.h 对方水位说明；复核 L7） */
                if (cm->me && cm->status == VM_ST_SENT && peer > 0 && v->items[i].sort_us <= peer) cm->status = VM_ST_READ;
            }
            b->msgs.count = n;
        }
    }
    b->tl_vm.generation = b->tl_gen;
    b->tl_vm.rev = ++b->tl_rev;
    b->tl_vm.room_id = b->room[0] ? b->room : NULL;
    b->tl_vm.msgs = b->msgs.msgs;
    b->tl_vm.count = b->msgs.count;
    b->tl_vm.has_more_before = v && v->has_more_before;
    b->tl_vm.has_more_after = v && v->has_more_after;
    b->tl_vm.loading = v && (v->flags & CC_VIEW_LOADING);
    b->tl_vm.loading_older = v && (v->flags & CC_VIEW_LOADING_OLDER);
    b->tl_vm.loading_newer = v && (v->flags & CC_VIEW_LOADING_NEWER);
    b->tl_vm.error = v ? v->error : 0;
    b->tl_vm.source = v ? v->source : CC_VIEW_SRC_NONE;
    b->tl_vm.stale = v && (v->flags & CC_VIEW_STALE);
    b->tl_vm.peer_notice = peer_notice_of(b);
    sel_prune(b);
}

/* 可定落点：服务端页已合并、或加载失败只剩缓存、或来源不分缓存（source NONE 但有消息；真实核心 NONE 时没有消息） */
bool br_view_ready(const cc_timeline_view *v) {
    return v && (v->source == CC_VIEW_SRC_SERVER || v->error != 0 || (v->source == CC_VIEW_SRC_NONE && v->count > 0));
}

const char *br_tail_id_of(const bridge *b) {
    for (int i = b->msgs.count - 1; i >= 0; i--)
        if (b->msgs.msgs[i].id) return b->msgs.msgs[i].id;
    return "";
}

/* ------------------------------------------------------------------ 撤回、删除与多选（022 T030） */

static bool undelivered_local(const vm_msg *m) { return m->local && (m->status == VM_ST_FAILED || m->status == VM_ST_UNCERTAIN); }
bool br_row_kind(const vm_msg *m) { return m->kind != VM_K_DATE && m->kind != VM_K_UNREAD && m->kind != VM_K_SYSTEM; }

bool bridge_msg_can_recall(int room_type, const vm_msg *m, int role, const char *owner_id) {
    if (!m || !m->id || !m->id[0] || m->local || m->deleted || m->del_kind != CC_MSG_DEL_NONE || !br_row_kind(m)) return false;
    if (m->status == VM_ST_FAILED || m->status == VM_ST_PENDING || m->status == VM_ST_UNCERTAIN) return false;
    if (room_type == VM_ROOM_SAVED) return false;
    if (m->me) return true;
    if (room_type != VM_ROOM_GROUP || !m->sender_id || !m->sender_id[0]) return false;
    if (role == BRIDGE_ROLE_OWNER) return true;
    /* 管理员不能撤回群主的消息；群主未知时保守为否（同 iOS GroupPolicy.canRecallOthersMessage） */
    return role == BRIDGE_ROLE_ADMIN && owner_id && owner_id[0] && strcmp(owner_id, m->sender_id) != 0;
}

bool bridge_msg_can_hide(const vm_msg *m) {
    if (!m || !m->id || !m->id[0] || !br_row_kind(m)) return false;
    return !m->local || undelivered_local(m);
}

bool bridge_msg_selectable(const vm_msg *m) {
    return bridge_msg_can_hide(m) && !m->deleted && m->del_kind == CC_MSG_DEL_NONE;
}

int bridge_group_role(const bridge *b, const char **owner_id) {
    int role = BRIDGE_ROLE_UNKNOWN;
    const char *owner = NULL;
    if (b && b->room[0] && b->src.group_role && !b->src.group_role(b->src.core, b->room, &role, &owner)) {
        role = BRIDGE_ROLE_UNKNOWN;
        owner = NULL;
    }
    if (owner_id) *owner_id = owner;
    return role;
}

bool bridge_can_recall(const bridge *b, const vm_msg *m) {
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    if (!c || !m) return false;
    const char *owner;
    int role = bridge_group_role(b, &owner);
    bool ok = bridge_msg_can_recall(c->type, m, role, owner);
    /* 管理员、群主未知：发送者的成员角色确定不是群主时同群主规则（cc_group_member_role；022 T031） */
    if (!ok && role == BRIDGE_ROLE_ADMIN && !m->me && (!owner || !owner[0]) && m->sender_id && b->src.group_member_role) {
        int sr = b->src.group_member_role(b->src.core, b->room, m->sender_id);
        ok = (sr == BRIDGE_ROLE_MEMBER || sr == BRIDGE_ROLE_ADMIN) && bridge_msg_can_recall(c->type, m, BRIDGE_ROLE_OWNER, NULL);
    }
    return ok && !bridge_msg_busy(b, m->id);   /* 在途的不重复提交（复核 L5） */
}

bool bridge_msg_busy(const bridge *b, const char *id) {
    for (int i = 0; b && id && b->room[0] && i < b->nops; i++) {
        if ((b->ops[i].kind != OP_RECALL && b->ops[i].kind != OP_HIDE) || strcmp(b->ops[i].room, b->room) != 0) continue;
        for (int j = 0; j < b->ops[i].nids; j++)
            if (strcmp(b->ops[i].ids[j], id) == 0) return true;
    }
    return false;
}
bool bridge_chat_busy(const bridge *b, const char *room_id) {
    for (int i = 0; b && room_id && i < b->nops; i++)
        if (b->ops[i].kind == OP_CHAT_DEL && strcmp(b->ops[i].room, room_id) == 0) return true;
    return false;
}
bool bridge_can_hide(const bridge *b, const vm_msg *m) { return bridge_msg_can_hide(m) && !bridge_msg_busy(b, m->id); }
bool bridge_can_select(const bridge *b, const vm_msg *m) { return bridge_msg_selectable(m) && !bridge_msg_busy(b, m->id); }

void bridge_sel_begin(bridge *b, const char *first_id) {
    if (!b || !b->room[0]) return;
    br_sel_clear(b);
    b->sel_on = true;
    if (first_id) bridge_sel_toggle(b, first_id);
}
void bridge_sel_end(bridge *b) {
    if (b) br_sel_clear(b);
}
bool bridge_sel_active(const bridge *b) { return b && b->sel_on; }
int bridge_sel_count(const bridge *b) {   /* 只算窗口里的 */
    int n = 0;
    for (int i = 0; b && i < b->nsel; i++)
        if (br_msg_by_id(b, b->sel[i])) n++;
    return n;
}

bool bridge_sel_has(const bridge *b, const char *id) {
    for (int i = 0; b && id && i < b->nsel; i++)
        if (strcmp(b->sel[i], id) == 0) return true;
    return false;
}

bool bridge_sel_toggle(bridge *b, const char *id) {
    if (!b || !b->sel_on || !id) return false;
    for (int i = 0; i < b->nsel; i++)
        if (strcmp(b->sel[i], id) == 0) {
            free(b->sel[i]);
            b->sel[i] = b->sel[--b->nsel];
            return true;
        }
    const vm_msg *m = br_msg_by_id(b, id);
    if (!m || !bridge_can_select(b, m) || b->nsel >= BRIDGE_SEL_MAX) return false;
    char **ns = realloc(b->sel, sizeof(char *) * (size_t)(b->nsel + 1));
    if (!ns) return false;
    b->sel = ns;
    size_t n = strlen(id);
    char *cp = malloc(n + 1);
    if (!cp) return false;
    memcpy(cp, id, n + 1);
    b->sel[b->nsel++] = cp;
    return true;
}

void bridge_sel_actions(const bridge *b, bool *can_recall, bool *can_hide) {
    bool r = bridge_sel_count(b) > 0, h = r;   /* 只看窗口里的（不在窗口里的不提交） */
    for (int i = 0; b && i < b->nsel; i++) {
        const vm_msg *m = br_msg_by_id(b, b->sel[i]);
        if (!m) continue;
        bool busy = bridge_msg_busy(b, m->id);
        if (!bridge_can_recall(b, m)) r = false;   /* 与单条同一判定（含群主未知时按发送者角色补判；T031 独立复核 L1） */
        if (busy || !bridge_msg_can_hide(m)) h = false;
    }
    if (can_recall) *can_recall = r;
    if (can_hide) *can_hide = h;
}

static bool can_msg_op(const bridge *b, int n) { return b && !b->blocked && b->room[0] && n >= 1 && n <= CC_MSG_DELETE_MAX; }

bool bridge_recall(bridge *b, const char *const *ids, int n) {
    if (!can_msg_op(b, n) || !ids || !b->src.msg_recall) return false;
    const char **sv = malloc(sizeof(char *) * (size_t)n);
    if (!sv) return false;
    int k = 0;
    for (int i = 0; i < n; i++)   /* 只收服务端 id；在途的不重复提交（复核 L5） */
        if (ids[i] && ids[i][0] && strncmp(ids[i], "local-", 6) != 0 && !bridge_msg_busy(b, ids[i])) sv[k++] = ids[i];
    cc_req r = k ? b->src.msg_recall(b->src.core, b->room, sv, (size_t)k) : 0;
    br_track_ids(b, r, OP_RECALL, b->room, k, false, sv, k);
    free(sv);
    return r != 0;
}

bool bridge_hide(bridge *b, const char *const *ids, int n) {
    if (!can_msg_op(b, n) || !ids) return false;
    const char **sv = malloc(sizeof(char *) * (size_t)n);
    if (!sv) return false;
    int k = 0;
    for (int i = 0; i < n; i++)
        if (ids[i] && ids[i][0] && strncmp(ids[i], "local-", 6) != 0 && !bridge_msg_busy(b, ids[i])) sv[k++] = ids[i];
    /* 先提交服务端的；核心不受理（返回 0）时本地行也不丢，整批不算提交，给出失败提示（复核 L7） */
    cc_req r = k && b->src.msg_hide ? b->src.msg_hide(b->src.core, b->room, sv, (size_t)k) : 0;
    br_track_ids(b, r, OP_HIDE, b->room, k, false, sv, k);
    free(sv);
    if (k > 0 && r == 0) {
        bridge_op_result fr;
        memset(&fr, 0, sizeof fr);
        fr.op = BRIDGE_OP_HIDE;
        fr.status = BRIDGE_RES_FAILED;
        fr.fail = CC_FAIL_UNKNOWN;
        fr.total = k;
        snprintf(fr.room, sizeof fr.room, "%s", b->room);
        br_push_result(b, &fr);
        return false;
    }
    bool any = false;
    for (int i = 0; i < n; i++) {   /* 本地失败 / 不确定的待发行：丢弃（服务端没有它） */
        if (!ids[i] || strncmp(ids[i], "local-", 6) != 0) continue;
        const vm_msg *m = br_msg_by_id(b, ids[i]);
        if (m && undelivered_local(m) && b->src.discard) {
            b->src.discard(b->src.core, b->room, ids[i]);
            br_sel_remove(b, ids[i]);
            any = true;
        }
    }
    return r != 0 || any;
}

/* 所选按时间线顺序（提交与结果条数都按它） */
static int sel_in_order(const bridge *b, const char **out) {
    int k = 0;
    for (int i = 0; i < b->msgs.count && k < b->nsel; i++)
        if (b->msgs.msgs[i].id && bridge_sel_has(b, b->msgs.msgs[i].id)) out[k++] = b->msgs.msgs[i].id;
    return k;
}

static bool sel_submit(bridge *b, bool recall) {
    if (!b || !b->sel_on || b->nsel <= 0) return false;
    bool ok_r, ok_h;
    bridge_sel_actions(b, &ok_r, &ok_h);
    if (recall ? !ok_r : !ok_h) return false;
    const char **ids = malloc(sizeof(char *) * (size_t)b->nsel);
    if (!ids) return false;
    int n = sel_in_order(b, ids);
    bool sent = recall ? bridge_recall(b, ids, n) : bridge_hide(b, ids, n);
    free(ids);
    if (sent) br_sel_clear(b);   /* 提交后退出多选（结果到达后快照里那些行就变了） */
    return sent;
}
bool bridge_recall_selected(bridge *b) { return sel_submit(b, true); }
bool bridge_hide_selected(bridge *b) { return sel_submit(b, false); }

bool bridge_chat_delete(bridge *b, const char *room_id, bool for_both, bool leave_group) {
    if (!b || b->blocked || !room_id || !room_id[0] || !b->src.chat_delete) return false;
    const vm_chat *c = bridge_find_chat(b, room_id);
    if (!c || c->type == VM_ROOM_SAVED) return false;
    if (for_both && c->type != VM_ROOM_PRIVATE) return false;   /* 同时为对方删除：仅私聊 */
    if (leave_group && c->type != VM_ROOM_GROUP) return false;  /* 退出并删除：仅群聊 */
    if (bridge_chat_busy(b, room_id)) return false;              /* 在途：不重复提交（复核 L5） */
    cc_req r = b->src.chat_delete(b->src.core, room_id, for_both, leave_group);
    br_track_ex(b, r, OP_CHAT_DEL, room_id, 1, leave_group);
    return r != 0;
}

/* ------------------------------------------------------------------ 编辑消息（022 T030，chatly_core.h cc_msg_edit） */

static const cc_timeline_item *tl_item(const bridge *b, const char *id) {
    const cc_timeline_view *v = b->tl_view;
    if (!v || !id || !id[0]) return NULL;
    for (size_t i = 0; i < v->count; i++)
        if (v->items[i].msg.id && strcmp(v->items[i].msg.id, id) == 0) return &v->items[i];
    return NULL;
}

bool bridge_can_edit(const bridge *b, const vm_msg *m) {
    if (!b || !m || !m->id || !b->src.edit_check || !b->src.msg_edit) return false;
    const cc_timeline_item *it = tl_item(b, m->id);
    if (!it) return false;
    int r = b->src.edit_check(b->src.core, it);
    return r == CC_EDIT_OK || r == CC_EDIT_DENY_MODE_UNKNOWN;   /* 模式未知：入口照常，提交时说明原因（FR-027） */
}

const vm_msg *bridge_last_editable(const bridge *b) {
    if (!b || !b->tl_view || !b->src.last_editable || !b->src.msg_edit) return NULL;
    const cc_timeline_item *it = b->src.last_editable(b->src.core, b->tl_view);
    if (!it || !it->msg.id) return NULL;
    for (int i = b->tl_vm.count - 1; i >= 0; i--)
        if (b->tl_vm.msgs[i].id && strcmp(b->tl_vm.msgs[i].id, it->msg.id) == 0) return &b->tl_vm.msgs[i];
    return NULL;
}

cc_req bridge_edit(bridge *b, const char *msg_id, const char *text) { return bridge_edit_ex(b, msg_id, text, NULL); }

const char *bridge_msg_original(const bridge *b, const char *msg_id) {
    const cc_timeline_item *it = b ? tl_item(b, msg_id) : NULL;
    return it && it->msg.original_text && it->msg.original_text[0] ? it->msg.original_text : NULL;
}

cc_req bridge_edit_ex(bridge *b, const char *msg_id, const char *text, const char *original) {
    if (!b || b->blocked || !b->room[0] || !b->src.msg_edit || !msg_id || !text) return 0;
    const cc_timeline_item *it = tl_item(b, msg_id);
    /* 在窗口里：按核心判定（期间被撤回 / 删除等不提交）；已离开窗口（跳转、裁剪）：核心不能按 id 查窗口外的行，交给服务端裁决
     * （二轮复核 1） */
    if (it && (!b->src.edit_check || b->src.edit_check(b->src.core, it) != CC_EDIT_OK)) return 0;
    cc_req r = b->src.msg_edit(b->src.core, b->room, msg_id, text, br_nz(original) ? original : NULL);
    br_track_ids(b, r, OP_EDIT, b->room, 1, false, &msg_id, 1);
    return r;
}

const char *bridge_msg_content(const bridge *b, const char *msg_id) {
    const cc_timeline_item *it = b ? tl_item(b, msg_id) : NULL;
    return it ? (it->msg.content ? it->msg.content : "") : NULL;
}

/* ------------------------------------------------------------------ 引用回复与转发（022 T030） */

/* s 开头的空白字符字节数（不是空白为 0）：与核心 cc_utf8_trim_space（utf8.c space_len）同一集合——U+0009–000D、空格、
 * U+0085、U+00A0、U+1680、U+2000–200B、U+2028、U+2029、U+202F、U+205F、U+3000（核心内部函数不对界面公开，这里对齐） */
static int space_len(const unsigned char *s, int n) {
    if (n >= 1 && ((s[0] >= 0x09 && s[0] <= 0x0D) || s[0] == 0x20)) return 1;
    if (n >= 2 && s[0] == 0xC2 && (s[1] == 0x85 || s[1] == 0xA0)) return 2;
    if (n >= 3 && s[0] == 0xE1 && s[1] == 0x9A && s[2] == 0x80) return 3;
    if (n >= 3 && s[0] == 0xE2 && s[1] == 0x80 && ((s[2] >= 0x80 && s[2] <= 0x8B) || s[2] == 0xA8 || s[2] == 0xA9 || s[2] == 0xAF)) return 3;
    if (n >= 3 && s[0] == 0xE2 && s[1] == 0x81 && s[2] == 0x9F) return 3;
    if (n >= 3 && s[0] == 0xE3 && s[1] == 0x80 && s[2] == 0x80) return 3;
    return 0;
}
void bridge_utf8_trim(const char *t, int n, int *a, int *b) {
    const unsigned char *s = (const unsigned char *)t;
    int i = 0, k;
    while (i < n && (k = space_len(s + i, n - i)) > 0) i += k;
    int end = i;
    for (int p = i; p < n;) {
        k = space_len(s + p, n - p);
        if (k) { p += k; continue; }
        end = ++p;   /* 非空白字节（多字节字符的后续字节也不是空白，逐字节前进结果相同） */
    }
    *a = i;
    *b = end;
}

bool bridge_can_quote(const bridge *b, const vm_msg *m) {
    const vm_chat *c = b ? bridge_current_chat(b) : NULL;
    return c && !c->peer_account_deleted && b->src.send_quoted && br_server_msg(m) && !bridge_msg_busy(b, m->id);
}

bool bridge_send_quoted(bridge *b, const char *text, const char *quoted_id) {
    if (!quoted_id || !quoted_id[0]) return bridge_send_text(b, text);
    if (!b || b->blocked || !b->room[0] || !b->src.send_quoted || !text) return false;
    cc_req r = b->src.send_quoted(b->src.core, b->room, text, quoted_id);
    if (!r) return false;   /* 没受理：调用方保留正文与引用 */
    /* 记下请求号：服务端拒绝（例如被引用的消息已删除，400）时给出原因（独立复核 低5）；满了丢最旧的 */
    if (b->nqreq == QUOTE_REQS_MAX) {
        memmove(&b->qreq[0], &b->qreq[1], sizeof b->qreq[0] * (QUOTE_REQS_MAX - 1));
        b->nqreq--;
    }
    b->qreq[b->nqreq++] = r;
    b->sent_pending = true;
    return true;
}

bool br_send_text_ex(bridge *b, const char *text, const char *quoted_id, const char *preview_token, const char *original_text) {
    bool quoted = br_nz(quoted_id), token = br_nz(preview_token), orig = br_nz(original_text);
    if (!b || b->blocked || !b->room[0] || !text) return false;
    cc_req r;
    if (b->src.send_text_ex) r = b->src.send_text_ex(b->src.core, b->room, text, quoted ? quoted_id : NULL, token ? preview_token : NULL,
                                                      orig ? original_text : NULL, NULL, 0);
    else if (orig || token) return false;   /* 来源不认识译前原文 / 预览令牌：不降级（原文不能拼进正文） */
    else if (quoted) r = b->src.send_quoted ? b->src.send_quoted(b->src.core, b->room, text, quoted_id) : 0;
    else r = b->src.send_text ? b->src.send_text(b->src.core, b->room, text) : 0;
    if (!r) return false;   /* 没受理：调用方保留正文 */
    if (quoted) {   /* 记下请求号：服务端拒绝（被引用的消息已删除等）时给出原因 */
        if (b->nqreq == QUOTE_REQS_MAX) {
            memmove(&b->qreq[0], &b->qreq[1], sizeof b->qreq[0] * (QUOTE_REQS_MAX - 1));
            b->nqreq--;
        }
        b->qreq[b->nqreq++] = r;
    }
    b->sent_pending = true;
    return true;
}

/* 引用回复的结果：成功不提示；确定失败给出服务端原因（没有说明时按失败种类），取消、结果不确定（待发行上已有标记）不提示 */
bool br_quote_on_event(bridge *b, const cc_event *ev) {
    int k = -1;
    for (int i = 0; i < b->nqreq; i++)
        if (b->qreq[i] == ev->req) { k = i; break; }
    if (k < 0) return false;
    memmove(&b->qreq[k], &b->qreq[k + 1], sizeof b->qreq[0] * (size_t)(b->nqreq - k - 1));
    b->nqreq--;
    if (ev->kind != CC_EV_FAILED) return true;
    jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
    const jl_val *o = jl_root(d);
    bridge_op_result r;
    memset(&r, 0, sizeof r);
    r.op = BRIDGE_OP_QUOTE;
    r.req = ev->req;
    r.status = BRIDGE_RES_FAILED;
    r.total = 1;
    r.fail = d ? (int)jl_num(o, "fail", CC_FAIL_UNKNOWN) : CC_FAIL_UNKNOWN;
    r.http_status = (int)jl_num(o, "status", 0);
    r.code = (int)jl_num(o, "code", 0);
    br_copy_utf8(r.server_message, sizeof r.server_message, jl_str(o, "server_message"));
    const char *room = jl_str(o, "room_id");
    if (room) snprintf(r.room, sizeof r.room, "%s", room);
    jl_free(d);
    if (r.fail == CC_FAIL_CANCELLED) r.status = BRIDGE_RES_CANCELLED;
    else if (br_fail_uncertain(r.fail, r.http_status)) r.uncertain = true;
    br_push_result(b, &r);
    return true;
}

/* 可转发的消息种类：文字、图片、语音、文件（投票、系统、占位不行；同 iOS MessageActionsController.canForward） */
bool br_fwd_kind(int k) { return k == VM_K_TEXT || k == VM_K_IMAGE || k == VM_K_VOICE || k == VM_K_FILE; }

bool bridge_e2ee_active(const bridge *b) { return b && b->e2ee == 1; }
int bridge_send_check(const bridge *b) {
    if (!b || !b->room[0] || !b->src.send_check) return CC_SEND_OK;
    int r = b->src.send_check(b->src.core, b->room);
    return r == CC_SEND_DENY_E2EE || r == CC_SEND_DENY_MODE_UNKNOWN ? r : CC_SEND_OK;   /* NO_SESSION：各入口自己会拒 */
}
bool bridge_send_retry_needed(const bridge *b) { return b && b->list_sync_failed && bridge_send_check(b) == CC_SEND_DENY_MODE_UNKNOWN; }
