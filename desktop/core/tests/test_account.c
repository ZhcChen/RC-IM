/* 账号页（022 T050 剩余核心部分）：纯函数（资料、密码、反馈输入、日志类型）与经核心 + 环回假服务端（API：SRV_HTTP_FN；
 * 直传：SRV_PUT）：改资料（会话用户信息随之更新）、换头像（签名 → PUT → commit → /auth/me；签名 success:false 的说明）、
 * 改密码（旧密码错带回 42201）、设备列表 / 下线一台（本机拒绝、已撤销 404 算成功）/ 下线其他（跳过本机与已撤销，逐台计数）、
 * 登录记录（本人路径、翻页）、反馈（截图 + 日志上传后提交、client_info 白名单与缺省值、第二张截图签名失败带 index 且不提交）、
 * 删除账号（DONE 后按账号已删除结束会话）。 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../include/chatly_core.h"
#include "../src/account.h"
#include "../src/fileio.h"
#include "../src/thread.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static bool has(const char *s, const char *needle) { return s && needle && strstr(s, needle) != NULL; }

/* ---------------------------------------------------------------- 纯函数 */

void test_ac_pure(void) {
    char *b = cc_ac_profile_body("  Ali  ", " hola ");
    CHECK(b && !strcmp(b, "{\"nickname\":\"Ali\",\"signature\":\"hola\"}"));
    free(b);
    b = cc_ac_profile_body(NULL, "  ");
    CHECK(b && !strcmp(b, "{\"signature\":\"\"}")); /* 清空简介 */
    free(b);
    CHECK(cc_ac_profile_body(NULL, NULL) == NULL);
    CHECK(cc_ac_profile_body("   ", NULL) == NULL);
    char s71[72];
    memset(s71, 's', 71);
    s71[71] = 0;
    CHECK(cc_ac_profile_body(NULL, s71) == NULL);
    s71[70] = 0;
    b = cc_ac_profile_body(NULL, s71);
    CHECK(b != NULL);
    free(b);
    char n[51 * 3 + 1];
    for (int i = 0; i < 51; i++) memcpy(n + i * 3, "\xe5\x90\x8d", 3);
    n[51 * 3] = 0;
    CHECK(cc_ac_profile_body(n, NULL) == NULL);
    n[50 * 3] = 0;
    b = cc_ac_profile_body(n, NULL);
    CHECK(b != NULL);
    free(b);

    b = cc_ac_password_body("old1", "nuevo1");
    CHECK(b && !strcmp(b, "{\"old_password\":\"old1\",\"new_password\":\"nuevo1\"}"));
    free(b);
    CHECK(cc_ac_password_body("old1", "12345") == NULL);
    CHECK(cc_ac_password_body("", "123456") == NULL);
    CHECK(cc_ac_password_body("same12", "same12") == NULL);

    CHECK_STR(cc_ac_log_mime("a" SEP "diag.ZIP"), "application/zip");
    CHECK_STR(cc_ac_log_mime("x.log"), "text/plain");
    CHECK_STR(cc_ac_log_mime("x.gz"), "application/gzip");
    CHECK(cc_ac_log_mime("x.exe") == NULL);
    CHECK(cc_ac_log_mime("noext") == NULL);

    const char *shots[] = { "a.png", "b.jpg" };
    b = cc_ac_feedback_in(" Falla ", " yo@x ", "feature", shots, 2, "d.zip",
                          "{\"os\":\"macOS 15\",\"bogus\":\"x\",\"model\":1,\"build\":\"42\"}", "4.2.0", "macos");
    CHECK(b && !strcmp(b, "{\"content\":\"Falla\",\"contact\":\"yo@x\",\"category\":\"feature\",\"screenshots\":[\"a.png\","
                          "\"b.jpg\"],\"log\":\"d.zip\",\"client_info\":{\"app_version\":\"4.2.0\",\"build\":\"42\","
                          "\"platform\":\"macos\",\"os\":\"macOS 15\"}}"));
    free(b);
    b = cc_ac_feedback_in("x", NULL, NULL, NULL, 0, NULL, "{\"platform\":\"win\"}", "4.2.0", "macos");
    CHECK(b && has(b, "\"contact\":null,\"category\":null,\"screenshots\":[],\"log\":null") && has(b, "\"platform\":\"win\""));
    free(b);
    char big[200];
    memset(big, 'm', 150);
    big[150] = 0;
    char ci[300];
    snprintf(ci, sizeof ci, "{\"model\":\"%s\"}", big);
    b = cc_ac_feedback_in("x", NULL, NULL, NULL, 0, NULL, ci, NULL, NULL);
    CHECK(b != NULL);
    if (b) {
        char want[160] = "\"model\":\"";
        memset(want + 9, 'm', 128);
        want[137] = '"';
        want[138] = '}';
        want[139] = 0;
        CHECK(has(b, want)); /* 截到 128 字符 */
    }
    free(b);
    const char *five[] = { "1.png", "2.png", "3.png", "4.png", "5.png" };
    CHECK(cc_ac_feedback_in("x", NULL, NULL, five, 5, NULL, NULL, NULL, NULL) == NULL);
    CHECK(cc_ac_feedback_in("x", NULL, "bug", NULL, 0, NULL, NULL, NULL, NULL) == NULL);
    CHECK(cc_ac_feedback_in("  ", NULL, NULL, NULL, 0, NULL, NULL, NULL, NULL) == NULL);
    CHECK(cc_ac_feedback_in("x", NULL, NULL, NULL, 0, "d.exe", NULL, NULL, NULL) == NULL);
    CHECK(cc_ac_feedback_in("x", NULL, NULL, NULL, 0, NULL, "[1]", NULL, NULL) == NULL);
    char *c2001 = malloc(2002);
    if (c2001) {
        memset(c2001, 'c', 2001);
        c2001[2001] = 0;
        CHECK(cc_ac_feedback_in(c2001, NULL, NULL, NULL, 0, NULL, NULL, NULL, NULL) == NULL);
        free(c2001);
    }
}

/* ---------------------------------------------------------------- 经核心 + 假服务端 */

#define LOGN 300

static struct {
    cc_mutex mu;
    bool inited;
    int put_port;
    int pw_status, revoke5_status, av_sign_fail, fb_sign_fail_at, fb_signs, del_status;
    char diag_pending[1024];
    char nickname[64];
    char log[LOGN][200];
    char logbody[LOGN][700];
    int nlog;
} G;

static void s_reset(void) {
    if (!G.inited) cc_mutex_init(&G.mu);
    cc_mutex m = G.mu;
    memset(&G, 0, sizeof G);
    G.mu = m;
    G.inited = true;
    G.fb_sign_fail_at = -1;
    snprintf(G.nickname, sizeof G.nickname, "alice");
}

static int s_count(const char *prefix) {
    cc_mutex_lock(&G.mu);
    int n = 0;
    for (int i = 0; i < G.nlog; i++) n += !strncmp(G.log[i], prefix, strlen(prefix));
    cc_mutex_unlock(&G.mu);
    return n;
}

static void s_last(const char *prefix, char *line, char *body, size_t cap) {
    line[0] = body[0] = 0;
    cc_mutex_lock(&G.mu);
    for (int i = G.nlog - 1; i >= 0; i--)
        if (!strncmp(G.log[i], prefix, strlen(prefix))) {
            snprintf(line, cap, "%s", G.log[i]);
            snprintf(body, cap, "%s", G.logbody[i]);
            break;
        }
    cc_mutex_unlock(&G.mu);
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
    bool post = !strcmp(method, "POST"), get = !strcmp(method, "GET");
    if (post && !strcmp(path, "/auth/login")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\",\"user\":{\"id\":\"u1\",\"username\":\"alice\"}}");
    } else if (post && !strcmp(path, "/auth/logout")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{}");
    } else if (get && (!strcmp(path, "/chats/archived") || !strcmp(path, "/chats"))) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[]");
    } else if (get && !strcmp(path, "/settings/general")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"app_name\":\"Chatly\",\"message_runtime\":{\"server_storage_mode\":\"persist\",\"content_audit_mode\":\"plaintext\"}}");
    } else if (!strcmp(method, "PATCH") && !strcmp(path, "/users/me")) {
        out->status = 200;
        snprintf(G.nickname, sizeof G.nickname, "Ali");
        snprintf(out->body, sizeof out->body,
                 "{\"id\":\"u1\",\"username\":\"alice\",\"nickname\":\"Ali\",\"signature\":\"hola\",\"avatar_url\":null}");
    } else if (get && !strcmp(path, "/auth/me")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "{\"id\":\"u1\",\"username\":\"alice\",\"nickname\":\"%s\",\"avatar_url\":\"https://cdn/me.png\"}", G.nickname);
    } else if (post && !strcmp(path, "/users/me/avatar/direct-upload")) {
        out->status = 200;
        if (G.av_sign_fail)
            snprintf(out->body, sizeof out->body, "{\"success\":false,\"message\":\"tipo no permitido\",\"key\":null}");
        else
            snprintf(out->body, sizeof out->body,
                     "{\"success\":true,\"message\":\"ok\",\"key\":\"avatars/u1/a.png\",\"signature\":{\"url\":"
                     "\"http://127.0.0.1:%d/obj/av\",\"method\":\"PUT\",\"headers\":{},\"key\":\"avatars/u1/a.png\"}}",
                     G.put_port);
    } else if (post && !strcmp(path, "/users/me/avatar/commit")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"success\":true,\"message\":\"ok\",\"download_url\":\"https://cdn/me.png?sig\"}");
    } else if (post && !strcmp(path, "/users/me/password")) {
        out->status = G.pw_status ? G.pw_status : 200;
        snprintf(out->body, sizeof out->body, out->status == 200 ? "{\"success\":true,\"message\":\"ok\"}"
                                                                 : "{\"code\":42201,\"message\":\"旧密码错误\"}");
    } else if (get && !strcmp(path, "/auth/devices")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "[{\"deviceId\":\"dev-1\",\"deviceName\":\"Mac\",\"platform\":\"macos\",\"lastSeenAt\":\"T1\",\"createdAt\":\"T0\","
                 "\"revokedAt\":null,\"isCurrent\":true},"
                 "{\"deviceId\":\"dev-2\",\"deviceName\":\"Pixel\",\"platform\":\"android\",\"lastSeenAt\":\"T1\",\"createdAt\":\"T0\","
                 "\"revokedAt\":null,\"isCurrent\":false},"
                 "{\"deviceId\":\"dev-3\",\"deviceName\":\"Old\",\"platform\":\"ios\",\"lastSeenAt\":\"T1\",\"createdAt\":\"T0\","
                 "\"revokedAt\":\"T2\",\"isCurrent\":false},"
                 "{\"deviceId\":\"dev-4\",\"deviceName\":\"Win\",\"platform\":\"windows\",\"lastSeenAt\":\"T1\",\"createdAt\":\"T0\","
                 "\"revokedAt\":null,\"isCurrent\":false},"
                 "{\"deviceId\":\"dev-5\",\"deviceName\":\"Tab\",\"platform\":\"android\",\"lastSeenAt\":\"T1\",\"createdAt\":\"T0\","
                 "\"revokedAt\":null,\"isCurrent\":false},"
                 "{\"deviceId\":\"bad id\"}]");
    } else if (post && !strncmp(path, "/auth/devices/", 14)) {
        out->status = !strcmp(path, "/auth/devices/dev-4/revoke") ? 404
                      : !strcmp(path, "/auth/devices/dev-5/revoke") && G.revoke5_status ? G.revoke5_status
                                                                                         : 200;
        if (out->status == 200) snprintf(out->body, sizeof out->body, "{\"success\":true}");
        else snprintf(out->body, sizeof out->body, "{\"code\":%d01,\"message\":\"x\"}", out->status);
    } else if (get && !strncmp(path, "/users/u1/activity/login-history?", 33)) {
        out->status = 200;
        snprintf(out->body, sizeof out->body,
                 "[{\"id\":\"l1\",\"user_id\":\"u1\",\"ip_address\":\"1.2.3.4\",\"user_agent\":\"Chatly\",\"login_method\":\"password\","
                 "\"login_at\":\"2026-12-08T10:00:00Z\",\"logout_at\":null,\"session_duration\":null,\"success\":true,"
                 "\"failure_reason\":null,\"device_info\":{\"platform\":\"macos\"},\"location_info\":null},"
                 "{\"id\":\"l2\",\"success\":false,\"failure_reason\":\"bad password\",\"device_info\":\"x\"}]");
    } else if (post && !strcmp(path, "/feedbacks/attachments/signature")) {
        int idx = G.fb_signs++;
        bool log = body && strstr(body, "diagnostic_log");
        if (idx == G.fb_sign_fail_at) {
            out->status = 400;
            snprintf(out->body, sizeof out->body, "{\"code\":40001,\"message\":\"tipo no permitido\"}");
        } else {
            out->status = 200;
            snprintf(out->body, sizeof out->body,
                     "{\"success\":true,\"key\":\"feedbacks/u1/%s%d\",\"signature\":{\"url\":\"http://127.0.0.1:%d/obj/fb%d\","
                     "\"method\":\"PUT\",\"headers\":{},\"key\":\"k\"}}",
                     log ? "log_" : "shot_", idx, G.put_port, idx);
        }
    } else if (post && !strcmp(path, "/feedbacks/attachments/commit")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"success\":true,\"key\":\"k\"}");
    } else if (post && !strcmp(path, "/feedbacks")) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"success\":true,\"message\":\"ok\",\"feedback_id\":\"f1\"}");
    } else if (get && !strncmp(path, "/diagnostic-logs/pending", 24)) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"requests\":%s}", G.diag_pending[0] ? G.diag_pending : "[]");
    } else if (post && strstr(path, "/complete") && !strncmp(path, "/diagnostic-logs/", 17)) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"success\":true,\"status\":\"uploaded\"}");
    } else if (post && strstr(path, "/decline") && !strncmp(path, "/diagnostic-logs/", 17)) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"success\":true,\"status\":\"cancelled\"}");
    } else if (!strcmp(method, "DELETE") && !strcmp(path, "/users/me")) {
        out->status = G.del_status ? G.del_status : 200;
        snprintf(out->body, sizeof out->body, out->status == 200 ? "{\"success\":true,\"message\":\"Account deactivated\"}"
                                                                 : "{\"code\":50001,\"message\":\"x\"}");
    }
    cc_mutex_unlock(&G.mu);
}

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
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
        r->code = e[i].code;
        snprintf(r->payload, sizeof r->payload, "%s", e[i].payload_json ? e[i].payload_json : "");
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

typedef struct {
    testsrv *http, *put;
    cc_core *c;
    char base[64];
} env;

static bool env_up(env *E) {
    memset(E, 0, sizeof *E);
    testsrv_handler = s_http;
    testsrv_handler_user = NULL;
    testsrv_blob_reset();
    int hp = 0, pp = 0;
    E->http = testsrv_start(SRV_HTTP_FN, &hp);
    E->put = testsrv_start(SRV_PUT, &pp);
    cc_mutex_lock(&G.mu);
    G.put_port = pp;
    cc_mutex_unlock(&G.mu);
    snprintf(E->base, sizeof E->base, "http://127.0.0.1:%d", hp);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = E->base;
    cfg.data_dir = g_dir;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    E->c = E->http && E->put ? cc_core_create(&cfg) : NULL;
    CHECK(E->c != NULL);
    return E->c != NULL;
}

static void env_down(env *E) {
    cc_core_destroy(E->c);
    if (E->put) testsrv_stop(E->put, NULL);
    if (E->http) testsrv_stop(E->http, NULL);
}

static bool login(env *E, elog *L) {
    int from = L->n;
    cc_req r = cc_auth_login(E->c, "alice", "pw");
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

static void write_file(const char *path, const char *data, size_t n) {
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f) return;
    fwrite(data, 1, n, f);
    fclose(f);
}

void test_ac_core(void) {
    s_reset();
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "account-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
    env E;
    elog *L = calloc(1, sizeof *L);
    if (!L || !env_up(&E)) {
        free(L);
        return;
    }
    CHECK(cc_devices_load(E.c) == 0); /* 未登录 */
    CHECK(cc_account_delete(E.c) == 0);
    if (!login(&E, L)) {
        env_down(&E);
        free(L);
        return;
    }
    char line[700], body[700];
    cc_session_info si;

    /* 资料 */
    cc_session_get(E.c, &si);
    uint64_t g0 = si.generation;
    done_ok(&E, L, cc_me_profile_update(E.c, " Ali ", " hola "), "\"nickname\":\"Ali\",\"signature\":\"hola\"");
    s_last("PATCH /users/me", line, body, sizeof line);
    CHECK_STR(body, "{\"nickname\":\"Ali\",\"signature\":\"hola\"}");
    cc_session_get(E.c, &si);
    CHECK_STR(si.nickname, "Ali");
    CHECK(si.generation > g0);
    CHECK(cc_me_profile_update(E.c, NULL, NULL) == 0);

    /* 头像（假图片压不了：照原图 PNG 上传） */
    char img[1200];
    snprintf(img, sizeof img, "%s" SEP "me.png", g_dir);
    write_file(img, "\x89PNG-fake-avatar", 16);
    int i = done_ok(&E, L, cc_me_avatar_set(E.c, img), "\"avatar_url\":\"https://cdn/me.png?sig\"");
    if (i >= 0) CHECK(has(L->ev[i].payload, "\"user\":{\"id\":\"u1\""));
    s_last("POST /users/me/avatar/direct-upload", line, body, sizeof line);
    CHECK(has(body, "\"filename\":\"avatar.png\",\"content_type\":\"image/png\",\"file_size\":16") && has(body, "\"hash_alg\":2"));
    s_last("POST /users/me/avatar/commit", line, body, sizeof line);
    CHECK_STR(body, "{\"key\":\"avatars/u1/a.png\"}");
    cc_session_get(E.c, &si);
    CHECK_STR(si.avatar_url, "https://cdn/me.png");
    cc_mutex_lock(&G.mu);
    G.av_sign_fail = 1;
    cc_mutex_unlock(&G.mu);
    int commits = s_count("POST /users/me/avatar/commit");
    i = failed(&E, L, cc_me_avatar_set(E.c, img), "tipo no permitido");
    if (i >= 0) CHECK(has(L->ev[i].payload, "\"stage\":\"sign\""));
    CHECK_INT(s_count("POST /users/me/avatar/commit"), commits);
    cc_mutex_lock(&G.mu);
    G.av_sign_fail = 0;
    cc_mutex_unlock(&G.mu);
    CHECK(cc_me_avatar_set(E.c, "x.txt") == 0);
    char missing[1200];
    snprintf(missing, sizeof missing, "%s" SEP "nope.jpg", g_dir);
    failed(&E, L, cc_me_avatar_set(E.c, missing), "\"stage\":\"prepare\"");

    /* 改密码 */
    done_ok(&E, L, cc_me_password_change(E.c, "pw", "nuevo123"), "{\"changed\":true}");
    s_last("POST /users/me/password", line, body, sizeof line);
    CHECK_STR(body, "{\"old_password\":\"pw\",\"new_password\":\"nuevo123\"}");
    cc_mutex_lock(&G.mu);
    G.pw_status = 400;
    cc_mutex_unlock(&G.mu);
    failed(&E, L, cc_me_password_change(E.c, "mal", "nuevo123"), "42201");
    CHECK(cc_me_password_change(E.c, "pw", "123") == 0);
    cc_session_get(E.c, &si);
    CHECK(si.logged_in); /* 改密码不结束会话 */

    /* 设备 */
    i = done_ok(&E, L, cc_devices_load(E.c),
                "{\"device_id\":\"dev-1\",\"device_name\":\"Mac\",\"platform\":\"macos\",\"last_seen_at\":\"T1\","
                "\"created_at\":\"T0\",\"revoked_at\":null,\"current\":true}");
    if (i >= 0) CHECK(has(L->ev[i].payload, "\"revoked_at\":\"T2\",\"current\":false") && !has(L->ev[i].payload, "bad id"));
    CHECK(cc_device_revoke(E.c, "dev-1") == 0); /* 本机用退出 */
    CHECK(cc_device_revoke(E.c, "a/b") == 0);
    done_ok(&E, L, cc_device_revoke(E.c, "dev-2"), "{\"device_id\":\"dev-2\",\"already\":false}");
    done_ok(&E, L, cc_device_revoke(E.c, "dev-4"), "\"already\":true"); /* 404：已撤销 */
    cc_mutex_lock(&G.mu);
    G.revoke5_status = 500;
    cc_mutex_unlock(&G.mu);
    failed(&E, L, cc_device_revoke(E.c, "dev-5"), "\"status\":500");
    int r2 = s_count("POST /auth/devices/dev-2/revoke"), r3 = s_count("POST /auth/devices/dev-3/revoke"),
        r1 = s_count("POST /auth/devices/dev-1/revoke");
    done_ok(&E, L, cc_devices_revoke_others(E.c), "{\"revoked\":2,\"failed\":1}"); /* dev-2 成功、dev-4 已撤销、dev-5 失败 */
    CHECK_INT(s_count("POST /auth/devices/dev-2/revoke"), r2 + 1);
    CHECK_INT(s_count("POST /auth/devices/dev-3/revoke"), r3); /* 已撤销的跳过 */
    CHECK_INT(s_count("POST /auth/devices/dev-1/revoke"), r1); /* 本机跳过 */

    /* 登录记录 */
    i = done_ok(&E, L, cc_login_history_load(E.c, 0, 0), "\"has_more\":false,\"next_offset\":2");
    s_last("GET /users/u1/activity/login-history", line, body, sizeof line);
    CHECK(has(line, "?limit=20&offset=0"));
    if (i >= 0) {
        CHECK(has(L->ev[i].payload, "{\"id\":\"l1\",\"ip_address\":\"1.2.3.4\""));
        CHECK(has(L->ev[i].payload, "\"success\":true,\"device_info\":{\"platform\":\"macos\"},\"location_info\":null"));
        CHECK(has(L->ev[i].payload, "\"failure_reason\":\"bad password\",\"success\":false,\"device_info\":null"));
    }
    done_ok(&E, L, cc_login_history_load(E.c, 40, 2), "\"has_more\":true,\"next_offset\":42");
    s_last("GET /users/u1/activity/login-history", line, body, sizeof line);
    CHECK(has(line, "?limit=2&offset=40"));
    CHECK(cc_login_history_load(E.c, 0, 101) == 0);
    CHECK(cc_login_history_load(E.c, -1, 0) == 0);

    /* 反馈：两张截图 + 日志 */
    char s1[1200], s2[1200], lg[1200];
    snprintf(s1, sizeof s1, "%s" SEP "s1.png", g_dir);
    snprintf(s2, sizeof s2, "%s" SEP "s2.jpg", g_dir);
    snprintf(lg, sizeof lg, "%s" SEP "diag.zip", g_dir);
    write_file(s1, "PNGDATA1", 8);
    write_file(s2, "JPGDATA22", 9);
    write_file(lg, "PK\x03\x04zip", 7);
    const char *shots[] = { s1, s2 };
    cc_feedback fb;
    memset(&fb, 0, sizeof fb);
    fb.content = " No carga ";
    fb.category = "performance";
    fb.screenshots = shots;
    fb.n_screenshots = 2;
    fb.log_path = lg;
    fb.client_info_json = "{\"os\":\"macOS 15\"}";
    done_ok(&E, L, cc_feedback_submit(E.c, &fb), "{\"feedback_id\":\"f1\"}");
    s_last("POST /feedbacks/attachments/signature", line, body, sizeof line);
    CHECK(has(body, "\"purpose\":\"diagnostic_log\",\"content_type\":\"application/zip\",\"file_size\":7"));
    CHECK_INT(s_count("POST /feedbacks/attachments/commit"), 3);
    s_last("POST /feedbacks", line, body, sizeof line);
    CHECK(!strncmp(line, "POST /feedbacks", 15) && !has(line, "attachments"));
    CHECK_STR(body, "{\"content\":\"No carga\",\"category\":\"performance\",\"attachment_keys\":[\"feedbacks/u1/shot_0\","
                    "\"feedbacks/u1/shot_1\"],\"diagnostic_log_key\":\"feedbacks/u1/log_2\",\"client_info\":{\"app_version\":"
                    "\"4.2.0\",\"platform\":\"macos\",\"os\":\"macOS 15\"}}");
    /* 第二张截图签名失败：带 index，不提交 */
    cc_mutex_lock(&G.mu);
    G.fb_signs = 0;
    G.fb_sign_fail_at = 1;
    cc_mutex_unlock(&G.mu);
    int subs = s_count("POST /feedbacks") - s_count("POST /feedbacks/");
    failed(&E, L, cc_feedback_submit(E.c, &fb), "\"stage\":\"sign\",\"index\":1");
    CHECK_INT(s_count("POST /feedbacks") - s_count("POST /feedbacks/"), subs);
    fb.n_screenshots = 5;
    CHECK(cc_feedback_submit(E.c, &fb) == 0);
    CHECK(cc_feedback_submit(E.c, NULL) == 0);

    /* 诊断日志上报请求：WS 枚举、静默自动上报（去重）、弹窗确认上传、弹窗拒绝 */
    CHECK_INT(cc_ws_event_kind_from("diagnostic_log_request"), CC_WSE_DIAGNOSTIC_LOG_REQUEST);
    char log_dir[1200];
    snprintf(log_dir, sizeof log_dir, "%s" SEP "diag-logs", g_dir);
    cc_path_mkdirs(log_dir);
    cc_log_open(log_dir);
    cc_log(CC_LOG_INFO, "test", "diagnostic log test line");
    cc_mutex_lock(&G.mu);
    G.fb_signs = 0;
    G.fb_sign_fail_at = -1;
    snprintf(G.diag_pending, sizeof G.diag_pending,
             "[{\"id\":\"dreq-silent-1\",\"platform\":\"macos\",\"days\":2,\"silent\":true,\"reason\":\"auto\"}]");
    cc_mutex_unlock(&G.mu);
    int dfrom = L->n;
    cc_diag_log_check_pending(E.c, true);
    WAIT(E.c, L, s_count("POST /diagnostic-logs/dreq-silent-1/complete") >= 1, 5000);
    CHECK_INT(s_count("POST /diagnostic-logs/dreq-silent-1/complete"), 1);
    CHECK_INT(efind(L, CC_EV_DIAG_LOG_PROMPT, NULL, dfrom), -1);
    s_last("POST /diagnostic-logs/dreq-silent-1/complete", line, body, sizeof line);
    CHECK(has(body, "\"diagnostic_log_key\":\"feedbacks/u1/log_0\"") && has(body, "\"platform\":\"macos\"") &&
          has(body, "\"app_version\":\"4.2.0\""));
    s_last("GET /diagnostic-logs/pending", line, body, sizeof line);
    CHECK(has(line, "platform=macos"));
    /* 同一任务再次触发检查不得重复上传 */
    int pcnt = s_count("GET /diagnostic-logs/pending");
    cc_diag_log_check_pending(E.c, true);
    WAIT(E.c, L, s_count("GET /diagnostic-logs/pending") >= pcnt + 1, 5000);
    CHECK_INT(s_count("POST /diagnostic-logs/dreq-silent-1/complete"), 1);

    /* 非静默：推 CC_EV_DIAG_LOG_PROMPT，用户同意后上传 complete */
    cc_mutex_lock(&G.mu);
    snprintf(G.diag_pending, sizeof G.diag_pending,
             "[{\"id\":\"dreq-ask-1\",\"platform\":\"macos\",\"days\":3,\"silent\":false,\"reason\":\"need repro\"}]");
    cc_mutex_unlock(&G.mu);
    dfrom = L->n;
    cc_diag_log_check_pending(E.c, true);
    WAIT(E.c, L, efind(L, CC_EV_DIAG_LOG_PROMPT, "dreq-ask-1", dfrom) >= 0, 5000);
    int pi = efind(L, CC_EV_DIAG_LOG_PROMPT, "dreq-ask-1", dfrom);
    CHECK(pi >= 0 && has(L->ev[pi].payload, "\"days\":3") && has(L->ev[pi].payload, "\"reason\":\"need repro\""));
    CHECK_INT(s_count("POST /diagnostic-logs/dreq-ask-1/complete"), 0);
    done_ok(&E, L, cc_diag_log_respond(E.c, "dreq-ask-1", true, 3), "{\"status\":\"uploaded\"}");
    CHECK_INT(s_count("POST /diagnostic-logs/dreq-ask-1/complete"), 1);

    /* 非静默：用户拒绝调 decline */
    cc_mutex_lock(&G.mu);
    snprintf(G.diag_pending, sizeof G.diag_pending,
             "[{\"id\":\"dreq-ask-2\",\"platform\":\"macos\",\"days\":3,\"silent\":false,\"reason\":null}]");
    cc_mutex_unlock(&G.mu);
    dfrom = L->n;
    cc_diag_log_check_pending(E.c, true);
    WAIT(E.c, L, efind(L, CC_EV_DIAG_LOG_PROMPT, "dreq-ask-2", dfrom) >= 0, 5000);
    done_ok(&E, L, cc_diag_log_respond(E.c, "dreq-ask-2", false, 3), "{\"status\":\"cancelled\"}");
    CHECK_INT(s_count("POST /diagnostic-logs/dreq-ask-2/decline"), 1);
    cc_log_close();

    /* 删除账号：失败不结束会话；成功先 DONE 再结束会话（账号已删除） */
    cc_mutex_lock(&G.mu);
    G.del_status = 500;
    cc_mutex_unlock(&G.mu);
    failed(&E, L, cc_account_delete(E.c), "\"status\":500");
    cc_session_get(E.c, &si);
    CHECK(si.logged_in);
    cc_mutex_lock(&G.mu);
    G.del_status = 0;
    cc_mutex_unlock(&G.mu);
    int from = L->n;
    cc_req dr = cc_account_delete(E.c);
    i = done_ok(&E, L, dr, "{\"deleted\":true}");
    WAIT(E.c, L, efind(L, CC_EV_SESSION_ENDED, NULL, from) >= 0, 3000);
    int se = efind(L, CC_EV_SESSION_ENDED, "\"reason\":3", from);
    CHECK(se >= 0 && se > i);
    if (se >= 0) CHECK_INT(L->ev[se].code, CC_SESSION_ACCOUNT_DELETED);
    cc_session_get(E.c, &si);
    CHECK(!si.logged_in);
    CHECK(cc_devices_load(E.c) == 0);

    env_down(&E);
    free(L);
    cc_path_remove_tree(g_dir);
}
