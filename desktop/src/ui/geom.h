/* 几何小工具：矩形、点、包含判断。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define RECT(x, y, w, h) ((cui_rect){ (float)(x), (float)(y), (float)(w), (float)(h) })
#define V2(x, y) ((cui_vec2){ (float)(x), (float)(y) })

static inline bool in_rect(cui_vec2 p, cui_rect r) { return p.x >= r.x && p.y >= r.y && p.x < r.x + r.w && p.y < r.y + r.h; }
