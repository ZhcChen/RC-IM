/* 二维码保存为图片：把 cc_qr_matrix 的模块矩阵编成 PNG（1 位灰度、未压缩的 zlib 存储块，纯 C、不依赖系统库）。
 * 图像四周各留 4 个模块的静区，每个模块 scale×scale 像素，黑模块在白底上。 */
#ifndef CHATLY_UI_QR_PNG_H
#define CHATLY_UI_QR_PNG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* mods 为 n×n 的 0/1 矩阵（cc_qr_matrix 的输出）。成功返回 PNG 字节数并把 malloc 的缓冲区交给 *out（调用方 free）；失败返回 0 */
size_t ui_qr_png_encode(const uint8_t *mods, int n, int scale, uint8_t **out);
/* 把文本编成二维码并写成 PNG 文件（UTF-8 路径，覆盖）。编不进二维码（过长等）或写文件失败返回 false */
bool ui_qr_png_save(const char *text, const char *path);

#endif
