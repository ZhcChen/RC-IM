/* 平台系统集成 Linux 桩（022 T051 同名接口，只保证可编译）：通知不可用、角标只记录、没有睡眠 / 网络监听与激活通道
 * （单实例锁本身在 platform_shell_common.c，可用；副实例发不出激活请求，只退出）、关窗驻留不生效。 */
#include <stdio.h>
#include <unistd.h>

#include "platform.h"
#include "platform_shell_internal.h"

static char g_badge_text[8];

static int sys_auth(void *user) { (void)user; return PLAT_NOTIFY_AUTH_UNAVAILABLE; }
static void set_badge(const char *text) { snprintf(g_badge_text, sizeof g_badge_text, "%s", text ? text : ""); }
static void restore_window(void) {}

void plat_shell_start(void) {
    static const plat_shell_hooks hooks = { plat_wake, restore_window, set_badge };
    plat__shell_set_hooks(&hooks);
    static const plat_notify_backend sys = { sys_auth, NULL, NULL, NULL, NULL, NULL };
    plat__shell_set_system_backend(&sys);
}
void plat_shell_stop(void) {}

bool plat_test_badge_label(char *out, size_t cap) {
    if (!out || cap == 0) return false;
    snprintf(out, cap, "%s", g_badge_text);
    return true;
}

int plat_request_attention(bool critical) { (void)critical; return PLAT_ATTENTION_UNAVAILABLE; }
bool plat_app_active(void) { return false; }   /* 没有窗口跟踪：按“不在看”，交给通知规则 */

bool plat__instance_listen(const char *channel) { (void)channel; return false; }
void plat__instance_unlisten(void) {}
bool plat__instance_signal(const char *channel) { (void)channel; return false; }

void plat__shell_attach_window(void *native_window) { (void)native_window; }
void plat__shell_detach_window(void) {}
bool plat_window_hide(void) { return false; }
bool plat_window_show(void) { return false; }
bool plat_window_hidden(void) { return false; }
void plat__shell_prelaunch(void) {}

/* 托盘（022 T052）：Linux 不支持 */
int plat_tray_set(const plat_tray_desc *d) {
    return plat_tray_validate(d) == PLAT_TRAY_OK ? PLAT_TRAY_UNAVAILABLE : PLAT_TRAY_INVALID;
}
void plat_tray_remove(void) {}
bool plat_tray_shown(void) { return false; }

bool plat_open_new_instance(void) {
    char path[4096];
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1);
    if (n <= 0) return false;
    path[n] = 0;
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        setsid();
        char *argv[] = { path, NULL };
        execv(path, argv);
        _exit(127);
    }
    return true;
}

/* 应用菜单（022 T051b）：只有 macOS 有屏幕顶部菜单栏 */
bool plat_app_menu_set(const plat_app_menu_text *t) {
    (void)t;
    return false;
}
