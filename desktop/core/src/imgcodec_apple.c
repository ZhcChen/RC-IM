/* 附件图片编解码 macOS 实现（022 T032）：ImageIO + CoreGraphics 的 C 接口。见 imgcodec.h。
 * 解码：CGImageSourceCreateThumbnailAtIndex（FromImageAlways + WithTransform + MaxPixelSize）一步完成 EXIF 方向与缩小，
 * 再画进 sRGB 预乘位图后还原直通 alpha。编码：由 RGBA 建 CGImage（PNG 直通 alpha、JPEG 忽略 alpha），
 * CGImageDestination 写文件；不拷贝源图属性，所以没有 EXIF / GPS。线程安全。 */
#include "imgcodec.h"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const char *cc_imgc_backend(void) { return "ImageIO"; }

static int num_of(CFDictionaryRef d, CFStringRef key) {
    CFNumberRef n = d ? (CFNumberRef)CFDictionaryGetValue(d, key) : NULL;
    int v = 0;
    if (n && CFGetTypeID(n) == CFNumberGetTypeID()) CFNumberGetValue(n, kCFNumberIntType, &v);
    return v;
}

static CFURLRef url_of(const char *path) {
    return CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
}

static CGImageSourceRef open_src(const char *path, int *rc) {
    *rc = CC_IMGC_IO;
    if (!path || !*path || access(path, R_OK) != 0) return NULL;
    CFURLRef url = url_of(path);
    if (!url) return NULL;
    const void *k[] = { kCGImageSourceShouldCache };
    const void *v[] = { kCFBooleanFalse };
    CFDictionaryRef opts = CFDictionaryCreate(NULL, k, v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CGImageSourceRef src = CGImageSourceCreateWithURL(url, opts);
    if (opts) CFRelease(opts);
    CFRelease(url);
    if (!src) return NULL;
    if (!CGImageSourceGetType(src)) {
        CFRelease(src);
        *rc = CC_IMGC_UNSUPPORTED;
        return NULL;
    }
    *rc = CC_IMGC_OK;
    return src;
}

static void type_name(CFStringRef uti, char out[8]) {
    static const struct { const char *uti, *name; } map[] = {
        { "public.jpeg", "jpeg" }, { "public.png", "png" },   { "com.compuserve.gif", "gif" }, { "public.heic", "heic" },
        { "public.heif", "heic" }, { "public.heics", "heic" }, { "org.webmproject.webp", "webp" }, { "public.tiff", "tiff" },
        { "com.microsoft.bmp", "bmp" },
    };
    out[0] = 0;
    char buf[64];
    if (!uti || !CFStringGetCString(uti, buf, sizeof buf, kCFStringEncodingUTF8)) return;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (!strcmp(buf, map[i].uti)) {
            snprintf(out, 8, "%s", map[i].name);
            return;
        }
}

/* 第 0 帧的转正尺寸与帧数 */
static int src_info(CGImageSourceRef src, cc_imgc_info *out) {
    memset(out, 0, sizeof *out);
    size_t count = CGImageSourceGetCount(src);
    if (count < 1 || CGImageSourceGetStatusAtIndex(src, 0) != kCGImageStatusComplete) return CC_IMGC_CORRUPT;
    CFDictionaryRef props = CGImageSourceCopyPropertiesAtIndex(src, 0, NULL);
    int w = num_of(props, kCGImagePropertyPixelWidth), h = num_of(props, kCGImagePropertyPixelHeight);
    int o = num_of(props, kCGImagePropertyOrientation);
    if (props) CFRelease(props);
    if (w < 1 || h < 1) return CC_IMGC_CORRUPT;
    out->width = cc_imgc_orient_swaps(o) ? h : w;
    out->height = cc_imgc_orient_swaps(o) ? w : h;
    out->frames = count > 1000000 ? 1000000 : (int)count;
    type_name(CGImageSourceGetType(src), out->type);
    return CC_IMGC_OK;
}

int cc_imgc_probe(const char *path, cc_imgc_info *out) {
    memset(out, 0, sizeof *out);
    int rc = 0;
    CGImageSourceRef src = open_src(path, &rc);
    if (!src) return rc;
    rc = src_info(src, out);
    CFRelease(src);
    return rc;
}

int cc_imgc_decode(const char *path, int max_edge, cc_imgc_px *out) {
    memset(out, 0, sizeof *out);
    int rc = 0;
    CGImageSourceRef src = open_src(path, &rc);
    if (!src) return rc;
    cc_imgc_info info;
    rc = src_info(src, &info);
    CGImageRef img = NULL;
    if (rc == CC_IMGC_OK) {
        int tw, th;
        cc_imgc_fit(info.width, info.height, max_edge, &tw, &th);
        int edge = tw > th ? tw : th;
        CFNumberRef ne = CFNumberCreate(NULL, kCFNumberIntType, &edge);
        const void *k[] = { kCGImageSourceCreateThumbnailFromImageAlways, kCGImageSourceCreateThumbnailWithTransform,
                            kCGImageSourceThumbnailMaxPixelSize, kCGImageSourceShouldCacheImmediately };
        const void *v[] = { kCFBooleanTrue, kCFBooleanTrue, ne, kCFBooleanTrue };
        CFDictionaryRef opts =
            ne ? CFDictionaryCreate(NULL, k, v, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks) : NULL;
        if (ne) CFRelease(ne);
        img = opts ? CGImageSourceCreateThumbnailAtIndex(src, 0, opts) : NULL;
        if (opts) CFRelease(opts);
        rc = !opts ? CC_IMGC_NOMEM : img ? CC_IMGC_OK : CC_IMGC_CORRUPT;
    }
    CFRelease(src);
    if (rc != CC_IMGC_OK) return rc;
    size_t w = CGImageGetWidth(img), h = CGImageGetHeight(img);
    uint8_t *px = w && h ? calloc(w * h, 4) : NULL;
    CGColorSpaceRef cs = px ? CGColorSpaceCreateWithName(kCGColorSpaceSRGB) : NULL;
    CGContextRef ctx =
        cs ? CGBitmapContextCreate(px, w, h, 8, w * 4, cs, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big) : NULL;
    if (cs) CGColorSpaceRelease(cs);
    if (!ctx) {
        free(px);
        CGImageRelease(img);
        return w && h ? CC_IMGC_NOMEM : CC_IMGC_CORRUPT;
    }
    CGContextSetBlendMode(ctx, kCGBlendModeCopy);
    CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
    CGContextDrawImage(ctx, CGRectMake(0, 0, (CGFloat)w, (CGFloat)h), img);
    CGContextRelease(ctx);
    CGImageRelease(img);
    cc_imgc_unpremultiply(px, w * h);
    out->w = (int)w;
    out->h = (int)h;
    out->rgba = px;
    return CC_IMGC_OK;
}

int cc_imgc_encode(const cc_imgc_px *p, bool png, int quality, const char *dst_path) {
    if (!p || !p->rgba || p->w < 1 || p->h < 1 || !dst_path) return CC_IMGC_IO;
    size_t w = (size_t)p->w, h = (size_t)p->h;
    CFDataRef data = CFDataCreate(NULL, p->rgba, (CFIndex)(w * h * 4));
    CGDataProviderRef dp = data ? CGDataProviderCreateWithCFData(data) : NULL;
    CGColorSpaceRef cs = dp ? CGColorSpaceCreateWithName(kCGColorSpaceSRGB) : NULL;
    CGBitmapInfo bi = (png ? kCGImageAlphaLast : kCGImageAlphaNoneSkipLast) | kCGBitmapByteOrder32Big;
    CGImageRef img = cs ? CGImageCreate(w, h, 8, 32, w * 4, cs, bi, dp, NULL, true, kCGRenderingIntentDefault) : NULL;
    if (cs) CGColorSpaceRelease(cs);
    if (dp) CGDataProviderRelease(dp);
    if (data) CFRelease(data);
    if (!img) return CC_IMGC_NOMEM;
    int rc = CC_IMGC_IO;
    CFURLRef url = url_of(dst_path);
    CGImageDestinationRef d = url ? CGImageDestinationCreateWithURL(url, png ? CFSTR("public.png") : CFSTR("public.jpeg"), 1, NULL) : NULL;
    if (url) CFRelease(url);
    if (d) {
        float q = (float)(quality < 1 ? 1 : quality > 100 ? 100 : quality) / 100.0f;
        CFNumberRef nq = CFNumberCreate(NULL, kCFNumberFloatType, &q);
        const void *k[] = { kCGImageDestinationLossyCompressionQuality };
        const void *v[] = { nq };
        CFDictionaryRef props =
            !png && nq ? CFDictionaryCreate(NULL, k, v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks)
                       : NULL;
        if (nq) CFRelease(nq);
        CGImageDestinationAddImage(d, img, props);
        if (props) CFRelease(props);
        if (CGImageDestinationFinalize(d)) rc = CC_IMGC_OK;
        CFRelease(d);
    }
    CGImageRelease(img);
    return rc;
}
