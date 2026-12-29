/* 图片查看器的纯逻辑（022 T033），见 viewer_logic.h。 */
#include "viewer_logic.h"

#include <math.h>

static float zoom_of(const vw_view *v) { return v->zoom > 0 ? v->zoom : 1.0f; }

float vw_fit_scale(float iw, float ih, float sw, float sh) {
    if (iw <= 0 || ih <= 0 || sw <= 0 || sh <= 0) return 1.0f;
    float s = sw / iw;
    if (sh / ih < s) s = sh / ih;
    return s < 1.0f ? s : 1.0f;
}

int vw_local_px(float sw, float sh, float scale) {
    float long_edge = (sw > sh ? sw : sh) * (scale > 1.0f ? scale : 1.0f);
    if (!(long_edge > 0)) return VW_LOCAL_PX_MIN;
    int px = (int)ceilf(long_edge / 512.0f) * 512;
    return px < VW_LOCAL_PX_MIN ? VW_LOCAL_PX_MIN : px > VW_LOCAL_PX_MAX ? VW_LOCAL_PX_MAX : px;
}

vw_rect vw_image_rect(const vw_view *v, float iw, float ih, float sw, float sh) {
    float s = vw_fit_scale(iw, ih, sw, sh) * zoom_of(v);
    float w = iw > 0 ? iw * s : 0, h = ih > 0 ? ih * s : 0;
    vw_rect r = { (sw - w) * 0.5f + v->px, (sh - h) * 0.5f + v->py, w, h };
    return r;
}

static float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

void vw_clamp(vw_view *v, float iw, float ih, float sw, float sh) {
    v->zoom = clampf(zoom_of(v), VW_ZOOM_MIN, VW_ZOOM_MAX);
    float s = vw_fit_scale(iw, ih, sw, sh) * v->zoom;
    float ox = iw > 0 && iw * s > sw ? (iw * s - sw) * 0.5f : 0;   /* 超出舞台的一半：平移不能超过它 */
    float oy = ih > 0 && ih * s > sh ? (ih * s - sh) * 0.5f : 0;
    v->px = clampf(v->px, -ox, ox);
    v->py = clampf(v->py, -oy, oy);
}

void vw_zoom_at(vw_view *v, float z, float ax, float ay, float iw, float ih, float sw, float sh) {
    float z0 = zoom_of(v);
    float z1 = clampf(z, VW_ZOOM_MIN, VW_ZOOM_MAX);
    /* 锚点相对舞台中心：a - p 是锚点到图片中心的距离，按 z1 / z0 缩放后保持锚点下的内容不动 */
    float cx = ax - sw * 0.5f, cy = ay - sh * 0.5f;
    float k = z1 / z0;
    v->px = cx - (cx - v->px) * k;
    v->py = cy - (cy - v->py) * k;
    v->zoom = z1;
    vw_clamp(v, iw, ih, sw, sh);
}

bool vw_step(vw_view *v, int dir, float iw, float ih, float sw, float sh) {
    float z0 = zoom_of(v);
    /* 落在步长格上：从 1.1 放大到 1.25、缩小到 1.0（不是 1.35 / 0.85） */
    float g = z0 / VW_ZOOM_STEP;
    float z = dir > 0 ? (floorf(g + 1e-4f) + 1) * VW_ZOOM_STEP : (ceilf(g - 1e-4f) - 1) * VW_ZOOM_STEP;
    vw_zoom_at(v, z, sw * 0.5f, sh * 0.5f, iw, ih, sw, sh);
    return fabsf(v->zoom - z0) > 1e-4f;
}

void vw_wheel(vw_view *v, float lines, float ax, float ay, float iw, float ih, float sw, float sh) {
    if (lines == 0) return;
    vw_zoom_at(v, zoom_of(v) * powf(VW_WHEEL_FACTOR, lines), ax, ay, iw, ih, sw, sh);
}

void vw_double(vw_view *v, float ax, float ay, float iw, float ih, float sw, float sh) {
    if (zoom_of(v) > 1.01f) vw_reset(v);
    else vw_zoom_at(v, VW_DOUBLE_ZOOM, ax, ay, iw, ih, sw, sh);
}

void vw_pan(vw_view *v, float dx, float dy, float iw, float ih, float sw, float sh) {
    v->px += dx;
    v->py += dy;
    vw_clamp(v, iw, ih, sw, sh);
}

void vw_reset(vw_view *v) {
    v->zoom = 1.0f;
    v->px = v->py = 0;
}

int vw_percent(const vw_view *v) { return (int)lroundf(zoom_of(v) * 100.0f); }

int vw_nav(int cur, int n, int dir) {
    int k = cur + dir;
    return k >= 0 && k < n ? k : cur;
}

void vw_meta_size(int aw, int ah, int tw, int th, int *ow, int *oh) {
    bool swap = tw > 0 && th > 0 && tw != th && aw != ah && (tw > th) != (aw > ah);
    *ow = swap ? ah : aw;
    *oh = swap ? aw : ah;
}
