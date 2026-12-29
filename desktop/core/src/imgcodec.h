/* 附件图片的系统编解码与压缩规则（022 T032）。核心内部使用，任意线程（附件工作线程）可同时调用。
 *
 * 平台实现（零第三方依赖，D32）：imgcodec_apple.c（ImageIO + CoreGraphics，纯 C 接口）、imgcodec_win.c（WIC，COM 的 C 接口）、
 * imgcodec_stub.c（其他平台：一律 CC_IMGC_UNSUPPORTED，附件照原样发送）。与界面层的 plat_image（desktop/src/platform）分开：
 * 那边只解码给纹理，这里还要编码回文件，并且核心不依赖界面层。
 *
 * 压缩规则（cc_imgc_compress_file）取 iOS ImageCompressor.swift（Android ImageCompressor.kt 参数相同）：
 *   - 长边上限 1600 像素、JPEG 质量 0.82，只缩小不放大；EXIF 方向写进像素，输出不带 EXIF / GPS（重新编码）。
 *   - 跳过（原样发送）：GIF；多帧图片（动图 WebP、APNG 等，HEIC 除外）；解不出来的。
 *   - 输出：有透明像素（任一 alpha < 255）为 PNG，否则 JPEG；HEIC / HEIF 一律转 JPEG（或带透明时 PNG）。
 *     与 iOS 的差别：iOS 看位图是否“带 alpha 通道”，这里看是否真有透明像素（不透明的 RGBA PNG 在这里转 JPEG，更小）。
 *   - 回退：没有缩小、源不是 HEIC、且新文件不比原文件小时，保留原文件（同 iOS）。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    CC_IMGC_OK = 0,
    CC_IMGC_UNSUPPORTED = 1, /* 不认识的格式、系统缺解码器（Windows 没装 HEIF / WebP 扩展）、或本平台没有实现 */
    CC_IMGC_CORRUPT = 2,     /* 认得格式但解不出来 */
    CC_IMGC_IO = 3,          /* 文件打不开 / 写不了 */
    CC_IMGC_NOMEM = 4,
};

#define CC_IMGC_MAX_EDGE 1600
#define CC_IMGC_JPEG_QUALITY 82
#define CC_IMGC_MAX_PIXELS ((uint64_t)100 << 20) /* 原图总像素上限：更大的不压缩（照原样发） */

typedef struct {
    int width, height; /* 按 EXIF 方向转正后的原图尺寸 */
    int frames;        /* 帧数（动图 > 1） */
    char type[8];      /* "jpeg" "png" "gif" "heic" "webp" "tiff" "bmp"，其他为 "" */
} cc_imgc_info;

typedef struct {
    int w, h;
    uint8_t *rgba; /* RGBA8，直通（非预乘）alpha，行宽 w*4 */
} cc_imgc_px;

/* ---- 平台实现 ---- */
const char *cc_imgc_backend(void); /* "ImageIO" / "WIC" / "无" */
/* 只读头信息（不解全图）。 */
int cc_imgc_probe(const char *path, cc_imgc_info *out);
/* 解第 0 帧：按 EXIF 方向转正，等比缩到长边不超过 max_edge（<= 0 不缩）。 */
int cc_imgc_decode(const char *path, int max_edge, cc_imgc_px *out);
/* 编码写文件（覆盖）：png 为 true 写 PNG（保留透明），否则 JPEG（quality 1–100，忽略透明）。 */
int cc_imgc_encode(const cc_imgc_px *px, bool png, int quality, const char *dst_path);
void cc_imgc_px_free(cc_imgc_px *px);

/* ---- 共用的纯逻辑（imgcodec.c） ---- */
/* 等比缩小后的尺寸（至少 1×1，只缩小）：长边不超过 max_edge（<= 0 不限）。 */
void cc_imgc_fit(int w, int h, int max_edge, int *ow, int *oh);
/* 是否有透明像素（任一 alpha < 255）。 */
bool cc_imgc_has_alpha(const cc_imgc_px *px);
/* EXIF 方向（1–8）是否宽高互换（5–8）。 */
bool cc_imgc_orient_swaps(int orientation);
/* 按 EXIF 方向转正：返回新缓冲（malloc）与新尺寸；1 或非法值原样复制。内存不足返回 NULL。 */
uint8_t *cc_imgc_orient(const uint8_t *src, int w, int h, int orientation, int *ow, int *oh);
/* 预乘 alpha → 直通 alpha（就地；alpha 为 0 的像素颜色清零）。 */
void cc_imgc_unpremultiply(uint8_t *rgba, size_t pixels);

typedef struct {
    bool compressed;   /* true：dst_path 是新文件，按它上传；false：照原文件上传（dst 不存在） */
    bool png;          /* compressed 时输出格式 */
    int width, height; /* 上传那份的尺寸（不知道为 0） */
    cc_imgc_info src;  /* 原图头信息（探测失败时全 0） */
} cc_imgc_result;
/* 按文件头规则压缩 src 到 dst（见文件头）。返回 0：结果在 *res（compressed 决定用哪份）；
 * 其他平台没有实现、格式不认识、解不出时也返回 0、compressed 为 false（附件照原样发送）。
 * 只有写 dst 失败（CC_IMGC_IO）与内存不足（CC_IMGC_NOMEM）返回非 0。 */
int cc_imgc_compress_file(const char *src, const char *dst, int max_edge, int quality, cc_imgc_result *res);

/* 消息缩略图（取 iOS MediaThumbnailGenerator）：第 0 帧按 EXIF 转正、长边缩到 480（只缩小）、JPEG 质量 0.7；
 * 有透明像素时先铺白底（JPEG 不带透明）。服务端要求 image/jpeg、1 字节–1 MiB。
 * 返回 0：写好 dst，*size 为字节数；CC_IMGC_UNSUPPORTED：本平台没有、格式不认识、解不出、超过像素上限或结果超过 1 MiB
 * （不生成缩略图，附件照发）；CC_IMGC_IO / CC_IMGC_NOMEM 同上。 */
#define CC_IMGC_THUMB_EDGE 480
#define CC_IMGC_THUMB_QUALITY 70
#define CC_IMGC_THUMB_MAX_BYTES ((uint64_t)1 << 20)
int cc_imgc_thumbnail_file(const char *src, const char *dst, uint64_t *size);
/* 透明像素铺到白底上（就地，alpha 一律改 255）。 */
void cc_imgc_flatten_white(cc_imgc_px *px);
