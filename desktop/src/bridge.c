/* 核心桥接：快照代号比对、快照 → 视图模型转换（会话列表）、命令转发与结果。说明见 bridge.h，文件划分见 bridge_internal.h。 */
#include "bridge_internal.h"
#include "bridge_friends.h"

static void op_dropped(bridge *b, int kind, cc_req req, int total, const char *room);

/* ------------------------------------------------------------------ 格式化 */

void bridge_format_size(int64_t bytes, char *out, size_t cap) {
    if (!cap) return;
    if (bytes < 0) { out[0] = 0; return; }
    if (bytes < 1024) snprintf(out, cap, "%d B", (int)bytes);
    else if (bytes < 1024 * 1024) snprintf(out, cap, "%d KB", (int)(bytes / 1024));
    else snprintf(out, cap, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
}

void bridge_format_duration(int64_t ms, char *out, size_t cap) {
    if (!cap) return;
    if (ms < 0) { out[0] = 0; return; }
    int64_t s = (ms + 500) / 1000;
    snprintf(out, cap, "%d:%02d", (int)(s / 60), (int)(s % 60));
}

/* 本地时间 HH:MM（真实核心没有时间标签时用；日期分组与相对日期在聊天页任务里做） */
void br_format_hhmm(int64_t ms, char *out, size_t cap) {
    if (ms <= 0) { snprintf(out, cap, "%s", ""); return; }
    time_t t = (time_t)(ms / 1000);
    struct tm tmv;
#if defined(_WIN32)
    if (localtime_s(&tmv, &t) != 0) { out[0] = 0; return; }
#else
    if (!localtime_r(&t, &tmv)) { out[0] = 0; return; }
#endif
    snprintf(out, cap, "%02d:%02d", tmv.tm_hour, tmv.tm_min);
}

static bool local_tm(int64_t ms, struct tm *out) {
    if (ms <= 0) return false;
    time_t t = (time_t)(ms / 1000);
#if defined(_WIN32)
    return localtime_s(out, &t) == 0;
#else
    return localtime_r(&t, out) != NULL;
#endif
}

bool bridge_same_day(int64_t a_ms, int64_t b_ms) {
    struct tm a, b;
    if (!local_tm(a_ms, &a) || !local_tm(b_ms, &b)) return false;
    return a.tm_year == b.tm_year && a.tm_yday == b.tm_yday;
}

void bridge_day_label(int64_t ms, int64_t now_ms, char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    struct tm t, n;
    if (!local_tm(ms, &t)) return;
    if (local_tm(now_ms, &n)) {
        if (t.tm_year == n.tm_year && t.tm_yday == n.tm_yday) { snprintf(out, cap, "%s", TR(convToday)); return; }
        /* 前一日：now 往回退到前一天的正午再比（跨年、夏令时都不受影响） */
        struct tm y = n;
        y.tm_mday -= 1;
        y.tm_hour = 12;
        y.tm_min = y.tm_sec = 0;
        y.tm_isdst = -1;
        time_t yt = mktime(&y);
        struct tm yl;
        if (yt != (time_t)-1 && local_tm((int64_t)yt * 1000, &yl) && t.tm_year == yl.tm_year && t.tm_yday == yl.tm_yday) {
            snprintf(out, cap, "%s", TR(convYesterday));
            return;
        }
        if (t.tm_year == n.tm_year) { snprintf(out, cap, "%02d/%02d", t.tm_mday, t.tm_mon + 1); return; }
    }
    snprintf(out, cap, "%02d/%02d/%04d", t.tm_mday, t.tm_mon + 1, t.tm_year + 1900);
}

void bridge_draft_summary(const char *text, char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    if (!text) return;
    const char *p = text;
    for (;;) { /* 首个非空行 */
        while (*p == ' ' || *p == '\t' || *p == '\r') p++;
        if (*p != '\n') break;
        p++;
    }
    const char *e = p;
    while (*e && *e != '\n') e++;
    while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
    size_t n = (size_t)(e - p);
    if (n > cap - 1) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)p[n] & 0xC0) == 0x80) n--; /* 不切在多字节字符中间 */
    }
    memcpy(out, p, n);
    out[n] = 0;
}

static bool id_in(const char *const *ids, int n, const char *id) {
    for (int i = 0; i < n; i++)
        if (ids[i] && strcmp(ids[i], id) == 0) return true;
    return false;
}

bool bridge_folder_match(const vm_folder *f, const vm_chat *c) {
    if (!f || !c || !c->id) return false;
    bool has_unread = c->unread > 0 || c->marked_unread;
    if (id_in(f->exclude_ids, f->n_exclude, c->id)) return false;
    if ((f->exclude_flags & VM_FX_MUTED) && c->muted) return false;
    if ((f->exclude_flags & VM_FX_READ) && !has_unread) return false;
    if ((f->exclude_flags & VM_FX_ARCHIVED) && c->archived) return false;
    if (id_in(f->include_ids, f->n_include, c->id)) return true;
    if (f->include_types == 0) return f->n_include == 0;
    bool priv = c->type == VM_ROOM_PRIVATE;
    return ((f->include_types & VM_FT_PRIVATE) && priv) || ((f->include_types & VM_FT_GROUP) && c->type == VM_ROOM_GROUP) ||
           ((f->include_types & VM_FT_UNREAD) && has_unread) || ((f->include_types & VM_FT_CUSTOMER) && c->customer) ||
           ((f->include_types & VM_FT_MUTED) && c->muted);
}

const char *bridge_unread_anchor(const vm_timeline *tl, int unread, bool *partial) {
    if (partial) *partial = false;
    if (!tl || unread <= 0) return NULL;
    const char *found = NULL;
    int n = 0;
    for (int i = tl->count - 1; i >= 0 && n < unread; i--) {
        const vm_msg *m = &tl->msgs[i];
        if (!m->id || m->me || m->deleted || m->kind == VM_K_DATE || m->kind == VM_K_UNREAD || m->kind == VM_K_SYSTEM ||
            m->kind == VM_K_RECALLED || m->kind == VM_K_DELETED)
            continue; /* 口径同服务端 unread_count：他人、未删除、非系统消息（复核 L8） */
        found = m->id;
        n++;
    }
    if (partial) *partial = found && n < unread;
    return found;
}

int br_av_from_id(const char *id) {
    unsigned h = 2166136261u;
    for (const char *p = id ? id : ""; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    return 1 + (int)(h % 7);
}

bool br_same_str(const char *a, const char *b) { return a && b && strcmp(a, b) == 0; }

bool br_nz(const char *s) { return s && *s; } /* 空串当没有（复核 L-7） */

void br_self_of(const bridge *b, const char **id, const char **name) {
    *id = NULL;
    *name = NULL;
    if (b->src.self) b->src.self(b->src.core, id, name);
}

/* ------------------------------------------------------------------ 会话列表转换 */


/* D14：群聊里正在输入的人的名字（同 iOS ChatTypingText：最多 2 个、超出 +N；解析不到的成员忽略，全部解析不到则为空串）。
 * 名字依次取好友列表、当前打开的群成员表、已加载的时间线与会话末条里这个人发过的消息、核心的用户资料缓存（都不做 IO） */
static void typing_names(const bridge *b, const cc_chat_row *row, vm_chat *v) {
    v->typing_names[0] = 0;
    if (!v->typing || v->type != VM_ROOM_GROUP || !b->src.typing_users) return;
    char buf[2048];
    int total = b->src.typing_users(b->src.core, v->id, 16, buf, sizeof buf);
    if (total <= 0) return;
    jl_doc *ids = jl_parse(buf, strlen(buf), NULL, 0);
    const jl_val *arr = jl_root(ids);
    char names[16][64];
    int nn = 0;
    for (size_t i = 0; arr && i < jl_count(arr) && nn < 16; i++) {
        const jl_val *e = jl_at(arr, i);
        const char *uid = e && e->type == JL_STR ? e->str : NULL;
        if (!br_nz(uid)) continue;
        const char *name = NULL;
        const vm_user *f = bridge_friend_find(b, uid);
        if (f && br_nz(f->display_name) && !br_same_str(f->display_name, uid)) name = f->display_name;
        if (!name && b->room[0] && !strcmp(b->room, v->id) && b->prof.state == VM_LOAD_READY)
            for (int k = 0; k < b->prof.nmembers && !name; k++)
                if (br_same_str(b->prof.members[k].id, uid) && br_nz(b->prof.members[k].name) && !br_same_str(b->prof.members[k].name, uid))
                    name = b->prof.members[k].name;
        if (!name && b->tl_view && b->room[0] && !strcmp(b->room, v->id))
            for (size_t k = b->tl_view->count; k > 0 && !name; k--) {
                const cc_message *m = &b->tl_view->items[k - 1].msg;
                if (br_same_str(m->sender_id, uid))
                    name = br_member_name(b, v->id, 1, uid, m->sender_nickname, m->sender_username, BRIDGE_ROLE_UNKNOWN);
            }
        const cc_message_preview *lm = row->chat.last_message;
        if (!name && lm && br_same_str(lm->sender_id, uid))
            name = br_member_name(b, v->id, 1, uid, lm->sender_nickname, lm->sender_username, BRIDGE_ROLE_UNKNOWN);
        if (name && (!br_nz(name) || br_same_str(name, uid))) name = NULL;
        jl_doc *pd = name ? NULL : br_get_doc(b, GJ_PROFILE, uid);
        const jl_val *po = jl_root(pd);
        if (po) {
            const char *nm = br_member_name(b, v->id, 1, uid, br_first_nz(jl_str(po, "display_name"), jl_str(po, "nickname"), NULL),
                                            jl_str(po, "username"), BRIDGE_ROLE_UNKNOWN);
            if (br_nz(nm) && !br_same_str(nm, uid)) name = nm;
        }
        if (name) br_copy_utf8(names[nn++], sizeof names[0], name);
        jl_free(pd);
    }
    jl_free(ids);
    if (!nn) return;
    int shown = nn < 2 ? nn : 2;
    char out[sizeof v->typing_names];
    snprintf(out, sizeof out, "%s", names[0]);
    if (shown == 2) snprintf(out + strlen(out), sizeof out - strlen(out), ", %s", names[1]);
    if (nn > 2) snprintf(out + strlen(out), sizeof out - strlen(out), " +%d", nn - 2);
    br_copy_utf8(v->typing_names, sizeof v->typing_names, out);
}

vm_avsrc bridge_avsrc(int kind, const char *owner, const char *key, const char *url) {
    vm_avsrc a = { 0, NULL, NULL, NULL };
    if (!br_nz(owner) || (!br_nz(key) && !br_nz(url))) return a;
    a.kind = kind;
    a.owner = owner;
    a.key = br_nz(key) ? key : NULL;
    a.url = br_nz(url) ? url : NULL;
    return a;
}
bool bridge_avatar_ref(const vm_avsrc *s, cc_image_ref *out, char *ver, size_t cap) {
    if (!s || !s->kind || !br_nz(s->owner) || !out || !ver || cap < 8) return false;
    size_t on = strlen(s->owner);
    if (on > 256) return false;
    for (size_t i = 0; i < on; i++) {
        char ch = s->owner[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || ch == '-')) return false;
    }
    int n = br_nz(s->key) ? snprintf(ver, cap, "%s", s->key) : br_nz(s->url) ? snprintf(ver, cap, "url:%s", s->url) : 0;
    if (n <= 0 || n > 1024 || (size_t)n >= cap) return false;
    for (int i = 0; i < n; i++)
        if ((unsigned char)ver[i] < 0x20 || ver[i] == 0x7f) return false;
    memset(out, 0, sizeof *out);
    out->kind = s->kind;
    out->owner = s->owner;
    out->version = ver;
    out->max_px = BRIDGE_AVATAR_MAX_PX;
    return true;
}

static void convert_chat(const bridge *b, const cc_chat_row *row, const char *self_id, vm_chat *v) {
    const cc_chat *c = &row->chat;
    memset(v, 0, sizeof *v);
    bridge_chat_extra x;
    memset(&x, 0, sizeof x);
    if (b->src.chat_extra) b->src.chat_extra(b->src.core, c->room_id, &x);
    v->id = c->room_id;
    v->type = c->room_type == CC_ROOM_FAVORITE ? VM_ROOM_SAVED : c->room_type == CC_ROOM_GROUP ? VM_ROOM_GROUP : VM_ROOM_PRIVATE;
    if (v->type == VM_ROOM_PRIVATE) {
        /* 备注优先（v3 能力保留，spec 011）：有好友备注时列表与聊天标题显示备注，昵称在资料面板；无备注退回昵称 */
        /* 改备注只更新核心的好友缓存、不回写会话行：好友缓存里找得到这位好友时以它的备注为准（含清空备注），找不到才用会话行 */
        const char *remark = br_nz(c->friend_remark) ? c->friend_remark : NULL;
        const vm_user *fu = br_nz(c->friend_user_id) && bridge_friends(b)->state == VM_LOAD_READY ? bridge_friend_find(b, c->friend_user_id) : NULL;
        if (fu) {
            br_copy_utf8(v->remark_buf, sizeof v->remark_buf, br_nz(fu->remark) ? fu->remark : "");
            remark = v->remark_buf[0] ? v->remark_buf : NULL;
        }
        v->name = remark ? remark : br_nz(c->friend_nickname) ? c->friend_nickname : br_nz(c->friend_username) ? c->friend_username : c->display_name;
        v->remark = remark;
        v->nickname = br_nz(c->friend_nickname) ? c->friend_nickname : NULL;
        v->username = br_nz(c->friend_username) ? c->friend_username : NULL;
        v->peer_id = br_nz(c->friend_user_id) ? c->friend_user_id : NULL;
    } else {
        v->name = c->display_name;
        if (v->type == VM_ROOM_GROUP) v->description = br_nz(c->description) ? c->description : NULL;
    }
    if (!v->name) v->name = v->type == VM_ROOM_SAVED ? TR(chatFavoriteTitle) : v->type == VM_ROOM_PRIVATE ? TR(chatPrivateFallback) : c->room_id;
    v->av = x.av >= 1 && x.av <= 7 ? x.av : br_av_from_id(c->room_id);
    if (v->type == VM_ROOM_GROUP) v->avs = bridge_avsrc(CC_IMAGE_ROOM_AVATAR, c->room_id, c->avatar_object_key, c->avatar_url);
    else if (v->type == VM_ROOM_PRIVATE) v->avs = bridge_avsrc(CC_IMAGE_USER_AVATAR, c->friend_user_id, c->avatar_object_key, c->avatar_url);
    v->pinned = c->is_pinned;
    v->muted = c->is_muted;
    v->muted_until_ms = c->is_muted && c->muted_until_ms > 0 ? c->muted_until_ms : 0;
    if (v->muted_until_ms > 0 && v->muted_until_ms <= br_now_ms_of(b)) { v->muted = false; v->muted_until_ms = 0; }   /* 定时静音已到期 */
    v->peer_account_deleted = c->peer_deleted;
    if (c->peer_deleted && v->type == VM_ROOM_PRIVATE && v->name && v->name[0]) {   /* 名字后加“（已注销）”（同移动端） */
        char t[256];
        TRF(t, v4NameAccountDeleted, UI_ARG_STR("name", v->name));
        br_copy_utf8(v->name_buf, sizeof v->name_buf, t);
        v->name = v->name_buf;
    }
    v->unread = c->unread_count;
    v->mention_n = c->unread_mention_count > 0 ? c->unread_mention_count : 0;   /* 024 */
    v->mention_first = br_nz(c->first_unread_mention_message_id) ? c->first_unread_mention_message_id : NULL;
    v->last_read_ms = c->last_read_at_ms;
    v->typing = (row->flags & CC_CHAT_ROW_TYPING) != 0;
    typing_names(b, row, v);
    v->online = x.online;
    v->last_seen = x.last_seen;
    /* 在线状态缓存（cc_presence_get，不做 IO；022 T025）：有就以它为准 */
    cc_presence pr;
    if (v->peer_id && b->src.presence_get && b->src.presence_get(b->src.core, v->peer_id, &pr) == 0) {
        v->online = pr.online;
        v->last_seen = NULL;
        if (!pr.online) {
            bridge_presence_label(&pr, br_now_ms_of(b), v->last_seen_buf, sizeof v->last_seen_buf);
            if (v->last_seen_buf[0]) v->last_seen = v->last_seen_buf;
        }
    }
    v->customer = x.customer || (v->type == VM_ROOM_PRIVATE && br_nz(c->friend_remark)); /* 客户 = 设了备注的私聊（同 ChatFolder） */
    v->archived = (row->flags & CC_CHAT_ROW_ARCHIVED) != 0;
    v->marked_unread = c->marked_unread;
    if ((row->flags & CC_CHAT_ROW_DRAFT) && br_nz(row->draft)) { /* 草稿摘要以核心快照为准（022 T030）；拷进本行（复核 M2） */
        snprintf(v->draft_buf, sizeof v->draft_buf, "%s", row->draft);
        v->draft = v->draft_buf;
    }
    v->translate_mode = c->translate_mode;
    br_copy_utf8(v->translate_peer_lang, sizeof v->translate_peer_lang, c->translate_peer_lang);
    v->notify_mode = c->notification_settings;
    v->mention = x.mention || v->mention_n > 0;   /* 夹具旧字段 ui.mention 或核心给的未读 @ 数（024） */
    v->notify = !x.notify_off && !v->muted;   /* 通知开关与静音在服务端是同一个 notification_settings */
    v->members = x.members;
    v->online_n = x.online_n;
    v->phone = x.phone;
    v->bio = x.bio;
    v->invite_link = x.invite_link;
    /* 待发预览（022 T031 核心 cc_chat_row.pending）：比 last_message 新的本人待发行，预览、类型、时间、发送者都按它 */
    const cc_message_preview *pend = row->pending;
    const cc_message_preview *lm = pend ? pend : c->last_message;
    v->last_text = lm && lm->content ? lm->content : "";
    if (strstr(v->last_text, "[")) {   /* 服务端摘要里的中文占位按当前语言显示 */
        br_ph_apply(v->last_text, v->last_text_buf, sizeof v->last_text_buf, false);
        v->last_text = v->last_text_buf;
    }
    if (x.last_time) v->last_time = x.last_time;
    else {
        br_format_hhmm(lm ? lm->created_at_ms : 0, v->last_time_buf, sizeof v->last_time_buf);
        v->last_time = v->last_time_buf;
    }
    if (lm) {
        v->last_out = pend != NULL || br_same_str(lm->sender_id, self_id);   /* 待发行恒为本人（群聊不加他人前缀） */
        if (v->type == VM_ROOM_GROUP)
            v->last_sender = v->last_out ? TR(v4GrpYou)   /* 后台开关打开且受限时不回落用户名（022 T041） */
                                         : br_member_name(b, v->id, 1, lm->sender_id, lm->sender_nickname, lm->sender_username, BRIDGE_ROLE_UNKNOWN);
        v->last_attach = lm->type == CC_MSG_IMAGE ? VM_AT_IMAGE : lm->type == CC_MSG_AUDIO ? VM_AT_VOICE : lm->type == CC_MSG_FILE ? VM_AT_FILE : VM_AT_NONE;
    }
    if (pend) {
        /* 待发行的发送状态（cc_chat_row.last_delivery）：时钟 / 叹号 / 不确定，挂在待发预览上（替代 T030b 复核 M3 的临时处理） */
        v->last_status = row->last_delivery == CC_DELIVERY_FAILED ? VM_ST_FAILED : row->last_delivery == CC_DELIVERY_UNCERTAIN ? VM_ST_UNCERTAIN
                       : VM_ST_PENDING;
    } else if (v->last_out) {
        /* 本人末条的勾（cc_chat_row.last_receipt，同 Android outgoingRead）：单勾 / 双勾 */
        v->last_status = row->last_receipt == CC_RECEIPT_READ ? VM_ST_READ : row->last_receipt == CC_RECEIPT_SENT ? VM_ST_SENT : VM_ST_NONE;
    }
}

static void chats_free(chat_store *s) {
    free(s->rows);
    s->rows = NULL;
    s->count = 0;
}

static void folders_free(bridge *b) {
    jl_free(b->folders_doc);
    free(b->folders);
    free(b->folder_ids);
    b->folders_doc = NULL;
    b->folders = NULL;
    b->folder_ids = NULL;
}

/* folders_json：{"supported":bool,"max_folders":n,"folders":[{id,name,emoji,include_types,exclude_flags,
 * include_room_ids,exclude_room_ids,position,deleted_at}…]}（核心已按 position 排好）；缺 id / name 或已删除的跳过 */
static int parse_folders(bridge *b, const char *json) {
    folders_free(b);
    b->fold.max = 20;
    b->fold.unsupported = false;
    if (!json || !json[0]) return 0;
    b->folders_doc = jl_parse(json, strlen(json), NULL, 0);
    b->fold.max = (int)jl_num(jl_root(b->folders_doc), "max_folders", 20);
    b->fold.unsupported = !jl_bool(jl_root(b->folders_doc), "supported", true);
    const jl_val *arr = jl_get(jl_root(b->folders_doc), "folders");
    size_t n = jl_count(arr), nid = 0;
    for (size_t i = 0; i < n; i++)
        nid += jl_count(jl_get(jl_at(arr, i), "include_room_ids")) + jl_count(jl_get(jl_at(arr, i), "exclude_room_ids"));
    if (!n) return 0;
    b->folders = calloc(n, sizeof(vm_folder));
    b->folder_ids = calloc(nid ? nid : 1, sizeof(const char *));
    if (!b->folders || !b->folder_ids) { folders_free(b); return 0; }
    int k = 0;
    size_t used = 0;
    for (size_t i = 0; i < n; i++) {
        const jl_val *o = jl_at(arr, i);
        const jl_val *del = jl_get(o, "deleted_at");
        if (!br_nz(jl_str(o, "id")) || !br_nz(jl_str(o, "name")) || (del && del->type != JL_NULL)) continue;
        vm_folder *f = &b->folders[k++];
        f->id = jl_str(o, "id");
        f->name = jl_str(o, "name");
        f->emoji = br_nz(jl_str(o, "emoji")) ? jl_str(o, "emoji") : NULL;
        f->include_types = (int)jl_num(o, "include_types", 0);
        f->exclude_flags = (int)jl_num(o, "exclude_flags", 0);
        const char *keys[2] = { "include_room_ids", "exclude_room_ids" };
        for (int w = 0; w < 2; w++) {
            const jl_val *ids = jl_get(o, keys[w]);
            const char **start = &b->folder_ids[used];
            int cnt = 0;
            for (size_t j = 0; j < jl_count(ids); j++) {
                const jl_val *s = jl_at(ids, j);
                if (s && s->type == JL_STR && s->str[0]) { b->folder_ids[used++] = s->str; cnt++; }
            }
            if (w == 0) { f->include_ids = start; f->n_include = cnt; }
            else { f->exclude_ids = start; f->n_exclude = cnt; }
        }
    }
    return k;
}

static void rebuild_chats(bridge *b) {
    chats_free(&b->chats);
    const cc_chat_list_view *v = b->list_view;
    int archived = 0;
    if (v && v->count) {
        b->chats.rows = calloc(v->count, sizeof(vm_chat));
        if (b->chats.rows) {
            const char *sid, *sname;
            br_self_of(b, &sid, &sname);
            for (size_t i = 0; i < v->count; i++) {
                convert_chat(b, &v->rows[i], sid, &b->chats.rows[i]);
                if (b->chats.rows[i].archived) archived++;
            }
            b->chats.count = (int)v->count;
        }
    }
    b->list_vm.generation = b->list_gen;
    b->list_vm.rows = b->chats.rows;
    b->list_vm.count = b->chats.count;
    b->list_vm.loading = v && (v->flags & CC_VIEW_LOADING);
    b->list_vm.stale = v && (v->flags & CC_VIEW_STALE);
    b->list_vm.error = v ? v->error : 0;
    b->list_vm.archived = archived;
    b->list_vm.nfolders = parse_folders(b, v ? v->folders_json : NULL);
    b->list_vm.folders = b->folders;
}

/* ------------------------------------------------------------------ 快照重取 */

static void reacquire_list(bridge *b, uint64_t gen) {
    const cc_chat_list_view *nv = b->src.chat_list_acquire(b->src.core);
    b->src.chat_list_release(b->list_view);
    b->list_view = nv;
    b->list_gen = nv ? nv->generation : gen;
    rebuild_chats(b);
}

static void reacquire_timeline(bridge *b, uint64_t gen) {
    const cc_timeline_view *nv = b->room[0] ? b->src.timeline_acquire(b->src.core, b->room) : NULL;
    b->src.timeline_release(b->tl_view);
    b->tl_view = nv;
    b->tl_gen = nv ? nv->generation : gen;
    br_rebuild_msgs(b);
}
static void grave_free(bridge *b, int kind, void *p) {
    if (kind == GV_DOC) jl_free(p);
    else if (kind == GV_VIEW) b->src.timeline_release(p);
    else free(p);
}
/* 退役（见 struct bridge 的 graves）；登记表放不下（内存不足）时只能当场释放 */
void br_bury(bridge *b, int kind, const void *p) {
    if (!p) return;
    if (b->ngraves == b->gcap) {
        int cap = b->gcap ? b->gcap * 2 : 32;
        void *ng = realloc(b->graves, sizeof(b->graves[0]) * (size_t)cap);
        if (!ng) { grave_free(b, kind, (void *)p); return; }
        b->graves = ng;
        b->gcap = cap;
    }
    b->graves[b->ngraves].kind = kind;
    b->graves[b->ngraves++].p = (void *)p;
}
static void free_retired(bridge *b) {
    for (int i = 0; i < b->ngraves; i++) grave_free(b, b->graves[i].kind, b->graves[i].p);
    b->ngraves = 0;
}

bridge *bridge_create(const bridge_source *src) {
    if (!src || !src->views_generation || !src->chat_list_acquire || !src->chat_list_generation || !src->chat_list_release ||
        !src->timeline_acquire || !src->timeline_generation || !src->timeline_release)
        return NULL;
    bridge *b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->src = *src;
    b->next_deadline = -1;
    b->pao_dirty = true;
    br_pao_refresh(b);
    b->stale_text = false;
    rebuild_chats(b);
    br_rebuild_msgs(b);
    return b;
}

static void op_ids_free(char **ids, int n);
void bridge_destroy(bridge *b) {
    if (!b) return;
    b->src.chat_list_release(b->list_view);
    b->src.timeline_release(b->tl_view);
    chats_free(&b->chats);
    br_msgs_free(&b->msgs);
    folders_free(b);
    br_dpend_write(b);   /* 防抖中的草稿在退出前落下（核心在 bridge 之后销毁） */
    br_sel_clear(b);
    free(b->sel);
    for (int i = 0; i < b->nops; i++) op_ids_free(b->ops[i].ids, b->ops[i].nids);
    b->src.cancel = NULL; /* 销毁期间不再回调正在退出的核心取消在途请求 */
    b->reads_req = 0;   /* 不再取消（来源可能已在退出） */
    br_room_extras_reset(b);   /* 含 rx_reset */
    br_favs_free(b);
    br_fwd_drop_all(b);
    br_tools_free(b);
    br_friends_free(b);
    br_us_free(b);
    br_acct_free(b);
    br_sub_free(b);
    br_groups_free(b);
    br_names_free(b);
    br_emoji_free(b);
    br_stkpk_free(b);
    br_storage_free(b);
    br_asr_free(b);
    free_retired(b);   /* 最后：上面的重置也会退役 */
    free(b->graves);
    free(b);
}

/* 末条变了：数出接在原末条之后的新消息里别人发的条数（原末条不在新窗口里 = 窗口被换掉，不算“新到”） */
static void count_appended(bridge *b, const char *old_tail) {
    b->appended = 0;
    int from = -1;
    for (int i = b->msgs.count - 1; i >= 0; i--)
        if (b->msgs.msgs[i].id && strcmp(b->msgs.msgs[i].id, old_tail) == 0) { from = i; break; }
    if (from >= 0)
        for (int i = from + 1; i < b->msgs.count; i++) {
            const vm_msg *m = &b->msgs.msgs[i];
            if (m->id && !m->me && m->kind != VM_K_DATE) b->appended++;
        }
    for (int i = b->msgs.count - 1; i >= 0; i--)
        if (b->msgs.msgs[i].id) { /* 只认本端刚发出的那条：末条是自己的本地待发行（复核 L1） */
            b->tail_mine = b->sent_pending && b->msgs.msgs[i].me && b->msgs.msgs[i].local;
            if (b->tail_mine) b->sent_pending = false;
            break;
        }
}

bool bridge_sync(bridge *b, double now) {
    if (!b) return false;
    free_retired(b);
    b->tail_changed = false;
    b->tl_arrived = false;
    b->tl_became_ready = false;
    b->appended = 0;
    b->tail_mine = false;
    b->now = now;
    b->e2ee = b->src.e2ee_active ? b->src.e2ee_active(b->src.core) : 0;
    if (b->room[0] && b->src.send_check) {   /* FR-027：模式未知不再当作“不是 E2EE”（转发等入口也按不允许） */
        int ck = b->src.send_check(b->src.core, b->room);
        if (ck == CC_SEND_DENY_E2EE) b->e2ee = 1;
        else if (ck == CC_SEND_DENY_MODE_UNKNOWN) b->e2ee = -1;
    }
    if (b->src.tick) b->next_deadline = b->src.tick(b->src.core, now);
    if (b->dpend.on) { /* 草稿防抖：到点写进核心，否则把时间点并进下一次唤醒 */
        if (now >= b->dpend.due) br_dpend_write(b);
        else if (b->next_deadline < 0 || b->dpend.due - now < b->next_deadline) b->next_deadline = b->dpend.due - now;
    }
    if (b->src.poll_events) { /* 假核心的命令结果（真实核心经 app 转来） */
        const cc_event *ev = NULL;
        size_t n = b->src.poll_events(b->src.core, &ev);
        for (size_t i = 0; i < n; i++) bridge_on_event(b, &ev[i]);
    }
    br_friends_sync(b);   /* 好友缓存变了：重取并转换（022 T040） */
    br_us_sync(b);        /* 用户设置缓存变了：重取（022 T050） */
    br_groups_sync(b);    /* 我的群 / 群邀请缓存变了：重取并转换（022 T041） */
    if (b->pao_dirty) br_pao_refresh(b);   /* 群成员资料仅群主 / 管理员可见：变了时下面按 stale_text 重建（022 T041） */
    bool relabel = b->stale_text;
    if (relabel) { /* 视图模型里的兜底名称、“你”等文案是转换时按当时语言取的：快照不变也重建 */
        b->stale_text = false;
        rebuild_chats(b);
        br_rebuild_msgs(b);
    }
    if (b->peer_dirty) { /* 对方水位前进：快照没变也重算双勾 */
        b->peer_dirty = false;
        br_rebuild_msgs(b);
        relabel = true;
    }
    br_presence_poll(b, now);   /* 在线状态轮询（022 T025） */
    br_rx_pump(b, now);         /* 历史消息回应的惰性加载（复核 M1） */
    br_tools_sync(b);           /* 接收自动翻译（022 T035） */
    if (b->list_dirty) {     /* 在线状态变了：会话行的在线 / 最后在线重算 */
        b->list_dirty = false;
        rebuild_chats(b);
        relabel = true;
    }
    uint64_t g = b->src.views_generation(b->src.core);
    if (b->synced && g == b->views_gen) return relabel;
    b->synced = true;
    b->views_gen = g;
    bool changed = relabel;
    uint64_t lg = b->src.chat_list_generation(b->src.core);
    if (lg != b->list_gen || (lg != 0 && !b->list_view)) {
        reacquire_list(b, lg);
        changed = true;
    }
    if (b->room[0]) {
        uint64_t tg = b->src.timeline_generation(b->src.core, b->room);
        if (tg != b->tl_gen || (tg != 0 && !b->tl_view)) {
            reacquire_timeline(b, tg);
            changed = true;
            const char *t = br_tail_id_of(b);
            if (strcmp(t, b->tail_id) != 0) {
                b->tail_changed = b->tail_id[0] != 0;
                b->tl_arrived = b->tail_id[0] == 0; /* 打开时还没加载、现在到了（T087 复核 M-2） */
                if (b->tail_changed) count_appended(b, b->tail_id);
                snprintf(b->tail_id, sizeof b->tail_id, "%s", t);
            }
            if (!b->tl_ready && br_view_ready(b->tl_view)) b->tl_ready = b->tl_became_ready = true;
        }
    }
    return changed;
}

double bridge_next_deadline(const bridge *b) { return b ? b->next_deadline : -1; }
const vm_chat_list *bridge_chat_list(const bridge *b) { return &b->list_vm; }
const vm_timeline *bridge_timeline(const bridge *b) { return &b->tl_vm; }
const char *bridge_current_room(const bridge *b) { return b->room[0] ? b->room : NULL; }
bool bridge_timeline_tail_changed(const bridge *b) { return b->tail_changed; }
bool bridge_timeline_arrived(const bridge *b) { return b->tl_arrived; }
int bridge_timeline_appended(const bridge *b) { return b->appended; }
bool bridge_timeline_tail_mine(const bridge *b) { return b->tail_mine; }
bool bridge_older_failed(const bridge *b) { return b->older_failed; }
bool bridge_newer_failed(const bridge *b) { return b->newer_failed; }
bool bridge_timeline_ready(const bridge *b) { return b->tl_ready; }
bool bridge_timeline_became_ready(const bridge *b) { return b->tl_became_ready; }
int bridge_take_incoming(bridge *b) {
    int n = b->incoming;
    b->incoming = 0;
    return n;
}

int bridge_chat_index(const bridge *b, const char *room_id) {
    if (!room_id) return -1;
    for (int i = 0; i < b->chats.count; i++)
        if (strcmp(b->chats.rows[i].id, room_id) == 0) return i;
    return -1;
}
const vm_chat *bridge_find_chat(const bridge *b, const char *room_id) {
    int i = bridge_chat_index(b, room_id);
    return i < 0 ? NULL : &b->chats.rows[i];
}
const vm_chat *bridge_current_chat(const bridge *b) { return b->room[0] ? bridge_find_chat(b, b->room) : NULL; }

const char *bridge_self_id(const bridge *b) {
    const char *id, *name;
    br_self_of(b, &id, &name);
    return br_nz(id) ? id : NULL;
}

const char *bridge_self_name(const bridge *b) {
    const char *id, *name;
    br_self_of(b, &id, &name);
    return name ? name : "";
}

/* ------------------------------------------------------------------ 命令 */

bool bridge_open_room(bridge *b, const char *room_id) {
    if (!b || !room_id || bridge_chat_index(b, room_id) < 0) return false;
    if (strcmp(b->room, room_id) != 0) {
        /* 旧时间线退役到下一帧再释放（本帧的页面可能还拿着它的指针；同一帧里换两次也不提前释放，复核 H1） */
        br_bury(b, GV_VIEW, b->tl_view);
        br_bury(b, GV_MEM, b->msgs.msgs);
        b->tl_view = NULL;
        b->msgs.msgs = NULL;
        b->msgs.count = 0;
        if (b->room[0] && b->src.auto_download_cancel) b->src.auto_download_cancel(b->src.core, b->room);
        if (b->room[0] && b->src.timeline_close) b->src.timeline_close(b->src.core, b->room);
        snprintf(b->room, sizeof b->room, "%s", room_id);
        b->older_req = b->newer_req = 0;
        b->older_failed = b->newer_failed = false;
        b->incoming = 0;
        b->sent_pending = false;
        br_sel_clear(b);   /* 多选只属于原会话（022 T030） */
        br_room_extras_reset(b);   /* 资料、媒体、置顶、已读详情只属于原会话（022 T025 / T031） */
        reacquire_timeline(b, b->src.timeline_generation(b->src.core, b->room));
        snprintf(b->tail_id, sizeof b->tail_id, "%s", br_tail_id_of(b));
        b->tl_ready = br_view_ready(b->tl_view);   /* 已经可定落点时由打开方直接定，不再报 became_ready */
    }
    if (b->src.open_room) b->src.open_room(b->src.core, room_id);
    {   /* 按自动下载偏好补下载已加载历史里的附件（Android autoDownloadMissingAttachments） */
        const vm_chat *ac = bridge_find_chat(b, room_id);
        if (ac && b->src.auto_download_room) b->src.auto_download_room(b->src.core, room_id, ac->type != VM_ROOM_PRIVATE);
    }
    /* 私聊对方操作记录（核心在未开通权益时不请求；结果经 CC_EV_PEER_EVENTS 到达后重建） */
    const vm_chat *oc = bridge_find_chat(b, room_id);
    if (oc && oc->type == VM_ROOM_PRIVATE && b->src.peer_events_load) b->src.peer_events_load(b->src.core, room_id);
    /* 群：角色还不知道时加载群资料（撤回他人、置顶、@所有人的权限）；置顶列表（核心缓存，CC_EV_PINS 后重建）。022 T025 / T031 */
    bridge_group_ensure(b);
    if (!b->blocked && b->src.pinned_load) b->src.pinned_load(b->src.core, room_id);
    b->pins_dirty = true;
    return true;
}

void bridge_set_blocked(bridge *b, bool blocked) {
    if (b) b->blocked = blocked;
}
bool bridge_blocked(const bridge *b) { return b && b->blocked; }
void bridge_relabel(bridge *b) {
    if (b) b->stale_text = true;
}

bool bridge_send_text(bridge *b, const char *text) {
    if (b->blocked || !b->room[0] || !b->src.send_text) return false;
    if (!b->src.send_text(b->src.core, b->room, text)) return false;   /* 核心没受理（复核 L4）：调用方保留正文 */
    b->sent_pending = true;
    return true;
}
bool bridge_retry(bridge *b, const char *msg_id) {
    if (b->blocked || !b->room[0] || !msg_id || !b->src.retry) return true;
    const vm_msg *m = br_msg_by_id(b, msg_id);
    /* 附件（含语音）待发行：重发登记请求号（T032 复核修复轮 L2 / L3）；贴纸没有上传，按贴纸登记（T033/T034 复核 4） */
    bridge_sticker sst;
    bool stk = m && m->sticker && br_sticker_of_msg(b, m, &sst);   /* 先拷：来源可能在回调里改时间线 */
    bool att = !stk && m && m->natt > 0 && (m->kind == VM_K_IMAGE || m->kind == VM_K_FILE || m->kind == VM_K_VOICE);
    if (att && br_up_running(b, msg_id)) return true;   /* 连点：上一次重发还在途，不再提交、不顶掉它的请求号 */
    if (att && !br_up_can_take(b, msg_id)) return false;
    char lid[CC_SEND_LOCAL_ID_LEN];
    br_copy_utf8(lid, sizeof lid, msg_id);   /* 来源可能在回调里改时间线：先拷 */
    cc_req r = b->src.retry(b->src.core, b->room, lid);
    if (r && att) br_up_track(b, b->room, lid, r);
    if (r && stk) br_sticker_retry_track(b, &sst, r);
    return true;
}
static void op_ids_free(char **ids, int n) {
    for (int i = 0; i < n; i++) free(ids[i]);
    free(ids);
}
/* 操作表满了被丢掉的命令：靠请求号判断在途的状态一并复位（结果再到也认不出了） */
static void op_dropped(bridge *b, int kind, cc_req req, int total, const char *room) {
    switch (kind) {
    case OP_OLDER: if (req == b->older_req) b->older_req = 0; break;
    case OP_NEWER: if (req == b->newer_req) b->newer_req = 0; break;
    case OP_GROUP: if (req == b->grp.req) b->grp.req = 0; break;
    case OP_PROFILE: if (req == b->prof_req) { b->prof_req = 0; b->prof_dirty = true; } break;
    case OP_MEDIA:
        if (total >= 0 && total < VM_MEDIA_TABS && req == b->media[total].req) {
            b->media[total].req = 0;
            if (b->media[total].vm.state == VM_LOAD_LOADING) b->media[total].vm.state = VM_LOAD_FAILED;
        }
        break;
    case OP_FAVS: if (req == b->fav_req) { b->fav_req = 0; b->favs_vm.state = VM_LOAD_FAILED; } break;
    case OP_READS: if (req == b->reads_req) { b->reads_req = 0; b->reads.state = VM_LOAD_FAILED; } break;
    case OP_RXLOAD: if (b->rx_inflight > 0 && strcmp(room, b->room) == 0) b->rx_inflight--; break;
    default: break;
    }
}
/* 撤回 / 删除在途的消息 id 记在操作上（022 T030 复核 L5：在途时菜单与多选排除它们，不重复提交） */
void br_track_ids(bridge *b, cc_req req, int kind, const char *room, int total, bool leave, const char *const *ids, int nids) {
    if (!req) return;
    if (b->nops == BRIDGE_OPS_MAX) {
        /* 满了丢一条（结果早该到了）：先丢最旧的“只为提示”的（列表操作、跳转），没有再丢最旧的非编辑的（编辑不丢：界面在等它
         * 解除在途，复核 L7）；丢掉的若是靠请求号判在途的（群资料、资料、媒体、收藏、已读详情、翻页、回应加载），同时把在途清掉，
         * 否则它永远不会再请求（T031 独立复核 L4） */
        int k = -1;
        for (int i = 0; i < b->nops && k < 0; i++)
            if (b->ops[i].kind == OP_LIST || b->ops[i].kind == OP_JUMP) k = i;
        for (int i = 0; i < b->nops && k < 0; i++)
            if (b->ops[i].kind != OP_EDIT) k = i;
        if (k < 0) k = 0;
        op_dropped(b, b->ops[k].kind, b->ops[k].req, b->ops[k].total, b->ops[k].room);
        op_ids_free(b->ops[k].ids, b->ops[k].nids);
        memmove(&b->ops[k], &b->ops[k + 1], sizeof b->ops[0] * (size_t)(BRIDGE_OPS_MAX - 1 - k));
        b->nops--;
    }
    b->ops[b->nops].req = req;
    b->ops[b->nops].kind = kind;
    b->ops[b->nops].total = total;
    b->ops[b->nops].leave = leave;
    snprintf(b->ops[b->nops].room, sizeof b->ops[b->nops].room, "%s", room ? room : "");
    b->ops[b->nops].ids = NULL;
    b->ops[b->nops].nids = 0;
    char **cp = nids > 0 ? calloc((size_t)nids, sizeof(char *)) : NULL;
    for (int i = 0; cp && i < nids; i++) {
        size_t n = strlen(ids[i]);
        cp[i] = malloc(n + 1);
        if (!cp[i]) { op_ids_free(cp, i); cp = NULL; break; }
        memcpy(cp[i], ids[i], n + 1);
    }
    if (cp) { b->ops[b->nops].ids = cp; b->ops[b->nops].nids = nids; }
    b->nops++;
}
void br_track_ex(bridge *b, cc_req req, int kind, const char *room, int total, bool leave) { br_track_ids(b, req, kind, room, total, leave, NULL, 0); }
void br_track(bridge *b, cc_req req, int kind) { br_track_ex(b, req, kind, NULL, 0, false); }

static bool can_op(const bridge *b, const char *room_id) { return !b->blocked && room_id && room_id[0]; }

/* 静音前的档位：静音时记下（“仅提及”取消静音后回到“仅提及”；服务端静音时不保留原档位，复核 L3）。只在内存 */
static int muted_from_find(const bridge *b, const char *room) {
    for (int i = 0; i < b->nmuted_from; i++)
        if (strcmp(b->muted_from[i].room, room) == 0) return i;
    return -1;
}
static void set_mute_mode(bridge *b, const char *room_id, bool muted, int64_t seconds) {
    const vm_chat *c = bridge_find_chat(b, room_id);
    int k = muted_from_find(b, room_id);
    int mode = CC_NOTIFY_ALL;
    if (muted) {
        mode = CC_NOTIFY_MUTED;
        int cur = c ? c->notify_mode : CC_NOTIFY_ALL;
        if (cur != CC_NOTIFY_MUTED) {
            if (k < 0 && b->nmuted_from < (int)(sizeof b->muted_from / sizeof b->muted_from[0])) k = b->nmuted_from++;
            if (k >= 0) {
                snprintf(b->muted_from[k].room, sizeof b->muted_from[k].room, "%s", room_id);
                b->muted_from[k].mode = cur;
            }
        }
    } else if (k >= 0) {
        mode = b->muted_from[k].mode;
        b->muted_from[k] = b->muted_from[--b->nmuted_from];
    } else if (c && c->notify_mode != CC_NOTIFY_MUTED) {
        mode = c->notify_mode;   /* 本来就没静音：保持原档位 */
    }
    br_track(b, b->src.set_notify_mode(b->src.core, room_id, mode, seconds), OP_LIST);
}
void bridge_set_muted(bridge *b, const char *room_id, bool muted) {
    if (!can_op(b, room_id)) return;
    if (b->src.set_notify_mode) set_mute_mode(b, room_id, muted, 0);
    else if (b->src.set_muted) br_track(b, b->src.set_muted(b->src.core, room_id, muted), OP_LIST);
}
void bridge_set_muted_for(bridge *b, const char *room_id, int64_t seconds) {
    if (!can_op(b, room_id)) return;
    if (seconds < 0) seconds = 0;
    if (b->src.set_notify_mode) set_mute_mode(b, room_id, true, seconds);
    else if (b->src.set_muted) br_track(b, b->src.set_muted(b->src.core, room_id, true), OP_LIST);
}
void bridge_set_notify_mode(bridge *b, const char *room_id, int mode) {
    if (!can_op(b, room_id) || !b->src.set_notify_mode) return;
    if (mode == CC_NOTIFY_MUTED) { set_mute_mode(b, room_id, true, 0); return; }
    int k = muted_from_find(b, room_id);
    if (k >= 0) b->muted_from[k] = b->muted_from[--b->nmuted_from];   /* 显式选了新档位：不再回到静音前的档位 */
    br_track(b, b->src.set_notify_mode(b->src.core, room_id, mode, 0), OP_LIST);
}
void bridge_set_notify(bridge *b, const char *room_id, bool on) {
    if (!can_op(b, room_id)) return;
    if (b->src.set_notify) br_track(b, b->src.set_notify(b->src.core, room_id, on), OP_LIST);   /* 来源区分通知与静音（假核心） */
    else if (b->src.set_notify_mode) set_mute_mode(b, room_id, !on, 0);
}
void bridge_set_pinned(bridge *b, const char *room_id, bool pinned) {
    if (can_op(b, room_id) && b->src.set_pinned) br_track(b, b->src.set_pinned(b->src.core, room_id, pinned), OP_LIST);
}
void bridge_set_archived(bridge *b, const char *room_id, bool archived) {
    if (can_op(b, room_id) && b->src.set_archived) br_track(b, b->src.set_archived(b->src.core, room_id, archived), OP_LIST);
}
void bridge_mark_read(bridge *b, const char *room_id) {
    if (can_op(b, room_id) && b->src.mark_read) br_track(b, b->src.mark_read(b->src.core, room_id), OP_LIST);
}
void bridge_mark_all_read(bridge *b) {
    if (!b->blocked && b->src.read_all) br_track(b, b->src.read_all(b->src.core), OP_LIST);
}
void bridge_mark_unread(bridge *b, const char *room_id) {
    if (can_op(b, room_id) && b->src.set_marked_unread) br_track(b, b->src.set_marked_unread(b->src.core, room_id, true), OP_LIST);
}
void bridge_list_sync(bridge *b) {
    if (!b->blocked && b->src.list_sync) b->src.list_sync(b->src.core); /* 结果看快照的 error / loading，不另提示 */
}

bool bridge_load_older(bridge *b) {
    if (b->blocked || !b->room[0] || !b->src.load_older || b->older_req) return false;
    const cc_timeline_view *v = b->tl_view;
    if (!v || !v->has_more_before || (v->flags & CC_VIEW_LOADING_OLDER)) return false;
    cc_req r = b->src.load_older(b->src.core, b->room);
    if (!r) return false;
    b->older_failed = false;
    b->older_req = r;
    br_track(b, r, OP_OLDER);
    return true;
}

bool bridge_load_newer(bridge *b) {
    if (b->blocked || !b->room[0] || !b->src.load_newer || b->newer_req) return false;
    const cc_timeline_view *v = b->tl_view;
    if (!v || !v->has_more_after || (v->flags & CC_VIEW_LOADING_NEWER)) return false;
    cc_req r = b->src.load_newer(b->src.core, b->room);
    if (!r) return false;
    b->newer_failed = false;
    b->newer_req = r;
    br_track(b, r, OP_NEWER);
    return true;
}

void bridge_open_latest(bridge *b) {
    if (!b->blocked && b->room[0] && b->src.open_latest) b->src.open_latest(b->src.core, b->room);
}

int br_payload_fail(const char *json) {
    if (!json || !json[0]) return CC_FAIL_UNKNOWN;
    jl_doc *d = jl_parse(json, strlen(json), NULL, 0);
    int f = (int)jl_num(jl_root(d), "fail", CC_FAIL_UNKNOWN);
    jl_free(d);
    return f;
}

/* 拷贝 UTF-8：放不下时退回到字符边界截断（不留半个字符） */
void br_copy_utf8(char *out, size_t cap, const char *s) {
    if (!cap) return;
    size_t n = s ? strlen(s) : 0;
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;   /* s[n] 是被截掉的首字节：续字节就往前退 */
    }
    if (n) memcpy(out, s, n);
    out[n] = 0;
}

/* 服务端 summarize_message_parts 写进 content 的中文占位 → 本地化 / 去掉（对应 Android localizeInlinePlaceholders）。
 * strip：整个去掉并折叠空白（图文消息的说明文字）；否则换成当前语言的标签（会话预览、通知）。截断按 UTF-8 边界 */
void br_ph_apply(const char *s, char *out, size_t cap, bool strip) {
    if (!cap) return;
    out[0] = 0;
    if (!s) return;
    static const char *const tok[] = { "[图片]", "[视频]", "[语音]", "[文件]", "[消息]", "[加密消息]" };
    size_t k = 0;
    bool cut = false, pend = false;   /* pend：strip 时已吞掉空白 / 占位，下一个正文字符前补一个空格 */
    while (*s && !cut) {
        int hit = -1;
        for (int i = 0; i < 6 && hit < 0; i++)
            if (strncmp(s, tok[i], strlen(tok[i])) == 0) hit = i;
        if (strip && (hit >= 0 || *s == ' ')) { s += hit >= 0 ? strlen(tok[hit]) : 1; pend = true; continue; }
        const char *rep = NULL;
        size_t rl = 1, adv = 1;
        if (hit >= 0) {
            adv = strlen(tok[hit]);
            rep = hit == 0 ? TR(convImage) : hit == 1 ? TR(convVideo) : hit == 2 ? TR(convAudio) : hit == 3 ? TR(convFile)
                : hit == 4 ? TR(convMessage) : TR(convEncryptedMessage);
            rl = strlen(rep);
        }
        size_t need = rl + (strip && pend && k ? 1 : 0);
        if (k + need + 1 > cap) { cut = true; break; }
        if (strip && pend && k) out[k++] = ' ';
        pend = false;
        if (rep) memcpy(out + k, rep, rl); else out[k] = *s;
        k += rl;
        s += adv;
    }
    out[k] = 0;
    if (cut) {   /* 在多字节字符中间截断：丢掉不完整的尾巴 */
        size_t j = k;
        while (j > 0 && ((unsigned char)out[j - 1] & 0xC0) == 0x80) j--;
        if (j > 0 && (unsigned char)out[j - 1] >= 0xC0) {
            unsigned char l = (unsigned char)out[j - 1];
            size_t want = l >= 0xF0 ? 4 : l >= 0xE0 ? 3 : 2;
            if (k - (j - 1) < want) k = j - 1;
        }
        out[k] = 0;
    }
}

void bridge_localize_placeholders(const char *s, char *out, size_t cap) { br_ph_apply(s, out, cap, false); }

void br_push_result(bridge *b, const bridge_op_result *r) {
    if (b->nresults == BRIDGE_RESULTS_MAX) { /* 满了丢最旧的，但不丢编辑的结果（界面在等它解除在途；复核 L7） */
        int k = 0;
        while (k < b->nresults && b->results[k].op == BRIDGE_OP_EDIT) k++;
        if (k == b->nresults) k = 0;
        memmove(&b->results[k], &b->results[k + 1], sizeof b->results[0] * (size_t)(BRIDGE_RESULTS_MAX - 1 - k));
        b->nresults--;
    }
    b->results[b->nresults++] = *r;
}

/* 撤回 / 仅自己删除 / 删除聊天的结果（payload 见 chatly_core.h T084）。消息操作在换会话后作废 */
static const char *jl_item_str(const jl_val *arr, size_t i) {
    const jl_val *v = jl_at(arr, i);
    return v && v->type == JL_STR ? v->str : NULL;
}
static void op_result(bridge *b, int kind, const char *room, int total, bool leave, const cc_event *ev, const char *const *ids, int nids) {
    bridge_op_result r;
    memset(&r, 0, sizeof r);
    r.op = kind == OP_RECALL ? BRIDGE_OP_RECALL : kind == OP_HIDE ? BRIDGE_OP_HIDE : kind == OP_EDIT ? BRIDGE_OP_EDIT : BRIDGE_OP_CHAT_DELETE;
    r.req = ev->req;
    r.total = total;
    if (nids > 0 && ids[0]) snprintf(r.msg_id, sizeof r.msg_id, "%s", ids[0]);
    r.leave_group = leave;
    snprintf(r.room, sizeof r.room, "%s", room);
    jl_doc *d = ev->payload_json && ev->payload_json[0] ? jl_parse(ev->payload_json, strlen(ev->payload_json), NULL, 0) : NULL;
    const jl_val *o = jl_root(d);
    if (r.op == BRIDGE_OP_RECALL) {
        r.done = (int)jl_count(jl_get(o, "recalled_ids"));
        const jl_val *sk = jl_get(o, "skipped");
        for (size_t i = 0; i < jl_count(sk); i++) {
            const char *why = jl_str(jl_at(sk, i), "reason");
            /* not_found / already_deleted：本来就没有了，不算被拒 */
            if (!why || strcmp(why, "not_found") == 0 || strcmp(why, "already_deleted") == 0) continue;
            r.refused++;
            if (strcmp(why, "owner_message") == 0) r.owner_refused = true;   /* 只有群主的消息用管理员文案（复核 L8） */
        }
    } else if (r.op == BRIDGE_OP_HIDE) {
        r.done = (int)jl_count(jl_get(o, "hidden_ids")) + (int)jl_count(jl_get(o, "skipped_ids"));
        r.local_only = jl_bool(o, "local_only", false);
    }
    if (ev->kind == CC_EV_DONE) {
        if (r.op == BRIDGE_OP_CHAT_DELETE || r.op == BRIDGE_OP_EDIT) r.done = 1;
        if (r.op == BRIDGE_OP_EDIT) r.unchanged = jl_bool(o, "unchanged", false);   /* 正文没变：核心没发请求 */
        r.status = r.refused > 0 ? BRIDGE_RES_PARTIAL : BRIDGE_RES_OK;
    } else {
        r.fail = d ? (int)jl_num(o, "fail", CC_FAIL_UNKNOWN) : CC_FAIL_UNKNOWN;
        r.http_status = (int)jl_num(o, "status", 0);
        r.code = (int)jl_num(o, "code", 0);
        br_copy_utf8(r.server_message, sizeof r.server_message, jl_str(o, "server_message"));   /* 截断落在字符边界（复核 L8） */
        r.status = r.fail == CC_FAIL_CANCELLED ? BRIDGE_RES_CANCELLED : BRIDGE_RES_FAILED;
    }
    /* 自己删掉的行从多选里去掉（快照里消失的行不再由 sel_prune 剔除，复核 L11）；失败时 payload 里的 hidden_ids 也已生效 */
    if (r.op == BRIDGE_OP_HIDE && d && br_same_str(room, b->room)) {
        const jl_val *hid = jl_get(o, "hidden_ids"), *sk = jl_get(o, "skipped_ids");
        for (size_t i = 0; i < jl_count(hid); i++) br_sel_remove(b, jl_item_str(hid, i));
        for (size_t i = 0; i < jl_count(sk); i++) br_sel_remove(b, jl_item_str(sk, i));
    }
    jl_free(d);
    bool same_room = b->room[0] && strcmp(room, b->room) == 0;
    if (r.op != BRIDGE_OP_CHAT_DELETE && !same_room) return;   /* 换会话后结果作废（不提示） */
    if (r.op == BRIDGE_OP_CHAT_DELETE && r.status == BRIDGE_RES_OK && same_room) {
        bridge_close_room(b);
        r.left_current = true;   /* 界面据此复位会话页状态、清草稿（复核 L10） */
    }
    br_push_result(b, &r);
}

void bridge_on_event(bridge *b, const cc_event *ev) {
    if (!b || !ev) return;
    if (ev->kind == CC_EV_SEND_STATE) br_fwd_on_state(b, ev);   /* 转发中的待发行进入 UNCERTAIN（独立复核 低3） */
    if (!ev->req && ev->kind == CC_EV_CHAT_SETTINGS) b->pao_dirty = true;   /* 通用设置变了：重读后台开关（022 T041） */
    if (ev->kind == CC_EV_CHATS_SYNCED) b->list_sync_failed = ev->code != 0;   /* FR-027：取不到设置时给“重试” */
    if (!ev->req) br_extras_on_change(b, ev);   /* 资料 / 在线状态 / 群资料 / 置顶缓存变了（022 T025 / T031） */
    if (br_groups_on_event(b, ev)) return;   /* 群管理的加载与命令结果、我的群 / 群邀请变化、本人已不在某群（022 T041） */
    if (br_tools_on_event(b, ev)) return;   /* 投票、搜索、翻译、链接预览、清空（022 T035） */
    if (!ev->req && b->room[0] && ev->message && strcmp(ev->message, b->room) == 0) {
        if (ev->kind == CC_EV_READ_PEER || ev->kind == CC_EV_PEER_EVENTS) b->peer_dirty = true;   /* 重建：双勾 / 对方操作提示 */
        /* 定位窗口外来了新消息：贴着最新的窗口由末条变化计数，这里只数定位窗口的（复核 M4） */
        if (ev->kind == CC_EV_TIMELINE_INCOMING && ev->code > 0 && b->tl_view && b->tl_view->has_more_after) b->incoming += ev->code;
        return;
    }
    if (br_att_on_event(b, ev)) return;   /* 附件上传 / 下载的进度与结果（022 T032） */
    if (br_stkpk_on_event(b, ev)) return;   /* 贴纸包列表变化与命令结果（022 T034） */
    if (br_acct_on_event(b, ev)) return;      /* 资料、设备、登录记录、协议与账号命令结果（022 T050） */
    if (br_sub_on_event(b, ev)) return;       /* 兑换结果（023） */
    if (br_us_on_event(b, ev)) return;        /* 用户设置、例外名单、隐私政策（022 T050） */
    if (br_storage_on_event(b, ev)) return;   /* 缓存统计与清理结果（022 T050） */
    if (br_asr_on_event(b, ev)) return;       /* TinyASR 语音转文字进度与结果 */
    if (br_friends_on_event(b, ev)) return;   /* 好友、申请、黑名单、二维码、举报（022 T040） */
    if (!ev->req || (ev->kind != CC_EV_DONE && ev->kind != CC_EV_FAILED)) return;
    if (br_fwd_on_event(b, ev)) return;   /* 转发批次里的一个请求（022 T030） */
    if (br_quote_on_event(b, ev)) return; /* 引用回复的结果 */
    if (br_sticker_on_event(b, ev)) return; /* 贴纸发送的结果（022 T034） */
    int k = -1;
    for (int i = 0; i < b->nops; i++)
        if (b->ops[i].req == ev->req) { k = i; break; }
    if (k < 0) return; /* 不是 bridge 提交的（登录、诊断……由路由处理） */
    int kind = b->ops[k].kind, total = b->ops[k].total;
    bool leave = b->ops[k].leave;
    char room[CC_DB_ID_MAX_UI + 1];
    snprintf(room, sizeof room, "%s", b->ops[k].room);
    char **ids = b->ops[k].ids;
    int nids = b->ops[k].nids;
    memmove(&b->ops[k], &b->ops[k + 1], sizeof b->ops[0] * (size_t)(b->nops - k - 1));
    b->nops--;
    if (kind == OP_RECALL || kind == OP_HIDE || kind == OP_CHAT_DEL || kind == OP_EDIT) {
        op_result(b, kind, room, total, leave, ev, (const char *const *)ids, nids);
        op_ids_free(ids, nids);
        return;
    }
    if (kind == OP_FOLDER) {
        op_ids_free(ids, nids);
        br_folder_on_result(b, ev);
        return;
    }
    if (br_extras_on_result(b, kind, room, total, leave, ev, ids, nids)) {
        op_ids_free(ids, nids);
        return;
    }
    op_ids_free(ids, nids);
    bool failed = ev->kind == CC_EV_FAILED && br_payload_fail(ev->payload_json) != CC_FAIL_CANCELLED;
    if (kind == OP_OLDER) {
        if (ev->req == b->older_req) {
            b->older_req = 0;
            b->older_failed = failed;
        }
    } else if (kind == OP_NEWER) {
        if (ev->req == b->newer_req) {
            b->newer_req = 0;
            b->newer_failed = failed;
        }
    } else if (failed && b->nnotice < (int)(sizeof b->notices / sizeof b->notices[0])) {
        b->notices[b->nnotice++] = BRIDGE_NOTICE_OP_FAILED;
    }
}

int bridge_take_notice(bridge *b) {
    if (!b || !b->nnotice) return BRIDGE_NOTICE_NONE;
    int n = b->notices[0];
    memmove(&b->notices[0], &b->notices[1], sizeof b->notices[0] * (size_t)(b->nnotice - 1));
    b->nnotice--;
    return n;
}
void bridge_discard(bridge *b, const char *msg_id) {
    if (!b->blocked && b->room[0] && msg_id && b->src.discard) b->src.discard(b->src.core, b->room, msg_id);
}

void bridge_close_room(bridge *b) {
    if (!b || !b->room[0]) return;
    br_bury(b, GV_VIEW, b->tl_view);
    br_bury(b, GV_MEM, b->msgs.msgs);
    b->tl_view = NULL;
    b->msgs.msgs = NULL;
    b->msgs.count = 0;
    if (b->src.timeline_close) b->src.timeline_close(b->src.core, b->room);
    br_sel_clear(b);
    if (b->rd_sent && b->src.read_update) b->src.read_update(b->src.core, NULL, NULL);
    b->rd_sent = false;
    b->room[0] = 0;
    b->tail_id[0] = 0;
    b->tl_gen = 0;
    b->older_req = b->newer_req = 0;
    b->older_failed = b->newer_failed = false;
    b->tl_ready = false;
    b->incoming = 0;
    b->sent_pending = false;
    br_room_extras_reset(b);
    br_rebuild_msgs(b);
}

void bridge_read_update(bridge *b, bool active, bool visible, bool at_latest, const char *vis) {
    if (!b || !b->src.read_update) return;
    if (!b->room[0]) {
        if (b->rd_sent) b->src.read_update(b->src.core, NULL, NULL);
        b->rd_sent = false;
        return;
    }
    bool ctx = b->tl_view && b->tl_view->has_more_after;
    const char *v = vis ? vis : "";
    if (b->rd_sent && b->rd_active == active && b->rd_visible == visible && b->rd_latest == at_latest && b->rd_gen == b->tl_gen &&
        b->rd_context == ctx && strcmp(b->rd_room, b->room) == 0 && strcmp(b->rd_vis_id, v) == 0)
        return;
    b->rd_sent = true;
    b->rd_active = active;
    b->rd_visible = visible;
    b->rd_latest = at_latest;
    b->rd_gen = b->tl_gen;
    b->rd_context = ctx;
    snprintf(b->rd_room, sizeof b->rd_room, "%s", b->room);
    snprintf(b->rd_vis_id, sizeof b->rd_vis_id, "%s", v);
    cc_read_cond c;
    memset(&c, 0, sizeof c);
    c.window_active = active;
    c.visible = visible;
    c.viewing_context = ctx;
    c.visible_latest_id = vis && vis[0] ? vis : NULL;
    c.at_latest = at_latest;
    b->src.read_update(b->src.core, b->room, &c);
}

bool bridge_cancel(bridge *b, cc_req req) {
    if (!b || !req || !b->src.cancel) return false;
    return b->src.cancel(b->src.core, req);   /* 结果（CC_FAIL_CANCELLED）照常经事件到达 */
}

bool bridge_take_op_result(bridge *b, bridge_op_result *out) {
    if (!b || !b->nresults) return false;
    if (out) *out = b->results[0];
    memmove(&b->results[0], &b->results[1], sizeof b->results[0] * (size_t)(b->nresults - 1));
    b->nresults--;
    return true;
}

/* 失败原因：服务端说明优先；否则按失败种类取现有文案（只显示多语言文案，不显示核心内部诊断） */
const char *br_fail_reason(const bridge_op_result *r) {
    /* 022 T031：跳转只用两句固定文案（消息不在了 / 暂时定位不到）；置顶 403 用“只有群主和管理员可以” */
    if (r->op == BRIDGE_OP_JUMP) return r->fail == CC_FAIL_NOT_FOUND ? TR(msgpinJumpUnavailable) : TR(msgpinJumpFailed);
    if (r->op == BRIDGE_OP_PIN && r->fail == CC_FAIL_FORBIDDEN) return TR(msgpinForbidden);
    if (r->server_message[0]) return r->server_message;
    if (r->code == 40902) return TR(chatStorageLimitedNotice);   /* relay_only：服务端不保存历史，不能撤回 / 删除聊天 */
    switch (r->fail) {
    case CC_FAIL_OFFLINE: return TR(meFailureNetwork);
    case CC_FAIL_TIMEOUT: return TR(msgactActionUncertain);    /* 超时：可能已经生效 */
    case CC_FAIL_SERVER: return TR(meFailureServer);
    case CC_FAIL_FORBIDDEN:
        if (r->op == BRIDGE_OP_REACT) return TR(reasonCannotReact);
        if (r->op == BRIDGE_OP_FAVORITE) return TR(reasonCannotFavorite);
        if (r->op == BRIDGE_OP_EDIT) return TR(reasonCannotEdit);
        if (r->op == BRIDGE_OP_RECALL) return TR(reasonCannotRecall);
        if (r->op == BRIDGE_OP_FORWARD) return TR(reasonCannotForward);
        if (r->op == BRIDGE_OP_CHAT_DELETE && r->leave_group) return TR(v4GrpOwnerLeaveBody);   /* 群主不能退群 */
        return TR(meFailureUnknown);
    default:
        if (r->op == BRIDGE_OP_REACT) return TR(reasonCannotReact);
        if (r->op == BRIDGE_OP_PIN) return TR(reasonCannotPin);
        if (r->op == BRIDGE_OP_FAVORITE) return TR(reasonCannotFavorite);
        if (r->op == BRIDGE_OP_EDIT) return TR(reasonCannotEdit);   /* 400 / 42201（已删除、不是文本、relay_only）等 */
        if (r->op == BRIDGE_OP_FORWARD) return TR(reasonCannotForward);
        return r->op == BRIDGE_OP_RECALL ? TR(reasonCannotRecall) : TR(meFailureUnknown);
    }
}
bool bridge_op_notice(const bridge_op_result *r, char *out, size_t cap) {
    if (!cap) return false;
    out[0] = 0;
    if (r && r->op == BRIDGE_OP_DOWNLOAD) return br_download_notice(r, out, cap);
    if (r && r->op == BRIDGE_OP_UPLOAD) return br_upload_notice(r, out, cap);
    if (!r || r->status == BRIDGE_RES_CANCELLED) return false;
    if (r->op == BRIDGE_OP_FORWARD) return br_forward_notice(r, out, cap);
    if (r->op == BRIDGE_OP_STICKER) {   /* 贴纸被拒（022 T034）：“贴纸发送失败，请重试”，有服务端说明时接在后面 */
        if (r->status != BRIDGE_RES_FAILED || r->uncertain) return false;
        char buf[600];
        if (strcmp(r->reason, "sticker_not_found") == 0) snprintf(buf, sizeof buf, "%s", TR(v4StickerNotFound));   /* 原图取不到（022 T034） */
        else if (strcmp(r->reason, "sticker_fetch") == 0) snprintf(buf, sizeof buf, "%s", TR(v4StickerFetchFailed));
        else if (strcmp(r->reason, "sticker_format") == 0) snprintf(buf, sizeof buf, "%s", TR(v4StickerFormatUnsupported));
        else if (r->server_message[0]) snprintf(buf, sizeof buf, "%s (%s)", TR(v4StickerSendFailed), r->server_message);
        else snprintf(buf, sizeof buf, "%s", TR(v4StickerSendFailed));
        br_copy_utf8(out, cap, buf);   /* 按字符边界截断 */
        return true;
    }
    if (r->op == BRIDGE_OP_STKPACK) {   /* 贴纸包添加 / 移除失败（022 T034） */
        if (r->status != BRIDGE_RES_FAILED) return false;
        snprintf(out, cap, "%s", strcmp(r->reason, "remove") == 0 ? TR(v4StkpackRemoveFailed) : TR(v4StkpackAddFailed));
        return true;
    }
    if (r->op == BRIDGE_OP_QUOTE) {   /* 引用回复被拒：“消息发送失败：原因”；结果不确定的不提示（待发行上有标记） */
        if (r->status != BRIDGE_RES_FAILED || r->uncertain) return false;
        char buf[512];
        TRF(buf, outgoingPostFailed, UI_ARG_STR("reason", br_fail_reason(r)));
        br_copy_utf8(out, cap, buf);
        return true;
    }
    if (r->status == BRIDGE_RES_OK) {
        if (r->op == BRIDGE_OP_JUMP) return false;
        if (r->op == BRIDGE_OP_HIDE && r->local_only) snprintf(out, cap, "%s", TR(chatStorageLimitedNotice));   /* 只删了本机 */
        else if (r->op == BRIDGE_OP_CHAT_DELETE && r->leave_group) snprintf(out, cap, "%s", TR(groupExitLeft));
        return out[0] != 0;
    }
    const char *why = r->status == BRIDGE_RES_PARTIAL
                          ? (r->owner_refused ? TR(msgactAdminRecallForbidden) : TR(reasonCannotRecall))
                          : br_fail_reason(r);
    /* 批量里部分已生效：前面带“已生效 / 提交”条数（数字与符号不需要翻译） */
    char pre[32] = "";
    if (r->total > 1 && r->done > 0) snprintf(pre, sizeof pre, "%d/%d · ", r->done, r->total);
    size_t pn = strlen(pre);
    if (pn >= cap) pn = 0, pre[0] = 0;
    memcpy(out, pre, pn);
    br_copy_utf8(out + pn, cap - pn, why);   /* 放不下时按字符边界截断（二轮复核 4） */
    return true;
}

/* 换账号 / 退出登录（app 离开主界面时调用）：账号级的收藏列表、在线状态轮询时间清掉（复核 L3） */
void bridge_account_reset(bridge *b) {
    if (!b) return;
    if (b->fav_req) bridge_cancel(b, b->fav_req);
    b->fav_req = 0;
    br_favs_free(b);
    b->pres_list_at = 0;
    b->pres_room_at = 0;
    b->pres_room[0] = 0;
    br_fwd_drop_all(b);   /* 转发批次属于原账号：结果不再提示（核心换账号时已取消在途的发送） */
    b->nqreq = 0;
    br_att_reset(b);   /* 上传 / 下载属于原账号：核心换账号时已作废（不再推结果） */
    br_stkpk_reset(b);
    br_storage_reset(b);
    br_asr_reset(b);
    br_emoji_reset(b); /* 最近使用的表情 / 贴纸与在途的贴纸发送属于原账号（022 T034） */
    b->nresults = 0;   /* 还没被界面取走的结果也属于原账号（T032 复核 L9） */
    b->list_sync_failed = false;
    br_tools_reset(b);     /* 会话工具的缓存、在途记录与结果属于原账号（022 T035） */
    br_sub_reset(b);       /* 在途兑换与结果属于原账号（023） */
    br_acct_reset(b);      /* 账号页缓存、在途记录与结果属于原账号（022 T050） */
    br_us_reset(b);        /* 服务端用户设置属于原账号（022 T050） */
    br_friends_reset(b);   /* 好友缓存视图、在途记录与结果属于原账号（022 T040） */
    br_groups_reset(b);    /* 群视图、管理页数据、在途记录、结果与“已离开”队列属于原账号（022 T041） */
    b->pao = 0;            /* 后台开关按新账号的通用设置重读 */
    b->pao_dirty = true;
    br_room_extras_reset(b);
}
