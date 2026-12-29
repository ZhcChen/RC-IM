/* 大表情动画播放（022 T096）：气泡里的纯表情消息与表情面板（悬停的格子）按帧播放预渲染帧图集。
 * 规则与预算见 emoji_anim_logic.h。只在界面线程使用。
 *
 * 每帧：app_frame 开头 emoji_anim_begin（推进时钟、释放闲置、需要时按帧率请求唤醒）→ 绘制回调里 emoji_anim_draw
 * （画出返回 true；没有动画资源、已关闭、预算不够或本帧加载数已满时返回 false，调用方画静态图）。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>
#include <stddef.h>

/* 读 <assets_dir>/emoji_anim/index.txt；没有时动画全部不可用（只显示静态图）。assets_init 会调用。 */
void emoji_anim_init(const char *assets_dir);
/* 销毁全部纹理（换 ctx 或退出前） */
void emoji_anim_shutdown(cui_ctx *ui);
void emoji_anim_begin(cui_ctx *ui, double now, bool window_active);
bool emoji_anim_draw(cui_ctx *ui, const char *utf8, cui_rect dst, cui_color tint);
/* 是否有该表情的动画资源 */
bool emoji_anim_has(const char *utf8);
/* 开关：设置 → 聊天设置 → 大表情动画（cc_app_prefs.emoji_anim，app.c 在偏好变化时同步）；环境变量 CHATLY_EMOJI_ANIM=0 强制关闭 */
/* 播放唤醒的帧率上限（0 = 不限；软件渲染下由 perf.c 按 motion_logic.h 设成 12）：只改唤醒间隔，帧号仍按时钟取 */
void emoji_anim_set_fps_cap(int fps);
void emoji_anim_set_enabled(bool on);
bool emoji_anim_enabled(void);
/* 测试与诊断 */
typedef struct {
    int entries, loaded_slots;
    size_t bytes, budget, evicted, loaded;
    double clock;
    cui_rect last_dst;   /* 最近一次画出的位置（截图场景取像素用） */
    int drawn_frames;    /* 画过动画的界面帧数 */
} emoji_anim_stats;
void emoji_anim_get_stats(emoji_anim_stats *out);
void emoji_anim_set_budget(size_t bytes);
