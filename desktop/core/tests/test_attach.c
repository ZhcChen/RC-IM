/* 附件（022 T032 核心）：经核心 + 环回假服务端（API：SRV_HTTP_FN；对象存储：SRV_PUT；下载：SRV_BLOB）驱动：
 * 直传（签名、PUT、提交、发消息、上传中的待发行与进度、签名过期重签、秒传）、分片（初始化、分片签名与提交、合并、失败后续传）、
 * 取消（用户取消中止服务端分片会话）、丢弃、失败（服务端错误码、策略预检）、换账号作废、
 * 下载（默认目录、重名加序号、另存为、地址过期重换、失败后续传、取消删 .part）、
 * 图片压缩（系统编解码：长边 1600、透明转 PNG、不比原图小保留原图）与纯函数。 */
#include <limits.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifdef _WIN32
#include <sys/utime.h>
#else
#include <utime.h>
#endif

#include "../include/chatly_core.h"
#include "../src/attach.h"
#include "../src/crypto.h"
#include "../src/db.h"
struct cc_db *cc_core_test_db(cc_core *c);
#include "../src/fileio.h"
#include "../src/imgcodec.h"
#include "../src/json.h"
#include "../src/thread.h"
#include "../src/transfer.h"
#include "test.h"

struct cc_at *cc_core_test_at(cc_core *c);

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

/* ---------------------------------------------------------------- 假服务端 */

#define LOGN 600

static struct {
    cc_mutex mu;
    bool inited;
    int put_port, blob_port, api_port;
    char policy[600];
    int sign_status;      /* 签名接口：0 正常；其他回这个状态 + 业务码 sign_code */
    int sign_code;
    int sign_fail_at;     /* 第这么多次签名回 500（0 不） */
    int commit_fail;      /* 第这么多次以前（含）的附件提交回 500 */
    int commit_delay;     /* 附件提交的延迟（ms） */
    bool no_runtime;      /* /settings/general 不带 message_runtime（运行模式不知道） */
    bool relay_runtime;   /* /settings/general 给 relay_only */
    bool e2ee_runtime;    /* /settings/general 给 content_audit_mode e2ee */
    int sign_expired;     /* 前这么多次签名给会过期的地址（PUT 回 403） */
    bool sign_instant;    /* 签名不给 signature（秒传） */
    int sign_n;
    int init_n;
    int bad_part;         /* 第几片的签名地址回 400（0 不） */
    int sess_status;      /* 会话查询的 status */
    char etags[64][40];   /* 已提交的分片 */
    int part_signs[64];   /* 每片签名次数 */
    int completes, aborts, commits, posts;
    int msg_status;       /* 发消息：0 正常 */
    int dl_expired;       /* 前这么多次下载地址给会 403 的 */
    int dl_n;
    char last_post[4000];
    char log[LOGN][120];
    char logbody[LOGN][600];
    int nlog;
} S;

static void s_reset(void) {
    if (!S.inited) cc_mutex_init(&S.mu);
    cc_mutex m = S.mu;
    memset(&S, 0, sizeof S);
    S.mu = m;
    S.inited = true;
    snprintf(S.policy, sizeof S.policy,
             "{\"max_attachments_per_message\":10,\"max_total_size_mb\":1024,"
             "\"max_size_mb_by_part_type\":{\"image\":100,\"video\":100,\"audio\":100,\"file\":100}}");
}

static int s_count(const char *method, const char *prefix) {
    cc_mutex_lock(&S.mu);
    int n = 0;
    char key[160];
    snprintf(key, sizeof key, "%s %s", method, prefix);
    for (int i = 0; i < S.nlog; i++)
        if (!strncmp(S.log[i], key, strlen(key))) n++;
    cc_mutex_unlock(&S.mu);
    return n;
}

/* 最近一次匹配前缀的请求体 */
static void s_body(const char *method, const char *prefix, char *out, size_t cap) {
    out[0] = 0;
    cc_mutex_lock(&S.mu);
    char key[160];
    snprintf(key, sizeof key, "%s %s", method, prefix);
    for (int i = 0; i < S.nlog; i++)
        if (!strncmp(S.log[i], key, strlen(key))) snprintf(out, cap, "%s", S.logbody[i]);
    cc_mutex_unlock(&S.mu);
}

/* 匹配前缀、请求体含 needle 的请求个数；first 非 NULL 时给出第一个的下标（没有为 -1） */
static int s_count_body(const char *method, const char *prefix, const char *needle, int *first) {
    cc_mutex_lock(&S.mu);
    int n = 0;
    if (first) *first = -1;
    char key[160];
    snprintf(key, sizeof key, "%s %s", method, prefix);
    for (int i = 0; i < S.nlog; i++)
        if (!strncmp(S.log[i], key, strlen(key)) && strstr(S.logbody[i], needle)) {
            if (first && *first < 0) *first = i;
            n++;
        }
    cc_mutex_unlock(&S.mu);
    return n;
}

/* 第 i 个请求体（复制） */
static void s_body_at(int i, char *out, size_t cap) {
    out[0] = 0;
    cc_mutex_lock(&S.mu);
    if (i >= 0 && i < S.nlog) snprintf(out, cap, "%s", S.logbody[i]);
    cc_mutex_unlock(&S.mu);
}

static bool has(const char *s, const char *needle) { return s && needle && strstr(s, needle) != NULL; }

static int json_int(const char *body, const char *key) {
    cj_doc *d = cj_read(body, strlen(body), NULL);
    int v = (int)cj_get_sint(cj_obj_get(cj_doc_get_root(d), key));
    cj_doc_free(d);
    return v;
}

static void sig_json(char *out, size_t cap, const char *path) {
    snprintf(out, cap, "{\"url\":\"http://127.0.0.1:%d%s\",\"method\":\"PUT\",\"headers\":{\"x-amz-meta-t\":\"1\"},\"key\":\"k\"}",
             S.put_port, path);
}

/* 发消息：按请求体回一条本人消息（parts 原样带 key 等） */
static void on_post(const char *body, testsrv_reply *out) {
    S.posts++;
    snprintf(S.last_post, sizeof S.last_post, "%s", body ? body : "");
    if (S.msg_status) {
        out->status = S.msg_status;
        snprintf(out->body, sizeof out->body, "{\"code\":%d01,\"message\":\"no\"}", S.msg_status);
        return;
    }
    cj_doc *d = body ? cj_read(body, strlen(body), NULL) : NULL;
    const cj_val *b = cj_doc_get_root(d);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "message");
    cj_w_obj_begin(&w);
    char id[16];
    snprintf(id, sizeof id, "s%04d", S.posts);
    cj_w_key(&w, "id");
    cj_w_str(&w, id);
    cj_w_key(&w, "room_id");
    cj_w_str(&w, "r1");
    cj_w_key(&w, "sender_id");
    cj_w_str(&w, "u1");
    const cj_val *parts0 = cj_obj_get(b, "parts");
    const char *text = "";
    for (size_t k = 0; cj_is_arr(parts0) && k < cj_arr_size(parts0); k++) {
        const char *t = cj_get_str(cj_obj_get(cj_arr_get(parts0, k), "text"));
        if (t) text = t;
    }
    cj_w_key(&w, "content");
    cj_w_str(&w, text);
    cj_w_key(&w, "message_type");
    cj_w_str(&w, "file");
    cj_w_key(&w, "created_at");
    cj_w_str(&w, "2026-12-08T10:00:09Z");
    cj_w_key(&w, "status");
    cj_w_str(&w, "sent");
    cj_w_key(&w, "parts");
    cj_w_arr_begin(&w);
    const cj_val *parts = cj_obj_get(b, "parts");
    for (size_t k = 0; cj_is_arr(parts) && k < cj_arr_size(parts); k++) {
        const cj_val *p = cj_arr_get(parts, k);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "position");
        cj_w_int(&w, (int64_t)k);
        cj_w_key(&w, "part_type");
        cj_w_val(&w, cj_obj_get(p, "type"));
        if (cj_obj_get(p, "key")) {
            cj_w_key(&w, "attachment");
            cj_w_obj_begin(&w);
            cj_w_key(&w, "key");
            cj_w_val(&w, cj_obj_get(p, "key"));
            cj_w_key(&w, "name");
            cj_w_val(&w, cj_obj_get(p, "name"));
            cj_w_obj_end(&w);
        } else {
            cj_w_key(&w, "text");
            cj_w_val(&w, cj_obj_get(p, "text"));
        }
        cj_w_obj_end(&w);
    }
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    cj_w_obj_end(&w);
    char *j = cj_w_finish(&w, NULL);
    cj_doc_free(d);
    out->status = 200;
    snprintf(out->body, sizeof out->body, "%s", j ? j : "{}");
    free(j);
}

static void s_http(void *user, const char *method, const char *path, const char *head, const char *body, testsrv_reply *out) {
    (void)user;
    (void)head;
    cc_mutex_lock(&S.mu);
    if (S.nlog < LOGN) {
        snprintf(S.log[S.nlog], sizeof S.log[0], "%s %s", method, path);
        snprintf(S.logbody[S.nlog], sizeof S.logbody[0], "%s", body ? body : "");
        S.nlog++;
    }
    out->status = 404;
    char sig[400];
    if (!strcmp(method, "POST") && !strcmp(path, "/auth/login")) {
        bool bob = body && strstr(body, "bob");
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A-%s\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\",\"user\":{\"id\":\"%s\",\"username\":\"%s\"}}",
                 bob ? "u9" : "u1", bob ? "u9" : "u1", bob ? "bob" : "alice");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/auth/logout")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{}");
    } else if (!strcmp(method, "GET") && (!strcmp(path, "/auth/devices") || !strcmp(path, "/chats/archived"))) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[]");
    } else if (!strcmp(method, "GET") && !strcmp(path, "/chats")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "[{\"room_id\":\"r1\",\"name\":\"N-r1\",\"room_type\":\"private\",\"friend_user_id\":\"u2\","
                 "\"unread_count\":0,\"is_pinned\":false,\"notification_settings\":0,\"is_muted\":false,"
                 "\"marked_unread\":false}]");
    } else if (!strcmp(method, "GET") && !strcmp(path, "/settings/general")) {
        out->status = 200;
        if (S.no_runtime)
            snprintf(out->body, sizeof out->body, "{\"app_name\":\"Chatly\"}");
        else if (S.e2ee_runtime)
            snprintf(out->body, sizeof out->body,
                     "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\","
                     "\"content_audit_mode\":\"e2ee\"}}");
        else if (S.relay_runtime)
            snprintf(out->body, sizeof out->body,
                     "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"relay_only\","
                     "\"content_audit_mode\":\"plaintext\"}}");
        else
            snprintf(out->body, sizeof out->body,
                     "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\","
                     "\"content_audit_mode\":\"plaintext\"}}");
    } else if (!strcmp(method, "GET") && !strncmp(path, "/rooms/r1/messages?", 19)) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[]");
    } else if (!strcmp(method, "GET") && !strcmp(path, "/system/upload-policy")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "%s", S.policy);
    } else if (!strcmp(method, "POST") && !strcmp(path, "/rooms/r1/messages/attachments/signature")) {
        int n = ++S.sign_n;
        if (S.sign_status || n == S.sign_fail_at) {
            out->status = S.sign_status ? S.sign_status : 500;
            snprintf(out->body, sizeof out->body, "{\"code\":%d,\"message\":\"too big\"}",
                     S.sign_status ? S.sign_code : 50001);
        } else if (S.sign_instant) {
            out->status = 200;
            snprintf(out->body, sizeof out->body, "{\"key\":\"att/k%d\"}", n);
        } else {
            char p[64];
            snprintf(p, sizeof p, "/obj/%s%d", n <= S.sign_expired ? "expired" : "ok", n);
            sig_json(sig, sizeof sig, p);
            out->status = 200;
            snprintf(out->body, sizeof out->body, "{\"key\":\"att/k%d\",\"signature\":%s}", n, sig);
        }
    } else if (!strcmp(method, "POST") && !strcmp(path, "/rooms/r1/messages/attachments/commit")) {
        out->delay_ms = S.commit_delay;
        if (++S.commits <= S.commit_fail) {
            out->status = 500;
            snprintf(out->body, sizeof out->body, "{\"code\":50001,\"message\":\"busy\"}");
        } else {
            out->status = 200;
            snprintf(out->body, sizeof out->body, "{\"ok\":true}");
        }
    } else if (!strcmp(method, "POST") && !strcmp(path, "/rooms/r1/messages/attachments/multipart/initiate")) {
        S.init_n++;
        memset(S.etags, 0, sizeof S.etags);
        uint64_t size = (uint64_t)json_int(body ? body : "{}", "file_size");
        uint64_t ps = 1u << 20;
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"key\":\"att/m%d\",\"session_id\":\"s%d\",\"part_size\":%llu,\"total_parts\":%llu}", S.init_n, S.init_n,
                 (unsigned long long)ps, (unsigned long long)((size + ps - 1) / ps));
    } else if (!strncmp(path, "/uploads/multipart/sessions/", 28)) {
        const char *rest = strchr(path + 28, '/');
        if (!strcmp(method, "GET") && !rest) {
            cj_writer w;
            cj_w_init(&w);
            cj_w_obj_begin(&w);
            for (int i = 0; i < 64; i++)
                if (S.etags[i][0]) {
                    char k[8];
                    snprintf(k, sizeof k, "%d", i + 1);
                    cj_w_key(&w, k);
                    cj_w_str(&w, S.etags[i]);
                }
            cj_w_obj_end(&w);
            char *up = cj_w_finish(&w, NULL);
            out->status = 200;
            snprintf(out->body, sizeof out->body,
                     "{\"session\":{\"status\":%d,\"part_size\":1048576,\"total_parts\":3,\"uploaded_parts\":%s}}",
                     S.sess_status, up ? up : "{}");
            free(up);
        } else if (rest && !strcmp(rest, "/parts/signature")) {
            int part = json_int(body ? body : "{}", "part_number");
            if (part >= 1 && part <= 64) S.part_signs[part - 1]++;
            /* 坏片等前两片提交完再给（让续传有确定的已传部分） */
            for (int w = 0; part == S.bad_part && w < 300 && !(S.etags[0][0] && S.etags[1][0]); w++) {
                cc_mutex_unlock(&S.mu);
                cc_sleep_ms(10);
                cc_mutex_lock(&S.mu);
            }
            char p[64];
            snprintf(p, sizeof p, "/part/%s%d", part == S.bad_part ? "bad" : "ok", part);
            sig_json(sig, sizeof sig, p);
            out->status = 200;
            snprintf(out->body, sizeof out->body, "{\"signature\":%s}", sig);
        } else if (rest && !strcmp(rest, "/parts/commit")) {
            cj_doc *d = body ? cj_read(body, strlen(body), NULL) : NULL;
            int part = (int)cj_get_sint(cj_obj_get(cj_doc_get_root(d), "part_number"));
            const char *et = cj_get_str(cj_obj_get(cj_doc_get_root(d), "etag"));
            if (part >= 1 && part <= 64 && et) snprintf(S.etags[part - 1], sizeof S.etags[0], "%s", et);
            cj_doc_free(d);
            out->status = 200;
            snprintf(out->body, sizeof out->body, "{}");
        } else if (rest && !strcmp(rest, "/complete")) {
            S.completes++;
            S.sess_status = 1;
            out->status = 200;
            snprintf(out->body, sizeof out->body, "{\"key\":\"x\"}");
        } else if (rest && !strcmp(rest, "/abort")) {
            S.aborts++;
            S.sess_status = 2;
            out->status = 200;
            snprintf(out->body, sizeof out->body, "{}");
        }
    } else if (!strcmp(method, "POST") && !strcmp(path, "/rooms/r1/messages")) {
        on_post(body, out);
    } else if (!strcmp(method, "GET") && !strncmp(path, "/rooms/r1/messages/attachments/download?", 40)) {
        int n = ++S.dl_n;
        out->status = 200;
        if (n <= S.dl_expired)
            snprintf(out->body, sizeof out->body, "{\"download_url\":\"http://127.0.0.1:%d/gone%d\"}", S.api_port, n);
        else snprintf(out->body, sizeof out->body, "{\"download_url\":\"http://127.0.0.1:%d/blob%d?sig=1\"}", S.blob_port, n);
    } else if (!strcmp(method, "GET") && !strncmp(path, "/gone", 5)) {
        out->status = 403; /* 地址过期（对象存储） */
    }
    cc_mutex_unlock(&S.mu);
}

/* ---------------------------------------------------------------- 事件 */

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char message[160];
    char payload[1600];
} rec;

typedef struct {
    rec ev[3000];
    int n;
} elog;

static void pump(cc_core *c, elog *L) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && L->n < 3000; i++) {
        rec *r = &L->ev[L->n++];
        r->kind = e[i].kind;
        r->req = e[i].req;
        r->code = e[i].code;
        snprintf(r->message, sizeof r->message, "%s", e[i].message ? e[i].message : "");
        snprintf(r->payload, sizeof r->payload, "%s", e[i].payload_json ? e[i].payload_json : "");
    }
}

static int efind(const elog *L, uint32_t kind, cc_req req, const char *needle, int from) {
    for (int i = from; i < L->n; i++)
        if (L->ev[i].kind == kind && (!req || L->ev[i].req == req) && (!needle || strstr(L->ev[i].payload, needle))) return i;
    return -1;
}

static int ecount(const elog *L, uint32_t kind, cc_req req) {
    int n = 0;
    for (int i = 0; i < L->n; i++) n += L->ev[i].kind == kind && (!req || L->ev[i].req == req);
    return n;
}

static int efinal(const elog *L, cc_req req) {
    for (int i = 0; i < L->n; i++)
        if (L->ev[i].req == req && (L->ev[i].kind == CC_EV_DONE || L->ev[i].kind == CC_EV_FAILED)) return i;
    return -1;
}

#define WAIT(c, L, expr, ms)                                                   \
    do {                                                                       \
        uint64_t _end = cc_now_ms() + (uint64_t)(ms);                          \
        for (;;) {                                                             \
            pump(c, L);                                                        \
            if ((expr) || cc_now_ms() >= _end) break;                          \
            cc_sleep_ms(5);                                                    \
        }                                                                      \
    } while (0)

static void idle(cc_core *c, elog *L, int ms) { WAIT(c, L, false, ms); }

/* ---------------------------------------------------------------- 夹具 */

static char g_dir[1024];

/* 绝对路径（偏好 download_dir 只收绝对路径） */
static void fresh(void) {
    char rel[1024];
    snprintf(rel, sizeof rel, "%s" SEP ".." SEP "attach-test", t_fixtures_dir);
    cc_path_remove_tree(rel);
    CHECK_INT(cc_path_mkdirs(rel), 0);
#ifdef _WIN32
    if (!_fullpath(g_dir, rel, sizeof g_dir)) snprintf(g_dir, sizeof g_dir, "%s", rel);
#else
    if (!realpath(rel, g_dir)) snprintf(g_dir, sizeof g_dir, "%s", rel);
#endif
}

static void path_of(char *out, size_t cap, const char *name) { snprintf(out, cap, "%s" SEP "%s", g_dir, name); }

static void write_file(const char *name, size_t n, uint32_t seed, char *path, size_t cap) {
    path_of(path, cap, name);
    uint8_t *b = malloc(n ? n : 1);
    uint32_t x = seed * 2654435761u + 1;
    for (size_t i = 0; i < n; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        b[i] = (uint8_t)x;
    }
    CHECK_INT(cc_file_write_atomic(path, b, n), 0);
    free(b);
}

typedef struct {
    testsrv *http, *put, *blob;
    cc_core *c;
    char base[64];
} env;

static uint8_t *g_blob;

static bool env_up(env *E) {
    memset(E, 0, sizeof *E);
    testsrv_handler = s_http;
    testsrv_handler_user = NULL;
    int hp = 0, pp = 0, bp = 0;
    E->http = testsrv_start(SRV_HTTP_FN, &hp);
    E->put = testsrv_start(SRV_PUT, &pp);
    E->blob = testsrv_start(SRV_BLOB, &bp);
    cc_mutex_lock(&S.mu);
    S.api_port = hp;
    S.put_port = pp;
    S.blob_port = bp;
    cc_mutex_unlock(&S.mu);
    snprintf(E->base, sizeof E->base, "http://127.0.0.1:%d", hp);
    char data[1100];
    path_of(data, sizeof data, "data");
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = E->base;
    cfg.data_dir = data;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    E->c = E->http && E->put && E->blob ? cc_core_create(&cfg) : NULL;
    CHECK(E->c != NULL);
    if (E->c) { /* 下载目录：测试目录下的 dl */
        cc_app_prefs p;
        cc_prefs_get(E->c, &p);
        path_of(p.download_dir, sizeof p.download_dir, "dl");
        CHECK_INT(cc_prefs_set(E->c, &p), 0);
    }
    return E->c != NULL;
}

static void env_down(env *E) {
    cc_core_destroy(E->c);
    if (E->http) testsrv_stop(E->http, NULL);
    if (E->put) testsrv_stop(E->put, NULL);
    if (E->blob) testsrv_stop(E->blob, NULL);
    cc_at_test_threshold(0);
    testsrv_blob_reset();
    free(g_blob);
    g_blob = NULL;
}

/* 改对象存储 / 下载服务端的参数：先停（等它的线程结束），改完再起（端口会变） */
static void put_restart(env *E, int slow_ms) {
    if (E->put) testsrv_stop(E->put, NULL);
    testsrv_put_slow_ms = slow_ms;
    int p = 0;
    E->put = testsrv_start(SRV_PUT, &p);
    CHECK(E->put != NULL);
    cc_mutex_lock(&S.mu);
    S.put_port = p;
    cc_mutex_unlock(&S.mu);
}

static void blob_stop(env *E) {
    if (E->blob) testsrv_stop(E->blob, NULL);
    E->blob = NULL;
}

static void blob_start(env *E) {
    int p = 0;
    E->blob = testsrv_start(SRV_BLOB, &p);
    CHECK(E->blob != NULL);
    cc_mutex_lock(&S.mu);
    S.blob_port = p;
    cc_mutex_unlock(&S.mu);
}

static bool login_as(env *E, elog *L, const char *account) {
    int from = L->n;
    cc_req r = cc_auth_login(E->c, account, "pw");
    WAIT(E->c, L, efinal(L, r) >= 0, 5000);
    int i = efinal(L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    if (i < 0 || L->ev[i].kind != CC_EV_DONE) return false;
    WAIT(E->c, L, efind(L, CC_EV_CHATS_SYNCED, 0, NULL, from) >= 0, 5000);
    return true;
}

static bool login(env *E, elog *L) { return login_as(E, L, "alice"); }

static bool open_room(env *E, elog *L) {
    cc_req r = cc_timeline_open(E->c, "r1");
    WAIT(E->c, L, efinal(L, r) >= 0, 5000);
    int i = efinal(L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    return i >= 0 && L->ev[i].kind == CC_EV_DONE;
}

static int finish(env *E, elog *L, cc_req r, int ms) {
    WAIT(E->c, L, efinal(L, r) >= 0, ms);
    return efinal(L, r);
}

/* 时间线里 local_id 那一行：delivery、首个附件 key 与 local_path */
typedef struct {
    bool found;
    int delivery;
    char id[64], key[64], local_path[1100], name[128];
    size_t nparts;
} tlrow;

static tlrow tl_row(cc_core *c, const char *lid) {
    tlrow t;
    memset(&t, 0, sizeof t);
    t.delivery = -1;
    const cc_timeline_view *v = cc_timeline_acquire(c, "r1");
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_timeline_item *it = &v->items[i];
        if (!it->local_id || strcmp(it->local_id, lid) != 0) continue;
        t.found = true;
        t.delivery = it->delivery;
        snprintf(t.id, sizeof t.id, "%s", it->msg.id ? it->msg.id : "");
        t.nparts = it->msg.part_count;
        for (size_t k = 0; k < it->msg.part_count; k++) {
            const cc_attachment *a = it->msg.parts[k].attachment;
            if (!a) continue;
            snprintf(t.key, sizeof t.key, "%s", a->key ? a->key : "");
            snprintf(t.local_path, sizeof t.local_path, "%s", a->local_path ? a->local_path : "");
            snprintf(t.name, sizeof t.name, "%s", a->name ? a->name : "");
            break;
        }
    }
    cc_timeline_release(v);
    return t;
}

typedef struct {
    int delivery;
    bool pend;
    char pend_content[128];
} rowinfo;

static rowinfo row_of(cc_core *c) {
    rowinfo ri;
    memset(&ri, 0, sizeof ri);
    ri.delivery = -1;
    const cc_chat_list_view *v = cc_chat_list_acquire(c);
    for (size_t i = 0; v && i < v->count; i++) {
        const cc_chat_row *r = &v->rows[i];
        if (!r->chat.room_id || strcmp(r->chat.room_id, "r1") != 0) continue;
        ri.delivery = r->last_delivery;
        if (r->pending) {
            ri.pend = true;
            snprintf(ri.pend_content, sizeof ri.pend_content, "%s", r->pending->content ? r->pending->content : "");
        }
    }
    cc_chat_list_release(v);
    return ri;
}

static cc_req send_paths(env *E, const char *text, const char *const *paths, size_t n, bool original, char *lid) {
    cc_send_files_in in;
    memset(&in, 0, sizeof in);
    in.text = text;
    in.paths = paths;
    in.count = n;
    in.original = original;
    return cc_send_files(E->c, "r1", &in, lid, CC_SEND_LOCAL_ID_LEN);
}

static void upload_stats(env *E, cc_at_stats *st) { cc_at_test_stats(cc_core_test_at(E->c), st); }

/* ---------------------------------------------------------------- 纯函数 */

void test_attach_pure(void) {
    CHECK_STR(cc_at_mime_of("a.JPG"), "image/jpeg");
    CHECK_STR(cc_at_mime_of("x.tar.gz"), "application/gzip");
    CHECK_STR(cc_at_mime_of("v.MOV"), "video/quicktime");
    CHECK_STR(cc_at_mime_of("s.m4a"), "audio/mp4");
    CHECK_STR(cc_at_mime_of("r.pdf"), "application/pdf");
    CHECK(cc_at_mime_of("noext") == NULL);
    CHECK(cc_at_mime_of("a.unknownext") == NULL);
    CHECK(cc_at_mime_of("v.opus") == NULL); /* 不在服务端白名单里的不给 mime（服务端不带 content_type 时不校验） */
    CHECK(cc_at_mime_of("d.rtf") == NULL);
    CHECK(cc_at_mime_of("dir.d/file") == NULL);
    CHECK(cc_at_mime_of(".") == NULL);
    CHECK_STR(cc_at_kind_of("image/png"), "image");
    CHECK_STR(cc_at_kind_of("video/mp4"), "video");
    CHECK_STR(cc_at_kind_of("audio/ogg"), "audio");
    CHECK_STR(cc_at_kind_of("application/pdf"), "file");
    CHECK_STR(cc_at_kind_of(NULL), "file");
    char o[256];
    cc_at_safe_name("/a/b/c.txt", "file", o, sizeof o);
    CHECK_STR(o, "c.txt");
    cc_at_safe_name("C:\\x\\y<>:\"|?*.doc", "file", o, sizeof o);
    CHECK_STR(o, "y_______.doc");
    cc_at_safe_name("  name. . ", "file", o, sizeof o);
    CHECK_STR(o, "name");
    cc_at_safe_name("..", "file", o, sizeof o);
    CHECK_STR(o, "file");
    cc_at_safe_name("", "dl", o, sizeof o);
    CHECK_STR(o, "dl");
    cc_at_safe_name("a\x01" "b.txt", "file", o, sizeof o);
    CHECK_STR(o, "a_b.txt");
    cc_at_safe_name("con.txt", "file", o, sizeof o);
    CHECK_STR(o, "_con.txt");
    cc_at_safe_name("COM3", "file", o, sizeof o);
    CHECK_STR(o, "_COM3");
    cc_at_safe_name("console.txt", "file", o, sizeof o);
    CHECK_STR(o, "console.txt");
    char longname[400];
    memset(longname, 'a', 300);
    memcpy(longname + 300, ".pdf", 5);
    cc_at_safe_name(longname, "file", o, sizeof o);
    CHECK_INT(strlen(o), 200);
    CHECK(has(o, ".pdf") && strlen(strstr(o, ".pdf")) == 4);
    /* 截断不切开多字节字符 */
    char cjk[700] = "";
    for (int i = 0; i < 100; i++) strcat(cjk, "\xE4\xB8\xAD");
    strcat(cjk, ".txt");
    cc_at_safe_name(cjk, "file", o, sizeof o);
    CHECK(strlen(o) <= 200);
    CHECK(has(o, ".txt"));
    CHECK((strlen(o) - 4) % 3 == 0);
    cc_at_numbered("a.txt", 0, o, sizeof o);
    CHECK_STR(o, "a.txt");
    cc_at_numbered("a.txt", 2, o, sizeof o);
    CHECK_STR(o, "a (2).txt");
    cc_at_numbered("noext", 1, o, sizeof o);
    CHECK_STR(o, "noext (1)");
    cc_at_numbered(".bashrc", 1, o, sizeof o);
    CHECK_STR(o, ".bashrc (1)");
}

/* ---------------------------------------------------------------- 图片压缩 */

static bool make_image(const char *name, int w, int h, bool alpha, bool png, int quality, char *path, size_t cap) {
    path_of(path, cap, name);
    cc_imgc_px px;
    memset(&px, 0, sizeof px);
    px.w = w;
    px.h = h;
    px.rgba = malloc((size_t)w * (size_t)h * 4);
    if (!px.rgba) return false;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *p = px.rgba + ((size_t)y * (size_t)w + (size_t)x) * 4;
            p[0] = (uint8_t)(x * 255 / w);
            p[1] = (uint8_t)(y * 255 / h);
            p[2] = (uint8_t)((x ^ y) & 0xFF);
            p[3] = alpha && x < w / 2 ? 128 : 255;
        }
    int rc = cc_imgc_encode(&px, png, quality, path);
    free(px.rgba);
    return rc == CC_IMGC_OK;
}

void test_attach_imgcodec(void) {
    fresh();
    if (!strcmp(cc_imgc_backend(), "无")) {
        fprintf(stderr, "  （本平台没有系统图片编解码：跳过）\n");
        return;
    }
    char big[1100], alpha[1100], small[1100], dst[1100];
    CHECK(make_image("big.jpg", 3200, 2000, false, false, 95, big, sizeof big));
    CHECK(make_image("alpha.png", 2400, 1200, true, true, 0, alpha, sizeof alpha));
    CHECK(make_image("small.jpg", 300, 200, false, false, 60, small, sizeof small));
    cc_imgc_info inf;
    CHECK_INT(cc_imgc_probe(big, &inf), CC_IMGC_OK);
    CHECK_INT(inf.width, 3200);
    CHECK_INT(inf.height, 2000);
    CHECK_INT(inf.frames, 1);
    CHECK_STR(inf.type, "jpeg");
    /* 头像裁剪：3200×2000 取中心偏右的方块缩到 256，输出 JPEG 且尺寸正确；参数不合法返回 5 */
    path_of(dst, sizeof dst, "crop1.jpg");
    CHECK_INT(cc_image_crop_square(big, 0.7, 0.5, 0.5, 256, dst), 0);
    CHECK_INT(cc_imgc_probe(dst, &inf), CC_IMGC_OK);
    CHECK_INT(inf.width, 256);
    CHECK_INT(inf.height, 256);
    CHECK_STR(inf.type, "jpeg");
    CHECK_INT(cc_image_crop_square(big, 0.99, 0.01, 1.0, 0, dst), 0);   /* 整边、贴角：平移回图内 */
    CHECK_INT(cc_imgc_probe(dst, &inf), CC_IMGC_OK);
    CHECK_INT(inf.width, 1024);
    path_of(dst, sizeof dst, "crop2.png");
    CHECK_INT(cc_image_crop_square(alpha, 0.5, 0.5, 1.0, 100, dst), 0);
    CHECK_INT(cc_imgc_probe(dst, &inf), CC_IMGC_OK);
    CHECK_STR(inf.type, "png");
    path_of(dst, sizeof dst, "crop3.jpg");
    CHECK_INT(cc_image_crop_square(alpha, 0.5, 0.5, 1.0, 100, dst), 0);   /* 有透明、写 JPEG：铺白底 */
    CHECK_INT(cc_imgc_probe(dst, &inf), CC_IMGC_OK);
    CHECK_STR(inf.type, "jpeg");
    CHECK_INT(cc_image_crop_square(big, 0.5, 0.5, 0.0, 100, dst), 5);
    CHECK_INT(cc_image_crop_square("nope.jpg", 0.5, 0.5, 1.0, 100, dst), CC_IMGC_IO);
    /* NaN 与越界：返回 5，不动 dst */
    path_of(dst, sizeof dst, "crop_bad.jpg");
    CHECK_INT(cc_image_crop_square(big, NAN, 0.5, 0.5, 100, dst), 5);
    CHECK_INT(cc_image_crop_square(big, 0.5, NAN, 0.5, 100, dst), 5);
    CHECK_INT(cc_image_crop_square(big, 0.5, 0.5, NAN, 100, dst), 5);
    CHECK_INT(cc_image_crop_square(big, 1.5, 0.5, 0.5, 100, dst), 5);
    CHECK(!cc_path_exists(dst));
    /* 超大图：15000×15000 的 1 位 BMP（2.25 亿像素 > CC_IMGC_MAX_PIXELS；像素区用跳写留成空洞），不解码、不写文件 */
    {
        char hp[1100];
        path_of(hp, sizeof hp, "huge.bmp");
        const uint32_t w = 15000, stride = ((w + 31) / 32) * 4, data = stride * w, off = 14 + 40 + 8;
        uint8_t hdr[62];
        memset(hdr, 0, sizeof hdr);
        hdr[0] = 'B', hdr[1] = 'M';
        uint32_t total = off + data, ihs = 40;
        memcpy(hdr + 2, &total, 4);   /* 测试只在小端平台跑 */
        memcpy(hdr + 10, &off, 4);
        memcpy(hdr + 14, &ihs, 4);
        memcpy(hdr + 18, &w, 4);
        memcpy(hdr + 22, &w, 4);
        hdr[26] = 1;                  /* 平面数 */
        hdr[28] = 1;                  /* 1 位 */
        memcpy(hdr + 34, &data, 4);
        hdr[58] = hdr[59] = hdr[60] = 0xFF; /* 调色板第 2 项：白 */
        FILE *hf = fopen(hp, "wb");
        CHECK(hf != NULL);
        if (hf) {
            fwrite(hdr, 1, sizeof hdr, hf);
            fseek(hf, (long)total - 1, SEEK_SET);
            fputc(0, hf);
            fclose(hf);
        }
        cc_imgc_info hi;
        memset(&hi, 0, sizeof hi);
        if (cc_imgc_probe(hp, &hi) == CC_IMGC_OK) {
            CHECK_INT(hi.width, 15000);
            CHECK_INT(cc_image_crop_square(hp, 0.5, 0.5, 1.0, 100, dst), CC_IMGC_UNSUPPORTED);
            CHECK(!cc_path_exists(dst));
        } else {
            fprintf(stderr, "  （本平台 probe 读不了 BMP：跳过超大图用例）\n");
        }
        cc_path_remove(hp);
    }
    /* 编码失败（目标目录不存在）：返回错误，不留文件 */
    path_of(dst, sizeof dst, "no-such-dir" SEP "x.jpg");
    CHECK(cc_image_crop_square(big, 0.5, 0.5, 0.5, 64, dst) != 0);
    CHECK(!cc_path_exists(dst));
    path_of(dst, sizeof dst, "out1");
    cc_imgc_result r;
    CHECK_INT(cc_imgc_compress_file(big, dst, CC_IMGC_MAX_EDGE, CC_IMGC_JPEG_QUALITY, &r), CC_IMGC_OK);
    CHECK(r.compressed);
    CHECK(!r.png);
    CHECK_INT(r.width, 1600);
    CHECK_INT(r.height, 1000);
    CHECK_INT(cc_imgc_probe(dst, &inf), CC_IMGC_OK);
    CHECK_INT(inf.width, 1600);
    CHECK_STR(inf.type, "jpeg");
    /* 有透明：PNG，长边 1600 */
    path_of(dst, sizeof dst, "out2");
    CHECK_INT(cc_imgc_compress_file(alpha, dst, CC_IMGC_MAX_EDGE, CC_IMGC_JPEG_QUALITY, &r), CC_IMGC_OK);
    CHECK(r.compressed);
    CHECK(r.png);
    CHECK_INT(r.width, 1600);
    CHECK_INT(r.height, 800);
    CHECK_INT(cc_imgc_probe(dst, &inf), CC_IMGC_OK);
    CHECK_STR(inf.type, "png");
    /* 小图、低质量原图：不缩放、新文件不比原图小 → 保留原图（不写目标） */
    path_of(dst, sizeof dst, "out3");
    CHECK_INT(cc_imgc_compress_file(small, dst, CC_IMGC_MAX_EDGE, CC_IMGC_JPEG_QUALITY, &r), CC_IMGC_OK);
    CHECK(!r.compressed);
    CHECK_INT(r.width, 300);
    CHECK_INT(r.height, 200);
    CHECK(!cc_path_exists(dst));
    /* 不是图片 */
    char junk[1100];
    write_file("junk.jpg", 1000, 3, junk, sizeof junk);
    CHECK(cc_imgc_probe(junk, &inf) != CC_IMGC_OK);
    path_of(dst, sizeof dst, "out4");
    CHECK_INT(cc_imgc_compress_file(junk, dst, CC_IMGC_MAX_EDGE, CC_IMGC_JPEG_QUALITY, &r), CC_IMGC_OK);
    CHECK(!r.compressed);
    CHECK(!cc_path_exists(dst));
    /* 纯函数 */
    int fw, fh;
    cc_imgc_fit(4000, 3000, 1600, &fw, &fh);
    CHECK_INT(fw, 1600);
    CHECK_INT(fh, 1200);
    cc_imgc_fit(100, 50, 1600, &fw, &fh);
    CHECK_INT(fw, 100);
    CHECK_INT(fh, 50);
    cc_imgc_fit(10000, 1, 1600, &fw, &fh);
    CHECK_INT(fw, 1600);
    CHECK_INT(fh, 1);
}

/* ---------------------------------------------------------------- 上传 */

/* 直传：待发行带本机路径与进度 → 签名（字段对服务端合同）→ PUT → 提交 → 发消息（附件 key）→ 服务端行 */
void test_attach_upload_direct(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    testsrv_put_slow_ms = 15; /* 让进度分几次报、来得及看到上传中的待发行 */
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L) || !open_room(&E, &L)) {
        env_down(&E);
        return;
    }
    char p1[1100];
    write_file("report.pdf", 4 * 1024 * 1024, 1, p1, sizeof p1);
    const char *paths[1] = { p1 };
    char lid[CC_SEND_LOCAL_ID_LEN];
    cc_req r = send_paths(&E, "  hola  ", paths, 1, false, lid);
    CHECK(r != 0);
    CHECK(has(lid, "local-"));
    WAIT(E.c, &L, tl_row(E.c, lid).found, 3000);
    tlrow t = tl_row(E.c, lid);
    CHECK(t.found);
    CHECK_INT(t.delivery, CC_DELIVERY_SENDING);
    CHECK_STR(t.local_path, p1);
    CHECK_STR(t.key, "");
    CHECK_STR(t.name, "report.pdf");
    CHECK_INT(t.nparts, 2);
    WAIT(E.c, &L, row_of(E.c).pend, 3000);
    rowinfo ri = row_of(E.c);
    CHECK_STR(ri.pend_content, "hola [文件]");
    CHECK(efind(&L, CC_EV_SEND_STATE, 0, "\"upload\":true", 0) >= 0);
    int i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"state\":\"sent\""));
    /* 进度：有中间值，单调，最后到 total */
    int np = ecount(&L, CC_EV_UPLOAD_PROGRESS, r);
    CHECK(np >= 1); /* 中间进度的个数取决于系统发送缓冲，不断言 */
    int last = efind(&L, CC_EV_UPLOAD_PROGRESS, r, "\"done\":4194304,\"total\":4194304", 0);
    CHECK(last >= 0);
    char b[700];
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK(has(b, "\"part_type\":\"file\""));
    CHECK(has(b, "\"purpose\":\"attachment\""));
    CHECK(has(b, "\"filename\":\"report.pdf\""));
    CHECK(has(b, "\"content_type\":\"application/pdf\""));
    CHECK(has(b, "\"file_size\":4194304"));
    CHECK(has(b, "\"hash_alg\":2"));
    char sha[65];
    uint64_t sz = 0;
    CHECK_INT(cc_xfer_file_sha256(p1, sha, &sz), 0);
    CHECK(has(b, sha));
    s_body("POST", "/rooms/r1/messages/attachments/commit", b, sizeof b);
    CHECK(has(b, "\"key\":\"att/k1\""));
    CHECK(has(b, sha));
    CHECK(has(b, "\"file_size\":4194304"));
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "\"key\":\"att/k1\""));
    CHECK(has(S.last_post, "\"type\":\"file\""));
    CHECK(has(S.last_post, "\"mime\":\"application/pdf\""));
    CHECK(has(S.last_post, "{\"type\":\"text\",\"text\":\"hola\"}"));
    CHECK(has(S.last_post, "\"idempotency_key\""));
    cc_mutex_unlock(&S.mu);
    WAIT(E.c, &L, tl_row(E.c, lid).delivery == CC_DELIVERY_SENT, 3000);
    t = tl_row(E.c, lid);
    CHECK_STR(t.id, "s0001");
    CHECK_STR(t.key, "att/k1");
    CHECK_STR(t.local_path, "");
    cc_at_stats st;
    upload_stats(&E, &st);
    CHECK_INT(st.uploads + st.failed_uploads, 0);
    CHECK(st.threads >= 1 && st.threads <= CC_AT_THREADS);
    env_down(&E);
}

/* 签名过期（PUT 403）重签一次；第二次还过期 → 失败；秒传（没有 signature）不 PUT；参数校验 */
void test_attach_upload_resign(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    char p1[1100], p2[1100];
    write_file("a.bin", 4000, 2, p1, sizeof p1);
    write_file("b.txt", 3000, 3, p2, sizeof p2);
    cc_mutex_lock(&S.mu);
    S.sign_expired = 1;
    cc_mutex_unlock(&S.mu);
    const char *paths[2] = { p1, p2 };
    char lid[CC_SEND_LOCAL_ID_LEN];
    cc_req r = send_paths(&E, NULL, paths, 2, false, lid);
    int i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/signature"), 3);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/commit"), 2);
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "\"key\":\"att/k2\""));
    CHECK(has(S.last_post, "\"key\":\"att/k3\""));
    CHECK(has(S.last_post, "\"name\":\"b.txt\""));
    CHECK(!has(S.last_post, "\"name\":\"a.bin\",\"mime\"")); /* 不认识的扩展名不带 mime */
    S.sign_expired = 10;
    S.sign_n = 0;
    cc_mutex_unlock(&S.mu);
    /* 两次都过期：失败，stage put */
    const char *one[1] = { p1 };
    r = send_paths(&E, NULL, one, 1, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) {
        CHECK(has(L.ev[i].payload, "\"stage\":\"put\""));
        CHECK_INT(L.ev[i].code, CC_ERR_EXPIRED);
    }
    CHECK(efind(&L, CC_EV_SEND_STATE, 0, "\"state\":\"failed\"", 0) >= 0);
    WAIT(E.c, &L, row_of(E.c).delivery == CC_DELIVERY_FAILED, 3000);
    CHECK_INT(row_of(E.c).delivery, CC_DELIVERY_FAILED);
    /* 秒传 */
    cc_mutex_lock(&S.mu);
    S.sign_expired = 0;
    S.sign_instant = true;
    cc_mutex_unlock(&S.mu);
    testsrv_stats ps;
    int puts_before = testsrv_requests(E.put);
    r = send_paths(&E, "x", one, 1, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(testsrv_requests(E.put), puts_before);
    (void)ps;
    /* 参数 */
    char dir[1100];
    path_of(dir, sizeof dir, "adir");
    cc_path_mkdirs(dir);
    const char *bad1[1] = { dir };
    CHECK(send_paths(&E, NULL, bad1, 1, false, lid) == 0);
    char missing[1100];
    path_of(missing, sizeof missing, "missing.txt");
    const char *bad2[1] = { missing };
    CHECK(send_paths(&E, NULL, bad2, 1, false, lid) == 0);
    CHECK(send_paths(&E, NULL, one, 0, false, lid) == 0);
    const char *many[CC_ATTACH_MAX + 1];
    for (int k = 0; k <= CC_ATTACH_MAX; k++) many[k] = p1;
    CHECK(send_paths(&E, NULL, many, CC_ATTACH_MAX + 1, false, lid) == 0);
    cc_send_files_in in;
    memset(&in, 0, sizeof in);
    in.paths = one;
    in.count = 1;
    CHECK(cc_send_files(E.c, "bad room", &in, lid, sizeof lid) == 0);
    env_down(&E);
}

/* 失败：服务端错误码（签名 400/42201）带 server_message 与 stage；发消息失败交给发送管线（可重发）；策略预检 */
void test_attach_upload_fail_policy(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L) || !open_room(&E, &L)) {
        env_down(&E);
        return;
    }
    char p1[1100], p2[1100], p3[1100];
    write_file("a.pdf", 5000, 4, p1, sizeof p1);
    write_file("b.pdf", 5000, 5, p2, sizeof p2);
    write_file("c.mp3", 3 * 1024 * 1024 + 10, 6, p3, sizeof p3);
    cc_mutex_lock(&S.mu);
    S.sign_status = 400;
    S.sign_code = 42201;
    cc_mutex_unlock(&S.mu);
    const char *one[1] = { p1 };
    char lid[CC_SEND_LOCAL_ID_LEN];
    cc_req r = send_paths(&E, NULL, one, 1, false, lid);
    int i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) {
        CHECK_INT(L.ev[i].code, 42201);
        CHECK(has(L.ev[i].payload, "\"stage\":\"sign\""));
        CHECK(has(L.ev[i].payload, "\"server_message\":\"too big\""));
        CHECK(has(L.ev[i].payload, "\"status\":400"));
    }
    WAIT(E.c, &L, tl_row(E.c, lid).delivery == CC_DELIVERY_FAILED, 3000);
    CHECK_INT(tl_row(E.c, lid).delivery, CC_DELIVERY_FAILED);
    cc_at_stats st;
    upload_stats(&E, &st);
    CHECK_INT(st.failed_uploads, 1);
    /* 重发：同一 local_id，这次成功 */
    cc_mutex_lock(&S.mu);
    S.sign_status = 0;
    cc_mutex_unlock(&S.mu);
    cc_req rr = cc_send_retry(E.c, "r1", lid);
    CHECK(rr != 0);
    i = finish(&E, &L, rr, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    WAIT(E.c, &L, tl_row(E.c, lid).delivery == CC_DELIVERY_SENT, 3000);
    CHECK_INT(tl_row(E.c, lid).delivery, CC_DELIVERY_SENT);
    /* 两个文件：第一个已提交、第二个签名失败 → 重发只签第二个，已提交的不再提交 */
    cc_mutex_lock(&S.mu);
    S.sign_fail_at = S.sign_n + 2;
    int sg0 = S.sign_n, cm0 = S.commits;
    cc_mutex_unlock(&S.mu);
    const char *pair[2] = { p1, p2 };
    char lid2[CC_SEND_LOCAL_ID_LEN];
    r = send_paths(&E, NULL, pair, 2, false, lid2);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    WAIT(E.c, &L, tl_row(E.c, lid2).delivery == CC_DELIVERY_FAILED, 3000);
    cc_mutex_lock(&S.mu);
    CHECK_INT(S.sign_n - sg0, 2);
    CHECK_INT(S.commits - cm0, 1);
    sg0 = S.sign_n;
    cm0 = S.commits;
    cc_mutex_unlock(&S.mu);
    rr = cc_send_retry(E.c, "r1", lid2);
    i = finish(&E, &L, rr, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    cc_mutex_lock(&S.mu);
    CHECK_INT(S.sign_n - sg0, 1);
    CHECK_INT(S.commits - cm0, 1);
    /* 上传完成、提交失败 → 重发只重新提交，不再签名与上传 */
    S.commit_fail = S.commits + 1;
    sg0 = S.sign_n;
    cm0 = S.commits;
    cc_mutex_unlock(&S.mu);
    r = send_paths(&E, NULL, one, 1, false, lid2);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"stage\":\"commit\""));
    WAIT(E.c, &L, tl_row(E.c, lid2).delivery == CC_DELIVERY_FAILED, 3000);
    rr = cc_send_retry(E.c, "r1", lid2);
    i = finish(&E, &L, rr, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    cc_mutex_lock(&S.mu);
    CHECK_INT(S.sign_n - sg0, 1);
    CHECK_INT(S.commits - cm0, 2);
    cc_mutex_unlock(&S.mu);
    /* 策略预检：数量 */
    cc_mutex_lock(&S.mu);
    snprintf(S.policy, sizeof S.policy,
             "{\"max_attachments_per_message\":1,\"max_total_size_mb\":1024,\"max_size_mb_by_part_type\":{\"audio\":2}}");
    cc_mutex_unlock(&S.mu);
    /* 换账号才会重取策略：本次登录已缓存 → 先退出再登录 */
    int signs = s_count("POST", "/rooms/r1/messages/attachments/signature");
    if (!login_as(&E, &L, "bob") || !login(&E, &L) || !open_room(&E, &L)) {
        env_down(&E);
        return;
    }
    const char *two[2] = { p1, p2 };
    r = send_paths(&E, NULL, two, 2, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) {
        CHECK(has(L.ev[i].payload, "\"reason\":\"too_many_attachments\""));
        CHECK(has(L.ev[i].payload, "\"limit\":1"));
    }
    /* 单个类型大小：语音 2 MB 上限（单个语音无正文才按 audio） */
    const char *au[1] = { p3 };
    r = send_paths(&E, NULL, au, 1, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) {
        CHECK(has(L.ev[i].payload, "\"reason\":\"file_too_large\""));
        CHECK(has(L.ev[i].payload, "\"limit\":2"));
        CHECK(has(L.ev[i].payload, "\"file_index\":0"));
    }
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/signature"), signs);
    /* 语音带正文 → 按 file 发、不带 mime（服务端：语音不能与正文混发），不受语音上限 */
    r = send_paths(&E, "hi", au, 1, false, lid);
    i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    char b[700];
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK(has(b, "\"part_type\":\"file\""));
    CHECK(!has(b, "content_type"));
    /* 丢弃失败的上传待发行 */
    cc_mutex_lock(&S.mu);
    S.sign_status = 500;
    S.sign_code = 50001;
    cc_mutex_unlock(&S.mu);
    r = send_paths(&E, NULL, one, 1, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    WAIT(E.c, &L, tl_row(E.c, lid).delivery == CC_DELIVERY_FAILED, 3000);
    CHECK_INT(tl_row(E.c, lid).delivery, CC_DELIVERY_FAILED);
    cc_req d = cc_send_discard(E.c, "r1", lid);
    i = finish(&E, &L, d, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"state\":\"discarded\""));
    CHECK(efind(&L, CC_EV_SEND_STATE, 0, "\"state\":\"discarded\"", 0) >= 0);
    WAIT(E.c, &L, !tl_row(E.c, lid).found, 3000);
    CHECK(!tl_row(E.c, lid).found);
    upload_stats(&E, &st);
    CHECK_INT(st.failed_uploads, 2); /* 预检拒绝的两条留着（FAILED），等用户丢弃 */
    env_down(&E);
}

/* 分片：初始化（不带 purpose）、分片签名与提交、合并、附件提交；失败后续传只传缺的片；用户取消中止会话 */
void test_attach_upload_multipart(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    cc_at_test_threshold(1u << 20);
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L) || !open_room(&E, &L)) {
        env_down(&E);
        return;
    }
    char p1[1100];
    size_t size = 2 * 1024 * 1024 + 12345; /* 3 片 */
    write_file("movie.mp4", size, 7, p1, sizeof p1);
    cc_mutex_lock(&S.mu);
    S.bad_part = 3;
    cc_mutex_unlock(&S.mu);
    const char *one[1] = { p1 };
    char lid[CC_SEND_LOCAL_ID_LEN];
    cc_req r = send_paths(&E, NULL, one, 1, false, lid);
    int i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"stage\":\"part\""));
    char b[700];
    s_body("POST", "/rooms/r1/messages/attachments/multipart/initiate", b, sizeof b);
    CHECK(has(b, "\"part_type\":\"video\""));
    CHECK(has(b, "\"content_type\":\"video/mp4\""));
    CHECK(!has(b, "purpose"));
    CHECK(has(b, "\"file_size\":2109497"));
    cc_mutex_lock(&S.mu);
    CHECK(!S.etags[2][0]);
    bool had[2] = { S.etags[0][0] != 0, S.etags[1][0] != 0 };
    CHECK(had[0] && had[1]);
    CHECK_INT(S.aborts, 0); /* 失败不中止：留着续传 */
    S.bad_part = 0;
    cc_mutex_unlock(&S.mu);
    /* 重发：会话还在（status 0）→ 只签第 3 片，不重新初始化 */
    cc_req rr = cc_send_retry(E.c, "r1", lid);
    i = finish(&E, &L, rr, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    cc_mutex_lock(&S.mu);
    CHECK_INT(S.init_n, 1);
    for (int k = 0; k < 2; k++) /* 已提交的片不再传 */
        if (had[k]) CHECK_INT(S.part_signs[k], 1);
    CHECK(S.part_signs[2] >= 2);
    CHECK_INT(S.completes, 1);
    CHECK_INT(S.commits, 1);
    CHECK(has(S.last_post, "\"key\":\"att/m1\""));
    CHECK(has(S.last_post, "\"type\":\"video\""));
    cc_mutex_unlock(&S.mu);
    CHECK_INT(s_count("GET", "/uploads/multipart/sessions/s1"), 1);
    s_body("POST", "/uploads/multipart/sessions/s1/complete", b, sizeof b);
    CHECK(has(b, "\"part_number\":1") && has(b, "\"part_number\":3"));
    s_body("POST", "/rooms/r1/messages/attachments/commit", b, sizeof b);
    CHECK(has(b, "\"key\":\"att/m1\""));
    /* 进度：done 从已传部分接着走，最后到 total */
    CHECK(efind(&L, CC_EV_UPLOAD_PROGRESS, rr, "\"done\":2109497,\"total\":2109497", 0) >= 0);

    /* 用户取消：PUT 慢，取消后中止服务端会话，待发行 FAILED（kind cancelled） */
    put_restart(&E, 20);
    r = send_paths(&E, NULL, one, 1, false, lid);
    WAIT(E.c, &L, s_count("POST", "/uploads/multipart/sessions/s2/parts/signature") >= 1, 5000);
    CHECK(cc_cancel(E.c, r));
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) {
        CHECK(has(L.ev[i].payload, "\"kind\":\"cancelled\""));
        CHECK_INT(L.ev[i].code, CC_ERR_ABORTED);
    }
    WAIT(E.c, &L, s_count("POST", "/uploads/multipart/sessions/s2/abort") >= 1, 5000);
    CHECK_INT(s_count("POST", "/uploads/multipart/sessions/s2/abort"), 1);
    WAIT(E.c, &L, tl_row(E.c, lid).delivery == CC_DELIVERY_FAILED, 3000);
    CHECK_INT(tl_row(E.c, lid).delivery, CC_DELIVERY_FAILED);
    /* 取消后重发：会话已中止 → 重新初始化 */
    put_restart(&E, 0);
    rr = cc_send_retry(E.c, "r1", lid);
    i = finish(&E, &L, rr, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    cc_mutex_lock(&S.mu);
    CHECK_INT(S.init_n, 3);
    cc_mutex_unlock(&S.mu);
    /* 正在上传时重发：忙 */
    put_restart(&E, 20);
    r = send_paths(&E, NULL, one, 1, false, lid);
    WAIT(E.c, &L, s_count("POST", "/uploads/multipart/sessions/s4/parts/signature") >= 1, 5000);
    rr = cc_send_retry(E.c, "r1", lid);
    i = finish(&E, &L, rr, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK_INT(L.ev[i].code, CC_ERR_BUSY);
    /* 正在上传时丢弃：停下、中止会话、DONE discarded、原请求 cancelled */
    cc_req d = cc_send_discard(E.c, "r1", lid);
    i = finish(&E, &L, d, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    WAIT(E.c, &L, s_count("POST", "/uploads/multipart/sessions/s4/abort") >= 1, 5000);
    CHECK_INT(s_count("POST", "/uploads/multipart/sessions/s4/abort"), 1);
    WAIT(E.c, &L, !tl_row(E.c, lid).found, 3000);
    CHECK(!tl_row(E.c, lid).found);
    env_down(&E);
}

/* 图片：默认压缩（长边 1600、名字与 mime 跟着新格式），透明出 PNG，original 发原图；宽高带进消息 */
void test_attach_upload_image(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    if (!strcmp(cc_imgc_backend(), "无")) {
        fprintf(stderr, "  （本平台没有系统图片编解码：跳过）\n");
        return;
    }
    char big[1100], alpha[1100];
    CHECK(make_image("big.jpeg", 3200, 2000, false, false, 95, big, sizeof big));
    CHECK(make_image("alpha.png", 2400, 1200, true, true, 0, alpha, sizeof alpha));
    char sha[65];
    uint64_t big_size = 0;
    CHECK_INT(cc_xfer_file_sha256(big, sha, &big_size), 0);
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    const char *one[1] = { big };
    char lid[CC_SEND_LOCAL_ID_LEN], b[700];
    cc_req r = send_paths(&E, NULL, one, 1, false, lid);
    int i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK(has(b, "\"part_type\":\"image\""));
    CHECK(has(b, "\"filename\":\"big.jpg\""));
    CHECK(has(b, "\"content_type\":\"image/jpeg\""));
    CHECK(json_int(b, "file_size") > 0 && (uint64_t)json_int(b, "file_size") < big_size);
    CHECK(!has(b, sha));
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "\"width\":1600,\"height\":1000"));
    CHECK(has(S.last_post, "\"mime\":\"image/jpeg\""));
    cc_mutex_unlock(&S.mu);
    const char *two[1] = { alpha };
    r = send_paths(&E, NULL, two, 1, false, lid);
    i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK(has(b, "\"filename\":\"alpha.png\""));
    CHECK(has(b, "\"content_type\":\"image/png\""));
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "\"width\":1600,\"height\":800"));
    cc_mutex_unlock(&S.mu);
    /* 原图：不压缩，名字不变，原尺寸 */
    r = send_paths(&E, NULL, one, 1, true, lid);
    i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK(has(b, "\"filename\":\"big.jpeg\""));
    CHECK(has(b, sha));
    CHECK_INT(json_int(b, "file_size"), (int)big_size);
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "\"width\":3200,\"height\":2000"));
    cc_mutex_unlock(&S.mu);
    env_down(&E);
}

/* 换账号：进行中的上传作废（不发消息、不推失败状态、请求以取消结束、新账号看不到），分片会话不以新账号的令牌中止；退出同样 */
void test_attach_upload_session_switch(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    testsrv_put_slow_ms = 40;
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L) || !open_room(&E, &L)) {
        env_down(&E);
        return;
    }
    char p1[1100];
    write_file("big.zip", 7 * 1024 * 1024, 8, p1, sizeof p1);
    const char *one[1] = { p1 };
    char lid[CC_SEND_LOCAL_ID_LEN];
    cc_req r = send_paths(&E, NULL, one, 1, false, lid);
    WAIT(E.c, &L, ecount(&L, CC_EV_UPLOAD_PROGRESS, r) >= 1, 5000);
    CHECK(tl_row(E.c, lid).found);
    uint64_t t0 = cc_now_ms();
    if (!login_as(&E, &L, "bob")) {
        env_down(&E);
        return;
    }
    cc_at_stats st;
    /* 作废即中断在途 PUT（7 MiB 慢速上传要 4 秒以上），工作线程很快退出 */
    WAIT(E.c, &L, (upload_stats(&E, &st), st.dead == 0), 5000);
    CHECK_INT(st.dead, 0);
    CHECK(cc_now_ms() - t0 < 2000);
    idle(E.c, &L, 300);
    upload_stats(&E, &st);
    CHECK_INT(st.uploads + st.failed_uploads, 0);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/commit"), 0);
    cc_mutex_lock(&S.mu);
    CHECK_INT(S.posts, 0);
    cc_mutex_unlock(&S.mu);
    CHECK(efind(&L, CC_EV_SEND_STATE, 0, "\"state\":\"failed\"", 0) < 0);
    /* 请求以取消结束（与下载一致，复核 8），之后不再推进度 */
    int fi = finish(&E, &L, r, 3000);
    CHECK(fi >= 0 && L.ev[fi].kind == CC_EV_FAILED);
    if (fi >= 0) {
        CHECK(has(L.ev[fi].payload, "\"kind\":\"cancelled\""));
        CHECK(efind(&L, CC_EV_UPLOAD_PROGRESS, r, NULL, fi + 1) < 0);
    }
    CHECK(open_room(&E, &L));
    CHECK(!tl_row(E.c, lid).found);
    CHECK(!row_of(E.c).pend);
    /* 原账号的重发 / 丢弃都找不到这条 */
    cc_req rr = cc_send_retry(E.c, "r1", lid);
    int i = finish(&E, &L, rr, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    env_down(&E);
}

/* ---------------------------------------------------------------- 下载 */

static void blob_init(size_t n) {
    g_blob = malloc(n);
    uint32_t x = 99;
    for (size_t i = 0; i < n; i++) {
        x = x * 1103515245u + 12345u;
        g_blob[i] = (uint8_t)(x >> 16);
    }
    testsrv_blob = g_blob;
    testsrv_blob_len = n;
}

static bool file_is_blob(const char *path, size_t n) {
    char *d = NULL;
    size_t got = 0;
    if (cc_file_read_all(path, n + 1, &d, &got) != 0) return false;
    bool ok = got == n && memcmp(d, g_blob, n) == 0;
    free(d);
    return ok;
}

static size_t part_len(const char *path) {
    cc_file *f = NULL;
    uint64_t n = 0;
    if (cc_file_open_read(path, &f) != 0) return 0;
    if (cc_file_size(f, &n) != 0) n = 0;
    cc_file_close(f);
    return (size_t)n;
}

/* 文件修改时间设成 sec（自 1970 起的秒） */
static bool set_mtime_s(const char *path, int64_t sec) {
#ifdef _WIN32
    struct _utimbuf u = { (time_t)sec, (time_t)sec };
    return _utime(path, &u) == 0;
#else
    struct utimbuf u = { (time_t)sec, (time_t)sec };
    return utime(path, &u) == 0;
#endif
}

static cc_req dl(env *E, const char *key, const char *name, uint64_t size, const char *dest) {
    cc_download_in in;
    memset(&in, 0, sizeof in);
    in.room_id = "r1";
    in.key = key;
    in.name = name;
    in.size = size;
    in.dest_path = dest;
    return cc_attachment_download(E->c, &in);
}

static void done_path(const elog *L, int i, char *out, size_t cap) {
    out[0] = 0;
    cj_doc *d = cj_read(L->ev[i].payload, strlen(L->ev[i].payload), NULL);
    const char *p = cj_get_str(cj_obj_get(cj_doc_get_root(d), "path"));
    snprintf(out, cap, "%s", p ? p : "");
    cj_doc_free(d);
}

void test_attach_download(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    size_t n = 300 * 1024;
    blob_init(n);
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    char want[1100], got[1100];
    path_of(want, sizeof want, "dl" SEP "photo 1.jpg");
    /* 默认目录 + 安全文件名；进度；DONE 给最终路径 */
    cc_req r = dl(&E, "att/x1", "photo 1.jpg", n, NULL);
    CHECK(r != 0);
    int i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (i >= 0) {
        done_path(&L, i, got, sizeof got);
        CHECK_STR(got, want);
        CHECK(has(L.ev[i].payload, "\"key\":\"att/x1\""));
    }
    CHECK(file_is_blob(want, n));
    char b[700];
    cc_mutex_lock(&S.mu);
    CHECK(S.nlog > 0);
    cc_mutex_unlock(&S.mu);
    CHECK_INT(s_count("GET", "/rooms/r1/messages/attachments/download?key=att%2Fx1&expires_in_seconds=600"), 1);
    /* 重名：加序号 */
    r = dl(&E, "att/x1", "photo 1.jpg", n, NULL);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    path_of(want, sizeof want, "dl" SEP "photo 1 (1).jpg");
    if (i >= 0) {
        done_path(&L, i, got, sizeof got);
        CHECK_STR(got, want);
    }
    CHECK(file_is_blob(want, n));
    /* 没有名字用 key 的最后一段；名字里的路径与非法字符清掉 */
    r = dl(&E, "att/x1", "../../evil:name?.txt", n, NULL);
    i = finish(&E, &L, r, 10000);
    path_of(want, sizeof want, "dl" SEP "evil_name_.txt");
    if (i >= 0) {
        done_path(&L, i, got, sizeof got);
        CHECK_STR(got, want);
    }
    /* 另存为：原样用给的路径（覆盖已有文件） */
    char dest[1100];
    path_of(dest, sizeof dest, "saved.bin");
    CHECK_INT(cc_file_write_atomic(dest, "old", 3), 0);
    r = dl(&E, "att/x1", "ignored.jpg", n, dest);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (i >= 0) {
        done_path(&L, i, got, sizeof got);
        CHECK_STR(got, dest);
    }
    CHECK(file_is_blob(dest, n));
    /* 地址过期（403）：重新换地址 */
    cc_mutex_lock(&S.mu);
    S.dl_expired = S.dl_n + 2;
    cc_mutex_unlock(&S.mu);
    int before = s_count("GET", "/rooms/r1/messages/attachments/download");
    r = dl(&E, "att/x2", "e.bin", n, NULL);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(s_count("GET", "/rooms/r1/messages/attachments/download") - before, 3);
    /* 一直过期：换 CC_AT_URL_REFRESH 次后失败 */
    cc_mutex_lock(&S.mu);
    S.dl_expired = S.dl_n + 100;
    cc_mutex_unlock(&S.mu);
    before = s_count("GET", "/rooms/r1/messages/attachments/download");
    r = dl(&E, "att/x3", "f.bin", n, NULL);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) {
        CHECK_INT(L.ev[i].code, CC_ERR_EXPIRED);
        CHECK(has(L.ev[i].payload, "\"stage\":\"download\""));
    }
    CHECK_INT(s_count("GET", "/rooms/r1/messages/attachments/download") - before, 1 + CC_AT_URL_REFRESH);
    cc_mutex_lock(&S.mu);
    S.dl_expired = 0;
    cc_mutex_unlock(&S.mu);
    /* 声明大小当上限：服务端实际回了比声明更大的响应体，写到声明大小就停，不写满磁盘，也不留成品文件 */
    r = dl(&E, "att/x4", "big.bin", n / 2, NULL);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK_INT(L.ev[i].code, CC_ERR_TOO_BIG);
    path_of(want, sizeof want, "dl" SEP "big.bin");
    CHECK(!cc_path_exists(want));
    {
        char part[1200];
        snprintf(part, sizeof part, "%s%s", want, ".part");
        if (cc_path_exists(part)) {
            uint64_t psz = 0;
            cc_file *pf = NULL;
            if (cc_file_open(part, &pf) == 0) {
                CHECK_INT(cc_file_size(pf, &psz), 0);
                cc_file_close(pf);
                CHECK(psz <= n / 2);
            }
        }
    }
    /* 参数 */
    CHECK(dl(&E, "", "a", 0, NULL) == 0);
    CHECK(dl(&E, NULL, "a", 0, NULL) == 0);
    CHECK(dl(&E, "att/x", "a", 0, "") == 0);
    cc_download_in in;
    memset(&in, 0, sizeof in);
    in.room_id = "bad room";
    in.key = "k";
    CHECK(cc_attachment_download(E.c, &in) == 0);
    (void)b;
    env_down(&E);
}

/* 失败后续传：.part 留着、记住；再下同一个 key 带 Range 接着下（同一路径、不加序号）；取消删 .part；换账号清掉 */
void test_attach_download_resume_cancel(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    size_t n = 1536 * 1024;
    blob_init(n);
    /* 第一次连接只给 n-2 字节，发到一半停住；.part 有了前一半后停掉服务端（它发完剩下的再断开），
     * 之后的重试连不上 → 失败，.part 留着 n-2 字节 */
    testsrv_blob_stall_ms = 60000;
    testsrv_blob_cut = n - 2;
    testsrv_blob_cut_times = 1;
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    char want[1100], part[1110], got[1100];
    path_of(want, sizeof want, "dl" SEP "r.bin");
    snprintf(part, sizeof part, "%s" CC_AT_PART_SUFFIX, want);
    cc_req r = dl(&E, "att/r", "r.bin", n, NULL);
    /* 只确认第一次连接已经在写 .part（写缓冲因平台而异：Windows 上可能还没落到一半） */
    WAIT(E.c, &L, part_len(part) > 0, 10000);
    CHECK(part_len(part) > 0);
    blob_stop(&E);
    int i = finish(&E, &L, r, 30000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    CHECK(cc_path_exists(part));
    CHECK(!cc_path_exists(want));
    cc_at_stats st;
    upload_stats(&E, &st);
    CHECK_INT(st.resumable, 1);
    /* 恢复：支持 Range。把 .part 改成全 0（同长度）：真的接着下时成品前段是 0、后段是原内容；从头下则整份是原内容 */
    char *pd = NULL;
    size_t pn = 0;
    CHECK_INT(cc_file_read_all(part, 0, &pd, &pn), 0);
    CHECK(pn > 0 && pn < n);
    uint64_t psz0 = 0;
    int64_t pmt0 = 0;
    CHECK_INT(cc_path_stat(part, &psz0, &pmt0), 0);
    if (pd) {
        memset(pd, 0, pn);
        CHECK_INT(cc_file_write_atomic(part, pd, pn), 0);
        /* 续传前核对大小与修改时间（防别的实例改过）：改回原来的修改时间，模拟“没人动过” */
        CHECK(set_mtime_s(part, pmt0 / 1000000000));
    }
    free(pd);
    testsrv_blob_stall_ms = 0;
    testsrv_blob_cut = 0;
    testsrv_blob_cut_times = 0;
    blob_start(&E);
    r = dl(&E, "att/r", "r.bin", n, NULL);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (i >= 0) {
        done_path(&L, i, got, sizeof got);
        CHECK_STR(got, want);
    }
    {
        char *fd = NULL;
        size_t fn = 0;
        CHECK_INT(cc_file_read_all(want, 0, &fd, &fn), 0);
        CHECK_INT(fn, n);
        bool zeros = fd && pn > 0 && pn < fn;
        for (size_t k = 0; zeros && k < pn; k++) zeros = fd[k] == 0;
        CHECK(zeros);
        CHECK(fd && fn == n && pn < n && memcmp(fd + pn, g_blob + pn, n - pn) == 0);
        free(fd);
    }
    CHECK(!cc_path_exists(part));
    upload_stats(&E, &st);
    CHECK_INT(st.resumable, 0);
    blob_stop(&E);
    testsrv_blob_stall_ms = 3000; /* 发一半后停：有时间取消 */
    blob_start(&E);
    /* 取消：删 .part，不记住 */
    path_of(want, sizeof want, "dl" SEP "c.bin");
    snprintf(part, sizeof part, "%s" CC_AT_PART_SUFFIX, want);
    r = dl(&E, "att/c", "c.bin", n, NULL);
    WAIT(E.c, &L, ecount(&L, CC_EV_DOWNLOAD_PROGRESS, r) >= 1, 5000);
    CHECK(ecount(&L, CC_EV_DOWNLOAD_PROGRESS, r) >= 1);
    CHECK(cc_cancel(E.c, r));
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"kind\":\"cancelled\""));
    CHECK(!cc_path_exists(part));
    upload_stats(&E, &st);
    CHECK_INT(st.resumable, 0);
    CHECK_INT(st.downloads, 0);
    /* 失败留下的续传记录在换账号时清掉（连同 .part） */
    blob_stop(&E);
    testsrv_blob_stall_ms = 0;
    testsrv_blob_cut = 700000;
    testsrv_blob_cut_times = 1000;
    testsrv_blob_ignore_range = 1;
    blob_start(&E);
    path_of(want, sizeof want, "dl" SEP "z.bin");
    snprintf(part, sizeof part, "%s" CC_AT_PART_SUFFIX, want);
    r = dl(&E, "att/z", "z.bin", n, NULL);
    i = finish(&E, &L, r, 30000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    CHECK(cc_path_exists(part));
    /* 进行中的下载在换账号时作废 */
    blob_stop(&E);
    testsrv_blob_cut = 0;
    testsrv_blob_cut_times = 0;
    testsrv_blob_stall_ms = 3000;
    blob_start(&E);
    cc_req r2 = dl(&E, "att/w", "w.bin", n, NULL);
    WAIT(E.c, &L, ecount(&L, CC_EV_DOWNLOAD_PROGRESS, r2) >= 1, 5000);
    if (!login_as(&E, &L, "bob")) {
        env_down(&E);
        return;
    }
    i = finish(&E, &L, r2, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"kind\":\"cancelled\""));
    WAIT(E.c, &L, (upload_stats(&E, &st), st.downloads == 0), 5000);
    upload_stats(&E, &st);
    CHECK_INT(st.resumable, 0);
    CHECK_INT(st.downloads, 0);
    CHECK(!cc_path_exists(part));
    char wpart[1110];
    path_of(wpart, sizeof wpart, "dl" SEP "w.bin" CC_AT_PART_SUFFIX);
    CHECK(!cc_path_exists(wpart));
    env_down(&E);
}

/* ---------------------------------------------------------------- T032 独立复核修正 */

/* 把文件修改时间改到 sec 秒以前（造“崩溃残留”的临时文件） */
static bool age_file(const char *path, long sec) {
    time_t t = time(NULL) - sec;
#ifdef _WIN32
    struct _utimbuf u = { t, t };
    return _utime(path, &u) == 0;
#else
    struct utimbuf u = { t, t };
    return utime(path, &u) == 0;
#endif
}

static bool file_is(const char *path, const char *want) {
    char *d = NULL;
    size_t n = 0;
    if (cc_file_read_all(path, 0, &d, &n) != 0) return false;
    bool ok = n == strlen(want) && memcmp(d, want, n) == 0;
    free(d);
    return ok;
}

/* 保留名（复核 9）、可取消的哈希（复核 2）、不覆盖的改名（复核 10）、文件状态（复核 12） */
void test_attach_review_pure(void) {
    fresh();
    char o[256];
    const char *reserved[][2] = {
        { "CON.tar.gz", "_CON.tar.gz" }, { "con .txt", "_con .txt" },  { "COM0", "_COM0" },
        { "COM\xC2\xB9.log", "_COM\xC2\xB9.log" },                     { "lpt\xC2\xB3", "_lpt\xC2\xB3" },
        { "CONIN$", "_CONIN$" },         { "conout$.txt", "_conout$.txt" }, { "LPT9.a.b", "_LPT9.a.b" },
        { "aux", "_aux" },
    };
    for (size_t i = 0; i < sizeof reserved / sizeof reserved[0]; i++) {
        cc_at_safe_name(reserved[i][0], "file", o, sizeof o);
        CHECK_STR(o, reserved[i][1]);
    }
    const char *plain[] = { "COM10", "COM\xC2\xB4", "CONIN", "CONOUT$X", "LPTA", "conx.txt", "x.CON", "COM" };
    for (size_t i = 0; i < sizeof plain / sizeof plain[0]; i++) {
        cc_at_safe_name(plain[i], "file", o, sizeof o);
        CHECK_STR(o, plain[i]);
    }
    /* 哈希可取消 */
    char p[1100], sha[65];
    write_file("h.bin", 3 * 1024 * 1024, 5, p, sizeof p);
    cc_net_cancel *nc = cc_net_cancel_new();
    uint64_t sz = 0;
    CHECK_INT(cc_xfer_file_sha256_c(p, nc, sha, &sz), 0);
    CHECK_INT(sz, 3 * 1024 * 1024);
    cc_net_cancel_fire(nc);
    CHECK_INT(cc_xfer_file_sha256_c(p, nc, sha, &sz), CC_ERR_ABORTED);
    cc_net_cancel_free(nc);
    /* 不覆盖的改名：目标在就 BUSY，两边都不动 */
    char a[1100], b[1100], c[1100];
    path_of(a, sizeof a, "ra.txt");
    path_of(b, sizeof b, "rb.txt");
    path_of(c, sizeof c, "rc.txt");
    CHECK_INT(cc_file_write_atomic(a, "A", 1), 0);
    CHECK_INT(cc_file_write_atomic(b, "B", 1), 0);
    CHECK_INT(cc_path_rename_noreplace(a, b), CC_ERR_BUSY);
    CHECK(file_is(a, "A"));
    CHECK(file_is(b, "B"));
    CHECK_INT(cc_path_rename_noreplace(a, c), 0);
    CHECK(!cc_path_exists(a));
    CHECK(file_is(c, "A"));
    CHECK(cc_path_rename_noreplace(a, c) != 0); /* 源不在 */
    /* 文件状态：大小与修改时间；目录、不存在的不算 */
    int64_t mt = 0;
    CHECK_INT(cc_path_stat(c, &sz, &mt), 0);
    CHECK_INT(sz, 1);
    CHECK(age_file(c, 3600));
    int64_t mt2 = 0;
    CHECK_INT(cc_path_stat(c, &sz, &mt2), 0);
    CHECK(mt - mt2 > (int64_t)3000 * 1000000000LL);
    CHECK(cc_path_stat(g_dir, &sz, &mt) != 0);
    CHECK(cc_path_stat(a, &sz, &mt) != 0);
}

/* 下载（复核 3、4、10、11）：专属临时文件后缀不碰用户的 .part；别人在写的临时文件避开、残留的复用；改名不覆盖、
 * 冲突换序号；另存为与下载目录的续传记录分开 */
void test_attach_review_download(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    size_t n = 300 * 1024;
    blob_init(n);
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    char dir[1100], want[1100], got[1100], part[1130], upart[1130];
    path_of(dir, sizeof dir, "dl");
    CHECK_INT(cc_path_mkdirs(dir), 0);
    /* 另存为：用户自己的 <目标>.part 不动 */
    char dest[1100];
    path_of(dest, sizeof dest, "mine.bin");
    snprintf(upart, sizeof upart, "%s.part", dest);
    CHECK_INT(cc_file_write_atomic(upart, "user", 4), 0);
    cc_req r = dl(&E, "att/a1", "x.bin", n, dest);
    int i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK(file_is_blob(dest, n));
    CHECK(file_is(upart, "user"));
    /* 下载目录：同名 .part 是用户的，不影响选名也不动 */
    path_of(want, sizeof want, "dl" SEP "u.bin");
    snprintf(upart, sizeof upart, "%s.part", want);
    CHECK_INT(cc_file_write_atomic(upart, "user", 4), 0);
    r = dl(&E, "att/a2", "u.bin", n, NULL);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (i >= 0) {
        done_path(&L, i, got, sizeof got);
        CHECK_STR(got, want);
    }
    CHECK(file_is(upart, "user"));
    /* 刚写过的临时文件（可能是另一个实例在下）：避开，加序号 */
    path_of(want, sizeof want, "dl" SEP "v.bin");
    snprintf(part, sizeof part, "%s" CC_AT_PART_SUFFIX, want);
    CHECK_INT(cc_file_write_atomic(part, "busy", 4), 0);
    r = dl(&E, "att/a3", "v.bin", n, NULL);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    path_of(want, sizeof want, "dl" SEP "v (1).bin");
    if (i >= 0) {
        done_path(&L, i, got, sizeof got);
        CHECK_STR(got, want);
    }
    CHECK(file_is(part, "busy"));
    /* 很久没写过、本进程也没在用的临时文件是崩溃残留：复用原名，下完不留 */
    path_of(want, sizeof want, "dl" SEP "s.bin");
    snprintf(part, sizeof part, "%s" CC_AT_PART_SUFFIX, want);
    CHECK_INT(cc_file_write_atomic(part, "stale", 5), 0);
    CHECK(age_file(part, CC_AT_PART_STALE_S + 60));
    r = dl(&E, "att/a4", "s.bin", n, NULL);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (i >= 0) {
        done_path(&L, i, got, sizeof got);
        CHECK_STR(got, want);
    }
    CHECK(file_is_blob(want, n));
    CHECK(!cc_path_exists(part));
    /* 下载期间目标名被别人占了：改名不覆盖，换下一个序号；别人的文件不动 */
    blob_stop(&E);
    testsrv_blob_stall_ms = 1500;
    blob_start(&E);
    path_of(want, sizeof want, "dl" SEP "q.bin");
    r = dl(&E, "att/a5", "q.bin", n, NULL);
    WAIT(E.c, &L, ecount(&L, CC_EV_DOWNLOAD_PROGRESS, r) >= 1, 5000);
    CHECK(ecount(&L, CC_EV_DOWNLOAD_PROGRESS, r) >= 1);
    CHECK_INT(cc_file_write_atomic(want, "other", 5), 0);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK(file_is(want, "other"));
    path_of(want, sizeof want, "dl" SEP "q (1).bin");
    if (i >= 0) {
        done_path(&L, i, got, sizeof got);
        CHECK_STR(got, want);
    }
    CHECK(file_is_blob(want, n));
    snprintf(part, sizeof part, "%s" CC_AT_PART_SUFFIX, want);
    CHECK(!cc_path_exists(part));
    path_of(want, sizeof want, "dl" SEP "q.bin" CC_AT_PART_SUFFIX);
    CHECK(!cc_path_exists(want));
    /* 续传记录：另存为失败留下的只给同一另存为路径；同一附件下到下载目录不借用它 */
    blob_stop(&E);
    testsrv_blob_stall_ms = 0;
    testsrv_blob_cut = 100000;
    testsrv_blob_cut_times = 1000;
    testsrv_blob_ignore_range = 1; /* 每次从头给且给不完：必定失败（带 Range 时 Windows 曾续完） */
    blob_start(&E);
    path_of(dest, sizeof dest, "saved2.bin");
    snprintf(part, sizeof part, "%s" CC_AT_PART_SUFFIX, dest);
    r = dl(&E, "att/k", "k.bin", n, dest);
    i = finish(&E, &L, r, 30000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    CHECK(cc_path_exists(part));
    cc_at_stats st;
    upload_stats(&E, &st);
    CHECK_INT(st.resumable, 1);
    blob_stop(&E);
    testsrv_blob_cut = 0;
    testsrv_blob_cut_times = 0;
    testsrv_blob_ignore_range = 0;
    blob_start(&E);
    path_of(want, sizeof want, "dl" SEP "k.bin");
    r = dl(&E, "att/k", "k.bin", n, NULL);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (i >= 0) {
        done_path(&L, i, got, sizeof got);
        CHECK_STR(got, want);
    }
    CHECK(!cc_path_exists(dest));
    CHECK(cc_path_exists(part));
    upload_stats(&E, &st);
    CHECK_INT(st.resumable, 1);
    r = dl(&E, "att/k", "k.bin", n, dest); /* 同一另存为路径：用上记录，下完清掉 */
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK(file_is_blob(dest, n));
    CHECK(!cc_path_exists(part));
    upload_stats(&E, &st);
    CHECK_INT(st.resumable, 0);
    /* 续传前临时文件被别的实例改过（当残留复用、写了别的内容）：不拼接续传（二轮复核 3） */
    blob_stop(&E);
    testsrv_blob_cut = 100000;
    testsrv_blob_cut_times = 1000;
    testsrv_blob_ignore_range = 1;
    blob_start(&E);
    r = dl(&E, "att/m", "m.bin", n, dest); /* 另存为：失败留记录 */
    i = finish(&E, &L, r, 30000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    path_of(want, sizeof want, "dl" SEP "m.bin");
    char part2[1130];
    snprintf(part2, sizeof part2, "%s" CC_AT_PART_SUFFIX, want);
    r = dl(&E, "att/m", "m.bin", n, NULL); /* 下载目录：失败留记录 */
    i = finish(&E, &L, r, 30000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    upload_stats(&E, &st);
    CHECK_INT(st.resumable, 2);
    CHECK_INT(cc_file_write_atomic(part, "other instance", 14), 0);
    CHECK_INT(cc_file_write_atomic(part2, "other instance", 14), 0);
    blob_stop(&E);
    testsrv_blob_cut = 0;
    testsrv_blob_cut_times = 0;
    testsrv_blob_ignore_range = 0;
    blob_start(&E);
    r = dl(&E, "att/m", "m.bin", n, dest); /* 另存为：从头下，内容正确 */
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK(file_is_blob(dest, n));
    r = dl(&E, "att/m", "m.bin", n, NULL); /* 下载目录：别人的临时文件不碰，换名字从头下 */
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    path_of(want, sizeof want, "dl" SEP "m (1).bin");
    if (i >= 0) {
        done_path(&L, i, got, sizeof got);
        CHECK_STR(got, want);
    }
    CHECK(file_is_blob(want, n));
    CHECK(file_is(part2, "other instance"));
    upload_stats(&E, &st);
    CHECK_INT(st.resumable, 0);
    env_down(&E);
}

/* 上传（复核 6、7、8、12、13）：来源变了重新准备；交接排队时丢弃 / 取消；作废的请求以取消结束；超大策略值不溢出 */
void test_attach_review_upload(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    snprintf(S.policy, sizeof S.policy,
             "{\"max_attachments_per_message\":10,\"max_total_size_mb\":17592186044416,"
             "\"max_size_mb_by_part_type\":{\"image\":17592186044416,\"video\":1,\"audio\":1,\"file\":17592186044416}}");
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L) || !open_room(&E, &L)) {
        env_down(&E);
        return;
    }
    struct cc_at *at = cc_core_test_at(E.c);
    char p1[1100], lid[CC_SEND_LOCAL_ID_LEN], b[700];
    write_file("src.bin", 4000, 1, p1, sizeof p1);
    const char *one[1] = { p1 };
    /* 超大的 MB 上限（2^44 MB，乘 2^20 正好绕回 0）不溢出（复核 13） */
    cc_req r = send_paths(&E, NULL, one, 1, false, lid);
    int i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    /* 来源文件在重发前变了：重新准备（新大小、新哈希），不拿旧的哈希上传（复核 12） */
    cc_mutex_lock(&S.mu);
    S.commit_fail = S.commits + 1;
    cc_mutex_unlock(&S.mu);
    r = send_paths(&E, NULL, one, 1, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    write_file("src.bin", 5000, 2, p1, sizeof p1);
    char sha[65];
    CHECK_INT(cc_xfer_file_sha256(p1, sha, NULL), 0);
    int signs = s_count("POST", "/rooms/r1/messages/attachments/signature");
    r = cc_send_retry(E.c, "r1", lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/signature") - signs, 1);
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK_INT(json_int(b, "file_size"), 5000);
    CHECK(has(b, sha));
    /* 来源文件在重发前被删：明确失败 */
    cc_mutex_lock(&S.mu);
    S.commit_fail = S.commits + 1;
    cc_mutex_unlock(&S.mu);
    r = send_paths(&E, NULL, one, 1, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    CHECK_INT(cc_path_remove(p1), 0);
    r = cc_send_retry(E.c, "r1", lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK(has(L.ev[i].payload, "file_missing"));
    r = cc_send_discard(E.c, "r1", lid);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    /* 交接命令排着时丢弃：不发消息，原请求以取消结束，丢弃请求回 discarded（复核 7） */
    write_file("h.bin", 3000, 3, p1, sizeof p1);
    cc_mutex_lock(&S.mu);
    int posts0 = S.posts;
    cc_mutex_unlock(&S.mu);
    cc_at_test_hold_send(at, true);
    r = send_paths(&E, NULL, one, 1, false, lid);
    cc_at_stats st;
    WAIT(E.c, &L, (upload_stats(&E, &st), st.handed == 1), 10000);
    CHECK_INT(st.handed, 1);
    const cc_req dreq = 0x7777777;
    CHECK(cc_at_discard(at, dreq, "r1", lid, 0));
    cc_at_test_hold_send(at, false);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"kind\":\"cancelled\""));
    i = finish(&E, &L, dreq, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"state\":\"discarded\""));
    idle(E.c, &L, 100);
    cc_mutex_lock(&S.mu);
    CHECK_INT(S.posts, posts0);
    cc_mutex_unlock(&S.mu);
    CHECK(!tl_row(E.c, lid).found);
    upload_stats(&E, &st);
    CHECK_INT(st.uploads + st.failed_uploads, 0);
    /* 交接命令排着时取消：转 FAILED（不发消息），重发直接交接、不再上传 */
    cc_at_test_hold_send(at, true);
    r = send_paths(&E, NULL, one, 1, false, lid);
    WAIT(E.c, &L, (upload_stats(&E, &st), st.handed == 1), 10000);
    CHECK_INT(st.handed, 1);
    CHECK(cc_cancel(E.c, r));
    cc_at_test_hold_send(at, false);
    i = finish(&E, &L, r, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"kind\":\"cancelled\""));
    WAIT(E.c, &L, tl_row(E.c, lid).delivery == CC_DELIVERY_FAILED, 3000);
    CHECK_INT(tl_row(E.c, lid).delivery, CC_DELIVERY_FAILED);
    cc_mutex_lock(&S.mu);
    CHECK_INT(S.posts, posts0);
    cc_mutex_unlock(&S.mu);
    signs = s_count("POST", "/rooms/r1/messages/attachments/signature");
    r = cc_send_retry(E.c, "r1", lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/signature"), signs);
    cc_mutex_lock(&S.mu);
    CHECK_INT(S.posts, posts0 + 1);
    cc_mutex_unlock(&S.mu);
    env_down(&E);
}

/* 图片预检按压缩后的大小（同 iOS，复核 13）：原图超过上限、压缩后不超过的可以发；original 发原图仍按原大小拦下 */
void test_attach_review_image_precheck(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    if (!strcmp(cc_imgc_backend(), "无")) {
        fprintf(stderr, "  （本平台没有系统图片编解码：跳过）\n");
        return;
    }
    char big[1100];
    CHECK(make_image("big.jpeg", 5000, 3200, false, false, 100, big, sizeof big));
    uint64_t raw = 0;
    int64_t mt = 0;
    CHECK_INT(cc_path_stat(big, &raw, &mt), 0);
    snprintf(S.policy, sizeof S.policy,
             "{\"max_attachments_per_message\":10,\"max_total_size_mb\":0,"
             "\"max_size_mb_by_part_type\":{\"image\":1,\"video\":100,\"audio\":100,\"file\":100}}");
    if (raw <= (1u << 20)) {
        fprintf(stderr, "  （测试图只有 %llu 字节，不超过 1 MiB：跳过）\n", (unsigned long long)raw);
        return;
    }
    /* 先在本地按同样参数压一次：压缩后不超过 1 MiB 才有意义 */
    char tmp[1100];
    path_of(tmp, sizeof tmp, "pre.img");
    cc_imgc_result ir;
    CHECK_INT(cc_imgc_compress_file(big, tmp, CC_IMGC_MAX_EDGE, CC_IMGC_JPEG_QUALITY, &ir), 0);
    uint64_t csz = 0;
    if (!ir.compressed || cc_path_stat(tmp, &csz, &mt) != 0 || csz > (1u << 20)) {
        fprintf(stderr, "  （压缩后仍超过 1 MiB：跳过）\n");
        return;
    }
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    const char *one[1] = { big };
    char lid[CC_SEND_LOCAL_ID_LEN], b[700];
    cc_req r = send_paths(&E, NULL, one, 1, false, lid);
    int i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK_INT(json_int(b, "file_size"), (int)csz);
    int signs = s_count("POST", "/rooms/r1/messages/attachments/signature");
    r = send_paths(&E, NULL, one, 1, true, lid);
    i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK(has(L.ev[i].payload, "too_large") || has(L.ev[i].payload, "policy"));
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/signature"), signs);
    env_down(&E);
}

/* 作废（复核 8）：排队中的上传、交接命令还没执行的上传，请求都以取消结束；之后不再推进度 */
void test_attach_review_kill(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    testsrv_put_slow_ms = 200; /* 3 MiB 要 9 秒以上：作废前都还在传 */
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L) || !open_room(&E, &L)) {
        env_down(&E);
        return;
    }
    struct cc_at *at = cc_core_test_at(E.c);
    /* 工作线程 CC_AT_THREADS 个都占着，再来一个只能排队 */
    enum { N = CC_AT_THREADS + 1 };
    cc_req r[N];
    char p[N][1100], lid[CC_SEND_LOCAL_ID_LEN];
    for (int k = 0; k < N; k++) {
        char name[32];
        snprintf(name, sizeof name, "k%d.bin", k);
        write_file(name, 3 * 1024 * 1024, (uint32_t)(10 + k), p[k], sizeof p[k]);
        const char *one[1] = { p[k] };
        r[k] = send_paths(&E, NULL, one, 1, false, lid);
    }
    /* 假对象存储一次只服务一个连接：第一个在慢慢收，其余工作线程卡在发送上，最后一个只能排队 */
    WAIT(E.c, &L, ecount(&L, CC_EV_UPLOAD_PROGRESS, r[0]) >= 1, 5000);
    idle(E.c, &L, 300);
    CHECK_INT(ecount(&L, CC_EV_UPLOAD_PROGRESS, r[N - 1]), 0);
    for (int k = 0; k < N; k++) CHECK(efinal(&L, r[k]) < 0);
    /* 排队中的那条先被丢弃（工作线程都忙，取不到它），随后作废：丢弃请求同样以取消结束（二轮复核 1） */
    const cc_req dq = 0x6666666;
    CHECK(cc_at_discard(at, dq, "r1", lid, 0));
    cc_at_reset(at);
    {
        int i = finish(&E, &L, dq, 15000);
        CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
        if (i >= 0) CHECK(has(L.ev[i].payload, "\"kind\":\"cancelled\""));
        CHECK_INT(ecount(&L, CC_EV_FAILED, dq) + ecount(&L, CC_EV_DONE, dq), 1);
    }
    for (int k = 0; k < N; k++) {
        int i = finish(&E, &L, r[k], 5000);
        CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
        if (i >= 0) {
            CHECK(has(L.ev[i].payload, "\"kind\":\"cancelled\""));
            idle(E.c, &L, k ? 0 : 200);
            CHECK(efind(&L, CC_EV_UPLOAD_PROGRESS, r[k], NULL, i + 1) < 0);
        }
    }
    cc_at_stats st;
    WAIT(E.c, &L, (upload_stats(&E, &st), st.dead == 0 && st.uploads == 0), 5000);
    CHECK_INT(st.uploads + st.dead, 0);
    /* 交接命令排着（UP_DONE）时作废：原请求以取消结束，交接命令执行时找不到、不发消息 */
    put_restart(&E, 0);
    cc_mutex_lock(&S.mu);
    int posts0 = S.posts;
    cc_mutex_unlock(&S.mu);
    char small[1100];
    write_file("s.bin", 2000, 7, small, sizeof small);
    const char *one[1] = { small };
    cc_at_test_hold_send(at, true);
    cc_req rd = send_paths(&E, NULL, one, 1, false, lid);
    WAIT(E.c, &L, (upload_stats(&E, &st), st.handed == 1), 10000);
    CHECK_INT(st.handed, 1);
    cc_at_reset(at);
    int i = finish(&E, &L, rd, 3000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"kind\":\"cancelled\""));
    cc_at_test_hold_send(at, false);
    idle(E.c, &L, 200);
    cc_mutex_lock(&S.mu);
    CHECK_INT(S.posts, posts0);
    cc_mutex_unlock(&S.mu);
    CHECK_INT(ecount(&L, CC_EV_FAILED, rd) + ecount(&L, CC_EV_DONE, rd), 1); /* 只有一个终态 */
    env_down(&E);
}

/* 来源图片换了、这次不压缩：压缩时改成的 .jpg 名字与 image/jpeg 恢复成原来的（二轮复核 4） */
void test_attach_review_rename_restore(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    if (!strcmp(cc_imgc_backend(), "无")) {
        fprintf(stderr, "  （本平台没有系统图片编解码：跳过）\n");
        return;
    }
    char big[1100];
    CHECK(make_image("pic.png", 2400, 1500, false, true, 0, big, sizeof big));
    S.relay_runtime = true; /* relay_only 不传缩略图：只看主文件的签名 */
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L) || !open_room(&E, &L)) {
        env_down(&E);
        return;
    }
    cc_mutex_lock(&S.mu);
    S.commit_fail = 1;
    cc_mutex_unlock(&S.mu);
    const char *one[1] = { big };
    char lid[CC_SEND_LOCAL_ID_LEN], b[700];
    cc_req r = send_paths(&E, NULL, one, 1, false, lid);
    int i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK(has(b, "\"filename\":\"pic.jpg\""));
    /* 换成一张压不小的小图：这次不压缩，按原名、原类型上传 */
    char tmp[1100];
    CHECK(make_image("pic.png", 40, 30, true, true, 0, big, sizeof big));
    path_of(tmp, sizeof tmp, "probe.img");
    cc_imgc_result ir;
    CHECK_INT(cc_imgc_compress_file(big, tmp, CC_IMGC_MAX_EDGE, CC_IMGC_JPEG_QUALITY, &ir), 0);
    if (ir.compressed) {
        fprintf(stderr, "  （小图也被压缩：跳过）\n");
        env_down(&E);
        return;
    }
    r = cc_send_retry(E.c, "r1", lid);
    i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK(has(b, "\"filename\":\"pic.png\""));
    CHECK(has(b, "\"content_type\":\"image/png\""));
    env_down(&E);
}

/* ---------------------------------------------------------------- 补缺口：缩略图、策略、持久化 */

/* 账号数据里有没有这条待发行 */
static bool db_has(cc_core *c, const char *lid) {
    struct cc_db *db = cc_core_test_db(c);
    cc_db_msg m;
    memset(&m, 0, sizeof m);
    bool ok = db && cc_db_msg_get(db, "r1", lid, &m) == 0;
    cc_db_msg_clear(&m);
    return ok;
}

/* 缩略图：image 附件先传一张 480 / 0.7 JPEG（purpose thumbnail），提交后发消息带 thumbnail_key；非图片不传；
 * 缩略图失败整个上传失败（stage thumbnail，主文件不签名），重发重新生成；运行模式不知道时不传 */
void test_attach_thumbnail(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    if (!strcmp(cc_imgc_backend(), "无")) {
        fprintf(stderr, "  （本平台没有系统图片编解码：跳过）\n");
        return;
    }
    char big[1100], pdf[1100], alpha[1100];
    CHECK(make_image("big.jpeg", 3200, 2000, false, false, 95, big, sizeof big));
    CHECK(make_image("alpha.png", 900, 600, true, true, 0, alpha, sizeof alpha));
    write_file("doc.pdf", 4000, 3, pdf, sizeof pdf);
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    const char *one[1] = { big };
    char lid[CC_SEND_LOCAL_ID_LEN], b[700];
    cc_req r = send_paths(&E, NULL, one, 1, false, lid);
    int i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    int ti = -1, mi = -1;
    CHECK_INT(s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", &ti), 1);
    CHECK_INT(s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"attachment\"", &mi), 1);
    CHECK(ti >= 0 && mi > ti); /* 缩略图在主文件之前 */
    s_body_at(ti, b, sizeof b);
    CHECK(has(b, "\"part_type\":\"image\""));
    CHECK(has(b, "\"filename\":\"thumbnail.jpg\""));
    CHECK(has(b, "\"content_type\":\"image/jpeg\""));
    CHECK(has(b, "\"hash_alg\":2"));
    CHECK(json_int(b, "file_size") > 0 && json_int(b, "file_size") <= 1048576);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/commit"), 2);
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "\"thumbnail_key\":\"att/k1\""));
    CHECK(has(S.last_post, "\"key\":\"att/k2\""));
    cc_mutex_unlock(&S.mu);
    /* 缩略图本身：JPEG、长边 480（ImageIO / WIC 解回来看） */
    {
        char tp[1100];
        path_of(tp, sizeof tp, "t.jpg");
        uint64_t ts = 0;
        CHECK_INT(cc_imgc_thumbnail_file(big, tp, &ts), 0);
        cc_imgc_info inf;
        CHECK_INT(cc_imgc_probe(tp, &inf), 0);
        CHECK_STR(inf.type, "jpeg");
        CHECK_INT(inf.width, 480);
        CHECK_INT(inf.height, 300);
        CHECK(ts > 0 && ts <= 1048576);
        /* 透明 PNG：铺白底后 JPEG（左上角是半透明 alpha 128 的黑：铺白后约 127 灰；不铺是黑） */
        CHECK_INT(cc_imgc_thumbnail_file(alpha, tp, &ts), 0);
        cc_imgc_px px;
        memset(&px, 0, sizeof px);
        CHECK_INT(cc_imgc_decode(tp, 0, &px), 0);
        CHECK_INT(px.w, 480);
        if (px.rgba) CHECK(px.rgba[0] > 105 && px.rgba[0] < 150 && px.rgba[1] > 105 && px.rgba[1] < 150 && px.rgba[3] == 255);
        cc_imgc_px_free(&px);
        /* 不是图片：不生成 */
        cc_path_remove(tp);
        CHECK_INT(cc_imgc_thumbnail_file(pdf, tp, &ts), CC_IMGC_UNSUPPORTED);
        CHECK(!cc_path_exists(tp));
    }
    /* 非图片不传缩略图 */
    const char *docs[1] = { pdf };
    r = send_paths(&E, NULL, docs, 1, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", NULL), 1);
    cc_mutex_lock(&S.mu);
    CHECK(!has(S.last_post, "thumbnail_key"));
    /* 缩略图签名失败：整个上传失败，主文件不签名 */
    S.sign_fail_at = S.sign_n + 1;
    int sg0 = S.sign_n;
    cc_mutex_unlock(&S.mu);
    r = send_paths(&E, NULL, one, 1, false, lid);
    i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"stage\":\"thumbnail\""));
    cc_mutex_lock(&S.mu);
    CHECK_INT(S.sign_n - sg0, 1);
    cc_mutex_unlock(&S.mu);
    cc_req rr = cc_send_retry(E.c, "r1", lid);
    i = finish(&E, &L, rr, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    cc_mutex_lock(&S.mu);
    CHECK_INT(S.sign_n - sg0, 3); /* 失败的 1 次 + 重发时缩略图、主文件各 1 次 */
    CHECK(has(S.last_post, "\"thumbnail_key\":\"att/k"));
    /* 缩略图已提交、主文件签名失败；来源换成解不开的内容后重发：缩略图按新文件重新生成（生成不了就不带），
     * 不能带上旧图的缩略图 */
    S.sign_fail_at = S.sign_n + 2;
    cc_mutex_unlock(&S.mu);
    char other[1100];
    CHECK(make_image("other.jpeg", 1200, 900, false, false, 90, other, sizeof other));
    const char *oth[1] = { other };
    r = send_paths(&E, NULL, oth, 1, true, lid);
    i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    int nth = s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", NULL);
    write_file("other.jpeg", 5000, 9, other, sizeof other); /* 同名换成不是图片的字节 */
    set_mtime_s(other, 1000000000);
    rr = cc_send_retry(E.c, "r1", lid);
    i = finish(&E, &L, rr, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", NULL), nth);
    cc_mutex_lock(&S.mu);
    CHECK(!has(S.last_post, "thumbnail_key"));
    /* 缩略图已提交、主文件签名失败；重发前运行模式变成 relay_only：不带上次的缩略图 key（同 iOS requireThumbnailRuntime） */
    S.sign_fail_at = S.sign_n + 2;
    cc_mutex_unlock(&S.mu);
    int nth0 = s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", NULL);
    r = send_paths(&E, NULL, one, 1, true, lid);
    i = finish(&E, &L, r, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    CHECK_INT(s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", NULL), nth0 + 1);
    cc_mutex_lock(&S.mu);
    S.relay_runtime = true;
    cc_mutex_unlock(&S.mu);
    i = finish(&E, &L, cc_chat_list_sync(E.c), 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    nth = s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", NULL);
    rr = cc_send_retry(E.c, "r1", lid);
    i = finish(&E, &L, rr, 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", NULL), nth);
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "\"key\":\"att/k") && !has(S.last_post, "thumbnail_key"));
    S.relay_runtime = false;
    cc_mutex_unlock(&S.mu);
    env_down(&E);
    /* 运行模式不知道：附件不传（不知道要不要加密，见 test_attach_runtime_gate） */
    s_reset();
    cc_mutex_lock(&S.mu);
    S.no_runtime = true;
    cc_mutex_unlock(&S.mu);
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK_INT((int)send_paths(&E, NULL, one, 1, false, lid), 0);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/signature"), 0);
    env_down(&E);
}

/* 语音 / 视频元数据（022 T095，cc_media_set_probe）：平台层的回调给出时长与视频宽高，视频在主文件之前传首帧缩略图；
 * 回调失败时不带时长 / 缩略图照样发；没设置回调时不调用（见上面的用例：不带 duration_ms） */
static int g_probe_calls, g_thumb_calls, g_probe_fail, g_thumb_fail;
static int g_thumb_bad; /* 回调“成功”但产物不合格：1 没写文件，2 空文件，3 超过缩略图上限 */
static int t095_probe(void *user, const char *path, cc_media_info *out) {
    (void)user;
    g_probe_calls++;
    if (g_probe_fail) return -1;
    bool video = strstr(path, ".mp4") != NULL;
    out->duration_ms = video ? 4321 : 2500;
    out->width = video ? 640 : 0;
    out->height = video ? 360 : 0;
    return 0;
}
static int t095_thumb(void *user, const char *path, const char *dst, uint64_t *size) {
    (void)user;
    (void)path;
    g_thumb_calls++;
    if (g_thumb_fail) return -1;
    if (g_thumb_bad == 1) {
        *size = 22;
        return 0;
    }
    FILE *f = fopen(dst, "wb");
    if (!f) return -1;
    static const unsigned char jpg[] = { 0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0, 0xFF, 0xD9 };
    if (g_thumb_bad == 2) {
        fclose(f);
        *size = 0;
        return 0;
    }
    if (g_thumb_bad == 3) {
        static unsigned char big[(1 << 20) + 16];
        memset(big, 0x55, sizeof big);
        fwrite(big, 1, sizeof big, f);
        fclose(f);
        *size = sizeof big;
        return 0;
    }
    fwrite(jpg, 1, sizeof jpg, f);
    fclose(f);
    *size = sizeof jpg;
    return 0;
}
void test_attach_media_probe(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    char vid[1100], voice[1100], b[700];
    write_file("clip.mp4", 6000, 5, vid, sizeof vid);
    write_file("voice-1.m4a", 3000, 6, voice, sizeof voice);
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    g_probe_calls = g_thumb_calls = g_probe_fail = g_thumb_fail = g_thumb_bad = 0;
    cc_media_set_probe(E.c, t095_probe, t095_thumb, NULL);
    char lid[CC_SEND_LOCAL_ID_LEN];
    const char *one[1] = { vid };
    int i = finish(&E, &L, send_paths(&E, NULL, one, 1, false, lid), 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(g_probe_calls, 1);
    CHECK_INT(g_thumb_calls, 1);
    int ti = -1, mi = -1;
    CHECK_INT(s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", &ti), 1);
    CHECK_INT(s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"attachment\"", &mi), 1);
    CHECK(ti >= 0 && mi > ti);
    s_body_at(ti, b, sizeof b);
    CHECK(has(b, "\"part_type\":\"image\"") && has(b, "\"filename\":\"thumbnail.jpg\""));
    s_body_at(mi, b, sizeof b);
    CHECK(has(b, "\"part_type\":\"video\""));
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "\"type\":\"video\""));
    CHECK(has(S.last_post, "\"thumbnail_key\":\"att/k1\""));
    CHECK(has(S.last_post, "\"duration_ms\":4321"));
    CHECK(has(S.last_post, "\"width\":640") && has(S.last_post, "\"height\":360"));
    cc_mutex_unlock(&S.mu);
    /* 语音：带时长、不传缩略图、mime audio/mp4 */
    const char *vo[1] = { voice };
    i = finish(&E, &L, send_paths(&E, NULL, vo, 1, false, lid), 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(g_thumb_calls, 1);
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "\"type\":\"audio\"") && has(S.last_post, "\"mime\":\"audio/mp4\""));
    CHECK(has(S.last_post, "\"duration_ms\":2500"));
    CHECK(!has(S.last_post, "thumbnail_key") && !has(S.last_post, "\"width\""));
    cc_mutex_unlock(&S.mu);
    /* 回调失败：照发，不带时长与缩略图 */
    g_probe_fail = g_thumb_fail = 1;
    int nth = s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", NULL);
    i = finish(&E, &L, send_paths(&E, NULL, one, 1, false, lid), 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", NULL), nth);
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "\"type\":\"video\"") && !has(S.last_post, "duration_ms") && !has(S.last_post, "thumbnail_key"));
    cc_mutex_unlock(&S.mu);
    /* 回调返回成功但产物不合格（没写文件、空文件、超过缩略图上限）：删掉残留，不带缩略图照发（L6） */
    g_probe_fail = g_thumb_fail = 0;
    for (g_thumb_bad = 1; g_thumb_bad <= 3; g_thumb_bad++) {
        int nt = s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", NULL);
        int tc2 = g_thumb_calls;
        i = finish(&E, &L, send_paths(&E, NULL, one, 1, false, lid), 15000);
        CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
        CHECK_INT(g_thumb_calls, tc2 + 1);
        CHECK_INT(s_count_body("POST", "/rooms/r1/messages/attachments/signature", "\"purpose\":\"thumbnail\"", NULL), nt);
        cc_mutex_lock(&S.mu);
        CHECK(has(S.last_post, "\"type\":\"video\"") && !has(S.last_post, "thumbnail_key"));
        cc_mutex_unlock(&S.mu);
    }
    g_thumb_bad = 0;
    /* 运行模式不允许缩略图（relay_only）：视频不生成缩略图，时长照带 */
    g_probe_fail = g_thumb_fail = 0;
    cc_mutex_lock(&S.mu);
    S.relay_runtime = true;
    cc_mutex_unlock(&S.mu);
    i = finish(&E, &L, cc_chat_list_sync(E.c), 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    int tc = g_thumb_calls;
    i = finish(&E, &L, send_paths(&E, NULL, one, 1, false, lid), 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(g_thumb_calls, tc);
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "\"duration_ms\":4321") && !has(S.last_post, "thumbnail_key"));
    S.relay_runtime = false;
    cc_mutex_unlock(&S.mu);
    env_down(&E);
}

static bool relogin_with_policy(env *E, elog *L, const char *policy) {
    cc_mutex_lock(&S.mu);
    snprintf(S.policy, sizeof S.policy, "%s", policy);
    cc_mutex_unlock(&S.mu);
    return login_as(E, L, "bob") && login(E, L);
}

/* 策略：mime_by_part_type 预检（不在名单里的本地失败、不上传；没有 mime 的照发）；audio_only 三个开关 */
void test_attach_policy_rules(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    char pdf[1100], txt[1100], odd[1100], mp3[1100], mp3b[1100];
    write_file("a.pdf", 3000, 1, pdf, sizeof pdf);
    write_file("a.txt", 3000, 2, txt, sizeof txt);
    write_file("a.qqq", 3000, 3, odd, sizeof odd);
    write_file("v.mp3", 3000, 4, mp3, sizeof mp3);
    write_file("w.mp3", 3000, 5, mp3b, sizeof mp3b);
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    char lid[CC_SEND_LOCAL_ID_LEN], b[700];
    if (!relogin_with_policy(&E, &L,
                             "{\"max_attachments_per_message\":10,\"mime_by_part_type\":{\"image\":[\"image/jpeg\"],"
                             "\"audio\":[\"audio/mpeg\"],\"file\":[\" TEXT/Plain \"]},"
                             "\"audio_only\":{\"enabled\":false,\"force_single_attachment\":true,\"allow_text\":false}}")) {
        env_down(&E);
        return;
    }
    /* 提交时策略还没取到（按默认把带正文的语音定为 file），取到后 audio_only.enabled=false → 改回 audio */
    const char *au[1] = { mp3 };
    cc_req r = send_paths(&E, "hola", au, 1, false, lid);
    int i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK(has(b, "\"part_type\":\"audio\""));
    CHECK(has(b, "\"content_type\":\"audio/mpeg\""));
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "\"type\":\"audio\""));
    cc_mutex_unlock(&S.mu);
    /* pdf 不在 file 名单：本地失败，不签名 */
    int signs = s_count("POST", "/rooms/r1/messages/attachments/signature");
    const char *two[2] = { txt, pdf };
    r = send_paths(&E, NULL, two, 2, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) {
        CHECK(has(L.ev[i].payload, "\"reason\":\"mime_not_allowed\""));
        CHECK(has(L.ev[i].payload, "\"file_index\":1"));
    }
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/signature"), signs);
    /* 名单比较去空白、不分大小写；没有 mime 的（扩展名不认识）照发 */
    const char *ok2[2] = { txt, odd };
    r = send_paths(&E, NULL, ok2, 2, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    /* audio_only 允许正文、要求单个 */
    if (!relogin_with_policy(&E, &L, "{\"audio_only\":{\"enabled\":true,\"force_single_attachment\":true,"
                                     "\"allow_text\":true}}")) {
        env_down(&E);
        return;
    }
    r = send_paths(&E, "hola", au, 1, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK(has(b, "\"part_type\":\"audio\""));
    const char *aa[2] = { mp3, mp3b };
    r = send_paths(&E, NULL, aa, 2, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK(has(b, "\"part_type\":\"file\""));
    CHECK(!has(b, "content_type"));
    /* 没给 audio_only：默认（单个、不许正文） */
    if (!relogin_with_policy(&E, &L, "{\"max_attachments_per_message\":10}")) {
        env_down(&E);
        return;
    }
    r = send_paths(&E, "hola", au, 1, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK(has(b, "\"part_type\":\"file\""));
    r = send_paths(&E, NULL, au, 1, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    s_body("POST", "/rooms/r1/messages/attachments/signature", b, sizeof b);
    CHECK(has(b, "\"part_type\":\"audio\""));
    /* 某类型缺键：该类型带 mime 的一律不收（同服务端 serde default 空表） */
    if (!relogin_with_policy(&E, &L, "{\"mime_by_part_type\":{\"image\":[\"image/png\"]}}")) {
        env_down(&E);
        return;
    }
    const char *t1[1] = { txt };
    r = send_paths(&E, NULL, t1, 1, false, lid);
    i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) CHECK(has(L.ev[i].payload, "\"reason\":\"mime_not_allowed\""));
    env_down(&E);
}

/* 持久化：上传待发行写进账号数据；重启后恢复成 FAILED（时间线、会话列表行），重发从头上传、成功；文件不在了重发以
 * file_missing 失败、仍可丢弃；丢弃后再重启不再出现 */
void test_attach_restore(void) {
    cc_at_stats st0;
    fresh();
    s_reset();
    testsrv_blob_reset();
    char p1[1100], p2[1100];
    write_file("keep.pdf", 6000, 11, p1, sizeof p1);
    write_file("gone.zip", 3 * 1024 * 1024, 12, p2, sizeof p2);
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L) || !open_room(&E, &L)) {
        env_down(&E);
        return;
    }
    cc_mutex_lock(&S.mu);
    S.sign_status = 500;
    S.sign_code = 50001;
    cc_mutex_unlock(&S.mu);
    const char *a1[1] = { p1 };
    char lid1[CC_SEND_LOCAL_ID_LEN], lid2[CC_SEND_LOCAL_ID_LEN];
    /* 说明文字带译前原文（发送前翻译）：失败的待发行、重启恢复、重发都沿用 */
    cc_send_files_in fin;
    memset(&fin, 0, sizeof fin);
    fin.text = "con texto";
    fin.original_text = " 带原文的说明 ";
    fin.paths = a1;
    fin.count = 1;
    cc_req r = cc_send_files(E.c, "r1", &fin, lid1, sizeof lid1);
    int i = finish(&E, &L, r, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    WAIT(E.c, &L, tl_row(E.c, lid1).delivery == CC_DELIVERY_FAILED, 3000);
    /* 第二条上传途中“退出”（慢速 PUT，销毁核心） */
    cc_mutex_lock(&S.mu);
    S.sign_status = 0;
    cc_mutex_unlock(&S.mu);
    put_restart(&E, 200); /* 3 MiB 要 9 秒以上：“退出”前一定还在传（进度事件可能到传完才来，不拿它当时机） */
    const char *a2[1] = { p2 };
    r = send_paths(&E, NULL, a2, 1, true, lid2);
    WAIT(E.c, &L, tl_row(E.c, lid2).delivery == CC_DELIVERY_SENDING, 3000);
    /* 后台线程把 SENDING 写进账号数据（异步：等它真的写进去再“退出”） */
    WAIT(E.c, &L, db_has(E.c, lid2), 5000);
    CHECK(db_has(E.c, lid2));
    upload_stats(&E, &st0);
    CHECK_INT(st0.uploads, 1);
    /* 不是本模块写的待发行（没有 _upload、也没有 _send）：重启后不当上传恢复 */
    char lid3[64];
    snprintf(lid3, sizeof lid3, "local-%s", "0f1e2d3c-4b5a-4978-8a6b-5c4d3e2f1a0b");
    {
        char row[1600], esc[1200]; /* Windows 路径里的反斜杠要转义 */
        size_t o = 0;
        for (const char *q = p1; *q && o + 2 < sizeof esc; q++) {
            if (*q == '\\' || *q == '"') esc[o++] = '\\';
            esc[o++] = *q;
        }
        esc[o] = 0;
        snprintf(row, sizeof row,
                 "{\"id\":\"%s\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"created_at\":\"2026-12-08T10:00:00Z\","
                 "\"parts\":[{\"part_type\":\"file\",\"attachment\":{\"key\":\"\",\"name\":\"x.zip\","
                 "\"local_path\":\"%s\",\"size\":10}}]}",
                 lid3, esc);
        CHECK_INT(cc_db_msg_put_pending(cc_core_test_db(E.c), "r1", lid3, CC_DB_SENDING, row), 0);
    }
    env_down(&E);
    testsrv_put_slow_ms = 0;
    /* 重启 */
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    cc_at_stats st;
    upload_stats(&E, &st);
    CHECK_INT(st.failed_uploads, 2); /* lid3 不算 */
    CHECK_INT(st.uploads, 0);
    {
        cc_db_msg m;
        memset(&m, 0, sizeof m);
        CHECK_INT(cc_db_msg_get(cc_core_test_db(E.c), "r1", lid2, &m), 0);
        CHECK_INT(m.state, CC_DB_FAILED); /* 上次停在上传中：账号数据里也改成失败 */
        cc_db_msg_clear(&m);
        memset(&m, 0, sizeof m);
        CHECK_INT(cc_db_msg_get(cc_core_test_db(E.c), "r1", lid3, &m), 0);
        CHECK_INT(m.state, CC_DB_SENDING); /* 别人的行不动 */
        cc_db_msg_clear(&m);
        const char *ids[1] = { lid3 };
        CHECK_INT(cc_db_msgs_apply(cc_core_test_db(E.c), "r1", NULL, 0, ids, 1, -1), 0);
    }
    rowinfo ri = row_of(E.c);
    CHECK_INT(ri.delivery, CC_DELIVERY_FAILED);
    if (!open_room(&E, &L)) {
        env_down(&E);
        return;
    }
    tlrow t1 = tl_row(E.c, lid1), t2 = tl_row(E.c, lid2);
    CHECK(t1.found && t2.found);
    CHECK_INT(t1.delivery, CC_DELIVERY_FAILED);
    CHECK_INT(t2.delivery, CC_DELIVERY_FAILED); /* 上次停在上传中 */
    CHECK_STR(t1.local_path, p1);
    CHECK_STR(t1.key, "");
    CHECK_INT((int)t1.nparts, 2); /* 正文 + 附件 */
    {
        const cc_timeline_view *v = cc_timeline_acquire(E.c, "r1");
        bool got = false;
        for (size_t k = 0; v && k < v->count; k++)
            if (v->items[k].msg.id && !strcmp(v->items[k].msg.id, lid1))
                got = v->items[k].msg.original_text && !strcmp(v->items[k].msg.original_text, "带原文的说明");
        cc_timeline_release(v);
        CHECK(got); /* 重启恢复的待发行行仍带原文 */
    }
    CHECK_STR(t2.local_path, p2);
    /* 文件不在了：重发以 file_missing 失败，仍是 FAILED */
    CHECK_INT(cc_path_remove(p2), 0);
    int signs = s_count("POST", "/rooms/r1/messages/attachments/signature");
    cc_req rr = cc_send_retry(E.c, "r1", lid2);
    i = finish(&E, &L, rr, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    if (i >= 0) {
        CHECK(has(L.ev[i].payload, "\"reason\":\"file_missing\""));
        CHECK(has(L.ev[i].payload, "\"file_index\":0"));
    }
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/signature"), signs);
    WAIT(E.c, &L, tl_row(E.c, lid2).delivery == CC_DELIVERY_FAILED, 3000);
    CHECK_INT(tl_row(E.c, lid2).delivery, CC_DELIVERY_FAILED);
    /* 文件还在的：重发从头上传，带原来的正文，成功 */
    rr = cc_send_retry(E.c, "r1", lid1);
    i = finish(&E, &L, rr, 10000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    cc_mutex_lock(&S.mu);
    CHECK(has(S.last_post, "con texto"));
    CHECK(has(S.last_post, "\"original_text\":\"带原文的说明\""));
    CHECK(has(S.last_post, "\"name\":\"keep.pdf\""));
    cc_mutex_unlock(&S.mu);
    WAIT(E.c, &L, tl_row(E.c, lid1).delivery == CC_DELIVERY_SENT, 3000);
    CHECK_INT(tl_row(E.c, lid1).delivery, CC_DELIVERY_SENT);
    /* 丢弃文件不在的那条 */
    cc_req d = cc_send_discard(E.c, "r1", lid2);
    i = finish(&E, &L, d, 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    WAIT(E.c, &L, !tl_row(E.c, lid2).found, 3000);
    CHECK(!tl_row(E.c, lid2).found);
    idle(E.c, &L, 100);
    env_down(&E);
    /* 再重启：都不在了（发出的那条已由发送管线确认，丢弃的那条已删） */
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    upload_stats(&E, &st);
    CHECK_INT(st.failed_uploads + st.uploads, 0);
    if (open_room(&E, &L)) {
        CHECK(!tl_row(E.c, lid2).found);
        tlrow t = tl_row(E.c, lid1);
        CHECK(!t.found || t.delivery == CC_DELIVERY_SENT);
    }
    env_down(&E);
}

/* 运行模式门禁（同 iOS / 服务端）：加密运行模式文字与附件都不发（桌面端没有端到端加密，不降级明文）；模式不知道时附件
 * 不先传明文文件、文字照发；重传在上传前再核对，一个文件也不传；恢复明文后重发成功。 */
void test_attach_runtime_gate(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    char p1[1100];
    write_file("doc.txt", 3000, 7, p1, sizeof p1);
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    CHECK_INT(cc_send_check(E.c, "r1", false), CC_SEND_DENY_NO_SESSION); /* 未登录 */
    if (!login(&E, &L) || !open_room(&E, &L)) {
        env_down(&E);
        return;
    }
    CHECK_INT(cc_send_check(E.c, "r1", true), CC_SEND_OK);
    CHECK_INT(cc_send_check(E.c, "r1", false), CC_SEND_OK);
    CHECK_INT(cc_send_check(E.c, "bad id", false), CC_SEND_DENY_NO_SESSION);
    CHECK_INT(cc_send_check(NULL, "r1", false), CC_SEND_DENY_NO_SESSION);
    /* 持久化 + 明文时先留一条提交失败的附件待发行 */
    cc_mutex_lock(&S.mu);
    S.commit_fail = S.commits + 1;
    cc_mutex_unlock(&S.mu);
    const char *one[1] = { p1 };
    char lid[CC_SEND_LOCAL_ID_LEN], lid2[CC_SEND_LOCAL_ID_LEN];
    int i = finish(&E, &L, send_paths(&E, NULL, one, 1, true, lid), 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
    /* 运行模式变成不知道：附件与文字都拒绝（FR-027） */
    cc_mutex_lock(&S.mu);
    S.no_runtime = true;
    cc_mutex_unlock(&S.mu);
    i = finish(&E, &L, cc_chat_list_sync(E.c), 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(cc_send_check(E.c, "r1", true), CC_SEND_DENY_MODE_UNKNOWN);
    CHECK_INT(cc_send_check(E.c, "r1", false), CC_SEND_DENY_MODE_UNKNOWN);
    CHECK_INT((int)send_paths(&E, NULL, one, 1, true, lid2), 0);
    int nsig = s_count("POST", "/rooms/r1/messages/attachments/signature");
    /* 重传、文字、转发、编辑：入口就拒绝（返回 0），不签名、不发请求（上传前那道核对只防提交后模式变化的竞态） */
    int nposts0 = s_count("POST", "/rooms/r1/messages");
    CHECK_INT((int)cc_send_retry(E.c, "r1", lid), 0);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/signature"), nsig);
    cc_send_in tx;
    memset(&tx, 0, sizeof tx);
    tx.text = "hola";
    CHECK_INT((int)cc_send_message(E.c, "r1", &tx, lid2, sizeof lid2), 0);
    CHECK_INT((int)cc_send_forward(E.c, "r1", "m1", "r1", lid2, sizeof lid2), 0);
    CHECK_INT((int)cc_msg_edit(E.c, "r1", "m1", "editado"), 0);
    idle(E.c, &L, 100);
    CHECK_INT(s_count("POST", "/rooms/r1/messages"), nposts0);
    /* 加密运行模式：都拒绝 */
    cc_mutex_lock(&S.mu);
    S.no_runtime = false;
    S.e2ee_runtime = true;
    cc_mutex_unlock(&S.mu);
    i = finish(&E, &L, cc_chat_list_sync(E.c), 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(cc_send_check(E.c, "r1", false), CC_SEND_DENY_E2EE);
    CHECK_INT(cc_send_check(E.c, "r1", true), CC_SEND_DENY_E2EE);
    int nposts = s_count("POST", "/rooms/r1/messages");
    CHECK_INT((int)cc_send_message(E.c, "r1", &tx, lid2, sizeof lid2), 0);
    CHECK_INT((int)cc_send_forward(E.c, "r1", "m1", "r1", lid2, sizeof lid2), 0);
    CHECK_INT((int)send_paths(&E, NULL, one, 1, true, lid2), 0);
    CHECK_INT((int)cc_send_retry(E.c, "r1", lid), 0);
    CHECK_INT((int)cc_msg_edit(E.c, "r1", "m1", "editado"), 0);
    CHECK_INT(s_count("POST", "/rooms/r1/messages"), nposts);
    /* 丢弃不受限 */
    /* 恢复明文：重发成功 */
    cc_mutex_lock(&S.mu);
    S.e2ee_runtime = false;
    S.commit_fail = 0;
    cc_mutex_unlock(&S.mu);
    i = finish(&E, &L, cc_chat_list_sync(E.c), 5000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(cc_send_check(E.c, "r1", true), CC_SEND_OK);
    int ncommit = s_count("POST", "/rooms/r1/messages/attachments/commit");
    i = finish(&E, &L, cc_send_retry(E.c, "r1", lid), 15000);
    CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
    CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/commit"), ncommit + 1); /* 已传过：只补提交 */

    /* 回归（932899a92 复核中危 1）：上传完成到交给发送之间运行模式变成加密 / 不知道：不能连附件带气泡一起丢——
     * 发送建 FAILED 待发行，模式恢复后可重发（已上传的不再上传） */
    for (int unknown = 0; unknown < 2; unknown++) {
        cc_mutex_lock(&S.mu);
        S.commit_delay = 600;
        cc_mutex_unlock(&S.mu);
        int c0 = s_count("POST", "/rooms/r1/messages/attachments/commit");
        int from = L.n;
        cc_req sr = send_paths(&E, NULL, one, 1, true, lid2);
        CHECK(sr != 0);
        WAIT(E.c, &L, s_count("POST", "/rooms/r1/messages/attachments/commit") > c0, 8000); /* 提交在途 */
        cc_mutex_lock(&S.mu);
        if (unknown) S.no_runtime = true;
        else S.e2ee_runtime = true;
        cc_mutex_unlock(&S.mu);
        i = finish(&E, &L, cc_chat_list_sync(E.c), 5000);
        CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
        CHECK_INT(cc_send_check(E.c, "r1", true), unknown ? CC_SEND_DENY_MODE_UNKNOWN : CC_SEND_DENY_E2EE);
        int posts = s_count("POST", "/rooms/r1/messages");
        i = finish(&E, &L, sr, 8000);
        CHECK(i >= 0 && L.ev[i].kind == CC_EV_FAILED);
        CHECK(efind(&L, CC_EV_SEND_STATE, 0, "\"state\":\"failed\"", from) >= 0);
        CHECK_INT(s_count("POST", "/rooms/r1/messages"), posts); /* 没发 */
        cc_mutex_lock(&S.mu);
        S.commit_delay = 0;
        S.no_runtime = false;
        S.e2ee_runtime = false;
        cc_mutex_unlock(&S.mu);
        i = finish(&E, &L, cc_chat_list_sync(E.c), 5000);
        CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
        int c1 = s_count("POST", "/rooms/r1/messages/attachments/commit");
        i = finish(&E, &L, cc_send_retry(E.c, "r1", lid2), 15000);
        CHECK(i >= 0 && L.ev[i].kind == CC_EV_DONE);
        CHECK_INT(s_count("POST", "/rooms/r1/messages"), posts + 1);
        CHECK_INT(s_count("POST", "/rooms/r1/messages/attachments/commit"), c1); /* 不重新上传 */
    }
    env_down(&E);
}

/* 后台（自动）下载未结束的总量上限 CC_AT_BG_QUEUE_MAX：服务端把每个连接都卡住时，进行中 + 排队的合计到上限后
 * cc_at_download_ex(background) 返回 0；手动下载不受这个上限影响；取消后台下载后又能排 */
uint64_t cc_core_test_session(cc_core *c);
void test_attach_bg_queue_cap(void) {
    fresh();
    s_reset();
    testsrv_blob_reset();
    size_t n = 64 * 1024;
    blob_init(n);
    testsrv_blob_stall_ms = 60000;   /* 每个连接发到一半就卡住，直到服务端停掉或下载被取消 */
    testsrv_blob_cut = n - 2;
    testsrv_blob_cut_times = 100000;
    env E;
    static elog L;
    L.n = 0;
    if (!env_up(&E)) return;
    if (!login(&E, &L)) {
        env_down(&E);
        return;
    }
    struct cc_at *at = cc_core_test_at(E.c);
    uint64_t sess = cc_core_test_session(E.c);
    CHECK(sess != 0);
    int accepted = 0, rejected = 0;
    for (int i = 0; i < CC_AT_BG_QUEUE_MAX + 10; i++) {
        char key[32], name[32];
        snprintf(key, sizeof key, "att/bg%03d", i);
        snprintf(name, sizeof name, "bg%03d.bin", i);
        cc_download_in in = { "r1", key, name, n, NULL };
        if (cc_at_download_ex(at, &in, sess, true)) accepted++;
        else rejected++;
    }
    CHECK_INT(accepted, CC_AT_BG_QUEUE_MAX);
    CHECK_INT(rejected, 10);
    /* 手动下载不占后台名额 */
    cc_download_in man = { "r1", "att/manual", "manual.bin", n, NULL };
    CHECK(cc_at_download_ex(at, &man, sess, false) != 0);
    /* 取消全部后台下载后名额释放 */
    CHECK(cc_at_cancel_all_background(at) >= CC_AT_BG_QUEUE_MAX);
    cc_download_in again = { "r1", "att/again", "again.bin", n, NULL };
    CHECK(cc_at_download_ex(at, &again, sess, true) != 0);
    cc_at_cancel_all_background(at);
    blob_stop(&E);
    env_down(&E);
}
