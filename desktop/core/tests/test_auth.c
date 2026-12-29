/* 认证与内存会话（022 T073）：登录、注册、/auth/me、401 刷新单飞与只重放 GET、刷新被拒与暂时失败、
 * 退出时撤销本机设备（含 5 秒时限）、用户协议加载与本机同意记录。服务端用 testsrv 的 SRV_HTTP_FN 模拟。 */
#include <stdint.h>
#include <stdlib.h>
#include "../include/chatly_core.h"
#include "../src/api.h"
#include "../src/auth.h"
#include "../src/crypto.h"
#include "../src/fileio.h"
#include "../src/net.h"
#include "../src/thread.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

/* ---------------------------------------------------------------- 假认证服务端 */

typedef struct {
    cc_mutex mu;
    int token_n;      /* 当前有效的访问令牌为 "A<token_n>"；0 表示没有有效令牌 */
    int refresh_status; /* 0 = 正常换发；否则回这个状态 */
    int refresh_code;   /* 配合 refresh_status 的业务码；0 = 无正文 */
    int refresh_delay;
    bool refresh_omit_rt; /* 换发时不回 refresh_token */
    bool refresh_omit_user; /* 换发时不回 user */
    bool things_reject;   /* /things 一律 401 */
    int devices_delay;
    int revoke_delay;
    int plain_delay;      /* GET /plain（不带令牌的诊断请求）的延迟：用来占住核心队列 */
    int plain_n, plain_gate_at; /* 第 plain_gate_at 个 /plain 挂住，直到 plain_open（最多 5 s；0 = 不挂） */
    bool plain_open;
    int devices_mode;     /* 0 正常列表；1 没有当前设备；2 回 500；3 当前设备 ID 带 / */
    int agree_fail;       /* 协议接口前几次回 503 */
    const char *agree_title, *agree_content;
    int logins, registers, refreshes, me_calls, things_get, things_post, devices_calls, revokes, agreements;
    int slow_401; /* /things/slow 回 401 的次数 */
    int ents;     /* T017：登录后核心自动拉取权益 GET /users/me/entitlements 的次数 */
    char login_body[512], register_body[512], refresh_body[512], revoked_id[64], agree_path[256];
} fake_auth;

static fake_auth g_fa;
static bool g_fa_inited;

/* 测试线程改假服务端的设置时加锁（服务线程在锁里读） */
#define FA(stmt)                     \
    do {                             \
        cc_mutex_lock(&g_fa.mu);     \
        stmt;                        \
        cc_mutex_unlock(&g_fa.mu);   \
    } while (0)

static void fa_reset(void) {
    if (g_fa_inited) cc_mutex_destroy(&g_fa.mu);
    memset(&g_fa, 0, sizeof g_fa);
    cc_mutex_init(&g_fa.mu);
    g_fa_inited = true;
    g_fa.agree_title = "Términos";
    g_fa.agree_content = "<p>Contenido</p>";
}

static int fa_get(int *field) {
    cc_mutex_lock(&g_fa.mu);
    int v = *field;
    cc_mutex_unlock(&g_fa.mu);
    return v;
}

/* 让当前访问令牌失效（模拟 24 小时过期）：服务端认的令牌换成一个客户端没有的 */
static void fa_expire(void) {
    cc_mutex_lock(&g_fa.mu);
    g_fa.token_n += 1000;
    cc_mutex_unlock(&g_fa.mu);
}

static const char *find_hdr(const char *head, const char *name, char *out, size_t cap) {
    size_t nl = strlen(name);
    for (const char *p = head; p && *p;) {
        const char *e = strstr(p, "\r\n");
        if (!e) break;
        bool same = (size_t)(e - p) > nl + 1 && p[nl] == ':';
        for (size_t i = 0; same && i < nl; i++) {
            char x = p[i], y = name[i];
            if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
            if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
            same = x == y;
        }
        if (same) {
            const char *v = p + nl + 1;
            while (*v == ' ') v++;
            size_t n = (size_t)(e - v) < cap - 1 ? (size_t)(e - v) : cap - 1;
            memcpy(out, v, n);
            out[n] = 0;
            return out;
        }
        p = e + 2;
    }
    return NULL;
}

static bool bearer_ok(const char *head) {
    char v[128], want[64];
    snprintf(want, sizeof want, "Bearer A%d", g_fa.token_n);
    return g_fa.token_n > 0 && find_hdr(head, "Authorization", v, sizeof v) && strcmp(v, want) == 0;
}

static void login_reply(testsrv_reply *out, const char *nick, bool with_rt) {
    out->status = 200;
    snprintf(out->body, sizeof out->body,
             "{\"token\":\"A%d\",%s\"device_id\":\"dev-1\",\"user\":{\"id\":\"u1\",\"username\":\"alice\",\"nickname\":\"%s\","
             "\"avatar_url\":null,\"status\":\"active\"}}",
             g_fa.token_n, with_rt ? "\"refresh_token\":\"R1\"," : "", nick);
}

static void fa_handler(void *user, const char *method, const char *path, const char *head, const char *body,
                       testsrv_reply *out) {
    (void)user;
    cc_mutex_lock(&g_fa.mu);
    if (strcmp(path, "/users/me/entitlements") == 0) g_fa.ents++;
    bool post = strcmp(method, "POST") == 0;
    if (post && strcmp(path, "/auth/login") == 0) {
        g_fa.logins++;
        snprintf(g_fa.login_body, sizeof g_fa.login_body, "%s", body);
        if (strstr(body, "\"username\":\"boom\"")) { /* 网关错误：没有错误信封 */
            out->status = 502;
            snprintf(out->body, sizeof out->body, "<html>bad gateway</html>");
        } else if (strstr(body, "\"username\":\"banned\"")) {
            out->status = 403;
            snprintf(out->body, sizeof out->body, "{\"code\":40301,\"message\":\"账户已被封禁，无法登录\"}");
        } else if (strstr(body, "\"password\":\"pw\"")) {
            g_fa.token_n++;
            login_reply(out, "Alice", true);
        } else if (strstr(body, "\"password\":\"pw-nort\"")) { /* 不发刷新令牌 */
            g_fa.token_n++;
            login_reply(out, "Alice", false);
        } else {
            out->status = 401;
            snprintf(out->body, sizeof out->body, "{\"code\":40004,\"message\":\"用户名或密码错误\"}");
        }
    } else if (post && strcmp(path, "/auth/register") == 0) {
        g_fa.registers++;
        snprintf(g_fa.register_body, sizeof g_fa.register_body, "%s", body);
        if (strstr(body, "\"username\":\"taken\"")) {
            out->status = 409;
            snprintf(out->body, sizeof out->body, "{\"code\":40901,\"message\":\"用户名已存在\"}");
        } else {
            out->status = 200;
            snprintf(out->body, sizeof out->body, "{\"id\":\"u2\",\"username\":\"bob\"}");
        }
    } else if (post && strcmp(path, "/auth/refresh") == 0) {
        g_fa.refreshes++;
        snprintf(g_fa.refresh_body, sizeof g_fa.refresh_body, "%s", body);
        out->delay_ms = g_fa.refresh_delay;
        if (g_fa.refresh_status) {
            out->status = g_fa.refresh_status;
            if (g_fa.refresh_code)
                snprintf(out->body, sizeof out->body, "{\"code\":%d,\"message\":\"刷新被拒 %d\"}", g_fa.refresh_code,
                         g_fa.refresh_code);
        } else if (!strstr(body, "\"refresh_token\":\"R1\"")) {
            out->status = 401;
            snprintf(out->body, sizeof out->body, "{\"code\":40002,\"message\":\"刷新令牌已过期，请重新登录\"}");
        } else {
            g_fa.token_n++;
            login_reply(out, "Alice R", !g_fa.refresh_omit_rt);
            if (g_fa.refresh_omit_user) {
                out->status = 200;
                snprintf(out->body, sizeof out->body, "{\"token\":\"A%d\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\"}",
                         g_fa.token_n);
            }
        }
    } else if (!post && strcmp(path, "/plain") == 0) { /* 诊断请求不带令牌：须在令牌检查之前（否则立即 401、占不住队列） */
        out->delay_ms = g_fa.plain_delay;
        if (++g_fa.plain_n == g_fa.plain_gate_at) { /* 闸门：比固定延迟可靠，测试放行前一直占住核心队列 */
            uint64_t end = cc_now_ms() + 5000;
            while (!g_fa.plain_open && cc_now_ms() < end) {
                cc_mutex_unlock(&g_fa.mu);
                cc_sleep_ms(5);
                cc_mutex_lock(&g_fa.mu);
            }
            out->delay_ms = 0;
        }
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{}");
    } else if (!bearer_ok(head) || (g_fa.things_reject && strncmp(path, "/things", 7) == 0)) {
        out->status = 401; /* 中间件的 401 没有正文 */
        if (strcmp(path, "/things/slow") == 0) { /* 判完 401 之后才慢慢回 */
            out->delay_ms = 600;
            g_fa.slow_401++;
        }
        if (strncmp(path, "/things", 7) == 0) post ? g_fa.things_post++ : g_fa.things_get++;
        if (strcmp(path, "/auth/devices") == 0) g_fa.devices_calls++;
    } else if (strcmp(path, "/auth/me") == 0) {
        g_fa.me_calls++;
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"id\":\"u1\",\"username\":\"alice\",\"nickname\":\"Alice Me\"}");
    } else if (strncmp(path, "/things", 7) == 0) {
        post ? g_fa.things_post++ : g_fa.things_get++;
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"n\":1}");
    } else if (!post && strcmp(path, "/auth/devices") == 0) {
        g_fa.devices_calls++;
        out->delay_ms = g_fa.devices_delay;
        if (g_fa.devices_mode == 2) {
            out->status = 500;
            snprintf(out->body, sizeof out->body, "{\"code\":50101,\"message\":\"x\"}");
        } else {
            out->status = 200;
            /* 已撤销的“当前设备”（旧记录）必须跳过；正常时取 dev-1 */
            snprintf(out->body, sizeof out->body,
                     "[{\"deviceId\":\"other\",\"deviceName\":\"iPhone\",\"isCurrent\":false,\"revokedAt\":null},"
                     "{\"deviceId\":\"dev-old\",\"deviceName\":\"Mac\",\"isCurrent\":true,\"revokedAt\":\"2026-11-01T00:00:00Z\"}%s]",
                     g_fa.devices_mode == 1   ? ""
                     : g_fa.devices_mode == 3 ? ",{\"deviceId\":\"../x\",\"deviceName\":\"Mac\",\"isCurrent\":true,\"revokedAt\":null}"
                                              : ",{\"deviceId\":\"dev-1\",\"deviceName\":\"Mac\",\"isCurrent\":true,\"revokedAt\":null}");
        }
    } else if (post && strncmp(path, "/auth/devices/", 14) == 0) {
        g_fa.revokes++;
        const char *s = path + 14, *e = strchr(s, '/');
        size_t n = e ? (size_t)(e - s) : strlen(s);
        if (n >= sizeof g_fa.revoked_id) n = sizeof g_fa.revoked_id - 1;
        memcpy(g_fa.revoked_id, s, n);
        g_fa.revoked_id[n] = 0;
        out->delay_ms = g_fa.revoke_delay;
        out->status = 200;
        snprintf(out->body, sizeof out->body, "{\"success\":true}");
    } else {
        out->status = 404;
    }
    cc_mutex_unlock(&g_fa.mu);
}

/* 协议接口公开（不验令牌），单独一个处理函数链在前面 */
static void fa_handler_all(void *user, const char *method, const char *path, const char *head, const char *body,
                           testsrv_reply *out) {
    if (strncmp(path, "/settings/user-agreement", 24) == 0) {
        cc_mutex_lock(&g_fa.mu);
        g_fa.agreements++;
        snprintf(g_fa.agree_path, sizeof g_fa.agree_path, "%s", path);
        if (g_fa.agree_fail > 0) {
            g_fa.agree_fail--;
            out->status = 503;
            snprintf(out->body, sizeof out->body, "{\"code\":50302,\"message\":\"x\"}");
        } else {
            out->status = 200;
            snprintf(out->body, sizeof out->body,
                     "{\"key\":\"user_agreement\",\"title\":\"%s\",\"content\":\"%s\",\"updated_at\":\"2026-12-01T00:00:00Z\","
                     "\"updated_by\":null}",
                     g_fa.agree_title, g_fa.agree_content);
        }
        cc_mutex_unlock(&g_fa.mu);
        return;
    }
    fa_handler(user, method, path, head, body, out);
}

static testsrv *fa_start(int *port) {
    testsrv_handler = fa_handler_all;
    testsrv_handler_user = NULL;
    return testsrv_start(SRV_HTTP_FN, port);
}

/* ---------------------------------------------------------------- 经核心 */

typedef struct {
    cc_mutex mu;
    cc_cond cv;
    int wakes;
} waker;

static void on_wake(void *p) {
    waker *w = (waker *)p;
    cc_mutex_lock(&w->mu);
    w->wakes++;
    cc_cond_broadcast(&w->cv);
    cc_mutex_unlock(&w->mu);
}

static int g_ended, g_ended_code; /* 收到的 CC_EV_SESSION_ENDED 次数与最后一个 code */
static char g_ended_payload[512], g_ended_msg[512]; /* 最后一个会话结束事件的 payload 与 message */

/* 收集事件直到拿到 req 的结果或超时；返回 kind（0 = 超时）。顺带统计会话结束事件。 */
static uint32_t wait_req(cc_core *c, waker *w, cc_req req, int ms, char *payload, size_t cap, int32_t *code) {
    uint64_t deadline = cc_now_ms() + (uint64_t)ms;
    for (;;) {
        const cc_event *ev = NULL;
        size_t n = cc_events_poll(c, &ev);
        uint32_t kind = 0;
        for (size_t i = 0; i < n; i++) {
            if (ev[i].kind == CC_EV_SESSION_ENDED) {
                g_ended++;
                g_ended_code = ev[i].code;
                snprintf(g_ended_payload, sizeof g_ended_payload, "%s", ev[i].payload_json);
                snprintf(g_ended_msg, sizeof g_ended_msg, "%s", ev[i].message);
            }
            if (req && ev[i].req == req) {
                if (payload) snprintf(payload, cap, "%s", ev[i].payload_json);
                if (code) *code = ev[i].code;
                kind = ev[i].kind;
            }
        }
        if (kind) return kind;
        if (cc_now_ms() >= deadline) return 0;
        cc_mutex_lock(&w->mu);
        int before = w->wakes;
        while (w->wakes == before && cc_now_ms() < deadline) cc_cond_timedwait(&w->cv, &w->mu, 50);
        cc_mutex_unlock(&w->mu);
    }
}

/* 把迟到的事件（会话结束是在命令的终态事件之前推的，这里再收一遍）收进统计 */
static void drain(cc_core *c) {
    const cc_event *ev = NULL;
    size_t n = cc_events_poll(c, &ev);
    for (size_t i = 0; i < n; i++)
        if (ev[i].kind == CC_EV_SESSION_ENDED) {
            g_ended++;
            g_ended_code = ev[i].code;
            snprintf(g_ended_payload, sizeof g_ended_payload, "%s", ev[i].payload_json);
            snprintf(g_ended_msg, sizeof g_ended_msg, "%s", ev[i].message);
        }
}

static cc_core *make_core(waker *w, int port, const char *data_dir) {
    static char base[96];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", port);
    cc_mutex_init(&w->mu);
    cc_cond_init(&w->cv);
    w->wakes = 0;
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.build_number = 131;
    cfg.ui_language = "es";
    cfg.data_dir = data_dir;
    cfg.wake = on_wake;
    cfg.wake_user = w;
    return cc_core_create(&cfg);
}

static void free_core(cc_core *c, waker *w) {
    cc_core_destroy(c);
    cc_cond_destroy(&w->cv);
    cc_mutex_destroy(&w->mu);
}

static uint32_t login(cc_core *c, waker *w, const char *acc, const char *pw, char *payload, size_t cap, int32_t *code) {
    int ents = fa_get(&g_fa.ents);
    cc_req r = cc_auth_login(c, acc, pw);
    CHECK(r != 0);
    uint32_t k = wait_req(c, w, r, 5000, payload, cap, code);
    /* T017：登录成功后核心随即拉取权益；等它用新令牌拉完，免得之后用例里改令牌（fa_expire）时与它交错 */
    for (int i = 0; k == CC_EV_DONE && i < 300 && fa_get(&g_fa.ents) == ents; i++) cc_sleep_ms(10);
    cc_sleep_ms(20);
    return k;
}

static uint32_t me(cc_core *c, waker *w, char *payload, size_t cap, int32_t *code) {
    cc_req r = cc_auth_me(c);
    CHECK(r != 0);
    return wait_req(c, w, r, 8000, payload, cap, code);
}

void test_auth_core_flow(void) {
    fa_reset();
    int port = 0;
    testsrv *s = fa_start(&port);
    waker w;
    cc_core *c = make_core(&w, port, NULL);
    CHECK(c != NULL);
    if (!c) return;
    char pl[2048];
    int32_t code = 0;
    cc_session_info si;
    g_ended = 0;

    /* 未登录：/auth/me 直接失败，不发请求 */
    CHECK_INT(me(c, &w, pl, sizeof pl, &code), CC_EV_FAILED);
    CHECK(strstr(pl, "\"kind\":\"unauthorized\"") != NULL);
    CHECK_INT(testsrv_requests(s), 0);

    /* 密码错：40004，不是会话过期；stage = login */
    CHECK_INT(login(c, &w, "alice", "nope", pl, sizeof pl, &code), CC_EV_FAILED);
    CHECK_INT(code, 40004);
    CHECK(strstr(pl, "\"stage\":\"login\"") != NULL);
    CHECK(strstr(pl, "\"server_message\":\"用户名或密码错误\"") != NULL); /* 服务端说明单独给出（核心缺口 1） */
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    /* 封禁 */
    CHECK_INT(login(c, &w, "banned", "pw", pl, sizeof pl, &code), CC_EV_FAILED);
    CHECK_INT(code, 40301);
    CHECK(strstr(pl, "\"server_message\":\"账户已被封禁，无法登录\"") != NULL);
    /* 网关错误：message 是核心补的“HTTP 502”，server_message 为 null */
    CHECK_INT(login(c, &w, "boom", "pw", pl, sizeof pl, &code), CC_EV_FAILED);
    CHECK(strstr(pl, "\"server_message\":null") != NULL && strstr(pl, "\"stage\":\"login\"") != NULL);

    /* 成功：账号去空白转小写；带设备名与平台；事件里没有令牌 */
    CHECK_INT(login(c, &w, "  ALICE ", "pw", pl, sizeof pl, &code), CC_EV_DONE);
    CHECK(strstr(pl, "\"username\":\"alice\"") != NULL);
    CHECK(strstr(pl, "\"device_id\":\"dev-1\"") != NULL);
    CHECK(strstr(pl, "R1") == NULL && strstr(pl, "\"token\"") == NULL);
    cc_mutex_lock(&g_fa.mu);
    CHECK(strstr(g_fa.login_body, "\"username\":\"alice\"") != NULL);
    CHECK(strstr(g_fa.login_body, "\"device_name\":\"Mac\"") != NULL);
    CHECK(strstr(g_fa.login_body, "\"platform\":\"macos\"") != NULL);
    cc_mutex_unlock(&g_fa.mu);
    cc_session_get(c, &si);
    CHECK(si.logged_in);
    CHECK_STR(si.username, "alice");
    CHECK_STR(si.nickname, "Alice");
    CHECK_STR(si.device_id, "dev-1");
    uint64_t g0 = si.generation;

    /* /auth/me：更新用户信息，generation 增加 */
    CHECK_INT(me(c, &w, pl, sizeof pl, &code), CC_EV_DONE);
    CHECK(strstr(pl, "Alice Me") != NULL);
    cc_session_get(c, &si);
    CHECK_STR(si.nickname, "Alice Me");
    CHECK(si.generation > g0);

    /* 访问令牌过期：401（无正文）→ 刷新（请求体只有 refresh_token）→ 重放 GET 成功 */
    fa_expire();
    CHECK_INT(me(c, &w, pl, sizeof pl, &code), CC_EV_DONE);
    CHECK_INT(fa_get(&g_fa.refreshes), 1);
    cc_mutex_lock(&g_fa.mu);
    CHECK_STR(g_fa.refresh_body, "{\"refresh_token\":\"R1\"}");
    cc_mutex_unlock(&g_fa.mu);
    CHECK_INT(fa_get(&g_fa.me_calls), 2);
    cc_session_get(c, &si);
    CHECK(si.logged_in);

    /* 刷新响应不带 refresh_token：保留旧的，下一次刷新仍能用 */
    FA(g_fa.refresh_omit_rt = true);
    fa_expire();
    CHECK_INT(me(c, &w, pl, sizeof pl, &code), CC_EV_DONE);
    fa_expire();
    CHECK_INT(me(c, &w, pl, sizeof pl, &code), CC_EV_DONE);
    CHECK_INT(fa_get(&g_fa.refreshes), 3);
    FA(g_fa.refresh_omit_rt = false);

    /* 刷新暂时失败（5xx）：保持登录，这次按刷新的失败返回，不推会话结束 */
    FA(g_fa.refresh_status = 500);
    FA(g_fa.refresh_code = 50101);
    fa_expire();
    CHECK_INT(me(c, &w, pl, sizeof pl, &code), CC_EV_FAILED);
    CHECK(strstr(pl, "\"kind\":\"server\"") != NULL);
    /* 刷新接口的说明不是原操作的原因：原请求的失败不带 server_message（318046a20 复核 L5），类别与状态照旧按刷新的 */
    CHECK(strstr(pl, "\"server_message\":null") != NULL);
    CHECK(strstr(pl, "刷新被拒 50101") == NULL);
    cc_session_get(c, &si);
    CHECK(si.logged_in);
    drain(c);
    CHECK_INT(g_ended, 0);

    /* 刷新被拒的三种原因：清空会话，推一次 CC_EV_SESSION_ENDED */
    struct {
        int status, biz, reason;
    } rej[] = { { 401, 40002, CC_SESSION_REVOKED }, { 403, 40301, CC_SESSION_BANNED }, { 404, 40410, CC_SESSION_ACCOUNT_DELETED },
                { 404, 40401, CC_SESSION_ACCOUNT_DELETED }, { 401, 0, CC_SESSION_REVOKED } };
    for (size_t i = 0; i < sizeof rej / sizeof rej[0]; i++) {
        FA(g_fa.refresh_status = 0);
        cc_session_get(c, &si);
        if (!si.logged_in) CHECK_INT(login(c, &w, "alice", "pw", pl, sizeof pl, &code), CC_EV_DONE);
        g_ended = 0;
        FA(g_fa.refresh_status = rej[i].status);
        FA(g_fa.refresh_code = rej[i].biz);
        fa_expire();
        CHECK_INT(me(c, &w, pl, sizeof pl, &code), CC_EV_FAILED);
        CHECK(strstr(pl, "\"kind\":\"unauthorized\"") != NULL);
        drain(c);
        CHECK_INT(g_ended, 1);
        CHECK_INT(g_ended_code, rej[i].reason);
        /* payload 区分服务端说明与内部诊断：有正文的带服务端 message，没有正文（核心补“HTTP 401”）的为 null */
        char want[96];
        if (rej[i].biz) snprintf(want, sizeof want, "\"server_message\":\"刷新被拒 %d\"", rej[i].biz);
        else snprintf(want, sizeof want, "\"server_message\":null");
        CHECK(strstr(g_ended_payload, want) != NULL);
        char wr[32];
        snprintf(wr, sizeof wr, "\"reason\":%d", rej[i].reason);
        CHECK(strstr(g_ended_payload, wr) != NULL);
        if (!rej[i].biz) CHECK(g_ended_msg[0] != 0 && strstr(g_ended_payload, g_ended_msg) == NULL);
        cc_session_get(c, &si);
        CHECK(!si.logged_in);
        CHECK(si.user_id[0] == 0);
    }
    FA(g_fa.refresh_status = 0);

    /* 注册：被占用 → stage register + 40901；成功后自动登录；昵称为空时用账号 */
    int32_t before = fa_get(&g_fa.logins);
    cc_req r = cc_auth_register(c, "Taken", "pw", NULL);
    CHECK_INT(wait_req(c, &w, r, 5000, pl, sizeof pl, &code), CC_EV_FAILED);
    CHECK_INT(code, 40901);
    CHECK(strstr(pl, "\"stage\":\"register\"") != NULL);
    CHECK_INT(fa_get(&g_fa.logins), before);
    r = cc_auth_register(c, " Bob ", "pw", "  ");
    CHECK_INT(wait_req(c, &w, r, 5000, pl, sizeof pl, &code), CC_EV_DONE);
    cc_mutex_lock(&g_fa.mu);
    CHECK(strstr(g_fa.register_body, "\"username\":\"bob\"") != NULL);
    CHECK(strstr(g_fa.register_body, "\"nickname\":\"bob\"") != NULL);
    CHECK(strstr(g_fa.register_body, "device_name") == NULL);
    cc_mutex_unlock(&g_fa.mu);
    CHECK_INT(fa_get(&g_fa.logins), before + 1);
    cc_session_get(c, &si);
    CHECK(si.logged_in);

    /* 退出：撤销本机设备（跳过已撤销的旧“当前设备”），清空会话，不推会话结束 */
    g_ended = 0;
    r = cc_auth_logout(c);
    CHECK_INT(wait_req(c, &w, r, 8000, pl, sizeof pl, &code), CC_EV_DONE);
    CHECK_STR(pl, "{\"revoked\":true}");
    cc_mutex_lock(&g_fa.mu);
    CHECK_STR(g_fa.revoked_id, "dev-1");
    cc_mutex_unlock(&g_fa.mu);
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    drain(c);
    CHECK_INT(g_ended, 0);

    /* 退出时找不到当前设备：不撤销，照样清会话 */
    CHECK_INT(login(c, &w, "alice", "pw", pl, sizeof pl, &code), CC_EV_DONE);
    FA(g_fa.devices_mode = 1);
    int revokes = fa_get(&g_fa.revokes);
    r = cc_auth_logout(c);
    CHECK_INT(wait_req(c, &w, r, 8000, pl, sizeof pl, &code), CC_EV_DONE);
    CHECK_STR(pl, "{\"revoked\":false}");
    CHECK_INT(fa_get(&g_fa.revokes), revokes);
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    FA(g_fa.devices_mode = 0);

    /* 退出过程中令牌过期且刷新被拒：不推会话结束（手动退出），照样清会话 */
    CHECK_INT(login(c, &w, "alice", "pw", pl, sizeof pl, &code), CC_EV_DONE);
    g_ended = 0;
    FA(g_fa.refresh_status = 401);
    FA(g_fa.refresh_code = 40002);
    fa_expire();
    r = cc_auth_logout(c);
    CHECK_INT(wait_req(c, &w, r, 8000, pl, sizeof pl, &code), CC_EV_DONE);
    CHECK_STR(pl, "{\"revoked\":false}");
    drain(c);
    CHECK_INT(g_ended, 0);
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    FA(g_fa.refresh_status = 0);

    /* 回归（偶发 test_auth.c:529 的根因）：排在退出前面的命令在后台线程上遇到刷新被拒，退出已经发起但还没开始执行——
     * 旧实现在后台线程上直接推了会话结束；现在调 cc_auth_logout 那一刻起就算手动退出，不推 */
    CHECK_INT(login(c, &w, "alice", "pw", pl, sizeof pl, &code), CC_EV_DONE);
    drain(c);
    g_ended = 0;
    FA(g_fa.refresh_status = 401);
    FA(g_fa.refresh_code = 40002);
    FA(g_fa.refresh_delay = 300); /* 刷新被拒之前退出已经入队 */
    fa_expire();
    int rf0 = fa_get(&g_fa.refreshes);
    CHECK(cc_auth_me(c) != 0);
    r = cc_auth_logout(c);
    CHECK_INT(wait_req(c, &w, r, 8000, pl, sizeof pl, &code), CC_EV_DONE);
    CHECK_STR(pl, "{\"revoked\":false}");
    CHECK(fa_get(&g_fa.refreshes) > rf0); /* 确实走到了刷新被拒 */
    drain(c);
    CHECK_INT(g_ended, 0);
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    FA(g_fa.refresh_status = 0);
    FA(g_fa.refresh_delay = 0);

    /* 回归（bb0fa1cae 复核中危）：排队中的退出被 cc_cancel 取消后要撤掉手动退出标记，之后刷新被拒照常推会话结束 */
    CHECK_INT(login(c, &w, "alice", "pw", pl, sizeof pl, &code), CC_EV_DONE);
    drain(c);
    g_ended = 0;
    FA(g_fa.refresh_delay = 300); /* 慢命令：令牌过期、刷新 300 ms 后成功，退出排在它后面 */
    fa_expire();
    cc_req slow = cc_auth_me(c);
    CHECK(slow != 0);
    r = cc_auth_logout(c);
    CHECK(r != 0);
    CHECK(cc_cancel(c, r));
    CHECK_INT(wait_req(c, &w, r, 5000, pl, sizeof pl, &code), CC_EV_FAILED);
    CHECK(strstr(pl, "\"kind\":\"cancelled\"") != NULL);
    CHECK_INT(wait_req(c, &w, slow, 5000, pl, sizeof pl, &code), CC_EV_DONE);
    FA(g_fa.refresh_delay = 0);
    FA(g_fa.refresh_status = 401);
    FA(g_fa.refresh_code = 40002);
    fa_expire();
    CHECK_INT(me(c, &w, pl, sizeof pl, &code), CC_EV_FAILED);
    drain(c);
    CHECK_INT(g_ended, 1);
    CHECK_INT(g_ended_code, CC_SESSION_REVOKED);
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    FA(g_fa.refresh_status = 0);

    /* 未登录时退出（命令直接失败）：同样撤掉入队时的标记，下次登录后刷新被拒照常推会话结束 */
    r = cc_auth_logout(c);
    CHECK(r != 0);
    CHECK(wait_req(c, &w, r, 5000, pl, sizeof pl, &code) != 0);
    CHECK_INT(login(c, &w, "alice", "pw", pl, sizeof pl, &code), CC_EV_DONE);
    drain(c);
    g_ended = 0;
    FA(g_fa.refresh_status = 401);
    FA(g_fa.refresh_code = 40002);
    fa_expire();
    CHECK_INT(me(c, &w, pl, sizeof pl, &code), CC_EV_FAILED);
    drain(c);
    CHECK_INT(g_ended, 1);
    FA(g_fa.refresh_status = 0);

    /* 计数：两次退出排队、取消其中一次，另一次的标记还在——排在前面的命令遇到刷新被拒仍不推会话结束 */
    CHECK_INT(login(c, &w, "alice", "pw", pl, sizeof pl, &code), CC_EV_DONE);
    drain(c);
    g_ended = 0;
    FA(g_fa.refresh_status = 401);
    FA(g_fa.refresh_code = 40002);
    FA(g_fa.refresh_delay = 300);
    fa_expire();
    slow = cc_auth_me(c);
    CHECK(slow != 0);
    cc_req r1 = cc_auth_logout(c), r2 = cc_auth_logout(c);
    CHECK(r1 != 0 && r2 != 0);
    CHECK(cc_cancel(c, r1));
    CHECK_INT(wait_req(c, &w, slow, 5000, pl, sizeof pl, &code), CC_EV_FAILED);
    CHECK_INT(wait_req(c, &w, r2, 8000, pl, sizeof pl, &code), CC_EV_DONE);
    drain(c);
    CHECK_INT(g_ended, 0);
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    FA(g_fa.refresh_status = 0);
    FA(g_fa.refresh_delay = 0);

    /* 回归（5f2068d8e 复核中危 2）：退出排队期间刷新先被拒（手动退出中只标记 dead），之后退出被取消——
     * 补推会话结束，不能停在“已登录但令牌已死” */
    char plain[96];
    snprintf(plain, sizeof plain, "http://127.0.0.1:%d/plain", port);
    CHECK_INT(login(c, &w, "alice", "pw", pl, sizeof pl, &code), CC_EV_DONE);
    drain(c);
    g_ended = 0;
    FA(g_fa.refresh_status = 401);
    FA(g_fa.refresh_code = 40002);
    FA(g_fa.refresh_delay = 300);
    FA(g_fa.plain_delay = 800);
    fa_expire();
    cc_req rjm = cc_auth_me(c);       /* 刷新 300 ms 后被拒：那时退出已入队 */
    cc_req hold = cc_diag_http_get(c, plain); /* 占住队列，让退出一直排着 */
    r = cc_auth_logout(c);
    CHECK(rjm && hold && r);
    CHECK_INT(wait_req(c, &w, rjm, 5000, pl, sizeof pl, &code), CC_EV_FAILED);
    drain(c);
    CHECK_INT(g_ended, 0); /* 退出还排着：压下 */
    cc_session_get(c, &si);
    CHECK(si.logged_in);
    CHECK(cc_cancel(c, r));
    CHECK_INT(wait_req(c, &w, r, 5000, pl, sizeof pl, &code), CC_EV_FAILED);
    CHECK_INT(wait_req(c, &w, hold, 5000, pl, sizeof pl, &code), CC_EV_DONE);
    for (int i = 0; i < 100 && g_ended == 0; i++) wait_req(c, &w, 0, 20, NULL, 0, NULL);
    drain(c);
    CHECK_INT(g_ended, 1);
    CHECK_INT(g_ended_code, CC_SESSION_REVOKED);
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    FA(g_fa.refresh_status = 0);
    FA(g_fa.refresh_delay = 0);

    /* 退出排队期间服务端踢下线（cc_auth_end_passive 执行时在手动退出中）：退出被取消时按 KICKED 补推；
     * 退出照常完成时丢弃（不推） */
    for (int cancel_it = 1; cancel_it >= 0; cancel_it--) {
        CHECK_INT(login(c, &w, "alice", "pw", pl, sizeof pl, &code), CC_EV_DONE);
        drain(c);
        g_ended = 0;
        FA(g_fa.plain_gate_at = cancel_it ? g_fa.plain_n + 2 : 0); /* hold2 挂住，直到取消了退出 */
        FA(g_fa.plain_open = false);
        hold = cc_diag_http_get(c, plain);
        cc_req kick = cc_auth_end_passive(c, CC_SESSION_KICKED);
        cc_req hold2 = cc_diag_http_get(c, plain); /* 踢下线执行完后退出仍排着 */
        r = cc_auth_logout(c);
        CHECK(hold && kick && hold2 && r);
        CHECK_INT(wait_req(c, &w, kick, 5000, pl, sizeof pl, &code), CC_EV_DONE);
        CHECK_STR(pl, "{\"ended\":false}");
        if (cancel_it) {
            CHECK(cc_cancel(c, r));
            FA(g_fa.plain_open = true);
            CHECK_INT(wait_req(c, &w, r, 5000, pl, sizeof pl, &code), CC_EV_FAILED);
            CHECK_INT(wait_req(c, &w, hold2, 5000, pl, sizeof pl, &code), CC_EV_DONE);
            for (int i = 0; i < 100 && g_ended == 0; i++) wait_req(c, &w, 0, 20, NULL, 0, NULL);
        } else {
            CHECK_INT(wait_req(c, &w, r, 8000, pl, sizeof pl, &code), CC_EV_DONE);
        }
        drain(c);
        CHECK_INT(g_ended, cancel_it ? 1 : 0);
        if (cancel_it) CHECK_INT(g_ended_code, CC_SESSION_KICKED);
        cc_session_get(c, &si);
        CHECK(!si.logged_in);
    }
    FA(g_fa.plain_delay = 0);

    /* 退出时限：列设备要 8 秒，5 秒左右放弃撤销，照样清会话 */
    CHECK_INT(login(c, &w, "alice", "pw", pl, sizeof pl, &code), CC_EV_DONE);
    FA(g_fa.devices_delay = 8000);
    uint64_t t0 = cc_now_ms();
    r = cc_auth_logout(c);
    CHECK_INT(wait_req(c, &w, r, 12000, pl, sizeof pl, &code), CC_EV_DONE);
    uint64_t el = cc_now_ms() - t0;
    CHECK(el >= 4500 && el < 6500);
    CHECK_STR(pl, "{\"revoked\":false}");
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    FA(g_fa.devices_delay = 0);

    free_core(c, &w);
    testsrv_stop(s, NULL);
}

/* ---------------------------------------------------------------- 单飞（直接用内部接口，多线程） */

typedef struct {
    cc_auth *auth;
    const char *method;
    const char *path; /* NULL = /things */
    int rc;
    int fail;
    int deadline_in;       /* >0：截止时刻 = 发起时 + 这么多毫秒 */
    cc_net_cancel *cancel; /* 可为 NULL */
    long status;
    bool smsg;   /* 失败带服务端说明 */
    uint64_t ms; /* 用时 */
} caller;

static void call_things(void *p) {
    caller *k = (caller *)p;
    cc_api_req q = { 0 };
    q.method = k->method;
    q.path = k->path ? k->path : "/things";
    q.cancel = k->cancel;
    cc_api_result r;
    uint64_t t0 = cc_now_ms();
    k->rc = cc_auth_call(k->auth, &q, &r, k->deadline_in > 0 ? t0 + (uint64_t)k->deadline_in : 0);
    k->ms = cc_now_ms() - t0;
    k->fail = r.fail;
    k->status = r.status;
    k->smsg = r.server_message;
    cc_api_result_free(&r);
}

static void logout_thread(void *p) {
    caller *k = (caller *)p;
    k->rc = cc_auth_do_logout(k->auth, 5000, NULL) ? 1 : 0;
}

static int g_end_calls, g_end_reason;
static cc_mutex g_end_mu;
static void on_end(void *ctx, int reason, const char *msg) {
    (void)ctx;
    (void)msg;
    cc_mutex_lock(&g_end_mu);
    g_end_calls++;
    g_end_reason = reason;
    cc_mutex_unlock(&g_end_mu);
}

#define NCALLERS 6

/* 同时发 NCALLERS 个请求，返回成功个数 */
static int burst(cc_auth *a, const char *method, caller *ks) {
    cc_thread th[NCALLERS];
    for (int i = 0; i < NCALLERS; i++) {
        memset(&ks[i], 0, sizeof ks[i]);
        ks[i].auth = a;
        ks[i].method = method;
        ks[i].path = NULL;
        ks[i].rc = -2;
        CHECK_INT(cc_thread_start(&th[i], call_things, &ks[i]), 0);
    }
    int ok = 0;
    for (int i = 0; i < NCALLERS; i++) {
        cc_thread_join(&th[i]);
        if (ks[i].rc == 0) ok++;
    }
    return ok;
}

void test_auth_singleflight(void) {
    fa_reset();
    cc_mutex_init(&g_end_mu);
    g_end_calls = 0;
    int port = 0;
    testsrv *s = fa_start(&port);
    cc_net_config nc = { CC_PROXY_DIRECT, NULL, 0, "chatly-auth-tests" };
    char err[256], base[96];
    cc_net *n = cc_net_create(&nc, err, sizeof err);
    snprintf(base, sizeof base, "http://127.0.0.1:%d", port);
    cc_api_config acfg = { base, "es", "windows", "4.2.0", "131" };
    cc_api *api = cc_api_create(n, &acfg);
    cc_auth *a = cc_auth_create(api, "Windows", "windows", on_end, NULL);
    CHECK(a != NULL);
    caller ks[NCALLERS];

    /* 未登录：不发请求 */
    cc_api_req q = { 0 };
    q.path = "/things";
    cc_api_result r;
    CHECK_INT(cc_auth_call(a, &q, &r, 0), -1);
    CHECK_INT(r.fail, CC_FAIL_UNAUTHORIZED);
    CHECK_STR(r.message, "未登录");
    cc_api_result_free(&r);
    CHECK_INT(testsrv_requests(s), 0);

    CHECK_INT(cc_auth_do_login(a, "alice", "pw", NULL, &r), 0);
    cc_api_result_free(&r);
    cc_mutex_lock(&g_fa.mu);
    CHECK(strstr(g_fa.login_body, "\"device_name\":\"Windows\"") != NULL);
    cc_mutex_unlock(&g_fa.mu);

    /* 并发 401：刷新慢（300 ms），6 个 GET 只触发一次刷新，全部重放成功 */
    FA(g_fa.refresh_delay = 300);
    fa_expire();
    CHECK_INT(burst(a, "GET", ks), NCALLERS);
    CHECK_INT(fa_get(&g_fa.refreshes), 1);
    CHECK_INT(cc_auth_refresh_count(a), 1);
    FA(g_fa.refresh_delay = 0);

    /* 别的请求已经刷新完，这个请求的 401 才到（被拒的令牌已不是当前令牌）：直接用新令牌重放，不再刷新 */
    fa_expire();
    caller slow = { a, "GET", "/things/slow", -2, 0, 0, NULL, 0, 0 };
    cc_thread st;
    CHECK_INT(cc_thread_start(&st, call_things, &slow), 0);
    cc_sleep_ms(150); /* 慢请求已被服务端判了 401，正在拖延回应 */
    caller fast = { a, "GET", NULL, -2, 0, 0, NULL, 0, 0 };
    call_things(&fast);
    CHECK_INT(fast.rc, 0);
    cc_thread_join(&st);
    CHECK_INT(slow.rc, 0);
    CHECK_INT(fa_get(&g_fa.slow_401), 1); /* 慢请求确实先吃了 401 再重放 */
    CHECK_INT(fa_get(&g_fa.refreshes), 2);

    /* 非 GET 不自动重放：刷新照样换好令牌，原请求返回 401；调用方再发一次就成功 */
    fa_expire();
    int posts = fa_get(&g_fa.things_post);
    q.method = "POST";
    q.json = "{}";
    CHECK_INT(cc_auth_call(a, &q, &r, 0), -1);
    CHECK_INT((int)r.status, 401);
    cc_api_result_free(&r);
    CHECK_INT(fa_get(&g_fa.refreshes), 3);
    CHECK_INT(fa_get(&g_fa.things_post), posts + 1);
    CHECK_INT(cc_auth_call(a, &q, &r, 0), 0);
    cc_api_result_free(&r);
    CHECK_INT(fa_get(&g_fa.things_post), posts + 2);
    q.method = NULL;
    q.json = NULL;

    /* 刷新暂时失败（慢 503）：并发请求都按刷新的失败返回，只刷新一次，仍在登录 */
    FA(g_fa.refresh_status = 503);
    FA(g_fa.refresh_code = 50302);
    FA(g_fa.refresh_delay = 800); /* 足够长，保证 6 个请求都在这一轮里等 */
    fa_expire();
    CHECK_INT(burst(a, "GET", ks), 0);
    for (int i = 0; i < NCALLERS; i++) CHECK_INT(ks[i].fail, CC_FAIL_SERVER);
    /* 发起刷新的与等那一轮的都不把刷新接口的说明当作原请求的服务端说明（318046a20 复核 L5） */
    for (int i = 0; i < NCALLERS; i++) CHECK(!ks[i].smsg);
    CHECK_INT(fa_get(&g_fa.refreshes), 4);
    cc_session_info si;
    cc_auth_get(a, &si);
    CHECK(si.logged_in);

    /* 刷新被拒（并发）：只刷新一次，会话结束回调只调一次 */
    FA(g_fa.refresh_status = 401);
    FA(g_fa.refresh_code = 40002);
    CHECK_INT(burst(a, "GET", ks), 0);
    CHECK_INT(fa_get(&g_fa.refreshes), 5);
    CHECK_INT(g_end_calls, 1);
    CHECK_INT(g_end_reason, CC_AUTH_END_REVOKED);
    cc_auth_get(a, &si);
    CHECK(!si.logged_in);
    FA(g_fa.refresh_status = 0);
    FA(g_fa.refresh_delay = 0);

    /* 重放后仍 401：会话失效（结束回调一次） */
    CHECK_INT(cc_auth_do_login(a, "alice", "pw", NULL, &r), 0);
    cc_api_result_free(&r);
    g_end_calls = 0;
    FA(g_fa.things_reject = true);
    int gets = fa_get(&g_fa.things_get);
    CHECK_INT(cc_auth_call(a, &q, &r, 0), -1);
    CHECK_INT((int)r.status, 401);
    cc_api_result_free(&r);
    CHECK_INT(fa_get(&g_fa.things_get), gets + 2); /* 原请求 + 刷新后重放一次 */
    CHECK_INT(g_end_calls, 1);
    cc_auth_get(a, &si);
    CHECK(!si.logged_in);
    FA(g_fa.things_reject = false);

    /* 40004（账号或密码错误）不触发刷新 */
    CHECK_INT(cc_auth_do_login(a, "alice", "pw", NULL, &r), 0);
    cc_api_result_free(&r);
    int refreshes = fa_get(&g_fa.refreshes);
    q.path = "/auth/login";
    q.method = "POST";
    q.json = "{\"username\":\"alice\",\"password\":\"bad\"}";
    CHECK_INT(cc_auth_call(a, &q, &r, 0), -1);
    CHECK(r.has_code && r.code == 40004);
    cc_api_result_free(&r);
    CHECK_INT(fa_get(&g_fa.refreshes), refreshes);

    /* 截止时刻：刷新慢于剩余时间时按超时返回 */
    q.path = "/things";
    q.method = NULL;
    q.json = NULL;
    FA(g_fa.refresh_delay = 3000);
    fa_expire();
    uint64_t t0 = cc_now_ms();
    CHECK_INT(cc_auth_call(a, &q, &r, cc_now_ms() + 800), -1);
    CHECK(cc_now_ms() - t0 < 2000);
    CHECK_INT(r.fail, CC_FAIL_TIMEOUT);
    cc_api_result_free(&r);
    FA(g_fa.refresh_delay = 0);

    /* 等别人那一轮的请求按自己的截止时刻返回，不陪着等完 */
    CHECK_INT(cc_auth_do_login(a, "alice", "pw", NULL, &r), 0);
    cc_api_result_free(&r);
    int rf0 = fa_get(&g_fa.refreshes);
    FA(g_fa.refresh_delay = 2000);
    fa_expire();
    caller ka = { a, "GET", NULL, -2, 0, 0, NULL, 0, 0 };
    CHECK_INT(cc_thread_start(&st, call_things, &ka), 0);
    cc_sleep_ms(200); /* ka 已在刷新 */
    caller kb = { a, "GET", NULL, -2, 0, 500, NULL, 0, 0 };
    call_things(&kb);
    CHECK_INT(kb.rc, -1);
    CHECK_INT(kb.fail, CC_FAIL_TIMEOUT);
    CHECK(kb.ms < 1200);
    /* 等待中被取消：很快以 cancelled 返回 */
    cc_net_cancel *cn = cc_net_cancel_new();
    caller kc = { a, "GET", NULL, -2, 0, 0, cn, 0, 0 };
    cc_thread ct;
    CHECK_INT(cc_thread_start(&ct, call_things, &kc), 0);
    cc_sleep_ms(300);
    uint64_t tf = cc_now_ms();
    cc_net_cancel_fire(cn);
    cc_thread_join(&ct);
    CHECK(cc_now_ms() - tf < 700);
    CHECK_INT(kc.rc, -1);
    CHECK_INT(kc.fail, CC_FAIL_CANCELLED);
    cc_net_cancel_free(cn);
    cc_thread_join(&st);
    CHECK_INT(ka.rc, 0);
    CHECK_INT(fa_get(&g_fa.refreshes), rf0 + 1);
    FA(g_fa.refresh_delay = 0);

    /* 401 在途时换了账号会话：旧请求维持 401，不拿新会话的令牌重放，也不刷新、不结束新会话 */
    g_end_calls = 0;
    fa_expire();
    int s401 = fa_get(&g_fa.slow_401), gets2 = fa_get(&g_fa.things_get), rf1 = fa_get(&g_fa.refreshes);
    caller ks1 = { a, "GET", "/things/slow", -2, 0, 0, NULL, 0, 0 };
    CHECK_INT(cc_thread_start(&st, call_things, &ks1), 0);
    cc_sleep_ms(150);
    cc_auth_clear(a);
    CHECK_INT(cc_auth_do_login(a, "alice", "pw", NULL, &r), 0);
    cc_api_result_free(&r);
    cc_thread_join(&st);
    CHECK_INT(ks1.rc, -1);
    CHECK_INT((int)ks1.status, 401);
    CHECK_INT(fa_get(&g_fa.slow_401), s401 + 1);
    CHECK_INT(fa_get(&g_fa.things_get), gets2 + 1); /* 只有那次 401，没有重放 */
    CHECK_INT(fa_get(&g_fa.refreshes), rf1);
    CHECK_INT(g_end_calls, 0);
    cc_auth_get(a, &si);
    CHECK(si.logged_in);

    /* 旧会话的刷新还在途时新会话的请求吃了 401：不沿用旧那一轮的结果，自己刷新并重放成功 */
    FA(g_fa.refresh_delay = 1000);
    fa_expire();
    caller ko = { a, "GET", NULL, -2, 0, 0, NULL, 0, 0 };
    CHECK_INT(cc_thread_start(&st, call_things, &ko), 0);
    cc_sleep_ms(200); /* ko 已在刷新（旧会话） */
    FA(g_fa.refresh_delay = 0);
    CHECK_INT(cc_auth_do_login(a, "alice", "pw", NULL, &r), 0);
    cc_api_result_free(&r);
    fa_expire();
    caller kn = { a, "GET", NULL, -2, 0, 0, NULL, 0, 0 };
    call_things(&kn);
    cc_thread_join(&st);
    CHECK_INT(ko.rc, -1);
    CHECK_INT((int)ko.status, 401);
    CHECK_INT(kn.rc, 0);
    CHECK_INT(fa_get(&g_fa.refreshes), rf1 + 2);
    CHECK_INT(g_end_calls, 0);
    cc_auth_get(a, &si);
    CHECK(si.logged_in);

    /* 发起者的截止时刻很短、那一轮因此超时：没有时限的等待者不采信这个超时，自己再刷新一次并成功 */
    CHECK_INT(cc_auth_do_login(a, "alice", "pw", NULL, &r), 0);
    cc_api_result_free(&r);
    int rf3 = fa_get(&g_fa.refreshes);
    FA(g_fa.refresh_delay = 1500);
    fa_expire();
    caller kd = { a, "GET", NULL, -2, 0, 400, NULL, 0, 0 };
    CHECK_INT(cc_thread_start(&st, call_things, &kd), 0);
    cc_sleep_ms(150); /* kd 已在刷新 */
    FA(g_fa.refresh_delay = 0);
    caller ke = { a, "GET", NULL, -2, 0, 0, NULL, 0, 0 };
    call_things(&ke);
    cc_thread_join(&st);
    CHECK_INT(kd.rc, -1);
    CHECK_INT(kd.fail, CC_FAIL_TIMEOUT);
    CHECK_INT(ke.rc, 0);
    CHECK_INT(fa_get(&g_fa.refreshes), rf3 + 2);

    /* 刷新响应没带 user：照样换上新令牌，保留原用户信息 */
    cc_session_info before_u;
    cc_auth_get(a, &before_u);
    FA(g_fa.refresh_omit_user = true);
    fa_expire();
    caller ku = { a, "GET", NULL, -2, 0, 0, NULL, 0, 0 };
    call_things(&ku);
    CHECK_INT(ku.rc, 0);
    cc_auth_get(a, &si);
    CHECK(si.logged_in);
    CHECK(before_u.nickname[0] != 0);
    CHECK_STR(si.nickname, before_u.nickname);
    CHECK_STR(si.user_id, "u1");
    FA(g_fa.refresh_omit_user = false);

    /* 手动退出进行中刷新被拒：不推会话结束，之后的请求也不再刷新 */
    g_end_calls = 0;
    FA(g_fa.revoke_delay = 1200);
    caller kl = { a, NULL, NULL, -2, 0, 0, NULL, 0, 0 };
    CHECK_INT(cc_thread_start(&st, logout_thread, &kl), 0);
    cc_sleep_ms(300); /* 列设备已完成，撤销请求被服务端拖着 */
    FA(g_fa.refresh_status = 401);
    FA(g_fa.refresh_code = 40002);
    fa_expire();
    int rf4 = fa_get(&g_fa.refreshes);
    caller kg1 = { a, "GET", NULL, -2, 0, 0, NULL, 0, 0 }, kg2 = kg1;
    call_things(&kg1);
    call_things(&kg2);
    CHECK_INT(kg1.rc, -1);
    CHECK_INT(kg2.rc, -1);
    CHECK_INT((int)kg2.status, 401);
    CHECK_INT(fa_get(&g_fa.refreshes), rf4 + 1);
    cc_thread_join(&st);
    CHECK_INT(kl.rc, 1); /* 撤销请求在令牌失效前已被服务端接受 */
    CHECK_INT(g_end_calls, 0);
    cc_auth_get(a, &si);
    CHECK(!si.logged_in);
    FA(g_fa.revoke_delay = 0);
    FA(g_fa.refresh_status = 0);
    FA(g_fa.refresh_code = 0);

    /* 没有刷新令牌：401 直接结束会话，不发刷新、也不计刷新次数 */
    g_end_calls = 0;
    CHECK_INT(cc_auth_do_login(a, "alice", "pw-nort", NULL, &r), 0);
    cc_api_result_free(&r);
    int rf2 = fa_get(&g_fa.refreshes), rc2 = cc_auth_refresh_count(a);
    fa_expire();
    caller kr = { a, "GET", NULL, -2, 0, 0, NULL, 0, 0 };
    call_things(&kr);
    CHECK_INT(kr.rc, -1);
    CHECK_INT((int)kr.status, 401);
    CHECK_INT(fa_get(&g_fa.refreshes), rf2);
    CHECK_INT(cc_auth_refresh_count(a), rc2);
    CHECK_INT(g_end_calls, 1);

    /* 退出：当前设备 ID 带路径字符时不拼进撤销路径 */
    CHECK_INT(cc_auth_do_login(a, "alice", "pw", NULL, &r), 0);
    cc_api_result_free(&r);
    FA(g_fa.devices_mode = 3);
    int rv = fa_get(&g_fa.revokes);
    CHECK(!cc_auth_do_logout(a, 2000, NULL));
    CHECK_INT(fa_get(&g_fa.revokes), rv);
    cc_auth_get(a, &si);
    CHECK(!si.logged_in);
    FA(g_fa.devices_mode = 0);

    /* 账号规范化 */
    char out[32];
    cc_auth_normalize_account("  Ab.C_d-9 \t", out, sizeof out);
    CHECK_STR(out, "ab.c_d-9");
    cc_auth_normalize_account("   ", out, sizeof out);
    CHECK_STR(out, "");
    /* Unicode 空白（同 Swift .whitespacesAndNewlines，与记住账号同一规则，T075）：U+00A0、U+3000、\v、\f、U+2028、U+0085 */
    cc_auth_normalize_account("\xC2\xA0\xE3\x80\x80\v\fAna\xE2\x80\xA8\xC2\x85", out, sizeof out);
    CHECK_STR(out, "ana");
    cc_auth_normalize_account("a\xC2\xA0" "B", out, sizeof out); /* 中间的不动 */
    CHECK_STR(out, "a\xC2\xA0" "b");
    cc_auth_normalize_account("\xEF\xBB\xBF" "x", out, sizeof out); /* U+FEFF 不算空白（同 Foundation） */
    CHECK_STR(out, "\xEF\xBB\xBF" "x");

    cc_auth_destroy(a);
    cc_api_destroy(api);
    cc_net_destroy(n);
    testsrv_stop(s, NULL);
    cc_mutex_destroy(&g_end_mu);
}

/* ---------------------------------------------------------------- 用户协议 */

static void fp_of(const char *title, const char *content, char out[65]) {
    cc_sha256_ctx h;
    cc_sha256_init(&h);
    cc_sha256_update(&h, title, strlen(title));
    cc_sha256_update(&h, "\x1f", 1);
    cc_sha256_update(&h, content, strlen(content));
    uint8_t d[32];
    cc_sha256_final(&h, d);
    cc_hex_lower(d, 32, out);
}

static uint32_t load_agreement(cc_core *c, waker *w, char *pl, size_t cap) {
    cc_req r = cc_agreement_load(c);
    CHECK(r != 0);
    int32_t code;
    return wait_req(c, w, r, 10000, pl, cap, &code);
}

void test_auth_agreement(void) {
    fa_reset();
    char dir[1024];
    snprintf(dir, sizeof dir, "%s" SEP ".." SEP "auth-test", t_fixtures_dir);
    cc_path_remove_tree(dir);
    CHECK_INT(cc_path_mkdirs(dir), 0);
    int port = 0;
    testsrv *s = fa_start(&port);
    waker w;
    /* 预置文件：本环境旧格式（不带语言）的键，加 17 种别的语言（超过内存里的 16 个槽位） */
    char apath[1100], base1[96];
    snprintf(apath, sizeof apath, "%s" SEP "agreement.json", dir);
    snprintf(base1, sizeof base1, "http://127.0.0.1:%d", port);
    {
        char pre[8192];
        int o = snprintf(pre, sizeof pre, "{\"%s\":\"%064d\"", base1, 0);
        for (int i = 0; i < 17; i++) o += snprintf(pre + o, sizeof pre - (size_t)o, ",\"%s#l%d\":\"%064d\"", base1, i, i + 1);
        o += snprintf(pre + o, sizeof pre - (size_t)o, "}");
        CHECK_INT(cc_file_write_atomic(apath, pre, (size_t)o), 0);
    }
    cc_core *c = make_core(&w, port, dir);
    CHECK(c != NULL);
    if (!c) return;
    char pl[4096], fp[65], want[160];

    /* 第一次 503，自动重试后成功；按界面语言带 lang；第一次看到：未同意、不算更新 */
    FA(g_fa.agree_fail = 1);
    FA(g_fa.agree_title = "  Términos ");
    FA(g_fa.agree_content = "<p>v1</p>\\n");
    CHECK_INT(load_agreement(c, &w, pl, sizeof pl), CC_EV_DONE);
    CHECK_INT(fa_get(&g_fa.agreements), 2);
    cc_mutex_lock(&g_fa.mu);
    CHECK_STR(g_fa.agree_path, "/settings/user-agreement?lang=es");
    cc_mutex_unlock(&g_fa.mu);
    fp_of("Términos", "<p>v1</p>", fp); /* 首尾空白（含换行）不计入指纹 */
    snprintf(want, sizeof want, "\"fingerprint\":\"%s\"", fp);
    CHECK(strstr(pl, want) != NULL);
    CHECK(strstr(pl, "\"configured\":true") != NULL);
    CHECK(strstr(pl, "\"accepted\":false") != NULL && strstr(pl, "\"updated\":false") != NULL);

    /* 同意后再加载：accepted；旧格式的键被去掉，内存放不下的语言记录仍保留在文件里 */
    CHECK_INT(cc_agreement_set(c, fp, true), 0);
    {
        char *pd = NULL, k[160];
        size_t pn = 0;
        CHECK_INT(cc_file_read_all(apath, 0, &pd, &pn), 0);
        if (pd) {
            snprintf(k, sizeof k, "\"%s\":", base1);
            CHECK(strstr(pd, k) == NULL);
            for (int i = 0; i < 17; i++) {
                snprintf(k, sizeof k, "\"%s#l%d\"", base1, i);
                CHECK(strstr(pd, k) != NULL);
            }
            free(pd);
        }
    }
    CHECK_INT(load_agreement(c, &w, pl, sizeof pl), CC_EV_DONE);
    CHECK(strstr(pl, "\"accepted\":true") != NULL && strstr(pl, "\"updated\":false") != NULL);

    /* 重启核心：同意记录还在（文件里本环境有 18 种语言，西语排在 16 个槽位之外，要回文件查） */
    free_core(c, &w);
    c = make_core(&w, port, dir);
    CHECK_INT(load_agreement(c, &w, pl, sizeof pl), CC_EV_DONE);
    CHECK(strstr(pl, "\"accepted\":true") != NULL);

    /* 协议改了：需要重新确认 */
    FA(g_fa.agree_content = "<p>v2</p>");
    CHECK_INT(load_agreement(c, &w, pl, sizeof pl), CC_EV_DONE);
    CHECK(strstr(pl, "\"accepted\":false") != NULL && strstr(pl, "\"updated\":true") != NULL);

    /* 占位文档：未配置，没有指纹 */
    FA(g_fa.agree_content = "<p>用户协议内容尚未配置。</p>");
    CHECK_INT(load_agreement(c, &w, pl, sizeof pl), CC_EV_DONE);
    CHECK(strstr(pl, "\"configured\":false") != NULL && strstr(pl, "\"fingerprint\":null") != NULL);
    CHECK(strstr(pl, "\"accepted\":false") != NULL && strstr(pl, "\"updated\":false") != NULL);

    /* 界面语言改成中文：lang=zh */
    cc_app_prefs ap;
    cc_prefs_get(c, &ap);
    snprintf(ap.language, sizeof ap.language, "zh-Hans");
    CHECK_INT(cc_prefs_set(c, &ap), 0);
    FA(g_fa.agree_content = "<p>v2</p>");
    CHECK_INT(load_agreement(c, &w, pl, sizeof pl), CC_EV_DONE);
    cc_mutex_lock(&g_fa.mu);
    CHECK_STR(g_fa.agree_path, "/settings/user-agreement?lang=zh");
    cc_mutex_unlock(&g_fa.mu);
    /* 同意按语言分开记：中文从没同意过，不算“更新了” */
    CHECK(strstr(pl, "\"accepted\":false") != NULL && strstr(pl, "\"updated\":false") != NULL);
    char fpzh[65];
    fp_of("Términos", "<p>v2</p>", fpzh);
    CHECK_INT(cc_agreement_set(c, fpzh, true), 0);
    CHECK_INT(load_agreement(c, &w, pl, sizeof pl), CC_EV_DONE);
    CHECK(strstr(pl, "\"accepted\":true") != NULL);
    /* 切回西语：西语仍是同意过 v1、现在是 v2，需要重新确认 */
    snprintf(ap.language, sizeof ap.language, "es");
    CHECK_INT(cc_prefs_set(c, &ap), 0);
    CHECK_INT(load_agreement(c, &w, pl, sizeof pl), CC_EV_DONE);
    CHECK(strstr(pl, "\"accepted\":false") != NULL && strstr(pl, "\"updated\":true") != NULL);
    /* 没加载过的指纹不能同意 */
    char fpx[65];
    fp_of("Términos", "<p>never shown</p>", fpx);
    CHECK_INT(cc_agreement_set(c, fpx, true), CC_ERR_INVALID);

    /* 一直失败：重试 3 次后报失败 */
    FA(g_fa.agree_fail = 5);
    int before = fa_get(&g_fa.agreements);
    CHECK_INT(load_agreement(c, &w, pl, sizeof pl), CC_EV_FAILED);
    CHECK_INT(fa_get(&g_fa.agreements), before + 3);
    FA(g_fa.agree_fail = 0);

    /* 参数：指纹必须是 64 位小写十六进制 */
    CHECK_INT(cc_agreement_set(c, "abc", true), CC_ERR_INVALID);
    CHECK_INT(cc_agreement_set(c, NULL, true), CC_ERR_INVALID);

    /* 换一个环境（另一个 API 地址）：互不影响；两条记录都写在同一个文件里 */
    int port2 = 0;
    testsrv *s2 = fa_start(&port2);
    waker w2;
    cc_core *c2 = make_core(&w2, port2, dir);
    FA(g_fa.agree_content = "<p>v1</p>");
    CHECK_INT(load_agreement(c2, &w2, pl, sizeof pl), CC_EV_DONE);
    CHECK(strstr(pl, "\"accepted\":false") != NULL);
    char fp2[65];
    fp_of("Términos", "<p>v1</p>", fp2);
    CHECK_INT(cc_agreement_set(c2, fp2, true), 0);
    char path[1100], *data = NULL;
    size_t len = 0;
    snprintf(path, sizeof path, "%s" SEP "agreement.json", dir);
    CHECK_INT(cc_file_read_all(path, 0, &data, &len), 0);
    if (data) {
        char k[128];
        snprintf(k, sizeof k, "\"%s#zh\"", base1);
        CHECK(strstr(data, k) != NULL);
        snprintf(k, sizeof k, "\"%s#es\"", base1);
        CHECK(strstr(data, k) != NULL);
        snprintf(k, sizeof k, "\"http://127.0.0.1:%d#es\"", port2);
        CHECK(strstr(data, k) != NULL);
        free(data);
    }
    /* 撤回同意 */
    CHECK_INT(cc_agreement_set(c2, fp2, false), 0);
    CHECK_INT(load_agreement(c2, &w2, pl, sizeof pl), CC_EV_DONE);
    CHECK(strstr(pl, "\"accepted\":false") != NULL);
    free_core(c2, &w2);
    testsrv_stop(s2, NULL);

    /* 撤回本环境全部语言：文件里不再有本环境的任何键（含内存放不下的语言） */
    CHECK_INT(cc_agreement_set(c, NULL, false), 0);
    CHECK_INT(load_agreement(c, &w, pl, sizeof pl), CC_EV_DONE);
    CHECK(strstr(pl, "\"accepted\":false") != NULL && strstr(pl, "\"updated\":false") != NULL);
    {
        char *pd = NULL;
        size_t pn = 0;
        CHECK_INT(cc_file_read_all(apath, 0, &pd, &pn), 0);
        if (pd) {
            CHECK(strstr(pd, base1) == NULL);
            char k[96];
            snprintf(k, sizeof k, "http://127.0.0.1:%d#es", port2);
            CHECK(strstr(pd, k) == NULL); /* c2 已撤回过 */
            free(pd);
        }
    }

    /* 文件里本环境有 17 种语言、西语排在第 17 位（启动时装不进内存）：加载西语时回文件查到同意记录 */
    free_core(c, &w);
    {
        char fpv1[65], pre[8192];
        fp_of("Términos", "<p>v1</p>", fpv1);
        int o = snprintf(pre, sizeof pre, "{");
        for (int i = 0; i < 16; i++) o += snprintf(pre + o, sizeof pre - (size_t)o, "\"%s#l%d\":\"%064d\",", base1, i, i + 1);
        o += snprintf(pre + o, sizeof pre - (size_t)o, "\"%s#es\":\"%s\"}", base1, fpv1);
        CHECK_INT(cc_file_write_atomic(apath, pre, (size_t)o), 0);
    }
    c = make_core(&w, port, dir);
    FA(g_fa.agree_content = "<p>v1</p>");
    CHECK_INT(load_agreement(c, &w, pl, sizeof pl), CC_EV_DONE);
    cc_mutex_lock(&g_fa.mu);
    CHECK_STR(g_fa.agree_path, "/settings/user-agreement?lang=es");
    cc_mutex_unlock(&g_fa.mu);
    CHECK(strstr(pl, "\"accepted\":true") != NULL);

    free_core(c, &w);
    testsrv_stop(s, NULL);
    cc_path_remove_tree(dir);
}
