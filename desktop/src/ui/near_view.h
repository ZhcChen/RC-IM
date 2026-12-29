/* 可见区域附近判断（022，资料面板共享媒体缩略图只请求可见格子附近）：纯逻辑，不依赖 CUI，ui_tests 直接覆盖。 */
#pragma once
#include <stdbool.h>

/* 竖向：[y, y+h) 与可见区 [view_top, view_bottom) 向外各扩 margin 之后有交集就算“附近”。h ≤ 0 或可见区为空不算 */
static inline bool near_view_y(float y, float h, float view_top, float view_bottom, float margin) {
    if (h <= 0 || view_bottom <= view_top) return false;
    return y + h > view_top - margin && y < view_bottom + margin;
}
