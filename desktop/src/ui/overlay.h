/* 浮层宿主（022 T090）：菜单、右键菜单、下拉、弹窗、确认框、提示条、悬浮提示，全部自绘（不用系统原生外观）。
 *
 * 外观取设计稿 ui-v4：.ctx-menu / .dk-pop（--bg-elevated、--r-md、--shadow-pop、行 7 14、图标 20、间距 12、--fs-md，
 * 快捷键 --fs-xs --text-tertiary，分隔线 --separator），.dk-confirm / .dk-tbtn（确认框），.modal（弹窗），
 * .desk-toast（提示条：顶部居中、黑 75%、13px、1.8 秒、不拦截鼠标）。行为对齐 desktop-macos MacContextMenu：
 * 定位翻转见 overlay_logic.h；↑↓ 选择（跳过分隔线与禁用项、首尾循环）、Home/End、回车/空格执行、→ 进入子菜单、← 返回，
 * 菜单项快捷键在菜单打开时生效；Esc、点外部、滚轮、窗口失焦、改变窗口大小时关闭。
 *
 * 用法（只在界面线程）：
 *   - 页面在构建时调用 overlay_menu_at / overlay_menu_around / overlay_dialog 打开（条目会被复制，调用后可释放）；
 *     overlay_tooltip 在悬停时每帧调用；overlay_toast 随时调用。
 *   - 每帧页面构建之后调用 overlay_frame(ui)：处理浮层的输入并在最上层构建（不打开任何浮层时不构建任何节点）。
 *   - 选择结果经 overlay_take 取（下一帧页面里取即可）。
 *   - 有阻断浮层（菜单 / 确认框 / 自定义弹窗）时 overlay_is_open() 为 true，页面自己的 Esc 等全局快捷键应让路。
 * 浮层打开期间拦截下层的鼠标（整窗透明捕获层）并把键盘焦点移到浮层，关闭后焦点不自动回到原输入框。 */
#pragma once
#include <cui/cui.h>
#include <stdbool.h>

#include "overlay_logic.h"

typedef struct ov_item {
    const char *label;          /* 显示文字（已翻译）；分隔线可空 */
    const char *icon;           /* 设计稿图标名（theme/v4_icons），可空 */
    const char *kbd;            /* 行尾快捷键提示（如 "⌘C"），可空 */
    int key, mods;              /* 菜单打开时匹配的快捷键（CUI_KEY_* 与 CUI_MOD_*），key 为 0 不匹配 */
    unsigned flags;             /* OV_ITEM_* */
    int id;                     /* 调用方的动作号，选中后经 overlay_take 返回 */
    const struct ov_item *sub;  /* 子菜单（flags 含 OV_ITEM_SUBMENU） */
    int sub_n;
} ov_item;

enum { OV_DISMISSED = -1, OV_DLG_CANCEL = 0, OV_DLG_OK = 1 };
typedef struct {
    int tag;       /* 打开时传入的标签 */
    int id;        /* 菜单：所选项的 id；确认框：OV_DLG_OK / OV_DLG_CANCEL；未选择就关闭：OV_DISMISSED */
    bool checked;  /* 确认框的勾选项状态 */
} ov_result;

typedef struct {
    const char *title;
    const char *body;        /* 可空 */
    const char *ok;          /* 确认按钮文字（空时用多语言“确定”） */
    const char *cancel;      /* 取消按钮文字（空时用多语言“取消”）；no_cancel 时不显示 */
    const char *check;       /* 可选的勾选项（如“同时为对方删除”），可空 */
    const char *icon;        /* 标题左侧的图标（在主色浅底圆里），可空 */
    bool danger;             /* 确认按钮为危险色 */
    bool persistent;         /* Esc 与点遮罩不关闭 */
    bool no_cancel;          /* 只有一个按钮（提示框） */
} ov_dialog;

/* 清空全部浮层状态（新建 ctx 或截图场景开始时） */
void overlay_reset(void);

/* 右键菜单：以 (x, y) 为角弹出（窗口坐标）；prefer_leading 优先向左展开 */
bool overlay_menu_at(int tag, const ov_item *items, int n, float x, float y, bool prefer_leading);
/* 锚点菜单 / 下拉：在 anchor 下方（above 时上方）弹出，min_w 为最小宽度（下拉一般传锚点宽度） */
bool overlay_menu_around(int tag, const ov_item *items, int n, cui_rect anchor, bool above, ov_align align, float min_w);
/* 确认框 / 提示框 */
void overlay_dialog(int tag, const ov_dialog *d);
/* 关闭菜单与确认框（不产生结果） */
void overlay_close(void);
/* 当前是否有阻断浮层（菜单、确认框、自定义弹窗） */
bool overlay_is_open(void);
bool overlay_menu_open(void);
/* 取出一个结果（先进先出，最多保留 32 个，满了丢最旧的）。overlay_take 取任意 tag，只应在唯一的分发点使用；
 * 各组件 / 页面取自己的结果用 overlay_take_tag，避免取走别人的。 */
bool overlay_take(ov_result *out);
bool overlay_take_tag(int tag, ov_result *out);

/* 提示条：seconds ≤ 0 时用设计稿的 1.8 秒 */
void overlay_toast(const char *text, double seconds);
/* 悬浮提示：在目标被悬停的每一帧调用（key 为目标的稳定标识，非 0）；停留 0.5 秒后显示在 anchor 下方（放不下翻到上方） */
void overlay_tooltip(unsigned key, cui_rect anchor, const char *text);

/* 每帧在页面之后调用 */
void overlay_frame(cui_ctx *ui);

/* 自定义弹窗（.modal：标题栏 56 + 关闭按钮，内容由调用方用 CUI 组件构建）。
 * *open 为 false 时不构建、返回 false；Esc、点遮罩、点关闭按钮把 *open 置 false（persistent 时只有关闭按钮）。
 * 返回 true 时必须调用 overlay_modal_end。 */
bool overlay_modal_begin(cui_ctx *ui, const char *id, const char *title, float width, bool *open, bool persistent);
/* 同上，back 非 NULL 时标题左侧多一个返回按钮（.modal-head.dp-hb）：点它或按 Esc 时 *back = true（不关闭），
 * 由调用方回到上一级；关闭按钮与点遮罩仍是关闭整个弹窗（022 T050 设置页） */
bool overlay_modal_begin_ex(cui_ctx *ui, const char *id, const char *title, float width, bool *open, bool persistent, bool *back);
void overlay_modal_end(cui_ctx *ui);

/* 整窗自定义层（022 T033 图片查看器、T034 表情面板）：和自定义弹窗同一 z 层、同样算阻断浮层（overlay_is_open 为 true，
 * 页面自己的 Esc 让路）、独占焦点范围；不画遮罩也不处理 Esc / 点外部，内容（含遮罩、关闭规则）全由调用方构建。
 * 返回 true 表示本帧刚打开（上一帧没有弹窗 / 层），调用方可借此把焦点移进来。必须配对 overlay_layer_end。
 * overlay_layer_esc：本帧 Esc 是给这一层的（宿主菜单 / 确认框打开时它们先处理）；overlay_host_busy：宿主菜单或确认框开着 */
bool overlay_layer_begin(cui_ctx *ui, const char *id);
void overlay_layer_end(cui_ctx *ui);
bool overlay_layer_esc(cui_ctx *ui);
bool overlay_host_busy(void);

/* 测试与截图用：当前菜单 / 确认框的位置（没有时 w = 0） */
ov_place overlay_debug_menu_place(void);
int overlay_debug_menu_highlight(void);
/* 当前菜单（所在页）里文字为 label 的项的页内下标，没有或菜单没开为 -1（无头场景按文字点菜单项用） */
int overlay_debug_menu_find(const char *label);
bool overlay_debug_tooltip_shown(void);
const char *overlay_debug_toast(cui_ctx *ui);
void overlay_debug_dialog_rects(cui_rect *card, cui_rect *ok, cui_rect *cancel, cui_rect *check);
