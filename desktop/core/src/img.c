/* 图片管线核心部分（022 T092），规则见 img.h 与 chatly_core.h “图片管线”。 */
#include "img.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "crypto.h"
#include "fileio.h"
#include "json.h"
#include "log.h"
#include "thread.h"
#include "transfer.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

#define VERSION_MAX 1024
#define OWNER_MAX 256
#define SIGN_CACHE_MAX 512

/* ---------------------------------------------------------------- 结构 */

typedef struct job {
    struct job *next;
    char *key;      /* 完整缓存键（含尺寸与 flags） */
    size_t base_len; /* key 的前 base_len 字节是磁盘与签名缓存用的键 */
    int kind;
    char *owner, *version;
    int max_px;
    uint32_t flags;
    cc_req *reqs;
    size_t nreqs, capreqs;
    cc_net_cancel *cancel; /* 进行中时有效 */
    uint64_t epoch;
} job;

typedef struct {
    char hash[33];
    uint64_t size;
    int64_t stored; /* 写入时刻（墙上时钟秒） */
    int kind;
    uint64_t seq;   /* 最近使用顺序（越大越新） */
    int pins;       /* 正在被任务使用（解码中）：不淘汰 */
    bool bad;       /* 解不出来但还有任务在用：最后一个用完时连文件删除，期间同键的新任务等它 */
    int64_t retry_at; /* 过期头像刷新失败后，到这个时刻（墙上时钟秒）之前不再刷新、直接用旧文件（只在内存） */
} dent;

typedef struct {
    char *base;
    char *url;
    uint64_t exp_ms; /* 单调时钟 */
} sent;

typedef struct rnode {
    struct rnode *next;
    cc_image_result r;
    char *key;
    cc_req *reqs;
    uint8_t *rgba;
    char *path;
} rnode;

struct cc_img {
    cc_img_host h;
    cc_mutex mu;
    cc_cond work_cv; /* 有新任务或要停止 */
    cc_cond idle_cv; /* 进行中的任务数、下载锁变化 */
    cc_thread th[CC_IMG_THREADS];
    int nth;
    bool stop;
    job *pend_head, *pend_tail;
    job *active; /* 进行中（单链，next 复用） */
    int nactive;
    int net_busy; /* 正在走网络下载的任务数（保留至少 1 线程优先解码本地已缓存图片） */
    uint64_t epoch;
    char *dir;
    /* 磁盘索引 */
    dent *ents;
    size_t nents, capents;
    size_t *ht;       /* 开放寻址散列表（存下标 + 1，0 为空） */
    size_t hcap;
    bool ht_dirty;
    uint64_t bytes;
    uint64_t seq;
    uint64_t index_gen, index_written; /* 索引改动代号 / 已写盘的代号（写盘在 io 锁内比较） */
    int64_t last_flush_s;              /* 上次写盘墙上时钟秒（用于批量下载节流） */
    cc_mutex io;
    /* 正在下载的磁盘键（散列） */
    char (*dl)[33];
    size_t ndl, capdl;
    /* 签名缓存 */
    sent *signs;
    size_t nsigns;
    /* 结果 */
    rnode *res_head, *res_tail;
    size_t nres;
    bool notified;
    rnode *polled_nodes;
    cc_image_result *polled;
    /* 解码器 */
    cc_image_decode_fn dec;
    void *dec_user;
    /* 上限与测试 */
    uint64_t disk_max;
    int64_t sign_ttl_ms; /* -1 按接口 80% */
    int64_t avatar_ttl_s;
    int64_t clock_offset_s;
    void (*test_after_sign)(cc_img *m);
    cc_img_stats st;
};

/* 测试用：之后 n 次删缓存目录按失败处理（模拟 Windows 上文件被占用） */
static int g_wipe_faults;

static char *dup_str(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static char *join2(const char *a, const char *b) {
    size_t al = strlen(a), bl = strlen(b), sl = strlen(SEP);
    char *p = malloc(al + sl + bl + 1);
    if (!p) return NULL;
    memcpy(p, a, al);
    memcpy(p + al, SEP, sl);
    memcpy(p + al + sl, b, bl + 1);
    return p;
}

static int64_t wall_s(cc_img *m) { return (int64_t)time(NULL) + m->clock_offset_s; }

/* ---------------------------------------------------------------- 键 */

static bool id_ok(const char *s) {
    if (!s || !*s || strlen(s) > OWNER_MAX) return false;
    for (; *s; s++) {
        char c = *s;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    }
    return true;
}

static bool version_ok(const char *s) {
    if (!s || !*s || strlen(s) > VERSION_MAX) return false;
    for (; *s; s++)
        if ((unsigned char)*s < 0x20 || *s == 0x7f) return false;
    return true;
}

int cc_img_key(const cc_image_ref *ref, char *out, size_t cap, size_t *base_len) {
    if (!ref || !out || !cap) return CC_ERR_INVALID;
    out[0] = 0;
    if (ref->kind < CC_IMAGE_USER_AVATAR || ref->kind > CC_IMAGE_LINK_PREVIEW || !id_ok(ref->owner) || !version_ok(ref->version) ||
        ref->max_px < 0 || (ref->flags & ~(uint32_t)CC_IMAGE_FILE_ONLY))
        return CC_ERR_INVALID;
    int b = snprintf(out, cap, "%d:%s:%s", ref->kind, ref->owner, ref->version);
    if (b < 0 || (size_t)b >= cap) {
        out[0] = 0;
        return CC_ERR_INVALID;
    }
    int n = snprintf(out + b, cap - (size_t)b, "@%d%s", ref->max_px, (ref->flags & CC_IMAGE_FILE_ONLY) ? "#f" : "");
    if (n < 0 || (size_t)(b + n) >= cap) {
        out[0] = 0;
        return CC_ERR_INVALID;
    }
    if (base_len) *base_len = (size_t)b;
    return 0;
}

static void hash_of(const char *base, size_t len, char out[33]) {
    uint8_t d[32];
    cc_sha256(base, len, d);
    cc_hex_lower(d, 16, out);
    out[32] = 0;
}

static char *path_of(const char *dir, const char *hash) {
    char name[48];
    snprintf(name, sizeof name, "%s.img", hash);
    return join2(dir, name);
}

/* ---------------------------------------------------------------- 磁盘索引（持锁） */

static uint64_t hash_hex_fnv(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    for (; *s; s++) {
        h ^= (uint64_t)(unsigned char)*s;
        h *= 1099511628211ULL;
    }
    return h;
}

static void ht_rebuild(cc_img *m) {
    size_t need = 64;
    while (need < m->nents * 2 + 16) need *= 2;
    if (m->hcap < need) {
        size_t *nh = realloc(m->ht, need * sizeof *nh);
        if (!nh) return;
        m->ht = nh;
        m->hcap = need;
    }
    memset(m->ht, 0, m->hcap * sizeof *m->ht);
    size_t mask = m->hcap - 1;
    for (size_t i = 0; i < m->nents; i++) {
        size_t slot = (size_t)hash_hex_fnv(m->ents[i].hash) & mask;
        while (m->ht[slot]) slot = (slot + 1) & mask;
        m->ht[slot] = i + 1;
    }
    m->ht_dirty = false;
}

static dent *ent_find(cc_img *m, const char *hash) {
    if (!m->nents) return NULL;
    if (m->ht_dirty || m->hcap < m->nents * 2 + 16) ht_rebuild(m);
    if (!m->ht || m->ht_dirty) {
        for (size_t i = 0; i < m->nents; i++)
            if (strcmp(m->ents[i].hash, hash) == 0) return &m->ents[i];
        return NULL;
    }
    size_t mask = m->hcap - 1;
    size_t slot = (size_t)hash_hex_fnv(hash) & mask;
    while (m->ht[slot]) {
        size_t idx = m->ht[slot] - 1;
        if (strcmp(m->ents[idx].hash, hash) == 0) return &m->ents[idx];
        slot = (slot + 1) & mask;
    }
    return NULL;
}

static void ent_remove_at(cc_img *m, size_t i) {
    m->bytes -= m->ents[i].size;
    m->ents[i] = m->ents[--m->nents];
    m->ht_dirty = true;
    m->index_gen++;
}

/* 删除条目与文件（持锁做：避免与同一键的新下载交错） */
static void ent_drop(cc_img *m, const char *hash, bool remove_file) {
    for (size_t i = 0; i < m->nents; i++) {
        if (strcmp(m->ents[i].hash, hash) != 0) continue;
        ent_remove_at(m, i);
        break;
    }
    if (remove_file && m->dir) {
        char *p = path_of(m->dir, hash);
        if (p) cc_path_remove(p);
        free(p);
    }
}

/* 超过上限时按最近使用淘汰（跳过正在用的） */
static void ent_evict(cc_img *m) {
    while (m->nents && (m->bytes > m->disk_max || m->nents > CC_IMG_DISK_ENTRIES)) {
        size_t victim = (size_t)-1;
        for (size_t i = 0; i < m->nents; i++) {
            if (m->ents[i].pins) continue;
            if (victim == (size_t)-1 || m->ents[i].seq < m->ents[victim].seq) victim = i;
        }
        if (victim == (size_t)-1) break;
        char hash[33];
        memcpy(hash, m->ents[victim].hash, sizeof hash);
        ent_drop(m, hash, true);
    }
}

static int ent_add(cc_img *m, const char *hash, uint64_t size, int kind, int pins) {
    dent *e = ent_find(m, hash);
    if (!e) {
        if (m->nents == m->capents) {
            size_t nc = m->capents ? m->capents * 2 : 64;
            dent *n = realloc(m->ents, nc * sizeof *n);
            if (!n) return CC_ERR_NOMEM;
            m->ents = n;
            m->capents = nc;
        }
        e = &m->ents[m->nents++];
        memset(e, 0, sizeof *e);
        memcpy(e->hash, hash, 33);
        m->ht_dirty = true;
    } else {
        m->bytes -= e->size;
    }
    e->size = size;
    e->stored = wall_s(m);
    e->retry_at = 0;
    e->kind = kind;
    e->seq = ++m->seq;
    e->pins += pins;
    m->bytes += size;
    m->index_gen++;
    return 0;
}

static int cmp_seq(const void *a, const void *b) {
    uint64_t x = ((const dent *)a)->seq, y = ((const dent *)b)->seq;
    return x < y ? -1 : x > y;
}

/* 索引文本（持锁生成）：第一行 "chatly-media 1"，之后按最近使用从旧到新 "<散列> <大小> <写入秒> <种类>" */
static char *index_text(cc_img *m, size_t *len) {
    size_t cap = 32 + m->nents * 80;
    char *buf = malloc(cap);
    dent *sorted = m->nents ? malloc(m->nents * sizeof *sorted) : NULL;
    if (!buf || (m->nents && !sorted)) {
        free(buf);
        free(sorted);
        return NULL;
    }
    if (m->nents) {
        memcpy(sorted, m->ents, m->nents * sizeof *sorted);
        qsort(sorted, m->nents, sizeof *sorted, cmp_seq);
    }
    size_t at = (size_t)snprintf(buf, cap, "chatly-media 1\n");
    for (size_t i = 0; i < m->nents; i++)
        if (!sorted[i].bad)
            at += (size_t)snprintf(buf + at, cap - at, "%s %llu %lld %d\n", sorted[i].hash, (unsigned long long)sorted[i].size,
                                   (long long)sorted[i].stored, sorted[i].kind);
    free(sorted);
    *len = at;
    return buf;
}

/* 有改动就写盘（不持 mu；io 锁内比较代号，后生成的不会被先生成的覆盖） */
static void index_flush(cc_img *m) {
    cc_mutex_lock(&m->mu);
    if (!m->dir || m->index_gen == m->index_written) {
        cc_mutex_unlock(&m->mu);
        return;
    }
    uint64_t gen = m->index_gen;
    size_t len = 0;
    char *text = index_text(m, &len);
    char *path = join2(m->dir, CC_IMG_INDEX_NAME);
    cc_mutex_unlock(&m->mu);
    if (text && path) {
        cc_mutex_lock(&m->io);
        cc_mutex_lock(&m->mu);
        bool newer = gen > m->index_written;
        cc_mutex_unlock(&m->mu);
        if (newer) {
            int rc = cc_file_write_atomic(path, text, len);
            if (rc != 0) { /* 没写成（例如目录被外部删掉）：代号不前进，下次写盘时再写（下载前会重建目录） */
                cc_log(CC_LOG_WARN, "image", "write index rc=%d", rc);
            } else {
                cc_mutex_lock(&m->mu);
                if (gen > m->index_written) m->index_written = gen;
                m->last_flush_s = (int64_t)time(NULL);
                cc_mutex_unlock(&m->mu);
            }
        }
        cc_mutex_unlock(&m->io);
    }
    free(text);
    free(path);
}

/* 批量下载节流：索引文件缺失或距上次写盘 ≥2 秒或累计 ≥16 次变更才写盘；detach/free/clear 仍强制写盘。 */
static void index_flush_maybe(cc_img *m) {
    cc_mutex_lock(&m->mu);
    int64_t now_s = (int64_t)time(NULL);
    bool due = m->dir && m->index_gen != m->index_written &&
               (now_s - m->last_flush_s >= 2 || m->index_gen - m->index_written >= 16);
    char *path = (!due && m->dir && m->index_gen != m->index_written) ? join2(m->dir, CC_IMG_INDEX_NAME) : NULL;
    cc_mutex_unlock(&m->mu);
    if (path) {
        due = !cc_path_exists(path);
        free(path);
    }
    if (due) index_flush(m);
}

typedef struct {
    cc_img *m;
    bool fresh;
    char **remove;
    size_t nremove, capremove;
} scan_ctx;

static int scan_fn(void *user, const char *name, uint64_t size, bool is_dir) {
    scan_ctx *s = (scan_ctx *)user;
    cc_img *m = s->m;
    if (strcmp(name, CC_IMG_INDEX_NAME) == 0 && !s->fresh) return 0;
    size_t n = strlen(name);
    bool keep = false;
    if (!is_dir && n == 36 && strcmp(name + 32, ".img") == 0) {
        char hash[33];
        memcpy(hash, name, 32);
        hash[32] = 0;
        dent *e = ent_find(m, hash);
        if (e && e->size == size) {
            e->pins = -1; /* 扫描标记：文件在且大小对得上 */
            keep = true;
        }
    }
    if (keep) return 0;
    if (s->nremove == s->capremove) { /* 没登记的文件（中断留下的 .part、改名前崩溃的临时文件、大小不符的）删掉 */
        size_t nc = s->capremove ? s->capremove * 2 : 16;
        char **p = realloc(s->remove, nc * sizeof *p);
        if (!p) return 0;
        s->remove = p;
        s->capremove = nc;
    }
    s->remove[s->nremove] = dup_str(name);
    if (s->remove[s->nremove]) s->nremove++;
    return 0;
}

/* 加载索引并与目录对账（持锁，attach 时目录里还没有任务在写）。fresh：不读索引（上次手动退出没删完：目录里的旧文件
 * 全部当作没登记的删掉）。返回删不掉的文件数。 */
static size_t index_load(cc_img *m, bool fresh) {
    char *path = join2(m->dir, CC_IMG_INDEX_NAME);
    char *data = NULL;
    size_t len = 0;
    if (path && !fresh && cc_file_read_all(path, (size_t)8 << 20, &data, &len) == 0 && data &&
        strncmp(data, "chatly-media 1\n", 15) == 0) {
        char *p = data + 15;
        while (*p) {
            char *nl = strchr(p, '\n');
            if (nl) *nl = 0;
            char hash[33] = "";
            unsigned long long size = 0;
            long long stored = 0;
            int kind = 0;
            if (sscanf(p, "%32s %llu %lld %d", hash, &size, &stored, &kind) == 4 && strlen(hash) == 32 && !ent_find(m, hash) &&
                ent_add(m, hash, (uint64_t)size, kind, 0) == 0) {
                dent *e = ent_find(m, hash);
                e->stored = (int64_t)stored; /* ent_add 写的是现在：还原 */
            }
            if (!nl) break;
            p = nl + 1;
        }
    }
    free(data);
    scan_ctx s = { m, fresh, NULL, 0, 0 };
    cc_dir_list(m->dir, scan_fn, &s);
    size_t failed = 0;
    for (size_t i = 0; i < s.nremove; i++) {
        bool index_file = fresh && strcmp(s.remove[i], CC_IMG_INDEX_NAME) == 0;
        char *fp = join2(m->dir, s.remove[i]);
        if (!fp || cc_path_remove_tree(fp) != 0) failed += index_file ? 0 : 1;
        free(fp);
        free(s.remove[i]);
    }
    free(s.remove);
    for (size_t i = 0; i < m->nents;) { /* 索引里有、目录里没有（或大小不符已删）的去掉 */
        if (m->ents[i].pins == -1) {
            m->ents[i].pins = 0;
            i++;
        } else {
            ent_remove_at(m, i);
        }
    }
    ent_evict(m);
    m->index_written = 0;
    m->index_gen++;
    free(path);
    return failed;
}

/* ---------------------------------------------------------------- 签名缓存（持锁） */

static void sign_drop(cc_img *m, const char *base) {
    for (size_t i = 0; i < m->nsigns; i++) {
        if (strcmp(m->signs[i].base, base) != 0) continue;
        free(m->signs[i].base);
        free(m->signs[i].url);
        m->signs[i] = m->signs[--m->nsigns];
        return;
    }
}

static void sign_clear(cc_img *m) {
    for (size_t i = 0; i < m->nsigns; i++) {
        free(m->signs[i].base);
        free(m->signs[i].url);
    }
    free(m->signs);
    m->signs = NULL;
    m->nsigns = 0;
}

static char *sign_get(cc_img *m, const char *base) {
    uint64_t now = cc_now_ms();
    for (size_t i = 0; i < m->nsigns; i++) {
        if (strcmp(m->signs[i].base, base) != 0) continue;
        if (now >= m->signs[i].exp_ms) { /* 本地有效期到了：当作没有，重新换 */
            sign_drop(m, base);
            return NULL;
        }
        return dup_str(m->signs[i].url);
    }
    return NULL;
}

static void sign_put(cc_img *m, const char *base, const char *url, int expires_s) {
    sign_drop(m, base);
    int64_t ttl = m->sign_ttl_ms >= 0 ? m->sign_ttl_ms : (int64_t)expires_s * 800; /* 接口有效期的 80% */
    if (ttl <= 0) return;
    if (!m->signs) {
        m->signs = calloc(SIGN_CACHE_MAX, sizeof *m->signs);
        if (!m->signs) return;
    }
    if (m->nsigns == SIGN_CACHE_MAX) { /* 满了：丢最早过期的 */
        size_t v = 0;
        for (size_t i = 1; i < m->nsigns; i++)
            if (m->signs[i].exp_ms < m->signs[v].exp_ms) v = i;
        free(m->signs[v].base);
        free(m->signs[v].url);
        m->signs[v] = m->signs[--m->nsigns];
    }
    sent *s = &m->signs[m->nsigns];
    s->base = dup_str(base);
    s->url = dup_str(url);
    s->exp_ms = cc_now_ms() + (uint64_t)ttl;
    if (s->base && s->url) {
        m->nsigns++;
    } else {
        free(s->base);
        free(s->url);
    }
}

/* ---------------------------------------------------------------- 结果 */

static void job_free(job *j) {
    if (!j) return;
    free(j->key);
    free(j->owner);
    free(j->version);
    free(j->reqs);
    cc_net_cancel_free(j->cancel);
    free(j);
}

/* 推一条结果（持锁）；返回 true 表示需要通知界面（队列刚从空变成非空、还没通知过） */
static bool push_result(cc_img *m, const char *key, const cc_req *reqs, size_t nreqs, int status, int32_t code, int w, int h,
                        uint8_t *rgba, const char *path) {
    rnode *n = calloc(1, sizeof *n);
    if (n) {
        n->key = dup_str(key);
        n->reqs = nreqs ? malloc(nreqs * sizeof *n->reqs) : NULL;
        n->path = path ? dup_str(path) : NULL;
    }
    if (!n || !n->key || (nreqs && !n->reqs) || (path && !n->path)) {
        if (n) {
            free(n->key);
            free(n->reqs);
            free(n->path);
            free(n);
        }
        free(rgba);
        cc_log(CC_LOG_ERROR, "image", "result: out of memory");
        return false;
    }
    if (nreqs) memcpy(n->reqs, reqs, nreqs * sizeof *reqs);
    n->rgba = rgba;
    n->r.key = n->key;
    n->r.reqs = n->reqs;
    n->r.nreqs = nreqs;
    n->r.status = status;
    n->r.code = code;
    n->r.w = rgba ? w : 0;
    n->r.h = rgba ? h : 0;
    n->r.rgba = rgba;
    n->r.path = n->path;
    if (m->res_tail) m->res_tail->next = n;
    else m->res_head = n;
    m->res_tail = n;
    m->nres++;
    if (m->notified) return false;
    m->notified = true;
    return true;
}

static void notify(cc_img *m, bool need, size_t pending) {
    if (need && m->h.ready) m->h.ready(m->h.ctx, pending);
}

static void free_nodes(rnode *n) {
    while (n) {
        rnode *next = n->next;
        free(n->key);
        free(n->reqs);
        free(n->rgba);
        free(n->path);
        free(n);
        n = next;
    }
}

/* ---------------------------------------------------------------- 下载 */

static bool dl_has(cc_img *m, const char *hash) {
    for (size_t i = 0; i < m->ndl; i++)
        if (strcmp(m->dl[i], hash) == 0) return true;
    return false;
}

static bool dl_add(cc_img *m, const char *hash) {
    if (m->ndl == m->capdl) {
        size_t nc = m->capdl ? m->capdl * 2 : 8;
        char(*n)[33] = realloc(m->dl, nc * sizeof *n);
        if (!n) return false;
        m->dl = n;
        m->capdl = nc;
    }
    memcpy(m->dl[m->ndl++], hash, 33);
    return true;
}

static void dl_remove(cc_img *m, const char *hash) {
    for (size_t i = 0; i < m->ndl; i++) {
        if (strcmp(m->dl[i], hash) != 0) continue;
        memcpy(m->dl[i], m->dl[--m->ndl], 33);
        break;
    }
    cc_cond_broadcast(&m->idle_cv);
}

static bool job_dead(cc_img *m, const job *j) { return m->stop || j->nreqs == 0 || j->epoch != m->epoch; }

/* 换签名：0 成功并写 *url；否则 CC_IMAGE_* */
static int sign(cc_img *m, job *j, const char *base, char **url, int32_t *code) {
    char path[600];
    cc_api_kv q[2];
    size_t nq = 0;
    char exp[16];
    bool want_location = false;
    int expires = j->kind == CC_IMAGE_ATTACHMENT ? CC_IMG_ATTACH_EXPIRES : CC_IMG_AVATAR_EXPIRES;
    snprintf(exp, sizeof exp, "%d", expires);
    if (j->kind == CC_IMAGE_USER_AVATAR) {
        snprintf(path, sizeof path, "/users/%s/avatar/url", j->owner);
    } else if (j->kind == CC_IMAGE_ROOM_AVATAR) {
        snprintf(path, sizeof path, "/rooms/%s/avatar/url", j->owner);
    } else if (j->kind == CC_IMAGE_STICKER) {
        snprintf(path, sizeof path, "/emoji-packs/download-url");
        q[nq].key = "object_key";
        q[nq++].value = j->version;
    } else if (j->kind == CC_IMAGE_LINK_PREVIEW) {
        snprintf(path, sizeof path, "/link-previews/image"); /* 302 + Location（签名地址），没有 expires 参数 */
        q[nq].key = "key";
        q[nq++].value = j->version;
        want_location = true;
    } else {
        snprintf(path, sizeof path, "/rooms/%s/messages/attachments/download", j->owner);
        q[nq].key = "key";
        q[nq++].value = j->version;
    }
    if (!want_location) {
        q[nq].key = "expires_in_seconds";
        q[nq++].value = exp;
    }
    cc_api_req req = { 0 };
    req.want_location = want_location;
    req.path = path;
    req.query = q;
    req.nquery = nq;
    req.cancel = j->cancel;
    cc_api_result r;
    cc_mutex_lock(&m->mu);
    m->st.signs++;
    cc_mutex_unlock(&m->mu);
    int rc = m->h.call(m->h.ctx, &req, &r);
    int st;
    if (rc != 0) {
        *code = r.has_code && r.code >= INT32_MIN && r.code <= INT32_MAX && r.code ? (int32_t)r.code
                : r.net_err                                                        ? r.net_err
                                                                                   : (int32_t)r.status;
        if (r.fail == CC_FAIL_CANCELLED) st = CC_IMAGE_CANCELLED;
        else if (r.fail == CC_FAIL_NOT_FOUND || r.fail == CC_FAIL_FORBIDDEN) st = CC_IMAGE_NOT_FOUND;
        else {
            st = CC_IMAGE_FAILED;
            cc_log(CC_LOG_WARN, "image", "sign failed kind=%d owner=%s status=%ld net=%d fail=%d", j->kind, j->owner,
                   r.status, r.net_err, r.fail);
        }
    } else {
        const cj_val *ok = want_location ? NULL : cj_obj_get(r.payload, "success");
        const char *u = want_location ? r.location : cj_get_str(cj_obj_get(r.payload, "download_url"));
        if ((ok && cj_is_bool(ok) && !cj_get_bool(ok)) || !u || !*u) {
            st = CC_IMAGE_NOT_FOUND; /* 没有头像：success=false 且没有地址 */
            *code = (int32_t)r.status;
        } else if (strncmp(u, "http://", 7) != 0 && strncmp(u, "https://", 8) != 0) {
            st = CC_IMAGE_FAILED;
            *code = CC_ERR_PROTOCOL;
            cc_log(CC_LOG_WARN, "image", "sign bad url scheme kind=%d owner=%s", j->kind, j->owner);
        } else {
            *url = dup_str(u);
            st = *url ? 0 : CC_IMAGE_FAILED;
            if (*url) {
                if (m->test_after_sign) m->test_after_sign(m);
                cc_mutex_lock(&m->mu);
                if (j->epoch == m->epoch) sign_put(m, base, u, expires); /* 期间退出或换了账号：不留给新会话 */
                cc_mutex_unlock(&m->mu);
            } else {
                *code = CC_ERR_NOMEM;
            }
        }
    }
    cc_api_result_free(&r);
    return st;
}

/* 换签名并下载到 path（失败时不留目标文件）；签名缓存里的地址过期或下载报签名失效时重新换一次 */
static int fetch(cc_img *m, job *j, const char *base, const char *path, int32_t *code) {
    cc_mutex_lock(&m->mu);
    char *url = sign_get(m, base);
    cc_mutex_unlock(&m->mu);
    bool resigned = false;
    for (;;) {
        if (!url) {
            int st = sign(m, j, base, &url, code);
            if (st) return st;
        }
        cc_xfer_dl_job dj = { 0 };
        dj.url = url;
        dj.dest_path = path;
        dj.max_size = CC_IMG_FILE_MAX;
        dj.stall_ms = 30000;
        dj.max_retries = 2;
        dj.cancel = j->cancel;
        cc_xfer_result xr;
        memset(&xr, 0, sizeof xr);
        cc_mutex_lock(&m->mu);
        m->st.downloads++;
        cc_mutex_unlock(&m->mu);
        int rc = cc_xfer_download(m->h.net, &dj, &xr);
        free(url);
        url = NULL;
        if (rc == 0) return CC_IMAGE_OK;
        *code = xr.status ? (int32_t)xr.status : rc;
        if (rc != CC_ERR_ABORTED || !cc_net_cancel_fired(j->cancel))
            cc_log(CC_LOG_WARN, "image", "download failed kind=%d owner=%s rc=%d status=%ld", j->kind, j->owner, rc,
                   xr.status);
        if (rc == CC_ERR_EXPIRED) { /* 签名失效（401/403/410）：丢掉缓存的地址，换一次再下 */
            cc_mutex_lock(&m->mu);
            sign_drop(m, base);
            cc_mutex_unlock(&m->mu);
            if (resigned) return CC_IMAGE_FAILED;
            resigned = true;
            continue;
        }
        if (rc == CC_ERR_ABORTED) return cc_net_cancel_fired(j->cancel) ? CC_IMAGE_CANCELLED : CC_IMAGE_FAILED;
        if (rc == CC_ERR_TOO_BIG) return CC_IMAGE_TOO_BIG;
        if (rc == CC_ERR_REJECTED && xr.status == 404) {
            cc_mutex_lock(&m->mu);
            sign_drop(m, base);
            cc_mutex_unlock(&m->mu);
            return CC_IMAGE_NOT_FOUND;
        }
        return CC_IMAGE_FAILED;
    }
}

static int file_size(const char *path, uint64_t *size) {
    cc_file *f = NULL;
    int rc = cc_file_open_read(path, &f);
    if (rc == 0) {
        rc = cc_file_size(f, size);
        cc_file_close(f);
    }
    return rc;
}

static bool file_present(const char *path) {
    uint64_t size = 0;
    return file_size(path, &size) == 0;
}

/* 执行一次（不持锁进来、不持锁出去）。成功时 *px 为解码结果（FILE_ONLY 为空），*out_path 为缓存文件。
 * *again：缓存文件在解码时不见了（被外部删掉）——条目已去掉，调用方再执行一次（重新下载）。 */
static int run_once(cc_img *m, job *j, int32_t *code, cc_image_pixels *px, char **out_path, bool *again) {
    *code = 0;
    memset(px, 0, sizeof *px);
    *out_path = NULL;
    *again = false;
    const char *key = j->key;
    char base[OWNER_MAX + VERSION_MAX + 32];
    memcpy(base, key, j->base_len);
    base[j->base_len] = 0;
    char hash[33];
    hash_of(base, j->base_len, hash);

    cc_mutex_lock(&m->mu);
    if (job_dead(m, j)) {
        cc_mutex_unlock(&m->mu);
        return CC_IMAGE_CANCELLED;
    }
    if (!m->dir) {
        cc_mutex_unlock(&m->mu);
        *code = CC_ERR_INVALID;
        return CC_IMAGE_FAILED; /* 没有登录或账号数据没打开 */
    }
    char *dir = dup_str(m->dir);
    char *path = dir ? path_of(dir, hash) : NULL;
    if (!path) {
        cc_mutex_unlock(&m->mu);
        free(dir);
        *code = CC_ERR_NOMEM;
        return CC_IMAGE_FAILED;
    }
    /* 文件在不在：锁外看（文件 I/O 不持 mu）；等过别的任务后重新看。看完到持锁之间被外部删掉的窄窗口：解码任务按
     * gone 重新下载；FILE_ONLY 不另外兜底，与“交出路径之后才被外部删掉”一样（下次请求的命中检查会重新下载）。 */
    cc_mutex_unlock(&m->mu);
    bool present = file_present(path);
    cc_mutex_lock(&m->mu);
    dent *e;
    for (;;) {
        bool waited = false;
        for (;;) { /* 同一个键别的任务正在下载，或解不出来的文件还有任务在用：等 */
            e = ent_find(m, hash);
            if (job_dead(m, j) || !(dl_has(m, hash) || (e && e->bad && e->pins > 0))) break;
            cc_cond_wait(&m->idle_cv, &m->mu);
            waited = true;
        }
        if (!waited || job_dead(m, j)) break;
        cc_mutex_unlock(&m->mu);
        present = file_present(path);
        cc_mutex_lock(&m->mu);
    }
    if (job_dead(m, j)) {
        cc_mutex_unlock(&m->mu);
        free(dir);
        free(path);
        return CC_IMAGE_CANCELLED;
    }
    if (e && e->bad) { /* 用它的任务都结束了（正常已在结束时删掉）：按没有处理 */
        ent_drop(m, hash, true);
        e = NULL;
    }
    /* 命中：文件要真的在（被外部删掉的当没命中、重新下载，条目保留到下载有结果）。
     * 头像过期且没有任务在用：重新下载覆盖；下载失败（离线、服务端错误）时继续用旧文件。 */
    bool hit = false, stale = false;
    int64_t now_s = wall_s(m);
    if (e && !present) {
        e = NULL; /* 重新下载；条目保留（可能有别的任务 pins 着它），下载结果出来再更新或删除 */
    } else if (e && e->kind != CC_IMAGE_ATTACHMENT && e->kind != CC_IMAGE_LINK_PREVIEW /* 封面按内容寻址，不随时间刷新 */ &&
               !e->pins && now_s - e->stored >= m->avatar_ttl_s && now_s >= e->retry_at) {
        stale = true;
    } else if (e) {
        hit = true;
    }
    if (hit) {
        e->pins++;
        e->seq = ++m->seq;
        m->index_gen++;
        m->st.disk_hits++;
    } else if (!dl_add(m, hash)) {
        cc_mutex_unlock(&m->mu);
        free(dir);
        free(path);
        *code = CC_ERR_NOMEM;
        return CC_IMAGE_FAILED;
    }
    cc_mutex_unlock(&m->mu);

    int st = CC_IMAGE_OK;
    if (!hit) {
        cc_mutex_lock(&m->mu);
        m->net_busy++;
        cc_mutex_unlock(&m->mu);
        int mk = cc_path_mkdirs(dir); /* 目录在运行中被外部删掉：重建，.part 才建得出来 */
        st = mk == 0 ? fetch(m, j, base, path, code) : CC_IMAGE_FAILED;
        cc_mutex_lock(&m->mu);
        m->net_busy--;
        cc_cond_broadcast(&m->work_cv);
        cc_mutex_unlock(&m->mu);
        if (mk != 0) *code = mk;
        uint64_t size = 0;
        int src = st == CC_IMAGE_OK ? file_size(path, &size) : 0;
        bool have_file = st != CC_IMAGE_OK && file_present(path); /* 失败时旧文件还在不在（锁外看） */
        cc_mutex_lock(&m->mu);
        dl_remove(m, hash);
        bool moved = j->epoch != m->epoch || !m->dir || strcmp(m->dir, dir) != 0;
        e = moved ? NULL : ent_find(m, hash);
        if (st == CC_IMAGE_OK && src != 0) {
            st = CC_IMAGE_FAILED;
            *code = src;
        } else if (st == CC_IMAGE_OK && moved) {
            st = CC_IMAGE_CANCELLED; /* 期间退出或换了账号：不登记（文件留在旧目录，下次打开时对账删掉） */
        } else if (st == CC_IMAGE_OK) {
            if (ent_add(m, hash, size, j->kind, 1) != 0) {
                st = CC_IMAGE_FAILED;
                *code = CC_ERR_NOMEM;
                cc_path_remove(path);
            } else {
                ent_evict(m);
            }
        } else if (stale && st == CC_IMAGE_FAILED && e && !e->bad && have_file) {
            st = CC_IMAGE_OK; /* 过期头像刷新失败：继续用旧文件（不更新写入时间）；退避一段时间再试，期间不再先等刷新失败 */
            *code = 0;
            e->pins++;
            e->seq = ++m->seq;
            e->retry_at = wall_s(m) + CC_IMG_STALE_RETRY_S;
            m->index_gen++;
            m->st.stale_fallbacks++;
        } else if (e && !e->pins && (st == CC_IMAGE_NOT_FOUND || !have_file)) {
            ent_drop(m, hash, true); /* 对象没了，或文件已不在：条目去掉 */
        }
        cc_mutex_unlock(&m->mu);
        if (st == CC_IMAGE_OK) index_flush_maybe(m);
    }
    if (st != CC_IMAGE_OK) {
        free(dir);
        free(path);
        return st;
    }

    bool decoded = false;
    if (!(j->flags & CC_IMAGE_FILE_ONLY)) {
        cc_mutex_lock(&m->mu);
        cc_image_decode_fn dec = m->dec;
        void *du = m->dec_user;
        m->st.decodes += dec ? 1 : 0;
        cc_mutex_unlock(&m->mu);
        if (!dec) {
            st = CC_IMAGE_UNSUPPORTED;
        } else {
            decoded = true;
            st = dec(du, path, j->max_px, px);
            if (st == CC_IMAGE_OK && (!px->rgba || px->w <= 0 || px->h <= 0)) st = CC_IMAGE_CORRUPT;
            if (st != CC_IMAGE_OK) {
                free(px->rgba);
                memset(px, 0, sizeof *px);
                if (st < CC_IMAGE_OK || st > CC_IMAGE_TOO_BIG || st == CC_IMAGE_NOT_FOUND || st == CC_IMAGE_CANCELLED)
                    st = CC_IMAGE_FAILED;
            }
        }
    }
    bool gone = decoded && st == CC_IMAGE_FAILED && !file_present(path); /* 解码时文件被外部删掉（锁外看） */
    cc_mutex_lock(&m->mu);
    e = ent_find(m, hash);
    if (e && e->pins > 0) e->pins--;
    bool flush = false, redo = gone;
    if (e && (st == CC_IMAGE_CORRUPT || e->bad || gone)) {
        if (e->pins == 0) {
            /* 解不出来的不留：连文件删除，下次重新下载。别的任务把它判成损坏、本任务却成功了（最后一个用完）：
             * 文件照删，本任务不能交出已删的路径——重新下载一次 */
            if (e->bad && st == CC_IMAGE_OK) redo = true;
            ent_drop(m, hash, !gone);
            flush = true;
        } else if (st == CC_IMAGE_CORRUPT) {
            e->bad = true; /* 还有任务在用这个文件：最后一个用完时删（期间同键的新任务等它） */
        }
    }
    cc_mutex_unlock(&m->mu);
    if (flush) index_flush_maybe(m);
    if (redo) {
        *again = true;
        if (st == CC_IMAGE_OK) {
            free(px->rgba);
            memset(px, 0, sizeof *px);
            st = CC_IMAGE_FAILED;
            *code = CC_ERR_IO;
        }
    }
    if (st == CC_IMAGE_OK) *out_path = path;
    else free(path);
    free(dir);
    return st;
}

/* 执行一个任务：缓存文件在解码时被外部删掉时重新下载一次 */
static int run_job(cc_img *m, job *j, int32_t *code, cc_image_pixels *px, char **out_path) {
    bool again = false;
    int st = run_once(m, j, code, px, out_path, &again);
    if (again) {
        cc_mutex_lock(&m->mu);
        m->st.heals++;
        cc_mutex_unlock(&m->mu);
        st = run_once(m, j, code, px, out_path, &again);
    }
    return st;
}

static job *pick_next_job(cc_img *m) {
    /* 网络下载已占满 CC_IMG_THREADS-1 线程时，优先挑磁盘已命中的任务解码，避免慢下载饿死本地缓存图。 */
    if (m->net_busy >= CC_IMG_THREADS - 1 && m->pend_head && m->pend_head->next && m->dir) {
        job *prev = NULL;
        for (job *cur = m->pend_head; cur; prev = cur, cur = cur->next) {
            char h[33];
            hash_of(cur->key, cur->base_len, h);
            if (ent_find(m, h)) {
                if (prev) prev->next = cur->next;
                else m->pend_head = cur->next;
                if (m->pend_tail == cur) m->pend_tail = prev;
                cur->next = NULL;
                return cur;
            }
        }
    }
    job *j = m->pend_head;
    m->pend_head = j->next;
    if (!m->pend_head) m->pend_tail = NULL;
    j->next = NULL;
    return j;
}

static void worker(void *p) {
    cc_img *m = (cc_img *)p;
    cc_mutex_lock(&m->mu);
    for (;;) {
        while (!m->stop && !m->pend_head) cc_cond_wait(&m->work_cv, &m->mu);
        if (m->stop) break;
        job *j = pick_next_job(m);
        j->next = m->active;
        m->active = j;
        m->nactive++;
        j->cancel = cc_net_cancel_new();
        cc_mutex_unlock(&m->mu);

        int32_t code = 0;
        cc_image_pixels px;
        char *path = NULL;
        int st = j->cancel ? run_job(m, j, &code, &px, &path) : CC_IMAGE_FAILED;
        if (!j->cancel) {
            code = CC_ERR_NOMEM;
            memset(&px, 0, sizeof px);
        }

        cc_mutex_lock(&m->mu);
        for (job **pp = &m->active; *pp; pp = &(*pp)->next) {
            if (*pp != j) continue;
            *pp = j->next;
            break;
        }
        m->nactive--;
        if (j->epoch != m->epoch || m->stop) st = CC_IMAGE_CANCELLED;
        bool need = false;
        if (j->nreqs) {
            need = push_result(m, j->key, j->reqs, j->nreqs, st, st == CC_IMAGE_OK ? 0 : code, px.w, px.h,
                               st == CC_IMAGE_OK ? px.rgba : NULL, st == CC_IMAGE_OK ? path : NULL);
            if (st == CC_IMAGE_OK) px.rgba = NULL; /* 所有权已交给结果 */
        }
        size_t pending = m->nres;
        cc_cond_broadcast(&m->idle_cv);
        cc_mutex_unlock(&m->mu);
        free(px.rgba);
        free(path);
        job_free(j);
        notify(m, need, pending);
        cc_mutex_lock(&m->mu);
    }
    cc_mutex_unlock(&m->mu);
}

/* ---------------------------------------------------------------- 公开 */

cc_img *cc_img_new(const cc_img_host *host) {
    if (!host || !host->call) return NULL;
    cc_img *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->h = *host;
    cc_mutex_init(&m->mu);
    cc_mutex_init(&m->io);
    cc_cond_init(&m->work_cv);
    cc_cond_init(&m->idle_cv);
    m->disk_max = CC_IMG_DISK_MAX;
    m->sign_ttl_ms = -1;
    m->avatar_ttl_s = CC_IMG_AVATAR_TTL_S;
    m->epoch = 1;
    return m;
}

/* 取消全部（持锁）：排队的以 CANCELLED 结束，进行中的 fire；返回是否需要通知 */
static bool cancel_all(cc_img *m) {
    bool need = false;
    job *j = m->pend_head;
    m->pend_head = m->pend_tail = NULL;
    while (j) {
        job *next = j->next;
        if (j->nreqs && push_result(m, j->key, j->reqs, j->nreqs, CC_IMAGE_CANCELLED, CC_ERR_ABORTED, 0, 0, NULL, NULL))
            need = true;
        job_free(j);
        j = next;
    }
    for (job *a = m->active; a; a = a->next)
        if (a->cancel) cc_net_cancel_fire(a->cancel);
    cc_cond_broadcast(&m->idle_cv);
    return need;
}

void cc_img_free(cc_img *m) {
    if (!m) return;
    cc_mutex_lock(&m->mu);
    m->stop = true;
    m->epoch++;
    cancel_all(m);
    cc_cond_broadcast(&m->work_cv);
    cc_mutex_unlock(&m->mu);
    for (int i = 0; i < m->nth; i++) cc_thread_join(&m->th[i]);
    index_flush(m);
    for (size_t i = 0; i < m->nsigns; i++) {
        free(m->signs[i].base);
        free(m->signs[i].url);
    }
    free(m->signs);
    free(m->ents);
    free(m->ht);
    free(m->dl);
    free(m->dir);
    free_nodes(m->res_head);
    free_nodes(m->polled_nodes);
    free(m->polled);
    cc_cond_destroy(&m->work_cv);
    cc_cond_destroy(&m->idle_cv);
    cc_mutex_destroy(&m->io);
    cc_mutex_destroy(&m->mu);
    free(m);
}

void cc_img_set_decoder(cc_img *m, cc_image_decode_fn fn, void *user) {
    if (!m) return;
    cc_mutex_lock(&m->mu);
    m->dec = fn;
    m->dec_user = user;
    cc_mutex_unlock(&m->mu);
}

void cc_img_detach(cc_img *m, bool wipe) {
    if (!m) return;
    cc_mutex_lock(&m->mu);
    m->epoch++;
    bool need = cancel_all(m);
    size_t pending = m->nres;
    while (m->nactive > 0) cc_cond_wait(&m->idle_cv, &m->mu); /* 进行中的任务停下（取消后很快）才动目录 */
    /* 先摘下目录（之后到的请求看不到它），再在锁外写索引或删目录 */
    char *dir = m->dir;
    m->dir = NULL;
    size_t len = 0;
    char *text = dir && !wipe && m->index_gen != m->index_written ? index_text(m, &len) : NULL;
    m->nents = 0;
    m->ht_dirty = true;
    m->bytes = 0;
    m->index_gen = m->index_written = 0;
    sign_clear(m); /* 签名地址按账号授权，换账号后不能再用 */
    cc_mutex_unlock(&m->mu);
    notify(m, need, pending);
    if (text) {
        char *path = join2(dir, CC_IMG_INDEX_NAME);
        cc_mutex_lock(&m->io);
        int rc = path ? cc_file_write_atomic(path, text, len) : CC_ERR_NOMEM;
        cc_mutex_unlock(&m->io);
        if (rc != 0) cc_log(CC_LOG_WARN, "image", "write index on detach rc=%d", rc);
        free(path);
        free(text);
    }
    if (dir && wipe) {
        int rc = cc_img_wipe_dir(dir);
        if (rc != 0) cc_log(CC_LOG_WARN, "image", "wipe media cache rc=%d (marked, retry on next login)", rc);
    }
    free(dir);
}

/* <媒体目录>-clear.dat：手动退出删缓存没删完的标记（在账号目录里，与 media 同级） */
static char *wipe_mark_of(const char *dir) {
    size_t n = strlen(dir);
    char *p = malloc(n + sizeof CC_IMG_WIPE_MARK_SUFFIX);
    if (p) {
        memcpy(p, dir, n);
        memcpy(p + n, CC_IMG_WIPE_MARK_SUFFIX, sizeof CC_IMG_WIPE_MARK_SUFFIX);
    }
    return p;
}

static int remove_tree_t(const char *dir) {
    if (__atomic_load_n(&g_wipe_faults, __ATOMIC_ACQUIRE) > 0) {
        __atomic_sub_fetch(&g_wipe_faults, 1, __ATOMIC_ACQ_REL);
        return CC_ERR_IO;
    }
    return cc_path_remove_tree(dir);
}

int cc_img_wipe_dir(const char *dir) {
    if (!dir || !*dir) return CC_ERR_INVALID;
    char *mark = wipe_mark_of(dir);
    if (!mark) return CC_ERR_NOMEM;
    int rc = 0;
    if (cc_path_exists(dir)) {
        int mr = cc_file_write_atomic(mark, "1\n", 2); /* 先落标记：删到一半崩溃或文件被占用时，下次登录接着删 */
        if (mr != 0) cc_log(CC_LOG_WARN, "image", "write wipe mark rc=%d", mr);
        rc = remove_tree_t(dir);
    }
    if (rc == 0) rc = cc_path_remove(mark);
    free(mark);
    return rc;
}

int cc_img_mark_wipe(const char *dir) {
    if (!dir || !*dir) return CC_ERR_INVALID;
    if (!cc_path_exists(dir)) return 0;
    char *mark = wipe_mark_of(dir);
    if (!mark) return CC_ERR_NOMEM;
    int rc = cc_file_write_atomic(mark, "1\n", 2);
    free(mark);
    return rc;
}

void cc_img_cache_stats(cc_img *m, uint64_t by_kind[8]) {
    memset(by_kind, 0, sizeof(uint64_t) * 8);
    if (!m) return;
    cc_mutex_lock(&m->mu);
    for (size_t i = 0; i < m->nents; i++)
        if (!m->ents[i].bad && m->ents[i].kind >= 0 && m->ents[i].kind < 8) by_kind[m->ents[i].kind] += m->ents[i].size;
    cc_mutex_unlock(&m->mu);
}

uint64_t cc_img_cache_clear(cc_img *m, unsigned kinds) {
    uint64_t freed = 0;
    if (!m || !kinds) return 0;
    cc_mutex_lock(&m->mu);
    for (size_t i = m->nents; i-- > 0;) { /* 向前走：删除会把末尾的条目换到 i（它已被检查过） */
        dent *e = &m->ents[i];
        if (e->pins || e->bad || e->kind < 0 || e->kind >= 32 || !((kinds >> e->kind) & 1u)) continue;
        char hash[33];
        memcpy(hash, e->hash, sizeof hash);
        freed += e->size;
        ent_drop(m, hash, true);
    }
    cc_mutex_unlock(&m->mu);
    index_flush(m);
    return freed;
}

void cc_img_attach(cc_img *m, const char *media_dir) {
    if (!m) return;
    cc_mutex_lock(&m->mu);
    bool had = m->dir != NULL;
    bool same = had && media_dir && strcmp(m->dir, media_dir) == 0;
    cc_mutex_unlock(&m->mu);
    if (same) return; /* 同一账号重新登录：目录正在用，不重载、不按标记删（标记留给下次真正打开时） */
    if (had) cc_img_detach(m, false);
    if (!media_dir) return;
    /* 上次手动退出没删完：先接着删；还删不掉（文件被占用）就不读旧索引、把目录里的旧文件逐个删，全删掉才去标记 */
    char *mark = wipe_mark_of(media_dir);
    bool fresh = mark && cc_path_exists(mark) && cc_img_wipe_dir(media_dir) != 0;
    int rc = cc_path_mkdirs(media_dir);
    if (rc != 0) {
        cc_log(CC_LOG_WARN, "image", "create media dir rc=%d, disk cache off", rc);
        free(mark);
        return;
    }
    cc_mutex_lock(&m->mu);
    m->dir = dup_str(media_dir);
    size_t left = m->dir ? index_load(m, fresh) : 1;
    cc_mutex_unlock(&m->mu);
    if (fresh && left == 0) cc_path_remove(mark);
    free(mark);
    index_flush(m);
}

cc_req cc_img_request(cc_img *m, const cc_image_ref *ref) {
    if (!m) return 0;
    char key[OWNER_MAX + VERSION_MAX + 64];
    size_t base_len = 0;
    if (cc_img_key(ref, key, sizeof key, &base_len) != 0) return 0;
    cc_req req = m->h.new_req ? m->h.new_req(m->h.ctx) : 0;
    if (!req) return 0;
    cc_mutex_lock(&m->mu);
    if (m->stop) {
        cc_mutex_unlock(&m->mu);
        return 0;
    }
    while (m->nth < CC_IMG_THREADS) { /* 第一次请求时启动图片线程 */
        if (cc_thread_start(&m->th[m->nth], worker, m) != 0) break;
        m->nth++;
    }
    if (m->nth == 0) {
        cc_mutex_unlock(&m->mu);
        return 0;
    }
    job *j = NULL;
    for (job *p = m->pend_head; p && !j; p = p->next)
        if (strcmp(p->key, key) == 0) j = p;
    for (job *p = m->active; p && !j; p = p->next) /* 进行中的同键任务：还没被整体取消就并进去 */
        if (strcmp(p->key, key) == 0 && p->nreqs && p->epoch == m->epoch) j = p;
    bool fresh = false;
    if (!j) {
        j = calloc(1, sizeof *j);
        if (j) {
            j->key = dup_str(key);
            j->base_len = base_len;
            j->kind = ref->kind;
            j->owner = dup_str(ref->owner);
            j->version = dup_str(ref->version);
            j->max_px = ref->max_px;
            j->flags = ref->flags;
            j->epoch = m->epoch;
        }
        if (!j || !j->key || !j->owner || !j->version) {
            job_free(j);
            cc_mutex_unlock(&m->mu);
            return 0;
        }
        fresh = true;
    }
    if (j->nreqs == j->capreqs) {
        size_t nc = j->capreqs ? j->capreqs * 2 : 2;
        cc_req *n = realloc(j->reqs, nc * sizeof *n);
        if (!n) {
            if (fresh) job_free(j);
            cc_mutex_unlock(&m->mu);
            return 0;
        }
        j->reqs = n;
        j->capreqs = nc;
    }
    j->reqs[j->nreqs++] = req;
    if (fresh) {
        if (m->pend_tail) m->pend_tail->next = j;
        else m->pend_head = j;
        m->pend_tail = j;
        cc_cond_signal(&m->work_cv);
    }
    cc_mutex_unlock(&m->mu);
    return req;
}

static bool take_req(job *j, cc_req req) {
    for (size_t i = 0; i < j->nreqs; i++) {
        if (j->reqs[i] != req) continue;
        memmove(&j->reqs[i], &j->reqs[i + 1], (j->nreqs - i - 1) * sizeof *j->reqs);
        j->nreqs--;
        return true;
    }
    return false;
}

bool cc_img_cancel(cc_img *m, cc_req req) {
    if (!m || !req) return false;
    cc_mutex_lock(&m->mu);
    bool found = false;
    char *key = NULL;
    job *prev = NULL;
    for (job *j = m->pend_head; j && !found; prev = j, j = j->next) {
        if (!take_req(j, req)) continue;
        found = true;
        key = dup_str(j->key);
        if (j->nreqs == 0) { /* 没人要了：移出队列 */
            if (prev) prev->next = j->next;
            else m->pend_head = j->next;
            if (m->pend_tail == j) m->pend_tail = prev;
            job_free(j);
        }
        break;
    }
    for (job *j = m->active; j && !found; j = j->next) {
        if (!take_req(j, req)) continue;
        found = true;
        key = dup_str(j->key);
        if (j->nreqs == 0 && j->cancel) cc_net_cancel_fire(j->cancel);
        cc_cond_broadcast(&m->idle_cv); /* 等下载锁的任务据此放弃 */
    }
    bool need = false;
    if (found) need = push_result(m, key ? key : "", &req, 1, CC_IMAGE_CANCELLED, CC_ERR_ABORTED, 0, 0, NULL, NULL);
    size_t pending = m->nres;
    cc_mutex_unlock(&m->mu);
    free(key);
    notify(m, need, pending);
    return found;
}

size_t cc_img_poll(cc_img *m, const cc_image_result **out) {
    if (out) *out = NULL;
    if (!m) return 0;
    free_nodes(m->polled_nodes);
    free(m->polled);
    m->polled_nodes = NULL;
    m->polled = NULL;
    cc_mutex_lock(&m->mu);
    rnode *head = m->res_head;
    size_t n = m->nres;
    m->res_head = m->res_tail = NULL;
    m->nres = 0;
    m->notified = false;
    cc_mutex_unlock(&m->mu);
    if (!n) return 0;
    cc_image_result *arr = malloc(n * sizeof *arr);
    if (!arr) { /* 内存不足：丢掉这批（界面按超时重试） */
        free_nodes(head);
        return 0;
    }
    size_t i = 0;
    for (rnode *p = head; p && i < n; p = p->next) arr[i++] = p->r;
    m->polled_nodes = head;
    m->polled = arr;
    if (out) *out = arr;
    return i;
}

/* ---------------------------------------------------------------- 测试 */

void cc_img_test_stats(cc_img *m, cc_img_stats *out) {
    memset(out, 0, sizeof *out);
    if (!m) return;
    cc_mutex_lock(&m->mu);
    *out = m->st;
    out->entries = m->nents;
    out->bytes = m->bytes;
    int jobs = m->nactive;
    for (job *j = m->pend_head; j; j = j->next) jobs++;
    out->jobs = jobs;
    cc_mutex_unlock(&m->mu);
}

void cc_img_test_limits(cc_img *m, uint64_t disk_max, int64_t sign_ttl_ms, int64_t avatar_ttl_s, int64_t clock_offset_s) {
    if (!m) return;
    cc_mutex_lock(&m->mu);
    m->disk_max = disk_max ? disk_max : CC_IMG_DISK_MAX;
    m->sign_ttl_ms = sign_ttl_ms;
    m->avatar_ttl_s = avatar_ttl_s >= 0 ? avatar_ttl_s : CC_IMG_AVATAR_TTL_S;
    m->clock_offset_s = clock_offset_s;
    cc_mutex_unlock(&m->mu);
}

void cc_img_test_wipe_faults(int n) { __atomic_store_n(&g_wipe_faults, n, __ATOMIC_RELEASE); }

void cc_img_test_after_sign(cc_img *m, void (*fn)(cc_img *m)) {
    if (!m) return;
    cc_mutex_lock(&m->mu);
    m->test_after_sign = fn;
    cc_mutex_unlock(&m->mu);
}

void cc_img_test_bump_epoch(cc_img *m) {
    if (!m) return;
    cc_mutex_lock(&m->mu);
    m->epoch++;
    cc_mutex_unlock(&m->mu);
}

int64_t cc_img_test_sign_left_ms(cc_img *m, const char *base_key) {
    if (!m || !base_key) return -1;
    int64_t left = -1;
    uint64_t now = cc_now_ms();
    cc_mutex_lock(&m->mu);
    for (size_t i = 0; i < m->nsigns; i++)
        if (strcmp(m->signs[i].base, base_key) == 0) left = m->signs[i].exp_ms > now ? (int64_t)(m->signs[i].exp_ms - now) : 0;
    cc_mutex_unlock(&m->mu);
    return left;
}

bool cc_img_test_path(cc_img *m, const char *base_key, char *out, size_t cap) {
    if (!m || !base_key) return false;
    char hash[33];
    hash_of(base_key, strlen(base_key), hash);
    cc_mutex_lock(&m->mu);
    char *p = m->dir ? path_of(m->dir, hash) : NULL;
    cc_mutex_unlock(&m->mu);
    if (!p) return false;
    snprintf(out, cap, "%s", p);
    free(p);
    return true;
}

/* ---------------------------------------------------------------- 同步取文件（T034 发贴纸） */

int cc_img_fetch_file(cc_img *m, int kind, const char *owner, const char *version, cc_net_cancel *cancel, const char *dest,
                      int32_t *code) {
    int32_t dummy = 0;
    if (!code) code = &dummy;
    *code = 0;
    cc_image_ref ref;
    memset(&ref, 0, sizeof ref);
    ref.kind = kind;
    ref.owner = owner;
    ref.version = version;
    ref.flags = CC_IMAGE_FILE_ONLY;
    char key[OWNER_MAX + VERSION_MAX + 64];
    size_t base_len = 0;
    if (!m || !cancel || !dest || cc_img_key(&ref, key, sizeof key - 8, &base_len) != 0) {
        *code = CC_ERR_INVALID;
        return CC_IMAGE_FAILED;
    }
    strcat(key, "#sync"); /* cc_img_key 不会产生这个尾缀：界面的请求不会并进来，本任务也不并进别的任务 */
    job *j = calloc(1, sizeof *j);
    if (j) {
        j->key = dup_str(key);
        j->base_len = base_len;
        j->kind = kind;
        j->owner = dup_str(owner);
        j->version = dup_str(version);
        j->flags = CC_IMAGE_FILE_ONLY;
        j->reqs = malloc(sizeof *j->reqs);
    }
    if (!j || !j->key || !j->owner || !j->version || !j->reqs) {
        job_free(j);
        *code = CC_ERR_NOMEM;
        return CC_IMAGE_FAILED;
    }
    j->reqs[0] = (cc_req)-1; /* 只为让 job_dead 看到“还有请求”；不进结果队列 */
    j->nreqs = j->capreqs = 1;
    j->cancel = cancel; /* 调用方的取消令牌（detach 时一并触发）；结束前摘下，不由本模块释放 */
    cc_mutex_lock(&m->mu);
    if (m->stop || !m->dir) {
        bool stop = m->stop;
        cc_mutex_unlock(&m->mu);
        j->cancel = NULL;
        job_free(j);
        *code = stop ? CC_ERR_ABORTED : CC_ERR_INVALID;
        return stop ? CC_IMAGE_CANCELLED : CC_IMAGE_FAILED;
    }
    j->epoch = m->epoch;
    j->next = m->active; /* 登记为进行中：detach 取消并等它停下 */
    m->active = j;
    m->nactive++;
    cc_mutex_unlock(&m->mu);
    int st = CC_IMAGE_FAILED;
    for (int attempt = 0; attempt < 2; attempt++) {
        cc_image_pixels px;
        memset(&px, 0, sizeof px);
        char *path = NULL;
        st = cc_net_cancel_fired(cancel) ? CC_IMAGE_CANCELLED : run_job(m, j, code, &px, &path);
        free(px.rgba);
        if (st != CC_IMAGE_OK) {
            free(path);
            break;
        }
        char *data = NULL;
        size_t n = 0;
        int rc = cc_file_read_all(path, CC_IMG_FILE_MAX, &data, &n); /* 交出路径后被淘汰或外部删掉：再取一次 */
        free(path);
        if (rc == 0) {
            rc = cc_file_write_atomic(dest, data, n);
            free(data);
            if (rc != 0) {
                st = CC_IMAGE_FAILED;
                *code = rc;
            }
            break;
        }
        st = CC_IMAGE_FAILED;
        *code = rc;
    }
    cc_mutex_lock(&m->mu);
    for (job **pp = &m->active; *pp; pp = &(*pp)->next) {
        if (*pp != j) continue;
        *pp = j->next;
        break;
    }
    m->nactive--;
    if (st == CC_IMAGE_OK && (j->epoch != m->epoch || m->stop)) st = CC_IMAGE_CANCELLED;
    cc_cond_broadcast(&m->idle_cv);
    cc_mutex_unlock(&m->mu);
    if (st == CC_IMAGE_CANCELLED) *code = CC_ERR_ABORTED;
    if (st != CC_IMAGE_OK) cc_path_remove(dest);
    j->cancel = NULL;
    job_free(j);
    return st;
}
