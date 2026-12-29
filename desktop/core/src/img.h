/* 图片管线核心部分（022 T092）：签名地址 → 下载到按账号的磁盘缓存 → 后台解码 → 结果队列。核心内部使用。
 * 公开接口与规则见 chatly_core.h “图片管线”。
 *
 * 协议（服务端 api/src，只读核对）：
 *   GET /users/{id}/avatar/url?expires_in_seconds=3600         handlers/user.rs get_user_avatar_download_url
 *   GET /rooms/{id}/avatar/url?expires_in_seconds=3600         handlers/room.rs get_room_avatar_download_url
 *   GET /rooms/{id}/messages/attachments/download?key=&expires_in_seconds=600
 *                                                              handlers/message.rs generate_message_attachment_download_url
 *   三者都回 {"success":bool,"message":"…","download_url":"…"}；头像没设置时 success=false、没有 download_url。
 *   签名地址是 COS 预签名 GET（不带鉴权头），过期后对象存储回 403。参数取 iOS（SignedMediaLoading.swift、
 *   MediaAPIEndpoint.swift）：头像 3600 秒、附件 600 秒；下载失败是签名问题（401/403/410）时重新换一次签名再下。
 *
 * 线程：
 *   - cc_img_request / cc_img_cancel / cc_img_poll 在界面线程（任意线程也安全，内部加锁）；
 *   - 图片线程（最多 CC_IMG_THREADS 个，第一次请求时启动）执行：查磁盘缓存 → 换签名 → cc_xfer_download → 解码；
 *   - cc_img_attach / cc_img_detach 在核心后台线程（登录后、退出 / 会话结束 / 换账号时）：detach 取消全部请求并等进行中的
 *     任务停下（下载被取消很快返回，解码不可中断但很短），之后才删目录，保证没有线程还在往旧账号目录里写。
 *   - 图片线程只经 host.call 发请求（cc_auth_call，任意线程安全）；不等核心后台线程，所以 detach 在后台线程上等它们不会死锁。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "chatly_core.h"
#include "net.h"

#define CC_IMG_THREADS 3
#define CC_IMG_DISK_MAX ((uint64_t)256 << 20)     /* 磁盘缓存上限（字节） */
#define CC_IMG_DISK_ENTRIES 4000                   /* 磁盘缓存条数上限 */
#define CC_IMG_AVATAR_TTL_S (7 * 24 * 3600)        /* 头像缓存 7 天后重新下载（同 iOS AvatarFileCache） */
#define CC_IMG_FILE_MAX ((uint64_t)64 << 20)       /* 单个文件上限 */
#define CC_IMG_AVATAR_EXPIRES 3600
#define CC_IMG_ATTACH_EXPIRES 600
#define CC_IMG_INDEX_NAME "index.txt"
#define CC_IMG_WIPE_MARK_SUFFIX "-clear.dat" /* <账号目录>/media-clear.dat */
#define CC_IMG_STALE_RETRY_S 300                   /* 过期头像刷新失败后，这么久内直接用旧文件、不再刷新 */

typedef struct cc_img cc_img;

typedef struct {
    void *ctx;
    /* 带令牌的请求（cc_auth_call）；会话在请求期间变了按取消失败返回 */
    int (*call)(void *ctx, const cc_api_req *q, cc_api_result *r);
    cc_net *net;
    /* 结果队列从空变为非空：推 CC_EV_IMAGE_READY 并唤醒界面（在图片线程或调用 cancel / detach 的线程上调用，不持本模块的锁） */
    void (*ready)(void *ctx, size_t pending);
    /* 新的请求 ID（与核心命令共用计数，保证不重复） */
    cc_req (*new_req)(void *ctx);
} cc_img_host;

cc_img *cc_img_new(const cc_img_host *host);
/* 取消全部、停线程、写回索引并释放。调用时 host.net 必须仍然有效（下载要用它）。NULL 安全。 */
void cc_img_free(cc_img *m);

void cc_img_set_decoder(cc_img *m, cc_image_decode_fn fn, void *user);

/* 核心后台线程：账号数据已打开（调用方持有该账号的存储锁 LOCK）后设置磁盘缓存目录（<账号目录>/media，不存在则创建）
 * 并加载索引（有 media-clear.dat 时先按 cc_img_wipe_dir 接着删）；
 * NULL 表示没有磁盘缓存（请求按 CC_IMAGE_FAILED 结束）。已是同一目录时什么都不做（同一账号重新登录：目录正在用，
 * 不重载、不删）；已有别的目录时先 detach(false)。 */
void cc_img_attach(cc_img *m, const char *media_dir);
/* 核心后台线程：退出、会话结束、换账号。排队中的请求以 CANCELLED 结束，进行中的取消并等它们停下，签名缓存清空；
 * wipe（手动退出）时删除整个缓存目录（cc_img_wipe_dir），否则写回索引。 */
void cc_img_detach(cc_img *m, bool wipe);
/* 删除缓存目录（调用方须持有该账号的存储锁：没有别的实例在用这个目录）：先在账号目录写 media-clear.dat，删完才去掉；
 * 没删完（Windows 上文件被占用等）标记留着，之后该账号再登录、cc_img_attach 该目录时接着删（还删不掉就不读旧索引、
 * 逐个删旧文件）。账号数据没打开时的手动退出也用它（不需要 cc_img 实例，core 先取存储锁）。目录不存在返回 0。 */
int cc_img_wipe_dir(const char *media_dir);
/* 只写 media-clear.dat、不删（账号被另一个实例占用时的手动退出：与 db 侧 cc_db_wipe_account_caches 遇 BUSY 一致，
 * 由之后打开该账号的实例在 attach 时删）。目录不存在返回 0。 */
int cc_img_mark_wipe(const char *media_dir);

cc_req cc_img_request(cc_img *m, const cc_image_ref *ref);
bool cc_img_cancel(cc_img *m, cc_req req);
size_t cc_img_poll(cc_img *m, const cc_image_result **out);

/* 磁盘缓存占用（022 T050 缓存管理）：按图片种类（CC_IMAGE_*，下标 0–7）累计字节；清理指定种类（bit = 1 << 种类）的条目与文件，
 * 正在被任务使用的条目留着，返回释放的字节数并写回索引。任意线程。 */
void cc_img_cache_stats(cc_img *m, uint64_t by_kind[8]);
uint64_t cc_img_cache_clear(cc_img *m, unsigned kinds);

/* 缓存键（规则见 chatly_core.h cc_image_key）；base 为不含尺寸的部分（磁盘缓存与签名缓存用）。 */
int cc_img_key(const cc_image_ref *ref, char *out, size_t cap, size_t *base_len);

/* 同步把一张图的原文件取到 dest（T034 发贴纸取原图）：查磁盘缓存（贴纸 7 天）→ 没有或过期则换签名下载进缓存 → 原样复制到
 * dest（原子写，失败不留 dest）。在调用线程上执行（上传线程），不进结果队列、不与 cc_img_request 的任务合并；
 * 执行期间登记为进行中的任务：detach（退出、会话结束、换账号）触发 cancel 并等它返回。cancel 由调用方持有。
 * 返回 CC_IMAGE_*（*code 为失败细节：HTTP 状态或 CC_ERR_*）。 */
int cc_img_fetch_file(cc_img *m, int kind, const char *owner, const char *version, cc_net_cancel *cancel, const char *dest,
                      int32_t *code);

/* ---- 测试用 ---- */
typedef struct {
    int signs;      /* 换签名请求数 */
    int downloads;  /* cc_xfer_download 调用数 */
    int decodes;    /* 解码调用数 */
    int disk_hits;  /* 磁盘缓存命中 */
    int heals;      /* 解码时缓存文件不见了、重新下载的次数 */
    int stale_fallbacks; /* 过期头像刷新失败、改用旧文件的次数 */
    size_t entries; /* 磁盘索引条数 */
    uint64_t bytes; /* 磁盘索引总字节 */
    int jobs;       /* 排队 + 进行中的任务数 */
} cc_img_stats;
void cc_img_test_stats(cc_img *m, cc_img_stats *out);
/* 上限：disk_max 字节（0 = 默认）、sign_ttl_ms 签名本地有效期（-1 = 按接口有效期的 80%，0 = 每次都重新换）、
 * avatar_ttl_s 头像磁盘有效期（-1 = 默认）、clock_offset_s 墙上时钟偏移（模拟过了几天） */
void cc_img_test_limits(cc_img *m, uint64_t disk_max, int64_t sign_ttl_ms, int64_t avatar_ttl_s, int64_t clock_offset_s);
/* 缓存文件路径（不管存不存在）：<目录>/<键的 SHA-256 前 32 位十六进制>.img；没有目录返回 false */
bool cc_img_test_path(cc_img *m, const char *base_key, char *out, size_t cap);
/* 之后 n 次删缓存目录按失败处理（模拟 Windows 文件被占用；进程全局） */
void cc_img_test_wipe_faults(int n);
/* 换签名拿到地址之后、写签名缓存之前调用 fn（在图片线程上；NULL 取消） */
void cc_img_test_after_sign(cc_img *m, void (*fn)(cc_img *m));
/* 会话代号加一（模拟期间退出或换了账号；不取消任务、不动目录） */
void cc_img_test_bump_epoch(cc_img *m);
/* 签名缓存里该键剩余的本地有效期（毫秒）；没有返回 -1 */
int64_t cc_img_test_sign_left_ms(cc_img *m, const char *base_key);
