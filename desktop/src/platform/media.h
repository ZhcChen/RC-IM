/* 平台音视频层（022 T095，D30 已决：只用系统框架，不打包 FFmpeg）。
 *
 * 实现：media_macos.m（AVFoundation：AVURLAsset 取时长与画面尺寸、AVAssetImageGenerator 取帧、AVPlayer +
 * AVPlayerItemVideoOutput 播放、AVAudioRecorder 录音、ExtAudioFile 编码 AAC）、media_win32.c（Media Foundation：
 * IMFSourceReader 取时长 / 尺寸 / 帧、IMFMediaEngine 播放（视频经 D3D11 帧服务模式取帧）、IMFSourceReader 采集 +
 * IMFSinkWriter 编码 AAC/M4A；mfplat.dll 等按需加载，Windows N 版没有媒体功能包时一律 PLAT_MEDIA_UNAVAILABLE）、
 * media_linux.c（只保证可编译，一律不可用）。纯逻辑在 media_common.c（各平台都编译，ui_tests 测）。
 *
 * 与移动端互通（逐项核对见 docs/reviews/2026-12-08-desktop-cui-t095-media.md）：
 *   - 语音：AAC-LC、44.1 kHz、单声道、M4A 容器（iOS AVAudioRecorder / Android MediaRecorder 同参数），文件名 voice-*.m4a，
 *     mime audio/mp4，部件 type "audio"，时长 duration_ms（毫秒）；最长 60 秒（到点自动发送），最短 1 秒（同 iOS）。
 *     服务端不存波形，三端都按附件 key 生成同样的伪随机柱高（plat_voice_bars，算法同 iOS V4VoiceWaveform）。
 *   - 视频：首帧缩略图长边 480、JPEG 质量 0.7、不超过 1 MiB（同 iOS MediaThumbnailGenerator / Android）。
 *
 * 线程：probe / frame / thumbnail / aac_encode 可在任意线程同时调用（核心上传线程、测试线程）；播放器与录音器只在界面线程用。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "image.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PLAT_MEDIA_OK = 0,
    PLAT_MEDIA_UNAVAILABLE = 1, /* 系统没有媒体框架（Windows N 版未装媒体功能包、Linux） */
    PLAT_MEDIA_UNSUPPORTED = 2, /* 格式 / 编码不认识，或文件里没有要的轨道 */
    PLAT_MEDIA_IO = 3,          /* 文件打不开、写不了 */
    PLAT_MEDIA_NOMEM = 4,
    PLAT_MEDIA_DENIED = 5,      /* 麦克风权限被拒 */
    PLAT_MEDIA_NO_DEVICE = 6,   /* 没有录音设备 */
    PLAT_MEDIA_FAILED = 7,      /* 其他系统错误 */
};

/* ---- 语音参数（同 iOS / Android） ---- */
#define PLAT_VOICE_RATE 44100
#define PLAT_VOICE_BITRATE 96000
#define PLAT_VOICE_MAX_MS 60000
#define PLAT_VOICE_MIN_MS 1000
#define PLAT_VOICE_BARS 34
/* 视频缩略图（同 iOS MediaThumbnailGenerator） */
#define PLAT_VIDEO_THUMB_PX 480
#define PLAT_VIDEO_THUMB_QUALITY 0.7f
#define PLAT_VIDEO_THUMB_MAX_BYTES ((uint64_t)1 << 20)

const char *plat_media_backend(void); /* "AVFoundation" / "MediaFoundation" / "无" */
/* 媒体框架能否使用（Windows：mfplat.dll 能加载且 MFStartup 成功；N 版没装功能包为 false） */
bool plat_media_available(void);

typedef struct {
    int64_t duration_ms; /* -1 不知道 */
    int width, height;   /* 视频画面（已按旋转元数据转正），没有视频轨为 0 */
    bool has_video, has_audio;
} plat_media_info;
/* 读时长与画面尺寸（UTF-8 路径）。 */
int plat_media_probe(const char *path, plat_media_info *out);
/* 取 at_ms 处（之前最近）的一帧，转正、按 max_px 缩小（0 原尺寸，仍受 PLAT_IMG_MAX_SIDE 限制）。输出 RGBA 直通 alpha。 */
int plat_media_frame(const char *path, int64_t at_ms, int max_px, plat_image *out);
/* 首帧缩略图写成 JPEG（dst 覆盖）：长边 max_px、质量 quality（0–1）；*size 为写出的字节数。超过 PLAT_VIDEO_THUMB_MAX_BYTES
 * 时按更低质量重写一次，仍超过返回 PLAT_MEDIA_FAILED 并删掉 dst（同移动端：超了不带缩略图）。 */
int plat_media_thumbnail(const char *src, const char *dst, int max_px, float quality, uint64_t *size);
/* 把 16 位 PCM（单声道）编码成 AAC-LC / M4A（录音的编码部分；测试用合成 PCM 验证互通格式，不需要麦克风）。 */
int plat_media_aac_encode(const char *dst, const int16_t *pcm, size_t frames, int rate);

/* ---- 播放器（界面线程）：语音与视频共用；同一时间只用一个（由界面的播放控制保证） ---- */
typedef struct plat_player plat_player;
enum { PLAT_PLAYER_LOADING = 0, PLAT_PLAYER_PAUSED = 1, PLAT_PLAYER_PLAYING = 2, PLAT_PLAYER_ENDED = 3, PLAT_PLAYER_FAILED = 4 };
/* 打开（不自动播放）。video 为 false 时只放声音（不取帧）。失败返回 NULL 并写 *err（PLAT_MEDIA_*）。 */
plat_player *plat_player_open(const char *path, bool video, int *err);
void plat_player_close(plat_player *p);
void plat_player_play(plat_player *p);   /* 播完了再播从头开始 */
void plat_player_pause(plat_player *p);
void plat_player_seek(plat_player *p, int64_t ms);
void plat_player_set_volume(plat_player *p, float v); /* 0–1 */
int plat_player_state(plat_player *p);                /* PLAT_PLAYER_* */
int64_t plat_player_position(plat_player *p);         /* 毫秒 */
int64_t plat_player_duration(plat_player *p);         /* 毫秒，-1 还不知道 */
/* 视频：有新的一帧时返回 true 并给出 RGBA（直通 alpha，归播放器所有，到下一次调用前有效）。 */
bool plat_player_frame(plat_player *p, int *w, int *h, const uint8_t **rgba);
/* 没有系统事件循环时（测试、无头截图）推进框架的回调（macOS 跑一次主运行循环）；窗口程序不用调。 */
void plat_media_pump(double seconds);

/* ---- 录音（界面线程）：AAC-LC 44.1 kHz 单声道 M4A ---- */
enum { PLAT_MIC_UNKNOWN = 0, PLAT_MIC_GRANTED = 1, PLAT_MIC_DENIED = 2 };
int plat_mic_permission(void);
/* 还没决定时向系统申请（macOS 弹系统授权框，结果异步；之后再查 plat_mic_permission）；Windows 无需申请。 */
void plat_mic_request(void);
typedef struct plat_recorder plat_recorder;
plat_recorder *plat_rec_start(const char *dst, int *err);
float plat_rec_level(plat_recorder *r);        /* 当前音量 0–1（波形用） */
int64_t plat_rec_elapsed(plat_recorder *r);    /* 毫秒 */
/* 停止并写完文件；*duration_ms 为录到的时长。释放 r。 */
int plat_rec_stop(plat_recorder *r, int64_t *duration_ms);
/* 取消：停止、删掉文件、释放 r。 */
void plat_rec_cancel(plat_recorder *r);

/* ---- 纯逻辑（media_common.c） ---- */
/* 语音波形：34 根柱高 4–22（同 iOS V4VoiceWaveform.bars(seed:)，seed 为附件 key） */
void plat_voice_bars(const char *seed, float out[PLAT_VOICE_BARS]);
/* 录音计时 “0:04,2”（设计稿 fmtRec） */
void plat_fmt_rec(int64_t ms, char *out, size_t cap);
/* 播放时长 “m:ss” */
void plat_fmt_mmss(int64_t ms, char *out, size_t cap);
/* 录音按钮手势（设计稿 + 移动端）：按下开始录；HOLD_MS 内松开为“点击”，进入免按录音（显示取消 / 发送）；
 * 按住超过 HOLD_MS 再松开即发送，松开时指针离开按钮超过 CANCEL_PX 为取消。 */
#define PLAT_VOICE_HOLD_MS 400
#define PLAT_VOICE_CANCEL_PX 80.0f
enum { PLAT_VREC_KEEP = 0, PLAT_VREC_SEND = 1, PLAT_VREC_CANCEL = 2, PLAT_VREC_LOCK = 3 };
/* 松开时的结果：held_ms 为按住时长，dist 为松开点到按钮中心的距离 */
int plat_vrec_release(int64_t held_ms, float dist);
/* 停止录音后的结果：时长不足最短为 CANCEL（提示太短），否则 SEND */
int plat_vrec_finish(int64_t duration_ms);
/* 录音波形历史：每 90 ms 推一个音量（0–1），保留最近 n 个 */
#define PLAT_REC_WAVE 48
typedef struct { float v[PLAT_REC_WAVE]; int n; int64_t last_ms; } plat_rec_wave;
void plat_rec_wave_push(plat_rec_wave *w, int64_t now_ms, float level);
/* 核心上传管线的元数据与缩略图回调（cc_media_set_probe）：转调 plat_media_probe / plat_media_thumbnail */
struct cc_media_info;
int plat_media_core_probe(void *user, const char *path, struct cc_media_info *out);
int plat_media_core_thumb(void *user, const char *path, const char *dst, uint64_t *size);

/* 将本地音频文件（M4A/AAC/MP3/WAV 等）解码为 TinyASR 所需的 16 kHz 单声道 float32 PCM（[-1, 1]）。
 * 成功返回 PLAT_MEDIA_OK，*out_pcm 由调用方 free，*out_frames 为采样点数。 */
int plat_media_decode_pcm16k(const char *path, float **out_pcm, size_t *out_frames);
int plat_media_wav_pcm16k(const char *path, float **out_pcm, size_t *out_frames);
int plat_media_resample_linear(const float *in, size_t in_frames, int src_rate, int dst_rate, float **out, size_t *out_frames);
int plat_media_core_decode_pcm16k(void *user, const char *path, float **out_pcm, size_t *out_frames);

#ifdef __cplusplus
}
#endif
