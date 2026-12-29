/* 分组编辑页的“包含 / 排除会话 id”列表（堆上字符串数组）的纯逻辑，不依赖 CUI，ui_tests 直接覆盖。
 * 载入不改写 id：放不下（超过 max）或 strdup 失败的项整条跳过并记警告日志，绝不存被截断或为 NULL 的项。 */
#pragma once
#include <stdbool.h>

void idl_clear(char **a, int *n);
bool idl_has(char **a, int n, const char *id);
/* id 在列表里时删除，否则追加（满了或 strdup 失败不加）。返回列表是否发生了变化 */
bool idl_toggle(char **a, int *n, int max, const char *id);
/* 用 src[0..cnt) 替换列表内容；返回被跳过的条数（超过 max、NULL 项或内存不足） */
int idl_load(char **a, int *n, int max, const char *const *src, int cnt);
