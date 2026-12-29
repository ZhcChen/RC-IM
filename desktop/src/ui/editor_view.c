/* 文本编辑器的 CUI 接入（022 T091），说明见 editor_view.h。 */
#include "editor_view.h"
#include "platform/platform.h"
#include "text.h"
#include "perf.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define ED_PI 3.14159265358979323846f   /* 与 CUI 内部的 CUI_PI 相同：光标闪烁节奏与 CUI 输入框一致 */

/* ======================================================================== */
/* 剪贴板与连击                                                              */
/* ======================================================================== */

static ed_clipboard g_clip_override;
static bool g_clip_has_override;

void ui_clipboard_set(const ed_clipboard *c) {
    g_clip_has_override = c != NULL;
    if (c) g_clip_override = *c;
}
/* 默认：平台层（T093）的系统剪贴板文本接口；平台层暂不认识图片，has_image 留空 */
static char *g_clip_text;   /* 上一次读到的文本，下一次读时释放 */
static void clip_set_plat(void *u, const char *t) { (void)u; plat_clipboard_set_text(t); }
static const char *clip_get_plat(void *u) {
    (void)u;
    plat_free(g_clip_text);
    g_clip_text = plat_clipboard_get_text();
    return g_clip_text ? g_clip_text : "";
}
ed_clipboard ui_clipboard(cui_ctx *ui) {
    (void)ui;
    if (g_clip_has_override) return g_clip_override;
    return (ed_clipboard){ NULL, clip_set_plat, clip_get_plat, NULL };
}

int ui_click_count(double now, cui_vec2 pos, double *last_t, cui_vec2 *last_pos, int *count) {
    float dx = pos.x - last_pos->x, dy = pos.y - last_pos->y;
    if (*count > 0 && now - *last_t < 0.4 && dx * dx + dy * dy < 16) *count = *count >= 3 ? 3 : *count + 1;
    else *count = 1;
    *last_t = now;
    *last_pos = pos;
    return *count;
}

/* ======================================================================== */
/* 输入钩子：编辑器有焦点时按顺序收下编辑键与文字                              */
/* ======================================================================== */

#define MAX_VIEWS 8
static ed_view *g_views[MAX_VIEWS];
static bool g_held[CUI_KEY_COUNT];   /* 物理按住的键，判断重复事件 */

static void view_register(ed_view *v) {
    for (int i = 0; i < MAX_VIEWS; i++) if (g_views[i] == v) return;
    for (int i = 0; i < MAX_VIEWS; i++) if (!g_views[i]) { g_views[i] = v; return; }
}
static void view_unregister(ed_view *v) {
    for (int i = 0; i < MAX_VIEWS; i++) if (g_views[i] == v) g_views[i] = NULL;
}
static ed_view *focused_view(cui_ctx *ui) {
    cui_id f = cui_focused_id(ui);
    if (!f) return NULL;
    for (int i = 0; i < MAX_VIEWS; i++) if (g_views[i] && g_views[i]->id == f) return g_views[i];
    return NULL;
}

static ed_key map_key(cui_key k) {
    switch (k) {
    case CUI_KEY_ENTER: return ED_KEY_ENTER;
    case CUI_KEY_BACKSPACE: return ED_KEY_BACKSPACE;
    case CUI_KEY_DELETE: return ED_KEY_DELETE;
    case CUI_KEY_LEFT: return ED_KEY_LEFT;
    case CUI_KEY_RIGHT: return ED_KEY_RIGHT;
    case CUI_KEY_UP: return ED_KEY_UP;
    case CUI_KEY_DOWN: return ED_KEY_DOWN;
    case CUI_KEY_HOME: return ED_KEY_HOME;
    case CUI_KEY_END: return ED_KEY_END;
    case CUI_KEY_A: return ED_KEY_A;
    case CUI_KEY_C: return ED_KEY_C;
    case CUI_KEY_V: return ED_KEY_V;
    case CUI_KEY_X: return ED_KEY_X;
    case CUI_KEY_Y: return ED_KEY_Y;
    case CUI_KEY_Z: return ED_KEY_Z;
    default: return ED_KEY_NONE;
    }
}

/* 编辑器要的键：编辑与移动键、空格（文字另由文本事件送来，这里只防止它当按钮激活），主修饰键 + 编辑字母 */
static bool wants_key(const ed_view *v, cui_key k, int mods) {
    const editor *ed = &v->ed;
    if (k == CUI_KEY_SPACE) return true;
    if (k == CUI_KEY_TAB) return v->claim_tab && v->on_nav && !(mods & (ED_MOD_SHIFT | ED_MOD_CTRL | ED_MOD_ALT | ED_MOD_SUPER));
    ed_key e = map_key(k);
    if (e == ED_KEY_NONE) return false;
    if (e >= ED_KEY_A) return ed_primary_mod(ed, mods);   /* AltGr 组合不收：字由文本事件送来 */
    return true;
}

/* 入队（文字连同 NUL 复制进 tq）。只在内存不足时失败：调用方不吞这个事件，交回 CUI，不静默丢 */
static bool queue_push(ed_view *v, ed_view_event e, const char *text, int n) {
    if (v->nq >= v->qcap) {
        int nc = v->qcap ? v->qcap * 2 : 32;
        ed_view_event *nq = realloc(v->q, sizeof *nq * (size_t)nc);
        if (!nq) return false;
        v->q = nq;
        v->qcap = nc;
    }
    if (text) {
        int need = v->tq_len + n + 1;
        if (need > v->tq_cap) {
            int nc = v->tq_cap ? v->tq_cap : 1024;
            while (nc < need) nc *= 2;
            char *nt = realloc(v->tq, (size_t)nc);
            if (!nt) return false;
            v->tq = nt;
            v->tq_cap = nc;
        }
        memcpy(v->tq + v->tq_len, text, (size_t)n);
        v->tq[v->tq_len + n] = 0;
        e.text_off = v->tq_len;
        e.text_len = n;
        v->tq_len += n + 1;
    }
    v->q[v->nq++] = e;
    return true;
}

static int g_mods;   /* 上一个按键事件带的修饰键 */

static bool input_hook(cui_ctx *ui, const cui_input_event *ev, void *user) {
    (void)user;
    if (ev->kind == CUI_INPUT_KEY) {
        /* 修饰键松开时清掉“按住”记录：macOS 按住 Cmd 时 AppKit 不给 view 派发其他键的 keyUp（Cmd+Enter 之后
         * Enter 的松开收不到），不清的话下一次普通 Enter 会被当成按住的重复吞掉。只有修饰键变化的事件 key 为 NONE。 */
        if (g_mods & ~ev->mods & (CUI_MOD_CTRL | CUI_MOD_ALT | CUI_MOD_SUPER)) memset(g_held, 0, sizeof g_held);
        g_mods = ev->mods;
    }
    if (ev->kind == CUI_INPUT_KEY && ev->key > 0 && ev->key < CUI_KEY_COUNT && !ev->down) {
        g_held[ev->key] = false;
        return false;
    }
    if (ev->kind == CUI_INPUT_FOCUS && !ev->focused) { memset(g_held, 0, sizeof g_held); g_mods = 0; }
    ed_view *v = focused_view(ui);
    if (!v) {
        if (ev->kind == CUI_INPUT_KEY && ev->key > 0 && ev->key < CUI_KEY_COUNT && ev->down) g_held[ev->key] = true;
        return false;
    }
    if (ev->kind == CUI_INPUT_KEY) {
        if (ev->key <= 0 || ev->key >= CUI_KEY_COUNT) return false;
        bool repeat = g_held[ev->key];
        g_held[ev->key] = true;
        if (!wants_key(v, ev->key, ev->mods)) return false;
        if (ev->key == CUI_KEY_SPACE) return true;
        /* 记下到达这一刻输入法是否在组字（组字文字由平台同步写入，此刻读到的就是按键当时的状态） */
        const char *pre = cui_preedit_text(ui, NULL);
        ed_view_event e = { .key = ev->key, .mods = ev->mods, .repeat = repeat, .composing = pre && pre[0] };
        return queue_push(v, e, NULL, 0);
    }
    if (ev->kind == CUI_INPUT_TEXT && ev->text)
        return queue_push(v, (ed_view_event){ 0 }, ev->text, (int)strlen(ev->text));
    return false;
}

void ed_view_install_hook(cui_ctx *ui) {
    memset(g_held, 0, sizeof g_held);
    g_mods = 0;
    cui_set_input_hook(ui, input_hook, NULL);
}

/* ======================================================================== */
/* 视图                                                                      */
/* ======================================================================== */

bool ed_view_init(ed_view *v, int max_bytes, int max_lines) {
    memset(v, 0, sizeof *v);
    v->max_lines = max_lines < 1 ? 1 : max_lines;
    v->ver = 1;
    return editor_init(&v->ed, max_bytes, true);
}

void ed_view_free(ed_view *v) {
    view_unregister(v);
    editor_free(&v->ed);
    free(v->lines);
    free(v->q);
    free(v->tq);
    memset(v, 0, sizeof *v);
}

void ed_view_touch(ed_view *v) {
    v->ver++;
    v->follow = true;
}

ed_view_style ed_view_default_style(cui_ctx *ui, const char *placeholder) {
    cui_theme *t = cui_theme_get(ui);
    ed_view_style s;
    memset(&s, 0, sizeof s);
    s.font = CUI_FONT_BODY;
    s.size = t->text_body * t->font_scale;
    s.line_h = s.size * (s.size > 18 ? 1.3f : 1.5f);
    s.text = t->colors[CUI_TOKEN_FOREGROUND];
    s.placeholder = t->colors[CUI_TOKEN_TEXT_MUTED];
    bool neutral = cui_get_accent(ui) == CUI_ACCENT_NEUTRAL;
    s.caret = neutral ? t->colors[CUI_TOKEN_FOREGROUND] : t->colors[CUI_TOKEN_ACCENT];
    s.selection = neutral ? cui_alpha(cui_oklch(0.6f, 0.13f, 250, 1), 0.28f) : cui_alpha(t->colors[CUI_TOKEN_ACCENT], 0.26f);
    s.placeholder_text = placeholder;
    return s;
}

typedef struct { cui_ctx *ui; cui_font font; float size; } measure_ctx;
static float measure(void *u, const char *s, int n) {
    measure_ctx *m = u;
    if (n <= 0) return 0;
    return cui_measure_text(m->ui, m->font, m->size, s, n).width;
}

static void relayout(ed_view *v, measure_ctx *m) {
    int need = v->ed.len + 2;
    if (need > v->lines_cap) {
        ed_line *nl = realloc(v->lines, sizeof(ed_line) * (size_t)need);
        if (!nl) return;
        v->lines = nl;
        v->lines_cap = need;
    }
    v->nlines = ed_wrap(v->ed.buf, v->ed.len, v->wrap_w, measure, m, v->lines, v->lines_cap);
    v->layout_ver = v->ver;
}

static ed_layout layout_of(ed_view *v, measure_ctx *m) { return (ed_layout){ v->lines, v->nlines, measure, m }; }

/* 光标所在行保持在可见范围内 */
static void follow_caret(ed_view *v, float lh) {
    int vis = ed_view_lines(v);
    int ln = ed_line_of(v->dlines, v->ndlines, v->disp_caret);
    float y = ln * lh, vh = vis * lh;
    if (y < v->scroll_y) v->scroll_y = y;
    if (y + lh > v->scroll_y + vh) v->scroll_y = y + lh - vh;
    float maxs = v->ndlines * lh - vh;
    if (v->scroll_y > maxs) v->scroll_y = maxs;
    if (v->scroll_y < 0) v->scroll_y = 0;
}

static void update_display(ed_view *v, cui_ctx *ui, measure_ctx *m) {
    if (!editor_composing(&v->ed)) {
        v->disp = v->ed.buf;
        v->disp_len = v->ed.len;
        v->disp_caret = v->ed.caret;
        v->pre0 = v->pre1 = v->ed.caret;
        v->dlines = v->lines;
        v->ndlines = v->nlines;
        return;
    }
    int cap = v->ed.len + (int)sizeof v->ed.preedit + 1;
    char *d = cui_frame_alloc(ui, (size_t)cap);
    ed_line *dl = cui_frame_alloc(ui, sizeof(ed_line) * (size_t)cap);
    if (!d || !dl) { v->disp = v->ed.buf; v->disp_len = v->ed.len; v->dlines = v->lines; v->ndlines = v->nlines; return; }
    v->disp_len = editor_display(&v->ed, d, cap, &v->disp_caret, &v->pre0, &v->pre1);
    v->disp = d;
    v->ndlines = ed_wrap(d, v->disp_len, v->wrap_w, measure, m, dl, cap);
    v->dlines = dl;
}

int ed_view_lines(const ed_view *v) {
    int n = v->ndlines < 1 ? 1 : v->ndlines;
    return n > v->max_lines ? v->max_lines : n;
}

bool ed_view_focused(const ed_view *v, cui_ctx *ui) { return v->id && cui_focused_id(ui) == v->id; }
ed_view *ed_view_focused_view(cui_ctx *ui) { return focused_view(ui); }
void ed_view_focus(ed_view *v, cui_ctx *ui) { if (v->id) cui_request_component_focus(ui, v->id); }

int ed_view_update(ed_view *v, cui_ctx *ui, const ed_view_style *st) {
    measure_ctx m = { ui, st->font, st->size };
    v->ed.clip = ui_clipboard(ui);
    if (v->paste_attach) v->ed.clip.has_image = v->paste_attach;
    bool focused = ed_view_focused(v, ui);
    int act = 0;
    if (v->layout_ver != v->ver) relayout(v, &m);
    if (focused) {
        int i = 0;
        while (i < v->nq) {
            ed_view_event *e = &v->q[i++];
            int a = 0;
            if (e->key == 0) a = editor_insert_text(&v->ed, v->tq + e->text_off);
            else if (!e->composing) {   /* 到达时在组字的键归输入法 */
                /* 组字在这个键之前已经结束（同一帧先 Esc 取消组字再按退格）：先同步，免得按旧的组字状态吞掉 */
                if (editor_composing(&v->ed)) editor_set_preedit(&v->ed, NULL, 0);
                ed_key k = map_key((cui_key)e->key);
                if (k == ED_KEY_ENTER && v->on_enter) a = v->on_enter(v, e->mods, e->repeat, v->on_enter_user);
                else if ((k == ED_KEY_UP || k == ED_KEY_DOWN || e->key == CUI_KEY_TAB) && v->on_nav)
                    a = v->on_nav(v, e->key, e->mods, e->repeat, v->on_nav_user);
                if (!a) {
                    if (v->layout_ver != v->ver) relayout(v, &m);
                    ed_layout L = layout_of(v, &m);
                    a = editor_key(&v->ed, k, e->mods, e->repeat, &L);
                }
            }
            if (a & ED_ACT_CHANGED) v->ver++;
            if (a & (ED_ACT_CHANGED | ED_ACT_MOVED)) v->caret_time = cui_time(ui);
            act |= a;
            if (a & (ED_ACT_SEND | ED_ACT_EDIT_LAST | ED_ACT_PASTE_IMAGE)) break;   /* 调用方先处理，余下的下一帧 */
        }
        if (i < v->nq) {
            memmove(v->q, v->q + i, sizeof *v->q * (size_t)(v->nq - i));
            v->nq -= i;
            CHATLY_REDRAW(ui, "editor_view");
        } else {
            v->nq = 0;
            v->tq_len = 0;
            int pc;   /* 队列处理完才同步组字：组字状态是最新的，晚于队列里所有事件 */
            const char *pre = cui_preedit_text(ui, &pc);
            if (strcmp(pre, v->ed.preedit) != 0 || (pre[0] && pc != v->ed.preedit_caret)) {
                editor_set_preedit(&v->ed, pre, pc);
                v->caret_time = cui_time(ui);
            }
        }
    } else {
        v->nq = 0;
        v->tq_len = 0;
        if (editor_composing(&v->ed)) editor_set_preedit(&v->ed, NULL, 0);
    }
    if (v->layout_ver != v->ver) relayout(v, &m);
    update_display(v, ui, &m);
    if ((act & (ED_ACT_CHANGED | ED_ACT_MOVED)) || v->follow) follow_caret(v, st->line_h);
    v->follow = false;
    return act;
}

/* ---- 绘制 ---- */

typedef struct {
    const char *s;
    int len;
    const ed_line *lines;
    int n;
    int caret, anchor, pre0, pre1;
    bool focused, composing;
    float scroll_y, fh, scale;
    double phase;
    ed_view_style st;
    cui_id wheel;
    bool wheel_on;
} edv_paint;

static float tw(cui_ctx *ui, const edv_paint *p, const char *s, int n) {
    return n > 0 ? cui_measure_text(ui, p->st.font, p->st.size, s, n).width : 0;
}

/* 占位：放得下原样画，放不下截断加省略号（与 CUI 输入框一致） */
static void draw_placeholder(cui_ctx *ui, const edv_paint *p, cui_rect r) {
    const char *t = p->st.placeholder_text;
    int n = (int)strlen(t);
    float y = r.y + (p->st.line_h - p->fh) * 0.5f;
    if (tw(ui, p, t, n) <= r.w + 0.5f) { cui_draw_text(ui, p->st.font, p->st.size, (cui_vec2){ r.x, y }, p->st.placeholder, t, n); return; }
    const char *ell = "\xe2\x80\xa6";
    float avail = r.w - tw(ui, p, ell, 3);
    int cut = 0;
    while (cut < n) {
        int nx = ed_next_grapheme(t, n, cut);
        if (tw(ui, p, t, nx) > avail) break;
        cut = nx;
    }
    while (cut > 0 && t[cut - 1] == ' ') cut--;
    cui_draw_text(ui, p->st.font, p->st.size, (cui_vec2){ r.x, y }, p->st.placeholder, t, cut);
    cui_draw_text(ui, p->st.font, p->st.size, (cui_vec2){ r.x + tw(ui, p, t, cut), y }, p->st.placeholder, ell, 3);
}

/* 一行正文。CUI 的文字绘制不画彩色 emoji（原输入框里 emoji 是空白），emoji 簇改用 cui_draw_emoji
 * 画在它的前进宽度里；没有 emoji 的行仍是一次 cui_draw_text（与原 CUI 输入框逐像素一致）。 */
static void draw_line(cui_ctx *ui, const edv_paint *p, float x, float ly, float ty, const char *s, int n) {
    int i = 0, seg = 0;
    while (i < n) {
        int l;
        uint32_t cp = u8cp(s + i, &l);
        if (l > n - i) l = n - i;
        if (!is_emoji(cp)) { i += l; continue; }
        int el = emoji_cluster(s + i, n - i);
        if (i > seg) cui_draw_text(ui, p->st.font, p->st.size, (cui_vec2){ x + tw(ui, p, s, seg), ty }, p->st.text, s + seg, i - seg);
        float ex = x + tw(ui, p, s, i), ew = tw(ui, p, s, i + el) - (ex - x);
        float es = p->st.size * 1.2f;
        cui_draw_emoji(ui, s + i, el, (cui_rect){ ex + (ew - es) * 0.5f, ly + (p->st.line_h - es) * 0.5f, es, es });
        i += el;
        seg = i;
    }
    if (seg == 0) cui_draw_text(ui, p->st.font, p->st.size, (cui_vec2){ x, ty }, p->st.text, s, n);
    else if (n > seg) cui_draw_text(ui, p->st.font, p->st.size, (cui_vec2){ x + tw(ui, p, s, seg), ty }, p->st.text, s + seg, n - seg);
}

static void paint_editor(cui_ctx *ui, cui_rect r, void *user) {
    const edv_paint *p = user;
    if (p->wheel_on) cui_wheel_region(ui, p->wheel, r);
    cui_push_clip(ui, r);
    float lh = p->st.line_h, fh = p->fh;
    int s0 = p->caret < p->anchor ? p->caret : p->anchor, s1 = p->caret < p->anchor ? p->anchor : p->caret;
    bool show_sel = p->focused && s1 > s0 && !p->composing;
    if (p->len == 0 && p->st.placeholder_text) draw_placeholder(ui, p, r);
    float y0 = r.y - p->scroll_y;
    for (int k = 0; k < p->n; k++) {
        const ed_line *L = &p->lines[k];
        float ly = y0 + lh * (float)k;
        if (ly > r.y + r.h || ly + lh < r.y) continue;
        float ty = ly + (lh - fh) * 0.5f;
        const char *line = p->s + L->start;
        int ll = L->end - L->start;
        if (show_sel) {
            int a0 = s0 > L->start ? s0 : L->start, a1 = s1 < L->end ? s1 : L->end;
            bool extends = s1 > L->end && k < p->n - 1;
            if (a1 > a0 || (extends && a0 <= L->end && s0 <= L->end)) {
                float xa = tw(ui, p, line, a0 - L->start);
                float xb = tw(ui, p, line, (a1 > a0 ? a1 : a0) - L->start) + (extends ? 4 : 0);
                cui_draw_rect(ui, (cui_rect){ r.x + xa, ly, xb - xa, lh }, CUI_CORNERS(2), p->st.selection);
            }
        }
        draw_line(ui, p, r.x, ly, ty, line, ll);
        if (p->composing) {   /* 组字文字下划线 */
            int a0 = p->pre0 > L->start ? p->pre0 : L->start, a1 = p->pre1 < L->end ? p->pre1 : L->end;
            if (a1 > a0) {
                float xa = tw(ui, p, line, a0 - L->start), xb = tw(ui, p, line, a1 - L->start);
                cui_draw_rect(ui, (cui_rect){ r.x + xa, ty + fh - 1, xb - xa, 1.5f }, CUI_CORNERS(0), p->st.text);
            }
        }
        if (p->focused && (s0 == s1 || p->composing)) {
            int c = p->caret;
            bool here = c >= L->start && (c < L->end || (c == L->end && (k == p->n - 1 || p->lines[k + 1].start > L->end)));
            if (k + 1 < p->n && c == p->lines[k + 1].start && c == L->end) here = false;
            if (here) {
                float blink = 0.5f + 0.5f * cosf((float)p->phase * 2.0f * ED_PI / 1.06f);
                float a = (blink > 0.35f || p->phase < 0.5) ? 1.0f : 0.0f;
                float cx = r.x + tw(ui, p, line, c - L->start);
                if (c == 0) cx -= 1.0f;   /* 开头时让开第一个字（或占位文字） */
                cui_rect cr = { roundf(cx * p->scale) / p->scale - 0.5f, ty, 1.5f, fh };
                /* 在裁剪区左边：出了画布自己的裁剪（本函数一层 + cui_canvas 包装一层）再画，与 CUI 输入框一致 */
                bool outside = cr.x < r.x;
                if (outside) { cui_pop_clip(ui); cui_pop_clip(ui); }
                cui_draw_rect(ui, cr, CUI_CORNERS(0.75f), cui_alpha(p->st.caret, a));
                if (outside) { cui_push_clip(ui, r); cui_push_clip(ui, r); }
            }
        }
    }
    cui_pop_clip(ui);
}

static int hit(ed_view *v, measure_ctx *m, cui_vec2 mouse, float lh) {
    if (v->nlines <= 0) return 0;
    float y = mouse.y + v->scroll_y;
    int ln = (int)floorf(y / lh);
    if (ln < 0) ln = 0;
    if (ln > v->nlines - 1) ln = v->nlines - 1;
    const ed_line *L = &v->lines[ln];
    int pos = ed_hit_line(v->ed.buf, L, mouse.x, measure, m);
    if (ln < v->nlines - 1 && pos == L->end && L->end == L->next && pos > L->start) pos = ed_prev_grapheme(v->ed.buf, v->ed.len, pos);
    return pos;
}

void ed_view_build(ed_view *v, cui_ctx *ui, const char *id, cui_size w, const ed_view_style *st) {
    measure_ctx m = { ui, st->font, st->size };
    float lh = st->line_h;
    int vis = ed_view_lines(v);
    edv_paint *p = cui_frame_alloc(ui, sizeof *p);
    if (!p) return;
    cui_push_id(ui, id);
    p->wheel = cui_make_id(ui, "wheel");
    cui_pop_id(ui);
    p->wheel_on = v->ndlines > vis;
    cui_vec2 wd;
    if (p->wheel_on && cui_wheel_take(ui, p->wheel, &wd)) {
        v->scroll_y -= wd.y * 40;
        float maxs = v->ndlines * lh - vis * lh;
        if (v->scroll_y > maxs) v->scroll_y = maxs;
        if (v->scroll_y < 0) v->scroll_y = 0;
    }
    cui_canvas_opts opts = { .focusable = true, .component_input = true };
    cui_canvas_result res = cui_canvas_ex(ui, id, w, CUI_PX(vis * lh), paint_editor, p, 0, &opts);
    v->id = cui_last_id(ui);
    view_register(v);
    if (res.rect.w > 0 && res.rect.w != v->wrap_w) {   /* 宽度变了：下一帧按新宽度重排 */
        v->wrap_w = res.rect.w;
        v->ver++;
        CHATLY_REDRAW(ui, "editor_view");
    }
    if (res.hovered) cui_set_cursor(ui, CUI_CURSOR_TEXT);
    bool composing = editor_composing(&v->ed);
    if (res.pressed && !composing) {
        if (v->layout_ver != v->ver) { relayout(v, &m); update_display(v, ui, &m); }
        int pos = hit(v, &m, res.mouse, lh);
        if (!v->dragging) {
            int clicks = ui_click_count(cui_time(ui), res.mouse, &v->last_click, &v->last_pos, &v->clicks);
            if (clicks >= 3) editor_select_all(&v->ed);
            else if (clicks == 2) {
                ed_word_bounds(v->ed.buf, v->ed.len, pos, &v->drag_a, &v->drag_b);
                editor_select(&v->ed, v->drag_a, v->drag_b);
            } else editor_set_caret(&v->ed, pos, (cui_key_mods(ui) & CUI_MOD_SHIFT) != 0);
            v->dragging = true;
        } else if (v->clicks == 1) editor_set_caret(&v->ed, pos, true);
        else if (v->clicks == 2) {
            int a, b;
            ed_word_bounds(v->ed.buf, v->ed.len, pos, &a, &b);
            if (a < v->drag_a) editor_select(&v->ed, v->drag_b, a);
            else editor_select(&v->ed, v->drag_a, b > v->drag_b ? b : v->drag_b);
        }
        v->caret_time = cui_time(ui);
        update_display(v, ui, &m);
        follow_caret(v, lh);
    }
    if (!res.pressed) v->dragging = false;
    bool focused = ed_view_focused(v, ui);
    p->s = v->disp;
    p->len = v->disp_len;
    p->lines = v->dlines;
    p->n = v->ndlines;
    p->composing = editor_composing(&v->ed);
    p->caret = p->composing ? v->disp_caret : v->ed.caret;
    p->anchor = p->composing ? v->disp_caret : v->ed.anchor;
    p->pre0 = v->pre0;
    p->pre1 = v->pre1;
    p->focused = focused;
    p->scroll_y = v->scroll_y;
    cui_text_metrics tm = cui_measure_text(ui, st->font, st->size, "", 0);
    p->fh = tm.ascent - tm.descent;
    p->scale = cui_dpi_scale(ui);
    p->phase = cui_time(ui) - v->caret_time;
    p->st = *st;
    /* 帧内存里的副本：调用方本帧稍后改正文（发送后清空）也不影响这一帧的绘制 */
    if (p->s == v->ed.buf) {
        char *c = cui_frame_alloc(ui, (size_t)p->len + 1);
        ed_line *cl = cui_frame_alloc(ui, sizeof(ed_line) * (size_t)(p->n > 0 ? p->n : 1));
        if (c && cl) {
            memcpy(c, p->s, (size_t)p->len + 1);
            memcpy(cl, p->lines, sizeof(ed_line) * (size_t)p->n);
            p->s = c;
            p->lines = cl;
        }
    }
    if (focused) {
        if (res.rect.w > 0) {   /* 输入法候选窗跟随光标所在行 */
            int ln = ed_line_of(v->dlines, v->ndlines, v->disp_caret);
            const ed_line *L = &v->dlines[ln];
            cui_rect cr = { res.rect.x + measure(&m, v->disp + L->start, v->disp_caret - L->start),
                            res.rect.y + ln * lh - v->scroll_y, 1, lh };
            cui_set_text_input_rect(ui, cr);
        }
        cui_request_wakeup(ui, 0.53f);   /* 光标闪烁 */
    }
}
