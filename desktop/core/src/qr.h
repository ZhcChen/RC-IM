/* 二维码编码（ISO/IEC 18004，自写，零依赖；022 T074）。核心与界面共用：扫码登录、我的二维码、群二维码。
 *
 * 只用字节模式（内容按原样字节编码，UTF-8 文本直接传入；不写 ECI，与 CoreImage CIQRCodeGenerator 一致）。
 * 自动选最小版本（1–40）；在不增大版本的前提下不提升纠错级别（与 Swift 版一样固定用调用方给的级别）。
 * 掩码按标准的四项罚分自动选最小的（mask 传 -1），也可固定 0–7（测试用）。 */
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { CC_QR_ECC_L = 0, CC_QR_ECC_M = 1, CC_QR_ECC_Q = 2, CC_QR_ECC_H = 3 };

#define CC_QR_MAX_SIZE 177 /* 版本 40：17 + 4×40 */

typedef struct {
    int version; /* 1–40 */
    int size;    /* 每边模块数 = 17 + 4 × version */
    int mask;    /* 实际使用的掩码 0–7 */
    int ecc;     /* CC_QR_ECC_* */
    uint8_t modules[CC_QR_MAX_SIZE * CC_QR_MAX_SIZE]; /* 行优先，1 = 深色；只用前 size×size 个 */
} cc_qr;

/* 成功返回 0；内容装不下（超过版本 40 的容量）返回 CC_ERR_TOO_BIG；参数无效返回 CC_ERR_INVALID。
 * out 约 31 KB，调用方可放堆上。 */
int cc_qr_encode(const uint8_t *data, size_t len, int ecc, int mask, cc_qr *out);

/* 测试用：四项罚分（连续同色、2×2 同色块、类定位图形、深色比例），modules 与 size 由调用方填。 */
void cc_qr_penalty_parts(const cc_qr *q, long parts[4]);

/* 取模块（越界返回 0） */
static inline int cc_qr_get(const cc_qr *q, int x, int y) {
    return x >= 0 && y >= 0 && x < q->size && y < q->size ? q->modules[y * q->size + x] : 0;
}
