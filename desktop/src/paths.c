#include "paths.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <limits.h>
#else
#include <unistd.h>
#include <limits.h>
#endif

static int strip_last_component(char *p) {
    char *a = strrchr(p, '/');
#if defined(_WIN32)
    char *b = strrchr(p, '\\');
    if (b && (!a || b > a)) a = b;
#endif
    if (!a) return 0;
    *a = 0;
    return 1;
}

int chatly_exe_dir(char *out, size_t cap) {
    if (!out || cap == 0) return 0;
    out[0] = 0;
#if defined(_WIN32)
    wchar_t w[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(NULL, w, (DWORD)(sizeof w / sizeof w[0]));
    if (n == 0 || n >= sizeof w / sizeof w[0]) return 0;
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) == 0) return 0;
#elif defined(__APPLE__)
    char raw[PATH_MAX * 2];
    uint32_t size = sizeof raw;
    if (_NSGetExecutablePath(raw, &size) != 0) return 0;
    char real[PATH_MAX];
    const char *src = realpath(raw, real) ? real : raw;
    if (strlen(src) + 1 > cap) return 0;
    memcpy(out, src, strlen(src) + 1);
#else
    ssize_t n = readlink("/proc/self/exe", out, cap - 1);
    if (n <= 0) return 0;
    out[n] = 0;
#endif
    return strip_last_component(out);
}

/* 随包资源的根目录：一般是可执行文件目录；macOS .app 包里可执行文件在 Contents/MacOS，
 * 资源按包规范放在 Contents/Resources（022 T061，desktop/packaging/macos）。 */
static int resource_dir(char *out, size_t cap) {
    if (!chatly_exe_dir(out, cap)) return 0;
#if defined(__APPLE__)
    static const char tail[] = "/Contents/MacOS";
    size_t n = strlen(out), t = sizeof tail - 1;
    if (n >= t && strcmp(out + n - t, tail) == 0 && n - t + sizeof "/Contents/Resources" <= cap)
        memcpy(out + n - t, "/Contents/Resources", sizeof "/Contents/Resources");
#endif
    return 1;
}

void chatly_assets_dir(char *out, size_t cap) {
    const char *env = getenv("CHATLY_ASSETS");
    if (env && *env) { snprintf(out, cap, "%s", env); return; }
    char dir[2048];
    if (resource_dir(dir, sizeof dir)) { snprintf(out, cap, "%s/assets", dir); return; }
    snprintf(out, cap, "assets");
}

void chatly_fixture_path(const char *name, char *out, size_t cap) {
    const char *env = getenv("CHATLY_FIXTURE");
    if (env && *env) { snprintf(out, cap, "%s", env); return; }
    char dir[2048];
    if (resource_dir(dir, sizeof dir)) { snprintf(out, cap, "%s/fixtures/%s", dir, name); return; }
    snprintf(out, cap, "fixtures/%s", name);
}
