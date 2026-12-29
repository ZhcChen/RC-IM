/* 头像（022 T090）：有图片纹理时画圆形图片，否则回落到渐变圆 + 首字母（规则与 iOS / macOS V4Avatar 一致：
 * 色号按 key 的码点和取模，首字母取前两个词的首字）。收藏会话为主色底 + 星标；可选在线绿点。
 * 图片：调用方直接给纹理（image），或给图片管线的来源（src，022 T092：经 imgcache 向核心请求、解码后上传纹理）；
 * 加载中、失败（没有头像、不支持、网络失败）时回落首字母。有图片尺寸时按“填满并居中裁切”取图（不拉伸）。只在界面线程使用。
 * 现有页面仍用 widgets.h 的 draw_avatar（原型规则：色号来自夹具），截图逐字节不变；新页面用这里。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>

#include "chatly_core.h"

typedef struct {
    const char *name;     /* 显示名（首字母来源） */
    const char *key;      /* 色号来源（用户 / 会话 id）；空时用 name */
    int color;            /* 1..7 指定色号；0 按 key 计算 */
    cui_texture image;    /* 图片纹理（0 表示没有 → 首字母） */
    int image_w, image_h; /* 图片像素尺寸（填满裁切用）；0 时整张拉伸到圆里 */
    const cc_image_ref *src; /* 图片管线来源（image 为 0 时用；NULL 不请求） */
    bool saved;           /* 收藏会话：主色底 + 星标 */
    bool online;          /* 右下角在线点 */
    cui_color ring;       /* 在线点白边的颜色（一般为所在背景色） */
} ui_avatar_spec;

/* 在 paint 回调里于矩形 r（正方形）画头像 */
void ui_avatar_paint(cui_ctx *ui, cui_rect r, const ui_avatar_spec *a);
/* 作为一个 size×size 的画布放进布局，返回是否被点击 */
bool ui_avatar(cui_ctx *ui, const char *id, float size, const ui_avatar_spec *a);
