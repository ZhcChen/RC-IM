/* 记住账号与记住密码（见 remember.h）。 */
#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "remember.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "auth.h"
#include "crypto.h"
#include "fileio.h"
#include "json.h"
#include "thread.h"
#include "utf8.h"

#ifdef _WIN32
#define PATH_SEP "\\"
#else
#include <sys/time.h>
#define PATH_SEP "/"
#endif

#define CONTEXT_PREFIX "redcode-im/remembered-password/v1/"
#define MAX_PASSWORDS 64          /* 每个环境最多保存的密码数（历史账号只有 10 个，留余量给已删历史的旧条目） */
#define MAX_PASSWORD_BYTES 1024   /* 不含结尾 0 */
#define MAX_FILE_BYTES (1u << 20)

typedef struct {
    char *user; /* 规范化账号 */
    char *blob;
} pw_entry;

struct cc_remember {
    cc_mutex mu;
    char env[256];
    char *dir;
    char *pw_path;
    char *acct_path;
    int pref; /* -1 从未选择 */
    pw_entry pw[MAX_PASSWORDS];
    size_t npw;
    cc_remembered_account acct[CC_REMEMBERED_MAX];
    size_t nacct;
    /* 加载时内存不足：内存里的集合可能残缺，之后一律不写盘（返回 CC_ERR_NOMEM），免得覆盖文件里完整的数据 */
    bool load_failed;
    /* 内存里的密码集合有没写成功的改动（上次 save_passwords 失败）：写账号文件前先补写密码文件，补写不成就不写账号，
     * 免得重试或后续操作把账号从历史里删掉、密码却还留在磁盘上（孤立密码） */
    bool pw_dirty;
    /* 账号文件有没写成功的改动：重试同一操作时内存已是目标状态，靠它补写，并如实返回写盘结果 */
    bool acct_dirty;
    /* load_failed 的原因：CC_ERR_NOMEM（内存不足）或 CC_ERR_IO（文件存在却读不了） */
    int load_err;
    /* 加载时历史超过 10 个被截掉的账号（堆上，打开结束即释放）：它们的密码随后删除 */
    char (*acct_dropped)[128];
    size_t nacct_dropped;
};

/* ---------------------------------------------------------------- 小工具 */

/* 清零：volatile 逐字节写，编译器不能当作死存储删掉 */
static void wipe(void *p, size_t n) {
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n--) *v++ = 0;
}

static void wipe_free(char *s) {
    if (!s) return;
    wipe(s, strlen(s));
    free(s);
}

/* 测试用：再成功 n 次后本文件里的分配一律失败（-1 关闭）。json.c 内部的分配不在此列。 */
static int g_alloc_fault = -1;
void cc_remember_test_alloc_fault(int n) { g_alloc_fault = n; }

/* 注入点：计数到 0 时返回 true（表示“这次分配失败”）。也用在调用 cc_file_read_all / cj_read 之前，
 * 模拟它们内部的分配失败（它们自己的 malloc 没有注入手段）。 */
static bool fault_point(void) {
    if (g_alloc_fault == 0) return true;
    if (g_alloc_fault > 0) g_alloc_fault--;
    return false;
}

static void *ralloc(size_t n) { return fault_point() ? NULL : malloc(n); }

static char *dup_str(const char *s) {
    size_t n = strlen(s);
    char *d = ralloc(n + 1);
    if (d) memcpy(d, s, n + 1);
    return d;
}

static int64_t wall_ms(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t t = (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime; /* 100 ns，自 1601 年 */
    return (int64_t)(t / 10000u) - 11644473600000LL;
#else
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
#endif
}

/* 规范化账号：去首尾 Unicode 空白（同 Swift），再按 cc_auth_normalize_account 把 ASCII 字母转小写（与 C 登录一致，
 * 比 Swift 多这一步，是有意的）。空、超长（放不进 cc_remembered_account.username）或非法 UTF-8 返回 false。 */
static bool norm_account(const char *in, char out[128]) {
    char buf[512];
    if (!in || strlen(in) >= sizeof buf || !cc_utf8_valid((const uint8_t *)in, strlen(in))) return false;
    cc_auth_normalize_account(in, buf, sizeof buf); /* 去首尾 Unicode 空白 + ASCII 转小写，与登录同一函数 */
    size_t n = strlen(buf);
    if (n == 0 || n >= 128 || !cc_utf8_valid((const uint8_t *)buf, n)) return false;
    memcpy(out, buf, n + 1);
    return true;
}

/* ---------------------------------------------------------------- 环境 ID 与 context */

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void cc_remember_memory_id(const char *url, char *out, size_t cap) {
    if (!cap) return;
    snprintf(out, cap, "unknown");
    if (!url) return;
    const char *sep = strstr(url, "://");
    if (!sep || sep == url) return;
    for (const char *p = url; p < sep; p++) {
        char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (p > url && ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'));
        if (!ok) return;
    }
    const char *a = sep + 3, *e = a;
    while (*e && *e != '/' && *e != '?' && *e != '#') e++;
    for (const char *p = a; p < e; p++)
        if (*p == '@') a = p + 1; /* userinfo */
    const char *hb, *he, *port;
    if (a < e && *a == '[') {
        hb = a + 1;
        he = memchr(hb, ']', (size_t)(e - hb));
        if (!he) return;
        port = he + 1;
        if (port < e && *port != ':') return;
    } else {
        hb = a;
        he = hb;
        while (he < e && *he != ':') he++;
        port = he;
    }
    /* 端口：":" 后全是数字（可为空，空表示没有端口）；数值按十进制重新输出（去掉前导 0），最多 18 位有效数字 */
    long long pv = -1;
    if (port < e) {
        const char *d = port + 1;
        if (d < e) pv = 0;
        int digits = 0;
        for (; d < e; d++) {
            if (*d < '0' || *d > '9') return;
            if (pv > 0 || *d != '0') digits++;
            if (digits > 18) return;
            pv = pv * 10 + (*d - '0');
        }
    }
    /* 空主机：带端口时 Foundation 给 host ""（"http://:8010" → ":8010"），不带端口时 host 为 nil */
    if (he == hb && pv < 0) return;
    /* 主机 %XX 解码（同 Foundation URL.host）。原文只允许 RFC 3986 的主机字符（方括号内另允许 ':'）；
     * 非 ASCII 原样保留（Foundation 会转 punycode，这里不做，见 remember.h）。解码后必须是合法 UTF-8 且不含 NUL。 */
    char host[256];
    size_t n = 0;
    bool bracket = hb > a;
    for (const char *p = hb; p < he; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '%') {
            if (he - p < 3 || hexval(p[1]) < 0 || hexval(p[2]) < 0) return;
            c = (unsigned char)(hexval(p[1]) * 16 + hexval(p[2]));
            p += 2;
            if (c == 0) return;
        } else {
            bool ok = c >= 0x80 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                      strchr("-._~!$&'()*+,;=", (int)c) != NULL || (bracket && c == ':');
            if (!ok || c == 0) return;
        }
        if (n + 1 >= sizeof host) return;
        host[n++] = (char)c;
    }
    host[n] = 0;
    if (!cc_utf8_valid((const uint8_t *)host, n)) return;
    int w = pv >= 0 ? snprintf(out, cap, "%s:%lld", host, pv) : snprintf(out, cap, "%s", host);
    if (w < 0 || (size_t)w >= cap) snprintf(out, cap, "unknown");
}

char *cc_remember_context(const char *env_id, const char *username) {
    if (!env_id || !username) return NULL;
    size_t n = strlen(CONTEXT_PREFIX) + strlen(env_id) + 1 + strlen(username) + 1;
    char *s = ralloc(n);
    if (s) snprintf(s, n, "%s%s/%s", CONTEXT_PREFIX, env_id, username);
    return s;
}

/* ---------------------------------------------------------------- plain1: 编解码 */

/* 按 Apple JSONSerialization 的规则转义写入 buf（buf 足够大：最坏 6 倍 + 2） */
static size_t apple_json_str(char *buf, const char *s) {
    static const char hex[] = "0123456789abcdef";
    size_t n = 0;
    buf[n++] = '"';
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        switch (c) {
        case '"': buf[n++] = '\\'; buf[n++] = '"'; break;
        case '\\': buf[n++] = '\\'; buf[n++] = '\\'; break;
        case '\b': buf[n++] = '\\'; buf[n++] = 'b'; break;
        case '\f': buf[n++] = '\\'; buf[n++] = 'f'; break;
        case '\n': buf[n++] = '\\'; buf[n++] = 'n'; break;
        case '\r': buf[n++] = '\\'; buf[n++] = 'r'; break;
        case '\t': buf[n++] = '\\'; buf[n++] = 't'; break;
        default:
            if (c < 0x20) {
                buf[n++] = '\\';
                buf[n++] = 'u';
                buf[n++] = '0';
                buf[n++] = '0';
                buf[n++] = hex[c >> 4];
                buf[n++] = hex[c & 15];
            } else {
                buf[n++] = (char)c; /* '/'、DEL、非 ASCII 原样 */
            }
        }
    }
    buf[n++] = '"';
    return n;
}

char *cc_remember_protect(const char *secret, const char *context) {
    if (!secret || !context) return NULL;
    size_t cap = 6 * (strlen(secret) + strlen(context)) + 16;
    char *json = ralloc(cap);
    if (!json) return NULL;
    size_t n = 0;
    memcpy(json + n, "{\"c\":", 5);
    n += 5;
    n += apple_json_str(json + n, context);
    memcpy(json + n, ",\"s\":", 5);
    n += 5;
    n += apple_json_str(json + n, secret);
    json[n++] = '}';
    size_t pl = strlen(CC_REMEMBER_PREFIX);
    char *out = ralloc(pl + 4 * ((n + 2) / 3) + 1);
    if (out) {
        memcpy(out, CC_REMEMBER_PREFIX, pl);
        cc_base64_encode(json, n, out + pl);
    }
    wipe(json, n);
    free(json);
    return out;
}

static int b64val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int cc_remember_base64_decode_ex(const char *s, size_t len, uint8_t **res, size_t *out_len) {
    *res = NULL;
    *out_len = 0;
    if (!s || len % 4 != 0) return CC_ERR_FORMAT;
    uint8_t *out = ralloc(len / 4 * 3 + 1);
    if (!out) return CC_ERR_NOMEM;
    size_t o = 0;
    for (size_t i = 0; i < len; i += 4) {
        bool last = i + 4 == len;
        int v[4];
        int pad = 0;
        for (int k = 0; k < 4; k++) {
            char c = s[i + (size_t)k];
            if (c == '=' && last && k >= 2) {
                v[k] = 0;
                pad++;
                continue;
            }
            v[k] = pad ? -1 : b64val(c); /* '=' 之后不能再有字符 */
            if (v[k] < 0) {
                free(out);
                return CC_ERR_FORMAT;
            }
        }
        uint32_t t = (uint32_t)v[0] << 18 | (uint32_t)v[1] << 12 | (uint32_t)v[2] << 6 | (uint32_t)v[3];
        out[o++] = (uint8_t)(t >> 16);
        if (pad < 2) out[o++] = (uint8_t)(t >> 8);
        if (pad < 1) out[o++] = (uint8_t)t;
    }
    out[o] = 0;
    *res = out;
    *out_len = o;
    return 0;
}

uint8_t *cc_remember_base64_decode(const char *s, size_t len, size_t *out_len) {
    uint8_t *out = NULL;
    cc_remember_base64_decode_ex(s, len, &out, out_len);
    return out;
}

int cc_remember_unprotect_ex(const char *blob, const char *context, char **res) {
    *res = NULL;
    size_t pl = strlen(CC_REMEMBER_PREFIX);
    if (!blob || !context || strncmp(blob, CC_REMEMBER_PREFIX, pl) != 0) return CC_ERR_FORMAT;
    size_t n = 0;
    uint8_t *json = NULL;
    int rc = cc_remember_base64_decode_ex(blob + pl, strlen(blob + pl), &json, &n);
    if (rc != 0) return rc;
    cj_err err;
    err.msg = NULL;
    cj_doc *d = cj_read((const char *)json, n, &err);
    cj_val *root = cj_doc_get_root(d);
    cj_val *c = cj_obj_get(root, "c"), *s = cj_obj_get(root, "s");
    if (!d) {
        rc = err.msg == cj_err_nomem ? CC_ERR_NOMEM : CC_ERR_FORMAT;
    } else if (cj_is_obj(root) && cj_is_str(c) && cj_is_str(s) && cj_get_len(c) == strlen(context) &&
               memcmp(cj_get_str(c), context, cj_get_len(c)) == 0 && cj_get_len(s) == strlen(cj_get_str(s))) {
        *res = dup_str(cj_get_str(s));
        rc = *res ? 0 : CC_ERR_NOMEM;
    } else {
        rc = CC_ERR_FORMAT;
    }
    /* 解析出的明文在文档区块里，释放前清零（区块里其他节点与 json.c 内部的临时缓冲不在此列，见 remember.h） */
    if (cj_is_str(s)) wipe((void *)(uintptr_t)cj_get_str(s), cj_get_len(s));
    cj_doc_free(d);
    wipe(json, n);
    free(json);
    return rc;
}

char *cc_remember_unprotect(const char *blob, const char *context) {
    char *out = NULL;
    cc_remember_unprotect_ex(blob, context, &out);
    return out;
}

/* ---------------------------------------------------------------- 读写文件 */

static void pw_remove_at(cc_remember *r, size_t i) {
    free(r->pw[i].user);
    wipe_free(r->pw[i].blob);
    memmove(&r->pw[i], &r->pw[i + 1], (r->npw - i - 1) * sizeof r->pw[0]);
    r->npw--;
}

static bool in_history(const cc_remember *r, const char *user) {
    for (size_t i = 0; i < r->nacct; i++)
        if (strcmp(r->acct[i].username, user) == 0) return true;
    return false;
}

static int pw_find(const cc_remember *r, const char *user) {
    for (size_t i = 0; i < r->npw; i++)
        if (strcmp(r->pw[i].user, user) == 0) return (int)i;
    return -1;
}

/* 读文件并解析。返回文档；文件不存在、读不了、过大或不是合法 JSON 返回 NULL（当作没有记住，同 Swift）；
 * 内存不足时返回 NULL 并置 load_failed。*data 由调用方清零后释放。 */
static cj_doc *load_doc(cc_remember *r, const char *path, char **data, size_t *n, const char *what) {
    *data = NULL;
    *n = 0;
    int rc = fault_point() ? CC_ERR_NOMEM : cc_file_read_all(path, MAX_FILE_BYTES, data, n);
    if (rc == CC_ERR_NOMEM) {
        r->load_failed = true;
        cc_log(CC_LOG_WARN, "auth", "remembered %s load failed reason=nomem", what);
        return NULL;
    }
    /* 文件存在却读不了（权限、I/O、Windows 共享冲突）：与 Swift 不同，不当作没记住——否则之后的写入会用空集合覆盖
     * 它，并让另一份文件里的账号或密码变成孤立项。本次打开内只改内存、不写盘，下次打开再读 */
    if (rc == CC_ERR_IO && cc_path_probe(path) != 0) {
        r->load_failed = true;
        if (!r->load_err) r->load_err = CC_ERR_IO;
        cc_log(CC_LOG_WARN, "auth", "remembered %s load failed reason=unreadable", what);
        return NULL;
    }
    if (rc != 0) return NULL;
    cj_err err;
    err.msg = NULL;
    cj_doc *d = NULL;
    if (fault_point()) err.msg = cj_err_nomem;
    else d = cj_read(*data, *n, &err);
    if (!d && err.msg == cj_err_nomem) {
        r->load_failed = true;
        cc_log(CC_LOG_WARN, "auth", "remembered %s load failed reason=nomem", what);
    }
    return d;
}

static void load_passwords(cc_remember *r) {
    char *data = NULL;
    size_t n = 0;
    if (!r->pw_path) return;
    cj_doc *d = load_doc(r, r->pw_path, &data, &n, "passwords");
    cj_val *root = cj_doc_get_root(d);
    cj_val *ver = cj_obj_get(root, "version"), *env = cj_obj_get(root, "environment_id");
    cj_val *pref = cj_obj_get(root, "remember_password"), *pws = cj_obj_get(root, "passwords");
    bool ok = cj_is_obj(root) && cj_is_int(ver) && cj_get_sint(ver) == 1 && cj_is_str(env) &&
              strcmp(cj_get_str(env), r->env) == 0 && cj_get_len(env) == strlen(r->env) &&
              (!pref || cj_is_null(pref) || cj_is_bool(pref)) && (!pws || cj_is_obj(pws));
    for (size_t i = 0; ok && pws && i < cj_obj_size(pws); i++)
        if (!cj_is_str(cj_obj_val_at(pws, i))) ok = false; /* 同 Swift Codable：任何一项不是字符串整份作废 */
    if (ok) {
        r->pref = cj_is_bool(pref) ? (cj_get_bool(pref) ? 1 : 0) : -1;
        /* 文件里的顺序就是加入顺序（写盘不排序）。超过 MAX_PASSWORDS 时（只有手改或别的版本写的文件才会）：
         * 第一遍收历史列表里的账号，第二遍按文件顺序收其余的，放不下的丢弃并记日志（下次写入时从文件里消失）。
         * 非历史项之间的先后保持不变，所以“满了淘汰最早加入的非历史项”跨重启仍成立。 */
        size_t dropped = 0;
        bool oom = false;
        for (int pass = 0; pass < 2 && !oom; pass++) {
            for (size_t i = 0; pws && i < cj_obj_size(pws); i++) {
                char user[128];
                const char *blob = cj_get_str(cj_obj_val_at(pws, i));
                if (!norm_account(cj_get_str(cj_obj_key_at(pws, i)), user) || !blob[0]) continue;
                if (in_history(r, user) != (pass == 0) || pw_find(r, user) >= 0) continue;
                if (r->npw >= MAX_PASSWORDS) {
                    dropped++;
                    continue;
                }
                char *u = dup_str(user), *b = dup_str(blob);
                if (!u || !b) {
                    free(u);
                    wipe_free(b);
                    r->load_failed = oom = true;
                    cc_log(CC_LOG_WARN, "auth", "remembered passwords load failed reason=nomem");
                    break;
                }
                r->pw[r->npw].user = u;
                r->pw[r->npw].blob = b;
                r->npw++;
            }
        }
        if (dropped) cc_log(CC_LOG_WARN, "auth", "remembered passwords over limit dropped=%zu", dropped);
    } else if (d) {
        cc_log(CC_LOG_WARN, "auth", "remembered passwords file ignored reason=invalid");
    }
    cj_doc_free(d);
    if (data) wipe(data, n);
    free(data);
}

static int save_passwords(cc_remember *r) {
    if (!r->pw_path) return 0;
    if (r->load_failed) {
        r->pw_dirty = true; /* 内存有改动没落盘：之后的重试也要走到这里如实报错 */
        return r->load_err ? r->load_err : CC_ERR_NOMEM;
    }
    /* 按 r->pw 的顺序（加入顺序）写，不排序：Swift 读成字典，不依赖顺序 */
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "environment_id");
    cj_w_str(&w, r->env);
    cj_w_key(&w, "passwords");
    cj_w_obj_begin(&w);
    for (size_t i = 0; i < r->npw; i++) {
        cj_w_key(&w, r->pw[i].user);
        cj_w_str(&w, r->pw[i].blob);
    }
    cj_w_obj_end(&w);
    if (r->pref >= 0) {
        cj_w_key(&w, "remember_password");
        cj_w_bool(&w, r->pref == 1);
    }
    cj_w_key(&w, "version");
    cj_w_int(&w, 1);
    cj_w_obj_end(&w);
    size_t n = 0;
    char *json = cj_w_finish(&w, &n);
    if (!json) {
        r->pw_dirty = true;
        return CC_ERR_NOMEM;
    }
    int rc = cc_path_mkdirs(r->dir);
    if (rc == 0) rc = cc_file_write_atomic_private(r->pw_path, json, n);
    wipe(json, n);
    free(json);
    if (rc != 0) cc_log(CC_LOG_WARN, "auth", "remembered passwords save failed rc=%d", rc);
    r->pw_dirty = rc != 0;
    return rc;
}

static int cmp_acct(const void *a, const void *b) {
    int64_t x = ((const cc_remembered_account *)a)->last_login_ms, y = ((const cc_remembered_account *)b)->last_login_ms;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void copy_utf8(char *dst, size_t cap, const char *src) {
    if (!src) {
        dst[0] = 0;
        return;
    }
    cc_utf8_safe_prefix((const uint8_t *)src, strlen(src), cap - 1, dst);
}

static void load_accounts(cc_remember *r) {
    char *data = NULL;
    size_t n = 0;
    if (!r->acct_path) return;
    cj_doc *d = load_doc(r, r->acct_path, &data, &n, "accounts");
    cj_val *root = cj_doc_get_root(d);
    cj_val *ver = cj_obj_get(root, "version"), *env = cj_obj_get(root, "environment_id"), *list = cj_obj_get(root, "accounts");
    bool ok = cj_is_obj(root) && cj_is_int(ver) && cj_get_sint(ver) == 1 && cj_is_str(env) &&
              strcmp(cj_get_str(env), r->env) == 0 && cj_get_len(env) == strlen(r->env) && cj_is_arr(list);
    /* 单项不合法只跳过该项（账号名不是机密，宽松读取） */
    /* 堆上：64 项约 90 KiB，不放调用线程的栈 */
    cc_remembered_account *all = ok ? ralloc(64 * sizeof *all) : NULL;
    if (ok && !all) {
        r->load_failed = true;
        cc_log(CC_LOG_WARN, "auth", "remembered accounts load failed reason=nomem");
    }
    size_t na = 0;
    for (size_t i = 0; all && i < cj_arr_size(list) && na < 64; i++) {
        cj_val *e = cj_arr_get(list, i);
        cj_val *u = cj_obj_get(e, "username"), *dn = cj_obj_get(e, "display_name"), *av = cj_obj_get(e, "avatar_url");
        cj_val *t = cj_obj_get(e, "last_login_at");
        char user[128];
        if (!cj_is_obj(e) || !cj_is_str(u) || !norm_account(cj_get_str(u), user) || !cj_is_int(t)) continue;
        bool dup = false;
        for (size_t k = 0; k < na; k++)
            if (strcmp(all[k].username, user) == 0) dup = true;
        if (dup) continue;
        cc_remembered_account *a = &all[na++];
        memset(a, 0, sizeof *a);
        memcpy(a->username, user, sizeof user);
        copy_utf8(a->display_name, sizeof a->display_name, cj_is_str(dn) ? cj_get_str(dn) : NULL);
        copy_utf8(a->avatar_url, sizeof a->avatar_url, cj_is_str(av) ? cj_get_str(av) : NULL);
        a->last_login_ms = cj_get_sint(t);
    }
    if (!ok && d) cc_log(CC_LOG_WARN, "auth", "remembered accounts file ignored reason=invalid");
    /* 稳定排序：插入排序（最多 64 项），时间相同保持文件里的先后 */
    for (size_t i = 1; i < na; i++) {
        cc_remembered_account x = all[i];
        size_t j = i;
        while (j > 0 && cmp_acct(&all[j - 1], &x) > 0) {
            all[j] = all[j - 1];
            j--;
        }
        all[j] = x;
    }
    r->nacct = na < CC_REMEMBERED_MAX ? na : CC_REMEMBERED_MAX;
    if (na > CC_REMEMBERED_MAX) {
        /* 截掉的最旧几个：记下来，读完密码后连同其密码删除（同“登录时挤出历史”） */
        cc_log(CC_LOG_WARN, "auth", "remembered accounts over limit dropped=%zu", na - CC_REMEMBERED_MAX);
        r->acct_dropped = ralloc((na - CC_REMEMBERED_MAX) * sizeof r->acct_dropped[0]);
        if (!r->acct_dropped) {
            r->load_failed = true;
            cc_log(CC_LOG_WARN, "auth", "remembered accounts load failed reason=nomem");
        }
        for (size_t i = CC_REMEMBERED_MAX; r->acct_dropped && i < na; i++)
            memcpy(r->acct_dropped[r->nacct_dropped++], all[i].username, sizeof all[i].username);
    }
    if (all) memcpy(r->acct, all, r->nacct * sizeof all[0]);
    free(all);
    cj_doc_free(d);
    free(data);
}

static int save_accounts(cc_remember *r) {
    if (!r->acct_path) return 0;
    if (r->load_failed) {
        r->acct_dirty = true;
        return r->load_err ? r->load_err : CC_ERR_NOMEM;
    }
    if (r->pw_dirty) {
        int prc = save_passwords(r);
        if (prc != 0) {
            r->acct_dirty = true;
            return prc;
        }
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "accounts");
    cj_w_arr_begin(&w);
    for (size_t i = 0; i < r->nacct; i++) {
        const cc_remembered_account *a = &r->acct[i];
        cj_w_obj_begin(&w);
        cj_w_key(&w, "avatar_url");
        cj_w_str(&w, a->avatar_url[0] ? a->avatar_url : NULL);
        cj_w_key(&w, "display_name");
        cj_w_str(&w, a->display_name[0] ? a->display_name : NULL);
        cj_w_key(&w, "last_login_at");
        cj_w_int(&w, a->last_login_ms);
        cj_w_key(&w, "username");
        cj_w_str(&w, a->username);
        cj_w_obj_end(&w);
    }
    cj_w_arr_end(&w);
    cj_w_key(&w, "environment_id");
    cj_w_str(&w, r->env);
    cj_w_key(&w, "version");
    cj_w_int(&w, 1);
    cj_w_obj_end(&w);
    size_t n = 0;
    char *json = cj_w_finish(&w, &n);
    if (!json) {
        r->acct_dirty = true;
        return CC_ERR_NOMEM;
    }
    int rc = cc_path_mkdirs(r->dir);
    if (rc == 0) rc = cc_file_write_atomic_private(r->acct_path, json, n);
    free(json);
    if (rc != 0) cc_log(CC_LOG_WARN, "auth", "remembered accounts save failed rc=%d", rc);
    r->acct_dirty = rc != 0;
    return rc;
}

/* ---------------------------------------------------------------- 打开与关闭 */

static char *file_path(const char *dir, const char *kind, const char *env) {
    char safe[256];
    size_t n = 0;
    for (const char *p = env; *p && n + 1 < sizeof safe; p++) {
        char c = *p;
        bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-';
        safe[n++] = keep ? c : '_';
    }
    safe[n] = 0;
    size_t dl = strlen(dir);
    bool sep = dl && (dir[dl - 1] == '/' || dir[dl - 1] == '\\');
    size_t cap = dl + strlen(kind) + n + 32;
    char *p = malloc(cap);
    if (p) snprintf(p, cap, "%s%sremembered-%s-%s.json", dir, sep ? "" : PATH_SEP, kind, safe);
    return p;
}

cc_remember *cc_remember_open(const char *dir, const char *api_base_url) {
    cc_remember *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    cc_mutex_init(&r->mu);
    r->pref = -1;
    cc_remember_memory_id(api_base_url, r->env, sizeof r->env);
    if (dir && *dir) {
        r->dir = dup_str(dir);
        r->pw_path = file_path(dir, "passwords", r->env);
        r->acct_path = file_path(dir, "accounts", r->env);
        if (!r->dir || !r->pw_path || !r->acct_path) {
            cc_remember_close(r);
            return NULL;
        }
        /* 遗留临时文件只在打开时清一次，不在每次写入时遍历目录 */
        cc_file_private_sweep(r->pw_path);
        cc_file_private_sweep(r->acct_path);
        load_accounts(r); /* 先读历史：密码超过上限时优先保留历史里的账号 */
        load_passwords(r);
        /* 历史超过 10 个时被截掉的账号：删掉它们的密码，并把截断后的两份文件写回 */
        bool removed = false;
        for (size_t i = 0; i < r->nacct_dropped; i++) {
            int k = pw_find(r, r->acct_dropped[i]);
            if (k >= 0) {
                pw_remove_at(r, (size_t)k);
                removed = true;
            }
        }
        /* 先写密码再写账号：密码文件写失败时不写账号，下次打开仍能认出这些被截掉的账号并重删，不留孤立密码 */
        if (r->nacct_dropped && !r->load_failed && (!removed || save_passwords(r) == 0)) save_accounts(r);
        free(r->acct_dropped);
        r->acct_dropped = NULL;
        r->nacct_dropped = 0;
    }
    return r;
}

void cc_remember_close(cc_remember *r) {
    if (!r) return;
    while (r->npw) pw_remove_at(r, r->npw - 1);
    free(r->dir);
    free(r->pw_path);
    free(r->acct_path);
    cc_mutex_destroy(&r->mu);
    free(r);
}

const char *cc_remember_env_id(const cc_remember *r) { return r ? r->env : ""; }
const char *cc_remember_passwords_path(const cc_remember *r) { return r ? r->pw_path : NULL; }
const char *cc_remember_accounts_path(const cc_remember *r) { return r ? r->acct_path : NULL; }

/* ---------------------------------------------------------------- 历史账号 */

size_t cc_remember_accounts(cc_remember *r, cc_remembered_account *out, size_t cap) {
    if (!r) return 0;
    cc_mutex_lock(&r->mu);
    size_t n = r->nacct;
    for (size_t i = 0; out && i < n && i < cap; i++) {
        out[i] = r->acct[i];
        int k = pw_find(r, r->acct[i].username);
        out[i].has_password = k >= 0;
    }
    cc_mutex_unlock(&r->mu);
    return n;
}

int cc_remember_record(cc_remember *r, const char *account, const char *display_name, const char *avatar_url, int64_t now_ms) {
    char user[128];
    if (!r || !norm_account(account, user)) return CC_ERR_INVALID;
    if (now_ms <= 0) now_ms = wall_ms();
    cc_mutex_lock(&r->mu);
    cc_remembered_account e;
    memset(&e, 0, sizeof e);
    memcpy(e.username, user, sizeof user);
    copy_utf8(e.display_name, sizeof e.display_name, display_name);
    copy_utf8(e.avatar_url, sizeof e.avatar_url, avatar_url);
    /* 时钟回拨时仍排在最前（重开后按时间排序不变） */
    int64_t top = 0;
    for (size_t i = 0; i < r->nacct; i++)
        if (strcmp(r->acct[i].username, user) != 0 && r->acct[i].last_login_ms > top) top = r->acct[i].last_login_ms;
    e.last_login_ms = now_ms > top ? now_ms : top < INT64_MAX ? top + 1 : top;
    /* 原地重排：去掉同名项，整体后移一格，新项放最前；挤出去的最旧一项连同其密码删除 */
    size_t w = 0;
    for (size_t i = 0; i < r->nacct; i++)
        if (strcmp(r->acct[i].username, user) != 0) r->acct[w++] = r->acct[i];
    char evicted[128] = "";
    if (w == CC_REMEMBERED_MAX) memcpy(evicted, r->acct[--w].username, sizeof evicted);
    memmove(&r->acct[1], &r->acct[0], w * sizeof r->acct[0]);
    r->acct[0] = e;
    r->nacct = w + 1;
    /* 被挤出历史的账号：先删它的密码并写盘，成功后再写账号文件；密码文件写失败时不写账号文件，免得磁盘上留下
     * 不在历史里的孤立密码（下次打开时它仍在历史里，可再次淘汰） */
    int rc = 0;
    int k = evicted[0] ? pw_find(r, evicted) : -1;
    if (k >= 0) {
        pw_remove_at(r, (size_t)k);
        rc = save_passwords(r);
    }
    if (rc == 0) rc = save_accounts(r);
    else r->acct_dirty = true; /* 内存里的历史已更新但没写：之后的写账号操作补写 */
    cc_mutex_unlock(&r->mu);
    return rc;
}

/* 加载失败（读不了或内存不足）期间，即使内存里已是目标状态、无事可写，也如实报告磁盘没变 */
static int load_rc(const cc_remember *r, int rc) {
    if (rc == 0 && r->load_failed) rc = r->load_err ? r->load_err : CC_ERR_NOMEM;
    return rc;
}

int cc_remember_forget(cc_remember *r, const char *account) {
    char user[128];
    if (!r || !norm_account(account, user)) return CC_ERR_INVALID;
    cc_mutex_lock(&r->mu);
    /* 先删密码再删账号（理由同 cc_remember_record）：密码文件写失败时不写账号文件，返回错误 */
    /* 内存里已经没有（上次写盘失败后的重试）但还有未写成的改动时也补写，返回值如实反映磁盘结果 */
    int rc = 0;
    int k = pw_find(r, user);
    if (k >= 0) {
        pw_remove_at(r, (size_t)k);
        rc = save_passwords(r);
    } else if (r->pw_dirty) {
        rc = save_passwords(r);
    }
    bool found = false;
    for (size_t i = 0; rc == 0 && i < r->nacct; i++) {
        if (strcmp(r->acct[i].username, user) != 0) continue;
        memmove(&r->acct[i], &r->acct[i + 1], (r->nacct - i - 1) * sizeof r->acct[0]);
        r->nacct--;
        rc = save_accounts(r);
        found = true;
        break;
    }
    if (rc == 0 && !found && r->acct_dirty) rc = save_accounts(r);
    rc = load_rc(r, rc);
    cc_mutex_unlock(&r->mu);
    return rc;
}

/* ---------------------------------------------------------------- 记住密码 */

int cc_remember_pref(cc_remember *r) {
    if (!r) return -1;
    cc_mutex_lock(&r->mu);
    int v = r->pref;
    cc_mutex_unlock(&r->mu);
    return v;
}

int cc_remember_set_pref(cc_remember *r, bool on) {
    if (!r) return CC_ERR_INVALID;
    cc_mutex_lock(&r->mu);
    int rc = 0;
    if (r->pref != (on ? 1 : 0) || r->pw_dirty) {
        r->pref = on ? 1 : 0;
        rc = save_passwords(r);
    }
    rc = load_rc(r, rc);
    cc_mutex_unlock(&r->mu);
    return rc;
}

bool cc_remember_has_password(cc_remember *r, const char *account) {
    char user[128];
    if (!r || !norm_account(account, user)) return false;
    cc_mutex_lock(&r->mu);
    bool has = pw_find(r, user) >= 0;
    cc_mutex_unlock(&r->mu);
    return has;
}

bool cc_remember_get_password(cc_remember *r, const char *account, char *out, size_t cap) {
    if (out && cap) out[0] = 0;
    char user[128];
    if (!r || !out || !cap || !norm_account(account, user)) return false;
    cc_mutex_lock(&r->mu);
    bool ok = false;
    int k = pw_find(r, user);
    if (k >= 0) {
        char *ctx = cc_remember_context(r->env, user);
        char *secret = NULL;
        int rc = ctx ? cc_remember_unprotect_ex(r->pw[k].blob, ctx, &secret) : CC_ERR_NOMEM;
        if (rc == 0) {
            size_t n = strlen(secret);
            if (n < cap) {
                memcpy(out, secret, n + 1);
                ok = true;
            }
            wipe_free(secret);
        } else if (rc == CC_ERR_FORMAT) { /* 只有确认数据坏了才删；内存不足保留 */
            /* 被改过或复制自别的账号 / 环境：当作没有，并清掉坏数据，避免反复失败（同 Swift） */
            pw_remove_at(r, (size_t)k);
            save_passwords(r);
            cc_log(CC_LOG_WARN, "auth", "remembered password discarded reason=invalid");
        }
        free(ctx);
    }
    cc_mutex_unlock(&r->mu);
    return ok;
}

int cc_remember_save_password(cc_remember *r, const char *account, const char *password) {
    char user[128];
    if (!r || !norm_account(account, user) || !password || !*password) return CC_ERR_INVALID;
    size_t pn = strlen(password);
    if (pn > MAX_PASSWORD_BYTES || !cc_utf8_valid((const uint8_t *)password, pn)) return CC_ERR_INVALID;
    char *ctx = cc_remember_context(r->env, user);
    char *blob = ctx ? cc_remember_protect(password, ctx) : NULL;
    free(ctx);
    if (!blob) return CC_ERR_NOMEM;
    cc_mutex_lock(&r->mu);
    int rc = 0;
    int k = pw_find(r, user);
    if (k >= 0) {
        wipe_free(r->pw[k].blob);
        r->pw[k].blob = blob;
    } else {
        char *u = dup_str(user);
        if (u && r->npw >= MAX_PASSWORDS) {
            /* 满了：淘汰最早加入、且不在历史列表里的一项（历史最多 10 个，一定找得到） */
            size_t i = 0;
            while (i < r->npw && in_history(r, r->pw[i].user)) i++;
            if (i < r->npw) pw_remove_at(r, i);
        }
        if (!u || r->npw >= MAX_PASSWORDS) {
            rc = u ? CC_ERR_TOO_BIG : CC_ERR_NOMEM;
            free(u);
            wipe_free(blob);
        } else {
            r->pw[r->npw].user = u;
            r->pw[r->npw].blob = blob;
            r->npw++;
        }
    }
    if (rc == 0) rc = save_passwords(r);
    cc_mutex_unlock(&r->mu);
    return rc;
}

int cc_remember_clear_password(cc_remember *r, const char *account) {
    char user[128];
    if (!r || !norm_account(account, user)) return CC_ERR_INVALID;
    cc_mutex_lock(&r->mu);
    int rc = 0;
    int k = pw_find(r, user);
    if (k >= 0) {
        pw_remove_at(r, (size_t)k);
        rc = save_passwords(r);
    } else if (r->pw_dirty) {
        rc = save_passwords(r); /* 上次清除写盘失败后的重试：磁盘上可能还有，补写并如实返回 */
    }
    rc = load_rc(r, rc);
    cc_mutex_unlock(&r->mu);
    return rc;
}
