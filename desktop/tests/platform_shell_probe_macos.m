/* 平台系统集成 macOS 探针（022 T051）。不创建窗口、不激活、不发真实通知、不弹授权框；进程用 Accessory 策略（不进 Dock）。
 *
 *   platform_shell_probe nowindow <临时目录>   本机可跑：系统事件注入（NSWorkspaceDidWake 通知、网络签名经 nw 队列）、
 *                                              nw_path_monitor 首次回调、通知授权映射与裸可执行文件下的不可用分支、
 *                                              Accessory 进程的 Dock 角标读回、请求注意、单实例（子进程副实例 → notify(3)
 *                                              激活通道 → 主实例收到 ACTIVATE_REQUEST；停止监听后显式发信号收不到）、
 *                                              变成活跃时刷新授权（投递 NSApplicationDidBecomeActiveNotification）、
 *                                              网络 monitor 代次、退出 Apple 事件（发给本进程，kCurrentProcess）挂起与回复、
 *                                              关窗 / Dock 重开钩子（假代理对象，含钩子之上再被换类）、
 *                                              应用菜单（项与快捷键、关于 / 设置命令、编辑菜单发 Cmd 组合键给假响应者）、
 *                                              菜单栏图标离屏模式（不建 NSStatusItem）：自绘菜单与图标渲染到临时目录 PNG 检查。
 *   platform_shell_probe bundle                在 .app 包内运行：只读一次 UNUserNotificationCenter 授权状态（不申请、不投递）。
 *   platform_shell_probe secondary <锁文件>     单实例子进程（由 nowindow 启动）。
 *
 * 输出每项“通过/失败”，最后一行 JSON 汇总；退出码 0 = 全部通过。 */
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "platform/platform.h"
#include "platform/platform_shell_internal.h"

extern char **environ;

static int g_pass, g_fail;
#define EXPECT(cond, name)                                                         \
    do {                                                                           \
        if (cond) { g_pass++; printf("通过 %s\n", name); }                          \
        else { g_fail++; printf("失败 %s（%s:%d）\n", name, __FILE__, __LINE__); } \
        fflush(stdout);                                                            \
    } while (0)

static int g_events;
static void on_ev(int ev, void *user) { (void)user; g_events |= ev; }

/* 等事件到达（最多 ms 毫秒），返回期间分发到的事件位 */
static int wait_events(int want, int ms) {
    int got = 0;
    for (int i = 0; i < ms / 10; i++) {
        g_events = 0;
        plat_shell_dispatch();
        got |= g_events;
        if ((got & want) == want) break;
        usleep(10000);
    }
    return got;
}

@interface FakeCuiDelegate : NSObject
@property int closeCalls;
@end
@implementation FakeCuiDelegate
- (BOOL)windowShouldClose:(id)w { (void)w; self.closeCalls++; return NO; }
@end

static void test_events(void) {
    plat_on_system_event(on_ev, NULL);
    /* 睡眠唤醒：向 NSWorkspace 通知中心投递与系统相同的通知，走真实的观察者 */
    [NSWorkspace.sharedWorkspace.notificationCenter postNotificationName:NSWorkspaceDidWakeNotification
                                                                  object:NSWorkspace.sharedWorkspace];
    int got = wait_events(PLAT_EV_RESUMED, 500);
    EXPECT(got & PLAT_EV_RESUMED, "唤醒通知 → PLAT_EV_RESUMED");
    EXPECT(plat_sys_event_ws_reason(PLAT_EV_RESUMED) == 1, "RESUMED → CC_WS_NOW_RESUMED");

    /* 网络：nw_path_monitor 的首次回调只记录，不报告变化 */
    for (int i = 0; i < 300 && plat__mac_net_updates() < 1; i++) usleep(10000);
    EXPECT(plat__mac_net_updates() >= 1, "nw_path_monitor 首次回调到达");
    got = wait_events(PLAT_EV_NETWORK_CHANGED, 200);
    EXPECT(!(got & PLAT_EV_NETWORK_CHANGED), "首次路径回调不算网络变化");
    /* 注入一个必然不同的签名（不可用 + 无接口），再注入同一签名 */
    plat_net_sig off = { 0, 0, false, false, false, false };
    plat__mac_net_inject(&off);
    got = wait_events(PLAT_EV_NETWORK_CHANGED, 500);
    EXPECT(got & PLAT_EV_NETWORK_CHANGED, "签名变化 → PLAT_EV_NETWORK_CHANGED");
    plat__mac_net_inject(&off);
    got = wait_events(PLAT_EV_NETWORK_CHANGED, 200);
    EXPECT(!(got & PLAT_EV_NETWORK_CHANGED), "相同签名不重复报告");
    EXPECT(plat_sys_event_ws_reason(PLAT_EV_NETWORK_CHANGED) == 2, "NETWORK_CHANGED → CC_WS_NOW_NETWORK");

    /* 只有细节散列不同（接口名 / 网关 / 本机地址变了，类型位不变）也报告 */
    plat_net_sig d1 = { 1, 1, true, false, false, false, 111 }, d2 = d1;
    d2.detail = 222;
    plat__mac_net_inject(&d1);
    wait_events(PLAT_EV_NETWORK_CHANGED, 100);
    plat__mac_net_inject(&d2);
    got = wait_events(PLAT_EV_NETWORK_CHANGED, 500);
    EXPECT(got & PLAT_EV_NETWORK_CHANGED, "只有细节散列变化 → PLAT_EV_NETWORK_CHANGED");

    /* monitor 代次：旧代次（已停止的 monitor）迟到的回调丢弃 */
    unsigned gen = plat__mac_net_gen();
    EXPECT(!plat__mac_net_deliver_gen(gen - 1, &d1), "旧代次回调被丢弃");
    got = wait_events(PLAT_EV_NETWORK_CHANGED, 150);
    EXPECT(!(got & PLAT_EV_NETWORK_CHANGED), "旧代次回调不投递事件");
    EXPECT(plat__mac_net_deliver_gen(gen, &d1), "当前代次回调照常比较");
    wait_events(PLAT_EV_NETWORK_CHANGED, 100);
}

static void test_became_active(void) {
    /* 用户在系统设置里改了通知开关后切回：程序变成活跃时重新查询授权（裸可执行文件里查询本身不触达系统） */
    long before = plat__mac_active_refreshes();
    [NSNotificationCenter.defaultCenter postNotificationName:NSApplicationDidBecomeActiveNotification object:NSApp];
    EXPECT(plat__mac_active_refreshes() == before + 1, "变成活跃 → 刷新通知授权");
    EXPECT(plat_notify_auth() == PLAT_NOTIFY_AUTH_UNAVAILABLE, "无包时刷新后仍为 unavailable");
}

static int g_quit_calls;
static void fake_quit(void) { g_quit_calls++; }

static void test_quit_event(void) {
    /* 退出 Apple 事件（登出 / 关机时 loginwindow 发的同一种）：发给本进程（kCurrentProcess，进程内直接分发，
     * 不经 System Events、不需要自动化授权）。处理应挂起事件、结束界面循环（这里换成计数），不调用 terminate:。 */
    [NSApp finishLaunching];   /* AppKit 在此登记自己的 Apple 事件处理；平台层须在之后登记才生效（同 CUI） */
    plat__mac_set_quit_target(fake_quit);
    plat__mac_install_quit_handler();
    EXPECT(plat__mac_quit_handler_installed(), "退出事件处理已登记");
    ProcessSerialNumber psn = { 0, kCurrentProcess };
    NSAppleEventDescriptor *target = [NSAppleEventDescriptor descriptorWithDescriptorType:typeProcessSerialNumber bytes:&psn
                                                                                  length:sizeof psn];
    NSAppleEventDescriptor *ev = [NSAppleEventDescriptor appleEventWithEventClass:kCoreEventClass eventID:kAEQuitApplication
                                                                 targetDescriptor:target returnID:kAutoGenerateReturnID
                                                                    transactionID:kAnyTransactionID];
    long before = plat__mac_quit_requests();
    (void)AESendMessage(ev.aeDesc, NULL, kAENoReply, kAEDefaultTimeout);   /* 事件被挂起，返回超时码属正常 */
    EXPECT(plat__mac_quit_requests() == before + 1, "退出事件到达平台层处理（未被 AppKit 默认处理退出进程）");
    EXPECT(g_quit_calls == 1, "退出事件 → 结束界面循环");
    EXPECT(plat__mac_quit_pending(), "退出事件已挂起（等保存位置后回复）");
    /* 重复的退出事件：不重复挂起 */
    (void)AESendMessage(ev.aeDesc, NULL, kAENoReply, kAEDefaultTimeout);
    EXPECT(g_quit_calls == 2 && plat__mac_quit_pending(), "重复退出事件：再次结束循环，仍只挂起一个");
    plat__mac_quit_reply();
    EXPECT(!plat__mac_quit_pending(), "回复后不再挂起");
    plat__mac_quit_reply();   /* 没有挂起的：无操作 */
    plat__mac_set_quit_target(NULL);
}

static void test_notify(void) {
    EXPECT(plat__mac_notify_auth_from_status(0) == PLAT_NOTIFY_AUTH_NOT_DETERMINED, "授权映射 notDetermined");
    EXPECT(plat__mac_notify_auth_from_status(1) == PLAT_NOTIFY_AUTH_DENIED, "授权映射 denied");
    EXPECT(plat__mac_notify_auth_from_status(2) == PLAT_NOTIFY_AUTH_AUTHORIZED, "授权映射 authorized");
    EXPECT(plat__mac_notify_auth_from_status(3) == PLAT_NOTIFY_AUTH_PROVISIONAL, "授权映射 provisional");
    EXPECT(plat__mac_notify_auth_from_status(99) == PLAT_NOTIFY_AUTH_DENIED, "未知状态按不可发");
    /* 裸可执行文件（没有 .app 包）：不碰 UNUserNotificationCenter，报告不可用 */
    EXPECT(NSBundle.mainBundle.bundleIdentifier.length == 0, "探针以裸可执行文件运行");
    EXPECT(plat_notify_auth() == PLAT_NOTIFY_AUTH_UNAVAILABLE, "无包时授权 = unavailable");
    plat_notification n = { .id = "t051-probe", .title = "探针", .body = "不应投递" };
    EXPECT(plat_notify_post(&n) == PLAT_NOTIFY_UNAVAILABLE, "无包时投递返回 UNAVAILABLE");
    plat_notify_request_auth();   /* 不可用时什么都不做（不弹框） */
    plat_notify_refresh_auth();
    plat_notify_remove_all();
    EXPECT(plat_notify_auth() == PLAT_NOTIFY_AUTH_UNAVAILABLE, "申请 / 刷新后仍为 unavailable（未触达系统）");
}

static void test_dock(void) {
    char t[16];
    bool accessory = NSApp.activationPolicy == NSApplicationActivationPolicyAccessory;
    EXPECT(accessory, "Accessory 策略（不进 Dock）");
    if (!accessory) return;   /* 不在 Dock 上留角标 */
    plat_badge_set_count(5);
    EXPECT(plat_test_badge_label(t, sizeof t) && strcmp(t, "5") == 0, "Dock 角标 5");
    plat_badge_set_count(150);
    EXPECT(plat_test_badge_label(t, sizeof t) && strcmp(t, "99+") == 0, "Dock 角标 99+");
    plat_badge_set_count(0);
    EXPECT(plat_test_badge_label(t, sizeof t) && t[0] == 0, "Dock 角标清除");
    EXPECT(!NSApp.isActive && !plat_app_active(), "探针未激活");
    EXPECT(plat_request_attention(false) == PLAT_ATTENTION_REQUESTED, "不在前台时请求注意");
}

static void test_single_instance(const char *self, const char *dir) {
    char lock[1024];
    snprintf(lock, sizeof lock, "%s/instance.lock", dir);
    EXPECT(plat_single_instance_begin(lock) == PLAT_INSTANCE_PRIMARY, "主实例取得锁");
    EXPECT(plat_single_instance_begin(lock) == PLAT_INSTANCE_PRIMARY, "重复 begin 仍为主实例");
    /* 子进程（另一个“启动”）：拿不到锁 → 发激活请求 → 退出码 0 */
    pid_t pid;
    char *argv[] = { (char *)self, "secondary", lock, NULL };
    int st = -1;
    bool spawned = posix_spawn(&pid, self, NULL, NULL, argv, environ) == 0;
    if (spawned) waitpid(pid, &st, 0);
    EXPECT(spawned && WIFEXITED(st) && WEXITSTATUS(st) == 0, "副实例检测到已有实例并发出激活请求");
    int got = wait_events(PLAT_EV_ACTIVATE_REQUEST, 2000);
    EXPECT(got & PLAT_EV_ACTIVATE_REQUEST, "主实例收到 PLAT_EV_ACTIVATE_REQUEST");
    plat_single_instance_end();
    /* 释放后子进程成为主实例 */
    if (posix_spawn(&pid, self, NULL, NULL, (char *[]){ (char *)self, "secondary-expect-primary", lock, NULL }, environ) == 0)
        waitpid(pid, &st, 0);
    EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0, "主实例退出后新进程成为主实例");
    /* 停止监听后显式向同一通道发信号（上面的子进程成了主实例，并没有发信号，不能证明这一点） */
    char channel[96];
    EXPECT(plat_instance_channel(lock, channel, sizeof channel), "激活通道名");
    EXPECT(plat__instance_signal(channel), "停止监听后仍可向通道发信号");
    got = wait_events(PLAT_EV_ACTIVATE_REQUEST, 500);
    EXPECT(!(got & PLAT_EV_ACTIVATE_REQUEST), "停止监听后不再收到激活请求");
    /* 对照：重新监听后同样的信号能收到（排除通道名或等待时间的问题） */
    EXPECT(plat_single_instance_begin(lock) == PLAT_INSTANCE_PRIMARY, "重新取得锁并监听");
    EXPECT(plat__instance_signal(channel), "向通道发信号");
    got = wait_events(PLAT_EV_ACTIVATE_REQUEST, 2000);
    EXPECT(got & PLAT_EV_ACTIVATE_REQUEST, "监听中收到同一信号");
    plat_single_instance_end();
    unlink(lock);
}

static void test_close_hook(void) {
    FakeCuiDelegate *d = [FakeCuiDelegate new];
    Class orig = object_getClass(d);
    EXPECT(plat__mac_install_close_hook((__bridge void *)d), "安装关窗钩子");
    EXPECT(plat__mac_install_close_hook((__bridge void *)d), "重复安装无副作用");
    EXPECT([d respondsToSelector:@selector(applicationShouldHandleReopen:hasVisibleWindows:)], "代理响应 Dock 重开");
    plat_set_close_keeps_running(false);
    [d windowShouldClose:nil];
    EXPECT(d.closeCalls == 1, "未开驻留：交还 CUI 原处理（退出循环）");
    plat_set_close_keeps_running(true);
    BOOL r = [d windowShouldClose:nil];
    EXPECT(!r && d.closeCalls == 1, "开驻留：拦下关闭，不交给 CUI");
    BOOL (*reopen)(id, SEL, id, BOOL) = (BOOL(*)(id, SEL, id, BOOL))[d methodForSelector:@selector(applicationShouldHandleReopen:hasVisibleWindows:)];
    r = reopen(d, @selector(applicationShouldHandleReopen:hasVisibleWindows:), NSApp, NO);
    int got = wait_events(PLAT_EV_REOPEN, 300);
    EXPECT(!r && (got & PLAT_EV_REOPEN), "点 Dock → PLAT_EV_REOPEN");
    EXPECT(!plat_window_hidden() && !plat_window_show() && !plat_window_hide(), "无窗口时显示 / 隐藏安全返回");
    plat__mac_remove_close_hook((__bridge void *)d);
    EXPECT(object_getClass(d) == orig, "拆除后恢复原类");
    [d windowShouldClose:nil];
    EXPECT(d.closeCalls == 2, "拆除后关闭交还原处理");

    plat_set_close_keeps_running(false);
    /* 钩子之上又被别人换类（如 KVO）：交还原处理时仍找到安装时的基类，不递归 */
    EXPECT(plat__mac_install_close_hook((__bridge void *)d), "再次安装");
    Class hooked = object_getClass(d);
    Class kvo = objc_allocateClassPair(hooked, "ChatlyProbeFakeKVO", 0);
    if (kvo) objc_registerClassPair(kvo);
    else kvo = NSClassFromString(@"ChatlyProbeFakeKVO");
    object_setClass(d, kvo);
    EXPECT(plat__mac_install_close_hook((__bridge void *)d) && object_getClass(d) == kvo, "已装过（上面还有一层）不重复装");
    [d windowShouldClose:nil];
    EXPECT(d.closeCalls == 3, "钩子之上再换类：交还原处理一次（不递归）");
    object_setClass(d, orig);

    /* 基类没实现 windowShouldClose:：未开驻留时按 AppKit 默认允许关闭 */
    NSObject *plain = [NSObject new];
    EXPECT(plat__mac_install_close_hook((__bridge void *)plain), "装到没实现关闭方法的对象");
    BOOL (*should)(id, SEL, id) = (BOOL(*)(id, SEL, id))[plain methodForSelector:@selector(windowShouldClose:)];
    EXPECT(should(plain, @selector(windowShouldClose:), nil) == YES, "基类没实现：允许关闭");
    plat__mac_remove_close_hook((__bridge void *)plain);
    plat_set_close_keeps_running(false);
}

/* ---- 应用菜单与菜单栏图标（022 T051b）：Accessory 进程不显示菜单栏，菜单栏图标走离屏模式（不建 NSStatusItem） ---- */

@interface FakeKeyResponder : NSResponder
@property(strong) NSMutableArray<NSString *> *log;
@end
@implementation FakeKeyResponder
- (void)keyDown:(NSEvent *)e {
    unsigned long m = e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagShift);
    [self.log addObject:[NSString stringWithFormat:@"down:%@:%lx", e.charactersIgnoringModifiers, m]];
}
- (void)keyUp:(NSEvent *)e { [self.log addObject:[NSString stringWithFormat:@"up:%@", e.charactersIgnoringModifiers]]; }
@end

static int g_cmds[8], g_ncmd;
static void on_cmd(int id, void *user) {
    (void)user;
    if (g_ncmd < 8) g_cmds[g_ncmd++] = id;
}

static bool item_is(int top, int idx, const char *title, const char *key, unsigned mods) {
    char t[256], k[16];
    unsigned m = 0;
    if (!plat__mac_menu_item(top, idx, t, sizeof t, k, sizeof k, &m)) return false;
    bool ok = strcmp(t, title) == 0 && strcmp(k, key) == 0 && (!key[0] || m == mods);
    if (!ok) printf("  实际：%s / %s / %x\n", t, k, m);
    return ok;
}

static void test_app_menu(void) {
    const unsigned CMD = (unsigned)NSEventModifierFlagCommand, SH = (unsigned)NSEventModifierFlagShift,
                   OPT = (unsigned)NSEventModifierFlagOption;
    plat_app_menu_text t = { .about = "关于 Chatly", .settings = "设置…", .hide = "隐藏 Chatly", .hide_others = "隐藏其他",
                             .show_all = "全部显示", .quit = "退出 Chatly", .edit = "编辑", .undo = "撤销", .redo = "重做",
                             .cut = "剪切", .copy = "拷贝", .paste = "粘贴", .select_all = "全选", .window = "窗口",
                             .minimize = "最小化", .zoom = "缩放", .close = "关闭窗口" };
    EXPECT(plat_app_menu_set(&t), "应用菜单：设置成功");
    EXPECT(NSApp.mainMenu.numberOfItems == 3, "应用菜单：应用 / 编辑 / 窗口三个顶层");
    EXPECT(item_is(0, 0, "关于 Chatly", "", 0) && item_is(0, 2, "设置…", ",", CMD) && item_is(0, 4, "隐藏 Chatly", "h", CMD) &&
               item_is(0, 5, "隐藏其他", "h", CMD | OPT) && item_is(0, 6, "全部显示", "", 0) && item_is(0, 8, "退出 Chatly", "q", CMD),
           "应用菜单：关于、设置、隐藏、隐藏其他、全部显示、退出与快捷键");
    EXPECT([[NSApp.mainMenu itemAtIndex:1].submenu.title isEqualToString:@"编辑"] &&
               [[NSApp.mainMenu itemAtIndex:2].submenu.title isEqualToString:@"窗口"],
           "应用菜单：编辑、窗口菜单标题按传入文案");
    EXPECT(item_is(1, 0, "撤销", "z", CMD) && item_is(1, 1, "重做", "z", CMD | SH) && item_is(1, 3, "剪切", "x", CMD) &&
               item_is(1, 4, "拷贝", "c", CMD) && item_is(1, 5, "粘贴", "v", CMD) && item_is(1, 6, "全选", "a", CMD),
           "编辑菜单：撤销、重做、剪切、拷贝、粘贴、全选与快捷键");
    EXPECT(item_is(2, 0, "最小化", "m", CMD) && item_is(2, 1, "缩放", "", 0) && item_is(2, 3, "关闭窗口", "w", CMD),
           "窗口菜单：最小化、缩放、关闭窗口");
    EXPECT(NSApp.windowsMenu == [NSApp.mainMenu itemAtIndex:2].submenu, "窗口菜单登记为 windowsMenu");

    /* 部分为空：保留上次文案 */
    plat_app_menu_text part = { .copy = "Copy" };
    EXPECT(plat_app_menu_set(&part) && item_is(1, 4, "Copy", "c", CMD) && item_is(1, 5, "粘贴", "v", CMD) &&
               item_is(0, 0, "关于 Chatly", "", 0),
           "应用菜单：只传部分文案时其余保留");
    EXPECT(!plat_app_menu_set(NULL), "应用菜单：NULL 拒绝");

    /* 关于 / 设置：经菜单命令回调 */
    plat_on_tray_command(on_cmd, NULL);
    g_ncmd = 0;
    EXPECT(plat__mac_menu_perform("0/0") && plat__mac_menu_perform("0/2"), "点“关于”“设置…”");
    plat_shell_dispatch();
    EXPECT(g_ncmd == 2 && g_cmds[0] == PLAT_MENU_ABOUT && g_cmds[1] == PLAT_MENU_SETTINGS, "关于 / 设置在 plat_poll 回调对应命令");
    EXPECT(!plat__mac_menu_perform("0/1") && !plat__mac_menu_perform("9/0") && !plat__mac_menu_perform("x"),
           "分隔线、越界、格式错误不触发");

    /* 编辑：没有主窗口时不发；有接收者时发 Cmd 组合键（按下 + 抬起） */
    long sent = plat__mac_menu_edit_sent();
    EXPECT(plat__mac_menu_perform("1/4") && plat__mac_menu_edit_sent() == sent, "没有主窗口：编辑命令不发");
    FakeKeyResponder *r = [FakeKeyResponder new];
    r.log = [NSMutableArray array];
    plat__mac_menu_set_key_target((__bridge void *)r);
    const char *paths[6] = { "1/0", "1/1", "1/3", "1/4", "1/5", "1/6" };
    for (int i = 0; i < 6; i++) plat__mac_menu_perform(paths[i]);
    NSString *joined = [r.log componentsJoinedByString:@","];
    char want[512];
    unsigned long c = NSEventModifierFlagCommand, cs = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    snprintf(want, sizeof want,
             "down:z:%lx,up:z,down:Z:%lx,up:Z,down:x:%lx,up:x,down:c:%lx,up:c,down:v:%lx,up:v,down:a:%lx,up:a", c, cs, c, c, c, c);
    EXPECT(strcmp(joined.UTF8String, want) == 0, "编辑菜单：发出撤销 / 重做（带 Shift）/ 剪切 / 拷贝 / 粘贴 / 全选快捷键");
    if (strcmp(joined.UTF8String, want) != 0) printf("  实际：%s\n", joined.UTF8String);
    EXPECT(plat__mac_menu_edit_sent() == sent + 6, "编辑命令计数");
    plat__mac_menu_set_key_target(NULL);

    /* 退出：走 plat_quit（结束界面循环），不是 NSApp terminate */
    EXPECT(plat__mac_menu_perform("0/8"), "点“退出”");
    plat_on_tray_command(NULL, NULL);
}

static bool png_ok(const char *path, int w, int h) {
    NSImage *img = [[NSImage alloc] initWithContentsOfFile:[NSString stringWithUTF8String:path]];
    if (!img) return false;
    NSBitmapImageRep *rep = (NSBitmapImageRep *)img.representations.firstObject;
    return rep && (int)rep.pixelsWide == w && (int)rep.pixelsHigh == h;
}

/* 像素（左上原点）RGBA */
/* 读文件里的原始字节（不经色彩管理；渲染时位图已标为 sRGB，与 v4 令牌同空间）。预乘 alpha 还原成直通值。 */
static uint32_t px_at(const char *path, int x, int y) {
    NSBitmapImageRep *rep = (NSBitmapImageRep *)[NSBitmapImageRep imageRepWithContentsOfFile:[NSString stringWithUTF8String:path]];
    if (!rep || rep.samplesPerPixel < 4 || rep.bitsPerSample != 8) return 0;
    NSUInteger v[5] = { 0 };
    [rep getPixel:v atX:x y:y];
    unsigned a = (unsigned)v[3];
    unsigned r = (unsigned)v[0], g = (unsigned)v[1], b = (unsigned)v[2];
    if (!(rep.bitmapFormat & NSBitmapFormatAlphaNonpremultiplied) && a > 0 && a < 255) {
        r = r * 255 / a;
        g = g * 255 / a;
        b = b * 255 / a;
    }
    return (r << 24) | (g << 16) | (b << 8) | a;
}

/* 颜色比较（每通道允许 ±2：PNG 读回经色彩管理可能差 1） */
static bool px_is(const char *path, int x, int y, uint32_t want) {
    uint32_t got = px_at(path, x, y);
    for (int s = 0; s < 32; s += 8) {
        int a = (int)((got >> s) & 0xff), b = (int)((want >> s) & 0xff);
        if (a - b > 2 || b - a > 2) {
            printf("  像素 (%d,%d) 实际 %08x，期望 %08x\n", x, y, got, want);
            return false;
        }
    }
    return true;
}

static void test_tray(const char *dir) {
    plat__mac_tray_set_offscreen(true);
    EXPECT(!plat_tray_shown(), "菜单栏图标：设置前未显示");
    plat_tray_item items[3] = { { 1, "显示窗口", false, false }, { 0, NULL, true, false }, { 2, "退出", false, false } };
    plat_tray_desc d = { "Chatly", false, false, { 0 }, items, 3 };
    EXPECT(plat_tray_set(&d) == PLAT_TRAY_OK && plat_tray_shown(), "菜单栏图标（离屏）：设置成功");
    plat_tray_desc bad = d;
    plat_tray_item dup[2] = { { 1, "a", false, false }, { 1, "b", false, false } };
    bad.items = dup;
    bad.n_items = 2;
    EXPECT(plat_tray_set(&bad) == PLAT_TRAY_INVALID, "菜单栏图标：参数非法时拒绝");

    char p[1200];
    int w = 0, h = 0;
    snprintf(p, sizeof p, "%s/tray_menu_light.png", dir);
    EXPECT(plat__mac_tray_menu_png(p, -1, &w, &h), "自绘菜单渲染（浅色）");
    /* 几何同 plat_menu_measure：上下 6 + 行 34 + 分隔 11 + 行 34 = 91；宽 220–360 */
    EXPECT(w >= 220 && w <= 360 && h == 91 && png_ok(p, w * 2, h * 2), "自绘菜单尺寸同应用内菜单（2x 位图）");
    EXPECT((px_at(p, 0, 0) & 0xff) == 0, "圆角外透明（不是 NSMenu 的直角外观）");
    EXPECT(px_is(p, w, 20, 0xffffffffu), "浅色菜单底色 = v4 bg_elevated 白");
    snprintf(p, sizeof p, "%s/tray_menu_light_hover.png", dir);
    plat__mac_tray_menu_png(p, 0, NULL, NULL);
    EXPECT(px_is(p, 30, (6 + 4) * 2, 0xf4f4f5ffu), "悬停项高亮 = v4 bg_hover");
    d.dark = true;
    plat_tray_set(&d);
    snprintf(p, sizeof p, "%s/tray_menu_dark_hover.png", dir);
    plat__mac_tray_menu_png(p, 2, NULL, NULL);
    EXPECT(px_is(p, w, 20, 0x2b2b2bffu), "深色菜单底色 = v4 bg_elevated 深");
    EXPECT(px_is(p, 30, (6 + 34 + 11 + 4) * 2, 0x3a3a3cffu), "深色悬停“退出”");

    bool tmpl = false;
    snprintf(p, sizeof p, "%s/tray_icon.png", dir);
    EXPECT(plat__mac_tray_icon_png(p, false, false, &tmpl) && tmpl && png_ok(p, 36, 36), "图标：没未读为模板图");
    snprintf(p, sizeof p, "%s/tray_icon_unread_dark.png", dir);
    EXPECT(plat__mac_tray_icon_png(p, true, true, &tmpl) && !tmpl, "图标：有未读为非模板图");
    uint32_t dot = px_at(p, 30, 6), body = px_at(p, 10, 16);
    EXPECT((dot >> 24) > 0xe0 && ((dot >> 16) & 0xff) < 0x80, "图标：未读红点");
    EXPECT((body >> 24) > 0xe0 && ((body >> 16) & 0xff) > 0xe0, "图标：深色菜单栏下气泡为白色");
    snprintf(p, sizeof p, "%s/tray_icon_unread_light.png", dir);
    plat__mac_tray_icon_png(p, true, false, NULL);
    body = px_at(p, 10, 16);
    EXPECT((body >> 24) < 0x20 && (body & 0xff) > 0xe0, "图标：浅色菜单栏下气泡为黑色");

    plat_tray_remove();
    EXPECT(!plat_tray_shown() && !plat__mac_tray_menu_png(p, -1, NULL, NULL), "移除后不再显示");
    plat__mac_tray_set_offscreen(false);
}

static int finish(const char *mode) {
    printf("{\"probe\":\"platform_shell\",\"mode\":\"%s\",\"pass\":%d,\"fail\":%d}\n", mode, g_pass, g_fail);
    return g_fail ? 1 : 0;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        const char *mode = argc > 1 ? argv[1] : "";
        if (strcmp(mode, "secondary") == 0 && argc > 2) {
            int r = plat_single_instance_begin(argv[2]);
            return r == PLAT_INSTANCE_SECONDARY ? 0 : 1;
        }
        if (strcmp(mode, "secondary-expect-primary") == 0 && argc > 2) {
            int r = plat_single_instance_begin(argv[2]);
            plat_single_instance_end();
            return r == PLAT_INSTANCE_PRIMARY ? 0 : 1;
        }
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];   /* 先于一切：不进 Dock、不激活 */
        if (strcmp(mode, "bundle") == 0) {
            plat_shell_start();
            EXPECT(NSBundle.mainBundle.bundleIdentifier.length > 0, "以 .app 包运行");
            int auth = PLAT_NOTIFY_AUTH_UNKNOWN;
            for (int i = 0; i < 500 && (auth = plat_notify_auth()) == PLAT_NOTIFY_AUTH_UNKNOWN; i++) usleep(10000);
            printf("授权状态 %s\n", plat_notify_auth_name(auth));
            EXPECT(auth != PLAT_NOTIFY_AUTH_UNKNOWN && auth != PLAT_NOTIFY_AUTH_UNAVAILABLE, "取到系统授权状态（只读）");
            plat_shell_stop();
            return finish(mode);
        }
        if (strcmp(mode, "nowindow") != 0 || argc < 3) {
            fprintf(stderr, "用法：platform_shell_probe nowindow <临时目录> | bundle\n");
            return 2;
        }
        plat_shell_start();
        plat_shell_start();   /* 可重复调用 */
        test_events();
        test_notify();
        test_dock();
        test_single_instance(argv[0], argv[2]);
        test_became_active();
        test_close_hook();
        test_quit_event();
        test_app_menu();
        test_tray(argv[2]);
        plat_shell_stop();
        plat_shell_stop();
        long refreshes = plat__mac_active_refreshes();
        [NSNotificationCenter.defaultCenter postNotificationName:NSApplicationDidBecomeActiveNotification object:NSApp];
        EXPECT(plat__mac_active_refreshes() == refreshes, "停止后不再观察变成活跃");
        unsigned gen = plat__mac_net_gen();
        plat_net_sig z = { 0, 0, false, false, false, false, 7 };
        EXPECT(!plat__mac_net_deliver_gen(gen - 1, &z), "停止后上一代 monitor 的回调被丢弃");
        return finish(mode);
    }
}
