/* 平台音视频层的纯逻辑（022 T095），见 media.h。各平台都编译，ui_tests 直接测。 */
#include "media.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "chatly_core.h"

void plat_voice_bars(const char *seed, float out[PLAT_VOICE_BARS]) {
    /* 同 iOS V4VoiceWaveform.bars(seed:)：按 Unicode 标量累加（这里按 UTF-8 解码出的码点） */
    long long state = 7;
    const unsigned char *s = (const unsigned char *)(seed ? seed : "");
    while (*s) {
        unsigned cp = *s;
        int n = cp < 0x80 ? 0 : cp < 0xE0 ? 1 : cp < 0xF0 ? 2 : 3;
        cp = n == 0 ? cp : n == 1 ? cp & 0x1F : n == 2 ? cp & 0x0F : cp & 0x07;
        s++;
        for (int i = 0; i < n && (*s & 0xC0) == 0x80; i++, s++) cp = (cp << 6) | (*s & 0x3F);
        state = (state * 31 + (long long)cp) % 233280;
    }
    if (state <= 0) state = 7;
    for (int i = 0; i < PLAT_VOICE_BARS; i++) {
        state = (state * 9301 + 49297) % 233280;
        out[i] = 4.0f + (float)round((double)state / 233280.0 * 18.0);
    }
}

void plat_fmt_rec(int64_t ms, char *out, size_t cap) {
    if (ms < 0) ms = 0;
    int64_t ds = ms / 100;
    snprintf(out, cap, "%d:%02d,%d", (int)(ds / 600), (int)(ds / 10 % 60), (int)(ds % 10));
}

void plat_fmt_mmss(int64_t ms, char *out, size_t cap) {
    if (ms < 0) ms = 0;
    int64_t s = ms / 1000;
    snprintf(out, cap, "%d:%02d", (int)(s / 60), (int)(s % 60));
}

int plat_vrec_release(int64_t held_ms, float dist) {
    if (held_ms < PLAT_VOICE_HOLD_MS) return PLAT_VREC_LOCK;
    return dist > PLAT_VOICE_CANCEL_PX ? PLAT_VREC_CANCEL : PLAT_VREC_SEND;
}

int plat_vrec_finish(int64_t duration_ms) { return duration_ms < PLAT_VOICE_MIN_MS ? PLAT_VREC_CANCEL : PLAT_VREC_SEND; }

void plat_rec_wave_push(plat_rec_wave *w, int64_t now_ms, float level) {
    if (w->n > 0 && now_ms - w->last_ms < 90) return;
    if (level < 0) level = 0;
    if (level > 1) level = 1;
    if (w->n == PLAT_REC_WAVE) {
        memmove(w->v, w->v + 1, sizeof w->v[0] * (PLAT_REC_WAVE - 1));
        w->n--;
    }
    w->v[w->n++] = level;
    w->last_ms = now_ms;
}

int plat_media_core_probe(void *user, const char *path, struct cc_media_info *out) {
    (void)user;
    plat_media_info mi;
    int rc = plat_media_probe(path, &mi);
    if (rc != PLAT_MEDIA_OK) return -1;
    out->duration_ms = mi.duration_ms;
    out->width = mi.width;
    out->height = mi.height;
    return 0;
}

int plat_media_core_thumb(void *user, const char *path, const char *dst, uint64_t *size) {
    (void)user;
    return plat_media_thumbnail(path, dst, PLAT_VIDEO_THUMB_PX, PLAT_VIDEO_THUMB_QUALITY, size) == PLAT_MEDIA_OK ? 0 : -1;
}
