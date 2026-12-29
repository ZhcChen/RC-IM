/* 可选中复制的静态文字（022 T091）：消息气泡正文按住拖选、双击选词、三击全选，主修饰键 + C 复制。
 * 文字用 ui/text.h 的段落排版（para_t），选区为正文字节偏移；复制时去掉可点击片段标记（\x01 / \x02）。
 * 同一时刻只有一段文字有选区（按消息 id 区分）；在别处按下鼠标即取消。只在界面线程使用。
 * 每帧：sel_frame_begin → 每条消息 sel_pointer → sel_frame_end。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>

#include "text.h"

void sel_frame_begin(cui_ctx *ui);
/* 一条消息画布的鼠标交互。key 为消息 id；base 为段落的源文本（para 的片段指向它）；origin 为段落左上角相对画布的位置。
 * 返回 true 表示鼠标在文字上（调用方可显示文本光标、并跳过本次单击的其他处理）。 */
bool sel_pointer(cui_ctx *ui, const char *key, const char *base, const para_t *para, cui_vec2 origin, cui_canvas_result res);
void sel_frame_end(cui_ctx *ui);

/* key 这段文字当前的选区（a < b 时有选区） */
bool sel_range(const char *key, int *a, int *b);
/* 在段落底下画选区（ox, oy 为段落左上角的绝对坐标），在 para_draw 之前调用 */
void sel_paint(cui_ctx *ui, const para_t *p, const char *base, float ox, float oy, int a, int b, cui_color col);
/* 把选中的文字写进剪贴板（ui_clipboard），没有选区返回 false */
bool sel_copy(cui_ctx *ui);
bool sel_active(void);
void sel_clear(void);

/* 段落内命中：x, y 相对段落左上角，返回源文本里最近的字符边界 */
int sel_hit(cui_ctx *ui, const para_t *p, const char *base, float x, float y);
