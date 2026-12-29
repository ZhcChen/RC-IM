#include "icon.h"
#include "geom.h"
#include "theme/v4_icons.h"

#include <math.h>

/* 在 (x, y) 处画 size 大小的图标；线宽固定 1.7（设计稿 vector-effect: non-scaling-stroke），圆头。 */
void icon_at(cui_ctx *ui, const char *name, float x, float y, float size, cui_color col) {
    const v4_icon_def *d = v4_icon_find(name);
    if (!d) return;
    float s = size / 24.0f, sw = 1.7f;
    cui_vec2 pts[256];
    int k = 0;
    while (k < d->len) {
        int kind = (int)d->data[k], n = (int)d->data[k + 1];
        k += 2;
        if (kind == 3) {
            cui_draw_circle(ui, V2(x + d->data[k] * s, y + d->data[k + 1] * s), d->data[k + 2] * s, col);
            k += 3;
            continue;
        }
        int m = MIN(n, 256);
        for (int i = 0; i < m; i++) pts[i] = V2(x + d->data[k + 2 * i] * s, y + d->data[k + 2 * i + 1] * s);
        k += 2 * n;
        if (kind == 2) { cui_draw_polygon(ui, pts, m, col); continue; }
        if (m == 2 && fabsf(pts[0].x - pts[1].x) < 0.01f && fabsf(pts[0].y - pts[1].y) < 0.01f) {
            cui_draw_circle(ui, pts[0], sw * 0.5f, col);
            continue;
        }
        cui_draw_polyline(ui, pts, m, sw, col, kind == 1);
        if (kind == 0) {
            cui_draw_circle(ui, pts[0], sw * 0.5f, col);
            cui_draw_circle(ui, pts[m - 1], sw * 0.5f, col);
        }
    }
}
void icon_c(cui_ctx *ui, const char *name, cui_rect r, float size, cui_color col) {
    icon_at(ui, name, r.x + (r.w - size) * 0.5f, r.y + (r.h - size) * 0.5f, size, col);
}
