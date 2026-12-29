/* 平台系统集成 Windows 探针（022 T051 同名接口）。只在 Windows CI 运行：
 *   make desktop.win.run EXE=platform_shell_probe.exe ARGS=nowindow
 *   make desktop.win.run EXE=platform_shell_probe.exe ARGS=window
 *
 *   nowindow   不开窗口：IP 变化通知登记、网络签名计算、回调去抖（连续回调只算一次签名，签名不变不投递、变了投递一次）、
 *              通知后端不可用分支、角标记录、单实例（子进程副实例 → 命名事件 → 主实例收到 ACTIVATE_REQUEST；主实例释放后
 *              子进程成为主实例；停止监听后显式发信号收不到）。
 *   window     无干扰模式开窗口（不激活、屏幕外、不进任务栏）：WM_POWERBROADCAST 恢复 → RESUMED；关窗驻留开启时 WM_CLOSE
 *              只隐藏、循环继续、发 WINDOW_HIDDEN；激活请求 → 恢复显示（仍不激活）+ WINDOW_SHOWN；无干扰下请求注意跳过；
 *              未激活 / 隐藏时 plat_app_active 为 false；关闭驻留后 WM_CLOSE 结束循环。
 *   secondary <锁文件> / secondary-expect-primary <锁文件>   单实例子进程。
 *
 * 需要 CHATLY_DATA_DIR（未设置时用可执行文件旁的 shell-probe-data/）。输出每项“通过/失败”，最后一行 JSON；退出码 0 = 全部通过。 */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <cui/cui.h>
#include <cui/cui_app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "paths.h"
#include "platform/platform.h"
#include "platform/platform_internal.h"
#include "platform/platform_shell_internal.h"

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

static int g_pass, g_fail;
#define EXPECT(cond, name)                                                         \
    do {                                                                           \
        if (cond) { g_pass++; printf("通过 %s\n", name); }                          \
        else { g_fail++; printf("失败 %s（%s:%d）\n", name, __FILE__, __LINE__); } \
        fflush(stdout);                                                            \
    } while (0)

static int g_events;
static void on_ev(int ev, void *user) { (void)user; g_events |= ev; }

/* 处理本线程的窗口消息（托盘宿主、自绘菜单） */
static void pump(void) {
    MSG m;
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

static int wait_events(int want, int ms) {
    int got = 0;
    for (int i = 0; i < ms / 10; i++) {
        pump();
        g_events = 0;
        plat_shell_dispatch();
        got |= g_events;
        if ((got & want) == want) break;
        Sleep(10);
    }
    return got;
}

/* 以 args 启动本程序的子进程并等待，返回退出码（失败 -1） */
static int run_child(const char *args) {
    wchar_t exe[MAX_PATH * 2], cmd[MAX_PATH * 4];
    GetModuleFileNameW(NULL, exe, MAX_PATH * 2);
    wchar_t wargs[MAX_PATH * 2];
    MultiByteToWideChar(CP_UTF8, 0, args, -1, wargs, MAX_PATH * 2);
    _snwprintf(cmd, MAX_PATH * 4, L"\"%ls\" %ls", exe, wargs);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return -1;
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = (DWORD)-1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
}

static plat_net_sig g_fake_sig;
static bool fake_sig(plat_net_sig *out) { *out = g_fake_sig; return true; }

static void check_net_debounce(void) {
    plat_net_sig real;
    EXPECT(plat_test_net_sig(&real) && real.status == 1 && (real.ipv4 || real.ipv6) && real.detail != 0, "网络签名：读到本机地址与默认路由");
    plat_net_sig again;
    EXPECT(plat_test_net_sig(&again) && again.detail == real.detail, "网络签名：没有变化时两次相同");
    /* 签名不变：一串回调（模拟接口参数变化）只在安静 1.5 秒后算一次签名，不投递 */
    g_fake_sig = real;
    plat_test_net_set_sig_source(fake_sig);
    long checks = plat_test_net_checks();
    for (int i = 0; i < 10; i++) { plat_test_net_touch(); Sleep(50); }
    int got = wait_events(PLAT_EV_NETWORK_CHANGED, 2500);
    EXPECT(!(got & PLAT_EV_NETWORK_CHANGED), "连续回调但签名不变：不投递 NETWORK_CHANGED");
    EXPECT(plat_test_net_checks() == checks + 1, "连续回调去抖后只算一次签名");
    /* 签名变了：去抖后投递一次 */
    g_fake_sig.detail ^= 0x5a5a;
    DWORD t0 = GetTickCount();
    for (int i = 0; i < 5; i++) { plat_test_net_touch(); Sleep(20); }
    got = wait_events(PLAT_EV_NETWORK_CHANGED, 300);
    EXPECT(!(got & PLAT_EV_NETWORK_CHANGED), "签名变化：去抖期内还不投递");
    got = wait_events(PLAT_EV_NETWORK_CHANGED, 3000);
    DWORD dt = GetTickCount() - t0;
    EXPECT((got & PLAT_EV_NETWORK_CHANGED) && dt >= 1400, "签名变化：安静 1.5 秒后投递 NETWORK_CHANGED");
    got = wait_events(PLAT_EV_NETWORK_CHANGED, 2000);
    EXPECT(!(got & PLAT_EV_NETWORK_CHANGED), "签名变化只投递一次");
    plat_test_net_set_sig_source(NULL);
}

/* ---------------- T052：Toast、角标图标、托盘与自绘菜单 ---------------- */

#define PROBE_AUMID "com.redcode.chatly.probe-t052"

/* 预乘 BGRA → 24 位 BMP（合成到底色 bg 上，便于肉眼查看圆角与抗锯齿） */
static bool save_bmp(const char *path, int w, int h, const uint32_t *px, uint32_t bg) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    int row = (w * 3 + 3) & ~3;
    unsigned size = 54u + (unsigned)row * (unsigned)h;
    unsigned char hd[54] = { 'B', 'M' };
    memcpy(hd + 2, &size, 4);
    hd[10] = 54;
    hd[14] = 40;
    memcpy(hd + 18, &w, 4);
    memcpy(hd + 22, &h, 4);
    hd[26] = 1;
    hd[28] = 24;
    fwrite(hd, 1, 54, f);
    unsigned char *line = calloc(1, (size_t)row);
    for (int y = h - 1; y >= 0 && line; y--) {
        for (int x = 0; x < w; x++) {
            uint32_t p = px[y * w + x];
            unsigned a = p >> 24, ia = 255 - a;
            line[x * 3 + 0] = (unsigned char)((p & 0xff) + (bg & 0xff) * ia / 255);
            line[x * 3 + 1] = (unsigned char)(((p >> 8) & 0xff) + ((bg >> 8) & 0xff) * ia / 255);
            line[x * 3 + 2] = (unsigned char)(((p >> 16) & 0xff) + ((bg >> 16) & 0xff) * ia / 255);
        }
        fwrite(line, 1, (size_t)row, f);
    }
    free(line);
    return fclose(f) == 0;
}

static char g_click_id[64], g_click_thread[64];
static int g_clicks;
static void on_click(const char *id, const char *thread, void *user) {
    (void)user;
    g_clicks++;
    snprintf(g_click_id, sizeof g_click_id, "%s", id);
    snprintf(g_click_thread, sizeof g_click_thread, "%s", thread);
}

static void check_toast(void) {
    int a0 = plat_notify_auth();
    printf("信息 Toast：AUMID=%s Setting=%d 授权=%s HRESULT=0x%08lx 已登记=%d\n", plat__win_toast_aumid(), plat__win_toast_setting(),
           plat_notify_auth_name(a0), (unsigned long)plat__win_toast_last_hr(), plat__win_toast_registered());
    EXPECT(a0 != PLAT_NOTIFY_AUTH_UNKNOWN, "Toast：启动时已取到授权状态");
    EXPECT(!plat__win_toast_registered(), "Toast：启动不写注册表");
    plat_notification n = { .id = "t052-1", .title = "Chatly probe", .body = "hola & <adiós> 你好", .thread = "room-1", .silent = true };
    if (a0 == PLAT_NOTIFY_AUTH_NOT_DETERMINED) {
        EXPECT(plat_notify_post(&n) == PLAT_NOTIFY_NEED_AUTH && plat__win_toast_alive() == 0, "Toast：未登记 AUMID 时不投递（NEED_AUTH）");
        g_events = 0;
        plat_notify_request_auth();
        EXPECT(plat__win_toast_registered(), "Toast：request_auth 登记 AUMID（HKCU）");
        EXPECT(wait_events(PLAT_EV_NOTIFY_AUTH_CHANGED, 1000) & PLAT_EV_NOTIFY_AUTH_CHANGED, "Toast：登记后发 NOTIFY_AUTH_CHANGED");
    } else {
        plat_notify_request_auth();   /* 已决定：不登记 */
        EXPECT(!plat__win_toast_registered(), "Toast：授权已决定时 request_auth 不写注册表");
    }
    int a1 = plat_notify_auth();
    printf("信息 Toast：登记后 Setting=%d 授权=%s\n", plat__win_toast_setting(), plat_notify_auth_name(a1));
    DWORD sid = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sid);
    if (sid != 0)
        EXPECT(plat__win_toast_setting() >= 0, "Toast：交互会话里登记后读到 NotificationSetting");
    else   /* SSH 进程在会话 0：没有通知平台，PowerShell 官方投影对已登记的 AUMID 也读不到 Setting（T052 对照） */
        printf("信息 Toast：会话 0 读不到 NotificationSetting（HRESULT=0x%08lx），Show / 真实点击需交互会话\n",
               (unsigned long)plat__win_toast_last_hr());
    plat_on_notification_click(on_click, NULL);
    if (a1 == PLAT_NOTIFY_AUTH_AUTHORIZED) {
        int r = plat_notify_post(&n);
        printf("信息 Toast：Show 结果=%d HRESULT=0x%08lx\n", r, (unsigned long)plat__win_toast_last_hr());
        EXPECT(r == PLAT_NOTIFY_POSTED, "Toast：已授权时 Show 成功");
        EXPECT(plat__win_toast_alive() == 1, "Toast：投递后保活 1 条（委托随之保留）");
        g_clicks = 0;
        EXPECT(plat__win_toast_test_activate(0), "Toast：调用保活 Toast 的 Activated 委托");
        wait_events(0, 200);
        EXPECT(g_clicks == 1 && strcmp(g_click_id, "t052-1") == 0 && strcmp(g_click_thread, "room-1") == 0,
               "Toast：点击回调带回 id 与 thread");
        EXPECT(plat_notify_post(&n) == PLAT_NOTIFY_POSTED && plat__win_toast_alive() == 1, "Toast：同 id 再发替换，不多保活");
        plat_notification n2 = { .id = "t052-2", .title = "Chatly probe 2" };
        EXPECT(plat_notify_post(&n2) == PLAT_NOTIFY_POSTED && plat__win_toast_alive() == 2, "Toast：不同 id 各保活一条");
        plat_notify_remove_all();
        EXPECT(plat__win_toast_alive() == 0, "Toast：remove_all 清除通知中心并释放保活");
    } else {
        int r = plat_notify_post(&n);
        EXPECT(r == plat_notify_decide(a1) && plat__win_toast_alive() == 0, "Toast：未授权时投递结果与授权状态一致，不保活");
        printf("信息 Toast：本会话未授权（%s），跳过 Show；只验证建对象与委托\n", plat_notify_auth_name(a1));
        /* 会话 0（SSH）没有通知平台：Show / Setting 不可用，但对象层的 WinRT 调用可以走通 */
        EXPECT(plat__win_toast_test_opened(), "Toast：取得 ToastNotificationManager / ToastNotification 工厂与 ToastNotifier");
        bool built = plat__win_toast_test_build(&n);
        printf("信息 Toast：建对象 HRESULT=0x%08lx\n", (unsigned long)plat__win_toast_last_hr());
        EXPECT(built && plat__win_toast_alive() == 1, "Toast：XmlDocument.LoadXml → CreateToastNotification → Tag / Group → 登记委托");
        g_clicks = 0;
        EXPECT(plat__win_toast_test_activate(0), "Toast：调用 Activated 委托");
        wait_events(0, 200);
        EXPECT(g_clicks == 1 && strcmp(g_click_id, "t052-1") == 0 && strcmp(g_click_thread, "room-1") == 0,
               "Toast：点击回调带回 id 与 thread");
        /* Failed：只置位并投递 NOTIFY_AUTH_CHANGED；下一次在界面线程取授权时才重读 Setting，之后不再重读 */
        long reads = plat__win_toast_setting_reads();
        EXPECT(plat__win_toast_test_fail(0), "Toast：调用 Failed 委托");
        EXPECT(wait_events(PLAT_EV_NOTIFY_AUTH_CHANGED, 500) & PLAT_EV_NOTIFY_AUTH_CHANGED, "Toast：Failed → NOTIFY_AUTH_CHANGED");
        EXPECT(plat__win_toast_setting_reads() == reads, "Toast：Failed 回调线程里不读 Setting");
        plat_notify_auth();
        EXPECT(plat__win_toast_setting_reads() == reads + 1, "Toast：Failed 后下一次取授权重读 Setting");
        plat_notify_auth();
        EXPECT(plat__win_toast_setting_reads() == reads + 1, "Toast：重读一次后不再重复读");
        EXPECT(plat__win_toast_test_build(&n) && plat__win_toast_alive() == 1, "Toast：同 id（同 Tag）再建替换旧的保活");
        plat_notification n2 = { .id = "t052-2", .title = "x", .body = "<&>" };
        EXPECT(plat__win_toast_test_build(&n2) && plat__win_toast_alive() == 2, "Toast：不同 id 各保活一条");
        for (int i = 0; i < 40; i++) {
            char id[16];
            snprintf(id, sizeof id, "bulk-%d", i);
            plat_notification nb = { .id = id, .title = "bulk" };
            plat__win_toast_test_build(&nb);
        }
        EXPECT(plat__win_toast_alive() == 32, "Toast：保活上限 32 条，更早的释放");
        plat__win_toast_test_clear_kept();
        EXPECT(plat__win_toast_alive() == 0, "Toast：释放全部保活");
    }
    plat_on_notification_click(NULL, NULL);
    plat__win_toast_unregister();
    EXPECT(!plat__win_toast_registered(), "Toast：探针 AUMID 的注册表项已删除");
}

/* 复核 T052 中危：open_notifier 任一步失败都整体回滚，再次调用不会以为已打开而解引用空的工厂（修复前第 2 步失败后
 * 第二次 build 直接崩溃）；失败重进不重复 CoInitializeEx。 */
static void check_toast_rollback(void) {
    static const char *const step_name[] = { "", "Manager 工厂", "ToastNotification 工厂", "Notifier" };
    plat_notification n = { .id = "t052-rb", .title = "rollback", .body = "x", .thread = "room-rb" };
    for (int step = 1; step <= 3; step++) {
        plat__win_toast_stop();
        plat__win_toast_test_fail_step(step);
        char what[160];
        bool b1 = plat__win_toast_test_build(&n);
        snprintf(what, sizeof what, "Toast 回滚：%s失败时建对象返回失败，不留半初始化", step_name[step]);
        EXPECT(!b1 && !plat__win_toast_test_any_open() && !plat__win_toast_test_partial() && plat__win_toast_alive() == 0, what);
        bool owned = plat__win_toast_test_com_owned();
        bool b2 = plat__win_toast_test_build(&n);   /* 修复前：第 2 步失败后这里提前返回“已打开”，随后解引用空工厂 */
        snprintf(what, sizeof what, "Toast 回滚：%s失败后再次建对象不崩溃、仍返回失败", step_name[step]);
        EXPECT(!b2 && !plat__win_toast_test_any_open() && plat__win_toast_alive() == 0, what);
        snprintf(what, sizeof what, "Toast 回滚：%s失败重进不改变 COM 初始化归属", step_name[step]);
        EXPECT(plat__win_toast_test_com_owned() == owned, what);
        EXPECT(plat_notify_post(&n) != PLAT_NOTIFY_POSTED && plat__win_toast_alive() == 0, "Toast 回滚：失败状态下投递不成功、不保活");
    }
    plat__win_toast_test_fail_step(0);
    EXPECT(plat__win_toast_test_build(&n) && plat__win_toast_test_opened() && plat__win_toast_alive() == 1,
           "Toast 回滚：取消注入后重新打开并建对象");
    plat__win_toast_test_clear_kept();
    plat__win_toast_stop();
    EXPECT(!plat__win_toast_test_any_open() && !plat__win_toast_test_com_owned(), "Toast：stop 放掉全部对象并配对 CoUninitialize");
}

static int count_px(const uint32_t *px, int n, bool white) {
    int c = 0;
    for (int i = 0; i < n; i++) {
        uint32_t p = px[i];
        unsigned a = p >> 24, r = (p >> 16) & 0xff, g = (p >> 8) & 0xff;
        if (a < 250) continue;
        if (white ? (r > 230 && g > 230) : (r > 200 && g < 90)) c++;
    }
    return c;
}

static void check_badge_pixels(const char *dir) {
    uint32_t px[32 * 32];
    char path[1300];
    EXPECT(plat__win_badge_pixels("3", 32, px), "角标图标：渲染 32px “3”");
    EXPECT((px[0] >> 24) == 0 && (px[16 * 32 + 2] >> 24) == 255, "角标图标：圆外透明、圆内不透明");
    int white = count_px(px, 32 * 32, true), red = count_px(px, 32 * 32, false);
    printf("信息 角标 32px “3”：白 %d 红 %d\n", white, red);
    EXPECT(white > 15 && red > 300, "角标图标：红底上有白字");
    snprintf(path, sizeof path, "%s\\badge-3-32.bmp", dir);
    save_bmp(path, 32, 32, px, 0xf0f0f0);
    EXPECT(plat__win_badge_pixels("99+", 32, px) && count_px(px, 32 * 32, true) > 15, "角标图标：渲染 “99+”");
    snprintf(path, sizeof path, "%s\\badge-99-32.bmp", dir);
    save_bmp(path, 32, 32, px, 0xf0f0f0);
    uint32_t p16[16 * 16];
    EXPECT(plat__win_badge_pixels("7", 16, p16) && count_px(p16, 256, true) > 3, "角标图标：16px 也有可见文字");
    snprintf(path, sizeof path, "%s\\badge-7-16.bmp", dir);
    save_bmp(path, 16, 16, p16, 0xf0f0f0);
    EXPECT(!plat__win_badge_pixels("", 32, px) && !plat__win_badge_pixels("1", 0, px) && !plat__win_badge_pixels("1", 300, px),
           "角标图标：空文本、非法尺寸拒绝");
    int b0 = plat__win_overlay_builds();
    plat_badge_set_count(3);
    EXPECT(plat__win_overlay_builds() == b0 && plat__win_overlay_size() == 0, "叠加图标：没有窗口时只记录，不建图标");
    plat_badge_set_count(0);
}

static int g_tray_ids[16], g_tray_n;
static void on_tray(int id, void *user) {
    (void)user;
    if (g_tray_n < 16) g_tray_ids[g_tray_n++] = id;
}

/* 菜单第 i 行中点（菜单内物理像素坐标） */
static LPARAM row_point(int i) {
    plat_menu_geom g;
    if (!plat__win_tray_menu_geom(&g, NULL)) return 0;
    return MAKELPARAM(g.pad_x + 4, g.top[i] + g.height[i] / 2);
}

static void check_tray(const char *dir) {
    char path[1300];
    plat_on_tray_command(on_tray, NULL);
    plat_tray_item items[] = { { 1, "Mostrar Chatly", false, false }, { 2, "显示窗口（禁用）", false, true }, { 0, NULL, true, false },
                               { 3, "Salir", false, false } };
    plat_tray_desc d = { "Chatly · 3 mensajes sin leer", true, false, { 0 }, items, 4 };
    int r = plat_tray_set(&d);
    printf("信息 托盘：Shell_NotifyIcon 结果=%d（0 已加入通知区域，3 本会话没有通知区域）\n", r);
    EXPECT(r == PLAT_TRAY_OK || r == PLAT_TRAY_FAILED, "托盘：设置返回 OK 或 FAILED（SSH 会话没有资源管理器）");
    EXPECT(plat_tray_shown() == (r == PLAT_TRAY_OK) && plat__win_tray_hwnd() != NULL, "托盘：宿主窗口已建，shown 与结果一致");
    int size = 0;
    uint32_t *px = NULL;
    int sm = GetSystemMetrics(SM_CXSMICON);
    EXPECT(plat__win_tray_icon_pixels(&size, &px) && size == sm, "托盘：图标尺寸 = 系统小图标尺寸");
    if (px) {
        int dot = count_px(px, size * size, false);
        printf("信息 托盘图标 %dpx：红点像素 %d\n", size, dot);
        EXPECT(dot > 4 && (px[(size / 5) * size + size - size / 5 - 1] >> 24) == 255, "托盘：未读时右上角有红点");
        snprintf(path, sizeof path, "%s\\tray-unread.bmp", dir);
        save_bmp(path, size, size, px, 0x202020);
        free(px);
        px = NULL;
    }
    int builds = plat__win_tray_icon_builds();
    d.unread = false;
    plat_tray_set(&d);
    EXPECT(plat__win_tray_icon_builds() == builds + 1, "托盘：未读变化重建图标");
    if (plat__win_tray_icon_pixels(&size, &px)) {
        EXPECT(count_px(px, size * size, false) < 4, "托盘：没有未读时无红点");
        snprintf(path, sizeof path, "%s\\tray-normal.bmp", dir);
        save_bmp(path, size, size, px, 0x202020);
        free(px);
    }
    plat_tray_set(&d);
    EXPECT(plat__win_tray_icon_builds() == builds + 1, "托盘：只改提示时不重建图标");
    plat_tray_item bad[] = { { 1, "a", false, false }, { 1, "b", false, false } };
    plat_tray_desc db = { NULL, false, false, { 0 }, bad, 2 };
    EXPECT(plat_tray_set(&db) == PLAT_TRAY_INVALID, "托盘：参数非法时拒绝");

    /* 左键 / 键盘选中 → 恢复窗口事件 */
    g_events = 0;
    plat__win_tray_callback(0x400 /* NIN_SELECT */, 100, 100);
    EXPECT(wait_events(PLAT_EV_REOPEN, 500) & PLAT_EV_REOPEN, "托盘：左键单击 → PLAT_EV_REOPEN");
    plat__win_tray_callback(0x401 /* NIN_KEYSELECT */, 100, 100);
    EXPECT(wait_events(PLAT_EV_REOPEN, 500) & PLAT_EV_REOPEN, "托盘：键盘选中 → PLAT_EV_REOPEN");
    /* 右键 → 自绘菜单 */
    plat__win_tray_callback(WM_CONTEXTMENU, 400, 400);
    EXPECT(plat__win_tray_menu_hwnd() != NULL, "托盘：右键弹出自绘菜单");
    HWND mh = (HWND)plat__win_tray_menu_hwnd();
    EXPECT(mh && (GetWindowLongW(mh, GWL_EXSTYLE) & WS_EX_LAYERED) && !GetMenu(mh), "菜单：分层窗口（不是系统菜单）");
    plat__win_tray_menu_close();
    EXPECT(plat__win_tray_menu_hwnd() == NULL, "菜单：关闭");

    /* 复核 T052：前台没切过来时点外部关闭的兜底（捕获鼠标 + 定时检查） */
    plat__win_tray_test_force_fallback(true);
    plat__win_tray_callback(WM_CONTEXTMENU, 400, 400);
    mh = (HWND)plat__win_tray_menu_hwnd();
    EXPECT(mh && plat__win_tray_menu_fallback() && GetCapture() == mh, "菜单兜底：前台未切换时捕获鼠标");
    int fx = 0, fy = 0, mw = 0, mhh = 0;
    const uint32_t *mbits;
    plat__win_tray_menu_bitmap(&mw, &mhh, &mbits, &fx, &fy);
    EXPECT(!plat__win_tray_test_outside(fx + 5, fy + 5, true) && plat__win_tray_menu_hwnd() == mh, "菜单兜底：菜单内按下不关闭");
    EXPECT(!plat__win_tray_test_outside(fx - 50, fy - 50, false) && plat__win_tray_menu_hwnd() == mh, "菜单兜底：没按下不关闭");
    EXPECT(plat__win_tray_test_outside(fx - 50, fy - 50, true) && plat__win_tray_menu_hwnd() == NULL, "菜单兜底：菜单外按下即关闭");
    EXPECT(GetCapture() != mh, "菜单兜底：关闭后释放捕获");
    plat__win_tray_callback(WM_CONTEXTMENU, 400, 400);
    mh = (HWND)plat__win_tray_menu_hwnd();
    if (mh) SendMessageW(mh, WM_LBUTTONDOWN, 0, MAKELPARAM((WORD)(short)-8, (WORD)(short)-8));
    EXPECT(plat__win_tray_menu_hwnd() == NULL, "菜单兜底：捕获期间菜单外的按下（客户区负坐标）关闭菜单");
    plat__win_tray_callback(WM_CONTEXTMENU, 400, 400);
    mh = (HWND)plat__win_tray_menu_hwnd();
    if (mh) SendMessageW(mh, WM_LBUTTONDOWN, 0, MAKELPARAM(4, 4));
    EXPECT(plat__win_tray_menu_hwnd() == mh && mh, "菜单兜底：菜单内的按下不关闭");
    plat__win_tray_menu_close();
    plat__win_tray_test_force_fallback(false);
    plat__win_tray_menu_open(400, 400, false);
    EXPECT(plat__win_tray_menu_hwnd() && !plat__win_tray_menu_fallback(), "菜单：不抢焦点打开时不走兜底");
    plat__win_tray_menu_close();

    /* 复核 T052：退回的系统默认图标（32px）按托盘尺寸缩放，不再是全透明；AND 掩码清零 */
    {
        int sm16 = 16;
        uint32_t *ip = calloc((size_t)sm16 * (size_t)sm16, sizeof *ip);
        HICON sys = LoadIconW(NULL, IDI_APPLICATION);
        EXPECT(ip && sys && plat__win_icon_pixels(sys, sm16, ip), "图标：系统默认图标按 16px 取像素");
        int opaque = 0;
        for (int i = 0; ip && i < sm16 * sm16; i++) opaque += (ip[i] >> 24) > 0;
        EXPECT(opaque > sm16 * sm16 / 4, "图标：尺寸不等时缩放而不是全透明");
        free(ip);
        uint32_t half[16 * 16];
        for (int i = 0; i < 16 * 16; i++) half[i] = i < 128 ? 0xff336699u : 0;
        HICON hi = (HICON)plat__win_icon_from_premul(half, 16);
        ICONINFO ii;
        bool mask_zero = false;
        if (hi && GetIconInfo(hi, &ii)) {
            unsigned char mb[64];
            memset(mb, 0xAB, sizeof mb);
            mask_zero = GetBitmapBits(ii.hbmMask, sizeof mb, mb) > 0;
            for (int i = 0; i < 32; i++) if (mb[i]) mask_zero = false;   /* 16×16 单色：每行 2 字节 */
            DeleteObject(ii.hbmColor);
            DeleteObject(ii.hbmMask);
        }
        if (hi) DestroyIcon(hi);
        EXPECT(mask_zero, "图标：AND 掩码全 0（透明度只由 alpha 决定）");
    }

    /* 不抢焦点地打开，逐项验证 */
    EXPECT(plat__win_tray_menu_open(400, 400, false), "菜单：打开（不激活）");
    int w = 0, h = 0, mx = 0, my = 0;
    const uint32_t *bits = NULL;
    plat_menu_geom g;
    float scale = 0;
    EXPECT(plat__win_tray_menu_bitmap(&w, &h, &bits, &mx, &my) && plat__win_tray_menu_geom(&g, &scale), "菜单：取得位图与几何");
    printf("信息 菜单：%dx%d 缩放 %.2f 位置 (%d,%d)\n", w, h, scale, mx, my);
    EXPECT(w == g.w && h == g.h && w >= (int)(220 * scale) && g.n == 4, "菜单：尺寸与应用内菜单规则一致");
    EXPECT(bits && (bits[0] >> 24) == 0 && (bits[(h / 2) * w + w / 2] >> 24) == 255 && (bits[w - 1] >> 24) == 0,
           "菜单：圆角外透明、内部不透明");
    RECT wr;
    GetWindowRect(mh = (HWND)plat__win_tray_menu_hwnd(), &wr);
    EXPECT(wr.left == mx && wr.top == my && wr.right - wr.left == w, "菜单：窗口位置与尺寸 = 计算结果");
    EXPECT(my + h <= 400 || my >= 400, "菜单：不盖住锚点（在其上方或下方）");
    SendMessageW(mh, WM_MOUSEMOVE, 0, row_point(0));
    EXPECT(plat__win_tray_menu_hover() == 0, "菜单：悬停第 1 项高亮");
    if (plat__win_tray_menu_bitmap(&w, &h, &bits, NULL, NULL)) {
        uint32_t hov = bits[(g.top[0] + 2) * w + w / 2], plain = bits[(g.top[3] + 2) * w + w / 2];
        EXPECT(hov != plain, "菜单：悬停行底色与普通行不同");
        snprintf(path, sizeof path, "%s\\menu-light-hover.bmp", dir);
        save_bmp(path, w, h, bits, 0x5b8fd0);
    }
    SendMessageW(mh, WM_MOUSEMOVE, 0, row_point(1));
    EXPECT(plat__win_tray_menu_hover() == -1, "菜单：禁用项不高亮");
    SendMessageW(mh, WM_MOUSEMOVE, 0, row_point(2));
    EXPECT(plat__win_tray_menu_hover() == -1, "菜单：分隔线不高亮");
    SendMessageW(mh, WM_KEYDOWN, VK_DOWN, 0);
    EXPECT(plat__win_tray_menu_hover() == 0, "菜单：↓ 选第 1 项");
    SendMessageW(mh, WM_KEYDOWN, VK_DOWN, 0);
    EXPECT(plat__win_tray_menu_hover() == 3, "菜单：↓ 跳过禁用项与分隔线");
    SendMessageW(mh, WM_KEYDOWN, VK_DOWN, 0);
    EXPECT(plat__win_tray_menu_hover() == 0, "菜单：↓ 循环");
    SendMessageW(mh, WM_KEYDOWN, VK_UP, 0);
    EXPECT(plat__win_tray_menu_hover() == 3, "菜单：↑ 循环到最后");
    g_tray_n = 0;
    SendMessageW(mh, WM_KEYDOWN, VK_RETURN, 0);
    wait_events(0, 100);
    EXPECT(plat__win_tray_menu_hwnd() == NULL && g_tray_n == 1 && g_tray_ids[0] == 3, "菜单：回车执行并关闭，回调 id 3");

    plat__win_tray_menu_open(400, 400, false);
    mh = (HWND)plat__win_tray_menu_hwnd();
    g_tray_n = 0;
    SendMessageW(mh, WM_LBUTTONUP, 0, row_point(2));
    wait_events(0, 50);
    EXPECT(plat__win_tray_menu_hwnd() != NULL && g_tray_n == 0, "菜单：点分隔线不执行、不关闭");
    SendMessageW(mh, WM_LBUTTONUP, 0, row_point(1));
    wait_events(0, 50);
    EXPECT(plat__win_tray_menu_hwnd() != NULL && g_tray_n == 0, "菜单：点禁用项不执行");
    SendMessageW(mh, WM_LBUTTONUP, 0, row_point(0));
    wait_events(0, 100);
    EXPECT(plat__win_tray_menu_hwnd() == NULL && g_tray_n == 1 && g_tray_ids[0] == 1, "菜单：点第 1 项执行，回调 id 1");

    plat__win_tray_menu_open(400, 400, false);
    g_tray_n = 0;
    SendMessageW((HWND)plat__win_tray_menu_hwnd(), WM_KEYDOWN, VK_ESCAPE, 0);
    wait_events(0, 100);
    EXPECT(plat__win_tray_menu_hwnd() == NULL && g_tray_n == 0, "菜单：Esc 关闭，不执行");

    /* 深色 */
    d.dark = true;
    plat_tray_set(&d);
    plat__win_tray_menu_open(400, 400, false);
    if (plat__win_tray_menu_bitmap(&w, &h, &bits, NULL, NULL)) {
        uint32_t c = bits[(h / 2) * w + w - g.pad_x / 2 - 2];
        EXPECT(((c >> 16) & 0xff) < 0x50, "菜单：深色底");
        snprintf(path, sizeof path, "%s\\menu-dark.bmp", dir);
        save_bmp(path, w, h, bits, 0x5b8fd0);
    }
    /* 菜单打开时内容变化（换语言）：关闭 */
    plat_tray_item items2[] = { { 1, "Show Chatly", false, false }, { 3, "Quit", false, false } };
    plat_tray_desc d2 = { "Chatly", false, true, { 0 }, items2, 2 };
    plat_tray_set(&d2);
    EXPECT(plat__win_tray_menu_hwnd() == NULL, "菜单：打开期间菜单内容变化时关闭");

    /* 资源管理器重启：TaskbarCreated → 重新添加 */
    int re = plat__win_tray_readds();
    plat__win_tray_taskbar_created();
    EXPECT(plat__win_tray_readds() == re + 1, "托盘：TaskbarCreated 后重新添加");

    plat_tray_remove();
    EXPECT(!plat_tray_shown() && plat__win_tray_hwnd() == NULL, "托盘：移除后宿主窗口销毁");
    plat__win_tray_callback(WM_CONTEXTMENU, 1, 1);   /* 已移除：无副作用 */
    EXPECT(plat__win_tray_menu_hwnd() == NULL, "托盘：移除后回调无效");
    plat_on_tray_command(NULL, NULL);
}

static void check_nowindow(const char *dir) {
    /* Toast 用探针专用 AUMID，结束时删除它的注册表项（T052） */
    plat__win_toast_set_aumid(PROBE_AUMID);
    plat__win_toast_unregister();
    plat_shell_start();
    plat_shell_start();
    plat_on_system_event(on_ev, NULL);
    EXPECT(plat_test_net_listening(), "IP 接口 / 地址变化通知已登记");
    check_net_debounce();
    check_toast();
    check_toast_rollback();
    check_badge_pixels(dir);
    check_tray(dir);
    char t[16];
    plat_badge_set_count(120);
    EXPECT(plat_test_badge_label(t, sizeof t) && strcmp(t, "99+") == 0, "角标记录 99+");
    plat_badge_set_count(0);
    EXPECT(plat_test_badge_label(t, sizeof t) && t[0] == 0, "角标清除");
    EXPECT(plat_request_attention(false) == PLAT_ATTENTION_UNAVAILABLE, "无窗口时请求注意不可用");

    char lock[1200], args[1400];
    snprintf(lock, sizeof lock, "%s\\instance.lock", dir);
    EXPECT(plat_single_instance_begin(lock) == PLAT_INSTANCE_PRIMARY, "主实例取得锁");
    snprintf(args, sizeof args, "secondary \"%s\"", lock);
    EXPECT(run_child(args) == 0, "副实例检测到已有实例并发出激活请求");
    EXPECT(wait_events(PLAT_EV_ACTIVATE_REQUEST, 2000) & PLAT_EV_ACTIVATE_REQUEST, "主实例收到 PLAT_EV_ACTIVATE_REQUEST");
    plat_single_instance_end();
    snprintf(args, sizeof args, "secondary-expect-primary \"%s\"", lock);
    EXPECT(run_child(args) == 0, "主实例退出后新进程成为主实例");
    /* 停止监听后显式发信号（上面的子进程成了主实例，并没有发信号，不能证明这一点）：命名事件已关闭，打不开 */
    char channel[96];
    EXPECT(plat_instance_channel(lock, channel, sizeof channel), "激活通道名");
    EXPECT(!plat__instance_signal(channel), "停止监听后通道已关闭（发信号失败）");
    EXPECT(!(wait_events(PLAT_EV_ACTIVATE_REQUEST, 500) & PLAT_EV_ACTIVATE_REQUEST), "停止监听后不再收到激活请求");
    /* 对照：重新监听后同样的信号能收到 */
    EXPECT(plat_single_instance_begin(lock) == PLAT_INSTANCE_PRIMARY, "重新取得锁并监听");
    EXPECT(plat__instance_signal(channel), "向通道发信号");
    EXPECT(wait_events(PLAT_EV_ACTIVATE_REQUEST, 2000) & PLAT_EV_ACTIVATE_REQUEST, "监听中收到同一信号");
    plat_single_instance_end();
    DeleteFileA(lock);
    plat_shell_stop();
    plat_shell_stop();
}

static cui_app *g_app;

/* 跑一帧（先投递唤醒，保证 cui_app_frame 不会一直等输入）；返回 cui_app_frame 的结果 */
static bool one_frame(void) {
    plat_wake();
    bool ok = cui_app_frame(g_app);
    if (ok) {
        plat_poll();
        cui_text(cui_app_ui(g_app), "shell probe");
    }
    return ok;
}

static bool style_visible(HWND h) { return (GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) != 0; }

typedef int(WINAPI *metrics_dpi_fn)(int, UINT);
static int sm_icon_at(int dpi) {
    metrics_dpi_fn f = (metrics_dpi_fn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi");
    return f ? f(SM_CXSMICON, (UINT)dpi) : MulDiv(16, dpi, 96);
}

/* T052：叠加图标（角标）、任务栏按钮重建、DPI 变化、关窗到托盘后从托盘恢复 */
static void check_window_t052(HWND h) {
    float s0 = cui_dpi_scale(cui_app_ui(g_app));
    int dpi0 = (int)(s0 * 96 + 0.5f);
    int b0 = plat__win_overlay_builds();
    plat_badge_set_count(5);
    printf("信息 叠加图标：SetOverlayIcon HRESULT=0x%08lx 尺寸 %d（窗口 DPI %d）\n", (unsigned long)plat__win_overlay_hr(),
           plat__win_overlay_size(), dpi0);
    EXPECT(plat__win_overlay_builds() == b0 + 1 && plat__win_overlay_size() == sm_icon_at(dpi0), "叠加图标：有窗口时按窗口 DPI 建图标");
    EXPECT(plat__win_overlay_hr() != 1, "叠加图标：已调用 ITaskbarList3::SetOverlayIcon");
    plat_badge_set_count(5);
    EXPECT(plat__win_overlay_builds() == b0 + 1, "叠加图标：角标不变不重建");
    SendMessageW(h, RegisterWindowMessageW(L"TaskbarButtonCreated"), 0, 0);
    EXPECT(plat__win_overlay_builds() == b0 + 2, "叠加图标：TaskbarButtonCreated 后重设");

    /* DPI 变化：模拟系统发来 WM_DPICHANGED（建议矩形按新 DPI 放大） */
    RECT r0, r1;
    GetWindowRect(h, &r0);
    int dpi1 = dpi0 == 144 ? 96 : 144;
    RECT want = { r0.left, r0.top, r0.left + MulDiv(r0.right - r0.left, dpi1, dpi0), r0.top + MulDiv(r0.bottom - r0.top, dpi1, dpi0) };
    SendMessageW(h, WM_DPICHANGED, MAKEWPARAM(dpi1, dpi1), (LPARAM)&want);
    one_frame();
    one_frame();
    GetWindowRect(h, &r1);
    float s1 = cui_dpi_scale(cui_app_ui(g_app));
    printf("信息 DPI：%d → %d，CUI 缩放 %.2f → %.2f，窗口 %ldx%ld → %ldx%ld\n", dpi0, dpi1, s0, s1, r0.right - r0.left,
           r0.bottom - r0.top, r1.right - r1.left, r1.bottom - r1.top);
    EXPECT(s1 > s0 * 1.4f || s1 < s0 / 1.4f, "DPI：CUI 按新 DPI 缩放");
    EXPECT(r1.right - r1.left == want.right - want.left && r1.bottom - r1.top == want.bottom - want.top, "DPI：窗口采用系统建议的矩形");
    EXPECT(plat__win_overlay_builds() == b0 + 3 && plat__win_overlay_size() == sm_icon_at(dpi1), "DPI：叠加图标按新 DPI 重建");
    SendMessageW(h, WM_DPICHANGED, MAKEWPARAM(dpi0, dpi0), (LPARAM)&r0);
    one_frame();
    EXPECT(plat__win_overlay_size() == sm_icon_at(dpi0), "DPI：改回后叠加图标恢复原尺寸");
    plat_badge_set_count(0);
    EXPECT(plat__win_overlay_size() == 0, "叠加图标：角标清零后移除");

    /* 关窗到托盘：WM_CLOSE 隐藏 → 托盘左键 → 恢复 + REOPEN */
    plat_tray_item items[] = { { 1, "Mostrar Chatly", false, false }, { 0, NULL, true, false }, { 2, "Salir", false, false } };
    plat_tray_desc d = { "Chatly", false, false, { 0 }, items, 3 };
    int tr = plat_tray_set(&d);
    printf("信息 托盘（有窗口）：结果 %d\n", tr);
    plat_set_close_keeps_running(true);
    SendMessageW(h, WM_CLOSE, 0, 0);
    one_frame();
    EXPECT(plat_window_hidden(), "关窗到托盘：窗口隐藏");
    g_events = 0;
    plat__win_tray_callback(0x400 /* NIN_SELECT */, 10, 10);
    one_frame();
    EXPECT(!plat_window_hidden() && style_visible(h) && (g_events & PLAT_EV_REOPEN) && (g_events & PLAT_EV_WINDOW_SHOWN),
           "关窗到托盘：托盘左键恢复窗口（REOPEN + WINDOW_SHOWN）");
    plat_set_close_keeps_running(false);
    plat_tray_remove();
}

/* 窗口位置记忆（真实保存与恢复，含 DPI 变化）：非无干扰窗口会保存位置，只允许在会话 0（SSH，不在任何可见桌面上）运行 */
static cui_app *placement_open(void) {
    g_app = plat_window_create(&(plat_window_desc){ .title = "shell-probe-place", .width = 480, .height = 320, .min_width = 320,
                                                    .min_height = 240, .state_file = "shell-probe-place.txt" });
    for (int i = 0; g_app && i < 3; i++) one_frame();
    return g_app;
}

static void check_window_placement(const char *dir) {
    DWORD sid = 1;
    ProcessIdToSessionId(GetCurrentProcessId(), &sid);
    if (sid != 0) {
        printf("拒绝：window-placement 会开普通窗口，只在会话 0（SSH）运行\n");
        g_fail++;
        return;
    }
    _putenv_s("CHATLY_NO_DISTURB", "0");
    char state[1300];
    snprintf(state, sizeof state, "%s\\shell-probe-place.txt", dir);
    DeleteFileA(state);
    EXPECT(placement_open() != NULL && !plat_no_disturb(), "位置：创建普通窗口（会话 0）");
    if (!g_app) return;
    HWND h = (HWND)cui_app_native_window(g_app);
    SetWindowPos(h, NULL, 210, 160, 640, 430, SWP_NOZORDER | SWP_NOACTIVATE);
    one_frame();
    RECT a;
    GetWindowRect(h, &a);
    plat_window_destroy(g_app);
    g_app = NULL;
    EXPECT(GetFileAttributesA(state) != INVALID_FILE_ATTRIBUTES, "位置：关闭时写入位置文件");
    EXPECT(placement_open() != NULL, "位置：重新打开");
    if (!g_app) return;
    h = (HWND)cui_app_native_window(g_app);
    RECT b;
    GetWindowRect(h, &b);
    printf("信息 位置：保存 (%ld,%ld %ldx%ld) → 恢复 (%ld,%ld %ldx%ld)\n", a.left, a.top, a.right - a.left, a.bottom - a.top, b.left, b.top,
           b.right - b.left, b.bottom - b.top);
    EXPECT(b.left == a.left && b.top == a.top && b.right - b.left == a.right - a.left && b.bottom - b.top == a.bottom - a.top,
           "位置：下次打开恢复到同一位置与尺寸");
    /* DPI 变化后保存：恢复时逻辑尺寸不变（按当前 DPI 换算） */
    float s0 = cui_dpi_scale(cui_app_ui(g_app));
    RECT want = { b.left, b.top, b.left + (b.right - b.left) * 3 / 2, b.top + (b.bottom - b.top) * 3 / 2 };
    SendMessageW(h, WM_DPICHANGED, MAKEWPARAM(144, 144), (LPARAM)&want);
    one_frame();
    one_frame();
    float s1 = cui_dpi_scale(cui_app_ui(g_app));
    RECT c;
    GetWindowRect(h, &c);
    plat_window_destroy(g_app);
    g_app = NULL;
    EXPECT(placement_open() != NULL, "位置：DPI 变化后关闭并重新打开");
    if (!g_app) return;
    h = (HWND)cui_app_native_window(g_app);
    RECT e;
    GetWindowRect(h, &e);
    float s2 = cui_dpi_scale(cui_app_ui(g_app));
    printf("信息 位置：DPI %.2f→%.2f 时 (%ld,%ld %ldx%ld)，重开（DPI %.2f）→ (%ld,%ld %ldx%ld)\n", s0, s1, c.left, c.top, c.right - c.left,
           c.bottom - c.top, s2, e.left, e.top, e.right - e.left, e.bottom - e.top);
    EXPECT(e.left == c.left && e.top == c.top, "位置：DPI 变化后保存的位置被恢复");
    /* 模拟的 WM_DPICHANGED 只改 CUI 缩放，显示器 DPI 仍是 96，保存的逻辑尺寸含 96 DPI 窗框的换算差（真实换显示器时两者一致），
     * 所以这里核对“恢复时按当前 DPI 应用位置文件里的逻辑内容尺寸”，不核对往返前后相等。 */
    plat_window_state st;
    RECT ec;
    GetClientRect(h, &ec);
    bool loaded = plat_window_state_load(state, &st);
    printf("信息 位置文件：逻辑 %dx%d，恢复后客户区 %ldx%ld（缩放 %.2f）\n", st.width, st.height, ec.right, ec.bottom, s2);
    EXPECT(loaded && abs((int)ec.right - (int)(st.width * s2 + 0.5f)) <= 1 && abs((int)ec.bottom - (int)(st.height * s2 + 0.5f)) <= 1,
           "位置：恢复时按当前 DPI 应用保存的逻辑内容尺寸");
    plat_window_destroy(g_app);
    g_app = NULL;
    DeleteFileA(state);
}

/* 托盘菜单“退出”结束界面循环（plat_quit） */
static void on_quit_cmd(int id, void *user) {
    (void)user;
    if (id == 2) plat_quit();
}

static void check_window_quit(void) {
    _putenv_s("CHATLY_NO_DISTURB", "1");
    g_app = plat_window_create(&(plat_window_desc){ .title = "shell-probe-quit", .width = 480, .height = 320, .min_width = 320,
                                                    .min_height = 240, .no_disturb_default = 1 });
    EXPECT(g_app != NULL, "窗口：创建（无干扰）");
    if (!g_app) return;
    for (int i = 0; i < 2; i++) one_frame();
    plat_tray_item items[] = { { 1, "Mostrar Chatly", false, false }, { 2, "Salir", false, false } };
    plat_tray_desc d = { "Chatly", false, false, { 0 }, items, 2 };
    plat_tray_set(&d);
    plat_on_tray_command(on_quit_cmd, NULL);
    plat_set_close_keeps_running(true);
    SendMessageW((HWND)cui_app_native_window(g_app), WM_CLOSE, 0, 0);
    EXPECT(one_frame() && plat_window_hidden(), "退出：关窗驻留后循环继续");
    plat__win_tray_menu_open(300, 300, false);
    HWND mh = (HWND)plat__win_tray_menu_hwnd();
    SendMessageW(mh, WM_KEYDOWN, VK_UP, 0);   /* 从尾部选中“Salir” */
    SendMessageW(mh, WM_KEYDOWN, VK_RETURN, 0);
    bool ended = !one_frame();
    if (!ended) ended = !one_frame();
    EXPECT(ended, "退出：托盘菜单“退出” → plat_quit 结束界面循环");
    plat_window_destroy(g_app);
    g_app = NULL;
    EXPECT(!plat_tray_shown() && plat__win_tray_hwnd() == NULL, "退出：销毁窗口时托盘图标随之移除");
}

static void check_window(void) {
    _putenv_s("CHATLY_NO_DISTURB", "1");
    g_app = plat_window_create(&(plat_window_desc){ .title = "shell-probe", .width = 480, .height = 320, .min_width = 320,
                                                    .min_height = 240, .state_file = "shell-probe-window.txt", .no_disturb_default = 1 });
    EXPECT(g_app != NULL, "窗口：创建（无干扰）");
    if (!g_app) return;
    HWND h = (HWND)cui_app_native_window(g_app);
    plat_on_system_event(on_ev, NULL);
    for (int i = 0; i < 3; i++) one_frame();

    /* 睡眠唤醒：系统发给顶层窗口的电源广播 */
    g_events = 0;
    SendMessageW(h, WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0);
    one_frame();
    EXPECT(g_events & PLAT_EV_RESUMED, "WM_POWERBROADCAST 恢复 → PLAT_EV_RESUMED");
    g_events = 0;
    SendMessageW(h, WM_POWERBROADCAST, PBT_APMSUSPEND, 0);
    one_frame();
    EXPECT(!(g_events & PLAT_EV_RESUMED), "进入睡眠不算唤醒");

    check_window_t052(h);

    /* 关窗驻留 */
    plat_set_close_keeps_running(true);
    g_events = 0;
    SendMessageW(h, WM_CLOSE, 0, 0);
    bool alive = one_frame();
    EXPECT(alive, "开驻留：WM_CLOSE 后界面循环继续");
    EXPECT(plat_window_hidden() && !style_visible(h), "开驻留：窗口已隐藏");
    EXPECT(g_events & PLAT_EV_WINDOW_HIDDEN, "开驻留：发出 PLAT_EV_WINDOW_HIDDEN");
    EXPECT(!plat_app_active(), "开驻留隐藏后：不算用户在看");
    EXPECT(plat_request_attention(false) == PLAT_ATTENTION_SKIPPED_ACTIVE, "无干扰模式下不闪烁任务栏");

    /* 另一实例的激活请求：恢复显示（无干扰下不激活） */
    g_events = 0;
    plat_sys_post(PLAT_EV_ACTIVATE_REQUEST);
    one_frame();
    plat_test_window_info info;
    plat_test_window_info_get(g_app, &info);
    EXPECT(!plat_window_hidden() && style_visible(h), "激活请求：窗口恢复显示");
    EXPECT((g_events & PLAT_EV_ACTIVATE_REQUEST) && (g_events & PLAT_EV_WINDOW_SHOWN), "激活请求：回调 ACTIVATE_REQUEST 与 WINDOW_SHOWN");
    EXPECT(!info.focused && info.no_activate, "激活请求：无干扰模式下仍未激活");
    EXPECT(!plat_app_active(), "未激活的窗口：不算用户在看");

    /* 关闭驻留后正常退出 */
    plat_set_close_keeps_running(false);
    SendMessageW(h, WM_CLOSE, 0, 0);
    bool ended = !one_frame();
    EXPECT(ended, "未开驻留：WM_CLOSE 结束界面循环");
    plat_window_destroy(g_app);
    g_app = NULL;
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "nowindow";
    if (strcmp(mode, "secondary") == 0 && argc > 2) return plat_single_instance_begin(argv[2]) == PLAT_INSTANCE_SECONDARY ? 0 : 1;
    if (strcmp(mode, "secondary-expect-primary") == 0 && argc > 2) {
        int r = plat_single_instance_begin(argv[2]);
        plat_single_instance_end();
        return r == PLAT_INSTANCE_PRIMARY ? 0 : 1;
    }
    char dir[1200];
    if (!getenv("CHATLY_DATA_DIR") || !*getenv("CHATLY_DATA_DIR")) {
        char exe[1024];
        if (!chatly_exe_dir(exe, sizeof exe)) snprintf(exe, sizeof exe, ".");
        snprintf(dir, sizeof dir, "%s\\shell-probe-data", exe);
        _putenv_s("CHATLY_DATA_DIR", dir);
    }
    snprintf(dir, sizeof dir, "%s", getenv("CHATLY_DATA_DIR"));
    plat_mkdirs(dir);
    if (strcmp(mode, "nowindow") == 0) check_nowindow(dir);
    else if (strcmp(mode, "window") == 0) check_window();
    else if (strcmp(mode, "window-quit") == 0) check_window_quit();
    else if (strcmp(mode, "window-placement") == 0) check_window_placement(dir);
    else { fprintf(stderr, "用法：platform_shell_probe nowindow|window|window-quit|window-placement\n"); return 2; }
    printf("{\"probe\":\"platform_shell\",\"mode\":\"%s\",\"pass\":%d,\"fail\":%d}\n", mode, g_pass, g_fail);
    return g_fail ? 1 : 0;
}
