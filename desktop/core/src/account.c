/* 账号页（合同与规则见 account.h）。 */
#include "account.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "attach.h"
#include "crypto.h"
#include "fileio.h"
#include "imgcodec.h"
#include "json.h"
#include "log.h"
#include "thread.h"
#include "transfer.h"
#include "utf8.h"

#ifdef _WIN32
#define PATH_SEP "\\"
#else
#define PATH_SEP "/"
#endif

#define TAG "account"
#define ID_MAX 128
#define DIAG_SEEN_MAX 64
#define DIAG_THROTTLE_MS 60000

struct cc_ac {
    cc_ac_host h;
    char *app_version, *platform; /* 配置字符串的副本（核心创建后不保留原配置） */
    /* 诊断日志上报去重与节流（diag_thread 与主 worker 可能并发读写，受 diag_mu 保护） */
    cc_mutex diag_mu;
    uint64_t diag_sess;
    uint64_t diag_last_check_ms;
    char diag_seen[DIAG_SEEN_MAX][ID_MAX + 1];
    int diag_seen_n;
    int diag_seen_head;
};

static char *dups(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static bool id_ok(const char *s) {
    if (!s || !*s || strlen(s) > ID_MAX) return false;
    for (const char *p = s; *p; p++) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
            return false;
    }
    return true;
}

static const char *jstr(const cj_val *o, const char *k) {
    const cj_val *v = cj_obj_get(o, k);
    return cj_is_str(v) ? cj_get_str(v) : NULL;
}

static bool jbool(const cj_val *o, const char *k) {
    const cj_val *v = cj_obj_get(o, k);
    return cj_is_bool(v) && cj_get_bool(v);
}

static size_t chars(const char *s, size_t n) {
    size_t c = 0;
    for (size_t i = 0; i < n;) {
        size_t l = cc_utf8_seq_len((const uint8_t *)s + i, n - i);
        i += l ? l : 1;
        c++;
    }
    return c;
}

/* 去首尾空白后的副本（合法 UTF-8、字符数 min..max）；不合法返回 NULL */
static char *trim_dup(const char *s, size_t min, size_t max) {
    if (!s || !cc_utf8_valid((const uint8_t *)s, strlen(s))) return NULL;
    size_t len = 0, off = cc_utf8_trim_space(s, strlen(s), &len);
    size_t n = chars(s + off, len);
    if (n < min || n > max) return NULL;
    char *o = malloc(len + 1);
    if (!o) return NULL;
    memcpy(o, s + off, len);
    o[len] = 0;
    return o;
}

/* 前 max 个字符（按码点）的副本 */
static char *prefix_chars(const char *s, size_t max) {
    size_t n = strlen(s), i = 0, c = 0;
    while (i < n && c < max) {
        size_t l = cc_utf8_seq_len((const uint8_t *)s + i, n - i);
        i += l ? l : 1;
        c++;
    }
    char *o = malloc(i + 1);
    if (!o) return NULL;
    memcpy(o, s, i);
    o[i] = 0;
    return o;
}

/* ---------------------------------------------------------------- 纯函数 */

char *cc_ac_profile_body(const char *nickname, const char *signature) {
    if (!nickname && !signature) return NULL;
    char *nick = nickname ? trim_dup(nickname, 1, AC_NICK_MAX) : NULL;
    char *sig = signature ? trim_dup(signature, 0, AC_SIGNATURE_MAX) : NULL;
    if ((nickname && !nick) || (signature && !sig)) {
        free(nick);
        free(sig);
        return NULL;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    if (nick) {
        cj_w_key(&w, "nickname");
        cj_w_str(&w, nick);
    }
    if (sig) {
        cj_w_key(&w, "signature");
        cj_w_str(&w, sig);
    }
    cj_w_obj_end(&w);
    free(nick);
    free(sig);
    return cj_w_finish(&w, NULL);
}

char *cc_ac_password_body(const char *old_password, const char *new_password) {
    if (!old_password || !*old_password || !new_password || strlen(old_password) > AC_PASSWORD_MAX) return NULL;
    size_t n = strlen(new_password);
    if (n < AC_PASSWORD_MIN || n > AC_PASSWORD_MAX || !strcmp(old_password, new_password)) return NULL;
    if (!cc_utf8_valid((const uint8_t *)new_password, n)) return NULL;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "old_password");
    cj_w_str(&w, old_password);
    cj_w_key(&w, "new_password");
    cj_w_str(&w, new_password);
    cj_w_obj_end(&w);
    char *out = cj_w_finish(&w, NULL); /* 写缓冲已交给 out；中间的扩容副本没法清零（同登录请求） */
    return out;
}

const char *cc_ac_log_mime(const char *path) {
    const char *dot = path ? strrchr(path, '.') : NULL;
    if (!dot || strpbrk(dot, "/\\")) return NULL;
    char ext[8];
    size_t i = 0;
    for (const char *p = dot + 1; *p && i < sizeof ext - 1; p++) ext[i++] = (char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
    ext[i] = 0;
    if (strlen(dot + 1) >= sizeof ext) return NULL;
    if (!strcmp(ext, "txt") || !strcmp(ext, "log")) return "text/plain";
    if (!strcmp(ext, "json")) return "application/json";
    if (!strcmp(ext, "zip")) return "application/zip";
    if (!strcmp(ext, "gz")) return "application/gzip";
    return NULL;
}

char *cc_ac_feedback_in(const char *content, const char *contact, const char *category, const char *const *shots,
                        size_t n_shots, const char *log_path, const char *client_info_json, const char *app_version,
                        const char *platform) {
    static const char *const cats[] = { "experience", "feature", "performance", "other" };
    static const char *const info_keys[] = { "app_version", "build", "platform", "os", "model", "network" };
    if (n_shots > AC_FB_SHOTS_MAX || (n_shots && !shots)) return NULL;
    for (size_t i = 0; i < n_shots; i++)
        if (!shots[i] || !*shots[i]) return NULL;
    if (log_path && *log_path && !cc_ac_log_mime(log_path)) return NULL;
    bool cat_ok = !category || !*category;
    for (size_t i = 0; !cat_ok && i < sizeof cats / sizeof cats[0]; i++) cat_ok = !strcmp(category, cats[i]);
    if (!cat_ok) return NULL;
    char *body = trim_dup(content, 1, AC_FB_CONTENT_MAX);
    char *ct = contact ? trim_dup(contact, 0, AC_FB_CONTACT_MAX) : NULL;
    if (!body || (contact && !ct)) {
        free(body);
        free(ct);
        return NULL;
    }
    cj_doc *d = client_info_json ? cj_read(client_info_json, strlen(client_info_json), NULL) : NULL;
    const cj_val *ci = cj_doc_get_root(d);
    if (client_info_json && !cj_is_obj(ci)) {
        cj_doc_free(d);
        free(body);
        free(ct);
        return NULL;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "content");
    cj_w_str(&w, body);
    cj_w_key(&w, "contact");
    cj_w_str(&w, ct && *ct ? ct : NULL);
    cj_w_key(&w, "category");
    cj_w_str(&w, category && *category ? category : NULL);
    cj_w_key(&w, "screenshots");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < n_shots; i++) cj_w_str(&w, shots[i]);
    cj_w_arr_end(&w);
    cj_w_key(&w, "log");
    cj_w_str(&w, log_path && *log_path ? log_path : NULL);
    cj_w_key(&w, "client_info");
    cj_w_obj_begin(&w);
    for (size_t i = 0; i < sizeof info_keys / sizeof info_keys[0]; i++) {
        const char *v = jstr(ci, info_keys[i]);
        if (!v || !*v) v = !strcmp(info_keys[i], "app_version") ? app_version : !strcmp(info_keys[i], "platform") ? platform : NULL;
        if (!v || !*v || !cc_utf8_valid((const uint8_t *)v, strlen(v))) continue;
        char *t = prefix_chars(v, AC_FB_INFO_MAX); /* 服务端超过 128 字符整单拒绝：截断 */
        if (!t) continue;
        cj_w_key(&w, info_keys[i]);
        cj_w_str(&w, t);
        free(t);
    }
    cj_w_obj_end(&w);
    cj_w_obj_end(&w);
    cj_doc_free(d);
    free(body);
    free(ct);
    return cj_w_finish(&w, NULL);
}

/* ---------------------------------------------------------------- 状态与公共收尾 */

cc_ac *cc_ac_new(const cc_ac_host *h) {
    cc_ac *ac = calloc(1, sizeof *ac);
    if (!ac) return NULL;
    ac->h = *h;
    ac->app_version = dups(h->app_version);
    ac->platform = dups(h->platform);
    ac->h.app_version = ac->app_version;
    ac->h.platform = ac->platform;
    cc_mutex_init(&ac->diag_mu);
    return ac;
}

void cc_ac_free(cc_ac *ac) {
    if (!ac) return;
    cc_mutex_destroy(&ac->diag_mu);
    free(ac->app_version);
    free(ac->platform);
    free(ac);
}

const char *cc_ac_app_version(const cc_ac *ac) { return ac ? ac->app_version : NULL; }
const char *cc_ac_platform(const cc_ac *ac) { return ac ? ac->platform : NULL; }

static bool sess_ok(cc_ac *ac, uint64_t sess) { return sess && ac->h.session(ac->h.ctx, NULL, 0) == sess; }

static void cancelled(cc_ac *ac, cc_req req) {
    if (req) ac->h.fail_local(ac->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "会话已变化");
}

static void done(cc_ac *ac, cc_req req, char *payload) {
    if (req) ac->h.emit(ac->h.ctx, CC_EV_DONE, req, 0, NULL, payload ? payload : dups("{}"));
    else free(payload);
}

static void bad(cc_ac *ac, cc_req req, const char *msg) { ac->h.fail_local(ac->h.ctx, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, msg); }

/* 本地失败带上阶段（extra 是 JSON 片段，如 "stage":"upload","index":1） */
/* server：msg 是服务端给的说明（进 payload 的 server_message） */
static void fail_ext2(cc_ac *ac, cc_req req, int fail, int code, long status, const char *msg, bool server,
                      const char *extra) {
    cc_api_result x;
    memset(&x, 0, sizeof x);
    x.fail = fail;
    x.net_err = code;
    x.status = status;
    snprintf(x.message, sizeof x.message, "%s", msg);
    x.server_message = server;
    ac->h.emit_fail(ac->h.ctx, req, &x, extra);
}

static void fail_ext(cc_ac *ac, cc_req req, int fail, int code, long status, const char *msg, const char *extra) {
    fail_ext2(ac, req, fail, code, status, msg, false, extra);
}

static int call(cc_ac *ac, const char *method, const char *path, const cc_api_kv *qv, size_t nq, const char *body,
                cc_net_cancel *cancel, cc_api_result *r) {
    cc_api_req q;
    memset(&q, 0, sizeof q);
    q.method = method;
    q.path = path;
    q.query = qv;
    q.nquery = nq;
    q.json = body;
    q.cancel = cancel;
    memset(r, 0, sizeof *r);
    return ac->h.call(ac->h.ctx, &q, r);
}

/* 发请求：会话变了以取消结束、失败推 FAILED（extra 可为 NULL；emit_err=false 时静默返回 false）。
 * 返回 true 时 r 有效（调用方释放） */
static bool request_opt(cc_ac *ac, cc_req req, uint64_t sess, const char *method, const char *path,
                        const cc_api_kv *qv, size_t nq, const char *body, cc_net_cancel *cancel,
                        cc_api_result *r, const char *extra, bool emit_err) {
    if (!sess_ok(ac, sess)) {
        if (emit_err) cancelled(ac, req);
        return false;
    }
    int rc = call(ac, method, path, qv, nq, body, cancel, r);
    if (!sess_ok(ac, sess)) {
        cc_api_result_free(r);
        if (emit_err) cancelled(ac, req);
        return false;
    }
    if (rc != 0) {
        if (emit_err) ac->h.emit_fail(ac->h.ctx, req, r, extra);
        cc_api_result_free(r);
        return false;
    }
    return true;
}

static bool request(cc_ac *ac, cc_req req, uint64_t sess, const char *method, const char *path, const cc_api_kv *qv,
                    size_t nq, const char *body, cc_net_cancel *cancel, cc_api_result *r, const char *extra) {
    return request_opt(ac, req, sess, method, path, qv, nq, body, cancel, r, extra, true);
}

static void w_opt(cj_writer *w, const char *k, const cj_val *o, const char *src) {
    cj_w_key(w, k);
    const cj_val *v = cj_obj_get(o, src ? src : k);
    if (cj_is_str(v)) cj_w_str(w, cj_get_str(v));
    else cj_w_null(w);
}

static void sha_hex(const void *data, size_t n, char out[65]) {
    uint8_t d[32];
    cc_sha256(data, n, d);
    cc_hex_lower(d, 32, out);
}

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *bs = strrchr(path, '\\');
    if (bs && (!slash || bs > slash)) slash = bs;
#endif
    return slash ? slash + 1 : path;
}

/* ---------------------------------------------------------------- 签名直传（头像与反馈附件共用） */

typedef struct {
    const char *sign_path, *commit_path;
    const char *purpose;  /* 反馈：screenshot | diagnostic_log；头像为 NULL（带 filename） */
    const char *filename; /* 头像 */
    const char *mime;
    const char *what;     /* 失败说明里的名称 */
    int index;            /* 反馈截图序号；其他为 -1 */
} up_spec;

static void up_extra(char *out, size_t cap, const up_spec *sp, const char *stage) {
    if (sp->index >= 0) snprintf(out, cap, "\"stage\":\"%s\",\"index\":%d", stage, sp->index);
    else if (sp->purpose) snprintf(out, cap, "\"stage\":\"%s\",\"purpose\":\"%s\"", stage, sp->purpose);
    else snprintf(out, cap, "\"stage\":\"%s\"", stage);
}

/* 0 成功（*key malloc；commit 非 NULL 时交出提交响应，调用方释放）；-1 失败（emit_err 为 true 时已推失败或取消） */
static int sig_upload_ex(cc_ac *ac, cc_req req, uint64_t sess, const up_spec *sp, const char *data, size_t len,
                         cc_net_cancel *cancel, char **key, cc_api_result *commit, bool emit_err, int timeout_ms,
                         int stall_ms, int max_retries) {
    *key = NULL;
    char sha[65], ext[96], msg[96];
    sha_hex(data, len, sha);
    char *kk = NULL;
    for (int attempt = 0; attempt < 2 && !kk; attempt++) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        if (sp->purpose) {
            cj_w_key(&w, "purpose");
            cj_w_str(&w, sp->purpose);
        }
        if (sp->filename) {
            cj_w_key(&w, "filename");
            cj_w_str(&w, sp->filename);
        }
        cj_w_key(&w, "content_type");
        cj_w_str(&w, sp->mime);
        cj_w_key(&w, "file_size");
        cj_w_int(&w, (int64_t)len);
        cj_w_key(&w, "hash_value");
        cj_w_str(&w, sha);
        cj_w_key(&w, "hash_alg");
        cj_w_int(&w, 2);
        cj_w_obj_end(&w);
        char *body = cj_w_finish(&w, NULL);
        up_extra(ext, sizeof ext, sp, "sign");
        if (!body) {
            if (emit_err) fail_ext(ac, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, 0, "内存不足", ext);
            return -1;
        }
        cc_api_result r;
        bool ok = request_opt(ac, req, sess, "POST", sp->sign_path, NULL, 0, body, cancel, &r, ext, emit_err);
        free(body);
        if (!ok) return -1;
        const char *k = jstr(r.payload, "key");
        if (!jbool(r.payload, "success") || !k || !*k) { /* 头像：类型 / 大小不对时服务端 200 + success false */
            const char *m = jstr(r.payload, "message");
            snprintf(msg, sizeof msg, "%s签名响应格式不对", sp->what);
            if (emit_err)
                fail_ext2(ac, req, cj_is_obj(r.payload) && m ? CC_FAIL_UNKNOWN : CC_FAIL_DECODING, CC_ERR_INVALID,
                          r.status, m && *m ? m : msg, m && *m, ext);
            cc_api_result_free(&r);
            return -1;
        }
        const cj_val *sv = cj_obj_get(r.payload, "signature");
        if (!sv || cj_is_null(sv)) { /* 同内容传过：直接提交（头像） */
            kk = dups(k);
            cc_api_result_free(&r);
            if (!kk) {
                if (emit_err) fail_ext(ac, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, 0, "内存不足", ext);
                return -1;
            }
            break;
        }
        cc_xfer_sig sig;
        memset(&sig, 0, sizeof sig);
        if (cc_xfer_sig_parse(sv, &sig) != 0) {
            cc_xfer_sig_free(&sig);
            cc_api_result_free(&r);
            snprintf(msg, sizeof msg, "%s签名响应格式不对", sp->what);
            if (emit_err) fail_ext(ac, req, CC_FAIL_DECODING, CC_ERR_PROTOCOL, 0, msg, ext);
            return -1;
        }
        char *k2 = dups(k);
        cc_api_result_free(&r);
        if (!k2) {
            cc_xfer_sig_free(&sig);
            if (emit_err) fail_ext(ac, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, 0, "内存不足", ext);
            return -1;
        }
        cc_xfer_put_job job;
        memset(&job, 0, sizeof job);
        job.sig = &sig;
        job.content_type = sp->mime;
        job.data = data;
        job.len = len;
        job.timeout_ms = timeout_ms;
        job.stall_ms = stall_ms;
        job.max_retries = max_retries;
        job.cancel = cancel;
        cc_xfer_result xr;
        memset(&xr, 0, sizeof xr);
        int prc = cc_xfer_put(ac->h.net(ac->h.ctx), &job, &xr);
        cc_xfer_sig_free(&sig);
        if (prc == CC_ERR_EXPIRED && attempt == 0) { /* 签名过期：重签一次 */
            free(k2);
            continue;
        }
        if (prc != 0) {
            free(k2);
            up_extra(ext, sizeof ext, sp, "upload");
            if (emit_err) {
                if (cc_net_cancel_fired(cancel) || prc == CC_ERR_ABORTED) {
                    ac->h.fail_local(ac->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "已取消");
                } else {
                    snprintf(msg, sizeof msg, "%s上传失败", sp->what);
                    fail_ext(ac, req, xr.net_err ? CC_FAIL_OFFLINE : CC_FAIL_SERVER, xr.net_err, xr.status,
                             xr.error[0] ? xr.error : msg, ext);
                }
            }
            return -1;
        }
        if (!sess_ok(ac, sess)) {
            free(k2);
            if (emit_err) cancelled(ac, req);
            return -1;
        }
        kk = k2;
    }
    if (!kk) {
        up_extra(ext, sizeof ext, sp, "upload");
        snprintf(msg, sizeof msg, "%s上传地址已过期", sp->what);
        if (emit_err) fail_ext(ac, req, CC_FAIL_SERVER, CC_ERR_EXPIRED, 0, msg, ext);
        return -1;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "key");
    cj_w_str(&w, kk);
    cj_w_obj_end(&w);
    char *body = cj_w_finish(&w, NULL);
    up_extra(ext, sizeof ext, sp, "commit");
    if (!body) {
        free(kk);
        if (emit_err) fail_ext(ac, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, 0, "内存不足", ext);
        return -1;
    }
    cc_api_result r;
    bool ok = request_opt(ac, req, sess, "POST", sp->commit_path, NULL, 0, body, cancel, &r, ext, emit_err);
    free(body);
    if (!ok) {
        free(kk);
        return -1;
    }
    if (!jbool(r.payload, "success")) {
        const char *m = jstr(r.payload, "message");
        snprintf(msg, sizeof msg, "%s提交响应格式不对", sp->what);
        if (emit_err)
            fail_ext2(ac, req, cj_is_obj(r.payload) && m ? CC_FAIL_UNKNOWN : CC_FAIL_DECODING, CC_ERR_INVALID,
                      r.status, m && *m ? m : msg, m && *m, ext);
        cc_api_result_free(&r);
        free(kk);
        return -1;
    }
    if (commit) *commit = r;
    else cc_api_result_free(&r);
    *key = kk;
    return 0;
}

static int sig_upload(cc_ac *ac, cc_req req, uint64_t sess, const up_spec *sp, const char *data, size_t len,
                      cc_net_cancel *cancel, char **key, cc_api_result *commit) {
    return sig_upload_ex(ac, req, sess, sp, data, len, cancel, key, commit, true, 0, 0, 0);
}

/* 读本机文件（≤max）；失败推 prepare 阶段的失败 */
static char *read_file(cc_ac *ac, cc_req req, const up_spec *sp, const char *path, uint64_t max, size_t *len) {
    char ext[96], msg[96];
    up_extra(ext, sizeof ext, sp, "prepare");
    uint64_t size = 0;
    int64_t mt = 0;
    if (cc_path_stat(path, &size, &mt) != 0) {
        snprintf(msg, sizeof msg, "%s文件不存在", sp->what);
        fail_ext(ac, req, CC_FAIL_UNKNOWN, CC_ERR_IO, 0, msg, ext);
        return NULL;
    }
    if (!size || size > max) {
        snprintf(msg, sizeof msg, size ? "%s太大（最大 %d MB）" : "%s是空文件", sp->what, (int)(max >> 20));
        fail_ext(ac, req, CC_FAIL_UNKNOWN, size ? CC_ERR_TOO_BIG : CC_ERR_INVALID, 0, msg, ext);
        return NULL;
    }
    char *data = NULL;
    if (cc_file_read_all(path, (size_t)max, &data, len) != 0 || *len != size) {
        free(data);
        snprintf(msg, sizeof msg, "%s读取失败", sp->what);
        fail_ext(ac, req, CC_FAIL_UNKNOWN, CC_ERR_IO, 0, msg, ext);
        return NULL;
    }
    return data;
}

/* ---------------------------------------------------------------- 资料与头像 */

static void run_profile(cc_ac *ac, cc_req req, const char *body, uint64_t sess, cc_net_cancel *cancel) {
    if (!body) {
        ac->h.fail_local(ac->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "资料参数不对");
        return;
    }
    cc_api_result r;
    if (!request(ac, req, sess, "PATCH", "/users/me", NULL, 0, body, cancel, &r, NULL)) return;
    if (!cj_is_obj(r.payload) || !jstr(r.payload, "id")) {
        cc_api_result_free(&r);
        bad(ac, req, "用户信息格式不对");
        return;
    }
    ac->h.set_user(ac->h.ctx, sess, r.payload); /* 本人收不到 friend_profile_updated：直接用响应 */
    cj_writer w;
    cj_w_init(&w);
    cj_w_val(&w, r.payload);
    cc_api_result_free(&r);
    done(ac, req, cj_w_finish(&w, NULL));
}

static void run_avatar(cc_ac *ac, cc_req req, const char *path, uint64_t sess, cc_net_cancel *cancel) {
    up_spec sp = { "/users/me/avatar/direct-upload", "/users/me/avatar/commit", NULL, NULL, NULL, "头像", -1 };
    const char *mime = path ? cc_at_mime_of(path) : NULL;
    if (!mime || strncmp(mime, "image/", 6) != 0) {
        fail_ext(ac, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, 0, "头像只支持图片", "\"stage\":\"prepare\"");
        return;
    }
    if (!sess_ok(ac, sess)) {
        cancelled(ac, req);
        return;
    }
    /* 压缩：长边 1024、JPEG 0.85（同群头像 / iOS）；压不了照原图 */
    char tmpd[1024], dst[1200];
    dst[0] = 0;
    const char *up = path;
    sp.mime = mime;
    if (ac->h.tmp_dir && ac->h.tmp_dir(ac->h.ctx, tmpd, sizeof tmpd) && cc_path_mkdirs(tmpd) == 0) {
        snprintf(dst, sizeof dst, "%s" PATH_SEP "me-avatar-%llu.img", tmpd, (unsigned long long)req);
        cc_imgc_result res;
        memset(&res, 0, sizeof res);
        if (cc_imgc_compress_file(path, dst, AC_AVATAR_EDGE, AC_AVATAR_QUALITY, &res) == 0 && res.compressed) {
            up = dst;
            sp.mime = res.png ? "image/png" : "image/jpeg";
        } else {
            cc_path_remove(dst);
            dst[0] = 0;
        }
    }
    sp.filename = !strcmp(sp.mime, "image/png") ? "avatar.png" : !strcmp(sp.mime, "image/jpeg") ? "avatar.jpg" : base_name(path);
    size_t len = 0;
    char *data = read_file(ac, req, &sp, up, AC_AVATAR_MAX_BYTES, &len);
    char *key = NULL;
    cc_api_result cr;
    memset(&cr, 0, sizeof cr);
    int rc = data ? sig_upload(ac, req, sess, &sp, data, len, cancel, &key, &cr) : -1;
    free(data);
    if (dst[0]) cc_path_remove(dst);
    if (rc != 0) return;
    free(key);
    char *url = dups(jstr(cr.payload, "download_url"));
    cc_api_result_free(&cr);
    /* 刷新本人信息（avatar_url）；失败不影响结果，user 为 null */
    cc_api_result r;
    memset(&r, 0, sizeof r);
    bool live = sess_ok(ac, sess);
    int mrc = live ? call(ac, NULL, "/auth/me", NULL, 0, NULL, cancel, &r) : -1;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "avatar_url");
    cj_w_str(&w, url);
    cj_w_key(&w, "user");
    if (mrc == 0 && cj_is_obj(r.payload) && sess_ok(ac, sess)) {
        ac->h.set_user(ac->h.ctx, sess, r.payload);
        cj_w_val(&w, r.payload);
    } else {
        cj_w_null(&w);
        if (live) cc_log(CC_LOG_WARN, TAG, "avatar: refresh me failed status=%ld", r.status);
    }
    cj_w_obj_end(&w);
    if (live) cc_api_result_free(&r);
    free(url);
    if (!sess_ok(ac, sess)) {
        cj_w_free(&w);
        cancelled(ac, req);
        return;
    }
    done(ac, req, cj_w_finish(&w, NULL));
}

/* ---------------------------------------------------------------- 改密码 */

static void run_password(cc_ac *ac, cc_req req, const char *body, uint64_t sess, cc_net_cancel *cancel) {
    if (!body) {
        ac->h.fail_local(ac->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "密码参数不对");
        return;
    }
    cc_api_result r;
    if (!request(ac, req, sess, "POST", "/users/me/password", NULL, 0, body, cancel, &r, NULL)) return;
    cc_api_result_free(&r);
    done(ac, req, dups("{\"changed\":true}"));
}

/* ---------------------------------------------------------------- 设备 */

static bool dev_active(const cj_val *d) {
    const cj_val *rv = cj_obj_get(d, "revokedAt");
    return !rv || cj_is_null(rv);
}

static void run_devices(cc_ac *ac, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    cc_api_result r;
    if (!request(ac, req, sess, NULL, "/auth/devices", NULL, 0, NULL, cancel, &r, NULL)) return;
    if (!cj_is_arr(r.payload)) {
        cc_api_result_free(&r);
        bad(ac, req, "设备列表格式不对");
        return;
    }
    char me[ID_MAX + 1] = "";
    if (ac->h.device_id) ac->h.device_id(ac->h.ctx, me, sizeof me);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "devices");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < cj_arr_size(r.payload) && i < 500; i++) {
        const cj_val *d = cj_arr_get(r.payload, i);
        const char *id = jstr(d, "deviceId");
        if (!cj_is_obj(d) || !id_ok(id)) continue;
        cj_w_obj_begin(&w);
        w_opt(&w, "device_id", d, "deviceId");
        w_opt(&w, "device_name", d, "deviceName");
        w_opt(&w, "platform", d, "platform");
        w_opt(&w, "last_seen_at", d, "lastSeenAt");
        w_opt(&w, "created_at", d, "createdAt");
        w_opt(&w, "revoked_at", d, "revokedAt");
        cj_w_key(&w, "current"); /* 服务端标的为准；没标时按本机设备 ID */
        cj_w_bool(&w, jbool(d, "isCurrent") || (me[0] && !strcmp(me, id)));
        cj_w_obj_end(&w);
    }
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    cc_api_result_free(&r);
    done(ac, req, cj_w_finish(&w, NULL));
}

/* 撤销一台：0 成功，1 已撤销（404），-1 失败（r 留给调用方报错后释放；其他情况 r 已释放） */
static int revoke_one(cc_ac *ac, const char *id, cc_net_cancel *cancel, cc_api_result *r) {
    char path[ID_MAX + 48];
    snprintf(path, sizeof path, "/auth/devices/%s/revoke", id);
    int rc = call(ac, "POST", path, NULL, 0, NULL, cancel, r);
    if (rc == 0) {
        cc_api_result_free(r);
        return 0;
    }
    if (r->status == 404) {
        cc_api_result_free(r);
        return 1;
    }
    return -1;
}

static void run_revoke(cc_ac *ac, cc_req req, const char *id, uint64_t sess, cc_net_cancel *cancel) {
    char me[ID_MAX + 1] = "";
    if (ac->h.device_id) ac->h.device_id(ac->h.ctx, me, sizeof me);
    if (!id_ok(id) || (me[0] && !strcmp(me, id))) { /* 本机设备用退出 */
        ac->h.fail_local(ac->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "设备参数不对");
        return;
    }
    if (!sess_ok(ac, sess)) {
        cancelled(ac, req);
        return;
    }
    cc_api_result r;
    int rc = revoke_one(ac, id, cancel, &r);
    if (!sess_ok(ac, sess)) {
        if (rc == -1) cc_api_result_free(&r);
        cancelled(ac, req);
        return;
    }
    if (rc == -1) {
        ac->h.emit_fail(ac->h.ctx, req, &r, NULL);
        cc_api_result_free(&r);
        return;
    }
    char buf[ID_MAX + 64];
    snprintf(buf, sizeof buf, "{\"device_id\":\"%s\",\"already\":%s}", id, rc == 1 ? "true" : "false");
    done(ac, req, dups(buf));
}

static void run_revoke_others(cc_ac *ac, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    cc_api_result r;
    if (!request(ac, req, sess, NULL, "/auth/devices", NULL, 0, NULL, cancel, &r, NULL)) return;
    if (!cj_is_arr(r.payload)) {
        cc_api_result_free(&r);
        bad(ac, req, "设备列表格式不对");
        return;
    }
    char me[ID_MAX + 1] = "";
    if (ac->h.device_id) ac->h.device_id(ac->h.ctx, me, sizeof me);
    int revoked = 0, failed = 0;
    for (size_t i = 0; i < cj_arr_size(r.payload) && i < 500; i++) {
        const cj_val *d = cj_arr_get(r.payload, i);
        const char *id = jstr(d, "deviceId");
        if (!cj_is_obj(d) || !id_ok(id) || jbool(d, "isCurrent") || (me[0] && !strcmp(me, id)) || !dev_active(d)) continue;
        if (!sess_ok(ac, sess) || cc_net_cancel_fired(cancel)) break;
        cc_api_result x;
        int rc = revoke_one(ac, id, cancel, &x);
        if (rc == -1) {
            cc_log(CC_LOG_WARN, TAG, "revoke others: one failed status=%ld", x.status);
            cc_api_result_free(&x);
            failed++;
        } else {
            revoked++;
        }
    }
    cc_api_result_free(&r);
    if (!sess_ok(ac, sess)) {
        cancelled(ac, req);
        return;
    }
    if (cc_net_cancel_fired(cancel)) {
        ac->h.fail_local(ac->h.ctx, req, CC_FAIL_CANCELLED, CC_ERR_ABORTED, "已取消");
        return;
    }
    char buf[96];
    snprintf(buf, sizeof buf, "{\"revoked\":%d,\"failed\":%d}", revoked, failed);
    done(ac, req, dups(buf));
}

/* ---------------------------------------------------------------- 登录记录 */

static void run_logins(cc_ac *ac, cc_req req, const char *lim, int offset, uint64_t sess, cc_net_cancel *cancel) {
    char uid[ID_MAX + 1] = "";
    uint64_t cur = ac->h.session(ac->h.ctx, uid, sizeof uid);
    if (!sess || cur != sess) {
        cancelled(ac, req);
        return;
    }
    int limit = lim ? atoi(lim) : 0;
    if (!id_ok(uid) || limit <= 0 || limit > AC_LOGINS_LIMIT_MAX || offset < 0) {
        ac->h.fail_local(ac->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "登录记录参数不对");
        return;
    }
    char path[ID_MAX + 64], ls[16], os[16];
    snprintf(path, sizeof path, "/users/%s/activity/login-history", uid);
    snprintf(ls, sizeof ls, "%d", limit);
    snprintf(os, sizeof os, "%d", offset);
    cc_api_kv q[2] = { { "limit", ls }, { "offset", os } };
    cc_api_result r;
    if (!request(ac, req, sess, NULL, path, q, 2, NULL, cancel, &r, NULL)) return;
    if (!cj_is_arr(r.payload)) {
        cc_api_result_free(&r);
        bad(ac, req, "登录记录格式不对");
        return;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "items");
    cj_w_arr_begin(&w);
    size_t n = cj_arr_size(r.payload);
    for (size_t i = 0; i < n && i < AC_LOGINS_LIMIT_MAX; i++) {
        const cj_val *it = cj_arr_get(r.payload, i);
        if (!cj_is_obj(it)) continue;
        cj_w_obj_begin(&w);
        static const char *const ks[] = { "id", "ip_address", "user_agent", "login_method", "login_at", "logout_at",
                                          "session_duration", "failure_reason" };
        for (size_t k = 0; k < sizeof ks / sizeof ks[0]; k++) w_opt(&w, ks[k], it, NULL);
        cj_w_key(&w, "success");
        cj_w_bool(&w, jbool(it, "success"));
        static const char *const objs[] = { "device_info", "location_info" };
        for (size_t k = 0; k < 2; k++) {
            const cj_val *v = cj_obj_get(it, objs[k]);
            cj_w_key(&w, objs[k]);
            if (cj_is_obj(v)) cj_w_val(&w, v);
            else cj_w_null(&w);
        }
        cj_w_obj_end(&w);
    }
    cj_w_arr_end(&w);
    cj_w_key(&w, "has_more"); /* 服务端不给总数：满页就认为还有 */
    cj_w_bool(&w, (int)n >= limit);
    cj_w_key(&w, "next_offset");
    cj_w_int(&w, (int64_t)offset + (int64_t)n);
    cj_w_obj_end(&w);
    cc_api_result_free(&r);
    done(ac, req, cj_w_finish(&w, NULL));
}

/* ---------------------------------------------------------------- 删除账号 */

static void run_delete(cc_ac *ac, cc_req req, uint64_t sess, cc_net_cancel *cancel) {
    cc_api_result r;
    if (!request(ac, req, sess, "DELETE", "/users/me", NULL, 0, NULL, cancel, &r, NULL)) return;
    cc_api_result_free(&r);
    done(ac, req, dups("{\"deleted\":true}"));
    if (ac->h.deleted) ac->h.deleted(ac->h.ctx, sess); /* 之后推 CC_EV_SESSION_ENDED（账号已删除） */
}

/* ---------------------------------------------------------------- 反馈 */

static void run_feedback(cc_ac *ac, cc_req req, const char *in, uint64_t sess, cc_net_cancel *cancel) {
    cj_doc *d = in ? cj_read(in, strlen(in), NULL) : NULL;
    const cj_val *v = cj_doc_get_root(d);
    const cj_val *shots = cj_obj_get(v, "screenshots");
    if (!jstr(v, "content") || !cj_is_arr(shots) || cj_arr_size(shots) > AC_FB_SHOTS_MAX) {
        cj_doc_free(d);
        ac->h.fail_local(ac->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "反馈参数不对");
        return;
    }
    if (!sess_ok(ac, sess)) {
        cj_doc_free(d);
        cancelled(ac, req);
        return;
    }
    char *keys[AC_FB_SHOTS_MAX] = { 0 }, *log_key = NULL;
    size_t nk = 0;
    bool ok = true;
    for (size_t i = 0; ok && i < cj_arr_size(shots); i++) {
        const char *p = cj_get_str(cj_arr_get(shots, i));
        up_spec sp = { "/feedbacks/attachments/signature", "/feedbacks/attachments/commit", "screenshot", NULL, NULL,
                       "截图", (int)i };
        sp.mime = p ? cc_at_mime_of(p) : NULL;
        if (!sp.mime || strncmp(sp.mime, "image/", 6) != 0) {
            char ext[64];
            up_extra(ext, sizeof ext, &sp, "prepare");
            fail_ext(ac, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, 0, "反馈截图只支持图片", ext);
            ok = false;
            break;
        }
        size_t len = 0;
        char *data = read_file(ac, req, &sp, p, AC_FB_SHOT_MAX_BYTES, &len);
        ok = data && sig_upload(ac, req, sess, &sp, data, len, cancel, &keys[nk], NULL) == 0;
        free(data);
        if (ok) nk++;
    }
    const char *lp = jstr(v, "log");
    if (ok && lp) {
        up_spec sp = { "/feedbacks/attachments/signature", "/feedbacks/attachments/commit", "diagnostic_log", NULL,
                       cc_ac_log_mime(lp), "诊断日志", -1 };
        size_t len = 0;
        char *data = sp.mime ? read_file(ac, req, &sp, lp, AC_FB_LOG_MAX_BYTES, &len) : NULL;
        if (!sp.mime) fail_ext(ac, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, 0, "诊断日志格式不对", "\"stage\":\"prepare\"");
        ok = data && sig_upload(ac, req, sess, &sp, data, len, cancel, &log_key, NULL) == 0;
        free(data);
    }
    char *body = NULL;
    if (ok) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "content");
        cj_w_str(&w, jstr(v, "content"));
        if (jstr(v, "contact")) {
            cj_w_key(&w, "contact");
            cj_w_str(&w, jstr(v, "contact"));
        }
        if (jstr(v, "category")) {
            cj_w_key(&w, "category");
            cj_w_str(&w, jstr(v, "category"));
        }
        cj_w_key(&w, "attachment_keys");
        cj_w_arr_begin(&w);
        for (size_t i = 0; i < nk; i++) cj_w_str(&w, keys[i]);
        cj_w_arr_end(&w);
        if (log_key) {
            cj_w_key(&w, "diagnostic_log_key");
            cj_w_str(&w, log_key);
        }
        const cj_val *ci = cj_obj_get(v, "client_info");
        if (cj_is_obj(ci) && cj_obj_size(ci)) {
            cj_w_key(&w, "client_info");
            cj_w_val(&w, ci);
        }
        cj_w_obj_end(&w);
        body = cj_w_finish(&w, NULL);
        if (!body) fail_ext(ac, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, 0, "内存不足", "\"stage\":\"submit\"");
    }
    for (size_t i = 0; i < nk; i++) free(keys[i]);
    free(log_key);
    cj_doc_free(d);
    if (!body) return;
    cc_api_result r;
    bool sent = request(ac, req, sess, "POST", "/feedbacks", NULL, 0, body, cancel, &r, "\"stage\":\"submit\"");
    free(body);
    if (!sent) return;
    const char *fid = jstr(r.payload, "feedback_id");
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "feedback_id");
    cj_w_str(&w, fid);
    cj_w_obj_end(&w);
    cc_api_result_free(&r);
    done(ac, req, cj_w_finish(&w, NULL));
}

/* ---------------------------------------------------------------- 诊断日志上报请求 */

static void diag_ensure_sess(cc_ac *ac, uint64_t sess) {
    cc_mutex_lock(&ac->diag_mu);
    if (ac->diag_sess != sess) {
        ac->diag_sess = sess;
        ac->diag_last_check_ms = 0;
        ac->diag_seen_n = 0;
        ac->diag_seen_head = 0;
    }
    cc_mutex_unlock(&ac->diag_mu);
}

static bool diag_seen_has(cc_ac *ac, const char *id) {
    cc_mutex_lock(&ac->diag_mu);
    bool found = false;
    for (int i = 0; i < ac->diag_seen_n; i++) {
        if (!strcmp(ac->diag_seen[i], id)) {
            found = true;
            break;
        }
    }
    cc_mutex_unlock(&ac->diag_mu);
    return found;
}

static void diag_seen_add(cc_ac *ac, const char *id) {
    if (!id || !*id || strlen(id) > ID_MAX) return;
    cc_mutex_lock(&ac->diag_mu);
    bool found = false;
    for (int i = 0; i < ac->diag_seen_n; i++) {
        if (!strcmp(ac->diag_seen[i], id)) {
            found = true;
            break;
        }
    }
    if (!found) {
        int idx = ac->diag_seen_head % DIAG_SEEN_MAX;
        snprintf(ac->diag_seen[idx], sizeof ac->diag_seen[idx], "%s", id);
        ac->diag_seen_head = (idx + 1) % DIAG_SEEN_MAX;
        if (ac->diag_seen_n < DIAG_SEEN_MAX) ac->diag_seen_n++;
    }
    cc_mutex_unlock(&ac->diag_mu);
}

static int diag_clamp_days(int days) {
    if (days < 1) return 3;
    if (days > 7) return 7;
    return days;
}

static const char *diag_platform_query(const cc_ac *ac) {
    if (!ac || !ac->platform) return NULL;
    if (!strcmp(ac->platform, "macos") || !strcmp(ac->platform, "windows")) return ac->platform;
    return NULL;
}

/* 0 成功；1 服务端已结束该任务（404/409，调用方可加入去重不再重试）；-1 失败 */
static int diag_upload_and_complete(cc_ac *ac, cc_req req, uint64_t sess, const char *id, int days,
                                    cc_net_cancel *cancel, bool emit_err) {
    if (!id_ok(id)) {
        if (emit_err) ac->h.fail_local(ac->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "任务 ID 不合法");
        return 1;
    }
    if (!sess_ok(ac, sess)) {
        if (emit_err) cancelled(ac, req);
        return -1;
    }
    days = diag_clamp_days(days);
    char dir[1024], zip_path[1280];
    if (!ac->h.tmp_dir || !ac->h.tmp_dir(ac->h.ctx, dir, sizeof dir)) {
        if (emit_err) fail_ext(ac, req, CC_FAIL_UNKNOWN, CC_ERR_IO, 0, "临时目录不可用", "\"stage\":\"prepare\"");
        return -1;
    }
    cc_path_mkdirs(dir);
    snprintf(zip_path, sizeof zip_path, "%s" PATH_SEP "diag-req-%s.zip", dir, id);
    int zrc = cc_log_export_zip(zip_path, days);
    if (zrc != 0) {
        cc_path_remove(zip_path);
        cc_log(CC_LOG_WARN, TAG, "diag log export failed id=%s days=%d rc=%d", id, days, zrc);
        if (emit_err) fail_ext(ac, req, CC_FAIL_UNKNOWN, zrc, 0, "诊断日志打包失败", "\"stage\":\"prepare\"");
        return -1;
    }
    char *data = NULL;
    size_t len = 0;
    int rrc = cc_file_read_all(zip_path, (size_t)AC_FB_LOG_MAX_BYTES, &data, &len);
    cc_path_remove(zip_path);
    if (rrc != 0 || !data || len == 0) {
        free(data);
        cc_log(CC_LOG_WARN, TAG, "diag log read failed id=%s rc=%d len=%zu", id, rrc, len);
        if (emit_err)
            fail_ext(ac, req, CC_FAIL_UNKNOWN, rrc ? rrc : CC_ERR_IO, 0,
                     rrc == CC_ERR_TOO_BIG ? "诊断日志超过 5 MiB 限制" : "诊断日志读取失败", "\"stage\":\"prepare\"");
        return -1;
    }
    up_spec sp = { "/feedbacks/attachments/signature", "/feedbacks/attachments/commit", "diagnostic_log", NULL,
                   "application/zip", "诊断日志", -1 };
    char *log_key = NULL;
    /* 诊断日志上报加硬超时与停顿限制：静默上报不重试，避免弱网长时间占用线程 */
    int urc = sig_upload_ex(ac, req, sess, &sp, data, len, cancel, &log_key, NULL, emit_err, 45000, 20000,
                            emit_err ? 1 : -1);
    free(data);
    if (urc != 0 || !log_key) {
        free(log_key);
        return -1;
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "diagnostic_log_key");
    cj_w_str(&w, log_key);
    cj_w_key(&w, "client_info");
    cj_w_obj_begin(&w);
    if (ac->app_version && *ac->app_version) {
        char *v = prefix_chars(ac->app_version, AC_FB_INFO_MAX);
        if (v) {
            cj_w_key(&w, "app_version");
            cj_w_str(&w, v);
            free(v);
        }
    }
    if (ac->platform && *ac->platform) {
        char *p = prefix_chars(ac->platform, AC_FB_INFO_MAX);
        if (p) {
            cj_w_key(&w, "platform");
            cj_w_str(&w, p);
            free(p);
        }
    }
    cj_w_obj_end(&w);
    cj_w_obj_end(&w);
    free(log_key);
    char *body = cj_w_finish(&w, NULL);
    if (!body) {
        if (emit_err) fail_ext(ac, req, CC_FAIL_UNKNOWN, CC_ERR_NOMEM, 0, "内存不足", "\"stage\":\"complete\"");
        return -1;
    }
    char path[256];
    snprintf(path, sizeof path, "/diagnostic-logs/%s/complete", id);
    if (!sess_ok(ac, sess)) {
        free(body);
        if (emit_err) cancelled(ac, req);
        return -1;
    }
    cc_api_result r;
    int crc = call(ac, "POST", path, NULL, 0, body, cancel, &r);
    free(body);
    if (!sess_ok(ac, sess)) {
        cc_api_result_free(&r);
        if (emit_err) cancelled(ac, req);
        return -1;
    }
    if (crc != 0) {
        bool terminal = (r.status == 404 || r.status == 409);
        cc_log(CC_LOG_WARN, TAG, "diag log complete failed id=%s status=%ld rc=%d", id, r.status, crc);
        if (emit_err) ac->h.emit_fail(ac->h.ctx, req, &r, "\"stage\":\"complete\"");
        cc_api_result_free(&r);
        return terminal ? 1 : -1;
    }
    cc_api_result_free(&r);
    cc_log(CC_LOG_INFO, TAG, "diag log uploaded id=%s days=%d silent=%d", id, days, emit_err ? 0 : 1);
    if (emit_err) done(ac, req, dups("{\"status\":\"uploaded\"}"));
    return 0;
}

static void run_diag_check(cc_ac *ac, uint64_t sess, bool force, cc_net_cancel *cancel) {
    if (!sess_ok(ac, sess)) return;
    diag_ensure_sess(ac, sess);
    uint64_t now = cc_now_ms();
    bool throttled = false;
    cc_mutex_lock(&ac->diag_mu);
    if (!force && ac->diag_last_check_ms > 0 && now >= ac->diag_last_check_ms &&
        now - ac->diag_last_check_ms < DIAG_THROTTLE_MS) {
        throttled = true;
    } else {
        ac->diag_last_check_ms = now;
    }
    cc_mutex_unlock(&ac->diag_mu);
    if (throttled) return;
    const char *plat = diag_platform_query(ac);
    cc_api_kv qv[1] = { { "platform", plat } };
    cc_api_result r;
    if (!request_opt(ac, 0, sess, "GET", "/diagnostic-logs/pending", plat ? qv : NULL, plat ? 1 : 0, NULL, cancel, &r,
                     NULL, false)) {
        return;
    }
    const cj_val *reqs = cj_obj_get(r.payload, "requests");
    size_t n = cj_is_arr(reqs) ? cj_arr_size(reqs) : 0;
    for (size_t i = 0; i < n; i++) {
        if (!sess_ok(ac, sess) || cc_net_cancel_fired(cancel)) break;
        const cj_val *it = cj_arr_get(reqs, i);
        const char *id = jstr(it, "id");
        if (!id_ok(id) || diag_seen_has(ac, id)) continue;
        const cj_val *dv = cj_obj_get(it, "days");
        int days = diag_clamp_days(cj_is_int(dv) ? (int)cj_get_sint(dv) : 3);
        bool silent = jbool(it, "silent");
        const char *reason = jstr(it, "reason");
        if (silent) {
            int dr = diag_upload_and_complete(ac, 0, sess, id, days, cancel, false);
            if (dr == 0 || dr == 1) diag_seen_add(ac, id);
        } else {
            diag_seen_add(ac, id);
            cj_writer w;
            cj_w_init(&w);
            cj_w_obj_begin(&w);
            cj_w_key(&w, "id");
            cj_w_str(&w, id);
            cj_w_key(&w, "days");
            cj_w_int(&w, days);
            cj_w_key(&w, "reason");
            cj_w_str(&w, reason && *reason ? reason : NULL);
            cj_w_obj_end(&w);
            char *payload = cj_w_finish(&w, NULL);
            if (payload) ac->h.emit(ac->h.ctx, CC_EV_DIAG_LOG_PROMPT, 0, 0, dups(id), payload);
        }
    }
    cc_api_result_free(&r);
}

static void run_diag_upload(cc_ac *ac, cc_req req, const char *id, int days, uint64_t sess, cc_net_cancel *cancel) {
    diag_ensure_sess(ac, sess);
    int dr = diag_upload_and_complete(ac, req, sess, id, days, cancel, true);
    if ((dr == 0 || dr == 1) && id_ok(id)) diag_seen_add(ac, id);
}

static void run_diag_decline(cc_ac *ac, cc_req req, const char *id, uint64_t sess, cc_net_cancel *cancel) {
    if (!id_ok(id)) {
        ac->h.fail_local(ac->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "任务 ID 不合法");
        return;
    }
    diag_ensure_sess(ac, sess);
    diag_seen_add(ac, id);
    char path[256];
    snprintf(path, sizeof path, "/diagnostic-logs/%s/decline", id);
    cc_api_result r;
    if (!request(ac, req, sess, "POST", path, NULL, 0, "{}", cancel, &r, NULL)) return;
    cc_api_result_free(&r);
    done(ac, req, dups("{\"status\":\"cancelled\"}"));
}

void cc_ac_run(cc_ac *ac, int kind, cc_req req, const char *a, const char *b, int code, uint64_t sess,
               cc_net_cancel *cancel) {
    if (!ac) return;
    switch (kind) {
    case CC_AC_CMD_PROFILE: run_profile(ac, req, a, sess, cancel); break;
    case CC_AC_CMD_AVATAR: run_avatar(ac, req, a, sess, cancel); break;
    case CC_AC_CMD_PASSWORD: run_password(ac, req, b, sess, cancel); break;
    case CC_AC_CMD_DEVICES: run_devices(ac, req, sess, cancel); break;
    case CC_AC_CMD_REVOKE: run_revoke(ac, req, a, sess, cancel); break;
    case CC_AC_CMD_REVOKE_OTHERS: run_revoke_others(ac, req, sess, cancel); break;
    case CC_AC_CMD_LOGINS: run_logins(ac, req, a, code, sess, cancel); break;
    case CC_AC_CMD_DELETE: run_delete(ac, req, sess, cancel); break;
    case CC_AC_CMD_FEEDBACK: run_feedback(ac, req, a, sess, cancel); break;
    case CC_AC_CMD_DIAG_CHECK: run_diag_check(ac, sess, code != 0, cancel); break;
    case CC_AC_CMD_DIAG_UPLOAD: run_diag_upload(ac, req, a, code, sess, cancel); break;
    case CC_AC_CMD_DIAG_DECLINE: run_diag_decline(ac, req, a, sess, cancel); break;
    default:
        if (req) ac->h.fail_local(ac->h.ctx, req, CC_FAIL_UNKNOWN, CC_ERR_INVALID, "未知命令");
        break;
    }
}
