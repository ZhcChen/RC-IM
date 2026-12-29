/* 图片纹理的内存 LRU（022 T092），见 imglru.h。开放寻址散列表加速 imglru_find 为 O(1)。 */
#include "imglru.h"

#include <stdlib.h>
#include <string.h>

void imglru_init(imglru *l, size_t budget, void (*destroy)(void *user, uintptr_t tex), void *user) {
    memset(l, 0, sizeof *l);
    l->budget = budget;
    l->max_entries = 4096;
    l->retry_s = 30.0;
    l->destroy = destroy;
    l->user = user;
}

static uint64_t lru_hash(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    for (; *s; s++) {
        h ^= (uint64_t)(unsigned char)*s;
        h *= 1099511628211ULL;
    }
    return h;
}

static void lru_ht_rebuild(imglru *l) {
    size_t need = 64;
    while (need < l->n * 2 + 16) need *= 2;
    if (l->hcap < need) {
        size_t *nh = realloc(l->ht, need * sizeof *nh);
        if (!nh) return;
        l->ht = nh;
        l->hcap = need;
    }
    memset(l->ht, 0, l->hcap * sizeof *l->ht);
    size_t mask = l->hcap - 1;
    for (size_t i = 0; i < l->n; i++) {
        size_t slot = (size_t)lru_hash(l->e[i].key) & mask;
        while (l->ht[slot]) slot = (slot + 1) & mask;
        l->ht[slot] = i + 1;
    }
    l->ht_dirty = false;
}

static void drop_at(imglru *l, size_t i) {
    imglru_ent *e = &l->e[i];
    if (e->state == IMGLRU_READY) {
        if (e->tex && l->destroy) l->destroy(l->user, e->tex);
        l->bytes -= e->bytes;
    }
    free(e->key);
    l->e[i] = l->e[--l->n];
    l->ht_dirty = true;
}

void imglru_clear(imglru *l) {
    while (l->n) drop_at(l, l->n - 1);
    l->ht_dirty = true;
}

void imglru_free(imglru *l) {
    imglru_clear(l);
    free(l->e);
    free(l->ht);
    l->e = NULL;
    l->ht = NULL;
    l->cap = 0;
    l->hcap = 0;
    l->ht_dirty = false;
}

void imglru_next_frame(imglru *l) { l->frame++; }

imglru_ent *imglru_find(imglru *l, const char *key) {
    if (!key || !l->n) return NULL;
    if (l->ht_dirty || l->hcap < l->n * 2 + 16) lru_ht_rebuild(l);
    if (!l->ht || l->ht_dirty) {
        for (size_t i = 0; i < l->n; i++)
            if (strcmp(l->e[i].key, key) == 0) return &l->e[i];
        return NULL;
    }
    size_t mask = l->hcap - 1;
    size_t slot = (size_t)lru_hash(key) & mask;
    while (l->ht[slot]) {
        size_t idx = l->ht[slot] - 1;
        if (strcmp(l->e[idx].key, key) == 0) return &l->e[idx];
        slot = (slot + 1) & mask;
    }
    return NULL;
}

/* 条目太多：丢最久没用的失败条目，再不够丢最久没用（且本帧没用）的就绪条目 */
static void trim(imglru *l) {
    while (l->n >= l->max_entries) {
        size_t v = (size_t)-1;
        for (int pass = 0; pass < 2 && v == (size_t)-1; pass++) {
            int want = pass == 0 ? IMGLRU_FAILED : IMGLRU_READY;
            for (size_t i = 0; i < l->n; i++) {
                if (l->e[i].state != want || l->e[i].last_use == l->frame) continue;
                if (v == (size_t)-1 || l->e[i].last_use < l->e[v].last_use) v = i;
            }
        }
        if (v == (size_t)-1) return; /* 都在加载或本帧在用 */
        if (l->e[v].state == IMGLRU_READY) l->evicted++;
        drop_at(l, v);
    }
}

imglru_ent *imglru_add(imglru *l, const char *key, uint64_t req) {
    imglru_ent *e = imglru_find(l, key);
    if (e) return e;
    trim(l);
    if (l->n == l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 64;
        imglru_ent *ne = realloc(l->e, nc * sizeof *ne);
        if (!ne) return NULL;
        l->e = ne;
        l->cap = nc;
    }
    size_t kl = strlen(key);
    char *k = malloc(kl + 1);
    if (!k) return NULL;
    memcpy(k, key, kl + 1);
    e = &l->e[l->n++];
    memset(e, 0, sizeof *e);
    e->key = k;
    e->state = IMGLRU_LOADING;
    e->req = req;
    e->last_use = l->frame;
    l->ht_dirty = true;
    return e;
}

void imglru_touch(imglru *l, imglru_ent *e) {
    if (e) e->last_use = l->frame;
}

void imglru_set_ready(imglru *l, imglru_ent *e, uintptr_t tex, int w, int h) {
    if (!e) return;
    if (e->state == IMGLRU_READY) { /* 重复结果：换新纹理 */
        if (e->tex && l->destroy) l->destroy(l->user, e->tex);
        l->bytes -= e->bytes;
    }
    if (!tex || w < 1 || h < 1) {
        e->state = IMGLRU_FAILED;
        e->tex = 0;
        e->bytes = 0;
        e->retryable = false;
        return;
    }
    e->state = IMGLRU_READY;
    e->tex = tex;
    e->w = w;
    e->h = h;
    e->bytes = (size_t)w * (size_t)h * 4;
    e->req = 0;
    l->bytes += e->bytes;
    l->uploaded++;
}

void imglru_set_failed(imglru *l, imglru_ent *e, int status, bool retryable, double now) {
    if (!e) return;
    if (e->state == IMGLRU_READY) {
        if (e->tex && l->destroy) l->destroy(l->user, e->tex);
        l->bytes -= e->bytes;
    }
    e->state = IMGLRU_FAILED;
    e->tex = 0;
    e->bytes = 0;
    e->req = 0;
    e->fail_status = status;
    e->retryable = retryable;
    e->failed_at = now;
}

bool imglru_should_retry(const imglru *l, const imglru_ent *e, double now) {
    return e && e->state == IMGLRU_FAILED && e->retryable && now - e->failed_at >= l->retry_s;
}

void imglru_remove(imglru *l, imglru_ent *e) {
    if (!e || e < l->e || e >= l->e + l->n) return;
    drop_at(l, (size_t)(e - l->e));
}

size_t imglru_forget_failed(imglru *l) {
    size_t n = 0;
    for (size_t i = 0; i < l->n;) {
        if (l->e[i].state == IMGLRU_FAILED) {
            drop_at(l, i);   /* 后面的条目前移，不递增 i */
            n++;
        } else i++;
    }
    return n;
}

size_t imglru_evict(imglru *l) {
    size_t n = 0;
    while (l->bytes > l->budget) {
        size_t v = (size_t)-1;
        for (size_t i = 0; i < l->n; i++) {
            const imglru_ent *e = &l->e[i];
            if (e->state != IMGLRU_READY || e->last_use == l->frame) continue;
            if (v == (size_t)-1 || e->last_use < l->e[v].last_use) v = i;
        }
        if (v == (size_t)-1) break; /* 剩下的都在本帧用到：暂时超出 */
        drop_at(l, v);
        l->evicted++;
        n++;
    }
    return n;
}
