/* 图片管线（022 T092）测试样本生成器：只用系统 ImageIO / CoreGraphics（开发期工具，不随包分发）。
 * 产物入库在 desktop/tests/fixtures/ui/images/，体积都在几 KB 以内；改样本时重新运行并更新测试里的期望。
 *
 *   clang -fobjc-arc -framework Foundation -framework ImageIO -framework CoreGraphics \
 *         desktop/tools/gen_image_samples.m -o .claude/scratch/gen_image_samples
 *   .claude/scratch/gen_image_samples desktop/tests/fixtures/ui/images
 *
 * 样本（颜色块都是 8 像素对齐的纯色，JPEG 压缩后块中心仍可按容差判断）：
 *   orient6.jpg   存储 32×16：左上红、右上绿、左下蓝、右下白；EXIF Orientation = 6（显示时顺时针转 90°，显示为 16×32：
 *                 左上蓝、右上红、左下白、右下绿）
 *   alpha.png     8×8：左半全透明，右半红色 alpha 128（直通 alpha）
 *   anim.gif      8×8 两帧：第一帧红、第二帧蓝（第一阶段只解首帧）
 *   photo.heic    16×8：左红右蓝
 *   photo.webp    16×8：左绿右蓝（系统 ImageIO 不能写 WebP 时退回 cwebp，见输出提示）
 *   corrupt.png   PNG 签名 + IHDR 之后的数据被截断改坏
 *   truncated.png 只有 PNG 签名与半个 IHDR（20 字节）
 *   bands.png     24×8 红绿蓝三等分竖条（头像填满裁切后只剩中间的绿色）
 *   garbage.bin   不是任何图片格式的字节
 *   face.png      64×64 头像示意：渐变底 + 中心浅色圆（cui_shot 头像场景用） */
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

typedef struct { uint8_t r, g, b, a; } px;

static CGImageRef make_image(int w, int h, px (^fill)(int x, int y)) {
    uint8_t *buf = calloc((size_t)w * h * 4, 1);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            px p = fill(x, y);
            uint8_t *d = buf + ((size_t)y * w + x) * 4;
            /* 位图上下文只支持预乘 alpha：按预乘写入，导出时 ImageIO 还原为直通 alpha */
            d[0] = (uint8_t)((p.r * p.a + 127) / 255);
            d[1] = (uint8_t)((p.g * p.a + 127) / 255);
            d[2] = (uint8_t)((p.b * p.a + 127) / 255);
            d[3] = p.a;
        }
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(buf, (size_t)w, (size_t)h, 8, (size_t)w * 4, cs,
                                             kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
    free(buf);
    return img;
}

static bool write_images(NSString *path, CFStringRef type, CGImageRef *imgs, int n, NSDictionary *props,
                         NSDictionary *frame_props) {
    NSURL *url = [NSURL fileURLWithPath:path];
    CGImageDestinationRef d = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, type, (size_t)n, NULL);
    if (!d) return false;
    if (props) CGImageDestinationSetProperties(d, (__bridge CFDictionaryRef)props);
    for (int i = 0; i < n; i++) CGImageDestinationAddImage(d, imgs[i], (__bridge CFDictionaryRef)frame_props);
    bool ok = CGImageDestinationFinalize(d);
    CFRelease(d);
    return ok;
}

static const px RED = { 255, 0, 0, 255 }, GREEN = { 0, 255, 0, 255 }, BLUE = { 0, 0, 255, 255 },
                WHITE = { 255, 255, 255, 255 };

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc < 2) {
            fprintf(stderr, "用法：%s <输出目录>\n", argv[0]);
            return 2;
        }
        NSString *dir = [NSString stringWithUTF8String:argv[1]];
        [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
        int fails = 0;

        CGImageRef q = make_image(32, 16, ^px(int x, int y) {
            if (y < 8) return x < 16 ? RED : GREEN;
            return x < 16 ? BLUE : WHITE;
        });
        if (!write_images([dir stringByAppendingPathComponent:@"orient6.jpg"], CFSTR("public.jpeg"), &q, 1, nil,
                          @{ (id)kCGImagePropertyOrientation : @6, (id)kCGImageDestinationLossyCompressionQuality : @0.95 }))
            fails++;
        CGImageRelease(q);

        CGImageRef a = make_image(8, 8, ^px(int x, int y) {
            (void)y;
            return x < 4 ? (px){ 0, 0, 0, 0 } : (px){ 255, 0, 0, 128 };
        });
        if (!write_images([dir stringByAppendingPathComponent:@"alpha.png"], CFSTR("public.png"), &a, 1, nil, nil)) fails++;
        CGImageRelease(a);

        CGImageRef frames[2] = { make_image(8, 8, ^px(int x, int y) { (void)x; (void)y; return RED; }),
                                 make_image(8, 8, ^px(int x, int y) { (void)x; (void)y; return BLUE; }) };
        NSDictionary *gif_file = @{ (id)kCGImagePropertyGIFDictionary : @{ (id)kCGImagePropertyGIFLoopCount : @0 } };
        NSDictionary *gif_frame = @{ (id)kCGImagePropertyGIFDictionary : @{ (id)kCGImagePropertyGIFDelayTime : @0.2 } };
        if (!write_images([dir stringByAppendingPathComponent:@"anim.gif"], CFSTR("com.compuserve.gif"), frames, 2, gif_file,
                          gif_frame))
            fails++;
        CGImageRelease(frames[0]);
        CGImageRelease(frames[1]);

        CGImageRef hh = make_image(16, 8, ^px(int x, int y) { (void)y; return x < 8 ? RED : BLUE; });
        if (!write_images([dir stringByAppendingPathComponent:@"photo.heic"], CFSTR("public.heic"), &hh, 1, nil,
                          @{ (id)kCGImageDestinationLossyCompressionQuality : @0.95 }))
            fails++;
        CGImageRelease(hh);

        CGImageRef ww = make_image(16, 8, ^px(int x, int y) { (void)y; return x < 8 ? GREEN : BLUE; });
        NSString *webp = [dir stringByAppendingPathComponent:@"photo.webp"];
        if (!write_images(webp, CFSTR("org.webmproject.webp"), &ww, 1, nil, @{ (id)kCGImageDestinationLossyCompressionQuality : @1.0 })) {
            NSString *src = [dir stringByAppendingPathComponent:@"webp-src.png"];
            write_images(src, CFSTR("public.png"), &ww, 1, nil, nil);
            printf("ImageIO 不能写 WebP：请运行 cwebp -lossless %s -o %s && rm %s\n", src.UTF8String, webp.UTF8String,
                   src.UTF8String);
        }
        CGImageRelease(ww);

        CGImageRef face = make_image(64, 64, ^px(int x, int y) {
            int dx = x - 32, dy = y - 26;
            if (dx * dx + dy * dy < 13 * 13) return (px){ 255, 236, 210, 255 };
            if (y > 44 && (x - 32) * (x - 32) < (64 - y) * (64 - y) * 2 + 200) return (px){ 255, 236, 210, 255 };
            return (px){ (uint8_t)(40 + y * 2), (uint8_t)(120 + x), 200, 255 };
        });
        if (!write_images([dir stringByAppendingPathComponent:@"face.png"], CFSTR("public.png"), &face, 1, nil, nil)) fails++;
        CGImageRelease(face);

        CGImageRef bands = make_image(24, 8, ^px(int x, int y) {
            (void)y;
            return x < 8 ? (px){ 255, 0, 0, 255 } : x < 16 ? (px){ 0, 255, 0, 255 } : (px){ 0, 0, 255, 255 };
        });
        if (!write_images([dir stringByAppendingPathComponent:@"bands.png"], CFSTR("public.png"), &bands, 1, nil, nil)) fails++;
        CGImageRelease(bands);

        /* 损坏的 PNG：合法签名与 IHDR 之后接一段错误的 IDAT（CRC 与压缩数据都不对） */
        static const uint8_t bad[] = {
            0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 8, 0, 0, 0, 8, 8, 6, 0, 0, 0,
            0x6d, 0x88, 0x0e, 0x2e, 0, 0, 0, 10, 'I', 'D', 'A', 'T', 0xde, 0xad, 0xbe, 0xef, 1, 2, 3, 4, 5, 6, 0, 0, 0, 0,
        };
        [[NSData dataWithBytes:bad length:sizeof bad] writeToFile:[dir stringByAppendingPathComponent:@"corrupt.png"] atomically:YES];
        /* 截断的 PNG：只到 IHDR 的前 4 字节（WIC 不校验 IDAT，corrupt.png 在 Windows 上会被宽松解出，两端一致失败靠这张） */
        [[NSData dataWithBytes:bad length:20] writeToFile:[dir stringByAppendingPathComponent:@"truncated.png"] atomically:YES];
        static const char junk[] = "this is not an image, just some bytes 0123456789";
        [[NSData dataWithBytes:junk length:sizeof junk - 1] writeToFile:[dir stringByAppendingPathComponent:@"garbage.bin"]
                                                             atomically:YES];
        printf("写出到 %s，失败 %d 个\n", argv[1], fails);
        return fails ? 1 : 0;
    }
}
