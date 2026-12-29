/* 平台系统集成内部钩子（022 T051）：各平台的系统绑定（platform_shell_macos.m / _win32.c / _linux.c）登记给
 * 公共逻辑 platform_shell_common.c；公共窗口流程 platform_window.c 在创建 / 销毁窗口与每帧时调用。 */
#pragma once
#include "platform_shell.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct plat_shell_hooks {
    void (*wake)(void);                   /* 投递事件后唤醒界面循环（plat_wake） */
    void (*restore_window)(void);         /* ACTIVATE / REOPEN / 点通知时先恢复窗口（plat_window_show） */
    void (*set_badge)(const char *text);  /* 角标文本，"" = 清除 */
} plat_shell_hooks;
/* 登记钩子（NULL = 全部清空）；公共逻辑只保存指针（须为静态存储、登记后不再改写），原子读写，
 * 系统线程里的 plat_sys_post 读到的总是完整的一张表。登记时补设之前记录的角标。 */
void plat__shell_set_hooks(const plat_shell_hooks *h);
/* 登记系统通知后端（plat_notify_set_backend 未替换时使用；NULL = 不可用）。 */
void plat__shell_set_system_backend(const plat_notify_backend *b);

/* 平台实现：CUI 创建窗口（macOS 在其中 finishLaunching）之前调用，macOS 在此登记通知代理，冷启动时的通知点击不丢。 */
void plat__shell_prelaunch(void);
/* 平台实现：窗口创建后 / 销毁前（安装与拆除关窗拦截、Dock 重开、WM_POWERBROADCAST 等窗口级钩子）。 */
void plat__shell_attach_window(void *native_window);
void plat__shell_detach_window(void);
/* 单实例激活通道（平台实现）：主实例监听，副实例发送。 */
bool plat__instance_listen(const char *channel);
void plat__instance_unlisten(void);
bool plat__instance_signal(const char *channel);

/* 单调时钟（毫秒），位置自动保存去抖用。 */
double plat__now_ms(void);

/* 测试用：读回当前角标文本（macOS 读 dockTile.badgeLabel；Windows / Linux 读记录值）。 */
bool plat_test_badge_label(char *out, size_t cap);

#if defined(__APPLE__)
/* macOS 测试用（tests/platform_shell_probe_macos.m）：关窗 / Dock 重开钩子装到任意代理对象上；
 * UNAuthorizationStatus → PLAT_NOTIFY_AUTH_*；nw_path_monitor 回调次数；网络签名注入（与系统回调同队列同比较）。 */
bool plat__mac_install_close_hook(void *delegate_obj);
void plat__mac_remove_close_hook(void *delegate_obj);
int plat__mac_notify_auth_from_status(long status);
long plat__mac_net_updates(void);
void plat__mac_net_inject(const plat_net_sig *sig);
/* 测试用：模拟旧代次（已停止的 monitor）的回调，应被丢弃；返回是否投递了 NETWORK_CHANGED。 */
bool plat__mac_net_deliver_gen(unsigned gen, const plat_net_sig *sig);
unsigned plat__mac_net_gen(void);
/* 测试用：变成活跃时的授权刷新次数（NSApplicationDidBecomeActiveNotification 观察者）。 */
long plat__mac_active_refreshes(void);
/* 退出 Apple 事件（kAEQuitApplication：登出 / 关机 / 重启 / Dock“退出”）：平台层替换 AppKit 的处理，挂起事件、
 * 结束界面循环，plat_window_destroy 保存位置后再回复成功（见 platform_shell_macos.m）。测试用读回状态。 */
void plat__mac_install_quit_handler(void);
void plat__mac_quit_reply(void);
void plat__mac_set_quit_target(void (*fn)(void));   /* NULL = plat_quit */
bool plat__mac_quit_handler_installed(void);
bool plat__mac_quit_pending(void);
long plat__mac_quit_requests(void);
/* 应用菜单与菜单栏图标（platform_menu_macos.m，022 T051b） */
void *plat__mac_main_window(void);                  /* 当前主窗口（NSWindow *），没有为 NULL */
void plat__mac_menu_set_key_target(void *obj);      /* 测试：编辑命令发给 obj（NSResponder），NULL 恢复主窗口 */
long plat__mac_menu_edit_sent(void);                /* 已发出的编辑快捷键次数 */
bool plat__mac_menu_perform(const char *path);      /* 按“顶层/项”下标触发菜单项（同鼠标点中） */
bool plat__mac_menu_item(int top, int index, char *title, size_t cap, char *key, size_t kcap, unsigned *mods);
void plat__mac_tray_set_offscreen(bool on);         /* 测试：plat_tray_set 不建 NSStatusItem */
bool plat__mac_tray_menu_png(const char *path, int hover, int *w, int *h);
bool plat__mac_tray_icon_png(const char *path, bool unread, bool dark, bool *is_template);
int plat__mac_tray_menu_hover(void);
#endif
#if defined(_WIN32)
/* Windows：platform_win32.c 子类化的窗口过程先交给这里；返回 true 表示已处理，*result 为返回值。 */
bool plat__shell_wndproc(void *hwnd, unsigned msg, uintptr_t wp, intptr_t lp, intptr_t *result);
/* 测试用：IP 接口 / 地址变化通知是否已登记。 */
bool plat_test_net_listening(void);
/* 测试用：模拟一次系统网络回调（走同一去抖）；替换签名来源（NULL 恢复系统表）；读当前签名；回调与签名计算次数。 */
void plat_test_net_touch(void);
void plat_test_net_set_sig_source(bool (*fn)(plat_net_sig *out));
bool plat_test_net_sig(plat_net_sig *out);
long plat_test_net_callbacks(void);
long plat_test_net_checks(void);

/* ---- T052 Toast（platform_toast_win32.c） ---- */
/* 系统通知后端（plat_shell_start 登记）与进程 AppUserModelID（plat__shell_prelaunch 设置）。 */
const plat_notify_backend *plat__win_toast_backend(void);
void plat__win_toast_prelaunch(void);
void plat__win_toast_stop(void);
/* 测试用：替换 AUMID（plat_shell_start 之前；NULL 恢复默认），读当前 AUMID（UTF-8）。 */
void plat__win_toast_set_aumid(const char *utf8);
const char *plat__win_toast_aumid(void);
/* 登记 / 删除 HKCU\Software\Classes\AppUserModelId\<AUMID>（DisplayName、IconUri）；探针清理用删除。 */
bool plat__win_toast_register(void);
bool plat__win_toast_unregister(void);
bool plat__win_toast_registered(void);
/* 测试用：最近一次系统调用的 HRESULT、NotificationSetting（-1 取不到）、保活的 Toast 数、Activated / Failed 回调次数；
 * 模拟第 i 条保活 Toast 的 Activated（走同一个委托对象的 Invoke）。 */
long plat__win_toast_last_hr(void);
int plat__win_toast_setting(void);
int plat__win_toast_alive(void);
bool plat__win_toast_test_activate(int i);
/* 测试用：只建 Toast 对象（XmlDocument.LoadXml、工厂、Tag / Group、登记委托）并保活，不 Show（会话 0 没有通知平台）；
 * ToastNotifier 与工厂是否已取得；释放全部保活。 */
bool plat__win_toast_test_build(const plat_notification *n);
bool plat__win_toast_test_opened(void);
/* 测试用：调用第 i 条保活 Toast 的 Failed 委托；NotificationSetting 读取次数。 */
bool plat__win_toast_test_fail(int i);
long plat__win_toast_setting_reads(void);
void plat__win_toast_test_clear_kept(void);
/* 测试用（复核 T052 中危）：让 open_notifier 在第 step 步假装失败（1 Manager 工厂、2 ToastNotification 工厂、3 Notifier；
 * 0 取消）；是否残留半初始化（三个对象只有一部分）；三个对象是否有任一存在；本模块是否持有一次 CoInitializeEx。 */
void plat__win_toast_test_fail_step(int step);
bool plat__win_toast_test_partial(void);
bool plat__win_toast_test_any_open(void);
bool plat__win_toast_test_com_owned(void);
/* ---- T052 任务栏叠加图标（platform_shell_win32.c） ---- */
/* 渲染角标图标像素（预乘 BGRA，size×size，调用方分配）：红底圆、白字居中（GDI 灰度抗锯齿）。 */
bool plat__win_badge_pixels(const char *text, int size, uint32_t *bgra);
int plat__win_overlay_size(void);      /* 当前叠加图标边长（随窗口 DPI） */
long plat__win_overlay_hr(void);       /* 最近一次 SetOverlayIcon 的 HRESULT（未调用 1） */
int plat__win_overlay_builds(void);    /* 叠加图标重建次数（角标变化、DPI 变化、任务栏按钮重建） */
/* ---- T052 托盘（platform_tray_win32.c） ---- */
/* 预乘 BGRA（size×size）→ HICON（内部转直通 alpha）；托盘与叠加图标共用。 */
void *plat__win_icon_from_premul(const uint32_t *px, int size);
void *plat__win_tray_hwnd(void);
void *plat__win_tray_menu_hwnd(void);
/* 打开菜单（x, y 为屏幕物理像素锚点）；activate = false 时不抢焦点（探针 / 无干扰）。 */
bool plat__win_tray_menu_open(int x, int y, bool activate);
void plat__win_tray_menu_close(void);
int plat__win_tray_menu_hover(void);
bool plat__win_tray_menu_geom(plat_menu_geom *out, float *scale);
/* 当前菜单位图（预乘 BGRA）与屏幕位置；没有菜单返回 false。 */
bool plat__win_tray_menu_bitmap(int *w, int *h, const uint32_t **bgra, int *x, int *y);
/* 当前托盘图标像素（预乘 BGRA，malloc，调用方 free）。 */
bool plat__win_tray_icon_pixels(int *size, uint32_t **bgra);
/* 模拟通知区域回调（NOTIFYICON_VERSION_4：event = NIN_SELECT / WM_CONTEXTMENU 等，x / y 为屏幕坐标）。 */
void plat__win_tray_callback(unsigned event, int x, int y);
/* 模拟资源管理器重启（TaskbarCreated）；返回重新添加的次数。 */
int plat__win_tray_readds(void);
void plat__win_tray_taskbar_created(void);
int plat__win_tray_icon_builds(void);
/* 复核 T052 低危修复：
 * - 主窗口 DPI（plat_window_create 之后；没有主窗口为 0）。托盘图标边长按它算（没有时按系统 DPI）；主窗口收到
 *   WM_DPICHANGED 时 platform_shell_win32.c 调 plat__win_tray_dpi_changed 重建（隐藏的宿主窗口自己收不到 WM_DPICHANGED）。
 * - 菜单点外部关闭的兜底：SetForegroundWindow 后前台没切过来时 SetCapture + 定时检查（按下鼠标且指针在菜单外即关闭）。
 *   test_force_fallback 让探针在能切前台的会话里也走兜底；menu_fallback 报告当前菜单是否在兜底模式；
 *   test_outside 用注入的按键与指针位置跑一次定时检查（返回是否关闭了菜单）。
 * - 任意 HICON 取 size×size 预乘像素（原生尺寸不同时按面积平均缩放；测试 IDI_APPLICATION 回退用）。 */
int plat__win_main_window_dpi(void);
void plat__win_tray_dpi_changed(void);
void plat__win_tray_test_force_fallback(bool on);
bool plat__win_tray_menu_fallback(void);
bool plat__win_tray_test_outside(int screen_x, int screen_y, bool button_down);
bool plat__win_icon_pixels(void *hicon, int size, uint32_t *out);
#endif

#ifdef __cplusplus
}
#endif
