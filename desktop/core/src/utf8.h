/* UTF-8 校验（核心内部）。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* s 开头一个合法 UTF-8 字符的字节数；不合法（含截断、过长编码、代理区、超范围）返回 0。n 为 0 时返回 0。 */
size_t cc_utf8_seq_len(const uint8_t *s, size_t n);
/* 严格校验：拒绝过长编码、代理区（U+D800–DFFF）、超过 U+10FFFF、截断序列。 */
bool cc_utf8_valid(const uint8_t *s, size_t n);
/* 把至多 max 字节的合法前缀复制到 out（out 至少 max+1），不截断多字节字符；非法字节替换为 '?'。返回写入长度。 */
size_t cc_utf8_safe_prefix(const uint8_t *s, size_t n, size_t max, char *out);

/* 去掉首尾 Unicode 空白（同 Swift trimmingCharacters(in: .whitespacesAndNewlines)，022 T075）：返回去掉后的起点偏移，
 * *len 为剩余长度。集合按本机 Foundation 实测：\t \n \v \f \r、空格、U+0085、U+00A0、U+1680、U+2000–U+200B、
 * U+2028、U+2029、U+202F、U+205F、U+3000（不含 U+FEFF）。不合法的字节当作非空白。 */
size_t cc_utf8_trim_space(const char *s, size_t n, size_t *len);

/* 摘要：第一个去首尾空白（同上集合）后非空的行（按 \n、\r 分行），最多 max 字节合法前缀写进 out（至少 max+1）。
 * 有返回 true；全是空白（或 s 为 NULL）返回 false、out 为空串。 */
bool cc_utf8_line_preview(const char *s, size_t max, char *out);
