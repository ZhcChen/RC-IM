/* 平台图片解码 macOS 实现（022 T092）：ImageIO。见 image.h。
 * CGImageSourceCreateThumbnailAtIndex（FromImageAlways + WithTransform + MaxPixelSize）一步完成 EXIF 方向与缩小，
 * 再画进 sRGB 位图（只支持预乘 alpha），最后还原为直通 alpha。ImageIO 认得的格式（JPEG、PNG、GIF 首帧、HEIC、WebP、
 * TIFF、BMP…）都走这里；线程安全，可在多个图片线程同时调用。 */
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "image.h"

const char *plat_image_backend(void) { return "ImageIO"; }

static int dim_of(CFDictionaryRef props, CFStringRef key) {
    CFNumberRef n = props ? (CFNumberRef)CFDictionaryGetValue(props, key) : NULL;
    int v = 0;
    if (n && CFGetTypeID(n) == CFNumberGetTypeID()) CFNumberGetValue(n, kCFNumberIntType, &v);
    return v;
}

int plat_image_decode_file(const char *path, int max_px, plat_image *out) {
    memset(out, 0, sizeof *out);
    if (!path || !*path) return PLAT_IMG_IO;
    if (access(path, R_OK) != 0) return PLAT_IMG_IO;
    int rc = PLAT_IMG_CORRUPT;
    @autoreleasepool {
        CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
        if (!url) return PLAT_IMG_IO;
        NSDictionary *srcopts = @{ (id)kCGImageSourceShouldCache : @NO };
        CGImageSourceRef src = CGImageSourceCreateWithURL(url, (__bridge CFDictionaryRef)srcopts);
        CFRelease(url);
        if (!src) return PLAT_IMG_IO;
        CGImageRef img = NULL;
        do {
            if (!CGImageSourceGetType(src)) { /* 不认识的格式 */
                rc = PLAT_IMG_UNSUPPORTED;
                break;
            }
            if (CGImageSourceGetCount(src) < 1 || CGImageSourceGetStatusAtIndex(src, 0) != kCGImageStatusComplete) break;
            CFDictionaryRef props = CGImageSourceCopyPropertiesAtIndex(src, 0, NULL);
            int pw = dim_of(props, kCGImagePropertyPixelWidth), ph = dim_of(props, kCGImagePropertyPixelHeight);
            int orient = dim_of(props, kCGImagePropertyOrientation);
            if (props) CFRelease(props);
            if (pw < 1 || ph < 1) break;
            if (plat_image_orient_swaps(orient)) {
                int t = pw;
                pw = ph;
                ph = t;
            }
            int tw, th;
            plat_image_fit(pw, ph, max_px, &tw, &th);
            if ((size_t)tw * (size_t)th > PLAT_IMG_MAX_PIXELS) {
                rc = PLAT_IMG_TOO_BIG;
                break;
            }
            NSDictionary *opts = @{
                (id)kCGImageSourceCreateThumbnailFromImageAlways : @YES,
                (id)kCGImageSourceCreateThumbnailWithTransform : @YES, /* EXIF 方向 */
                (id)kCGImageSourceThumbnailMaxPixelSize : @(tw > th ? tw : th),
                (id)kCGImageSourceShouldCacheImmediately : @YES,
            };
            img = CGImageSourceCreateThumbnailAtIndex(src, 0, (__bridge CFDictionaryRef)opts);
            if (!img) break;
            size_t w = CGImageGetWidth(img), h = CGImageGetHeight(img);
            if (w < 1 || h < 1) break;
            if (!plat_image_within_budget(w, h)) { /* 目标已在预算内；ImageIO 对短边的取整可能差 1 行 */
                rc = PLAT_IMG_TOO_BIG;
                break;
            }
            uint8_t *px = calloc(w * h, 4);
            if (!px) {
                rc = PLAT_IMG_NOMEM;
                break;
            }
            CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            CGContextRef ctx = cs ? CGBitmapContextCreate(px, w, h, 8, w * 4, cs,
                                                          kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big)
                                  : NULL;
            if (cs) CGColorSpaceRelease(cs);
            if (!ctx) {
                free(px);
                rc = PLAT_IMG_NOMEM;
                break;
            }
            CGContextSetBlendMode(ctx, kCGBlendModeCopy);
            CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
            CGContextDrawImage(ctx, CGRectMake(0, 0, (CGFloat)w, (CGFloat)h), img);
            CGContextRelease(ctx);
            plat_image_unpremultiply(px, w * h);
            out->w = (int)w;
            out->h = (int)h;
            out->rgba = px;
            rc = PLAT_IMG_OK;
        } while (0);
        if (img) CGImageRelease(img);
        CFRelease(src);
    }
    return rc;
}
