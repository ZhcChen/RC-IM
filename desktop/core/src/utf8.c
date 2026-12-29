#include "utf8.h"

/* 返回从 s[i] 开始的合法字符长度，非法返回 0 */
static size_t seq_len(const uint8_t *s, size_t n, size_t i) {
    uint8_t c = s[i];
    if (c < 0x80) return 1;
    size_t len;
    uint32_t cp, min;
    if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; min = 0x80; }
    else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; min = 0x800; }
    else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; min = 0x10000; }
    else return 0;
    if (i + len > n) return 0;
    for (size_t k = 1; k < len; k++) {
        if ((s[i + k] & 0xC0) != 0x80) return 0;
        cp = cp << 6 | (s[i + k] & 0x3F);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
    return len;
}

size_t cc_utf8_seq_len(const uint8_t *s, size_t n) { return n ? seq_len(s, n, 0) : 0; }

bool cc_utf8_valid(const uint8_t *s, size_t n) {
    for (size_t i = 0; i < n;) {
        size_t l = seq_len(s, n, i);
        if (!l) return false;
        i += l;
    }
    return true;
}

size_t cc_utf8_safe_prefix(const uint8_t *s, size_t n, size_t max, char *out) {
    size_t o = 0;
    for (size_t i = 0; i < n && o < max;) {
        size_t l = seq_len(s, n, i);
        if (!l) {
            out[o++] = '?';
            i++;
            continue;
        }
        if (o + l > max) break;
        for (size_t k = 0; k < l; k++) out[o++] = (char)s[i + k];
        i += l;
    }
    out[o] = 0;
    return o;
}

/* s 开头是 Swift CharacterSet.whitespacesAndNewlines 里的字符时返回其 UTF-8 字节数，否则 0（集合见 utf8.h） */
static size_t space_len(const unsigned char *s, size_t n) {
    if (n >= 1 && ((s[0] >= 0x09 && s[0] <= 0x0D) || s[0] == 0x20)) return 1;
    if (n >= 2 && s[0] == 0xC2 && (s[1] == 0x85 || s[1] == 0xA0)) return 2;
    if (n >= 3 && s[0] == 0xE1 && s[1] == 0x9A && s[2] == 0x80) return 3; /* U+1680 */
    if (n >= 3 && s[0] == 0xE2 && s[1] == 0x80 && ((s[2] >= 0x80 && s[2] <= 0x8B) || s[2] == 0xA8 || s[2] == 0xA9 || s[2] == 0xAF))
        return 3;                                                       /* U+2000–200B、2028、2029、202F */
    if (n >= 3 && s[0] == 0xE2 && s[1] == 0x81 && s[2] == 0x9F) return 3; /* U+205F */
    if (n >= 3 && s[0] == 0xE3 && s[1] == 0x80 && s[2] == 0x80) return 3; /* U+3000 */
    return 0;
}

size_t cc_utf8_trim_space(const char *str, size_t n, size_t *len) {
    const unsigned char *s = (const unsigned char *)str, *b = s, *e = s + n;
    for (size_t k; b < e && (k = space_len(b, (size_t)(e - b))) > 0;) b += k;
    const unsigned char *end = b; /* 最后一个非空白字符的结尾 */
    for (const unsigned char *p = b; p < e;) {
        size_t k = space_len(p, (size_t)(e - p));
        if (k) {
            p += k;
            continue;
        }
        size_t c = cc_utf8_seq_len(p, (size_t)(e - p));
        p += c ? c : 1;
        end = p;
    }
    *len = (size_t)(end - b);
    return (size_t)(b - s);
}

bool cc_utf8_line_preview(const char *s, size_t max, char *out) {
    out[0] = 0;
    if (!s) return false;
    const char *p = s;
    while (*p) {
        const char *e = p;
        while (*e && *e != '\n' && *e != '\r') e++;
        size_t len = 0;
        size_t off = cc_utf8_trim_space(p, (size_t)(e - p), &len);
        if (len) {
            cc_utf8_safe_prefix((const uint8_t *)p + off, len, max, out);
            return true;
        }
        p = *e ? e + 1 : e;
    }
    return false;
}
