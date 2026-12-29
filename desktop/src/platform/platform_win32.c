/* 平台最小层 Windows 实现（022 T093 / T009 / T032 / T094，Windows 10+，只用 Win32 / shell / comdlg / WIC；dwmapi、shcore 按需动态加载）。 */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform_win_dll.h"
#include "image.h"
#include "platform_internal.h"
#include "platform_shell_internal.h"
#include "wake.h"

static HWND volatile g_hwnd;
static WNDPROC g_orig_proc;
static LONG volatile g_wake_pending;   /* 1 = 已投递 WM_NULL、界面尚未 plat_poll */
static int g_theme_changed;            /* 只在界面线程读写 */

/* ---------------- 唤醒 ---------------- */

static volatile LONG g_wake_posts;

void plat_wake(void) {
    HWND h = g_hwnd;
    if (!h) return;
    if (InterlockedExchange(&g_wake_pending, 1)) return;   /* 已有一次唤醒在路上 */
    InterlockedIncrement(&g_wake_posts);
    if (!PostMessageW(h, WM_NULL, 0, 0)) InterlockedExchange(&g_wake_pending, 0);   /* 队列满等失败：允许下次再投 */
}

long plat_test_wake_posts(void) { return InterlockedCompareExchange(&g_wake_posts, 0, 0); }

void plat__wake_rearm(void) { InterlockedExchange(&g_wake_pending, 0); }

/* T006 原型接口（wake.h），保留给探针与核心文档 */
void chatly_wake_init(cui_app *app) { (void)app; }
void chatly_wake(void) { plat_wake(); }

/* ---------------- 深浅色 ---------------- */

int plat_system_dark(void) {
    HKEY key;
    DWORD value = 1, size = sizeof value;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_READ,
                      &key) != ERROR_SUCCESS)
        return -1;
    LONG r = RegQueryValueExW(key, L"AppsUseLightTheme", NULL, NULL, (LPBYTE)&value, &size);
    RegCloseKey(key);
    if (r != ERROR_SUCCESS) return -1;
    return value == 0 ? 1 : 0;
}

int plat__theme_poll(void) {
    if (!g_theme_changed) return -1;
    g_theme_changed = 0;
    return plat_system_dark();
}

typedef HRESULT(WINAPI *dwm_set_attr_fn)(HWND, DWORD, LPCVOID, DWORD);

void plat_window_set_dark(cui_app *app, bool dark) {
    HWND h = app ? (HWND)cui_app_native_window(app) : g_hwnd;
    if (!h) return;
    static dwm_set_attr_fn set_attr;
    static bool loaded;
    if (!loaded) {
        loaded = true;
        HMODULE m = plat_win_load_system_dll(L"dwmapi.dll");
        if (m) set_attr = (dwm_set_attr_fn)(void *)GetProcAddress(m, "DwmSetWindowAttribute");
    }
    if (!set_attr) return;
    BOOL v = dark ? TRUE : FALSE;
    /* DWMWA_USE_IMMERSIVE_DARK_MODE：20（Windows 10 20H1 起），更早的 1809–1909 为 19 */
    if (FAILED(set_attr(h, 20, &v, sizeof v))) set_attr(h, 19, &v, sizeof v);
}

/* ---------------- 窗口 ---------------- */

/* 子类化 CUI 的窗口过程，只旁听系统设置变化，其余原样交还。 */
static LRESULT CALLBACK sub_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    intptr_t handled;   /* 关窗驻留、睡眠唤醒（T051，platform_shell_win32.c） */
    if (plat__shell_wndproc(hwnd, msg, (uintptr_t)wp, (intptr_t)lp, &handled)) return (LRESULT)handled;
    if (msg == WM_SETTINGCHANGE && lp && lstrcmpW((LPCWSTR)lp, L"ImmersiveColorSet") == 0) g_theme_changed = 1;
    return CallWindowProcW(g_orig_proc, hwnd, msg, wp, lp);
}

void plat__attach(cui_app *app) {
    HWND h = (HWND)cui_app_native_window(app);
    g_orig_proc = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)sub_proc);
    g_hwnd = h;
}

void plat__detach(cui_app *app) {
    HWND h = (HWND)cui_app_native_window(app);
    g_hwnd = NULL;
    if (h && g_orig_proc) SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)g_orig_proc);
    g_orig_proc = NULL;
}

typedef HRESULT(WINAPI *dpi_for_monitor_fn)(HMONITOR, int, UINT *, UINT *);

typedef struct { plat_monitor *out; int cap, n; dpi_for_monitor_fn dpi; } mon_enum;

static BOOL CALLBACK mon_cb(HMONITOR m, HDC dc, LPRECT r, LPARAM data) {
    (void)dc; (void)r;
    mon_enum *e = (mon_enum *)data;
    if (e->n >= e->cap) return FALSE;
    MONITORINFO mi;
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(m, &mi)) return TRUE;
    UINT dx = 96, dy = 96;
    if (!e->dpi || FAILED(e->dpi(m, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy)) || dx == 0) dx = 96;
    plat_monitor pm = { { mi.rcWork.left, mi.rcWork.top, mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top },
                        (float)dx / 96.0f };
    if (mi.dwFlags & MONITORINFOF_PRIMARY) {   /* 主显示器放第一个 */
        memmove(e->out + 1, e->out, (size_t)e->n * sizeof *e->out);
        e->out[0] = pm;
    } else {
        e->out[e->n] = pm;
    }
    e->n++;
    return TRUE;
}

int plat__monitors(plat_monitor *out, int cap) {
    mon_enum e = { out, cap, 0, NULL };
    HMODULE shcore = plat_win_load_system_dll(L"shcore.dll");
    if (shcore) e.dpi = (dpi_for_monitor_fn)(void *)GetProcAddress(shcore, "GetDpiForMonitor");
    EnumDisplayMonitors(NULL, NULL, mon_cb, (LPARAM)&e);
    if (shcore) FreeLibrary(shcore);
    return e.n;
}

plat_insets plat__frame_insets(cui_app *app) {
    HWND h = (HWND)cui_app_native_window(app);
    RECT wr, cr;
    POINT o = { 0, 0 };
    plat_insets in = { 0, 0, 0, 0 };
    if (!GetWindowRect(h, &wr) || !GetClientRect(h, &cr) || !ClientToScreen(h, &o)) return in;
    in.left = o.x - wr.left;
    in.top = o.y - wr.top;
    in.right = wr.right - (o.x + cr.right);
    in.bottom = wr.bottom - (o.y + cr.bottom);
    return in;
}

typedef UINT(WINAPI *dpi_for_window_fn)(HWND);

void plat__set_size(cui_app *app, int width, int height) {
    HWND h = (HWND)cui_app_native_window(app);
    static dpi_for_window_fn dpi_for_window;
    static bool loaded;
    if (!loaded) {
        loaded = true;
        dpi_for_window = (dpi_for_window_fn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    }
    UINT dpi = dpi_for_window ? dpi_for_window(h) : 96;
    float scale = (float)(dpi ? dpi : 96) / 96.0f;
    plat_insets f = plat__frame_insets(app);
    /* 同 CUI 的 set_size，但带 SWP_NOACTIVATE：恢复位置或无干扰模式下调整尺寸都不应激活窗口 */
    SetWindowPos(h, NULL, 0, 0, (int)(width * scale + 0.5f) + f.left + f.right, (int)(height * scale + 0.5f) + f.top + f.bottom,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void plat__show_normal(cui_app *app, bool maximized) {
    HWND h = (HWND)cui_app_native_window(app);
    /* SW_SHOWDEFAULT 遵从启动方的 STARTUPINFO（例如快捷方式设为最小化运行），同 CUI */
    ShowWindow(h, maximized ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT);
    UpdateWindow(h);
}

void plat__before_create(bool no_disturb) { (void)no_disturb; }   /* Windows 隐藏创建本身不激活 */

void plat__show_no_disturb(cui_app *app) {
    HWND h = (HWND)cui_app_native_window(app);
    /* 不激活、不进任务栏与 Alt+Tab */
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    ex = (ex | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW) & ~(LONG_PTR)WS_EX_APPWINDOW;
    SetWindowLongPtrW(h, GWL_EXSTYLE, ex);
    RECT wr;
    GetWindowRect(h, &wr);
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    /* 放到虚拟桌面左侧之外、置底，并以不激活的方式显示。
     * 用 SetWindowPos(SWP_SHOWWINDOW | SWP_NOACTIVATE)，与 ShowWindow(SW_SHOWNOACTIVATE) 效果相同，但不受“进程第一次
     * ShowWindow 可能被启动方 STARTUPINFO.wShowWindow 替换”的影响（从资源管理器启动时替换值为 SW_SHOWNORMAL，会激活）。 */
    SetWindowPos(h, HWND_BOTTOM, vx - (wr.right - wr.left) - 400, vy, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

/* ---------------- UTF-8 / UTF-16 ---------------- */

static wchar_t *widen(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = malloc((size_t)n * sizeof *w);
    if (w && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n) <= 0) { free(w); w = NULL; }
    return w;
}

void plat_fatal_notice(const char *title, const char *message) {
    wchar_t *wt = widen(title ? title : "Chatly");
    wchar_t *wm = widen(message ? message : "");
    MessageBoxW(NULL, wm ? wm : L"", wt ? wt : L"Chatly", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    free(wt);
    free(wm);
}

/* 转 UTF-8；len = 最多读的 UTF-16 单元数，遇到 NUL 提前结束（剪贴板数据不一定以 NUL 结尾） */
static char *narrow_n(const wchar_t *w, size_t len) {
    size_t m = 0;
    while (m < len && w[m]) m++;
    if (m > 0x3fffffff) return NULL;
    int n = m ? WideCharToMultiByte(CP_UTF8, 0, w, (int)m, NULL, 0, NULL, NULL) : 0;
    if (m && n <= 0) return NULL;
    char *s = malloc((size_t)n + 1);
    if (!s) return NULL;
    if (m && WideCharToMultiByte(CP_UTF8, 0, w, (int)m, s, n, NULL, NULL) <= 0) { free(s); return NULL; }
    s[n] = 0;
    return s;
}

/* ---------------- 链接 ---------------- */

bool plat__open_url_native(const char *url) {
    wchar_t *w = widen(url);
    if (!w) return false;
    bool ok = (INT_PTR)ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL) > 32;
    free(w);
    return ok;
}

/* ---------------- 剪贴板 ---------------- */

void plat_test_use_private_clipboard(bool on) { (void)on; }

static bool open_clipboard(void) {
    for (int i = 0; i < 10; i++) {   /* 别的程序正占用时稍等重试，最多约 100 ms */
        if (OpenClipboard(g_hwnd)) return true;
        Sleep(10);
    }
    return false;
}

char *plat_clipboard_get_text(void) {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !open_clipboard()) return NULL;
    char *out = NULL;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *w = h ? (const wchar_t *)GlobalLock(h) : NULL;
    if (w) {
        out = narrow_n(w, GlobalSize(h) / sizeof *w);   /* 按句柄大小限长，不信任 NUL 结尾 */
        GlobalUnlock(h);
    }
    CloseClipboard();
    if (out) plat_text_crlf_to_lf(out);
    return out;
}

bool plat_clipboard_set_text(const char *utf8) {
    if (!utf8) return false;
    char *crlf = plat_text_lf_to_crlf(utf8);
    wchar_t *w = crlf ? widen(crlf) : NULL;
    free(crlf);
    if (!w) return false;
    size_t bytes = (wcslen(w) + 1) * sizeof *w;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    bool ok = false;
    if (mem) {
        void *p = GlobalLock(mem);
        if (p) {
            memcpy(p, w, bytes);
            GlobalUnlock(mem);
            if (open_clipboard()) {
                EmptyClipboard();
                ok = SetClipboardData(CF_UNICODETEXT, mem) != NULL;   /* 成功后内存归系统所有 */
                CloseClipboard();
            }
        }
        if (!ok) GlobalFree(mem);
    }
    free(w);
    return ok;
}

/* ---------------- 文件对话框 ---------------- */

/* 追加一段以 0 结尾的 UTF-16 串；放不下返回 false。 */
static bool w_append(wchar_t *buf, int cap, int *n, const char *s) {
    int k = MultiByteToWideChar(CP_UTF8, 0, s, -1, buf + *n, cap - *n);
    if (k <= 0) return false;
    *n += k;
    return true;
}

/* 组装过滤器列表（“名称\0*.png;*.jpg\0All files\0*.*\0\0”）与默认扩展名；返回有效长度，0 = 不设过滤器。 */
static int build_filter(const plat_file_dialog *d, wchar_t filter[1024], wchar_t def_ext[32]) {
    int n = 0;
    bool fit = true;
    char spec[512] = "";
    def_ext[0] = 0;
    if (d->filter && *d->filter) {
        size_t k = 0;
        for (const char *p = d->filter; *p && fit;) {
            const char *e = strchr(p, ';');
            size_t l = e ? (size_t)(e - p) : strlen(p);
            if (l) {
                int w = snprintf(spec + k, sizeof spec - k, "%s*.%.*s", k ? ";" : "", (int)l, p);
                if (w < 0 || (size_t)w >= sizeof spec - k) fit = false;
                else k += (size_t)w;
                if (!def_ext[0] && l < 31) MultiByteToWideChar(CP_UTF8, 0, p, (int)l, def_ext, 31), def_ext[l] = 0;
            }
            p = e ? e + 1 : p + l;
        }
        if (fit && k) fit = w_append(filter, 1023, &n, d->filter_name ? d->filter_name : "Files") && w_append(filter, 1023, &n, spec);
        if (!fit) { n = 0; def_ext[0] = 0; }
    }
    if (!w_append(filter, 1023, &n, "All files") || !w_append(filter, 1023, &n, "*.*")) n = 0;
    filter[n] = 0;   /* 列表以空串结尾 */
    return n;
}

bool plat__file_dialog(cui_app *app, bool save, const plat_file_dialog *d, char *out, size_t cap) {
    HWND owner = (HWND)cui_app_native_window(app);
    wchar_t filter[1024];
    wchar_t def_ext[32];
    int n = build_filter(d, filter, def_ext);

    wchar_t path[MAX_PATH * 4] = { 0 };
    if (save && d->default_name) MultiByteToWideChar(CP_UTF8, 0, d->default_name, -1, path, MAX_PATH * 4 - 1);
    wchar_t title[256] = { 0 };
    if (d->title) MultiByteToWideChar(CP_UTF8, 0, d->title, -1, title, 255);

    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = n ? filter : NULL;
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH * 4;
    ofn.lpstrTitle = title[0] ? title : NULL;
    ofn.lpstrDefExt = def_ext[0] ? def_ext : NULL;
    ofn.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_HIDEREADONLY |
                (save ? OFN_OVERWRITEPROMPT | OFN_NOTESTFILECREATE : OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST);
    /* GetOpenFileName 不遵守 OFN_NOCHANGEDIR：自己保存并恢复当前目录 */
    wchar_t cwd[MAX_PATH * 4];
    DWORD cwd_len = GetCurrentDirectoryW(MAX_PATH * 4, cwd);
    BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
    if (cwd_len && cwd_len < MAX_PATH * 4) SetCurrentDirectoryW(cwd);
    if (!ok) return false;
    return WideCharToMultiByte(CP_UTF8, 0, path, -1, out, (int)cap, NULL, NULL) > 0;
}

/* 选文件夹（022 T050）：IFileOpenDialog + FOS_PICKFOLDERS。GUID 写在这里，免得依赖 uuid 库 */
static const CLSID k_clsid_file_open_dialog = { 0xDC1C5A9C, 0xE88A, 0x4DDE, { 0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7 } };
static const IID k_iid_file_open_dialog = { 0xD57C7288, 0xD4AD, 0x4768, { 0xBE, 0x02, 0x9D, 0x96, 0x95, 0x32, 0xD9, 0x60 } };

bool plat__folder_dialog(cui_app *app, const char *title, char *out, size_t cap) {
    HWND owner = (HWND)cui_app_native_window(app);
    bool ok = false;
    HRESULT ci = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);   /* 线程已初始化过（S_FALSE / RPC_E_CHANGED_MODE）时沿用 */
    IFileOpenDialog *dlg = NULL;
    if (SUCCEEDED(CoCreateInstance(&k_clsid_file_open_dialog, NULL, CLSCTX_INPROC_SERVER, &k_iid_file_open_dialog, (void **)&dlg)) && dlg) {
        DWORD opts = 0;
        if (SUCCEEDED(IFileOpenDialog_GetOptions(dlg, &opts)))
            IFileOpenDialog_SetOptions(dlg, opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        wchar_t wt[256] = { 0 };
        if (title && MultiByteToWideChar(CP_UTF8, 0, title, -1, wt, 255) > 0) IFileOpenDialog_SetTitle(dlg, wt);
        if (SUCCEEDED(IFileOpenDialog_Show(dlg, owner))) {
            IShellItem *item = NULL;
            if (SUCCEEDED(IFileOpenDialog_GetResult(dlg, &item)) && item) {
                PWSTR w = NULL;
                if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &w)) && w) {
                    ok = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) > 0;
                    CoTaskMemFree(w);
                }
                IShellItem_Release(item);
            }
        }
        IFileOpenDialog_Release(dlg);
    }
    if (SUCCEEDED(ci)) CoUninitialize();
    return ok;
}

/* ---------------- 附件：多选、显示所在位置、文件与图片剪贴板（022 T032 / T094） ---------------- */

typedef char plat_wchar_is_utf16[sizeof(wchar_t) == sizeof(unsigned short) ? 1 : -1];   /* C99 下的静态断言 */

/* UTF-16 路径数组 → malloc 的 UTF-8 路径数组；失败返回 -1 */
static int narrow_paths(unsigned short **w, int n, char ***out) {
    *out = NULL;
    char **v = calloc((size_t)n, sizeof *v);
    if (!v) return -1;
    for (int i = 0; i < n; i++) {
        v[i] = narrow_n((const wchar_t *)w[i], (size_t)-1);
        if (!v[i]) {
            plat_paths_free(v, i);
            return -1;
        }
    }
    *out = v;
    return n;
}

int plat__file_dialog_multi(cui_app *app, const plat_file_dialog *d, char ***out) {
    *out = NULL;
    HWND owner = (HWND)cui_app_native_window(app);
    wchar_t filter[1024], def_ext[32];
    int fn = build_filter(d, filter, def_ext);
    wchar_t title[256] = { 0 };
    if (d->title) MultiByteToWideChar(CP_UTF8, 0, d->title, -1, title, 255);
    /* 多选时目录与全部文件名挤在同一个缓冲区：给 64K 个 UTF-16 单元（几百个长文件名），放不下时对话框报 FNERR_BUFFERTOOSMALL */
    const DWORD cap = 65536;
    wchar_t *buf = calloc(cap, sizeof *buf);
    if (!buf) return -1;
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = fn ? filter : NULL;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = cap;
    ofn.lpstrTitle = title[0] ? title : NULL;
    ofn.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    wchar_t cwd[MAX_PATH * 4];   /* 同 plat__file_dialog：自己保存并恢复当前目录 */
    DWORD cwd_len = GetCurrentDirectoryW(MAX_PATH * 4, cwd);
    BOOL ok = GetOpenFileNameW(&ofn);
    DWORD err = ok ? 0 : CommDlgExtendedError();
    if (cwd_len && cwd_len < MAX_PATH * 4) SetCurrentDirectoryW(cwd);
    int n;
    if (!ok) {
        n = err == 0 ? 0 : -1;   /* 0 = 用户取消；其余（含 FNERR_BUFFERTOOSMALL）= 打不开 */
    } else {
        unsigned short **w = NULL;
        int k = plat__multisel_parse((const unsigned short *)buf, cap, &w);
        n = k > 0 ? narrow_paths(w, k, out) : k;
        plat__wpaths_free(w, k > 0 ? k : 0);
    }
    free(buf);
    return n;
}

/* UTF-8 路径 → 反斜杠分隔的绝对 UTF-16 路径（malloc）；失败 NULL */
static wchar_t *full_path_w(const char *path) {
    wchar_t *w = path && *path ? widen(path) : NULL;
    if (!w) return NULL;
    for (wchar_t *p = w; *p; p++)
        if (*p == L'/') *p = L'\\';
    DWORD n = GetFullPathNameW(w, 0, NULL, NULL);
    wchar_t *f = n ? malloc((size_t)n * sizeof *f) : NULL;
    DWORD k = f ? GetFullPathNameW(w, n, f, NULL) : 0;
    free(w);
    if (!k || k >= n) {
        free(f);
        return NULL;
    }
    return f;
}

/* 更新安装（022 T053）：当前程序目录可写（建一个关闭即删的探测文件）时静默安装到该目录，否则打开安装界面 */
bool plat_launch_installer(const char *path) {
    wchar_t *wpath = full_path_w(path);
    if (!wpath) return false;
    bool ok = false;
    wchar_t exe[MAX_PATH * 4];
    DWORD n = GetFileAttributesW(wpath) != INVALID_FILE_ATTRIBUTES ? GetModuleFileNameW(NULL, exe, MAX_PATH * 4) : 0;
    wchar_t *slash = n && n < MAX_PATH * 4 ? wcsrchr(exe, L'\\') : NULL;
    if (slash) {
        *slash = 0;
        size_t el = wcslen(exe);
        static const wchar_t probe_name[] = L"\\.chatly-update-probe.tmp";
        wchar_t *probe = malloc((el + sizeof probe_name / sizeof probe_name[0] + 1) * sizeof *probe);
        bool writable = false;
        if (probe) {
            memcpy(probe, exe, el * sizeof *probe);
            memcpy(probe + el, probe_name, sizeof probe_name);
            HANDLE h = CreateFileW(probe, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
            writable = h != INVALID_HANDLE_VALUE;
            if (writable) CloseHandle(h);
            free(probe);
        }
        char *dir8 = narrow_n(exe, (size_t)-1);
        char args[8192];
        int k = dir8 ? plat_installer_args(dir8, writable, args, sizeof args) : -1;
        free(dir8);
        wchar_t *wargs = k > 0 ? widen(args) : NULL;
        if (wargs) {
            size_t pl = wcslen(wpath), al = wcslen(wargs);
            wchar_t *cmd = malloc((pl + al + 4) * sizeof *cmd);
            if (cmd) {
                cmd[0] = L'"';
                memcpy(cmd + 1, wpath, pl * sizeof *cmd);
                cmd[pl + 1] = L'"';
                cmd[pl + 2] = L' ';
                memcpy(cmd + pl + 3, wargs, (al + 1) * sizeof *cmd);
                STARTUPINFOW si;
                PROCESS_INFORMATION pi;
                memset(&si, 0, sizeof si);
                si.cb = sizeof si;
                memset(&pi, 0, sizeof pi);
                if (CreateProcessW(wpath, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
                    CloseHandle(pi.hThread);
                    CloseHandle(pi.hProcess);
                    ok = true;
                } else if (GetLastError() == ERROR_ELEVATION_REQUIRED) {   /* 安装包要求管理员权限：交给 Shell 弹 UAC */
                    ok = (INT_PTR)ShellExecuteW(NULL, L"open", wpath, wargs, NULL, SW_SHOWNORMAL) > 32;
                }
                free(cmd);
            }
            free(wargs);
        }
    }
    free(wpath);
    return ok;
}

/* 只在没有时写：已有 Zone.Identifier（含用户在属性里“解除锁定”后的状态、浏览器写的 HostUrl / ReferrerUrl）原样保留，同 macOS。
 * 文件本身不存在时失败（对不存在的文件创建数据流会连带建出一个空文件） */
bool plat_mark_downloaded(const char *path) {
    wchar_t *w = full_path_w(path);
    if (!w) return false;
    if (GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES) {
        free(w);
        return false;
    }
    size_t n = wcslen(w);
    wchar_t *ads = malloc((n + 20) * sizeof *ads);
    bool ok = false;
    if (ads) {
        memcpy(ads, w, n * sizeof *ads);
        wcscpy(ads + n, L":Zone.Identifier");
        HANDLE h = CreateFileW(ads, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);   /* 已有则失败：不覆盖 */
        if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_EXISTS) {
            ok = true;
        } else if (h != INVALID_HANDLE_VALUE) {
            static const char body[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
            DWORD wr = 0;
            ok = WriteFile(h, body, (DWORD)(sizeof body - 1), &wr, NULL) && wr == sizeof body - 1;
            CloseHandle(h);
        }
        free(ads);
    }
    free(w);
    return ok;
}

bool plat_open_file(const char *path) {
    wchar_t *w = full_path_w(path);
    if (!w) return false;
    bool ok = GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES && (INT_PTR)ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL) > 32;
    free(w);
    return ok;
}

bool plat_reveal_file(const char *path) {
    wchar_t *w = full_path_w(path);
    if (!w) return false;
    if (GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES) {
        free(w);
        return false;
    }
    bool ok = false;
    HRESULT ci = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);   /* 线程已初始化过（S_FALSE / RPC_E_CHANGED_MODE）时沿用 */
    LPITEMIDLIST pidl = ILCreateFromPathW(w);
    if (pidl) {
        ok = SUCCEEDED(SHOpenFolderAndSelectItems(pidl, 0, NULL, 0));
        ILFree(pidl);
    }
    if (SUCCEEDED(ci)) CoUninitialize();
    if (!ok) {   /* 退回：explorer /select,"路径" */
        size_t len = wcslen(w);
        wchar_t *args = malloc((len + 16) * sizeof *args);
        if (args) {
            memcpy(args, L"/select,\"", 9 * sizeof *args);
            memcpy(args + 9, w, len * sizeof *args);
            args[9 + len] = L'"';
            args[10 + len] = 0;
            ok = (INT_PTR)ShellExecuteW(NULL, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL) > 32;
            free(args);
        }
    }
    free(w);
    return ok;
}

static UINT png_format(void) {
    static UINT f;
    if (!f) f = RegisterClipboardFormatW(L"PNG");
    return f;
}

static const unsigned char k_png_sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };

int plat_clipboard_get_files(char ***out) {
    if (!out) return 0;
    *out = NULL;
    if (!IsClipboardFormatAvailable(CF_HDROP) || !open_clipboard()) return 0;
    int n = 0;
    HDROP drop = (HDROP)GetClipboardData(CF_HDROP);
    UINT count = drop ? DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0) : 0;
    char **v = count > 0 && count <= 100000 ? calloc(count, sizeof *v) : NULL;
    for (UINT i = 0; v && i < count; i++) {
        UINT len = DragQueryFileW(drop, i, NULL, 0);
        wchar_t *w = len ? malloc(((size_t)len + 1) * sizeof *w) : NULL;
        if (w && DragQueryFileW(drop, i, w, len + 1)) {
            char *u = narrow_n(w, (size_t)len + 1);
            if (u) v[n++] = u;
        }
        free(w);
    }
    CloseClipboard();
    if (n) *out = v;
    else free(v);
    return n;
}

bool plat_clipboard_has_image(void) {
    UINT pf = png_format();
    return IsClipboardFormatAvailable(CF_DIB) || IsClipboardFormatAvailable(CF_DIBV5) || (pf && IsClipboardFormatAvailable(pf));
}

static bool write_file_w(const wchar_t *path, const void *data, size_t size) {
    if (size > 0x7fffffff) return false;
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD done = 0;
    bool ok = WriteFile(f, data, (DWORD)size, &done, NULL) && done == (DWORD)size;
    CloseHandle(f);
    if (!ok) DeleteFileW(path);
    return ok;
}

/* 读整个文件（上限 64 MB），malloc；失败 NULL */
static unsigned char *read_file_w(const wchar_t *path, size_t *size) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER sz;
    unsigned char *buf = NULL;
    DWORD done = 0;
    if (GetFileSizeEx(f, &sz) && sz.QuadPart > 0 && sz.QuadPart <= ((LONGLONG)64 << 20)) {
        buf = malloc((size_t)sz.QuadPart);
        if (buf && (!ReadFile(f, buf, (DWORD)sz.QuadPart, &done, NULL) || done != (DWORD)sz.QuadPart)) {
            free(buf);
            buf = NULL;
        }
    }
    CloseHandle(f);
    if (buf) *size = (size_t)sz.QuadPart;
    return buf;
}

/* 顶朝下 BGRA（直通 alpha）经 WIC 编码为 PNG 写到 dest（覆盖；失败删除半成品） */
static bool wic_save_png(const wchar_t *dest, unsigned char *bgra, int w, int h) {
    HRESULT ci = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    bool uninit = SUCCEEDED(ci);   /* RPC_E_CHANGED_MODE：线程已是 STA，沿用、不配对释放 */
    IWICImagingFactory *f = NULL;
    IWICStream *st = NULL;
    IWICBitmapEncoder *enc = NULL;
    IWICBitmapFrameEncode *fr = NULL;
    bool ok = false, opened = false;
    do {
        if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f)) || !f)
            break;
        if (FAILED(IWICImagingFactory_CreateStream(f, &st)) || !st) break;
        if (FAILED(IWICStream_InitializeFromFilename(st, dest, GENERIC_WRITE))) break;
        opened = true;
        if (FAILED(IWICImagingFactory_CreateEncoder(f, &GUID_ContainerFormatPng, NULL, &enc)) || !enc) break;
        if (FAILED(IWICBitmapEncoder_Initialize(enc, (IStream *)st, WICBitmapEncoderNoCache))) break;
        if (FAILED(IWICBitmapEncoder_CreateNewFrame(enc, &fr, NULL)) || !fr) break;
        if (FAILED(IWICBitmapFrameEncode_Initialize(fr, NULL))) break;
        if (FAILED(IWICBitmapFrameEncode_SetSize(fr, (UINT)w, (UINT)h))) break;
        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;   /* PNG 编码器原生支持；被改成别的格式就不写（像素布局不同） */
        if (FAILED(IWICBitmapFrameEncode_SetPixelFormat(fr, &pf)) || memcmp(&pf, &GUID_WICPixelFormat32bppBGRA, sizeof pf) != 0) break;
        UINT stride = (UINT)w * 4;
        if (FAILED(IWICBitmapFrameEncode_WritePixels(fr, (UINT)h, stride, stride * (UINT)h, bgra))) break;
        if (FAILED(IWICBitmapFrameEncode_Commit(fr))) break;
        if (FAILED(IWICBitmapEncoder_Commit(enc))) break;
        ok = true;
    } while (0);
    if (fr) IWICBitmapFrameEncode_Release(fr);
    if (enc) IWICBitmapEncoder_Release(enc);
    if (st) IWICStream_Release(st);   /* 释放流才关闭文件 */
    if (f) IWICImagingFactory_Release(f);
    if (uninit) CoUninitialize();
    if (!ok && opened) DeleteFileW(dest);
    return ok;
}

bool plat_clipboard_save_image(const char *dest_path) {
    wchar_t *dest = dest_path && *dest_path ? widen(dest_path) : NULL;
    if (!dest) return false;
    if (!open_clipboard()) {
        free(dest);
        return false;
    }
    bool ok = false;
    unsigned char *bgra = NULL;
    int w = 0, h = 0;
    UINT pf = png_format();
    HANDLE hp = pf && IsClipboardFormatAvailable(pf) ? GetClipboardData(pf) : NULL;
    const unsigned char *p = hp ? (const unsigned char *)GlobalLock(hp) : NULL;
    if (p) {   /* 注册格式 "PNG"（浏览器、Office 等带 alpha 的来源）：原样写 */
        size_t n = plat__png_length(p, GlobalSize(hp));   /* 只写到 IEND（GlobalSize 可能带尾部多余字节） */
        if (n) ok = write_file_w(dest, p, n);
        GlobalUnlock(hp);
    }
    if (!ok) {
        /* CF_DIB 与 CF_DIBV5 互相由系统合成：优先取先登记的那个（EnumClipboardFormats 先列原始格式），合成的可能丢 alpha */
        UINT fmt = 0;
        for (UINT e = EnumClipboardFormats(0); e && !fmt; e = EnumClipboardFormats(e))
            if (e == CF_DIB || e == CF_DIBV5) fmt = e;
        UINT order[3] = { fmt, CF_DIBV5, CF_DIB };
        for (int i = 0; i < 3 && !bgra; i++) {
            if (!order[i] || !IsClipboardFormatAvailable(order[i])) continue;
            HANDLE hd = GetClipboardData(order[i]);
            const unsigned char *d = hd ? (const unsigned char *)GlobalLock(hd) : NULL;
            if (d) {
                bgra = plat__dib_to_bgra(d, GlobalSize(hd), &w, &h);
                GlobalUnlock(hd);
            }
        }
    }
    CloseClipboard();
    if (!ok && bgra) ok = wic_save_png(dest, bgra, w, h);
    free(bgra);
    free(dest);
    return ok;
}

static HGLOBAL global_from(const void *data, size_t size) {
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, size);
    void *p = mem ? GlobalLock(mem) : NULL;
    if (!p) {
        if (mem) GlobalFree(mem);
        return NULL;
    }
    memcpy(p, data, size);
    GlobalUnlock(mem);
    return mem;
}

/* CF_HDROP：DROPFILES 头 + 以 0 分隔、双 0 结尾的 UTF-16 绝对路径 */
static HGLOBAL make_hdrop(const char *const *paths, int n) {
    wchar_t **w = calloc((size_t)n, sizeof *w);
    if (!w) return NULL;
    size_t total = 1;
    bool fine = true;
    for (int i = 0; i < n && fine; i++) {
        w[i] = full_path_w(paths[i]);
        if (!w[i]) fine = false;
        else total += wcslen(w[i]) + 1;
    }
    HGLOBAL mem = fine ? GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + total * sizeof(wchar_t)) : NULL;
    DROPFILES *df = mem ? (DROPFILES *)GlobalLock(mem) : NULL;
    if (df) {
        df->pFiles = sizeof(DROPFILES);
        df->fWide = TRUE;
        wchar_t *dst = (wchar_t *)((char *)df + sizeof(DROPFILES));
        for (int i = 0; i < n; i++) {
            size_t l = wcslen(w[i]) + 1;
            memcpy(dst, w[i], l * sizeof *dst);
            dst += l;
        }
        GlobalUnlock(mem);   /* 结尾的第二个 0 由 GMEM_ZEROINIT 给 */
    } else if (mem) {
        GlobalFree(mem);
        mem = NULL;
    }
    for (int i = 0; i < n; i++) free(w[i]);
    free(w);
    return mem;
}

/* 清空剪贴板后放入多种格式（mem[i] 为 NULL 的跳过）；交给系统的句柄不再释放，其余释放。 */
static bool put_clipboard(const UINT *fmt, HGLOBAL *mem, int n) {
    bool ok = false;
    if (open_clipboard()) {
        if (EmptyClipboard()) {
            ok = true;
            for (int i = 0; i < n; i++) {
                if (!mem[i]) continue;
                if (SetClipboardData(fmt[i], mem[i])) mem[i] = NULL;   /* 成功后内存归系统所有 */
                else ok = false;
            }
        }
        CloseClipboard();
    }
    for (int i = 0; i < n; i++)
        if (mem[i]) GlobalFree(mem[i]);
    return ok;
}

bool plat_clipboard_set_files(const char *const *paths, int n) {
    if (!paths || n <= 0) return false;
    HGLOBAL mem[1] = { make_hdrop(paths, n) };
    if (!mem[0]) return false;
    UINT fmt[1] = { CF_HDROP };
    return put_clipboard(fmt, mem, 1);
}

bool plat_clipboard_set_image(const char *path) {
    if (!path || !*path) return false;
    plat_image img;
    if (plat_image_decode_file(path, 0, &img) != PLAT_IMG_OK) return false;   /* 已按 EXIF 方向转正 */
    size_t dsz = 0;
    unsigned char *dib = plat__rgba_to_dib(img.rgba, img.w, img.h, &dsz);
    plat_image_free(&img);
    if (!dib) return false;
    HGLOBAL mem[3] = { global_from(dib, dsz), make_hdrop(&path, 1), NULL };
    free(dib);
    /* 原文件就是 PNG 时另放注册格式 "PNG"：支持它的程序（Office、浏览器）能拿到无损、带 alpha 的原数据 */
    wchar_t *w = widen(path);
    size_t fsz = 0;
    unsigned char *file = w ? read_file_w(w, &fsz) : NULL;
    free(w);
    if (file && fsz > 8 && memcmp(file, k_png_sig, 8) == 0 && png_format()) mem[2] = global_from(file, fsz);
    free(file);
    if (!mem[0] || !mem[1]) {
        for (int i = 0; i < 3; i++)
            if (mem[i]) GlobalFree(mem[i]);
        return false;
    }
    UINT fmt[3] = { CF_DIB, CF_HDROP, png_format() };
    return put_clipboard(fmt, mem, 3);
}

/* ---------------- 探针用 ---------------- */

void plat_test_post_theme_notification(void) {
    if (g_hwnd) SendMessageW(g_hwnd, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet");
}

void plat_test_window_info_get(cui_app *app, plat_test_window_info *out) {
    HWND h = (HWND)cui_app_native_window(app);
    memset(out, 0, sizeof *out);
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    /* 看 WS_VISIBLE 而不是 IsWindowVisible：后者还要求桌面窗口可见，经 SSH 的非交互会话里总为假（2026-12-07 Windows CI 实测） */
    out->visible = (GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) != 0;
    out->focused = GetForegroundWindow() == h || GetActiveWindow() == h || GetFocus() == h;
    RECT r;
    GetWindowRect(h, &r);
    out->offscreen = MonitorFromRect(&r, MONITOR_DEFAULTTONULL) == NULL;
    out->no_activate = (ex & WS_EX_NOACTIVATE) != 0;
    out->in_taskbar = (ex & WS_EX_TOOLWINDOW) == 0;
}
