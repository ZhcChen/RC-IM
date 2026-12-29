/* 界面侧图片缓存（022 T092）：向核心图片管线请求（cc_image_request），每帧取回解码结果（cc_image_poll）在界面线程
 * 上传为 CUI 纹理（cui_image_create），按字节预算 LRU 淘汰并释放纹理（imglru.c）。同一缓存键在界面这层只请求一次
 * （加载中的不重复请求，核心那层另有合并）。只在界面线程使用；每个 cui_ctx 一份（与 assets.c 一样是模块级状态）。
 *
 * 每帧：imgcache_begin（取结果、上传）→ 页面里 imgcache_get → imgcache_end（淘汰：本帧用过的不淘汰）。
 * app_frame 已调用 begin / end；没有 imgcache_init 时都是空操作。
 * 缩略图优先、原图按需：列表与气泡用 max_px 限定的请求（附件用 thumbnail_key），查看器另行请求原图。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>
#include <stddef.h>

#include "chatly_core.h"

/* 数据来源：真实核心（imgcache_source_from_core）或假来源（fake/fake_images.c，无头截图用） */
typedef struct {
    void *user;
    cc_req (*request)(void *user, const cc_image_ref *ref);
    bool (*cancel)(void *user, cc_req req);
    size_t (*poll)(void *user, const cc_image_result **out);
} imgcache_source;

void imgcache_source_from_core(imgcache_source *out, cc_core *core);

#define IMGCACHE_DEFAULT_BUDGET ((size_t)96 << 20)

/* budget 为 0 用默认（96 MiB 的 RGBA） */
void imgcache_init(cui_ctx *ui, const imgcache_source *src, size_t budget);
/* 销毁全部纹理（在 cui_destroy 之前调用） */
void imgcache_shutdown(void);
/* 退出登录 / 换账号：丢掉全部纹理与条目（加载中的告诉来源不要了） */
void imgcache_clear(void);
/* 当前账号（NULL 为没登录）：与上次不同就 imgcache_clear。app_frame 每帧按 bridge_self_id 调用。 */
void imgcache_set_account(const char *account_id);
bool imgcache_active(void);
/* 清理图片 / 贴纸缓存后调用：丢掉全部失败条目（含“没有 / 不支持”这类不再重试的），已打开的聊天里这些图下一帧重新请求；
 * 已就绪的纹理与加载中的不动。返回丢掉的条数 */
size_t imgcache_retry_failed(void);

void imgcache_begin(cui_ctx *ui, double now);
void imgcache_end(void);

enum { IMGCACHE_NONE = 0, IMGCACHE_LOADING = 1, IMGCACHE_READY = 2, IMGCACHE_FAILED = 3 };
/* 取纹理：就绪返回纹理并写尺寸；否则返回 0（没有请求过的立即请求）。state 可为 NULL。 */
cui_texture imgcache_get(const cc_image_ref *ref, int *state, int *w, int *h);
/* 不再要这张图（022 T033：查看器关闭、换会话时作废原图请求）：还在加载的告诉来源取消并删掉条目，返回 true；
 * 已就绪 / 失败的不动（纹理可能在本帧已被画用，按预算淘汰时再释放），返回 false */
bool imgcache_drop(const cc_image_ref *ref);

typedef struct {
    size_t entries, ready, bytes, budget, evicted, uploaded, requests, fail_status_last;
} imgcache_stats;
void imgcache_debug_stats(imgcache_stats *out);
/* 某个缓存键的状态（IMGCACHE_*），测试用 */
int imgcache_debug_state(const cc_image_ref *ref, int *w, int *h);
