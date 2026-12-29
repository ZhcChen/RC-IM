/* 仅测试编译使用的分配失败注入点：ui_tests 定义 CHATLY_TEST_ALLOC 后，chatly_strdup 走测试里的实现，可让第 N 次复制返回 NULL；
 * 发布与截图构建不定义，宏直接展开成 strdup，行为与代码体积不变。 */
#ifndef CHATLY_TEST_ALLOC_H
#define CHATLY_TEST_ALLOC_H

#include <string.h>

#ifdef CHATLY_TEST_ALLOC
char *chatly_test_strdup(const char *s);
#define chatly_strdup(s) chatly_test_strdup(s)
#else
#define chatly_strdup(s) strdup(s)
#endif

#endif
