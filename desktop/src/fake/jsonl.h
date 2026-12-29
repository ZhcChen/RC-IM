/* 假核心读夹具用的最小 JSON 解析器（自写、零依赖，只给 fake_core 用；核心有自己的解析器，不跨边界复用）。
 * 解析成只读 DOM，全部节点与字符串放在一个文档里，jl_free 一次释放。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum { JL_NULL, JL_BOOL, JL_NUM, JL_STR, JL_ARR, JL_OBJ } jl_type;

typedef struct jl_val jl_val;
struct jl_val {
    jl_type type;
    bool b;
    double num;
    const char *str;        /* JL_STR：解码后的 UTF-8（可含 U+0001 等控制字符） */
    size_t len;             /* JL_ARR / JL_OBJ 的元素个数 */
    jl_val **items;         /* 元素（JL_OBJ 时与 keys 一一对应） */
    const char **keys;
};

typedef struct jl_doc jl_doc;

/* 解析失败返回 NULL，err（可为 NULL）写入“第几字节：原因”。 */
jl_doc *jl_parse(const char *text, size_t len, char *err, size_t err_cap);
jl_doc *jl_parse_file(const char *path, char *err, size_t err_cap);
const jl_val *jl_root(const jl_doc *d);
void jl_free(jl_doc *d);

const jl_val *jl_get(const jl_val *obj, const char *key);    /* 不是对象或没有该键返回 NULL */
const jl_val *jl_at(const jl_val *arr, size_t i);
size_t jl_count(const jl_val *arr);                           /* 不是数组为 0 */
const char *jl_str(const jl_val *obj, const char *key);      /* 不是字符串为 NULL */
double jl_num(const jl_val *obj, const char *key, double def);
bool jl_bool(const jl_val *obj, const char *key, bool def);
