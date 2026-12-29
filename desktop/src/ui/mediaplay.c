/* 界面侧播放控制（022 T095），见 mediaplay.h。 */
#include "mediaplay.h"
#include "perf.h"

#include <stdio.h>
#include <string.h>

static const media_backend k_platform = {
    plat_player_open, plat_player_close, plat_player_play, plat_player_pause, plat_player_seek, plat_player_set_volume,
    plat_player_state, plat_player_position, plat_player_duration, plat_player_frame,
    plat_mic_permission, plat_mic_request, plat_rec_start, plat_rec_level, plat_rec_elapsed, plat_rec_stop, plat_rec_cancel,
};
static const media_backend *g_be = &k_platform;

void mediaplay_set_backend(const media_backend *b) { g_be = b ? b : &k_platform; }
const media_backend *media_be(void) { return g_be; }

static struct {
    plat_player *p;
    cui_ctx *ui;
    char room[257], id[257];
    bool video;
    int state;
    cui_texture tex, bury;
    int tw, th;
    int err;
} M;
static float g_volume = 1.0f;

static void drop_tex(void) {
    if (M.bury && M.ui) cui_image_destroy(M.ui, M.bury);
    M.bury = M.tex; /* 本帧可能已画用：下一帧再销毁 */
    M.tex = 0;
    M.tw = M.th = 0;
}

void mediaplay_close(void) {
    if (M.p) g_be->close(M.p);
    M.p = NULL;
    M.room[0] = M.id[0] = 0;
    M.video = false;
    M.state = PLAT_PLAYER_FAILED;
    drop_tex();
}

bool mediaplay_open(cui_ctx *ui, const char *room, const char *id, const char *path, bool video, bool autoplay) {
    mediaplay_close();
    M.ui = ui;
    M.err = PLAT_MEDIA_OK;
    int err = PLAT_MEDIA_FAILED;
    plat_player *p = path && path[0] ? g_be->open(path, video, &err) : NULL;
    if (!p) {
        M.err = err == PLAT_MEDIA_OK ? PLAT_MEDIA_FAILED : err;
        return false;
    }
    M.p = p;
    snprintf(M.room, sizeof M.room, "%s", room ? room : "");
    snprintf(M.id, sizeof M.id, "%s", id ? id : "");
    M.video = video;
    M.state = PLAT_PLAYER_LOADING;
    g_be->volume(p, g_volume);
    if (autoplay) g_be->play(p);
    return true;
}

bool mediaplay_is(const char *room, const char *id) {
    return M.p && room && id && strcmp(M.room, room) == 0 && strcmp(M.id, id) == 0;
}
bool mediaplay_active(void) { return M.p != NULL; }
bool mediaplay_video(void) { return M.p && M.video; }
const char *mediaplay_room(void) { return M.p ? M.room : NULL; }

void mediaplay_toggle(void) {
    if (!M.p) return;
    int st = g_be->state(M.p);
    if (st == PLAT_PLAYER_PLAYING) g_be->pause(M.p);
    else g_be->play(M.p);
}
void mediaplay_pause(void) {
    if (M.p) g_be->pause(M.p);
}
void mediaplay_seek(int64_t ms) {
    if (M.p) g_be->seek(M.p, ms < 0 ? 0 : ms);
}
void mediaplay_set_volume(float v) {
    g_volume = v < 0 ? 0 : v > 1 ? 1 : v;
    if (M.p) g_be->volume(M.p, g_volume);
}
float mediaplay_volume(void) { return g_volume; }
int mediaplay_state(void) { return M.p ? g_be->state(M.p) : PLAT_PLAYER_FAILED; }
int64_t mediaplay_position(void) { return M.p ? g_be->position(M.p) : 0; }
int64_t mediaplay_duration(void) { return M.p ? g_be->duration(M.p) : -1; }
int mediaplay_error(void) { return M.err; }

void mediaplay_frame(cui_ctx *ui) {
    if (M.bury && M.ui) {
        cui_image_destroy(M.ui, M.bury);
        M.bury = 0;
    }
    if (!M.p) return;
    M.ui = ui;
    int st = g_be->state(M.p);
    M.state = st;
    if (!M.video && st == PLAT_PLAYER_ENDED) { /* 语音播完：气泡回到开头 */
        mediaplay_close();
        CHATLY_REDRAW(ui, "mediaplay");
        return;
    }
    if (M.video) {
        int w = 0, h = 0;
        const uint8_t *px = NULL;
        if (g_be->frame(M.p, &w, &h, &px) && px && w > 0 && h > 0) {
            if (M.tex && w == M.tw && h == M.th) cui_image_update(ui, M.tex, 0, 0, w, h, px, w * 4);
            else {
                drop_tex();
                M.tex = cui_image_create(ui, w, h, px);
                M.tw = w;
                M.th = h;
            }
        }
    }
    if (st == PLAT_PLAYER_PLAYING || st == PLAT_PLAYER_LOADING) cui_request_wakeup(ui, 1.0f / 30);
}

cui_texture mediaplay_texture(int *w, int *h) {
    if (w) *w = M.tw;
    if (h) *h = M.th;
    return M.p ? M.tex : 0;
}

void mediaplay_forget(void) {
    if (M.p) g_be->close(M.p);
    memset(&M, 0, sizeof M);
}
