/* 图标：设计稿的 SVG 图标（生成器已展平为折线，见 theme/v4_icons.h）。 */
#pragma once
#include <cui/cui.h>

/* 在 (x, y) 处画 size 大小的图标；线宽固定 1.7（设计稿 vector-effect: non-scaling-stroke），圆头。未知名字不画。 */
void icon_at(cui_ctx *ui, const char *name, float x, float y, float size, cui_color col);
/* 在矩形内居中画图标 */
void icon_c(cui_ctx *ui, const char *name, cui_rect r, float size, cui_color col);
