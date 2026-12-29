/* 浮层宿主的纯逻辑（022 T090），见 overlay_logic.h。 */
#include "overlay_logic.h"

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float maxf(float a, float b) { return a > b ? a : b; }
static float minf(float a, float b) { return a < b ? a : b; }

ov_place ov_place_at_point(float px, float py, float w, float h, float vw, float vh, float margin, bool prefer_leading) {
    ov_place p = { { 0, 0, 0, 0 }, false, false, false };
    float height = minf(h, maxf(0, vh - margin * 2));
    float width = minf(w, maxf(0, vw - margin * 2));
    bool flip_x = prefer_leading;
    float x = prefer_leading ? px - width : px;
    if (!prefer_leading && x + width > vw - margin && px - width >= margin) {
        x = px - width;
        flip_x = true;
    } else if (prefer_leading && x < margin && px + width <= vw - margin) {
        x = px;
        flip_x = false;
    }
    x = clampf(x, margin, maxf(margin, vw - width - margin));
    bool flip_y = false;
    float y = py;
    if (y + height > vh - margin) {
        flip_y = true;
        y = py - height >= margin ? py - height : vh - margin - height;   /* 上下都放不下：贴底 */
    }
    y = maxf(margin, minf(y, vh - margin - height));   /* 锚点在窗口下方之外（键盘 / 程序触发）时也不越过底边 */
    p.r = (ov_rect){ x, y, width, height };
    p.flip_x = flip_x;
    p.flip_y = flip_y;
    p.clipped = height < h;
    return p;
}

ov_place ov_place_around(ov_rect a, float w, float h, float vw, float vh, float gap, float margin, bool above, ov_align align) {
    ov_place p = { { 0, 0, 0, 0 }, false, false, false };
    float height = minf(h, maxf(0, vh - margin * 2));
    float width = minf(w, maxf(0, vw - margin * 2));
    float x = align == OV_ALIGN_END ? a.x + a.w - width : align == OV_ALIGN_CENTER ? a.x + (a.w - width) * 0.5f : a.x;
    x = clampf(x, margin, maxf(margin, vw - width - margin));
    float above_y = a.y - gap - height;
    float below_y = a.y + a.h + gap;
    bool fits_above = above_y >= margin;
    bool fits_below = below_y + height <= vh - margin;
    float y;
    bool flip_y;
    if (above) {
        if (fits_above || !fits_below) { y = above_y; flip_y = true; }
        else { y = below_y; flip_y = false; }
    } else {
        if (fits_below || !fits_above) { y = below_y; flip_y = false; }
        else { y = above_y; flip_y = true; }
    }
    y = clampf(y, margin, maxf(margin, vh - height - margin));
    p.r = (ov_rect){ x, y, width, height };
    p.flip_x = align == OV_ALIGN_END;
    p.flip_y = flip_y;
    p.clipped = height < h;
    return p;
}

int ov_menu_move(const unsigned *flags, int n, int cur, int delta) {
    int pos = -1, count = 0;
    for (int i = 0; i < n; i++) {
        if (!ov_item_selectable(flags[i])) continue;
        if (i == cur) pos = count;
        count++;
    }
    if (count == 0) return -1;
    int target;
    if (pos < 0) target = delta >= 0 ? 0 : count - 1;
    else target = ((pos + delta) % count + count) % count;
    for (int i = 0, k = 0; i < n; i++) {
        if (!ov_item_selectable(flags[i])) continue;
        if (k++ == target) return i;
    }
    return -1;
}

int ov_menu_first(const unsigned *flags, int n) { return ov_menu_move(flags, n, -1, 1); }
int ov_menu_last(const unsigned *flags, int n) { return ov_menu_move(flags, n, -1, -1); }

int ov_menu_shortcut_target(const unsigned *flags, const ov_shortcut *sc, int n, int key, int mods) {
    if (key <= 0) return -1;
    for (int i = 0; i < n; i++) {
        if (!ov_item_selectable(flags[i]) || sc[i].key <= 0) continue;
        if (sc[i].key == key && sc[i].mods == mods) return i;
    }
    return -1;
}

bool ov_should_close(ov_kind kind, bool persistent, ov_events ev) {
    switch (kind) {
    case OV_KIND_MENU: return ev.esc || ev.press_outside || ev.focus_lost || ev.scroll || ev.resized;
    case OV_KIND_DIALOG: return !persistent && (ev.esc || ev.press_outside);
    case OV_KIND_TOOLTIP: return ev.esc || ev.press_outside || ev.focus_lost || ev.scroll || ev.key_other;
    }
    return false;
}

bool ov_tip_update(ov_tip_timer *t, unsigned key, double now) {
    if (key == 0) {
        if (t->shown) { t->last_shown = now; t->ever_shown = true; }
        t->key = 0;
        t->shown = false;
        return false;
    }
    if (key != t->key) {
        bool warm = t->shown || (t->ever_shown && now - t->last_shown <= OV_TIP_WARM);
        t->key = key;
        t->since = now;
        t->shown = warm;
    } else if (!t->shown && now - t->since >= OV_TIP_DELAY) {
        t->shown = true;
    }
    if (t->shown) { t->last_shown = now; t->ever_shown = true; }
    return t->shown;
}

bool ov_sig_equal(const ov_sig *p, const ov_sig *q) {
    return p->kind == q->kind && p->a == q->a && p->b == q->b && p->c == q->c && p->x == q->x && p->y == q->y && p->z == q->z && p->u == q->u && p->v == q->v &&
           p->flags == q->flags;
}

bool ov_redraw_gate(bool busy, bool changed, int *settle) {
    int left = settle ? *settle : 0;
    if (changed) left = OV_SETTLE_FRAMES;
    bool need = busy || changed || left > 0;
    if (!changed && left > 0) left--;
    if (settle) *settle = left;
    return need;
}
