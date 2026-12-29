/* 平台音视频层 Linux 桩（022 T095）：只保证可编译，一律不可用。见 media.h。 */
#include <string.h>

#include "media.h"

const char *plat_media_backend(void) { return "无"; }
bool plat_media_available(void) { return false; }
int plat_media_probe(const char *path, plat_media_info *out) {
    (void)path;
    memset(out, 0, sizeof *out);
    out->duration_ms = -1;
    return PLAT_MEDIA_UNAVAILABLE;
}
int plat_media_frame(const char *path, int64_t at_ms, int max_px, plat_image *out) {
    (void)path, (void)at_ms, (void)max_px;
    memset(out, 0, sizeof *out);
    return PLAT_MEDIA_UNAVAILABLE;
}
int plat_media_thumbnail(const char *src, const char *dst, int max_px, float quality, uint64_t *size) {
    (void)src, (void)dst, (void)max_px, (void)quality;
    if (size) *size = 0;
    return PLAT_MEDIA_UNAVAILABLE;
}
int plat_media_aac_encode(const char *dst, const int16_t *pcm, size_t frames, int rate) {
    (void)dst, (void)pcm, (void)frames, (void)rate;
    return PLAT_MEDIA_UNAVAILABLE;
}
plat_player *plat_player_open(const char *path, bool video, int *err) {
    (void)path, (void)video;
    if (err) *err = PLAT_MEDIA_UNAVAILABLE;
    return NULL;
}
void plat_player_close(plat_player *p) { (void)p; }
void plat_player_play(plat_player *p) { (void)p; }
void plat_player_pause(plat_player *p) { (void)p; }
void plat_player_seek(plat_player *p, int64_t ms) { (void)p, (void)ms; }
void plat_player_set_volume(plat_player *p, float v) { (void)p, (void)v; }
int plat_player_state(plat_player *p) {
    (void)p;
    return PLAT_PLAYER_FAILED;
}
int64_t plat_player_position(plat_player *p) {
    (void)p;
    return 0;
}
int64_t plat_player_duration(plat_player *p) {
    (void)p;
    return -1;
}
bool plat_player_frame(plat_player *p, int *w, int *h, const uint8_t **rgba) {
    (void)p, (void)w, (void)h, (void)rgba;
    return false;
}
void plat_media_pump(double seconds) { (void)seconds; }
int plat_mic_permission(void) { return PLAT_MIC_DENIED; }
void plat_mic_request(void) {}
plat_recorder *plat_rec_start(const char *dst, int *err) {
    (void)dst;
    if (err) *err = PLAT_MEDIA_UNAVAILABLE;
    return NULL;
}
float plat_rec_level(plat_recorder *r) {
    (void)r;
    return 0;
}
int64_t plat_rec_elapsed(plat_recorder *r) {
    (void)r;
    return 0;
}
int plat_rec_stop(plat_recorder *r, int64_t *duration_ms) {
    (void)r;
    if (duration_ms) *duration_ms = 0;
    return PLAT_MEDIA_UNAVAILABLE;
}
void plat_rec_cancel(plat_recorder *r) { (void)r; }
int plat_media_decode_pcm16k(const char *path, float **out_pcm, size_t *out_frames) {
    int rc = plat_media_wav_pcm16k(path, out_pcm, out_frames);
    return rc == PLAT_MEDIA_OK ? PLAT_MEDIA_OK : PLAT_MEDIA_UNAVAILABLE;
}
