/* 本机偏好（022 T086）。核心内部；公开接口见 chatly_core.h 的 cc_prefs_*。
 *
 * 应用级偏好存 <data_dir>/prefs.json（原子写，任意线程可读写，内部加锁；落盘不挡读取）。读取宽松：
 *   - 文件不存在、损坏、不是对象或超过 256 KiB → 全部默认值；损坏的文件改名为 prefs.json.bad 留作诊断
 *     （覆盖上一次的 .bad），之后照常写新文件；
 *   - 文件存在但读不了（权限、I/O、内存），或损坏文件改名失败 → 默认值，且这次运行只改内存、不落盘
 *     （写入返回 CC_ERR_IO），免得覆盖用户原有的设置；
 *   - 单个字段类型不对或取值不在允许范围 → 该字段用默认值，其他字段照常；重复键取第一个（与 cj_obj_get 一致）；
 *   - 不认识的键原样保留，写回时一并写出（新版本写的字段在旧版本里改设置后不丢）；
 *     含 \u0000 的键无法原样写回，读取时忽略；不认识的键把文件撑过 256 KiB 时丢掉它们。
 * 一个 data_dir 只给一个进程用（平台层保证单实例）：多个进程同时写会互相覆盖。
 * 账号级偏好（自动翻译与目标语言、每个会话的本地状态）存账号目录的 prefs.dat，规则相同；
 * 损坏的文件另存为 prefs-bad.dat。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "chatly_core.h"
#include "store.h"

typedef struct cc_prefs cc_prefs;

/* path 为 NULL 时只在内存里（data_dir 未配置）。总是成功，内存不足返回 NULL。 */
cc_prefs *cc_prefs_open(const char *path);
void cc_prefs_close(cc_prefs *p);
/* 只读一次文件（不建实例、不改名、不落盘）：规则同 cc_prefs_open 的宽松读取。返回 0 读到；1 文件不存在；
 * CC_ERR_FORMAT 损坏或超限；其他为读不了。非 0 时 out 为默认值。 */
int cc_prefs_read_file(const char *path, cc_app_prefs *out);
void cc_prefs_read(cc_prefs *p, cc_app_prefs *out);
/* 校验后写入：非法取值返回 CC_ERR_INVALID 且不改任何东西；*changed 为变化字段的 CC_PREF_* 位（可为 NULL）。
 * 落盘失败返回 CC_ERR_IO（内存不足时 CC_ERR_NOMEM），内存中的新值仍然生效，下次写入再试。 */
int cc_prefs_write(cc_prefs *p, const cc_app_prefs *in, uint32_t *changed);

/* 自动下载判断（纯函数，规则见 chatly_core.h cc_auto_download_should）；media 不合法返回 false */
bool cc_prefs_auto_download(const cc_app_prefs *p, int media, bool is_group, uint64_t size_bytes);

/* ---- 账号级 ---- */

typedef struct cc_account_prefs cc_account_prefs;

/* 从账号目录读取（不存在为默认值）。 */
cc_account_prefs *cc_account_prefs_load(cc_store *s);
void cc_account_prefs_free(cc_account_prefs *a);
bool cc_account_prefs_auto_translate(const cc_account_prefs *a);
const char *cc_account_prefs_translate_lang(const cc_account_prefs *a); /* "" 表示跟随界面语言 */
int cc_account_prefs_set_translate(cc_account_prefs *a, bool on, const char *lang);
/* 会话本地状态：每个会话一段 JSON 对象文本（例如 {"collapsed":true}），由界面定义内容；
 * get 返回 malloc 的副本（没有为 NULL）；set 传 NULL 删除。json 必须是对象且不超过 32 层，否则 CC_ERR_INVALID；
 * 单个超过 16 KiB 或总量会超过 4 MiB 时返回 CC_ERR_TOO_BIG（保证写出的文件一定能读回）。room_id 1–256 字节。 */
char *cc_account_prefs_chat_get(const cc_account_prefs *a, const char *room_id);
int cc_account_prefs_chat_set(cc_account_prefs *a, const char *room_id, const char *json);
/* 写回账号目录（原子写）。加载时文件读不了则返回 CC_ERR_IO、不覆盖。 */
int cc_account_prefs_save(cc_account_prefs *a, cc_store *s);
/* 只序列化不落盘（*out 为 malloc 的 JSON，调用方 free）：账号数据层（db.c）在锁内序列化、锁外写盘。
 * 返回值同 cc_account_prefs_save（读不了 CC_ERR_IO、超限 CC_ERR_TOO_BIG、内存不足 CC_ERR_NOMEM）。 */
int cc_account_prefs_encode(const cc_account_prefs *a, char **out, size_t *out_len);
