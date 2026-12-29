/* Chatly 桌面端数据模型（界面直接读取的平铺结构体）。字段对照 api/src/models、ios-app ChatModels.swift。
 *
 * 约定：
 * - 字符串均为 UTF-8、以 0 结尾；可缺省的字段缺省时为 NULL。
 * - 时间同时给出原文（*_at）与解析后的 Unix 毫秒（*_at_ms）；缺省或无法解析时毫秒为 0。
 * - 枚举未知取值不丢弃：枚举字段为 *_UNKNOWN，原文保存在 *_raw。
 * - 结构体及其字符串的内存属于创建它的容器（解析结果、快照），随容器一起释放。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CC_MSG_UNKNOWN = 0,
    CC_MSG_TEXT,
    CC_MSG_IMAGE,
    CC_MSG_FILE,
    CC_MSG_SYSTEM,
    CC_MSG_VIDEO,
    CC_MSG_AUDIO,
    CC_MSG_MIXED,
} cc_message_type;

typedef enum {
    CC_ROOM_UNKNOWN = 0,
    CC_ROOM_PRIVATE,
    CC_ROOM_GROUP,
    CC_ROOM_FAVORITE,
} cc_room_type;

/* deleted_reason（api/src/database/message_visibility.rs）；0 表示没有 */
typedef enum {
    CC_DEL_NONE = 0,
    CC_DEL_RECALLED = 1,
    CC_DEL_RECALLED_BY_ADMIN = 2,
    CC_DEL_HISTORY_CLEARED = 3,
    CC_DEL_DELETED_FOR_BOTH = 4,
    CC_DEL_ACCOUNT_PURGED = 5,
    CC_DEL_OTHER = 6,
} cc_deleted_reason;

typedef struct {
    const char *key;
    const char *name;
    const char *mime;
    const char *thumbnail_key;
    int64_t size;        /* -1 未知 */
    int32_t width, height;
    int64_t duration_ms; /* -1 未知 */
    const char *local_path; /* 本机正在上传的文件（T032 上传待发行，key 为空串）；服务端行为 NULL */
} cc_attachment;

typedef struct {
    cc_message_type type;
    const char *type_raw;
    int32_t position;
    const char *text;
    const cc_attachment *attachment; /* NULL 表示没有 */
    const char *extra_json;          /* extra 原样 JSON，NULL 表示没有 */
    /* extra 中界面常用的字段 */
    const char *poll_id;
    const char *system_event;
    const char *system_action;
    const char *actor_id;
    const char *sticker_pack_id, *sticker_item_id;
    bool has_link_preview;
} cc_part;

typedef struct {
    const char *reaction_key;
    int32_t count;
    bool has_self;
} cc_reaction;

typedef struct {
    const char *id;
    const char *room_id;
    const char *sender_id;
    const char *sender_username;
    const char *sender_nickname;
    const char *content;
    cc_message_type type;
    const char *type_raw;
    const char *created_at;
    int64_t created_at_ms;
    bool is_deleted;
    const cc_part *parts;
    size_t part_count;
} cc_message_quote;

typedef struct {
    const char *message_id;
    const char *room_id;
    const char *sender_id;
    const char *sender_nickname;
    const char *sender_username;
} cc_forward_source;

typedef struct {
    const char *id;
    const char *room_id;
    const char *sender_id;
    const char *sender_username;
    const char *sender_nickname;
    const char *sender_avatar_url;
    const char *sender_avatar_object_key;
    bool sender_account_deleted;
    const char *content;            /* 缺省为空串 */
    const char *encrypted_content;
    const char *encryption_metadata_json;
    cc_message_type type;           /* 缺省按 text */
    const char *type_raw;
    const char *status;             /* sent / delivered / read …，原文 */
    const char *created_at;
    int64_t created_at_ms;
    bool is_deleted;
    cc_deleted_reason deleted_reason;
    const char *deleted_by;
    bool recalled_by_admin;
    bool is_pinned;
    const char *pinned_at;
    int64_t pinned_at_ms;
    const char *pinned_by;
    bool is_edited;
    const char *edited_at;
    int64_t edited_at_ms;
    int64_t room_seq;               /* -1 表示没有（relay_only 或旧服务端） */
    const cc_message_quote *quoted; /* NULL 表示没有 */
    const cc_forward_source *forward;
    const cc_part *parts;
    size_t part_count;
    const cc_reaction *reactions;
    size_t reaction_count;
    /* 发送前翻译的原文：服务端只在查看者就是发送人时给（WS 帧不带，其余人没有该 key）；NULL 表示没有 */
    const char *original_text;
    /* 024 @ 提及：被 @ 的成员 ID（只含用户 ID；缺省为空）与是否 @所有人（缺省 false）。
     * 旧服务端 / 历史消息没有这两个字段，一律按“没有 @”。判断是否 @ 了本人用 cc_message_mentions_me（chatly_mention.h） */
    const char *const *mentioned_user_ids;
    size_t mentioned_user_count;
    bool mention_all;
} cc_message;

/* 会话列表里的最后一条消息摘要 */
typedef struct {
    const char *id;
    const char *content;
    cc_message_type type;
    const char *type_raw;
    const char *created_at;
    int64_t created_at_ms;
    const char *sender_id;
    const char *sender_username;
    const char *sender_nickname;
    bool is_sticker;
} cc_message_preview;

typedef struct {
    const char *room_id;
    cc_room_type room_type;
    const char *room_type_raw;
    /* 显示名按 Swift 规则：私聊 备注 > 昵称 > 用户名 > 房间名；群与收藏夹 房间名；都没有时为 NULL，由界面显示本地化默认名 */
    const char *display_name;
    const char *room_name;
    const char *description;
    const char *avatar_url;
    const char *avatar_object_key;  /* avatar_object_key > room_avatar_object_key > friend_avatar_object_key */
    const char *friend_user_id;
    const char *friend_remark;
    const char *friend_nickname;
    const char *friend_username;
    int32_t unread_count;
    const char *last_read_message_id;
    int64_t last_read_at_ms;
    int32_t notification_settings;
    bool is_muted;
    int64_t muted_until_ms;
    bool is_pinned;
    bool marked_unread;
    bool peer_deleted;
    int32_t translate_mode;
    const char *translate_peer_lang;
    int64_t history_cleared_at_ms;
    int64_t chat_deleted_at_ms;
    int64_t latest_seq;             /* -1 表示没有 */
    const cc_message_preview *last_message; /* NULL 表示没有 */
    /* 024 @ 提及：未读且 @ 了本人的消息数（缺省 0；私聊恒 0）与其中最早一条的消息 ID（NULL 表示没有 / 服务端没给） */
    int32_t unread_mention_count;
    const char *first_unread_mention_message_id;
} cc_chat;

typedef struct {
    const char *id;
    const char *username;
    const char *nickname;
    const char *email;
    const char *phone;
    const char *avatar_url;
    const char *avatar_object_key;
    const char *signature;
    const char *status;
} cc_user;

typedef struct {
    const char *token;
    const char *refresh_token;
    const char *device_id;
    cc_user user;
} cc_login_result;

typedef struct {
    const char *id;
    const char *friend_remark;
    const char *created_at;
    int64_t created_at_ms;
    cc_user user;
} cc_friend;

typedef struct {
    const char *id;
    const char *status;
    const char *message;
    bool is_incoming;
    const char *created_at;
    int64_t created_at_ms;
    const char *responded_at;
    int64_t responded_at_ms;
    cc_user requester;
    cc_user addressee;
} cc_friend_request;

typedef struct {
    const char *user_id;
    const char *username;
    const char *nickname;
    const char *role;   /* owner / admin / member，原文 */
    const char *joined_at;
    int64_t joined_at_ms;
} cc_group_member;

typedef struct {
    const char *id;
    const char *name;
    cc_room_type room_type;
    const char *room_type_raw;
    const char *description;
    const char *owner_id;
    const char *avatar_url;
    const char *avatar_object_key;
    const char *created_at;
    int64_t created_at_ms;
} cc_room;

/* POST /rooms/private（私聊目标） */
typedef struct {
    const char *room_id;
    const char *room_name;
    cc_room_type room_type;
    const char *room_type_raw;
    const char *friend_id;
    const char *friend_name;
    const char *friend_avatar;
    const char *friend_avatar_object_key;
} cc_private_chat_target;

/* ---- WebSocket 下行事件类型（api/src/websocket/protocol.rs） ---- */
typedef enum {
    CC_WSE_UNKNOWN = 0,
    CC_WSE_AUTHED,
    CC_WSE_JOINED,
    CC_WSE_LEFT,
    CC_WSE_MESSAGE,
    CC_WSE_MESSAGE_READ,
    CC_WSE_MESSAGE_UPDATE,
    CC_WSE_PIN_UPDATE,
    CC_WSE_ERROR,
    CC_WSE_PONG,
    CC_WSE_FRIEND_REQUEST_UPDATE,
    CC_WSE_ROOM_CREATED,
    CC_WSE_ROOM_UPDATED,
    CC_WSE_USER_BANNED,
    CC_WSE_GROUP_DISSOLVED,
    CC_WSE_GROUP_OWNER_TRANSFERRED,
    CC_WSE_GROUP_SETTINGS_UPDATED,
    CC_WSE_GROUP_MEMBER_CHANGED,
    CC_WSE_ROOM_HISTORY_CLEARED,
    CC_WSE_MESSAGES_HIDDEN,
    CC_WSE_CHAT_DELETED,
    CC_WSE_FRIENDSHIP_DELETED,
    CC_WSE_FRIEND_PROFILE_UPDATED,
    CC_WSE_POLL_UPDATE,
    CC_WSE_REACTION_UPDATE,
    CC_WSE_TYPING_UPDATE,
    CC_WSE_QR_STATUS_CHANGED,
    CC_WSE_GROUP_INVITATION,
    CC_WSE_GROUP_ANNOUNCEMENT_UPDATED,
    CC_WSE_USER_SETTINGS_UPDATE,
    CC_WSE_CHAT_FOLDERS_UPDATE,
    CC_WSE_ROOM_MARKED_UNREAD_UPDATE,
    CC_WSE_ENTITLEMENTS_UPDATE,
    CC_WSE_USER_QR_TOKEN_UPDATE,
    CC_WSE_DIAGNOSTIC_LOG_REQUEST,
    CC_WSE__COUNT
} cc_ws_event_kind;

/* type 字符串 → 枚举（未知返回 CC_WSE_UNKNOWN）；枚举 → type 字符串 */
cc_ws_event_kind cc_ws_event_kind_from(const char *type);
const char *cc_ws_event_kind_name(cc_ws_event_kind kind);

#ifdef __cplusplus
}
#endif
