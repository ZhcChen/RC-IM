/* 贴纸（022 T034 核心部分）：经核心 + 环回假服务端（API：SRV_HTTP_FN；原图：SRV_BLOB；对象存储：SRV_PUT）驱动：
 * 对象键推导、我的贴纸包（规范化、事件、缓存落盘与下次登录先显示、坏缓存忽略、手动退出删除）、可添加 / 搜索（added）、
 * 添加 / 移除（重拉、404）、发贴纸（原图取到账号临时目录 → 原样上传、字节一致 → 图片带 extra.sticker；7 天缓存命中不再下载；
 * 临时文件清理）、服务端 400 / 403 拒贴纸时去掉标记按普通图片用同一幂等键重发、500 不回退、原图 404、取消与退出、
 * 会话隔离（进行中的结果在退出后作废）。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/imgcodec.h"
#include "../src/json.h"
#include "../src/stickers.h"
#include "../src/thread.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

/* ---------------------------------------------------------------- 假服务端 */

#define LOGN 400

static struct {
    cc_mutex mu;
    bool inited;
    char my[8192];
    int my_status, my_delay;
    int add_status, remove_status;
    int dl_status, dl_delay; /* download-url */
    int msg_status[4];       /* 发消息：依次回这些状态（0 正常）；用完正常 */
    int posts, signs;
    int put_port, blob_port;
    char log[LOGN][200];
    char logbody[LOGN][2000];
    int nlog;
} G;

static void s_reset(void) {
    if (!G.inited) cc_mutex_init(&G.mu);
    cc_mutex m = G.mu;
    memset(&G, 0, sizeof G);
    G.mu = m;
    G.inited = true;
    G.my_status = G.add_status = G.remove_status = G.dl_status = 200;
}

static int s_count(const char *prefix) {
    cc_mutex_lock(&G.mu);
    int n = 0;
    for (int i = 0; i < G.nlog; i++) n += strncmp(G.log[i], prefix, strlen(prefix)) == 0;
    cc_mutex_unlock(&G.mu);
    return n;
}

/* 第 k 个（0 起）以 prefix 开头的请求体 */
static void s_body_nth(const char *prefix, int k, char *out, size_t cap) {
    out[0] = 0;
    cc_mutex_lock(&G.mu);
    for (int i = 0; i < G.nlog; i++)
        if (!strncmp(G.log[i], prefix, strlen(prefix)) && k-- == 0) {
            snprintf(out, cap, "%s", G.logbody[i]);
            break;
        }
    cc_mutex_unlock(&G.mu);
}

static void s_line_nth(const char *prefix, int k, char *out, size_t cap) {
    out[0] = 0;
    cc_mutex_lock(&G.mu);
    for (int i = 0; i < G.nlog; i++)
        if (!strncmp(G.log[i], prefix, strlen(prefix)) && k-- == 0) {
            snprintf(out, cap, "%s", G.log[i]);
            break;
        }
    cc_mutex_unlock(&G.mu);
}

/* 发消息请求（请求行恰好是 POST /rooms/r1/messages）的个数与第 k 个请求体 */
static int s_posts(void) {
    cc_mutex_lock(&G.mu);
    int n = 0;
    for (int i = 0; i < G.nlog; i++) n += !strcmp(G.log[i], "POST /rooms/r1/messages");
    cc_mutex_unlock(&G.mu);
    return n;
}

static void s_post_body(int k, char *out, size_t cap) {
    out[0] = 0;
    cc_mutex_lock(&G.mu);
    for (int i = 0; i < G.nlog; i++)
        if (!strcmp(G.log[i], "POST /rooms/r1/messages") && k-- == 0) {
            snprintf(out, cap, "%s", G.logbody[i]);
            break;
        }
    cc_mutex_unlock(&G.mu);
}

static void on_post(const char *body, testsrv_reply *out) {
    int n = G.posts++;
    int st = n < 4 ? G.msg_status[n] : 0;
    if (st) {
        out->status = st;
        snprintf(out->body, sizeof out->body, "{\"code\":%d01,\"message\":\"sticker rejected\"}", st);
        return;
    }
    (void)body;
    out->status = 200;
    snprintf(out->body, sizeof out->body,
             "{\"message\":{\"id\":\"s%04d\",\"room_id\":\"r1\",\"sender_id\":\"u1\",\"content\":\"\",\"message_type\":\"image\","
             "\"created_at\":\"2026-12-08T10:00:09Z\",\"status\":\"sent\",\"parts\":[{\"position\":0,\"part_type\":\"image\","
             "\"attachment\":{\"key\":\"att/k1\",\"name\":\"sticker.png\"}}]}}",
             n + 1);
}

static void s_http(void *user, const char *method, const char *path, const char *head, const char *body, testsrv_reply *out) {
    (void)user;
    (void)head;
    cc_mutex_lock(&G.mu);
    if (G.nlog < LOGN) {
        snprintf(G.log[G.nlog], sizeof G.log[0], "%s %s", method, path);
        snprintf(G.logbody[G.nlog], sizeof G.logbody[0], "%s", body ? body : "");
        G.nlog++;
    }
    out->status = 404;
    snprintf(out->body, sizeof out->body, "{\"code\":40401,\"message\":\"not found\"}");
    if (!strcmp(method, "POST") && !strcmp(path, "/auth/login")) {
        bool bob = body && strstr(body, "bob");
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\",\"user\":{\"id\":\"%s\",\"username\":\"%s\"}}",
                 bob ? "u9" : "u1", bob ? "bob" : "alice");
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
        snprintf(out->body, sizeof out->body,
                 "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\","
                 "\"content_audit_mode\":\"plaintext\"}}");
    } else if (!strcmp(method, "GET") && !strcmp(path, "/system/upload-policy")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"max_attachments_per_message\":10,\"max_total_size_mb\":1024,"
                 "\"max_size_mb_by_part_type\":{\"image\":100,\"video\":100,\"audio\":100,\"file\":100}}");
    } else if (!strcmp(method, "GET") && !strcmp(path, "/emoji-packs/my")) {
        out->status = G.my_status;
        out->delay_ms = G.my_delay;
        snprintf(out->body, sizeof out->body, "%s", G.my_status == 200 ? G.my : "{\"code\":50001,\"message\":\"x\"}");
    } else if (!strcmp(method, "GET") && !strcmp(path, "/emoji-packs/available")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "[{\"id\":\"p1\",\"name\":\"Cats\",\"pack_type\":1,\"is_active\":true},"
                 "{\"id\":\"p3\",\"name\":\"Dogs\",\"icon_url\":\"https://cos.x/emoji-packs/p3/icon.png?sign=1\",\"pack_type\":1},"
                 "{\"id\":\"bad id\",\"name\":\"x\"}]");
    } else if (!strcmp(method, "GET") && !strncmp(path, "/emoji-packs/search?", 20)) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[{\"id\":\"p3\",\"name\":\"Dogs\",\"pack_type\":1}]");
    } else if (!strcmp(method, "POST") && !strncmp(path, "/emoji-packs/", 13) && strstr(path, "/add")) {
        out->status = G.add_status;
        snprintf(out->body, sizeof out->body, "{\"success\":true,\"message\":\"ok\"}");
    } else if (!strcmp(method, "DELETE") && !strncmp(path, "/emoji-packs/", 13) && strstr(path, "/remove")) {
        out->status = G.remove_status;
        snprintf(out->body, sizeof out->body, G.remove_status == 200 ? "{\"success\":true,\"message\":\"ok\"}"
                                                                     : "{\"code\":40401,\"message\":\"not added\"}");
    } else if (!strcmp(method, "GET") && !strncmp(path, "/emoji-packs/download-url?", 26)) {
        out->status = G.dl_status;
        out->delay_ms = G.dl_delay;
        if (G.dl_status == 200)
            snprintf(out->body, sizeof out->body,
                     "{\"success\":true,\"message\":\"ok\",\"download_url\":\"http://127.0.0.1:%d/blob?sig=1\"}", G.blob_port);
    } else if (!strcmp(method, "POST") && !strcmp(path, "/rooms/r1/messages/attachments/signature")) {
        int n = ++G.signs;
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"key\":\"att/k%d\",\"signature\":{\"url\":\"http://127.0.0.1:%d/obj/ok%d\",\"method\":\"PUT\","
                 "\"headers\":{},\"key\":\"k\"}}",
                 n, G.put_port, n);
    } else if (!strcmp(method, "POST") && !strcmp(path, "/rooms/r1/messages/attachments/commit")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"ok\":true}");
    } else if (!strcmp(method, "GET") && !strncmp(path, "/rooms/r1/messages?", 19)) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[]");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/rooms/r1/messages")) {
        on_post(body, out);
    }
    cc_mutex_unlock(&G.mu);
}

/* ---------------------------------------------------------------- 事件 */

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char message[160];
    char payload[2048];
} rec;

typedef struct {
    rec ev[2000];
    int n;
} elog;

static void pump(cc_core *c, elog *L) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && L->n < 2000; i++) {
        rec *r = &L->ev[L->n++];
        r->kind = e[i].kind;
        r->req = e[i].req;
        r->code = e[i].code;
        snprintf(r->message, sizeof r->message, "%s", e[i].message ? e[i].message : "");
        snprintf(r->payload, sizeof r->payload, "%s", e[i].payload_json);
    }
}

static int efind(const elog *L, uint32_t kind, cc_req req, const char *needle, int from) {
    for (int i = from; i < L->n; i++)
        if (L->ev[i].kind == kind && (!req || L->ev[i].req == req) && (!needle || strstr(L->ev[i].payload, needle))) return i;
    return -1;
}

static int efinal(const elog *L, cc_req req) {
    for (int i = 0; i < L->n; i++)
        if (L->ev[i].req == req && (L->ev[i].kind == CC_EV_DONE || L->ev[i].kind == CC_EV_FAILED)) return i;
    return -1;
}

static int efinals(const elog *L, cc_req req) {
    int n = 0;
    for (int i = 0; i < L->n; i++) n += L->ev[i].req == req && (L->ev[i].kind == CC_EV_DONE || L->ev[i].kind == CC_EV_FAILED);
    return n;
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

/* ---------------------------------------------------------------- 夹具 */

static char g_dir[1024];

static void fresh(void) {
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "stickers-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
}

typedef struct {
    testsrv *http, *put, *blob;
    cc_core *c;
    char base[64];
} env;

/* 原图：PNG 文件头 + 伪随机字节（解不出来：不生成缩略图，只有原图一次 PUT） */
static uint8_t g_png[3001];
static uint8_t *g_blob; /* 非 NULL 时原图用它（真图） */
static size_t g_blob_len;

static bool env_up(env *E) {
    memset(E, 0, sizeof *E);
    testsrv_handler = s_http;
    testsrv_handler_user = NULL;
    testsrv_blob_reset();
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    uint32_t x = 12345;
    for (size_t i = 0; i < sizeof g_png; i++) {
        x = x * 1103515245u + 12345u;
        g_png[i] = (uint8_t)(x >> 16);
    }
    memcpy(g_png, sig, sizeof sig);
    testsrv_blob = g_blob ? g_blob : g_png;
    testsrv_blob_len = g_blob ? g_blob_len : sizeof g_png;
    int hp = 0, pp = 0, bp = 0;
    E->http = testsrv_start(SRV_HTTP_FN, &hp);
    E->put = testsrv_start(SRV_PUT, &pp);
    E->blob = testsrv_start(SRV_BLOB, &bp);
    cc_mutex_lock(&G.mu);
    G.put_port = pp;
    G.blob_port = bp;
    cc_mutex_unlock(&G.mu);
    snprintf(E->base, sizeof E->base, "http://127.0.0.1:%d", hp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = E->base;
    cfg.data_dir = g_dir;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    E->c = E->http && E->put && E->blob ? cc_core_create(&cfg) : NULL;
    CHECK(E->c != NULL);
    return E->c != NULL;
}

static void env_down(env *E, testsrv_stats *put) {
    cc_core_destroy(E->c);
    if (E->blob) testsrv_stop(E->blob, NULL);
    if (E->put) testsrv_stop(E->put, put);
    if (E->http) testsrv_stop(E->http, NULL);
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

static int finish(env *E, elog *L, cc_req r, int ms) {
    WAIT(E->c, L, efinal(L, r) >= 0, ms);
    return efinal(L, r);
}

static int done_ok(env *E, elog *L, cc_req r, const char *needle) {
    CHECK(r != 0);
    int i = finish(E, L, r, 8000);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    if (needle) CHECK(i >= 0 && strstr(L->ev[i].payload, needle) != NULL);
    if (i >= 0 && (L->ev[i].kind != CC_EV_DONE || (needle && !strstr(L->ev[i].payload, needle))))
        fprintf(stderr, "  unexpected: %s %s\n", L->ev[i].message, L->ev[i].payload);
    return i;
}

static int failed(env *E, elog *L, cc_req r, const char *needle) {
    CHECK(r != 0);
    int i = finish(E, L, r, 8000);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_FAILED);
    if (needle) CHECK(i >= 0 && strstr(L->ev[i].payload, needle) != NULL);
    if (i >= 0 && needle && !strstr(L->ev[i].payload, needle)) fprintf(stderr, "  payload: %s\n", L->ev[i].payload);
    return i;
}

static bool has(const char *s, const char *needle) { return s && needle && strstr(s, needle) != NULL; }

static void packs_get(env *E, char *buf, size_t cap) { CHECK(cc_sticker_packs_get(E->c, buf, cap) > 0); }

/* p1：两张（i1 有对象键；i2 只有 image_url，按路径推）+ 一张别的包的（丢掉）+ 一张推不出键的（null）；p2：空包 */
static const char *k_my =
    "[{\"pack\":{\"id\":\"p1\",\"name\":\"Cats\",\"icon_object_key\":\" emoji-packs/p1/icon.png \",\"pack_type\":1,"
    "\"is_active\":true},\"items\":["
    "{\"id\":\"i1\",\"pack_id\":\"p1\",\"image_url\":\"https://cos.x/a\",\"image_object_key\":\"emoji-items/p1/i1.png\","
    "\"name\":\"smile\",\"sort_order\":1},"
    "{\"id\":\"i2\",\"pack_id\":\"p1\",\"image_url\":\"https://cos.x/bucket/emoji-items/p1/i%202.webp?sign=abc\",\"sort_order\":2},"
    "{\"id\":\"ix\",\"pack_id\":\"p9\",\"image_url\":\"https://cos.x/emoji-items/p9/x.png\",\"sort_order\":3},"
    "{\"id\":\"i3\",\"pack_id\":\"p1\",\"image_url\":\"https://cos.x/other/i3.png\",\"sort_order\":4}]},"
    "{\"pack\":{\"id\":\"p2\",\"name\":\"Empty\",\"pack_type\":0},\"items\":[]},"
    "{\"pack\":{\"id\":\"bad id\",\"name\":\"x\"},\"items\":[]}]";

static void set_my(const char *s) {
    cc_mutex_lock(&G.mu);
    snprintf(G.my, sizeof G.my, "%s", s);
    cc_mutex_unlock(&G.mu);
}

static bool load_packs(env *E, elog *L) {
    set_my(k_my);
    int i = done_ok(E, L, cc_sticker_packs_load(E->c), "\"count\":2");
    return i >= 0 && L->ev[i].kind == CC_EV_DONE;
}

/* 账号临时目录里 *-sticker.img 的个数 */
static int tmp_n;
static int tmp_fn(void *u, const char *name, uint64_t size, bool is_dir) {
    (void)u;
    (void)size;
    size_t n = strlen(name);
    if (!is_dir && n > 12 && !strcmp(name + n - 12, "-sticker.img")) tmp_n++;
    return 0;
}
static char acct_dir[1200];
static int acct_fn(void *u, const char *name, uint64_t size, bool is_dir) {
    (void)u;
    (void)size;
    if (is_dir) snprintf(acct_dir, sizeof acct_dir, "%s" SEP "accounts" SEP "%s", g_dir, name);
    return 0;
}
static int sticker_tmp_files(void) {
    char p[1300];
    snprintf(p, sizeof p, "%s" SEP "accounts", g_dir);
    acct_dir[0] = 0;
    cc_dir_list(p, acct_fn, NULL);
    if (!acct_dir[0]) return 0;
    snprintf(p, sizeof p, "%s" SEP "upload-tmp", acct_dir);
    tmp_n = 0;
    cc_dir_list(p, tmp_fn, NULL);
    return tmp_n;
}

/* ---------------------------------------------------------------- 纯函数 */

void test_stk_object_key(void) {
    char k[256];
    CHECK(cc_stk_object_key("  emoji-items/p/a.png\t", NULL, k, sizeof k));
    CHECK_STR(k, "emoji-items/p/a.png");
    CHECK(cc_stk_object_key("   ", "https://cos.x/emoji-packs/p/icon.png?x=1#y", k, sizeof k)); /* 空白键退回地址 */
    CHECK_STR(k, "emoji-packs/p/icon.png");
    CHECK(cc_stk_object_key(NULL, "https://cos.x/bucket/emoji-items/p/a%20b.webp?sign=1", k, sizeof k));
    CHECK_STR(k, "emoji-items/p/a b.webp"); /* 百分号解码 */
    CHECK(cc_stk_object_key(NULL, "emoji-items/p/c.gif?x", k, sizeof k)); /* 相对路径 */
    CHECK_STR(k, "emoji-items/p/c.gif");
    CHECK(cc_stk_object_key(NULL, "/emoji-items/p/d.png", k, sizeof k));
    CHECK_STR(k, "emoji-items/p/d.png");
    CHECK(!cc_stk_object_key(NULL, "https://cos.x/my-emoji-items/p/e.png", k, sizeof k)); /* 不在分段边界 */
    CHECK_STR(k, "");
    CHECK(!cc_stk_object_key(NULL, "https://emoji-items/", k, sizeof k)); /* 主机名不算路径 */
    CHECK(!cc_stk_object_key(NULL, "https://cos.x/other/a.png", k, sizeof k));
    CHECK(!cc_stk_object_key(NULL, NULL, k, sizeof k));
    CHECK(cc_stk_object_key(NULL, "https://cos.x/emoji-items/p/%ZZ.png", k, sizeof k)); /* 坏的 %：整串不解码 */
    CHECK_STR(k, "emoji-items/p/%ZZ.png");
    CHECK(cc_stk_object_key(NULL, "https://cos.x/emoji-items/p/%FF.png", k, sizeof k)); /* 解出非法 UTF-8：不解码 */
    CHECK_STR(k, "emoji-items/p/%FF.png");
    CHECK(!cc_stk_object_key(NULL, "https://cos.x/emoji-items/p/a.png", k, 8)); /* 放不下 */
    CHECK_STR(k, "");
}

/* ---------------------------------------------------------------- 我的贴纸包 */

void test_stk_packs(void) {
    s_reset();
    fresh();
    env E;
    elog *L = calloc(1, sizeof *L);
    char *buf = malloc(65536);
    if (!L || !buf || !env_up(&E)) {
        free(L);
        free(buf);
        return;
    }
    CHECK(cc_sticker_packs_load(E.c) == 0); /* 未登录 */
    CHECK(login_as(&E, L, "alice"));
    packs_get(&E, buf, 65536);
    CHECK(has(buf, "\"source\":\"none\""));
    int from = L->n;
    CHECK(load_packs(&E, L));
    WAIT(E.c, L, efind(L, CC_EV_STICKER_PACKS, 0, "\"source\":\"server\"", from) >= 0, 2000);
    CHECK(efind(L, CC_EV_STICKER_PACKS, 0, "\"count\":2,\"items\":3", from) >= 0);
    packs_get(&E, buf, 65536);
    CHECK(has(buf, "\"source\":\"server\""));
    CHECK(has(buf, "\"icon_object_key\":\"emoji-packs/p1/icon.png\""));
    CHECK(has(buf, "\"image_object_key\":\"emoji-items/p1/i1.png\""));
    CHECK(has(buf, "\"image_object_key\":\"emoji-items/p1/i 2.webp\""));
    CHECK(has(buf, "\"id\":\"i3\",\"name\":null,\"image_object_key\":null"));
    CHECK(!has(buf, "\"ix\"") && !has(buf, "bad id"));
    CHECK(has(buf, "\"truncated\":false"));
    char small[16];
    CHECK_INT(cc_sticker_packs_get(E.c, small, sizeof small), CC_ERR_TOO_BIG);
    CHECK_STR(small, "");

    /* 可添加 / 搜索：added 按缓存 */
    int i = done_ok(&E, L, cc_sticker_packs_available(E.c), "\"id\":\"p1\"");
    if (i >= 0) {
        CHECK(has(L->ev[i].payload, "\"id\":\"p1\",\"name\":\"Cats\""));
        CHECK(has(L->ev[i].payload, "\"added\":true"));
        CHECK(has(L->ev[i].payload, "\"icon_object_key\":\"emoji-packs/p3/icon.png\",\"pack_type\":1,\"added\":false"));
        CHECK(!has(L->ev[i].payload, "bad id"));
    }
    CHECK(cc_sticker_packs_search(E.c, "   ") == 0);
    CHECK(cc_sticker_packs_search(E.c, NULL) == 0);
    done_ok(&E, L, cc_sticker_packs_search(E.c, "  dogs "), "\"added\":false");
    char line[200];
    s_line_nth("GET /emoji-packs/search", 0, line, sizeof line);
    CHECK(has(line, "keyword=dogs") && !has(line, "%20"));

    /* 添加：成功后重拉 */
    CHECK(cc_sticker_pack_add(E.c, "bad id") == 0);
    CHECK(cc_sticker_pack_add(E.c, NULL) == 0);
    int my0 = s_count("GET /emoji-packs/my");
    set_my("[{\"pack\":{\"id\":\"p3\",\"name\":\"Dogs\",\"pack_type\":1},\"items\":[{\"id\":\"d1\",\"pack_id\":\"p3\","
           "\"image_object_key\":\"emoji-items/p3/d1.gif\",\"sort_order\":1}]}]");
    done_ok(&E, L, cc_sticker_pack_add(E.c, "p3"), "\"pack_id\":\"p3\",\"op\":\"add\",\"reloaded\":true");
    CHECK_INT(s_count("POST /emoji-packs/p3/add"), 1);
    CHECK_INT(s_count("GET /emoji-packs/my") - my0, 1);
    packs_get(&E, buf, 65536);
    CHECK(has(buf, "\"id\":\"d1\""));
    char key[256];
    CHECK_INT(cc_stk_item_key(NULL, "p3", "d1", key, sizeof key), CC_ERR_INVALID);

    /* 添加失败（未启用 400）：FAILED，不重拉 */
    cc_mutex_lock(&G.mu);
    G.add_status = 400;
    cc_mutex_unlock(&G.mu);
    my0 = s_count("GET /emoji-packs/my");
    failed(&E, L, cc_sticker_pack_add(E.c, "p4"), NULL);
    CHECK_INT(s_count("GET /emoji-packs/my"), my0);

    /* 移除：先就地删（事件），再重拉；重拉失败时 reloaded false，就地删的结果保留 */
    cc_mutex_lock(&G.mu);
    G.my_status = 500;
    cc_mutex_unlock(&G.mu);
    from = L->n;
    done_ok(&E, L, cc_sticker_pack_remove(E.c, "p3"), "\"op\":\"remove\",\"reloaded\":false");
    CHECK(efind(L, CC_EV_STICKER_PACKS, 0, "\"count\":0", from) >= 0);
    packs_get(&E, buf, 65536);
    CHECK(!has(buf, "\"p3\""));
    cc_mutex_lock(&G.mu);
    G.my_status = 200;
    G.remove_status = 404;
    cc_mutex_unlock(&G.mu);
    failed(&E, L, cc_sticker_pack_remove(E.c, "p3"), "\"status\":404");

    /* 缓存：重开核心、登录后先显示上次的（source cache），没加载前不拉服务端 */
    CHECK(load_packs(&E, L));
    env_down(&E, NULL);
    L->n = 0;
    CHECK(env_up(&E));
    my0 = s_count("GET /emoji-packs/my");
    CHECK(login_as(&E, L, "alice"));
    WAIT(E.c, L, efind(L, CC_EV_STICKER_PACKS, 0, "\"source\":\"cache\"", 0) >= 0, 2000);
    packs_get(&E, buf, 65536);
    CHECK(has(buf, "\"source\":\"cache\"") && has(buf, "\"image_object_key\":\"emoji-items/p1/i1.png\""));
    CHECK_INT(s_count("GET /emoji-packs/my"), my0);
    /* 读出的缓存也能发：对象键可查 */
    CHECK_INT(cc_send_sticker(E.c, "r1", "p1", "i3", NULL, NULL, 0), 0); /* 没有对象键 */
    CHECK_INT(cc_send_sticker(E.c, "r1", "p1", "nope", NULL, NULL, 0), 0);
    CHECK_INT(cc_send_sticker(E.c, "r1", "p9", "ix", NULL, NULL, 0), 0); /* 被丢掉的别包贴纸 */
    /* 932899a92 复核（低）：列表来自缓存时移除，重拉失败也要就地删掉 */
    cc_mutex_lock(&G.mu);
    G.my_status = 500;
    G.remove_status = 200;
    cc_mutex_unlock(&G.mu);
    done_ok(&E, L, cc_sticker_pack_remove(E.c, "p2"), "\"op\":\"remove\",\"reloaded\":false");
    packs_get(&E, buf, 65536);
    CHECK(has(buf, "\"source\":\"cache\"") && !has(buf, "\"id\":\"p2\"") && has(buf, "\"id\":\"p1\""));
    cc_mutex_lock(&G.mu);
    G.my_status = 200;
    cc_mutex_unlock(&G.mu);

    /* 换账号：bob 看不到 alice 的缓存 */
    cc_req lo = cc_auth_logout(E.c);
    WAIT(E.c, L, efinal(L, lo) >= 0, 5000);
    CHECK(login_as(&E, L, "bob"));
    packs_get(&E, buf, 65536);
    CHECK(has(buf, "\"source\":\"none\"") && has(buf, "\"packs\":[]"));
    lo = cc_auth_logout(E.c);
    WAIT(E.c, L, efinal(L, lo) >= 0, 5000);
    /* 手动退出删缓存：alice 再登录没有缓存 */
    CHECK(login_as(&E, L, "alice"));
    cc_sleep_ms(50);
    packs_get(&E, buf, 65536);
    CHECK(has(buf, "\"source\":\"none\""));
    env_down(&E, NULL);
    free(L);
    free(buf);
}

/* 坏缓存忽略；上限截断；进行中的加载在退出后作废 */
void test_stk_cache_limits(void) {
    s_reset();
    fresh();
    env E;
    elog *L = calloc(1, sizeof *L);
    char *buf = malloc(1 << 20);
    char *big = malloc(1 << 20);
    if (!L || !buf || !big || !env_up(&E)) {
        free(L);
        free(buf);
        free(big);
        return;
    }
    CHECK(login_as(&E, L, "alice"));
    CHECK(load_packs(&E, L));
    env_down(&E, NULL);
    /* 坏缓存：改坏 stickers.dat */
    char p[1300];
    snprintf(p, sizeof p, "%s" SEP "accounts", g_dir);
    acct_dir[0] = 0;
    cc_dir_list(p, acct_fn, NULL);
    snprintf(p, sizeof p, "%s" SEP "stickers.dat", acct_dir);
    CHECK(cc_path_exists(p));
    CHECK_INT(cc_file_write_atomic(p, "{\"v\":2,\"packs\":[]}", 19), 0);
    L->n = 0;
    CHECK(env_up(&E));
    CHECK(login_as(&E, L, "alice"));
    cc_sleep_ms(50);
    packs_get(&E, buf, 1 << 20);
    CHECK(has(buf, "\"source\":\"none\""));

    /* 上限：201 个包 → 只留 200，truncated */
    size_t n = 0;
    n += (size_t)snprintf(big + n, (1 << 20) - n, "[");
    for (int k = 0; k < STK_PACKS_MAX + 1; k++)
        n += (size_t)snprintf(big + n, (1 << 20) - n, "%s{\"pack\":{\"id\":\"q%d\"},\"items\":[]}", k ? "," : "", k);
    snprintf(big + n, (1 << 20) - n, "]");
    CHECK(strlen(big) < sizeof G.my);
    set_my(big);
    int from = L->n;
    done_ok(&E, L, cc_sticker_packs_load(E.c), "\"count\":200,\"items\":0,\"truncated\":true");
    CHECK(efind(L, CC_EV_STICKER_PACKS, 0, "\"truncated\":true", from) >= 0);
    packs_get(&E, buf, 1 << 20);
    CHECK(has(buf, "\"truncated\":true") && has(buf, "\"id\":\"q199\"") && !has(buf, "\"id\":\"q200\""));
    /* 单包贴纸上限（合计 STK_ITEMS_MAX 的剩余额度）：规范化函数 */
    size_t items = 0;
    bool trunc = false;
    const char *pk = "{\"pack\":{\"id\":\"p\",\"name\":\"n\"},\"items\":[{\"id\":\"a\"},{\"id\":\"b\"},{\"id\":\"c\"}]}";
    cj_doc *d = cj_read(pk, strlen(pk), NULL);
    char *pj = cc_stk_norm_pack(cj_doc_get_root(d), 2, &items, &trunc);
    CHECK(pj != NULL && trunc && items == 2);
    CHECK(pj && has(pj, "\"id\":\"b\"") && !has(pj, "\"id\":\"c\""));
    free(pj);
    trunc = false;
    pj = cc_stk_norm_pack(cj_doc_get_root(d), 3, &items, &trunc);
    CHECK(pj != NULL && !trunc && items == 3);
    free(pj);
    cj_doc_free(d);
    /* 932899a92 复核（低）：超长字段不再静默变 null——名称在字符边界截断并标 truncated；对象键放不下时整项不列 */
    {
        size_t cap = 4 * STK_KEY_MAX + 512;
        char *lp = malloc(cap), *lname = malloc(STK_KEY_MAX + 8), *lkey = malloc(STK_KEY_MAX + 8);
        if (lp && lname && lkey) {
            size_t q = 0;
            while (q + 3 <= STK_KEY_MAX + 2) { /* “中”3 字节：最后一个跨过上限 */
                memcpy(lname + q, "\xe4\xb8\xad", 3);
                q += 3;
            }
            lname[q] = 0;
            memset(lkey, 'k', STK_KEY_MAX + 4);
            lkey[STK_KEY_MAX + 4] = 0;
            snprintf(lp, cap,
                     "{\"pack\":{\"id\":\"p\",\"name\":\"n\"},\"items\":[{\"id\":\"a\",\"name\":\"%s\","
                     "\"image_object_key\":\"emoji-items/a.png\"},{\"id\":\"b\",\"image_object_key\":\"%s\"}]}",
                     lname, lkey);
            d = cj_read(lp, strlen(lp), NULL);
            trunc = false;
            pj = cc_stk_norm_pack(cj_doc_get_root(d), 10, &items, &trunc);
            CHECK(pj && trunc && items == 1);
            CHECK(pj && has(pj, "\"id\":\"a\"") && !has(pj, "\"id\":\"b\"") && !has(pj, "\"name\":null"));
            if (pj) { /* 截断后仍是合法 UTF-8 */
                cj_doc *d2 = cj_read(pj, strlen(pj), NULL);
                CHECK(d2 != NULL);
                cj_doc_free(d2);
            }
            free(pj);
            cj_doc_free(d);
        }
        free(lp);
        free(lname);
        free(lkey);
    }
    pk = "{\"pack\":{\"id\":\"bad id\"},\"items\":[]}";
    d = cj_read(pk, strlen(pk), NULL);
    CHECK(cc_stk_norm_pack(cj_doc_get_root(d), 3, &items, &trunc) == NULL);
    cj_doc_free(d);

    /* 进行中的加载被取消：FAILED cancelled，不留结果 */
    set_my(k_my);
    cc_mutex_lock(&G.mu);
    G.my_delay = 400;
    cc_mutex_unlock(&G.mu);
    int my0 = s_count("GET /emoji-packs/my");
    cc_req r = cc_sticker_packs_load(E.c);
    WAIT(E.c, L, s_count("GET /emoji-packs/my") > my0, 3000);
    CHECK(cc_cancel(E.c, r));
    failed(&E, L, r, "cancelled");
    CHECK_INT(efinals(L, r), 1);
    packs_get(&E, buf, 1 << 20);
    CHECK(has(buf, "\"id\":\"q0\"") && !has(buf, "\"id\":\"i1\"")); /* 还是上一次的 */
    /* 排着的加载随退出作废：退出后才执行，以取消结束，不写进下一个账号 */
    cc_mutex_lock(&G.mu);
    G.my_delay = 0;
    cc_mutex_unlock(&G.mu);
    r = cc_sticker_packs_load(E.c);
    cc_req lo = cc_auth_logout(E.c);
    cc_req r2 = cc_sticker_packs_load(E.c); /* 退出已排队：会话还在，排在退出之后执行 */
    WAIT(E.c, L, efinal(L, r) >= 0 && efinal(L, lo) >= 0 && (r2 == 0 || efinal(L, r2) >= 0), 5000);
    done_ok(&E, L, r, "\"count\":2");
    if (r2) failed(&E, L, r2, "cancelled");
    CHECK(login_as(&E, L, "bob"));
    packs_get(&E, buf, 1 << 20);
    CHECK(has(buf, "\"source\":\"none\""));
    env_down(&E, NULL);
    free(L);
    free(buf);
    free(big);
}

/* ---------------------------------------------------------------- 发贴纸 */

static void sha_hex(const void *data, size_t n, char out[65]) {
    uint8_t d[32];
    cc_sha256(data, n, d);
    cc_hex_lower(d, 32, out);
    out[64] = 0;
}

void test_stk_send(void) {
    s_reset();
    fresh();
    env E;
    elog *L = calloc(1, sizeof *L);
    if (!L || !env_up(&E)) {
        free(L);
        return;
    }
    CHECK(cc_send_sticker(E.c, "r1", "p1", "i1", NULL, NULL, 0) == 0); /* 未登录 */
    CHECK(login_as(&E, L, "alice"));
    CHECK(cc_send_sticker(E.c, "r1", "p1", "i1", NULL, NULL, 0) == 0); /* 还没加载 */
    CHECK(load_packs(&E, L));
    char lid[64];
    CHECK(cc_send_sticker(E.c, "r1", "p1", "i1", NULL, lid, 8) == 0); /* local_id 放不下 */
    CHECK(cc_send_sticker(E.c, "bad room", "p1", "i1", NULL, lid, sizeof lid) == 0);
    cc_req r = cc_send_sticker(E.c, "r1", "p1", "i1", NULL, lid, sizeof lid);
    CHECK(r != 0 && !strncmp(lid, "local-", 6));
    int i = done_ok(&E, L, r, "\"state\":\"sent\"");
    (void)i;
    CHECK_INT(efinals(L, r), 1);
    /* 原图：经 download-url 换签名（object_key、3600 秒），下载一次 */
    char line[200], body[2000];
    s_line_nth("GET /emoji-packs/download-url", 0, line, sizeof line);
    CHECK(has(line, "object_key=emoji-items%2Fp1%2Fi1.png") || has(line, "object_key=emoji-items/p1/i1.png"));
    CHECK(has(line, "expires_in_seconds=3600"));
    CHECK_INT(testsrv_blob_gets, 1);
    /* 原样上传：签名里的大小与 SHA-256 与原图一致，按文件头定 mime */
    char sha[65];
    sha_hex(g_png, sizeof g_png, sha);
    s_body_nth("POST /rooms/r1/messages/attachments/signature", 0, body, sizeof body);
    CHECK(has(body, sha));
    CHECK(has(body, "\"file_size\":3001"));
    CHECK(has(body, "\"content_type\":\"image/png\""));
    /* 发消息：图片带 extra.sticker，带幂等键 */
    CHECK_INT(s_posts(), 1);
    s_post_body(0, body, sizeof body);
    CHECK(has(body, "\"type\":\"image\""));
    CHECK(has(body, "\"extra\":{\"sticker\":{\"pack_id\":\"p1\",\"item_id\":\"i1\"}}"));
    CHECK(has(body, "\"name\":\"sticker.png\""));
    CHECK(has(body, lid + 6));
    CHECK_INT(sticker_tmp_files(), 0); /* 临时原图已删 */

    /* 再发同一张：7 天磁盘缓存命中，不再下载；i2 的扩展名猜 webp，按文件头改成 png */
    int dl0 = s_count("GET /emoji-packs/download-url");
    r = cc_send_sticker(E.c, "r1", "p1", "i1", NULL, lid, sizeof lid);
    done_ok(&E, L, r, "\"state\":\"sent\"");
    CHECK_INT(testsrv_blob_gets, 1);
    CHECK_INT(s_count("GET /emoji-packs/download-url"), dl0);
    r = cc_send_sticker(E.c, "r1", "p1", "i2", NULL, lid, sizeof lid);
    done_ok(&E, L, r, "\"state\":\"sent\"");
    CHECK_INT(testsrv_blob_gets, 2);
    s_post_body(2, body, sizeof body);
    CHECK(has(body, "\"item_id\":\"i2\"") && has(body, "\"name\":\"sticker.png\""));
    CHECK_INT(sticker_tmp_files(), 0);
    env_down(&E, NULL);
    free(L);
}

/* 服务端拒贴纸（400 / 403）：去掉标记、同一幂等键按普通图片重发；500 不回退；原图 404 */
void test_stk_fallback(void) {
    s_reset();
    fresh();
    env E;
    elog *L = calloc(1, sizeof *L);
    if (!L || !env_up(&E)) {
        free(L);
        return;
    }
    CHECK(login_as(&E, L, "alice"));
    CHECK(load_packs(&E, L));
    char lid[64], b0[2000], b1[2000];
    const int sts[2] = { 400, 403 };
    for (int k = 0; k < 2; k++) {
        cc_mutex_lock(&G.mu);
        G.posts = 0;
        memset(G.msg_status, 0, sizeof G.msg_status);
        G.msg_status[0] = sts[k];
        cc_mutex_unlock(&G.mu);
        int base = s_posts();
        cc_req r = cc_send_sticker(E.c, "r1", "p1", "i1", NULL, lid, sizeof lid);
        done_ok(&E, L, r, "\"state\":\"sent\"");
        CHECK_INT(efinals(L, r), 1);
        CHECK_INT(s_posts() - base, 2);
        /* 两次请求：第一次带贴纸标记，第二次去掉，幂等键相同 */
        s_post_body(base, b0, sizeof b0);
        s_post_body(base + 1, b1, sizeof b1);
        CHECK(has(b0, "\"extra\":{\"sticker\""));
        CHECK(!has(b1, "\"extra\"") && !has(b1, "sticker\":"));
        CHECK(has(b0, lid + 6) && has(b1, lid + 6));
        CHECK(has(b1, "\"type\":\"image\"") && has(b1, "\"key\":\"att/k"));
    }
    /* 932899a92 复核（低）：先 503（不确定、幂等重试），重试拿到 400——按这一次的结果回退（同 iOS） */
    cc_mutex_lock(&G.mu);
    G.posts = 0;
    memset(G.msg_status, 0, sizeof G.msg_status);
    G.msg_status[0] = 503;
    G.msg_status[1] = 400;
    cc_mutex_unlock(&G.mu);
    int b503 = s_posts();
    cc_req r503 = cc_send_sticker(E.c, "r1", "p1", "i1", NULL, lid, sizeof lid);
    done_ok(&E, L, r503, "\"state\":\"sent\"");
    CHECK_INT(s_posts() - b503, 3);
    s_post_body(b503 + 2, b1, sizeof b1);
    CHECK(!has(b1, "sticker\":") && has(b1, "\"type\":\"image\""));
    /* 其他拒绝（422）：不回退，一次请求，带贴纸标记 */
    cc_mutex_lock(&G.mu);
    G.posts = 0;
    for (int q = 0; q < 4; q++) G.msg_status[q] = 422;
    cc_mutex_unlock(&G.mu);
    int base = s_posts();
    cc_req r = cc_send_sticker(E.c, "r1", "p1", "i1", NULL, lid, sizeof lid);
    failed(&E, L, r, NULL);
    CHECK_INT(s_posts() - base, 1);
    s_post_body(base, b0, sizeof b0);
    CHECK(has(b0, "\"extra\":{\"sticker\""));
    /* 回退后仍被拒：只回退一次 */
    cc_mutex_lock(&G.mu);
    G.posts = 0;
    for (int q = 0; q < 4; q++) G.msg_status[q] = 403;
    cc_mutex_unlock(&G.mu);
    base = s_posts();
    r = cc_send_sticker(E.c, "r1", "p1", "i1", NULL, lid, sizeof lid);
    failed(&E, L, r, "\"status\":403");
    CHECK_INT(s_posts() - base, 2);
    /* 重发：条目已去掉贴纸标记（同一请求体、同一幂等键），成功 */
    cc_mutex_lock(&G.mu);
    G.posts = 0;
    memset(G.msg_status, 0, sizeof G.msg_status);
    cc_mutex_unlock(&G.mu);
    base = s_posts();
    cc_req rr = cc_send_retry(E.c, "r1", lid);
    done_ok(&E, L, rr, "\"state\":\"sent\"");
    CHECK_INT(s_posts() - base, 1);
    s_post_body(base, b0, sizeof b0);
    CHECK(!has(b0, "\"extra\"") && has(b0, lid + 6));

    /* 原图不存在（download-url 404）：FAILED sticker_not_found，不签名、不发 */
    cc_mutex_lock(&G.mu);
    G.dl_status = 404;
    cc_mutex_unlock(&G.mu);
    int sg = s_count("POST /rooms/r1/messages/attachments/signature");
    r = cc_send_sticker(E.c, "r1", "p1", "i2", NULL, lid, sizeof lid);
    failed(&E, L, r, "sticker_not_found");
    CHECK_INT(s_count("POST /rooms/r1/messages/attachments/signature"), sg);
    CHECK_INT(sticker_tmp_files(), 0);
    /* 原图恢复后重发同一条：取到、发出 */
    cc_mutex_lock(&G.mu);
    G.dl_status = 200;
    cc_mutex_unlock(&G.mu);
    rr = cc_send_retry(E.c, "r1", lid);
    done_ok(&E, L, rr, "\"state\":\"sent\"");
    CHECK_INT(sticker_tmp_files(), 0);
    env_down(&E, NULL);
    free(L);
}

/* 取消（取原图期间）与退出：请求恰好一个终态，临时文件不留 */
void test_stk_cancel(void) {
    s_reset();
    fresh();
    env E;
    elog *L = calloc(1, sizeof *L);
    if (!L || !env_up(&E)) {
        free(L);
        return;
    }
    CHECK(login_as(&E, L, "alice"));
    CHECK(load_packs(&E, L));
    cc_mutex_lock(&G.mu);
    G.dl_delay = 600;
    cc_mutex_unlock(&G.mu);
    char lid[64];
    cc_req r = cc_send_sticker(E.c, "r1", "p1", "i1", NULL, lid, sizeof lid);
    CHECK(r != 0);
    WAIT(E.c, L, s_count("GET /emoji-packs/download-url") >= 1, 3000);
    CHECK(cc_cancel(E.c, r));
    failed(&E, L, r, "cancelled");
    CHECK_INT(efinals(L, r), 1);
    CHECK_INT(s_count("POST /rooms/r1/messages/attachments/signature"), 0);
    CHECK_INT(sticker_tmp_files(), 0);
    /* 丢弃失败的这条 */
    cc_req d = cc_send_discard(E.c, "r1", lid);
    done_ok(&E, L, d, "\"discarded\"");

    /* 退出：进行中的取原图被取消，请求以取消结束 */
    r = cc_send_sticker(E.c, "r1", "p1", "i2", NULL, lid, sizeof lid);
    CHECK(r != 0);
    WAIT(E.c, L, s_count("GET /emoji-packs/download-url") >= 2, 3000);
    cc_req lo = cc_auth_logout(E.c);
    WAIT(E.c, L, efinal(L, r) >= 0 && efinal(L, lo) >= 0, 5000);
    failed(&E, L, r, "cancelled");
    CHECK_INT(efinals(L, r), 1);
    CHECK_INT(s_count("POST /rooms/r1/messages/attachments/signature"), 0);
    env_down(&E, NULL);
    free(L);
}

/* 真图（2000×1000 不透明 PNG：按普通图片会缩小并转 JPEG）：贴纸原样上传，字节与原图一致；照常带缩略图 */
void test_stk_send_original(void) {
    if (!strcmp(cc_imgc_backend(), "无")) {
        fprintf(stderr, "  （本平台没有系统图片编解码：跳过）\n");
        return;
    }
    s_reset();
    fresh();
    char path[1100];
    snprintf(path, sizeof path, "%s" SEP "big.png", g_dir);
    cc_imgc_px px;
    memset(&px, 0, sizeof px);
    px.w = 2000;
    px.h = 1000;
    px.rgba = malloc((size_t)px.w * (size_t)px.h * 4);
    if (!px.rgba) return;
    for (int y = 0; y < px.h; y++)
        for (int x = 0; x < px.w; x++) {
            uint8_t *q = px.rgba + ((size_t)y * (size_t)px.w + (size_t)x) * 4;
            q[0] = (uint8_t)(x * 255 / px.w);
            q[1] = (uint8_t)(y * 255 / px.h);
            q[2] = (uint8_t)((x ^ y) & 0xFF);
            q[3] = 255;
        }
    CHECK_INT(cc_imgc_encode(&px, true, 0, path), CC_IMGC_OK);
    free(px.rgba);
    char *data = NULL;
    size_t n = 0;
    CHECK_INT(cc_file_read_all(path, (size_t)64 << 20, &data, &n), 0);
    if (!data) return;
    g_blob = (uint8_t *)data;
    g_blob_len = n;
    env E;
    elog *L = calloc(1, sizeof *L);
    bool up = L && env_up(&E);
    g_blob = NULL;
    if (!up) {
        free(L);
        free(data);
        return;
    }
    CHECK(login_as(&E, L, "alice"));
    CHECK(load_packs(&E, L));
    char lid[64];
    done_ok(&E, L, cc_send_sticker(E.c, "r1", "p1", "i1", NULL, lid, sizeof lid), "\"state\":\"sent\"");
    char sha[65], fs[48];
    sha_hex(data, n, sha);
    snprintf(fs, sizeof fs, "\"file_size\":%zu", n);
    int hit = 0, thumbs = 0;
    for (int k = 0;; k++) {
        char b[2000];
        s_body_nth("POST /rooms/r1/messages/attachments/signature", k, b, sizeof b);
        if (!b[0]) break;
        hit += has(b, sha) && has(b, fs) && has(b, "\"content_type\":\"image/png\"");
        thumbs += has(b, "thumbnail");
    }
    CHECK_INT(hit, 1);
    CHECK_INT(thumbs, 1);
    char body[2000];
    s_post_body(0, body, sizeof body);
    CHECK(has(body, "\"extra\":{\"sticker\":{\"pack_id\":\"p1\",\"item_id\":\"i1\"}}") && has(body, "\"thumbnail_key\""));
    CHECK(has(body, "\"width\":2000") && has(body, "\"height\":1000"));
    testsrv_stats st;
    memset(&st, 0, sizeof st);
    env_down(&E, &st);
    CHECK_INT(st.put_len, n); /* 最后一次 PUT 是原图（缩略图先传） */
    free(L);
    free(data);
}
