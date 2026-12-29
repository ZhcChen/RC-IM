/* 兑换码（023 T006）。核心内部使用；公开接口与事件见 chatly_core.h “兑换码与我的订阅”。
 *
 * 协议（specs/023-redeem-codes/plan.md“接口合同”，服务端实现前固定）：
 *   POST /api/redeem-codes/redeem {"code":"<规范化码>"}（另带 X-Client-Platform / X-Client-Version，cc_api 统一附带）
 *   → 200 data {"reward_type","plan":{"code","name"},"duration_days":n|null,"expires_at":…|null,"permanent","extended"}；
 *   失败信封 code：40430 / 40930（带 starts_at）/ 40931 / 40932 / 40933 / 41031 / 41032 / 41033 / 42901（Retry-After 头）/ 42201。
 *   服务端还没有该接口时为没有业务码的 404 / 405（同 Android RedeemError.ServiceMissing）。
 *
 * 模块本身无状态：命令在核心后台线程执行（cc_rdm_run），请求、会话、事件与成功后的权益重拉都经 host 回调，
 * 便于用假 host 直测“请求期间会话变化”。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"
#include "net.h"

/* 命令号（core.c 的命令队列，号段 190–194） */
enum {
    CC_RDM_CMD_REDEEM = 190, /* 公开：a = 用户输入的原文（执行时规范化），sess = 提交时的会话代次 */
    CC_RDM_CMD_LAST = 194,
};

#define CC_RDM_PATH "/api/redeem-codes/redeem"

typedef struct {
    void *ctx;
    /* 带令牌的请求：未登录或期间会话变化时返回 -1 且 r->fail = UNAUTHORIZED / CANCELLED。r 一律要释放。 */
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    /* 当前会话代次（未登录 0） */
    uint64_t (*session)(void *ctx);
    void (*emit)(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload);
    /* 兑换已在服务端生效（2xx）：按会话 sess 排队重拉权益（会话已变时由权益模块丢弃） */
    void (*refresh)(void *ctx, uint64_t sess);
    /* 426 / 42601：进入强制更新。可为 NULL */
    void (*upgrade_required)(void *ctx);
} cc_rdm_host;

/* 后台线程：执行一次兑换并推 CC_EV_REDEEM_RESULT。raw 为用户输入原文（可为 NULL：按格式不合法）。 */
void cc_rdm_run(const cc_rdm_host *h, cc_req req, const char *raw, uint64_t sess, cc_net_cancel *cancel);
/* 排队中被 cc_cancel：推 reason cancelled 的 CC_EV_REDEEM_RESULT（任意线程） */
void cc_rdm_emit_cancelled(const cc_rdm_host *h, cc_req req);

/* ---- 以下导出供测试 ---- */

/* 失败结果 → CC_REDEEM_*（r->fail 不是 NONE 时有意义）。 */
int cc_rdm_classify(const cc_api_result *r);
/* CC_REDEEM_* 的名称（"not_found" 等）；越界 "unknown"。 */
const char *cc_rdm_reason_name(int reason);
/* 40930 错误体里的 starts_at（顶层、details 对象、data 对象，或 details 本身就是时间串）；没有返回 NULL。
 * 返回值指向 doc 内部，*ms 为 Unix 毫秒。 */
const char *cc_rdm_starts_at(const cj_doc *doc, int64_t *ms);
/* 测试用：请求超时（毫秒，0 = 默认）。在创建核心之前设置。 */
void cc_rdm_test_timeout(int ms);
