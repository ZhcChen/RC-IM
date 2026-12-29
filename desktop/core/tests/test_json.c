/* 自写 JSON（src/json.c）：严格解析、写出器、往返与区域设置无关性。 */
#include <locale.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#include "../src/json.h"
#include "test.h"

static cj_doc *parse(const char *s) { return cj_read(s, strlen(s), NULL); }

static bool parses(const char *s, size_t n) {
    cj_doc *d = cj_read(s, n, NULL);
    cj_doc_free(d);
    return d != NULL;
}

/* 结构相等（对象按顺序比较键值） */
static bool deep_eq(const cj_val *a, const cj_val *b) {
    if (cj_get_type(a) != cj_get_type(b)) return false;
    switch (cj_get_type(a)) {
    case CJ_NULL: return true;
    case CJ_BOOL: return cj_get_bool(a) == cj_get_bool(b);
    case CJ_NUM:
        if (cj_is_int(a) != cj_is_int(b)) return false;
        return cj_is_int(a) ? cj_get_sint(a) == cj_get_sint(b) : cj_get_num(a) == cj_get_num(b);
    case CJ_STR: return cj_get_len(a) == cj_get_len(b) && memcmp(cj_get_str(a), cj_get_str(b), cj_get_len(a)) == 0;
    case CJ_ARR:
        if (cj_arr_size(a) != cj_arr_size(b)) return false;
        for (size_t i = 0; i < cj_arr_size(a); i++)
            if (!deep_eq(cj_arr_get(a, i), cj_arr_get(b, i))) return false;
        return true;
    case CJ_OBJ:
        if (cj_obj_size(a) != cj_obj_size(b)) return false;
        for (size_t i = 0; i < cj_obj_size(a); i++)
            if (!deep_eq(cj_obj_key_at(a, i), cj_obj_key_at(b, i)) || !deep_eq(cj_obj_val_at(a, i), cj_obj_val_at(b, i)))
                return false;
        return true;
    default: return false;
    }
}

void test_json_parse_valid(void) {
    cj_doc *d = parse(" { \"a\" : [1, -2, 3.5, -0.25e2, 1E3, true, false, null, \"x\"], \"b\": {}, \"c\": [] } ");
    CHECK(d != NULL);
    cj_val *r = cj_doc_get_root(d);
    cj_val *a = cj_obj_get(r, "a");
    CHECK_INT(cj_arr_size(a), 9);
    CHECK(cj_is_int(cj_arr_get(a, 0)) && cj_get_sint(cj_arr_get(a, 0)) == 1);
    CHECK_INT(cj_get_sint(cj_arr_get(a, 1)), -2);
    CHECK(cj_is_real(cj_arr_get(a, 2)) && cj_get_num(cj_arr_get(a, 2)) == 3.5);
    CHECK(cj_get_num(cj_arr_get(a, 3)) == -25.0);
    CHECK(cj_is_real(cj_arr_get(a, 4)) && cj_get_num(cj_arr_get(a, 4)) == 1000.0);
    CHECK(cj_get_bool(cj_arr_get(a, 5)) && cj_is_bool(cj_arr_get(a, 6)) && !cj_get_bool(cj_arr_get(a, 6)));
    CHECK(cj_is_null(cj_arr_get(a, 7)));
    CHECK_STR(cj_get_str(cj_arr_get(a, 8)), "x");
    CHECK(cj_is_obj(cj_obj_get(r, "b")) && cj_obj_size(cj_obj_get(r, "b")) == 0);
    CHECK(cj_is_arr(cj_obj_get(r, "c")) && cj_arr_size(cj_obj_get(r, "c")) == 0);
    CHECK(cj_obj_get(r, "missing") == NULL);
    CHECK(cj_arr_get(a, 9) == NULL);
    cj_doc_free(d);

    /* int64 边界无损；越界退为实数 */
    d = parse("[9223372036854775807, -9223372036854775808, 9223372036854775808, 123456789012345678]");
    r = cj_doc_get_root(d);
    CHECK(cj_is_int(cj_arr_get(r, 0)) && cj_get_sint(cj_arr_get(r, 0)) == INT64_MAX);
    CHECK(cj_is_int(cj_arr_get(r, 1)) && cj_get_sint(cj_arr_get(r, 1)) == INT64_MIN);
    CHECK(cj_is_real(cj_arr_get(r, 2)) && cj_get_num(cj_arr_get(r, 2)) == 9223372036854775808.0);
    CHECK_INT(cj_get_sint(cj_arr_get(r, 3)), 123456789012345678LL); /* 超过 double 精度的 ID 不丢位 */
    cj_doc_free(d);
    /* 远超 int64 的整数（循环内溢出检查）：退为实数且数值正确 */
    d = parse("[99999999999999999999, -9223372036854775809, 18446744073709551616]");
    r = cj_doc_get_root(d);
    CHECK(cj_is_real(cj_arr_get(r, 0)) && cj_get_num(cj_arr_get(r, 0)) == 1e20);
    CHECK(cj_is_real(cj_arr_get(r, 1)) && cj_get_num(cj_arr_get(r, 1)) == -9223372036854775808.0);
    CHECK(cj_is_real(cj_arr_get(r, 2)) && cj_get_num(cj_arr_get(r, 2)) == 18446744073709551616.0);
    /* 越界实数取整数：饱和，不是 0 */
    CHECK(cj_get_sint(cj_arr_get(r, 0)) == INT64_MAX);
    CHECK(cj_get_sint(cj_arr_get(r, 1)) == INT64_MIN);
    cj_doc_free(d);
    d = parse("[-1e30, 2.9, -2.9, 1e-300]");
    r = cj_doc_get_root(d);
    CHECK(cj_get_sint(cj_arr_get(r, 0)) == INT64_MIN);
    CHECK_INT(cj_get_sint(cj_arr_get(r, 1)), 2);
    CHECK_INT(cj_get_sint(cj_arr_get(r, 2)), -2);
    CHECK(cj_is_real(cj_arr_get(r, 3)) && cj_get_num(cj_arr_get(r, 3)) == 1e-300);
    cj_doc_free(d);

    /* 转义与 Unicode：代理对 → 4 字节 UTF-8；\u0000 保留真实长度；原始多字节字符原样 */
    d = parse("[\"\\\"\\\\\\/\\b\\f\\n\\r\\t\", \"\\u4f60\\u597d\", \"\\ud83d\\ude00\", \"a\\u0000b\", \"hola 你好 👋\"]");
    CHECK(d != NULL);
    r = cj_doc_get_root(d);
    CHECK_STR(cj_get_str(cj_arr_get(r, 0)), "\"\\/\b\f\n\r\t");
    CHECK_STR(cj_get_str(cj_arr_get(r, 1)), "你好");
    CHECK_STR(cj_get_str(cj_arr_get(r, 2)), "\xF0\x9F\x98\x80");
    CHECK_INT(cj_get_len(cj_arr_get(r, 3)), 3);
    CHECK(memcmp(cj_get_str(cj_arr_get(r, 3)), "a\0b", 3) == 0);
    CHECK_STR(cj_get_str(cj_arr_get(r, 4)), "hola 你好 👋");
    cj_doc_free(d);

    /* 重复键取第一个；根可以是标量 */
    d = parse("{\"k\":1,\"k\":2}");
    CHECK_INT(cj_get_sint(cj_obj_get(cj_doc_get_root(d), "k")), 1);
    cj_doc_free(d);
    d = parse("  \"only\"  ");
    CHECK_STR(cj_get_str(cj_doc_get_root(d)), "only");
    cj_doc_free(d);

    /* NULL 安全 */
    CHECK(cj_obj_get(NULL, "a") == NULL);
    CHECK(cj_get_str(NULL) == NULL && cj_get_sint(NULL) == 0 && !cj_is_obj(NULL) && cj_arr_size(NULL) == 0);
    CHECK(cj_doc_get_root(NULL) == NULL);
    cj_doc_free(NULL);
}

void test_json_parse_invalid(void) {
    static const char *bad[] = {
        "", "   ", "{", "}", "[", "[1,]", "{\"a\":1,}", "{\"a\" 1}", "{a:1}", "{\"a\":}", "[1 2]",
        "01", "-01", "1.", ".5", "+1", "1e", "1e+", "-", "- 1", "0x10", "1.5.2",
        "tru", "nul", "falsey", "NaN", "Infinity", "-Infinity", "'a'", "1e400", "[-1e400]",
        "\"abc", "\"\\x\"", "\"\\u12\"", "\"\\u12G4\"", "\"\x01\"", "\"a\nb\"",
        "\"\\ud800\"", "\"\\udc00\"", "\"\\ud800\\u0041\"", "\"\\ud800x\"",
        "\"\xC0\xAF\"", "\"\xED\xA0\x80\"", "\"\xF4\x90\x80\x80\"", "\"\xE4\xBD\"", "\"\xFF\"",
        "1 2", "[1] x", "{} {}", "\xEF\xBB\xBF{}", "/**/1", "[1]//", "nulll",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        bool ok = parses(bad[i], strlen(bad[i]));
        if (ok) fprintf(stderr, "  不应解析成功的输入 #%zu：%s\n", i, bad[i]);
        CHECK(!ok);
    }
    /* 文本中间的 NUL 字节不是合法字符 */
    CHECK(!parses("[1]\0", 4));
    CHECK(!parses("\"a\0b\"", 5));
    CHECK(cj_read(NULL, 0, NULL) == NULL);

    /* 出错位置与原因 */
    cj_err e;
    CHECK(cj_read("[1, 2, x]", 9, &e) == NULL);
    CHECK_INT(e.pos, 7);
    CHECK(e.msg != NULL);

    /* 深度上限：恰好 CJ_MAX_DEPTH 层可以，多一层失败 */
    char deep[CJ_MAX_DEPTH * 2 + 4];
    size_t n = 0;
    for (int i = 0; i < CJ_MAX_DEPTH; i++) deep[n++] = '[';
    for (int i = 0; i < CJ_MAX_DEPTH; i++) deep[n++] = ']';
    CHECK(parses(deep, n));
    n = 0;
    for (int i = 0; i <= CJ_MAX_DEPTH; i++) deep[n++] = '[';
    for (int i = 0; i <= CJ_MAX_DEPTH; i++) deep[n++] = ']';
    CHECK(!parses(deep, n));
}

static char *finish(cj_writer *w) { return cj_w_finish(w, NULL); }

void test_json_writer(void) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "s");
    cj_w_str(&w, "q\"b\\n\n\x01 你好");
    cj_w_key(&w, "n");
    cj_w_int(&w, INT64_MIN);
    cj_w_key(&w, "u");
    cj_w_uint(&w, UINT64_MAX);
    cj_w_key(&w, "r");
    cj_w_real(&w, 0.1);
    cj_w_key(&w, "nan");
    cj_w_real(&w, NAN);
    cj_w_key(&w, "a");
    cj_w_arr_begin(&w);
    cj_w_bool(&w, true);
    cj_w_null(&w);
    cj_w_str(&w, NULL);
    cj_w_raw(&w, "{\"x\":1}", 7);
    cj_w_arr_end(&w);
    cj_w_obj_end(&w);
    char *s = finish(&w);
    CHECK_STR(s, "{\"s\":\"q\\\"b\\\\n\\n\\u0001 你好\",\"n\":-9223372036854775808,\"u\":18446744073709551615,"
                 "\"r\":0.1,\"nan\":null,\"a\":[true,null,null,{\"x\":1}]}");
    free(s);

    /* 非法 UTF-8 字节替换为 U+FFFD，写出结果仍可被严格解析 */
    cj_w_init(&w);
    cj_w_strn(&w, "a\xFF" "b\xC0\xAF", 5);
    s = finish(&w);
    CHECK_STR(s, "\"a\xEF\xBF\xBD" "b\xEF\xBF\xBD\xEF\xBF\xBD\"");
    CHECK(s && parses(s, strlen(s)));
    free(s);

    /* 误用一律让 finish 返回 NULL */
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_int(&w, 1); /* 对象里没写键 */
    cj_w_obj_end(&w);
    CHECK(finish(&w) == NULL);
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    cj_w_key(&w, "k"); /* 数组里写键 */
    cj_w_arr_end(&w);
    CHECK(finish(&w) == NULL);
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_arr_end(&w); /* 不配对 */
    CHECK(finish(&w) == NULL);
    cj_w_init(&w);
    cj_w_obj_begin(&w); /* 未结束 */
    CHECK(finish(&w) == NULL);
    cj_w_init(&w);
    cj_w_int(&w, 1);
    cj_w_int(&w, 2); /* 两个根 */
    CHECK(finish(&w) == NULL);
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "k");
    cj_w_obj_end(&w); /* 键后没有值 */
    CHECK(finish(&w) == NULL);
    cj_w_init(&w);
    CHECK(finish(&w) == NULL); /* 空 */
}

void test_json_doubles_roundtrip(void) {
    const double vals[] = { 0.1, 1.0 / 3, 1e300, -1e-300, 123456789.125, 5e-324, 1.7976931348623157e308, -0.5, 2.5e15,
                            3.0, -0.0, 1e21, 100.0 };
    for (size_t i = 0; i < sizeof vals / sizeof vals[0]; i++) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_real(&w, vals[i]);
        char *s = finish(&w);
        cj_doc *d = s ? parse(s) : NULL;
        CHECK(d != NULL);
        CHECK(cj_get_num(cj_doc_get_root(d)) == vals[i]);
        CHECK(cj_is_real(cj_doc_get_root(d))); /* 实数写出后读回仍是实数 */
        CHECK(signbit(cj_get_num(cj_doc_get_root(d))) == signbit(vals[i]));
        cj_doc_free(d);
        free(s);
    }
    cj_writer w;
    cj_w_init(&w);
    cj_w_arr_begin(&w);
    cj_w_real(&w, 3.0);
    cj_w_real(&w, -0.0);
    cj_w_real(&w, 1e21);
    cj_w_arr_end(&w);
    char *s = finish(&w);
    CHECK_STR(s, "[3.0,-0.0,1e+21]");
    free(s);
}

/* 进程区域设置的小数点是逗号时（es、de、fr、ru 等），解析与写出不受影响 */
void test_json_locale_independent(void) {
    static const char *names[] = { "de_DE.UTF-8", "es_ES.UTF-8", "fr_FR.UTF-8", "de_DE", "German", "de-DE", NULL };
    const char *used = NULL;
    for (int i = 0; names[i] && !used; i++)
        if (setlocale(LC_NUMERIC, names[i])) used = names[i];
    if (!used) {
        printf("  （本机没有逗号小数点的区域设置，跳过）\n");
        return;
    }
    const struct lconv *lc = localeconv();
    CHECK_STR(lc->decimal_point, ","); /* 确认切换真的生效 */
    cj_doc *d = parse("[1.5, 2.25e1]");
    CHECK(d && cj_get_num(cj_arr_get(cj_doc_get_root(d), 0)) == 1.5);
    CHECK(d && cj_get_num(cj_arr_get(cj_doc_get_root(d), 1)) == 22.5);
    cj_doc_free(d);
    cj_writer w;
    cj_w_init(&w);
    cj_w_real(&w, 1.5);
    char *s = finish(&w);
    CHECK_STR(s, "1.5");
    free(s);
    setlocale(LC_NUMERIC, "C");
    printf("  区域设置 %s\n", used);
}

/* 两份服务端夹具：解析 → 写出 → 再解析，结构完全一致 */
void test_json_fixture_roundtrip(void) {
    const char *files[] = { "ws_server_events.json", "api_contract/chats.json", "api_contract/group_messages.json", "api_contract/private_messages.json" };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", t_fixtures_dir, files[i]);
        cj_err e;
        cj_doc *a = cj_read_file(path, &e);
        if (!a) {
            fprintf(stderr, "  读取 %s 失败：%s（位置 %zu）\n", path, e.msg, e.pos);
            CHECK(a != NULL);
            continue;
        }
        size_t len = 0;
        char *s = cj_val_write(cj_doc_get_root(a), &len);
        CHECK(s != NULL && len == strlen(s));
        cj_doc *b = s ? cj_read(s, len, NULL) : NULL;
        CHECK(b != NULL);
        CHECK(deep_eq(cj_doc_get_root(a), cj_doc_get_root(b)));
        cj_doc_free(a);
        cj_doc_free(b);
        free(s);
    }
    cj_err e;
    CHECK(cj_read_file("/nonexistent/chatly.json", &e) == NULL && e.msg != NULL);
}

/* 另一个线程反复切换全局区域设置时，解析与写出仍然正确（数字转换只用显式的 "C" 区域对象） */
#include "../src/thread.h"

static int g_flip_stop; /* 原子读写 */
static const char *g_flip_name;

static void flip_locale(void *p) {
    (void)p;
    while (!__atomic_load_n(&g_flip_stop, __ATOMIC_ACQUIRE)) {
        setlocale(LC_NUMERIC, g_flip_name);
        setlocale(LC_NUMERIC, "C");
    }
}

void test_json_locale_concurrent(void) {
    static const char *names[] = { "de_DE.UTF-8", "fr_FR.UTF-8", "de_DE", "German", "de-DE", NULL };
    g_flip_name = NULL;
    for (int i = 0; names[i] && !g_flip_name; i++)
        if (setlocale(LC_NUMERIC, names[i])) g_flip_name = names[i];
    setlocale(LC_NUMERIC, "C");
    if (!g_flip_name) {
        printf("  （本机没有逗号小数点的区域设置，跳过）\n");
        return;
    }
    __atomic_store_n(&g_flip_stop, 0, __ATOMIC_RELEASE);
    cc_thread t;
    CHECK_INT(cc_thread_start(&t, flip_locale, NULL), 0);
    int bad = 0;
    for (int i = 0; i < 20000; i++) {
        cj_doc *d = parse("[1.5,-2.25e-3]");
        if (!d || cj_get_num(cj_arr_get(cj_doc_get_root(d), 0)) != 1.5 ||
            cj_get_num(cj_arr_get(cj_doc_get_root(d), 1)) != -2.25e-3)
            bad++;
        cj_doc_free(d);
        cj_writer w;
        cj_w_init(&w);
        cj_w_real(&w, 1.5);
        char *s = cj_w_finish(&w, NULL);
        if (!s || strcmp(s, "1.5") != 0) bad++;
        free(s);
    }
    __atomic_store_n(&g_flip_stop, 1, __ATOMIC_RELEASE);
    cc_thread_join(&t);
    setlocale(LC_NUMERIC, "C");
    CHECK_INT(bad, 0);
}
