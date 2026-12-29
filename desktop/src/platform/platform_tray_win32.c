/* Windows 托盘图标与自绘菜单（022 T052）：只用 Win32（Shell_NotifyIconW、分层窗口 UpdateLayeredWindow、GDI 文字），
 * 不用系统菜单（TrackPopupMenu）外观。
 *
 * - 宿主窗口：隐藏的顶层 WS_POPUP（不是 message-only，才能收到资源管理器重启时广播的 TaskbarCreated），接收通知区域回调
 *   （NOTIFYICON_VERSION_4）：NIN_SELECT / NIN_KEYSELECT → PLAT_EV_REOPEN（恢复窗口）；WM_CONTEXTMENU → 在鼠标处弹自绘菜单。
 * - 图标：exe 资源 1 号图标 → 素材 assets\app_icon.ico → 系统默认图标，按主窗口所在显示器 DPI（没有主窗口时系统 DPI）的
 *   小图标尺寸（SM_CXSMICON）取像素，原生尺寸不同时缩放；未读时在右上角叠红点（白色描边）。主窗口 WM_DPICHANGED、
 *   显示 / 系统设置变化（宿主窗口隐藏，只收得到广播）后尺寸变了就重建；TaskbarCreated 时重新添加。
 * - 菜单：分层窗口（WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST），逐像素 alpha 圆角与 1 像素描边，尺寸与应用内菜单一致
 *   （plat_menu_measure），所在显示器 DPI 缩放；悬停高亮、上下键 / 回车 / 空格 / Esc、点外部（失去激活）关闭——前台没切过来
 *   时改用鼠标捕获 + 每 100 ms 检查“菜单外按下”兜底。点项后投递
 *   plat_tray_post_command，在 plat_poll 里回调界面。 */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform_win_dll.h"
#include "paths.h"
#include "platform_shell_internal.h"

#define WM_TRAY (WM_APP + 0x52)
#ifndef NIN_SELECT
#define NIN_SELECT (WM_USER + 0)
#endif
#ifndef NIN_KEYSELECT
#define NIN_KEYSELECT (WM_USER + 1)
#endif
#ifndef NOTIFYICON_VERSION_4
#define NOTIFYICON_VERSION_4 4
#endif
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#ifndef NIF_SHOWTIP
#define NIF_SHOWTIP 0x00000080
#endif

typedef UINT(WINAPI *dpi_system_fn)(void);
typedef int(WINAPI *metrics_dpi_fn)(int, UINT);
typedef HRESULT(WINAPI *dpi_monitor_fn)(HMONITOR, int, UINT *, UINT *);
typedef BOOL(WINAPI *msg_filter_fn)(HWND, UINT, DWORD, void *);

static struct {
    HWND host, menu;
    bool want, added;
    UINT msg_created;
    /* 描述（复制） */
    plat_tray_item items[PLAT_TRAY_ITEMS_MAX];
    char labels[PLAT_TRAY_ITEMS_MAX][PLAT_TRAY_LABEL_MAX + 1];
    int n;
    bool unread, dark;
    plat_menu_colors colors;
    wchar_t tip[PLAT_TRAY_TIP_UNITS + 1];
    /* 图标 */
    HICON icon;
    int icon_size, builds, readds;
    uint32_t *icon_px;
    /* 菜单 */
    plat_menu_geom g;
    float scale;
    int hover, mx, my;
    bool activate;
    bool fallback, force_fallback;   /* 点外部关闭的兜底（前台没切过来时 SetCapture + 定时检查）；测试强制走兜底 */
    uint32_t *menu_px;
    wchar_t wlabels[PLAT_TRAY_ITEMS_MAX][PLAT_TRAY_LABEL_MAX + 1];
} R = { .hover = -1 };

static void allow_msg(HWND h, UINT msg) {
    static msg_filter_fn f;
    static bool tried;
    if (!tried) {
        tried = true;
        f = (msg_filter_fn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "ChangeWindowMessageFilterEx");
    }
    if (f) f(h, msg, 1 /* MSGFLT_ALLOW */, NULL);   /* 本进程以管理员运行时，资源管理器发来的消息不被 UIPI 拦下 */
}

/* ---------------- 像素与图标 ---------------- */

static inline uint32_t pm(uint32_t rgb, int a) {   /* 0xRRGGBB + alpha → 预乘 BGRA（内存顺序 B G R A，即 0xAARRGGBB） */
    unsigned r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
    r = r * (unsigned)a / 255;
    g = g * (unsigned)a / 255;
    b = b * (unsigned)a / 255;
    return ((uint32_t)a << 24) | (r << 16) | (g << 8) | b;
}

static inline uint32_t over(uint32_t dst, uint32_t src) {   /* 预乘 src over dst */
    unsigned sa = src >> 24, ia = 255 - sa;
    unsigned b = (src & 0xff) + (dst & 0xff) * ia / 255;
    unsigned g = ((src >> 8) & 0xff) + ((dst >> 8) & 0xff) * ia / 255;
    unsigned r = ((src >> 16) & 0xff) + ((dst >> 16) & 0xff) * ia / 255;
    unsigned a = sa + (dst >> 24) * ia / 255;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

/* 32 位顶朝下 DIB */
static HBITMAP make_dib(HDC dc, int w, int h, uint32_t **bits) {
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *p = NULL;
    HBITMAP b = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &p, NULL, 0);
    *bits = b ? p : NULL;
    return b;
}

void *plat__win_icon_from_premul(const uint32_t *px, int size) {
    HDC dc = GetDC(NULL);
    uint32_t *bits;
    HBITMAP color = make_dib(dc, size, size, &bits);
    ReleaseDC(NULL, dc);
    if (!color) return NULL;
    for (int i = 0; i < size * size; i++) {   /* 图标用直通 alpha */
        uint32_t p = px[i];
        unsigned a = p >> 24;
        if (a == 0) { bits[i] = 0; continue; }
        unsigned r = ((p >> 16) & 0xff) * 255 / a, g = ((p >> 8) & 0xff) * 255 / a, b = (p & 0xff) * 255 / a;
        bits[i] = (a << 24) | ((r > 255 ? 255 : r) << 16) | ((g > 255 ? 255 : g) << 8) | (b > 255 ? 255 : b);
    }
    /* AND 掩码全 0（不透出背景，透明度全由 32 位 alpha 决定）；CreateBitmap 传 NULL 时内容未定义，必须给清零的位（复核 T052） */
    size_t stride = (size_t)((size + 15) / 16) * 2;   /* 单色位图每行按 WORD 对齐 */
    void *zero = calloc(stride * (size_t)size, 1);
    HBITMAP mask = zero ? CreateBitmap(size, size, 1, 1, zero) : NULL;
    free(zero);
    if (!mask) {
        DeleteObject(color);
        return NULL;
    }
    ICONINFO ii;
    memset(&ii, 0, sizeof ii);
    ii.fIcon = TRUE;
    ii.hbmColor = color;
    ii.hbmMask = mask;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return icon;
}

/* 32 位顶朝下读位图 */
static bool read_dib(HDC dc, HBITMAP b, int w, int h, uint32_t *out) {
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    return GetDIBits(dc, b, 0, (UINT)h, out, &bi, DIB_RGB_COLORS) == h;
}

/* 取图标像素（预乘，size×size）：hbmColor 的 32 位数据，没有 alpha 时按 AND 掩码补；原生尺寸与 size 不同（例如退回的
 * IDI_APPLICATION 是 32px 而托盘要 16px）时按面积平均缩放（预乘空间），不再因尺寸不等返回空白（复核 T052）。 */
bool plat__win_icon_pixels(void *hicon, int size, uint32_t *out) {
    ICONINFO ii;
    if (!hicon || size <= 0 || size > 256 || !out || !GetIconInfo((HICON)hicon, &ii)) return false;
    bool ok = false;
    HDC dc = GetDC(NULL);
    BITMAP bm;
    int w = 0, h = 0;
    if (ii.hbmColor && GetObjectW(ii.hbmColor, sizeof bm, &bm)) { w = bm.bmWidth; h = bm.bmHeight; }
    uint32_t *src = w > 0 && h > 0 && w <= 1024 && h <= 1024 ? malloc(sizeof(uint32_t) * (size_t)w * (size_t)h) : NULL;
    if (src && read_dib(dc, ii.hbmColor, w, h, src)) {
        size_t n = (size_t)w * (size_t)h;
        bool any_alpha = false;
        for (size_t i = 0; i < n; i++) if (src[i] >> 24) { any_alpha = true; break; }
        if (!any_alpha && ii.hbmMask) {
            uint32_t *m = malloc(sizeof(uint32_t) * n);
            if (m && read_dib(dc, ii.hbmMask, w, h, m))
                for (size_t i = 0; i < n; i++) src[i] = (src[i] & 0xffffff) | ((m[i] & 0xffffff) ? 0u : 0xff000000u);
            free(m);
        }
        for (size_t i = 0; i < n; i++) src[i] = pm(src[i] & 0xffffff, (int)(src[i] >> 24));
        if (w == size && h == size) memcpy(out, src, sizeof(uint32_t) * n);
        else
            for (int y = 0; y < size; y++)
                for (int x = 0; x < size; x++) {
                    /* 目标像素覆盖的源区域 [x0, x1) × [y0, y1)（至少 1 个源像素） */
                    int x0 = x * w / size, x1 = (x + 1) * w / size, y0 = y * h / size, y1 = (y + 1) * h / size;
                    if (x1 <= x0) x1 = x0 + 1;
                    if (y1 <= y0) y1 = y0 + 1;
                    unsigned long sa = 0, sr = 0, sg = 0, sb = 0, cnt = 0;
                    for (int sy = y0; sy < y1 && sy < h; sy++)
                        for (int sx = x0; sx < x1 && sx < w; sx++) {
                            uint32_t p = src[(size_t)sy * (size_t)w + (size_t)sx];
                            sa += p >> 24; sr += (p >> 16) & 0xff; sg += (p >> 8) & 0xff; sb += p & 0xff;
                            cnt++;
                        }
                    if (!cnt) cnt = 1;
                    out[y * size + x] = (uint32_t)((sa / cnt) << 24 | (sr / cnt) << 16 | (sg / cnt) << 8 | (sb / cnt));
                }
        ok = true;
    }
    free(src);
    ReleaseDC(NULL, dc);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return ok;
}

static int system_dpi(void) {
    dpi_system_fn f = (dpi_system_fn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem");
    UINT d = f ? f() : 96;
    return d ? (int)d : 96;
}

/* 托盘图标边长：按主窗口所在显示器的 DPI（主窗口跨显示器时随 WM_DPICHANGED 更新）；没有主窗口时按系统 DPI */
static int small_icon_size(void) {
    int dpi = plat__win_main_window_dpi();
    if (dpi <= 0) dpi = system_dpi();
    metrics_dpi_fn f = (metrics_dpi_fn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi");
    int s = f ? f(SM_CXSMICON, (UINT)dpi) : MulDiv(GetSystemMetrics(SM_CXSMICON), dpi, system_dpi());
    return s > 0 && s <= 256 ? s : 16;
}

static HICON load_base_icon(int size, bool *shared) {
    *shared = false;
    HICON ic = (HICON)LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, LR_DEFAULTCOLOR);
    if (ic) return ic;
    char dir[1024], path[1100];
    chatly_assets_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s\\app_icon.ico", dir);
    wchar_t w[1100];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1100) > 0) {
        ic = (HICON)LoadImageW(NULL, w, IMAGE_ICON, size, size, LR_LOADFROMFILE);
        if (ic) return ic;
    }
    *shared = true;
    return LoadIconW(NULL, IDI_APPLICATION);   /* 系统默认图标（通常 32px）：plat__win_icon_pixels 按 size 缩放 */
}

/* 红点：右上角，半径约 0.22 边长，外圈白色描边 */
static void draw_dot(uint32_t *px, int size, uint32_t red) {
    float r = size * 0.22f, ring = size / 16.0f < 1 ? 1 : size / 16.0f;
    float cx = size - r - ring, cy = r + ring;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            int cw = plat_disc_cover(x, y, cx, cy, r + ring);
            if (!cw) continue;
            px[y * size + x] = over(px[y * size + x], pm(0xffffff, cw));
            int cr = plat_disc_cover(x, y, cx, cy, r);
            if (cr) px[y * size + x] = over(px[y * size + x], pm(red, cr));
        }
}

static bool build_icon(void) {
    int size = small_icon_size();
    uint32_t *px = calloc((size_t)size * (size_t)size, sizeof *px);
    if (!px) return false;
    bool shared;
    HICON base = load_base_icon(size, &shared);
    if (base) plat__win_icon_pixels(base, size, px);
    if (base && !shared) DestroyIcon(base);
    if (R.unread) draw_dot(px, size, 0xe53935);
    HICON ic = plat__win_icon_from_premul(px, size);
    if (!ic) { free(px); return false; }
    if (R.icon) DestroyIcon(R.icon);
    free(R.icon_px);
    R.icon = ic;
    R.icon_px = px;
    R.icon_size = size;
    R.builds++;
    return true;
}

/* ---------------- 通知区域 ---------------- */

static void fill_nid(NOTIFYICONDATAW *nid, UINT flags) {
    memset(nid, 0, sizeof *nid);
    nid->cbSize = sizeof *nid;
    nid->hWnd = R.host;
    nid->uID = 1;
    nid->uFlags = flags;
    nid->uCallbackMessage = WM_TRAY;
    nid->hIcon = R.icon;
    wcsncpy(nid->szTip, R.tip, sizeof nid->szTip / sizeof nid->szTip[0] - 1);
}

static bool add_icon(void) {
    NOTIFYICONDATAW nid;
    fill_nid(&nid, NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP);
    if (!Shell_NotifyIconW(NIM_ADD, &nid)) {
        /* 已存在（例如上次异常退出后资源管理器还留着同 hWnd/uID）时改为更新 */
        if (!Shell_NotifyIconW(NIM_MODIFY, &nid)) return false;
    }
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
    return true;
}

static void menu_close(void);
static bool menu_open(int x, int y, bool activate);

static LRESULT CALLBACK host_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TRAY) {
        switch (LOWORD(lp)) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
            menu_close();
            plat_sys_post(PLAT_EV_REOPEN);   /* 分发时恢复并激活窗口 */
            break;
        case WM_CONTEXTMENU:
            menu_open(GET_X_LPARAM(wp), GET_Y_LPARAM(wp), true);
            break;
        default: break;
        }
        return 0;
    }
    if (R.msg_created && msg == R.msg_created) {   /* 资源管理器重启：图标都没了，重新添加 */
        if (R.want) {
            build_icon();
            R.added = add_icon();
            R.readds++;
        }
        return 0;
    }
    /* 隐藏的宿主窗口收不到 WM_DPICHANGED（只发给可见的顶层窗口）；显示设置 / 系统设置变化的广播能收到。主窗口的
     * WM_DPICHANGED 由 platform_shell_win32.c 转到 plat__win_tray_dpi_changed（复核 T052）。 */
    if (msg == WM_DISPLAYCHANGE || msg == WM_SETTINGCHANGE) plat__win_tray_dpi_changed();
    return DefWindowProcW(h, msg, wp, lp);
}

/* 尺寸变了才重建图标并更新通知区域 */
void plat__win_tray_dpi_changed(void) {
    if (R.want && small_icon_size() != R.icon_size && build_icon() && R.added) {
        NOTIFYICONDATAW nid;
        fill_nid(&nid, NIF_ICON);
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
}

static bool ensure_host(void) {
    if (R.host) return true;
    static bool registered;
    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = host_proc;
        wc.hInstance = inst;
        wc.lpszClassName = L"ChatlyTrayHost";
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        registered = true;
    }
    R.host = CreateWindowExW(WS_EX_TOOLWINDOW, L"ChatlyTrayHost", L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, inst, NULL);
    if (!R.host) return false;
    R.msg_created = RegisterWindowMessageW(L"TaskbarCreated");
    allow_msg(R.host, R.msg_created);
    allow_msg(R.host, WM_TRAY);
    return true;
}

static bool same_items(const plat_tray_desc *d) {
    if (d->n_items != R.n) return false;
    for (int i = 0; i < R.n; i++) {
        const plat_tray_item *a = &d->items[i], *b = &R.items[i];
        if (a->separator != b->separator || a->disabled != b->disabled || (!a->separator && (a->id != b->id || strcmp(a->label, b->label) != 0)))
            return false;
    }
    return d->dark == R.dark && memcmp(&d->colors, &R.colors, sizeof R.colors) == 0;
}

int plat_tray_set(const plat_tray_desc *d) {
    if (plat_tray_validate(d) != PLAT_TRAY_OK) return PLAT_TRAY_INVALID;
    if (!ensure_host()) return PLAT_TRAY_FAILED;
    if (R.menu && !same_items(d)) menu_close();   /* 菜单内容变了（例如切换语言）：关掉，下次右键按新内容打开 */
    bool icon_changed = !R.icon || d->unread != R.unread;
    R.n = d->n_items;
    for (int i = 0; i < R.n; i++) {
        R.items[i] = d->items[i];
        snprintf(R.labels[i], sizeof R.labels[i], "%s", d->items[i].separator ? "" : d->items[i].label);
        R.items[i].label = R.labels[i];
    }
    R.unread = d->unread;
    R.dark = d->dark;
    R.colors = d->colors;
    R.tip[0] = 0;
    if (d->tooltip && *d->tooltip) {
        int keep = plat_utf16_prefix(d->tooltip, PLAT_TRAY_TIP_UNITS);
        int n = keep > 0 ? MultiByteToWideChar(CP_UTF8, 0, d->tooltip, keep, R.tip, PLAT_TRAY_TIP_UNITS) : 0;
        R.tip[n > 0 ? n : 0] = 0;
    }
    if (icon_changed && !build_icon()) return PLAT_TRAY_FAILED;
    R.want = true;
    if (!R.added) R.added = add_icon();
    else {
        NOTIFYICONDATAW nid;
        fill_nid(&nid, NIF_ICON | NIF_TIP | NIF_SHOWTIP);
        if (!Shell_NotifyIconW(NIM_MODIFY, &nid)) R.added = add_icon();
    }
    return R.added ? PLAT_TRAY_OK : PLAT_TRAY_FAILED;
}

void plat_tray_remove(void) {
    menu_close();
    if (R.added) {
        NOTIFYICONDATAW nid;
        fill_nid(&nid, 0);
        Shell_NotifyIconW(NIM_DELETE, &nid);
    }
    R.added = R.want = false;
    if (R.icon) DestroyIcon(R.icon);
    R.icon = NULL;
    free(R.icon_px);
    R.icon_px = NULL;
    R.icon_size = 0;
    if (R.host) DestroyWindow(R.host);
    R.host = NULL;
}

bool plat_tray_shown(void) { return R.added; }

/* ---------------- 自绘菜单 ---------------- */

static plat_menu_colors menu_colors(void) { return plat_menu_colors_resolve(&R.colors, R.dark); }

static uint32_t rgb_of(uint32_t rgba) { return rgba >> 8; }
static COLORREF cref(uint32_t rgba) { uint32_t c = rgb_of(rgba); return RGB((c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff); }

static int monitor_dpi(HMONITOR m) {
    static dpi_monitor_fn f;
    static bool tried;
    if (!tried) {
        tried = true;
        HMODULE shcore = plat_win_load_system_dll(L"shcore.dll");
        if (shcore) f = (dpi_monitor_fn)(void *)GetProcAddress(shcore, "GetDpiForMonitor");
    }
    UINT dx = 96, dy = 96;
    if (!f || FAILED(f(m, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy)) || dx == 0) dx = 96;
    return (int)dx;
}

static HFONT menu_font(float scale) {
    return CreateFontW(-(int)(15 * scale + 0.5f), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

/* 渲染到 R.menu_px（预乘 BGRA）并更新分层窗口 */
static void menu_paint(void) {
    int w = R.g.w, h = R.g.h;
    if (w <= 0 || h <= 0) return;
    plat_menu_colors c = menu_colors();
    HDC screen = GetDC(NULL);
    HDC mem = CreateCompatibleDC(screen);
    uint32_t *bits;
    HBITMAP dib = make_dib(screen, w, h, &bits);
    if (!dib || !mem) {
        if (dib) DeleteObject(dib);
        if (mem) DeleteDC(mem);
        ReleaseDC(NULL, screen);
        return;
    }
    HGDIOBJ old_bmp = SelectObject(mem, dib);
    uint32_t bg = rgb_of(c.bg);
    for (int i = 0; i < w * h; i++) bits[i] = 0xff000000u | bg;
    int inset = (int)(6 * R.scale + 0.5f), hr = (int)(8 * R.scale + 0.5f);
    for (int i = 0; i < R.g.n; i++) {
        if (R.items[i].separator) {
            int lw = R.scale >= 1.5f ? (int)(R.scale + 0.5f) : 1;
            int y0 = R.g.top[i] + (R.g.height[i] - lw) / 2;
            for (int y = y0; y < y0 + lw && y < h; y++)
                for (int x = R.g.pad_x; x < w - R.g.pad_x; x++) bits[y * w + x] = 0xff000000u | rgb_of(c.separator);
            continue;
        }
        if (i == R.hover) {
            int rw = w - 2 * inset, rh = R.g.height[i];
            for (int y = 0; y < rh; y++)
                for (int x = 0; x < rw; x++) {
                    int cv = plat_rrect_cover(x, y, rw, rh, hr);
                    if (!cv) continue;
                    uint32_t *p = &bits[(R.g.top[i] + y) * w + inset + x];
                    *p = over(*p, pm(rgb_of(c.hover), cv));
                }
        }
    }
    HFONT font = menu_font(R.scale);
    HGDIOBJ old_font = SelectObject(mem, font);
    SetBkMode(mem, TRANSPARENT);
    for (int i = 0; i < R.g.n; i++) {
        if (R.items[i].separator) continue;
        SetTextColor(mem, cref(R.items[i].disabled ? c.text_disabled : c.text));
        RECT rc = { R.g.pad_x, R.g.top[i], w - R.g.pad_x, R.g.top[i] + R.g.height[i] };
        DrawTextW(mem, R.wlabels[i], -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    GdiFlush();
    /* 圆角与描边：GDI 文字会把 alpha 字节写成 0，这里统一按覆盖率重写 alpha 并预乘 */
    int bw = R.scale >= 1.5f ? 2 : 1;
    uint32_t border = R.dark ? 0x4a4a4au : 0xd9d9dcu;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int outer = plat_rrect_cover(x, y, w, h, R.g.radius);
            uint32_t p = bits[y * w + x] & 0xffffff;
            if (!outer) { bits[y * w + x] = 0; continue; }
            int inner = plat_rrect_cover(x - bw, y - bw, w - 2 * bw, h - 2 * bw, R.g.radius - bw);
            uint32_t v = pm(p, 255);
            if (inner < 255) v = over(v, pm(border, 255 - inner));
            /* 整体乘外圈覆盖率 */
            unsigned a = (unsigned)outer;
            uint32_t b = (v & 0xff) * a / 255, g = ((v >> 8) & 0xff) * a / 255, r = ((v >> 16) & 0xff) * a / 255;
            bits[y * w + x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    uint32_t *copy = realloc(R.menu_px, sizeof(uint32_t) * (size_t)w * (size_t)h);
    if (copy) {
        memcpy(copy, bits, sizeof(uint32_t) * (size_t)w * (size_t)h);
        R.menu_px = copy;
    }
    if (R.menu) {
        POINT dst = { R.mx, R.my }, src = { 0, 0 };
        SIZE sz = { w, h };
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(R.menu, screen, &dst, &sz, mem, &src, 0, &bf, ULW_ALPHA);
    }
    SelectObject(mem, old_font);
    DeleteObject(font);
    SelectObject(mem, old_bmp);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
}

static void menu_set_hover(int i) {
    if (i == R.hover) return;
    R.hover = i;
    menu_paint();
}

static void menu_choose(int i) {
    if (i < 0 || i >= R.g.n || R.items[i].separator || R.items[i].disabled) return;
    int id = R.items[i].id;
    menu_close();
    plat_tray_post_command(id);
}

#define MENU_TIMER 1
#define MENU_TIMER_MS 100

/* 兜底检查：按下了鼠标且指针（屏幕坐标）在菜单外 → 关闭。返回是否关闭了菜单。 */
static bool menu_outside_check(int sx, int sy, bool down) {
    if (!R.menu || !R.fallback || !down) return false;
    if (sx >= R.mx && sx < R.mx + R.g.w && sy >= R.my && sy < R.my + R.g.h) return false;
    menu_close();
    return true;
}

static LRESULT CALLBACK menu_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tme = { sizeof tme, TME_LEAVE, h, 0 };
        TrackMouseEvent(&tme);
        menu_set_hover(plat_menu_hit(&R.g, R.items, GET_X_LPARAM(lp), GET_Y_LPARAM(lp)));
        return 0;
    }
    case WM_MOUSELEAVE: menu_set_hover(-1); return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: menu_choose(plat_menu_hit(&R.g, R.items, GET_X_LPARAM(lp), GET_Y_LPARAM(lp))); return 0;
    case WM_KEYDOWN:
        if (wp == VK_DOWN || wp == VK_UP) menu_set_hover(plat_menu_step(R.items, R.g.n, R.hover, wp == VK_DOWN ? 1 : -1));
        else if (wp == VK_RETURN || wp == VK_SPACE) menu_choose(R.hover);
        else if (wp == VK_ESCAPE) menu_close();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && R.activate) PostMessageW(h, WM_CLOSE, 0, 0);   /* 点外部：失去激活即关闭 */
        return 0;
    case WM_MOUSEACTIVATE: return R.activate ? MA_ACTIVATE : MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN: {   /* 兜底模式下持有鼠标捕获：菜单外的按下也送到这里（客户区坐标） */
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (R.fallback && (x < 0 || y < 0 || x >= R.g.w || y >= R.g.h)) menu_close();
        return 0;
    }
    case WM_TIMER:
        if (wp == MENU_TIMER) {   /* 兜底：捕获被别的窗口拿走后，靠定时检查“菜单外按下了鼠标” */
            POINT p;
            bool down = ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000) != 0;
            if (GetCursorPos(&p)) menu_outside_check(p.x, p.y, down);
        }
        return 0;
    case WM_CLOSE: menu_close(); return 0;
    default: return DefWindowProcW(h, msg, wp, lp);
    }
}

static bool menu_open(int ax, int ay, bool activate) {
    menu_close();
    if (R.n <= 0) return false;
    static bool registered;
    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = menu_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = L"ChatlyTrayMenu";
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        registered = true;
    }
    POINT pt = { ax, ay };
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(mon, &mi);
    R.scale = monitor_dpi(mon) / 96.0f;
    /* 量字宽 */
    int tw[PLAT_TRAY_ITEMS_MAX] = { 0 };
    HDC dc = GetDC(NULL);
    HFONT font = menu_font(R.scale);
    HGDIOBJ old = SelectObject(dc, font);
    for (int i = 0; i < R.n; i++) {
        R.wlabels[i][0] = 0;
        if (R.items[i].separator) continue;
        int n = MultiByteToWideChar(CP_UTF8, 0, R.labels[i], -1, R.wlabels[i], PLAT_TRAY_LABEL_MAX + 1);
        SIZE sz = { 0, 0 };
        if (n > 1) GetTextExtentPoint32W(dc, R.wlabels[i], n - 1, &sz);
        tw[i] = sz.cx;
    }
    SelectObject(dc, old);
    DeleteObject(font);
    ReleaseDC(NULL, dc);
    plat_menu_measure(R.items, R.n, tw, R.scale, &R.g);
    int work[4] = { mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom };
    plat_menu_place(ax, ay, R.g.w, R.g.h, work, &R.mx, &R.my);
    R.hover = -1;
    R.activate = activate;
    DWORD ex = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | (activate ? 0 : WS_EX_NOACTIVATE);
    R.menu = CreateWindowExW(ex, L"ChatlyTrayMenu", L"", WS_POPUP, R.mx, R.my, R.g.w, R.g.h, NULL, NULL, inst, NULL);
    if (!R.menu) return false;
    menu_paint();
    R.fallback = false;
    if (activate) {
        ShowWindow(R.menu, SW_SHOW);
        SetForegroundWindow(R.menu);   /* 通知区域回调时资源管理器已授予前台权；失去激活即关闭 */
        SetFocus(R.menu);
        /* 前台没切过来（前台锁、焦点被别的程序占着）时收不到 WA_INACTIVE，点外部关不掉：捕获鼠标 + 定时检查兜底（复核 T052） */
        if (R.force_fallback || GetForegroundWindow() != R.menu) {
            R.fallback = true;
            SetCapture(R.menu);
            SetTimer(R.menu, MENU_TIMER, MENU_TIMER_MS, NULL);
        }
    } else {
        ShowWindow(R.menu, SW_SHOWNOACTIVATE);
    }
    return true;
}

static void menu_close(void) {
    if (!R.menu) return;
    HWND h = R.menu;
    R.menu = NULL;
    R.hover = -1;
    if (R.fallback) {
        KillTimer(h, MENU_TIMER);
        if (GetCapture() == h) ReleaseCapture();
        R.fallback = false;
    }
    DestroyWindow(h);
}

/* ---------------- 测试辅助 ---------------- */

void *plat__win_tray_hwnd(void) { return R.host; }
void *plat__win_tray_menu_hwnd(void) { return R.menu; }
bool plat__win_tray_menu_open(int x, int y, bool activate) { return menu_open(x, y, activate); }
void plat__win_tray_menu_close(void) { menu_close(); }
int plat__win_tray_menu_hover(void) { return R.hover; }

bool plat__win_tray_menu_geom(plat_menu_geom *out, float *scale) {
    if (!R.menu) return false;
    *out = R.g;
    if (scale) *scale = R.scale;
    return true;
}

bool plat__win_tray_menu_bitmap(int *w, int *h, const uint32_t **bgra, int *x, int *y) {
    if (!R.menu || !R.menu_px) return false;
    *w = R.g.w;
    *h = R.g.h;
    *bgra = R.menu_px;
    if (x) *x = R.mx;
    if (y) *y = R.my;
    return true;
}

bool plat__win_tray_icon_pixels(int *size, uint32_t **bgra) {
    if (!R.icon_px || R.icon_size <= 0) return false;
    size_t n = (size_t)R.icon_size * (size_t)R.icon_size;
    uint32_t *c = malloc(n * sizeof *c);
    if (!c) return false;
    memcpy(c, R.icon_px, n * sizeof *c);
    *size = R.icon_size;
    *bgra = c;
    return true;
}

void plat__win_tray_callback(unsigned event, int x, int y) {
    if (R.host) SendMessageW(R.host, WM_TRAY, MAKEWPARAM((WORD)x, (WORD)y), MAKELPARAM((WORD)event, 1));
}

int plat__win_tray_readds(void) { return R.readds; }
int plat__win_tray_icon_builds(void) { return R.builds; }
void plat__win_tray_taskbar_created(void) {
    if (R.host && R.msg_created) SendMessageW(R.host, R.msg_created, 0, 0);
}

void plat__win_tray_test_force_fallback(bool on) { R.force_fallback = on; }
bool plat__win_tray_menu_fallback(void) { return R.menu && R.fallback; }
bool plat__win_tray_test_outside(int screen_x, int screen_y, bool button_down) {
    return menu_outside_check(screen_x, screen_y, button_down);
}
