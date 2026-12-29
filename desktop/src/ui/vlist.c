/* 可变行高虚拟列表与细覆盖滚动条的纯计算（022 T090），见 vlist.h。 */
#include "vlist.h"

#include <stdlib.h>

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

void vlist_free(vlist *v) {
    free(v->off);
    v->off = NULL;
    v->count = v->cap = 0;
}

bool vlist_set_heights(vlist *v, const float *h, int n) {
    if (n < 0) n = 0;
    if (n + 1 > v->cap) {
        int cap = v->cap ? v->cap : 64;
        while (cap < n + 1) cap *= 2;
        float *p = realloc(v->off, sizeof(float) * (size_t)cap);
        if (!p) { vlist_free(v); return false; }
        v->off = p;
        v->cap = cap;
    }
    v->count = n;
    float y = 0;
    for (int i = 0; i < n; i++) {
        v->off[i] = y;
        y += h[i] > 0 ? h[i] : 0;
        if (i + 1 < n) y += v->gap;
    }
    v->off[n] = y;
    return true;
}

float vlist_total(const vlist *v) { return v->pad_top + (v->count > 0 ? v->off[v->count] : 0) + v->pad_bottom; }

float vlist_row_top(const vlist *v, int i) {
    if (v->count <= 0) return v->pad_top;
    if (i < 0) i = 0;
    if (i >= v->count) i = v->count - 1;
    return v->pad_top + v->off[i];
}

float vlist_row_height(const vlist *v, int i) {
    if (i < 0 || i >= v->count) return 0;
    float next = v->off[i + 1] - (i + 1 < v->count ? v->gap : 0);
    return next - v->off[i];
}

/* 最后一个 off[k] <= y 的 k（0..count-1） */
static int upper_row(const vlist *v, float y) {
    int lo = 0, hi = v->count - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (v->off[mid] <= y) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

int vlist_index_at(const vlist *v, float y) {
    if (v->count <= 0) return -1;
    float cy = y - v->pad_top;
    if (cy < 0) return 0;
    int k = upper_row(v, cy);
    /* 落在第 k 行之后的间距里：算下一行 */
    if (cy >= v->off[k] + vlist_row_height(v, k) && k + 1 < v->count) return k + 1;
    return k;
}

int vlist_hit(const vlist *v, float y) {
    if (v->count <= 0) return -1;
    float cy = y - v->pad_top;
    if (cy < 0 || cy >= v->off[v->count]) return -1;
    int k = upper_row(v, cy);
    return cy < v->off[k] + vlist_row_height(v, k) ? k : -1;
}

void vlist_visible(const vlist *v, float scroll, float view_h, float overscan, int *first, int *last) {
    *first = 0;
    *last = -1;
    if (v->count <= 0 || view_h <= 0) return;
    if (overscan < 0) overscan = 0;
    float top = scroll - overscan, bottom = scroll + view_h + overscan;   /* [top, bottom) */
    float content_end = v->pad_top + v->off[v->count];
    if (bottom <= v->pad_top || top >= content_end) return;
    int a = vlist_index_at(v, top);
    /* 最后一个顶部 < bottom 的行 */
    int b = upper_row(v, bottom - v->pad_top);
    if (v->pad_top + v->off[b] >= bottom && b > 0) b--;
    if (b < a) return;   /* 视口整个落在行间距里 */
    *first = a;
    *last = b;
}

float vlist_max_scroll(const vlist *v, float view_h) {
    float m = vlist_total(v) - view_h;
    return m > 0 ? m : 0;
}

float vlist_clamp_scroll(const vlist *v, float scroll, float view_h) { return clampf(scroll, 0, vlist_max_scroll(v, view_h)); }

float vlist_reveal(const vlist *v, int i, float scroll, float view_h) {
    if (i < 0 || i >= v->count) return vlist_clamp_scroll(v, scroll, view_h);
    float top = vlist_row_top(v, i), h = vlist_row_height(v, i);
    if (h >= view_h || top < scroll) scroll = top;
    else if (top + h > scroll + view_h) scroll = top + h - view_h;
    return vlist_clamp_scroll(v, scroll, view_h);
}

vlist_anchor vlist_anchor_capture(const vlist *v, float scroll) {
    vlist_anchor a = { -1, 0 };
    if (v->count <= 0) return a;
    a.index = vlist_index_at(v, scroll);
    a.delta = scroll - vlist_row_top(v, a.index);
    return a;
}

float vlist_anchor_restore(const vlist *v, vlist_anchor a, int inserted_before, float view_h) {
    if (a.index < 0 || v->count <= 0) return 0;
    int i = a.index + (inserted_before > 0 ? inserted_before : 0);
    if (i >= v->count) i = v->count - 1;
    return vlist_clamp_scroll(v, vlist_row_top(v, i) + a.delta, view_h);
}

vscrollbar vscrollbar_metrics(float view_h, float content_h, float scroll, float track_pad, float min_thumb) {
    vscrollbar s = { false, 0, 0 };
    if (view_h <= 0 || content_h <= view_h + 0.5f) return s;
    float track = view_h - 2 * track_pad;
    if (track <= 0) return s;
    float th = track * view_h / content_h;
    if (th < min_thumb) th = min_thumb;
    if (th > track) th = track;
    float max_scroll = content_h - view_h;
    float t = clampf(scroll, 0, max_scroll) / max_scroll;
    s.visible = true;
    s.h = th;
    s.y = track_pad + (track - th) * t;
    return s;
}

float vscrollbar_drag(float view_h, float content_h, float scroll0, float dy, float track_pad, float min_thumb) {
    vscrollbar s = vscrollbar_metrics(view_h, content_h, scroll0, track_pad, min_thumb);
    float max_scroll = content_h - view_h;
    if (!s.visible || max_scroll <= 0) return 0;
    float room = view_h - 2 * track_pad - s.h;   /* 滑块可移动的距离 */
    if (room <= 0) return clampf(scroll0, 0, max_scroll);
    return clampf(scroll0 + dy * max_scroll / room, 0, max_scroll);
}
