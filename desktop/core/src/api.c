/* 服务端 API 请求框架（022 T070），说明见 api.h。 */
#include "api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"
#include "thread.h"

struct cc_api {
    cc_net *net;
    char *base;  /* 去掉结尾 / */
    char platform[32], version[64], build[32];
    cc_mutex mu; /* 保护语言 */
    char app_lang[4];
    char accept_lang[64];
};

static const char *const k_fail_names[] = {
    "none", "offline", "timeout", "cancelled", "unauthorized", "forbidden", "not_found",
    "server", "decoding", "invalid_response", "upgrade_required", "unknown",
};

const char *cc_api_fail_name(int fail) {
    if (fail < 0 || fail >= (int)(sizeof k_fail_names / sizeof k_fail_names[0])) return "unknown";
    return k_fail_names[fail];
}

/* 请求头值只收可见 ASCII 与空格（防止换行注入） */
static bool header_safe(const char *s) {
    for (; *s; s++)
        if ((unsigned char)*s < 0x20 || (unsigned char)*s > 0x7E) return false;
    return true;
}

static void copy_header_value(char *dst, size_t cap, const char *src) {
    dst[0] = 0;
    if (src && header_safe(src) && strlen(src) < cap) memcpy(dst, src, strlen(src) + 1);
}

/* 与 Swift 的 ServerMessageLanguage 一致：按 - 或 _ 切分（忽略空段）后的第一段不分大小写等于 zh */
static bool is_zh(const char *ui) {
    if (!ui) return false;
    while (*ui == '-' || *ui == '_') ui++;
    return (ui[0] == 'z' || ui[0] == 'Z') && (ui[1] == 'h' || ui[1] == 'H') && (!ui[2] || ui[2] == '-' || ui[2] == '_');
}

static void set_lang_locked(cc_api *a, const char *ui) {
    bool zh = is_zh(ui);
    memcpy(a->app_lang, zh ? "zh" : "es", 3);
    a->accept_lang[0] = 0;
    if (!ui) return;
    size_t n = strlen(ui);
    if (n == 0 || n >= sizeof a->accept_lang) return;
    for (size_t i = 0; i < n; i++) {
        char c = ui[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) return; /* 只接受语言标签字符，其余不发 */
    }
    memcpy(a->accept_lang, ui, n + 1);
}

cc_api *cc_api_create(cc_net *net, const cc_api_config *cfg) {
    if (!net || !cfg || !cfg->base_url || !*cfg->base_url) return NULL;
    cc_api *a = calloc(1, sizeof *a);
    if (!a) return NULL;
    size_t n = strlen(cfg->base_url);
    while (n > 0 && cfg->base_url[n - 1] == '/') n--;
    a->base = malloc(n + 1);
    if (!a->base) {
        free(a);
        return NULL;
    }
    memcpy(a->base, cfg->base_url, n);
    a->base[n] = 0;
    a->net = net;
    copy_header_value(a->platform, sizeof a->platform, cfg->platform);
    copy_header_value(a->version, sizeof a->version, cfg->version);
    copy_header_value(a->build, sizeof a->build, cfg->build);
    cc_mutex_init(&a->mu);
    set_lang_locked(a, cfg->ui_language);
    return a;
}

void cc_api_destroy(cc_api *a) {
    if (!a) return;
    cc_mutex_destroy(&a->mu);
    free(a->base);
    free(a);
}

void cc_api_set_language(cc_api *a, const char *ui) {
    if (!a) return;
    cc_mutex_lock(&a->mu);
    set_lang_locked(a, ui);
    cc_mutex_unlock(&a->mu);
}

/* ---------------------------------------------------------------- URL */

typedef struct {
    char *p;
    size_t n, cap;
    bool oom;
} sbuf;

static void sb_add(sbuf *b, const char *s, size_t n) {
    if (b->oom) return;
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (cap < b->n + n + 1) cap *= 2;
        char *p = realloc(b->p, cap);
        if (!p) {
            b->oom = true;
            return;
        }
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

static void sb_str(sbuf *b, const char *s) { sb_add(b, s, strlen(s)); }

static bool unreserved(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
           c == '_' || c == '~';
}

/* keep 中的字符原样保留，其余（含 %、空格、非 ASCII）一律 %XX */
static void sb_escape(sbuf *b, const char *s, const char *keep) {
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (unreserved(*p) || (keep && strchr(keep, *p))) {
            sb_add(b, (const char *)p, 1);
        } else {
            char e[3] = { '%', hex[*p >> 4], hex[*p & 15] };
            sb_add(b, e, 3);
        }
    }
}

/* ---------------------------------------------------------------- 路径模板 */

static bool is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

static bool looks_like_id(const char *s, size_t n) {
    if (n == 0) return false;
    if (n == 36) {
        bool uuid = true;
        for (size_t i = 0; i < 36 && uuid; i++)
            uuid = (i == 8 || i == 13 || i == 18 || i == 23) ? s[i] == '-' : is_hex(s[i]);
        if (uuid) return true;
    }
    bool digits = true, letter = false, digit = false, token = true;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool d = c >= '0' && c <= '9';
        bool l = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!d) digits = false;
        digit |= d;
        letter |= l;
        if (!d && !l && c != '_' && c != '-') token = false;
    }
    return digits || (token && n >= 20 && letter && digit);
}

void cc_api_path_template(const char *path, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!path) return;
    size_t end = strcspn(path, "?#");
    size_t o = 0;
    const char *prev = NULL;
    size_t prevn = 0;
    for (size_t i = 0; i <= end;) {
        size_t j = i;
        while (j < end && path[j] != '/') j++;
        const char *seg = path + i;
        size_t n = j - i;
        const char *put = seg;
        size_t putn = n;
        if (prev && prevn == 1 && prev[0] == 'u' && n > 0) {
            put = ":token";
            putn = 6;
        } else if (looks_like_id(seg, n)) {
            put = ":id";
            putn = 3;
        }
        if (i > 0 && o + 1 < cap) out[o++] = '/';
        size_t k = 0;
        for (; k < putn && o + 1 < cap; k++) out[o++] = put[k];
        if (k < putn) {
            /* 截断：下一个没放下的字节若是续字节，说明切在字符中间，退回到这个字符的首字节之前 */
            while (k > 0 && ((unsigned char)put[k] & 0xC0) == 0x80) o--, k--;
            out[o] = 0;
            return;
        }
        prev = seg;
        prevn = n;
        if (j >= end) break;
        i = j + 1;
    }
    out[o] = 0;
}

/* ---------------------------------------------------------------- 错误体 */

/* 首尾空白：与 Swift 的 whitespacesAndNewlines 一致（U+0009–000D、U+0020、U+0085、U+00A0、U+1680、
 * U+2000–200A、U+2028、U+2029、U+202F、U+205F、U+3000）。返回 s 处空白字符的字节数，不是空白为 0 */
static size_t ws_at(const unsigned char *s, size_t n) {
    if (n >= 1 && (s[0] == ' ' || (s[0] >= '\t' && s[0] <= '\r'))) return 1;
    if (n >= 2 && s[0] == 0xC2 && (s[1] == 0x85 || s[1] == 0xA0)) return 2;
    if (n >= 3 && s[0] == 0xE1 && s[1] == 0x9A && s[2] == 0x80) return 3;
    if (n >= 3 && s[0] == 0xE2 && s[1] == 0x80 && (s[2] <= 0x8A || s[2] == 0xA8 || s[2] == 0xA9 || s[2] == 0xAF)) return 3;
    if (n >= 3 && s[0] == 0xE2 && s[1] == 0x81 && s[2] == 0x9F) return 3;
    if (n >= 3 && s[0] == 0xE3 && s[1] == 0x80 && s[2] == 0x80) return 3;
    return 0;
}

static size_t lead_ws(const char *s, size_t n) {
    size_t i = 0, k;
    while (i < n && (k = ws_at((const unsigned char *)s + i, n - i)) > 0) i += k;
    return i;
}

/* 从结尾往前：退到字符首字节再判断 */
static size_t trail_ws(const char *s, size_t n) {
    size_t e = n;
    while (e > 0) {
        size_t b = e - 1;
        while (b > 0 && e - b < 3 && ((unsigned char)s[b] & 0xC0) == 0x80) b--;
        size_t k = ws_at((const unsigned char *)s + b, e - b);
        if (k == 0 || b + k != e) return e;
        e = b;
    }
    return e;
}

/* 复制并在 UTF-8 字符边界截断；内嵌的 0 截止 */
static void copy_utf8(char *dst, size_t cap, const char *s, size_t n) {
    size_t z = 0;
    while (z < n && s[z]) z++;
    n = z;
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    }
    memcpy(dst, s, n);
    dst[n] = 0;
}

/* code：与 Swift 一致——数字（非布尔）取整数部分（NSNumber.intValue），或去掉首尾空格与制表符后的可带符号十进制串（Int(…)）；
 * 越界不算 */
static bool parse_code(const cj_val *v, int64_t *out) {
    if (cj_is_int(v)) {
        *out = cj_get_sint(v);
        return true;
    }
    if (cj_is_real(v)) {
        double d = cj_get_num(v);
        if (d > -9.2e18 && d < 9.2e18) {
            *out = (int64_t)d; /* 向零取整 */
            return true;
        }
        return false;
    }
    if (!cj_is_str(v)) return false;
    const char *s = cj_get_str(v);
    size_t n = cj_get_len(v);
    while (n > 0 && (*s == ' ' || *s == '\t')) s++, n--;
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
    bool neg = false;
    if (n > 0 && (*s == '+' || *s == '-')) {
        neg = *s == '-';
        s++, n--;
    }
    if (n == 0) return false;
    uint64_t x = 0, lim = neg ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        unsigned dgt = (unsigned)(s[i] - '0');
        if (x > (lim - dgt) / 10) return false;
        x = x * 10 + dgt;
    }
    *out = neg ? (int64_t)(0 - x) : (int64_t)x;
    return true;
}

bool cc_api_parse_error(const char *body, size_t len, int64_t *code, char *msg, size_t msgcap) {
    bool has_code = false;
    if (msg && msgcap) msg[0] = 0;
    if (!body || len == 0) return false;
    cj_doc *d = cj_read(body, len, NULL);
    cj_val *root = cj_doc_get_root(d);
    if (cj_is_obj(root)) {
        int64_t c;
        if (parse_code(cj_obj_get(root, "code"), &c)) {
            has_code = true;
            if (code) *code = c;
        }
        static const char *const keys[] = { "message", "error", "detail" };
        for (size_t i = 0; i < 3 && msg && msgcap; i++) {
            cj_val *v = cj_obj_get(root, keys[i]);
            if (!cj_is_str(v)) continue;
            const char *s = cj_get_str(v);
            size_t n = cj_get_len(v);
            size_t b = lead_ws(s, n), e = trail_ws(s, n);
            if (e <= b) continue;
            copy_utf8(msg, msgcap, s + b, e - b);
            if (msg[0]) break;
        }
    }
    cj_doc_free(d);
    return has_code;
}

/* ---------------------------------------------------------------- 调用 */

static int fail_from_net(int rc) {
    switch (rc) {
    case CC_ERR_TIMEOUT: return CC_FAIL_TIMEOUT;
    case CC_ERR_ABORTED: return CC_FAIL_CANCELLED;
    case CC_ERR_NETWORK: return CC_FAIL_OFFLINE;
    case CC_ERR_TOO_BIG:
    case CC_ERR_PROTOCOL: return CC_FAIL_INVALID_RESPONSE;
    default: return CC_FAIL_UNKNOWN;
    }
}

static int fail_from_status(long status, bool has_code, int64_t code) {
    if (has_code && code == 42601) return CC_FAIL_UPGRADE_REQUIRED;
    switch (status) {
    case 401: return CC_FAIL_UNAUTHORIZED;
    case 403: return CC_FAIL_FORBIDDEN;
    case 404: return CC_FAIL_NOT_FOUND;
    case 426: return CC_FAIL_UPGRADE_REQUIRED;
    default: return status >= 500 && status <= 599 ? CC_FAIL_SERVER : CC_FAIL_UNKNOWN;
    }
}

static void log_failure(const char *method, const char *path, const cc_api_result *r) {
    if (r->fail == CC_FAIL_CANCELLED) return;
    char tpl[256], st[16] = "-", biz[24] = "-";
    cc_api_path_template(path, tpl, sizeof tpl);
    const char *t = tpl;
    while (*t == '/') t++;
    if (r->status) snprintf(st, sizeof st, "%ld", r->status);
    if (r->has_code) snprintf(biz, sizeof biz, "%lld", (long long)r->code);
    long ms = r->ms > 0 ? (long)r->ms : 0;
    cc_log(CC_LOG_WARN, "http", "fail %s /%s status=%s kind=%s biz=%s elapsed_ms=%ld", method, t, st,
           cc_api_fail_name(r->fail), biz, ms);
}

static int finish_invalid(cc_api_result *res, const char *why) {
    res->fail = CC_FAIL_UNKNOWN;
    res->net_err = CC_ERR_INVALID;
    snprintf(res->message, sizeof res->message, "%s", why);
    return -1;
}

/* Retry-After 的秒数写法（RFC 9110：非负十进制整数）；HTTP 日期等其他写法返回 false（023 T006） */
bool cc_api_retry_after(const char *v, int64_t *out) {
    if (!v || !*v) return false;
    int64_t n = 0;
    for (const char *p = v; *p; p++) {
        if (*p < '0' || *p > '9') return false;
        if (n > 100000000) return false; /* 超过约 3 年的值不可信，按没有 */
        n = n * 10 + (*p - '0');
    }
    *out = n;
    return true;
}

int cc_api_call(cc_api *a, const cc_api_req *req, cc_api_result *res) {
    if (!res) return -1;
    memset(res, 0, sizeof *res);
    if (!a || !req || !req->path || req->path[0] != '/') return finish_invalid(res, "参数无效");
    const char *method = req->method ? req->method : "GET";
    for (const char *m = method; *m; m++)
        if (*m < 'A' || *m > 'Z') return finish_invalid(res, "参数无效");
    if (!*method) return finish_invalid(res, "参数无效");
    bool has_bearer = req->bearer && *req->bearer;
    if (has_bearer && !header_safe(req->bearer)) return finish_invalid(res, "参数无效");
    if (req->extra_header && !header_safe(req->extra_header)) return finish_invalid(res, "参数无效");

    /* URL：基址 + 编码后的路径 + 查询 */
    sbuf url = { 0 };
    sb_str(&url, a->base);
    sb_escape(&url, req->path, "/:@!$&'()*+,;=");
    char sep = '?';
    for (size_t i = 0; i < req->nquery; i++) {
        if (!req->query || !req->query[i].key || !req->query[i].value) continue;
        sb_add(&url, &sep, 1);
        sb_escape(&url, req->query[i].key, NULL);
        sb_add(&url, "=", 1);
        sb_escape(&url, req->query[i].value, NULL);
        sep = '&';
    }

    /* 请求头 */
    char h_auth[4096 + 32], h_lang[16], h_acc[96], h_plat[64], h_ver[96], h_build[64];
    const char *headers[12];
    size_t nh = 0;
    headers[nh++] = "Accept: application/json";
    bool has_body = req->json != NULL;
    if (has_body) headers[nh++] = "Content-Type: application/json";
    if (has_bearer) {
        if (strlen(req->bearer) > 4096) {
            free(url.p);
            return finish_invalid(res, "参数无效");
        }
        snprintf(h_auth, sizeof h_auth, "Authorization: Bearer %s", req->bearer);
        headers[nh++] = h_auth;
    }
    cc_mutex_lock(&a->mu);
    snprintf(h_lang, sizeof h_lang, "X-App-Lang: %s", a->app_lang);
    bool has_acc = a->accept_lang[0] != 0;
    if (has_acc) snprintf(h_acc, sizeof h_acc, "Accept-Language: %s", a->accept_lang);
    cc_mutex_unlock(&a->mu);
    headers[nh++] = h_lang;
    if (has_acc) headers[nh++] = h_acc;
    if (a->platform[0]) {
        snprintf(h_plat, sizeof h_plat, "X-Client-Platform: %s", a->platform);
        headers[nh++] = h_plat;
    }
    if (a->version[0]) {
        snprintf(h_ver, sizeof h_ver, "X-Client-Version: %s", a->version);
        headers[nh++] = h_ver;
    }
    if (a->build[0]) {
        snprintf(h_build, sizeof h_build, "X-Client-Build: %s", a->build);
        headers[nh++] = h_build;
    }
    if (req->extra_header && req->extra_header[0]) headers[nh++] = req->extra_header;
    headers[nh] = NULL;

    if (url.oom) {
        free(url.p);
        res->fail = CC_FAIL_UNKNOWN;
        res->net_err = CC_ERR_NOMEM;
        snprintf(res->message, sizeof res->message, "内存不足");
        return -1;
    }

    cc_net_req q = { 0 };
    q.method = method;
    q.url = url.p;
    q.headers = headers;
    q.body = req->json;
    q.body_len = has_body ? (req->json_len ? req->json_len : strlen(req->json)) : 0;
    q.timeout_ms = req->timeout_ms;
    q.max_body = req->max_body;
    q.cancel = req->cancel;
    cc_net_resp r;
    int rc = cc_net_http(a->net, &q, &r);
    free(url.p);
    if (has_bearer) { /* 令牌不留在栈上 */
        volatile char *v = h_auth;
        for (size_t i = 0; i < sizeof h_auth; i++) v[i] = 0;
    }
    res->ms = r.total_ms;
    res->body = r.body; /* 所有权转给结果 */
    res->len = r.len;
    r.body = NULL;
    char ra[32];
    if (cc_net_resp_header(&r, "Retry-After", ra, sizeof ra)) res->has_retry_after = cc_api_retry_after(ra, &res->retry_after_s);
    bool redirected = false;
    if (rc == 0 && req->want_location && (r.status == 301 || r.status == 302 || r.status == 303 || r.status == 307 || r.status == 308))
        redirected = cc_net_resp_header(&r, "Location", res->location, sizeof res->location) && res->location[0];
    if (!redirected) res->location[0] = 0;
    free(r.head); /* 其余响应头这里用不到；body 已转走，其余字段不占内存 */
    r.head = NULL;

    if (rc != 0) {
        res->net_err = rc;
        res->fail = fail_from_net(rc);
        snprintf(res->message, sizeof res->message, "%s", r.error[0] ? r.error : "网络错误");
        log_failure(method, req->path, res);
        return -1;
    }
    res->status = r.status;
    if (redirected) return 0;
    if (r.status < 200 || r.status > 299) {
        int64_t code = 0;
        res->has_code = cc_api_parse_error(res->body, res->len, &code, res->message, sizeof res->message);
        res->code = code;
        res->server_message = res->message[0] != 0;
        if (!res->message[0]) snprintf(res->message, sizeof res->message, "HTTP %ld", r.status);
        res->fail = fail_from_status(r.status, res->has_code, res->code);
        log_failure(method, req->path, res);
        return -1;
    }
    if (req->raw || res->len == 0) return 0;
    res->doc = cj_read(res->body, res->len, NULL);
    if (!res->doc) {
        res->fail = CC_FAIL_DECODING;
        snprintf(res->message, sizeof res->message, "响应解析失败");
        log_failure(method, req->path, res);
        return -1;
    }
    cj_val *root = cj_doc_get_root(res->doc);
    cj_val *p = NULL;
    if (cj_is_obj(root)) {
        p = cj_obj_get(root, "data");
        if (!p || cj_is_null(p)) p = cj_obj_get(root, "item");
        if (p && cj_is_null(p)) p = NULL;
    }
    res->payload = p ? p : root;
    return 0;
}

void cc_api_result_free_secret(cc_api_result *res) {
    if (!res) return;
    if (res->body) {
        volatile char *v = res->body;
        for (size_t i = 0; i < res->len; i++) v[i] = 0;
    }
    cc_api_result_free(res);
}

void cc_api_result_free(cc_api_result *res) {
    if (!res) return;
    cj_doc_free(res->doc);
    free(res->body);
    res->doc = NULL;
    res->body = NULL;
    res->payload = NULL;
}

bool cc_api_token_rejected(const cc_api_result *r) {
    if (!r || r->status != 401 || r->fail != CC_FAIL_UNAUTHORIZED) return false;
    return !r->has_code || r->code == 40001 || r->code == 40002 || r->code == 40003;
}

/* 扫码登录（T074）的匿名 WebSocket 用：客户端版本信息（与请求头相同的值；指针在 api 销毁前有效） */
void cc_api_client_info(cc_api *a, const char **platform, const char **version, const char **build) {
    *platform = a ? a->platform : "";
    *version = a ? a->version : "";
    *build = a ? a->build : "";
}
