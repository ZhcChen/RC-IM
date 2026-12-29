/* 基础控件（022 T090）：按钮、图标按钮、开关、分段、复选、单选、单行输入框、细覆盖滚动条、可变行高虚拟列表、
 * 加载态与空态。全部自绘（cui_canvas），外观取设计稿 ui-v4（.btn / .dk-tbtn / .icon-btn / .toggle / .dk-seg /
 * .dk-check / .dk-checkrow / .dk-field / .scroll::-webkit-scrollbar / .dk-empty）。即时模式：每帧调用，返回本帧交互。
 * 可聚焦控件支持 Tab 进入，回车 / 空格触发；分段与单选组获得焦点后 ←→ / ↑↓ 切换。只在界面线程使用。
 * 多行编辑器是 T091（ui/editor.*），不在这里。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>
#include <stddef.h>

#include "vlist.h"

/* 按钮 */
typedef enum {
    UI_BTN_PRIMARY,   /* .btn：44 高、主色底白字、--r-md */
    UI_BTN_SOFT,      /* .btn.ghost：44 高、主色浅底主色字 */
    UI_BTN_TEXT,      /* .dk-tbtn：36 高、主色字，悬停浅底 */
    UI_BTN_ACCENT,    /* .dk-tbtn.accent：36 高、主色底白字 */
    UI_BTN_DANGER,    /* .dk-tbtn.danger：36 高、危险色字 */
} ui_btn_kind;
/* width 为 CUI_FIT 时按文字宽度；返回是否点击（鼠标或焦点下回车 / 空格）。disabled 时半透明、不响应。 */
bool ui_button(cui_ctx *ui, const char *id, const char *label, const char *icon, ui_btn_kind kind, cui_size width, bool disabled);
/* .icon-btn：40 圆、图标 24；tooltip 非空时悬停 0.5 秒显示悬浮提示 */
bool ui_icon_button(cui_ctx *ui, const char *id, const char *icon, const char *tooltip, bool disabled);

/* .toggle：36×20；点击或回车 / 空格切换 *on，返回是否变化 */
bool ui_switch(cui_ctx *ui, const char *id, bool *on, bool disabled);
/* 带文字的开关行（文字在左、开关在右，整行可点，悬停浅底） */
bool ui_switch_row(cui_ctx *ui, const char *id, const char *label, bool *on, bool disabled);

/* .dk-seg：圆角胶囊分段；返回是否变化。disabled 可为 NULL。 */
bool ui_segmented(cui_ctx *ui, const char *id, const char *const *items, int n, int *index, const bool *disabled, cui_size width);

/* 复选行（.dk-checkrow + 圆形 .dk-check）：返回是否变化 */
bool ui_checkbox(cui_ctx *ui, const char *id, const char *label, bool *on, bool disabled);
/* 圆形勾选框（.dk-check：22、边 2 --badge-muted；选中为主色底白勾），在 (x, y) 处绘制（paint 回调里用） */
void ui_paint_round_check(cui_ctx *ui, float x, float y, bool on, bool disabled);
/* 单选组：每项一行（圆环 + 圆点），返回是否变化；获得焦点后 ↑↓ 移动选择（跳过禁用项、不循环） */
bool ui_radio_group(cui_ctx *ui, const char *id, const char *const *items, int n, int *index, const bool *disabled);

/* 单行输入框（.dk-field：标题 13/600 主色，框 1.5px --separator、聚焦主色、出错危险色，--r-sm） */
typedef struct {
    const char *label;        /* 框上方的标题，可空 */
    const char *placeholder;
    const char *error;        /* 非空时边框为危险色，并在框下显示 */
    bool password;
    bool disabled;
    cui_size width;           /* 默认 CUI_FILL */
    bool autofocus;           /* 该框第一次出现（id 下还没有编辑状态）时取得焦点 */
} ui_input_opts;
/* 返回 CUI_CHANGED / CUI_SUBMITTED / CUI_FOCUSED / CUI_BLURRED 标志 */
int ui_input(cui_ctx *ui, const char *id, char *buf, size_t cap, const ui_input_opts *o);

/* 细覆盖滚动条：在 view 的右缘画宽 6、圆角 3 的滑块（--text-tertiary 50%），alpha 0..1 */
void ui_scrollbar_paint(cui_ctx *ui, cui_rect view, float content_h, float scroll, float alpha);

/* 可变行高虚拟列表：只构建 / 绘制可见行。状态由调用方保存（零初始化即可）。 */
typedef struct {
    float scroll;
    double scrolled_at;       /* 最近一次滚动的时间（滚动条显示 1 秒后淡出） */
    bool dragging;            /* 正在拖滑块 */
    float drag_y0, drag_s0;
    int first, last;          /* 本帧可见行（闭区间），供测试与截图 */
} ui_vlist_state;
/* 行绘制：r 为行在窗口中的矩形，hovered 为鼠标是否在该行 */
typedef void (*ui_vlist_paint_fn)(cui_ctx *ui, int index, cui_rect r, bool hovered, void *user);
/* 返回本帧被点击的行，没有为 -1。user 在本帧结束前须保持有效。overscan 为可见区上下多画的像素。 */
int ui_vlist(cui_ctx *ui, const char *id, const vlist *v, ui_vlist_state *st, cui_size width, cui_size height,
             ui_vlist_paint_fn paint, void *user, float overscan);
/* 把第 i 行滚到可见（下一帧生效：需要视口高度，取上一帧布局） */
void ui_vlist_reveal(cui_ctx *ui, const char *id, const vlist *v, ui_vlist_state *st, int i);

/* 加载态：转圈（主色，size 直径），text 非空时下方显示 --text-secondary 13px 文字；在父容器里居中 */
void ui_loading(cui_ctx *ui, const char *id, const char *text, float size);
/* 空态（.dk-empty：64 圆主色浅底图标，标题 15/600，说明 13 --text-secondary，居中） */
void ui_empty(cui_ctx *ui, const char *id, const char *icon, const char *title, const char *desc);
