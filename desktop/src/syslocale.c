#include "syslocale.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>

int sys_preferred_languages(char tags[][32], int max) {
    CFArrayRef arr = CFLocaleCopyPreferredLanguages();
    if (!arr) return 0;
    int n = 0;
    CFIndex count = CFArrayGetCount(arr);
    for (CFIndex i = 0; i < count && n < max; i++) {
        CFStringRef s = CFArrayGetValueAtIndex(arr, i);
        if (s && CFStringGetCString(s, tags[n], 32, kCFStringEncodingUTF8)) n++;
    }
    CFRelease(arr);
    return n;
}

#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

int sys_preferred_languages(char tags[][32], int max) {
    ULONG num = 0, len = 0;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &num, NULL, &len) || len == 0) return 0;
    WCHAR *buf = malloc(len * sizeof(WCHAR));
    if (!buf) return 0;
    int n = 0;
    if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &num, buf, &len)) {
        for (WCHAR *p = buf; *p && n < max; p += wcslen(p) + 1)
            if (WideCharToMultiByte(CP_UTF8, 0, p, -1, tags[n], 32, NULL, NULL) > 0) n++;
    }
    free(buf);
    return n;
}

#else

int sys_preferred_languages(char tags[][32], int max) {
    static const char *const VARS[] = { "LC_ALL", "LC_MESSAGES", "LANG" };
    for (int i = 0; i < 3 && max > 0; i++) {
        const char *v = getenv(VARS[i]);
        if (!v || !*v || strcmp(v, "C") == 0 || strcmp(v, "POSIX") == 0) continue;
        snprintf(tags[0], 32, "%s", v);
        char *dot = strchr(tags[0], '.');
        if (dot) *dot = 0;
        return 1;
    }
    return 0;
}
#endif
