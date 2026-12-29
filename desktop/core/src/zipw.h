/* 最小 zip 写入（自写，零依赖，022 T085）：存储方式（不压缩）+ CRC-32，文件名 UTF-8（通用位 11）。
 * 不支持 zip64：条目数 < 65535、总大小 < 4 GiB（诊断包远小于此），超出返回 CC_ERR_TOO_BIG。 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <time.h>

typedef struct cc_zip cc_zip;

int cc_zip_create(const char *path, cc_zip **out);
/* 加入一个文件条目；name 用 '/' 分隔目录，不能以 '/' 开头、不能含 ".." 段。mtime 为本地时间戳。 */
int cc_zip_add(cc_zip *z, const char *name, const void *data, size_t n, time_t mtime);
/* 写中央目录并关闭。无论成功与否 z 都被释放；失败时删除半成品文件。 */
int cc_zip_finish(cc_zip *z);
/* 放弃：关闭并删除文件。 */
void cc_zip_abort(cc_zip *z);
