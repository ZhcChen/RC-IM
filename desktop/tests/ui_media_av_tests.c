/* 平台音视频层单测（022 T095）：纯逻辑（波形、计时格式、录音手势、波形历史）与平台实现（macOS AVFoundation /
 * Windows Media Foundation，同一套用例两端跑）：探测时长与尺寸、取帧与旋转转正、首帧缩略图、AAC/M4A 编码（合成 PCM，
 * 不用麦克风）、静音播放（音量 0，不发声）与取帧。样本在 tests/fixtures/ui/media/（生成器 tools/gen_media_samples.m）。
 * 临时文件写在可执行文件旁的 media-test/。媒体框架不可用（Linux、Windows N 版）时平台用例只检查返回 UNAVAILABLE。 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "chatly_core.h"
#include "paths.h"
#include "platform/media.h"
#include "platform/platform_common.h"
#include "ui_check.h"

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static void sample(const char *name, char *out, size_t cap) {
    char dir[1024] = ".";
    chatly_exe_dir(dir, sizeof dir);
    snprintf(out, cap, "%s" SEP "fixtures" SEP "media" SEP "%s", dir, name);
}
static void tmp_path(const char *name, char *out, size_t cap) {
    char dir[1024] = ".", sub[1100];
    chatly_exe_dir(dir, sizeof dir);
    snprintf(sub, sizeof sub, "%s" SEP "media-test", dir);
    plat_mkdirs(sub);
    snprintf(out, cap, "%s" SEP "%s", sub, name);
}
static bool file_exists(const char *p) {
    FILE *f = fopen(p, "rb");
    if (f) fclose(f);
    return f != NULL;
}
static bool near_px(const plat_image *img, int x, int y, int r, int g, int b, int tol) {
    if (!img->rgba || x < 0 || y < 0 || x >= img->w || y >= img->h) return false;
    const uint8_t *p = img->rgba + ((size_t)y * img->w + x) * 4;
    bool ok = abs(p[0] - r) <= tol && abs(p[1] - g) <= tol && abs(p[2] - b) <= tol && p[3] == 255;
    if (!ok) fprintf(stderr, "    像素 (%d,%d) = %d,%d,%d,%d，期望 %d,%d,%d ±%d\n", x, y, p[0], p[1], p[2], p[3], r, g, b, tol);
    return ok;
}
/* 像素的主色是第 c 个通道（比另外两个高出 60 以上） */
static bool dominant(const plat_image *img, int x, int y, int c) {
    if (!img->rgba || x < 0 || y < 0 || x >= img->w || y >= img->h) return false;
    const uint8_t *p = img->rgba + ((size_t)y * img->w + x) * 4;
    bool ok = p[c] > p[(c + 1) % 3] + 60 && p[c] > p[(c + 2) % 3] + 60;
    if (!ok) fprintf(stderr, "    像素 (%d,%d) = %d,%d,%d，期望通道 %d 为主色\n", x, y, p[0], p[1], p[2], c);
    return ok;
}
static bool avail(void) {
    if (plat_media_available()) return true;
    fprintf(stderr, "  （媒体框架不可用：%s，只检查 UNAVAILABLE）\n", plat_media_backend());
    return false;
}

void test_media_pure(void) {
    float bars[PLAT_VOICE_BARS];
    static const float want[PLAT_VOICE_BARS] = { 11, 6, 18, 21, 20, 5, 7, 12, 19, 12, 7, 16, 7, 14, 20, 18, 20,
                                                 21, 16, 17, 9, 10, 11, 9, 5, 10, 10, 11, 21, 20, 17, 17, 10, 11 };
    plat_voice_bars("att/k1", bars); /* 期望值按 iOS V4VoiceWaveform 同一算法算出 */
    bool same = true;
    for (int i = 0; i < PLAT_VOICE_BARS; i++) same = same && bars[i] == want[i];
    CHECK(same);
    plat_voice_bars("语音", bars); /* 按 Unicode 码点累加（UTF-8 解码） */
    CHECK(bars[0] == 15 && bars[1] == 15 && bars[2] == 9);
    plat_voice_bars(NULL, bars);
    bool range = true;
    for (int i = 0; i < PLAT_VOICE_BARS; i++) range = range && bars[i] >= 4 && bars[i] <= 22;
    CHECK(range);
    char b[32];
    plat_fmt_rec(4250, b, sizeof b);
    CHECK_STR(b, "0:04,2");
    plat_fmt_rec(61999, b, sizeof b);
    CHECK_STR(b, "1:01,9");
    plat_fmt_rec(-5, b, sizeof b);
    CHECK_STR(b, "0:00,0");
    plat_fmt_mmss(12500, b, sizeof b);
    CHECK_STR(b, "0:12");
    plat_fmt_mmss(60000, b, sizeof b);
    CHECK_STR(b, "1:00");
    /* 手势：短按为点击（免按录音），长按松开发送，拖远取消 */
    CHECK(plat_vrec_release(PLAT_VOICE_HOLD_MS - 1, 0) == PLAT_VREC_LOCK);
    CHECK(plat_vrec_release(PLAT_VOICE_HOLD_MS - 1, 500) == PLAT_VREC_LOCK);
    CHECK(plat_vrec_release(PLAT_VOICE_HOLD_MS, PLAT_VOICE_CANCEL_PX) == PLAT_VREC_SEND);
    CHECK(plat_vrec_release(PLAT_VOICE_HOLD_MS, PLAT_VOICE_CANCEL_PX + 1) == PLAT_VREC_CANCEL);
    CHECK(plat_vrec_finish(PLAT_VOICE_MIN_MS - 1) == PLAT_VREC_CANCEL);
    CHECK(plat_vrec_finish(PLAT_VOICE_MIN_MS) == PLAT_VREC_SEND);
    /* 波形历史：90 ms 一个，超出保留最近 48 个，音量夹在 0–1 */
    plat_rec_wave w;
    memset(&w, 0, sizeof w);
    plat_rec_wave_push(&w, 0, 2.0f);
    plat_rec_wave_push(&w, 50, 0.5f); /* 不到 90 ms：丢掉 */
    CHECK(w.n == 1 && w.v[0] == 1.0f);
    for (int i = 1; i <= 60; i++) plat_rec_wave_push(&w, i * 90, i == 60 ? -1.0f : 0.25f);
    CHECK(w.n == PLAT_REC_WAVE && w.v[PLAT_REC_WAVE - 1] == 0.0f && w.v[0] == 0.25f);
}

void test_media_probe(void) {
    char p[1200];
    plat_media_info mi;
    sample("clip.mp4", p, sizeof p);
    int rc = plat_media_probe(p, &mi);
    if (!avail()) {
        CHECK(rc == PLAT_MEDIA_UNAVAILABLE);
        return;
    }
    CHECK(rc == PLAT_MEDIA_OK);
    CHECK(mi.duration_ms > 1900 && mi.duration_ms < 2150);
    CHECK(mi.has_video && mi.has_audio && mi.width == 320 && mi.height == 180);
    sample("rot90.mp4", p, sizeof p);
    CHECK(plat_media_probe(p, &mi) == PLAT_MEDIA_OK);
    CHECK(mi.has_video && !mi.has_audio && mi.width == 96 && mi.height == 160); /* 竖拍：按旋转转正 */
    sample("voice.m4a", p, sizeof p);
    CHECK(plat_media_probe(p, &mi) == PLAT_MEDIA_OK);
    CHECK(mi.has_audio && !mi.has_video && mi.width == 0 && mi.duration_ms > 1450 && mi.duration_ms < 1560);
    sample("noaudio.txt", p, sizeof p);
    rc = plat_media_probe(p, &mi);
    CHECK(rc == PLAT_MEDIA_UNSUPPORTED || rc == PLAT_MEDIA_FAILED);
    sample("missing.mp4", p, sizeof p);
    CHECK(plat_media_probe(p, &mi) == PLAT_MEDIA_IO && mi.duration_ms == -1);
    /* 核心回调（cc_media_set_probe） */
    cc_media_info ci = { -1, 0, 0 };
    sample("clip.mp4", p, sizeof p);
    CHECK(plat_media_core_probe(NULL, p, &ci) == 0 && ci.width == 320 && ci.duration_ms > 1900);
    sample("missing.mp4", p, sizeof p);
    CHECK(plat_media_core_probe(NULL, p, &ci) == -1);
}

void test_media_frame_thumb(void) {
    char p[1200], t[1200];
    plat_image img;
    sample("clip.mp4", p, sizeof p);
    int rc = plat_media_frame(p, 0, 0, &img);
    if (!avail()) {
        CHECK(rc == PLAT_MEDIA_UNAVAILABLE);
        return;
    }
    CHECK(rc == PLAT_MEDIA_OK && img.w == 320 && img.h == 180);
    CHECK(near_px(&img, 8, 8, 255, 255, 255, 40));     /* 左上白块 */
    CHECK(near_px(&img, 200, 100, 220, 40, 40, 50));   /* 前 1 秒红底 */
    plat_image_free(&img);
    CHECK(plat_media_frame(p, 1500, 160, &img) == PLAT_MEDIA_OK && img.w == 160 && img.h == 90);
    CHECK(near_px(&img, 100, 50, 30, 60, 220, 50));    /* 后 1 秒蓝底 */
    plat_image_free(&img);
    sample("rot90.mp4", p, sizeof p);
    CHECK(plat_media_frame(p, 0, 0, &img) == PLAT_MEDIA_OK && img.w == 96 && img.h == 160);
    CHECK(dominant(&img, 48, 30, 0));   /* 转正后上半红 */
    CHECK(dominant(&img, 48, 130, 1));  /* 下半绿（饱和绿经 YUV 换算两端差得多：Windows 约 0,135,0，只比主色） */
    plat_image_free(&img);
    sample("voice.m4a", p, sizeof p);
    CHECK(plat_media_frame(p, 0, 0, &img) == PLAT_MEDIA_UNSUPPORTED && !img.rgba);
    /* 缩略图：JPEG、不放大、≤ 1 MiB；解回来看颜色 */
    tmp_path("thumb.jpg", t, sizeof t);
    remove(t);
    uint64_t size = 0;
    sample("clip.mp4", p, sizeof p);
    CHECK(plat_media_thumbnail(p, t, PLAT_VIDEO_THUMB_PX, PLAT_VIDEO_THUMB_QUALITY, &size) == PLAT_MEDIA_OK);
    CHECK(size > 100 && size <= PLAT_VIDEO_THUMB_MAX_BYTES);
    CHECK(plat_image_decode_file(t, 0, &img) == PLAT_IMG_OK && img.w == 320 && img.h == 180);
    CHECK(near_px(&img, 200, 100, 220, 40, 40, 50));
    plat_image_free(&img);
    CHECK(plat_media_thumbnail(p, t, 100, 0.7f, &size) == PLAT_MEDIA_OK);
    CHECK(plat_image_decode_file(t, 0, &img) == PLAT_IMG_OK && img.w == 100 && img.h == 56);
    plat_image_free(&img);
    CHECK(plat_media_core_thumb(NULL, p, t, &size) == 0 && size > 0);
    /* 不是视频：失败且不留文件 */
    remove(t);
    sample("voice.m4a", p, sizeof p);
    CHECK(plat_media_thumbnail(p, t, 480, 0.7f, &size) != PLAT_MEDIA_OK && size == 0 && !file_exists(t));
    CHECK(plat_media_core_thumb(NULL, p, t, &size) == -1);
}

void test_media_aac_encode(void) {
    char t[1200];
    tmp_path("enc.m4a", t, sizeof t);
    remove(t);
    int n = PLAT_VOICE_RATE * 6 / 5; /* 1.2 秒 */
    int16_t *pcm = malloc((size_t)n * 2);
    for (int i = 0; i < n; i++) pcm[i] = (int16_t)(6000 * sin(2 * 3.14159265 * 440.0 * i / PLAT_VOICE_RATE));
    int rc = plat_media_aac_encode(t, pcm, (size_t)n, PLAT_VOICE_RATE);
    free(pcm);
    if (!avail()) {
        CHECK(rc == PLAT_MEDIA_UNAVAILABLE);
        return;
    }
    CHECK(rc == PLAT_MEDIA_OK);
    plat_media_info mi;
    CHECK(plat_media_probe(t, &mi) == PLAT_MEDIA_OK && mi.has_audio && !mi.has_video);
    CHECK(mi.duration_ms > 1150 && mi.duration_ms < 1300);
    /* MPEG-4 容器（ftyp）+ AAC 轨（mp4a），与移动端语音同格式 */
    FILE *f = fopen(t, "rb");
    static unsigned char buf[1 << 16];
    size_t got = f ? fread(buf, 1, sizeof buf, f) : 0;
    if (f) fclose(f);
    CHECK(got > 16 && memcmp(buf + 4, "ftyp", 4) == 0);
    bool mp4a = false;
    for (size_t i = 0; i + 4 <= got && !mp4a; i++) mp4a = memcmp(buf + i, "mp4a", 4) == 0;
    if (!mp4a && f) { /* moov 在文件末尾：读尾部 */
        f = fopen(t, "rb");
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, sz > (long)sizeof buf ? sz - (long)sizeof buf : 0, SEEK_SET);
        got = fread(buf, 1, sizeof buf, f);
        fclose(f);
        for (size_t i = 0; i + 4 <= got && !mp4a; i++) mp4a = memcmp(buf + i, "mp4a", 4) == 0;
    }
    CHECK(mp4a);
    CHECK(plat_media_aac_encode(t, NULL, 0, PLAT_VOICE_RATE) != PLAT_MEDIA_OK);
}

/* 等到条件成立（推进运行循环），最多 secs 秒 */
#define WAIT_UNTIL(cond, secs)                                                        \
    do {                                                                              \
        for (int w_ = 0; w_ < (int)((secs) * 100) && !(cond); w_++) plat_media_pump(0.01); \
    } while (0)

void test_media_player(void) {
    char p[1200];
    int err = -1;
    sample("voice.m4a", p, sizeof p);
    plat_player *pl = plat_player_open(p, false, &err);
    if (!avail()) {
        CHECK(!pl && err == PLAT_MEDIA_UNAVAILABLE);
        return;
    }
    CHECK(pl && err == PLAT_MEDIA_OK);
    if (!pl) return;
    plat_player_set_volume(pl, 0); /* 测试不发声 */
    WAIT_UNTIL(plat_player_state(pl) != PLAT_PLAYER_LOADING, 5);
    CHECK(plat_player_state(pl) == PLAT_PLAYER_PAUSED);
    int64_t d = plat_player_duration(pl);
    CHECK(d > 1450 && d < 1560);
    plat_player_seek(pl, 500);
    WAIT_UNTIL(llabs(plat_player_position(pl) - 500) < 60, 3);
    CHECK(llabs(plat_player_position(pl) - 500) < 60);
    plat_player_play(pl);
    WAIT_UNTIL(plat_player_position(pl) > 700, 5);
    int st = plat_player_state(pl);
    CHECK(st == PLAT_PLAYER_PLAYING || st == PLAT_PLAYER_ENDED);
    CHECK(plat_player_position(pl) > 700);
    WAIT_UNTIL(plat_player_state(pl) == PLAT_PLAYER_ENDED, 5);   /* 播到末尾：ENDED */
    CHECK(plat_player_state(pl) == PLAT_PLAYER_ENDED);
    plat_player_play(pl);                                       /* 再播从头开始 */
    /* 从 ENDED 再播：状态可能先变 PLAYING、位置稍后才归零，所以等两者同时成立（从头开始，而不是停在末尾） */
    WAIT_UNTIL(plat_player_state(pl) == PLAT_PLAYER_PLAYING && plat_player_position(pl) < d - 100, 3);
    CHECK(plat_player_position(pl) < d - 100 || plat_player_state(pl) == PLAT_PLAYER_ENDED);
    plat_player_pause(pl);
    WAIT_UNTIL(plat_player_state(pl) == PLAT_PLAYER_PAUSED || plat_player_state(pl) == PLAT_PLAYER_ENDED, 3);
    /* 并行高负载时暂停可能晚于播完（1.5 秒片段），两种结束态都接受 */
    CHECK(plat_player_state(pl) == PLAT_PLAYER_PAUSED || plat_player_state(pl) == PLAT_PLAYER_ENDED);
    CHECK(!plat_player_frame(pl, &(int){ 0 }, &(int){ 0 }, &(const uint8_t *){ NULL })); /* 只放声音：没有帧 */
    plat_player_close(pl);
    /* 视频：静音播放，取到的帧是红底 + 左上白块 */
    sample("clip.mp4", p, sizeof p);
    pl = plat_player_open(p, true, &err);
    CHECK(pl != NULL);
    if (!pl) {
        fprintf(stderr, "    视频播放器打开失败：%d\n", err);
        return;
    }
    plat_player_set_volume(pl, 0);
    WAIT_UNTIL(plat_player_state(pl) != PLAT_PLAYER_LOADING, 5);
    plat_player_play(pl);
    int w = 0, h = 0;
    const uint8_t *px = NULL;
    bool got = false;
    plat_image fr = { 0 };
    for (int i = 0; i < 300 && !got; i++) {
        plat_media_pump(0.01);
        if (plat_player_frame(pl, &w, &h, &px)) got = true;
    }
    plat_player_pause(pl);
    CHECK(got && w == 320 && h == 180);
    if (got) {
        fr.w = w;
        fr.h = h;
        fr.rgba = (uint8_t *)px;
        CHECK(near_px(&fr, 8, 8, 255, 255, 255, 50));
        CHECK(near_px(&fr, 200, 100, 220, 40, 40, 60) || near_px(&fr, 200, 100, 30, 60, 220, 60));
    }
    plat_player_close(pl);
    sample("noaudio.txt", p, sizeof p);
    CHECK(plat_player_open(p, true, &err) == NULL && err != PLAT_MEDIA_OK);
}
