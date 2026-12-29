/* @提及的 Unicode 规则（022 D13），与服务端 api/src/services/push.rs 完全一致：
 * - 记号字符 = ASCII 字母数字、_、-，或非 ASCII 且 Rust char::is_alphanumeric 的字符（is_mention_char）；
 * - 名字规整 = Rust str::trim（Unicode 空白）→ trim_matches('@') → str::to_lowercase（含 İ → i + U+0307 与词尾 Σ → ς）。
 * 表由 desktop/tools/gen_unicode_mention.rs 用 Rust 自己生成（unicode_mention_data.c）。
 * 判断“要不要高亮 / 要不要进候选”的地方宁可漏判也不误判：这里的结果就是服务端的结果。 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct { uint32_t cp; int n; uint32_t to[3]; } um_multi;
extern const uint32_t um_alnum[][2], um_space[][2], um_cased[][2], um_lower1[][2];
extern const int um_alnum_N, um_space_N, um_cased_N, um_lower1_N;
extern const um_multi um_lower_multi[];
extern const int um_lower_multi_N;

bool um_mention_char(uint32_t cp);
/* 解码一个码点：写字节数到 *len；非法 UTF-8 返回 0xFFFFFFFF、*len 为 1 */
uint32_t um_decode(const char *s, int n, int *len);
/* s 开头连续记号字符的字节数 */
int um_token_len(const char *s, int n);
/* 非空且全部是记号字符 */
bool um_token_ok(const char *s);
/* Rust str::to_lowercase（逐码点，含词尾 Σ）：写 out（最多 cap 个），返回个数；放不下或非法 UTF-8 返回 -1 */
int um_lower(const char *s, int n, uint32_t *out, int cap);
/* 记号 tok（正文里 @ 之后的整段）是否是 name（用户名 / 昵称）在服务端的规整结果：
 * name 先 trim、trim '@'，再与 tok 一起转小写后比较 */
bool um_name_matches(const char *tok, int ntok, const char *name);
