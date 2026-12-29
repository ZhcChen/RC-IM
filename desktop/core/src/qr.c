/* 二维码编码（ISO/IEC 18004），说明见 qr.h。
 * 步骤：选版本 → 字节模式编码并填充 → 分块加 Reed–Solomon 纠错码并交织 → 画功能图形 → 之字形放入码字
 * → 逐个掩码计算罚分取最小 → 写格式信息。 */
#include "qr.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"

/* 每块纠错码字数、块数：[纠错级别 L M Q H][版本 1–40]（下标 0 不用） */
static const int8_t k_ecc_per_block[4][41] = {
    { -1, 7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28, 28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30 },
    { -1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26, 26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28 },
    { -1, 13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30, 28, 30, 30, 30, 30, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30 },
    { -1, 17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28, 30, 24, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30 },
};
static const int8_t k_blocks[4][41] = {
    { -1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8, 8, 9, 9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25 },
    { -1, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16, 17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49 },
    { -1, 1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8, 10, 12, 16, 12, 17, 16, 18, 21, 20, 23, 23, 25, 27, 29, 34, 34, 35, 38, 40, 43, 45, 48, 51, 53, 56, 59, 62, 65, 68 },
    { -1, 1, 1, 2, 4, 4, 4, 5, 6, 8, 8, 11, 11, 16, 16, 18, 16, 19, 21, 25, 25, 25, 34, 30, 32, 35, 37, 40, 42, 45, 48, 51, 54, 57, 60, 63, 66, 70, 74, 77, 81 },
};
/* 格式信息里的纠错级别编码：L=01 M=00 Q=11 H=10 */
static const int k_ecc_format[4] = { 1, 0, 3, 2 };

#define MAX_CODEWORDS 3706 /* 版本 40 的全部码字 */

/* 去掉功能图形后可放数据的模块数（含余数位） */
static int raw_modules(int v) {
    int r = (16 * v + 128) * v + 64;
    if (v >= 2) {
        int na = v / 7 + 2;
        r -= (25 * na - 10) * na - 55;
        if (v >= 7) r -= 36;
    }
    return r;
}

static int data_codewords(int v, int ecc) {
    return raw_modules(v) / 8 - k_ecc_per_block[ecc][v] * k_blocks[ecc][v];
}

/* ---------------------------------------------------------------- Reed–Solomon（GF(256)，本原多项式 0x11D） */

static uint8_t gf_mul(uint8_t a, uint8_t b) {
    unsigned r = 0;
    for (int i = 7; i >= 0; i--) {
        r = (r << 1) ^ ((r >> 7) * 0x11D);
        r ^= ((b >> i) & 1u) * a;
    }
    return (uint8_t)r;
}

/* 生成多项式（最高次项系数 1 省略），deg ≤ 30 */
static void rs_generator(int deg, uint8_t *gen) {
    memset(gen, 0, (size_t)deg);
    gen[deg - 1] = 1;
    uint8_t root = 1;
    for (int i = 0; i < deg; i++) {
        for (int j = 0; j < deg; j++) {
            gen[j] = gf_mul(gen[j], root);
            if (j + 1 < deg) gen[j] ^= gen[j + 1];
        }
        root = gf_mul(root, 0x02);
    }
}

static void rs_remainder(const uint8_t *data, int n, const uint8_t *gen, int deg, uint8_t *out) {
    memset(out, 0, (size_t)deg);
    for (int i = 0; i < n; i++) {
        uint8_t f = data[i] ^ out[0];
        memmove(out, out + 1, (size_t)deg - 1);
        out[deg - 1] = 0;
        for (int j = 0; j < deg; j++) out[j] ^= gf_mul(gen[j], f);
    }
}

/* ---------------------------------------------------------------- 画图 */

typedef struct {
    cc_qr *q;
    uint8_t func[CC_QR_MAX_SIZE * CC_QR_MAX_SIZE]; /* 1 = 功能模块（不放数据、不加掩码） */
} canvas;

static void put(canvas *c, int x, int y, int dark) {
    int s = c->q->size;
    c->q->modules[y * s + x] = (uint8_t)(dark ? 1 : 0);
    c->func[y * s + x] = 1;
}

static void finder(canvas *c, int cx, int cy) {
    int s = c->q->size;
    for (int dy = -4; dy <= 4; dy++)
        for (int dx = -4; dx <= 4; dx++) {
            int x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0 || x >= s || y >= s) continue;
            int d = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
            put(c, x, y, d != 2 && d != 4); /* 4 是分隔符（浅色） */
        }
}

static void alignment(canvas *c, int cx, int cy) {
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++) {
            int d = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
            put(c, cx + dx, cy + dy, d != 1);
        }
}

static int align_positions(int v, int *pos) {
    if (v == 1) return 0;
    int n = v / 7 + 2, size = 17 + 4 * v;
    int step = v == 32 ? 26 : (v * 4 + n * 2 + 1) / (n * 2 - 2) * 2;
    pos[0] = 6;
    for (int i = n - 1, p = size - 7; i >= 1; i--, p -= step) pos[i] = p;
    return n;
}

/* 格式信息（15 位，两份）与固定的深色模块 */
static void format_bits(canvas *c, int ecc, int mask) {
    int data = k_ecc_format[ecc] << 3 | mask, rem = data;
    for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    int bits = (data << 10 | rem) ^ 0x5412, s = c->q->size;
    for (int i = 0; i <= 5; i++) put(c, 8, i, (bits >> i) & 1);
    put(c, 8, 7, (bits >> 6) & 1);
    put(c, 8, 8, (bits >> 7) & 1);
    put(c, 7, 8, (bits >> 8) & 1);
    for (int i = 9; i < 15; i++) put(c, 14 - i, 8, (bits >> i) & 1);
    for (int i = 0; i < 8; i++) put(c, s - 1 - i, 8, (bits >> i) & 1);
    for (int i = 8; i < 15; i++) put(c, 8, s - 15 + i, (bits >> i) & 1);
    put(c, 8, s - 8, 1);
}

static void version_bits(canvas *c, int v) {
    if (v < 7) return;
    int rem = v;
    for (int i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
    long bits = (long)v << 12 | rem;
    int s = c->q->size;
    for (int i = 0; i < 18; i++) {
        int bit = (int)((bits >> i) & 1), a = s - 11 + i % 3, b = i / 3;
        put(c, a, b, bit);
        put(c, b, a, bit);
    }
}

static void function_patterns(canvas *c, int v, int ecc) {
    int s = c->q->size;
    for (int i = 0; i < s; i++) {
        put(c, 6, i, i % 2 == 0);
        put(c, i, 6, i % 2 == 0);
    }
    finder(c, 3, 3);
    finder(c, s - 4, 3);
    finder(c, 3, s - 4);
    int pos[7], n = align_positions(v, pos);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            bool corner = (i == 0 && j == 0) || (i == 0 && j == n - 1) || (i == n - 1 && j == 0);
            if (!corner) alignment(c, pos[i], pos[j]);
        }
    format_bits(c, ecc, 0); /* 先占位，选定掩码后重写 */
    version_bits(c, v);
}

/* 之字形放入码字：从右下角开始，两列一组，交替向上、向下，跳过第 6 列（竖向定时图形） */
static void place_codewords(canvas *c, const uint8_t *cw, int n) {
    int s = c->q->size;
    long i = 0, total = (long)n * 8;
    for (int right = s - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        bool up = ((right + 1) & 2) == 0;
        for (int vert = 0; vert < s; vert++)
            for (int j = 0; j < 2; j++) {
                int x = right - j, y = up ? s - 1 - vert : vert;
                if (c->func[y * s + x]) continue;
                int bit = 0;
                if (i < total) bit = (cw[i >> 3] >> (7 - (i & 7))) & 1;
                i++;
                c->q->modules[y * s + x] = (uint8_t)bit; /* 余数位为 0 */
            }
    }
}

static bool mask_bit(int m, int x, int y) {
    switch (m) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (x / 3 + y / 2) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

static void apply_mask(canvas *c, int m) {
    int s = c->q->size;
    for (int y = 0; y < s; y++)
        for (int x = 0; x < s; x++)
            if (!c->func[y * s + x] && mask_bit(m, x, y)) c->q->modules[y * s + x] ^= 1;
}

/* 规则 3：1:1:3:1:1 的深浅比例，一侧带 4 个浅色（符号外按浅色算） */
static int finder_like(const uint8_t *line, int s, int stride) {
    static const uint8_t pat[11] = { 1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0 };
    int hits = 0;
    for (int start = -4; start + 11 <= s + 4; start++) {
        bool fwd = true, rev = true;
        for (int k = 0; k < 11 && (fwd || rev); k++) {
            int p = start + k;
            int m = p >= 0 && p < s ? line[p * stride] : 0;
            if (m != pat[k]) fwd = false;
            if (m != pat[10 - k]) rev = false;
        }
        hits += fwd + rev;
    }
    return hits;
}

void cc_qr_penalty_parts(const cc_qr *q, long parts[4]) {
    int s = q->size;
    const uint8_t *m = q->modules;
    long p = 0;
    /* 规则 1：同色连续 5 个以上，3 + (长度 − 5) */
    for (int pass = 0; pass < 2; pass++)
        for (int a = 0; a < s; a++) {
            int run = 0, prev = -1;
            for (int b = 0; b < s; b++) {
                int v = pass ? m[b * s + a] : m[a * s + b];
                if (v == prev) {
                    run++;
                } else {
                    if (run >= 5) p += 3 + (run - 5);
                    run = 1;
                    prev = v;
                }
            }
            if (run >= 5) p += 3 + (run - 5);
        }
    parts[0] = p;
    p = 0;
    /* 规则 2：2×2 同色块，每个 3 */
    for (int y = 0; y + 1 < s; y++)
        for (int x = 0; x + 1 < s; x++) {
            int v = m[y * s + x];
            if (v == m[y * s + x + 1] && v == m[(y + 1) * s + x] && v == m[(y + 1) * s + x + 1]) p += 3;
        }
    parts[1] = p;
    p = 0;
    /* 规则 3：像定位图形的序列，每个 40 */
    for (int a = 0; a < s; a++) {
        p += 40L * finder_like(m + a * s, s, 1);
        p += 40L * finder_like(m + a, s, s);
    }
    parts[2] = p;
    /* 规则 4：深色比例偏离 50% 每 5% 加 10 */
    long dark = 0, total = (long)s * s;
    for (long i = 0; i < total; i++) dark += m[i];
    long k = (labs(dark * 20 - total * 10) + total - 1) / total - 1;
    parts[3] = k * 10;
}

static long penalty(const cc_qr *q) {
    long parts[4];
    cc_qr_penalty_parts(q, parts);
    return parts[0] + parts[1] + parts[2] + parts[3];
}

/* ---------------------------------------------------------------- 编码 */

typedef struct {
    uint8_t *buf;
    long bits;
} bitbuf;

static void put_bits(bitbuf *b, unsigned v, int n) {
    for (int i = n - 1; i >= 0; i--, b->bits++)
        if ((v >> i) & 1) b->buf[b->bits >> 3] |= (uint8_t)(0x80 >> (b->bits & 7));
}

int cc_qr_encode(const uint8_t *data, size_t len, int ecc, int mask, cc_qr *out) {
    if (!out || (!data && len) || ecc < CC_QR_ECC_L || ecc > CC_QR_ECC_H || mask < -1 || mask > 7) return CC_ERR_INVALID;
    int v = 1;
    for (; v <= 40; v++) {
        long cc_bits = v <= 9 ? 8 : 16;
        if (len <= (v <= 9 ? 0xFFu : 0xFFFFu) && 4 + cc_bits + 8L * (long)len <= data_codewords(v, ecc) * 8L) break;
    }
    if (v > 40) return CC_ERR_TOO_BIG;

    int ndata = data_codewords(v, ecc), nraw = raw_modules(v) / 8;
    int nblocks = k_blocks[ecc][v], eccn = k_ecc_per_block[ecc][v];
    uint8_t *dc = calloc(1, MAX_CODEWORDS), *all = calloc(1, MAX_CODEWORDS);
    canvas *c = calloc(1, sizeof *c);
    if (!dc || !all || !c) {
        free(dc);
        free(all);
        free(c);
        return CC_ERR_NOMEM;
    }
    /* 数据位：模式 0100、长度、内容、最多 4 位终止符、补齐到字节、0xEC 0x11 交替填充 */
    bitbuf b = { dc, 0 };
    put_bits(&b, 4, 4);
    put_bits(&b, (unsigned)len, v <= 9 ? 8 : 16);
    for (size_t i = 0; i < len; i++) put_bits(&b, data[i], 8);
    long cap = ndata * 8L;
    long term = cap - b.bits < 4 ? cap - b.bits : 4;
    b.bits += term;
    b.bits = (b.bits + 7) & ~7L;
    for (uint8_t pad = 0xEC; b.bits < cap; pad ^= 0xEC ^ 0x11) put_bits(&b, pad, 8);

    /* 分块：前 nshort 块的数据码字少 1 个；每块加纠错码，再按列交织 */
    int nshort = nblocks - nraw % nblocks, short_len = nraw / nblocks; /* 含纠错码 */
    uint8_t gen[30], ecbuf[30];
    rs_generator(eccn, gen);
    static const int k_maxblk = 81;
    int off[81];
    uint8_t *ecs = calloc((size_t)k_maxblk, 30);
    if (!ecs) {
        free(dc);
        free(all);
        free(c);
        return CC_ERR_NOMEM;
    }
    for (int i = 0, k = 0; i < nblocks; i++) {
        int dn = short_len - eccn + (i < nshort ? 0 : 1);
        off[i] = k;
        rs_remainder(dc + k, dn, gen, eccn, ecbuf);
        memcpy(ecs + i * 30, ecbuf, (size_t)eccn);
        k += dn;
    }
    int n = 0;
    for (int j = 0; j <= short_len - eccn; j++)
        for (int i = 0; i < nblocks; i++) {
            int dn = short_len - eccn + (i < nshort ? 0 : 1);
            if (j < dn) all[n++] = dc[off[i] + j];
        }
    for (int j = 0; j < eccn; j++)
        for (int i = 0; i < nblocks; i++) all[n++] = ecs[i * 30 + j];
    free(ecs);
    free(dc);

    memset(out, 0, sizeof *out);
    out->version = v;
    out->size = 17 + 4 * v;
    out->ecc = ecc;
    c->q = out;
    function_patterns(c, v, ecc);
    place_codewords(c, all, n);
    free(all);

    int best = mask;
    if (best < 0) {
        long best_p = 0;
        for (int m = 0; m < 8; m++) {
            apply_mask(c, m);
            format_bits(c, ecc, m);
            long p = penalty(out);
            if (best < 0 || p < best_p) {
                best = m;
                best_p = p;
            }
            apply_mask(c, m); /* 掩码是异或，再做一次就还原 */
        }
    }
    apply_mask(c, best);
    format_bits(c, ecc, best);
    out->mask = best;
    free(c);
    return 0;
}
