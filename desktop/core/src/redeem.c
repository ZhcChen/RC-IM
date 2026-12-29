/* 兑换码（023 T006），规则见 redeem.h 与 chatly_core.h “兑换码与我的订阅”。 */
#include "redeem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "log.h"
#include "model_json.h"
#include "utf8.h"

/* ---------------------------------------------------------------- 规范化（纯函数） */

/* s 开头一个字符的码点；不合法返回 -1，*n 为消耗的字节数（不合法时 1） */
static long decode_cp(const uint8_t *s, size_t len, size_t *n) {
    size_t k = cc_utf8_seq_len(s, len);
    if (k == 0) {
        *n = 1;
        return -1;
    }
    *n = k;
    if (k == 1) return s[0];
    long cp = s[0] & (0xFF >> (k + 1));
    for (size_t i = 1; i < k; i++) cp = (cp << 6) | (s[i] & 0x3F);
    return cp;
}

/* 去掉的字符：Unicode 空白（同 cc_utf8_trim_space 的集合，另加 U+FEFF）与各种连字符 */
static bool skip_cp(long cp) {
    if (cp == ' ' || (cp >= '\t' && cp <= '\r') || cp == 0x85 || cp == 0xA0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200B) ||
        cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000 || cp == 0xFEFF)
        return true;
    /* 与服务端规范化一致：连字符/下划线（含全角）、各类 dash、长音符、零宽字符 */
    return cp == '-' || cp == '_' || (cp >= 0x2010 && cp <= 0x2015) || cp == 0x2212 || cp == 0xFE63 || cp == 0xFF0D ||
           cp == 0xFF3F || cp == 0x200C || cp == 0x200D || cp == 0x2060 || cp == 0x30FC || cp == 0xFF70;
}

/* 码字符（全角转半角、小写转大写）；不是字母数字返回 0 */
static char code_char(long cp) {
    if (cp >= 0xFF10 && cp <= 0xFF19) cp = '0' + (cp - 0xFF10);
    else if (cp >= 0xFF21 && cp <= 0xFF3A) cp = 'A' + (cp - 0xFF21);
    else if (cp >= 0xFF41 && cp <= 0xFF5A) cp = 'A' + (cp - 0xFF41);
    if (cp >= 'a' && cp <= 'z') cp -= 'a' - 'A';
    if ((cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9')) return (char)cp;
    return 0;
}

int cc_redeem_normalize(const char *in, char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    if (!in) return CC_ERR_INVALID;
    const uint8_t *s = (const uint8_t *)in;
    size_t len = strlen(in), w = 0, count = 0;
    bool bad = false;
    for (size_t i = 0; i < len;) {
        size_t n;
        long cp = decode_cp(s + i, len - i, &n);
        i += n;
        if (cp >= 0 && skip_cp(cp)) continue;
        char ch = cp >= 0 ? code_char(cp) : 0;
        if (!ch) {
            bad = true; /* 不是字母数字（含不合法的 UTF-8）：不可能是兑换码 */
            continue;
        }
        count++;
        if (out && w + 1 < cap) out[w++] = ch;
    }
    if (out && cap) out[w < cap ? w : cap - 1] = 0;
    if (bad || count < CC_REDEEM_CODE_MIN || count > CC_REDEEM_CODE_MAX || !out || count + 1 > cap) return CC_ERR_INVALID;
    return (int)count;
}

size_t cc_redeem_display(const char *in, char *out, size_t cap) {
    if (!out || !cap) return 0;
    char norm[CC_REDEEM_CODE_MAX * 4 + 1];
    cc_redeem_normalize(in, norm, sizeof norm);
    size_t w = 0;
    for (size_t i = 0; norm[i]; i++) {
        size_t need = (i && i % 4 == 0) ? 2 : 1;
        if (w + need >= cap) break;
        if (i && i % 4 == 0) out[w++] = '-';
        out[w++] = norm[i];
    }
    out[w] = 0;
    return w;
}

/* ---------------------------------------------------------------- 结果分类 */

static const char *const k_reason[] = { "ok",       "not_found",      "not_started",  "already_redeemed", "already_permanent",
                                        "plan_unavailable", "expired", "exhausted",    "voided",           "rate_limited",
                                        "invalid_format",   "unavailable", "network",  "timeout",          "server",
                                        "unauthorized",     "cancelled",   "upgrade_required", "decoding", "unknown" };

const char *cc_rdm_reason_name(int reason) {
    if (reason < 0 || reason >= (int)(sizeof k_reason / sizeof k_reason[0])) return "unknown";
    return k_reason[reason];
}

int cc_rdm_classify(const cc_api_result *r) {
    if (r->has_code) {
        switch (r->code) {
        case 40430: return CC_REDEEM_NOT_FOUND;
        case 40930: return CC_REDEEM_NOT_STARTED;
        case 40931: return CC_REDEEM_ALREADY_REDEEMED;
        case 40932: return CC_REDEEM_ALREADY_PERMANENT;
        case 40933: return CC_REDEEM_PLAN_UNAVAILABLE;
        case 41031: return CC_REDEEM_EXPIRED;
        case 41032: return CC_REDEEM_EXHAUSTED;
        case 41033: return CC_REDEEM_VOIDED;
        case 42901: return CC_REDEEM_RATE_LIMITED;
        case 42201: return CC_REDEEM_INVALID_FORMAT;
        default: break;
        }
    }
    switch (r->fail) {
    case CC_FAIL_UPGRADE_REQUIRED: return CC_REDEEM_UPGRADE_REQUIRED;
    case CC_FAIL_CANCELLED: return CC_REDEEM_CANCELLED;
    case CC_FAIL_TIMEOUT: return CC_REDEEM_TIMEOUT;
    case CC_FAIL_OFFLINE: return CC_REDEEM_NETWORK;
    case CC_FAIL_DECODING: return CC_REDEEM_DECODING;
    case CC_FAIL_SERVER: return CC_REDEEM_SERVER;
    case CC_FAIL_UNAUTHORIZED: return CC_REDEEM_UNAUTHORIZED;
    default: break;
    }
    if (r->status == 429) return CC_REDEEM_RATE_LIMITED;
    if (r->status == 422 && !r->has_code) return CC_REDEEM_INVALID_FORMAT;
    if ((r->status == 404 || r->status == 405) && !r->has_code) return CC_REDEEM_UNAVAILABLE; /* 服务端还没有该接口 */
    if (r->status == 0 && r->net_err && r->net_err != CC_ERR_NOMEM && r->net_err != CC_ERR_INVALID)
        return CC_REDEEM_NETWORK; /* TLS 等网络层失败 */
    return CC_REDEEM_UNKNOWN;
}

static const char *time_str(const cj_val *v, int64_t *ms) {
    if (!cj_is_str(v)) return NULL;
    int64_t t = cc_parse_time_ms(cj_get_str(v));
    if (t <= 0) return NULL;
    *ms = t;
    return cj_get_str(v);
}

const char *cc_rdm_starts_at(const cj_doc *doc, int64_t *ms) {
    cj_val *root = cj_doc_get_root(doc);
    if (!cj_is_obj(root)) return NULL;
    const char *s = time_str(cj_obj_get(root, "starts_at"), ms);
    cj_val *details = cj_obj_get(root, "details"), *data = cj_obj_get(root, "data");
    if (!s && cj_is_obj(details)) s = time_str(cj_obj_get(details, "starts_at"), ms);
    if (!s && cj_is_obj(data)) s = time_str(cj_obj_get(data, "starts_at"), ms);
    if (!s) s = time_str(details, ms); /* 服务端 details 是字符串：可能直接放开始时间 */
    return s;
}

/* ---------------------------------------------------------------- 执行 */

static void emit_result(const cc_rdm_host *h, cc_req req, int reason, const cc_api_result *r, const char *message, bool local) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "ok");
    cj_w_bool(&w, false);
    cj_w_key(&w, "reason");
    cj_w_str(&w, cc_rdm_reason_name(reason));
    cj_w_key(&w, "fail");
    cj_w_int(&w, r ? r->fail : 0);
    cj_w_key(&w, "kind");
    cj_w_str(&w, r ? cc_api_fail_name(r->fail) : "none");
    cj_w_key(&w, "status");
    cj_w_int(&w, r ? r->status : 0);
    cj_w_key(&w, "code");
    if (r && r->has_code) cj_w_int(&w, r->code);
    else cj_w_null(&w);
    /* 40930 的开始时间：错误体解析（cc_api 只在 2xx 时解析正文） */
    cj_doc *eb = reason == CC_REDEEM_NOT_STARTED && r && r->body && r->len ? cj_read(r->body, r->len, NULL) : NULL;
    int64_t sms = 0;
    const char *sa = eb ? cc_rdm_starts_at(eb, &sms) : NULL;
    cj_w_key(&w, "starts_at");
    cj_w_str(&w, sa);
    cj_w_key(&w, "starts_at_ms");
    if (sa) cj_w_int(&w, sms);
    else cj_w_null(&w);
    cj_doc_free(eb);
    cj_w_key(&w, "retry_after_s");
    if (reason == CC_REDEEM_RATE_LIMITED && r && r->has_retry_after) cj_w_int(&w, r->retry_after_s);
    else cj_w_null(&w);
    if (local) {
        cj_w_key(&w, "local");
        cj_w_bool(&w, true);
    }
    cj_w_obj_end(&w);
    char *msg = NULL;
    if (message && *message) {
        size_t n = strlen(message);
        msg = malloc(n + 1);
        if (msg) memcpy(msg, message, n + 1);
    }
    h->emit(h->ctx, CC_EV_REDEEM_RESULT, req, reason, msg, cj_w_finish(&w, NULL));
}

void cc_rdm_emit_cancelled(const cc_rdm_host *h, cc_req req) {
    cc_api_result r;
    memset(&r, 0, sizeof r);
    r.fail = CC_FAIL_CANCELLED;
    r.net_err = CC_ERR_ABORTED;
    emit_result(h, req, CC_REDEEM_CANCELLED, &r, "已取消", false);
}

/* 成功负载：服务端 data 的已知字段（plan 只取 code、name；类型不对的按缺省） */
static bool emit_success(const cc_rdm_host *h, cc_req req, const cj_val *d) {
    if (!cj_is_obj(d)) return false;
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "ok");
    cj_w_bool(&w, true);
    cj_w_key(&w, "reason");
    cj_w_str(&w, "ok");
    cj_val *rt = cj_obj_get(d, "reward_type");
    cj_w_key(&w, "reward_type");
    cj_w_str(&w, cj_is_str(rt) ? cj_get_str(rt) : "subscription_plan");
    cj_val *plan = cj_obj_get(d, "plan");
    cj_w_key(&w, "plan");
    if (cj_is_obj(plan)) {
        cj_val *pc = cj_obj_get(plan, "code"), *pn = cj_obj_get(plan, "name");
        cj_w_obj_begin(&w);
        cj_w_key(&w, "code");
        cj_w_str(&w, cj_is_str(pc) ? cj_get_str(pc) : NULL);
        cj_w_key(&w, "name");
        cj_w_str(&w, cj_is_str(pn) ? cj_get_str(pn) : NULL);
        cj_w_obj_end(&w);
    } else {
        cj_w_null(&w);
    }
    cj_val *dd = cj_obj_get(d, "duration_days");
    cj_w_key(&w, "duration_days");
    if (cj_is_int(dd) && cj_get_sint(dd) > 0) cj_w_int(&w, cj_get_sint(dd));
    else cj_w_null(&w); /* null 为长期码 */
    int64_t ems = 0;
    const char *exp = time_str(cj_obj_get(d, "expires_at"), &ems);
    cj_val *perm = cj_obj_get(d, "permanent");
    bool permanent = cj_is_bool(perm) ? cj_get_bool(perm) : exp == NULL; /* 缺省时按到期时间判断（同 Android） */
    if (permanent) exp = NULL;
    cj_w_key(&w, "expires_at");
    cj_w_str(&w, exp);
    cj_w_key(&w, "expires_at_ms");
    if (exp) cj_w_int(&w, ems);
    else cj_w_null(&w);
    cj_w_key(&w, "permanent");
    cj_w_bool(&w, permanent);
    cj_val *ext = cj_obj_get(d, "extended");
    cj_w_key(&w, "extended");
    cj_w_bool(&w, cj_is_bool(ext) && cj_get_bool(ext));
    cj_w_obj_end(&w);
    char *json = cj_w_finish(&w, NULL);
    if (!json) return false;
    h->emit(h->ctx, CC_EV_REDEEM_RESULT, req, CC_REDEEM_OK, NULL, json);
    return true;
}

static int g_timeout_ms; /* 0 = cc_api 默认（15 s）；测试用 cc_rdm_test_timeout 缩短（原子读写：测试线程写、后台线程读） */
#if defined(__GNUC__) || defined(__clang__)
void cc_rdm_test_timeout(int ms) { __atomic_store_n(&g_timeout_ms, ms, __ATOMIC_RELEASE); }
static int timeout_ms(void) { return __atomic_load_n(&g_timeout_ms, __ATOMIC_ACQUIRE); }
#else
void cc_rdm_test_timeout(int ms) { g_timeout_ms = ms; }
static int timeout_ms(void) { return g_timeout_ms; }
#endif

void cc_rdm_run(const cc_rdm_host *h, cc_req req, const char *raw, uint64_t sess, cc_net_cancel *cancel) {
    char code[CC_REDEEM_CODE_MAX + 1];
    if (cc_redeem_normalize(raw, code, sizeof code) < 0) {
        emit_result(h, req, CC_REDEEM_INVALID_FORMAT, NULL, "兑换码格式不正确", true);
        return;
    }
    uint64_t cur = h->session(h->ctx);
    if (!cur || cur != sess) { /* 提交后退出、会话结束或换了账号：不替新身份兑换 */
        cc_api_result r;
        memset(&r, 0, sizeof r);
        r.fail = cur ? CC_FAIL_CANCELLED : CC_FAIL_UNAUTHORIZED;
        r.net_err = cur ? CC_ERR_ABORTED : 0;
        emit_result(h, req, cur ? CC_REDEEM_CANCELLED : CC_REDEEM_UNAUTHORIZED, &r, cur ? "会话已变化" : "未登录", false);
        return;
    }
    if (cancel && cc_net_cancel_fired(cancel)) {
        cc_rdm_emit_cancelled(h, req);
        return;
    }
    char body[CC_REDEEM_CODE_MAX + 16];
    snprintf(body, sizeof body, "{\"code\":\"%s\"}", code); /* 规范化后只有 [A-Z0-9]，不需要转义 */
    cc_api_req q = { 0 };
    q.method = "POST";
    q.path = CC_RDM_PATH;
    q.json = body;
    q.cancel = cancel;
    q.timeout_ms = timeout_ms();
    cc_api_result r;
    int rc = h->call(h->ctx, &q, &r);
    /* 401 令牌被拒：cc_auth 已换好令牌但不重放非 GET——同一会话里再发一次（鉴权在业务之前，不会重复兑换） */
    if (rc != 0 && cc_api_token_rejected(&r) && h->session(h->ctx) == sess && !(cancel && cc_net_cancel_fired(cancel))) {
        cc_api_result_free(&r);
        rc = h->call(h->ctx, &q, &r);
    }
    if (h->session(h->ctx) != sess) { /* 期间会话变化：结果不属于当前会话，丢弃（不重拉、不写新账号） */
        cc_api_result_free(&r);
        memset(&r, 0, sizeof r);
        r.fail = CC_FAIL_CANCELLED;
        r.net_err = CC_ERR_ABORTED;
        emit_result(h, req, CC_REDEEM_CANCELLED, &r, "会话已变化", false);
        return;
    }
    if (rc == 0) {
        h->refresh(h->ctx, sess); /* 已在服务端生效：先排权益重拉，再报结果 */
        if (!emit_success(h, req, r.payload)) {
            cc_log(CC_LOG_WARN, "redeem", "2xx response not understood, entitlements refetching");
            r.fail = CC_FAIL_DECODING;
            emit_result(h, req, CC_REDEEM_DECODING, &r, "响应无法解析", false);
        } else {
            cc_log(CC_LOG_INFO, "redeem", "redeemed");
        }
        cc_api_result_free(&r);
        return;
    }
    if (r.status >= 200 && r.status <= 299) h->refresh(h->ctx, sess); /* 2xx 但正文看不懂：同样已生效 */
    int reason = cc_rdm_classify(&r);
    /* 没拿到响应就结束（在途取消、断网、超时）：服务端可能已兑换，重拉一次权益让“我的订阅”以服务端为准 */
    if (!r.status && (reason == CC_REDEEM_CANCELLED || reason == CC_REDEEM_NETWORK || reason == CC_REDEEM_TIMEOUT))
        h->refresh(h->ctx, sess);
    if (reason == CC_REDEEM_UPGRADE_REQUIRED && h->upgrade_required) h->upgrade_required(h->ctx);
    if (reason != CC_REDEEM_CANCELLED)
        cc_log(CC_LOG_INFO, "redeem", "failed reason=%s status=%ld code=%lld", cc_rdm_reason_name(reason), r.status,
               r.has_code ? (long long)r.code : 0LL);
    emit_result(h, req, reason, &r, r.message, false);
    cc_api_result_free(&r);
}
