/* 默认数据目录（022 T075，见 chatly_core.h cc_default_data_dir）。只算路径，不创建、不读写。 */
#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "chatly_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pwd.h>
#include <unistd.h>
#endif

/* 正式版与 dev 版各用各的目录，都不与 Flutter 版、desktop-macos 的 .dev 实例重合：
 *   macOS   正式 ~/Library/Application Support/com.redcode.redcodeImDesktop/cui
 *           dev  ~/Library/Application Support/com.redcode.redcodeImDesktop.cui-dev
 *   Windows 正式 %APPDATA%\com.redcode\Chatly\cui（Flutter 版数据在其上一级，CUI 版放子目录，不混用文件）
 *           dev  %APPDATA%\Chatly-cui-dev
 *   其他    $XDG_DATA_HOME 或 ~/.local/share 下 chatly-cui / chatly-cui-dev */
#if defined(_WIN32)
#define DIR_NORMAL "com.redcode\\Chatly\\cui"
#define DIR_DEV "Chatly-cui-dev"
#elif defined(__APPLE__)
#define DIR_NORMAL "Library/Application Support/com.redcode.redcodeImDesktop/cui"
#define DIR_DEV "Library/Application Support/com.redcode.redcodeImDesktop.cui-dev"
#else
#define DIR_NORMAL "chatly-cui"
#define DIR_DEV "chatly-cui-dev"
#endif

static int put(char *out, size_t cap, const char *base, const char *sep, const char *leaf) {
    int n = snprintf(out, cap, "%s%s%s", base, sep, leaf);
    if (n < 0 || (size_t)n >= cap) {
        out[0] = 0;
        return CC_ERR_TOO_BIG;
    }
    return 0;
}

#ifdef _WIN32
/* 环境变量按 UTF-16 读再转 UTF-8（getenv 是 ANSI 代码页，非 ASCII 用户名会乱码） */
static bool wenv_utf8(const wchar_t *name, char *out, size_t cap) {
    wchar_t w[1024];
    DWORD n = GetEnvironmentVariableW(name, w, (DWORD)(sizeof w / sizeof w[0]));
    if (n == 0 || n >= sizeof w / sizeof w[0]) return false;
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 0 && out[0];
}
#endif

int cc_default_data_dir(bool dev, char *out, size_t cap) {
    if (!out || !cap) return CC_ERR_INVALID;
    out[0] = 0;
    const char *leaf = dev ? DIR_DEV : DIR_NORMAL;
#ifdef _WIN32
    char base[3072];
    if (wenv_utf8(L"CHATLY_DATA_DIR", base, sizeof base)) return put(out, cap, base, "", "");
    if (!wenv_utf8(L"APPDATA", base, sizeof base)) return CC_ERR_IO;
    size_t bl = strlen(base);
    return put(out, cap, base, base[bl - 1] == '\\' || base[bl - 1] == '/' ? "" : "\\", leaf);
#else
    const char *env = getenv("CHATLY_DATA_DIR");
    if (env && *env) return put(out, cap, env, "", "");
#ifndef __APPLE__
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && *xdg == '/') return put(out, cap, xdg, xdg[strlen(xdg) - 1] == '/' ? "" : "/", leaf);
#endif
    const char *home = getenv("HOME");
    if (!home || !*home) {
        struct passwd *pw = getpwuid(getuid());
        home = pw ? pw->pw_dir : NULL;
    }
    if (!home || !*home) return CC_ERR_IO;
    const char *sep = home[strlen(home) - 1] == '/' ? "" : "/";
#ifdef __APPLE__
    return put(out, cap, home, sep, leaf);
#else
    char base[2048];
    if (put(base, sizeof base, home, sep, ".local/share") != 0) return CC_ERR_TOO_BIG;
    return put(out, cap, base, "/", leaf);
#endif
#endif
}
