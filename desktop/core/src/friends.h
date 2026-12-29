/* 好友、好友申请、黑名单、举报、我的二维码（022 T040 界面需要的核心接口）。核心内部模块。
 *
 * 服务端（读 api/src 核对，routes.rs / handlers/friend.rs / user.rs / user_block.rs / user_qr.rs / report.rs）：
 *   - GET /friends：[FriendInfo]，FriendInfo {"id","user":UserInfo,"created_at","friend_remark"?}，按成为好友时间倒序；
 *     已注销的好友保留（user.account_deleted = true）。UserInfo {"id","username","email","nickname"?,"signature"?,
 *     "avatar_url"?,"avatar_object_key"?,"status","phone"?,"account_deleted"?（false 时省略）}。
 *   - GET /users/search?keyword=&limit=（1–50，默认 20；关键字去空白后为空 400）：[UserInfo]。
 *   - GET /friends/requests?direction=incoming|outgoing&status=pending|accepted|declined|withdrawn：[FriendRequestInfo]，
 *     {"id","requester":UserInfo,"addressee":UserInfo,"status","message"?,"created_at","responded_at"?,"is_incoming"}。
 *   - POST /friends/requests {"target_user_id","message"?}：FriendRequestInfo。自己 400；对方不存在 404；拉黑 403；
 *     群成员资料受限 403 40305；对方加我方式不允许 403 40303；重复 409 40901。
 *   - POST /friends/requests/{id}/respond {"action":"accept"|"decline"}、POST /friends/requests/{id}/withdraw：FriendRequestInfo。
 *   - PATCH /friends/{uid}/remark {"remark"|null}（空白即删除）：{"remark"|null}；不是好友 400。
 *   - DELETE /friends/{uid}：{"success","message"}；不是好友 404。双方都收到 WS friendship_deleted {user_id}。
 *   - POST /friends/{uid}/chat：{"room_id","room_name","room_type","friend_id","friend_name","friend_avatar"?,
 *     "friend_avatar_object_key"?}（没有私聊就建）。
 *   - GET /users/blocked?limit=（1–100，默认 50）&offset=：{"items":[{"userId","username","nickname"?,"avatarUrl"?,
 *     "signature"?,"blockedAt"}],"total"}（camelCase）。POST /users/blocked {"user_id"}：{"success":true}（重复拉黑幂等）；
 *     DELETE /users/blocked/{uid}：{"success":true}，没拉黑过 404。拉黑不删好友关系、服务端不推送。
 *   - GET /users/me/qr-token、POST /users/me/qr-token/reset：{"token","created_at","url","qr_content"}。
 *     GET /users/qr/{token}/card：UserCard（同 /users/{id}/card）；令牌无效 / 已重置 404。
 *   - POST /reports/attachments/signature {"filename"?,"content_type"(图片),"file_size"(≤10 MiB),"hash_value"?,"hash_alg"?}：
 *     {"success","message","key"?,"signature"?(直传签名，同消息附件)}；PUT 后 POST /reports/attachments/commit
 *     {"key","hash_value"?,"hash_alg"?,"file_size"?}。POST /reports {"target_type":"room"|"user"|"message","target_id",
 *     "content","attachment_keys":[…],"room_id"?(message 必填；user 可选，为共同会话),"reason"?(harassment|fraud|
 *     inappropriate_content|spam|illegal|other),"message_snapshot"?{"text","message_type"},"include_recent_messages"}：
 *     {"success","message","report_id"}。room/user 要非空内容与至少一张截图（带最近消息且取得到时截图可选）；限流 429 42901。
 *   - WS：friend_request_update {pending_count}（申请新建、处理、撤回时推给双方：pending_count 为本人待处理的收到申请数）、
 *     friendship_deleted {user_id}、friend_profile_updated {user_id,username,nickname,avatar_url,avatar_object_key}、
 *     user_qr_token_update {token,created_at,url,qr_content}（本人在别的设备重置了二维码，推给本人全部连接）。
 *
 * 缓存（同 iOS ContactsController / ContactCacheStore）：
 *   - 好友列表：内存 + 账号目录 friends.dat（登录后先载入，界面可先显示；cc_friends_load 拉服务端整表替换并写回）。
 *     friend_profile_updated 就地改昵称、用户名、头像；friendship_deleted 删掉；改备注、删好友成功后就地改；
 *     friend_request_update 与 WS 重连后，已加载过的整表重拉（对方接受申请后成为好友）。
 *   - 好友申请：内存；cc_friend_requests_load 取 pending 的收到 / 发出两张表；friend_request_update 记下待处理数并在
 *     加载过时重拉；发出 / 处理 / 撤回成功后就地改。
 *   - 黑名单：内存；cc_blocked_load 分页取全（最多 BLOCKED_MAX 条）；拉黑 / 解除成功后就地改；WS 重连后加载过的重取。
 *   - 我的二维码：内存；user_qr_token_update 时换上新的（不管加载过没有）并推 CC_EV_MY_QR；WS 重连后有的重取。
 *   - 超过上限（好友、申请各方向 FRIENDS_MAX，黑名单 BLOCKED_MAX）只留前面的，列表 JSON、DONE（好友另有事件与 friends.dat）
 *     带 "truncated":true，界面应提示。
 *   退出、会话结束、换账号：内存全部丢掉（friends.dat 跟着账号目录；手动退出的缓存清理一并删除）。
 * 读接口（*_get）任意线程可调，不做 IO。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../include/chatly_core.h"
#include "api.h"

typedef struct cc_fr cc_fr;
struct cc_db;

enum {
    CC_FR_CMD_FRIENDS = 240,  /* 公开或内部（req 0）：sess */
    CC_FR_CMD_SEARCH = 241,   /* 公开：a = 关键字，code = limit */
    CC_FR_CMD_REQUESTS = 242, /* 公开或内部（req 0）：sess */
    CC_FR_CMD_REQ_SEND = 243, /* 公开：a = user_id，c = 留言（可为 NULL） */
    CC_FR_CMD_REQ_RESPOND = 244, /* 公开：a = request_id，code = 1 接受 / 0 拒绝 */
    CC_FR_CMD_REQ_WITHDRAW = 245, /* 公开：a = request_id */
    CC_FR_CMD_REMARK = 246,   /* 公开：a = user_id，c = 备注（NULL 删除） */
    CC_FR_CMD_DELETE = 247,   /* 公开：a = user_id */
    CC_FR_CMD_CHAT = 248,     /* 公开：a = user_id */
    CC_FR_CMD_BLOCKED = 249,  /* 公开或内部（req 0，拉黑非好友后重取名字头像）：sess */
    CC_FR_CMD_BLOCK = 250,    /* 公开：a = user_id，code = 1 拉黑 / 0 解除 */
    CC_FR_CMD_QR = 251,       /* 公开：code = 1 重置 */
    CC_FR_CMD_QR_CARD = 252,  /* 公开：a = 令牌 */
    CC_FR_CMD_REPORT = 253,   /* 公开：c = 请求 JSON（见 friends.c run_report） */
    CC_FR_CMD_WS = 254,       /* 内部：a = 推送原文，code = CC_WSE_* */
    CC_FR_CMD_RELOAD = 255,   /* 内部（req 0）：WS 重连后重拉已加载过的好友与申请 */
    CC_FR_CMD_LAST = 259,
};

#define FR_FRIENDS_MAX 5000
#define FR_BLOCKED_MAX 2000
#define FR_REMARK_MAX 24 /* 字符（同 iOS ContactsController.remarkLimit） */
#define FR_REPORT_SHOTS_MAX 4 /* 同 iOS ReportController.screenshotLimit（服务端不限张数） */
#define FR_CONTEXT_MAX 20        /* 举报附带的最近消息条数（服务端 REPORT_CONTEXT_MAX） */
#define FR_CONTEXT_TEXT_MAX 2000 /* 每条正文 / 消息快照的字符数（服务端按 Unicode 标量计，超过整次 400） */
#define FR_REPORT_SHOT_MAX_BYTES ((uint64_t)10 << 20)

typedef struct {
    void *ctx;
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    uint64_t (*session)(void *ctx, char *uid, size_t cap);
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    void (*emit_fail)(void *ctx, cc_req req, const cc_api_result *r, const char *extra);
    void (*fail_local)(void *ctx, cc_req req, int fail, int code, const char *msg);
    bool (*enqueue)(void *ctx, int kind, const char *a, int code, uint64_t sess);
    /* 当前账号数据（未登录 NULL）：friends.dat 读写 */
    struct cc_db *(*db)(void *ctx);
    /* 举报截图直传：网络与临时取消 */
    cc_net *(*net)(void *ctx);
    /* 举报附带最近消息（后台线程，可为 NULL）：*mode 为 1（E2EE / relay_only，要客户端提交）、0（服务端自取）、
     * -1（运行模式不知道）；mode 不为 0 且 room 打开着时返回 cc_fr_context_json 的结果（malloc），否则 NULL。 */
    char *(*report_context)(void *ctx, const char *room, int *mode);
} cc_fr_host;

cc_fr *cc_fr_new(const cc_fr_host *h);
void cc_fr_free(cc_fr *fr);

/* ---- 后台线程 ---- */
void cc_fr_run(cc_fr *fr, int kind, cc_req req, const char *a, const char *c, int code, uint64_t sess,
               cc_net_cancel *cancel);
/* 登录（账号数据已打开）后：载入 friends.dat（后台线程） */
void cc_fr_on_login(cc_fr *fr, uint64_t sess);
/* 退出、会话结束、换账号：丢掉全部内存缓存 */
void cc_fr_reset(cc_fr *fr);

/* ---- 任意线程 ---- */
bool cc_fr_wants(int kind);
/* WS 重连后要不要重拉（加载过好友、申请、黑名单或有二维码） */
bool cc_fr_loaded(cc_fr *fr);
int cc_fr_friends_get(cc_fr *fr, char *buf, size_t cap);
int cc_fr_friend_get(cc_fr *fr, const char *user_id, char *buf, size_t cap);
int cc_fr_is_friend(cc_fr *fr, const char *user_id);
/* 好友备注（malloc，没有 NULL）；*known 为好友列表是否有这个人 */
char *cc_fr_remark(cc_fr *fr, const char *user_id, bool *known);
int cc_fr_requests_get(cc_fr *fr, char *buf, size_t cap);
int cc_fr_pending(cc_fr *fr);
int cc_fr_blocked_get(cc_fr *fr, char *buf, size_t cap);
int cc_fr_is_blocked(cc_fr *fr, const char *user_id);
int cc_fr_qr_get(cc_fr *fr, char *buf, size_t cap);

/* ---- 纯函数（测试用） ---- */
/* s 前 n 字节里最多 max_cp 个码点的字节数（不截半个字符；不合法字节按 1 个算） */
size_t cc_fr_cp_prefix(const char *s, size_t n, size_t max_cp);
/* 删号后的占位用户名 deleted_<id>（同 iOS ChatRealtimeController.isDeletedAccountPlaceholder） */
bool cc_fr_deleted_placeholder(const char *username);
/* 举报的 context_messages（服务端 ClientContextMessage 数组）：msgs 为会话里的消息 JSON（按时间正序），取最后
 * FR_CONTEXT_MAX 条（已删除、系统消息、local- 待发行、加密消息（桌面端解不开）、正文空白且没附件的不计）；每条 {"message_id","sender_id","sender_name"（昵称去空白 ?? 用户名）,
 * "message_type","text"（按码点截到 FR_CONTEXT_TEXT_MAX）,"created_at","attachments":[{"type","name"}]（≤10）}。malloc。 */
char *cc_fr_context_json(const char *const *msgs, size_t n);
/* 备注规范化：去首尾空白，最多 FR_REMARK_MAX 个字符（UTF-8 按码点截），空为 NULL（malloc） */
char *cc_fr_remark_norm(const char *s);
