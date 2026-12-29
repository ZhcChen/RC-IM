/* 基础控件（022 T090），见 controls.h。
 * 写法：每个控件是一块 cui_canvas；绘制数据用帧内存分配、在 cui_canvas 返回后填入本帧的悬停 / 按下 / 焦点，
 * 所以绘制看到的是本帧（遮挡感知）的交互状态，而不是上一帧的静态缓存。 */
#include "controls.h"
#include "comp_logic.h"
#include "geom.h"
#include "icon.h"
#include "overlay.h"
#include "text.h"
#include "ui_style.h"
#include "theme/typography.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

int cui__text_field(cui_ctx *ui, cui_id id, char *buf, size_t cap, const cui_input_opts *o, bool multiline, int style,
                    const char *search_icon);

#define TRANSPARENT CUI_RGBA(0x00000000)

typedef struct {
    bool hovered, pressed, focus, disabled;
} ctl_io;

static void focus_ring(cui_ctx *ui, cui_rect r, float radius) {
    /* 画布绘制被裁在自身矩形内：焦点环画在内侧 */
    cui_draw_rect_border(ui, r, CUI_CORNERS(radius), TRANSPARENT, cui_alpha(P.accent, 0.6f), 2);
}

/* 建一块画布：data 在帧内存里（size 字节，首成员必须是 ctl_io），调用后填入本帧交互 */
static cui_canvas_result ctl_canvas(cui_ctx *ui, const char *id, cui_size w, cui_size h, cui_paint_fn paint, void *data, bool disabled,
                                    bool component_input) {
    cui_id cid = cui_make_id(ui, id);
    cui_push_disabled(ui, disabled);
    cui_canvas_result res = cui_canvas_ex(ui, id, w, h, paint, data, 0,
                                          &(cui_canvas_opts){ .focusable = !disabled, .component_input = component_input && !disabled });
    cui_pop_disabled(ui);
    ctl_io *io = data;
    io->hovered = res.hovered && !disabled;
    io->pressed = res.pressed && !disabled;
    io->focus = !disabled && cui_focus_visible(ui, cid);
    io->disabled = disabled;
    if (res.hovered && !disabled) cui_set_cursor(ui, CUI_CURSOR_HAND);
    return res;
}
#define FRAME_NEW(ui, T) ((T *)cui_frame_alloc((ui), sizeof(T)))

/* 组件焦点下的按键（回车 / 空格由 CUI 转成 clicked；component_input 画布自己处理） */
static bool has_focus(cui_ctx *ui, const char *id) { return cui_focused_id(ui) == cui_make_id(ui, id); }

/* ---------------- 按钮 ---------------- */

typedef struct {
    ctl_io io;
    const char *label, *icon;
    ui_btn_kind kind;
} btn_data;

static void paint_btn(cui_ctx *ui, cui_rect r, void *user) {
    btn_data *d = user;
    bool big = d->kind == UI_BTN_PRIMARY || d->kind == UI_BTN_SOFT;
    float radius = big ? V4_R_MD : V4_R_SM;
    cui_color bg = TRANSPARENT, fg = P.accent;
    switch (d->kind) {
    case UI_BTN_PRIMARY:
        bg = d->io.hovered ? ui_c(ui_ac()->accent_strong) : P.accent;
        fg = CUI_RGB(0xffffff);
        break;
    case UI_BTN_SOFT:
        bg = d->io.hovered ? cui_alpha(P.accent, 0.20f) : P.accent_soft;
        break;
    case UI_BTN_TEXT:
        if (d->io.hovered) bg = P.accent_soft;
        break;
    case UI_BTN_ACCENT:
        bg = d->io.hovered ? ui_c(ui_ac()->accent_strong) : P.accent;
        fg = CUI_RGB(0xffffff);
        break;
    case UI_BTN_DANGER:
        fg = P.danger;
        if (d->io.hovered) bg = cui_alpha(P.danger, 0.10f);
        break;
    }
    if (d->io.pressed && bg.a) bg = cui_mix(bg, CUI_RGB(0x000000), 0.08f);
    if (d->io.disabled) { bg = cui_alpha(bg, 0.5f); fg = cui_alpha(fg, 0.5f); }
    if (bg.a) cui_draw_rect(ui, r, CUI_CORNERS(radius), bg);
    if (d->io.focus) focus_ring(ui, r, radius);
    float tw = d->label ? text_w(ui, F_SEMI, 15, d->label, -1) : 0;
    float cw = tw + (d->icon ? V4_ICON_SM + (tw > 0 ? 8 : 0) : 0);
    float x = r.x + (r.w - cw) * 0.5f;
    if (d->icon) {
        icon_at(ui, d->icon, x, r.y + (r.h - V4_ICON_SM) * 0.5f, V4_ICON_SM, fg);
        x += V4_ICON_SM + (tw > 0 ? 8 : 0);
    }
    if (d->label) draw_line_ell(ui, F_SEMI, 15, x, r.y, r.h, fg, d->label, r.x + r.w - x);
}

bool ui_button(cui_ctx *ui, const char *id, const char *label, const char *icon, ui_btn_kind kind, cui_size width, bool disabled) {
    bool big = kind == UI_BTN_PRIMARY || kind == UI_BTN_SOFT;
    float h = big ? 44 : 36, pad = big ? 20 : 16;
    if (width.kind == CUI_SIZE_FIT) {
        float tw = label ? text_w(ui, F_SEMI, 15, label, -1) : 0;
        width = CUI_PX(ceilf(tw + 2 * pad + (icon ? V4_ICON_SM + (tw > 0 ? 8 : 0) : 0)));
    }
    btn_data *d = FRAME_NEW(ui, btn_data);
    d->label = label ? cui_frame_strdup(ui, label) : NULL;
    d->icon = icon;
    d->kind = kind;
    cui_canvas_result res = ctl_canvas(ui, id, width, CUI_PX(h), paint_btn, d, disabled, false);
    return res.clicked && !disabled;
}

typedef struct {
    ctl_io io;
    const char *icon;
} ibtn_data;

static void paint_ibtn(cui_ctx *ui, cui_rect r, void *user) {
    ibtn_data *d = user;
    if (d->io.hovered) cui_draw_circle(ui, V2(r.x + r.w / 2, r.y + r.h / 2), r.w / 2, P.bg_hover);
    if (d->io.focus) focus_ring(ui, r, r.w / 2);
    icon_c(ui, d->icon, r, V4_ICON_MD, d->io.disabled ? P.text3 : P.icon);
}

bool ui_icon_button(cui_ctx *ui, const char *id, const char *icon, const char *tooltip, bool disabled) {
    ibtn_data *d = FRAME_NEW(ui, ibtn_data);
    d->icon = icon;
    cui_canvas_result res = ctl_canvas(ui, id, CUI_PX(40), CUI_PX(40), paint_ibtn, d, disabled, false);
    if (tooltip && res.hovered && res.rect.w > 0) overlay_tooltip(cui_make_id(ui, id), res.rect, tooltip);
    return res.clicked && !disabled;
}

/* ---------------- 开关 ---------------- */

typedef struct {
    ctl_io io;
    float t;   /* 0 关 → 1 开（动画） */
} switch_data;

static void paint_switch_at(cui_ctx *ui, float x, float y, float t, bool disabled, bool focus) {
    cui_rect r = RECT(x, y, 36, 20);
    cui_color bg = cui_mix(P.badge_muted, P.accent, t);
    if (disabled) bg = cui_alpha(bg, 0.5f);
    cui_draw_rect(ui, r, CUI_CORNERS(10), bg);
    if (focus) focus_ring(ui, r, 10);
    cui_draw_circle(ui, V2(x + 3 + 7 + 16 * t, y + 10), 7, CUI_RGB(0xffffff));
}

static void paint_switch(cui_ctx *ui, cui_rect r, void *user) {
    switch_data *d = user;
    paint_switch_at(ui, r.x, r.y + (r.h - 20) * 0.5f, d->t, d->io.disabled, d->io.focus);
}

bool ui_switch(cui_ctx *ui, const char *id, bool *on, bool disabled) {
    switch_data *d = FRAME_NEW(ui, switch_data);
    cui_canvas_result res = ctl_canvas(ui, id, CUI_PX(36), CUI_PX(20), paint_switch, d, disabled, false);
    bool changed = false;
    if (res.clicked && !disabled) { *on = !*on; changed = true; }
    d->t = cui_animate(ui, cui_make_id(ui, id) ^ 0x7067u, *on ? 1.0f : 0.0f);
    return changed;
}

typedef struct {
    ctl_io io;
    const char *label;
    float t;
} switch_row_data;

static void paint_switch_row(cui_ctx *ui, cui_rect r, void *user) {
    switch_row_data *d = user;
    if (d->io.hovered) cui_draw_rect(ui, r, CUI_CORNERS(V4_R_SM), P.bg_hover);
    if (d->io.focus) focus_ring(ui, r, V4_R_SM);
    draw_line_ell(ui, F_REG, 15, r.x + 12, r.y, r.h, d->io.disabled ? P.text3 : P.text, d->label, r.w - 12 - 36 - 24);
    paint_switch_at(ui, r.x + r.w - 12 - 36, r.y + (r.h - 20) * 0.5f, d->t, d->io.disabled, false);
}

bool ui_switch_row(cui_ctx *ui, const char *id, const char *label, bool *on, bool disabled) {
    switch_row_data *d = FRAME_NEW(ui, switch_row_data);
    d->label = cui_frame_strdup(ui, label ? label : "");
    cui_canvas_result res = ctl_canvas(ui, id, CUI_FILL, CUI_PX(44), paint_switch_row, d, disabled, false);
    bool changed = false;
    if (res.clicked && !disabled) { *on = !*on; changed = true; }
    d->t = cui_animate(ui, cui_make_id(ui, id) ^ 0x7067u, *on ? 1.0f : 0.0f);
    return changed;
}

/* ---------------- 分段 ---------------- */

typedef struct {
    ctl_io io;
    const char **items;
    const bool *disabled;
    int n, index, hover;
    float pos;   /* 选中块位置（动画，单位：项） */
} seg_data;

static cui_rect seg_item_rect(cui_rect r, int n, float i) {
    float w = (r.w - 6 - 4 * (n - 1)) / (float)n;
    return RECT(r.x + 3 + i * (w + 4), r.y + 3, w, r.h - 6);
}

static void paint_seg(cui_ctx *ui, cui_rect r, void *user) {
    seg_data *d = user;
    cui_draw_rect(ui, r, CUI_CORNERS(r.h / 2), P.bg2);
    if (d->io.focus) focus_ring(ui, r, r.h / 2);
    if (d->n <= 0) return;
    cui_rect on = seg_item_rect(r, d->n, d->pos);
    const v4_shadow *s = &ui_tk()->bubble_shadow;
    cui_draw_shadow(ui, on, CUI_CORNERS(on.h / 2), s->blur, s->spread, V2(s->x, s->y), CUI_RGBA(s->color));
    cui_draw_rect(ui, on, CUI_CORNERS(on.h / 2), P.bg);
    for (int i = 0; i < d->n; i++) {
        cui_rect b = seg_item_rect(r, d->n, (float)i);
        bool dis = d->io.disabled || (d->disabled && d->disabled[i]);
        if (i == d->hover && i != d->index && !dis) cui_draw_rect(ui, b, CUI_CORNERS(b.h / 2), P.bg_hover);
        cui_color c = dis ? P.text3 : i == d->index ? P.accent : P.text2;
        float tw = text_w(ui, F_MED, 13, d->items[i], -1);
        float x = b.x + MAX(8.0f, (b.w - tw) * 0.5f);
        draw_line_ell(ui, F_MED, 13, x, b.y, b.h, c, d->items[i], b.x + b.w - 8 - x);
    }
}

bool ui_segmented(cui_ctx *ui, const char *id, const char *const *items, int n, int *index, const bool *disabled, cui_size width) {
    seg_data *d = FRAME_NEW(ui, seg_data);
    d->items = cui_frame_alloc(ui, sizeof(char *) * (size_t)(n > 0 ? n : 1));
    for (int i = 0; i < n; i++) d->items[i] = cui_frame_strdup(ui, items[i] ? items[i] : "");
    if (disabled) {
        bool *dd = cui_frame_alloc(ui, sizeof(bool) * (size_t)(n > 0 ? n : 1));
        memcpy(dd, disabled, sizeof(bool) * (size_t)n);
        d->disabled = dd;
    }
    d->n = n;
    cui_canvas_result res = ctl_canvas(ui, id, width.kind == CUI_SIZE_FIT ? CUI_FILL : width, CUI_PX(38), paint_seg, d, false, true);
    int old = *index;
    d->hover = -1;
    if (res.hovered && res.rect.w > 0 && n > 0) {
        for (int i = 0; i < n; i++) {
            cui_rect b = seg_item_rect(RECT(0, 0, res.rect.w, res.rect.h), n, (float)i);
            if (in_rect(res.mouse, b)) d->hover = i;
        }
    }
    if (res.clicked && d->hover >= 0 && !(disabled && disabled[d->hover])) *index = d->hover;
    if (has_focus(ui, id)) {
        d->io.focus = true;
        if (cui_key_pressed(ui, CUI_KEY_LEFT)) *index = comp_index_step(disabled, n, *index, -1, false);
        if (cui_key_pressed(ui, CUI_KEY_RIGHT)) *index = comp_index_step(disabled, n, *index, 1, false);
        if (cui_key_pressed(ui, CUI_KEY_HOME)) *index = comp_index_step(disabled, n, -1, 1, false);
        if (cui_key_pressed(ui, CUI_KEY_END)) *index = comp_index_step(disabled, n, n, -1, false);
        if (*index < 0 || *index >= n) *index = old;
    }
    d->index = *index;
    d->pos = cui_animate(ui, cui_make_id(ui, id) ^ 0x5E6u, (float)*index);
    return *index != old;
}

/* ---------------- 复选 / 单选 ---------------- */

void ui_paint_round_check(cui_ctx *ui, float x, float y, bool on, bool disabled) {
    cui_rect r = RECT(x, y, 22, 22);
    if (on) {
        cui_draw_rect(ui, r, CUI_CORNERS(11), disabled ? P.badge_muted : P.accent);
        icon_c(ui, "check", r, 14, CUI_RGB(0xffffff));
    } else cui_draw_rect_border(ui, r, CUI_CORNERS(11), TRANSPARENT, P.badge_muted, 2);
}

typedef struct {
    ctl_io io;
    const char *label;
    bool on, radio;
} check_data;

static void paint_check_row(cui_ctx *ui, cui_rect r, void *user) {
    check_data *d = user;
    if (d->io.hovered) cui_draw_rect(ui, r, CUI_CORNERS(V4_R_SM), P.bg_hover);
    if (d->io.focus) focus_ring(ui, r, V4_R_SM);
    float x = r.x + 8, y = r.y + (r.h - 22) * 0.5f;
    if (d->radio) {
        cui_color ring = d->io.disabled ? P.badge_muted : d->on ? P.accent : P.badge_muted;
        cui_draw_rect_border(ui, RECT(x, y, 22, 22), CUI_CORNERS(11), TRANSPARENT, ring, 2);
        if (d->on) cui_draw_circle(ui, V2(x + 11, y + 11), 5, d->io.disabled ? P.badge_muted : P.accent);
    } else ui_paint_round_check(ui, x, y, d->on, d->io.disabled);
    draw_line_ell(ui, F_REG, 15, x + 22 + 12, r.y, r.h, d->io.disabled ? P.text3 : P.text, d->label, r.x + r.w - (x + 34) - 8);
}

bool ui_checkbox(cui_ctx *ui, const char *id, const char *label, bool *on, bool disabled) {
    check_data *d = FRAME_NEW(ui, check_data);
    d->label = cui_frame_strdup(ui, label ? label : "");
    cui_canvas_result res = ctl_canvas(ui, id, CUI_FILL, CUI_PX(38), paint_check_row, d, disabled, false);
    bool changed = false;
    if (res.clicked && !disabled) { *on = !*on; changed = true; }
    d->on = *on;
    return changed;
}

bool ui_radio_group(cui_ctx *ui, const char *id, const char *const *items, int n, int *index, const bool *disabled) {
    int old = *index;
    check_data *rows[64];
    if (n > 64) n = 64;
    cui_push_id(ui, id);
    cui_column(ui, .width = CUI_FILL, .gap = 0) {
        for (int i = 0; i < n; i++) {
            char rid[16];
            snprintf(rid, sizeof rid, "r%d", i);
            bool dis = disabled && disabled[i];
            check_data *d = FRAME_NEW(ui, check_data);
            d->label = cui_frame_strdup(ui, items[i] ? items[i] : "");
            d->radio = true;
            rows[i] = d;
            cui_canvas_result res = ctl_canvas(ui, rid, CUI_FILL, CUI_PX(38), paint_check_row, d, dis, true);
            if (res.clicked && !dis) *index = i;
            if (has_focus(ui, rid)) {
                d->io.focus = true;
                int to = *index;
                if (cui_key_pressed(ui, CUI_KEY_DOWN)) to = comp_index_step(disabled, n, *index < 0 ? i - 1 : *index, 1, false);
                if (cui_key_pressed(ui, CUI_KEY_UP)) to = comp_index_step(disabled, n, *index < 0 ? i + 1 : *index, -1, false);
                if ((cui_key_pressed(ui, CUI_KEY_SPACE) || cui_key_pressed(ui, CUI_KEY_ENTER)) && !dis) to = i;
                if (to != *index && to >= 0 && to < n) {
                    *index = to;
                    char tid[16];
                    snprintf(tid, sizeof tid, "r%d", to);
                    cui_request_component_focus(ui, cui_make_id(ui, tid));   /* 焦点跟随选择 */
                }
            }
        }
    }
    cui_pop_id(ui);
    for (int i = 0; i < n; i++) rows[i]->on = i == *index;
    return *index != old;
}

/* ---------------- 输入框 ---------------- */

typedef struct {
    ctl_io io;
    bool focused, error, disabled;
} field_data;

static void paint_field(cui_ctx *ui, cui_rect r, void *user) {
    field_data *d = user;
    cui_color border = d->error ? P.danger : d->focused ? P.accent : P.sep;
    cui_draw_rect_border(ui, r, CUI_CORNERS(V4_R_SM), d->disabled ? P.bg2 : P.bg, border, 1.5f);
}

int ui_input(cui_ctx *ui, const char *id, char *buf, size_t cap, const ui_input_opts *o) {
    ui_input_opts def;
    memset(&def, 0, sizeof def);
    if (!o) o = &def;
    int flags = 0;
    cui_push_id(ui, id);
    cui_id fid = cui_make_id(ui, "field");
    bool err = o->error && *o->error;
    cui_column(ui, .width = o->width.kind == CUI_SIZE_FIT ? CUI_FILL : o->width, .gap = 6) {
        if (o->label && *o->label)
            cui_text_ex(ui, o->label, &(cui_text_opts){ .font = F_SEMI, .size = 13, .color = P.accent, .nowrap = true, .line_height = 1.3f });
        cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(40)) {
            field_data *d = FRAME_NEW(ui, field_data);
            d->focused = cui_focused_id(ui) == fid;
            d->error = err;
            d->disabled = o->disabled;
            cui_canvas(ui, "bg", CUI_FILL, CUI_FILL, paint_field, d, 0);
            cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = 12, .pad_right = 8, .align = CUI_ALIGN_CENTER) {
                flags = cui__text_field(ui, fid, buf, cap,
                                        &(cui_input_opts){ .placeholder = o->placeholder, .password = o->password, .disabled = o->disabled, .autofocus = o->autofocus,
                                                           .width = CUI_FILL },
                                        false, 1, NULL);
            }
        }
        if (err) cui_text_ex(ui, o->error, &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.danger, .line_height = 1.4f });
    }
    cui_pop_id(ui);
    return flags;
}

/* ---------------- 滚动条与虚拟列表 ---------------- */

#define SB_W 6.0f
#define SB_PAD 2.0f
#define SB_MIN 24.0f
#define SB_ZONE 12.0f
#define WHEEL_PX 40.0f

void ui_scrollbar_paint(cui_ctx *ui, cui_rect view, float content_h, float scroll, float alpha) {
    if (alpha <= 0.01f) return;
    vscrollbar s = vscrollbar_metrics(view.h, content_h, scroll, SB_PAD, SB_MIN);
    if (!s.visible) return;
    cui_color c = cui_alpha(P.text3, 0.5f * alpha);
    cui_draw_rect(ui, RECT(view.x + view.w - SB_W - 2, view.y + s.y, SB_W, s.h), CUI_CORNERS(SB_W / 2), c);
}

typedef struct {
    ctl_io io;
    const vlist *v;
    ui_vlist_state *st;
    ui_vlist_paint_fn paint;
    void *user;
    float overscan, alpha;
    int hover;
    cui_id wid;
} vl_data;

static void paint_vlist(cui_ctx *ui, cui_rect r, void *user) {
    vl_data *d = user;
    cui_wheel_region(ui, d->wid, r);
    d->st->scroll = vlist_clamp_scroll(d->v, d->st->scroll, r.h);
    int first, last;
    vlist_visible(d->v, d->st->scroll, r.h, d->overscan, &first, &last);
    d->st->first = first;
    d->st->last = last;
    cui_push_clip(ui, r);
    for (int i = first; i <= last; i++) {
        float top = r.y + vlist_row_top(d->v, i) - d->st->scroll;
        d->paint(ui, i, RECT(r.x, top, r.w, vlist_row_height(d->v, i)), i == d->hover, d->user);
    }
    cui_pop_clip(ui);
    ui_scrollbar_paint(ui, r, vlist_total(d->v), d->st->scroll, d->alpha);
}

int ui_vlist(cui_ctx *ui, const char *id, const vlist *v, ui_vlist_state *st, cui_size width, cui_size height, ui_vlist_paint_fn paint,
             void *user, float overscan) {
    double now = cui_time(ui);
    cui_id wid = cui_make_id(ui, id) ^ 0x7E1Cu;
    cui_rect pr = cui_get_rect(ui, cui_make_id(ui, id));
    float view_h = pr.h;
    float total = vlist_total(v);
    cui_vec2 wheel;
    if (cui_wheel_take(ui, wid, &wheel) && wheel.y != 0) {
        st->scroll = vlist_clamp_scroll(v, st->scroll - wheel.y * WHEEL_PX, view_h);
        st->scrolled_at = now;
    }
    vl_data *d = FRAME_NEW(ui, vl_data);
    d->v = v;
    d->st = st;
    d->paint = paint;
    d->user = user;
    d->overscan = overscan;
    d->wid = wid;
    d->hover = -1;
    cui_id cid = cui_make_id(ui, id);
    cui_canvas_result res = cui_canvas_ex(ui, id, width, height, paint_vlist, d, 0, NULL);
    (void)cid;
    cui_vec2 m = res.mouse;
    vscrollbar sb = vscrollbar_metrics(view_h, total, st->scroll, SB_PAD, SB_MIN);
    bool in_zone = res.hovered && sb.visible && m.x >= res.rect.w - SB_ZONE;
    if (cui_mouse_clicked(ui, CUI_MOUSE_LEFT) && in_zone) {
        if (m.y >= sb.y && m.y < sb.y + sb.h) {
            st->dragging = true;
            st->drag_y0 = m.y;
            st->drag_s0 = st->scroll;
        } else {   /* 点轨道：翻一页 */
            st->scroll = vlist_clamp_scroll(v, st->scroll + (m.y < sb.y ? -view_h : view_h) * 0.9f, view_h);
            st->scrolled_at = now;
        }
    }
    if (st->dragging) {
        if (cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
            st->scroll = vscrollbar_drag(view_h, total, st->drag_s0, m.y - st->drag_y0, SB_PAD, SB_MIN);
            st->scrolled_at = now;
        } else st->dragging = false;
    }
    int clicked = -1;
    if (res.hovered && !in_zone && !st->dragging) d->hover = vlist_hit(v, st->scroll + m.y);
    if (res.clicked && !in_zone && !st->dragging) clicked = vlist_hit(v, st->scroll + m.y);
    float since = (float)(now - st->scrolled_at);
    d->alpha = res.hovered || st->dragging ? 1.0f : since < 1.0f ? 1.0f : since < 1.3f ? (1.3f - since) / 0.3f : 0.0f;
    if (since < 1.3f) cui_request_wakeup(ui, 0.05f);
    return clicked;
}

void ui_vlist_reveal(cui_ctx *ui, const char *id, const vlist *v, ui_vlist_state *st, int i) {
    cui_rect pr = cui_get_rect(ui, cui_make_id(ui, id));
    st->scroll = vlist_reveal(v, i, st->scroll, pr.h);
}

/* ---------------- 加载态与空态 ---------------- */

typedef struct { double t; } spin_data;
static void paint_spinner(cui_ctx *ui, cui_rect r, void *user) {
    spin_data *d = user;
    float rad = r.w * 0.5f - 2;
    cui_vec2 c = V2(r.x + r.w / 2, r.y + r.h / 2);
    cui_draw_arc(ui, c, rad, 0, 6.2831853f, 2.5f, cui_alpha(P.accent, 0.18f));
    float a0 = (float)fmod(d->t * 5.0, 6.2831853);
    cui_draw_arc(ui, c, rad, a0, a0 + 1.9f, 2.5f, P.accent);
}

void ui_loading(cui_ctx *ui, const char *id, const char *text, float size) {
    cui_push_id(ui, id);
    cui_column(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 10, .pad_y = 16) {
        spin_data sd = { cui_time(ui) };
        cui_canvas(ui, "spin", CUI_PX(size), CUI_PX(size), paint_spinner, &sd, sizeof sd);
        if (text && *text) cui_text_ex(ui, text, &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2, .align = CUI_TEXT_CENTER, .line_height = 1.4f });
    }
    cui_pop_id(ui);
    cui_request_wakeup(ui, 1.0f / 30);
}

typedef struct { const char *icon; } empty_icon_data;
static void paint_empty_icon(cui_ctx *ui, cui_rect r, void *user) {
    empty_icon_data *d = user;
    cui_draw_circle(ui, V2(r.x + 32, r.y + 32), 32, P.accent_soft);
    icon_c(ui, d->icon, r, 32, P.accent);
}

void ui_empty(cui_ctx *ui, const char *id, const char *icon, const char *title, const char *desc) {
    cui_push_id(ui, id);
    cui_column(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6, .pad_y = 56, .pad_x = 28) {
        if (icon) {
            empty_icon_data e = { icon };
            cui_canvas(ui, "ic", CUI_PX(64), CUI_PX(64), paint_empty_icon, &e, sizeof e);
            cui_gap(ui, 8);
        }
        if (title && *title)
            cui_text_ex(ui, title, &(cui_text_opts){ .font = F_SEMI, .size = 15, .color = P.text, .align = CUI_TEXT_CENTER, .line_height = 1.5f });
        if (desc && *desc)
            cui_text_ex(ui, desc, &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2, .align = CUI_TEXT_CENTER, .line_height = 1.5f });
    }
    cui_pop_id(ui);
}
