/* 小型编码与随机数：SHA-1（握手计算与文件名摘要，非安全用途）、SHA-256（文件校验与上传去重，FIPS 180-4）、CRC-32、base64、系统随机数。 */
#pragma once
#include <stddef.h>
#include <stdint.h>

void cc_sha1(const void *data, size_t n, uint8_t out[20]);

/* SHA-256，可分段：init → update（任意多次、任意长度）→ final。 */
typedef struct {
    uint32_t h[8];
    uint64_t len;     /* 已输入的字节数 */
    uint8_t buf[64];
    size_t used;      /* buf 里未处理的字节数 */
} cc_sha256_ctx;
void cc_sha256_init(cc_sha256_ctx *c);
void cc_sha256_update(cc_sha256_ctx *c, const void *data, size_t n);
void cc_sha256_final(cc_sha256_ctx *c, uint8_t out[32]);
void cc_sha256(const void *data, size_t n, uint8_t out[32]);
/* 摘要转小写十六进制（out 至少 2n+1 字节） */
void cc_hex_lower(const uint8_t *data, size_t n, char *out);

/* 标准 base64（带 = 填充）。out 至少 4 * ((n + 2) / 3) + 1 字节；返回写入长度（不含结尾 0）。 */
size_t cc_base64_encode(const void *data, size_t n, char *out);

/* 系统密码学随机数（macOS arc4random_buf、Windows BCryptGenRandom、其他 /dev/urandom）。成功返回 0。 */
int cc_random_bytes(void *out, size_t n);

/* CRC-32（IEEE 802.3，zip/PNG 同款，多项式 0xEDB88320）。分段计算时把上一次结果作为 crc 传入，首段传 0。 */
uint32_t cc_crc32(uint32_t crc, const void *data, size_t n);
