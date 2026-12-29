/* 可变行高虚拟列表与细覆盖滚动条的纯计算（022 T090）。不依赖 CUI，ui_tests 直接覆盖；绘制与输入在 controls.c。
 *
 * 用法：每帧（或行高变化时）vlist_set_heights 填行高，得到前缀和；滚动位置由调用方保存（像素，0 为顶部）。
 * vlist_visible 用二分查找给出可见区（含 overscan）的首尾下标，只构建 / 绘制这些行。
 * 行高变了或在顶部插入了行时，用 vlist_anchor_capture / vlist_anchor_restore 保持视口里第一行不跳。 */
#pragma once
#include <stdbool.h>

typedef struct {
    float *off;   /* off[i] = 第 i 行顶部，off[count] = 总高（不含 pad） */
    int count, cap;
    float gap;    /* 行间距（最后一行后面不加） */
    float pad_top, pad_bottom;
} vlist;

/* 释放 off。结构体可以零初始化后直接使用。 */
void vlist_free(vlist *v);
/* 设置行高（h 为 n 个非负数，负数按 0）；内存不足时返回 false 并清空。 */
bool vlist_set_heights(vlist *v, const float *h, int n);
/* 内容总高：pad_top + 各行高 + 行间距 + pad_bottom */
float vlist_total(const vlist *v);
/* 第 i 行顶部（含 pad_top）与高度；i 越界时按两端夹住 */
float vlist_row_top(const vlist *v, int i);
float vlist_row_height(const vlist *v, int i);
/* 内容坐标 y 所在的行；落在行间距里算下一行；y 在内容之前 / 之后返回 0 / count-1；空列表 -1 */
int vlist_index_at(const vlist *v, float y);
/* 行（不含间距）命中：y 正好在某行内返回下标，在间距、pad 或范围外返回 -1 */
int vlist_hit(const vlist *v, float y);
/* 可见区 [scroll, scroll + view_h) 与 overscan 像素扩展后，覆盖到的首尾行（闭区间）；空列表或视口高 ≤ 0 时 first = 0、last = -1 */
void vlist_visible(const vlist *v, float scroll, float view_h, float overscan, int *first, int *last);
/* 最大滚动距离与夹紧 */
float vlist_max_scroll(const vlist *v, float view_h);
float vlist_clamp_scroll(const vlist *v, float scroll, float view_h);
/* 让第 i 行完整可见的最小滚动（已可见时不动；比视口高时对齐顶部） */
float vlist_reveal(const vlist *v, int i, float scroll, float view_h);

/* 锚点：视口顶部所在行及其在视口内的偏移 */
typedef struct { int index; float delta; } vlist_anchor;
vlist_anchor vlist_anchor_capture(const vlist *v, float scroll);
/* 行高更新后恢复：inserted_before 为锚点行之前新插入的行数（顶部加载更早消息时） */
float vlist_anchor_restore(const vlist *v, vlist_anchor a, int inserted_before, float view_h);

/* 细覆盖滚动条（设计稿 .scroll::-webkit-scrollbar：宽 6、圆角 3）：
 * 内容不超过视口时 visible = false；滑块高度按比例、不小于 min_thumb；track_pad 为轨道上下留白。 */
typedef struct { bool visible; float y, h; } vscrollbar;
vscrollbar vscrollbar_metrics(float view_h, float content_h, float scroll, float track_pad, float min_thumb);
/* 拖动滑块：按下时的滚动位置 scroll0、鼠标位移 dy，返回新的滚动位置（已夹紧） */
float vscrollbar_drag(float view_h, float content_h, float scroll0, float dy, float track_pad, float min_thumb);
