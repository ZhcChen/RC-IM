/* 群管理（022 T041 界面需要的核心接口）。核心内部模块；群资料 / 成员 / 公告 / 设置的缓存仍在 profile 模块（T025 / T030），
 * 本模块做“我的群”列表、收到的群邀请与各项管理操作，操作成功后经宿主让 profile 重拉该群、会话列表重同步。
 *
 * 服务端（读 api/src 核对：routes.rs / handlers/room.rs / group_management.rs / group_announcement.rs /
 * group_invite_links.rs；错误体 {code,message}，403 40301、404 40401、400 42201 / 42202、409 40901、422 50001）：
 *   - GET /groups/directory：本人所在的群（room_type group），[{"room_id","name","description"?,"avatar_url"?,
 *     "avatar_object_key"?,"member_count","is_favorited","favorited_at"?}]，收藏的在前、其余按更新时间倒序。
 *   - POST /rooms {"name"(去空白非空；库里 varchar(100)),"description"?,"room_type":"group","member_ids":[…]}（去掉本人、
 *     去重后至少 1 人）：{"room":Room,"added_user_ids","invited_user_ids"(对方不允许直接拉入，改发邀请),
 *     "rejected_user_ids","rejected":[{"user_id","reason":"blocked"}]}；全被拒 403 40301。建群不能带头像。
 *     WS room_created 推给群主与直接入群的人。
 *   - PATCH /rooms/{id} {"name"?,"description"?}（群主或管理员；服务端不校验不去空白，null 不改，"" 存成空）：
 *     {"success","message","room":Room}；WS room_updated。
 *   - 群头像：POST /rooms/{id}/avatar/direct-upload {"filename","content_type"(image/ 开头),"file_size"(≤5 MiB),"hash_value",
 *     "hash_alg":2} → {"success","message","key"?,"signature"?}（类型 / 大小不对时 200 + success false；同 hash 已传过时
 *     signature 为 null，直接 commit）；PUT；POST …/avatar/commit {"key"} → {"success","message","avatar_url"}；
 *     WS room_updated。群主或管理员。
 *   - 公告：PUT /rooms/{id}/announcement {"content"}（去空白非空，服务端不限长，客户端同 iOS / Android ≤500）；
 *     DELETE（没有 404）。WS group_announcement_updated。群主或管理员。
 *   - 群规：GET /rooms/{id}/rules → {"rules":[{"id","room_id","title","content","creator_id","order_index","is_active",
 *     "created_at","updated_at"}]}（order_index、创建时间升序）；POST {"title","content","order_index"?} → {"rule"}；
 *     PATCH /rules/{rid} {"title"?,"content"?,"order_index"?,"is_active"?} → {"rule"}；DELETE → 204。title 库里
 *     varchar(200)，服务端不校验不去空白。写操作群主或管理员；都不推送。
 *   - 设置：PATCH /rooms/{id}/settings {join_approval_required,member_can_invite,member_can_add_friends,
 *     require_admin_to_add_friends,member_can_pin_messages,invite_requires_approval,member_can_create_polls,
 *     member_can_contact_admins}（都可省略，省略不改）→ {"settings"}；WS group_settings_updated（只带全员禁言）。
 *     全员禁言：POST /rooms/{id}/mutes/global {"enabled","reason"?,"duration_minutes"?(null 不限时)} → {"settings"}。
 *   - 日志：GET /rooms/{id}/operation-logs?limit=(1–100)&cursor= → {"logs":[{"id","room_id","operator_id",
 *     "target_user_id"?,"operation_type","operation_data"?,"created_at"}],"total","next_cursor"?,"has_more"}；群主或管理员。
 *   - 转让：POST /rooms/{id}/transfer {"new_owner_id"} → {"room_id","owner_id"}（只有群主；目标不是成员 404）；
 *     WS group_owner_transferred 推给全体成员。
 *   - 退群：POST /rooms/{id}/leave → {"ok"}；群主 403（先转让）。服务端不推送（本人其他设备与其他成员都收不到）。
 *   - 解散：DELETE /rooms/{id} → {"success"}；只有群主。WS group_dissolved {room_id} 推给原全体成员。
 *   - WS（本模块用到的）：room_created、room_updated {room_id,room_name,avatar_url,avatar_object_key,description}、
 *     group_dissolved {room_id}、group_member_changed {room_id,member_id,change_type(joined|kicked|role_changed|
 *     muted|unmuted),…}（被移出也推给本人）、group_owner_transferred、chat_deleted {room_id,left_group}（本人别的设备
 *     删聊天顺带退群）。
 *
 * 缓存（同 iOS 群目录：进页面先显示上次，再拉服务端）：
 *   - 我的群：内存；cc_my_groups_load 整表替换；本机建群 / 入群 / 退群 / 解散、WS 改名改头像、被移出、解散就地改，
 *     room_created、有人入群或被移出（人数变化）时加载过的重拉；WS 重连后加载过的重拉。
 *   退出、会话结束、换账号：内存全部丢掉。读接口任意线程可调，不做 IO。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../include/chatly_core.h"
#include "api.h"

typedef struct cc_gp cc_gp;

enum {
    CC_GP_CMD_MY = 260,          /* 公开或内部（req 0）：我的群 */
    CC_GP_CMD_CREATE = 261,      /* 公开：c = {"name","description"?,"member_ids":[…],"avatar"?} */
    CC_GP_CMD_UPDATE = 262,      /* 公开：a = room，c = {"name"?,"description"?} */
    CC_GP_CMD_AVATAR = 263,      /* 公开：a = room，c = 图片路径 */
    CC_GP_CMD_ANNOUNCE = 264,    /* 公开：a = room，c = 公告（NULL 删除） */
    CC_GP_CMD_RULES = 265,       /* 公开：a = room */
    CC_GP_CMD_RULE_SAVE = 266,   /* 公开：a = room，c = {"rule_id"?,"title"?,"content"?,"order_index"?,"is_active"?} */
    CC_GP_CMD_RULE_DELETE = 267, /* 公开：a = room，c = rule_id */
    CC_GP_CMD_SETTINGS = 268,    /* 公开：a = room，c = PATCH 正文 */
    CC_GP_CMD_GLOBAL_MUTE = 269, /* 公开：a = room，code = 1 开 / 0 关，c = {"duration_minutes"?} */
    CC_GP_CMD_LOGS = 270,        /* 公开：a = room，c = {"cursor"?,"limit"} */
    CC_GP_CMD_TRANSFER = 271,    /* 公开：a = room，c = user_id */
    CC_GP_CMD_LEAVE = 272,       /* 公开：a = room */
    CC_GP_CMD_DISSOLVE = 273,    /* 公开：a = room */
    CC_GP_CMD_WS = 274,          /* 内部：a = 推送原文，code = CC_WSE_* */
    CC_GP_CMD_RELOAD = 275,      /* 内部（req 0）：WS 重连后重拉加载过的列表 */
    CC_GP_CMD_ADMIN = 276,       /* 公开：a = room，c = user_id，code 1 设管理员 / 0 撤销 */
    CC_GP_CMD_REMOVE = 277,      /* 公开：a = room，c = user_id */
    CC_GP_CMD_MUTE = 278,        /* 公开：a = room，c = user_id，code ≥0 禁言小时（0 永久）/ -1 解禁 */
    CC_GP_CMD_MUTES = 279,       /* 公开：a = room */
    CC_GP_CMD_ADD = 280,         /* 公开：a = room，c = {"user_ids":[…]}（群主 / 管理员直接拉人） */
    CC_GP_CMD_INVITE = 281,      /* 公开：a = room，c = {"user_ids":[…],"message"?}（邀请，可能进审核） */
    CC_GP_CMD_APPROVALS = 282,   /* 公开：a = room，c = 状态 pending|approved|rejected|all */
    CC_GP_CMD_APPROVAL_REVIEW = 283, /* 公开：a = room，c = {"id","reason"?}，code 1 同意 / 0 拒绝 */
    CC_GP_CMD_INVITATIONS = 284, /* 公开或内部（req 0）：收到的群邀请（待处理） */
    CC_GP_CMD_INVITATION_RESPOND = 285, /* 公开：a = invitation_id，c = room_id（缓存里没有时用），code 1 接受 / 0 拒绝 */
    CC_GP_CMD_JOIN_REQUESTS = 286, /* 公开：a = room */
    CC_GP_CMD_JOIN_REVIEW = 287, /* 公开：a = room，c = {"id","reason"?}，code 1 同意 / 0 拒绝 */
    CC_GP_CMD_LINKS = 288,       /* 公开：a = room */
    CC_GP_CMD_LINK_SAVE = 289,   /* 公开：a = room，c = {"expires_in_seconds"?,"max_uses"?,"require_review"?} 或 {"reset_link_id"} */
    CC_GP_CMD_LINK_DELETE = 290, /* 公开：a = room，c = link_id */
    CC_GP_CMD_LINK_PREVIEW = 291, /* 公开：a = 邀请码 */
    CC_GP_CMD_LINK_JOIN = 292,   /* 公开：a = 邀请码 */
    CC_GP_CMD_JOIN = 293,        /* 公开：a = room（入群申请通过后进群） */
    CC_GP_CMD_JOIN_APPLY = 294,  /* 公开：a = room，c = 留言（可 NULL） */
    CC_GP_CMD_BAN = 295,         /* 公开：a = room，c = {"user_id","reason"?,"duration_days"?}（封禁并移出） */
    CC_GP_CMD_UNBAN = 296,       /* 公开：a = room，c = user_id */
    CC_GP_CMD_BANS = 297,        /* 公开：a = room，c = {"cursor"?,"limit"}（封禁名单，群主 / 管理员） */
    CC_GP_CMD_LAST = 299,
};

#define GP_NAME_MAX 64             /* 群名（字符，同 iOS / Android nameLimit） */
#define GP_DESC_MAX 255            /* 群简介（字符） */
#define GP_ANNOUNCE_MAX 500        /* 公告（字符，同 iOS / Android） */
#define GP_RULE_TITLE_MAX 200      /* 群规标题（字符，服务端库里 varchar(200)） */
#define GP_RULE_CONTENT_MAX 65536  /* 群规正文（字节；服务端不限，核心防呆） */
#define GP_PICK_MAX 199            /* 建群一次选的人（同 Android MEMBER_LIMIT - 1） */
#define GP_GROUPS_MAX 2000         /* 我的群上限（超过只留前面的并标 truncated） */
#define GP_AVATAR_MAX_BYTES ((uint64_t)5 << 20)
#define GP_AVATAR_EDGE 1024        /* 头像压缩：长边 1024、JPEG 0.85（同 iOS GroupAvatarPicker） */
#define GP_AVATAR_QUALITY 85
#define GP_REASON_MAX 200          /* 入群留言、审核理由（字符，同服务端 / iOS） */
#define GP_CODE_LEN 22             /* 邀请码长度（服务端 [A-Za-z0-9_-]{22}） */

/* 宿主联动（cc_gp_host.sync 的 what） */
enum {
    CC_GP_SYNC_GROUP = 1, /* 群资料 / 成员 / 设置变了：profile 重拉该群（加载过的） */
    CC_GP_SYNC_LEFT = 2,      /* 本机退群成功：profile 删该群缓存，会话列表移除（同本机删聊天并退群的合成事件） */
    CC_GP_SYNC_CHATS = 3,     /* 本人新入群（建群、接受邀请、链接入群）：会话列表重同步 */
    CC_GP_SYNC_DISSOLVED = 4, /* 本机解散成功：同上（合成 group_dissolved） */
};

typedef struct {
    void *ctx;
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    uint64_t (*session)(void *ctx, char *uid, size_t cap);
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    void (*emit_fail)(void *ctx, cc_req req, const cc_api_result *r, const char *extra);
    void (*fail_local)(void *ctx, cc_req req, int fail, int code, const char *msg);
    bool (*enqueue)(void *ctx, int kind, const char *a, int code, uint64_t sess);
    cc_net *(*net)(void *ctx);
    /* 头像压缩的临时目录（账号目录下）；没有返回 false（照原图上传） */
    bool (*tmp_dir)(void *ctx, char *out, size_t cap);
    /* 本人在群里的角色（profile 缓存，CC_GROUP_ROLE_*；任意线程） */
    int (*my_role)(void *ctx, const char *room);
    /* 联动（后台线程）：what 见 CC_GP_SYNC_* */
    void (*sync)(void *ctx, const char *room, int what, uint64_t sess);
} cc_gp_host;

cc_gp *cc_gp_new(const cc_gp_host *h);
void cc_gp_free(cc_gp *gp);

/* ---- 后台线程 ---- */
void cc_gp_run(cc_gp *gp, int kind, cc_req req, const char *a, const char *c, int code, uint64_t sess,
               cc_net_cancel *cancel);
/* 复位（退出 / 换账号）。floor 为复位时认证模块的会话代次（cc_auth_session_id，已登出时也是新的那一代）：之后代次
 * 比它小的旧会话结果（锁外查过会话、复位后才进锁的 gone / WS）不能把模块认回旧会话。 */
void cc_gp_reset(cc_gp *gp, uint64_t floor);

/* ---- 任意线程 ---- */
bool cc_gp_wants(int kind);
bool cc_gp_loaded(cc_gp *gp);
int cc_gp_groups_get(cc_gp *gp, char *buf, size_t cap);
int cc_gp_invitations_get(cc_gp *gp, char *buf, size_t cap);
int cc_gp_invitations_count(cc_gp *gp); /* 没加载过 -1 */

/* ---- 纯函数（测试用） ---- */
/* 去首尾空白后最多 max_cp 个字符；空为 NULL，超长时 *too_long 为 true 且返回 NULL（malloc） */
char *cc_gp_text_norm(const char *s, size_t max_cp, bool *too_long);
/* 成员操作位（CC_GROUP_ACT_*），同 iOS GroupPolicy.memberActions / Android V4GroupPermissions */
unsigned cc_gp_member_actions(int my_role, int target_role, bool self);
/* 邀请码：裸码或 http(s)://www.imchatly.com/g/<code>（a.imchatly.com 同），可带 / ? # 尾巴 */
bool cc_gp_invite_code(const char *in, char out[GP_CODE_LEN + 1]);
/* 链接预览状态（同 iOS V4InviteJoinState.from，只按 status，不看 room 是否为空）：member > banned > dissolved >
 * expired > full > revoked（含未知状态）> approved（join_status 1）> pending > require_review > joinable。
 * join_status：-1 未知 / 0 / 1 / 2 */
const char *cc_gp_link_state(const char *status, bool is_member, bool is_banned, bool pending,
                             int join_status, bool require_review);
