/* 平台音视频层 macOS 实现（022 T095）：AVFoundation / AudioToolbox。见 media.h。
 *   - 探测：AVURLAsset 异步加载 duration 与轨道（信号量等完成）；画面尺寸按 preferredTransform 转正。
 *   - 取帧 / 缩略图：AVAssetImageGenerator（appliesPreferredTrackTransform、maximumSize），JPEG 经 ImageIO 写出。
 *   - 播放：AVPlayer + AVPlayerItemVideoOutput（32BGRA），界面每帧取新帧；旋转按轨道的 preferredTransform 转正。
 *   - 录音：AVAudioRecorder（AAC-LC 44.1 kHz 单声道 96 kbps，同 iOS VoiceMediaControllers），开计量取音量。
 *   - 编码：ExtAudioFile（kAudioFileM4AType + kAudioFormatMPEG4AAC）。 */
/* zig 自带的 AvailabilityInternal.h 比本机 SDK 旧，不认识新 SDK 头文件里的 anyappleos 平台：按 macOS 处理（只影响我们不用的
 * 新接口的可用性标注） */
#include <os/availability.h>
#ifndef __API_AVAILABLE_PLATFORM_anyappleos
#define __API_AVAILABLE_PLATFORM_anyappleos(x) macos, introduced = x
#define __API_DEPRECATED_PLATFORM_anyappleos(x, y) macos, introduced = x, deprecated = y
#define __API_UNAVAILABLE_PLATFORM_anyappleos macos, unavailable
#endif
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "media.h"

#pragma clang diagnostic ignored "-Wdeprecated-declarations" /* AVAsset 的同步属性在加载完成后读取是安全的 */

const char *plat_media_backend(void) { return "AVFoundation"; }
bool plat_media_available(void) { return true; }

static NSURL *file_url(const char *path) {
    if (!path || !*path) return nil;
    return [NSURL fileURLWithFileSystemRepresentation:path isDirectory:NO relativeToURL:nil];
}

/* 加载 asset 的 duration / tracks（本地文件很快；最多等 10 秒） */
static AVURLAsset *load_asset(const char *path, int *err) {
    *err = PLAT_MEDIA_OK;
    if (!path || access(path, R_OK) != 0) {
        *err = PLAT_MEDIA_IO;
        return nil;
    }
    AVURLAsset *a = [AVURLAsset URLAssetWithURL:file_url(path) options:@{ AVURLAssetPreferPreciseDurationAndTimingKey : @YES }];
    if (!a) {
        *err = PLAT_MEDIA_UNSUPPORTED;
        return nil;
    }
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    [a loadValuesAsynchronouslyForKeys:@[ @"duration", @"tracks", @"playable" ]
                     completionHandler:^{
                       dispatch_semaphore_signal(sem);
                     }];
    if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) != 0) {
        [a cancelLoading];
        *err = PLAT_MEDIA_FAILED;
        return nil;
    }
    NSError *e = nil;
    if ([a statusOfValueForKey:@"tracks" error:&e] != AVKeyValueStatusLoaded) {
        *err = PLAT_MEDIA_UNSUPPORTED;
        return nil;
    }
    return a;
}

/* preferredTransform → EXIF 方向（1 正常、6 顺时针 90、3 180、8 逆时针 90） */
static int orient_of(CGAffineTransform t) {
    if (fabs(t.a) < 0.5 && t.b > 0.5 && t.c < -0.5) return 6;
    if (t.a < -0.5 && t.d < -0.5) return 3;
    if (fabs(t.a) < 0.5 && t.b < -0.5 && t.c > 0.5) return 8;
    return 1;
}

int plat_media_probe(const char *path, plat_media_info *out) {
    memset(out, 0, sizeof *out);
    out->duration_ms = -1;
    int err;
    @autoreleasepool {
        AVURLAsset *a = load_asset(path, &err);
        if (!a) return err;
        NSArray<AVAssetTrack *> *v = [a tracksWithMediaType:AVMediaTypeVideo];
        NSArray<AVAssetTrack *> *s = [a tracksWithMediaType:AVMediaTypeAudio];
        if (!v.count && !s.count) return PLAT_MEDIA_UNSUPPORTED;
        CMTime d = a.duration;
        if (CMTIME_IS_NUMERIC(d) && d.timescale > 0) out->duration_ms = (int64_t)llround(CMTimeGetSeconds(d) * 1000.0);
        out->has_audio = s.count > 0;
        if (v.count) {
            AVAssetTrack *t = v[0];
            CGSize sz = CGSizeApplyAffineTransform(t.naturalSize, t.preferredTransform);
            out->has_video = true;
            out->width = (int)lround(fabs(sz.width));
            out->height = (int)lround(fabs(sz.height));
        }
    }
    return PLAT_MEDIA_OK;
}

/* 取帧结果的共享盒：回调线程与等待超时的调用线程都可能碰它，所以放在堆上（ARC 管生命周期）、用 @synchronized 保护。
 * 超时后置 abandoned，迟到的回调不再 retain；已经 retain 的在放弃时释放，不泄漏。 */
@interface FrameBox : NSObject {
  @public
    CGImageRef img;
    BOOL abandoned;
}
@end
@implementation FrameBox
- (void)dealloc {
    if (img) CGImageRelease(img);
}
@end

/* 同步取一帧 CGImage（调用方 CGImageRelease） */
static CGImageRef frame_image(const char *path, int64_t at_ms, int max_px, int *err) {
    AVURLAsset *a = load_asset(path, err);
    if (!a) return NULL;
    if (![a tracksWithMediaType:AVMediaTypeVideo].count) {
        *err = PLAT_MEDIA_UNSUPPORTED;
        return NULL;
    }
    AVAssetImageGenerator *g = [AVAssetImageGenerator assetImageGeneratorWithAsset:a];
    g.appliesPreferredTrackTransform = YES;
    if (max_px > 0) g.maximumSize = CGSizeMake(max_px, max_px);
    g.requestedTimeToleranceBefore = kCMTimeZero;
    g.requestedTimeToleranceAfter = CMTimeMake(1, 2);
    FrameBox *box = [FrameBox new];
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    [g generateCGImageAsynchronouslyForTime:CMTimeMake(at_ms > 0 ? at_ms : 0, 1000)
                          completionHandler:^(CGImageRef im, CMTime actual, NSError *e) {
                            (void)actual;
                            (void)e;
                            @synchronized(box) {
                                if (im && !box->abandoned) box->img = CGImageRetain(im);
                            }
                            dispatch_semaphore_signal(sem);
                          }];
    if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC)) != 0) {
        [g cancelAllCGImageGeneration];
        @synchronized(box) {
            box->abandoned = YES;   /* 之后到的回调不再 retain；已经 retain 的由 box 的 dealloc 释放 */
        }
        *err = PLAT_MEDIA_FAILED;
        return NULL;
    }
    CGImageRef img = NULL;
    @synchronized(box) {
        img = box->img;
        box->img = NULL;   /* 所有权交给调用方 */
    }
    if (!img) *err = PLAT_MEDIA_UNSUPPORTED;
    return img;
}

int plat_media_frame(const char *path, int64_t at_ms, int max_px, plat_image *out) {
    memset(out, 0, sizeof *out);
    int err = PLAT_MEDIA_OK;
    @autoreleasepool {
        CGImageRef img = frame_image(path, at_ms, max_px, &err);
        if (!img) return err;
        int w = (int)CGImageGetWidth(img), h = (int)CGImageGetHeight(img);
        int fw, fh;
        plat_image_fit(w, h, max_px, &fw, &fh);
        uint8_t *px = calloc((size_t)fw * (size_t)fh, 4);
        if (!px) {
            CGImageRelease(img);
            return PLAT_MEDIA_NOMEM;
        }
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx = CGBitmapContextCreate(px, (size_t)fw, (size_t)fh, 8, (size_t)fw * 4, cs,
                                                 (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(cs);
        if (!ctx) {
            free(px);
            CGImageRelease(img);
            return PLAT_MEDIA_FAILED;
        }
        CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
        CGContextDrawImage(ctx, CGRectMake(0, 0, fw, fh), img);
        CGContextRelease(ctx);
        CGImageRelease(img);
        plat_image_unpremultiply(px, (size_t)fw * (size_t)fh);
        out->w = fw;
        out->h = fh;
        out->rgba = px;
    }
    return PLAT_MEDIA_OK;
}

static bool write_jpeg(CGImageRef img, const char *dst, float q) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)dst, (CFIndex)strlen(dst), false);
    if (!url) return false;
    CGImageDestinationRef d = CGImageDestinationCreateWithURL(url, CFSTR("public.jpeg"), 1, NULL);
    CFRelease(url);
    if (!d) return false;
    NSDictionary *opts = @{ (id)kCGImageDestinationLossyCompressionQuality : @(q) };
    CGImageDestinationAddImage(d, img, (__bridge CFDictionaryRef)opts);
    bool ok = CGImageDestinationFinalize(d);
    CFRelease(d);
    return ok;
}

int plat_media_thumbnail(const char *src, const char *dst, int max_px, float quality, uint64_t *size) {
    if (size) *size = 0;
    if (!dst || !*dst) return PLAT_MEDIA_IO;
    int err = PLAT_MEDIA_OK;
    @autoreleasepool {
        CGImageRef img = frame_image(src, 0, max_px, &err);
        if (!img) return err;
        float qs[2] = { quality, quality * 0.6f };
        int rc = PLAT_MEDIA_FAILED;
        for (int i = 0; i < 2; i++) {
            if (!write_jpeg(img, dst, qs[i])) {
                rc = PLAT_MEDIA_IO;
                break;
            }
            struct stat st;
            if (stat(dst, &st) != 0) {
                rc = PLAT_MEDIA_IO;
                break;
            }
            if ((uint64_t)st.st_size <= PLAT_VIDEO_THUMB_MAX_BYTES) {
                if (size) *size = (uint64_t)st.st_size;
                rc = PLAT_MEDIA_OK;
                break;
            }
        }
        CGImageRelease(img);
        if (rc != PLAT_MEDIA_OK) unlink(dst);
        return rc;
    }
}

int plat_media_aac_encode(const char *dst, const int16_t *pcm, size_t frames, int rate) {
    if (!dst || !*dst || !pcm || !frames || rate <= 0) return PLAT_MEDIA_IO;
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)dst, (CFIndex)strlen(dst), false);
    if (!url) return PLAT_MEDIA_IO;
    AudioStreamBasicDescription aac = { 0 };
    aac.mSampleRate = rate;
    aac.mFormatID = kAudioFormatMPEG4AAC;
    aac.mChannelsPerFrame = 1;
    ExtAudioFileRef f = NULL;
    OSStatus st = ExtAudioFileCreateWithURL(url, kAudioFileM4AType, &aac, NULL, kAudioFileFlags_EraseFile, &f);
    CFRelease(url);
    if (st != noErr || !f) return PLAT_MEDIA_IO;
    AudioStreamBasicDescription in = { 0 };
    in.mSampleRate = rate;
    in.mFormatID = kAudioFormatLinearPCM;
    in.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    in.mChannelsPerFrame = 1;
    in.mBitsPerChannel = 16;
    in.mBytesPerFrame = 2;
    in.mFramesPerPacket = 1;
    in.mBytesPerPacket = 2;
    int rc = PLAT_MEDIA_OK;
    if (ExtAudioFileSetProperty(f, kExtAudioFileProperty_ClientDataFormat, sizeof in, &in) != noErr) rc = PLAT_MEDIA_UNSUPPORTED;
    if (rc == PLAT_MEDIA_OK) { /* 码率同 Android 96 kbps（设不上不算失败：编码器按默认） */
        AudioConverterRef conv = NULL;
        UInt32 sz = sizeof conv;
        if (ExtAudioFileGetProperty(f, kExtAudioFileProperty_AudioConverter, &sz, &conv) == noErr && conv) {
            UInt32 br = PLAT_VOICE_BITRATE;
            if (AudioConverterSetProperty(conv, kAudioConverterEncodeBitRate, sizeof br, &br) == noErr) {
                CFArrayRef cfg = NULL;
                ExtAudioFileSetProperty(f, kExtAudioFileProperty_ConverterConfig, sizeof cfg, &cfg);
            }
        }
    }
    for (size_t off = 0; rc == PLAT_MEDIA_OK && off < frames;) {
        UInt32 n = (UInt32)(frames - off > 4096 ? 4096 : frames - off);
        AudioBufferList bl;
        bl.mNumberBuffers = 1;
        bl.mBuffers[0].mNumberChannels = 1;
        bl.mBuffers[0].mDataByteSize = n * 2;
        bl.mBuffers[0].mData = (void *)(pcm + off);
        if (ExtAudioFileWrite(f, n, &bl) != noErr) rc = PLAT_MEDIA_FAILED;
        off += n;
    }
    if (ExtAudioFileDispose(f) != noErr && rc == PLAT_MEDIA_OK) rc = PLAT_MEDIA_FAILED;
    if (rc != PLAT_MEDIA_OK) unlink(dst);
    return rc;
}

/* ---- 播放器 ---- */
struct plat_player {
    __strong AVPlayer *player;
    __strong AVPlayerItem *item;
    __strong AVPlayerItemVideoOutput *out;
    bool video;
    int orient;
    int64_t dur_ms;
    bool want_play; /* play 之后到 rate 变 0：播完（rate 为 0 且到了末尾）为 ENDED */
    uint8_t *buf;
    int w, h;
};

plat_player *plat_player_open(const char *path, bool video, int *err) {
    int e = PLAT_MEDIA_OK;
    plat_player *p = NULL;
    @autoreleasepool {
        AVURLAsset *a = load_asset(path, &e);
        if (!a) {
            if (err) *err = e;
            return NULL;
        }
        NSArray<AVAssetTrack *> *vt = [a tracksWithMediaType:AVMediaTypeVideo];
        if (!vt.count && ![a tracksWithMediaType:AVMediaTypeAudio].count) {
            if (err) *err = PLAT_MEDIA_UNSUPPORTED;
            return NULL;
        }
        p = calloc(1, sizeof *p);
        if (!p) {
            if (err) *err = PLAT_MEDIA_NOMEM;
            return NULL;
        }
        p->video = video && vt.count > 0;
        p->orient = p->video ? orient_of(vt[0].preferredTransform) : 1;
        CMTime d = a.duration;
        p->dur_ms = CMTIME_IS_NUMERIC(d) && d.timescale > 0 ? (int64_t)llround(CMTimeGetSeconds(d) * 1000.0) : -1;
        p->item = [AVPlayerItem playerItemWithAsset:a];
        if (p->video) {
            p->out = [[AVPlayerItemVideoOutput alloc]
                initWithPixelBufferAttributes:@{ (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA) }];
            [p->item addOutput:p->out];
        }
        p->player = [AVPlayer playerWithPlayerItem:p->item];
        p->player.actionAtItemEnd = AVPlayerActionAtItemEndPause;
    }
    if (err) *err = PLAT_MEDIA_OK;
    return p;
}

void plat_player_close(plat_player *p) {
    if (!p) return;
    @autoreleasepool {
        [p->player pause];
        [p->player replaceCurrentItemWithPlayerItem:nil];
        p->player = nil;
        p->item = nil;
        p->out = nil;
    }
    free(p->buf);
    free(p);
}

static bool at_end(plat_player *p) {
    int64_t pos = plat_player_position(p), d = plat_player_duration(p);
    return d > 0 && pos >= d - 40;
}

void plat_player_play(plat_player *p) {
    if (!p) return;
    if (at_end(p)) [p->player seekToTime:kCMTimeZero toleranceBefore:kCMTimeZero toleranceAfter:kCMTimeZero];
    p->want_play = true;
    [p->player play];
}

void plat_player_pause(plat_player *p) {
    if (!p) return;
    p->want_play = false;
    [p->player pause];
}

void plat_player_seek(plat_player *p, int64_t ms) {
    if (!p) return;
    [p->player seekToTime:CMTimeMake(ms < 0 ? 0 : ms, 1000) toleranceBefore:kCMTimeZero toleranceAfter:kCMTimeZero];
}

void plat_player_set_volume(plat_player *p, float v) {
    if (p) p->player.volume = v < 0 ? 0 : v > 1 ? 1 : v;
}

int plat_player_state(plat_player *p) {
    if (!p) return PLAT_PLAYER_FAILED;
    AVPlayerItemStatus s = p->item.status;
    if (s == AVPlayerItemStatusFailed || p->player.status == AVPlayerStatusFailed) return PLAT_PLAYER_FAILED;
    if (s != AVPlayerItemStatusReadyToPlay) return PLAT_PLAYER_LOADING;
    if (p->player.rate > 0) return PLAT_PLAYER_PLAYING;
    if (p->want_play && at_end(p)) return PLAT_PLAYER_ENDED;
    if (p->want_play && p->player.timeControlStatus == AVPlayerTimeControlStatusWaitingToPlayAtSpecifiedRate) return PLAT_PLAYER_PLAYING;
    return PLAT_PLAYER_PAUSED;
}

int64_t plat_player_position(plat_player *p) {
    if (!p) return 0;
    CMTime t = p->player.currentTime;
    return CMTIME_IS_NUMERIC(t) && t.timescale > 0 ? (int64_t)llround(CMTimeGetSeconds(t) * 1000.0) : 0;
}

int64_t plat_player_duration(plat_player *p) {
    if (!p) return -1;
    CMTime d = p->item.duration;
    if (CMTIME_IS_NUMERIC(d) && d.timescale > 0) return (int64_t)llround(CMTimeGetSeconds(d) * 1000.0);
    return p->dur_ms;
}

bool plat_player_frame(plat_player *p, int *w, int *h, const uint8_t **rgba) {
    if (!p || !p->out) return false;
    bool got = false;
    @autoreleasepool {
        CMTime t = p->item.currentTime;
        if (![p->out hasNewPixelBufferForItemTime:t]) return false;
        CVPixelBufferRef pb = [p->out copyPixelBufferForItemTime:t itemTimeForDisplay:NULL];
        if (!pb) return false;
        CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
        int bw = (int)CVPixelBufferGetWidth(pb), bh = (int)CVPixelBufferGetHeight(pb);
        size_t stride = CVPixelBufferGetBytesPerRow(pb);
        const uint8_t *src = CVPixelBufferGetBaseAddress(pb);
        uint8_t *tmp = src && bw > 0 && bh > 0 ? malloc((size_t)bw * (size_t)bh * 4) : NULL;
        if (tmp) {
            for (int y = 0; y < bh; y++) {
                const uint8_t *s = src + (size_t)y * stride;
                uint8_t *d = tmp + (size_t)y * (size_t)bw * 4;
                for (int x = 0; x < bw; x++, s += 4, d += 4) {
                    d[0] = s[2];
                    d[1] = s[1];
                    d[2] = s[0];
                    d[3] = 255;
                }
            }
        }
        CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
        CVPixelBufferRelease(pb);
        if (tmp) {
            int ow = bw, oh = bh;
            uint8_t *o = p->orient != 1 ? plat_image_orient(tmp, bw, bh, p->orient, &ow, &oh) : tmp;
            if (o != tmp) free(tmp);
            if (o) {
                free(p->buf);
                p->buf = o;
                p->w = ow;
                p->h = oh;
                got = true;
            }
        }
    }
    if (got) {
        *w = p->w;
        *h = p->h;
        *rgba = p->buf;
    }
    return got;
}

void plat_media_pump(double seconds) { CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds > 0 ? seconds : 0, false); }

/* ---- 录音 ---- */
int plat_mic_permission(void) {
    AVAuthorizationStatus s = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    return s == AVAuthorizationStatusAuthorized ? PLAT_MIC_GRANTED
         : s == AVAuthorizationStatusNotDetermined ? PLAT_MIC_UNKNOWN : PLAT_MIC_DENIED;
}

void plat_mic_request(void) {
    if (plat_mic_permission() != PLAT_MIC_UNKNOWN) return;
    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL granted) { (void)granted; }];
}

struct plat_recorder {
    __strong AVAudioRecorder *rec;
    char path[1024];
};

plat_recorder *plat_rec_start(const char *dst, int *err) {
    if (err) *err = PLAT_MEDIA_OK;
    if (!dst || !dst[0] || strlen(dst) >= 1024) {   /* 空路径、过长：先于权限判断，不必弹授权就能拒绝 */
        if (err) *err = PLAT_MEDIA_IO;
        return NULL;
    }
    int perm = plat_mic_permission();
    if (perm != PLAT_MIC_GRANTED) {
        if (err) *err = PLAT_MEDIA_DENIED;
        return NULL;
    }
    plat_recorder *r = calloc(1, sizeof *r);
    if (!r) {
        if (err) *err = PLAT_MEDIA_NOMEM;
        return NULL;
    }
    snprintf(r->path, sizeof r->path, "%s", dst);
    @autoreleasepool {
        NSDictionary *set = @{
            AVFormatIDKey : @(kAudioFormatMPEG4AAC),
            AVSampleRateKey : @(PLAT_VOICE_RATE),
            AVNumberOfChannelsKey : @1,
            AVEncoderAudioQualityKey : @(AVAudioQualityHigh),
            AVEncoderBitRateKey : @(PLAT_VOICE_BITRATE),
        };
        NSError *e = nil;
        r->rec = [[AVAudioRecorder alloc] initWithURL:file_url(dst) settings:set error:&e];
        if (r->rec) {
            r->rec.meteringEnabled = YES;
            if (![r->rec record]) r->rec = nil;
        }
    }
    if (!r->rec) {
        free(r);
        if (err) *err = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeAudio] ? PLAT_MEDIA_FAILED : PLAT_MEDIA_NO_DEVICE;
        return NULL;
    }
    return r;
}

float plat_rec_level(plat_recorder *r) {
    if (!r || !r->rec) return 0;
    [r->rec updateMeters];
    float db = [r->rec averagePowerForChannel:0];
    float v = (db + 50.0f) / 50.0f;
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

int64_t plat_rec_elapsed(plat_recorder *r) { return r && r->rec ? (int64_t)llround(r->rec.currentTime * 1000.0) : 0; }

int plat_rec_stop(plat_recorder *r, int64_t *duration_ms) {
    if (duration_ms) *duration_ms = 0;
    if (!r) return PLAT_MEDIA_FAILED;
    int64_t d = plat_rec_elapsed(r);
    @autoreleasepool {
        [r->rec stop];
        r->rec = nil;
    }
    plat_media_info mi;
    if (plat_media_probe(r->path, &mi) == PLAT_MEDIA_OK && mi.duration_ms > 0) d = mi.duration_ms;
    free(r);
    if (duration_ms) *duration_ms = d;
    return PLAT_MEDIA_OK;
}

void plat_rec_cancel(plat_recorder *r) {
    if (!r) return;
    @autoreleasepool {
        [r->rec stop];
        [r->rec deleteRecording];
        r->rec = nil;
    }
    unlink(r->path);
    free(r);
}

int plat_media_decode_pcm16k(const char *path, float **out_pcm, size_t *out_frames) {
    if (out_pcm) *out_pcm = NULL;
    if (out_frames) *out_frames = 0;
    if (!path || !path[0] || !out_pcm || !out_frames) return PLAT_MEDIA_IO;
    if (plat_media_wav_pcm16k(path, out_pcm, out_frames) == PLAT_MEDIA_OK) return PLAT_MEDIA_OK;
    @autoreleasepool {
        NSURL *url = file_url(path);
        if (!url) return PLAT_MEDIA_IO;
        ExtAudioFileRef ef = NULL;
        OSStatus st = ExtAudioFileOpenURL((__bridge CFURLRef)url, &ef);
        if (st != noErr || !ef) return PLAT_MEDIA_UNSUPPORTED;
        AudioStreamBasicDescription fmt = { 0 };
        fmt.mSampleRate = 16000.0;
        fmt.mFormatID = kAudioFormatLinearPCM;
        fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        fmt.mBytesPerPacket = sizeof(float);
        fmt.mFramesPerPacket = 1;
        fmt.mBytesPerFrame = sizeof(float);
        fmt.mChannelsPerFrame = 1;
        fmt.mBitsPerChannel = 32;
        st = ExtAudioFileSetProperty(ef, kExtAudioFileProperty_ClientDataFormat, sizeof fmt, &fmt);
        if (st != noErr) {
            ExtAudioFileDispose(ef);
            return PLAT_MEDIA_UNSUPPORTED;
        }
        size_t cap = 16000 * 8, len = 0;
        const size_t max_samples = 16000u * 60u * 30u;
        float *buf = malloc(cap * sizeof(float));
        if (!buf) {
            ExtAudioFileDispose(ef);
            return PLAT_MEDIA_NOMEM;
        }
        float tmp[8192];
        for (;;) {
            UInt32 nframes = (UInt32)(sizeof tmp / sizeof tmp[0]);
            AudioBufferList abl;
            abl.mNumberBuffers = 1;
            abl.mBuffers[0].mNumberChannels = 1;
            abl.mBuffers[0].mDataByteSize = sizeof tmp;
            abl.mBuffers[0].mData = tmp;
            st = ExtAudioFileRead(ef, &nframes, &abl);
            if (st != noErr) {
                free(buf);
                ExtAudioFileDispose(ef);
                return PLAT_MEDIA_FAILED;
            }
            if (nframes == 0) break;
            if (len + nframes > max_samples) nframes = (UInt32)(max_samples - len);
            if (len + nframes > cap) {
                size_t nc = cap * 2;
                while (nc < len + nframes) nc *= 2;
                float *nb = realloc(buf, nc * sizeof(float));
                if (!nb) {
                    free(buf);
                    ExtAudioFileDispose(ef);
                    return PLAT_MEDIA_NOMEM;
                }
                buf = nb;
                cap = nc;
            }
            memcpy(buf + len, tmp, nframes * sizeof(float));
            len += nframes;
            if (len >= max_samples) break;
        }
        ExtAudioFileDispose(ef);
        if (len == 0) {
            free(buf);
            return PLAT_MEDIA_UNSUPPORTED;
        }
        *out_pcm = buf;
        *out_frames = len;
        return PLAT_MEDIA_OK;
    }
}
