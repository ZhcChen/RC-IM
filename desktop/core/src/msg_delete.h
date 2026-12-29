/* 撤回、删除与对账（022 T084，019 FR-001～FR-004、FR-010～FR-012、契约 deletion-and-privacy.md）。核心内部使用。
 *
 * 协议（服务端 api/src/handlers/chat_deletion.rs、message.rs，以源码为准）：
 *   DELETE /rooms/{room}/messages/{id}             撤回一条：MessageInfo（019 起不带原文，带 deleted_reason 1 / 2）；
 *                                                  400 不存在 / 已删除 / 不属于房间，403 无权限，409/40902 relay_only
 *   POST   /rooms/{room}/messages/recall-batch     {"message_ids":[…]}（1～100）→ {room_id, recalled_ids, skipped[{id,reason}]}，
 *                                                  reason：not_found / already_deleted / forbidden / owner_message；旧服务端 404
 *   POST   /rooms/{room}/messages/hide             仅自己删除（1～100）→ {room_id, hidden_ids, skipped_ids}；409/40902 relay_only
 *   POST   /chats/{room}/delete                    {for_both, leave_group} → {room_id, deleted_at, for_both, left_group, deleted_count}
 *   GET    /rooms/{room}/peer-events               需 chat.peer_history_view（否则 403）→ {room_id, events[{type, at}], removed_by_peer}
 *   WS message_update（update_type deleted，带 deleted_reason / deleted_by / recalled_by_admin / deleted_at，不带原文）、
 *      messages_hidden{room_id, message_ids}、room_history_cleared{room_id, cleared_by, cleared_at, deleted_reason?, for_both?, retained?}、
 *      chat_deleted{room_id, deleted_at, for_both, left_group}、friendship_deleted{user_id}。
 *
 * 本地规则（对照 iOS ChatDetailController.applyMessageUpdate / applyHistoryCleared、ChatRealtimeController、
 * ChatHistoryReconciler）：
 *   - 撤回（含管理员撤回、批量）：窗口里的行改成已删除（is_deleted、deleted_reason、deleted_by、recalled_by_admin、deleted_at，
 *     取消置顶），按当前权益决定是否保留原文（cc_policy_retains；管理员撤回一律去掉正文、分段、附件与密文）；
 *     引用了它的行把引用块改成已删除占位（content 去掉、parts 置空，同服务端 build_quoted_payload）。
 *     本地缓存（db）只存“服务端还会返回给本人的样子”：保留原文的行、开通 msg.view_recalled 时的管理员撤回占位写回；
 *     其余（普通撤回占位）从缓存删除——服务端对未开通者不再返回这些行，窗口里的占位到下次对账消失。
 *   - 仅自己删除（含他端 messages_hidden）：窗口与缓存删除这些行（不论服务端是否认得，skipped 也删）。relay_only 时
 *     （运行模式已知为 relay_only，或服务端回 40902）只做本地删除。
 *   - 对方清空 / 为对方删除（room_history_cleared）：retained 时把 cleared_at 及之前的未删除行（系统消息、待发行除外）标为
 *     deleted_reason 3 / 4 并按权益保留原文（同撤回），并刷新 peer-events；否则按 cleared_at 截断（db 与窗口）。
 *   - 删除聊天（本机或他端 chat_deleted）：按 deleted_at 截断；本机删除成功时会话从列表移除（同他端事件）。
 *   - 离线对账：会话整表同步成功后按每个会话的可见起点截断（同一会话只在截断点前进时做）；重连后时间线对已打开的会话
 *     重新拉取服务端窗口对账（timeline.h cc_tl_reconcile）。
 *
 * 编辑（T030，api/src/handlers/message.rs edit_message，以源码为准）：
 *   PATCH /rooms/{room}/messages/{id} {"content"} → MessageInfo（服务端去首尾空白；为空或超过 10000 字节 400/42201）。
 *   拒绝：不在房间 403/40301；relay_only 400/42201（“relay_only 模式暂不支持编辑消息”）；消息不存在 / 不属于房间 /
 *   已删除 / 不是文本 / 投票 400/42201；不是本人发的 403/40301；群里普通成员编辑成含 @所有人 403/40301。服务端没有编辑时限。
 *   成功后服务端广播 message_update（update_type edited，带 content 与 edited_at），本人其他设备与本机都会收到。
 *   本地：成功即把回执里的 content / edited_at 写进窗口与缓存的这一行（cc_tl_edit_patch，较晚的编辑不被较早的覆盖），
 *   末条是它时会话列表预览同改（host.edited）。正文与本地行相同时不发请求，直接以 DONE（unchanged）结束（同 iOS）。
 *   失败只推 CC_EV_FAILED（payload 同 CC_FAIL_*，带 server_message），本地不动。
 *
 * 线程：cc_md_* 的命令与事件处理只在核心后台线程（与其他命令串行）；cc_md_peer_get 任意线程。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"

struct cc_db;
struct cc_tl;
typedef struct cc_md cc_md;

/* 命令号（core.c 的命令队列，号段 200–209） */
enum {
    CC_MD_CMD_RECALL = 200,      /* 公开：a = room_id，c = ID 数组 JSON，sess */
    CC_MD_CMD_HIDE = 201,        /* 公开：同上 */
    CC_MD_CMD_CHAT_DELETE = 202, /* 公开：a = room_id，code = CC_MD_FOR_BOTH | CC_MD_LEAVE_GROUP，sess */
    CC_MD_CMD_PEER = 203,        /* 公开或内部（req 0）：a = room_id，sess */
    CC_MD_CMD_WS = 204,          /* 内部：a = 推送原文，code = CC_WSE_*，sess */
    CC_MD_CMD_EDIT = 205,        /* 公开（T030）：a = room_id，c = {"id","content"}（content 已去首尾空白），sess */
    CC_MD_CMD_LAST = 209,
};
enum { CC_MD_FOR_BOTH = 1, CC_MD_LEAVE_GROUP = 2 };
#define CC_MD_CHUNK 100 /* 服务端一次最多 100 条 */

typedef struct {
    void *ctx;
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    /* 当前会话代次（未登录 0）与本人用户 ID */
    uint64_t (*session)(void *ctx, char *uid, size_t cap);
    struct cc_db *(*db)(void *ctx);        /* 每次网络调用之后重新取 */
    struct cc_tl *(*tl)(void *ctx);        /* 可能为 NULL（没打开过会话） */
    uint32_t (*features)(void *ctx);       /* 1u << CC_FEAT_* */
    int (*relay_only)(void *ctx);          /* 1 / 0 / -1 不知道 */
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    /* 失败事件（payload 同 CC_FAIL_*，extra 为附加的 "键":值 片段，可为 NULL） */
    void (*emit_fail)(void *ctx, cc_req req, const cc_api_result *r, const char *extra);
    void (*fail_local)(void *ctx, cc_req req, int fail, int code, const char *msg);
    /* 排内部命令（req 0） */
    bool (*enqueue)(void *ctx, int kind, const char *a, int code, uint64_t sess);
    /* 本机删除聊天成功：会话列表移除该会话（合成一条 chat_deleted 交给会话列表同步）。可为 NULL。 */
    void (*chat_removed)(void *ctx, uint64_t sess, const char *room, const char *deleted_at, bool for_both, bool left_group);
    /* 与 user_id 的私聊会话 ID（malloc），没有为 NULL。可为 NULL。 */
    char *(*room_of_friend)(void *ctx, const char *user_id);
    /* 本机编辑成功（T030）：会话列表末条预览跟着改（合成一条 message_update edited 交给会话列表同步）。可为 NULL。 */
    void (*edited)(void *ctx, uint64_t sess, const char *room, const char *message_id, const char *content,
                   const char *edited_at);
} cc_md_host;

cc_md *cc_md_new(const cc_md_host *h);
void cc_md_free(cc_md *md);

/* ---- 后台线程 ---- */
void cc_md_run(cc_md *md, int kind, cc_req req, const char *a, const char *c, int code, uint64_t sess,
               cc_net_cancel *cancel);
/* 会话列表整表同步后的可见起点（chat_sync.h cutoffs 钩子） */
void cc_md_cutoffs(cc_md *md, uint64_t sess, const char *const *rooms, const int64_t *cut_us, size_t n);
/* 退出、会话结束、换账号：丢掉缓存（peer-events、已应用的截断点） */
void cc_md_reset(cc_md *md);

/* ---- 任意线程 ---- */
/* 该 WS 事件是否归本模块（WS 线程据此排 CC_MD_CMD_WS）：message_update 只认删除类 */
bool cc_md_wants(int kind, const char *text, size_t len);
/* peer-events 缓存（规范化后的 JSON，见 chatly_core.h CC_EV_PEER_EVENTS）复制进 buf；没有返回 0，放不下 CC_ERR_TOO_BIG */
int cc_md_peer_get(cc_md *md, const char *room, char *buf, size_t cap);

/* ---- 纯函数（测试与 core.c 共用） ---- */
/* 把一条消息 JSON 标为已删除（见文件头），按 features 决定保留原文。deleted_by / deleted_at 可为 NULL。
 * *server_keeps（可为 NULL）：服务端是否还会把这一行返回给本人（决定本地缓存写回还是删除）。malloc，失败 NULL。 */
char *cc_md_mark_deleted(const char *json, int reason, const char *deleted_by, bool by_admin, const char *deleted_at,
                         uint32_t features, bool *server_keeps);
/* 引用块指向 ids 之一时改成已删除占位；不引用返回 NULL。 */
char *cc_md_mark_quote(const char *json, const char *const *ids, size_t n);
/* peer-events 服务端响应 → 规范化 JSON（events 带 at_ms，notice 同 iOS chatNoticeText 的取法）。payload 不合法返回 NULL。 */
char *cc_md_peer_normalize(const char *room, const void *payload_val);
/* 界面显示分类（chatly_core.h cc_msg_deleted_kind 的实现）。 */
int cc_md_deleted_kind(uint32_t features, const cc_message *m);

/* ---- 测试用 ---- */
size_t cc_md_test_cutoffs(cc_md *md); /* 已记下的截断点个数 */
