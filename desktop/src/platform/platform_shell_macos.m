/* 平台系统集成 macOS 实现（022 T051，macOS 13+，只用 AppKit / UserNotifications / Network / notify(3)）。用 ARC 编译。
 *
 * - 系统通知：UNUserNotificationCenter。只有以 .app 包运行（有 Bundle ID）时才可用；裸可执行文件调用
 *   currentNotificationCenter 会抛异常，这里先判断，返回 PLAT_NOTIFY_AUTH_UNAVAILABLE。通知代理在 CUI 的
 *   finishLaunching 之前登记（plat__shell_prelaunch）。授权状态在启动时、程序变成活跃时（用户可能刚在系统设置里
 *   改了开关）、投递遇到 DENIED / NOT_DETERMINED（公共逻辑节流）时、系统拒收时刷新。
 * - Dock：dockTile.badgeLabel；requestUserAttention（用户正在看或无干扰模式下不做）。
 * - 睡眠唤醒：NSWorkspaceDidWakeNotification；网络变化：nw_path_monitor，按签名（含接口名与序号、网关、本机地址散列）
 *   比较去掉重复回调；monitor 带代次号，停止后旧 monitor 迟到的回调丢弃。
 * - 单实例激活通道：notify(3)（notify_register_dispatch / notify_post），不需要窗口与 run loop。
 * - 关窗驻留与 Dock 重开：给 CUI 的窗口 / 应用代理对象换成运行时派生子类（同 platform_macos.m 的无干扰窗口），
 *   覆盖 windowShouldClose: 与 applicationShouldHandleReopen:hasVisibleWindows:，其余行为不变。
 * - 退出：CUI 的 applicationShouldTerminate: 总是返回 NSTerminateCancel（让循环后的清理代码能跑），登出 / 关机时
 *   系统会提示“中断了注销”。NSTerminateLater 也不行：terminate: 会在 NSModalPanelRunLoopMode 里原地等回复，
 *   界面循环回不去（本机最小程序实测）。所以这里替换 kAEQuitApplication 的 Apple 事件处理：挂起事件、结束界面循环，
 *   plat_window_destroy 保存位置后（plat__shell_detach_window）回复成功，系统的登出流程不被取消。菜单 Cmd-Q 不经
 *   Apple 事件，仍走 CUI（取消 terminate: 并结束循环；用户主动退出没有“中断”问题）。 */
#import <Cocoa/Cocoa.h>
/* 只引 path_monitor：Network.h 汇总头里的 tcp_options.h 用了 SDK 27 新增的 anyappleos 可用性宏，zig 自带的 clang 不认识
 * （path_monitor.h 会带进 path.h / interface.h / endpoint.h，接口与网关枚举够用） */
#define __NW_INDIRECT__ 1   /* 同 Network.h：表明经汇总头的方式引入 */
#import <Network/path_monitor.h>
#import <UserNotifications/UserNotifications.h>
#import <objc/runtime.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <notify.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "platform.h"
#include "platform_shell_internal.h"

/* ---------------- 通知 ---------------- */

static int g_auth = PLAT_NOTIFY_AUTH_UNKNOWN;   /* 原子读写 */
static int g_has_bundle = -1;                   /* -1 未判断 */

static bool has_app_bundle(void) {
    if (g_has_bundle < 0) {
        @autoreleasepool {
            NSBundle *b = NSBundle.mainBundle;
            g_has_bundle = b.bundleIdentifier.length > 0 && [b.bundlePath.pathExtension isEqualToString:@"app"];
        }
    }
    return g_has_bundle == 1;
}

int plat__mac_notify_auth_from_status(long status) {
    switch (status) {
    case UNAuthorizationStatusNotDetermined: return PLAT_NOTIFY_AUTH_NOT_DETERMINED;
    case UNAuthorizationStatusDenied: return PLAT_NOTIFY_AUTH_DENIED;
    case UNAuthorizationStatusAuthorized: return PLAT_NOTIFY_AUTH_AUTHORIZED;
    case UNAuthorizationStatusProvisional: return PLAT_NOTIFY_AUTH_PROVISIONAL;
    default: return PLAT_NOTIFY_AUTH_DENIED;   /* 未知的新状态按不可发处理 */
    }
}

@interface ChatlyNotifyDelegate : NSObject <UNUserNotificationCenterDelegate>
@end
@implementation ChatlyNotifyDelegate
- (void)userNotificationCenter:(UNUserNotificationCenter *)center
       willPresentNotification:(UNNotification *)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))completionHandler {
    (void)center; (void)notification;
    /* 是否该提醒由界面层规则决定，交上来的都显示（前台也显示横幅） */
    completionHandler(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList |
                      UNNotificationPresentationOptionSound);
}
- (void)userNotificationCenter:(UNUserNotificationCenter *)center
    didReceiveNotificationResponse:(UNNotificationResponse *)response
             withCompletionHandler:(void (^)(void))completionHandler {
    (void)center;
    NSDictionary *info = response.notification.request.content.userInfo;
    NSString *nid = [info[@"chatly_id"] isKindOfClass:NSString.class] ? info[@"chatly_id"] : response.notification.request.identifier;
    NSString *thread = [info[@"chatly_thread"] isKindOfClass:NSString.class] ? info[@"chatly_thread"] : @"";
    plat_notify_post_click(nid.UTF8String, thread.UTF8String);
    completionHandler();
}
@end
static ChatlyNotifyDelegate *g_notify_delegate;

/* 通知代理须在 finishLaunching 之前登记（冷启动时点通知启动本程序，响应在启动完成时送达）；可重复调用。 */
static void install_notify_delegate(void) {
    if (!has_app_bundle()) return;
    @autoreleasepool {
        if (!g_notify_delegate) g_notify_delegate = [ChatlyNotifyDelegate new];
        UNUserNotificationCenter *c = UNUserNotificationCenter.currentNotificationCenter;
        if (c.delegate != g_notify_delegate) c.delegate = g_notify_delegate;
    }
}

void plat__shell_prelaunch(void) { install_notify_delegate(); }

static UNUserNotificationCenter *center(void) { return has_app_bundle() ? UNUserNotificationCenter.currentNotificationCenter : nil; }

static int sys_auth(void *user) {
    (void)user;
    if (!has_app_bundle()) return PLAT_NOTIFY_AUTH_UNAVAILABLE;
    return __atomic_load_n(&g_auth, __ATOMIC_SEQ_CST);
}

static void sys_refresh(void *user) {
    (void)user;
    UNUserNotificationCenter *c = center();
    if (!c) return;
    [c getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *s) {
        __atomic_store_n(&g_auth, plat__mac_notify_auth_from_status((long)s.authorizationStatus), __ATOMIC_SEQ_CST);
        plat_sys_post(PLAT_EV_NOTIFY_AUTH_CHANGED);
    }];
}

static void sys_request(void *user) {
    UNUserNotificationCenter *c = center();
    if (!c) return;
    [c requestAuthorizationWithOptions:UNAuthorizationOptionAlert | UNAuthorizationOptionSound | UNAuthorizationOptionBadge
                     completionHandler:^(BOOL granted, NSError *error) {
                         (void)granted; (void)error;
                         sys_refresh(user);
                     }];
}

static NSString *ns(const char *s) { return s ? ([NSString stringWithUTF8String:s] ?: @"") : @""; }

static bool sys_post(const plat_notification *n, void *user) {
    (void)user;
    UNUserNotificationCenter *c = center();
    if (!c) return false;
    @autoreleasepool {
        UNMutableNotificationContent *content = [UNMutableNotificationContent new];
        content.title = ns(n->title);
        content.body = ns(n->body);
        content.threadIdentifier = n->thread && *n->thread ? ns(n->thread) : @"chatly";
        content.userInfo = @{ @"chatly_id" : ns(n->id), @"chatly_thread" : ns(n->thread) };
        if (!n->silent) content.sound = UNNotificationSound.defaultSound;
        UNNotificationRequest *req = [UNNotificationRequest requestWithIdentifier:ns(n->id) content:content trigger:nil];
        /* 提交是异步的；系统拒收（如授权刚被收回）时只刷新授权状态，界面下次会拿到 DENIED */
        [c addNotificationRequest:req withCompletionHandler:^(NSError *error) {
            if (error) sys_refresh(NULL);
        }];
    }
    return true;
}

static void sys_remove_all(void *user) {
    (void)user;
    UNUserNotificationCenter *c = center();
    [c removeAllDeliveredNotifications];
    [c removeAllPendingNotificationRequests];
}

/* ---------------- 角标、注意与前台判断 ---------------- */

static NSWindow *g_win;
static bool g_hidden;

static void set_badge(const char *text) {
    if (!NSApp) return;
    @autoreleasepool {
        NSApp.dockTile.badgeLabel = text && *text ? ns(text) : nil;
    }
}

bool plat_test_badge_label(char *out, size_t cap) {
    if (!out || cap == 0 || !NSApp) return false;
    @autoreleasepool {
        const char *s = NSApp.dockTile.badgeLabel.UTF8String;
        snprintf(out, cap, "%s", s ? s : "");
    }
    return true;
}

bool plat_app_active(void) {
    if (!NSApp) return false;
    plat_activity a;
    memset(&a, 0, sizeof a);
    @autoreleasepool {
        a.has_window = g_win != nil;
        a.app_active = NSApp.isActive;
        a.app_hidden = NSApp.isHidden;
        a.window_visible = g_win && !g_hidden && g_win.isVisible;
        a.window_minimized = g_win && g_win.isMiniaturized;
        /* 本程序的模态对话框（选文件等）在前也算在看 */
        a.window_key = g_win && (g_win.isKeyWindow || NSApp.modalWindow != nil);
    }
    return plat_activity_foreground(&a);
}

int plat_request_attention(bool critical) {
    if (!NSApp) return PLAT_ATTENTION_UNAVAILABLE;
    if (plat_no_disturb()) return PLAT_ATTENTION_SKIPPED_ACTIVE;
    if (plat_app_active()) return PLAT_ATTENTION_SKIPPED_ACTIVE;
    /* 程序仍活跃但窗口已隐藏 / 最小化时 AppKit 会忽略本调用（见头文件），照常调用无害 */
    [NSApp requestUserAttention:critical ? NSCriticalRequest : NSInformationalRequest];
    return PLAT_ATTENTION_REQUESTED;
}

/* ---------------- 睡眠唤醒与网络 ---------------- */

static id g_wake_observer, g_active_observer;
static long g_active_refreshes;   /* 变成活跃时的授权刷新次数（测试用） */
static nw_path_monitor_t g_monitor;
static dispatch_queue_t g_net_queue;
static plat_net_watch g_net;   /* 只在 g_net_queue 上读写 */
static unsigned g_net_gen;     /* monitor 代次，只在 g_net_queue 上读写；每次 start / stop 加一，旧代次的回调丢弃 */
static long g_net_updates;     /* 收到的路径回调次数（测试用） */
static bool g_started;

long plat__mac_net_updates(void) { return __atomic_load_n(&g_net_updates, __ATOMIC_SEQ_CST); }
long plat__mac_active_refreshes(void) { return __atomic_load_n(&g_active_refreshes, __ATOMIC_SEQ_CST); }

static dispatch_queue_t net_queue(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{ g_net_queue = dispatch_queue_create("com.redcode.chatly.net", DISPATCH_QUEUE_SERIAL); });
    return g_net_queue;
}

/* 在 g_net_queue 上：比较签名并投递；代次不符（已停止的 monitor 迟到的回调）丢弃 */
static bool net_deliver(unsigned gen, const plat_net_sig *sig) {
    if (gen != g_net_gen) return false;
    bool changed = plat_net_watch_update(&g_net, sig);
    if (changed) plat_sys_post(PLAT_EV_NETWORK_CHANGED);
    return changed;
}

unsigned plat__mac_net_gen(void) {
    __block unsigned g = 0;
    dispatch_sync(net_queue(), ^{ g = g_net_gen; });
    return g;
}

bool plat__mac_net_deliver_gen(unsigned gen, const plat_net_sig *sig) {
    plat_net_sig s = *sig;
    __block bool r = false;
    dispatch_sync(net_queue(), ^{ r = net_deliver(gen, &s); });
    return r;
}

/* 本机地址散列：只取 names 里的接口，跳过 IPv6 链路本地地址；与枚举顺序无关。getifaddrs 只读本机接口表。 */
static uint64_t iface_addrs_hash(char names[][IF_NAMESIZE], int n) {
    struct ifaddrs *list = NULL;
    if (n == 0 || getifaddrs(&list) != 0) return 0;
    uint64_t sum = 0, x = 0;
    for (struct ifaddrs *i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || !i->ifa_name) continue;
        bool want = false;
        for (int k = 0; k < n && !want; k++) want = strcmp(names[k], i->ifa_name) == 0;
        if (!want) continue;
        uint64_t h = plat_net_hash(PLAT_NET_HASH_INIT, i->ifa_name, strlen(i->ifa_name));
        if (i->ifa_addr->sa_family == AF_INET) {
            const struct sockaddr_in *a = (const struct sockaddr_in *)(const void *)i->ifa_addr;
            h = plat_net_hash(h, &a->sin_addr, sizeof a->sin_addr);
        } else if (i->ifa_addr->sa_family == AF_INET6) {
            const struct sockaddr_in6 *a = (const struct sockaddr_in6 *)(const void *)i->ifa_addr;
            if (IN6_IS_ADDR_LINKLOCAL(&a->sin6_addr)) continue;
            h = plat_net_hash(h, &a->sin6_addr, sizeof a->sin6_addr);
        } else {
            continue;
        }
        sum += h;
        x ^= h;
    }
    freeifaddrs(list);
    return sum ^ (x * 1099511628211ULL);
}

static plat_net_sig path_sig(nw_path_t p) {
    plat_net_sig s;
    memset(&s, 0, sizeof s);
    switch (nw_path_get_status(p)) {
    case nw_path_status_satisfied: s.status = 1; break;
    case nw_path_status_satisfiable: s.status = 2; break;
    default: s.status = 0; break;
    }
    if (nw_path_uses_interface_type(p, nw_interface_type_wifi)) s.ifaces |= 1;
    if (nw_path_uses_interface_type(p, nw_interface_type_wired)) s.ifaces |= 2;
    if (nw_path_uses_interface_type(p, nw_interface_type_cellular)) s.ifaces |= 4;
    if (nw_path_uses_interface_type(p, nw_interface_type_other)) s.ifaces |= 8;
    s.ipv4 = nw_path_has_ipv4(p);
    s.ipv6 = nw_path_has_ipv6(p);
    s.expensive = nw_path_is_expensive(p);
    s.constrained = nw_path_is_constrained(p);
    /* 细节：接口名与序号（按路径优先顺序，VPN 隧道在前）、网关、这些接口上的本机地址 */
    __block uint64_t h = PLAT_NET_HASH_INIT;
    __block struct { char v[16][IF_NAMESIZE]; } names;   /* 块里不能直接引用数组 */
    __block int n = 0;
    nw_path_enumerate_interfaces(p, ^bool(nw_interface_t itf) {
        const char *name = nw_interface_get_name(itf);
        uint32_t index = nw_interface_get_index(itf);
        if (name) {
            h = plat_net_hash(h, name, strlen(name) + 1);
            if (n < 16) { snprintf(names.v[n], IF_NAMESIZE, "%s", name); n++; }
        }
        h = plat_net_hash(h, &index, sizeof index);
        return true;
    });
    h = plat_net_hash(h, "|gw", 3);
    nw_path_enumerate_gateways(p, ^bool(nw_endpoint_t gw) {
        char *a = nw_endpoint_copy_address_string(gw);
        if (a) { h = plat_net_hash(h, a, strlen(a) + 1); free(a); }
        return true;
    });
    uint64_t addrs = iface_addrs_hash(names.v, n);
    s.detail = plat_net_hash(h, &addrs, sizeof addrs);
    return s;
}

static void restore_window(void) { (void)plat_window_show(); }

void plat_shell_start(void) {
    static const plat_shell_hooks hooks = { plat_wake, restore_window, set_badge };
    plat__shell_set_hooks(&hooks);
    static const plat_notify_backend sys = { sys_auth, sys_refresh, sys_request, sys_post, sys_remove_all, NULL };
    plat__shell_set_system_backend(&sys);
    if (g_started) return;
    g_started = true;
    @autoreleasepool {
        if (has_app_bundle()) {
            install_notify_delegate();   /* 开窗口的程序已在 plat__shell_prelaunch 登记；无窗口程序在这里 */
            sys_refresh(NULL);
        }
        g_wake_observer = [NSWorkspace.sharedWorkspace.notificationCenter
            addObserverForName:NSWorkspaceDidWakeNotification object:nil queue:nil
                    usingBlock:^(NSNotification *n) { (void)n; plat_sys_post(PLAT_EV_RESUMED); }];
        /* 用户在系统设置里开 / 关通知后切回本程序：重新查询授权（异步，完成后发 NOTIFY_AUTH_CHANGED） */
        g_active_observer = [NSNotificationCenter.defaultCenter
            addObserverForName:NSApplicationDidBecomeActiveNotification object:nil queue:nil
                    usingBlock:^(NSNotification *n) {
                        (void)n;
                        __atomic_add_fetch(&g_active_refreshes, 1, __ATOMIC_SEQ_CST);
                        sys_refresh(NULL);
                    }];
        __block unsigned gen = 0;
        dispatch_sync(net_queue(), ^{
            memset(&g_net, 0, sizeof g_net);   /* 重新开始：第一次回调只记录 */
            gen = ++g_net_gen;
        });
        g_monitor = nw_path_monitor_create();
        nw_path_monitor_set_queue(g_monitor, net_queue());
        nw_path_monitor_set_update_handler(g_monitor, ^(nw_path_t path) {
            __atomic_add_fetch(&g_net_updates, 1, __ATOMIC_SEQ_CST);
            plat_net_sig sig = path_sig(path);
            (void)net_deliver(gen, &sig);
        });
        nw_path_monitor_start(g_monitor);
    }
}

void plat_shell_stop(void) {
    if (!g_started) return;
    g_started = false;
    @autoreleasepool {
        if (g_wake_observer) [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:g_wake_observer];
        g_wake_observer = nil;
        if (g_active_observer) [NSNotificationCenter.defaultCenter removeObserver:g_active_observer];
        g_active_observer = nil;
        if (g_monitor) nw_path_monitor_cancel(g_monitor);
        g_monitor = nil;
        dispatch_sync(net_queue(), ^{ g_net_gen++; });   /* 已排队的旧回调作废 */
    }
}

/* 测试用：网络签名注入走与 nw_path_monitor 回调相同的队列与比较（当前代次） */
void plat__mac_net_inject(const plat_net_sig *sig) {
    plat_net_sig s = *sig;
    dispatch_sync(net_queue(), ^{ (void)net_deliver(g_net_gen, &s); });
}

/* ---------------- 单实例激活通道 ---------------- */

static int g_notify_token = NOTIFY_TOKEN_INVALID;

bool plat__instance_listen(const char *channel) {
    if (g_notify_token != NOTIFY_TOKEN_INVALID) return true;
    dispatch_queue_t q = dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0);
    uint32_t r = notify_register_dispatch(channel, &g_notify_token, q, ^(int token) {
        (void)token;
        plat_sys_post(PLAT_EV_ACTIVATE_REQUEST);
    });
    if (r != NOTIFY_STATUS_OK) g_notify_token = NOTIFY_TOKEN_INVALID;
    return r == NOTIFY_STATUS_OK;
}

void plat__instance_unlisten(void) {
    if (g_notify_token != NOTIFY_TOKEN_INVALID) notify_cancel(g_notify_token);
    g_notify_token = NOTIFY_TOKEN_INVALID;
}

bool plat__instance_signal(const char *channel) { return notify_post(channel) == NOTIFY_STATUS_OK; }

/* ---------------- 关窗驻留与 Dock 重开 ---------------- */

static id g_hooked;   /* 换过类的代理对象 */

/* 安装时的基类：从对象当前类往上找我们派生的 ChatlyCloseHook_ 子类，取其父类。之后别人再换类（如 KVO）时，
 * 不会把我们自己的子类当成基类而递归。 */
static Class hook_base(id self) {
    for (Class c = object_getClass(self); c; c = class_getSuperclass(c))
        if (strncmp(class_getName(c), "ChatlyCloseHook_", 16) == 0) return class_getSuperclass(c);
    return Nil;
}

static BOOL hook_should_close(id self, SEL cmd, NSWindow *w) {
    if (plat_close_keeps_running()) {
        if (w == g_win) plat_window_hide();
        else [w orderOut:nil];
        return NO;
    }
    Class base = hook_base(self);
    if (!base || !class_respondsToSelector(base, cmd)) return YES;   /* 基类没实现：同 AppKit 默认（允许关闭） */
    BOOL (*orig)(id, SEL, NSWindow *) = (BOOL(*)(id, SEL, NSWindow *))class_getMethodImplementation(base, cmd);
    return orig(self, cmd, w);
}

static BOOL hook_reopen(id self, SEL cmd, NSApplication *app, BOOL visible) {
    (void)self; (void)cmd; (void)app; (void)visible;
    plat_sys_post(PLAT_EV_REOPEN);   /* 下一次 plat_poll 先恢复窗口再回调 */
    return NO;                       /* 已处理，AppKit 不再做默认动作 */
}

bool plat__mac_install_close_hook(void *obj) {
    id d = (__bridge id)obj;
    if (!d) return false;
    Class base = object_getClass(d);
    if (hook_base(d)) return true;   /* 已装过（含装过后又被别人换类） */
    NSString *name = [NSString stringWithFormat:@"ChatlyCloseHook_%s", class_getName(base)];
    Class sub = NSClassFromString(name);
    if (!sub) {
        sub = objc_allocateClassPair(base, name.UTF8String, 0);
        if (!sub) return false;
        class_addMethod(sub, @selector(windowShouldClose:), (IMP)hook_should_close, "c@:@");
        class_addMethod(sub, @selector(applicationShouldHandleReopen:hasVisibleWindows:), (IMP)hook_reopen, "c@:@c");
        objc_registerClassPair(sub);
    }
    object_setClass(d, sub);
    return true;
}

void plat__mac_remove_close_hook(void *obj) {
    id d = (__bridge id)obj;
    Class c = d ? object_getClass(d) : Nil;
    if (c && strncmp(class_getName(c), "ChatlyCloseHook_", 16) == 0) object_setClass(d, class_getSuperclass(c));
}

/* ---------------- 退出 Apple 事件（登出 / 关机 / 重启 / Dock“退出”） ---------------- */

@interface ChatlyQuitHandler : NSObject
- (void)handleQuit:(NSAppleEventDescriptor *)event withReply:(NSAppleEventDescriptor *)reply;
@end
static ChatlyQuitHandler *g_quit_handler;
static NSAppleEventManagerSuspensionID g_quit_suspension;   /* 挂起中的退出事件，NULL = 没有 */
static long g_quit_requests;
static void (*g_quit_target)(void);                         /* 测试替换（NULL = plat_quit） */

void plat__mac_set_quit_target(void (*fn)(void)) { g_quit_target = fn; }

@implementation ChatlyQuitHandler
- (void)handleQuit:(NSAppleEventDescriptor *)event withReply:(NSAppleEventDescriptor *)reply {
    (void)event; (void)reply;
    g_quit_requests++;
    if (!g_win && !g_quit_target) {   /* 没有界面循环可结束（窗口已销毁）：交给 AppKit 默认退出 */
        [NSApp terminate:nil];
        return;
    }
    /* 挂起本事件（发送方——登出时是 loginwindow——等回复），结束界面循环；plat_window_destroy 保存位置后回复成功。
     * 已有挂起的（重复的退出事件）直接回复，不重复挂起。 */
    if (!g_quit_suspension) g_quit_suspension = [NSAppleEventManager.sharedAppleEventManager suspendCurrentAppleEvent];
    if (g_quit_target) g_quit_target();
    else plat_quit();
    plat_wake();
}
@end

static void install_quit_handler(void) {
    if (!g_quit_handler) g_quit_handler = [ChatlyQuitHandler new];
    /* 须在 finishLaunching（CUI 创建窗口时）之后登记，否则会被 AppKit 自己的处理覆盖 */
    [NSAppleEventManager.sharedAppleEventManager setEventHandler:g_quit_handler
                                                     andSelector:@selector(handleQuit:withReply:)
                                                   forEventClass:kCoreEventClass
                                                      andEventID:kAEQuitApplication];
}

/* 回复挂起的退出事件（成功，无错误），系统继续登出流程；进程随后正常退出 */
static void quit_reply(void) {
    if (!g_quit_suspension) return;
    NSAppleEventManagerSuspensionID sid = g_quit_suspension;
    g_quit_suspension = NULL;
    [NSAppleEventManager.sharedAppleEventManager resumeWithSuspensionID:sid];
}

void plat__mac_install_quit_handler(void) { install_quit_handler(); }
void plat__mac_quit_reply(void) { quit_reply(); }
bool plat__mac_quit_handler_installed(void) { return g_quit_handler != nil; }
bool plat__mac_quit_pending(void) { return g_quit_suspension != NULL; }
long plat__mac_quit_requests(void) { return g_quit_requests; }

/* ---------------- 窗口 ---------------- */

void plat__shell_attach_window(void *native_window) {
    @autoreleasepool {
        g_win = (__bridge NSWindow *)native_window;
        g_hidden = false;
        install_quit_handler();
        id d = g_win.delegate;
        if (!d || !plat__mac_install_close_hook((__bridge void *)d)) return;
        g_hooked = d;
        /* 重新设置代理，让 AppKit 重新检查代理响应的方法（新加的 reopen） */
        if (NSApp.delegate == d) {
            NSApp.delegate = nil;
            NSApp.delegate = d;
        }
    }
}

void plat__shell_detach_window(void) {
    @autoreleasepool {
        quit_reply();   /* plat_window_destroy 已保存位置 */
        if (g_hooked) plat__mac_remove_close_hook((__bridge void *)g_hooked);
        g_hooked = nil;
        g_win = nil;
        g_hidden = false;
    }
}

bool plat_window_hide(void) {
    if (!g_win) return false;
    if (g_hidden) return true;
    plat_window_save_state(NULL);   /* 隐藏期间可能被强退：先记下位置 */
    [g_win orderOut:nil];
    g_hidden = true;
    plat_sys_post(PLAT_EV_WINDOW_HIDDEN);
    return true;
}

bool plat_window_show(void) {
    if (!g_win) return false;
    bool was_hidden = g_hidden;
    if (plat_no_disturb()) {
        [g_win orderBack:nil];   /* 无干扰模式：不激活、不抢焦点 */
    } else {
        if (g_win.isMiniaturized) [g_win deminiaturize:nil];
        [g_win makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
    }
    g_hidden = false;
    if (was_hidden) plat_sys_post(PLAT_EV_WINDOW_SHOWN);
    return true;
}

bool plat_window_hidden(void) { return g_hidden; }

bool plat_open_new_instance(void) {
    @autoreleasepool {
        NSString *path = has_app_bundle() ? NSBundle.mainBundle.bundlePath : NSBundle.mainBundle.executablePath;
        if (!path.length) return false;
        NSTask *task = [NSTask new];
        if (has_app_bundle()) {
            task.executableURL = [NSURL fileURLWithPath:@"/usr/bin/open"];
            task.arguments = @[ @"-n", path ];
        } else {
            task.executableURL = [NSURL fileURLWithPath:path];
        }
        NSError *err = nil;
        return [task launchAndReturnError:&err];
    }
}

/* 菜单栏图标与应用菜单在 platform_menu_macos.m（022 T051b）；编辑菜单向主窗口发快捷键用 */
void *plat__mac_main_window(void) { return (__bridge void *)g_win; }
