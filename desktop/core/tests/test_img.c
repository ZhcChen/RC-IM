/* 图片管线核心部分（022 T092）：经核心 + 环回假服务端驱动。覆盖缓存键校验、下载与后台解码、磁盘缓存命中与持久化、
 * 404 / 没有头像 / 服务端失败 / 解不出来 / 不支持、签名过期重签与签名缓存、并发合并、取消、LRU 淘汰与对账、头像过期、
 * 账号隔离与手动退出清理、没有解码器与只下载文件。
 * 解码器用假实现（读文本 "IMG <宽> <高>"，"BAD" 判损坏，"UNSUP" 判不支持），平台解码器另在 ui_tests 测。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../include/chatly_core.h"
#include "../src/db.h"
#include "../src/fileio.h"
#include "../src/img.h"
#include "../src/thread.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

struct cc_img *cc_core_test_img(cc_core *c);

/* ---------------------------------------------------------------- 假服务端 */

static struct {
    cc_mutex mu;
    bool inited;
    int port;
    int sig_issue;    /* 下一次签发的签名号 */
    int sig_min;      /* 对象存储只认 >= 它的签名（更小的回 403，模拟过期） */
    int sign_status;  /* 非 0：换签名接口回这个状态 */
    int obj_delay_ms;
    int obj_size;     /* 对象正文补齐到这么多字节 */
    int obj_status;   /* 非 0：对象存储回这个状态 */
    int signs, gets;
    char last_sign[512];
} S;

static void s_reset(void) {
    if (!S.inited) cc_mutex_init(&S.mu);
    S.inited = true;
    cc_mutex_lock(&S.mu);
    S.sig_issue = 1;
    S.sig_min = 0;
    S.sign_status = 0;
    S.obj_delay_ms = 0;
    S.obj_size = 64;
    S.obj_status = 0;
    S.signs = S.gets = 0;
    S.last_sign[0] = 0;
    cc_mutex_unlock(&S.mu);
}

#define S_SET(f, v)             \
    do {                        \
        cc_mutex_lock(&S.mu);   \
        S.f = (v);              \
        cc_mutex_unlock(&S.mu); \
    } while (0)

static int s_get(const int *f) {
    cc_mutex_lock(&S.mu);
    int v = *f;
    cc_mutex_unlock(&S.mu);
    return v;
}

static bool qget(const char *path, const char *key, char *out, size_t cap) {
    const char *q = strchr(path, '?');
    size_t kl = strlen(key);
    while (q) {
        q++;
        if (strncmp(q, key, kl) == 0 && q[kl] == '=') {
            const char *v = q + kl + 1, *e = strchr(v, '&');
            size_t n = e ? (size_t)(e - v) : strlen(v);
            if (n >= cap) n = cap - 1;
            memcpy(out, v, n);
            out[n] = 0;
            return true;
        }
        q = strchr(q, '&');
    }
    return false;
}

/* 对象名 → 正文：名字里含 "bad" 为 "BAD"，含 "unsup" 为 "UNSUP"，否则 "IMG 40 20"；补空格到 obj_size 字节 */
static void obj_body(const char *name, char *out, size_t cap, int size) {
    const char *t = strstr(name, "bad") ? "BAD" : strstr(name, "unsup") ? "UNSUP" : "IMG 40 20";
    int n = snprintf(out, cap, "%s", t);
    while (n < size && (size_t)n + 1 < cap) out[n++] = ' ';
    out[n] = 0;
}

static void srv(void *user, const char *method, const char *path, const char *head, const char *body, testsrv_reply *out) {
    (void)user;
    (void)head;
    if (strcmp(method, "POST") == 0 && strcmp(path, "/auth/login") == 0) {
        const char *uid = strstr(body, "\"bob\"") ? "u3" : "u1";
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A1\",\"refresh_token\":\"R1\",\"device_id\":\"d1\",\"user\":{\"id\":\"%s\",\"username\":\"x\"}}", uid);
        return;
    }
    cc_mutex_lock(&S.mu);
    bool sign_user = strncmp(path, "/users/", 7) == 0 && strstr(path, "/avatar/url?");
    bool sign_room = strncmp(path, "/rooms/", 7) == 0 && strstr(path, "/avatar/url?");
    bool sign_att = strncmp(path, "/rooms/", 7) == 0 && strstr(path, "/messages/attachments/download?");
    if (strcmp(method, "GET") == 0 && (sign_user || sign_room || sign_att)) {
        S.signs++;
        snprintf(S.last_sign, sizeof S.last_sign, "%s", path);
        if (S.sign_status) {
            out->status = S.sign_status;
            snprintf(out->body, sizeof out->body, "{\"message\":\"boom\"}");
        } else if (strstr(path, "/users/nobody/")) {
            out->status = 200; /* 没设头像：handlers/user.rs 回 success=false、没有 download_url */
            snprintf(out->body, sizeof out->body, "{\"success\":false,\"message\":\"no avatar\"}");
        } else {
            char name[256] = "";
            const char *id = path + 7, *slash = strchr(id, '/');
            char key[200] = "";
            if (sign_att) qget(path, "key", key, sizeof key);
            snprintf(name, sizeof name, "%s-%.*s-%s", sign_user ? "u" : "r", (int)(slash - id), id, key);
            for (char *p = name; *p; p++)
                if (*p == '%' || *p == '/' || *p == '.') *p = '_';
            out->status = 200;
            snprintf(out->body, sizeof out->body,
                     "{\"success\":true,\"message\":\"ok\",\"download_url\":\"http://127.0.0.1:%d/obj/%s?sig=%d\"}", S.port, name,
                     S.sig_issue++);
        }
        cc_mutex_unlock(&S.mu);
        return;
    }
    if (strcmp(method, "GET") == 0 && strncmp(path, "/link-previews/image?", 21) == 0) {
        S.signs++;
        snprintf(S.last_sign, sizeof S.last_sign, "%s", path);
        char key[200] = "", name[200];
        qget(path, "key", key, sizeof key);
        snprintf(name, sizeof name, "lp-%s", key);
        for (char *p = name; *p; p++)
            if (*p == '%' || *p == '/' || *p == '.') *p = '_';
        if (strstr(key, "nokey")) { /* 无效 key：服务端 400 */
            out->status = 400;
            snprintf(out->body, sizeof out->body, "{\"message\":\"invalid image key\"}");
        } else if (strstr(key, "gone")) {
            out->status = 404;
        } else if (strstr(key, "nolocation")) {
            out->status = 302; /* 没有 Location 的 302：失败 */
        } else {
            out->status = 302;
            snprintf(out->headers, sizeof out->headers, "Location: http://127.0.0.1:%d/obj/%s?sig=%d\r\n", S.port, name,
                     S.sig_issue++);
        }
        cc_mutex_unlock(&S.mu);
        return;
    }
    if (strcmp(method, "GET") == 0 && strncmp(path, "/obj/", 5) == 0) {
        S.gets++;
        char sig[16] = "0";
        qget(path, "sig", sig, sizeof sig);
        out->delay_ms = S.obj_delay_ms;
        if (S.obj_status) {
            out->status = S.obj_status;
        } else if (atoi(sig) < S.sig_min) {
            out->status = 403; /* COS：签名过期 */
            snprintf(out->body, sizeof out->body, "<Error><Code>AccessDenied</Code></Error>");
        } else if (strstr(path, "missing")) {
            out->status = 404;
        } else {
            out->status = 200;
            obj_body(path + 5, out->body, sizeof out->body, S.obj_size);
        }
        cc_mutex_unlock(&S.mu);
        return;
    }
    cc_mutex_unlock(&S.mu);
    out->status = 404;
}

/* ---------------------------------------------------------------- 假解码器 */

static cc_thread_id g_main;
static volatile int g_decoder_on_main;

/* 解码闸门：置 1 后下一次解码停在入口（置 2）直到测试置 3 放行（解码期间的缓存占用、退出登录） */
static volatile int g_gate;

static int gate_get(void) { return __atomic_load_n(&g_gate, __ATOMIC_ACQUIRE); }
static void gate_set(int v) { __atomic_store_n(&g_gate, v, __ATOMIC_RELEASE); }
static bool gate_wait(int v, int ms) {
    uint64_t end = cc_now_ms() + (uint64_t)ms;
    while (gate_get() != v && cc_now_ms() < end) cc_sleep_ms(2);
    return gate_get() == v;
}

static int fake_decode(void *user, const char *path, int max_px, cc_image_pixels *out) {
    (void)user;
    memset(out, 0, sizeof *out);
    if (cc_thread_is_self(g_main)) __atomic_store_n(&g_decoder_on_main, 1, __ATOMIC_RELEASE);
    int one = 1;
    if (__atomic_compare_exchange_n(&g_gate, &one, 2, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) gate_wait(3, 8000);
    char *data = NULL;
    size_t n = 0;
    if (cc_file_read_all(path, 1 << 20, &data, &n) != 0) return CC_IMAGE_FAILED;
    int w = 0, h = 0, st = CC_IMAGE_OK;
    if (strncmp(data, "BAD", 3) == 0) st = CC_IMAGE_CORRUPT;
    else if (strncmp(data, "UNSUP", 5) == 0) st = CC_IMAGE_UNSUPPORTED;
    else if (sscanf(data, "IMG %d %d", &w, &h) != 2 || w <= 0 || h <= 0) st = CC_IMAGE_CORRUPT;
    free(data);
    if (st) return st;
    if (max_px > 0 && (w > max_px || h > max_px)) {
        if (w >= h) {
            h = h * max_px / w;
            w = max_px;
        } else {
            w = w * max_px / h;
            h = max_px;
        }
        if (h < 1) h = 1;
        if (w < 1) w = 1;
    }
    out->rgba = malloc((size_t)w * h * 4);
    if (!out->rgba) return CC_IMAGE_FAILED;
    memset(out->rgba, 0x11, (size_t)w * h * 4);
    out->w = w;
    out->h = h;
    return CC_IMAGE_OK;
}

/* ---------------------------------------------------------------- 环境 */

typedef struct {
    cc_req reqs[8];
    size_t nreqs;
    int status;
    int32_t code;
    int w, h;
    bool has_rgba;
    char path[1024];
    char key[256];
} res;

typedef struct {
    testsrv *http;
    cc_core *c;
    char dir[1024];
    res r[64];
    int nr;
    int ready_events;
} env;

static void pump(env *e) {
    const cc_event *ev;
    size_t n = cc_events_poll(e->c, &ev);
    for (size_t i = 0; i < n; i++)
        if (ev[i].kind == CC_EV_IMAGE_READY) e->ready_events++;
    const cc_image_result *ir;
    size_t m = cc_image_poll(e->c, &ir);
    for (size_t i = 0; i < m && e->nr < 64; i++) {
        res *r = &e->r[e->nr++];
        memset(r, 0, sizeof *r);
        r->nreqs = ir[i].nreqs < 8 ? ir[i].nreqs : 8;
        memcpy(r->reqs, ir[i].reqs, r->nreqs * sizeof *r->reqs);
        r->status = ir[i].status;
        r->code = ir[i].code;
        r->w = ir[i].w;
        r->h = ir[i].h;
        r->has_rgba = ir[i].rgba != NULL;
        if (ir[i].rgba) CHECK(ir[i].rgba[0] == 0x11 && ir[i].rgba[(size_t)ir[i].w * ir[i].h * 4 - 1] == 0x11);
        snprintf(r->path, sizeof r->path, "%s", ir[i].path ? ir[i].path : "");
        snprintf(r->key, sizeof r->key, "%s", ir[i].key);
    }
}

static res *find_res(env *e, cc_req req) {
    for (int i = 0; i < e->nr; i++)
        for (size_t k = 0; k < e->r[i].nreqs; k++)
            if (e->r[i].reqs[k] == req) return &e->r[i];
    return NULL;
}

static res *wait_res(env *e, cc_req req, int ms) {
    if (!req) return NULL;
    uint64_t end = cc_now_ms() + (uint64_t)ms;
    for (;;) {
        pump(e);
        res *r = find_res(e, req);
        if (r || cc_now_ms() >= end) return r;
        cc_sleep_ms(3);
    }
}

static int wait_status(env *e, cc_req req) {
    res *r = wait_res(e, req, 8000);
    return r ? r->status : -100;
}

static bool done_ok(env *e, cc_req req) {
    uint64_t end = cc_now_ms() + 8000;
    for (;;) {
        const cc_event *ev;
        size_t n = cc_events_poll(e->c, &ev);
        for (size_t i = 0; i < n; i++) {
            if (ev[i].kind == CC_EV_IMAGE_READY) e->ready_events++;
            if (ev[i].req == req && (ev[i].kind == CC_EV_DONE || ev[i].kind == CC_EV_FAILED)) return ev[i].kind == CC_EV_DONE;
        }
        if (cc_now_ms() >= end) return false;
        cc_sleep_ms(3);
    }
}

static bool env_core(env *e, bool decoder) {
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    char base[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", S.port);
    cfg.api_base_url = base;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    cfg.data_dir = e->dir;
    e->c = cc_core_create(&cfg);
    CHECK(e->c != NULL);
    if (e->c && decoder) cc_image_set_decoder(e->c, fake_decode, NULL);
    e->nr = 0;
    return e->c != NULL;
}

static bool env_login(env *e, const char *who) { return done_ok(e, cc_auth_login(e->c, who, "pw")); }

static bool env_open(env *e, const char *name) {
    memset(e, 0, sizeof *e);
    g_main = cc_thread_self();
    __atomic_store_n(&g_decoder_on_main, 0, __ATOMIC_RELEASE);
    s_reset();
    snprintf(e->dir, sizeof e->dir, "%s" SEP ".." SEP "img-test-%s", t_fixtures_dir, name);
    cc_path_remove_tree(e->dir);
    CHECK_INT(cc_path_mkdirs(e->dir), 0);
    testsrv_handler = srv;
    testsrv_handler_user = NULL;
    e->http = testsrv_start(SRV_HTTP_FN, &S.port);
    CHECK(e->http != NULL);
    return e->http && env_core(e, true);
}

static void env_drop_core(env *e) {
    if (e->c) cc_core_destroy(e->c);
    e->c = NULL;
}

static void env_close(env *e) {
    env_drop_core(e);
    if (e->http) testsrv_stop(e->http, NULL);
    cc_path_remove_tree(e->dir);
}

static cc_img_stats stats(env *e) {
    cc_img_stats st;
    cc_img_test_stats(cc_core_test_img(e->c), &st);
    return st;
}

static cc_req req_avatar(env *e, const char *uid, const char *ver, int max_px) {
    cc_image_ref r = { CC_IMAGE_USER_AVATAR, uid, ver, max_px, 0 };
    return cc_image_request(e->c, &r);
}

static cc_req req_att(env *e, const char *room, const char *key, int max_px, uint32_t flags) {
    cc_image_ref r = { CC_IMAGE_ATTACHMENT, room, key, max_px, flags };
    return cc_image_request(e->c, &r);
}

/* 账号目录下的缓存文件路径（不依赖模块是否 attach） */
static void media_path(env *e, const char *acct, const char *base_key, char *out, size_t cap) {
    char tmp[1024];
    cc_img_test_path(cc_core_test_img(e->c), base_key, tmp, sizeof tmp); /* 当前账号的路径，取文件名 */
    const char *name = strrchr(tmp, SEP[0]);
    snprintf(out, cap, "%s" SEP "accounts" SEP "%s" SEP "media%s", e->dir, acct, name ? name : "/?");
}

static void media_dir(env *e, const char *acct, char *out, size_t cap) {
    snprintf(out, cap, "%s" SEP "accounts" SEP "%s" SEP "media", e->dir, acct);
}

/* ---------------------------------------------------------------- 用例 */

void test_img_key(void) {
    char k[256];
    cc_image_ref r = { CC_IMAGE_USER_AVATAR, "u2", "avatars/u2/a.png", 96, 0 };
    CHECK_INT(cc_image_key(&r, k, sizeof k), 0);
    CHECK_STR(k, "1:u2:avatars/u2/a.png@96");
    r.flags = CC_IMAGE_FILE_ONLY;
    r.max_px = 0;
    CHECK_INT(cc_image_key(&r, k, sizeof k), 0);
    CHECK_STR(k, "1:u2:avatars/u2/a.png@0#f");
    size_t base = 0;
    CHECK_INT(cc_img_key(&r, k, sizeof k, &base), 0);
    CHECK_INT(base, strlen("1:u2:avatars/u2/a.png"));
    /* 不合法：种类（5 是链接预览封面，6 起不认）、owner 字符（会拼进路径）、空版本、控制字符、负尺寸、未知 flag、放不下 */
    cc_image_ref bad[] = {
        { 0, "u2", "v", 0, 0 },        { 6, "u2", "v", 0, 0 },         { 1, "u/2", "v", 0, 0 }, { 1, "u.2", "v", 0, 0 },
        { 1, "", "v", 0, 0 },          { 1, NULL, "v", 0, 0 },         { 1, "u2", "", 0, 0 },   { 1, "u2", NULL, 0, 0 },
        { 1, "u2", "a\nb", 0, 0 },     { 1, "u2", "v", -1, 0 },        { 1, "u2", "v", 0, 8 },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK_INT(cc_image_key(&bad[i], k, sizeof k), CC_ERR_INVALID);
        CHECK_INT(cc_image_request(NULL, &bad[i]), 0);
    }
    char longv[1100];
    memset(longv, 'a', sizeof longv - 1);
    longv[sizeof longv - 1] = 0;
    cc_image_ref lr = { 1, "u2", longv, 0, 0 };
    CHECK_INT(cc_image_key(&lr, k, sizeof k), CC_ERR_INVALID);
    char small[8];
    CHECK_INT(cc_image_key(&r, small, sizeof small), CC_ERR_INVALID);
    CHECK_STR(small, "");
    /* 不同种类同 owner 同版本：键不同（磁盘不串） */
    cc_image_ref ra = { CC_IMAGE_ROOM_AVATAR, "u2", "avatars/u2/a.png", 96, 0 };
    CHECK_INT(cc_image_key(&ra, k, sizeof k), 0);
    CHECK_STR(k, "2:u2:avatars/u2/a.png@96");
}

void test_img_download_decode(void) {
    env e;
    if (!env_open(&e, "dl")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    cc_req a = req_avatar(&e, "u2", "avatars/u2/a.png", 16);
    CHECK(a != 0);
    res *r = wait_res(&e, a, 8000);
    CHECK(r != NULL);
    if (r) {
        CHECK_INT(r->status, CC_IMAGE_OK);
        CHECK_INT(r->w, 16); /* 40×20 缩到最长边 16 */
        CHECK_INT(r->h, 8);
        CHECK(r->has_rgba);
        CHECK_STR(r->key, "1:u2:avatars/u2/a.png@16");
        CHECK(cc_path_exists(r->path));
        char want[1024];
        media_path(&e, "u1", "1:u2:avatars/u2/a.png", want, sizeof want);
        CHECK_STR(r->path, want);
    }
    CHECK(!__atomic_load_n(&g_decoder_on_main, __ATOMIC_ACQUIRE)); /* 解码在图片线程上 */
    /* 结果先入队、出锁后才推 CC_EV_IMAGE_READY（核心不保证二者先后：界面靠事件或唤醒去 poll，先 poll 到结果不算错），
     * 所以这里等事件到达，不假定 wait_res 返回时已经计上 */
    for (uint64_t end = cc_now_ms() + 3000; e.ready_events < 1 && cc_now_ms() < end;) {
        pump(&e);
        cc_sleep_ms(3);
    }
    CHECK(e.ready_events >= 1);
    cc_mutex_lock(&S.mu);
    CHECK(strstr(S.last_sign, "/users/u2/avatar/url?expires_in_seconds=3600") != NULL);
    cc_mutex_unlock(&S.mu);
    cc_img_stats st = stats(&e);
    CHECK_INT(st.signs, 1);
    CHECK_INT(st.downloads, 1);
    CHECK_INT(st.entries, 1);
    /* 同一张、另一个尺寸：磁盘命中，不再换签名也不下载，只多解码一次 */
    cc_req b = req_avatar(&e, "u2", "avatars/u2/a.png", 0);
    r = wait_res(&e, b, 8000);
    CHECK(r && r->status == CC_IMAGE_OK && r->w == 40 && r->h == 20);
    st = stats(&e);
    CHECK_INT(st.signs, 1);
    CHECK_INT(st.downloads, 1);
    CHECK_INT(st.disk_hits, 1);
    CHECK_INT(st.decodes, 2);
    CHECK_INT(s_get(&S.gets), 1);
    /* 版本变了（换了头像）：另一个磁盘键，重新下载 */
    cc_req v2 = req_avatar(&e, "u2", "avatars/u2/b.png", 16);
    CHECK_INT(wait_status(&e, v2), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, 2);
    /* 群头像与附件的签名接口与有效期 */
    cc_image_ref rr = { CC_IMAGE_ROOM_AVATAR, "g1", "rooms/g1/x.png", 32, 0 };
    CHECK_INT(wait_status(&e, cc_image_request(e.c, &rr)), CC_IMAGE_OK);
    cc_mutex_lock(&S.mu);
    CHECK(strstr(S.last_sign, "/rooms/g1/avatar/url?expires_in_seconds=3600") != NULL);
    cc_mutex_unlock(&S.mu);
    cc_req at = req_att(&e, "r1", "rooms/r1/a b.jpg", 64, 0);
    CHECK_INT(wait_status(&e, at), CC_IMAGE_OK);
    cc_mutex_lock(&S.mu);
    CHECK(strstr(S.last_sign, "/rooms/r1/messages/attachments/download?key=rooms%2Fr1%2Fa%20b.jpg&expires_in_seconds=600") != NULL);
    cc_mutex_unlock(&S.mu);
    /* 只下载文件：有路径、没有像素，不解码 */
    int dec0 = stats(&e).decodes;
    cc_req fo = req_att(&e, "r1", "rooms/r1/a b.jpg", 0, CC_IMAGE_FILE_ONLY);
    r = wait_res(&e, fo, 8000);
    CHECK(r && r->status == CC_IMAGE_OK && !r->has_rgba && r->w == 0 && cc_path_exists(r->path));
    CHECK_INT(stats(&e).decodes, dec0);
    env_close(&e);
}

void test_img_failures(void) {
    env e;
    if (!env_open(&e, "fail")) {
        env_close(&e);
        return;
    }
    /* 没登录：账号缓存目录没打开 → FAILED，不发请求 */
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "v", 0)), CC_IMAGE_FAILED);
    CHECK_INT(s_get(&S.signs), 0);
    CHECK(env_login(&e, "alice"));
    /* 没设头像（success=false）→ NOT_FOUND，不下载 */
    CHECK_INT(wait_status(&e, req_avatar(&e, "nobody", "url:http://x/y.png", 0)), CC_IMAGE_NOT_FOUND);
    CHECK_INT(s_get(&S.gets), 0);
    /* 对象不存在（COS 404）→ NOT_FOUND */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "missing.jpg", 0, 0)), CC_IMAGE_NOT_FOUND);
    /* 签名接口 404（附件不存在 / 不可访问）→ NOT_FOUND；403（不是成员）→ NOT_FOUND；500 → FAILED 且带状态码 */
    S_SET(sign_status, 404);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k404", 0, 0)), CC_IMAGE_NOT_FOUND);
    S_SET(sign_status, 403);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k403", 0, 0)), CC_IMAGE_NOT_FOUND);
    S_SET(sign_status, 500);
    cc_req f5 = req_att(&e, "r1", "k500", 0, 0);
    res *r = wait_res(&e, f5, 8000);
    CHECK(r && r->status == CC_IMAGE_FAILED && r->code == 500);
    S_SET(sign_status, 0);
    CHECK_INT(stats(&e).entries, 0);
    /* 解不出来：CORRUPT，缓存文件随之删除；再请求会重新下载 */
    cc_req bad = req_att(&e, "r1", "bad.jpg", 0, 0);
    CHECK_INT(wait_status(&e, bad), CC_IMAGE_CORRUPT);
    CHECK_INT(stats(&e).entries, 0);
    char p[1024];
    media_path(&e, "u1", "3:r1:bad.jpg", p, sizeof p);
    CHECK(!cc_path_exists(p));
    int g0 = s_get(&S.gets);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "bad.jpg", 0, 0)), CC_IMAGE_CORRUPT);
    CHECK_INT(s_get(&S.gets), g0 + 1);
    /* 不支持的格式：UNSUPPORTED，文件保留（装上解码扩展后可用），再请求是磁盘命中 */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "unsup.heic", 0, 0)), CC_IMAGE_UNSUPPORTED);
    CHECK_INT(stats(&e).entries, 1);
    int g1 = s_get(&S.gets);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "unsup.heic", 0, 0)), CC_IMAGE_UNSUPPORTED);
    CHECK_INT(s_get(&S.gets), g1);
    env_close(&e);
}

void test_img_resign(void) {
    env e;
    if (!env_open(&e, "resign")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    /* 第一次拿到的签名已过期（对象存储回 403）：重新换一次签名再下 */
    S_SET(sig_min, 2);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k1", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(s_get(&S.signs), 2);
    CHECK_INT(s_get(&S.gets), 2);
    /* 重签后仍 403：只重签一次，FAILED（状态 403） */
    S_SET(sig_min, 1000);
    cc_req f = req_att(&e, "r1", "k2", 0, 0);
    res *r = wait_res(&e, f, 8000);
    CHECK(r && r->status == CC_IMAGE_FAILED && r->code == 403);
    CHECK_INT(s_get(&S.signs), 4);
    S_SET(sig_min, 0);
    /* 签名缓存：磁盘淘汰后再请求，本地有效期内复用地址（不再换签名） */
    cc_img_test_limits(cc_core_test_img(e.c), 100, -1, -1, 0); /* 64 字节一个：只放得下一个 */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k3", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k4", 0, 0)), CC_IMAGE_OK); /* 淘汰 k3 */
    CHECK_INT(stats(&e).entries, 1);
    int s0 = s_get(&S.signs), g0 = s_get(&S.gets);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k3", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(s_get(&S.signs), s0);
    CHECK_INT(s_get(&S.gets), g0 + 1);
    /* 缓存的地址在对象存储那边已过期：下载 403 → 丢掉缓存地址重换 */
    S_SET(sig_min, 1000);
    int floor = s_get(&S.sig_issue);
    S_SET(sig_min, floor); /* 之前签发的都过期，新签发的有效 */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k4", 0, 0)), CC_IMAGE_OK); /* k4 已被 k3 淘汰：用缓存的旧地址 → 403 → 重签 */
    CHECK_INT(s_get(&S.signs), s0 + 1);
    /* 本地有效期到了（测试设为 50 ms）：过期后重新换 */
    S_SET(sig_min, 0);
    cc_img_test_limits(cc_core_test_img(e.c), 100, 50, -1, 0);
    int s1 = s_get(&S.signs);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k5", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k6", 0, 0)), CC_IMAGE_OK); /* 淘汰 k5 */
    CHECK_INT(s_get(&S.signs), s1 + 2);
    cc_sleep_ms(150);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k5", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(s_get(&S.signs), s1 + 3);
    env_close(&e);
}

static cc_req req_lp(env *e, const char *room, const char *key, int max_px, uint32_t flags) {
    cc_image_ref r = { CC_IMAGE_LINK_PREVIEW, room, key, max_px, flags };
    return cc_image_request(e->c, &r);
}

/* 链接预览封面：GET /link-previews/image?key= 回 302 + Location，核心取 Location 下载（不跟随、对象存储不带令牌） */
void test_img_link_preview(void) {
    env e;
    if (!env_open(&e, "linkprev")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    cc_req a = req_lp(&e, "r1", "link_previews/ab/abc.jpg", 0, 0);
    res *r = wait_res(&e, a, 8000);
    CHECK(r && r->status == CC_IMAGE_OK && r->has_rgba && r->w == 40 && r->h == 20);
    cc_mutex_lock(&S.mu);
    CHECK(strstr(S.last_sign, "/link-previews/image?key=link_previews%2Fab%2Fabc.jpg") != NULL);
    CHECK(strstr(S.last_sign, "expires_in_seconds") == NULL); /* 这个接口没有 expires 参数 */
    cc_mutex_unlock(&S.mu);
    CHECK_INT(s_get(&S.signs), 1);
    CHECK_INT(s_get(&S.gets), 1);
    /* 命中磁盘缓存：不再换签名也不再下载 */
    CHECK_INT(wait_status(&e, req_lp(&e, "r1", "link_previews/ab/abc.jpg", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(s_get(&S.signs), 1);
    CHECK_INT(s_get(&S.gets), 1);
    /* 只下载文件 */
    r = wait_res(&e, req_lp(&e, "r1", "link_previews/ab/abc.jpg", 0, CC_IMAGE_FILE_ONLY), 8000);
    CHECK(r && r->status == CC_IMAGE_OK && !r->has_rgba && cc_path_exists(r->path));
    /* 404：没有这个封面；400 / 没有 Location 的 302：失败 */
    CHECK_INT(wait_status(&e, req_lp(&e, "r1", "link_previews/ab/gone.jpg", 0, 0)), CC_IMAGE_NOT_FOUND);
    CHECK_INT(wait_status(&e, req_lp(&e, "r1", "nokey", 0, 0)), CC_IMAGE_FAILED);
    CHECK_INT(wait_status(&e, req_lp(&e, "r1", "nolocation", 0, 0)), CC_IMAGE_FAILED);
    /* 签名过期：下载 403 → 重新换一次 */
    int floor = s_get(&S.sig_issue);
    S_SET(sig_min, floor);
    CHECK_INT(wait_status(&e, req_lp(&e, "r1", "link_previews/cd/new.jpg", 0, 0)), CC_IMAGE_OK);
    S_SET(sig_min, 0);
    env_close(&e);
}

void test_img_coalesce(void) {
    env e;
    if (!env_open(&e, "merge")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    S_SET(obj_delay_ms, 300);
    cc_req a = req_att(&e, "r1", "same", 32, 0);
    cc_req b = req_att(&e, "r1", "same", 32, 0);
    cc_req c = req_att(&e, "r1", "same", 32, 0);
    cc_req d = req_att(&e, "r1", "same", 8, 0); /* 同一文件另一个尺寸：另一个任务，但下载只有一份 */
    CHECK(a && b && c && d && a != b && b != c);
    res *ra = wait_res(&e, a, 8000);
    CHECK(ra && ra->status == CC_IMAGE_OK && ra->nreqs == 3);
    CHECK(find_res(&e, b) == ra && find_res(&e, c) == ra);
    res *rd = wait_res(&e, d, 8000);
    CHECK(rd && rd->status == CC_IMAGE_OK && rd->nreqs == 1 && rd->w == 8);
    CHECK_INT(s_get(&S.gets), 1);
    CHECK_INT(s_get(&S.signs), 1);
    CHECK_INT(stats(&e).downloads, 1);
    env_close(&e);
}

void test_img_cancel(void) {
    env e;
    if (!env_open(&e, "cancel")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    S_SET(obj_delay_ms, 4000);
    cc_req a = req_att(&e, "r1", "slow", 0, 0);
    uint64_t end = cc_now_ms() + 4000;
    while (s_get(&S.gets) == 0 && cc_now_ms() < end) cc_sleep_ms(5); /* 等到真的在下载 */
    CHECK_INT(s_get(&S.gets), 1);
    uint64_t t0 = cc_now_ms();
    CHECK(cc_image_cancel(e.c, a));
    CHECK(!cc_image_cancel(e.c, a)); /* 已取消：再取消找不到 */
    CHECK_INT(wait_status(&e, a), CC_IMAGE_CANCELLED);
    end = cc_now_ms() + 3000; /* 下载很快停下：任务结束 */
    while (stats(&e).jobs && cc_now_ms() < end) cc_sleep_ms(5);
    CHECK_INT(stats(&e).jobs, 0);
    CHECK(cc_now_ms() - t0 < 2500);
    CHECK_INT(stats(&e).entries, 0);
    char p[1024];
    media_path(&e, "u1", "3:r1:slow", p, sizeof p);
    CHECK(!cc_path_exists(p));
    /* 合并的两个请求取消其中一个：另一个照常完成 */
    S_SET(obj_delay_ms, 300);
    cc_req x = req_att(&e, "r1", "two", 0, 0);
    cc_req y = req_att(&e, "r1", "two", 0, 0);
    CHECK(cc_image_cancel(e.c, x));
    CHECK_INT(wait_status(&e, x), CC_IMAGE_CANCELLED);
    res *ry = wait_res(&e, y, 8000);
    CHECK(ry && ry->status == CC_IMAGE_OK && ry->nreqs == 1);
    /* 排队中（还没开始）就取消：不发请求。三个慢任务占满图片线程，第四个在队列里 */
    S_SET(obj_delay_ms, 600);
    cc_req s1 = req_att(&e, "r1", "q1", 0, 0), s2 = req_att(&e, "r1", "q2", 0, 0), s3 = req_att(&e, "r1", "q3", 0, 0);
    cc_req q = req_att(&e, "r1", "queued", 0, 0);
    CHECK(cc_image_cancel(e.c, q));
    CHECK_INT(wait_status(&e, q), CC_IMAGE_CANCELLED);
    CHECK_INT(wait_status(&e, s1), CC_IMAGE_OK);
    CHECK_INT(wait_status(&e, s2), CC_IMAGE_OK);
    CHECK_INT(wait_status(&e, s3), CC_IMAGE_OK);
    cc_mutex_lock(&S.mu);
    CHECK(strstr(S.last_sign, "queued") == NULL);
    cc_mutex_unlock(&S.mu);
    CHECK(!cc_image_cancel(e.c, 999999));
    CHECK(!cc_image_cancel(NULL, 1));
    env_close(&e);
}

void test_img_eviction_lru(void) {
    env e;
    if (!env_open(&e, "lru")) {
        env_close(&e);
        return;
    }
    /* 上次留下的残片与不认识的文件：登录对账时删掉 */
    char md[1024], junk[1100];
    media_dir(&e, "u1", md, sizeof md);
    CHECK_INT(cc_path_mkdirs(md), 0);
    snprintf(junk, sizeof junk, "%s" SEP "0123456789abcdef0123456789abcdef.img.part", md);
    CHECK_INT(cc_file_write_atomic(junk, "x", 1), 0);
    CHECK(env_login(&e, "alice"));
    CHECK(!cc_path_exists(junk));
    cc_img_test_limits(cc_core_test_img(e.c), 200, -1, -1, 0); /* 64 字节一个：最多 3 个 */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "A", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "B", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "C", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "A", 0, 0)), CC_IMAGE_OK); /* 用一下 A：B 变成最久没用 */
    CHECK_INT(stats(&e).disk_hits, 1);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "D", 0, 0)), CC_IMAGE_OK);
    cc_img_stats st = stats(&e);
    CHECK_INT(st.entries, 3);
    CHECK_INT(st.bytes, 192);
    char pa[1024], pb[1024], pc[1024], pd[1024];
    media_path(&e, "u1", "3:r1:A", pa, sizeof pa);
    media_path(&e, "u1", "3:r1:B", pb, sizeof pb);
    media_path(&e, "u1", "3:r1:C", pc, sizeof pc);
    media_path(&e, "u1", "3:r1:D", pd, sizeof pd);
    CHECK(cc_path_exists(pa) && !cc_path_exists(pb) && cc_path_exists(pc) && cc_path_exists(pd));
    /* 重启：索引按最近使用顺序保存；C 最久没用，再来一个淘汰 C */
    env_drop_core(&e);
    CHECK(env_core(&e, true));
    CHECK(env_login(&e, "alice"));
    cc_img_test_limits(cc_core_test_img(e.c), 200, -1, -1, 0);
    CHECK_INT(stats(&e).entries, 3);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "A", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, 0); /* 重启后磁盘命中 */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "E", 0, 0)), CC_IMAGE_OK);
    CHECK(cc_path_exists(pa) && !cc_path_exists(pc) && cc_path_exists(pd));
    /* 文件被外部删掉（索引还在）：重启对账时去掉条目，再请求重新下载 */
    cc_path_remove(pd);
    env_drop_core(&e);
    CHECK(env_core(&e, true));
    CHECK(env_login(&e, "alice"));
    CHECK_INT(stats(&e).entries, 2);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "D", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, 1);
    env_close(&e);
}

void test_img_avatar_ttl(void) {
    env e;
    if (!env_open(&e, "ttl")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "att", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, 2);
    cc_img_test_limits(cc_core_test_img(e.c), 0, -1, -1, 6 * 24 * 3600); /* 6 天：都还在 */
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, 2);
    cc_img_test_limits(cc_core_test_img(e.c), 0, -1, -1, 8 * 24 * 3600); /* 8 天：头像重新下载，附件不过期 */
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, 3);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "att", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, 3);
    CHECK_INT(stats(&e).entries, 2);
    env_close(&e);
}

void test_img_accounts(void) {
    env e;
    if (!env_open(&e, "acct")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice")); /* u1 */
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK);
    char p1[1024], p3[1024], d1[1024], d3[1024];
    media_path(&e, "u1", "1:u2:k", p1, sizeof p1);
    media_path(&e, "u3", "1:u2:k", p3, sizeof p3);
    media_dir(&e, "u1", d1, sizeof d1);
    media_dir(&e, "u3", d3, sizeof d3);
    CHECK(cc_path_exists(p1));
    /* 不退出直接关掉；另一个账号登录：看不到 u1 的缓存，自己重新下载到自己的目录 */
    env_drop_core(&e);
    CHECK(env_core(&e, true));
    CHECK(env_login(&e, "bob")); /* u3 */
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, 1);
    CHECK_INT(stats(&e).disk_hits, 0);
    CHECK(cc_path_exists(p3) && cc_path_exists(p1));
    /* 同一个核心里换账号（bob 退出 → alice 登录）：bob 的缓存随手动退出删除，alice 的还在且命中 */
    CHECK(done_ok(&e, cc_auth_logout(e.c)));
    CHECK(!cc_path_exists(d3));
    CHECK(env_login(&e, "alice"));
    int g0 = s_get(&S.gets);
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK);
    CHECK_INT(s_get(&S.gets), g0);
    CHECK_INT(stats(&e).disk_hits, 1);
    /* alice 手动退出：她的缓存目录删除；之后的请求没有缓存目录 → FAILED */
    CHECK(done_ok(&e, cc_auth_logout(e.c)));
    CHECK(!cc_path_exists(d1));
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_FAILED);
    env_close(&e);
}

void test_img_logout_cancels(void) {
    env e;
    if (!env_open(&e, "logout")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    S_SET(obj_delay_ms, 4000);
    cc_req a = req_att(&e, "r1", "slow1", 0, 0);
    cc_req b = req_att(&e, "r1", "slow2", 0, 0);
    cc_req c = req_att(&e, "r1", "slow3", 0, 0);
    cc_req q = req_att(&e, "r1", "queued", 0, 0); /* 排队中 */
    uint64_t end = cc_now_ms() + 4000;
    while (s_get(&S.gets) < 3 && cc_now_ms() < end) cc_sleep_ms(5);
    uint64_t t0 = cc_now_ms();
    CHECK(done_ok(&e, cc_auth_logout(e.c)));
    CHECK(cc_now_ms() - t0 < 3000); /* 退出不等慢下载跑完 */
    CHECK_INT(wait_status(&e, a), CC_IMAGE_CANCELLED);
    CHECK_INT(wait_status(&e, b), CC_IMAGE_CANCELLED);
    CHECK_INT(wait_status(&e, c), CC_IMAGE_CANCELLED);
    CHECK_INT(wait_status(&e, q), CC_IMAGE_CANCELLED);
    char d1[1024];
    media_dir(&e, "u1", d1, sizeof d1);
    CHECK(!cc_path_exists(d1));
    /* 核心销毁时进行中的请求同样停下（不挂起销毁） */
    CHECK(env_login(&e, "alice"));
    cc_req z = req_att(&e, "r1", "slowz", 0, 0);
    CHECK(z != 0);
    end = cc_now_ms() + 4000;
    int g0 = s_get(&S.gets);
    while (s_get(&S.gets) == g0 && cc_now_ms() < end) cc_sleep_ms(5);
    t0 = cc_now_ms();
    env_drop_core(&e);
    CHECK(cc_now_ms() - t0 < 3000);
    env_close(&e);
}

/* 解码中的文件：磁盘淘汰跳过它；解码期间退出登录，结果按取消给出（不把上一个账号的图交给界面） */
void test_img_decode_in_flight(void) {
    env e;
    gate_set(0);
    if (!env_open(&e, "inflight")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    cc_img_test_limits(cc_core_test_img(e.c), 128, -1, -1, 0); /* 64 字节一个：最多 2 个 */
    char pa[1024], pb[1024], pc[1024];
    media_path(&e, "u1", "3:r1:A", pa, sizeof pa);
    media_path(&e, "u1", "3:r1:B", pb, sizeof pb);
    media_path(&e, "u1", "3:r1:C", pc, sizeof pc);
    gate_set(1);
    cc_req a = req_att(&e, "r1", "A", 0, 0);
    CHECK(gate_wait(2, 4000)); /* A 已下载、正在解码 */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "B", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "C", 0, 0)), CC_IMAGE_OK);
    /* A 最早，但在解码中：淘汰 B */
    CHECK(cc_path_exists(pa) && !cc_path_exists(pb) && cc_path_exists(pc));
    gate_set(3);
    CHECK_INT(wait_status(&e, a), CC_IMAGE_OK);
    /* 解码期间退出登录 */
    gate_set(1);
    cc_req x = req_att(&e, "r1", "X", 0, 0);
    CHECK(gate_wait(2, 4000));
    cc_req lo = cc_auth_logout(e.c);
    cc_sleep_ms(80);
    gate_set(3);
    CHECK(done_ok(&e, lo));
    res *rx = wait_res(&e, x, 4000);
    CHECK(rx && rx->status == CC_IMAGE_CANCELLED && !rx->has_rgba);
    gate_set(0);
    env_close(&e);
}

/* ---------------------------------------------------------------- 复核补充（T092 第二轮） */

static uint64_t file_len(const char *p) {
    char *d = NULL;
    size_t n = 0;
    if (cc_file_read_all(p, 1 << 20, &d, &n) != 0) return 0;
    free(d);
    return n;
}

/* 缓存文件被外部删掉：命中时当没命中、重新下载（只取文件的请求也不再给不存在的路径）；解码时才发现不见了也重新下载一次 */
void test_img_file_vanished(void) {
    env e;
    gate_set(0);
    if (!env_open(&e, "vanish")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    char p[1024];
    media_path(&e, "u1", "3:r1:k", p, sizeof p);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    CHECK(cc_path_exists(p));
    cc_path_remove(p);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, 2);
    CHECK_INT(stats(&e).disk_hits, 0);
    CHECK_INT(stats(&e).entries, 1);
    CHECK(cc_path_exists(p));
    /* 只取文件 */
    cc_path_remove(p);
    cc_req f = req_att(&e, "r1", "k", 0, CC_IMAGE_FILE_ONLY);
    res *r = wait_res(&e, f, 8000);
    CHECK(r && r->status == CC_IMAGE_OK && cc_path_exists(r->path));
    CHECK_INT(stats(&e).downloads, 3);
    /* 解码时文件不见了（命中检查之后、解码器读之前被删）：重新下载一次 */
    gate_set(1);
    cc_req a = req_att(&e, "r1", "k", 16, 0);
    CHECK(gate_wait(2, 4000));
    cc_path_remove(p);
    gate_set(3);
    CHECK_INT(wait_status(&e, a), CC_IMAGE_OK);
    CHECK_INT(stats(&e).heals, 1);
    CHECK_INT(stats(&e).downloads, 4);
    CHECK(cc_path_exists(p));
    gate_set(0);
    env_close(&e);
}

/* 手动退出删缓存没删完（Windows 文件被占用）：留标记，该账号下次登录接着删；还删不掉时不读旧索引、逐个删旧文件；
 * 别的账号登录时不动它（那个目录可能正被另一个实例使用） */
void test_img_wipe_retry(void) {
    env e;
    if (!env_open(&e, "wipe")) {
        env_close(&e);
        return;
    }
    char d1[1024], mark[1100];
    media_dir(&e, "u1", d1, sizeof d1);
    snprintf(mark, sizeof mark, "%s" CC_IMG_WIPE_MARK_SUFFIX, d1);
    CHECK(env_login(&e, "alice"));
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    cc_img_test_wipe_faults(1);
    CHECK(done_ok(&e, cc_auth_logout(e.c)));
    CHECK(cc_path_exists(d1) && cc_path_exists(mark)); /* 没删成：标记留着 */
    /* 再登录：先接着删，旧缓存不命中 */
    CHECK(env_login(&e, "alice"));
    CHECK(!cc_path_exists(mark));
    CHECK_INT(stats(&e).entries, 0);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).disk_hits, 0);
    CHECK_INT(stats(&e).downloads, 2);
    /* 退出删不掉、登录时整删也删不掉：不读旧索引，逐个删旧文件，删光才去标记 */
    cc_img_test_wipe_faults(2);
    CHECK(done_ok(&e, cc_auth_logout(e.c)));
    CHECK(cc_path_exists(mark));
    CHECK(env_login(&e, "alice"));
    CHECK(!cc_path_exists(mark));
    CHECK_INT(stats(&e).entries, 0);
    char p[1024];
    media_path(&e, "u1", "3:r1:k", p, sizeof p);
    CHECK(!cc_path_exists(p));
    /* 另一个账号登录不动 alice 留下的标记目录；alice 自己再登录时才删 */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    cc_img_test_wipe_faults(1);
    CHECK(done_ok(&e, cc_auth_logout(e.c)));
    CHECK(cc_path_exists(mark) && cc_path_exists(d1));
    CHECK(env_login(&e, "bob"));
    CHECK(cc_path_exists(mark) && cc_path_exists(d1) && cc_path_exists(p));
    CHECK(done_ok(&e, cc_auth_logout(e.c)));
    CHECK(env_login(&e, "alice"));
    CHECK(!cc_path_exists(mark) && !cc_path_exists(p));
    CHECK(done_ok(&e, cc_auth_logout(e.c)));
#ifdef _WIN32
    /* Windows 真实占用：缓存文件开着时手动退出（删不掉或延迟删除），关掉后再登录必须删干净 */
    CHECK(env_login(&e, "alice"));
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    {
        char held[1024];
        media_path(&e, "u1", "3:r1:k", held, sizeof held);
        cc_file *hf = NULL;
        CHECK_INT(cc_file_open_read(held, &hf), 0);
        CHECK(done_ok(&e, cc_auth_logout(e.c)));
        bool marked = cc_path_exists(mark);
        printf("  文件被占用时退出：目录%s，标记%s\n", cc_path_exists(d1) ? "还在" : "已删", marked ? "留着" : "没有");
        CHECK(marked || !cc_path_exists(d1));
        if (hf) cc_file_close(hf);
        CHECK(env_login(&e, "alice"));
        CHECK(!cc_path_exists(mark) && !cc_path_exists(held));
        CHECK_INT(stats(&e).entries, 0);
        CHECK(done_ok(&e, cc_auth_logout(e.c)));
    }
#endif
    env_close(&e);
}

/* 账号被另一个实例占用（拿不到存储锁）时手动退出：只留标记、不删，占用方照常使用（同一账号重新登录也不删）；
 * 占用释放后该账号下次登录时接着删 */
void test_img_wipe_busy(void) {
    env e;
    if (!env_open(&e, "wipebusy")) {
        env_close(&e);
        return;
    }
    char d1[1024], mark[1100], p[1024];
    media_dir(&e, "u1", d1, sizeof d1);
    snprintf(mark, sizeof mark, "%s" CC_IMG_WIPE_MARK_SUFFIX, d1);
    CHECK(env_login(&e, "alice")); /* 实例 A：持有 alice 的账号数据与图片目录 */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    media_path(&e, "u1", "3:r1:k", p, sizeof p);
    env b = e; /* 实例 B：同一数据目录、同一账号 */
    b.c = NULL;
    b.http = NULL;
    b.nr = 0;
    CHECK(env_core(&b, true));
    CHECK(env_login(&b, "alice"));
    CHECK_INT(wait_status(&b, req_att(&b, "r1", "k", 0, 0)), CC_IMAGE_FAILED); /* B 打不开账号数据：没有磁盘缓存 */
    CHECK(done_ok(&b, cc_auth_logout(b.c)));
    CHECK(cc_path_exists(mark));                       /* 只留标记 */
    CHECK(cc_path_exists(d1) && cc_path_exists(p));    /* 不删 A 正在用的目录 */
    /* A 照常可用：旧文件命中，新图照常下载 */
    int hits = stats(&e).disk_hits;
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).disk_hits, hits + 1);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k2", 0, 0)), CC_IMAGE_OK);
    /* A 同一账号重新登录：目录正在用，不按标记删 */
    CHECK(env_login(&e, "alice"));
    CHECK(cc_path_exists(mark) && cc_path_exists(p));
    CHECK_INT(stats(&e).entries, 2);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).disk_hits, hits + 2);
    env_drop_core(&b);
    /* A 退出进程（没有手动退出，释放占用）；之后 alice 再登录：按标记接着删 */
    env_drop_core(&e);
    CHECK(cc_path_exists(mark) && cc_path_exists(p));
    CHECK(env_core(&e, true));
    CHECK(env_login(&e, "alice"));
    CHECK(!cc_path_exists(mark) && !cc_path_exists(p));
    CHECK_INT(stats(&e).entries, 0);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).disk_hits, 0);
    CHECK(done_ok(&e, cc_auth_logout(e.c)));
    CHECK(!cc_path_exists(d1) && !cc_path_exists(mark));
    env_close(&e);
}

/* 运行中整个缓存目录被外部删掉：下一次请求重建目录、重新下载，索引也重新写出，之后照常命中 */
void test_img_dir_vanished(void) {
    env e;
    if (!env_open(&e, "dirgone")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    char d1[1024], idx[1100], p[1024];
    media_dir(&e, "u1", d1, sizeof d1);
    snprintf(idx, sizeof idx, "%s" SEP "%s", d1, CC_IMG_INDEX_NAME);
    media_path(&e, "u1", "3:r1:k", p, sizeof p);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(cc_path_remove_tree(d1), 0);
    CHECK(!cc_path_exists(d1));
    res *r = wait_res(&e, req_att(&e, "r1", "k", 0, CC_IMAGE_FILE_ONLY), 8000);
    CHECK(r && r->status == CC_IMAGE_OK && cc_path_exists(r->path));
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k2", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, 3);
    CHECK(cc_path_exists(p) && cc_path_exists(idx));
    int hits = stats(&e).disk_hits;
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 16, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).disk_hits, hits + 1);
    /* 文件又没了、这次重新下载也失败：条目去掉（不留指向不存在文件的索引），恢复后照常下载 */
    CHECK_INT(stats(&e).entries, 2);
    CHECK_INT(cc_path_remove(p), 0);
    S_SET(obj_status, 500);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_FAILED);
    CHECK_INT(stats(&e).entries, 1);
    S_SET(obj_status, 0);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).entries, 2);
    env_close(&e);
}

/* 过期头像：刷新失败（离线、服务端错）时继续用旧文件；刷新成功才换；对象没了（404）删掉条目与文件 */
void test_img_stale_fallback(void) {
    env e;
    if (!env_open(&e, "stale")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    char p[1024];
    media_path(&e, "u1", "1:u2:k", p, sizeof p);
    cc_img_test_limits(cc_core_test_img(e.c), 0, 0, -1, 0); /* 签名不缓存：每次下载都要重新换 */
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK);
    cc_img_test_limits(cc_core_test_img(e.c), 0, 0, -1, 8 * 24 * 3600); /* 8 天后 */
    S_SET(sign_status, 503);
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK); /* 换签名失败：用旧文件 */
    int s0 = s_get(&S.signs);
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK); /* 退避期内：直接用旧文件，不再先等刷新失败 */
    CHECK_INT(s_get(&S.signs), s0);
    CHECK_INT(stats(&e).stale_fallbacks, 1);
    cc_img_test_limits(cc_core_test_img(e.c), 0, 0, -1, 8 * 24 * 3600 + CC_IMG_STALE_RETRY_S + 1); /* 退避过了：再试 */
    S_SET(sign_status, 0);
    S_SET(obj_status, 500);
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK); /* 下载失败：用旧文件 */
    CHECK_INT(stats(&e).stale_fallbacks, 2);
    CHECK_INT(stats(&e).entries, 1);
    CHECK(cc_path_exists(p));
    S_SET(obj_status, 0);
    cc_img_test_limits(cc_core_test_img(e.c), 0, 0, -1, 8 * 24 * 3600 + 2 * (CC_IMG_STALE_RETRY_S + 1));
    int g0 = s_get(&S.gets);
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK); /* 恢复：真的重新下载 */
    CHECK_INT(s_get(&S.gets), g0 + 1);
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK); /* 写入时间已更新：不再刷新 */
    CHECK_INT(s_get(&S.gets), g0 + 1);
    CHECK_INT(stats(&e).stale_fallbacks, 2);
    /* 再过 8 天、对象没了：NOT_FOUND，条目与文件删除 */
    cc_img_test_limits(cc_core_test_img(e.c), 0, 0, -1, 17 * 24 * 3600);
    S_SET(obj_status, 404);
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_NOT_FOUND);
    CHECK_INT(stats(&e).entries, 0);
    CHECK(!cc_path_exists(p));
    S_SET(obj_status, 0);
    env_close(&e);
}

/* 解不出来的文件还有任务在用：不留孤儿文件——最后一个用完时连文件删除 */
void test_img_corrupt_pinned(void) {
    env e;
    gate_set(0);
    if (!env_open(&e, "corruptpin")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    char p[1024];
    media_path(&e, "u1", "3:r1:bad.jpg", p, sizeof p);
    gate_set(1);
    cc_req a = req_att(&e, "r1", "bad.jpg", 0, 0);
    CHECK(gate_wait(2, 4000)); /* a 已下载、停在解码入口（占用文件） */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "bad.jpg", 16, 0)), CC_IMAGE_CORRUPT); /* 同一文件的另一尺寸先解完 */
    CHECK(cc_path_exists(p));
    gate_set(3);
    CHECK_INT(wait_status(&e, a), CC_IMAGE_CORRUPT);
    CHECK(!cc_path_exists(p));
    CHECK_INT(stats(&e).entries, 0);
    gate_set(0);
    env_close(&e);
}

/* 别的任务判成损坏（bad）而最后一个在用的任务解码成功：文件照删，但它不交出已删的路径（重新下载）；
 * bad 期间同键的新任务等着，不去读那个坏文件 */
void test_img_bad_last_ok(void) {
    env e;
    gate_set(0);
    if (!env_open(&e, "badlast")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    char p[1024];
    media_path(&e, "u1", "3:r1:k", p, sizeof p);
    gate_set(1);
    cc_req a = req_att(&e, "r1", "k", 0, 0);
    CHECK(gate_wait(2, 4000)); /* a 已下载、停在解码入口（占用文件） */
    char *good = NULL;
    size_t glen = 0;
    CHECK_INT(cc_file_read_all(p, 1 << 20, &good, &glen), 0);
    CHECK_INT(cc_file_write_atomic(p, "BAD", 3), 0); /* 文件坏了 */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 16, 0)), CC_IMAGE_CORRUPT); /* 另一尺寸先解：判成损坏 */
    cc_req c = req_att(&e, "r1", "k", 8, 0);
    CHECK(wait_res(&e, c, 300) == NULL); /* bad 期间：同键新任务等着 */
    if (good) CHECK_INT(cc_file_write_atomic(p, good, glen), 0); /* a 读到的是好的：解码成功 */
    free(good);
    gate_set(3);
    res *ra = wait_res(&e, a, 8000);
    CHECK(ra && ra->status == CC_IMAGE_OK && cc_path_exists(ra->path));
    res *rc = wait_res(&e, c, 8000);
    CHECK(rc && rc->status == CC_IMAGE_OK && cc_path_exists(rc->path));
    CHECK(stats(&e).downloads >= 2); /* 坏文件删掉后重新下载过 */
    CHECK(stats(&e).heals >= 1);
    CHECK_INT(stats(&e).entries, 1);
    gate_set(0);
    env_close(&e);
}

/* 签名缓存：本地有效期是接口有效期的 80%；期间退出 / 换账号拿到的签名不进缓存；换账号清空；对象 404 丢掉签名 */
static void bump_epoch_hook(cc_img *m) { cc_img_test_bump_epoch(m); }

void test_img_sign_cache_rules(void) {
    env e;
    if (!env_open(&e, "signrules")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    cc_img *m = cc_core_test_img(e.c);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    int64_t left = cc_img_test_sign_left_ms(m, "3:r1:k");
    CHECK(left > 470000 && left <= 480000); /* 600 秒的 80% */
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK);
    left = cc_img_test_sign_left_ms(m, "1:u2:k");
    CHECK(left > 2870000 && left <= 2880000); /* 3600 秒的 80% */
    /* 对象 404：签名一起丢掉，再请求重新换 */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "missing.jpg", 0, 0)), CC_IMAGE_NOT_FOUND);
    CHECK_INT(cc_img_test_sign_left_ms(m, "3:r1:missing.jpg"), -1);
    int s0 = s_get(&S.signs);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "missing.jpg", 0, 0)), CC_IMAGE_NOT_FOUND);
    CHECK_INT(s_get(&S.signs), s0 + 1);
    /* 换签名期间会话变了：结果作废，签名不进缓存 */
    cc_img_test_after_sign(m, bump_epoch_hook);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k2", 0, 0)), CC_IMAGE_CANCELLED);
    cc_img_test_after_sign(m, NULL);
    CHECK_INT(cc_img_test_sign_left_ms(m, "3:r1:k2"), -1);
    /* 换账号：签名缓存清空（签名按账号授权），bob 自己重新换 */
    CHECK(cc_img_test_sign_left_ms(m, "3:r1:k") > 0);
    CHECK(done_ok(&e, cc_auth_logout(e.c)));
    CHECK_INT(cc_img_test_sign_left_ms(m, "3:r1:k"), -1);
    CHECK(env_login(&e, "bob"));
    int s1 = s_get(&S.signs);
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(s_get(&S.signs), s1 + 1);
    env_close(&e);
}

/* 头像过期但文件正被别的任务解码：不刷新（不覆盖正在读的文件），按命中处理 */
void test_img_ttl_pinned(void) {
    env e;
    gate_set(0);
    if (!env_open(&e, "ttlpin")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK);
    gate_set(1);
    cc_req a = req_avatar(&e, "u2", "k", 16);
    CHECK(gate_wait(2, 4000));
    cc_img_test_limits(cc_core_test_img(e.c), 0, -1, -1, 8 * 24 * 3600);
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 32)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, 1);
    gate_set(3);
    CHECK_INT(wait_status(&e, a), CC_IMAGE_OK);
    gate_set(0);
    env_close(&e);
}

/* 启动对账：大小对不上的文件不用（删掉、重新下载）；索引还原写入时间（7 天过期不因重启重新计时）；条数上限 4000 */
void test_img_index_reload(void) {
    env e;
    if (!env_open(&e, "reload")) {
        env_close(&e);
        return;
    }
    CHECK(env_login(&e, "alice"));
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK);
    char p[1024];
    media_path(&e, "u1", "3:r1:k", p, sizeof p);
    uint64_t n0 = file_len(p);
    env_drop_core(&e);
    const char *bigger = "IMG 40 20 plus-extra-bytes-that-change-the-size";
    CHECK_INT(cc_file_write_atomic(p, bigger, strlen(bigger)), 0);
    CHECK(file_len(p) != n0);
    CHECK(env_core(&e, true));
    cc_img_test_limits(cc_core_test_img(e.c), 0, -1, -1, 8 * 24 * 3600); /* 登录（加载索引）前就是 8 天后 */
    CHECK(env_login(&e, "alice"));
    CHECK_INT(stats(&e).entries, 1); /* 大小不符的去掉了 */
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, 1);
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "k", 0)), CC_IMAGE_OK); /* 写入时间是 8 天前：刷新 */
    CHECK_INT(stats(&e).downloads, 2);
    env_drop_core(&e);
    /* 条数上限：目录里预置 4001 个 1 字节的文件与索引，加载后只留 4000 个（最久没用的那个删掉） */
    char d1[1024];
    media_dir(&e, "u1", d1, sizeof d1);
    cc_path_remove_tree(d1);
    CHECK_INT(cc_path_mkdirs(d1), 0);
    size_t cap = 32 + 4001 * 64;
    char *idx = malloc(cap);
    CHECK(idx != NULL);
    if (idx) {
        size_t at = (size_t)snprintf(idx, cap, "chatly-media 1\n");
        long long now = (long long)time(NULL);
        for (int i = 0; i < 4001; i++) {
            char h[33], fp[1200];
            snprintf(h, sizeof h, "%032x", i + 1);
            snprintf(fp, sizeof fp, "%s" SEP "%s.img", d1, h);
            CHECK_INT(cc_file_write_atomic(fp, "x", 1), 0);
            at += (size_t)snprintf(idx + at, cap - at, "%s 1 %lld 3\n", h, now);
        }
        char ip[1100];
        snprintf(ip, sizeof ip, "%s" SEP "%s", d1, CC_IMG_INDEX_NAME);
        CHECK_INT(cc_file_write_atomic(ip, idx, at), 0);
        free(idx);
        CHECK(env_core(&e, true));
        CHECK(env_login(&e, "alice"));
        CHECK_INT(stats(&e).entries, 4000);
        char first[1200];
        snprintf(first, sizeof first, "%s" SEP "%032x.img", d1, 1);
        CHECK(!cc_path_exists(first));
    }
    env_close(&e);
}

void test_img_no_decoder(void) {
    env e;
    if (!env_open(&e, "nodec")) {
        env_close(&e);
        return;
    }
    env_drop_core(&e);
    CHECK(env_core(&e, false));
    CHECK(env_login(&e, "alice"));
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "k", 0, 0)), CC_IMAGE_UNSUPPORTED);
    res *r = wait_res(&e, req_att(&e, "r1", "k", 0, CC_IMAGE_FILE_ONLY), 8000);
    CHECK(r && r->status == CC_IMAGE_OK && r->path[0] && !r->has_rgba);
    CHECK_INT(stats(&e).downloads, 1);
    env_close(&e);
}

/* 022 T050：缓存统计与清理命令（逻辑见 tests/test_cachemgmt.c），这里验证经核心的异步命令与图片缓存联动 */
static const char *done_payload(env *e, cc_req req, char *out, size_t cap) {
    out[0] = 0;
    uint64_t end = cc_now_ms() + 8000;
    for (;;) {
        const cc_event *ev;
        size_t n = cc_events_poll(e->c, &ev);
        for (size_t i = 0; i < n; i++) {
            if (ev[i].kind == CC_EV_IMAGE_READY) e->ready_events++;
            if (ev[i].req == req && ev[i].kind == CC_EV_DONE) {
                snprintf(out, cap, "%s", ev[i].payload_json);
                return out;
            }
            if (ev[i].req == req && ev[i].kind == CC_EV_FAILED) return out;
        }
        if (cc_now_ms() >= end) return out;
        cc_sleep_ms(3);
    }
}

void test_cache_core(void) {
    env e;
    if (!env_open(&e, "cache")) {
        env_close(&e);
        return;
    }
    CHECK(cc_cache_stats(e.c) == 0); /* 未登录 */
    CHECK(env_login(&e, "alice"));
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "A", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(wait_status(&e, req_avatar(&e, "u2", "avatars/u2/a.png", 0)), CC_IMAGE_OK);
    /* 账号目录里放手工的下载、语音视频、上传临时文件与一个“数据库”替身 */
    char acct[1024], p[1200];
    snprintf(acct, sizeof acct, "%s" SEP "accounts" SEP "u1", e.dir);
    snprintf(p, sizeof p, "%s" SEP "dl-cache" SEP "files" SEP "h1", acct);
    CHECK_INT(cc_path_mkdirs(p), 0);
    snprintf(p, sizeof p, "%s" SEP "dl-cache" SEP "files" SEP "h1" SEP "a.bin", acct);
    CHECK_INT(cc_file_write_atomic(p, "12345", 5), 0);
    snprintf(p, sizeof p, "%s" SEP "dl-cache" SEP "media" SEP "h2", acct);
    CHECK_INT(cc_path_mkdirs(p), 0);
    snprintf(p, sizeof p, "%s" SEP "dl-cache" SEP "media" SEP "h2" SEP "v.mp4", acct);
    CHECK_INT(cc_file_write_atomic(p, "1234567", 7), 0);
    char js[512];
    done_payload(&e, cc_cache_stats(e.c), js, sizeof js);
    CHECK(strstr(js, "\"downloads\":5,\"media\":7,\"stickers\":0") != NULL);
    cc_img_stats st = stats(&e);
    CHECK_INT(st.entries, 2);
    char want[64];
    snprintf(want, sizeof want, "\"images\":%llu,", (unsigned long long)st.bytes);
    CHECK(strstr(js, want) != NULL);
    /* 清图片：条目与文件都没了，下载与语音视频不动；再请求会重新下载 */
    int dl0 = st.downloads;
    done_payload(&e, cc_cache_clear(e.c, CC_CACHE_IMAGES), js, sizeof js);
    CHECK(strstr(js, "\"images\":0,\"downloads\":5,\"media\":7") != NULL);
    snprintf(want, sizeof want, "\"freed\":%llu", (unsigned long long)st.bytes);
    CHECK(strstr(js, want) != NULL);
    CHECK_INT(stats(&e).entries, 0);
    char pa[1024];
    media_path(&e, "u1", "3:r1:A", pa, sizeof pa);
    CHECK(!cc_path_exists(pa));
    CHECK_INT(wait_status(&e, req_att(&e, "r1", "A", 0, 0)), CC_IMAGE_OK);
    CHECK_INT(stats(&e).downloads, dl0 + 1);
    /* 全部清理：数据库还能用（账号目录里的其他文件不动），再清一次释放 0 */
    done_payload(&e, cc_cache_clear(e.c, CC_CACHE_ALL), js, sizeof js);
    CHECK(strstr(js, "\"total\":0") != NULL);
    snprintf(p, sizeof p, "%s" SEP "dl-cache" SEP "files" SEP "h1" SEP "a.bin", acct);
    CHECK(!cc_path_exists(p));
    CHECK(cc_cache_clear(e.c, 0) == 0);
    done_payload(&e, cc_cache_clear(e.c, CC_CACHE_ALL), js, sizeof js);
    CHECK(strstr(js, "\"freed\":0") != NULL);
    env_close(&e);
}
