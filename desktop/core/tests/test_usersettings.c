/* 服务端保存的用户设置（022 T050 核心部分）：纯函数（修改规范化、例外名单规范化与请求体）、模块单测（假宿主：
 * WS 合并按 updated_at、在途字段只更新回滚基准、乐观更新与逐字段回滚、会话隔离），以及经核心 + 环回假服务端
 * （SRV_HTTP_FN）驱动：加载、乐观修改成功 / 失败回滚、两次修改交错、通知重置（会话列表重同步）、老服务端 404、
 * 缓存落盘与下次登录先显示、手动退出删除、换账号隔离、隐私例外名单、隐私政策、退出时进行中的请求作废。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/thread.h"
#include "../src/usersettings.h"
#include "test.h"
#include "wssrv.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static bool has(const char *s, const char *needle) { return s && needle && strstr(s, needle) != NULL; }

#define U1 "11111111-1111-1111-1111-111111111111"
#define U2 "22222222-2222-2222-2222-222222222222"
#define U3 "33333333-3333-3333-3333-333333333333"

/* ---------------------------------------------------------------- 纯函数 */

void test_us_pure(void) {
    char *p = cc_us_patch_norm("{\"phone_visibility\":2,\"notify_group\":false}", NULL);
    CHECK(p && !strcmp(p, "{\"phone_visibility\":2,\"notify_group\":false}"));
    free(p);
    CHECK(cc_us_patch_norm("{\"phone_visibility\":3}", NULL) == NULL);  /* 只收 0/1/2 */
    CHECK(cc_us_patch_norm("{\"phone_visibility\":-1}", NULL) == NULL);
    CHECK(cc_us_patch_norm("{\"phone_visibility\":true}", NULL) == NULL);
    CHECK(cc_us_patch_norm("{\"notify_group\":1}", NULL) == NULL);
    CHECK(cc_us_patch_norm("{\"theme\":1}", NULL) == NULL);             /* 未知键（服务端 400） */
    CHECK(cc_us_patch_norm("{}", NULL) == NULL);
    CHECK(cc_us_patch_norm("[]", NULL) == NULL);
    CHECK(cc_us_patch_norm(NULL, NULL) == NULL);
    CHECK(cc_us_patch_norm("{\"notify_group\":true,\"notify_group\":false}", NULL) == NULL); /* 重复键 */
    p = cc_us_patch_norm("{\"translate_target_lang\":\"ZH-cn\",\"translate_skip_langs\":[\"en\",\" EN-gb \",\"es-419\"]}", NULL);
    CHECK(p && !strcmp(p, "{\"translate_target_lang\":\"zh\",\"translate_skip_langs\":[\"en\",\"es\"]}"));
    free(p);
    p = cc_us_patch_norm("{\"translate_target_lang\":null,\"translate_skip_langs\":[]}", NULL);
    CHECK(p && !strcmp(p, "{\"translate_target_lang\":null,\"translate_skip_langs\":[]}"));
    free(p);
    CHECK(cc_us_patch_norm("{\"translate_target_lang\":\"fr\"}", NULL) == NULL);
    CHECK(cc_us_patch_norm("{\"translate_target_lang\":\"zhx\"}", NULL) == NULL);
    CHECK(cc_us_patch_norm("{\"translate_target_lang\":\"zh-\"}", NULL) == NULL); /* 分隔符后没有地区 */
    CHECK(cc_us_patch_norm("{\"translate_skip_langs\":\"zh\"}", NULL) == NULL);
    /* 与服务端 Lang::parse 同一张白名单：其余地区写法与下划线拒绝 */
    static const char *const bad_lang[] = { "zh-TW", "zh-Hant", "es-ES", "en_US", "en-", "" };
    for (size_t i = 0; i < sizeof bad_lang / sizeof bad_lang[0]; i++) {
        char j[80];
        snprintf(j, sizeof j, "{\"translate_target_lang\":\"%s\"}", bad_lang[i]);
        CHECK(cc_us_patch_norm(j, NULL) == NULL);
    }
    p = cc_us_patch_norm("{\"translate_target_lang\":\"zh-Hans\",\"translate_skip_langs\":[\"ES-mx\",\"en-us\"]}", NULL);
    CHECK(p && !strcmp(p, "{\"translate_target_lang\":\"zh\",\"translate_skip_langs\":[\"es\",\"en\"]}"));
    free(p);
    int why = -1;
    CHECK(cc_us_patch_norm("{\"theme\":1}", &why) == NULL);
    CHECK_INT(why, CC_US_CHECK_INVALID);
    char big[400] = "{\"translate_skip_langs\":[";
    for (int i = 0; i < US_SKIP_LANGS_MAX + 1; i++) strcat(big, i ? ",\"en\"" : "\"en\"");
    strcat(big, "]}");
    CHECK(cc_us_patch_norm(big, &why) == NULL); /* 去重前就超过 20 个：服务端 400 */
    CHECK_INT(why, CC_US_CHECK_TOO_MANY);
    CHECK_INT(cc_user_settings_patch_check(big), CC_US_CHECK_TOO_MANY);
    CHECK_INT(cc_user_settings_patch_check("{\"notify_group\":1}"), CC_US_CHECK_INVALID);
    CHECK_INT(cc_user_settings_patch_check("{\"notify_group\":true}"), CC_US_CHECK_OK);

    char *l = cc_us_px_list_norm("[\"" U2 "\",\"22222222-2222-2222-2222-22222222222A\",\"" U2 "\"]", U1, NULL);
    CHECK(l && !strcmp(l, "[\"" U2 "\",\"22222222-2222-2222-2222-22222222222a\"]"));
    free(l);
    l = cc_us_px_list_norm(NULL, U1, NULL);
    CHECK(l && !strcmp(l, "[]"));
    free(l);
    CHECK(cc_us_px_list_norm("[\"" U1 "\"]", U1, &why) == NULL); /* 不含本人 */
    CHECK_INT(why, CC_US_CHECK_SELF);
    CHECK(cc_us_px_list_norm("[\"11111111-1111-1111-1111-11111111111\"]", U3, NULL) == NULL);
    CHECK(cc_us_px_list_norm("[1]", U1, &why) == NULL);
    CHECK_INT(why, CC_US_CHECK_BAD_ID);
    CHECK(cc_us_px_list_norm("{}", U1, NULL) == NULL);
    char *many = malloc(40 * 202 + 8);
    strcpy(many, "[");
    for (int i = 0; i < US_PX_MAX + 1; i++) {
        char id[48];
        snprintf(id, sizeof id, "%s\"00000000-0000-0000-0000-%012d\"", i ? "," : "", i);
        strcat(many, id);
    }
    strcat(many, "]");
    CHECK(cc_us_px_list_norm(many, U1, &why) == NULL); /* 去重后 201 个 */
    CHECK_INT(why, CC_US_CHECK_TOO_MANY);
    CHECK_INT(cc_privacy_exceptions_check(NULL, many, NULL), CC_US_CHECK_TOO_MANY);
    strcpy(many, "[");
    for (int i = 0; i < US_PX_MAX; i++) { /* 恰好 200 个：可以 */
        char id[48];
        snprintf(id, sizeof id, "%s\"00000000-0000-0000-0000-%012d\"", i ? "," : "", i);
        strcat(many, id);
    }
    strcat(many, "]");
    l = cc_us_px_list_norm(many, U1, &why);
    CHECK(l != NULL);
    CHECK_INT(why, CC_US_CHECK_OK);
    free(l);
    free(many);
    char *b = cc_us_px_body("[\"" U2 "\"]", NULL, U1, NULL);
    CHECK(b && !strcmp(b, "{\"always_allow\":[\"" U2 "\"],\"never_allow\":[]}"));
    free(b);
    CHECK(cc_us_px_body("[\"" U2 "\"]", "[\"" U3 "\",\"22222222-2222-2222-2222-222222222222\"]", U1, &why) == NULL); /* 相交 */
    CHECK_INT(why, CC_US_CHECK_OVERLAP);
    CHECK_INT(cc_privacy_exceptions_check(NULL, "[\"" U2 "\"]", "[\"" U2 "\"]"), CC_US_CHECK_OVERLAP);
    CHECK(cc_us_px_body("[\"x\"]", NULL, U1, NULL) == NULL);
}

/* ---------------------------------------------------------------- 模块单测（假宿主） */

static struct {
    uint64_t sess;
    int status;      /* 下一次 call 的状态（0 = 200） */
    char body[2000]; /* 下一次 call 的响应体 */
    char last_method[8], last_path[100], last_json[600];
    int calls, changed, done, failed, enq, resync;
} U;

static int u_call(void *ctx, const cc_api_req *q, cc_api_result *r) {
    (void)ctx;
    U.calls++;
    snprintf(U.last_method, sizeof U.last_method, "%s", q->method ? q->method : "GET");
    snprintf(U.last_path, sizeof U.last_path, "%s", q->path);
    snprintf(U.last_json, sizeof U.last_json, "%s", q->json ? q->json : "");
    memset(r, 0, sizeof *r);
    r->status = U.status ? U.status : 200;
    if (U.status && U.status != 200) {
        r->fail = CC_FAIL_UNKNOWN;
        return CC_ERR_REJECTED;
    }
    r->doc = cj_read(U.body, strlen(U.body), NULL);
    r->payload = cj_doc_get_root(r->doc);
    return 0;
}
static uint64_t u_session(void *ctx, char *uid, size_t cap) {
    (void)ctx;
    if (uid && cap) snprintf(uid, cap, "%s", U1);
    return U.sess;
}
static void u_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    (void)ctx;
    (void)req;
    (void)code;
    if (kind == CC_EV_USER_SETTINGS) U.changed++;
    if (kind == CC_EV_DONE) U.done++;
    free(message);
    free(payload);
}
static void u_emit_fail(void *ctx, cc_req req, const cc_api_result *r, const char *extra) {
    (void)ctx;
    (void)req;
    (void)r;
    (void)extra;
    U.failed++;
}
static void u_fail_local(void *ctx, cc_req req, int fail, int code, const char *msg) {
    (void)ctx;
    (void)req;
    (void)fail;
    (void)code;
    (void)msg;
    U.failed++;
}
static bool u_enqueue(void *ctx, int kind, const char *a, int code, uint64_t sess) {
    (void)ctx;
    (void)kind;
    (void)a;
    (void)code;
    (void)sess;
    U.enq++;
    return true;
}
static void u_resync(void *ctx, uint64_t sess) {
    (void)ctx;
    (void)sess;
    U.resync++;
}

static void u_get(cc_us *s, char *buf, size_t cap) { CHECK(cc_us_get(s, buf, cap) > 0); }

void test_us_unit(void) {
    memset(&U, 0, sizeof U);
    U.sess = 7;
    cc_us_host h;
    memset(&h, 0, sizeof h);
    h.call = u_call;
    h.session = u_session;
    h.emit = u_emit;
    h.emit_fail = u_emit_fail;
    h.fail_local = u_fail_local;
    h.enqueue = u_enqueue;
    h.resync = u_resync;
    cc_us *s = cc_us_new(&h);
    if (!s) return;
    char buf[4000];
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"source\":\"none\",\"supported\":null"));
    CHECK_INT(cc_us_patch_begin(s, "{\"notify_group\":false}", 7), 0); /* 没加载过：不乐观更新 */

    /* 加载 */
    snprintf(U.body, sizeof U.body,
             "{\"phone_visibility\":1,\"notify_group\":true,\"notify_private\":true,\"read_receipts_enabled\":true,"
             "\"translate_target_lang\":\"es\",\"translate_skip_langs\":[\"zh\"],\"bogus\":1,\"last_seen_visibility\":\"x\","
             "\"updated_at\":\"2026-12-08T10:00:00.000001Z\"}");
    cc_us_run(s, CC_US_CMD_LOAD, 1, NULL, 0, 7, NULL);
    CHECK_INT(U.done, 1);
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"source\":\"server\",\"supported\":true"));
    CHECK(has(buf, "\"phone_visibility\":1") && has(buf, "\"translate_skip_langs\":[\"zh\"]"));
    CHECK(!has(buf, "bogus") && !has(buf, "last_seen_visibility")); /* 类型不对的字段忽略 */

    /* 乐观：A 改 notify_group，B 再改 notify_group 与 phone_visibility */
    int a = cc_us_patch_begin(s, "{\"notify_group\":false}", 7);
    CHECK(a > 0);
    CHECK_INT(cc_us_patch_begin(s, "{\"notify_group\":false}", 8), 0); /* 会话不符 */
    int b = cc_us_patch_begin(s, "{\"notify_group\":true,\"phone_visibility\":2}", 7);
    CHECK(b > a);
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"pending\":[\"phone_visibility\",\"notify_group\"]"));
    CHECK(has(buf, "\"phone_visibility\":2"));
    /* WS 推来更新的设置（别的设备改了 phone_visibility=0、notify_private=false）：在途字段只更新基准 */
    cc_us_run(s, CC_US_CMD_WS, 0,
              "{\"type\":\"user_settings_update\",\"phone_visibility\":0,\"notify_private\":false,"
              "\"updated_at\":\"2026-12-08T10:00:05Z\"}",
              0, 7, NULL);
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"phone_visibility\":2") && has(buf, "\"notify_private\":false"));
    /* 更旧的 WS：整份忽略 */
    cc_us_run(s, CC_US_CMD_WS, 0, "{\"notify_private\":true,\"updated_at\":\"2026-12-08T09:00:00Z\"}", 0, 7, NULL);
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"notify_private\":false"));
    /* A 失败：notify_group 已归 B，不回滚 */
    U.status = 400;
    cc_us_run(s, CC_US_CMD_PATCH, 2, "{\"notify_group\":false}", a, 7, NULL);
    CHECK_INT(U.failed, 1);
    CHECK_STR(U.last_method, "PATCH");
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"notify_group\":true") && has(buf, "\"phone_visibility\":2"));
    /* B 失败：回滚到基准（phone_visibility 回到 WS 推来的 0，notify_group 回到加载时的 true） */
    cc_us_run(s, CC_US_CMD_PATCH, 3, "{\"notify_group\":true,\"phone_visibility\":2}", b, 7, NULL);
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"phone_visibility\":0") && has(buf, "\"notify_group\":true") && has(buf, "\"pending\":[]"));
    /* 成功：以服务端完整设置为准 */
    int c3 = cc_us_patch_begin(s, "{\"link_preview_enabled\":false}", 7);
    U.status = 0;
    snprintf(U.body, sizeof U.body, "{\"link_preview_enabled\":false,\"phone_visibility\":1,\"updated_at\":\"2026-12-08T10:01:00Z\"}");
    cc_us_run(s, CC_US_CMD_PATCH, 4, "{\"link_preview_enabled\":false}", c3, 7, NULL);
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"link_preview_enabled\":false") && has(buf, "\"phone_visibility\":1") && has(buf, "\"pending\":[]"));
    CHECK(has(buf, "\"updated_at\":\"2026-12-08T10:01:00Z\""));
    /* 服务端回的值与请求不同（别处同时改过等）：以服务端为准，不保留乐观值 */
    int c5 = cc_us_patch_begin(s, "{\"read_receipts_enabled\":false}", 7);
    snprintf(U.body, sizeof U.body, "{\"read_receipts_enabled\":true,\"updated_at\":\"2026-12-08T10:01:30Z\"}");
    cc_us_run(s, CC_US_CMD_PATCH, 9, "{\"read_receipts_enabled\":false}", c5, 7, NULL);
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"read_receipts_enabled\":true") && has(buf, "\"pending\":[]"));
    /* WS 包在 data 里 */
    cc_us_run(s, CC_US_CMD_WS, 0,
              "{\"type\":\"user_settings_update\",\"data\":{\"translate_keep_original\":false,"
              "\"updated_at\":\"2026-12-08T10:01:40Z\"}}",
              0, 7, NULL);
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"translate_keep_original\":false"));
    /* 排队失败的回滚 */
    int c4 = cc_us_patch_begin(s, "{\"notify_show_preview\":false}", 7);
    cc_us_patch_abort(s, c4);
    u_get(s, buf, sizeof buf);
    CHECK(!has(buf, "notify_show_preview") && has(buf, "\"pending\":[]"));
    /* 通知重置：rooms_reset > 0 时会话列表重同步 */
    snprintf(U.body, sizeof U.body, "{\"notify_group\":true,\"notify_private\":true,\"rooms_reset\":3,\"updated_at\":\"2026-12-08T10:02:00Z\"}");
    cc_us_run(s, CC_US_CMD_NOTIFY_RESET, 5, NULL, 0, 7, NULL);
    CHECK_INT(U.resync, 1);
    CHECK_STR(U.last_path, "/users/me/settings/notifications/reset");
    snprintf(U.body, sizeof U.body, "{\"rooms_reset\":0}");
    cc_us_run(s, CC_US_CMD_NOTIFY_RESET, 6, NULL, 0, 7, NULL);
    CHECK_INT(U.resync, 1);
    /* 重连重拉：加载过才排、不重复排 */
    cc_us_run(s, CC_US_CMD_RELOAD, 0, NULL, 0, 7, NULL);
    cc_us_run(s, CC_US_CMD_RELOAD, 0, NULL, 0, 7, NULL);
    CHECK_INT(U.enq, 1);
    /* 响应形状不对：失败、设置不动 */
    int f1 = U.failed, d1 = U.done;
    snprintf(U.body, sizeof U.body, "[1]");
    cc_us_run(s, CC_US_CMD_LOAD, 10, NULL, 0, 7, NULL);
    CHECK_INT(U.failed, f1 + 1);
    snprintf(U.body, sizeof U.body, "{\"rule\":9,\"always_allow\":[],\"never_allow\":[]}");
    cc_us_run(s, CC_US_CMD_PX_SET, 11, "{\"always_allow\":[],\"never_allow\":[]}", 2, 7, NULL);
    CHECK_INT(U.failed, f1 + 2);
    CHECK_STR(U.last_path, "/users/me/privacy-exceptions/2");
    snprintf(U.body, sizeof U.body, "{\"title\":\"x\"}");
    cc_us_run(s, CC_US_CMD_DOC, 12, "es", 0, 7, NULL);
    CHECK_INT(U.failed, f1 + 3);
    CHECK_INT(U.done, d1);
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"source\":\"server\"") && has(buf, "\"read_receipts_enabled\":true"));
    /* 会话变了：命令以取消结束、结果不写 */
    int f0 = U.failed, calls = U.calls;
    U.sess = 9;
    cc_us_run(s, CC_US_CMD_LOAD, 7, NULL, 0, 7, NULL);
    CHECK_INT(U.failed, f0 + 1);
    CHECK_INT(U.calls, calls);
    cc_us_reset(s);
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"source\":\"none\"") && has(buf, "\"settings\":{}"));
    /* 老服务端 */
    U.status = 404;
    cc_us_run(s, CC_US_CMD_LOAD, 8, NULL, 0, 9, NULL);
    u_get(s, buf, sizeof buf);
    CHECK(has(buf, "\"supported\":false"));
    CHECK_INT(cc_us_patch_begin(s, "{\"notify_group\":false}", 9), 0); /* 不支持（没有设置）：不乐观更新 */
    cc_us_free(s);
}

/* ---------------------------------------------------------------- 经核心 + 假服务端 */

#define LOGN 300

static struct {
    cc_mutex mu;
    bool inited;
    char settings[2000];
    int get_status, patch_status, patch_delay, get_delay;
    int px_status;
    char log[LOGN][160];
    char logbody[LOGN][1000];
    int nlog;
} G;

static void s_reset(void) {
    if (!G.inited) cc_mutex_init(&G.mu);
    cc_mutex m = G.mu;
    memset(&G, 0, sizeof G);
    G.mu = m;
    G.inited = true;
    snprintf(G.settings, sizeof G.settings,
             "{\"last_seen_visibility\":0,\"phone_visibility\":1,\"friend_request_policy\":0,\"group_invite_policy\":0,"
             "\"discoverable_by_phone\":true,\"read_receipts_enabled\":true,\"notify_private\":true,\"notify_group\":true,"
             "\"notify_show_preview\":true,\"link_preview_enabled\":true,\"translate_receive_auto\":true,"
             "\"translate_keep_original\":true,\"translate_target_lang\":null,\"translate_skip_langs\":[],"
             "\"updated_at\":\"2026-12-08T10:00:00Z\"}");
}

static int s_count(const char *prefix) {
    cc_mutex_lock(&G.mu);
    int n = 0;
    for (int i = 0; i < G.nlog; i++) n += !strncmp(G.log[i], prefix, strlen(prefix));
    cc_mutex_unlock(&G.mu);
    return n;
}

static void s_last_body(const char *prefix, char *out, size_t cap) {
    out[0] = 0;
    cc_mutex_lock(&G.mu);
    for (int i = G.nlog - 1; i >= 0; i--)
        if (!strncmp(G.log[i], prefix, strlen(prefix))) {
            snprintf(out, cap, "%s", G.logbody[i]);
            break;
        }
    cc_mutex_unlock(&G.mu);
}

/* PATCH：把请求体里的键并进服务端设置（简单按键替换），updated_at 前进 */
static void apply_patch(const char *body) {
    cj_doc *d = cj_read(body, strlen(body), NULL), *cur = cj_read(G.settings, strlen(G.settings), NULL);
    const cj_val *p = cj_doc_get_root(d), *c = cj_doc_get_root(cur);
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    for (size_t i = 0; i < cj_obj_size(c); i++) {
        const char *k = cj_get_str(cj_obj_key_at(c, i));
        if (!strcmp(k, "updated_at")) continue;
        cj_w_key(&w, k);
        const cj_val *nv = cj_obj_get(p, k);
        cj_w_val(&w, nv ? nv : cj_obj_val_at(c, i));
    }
    cj_w_key(&w, "updated_at");
    cj_w_str(&w, "2026-12-08T11:00:00Z");
    cj_w_obj_end(&w);
    char *out = cj_w_finish(&w, NULL);
    if (out) snprintf(G.settings, sizeof G.settings, "%s", out);
    free(out);
    cj_doc_free(d);
    cj_doc_free(cur);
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
                 bob ? U3 : U1, bob ? "bob" : "alice");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/auth/logout")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{}");
    } else if (!strcmp(method, "GET") && (!strcmp(path, "/auth/devices") || !strcmp(path, "/chats/archived") ||
                                          !strcmp(path, "/chats"))) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[]");
    } else if (!strcmp(method, "GET") && !strcmp(path, "/settings/general")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\","
                 "\"content_audit_mode\":\"plaintext\"}}");
    } else if (!strcmp(method, "GET") && !strcmp(path, "/users/me/settings")) {
        out->status = G.get_status ? G.get_status : 200;
        out->delay_ms = G.get_delay;
        if (out->status == 200) snprintf(out->body, sizeof out->body, "%s", G.settings);
    } else if (!strcmp(method, "PATCH") && !strcmp(path, "/users/me/settings")) {
        out->status = G.patch_status ? G.patch_status : 200;
        out->delay_ms = G.patch_delay;
        if (out->status == 200) {
            apply_patch(body ? body : "{}");
            snprintf(out->body, sizeof out->body, "%s", G.settings);
        } else {
            snprintf(out->body, sizeof out->body, "{\"code\":42201,\"message\":\"bad\"}");
        }
    } else if (!strcmp(method, "POST") && !strcmp(path, "/users/me/settings/notifications/reset")) {
        apply_patch("{\"notify_private\":true,\"notify_group\":true,\"notify_show_preview\":true}");
        size_t n = strlen(G.settings);
        out->status = 200;
        snprintf(out->body, sizeof out->body, "%.*s,\"rooms_reset\":2}", (int)(n - 1), G.settings);
    } else if (!strcmp(method, "GET") && !strncmp(path, "/users/me/privacy-exceptions", 28)) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"rules\":[{\"rule\":1,\"always_allow\":[\"" U2 "\"],\"never_allow\":[]},"
                 "{\"rule\":9,\"always_allow\":[],\"never_allow\":[]},{\"rule\":3,\"always_allow\":[],\"never_allow\":[\"bad\"]}]}");
    } else if (!strcmp(method, "PUT") && !strncmp(path, "/users/me/privacy-exceptions/", 29)) {
        out->status = G.px_status ? G.px_status : 200;
        if (out->status == 200) {
            const char *b = body ? body : "{}";
            snprintf(out->body, sizeof out->body, "{\"rule\":%s,%s", path + 29, b + 1);
        }
    } else if (!strcmp(method, "GET") && !strncmp(path, "/settings/privacy-policy?", 25)) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"key\":\"privacy_policy_es\",\"title\":\"Privacidad\",\"content\":\"Texto\",\"updated_at\":\"2026-12-01T00:00:00Z\","
                 "\"updated_by\":\"admin\"}");
    }
    cc_mutex_unlock(&G.mu);
}

typedef struct {
    uint32_t kind;
    cc_req req;
    char payload[2048];
} rec;
typedef struct {
    rec ev[1500];
    int n;
} elog;

static void pump(cc_core *c, elog *L) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && L->n < 1500; i++) {
        rec *r = &L->ev[L->n++];
        r->kind = e[i].kind;
        r->req = e[i].req;
        snprintf(r->payload, sizeof r->payload, "%s", e[i].payload_json);
    }
}

static int efind(const elog *L, uint32_t kind, const char *needle, int from) {
    for (int i = from; i < L->n; i++)
        if (L->ev[i].kind == kind && (!needle || strstr(L->ev[i].payload, needle))) return i;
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

static char g_dir[1024];

/* 假 WS 服务端（G.mu 保护）：认证后把排队的推送发出去；drop 置位时直接断开 TCP */
static struct {
    char push[8][600];
    int n, drop, authed;
} W;

static void w_push(const char *t) {
    cc_mutex_lock(&G.mu);
    if (W.n < 8) snprintf(W.push[W.n++], sizeof W.push[0], "%s", t);
    cc_mutex_unlock(&G.mu);
}

static int w_authed(void) {
    cc_mutex_lock(&G.mu);
    int n = W.authed;
    cc_mutex_unlock(&G.mu);
    return n;
}

static void s_ws(void *user, int idx, const char *head, wsconn *c) {
    (void)user;
    (void)head;
    if (wsc_accept(c) != 0) return;
    char buf[2048];
    if (wsc_wait_text(c, "\"type\":\"auth\"", buf, sizeof buf, 3000) != 1) return;
    char m[160];
    snprintf(m, sizeof m, "{\"type\":\"authed\",\"user_id\":\"" U1 "\",\"conn_id\":\"c%d\"}", idx);
    if (wsc_send_text(c, m) != 0) return;
    cc_mutex_lock(&G.mu);
    W.authed++;
    cc_mutex_unlock(&G.mu);
    for (;;) {
        static char out[8][600];
        cc_mutex_lock(&G.mu);
        int n = W.n;
        for (int i = 0; i < n; i++) memcpy(out[i], W.push[i], sizeof out[i]);
        W.n = 0;
        bool drop = W.drop > 0;
        if (drop) W.drop--;
        cc_mutex_unlock(&G.mu);
        if (drop) return;
        for (int i = 0; i < n; i++) wsc_send_text(c, out[i]);
        int r = wsc_recv(c, buf, sizeof buf, 20);
        if (r < 0) return;
        if (r == 1 && strstr(buf, "\"type\":\"ping\"")) wsc_send_text(c, "{\"type\":\"pong\"}");
    }
}

typedef struct {
    testsrv *http;
    wssrv *ws;
    cc_core *c;
    char base[64], url[64];
} env;

static bool env_up(env *E, bool with_ws) {
    memset(E, 0, sizeof *E);
    testsrv_handler = s_http;
    testsrv_handler_user = NULL;
    int hp = 0, wp = 0;
    E->http = testsrv_start(SRV_HTTP_FN, &hp);
    if (with_ws) E->ws = wssrv_start(s_ws, NULL, &wp);
    snprintf(E->base, sizeof E->base, "http://127.0.0.1:%d", hp);
    snprintf(E->url, sizeof E->url, "ws://127.0.0.1:%d/ws", wp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = E->base;
    cfg.ws_url = with_ws ? E->url : NULL;
    cfg.data_dir = g_dir;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    E->c = E->http && (!with_ws || E->ws) ? cc_core_create(&cfg) : NULL;
    CHECK(E->c != NULL);
    return E->c != NULL;
}

static void env_down(env *E) {
    cc_core_destroy(E->c);
    if (E->ws) wssrv_stop(E->ws);
    if (E->http) testsrv_stop(E->http, NULL);
}

static bool login_as(env *E, elog *L, const char *account) {
    int from = L->n;
    cc_req r = cc_auth_login(E->c, account, "pw");
    WAIT(E->c, L, efinal(L, r) >= 0, 5000);
    int i = efinal(L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    if (i < 0 || L->ev[i].kind != CC_EV_DONE) return false;
    WAIT(E->c, L, efind(L, CC_EV_CHATS_SYNCED, NULL, from) >= 0, 5000);
    return true;
}

static int finish(env *E, elog *L, cc_req r) {
    CHECK(r != 0);
    WAIT(E->c, L, efinal(L, r) >= 0, 6000);
    return efinal(L, r);
}

static int done_ok(env *E, elog *L, cc_req r, const char *needle) {
    int i = finish(E, L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_DONE);
    if (needle) CHECK(i >= 0 && has(L->ev[i].payload, needle));
    if (i >= 0 && (L->ev[i].kind != CC_EV_DONE || (needle && !has(L->ev[i].payload, needle))))
        fprintf(stderr, "  payload: %s\n", L->ev[i].payload);
    return i;
}

static int failed(env *E, elog *L, cc_req r, const char *needle) {
    int i = finish(E, L, r);
    CHECK(i >= 0 && L->ev[i].kind == CC_EV_FAILED);
    if (needle) CHECK(i >= 0 && has(L->ev[i].payload, needle));
    if (i >= 0 && needle && !has(L->ev[i].payload, needle)) fprintf(stderr, "  payload: %s\n", L->ev[i].payload);
    return i;
}

static void get(env *E, char *buf, size_t cap) { CHECK(cc_user_settings_get(E->c, buf, cap) > 0); }

static void logout(env *E, elog *L) {
    cc_req lo = cc_auth_logout(E->c);
    WAIT(E->c, L, efinal(L, lo) >= 0, 5000);
}

void test_us_core(void) {
    s_reset();
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "usersettings-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
    env E;
    elog *L = calloc(1, sizeof *L);
    char *buf = malloc(8192);
    if (!L || !buf || !env_up(&E, false)) {
        free(L);
        free(buf);
        return;
    }
    CHECK(cc_user_settings_load(E.c) == 0); /* 未登录 */
    CHECK(login_as(&E, L, "alice"));
    CHECK(cc_user_settings_patch(E.c, "{\"notify_group\":false}") == 0); /* 还没加载 */
    int from = L->n;
    done_ok(&E, L, cc_user_settings_load(E.c), "\"supported\":true");
    CHECK(efind(L, CC_EV_USER_SETTINGS, "\"source\":\"server\"", from) >= 0);
    get(&E, buf, 8192);
    CHECK(has(buf, "\"notify_group\":true") && has(buf, "\"translate_target_lang\":null"));

    /* 乐观修改：调用后立即可见，成功后以服务端为准 */
    CHECK(cc_user_settings_patch(E.c, "{\"bogus\":1}") == 0);
    cc_mutex_lock(&G.mu);
    G.patch_delay = 300;
    cc_mutex_unlock(&G.mu);
    cc_req r = cc_user_settings_patch(E.c, "{\"notify_group\":false,\"translate_target_lang\":\"en-US\"}");
    CHECK(r != 0);
    get(&E, buf, 8192);
    CHECK(has(buf, "\"notify_group\":false") && has(buf, "\"translate_target_lang\":\"en\""));
    CHECK(has(buf, "\"pending\":[\"notify_group\",\"translate_target_lang\"]"));
    done_ok(&E, L, r, "\"notify_group\":false");
    CHECK(has(L->ev[efinal(L, r)].payload, "\"supported\":true")); /* PATCH 的 DONE 同 load */
    char b[1000];
    s_last_body("PATCH /users/me/settings", b, sizeof b);
    CHECK(!strcmp(b, "{\"notify_group\":false,\"translate_target_lang\":\"en\"}"));
    get(&E, buf, 8192);
    CHECK(has(buf, "\"pending\":[]") && has(buf, "\"updated_at\":\"2026-12-08T11:00:00Z\""));

    /* 失败回滚 */
    cc_mutex_lock(&G.mu);
    G.patch_status = 422;
    cc_mutex_unlock(&G.mu);
    from = L->n;
    r = cc_user_settings_patch(E.c, "{\"phone_visibility\":2}");
    get(&E, buf, 8192);
    CHECK(has(buf, "\"phone_visibility\":2"));
    failed(&E, L, r, NULL);
    CHECK_INT(efinals(L, r), 1);
    get(&E, buf, 8192);
    CHECK(has(buf, "\"phone_visibility\":1") && has(buf, "\"pending\":[]"));
    CHECK(efind(L, CC_EV_USER_SETTINGS, "\"pending\":0", from) >= 0);

    /* 回归（e6633b630 复核中危）：排队中的修改被 cc_cancel 摘掉，乐观值要回滚、pending 清空 */
    cc_mutex_lock(&G.mu);
    G.patch_status = 0;
    G.get_delay = 400;
    cc_mutex_unlock(&G.mu);
    cc_req slow = cc_user_settings_load(E.c); /* 占住队列 */
    int patches = s_count("PATCH /users/me/settings");
    r = cc_user_settings_patch(E.c, "{\"group_invite_policy\":2}");
    CHECK(slow && r);
    get(&E, buf, 8192);
    CHECK(has(buf, "\"group_invite_policy\":2") && has(buf, "\"pending\":[\"group_invite_policy\"]"));
    CHECK(cc_cancel(E.c, r));
    failed(&E, L, r, "cancelled");
    get(&E, buf, 8192);
    CHECK(has(buf, "\"group_invite_policy\":0") && has(buf, "\"pending\":[]"));
    done_ok(&E, L, slow, NULL);
    CHECK_INT(s_count("PATCH /users/me/settings"), patches); /* 没发出去 */
    cc_mutex_lock(&G.mu);
    G.get_delay = 0;
    cc_mutex_unlock(&G.mu);

    /* 通知重置：会话列表重同步 */
    cc_mutex_lock(&G.mu);
    G.patch_status = 0;
    G.patch_delay = 0;
    cc_mutex_unlock(&G.mu);
    int chats0 = s_count("GET /chats");
    done_ok(&E, L, cc_user_notifications_reset(E.c), "\"rooms_reset\":2");
    WAIT(E.c, L, s_count("GET /chats") > chats0, 3000);
    CHECK(s_count("GET /chats") > chats0);
    get(&E, buf, 8192);
    CHECK(has(buf, "\"notify_group\":true"));

    /* 隐私例外 */
    CHECK(cc_privacy_exceptions_load(E.c, 4) == 0);
    int i = done_ok(&E, L, cc_privacy_exceptions_load(E.c, 1), "\"rule\":1,\"always_allow\":[\"" U2 "\"]");
    if (i >= 0) CHECK(!has(L->ev[i].payload, "\"rule\":9") && has(L->ev[i].payload, "\"rule\":3,\"always_allow\":[],\"never_allow\":[]}"));
    CHECK(s_count("GET /users/me/privacy-exceptions?rule=1") == 1);
    done_ok(&E, L, cc_privacy_exceptions_load(E.c, 0), NULL);
    CHECK(s_count("GET /users/me/privacy-exceptions?") == 1); /* 0：不带 rule */
    CHECK(cc_privacy_exceptions_set(E.c, 2, "[\"" U1 "\"]", NULL) == 0); /* 含本人 */
    CHECK(cc_privacy_exceptions_set(E.c, 2, "[\"" U2 "\"]", "[\"" U2 "\"]") == 0);
    CHECK(cc_privacy_exceptions_set(E.c, 0, NULL, NULL) == 0);
    done_ok(&E, L, cc_privacy_exceptions_set(E.c, 2, "[\"" U2 "\"]", NULL), "\"rule\":2,\"always_allow\":[\"" U2 "\"],\"never_allow\":[]");
    s_last_body("PUT /users/me/privacy-exceptions/2", b, sizeof b);
    CHECK(!strcmp(b, "{\"always_allow\":[\"" U2 "\"],\"never_allow\":[]}"));
    cc_mutex_lock(&G.mu);
    G.px_status = 400;
    cc_mutex_unlock(&G.mu);
    failed(&E, L, cc_privacy_exceptions_set(E.c, 3, NULL, NULL), "\"status\":400");

    /* 隐私政策 */
    CHECK(cc_privacy_policy_load(E.c, "x") == 0);
    done_ok(&E, L, cc_privacy_policy_load(E.c, "ES-mx"), "\"title\":\"Privacidad\",\"content\":\"Texto\"");
    CHECK(s_count("GET /settings/privacy-policy?lang=es") == 1);
    CHECK(has(L->ev[L->n - 1].payload, "updated_by") == false);

    /* 缓存：重开核心，登录后先显示（source cache），可直接改 */
    env_down(&E);
    L->n = 0;
    CHECK(env_up(&E, false));
    int gets = s_count("GET /users/me/settings");
    CHECK(login_as(&E, L, "alice"));
    WAIT(E.c, L, efind(L, CC_EV_USER_SETTINGS, "\"source\":\"cache\"", 0) >= 0, 2000);
    get(&E, buf, 8192);
    CHECK(has(buf, "\"source\":\"cache\"") && has(buf, "\"notify_group\":true") && has(buf, "\"translate_target_lang\":\"en\""));
    CHECK(has(buf, "\"updated_at\":\"2026-12-08T11:00:00Z\""));
    CHECK_INT(s_count("GET /users/me/settings"), gets);
    /* 服务端回的比缓存旧（例如别的设备回滚了时钟）：仍以服务端为准 */
    cc_mutex_lock(&G.mu);
    apply_patch("{\"translate_receive_auto\":false}");
    char *ts = strstr(G.settings, "2026-12-08T11:00:00Z");
    if (ts) memcpy(ts, "2026-12-08T09:00:00Z", 20);
    cc_mutex_unlock(&G.mu);
    CHECK(ts != NULL);
    done_ok(&E, L, cc_user_settings_load(E.c), "\"translate_receive_auto\":false");
    get(&E, buf, 8192);
    CHECK(has(buf, "\"source\":\"server\"") && has(buf, "\"updated_at\":\"2026-12-08T09:00:00Z\""));
    done_ok(&E, L, cc_user_settings_patch(E.c, "{\"link_preview_enabled\":false}"), "\"link_preview_enabled\":false");

    /* 退出时进行中的加载作废 */
    cc_mutex_lock(&G.mu);
    G.get_delay = 400;
    cc_mutex_unlock(&G.mu);
    r = cc_user_settings_load(E.c);
    WAIT(E.c, L, s_count("GET /users/me/settings") > gets, 3000);
    CHECK(cc_cancel(E.c, r));
    failed(&E, L, r, "cancelled");
    CHECK_INT(efinals(L, r), 1);
    cc_mutex_lock(&G.mu);
    G.get_delay = 0;
    cc_mutex_unlock(&G.mu);

    /* 换账号：bob 看不到 alice 的；手动退出删缓存 */
    logout(&E, L);
    CHECK(login_as(&E, L, "bob"));
    get(&E, buf, 8192);
    CHECK(has(buf, "\"source\":\"none\"") && has(buf, "\"settings\":{}"));
    logout(&E, L);
    CHECK(login_as(&E, L, "alice"));
    cc_sleep_ms(50);
    get(&E, buf, 8192);
    CHECK(has(buf, "\"source\":\"none\""));

    /* 老服务端 */
    cc_mutex_lock(&G.mu);
    G.get_status = 404;
    cc_mutex_unlock(&G.mu);
    done_ok(&E, L, cc_user_settings_load(E.c), "\"supported\":false");
    get(&E, buf, 8192);
    CHECK(has(buf, "\"supported\":false"));
    env_down(&E);
    free(L);
    free(buf);
}

/* WS：user_settings_update 经核心合并；断线重连后重拉一次（离线期间别的设备可能改过） */
static bool us_has(env *E, const char *needle) {
    char b[4096];
    return cc_user_settings_get(E->c, b, sizeof b) > 0 && has(b, needle);
}

void test_us_ws(void) {
    s_reset();
    memset(&W, 0, sizeof W);
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "usersettings-ws-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
    env E;
    elog *L = calloc(1, sizeof *L);
    if (!L || !env_up(&E, true)) {
        free(L);
        return;
    }
    CHECK(login_as(&E, L, "alice"));
    done_ok(&E, L, cc_user_settings_load(E.c), "\"supported\":true");
    CHECK_INT(cc_ws_start(E.c), 0);
    WAIT(E.c, L, w_authed() >= 1, 5000);
    CHECK(w_authed() >= 1);
    w_push("{\"type\":\"user_settings_update\",\"notify_group\":false,\"updated_at\":\"2026-12-08T10:30:00Z\"}");
    WAIT(E.c, L, us_has(&E, "\"notify_group\":false"), 3000);
    CHECK(us_has(&E, "\"notify_group\":false"));
    /* 断线期间服务端被改；重连就绪后重拉 */
    int gets = s_count("GET /users/me/settings");
    cc_mutex_lock(&G.mu);
    apply_patch("{\"notify_private\":false}");
    W.drop = 1;
    cc_mutex_unlock(&G.mu);
    WAIT(E.c, L, w_authed() >= 2 && us_has(&E, "\"notify_private\":false"), 8000);
    CHECK(w_authed() >= 2);
    CHECK_INT(s_count("GET /users/me/settings"), gets + 1);
    CHECK(us_has(&E, "\"notify_private\":false") && us_has(&E, "\"updated_at\":\"2026-12-08T11:00:00Z\""));
    env_down(&E);
    free(L);
    cc_path_remove_tree(g_dir);
}
