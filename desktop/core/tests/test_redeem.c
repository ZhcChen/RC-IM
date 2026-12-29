/* 兑换码与我的订阅（023 T006）。
 * 纯函数：规范化与分组显示、失败分类（全部合同错误码与接口缺失 / 网络 / 5xx）、Retry-After、starts_at 位置、plans 解析。
 * 模块直测（假 host）：提交后会话已变不发请求、请求期间会话变化丢弃结果且不重拉、401 令牌被拒只重发一次、2xx 看不懂也重拉。
 * 整核心（环回假服务端 SRV_HTTP_FN）：成功（顺延、长期）后重拉权益并更新我的订阅、每个错误码与 Retry-After / starts_at、
 * 无业务码 404 / 405、5xx、超时、取消（排队中与进行中）、本地格式不合法不发请求、刷新被拒导致会话结束时结果丢弃。 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/api.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/policy.h"
#include "../src/redeem.h"
#include "../src/thread.h"
#include "test.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

/* ---------------------------------------------------------------- 纯函数 */

void test_redeem_normalize(void) {
    char out[64];
    CHECK_INT(cc_redeem_normalize("abcd-efgh jkmn\tpqrs", out, sizeof out), 16);
    CHECK_STR(out, "ABCDEFGHJKMNPQRS");
    CHECK_INT(cc_redeem_normalize("  ABCD-EFGH-JKMN-PQRS  \n", out, sizeof out), 16);
    CHECK_STR(out, "ABCDEFGHJKMNPQRS");
    /* 全角字母数字、全角连字符、全角空格、不换行空格、U+2014 破折号 */
    CHECK_INT(cc_redeem_normalize("\xEF\xBC\xA1\xEF\xBD\x82\xEF\xBC\xA3\xEF\xBC\xA4\xEF\xBC\x8D\xEF\xBC\x91\xE3\x80\x80"
                                  "2\xC2\xA0" "3\xE2\x80\x94" "4",
                                  out, sizeof out),
              8);
    CHECK_STR(out, "ABCD1234");
    CHECK_INT(cc_redeem_normalize("vip2026", out, sizeof out), 7); /* 自定义码 */
    CHECK_STR(out, "VIP2026");
    CHECK_INT(cc_redeem_normalize("abcd", out, sizeof out), 4); /* 下限 */
    /* 不合法：空、只有分隔符、太短、太长、非字母数字、非法 UTF-8、NULL、cap 不够 */
    CHECK_INT(cc_redeem_normalize("", out, sizeof out), CC_ERR_INVALID);
    CHECK_STR(out, "");
    CHECK_INT(cc_redeem_normalize(" - - ", out, sizeof out), CC_ERR_INVALID);
    CHECK_INT(cc_redeem_normalize("ab-c", out, sizeof out), CC_ERR_INVALID);
    CHECK_STR(out, "ABC"); /* 仍回显规范化前缀 */
    CHECK_INT(cc_redeem_normalize("ABCDEFGHJKMNPQRSTUVWXYZ234567892", out, sizeof out), 32);
    CHECK_INT(cc_redeem_normalize("ABCDEFGHJKMNPQRSTUVWXYZ2345678923", out, sizeof out), CC_ERR_INVALID);
    /* 与服务端一致可去掉的分隔：下划线（含全角）、长音符、零宽连接符 */
    CHECK_INT(cc_redeem_normalize("ABCD_EF\xEF\xBC\xBFGH", out, sizeof out), 8);
    CHECK_STR(out, "ABCDEFGH");
    CHECK_INT(cc_redeem_normalize("AB\xE3\x83\xBC" "CD\xE2\x80\x8D" "EF\xE2\x81\xA0" "GH\xEF\xBD\xB0", out, sizeof out), 8);
    CHECK_STR(out, "ABCDEFGH");
    CHECK_INT(cc_redeem_normalize("ABCD\"EFGH", out, sizeof out), CC_ERR_INVALID);
    CHECK_INT(cc_redeem_normalize("兑换码ABCD", out, sizeof out), CC_ERR_INVALID);
    CHECK_INT(cc_redeem_normalize("ABCD\xFF" "EFGH", out, sizeof out), CC_ERR_INVALID);
    CHECK_INT(cc_redeem_normalize(NULL, out, sizeof out), CC_ERR_INVALID);
    char small[8];
    CHECK_INT(cc_redeem_normalize("ABCDEFGHJK", small, sizeof small), CC_ERR_INVALID);
    CHECK_INT((int)strlen(small), 7);
    /* 分组显示 */
    char d[48];
    CHECK_INT((int)cc_redeem_display("abcdefghjkmnpqrs", d, sizeof d), 19);
    CHECK_STR(d, "ABCD-EFGH-JKMN-PQRS");
    cc_redeem_display("ab cd-ef", d, sizeof d);
    CHECK_STR(d, "ABCD-EF");
    cc_redeem_display("abcd", d, sizeof d);
    CHECK_STR(d, "ABCD");
    cc_redeem_display("", d, sizeof d);
    CHECK_STR(d, "");
    char tiny[6];
    cc_redeem_display("abcdefgh", tiny, sizeof tiny);
    CHECK_STR(tiny, "ABCD"); /* 放不下 "-E" 就停 */
}

static cc_api_result fail_res(int fail, long status, bool has_code, int64_t code, int net_err) {
    cc_api_result r;
    memset(&r, 0, sizeof r);
    r.fail = fail;
    r.status = status;
    r.has_code = has_code;
    r.code = code;
    r.net_err = net_err;
    return r;
}

void test_redeem_classify(void) {
    static const struct {
        long status;
        int64_t code;
        int want;
    } k[] = {
        { 404, 40430, CC_REDEEM_NOT_FOUND },        { 409, 40930, CC_REDEEM_NOT_STARTED },
        { 410, 41031, CC_REDEEM_EXPIRED },          { 410, 41032, CC_REDEEM_EXHAUSTED },
        { 410, 41033, CC_REDEEM_VOIDED },           { 409, 40931, CC_REDEEM_ALREADY_REDEEMED },
        { 409, 40932, CC_REDEEM_ALREADY_PERMANENT }, { 409, 40933, CC_REDEEM_PLAN_UNAVAILABLE },
        { 429, 42901, CC_REDEEM_RATE_LIMITED },     { 422, 42201, CC_REDEEM_INVALID_FORMAT },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        int fail = k[i].status == 404 ? CC_FAIL_NOT_FOUND : CC_FAIL_UNKNOWN;
        cc_api_result r = fail_res(fail, k[i].status, true, k[i].code, 0);
        CHECK_INT(cc_rdm_classify(&r), k[i].want);
    }
    cc_api_result r = fail_res(CC_FAIL_UNKNOWN, 429, false, 0, 0);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_RATE_LIMITED);
    r = fail_res(CC_FAIL_UNKNOWN, 422, false, 0, 0);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_INVALID_FORMAT);
    r = fail_res(CC_FAIL_NOT_FOUND, 404, false, 0, 0);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_UNAVAILABLE);
    r = fail_res(CC_FAIL_UNKNOWN, 405, false, 0, 0);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_UNAVAILABLE);
    r = fail_res(CC_FAIL_NOT_FOUND, 404, true, 40401, 0); /* 别的业务码的 404 不是“接口不存在” */
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_UNKNOWN);
    r = fail_res(CC_FAIL_UNKNOWN, 409, true, 40999, 0);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_UNKNOWN);
    r = fail_res(CC_FAIL_SERVER, 500, false, 0, 0);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_SERVER);
    r = fail_res(CC_FAIL_SERVER, 503, true, 50001, 0);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_SERVER);
    r = fail_res(CC_FAIL_TIMEOUT, 0, false, 0, CC_ERR_TIMEOUT);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_TIMEOUT);
    r = fail_res(CC_FAIL_OFFLINE, 0, false, 0, CC_ERR_NETWORK);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_NETWORK);
    r = fail_res(CC_FAIL_UNKNOWN, 0, false, 0, CC_ERR_TLS);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_NETWORK);
    r = fail_res(CC_FAIL_UNKNOWN, 0, false, 0, CC_ERR_NOMEM);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_UNKNOWN);
    r = fail_res(CC_FAIL_CANCELLED, 0, false, 0, CC_ERR_ABORTED);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_CANCELLED);
    r = fail_res(CC_FAIL_UPGRADE_REQUIRED, 426, false, 0, 0);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_UPGRADE_REQUIRED);
    r = fail_res(CC_FAIL_UNAUTHORIZED, 401, false, 0, 0);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_UNAUTHORIZED);
    r = fail_res(CC_FAIL_FORBIDDEN, 403, false, 0, 0);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_UNKNOWN);
    r = fail_res(CC_FAIL_DECODING, 200, false, 0, 0);
    CHECK_INT(cc_rdm_classify(&r), CC_REDEEM_DECODING);
    CHECK_STR(cc_rdm_reason_name(CC_REDEEM_RATE_LIMITED), "rate_limited");
    CHECK_STR(cc_rdm_reason_name(CC_REDEEM_UNKNOWN), "unknown");
    CHECK_STR(cc_rdm_reason_name(99), "unknown");
    CHECK_STR(cc_rdm_reason_name(-1), "unknown");
}

void test_redeem_retry_after_starts_at(void) {
    int64_t v = -1;
    CHECK(cc_api_retry_after("120", &v) && v == 120);
    CHECK(cc_api_retry_after("0", &v) && v == 0);
    CHECK(!cc_api_retry_after("", &v));
    CHECK(!cc_api_retry_after(NULL, &v));
    CHECK(!cc_api_retry_after("-1", &v));
    CHECK(!cc_api_retry_after("1.5", &v));
    CHECK(!cc_api_retry_after("Wed, 21 Oct 2026 07:28:00 GMT", &v));
    CHECK(!cc_api_retry_after("99999999999999999999", &v));

    static const char *const ok[] = {
        "{\"code\":40930,\"message\":\"m\",\"starts_at\":\"2027-01-01T00:00:00Z\"}",
        "{\"code\":40930,\"message\":\"m\",\"details\":{\"starts_at\":\"2027-01-01T00:00:00Z\"}}",
        "{\"code\":40930,\"message\":\"m\",\"data\":{\"starts_at\":\"2027-01-01T00:00:00Z\"}}",
        "{\"code\":40930,\"message\":\"m\",\"details\":\"2027-01-01T00:00:00Z\"}",
    };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        cj_doc *d = cj_read(ok[i], strlen(ok[i]), NULL);
        int64_t ms = 0;
        const char *s = cc_rdm_starts_at(d, &ms);
        CHECK_STR(s, "2027-01-01T00:00:00Z");
        CHECK(ms == 1798761600000LL);
        cj_doc_free(d);
    }
    static const char *const none[] = { "{\"code\":40930}", "{\"starts_at\":\"tomorrow\"}", "{\"details\":\"未到开始时间\"}", "[1]" };
    for (size_t i = 0; i < sizeof none / sizeof none[0]; i++) {
        cj_doc *d = cj_read(none[i], strlen(none[i]), NULL);
        int64_t ms = 0;
        CHECK(cc_rdm_starts_at(d, &ms) == NULL);
        cj_doc_free(d);
    }
}

/* plans 解析与“我的订阅”：长期、到期、已到期（本机判定不列）、坏项跳过、名字按 UTF-8 截断、列表比较 */
void test_redeem_plans_parse(void) {
    char name[400];
    memset(name, 0, sizeof name);
    for (int i = 0; i < 100; i++) memcpy(name + i * 3, "套", 3); /* 300 字节，超过 255 */
    char body[4096];
    snprintf(body, sizeof body,
             "{\"version\":\"v\",\"entitlements\":{},\"next_change_at\":\"2026-12-20T00:00:00Z\","
             "\"server_time\":\"2026-12-07T00:00:00Z\",\"plans\":["
             "{\"code\":\"zh_customer\",\"name\":\"中文客户套餐\",\"starts_at\":\"2026-11-01T00:00:00Z\",\"expires_at\":null},"
             "{\"code\":\"trial\",\"name\":\"试用\",\"starts_at\":\"2026-12-01T00:00:00Z\",\"expires_at\":\"2026-12-20T00:00:00Z\"},"
             "{\"code\":\"old\",\"name\":\"已过期\",\"expires_at\":\"2026-12-06T00:00:00Z\"},"
             "{\"code\":\"long\",\"name\":\"%s\",\"starts_at\":\"bad\"},"
             "{\"name\":\"缺 code\"},{\"code\":\"\"},{\"code\":5},{\"code\":\"badexp\",\"expires_at\":\"never\"},7]}",
             name);
    cj_doc *d = cj_read(body, strlen(body), NULL);
    cc_ent e;
    CHECK_INT(cc_policy_ent_parse(cj_doc_get_root(d), 1000, 0, &e), 0);
    cj_doc_free(d);
    CHECK_INT(e.plans, 9);
    CHECK_INT(e.plan_total, 4);
    CHECK_INT(e.nplan, 4);
    cc_subscriptions s;
    cc_policy_subscriptions(&e, 1000, &s);
    CHECK(s.known);
    CHECK_INT(s.total, 4);
    CHECK_INT(s.count, 3); /* old 已到期（服务端时间基准）不列出 */
    CHECK_STR(s.items[0].code, "zh_customer");
    CHECK_STR(s.items[0].name, "中文客户套餐");
    CHECK(s.items[0].permanent && s.items[0].expires_at_ms == 0);
    CHECK(s.items[0].starts_at_ms == 1793491200000LL);
    CHECK_STR(s.items[1].code, "trial");
    CHECK(!s.items[1].permanent && s.items[1].expires_at_ms == 1797724800000LL);
    CHECK_STR(s.items[2].code, "long");
    CHECK_INT((int)strlen(s.items[2].name), 255); /* 85 个整字（255 字节），不截半个字 */
    CHECK(s.items[2].starts_at_ms == 0);
    /* 到了 trial 的到期（13 天后）：本机判定到期；整份权益也到期 → known false、为空 */
    cc_policy_subscriptions(&e, 1000 + 13ull * 86400000ull, &s);
    CHECK(!s.known);
    CHECK_INT(s.count, 0);
    /* 列表比较：改名、改到期都算变化；完全相同不算 */
    cc_ent e2 = e;
    CHECK(cc_policy_plans_same(&e, &e2) && cc_policy_ent_same(&e, &e2));
    snprintf(e2.plan_list[1].s.name, sizeof e2.plan_list[1].s.name, "试用 2");
    CHECK(!cc_policy_plans_same(&e, &e2) && !cc_policy_ent_same(&e, &e2));
    e2 = e;
    e2.plan_list[1].s.expires_at_ms += 86400000;
    CHECK(!cc_policy_plans_same(&e, &e2));
    cc_ent none;
    cc_policy_ent_none(&none);
    CHECK(!cc_policy_plans_same(&e, &none));
    cc_policy_subscriptions(&none, 1000, &s);
    CHECK(!s.known && s.count == 0);
    /* 超过上限：items 截断，total 照实 */
    char big[8192];
    size_t w = (size_t)snprintf(big, sizeof big, "{\"entitlements\":{},\"plans\":[");
    for (int i = 0; i < CC_SUBSCRIPTIONS_MAX + 3; i++)
        w += (size_t)snprintf(big + w, sizeof big - w, "%s{\"code\":\"p%d\",\"name\":\"n\",\"expires_at\":null}", i ? "," : "", i);
    snprintf(big + w, sizeof big - w, "]}");
    d = cj_read(big, strlen(big), NULL);
    CHECK_INT(cc_policy_ent_parse(cj_doc_get_root(d), 1000, 0, &e), 0);
    cj_doc_free(d);
    cc_policy_subscriptions(&e, 1000, &s);
    CHECK_INT(s.count, CC_SUBSCRIPTIONS_MAX);
    CHECK_INT(s.total, CC_SUBSCRIPTIONS_MAX + 3);
}

/* ---------------------------------------------------------------- 模块直测（假 host） */

static struct {
    uint64_t sess;          /* 当前会话代次 */
    uint64_t sess_after;    /* 非 0：第一次 call 后会话变成它 */
    int calls;
    int status[4];          /* 每次 call 的结果：0 成功（payload_json），401 令牌被拒，其他按失败 */
    const char *payload_json;
    char last_body[128];
    int refreshes;
    uint64_t refresh_sess;
    int emits;
    uint32_t ev_kind;
    cc_req ev_req;
    int32_t ev_code;
    char ev_payload[1024];
} g_u;

static int u_call(void *ctx, const cc_api_req *q, cc_api_result *r) {
    (void)ctx;
    memset(r, 0, sizeof *r);
    int st = g_u.status[g_u.calls < 4 ? g_u.calls : 3];
    g_u.calls++;
    snprintf(g_u.last_body, sizeof g_u.last_body, "%s %s %s", q->method, q->path, q->json ? q->json : "");
    if (g_u.sess_after) {
        g_u.sess = g_u.sess_after;
        g_u.sess_after = 0;
    }
    if (st == 0) {
        r->status = 200;
        if (g_u.payload_json) {
            r->doc = cj_read(g_u.payload_json, strlen(g_u.payload_json), NULL);
            r->payload = cj_doc_get_root(r->doc);
        }
        return 0;
    }
    r->status = st;
    r->fail = st == 401 ? CC_FAIL_UNAUTHORIZED : st >= 500 ? CC_FAIL_SERVER : CC_FAIL_UNKNOWN;
    if (st == 999) { /* 超时 */
        r->status = 0;
        r->fail = CC_FAIL_TIMEOUT;
        r->net_err = CC_ERR_TIMEOUT;
    }
    return -1;
}

static uint64_t u_session(void *ctx) {
    (void)ctx;
    return g_u.sess;
}

static void u_emit(void *ctx, uint32_t kind, cc_req req, int32_t code, char *message, char *payload) {
    (void)ctx;
    g_u.emits++;
    g_u.ev_kind = kind;
    g_u.ev_req = req;
    g_u.ev_code = code;
    snprintf(g_u.ev_payload, sizeof g_u.ev_payload, "%s", payload ? payload : "");
    free(message);
    free(payload);
}

static void u_refresh(void *ctx, uint64_t sess) {
    (void)ctx;
    g_u.refreshes++;
    g_u.refresh_sess = sess;
}

static void u_reset(uint64_t sess) {
    memset(&g_u, 0, sizeof g_u);
    g_u.sess = sess;
}

void test_redeem_unit_session(void) {
    cc_rdm_host h = { NULL, u_call, u_session, u_emit, u_refresh, NULL };
    const char *ok = "{\"reward_type\":\"subscription_plan\",\"plan\":{\"code\":\"p\",\"name\":\"P\"},\"duration_days\":30,"
                     "\"expires_at\":\"2027-01-06T08:00:00Z\",\"permanent\":false,\"extended\":true}";

    /* 1) 正常：请求体是规范化码，成功后按提交会话重拉 */
    u_reset(7);
    g_u.payload_json = ok;
    cc_rdm_run(&h, 11, "abcd-efgh", 7, NULL);
    CHECK_INT(g_u.calls, 1);
    CHECK_STR(g_u.last_body, "POST /api/redeem-codes/redeem {\"code\":\"ABCDEFGH\"}");
    CHECK_INT(g_u.refreshes, 1);
    CHECK(g_u.refresh_sess == 7);
    CHECK(g_u.ev_kind == CC_EV_REDEEM_RESULT && g_u.ev_req == 11 && g_u.ev_code == CC_REDEEM_OK);
    CHECK(strstr(g_u.ev_payload, "\"ok\":true") && strstr(g_u.ev_payload, "\"extended\":true") &&
          strstr(g_u.ev_payload, "\"duration_days\":30") && strstr(g_u.ev_payload, "\"expires_at_ms\":1799222400000"));

    /* 2) 提交后换了账号：不发请求、不重拉，cancelled */
    u_reset(8);
    cc_rdm_run(&h, 12, "abcd-efgh", 7, NULL);
    CHECK_INT(g_u.calls, 0);
    CHECK_INT(g_u.refreshes, 0);
    CHECK_INT(g_u.ev_code, CC_REDEEM_CANCELLED);
    CHECK(strstr(g_u.ev_payload, "\"reason\":\"cancelled\"") != NULL);

    /* 3) 已退出：unauthorized，不发请求 */
    u_reset(0);
    cc_rdm_run(&h, 13, "abcd-efgh", 7, NULL);
    CHECK_INT(g_u.calls, 0);
    CHECK_INT(g_u.ev_code, CC_REDEEM_UNAUTHORIZED);

    /* 4) 请求期间会话变化（服务端已成功）：结果丢弃，不重拉、不推成功 */
    u_reset(7);
    g_u.payload_json = ok;
    g_u.sess_after = 9;
    cc_rdm_run(&h, 14, "abcd-efgh", 7, NULL);
    CHECK_INT(g_u.calls, 1);
    CHECK_INT(g_u.refreshes, 0);
    CHECK_INT(g_u.emits, 1);
    CHECK_INT(g_u.ev_code, CC_REDEEM_CANCELLED);

    /* 5) 401 令牌被拒（已刷新）：同一会话里只重发一次 */
    u_reset(7);
    g_u.payload_json = ok;
    g_u.status[0] = 401;
    cc_rdm_run(&h, 15, "abcd-efgh", 7, NULL);
    CHECK_INT(g_u.calls, 2);
    CHECK_INT(g_u.ev_code, CC_REDEEM_OK);
    CHECK_INT(g_u.refreshes, 1);
    u_reset(7);
    g_u.status[0] = g_u.status[1] = g_u.status[2] = 401;
    cc_rdm_run(&h, 16, "abcd-efgh", 7, NULL);
    CHECK_INT(g_u.calls, 2);
    CHECK_INT(g_u.ev_code, CC_REDEEM_UNAUTHORIZED);
    CHECK_INT(g_u.refreshes, 0);

    /* 6) 2xx 但看不懂（空正文 / 不是对象）：已生效，照常重拉，报 decoding */
    u_reset(7);
    g_u.payload_json = NULL;
    cc_rdm_run(&h, 17, "abcd-efgh", 7, NULL);
    CHECK_INT(g_u.ev_code, CC_REDEEM_DECODING);
    CHECK_INT(g_u.refreshes, 1);
    u_reset(7);
    g_u.payload_json = "[1,2]";
    cc_rdm_run(&h, 18, "abcd-efgh", 7, NULL);
    CHECK_INT(g_u.ev_code, CC_REDEEM_DECODING);
    CHECK_INT(g_u.refreshes, 1);

    /* 7) 超时（没拿到响应，服务端可能已兑换）：不重试，但重拉一次权益；5xx：不重拉、不重试 */
    u_reset(7);
    g_u.status[0] = 999;
    cc_rdm_run(&h, 19, "abcd-efgh", 7, NULL);
    CHECK_INT(g_u.calls, 1);
    CHECK_INT(g_u.ev_code, CC_REDEEM_TIMEOUT);
    CHECK_INT(g_u.refreshes, 1);
    CHECK(g_u.refresh_sess == 7);
    u_reset(7);
    g_u.status[0] = 502;
    cc_rdm_run(&h, 20, "abcd-efgh", 7, NULL);
    CHECK_INT(g_u.calls, 1);
    CHECK_INT(g_u.ev_code, CC_REDEEM_SERVER);

    /* 8) 本地格式不合法：不看会话、不发请求 */
    u_reset(7);
    cc_rdm_run(&h, 21, "ab", 7, NULL);
    CHECK_INT(g_u.calls, 0);
    CHECK_INT(g_u.ev_code, CC_REDEEM_INVALID_FORMAT);
    CHECK(strstr(g_u.ev_payload, "\"local\":true") != NULL);

    /* 9) 长期码成功：permanent，expires_at null；缺 permanent 时按 expires_at 是否为空判断 */
    u_reset(7);
    g_u.payload_json = "{\"reward_type\":\"subscription_plan\",\"plan\":{\"code\":\"p\",\"name\":\"P\"},\"duration_days\":null,"
                       "\"expires_at\":null,\"extended\":false}";
    cc_rdm_run(&h, 22, "abcdefgh", 7, NULL);
    CHECK_INT(g_u.ev_code, CC_REDEEM_OK);
    CHECK(strstr(g_u.ev_payload, "\"permanent\":true") && strstr(g_u.ev_payload, "\"duration_days\":null") &&
          strstr(g_u.ev_payload, "\"expires_at\":null"));
}

/* ---------------------------------------------------------------- 整核心（假服务端） */

static struct {
    cc_mutex mu;
    bool inited;
    int rd_status;          /* 兑换接口回应 */
    char rd_body[1024];
    char rd_headers[256];
    int rd_delay_ms;
    int rd_posts;
    char rd_last_body[256];
    char rd_last_head[2048];
    int ent_gets;
    char ent_body[2048];
    int refresh_status;     /* /auth/refresh 的回应（0 = 200 换新令牌） */
} g_s;

static void s_set_rd(int status, const char *body, const char *headers, int delay) {
    cc_mutex_lock(&g_s.mu);
    g_s.rd_status = status;
    snprintf(g_s.rd_body, sizeof g_s.rd_body, "%s", body ? body : "");
    snprintf(g_s.rd_headers, sizeof g_s.rd_headers, "%s", headers ? headers : "");
    g_s.rd_delay_ms = delay;
    cc_mutex_unlock(&g_s.mu);
}

static void s_set_ent(const char *body) {
    cc_mutex_lock(&g_s.mu);
    snprintf(g_s.ent_body, sizeof g_s.ent_body, "%s", body);
    cc_mutex_unlock(&g_s.mu);
}

static int s_get(int *field) {
    cc_mutex_lock(&g_s.mu);
    int v = *field;
    cc_mutex_unlock(&g_s.mu);
    return v;
}

static void s_http(void *user, const char *method, const char *path, const char *head, const char *body, testsrv_reply *out) {
    (void)user;
    cc_mutex_lock(&g_s.mu);
    if (strcmp(method, "POST") == 0 && strcmp(path, "/auth/login") == 0) {
        out->status = 200;
        bool bob = strstr(body, "bob") != NULL;
        snprintf(out->body, sizeof out->body,
                 "{\"token\":\"A1\",\"refresh_token\":\"R1\",\"device_id\":\"dev-1\",\"user\":{\"id\":\"%s\",\"username\":\"%s\"}}",
                 bob ? "u2" : "u1", bob ? "bob" : "alice");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/auth/refresh") == 0) {
        out->status = g_s.refresh_status ? g_s.refresh_status : 200;
        if (!g_s.refresh_status)
            snprintf(out->body, sizeof out->body, "{\"token\":\"A2\",\"refresh_token\":\"R2\"}");
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/users/me/entitlements") == 0) {
        g_s.ent_gets++;
        out->status = 200;
        snprintf(out->body, sizeof out->body, "%s", g_s.ent_body);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/redeem-codes/redeem") == 0) {
        g_s.rd_posts++;
        snprintf(g_s.rd_last_body, sizeof g_s.rd_last_body, "%s", body);
        snprintf(g_s.rd_last_head, sizeof g_s.rd_last_head, "%s", head);
        out->status = g_s.rd_status;
        out->delay_ms = g_s.rd_delay_ms;
        snprintf(out->body, sizeof out->body, "%s", g_s.rd_body);
        snprintf(out->headers, sizeof out->headers, "%s", g_s.rd_headers);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/auth/devices") == 0) {
        out->status = 200;
        snprintf(out->body, sizeof out->body, "[]");
    } else {
        out->status = 404;
    }
    cc_mutex_unlock(&g_s.mu);
}

typedef struct {
    uint32_t kind;
    cc_req req;
    int32_t code;
    char payload[1024];
} rrec;

typedef struct {
    rrec ev[512];
    int n;
} rlog;

static void rpump(cc_core *c, rlog *L) {
    const cc_event *e;
    size_t n = cc_events_poll(c, &e);
    for (size_t i = 0; i < n && L->n < 512; i++) {
        rrec *r = &L->ev[L->n++];
        r->kind = e[i].kind;
        r->req = e[i].req;
        r->code = e[i].code;
        snprintf(r->payload, sizeof r->payload, "%s", e[i].payload_json);
    }
}

static int rfind(const rlog *L, uint32_t kind, cc_req req, int from) {
    for (int i = from; i < L->n; i++)
        if (L->ev[i].kind == kind && (!req || L->ev[i].req == req)) return i;
    return -1;
}

static int rcount(const rlog *L, uint32_t kind, cc_req req) {
    int n = 0;
    for (int i = 0; i < L->n; i++)
        if (L->ev[i].kind == kind && (!req || L->ev[i].req == req)) n++;
    return n;
}

#define RWAIT(c, L, expr, ms)                                                  \
    do {                                                                       \
        uint64_t _end = cc_now_ms() + (uint64_t)(ms);                          \
        for (;;) {                                                             \
            rpump(c, L);                                                       \
            if ((expr) || cc_now_ms() >= _end) break;                          \
            cc_sleep_ms(5);                                                    \
        }                                                                      \
    } while (0)

static char g_rdir[1024];
static const char *k_ent_empty = "{\"version\":\"e0\",\"entitlements\":{},\"plans\":[],\"next_change_at\":null,"
                                 "\"server_time\":\"2026-12-07T00:00:00Z\"}";

static cc_core *r_open(int port, testsrv **srv) {
    if (!g_s.inited) cc_mutex_init(&g_s.mu);
    g_s.inited = true;
    cc_mutex_lock(&g_s.mu);
    g_s.rd_posts = g_s.ent_gets = 0;
    g_s.refresh_status = 0;
    cc_mutex_unlock(&g_s.mu);
    s_set_ent(k_ent_empty);
    snprintf(g_rdir, sizeof g_rdir, "%s" SEP ".." SEP "redeem-test", t_fixtures_dir);
    cc_path_remove_tree(g_rdir);
    CHECK_INT(cc_path_mkdirs(g_rdir), 0);
    testsrv_handler = s_http;
    testsrv_handler_user = NULL;
    *srv = testsrv_start(SRV_HTTP_FN, &port);
    if (!*srv) return NULL;
    static char base[64];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", port);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.data_dir = g_rdir;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "zh-Hans";
    return cc_core_create(&cfg);
}

static void r_close(cc_core *c, testsrv *srv) {
    if (c) cc_core_destroy(c);
    if (srv) testsrv_stop(srv, NULL);
    testsrv_handler = NULL;
    cc_rdm_test_timeout(0);
}

static bool r_login(cc_core *c, rlog *L, const char *who) {
    int from = L->n;
    cc_req lr = cc_auth_login(c, who, "pw");
    RWAIT(c, L, rfind(L, CC_EV_DONE, lr, from) >= 0 || rfind(L, CC_EV_FAILED, lr, from) >= 0, 5000);
    /* 登录后的权益拉取 */
    RWAIT(c, L, rfind(L, CC_EV_SUBSCRIPTIONS_CHANGED, 0, from) >= 0, 5000);
    return rfind(L, CC_EV_DONE, lr, from) >= 0;
}

/* 兑换一次并等结果；返回结果事件下标 */
static int r_redeem(cc_core *c, rlog *L, const char *code, cc_req *out_req) {
    cc_req r = cc_redeem_code(c, code);
    if (out_req) *out_req = r;
    CHECK(r != 0);
    RWAIT(c, L, rfind(L, CC_EV_REDEEM_RESULT, r, 0) >= 0, 5000);
    return rfind(L, CC_EV_REDEEM_RESULT, r, 0);
}

void test_redeem_core_success(void) {
    static rlog L;
    memset(&L, 0, sizeof L);
    testsrv *srv = NULL;
    cc_core *c = r_open(0, &srv);
    CHECK(c != NULL);
    if (!c) goto out;
    CHECK(cc_redeem_code(c, "ABCD-EFGH") == 0); /* 未登录 */
    CHECK(cc_redeem_code(NULL, "ABCD") == 0);
    CHECK(r_login(c, &L, "alice"));
    CHECK(cc_redeem_code(c, NULL) == 0);
    cc_subscriptions subs;
    cc_subscriptions_get(c, &subs);
    CHECK(subs.known && subs.count == 0);
    uint64_t gen0 = subs.generation;

    /* 1) 时长码顺延：结果事件、请求体与客户端头；随后重拉权益并更新我的订阅 */
    s_set_rd(200,
             "{\"code\":0,\"data\":{\"reward_type\":\"subscription_plan\",\"plan\":{\"code\":\"zh_customer\",\"name\":\"中文客户套餐\"},"
             "\"duration_days\":30,\"expires_at\":\"2027-01-06T08:00:00Z\",\"permanent\":false,\"extended\":true}}",
             NULL, 0);
    s_set_ent("{\"version\":\"e1\",\"entitlements\":{},\"plans\":[{\"code\":\"zh_customer\",\"name\":\"中文客户套餐\","
              "\"starts_at\":\"2026-12-01T00:00:00Z\",\"expires_at\":\"2027-01-06T08:00:00Z\"}],"
              "\"next_change_at\":\"2027-01-06T08:00:00Z\",\"server_time\":\"2026-12-07T00:00:00Z\"}");
    int gets0 = s_get(&g_s.ent_gets), from = L.n;
    cc_req rq = 0;
    int i = r_redeem(c, &L, " abcd-efgh-jkmn-pqrs ", &rq);
    CHECK(i >= 0);
    if (i >= 0) {
        CHECK_INT(L.ev[i].code, CC_REDEEM_OK);
        const char *p = L.ev[i].payload;
        CHECK(strstr(p, "\"ok\":true") && strstr(p, "\"plan\":{\"code\":\"zh_customer\",\"name\":\"中文客户套餐\"}") &&
              strstr(p, "\"duration_days\":30") && strstr(p, "\"expires_at\":\"2027-01-06T08:00:00Z\"") &&
              strstr(p, "\"permanent\":false") && strstr(p, "\"extended\":true"));
    }
    CHECK(rcount(&L, CC_EV_DONE, rq) == 0 && rcount(&L, CC_EV_FAILED, rq) == 0); /* 只推一条结果事件 */
    cc_mutex_lock(&g_s.mu);
    CHECK_STR(g_s.rd_last_body, "{\"code\":\"ABCDEFGHJKMNPQRS\"}");
    CHECK(strstr(g_s.rd_last_head, "X-Client-Platform: macos") && strstr(g_s.rd_last_head, "X-Client-Version: 4.2.0") &&
          strstr(g_s.rd_last_head, "Authorization: Bearer A1"));
    cc_mutex_unlock(&g_s.mu);
    RWAIT(c, &L, rfind(&L, CC_EV_SUBSCRIPTIONS_CHANGED, 0, from) >= 0, 5000);
    CHECK(s_get(&g_s.ent_gets) == gets0 + 1);
    int si = rfind(&L, CC_EV_SUBSCRIPTIONS_CHANGED, 0, from);
    CHECK(si > i);
    if (si >= 0) CHECK(L.ev[si].code == 1 && strstr(L.ev[si].payload, "\"known\":true,\"count\":1"));
    cc_subscriptions_get(c, &subs);
    CHECK(subs.known && subs.count == 1 && subs.generation > gen0);
    CHECK_STR(subs.items[0].code, "zh_customer");
    CHECK_STR(subs.items[0].name, "中文客户套餐");
    CHECK(!subs.items[0].permanent && subs.items[0].expires_at_ms == 1799222400000LL);

    /* 2) 长期码：permanent，我的订阅显示长期 */
    s_set_rd(200,
             "{\"code\":0,\"data\":{\"reward_type\":\"subscription_plan\",\"plan\":{\"code\":\"zh_customer\",\"name\":\"中文客户套餐\"},"
             "\"duration_days\":null,\"expires_at\":null,\"permanent\":true,\"extended\":true}}",
             NULL, 0);
    s_set_ent("{\"version\":\"e2\",\"entitlements\":{},\"plans\":[{\"code\":\"zh_customer\",\"name\":\"中文客户套餐\","
              "\"starts_at\":\"2026-12-01T00:00:00Z\",\"expires_at\":null}],\"next_change_at\":null,"
              "\"server_time\":\"2026-12-07T00:00:00Z\"}");
    from = L.n;
    i = r_redeem(c, &L, "zzzz2222", NULL);
    if (i >= 0)
        CHECK(L.ev[i].code == CC_REDEEM_OK && strstr(L.ev[i].payload, "\"permanent\":true") &&
              strstr(L.ev[i].payload, "\"duration_days\":null") && strstr(L.ev[i].payload, "\"expires_at_ms\":null"));
    RWAIT(c, &L, rfind(&L, CC_EV_SUBSCRIPTIONS_CHANGED, 0, from) >= 0, 5000);
    cc_subscriptions_get(c, &subs);
    CHECK(subs.count == 1 && subs.items[0].permanent && subs.items[0].expires_at_ms == 0);

    /* 3) 权益内容不变的重拉不推订阅变化 */
    int n_sub = rcount(&L, CC_EV_SUBSCRIPTIONS_CHANGED, 0);
    cc_req er = cc_entitlements_refresh(c);
    RWAIT(c, &L, rfind(&L, CC_EV_DONE, er, 0) >= 0, 5000);
    CHECK_INT(rcount(&L, CC_EV_SUBSCRIPTIONS_CHANGED, 0), n_sub);

    /* 4) 退出：我的订阅清空并推变化 */
    from = L.n;
    cc_req lo = cc_auth_logout(c);
    RWAIT(c, &L, rfind(&L, CC_EV_DONE, lo, from) >= 0 && rfind(&L, CC_EV_SUBSCRIPTIONS_CHANGED, 0, from) >= 0, 8000);
    cc_subscriptions_get(c, &subs);
    CHECK(!subs.known && subs.count == 0);
out:
    r_close(c, srv);
}

void test_redeem_core_errors(void) {
    static rlog L;
    memset(&L, 0, sizeof L);
    testsrv *srv = NULL;
    cc_core *c = r_open(0, &srv);
    CHECK(c != NULL);
    if (!c) goto out;
    CHECK(r_login(c, &L, "alice"));
    static const struct {
        int status;
        const char *body;
        const char *headers;
        int want;
        const char *needle; /* payload 里须有 */
    } k[] = {
        { 404, "{\"code\":40430,\"message\":\"兑换码不存在\"}", NULL, CC_REDEEM_NOT_FOUND, "\"code\":40430" },
        { 409, "{\"code\":40930,\"message\":\"未开始\",\"starts_at\":\"2027-01-01T00:00:00Z\"}", NULL, CC_REDEEM_NOT_STARTED,
          "\"starts_at\":\"2027-01-01T00:00:00Z\",\"starts_at_ms\":1798761600000" },
        { 409, "{\"code\":40930,\"message\":\"未开始\",\"details\":\"2027-01-01T00:00:00Z\"}", NULL, CC_REDEEM_NOT_STARTED,
          "\"starts_at_ms\":1798761600000" },
        { 409, "{\"code\":40930,\"message\":\"未开始\"}", NULL, CC_REDEEM_NOT_STARTED, "\"starts_at\":null" },
        { 409, "{\"code\":40931,\"message\":\"已兑换\"}", NULL, CC_REDEEM_ALREADY_REDEEMED, "\"reason\":\"already_redeemed\"" },
        { 409, "{\"code\":40932,\"message\":\"已长期\"}", NULL, CC_REDEEM_ALREADY_PERMANENT, "\"reason\":\"already_permanent\"" },
        { 409, "{\"code\":40933,\"message\":\"套餐不可用\"}", NULL, CC_REDEEM_PLAN_UNAVAILABLE, "\"reason\":\"plan_unavailable\"" },
        { 410, "{\"code\":41031,\"message\":\"已过期\"}", NULL, CC_REDEEM_EXPIRED, "\"reason\":\"expired\"" },
        { 410, "{\"code\":41032,\"message\":\"次数用完\"}", NULL, CC_REDEEM_EXHAUSTED, "\"reason\":\"exhausted\"" },
        { 410, "{\"code\":41033,\"message\":\"已作废\"}", NULL, CC_REDEEM_VOIDED, "\"reason\":\"voided\"" },
        { 429, "{\"code\":42901,\"message\":\"太频繁\"}", "Retry-After: 120\r\n", CC_REDEEM_RATE_LIMITED,
          "\"retry_after_s\":120" },
        { 429, "{\"code\":42901,\"message\":\"太频繁\"}", NULL, CC_REDEEM_RATE_LIMITED, "\"retry_after_s\":null" },
        { 429, "", "Retry-After: 30\r\n", CC_REDEEM_RATE_LIMITED, "\"retry_after_s\":30" },
        { 422, "{\"code\":42201,\"message\":\"格式不合法\"}", NULL, CC_REDEEM_INVALID_FORMAT, "\"code\":42201" },
        { 404, "", NULL, CC_REDEEM_UNAVAILABLE, "\"reason\":\"unavailable\"" },
        { 405, "", NULL, CC_REDEEM_UNAVAILABLE, "\"status\":405" },
        { 500, "{\"code\":50000,\"message\":\"内部错误\"}", NULL, CC_REDEEM_SERVER, "\"kind\":\"server\"" },
        { 503, "", NULL, CC_REDEEM_SERVER, "\"status\":503" },
        { 403, "{\"code\":40301,\"message\":\"封禁\"}", NULL, CC_REDEEM_UNKNOWN, "\"reason\":\"unknown\"" },
        { 426, "{\"code\":42601,\"message\":\"升级\"}", NULL, CC_REDEEM_UPGRADE_REQUIRED, "\"reason\":\"upgrade_required\"" },
    };
    int gets0 = s_get(&g_s.ent_gets);
    for (size_t t = 0; t < sizeof k / sizeof k[0]; t++) {
        s_set_rd(k[t].status, k[t].body, k[t].headers, 0);
        int posts = s_get(&g_s.rd_posts);
        int i = r_redeem(c, &L, "ABCD-EFGH-JKMN-PQRS", NULL);
        CHECK(i >= 0);
        if (i < 0) continue;
        if (L.ev[i].code != k[t].want || !strstr(L.ev[i].payload, k[t].needle))
            fprintf(stderr, "  用例 %zu：code=%d payload=%s\n", t, L.ev[i].code, L.ev[i].payload);
        CHECK_INT(L.ev[i].code, k[t].want);
        CHECK(strstr(L.ev[i].payload, k[t].needle) != NULL);
        CHECK(strstr(L.ev[i].payload, "\"ok\":false") != NULL);
        CHECK_INT(s_get(&g_s.rd_posts), posts + 1); /* 失败不自动重试 */
    }
    /* 失败不重拉权益 */
    cc_sleep_ms(50);
    rpump(c, &L);
    CHECK_INT(s_get(&g_s.ent_gets), gets0);
    /* 本地格式不合法：不发请求 */
    int posts = s_get(&g_s.rd_posts);
    int i = r_redeem(c, &L, "ab-", NULL);
    if (i >= 0) CHECK(L.ev[i].code == CC_REDEEM_INVALID_FORMAT && strstr(L.ev[i].payload, "\"local\":true"));
    i = r_redeem(c, &L, "ABCD#EFGH", NULL);
    if (i >= 0) CHECK_INT(L.ev[i].code, CC_REDEEM_INVALID_FORMAT);
    CHECK_INT(s_get(&g_s.rd_posts), posts);
out:
    r_close(c, srv);
}

/* 超时；取消（排队中、进行中）；2xx 看不懂也重拉 */
void test_redeem_core_timeout_cancel(void) {
    static rlog L;
    memset(&L, 0, sizeof L);
    cc_rdm_test_timeout(400);
    testsrv *srv = NULL;
    cc_core *c = r_open(0, &srv);
    CHECK(c != NULL);
    if (!c) goto out;
    CHECK(r_login(c, &L, "alice"));
    int gets0 = s_get(&g_s.ent_gets);
    s_set_rd(200, "{\"code\":0,\"data\":{\"plan\":{\"code\":\"p\"}}}", NULL, 1500);
    uint64_t t0 = cc_now_ms();
    int i = r_redeem(c, &L, "ABCDEFGH", NULL);
    if (i >= 0) CHECK(L.ev[i].code == CC_REDEEM_TIMEOUT && strstr(L.ev[i].payload, "\"kind\":\"timeout\""));
    CHECK(cc_now_ms() - t0 < 1400);
    /* 超时：结果不确定（服务端可能已兑换），重拉一次权益让“我的订阅”以服务端为准 */
    for (uint64_t end = cc_now_ms() + 2000; s_get(&g_s.ent_gets) < gets0 + 1 && cc_now_ms() < end;) cc_sleep_ms(10);
    CHECK_INT(s_get(&g_s.ent_gets), gets0 + 1);

    /* 进行中取消 */
    s_set_rd(200, "{\"code\":0,\"data\":{}}", NULL, 300);
    cc_rdm_test_timeout(0);
    cc_req a = cc_redeem_code(c, "ABCDEFGH");
    cc_req b = cc_redeem_code(c, "ABCDEFGJ"); /* 排在 a 后面 */
    cc_sleep_ms(100);
    CHECK(cc_cancel(c, b)); /* 排队中 */
    CHECK(cc_cancel(c, a)); /* 进行中 */
    RWAIT(c, &L, rfind(&L, CC_EV_REDEEM_RESULT, a, 0) >= 0 && rfind(&L, CC_EV_REDEEM_RESULT, b, 0) >= 0, 5000);
    int ia = rfind(&L, CC_EV_REDEEM_RESULT, a, 0), ib = rfind(&L, CC_EV_REDEEM_RESULT, b, 0);
    CHECK(ia >= 0 && ib >= 0);
    if (ia >= 0) CHECK_INT(L.ev[ia].code, CC_REDEEM_CANCELLED);
    if (ib >= 0) CHECK(L.ev[ib].code == CC_REDEEM_CANCELLED && strstr(L.ev[ib].payload, "\"kind\":\"cancelled\""));
    CHECK(rcount(&L, CC_EV_FAILED, a) == 0 && rcount(&L, CC_EV_FAILED, b) == 0); /* 排队中取消也只推结果事件 */
    CHECK(!cc_cancel(c, a)); /* 已结束 */
    /* 进行中取消同样没拿到响应：核心先排一次权益重拉再报结果，但 GET 由核心线程异步发出，
     * 可能晚于结果事件到达服务端。先等这一次落地（此前已有登录 1 次 + 超时重拉 1 次）再取基线，
     * 否则它会混进后面的计数；排队中取消的 b 没发请求，不重拉。 */
    RWAIT(c, &L, s_get(&g_s.ent_gets) >= gets0 + 2, 3000);
    CHECK_INT(s_get(&g_s.ent_gets), gets0 + 2);

    /* 2xx 看不懂：已生效，照常重拉 */
    s_set_rd(200, "{\"code\":0,\"data\":[1]}", NULL, 0);
    gets0 = s_get(&g_s.ent_gets);
    i = r_redeem(c, &L, "ABCDEFGH", NULL);
    if (i >= 0) CHECK_INT(L.ev[i].code, CC_REDEEM_DECODING);
    RWAIT(c, &L, s_get(&g_s.ent_gets) > gets0, 3000);
    CHECK_INT(s_get(&g_s.ent_gets), gets0 + 1);
    s_set_rd(200, "not json", NULL, 0);
    gets0 = s_get(&g_s.ent_gets);
    i = r_redeem(c, &L, "ABCDEFGH", NULL);
    if (i >= 0) CHECK_INT(L.ev[i].code, CC_REDEEM_DECODING);
    RWAIT(c, &L, s_get(&g_s.ent_gets) > gets0, 3000);
    CHECK_INT(s_get(&g_s.ent_gets), gets0 + 1);
out:
    r_close(c, srv);
}

/* 会话切换：兑换请求期间令牌被拒、刷新也被拒 → 会话结束，结果丢弃（cancelled）；换账号后新账号的订阅不受影响；
 * 401 令牌被拒但刷新成功 → 同一会话重发一次成功 */
void test_redeem_core_session_switch(void) {
    static rlog L;
    memset(&L, 0, sizeof L);
    testsrv *srv = NULL;
    cc_core *c = r_open(0, &srv);
    CHECK(c != NULL);
    if (!c) goto out;
    CHECK(r_login(c, &L, "alice"));

    /* 1) 401 + 刷新成功：重发一次（第二次仍 401 时报 unauthorized，不无限重试） */
    s_set_rd(401, "{\"code\":40001,\"message\":\"令牌过期\"}", NULL, 0);
    int posts = s_get(&g_s.rd_posts);
    int i = r_redeem(c, &L, "ABCDEFGH", NULL);
    if (i >= 0) CHECK_INT(L.ev[i].code, CC_REDEEM_UNAUTHORIZED);
    CHECK_INT(s_get(&g_s.rd_posts), posts + 2);
    cc_session_info si;
    cc_session_get(c, &si);
    CHECK(si.logged_in);

    /* 2) 401 + 刷新被拒：会话在请求期间结束 → 结果丢弃，不重拉 */
    cc_mutex_lock(&g_s.mu);
    g_s.refresh_status = 401;
    cc_mutex_unlock(&g_s.mu);
    s_set_rd(401, "{\"code\":40001,\"message\":\"令牌过期\"}", NULL, 200);
    int gets0 = s_get(&g_s.ent_gets);
    int from = L.n;
    i = r_redeem(c, &L, "ABCDEFGH", NULL);
    if (i >= 0) CHECK(L.ev[i].code == CC_REDEEM_CANCELLED && strstr(L.ev[i].payload, "\"reason\":\"cancelled\""));
    RWAIT(c, &L, rfind(&L, CC_EV_SESSION_ENDED, 0, from) >= 0, 3000);
    CHECK(rfind(&L, CC_EV_SESSION_ENDED, 0, from) >= 0);
    cc_session_get(c, &si);
    CHECK(!si.logged_in);
    CHECK(cc_redeem_code(c, "ABCDEFGH") == 0); /* 已退出 */

    /* 3) 换账号 bob：新账号订阅为空，之前的结果没有写进来 */
    cc_mutex_lock(&g_s.mu);
    g_s.refresh_status = 0;
    cc_mutex_unlock(&g_s.mu);
    CHECK(r_login(c, &L, "bob"));
    cc_session_get(c, &si);
    CHECK_STR(si.username, "bob");
    cc_subscriptions subs;
    cc_subscriptions_get(c, &subs);
    CHECK(subs.known && subs.count == 0);
    CHECK_INT(s_get(&g_s.ent_gets), gets0 + 1); /* 只有 bob 登录后的那一次 */
out:
    r_close(c, srv);
}
