/* 动画强度与软件渲染降载的纯逻辑（性能优化，不依赖 CUI，ui_tests 直接覆盖）。
 *
 * theme.motion 是 CUI 所有补间 / 弹簧时长的倍数：1 = 现状，0 = 直接到位（reduced motion）。软件渲染（CUI 自带的 CPU 光栅）下每个动画帧
 * 都是一次整块重绘，实测（Windows CI，2 核）动画使帧数翻倍以上、进程 CPU 约 12% → 56%，所以软件渲染默认把时长压到 SW_MOTION_SCALE 倍：
 * 滚动平滑（0.14 秒）变成约 0.05 秒，仍有两三个过渡帧，不会“跳变”。用户可用 CHATLY_MOTION 覆盖：
 *   0 或 off   = 不要动画；1 = 强制原样（软件渲染也不缩短）；其他 0–4 的数 = 直接作为倍数。 */
#pragma once
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define SW_MOTION_SCALE 0.4f
/* 软件渲染下大表情动画的帧率上限（源 24 帧；12 帧时每秒光栅次数减半，观感仍是连续的） */
#define SW_EMOJI_FPS_CAP 12

/* env 为 CHATLY_MOTION 的值（NULL 或空表示没设）；返回 theme.motion 倍数 */
static inline float motion_scale(const char *env, bool software) {
    if (env && *env) {
        if (!strcmp(env, "off")) return 0.0f;
        char *end = NULL;
        double v = strtod(env, &end);
        if (end != env && *end == 0 && v >= 0.0 && v <= 4.0) return (float)v;
        /* 看不懂的值：按没设处理 */
    }
    return software ? SW_MOTION_SCALE : 1.0f;
}
/* env 为 CHATLY_EMOJI_FPS（NULL 表示没设；0 表示不限）；返回上限，0 = 不限 */
static inline int emoji_fps_cap(const char *env, bool software) {
    if (env && *env) {
        char *end = NULL;
        long v = strtol(env, &end, 10);
        if (end != env && *end == 0 && v >= 0 && v <= 240) return (int)v;
    }
    return software ? SW_EMOJI_FPS_CAP : 0;
}
