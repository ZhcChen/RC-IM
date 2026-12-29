/* 会话列表同步（022 T080）。核心内部使用。
 *
 * 协议（服务端 api/src，详见 docs/reviews/2026-12-07-desktop-cui-t080.md）：
 *   GET  /chats                     [ChatSummary]，裸数组；只含未归档（归档后又来了新消息的会重新出现）
 *   GET  /chats/archived            [ChatSummary]；404 且没有业务码按“服务端不支持”（空）
 *   GET  /settings/general          {app_name, message_runtime{server_storage_mode, content_audit_mode}, …}
 *   GET  /chat-folders[?since=]     {"folders":[…],"server_time","max_folders"}；带 since 时含软删除（deleted_at）；
 *                                   下次以 server_time 作 since；404 按“服务端不支持分组”
 *   POST/DELETE /rooms/{id}/pin     → {"is_pinned","pinned_at"}
 *   POST /rooms/{id}/notification-settings {"notification_settings":0|1|2[,"mute_duration_seconds"]}
 *                                   → {"notification_settings","muted_until"}
 *   DELETE /chats/{id}（归档）、POST /chats/{id}/restore
 *   PUT/DELETE /rooms/{id}/marked-unread → {"room_id","marked_unread","marked_unread_at"}
 *   POST /rooms/read-all            → {"success","rooms_read","marked_unread_cleared"}
 *   POST /chat-folders、PATCH/DELETE /chat-folders/{id}（返回分组对象）、PUT /chat-folders/order {"folder_ids"}
 *                                   → {"folders":[全部]}
 * 置顶、通知、归档服务端不推事件（其他设备靠重拉）；房间类 WS 事件要先 join（ws_session cc_wss_set_rooms）。
 *
 * 模型：内存里一份“服务端基线”（会话行 JSON 原文，按事件就地修补）+ 未完成操作的乐观覆盖层。快照 = 基线叠加覆盖层，
 * 按 置顶 → 最近活动（last_message.created_at）倒序 → 服务端顺序 排序（同 Flutter sortChatsForList / iOS），
 * 未归档在前、已归档（CC_CHAT_ROW_ARCHIVED）在后。基线写入账号本地数据（db 会话表、chatlist.dat）；已归档列表只在内存。
 * 操作成功：用服务端响应修补基线、去掉该操作的覆盖层；失败：去掉覆盖层（回滚到基线或更新的操作），网络类失败另排一次重拉。
 * 同一会话同一属性有更新的操作在排队时，旧的直接作废（不发请求，事件 payload "superseded":true）。
 *
 * 线程：
 *   - 公开操作在界面线程先登记覆盖层（立即重发快照），再把请求排进核心后台线程（cc_cs_host.submit）；
 *   - cc_cs_run 在核心后台线程执行：同步、操作、WS 事件，全部串行（与登录、退出、会话结束不交错）；
 *   - 快照由本模块自己的发布线程装配（读内存模型，不做 IO，草稿经 host.draft_get），条件发布防止旧数据覆盖新数据；
 *   - cc_cs_reset 在后台线程调用（退出、会话结束、换账号），须在撤下快照（cc_snap_hub_reset）之前。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"
#include "snapshot.h"

struct cc_db;
typedef struct cc_cs cc_cs;

/* 内部命令的子类型（cmd.code） */
enum {
    CC_CS_CMD_SYNC = 1,  /* a = NULL；b = 同步内容位（十进制） */
    CC_CS_CMD_OP = 2,    /* a = 会话或分组 ID（可为 NULL）；b = 操作序号（十进制）；c = 参数 JSON */
    CC_CS_CMD_EVENT = 3, /* a = WS 事件原文 */
};

/* 同步内容位 */
enum {
    CC_CS_SYNC_CHATS = 1u << 0,
    CC_CS_SYNC_ARCHIVED = 1u << 1,
    CC_CS_SYNC_SETTINGS = 1u << 2,
    CC_CS_SYNC_FOLDERS = 1u << 3,      /* 有游标时增量 */
    CC_CS_SYNC_FOLDERS_FULL = 1u << 4, /* 忽略游标全量 */
    CC_CS_SYNC_ALL = 0x0f,
};

/* 操作类型 */
enum {
    CC_CS_OP_PIN = 1,
    CC_CS_OP_NOTIFY = 2,
    CC_CS_OP_ARCHIVE = 3,
    CC_CS_OP_UNREAD = 4,
    CC_CS_OP_READ_ALL = 5,
    CC_CS_OP_FOLDER_CREATE = 6,
    CC_CS_OP_FOLDER_UPDATE = 7,
    CC_CS_OP_FOLDER_DELETE = 8,
    CC_CS_OP_FOLDER_ORDER = 9,
    CC_CS_OP_READ = 10, /* T083 会话列表“标为已读”：POST read_until 末条（arg = 消息 ID）；乐观清零未读与标记 */
};

/* 宿主（core.c）提供的能力。除 submit / draft_get / wake 外只在核心后台线程调用。 */
typedef struct {
    void *ctx;
    /* 带令牌的请求（cc_auth_call）；返回同 cc_api_call */
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    /* 当前会话代次（未登录为 0）与本人用户 ID（写入 uid，cap 字节） */
    uint64_t (*session)(void *ctx, char *uid, size_t cap);
    /* 当前账号本地数据（只在后台线程、每次网络调用之后重新取；可能为 NULL） */
    struct cc_db *(*db)(void *ctx);
    cc_snap_hub *(*hub)(void *ctx);
    /* 推事件（所有权转交）；失败事件按 api 结果推（附加 extra 键值 JSON 片段，可为 NULL，如 "\"op\":\"pin\""） */
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    void (*emit_fail)(void *ctx, cc_req req, const cc_api_result *r, const char *extra);
    /* 排一条内部命令（req 0）；返回 false 表示内存不足 */
    bool (*enqueue)(void *ctx, int sub, const char *a, const char *b, const char *c, uint64_t sess);
    /* 公开命令（返回 req，0 表示失败），任意界面线程调用 */
    cc_req (*submit)(void *ctx, int sub, const char *a, const char *b, const char *c);
    /* WS 订阅的房间集合 */
    void (*set_rooms)(void *ctx, const char *const *ids, size_t n);
    /* 草稿（内存镜像；任意线程）：malloc 副本或 NULL */
    char *(*draft_get)(void *ctx, const char *room_id);
    /* T084 离线对账：会话整表同步成功后（后台线程），给出每个有可见起点的会话（含已归档）及其截断点
     * max(history_cleared_at, chat_deleted_at)（微秒）。可为 NULL。 */
    void (*cutoffs)(void *ctx, uint64_t sess, const char *const *rooms, const int64_t *cut_us, size_t n);
    /* T030：行的本机发送状态（发布线程调用）：晚于 lm_us 的待发行中最新一条的 CC_DELIVERY_*，没有 -1；有时 *pending_json
     * 给出那一条本地行的 malloc 副本（内存不足为 NULL，调用方 free）。可为 NULL。 */
    int (*last_delivery)(void *ctx, const char *room_id, int64_t lm_us, char **pending_json);
    /* 本人末条（lm_id，created_at 微秒 lm_us）是否已被他人读到（发布线程调用，不得做 IO）：对方水位不早于 lm_us，
     * 或 db 内存镜像里这条 status 为 "read"（cc_db_msg_read_known）。可为 NULL（一律按未读）。 */
    bool (*peer_read)(void *ctx, const char *room_id, const char *lm_id, int64_t lm_us);
    /* 022 T050：收到他人的新消息（WS 推送，非重复、非系统、会话列表里已有；后台线程、cs 锁外）：event_json 为事件原文。
     * 可为 NULL（不处理）。用来触发附件自动下载。 */
    void (*on_new_message)(void *ctx, bool is_group, const char *event_json, uint64_t sess);
    /* D14：该会话是否有人在输入（发布线程调用，不得做 IO）。可为 NULL（一律没有） */
    bool (*typing)(void *ctx, const char *room_id);
    /* 024：该会话是否正在被读（当前会话且窗口前台、会话区可见；任意线程，不得做 IO）。可为 NULL（一律没有）。
     * 正在读的会话里来的 @ 不计入 @ 计数。 */
    bool (*reading)(void *ctx, const char *room_id);
} cc_cs_host;

cc_cs *cc_cs_new(const cc_cs_host *host);
/* 停止发布线程（它用 hub：须在 hub 释放之前）；可重复调用 */
void cc_cs_shutdown(cc_cs *cs);
/* 停止（若还没停）并释放：须在不会再有 WS 回调之后 */
void cc_cs_free(cc_cs *cs);
/* 排队中的操作命令被 cc_cancel 移出：撤掉它的覆盖层（b 为命令的 b 字段） */
void cc_cs_op_cancelled(cc_cs *cs, const char *b);

/* ---- 后台线程 ---- */
/* 执行一条内部或公开命令；cancel 可为 NULL */
void cc_cs_run(cc_cs *cs, int sub, cc_req req, const char *a, const char *b, const char *c, uint64_t sess,
               cc_net_cancel *cancel);
/* 登录成功（db 已打开）：缓存先显，再排一次全部同步 */
void cc_cs_on_login(cc_cs *cs, uint64_t sess);
/* 退出、会话结束、换账号：丢掉模型与未完成操作（之后到的结果作废）；须在 cc_snap_hub_reset 之前 */
void cc_cs_reset(cc_cs *cs);
/* 会话列表的 cc_chat_list_load_cached：模型属于当前会话时直接按模型（缓存 + 已同步的结果 + 覆盖层）重新发布，
 * 否则先从本地缓存加载。同步装配发布（后台线程）。返回 0 或 CC_ERR_CLOSED（sess 不是当前会话）；
 * *count 为发布的行数，*gen 为新代号（作废为 0）；都可为 NULL。 */
int cc_cs_load_cached(cc_cs *cs, uint64_t sess, size_t *count, uint64_t *gen);

/* ---- WS 线程（只排队，不阻塞） ---- */
/* 会话列表相关的事件：排进后台线程。返回 true 表示已接收。 */
bool cc_cs_ws_event(cc_cs *cs, int kind, const char *text, size_t len, uint64_t sess);
void cc_cs_ws_ready(cc_cs *cs, bool reconnect, uint64_t sess);
/* 一批 join 生效：再同步一次会话列表（只拉会话，分组变化不走房间推送）。与排着的同步合并；正在执行的那次之后
 * 至多再排一次（request_sync 的单一“完成后再同步”标志） */
void cc_cs_joined(cc_cs *cs, uint64_t sess);
/* 实时连接离开就绪（断线、等待重连）：快照标 STALE，直到下一次整表同步成功 */
void cc_cs_ws_down(cc_cs *cs);

/* ---- 界面线程：乐观操作（登记覆盖层并提交，返回 req；参数不合法返回 0） ---- */
cc_req cc_cs_op(cc_cs *cs, int op, const char *id, int value, const char *arg_json);
/* 通用设置原文（GET /settings/general）复制进 buf；没有返回 0（buf 为空串），放不下 CC_ERR_TOO_BIG */
int cc_cs_settings(cc_cs *cs, char *buf, size_t cap);
/* 通用设置里的消息运行模式（message_runtime.server_storage_mode）：1 relay_only，0 persist，-1 不知道（还没拉到或不认识）。任意线程。 */
int cc_cs_relay_only(cc_cs *cs);
/* 通用设置里的内容审计模式（message_runtime.content_audit_mode）：1 e2ee，0 plaintext，-1 不知道。任意线程（T030 编辑判定）。 */
int cc_cs_e2ee(cc_cs *cs);
/* 列表以外的数据变了（草稿，T030）：登记一次变化，发布线程按当前模型重新装配发布。模型还没加载时什么都不做。任意线程。 */
/* 会话列表里该会话末条（last_message.created_at）的服务端时间（微秒）；不知道为 0。任意线程。 */
int64_t cc_cs_room_lm(cc_cs *cs, const char *room);
void cc_cs_changed(cc_cs *cs);

/* ---- T083 已读 ---- */
/* 会话列表“标为已读”：有未读且有末条时 CC_CS_OP_READ（读到末条），否则取消“标为未读”。按当前基线叠加覆盖层判断。
 * 会话不在列表或参数不合法返回 0。界面线程。 */
cc_req cc_cs_mark_read(cc_cs *cs, const char *room);
/* 会话页的已读上报成功（后台线程）：清“标为未读”，读到末条（或更新）时未读清零并记下 last_read_message_id。
 * sess 不是当前会话时什么都不做。 */
void cc_cs_read_applied(cc_cs *cs, uint64_t sess, const char *room, const char *msg_id, int64_t sort_us);

/* ---- 测试用 ---- */
/* 等发布线程把已登记的变化发布完（最多 ms 毫秒）；返回 true 表示已空闲 */
bool cc_cs_test_idle(cc_cs *cs, int ms);
/* 未完成的覆盖层个数 */
size_t cc_cs_test_ops(cc_cs *cs);
/* 发布线程装配出的快照次数 */
uint64_t cc_cs_test_publishes(cc_cs *cs);
