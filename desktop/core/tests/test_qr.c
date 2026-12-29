/* 二维码编码（022 T074）：
 * - 与 CoreImage CIQRCodeGenerator 逐模块一致（20 组夹具，矩阵按行优先 0/1 串取 SHA-1；夹具由
 *   .claude/scratch 里的 Swift 程序调用系统 CoreImage 生成，是独立的参考实现）；
 * - 格式信息与版本信息的已知常量、各级别的容量边界、版本切换边界、固定掩码、参数校验。
 * 另在本机用 Vision 对 94 组随机内容解码全部还原（见 docs/reviews 的 T074 二维码一节），不在单测里跑。 */
#include <stdint.h>
#include <stdlib.h>
#include "../include/chatly_core.h"
#include "../src/crypto.h"
#include "../src/qr.h"
#include "test.h"

static void sha1_hex(const cc_qr *q, char out[41]) {
    size_t n = (size_t)q->size * (size_t)q->size;
    char *s = malloc(n);
    for (size_t i = 0; i < n; i++) s[i] = (char)('0' + q->modules[i]);
    uint8_t h[20];
    cc_sha1(s, n, h);
    for (int i = 0; i < 20; i++) snprintf(out + i * 2, 3, "%02x", h[i]);
    free(s);
}

static char *repeat(char c, size_t n) {
    char *s = malloc(n + 1);
    memset(s, c, n);
    s[n] = 0;
    return s;
}

void test_qr_coreimage_fixtures(void) {
    static const struct {
        const char *label;
        int ecc, size, mask;
        const char *sha1;
    } fx[] = {
        { "hello", 0, 21, 7, "fc988deae5afad3a6143be9381d38a1ffb74c717" },
        { "hello", 1, 21, 0, "672482688f141f163a5120e38187b6cab6b25380" },
        { "hello", 2, 21, 0, "09f1f644e63a3d157205ec3248bc6bfc89d144f2" },
        { "hello", 3, 21, 6, "a198ffd8742f3f4bedd7a25bf7ee2119ed73d3f5" },
        { "zh", 0, 21, 0, "9af44f21bf8e26e84d251e3beddc1f7bd22165f6" },
        { "zh", 1, 25, 1, "68150c45ecb6f029a8ef23810ed06d37361079e9" },
        { "zh", 2, 25, 0, "3cc3e1f006f0fb878bead06958f62bed9ca1e396" },
        { "zh", 3, 29, 7, "bcfe4d307da9e8b8b9720dbf00d5eb4c79e7d19d" },
        { "empty", 1, 21, 3, "c5e7bd8a79b554386746559d740d197ec9e0299b" },
        { "empty", 2, 21, 0, "b127abc96c22ab5845e5341fdac31aabfe76388b" },
        { "empty", 3, 21, 6, "f9838755b18837ce9b56970aa2802d98ce9c101a" },
        { "x271", 0, 57, 0, "ee5f073ee5b029c691a95abd80a9c6a2779e2a56" },
        { "x271", 1, 65, 0, "4e4e4c4b7d45fe0882354c1c7b79b7b0ccbd12a5" },
        { "x271", 2, 77, 0, "d0659ed2b8872873064ad2179090822d50cca799" },
        { "y1000", 0, 105, 1, "a85b83d109f5fe5f55c0434fcd4c0cce1a6c4d85" },
        { "y1000", 1, 121, 4, "c4855a68c4609f3f4c1bd70dfbbab691c34433d8" },
        { "y1000", 2, 141, 1, "1d5e035a9be8316aca754d3eec009936a80c5d33" },
        { "y1000", 3, 161, 1, "abc4068d0c3a3b2901442d0ecee3ec3b066e4f4f" },
        { "z2331", 0, 161, 1, "d88c268d0f7b4b1f8c0b63d420edee1d1e8a058e" },
        { "z2331", 1, 177, 1, "e9666650d3f2b97b7c558c43890c79ba39367b90" },
        /* 版本 32：对齐图形间距是特例（26） */
        { "w1900", 0, 145, 4, "f1c84c7530c368830575f52b9850549ccd8f1d62" },
        { "w1500", 1, 145, 4, "0e9e6f79bef2de8ab4189ded43c942d05ff64822" },
    };
    cc_qr *q = malloc(sizeof *q);
    for (size_t i = 0; i < sizeof fx / sizeof *fx; i++) {
        const char *t = "hello";
        char *owned = NULL;
        if (strcmp(fx[i].label, "zh") == 0) t = "你好，世界";
        else if (strcmp(fx[i].label, "empty") == 0) t = "";
        else if (strcmp(fx[i].label, "x271") == 0) t = owned = repeat('x', 271);
        else if (strcmp(fx[i].label, "y1000") == 0) t = owned = repeat('y', 1000);
        else if (strcmp(fx[i].label, "z2331") == 0) t = owned = repeat('z', 2331);
        else if (strcmp(fx[i].label, "w1900") == 0) t = owned = repeat('w', 1900);
        else if (strcmp(fx[i].label, "w1500") == 0) t = owned = repeat('w', 1500);
        CHECK_INT(cc_qr_encode((const uint8_t *)t, strlen(t), fx[i].ecc, -1, q), 0);
        char h[41];
        sha1_hex(q, h);
        if (q->size != fx[i].size || q->mask != fx[i].mask || strcmp(h, fx[i].sha1) != 0)
            fprintf(stderr, "    夹具 %s/%d：size=%d mask=%d sha1=%s\n", fx[i].label, fx[i].ecc, q->size, q->mask, h);
        CHECK_INT(q->size, fx[i].size);
        CHECK_INT(q->version, (fx[i].size - 17) / 4);
        CHECK_INT(q->mask, fx[i].mask);
        CHECK_STR(h, fx[i].sha1);
        free(owned);
    }
    free(q);
}

/* 读回第一份格式信息（15 位，位 i 的位置与 qr.c 的 format_bits 相同） */
static int read_format(const cc_qr *q, int copy) {
    int bits = 0, s = q->size;
    for (int i = 0; i < 15; i++) {
        int x, y;
        if (copy == 0) {
            if (i <= 5) x = 8, y = i;
            else if (i == 6) x = 8, y = 7;
            else if (i == 7) x = 8, y = 8;
            else if (i == 8) x = 7, y = 8;
            else x = 14 - i, y = 8;
        } else {
            if (i < 8) x = s - 1 - i, y = 8;
            else x = 8, y = s - 15 + i;
        }
        bits |= cc_qr_get(q, x, y) << i;
    }
    return bits;
}

void test_qr_structure(void) {
    cc_qr *q = malloc(sizeof *q);
    const uint8_t msg[] = "chatly";
    /* 格式信息：两份一致；BCH 校验成立；已知常量 M/掩码 0 = 0x5412、L/掩码 0 = 0x77C4 */
    for (int ecc = 0; ecc < 4; ecc++)
        for (int m = 0; m < 8; m++) {
            CHECK_INT(cc_qr_encode(msg, 6, ecc, m, q), 0);
            CHECK_INT(q->mask, m);
            CHECK_INT(q->ecc, ecc);
            int f = read_format(q, 0);
            CHECK_INT(f, read_format(q, 1));
            int raw = f ^ 0x5412, data = raw >> 10, rem = data;
            for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
            CHECK_INT(raw & 0x3FF, rem & 0x3FF);
            static const int fmt_ecc[4] = { 1, 0, 3, 2 };
            CHECK_INT(data, fmt_ecc[ecc] << 3 | m);
            CHECK_INT(cc_qr_get(q, 8, q->size - 8), 1); /* 固定的深色模块 */
        }
    CHECK_INT(cc_qr_encode(msg, 6, CC_QR_ECC_M, 0, q), 0);
    CHECK_INT(read_format(q, 0), 0x5412);
    CHECK_INT(cc_qr_encode(msg, 6, CC_QR_ECC_L, 0, q), 0);
    CHECK_INT(read_format(q, 0), 0x77C4);

    /* 定位图形、定时图形 */
    for (int i = 0; i < 7; i++) {
        CHECK_INT(cc_qr_get(q, i, 0), 1);
        CHECK_INT(cc_qr_get(q, q->size - 1 - i, 6), 1);
        CHECK_INT(cc_qr_get(q, 0, q->size - 1 - i), 1);
    }
    CHECK_INT(cc_qr_get(q, 7, 0), 0); /* 分隔符 */
    CHECK_INT(cc_qr_get(q, 2, 2), 1);
    CHECK_INT(cc_qr_get(q, 1, 1), 0);
    for (int i = 8; i < q->size - 8; i++) {
        CHECK_INT(cc_qr_get(q, i, 6), i % 2 == 0);
        CHECK_INT(cc_qr_get(q, 6, i), i % 2 == 0);
    }
    CHECK_INT(cc_qr_get(q, -1, 0), 0);
    CHECK_INT(cc_qr_get(q, 0, q->size), 0);

    /* 版本信息：版本 7 为已知常量 0x07C94，两份一致；版本 6 没有 */
    char *t = repeat('v', 140); /* L 级：版本 6 容量 134，7 容量 154 */
    CHECK_INT(cc_qr_encode((const uint8_t *)t, 140, CC_QR_ECC_L, -1, q), 0);
    CHECK_INT(q->version, 7);
    int vb1 = 0, vb2 = 0;
    for (int i = 0; i < 18; i++) {
        int a = q->size - 11 + i % 3, b = i / 3;
        vb1 |= cc_qr_get(q, a, b) << i;
        vb2 |= cc_qr_get(q, b, a) << i;
    }
    CHECK_INT(vb1, 0x07C94);
    CHECK_INT(vb2, 0x07C94);
    /* 版本 7 的对齐图形中心 (22,22) 与 (6,22)、(22,6) */
    CHECK_INT(cc_qr_get(q, 22, 22), 1);
    CHECK_INT(cc_qr_get(q, 21, 22), 0);
    CHECK_INT(cc_qr_get(q, 20, 22), 1);
    CHECK_INT(cc_qr_get(q, 6, 22), 1);
    CHECK_INT(cc_qr_get(q, 22, 6), 1);
    free(t);
    free(q);
}

void test_qr_capacity(void) {
    cc_qr *q = malloc(sizeof *q);
    char *buf = repeat('a', 3000);
    /* 版本 40 字节模式容量：L 2953、M 2331、Q 1663、H 1273 */
    static const int cap40[4] = { 2953, 2331, 1663, 1273 };
    for (int e = 0; e < 4; e++) {
        CHECK_INT(cc_qr_encode((const uint8_t *)buf, (size_t)cap40[e], e, -1, q), 0);
        CHECK_INT(q->version, 40);
        CHECK_INT(q->size, 177);
        CHECK_INT(cc_qr_encode((const uint8_t *)buf, (size_t)cap40[e] + 1, e, -1, q), CC_ERR_TOO_BIG);
    }
    /* 版本 1 容量：L 17、M 14、Q 11、H 7 */
    static const int cap1[4] = { 17, 14, 11, 7 };
    for (int e = 0; e < 4; e++) {
        CHECK_INT(cc_qr_encode((const uint8_t *)buf, (size_t)cap1[e], e, -1, q), 0);
        CHECK_INT(q->version, 1);
        CHECK_INT(cc_qr_encode((const uint8_t *)buf, (size_t)cap1[e] + 1, e, -1, q), 0);
        CHECK_INT(q->version, 2);
    }
    /* 版本 9 → 10：长度字段从 8 位变 16 位（L：版本 9 容量 230、版本 10 容量 271） */
    CHECK_INT(cc_qr_encode((const uint8_t *)buf, 230, CC_QR_ECC_L, -1, q), 0);
    CHECK_INT(q->version, 9);
    CHECK_INT(cc_qr_encode((const uint8_t *)buf, 231, CC_QR_ECC_L, -1, q), 0);
    CHECK_INT(q->version, 10);
    /* 参数 */
    CHECK_INT(cc_qr_encode(NULL, 0, CC_QR_ECC_M, -1, q), 0);
    CHECK_INT(q->version, 1);
    CHECK_INT(cc_qr_encode(NULL, 1, CC_QR_ECC_M, -1, q), CC_ERR_INVALID);
    CHECK_INT(cc_qr_encode((const uint8_t *)buf, 1, 4, -1, q), CC_ERR_INVALID);
    CHECK_INT(cc_qr_encode((const uint8_t *)buf, 1, -1, -1, q), CC_ERR_INVALID);
    CHECK_INT(cc_qr_encode((const uint8_t *)buf, 1, CC_QR_ECC_M, 8, q), CC_ERR_INVALID);
    CHECK_INT(cc_qr_encode((const uint8_t *)buf, 1, CC_QR_ECC_M, -2, q), CC_ERR_INVALID);
    CHECK_INT(cc_qr_encode((const uint8_t *)buf, 1, CC_QR_ECC_M, -1, NULL), CC_ERR_INVALID);
    /* 同样的输入结果一样 */
    cc_qr *q2 = malloc(sizeof *q2);
    CHECK_INT(cc_qr_encode((const uint8_t *)"same", 4, CC_QR_ECC_M, -1, q), 0);
    CHECK_INT(cc_qr_encode((const uint8_t *)"same", 4, CC_QR_ECC_M, -1, q2), 0);
    CHECK(memcmp(q->modules, q2->modules, (size_t)q->size * (size_t)q->size) == 0);
    free(q2);
    free(buf);
    free(q);
}

/* 罚分四项：手工构造的矩阵，逐项核对 */
void test_qr_penalty(void) {
    cc_qr *q = calloc(1, sizeof *q);
    long p[4];
    /* 全浅 21×21：
     * 规则 1：每行每列一段 21 个，3 + 16 = 19，共 42 段 → 798
     * 规则 2：20×20 个 2×2 块 × 3 → 1200
     * 规则 3：没有深色 → 0
     * 规则 4：深色 0%，偏离 50%：k = ⌈4410/441⌉ − 1 = 9 → 90 */
    q->size = 21;
    cc_qr_penalty_parts(q, p);
    CHECK_INT(p[0], 798);
    CHECK_INT(p[1], 1200);
    CHECK_INT(p[2], 0);
    CHECK_INT(p[3], 90);
    /* 第 0 行开头放 1011101：正向（后接 4 个浅色）与反向（前面是符号外，按浅色算）各一次 → 80；
     * 第 5 列放同样的竖向序列且离开边缘（行 8–14），前后都是浅色 → 再 80 */
    static const uint8_t pat[7] = { 1, 0, 1, 1, 1, 0, 1 };
    for (int i = 0; i < 7; i++) q->modules[i] = pat[i];
    cc_qr_penalty_parts(q, p);
    CHECK_INT(p[2], 80);
    for (int i = 0; i < 7; i++) q->modules[(8 + i) * 21 + 5] = pat[i];
    cc_qr_penalty_parts(q, p);
    CHECK_INT(p[2], 160);
    /* 规则 1 的长度加成：一行里一段 7 个深色 → 3 + 2；其余全浅 */
    memset(q->modules, 0, sizeof q->modules);
    q->size = 21;
    for (int x = 0; x < 7; x++) q->modules[10 * 21 + 7 + x] = 1;
    cc_qr_penalty_parts(q, p);
    /* 第 10 行：浅 7（3+2）、深 7（3+2）、浅 7（3+2）= 15；其余 20 行各 19 = 380；
     * 列：7 列各被分成 10 浅 + 1 深 + 10 浅（3+5 两次 = 16），14 列全浅各 19 → 112 + 266 = 378 */
    CHECK_INT(p[0], 15 + 380 + 378);
    /* 规则 4：深色正好一半附近（k = 0）不加分；全深与全浅一样 90 */
    memset(q->modules, 1, 21 * 21);
    cc_qr_penalty_parts(q, p);
    CHECK_INT(p[3], 90);
    for (int i = 0; i < 21 * 21; i++) q->modules[i] = (uint8_t)(i % 2);
    cc_qr_penalty_parts(q, p);
    CHECK_INT(p[3], 0);
    CHECK_INT(p[1], 0);
    free(q);
}
