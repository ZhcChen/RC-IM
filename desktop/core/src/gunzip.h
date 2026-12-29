/* 纯 C99 RFC 1952 (GZIP) + RFC 1951 (DEFLATE) 流式解压（零外部依赖，复用 crypto.h 的 cc_crc32）。
 * 用于将下载并校验过 SHA-256 的 TinyASR .gz 模型包流式解压为未压缩文件（恒定 ~100 KiB 内存）。 */
#pragma once
#include <stddef.h>

/* 将 gz_path 流式解压写入 out_path（不做原子改名，调用方写入临时文件后自行 cc_path_replace）。
 * 校验 gzip 魔数、CRC-32 与原始长度模 2^32。成功返回 0，失败返回负的 CC_ERR_*。 */
int cc_gunzip_file(const char *gz_path, const char *out_path, char *err, size_t errcap);
