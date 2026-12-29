/* 基础组件的纯逻辑（022 T090），见 comp_logic.h。 */
#include "comp_logic.h"

#include <string.h>

/* 解一个 UTF-8 码点；非法时按单字节返回该字节 */
static unsigned decode(const unsigned char *s, int *len) {
    unsigned c = s[0];
    int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    if (n == 0) { *len = 1; return c; }
    for (int i = 1; i < n; i++)
        if ((s[i] & 0xC0) != 0x80) { *len = 1; return c; }
    unsigned cp = n == 1 ? c : n == 2 ? c & 0x1F : n == 3 ? c & 0x0F : c & 0x07;
    for (int i = 1; i < n; i++) cp = (cp << 6) | (s[i] & 0x3F);
    *len = n;
    return cp;
}

int comp_avatar_color(const char *key) {
    if (!key || !*key) return 1;
    unsigned long sum = 0;
    const unsigned char *p = (const unsigned char *)key;
    while (*p) {
        int l;
        sum += decode(p, &l);
        p += l;
    }
    return (int)(sum % 7) + 1;
}

/* 不算“字母或数字”的码点：ASCII 标点符号、常用标点块、emoji 与其修饰符（近似 Swift Character.isLetter/isNumber 的反面） */
static bool cp_skippable(unsigned cp) {
    if (cp < 0x80) return !((cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z'));
    if (cp < 0xC0) return cp != 0xAA && cp != 0xB5 && cp != 0xBA;   /* Latin-1 标点与符号（¡ ¿ « » 等）；ª µ º 是字母 */
    if (cp == 0xD7 || cp == 0xF7) return true;                         /* × ÷ */
    return (cp >= 0x2000 && cp <= 0x206F) ||   /* 通用标点（含 ZWJ） */
           (cp >= 0x2190 && cp <= 0x2BFF) ||   /* 箭头、符号、杂项符号与丁巴特 */
           (cp >= 0x3000 && cp <= 0x303F) ||   /* 中日韩标点 */
           (cp >= 0xFE00 && cp <= 0xFE0F) ||   /* 变体选择符 */
           (cp >= 0xFF01 && cp <= 0xFF0F) ||   /* 全角标点 */
           (cp >= 0x1F000 && cp <= 0x1FAFF);    /* emoji */
}

/* p 处空白的字节数（0 = 不是空白）：ASCII 空白、NBSP、U+2000–U+200A、U+2028/2029/202F/205F、全角空格 U+3000 */
static int space_len(const unsigned char *p) {
    if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '\f' || *p == '\v') return 1;
    if (*p < 0x80) return 0;
    int l;
    unsigned cp = decode(p, &l);
    bool sp = cp == 0xA0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 || cp == 0x2029 ||
              cp == 0x202F || cp == 0x205F || cp == 0x3000;
    return sp ? l : 0;
}

/* 简单大写映射：ASCII、Latin-1、Latin Extended-A 常见成对字母、希腊文、西里尔文（够用于首字母；其他原样） */
static unsigned cp_upper(unsigned cp) {
    if (cp >= 'a' && cp <= 'z') return cp - 32;
    if (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) return cp - 32;
    if (cp == 0xFF) return 0x178;
    if (((cp >= 0x100 && cp <= 0x12F) || (cp >= 0x132 && cp <= 0x137) || (cp >= 0x14A && cp <= 0x177)) && (cp & 1)) return cp - 1;
    if (((cp >= 0x139 && cp <= 0x148) || (cp >= 0x179 && cp <= 0x17E)) && !(cp & 1)) return cp - 1;
    if (cp >= 0x3B1 && cp <= 0x3C9 && cp != 0x3C2) return cp - 32;
    if (cp >= 0x430 && cp <= 0x44F) return cp - 32;
    if (cp >= 0x450 && cp <= 0x45F) return cp - 80;
    return cp;
}

static int encode(unsigned cp, char *o) {
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static bool cp_extend(unsigned cp) {   /* 接在前一个字符后、属于同一字素的码点 */
    return (cp >= 0x300 && cp <= 0x36F) || (cp >= 0x1AB0 && cp <= 0x1AFF) || (cp >= 0x1DC0 && cp <= 0x1DFF) ||
           (cp >= 0x20D0 && cp <= 0x20FF) || (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0x1F3FB && cp <= 0x1F3FF) ||
           (cp >= 0xE0020 && cp <= 0xE007F);
}

/* 从 p 开始（到 end 为止）的一个近似字素的字节数：组合附加符号、变体选择符、肤色、ZWJ 连接、国旗（两个区域指示符） */
static int grapheme_len(const unsigned char *p, const unsigned char *end) {
    int l;
    unsigned first = decode(p, &l);
    const unsigned char *q = p + l;
    if (first >= 0x1F1E6 && first <= 0x1F1FF && q < end) {
        unsigned n = decode(q, &l);
        if (n >= 0x1F1E6 && n <= 0x1F1FF) return (int)(q + l - p);
    }
    while (q < end) {
        unsigned c = decode(q, &l);
        if (cp_extend(c)) { q += l; continue; }
        if (c == 0x200D && q + l < end) {   /* ZWJ：连同下一个字符 */
            q += l;
            decode(q, &l);
            q += l;
            continue;
        }
        break;
    }
    return (int)(q - p);
}

void comp_initials(const char *name, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!name) return;
    /* 每个词：raw 为词首；words 为去掉开头非字母数字后的位置（去完为空的词不计） */
    const unsigned char *words[2] = { NULL, NULL }, *raw[2] = { NULL, NULL };
    int nw = 0, nraw = 0;
    const unsigned char *p = (const unsigned char *)name;
    const unsigned char *ends[2] = { NULL, NULL };
    while (*p) {
        int sl;
        while (*p && (sl = space_len(p)) > 0) p += sl;
        if (!*p) break;
        const unsigned char *w = p;
        int l0;
        unsigned c0 = decode(p, &l0);
        bool note = (c0 == '(' || c0 == 0xff08) && nw > 0;   /* “（已注销）”这类括注不算名字的一部分 */
        while (*p && space_len(p) == 0) {
            int l;
            decode(p, &l);
            p += l;
        }
        if (note) continue;
        const unsigned char *q = w;
        while (q < p) {
            int l;
            if (!cp_skippable(decode(q, &l))) break;
            q += l;
        }
        if (nraw < 2) raw[nraw] = w;
        nraw++;
        if (q < p) {
            if (nw < 2) { words[nw] = q; ends[nw] = p; }
            nw++;
        }
    }
    const unsigned char **use = nw > 0 ? words : raw;
    int count = nw > 0 ? nw : nraw;
    if (count == 0) return;
    if (nw == 0) {   /* 回落到原词：重新记两个原词的结尾 */
        for (int i = 0; i < 2 && i < nraw; i++) {
            const unsigned char *e = raw[i];
            while (*e && space_len(e) == 0) e++;
            ends[i] = e;
        }
    }
    size_t k = 0;
    for (int i = 0; i < (count > 1 ? 2 : 1); i++) {
        /* 取一个字素；首码点转大写（与 Swift uppercased() 对常见文字一致） */
        int g = grapheme_len(use[i], ends[i]);
        int l;
        unsigned cp = decode(use[i], &l);
        char up[4];
        int ul = encode(cp_upper(cp), up);
        if (k + (size_t)ul + (size_t)(g - l) + 1 > cap) break;
        memcpy(out + k, up, (size_t)ul);
        memcpy(out + k + ul, use[i] + l, (size_t)(g - l));
        k += (size_t)ul + (size_t)(g - l);
    }
    out[k] = 0;
}

int comp_index_step(const bool *disabled, int n, int cur, int delta, bool wrap) {
    if (n <= 0 || delta == 0) return cur;
    int step = delta > 0 ? 1 : -1;
    int i = cur;
    for (int k = 0; k < n; k++) {
        i += step;
        if (i < 0 || i >= n) {
            if (!wrap) return cur;
            i = (i + n) % n;
        }
        if (!disabled || !disabled[i]) return i;
    }
    return cur;
}
