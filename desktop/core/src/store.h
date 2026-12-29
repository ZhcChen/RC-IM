/* 每账号本地存储目录（自写存储，022 T077）。核心内部使用，只在存储线程调用。
 *
 * 目录：<data_dir>/accounts/<账号名编码>/
 *   LOCK                     实例独占锁（见 cc_store_open）
 *   FORMAT                   格式版本（"chatly-store <n>\n"），比当前新则拒绝打开且不改动任何文件
 *   <名字编码>.log           追加日志（kvlog），如会话列表、每个会话的消息
 *   <名字编码>.dat           小文件（原子写），如草稿、偏好
 * 名字编码：只含 [a-z0-9_-]、长 1–64 且不是 Windows 保留名（con、nul、com1…）时原样使用；
 *   否则长度 ≤ 40 字节写成 "~" + 十六进制，更长写成 "=" + SHA-1 十六进制。
 *   大写字母也走编码，避免 macOS/Windows 不区分大小写的文件系统上 "Room" 与 "room" 撞名。 */
#pragma once
#include <stddef.h>

#include "kvlog.h"

#define CC_STORE_FORMAT 1

typedef struct cc_store cc_store;

/* 打开（不存在则创建）账号目录。account 为账号的稳定标识（用户 ID）。
 * 持有目录里 LOCK 文件的独占锁直到 close：另一个实例（或本进程再次）打开同一账号返回 CC_ERR_BUSY。 */
int cc_store_open(const char *data_dir, const char *account, cc_store **out);
void cc_store_close(cc_store *s);
const char *cc_store_dir(const cc_store *s);

/* 打开名为 name 的日志（调用方负责 cc_kvlog_close）。stats 可为 NULL。 */
int cc_store_open_log(cc_store *s, const char *name, cc_kvlog **out, cc_kvlog_stats *stats);
/* 删除日志文件（须先关闭）。不存在也算成功。 */
int cc_store_remove_log(cc_store *s, const char *name);

/* 小文件：原子写；读不存在返回 1。 */
int cc_store_write(cc_store *s, const char *name, const void *data, size_t n);
int cc_store_read(cc_store *s, const char *name, char **data, size_t *n);
/* 同上，文件超过 max 字节（0 = 64 MiB）返回 CC_ERR_TOO_BIG、不读进内存。 */
int cc_store_read_max(cc_store *s, const char *name, size_t max, char **data, size_t *n);
int cc_store_remove(cc_store *s, const char *name);
/* 原子改名（目标已存在时替换）。 */
int cc_store_rename(cc_store *s, const char *from, const char *to);

/* 删除整个账号目录（退出登录且不保留数据、清除缓存时）。该账号仍被打开着返回 CC_ERR_BUSY、不删除任何文件。
 * 同时清掉以前删除失败或崩溃留下的墓碑目录（<账号目录>.del-*，POSIX 删除时先改名成它）；
 * 任何一部分删不掉都返回错误，所以账号目录已不存在时也可能返回错误（墓碑还在）。 */
int cc_store_delete_account(const char *data_dir, const char *account);

/* 名字编码（测试与诊断用）：out 至少 66 字节。 */
void cc_store_encode_name(const char *name, char out[66]);
