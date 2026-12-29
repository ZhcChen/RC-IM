/* 托盘、自绘菜单与 Toast 的纯逻辑（022 T052）：参数检查、菜单尺寸 / 命中 / 键盘移动 / 定位、抗锯齿覆盖率、
 * UTF-16 截断、Toast XML 与 Tag。不依赖系统 API，各平台都编译，ui_tests 直接测（tests/ui_platform_shell_tests.c）。 */
#include "platform_shell.h"

#include <stdio.h>
#include <string.h>

/* ---------------- UTF-8 ---------------- */

/* 解一个 UTF-8 字符（严格：拒绝过长编码、代理区、截断），返回字节数，非法返回 0。 */
static int utf8_next(const unsigned char *p, unsigned *cp_out) {
    unsigned c = p[0], cp;
    int n;
    if (c < 0x80) { *cp_out = c; return 1; }
    if (c >= 0xc2 && c <= 0xdf) { n = 1; cp = c & 0x1f; }
    else if (c >= 0xe0 && c <= 0xef) { n = 2; cp = c & 0x0f; }
    else if (c >= 0xf0 && c <= 0xf4) { n = 3; cp = c & 0x07; }
    else return 0;
    for (int i = 1; i <= n; i++) {
        if ((p[i] & 0xc0) != 0x80) return 0;
        cp = (cp << 6) | (p[i] & 0x3f);
    }
    if ((n == 2 && cp < 0x800) || (n == 3 && (cp < 0x10000 || cp > 0x10ffff)) || (cp >= 0xd800 && cp <= 0xdfff)) return 0;
    *cp_out = cp;
    return n + 1;
}

static bool utf8_valid(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    unsigned cp;
    while (*p) {
        int k = utf8_next(p, &cp);
        if (!k) return false;
        p += k;
    }
    return true;
}

int plat_utf16_prefix(const char *utf8, int max_units) {
    if (!utf8 || max_units < 0) return -1;
    const unsigned char *p = (const unsigned char *)utf8;
    int units = 0, keep = 0;
    unsigned cp;
    while (p[keep]) {
        int k = utf8_next(p + keep, &cp);
        if (!k) return -1;
        int u = cp >= 0x10000 ? 2 : 1;
        if (units + u > max_units) {
            /* 超出：继续校验剩余部分，保证返回值只对合法输入有意义 */
            for (int j = keep; p[j];) {
                int kk = utf8_next(p + j, &cp);
                if (!kk) return -1;
                j += kk;
            }
            return keep;
        }
        units += u;
        keep += k;
    }
    return keep;
}

/* ---------------- 托盘参数 ---------------- */

int plat_tray_validate(const plat_tray_desc *d) {
    if (!d || d->n_items < 0 || d->n_items > PLAT_TRAY_ITEMS_MAX || (d->n_items > 0 && !d->items)) return PLAT_TRAY_INVALID;
    if (d->tooltip && !utf8_valid(d->tooltip)) return PLAT_TRAY_INVALID;
    for (int i = 0; i < d->n_items; i++) {
        const plat_tray_item *it = &d->items[i];
        if (it->separator) continue;
        if (it->id <= 0 || !it->label || !*it->label) return PLAT_TRAY_INVALID;
        if (strlen(it->label) > PLAT_TRAY_LABEL_MAX || !utf8_valid(it->label)) return PLAT_TRAY_INVALID;
        for (int j = 0; j < i; j++)
            if (!d->items[j].separator && d->items[j].id == it->id) return PLAT_TRAY_INVALID;
    }
    return PLAT_TRAY_OK;
}

/* ---------------- 自绘菜单 ---------------- */

/* 与 ui/overlay.c 的 M_* 一致（逻辑点） */
enum { MENU_PAD_Y = 6, MENU_ROW_H = 34, MENU_SEP_H = 11, MENU_PAD_X = 14, MENU_MIN_W = 220, MENU_MAX_W = 360, MENU_RADIUS = 12 };

static int px(float v, float scale) {
    float r = v * scale;
    return (int)(r + 0.5f);
}

void plat_menu_measure(const plat_tray_item *items, int n, const int *text_w, float scale, plat_menu_geom *g) {
    memset(g, 0, sizeof *g);
    if (scale <= 0) scale = 1;
    if (n < 0) n = 0;
    if (n > PLAT_TRAY_ITEMS_MAX) n = PLAT_TRAY_ITEMS_MAX;
    g->n = n;
    g->pad_x = px(MENU_PAD_X, scale);
    g->radius = px(MENU_RADIUS, scale);
    int y = px(MENU_PAD_Y, scale), w = 0;
    for (int i = 0; i < n; i++) {
        bool sep = items[i].separator;
        g->top[i] = y;
        g->height[i] = px(sep ? MENU_SEP_H : MENU_ROW_H, scale);
        y += g->height[i];
        if (!sep && text_w) {
            int rw = (text_w[i] > 0 ? text_w[i] : 0) + 2 * g->pad_x;
            if (rw > w) w = rw;
        }
    }
    int lo = px(MENU_MIN_W, scale), hi = px(MENU_MAX_W, scale);
    g->w = w < lo ? lo : w > hi ? hi : w;
    g->h = y + px(MENU_PAD_Y, scale);
}

static bool clickable(const plat_tray_item *it) { return !it->separator && !it->disabled; }

plat_menu_colors plat_menu_colors_resolve(const plat_menu_colors *in, bool dark) {
    plat_menu_colors c = { 0 };
    if (in) c = *in;
    if (c.bg || c.text || c.text_disabled || c.hover || c.separator) return c;
    /* v4 令牌（src/theme/v4_tokens.c）：bg_elevated、text、text_tertiary、bg_hover、separator */
    if (dark) {
        c.bg = 0x2b2b2bffu; c.text = 0xffffffffu; c.text_disabled = 0x6d6d6dffu; c.hover = 0x3a3a3cffu; c.separator = 0x3d3d3dffu;
    } else {
        c.bg = 0xffffffffu; c.text = 0x000000ffu; c.text_disabled = 0x8b959effu; c.hover = 0xf4f4f5ffu; c.separator = 0xe7e7e9ffu;
    }
    return c;
}

int plat_menu_hit(const plat_menu_geom *g, const plat_tray_item *items, int x, int y) {
    if (!g || !items || x < 0 || y < 0 || x >= g->w || y >= g->h) return -1;
    for (int i = 0; i < g->n; i++)
        if (y >= g->top[i] && y < g->top[i] + g->height[i]) return clickable(&items[i]) ? i : -1;
    return -1;
}

int plat_menu_step(const plat_tray_item *items, int n, int cur, int dir) {
    if (!items || n <= 0) return -1;
    dir = dir < 0 ? -1 : 1;
    int start = cur < 0 || cur >= n ? (dir > 0 ? -1 : n) : cur;
    for (int k = 1; k <= n; k++) {
        int i = ((start + dir * k) % n + n) % n;
        if (clickable(&items[i])) return i;
    }
    return -1;
}

void plat_menu_place(int ax, int ay, int w, int h, const int work[4], int *x, int *y) {
    int l = work[0], t = work[1], r = work[2], b = work[3];
    int nx = ax, ny = ay - h;          /* 上方、左边与锚点对齐（任务栏在底部时的习惯） */
    if (nx + w > r) nx = ax - w;       /* 右边放不下 → 锚点左侧 */
    if (ny < t) ny = ay;               /* 上方放不下 → 下方（任务栏在顶部） */
    if (nx + w > r) nx = r - w;
    if (nx < l) nx = l;
    if (ny + h > b) ny = b - h;
    if (ny < t) ny = t;
    *x = nx;
    *y = ny;
}

/* 子样本点 (sx, sy) 是否在圆角矩形内 */
static bool in_rrect(float sx, float sy, int w, int h, int r) {
    if (sx < 0 || sy < 0 || sx >= w || sy >= h) return false;
    float cx = sx < r ? r : sx > w - r ? w - r : sx;
    float cy = sy < r ? r : sy > h - r ? h - r : sy;
    float dx = sx - cx, dy = sy - cy;
    return dx * dx + dy * dy <= (float)r * (float)r;
}

int plat_rrect_cover(int px_, int py_, int w, int h, int r) {
    if (w <= 0 || h <= 0) return 0;
    if (r < 0) r = 0;
    if (2 * r > w) r = w / 2;
    if (2 * r > h) r = h / 2;
    int hit = 0;
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++)
            if (in_rrect(px_ + (i + 0.5f) / 4.0f, py_ + (j + 0.5f) / 4.0f, w, h, r)) hit++;
    return hit * 255 / 16;
}

int plat_disc_cover(int px_, int py_, float cx, float cy, float rad) {
    if (rad <= 0) return 0;
    int hit = 0;
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) {
            float dx = px_ + (i + 0.5f) / 4.0f - cx, dy = py_ + (j + 0.5f) / 4.0f - cy;
            if (dx * dx + dy * dy <= rad * rad) hit++;
        }
    return hit * 255 / 16;
}

/* ---------------- Toast ---------------- */

typedef struct { char *out; size_t cap, n; bool over; } sbuf;

static void put(sbuf *b, const char *s, size_t len) {
    if (b->over || b->n + len >= b->cap) { b->over = true; return; }
    memcpy(b->out + b->n, s, len);
    b->n += len;
    b->out[b->n] = 0;
}
static void puts_(sbuf *b, const char *s) { put(b, s, strlen(s)); }

static void put_text(sbuf *b, const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
        case '&': puts_(b, "&amp;"); break;
        case '<': puts_(b, "&lt;"); break;
        case '>': puts_(b, "&gt;"); break;
        case '"': puts_(b, "&quot;"); break;
        case '\'': puts_(b, "&apos;"); break;
        default:
            /* XML 1.0 只允许 \t \n \r 这几个控制字符；U+FFFE / U+FFFF（EF BF BE / EF BF BF）也不是合法字符（复核 T052），
             * 同样换成空格（代理区已由 plat_notify_post 的 UTF-8 检查挡住） */
            if (*p < 0x20 && *p != '\t' && *p != '\n' && *p != '\r') puts_(b, " ");
            else if (p[0] == 0xEF && p[1] == 0xBF && (p[2] == 0xBE || p[2] == 0xBF)) {
                puts_(b, " ");
                p += 2;
            } else put(b, (const char *)p, 1);
        }
    }
}

int plat_toast_xml(const plat_notification *n, char *out, size_t cap) {
    if (!n || !n->title || !out || cap == 0) return -1;
    sbuf b = { out, cap, 0, false };
    out[0] = 0;
    puts_(&b, "<toast><visual><binding template=\"ToastGeneric\"><text hint-maxLines=\"1\">");
    put_text(&b, n->title);
    puts_(&b, "</text>");
    if (n->body && *n->body) {
        puts_(&b, "<text>");
        put_text(&b, n->body);
        puts_(&b, "</text>");
    }
    puts_(&b, "</binding></visual>");
    if (n->silent) puts_(&b, "<audio silent=\"true\"/>");
    puts_(&b, "</toast>");
    if (b.over) { out[0] = 0; return -1; }
    return (int)b.n;
}

void plat_toast_tag(const char *s, char out[17]) {
    uint64_t h = plat_net_hash(PLAT_NET_HASH_INIT, s ? s : "", s ? strlen(s) : 0);
    snprintf(out, 17, "%016llx", (unsigned long long)h);
}

int plat_toast_auth_from_setting(int setting, bool registered) {
    switch (setting) {
    case 0: return PLAT_NOTIFY_AUTH_AUTHORIZED;
    case 1:
    case 2:
    case 3: return PLAT_NOTIFY_AUTH_DENIED;
    default: /* 4 DisabledByManifest，或读不到（未登记的 AUMID 读 Setting 返回 0x80070490 ERROR_NOT_FOUND） */
        return registered ? PLAT_NOTIFY_AUTH_UNAVAILABLE : PLAT_NOTIFY_AUTH_NOT_DETERMINED;
    }
}
