/* 平台系统集成 Windows 实现（022 T051 同名接口 + T052 Windows 平台层）。只用 Win32 / COM，iphlpapi、combase 按需动态加载。
 *
 * - 系统通知：Toast（platform_toast_win32.c）。托盘与自绘菜单：platform_tray_win32.c。
 * - 角标：任务栏按钮叠加图标（ITaskbarList3::SetOverlayIcon，红底白字圆标，边长 = 窗口 DPI 下的 SM_CXSMICON）。
 *   任务栏按钮建好（TaskbarButtonCreated，资源管理器重启后也会再发）后才能设置，所以收到该消息时重设一次；
 *   WM_DPICHANGED 时按新 DPI 重建。请求注意：FlashWindowEx（用户不在看时闪烁任务栏按钮）。
 * - 睡眠唤醒：WM_POWERBROADCAST（PBT_APMRESUMEAUTOMATIC / PBT_APMRESUMESUSPEND，需要窗口）；
 *   网络变化：NotifyIpInterfaceChange + NotifyUnicastIpAddressChange（系统线程回调，不需要窗口）。这两个通知对接口
 *   参数变化（统计、度量、DAD 状态等）也会频繁回调，所以回调只记一次“有动静”，由工作线程去抖（安静 1.5 秒、最多
 *   推迟 5 秒）后计算网络签名（已就绪的单播地址 + 默认路由下一跳），签名变了才投递 PLAT_EV_NETWORK_CHANGED。
 * - 单实例激活通道：命名事件 Local\<通道名> + RegisterWaitForSingleObject（线程池回调，不需要窗口）。
 * - 关窗驻留：WM_CLOSE 时隐藏窗口（SW_HIDE），T052 托盘就绪前默认不开。 */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <objbase.h>
#include <shobjidl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform_win_dll.h"
#include "platform.h"
#include "platform_shell_internal.h"

static HWND g_hwnd;
static bool g_hidden;
static char g_badge_text[8];

/* ---------------- 任务栏叠加图标（T052） ---------------- */

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

typedef UINT(WINAPI *dpi_for_window_fn)(HWND);
typedef int(WINAPI *metrics_dpi_fn)(int, UINT);
typedef BOOL(WINAPI *msg_filter_fn)(HWND, UINT, DWORD, void *);

static const CLSID g_clsid_taskbar = { 0x56fdf344, 0xfd6d, 0x11d0, { 0x95, 0x8a, 0x00, 0x60, 0x97, 0xc9, 0xa0, 0x90 } };
static const IID g_iid_taskbar3 = { 0xea1afb91, 0x9e28, 0x4b86, { 0x90, 0xe9, 0x9e, 0x9f, 0x8a, 0x5e, 0xef, 0xaf } };

static ITaskbarList3 *g_taskbar;
static UINT g_msg_button_created;
static HICON g_overlay;
static int g_overlay_size, g_overlay_builds, g_dpi;
static long g_overlay_hr = 1;

static int window_dpi(void) {
    if (g_dpi > 0) return g_dpi;
    dpi_for_window_fn f = (dpi_for_window_fn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    UINT d = f && g_hwnd ? f(g_hwnd) : 96;
    return d ? (int)d : 96;
}

int plat__win_main_window_dpi(void) { return g_hwnd ? window_dpi() : 0; }

static int overlay_size(int dpi) {
    metrics_dpi_fn f = (metrics_dpi_fn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi");
    int s = f ? f(SM_CXSMICON, (UINT)dpi) : MulDiv(16, dpi, 96);
    return s > 0 && s <= 256 ? s : 16;
}

bool plat__win_badge_pixels(const char *text, int size, uint32_t *bgra) {
    if (!text || !*text || size <= 0 || size > 256 || !bgra) return false;
    wchar_t w[8];
    int n = MultiByteToWideChar(CP_UTF8, 0, text, -1, w, 8);
    if (n <= 1) return false;
    /* 文字灰度掩码：黑底白字（GDI 灰度抗锯齿），取绿色分量作覆盖率 */
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(NULL);
    HDC mem = CreateCompatibleDC(screen);
    void *bits = NULL;
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, screen);
    if (!mem || !dib) {
        if (dib) DeleteObject(dib);
        if (mem) DeleteDC(mem);
        return false;
    }
    memset(bits, 0, (size_t)size * (size_t)size * 4);
    HGDIOBJ ob = SelectObject(mem, dib);
    int len = n - 1;
    float k = len <= 1 ? 0.78f : len == 2 ? 0.66f : 0.5f;   /* 1 位、2 位、99+ 的字高 */
    HFONT f = CreateFontW(-(int)(size * k + 0.5f), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ of = SelectObject(mem, f);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, RGB(255, 255, 255));
    RECT rc = { 0, 0, size, size };
    DrawTextW(mem, w, len, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
    GdiFlush();
    const uint32_t *mask = bits;
    float r = size / 2.0f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            int disc = plat_disc_cover(x, y, r, r, r);
            unsigned t = (mask[y * size + x] >> 8) & 0xff;
            /* 红底（v4 danger 浅色 #E53935）上叠白字，整体乘圆的覆盖率，预乘 */
            unsigned cr = 0xe5 + (255 - 0xe5) * t / 255, cg = 0x39 + (255 - 0x39) * t / 255, cb = 0x35 + (255 - 0x35) * t / 255;
            unsigned a = (unsigned)disc;
            bgra[y * size + x] = (a << 24) | ((cr * a / 255) << 16) | ((cg * a / 255) << 8) | (cb * a / 255);
        }
    SelectObject(mem, of);
    DeleteObject(f);
    SelectObject(mem, ob);
    DeleteObject(dib);
    DeleteDC(mem);
    return true;
}

static bool ensure_taskbar(void) {
    if (g_taskbar) return true;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);   /* 已初始化（S_FALSE / RPC_E_CHANGED_MODE）时沿用 */
    HRESULT hr = CoCreateInstance(&g_clsid_taskbar, NULL, CLSCTX_INPROC_SERVER, &g_iid_taskbar3, (void **)&g_taskbar);
    if (FAILED(hr) || !g_taskbar) { g_taskbar = NULL; g_overlay_hr = hr; return false; }
    hr = g_taskbar->lpVtbl->HrInit(g_taskbar);
    if (FAILED(hr)) {
        g_taskbar->lpVtbl->Release(g_taskbar);
        g_taskbar = NULL;
        g_overlay_hr = hr;
        return false;
    }
    return true;
}

/* 按当前角标文本与窗口 DPI 重建并设置叠加图标（文本为空时清除） */
static void apply_overlay(void) {
    if (!g_hwnd) return;
    HICON icon = NULL;
    int size = overlay_size(window_dpi());
    if (g_badge_text[0]) {
        uint32_t *px = malloc(sizeof(uint32_t) * (size_t)size * (size_t)size);
        if (px && plat__win_badge_pixels(g_badge_text, size, px)) icon = (HICON)plat__win_icon_from_premul(px, size);
        free(px);
    }
    g_overlay_builds++;
    if (ensure_taskbar()) {
        wchar_t desc[8];
        if (MultiByteToWideChar(CP_UTF8, 0, g_badge_text, -1, desc, 8) <= 0) desc[0] = 0;
        g_overlay_hr = g_taskbar->lpVtbl->SetOverlayIcon(g_taskbar, g_hwnd, icon, icon ? desc : NULL);
    }
    if (g_overlay) DestroyIcon(g_overlay);   /* 任务栏已复制图标，旧的可以释放 */
    g_overlay = icon;
    g_overlay_size = icon ? size : 0;
}

int plat__win_overlay_size(void) { return g_overlay_size; }
long plat__win_overlay_hr(void) { return g_overlay_hr; }
int plat__win_overlay_builds(void) { return g_overlay_builds; }

/* ---------------- 角标、注意与前台判断 ---------------- */

static void set_badge(const char *text) {
    char t[8];
    snprintf(t, sizeof t, "%s", text ? text : "");
    if (strcmp(t, g_badge_text) == 0 && (t[0] == 0 || g_overlay)) return;
    snprintf(g_badge_text, sizeof g_badge_text, "%s", t);
    apply_overlay();
}

bool plat_test_badge_label(char *out, size_t cap) {
    if (!out || cap == 0) return false;
    snprintf(out, cap, "%s", g_badge_text);
    return true;
}

bool plat_app_active(void) {
    plat_activity a;
    memset(&a, 0, sizeof a);
    a.has_window = g_hwnd != NULL;
    if (!g_hwnd) return false;
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    a.app_active = fg && pid == GetCurrentProcessId();
    a.app_hidden = g_hidden;
    a.window_visible = !g_hidden && IsWindowVisible(g_hwnd);
    a.window_minimized = IsIconic(g_hwnd) != 0;
    /* 主窗口在前，或在前的是主窗口所属的对话框（选文件等） */
    a.window_key = fg == g_hwnd || (fg && GetAncestor(fg, GA_ROOTOWNER) == g_hwnd);
    return plat_activity_foreground(&a);
}

int plat_request_attention(bool critical) {
    if (!g_hwnd) return PLAT_ATTENTION_UNAVAILABLE;
    if (plat_no_disturb() || plat_app_active()) return PLAT_ATTENTION_SKIPPED_ACTIVE;
    FLASHWINFO fi;
    memset(&fi, 0, sizeof fi);
    fi.cbSize = sizeof fi;
    fi.hwnd = g_hwnd;
    /* 一般消息闪 3 次（之后任务栏按钮保持高亮直到激活）；critical 一直闪到窗口到前台 */
    fi.dwFlags = critical ? (FLASHW_TRAY | FLASHW_TIMERNOFG) : FLASHW_TRAY;
    fi.uCount = critical ? 0 : 3;
    FlashWindowEx(&fi);
    return PLAT_ATTENTION_REQUESTED;
}

/* ---------------- 网络变化 ---------------- */

typedef void(WINAPI *mib_cb_fn)(void *ctx, void *row, int type);
typedef DWORD(WINAPI *notify_change_fn)(USHORT family, mib_cb_fn cb, void *ctx, BOOLEAN initial, HANDLE *handle);
typedef DWORD(WINAPI *cancel_fn)(HANDLE handle);
typedef DWORD(WINAPI *unicast_table_fn)(USHORT family, PMIB_UNICASTIPADDRESS_TABLE *table);
typedef DWORD(WINAPI *forward_table_fn)(USHORT family, PMIB_IPFORWARD_TABLE2 *table);
typedef void(WINAPI *free_table_fn)(void *table);

enum { NET_QUIET_MS = 1500, NET_MAX_MS = 5000 };

static HMODULE g_iphlp;
static HANDLE g_if_handle, g_addr_handle;
static cancel_fn g_cancel;
static unicast_table_fn g_unicast_table;
static forward_table_fn g_forward_table;
static free_table_fn g_free_table;
static bool g_started;
/* 去抖工作线程：回调只 touch + SetEvent；线程到期后算签名、比较、投递 */
static CRITICAL_SECTION g_net_lock;
static bool g_net_lock_ready;
static plat_debounce g_deb;          /* g_net_lock 保护 */
static plat_net_watch g_net;         /* 只在工作线程（与 start 时的初始化）读写 */
static HANDLE g_net_event, g_net_thread;
static volatile LONG g_net_stop;
static volatile LONG g_net_callbacks, g_net_checks;   /* 测试用：系统回调次数、去抖到期后的签名计算次数 */
static bool (*g_test_sig)(plat_net_sig *out);         /* 测试替换签名来源 */

static uint64_t mix_entry(uint64_t sum_xor[2], uint64_t h) {
    sum_xor[0] += h;
    sum_xor[1] ^= h;
    return h;
}

/* 当前网络签名：已就绪（DAD Preferred）的非回环单播地址（接口序号 + 地址）与默认路由（接口序号 + 下一跳）。
 * 与表的顺序无关；不含 DAD 中间状态、接口统计等会频繁变化的字段。 */
static bool compute_sig(plat_net_sig *out) {
    if (g_test_sig) return g_test_sig(out);
    memset(out, 0, sizeof *out);
    if (!g_unicast_table || !g_free_table) return false;
    uint64_t acc[2] = { 0, 0 };
    PMIB_UNICASTIPADDRESS_TABLE ut = NULL;
    if (g_unicast_table(AF_UNSPEC, &ut) != NO_ERROR || !ut) return false;
    for (ULONG i = 0; i < ut->NumEntries; i++) {
        const MIB_UNICASTIPADDRESS_ROW *r = &ut->Table[i];
        if (r->DadState != IpDadStatePreferred) continue;
        uint64_t h = plat_net_hash(PLAT_NET_HASH_INIT, &r->InterfaceIndex, sizeof r->InterfaceIndex);
        if (r->Address.si_family == AF_INET) {
            const IN_ADDR *a = &r->Address.Ipv4.sin_addr;
            if (((const unsigned char *)a)[0] == 127) continue;   /* 回环（不用 ntohl，免得链接 ws2_32） */
            out->ipv4 = true;
            h = plat_net_hash(h, a, sizeof *a);
        } else if (r->Address.si_family == AF_INET6) {
            const IN6_ADDR *a = &r->Address.Ipv6.sin6_addr;
            static const unsigned char loop6[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
            if (memcmp(a, loop6, 16) == 0) continue;
            if (a->s6_addr[0] != 0xfe || (a->s6_addr[1] & 0xc0) != 0x80) out->ipv6 = true;   /* 链路本地不算可用 IPv6 */
            h = plat_net_hash(h, a, sizeof *a);
        } else {
            continue;
        }
        mix_entry(acc, h);
    }
    g_free_table(ut);
    if (g_forward_table) {
        PMIB_IPFORWARD_TABLE2 ft = NULL;
        if (g_forward_table(AF_UNSPEC, &ft) == NO_ERROR && ft) {
            for (ULONG i = 0; i < ft->NumEntries; i++) {
                const MIB_IPFORWARD_ROW2 *r = &ft->Table[i];
                if (r->DestinationPrefix.PrefixLength != 0) continue;   /* 只看默认路由 */
                uint64_t h = plat_net_hash(PLAT_NET_HASH_INIT ^ 0x9e3779b97f4a7c15ULL, &r->InterfaceIndex, sizeof r->InterfaceIndex);
                if (r->NextHop.si_family == AF_INET) h = plat_net_hash(h, &r->NextHop.Ipv4.sin_addr, sizeof r->NextHop.Ipv4.sin_addr);
                else if (r->NextHop.si_family == AF_INET6) h = plat_net_hash(h, &r->NextHop.Ipv6.sin6_addr, sizeof r->NextHop.Ipv6.sin6_addr);
                mix_entry(acc, h);
            }
            g_free_table(ft);
        }
    }
    out->status = out->ipv4 || out->ipv6 ? 1 : 0;
    out->detail = plat_net_hash(acc[0], &acc[1], sizeof acc[1]);
    return true;
}

static void WINAPI on_net_change(void *ctx, void *row, int type) {
    (void)ctx; (void)row; (void)type;   /* 增删实例与参数变化一样只记“有动静”，是否真变化看签名 */
    InterlockedIncrement(&g_net_callbacks);
    EnterCriticalSection(&g_net_lock);
    plat_debounce_touch(&g_deb, plat__now_ms());
    LeaveCriticalSection(&g_net_lock);
    SetEvent(g_net_event);
}

static DWORD WINAPI net_worker(LPVOID arg) {
    (void)arg;
    while (!InterlockedCompareExchange(&g_net_stop, 0, 0)) {
        EnterCriticalSection(&g_net_lock);
        double now = plat__now_ms();
        double wait = plat_debounce_wait(&g_deb, now, NET_QUIET_MS, NET_MAX_MS);
        bool due = wait == 0 && plat_debounce_take(&g_deb, now, NET_QUIET_MS, NET_MAX_MS);
        LeaveCriticalSection(&g_net_lock);
        if (due) {
            plat_net_sig s;
            InterlockedIncrement(&g_net_checks);
            if (compute_sig(&s) && plat_net_watch_update(&g_net, &s)) plat_sys_post(PLAT_EV_NETWORK_CHANGED);
            continue;
        }
        WaitForSingleObject(g_net_event, wait < 0 ? INFINITE : (DWORD)(wait + 1));
    }
    return 0;
}

static void restore_window(void) { (void)plat_window_show(); }

void plat_shell_start(void) {
    static const plat_shell_hooks hooks = { plat_wake, restore_window, set_badge };
    plat__shell_set_hooks(&hooks);
    if (g_started) return;
    plat__shell_set_system_backend(plat__win_toast_backend());   /* Toast（T052）：读通知设置，不写注册表 */
    g_started = true;
    if (!g_net_lock_ready) {
        InitializeCriticalSection(&g_net_lock);
        g_net_lock_ready = true;
    }
    if (!g_iphlp) g_iphlp = plat_win_load_system_dll(L"iphlpapi.dll");
    if (!g_iphlp) return;
    notify_change_fn ifc = (notify_change_fn)(void *)GetProcAddress(g_iphlp, "NotifyIpInterfaceChange");
    notify_change_fn addr = (notify_change_fn)(void *)GetProcAddress(g_iphlp, "NotifyUnicastIpAddressChange");
    g_cancel = (cancel_fn)(void *)GetProcAddress(g_iphlp, "CancelMibChangeNotify2");
    g_unicast_table = (unicast_table_fn)(void *)GetProcAddress(g_iphlp, "GetUnicastIpAddressTable");
    g_forward_table = (forward_table_fn)(void *)GetProcAddress(g_iphlp, "GetIpForwardTable2");
    g_free_table = (free_table_fn)(void *)GetProcAddress(g_iphlp, "FreeMibTable");
    if (!g_cancel) return;
    /* 先记下当前签名（第一次只记录），再起工作线程、登记通知 */
    memset(&g_net, 0, sizeof g_net);
    memset(&g_deb, 0, sizeof g_deb);
    plat_net_sig s0;
    if (compute_sig(&s0)) (void)plat_net_watch_update(&g_net, &s0);
    InterlockedExchange(&g_net_stop, 0);
    g_net_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_net_thread = g_net_event ? CreateThread(NULL, 0, net_worker, NULL, 0, NULL) : NULL;
    if (!g_net_thread) {
        if (g_net_event) CloseHandle(g_net_event);
        g_net_event = NULL;
        return;
    }
    if (ifc && ifc(AF_UNSPEC, on_net_change, NULL, FALSE, &g_if_handle) != NO_ERROR) g_if_handle = NULL;
    if (addr && addr(AF_UNSPEC, on_net_change, NULL, FALSE, &g_addr_handle) != NO_ERROR) g_addr_handle = NULL;
}

void plat_shell_stop(void) {
    if (!g_started) return;
    g_started = false;
    plat_tray_remove();          /* 不留下“幽灵”托盘图标 */
    plat__win_toast_stop();      /* 已投递的 Toast 留在通知中心；本进程的委托与 COM 对象释放 */
    plat__shell_set_system_backend(NULL);
    /* CancelMibChangeNotify2 会等正在执行的回调结束；之后再停工作线程 */
    if (g_cancel && g_if_handle) g_cancel(g_if_handle);
    if (g_cancel && g_addr_handle) g_cancel(g_addr_handle);
    g_if_handle = g_addr_handle = NULL;
    if (g_net_thread) {
        InterlockedExchange(&g_net_stop, 1);
        SetEvent(g_net_event);
        WaitForSingleObject(g_net_thread, INFINITE);
        CloseHandle(g_net_thread);
    }
    if (g_net_event) CloseHandle(g_net_event);
    g_net_thread = g_net_event = NULL;
}

bool plat_test_net_listening(void) { return g_if_handle != NULL || g_addr_handle != NULL; }
void plat_test_net_touch(void) { if (g_net_event) on_net_change(NULL, NULL, 0); }
void plat_test_net_set_sig_source(bool (*fn)(plat_net_sig *out)) { g_test_sig = fn; }
bool plat_test_net_sig(plat_net_sig *out) { return compute_sig(out); }
long plat_test_net_callbacks(void) { return InterlockedCompareExchange(&g_net_callbacks, 0, 0); }
long plat_test_net_checks(void) { return InterlockedCompareExchange(&g_net_checks, 0, 0); }

/* ---------------- 单实例激活通道 ---------------- */

static HANDLE g_event, g_wait;

static wchar_t *event_name(const char *channel) {
    char buf[160];
    int n = snprintf(buf, sizeof buf, "Local\\%s", channel);
    if (n <= 0 || (size_t)n >= sizeof buf) return NULL;
    wchar_t *w = malloc(sizeof(wchar_t) * 160);
    if (w && MultiByteToWideChar(CP_UTF8, 0, buf, -1, w, 160) <= 0) { free(w); w = NULL; }
    return w;
}

static void CALLBACK on_activate(void *ctx, BOOLEAN timed_out) {
    (void)ctx;
    if (!timed_out) plat_sys_post(PLAT_EV_ACTIVATE_REQUEST);
}

bool plat__instance_listen(const char *channel) {
    if (g_event) return true;
    wchar_t *name = event_name(channel);
    if (!name) return false;
    g_event = CreateEventW(NULL, FALSE, FALSE, name);   /* 自动复位 */
    free(name);
    if (!g_event) return false;
    if (!RegisterWaitForSingleObject(&g_wait, g_event, on_activate, NULL, INFINITE, WT_EXECUTEDEFAULT)) {
        CloseHandle(g_event);
        g_event = NULL;
        return false;
    }
    return true;
}

void plat__instance_unlisten(void) {
    if (g_wait) UnregisterWaitEx(g_wait, INVALID_HANDLE_VALUE);   /* 等回调结束 */
    if (g_event) CloseHandle(g_event);
    g_wait = g_event = NULL;
}

bool plat__instance_signal(const char *channel) {
    wchar_t *name = event_name(channel);
    if (!name) return false;
    HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
    free(name);
    if (!e) return false;
    AllowSetForegroundWindow(ASFW_ANY);   /* 让主实例能把窗口带到前台（本进程刚由用户启动，有前台权） */
    BOOL ok = SetEvent(e);
    CloseHandle(e);
    return ok != 0;
}

/* ---------------- 窗口 ---------------- */

void plat__shell_attach_window(void *native_window) {
    g_hwnd = (HWND)native_window;
    g_hidden = false;
    g_dpi = 0;
    if (!g_msg_button_created) g_msg_button_created = RegisterWindowMessageW(L"TaskbarButtonCreated");
    msg_filter_fn f = (msg_filter_fn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "ChangeWindowMessageFilterEx");
    if (f && g_hwnd) f(g_hwnd, g_msg_button_created, 1 /* MSGFLT_ALLOW：以管理员运行时也收得到资源管理器的消息 */, NULL);
    if (g_badge_text[0]) apply_overlay();   /* 已有按钮时立即设置；没有则等 TaskbarButtonCreated */
}

void plat__shell_detach_window(void) {
    if (g_taskbar && g_hwnd && g_overlay) g_taskbar->lpVtbl->SetOverlayIcon(g_taskbar, g_hwnd, NULL, NULL);
    if (g_overlay) DestroyIcon(g_overlay);
    g_overlay = NULL;
    g_overlay_size = 0;
    if (g_taskbar) g_taskbar->lpVtbl->Release(g_taskbar);
    g_taskbar = NULL;
    g_hwnd = NULL;
    g_hidden = false;
    g_dpi = 0;
}

bool plat__shell_wndproc(void *hwnd, unsigned msg, uintptr_t wp, intptr_t lp, intptr_t *result) {
    (void)lp;
    if (hwnd != g_hwnd) return false;
    if (g_msg_button_created && msg == g_msg_button_created) {   /* 任务栏按钮（重新）建好：叠加图标要重设 */
        if (g_badge_text[0]) apply_overlay();
        return false;
    }
    if (msg == WM_DPICHANGED) {   /* 交给 CUI 重新缩放；叠加图标与托盘图标按新 DPI 重建 */
        g_dpi = HIWORD(wp);
        if (g_badge_text[0]) apply_overlay();
        plat__win_tray_dpi_changed();
        return false;
    }
    if (msg == WM_POWERBROADCAST) {
        if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) plat_sys_post(PLAT_EV_RESUMED);
        return false;   /* 交还 CUI / 默认处理 */
    }
    if (msg == WM_CLOSE && plat_close_keeps_running()) {
        plat_window_hide();
        *result = 0;
        return true;
    }
    return false;
}

bool plat_window_hide(void) {
    if (!g_hwnd) return false;
    if (g_hidden) return true;
    plat_window_save_state(NULL);
    ShowWindow(g_hwnd, SW_HIDE);
    g_hidden = true;
    plat_sys_post(PLAT_EV_WINDOW_HIDDEN);
    return true;
}

bool plat_window_show(void) {
    if (!g_hwnd) return false;
    bool was_hidden = g_hidden;
    if (plat_no_disturb()) {
        SetWindowPos(g_hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else {
        ShowWindow(g_hwnd, IsIconic(g_hwnd) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(g_hwnd);
    }
    g_hidden = false;
    if (was_hidden) plat_sys_post(PLAT_EV_WINDOW_SHOWN);
    return true;
}

bool plat_window_hidden(void) { return g_hidden; }

void plat__shell_prelaunch(void) { plat__win_toast_prelaunch(); }   /* AUMID 须在窗口建立前设置 */

bool plat_open_new_instance(void) {
    wchar_t path[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(NULL, path, (DWORD)(sizeof path / sizeof path[0]));
    if (n == 0 || n >= sizeof path / sizeof path[0]) return false;
    wchar_t cmd[MAX_PATH * 4 + 4];
    _snwprintf(cmd, sizeof cmd / sizeof cmd[0], L"\"%s\"", path);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    memset(&pi, 0, sizeof pi);
    BOOL ok = CreateProcessW(path, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    if (!ok) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

/* 应用菜单（022 T051b）：只有 macOS 有屏幕顶部菜单栏 */
bool plat_app_menu_set(const plat_app_menu_text *t) {
    (void)t;
    return false;
}
