/* 文本编辑器的 CUI 接入（022 T091）：输入采集、排版、绘制、鼠标选择、输入法候选窗定位、剪贴板。
 * 模型（按键规则、撤销重做、字素）在 editor.h，这里只负责把 CUI 的输入转给模型并画出来。
 *
 * 输入：ed_view_install_hook 在每个 cui_ctx 上装一个输入钩子（cui_set_input_hook）。编辑器有焦点时，
 *   钩子按到达顺序收下编辑键（回车、退格、删除、方向、Home/End、空格、主修饰键 + A/C/V/X/Y/Z）与提交的文字，
 *   并吞掉它们（不再进 CUI 的聚合输入）；Tab、Esc、功能键和其他组合键照常交给 CUI 与应用快捷键。
 *   同一时刻只有一个编辑器有焦点。
 * 输入法：组字文字经补丁 cui-text-input-api / cui-macos-ime-preedit 的 cui_preedit_text 读取并内联显示（带下划线）；
 *   候选窗位置每帧经 cui_set_text_input_rect 报给平台（Windows 由系统输入法自己画组字窗）。
 * 每帧调用顺序：ed_view_update（处理本帧输入，返回 ED_ACT_*）→ 调用方按 ed_view_lines 定高度 → ed_view_build（声明画布）。
 * 只在界面线程使用。 */
#pragma once
#include <cui/cui.h>

#include "editor.h"

typedef struct {
    cui_font font;
    float size, line_h;
    cui_color text, placeholder, caret, selection;
    const char *placeholder_text;
} ed_view_style;

/* 排队的输入事件。key == 0 表示文字（text_off/text_len 指向 ed_view.tq 里的字节）；
 * composing：事件到达时输入法是否在组字（按到达时刻判断按键归属，不按帧末的组字状态） */
typedef struct { int key; int mods; bool repeat, composing; int text_off, text_len; } ed_view_event;

struct ed_view;
/* 回车钩子：没有组字时、交给编辑器之前调用（调用方据此先处理 @ 建议等）。返回 ED_ACT_*，非 0 表示已处理、不再交给编辑器 */
typedef int (*ed_view_enter_fn)(struct ed_view *v, int mods, bool repeat, void *user);
/* 导航键钩子（D13 @ 候选）：↑ ↓ Tab，同样只在没有组字时、交给编辑器之前调用；key 为 cui_key。返回非 0 表示已处理。
 * Tab 默认不归编辑器（留给焦点切换），只有 claim_tab 为真（候选弹出期间，调用方每帧设置）时才收进队列 */
typedef int (*ed_view_nav_fn)(struct ed_view *v, int key, int mods, bool repeat, void *user);

typedef struct ed_view {
    editor ed;
    cui_id id;               /* 画布 id（上一帧声明的），0 表示还没声明过 */
    int max_lines;           /* 最多显示几行，再多就在框内滚动 */
    float scroll_y;
    double caret_time;       /* 光标闪烁起点：编辑、移动、按下鼠标时重置 */
    float wrap_w;            /* 上一帧的排版宽度 */
    ed_line *lines;          /* 正文的视觉行（按键与鼠标命中用） */
    int nlines, lines_cap;
    unsigned layout_ver, ver; /* 排版时的内容版本与当前版本，变了才重排 */
    /* 显示用（本帧有效，帧内存）：组字时为插入了组字文字的文本与它的视觉行，否则就是正文 */
    const char *disp;
    int disp_len, disp_caret, pre0, pre1;
    const ed_line *dlines;
    int ndlines;
    int drag_a, drag_b;      /* 双击拖选时最初选中的词 */
    /* 输入队列：按需增长，不设条数与字节上限（输入法一次上屏可能是几十个 WM_CHAR 或几百字节的 insertText） */
    ed_view_event *q;
    int nq, qcap;
    char *tq;                /* 文字事件的字节（各自 NUL 结尾） */
    int tq_len, tq_cap;
    bool follow;             /* 外部改了正文（ed_view_touch）：下一帧让光标可见、钳制滚动 */
    ed_view_enter_fn on_enter;
    void *on_enter_user;
    ed_view_nav_fn on_nav;
    void *on_nav_user;
    bool claim_tab;
    /* 粘贴附件（022 T094）：非 NULL 时替换剪贴板的 has_image——返回 true（剪贴板里有文件或图片）则粘贴交给调用方
     * （ED_ACT_PASTE_IMAGE），文本不插入。只有输入栏设置；其他输入框照常粘贴文本 */
    bool (*paste_attach)(void *user);
    bool dragging;           /* 鼠标拖选中 */
    int clicks;              /* 1 单击 2 双击（按词） 3 三击（全选） */
    double last_click;
    cui_vec2 last_pos;
} ed_view;

bool ed_view_init(ed_view *v, int max_bytes, int max_lines);
void ed_view_free(ed_view *v);
/* 每个 cui_ctx 调一次（app_init）：装上输入钩子 */
void ed_view_install_hook(cui_ctx *ui);

/* 输入框的默认样式：CUI 正文字体与主题色（与原 CUI 无边框输入框的外观一致） */
ed_view_style ed_view_default_style(cui_ctx *ui, const char *placeholder);

/* 处理本帧收到的按键与文字、同步输入法组字，按上一帧宽度重排。返回本帧动作的并集（ED_ACT_*）。
 * 遇到要调用方处理的动作（发送、↑ 编辑上一条、粘贴图片）就停下，返回时正文正是那一刻的状态；
 * 之后到达的事件留到下一帧（并请求重绘），所以同一帧里“文字 → 回车 → 文字”只发回车之前的文字。 */
int ed_view_update(ed_view *v, cui_ctx *ui, const ed_view_style *st);
/* 当前要显示的行数（1..max_lines），调用方据此定输入框高度 */
int ed_view_lines(const ed_view *v);
/* 声明编辑器画布（宽 w，高 = 行数 × 行高），处理鼠标选择，报告输入法候选窗位置 */
void ed_view_build(ed_view *v, cui_ctx *ui, const char *id, cui_size w, const ed_view_style *st);

bool ed_view_focused(const ed_view *v, cui_ctx *ui);
/* 当前有焦点的编辑器（没有时为 NULL）；无头场景断言用 */
ed_view *ed_view_focused_view(cui_ctx *ui);
void ed_view_focus(ed_view *v, cui_ctx *ui);
/* 外部改了正文（发送后清空、载入草稿）后调用：下一帧重排，并让光标可见、把框内滚动钳到新内容范围 */
void ed_view_touch(ed_view *v);

/* ---- 剪贴板：编辑器与消息文字选择共用。默认用平台层（T093）的 plat_clipboard_get_text / set_text（系统剪贴板，
 *      只认文本，has_image 为空）；平台层能识别剪贴板图片后，在这里补 has_image 即接通“粘贴图片转附件”。
 *      ui_clipboard_set 可整体替换（无头截图用内存剪贴板，避免写用户的系统剪贴板）；传 NULL 恢复默认。 ---- */
void ui_clipboard_set(const ed_clipboard *c);
ed_clipboard ui_clipboard(cui_ctx *ui);

/* 双击、三击计数（编辑器与消息文字共用）：同一位置附近 0.4 秒内连续按下 */
int ui_click_count(double now, cui_vec2 pos, double *last_t, cui_vec2 *last_pos, int *count);
