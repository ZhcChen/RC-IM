/* 音视频（022 T095）测试样本生成器：只用系统 AVFoundation / AudioToolbox（开发期工具，不随包分发）。
 * 产物入库在 desktop/tests/fixtures/ui/media/，每个十几 KB；改样本时重新运行并更新测试里的期望。
 *
 *   clang -fobjc-arc -framework Foundation -framework AVFoundation -framework CoreMedia -framework CoreVideo \
 *         -framework AudioToolbox -framework CoreGraphics desktop/tools/gen_media_samples.m -o .claude/scratch/gen_media_samples
 *   .claude/scratch/gen_media_samples desktop/tests/fixtures/ui/media
 *
 * 样本：
 *   clip.mp4   H.264 320×180、10 fps、2 秒 + AAC 单声道 44.1 kHz 440 Hz 正弦（音量很小）。前 1 秒红底、后 1 秒蓝底；
 *              每帧左上 32×32 白块（首帧缩略图按它与底色判断）
 *   rot90.mp4  H.264 存储 160×96、1 秒，轨道 preferredTransform 顺时针 90°（手机竖拍）：显示为 96×160；存储画面左半红、
 *              右半绿 → 转正后上半红、下半绿
 *   voice.m4a  AAC-LC 44.1 kHz 单声道 1.5 秒 440 Hz（与移动端语音同格式）
 *   noaudio.txt 不是媒体文件 */
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#include <math.h>

typedef void (^painter)(uint8_t *bgra, size_t stride, int w, int h, int frame);

static CMSampleBufferRef audio_buffer(int64_t start, int n, int rate) {
    int16_t *pcm = malloc((size_t)n * 2);
    for (int i = 0; i < n; i++) pcm[i] = (int16_t)(1500 * sin(2 * M_PI * 440.0 * (double)(start + i) / rate));
    CMBlockBufferRef bb = NULL;
    CMBlockBufferCreateWithMemoryBlock(NULL, pcm, (size_t)n * 2, kCFAllocatorMalloc, NULL, 0, (size_t)n * 2, 0, &bb);
    AudioStreamBasicDescription asbd = { 0 };
    asbd.mSampleRate = rate;
    asbd.mFormatID = kAudioFormatLinearPCM;
    asbd.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    asbd.mChannelsPerFrame = 1;
    asbd.mBitsPerChannel = 16;
    asbd.mBytesPerFrame = 2;
    asbd.mFramesPerPacket = 1;
    asbd.mBytesPerPacket = 2;
    CMAudioFormatDescriptionRef fd = NULL;
    CMAudioFormatDescriptionCreate(NULL, &asbd, 0, NULL, 0, NULL, NULL, &fd);
    CMSampleBufferRef sb = NULL;
    CMAudioSampleBufferCreateReadyWithPacketDescriptions(NULL, bb, fd, n, CMTimeMake(start, rate), NULL, &sb);
    CFRelease(fd);
    CFRelease(bb);
    return sb;
}

static bool write_video(NSString *path, int w, int h, int frames, int fps, CGAffineTransform t, bool audio, painter paint) {
    [[NSFileManager defaultManager] removeItemAtPath:path error:nil];
    NSError *e = nil;
    AVAssetWriter *wr = [AVAssetWriter assetWriterWithURL:[NSURL fileURLWithPath:path] fileType:AVFileTypeMPEG4 error:&e];
    if (!wr) return false;
    AVAssetWriterInput *vin = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo
        outputSettings:@{ AVVideoCodecKey : AVVideoCodecTypeH264, AVVideoWidthKey : @(w), AVVideoHeightKey : @(h),
                          AVVideoCompressionPropertiesKey : @{ AVVideoAverageBitRateKey : @(60000), AVVideoMaxKeyFrameIntervalKey : @(fps) } }];
    vin.transform = t;
    vin.expectsMediaDataInRealTime = NO;
    AVAssetWriterInputPixelBufferAdaptor *ad = [AVAssetWriterInputPixelBufferAdaptor
        assetWriterInputPixelBufferAdaptorWithAssetWriterInput:vin
                                   sourcePixelBufferAttributes:@{ (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
                                                                  (id)kCVPixelBufferWidthKey : @(w), (id)kCVPixelBufferHeightKey : @(h) }];
    [wr addInput:vin];
    AVAssetWriterInput *ain = nil;
    if (audio) {
        ain = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio
            outputSettings:@{ AVFormatIDKey : @(kAudioFormatMPEG4AAC), AVSampleRateKey : @44100, AVNumberOfChannelsKey : @1,
                              AVEncoderBitRateKey : @32000 }];
        ain.expectsMediaDataInRealTime = NO;
        [wr addInput:ain];
    }
    [wr startWriting];
    [wr startSessionAtSourceTime:kCMTimeZero];
    for (int f = 0; f < frames; f++) {
        while (!vin.readyForMoreMediaData) [NSThread sleepForTimeInterval:0.01];
        CVPixelBufferRef pb = NULL;
        CVPixelBufferPoolCreatePixelBuffer(NULL, ad.pixelBufferPool, &pb);
        CVPixelBufferLockBaseAddress(pb, 0);
        paint(CVPixelBufferGetBaseAddress(pb), CVPixelBufferGetBytesPerRow(pb), w, h, f);
        CVPixelBufferUnlockBaseAddress(pb, 0);
        [ad appendPixelBuffer:pb withPresentationTime:CMTimeMake(f, fps)];
        CVPixelBufferRelease(pb);
    }
    [vin markAsFinished];
    if (ain) {
        int rate = 44100, total = rate * frames / fps;
        for (int s = 0; s < total; s += 4096) {
            while (!ain.readyForMoreMediaData) [NSThread sleepForTimeInterval:0.01];
            CMSampleBufferRef sb = audio_buffer(s, total - s < 4096 ? total - s : 4096, rate);
            [ain appendSampleBuffer:sb];
            CFRelease(sb);
        }
        [ain markAsFinished];
    }
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    [wr finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(sem); }];
    dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
    if (wr.status != AVAssetWriterStatusCompleted) fprintf(stderr, "写入失败 %s: %s\n", path.UTF8String, wr.error.description.UTF8String);
    return wr.status == AVAssetWriterStatusCompleted;
}

static void fill(uint8_t *p, size_t stride, int x0, int y0, int x1, int y1, uint8_t r, uint8_t g, uint8_t b) {
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            uint8_t *q = p + (size_t)y * stride + (size_t)x * 4;
            q[0] = b, q[1] = g, q[2] = r, q[3] = 255;
        }
}

static bool write_voice(NSString *path) {
    int rate = 44100, n = rate * 3 / 2;
    int16_t *pcm = malloc((size_t)n * 2);
    for (int i = 0; i < n; i++) pcm[i] = (int16_t)(8000 * sin(2 * M_PI * 440.0 * i / rate));
    [[NSFileManager defaultManager] removeItemAtPath:path error:nil];
    AudioStreamBasicDescription aac = { 0 }, in = { 0 };
    aac.mSampleRate = rate;
    aac.mFormatID = kAudioFormatMPEG4AAC;
    aac.mChannelsPerFrame = 1;
    in.mSampleRate = rate;
    in.mFormatID = kAudioFormatLinearPCM;
    in.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    in.mChannelsPerFrame = 1;
    in.mBitsPerChannel = 16;
    in.mBytesPerFrame = in.mBytesPerPacket = 2;
    in.mFramesPerPacket = 1;
    ExtAudioFileRef f = NULL;
    if (ExtAudioFileCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path], kAudioFileM4AType, &aac, NULL, kAudioFileFlags_EraseFile, &f))
        return false;
    ExtAudioFileSetProperty(f, kExtAudioFileProperty_ClientDataFormat, sizeof in, &in);
    AudioBufferList bl = { 1, { { 1, (UInt32)n * 2, pcm } } };
    OSStatus st = ExtAudioFileWrite(f, (UInt32)n, &bl);
    ExtAudioFileDispose(f);
    free(pcm);
    return st == noErr;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc < 2) {
            fprintf(stderr, "用法：gen_media_samples <输出目录>\n");
            return 2;
        }
        NSString *dir = [NSString stringWithUTF8String:argv[1]];
        [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
        bool ok = write_video([dir stringByAppendingPathComponent:@"clip.mp4"], 320, 180, 20, 10, CGAffineTransformIdentity, true,
                              ^(uint8_t *p, size_t st, int w, int h, int f) {
                                bool red = f < 10;
                                fill(p, st, 0, 0, w, h, red ? 220 : 30, red ? 40 : 60, red ? 40 : 220);
                                fill(p, st, 0, 0, 32, 32, 255, 255, 255);
                              });
        ok = write_video([dir stringByAppendingPathComponent:@"rot90.mp4"], 160, 96, 10, 10, CGAffineTransformMakeRotation(M_PI_2), false,
                         ^(uint8_t *p, size_t st, int w, int h, int f) {
                           (void)f;
                           fill(p, st, 0, 0, w / 2, h, 220, 40, 40);
                           fill(p, st, w / 2, 0, w, h, 40, 200, 40);
                         }) && ok;
        ok = write_voice([dir stringByAppendingPathComponent:@"voice.m4a"]) && ok;
        [@"not media\n" writeToFile:[dir stringByAppendingPathComponent:@"noaudio.txt"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
        printf("%s\n", ok ? "完成" : "有失败");
        return ok ? 0 : 1;
    }
}
