/* 平台图片解码（022 T092，按 D32 已决：照片一律走系统解码器，零第三方依赖）。
 *
 * 实现：image_macos.m（ImageIO：CGImageSourceCreateThumbnailAtIndex + kCGImageSourceCreateThumbnailWithTransform，
 * 同一步完成 EXIF 方向与按目标尺寸缩放）、image_win32.c（WIC：解码 → IWICBitmapScaler 缩放 → 读 System.Photo.Orientation，
 * 用 image_common.c 的 plat_image_orient 转正；WebP / HEIC 依赖系统扩展，没装时返回 PLAT_IMG_UNSUPPORTED，界面显示占位）、
 * image_linux.c（只保证可编译，一律 PLAT_IMG_UNSUPPORTED）。stb 只解随包素材（ui/assets.c），不用于网络图片。
 *
 * 输出：RGBA8、直通（非预乘）alpha、行宽 w*4、sRGB；正好是 cui_image_create 要的格式（CUI 在着色器里预乘）。
 * 动图（GIF 等）第一阶段只解第一帧。
 *
 * 线程：plat_image_decode_file 可在任意线程同时调用（核心的图片线程、测试线程）；不碰界面状态。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "chatly_core.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PLAT_IMG_OK = 0,
    PLAT_IMG_UNSUPPORTED = 1, /* 不认识的格式，或系统缺这个格式的解码器（Windows 没装 WebP / HEIF 扩展） */
    PLAT_IMG_CORRUPT = 2,     /* 认得格式但解不出来（文件损坏、截断） */
    PLAT_IMG_IO = 3,          /* 文件打不开 */
    PLAT_IMG_NOMEM = 4,
    PLAT_IMG_TOO_BIG = 5,     /* 解码器给出的结果仍超过上限（正常不会：目标尺寸已按上限缩小） */
};

/* 输出最长边上限与总像素上限（max_px 为 0 时也按两者等比缩小，不因原图大而失败） */
#define PLAT_IMG_MAX_SIDE 8192
#define PLAT_IMG_MAX_PIXELS ((size_t)40 << 20)

typedef struct {
    int w, h;
    uint8_t *rgba; /* malloc；plat_image_free 释放（也可直接 free） */
} plat_image;

/* 解码文件（UTF-8 路径）。max_px > 0：按比例缩到最长边不超过它（只缩小不放大）；0：原尺寸。两种情况都再按
 * PLAT_IMG_MAX_SIDE 与 PLAT_IMG_MAX_PIXELS 等比缩小（例如 8064×6048 → 7477×5608）。
 * 返回 PLAT_IMG_*；失败时 out 清零。 */
int plat_image_decode_file(const char *path, int max_px, plat_image *out);
void plat_image_free(plat_image *img);
/* 后端名（"ImageIO" / "WIC" / "无"） */
const char *plat_image_backend(void);

/* ---- 共用的纯逻辑（image_common.c，各平台都编译，ui_tests 直接测） ---- */

/* 等比缩小后的尺寸（至少 1×1）：最长边不超过 max_px（<= 0 时不限）与 PLAT_IMG_MAX_SIDE，总像素不超过 PLAT_IMG_MAX_PIXELS。 */
void plat_image_fit(int w, int h, int max_px, int *ow, int *oh);
/* 系统解码器按 plat_image_fit 的结果缩小后，实际输出尺寸是否可接受：总像素不超过 PLAT_IMG_MAX_PIXELS，另容许一行一列
 * （ImageIO 只接受最长边，短边由它自己取整，可能比 plat_image_fit 多 1；超出更多按 PLAT_IMG_TOO_BIG）。 */
bool plat_image_within_budget(size_t w, size_t h);
/* EXIF 方向（1–8）转正：返回新缓冲区（malloc）并写新尺寸；1 或非法值原样复制。src 为 w×h RGBA。内存不足返回 NULL。 */
uint8_t *plat_image_orient(const uint8_t *src, int w, int h, int orientation, int *ow, int *oh);
/* 方向 5–8 转正后宽高互换 */
bool plat_image_orient_swaps(int orientation);
/* 预乘 alpha → 直通 alpha（就地；alpha 为 0 的像素颜色清零） */
void plat_image_unpremultiply(uint8_t *rgba, size_t pixels);

/* 核心图片管线（cc_image_set_decoder）的解码回调：转调 plat_image_decode_file，结果码映射为 CC_IMAGE_*。 */
int plat_image_core_decoder(void *user, const char *path, int max_px, cc_image_pixels *out);

#ifdef __cplusplus
}
#endif
