/* Windows 系统 DLL 的加载规则（022 T062 独立复核）：安装目录与当前目录可能被写入同名 DLL，按裸名 LoadLibrary 会按默认搜索
 * 顺序先找它们。入口最早调用 plat_win_lock_dll_search，之后按名字加载的系统 DLL 一律走 plat_win_load_system_dll，只从
 * System32 取。CUI 版不带任何 DLL（安装包校验），所以收紧搜索路径不影响自己的文件。 */
#pragma once
#ifdef _WIN32
#include <windows.h>

#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif

/* 进程默认 DLL 搜索路径只留 System32（Windows 8 起的 API，按需取地址，旧系统静默忽略） */
static inline void plat_win_lock_dll_search(void) {
    typedef BOOL(WINAPI * set_default_fn)(DWORD);
    HMODULE k = GetModuleHandleW(L"kernel32.dll");
    set_default_fn f = k ? (set_default_fn)(void *)GetProcAddress(k, "SetDefaultDllDirectories") : NULL;
    if (f) f(LOAD_LIBRARY_SEARCH_SYSTEM32);
}
/* 只从 System32 加载系统 DLL（name 为裸文件名） */
static inline HMODULE plat_win_load_system_dll(const wchar_t *name) {
    return LoadLibraryExW(name, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
}
#endif
