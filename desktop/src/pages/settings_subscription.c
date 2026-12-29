/* 设置里的“订阅与兑换”页（023）：我的订阅（套餐名、到期时间 / 长期）与兑换码输入。数据与命令经 bridge_subscription
 * （核心缓存的订阅快照 + 兑换结果）；兑换码的规范化与校验在核心（去空白与连字符、转大写、4–32 位字母数字）。
 * 来源（bridge_source.subscription）为 NULL 时设置首页不显示入口。 */
#include "settings_internal.h"
#include "bridge_subscription.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/controls.h"
#include "ui/overlay.h"
#include "ui/widgets.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static char code_buf[96];
static char msg[320];
static bool msg_ok;

bool set_sub_ok(void) { return bridge_sub_supported(g_ui.b); }
void set_sub_reset(void) { memset(code_buf, 0, sizeof code_buf); msg[0] = 0; msg_ok = false; }   /* 兑换码整块清零 */
void set_sub_enter(int page) {
    if (page == SET_SUBSCRIPTION) set_sub_reset();
}
const char *set_sub_title(void) { return TR(v4SubTitle); }

static void fmt_date(int64_t ms, char *out, size_t cap) {
    time_t t = (time_t)(ms / 1000);
    struct tm tmv;
#if defined(_WIN32)
    bool tm_ok = localtime_s(&tmv, &t) == 0;
#else
    bool tm_ok = localtime_r(&t, &tmv) != NULL;
#endif
    if (!tm_ok) {   /* 转换失败：给占位，不读未初始化的 tmv */
        snprintf(out, cap, "--");
        return;
    }
    strftime(out, cap, "%Y-%m-%d", &tmv);
}

/* 兑换结果 → 提示文字（成功绿、失败红） */
static void result_text(const vm_redeem *r) {
    char date[32] = "";
    msg_ok = r->ok;
    if (r->ok) {
        const char *plan = r->plan;
        if (r->permanent) TRF(msg, v4SubOkPermanent, UI_ARG_STR("plan", plan));
        else if (r->expires_ms > 0) {
            fmt_date(r->expires_ms, date, sizeof date);
            TRF(msg, v4SubOkUntil, UI_ARG_STR("plan", plan), UI_ARG_STR("date", date));
        } else TRF(msg, v4SubOk, UI_ARG_STR("plan", plan));
        return;
    }
    switch (r->reason) {
    case CC_REDEEM_NOT_FOUND: snprintf(msg, sizeof msg, "%s", TR(v4SubErrNotFound)); break;
    case CC_REDEEM_NOT_STARTED:
        if (r->expires_ms > 0) {
            fmt_date(r->expires_ms, date, sizeof date);
            TRF(msg, v4SubErrNotStarted, UI_ARG_STR("date", date));
        } else snprintf(msg, sizeof msg, "%s", TR(v4SubErrNotStartedNoDate));
        break;
    case CC_REDEEM_ALREADY_REDEEMED: snprintf(msg, sizeof msg, "%s", TR(v4SubErrRedeemed)); break;
    case CC_REDEEM_ALREADY_PERMANENT: snprintf(msg, sizeof msg, "%s", TR(v4SubErrPermanent)); break;
    case CC_REDEEM_PLAN_UNAVAILABLE: snprintf(msg, sizeof msg, "%s", TR(v4SubErrPlan)); break;
    case CC_REDEEM_EXPIRED: snprintf(msg, sizeof msg, "%s", TR(v4SubErrExpired)); break;
    case CC_REDEEM_EXHAUSTED: snprintf(msg, sizeof msg, "%s", TR(v4SubErrExhausted)); break;
    case CC_REDEEM_VOIDED: snprintf(msg, sizeof msg, "%s", TR(v4SubErrVoided)); break;
    case CC_REDEEM_RATE_LIMITED:
        if (r->retry_after_s > 0) TRF(msg, v4SubErrRate, UI_ARG_INT("seconds", r->retry_after_s));
        else snprintf(msg, sizeof msg, "%s", TR(v4SubErrRateNoWait));
        break;
    case CC_REDEEM_INVALID_FORMAT: snprintf(msg, sizeof msg, "%s", TR(v4SubErrFormat)); break;
    case CC_REDEEM_UNAVAILABLE: snprintf(msg, sizeof msg, "%s", TR(v4SubErrUnavailable)); break;
    case CC_REDEEM_TIMEOUT:
    case CC_REDEEM_NETWORK:
    case CC_REDEEM_DECODING: snprintf(msg, sizeof msg, "%s", TR(v4SubErrUncertain)); break;
    case CC_REDEEM_CANCELLED: msg[0] = 0; break;   /* 会话变了 / 被取消：不提示“未生效” */
    default: snprintf(msg, sizeof msg, "%s", TR(v4SubErrGeneric)); break;
    }
}

void set_build_subscription(cui_ctx *ui) {
    vm_redeem r;
    while (bridge_sub_take_result(g_ui.b, &r)) {
        router_apply_redeem_language(g_ui.rt, r.ok, r.plan_code);   /* 中文特供套餐：自动切简体中文（先切再生成提示，提示即为中文） */
        result_text(&r);
        if (r.ok) memset(code_buf, 0, sizeof code_buf);   /* 兑换成功：清空输入框（整块清零） */
    }
    const cc_subscriptions *s = bridge_sub_list(g_ui.b);
    set_gap(ui);
    set_sec(ui, TR(v4SubCurrent));
    if (s->count == 0) {
        set_row(ui, "sub:none", &(set_row_opts){ .icon = "star", .label = TR(v4SubEmpty), .sub = TR(v4SubEmptyHint) });
    }
    for (int i = 0; i < s->count; i++) {
        const cc_subscription *p = &s->items[i];
        char id[96], sub[64], date[32];
        snprintf(id, sizeof id, "sub:plan:%s", p->code);
        if (p->permanent) snprintf(sub, sizeof sub, "%s", TR(v4SubPermanent));
        else {
            fmt_date(p->expires_at_ms, date, sizeof date);
            TRF(sub, v4SubExpires, UI_ARG_STR("date", date));
        }
        set_row(ui, id, &(set_row_opts){ .icon = "star", .label = p->name[0] ? p->name : p->code, .sub = sub });
    }
    set_gap(ui);
    set_sec(ui, TR(v4SubRedeemSec));
    bool busy = bridge_sub_busy(g_ui.b);
    bool submit = false;
    cui_column(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 6, .pad_bottom = 4) {
        int f = ui_input(ui, "sub:code", code_buf, sizeof code_buf, &(ui_input_opts){ .placeholder = TR(v4SubCodeHint) });
        set_dbg_put("sub:code", cui_last_rect(ui));
        if (f & CUI_SUBMITTED) submit = true;
    }
    if (msg[0]) {
        cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 2, .pad_bottom = 4) {
            cui_text_ex(ui, msg, &(cui_text_opts){ .font = F_REG, .size = 13, .color = msg_ok ? P.success : P.danger, .width = CUI_FILL });
            set_dbg_put("sub:msg", cui_last_rect(ui));
        }
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 6, .pad_bottom = 14) {
        bool empty = true;
        for (const char *c = code_buf; *c; c++)
            if (*c != ' ') empty = false;
        if (set_btn(ui, "sub:redeem", TR(v4SubRedeem), NULL, UI_BTN_ACCENT, busy || empty)) submit = true;
        if (submit && !busy && !empty) {
            msg[0] = 0;
            if (!bridge_sub_redeem(g_ui.b, code_buf)) {
                snprintf(msg, sizeof msg, "%s", TR(v4SubErrGeneric));
                msg_ok = false;
            }
        }
    }
}
