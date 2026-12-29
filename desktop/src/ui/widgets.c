/* 通用绘制件：头像、角标、发送状态勾、胶囊、气泡底。基础组件库（T090）在此基础上扩展。 */
#include "widgets.h"
#include "geom.h"
#include "icon.h"
#include "text.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "vm.h"
#include "avatar.h"
#include "imgcache.h"
#include "bridge.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

void initials(const char *name, char *out, size_t cap) {
    /* 与 mock.js 一致：多个词取前两个词的首字，否则取首字；转大写 */
    const char *p = name;
    while (*p == ' ') p++;
    const char *sp = strchr(p, ' ');
    int l1;
    u8cp(p, &l1);
    if (sp && sp[1] && sp[1] != ' ' && sp[1] != '(') {
        int l2;
        u8cp(sp + 1, &l2);
        snprintf(out, cap, "%.*s%.*s", l1, p, l2, sp + 1);
    } else snprintf(out, cap, "%.*s", l1, p);
    for (char *q = out; *q; q++) *q = (char)toupper((unsigned char)*q);
}

/* 头像：渐变圆 + 首字母；saved 为主色底 + 星标；online 时右下角绿点（白边为 ring 色） */
void draw_avatar(cui_ctx *ui, float x, float y, float size, const char *name, int av, bool saved, bool online, cui_color ring) {
    cui_rect r = RECT(x, y, size, size);
    if (saved) {
        /* ring 是头像所在的底色：落在主色底上（选中的会话行）时主色圆会和底融在一起，改成白圆 + 主色星标 */
        bool on_accent = memcmp(&ring, &P.accent, sizeof ring) == 0;
        cui_draw_rect(ui, r, CUI_CORNERS(size / 2), on_accent ? CUI_RGB(0xffffff) : P.accent);
        icon_c(ui, "star", r, 24, on_accent ? P.accent : CUI_RGB(0xffffff));
    } else {
        int a = av < 1 || av > 7 ? 3 : av;
        cui_draw_rect_gradient(ui, r, CUI_CORNERS(size / 2), CUI_RGB(AV_TOP[a]), CUI_RGB(AV_BOT[a]));
        char ini[16];
        initials(name, ini, sizeof ini);
        float fs = roundf(size * 0.38f);
        float w = text_w(ui, F_SEMI, fs, ini, -1) + (float)(strlen(ini) > 1 ? 0.3f : 0);
        draw_str(ui, F_SEMI, fs, x + (size - w) * 0.5f, y, size, CUI_RGB(0xffffff), ini, -1);
    }
    if (online) {
        float d = MAX(10.0f, size * 0.22f) + 4;   /* content-box：22% 圆点 + 两侧 2px 边 */
        float cx = x + size - 1 - d / 2, cy = y + size - 1 - d / 2;
        cui_draw_circle(ui, V2(cx, cy), d / 2, ring);
        cui_draw_circle(ui, V2(cx, cy), d / 2 - 2, P.online);
    }
}

void draw_avatar_src(cui_ctx *ui, float x, float y, float size, const char *name, int av, bool saved, bool online, cui_color ring,
                     const vm_avsrc *src) {
    cc_image_ref ref;
    char ver[1100];
    if (!saved && src && imgcache_active() && bridge_avatar_ref(src, &ref, ver, sizeof ver)) {
        int st = IMGCACHE_NONE, w = 0, h = 0;
        cui_texture tex = imgcache_get(&ref, &st, &w, &h);   /* 同一缓存键界面层只请求一次；失败的不会每帧重试 */
        if (tex) {
            ui_avatar_spec a = { .image = tex, .image_w = w, .image_h = h, .online = online, .ring = ring };
            ui_avatar_paint(ui, RECT(x, y, size, size), &a);
            return;
        }
    }
    draw_avatar(ui, x, y, size, name, av, saved, online, ring);
}

/* 未读角标：min 22×22，pad 0 7，13px/600 */
float badge_w(cui_ctx *ui, const char *t) { return MAX(22.0f, text_w(ui, F_SEMI, 13, t, -1) + 14); }
void draw_badge(cui_ctx *ui, float x, float y, const char *t, cui_color bg, cui_color fg) {
    float w = badge_w(ui, t);
    cui_draw_rect(ui, RECT(x, y, w, 22), CUI_CORNERS(11), bg);
    float tw = text_w(ui, F_SEMI, 13, t, -1);
    draw_str(ui, F_SEMI, 13, x + (w - tw) * 0.5f, y, 22, fg, t, -1);
}

void draw_status_tick(cui_ctx *ui, float x, float y, int st, cui_color col) {
    if (st == VM_ST_READ) icon_at(ui, "checks", x, y, 16, col);
    else if (st == VM_ST_SENT) icon_at(ui, "check", x, y, 16, col);
    else if (st == VM_ST_PENDING) icon_at(ui, "clock", x, y, 16, col);
    else if (st == VM_ST_FAILED || st == VM_ST_UNCERTAIN) icon_at(ui, "alert", x, y, 16, col);
}

/* 气泡底：阴影 + 圆角（尾巴一角 4px）+ 尾巴（设计稿 clip-path 曲线，切片近似） */
void draw_bubble_bg(cui_ctx *ui, cui_rect b, bool me, bool tail, cui_color fill, bool media_top) {
    (void)media_top;
    cui_corners cr = { 18, 18, 18, 18 };
    if (tail) { if (me) cr.br = 4; else cr.bl = 4; }
    cui_draw_shadow(ui, b, cr, 2, 0, V2(0, 1), P.shadow);
    cui_draw_rect(ui, b, cr, fill);
    if (!tail) return;
    /* 入站：path("M10 0 V16 H0 C5 14 9 10 10 0 Z")，left:-6 bottom:0；出站镜像 */
    float ox = me ? b.x + b.w - 4 : b.x - 6, oy = b.y + b.h - 16;
    enum { N = 14 };
    cui_vec2 c[N + 1];
    for (int i = 0; i <= N; i++) {   /* 曲线 (0,16) → (10,0)，控制点 (5,14) (9,10) */
        float t = (float)i / N, u = 1 - t;
        float x = 3 * u * u * t * 5 + 3 * u * t * t * 9 + t * t * t * 10;
        float y = u * u * u * 16 + 3 * u * u * t * 14 + 3 * u * t * t * 10;
        if (me) x = 10 - x;
        c[i] = V2(ox + x, oy + y);
    }
    float inner_x = me ? ox - 2 : ox + 12;   /* 伸进气泡内部，接缝被气泡盖住 */
    for (int i = 0; i < N; i++) {
        cui_vec2 q[4] = { c[i], c[i + 1], V2(inner_x, c[i + 1].y - 0.4f), V2(inner_x, c[i].y + 0.4f) };
        if (i > 0) { q[0].y += 0.4f; }
        cui_draw_polygon(ui, q, 4, fill);
    }
}

void paint_pill(cui_ctx *ui, cui_rect row, float y, const char *t, cui_color bg, float fs, cui_font f) {
    float w = text_w(ui, f, fs, t, -1) + 20;
    cui_rect pr = RECT(row.x + (row.w - w) * 0.5f, y, w, 24);
    cui_draw_rect(ui, pr, CUI_CORNERS(12), bg);
    draw_str(ui, f, fs, pr.x + 10, pr.y, 24, CUI_RGB(0xffffff), t, -1);
}
