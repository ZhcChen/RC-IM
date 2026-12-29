/* 平台音视频层的纯逻辑（022 T095），见 media.h。各平台都编译，ui_tests 直接测。 */
#include "media.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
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

#define ASR_MAX_PCM_SAMPLES (16000u * 60u * 30u)

int plat_media_resample_linear(const float *in, size_t in_frames, int src_rate, int dst_rate, float **out, size_t *out_frames) {
    if (out) *out = NULL;
    if (out_frames) *out_frames = 0;
    if (!in || in_frames == 0 || src_rate <= 0 || dst_rate <= 0 || !out || !out_frames) return PLAT_MEDIA_UNSUPPORTED;
    if (src_rate == dst_rate) {
        size_t n = in_frames > ASR_MAX_PCM_SAMPLES ? ASR_MAX_PCM_SAMPLES : in_frames;
        float *buf = malloc(n * sizeof(float));
        if (!buf) return PLAT_MEDIA_NOMEM;
        memcpy(buf, in, n * sizeof(float));
        *out = buf;
        *out_frames = n;
        return PLAT_MEDIA_OK;
    }
    double ratio = (double)src_rate / (double)dst_rate;
    size_t n = (size_t)((double)in_frames / ratio);
    if (n == 0) n = 1;
    if (n > ASR_MAX_PCM_SAMPLES) n = ASR_MAX_PCM_SAMPLES;
    float *buf = malloc(n * sizeof(float));
    if (!buf) return PLAT_MEDIA_NOMEM;
    size_t last = in_frames - 1;
    for (size_t i = 0; i < n; i++) {
        double pos = (double)i * ratio;
        size_t i0 = (size_t)pos;
        if (i0 > last) i0 = last;
        size_t i1 = i0 < last ? i0 + 1 : last;
        float frac = (float)(pos - (double)i0);
        buf[i] = in[i0] + (in[i1] - in[i0]) * frac;
    }
    *out = buf;
    *out_frames = n;
    return PLAT_MEDIA_OK;
}

static uint16_t rd_u16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int plat_media_wav_pcm16k(const char *path, float **out_pcm, size_t *out_frames) {
    if (out_pcm) *out_pcm = NULL;
    if (out_frames) *out_frames = 0;
    if (!path || !path[0] || !out_pcm || !out_frames) return PLAT_MEDIA_IO;
    FILE *f = fopen(path, "rb");
    if (!f) return PLAT_MEDIA_IO;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return PLAT_MEDIA_IO; }
    long fsz = ftell(f);
    if (fsz < 44 || fsz > 128L * 1024L * 1024L) { fclose(f); return PLAT_MEDIA_UNSUPPORTED; }
    rewind(f);
    uint8_t *raw = malloc((size_t)fsz);
    if (!raw) { fclose(f); return PLAT_MEDIA_NOMEM; }
    size_t got = fread(raw, 1, (size_t)fsz, f);
    fclose(f);
    if (got != (size_t)fsz || memcmp(raw, "RIFF", 4) != 0 || memcmp(raw + 8, "WAVE", 4) != 0) {
        free(raw);
        return PLAT_MEDIA_UNSUPPORTED;
    }
    size_t off = 12;
    int fmt = 0, ch = 0, rate = 0, bps = 0;
    size_t data_off = 0, data_sz = 0;
    while (off + 8 <= got) {
        uint32_t csz = rd_u32(raw + off + 4);
        size_t body = off + 8;
        if (body + csz > got) break;
        if (memcmp(raw + off, "fmt ", 4) == 0 && csz >= 16) {
            fmt = rd_u16(raw + body);
            ch = rd_u16(raw + body + 2);
            rate = (int)rd_u32(raw + body + 4);
            bps = rd_u16(raw + body + 14);
        } else if (memcmp(raw + off, "data", 4) == 0) {
            data_off = body;
            data_sz = csz;
            break;
        }
        off = body + csz + (csz & 1u);
    }
    if (fmt != 1 || bps != 16 || ch <= 0 || rate <= 0 || data_off == 0 || data_sz == 0) {
        free(raw);
        return PLAT_MEDIA_UNSUPPORTED;
    }
    size_t frames = data_sz / ((size_t)ch * 2u);
    float *mono = malloc(frames * sizeof(float));
    if (!mono) { free(raw); return PLAT_MEDIA_NOMEM; }
    float inv = 1.0f / (32768.0f * (float)ch);
    const uint8_t *p = raw + data_off;
    for (size_t i = 0; i < frames; i++) {
        int32_t sum = 0;
        for (int c = 0; c < ch; c++) {
            int16_t s = (int16_t)rd_u16(p);
            sum += s;
            p += 2;
        }
        mono[i] = (float)sum * inv;
    }
    free(raw);
    int rc = plat_media_resample_linear(mono, frames, rate, 16000, out_pcm, out_frames);
    free(mono);
    return rc;
}

int plat_media_core_decode_pcm16k(void *user, const char *path, float **out_pcm, size_t *out_frames) {
    (void)user;
    return plat_media_decode_pcm16k(path, out_pcm, out_frames) == PLAT_MEDIA_OK ? 0 : -1;
}
