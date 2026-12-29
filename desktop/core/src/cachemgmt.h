/* 本地缓存统计与清理、自动下载的落盘位置（022 T050）。核心内部；公开接口见 chatly_core.h “缓存管理与自动下载”。
 *
 * 当前账号的缓存都在 <数据目录>/accounts/<编码后的账号>/ 下：
 *   media/       图片管线磁盘缓存（img.c，索引记每个条目的图片种类）：头像、附件缩略图与原图、链接预览封面 → “图片”，贴纸 → “贴纸”
 *   dl-cache/    自动下载的附件（本模块写，见 cc_cm_item_dir）：files/<散列>/<文件名>（图片、文件）→ “下载”，
 *                media/<散列>/<文件名>（语音、视频）→ “语音视频”
 *   upload-tmp/  上传时的临时文件（压缩后的图片、视频缩略图、贴纸原图）→ “其他”；清理只删 10 分钟前的文件（上传可能正在用）
 * 绝不碰：本地消息数据库（账号目录下的其他文件）、用户“另存为”或下载到下载目录的文件（不在账号目录里）、偏好文件。
 * 纯函数与目录操作，不起线程；调用方（core.c）在核心后台线程上调用。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct cc_img;

enum {
    CC_CM_IMAGES = 1u << 0,
    CC_CM_DOWNLOADS = 1u << 1,
    CC_CM_MEDIA = 1u << 2,
    CC_CM_STICKERS = 1u << 3,
    CC_CM_OTHER = 1u << 4,
    CC_CM_ASR = 1u << 5,
    CC_CM_ALL = (1u << 6) - 1,
};
enum { CC_CM_CMD_STATS = 360, CC_CM_CMD_CLEAR = 361, CC_CM_CMD_AUTODL = 362, CC_CM_CMD_AUTODL_ROOM = 363, CC_CM_CMD_LAST = 369 }; /* 命令号：统计、清理（code = 类别掩码）、新消息自动下载（a = WS 事件原文，code = 1 群聊） */
#define CC_CM_TMP_KEEP_S 600 /* 上传临时文件的最短保留时间 */
#define CC_CM_DL_MAX_BYTES ((uint64_t)1024 << 20) /* 自动/按需下载缓存总上限（1 GiB） */
#define CC_CM_DL_MAX_AGE_S (30 * 24 * 3600)       /* 自动/按需下载缓存最长保留 30 天 */

typedef struct {
    uint64_t images, downloads, media, stickers, other, asr;
} cc_cm_stats;

/* 统计各类字节数。acct_dir 为 NULL（账号数据没打开）时只统计图片管线（img 可为 NULL）。 */
void cc_cm_scan(struct cc_img *img, const char *acct_dir, cc_cm_stats *out);
/* 清理 mask 里的类别，返回释放的字节数（统计前后之差）；after 非 NULL 时写清理后的统计 */
uint64_t cc_cm_clear(struct cc_img *img, const char *acct_dir, unsigned mask, cc_cm_stats *after);
/* 按 TTL 与总容量上限淘汰 dl-cache/{files,media} 中最旧的文件（跳过 .part 临时文件）。 */
void cc_cm_prune_dl(const char *acct_dir, uint64_t max_bytes, int64_t max_age_s);
/* 统计写成 JSON {"images","downloads","media","stickers","other","total"[,"freed"]}（malloc；freed < 0 不写） */
char *cc_cm_json(const cc_cm_stats *s, int64_t freed);

/* 自动下载一个附件的目录：<acct>/dl-cache/<files|media>/<SHA-256(room + "\n" + key) 前 32 位十六进制>，最终文件为其下的安全文件名 */
bool cc_cm_item_dir(const char *acct_dir, const char *room, const char *key, bool media, char *out, size_t cap);
/* 已自动下载好的文件路径：两个位置都找，都有 .part 之外的文件才算（name 为附件名，可为 NULL 用 key）。找到返回 true */
bool cc_cm_find(const char *acct_dir, const char *room, const char *key, const char *name, char *out, size_t cap);
