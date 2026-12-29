/* 文本编辑器模型（022 T091），说明见 editor.h。 */
#include "editor.h"

#include <stdlib.h>
#include <string.h>

/* ======================================================================== */
/* UTF-8 与字素簇                                                            */
/* ======================================================================== */

int ed_utf8_decode(const char *s, int len, int pos, unsigned *cp) {
    const unsigned char *u = (const unsigned char *)s + pos;
    int left = len - pos;
    if (left <= 0) { *cp = 0; return 0; }
    unsigned c = u[0];
    int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    if (n == 0 || n > left) { *cp = 0xFFFD; return 1; }
    for (int i = 1; i < n; i++)
        if ((u[i] & 0xC0) != 0x80) { *cp = 0xFFFD; return 1; }
    if (n == 1) *cp = c;
    else if (n == 2) *cp = (c & 0x1F) << 6 | (u[1] & 0x3F);
    else if (n == 3) *cp = (c & 0x0F) << 12 | (unsigned)(u[1] & 0x3F) << 6 | (u[2] & 0x3F);
    else *cp = (c & 0x07) << 18 | (unsigned)(u[1] & 0x3F) << 12 | (unsigned)(u[2] & 0x3F) << 6 | (u[3] & 0x3F);
    return n;
}

/* 并入前一个字符的码点：组合附加符号、变体选择符、肤色、标签、韩文字母的中声与终声等（简化的 Grapheme_Extend） */
static bool is_extend(unsigned c) {
    static const unsigned R[][2] = {
        { 0x0300, 0x036F }, { 0x0483, 0x0489 }, { 0x0591, 0x05BD }, { 0x05BF, 0x05BF }, { 0x05C1, 0x05C2 },
        { 0x05C4, 0x05C5 }, { 0x05C7, 0x05C7 }, { 0x0610, 0x061A }, { 0x064B, 0x065F }, { 0x0670, 0x0670 },
        { 0x06D6, 0x06DC }, { 0x06DF, 0x06E4 }, { 0x06E7, 0x06E8 }, { 0x06EA, 0x06ED }, { 0x0900, 0x0903 },
        { 0x093A, 0x094F }, { 0x0951, 0x0957 }, { 0x0962, 0x0963 }, { 0x0E31, 0x0E31 }, { 0x0E34, 0x0E3A },
        { 0x0E47, 0x0E4E }, { 0x1160, 0x11FF }, { 0x1AB0, 0x1AFF }, { 0x1DC0, 0x1DFF }, { 0x200C, 0x200C },
        { 0x20D0, 0x20FF }, { 0x302A, 0x302F }, { 0x3099, 0x309A }, { 0xFE00, 0xFE0F }, { 0xFE20, 0xFE2F },
        { 0x1F3FB, 0x1F3FF }, { 0xE0020, 0xE007F }, { 0xE0100, 0xE01EF },
    };
    for (size_t i = 0; i < sizeof R / sizeof R[0]; i++)
        if (c >= R[i][0] && c <= R[i][1]) return true;
    return false;
}
static bool is_ri(unsigned c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }   /* 区域指示符：两两组成旗帜 */

int ed_next_grapheme(const char *s, int len, int pos) {
    if (pos >= len) return len;
    if (pos < 0) return 0;
    unsigned cp, c2;
    int p = pos + ed_utf8_decode(s, len, pos, &cp);
    if (cp == '\r' && p < len && s[p] == '\n') return p + 1;
    if (cp == '\n' || cp == '\r') return p;
    if (is_ri(cp) && p < len) {
        int n2 = ed_utf8_decode(s, len, p, &c2);
        if (is_ri(c2)) p += n2;
    }
    while (p < len) {
        int n2 = ed_utf8_decode(s, len, p, &c2);
        if (c2 == 0x200D) {   /* ZWJ：连上后一个字符（emoji 组合序列） */
            p += n2;
            if (p < len && s[p] != '\n' && s[p] != '\r') {
                unsigned c3;
                p += ed_utf8_decode(s, len, p, &c3);
            }
            continue;
        }
        if (!is_extend(c2)) break;
        p += n2;
    }
    return p;
}

/* 往回找安全的起点：硬换行之后（字素簇不跨行） */
static int line_start_before(const char *s, int pos) {
    int q = pos;
    while (q > 0 && s[q - 1] != '\n') q--;
    return q;
}

int ed_prev_grapheme(const char *s, int len, int pos) {
    if (pos > len) pos = len;
    if (pos <= 0) return 0;
    if (s[pos - 1] == '\n') return pos >= 2 && s[pos - 2] == '\r' ? pos - 2 : pos - 1;
    int b = line_start_before(s, pos - 1);
    for (;;) {
        int nb = ed_next_grapheme(s, len, b);
        if (nb >= pos || nb == b) return b;
        b = nb;
    }
}

int ed_snap_grapheme(const char *s, int len, int pos) {
    if (pos <= 0) return 0;
    if (pos >= len) return len;
    int b = line_start_before(s, pos);
    if (b == pos) return pos;
    for (;;) {
        int nb = ed_next_grapheme(s, len, b);
        if (nb > pos || nb == b) return b;
        if (nb == pos) return pos;
        b = nb;
    }
}

static bool is_space_cp(unsigned c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0xA0 || c == 0x3000 || (c >= 0x2000 && c <= 0x200B); }
static bool is_word_cp(unsigned c) {
    if (c < 0x80) return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    if (is_space_cp(c)) return false;
    if (c >= 0x2000 && c <= 0x206F) return false;   /* 通用标点 */
    if (c >= 0x3000 && c <= 0x303F) return false;   /* 中日韩标点 */
    if ((c >= 0xFF01 && c <= 0xFF0F) || (c >= 0xFF1A && c <= 0xFF20)) return false;   /* 全角标点 */
    return true;
}
static bool word_at(const char *s, int len, int pos) {
    unsigned cp;
    ed_utf8_decode(s, len, pos, &cp);
    return is_word_cp(cp);
}

int ed_word_left(const char *s, int len, int pos) {
    int p = pos;
    while (p > 0) { int q = ed_prev_grapheme(s, len, p); if (word_at(s, len, q)) break; p = q; }
    while (p > 0) { int q = ed_prev_grapheme(s, len, p); if (!word_at(s, len, q)) break; p = q; }
    return p;
}
int ed_word_right(const char *s, int len, int pos) {
    int p = pos;
    while (p < len && !word_at(s, len, p)) p = ed_next_grapheme(s, len, p);
    while (p < len && word_at(s, len, p)) p = ed_next_grapheme(s, len, p);
    return p;
}

void ed_word_bounds(const char *s, int len, int pos, int *a, int *b) {
    pos = ed_snap_grapheme(s, len, pos);
    if (pos >= len || !word_at(s, len, pos)) {
        *a = pos;
        *b = ed_next_grapheme(s, len, pos);
        return;
    }
    int p = pos;
    while (p > 0) { int q = ed_prev_grapheme(s, len, p); if (!word_at(s, len, q)) break; p = q; }
    *a = p;
    p = pos;
    while (p < len && word_at(s, len, p)) p = ed_next_grapheme(s, len, p);
    *b = p;
}

/* ======================================================================== */
/* 折行与命中                                                               */
/* ======================================================================== */

static bool is_wide_cp(unsigned c) { return c >= 0x2E80 || (c >= 0x2600 && c <= 0x27BF) || (c >= 0x1100 && c <= 0x115F); }

int ed_wrap(const char *s, int len, float width, ed_measure_fn measure, void *user, ed_line *lines, int max) {
    int n = 0, p = 0;
    if (max <= 0) return 0;
    for (;;) {
        int hs = p, he = p;
        while (he < len && s[he] != '\n') he++;
        int hard_next = he < len ? he + 1 : len;
        int ls = hs;
        do {
            int end = he, next = hard_next;
            if (ls < he && width > 0) {
                float x = 0;
                int opp = -1;
                bool prev_wide = false, prev_space = false;
                for (int g = ls; g < he;) {
                    unsigned cp;
                    ed_utf8_decode(s, len, g, &cp);
                    int ge = ed_next_grapheme(s, len, g);
                    if (ge > he) ge = he;
                    bool space = cp == ' ' || cp == '\t' || cp == 0x3000;
                    bool wide = !space && is_wide_cp(cp);
                    if (g > ls && ((prev_space && !space) || wide || prev_wide)) opp = g;
                    float w = measure(user, s + g, ge - g);
                    if (!space && g > ls && x + w > width + 0.01f) {   /* 放不下：在最后一个断点处折行，没有断点就切开这个词 */
                        end = next = opp > ls ? opp : g;
                        break;
                    }
                    x += w;
                    prev_space = space;
                    prev_wide = wide;
                    g = ge;
                }
            }
            if (n == max - 1 && next < len) { end = len; next = len; }   /* 行数到上限：最后一行装下剩余全部 */
            lines[n++] = (ed_line){ ls, end, next };
            if (next >= len && (end >= len || n == max)) return n;
            ls = next;
        } while (ls < he);
        if (n >= max) return n;
        p = hard_next;
        if (he >= len) return n;
    }
}

int ed_line_of(const ed_line *lines, int n, int pos) {
    for (int i = n - 1; i > 0; i--)
        if (pos >= lines[i].start) return i;
    return 0;
}

int ed_hit_line(const char *s, const ed_line *line, float x, ed_measure_fn measure, void *user) {
    int best = line->start;
    float bestd = x < 0 ? -x : x;
    int len = line->end;
    for (int b = line->start; b < line->end;) {
        b = ed_next_grapheme(s, len, b);
        float xb = measure(user, s + line->start, b - line->start);
        float d = xb - x;
        if (d < 0) d = -d;
        if (d < bestd) { bestd = d; best = b; }
        if (xb > x) break;
    }
    return best;
}

/* ======================================================================== */
/* 编辑器                                                                    */
/* ======================================================================== */

enum { K_TYPE = 1, K_BACK, K_FWD, K_OTHER };

bool editor_init(editor *ed, int max, bool multiline) {
    memset(ed, 0, sizeof *ed);
    if (max < 1) max = 1;
    ed->buf = calloc((size_t)max + 1, 1);
    if (!ed->buf) return false;
    ed->max = max;
    ed->multiline = multiline;
    ed->preferred_x = -1;
#if defined(__APPLE__)
    ed->mac = true;
#endif
    return true;
}

static void snap_free(ed_snapshot *s) { free(s->text); s->text = NULL; }
static void stack_clear(ed_snapshot *st, int *n) {
    for (int i = 0; i < *n; i++) snap_free(&st[i]);
    *n = 0;
}

void editor_free(editor *ed) {
    stack_clear(ed->undo, &ed->nundo);
    stack_clear(ed->redo, &ed->nredo);
    free(ed->buf);
    ed->buf = NULL;
}

const char *editor_text(const editor *ed) { return ed->buf; }
int editor_len(const editor *ed) { return ed->len; }
bool editor_composing(const editor *ed) { return ed->preedit[0] != 0; }
void editor_selection(const editor *ed, int *s0, int *s1) {
    *s0 = ed->caret < ed->anchor ? ed->caret : ed->anchor;
    *s1 = ed->caret < ed->anchor ? ed->anchor : ed->caret;
}
bool editor_has_selection(const editor *ed) { return ed->caret != ed->anchor; }

static bool stack_push(ed_snapshot *st, int *n, const editor *ed) {
    char *t = malloc((size_t)ed->len + 1);
    if (!t) return false;
    memcpy(t, ed->buf, (size_t)ed->len + 1);
    if (*n == ED_UNDO_MAX) {   /* 满了丢最旧的 */
        snap_free(&st[0]);
        memmove(st, st + 1, sizeof st[0] * (ED_UNDO_MAX - 1));
        (*n)--;
    }
    st[(*n)++] = (ed_snapshot){ t, ed->len, ed->caret, ed->anchor };
    return true;
}

static void restore(editor *ed, ed_snapshot *s) {
    memcpy(ed->buf, s->text, (size_t)s->len + 1);
    ed->len = s->len;
    ed->caret = s->caret;
    ed->anchor = s->anchor;
    snap_free(s);
    ed->merge_kind = 0;
    ed->preferred_x = -1;
}

/* 一次编辑开始：能合并就不新建快照；任何编辑都清空重做栈 */
static void begin_edit(editor *ed, int kind, bool force_break) {
    bool merge = kind != K_OTHER && !force_break && kind == ed->merge_kind && ed->caret == ed->merge_at && ed->caret == ed->anchor;
    if (!merge) stack_push(ed->undo, &ed->nundo, ed);
    stack_clear(ed->redo, &ed->nredo);
}
static void end_edit(editor *ed, int kind) {
    ed->merge_kind = kind == K_OTHER ? 0 : kind;
    ed->merge_at = ed->caret;
    ed->preferred_x = -1;
}

bool editor_undo(editor *ed) {
    if (ed->nundo == 0) return false;
    stack_push(ed->redo, &ed->nredo, ed);
    restore(ed, &ed->undo[--ed->nundo]);
    return true;
}
bool editor_redo(editor *ed) {
    if (ed->nredo == 0) return false;
    stack_push(ed->undo, &ed->nundo, ed);
    restore(ed, &ed->redo[--ed->nredo]);
    return true;
}

static void delete_range(editor *ed, int a, int b) {
    if (b <= a) return;
    memmove(ed->buf + a, ed->buf + b, (size_t)(ed->len - b) + 1);
    ed->len -= b - a;
}

/* 过滤输入：丢掉控制字符，\r\n 与 \r 变 \n，制表符变空格，单行模式下换行变空格。返回 malloc 的串 */
static char *filter_input(const editor *ed, const char *in, int *out_len) {
    int n = in ? (int)strlen(in) : 0;
    char *o = malloc((size_t)n + 1);
    if (!o) return NULL;
    int k = 0;
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '\r') {
            if (i + 1 < n && in[i + 1] == '\n') continue;
            c = '\n';
        }
        if (c == '\n') { o[k++] = ed->multiline ? '\n' : ' '; continue; }
        if (c == '\t') { o[k++] = ' '; continue; }
        if (c < 0x20 || c == 0x7F) continue;
        o[k++] = (char)c;
    }
    o[k] = 0;
    *out_len = k;
    return o;
}

/* 把选区换成 t（n 字节，已过滤），超出上限时在字素边界截断。返回实际插入字节数 */
static int replace_selection(editor *ed, const char *t, int n) {
    int s0, s1;
    editor_selection(ed, &s0, &s1);
    delete_range(ed, s0, s1);
    int room = ed->max - ed->len;
    if (n > room) {
        int b = 0;
        for (;;) { int nb = ed_next_grapheme(t, n, b); if (nb > room || nb == b) break; b = nb; }
        n = b;
    }
    memmove(ed->buf + s0 + n, ed->buf + s0, (size_t)(ed->len - s0) + 1);
    memcpy(ed->buf + s0, t, (size_t)n);
    ed->len += n;
    /* 插入的字可能与后面的字符合成同一字素簇（在 U+0301 前输入 e、在旗帜前插入区域指示符）：光标放到簇尾 */
    int c = s0 + n, sc = ed_snap_grapheme(ed->buf, ed->len, c);
    if (sc != c) c = ed_next_grapheme(ed->buf, ed->len, sc);
    ed->caret = ed->anchor = c;
    return n;
}

static bool prev_is_space(const editor *ed) {
    if (ed->caret == 0) return true;
    unsigned cp;
    int q = ed_prev_grapheme(ed->buf, ed->len, ed->caret);
    ed_utf8_decode(ed->buf, ed->len, q, &cp);
    return is_space_cp(cp);
}

static int insert_kind(editor *ed, const char *utf8, int kind) {
    int n;
    char *t = filter_input(ed, utf8, &n);
    if (!t) return ED_ACT_NONE;
    if (n == 0 && !editor_has_selection(ed)) { free(t); return ED_ACT_NONE; }
    bool word_break = kind == K_TYPE && n > 0 && (t[0] == ' ' || t[0] == '\n') && !prev_is_space(ed);
    if (kind == K_TYPE && n > 0 && t[0] == '\n') kind = K_OTHER;   /* 换行单独成一步 */
    begin_edit(ed, editor_has_selection(ed) ? K_OTHER : kind, word_break);
    replace_selection(ed, t, n);
    end_edit(ed, kind);
    free(t);
    return ED_ACT_CHANGED | ED_ACT_MOVED;
}

int editor_insert_text(editor *ed, const char *utf8) {
    ed->preedit[0] = 0;   /* 提交即结束组字 */
    ed->preedit_caret = 0;
    return insert_kind(ed, utf8, K_TYPE);
}

int editor_replace(editor *ed, int a, int b, const char *utf8) {
    if (a < 0) a = 0;
    if (b > ed->len) b = ed->len;
    if (a > b) a = b;
    ed->anchor = ed_snap_grapheme(ed->buf, ed->len, a);
    ed->caret = ed_snap_grapheme(ed->buf, ed->len, b);
    int n;
    char *t = filter_input(ed, utf8, &n);
    if (!t) return ED_ACT_NONE;
    begin_edit(ed, K_OTHER, true);
    replace_selection(ed, t, n);
    end_edit(ed, K_OTHER);
    free(t);
    return ED_ACT_CHANGED | ED_ACT_MOVED;
}

void editor_set_text(editor *ed, const char *utf8) {
    ed->caret = 0;
    ed->anchor = ed->len;
    editor_replace(ed, 0, ed->len, utf8 ? utf8 : "");
}

void editor_load_text(editor *ed, const char *utf8) {
    editor_clear(ed);
    if (utf8 && utf8[0]) editor_set_text(ed, utf8);
    ed->anchor = ed->caret;
    ed->merge_kind = 0;
    stack_clear(ed->undo, &ed->nundo);   /* 载入不进撤销历史：Ctrl+Z 不会退回别的会话 / 被编辑消息的正文（重做栈 clear / set_text 已清） */
}

void editor_clear(editor *ed) {
    ed->buf[0] = 0;
    ed->len = ed->caret = ed->anchor = 0;
    ed->preedit[0] = 0;
    ed->preedit_caret = 0;
    ed->merge_kind = 0;
    ed->preferred_x = -1;
    stack_clear(ed->undo, &ed->nundo);
    stack_clear(ed->redo, &ed->nredo);
}

void editor_set_caret(editor *ed, int pos, bool extend) {
    if (pos < 0) pos = 0;
    if (pos > ed->len) pos = ed->len;
    ed->caret = ed_snap_grapheme(ed->buf, ed->len, pos);
    if (!extend) ed->anchor = ed->caret;
    ed->merge_kind = 0;
    ed->preferred_x = -1;
}
void editor_select(editor *ed, int anchor, int caret) {
    editor_set_caret(ed, anchor, false);
    editor_set_caret(ed, caret, true);
}
void editor_select_all(editor *ed) { editor_select(ed, 0, ed->len); }

void editor_set_preedit(editor *ed, const char *utf8, int caret) {
    int n = utf8 ? (int)strlen(utf8) : 0;
    if (n >= (int)sizeof ed->preedit) {
        n = (int)sizeof ed->preedit - 1;
        while (n > 0 && ((unsigned char)utf8[n] & 0xC0) == 0x80) n--;
    }
    if (n) memcpy(ed->preedit, utf8, (size_t)n);
    ed->preedit[n] = 0;
    ed->preedit_caret = caret < 0 ? 0 : caret > n ? n : caret;
}

int editor_display(const editor *ed, char *out, int cap, int *caret_out, int *pre0, int *pre1) {
    int s0, s1;
    editor_selection(ed, &s0, &s1);
    int pn = (int)strlen(ed->preedit);
    if (!pn) {
        int n = ed->len < cap - 1 ? ed->len : cap - 1;
        memcpy(out, ed->buf, (size_t)n);
        out[n] = 0;
        *caret_out = ed->caret;
        *pre0 = *pre1 = ed->caret;
        return n;
    }
    int k = 0;
    int a = s0 < cap - 1 ? s0 : cap - 1;
    memcpy(out, ed->buf, (size_t)a); k = a;
    int b = pn < cap - 1 - k ? pn : cap - 1 - k;
    memcpy(out + k, ed->preedit, (size_t)b); k += b;
    int rest = ed->len - s1;
    int c = rest < cap - 1 - k ? rest : cap - 1 - k;
    memcpy(out + k, ed->buf + s1, (size_t)c); k += c;
    out[k] = 0;
    *pre0 = s0;
    *pre1 = s0 + pn;
    *caret_out = s0 + ed->preedit_caret;
    return k;
}

bool editor_mention_query(const editor *ed, int *at, int *end) {
    if (editor_composing(ed) || editor_has_selection(ed)) return false;
    int p = ed->caret;
    while (p > 0 && ed->caret - p <= 64) {
        unsigned char c = (unsigned char)ed->buf[p - 1];
        if (c == '@') {
            int q = p - 1;
            if (q > 0) {
                unsigned cp;
                int b = ed_prev_grapheme(ed->buf, ed->len, q);
                ed_utf8_decode(ed->buf, ed->len, b, &cp);
                if (!is_space_cp(cp)) return false;
            }
            *at = q;
            *end = ed->caret;
            return true;
        }
        if (c == ' ' || c == '\n' || c == '\t') return false;
        p--;
    }
    return false;
}

bool ed_up_edits_last(const editor *ed, int mods) { return ed->len == 0 && !editor_composing(ed) && !(mods & ED_MOD_SHIFT); }

ed_enter_rule ed_enter_action(ed_send_mode mode, int mods, bool composing, bool repeat) {
    if (composing) return ED_ENTER_IME;
    if (mode == ED_SEND_CTRL_ENTER) {
        if (!(mods & (ED_MOD_CTRL | ED_MOD_SUPER))) return ED_ENTER_NEWLINE;
        return repeat ? ED_ENTER_SWALLOW : ED_ENTER_SEND;
    }
    if (mods & ED_MOD_SHIFT) return ED_ENTER_NEWLINE;
    return repeat ? ED_ENTER_SWALLOW : ED_ENTER_SEND;
}

/* ---- 按键 ---- */

bool ed_primary_mod(const editor *ed, int mods) {
    if (ed->mac) return (mods & ED_MOD_SUPER) != 0;
    /* Windows 的 AltGr 以 Ctrl+Alt 送来（波兰语 AltGr+A 输入 ą 等）：不当快捷键，字由文本事件送来 */
    return (mods & ED_MOD_CTRL) && !(mods & ED_MOD_ALT);
}

static void move_to(editor *ed, int pos, bool shift) {
    ed->caret = pos;
    if (!shift) ed->anchor = pos;
    ed->merge_kind = 0;
}

static const ed_line *line_at(const ed_layout *L, int pos, int *idx) {
    if (!L || L->n <= 0) return NULL;
    int i = ed_line_of(L->lines, L->n, pos);
    if (idx) *idx = i;
    return &L->lines[i];
}

static void copy_selection(editor *ed) {
    int s0, s1;
    editor_selection(ed, &s0, &s1);
    if (s1 <= s0 || !ed->clip.set_text) return;
    char *t = malloc((size_t)(s1 - s0) + 1);
    if (!t) return;
    memcpy(t, ed->buf + s0, (size_t)(s1 - s0));
    t[s1 - s0] = 0;
    ed->clip.set_text(ed->clip.user, t);
    free(t);
}

static int delete_kind(editor *ed, int a, int b, int kind) {
    if (b <= a) return ED_ACT_HANDLED;
    begin_edit(ed, kind, false);
    delete_range(ed, a, b);
    ed->caret = ed->anchor = a;
    end_edit(ed, kind);
    return ED_ACT_CHANGED | ED_ACT_MOVED | ED_ACT_HANDLED;
}

int editor_key(editor *ed, ed_key key, int mods, bool repeat, const ed_layout *L) {
    if (editor_composing(ed)) return ED_ACT_NONE;   /* 组字中：按键全部归输入法 */
    bool shift = (mods & ED_MOD_SHIFT) != 0;
    bool prim = ed_primary_mod(ed, mods);
    bool word = (mods & (ed->mac ? ED_MOD_ALT : ED_MOD_CTRL)) != 0;
    bool line = ed->mac && (mods & ED_MOD_SUPER);
    int s0, s1;
    editor_selection(ed, &s0, &s1);
    const char *s = ed->buf;
    int len = ed->len;
    int old_c = ed->caret, old_a = ed->anchor;
    int act = ED_ACT_HANDLED;
    bool keep_x = false;

    switch (key) {
    case ED_KEY_ENTER:
        switch (ed_enter_action(ed->send_mode, mods, false, repeat)) {
        case ED_ENTER_SEND: return ED_ACT_SEND | ED_ACT_HANDLED;
        case ED_ENTER_NEWLINE: return ed->multiline ? insert_kind(ed, "\n", K_OTHER) | ED_ACT_HANDLED : ED_ACT_HANDLED;
        default: return ED_ACT_HANDLED;
        }
    case ED_KEY_BACKSPACE:
        if (s1 > s0) return delete_kind(ed, s0, s1, K_OTHER);
        if (word) return delete_kind(ed, ed_word_left(s, len, ed->caret), ed->caret, K_OTHER);
        if (line) {
            const ed_line *ln = line_at(L, ed->caret, NULL);
            int st = ln ? ln->start : line_start_before(s, ed->caret);
            if (st == ed->caret && st > 0) st = ed_prev_grapheme(s, len, st);
            return delete_kind(ed, st, ed->caret, K_OTHER);
        }
        return delete_kind(ed, ed_prev_grapheme(s, len, ed->caret), ed->caret, K_BACK);
    case ED_KEY_DELETE:
        if (s1 > s0) return delete_kind(ed, s0, s1, K_OTHER);
        if (word) return delete_kind(ed, ed->caret, ed_word_right(s, len, ed->caret), K_OTHER);
        return delete_kind(ed, ed->caret, ed_next_grapheme(s, len, ed->caret), K_FWD);
    case ED_KEY_LEFT:
        if (line) { const ed_line *ln = line_at(L, ed->caret, NULL); move_to(ed, ln ? ln->start : 0, shift); }
        else if (word) move_to(ed, ed_word_left(s, len, ed->caret), shift);
        else if (!shift && s1 > s0) move_to(ed, s0, false);
        else move_to(ed, ed_prev_grapheme(s, len, ed->caret), shift);
        break;
    case ED_KEY_RIGHT:
        if (line) { const ed_line *ln = line_at(L, ed->caret, NULL); move_to(ed, ln ? ln->end : len, shift); }
        else if (word) move_to(ed, ed_word_right(s, len, ed->caret), shift);
        else if (!shift && s1 > s0) move_to(ed, s1, false);
        else move_to(ed, ed_next_grapheme(s, len, ed->caret), shift);
        break;
    case ED_KEY_UP:
    case ED_KEY_DOWN: {
        bool up = key == ED_KEY_UP;
        if (up && ed_up_edits_last(ed, mods)) return ED_ACT_EDIT_LAST | ED_ACT_HANDLED;
        if (line || !L || L->n <= 0) { move_to(ed, up ? 0 : len, shift); break; }
        int li;
        const ed_line *ln = line_at(L, ed->caret, &li);
        float x = ed->preferred_x >= 0 ? ed->preferred_x : L->measure(L->user, s + ln->start, ed->caret - ln->start);
        int t = li + (up ? -1 : 1);
        if (t < 0) move_to(ed, 0, shift);
        else if (t >= L->n) move_to(ed, len, shift);
        else {
            const ed_line *T = &L->lines[t];
            int pos = ed_hit_line(s, T, x, L->measure, L->user);
            if (pos == T->end && T->end == T->next && T->next < len && pos > T->start) pos = ed_prev_grapheme(s, len, pos);
            move_to(ed, pos, shift);
        }
        ed->preferred_x = x;
        keep_x = true;
        break;
    }
    case ED_KEY_HOME:
    case ED_KEY_END: {
        bool home = key == ED_KEY_HOME;
        const ed_line *ln = prim ? NULL : line_at(L, ed->caret, NULL);
        move_to(ed, ln ? (home ? ln->start : ln->end) : (home ? 0 : len), shift);
        break;
    }
    case ED_KEY_A:
        if (!prim) return ED_ACT_NONE;
        ed->anchor = 0;
        ed->caret = len;
        ed->merge_kind = 0;
        break;
    case ED_KEY_C:
    case ED_KEY_X:
        if (!prim) return ED_ACT_NONE;
        if (s1 <= s0) return ED_ACT_HANDLED;
        copy_selection(ed);
        act |= ED_ACT_COPIED;
        if (key == ED_KEY_X) act |= delete_kind(ed, s0, s1, K_OTHER);
        return act;
    case ED_KEY_V: {
        if (!prim) return ED_ACT_NONE;
        if (ed->clip.has_image && ed->clip.has_image(ed->clip.user)) return ED_ACT_PASTE_IMAGE | ED_ACT_HANDLED;
        const char *t = ed->clip.get_text ? ed->clip.get_text(ed->clip.user) : NULL;
        if (!t || !*t) return ED_ACT_HANDLED;
        return insert_kind(ed, t, K_OTHER) | ED_ACT_HANDLED;
    }
    case ED_KEY_Z:
        if (!prim) return ED_ACT_NONE;
        if (shift ? editor_redo(ed) : editor_undo(ed)) act |= ED_ACT_CHANGED | ED_ACT_MOVED;
        return act;
    case ED_KEY_Y:
        if (!prim) return ED_ACT_NONE;
        if (editor_redo(ed)) act |= ED_ACT_CHANGED | ED_ACT_MOVED;
        return act;
    default:
        return ED_ACT_NONE;
    }
    if (!keep_x) ed->preferred_x = -1;
    if (ed->caret != old_c || ed->anchor != old_a) act |= ED_ACT_MOVED;
    return act;
}

int ed_copy_plain(const char *s, int a, int b, char *out, int cap) {
    int k = 0;
    if (cap <= 0) return 0;
    for (int i = a; i < b && s[i];) {
        unsigned char c = (unsigned char)s[i];
        if (c == 1 || c == 2) { i++; continue; }
        int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (i + n > b) n = b - i;
        if (k + n > cap - 1) break;
        memcpy(out + k, s + i, (size_t)n);
        k += n;
        i += n;
    }
    out[k] = 0;
    return k;
}
