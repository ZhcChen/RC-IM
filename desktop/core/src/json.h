/* JSON 解析与生成（自写，零依赖；替换 yyjson，022 T097）。核心内部使用。
 *
 * 读取：cj_read 把整段文本解析成只读 DOM（全部节点与字符串放在文档自己的区块里，cj_doc_free 一次释放）。
 *   - 严格 RFC 8259：不接受注释、尾逗号、单引号、NaN/Infinity、BOM、前导零；数字之后不得有多余字符。
 *   - 字符串必须是合法 UTF-8；\uXXXX 转义按 UTF-16 解码，孤立代理项视为错误；解码后的字符串以 0 结尾，
 *     中间可含 \u0000（用 cj_get_len 取真实长度）。
 *   - 整数（无小数点与指数）且在 int64 范围内时 cj_is_int 为真并无损保存；其余数字按 double 保存
 *     （"-0" 是整数 0，不保留符号）。超出 double 范围的数字（如 1e400）视为错误。
 *   - 对象允许重复键，cj_obj_get 返回第一个（serde_json 取最后一个；服务端不产生重复键）。嵌套深度上限 CJ_MAX_DEPTH。
 *   - 内存：DOM 最坏约为输入的 16 倍（[0,0,…]），调用方按输入上限估算。
 *   - 数字转换用显式的 "C" 区域对象，不读进程全局区域设置，别的线程调 setlocale 也不影响结果
 *     （但 macOS libc 的其他函数在并发 setlocale 下本身不安全，进程启动后不要调 setlocale）。
 * 所有读取函数对 NULL 安全：传 NULL 返回“没有/假/0”。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CJ_MAX_DEPTH 256

typedef enum { CJ_NONE = 0, CJ_NULL, CJ_BOOL, CJ_NUM, CJ_STR, CJ_ARR, CJ_OBJ } cj_type;

typedef struct cj_doc cj_doc;
typedef struct cj_val cj_val;

typedef struct {
    size_t pos;      /* 出错的字节偏移 */
    const char *msg; /* 静态字符串 */
} cj_err;

/* 内存不足时 err->msg 指向它（按指针比较，区分“内存不足”与“内容不合法”） */
extern const char cj_err_nomem[];

cj_doc *cj_read(const char *s, size_t len, cj_err *err);
/* 读整个文件后解析（测试与夹具用）；文件读不到时 err->msg 为“无法读取文件”。 */
cj_doc *cj_read_file(const char *path, cj_err *err);
void cj_doc_free(cj_doc *d);
cj_val *cj_doc_get_root(const cj_doc *d);

cj_type cj_get_type(const cj_val *v);
bool cj_is_null(const cj_val *v);
bool cj_is_bool(const cj_val *v);
bool cj_is_num(const cj_val *v);
bool cj_is_int(const cj_val *v);  /* 整数且在 int64 范围内 */
bool cj_is_real(const cj_val *v); /* 数字但不是 cj_is_int */
bool cj_is_str(const cj_val *v);
bool cj_is_arr(const cj_val *v);
bool cj_is_obj(const cj_val *v);

bool cj_get_bool(const cj_val *v);
int64_t cj_get_sint(const cj_val *v); /* 整数原值；实数截断，超出 int64 饱和到 INT64_MAX/MIN；其他 0 */
double cj_get_num(const cj_val *v);   /* 任意数字转 double；其他 0 */
const char *cj_get_str(const cj_val *v);
size_t cj_get_len(const cj_val *v); /* 字符串字节数；数组元素数；对象键值对数 */

size_t cj_arr_size(const cj_val *v);
cj_val *cj_arr_get(const cj_val *v, size_t i);
cj_val *cj_obj_get(const cj_val *v, const char *key);
size_t cj_obj_size(const cj_val *v);
cj_val *cj_obj_key_at(const cj_val *v, size_t i); /* 返回键（字符串节点） */
cj_val *cj_obj_val_at(const cj_val *v, size_t i);

/* 遍历数组：cj_arr_foreach(arr, idx, max, elem) { ... } */
#define cj_arr_foreach(arr, idx, max, val)                                                       \
    for ((idx) = 0, (max) = cj_arr_size(arr), (val) = cj_arr_get((arr), 0); (idx) < (max);        \
         (idx)++, (val) = cj_arr_get((arr), (idx)))

/* 把 DOM 中的一个值序列化成紧凑 JSON（malloc 分配，调用方 free）；失败返回 NULL。 */
char *cj_val_write(const cj_val *v, size_t *len);

/* ---- 生成：流式写出器 ----
 * 用法：cj_writer w; cj_w_init(&w); cj_w_obj_begin(&w); cj_w_key(&w, "a"); cj_w_int(&w, 1); cj_w_obj_end(&w);
 *       char *json = cj_w_finish(&w, &len);
 * 逗号与冒号自动处理。任何一步内存不足、结构不配对或在需要键的位置写值，都会让 cj_w_finish 返回 NULL
 * （并释放缓冲）；放弃时调用 cj_w_free。字符串里的非法 UTF-8 字节替换为 U+FFFD，控制字符转义。
 * 非有限的 double（NaN、Inf）写成 null；实数总带小数点或指数（3.0 写成 "3.0"），读回仍是实数。 */
typedef struct {
    char *buf;
    size_t len, cap;
    int depth;
    bool failed;
    uint8_t stack[CJ_MAX_DEPTH]; /* 每层：位 0 = 对象，位 1 = 已有元素，位 2 = 刚写完键 */
} cj_writer;

void cj_w_init(cj_writer *w);
void cj_w_obj_begin(cj_writer *w);
void cj_w_obj_end(cj_writer *w);
void cj_w_arr_begin(cj_writer *w);
void cj_w_arr_end(cj_writer *w);
void cj_w_key(cj_writer *w, const char *key);
void cj_w_str(cj_writer *w, const char *s); /* s 为 NULL 时写 null */
void cj_w_strn(cj_writer *w, const char *s, size_t n);
void cj_w_int(cj_writer *w, int64_t v);
void cj_w_uint(cj_writer *w, uint64_t v);
void cj_w_real(cj_writer *w, double v);
void cj_w_bool(cj_writer *w, bool v);
void cj_w_null(cj_writer *w);
/* 写入一个已序列化的合法 JSON 值（调用方保证合法）。 */
void cj_w_raw(cj_writer *w, const char *json, size_t n);
/* 写入 DOM 中的值。 */
void cj_w_val(cj_writer *w, const cj_val *v);
char *cj_w_finish(cj_writer *w, size_t *len);
void cj_w_free(cj_writer *w);
