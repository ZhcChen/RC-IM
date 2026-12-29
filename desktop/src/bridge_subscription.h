/* bridge：订阅与兑换码（023）。规则与 JSON 合同见 chatly_core.h “兑换码与我的订阅”一节。
 *
 * - 数据来源：bridge_source.subscription（真实核心 bridge_sub_core_ops，假核心 fake_subscription.c）；为 NULL 时入口不显示。
 * - 我的订阅由核心缓存（cc_subscriptions_get，不做 IO），界面每帧直接取；变了核心推 CC_EV_SUBSCRIPTIONS_CHANGED。
 * - 兑换同时只一个在途；结果（CC_EV_REDEEM_RESULT）转成 vm_redeem，经 bridge_sub_take_result 取走一次。
 * - 换账号 / 退出：在途记录与没取走的结果丢掉。只在界面线程调用。 */
#ifndef CHATLY_BRIDGE_SUBSCRIPTION_H
#define CHATLY_BRIDGE_SUBSCRIPTION_H

#include "bridge.h"

struct bridge_sub_ops {
    cc_req (*redeem)(void *core, const char *code);            /* cc_redeem_code */
    void (*get)(void *core, cc_subscriptions *out);            /* cc_subscriptions_get */
};
extern const bridge_sub_ops bridge_sub_core_ops;

typedef struct {
    bool ok;
    int reason;                  /* CC_REDEEM_*（0 成功） */
    char plan[256];              /* 成功时的套餐名，可能为空 */
    char plan_code[64];          /* 成功时的套餐 code（如 zh_customer），可能为空 */
    bool permanent, extended;
    int64_t expires_ms;          /* 成功：到期时间；失败 NOT_STARTED：开始时间（0 不知道） */
    int retry_after_s;           /* 限流时的等待秒数，0 不知道 */
} vm_redeem;

bool bridge_sub_supported(const bridge *b);
/* 我的订阅（核心缓存的快照）；没有来源时 known 为 false、count 为 0 */
const cc_subscriptions *bridge_sub_list(bridge *b);
/* 提交兑换（原样交给核心，规范化与校验在核心）；已有在途或没受理返回 false */
bool bridge_sub_redeem(bridge *b, const char *code);
bool bridge_sub_busy(const bridge *b);
/* 取走一次兑换结果；没有返回 false */
bool bridge_sub_take_result(bridge *b, vm_redeem *out);

#endif
