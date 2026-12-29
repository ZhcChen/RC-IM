/* 纯 C99 RFC 1952 (GZIP) + RFC 1951 (DEFLATE) 流式解压（零外部依赖）。 */
#include "gunzip.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"
#include "crypto.h"
#include "fileio.h"

#define GZ_IN_BUF 32768u
#define GZ_WIN_SIZE 32768u
#define GZ_WIN_MASK (GZ_WIN_SIZE - 1u)
#define MAXBITS 15
#define MAXLCODES 288
#define MAXDCODES 30
#define FIXLCODES 288

typedef struct {
    cc_file *in_f;
    uint64_t in_off;
    uint64_t in_size;
    uint8_t in_buf[GZ_IN_BUF];
    size_t in_pos, in_len;

    uint32_t bitbuf;
    int bitcnt;

    cc_file *out_f;
    uint64_t out_off;
    uint8_t win[GZ_WIN_SIZE];
    size_t win_pos;
    uint32_t crc;
    uint32_t out_isize;
} gz_state;

typedef struct {
    int16_t count[MAXBITS + 1];
    int16_t symbol[MAXLCODES];
} huff_tbl;

static int set_err(char *err, size_t cap, const char *msg, int code) {
    if (err && cap) snprintf(err, cap, "%s", msg ? msg : "gunzip error");
    return code;
}

static int gz_refill(gz_state *s) {
    if (s->in_off >= s->in_size) return 0;
    uint64_t rem = s->in_size - s->in_off;
    size_t want = rem > GZ_IN_BUF ? GZ_IN_BUF : (size_t)rem;
    if (cc_file_read_at(s->in_f, s->in_off, s->in_buf, want) != 0) return -1;
    s->in_off += want;
    s->in_pos = 0;
    s->in_len = want;
    return (int)want;
}

static int gz_read_byte(gz_state *s) {
    if (s->in_pos >= s->in_len) {
        int got = gz_refill(s);
        if (got <= 0) return -1;
    }
    return (int)s->in_buf[s->in_pos++];
}

static int gz_bits(gz_state *s, int need) {
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        int b = gz_read_byte(s);
        if (b < 0) return -1;
        val |= ((uint32_t)b) << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = val >> need;
    s->bitcnt -= need;
    return (int)(val & ((1u << need) - 1u));
}

static int gz_flush_win(gz_state *s) {
    if (s->win_pos == 0) return 0;
    if (cc_file_write_at(s->out_f, s->out_off, s->win, s->win_pos) != 0) return CC_ERR_IO;
    s->crc = cc_crc32(s->crc, s->win, s->win_pos);
    s->out_off += s->win_pos;
    s->out_isize += (uint32_t)s->win_pos;
    s->win_pos = 0;
    return 0;
}

static int gz_emit(gz_state *s, uint8_t b) {
    s->win[s->win_pos++] = b;
    if (s->win_pos == GZ_WIN_SIZE) return gz_flush_win(s);
    return 0;
}

static int huff_build(huff_tbl *h, const int16_t *lengths, int n) {
    int16_t offs[MAXBITS + 1];
    for (int i = 0; i <= MAXBITS; i++) h->count[i] = 0;
    for (int i = 0; i < n; i++) {
        if (lengths[i] < 0 || lengths[i] > MAXBITS) return -1;
        h->count[lengths[i]]++;
    }
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len <= MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1; /* over-subscribed */
    }
    offs[1] = 0;
    for (int len = 1; len < MAXBITS; len++) offs[len + 1] = (int16_t)(offs[len] + h->count[len]);
    for (int sym = 0; sym < n; sym++) {
        if (lengths[sym] != 0) h->symbol[offs[lengths[sym]]++] = (int16_t)sym;
    }
    return left; /* 0 = complete, >0 = incomplete (allowed for single-symbol distance trees) */
}

static int huff_decode(gz_state *s, const huff_tbl *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAXBITS; len++) {
        int bit = gz_bits(s, 1);
        if (bit < 0) return -1;
        code |= bit;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static int inflate_codes(gz_state *s, const huff_tbl *lencode, const huff_tbl *distcode) {
    static const int16_t lens[29] = { 3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const int16_t lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                      2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const int16_t dists[30] = { 1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                       33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                       1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static const int16_t dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                      6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
    for (;;) {
        int sym = huff_decode(s, lencode);
        if (sym < 0) return CC_ERR_CORRUPT;
        if (sym < 256) {
            int rc = gz_emit(s, (uint8_t)sym);
            if (rc != 0) return rc;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return CC_ERR_CORRUPT;
            int extra = lext[sym] ? gz_bits(s, lext[sym]) : 0;
            if (extra < 0) return CC_ERR_CORRUPT;
            int len = lens[sym] + extra;
            int dsym = huff_decode(s, distcode);
            if (dsym < 0 || dsym >= 30) return CC_ERR_CORRUPT;
            int dextra = dext[dsym] ? gz_bits(s, dext[dsym]) : 0;
            if (dextra < 0) return CC_ERR_CORRUPT;
            uint32_t dist = (uint32_t)(dists[dsym] + dextra);
            if (dist == 0 || dist > GZ_WIN_SIZE || (uint64_t)dist > s->out_off + s->win_pos) return CC_ERR_CORRUPT;
            for (int k = 0; k < len; k++) {
                size_t src_idx = (s->win_pos - dist) & GZ_WIN_MASK;
                uint8_t b = s->win[src_idx];
                int rc = gz_emit(s, b);
                if (rc != 0) return rc;
            }
        }
    }
}

static int inflate_stored(gz_state *s) {
    s->bitbuf = 0;
    s->bitcnt = 0;
    int b0 = gz_read_byte(s), b1 = gz_read_byte(s), b2 = gz_read_byte(s), b3 = gz_read_byte(s);
    if (b0 < 0 || b1 < 0 || b2 < 0 || b3 < 0) return CC_ERR_CORRUPT;
    uint16_t len = (uint16_t)(b0 | (b1 << 8));
    uint16_t nlen = (uint16_t)(b2 | (b3 << 8));
    if ((uint16_t)(~len) != nlen) return CC_ERR_CORRUPT;
    for (uint32_t i = 0; i < len; i++) {
        int b = gz_read_byte(s);
        if (b < 0) return CC_ERR_CORRUPT;
        int rc = gz_emit(s, (uint8_t)b);
        if (rc != 0) return rc;
    }
    return 0;
}

static int inflate_fixed(gz_state *s) {
    huff_tbl lencode, distcode;
    int16_t lengths[FIXLCODES];
    int sym = 0;
    for (; sym < 144; sym++) lengths[sym] = 8;
    for (; sym < 256; sym++) lengths[sym] = 9;
    for (; sym < 280; sym++) lengths[sym] = 7;
    for (; sym < FIXLCODES; sym++) lengths[sym] = 8;
    if (huff_build(&lencode, lengths, FIXLCODES) < 0) return CC_ERR_CORRUPT;
    for (sym = 0; sym < MAXDCODES; sym++) lengths[sym] = 5;
    if (huff_build(&distcode, lengths, MAXDCODES) < 0) return CC_ERR_CORRUPT;
    return inflate_codes(s, &lencode, &distcode);
}

static int inflate_dynamic(gz_state *s) {
    static const int16_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    int nlen = gz_bits(s, 5);
    int ndist = gz_bits(s, 5);
    int ncode = gz_bits(s, 4);
    if (nlen < 0 || ndist < 0 || ncode < 0) return CC_ERR_CORRUPT;
    nlen += 257;
    ndist += 1;
    ncode += 4;
    if (nlen > MAXLCODES || ndist > MAXDCODES) return CC_ERR_CORRUPT;

    int16_t lengths[MAXLCODES + MAXDCODES];
    memset(lengths, 0, sizeof lengths);
    for (int i = 0; i < ncode; i++) {
        int v = gz_bits(s, 3);
        if (v < 0) return CC_ERR_CORRUPT;
        lengths[order[i]] = (int16_t)v;
    }
    huff_tbl lencode, distcode;
    if (huff_build(&lencode, lengths, 19) != 0) return CC_ERR_CORRUPT;

    int index = 0;
    while (index < nlen + ndist) {
        int sym = huff_decode(s, &lencode);
        if (sym < 0) return CC_ERR_CORRUPT;
        if (sym < 16) {
            lengths[index++] = (int16_t)sym;
        } else {
            int len = 0, rep = 0;
            if (sym == 16) {
                if (index == 0) return CC_ERR_CORRUPT;
                len = lengths[index - 1];
                int ex = gz_bits(s, 2);
                if (ex < 0) return CC_ERR_CORRUPT;
                rep = 3 + ex;
            } else if (sym == 17) {
                int ex = gz_bits(s, 3);
                if (ex < 0) return CC_ERR_CORRUPT;
                rep = 3 + ex;
            } else if (sym == 18) {
                int ex = gz_bits(s, 7);
                if (ex < 0) return CC_ERR_CORRUPT;
                rep = 11 + ex;
            } else {
                return CC_ERR_CORRUPT;
            }
            if (index + rep > nlen + ndist) return CC_ERR_CORRUPT;
            while (rep--) lengths[index++] = (int16_t)len;
        }
    }
    if (lengths[256] == 0) return CC_ERR_CORRUPT;
    int lrc = huff_build(&lencode, lengths, nlen);
    if (lrc < 0 || (lrc > 0 && nlen - lencode.count[0] != 1)) return CC_ERR_CORRUPT;
    int drc = huff_build(&distcode, lengths + nlen, ndist);
    if (drc < 0 || (drc > 0 && ndist - distcode.count[0] != 1)) return CC_ERR_CORRUPT;
    return inflate_codes(s, &lencode, &distcode);
}

static int parse_gzip_header(gz_state *s) {
    int id1 = gz_read_byte(s), id2 = gz_read_byte(s), cm = gz_read_byte(s), flg = gz_read_byte(s);
    if (id1 != 0x1f || id2 != 0x8b || cm != 8 || flg < 0 || (flg & 0xe0) != 0) return CC_ERR_CORRUPT;
    for (int i = 0; i < 6; i++)
        if (gz_read_byte(s) < 0) return CC_ERR_CORRUPT; /* MTIME + XFL + OS */
    if (flg & 0x04) {                                   /* FEXTRA */
        int x0 = gz_read_byte(s), x1 = gz_read_byte(s);
        if (x0 < 0 || x1 < 0) return CC_ERR_CORRUPT;
        int xlen = x0 | (x1 << 8);
        for (int i = 0; i < xlen; i++)
            if (gz_read_byte(s) < 0) return CC_ERR_CORRUPT;
    }
    if (flg & 0x08) { /* FNAME */
        int c;
        do {
            c = gz_read_byte(s);
            if (c < 0) return CC_ERR_CORRUPT;
        } while (c != 0);
    }
    if (flg & 0x10) { /* FCOMMENT */
        int c;
        do {
            c = gz_read_byte(s);
            if (c < 0) return CC_ERR_CORRUPT;
        } while (c != 0);
    }
    if (flg & 0x02) { /* FHCRC */
        if (gz_read_byte(s) < 0 || gz_read_byte(s) < 0) return CC_ERR_CORRUPT;
    }
    return 0;
}

int cc_gunzip_file(const char *gz_path, const char *out_path, char *err, size_t errcap) {
    if (!gz_path || !out_path) return set_err(err, errcap, "invalid gunzip path", CC_ERR_INVALID);
    gz_state *s = calloc(1, sizeof *s);
    if (!s) return set_err(err, errcap, "out of memory", CC_ERR_NOMEM);

    int rc = cc_file_open_read(gz_path, &s->in_f);
    if (rc != 0) {
        free(s);
        return set_err(err, errcap, "cannot open gzip file", rc);
    }
    if (cc_file_size(s->in_f, &s->in_size) != 0) {
        cc_file_close(s->in_f);
        free(s);
        return set_err(err, errcap, "cannot stat gzip file", CC_ERR_IO);
    }
    cc_path_remove(out_path);
    rc = cc_file_open(out_path, &s->out_f);
    if (rc != 0) {
        cc_file_close(s->in_f);
        free(s);
        return set_err(err, errcap, "cannot create output file", rc);
    }

    rc = parse_gzip_header(s);
    if (rc != 0) {
        set_err(err, errcap, "invalid gzip header", rc);
        goto done;
    }

    int last = 0;
    while (!last) {
        last = gz_bits(s, 1);
        int type = gz_bits(s, 2);
        if (last < 0 || type < 0) {
            rc = set_err(err, errcap, "truncated deflate stream", CC_ERR_CORRUPT);
            goto done;
        }
        if (type == 0) rc = inflate_stored(s);
        else if (type == 1) rc = inflate_fixed(s);
        else if (type == 2) rc = inflate_dynamic(s);
        else rc = CC_ERR_CORRUPT;
        if (rc != 0) {
            set_err(err, errcap, rc == CC_ERR_IO ? "disk write error" : "corrupt deflate stream", rc);
            goto done;
        }
    }
    rc = gz_flush_win(s);
    if (rc != 0) {
        set_err(err, errcap, "disk write error", rc);
        goto done;
    }

    /* 字节对齐并校验 8 字节 gzip trailer（CRC-32 + ISIZE） */
    int drop = s->bitcnt & 7;
    if (drop > 0) {
        s->bitbuf >>= drop;
        s->bitcnt -= drop;
    }
    uint8_t trailer[8];
    for (int i = 0; i < 8; i++) {
        int b;
        if (s->bitcnt >= 8) {
            b = (int)(s->bitbuf & 0xffu);
            s->bitbuf >>= 8;
            s->bitcnt -= 8;
        } else {
            b = gz_read_byte(s);
        }
        if (b < 0) {
            rc = set_err(err, errcap, "truncated gzip trailer", CC_ERR_CORRUPT);
            goto done;
        }
        trailer[i] = (uint8_t)b;
    }
    uint32_t want_crc = (uint32_t)trailer[0] | ((uint32_t)trailer[1] << 8) |
                        ((uint32_t)trailer[2] << 16) | ((uint32_t)trailer[3] << 24);
    uint32_t want_size = (uint32_t)trailer[4] | ((uint32_t)trailer[5] << 8) |
                         ((uint32_t)trailer[6] << 16) | ((uint32_t)trailer[7] << 24);
    if (want_crc != s->crc || want_size != s->out_isize) {
        rc = set_err(err, errcap, "gzip checksum mismatch", CC_ERR_CORRUPT);
        goto done;
    }
    cc_file_sync(s->out_f);

done:
    cc_file_close(s->out_f);
    cc_file_close(s->in_f);
    if (rc != 0) cc_path_remove(out_path);
    free(s);
    return rc;
}
