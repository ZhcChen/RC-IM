/* 跨线程唤醒（T006 原型接口，T093 起由平台最小层实现，见 platform.h 的 plat_wake / plat_core_wake）。
 * 业务核心在后台线程收到事件后调用 chatly_wake()（等同 plat_wake），让处于空闲等待的界面循环尽快开始新的一帧。 */
#pragma once
#include <cui/cui_app.h>

/* 兼容旧调用，无操作（窗口由 plat_window_create 接入）。 */
void chatly_wake_init(cui_app *app);
/* 任意线程可调用；在下一次 plat_poll 之前的多次调用合并为一次唤醒。 */
void chatly_wake(void);
