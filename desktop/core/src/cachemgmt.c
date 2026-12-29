/* 本地缓存统计与清理（022 T050）。规则见 cachemgmt.h。 */
#include "cachemgmt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "attach.h"
#include "crypto.h"
#include "fileio.h"
#include "img.h"
#include "log.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

/* ---------------------------------------------------------------- 目录遍历 */

static char *join(const char *a, const char *b) {
    size_t n = strlen(a) + strlen(b) + 2;
    char *p = malloc(n);
    if (p) snprintf(p, n, "%s" SEP "%s", a, b);
    return p;
}

typedef struct {
    const char *dir;
    uint64_t bytes;
    int depth;
} walk_ctx;

static uint64_t tree_bytes(const char *dir, int depth);

static int walk_fn(void *user, const char *name, uint64_t size, bool is_dir) {
    walk_ctx *w = (walk_ctx *)user;
    if (is_dir) {
        if (w->depth >= 6) return 0;
        char *sub = join(w->dir, name);
        if (sub) w->bytes += tree_bytes(sub, w->depth + 1);
        free(sub);
    } else w->bytes += size;
    return 0;
}

static uint64_t tree_bytes(const char *dir, int depth) {
    walk_ctx w = { dir, 0, depth };
    cc_dir_list(dir, walk_fn, &w);
    return w.bytes;
}

static char *sub_dir(const char *acct_dir, const char *a, const char *b) {
    size_t n = strlen(acct_dir) + strlen(a) + (b ? strlen(b) : 0) + 4;
    char *p = malloc(n);
    if (!p) return NULL;
    if (b) snprintf(p, n, "%s" SEP "%s" SEP "%s", acct_dir, a, b);
    else snprintf(p, n, "%s" SEP "%s", acct_dir, a);
    return p;
}

/* ---------------------------------------------------------------- 统计 */

void cc_cm_scan(struct cc_img *img, const char *acct_dir, cc_cm_stats *out) {
    memset(out, 0, sizeof *out);
    uint64_t k[8];
    cc_img_cache_stats(img, k);
    out->images = k[CC_IMAGE_USER_AVATAR] + k[CC_IMAGE_ROOM_AVATAR] + k[CC_IMAGE_ATTACHMENT] + k[CC_IMAGE_LINK_PREVIEW];
    out->stickers = k[CC_IMAGE_STICKER];
    if (!acct_dir) return;
    char *d = sub_dir(acct_dir, "dl-cache", "files"), *m = sub_dir(acct_dir, "dl-cache", "media"), *t = sub_dir(acct_dir, "upload-tmp", NULL);
    if (d) out->downloads = tree_bytes(d, 0);
    if (m) out->media = tree_bytes(m, 0);
    if (t) out->other = tree_bytes(t, 0);
    free(d);
    free(m);
    free(t);
}

/* ---------------------------------------------------------------- 清理 */

static int tmp_fn(void *user, const char *name, uint64_t size, bool is_dir) {
    const char *dir = (const char *)user;
    (void)size;
    char *p = join(dir, name);
    if (!p) return 0;
    if (is_dir) {
        cc_dir_list(p, tmp_fn, p);
    } else {
        uint64_t sz = 0;
        int64_t mt = 0;
        /* 修改时间在 10 分钟内的不删：上传线程可能正在写或读它 */
        if (cc_path_stat(p, &sz, &mt) == 0 && (int64_t)time(NULL) - mt / 1000000000 >= CC_CM_TMP_KEEP_S) cc_path_remove(p);
    }
    free(p);
    return 0;
}

uint64_t cc_cm_clear(struct cc_img *img, const char *acct_dir, unsigned mask, cc_cm_stats *after) {
    cc_cm_stats before;
    cc_cm_scan(img, acct_dir, &before);
    unsigned kinds = 0;
    if (mask & CC_CM_IMAGES)
        kinds |= (1u << CC_IMAGE_USER_AVATAR) | (1u << CC_IMAGE_ROOM_AVATAR) | (1u << CC_IMAGE_ATTACHMENT) | (1u << CC_IMAGE_LINK_PREVIEW);
    if (mask & CC_CM_STICKERS) kinds |= 1u << CC_IMAGE_STICKER;
    cc_img_cache_clear(img, kinds);
    if (acct_dir) {
        if (mask & CC_CM_DOWNLOADS) {
            char *d = sub_dir(acct_dir, "dl-cache", "files");
            if (d && cc_path_exists(d)) cc_path_remove_tree(d);
            free(d);
        }
        if (mask & CC_CM_MEDIA) {
            char *d = sub_dir(acct_dir, "dl-cache", "media");
            if (d && cc_path_exists(d)) cc_path_remove_tree(d);
            free(d);
        }
        if (mask & CC_CM_OTHER) {
            char *t = sub_dir(acct_dir, "upload-tmp", NULL);
            if (t && cc_path_exists(t)) cc_dir_list(t, tmp_fn, t);
            free(t);
        }
    }
    cc_cm_stats now;
    cc_cm_scan(img, acct_dir, &now);
    if (after) *after = now;
    uint64_t b = before.images + before.downloads + before.media + before.stickers + before.other;
    uint64_t a = now.images + now.downloads + now.media + now.stickers + now.other;
    return b > a ? b - a : 0;
}

typedef struct {
    char *path;
    uint64_t size;
    int64_t mtime_s;
} prune_ent;

typedef struct {
    const char *dir;
    prune_ent *items;
    size_t n, cap;
    int depth;
} prune_ctx;

static int cmp_prune(const void *a, const void *b) {
    const prune_ent *pa = (const prune_ent *)a, *pb = (const prune_ent *)b;
    return (pa->mtime_s > pb->mtime_s) - (pa->mtime_s < pb->mtime_s);
}

static bool ends_with_part(const char *name) {
    size_t n = strlen(name);
    return (n >= 5 && strcmp(name + n - 5, ".part") == 0) ||
           (n >= 12 && strcmp(name + n - 12, ".chatly-part") == 0);
}

static void prune_walk(prune_ctx *ctx, const char *dir, int depth);

static int prune_fn(void *user, const char *name, uint64_t size, bool is_dir) {
    prune_ctx *ctx = (prune_ctx *)user;
    if (is_dir) {
        if (ctx->depth >= 6) return 0;
        char *sub = join(ctx->dir, name);
        if (sub) prune_walk(ctx, sub, ctx->depth + 1);
        free(sub);
        return 0;
    }
    if (ends_with_part(name)) return 0;
    char *p = join(ctx->dir, name);
    if (!p) return 0;
    uint64_t sz = size;
    int64_t mt = 0;
    if (cc_path_stat(p, &sz, &mt) == 0) {
        if (ctx->n == ctx->cap) {
            size_t nc = ctx->cap ? ctx->cap * 2 : 64;
            prune_ent *ni = realloc(ctx->items, nc * sizeof *ni);
            if (!ni) {
                free(p);
                return 0;
            }
            ctx->items = ni;
            ctx->cap = nc;
        }
        ctx->items[ctx->n].path = p;
        ctx->items[ctx->n].size = sz;
        ctx->items[ctx->n].mtime_s = mt / 1000000000;
        ctx->n++;
        return 0;
    }
    free(p);
    return 0;
}

static void prune_walk(prune_ctx *ctx, const char *dir, int depth) {
    const char *prev_dir = ctx->dir;
    int prev_depth = ctx->depth;
    ctx->dir = dir;
    ctx->depth = depth;
    cc_dir_list(dir, prune_fn, ctx);
    ctx->dir = prev_dir;
    ctx->depth = prev_depth;
}

void cc_cm_prune_dl(const char *acct_dir, uint64_t max_bytes, int64_t max_age_s) {
    if (!acct_dir || (!max_bytes && max_age_s <= 0)) return;
    prune_ctx ctx;
    memset(&ctx, 0, sizeof ctx);
    char *d = sub_dir(acct_dir, "dl-cache", "files");
    char *m = sub_dir(acct_dir, "dl-cache", "media");
    if (d && cc_path_exists(d)) prune_walk(&ctx, d, 0);
    if (m && cc_path_exists(m)) prune_walk(&ctx, m, 0);
    free(d);
    free(m);
    if (!ctx.n) {
        free(ctx.items);
        return;
    }
    int64_t now_s = (int64_t)time(NULL);
    uint64_t total = 0;
    for (size_t i = 0; i < ctx.n; i++) {
        if (max_age_s > 0 && ctx.items[i].mtime_s > 0 && now_s - ctx.items[i].mtime_s > max_age_s) {
            cc_path_remove(ctx.items[i].path);
            free(ctx.items[i].path);
            ctx.items[i].path = NULL;
            ctx.items[i].size = 0;
        } else {
            total += ctx.items[i].size;
        }
    }
    if (max_bytes > 0 && total > max_bytes) {
        uint64_t target = (max_bytes * 85) / 100;
        qsort(ctx.items, ctx.n, sizeof *ctx.items, cmp_prune);
        for (size_t i = 0; i < ctx.n && total > target; i++) {
            if (!ctx.items[i].path) continue;
            cc_path_remove(ctx.items[i].path);
            total -= ctx.items[i].size;
        }
    }
    for (size_t i = 0; i < ctx.n; i++) free(ctx.items[i].path);
    free(ctx.items);
}

char *cc_cm_json(const cc_cm_stats *s, int64_t freed) {
    char buf[384];
    uint64_t total = s->images + s->downloads + s->media + s->stickers + s->other + s->asr;
    int n = snprintf(buf, sizeof buf, "{\"images\":%llu,\"downloads\":%llu,\"media\":%llu,\"stickers\":%llu,\"other\":%llu,\"asr\":%llu,\"total\":%llu",
                     (unsigned long long)s->images, (unsigned long long)s->downloads, (unsigned long long)s->media,
                     (unsigned long long)s->stickers, (unsigned long long)s->other, (unsigned long long)s->asr,
                     (unsigned long long)total);
    if (freed >= 0) n += snprintf(buf + n, sizeof buf - (size_t)n, ",\"freed\":%lld", (long long)freed);
    snprintf(buf + n, sizeof buf - (size_t)n, "}");
    size_t len = strlen(buf);
    char *out = malloc(len + 1);
    if (out) memcpy(out, buf, len + 1);
    return out;
}

/* ---------------------------------------------------------------- 自动下载的位置 */

bool cc_cm_item_dir(const char *acct_dir, const char *room, const char *key, bool media, char *out, size_t cap) {
    if (!acct_dir || !room || !key || !*room || !*key) return false;
    size_t rl = strlen(room), kl = strlen(key);
    char *buf = malloc(rl + kl + 2);
    if (!buf) return false;
    memcpy(buf, room, rl);
    buf[rl] = '\n';
    memcpy(buf + rl + 1, key, kl);
    uint8_t d[32];
    cc_sha256(buf, rl + kl + 1, d);
    free(buf);
    char hex[33];
    cc_hex_lower(d, 16, hex);
    hex[32] = 0;
    int n = snprintf(out, cap, "%s" SEP "dl-cache" SEP "%s" SEP "%s", acct_dir, media ? "media" : "files", hex);
    return n > 0 && (size_t)n < cap;
}

bool cc_cm_find(const char *acct_dir, const char *room, const char *key, const char *name, char *out, size_t cap) {
    char safe[256];
    cc_at_safe_name(name && *name ? name : key, "file", safe, sizeof safe);
    for (int media = 0; media < 2; media++) {
        char dir[1200];
        if (!cc_cm_item_dir(acct_dir, room, key, media != 0, dir, sizeof dir)) return false;
        int n = snprintf(out, cap, "%s" SEP "%s", dir, safe);
        if (n > 0 && (size_t)n < cap && cc_path_exists(out)) return true;
    }
    out[0] = 0;
    return false;
}
