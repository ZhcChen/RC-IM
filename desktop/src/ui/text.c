/* 文本：测量、行内 emoji、自动换行、省略号。 */
#include "text.h"
#include "geom.h"
#include "../unicode_mention.h"
#include "theme/typography.h"

uint32_t bridge_fold_cp(uint32_t c);   /* bridge_forward.c：Unicode 简单大小写折叠（拉丁含扩展 A、希腊、西里尔），与会话列表搜索共用 */

#include <stdlib.h>
#include <string.h>


/* SF 光学尺寸补偿：stb_truetype 只能取 SFNS 的默认实例（偏 Display，字形窄），而设计稿在 Chrome 里
 * 用的是 system-ui 的 Text 光学尺寸。按 DOM 实测宽度校准字距：
 *   Regular   15px “Ya quedó mi registro de hoy también” 250.2（默认实例 223.9）→ +0.050em
 *   Semibold  15px 同一句 260.7 → +0.069em，并偏移重绘一次合成加粗。
 * 只作用于拉丁 / 符号字符；中日韩字符走苹方，原样绘制。 */
#define SF_TRACK_REG 0.050f
#define SF_TRACK_SEMI 0.069f
#define SEMI_EMBOLDEN 0.42f
static float track_of(cui_font f, float size) {
    if (f == F_SEMI && F_SEMI_SYNTH) return SF_TRACK_SEMI * size;
    if (f == F_REG && F_REG_SF) return SF_TRACK_REG * size;
    return 0;
}
static bool is_cjk_byte(unsigned char c) { return c >= 0xE0; }   /* 3/4 字节序列：中日韩、全角标点、emoji 等 */

/* 按“拉丁段 / 非拉丁段”切分，回调每段 */
typedef void (*seg_fn)(cui_ctx *ui, cui_font f, float size, const char *s, int n, bool latin, float x, void *user);
static float for_segments(cui_ctx *ui, cui_font f, float size, const char *s, int n, seg_fn fn, void *user) {
    float tr = track_of(f, size), x = 0;
    int i = 0;
    while (i < n) {
        bool lat = !is_cjk_byte((unsigned char)s[i]);
        int j = i;
        while (j < n && !is_cjk_byte((unsigned char)s[j]) == lat) j += u8len((unsigned char)s[j]);
        float w = cui_measure_text(ui, f, size, s + i, j - i).width;
        if (lat && tr > 0) {
            int cps = 0;
            for (int k = i; k < j; k++) if (((unsigned char)s[k] & 0xC0) != 0x80) cps++;
            w += tr * cps;
        }
        if (fn) fn(ui, f, size, s + i, j - i, lat, x, user);
        x += w;
        i = j;
    }
    return x;
}
float text_w(cui_ctx *ui, cui_font f, float size, const char *s, int n) {
    if (n < 0) n = (int)strlen(s);
    if (n == 0) return 0;
    if (track_of(f, size) == 0) return cui_measure_text(ui, f, size, s, n).width;
    return for_segments(ui, f, size, s, n, NULL, NULL);
}

typedef struct { float x, y; cui_color c; } draw_ctx_t;
static void draw_seg(cui_ctx *ui, cui_font f, float size, const char *s, int n, bool latin, float x, void *user) {
    draw_ctx_t *d = user;
    float tr = latin ? track_of(f, size) : 0;
    bool bold = f == F_SEMI && F_SEMI_SYNTH && latin;
    if (tr == 0) { cui_draw_text(ui, f, size, V2(d->x + x, d->y), d->c, s, n); return; }
    /* 逐字符放置：位置 = 前缀宽度 + 累计字距（保留字偶距） */
    int i = 0, k = 0;
    while (i < n) {
        int l = u8len((unsigned char)s[i]);
        if (s[i] != ' ') {
            float px = d->x + x + (i ? cui_measure_text(ui, f, size, s, i).width : 0) + tr * k;
            cui_draw_text(ui, f, size, V2(px, d->y), d->c, s + i, l);
            if (bold) cui_draw_text(ui, f, size, V2(px + SEMI_EMBOLDEN, d->y), d->c, s + i, l);
        }
        i += l;
        k++;
    }
}

/* y 为行盒顶部，lh 为行高：字形在行盒内垂直居中（CUI 文本以 1.2 倍字号为行盒）。 */
void draw_str(cui_ctx *ui, cui_font f, float size, float x, float y, float lh, cui_color c, const char *s, int n) {
    if (n < 0) n = (int)strlen(s);
    float ty = y + (lh - size * 1.2f) * 0.5f;
    if (track_of(f, size) == 0) { cui_draw_text(ui, f, size, V2(x, ty), c, s, n); return; }
    draw_ctx_t d = { x, ty, c };
    for_segments(ui, f, size, s, n, draw_seg, &d);
}

int u8len(unsigned char c) { return c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1; }
uint32_t u8cp(const char *s, int *len) {
    const unsigned char *u = (const unsigned char *)s;
    int l = u8len(u[0]);
    for (int k = 1; k < l; k++)   /* 末尾残缺或续字节不对（字符串以 NUL 结尾，NUL 不是续字节）：当单字节，不再往后读 */
        if ((u[k] & 0xC0) != 0x80) { l = 1; break; }
    *len = l;
    if (l == 1) return u[0];
    if (l == 2) return (uint32_t)(u[0] & 0x1f) << 6 | (u[1] & 0x3f);
    if (l == 3) return (uint32_t)(u[0] & 0x0f) << 12 | (uint32_t)(u[1] & 0x3f) << 6 | (u[2] & 0x3f);
    return (uint32_t)(u[0] & 0x07) << 18 | (uint32_t)(u[1] & 0x3f) << 12 | (uint32_t)(u[2] & 0x3f) << 6 | (u[3] & 0x3f);
}
bool is_emoji(uint32_t c) {
    return (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0x2600 && c <= 0x27BF) || (c >= 0x2B00 && c <= 0x2BFF) ||
           c == 0x2764 || c == 0x2B50 || c == 0x231A || c == 0x23F0;
}
bool is_emoji_ext(uint32_t c) { return c == 0xFE0F || c == 0x200D || (c >= 0x1F3FB && c <= 0x1F3FF) || c == 0x20E3; }
bool is_cjk(uint32_t c) { return c >= 0x2E80 && !is_emoji(c); }

/* emoji 簇（含变体选择符、肤色、ZWJ 组合）的字节长度 */
int emoji_cluster(const char *s, int n) {
    int i = 0, l;
    u8cp(s, &l);
    i += l;
    while (i < n) {
        uint32_t c = u8cp(s + i, &l);
        if (c == 0x200D && i + l < n) { i += l; u8cp(s + i, &l); i += l; continue; }
        if (!is_emoji_ext(c)) break;
        i += l;
    }
    return i;
}


static void para_push(cui_ctx *ui, para_t *p, run_t r) {
    if (p->n == p->cap) {
        int cap = p->cap ? p->cap * 2 : 32;
        run_t *nr = cui_frame_alloc(ui, sizeof(run_t) * (size_t)cap);
        if (p->n) memcpy(nr, p->runs, sizeof(run_t) * (size_t)p->n);
        p->runs = nr;
        p->cap = cap;
    }
    p->runs[p->n++] = r;
}

/* 段落排版：贪心换行；英文按词、中日韩按字、emoji 按簇断行。\x01..\x02 包起来的是可点击片段（链接色）。
 * first_indent：首行起始缩进（给“译”标签留位置）。 */
para_t para_layout(cui_ctx *ui, const char *s, cui_font font, float size, float lh, float maxw, float first_indent) {
    para_t p;
    memset(&p, 0, sizeof p);
    p.font = font; p.size = size; p.lh = lh;
    int n = (int)strlen(s);
    float x = first_indent, line_w = first_indent;
    int line = 0;
    bool ent = false;
    int i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c == 1) { ent = true; i++; continue; }
        if (c == 2) { ent = false; i++; continue; }
        if (c == '\n') { p.w = MAX(p.w, line_w); line++; x = 0; line_w = 0; i++; continue; }
        int l;
        uint32_t cp = u8cp(s + i, &l);
        int tlen;
        bool emo = false;
        float w, wfit;
        if (is_emoji(cp)) {
            tlen = emoji_cluster(s + i, n - i);
            emo = true;
            w = wfit = size * EMOJI_W;
        } else if (is_cjk(cp)) {
            tlen = l;
            /* 紧跟的中文标点不与前字分开（避免行首标点） */
            int l2;
            if (i + tlen < n) {
                uint32_t nx = u8cp(s + i + tlen, &l2);
                if (nx == 0xFF0C || nx == 0x3002 || nx == 0xFF1F || nx == 0xFF01 || nx == 0x3001 || nx == 0xFF1A || nx == 0xFF09)
                    tlen += l2;
            }
            w = wfit = text_w(ui, font, size, s + i, tlen);
        } else {
            int j = i;
            while (j < n) {
                unsigned char cj = (unsigned char)s[j];
                if (cj == ' ' || cj == '\n' || cj == 1 || cj == 2) break;
                int lj;
                uint32_t cpj = u8cp(s + j, &lj);
                if (j > i && (is_emoji(cpj) || is_cjk(cpj))) break;
                if (is_emoji(cpj) || is_cjk(cpj)) break;
                j += lj;
            }
            int word_end = j;
            while (j < n && s[j] == ' ') j++;
            if (word_end == i && j == i) { j = i + l; word_end = j; }   /* 兜底：至少前进一个字符 */
            tlen = j - i;
            w = text_w(ui, font, size, s + i, tlen);
            wfit = word_end > i ? text_w(ui, font, size, s + i, word_end - i) : 0;
            if (word_end == i) {   /* 纯空格 */
                if (x == 0 && line > 0) { i = j; continue; }
            }
            if (wfit > maxw) {   /* 超长单词（如长链接）：按字符切开 */
                int k = i;
                while (k < word_end) {
                    int lk;
                    u8cp(s + k, &lk);
                    float cw = text_w(ui, font, size, s + k, lk);
                    if (x + cw > maxw && x > 0) { p.w = MAX(p.w, line_w); line++; x = 0; line_w = 0; }
                    para_push(ui, &p, (run_t){ s + k, lk, x, line * lh, cw, 0, ent });
                    x += cw;
                    line_w = x;
                    k += lk;
                }
                if (j > word_end) x += text_w(ui, font, size, s + word_end, j - word_end);
                i = j;
                continue;
            }
        }
        if (x > 0 && x + wfit > maxw + 0.01f) { p.w = MAX(p.w, line_w); line++; x = 0; line_w = 0; }
        para_push(ui, &p, (run_t){ s + i, tlen, x, line * lh, w, emo, ent });
        line_w = x + wfit;
        x += w;
        i += tlen;
    }
    p.w = MAX(p.w, line_w);
    p.last_w = line_w;
    p.lines = line + 1;
    p.h = p.lines * lh;
    return p;
}

void para_draw(cui_ctx *ui, const para_t *p, float ox, float oy, cui_color col, cui_color ent_col, bool ent_underline) {
    for (int k = 0; k < p->n; k++) {
        const run_t *r = &p->runs[k];
        if (r->emoji) {
            float es = p->size * EMOJI_W;
            cui_draw_emoji(ui, r->s, r->len, RECT(ox + r->x, oy + r->y + (p->lh - es) * 0.5f, es, es));
            continue;
        }
        cui_color c = r->ent ? ent_col : col;
        draw_str(ui, p->font, p->size, ox + r->x, oy + r->y, p->lh, c, r->s, r->len);
        if (r->ent && ent_underline) {
            float tw = r->w;
            const run_t *nx = k + 1 < p->n ? &p->runs[k + 1] : NULL;
            bool joins = nx && nx->ent && nx->y == r->y;   /* 同一片段内的空格也画下划线 */
            int tl = r->len;
            while (!joins && tl > 0 && r->s[tl - 1] == ' ') tl--;
            if (tl != r->len) tw = text_w(ui, p->font, p->size, r->s, tl);
            float by = oy + r->y + p->lh * 0.5f + p->size * 0.42f + 1.5f;
            cui_draw_line(ui, V2(ox + r->x, by), V2(ox + r->x + tw, by), 1, c);
        }
    }
}

/* 单行（不换行）文本宽度，含 emoji */
float line_w(cui_ctx *ui, cui_font f, float size, const char *s) {
    para_t p = para_layout(ui, s, f, size, size, 1e9f, 0);
    return p.w;
}

/* 单行文本，超出 maxw 截断并加省略号（含 emoji） */
void draw_line_ell(cui_ctx *ui, cui_font f, float size, float x, float y, float lh, cui_color col, const char *s, float maxw) {
    para_t p = para_layout(ui, s, f, size, lh, 1e9f, 0);
    if (p.w <= maxw + 0.5f) { para_draw(ui, &p, x, y, col, col, false); return; }
    float ell = text_w(ui, f, size, "\xe2\x80\xa6", 3);
    float avail = maxw - ell;
    float cx = x;
    for (int k = 0; k < p.n; k++) {
        run_t r = p.runs[k];
        if (r.x + r.w <= avail) {
            if (r.emoji) {
                float es = size * EMOJI_W;
                cui_draw_emoji(ui, r.s, r.len, RECT(x + r.x, y + (lh - es) * 0.5f, es, es));
            } else draw_str(ui, f, size, x + r.x, y, lh, col, r.s, r.len);
            cx = x + r.x + r.w;
            continue;
        }
        if (!r.emoji) {   /* 在这个片段内找最长可容纳前缀 */
            int best = 0, i = 0;
            while (i < r.len) {
                int l;
                u8cp(r.s + i, &l);
                if (r.x + text_w(ui, f, size, r.s, i + l) > avail) break;
                i += l;
                best = i;
            }
            while (best > 0 && r.s[best - 1] == ' ') best--;
            if (best > 0) {
                draw_str(ui, f, size, x + r.x, y, lh, col, r.s, best);
                cx = x + r.x + text_w(ui, f, size, r.s, best);
            }
        }
        break;
    }
    draw_str(ui, f, size, cx, y, lh, col, "\xe2\x80\xa6", 3);
}

/* ======================================================================== */
/* 正文里的链接识别（与移动端 TextEntities 的 URL 规则一致，config/client/text-entities.json）：
 * 以 http:// https://（不分大小写）或 www. 开头，到空白、< > " '、全角 ，。！？、】） 为止；
 * 末尾去掉 .,;:!? 与不成对的 ) ]；前一个字符是字母 / 数字（含中日韩）时不算（避免 abcwww.）。 */
static bool is_url_stop(uint32_t c) {
    if (c <= 0x20 || c == '<' || c == '>' || c == '"' || c == '\'' || c == 0x7f) return true;
    if (c == 0x85 || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000) return true;
    return c == 0xff0c || c == 0x3002 || c == 0xff01 || c == 0xff1f || c == 0x3001 || c == 0x3011 || c == 0xff09;
}
static bool is_alnum_cp(uint32_t c) {
    if (c < 0x80) return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    if ((c >= 0x2000 && c <= 0x206f) || (c >= 0x3000 && c <= 0x303f) || (c >= 0xff00 && c <= 0xff20) || c == 0xa0 || c == 0x85) return false;
    return true;
}
static bool ci_prefix(const char *s, const char *p) {
    for (; *p; s++, p++)
        if (!*s || ((*s | 0x20) != *p)) return false;
    return true;
}
/* 下一个链接：从 from 开始找，写 *a, *b（字节区间），找不到返回 false */
bool text_link_find(const char *s, int from, int *a, int *b) {
    int n = (int)strlen(s);
    for (int i = from; i < n; i++) {
        if (!(s[i] == 'h' || s[i] == 'H' || s[i] == 'w' || s[i] == 'W')) continue;
        if (!(ci_prefix(s + i, "https://") || ci_prefix(s + i, "http://") || ci_prefix(s + i, "www."))) continue;
        if (i > 0) {   /* 前一个码点 */
            int k = i - 1;
            while (k > 0 && ((unsigned char)s[k] & 0xc0) == 0x80) k--;
            int l = 0;
            if (is_alnum_cp(u8cp(s + k, &l))) continue;
        }
        int e = i;
        while (e < n) {
            int l = 0;
            uint32_t c = u8cp(s + e, &l);
            if (is_url_stop(c) || l <= 0) break;
            e += l;
        }
        for (;;) {   /* 去掉末尾标点与不成对的右括号 */
            while (e > i && strchr(".,;:!?", s[e - 1])) e--;
            char close = e > i ? s[e - 1] : 0;
            char open = close == ')' ? '(' : close == ']' ? '[' : 0;
            if (!open) break;
            int co = 0, cc = 0;
            for (int k = i; k < e; k++) co += s[k] == open, cc += s[k] == close;
            if (cc > co) e--;
            else break;
        }
        int pre = ci_prefix(s + i, "https://") ? 8 : ci_prefix(s + i, "http://") ? 7 : 4;
        if (e - i <= pre) continue;
        *a = i;
        *b = e;
        return true;
    }
    return false;
}

/* ======================================================================== */
/* 邮箱、银行卡、电话（规则同 config/client/text-entities.json；优先级 url > email > card > phone，区间不重叠）。
 * 手写匹配器，等价于移动端正则（含回溯）。 */
static bool dig(char c) { return c >= '0' && c <= '9'; }
static bool asc_alnum(char c) { return dig(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static bool asc_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static bool sep_c(char c) { return c == ' ' || c == '-'; }
static bool num_before_ok(const char *s, int i) { return i == 0 || !(asc_alnum(s[i - 1]) || s[i - 1] == '/' || s[i - 1] == '@'); }
static bool num_after_ok(const char *s, int e) { return !s[e] || !(asc_alnum(s[e]) || s[e] == '/' || s[e] == '@'); }
static bool luhn_ok(const char *s, int a, int b) {
    int sum = 0, idx = 0;
    for (int k = b - 1; k >= a; k--) {
        if (!dig(s[k])) continue;
        int n = s[k] - '0';
        if (idx % 2 == 1) { n *= 2; if (n > 9) n -= 9; }
        sum += n;
        idx++;
    }
    return sum % 10 == 0;
}
static int count_digits(const char *s, int a, int b) {
    int c = 0;
    for (int k = a; k < b; k++) c += dig(s[k]);
    return c;
}
/* 邮箱：从 '@' 往两边扩；本地部分取 [A-Za-z0-9._%+-]+ 的整段，域名回溯到最后一个“.字母{2,}” */
static bool email_at(const char *s, int at, int *a, int *b) {
    int st = at;
    while (st > 0 && (asc_alnum(s[st - 1]) || strchr("._%+-", s[st - 1]))) st--;
    if (st == at) return false;
    int de = at + 1;
    while (s[de] && (asc_alnum(s[de]) || s[de] == '.' || s[de] == '-')) de++;
    for (int k = de - 1; k > at + 1; k--) {   /* k 是点的位置，点前至少 1 个字符 */
        if (s[k] != '.') continue;
        int e = k + 1;
        while (e < de && asc_alpha(s[e])) e++;
        if (e - (k + 1) >= 2) { *a = st; *b = e; return true; }
    }
    return false;
}
/* 银行卡：4 位 ×4（可有分隔）+ 可选 1–3 位尾巴 */
static bool card_at(const char *s, int i, int *e) {
    int p = i;
    for (int g = 0; g < 4; g++) {
        if (g > 0 && sep_c(s[p]) && dig(s[p + 1])) p++;
        for (int k = 0; k < 4; k++)
            if (!dig(s[p + k])) return false;
        p += 4;
    }
    int base = p;
    int q = base;
    if (sep_c(s[q]) && dig(s[q + 1])) q++;
    int tail = 0;
    while (tail < 3 && dig(s[q + tail])) tail++;
    for (int t = tail; t >= 1; t--)
        if (num_after_ok(s, q + t)) { *e = q + t; return true; }
    if (num_after_ok(s, base)) { *e = base; return true; }
    return false;
}
/* 国际号：+ 1–3 位，再 7–14 个（可有分隔的）数字，总位数 8–15 */
static bool intl_at(const char *s, int i, int *e) {
    if (s[i] != '+' || !dig(s[i + 1])) return false;
    int p = i + 1, nd = 0, last[40], nl = 0;
    last[nl++] = p;   /* 每个数字之后的位置，用于回溯 */
    while (nd < 17) {
        int q = p;
        if (nd >= 1 && sep_c(s[q]) && dig(s[q + 1]) && nd >= 3) q++;   /* 国家码（最多 3 位）内部不带分隔 */
        else if (nd >= 1 && sep_c(s[q]) && dig(s[q + 1])) q++;
        if (!dig(s[q])) break;
        p = q + 1;
        nd++;
        last[nl++] = p;
        if (nl >= 38) break;
    }
    for (int k = nl - 1; k >= 0; k--) {
        int digits = k + 1;   /* last[k] 之前有 k+1 个数字 */
        if (digits < 8) break;
        if (digits > 15) continue;
        if (num_after_ok(s, last[k])) { *e = last[k]; return true; }
    }
    return false;
}
/* 墨西哥本地号：(52[ -]?)?(1[ -]?)?[0-9]{2,3}[ -]?[0-9]{3,4}[ -]?[0-9]{4}，总位数 10，或 52 开头 12–13 */
static bool mx_at(const char *s, int i, int *e) {
    for (int p52 = 1; p52 >= 0; p52--) {
        int p = i;
        if (p52) {
            if (!(s[p] == '5' && s[p + 1] == '2')) continue;
            p += 2;
            if (sep_c(s[p]) && dig(s[p + 1])) p++;   /* 贪心取分隔 */
        }
        for (int p1 = 1; p1 >= 0; p1--) {
            int q = p;
            if (p1) {
                if (s[q] != '1') continue;
                q++;
                if (sep_c(s[q]) && dig(s[q + 1])) q++;
            }
            for (int a = 3; a >= 2; a--) {
                int r = q;
                for (int k = 0; k < a; k++) {
                    if (!dig(s[r])) goto next_a;
                    r++;
                }
                if (sep_c(s[r]) && dig(s[r + 1])) r++;
                for (int b = 4; b >= 3; b--) {
                    int t = r;
                    int k;
                    for (k = 0; k < b && dig(s[t + k]); k++) {}
                    if (k < b) continue;
                    t += b;
                    if (sep_c(s[t]) && dig(s[t + 1])) t++;
                    if (!(dig(s[t]) && dig(s[t + 1]) && dig(s[t + 2]) && dig(s[t + 3]))) continue;
                    t += 4;
                    if (!num_after_ok(s, t)) continue;
                    *e = t;
                    return true;
                }
            next_a:;
            }
        }
        (void)p52;
    }
    return false;
}
typedef struct { int type, a, b; } ent_t;   /* type：1 url 2 email 3 card 4 phone */
static bool ent_free(const ent_t *o, int n, int a, int b) {
    for (int i = 0; i < n; i++)
        if (!(b <= o[i].a || a >= o[i].b)) return false;
    return true;
}
#define ENT_MAX 64
static int ent_all(const char *s, ent_t *o) {
    int n = 0, a, b, from = 0;
    int len = (int)strlen(s);
    while (n < ENT_MAX && text_link_find(s, from, &a, &b)) { o[n++] = (ent_t){ 1, a, b }; from = b; }
    for (int i = 0; i < len && n < ENT_MAX; i++)
        if (s[i] == '@' && email_at(s, i, &a, &b) && ent_free(o, n, a, b)) { o[n++] = (ent_t){ 2, a, b }; i = b - 1; }
    for (int i = 0; i < len && n < ENT_MAX; i++) {
        int e;
        if (dig(s[i]) && num_before_ok(s, i) && card_at(s, i, &e)) {
            int d = count_digits(s, i, e);
            if (d >= 16 && d <= 19 && luhn_ok(s, i, e) && ent_free(o, n, i, e)) o[n++] = (ent_t){ 3, i, e };
            i = e - 1;
        }
    }
    for (int i = 0; i < len && n < ENT_MAX; i++) {
        int e;
        if (s[i] == '+' && num_before_ok(s, i) && intl_at(s, i, &e)) {
            int d = count_digits(s, i, e);
            if (d >= 8 && d <= 15 && ent_free(o, n, i, e)) { o[n++] = (ent_t){ 4, i, e }; i = e - 1; }
        }
    }
    for (int i = 0; i < len && n < ENT_MAX; i++) {
        int e;
        if (dig(s[i]) && num_before_ok(s, i) && mx_at(s, i, &e)) {
            int d = count_digits(s, i, e);
            bool ok = d == 10 || (s[i] == '5' && s[i + 1] == '2' && d >= 12 && d <= 13);
            if (ok && ent_free(o, n, i, e)) { o[n++] = (ent_t){ 4, i, e }; i = e - 1; }
        }
    }
    for (int i = 1; i < n; i++) {   /* 按起点排序 */
        ent_t t = o[i];
        int k = i - 1;
        while (k >= 0 && o[k].a > t.a) { o[k + 1] = o[k]; k--; }
        o[k + 1] = t;
    }
    return n;
}
int text_entities(const char *s, int *types, int *starts, int *ends, int max) {
    ent_t o[ENT_MAX];
    int n = s ? ent_all(s, o) : 0;
    if (n > max) n = max;
    for (int i = 0; i < n; i++) { types[i] = o[i].type; starts[i] = o[i].a; ends[i] = o[i].b; }
    return n;
}

static bool tok_cp(uint32_t c) { return um_mention_char(c); }   /* 与服务端 is_mention_char 完全一致（unicode_mention.h） */
static bool all_token(const char *s, int n) {
    static const char *const T[] = { "all", "everyone", "here", "\xe5\x85\xa8\xe4\xbd\x93", "\xe5\x85\xa8\xe5\x91\x98",
        "\xe6\x89\x80\xe6\x9c\x89\xe4\xba\xba", "\xe5\x85\xa8\xe4\xbd\x93\xe6\x88\x90\xe5\x91\x98", "\xe5\x85\xa8\xe4\xbd\x93\xe4\xba\xba\xe5\x91\x98" };
    for (size_t k = 0; k < sizeof T / sizeof T[0]; k++) {
        if ((int)strlen(T[k]) != n) continue;
        int i = 0;
        while (i < n && (s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]) == T[k][i]) i++;
        if (i == n) return true;
    }
    return false;
}
/* 正文里的 @token 区间（规则同服务端 push.rs scan_mention_tokens：@ 前不是 ASCII 字母数字或 _ . + -，token 到第一个非 token 字符止）。
 * all 为真时 token 等于 @所有人 类记号的标 kind 1；names 里有与 token 相同（不分大小写，按码点折叠）的标 kind 2（@ 我）。
 * 按起点升序，最多 max 个 */
static bool tok_eq_fold(const char *a, int an, const char *b) { return um_name_matches(a, an, b); }   /* 服务端规整：trim、去 @、to_lowercase */
static int mention_ranges(const char *s, int len, bool all, const char *const *names, int nnames, bool any, hl_range *out, int max) {
    int n = 0;
    for (int i = 0; i < len && n < max;) {
        if (s[i] != '@') { i++; continue; }
        bool prev_ok = i == 0;
        if (i > 0) {
            unsigned char p = (unsigned char)s[i - 1];
            prev_ok = !((p >= '0' && p <= '9') || (p >= 'a' && p <= 'z') || (p >= 'A' && p <= 'Z') || p == '_' || p == '.' || p == '+' || p == '-');
        }
        int j = i + 1;
        while (j < len) {
            int l;
            uint32_t cp = u8cp(s + j, &l);
            if ((unsigned char)s[j] <= 2 || !tok_cp(cp)) break;
            j += l;
        }
        if (prev_ok && j > i + 1) {
            int kind = 0;
            if (all && all_token(s + i + 1, j - i - 1)) kind = 1;
            for (int k = 0; !kind && k < nnames; k++)
                if (names[k] && names[k][0] && tok_eq_fold(s + i + 1, j - i - 1, names[k])) kind = 2;
            if (!kind && any) kind = 3;   /* 024：任意 @token（调用方再按成员名单筛） */
            if (kind) out[n++] = (hl_range){ i, j, kind };
        }
        i = j > i + 1 ? j : i + 1;
    }
    return n;
}
int text_find_mentions(const char *s, bool all, const char *const *names, int nnames, hl_range *out, int max) {
    int len = s ? (int)strlen(s) : 0;
    if (!len || max <= 0 || !strchr(s, '@')) return 0;
    return mention_ranges(s, len, all, names, nnames, false, out, max);
}
int text_find_at_tokens(const char *s, hl_range *out, int max) {
    int len = s ? (int)strlen(s) : 0;
    if (!len || max <= 0 || !strchr(s, '@')) return 0;
    return mention_ranges(s, len, false, NULL, 0, true, out, max);
}
int text_find_highlights(const char *s, const char *query, bool mention_all, hl_range *out, int max) {
    int n = 0, len = s ? (int)strlen(s) : 0;
    if (!len || max <= 0) return 0;
    if (query) {
        while (*query == ' ' || *query == '\t' || *query == '\n') query++;
        int qn = (int)strlen(query);
        while (qn > 0 && (query[qn - 1] == ' ' || query[qn - 1] == '\t' || query[qn - 1] == '\n')) qn--;
        for (int i = 0; qn > 0 && i < len && n < max;) {
            int pi = i, qi = 0;
            while (qi < qn && pi < len && (unsigned char)s[pi] > 2) {   /* 逐码点比较折叠后的值（拉丁含扩展 A、希腊、西里尔） */
                int ls, lq;
                uint32_t cs = u8cp(s + pi, &ls), cq = u8cp(query + qi, &lq);
                if (bridge_fold_cp(cs) != bridge_fold_cp(cq)) break;
                pi += ls;
                qi += lq;
            }
            if (qi == qn) { out[n++] = (hl_range){ i, pi, 0 }; i = pi; }
            else { int l; u8cp(s + i, &l); i += l > 0 ? l : 1; }
        }
    }
    if (mention_all && strchr(s, '@')) {
        int m = n;
        hl_range tmp[16];
        int nt = mention_ranges(s, len, true, NULL, 0, false, tmp, max - n < 16 ? max - n : 16);
        for (int q = 0; q < nt; q++) {
            bool clash = false;   /* 与搜索词区间重叠的以搜索词为准 */
            for (int k = 0; k < m; k++) if (!(tmp[q].b <= out[k].a || tmp[q].a >= out[k].b)) clash = true;
            if (!clash && n < max) out[n++] = tmp[q];
        }
    }
    for (int i = 1; i < n; i++) {
        hl_range t = out[i];
        int k = i - 1;
        while (k >= 0 && out[k].a > t.a) { out[k + 1] = out[k]; k--; }
        out[k + 1] = t;
    }
    return n;
}

const char *text_mark_links(cui_ctx *ui, const char *s) {
    if (!s || !s[0] || strchr(s, '\x01')) return s;   /* 已有标记（夹具 / 服务端给的片段）不重复识别 */
    ent_t e[ENT_MAX];
    int cnt = ent_all(s, e);
    if (!cnt) return s;
    size_t len = strlen(s);
    char *o = malloc(len + (size_t)cnt * 2 + 1);
    if (!o) return s;
    int from = 0, n = 0;
    for (int i = 0; i < cnt; i++) {
        memcpy(o + n, s + from, (size_t)(e[i].a - from));
        n += e[i].a - from;
        o[n++] = 1;
        memcpy(o + n, s + e[i].a, (size_t)(e[i].b - e[i].a));
        n += e[i].b - e[i].a;
        o[n++] = 2;
        from = e[i].b;
    }
    memcpy(o + n, s + from, len - (size_t)from);
    n += (int)len - from;
    o[n] = 0;
    const char *r = cui_frame_strdup(ui, o);
    free(o);
    return r ? r : s;
}
int text_link_at(const para_t *p, float x, float y, char *out, size_t cap) {
    for (int k = 0; k < p->n; k++) {
        const run_t *r = &p->runs[k];
        if (!r->ent || r->emoji || y < r->y || y >= r->y + p->lh || x < r->x || x >= r->x + r->w) continue;
        const char *a = r->s;
        while (*a != 1) {   /* 向前找片段起点（ent 片段一定有 \x01 在前） */
            a--;
            if (*a == 0) return 0;
        }
        a++;
        const char *e = strchr(a, 2);
        size_t n = e ? (size_t)(e - a) : strlen(a);
        if (!n || n >= cap) return 0;
        memcpy(out, a, n);
        out[n] = 0;
        ent_t t[ENT_MAX];
        int c = ent_all(out, t);
        return c == 1 && t[0].a == 0 && t[0].b == (int)n ? t[0].type : 0;   /* 1 链接 2 邮箱 3 银行卡 4 电话；0 不是 */
    }
    return 0;
}
