/* 区块式分配器：解析结果与快照的结构体、字符串都从这里分配，整体一次释放。核心内部使用。 */
#pragma once
#include <stddef.h>

typedef struct cc_arena cc_arena;

cc_arena *cc_arena_new(void);
void cc_arena_free(cc_arena *a);
/* 分配 n 字节，按 8 字节对齐并清零；失败返回 NULL。 */
void *cc_arena_alloc(cc_arena *a, size_t n);
char *cc_arena_strdup(cc_arena *a, const char *s);
char *cc_arena_strndup(cc_arena *a, const char *s, size_t n);
/* 已分配的总字节数（统计用） */
size_t cc_arena_used(const cc_arena *a);
