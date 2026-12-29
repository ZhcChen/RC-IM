/* 界面侧图片缓存（022 T092），见 imgcache.h。 */
#include "imgcache.h"

#include <stdlib.h>
#include <string.h>

#include "imglru.h"

static struct {
    bool on;
    cui_ctx *ui;
    imgcache_source src;
    imglru lru;
    double now;
    size_t requests;
    int last_fail;
    char *account; /* 当前账号（malloc，任意长度）；分配失败时只用 account_hash 比较 */
    uint64_t account_hash;
    bool has_account;
} G;

static void destroy_tex(void *user, uintptr_t tex) {
    (void)user;
    if (G.ui && tex) cui_image_destroy(G.ui, (cui_texture)tex);
}

void imgcache_init(cui_ctx *ui, const imgcache_source *src, size_t budget) {
    if (G.on) imgcache_shutdown();
    memset(&G, 0, sizeof G);
    if (!ui || !src || !src->request || !src->poll) return;
    G.ui = ui;
    G.src = *src;
    imglru_init(&G.lru, budget ? budget : IMGCACHE_DEFAULT_BUDGET, destroy_tex, NULL);
    G.on = true;
}

void imgcache_shutdown(void) {
    if (!G.on) return;
    for (size_t i = 0; i < G.lru.n; i++) /* 还在加载的：告诉来源不要了 */
        if (G.lru.e[i].state == IMGLRU_LOADING && G.lru.e[i].req && G.src.cancel) G.src.cancel(G.src.user, G.lru.e[i].req);
    imglru_free(&G.lru);
    free(G.account);
    memset(&G, 0, sizeof G);
}

void imgcache_clear(void) {
    if (!G.on) return;
    for (size_t i = 0; i < G.lru.n; i++)
        if (G.lru.e[i].state == IMGLRU_LOADING && G.lru.e[i].req && G.src.cancel) G.src.cancel(G.src.user, G.lru.e[i].req);
    imglru_clear(&G.lru);
}

static uint64_t fnv1a(const char *s) {
    uint64_t h = 1469598103934665603ull;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 1099511628211ull;
    return h;
}

void imgcache_set_account(const char *account_id) {
    if (!G.on) return;
    bool has = account_id && *account_id;
    uint64_t hash = has ? fnv1a(account_id) : 0;
    if (has == G.has_account &&
        (!has || (G.account ? strcmp(G.account, account_id) == 0 : hash == G.account_hash))) return; /* 整串比较，不截断 */
    imgcache_clear(); /* 上一个账号的图不能留给下一个账号 */
    free(G.account);
    G.account = NULL;
    G.has_account = has;
    G.account_hash = hash;
    if (has) {
        size_t n = strlen(account_id) + 1;
        G.account = malloc(n);
        if (G.account) memcpy(G.account, account_id, n);
    }
}

bool imgcache_active(void) { return G.on; }
size_t imgcache_retry_failed(void) { return G.on ? imglru_forget_failed(&G.lru) : 0; }

static bool has_req(const cc_image_result *r, uint64_t req) {
    for (size_t i = 0; i < r->nreqs; i++)
        if (r->reqs[i] == req) return true;
    return false;
}

void imgcache_begin(cui_ctx *ui, double now) {
    if (!G.on || ui != G.ui) return;
    G.now = now;
    imglru_next_frame(&G.lru);
    const cc_image_result *res = NULL;
    size_t n = G.src.poll(G.src.user, &res);
    for (size_t i = 0; i < n; i++) {
        const cc_image_result *r = &res[i];
        imglru_ent *e = imglru_find(&G.lru, r->key);
        if (!e || e->state != IMGLRU_LOADING || !has_req(r, e->req)) continue; /* 过期的结果（已重新请求或已清掉） */
        if (r->status == CC_IMAGE_OK && r->rgba && r->w > 0 && r->h > 0) {
            cui_texture t = cui_image_create(ui, r->w, r->h, r->rgba); /* 界面线程上传 */
            imglru_set_ready(&G.lru, e, (uintptr_t)t, r->w, r->h);
        } else if (r->status == CC_IMAGE_CANCELLED) {
            imglru_remove(&G.lru, e); /* 下次用到时重新请求 */
        } else {
            G.last_fail = r->status;
            imglru_set_failed(&G.lru, e, r->status, r->status == CC_IMAGE_FAILED, now);
        }
    }
}

void imgcache_end(void) {
    if (!G.on) return;
    imglru_evict(&G.lru);
}

cui_texture imgcache_get(const cc_image_ref *ref, int *state, int *w, int *h) {
    if (state) *state = IMGCACHE_NONE;
    if (w) *w = 0;
    if (h) *h = 0;
    if (!G.on || !ref) return 0;
    char key[1400];
    if (cc_image_key(ref, key, sizeof key) != 0) {
        if (state) *state = IMGCACHE_FAILED;
        return 0;
    }
    imglru_ent *e = imglru_find(&G.lru, key);
    if (!e || imglru_should_retry(&G.lru, e, G.now)) {
        cc_req req = G.src.request(G.src.user, ref);
        G.requests++;
        if (!e) e = imglru_add(&G.lru, key, req);
        if (!e) return 0;
        if (req) {
            e->state = IMGLRU_LOADING;
            e->req = req;
        } else {
            imglru_set_failed(&G.lru, e, CC_IMAGE_FAILED, true, G.now); /* 提交失败：稍后再试 */
        }
    }
    imglru_touch(&G.lru, e);
    if (state) *state = e->state == IMGLRU_READY ? IMGCACHE_READY : e->state == IMGLRU_FAILED ? IMGCACHE_FAILED : IMGCACHE_LOADING;
    if (e->state != IMGLRU_READY) return 0;
    if (w) *w = e->w;
    if (h) *h = e->h;
    return (cui_texture)e->tex;
}

bool imgcache_drop(const cc_image_ref *ref) {
    char key[1400];
    if (!G.on || !ref || cc_image_key(ref, key, sizeof key) != 0) return false;
    imglru_ent *e = imglru_find(&G.lru, key);
    if (!e || e->state != IMGLRU_LOADING) return false;
    if (e->req && G.src.cancel) G.src.cancel(G.src.user, e->req);
    imglru_remove(&G.lru, e);   /* 迟到的结果按“过期”丢掉（imgcache_begin 找不到条目） */
    return true;
}

void imgcache_debug_stats(imgcache_stats *out) {
    memset(out, 0, sizeof *out);
    if (!G.on) return;
    out->entries = G.lru.n;
    for (size_t i = 0; i < G.lru.n; i++)
        if (G.lru.e[i].state == IMGLRU_READY) out->ready++;
    out->bytes = G.lru.bytes;
    out->budget = G.lru.budget;
    out->evicted = G.lru.evicted;
    out->uploaded = G.lru.uploaded;
    out->requests = G.requests;
    out->fail_status_last = (size_t)G.last_fail;
}

int imgcache_debug_state(const cc_image_ref *ref, int *w, int *h) {
    if (w) *w = 0;
    if (h) *h = 0;
    char key[1400];
    if (!G.on || cc_image_key(ref, key, sizeof key) != 0) return IMGCACHE_NONE;
    imglru_ent *e = imglru_find(&G.lru, key);
    if (!e) return IMGCACHE_NONE;
    if (e->state == IMGLRU_READY) {
        if (w) *w = e->w;
        if (h) *h = e->h;
        return IMGCACHE_READY;
    }
    return e->state == IMGLRU_FAILED ? IMGCACHE_FAILED : IMGCACHE_LOADING;
}

/* ---- 真实核心 ---- */

static cc_req core_request(void *user, const cc_image_ref *ref) { return cc_image_request((cc_core *)user, ref); }
static bool core_cancel(void *user, cc_req req) { return cc_image_cancel((cc_core *)user, req); }
static size_t core_poll(void *user, const cc_image_result **out) { return cc_image_poll((cc_core *)user, out); }

void imgcache_source_from_core(imgcache_source *out, cc_core *core) {
    out->user = core;
    out->request = core_request;
    out->cancel = core_cancel;
    out->poll = core_poll;
}
