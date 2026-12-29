/* 界面侧播放控制（022 T095）：同一时间只有一个在放（语音气泡或查看器里的视频）。开新的先关旧的；视频每帧取新帧，
 * 更新到一张 CUI 纹理（尺寸变了换新纹理，旧的延迟到下一帧销毁：本帧可能已经画用）。只在界面线程使用。
 *
 * 平台调用经 media_backend 表（默认 platform/media.h），无头截图与单测换成假实现（不出声、不录音、结果可控）。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>
#include <stdint.h>

#include "platform/media.h"

typedef struct {
    plat_player *(*open)(const char *path, bool video, int *err);
    void (*close)(plat_player *p);
    void (*play)(plat_player *p);
    void (*pause)(plat_player *p);
    void (*seek)(plat_player *p, int64_t ms);
    void (*volume)(plat_player *p, float v);
    int (*state)(plat_player *p);
    int64_t (*position)(plat_player *p);
    int64_t (*duration)(plat_player *p);
    bool (*frame)(plat_player *p, int *w, int *h, const uint8_t **rgba);
    int (*mic_permission)(void);
    void (*mic_request)(void);
    plat_recorder *(*rec_start)(const char *dst, int *err);
    float (*rec_level)(plat_recorder *r);
    int64_t (*rec_elapsed)(plat_recorder *r);
    int (*rec_stop)(plat_recorder *r, int64_t *duration_ms);
    void (*rec_cancel)(plat_recorder *r);
} media_backend;

/* NULL 恢复平台实现 */
void mediaplay_set_backend(const media_backend *b);
const media_backend *media_be(void);

/* 打开并（autoplay 时）开始播放 room 里消息 id 的本机文件；关掉之前在放的。失败返回 false（mediaplay_error 给原因）。 */
bool mediaplay_open(cui_ctx *ui, const char *room, const char *id, const char *path, bool video, bool autoplay);
void mediaplay_close(void);
/* 正在放（或已打开）的是不是这条 */
bool mediaplay_is(const char *room, const char *id);
bool mediaplay_active(void);
bool mediaplay_video(void);
const char *mediaplay_room(void);
void mediaplay_toggle(void);   /* 播放 ↔ 暂停（播完了从头开始） */
void mediaplay_pause(void);
void mediaplay_seek(int64_t ms);
void mediaplay_set_volume(float v);   /* 0–1，下一次打开沿用 */
float mediaplay_volume(void);
int mediaplay_state(void);            /* PLAT_PLAYER_*；没打开为 PLAT_PLAYER_FAILED */
int64_t mediaplay_position(void);
int64_t mediaplay_duration(void);     /* -1 不知道 */
int mediaplay_error(void);            /* 最近一次打开失败的 PLAT_MEDIA_* */
/* 每帧（界面线程）：取状态与新帧，播放中请求重绘；语音播完自动关闭（气泡回到开头）。 */
void mediaplay_frame(cui_ctx *ui);
/* 视频当前帧纹理（没有为 0） */
cui_texture mediaplay_texture(int *w, int *h);
/* 新建界面上下文时调用：纹理属于旧上下文，只忘掉 */
void mediaplay_forget(void);
