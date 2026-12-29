/* 真实核心作为 bridge 的数据来源：直接转调 chatly_core.h 的视图快照接口（T079）与已有命令（022 T020 / T022 / T023）：
 * 打开会话 cc_timeline_open、发送 cc_send_message、重发 / 丢弃待发行 cc_send_retry / cc_send_discard、
 * 静音与通知 cc_chat_set_notify、置顶 / 归档 / 标为已读 / 标为未读 / 重新同步（cc_chat_*）、向前 / 向后翻页 cc_timeline_load_older / load_newer、
 * 已读上报条件 cc_read_update、对方已读水位 cc_read_peer_until_us；撤回 / 仅自己删除 / 删除聊天 / 对方操作记录与已删除分类
 * （cc_msg_recall、cc_msg_hide、cc_chat_delete、cc_peer_events_load/get、cc_msg_deleted_kind，022 T030）；
 * 编辑消息与会话草稿（cc_msg_edit、cc_msg_edit_check、cc_timeline_last_editable、cc_draft_get/set，022 T030）；
 * 群角色、用户资料、在线状态、群资料与成员、共享媒体（cc_group_my_role、cc_user_profile_*、cc_presence_*、cc_group_*、
 * cc_room_media_load，022 T025）；表情回应、置顶、收藏、@所有人、已读详情、跳到消息（022 T031）；引用回复与转发
 * （cc_send_message 的 quoted_message_id、cc_send_forward，022 T030）。日期分隔按消息本地日期自动插入（auto_dates）。
 * 展示补充字段（头像渐变、群在线人数、邀请链接等）核心还没有对应接口，回调留空；清单见
 * docs/reviews/2026-12-06-desktop-cui-t087.md、docs/reviews/2026-12-08-desktop-cui-t031-ui.md。 */
#include "bridge.h"
#include "bridge_friends.h"
#include "bridge_tools.h"
#include "bridge_usersettings.h"
#include "bridge_account.h"
#include "bridge_subscription.h"
#include "bridge_groups.h"
#include "fake/jsonl.h"

#include <stdlib.h>
#include <string.h>

static uint64_t views_gen(void *core) { return cc_views_generation((cc_core *)core); }
static const cc_chat_list_view *list_acquire(void *core) { return cc_chat_list_acquire((cc_core *)core); }
static uint64_t list_gen(void *core) { return cc_chat_list_generation((cc_core *)core); }
static const cc_timeline_view *tl_acquire(void *core, const char *room) { return cc_timeline_acquire((cc_core *)core, room); }
static uint64_t tl_gen(void *core, const char *room) { return cc_timeline_generation((cc_core *)core, room); }
static void tl_close(void *core, const char *room) { cc_timeline_close((cc_core *)core, room); }

/* 会话信息每帧最多读一次；session generation 不变时沿用缓存（只在界面线程调用） */
static cc_session_info g_session;
static void self_of(void *core, const char **id, const char **name) {
    cc_session_info s;
    cc_session_get((cc_core *)core, &s);
    if (s.generation != g_session.generation || s.logged_in != g_session.logged_in) g_session = s;
    *id = g_session.logged_in && g_session.user_id[0] ? g_session.user_id : NULL;
    *name = g_session.nickname[0] ? g_session.nickname : g_session.username[0] ? g_session.username : NULL;
}

static void self_names_of(void *core, const char **username, const char **nickname) {
    const char *id, *name;
    self_of(core, &id, &name);   /* 先同步会话缓存 */
    *username = g_session.logged_in && g_session.username[0] ? g_session.username : NULL;
    *nickname = g_session.logged_in && g_session.nickname[0] ? g_session.nickname : NULL;
}

static bool is_local_id(const char *id) { return id && strncmp(id, "local-", 6) == 0; }

static size_t open_cache_limit(cc_core *c, const char *room) {
    int32_t unread = 0;
    const cc_chat_list_view *lv = cc_chat_list_acquire(c);
    if (lv) {
        for (size_t i = 0; i < lv->count; i++) {
            const cc_chat *ch = &lv->rows[i].chat;
            if (ch->room_id && strcmp(ch->room_id, room) == 0) {
                unread = ch->unread_count;
                break;
            }
        }
        cc_chat_list_release(lv);
    }
    if (unread <= 0) return 50;
    int64_t want = (int64_t)unread + 20;
    if (want < 50) want = 50;
    if (want > 200) want = 200;
    return (size_t)want;
}

static void open_room(void *core, const char *room) {
    cc_core *c = (cc_core *)core;
    /* 对齐移动端：内存里尚未发布快照时，立即走独立本地缓存线程首显，不被后台上传/网络队列堵死 */
    const cc_timeline_view *cur = cc_timeline_acquire(c, room);
    if (cur) cc_timeline_release(cur);
    else cc_timeline_load_cached(c, room, open_cache_limit(c, room));
    cc_timeline_open(c, room);
}
static void auto_download_room(void *core, const char *room, bool is_group) { cc_auto_download_room((cc_core *)core, room, is_group); }
static void auto_download_cancel(void *core, const char *room) { cc_auto_download_cancel_room((cc_core *)core, room); }

static cc_req send_text(void *core, const char *room, const char *text) {
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    return cc_send_message((cc_core *)core, room, &in, NULL, 0);   /* 0 = 没受理：界面保留正文（复核 L4） */
}

/* 只有本地待发行（local- 开头）能重发 / 丢弃；时间线里待发行的消息 ID 就是本地 ID */
static cc_req retry(void *core, const char *room, const char *id) {
    return is_local_id(id) ? cc_send_retry((cc_core *)core, room, id) : 0;
}
static void discard(void *core, const char *room, const char *id) {
    if (is_local_id(id)) cc_send_discard((cc_core *)core, room, id);
}

static cc_req set_muted(void *core, const char *room, bool muted) {
    return cc_chat_set_notify((cc_core *)core, room, muted ? CC_NOTIFY_MUTED : CC_NOTIFY_ALL, 0);
}
static cc_req set_notify_mode(void *core, const char *room, int mode, int64_t mute_seconds) {
    return cc_chat_set_notify((cc_core *)core, room, mode, mode == CC_NOTIFY_MUTED ? mute_seconds : 0);
}
static cc_req set_pinned(void *core, const char *room, bool on) { return cc_chat_set_pinned((cc_core *)core, room, on); }
static cc_req set_archived(void *core, const char *room, bool on) { return cc_chat_set_archived((cc_core *)core, room, on); }
static cc_req read_all(void *core) { return cc_chat_read_all((cc_core *)core); }
static cc_req mark_read(void *core, const char *room) { return cc_chat_mark_read((cc_core *)core, room); }
static cc_req set_marked_unread(void *core, const char *room, bool on) {
    return cc_chat_set_marked_unread((cc_core *)core, room, on);
}
static cc_req list_sync(void *core) { return cc_chat_list_sync((cc_core *)core); }
static cc_req load_older(void *core, const char *room) { return cc_timeline_load_older((cc_core *)core, room); }
static cc_req load_newer(void *core, const char *room) { return cc_timeline_load_newer((cc_core *)core, room); }
static int64_t read_peer_until(void *core, const char *room) { return cc_read_peer_until_us((cc_core *)core, room, NULL); }
static cc_req open_latest(void *core, const char *room) { return cc_timeline_open((cc_core *)core, room); }

/* 撤回与删除（022 T030，chatly_core.h T084）：分类按当前权益；命令原样转给核心 */
static int deleted_kind(void *core, const cc_message *m) { return cc_msg_deleted_kind((cc_core *)core, m); }
static cc_req msg_recall(void *core, const char *room, const char *const *ids, size_t n) {
    return cc_msg_recall((cc_core *)core, room, ids, n);
}
static cc_req msg_hide(void *core, const char *room, const char *const *ids, size_t n) {
    return cc_msg_hide((cc_core *)core, room, ids, n);
}
static cc_req chat_delete(void *core, const char *room, bool for_both, bool leave_group) {
    return cc_chat_delete((cc_core *)core, room, for_both, leave_group);
}
static cc_req peer_events_load(void *core, const char *room) { return cc_peer_events_load((cc_core *)core, room); }
static int peer_events_get(void *core, const char *room, char *buf, size_t cap) {
    return cc_peer_events_get((cc_core *)core, room, buf, cap);
}

/* 编辑与草稿（022 T030）：原样转给核心 */
static cc_req msg_edit(void *core, const char *room, const char *id, const char *text, const char *original_text) {
    return cc_msg_edit_ex((cc_core *)core, room, id, text, original_text);
}
static int edit_check(void *core, const cc_timeline_item *it) { return cc_msg_edit_check((cc_core *)core, it); }
static int send_check(void *core, const char *room) { return cc_send_check((cc_core *)core, room, false); }
static const cc_timeline_item *last_editable(void *core, const cc_timeline_view *v) {
    return cc_timeline_last_editable((cc_core *)core, v);
}
static int draft_get(void *core, const char *room, char *buf, size_t cap, uint64_t *epoch) {
    return cc_draft_get((cc_core *)core, room, buf, cap, epoch);
}
static int draft_set(void *core, uint64_t epoch, const char *room, const char *text) {
    return cc_draft_set((cc_core *)core, epoch, room, text);
}
static void typing_input(void *core, const char *room, bool has_text) { cc_chat_typing_input((cc_core *)core, room, has_text); }
static void typing_stop(void *core, const char *room) { cc_chat_typing_stop((cc_core *)core, room); }
static int typing_users(void *core, const char *room, size_t n, char *buf, size_t cap) {
    return cc_chat_typing_users((cc_core *)core, room, n, buf, cap);
}

/* 条件原样转给核心（015：按视口内最新一条逐步上报；视口 id 为 NULL 且不在最新处时核心这次不报） */
static void read_update(void *core, const char *room, const cc_read_cond *cond) {
    cc_read_update((cc_core *)core, room, room ? cond : NULL);
}

static bool cancel(void *core, cc_req req) { return cc_cancel(core, req); }

/* 群角色（022 T025）：本人角色与群主（只在界面线程调用，群主 id 放静态缓冲区，下一次调用前有效）。
 * UNKNOWN（群资料没加载 / 被挤出缓存）原样交给 bridge：按无管理权限处理，bridge_group_ensure 负责 cc_group_load */
static bool group_role(void *core, const char *room, int *role, const char **owner_id) {
    static char owner[257];   /* 核心 user_id 最长 256 字节 */
    owner[0] = 0;
    *role = cc_group_my_role((cc_core *)core, room, owner, sizeof owner);
    *owner_id = owner[0] ? owner : NULL;
    return true;
}
static int group_member_role(void *core, const char *room, const char *uid) { return cc_group_member_role((cc_core *)core, room, uid); }
static cc_req user_profile_load(void *core, const char *uid) { return cc_user_profile_load((cc_core *)core, uid); }
static int user_profile_get(void *core, const char *uid, char *buf, size_t cap) { return cc_user_profile_get((cc_core *)core, uid, buf, cap); }
static cc_req presence_query(void *core, const char *const *ids, size_t n) { return cc_presence_query((cc_core *)core, ids, n); }
static int presence_get(void *core, const char *uid, cc_presence *out) { return cc_presence_get((cc_core *)core, uid, out); }
static cc_req group_load(void *core, const char *room) { return cc_group_load((cc_core *)core, room); }
static int group_info_get(void *core, const char *room, char *buf, size_t cap) { return cc_group_info_get((cc_core *)core, room, buf, cap); }
static int group_members_get(void *core, const char *room, size_t off, size_t lim, char *buf, size_t cap) {
    return cc_group_members_get((cc_core *)core, room, off, lim, buf, cap);
}
static cc_req room_media_load(void *core, const char *room, const char *kind, const char *before, int limit) {
    return cc_room_media_load((cc_core *)core, room, kind, before, limit);
}

/* 表情回应、置顶、收藏、@所有人、已读详情、跳到消息（022 T031）：原样转给核心 */
static cc_req reaction_toggle(void *core, const char *room, const char *id, const char *key) {
    return cc_reaction_toggle((cc_core *)core, room, id, key);
}
static cc_req reactions_load(void *core, const char *room, const char *id) { return cc_reactions_load((cc_core *)core, room, id); }
static cc_req message_pin(void *core, const char *room, const char *id, bool on) { return cc_message_pin((cc_core *)core, room, id, on); }
static cc_req pinned_load(void *core, const char *room) { return cc_pinned_load((cc_core *)core, room); }
static int pinned_get(void *core, const char *room, char *buf, size_t cap) { return cc_pinned_get((cc_core *)core, room, buf, cap); }
static cc_req message_favorite(void *core, const char *room, const char *id, bool on) {
    return cc_message_favorite((cc_core *)core, room, id, on);
}
static cc_req favorites_load(void *core, int limit, int offset) { return cc_favorites_load((cc_core *)core, limit, offset); }
static int message_favorited(void *core, const char *id) { return cc_message_favorited((cc_core *)core, id); }
static int mention_all_allowed(void *core, const char *room) { return cc_mention_all_allowed((cc_core *)core, room); }
static int message_pin_allowed(void *core, const char *room) { return cc_message_pin_allowed((cc_core *)core, room); }
static cc_req read_details(void *core, const char *room, const char *id) { return cc_read_details((cc_core *)core, room, id); }
static cc_req jump(void *core, const char *room, const char *id) { return cc_timeline_jump((cc_core *)core, room, id); }

/* 引用回复与转发（022 T030）：原样转给核心（引用带 quoted_message_id；转发记来源会话，核心据此写本地待发行的内容） */
static cc_req send_quoted(void *core, const char *room, const char *text, const char *quoted_id) {
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    in.quoted_message_id = quoted_id;
    return cc_send_message((cc_core *)core, room, &in, NULL, 0);
}
static cc_req send_forward(void *core, const char *room, const char *id, const char *from, char *lid, size_t cap) {
    return cc_send_forward((cc_core *)core, room, id, from, lid, cap);
}
static cc_req send_text_lid(void *core, const char *room, const char *text, char *lid, size_t cap) {
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    return cc_send_message((cc_core *)core, room, &in, lid, cap);
}
static cc_req send_text_ex(void *core, const char *room, const char *text, const char *quoted_id, const char *token,
                           const char *original_text, char *lid, size_t cap) {
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    in.quoted_message_id = quoted_id && quoted_id[0] ? quoted_id : NULL;
    in.link_preview_token = token && token[0] ? token : NULL;
    in.original_text = original_text;
    return cc_send_message((cc_core *)core, room, &in, lid, cap);
}
/* 运行模式是不是 E2EE（独立复核 低2）。核心没有公开运行模式的读取接口（缺口），这里借 cc_msg_edit_check：一条本人、已发出、
 * 未加密的纯文本消息只会因运行模式 e2ee 被判 CC_EDIT_DENY_ENCRYPTED（判定顺序见 core.c edit_check）。bridge 每帧只问一次 */
static int e2ee_active(void *core) {
    const char *uid = NULL, *name = NULL;
    self_of(core, &uid, &name);
    if (!uid) return -1;
    cc_timeline_item it;
    memset(&it, 0, sizeof it);
    it.msg.id = "e2ee-probe";
    it.msg.sender_id = uid;
    it.msg.type = CC_MSG_TEXT;
    it.msg.content = "x";
    it.delivery = CC_DELIVERY_SENT;
    int r = cc_msg_edit_check((cc_core *)core, &it);
    return r == CC_EDIT_DENY_ENCRYPTED ? 1 : r == CC_EDIT_DENY_NO_SESSION ? -1 : 0;
}

/* 022 T032：附件上传与下载 */
static cc_req send_files(void *core, const char *room, const char *text, const char *quoted_id, const char *const *paths, size_t n,
                         bool original, const char *original_text, char *lid, size_t cap) {
    cc_send_files_in in = { .text = text, .quoted_message_id = quoted_id, .paths = paths, .count = n, .original = original,
                            .original_text = original_text };
    return cc_send_files((cc_core *)core, room, &in, lid, cap);
}
static cc_req download(void *core, const char *room, const char *key, const char *name, uint64_t size, const char *dest) {
    cc_download_in in = { .room_id = room, .key = key, .name = name, .size = size, .dest_path = dest };
    return cc_attachment_download((cc_core *)core, &in);
}

/* 022 T034：贴纸（已上传的 key 带 extra.sticker 重发）与账号级本机偏好（最近使用的表情与贴纸） */
static cc_req send_sticker(void *core, const char *room, const char *attachments_json, const char *quoted_id, char *lid, size_t cap) {
    cc_send_in in;
    memset(&in, 0, sizeof in);
    in.attachments_json = attachments_json;
    in.quoted_message_id = quoted_id;
    return cc_send_message((cc_core *)core, room, &in, lid, cap);
}
static cc_req sp_load(void *core) { return cc_sticker_packs_load((cc_core *)core); }
static int sp_get(void *core, char *buf, size_t cap) { return cc_sticker_packs_get((cc_core *)core, buf, cap); }
static cc_req sp_available(void *core) { return cc_sticker_packs_available((cc_core *)core); }
static cc_req sp_search(void *core, const char *kw) { return cc_sticker_packs_search((cc_core *)core, kw); }
static cc_req sp_add(void *core, const char *id) { return cc_sticker_pack_add((cc_core *)core, id); }
static cc_req sp_remove(void *core, const char *id) { return cc_sticker_pack_remove((cc_core *)core, id); }
static bool adl_path(void *core, const char *room, const char *key, const char *name, char *out, size_t cap) {
    return cc_auto_download_path((cc_core *)core, room, key, name, out, cap);
}
static bool adl_dest(void *core, const char *room, const char *key, const char *name, bool is_media, char *out, size_t cap) {
    return cc_auto_download_dest((cc_core *)core, room, key, name, is_media, out, cap);
}
static cc_req cm_stats(void *core) { return cc_cache_stats((cc_core *)core); }
static cc_req cm_clear(void *core, unsigned mask) { return cc_cache_clear((cc_core *)core, mask); }
static cc_req asr_transcribe_c(void *core, const char *key, const char *path, const char *lang) {
    return cc_asr_transcribe((cc_core *)core, key, path, lang);
}
static bool asr_cached_get_c(void *core, const char *key, char *buf, size_t cap) {
    return cc_asr_cached_get((cc_core *)core, key, buf, cap);
}
static int asr_enabled_c(void *core) {
    char *buf = malloc(65536);
    if (!buf) return -1;
    int n = cc_chat_general_settings((cc_core *)core, buf, 65536);
    int r = -1;
    if (n > 0) {
        jl_doc *d = jl_parse(buf, (size_t)n, NULL, 0);
        const jl_val *root = d ? jl_root(d) : NULL;
        const jl_val *data = root ? jl_get(root, "data") : NULL;
        const jl_val *v = root ? jl_get(root, "asr_enabled") : NULL;
        if (!v && data) v = jl_get(data, "asr_enabled");
        r = (v && v->type == JL_BOOL) ? (v->b ? 1 : 0) : 1;
        jl_free(d);
    }
    free(buf);
    return r;
}
static cc_req send_pack_sticker(void *core, const char *room, const char *pack, const char *item, const char *quoted, char *lid, size_t cap) {
    return cc_send_sticker((cc_core *)core, room, pack, item, quoted, lid, cap);
}
static int chat_state_get(void *core, const char *key, char *buf, size_t cap) { return cc_chat_state_get((cc_core *)core, key, buf, cap); }
static int chat_state_set(void *core, const char *key, const char *json) { return cc_chat_state_set((cc_core *)core, key, json); }

static cc_req cc_chat_folder_create_c(void *core, const char *json) { return cc_chat_folder_create((cc_core *)core, json); }
static cc_req cc_chat_folder_update_c(void *core, const char *id, const char *json) { return cc_chat_folder_update((cc_core *)core, id, json); }
static cc_req cc_chat_folder_delete_c(void *core, const char *id) { return cc_chat_folder_delete((cc_core *)core, id); }
static cc_req cc_chat_folders_reorder_c(void *core, const char *const *ids, size_t n) { return cc_chat_folders_reorder((cc_core *)core, ids, n); }

void bridge_source_from_core(bridge_source *out, cc_core *core) {
    memset(out, 0, sizeof *out);
    out->core = core;
    out->views_generation = views_gen;
    out->chat_list_acquire = list_acquire;
    out->chat_list_generation = list_gen;
    out->chat_list_release = cc_chat_list_release;
    out->timeline_acquire = tl_acquire;
    out->timeline_generation = tl_gen;
    out->timeline_release = cc_timeline_release;
    out->timeline_close = tl_close;
    out->self = self_of;
    out->self_names = self_names_of;
    out->open_room = open_room;
    out->auto_download_room = auto_download_room;
    out->auto_download_cancel = auto_download_cancel;
    out->send_text = send_text;
    out->retry = retry;
    out->discard = discard;
    out->set_muted = set_muted;
    /* 通知开关与静音在服务端是同一个 notification_settings：不给 set_notify，bridge 走 set_notify_mode（记住静音前的档位） */
    out->set_notify_mode = set_notify_mode;
    out->load_newer = load_newer;
    out->read_peer_until = read_peer_until;
    out->set_pinned = set_pinned;
    out->set_archived = set_archived;
    out->read_all = read_all;
    out->mark_read = mark_read;
    out->set_marked_unread = set_marked_unread;
    out->list_sync = list_sync;
    out->folder_create = cc_chat_folder_create_c;
    out->folder_update = cc_chat_folder_update_c;
    out->folder_delete = cc_chat_folder_delete_c;
    out->folders_reorder = cc_chat_folders_reorder_c;
    out->load_older = load_older;
    out->open_latest = open_latest;
    out->read_update = read_update;
    out->deleted_kind = deleted_kind;
    out->msg_recall = msg_recall;
    out->msg_hide = msg_hide;
    out->chat_delete = chat_delete;
    out->peer_events_load = peer_events_load;
    out->peer_events_get = peer_events_get;
    out->msg_edit = msg_edit;
    out->edit_check = edit_check;
    out->send_check = send_check;   /* FR-027 */
    out->last_editable = last_editable;
    out->draft_get = draft_get;
    out->draft_set = draft_set;
    out->typing_input = typing_input;
    out->typing_stop = typing_stop;
    out->typing_users = typing_users;
    out->cancel = cancel;
    out->group_role = group_role;
    out->group_member_role = group_member_role;
    out->user_profile_load = user_profile_load;
    out->user_profile_get = user_profile_get;
    out->presence_query = presence_query;
    out->presence_get = presence_get;
    out->group_load = group_load;
    out->group_info_get = group_info_get;
    out->group_members_get = group_members_get;
    out->room_media_load = room_media_load;
    out->reaction_toggle = reaction_toggle;
    out->reactions_load = reactions_load;
    out->message_pin = message_pin;
    out->pinned_load = pinned_load;
    out->pinned_get = pinned_get;
    out->message_favorite = message_favorite;
    out->favorites_load = favorites_load;
    out->message_favorited = message_favorited;
    out->mention_all_allowed = mention_all_allowed;
    out->message_pin_allowed = message_pin_allowed;
    out->read_details = read_details;
    out->jump = jump;
    out->send_quoted = send_quoted;
    out->send_forward = send_forward;
    out->send_text_lid = send_text_lid;
    out->send_text_ex = send_text_ex;
    out->e2ee_active = e2ee_active;
    out->send_files = send_files;
    out->download = download;
    out->tools = &bridge_tool_core_ops;   /* 022 T035 */
    out->friends = &bridge_friend_core_ops;   /* 022 T040 */
    out->groups = &bridge_group_core_ops;     /* 022 T041 */
    out->usersettings = &bridge_us_core_ops;  /* 022 T050 */
    out->account = &bridge_acct_core_ops;     /* 022 T050 */
    out->subscription = &bridge_sub_core_ops; /* 023 */
    out->send_sticker = send_sticker;
    out->sticker_packs_load = sp_load;
    out->sticker_packs_get = sp_get;
    out->sticker_packs_available = sp_available;
    out->sticker_packs_search = sp_search;
    out->sticker_pack_add = sp_add;
    out->sticker_pack_remove = sp_remove;
    out->send_pack_sticker = send_pack_sticker;
    out->auto_download_path = adl_path;
    out->auto_download_dest = adl_dest;
    out->cache_stats = cm_stats;
    out->cache_clear = cm_clear;
    out->asr_transcribe = asr_transcribe_c;
    out->asr_cached_get = asr_cached_get_c;
    out->asr_enabled = asr_enabled_c;
    out->chat_state_get = chat_state_get;
    out->chat_state_set = chat_state_set;
    out->auto_dates = true;
}
