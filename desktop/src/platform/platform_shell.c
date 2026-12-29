/* 单实例的公共流程（022 T051）：锁文件（platform_shell_common.c）+ 各平台的激活通道（plat__instance_listen / signal）。 */
#include "platform.h"
#include "platform_common.h"
#include "platform_shell_internal.h"

#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

static plat_instance_lock *g_lock;
static bool g_listening;

static bool do_signal(const char *channel, void *user) { (void)user; return plat__instance_signal(channel); }
static void do_sleep(int ms, void *user) {
    (void)user;
#if defined(_WIN32)
    Sleep((DWORD)ms);
#else
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
#endif
}

int plat_single_instance_begin(const char *lock_path) {
    if (g_lock) return PLAT_INSTANCE_PRIMARY;
    char path[2048];
    if (lock_path && *lock_path) {
        snprintf(path, sizeof path, "%s", lock_path);
    } else {
        char dir[1536];
        if (!plat_data_dir(dir, sizeof dir) || !plat_mkdirs(dir)) return PLAT_INSTANCE_ERROR;
        snprintf(path, sizeof path, "%s/instance.lock", dir);
    }
    char channel[96];
    if (!plat_instance_channel(path, channel, sizeof channel)) return PLAT_INSTANCE_ERROR;
    int r;
    plat_instance_ops ops = { do_signal, do_sleep, NULL };
    g_lock = plat_instance_acquire(path, channel, &ops, &r);   /* 副实例发不出激活请求时等 200 毫秒重试取锁 */
    if (r == PLAT_INSTANCE_PRIMARY) g_listening = plat__instance_listen(channel);
    return r;
}

void plat_single_instance_end(void) {
    if (g_listening) plat__instance_unlisten();
    g_listening = false;
    plat_instance_lock_release(g_lock);
    g_lock = NULL;
}
