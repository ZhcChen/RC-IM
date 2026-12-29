#include "jsonl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 文档内存：链式大块，节点与字符串都从这里分配 */
typedef struct blk { struct blk *next; size_t used, cap; } blk;
struct jl_doc { blk *head; jl_val *root; };

static void *doc_alloc(jl_doc *d, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (!d->head || d->head->used + n > d->head->cap) {
        size_t cap = n > 16384 ? n : 16384;
        blk *b = malloc(sizeof(blk) + cap);
        if (!b) return NULL;
        b->next = d->head;
        b->used = 0;
        b->cap = cap;
        d->head = b;
    }
    void *p = (char *)(d->head + 1) + d->head->used;
    d->head->used += n;
    memset(p, 0, n);
    return p;
}

typedef struct {
    jl_doc *d;
    const char *s, *end;
    const char *base;
    char *err;
    size_t err_cap;
    int depth;
} P;

static bool fail(P *p, const char *why) {
    if (p->err && p->err_cap) snprintf(p->err, p->err_cap, "第 %ld 字节：%s", (long)(p->s - p->base), why);
    return false;
}

static void ws(P *p) {
    while (p->s < p->end && (*p->s == ' ' || *p->s == '\t' || *p->s == '\n' || *p->s == '\r')) p->s++;
}

static int hex4(const char *s) {
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return -1;
    }
    return v;
}

static size_t put_utf8(char *o, unsigned cp) {
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | cp >> 6); o[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | cp >> 12); o[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | cp >> 18); o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static bool parse_string(P *p, const char **out) {
    p->s++; /* " */
    const char *start = p->s;
    while (p->s < p->end && *p->s != '"') {
        if (*p->s == '\\') p->s++;
        p->s++;
    }
    if (p->s >= p->end) return fail(p, "字符串没有结束");
    char *o = doc_alloc(p->d, (size_t)(p->s - start) + 1);
    if (!o) return fail(p, "内存不足");
    size_t n = 0;
    for (const char *q = start; q < p->s; q++) {
        if (*q != '\\') { o[n++] = *q; continue; }
        q++;
        switch (*q) {
        case '"': o[n++] = '"'; break;
        case '\\': o[n++] = '\\'; break;
        case '/': o[n++] = '/'; break;
        case 'b': o[n++] = '\b'; break;
        case 'f': o[n++] = '\f'; break;
        case 'n': o[n++] = '\n'; break;
        case 'r': o[n++] = '\r'; break;
        case 't': o[n++] = '\t'; break;
        case 'u': {
            if (p->s - q < 5) return fail(p, "\\u 转义不完整");
            int cp = hex4(q + 1);
            if (cp < 0) return fail(p, "\\u 转义不合法");
            q += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && p->s - q >= 7 && q[1] == '\\' && q[2] == 'u') {
                int lo = hex4(q + 3);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    q += 6;
                }
            }
            n += put_utf8(o + n, (unsigned)cp);
            break;
        }
        default: return fail(p, "未知转义");
        }
    }
    o[n] = 0;
    *out = o;
    p->s++;
    return true;
}

static bool parse_value(P *p, jl_val **out);

typedef struct { jl_val **v; const char **k; size_t n, cap; } vec;
static bool vec_push(vec *a, jl_val *v, const char *k) {
    if (a->n == a->cap) {
        size_t cap = a->cap ? a->cap * 2 : 8;
        jl_val **nv = realloc(a->v, cap * sizeof *nv);
        if (!nv) return false;
        a->v = nv;
        const char **nk = realloc(a->k, cap * sizeof *nk);
        if (!nk) return false;
        a->k = nk;
        a->cap = cap;
    }
    a->v[a->n] = v;
    a->k[a->n] = k;
    a->n++;
    return true;
}

static bool finish_vec(P *p, jl_val *v, vec *a, bool keys) {
    v->len = a->n;
    v->items = doc_alloc(p->d, (a->n ? a->n : 1) * sizeof(jl_val *));
    if (keys) v->keys = doc_alloc(p->d, (a->n ? a->n : 1) * sizeof(char *));
    bool ok = v->items && (!keys || v->keys);
    if (ok && a->n) {
        memcpy(v->items, a->v, a->n * sizeof(jl_val *));
        if (keys) memcpy(v->keys, a->k, a->n * sizeof(char *));
    }
    free(a->v);
    free(a->k);
    return ok ? true : fail(p, "内存不足");
}

static bool parse_container(P *p, jl_val *v, bool obj) {
    if (++p->depth > 64) return fail(p, "嵌套过深");
    p->s++;
    vec a = { 0 };
    ws(p);
    char close = obj ? '}' : ']';
    if (p->s < p->end && *p->s == close) {
        p->s++;
        p->depth--;
        return finish_vec(p, v, &a, obj);
    }
    for (;;) {
        ws(p);
        const char *key = NULL;
        if (obj) {
            if (p->s >= p->end || *p->s != '"') { free(a.v); free(a.k); return fail(p, "对象键必须是字符串"); }
            if (!parse_string(p, &key)) { free(a.v); free(a.k); return false; }
            ws(p);
            if (p->s >= p->end || *p->s != ':') { free(a.v); free(a.k); return fail(p, "缺少冒号"); }
            p->s++;
        }
        jl_val *item;
        if (!parse_value(p, &item) || !vec_push(&a, item, key)) { free(a.v); free(a.k); return false; }
        ws(p);
        if (p->s < p->end && *p->s == ',') { p->s++; continue; }
        if (p->s < p->end && *p->s == close) { p->s++; break; }
        free(a.v);
        free(a.k);
        return fail(p, obj ? "对象缺少 , 或 }" : "数组缺少 , 或 ]");
    }
    p->depth--;
    return finish_vec(p, v, &a, obj);
}

static bool lit(P *p, const char *w) {
    size_t n = strlen(w);
    if ((size_t)(p->end - p->s) < n || memcmp(p->s, w, n) != 0) return false;
    p->s += n;
    return true;
}

static bool parse_value(P *p, jl_val **out) {
    ws(p);
    if (p->s >= p->end) return fail(p, "意外结束");
    jl_val *v = doc_alloc(p->d, sizeof *v);
    if (!v) return fail(p, "内存不足");
    *out = v;
    char c = *p->s;
    if (c == '{') { v->type = JL_OBJ; return parse_container(p, v, true); }
    if (c == '[') { v->type = JL_ARR; return parse_container(p, v, false); }
    if (c == '"') { v->type = JL_STR; return parse_string(p, &v->str); }
    if (lit(p, "true")) { v->type = JL_BOOL; v->b = true; return true; }
    if (lit(p, "false")) { v->type = JL_BOOL; return true; }
    if (lit(p, "null")) { v->type = JL_NULL; return true; }
    if (c == '-' || (c >= '0' && c <= '9')) {
        char buf[64];
        size_t n = 0;
        while (p->s < p->end && n < sizeof buf - 1 && strchr("+-.eE0123456789", *p->s)) buf[n++] = *p->s++;
        buf[n] = 0;
        char *e;
        v->type = JL_NUM;
        v->num = strtod(buf, &e);
        if (*e) return fail(p, "数字不合法");
        return true;
    }
    return fail(p, "不认识的值");
}

jl_doc *jl_parse(const char *text, size_t len, char *err, size_t err_cap) {
    jl_doc *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    P p = { d, text, text + len, text, err, err_cap, 0 };
    if (len >= 3 && memcmp(text, "\xEF\xBB\xBF", 3) == 0) p.s += 3;
    if (!parse_value(&p, &d->root)) { jl_free(d); return NULL; }
    ws(&p);
    if (p.s != p.end) { fail(&p, "结尾有多余内容"); jl_free(d); return NULL; }
    return d;
}

jl_doc *jl_parse_file(const char *path, char *err, size_t err_cap) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err && err_cap) snprintf(err, err_cap, "打不开 %s", path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = n >= 0 ? malloc((size_t)n + 1) : NULL;
    size_t got = buf ? fread(buf, 1, (size_t)n, f) : 0;
    fclose(f);
    if (!buf || got != (size_t)n) {
        free(buf);
        if (err && err_cap) snprintf(err, err_cap, "读取 %s 失败", path);
        return NULL;
    }
    jl_doc *d = jl_parse(buf, got, err, err_cap);
    free(buf);
    return d;
}

const jl_val *jl_root(const jl_doc *d) { return d ? d->root : NULL; }

void jl_free(jl_doc *d) {
    if (!d) return;
    for (blk *b = d->head; b;) {
        blk *n = b->next;
        free(b);
        b = n;
    }
    free(d);
}

const jl_val *jl_get(const jl_val *o, const char *key) {
    if (!o || o->type != JL_OBJ) return NULL;
    for (size_t i = 0; i < o->len; i++)
        if (strcmp(o->keys[i], key) == 0) return o->items[i];
    return NULL;
}
const jl_val *jl_at(const jl_val *a, size_t i) { return a && a->type == JL_ARR && i < a->len ? a->items[i] : NULL; }
size_t jl_count(const jl_val *a) { return a && a->type == JL_ARR ? a->len : 0; }
const char *jl_str(const jl_val *o, const char *key) {
    const jl_val *v = jl_get(o, key);
    return v && v->type == JL_STR ? v->str : NULL;
}
double jl_num(const jl_val *o, const char *key, double def) {
    const jl_val *v = jl_get(o, key);
    return v && v->type == JL_NUM ? v->num : def;
}
bool jl_bool(const jl_val *o, const char *key, bool def) {
    const jl_val *v = jl_get(o, key);
    return v && v->type == JL_BOOL ? v->b : def;
}
