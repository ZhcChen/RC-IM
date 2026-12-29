/* 追加日志键值表（自写存储底座，022 T077）。核心内部使用，非线程安全：同一个 kvlog 只由存储线程访问。
 *
 * 文件格式（小端）：
 *   文件头 8 字节："CCKV" + u32 格式版本（当前 1）
 *   记录：u32 负载长度 + u32 负载 CRC-32 + 负载
 *   负载：u8 操作（1 写入，2 删除）+ i64 排序键 + u16 键长 + 键 + 值（写入时）
 * 打开时顺序回放，同一个键以最后一条为准；遇到第一条不完整或校验失败的记录就把文件截断到它之前
 * （崩溃只会损坏尾部；中间位翻转会丢掉其后的记录，对缓存可以接受）。未知操作码也按损坏处理，
 * 所以新增操作码必须提升格式版本。回放时读盘出错或内存不足直接返回错误，不截断文件。
 * 内存里只放键、排序键和值在文件里的位置，值按需从文件读。
 * 垃圾（被覆盖或删除的记录）超过 1 MiB 且多于有效数据时自动压实：写临时文件 → 落盘 → 原子替换。
 * 所以每个日志最多常驻约 1 MiB 垃圾（取舍：小日志不值得反复重写）。自动压实失败不影响写入结果，退避后再试。
 * 同一个文件同时只能打开一次（两个句柄会互相覆盖写）；跨进程由 cc_store 的目录锁保证。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CC_KVLOG_VERSION 1
#define CC_KVLOG_MAX_KEY 1024
#define CC_KVLOG_MAX_VALUE ((size_t)16 << 20)

typedef struct cc_kvlog cc_kvlog;

typedef struct {
    size_t records;         /* 回放的完整记录数 */
    uint64_t truncated;     /* 因尾部损坏截掉的字节数 */
    bool upgraded;          /* 从旧格式升级过（当前没有旧格式，恒为 false） */
} cc_kvlog_stats;

typedef struct {
    const uint8_t *key;     /* 下一次修改前有效 */
    size_t key_len;
    int64_t sort;
    size_t value_len;
} cc_kv_info;

/* 打开（不存在则创建）。格式版本比当前新返回 CC_ERR_FORMAT 且不改动文件。stats 可为 NULL。 */
int cc_kvlog_open(const char *path, cc_kvlog **out, cc_kvlog_stats *stats);
void cc_kvlog_close(cc_kvlog *l);

/* 写入或覆盖。键 1..CC_KVLOG_MAX_KEY 字节，值不超过 CC_KVLOG_MAX_VALUE。 */
int cc_kvlog_put(cc_kvlog *l, const void *key, size_t key_len, int64_t sort, const void *value, size_t value_len);
/* 删除；键不存在也返回 0（不写记录）。 */
int cc_kvlog_del(cc_kvlog *l, const void *key, size_t key_len);
/* 读值（malloc，末尾补 0，调用方 free）。不存在返回 1。sort 可为 NULL。 */
int cc_kvlog_get(cc_kvlog *l, const void *key, size_t key_len, char **value, size_t *value_len, int64_t *sort);
bool cc_kvlog_has(cc_kvlog *l, const void *key, size_t key_len);

/* 按 (排序键, 键) 升序访问；修改后第一次访问时重新排序。 */
size_t cc_kvlog_count(cc_kvlog *l);
int cc_kvlog_at(cc_kvlog *l, size_t i, cc_kv_info *info);
int cc_kvlog_read_at(cc_kvlog *l, size_t i, char **value, size_t *value_len);
/* 第一个排序键 >= sort 的位置（没有则为 count）。 */
size_t cc_kvlog_lower_bound(cc_kvlog *l, int64_t sort);

/* 数据落盘。 */
int cc_kvlog_sync(cc_kvlog *l);
/* 立即压实。返回错误且 cc_kvlog_ok 为 false 时句柄已丢失（替换后重新打开失败），调用方应关闭并重新打开。 */
int cc_kvlog_compact(cc_kvlog *l);
/* 文件句柄可用（压实后重开失败、截断失败都会丢掉句柄，之后的读写一律 CC_ERR_IO）。 */
bool cc_kvlog_ok(const cc_kvlog *l);
/* 测试用：模拟“压实替换后重新打开失败”，关闭文件句柄（之后 cc_kvlog_ok 为 false）。 */
void cc_kvlog_test_drop_handle(cc_kvlog *l);
/* 统计：文件字节数与有效字节数（含文件头）、索引占用的内存字节数（估算）。 */
void cc_kvlog_usage(cc_kvlog *l, uint64_t *file_bytes, uint64_t *live_bytes, size_t *index_bytes);
