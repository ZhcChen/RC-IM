/* 已读与未读（022 T083）。核心内部使用。规则见 chatly_core.h “已读与未读”。
 *
 * 协议（服务端 api/src/handlers/message_read.rs，015 规格）：
 *   POST /rooms/{id}/messages/read_until {"message_id"} → {"success","message","count"}：读到这条为止（水位只前进），
 *        顺带清除“标为未读”；服务端随后向房间广播 message_read（带 read_until_at；读者本人的设备另带 unread_count）。
 *   GET  /rooms/{id}/messages/{mid}/reads?meta=1 → {"readers":[…],"restricted","restricted_reason","member_limit",
 *        "expire_seconds"}；只有发送者能看（否则 restricted、not_sender），群 ≥ 100 人或消息超过 7 天受限；
 *        不认识 meta 的旧服务端回数组。
 *   WS message_read {"room_id","message_id","reader_id","read_at"[,"read_until_at"][,"unread_count"]}。
 *
 * 上报（对照 desktop-macos ConversationModel.evaluateReadReport / ReadReportPolicy 与 015 FR-021）：
 *   - 界面在条件变化时调用 cc_rs_update：窗口激活（前台）、会话区可见两项同时成立才算可读（015 FR-021 视口已读：
 *     不要求停在底部，滚动中按视口逐步推进，替代 Swift 的“距底 ≤ 120 点”）；可读时从时间线快照里取“视口内最新一条及之前”
 *     最新的一条他人、已确认、未删除的消息作为目标。贴着最新的窗口可不给视口 ID（取窗口最新一条）；定位窗口
 *     （viewing_context 或快照 has_more_after）必须给视口 ID（015 US5：从第一条未读的定位窗口往下看也逐步推进）。
 *   - 只有一个“当前会话”：换了会话（或传 NULL 离开）时换新的激活代次，旧会话还没发出的上报与失败重试一并丢弃；
 *     已经在执行的旧请求经 host.cancel_stale 取消（不占住串行后台线程；若已到服务端，结果由服务端推回的本人
 *     message_read 带回会话列表）；同一会话里水位只前进（不报不比已确认、在途、待发更新的）。
 *   - 一次激活里第一次上报时，会话列表显示该会话没有未读、没被标未读、服务端水位已不早于目标，就不发请求。
 *   - 节流：两次发出之间至少间隔 interval（默认 300 ms，同一时刻只有一条在途）；间隔内的变化合并为最新目标。
 *   - 失败：离线、超时、5xx、429/408、TLS 等网络层失败、解码失败、执行中被取消按 1/2/5/10 s 退避重试（实时连接
 *     重新就绪时立即重试；已被本人回执覆盖的目标不再放回）；401/403/404/426 与其他 4xx 不重试。relay_only 不上报。
 *   - 成功：会话列表就地清掉“标为未读”，目标不早于末条时未读清零（cc_cs_read_applied）；精确未读以服务端
 *     message_read 推送（chat_sync）为准。
 *
 * 水位：
 *   - 本人 message_read（其他设备或本机）：当前会话的已确认水位随之前进，不再上报不比它新的目标。未读数由 chat_sync 处理。
 *   - 他人 message_read：按 (会话, 读者) 记录对方水位（read_until_at，缺省时按时间线快照里该消息的时间），只前进；
 *     前进时推 CC_EV_READ_PEER。私聊“对方读到哪”取最大值，群聊“N 人已读”数水位不早于某条消息的读者。
 *
 * 线程：cc_rs_update / 查询任意界面线程；cc_rs_ws_* 在 WS 会话线程（不做 IO）；cc_rs_run / cc_rs_reset 在核心后台线程。
 * 自己的定时线程只负责到点把上报排进后台线程（host.enqueue），不做网络请求。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"
#include "snapshot.h"

typedef struct cc_rs cc_rs;

/* 命令号（core.c 的命令队列，号段 170–179） */
enum {
    CC_RS_CMD_REPORT = 170,  /* 内部（req 0）：a = room_id，b = 消息 ID，c = "<发出序号>:<sort_us>"，code = 激活代次，
                              * sess = 会话代次 */
    CC_RS_CMD_DETAILS = 171, /* 公开：a = room_id，b = 消息 ID，sess = 提交时的会话代次（执行时不符以 CANCELLED 结束） */
    CC_RS_CMD_LAST = 179,
};

typedef struct {
    void *ctx;
    /* 带令牌的请求：未登录或期间会话变化时返回 -1 且 r->fail = UNAUTHORIZED / CANCELLED。r 一律要释放。 */
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    /* 当前会话代次（未登录 0）与本人用户 ID（uid 可为 NULL） */
    uint64_t (*session)(void *ctx, char *uid, size_t cap);
    cc_snap_hub *(*hub)(void *ctx); /* 可能为 NULL */
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    void (*emit_fail)(void *ctx, cc_req req, const cc_api_result *r);
    /* 排一条内部上报命令（kind CC_RS_CMD_REPORT，字段见上）；返回 false 表示内存不足 */
    bool (*enqueue)(void *ctx, const char *room, const char *msg_id, const char *c, int code, uint64_t sess);
    /* 消息运行模式：1 relay_only，0 persist，-1 不知道 */
    int (*relay_only)(void *ctx);
    /* 上报成功（后台线程）：会话列表就地更新 */
    void (*applied)(void *ctx, uint64_t sess, const char *room, const char *msg_id, int64_t sort_us);
    /* 换了激活代次（界面线程，不持 rs 锁）：正在执行、code 不是 keep_epoch 的上报命令立即取消，
     * 不让旧会话的请求占住串行的后台线程。可为 NULL */
    void (*cancel_stale)(void *ctx, uint32_t keep_epoch);
} cc_rs_host;

cc_rs *cc_rs_new(const cc_rs_host *host);
/* 停定时线程并释放：须在 WS 线程结束之后、命令队列释放之前 */
void cc_rs_free(cc_rs *rs);

/* ---- 界面线程 ---- */
/* room 为 NULL 或空串：离开会话。返回 0；room_id 不合法 CC_ERR_INVALID；未登录 CC_ERR_CLOSED。 */
int cc_rs_update(cc_rs *rs, const char *room, const cc_read_cond *cond);
int64_t cc_rs_peer_until(cc_rs *rs, const char *room, const char *reader);
/* 024：room 是当前会话且最近一次 cc_rs_update 说可读（窗口前台、会话区可见）。任意线程，不做 IO。 */
bool cc_rs_reading(cc_rs *rs, const char *room);
int cc_rs_peer_count(cc_rs *rs, const char *room, int64_t sort_us);

/* ---- WS 会话线程 ---- */
void cc_rs_ws_read(cc_rs *rs, const char *text, size_t len);
/* 实时连接就绪（含重连）：退避中的上报立即重试 */
void cc_rs_ws_ready(cc_rs *rs);

/* ---- 后台线程 ---- */
void cc_rs_run(cc_rs *rs, int kind, cc_req req, const char *a, const char *b, const char *c, int code, uint64_t sess,
               cc_net_cancel *cancel);
/* 退出、会话结束、换账号：丢掉全部状态（之后到的结果作废） */
void cc_rs_reset(cc_rs *rs);

/* ---- 测试用 ---- */
/* 节流间隔与退避表（毫秒；0 = 不改；backoff 为 NULL 不改）。进程内全局，单线程测试里设置。 */
void cc_rs_test_timing(uint32_t interval_ms, const uint32_t *backoff4);
void cc_rs_test_reset_timing(void);
#define CC_RS_TEST_ID 260
typedef struct {
    char room[CC_RS_TEST_ID];
    char acked[CC_RS_TEST_ID], pending[CC_RS_TEST_ID], sending[CC_RS_TEST_ID];
    int fails;
    bool retry_wait;
    uint64_t reports; /* 发出的请求数 */
    uint32_t epoch;   /* 激活代次 */
    uint64_t sess;    /* 状态所属的会话代次 */
} cc_rs_test_state;
void cc_rs_test_state_get(cc_rs *rs, cc_rs_test_state *out);
