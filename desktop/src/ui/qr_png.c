#include "ui/qr_png.h"
#include "chatly_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <wchar.h>
#include <windows.h>
#endif

static uint32_t crc_table[256];
static bool crc_ready;
static uint32_t crc_update(uint32_t crc, const uint8_t *p, size_t n) {
    if (!crc_ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
        crc_ready = true;
    }
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = crc_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}
static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
/* 一个块：长度 + 类型 + 数据 + CRC（类型与数据一起算） */
static uint8_t *chunk(uint8_t *w, const char *type, const uint8_t *data, size_t n) {
    put32(w, (uint32_t)n);
    memcpy(w + 4, type, 4);
    if (n) memcpy(w + 8, data, n);
    put32(w + 8 + n, crc_update(0, w + 4, 4 + n));
    return w + 12 + n;
}

size_t ui_qr_png_encode(const uint8_t *mods, int n, int scale, uint8_t **out) {
    if (!mods || !out || n <= 0 || n > 300 || scale < 1 || scale > 32) return 0;
    *out = NULL;
    size_t side = (size_t)(n + 8) * (size_t)scale;
    size_t row_bytes = (side + 7) / 8;
    size_t raw_n = (row_bytes + 1) * side;   /* 每行前有 1 字节滤波类型 0 */
    uint8_t *raw = calloc(raw_n, 1);
    if (!raw) return 0;
    for (size_t y = 0; y < side; y++) {
        uint8_t *row = raw + y * (row_bytes + 1);
        row[0] = 0;
        memset(row + 1, 0xFF, row_bytes);   /* 全白（1 位灰度：1 = 白） */
        int my = (int)(y / (size_t)scale) - 4;
        if (my < 0 || my >= n) continue;
        for (size_t x = 0; x < side; x++) {
            int mx = (int)(x / (size_t)scale) - 4;
            if (mx >= 0 && mx < n && mods[my * n + mx]) row[1 + x / 8] &= (uint8_t)~(0x80u >> (x % 8));
        }
    }
    /* zlib：头 78 01，存储块（每块最多 65535 字节），末尾 Adler-32 */
    size_t nblk = (raw_n + 65534) / 65535;
    size_t z_n = 2 + raw_n + nblk * 5 + 4;
    uint8_t *z = malloc(z_n);
    if (!z) { free(raw); return 0; }
    size_t zp = 0;
    z[zp++] = 0x78;
    z[zp++] = 0x01;
    for (size_t off = 0; off < raw_n;) {
        size_t len = raw_n - off > 65535 ? 65535 : raw_n - off;
        z[zp++] = off + len == raw_n ? 1 : 0;
        z[zp++] = (uint8_t)len;
        z[zp++] = (uint8_t)(len >> 8);
        z[zp++] = (uint8_t)~len;
        z[zp++] = (uint8_t)(~len >> 8);
        memcpy(z + zp, raw + off, len);
        zp += len;
        off += len;
    }
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw_n; i++) {
        a = (a + raw[i]) % 65521;
        b = (b + a) % 65521;
    }
    put32(z + zp, (b << 16) | a);
    zp += 4;
    free(raw);
    size_t total = 8 + (12 + 13) + (12 + zp) + 12;
    uint8_t *png = malloc(total);
    if (!png) { free(z); return 0; }
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    memcpy(png, sig, 8);
    uint8_t ihdr[13];
    put32(ihdr, (uint32_t)side);
    put32(ihdr + 4, (uint32_t)side);
    ihdr[8] = 1;    /* 位深 1 */
    ihdr[9] = 0;    /* 灰度 */
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    uint8_t *w = png + 8;
    w = chunk(w, "IHDR", ihdr, 13);
    w = chunk(w, "IDAT", z, zp);
    w = chunk(w, "IEND", NULL, 0);
    free(z);
    *out = png;
    return (size_t)(w - png);
}

bool ui_qr_png_save(const char *text, const char *path) {
    if (!text || !path || !path[0]) return false;
    static uint8_t mods[CC_QR_MATRIX_MAX];
    int n = 0;
    if (cc_qr_matrix(text, mods, sizeof mods, &n) != 0 || n <= 0) return false;
    uint8_t *png = NULL;
    size_t len = ui_qr_png_encode(mods, n, 8, &png);
    if (!len) return false;
    FILE *f = NULL;
#ifdef _WIN32
    wchar_t wp[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wp, 1024) > 0) f = _wfopen(wp, L"wb");
#else
    f = fopen(path, "wb");
#endif
    bool ok = f && fwrite(png, 1, len, f) == len;
    if (f && fclose(f) != 0) ok = false;
    free(png);
    return ok;
}
