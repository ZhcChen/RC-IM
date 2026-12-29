/* 假图片来源（022 T092），见 fake_images.h。只在界面线程使用。 */
#include "fake_images.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/image.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

typedef struct {
    char key[1400];
    char version[1100];
    char path[2048];
    int max_px;
    unsigned flags;
    cc_req reqs[8];
    size_t nreqs;
    int age; /* 已经过的 poll 次数 */
} pend;

typedef struct {
    char key[1400];
    cc_req reqs[8];
    size_t nreqs;
    cc_image_pixels px;
    int status;
} done;

struct fake_images {
    char dir[1024];
    int delay;
    cc_req next;
    pend p[64];
    int np;
    done d[64];
    int nd;
    cc_image_result out[64];
    int requests, decodes;
    struct {
        char version[256];
        int status; /* -1 正常 */
        bool hold;
        int requests;
    } ov[16];
    int nov;
    struct {
        char key[1400];
        cc_req req;
        int status;
    } inj[8];
    int ninj;
};

static int ov_find(const fake_images *f, const char *version) {
    for (int i = 0; i < f->nov; i++)
        if (strcmp(f->ov[i].version, version) == 0) return i;
    return -1;
}

static int ov_get(fake_images *f, const char *version) {
    int i = ov_find(f, version);
    if (i >= 0 || f->nov >= 16) return i;
    i = f->nov++;
    memset(&f->ov[i], 0, sizeof f->ov[i]);
    snprintf(f->ov[i].version, sizeof f->ov[i].version, "%s", version);
    f->ov[i].status = -1;
    return i;
}

fake_images *fake_images_create(const char *dir, int delay_polls) {
    fake_images *f = calloc(1, sizeof *f);
    if (!f) return NULL;
    snprintf(f->dir, sizeof f->dir, "%s", dir ? dir : ".");
    f->delay = delay_polls < 1 ? 1 : delay_polls;
    return f;
}

static void clear_done(fake_images *f) {
    for (int i = 0; i < f->nd; i++) free(f->d[i].px.rgba);
    f->nd = 0;
}

void fake_images_destroy(fake_images *f) {
    if (!f) return;
    clear_done(f);
    free(f);
}

static cc_req f_request(void *user, const cc_image_ref *ref) {
    fake_images *f = (fake_images *)user;
    char key[1400];
    if (cc_image_key(ref, key, sizeof key) != 0) return 0;
    f->requests++;
    int oi = ov_get(f, ref->version);
    if (oi >= 0) f->ov[oi].requests++;
    cc_req req = ++f->next;
    for (int i = 0; i < f->np; i++) {
        if (strcmp(f->p[i].key, key) != 0 || f->p[i].nreqs >= 8) continue;
        f->p[i].reqs[f->p[i].nreqs++] = req;
        return req;
    }
    if (f->np >= 64) return 0;
    pend *p = &f->p[f->np++];
    memset(p, 0, sizeof *p);
    snprintf(p->key, sizeof p->key, "%s", key);
    snprintf(p->version, sizeof p->version, "%s", ref->version);
    const char *fname = ref->version;
    if (!strncmp(fname, "url:", 4)) {   /* 头像没有 object key 时 version 为 "url:<地址>"：取地址最后一段当样本文件名 */
        const char *sl = strrchr(fname, '/');
        fname = sl ? sl + 1 : fname + 4;
    }
    snprintf(p->path, sizeof p->path, "%s" SEP "%s", f->dir, fname);
    p->max_px = ref->max_px;
    p->flags = ref->flags;
    p->reqs[0] = req;
    p->nreqs = 1;
    return req;
}

static bool f_cancel(void *user, cc_req req) {
    fake_images *f = (fake_images *)user;
    for (int i = 0; i < f->np; i++)
        for (size_t k = 0; k < f->p[i].nreqs; k++) {
            if (f->p[i].reqs[k] != req) continue;
            memmove(&f->p[i].reqs[k], &f->p[i].reqs[k + 1], (f->p[i].nreqs - k - 1) * sizeof(cc_req));
            if (--f->p[i].nreqs == 0) f->p[i--] = f->p[--f->np];
            return true;
        }
    return false;
}

static size_t f_poll(void *user, const cc_image_result **out) {
    fake_images *f = (fake_images *)user;
    clear_done(f);
    for (int i = 0; i < f->np && f->nd < 64;) {
        pend *p = &f->p[i];
        int oi = ov_find(f, p->version);
        if (++p->age < f->delay || (oi >= 0 && f->ov[oi].hold)) {
            i++;
            continue;
        }
        done *d = &f->d[f->nd++];
        memset(d, 0, sizeof *d);
        snprintf(d->key, sizeof d->key, "%s", p->key);
        memcpy(d->reqs, p->reqs, sizeof d->reqs);
        d->nreqs = p->nreqs;
        f->decodes++;
        if (oi >= 0 && f->ov[oi].status >= 0) d->status = f->ov[oi].status;
        else d->status = (p->flags & CC_IMAGE_FILE_ONLY) ? CC_IMAGE_OK : plat_image_core_decoder(NULL, p->path, p->max_px, &d->px);
        f->p[i] = f->p[--f->np];
    }
    for (int k = 0; k < f->ninj && f->nd < 64; k++) { /* 注入的结果：没有像素 */
        done *d = &f->d[f->nd++];
        memset(d, 0, sizeof *d);
        snprintf(d->key, sizeof d->key, "%s", f->inj[k].key);
        d->reqs[0] = f->inj[k].req;
        d->nreqs = 1;
        d->status = f->inj[k].status;
    }
    f->ninj = 0;
    for (int i = 0; i < f->nd; i++) {
        cc_image_result *r = &f->out[i];
        memset(r, 0, sizeof *r);
        r->key = f->d[i].key;
        r->reqs = f->d[i].reqs;
        r->nreqs = f->d[i].nreqs;
        r->status = f->d[i].status;
        r->w = f->d[i].px.w;
        r->h = f->d[i].px.h;
        r->rgba = f->d[i].px.rgba;
    }
    *out = f->out;
    return (size_t)f->nd;
}

void fake_images_source(fake_images *f, imgcache_source *out) {
    out->user = f;
    out->request = f_request;
    out->cancel = f_cancel;
    out->poll = f_poll;
}

int fake_images_requests(const fake_images *f) { return f ? f->requests : 0; }
int fake_images_decodes(const fake_images *f) { return f ? f->decodes : 0; }

int fake_images_requests_for(const fake_images *f, const char *version) {
    int i = f ? ov_find(f, version) : -1;
    return i >= 0 ? f->ov[i].requests : 0;
}

void fake_images_set_status(fake_images *f, const char *version, int status) {
    int i = f ? ov_get(f, version) : -1;
    if (i >= 0) f->ov[i].status = status;
}

void fake_images_hold(fake_images *f, const char *version, bool hold) {
    int i = f ? ov_get(f, version) : -1;
    if (i >= 0) f->ov[i].hold = hold;
}

void fake_images_inject(fake_images *f, const cc_image_ref *ref, cc_req req, int status) {
    if (!f || f->ninj >= 8) return;
    char key[1400];
    if (cc_image_key(ref, key, sizeof key) != 0) return;
    snprintf(f->inj[f->ninj].key, sizeof f->inj[f->ninj].key, "%s", key);
    f->inj[f->ninj].req = req;
    f->inj[f->ninj].status = status;
    f->ninj++;
}
