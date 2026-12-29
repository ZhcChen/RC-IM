/* 可选中复制的静态文字（022 T091），说明见 selectable.h。 */
#include "selectable.h"
#include "editor.h"
#include "editor_view.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    char key[257];
    char *text;            /* 选中那段文字的源文本副本（复制用；视图模型的字符串可能随快照释放） */
    int anchor, caret;
    bool dragging;
    int clicks, word_a, word_b;
    double last_click;
    cui_vec2 last_pos;
    bool prev_down, press, claimed;
} S;

void sel_clear(void) {
    S.key[0] = 0;
    free(S.text);
    S.text = NULL;
    S.anchor = S.caret = 0;
    S.dragging = false;
}

bool sel_active(void) { return S.key[0] && S.anchor != S.caret; }

bool sel_range(const char *key, int *a, int *b) {
    if (!key || !S.key[0] || strcmp(key, S.key) != 0 || S.anchor == S.caret) return false;
    *a = S.anchor < S.caret ? S.anchor : S.caret;
    *b = S.anchor < S.caret ? S.caret : S.anchor;
    return true;
}

void sel_frame_begin(cui_ctx *ui) {
    bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
    S.press = down && !S.prev_down;
    S.prev_down = down;
    S.claimed = false;
    if (!down) S.dragging = false;
}

void sel_frame_end(cui_ctx *ui) {
    (void)ui;
    if (S.press && !S.claimed) sel_clear();   /* 在别处按下：取消选择 */
}

static bool same_line(float a, float b) { return fabsf(a - b) < 0.5f; }

int sel_hit(cui_ctx *ui, const para_t *p, const char *base, float x, float y) {
    if (!p->n) return 0;
    int line = (int)floorf(y / p->lh);
    if (line < 0) line = 0;
    if (line > p->lines - 1) line = p->lines - 1;
    float ly = line * p->lh;
    /* 这一行的片段；空行（连续换行）没有片段时取最近的上一行 */
    int first = -1, last = -1;
    for (int pass = 0; pass < 2 && first < 0; pass++) {
        for (int k = 0; k < p->n; k++) {
            if (same_line(p->runs[k].y, ly)) { if (first < 0) first = k; last = k; }
        }
        if (first < 0) {
            float best = -1;
            for (int k = 0; k < p->n; k++) if (p->runs[k].y <= ly && p->runs[k].y > best) best = p->runs[k].y;
            if (best < 0) best = p->runs[0].y;
            ly = best;
        }
    }
    const run_t *f = &p->runs[first], *l = &p->runs[last];
    if (x <= f->x) return (int)(f->s - base);
    if (x >= l->x + l->w) return (int)(l->s - base) + l->len;
    for (int k = first; k <= last; k++) {
        const run_t *r = &p->runs[k];
        if (x >= r->x + r->w) continue;
        int off = (int)(r->s - base);
        if (x < r->x) return off;
        if (r->emoji) return x < r->x + r->w * 0.5f ? off : off + r->len;
        int best = 0;
        float bestd = x - r->x;
        for (int i = 0; i < r->len;) {
            i = ed_next_grapheme(r->s, r->len, i);
            float d = fabsf(r->x + text_w(ui, p->font, p->size, r->s, i) - x);
            if (d < bestd) { bestd = d; best = i; }
        }
        return off + best;
    }
    return (int)(l->s - base) + l->len;
}

bool sel_pointer(cui_ctx *ui, const char *key, const char *base, const para_t *para, cui_vec2 origin, cui_canvas_result res) {
    if (!key || !base) return false;
    float x = res.mouse.x - origin.x, y = res.mouse.y - origin.y;
    bool over = para->n > 0 && x >= -2 && y >= 0 && x <= para->w + 2 && y < para->h;
    bool mine = S.key[0] && strcmp(S.key, key) == 0;
    int len = (int)strlen(base);
    if (res.pressed && S.press && over) {   /* 在文字上按下：开始选择 */
        S.claimed = true;
        if (!mine || !S.text || strcmp(S.text, base) != 0) {
            free(S.text);
            S.text = malloc((size_t)len + 1);
            if (S.text) memcpy(S.text, base, (size_t)len + 1);
            snprintf(S.key, sizeof S.key, "%s", key);
        }
        int pos = sel_hit(ui, para, base, x, y);
        int clicks = ui_click_count(cui_time(ui), res.mouse, &S.last_click, &S.last_pos, &S.clicks);
        if (clicks >= 3) { S.anchor = 0; S.caret = len; }
        else if (clicks == 2) {
            ed_word_bounds(base, len, pos, &S.word_a, &S.word_b);
            S.anchor = S.word_a;
            S.caret = S.word_b;
        } else S.anchor = S.caret = pos;
        S.dragging = true;
        return true;
    }
    if (res.pressed && S.dragging && mine) {   /* 拖动：跟随鼠标（离开文字范围也继续） */
        S.claimed = true;
        int pos = sel_hit(ui, para, base, x, y);
        if (S.clicks == 2) {
            int a, b;
            ed_word_bounds(base, len, pos, &a, &b);
            if (a < S.word_a) { S.anchor = S.word_b; S.caret = a; }
            else { S.anchor = S.word_a; S.caret = b > S.word_b ? b : S.word_b; }
        } else if (S.clicks == 1) S.caret = pos;
        return true;
    }
    if (mine && S.caret > len) S.caret = len;
    if (mine && S.anchor > len) S.anchor = len;
    return over && res.hovered;
}

void sel_paint(cui_ctx *ui, const para_t *p, const char *base, float ox, float oy, int a, int b, cui_color col) {
    for (int k = 0; k < p->n; k++) {
        const run_t *r = &p->runs[k];
        int off = (int)(r->s - base);
        int ra = a > off ? a : off, rb = b < off + r->len ? b : off + r->len;
        if (rb <= ra) continue;
        float x0, x1;
        if (r->emoji) { x0 = r->x; x1 = r->x + r->w; }
        else {
            x0 = r->x + text_w(ui, p->font, p->size, r->s, ra - off);
            x1 = r->x + text_w(ui, p->font, p->size, r->s, rb - off);
        }
        cui_draw_rect(ui, (cui_rect){ ox + x0, oy + r->y, x1 - x0, p->lh }, CUI_CORNERS(2), col);
    }
}

bool sel_copy(cui_ctx *ui) {
    if (!sel_active() || !S.text) return false;
    int len = (int)strlen(S.text);
    int a = S.anchor < S.caret ? S.anchor : S.caret, b = S.anchor < S.caret ? S.caret : S.anchor;
    if (b > len) b = len;
    if (a >= b) return false;
    char *out = malloc((size_t)(b - a) + 1);
    if (!out) return false;
    ed_copy_plain(S.text, a, b, out, b - a + 1);
    ed_clipboard c = ui_clipboard(ui);
    if (c.set_text) c.set_text(c.user, out);
    free(out);
    return true;
}
