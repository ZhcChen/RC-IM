/* 本文件用到 POSIX 2008 的 newlocale/uselocale（glibc 需要特性宏；macOS 在 xlocale.h） */
#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "json.h"

#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arena.h"
#include "utf8.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#ifdef __APPLE__
#include <xlocale.h>
#endif
#endif

/* 24 字节（64 位）：最坏输入 [0,0,0,…] 每 2 字节一个节点，加上父节点的 kids 指针，约为输入的 16 倍 */
struct cj_val {
    uint8_t type;   /* cj_type */
    bool is_int;
    bool b;
    size_t len;     /* 字符串字节数 / 数组元素数 / 对象键值对数 */
    union {
        int64_t i;      /* is_int */
        double d;       /* 实数 */
        const char *s;  /* 字符串 */
        cj_val **kids;  /* 数组：len 个；对象：2*len 个，键值交替 */
    } u;
};

struct cj_doc {
    cc_arena *a;
    cj_val *root;
};

/* ---------------------------------------------------------------- 与区域设置无关的浮点转换
 * 用显式的 "C" 区域对象做转换，完全不读进程全局区域设置（别的线程调 setlocale 也不受影响）。
 * POSIX：uselocale 只切换当前线程；Windows：_strtod_l / _snprintf_l。 */

#ifdef _WIN32
static _locale_t g_c_locale;
static INIT_ONCE g_locale_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK init_c_locale(PINIT_ONCE o, PVOID p, PVOID *ctx) {
    (void)o; (void)p; (void)ctx;
    g_c_locale = _create_locale(LC_NUMERIC, "C");
    return TRUE;
}
static _locale_t c_locale(void) {
    InitOnceExecuteOnce(&g_locale_once, init_c_locale, NULL, NULL);
    return g_c_locale;
}
static double c_strtod(const char *s) {
    _locale_t l = c_locale();
    return l ? _strtod_l(s, NULL, l) : strtod(s, NULL);
}
static void c_format(char *out, size_t cap, int prec, double v) {
    _locale_t l = c_locale();
    if (l) _snprintf_l(out, cap, "%.*g", l, prec, v);
    else snprintf(out, cap, "%.*g", prec, v);
    out[cap - 1] = 0;
}
#else
static locale_t g_c_locale;
static pthread_once_t g_locale_once = PTHREAD_ONCE_INIT;
static void init_c_locale(void) { g_c_locale = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0); }
static double c_strtod(const char *s) {
    pthread_once(&g_locale_once, init_c_locale);
    locale_t old = g_c_locale ? uselocale(g_c_locale) : (locale_t)0;
    double d = strtod(s, NULL);
    if (old) uselocale(old);
    return d;
}
static void c_format(char *out, size_t cap, int prec, double v) {
    pthread_once(&g_locale_once, init_c_locale);
    locale_t old = g_c_locale ? uselocale(g_c_locale) : (locale_t)0;
    snprintf(out, cap, "%.*g", prec, v);
    if (old) uselocale(old);
}
#endif

/* s[0..n) 是合法的 JSON 数字文本（只含 ASCII） */
static double parse_double(const char *s, size_t n) {
    char small[96];
    char *buf = n < sizeof small ? small : malloc(n + 1);
    if (!buf) return NAN;
    memcpy(buf, s, n);
    buf[n] = 0;
    double d = c_strtod(buf);
    if (buf != small) free(buf);
    return d;
}

/* 最短往返的 %g 文本（v 必须有限）；没有小数点与指数时补 ".0"，保证读回仍是实数。返回长度 */
static size_t format_double(double v, char out[48]) {
    size_t n = 0;
    for (int prec = 15; prec <= 17; prec++) {
        c_format(out, 44, prec, v);
        n = strlen(out);
        if (parse_double(out, n) == v) break;
    }
    if (!strpbrk(out, ".eE")) {
        memcpy(out + n, ".0", 3);
        n += 2;
    }
    return n;
}

/* ---------------------------------------------------------------- 解析 */

typedef struct {
    const char *p, *end, *start;
    cc_arena *a;
    cj_val **stack;
    size_t sp, cap;
    int depth;
    cj_err *err;
    bool failed;
} parser;

const char cj_err_nomem[] = "内存不足";

static void fail(parser *ps, const char *msg) {
    if (ps->failed) return;
    ps->failed = true;
    if (ps->err) {
        ps->err->pos = (size_t)(ps->p - ps->start);
        ps->err->msg = msg;
    }
}

static void skip_ws(parser *ps) {
    while (ps->p < ps->end && (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r')) ps->p++;
}

static bool push(parser *ps, cj_val *v) {
    if (ps->sp == ps->cap) {
        size_t cap = ps->cap ? ps->cap * 2 : 64;
        cj_val **q = cap < SIZE_MAX / 2 / sizeof *q ? realloc(ps->stack, cap * sizeof *q) : NULL;
        if (!q) {
            fail(ps, cj_err_nomem);
            return false;
        }
        ps->stack = q;
        ps->cap = cap;
    }
    ps->stack[ps->sp++] = v;
    return true;
}

static cj_val *new_val(parser *ps, cj_type t) {
    cj_val *v = cc_arena_alloc(ps->a, sizeof *v);
    if (!v) {
        fail(ps, cj_err_nomem);
        return NULL;
    }
    v->type = (uint8_t)t;
    return v;
}

static int hex4(const char *p) {
    int v = 0;
    for (int k = 0; k < 4; k++) {
        char c = p[k];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return -1;
    }
    return v;
}

static size_t put_utf8(char *o, uint32_t cp) {
    if (cp < 0x80) {
        o[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        o[0] = (char)(0xC0 | cp >> 6);
        o[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | cp >> 12);
        o[1] = (char)(0x80 | (cp >> 6 & 0x3F));
        o[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | cp >> 18);
    o[1] = (char)(0x80 | (cp >> 12 & 0x3F));
    o[2] = (char)(0x80 | (cp >> 6 & 0x3F));
    o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* 调用时 *p == '"' */
static cj_val *parse_string(parser *ps) {
    const char *q = ++ps->p;
    /* 第一遍：找结束引号（转义只会让解码结果变短，原始长度即上界） */
    while (q < ps->end && *q != '"') {
        if (*q == '\\' && ++q >= ps->end) break; /* 末尾的反斜杠：不越过 end */
        q++;
    }
    if (q >= ps->end) {
        fail(ps, "字符串没有结束");
        return NULL;
    }
    size_t raw = (size_t)(q - ps->p);
    char *out = cc_arena_alloc(ps->a, raw + 1);
    if (!out) {
        fail(ps, cj_err_nomem);
        return NULL;
    }
    size_t o = 0;
    while (ps->p < q) {
        const char *run = ps->p;
        while (ps->p < q && *ps->p != '\\' && (unsigned char)*ps->p >= 0x20) ps->p++;
        if (ps->p > run) {
            size_t n = (size_t)(ps->p - run);
            /* 一段普通字节只会在 ASCII 的 '\\'、'"' 或控制字符处断开，不会切断多字节字符，可分段校验 */
            if (!cc_utf8_valid((const uint8_t *)run, n)) {
                ps->p = run;
                fail(ps, "字符串不是合法 UTF-8");
                return NULL;
            }
            memcpy(out + o, run, n);
            o += n;
        }
        if (ps->p >= q) break;
        if ((unsigned char)*ps->p < 0x20) {
            fail(ps, "字符串中有未转义的控制字符");
            return NULL;
        }
        /* 转义 */
        char c = ps->p[1];
        ps->p += 2;
        switch (c) {
        case '"': out[o++] = '"'; break;
        case '\\': out[o++] = '\\'; break;
        case '/': out[o++] = '/'; break;
        case 'b': out[o++] = '\b'; break;
        case 'f': out[o++] = '\f'; break;
        case 'n': out[o++] = '\n'; break;
        case 'r': out[o++] = '\r'; break;
        case 't': out[o++] = '\t'; break;
        case 'u': {
            int h = q - ps->p >= 4 ? hex4(ps->p) : -1;
            if (h < 0) {
                fail(ps, "\\u 转义格式错误");
                return NULL;
            }
            ps->p += 4;
            uint32_t cp = (uint32_t)h;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                int lo = q - ps->p >= 6 && ps->p[0] == '\\' && ps->p[1] == 'u' ? hex4(ps->p + 2) : -1;
                if (lo < 0xDC00 || lo > 0xDFFF) {
                    fail(ps, "孤立的 UTF-16 高位代理项");
                    return NULL;
                }
                ps->p += 6;
                cp = 0x10000 + ((cp - 0xD800) << 10) + ((uint32_t)lo - 0xDC00);
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                fail(ps, "孤立的 UTF-16 低位代理项");
                return NULL;
            }
            o += put_utf8(out + o, cp);
            break;
        }
        default:
            ps->p -= 2;
            fail(ps, "未知的转义");
            return NULL;
        }
    }
    ps->p = q + 1;
    out[o] = 0;
    cj_val *v = new_val(ps, CJ_STR);
    if (!v) return NULL;
    v->u.s = out;
    v->len = o;
    return v;
}

static cj_val *parse_number(parser *ps) {
    const char *s = ps->p;
    const char *p = s;
    bool neg = false, integral = true;
    if (p < ps->end && *p == '-') {
        neg = true;
        p++;
    }
    if (p >= ps->end) goto bad;
    if (*p == '0') {
        p++;
    } else if (*p >= '1' && *p <= '9') {
        while (p < ps->end && *p >= '0' && *p <= '9') p++;
    } else {
        goto bad;
    }
    if (p < ps->end && *p == '.') {
        integral = false;
        p++;
        if (p >= ps->end || *p < '0' || *p > '9') goto bad;
        while (p < ps->end && *p >= '0' && *p <= '9') p++;
    }
    if (p < ps->end && (*p == 'e' || *p == 'E')) {
        integral = false;
        p++;
        if (p < ps->end && (*p == '+' || *p == '-')) p++;
        if (p >= ps->end || *p < '0' || *p > '9') goto bad;
        while (p < ps->end && *p >= '0' && *p <= '9') p++;
    }
    cj_val *v = new_val(ps, CJ_NUM);
    if (!v) return NULL;
    if (integral) {
        /* 按负数累加，INT64_MIN 也能表示 */
        int64_t acc = 0;
        bool overflow = false;
        for (const char *d = s + (neg ? 1 : 0); d < p; d++) {
            int digit = *d - '0';
            if (acc < (INT64_MIN + digit) / 10) {
                overflow = true;
                break;
            }
            acc = acc * 10 - digit;
        }
        if (!overflow && !neg && acc == INT64_MIN) overflow = true;
        if (!overflow) {
            v->is_int = true;
            v->u.i = neg ? acc : -acc;
            ps->p = p;
            return v;
        }
    }
    v->u.d = parse_double(s, (size_t)(p - s));
    if (!isfinite(v->u.d)) {
        fail(ps, "数字超出范围"); /* 例如 1e400：拒绝，不悄悄变成无穷大 */
        return NULL;
    }
    ps->p = p;
    return v;
bad:
    ps->p = p;
    fail(ps, "数字格式错误");
    return NULL;
}

static bool literal(parser *ps, const char *word) {
    size_t n = strlen(word);
    if ((size_t)(ps->end - ps->p) < n || memcmp(ps->p, word, n) != 0) {
        fail(ps, "无法识别的值");
        return false;
    }
    ps->p += n;
    return true;
}

static cj_val *parse_value(parser *ps);

static cj_val *finish_container(parser *ps, cj_type t, size_t base) {
    size_t n = ps->sp - base;
    cj_val *v = new_val(ps, t);
    if (!v) return NULL;
    if (n) {
        v->u.kids = cc_arena_alloc(ps->a, n * sizeof *v->u.kids);
        if (!v->u.kids) {
            fail(ps, cj_err_nomem);
            return NULL;
        }
        memcpy(v->u.kids, ps->stack + base, n * sizeof *v->u.kids);
    }
    v->len = t == CJ_OBJ ? n / 2 : n;
    ps->sp = base;
    return v;
}

static cj_val *parse_container(parser *ps, bool obj) {
    if (++ps->depth > CJ_MAX_DEPTH) {
        fail(ps, "嵌套过深");
        return NULL;
    }
    ps->p++; /* '{' 或 '[' */
    size_t base = ps->sp;
    char close = obj ? '}' : ']';
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == close) {
        ps->p++;
        ps->depth--;
        return finish_container(ps, obj ? CJ_OBJ : CJ_ARR, base);
    }
    for (;;) {
        skip_ws(ps);
        if (obj) {
            if (ps->p >= ps->end || *ps->p != '"') {
                fail(ps, "对象的键必须是字符串");
                return NULL;
            }
            cj_val *k = parse_string(ps);
            if (!k || !push(ps, k)) return NULL;
            skip_ws(ps);
            if (ps->p >= ps->end || *ps->p != ':') {
                fail(ps, "缺少冒号");
                return NULL;
            }
            ps->p++;
        }
        cj_val *v = parse_value(ps);
        if (!v || !push(ps, v)) return NULL;
        skip_ws(ps);
        if (ps->p < ps->end && *ps->p == ',') {
            ps->p++;
            continue;
        }
        if (ps->p < ps->end && *ps->p == close) {
            ps->p++;
            break;
        }
        fail(ps, obj ? "对象缺少逗号或右花括号" : "数组缺少逗号或右方括号");
        return NULL;
    }
    ps->depth--;
    return finish_container(ps, obj ? CJ_OBJ : CJ_ARR, base);
}

static cj_val *parse_value(parser *ps) {
    skip_ws(ps);
    if (ps->p >= ps->end) {
        fail(ps, "意外的结尾");
        return NULL;
    }
    cj_val *v;
    switch (*ps->p) {
    case '{': return parse_container(ps, true);
    case '[': return parse_container(ps, false);
    case '"': return parse_string(ps);
    case 't':
        if (!literal(ps, "true") || !(v = new_val(ps, CJ_BOOL))) return NULL;
        v->b = true;
        return v;
    case 'f':
        if (!literal(ps, "false") || !(v = new_val(ps, CJ_BOOL))) return NULL;
        return v;
    case 'n':
        if (!literal(ps, "null")) return NULL;
        return new_val(ps, CJ_NULL);
    default:
        if (*ps->p == '-' || (*ps->p >= '0' && *ps->p <= '9')) return parse_number(ps);
        fail(ps, "无法识别的值");
        return NULL;
    }
}

cj_doc *cj_read(const char *s, size_t len, cj_err *err) {
    if (err) {
        err->pos = 0;
        err->msg = NULL;
    }
    if (!s) {
        if (err) err->msg = "输入为空";
        return NULL;
    }
    cj_doc *d = calloc(1, sizeof *d);
    cc_arena *a = cc_arena_new();
    if (!d || !a) {
        free(d);
        cc_arena_free(a);
        if (err) err->msg = cj_err_nomem;
        return NULL;
    }
    parser ps = { s, s + len, s, a, NULL, 0, 0, 0, err, false };
    cj_val *root = parse_value(&ps);
    if (root) {
        skip_ws(&ps);
        if (ps.p != ps.end) fail(&ps, "值之后有多余内容");
    }
    free(ps.stack);
    if (!root || ps.failed) {
        cc_arena_free(a);
        free(d);
        return NULL;
    }
    d->a = a;
    d->root = root;
    return d;
}

cj_doc *cj_read_file(const char *path, cj_err *err) {
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f) {
        if (err) {
            err->pos = 0;
            err->msg = "无法读取文件";
        }
        return NULL;
    }
    char *buf = NULL;
    size_t len = 0, cap = 0;
    for (;;) {
        if (len == cap) {
            size_t nc = cap ? cap * 2 : 65536;
            char *q = nc > cap ? realloc(buf, nc) : NULL;
            if (!q) {
                free(buf);
                fclose(f);
                if (err) {
                    err->pos = 0;
                    err->msg = cj_err_nomem;
                }
                return NULL;
            }
            buf = q;
            cap = nc;
        }
        size_t r = fread(buf + len, 1, cap - len, f);
        len += r;
        if (r == 0) break;
    }
    bool io_error = ferror(f) != 0;
    fclose(f);
    if (io_error) {
        free(buf);
        if (err) {
            err->pos = 0;
            err->msg = "无法读取文件";
        }
        return NULL;
    }
    cj_doc *d = cj_read(buf, len, err);
    free(buf);
    return d;
}

void cj_doc_free(cj_doc *d) {
    if (!d) return;
    cc_arena_free(d->a);
    free(d);
}

cj_val *cj_doc_get_root(const cj_doc *d) { return d ? d->root : NULL; }

/* ---------------------------------------------------------------- 读取 */

cj_type cj_get_type(const cj_val *v) { return v ? (cj_type)v->type : CJ_NONE; }
bool cj_is_null(const cj_val *v) { return v && v->type == CJ_NULL; }
bool cj_is_bool(const cj_val *v) { return v && v->type == CJ_BOOL; }
bool cj_is_num(const cj_val *v) { return v && v->type == CJ_NUM; }
bool cj_is_int(const cj_val *v) { return v && v->type == CJ_NUM && v->is_int; }
bool cj_is_real(const cj_val *v) { return v && v->type == CJ_NUM && !v->is_int; }
bool cj_is_str(const cj_val *v) { return v && v->type == CJ_STR; }
bool cj_is_arr(const cj_val *v) { return v && v->type == CJ_ARR; }
bool cj_is_obj(const cj_val *v) { return v && v->type == CJ_OBJ; }

bool cj_get_bool(const cj_val *v) { return v && v->type == CJ_BOOL && v->b; }
int64_t cj_get_sint(const cj_val *v) {
    if (!v || v->type != CJ_NUM) return 0;
    if (v->is_int) return v->u.i;
    /* 实数截断；超出 int64 时饱和（2^63 可精确表示为 double） */
    if (v->u.d >= 9223372036854775808.0) return INT64_MAX;
    if (v->u.d < -9223372036854775808.0) return INT64_MIN;
    return (int64_t)v->u.d;
}
double cj_get_num(const cj_val *v) {
    if (!v || v->type != CJ_NUM) return 0;
    return v->is_int ? (double)v->u.i : v->u.d;
}
const char *cj_get_str(const cj_val *v) { return v && v->type == CJ_STR ? v->u.s : NULL; }
size_t cj_get_len(const cj_val *v) { return v && (v->type == CJ_STR || v->type == CJ_ARR || v->type == CJ_OBJ) ? v->len : 0; }

size_t cj_arr_size(const cj_val *v) { return v && v->type == CJ_ARR ? v->len : 0; }
cj_val *cj_arr_get(const cj_val *v, size_t i) { return v && v->type == CJ_ARR && i < v->len ? v->u.kids[i] : NULL; }

cj_val *cj_obj_get(const cj_val *v, const char *key) {
    if (!v || v->type != CJ_OBJ || !key) return NULL;
    size_t kl = strlen(key);
    for (size_t i = 0; i < v->len; i++) {
        const cj_val *k = v->u.kids[2 * i];
        if (k->len == kl && memcmp(k->u.s, key, kl) == 0) return v->u.kids[2 * i + 1];
    }
    return NULL;
}

size_t cj_obj_size(const cj_val *v) { return v && v->type == CJ_OBJ ? v->len : 0; }
cj_val *cj_obj_key_at(const cj_val *v, size_t i) { return v && v->type == CJ_OBJ && i < v->len ? v->u.kids[2 * i] : NULL; }
cj_val *cj_obj_val_at(const cj_val *v, size_t i) { return v && v->type == CJ_OBJ && i < v->len ? v->u.kids[2 * i + 1] : NULL; }

/* ---------------------------------------------------------------- 写出 */

enum { W_OBJ = 1, W_HAS = 2, W_KEY = 4 };

static void put(cj_writer *w, const char *s, size_t n) {
    if (w->failed) return;
    if (n > SIZE_MAX - w->len - 1) {
        w->failed = true;
        return;
    }
    if (w->len + n + 1 > w->cap) {
        size_t cap = w->cap ? w->cap : 256;
        while (cap < w->len + n + 1) cap = cap <= SIZE_MAX / 2 ? cap * 2 : w->len + n + 1;
        char *q = realloc(w->buf, cap);
        if (!q) {
            w->failed = true;
            return;
        }
        w->buf = q;
        w->cap = cap;
    }
    memcpy(w->buf + w->len, s, n);
    w->len += n;
}

void cj_w_init(cj_writer *w) { memset(w, 0, sizeof *w); }

/* 写一个值之前：处理逗号并检查位置是否允许写值 */
static bool begin_value(cj_writer *w) {
    if (w->failed) return false;
    if (w->depth == 0) {
        if (w->len) w->failed = true; /* 根只能有一个值 */
        return !w->failed;
    }
    uint8_t *top = &w->stack[w->depth - 1];
    if (*top & W_OBJ) {
        if (!(*top & W_KEY)) {
            w->failed = true; /* 对象里必须先写键 */
            return false;
        }
        *top &= (uint8_t)~W_KEY;
    } else {
        if (*top & W_HAS) put(w, ",", 1);
        *top |= W_HAS;
    }
    return !w->failed;
}

static void write_escaped(cj_writer *w, const char *s, size_t n) {
    static const char hexd[] = "0123456789abcdef";
    put(w, "\"", 1);
    size_t i = 0;
    while (i < n && !w->failed) {
        size_t run = i;
        while (i < n) {
            unsigned char c = (unsigned char)s[i];
            if (c < 0x20 || c == '"' || c == '\\' || c >= 0x80) break;
            i++;
        }
        put(w, s + run, i - run);
        if (i >= n) break;
        unsigned char c = (unsigned char)s[i];
        if (c >= 0x80) {
            size_t l = cc_utf8_seq_len((const uint8_t *)s + i, n - i);
            if (l) {
                put(w, s + i, l);
                i += l;
            } else {
                put(w, "\xEF\xBF\xBD", 3); /* U+FFFD */
                i++;
            }
            continue;
        }
        char esc[7] = { '\\', 0 };
        size_t el = 2;
        switch (c) {
        case '"': esc[1] = '"'; break;
        case '\\': esc[1] = '\\'; break;
        case '\b': esc[1] = 'b'; break;
        case '\f': esc[1] = 'f'; break;
        case '\n': esc[1] = 'n'; break;
        case '\r': esc[1] = 'r'; break;
        case '\t': esc[1] = 't'; break;
        default:
            esc[1] = 'u';
            esc[2] = '0';
            esc[3] = '0';
            esc[4] = hexd[c >> 4];
            esc[5] = hexd[c & 15];
            el = 6;
        }
        put(w, esc, el);
        i++;
    }
    put(w, "\"", 1);
}

static void open_container(cj_writer *w, bool obj) {
    if (!begin_value(w)) return;
    if (w->depth >= CJ_MAX_DEPTH) {
        w->failed = true;
        return;
    }
    w->stack[w->depth++] = obj ? W_OBJ : 0;
    put(w, obj ? "{" : "[", 1);
}

static void close_container(cj_writer *w, bool obj) {
    if (w->failed) return;
    if (w->depth == 0) {
        w->failed = true;
        return;
    }
    uint8_t top = w->stack[w->depth - 1];
    if (((top & W_OBJ) != 0) != obj || (top & W_KEY)) {
        w->failed = true; /* 类型不配对，或写了键却没写值 */
        return;
    }
    w->depth--;
    put(w, obj ? "}" : "]", 1);
}

void cj_w_obj_begin(cj_writer *w) { open_container(w, true); }
void cj_w_obj_end(cj_writer *w) { close_container(w, true); }
void cj_w_arr_begin(cj_writer *w) { open_container(w, false); }
void cj_w_arr_end(cj_writer *w) { close_container(w, false); }

void cj_w_key(cj_writer *w, const char *key) {
    if (w->failed) return;
    if (w->depth == 0 || !key) {
        w->failed = true;
        return;
    }
    uint8_t *top = &w->stack[w->depth - 1];
    if (!(*top & W_OBJ) || (*top & W_KEY)) {
        w->failed = true;
        return;
    }
    if (*top & W_HAS) put(w, ",", 1);
    *top |= W_HAS | W_KEY;
    write_escaped(w, key, strlen(key));
    put(w, ":", 1);
}

void cj_w_strn(cj_writer *w, const char *s, size_t n) {
    if (!begin_value(w)) return;
    if (!s) {
        put(w, "null", 4);
        return;
    }
    write_escaped(w, s, n);
}

void cj_w_str(cj_writer *w, const char *s) { cj_w_strn(w, s, s ? strlen(s) : 0); }

void cj_w_int(cj_writer *w, int64_t v) {
    if (!begin_value(w)) return;
    char b[24];
    int n = snprintf(b, sizeof b, "%lld", (long long)v);
    put(w, b, (size_t)n);
}

void cj_w_uint(cj_writer *w, uint64_t v) {
    if (!begin_value(w)) return;
    char b[24];
    int n = snprintf(b, sizeof b, "%llu", (unsigned long long)v);
    put(w, b, (size_t)n);
}

void cj_w_real(cj_writer *w, double v) {
    if (!begin_value(w)) return;
    if (!isfinite(v)) {
        put(w, "null", 4);
        return;
    }
    char b[48];
    put(w, b, format_double(v, b));
}

void cj_w_bool(cj_writer *w, bool v) {
    if (!begin_value(w)) return;
    put(w, v ? "true" : "false", v ? 4 : 5);
}

void cj_w_null(cj_writer *w) {
    if (!begin_value(w)) return;
    put(w, "null", 4);
}

void cj_w_raw(cj_writer *w, const char *json, size_t n) {
    if (!begin_value(w)) return;
    if (!json || !n) {
        w->failed = true;
        return;
    }
    put(w, json, n);
}

static void write_val(cj_writer *w, const cj_val *v, int depth) {
    if (w->failed) return;
    if (!v || depth > CJ_MAX_DEPTH) {
        w->failed = true;
        return;
    }
    switch (v->type) {
    case CJ_NULL: cj_w_null(w); break;
    case CJ_BOOL: cj_w_bool(w, v->b); break;
    case CJ_NUM:
        if (v->is_int) cj_w_int(w, v->u.i);
        else cj_w_real(w, v->u.d);
        break;
    case CJ_STR: cj_w_strn(w, v->u.s, v->len); break;
    case CJ_ARR:
        cj_w_arr_begin(w);
        for (size_t i = 0; i < v->len; i++) write_val(w, v->u.kids[i], depth + 1);
        cj_w_arr_end(w);
        break;
    case CJ_OBJ:
        cj_w_obj_begin(w);
        for (size_t i = 0; i < v->len && !w->failed; i++) {
            const cj_val *k = v->u.kids[2 * i];
            /* 键可能含 \u0000：不走 cj_w_key（按 C 字符串处理），直接写 */
            uint8_t *top = &w->stack[w->depth - 1];
            if (*top & W_HAS) put(w, ",", 1);
            *top |= W_HAS | W_KEY;
            write_escaped(w, k->u.s, k->len);
            put(w, ":", 1);
            write_val(w, v->u.kids[2 * i + 1], depth + 1);
        }
        cj_w_obj_end(w);
        break;
    default: w->failed = true;
    }
}

void cj_w_val(cj_writer *w, const cj_val *v) { write_val(w, v, 0); }

char *cj_w_finish(cj_writer *w, size_t *len) {
    if (len) *len = 0;
    if (w->failed || w->depth != 0 || w->len == 0) {
        cj_w_free(w);
        return NULL;
    }
    w->buf[w->len] = 0; /* put 总是预留了 1 字节 */
    char *out = w->buf;
    if (len) *len = w->len;
    w->buf = NULL;
    w->len = w->cap = 0;
    return out;
}

void cj_w_free(cj_writer *w) {
    free(w->buf);
    w->buf = NULL;
    w->len = w->cap = 0;
    w->depth = 0;
    w->failed = true;
}

char *cj_val_write(const cj_val *v, size_t *len) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_val(&w, v);
    return cj_w_finish(&w, len);
}
