/* 头像（022 T090），见 avatar.h。 */
#include "avatar.h"
#include "comp_logic.h"
#include "geom.h"
#include "icon.h"
#include "imgcache.h"
#include "text.h"
#include "theme/palette.h"
#include "theme/typography.h"

#include <math.h>
#include <string.h>

void ui_avatar_paint(cui_ctx *ui, cui_rect r, const ui_avatar_spec *a) {
    float size = MIN(r.w, r.h);
    cui_rect c = RECT(r.x, r.y, size, size);
    int iw = a->image_w, ih = a->image_h;
    cui_texture tex = a->saved ? 0 : a->image;
    if (!a->saved && !tex && a->src) tex = imgcache_get(a->src, NULL, &iw, &ih); /* 直接调用 paint 的也能用来源 */
    if (a->saved) {
        cui_draw_rect(ui, c, CUI_CORNERS(size / 2), P.accent);
        icon_c(ui, "star", c, roundf(size * 0.44f), CUI_RGB(0xffffff));
    } else if (tex) {
        cui_rect uv = RECT(0, 0, 1, 1);
        if (iw > 0 && ih > 0 && iw != ih) { /* 填满：短边对齐，长边居中裁切 */
            if (iw > ih) {
                uv.w = (float)ih / (float)iw;
                uv.x = (1 - uv.w) / 2;
            } else {
                uv.h = (float)iw / (float)ih;
                uv.y = (1 - uv.h) / 2;
            }
        }
        cui_draw_image(ui, tex, c, uv, CUI_CORNERS(size / 2), CUI_RGB(0xffffff));
    } else {
        int k = a->color >= 1 && a->color <= 7 ? a->color : comp_avatar_color(a->key && *a->key ? a->key : a->name);
        cui_draw_rect_gradient(ui, c, CUI_CORNERS(size / 2), CUI_RGB(AV_TOP[k]), CUI_RGB(AV_BOT[k]));
        char ini[16];
        comp_initials(a->name ? a->name : "", ini, sizeof ini);
        if (ini[0]) {
            float fs = roundf(size * 0.38f);
            float w = line_w(ui, F_SEMI, fs, ini);
            draw_str(ui, F_SEMI, fs, c.x + (size - w) * 0.5f, c.y, size, CUI_RGB(0xffffff), ini, -1);
        }
    }
    if (a->online) {
        float d = MAX(10.0f, size * 0.22f) + 4;
        float cx = c.x + size - 1 - d / 2, cy = c.y + size - 1 - d / 2;
        cui_draw_circle(ui, V2(cx, cy), d / 2, a->ring);
        cui_draw_circle(ui, V2(cx, cy), d / 2 - 2, P.online);
    }
}

typedef struct {
    ui_avatar_spec a;
} avatar_data;

static void paint_avatar(cui_ctx *ui, cui_rect r, void *user) { ui_avatar_paint(ui, r, &((avatar_data *)user)->a); }

bool ui_avatar(cui_ctx *ui, const char *id, float size, const ui_avatar_spec *a) {
    avatar_data d;
    d.a = *a;
    d.a.src = NULL; /* 绘制回调晚于本函数返回：来源在这里解析成纹理 */
    if (!a->image && a->src && !a->saved) d.a.image = imgcache_get(a->src, NULL, &d.a.image_w, &d.a.image_h);
    d.a.name = a->name ? cui_frame_strdup(ui, a->name) : NULL;
    d.a.key = a->key ? cui_frame_strdup(ui, a->key) : NULL;
    cui_canvas_result res = cui_canvas(ui, id, CUI_PX(size), CUI_PX(size), paint_avatar, &d, sizeof d);
    return res.clicked;
}
