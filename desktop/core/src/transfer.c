/* 传输原语（022 T072），说明见 transfer.h。 */
#include "transfer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"
#include "crypto.h"
#include "fileio.h"
#include "netq.h"
#include "thread.h"

#define DEF_STALL_MS 75000
#define DEF_RETRIES 3
#define DEF_INTERVAL_MS 80
#define DEF_CONCURRENCY 3
#define MAX_CONCURRENCY 4 /* NSURLSession 每个主机默认最多 6 个连接，排队中的任务会按停顿超时误判 */
#define MIN_PART ((uint64_t)1 << 20)
#define MAX_PART ((uint64_t)32 << 20)
#define MAX_PARTS 10000

/* 重试次数：0 = 默认 3，负数 = 不重试 */
static int retries_of(int v) { return v == 0 ? DEF_RETRIES : v < 0 ? 0 : v; }

static void set_err(char *err, size_t cap, const char *msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

static char *dup_str(const char *s) {
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static bool ieq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
        char y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (x != y) return false;
    }
    return *a == *b;
}

/* ---------------------------------------------------------------- 进度节流 */

void cc_xfer_throttle_init(cc_xfer_throttle *t, int interval_ms) {
    memset(t, 0, sizeof *t);
    t->interval_ms = interval_ms > 0 ? interval_ms : DEF_INTERVAL_MS;
}

bool cc_xfer_throttle_next(cc_xfer_throttle *t, uint64_t done, uint64_t total, uint64_t now_ms, uint64_t *out) {
    if (done < t->reported) done = t->reported; /* 只增不减（重试时已传字节回落不往回报） */
    bool finished = total > 0 && done >= total;
    if (t->any && done == t->reported) return false;
    if (!finished && t->any && now_ms - t->last_ms < (uint64_t)t->interval_ms) return false;
    t->any = true;
    t->last_ms = now_ms;
    t->reported = done;
    *out = done;
    return true;
}

/* ---------------------------------------------------------------- 签名 */

void cc_xfer_sig_free(cc_xfer_sig *s) {
    if (!s) return;
    free(s->url);
    free(s->method);
    for (int i = 0; i < s->nheaders; i++) free(s->headers[i]);
    memset(s, 0, sizeof *s);
}

bool cc_xfer_sig_add_header(cc_xfer_sig *s, const char *name, const char *value) {
    if (!name || !value) return false;
    if (ieq(name, "authorization") || ieq(name, "cookie")) return true; /* 预签名地址绝不带鉴权头 */
    if (s->nheaders >= CC_XFER_MAX_HEADERS) return false;
    size_t n = strlen(name) + 2 + strlen(value) + 1;
    char *h = malloc(n);
    if (!h) return false;
    snprintf(h, n, "%s: %s", name, value);
    if (!cc_net_header_ok(h)) {
        free(h);
        return false;
    }
    s->headers[s->nheaders++] = h;
    s->headers[s->nheaders] = NULL;
    return true;
}

int cc_xfer_sig_parse(const cj_val *sig, cc_xfer_sig *out) {
    memset(out, 0, sizeof *out);
    const char *url = cj_get_str(cj_obj_get(sig, "url"));
    if (!url || (strncmp(url, "https://", 8) != 0 && strncmp(url, "http://", 7) != 0)) return CC_ERR_PROTOCOL;
    out->url = dup_str(url);
    const char *m = cj_get_str(cj_obj_get(sig, "method"));
    if (m && *m) out->method = dup_str(m);
    if (!out->url || (m && *m && !out->method)) {
        cc_xfer_sig_free(out);
        return CC_ERR_NOMEM;
    }
    const cj_val *h = cj_obj_get(sig, "headers");
    if (cj_is_obj(h)) {
        for (size_t i = 0; i < cj_obj_size(h); i++) {
            const char *k = cj_get_str(cj_obj_key_at(h, i));
            const char *v = cj_get_str(cj_obj_val_at(h, i));
            if (!k || !v) continue;
            /* Host 由系统按地址自己填；其余原样带上 */
            if (ieq(k, "host")) continue;
            if (!cc_xfer_sig_add_header(out, k, v)) {
                cc_xfer_sig_free(out);
                return CC_ERR_PROTOCOL;
            }
        }
    }
    return 0;
}

static bool sig_has_header(const cc_xfer_sig *s, const char *name) {
    size_t nl = strlen(name);
    for (int i = 0; i < s->nheaders; i++) {
        const char *h = s->headers[i];
        if (strlen(h) > nl && h[nl] == ':') {
            char tmp[64];
            if (nl >= sizeof tmp) continue;
            memcpy(tmp, h, nl);
            tmp[nl] = 0;
            if (ieq(tmp, name)) return true;
        }
    }
    return false;
}

/* ---------------------------------------------------------------- 重试策略 */

bool cc_xfer_retryable(int net_err, long status) {
    if (net_err) return net_err == CC_ERR_NETWORK || net_err == CC_ERR_TIMEOUT;
    return status >= 500 || status == 408 || status == 425 || status == 429;
}

int cc_xfer_backoff_ms(int n) {
    if (n < 1) n = 1;
    long ms = 600;
    for (int i = 1; i < n && ms < 8000; i++) ms *= 2;
    return ms > 8000 ? 8000 : (int)ms;
}

/* 可取消的等待；被取消返回 false */
static bool nap(cc_net_cancel *cancel, int ms) {
    uint64_t end = cc_now_ms() + (uint64_t)ms;
    while (cc_now_ms() < end) {
        if (cc_net_cancel_fired(cancel)) return false;
        uint64_t left = end - cc_now_ms();
        cc_sleep_ms(left > 20 ? 20 : (uint32_t)left);
    }
    return !cc_net_cancel_fired(cancel);
}

/* 对象存储错误 XML 里的 <Code>，拼进可读原因 */
static void describe_status(const cc_net_resp *r, char *err, size_t cap) {
    char code[64] = "";
    const char *a = r->body ? strstr(r->body, "<Code>") : NULL;
    const char *b = a ? strstr(a, "</Code>") : NULL;
    if (a && b && (size_t)(b - a - 6) < sizeof code) {
        memcpy(code, a + 6, (size_t)(b - a - 6));
        code[b - a - 6] = 0;
    }
    if (code[0])
        snprintf(err, cap, "HTTP %ld（%s）", r->status, code);
    else
        snprintf(err, cap, "HTTP %ld", r->status);
}

/* ---------------------------------------------------------------- 单文件直传 */

typedef struct {
    cc_xfer_throttle th;
    cc_xfer_progress_fn fn;
    void *ctx;
    uint64_t base;  /* 分片：本请求之外已完成的字节（单文件为 0） */
    cc_mutex mu;
} put_prog;

static void put_on_net(void *p, uint64_t sent, uint64_t send_total, uint64_t recv, uint64_t recv_total) {
    (void)recv;
    (void)recv_total;
    put_prog *pp = p;
    uint64_t out;
    cc_mutex_lock(&pp->mu);
    if (cc_xfer_throttle_next(&pp->th, pp->base + sent, pp->base + send_total, cc_now_ms(), &out))
        pp->fn(pp->ctx, out, pp->base + send_total);
    cc_mutex_unlock(&pp->mu);
}

int cc_xfer_put(cc_net *n, const cc_xfer_put_job *job, cc_xfer_result *res) {
    memset(res, 0, sizeof *res);
    if (!n || !job || !job->sig || !job->sig->url || (!job->data && job->len)) {
        set_err(res->error, sizeof res->error, "参数无效");
        return CC_ERR_INVALID;
    }
    const cc_xfer_sig *sig = job->sig;
    const char *hdrs[CC_XFER_MAX_HEADERS + 2];
    int nh = 0;
    for (int i = 0; i < sig->nheaders; i++) hdrs[nh++] = sig->headers[i];
    char ct[300];
    if (job->content_type && *job->content_type && !sig_has_header(sig, "Content-Type")) {
        snprintf(ct, sizeof ct, "Content-Type: %s", job->content_type);
        if (!cc_net_header_ok(ct)) {
            set_err(res->error, sizeof res->error, "Content-Type 无效");
            return CC_ERR_INVALID;
        }
        hdrs[nh++] = ct;
    }
    hdrs[nh] = NULL;
    int retries = retries_of(job->max_retries);
    put_prog pp;
    memset(&pp, 0, sizeof pp);
    cc_xfer_throttle_init(&pp.th, job->progress_interval_ms);
    pp.fn = job->progress;
    pp.ctx = job->progress_ctx;
    cc_mutex_init(&pp.mu);
    int rc = CC_ERR_NETWORK;
    for (int attempt = 0;; attempt++) {
        if (cc_net_cancel_fired(job->cancel)) {
            rc = CC_ERR_ABORTED;
            set_err(res->error, sizeof res->error, "已取消");
            break;
        }
        cc_net_req q;
        memset(&q, 0, sizeof q);
        q.method = sig->method ? sig->method : "PUT";
        q.url = sig->url;
        q.headers = hdrs;
        q.body = job->data;
        q.body_len = job->len;
        q.timeout_ms = job->timeout_ms > 0 ? job->timeout_ms : 0;
        q.stall_ms = job->stall_ms > 0 ? job->stall_ms : DEF_STALL_MS;
        q.max_body = 64 << 10; /* 只放错误说明 */
        q.cancel = job->cancel;
        if (job->progress) {
            q.progress = put_on_net;
            q.progress_ctx = &pp;
        }
        cc_net_resp r;
        int nrc = cc_net_http(n, &q, &r);
        res->attempts++;
        res->net_err = nrc < 0 ? nrc : 0;
        res->status = nrc < 0 ? 0 : r.status;
        if (nrc == 0 && r.status >= 200 && r.status < 300) {
            if (!cc_net_resp_header(&r, "ETag", res->etag, sizeof res->etag)) res->etag[0] = 0;
            cc_net_resp_free(&r);
            if (job->progress) put_on_net(&pp, job->len, job->len, 0, 0); /* 完成时一定报告 */
            rc = 0;
            break;
        }
        if (nrc < 0) {
            snprintf(res->error, sizeof res->error, "%s", r.error);
            rc = nrc;
        } else {
            describe_status(&r, res->error, sizeof res->error);
            rc = r.status == 403 ? CC_ERR_EXPIRED : CC_ERR_REJECTED;
        }
        cc_net_resp_free(&r);
        if (rc == CC_ERR_ABORTED || rc == CC_ERR_EXPIRED) break;
        if (!cc_xfer_retryable(res->net_err, res->status) || attempt >= retries) break;
        if (!nap(job->cancel, cc_xfer_backoff_ms(attempt + 1))) {
            rc = CC_ERR_ABORTED;
            set_err(res->error, sizeof res->error, "已取消");
            break;
        }
    }
    cc_mutex_destroy(&pp.mu);
    return rc;
}

/* ---------------------------------------------------------------- 分片上传 */

typedef struct mp_state mp_state;

typedef struct {
    mp_state *st;
    int slot;
    cc_thread th;
} mp_worker;

struct mp_state {
    cc_net *net;
    const cc_xfer_mp_job *job;
    const cc_xfer_mp_ops *ops;
    cc_mutex mu;             /* 保护以下全部 */
    int next;                /* 下一个待传分片的下标（0 起） */
    cc_xfer_part *parts;     /* total_parts 个；etag[0] 非 0 表示已完成 */
    int rc;                  /* 第一个致命错误；0 表示还没有 */
    long status;
    int net_err;
    char error[256];
    int attempts;
    uint64_t done_bytes;     /* 已完成分片的字节 */
    uint64_t inflight[MAX_CONCURRENCY]; /* 各线程当前分片已发出的字节 */
    cc_xfer_throttle th;
    cc_net_cancel *stop;     /* 内部：出现致命错误或调用方取消后置位（只作标志） */
    /* 每个工作线程一个令牌：令牌只能登记一个进行中的请求，多个线程共用会互相覆盖（复核发现），
     * 所以分片请求各带自己线程的令牌，停止时逐个 fire */
    cc_net_cancel *wtok[MAX_CONCURRENCY];
};

static void mp_stop_all(mp_state *st) {
    cc_net_cancel_fire(st->stop);
    for (int i = 0; i < MAX_CONCURRENCY; i++) cc_net_cancel_fire(st->wtok[i]);
}

static uint64_t part_len(const cc_xfer_mp_job *j, int idx) {
    uint64_t off = (uint64_t)idx * j->part_size;
    uint64_t left = j->file_size - off;
    return left < j->part_size ? left : j->part_size;
}

static void mp_report(mp_state *st) { /* 调用方持有 mu */
    if (!st->job->progress) return;
    uint64_t done = st->done_bytes;
    for (int i = 0; i < MAX_CONCURRENCY; i++) done += st->inflight[i];
    uint64_t out;
    if (cc_xfer_throttle_next(&st->th, done, st->job->file_size, cc_now_ms(), &out))
        st->job->progress(st->job->progress_ctx, out, st->job->file_size);
}

typedef struct {
    mp_state *st;
    int slot;
} mp_prog;

static void mp_on_net(void *p, uint64_t sent, uint64_t send_total, uint64_t recv, uint64_t recv_total) {
    (void)send_total;
    (void)recv;
    (void)recv_total;
    mp_prog *mp = p;
    cc_mutex_lock(&mp->st->mu);
    mp->st->inflight[mp->slot] = sent;
    mp_report(mp->st);
    cc_mutex_unlock(&mp->st->mu);
}

static void mp_fail(mp_state *st, int rc, long status, int net_err, const char *why) {
    cc_mutex_lock(&st->mu);
    if (!st->rc) {
        st->rc = rc;
        st->status = status;
        st->net_err = net_err;
        snprintf(st->error, sizeof st->error, "%s", why);
    }
    cc_mutex_unlock(&st->mu);
    mp_stop_all(st);
}

static bool mp_stopped(mp_state *st) {
    return cc_net_cancel_fired(st->job->cancel) || cc_net_cancel_fired(st->stop);
}

/* 可取消的等待（调用方取消或其他分片已致命失败都算） */
static bool mp_nap(mp_state *st, int ms) {
    uint64_t end = cc_now_ms() + (uint64_t)ms;
    while (cc_now_ms() < end) {
        if (mp_stopped(st)) return false;
        uint64_t left = end - cc_now_ms();
        cc_sleep_ms(left > 20 ? 20 : (uint32_t)left);
    }
    return !mp_stopped(st);
}

/* 上传一片：成功返回 0 并写 etag；失败时已记录致命错误 */
static int mp_one(mp_state *st, int slot, int idx, uint8_t *buf, cc_file *f) {
    const cc_xfer_mp_job *j = st->job;
    uint64_t len = part_len(j, idx);
    int retries = retries_of(j->max_retries);
    int failures = 0;
    bool resigned = false;
    mp_prog mp = { st, slot };
    for (;;) {
        if (mp_stopped(st)) return CC_ERR_ABORTED;
        /* 每次尝试都重新读片（与 iOS 一致：文件读失败不重试） */
        int frc = cc_file_read_at(f, (uint64_t)idx * j->part_size, buf, (size_t)len);
        if (frc != 0) {
            mp_fail(st, CC_ERR_IO, 0, 0, "读取源文件失败（文件被改动或变短）");
            return CC_ERR_IO;
        }
        cc_xfer_sig sig;
        memset(&sig, 0, sizeof sig);
        int src = st->ops->sign_part(st->ops->ctx, idx + 1, st->wtok[slot], &sig);
        int net_err = 0;
        long status = 0;
        char why[256] = "";
        if (src == 0 && sig.url) {
            cc_net_req q;
            memset(&q, 0, sizeof q);
            q.method = sig.method ? sig.method : "PUT";
            q.url = sig.url;
            q.headers = (const char *const *)sig.headers; /* 分片签名不含 Content-Type，也不额外加 */
            q.body = buf;
            q.body_len = (size_t)len;
            q.stall_ms = j->stall_ms > 0 ? j->stall_ms : DEF_STALL_MS;
            q.max_body = 64 << 10;
            q.cancel = st->wtok[slot];
            q.progress = mp_on_net;
            q.progress_ctx = &mp;
            cc_net_resp r;
            /* 调用方的取消由 cc_xfer_multipart 的监视线程转发到各线程令牌 */
            int nrc = cc_net_http(st->net, &q, &r);
            cc_mutex_lock(&st->mu);
            st->attempts++;
            st->inflight[slot] = 0;
            cc_mutex_unlock(&st->mu);
            cc_xfer_sig_free(&sig);
            if (nrc == 0 && r.status >= 200 && r.status < 300) {
                char etag[128];
                bool has = cc_net_resp_header(&r, "ETag", etag, sizeof etag) && etag[0];
                cc_net_resp_free(&r);
                if (has) {
                    if (st->ops->commit_part) st->ops->commit_part(st->ops->ctx, idx + 1, etag);
                    cc_mutex_lock(&st->mu);
                    st->parts[idx].part = idx + 1;
                    snprintf(st->parts[idx].etag, sizeof st->parts[idx].etag, "%s", etag);
                    st->done_bytes += len;
                    mp_report(st);
                    cc_mutex_unlock(&st->mu);
                    return 0;
                }
                status = 599; /* 缺 ETag：按可重试处理 */
                snprintf(why, sizeof why, "分片 %d 的响应缺少 ETag", idx + 1);
            } else if (nrc < 0) {
                net_err = nrc;
                snprintf(why, sizeof why, "分片 %d：%s", idx + 1, r.error);
                cc_net_resp_free(&r);
                if (nrc == CC_ERR_ABORTED) return CC_ERR_ABORTED;
            } else {
                status = r.status;
                char d[200];
                describe_status(&r, d, sizeof d);
                snprintf(why, sizeof why, "分片 %d：%s", idx + 1, d);
                cc_net_resp_free(&r);
                if (status == 403) {
                    if (!resigned) { /* 签名过期：立即重签一次，不计次数、不退避 */
                        resigned = true;
                        continue;
                    }
                    mp_fail(st, CC_ERR_EXPIRED, status, 0, why);
                    return CC_ERR_EXPIRED;
                }
            }
        } else {
            cc_xfer_sig_free(&sig);
            if (src < 0) net_err = src;
            else status = src ? src : 599;
            snprintf(why, sizeof why, "分片 %d 申请签名失败（%d）", idx + 1, src);
            if (src == CC_ERR_ABORTED) return CC_ERR_ABORTED;
        }
        if (!cc_xfer_retryable(net_err, status) || ++failures > retries) {
            int rc = net_err ? net_err : CC_ERR_REJECTED; /* 与单文件直传一致：HTTP 失败（含 5xx 用尽）为 REJECTED */
            mp_fail(st, rc, status == 599 ? 0 : status, net_err, why);
            return rc;
        }
        if (!mp_nap(st, cc_xfer_backoff_ms(failures))) return CC_ERR_ABORTED;
    }
}

static void mp_worker_main(void *p) {
    mp_worker *w = p;
    mp_state *st = w->st;
    cc_file *f = NULL;
    uint8_t *buf = malloc((size_t)st->job->part_size);
    if (!buf) {
        mp_fail(st, CC_ERR_NOMEM, 0, 0, "内存不足");
        return;
    }
    /* 每个线程各开一次源文件（读位置互不影响） */
    if (cc_file_open_read(st->job->path, &f) != 0) {
        free(buf);
        mp_fail(st, CC_ERR_IO, 0, 0, "无法打开源文件");
        return;
    }
    for (;;) {
        cc_mutex_lock(&st->mu);
        int idx = -1;
        while (st->next < st->job->total_parts) {
            int i = st->next++;
            if (!st->parts[i].etag[0]) {
                idx = i;
                break;
            }
        }
        bool stop = st->rc != 0;
        cc_mutex_unlock(&st->mu);
        if (idx < 0 || stop || mp_stopped(st)) break;
        if (mp_one(st, w->slot, idx, buf, f) != 0) break;
    }
    cc_file_close(f);
    free(buf);
}

typedef struct {
    mp_state *st;
    volatile int done;
    cc_mutex mu;
} mp_watch;

/* 把调用方的取消转发到内部令牌（分片请求只带内部令牌，这样致命错误也能停掉其他分片） */
static void mp_watch_main(void *p) {
    mp_watch *w = p;
    for (;;) {
        cc_mutex_lock(&w->mu);
        int done = w->done;
        cc_mutex_unlock(&w->mu);
        if (done) return;
        if (cc_net_cancel_fired(w->st->job->cancel)) {
            mp_stop_all(w->st);
            return;
        }
        cc_sleep_ms(20);
    }
}

/* 合并（带重试）；失败后查询会话是否其实已完成 */
static int mp_complete(mp_state *st, cc_xfer_result *res) {
    const cc_xfer_mp_job *j = st->job;
    int retries = retries_of(j->max_retries);
    int rc = 0;
    for (int attempt = 0;; attempt++) {
        if (cc_net_cancel_fired(j->cancel)) {
            set_err(res->error, sizeof res->error, "已取消");
            return CC_ERR_ABORTED;
        }
        rc = st->ops->complete(st->ops->ctx, st->parts, j->total_parts, j->cancel);
        if (rc == 0) return 0;
        int net_err = rc < 0 ? rc : 0;
        long status = rc > 0 ? rc : 0;
        if (rc == CC_ERR_ABORTED) {
            set_err(res->error, sizeof res->error, "已取消");
            return rc;
        }
        if (!cc_xfer_retryable(net_err, status) || attempt >= retries) {
            res->net_err = net_err;
            res->status = status;
            break;
        }
        if (!nap(j->cancel, cc_xfer_backoff_ms(attempt + 1))) {
            set_err(res->error, sizeof res->error, "已取消");
            return CC_ERR_ABORTED;
        }
    }
    bool done = false;
    if (st->ops->session_done && st->ops->session_done(st->ops->ctx, j->cancel, &done) == 0 && done) return 0; /* 响应丢失 */
    snprintf(res->error, sizeof res->error, "合并分片失败（%d）", rc);
    return rc < 0 ? rc : CC_ERR_REJECTED;
}

int cc_xfer_multipart(cc_net *n, const cc_xfer_mp_job *job, const cc_xfer_mp_ops *ops, cc_xfer_result *res) {
    memset(res, 0, sizeof *res);
    if (!n || !job || !ops || !ops->sign_part || !ops->complete || !job->path || job->file_size == 0 ||
        job->part_size < MIN_PART || job->part_size > MAX_PART || job->total_parts < 1 || job->total_parts > MAX_PARTS ||
        (uint64_t)job->total_parts != (job->file_size + job->part_size - 1) / job->part_size) {
        set_err(res->error, sizeof res->error, "分片参数无效");
        return CC_ERR_INVALID;
    }
    mp_state st;
    memset(&st, 0, sizeof st);
    st.net = n;
    st.job = job;
    st.ops = ops;
    cc_mutex_init(&st.mu);
    cc_xfer_throttle_init(&st.th, job->progress_interval_ms);
    st.parts = calloc((size_t)job->total_parts, sizeof *st.parts);
    st.stop = cc_net_cancel_new();
    bool toks = true;
    for (int i = 0; i < MAX_CONCURRENCY; i++) toks = (st.wtok[i] = cc_net_cancel_new()) != NULL && toks;
    if (!st.parts || !st.stop || !toks) {
        free(st.parts);
        cc_net_cancel_free(st.stop);
        for (int i = 0; i < MAX_CONCURRENCY; i++) cc_net_cancel_free(st.wtok[i]);
        cc_mutex_destroy(&st.mu);
        set_err(res->error, sizeof res->error, "内存不足");
        return CC_ERR_NOMEM;
    }
    /* 续传：已传的分片直接计入 */
    for (int i = 0; job->done_etags && i < job->total_parts; i++) {
        const char *e = job->done_etags[i];
        if (e && *e) {
            st.parts[i].part = i + 1;
            snprintf(st.parts[i].etag, sizeof st.parts[i].etag, "%s", e);
            st.done_bytes += part_len(job, i);
        }
    }
    cc_mutex_lock(&st.mu);
    mp_report(&st);
    cc_mutex_unlock(&st.mu);

    int nw = job->concurrency > 0 ? job->concurrency : DEF_CONCURRENCY;
    if (nw > MAX_CONCURRENCY) nw = MAX_CONCURRENCY;
    if (nw > job->total_parts) nw = job->total_parts;
    mp_watch watch = { &st, 0, { 0 } };
    cc_mutex_init(&watch.mu);
    cc_thread wt;
    bool watching = job->cancel && cc_thread_start(&wt, mp_watch_main, &watch) == 0;
    if (cc_net_cancel_fired(job->cancel)) mp_stop_all(&st);
    mp_worker w[MAX_CONCURRENCY];
    int started = 0;
    for (int i = 0; i < nw; i++) {
        w[i].st = &st;
        w[i].slot = i;
        if (cc_thread_start(&w[i].th, mp_worker_main, &w[i]) == 0) started++;
        else break;
    }
    if (started == 0) mp_worker_main(&(mp_worker){ &st, 0, { 0 } }); /* 起不了线程就在当前线程做 */
    for (int i = 0; i < started; i++) cc_thread_join(&w[i].th);
    cc_mutex_lock(&watch.mu);
    watch.done = 1;
    cc_mutex_unlock(&watch.mu);
    if (watching) cc_thread_join(&wt);

    int rc = st.rc;
    res->attempts = st.attempts;
    if (!rc && cc_net_cancel_fired(job->cancel)) rc = CC_ERR_ABORTED;
    if (!rc) {
        for (int i = 0; i < job->total_parts; i++)
            if (!st.parts[i].etag[0]) rc = CC_ERR_ABORTED; /* 只可能是被取消 */
    }
    if (rc) {
        res->status = st.status;
        res->net_err = st.net_err;
        snprintf(res->error, sizeof res->error, "%s", rc == CC_ERR_ABORTED && !st.error[0] ? "已取消" : st.error);
    } else {
        rc = mp_complete(&st, res);
        if (rc == 0 && job->progress) {
            cc_mutex_lock(&st.mu);
            mp_report(&st);
            cc_mutex_unlock(&st.mu);
        }
    }
    cc_mutex_destroy(&watch.mu);
    free(st.parts);
    cc_net_cancel_free(st.stop);
    for (int i = 0; i < MAX_CONCURRENCY; i++) cc_net_cancel_free(st.wtok[i]);
    cc_mutex_destroy(&st.mu);
    return rc;
}

/* ---------------------------------------------------------------- 下载 */

int cc_xfer_file_sha256(const char *path, char out[65], uint64_t *size) {
    return cc_xfer_file_sha256_c(path, NULL, out, size);
}

int cc_xfer_file_sha256_c(const char *path, cc_net_cancel *cancel, char out[65], uint64_t *size) {
    cc_file *f = NULL;
    int rc = cc_file_open_read(path, &f);
    if (rc != 0) return rc;
    uint64_t sz = 0;
    rc = cc_file_size(f, &sz);
    uint8_t *buf = rc == 0 ? malloc(1 << 20) : NULL;
    if (rc == 0 && !buf) rc = CC_ERR_NOMEM;
    cc_sha256_ctx c;
    cc_sha256_init(&c);
    for (uint64_t off = 0; rc == 0 && off < sz;) {
        if (cancel && cc_net_cancel_fired(cancel)) {
            rc = CC_ERR_ABORTED;
            break;
        }
        size_t take = sz - off > (1u << 20) ? (1u << 20) : (size_t)(sz - off);
        rc = cc_file_read_at(f, off, buf, take);
        if (rc == 0) cc_sha256_update(&c, buf, take);
        off += take;
    }
    free(buf);
    cc_file_close(f);
    if (rc != 0) return rc;
    uint8_t d[32];
    cc_sha256_final(&c, d);
    cc_hex_lower(d, 32, out);
    if (size) *size = sz;
    return 0;
}

static uint64_t file_len(const char *path) {
    cc_file *f = NULL;
    uint64_t sz = 0;
    if (cc_file_open_read(path, &f) != 0) return 0;
    cc_file_size(f, &sz);
    cc_file_close(f);
    return sz;
}

typedef struct {
    cc_xfer_throttle th;
    cc_xfer_progress_fn fn;
    void *ctx;
    uint64_t total; /* 预期总长（不知道为 0，用响应给的） */
    cc_mutex mu;
} dl_prog;

static void dl_on_net(void *p, uint64_t sent, uint64_t send_total, uint64_t recv, uint64_t recv_total) {
    (void)sent;
    (void)send_total;
    dl_prog *dp = p;
    uint64_t total = dp->total ? dp->total : recv_total, out;
    cc_mutex_lock(&dp->mu);
    if (cc_xfer_throttle_next(&dp->th, recv, total, cc_now_ms(), &out)) dp->fn(dp->ctx, out, total);
    cc_mutex_unlock(&dp->mu);
}

/* 校验 .part 并改名为目标；不过则删除 .part */
static int dl_finish(const cc_xfer_dl_job *job, const char *part, uint64_t total_hint, cc_xfer_result *res) {
    char hex[65];
    uint64_t size = 0;
    int rc = cc_xfer_file_sha256(part, hex, &size);
    if (rc != 0) {
        set_err(res->error, sizeof res->error, "读取下载文件失败");
        return rc;
    }
    uint64_t want = job->expected_size ? job->expected_size : total_hint;
    if (want && size != want) {
        snprintf(res->error, sizeof res->error, "大小不符：%llu / %llu", (unsigned long long)size, (unsigned long long)want);
        cc_path_remove(part);
        return CC_ERR_CORRUPT;
    }
    if (job->expected_sha256 && *job->expected_sha256 && !ieq(hex, job->expected_sha256)) {
        set_err(res->error, sizeof res->error, "SHA-256 不符");
        cc_path_remove(part);
        return CC_ERR_CORRUPT;
    }
    cc_file *f = NULL; /* 改名前落盘：断电后不会留下名字对、内容不全的目标文件 */
    if (cc_file_open(part, &f) == 0) {
        rc = cc_file_sync(f);
        cc_file_close(f);
    }
    if (rc != 0 || !f) {
        set_err(res->error, sizeof res->error, "写入下载文件失败");
        return rc ? rc : CC_ERR_IO;
    }
    rc = job->exclusive ? cc_path_rename_noreplace(part, job->dest_path) : cc_path_replace(part, job->dest_path);
    if (rc == CC_ERR_BUSY) set_err(res->error, sizeof res->error, "目标已存在");
    else if (rc != 0) set_err(res->error, sizeof res->error, "无法移动到目标位置");
    else cc_path_sync_parent(job->dest_path); /* 改名本身也落盘（POSIX）；失败不影响结果 */
    return rc;
}

int cc_xfer_download(cc_net *n, const cc_xfer_dl_job *job, cc_xfer_result *res) {
    memset(res, 0, sizeof *res);
    if (!n || !job || !job->url || !job->dest_path || !*job->dest_path) {
        set_err(res->error, sizeof res->error, "参数无效");
        return CC_ERR_INVALID;
    }
    if (job->expected_size && job->max_size && job->expected_size > job->max_size) {
        set_err(res->error, sizeof res->error, "文件超过上限");
        return CC_ERR_TOO_BIG;
    }
    const char *suffix = job->part_suffix && *job->part_suffix ? job->part_suffix : ".part";
    size_t pl = strlen(job->dest_path) + strlen(suffix) + 1;
    char *part = malloc(pl);
    if (!part) {
        set_err(res->error, sizeof res->error, "内存不足");
        return CC_ERR_NOMEM;
    }
    snprintf(part, pl, "%s%s", job->dest_path, suffix);
    int retries = retries_of(job->max_retries);
    dl_prog dp;
    memset(&dp, 0, sizeof dp);
    cc_xfer_throttle_init(&dp.th, job->progress_interval_ms);
    dp.fn = job->progress;
    dp.ctx = job->progress_ctx;
    dp.total = job->expected_size;
    cc_mutex_init(&dp.mu);
    int rc = 0, failures = 0;
    uint64_t total_hint = 0;
    char vtag[128] = ""; /* 本次调用最近一次整份响应的强 ETag：之后的续传带 If-Range，服务端内容变了就整份重给 */
    bool tagged = job->resume_tag && job->resume_tag[0] == '"' && strlen(job->resume_tag) < 100;
    if (tagged) snprintf(vtag, sizeof vtag, "%s", job->resume_tag); /* 续传：If-Range 保证接上的是同一份内容 */
    else if (!job->expected_sha256 || !*job->expected_sha256) cc_path_remove(part); /* 上次留下的 .part 无从核对来源：从头下 */
    for (;;) {
        if (cc_net_cancel_fired(job->cancel)) {
            rc = CC_ERR_ABORTED;
            set_err(res->error, sizeof res->error, "已取消");
            break;
        }
        uint64_t have = file_len(part);
        if (job->expected_size && have > job->expected_size) { /* 上次的残留比应有的还长：重下 */
            cc_path_remove(part);
            have = 0;
        }
        if (job->expected_size && have == job->expected_size) { /* 上次已下完、没来得及校验改名 */
            rc = dl_finish(job, part, 0, res);
            if (rc != CC_ERR_CORRUPT) break;
            have = 0; /* 校验不过已删除：重下 */
        }
        char range[64], ifr[160];
        const char *hdrs[4] = { "Accept-Encoding: identity", NULL, NULL, NULL }; /* 落盘的必须是原始字节 */
        if (have) {
            snprintf(range, sizeof range, "Range: bytes=%llu-", (unsigned long long)have);
            hdrs[1] = range;
            if (vtag[0]) {
                snprintf(ifr, sizeof ifr, "If-Range: %s", vtag);
                hdrs[2] = ifr;
            }
        }
        cc_net_req q;
        memset(&q, 0, sizeof q);
        q.method = "GET";
        q.url = job->url;
        q.headers = hdrs;
        q.stall_ms = job->stall_ms > 0 ? job->stall_ms : DEF_STALL_MS;
        q.out_path = part;
        q.out_resume_from = have;
        q.max_body = job->max_size;
        q.cancel = job->cancel;
        if (job->progress) {
            q.progress = dl_on_net;
            q.progress_ctx = &dp;
        }
        cc_net_resp r;
        int nrc = cc_net_http(n, &q, &r);
        res->attempts++;
        res->net_err = nrc < 0 ? nrc : 0;
        res->status = nrc < 0 ? 0 : r.status;
        /* 整份响应（200）总是更新；206 或正文中途断开（响应头也在）只在还没有时记下 */
        if ((nrc == 0 && r.status == 200) || (!vtag[0] && (nrc < 0 || r.status == 206))) {
            char et[128];
            if (cc_net_resp_header(&r, "ETag", et, sizeof et) && et[0] == '"' && strlen(et) < 100)
                snprintf(vtag, sizeof vtag, "%s", et); /* 弱 ETag（W/）不能用于 If-Range */
        }
        if (nrc == 0 && (r.status == 200 || r.status == 206)) {
            char cr[128];
            uint64_t a, b, t;
            total_hint = r.status == 206 && cc_net_resp_header(&r, "Content-Range", cr, sizeof cr) &&
                                 cc_net_parse_content_range(cr, &a, &b, &t)
                             ? t
                             : 0;
            if (!total_hint && r.status == 200 && cc_net_resp_header(&r, "Content-Length", cr, sizeof cr))
                total_hint = strtoull(cr, NULL, 10); /* 按响应声明的长度校验，而不是拿写下的文件和它自己比 */
            bool partial = r.status == 206;
            cc_net_resp_free(&r);
            uint64_t now = file_len(part), want = job->expected_size ? job->expected_size : partial ? total_hint : 0;
            /* 200 且已收满它自己声明的长度：服务端的文件就这么大，再要也一样，交给 dl_finish 判大小不符 */
            bool whole = !partial && total_hint && now >= total_hint;
            if (want && now < want && !whole) { /* 正文不全（服务端只给了一段或提前结束）：接着续传，不删已下的部分 */
                bool grew = now > have; /* 不支持 Range 的服务端每次回 200 同样的短正文：没有增长，计失败并退避 */
                if (!grew && ++failures > retries) {
                    rc = CC_ERR_NETWORK;
                    set_err(res->error, sizeof res->error, "下载未完成");
                    break;
                }
                if (!grew && !nap(job->cancel, cc_xfer_backoff_ms(failures))) {
                    rc = CC_ERR_ABORTED;
                    set_err(res->error, sizeof res->error, "已取消");
                    break;
                }
                continue;
            }
            rc = dl_finish(job, part, total_hint, res);
            if (rc == 0 && job->progress) {
                uint64_t sz = file_len(job->dest_path);
                dl_on_net(&dp, 0, 0, sz, dp.total ? dp.total : sz);
            }
            break;
        }
        if (nrc == 0 && r.status == 416 && have) {
            /* 续传点已在文件尾：本地 .part 可能已完整（总长取 Content-Range 的 * /总长） */
            char cr[128];
            const char *slash = cc_net_resp_header(&r, "Content-Range", cr, sizeof cr) ? strchr(cr, '/') : NULL;
            total_hint = slash ? strtoull(slash + 1, NULL, 10) : 0;
            cc_net_resp_free(&r);
            if (total_hint == have || (!total_hint && job->expected_size == have)) {
                rc = dl_finish(job, part, total_hint, res);
                break;
            }
            cc_path_remove(part); /* 本地比服务端的还长：重下 */
            if (++failures > retries) {
                rc = CC_ERR_REJECTED;
                set_err(res->error, sizeof res->error, "续传位置无效");
                break;
            }
            continue;
        }
        if (nrc < 0) {
            snprintf(res->error, sizeof res->error, "%s", r.error);
            rc = nrc;
        } else {
            describe_status(&r, res->error, sizeof res->error);
            rc = r.status == 401 || r.status == 403 || r.status == 410 ? CC_ERR_EXPIRED : CC_ERR_REJECTED;
        }
        cc_net_resp_free(&r);
        if (rc == CC_ERR_PROTOCOL && have) { /* 本地 .part 与服务端对不上（被改过或服务端换了内容）：清掉重下一次 */
            cc_path_remove(part);
            if (++failures > retries) break;
            continue;
        }
        if (rc == CC_ERR_ABORTED || rc == CC_ERR_EXPIRED || rc == CC_ERR_TOO_BIG || rc == CC_ERR_IO) break;
        if (!cc_xfer_retryable(res->net_err, res->status) || ++failures > retries) break;
        if (!nap(job->cancel, cc_xfer_backoff_ms(failures))) {
            rc = CC_ERR_ABORTED;
            set_err(res->error, sizeof res->error, "已取消");
            break;
        }
    }
    snprintf(res->etag, sizeof res->etag, "%s", vtag);
    cc_mutex_destroy(&dp.mu);
    free(part);
    return rc;
}
