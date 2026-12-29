/* 纯函数：SHA-1、base64、WebSocket 帧头与握手响应校验。 */
#include <stdint.h>
#include <stdlib.h>

#include "../src/crypto.h"
#include "../src/utf8.h"
#include "wsframe.h"
#include "test.h"

static void hex(const uint8_t *p, size_t n, char *out) {
    static const char H[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = H[p[i] >> 4];
        out[i * 2 + 1] = H[p[i] & 15];
    }
    out[n * 2] = 0;
}

void test_sha1(void) {
    uint8_t d[20];
    char h[41];
    cc_sha1("", 0, d);
    hex(d, 20, h);
    CHECK_STR(h, "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    cc_sha1("abc", 3, d);
    hex(d, 20, h);
    CHECK_STR(h, "a9993e364706816aba3e25717850c26c9cd0d89d");
    const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"; /* 56 字节：填充跨两个块 */
    cc_sha1(m, strlen(m), d);
    hex(d, 20, h);
    CHECK_STR(h, "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    /* 一百万个 'a'（FIPS 180 测试向量） */
    char *big = malloc(1000000);
    memset(big, 'a', 1000000);
    cc_sha1(big, 1000000, d);
    free(big);
    hex(d, 20, h);
    CHECK_STR(h, "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

void test_base64(void) {
    char out[64];
    CHECK_INT(cc_base64_encode("", 0, out), 0);
    CHECK_STR(out, "");
    cc_base64_encode("f", 1, out);
    CHECK_STR(out, "Zg==");
    cc_base64_encode("fo", 2, out);
    CHECK_STR(out, "Zm8=");
    cc_base64_encode("foo", 3, out);
    CHECK_STR(out, "Zm9v");
    cc_base64_encode("foobar", 6, out);
    CHECK_STR(out, "Zm9vYmFy");
    const uint8_t bin[] = { 0xFB, 0xFF, 0xBF };
    cc_base64_encode(bin, 3, out);
    CHECK_STR(out, "+/+/");
}

void test_random(void) {
    uint8_t a[16] = { 0 }, b[16] = { 0 };
    CHECK_INT(cc_random_bytes(a, sizeof a), 0);
    CHECK_INT(cc_random_bytes(b, sizeof b), 0);
    CHECK(memcmp(a, b, sizeof a) != 0);
    char k1[25], k2[25];
    CHECK_INT(cc_ws_make_key(k1), 0);
    CHECK_INT(cc_ws_make_key(k2), 0);
    CHECK_INT(strlen(k1), 24);
    CHECK(strcmp(k1, k2) != 0);
}

void test_ws_accept(void) {
    char out[29];
    cc_ws_accept_for_key("dGhlIHNhbXBsZSBub25jZQ==", out); /* RFC 6455 第 1.3 节示例 */
    CHECK_STR(out, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
}

void test_ws_header_roundtrip(void) {
    static const uint64_t lens[] = { 0, 1, 125, 126, 127, 65535, 65536, 1u << 20 };
    const uint8_t mask[4] = { 1, 2, 3, 4 };
    for (size_t i = 0; i < sizeof lens / sizeof lens[0]; i++) {
        for (int masked = 0; masked < 2; masked++) {
            uint8_t h[14];
            size_t hl = cc_ws_write_header(h, CC_WS_BINARY, true, lens[i], masked ? mask : NULL);
            size_t want = (lens[i] <= 125 ? 2 : lens[i] <= 0xFFFF ? 4 : 10) + (masked ? 4 : 0);
            CHECK_INT(hl, want);
            cc_ws_frame f;
            CHECK_INT(cc_ws_parse_header(h, hl - 1, &f), 0); /* 少一个字节：数据不足 */
            CHECK_INT(cc_ws_parse_header(h, hl, &f), (int)hl);
            CHECK_INT(f.len, lens[i]);
            CHECK_INT(f.opcode, CC_WS_BINARY);
            CHECK(f.fin);
            CHECK_INT(f.masked, masked);
            if (masked) CHECK(memcmp(f.mask, mask, 4) == 0);
        }
    }
}

void test_ws_header_rejects(void) {
    cc_ws_frame f;
    const uint8_t rsv[] = { 0xC1, 0x00 };          /* RSV1 置位 */
    CHECK(cc_ws_parse_header(rsv, 2, &f) < 0);
    const uint8_t badop[] = { 0x83, 0x00 };        /* 保留操作码 3 */
    CHECK(cc_ws_parse_header(badop, 2, &f) < 0);
    const uint8_t frag_ping[] = { 0x09, 0x00 };    /* 控制帧不得分片 */
    CHECK(cc_ws_parse_header(frag_ping, 2, &f) < 0);
    const uint8_t long_ping[] = { 0x89, 0x7E, 0x00, 0x7E }; /* 控制帧超过 125 */
    CHECK(cc_ws_parse_header(long_ping, 4, &f) < 0);
    const uint8_t non_min[] = { 0x82, 0x7E, 0x00, 0x10 }; /* 16 字节却用 16 位长度 */
    CHECK(cc_ws_parse_header(non_min, 4, &f) < 0);
    const uint8_t huge[] = { 0x82, 0x7F, 0x80, 0, 0, 0, 0, 0, 0, 0 }; /* 最高位不为 0 */
    CHECK(cc_ws_parse_header(huge, 10, &f) < 0);
}

void test_ws_mask(void) {
    uint8_t data[10] = "abcdefghi";
    const uint8_t mask[4] = { 0x11, 0x22, 0x33, 0x44 };
    uint8_t copy[10];
    memcpy(copy, data, 10);
    cc_ws_apply_mask(data, 9, mask, 0);
    CHECK(memcmp(data, copy, 9) != 0);
    /* 分两段解掩码，offset 接续 */
    cc_ws_apply_mask(data, 3, mask, 0);
    cc_ws_apply_mask(data + 3, 6, mask, 3);
    CHECK(memcmp(data, copy, 9) == 0);
}

void test_utf8(void) {
    CHECK(cc_utf8_valid((const uint8_t *)"", 0));
    CHECK(cc_utf8_valid((const uint8_t *)"hola 你好 👋", strlen("hola 你好 👋")));
    CHECK(!cc_utf8_valid((const uint8_t *)"\xC0\xAF", 2));         /* 过长编码 */
    CHECK(!cc_utf8_valid((const uint8_t *)"\xED\xA0\x80", 3));     /* 代理区 */
    CHECK(!cc_utf8_valid((const uint8_t *)"\xF4\x90\x80\x80", 4)); /* 超过 U+10FFFF */
    CHECK(!cc_utf8_valid((const uint8_t *)"\xE4\xBD", 2));         /* 截断 */
    CHECK(!cc_utf8_valid((const uint8_t *)"\xFF", 1));
    char out[16];
    CHECK_INT(cc_utf8_safe_prefix((const uint8_t *)"ab你好", 8, 4, out), 2); /* 不截断“你” */
    CHECK_STR(out, "ab");
    CHECK_INT(cc_utf8_safe_prefix((const uint8_t *)"a\xFF" "b", 3, 10, out), 3);
    CHECK_STR(out, "a?b");
}

/* CRC-32 已知值（与 zip/PNG/zlib 一致） */
void test_crc32(void) {
    CHECK(cc_crc32(0, "", 0) == 0);
    CHECK(cc_crc32(0, "123456789", 9) == 0xCBF43926u);
    CHECK(cc_crc32(0, "The quick brown fox jumps over the lazy dog", 43) == 0x414FA339u);
    /* 分段计算与一次计算相同 */
    CHECK(cc_crc32(cc_crc32(0, "12345", 5), "6789", 4) == 0xCBF43926u);
}

void test_sha256(void) {
    struct {
        const char *in;
        const char *hex;
    } v[] = {
        { "", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" },
        { "abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" },
        { "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1" },
    };
    uint8_t d[32];
    char hex[65];
    for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) {
        cc_sha256(v[i].in, strlen(v[i].in), d);
        cc_hex_lower(d, 32, hex);
        CHECK_STR(hex, v[i].hex);
    }
    /* 一百万个 a（分 1000 段输入） */
    char a[1000];
    memset(a, 'a', sizeof a);
    cc_sha256_ctx c;
    cc_sha256_init(&c);
    for (int i = 0; i < 1000; i++) cc_sha256_update(&c, a, sizeof a);
    cc_sha256_final(&c, d);
    cc_hex_lower(d, 32, hex);
    CHECK_STR(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    /* 填充边界（期望值由 Python hashlib 生成：字节 i = (i*31+7) & 0xFF） */
    struct {
        int n;
        const char *hex;
    } b[] = {
        { 55, "8aa994584139d128848eeebc4e815639ba5ab6e6e39574195a63ac4f14f7c43b" },
        { 56, "ad574708f75c044c9b85de64cb568ee7711ff4f36448c6242f053ba8f6cc2b63" },
        { 63, "280ed3e8ff1df845b2e7dfe6ac6cee817bef20e783cc65abc41b818b4d2fe076" },
        { 64, "c6ab9724ade5b6a7a1edfffb12f3aa9181351355af8fd08c919952ad211339dd" },
        { 119, "3d610547d68216dedf7435a4fb6260353911f6b3fd3f18805ddb8be285d726fe" },
        { 120, "1f80156a804cb7862ad113e8200e9d74499723e7c7854d5f48776d3148e09656" },
        { 1000, "5097e7d587352f5097062ae679f37bda5802d9f875aba14c8cb4d1a188ada179" },
    };
    uint8_t buf[1000];
    for (int i = 0; i < 1000; i++) buf[i] = (uint8_t)((i * 31 + 7) & 0xFF);
    for (size_t i = 0; i < sizeof b / sizeof b[0]; i++) {
        cc_sha256(buf, (size_t)b[i].n, d);
        cc_hex_lower(d, 32, hex);
        CHECK_STR(hex, b[i].hex);
    }
    /* 任意切分与一次输入结果相同 */
    uint32_t x = 12345;
    for (int n = 0; n <= 300; n++) {
        uint8_t one[32], parts[32];
        cc_sha256(buf, (size_t)n, one);
        cc_sha256_init(&c);
        for (int off = 0; off < n;) {
            x = x * 1103515245u + 12345u;
            int take = (int)((x >> 16) % 70);
            if (take > n - off) take = n - off;
            cc_sha256_update(&c, buf + off, (size_t)take);
            off += take;
        }
        cc_sha256_final(&c, parts);
        CHECK(memcmp(one, parts, 32) == 0);
    }
}
