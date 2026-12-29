/* 表情回应、消息置顶与置顶列表、消息收藏、@所有人判定（022 T031）。核心内部使用；公开接口与事件见 chatly_core.h。
 *
 * 协议（服务端 api/src/handlers/message.rs、message_favorite.rs、websocket/protocol.rs，以源码为准）：
 *   回应：POST   /rooms/{room}/messages/{id}/reactions {"reaction_key"}；DELETE 同路径 ?reaction_key=…（只读 query）；
 *         GET 同路径。三者都回 {"success","message","summaries":[{"reaction_key","count","user_ids":[…],"has_self"}]}
 *         （count 降序、key 升序）。key 只有 👍 ❤️ 😂 🎉 😮 😢，其他 400/42201；一人可同时持多个 key，同 key 重复添加成功但
 *         不广播；删除不存在的 400/42201。非成员 403/40301，relay_only 400/42201，消息不存在 / 不属于房间 / 已删除 400/42201。
 *         历史消息 JSON 不带回应；WS reaction_update {room_id,message_id,reaction_key,user_id,action:add|remove} 是单人增量，
 *         发给房间全体（含本人其他连接）。
 *   置顶：POST / DELETE /rooms/{room}/messages/{id}/pin（无请求体）→ {"room_id","is_pinned","message"?,"pinned_at"?,"pinned_by"?}；
 *         群里普通成员须群设置 member_can_pin_messages，否则 403/40301；私聊、收藏夹任何成员可以；没有条数上限；
 *         重复置顶刷新 pinned_at / pinned_by；取消没置顶的幂等成功且不广播。GET /rooms/{room}/pinned-messages → [MessageInfo]
 *         （pinned_at 倒序；relay_only 回 []）。WS pin_update {room_id,message_id,is_pinned,pinned_at|null,pinned_by|null}。
 *         消息 JSON 自带 is_pinned / pinned_at / pinned_by。
 *   收藏：POST / DELETE /rooms/{room}/messages/{id}/favorite（无请求体）→ {"success":true}；POST 幂等；DELETE 没收藏的
 *         404/40401；非成员 403，消息不存在 404/40401，不属于房间 400/42201。GET /messages/favorites?limit(1..100，默认 50)
 *         &offset → {"items":[{messageId,roomId,senderId,content,messageType,messageCreatedAt,favoritedAt}],"total"}
 *         （camelCase，favorited_at 倒序）。没有 WS 事件，消息 JSON 也没有收藏标记。
 *   @所有人：发送 / 编辑时正文含 @ 记号（all|everyone|here|全体|全员|所有人|全体成员|全体人员，不分大小写；@ 前一个字符是
 *         ASCII 字母数字或 _ . + - 时不算）且房间是群，须群主或管理员，否则 403/40301“只有群主和管理员可以 @所有人”。
 *         私聊不限；没有放开给普通成员的群设置。
 *
 * 本地规则（对照 iOS ChatDetailController / MessageActionsController、Android CachedRemoteChatRepository）：
 *   - 回应缓存只在内存（每个账号最多 CC_MX_RX_MAX 条消息，超出淘汰最久未用的），以服务端 summaries 为准；切换按该 key
 *     的 has_self 决定 POST 还是 DELETE（不做乐观更新，成功后整体覆盖）；WS 增量只改已缓存的消息（user_id 是本人时
 *     设置 / 清除 has_self；已在 user_ids 里的 add 不再 +1，不在的 remove 不再 -1；减到 0 删掉），没缓存而消息在打开的
 *     时间线窗口里时排一次 GET（同一条合并）。时间线快照装配时把缓存并进消息的 reactions（cc_message.reactions）。
 *     删除回“反应不存在”（缓存过期）时失败并排一次 GET 校正。
 *   - 置顶：成功或 pin_update 时把窗口与本地缓存里这一行的 is_pinned / pinned_at / pinned_by 改掉；置顶列表按会话缓存
 *     （最多 CC_MX_PIN_ROOMS 个会话），本机成功时就地增删，pin_update 时对已缓存的会话重拉。
 *   - 收藏：已知收藏状态（列表与切换结果）按消息 ID 缓存在内存（最多 CC_MX_FAV_MAX 条）；DELETE 回 404/40401 视为已取消。
 *   - 失败只推 CC_EV_FAILED（payload 同 CC_FAIL_*，带 server_message），本地不动。退出、会话结束、换账号清空全部缓存。
 *
 * 线程：cc_mx_run / cc_mx_decorate 只在核心后台线程；*_get、cc_mx_wants 任意线程。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"

struct cc_db;
struct cc_tl;
typedef struct cc_mx cc_mx;

/* 命令号（core.c 的命令队列，号段 220–229） */
enum {
    CC_MX_CMD_REACT = 220,     /* 公开：a = room_id，c = {"id","key"}，sess */
    CC_MX_CMD_REACTIONS = 221, /* 公开或内部（req 0，WS 校正）：a = room_id，c = {"id"} */
    CC_MX_CMD_PIN = 222,       /* 公开：a = room_id，c = {"id","pin":bool} */
    CC_MX_CMD_PINS = 223,      /* 公开或内部（req 0）：a = room_id */
    CC_MX_CMD_FAV = 224,       /* 公开：a = room_id，c = {"id","on":bool} */
    CC_MX_CMD_FAVS = 225,      /* 公开：c = {"limit","offset"} */
    CC_MX_CMD_WS = 226,        /* 内部：a = 推送原文，code = CC_WSE_* */
    CC_MX_CMD_LAST = 229,
};
#define CC_MX_RX_MAX 2048
#define CC_MX_PIN_ROOMS 64
#define CC_MX_FAV_MAX 4096
#define CC_MX_FETCH_MAX 64 /* WS 触发、还没执行的回应 GET */

typedef struct {
    void *ctx;
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    uint64_t (*session)(void *ctx, char *uid, size_t cap);
    struct cc_db *(*db)(void *ctx);  /* 每次网络调用之后重新取 */
    struct cc_tl *(*tl)(void *ctx);  /* 可能为 NULL */
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    void (*emit_fail)(void *ctx, cc_req req, const cc_api_result *r, const char *extra);
    void (*fail_local)(void *ctx, cc_req req, int fail, int code, const char *msg);
    /* 排内部命令（req 0）；a、c 复制 */
    bool (*enqueue)(void *ctx, int kind, const char *a, const char *c, int code, uint64_t sess);
} cc_mx_host;

cc_mx *cc_mx_new(const cc_mx_host *h);
void cc_mx_free(cc_mx *mx);

/* ---- 后台线程 ---- */
void cc_mx_run(cc_mx *mx, int kind, cc_req req, const char *a, const char *c, int code, uint64_t sess,
               cc_net_cancel *cancel);
/* 时间线快照装配（cc_tl_ops.decorate）：该消息有缓存的回应时返回并入 reactions 的新 JSON（malloc），否则 NULL */
char *cc_mx_decorate(cc_mx *mx, const char *room, const char *id, const char *json);
/* 退出、会话结束、换账号 */
void cc_mx_reset(cc_mx *mx);

/* ---- 任意线程 ---- */
bool cc_mx_wants(int kind);
int cc_mx_reactions_get(cc_mx *mx, const char *room, const char *id, char *buf, size_t cap);
int cc_mx_pinned_get(cc_mx *mx, const char *room, char *buf, size_t cap);
int cc_mx_favorited(cc_mx *mx, const char *id);

/* ---- 纯函数 ---- */
bool cc_mx_reaction_key_ok(const char *key);
bool cc_mx_text_mentions_all(const char *text);
/* 置顶字段改写（is_pinned、pinned_at、pinned_by；at / by 为 NULL 时删掉该键）。malloc，失败或不是对象 NULL。 */
char *cc_mx_pin_patch(const char *json, bool pinned, const char *at, const char *by);
/* 消息 JSON 并入 reactions（rx 为 JSON 数组文本）。malloc，失败 NULL。 */
char *cc_mx_with_reactions(const char *json, const char *rx);

/* ---- 测试用 ---- */
size_t cc_mx_test_rx_count(cc_mx *mx);
size_t cc_mx_test_fetch_pending(cc_mx *mx);
