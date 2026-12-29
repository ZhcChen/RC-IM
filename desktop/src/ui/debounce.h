/* 输入防抖的纯逻辑（不依赖 CUI，ui_tests 直接覆盖）。时间用调用方的单调秒数（g_ui.now）。
 * 用法：输入每变一次 ui_debounce_touch；每帧 ui_debounce_fire，返回 true 时去做那件事（只触发一次）；
 * pending 时用 ui_debounce_wait 算出还要等多久，交给 cui_request_wakeup 保证到点有一帧。 */
#pragma once
#include <stdbool.h>

typedef struct { bool pending; double due; } ui_debounce;

static inline void ui_debounce_touch(ui_debounce *d, double now, double delay) {
    d->pending = true;
    d->due = now + (delay > 0 ? delay : 0);
}
static inline void ui_debounce_cancel(ui_debounce *d) { d->pending = false; }
static inline bool ui_debounce_fire(ui_debounce *d, double now) {
    if (!d->pending || now < d->due) return false;
    d->pending = false;
    return true;
}
/* 距到期还有多少秒；没有待触发的为负数 */
static inline double ui_debounce_wait(const ui_debounce *d, double now) {
    return d->pending ? (d->due > now ? d->due - now : 0) : -1;
}
