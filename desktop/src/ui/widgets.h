/* 通用绘制件（022 T087 从原型拆出；T090 基础组件在这里扩展）。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>
#include <stddef.h>

#include "vm.h"

/* 名字首字母：多个词取前两个词的首字，否则取首字；转大写（与设计稿 mock.js 一致） */
void initials(const char *name, char *out, size_t cap);
/* 头像：渐变圆 + 首字母；saved 为主色底 + 星标；online 时右下角绿点（白边为 ring 色） */
void draw_avatar(cui_ctx *ui, float x, float y, float size, const char *name, int av, bool saved, bool online, cui_color ring);
/* 同 draw_avatar；src 有头像来源（vm_avsrc）且图片已就绪时画圆形图片（经 imgcache 请求，同一缓存键只请求一次），
 * 没有来源 / 加载中 / 失败 / 收藏会话时仍画首字母渐变 */
void draw_avatar_src(cui_ctx *ui, float x, float y, float size, const char *name, int av, bool saved, bool online, cui_color ring,
                     const vm_avsrc *src);
/* 未读角标：min 22×22，pad 0 7，13px/600 */
float badge_w(cui_ctx *ui, const char *t);
void draw_badge(cui_ctx *ui, float x, float y, const char *t, cui_color bg, cui_color fg);
/* 发送状态（VM_ST_*）的 16px 图标 */
void draw_status_tick(cui_ctx *ui, float x, float y, int st, cui_color col);
/* 气泡底：阴影 + 圆角（尾巴一角 4px）+ 尾巴 */
void draw_bubble_bg(cui_ctx *ui, cui_rect b, bool me, bool tail, cui_color fill, bool media_top);
/* 行内居中的白字胶囊（日期、系统提示） */
void paint_pill(cui_ctx *ui, cui_rect row, float y, const char *t, cui_color bg, float fs, cui_font f);
