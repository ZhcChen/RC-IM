/* 平台系统集成（022 T051 macOS 内部测试最小集；T052 Windows：Toast、任务栏叠加图标、托盘与自绘菜单；Linux 同名接口）：系统通知、Dock 角标与弹跳、
 * 睡眠唤醒与网络变化事件（供核心立即重连）、单实例、关窗驻留（关闭窗口不退出、点 Dock 恢复）、窗口位置自动保存。
 * 只用系统 API（macOS：AppKit、UserNotifications、Network、notify(3)；Windows：Win32、iphlpapi 动态加载）。
 *
 * 本头文件不依赖 CUI，纯逻辑部分（事件合并与分发、通知授权分支、角标文本、单实例锁文件、网络签名比较、位置自动保存去抖）
 * 在 platform_shell_common.c，ui_tests 直接测试；系统绑定在 platform_shell_macos.m / platform_shell_win32.c /
 * platform_shell_linux.c。
 *
 * 线程：plat_sys_post、plat_wake 可在任意线程调用；其余只在界面线程调用。所有回调都在界面线程的 plat_poll 里发出。
 *
 * 界面层接入（main.c / app.c，示意）：
 *
 *     // 1) 单实例：创建窗口之前。SECONDARY 表示已有实例在跑、已请它显示窗口，本进程直接退出。
 *     if (plat_single_instance_begin(NULL) == PLAT_INSTANCE_SECONDARY) return 0;
 *     cui_app *app = plat_window_create(&desc);          // 会自动 plat_shell_start()：睡眠唤醒 / 网络监听、通知后端
 *     plat_set_close_keeps_running(true);                 // macOS：关窗驻留（Windows 等 T052 托盘就绪后再开）
 *     plat_on_system_event(on_sys, ui);                   // 见下
 *     plat_on_notification_click(on_click, ui);           // 点通知：平台已恢复窗口，界面打开 thread 对应会话
 *     plat_notify_request_auth();                         // 登录后调用一次；只在“未决定”时弹系统授权框
 *     while (cui_app_frame(app)) { plat_poll(); app_frame(ui); }
 *     plat_window_destroy(app);
 *     plat_single_instance_end();
 *
 *     static void on_sys(int ev, void *user) {
 *         int why = plat_sys_event_ws_reason(ev);         // RESUMED → CC_WS_NOW_RESUMED，NETWORK_CHANGED → CC_WS_NOW_NETWORK
 *         if (why) cc_ws_reconnect_now(core, why);
 *         if (ev == PLAT_EV_WINDOW_HIDDEN) cc_ws_set_foreground(core, false);
 *         if (ev == PLAT_EV_WINDOW_SHOWN) cc_ws_set_foreground(core, true);
 *     }
 *
 *     // 新消息（规则同 MacNotificationRules，由界面层判断是否该提醒）：
 *     plat_notify_post(&(plat_notification){ .id = msg_id, .title = room_name, .body = preview, .thread = room_id });
 *     plat_request_attention(false);                      // 程序不在前台时 Dock 弹跳一次 / 任务栏闪烁
 *     plat_badge_set_count(total_unread);                 // 0 清除，>99 显示 99+
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------- 系统事件 ---------------- */

/* 位标志：同一类事件在两次 plat_poll 之间合并为一次回调；回调按下面的数值从小到大逐个发出。 */
enum {
    PLAT_EV_RESUMED = 1 << 0,             /* 从睡眠唤醒（macOS NSWorkspaceDidWake，Windows PBT_APMRESUME*） */
    PLAT_EV_NETWORK_CHANGED = 1 << 1,     /* 网络路径变化（macOS nw_path_monitor 签名变化，Windows IP 接口 / 地址变化） */
    PLAT_EV_ACTIVATE_REQUEST = 1 << 2,    /* 另一个实例启动时请求本实例显示；回调前平台已恢复并激活窗口 */
    PLAT_EV_REOPEN = 1 << 3,              /* 点击 Dock 图标（macOS）/ 托盘图标（Windows）；回调前平台已恢复并激活窗口 */
    PLAT_EV_WINDOW_HIDDEN = 1 << 4,       /* 关窗驻留：窗口已隐藏（程序继续运行） */
    PLAT_EV_WINDOW_SHOWN = 1 << 5,        /* 隐藏的窗口重新显示 */
    PLAT_EV_NOTIFY_AUTH_CHANGED = 1 << 6, /* 通知授权状态已刷新（plat_notify_auth 取新值） */
    PLAT_EV_ALL = (1 << 7) - 1
};

/* 注册系统事件回调（界面线程，plat_poll 里发出）；传 NULL 取消。 */
void plat_on_system_event(void (*cb)(int ev, void *user), void *user);
/* 事件对应的 cc_ws_reconnect_now 原因：RESUMED → CC_WS_NOW_RESUMED(1)，NETWORK_CHANGED → CC_WS_NOW_NETWORK(2)，其余 0。 */
int plat_sys_event_ws_reason(int ev);
/* 投递事件（任意线程；可注入的事件源，测试与系统监听共用）：置位后唤醒界面循环。 */
void plat_sys_post(int ev_bits);

/* 开始 / 停止系统监听（睡眠唤醒、网络变化）并登记系统通知后端；可重复调用。plat_window_create / plat_window_destroy
 * 会自动调用，不开窗口的程序（探针）可单独调用。 */
void plat_shell_start(void);
void plat_shell_stop(void);

/* ---------------- 系统通知 ---------------- */

enum {
    PLAT_NOTIFY_AUTH_UNAVAILABLE = 0,    /* 本平台 / 本进程不能发通知（macOS 非 .app 包运行、Windows 系统没有 Toast、Linux） */
    PLAT_NOTIFY_AUTH_UNKNOWN = 1,        /* 还没取到（异步查询中） */
    PLAT_NOTIFY_AUTH_NOT_DETERMINED = 2, /* 用户还没决定：plat_notify_request_auth 会弹一次系统授权框（macOS）；
                                          * Windows 表示本程序的 AppUserModelID 还没登记，request_auth 登记（不弹框） */
    PLAT_NOTIFY_AUTH_DENIED = 3,
    PLAT_NOTIFY_AUTH_AUTHORIZED = 4,
    PLAT_NOTIFY_AUTH_PROVISIONAL = 5     /* 临时授权（静默投递到通知中心），可以发 */
};
const char *plat_notify_auth_name(int auth);   /* "unavailable" / "unknown" / "not-determined" / "denied" / "authorized" / "provisional" */

typedef struct plat_notification {
    const char *id;       /* 唯一标识（消息 ID），同 ID 再发会替换；必填 */
    const char *title;    /* 必填，非空 */
    const char *body;     /* 可空（不显示预览时） */
    const char *thread;   /* 归组与点击回调用（会话 ID）；可空 */
    bool silent;          /* true = 不响提示音 */
} plat_notification;

enum {
    PLAT_NOTIFY_POSTED = 0,      /* 已交给系统 */
    PLAT_NOTIFY_INVALID = 1,     /* 参数不合法（缺 id/title、非 UTF-8、超长） */
    PLAT_NOTIFY_UNAVAILABLE = 2, /* 本平台 / 本进程不支持 */
    PLAT_NOTIFY_DENIED = 3,      /* 用户已拒绝 */
    PLAT_NOTIFY_NEED_AUTH = 4,   /* 授权未决定或未知：先 plat_notify_request_auth，本条不发 */
    PLAT_NOTIFY_FAILED = 5       /* 系统拒收 */
};
/* 授权状态 → 是否可发（纯逻辑）：AUTHORIZED / PROVISIONAL → POSTED，其余按上表映射。 */
int plat_notify_decide(int auth);
/* 字段长度上限（字节，UTF-8）：超出返回 INVALID，避免系统截断出半个字符。 */
enum { PLAT_NOTIFY_ID_MAX = 256, PLAT_NOTIFY_TITLE_MAX = 512, PLAT_NOTIFY_BODY_MAX = 4096 };

/* 授权状态何时刷新（用户可能在系统设置里改了通知开关）：plat_shell_start 时一次；macOS 程序每次变成活跃
 * （NSApplicationDidBecomeActiveNotification，用户从系统设置切回来时）一次；投递时授权为 DENIED / NOT_DETERMINED
 * 则节流刷新（两次至少隔 PLAT_NOTIFY_REFRESH_MIN_MS，本条照常返回 DENIED / NEED_AUTH，下一条用新状态）；
 * 系统拒收时一次。刷新完成都发 PLAT_EV_NOTIFY_AUTH_CHANGED，界面层可据此重试或更新“通知已关闭”提示。 */
enum { PLAT_NOTIFY_REFRESH_MIN_MS = 30000 };
int plat_notify_auth(void);          /* 最近一次取到的授权状态 */
void plat_notify_refresh_auth(void); /* 异步重新查询，完成后发 PLAT_EV_NOTIFY_AUTH_CHANGED */
void plat_notify_request_auth(void); /* 只在 NOT_DETERMINED / UNKNOWN 时向系统申请（首次弹授权框），完成后发 PLAT_EV_NOTIFY_AUTH_CHANGED */
int plat_notify_post(const plat_notification *n);
void plat_notify_remove_all(void);   /* 清除本程序已投递的通知（退出登录 / 换号） */
/* 点击通知：平台先恢复并激活窗口，再在 plat_poll 里回调（id、thread 为投递时的值，回调期间有效）。传 NULL 取消。 */
void plat_on_notification_click(void (*cb)(const char *id, const char *thread, void *user), void *user);

/* 可替换的发送后端（测试替身）。system 后端由 plat_shell_start 登记；测试用 plat_notify_set_backend 换掉，传 NULL 恢复。 */
typedef struct plat_notify_backend {
    int (*auth)(void *user);
    void (*refresh_auth)(void *user);
    void (*request_auth)(void *user);
    bool (*post)(const plat_notification *n, void *user);
    void (*remove_all)(void *user);
    void *user;
} plat_notify_backend;
void plat_notify_set_backend(const plat_notify_backend *b);
/* 系统后端回报点击（任意线程）：复制 id / thread 入队并唤醒界面循环；队列满（16 条）时丢最旧的。 */
void plat_notify_post_click(const char *id, const char *thread);

/* ---------------- Dock 角标与弹跳 / 任务栏 ---------------- */

/* 角标文本（纯逻辑）：<= 0 → ""（清除），1..99 → 数字，> 99 → "99+"。返回写入长度。 */
int plat_badge_text(int count, char *out, size_t cap);
/* 设置未读角标（macOS Dock 角标；Windows 任务栏按钮叠加图标：红底白字圆标，随窗口 DPI 重绘；Linux 只记录）。 */
void plat_badge_set_count(int count);
int plat_badge_count(void);
enum { PLAT_ATTENTION_REQUESTED = 0, PLAT_ATTENTION_SKIPPED_ACTIVE = 1, PLAT_ATTENTION_UNAVAILABLE = 2 };
/* 用户不在看本程序（!plat_app_active()）时请求注意：macOS Dock 弹跳（critical = 持续弹跳直到激活，否则一次），
 * Windows 任务栏闪烁；用户正在看或无干扰模式下不做。注意：macOS 程序本身仍是活跃程序（关窗驻留后没切走）时，
 * AppKit 会忽略 requestUserAttention，这时只能靠系统通知提醒。 */
int plat_request_attention(bool critical);
/* 用户当前是否正在看本程序的主窗口（通知规则“正在看该会话”用）：程序在前台、未隐藏（Cmd-H）、主窗口可见
 * （没有关窗驻留）、未最小化、主窗口是键盘焦点窗口（或本程序的模态对话框在前）。判断规则见 plat_activity_foreground。 */
bool plat_app_active(void);

/* 前台判断的输入（纯逻辑，测试直接用）：各平台读系统状态填入。 */
typedef struct plat_activity {
    bool has_window;        /* 已有主窗口（plat_window_create 之后） */
    bool app_active;        /* macOS NSApp.isActive；Windows 前台窗口属于本进程 */
    bool app_hidden;        /* macOS NSApp.isHidden（Cmd-H）；Windows 关窗驻留隐藏 */
    bool window_visible;    /* 主窗口可见（关窗驻留隐藏后为 false） */
    bool window_minimized;
    bool window_key;        /* 主窗口是键盘焦点窗口（macOS isKeyWindow 或本程序模态窗口在前；Windows 前台窗口是主窗口或其所属窗口） */
} plat_activity;
bool plat_activity_foreground(const plat_activity *a);

/* ---------------- 单实例 ---------------- */

enum { PLAT_INSTANCE_PRIMARY = 0, PLAT_INSTANCE_SECONDARY = 1, PLAT_INSTANCE_ERROR = 2 };
/* 取单实例锁（lock_path 为 NULL 时用 <plat_data_dir>/instance.lock，Debug 与 Release 数据目录不同，互不影响）。
 * PRIMARY：持有锁并开始接收激活请求（PLAT_EV_ACTIVATE_REQUEST）；SECONDARY：已有实例持锁，已向它发激活请求，调用方应退出；
 * ERROR：锁文件建不了（只读目录等），调用方照常启动（不因锁失败挡住用户）。 */
int plat_single_instance_begin(const char *lock_path);
void plat_single_instance_end(void);
/* 新开一个独立的客户端进程（进入全新登录态）：macOS .app 走 `open -n`，Windows 走 CreateProcessW，Linux 走 fork+exec。 */
bool plat_open_new_instance(void);

/* 纯逻辑与锁文件（测试直接用）：锁文件用 flock / LockFileEx 独占，进程退出（含崩溃）由系统释放，不会残留。 */
typedef struct plat_instance_lock plat_instance_lock;
/* 成功返回锁（*result = PRIMARY）；已被占用返回 NULL 且 *result = SECONDARY；其他失败返回 NULL 且 *result = ERROR。 */
plat_instance_lock *plat_instance_lock_try(const char *path, int *result);
void plat_instance_lock_release(plat_instance_lock *l);
/* 取锁流程（plat_single_instance_begin 使用，测试可注入）：拿到锁 → PRIMARY；被占用 → 发激活请求，发出即 SECONDARY；
 * 发不出（主实例正在退出、或刚取锁还没开始监听）→ 等 PLAT_INSTANCE_RETRY_MS 再取一次锁，取到即 PRIMARY，否则再发一次后 SECONDARY。 */
enum { PLAT_INSTANCE_RETRY_MS = 200 };
typedef struct plat_instance_ops {
    bool (*signal)(const char *channel, void *user);
    void (*sleep_ms)(int ms, void *user);
    void *user;
} plat_instance_ops;
plat_instance_lock *plat_instance_acquire(const char *path, const char *channel, const plat_instance_ops *ops, int *result);
/* 由锁文件路径导出的激活通道名（"com.redcode.chatly.activate." + 16 位十六进制 FNV-1a），同一路径两进程得到同名。 */
bool plat_instance_channel(const char *lock_path, char *out, size_t cap);

/* ---------------- 关窗驻留 ---------------- */

/* 开启后点关闭按钮（macOS 红色按钮 / Cmd-W 走 windowShouldClose，Windows WM_CLOSE）只隐藏窗口、程序继续运行，
 * 隐藏前保存位置；macOS 点 Dock 图标、另一实例启动、点通知都会恢复窗口。Cmd-Q / Dock“退出”仍正常退出。默认关闭。
 * Windows 在 plat_tray_set 成功后再开（隐藏后靠托盘图标、通知或再次启动恢复）；Linux 忽略。
 * macOS 登出 / 关机 / 重启 / Dock“退出”（退出 Apple 事件）：平台层挂起该事件并结束 cui_app_frame 循环，
 * plat_window_destroy（保存位置）时回复系统成功，不会出现“中断了注销”。循环结束后应尽快 plat_window_destroy、
 * 收尾并退出进程（回复后系统继续登出，留给进程退出的时间未实测）。 */
void plat_set_close_keeps_running(bool on);
bool plat_close_keeps_running(void);
/* 隐藏 / 恢复主窗口（界面菜单“关闭窗口”、托盘“显示”用）。无干扰模式下恢复不激活。返回是否有窗口可操作。 */
bool plat_window_hide(void);
bool plat_window_show(void);
bool plat_window_hidden(void);
/* 真正退出（界面菜单“退出”）：结束 cui_app_frame 循环，之后照常 plat_window_destroy 保存位置。 */
void plat_quit(void);

/* ---------------- 窗口位置自动保存（纯逻辑去抖，plat_poll 使用） ---------------- */

/* 位置 / 尺寸变化后稳定 settle_ms 才保存一次（防异常退出丢位置；正常关闭与隐藏另外立即保存）。
 * plat_poll 在窗口隐藏（关窗驻留）或最小化（cui_app_window_state == CUI_WINDOW_MINIMIZED）时不调用；
 * 位置取 cui_app_placement 的“正常”矩形（最小化 / 最大化时也是还原后的位置）。 */
typedef struct plat_autosave {
    int last[6], pending[6];   /* x, y, width, height, maximized, has_position */
    bool has_last, has_pending;
    double pending_since;
} plat_autosave;
/* 返回 true 表示现在应保存 cur（x, y, w, h, maximized, has_position），保存成功后调 plat_autosave_mark_saved。 */
bool plat_autosave_step(plat_autosave *a, const int cur[6], double now_ms, double settle_ms);
void plat_autosave_mark_saved(plat_autosave *a, const int cur[6]);

/* ---------------- 网络变化签名（纯逻辑，macOS nw_path_monitor 与 Windows IP 变化通知用） ---------------- */

typedef struct plat_net_sig {
    int status;           /* 0 不可用、1 可用、2 需要连接（按需） */
    unsigned ifaces;      /* 位：1 Wi-Fi、2 有线、4 蜂窝、8 其他 */
    bool ipv4, ipv6, expensive, constrained;
    /* 细节散列（plat_net_hash）：macOS 为路径接口名与序号（按优先顺序）、网关、这些接口上的本机地址；
     * Windows 为已就绪的单播地址（接口序号 + 地址）与默认路由（接口序号 + 下一跳）。VPN 下换 Wi-Fi、DHCP 换 IP、
     * 有线 / 无线互切时类型位可能不变，靠它发现。 */
    uint64_t detail;
} plat_net_sig;
#define PLAT_NET_HASH_INIT 1469598103934665603ULL
uint64_t plat_net_hash(uint64_t h, const void *data, size_t n);   /* FNV-1a 64 累加 */
typedef struct plat_net_watch { plat_net_sig last; bool has_last; } plat_net_watch;
/* 记下新签名；第一次只记录不报告，之后与上次不同返回 true（应投递 PLAT_EV_NETWORK_CHANGED）。 */
bool plat_net_watch_update(plat_net_watch *w, const plat_net_sig *s);

/* 去抖（纯逻辑，Windows 网络通知用）：每次系统回调 touch；安静 quiet_ms 后、或从第一次回调起满 max_ms（持续抖动时
 * 也不无限推迟）到期。wait 返回还要等的毫秒数（<0 没有待处理，0 已到期）；take 到期时清除并返回 true。 */
typedef struct plat_debounce { bool pending; double first_ms, last_ms; } plat_debounce;
void plat_debounce_touch(plat_debounce *d, double now_ms);
double plat_debounce_wait(const plat_debounce *d, double now_ms, double quiet_ms, double max_ms);
bool plat_debounce_take(plat_debounce *d, double now_ms, double quiet_ms, double max_ms);

/* ---------------- 托盘图标与自绘菜单（022 T052：Windows 通知区域；T051b：macOS 菜单栏图标，见下；Linux 不支持） ----------------
 *
 * 左键单击（或键盘选中）托盘图标 = 恢复窗口并发 PLAT_EV_REOPEN（与点 Dock 图标同一事件）；右键弹出本程序自绘的菜单
 * （分层窗口 + 逐像素 alpha 圆角，不用系统菜单外观），点菜单项在 plat_poll 里回调 plat_on_tray_command。
 * 资源管理器重启（TaskbarCreated）后自动重新添加；DPI 变化后按新尺寸重绘图标。
 * 典型用法（Windows，界面层）：托盘就绪后再开 plat_set_close_keeps_running(true)，“退出”项回调里调 plat_quit()。 */
enum { PLAT_TRAY_ITEMS_MAX = 8, PLAT_TRAY_LABEL_MAX = 256 /* 字节，UTF-8 */, PLAT_TRAY_TIP_UNITS = 127 /* UTF-16 单位 */ };
typedef struct plat_tray_item {
    int id;             /* 菜单命令 id（> 0）；分隔线忽略 */
    const char *label;  /* 非空 UTF-8；分隔线忽略 */
    bool separator;
    bool disabled;      /* 灰显、不可点、键盘跳过 */
} plat_tray_item;
/* 菜单颜色（0xRRGGBBAA，与 v4 令牌同格式，alpha 忽略）；全为 0 时按 dark 用内置的 v4 浅 / 深色（bg_elevated、text、
 * text_tertiary、bg_hover、separator）。 */
typedef struct plat_menu_colors { uint32_t bg, text, text_disabled, hover, separator; } plat_menu_colors;
typedef struct plat_tray_desc {
    const char *tooltip;            /* 悬停提示（UTF-8，可空）；超过 127 个 UTF-16 单位时按字符边界截断 */
    bool unread;                    /* 图标右上角加未读红点 */
    bool dark;                      /* 菜单深色 */
    plat_menu_colors colors;
    const plat_tray_item *items;    /* 菜单项（右键菜单），0..PLAT_TRAY_ITEMS_MAX 项 */
    int n_items;
} plat_tray_desc;
enum { PLAT_TRAY_OK = 0, PLAT_TRAY_INVALID = 1, PLAT_TRAY_UNAVAILABLE = 2, PLAT_TRAY_FAILED = 3 };
/* 参数检查（纯逻辑）：项数、id > 0 且不重复、标签非空且是合法 UTF-8、不超过 PLAT_TRAY_LABEL_MAX、提示合法 UTF-8。 */
int plat_tray_validate(const plat_tray_desc *d);
/* 添加或更新托盘图标（界面线程）。参数复制保存。FAILED = 系统没接受（例如没有资源管理器的会话），会在 TaskbarCreated 时重试；
 * UNAVAILABLE = 本平台不支持。 */
int plat_tray_set(const plat_tray_desc *d);
void plat_tray_remove(void);
bool plat_tray_shown(void);   /* 图标当前确实在通知区域 */
/* 菜单项回调（界面线程，plat_poll 里发出）。传 NULL 取消。 */
void plat_on_tray_command(void (*cb)(int id, void *user), void *user);
/* 系统后端投递菜单命令（任意线程）；队列 16 条，满时丢最旧的。 */
void plat_tray_post_command(int id);
/* 菜单颜色：全为 0 时按 dark 取内置的 v4 浅 / 深色，否则原样（Windows 托盘菜单与 macOS 菜单栏菜单共用） */
plat_menu_colors plat_menu_colors_resolve(const plat_menu_colors *c, bool dark);

/* ---------------- macOS 菜单栏图标（022 T051b） ----------------
 * plat_tray_set 在 macOS 上是菜单栏右侧的状态图标（NSStatusItem，单色模板图标随菜单栏深浅变色，未读加红点）。
 * 单击（左右键都一样，同 macOS 习惯）在图标下方弹出本程序自绘的菜单（无边框面板 + 圆角，配色与尺寸同应用内菜单
 * 和 Windows 托盘菜单，不用 NSMenu 外观）；方向键 / 回车 / Esc 可操作，点菜单外面或切到别的程序时关闭。
 * 点菜单项经 plat_on_tray_command 回调（同 Windows）。悬停提示用 tooltip。 */

/* ---------------- 应用菜单（macOS 屏幕顶部菜单栏，022 T051b） ----------------
 * macOS 应用的基本菜单：应用菜单（关于、设置…、隐藏、隐藏其他、全部显示、退出）、编辑（撤销、重做、剪切、拷贝、粘贴、
 * 全选）、窗口（最小化、缩放、关闭窗口）。这是系统菜单栏本身（不是应用内弹出菜单），只能用系统外观。
 * - “关于”“设置…”经 plat_on_tray_command 回调 PLAT_MENU_ABOUT / PLAT_MENU_SETTINGS；
 * - “退出”（Cmd-Q）= plat_quit()（与托盘“退出”同一路径，保存位置后退出）；隐藏类走 NSApplication；
 * - 编辑菜单：用鼠标点菜单项时向主窗口发同样的 Cmd 组合键（Cmd-Z / Cmd-Shift-Z / X / C / V / A），由界面按快捷键处理；
 *   键盘按快捷键时 CUI 视图先收到，菜单不会重复触发。
 * 文案由界面层按当前语言传入（任一项为空则不改）；语言变了再调一次。Windows / Linux 返回 false。 */
enum { PLAT_MENU_ABOUT = 1001, PLAT_MENU_SETTINGS = 1002 };
typedef struct plat_app_menu_text {
    const char *about, *settings, *hide, *hide_others, *show_all, *quit;
    const char *edit, *undo, *redo, *cut, *copy, *paste, *select_all;
    const char *window, *minimize, *zoom, *close;
} plat_app_menu_text;
bool plat_app_menu_set(const plat_app_menu_text *t);

/* 自绘菜单的纯逻辑（Windows 托盘菜单使用，ui_tests 直接测）：尺寸与应用内菜单（ui/overlay.c）一致——上下内边距 6、
 * 行高 34、分隔 11、左右 14、宽 220–360、圆角 12（逻辑点，乘 scale 取整为物理像素）。 */
typedef struct plat_menu_geom {
    int w, h, n;
    int top[PLAT_TRAY_ITEMS_MAX], height[PLAT_TRAY_ITEMS_MAX];
    int pad_x, radius;
} plat_menu_geom;
/* text_w[i] 为第 i 项文字的物理像素宽（分隔线忽略）。 */
void plat_menu_measure(const plat_tray_item *items, int n, const int *text_w, float scale, plat_menu_geom *g);
/* (x, y) 为菜单内物理像素坐标；返回可点击项下标（非分隔、未禁用），否则 -1。 */
int plat_menu_hit(const plat_menu_geom *g, const plat_tray_item *items, int x, int y);
/* 键盘移动：从 cur 沿 dir（+1 / -1）找下一个可点击项，循环；cur < 0 时 +1 从头、-1 从尾开始。没有可点击项返回 -1。 */
int plat_menu_step(const plat_tray_item *items, int n, int cur, int dir);
/* 托盘菜单位置：优先在锚点（鼠标）上方、左边与锚点对齐；放不下则翻到下方 / 左侧，最后夹到工作区 work = {左, 上, 右, 下}。 */
void plat_menu_place(int ax, int ay, int w, int h, const int work[4], int *x, int *y);
/* 抗锯齿覆盖率（0–255，4×4 超采样）：像素 (px, py) 落在 w×h、圆角 r 的圆角矩形 / 圆心 (cx, cy) 半径 rad 的圆里的比例。 */
int plat_rrect_cover(int px, int py, int w, int h, int r);
int plat_disc_cover(int px, int py, float cx, float cy, float rad);
/* UTF-8 截断到不超过 max_units 个 UTF-16 单位（不拆字符）时保留的字节数；非法 UTF-8 返回 -1。 */
int plat_utf16_prefix(const char *utf8, int max_units);

/* ---------------- Windows Toast（纯逻辑，022 T052） ---------------- */

/* Toast XML（ToastGeneric：标题一行、正文、silent 时 <audio silent="true"/>）；转义 & < > " '，XML 1.0 不允许的控制字符换成
 * 空格。返回长度，cap 不够返回 -1。n 须已通过 plat_notify_post 的检查。 */
int plat_toast_xml(const plat_notification *n, char *out, size_t cap);
/* Toast 的 Tag / Group（系统限制 64 个字符）：任意长度字符串 → 16 位小写十六进制 FNV-1a 64；同输入同输出。 */
void plat_toast_tag(const char *s, char out[17]);
/* Windows NotificationSetting（0 Enabled、1 DisabledForApplication、2 DisabledForUser、3 DisabledByGroupPolicy、
 * 4 DisabledByManifest；< 0 取不到）→ PLAT_NOTIFY_AUTH_*：0 → AUTHORIZED；1–3 → DENIED；4 或取不到（未登记的 AUMID 读
 * Setting 返回 0x80070490）→ 未登记 AUMID 时 NOT_DETERMINED（request_auth 登记后再查），已登记时 UNAVAILABLE。 */
int plat_toast_auth_from_setting(int setting, bool registered);

/* ---------------- 应用身份（022 T060） ---------------- */

/* 三种编译版本的显示名与通知归属：在 plat_window_create 之前调用（Windows 的 AppUserModelID 在建窗口前设置）。
 * display_name：Windows Toast 发送者名（HKCU AUMID 登记的 DisplayName）；合法 UTF-8、非空、< 64 字节。
 * id_suffix：追加到 AUMID 末尾的 ".<后缀>"（"" / NULL 不加；只允许小写字母与数字，< 16 字节），三种版本各自登记，互不覆盖显示名。
 * 不合法返回 false 且不改。macOS 的通知发送者名来自 .app 的 CFBundleDisplayName（打包脚本按版本写入），这里不影响。 */
bool plat_set_app_identity(const char *display_name, const char *id_suffix);
const char *plat_app_display_name(void);   /* 默认 "Chatly" */
const char *plat_app_id_suffix(void);      /* 默认 "" */

/* ---------------- 测试辅助 ---------------- */

/* 立即分发已投递的事件与点击（plat_poll 内部也调用）；返回本次回调的事件位。 */
int plat_shell_dispatch(void);
/* 恢复初始状态（回调、后端、角标、待分发事件、关窗驻留开关、授权刷新节流），测试之间隔离用。 */
void plat_shell_test_reset(void);
/* 替换平台层单调时钟（毫秒；NULL 恢复系统时钟），授权刷新节流与位置自动保存用。 */
void plat_shell_test_set_clock(double (*now_ms)(void));

#ifdef __cplusplus
}
#endif
