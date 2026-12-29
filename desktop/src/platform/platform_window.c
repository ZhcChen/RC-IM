/* 平台层公共流程（022 T093 / T009）：窗口创建与位置记忆、无干扰模式开关、链接白名单后的打开、文件对话框后的输入复位、
 * 深浅色变化回调、核心唤醒配置。系统相关部分经 platform_internal.h 的钩子由各平台实现。 */
#include "platform_internal.h"
#include "platform_shell_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    cui_app *app;
    plat_window_desc desc;
    bool no_disturb;
    char state_path[2048];   /* 空串 = 不记忆 */
    int last_dark;           /* 上次回调（或创建时）的系统深浅色，-1 未知 */
    void (*theme_cb)(bool dark, void *user);
    void *theme_user;
    bool (*url_opener)(const char *url);
    plat_autosave autosave;  /* 位置自动保存去抖（T051） */
} g = { .last_dark = -1 };

bool plat_data_dir(char *out, size_t cap) {
#ifdef NDEBUG
    bool dev = false;
#else
    bool dev = true;   /* Debug 构建一律用 dev 目录，不碰正式版数据（plan“运行与恢复”） */
#endif
    return cc_default_data_dir(dev, out, cap) == CC_OK;
}

bool plat_no_disturb(void) { return g.no_disturb; }

/* 按当前显示器修正记忆的状态（NULL = 没有记忆）并应用到窗口的正常尺寸与位置，返回修正结果。 */
static plat_window_state apply_state(cui_app *app, const plat_window_state *saved) {
    plat_monitor mons[PLAT_MAX_MONITORS];
    int n = plat__monitors(mons, PLAT_MAX_MONITORS);
    plat_window_state s = plat_window_fix(saved, mons, n, plat__frame_insets(app), g.desc.min_width, g.desc.min_height,
                                          g.desc.width, g.desc.height);
    cui_vec2 cur = cui_app_size(app);
    if ((int)(cur.x + 0.5f) != s.width || (int)(cur.y + 0.5f) != s.height) plat__set_size(app, s.width, s.height);
    if (s.has_position) cui_app_set_position(app, s.x, s.y);
    return s;
}

cui_app *plat_window_create(const plat_window_desc *d) {
    if (!d || g.app) return NULL;
    g.desc = *d;
    g.no_disturb = plat_env_flag_value(getenv("CHATLY_NO_DISTURB"), d->no_disturb_default ? 1 : 0) == 1;
    g.state_path[0] = 0;
    memset(&g.autosave, 0, sizeof g.autosave);
    plat__before_create(g.no_disturb);
    plat__shell_prelaunch();   /* macOS：通知代理须在 finishLaunching（cui_app_create 内）之前登记 */
    /* 先隐藏创建：放好位置（或移到屏幕外）后再显示，避免窗口先在默认位置闪一下，也避免 CUI 自带的激活 */
    cui_app *app = cui_app_create(&(cui_app_desc){
        .title = d->title,
        .width = d->width, .height = d->height,
        .min_width = d->min_width, .min_height = d->min_height,
        .hidden = PLAT_HIDDEN_CREATE,
        .theme = d->dark ? CUI_THEME_DARK : CUI_THEME_LIGHT,
    });
    if (!app) return NULL;
    g.app = app;
    plat__attach(app);
    plat_shell_start();                                   /* 睡眠唤醒 / 网络监听、通知后端（T051） */
    plat__shell_attach_window(cui_app_native_window(app)); /* 关窗驻留、Dock 重开等窗口级钩子 */
    g.last_dark = plat_system_dark();
    if (g.no_disturb) {
        plat__show_no_disturb(app);
        return app;
    }
    plat_window_state saved = { 0 };
    bool loaded = false;
    char dir[1536];
    if (d->state_file && *d->state_file && plat_data_dir(dir, sizeof dir)) {
        snprintf(g.state_path, sizeof g.state_path, "%s/%s", dir, d->state_file);
        loaded = plat_window_state_load(g.state_path, &saved);
    }
    plat_window_state s = apply_state(app, loaded ? &saved : NULL);
    plat__show_normal(app, s.maximized);
    return app;
}

plat_window_state plat_test_apply_state(cui_app *app, const plat_window_state *saved) { return apply_state(app, saved); }

bool plat_window_save_state(cui_app *app) {
    if (!app) app = g.app;
    if (!app || g.no_disturb || !g.state_path[0]) return false;
    cui_window_placement pl;
    if (!cui_app_placement(app, &pl) || pl.width <= 0 || pl.height <= 0) return false;
    plat_window_state s = { pl.x, pl.y, pl.width, pl.height, pl.state == CUI_WINDOW_MAXIMIZED, pl.has_position };
    if (!plat_window_state_save(g.state_path, &s)) return false;
    int cur[6] = { s.x, s.y, s.width, s.height, s.maximized, s.has_position };
    plat_autosave_mark_saved(&g.autosave, cur);
    return true;
}

/* 位置 / 尺寸变化稳定 1.5 秒后保存一次（防异常退出丢位置）；最小化、隐藏时不记。
 * cui_app_placement 的 state 只有 NORMAL / MAXIMIZED（给的是还原后的矩形），最小化要单独问 cui_app_window_state。 */
static void autosave_poll(void) {
    if (!g.app || g.no_disturb || !g.state_path[0] || plat_window_hidden()) return;
    if (cui_app_window_state(g.app) == CUI_WINDOW_MINIMIZED) return;
    cui_window_placement pl;
    if (!cui_app_placement(g.app, &pl)) return;
    int cur[6] = { pl.x, pl.y, pl.width, pl.height, pl.state == CUI_WINDOW_MAXIMIZED, pl.has_position };
    double now = plat__now_ms();
    if (plat_autosave_step(&g.autosave, cur, now, 1500.0) && !plat_window_save_state(g.app))
        g.autosave.pending_since = now;   /* 写失败（磁盘满、目录只读）：隔 1.5 秒再试，不每帧重试 */
}

void plat_quit(void) {
    if (g.app) cui_app_quit(g.app);
}

void plat_window_destroy(cui_app *app) {
    if (!app) return;
    plat_window_save_state(app);
    plat__shell_detach_window();
    plat_shell_stop();
    plat__detach(app);
    cui_app_destroy(app);
    if (g.app == app) g.app = NULL;
    g.theme_cb = NULL;
    g.theme_user = NULL;
}

void plat_poll(void) {
    plat__wake_rearm();
    plat_shell_dispatch();   /* 睡眠唤醒、网络变化、激活请求、点通知等（T051） */
    autosave_poll();
    int dark = plat__theme_poll();
    if (dark < 0 || dark == g.last_dark) return;
    g.last_dark = dark;
    if (g.theme_cb) g.theme_cb(dark == 1, g.theme_user);
}

void plat_on_theme_changed(void (*cb)(bool dark, void *user), void *user) {
    g.theme_cb = cb;
    g.theme_user = user;
}

void plat_test_set_last_dark(int last) { g.last_dark = last; }

/* ---------------- 链接 ---------------- */

void plat_test_set_url_opener(bool (*opener)(const char *url)) { g.url_opener = opener; }

int plat_open_url(const char *url) {
    if (!plat_url_allowed(url)) return PLAT_URL_REJECTED;
    bool ok = g.url_opener ? g.url_opener(url) : plat__open_url_native(url);
    return ok ? PLAT_URL_OPENED : PLAT_URL_FAILED;
}

int plat_open_notify_settings(void) {
#if defined(__APPLE__)
    static const char *const URLS[] = { "x-apple.systempreferences:com.apple.Notifications-Settings.extension",
                                        "x-apple.systempreferences:com.apple.preference.notifications" };
#elif defined(_WIN32)
    static const char *const URLS[] = { "ms-settings:notifications" };
#else
    static const char *const URLS[] = { NULL };
#endif
    for (size_t i = 0; i < sizeof URLS / sizeof URLS[0]; i++) {
        if (!URLS[i]) break;
        if (g.url_opener ? g.url_opener(URLS[i]) : plat__open_url_native(URLS[i])) return PLAT_URL_OPENED;
    }
    return PLAT_URL_FAILED;
}

/* ---------------- 文件对话框 ---------------- */

static bool file_dialog(cui_app *app, bool save, const plat_file_dialog *d, char *out, size_t cap) {
    if (!app) app = g.app;
    if (!app || !out || cap == 0) return false;
    out[0] = 0;
    plat_file_dialog none = { 0 };
    bool ok = plat__file_dialog(app, save, d ? d : &none, out, cap);
    /* 对话框跑了自己的事件循环：释放按住的键与鼠标状态，下一帧重画（同 cui_app_file_dialog） */
    cui_ctx *ui = cui_app_ui(app);
    cui_input_focus(ui, false);
    cui_input_focus(ui, true);
    cui_input_mouse_leave(ui);
    cui_request_redraw(ui);
    if (!ok) out[0] = 0;
    return ok && out[0];
}

bool plat_file_open(cui_app *app, const plat_file_dialog *d, char *out, size_t cap) { return file_dialog(app, false, d, out, cap); }
bool plat_file_save(cui_app *app, const plat_file_dialog *d, char *out, size_t cap) { return file_dialog(app, true, d, out, cap); }

bool plat_folder_pick(cui_app *app, const char *title, char *out, size_t cap) {
    if (!app) app = g.app;
    if (!app || !out || cap == 0) return false;
    out[0] = 0;
    bool ok = plat__folder_dialog(app, title, out, cap);
    cui_ctx *ui = cui_app_ui(app);   /* 同 file_dialog：对话框期间的按键与鼠标不再有效 */
    cui_input_focus(ui, false);
    cui_input_focus(ui, true);
    cui_input_mouse_leave(ui);
    cui_request_redraw(ui);
    if (!ok) out[0] = 0;
    return ok && out[0];
}

int plat_file_open_multi(cui_app *app, const plat_file_dialog *d, char ***out) {
    if (!out) return -1;
    *out = NULL;
    if (!app) app = g.app;
    if (!app) return -1;
    plat_file_dialog none = { 0 };
    int n = plat__file_dialog_multi(app, d ? d : &none, out);
    cui_ctx *ui = cui_app_ui(app);   /* 同 file_dialog：对话框期间的按键与鼠标不再有效 */
    cui_input_focus(ui, false);
    cui_input_focus(ui, true);
    cui_input_mouse_leave(ui);
    cui_request_redraw(ui);
    if (n <= 0) {
        if (*out) plat_paths_free(*out, n > 0 ? n : 0);
        *out = NULL;
        return n < 0 ? -1 : 0;
    }
    return n;
}

void plat_paths_free(char **paths, int n) {
    if (!paths) return;
    for (int i = 0; i < n; i++) free(paths[i]);
    free(paths);
}

/* ---------------- Windows 多选缓冲区解析（纯逻辑） ---------------- */

void plat__wpaths_free(unsigned short **paths, int n) {
    if (!paths) return;
    for (int i = 0; i < n; i++) free(paths[i]);
    free(paths);
}

/* 从 buf[at] 起找本段结尾的 0；cap 内没有返回 (size_t)-1 */
static size_t wseg_len(const unsigned short *buf, size_t cap, size_t at) {
    for (size_t i = at; i < cap; i++)
        if (buf[i] == 0) return i - at;
    return (size_t)-1;
}

static unsigned short *wjoin(const unsigned short *dir, size_t dl, const unsigned short *name, size_t nl) {
    bool sep = dl > 0 && dir[dl - 1] != '\\' && dir[dl - 1] != '/';
    unsigned short *p = malloc((dl + (sep ? 1 : 0) + nl + 1) * sizeof *p);
    if (!p) return NULL;
    memcpy(p, dir, dl * sizeof *p);
    size_t k = dl;
    if (sep) p[k++] = '\\';
    memcpy(p + k, name, nl * sizeof *p);
    p[k + nl] = 0;
    return p;
}

int plat__multisel_parse(const unsigned short *buf, size_t cap, unsigned short ***out) {
    if (!out) return -1;
    *out = NULL;
    if (!buf || cap == 0) return -1;
    size_t dl = wseg_len(buf, cap, 0);
    if (dl == (size_t)-1) return -1;
    if (dl == 0) return 0;   /* 空缓冲区 */
    /* 先数文件名段数（目录段之后、空段之前） */
    int names = 0;
    size_t at = dl + 1;
    for (;;) {
        if (at >= cap) return -1;   /* 缺结尾的空段 */
        size_t l = wseg_len(buf, cap, at);
        if (l == (size_t)-1) return -1;
        if (l == 0) break;
        names++;
        at += l + 1;
    }
    int n = names ? names : 1;
    unsigned short **v = calloc((size_t)n, sizeof *v);
    if (!v) return -1;
    if (!names) {   /* 单选：整段就是完整路径 */
        v[0] = malloc((dl + 1) * sizeof *v[0]);
        if (!v[0]) { free(v); return -1; }
        memcpy(v[0], buf, (dl + 1) * sizeof *v[0]);
        *out = v;
        return 1;
    }
    at = dl + 1;
    for (int i = 0; i < names; i++) {
        size_t l = wseg_len(buf, cap, at);
        v[i] = wjoin(buf, dl, buf + at, l);
        if (!v[i]) { plat__wpaths_free(v, i); return -1; }
        at += l + 1;
    }
    *out = v;
    return names;
}

/* ---------------- Windows 剪贴板 DIB（纯逻辑） ---------------- */

static uint32_t rd32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const unsigned char *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void wr32(unsigned char *p, uint32_t v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24); }
static void wr16(unsigned char *p, uint16_t v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }

/* 掩码 → 起始位与位宽；取值时按位宽放大到 8 位 */
typedef struct { uint32_t mask; int shift, bits; } dib_chan;
static dib_chan dib_chan_of(uint32_t mask) {
    dib_chan c = { mask, 0, 0 };
    if (!mask) return c;
    while (!(mask & 1u)) { mask >>= 1; c.shift++; }
    while (mask & 1u) { mask >>= 1; c.bits++; }
    return c;
}
static unsigned char dib_chan_get(dib_chan c, uint32_t px) {
    if (!c.bits) return 0;
    uint32_t v = (px & c.mask) >> c.shift;
    if (c.bits >= 8) return (unsigned char)(v >> (c.bits - 8));
    uint32_t max = (1u << c.bits) - 1u;
    return (unsigned char)((v * 255u + max / 2u) / max);
}

enum { DIB_RGB = 0, DIB_BITFIELDS = 3, DIB_ALPHABITFIELDS = 6 };

size_t plat__png_length(const unsigned char *p, size_t size) {
    static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    if (!p || size < 8 || memcmp(p, sig, 8) != 0) return 0;
    size_t off = 8;
    while (size - off >= 12) {   /* 块：长度（大端）、类型、数据、CRC */
        size_t len = ((size_t)p[off] << 24) | ((size_t)p[off + 1] << 16) | ((size_t)p[off + 2] << 8) | p[off + 3];
        if (len > size - off - 12) return 0;
        bool iend = memcmp(p + off + 4, "IEND", 4) == 0;
        off += 12 + len;
        if (iend) return off;
    }
    return 0;
}

unsigned char *plat__dib_to_bgra(const unsigned char *dib, size_t size, int *w, int *h) {
    if (!dib || size < 40) return NULL;
    uint32_t hs = rd32(dib);
    if (hs < 40 || hs > size) return NULL;
    int32_t width = (int32_t)rd32(dib + 4), height = (int32_t)rd32(dib + 8);
    unsigned bpp = rd16(dib + 14);
    uint32_t comp = rd32(dib + 16), clr_used = rd32(dib + 32);
    if (width <= 0 || height == 0 || height == INT32_MIN || width > 65535 || height > 65535 || height < -65535) return NULL;
    if (!(bpp == 24 && comp == DIB_RGB) && !(bpp == 32 && (comp == DIB_RGB || comp == DIB_BITFIELDS || comp == DIB_ALPHABITFIELDS)))
        return NULL;
    bool top_down = height < 0;
    int ah = top_down ? -height : height;
    size_t off = hs;
    uint32_t rm = 0x00ff0000u, gm = 0x0000ff00u, bm = 0x000000ffu, am = 0;
    bool use_alpha_byte = false;
    if (comp == DIB_BITFIELDS || comp == DIB_ALPHABITFIELDS) {
        size_t nmask = comp == DIB_ALPHABITFIELDS ? 4 : 3;
        const unsigned char *m = dib + 40;   /* V2+ 头：掩码在头里（V2 只有 RGB，V3+ 带 alpha）；40 字节头：紧跟在头后 */
        if (hs > 40 && hs < 52) return NULL;   /* 比 40 长却放不下三个掩码：按损坏处理（不越界读；T032 复核 L1） */
        if (hs == 40) {
            if (size < 40 + nmask * 4) return NULL;
            off += nmask * 4;
        }
        rm = rd32(m);
        gm = rd32(m + 4);
        bm = rd32(m + 8);
        am = ((hs == 40 && nmask == 4) || hs >= 56) ? rd32(m + 12) : 0;
        if (!rm || !gm || !bm) return NULL;
    } else if (bpp == 32) {
        use_alpha_byte = true;   /* BI_RGB 32 位：第四字节约定上不用，但不少程序在里面放 alpha */
    }
    if (clr_used > 256) return NULL;
    off += (size_t)clr_used * 4;   /* 高位深也可能带可选调色板 */
    size_t stride = (((size_t)width * bpp + 31) / 32) * 4;
    if (off > size || stride * (size_t)ah > size - off) return NULL;
    unsigned char *out = malloc((size_t)width * (size_t)ah * 4);
    if (!out) return NULL;
    dib_chan cr = dib_chan_of(rm), cg = dib_chan_of(gm), cb = dib_chan_of(bm), ca = dib_chan_of(am);
    bool any_alpha = false;
    for (int y = 0; y < ah; y++) {
        const unsigned char *src = dib + off + stride * (size_t)(top_down ? y : ah - 1 - y);
        unsigned char *dst = out + (size_t)y * (size_t)width * 4;
        for (int x = 0; x < width; x++, dst += 4) {
            if (bpp == 24) {
                const unsigned char *p = src + (size_t)x * 3;
                dst[0] = p[0], dst[1] = p[1], dst[2] = p[2], dst[3] = 255;
            } else if (use_alpha_byte) {
                const unsigned char *p = src + (size_t)x * 4;
                dst[0] = p[0], dst[1] = p[1], dst[2] = p[2], dst[3] = p[3];
                if (p[3]) any_alpha = true;
            } else {
                uint32_t v = rd32(src + (size_t)x * 4);
                dst[0] = dib_chan_get(cb, v), dst[1] = dib_chan_get(cg, v), dst[2] = dib_chan_get(cr, v);
                dst[3] = ca.bits ? dib_chan_get(ca, v) : 255;
            }
        }
    }
    if (use_alpha_byte && !any_alpha)   /* 第四字节全 0：没有 alpha，按不透明 */
        for (size_t i = 3, n = (size_t)width * (size_t)ah * 4; i < n; i += 4) out[i] = 255;
    *w = width;
    *h = ah;
    return out;
}

unsigned char *plat__rgba_to_dib(const unsigned char *rgba, int w, int h, size_t *size) {
    if (!rgba || w <= 0 || h <= 0 || !size || (size_t)w * (size_t)h > ((size_t)1 << 28)) return NULL;
    size_t stride = (size_t)w * 4, total = 40 + stride * (size_t)h;
    unsigned char *d = calloc(1, total);
    if (!d) return NULL;
    wr32(d, 40);
    wr32(d + 4, (uint32_t)w);
    wr32(d + 8, (uint32_t)h);   /* 正高：底朝上 */
    wr16(d + 12, 1);
    wr16(d + 14, 32);
    wr32(d + 16, DIB_RGB);
    wr32(d + 20, (uint32_t)(stride * (size_t)h));
    wr32(d + 24, 2835);   /* 72 DPI */
    wr32(d + 28, 2835);
    for (int y = 0; y < h; y++) {
        const unsigned char *s = rgba + stride * (size_t)y;
        unsigned char *t = d + 40 + stride * (size_t)(h - 1 - y);
        for (int x = 0; x < w; x++, s += 4, t += 4) t[0] = s[2], t[1] = s[1], t[2] = s[0], t[3] = s[3];
    }
    *size = total;
    return d;
}

/* ---------------- 核心 ---------------- */

void plat_core_wake(void *user) {
    (void)user;
    plat_wake();
}

void plat_core_config(cc_config *cfg) {
    if (!cfg) return;
    cfg->wake = plat_core_wake;
    cfg->wake_user = NULL;
#if defined(_WIN32)
    cfg->platform = "windows";
#elif defined(__APPLE__)
    cfg->platform = "macos";
#else
    cfg->platform = "linux";
#endif
}

void plat_free(void *p) { free(p); }
