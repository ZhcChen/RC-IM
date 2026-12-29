/* 由 desktop/tools/gen_design.mjs 从 ui-v4/export/icons/（manifest.json 中 platforms 含 desktop 的图标） 生成，勿手改。
 * 桌面端图标表：每个图标 24×24 视口，已展平为折线。
 * 重新生成：node desktop/tools/gen_design.mjs（校验：加 --check）。 */
#pragma once

/* 数据编码：连续若干图形，每个图形 [kind, n, ...]：
 *   kind 0 开放折线描边、1 闭合折线描边、2 填充多边形：后跟 n 个点 (x, y)；
 *   kind 3 填充圆：n = 0，后跟 cx, cy, r。
 * 描边线宽固定为屏幕 V4_ICON_STROKE（1.7px，不随图标缩放），圆头圆角。
 * 设计稿里 fill="currentColor" 的图形同时继承 .icon 的描边；本表只记录填充（与原型渲染一致），需要时由界面补描边。
 * name 是设计稿 ChatlyIcons 的键（camelCase，界面按它查找）；file 是 ui-v4/export/icons 的文件名
 * （snake_case；两端几何不同的图标带 _desktop 后缀，如 flag → flag_desktop）。 */
typedef struct { const char *name; const char *file; const float *data; int len; } v4_icon_def;

#define V4_ICON_COUNT 98
#define V4_ICON_MAX_POINTS 197  /* 单个图形最多的点数 */

/* 按 name 升序排列 */
extern const v4_icon_def v4_icons[V4_ICON_COUNT];

/* 按 name 二分查找，找不到返回 NULL。 */
const v4_icon_def *v4_icon_find(const char *name);
