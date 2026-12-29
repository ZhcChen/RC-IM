/* 追加日志键值表（见 kvlog.h）。 */
#include "kvlog.h"

#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"
#include "crypto.h"
#include "fileio.h"

#define HEADER_SIZE 8
#define REC_HEAD 8          /* u32 长度 + u32 CRC */
#define PAYLOAD_FIXED 11    /* u8 操作 + i64 排序键 + u16 键长 */
#define OP_PUT 1
#define OP_DEL 2
#define COMPACT_MIN_GARBAGE ((uint64_t)1 << 20)

static const uint8_t k_magic[4] = { 'C', 'C', 'K', 'V' };

typedef struct {
    uint8_t *key;
    uint32_t klen;
    uint64_t hash;
    int64_t sort;
    uint64_t voff;  /* 值在文件中的偏移 */
    uint32_t vlen;
    uint32_t rsize; /* 整条记录字节数（含记录头） */
} entry;

struct cc_kvlog {
    char *path;
    cc_file *f;
    uint64_t end;   /* 文件有效末尾（下一条记录写在这里） */
    uint64_t live;  /* 有效记录字节数（不含文件头） */
    entry *e;
    size_t n, cap;
    uint32_t *ht;   /* 线性探测哈希：存 entry 下标 + 1，0 为空 */
    size_t htcap;   /* 2 的幂 */
    bool sorted;
    uint64_t compact_after; /* 自动压实失败后的退避：垃圾超过它才再试（0 = 不退避） */
};

/* ---------------------------------------------------------------- 小工具 */

static void put_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void put_u32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static void put_u64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint16_t get_u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t get_u64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = v << 8 | p[i];
    return v;
}

static uint64_t hash_key(const uint8_t *k, size_t n) {
    uint64_t h = 1469598103934665603ULL; /* FNV-1a */
    for (size_t i = 0; i < n; i++) {
        h ^= k[i];
        h *= 1099511628211ULL;
    }
    return h;
}

/* ---------------------------------------------------------------- 哈希索引 */

/* 找键所在的槽；不存在时返回应插入的空槽 */
static size_t ht_find(const cc_kvlog *l, const uint8_t *k, size_t kl, uint64_t h) {
    size_t mask = l->htcap - 1, i = (size_t)h & mask;
    for (;;) {
        uint32_t v = l->ht[i];
        if (!v) return i;
        const entry *e = &l->e[v - 1];
        if (e->hash == h && e->klen == kl && memcmp(e->key, k, kl) == 0) return i;
        i = (i + 1) & mask;
    }
}

static void ht_fill(cc_kvlog *l) {
    for (size_t i = 0; i < l->n; i++) {
        size_t s = ht_find(l, l->e[i].key, l->e[i].klen, l->e[i].hash);
        l->ht[s] = (uint32_t)(i + 1);
    }
}

/* 换更大的表；分配失败时旧表原样保留（仍然有效） */
static int ht_grow(cc_kvlog *l, size_t cap) {
    uint32_t *ht = calloc(cap, sizeof *ht);
    if (!ht) return CC_ERR_NOMEM;
    free(l->ht);
    l->ht = ht;
    l->htcap = cap;
    ht_fill(l);
    return 0;
}

/* 条目重新排列后原地重建（不分配内存，不会失败） */
static void ht_reindex(cc_kvlog *l) {
    memset(l->ht, 0, l->htcap * sizeof *l->ht);
    ht_fill(l);
}

/* 删除槽（线性探测的后移删除，不留墓碑） */
static void ht_remove_slot(cc_kvlog *l, size_t i) {
    size_t mask = l->htcap - 1;
    for (;;) {
        l->ht[i] = 0;
        size_t j = i;
        for (;;) {
            j = (j + 1) & mask;
            uint32_t v = l->ht[j];
            if (!v) return;
            size_t k = (size_t)l->e[v - 1].hash & mask; /* 理想位置 */
            /* k 循环地落在 (i, j] 内则不能前移 */
            bool stay = i <= j ? (i < k && k <= j) : (i < k || k <= j);
            if (stay) continue;
            l->ht[i] = v;
            i = j;
            break;
        }
    }
}

/* ---------------------------------------------------------------- 内存表 */

static int index_put(cc_kvlog *l, const uint8_t *k, size_t kl, int64_t sort, uint64_t voff, uint32_t vlen, uint32_t rsize) {
    uint64_t h = hash_key(k, kl);
    size_t s = ht_find(l, k, kl, h);
    if (l->ht[s]) {
        entry *e = &l->e[l->ht[s] - 1];
        l->live -= e->rsize;
        if (e->sort != sort) l->sorted = false;
        e->sort = sort;
        e->voff = voff;
        e->vlen = vlen;
        e->rsize = rsize;
        l->live += rsize;
        return 0;
    }
    /* 先保证容量（负载不超过一半），再改任何状态：失败时表与条目都保持原样 */
    if ((l->n + 1) * 2 > l->htcap) {
        int rc = ht_grow(l, l->htcap * 2);
        if (rc != 0) return rc;
        s = ht_find(l, k, kl, h);
    }
    if (l->n == l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 64;
        entry *ne = realloc(l->e, nc * sizeof *ne);
        if (!ne) return CC_ERR_NOMEM;
        l->e = ne;
        l->cap = nc;
    }
    uint8_t *kc = malloc(kl);
    if (!kc) return CC_ERR_NOMEM;
    memcpy(kc, k, kl);
    entry *e = &l->e[l->n];
    e->key = kc;
    e->klen = (uint32_t)kl;
    e->hash = h;
    e->sort = sort;
    e->voff = voff;
    e->vlen = vlen;
    e->rsize = rsize;
    l->ht[s] = (uint32_t)(++l->n);
    l->live += rsize;
    l->sorted = false;
    return 0;
}

static void index_del(cc_kvlog *l, const uint8_t *k, size_t kl) {
    uint64_t h = hash_key(k, kl);
    size_t s = ht_find(l, k, kl, h);
    if (!l->ht[s]) return;
    size_t idx = l->ht[s] - 1;
    l->live -= l->e[idx].rsize;
    free(l->e[idx].key);
    ht_remove_slot(l, s);
    size_t last = l->n - 1;
    if (idx != last) {
        /* 把最后一个挪进空位，并修正指向它的槽 */
        size_t ls = ht_find(l, l->e[last].key, l->e[last].klen, l->e[last].hash);
        l->e[idx] = l->e[last];
        l->ht[ls] = (uint32_t)(idx + 1);
        l->sorted = false;
    }
    l->n--;
}

static int cmp_entry(const void *a, const void *b) {
    const entry *x = (const entry *)a, *y = (const entry *)b;
    if (x->sort != y->sort) return x->sort < y->sort ? -1 : 1;
    size_t m = x->klen < y->klen ? x->klen : y->klen;
    int c = memcmp(x->key, y->key, m);
    if (c) return c;
    return x->klen < y->klen ? -1 : x->klen > y->klen;
}

static int ensure_sorted(cc_kvlog *l) {
    if (l->sorted) return 0;
    if (l->n > 1) qsort(l->e, l->n, sizeof *l->e, cmp_entry);
    ht_reindex(l);
    l->sorted = true;
    return 0;
}

/* ---------------------------------------------------------------- 回放 */

typedef struct {
    cc_file *f;
    uint64_t size;   /* 文件大小 */
    uint64_t base;   /* buf[0] 对应的文件偏移 */
    uint8_t *buf;
    size_t len, cap; /* buf 中已读字节数与容量 */
    int err;         /* 读错或内存不足（与“数据到头、记录损坏”区分：这种情况不能截断文件） */
} reader;

/* 保证从文件偏移 off 起有 n 字节在缓冲里，返回指针；到文件尾返回 NULL，读错或内存不足返回 NULL 并设 r->err */
static const uint8_t *rd_need(reader *r, uint64_t off, size_t n) {
    if (off < r->base || off + n > r->size) return NULL;
    if (off + n <= r->base + r->len) return r->buf + (off - r->base);
    /* 丢掉 off 之前的部分，再补读 */
    size_t keep = off < r->base + r->len ? (size_t)(r->base + r->len - off) : 0;
    if (keep) memmove(r->buf, r->buf + (off - r->base), keep);
    r->base = off;
    r->len = keep;
    size_t want = n > ((size_t)1 << 20) ? n : ((size_t)1 << 20);
    if (want > r->cap) {
        uint8_t *nb = realloc(r->buf, want);
        if (!nb) {
            r->err = CC_ERR_NOMEM;
            return NULL;
        }
        r->buf = nb;
        r->cap = want;
    }
    uint64_t avail = r->size - (r->base + r->len);
    size_t room = r->cap - r->len;
    size_t rd = avail < room ? (size_t)avail : room;
    if (rd && cc_file_read_at(r->f, r->base + r->len, r->buf + r->len, rd) != 0) {
        r->err = CC_ERR_IO;
        return NULL;
    }
    r->len += rd;
    return r->len >= n ? r->buf : NULL;
}

/* 校验并应用一条记录；返回记录总长，坏记录返回 0 */
static size_t replay_one(cc_kvlog *l, reader *r, uint64_t off, int *err) {
    const uint8_t *h = rd_need(r, off, REC_HEAD);
    if (!h) {
        if (r->err) *err = r->err;
        return 0;
    }
    uint32_t len = get_u32(h), crc = get_u32(h + 4);
    if (len < PAYLOAD_FIXED + 1 || len > PAYLOAD_FIXED + CC_KVLOG_MAX_KEY + CC_KVLOG_MAX_VALUE) return 0;
    const uint8_t *p = rd_need(r, off, REC_HEAD + (size_t)len);
    if (!p) {
        if (r->err) *err = r->err;
        return 0;
    }
    p += REC_HEAD;
    if (cc_crc32(0, p, len) != crc) return 0;
    uint8_t op = p[0];
    int64_t sort = (int64_t)get_u64(p + 1);
    uint16_t kl = get_u16(p + 9);
    if (kl == 0 || kl > CC_KVLOG_MAX_KEY || PAYLOAD_FIXED + (size_t)kl > len) return 0;
    size_t vlen = len - PAYLOAD_FIXED - kl;
    const uint8_t *key = p + PAYLOAD_FIXED;
    if (op == OP_PUT) {
        *err = index_put(l, key, kl, sort, off + REC_HEAD + PAYLOAD_FIXED + kl, (uint32_t)vlen, REC_HEAD + len);
    } else if (op == OP_DEL && vlen == 0) {
        index_del(l, key, kl);
    } else {
        return 0;
    }
    return REC_HEAD + (size_t)len;
}

/* ---------------------------------------------------------------- 打开与关闭 */

static void free_log(cc_kvlog *l) {
    if (!l) return;
    for (size_t i = 0; i < l->n; i++) free(l->e[i].key);
    free(l->e);
    free(l->ht);
    cc_file_close(l->f);
    free(l->path);
    free(l);
}

static char *path_with(const char *path, const char *suffix) {
    size_t a = strlen(path), b = strlen(suffix);
    char *p = malloc(a + b + 1);
    if (!p) return NULL;
    memcpy(p, path, a);
    memcpy(p + a, suffix, b + 1);
    return p;
}

static int write_header(cc_file *f) {
    uint8_t h[HEADER_SIZE];
    memcpy(h, k_magic, 4);
    put_u32(h + 4, CC_KVLOG_VERSION);
    int rc = cc_file_truncate(f, 0);
    if (rc == 0) rc = cc_file_write_at(f, 0, h, sizeof h);
    return rc;
}

static bool all_zero(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (p[i]) return false;
    return true;
}

int cc_kvlog_open(const char *path, cc_kvlog **out, cc_kvlog_stats *stats) {
    *out = NULL;
    if (stats) memset(stats, 0, sizeof *stats);
    cc_kvlog *l = calloc(1, sizeof *l);
    if (!l) return CC_ERR_NOMEM;
    l->path = path_with(path, "");
    l->htcap = 128;
    l->ht = calloc(l->htcap, sizeof *l->ht);
    char *tmp = path_with(path, ".compact");
    if (!l->path || !l->ht || !tmp) {
        free(tmp);
        free_log(l);
        return CC_ERR_NOMEM;
    }
    cc_path_remove(tmp); /* 压实中途崩溃留下的临时文件：原文件仍完整，直接丢弃 */
    free(tmp);
    int rc = cc_file_open(path, &l->f);
    uint64_t size = 0;
    if (rc == 0) rc = cc_file_size(l->f, &size);
    if (rc == 0 && size < HEADER_SIZE) {
        /* 新文件，或创建时崩在文件头写完之前：写文件头并落盘（含目录项），避免断电后留下长度对、内容全零的文件头 */
        rc = write_header(l->f);
        if (rc == 0) rc = cc_file_sync(l->f);
        if (rc == 0) cc_path_sync_parent(path);
        size = HEADER_SIZE;
    } else if (rc == 0) {
        uint8_t h[HEADER_SIZE];
        rc = cc_file_read_at(l->f, 0, h, sizeof h);
        if (rc == 0 && all_zero(h, sizeof h)) {
            /* 文件头全零：创建后断电，文件长度已落盘而数据块没有。只补写文件头，后面的记录照常回放（坏的会被截掉） */
            memcpy(h, k_magic, 4);
            put_u32(h + 4, CC_KVLOG_VERSION);
            rc = cc_file_write_at(l->f, 0, h, sizeof h);
        } else if (rc == 0 && (memcmp(h, k_magic, 4) != 0 || get_u32(h + 4) > CC_KVLOG_VERSION || get_u32(h + 4) == 0)) {
            rc = CC_ERR_FORMAT; /* 不认识或更新版本写的：原样保留，不动文件 */
        }
    }
    if (rc != 0) {
        free_log(l);
        return rc;
    }
    reader r = { l->f, size, 0, NULL, 0, 0, 0 };
    uint64_t off = HEADER_SIZE;
    int err = 0;
    size_t records = 0;
    while (off < size && err == 0) {
        size_t used = replay_one(l, &r, off, &err);
        if (!used) break;
        off += used;
        records++;
    }
    free(r.buf);
    if (err != 0) {
        free_log(l);
        return err;
    }
    if (off < size) {
        rc = cc_file_truncate(l->f, off);
        if (rc != 0) {
            free_log(l);
            return rc;
        }
        if (stats) stats->truncated = size - off;
    }
    l->end = off;
    if (stats) stats->records = records;
    *out = l;
    return 0;
}

void cc_kvlog_close(cc_kvlog *l) { free_log(l); }

/* ---------------------------------------------------------------- 写入 */

static uint64_t garbage_of(const cc_kvlog *l) { return l->end - HEADER_SIZE - l->live; }

/* 写入成功后按需压实。压实失败（磁盘满、目录不可写、Windows 上文件被别的程序占用）不影响这次写入的结果——
 * 记录已经落在日志里；退避到垃圾再翻一倍才重试，避免每次写都整份重写一遍 */
static void auto_compact(cc_kvlog *l) {
    uint64_t garbage = garbage_of(l);
    if (garbage <= COMPACT_MIN_GARBAGE || garbage <= l->live || garbage <= l->compact_after) return;
    if (cc_kvlog_compact(l) == 0) l->compact_after = 0;
    else l->compact_after = garbage * 2;
}

/* 编码并追加一条记录；成功后 *voff 为值的文件偏移 */
static int append(cc_kvlog *l, uint8_t op, const uint8_t *k, size_t kl, int64_t sort, const void *v, size_t vl,
                  uint64_t *voff, uint32_t *rsize) {
    if (!l->f) return CC_ERR_IO;
    size_t len = PAYLOAD_FIXED + kl + vl;
    uint8_t *rec = malloc(REC_HEAD + len);
    if (!rec) return CC_ERR_NOMEM;
    uint8_t *p = rec + REC_HEAD;
    p[0] = op;
    put_u64(p + 1, (uint64_t)sort);
    put_u16(p + 9, (uint16_t)kl);
    memcpy(p + PAYLOAD_FIXED, k, kl);
    if (vl) memcpy(p + PAYLOAD_FIXED + kl, v, vl);
    put_u32(rec, (uint32_t)len);
    put_u32(rec + 4, cc_crc32(0, p, len));
    int rc = cc_file_write_at(l->f, l->end, rec, REC_HEAD + len);
    free(rec);
    if (rc != 0) {
        /* 去掉写了一半的记录。连截断也失败时关闭句柄、之后一律 CC_ERR_IO：
         * 否则下一条较短的记录会写在残骸前面，残骸留在文件里，下次打开可能被误读 */
        if (cc_file_truncate(l->f, l->end) != 0) {
            cc_file_close(l->f);
            l->f = NULL;
        }
        return rc;
    }
    if (voff) *voff = l->end + REC_HEAD + PAYLOAD_FIXED + kl;
    if (rsize) *rsize = (uint32_t)(REC_HEAD + len);
    l->end += REC_HEAD + len;
    return 0;
}

int cc_kvlog_put(cc_kvlog *l, const void *key, size_t key_len, int64_t sort, const void *value, size_t value_len) {
    if (!l || !key || key_len == 0 || key_len > CC_KVLOG_MAX_KEY || value_len > CC_KVLOG_MAX_VALUE || (!value && value_len))
        return CC_ERR_INVALID;
    uint64_t voff = 0;
    uint32_t rsize = 0;
    int rc = append(l, OP_PUT, (const uint8_t *)key, key_len, sort, value, value_len, &voff, &rsize);
    if (rc == 0) rc = index_put(l, (const uint8_t *)key, key_len, sort, voff, (uint32_t)value_len, rsize);
    if (rc == 0) auto_compact(l);
    return rc;
}

int cc_kvlog_del(cc_kvlog *l, const void *key, size_t key_len) {
    if (!l || !key || key_len == 0 || key_len > CC_KVLOG_MAX_KEY) return CC_ERR_INVALID;
    if (!cc_kvlog_has(l, key, key_len)) return 0;
    int rc = append(l, OP_DEL, (const uint8_t *)key, key_len, 0, NULL, 0, NULL, NULL);
    if (rc == 0) index_del(l, (const uint8_t *)key, key_len);
    if (rc == 0) auto_compact(l);
    return rc;
}

/* ---------------------------------------------------------------- 读取 */

static const entry *lookup(cc_kvlog *l, const void *key, size_t key_len) {
    if (!l || !key || key_len == 0 || key_len > CC_KVLOG_MAX_KEY) return NULL;
    size_t s = ht_find(l, (const uint8_t *)key, key_len, hash_key((const uint8_t *)key, key_len));
    return l->ht[s] ? &l->e[l->ht[s] - 1] : NULL;
}

static int read_value(cc_kvlog *l, const entry *e, char **value, size_t *value_len) {
    if (!l->f) return CC_ERR_IO;
    char *buf = malloc((size_t)e->vlen + 1);
    if (!buf) return CC_ERR_NOMEM;
    if (e->vlen) {
        int rc = cc_file_read_at(l->f, e->voff, buf, e->vlen);
        if (rc != 0) {
            free(buf);
            return rc;
        }
    }
    buf[e->vlen] = 0;
    *value = buf;
    if (value_len) *value_len = e->vlen;
    return 0;
}

bool cc_kvlog_has(cc_kvlog *l, const void *key, size_t key_len) { return lookup(l, key, key_len) != NULL; }

int cc_kvlog_get(cc_kvlog *l, const void *key, size_t key_len, char **value, size_t *value_len, int64_t *sort) {
    *value = NULL;
    if (value_len) *value_len = 0;
    const entry *e = lookup(l, key, key_len);
    if (!e) return 1;
    if (sort) *sort = e->sort;
    return read_value(l, e, value, value_len);
}

size_t cc_kvlog_count(cc_kvlog *l) { return l ? l->n : 0; }

int cc_kvlog_at(cc_kvlog *l, size_t i, cc_kv_info *info) {
    if (!l || i >= l->n) return CC_ERR_INVALID;
    int rc = ensure_sorted(l);
    if (rc != 0) return rc;
    const entry *e = &l->e[i];
    info->key = e->key;
    info->key_len = e->klen;
    info->sort = e->sort;
    info->value_len = e->vlen;
    return 0;
}

int cc_kvlog_read_at(cc_kvlog *l, size_t i, char **value, size_t *value_len) {
    *value = NULL;
    if (!l || i >= l->n) return CC_ERR_INVALID;
    int rc = ensure_sorted(l);
    if (rc != 0) return rc;
    return read_value(l, &l->e[i], value, value_len);
}

size_t cc_kvlog_lower_bound(cc_kvlog *l, int64_t sort) {
    if (!l || ensure_sorted(l) != 0) return l ? l->n : 0;
    size_t lo = 0, hi = l->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (l->e[mid].sort < sort) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* ---------------------------------------------------------------- 落盘与压实 */

int cc_kvlog_sync(cc_kvlog *l) { return !l ? CC_ERR_INVALID : l->f ? cc_file_sync(l->f) : CC_ERR_IO; }

int cc_kvlog_compact(cc_kvlog *l) {
    if (!l) return CC_ERR_INVALID;
    if (!l->f) return CC_ERR_IO;
    int rc = ensure_sorted(l); /* 按排序顺序写，读取时局部性更好 */
    if (rc != 0) return rc;
    char *tmp = path_with(l->path, ".compact");
    uint64_t *offs = malloc((l->n ? l->n : 1) * sizeof *offs);
    if (!tmp || !offs) {
        free(tmp);
        free(offs);
        return CC_ERR_NOMEM;
    }
    cc_path_remove(tmp);
    cc_file *nf = NULL;
    rc = cc_file_open(tmp, &nf);
    if (rc == 0) rc = write_header(nf);
    uint64_t pos = HEADER_SIZE;
    uint8_t *buf = NULL;
    size_t bcap = 0;
    for (size_t i = 0; i < l->n && rc == 0; i++) {
        const entry *e = &l->e[i];
        size_t len = PAYLOAD_FIXED + e->klen + e->vlen;
        if (REC_HEAD + len > bcap) {
            uint8_t *nb = realloc(buf, REC_HEAD + len);
            if (!nb) {
                rc = CC_ERR_NOMEM;
                break;
            }
            buf = nb;
            bcap = REC_HEAD + len;
        }
        uint8_t *p = buf + REC_HEAD;
        p[0] = OP_PUT;
        put_u64(p + 1, (uint64_t)e->sort);
        put_u16(p + 9, (uint16_t)e->klen);
        memcpy(p + PAYLOAD_FIXED, e->key, e->klen);
        if (e->vlen) rc = cc_file_read_at(l->f, e->voff, p + PAYLOAD_FIXED + e->klen, e->vlen);
        if (rc != 0) break;
        put_u32(buf, (uint32_t)len);
        put_u32(buf + 4, cc_crc32(0, p, len));
        rc = cc_file_write_at(nf, pos, buf, REC_HEAD + len);
        offs[i] = pos + REC_HEAD + PAYLOAD_FIXED + e->klen;
        pos += REC_HEAD + len;
    }
    free(buf);
    if (rc == 0) rc = cc_file_sync(nf);
    cc_file_close(nf);
    if (rc != 0) {
        cc_path_remove(tmp);
        free(tmp);
        free(offs);
        return rc;
    }
    /* Windows 不能替换仍打开着的文件：先关旧句柄，替换后重新打开 */
    cc_file_close(l->f);
    l->f = NULL;
    rc = cc_path_replace(tmp, l->path);
    if (rc != 0) cc_path_remove(tmp);
    free(tmp);
    int rc2 = cc_file_open(l->path, &l->f);
    if (rc2 != 0) {
        free(offs);
        return rc2; /* 句柄丢失：之后的读写都返回 CC_ERR_IO，调用方应关闭并重新打开 */
    }
    if (rc != 0) {
        free(offs);
        return rc; /* 替换失败：旧文件原样重新打开，索引仍然有效 */
    }
    for (size_t i = 0; i < l->n; i++) {
        l->e[i].voff = offs[i];
        l->e[i].rsize = (uint32_t)(REC_HEAD + PAYLOAD_FIXED + l->e[i].klen + l->e[i].vlen);
    }
    free(offs);
    l->end = pos;
    l->live = pos - HEADER_SIZE;
    return 0;
}

bool cc_kvlog_ok(const cc_kvlog *l) { return l && l->f; }

void cc_kvlog_test_drop_handle(cc_kvlog *l) {
    if (l && l->f) {
        cc_file_close(l->f);
        l->f = NULL;
    }
}

void cc_kvlog_usage(cc_kvlog *l, uint64_t *file_bytes, uint64_t *live_bytes, size_t *index_bytes) {
    if (file_bytes) *file_bytes = l ? l->end : 0;
    if (live_bytes) *live_bytes = l ? l->live + HEADER_SIZE : 0;
    if (index_bytes) {
        size_t b = 0;
        if (l) {
            b = sizeof *l + l->cap * sizeof *l->e + l->htcap * sizeof *l->ht;
            for (size_t i = 0; i < l->n; i++) b += l->e[i].klen;
        }
        *index_bytes = b;
    }
}
