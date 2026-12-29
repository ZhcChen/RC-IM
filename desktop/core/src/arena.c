#include "arena.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct block {
    struct block *next;
    size_t cap, used;
    /* 数据紧随其后，按 max_align 对齐 */
} block;

struct cc_arena {
    block *head;
    size_t total;
};

#define BLOCK_DATA(b) ((unsigned char *)(b) + ((sizeof(block) + 15) & ~(size_t)15))
#define BLOCK_HDR ((sizeof(block) + 15) & ~(size_t)15)

cc_arena *cc_arena_new(void) { return calloc(1, sizeof(cc_arena)); }

void cc_arena_free(cc_arena *a) {
    if (!a) return;
    block *b = a->head;
    while (b) {
        block *next = b->next;
        free(b);
        b = next;
    }
    free(a);
}

void *cc_arena_alloc(cc_arena *a, size_t n) {
    if (!a) return NULL;
    if (n == 0) n = 1;
    if (n > SIZE_MAX - 64) return NULL;
    size_t need = (n + 7) & ~(size_t)7;
    block *b = a->head;
    if (!b || b->cap - b->used < need) {
        size_t cap = need > 16384 ? need : 16384;
        if (b && b->cap * 2 > cap && b->cap < (1u << 20)) cap = b->cap * 2;
        block *nb = malloc(BLOCK_HDR + cap);
        if (!nb) return NULL;
        nb->cap = cap;
        nb->used = 0;
        nb->next = a->head;
        a->head = nb;
        b = nb;
    }
    void *p = BLOCK_DATA(b) + b->used;
    b->used += need;
    a->total += need;
    memset(p, 0, n);
    return p;
}

char *cc_arena_strndup(cc_arena *a, const char *s, size_t n) {
    if (!s) return NULL;
    char *p = cc_arena_alloc(a, n + 1);
    if (!p) return NULL;
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

char *cc_arena_strdup(cc_arena *a, const char *s) { return s ? cc_arena_strndup(a, s, strlen(s)) : NULL; }

size_t cc_arena_used(const cc_arena *a) { return a ? a->total : 0; }
