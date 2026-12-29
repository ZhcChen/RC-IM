/* @提及的 Unicode 规则，见 unicode_mention.h。表在 unicode_mention_data.c（生成）。 */
#include <string.h>

#include "unicode_mention.h"

static bool in_ranges(const uint32_t (*r)[2], int n, uint32_t cp) {
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (cp < r[mid][0]) hi = mid - 1;
        else if (cp > r[mid][1]) lo = mid + 1;
        else return true;
    }
    return false;
}

bool um_mention_char(uint32_t cp) {
    if (cp < 0x80) return (cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || cp == '_' || cp == '-';
    return in_ranges(um_alnum, um_alnum_N, cp);
}

uint32_t um_decode(const char *s, int n, int *len) {
    const unsigned char *u = (const unsigned char *)s;
    *len = 1;
    if (n <= 0) return 0xFFFFFFFFu;
    if (u[0] < 0x80) return u[0];
    int k = u[0] >= 0xF0 && u[0] < 0xF8 ? 4 : u[0] >= 0xE0 && u[0] < 0xF0 ? 3 : u[0] >= 0xC2 && u[0] < 0xE0 ? 2 : 0;
    if (k == 0 || k > n) return 0xFFFFFFFFu;
    uint32_t cp = k == 2 ? (u[0] & 0x1Fu) : k == 3 ? (u[0] & 0x0Fu) : (u[0] & 0x07u);
    for (int i = 1; i < k; i++) {
        if ((u[i] & 0xC0) != 0x80) return 0xFFFFFFFFu;
        cp = (cp << 6) | (u[i] & 0x3Fu);
    }
    if ((k == 3 && cp < 0x800) || (k == 4 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF)) return 0xFFFFFFFFu;
    *len = k;
    return cp;
}

int um_token_len(const char *s, int n) {
    int i = 0, len;
    while (i < n) {
        uint32_t c = um_decode(s + i, n - i, &len);
        if (c == 0xFFFFFFFFu || !um_mention_char(c)) break;
        i += len;
    }
    return i;
}

bool um_token_ok(const char *s) {
    if (!s || !s[0]) return false;
    int n = (int)strlen(s);
    return um_token_len(s, n) == n;
}

static uint32_t lower1(uint32_t cp) {
    int lo = 0, hi = um_lower1_N - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (cp < um_lower1[mid][0]) hi = mid - 1;
        else if (cp > um_lower1[mid][0]) lo = mid + 1;
        else return um_lower1[mid][1];
    }
    return cp;
}

int um_lower(const char *s, int n, uint32_t *out, int cap) {
    int k = 0, len;
    uint32_t cps[512];   /* 先解码（词尾 Σ 要看前后） */
    for (int i = 0; i < n; i += len) {
        uint32_t c = um_decode(s + i, n - i, &len);
        if (c == 0xFFFFFFFFu || k >= 512) return -1;
        cps[k++] = c;
    }
    int m = 0;
    for (int i = 0; i < k; i++) {
        uint32_t c = cps[i];
        if (c == 0x3A3) {   /* Σ：前面有大小写字母、后面没有 → 词尾 ς（同 Rust；大小写忽略符按没有处理） */
            bool before = i > 0 && in_ranges(um_cased, um_cased_N, cps[i - 1]);
            bool after = i + 1 < k && in_ranges(um_cased, um_cased_N, cps[i + 1]);
            if (m >= cap) return -1;
            out[m++] = before && !after ? 0x3C2 : 0x3C3;
            continue;
        }
        const um_multi *mu = NULL;
        for (int q = 0; q < um_lower_multi_N; q++)
            if (um_lower_multi[q].cp == c) mu = &um_lower_multi[q];
        if (mu) {
            if (m + mu->n > cap) return -1;
            for (int q = 0; q < mu->n; q++) out[m++] = mu->to[q];
        } else {
            if (m >= cap) return -1;
            out[m++] = lower1(c);
        }
    }
    return m;
}

bool um_name_matches(const char *tok, int ntok, const char *name) {
    if (!tok || ntok <= 0 || !name) return false;
    int a = 0, e = (int)strlen(name), len;
    while (a < e) {   /* trim：Unicode 空白 */
        uint32_t c = um_decode(name + a, e - a, &len);
        if (c == 0xFFFFFFFFu || !in_ranges(um_space, um_space_N, c)) break;
        a += len;
    }
    while (e > a) {
        int st = e - 1;
        while (st > a && ((unsigned char)name[st] & 0xC0) == 0x80) st--;
        uint32_t c = um_decode(name + st, e - st, &len);
        if (c == 0xFFFFFFFFu || !in_ranges(um_space, um_space_N, c)) break;
        e = st;
    }
    while (a < e && name[a] == '@') a++;   /* trim_matches('@')，两端 */
    while (e > a && name[e - 1] == '@') e--;
    uint32_t x[512], y[512];
    int nx = um_lower(tok, ntok, x, 512), ny = um_lower(name + a, e - a, y, 512);
    if (nx <= 0 || nx != ny) return false;
    return memcmp(x, y, sizeof(uint32_t) * (size_t)nx) == 0;
}
