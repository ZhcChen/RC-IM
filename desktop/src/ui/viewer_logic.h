/* 图片查看器的纯逻辑（022 T033）：适应窗口的缩放、按锚点缩放、平移钳制、相册切换。不依赖 CUI，ui_tests 直接覆盖。
 *
 * 坐标约定：舞台（显示图片的区域）宽 sw、高 sh；图片原始尺寸 iw × ih（像素，原图还没到时用消息里记的宽高或缩略图尺寸，
 * 保证原图到达前后显示框不跳）。zoom 为相对“适应窗口”的倍数（1 = 适应，设计稿显示 100%）；px、py 为图片中心相对舞台中心的
 * 偏移（点）。显示尺寸 = 原始尺寸 × fit × zoom，fit = min(sw / iw, sh / ih, 1)（小图不放大到超过 1:1）。 */
#pragma once
#include <stdbool.h>

#define VW_ZOOM_MIN 0.5f
#define VW_ZOOM_MAX 4.0f
#define VW_ZOOM_STEP 0.25f   /* 按钮与 +/- 键每次的步长（设计稿 zoom(±0.25)） */
#define VW_WHEEL_FACTOR 1.15f /* 滚轮每格的倍数 */
#define VW_DOUBLE_ZOOM 2.0f  /* 双击：适应 ↔ 2 倍 */

typedef struct {
    float zoom;    /* 相对适应窗口的倍数；0 视为 1 */
    float px, py;  /* 图片中心相对舞台中心的偏移（点） */
} vw_view;

typedef struct { float x, y, w, h; } vw_rect;

/* 适应窗口的比例：min(sw / iw, sh / ih, 1)；尺寸非正时为 1 */
float vw_fit_scale(float iw, float ih, float sw, float sh);
/* 自己发送的本机图片解码尺寸：舞台（点）长边 × 缩放倍数，向上取 512 的整数倍，夹在 [1024, 2560]。
 * 比一律按 2560 解码省内存；放大看细节时由调用方另按 2560 解码 */
#define VW_LOCAL_PX_MIN 1024
#define VW_LOCAL_PX_MAX 2560
int vw_local_px(float sw, float sh, float scale);
/* 图片在舞台里的显示框（相对舞台左上角） */
vw_rect vw_image_rect(const vw_view *v, float iw, float ih, float sw, float sh);
/* 钳制：缩放到 [MIN, MAX]；显示尺寸不超过舞台的方向不能平移（居中），超过的方向图片边缘不离开舞台边缘 */
void vw_clamp(vw_view *v, float iw, float ih, float sw, float sh);
/* 以舞台内一点为锚点缩放到 z（锚点下的图片内容不动），再钳制。ax、ay 为相对舞台左上角的坐标 */
void vw_zoom_at(vw_view *v, float z, float ax, float ay, float iw, float ih, float sw, float sh);
/* 按步长放大（dir > 0）/ 缩小（dir < 0），以舞台中心为锚点；返回是否变了 */
bool vw_step(vw_view *v, int dir, float iw, float ih, float sw, float sh);
/* 滚轮：lines > 0 放大；以指针为锚点 */
void vw_wheel(vw_view *v, float lines, float ax, float ay, float iw, float ih, float sw, float sh);
/* 双击：已放大（zoom > 1.01）时回到适应窗口，否则以指针为锚点放大到 VW_DOUBLE_ZOOM */
void vw_double(vw_view *v, float ax, float ay, float iw, float ih, float sw, float sh);
/* 拖动平移（dx、dy 为指针位移），再钳制 */
void vw_pan(vw_view *v, float dx, float dy, float iw, float ih, float sw, float sh);
/* 回到适应窗口 */
void vw_reset(vw_view *v);
/* 显示的百分比（四舍五入），zoom 为 0 时为 100 */
int vw_percent(const vw_view *v);
/* 相册切换：cur + dir 在 [0, n) 内返回它，否则返回 cur（不循环，设计稿首尾按钮隐藏） */
int vw_nav(int cur, int n, int dir);
/* 附件宽高 aw×ah 可能是 EXIF 转正前的（相机竖拍存成横图）：缩略图 tw×th（解码时已转正）方向相反时对调。
 * 结果写到 ow / oh；任一方正方形或未知时照原样（T033/T034 复核 4） */
void vw_meta_size(int aw, int ah, int tw, int th, int *ow, int *oh);
