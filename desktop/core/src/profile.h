/* 用户资料、在线状态、群资料与成员、共享媒体（022 T025 / T030 界面需要的核心接口）。核心内部模块。
 *
 * 服务端（读 api/src 核对）：
 *   - GET /users/{id}/card：陌生人也能查。{"id","nickname"(显示名，可能脱敏),"username"(可能脱敏),"avatar_url"("/users/{id}/avatar"
 *     或 null),"is_friend","is_self","has_pending_request","pending_direction","signature"?(只对本人或好友)}。
 *     不存在 / 已注销 / 封禁 404 + 40401；群成员资料受限 403 + 40305。
 *   - GET /users/{id}：只对本人或好友（否则 403 + 40301）。{"id","username","nickname","signature","avatar_url",
 *     "avatar_object_key","status","phone"?(按对方 phone_visibility 与例外名单，不可见时没有这个键),"account_deleted"?}。
 *   - POST /users/presence {"user_ids":[…]}（最多 200）：{"presence":[{"user_id","online","last_seen_at"|null,
 *     "last_seen_bucket"?}]}；只返回本人、好友与同房间成员，其余静默省略；不可见时 online=false、只有模糊档位。
 *     服务端没有下行的在线状态推送（只有客户端上行 presence 帧）：在线状态靠界面按 iOS / Android 的间隔轮询
 *     （打开私聊 30 s、列表 60 s）。
 *   - GET /rooms/{id}：{"success","room":{"id","name","description","avatar_url","avatar_object_key","room_type","owner_id",…}}。
 *   - GET /rooms/{id}/members：不分页、一次全部，[{"user_id","username"(受限时空串、可能脱敏),"nickname"?,"avatar_url"?,
 *     "avatar_object_key"?,"role":"owner"|"admin"|"member","joined_at"?}]，按入群时间升序；没有群昵称字段。非成员 403。
 *   - GET /rooms/{id}/announcement：{"roomId","content","createdBy","updatedBy","createdAt","updatedAt"}；没有公告 404 + 40401。
 *   - GET /rooms/{id}/settings（群成员；handlers/group_management.rs）：{"settings":{"join_approval_required","member_can_invite",
 *     "member_can_add_friends","require_admin_to_add_friends","member_can_pin_messages","invite_requires_approval",
 *     "member_can_create_polls","member_can_contact_admins","global_mute_enabled","global_mute_until"|null,…},
 *     "my_mute"?:{"is_muted","reason","muted_at","mute_until"}}。只对群请求（room_type 为 group 或没给）；失败沿用上次。
 *     服务端据此检查：member_can_pin_messages（普通成员置顶 / 取消置顶）、member_can_invite（普通成员邀请）、
 *     member_can_create_polls（普通成员发投票）、global_mute_enabled（普通成员发言）；改群名 / 头像 / 简介恒为群主或管理员，
 *     没有放开给成员的开关。WS group_settings_updated {room_id,global_mute_enabled,global_mute_reason,global_mute_until,
 *     global_mute_set_by} 只带全员禁言：就地改后整表重拉。
 *   - GET /rooms/{id}/media?kind=media|file|link|voice&before=&limit=（1–100，默认 50）：{"kind","available",
 *     "unavailable_reason"?,"items":[…],"has_more","next_cursor"}。
 *   - WS：group_member_changed {room_id,member_id,change_type(joined|kicked|role_changed|muted|unmuted|left),new_role,…}
 *     （主动退群服务端不广播）、group_owner_transferred {room_id,old_owner_id,new_owner_id}（旧群主降为 member）、
 *     room_updated {room_id,room_name,room_type,avatar_url,avatar_object_key,description}、
 *     group_announcement_updated {room_id,content|null,updated_by,updated_at}、group_dissolved {room_id}、
 *     friend_profile_updated {user_id,username,nickname,avatar_url,avatar_object_key}（只改昵称或头像时推）。
 *
 * 缓存：只在内存（同 iOS：资料卡、成员、在线状态都不落库），按会话代次隔离，退出 / 会话结束 / 换账号清空。
 * 用户资料最多 PF_USERS_MAX 个、在线状态最多 PF_PRESENCE_MAX 个、群最多 PF_GROUPS_MAX 个（最久没用的先丢）。
 * WS 增量只改已缓存的群：role_changed / kicked / left / 转让直接改；joined 先插入占位再整表重拉补资料，转让后也重拉一次；
 * 整表重拉按群合并（已排队还没开始的不再排），批量入群一人一条 joined 也只拉一两次。friendship_deleted 删该用户资料缓存；
 * chat_deleted left_group（本人退群）删该群缓存。群缓存被挤出时推 CC_EV_GROUP_INFO code 1。
 * 读接口（*_get、角色查询）任意线程可调，不做 IO。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../include/chatly_core.h"
#include "api.h"

typedef struct cc_pf cc_pf;

enum {
    CC_PF_CMD_USER = 210,     /* 公开：a = user_id，sess */
    CC_PF_CMD_PRESENCE = 211, /* 公开：c = user_id 数组 JSON（去重后 1–200），sess */
    CC_PF_CMD_GROUP = 212,    /* 公开或内部（req 0）：a = room_id，sess */
    CC_PF_CMD_WS = 213,       /* 内部：a = 推送原文，code = CC_WSE_*，sess */
    CC_PF_CMD_MEDIA = 214,    /* 公开：a = room_id，c = {"kind","before"?,"limit"}，sess */
    CC_PF_CMD_RELOAD = 215,   /* 内部（req 0）：WS 重连后重拉全部已缓存的群，sess */
    CC_PF_CMD_LAST = 219,
};

#define PF_USERS_MAX 256
#define PF_PRESENCE_MAX 2048
#define PF_GROUPS_MAX 32

typedef struct {
    void *ctx;
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    /* 当前会话代次（未登录 0）与本人用户 ID */
    uint64_t (*session)(void *ctx, char *uid, size_t cap);
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    void (*emit_fail)(void *ctx, cc_req req, const cc_api_result *r, const char *extra);
    void (*fail_local)(void *ctx, cc_req req, int fail, int code, const char *msg);
    /* 排内部命令（req 0） */
    bool (*enqueue)(void *ctx, int kind, const char *a, int code, uint64_t sess);
    /* 好友备注（私聊会话的 friend_remark，malloc），没有为 NULL。可为 NULL。 */
    char *(*friend_remark)(void *ctx, const char *user_id);
} cc_pf_host;

cc_pf *cc_pf_new(const cc_pf_host *h);
void cc_pf_free(cc_pf *pf);

/* ---- 后台线程 ---- */
void cc_pf_run(cc_pf *pf, int kind, cc_req req, const char *a, const char *c, int code, uint64_t sess,
               cc_net_cancel *cancel);
/* 退出、会话结束、换账号：丢掉全部缓存 */
void cc_pf_reset(cc_pf *pf);

/* ---- 任意线程 ---- */
/* 该 WS 事件是否归本模块（WS 线程据此排 CC_PF_CMD_WS） */
bool cc_pf_wants(int kind);
/* WS 重连后要不要重拉（有缓存的群） */
bool cc_pf_has_groups(cc_pf *pf);
int cc_pf_user_get(cc_pf *pf, const char *user_id, char *buf, size_t cap);
int cc_pf_presence_get(cc_pf *pf, const char *user_id, cc_presence *out);
int cc_pf_group_get(cc_pf *pf, const char *room_id, char *buf, size_t cap);
int cc_pf_member_role(cc_pf *pf, const char *room_id, const char *user_id);
int cc_pf_my_role(cc_pf *pf, const char *room_id, char *owner_id, size_t cap);
/* 群设置与本人角色（不算派生权限，见 core.c cc_group_policy_get）：0 有（群在缓存），1 没有。 */
int cc_pf_policy(cc_pf *pf, const char *room, cc_group_policy *out);
int cc_pf_members_get(cc_pf *pf, const char *room_id, size_t offset, size_t limit, char *buf, size_t cap);

/* ---- 纯函数（测试用） ---- */
int cc_pf_role_from(const char *s); /* "owner"/"admin"/"member" → CC_GROUP_ROLE_*；其他 CC_GROUP_ROLE_MEMBER */
/* 测试用：大于 0 时本模块第 N 次复制字符串返回 NULL（模拟内存不足），之后恢复。只在单线程的桩用例里设置。 */
extern int cc_pf_test_dup_fail;
