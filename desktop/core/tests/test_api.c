/* 请求框架（022 T070）：请求头与 URL 编码、每类错误的分类、业务码与文案、信封、网络层失败与取消、失败日志、
 * 经核心的诊断命令与按请求 ID 取消。服务端用 testsrv 的 SRV_HTTP_SCRIPT（按全局变量回应并记下请求头与请求体）。 */
#include <stdint.h>
#include <stdlib.h>
#include "../include/chatly_core.h"
#include "../src/api.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/net.h"
#include "../src/thread.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static cc_net *api_net(void) {
    cc_net_config cfg = { CC_PROXY_DIRECT, NULL, 0, "chatly-api-tests" };
    char err[256];
    cc_net *n = cc_net_create(&cfg, err, sizeof err);
    CHECK(n != NULL);
    return n;
}

static void base_for(char *out, size_t cap, int port) { snprintf(out, cap, "http://127.0.0.1:%d/api/v1/", port); }

/* 请求头里取一项（名称不分大小写）；没有返回 NULL */
static const char *hdr(const char *head, const char *name, char *out, size_t cap) {
    size_t nl = strlen(name);
    for (const char *p = strstr(head, "\r\n"); p; p = strstr(p + 2, "\r\n")) {
        const char *l = p + 2;
        size_t i = 0;
        for (; i < nl; i++) {
            char a = l[i], b = name[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
        }
        if (i < nl || l[nl] != ':') continue;
        const char *v = l + nl + 1;
        while (*v == ' ') v++;
        const char *e = strstr(v, "\r\n");
        size_t n = e ? (size_t)(e - v) : strlen(v);
        if (n >= cap) n = cap - 1;
        memcpy(out, v, n);
        out[n] = 0;
        return out;
    }
    return NULL;
}

static void script(int status, const char *body) {
    testsrv_script_status = status;
    testsrv_script_ctype = "application/json";
    testsrv_script_body = body;
    testsrv_script_raw = NULL;
}

/* 起一个按脚本回应的服务端，发一次请求，停服务端（统计写入 *st） */
static int call_once(cc_api_config *cfg, const cc_api_req *req, cc_api_result *res, testsrv_stats *st) {
    cc_net *n = api_net();
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_SCRIPT, &port);
    char base[96];
    base_for(base, sizeof base, port);
    cfg->base_url = base;
    cc_api *a = cc_api_create(n, cfg);
    CHECK(a != NULL);
    int rc = cc_api_call(a, req, res);
    testsrv_stop(s, st);
    cc_api_destroy(a);
    cc_net_destroy(n);
    return rc;
}

void test_api_headers(void) {
    cc_api_config cfg = { NULL, "zh-Hans", "macos", "4.1.0", "130" };
    cc_api_kv qv[] = { { "q", "a b&c=d" }, { "skip", NULL }, { "名", "ü/%" }, { "e", "%41+" } };
    cc_api_req q = { 0 };
    q.path = "/rooms/abc 你好/x";
    q.query = qv;
    q.nquery = 4;
    q.bearer = "tok.en-1";
    cc_api_result r;
    testsrv_stats st;
    script(200, "{\"data\":{\"ok\":true}}");
    CHECK_INT(call_once(&cfg, &q, &r, &st), 0);
    cc_api_result_free(&r);
    CHECK_STR(st.last_path,
              "/api/v1/rooms/abc%20%E4%BD%A0%E5%A5%BD/x?q=a%20b%26c%3Dd&%E5%90%8D=%C3%BC%2F%25&e=%2541%2B");
    char v[256];
    CHECK_STR(hdr(st.last_head, "Accept", v, sizeof v), "application/json");
    CHECK_STR(hdr(st.last_head, "Authorization", v, sizeof v), "Bearer tok.en-1");
    CHECK_STR(hdr(st.last_head, "X-App-Lang", v, sizeof v), "zh");
    CHECK_STR(hdr(st.last_head, "Accept-Language", v, sizeof v), "zh-Hans");
    CHECK_STR(hdr(st.last_head, "X-Client-Platform", v, sizeof v), "macos");
    CHECK_STR(hdr(st.last_head, "X-Client-Version", v, sizeof v), "4.1.0");
    CHECK_STR(hdr(st.last_head, "X-Client-Build", v, sizeof v), "130");
    CHECK(hdr(st.last_head, "Content-Type", v, sizeof v) == NULL); /* 没有请求体 */
    CHECK(hdr(st.last_head, "X-App-Edition", v, sizeof v) == NULL);
    CHECK(strncmp(st.last_head, "GET ", 4) == 0);

    /* POST 带体；空值的版本头不发；非中文界面 X-App-Lang 为 es；令牌为空串不发 */
    cc_api_config cfg2 = { NULL, "es-419", "windows", "", NULL };
    cc_api_req p = { 0 };
    p.method = "POST";
    p.path = "/auth/login";
    p.json = "{\"phone\":\"x\"}";
    p.bearer = "";
    script(200, "{}");
    CHECK_INT(call_once(&cfg2, &p, &r, &st), 0);
    cc_api_result_free(&r);
    CHECK(strncmp(st.last_head, "POST /api/v1/auth/login ", 24) == 0);
    CHECK_STR(hdr(st.last_head, "Content-Type", v, sizeof v), "application/json");
    CHECK_STR(st.last_body, "{\"phone\":\"x\"}");
    CHECK_INT(st.last_body_len, 13);
    CHECK_STR(hdr(st.last_head, "X-App-Lang", v, sizeof v), "es");
    CHECK_STR(hdr(st.last_head, "Accept-Language", v, sizeof v), "es-419");
    CHECK_STR(hdr(st.last_head, "X-Client-Platform", v, sizeof v), "windows");
    CHECK(hdr(st.last_head, "X-Client-Version", v, sizeof v) == NULL);
    CHECK(hdr(st.last_head, "X-Client-Build", v, sizeof v) == NULL);
    CHECK(hdr(st.last_head, "Authorization", v, sizeof v) == NULL);

    /* json_len 指定长度；语言为 NULL 按 es 且不发 Accept-Language；带换行的界面语言不发；切换语言 */
    cc_api_config cfg3 = { NULL, NULL, "macos", "1\r\nX-Evil: 1", "2" };
    p.json = "{\"a\":1}trailing";
    p.json_len = 7;
    script(200, "{}");
    CHECK_INT(call_once(&cfg3, &p, &r, &st), 0);
    cc_api_result_free(&r);
    CHECK_STR(st.last_body, "{\"a\":1}");
    CHECK_STR(hdr(st.last_head, "X-App-Lang", v, sizeof v), "es");
#ifndef __APPLE__
    CHECK(hdr(st.last_head, "Accept-Language", v, sizeof v) == NULL); /* macOS 的 NSURLSession 会自动补系统默认值 */
#endif
    CHECK(hdr(st.last_head, "X-Client-Version", v, sizeof v) == NULL); /* 含换行：不发 */
    CHECK(hdr(st.last_head, "X-Evil", v, sizeof v) == NULL);

    cc_net *n = api_net();
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_SCRIPT, &port);
    char base[96];
    base_for(base, sizeof base, port);
    cc_api_config cfg4 = { base, "es", "macos", "1", "2" };
    cc_api *a = cc_api_create(n, &cfg4);
    cc_api_set_language(a, "ZH-hant");
    cc_api_req g = { 0 };
    g.path = "/x";
    CHECK_INT(cc_api_call(a, &g, &r), 0);
    cc_api_result_free(&r);
    testsrv_stop(s, &st);
    CHECK_STR(hdr(st.last_head, "X-App-Lang", v, sizeof v), "zh");
    CHECK_STR(hdr(st.last_head, "Accept-Language", v, sizeof v), "ZH-hant");
    /* 语言规则与 Swift 一致：按 - _ 切分后第一段是 zh */
    static const struct { const char *tag, *want; } langs[] = {
        { "zhx", "es" }, { "-zh", "zh" }, { "zh_CN", "zh" }, { "zh", "zh" }, { "z", "es" }, { "es-zh", "es" },
    };
    for (size_t li = 0; li < sizeof langs / sizeof *langs; li++) {
        s = testsrv_start(SRV_HTTP_SCRIPT, &port);
        base_for(base, sizeof base, port);
        cc_api_config lc = { base, langs[li].tag, "macos", "1", "2" };
        cc_api *la = cc_api_create(n, &lc);
        CHECK_INT(cc_api_call(la, &g, &r), 0);
        cc_api_result_free(&r);
        testsrv_stop(s, &st);
        CHECK_STR(hdr(st.last_head, "X-App-Lang", v, sizeof v), langs[li].want);
        cc_api_destroy(la);
    }
    CHECK_STR(st.last_path, "/api/v1/x"); /* 基址结尾的 / 去掉，不会出现 // */
    cc_api_destroy(a);
    cc_net_destroy(n);
}

typedef struct {
    int status;
    const char *body;
    int fail;
    int has_code;
    long long code;
    const char *msg;
    int token_rejected;
} err_case;

void test_api_errors(void) {
    static const err_case cases[] = {
        { 401, "", CC_FAIL_UNAUTHORIZED, 0, 0, "HTTP 401", 1 },
        { 401, "{\"code\":40002,\"message\":\"  令牌无效\\n\"}", CC_FAIL_UNAUTHORIZED, 1, 40002, "令牌无效", 1 },
        { 401, "{\"code\":40001}", CC_FAIL_UNAUTHORIZED, 1, 40001, "HTTP 401", 1 },
        { 401, "{\"code\":40003}", CC_FAIL_UNAUTHORIZED, 1, 40003, "HTTP 401", 1 },
        { 401, "{\"code\":\"40004\",\"error\":\"账号或密码错误\"}", CC_FAIL_UNAUTHORIZED, 1, 40004, "账号或密码错误", 0 },
        { 403, "{\"code\":40306,\"message\":\"\",\"error\":\" \",\"detail\":\"对方已注销\"}", CC_FAIL_FORBIDDEN, 1, 40306, "对方已注销", 0 },
        { 404, "{\"code\":40411}", CC_FAIL_NOT_FOUND, 1, 40411, "HTTP 404", 0 },
        { 409, "{\"code\":40902,\"message\":\"会话模式冲突\"}", CC_FAIL_UNKNOWN, 1, 40902, "会话模式冲突", 0 },
        { 426, "{}", CC_FAIL_UPGRADE_REQUIRED, 0, 0, "HTTP 426", 0 },
        { 400, "{\"code\":42601,\"message\":\"请升级\"}", CC_FAIL_UPGRADE_REQUIRED, 1, 42601, "请升级", 0 },
        { 400, "{\"code\":\" 42601 \"}", CC_FAIL_UPGRADE_REQUIRED, 1, 42601, "HTTP 400", 0 },
        { 500, "<html>bad gateway</html>", CC_FAIL_SERVER, 0, 0, "HTTP 500", 0 },
        { 503, "{\"message\":\"\\u3000维护中\\u00a0\"}", CC_FAIL_SERVER, 0, 0, "维护中", 0 },
        { 599, "{}", CC_FAIL_SERVER, 0, 0, "HTTP 599", 0 },
        { 400, "{\"code\":true,\"message\":7}", CC_FAIL_UNKNOWN, 0, 0, "HTTP 400", 0 },
        { 400, "{\"code\":1.5}", CC_FAIL_UNKNOWN, 1, 1, "HTTP 400", 0 },          /* 与 Swift 的 intValue 一致：取整数部分 */
        { 400, "{\"code\":42601.5}", CC_FAIL_UPGRADE_REQUIRED, 1, 42601, "HTTP 400", 0 },
        { 400, "{\"code\":\"\\t42601\"}", CC_FAIL_UPGRADE_REQUIRED, 1, 42601, "HTTP 400", 0 },
        { 400, "{\"code\":\"9223372036854775807\"}", CC_FAIL_UNKNOWN, 1, INT64_MAX, "HTTP 400", 0 },
        { 400, "{\"code\":\"-9223372036854775808\"}", CC_FAIL_UNKNOWN, 1, INT64_MIN, "HTTP 400", 0 },
        { 400, "{\"code\":\"9223372036854775808\"}", CC_FAIL_UNKNOWN, 0, 0, "HTTP 400", 0 },
        { 400, "{\"code\":1e30}", CC_FAIL_UNKNOWN, 0, 0, "HTTP 400", 0 },
        { 400, "{\"message\":\"\\u2003\\u205f提示\\u2028\\u0085\"}", CC_FAIL_UNKNOWN, 0, 0, "提示", 0 },
        { 400, "{\"message\":\"\\u2003\\u3000\",\"error\":\"次选\"}", CC_FAIL_UNKNOWN, 0, 0, "次选", 0 },
        { 400, "{\"code\":40000.0}", CC_FAIL_UNKNOWN, 1, 40000, "HTTP 400", 0 },
        { 400, "{\"code\":\"-7\"}", CC_FAIL_UNKNOWN, 1, -7, "HTTP 400", 0 },
        { 400, "{\"code\":\"12a\"}", CC_FAIL_UNKNOWN, 0, 0, "HTTP 400", 0 },
        { 400, "[1]", CC_FAIL_UNKNOWN, 0, 0, "HTTP 400", 0 },
        { 302, "{}", CC_FAIL_UNKNOWN, 0, 0, "HTTP 302", 0 },
        { 200, "not json", CC_FAIL_DECODING, 0, 0, "响应解析失败", 0 },
    };
    cc_api_config cfg = { NULL, "es", "macos", "1", "2" };
    cc_api_req q = { 0 };
    q.path = "/e";
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        const err_case *c = &cases[i];
        script(c->status, c->body);
        cc_api_result r;
        int rc = call_once(&cfg, &q, &r, NULL);
        if (r.fail != c->fail || strcmp(r.message, c->msg) != 0)
            fprintf(stderr, "    用例 %zu：fail=%d message=%s\n", i, r.fail, r.message);
        CHECK_INT(rc, -1);
        CHECK_INT(r.fail, c->fail);
        CHECK_INT(r.status, c->status);
        CHECK_INT(r.has_code, c->has_code);
        if (c->has_code) CHECK_INT(r.code, c->code);
        CHECK_STR(r.message, c->msg);
        /* 说明来源（T020/T021 核心缺口 1）：核心补的“HTTP <状态>”与“响应解析失败”不算服务端说明 */
        bool diag = strncmp(c->msg, "HTTP ", 5) == 0 || strcmp(c->msg, "响应解析失败") == 0;
        CHECK_INT(r.server_message, !diag);
        CHECK_INT(cc_api_token_rejected(&r), c->token_rejected);
        CHECK_INT(r.net_err, 0);
        cc_api_result_free(&r);
    }
    /* 文案超长：在 UTF-8 字符边界截断 */
    char body[2200];
    int bn = snprintf(body, sizeof body, "{\"message\":\"");
    for (int i = 0; i < 300; i++) bn += snprintf(body + bn, sizeof body - (size_t)bn, "错误");
    snprintf(body + bn, sizeof body - (size_t)bn, "\"}");
    script(500, body);
    cc_api_result r;
    call_once(&cfg, &q, &r, NULL);
    CHECK(strlen(r.message) == 510); /* 170 个三字节字符，不切半个 */
    CHECK(strncmp(r.message, "错误", 6) == 0);
    cc_api_result_free(&r);
    CHECK_STR(cc_api_fail_name(CC_FAIL_UPGRADE_REQUIRED), "upgrade_required");
    CHECK_STR(cc_api_fail_name(99), "unknown");
    CHECK_STR(cc_api_fail_name(-1), "unknown");
}

void test_api_envelope(void) {
    cc_api_config cfg = { NULL, "es", "macos", "1", "2" };
    cc_api_req q = { 0 };
    q.path = "/v";
    cc_api_result r;
    struct {
        const char *body, *want; /* want：payload 序列化；NULL 表示没有 payload */
    } cases[] = {
        { "{\"success\":true,\"data\":{\"a\":1},\"item\":{\"b\":2}}", "{\"a\":1}" },
        { "{\"data\":null,\"item\":[1,2]}", "[1,2]" },
        { "{\"item\":null,\"x\":1}", "{\"item\":null,\"x\":1}" },
        { "{\"x\":1}", "{\"x\":1}" },
        { "[1,2]", "[1,2]" },
        { "{\"data\":0}", "0" },
        { "", NULL },
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        script(200, cases[i].body);
        CHECK_INT(call_once(&cfg, &q, &r, NULL), 0);
        CHECK_INT(r.fail, CC_FAIL_NONE);
        CHECK_INT(r.status, 200);
        if (cases[i].want) {
            char *js = cj_val_write(r.payload, NULL);
            CHECK_STR(js, cases[i].want);
            free(js);
        } else {
            CHECK(r.payload == NULL);
        }
        cc_api_result_free(&r);
    }
    /* 201/204 也是成功 */
    script(204, "");
    CHECK_INT(call_once(&cfg, &q, &r, NULL), 0);
    CHECK_INT(r.status, 204);
    cc_api_result_free(&r);
    /* raw：正文不解析 */
    q.raw = true;
    script(200, "\x89PNG not json");
    CHECK_INT(call_once(&cfg, &q, &r, NULL), 0);
    CHECK(r.doc == NULL && r.payload == NULL);
    CHECK_INT(r.len, 13);
    CHECK(memcmp(r.body, "\x89PNG", 4) == 0);
    cc_api_result_free(&r);
}

typedef struct {
    cc_net_cancel *c;
    int ms;
} fire_job;

static void fire_later(void *p) {
    fire_job *j = (fire_job *)p;
    cc_sleep_ms(j->ms);
    cc_net_cancel_fire(j->c);
}

void test_api_transport(void) {
    cc_net *n = api_net();
    if (!n) return;
    cc_api_result r;
    cc_api_req q = { 0 };
    q.path = "/t";

    /* 连接被拒：offline。先占一个端口再停掉，拿到一个大概率没人监听的端口 */
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_OK, &port);
    testsrv_stop(s, NULL);
    char base[96];
    base_for(base, sizeof base, port);
    cc_api_config cfg = { base, "es", "macos", "1", "2" };
    cc_api *a = cc_api_create(n, &cfg);
    CHECK_INT(cc_api_call(a, &q, &r), -1);
    CHECK_INT(r.fail, CC_FAIL_OFFLINE);
    CHECK_INT(r.net_err, CC_ERR_NETWORK);
    CHECK_INT(r.status, 0);
    CHECK(r.message[0] != 0);
    cc_api_result_free(&r);
    cc_api_destroy(a);

    /* 超时与取消 */
    s = testsrv_start(SRV_SILENT, &port);
    base_for(base, sizeof base, port);
    a = cc_api_create(n, &cfg);
    q.timeout_ms = 400;
    uint64_t t0 = cc_now_ms();
    CHECK_INT(cc_api_call(a, &q, &r), -1);
    CHECK_INT(r.fail, CC_FAIL_TIMEOUT);
    CHECK_INT(r.net_err, CC_ERR_TIMEOUT);
    CHECK(cc_now_ms() - t0 < 3000);
    cc_api_result_free(&r);
    q.timeout_ms = 10000;
    q.cancel = cc_net_cancel_new();
    fire_job job = { q.cancel, 250 };
    cc_thread t;
    CHECK_INT(cc_thread_start(&t, fire_later, &job), 0);
    t0 = cc_now_ms();
    CHECK_INT(cc_api_call(a, &q, &r), -1);
    uint64_t ms = cc_now_ms() - t0;
    CHECK_INT(r.fail, CC_FAIL_CANCELLED);
    CHECK_INT(r.net_err, CC_ERR_ABORTED);
    CHECK_STR(r.message, "已取消");
    CHECK(ms >= 200 && ms < 3000);
    cc_api_result_free(&r);
    cc_thread_join(&t);
    cc_net_cancel_free(q.cancel);
    q.cancel = NULL;
    testsrv_stop(s, NULL);
    cc_api_destroy(a);

    /* 响应超过上限：invalid_response */
    s = testsrv_start(SRV_HTTP_BIG, &port);
    base_for(base, sizeof base, port);
    a = cc_api_create(n, &cfg);
    q.max_body = 1024;
    CHECK_INT(cc_api_call(a, &q, &r), -1);
    CHECK_INT(r.fail, CC_FAIL_INVALID_RESPONSE);
    CHECK_INT(r.net_err, CC_ERR_TOO_BIG);
    cc_api_result_free(&r);
    q.max_body = 0;
    testsrv_stop(s, NULL);
    cc_api_destroy(a);

    /* 参数无效：不发请求 */
    script(200, "{}");
    s = testsrv_start(SRV_HTTP_SCRIPT, &port);
    base_for(base, sizeof base, port);
    a = cc_api_create(n, &cfg);
    cc_api_req bad[7];
    memset(bad, 0, sizeof bad);
    bad[0].path = "no-slash";
    bad[1].path = NULL;
    bad[2].path = "/x";
    bad[2].method = "get";
    bad[3].path = "/x";
    bad[3].bearer = "tok\r\nX-Evil: 1";
    bad[4].path = "/x";
    bad[4].method = "";
    bad[5].path = "/x";
    bad[5].extra_header = "X-Qr-Subscribe-Secret: ab\r\nX-Evil: 1"; /* 额外头含换行：同 bearer 一律拒 */
    bad[6].path = "/x";
    bad[6].extra_header = "X-Qr-Subscribe-Secret: ab\tcd"; /* 制表符：网络层放行、api 层的 header_safe 拒（与 bearer 一致） */
    for (int i = 0; i < 7; i++) {
        CHECK_INT(cc_api_call(a, &bad[i], &r), -1);
        CHECK_INT(r.fail, CC_FAIL_UNKNOWN);
        CHECK_INT(r.net_err, CC_ERR_INVALID);
        cc_api_result_free(&r);
    }
    CHECK_INT(cc_api_call(NULL, &q, &r), -1);
    CHECK_INT(cc_api_call(a, NULL, &r), -1);
    CHECK_INT(cc_api_call(a, &q, NULL), -1);
    cc_api_result_free(&r);
    testsrv_stats st;
    testsrv_stop(s, &st);
    CHECK_INT(st.requests, 0);
    cc_api_destroy(a);
    CHECK(cc_api_create(NULL, &cfg) == NULL);
    cc_api_config nobase = { "", "es", "macos", "1", "2" };
    CHECK(cc_api_create(n, &nobase) == NULL);
    cc_api_destroy(NULL);
    cc_api_set_language(NULL, "es");
    cc_net_destroy(n);
}

void test_api_path_template(void) {
    static const char *cases[][2] = {
        { "/rooms/550e8400-e29b-41d4-a716-446655440000/messages", "/rooms/:id/messages" },
        { "/rooms/12345/messages?before=99#x", "/rooms/:id/messages" },
        { "/u/abc", "/u/:token" },
        { "/u/", "/u/" },
        { "/objects/AbC123def456GHI789jkl0/x", "/objects/:id/x" },
        { "/objects/abcdefghijklmnopqrstuvwxyz/x", "/objects/abcdefghijklmnopqrstuvwxyz/x" }, /* 只有字母 */
        { "/objects/a1b2c3d4e5f6g7h8i9/x", "/objects/a1b2c3d4e5f6g7h8i9/x" },               /* 不足 20 */
        { "/auth/login", "/auth/login" },
        { "//a//1/", "//a//:id/" },
        { "", "" },
        { "/550e8400-e29b-41d4-a716-44665544000g", "/:id" }, /* 不是 UUID，但按长随机串（≥20 位、含字母和数字）算 */
        { "/aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee", "/:id" },  /* 只有字母，但是 UUID 形态 */
        { "/1234-5678-9012-3456-7890", "/1234-5678-9012-3456-7890" }, /* 没有字母的长串不算 */
        { "/aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeeg", "/aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeeg" },
    };
    char out[256];
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        cc_api_path_template(cases[i][0], out, sizeof out);
        CHECK_STR(out, cases[i][1]);
    }
    char small[8];
    cc_api_path_template("/rooms/12345", small, sizeof small);
    CHECK_STR(small, "/rooms/");
    char nine[9];
    cc_api_path_template("/rooms/你好/x", nine, sizeof nine); /* 放得下 8 字节：不留半个“你” */
    CHECK_STR(nine, "/rooms/");
    char ten[9];
    cc_api_path_template("/a/你好", ten, sizeof ten); /* 放得下 8 字节：“/a/你” 6 字节，“好”只剩 2 字节放不下 */
    CHECK_STR(ten, "/a/你");
    cc_api_path_template(NULL, out, sizeof out);
    CHECK_STR(out, "");
}

/* 失败写一行日志（取消不写）；日志里只有路径模板，没有查询参数与令牌 */
static char g_logdir[1024];

static int find_log(void *user, const char *name, uint64_t size, bool is_dir) {
    (void)size;
    if (!is_dir && strncmp(name, "chatly-", 7) == 0) snprintf((char *)user, 128, "%s", name);
    return 0;
}

void test_api_failure_log(void) {
    cc_log_close();
    snprintf(g_logdir, sizeof g_logdir, "%s" SEP ".." SEP "api-log-test", t_fixtures_dir);
    cc_path_remove_tree(g_logdir);
    CHECK_INT(cc_path_mkdirs(g_logdir), 0);
    CHECK_INT(cc_log_open(g_logdir), 0);

    cc_api_config cfg = { NULL, "es", "macos", "1", "2" };
    cc_api_kv qv[] = { { "token", "SECRETQ" } };
    cc_api_req q = { 0 };
    q.path = "/rooms/550e8400-e29b-41d4-a716-446655440000/messages";
    q.query = qv;
    q.nquery = 1;
    q.bearer = "SECRETBEARER";
    cc_api_result r;
    script(500, "{\"code\":50001,\"message\":\"boom\"}");
    call_once(&cfg, &q, &r, NULL);
    cc_api_result_free(&r);
    cc_net *n = api_net();
    int port = 0;
    testsrv *s = testsrv_start(SRV_SILENT, &port);
    char base[96];
    base_for(base, sizeof base, port);
    cfg.base_url = base;
    cc_api *a = cc_api_create(n, &cfg);
    cc_api_req c = { 0 };
    c.path = "/cancelled/path";
    c.cancel = cc_net_cancel_new();
    cc_net_cancel_fire(c.cancel);
    CHECK_INT(cc_api_call(a, &c, &r), -1);
    CHECK_INT(r.fail, CC_FAIL_CANCELLED);
    cc_api_result_free(&r);
    cc_net_cancel_free(c.cancel);
    testsrv_stop(s, NULL);
    cc_api_destroy(a);
    cc_net_destroy(n);
    cc_log_close();

    char name[128] = "";
    cc_dir_list(g_logdir, find_log, name);
    CHECK(name[0] != 0);
    char path[1300];
    snprintf(path, sizeof path, "%s" SEP "%s", g_logdir, name);
    char *data = NULL;
    size_t len = 0;
    CHECK_INT(cc_file_read_all(path, 0, &data, &len), 0);
    if (data) {
        CHECK(strstr(data, "fail GET /rooms/:id/messages status=500 kind=server biz=50001 elapsed_ms=") != NULL);
        CHECK(strstr(data, "SECRET") == NULL);
        CHECK(strstr(data, "cancelled/path") == NULL);
        if (!strstr(data, "kind=server")) fprintf(stderr, "    日志：%s\n", data);
        free(data);
    }
}

/* ---- 经核心：诊断命令、按请求 ID 取消、UA、语言随偏好切换 ---- */

typedef struct {
    cc_mutex mu;
    cc_cond cv;
    int wakes;
} api_waker;

static void api_wake(void *p) {
    api_waker *w = (api_waker *)p;
    cc_mutex_lock(&w->mu);
    w->wakes++;
    cc_cond_broadcast(&w->cv);
    cc_mutex_unlock(&w->mu);
}

/* 收集事件直到拿到 req 的结果或超时；返回 kind（0 = 超时），payload 与 code 写出 */
static uint32_t wait_req(cc_core *c, api_waker *w, cc_req req, int ms, char *payload, size_t cap, int32_t *code) {
    uint64_t deadline = cc_now_ms() + (uint64_t)ms;
    for (;;) {
        const cc_event *ev = NULL;
        size_t n = cc_events_poll(c, &ev);
        for (size_t i = 0; i < n; i++) {
            if (ev[i].req != req) continue;
            if (payload) snprintf(payload, cap, "%s", ev[i].payload_json);
            if (code) *code = ev[i].code;
            return ev[i].kind;
        }
        if (cc_now_ms() >= deadline) return 0;
        cc_mutex_lock(&w->mu);
        int before = w->wakes;
        while (w->wakes == before && cc_now_ms() < deadline) cc_cond_timedwait(&w->cv, &w->mu, 50);
        cc_mutex_unlock(&w->mu);
    }
}

static cc_core *api_core(api_waker *w, const char *base, const char *platform) {
    cc_mutex_init(&w->mu);
    cc_cond_init(&w->cv);
    w->wakes = 0;
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.platform = platform;
    cfg.app_version = "4.2.0";
    cfg.build_number = 131;
    cfg.ui_language = "es";
    cfg.wake = api_wake;
    cfg.wake_user = w;
    return cc_core_create(&cfg);
}

void test_core_api_cancel(void) {
    api_waker w;
    int port = 0;
    char base[96], payload[512], v[256];
    int32_t code = 0;

    /* 成功：payload 是信封里的 data；请求头与 UA */
    script(200, "{\"data\":{\"ok\":true}}");
    testsrv *s = testsrv_start(SRV_HTTP_SCRIPT, &port);
    base_for(base, sizeof base, port);
    cc_core *c = api_core(&w, base, "macos");
    CHECK(c != NULL);
    if (!c) return;
    cc_req r = cc_diag_api_get(c, "/ping", "tk");
    CHECK(r != 0);
    CHECK_INT(wait_req(c, &w, r, 5000, payload, sizeof payload, &code), CC_EV_DONE);
    CHECK_INT(code, 200);
    CHECK(strstr(payload, "\"payload\":{\"ok\":true}") != NULL);
    testsrv_stats st;
    testsrv_stop(s, &st);
    CHECK_STR(hdr(st.last_head, "User-Agent", v, sizeof v), "Chatly-macOS/4.2.0");
    CHECK_STR(hdr(st.last_head, "X-Client-Build", v, sizeof v), "131");
    CHECK_STR(hdr(st.last_head, "X-App-Lang", v, sizeof v), "es");
    CHECK_STR(hdr(st.last_head, "Authorization", v, sizeof v), "Bearer tk");

    /* 改界面语言：之后的请求 X-App-Lang 跟着变 */
    cc_app_prefs ap;
    script(404, "{\"code\":40411,\"message\":\"不存在\"}");
    s = testsrv_start(SRV_HTTP_SCRIPT, &port);
    cc_core_destroy(c);
    cc_cond_destroy(&w.cv);
    cc_mutex_destroy(&w.mu);
    base_for(base, sizeof base, port);
    c = api_core(&w, base, "windows");
    cc_prefs_get(c, &ap);
    snprintf(ap.language, sizeof ap.language, "zh-Hans");
    CHECK_INT(cc_prefs_set(c, &ap), 0);
    r = cc_diag_api_get(c, "/missing", NULL);
    CHECK_INT(wait_req(c, &w, r, 5000, payload, sizeof payload, &code), CC_EV_FAILED);
    CHECK_INT(code, 40411);
    CHECK_STR(payload, "{\"fail\":6,\"kind\":\"not_found\",\"status\":404,\"code\":40411,\"server_message\":\"不存在\"}");
    testsrv_stop(s, &st);
    CHECK_STR(hdr(st.last_head, "X-App-Lang", v, sizeof v), "zh");
    CHECK_STR(hdr(st.last_head, "User-Agent", v, sizeof v), "Chatly-Windows/4.2.0");
    CHECK(cc_diag_api_get(c, "rel", NULL) == 0); /* 不以 / 开头：提交失败 */

    /* 取消：一个正在执行（对方不回应），一个还在排队 */
    s = testsrv_start(SRV_SILENT, &port);
    cc_core_destroy(c);
    cc_cond_destroy(&w.cv);
    cc_mutex_destroy(&w.mu);
    base_for(base, sizeof base, port);
    c = api_core(&w, base, "macos");
    cc_req running = cc_diag_api_get(c, "/hang", NULL);
    cc_req queued = cc_diag_api_get(c, "/later", NULL);
    for (int i = 0; i < 300 && testsrv_requests(s) < 1; i++) cc_sleep_ms(10); /* 第一个确实已经发出 */
    CHECK(testsrv_requests(s) >= 1);
    uint64_t t0 = cc_now_ms();
    CHECK(cc_cancel(c, queued));
    CHECK_INT(wait_req(c, &w, queued, 1000, payload, sizeof payload, &code), CC_EV_FAILED);
    CHECK_INT(code, CC_ERR_ABORTED);
    CHECK_STR(payload, "{\"fail\":3,\"kind\":\"cancelled\",\"status\":0,\"code\":null,\"server_message\":null}");
    CHECK(cc_now_ms() - t0 < 500); /* 排队的直接移出，不等前一个 */
    CHECK(cc_cancel(c, running));
    CHECK_INT(wait_req(c, &w, running, 3000, payload, sizeof payload, &code), CC_EV_FAILED);
    CHECK_INT(code, CC_ERR_ABORTED);
    CHECK(strstr(payload, "\"kind\":\"cancelled\"") != NULL);
    CHECK(cc_now_ms() - t0 < 3000);
    CHECK(!cc_cancel(c, running)); /* 已结束 */
    /* 取消队尾之后再提交：新命令要接在队列里（尾指针跟着更新） */
    cc_req hang2 = cc_diag_api_get(c, "/hang2", NULL);
    cc_req qa = cc_diag_api_get(c, "/qa", NULL);
    cc_req qb = cc_diag_api_get(c, "/qb", NULL);
    CHECK(cc_cancel(c, qb));
    cc_req qc = cc_diag_api_get(c, "/qc", NULL);
    CHECK(cc_cancel(c, qa));
    CHECK(cc_cancel(c, qc));
    CHECK(cc_cancel(c, hang2));
    CHECK_INT(wait_req(c, &w, qb, 1000, NULL, 0, NULL), CC_EV_FAILED);
    CHECK(!cc_cancel(c, 999999));
    CHECK(!cc_cancel(c, 0));
    CHECK(!cc_cancel(NULL, running));
    /* 取消之后核心照常可用：再发一个（对方仍不回应），核心退出时放弃 */
    cc_req after = cc_diag_api_get(c, "/again", NULL);
    CHECK(after != 0);
    CHECK(cc_cancel(c, after));
    CHECK_INT(wait_req(c, &w, after, 3000, NULL, 0, NULL), CC_EV_FAILED);
    /* WS 诊断不支持中途取消：正在执行时返回 false，核心退出时放弃 */
    int wport = 0;
    testsrv *ws_srv = testsrv_start(SRV_SILENT, &wport);
    char wsurl[96];
    snprintf(wsurl, sizeof wsurl, "ws://127.0.0.1:%d/ws", wport);
    cc_req ws = cc_diag_ws_echo(c, wsurl, "hi");
    for (int i = 0; i < 300 && testsrv_requests(ws_srv) < 1; i++) cc_sleep_ms(10);
    CHECK(testsrv_requests(ws_srv) >= 1);
    CHECK(!cc_cancel(c, ws));
    cc_core_destroy(c);
    cc_cond_destroy(&w.cv);
    cc_mutex_destroy(&w.mu);
    testsrv_stop(s, NULL);
    testsrv_stop(ws_srv, NULL);

    /* 事件 code：业务码为 0 时不当事件 code（取 HTTP 状态），payload 里仍有 0 */
    script(500, "{\"code\":0}");
    s = testsrv_start(SRV_HTTP_SCRIPT, &port);
    base_for(base, sizeof base, port);
    c = api_core(&w, base, "macos");
    r = cc_diag_api_get(c, "/zero", NULL);
    CHECK_INT(wait_req(c, &w, r, 5000, payload, sizeof payload, &code), CC_EV_FAILED);
    CHECK_INT(code, 500);
    CHECK_STR(payload, "{\"fail\":7,\"kind\":\"server\",\"status\":500,\"code\":0,\"server_message\":null}");
    cc_core_destroy(c);
    cc_cond_destroy(&w.cv);
    cc_mutex_destroy(&w.mu);
    testsrv_stop(s, NULL);

    /* 没有 api_base_url：诊断命令失败而不是崩溃 */
    c = api_core(&w, NULL, "macos");
    r = cc_diag_api_get(c, "/x", NULL);
    CHECK_INT(wait_req(c, &w, r, 3000, payload, sizeof payload, &code), CC_EV_FAILED);
    CHECK_INT(code, CC_ERR_INVALID);
    cc_core_destroy(c);
    cc_cond_destroy(&w.cv);
    cc_mutex_destroy(&w.mu);
}

/* ---------------------------------------------------------------- 代理（022 T071）
 * 目标主机用不可解析的 chatly-proxy.invalid：直连必然失败，经代理时由 SRV_PROXY 转到 127.0.0.1 上的同一端口。 */

static int proxied_get(cc_net *n, int port, long *status) {
    char url[128];
    snprintf(url, sizeof url, "http://chatly-proxy.invalid:%d/via?x=1", port);
    cc_net_req q = { "GET", url, NULL, NULL, 0, 4000, 0, NULL };
    cc_net_resp r;
    int rc = cc_net_http(n, &q, &r);
    *status = r.status;
    cc_net_resp_free(&r);
    return rc;
}

void test_net_proxy_modes(void) {
    int tport = 0, pport = 0, wport = 0;
    char err[256];
    long st = 0;
    testsrv *target = testsrv_start(SRV_HTTP_OK, &tport);
    testsrv *proxy = testsrv_start(SRV_PROXY, &pport);
    CHECK(target && proxy);

    /* 手动：经代理拿到目标的响应；代理看到的是绝对形式的请求行 */
    cc_net_config mc = { CC_PROXY_MANUAL, "127.0.0.1", pport, "chatly-proxy-tests" };
    cc_net *n = cc_net_create(&mc, err, sizeof err);
    CHECK(n != NULL);
    CHECK_INT(proxied_get(n, tport, &st), 0);
    CHECK_INT((int)st, 200);
    CHECK_INT(testsrv_requests(proxy), 1);
    CHECK_INT(testsrv_requests(target), 1);
    testsrv_stats pst;
    testsrv_stop(proxy, &pst); /* 代理看到的是绝对形式的请求行 */
    CHECK(strncmp(pst.last_head, "GET http://chatly-proxy.invalid:", 32) == 0);
    proxy = testsrv_start(SRV_PROXY, &pport); /* 新端口：后面切回手动时用它 */
    CHECK(proxy != NULL);
    if (!proxy) {
        cc_net_destroy(n);
        testsrv_stop(target, NULL);
        return;
    }

    /* 运行中改直连：之后的请求不再经代理（主机名解析不了，失败） */
    CHECK_INT(cc_net_set_proxy(n, CC_PROXY_DIRECT, NULL, 0, err, sizeof err), 0);
    CHECK(proxied_get(n, tport, &st) < 0);
    CHECK_INT(testsrv_requests(proxy), 0);
    /* 手动但地址无效：按直连 */
    CHECK_INT(cc_net_set_proxy(n, CC_PROXY_MANUAL, NULL, 0, err, sizeof err), 0);
    CHECK(proxied_get(n, tport, &st) < 0);
    CHECK_INT(testsrv_requests(proxy), 0);
    /* 再改回手动：又经代理 */
    CHECK_INT(cc_net_set_proxy(n, CC_PROXY_MANUAL, "127.0.0.1", pport, err, sizeof err), 0);
    CHECK_INT(proxied_get(n, tport, &st), 0);
    CHECK_INT((int)st, 200);
    CHECK_INT(testsrv_requests(proxy), 1); /* 重启后的代理只记到这一次 */
    cc_net_destroy(n);

    /* 一开始就是直连：不经代理 */
    cc_net_config dc = { CC_PROXY_DIRECT, "127.0.0.1", pport, "chatly-proxy-tests" };
    n = cc_net_create(&dc, err, sizeof err);
    CHECK(n != NULL);
    CHECK(proxied_get(n, tport, &st) < 0);
    CHECK_INT(testsrv_requests(proxy), 1);

    /* WebSocket 经代理；切换代理后已建立的连接照常收发（不中断），新请求按新设置走；放弃时旧连接也被关掉 */
    testsrv *ws_srv = testsrv_start(SRV_WS_ECHO, &wport);
    CHECK(ws_srv != NULL);
    CHECK_INT(cc_net_set_proxy(n, CC_PROXY_MANUAL, "127.0.0.1", pport, err, sizeof err), 0);
    char url[128];
    snprintf(url, sizeof url, "ws://chatly-proxy.invalid:%d/ws", wport);
    cc_net_ws *ws = NULL;
    int hs = 0;
    CHECK_INT(cc_net_ws_connect(n, url, NULL, 5000, 0, &ws, &hs, err, sizeof err), 0);
    CHECK_INT(testsrv_requests(proxy), 2);
    CHECK(ws != NULL);
    if (ws) {
        cc_net_ws_msg m;
        CHECK_INT(cc_net_ws_recv(ws, 3000, &m), 0);
        CHECK(m.type == CC_NET_WS_TEXT && m.len == 5 && memcmp(m.data, "hello", 5) == 0);
        CHECK_INT(cc_net_set_proxy(n, CC_PROXY_DIRECT, NULL, 0, err, sizeof err), 0);
        /* 新请求直连：域名解析失败、很快返回。若仍走代理，代理此时正忙着转发 WS、不接新连接，请求会超时，
         * 所以要求不是超时且 3 秒内返回 */
        uint64_t t0 = cc_now_ms();
        int rc0 = proxied_get(n, tport, &st);
        CHECK(rc0 < 0 && rc0 != CC_ERR_TIMEOUT);
        CHECK(cc_now_ms() - t0 < 3000);
        CHECK_INT(cc_net_ws_send(ws, false, "still here", 10), 0);
        CHECK_INT(cc_net_ws_recv(ws, 3000, &m), 0);
        CHECK(m.type == CC_NET_WS_TEXT && m.len == 10 && memcmp(m.data, "still here", 10) == 0);
        cc_net_abort_all(n);
        int rc = cc_net_ws_recv(ws, 3000, &m);
        CHECK(rc < 0 && rc != CC_ERR_TIMEOUT);
        cc_net_ws_free(ws);
    }
    CHECK_INT(cc_net_set_proxy(n, CC_PROXY_DIRECT, NULL, 0, err, sizeof err), CC_ERR_ABORTED);
    cc_net_destroy(n);
    testsrv_stop(ws_srv, NULL);
    /* WS 也经代理：CONNECT 隧道，或绝对形式的升级请求（macOS 对 ws:// 发 GET ws://…，wss:// 用 CONNECT） */
    testsrv_stop(proxy, &pst);
    CHECK(strncmp(pst.last_head, "CONNECT chatly-proxy.invalid:", 29) == 0 ||
          strncmp(pst.last_head, "GET ws://chatly-proxy.invalid:", 30) == 0 ||
          strncmp(pst.last_head, "GET http://chatly-proxy.invalid:", 32) == 0);
    testsrv_stop(target, NULL);
    CHECK_INT(cc_net_set_proxy(NULL, CC_PROXY_DIRECT, NULL, 0, err, sizeof err), CC_ERR_INVALID);
}

void test_core_proxy_switch(void) {
    int tport = 0, pport = 0;
    char base[128], payload[512];
    int32_t code = 0;
    script(200, "{\"data\":{\"ok\":true}}");
    testsrv *target = testsrv_start(SRV_HTTP_SCRIPT, &tport);
    testsrv *proxy = testsrv_start(SRV_PROXY, &pport);
    CHECK(target && proxy);
    snprintf(base, sizeof base, "http://chatly-proxy.invalid:%d/api/v1/", tport);
    api_waker w;
    cc_core *c = api_core(&w, base, "macos");
    CHECK(c != NULL);
    if (!c) return;
    cc_app_prefs ap;
    cc_prefs_get(c, &ap);
    CHECK_INT(ap.proxy_mode, CC_PROXY_MODE_AUTO);

    /* 改手动：紧接着提交的请求就经代理 */
    ap.proxy_mode = CC_PROXY_MODE_MANUAL;
    snprintf(ap.proxy_host, sizeof ap.proxy_host, "127.0.0.1");
    ap.proxy_port = pport;
    CHECK_INT(cc_prefs_set(c, &ap), 0);
    cc_req r = cc_diag_api_get(c, "/ping", NULL);
    CHECK_INT(wait_req(c, &w, r, 5000, payload, sizeof payload, &code), CC_EV_DONE);
    CHECK_INT(code, 200);
    CHECK_INT(testsrv_requests(proxy), 1);

    /* 改直连：主机名解析不了，归为 offline */
    ap.proxy_mode = CC_PROXY_MODE_DIRECT;
    CHECK_INT(cc_prefs_set(c, &ap), 0);
    r = cc_diag_api_get(c, "/ping", NULL);
    CHECK_INT(wait_req(c, &w, r, 8000, payload, sizeof payload, &code), CC_EV_FAILED);
    CHECK(strstr(payload, "\"kind\":\"offline\"") != NULL);
    CHECK_INT(testsrv_requests(proxy), 1);

    /* 只改语言不影响代理；改回手动又经代理 */
    snprintf(ap.language, sizeof ap.language, "zh");
    CHECK_INT(cc_prefs_set(c, &ap), 0);
    ap.proxy_mode = CC_PROXY_MODE_MANUAL;
    CHECK_INT(cc_prefs_set(c, &ap), 0);
    r = cc_diag_api_get(c, "/ping", NULL);
    CHECK_INT(wait_req(c, &w, r, 5000, payload, sizeof payload, &code), CC_EV_DONE);
    CHECK_INT(testsrv_requests(proxy), 2);
    cc_core_destroy(c);
    cc_cond_destroy(&w.cv);
    cc_mutex_destroy(&w.mu);
    testsrv_stop(proxy, NULL);
    testsrv_stop(target, NULL);
}

/* 自动模式跟随系统代理（022 T071 验收）：只在设置了 CHATLY_TEST_SYSTEM_PROXY_PORT 时运行。
 * 调用方先把当前用户的系统代理指向 127.0.0.1:<该端口>（Windows：Internet 选项；macOS：网络设置），跑完再恢复。
 * 期望：自动模式经系统代理（本进程在该端口起的 SRV_PROXY）拿到响应，直连模式不经代理。 */
void test_net_proxy_system(void) {
    const char *env = getenv("CHATLY_TEST_SYSTEM_PROXY_PORT");
    if (!env || !*env) {
        printf("    跳过：未设置 CHATLY_TEST_SYSTEM_PROXY_PORT\n");
        return;
    }
    int want = atoi(env), pport = 0, tport = 0, wport = 0;
    char err[256], url[128];
    long st = 0;
    testsrv *proxy = testsrv_start_at(SRV_PROXY, want, &pport);
    testsrv *target = testsrv_start(SRV_HTTP_OK, &tport);
    testsrv *ws_srv = testsrv_start(SRV_WS_ECHO, &wport);
    CHECK(proxy && target && ws_srv);
    if (!proxy || !target || !ws_srv) {
        testsrv_stop(proxy, NULL);
        testsrv_stop(target, NULL);
        testsrv_stop(ws_srv, NULL);
        return;
    }
    CHECK_INT(pport, want);
    cc_net_config ac = { CC_PROXY_AUTO, NULL, 0, "chatly-proxy-tests" };
    cc_net *n = cc_net_create(&ac, err, sizeof err);
    CHECK(n != NULL);
    CHECK_INT(proxied_get(n, tport, &st), 0);
    CHECK_INT((int)st, 200);
    CHECK_INT(testsrv_requests(proxy), 1);
    snprintf(url, sizeof url, "ws://chatly-proxy.invalid:%d/ws", wport);
    cc_net_ws *ws = NULL;
    int hs = 0;
    CHECK_INT(cc_net_ws_connect(n, url, NULL, 5000, 0, &ws, &hs, err, sizeof err), 0);
    if (ws) {
        cc_net_ws_msg m;
        CHECK_INT(cc_net_ws_recv(ws, 3000, &m), 0);
        CHECK(m.type == CC_NET_WS_TEXT && m.len == 5 && memcmp(m.data, "hello", 5) == 0);
        cc_net_ws_close(ws, 1000, 1000, NULL);
        cc_net_ws_free(ws);
    }
    CHECK_INT(testsrv_requests(proxy), 2);
    CHECK_INT(cc_net_set_proxy(n, CC_PROXY_DIRECT, NULL, 0, err, sizeof err), 0);
    CHECK(proxied_get(n, tport, &st) < 0);
    CHECK_INT(testsrv_requests(proxy), 2);
    cc_net_destroy(n);
    testsrv_stop(ws_srv, NULL);
    testsrv_stop(target, NULL);
    testsrv_stop(proxy, NULL);
}
