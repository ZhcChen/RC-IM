/* 发送管线（022 T082）：文字 / 图文 parts、引用、link_preview_token、转发；发送中 / 失败 / 不确定三态；重发与丢弃；
 * 回执去重。核心内部使用；公开接口见 chatly_core.h 的 cc_send_*。
 *
 * 协议（以 api/src/handlers/message.rs 为准）：
 *   - POST /rooms/{room}/messages，体 {content | parts, quoted_message_id?, idempotency_key}；只有文字且没有链接预览时用 content，
 *     否则 parts = [text（带 link_preview_token）, 附件…]（服务端把 content 当作第一个 text 部件，与 iOS 一致）。
 *   - POST /rooms/{room}/messages/forward，体 {original_message_id, idempotency_key}。
 *   - 两者都回 {"message": MessageInfo}。同一房间同一发送者带同一键重试时服务端返回首次落库的那条（不重复落库、广播、推送）；
 *     幂等重放先于限流、但在成员 / 拉黑 / 禁言检查之后。relay_only 运行模式下服务端不认幂等键，转发直接拒绝。
 *
 * 身份：本地待发行 ID 为 "local-" + 小写 UUID，UUID 本身就是 idempotency_key（同一条的首发、自动重试、手动重发、重启后重发
 * 都用同一个键，与 iOS MessageSendIdempotency 一致）。
 *
 * 三态（CC_DELIVERY_*）：
 *   - SENDING：已交给发送线程（排队或请求进行中）。
 *   - FAILED：确定没落库——这条从未不确定过，且每一次尝试都得到服务端的明确拒绝（4xx 等），或请求还没发出就被取消。
 *   - UNCERTAIN：不知道落没落库——任何一次尝试遇到超时、连接失败 / 中断、取消（已发出）、408/500/502/503/504、2xx 但回执
 *     解析不了（或不是本房间）。一旦不确定，之后的重发 / 对账即使被拒（服务端的成员、拉黑、禁言检查在幂等重放之前）也仍是
 *     UNCERTAIN；状态事件带最近一次失败原因。
 * 自动重试只在“幂等可用”时做（已知消息运行模式为 persist：cc_cs_relay_only == 0），同一个键，最多 3 次（含首次），间隔 0.5 s、1 s；
 * 可重试的是网络层失败、超时、408/429/502/503/504（与 iOS MessageSendRetryPolicy 一致，500 不自动重试）。幂等不可用
 * （relay_only 或还不知道运行模式）时绝不自动重提。
 * 401 只在令牌被拒（cc_api_token_rejected，令牌已刷新）时免计数再试一次；其他 401 是明确拒绝。
 * 重发（cc_send_retry）、丢弃（cc_send_discard）对 FAILED / UNCERTAIN；正由就绪对账重发的 SENDING 条目也可以（取消对账作业，
 * 用户的操作优先）；用户自己发起、还在发送中的以 CC_ERR_BUSY 失败。
 *
 * 对账：只靠同键重放。WS 每次就绪（含重连）时，幂等可用则把 24 小时内、首发时就是 persist 的 UNCERTAIN 各自动重发一次，
 * 服务端回首次那条即确认；首发时服务端不认键（relay_only / 模式未知）的不自动重提。就绪时模式未知的，模式变为已知后
 * （核心在通用设置变化时排 CC_SEND_CMD_MODE）补一次。幂等不可用时不动，交给用户。不按内容匹配实时广播：广播不带幂等键与来源设备，同内容可能来自本人的其他设备
 * （WS_SKIP_SENDER_DEVICE_ECHO 打开后本机也收不到自己的广播），按内容认领不可靠。回执与广播先后任意都只留一条：回执用
 * cc_db_msg_confirm + cc_tl_hook_confirm 把本地行换成服务端行，时间线按消息 ID 去重。
 *
 * 线程：请求在本模块自己的发送线程上执行，不占核心后台线程（退出、翻页、已读等不被发送阻塞）。作业按“列”（房间，
 * 是否对账）调度：同一列同一时刻只发一条、按提交顺序（同一会话内用户发的消息有序）；不同列互不等待。线程按需启动——有可发
 * 的作业而没有空闲线程时起一个，最多 16 个，空闲 30 s 退出——所以 16 个以内的房间同时挂住也互不阻塞；16 个线程都在发时，
 * 新列排队等任一线程发完（单条最长约 46 s）。用户发的优先于对账的，对账同时最多发 1 条。
 * 发送线程只发请求、只读写自己的任务副本；条目、db、时间线、事件都在核心后台线程上改：发完调 ops.wake，核心排 CC_SEND_CMD_DONE，
 * 由 cc_send_run 落地。reset（退出、会话结束、换账号）与 cc_send_stop（核心销毁）立即取消排队与在途的发送。
 *
 * 落盘：待发行经 cc_db_msg_put_pending 写本地数据（relay_only / 加密时 db 不写，只在内存），JSON 里带私有字段 "_send"
 * （{"v":1,"kind":"message"|"forward","idem":首发时是否 persist,"body":{…}}，不含幂等键）以便重发与重启后恢复。登录打开账号数据后从待发索引恢复：
 * 上次停在 SENDING 的（进程在请求中途退出）改为 UNCERTAIN 并写回。
 *
 * 会话：每条命令带提交时的会话代次；执行时代次不符（已退出或换了账号）以 CC_FAIL_CANCELLED 结束，不碰本地数据。
 * 发送期间模块被 reset（代次 + 1）：结果丢弃，不写 db、不改时间线、不推状态事件——旧账号的待发行在 db 里停在 SENDING，
 * 下次该账号登录时恢复为 UNCERTAIN。会话失效但模块还没 reset：请求已发出的记 UNCERTAIN，没发出的退回原状态（新消息记
 * UNCERTAIN，与 db 里 SENDING 的恢复结果一致），都不记 FAILED。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"

struct cc_db;
struct cc_tl;

/* 内部命令号（core.c 的命令队列，号段 160–169） */
enum {
    CC_SEND_CMD_MESSAGE = 160,   /* a = room_id，b = local_id，c = 输入 JSON（见 send.c build_message） */
    CC_SEND_CMD_FORWARD = 161,   /* a = 目标 room_id，b = local_id，c = {"message_id","room_id"?} */
    CC_SEND_CMD_RETRY = 162,     /* a = room_id，b = local_id */
    CC_SEND_CMD_DISCARD = 163,   /* a = room_id，b = local_id */
    CC_SEND_CMD_RECONCILE = 164, /* 内部（req 0）：WS 就绪后的对账 */
    CC_SEND_CMD_DONE = 165,      /* 内部（req 0）：落地发送线程发完的结果 */
    CC_SEND_CMD_MODE = 166,      /* 内部（req 0）：通用设置变了（运行模式可能由未知变为已知），补做跳过的就绪对账 */
    CC_SEND_CMD_HANDOFF = 167,   /* 附件上传完交给发送（attach.c，直接调 cc_send_run）：同 MESSAGE，但运行模式不允许时
                                  * 建 FAILED 待发行（可重发）而不是拒绝——上传记录已交出，拒绝会连附件带气泡一起丢 */
};
#define CC_SEND_CMD_FIRST 160
#define CC_SEND_CMD_LAST 169

typedef struct cc_send cc_send;

typedef struct {
    void *ctx;
    /* 带令牌的请求（同 timeline 的 call：期间会话变化返回 -1 且 fail = CANCELLED）。res 一律要释放。发送线程调用。 */
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *res);
    /* 当前会话代次与用户（未登录返回 false）。任意线程。 */
    bool (*session)(void *ctx, uint64_t *sess, cc_session_info *me);
    struct cc_db *(*db)(void *ctx);
    struct cc_tl *(*tl)(void *ctx); /* 可为 NULL（没打开过会话） */
    /* 消息运行模式是否 relay_only：1 是，0 不是（persist，幂等可用），-1 不知道。核心在加密运行模式（e2ee）下也回 1
     * （不自动重提明文），加密与否不知道时回 -1。后台线程调用。 */
    int (*relay_only)(void *ctx);
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    void (*fail)(void *ctx, cc_req req, const cc_api_result *r);
    void (*fail_local)(void *ctx, cc_req req, int fail, int code, const char *msg);
    /* 自动重试之间的等待：被取消或核心退出返回 false。发送线程调用。 */
    bool (*nap)(void *ctx, cc_net_cancel *cancel, int ms);
    /* 发送线程发完一条：请核心排一条 CC_SEND_CMD_DONE。发送线程调用。 */
    void (*wake)(void *ctx);
    /* 会话末条的服务端时间（微秒，不知道为 0）；可为 NULL。新待发行的时间至少比它晚 1 µs：本机时钟落后于服务端时，
     * 待发行仍排在末条之后（时间线位置与会话列表 last_delivery 的比较都按它）。后台线程调用。 */
    int64_t (*room_lm)(void *ctx, const char *room);
    /* 运行模式能否发（CC_SEND_OK / CC_SEND_DENY_*，同 cc_send_check；FR-027）。可为 NULL（不核对）。任意线程。
     * 新发、重发在后台线程执行前再核对一次；发送线程每次尝试（含自动重试）前也核对：不允许时不再发出，这次以最近一次
     * 结果收尾（一次都没发出的按没发出：FAILED，fail unknown，原因说明在 message）。 */
    int (*send_mode)(void *ctx);
} cc_send_ops;

/* 创建（含启动发送线程）。失败返回 NULL。 */
cc_send *cc_send_new(const cc_send_ops *ops);
/* 停发送线程（取消排队与在途的发送并等它结束）；核心销毁时在后台线程结束后、auth / net 释放前调用。可重复调用。 */
void cc_send_stop(cc_send *s);
void cc_send_free(cc_send *s); /* 后台线程已结束后调用（内部先 stop） */

/* ---- 任意线程 ---- */
/* 生成本地 ID（"local-" + 小写 UUID v4），out 至少 CC_SEND_LOCAL_ID_LEN 字节。失败返回 false。 */
bool cc_send_new_local_id(char *out, size_t cap);
/* 是否是合法的本地 ID（"local-" + 小写 UUID，非全零）。 */
bool cc_send_local_id_ok(const char *local_id);
/* 取消请求号为 req 的发送（排队或在途）。找到返回 true。没发出的以 FAILED 结束（曾不确定的仍 UNCERTAIN），已发出的
 * 为 UNCERTAIN。 */
bool cc_send_cancel(cc_send *s, cc_req req);

/* 公开接口的输入校验与组装（界面线程）：成功返回 malloc 的输入 JSON（交给 CC_SEND_CMD_MESSAGE 的 c），参数不合法返回 NULL。 */
char *cc_send_input_json(const cc_send_in *in);
/* 译前原文（已去首尾空白、合法 UTF-8）超过 CC_SEND_ORIGINAL_MAX 个字符 */
bool cc_original_too_long(const char *s, size_t n);

/* ---- 后台线程 ---- */
/* 执行一条 CC_SEND_CMD_*；sess 为提交时的会话代次（内部命令为 0：按当前会话）。 */
void cc_send_run(cc_send *s, int kind, cc_req req, const char *a, const char *b, const char *c, uint64_t sess,
                 cc_net_cancel *cancel);
/* 打开账号数据之后：从待发索引恢复（SENDING → UNCERTAIN 并写回）。 */
void cc_send_on_login(cc_send *s);
/* 会话列表行的本机发送状态（T030 可选项，任意线程）：room 里晚于 after_us（末条服务端消息时间，微秒）的待发行中最新一条的
 * CC_DELIVERY_*；没有返回 -1。json 非 NULL 时同时给出这一条本地行的 malloc 副本（没有或内存不足为 NULL，调用方 free）。 */
int cc_send_room_latest(cc_send *s, const char *room, int64_t after_us, char **json);
/* 退出登录、会话结束、换账号：丢掉内存里的全部待发行（db 里的留给该账号下次登录），代次 + 1，取消排队与在途的发送。 */
void cc_send_reset(cc_send *s);
/* 时间线装配时取内存里的待发行（cc_tl_ops.pending）。后台线程。 */
void cc_send_each_pending(cc_send *s, const char *room,
                          void (*fn)(void *u, const char *local_id, int delivery, int64_t sort_us, const char *json),
                          void *u);

/* ---- 测试用 ---- */
/* 单次请求超时（默认 15000 ms）、自动重试间隔基数（默认 500 ms）、幂等可用时的最多尝试次数（默认 3）；0 = 不改。进程内全局，
 * 只在没有发送进行时设置。 */
void cc_send_test_limits(int timeout_ms, int backoff_ms, int max_attempts);
void cc_send_test_reset_limits(void);
/* 发送线程空闲多久退出（默认 30000 ms；0 = 恢复默认）。进程内全局。 */
void cc_send_test_idle_ms(int ms);
/* 空闲发送线程被唤醒后先停 ms 再取作业（0 = 关）。任意线程。 */
void cc_send_test_wake_delay(cc_send *s, int ms);
/* 在跑的发送线程数。任意线程。 */
int cc_send_test_threads(cc_send *s);
/* 内存里的待发行条数与某一条的状态（-1 = 没有）。任意线程。 */
size_t cc_send_test_count(cc_send *s);
int cc_send_test_state(cc_send *s, const char *local_id);
/* 就绪对账（run_reconcile）执行过的次数：测试据此确认对账已跑完再断言。任意线程。 */
int cc_send_test_reconciles(cc_send *s);
