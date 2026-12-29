/* 浮层宿主的纯逻辑（022 T090）：定位与翻转、菜单键盘导航、快捷键匹配、关闭条件、悬浮提示计时。
 * 不依赖 CUI，ui_tests 直接覆盖；绘制与输入接线在 overlay.c。
 * 行为对齐 desktop-macos 的 MacContextMenu（MacMenuNavigation / MacMenuPlacement）：
 * - 右键菜单以鼠标为左上角，右侧放不下向左翻、下方放不下向上翻，翻转后仍放不下时贴窗口边缘（留 margin）；
 * - 锚点菜单（下拉、按钮菜单）默认在锚点下方，放不下翻到上方，两边都放不下时取优先侧并夹回窗口；
 * - 比窗口还高时压到窗口高度（卡片内滚动，clipped = true）。 */
#pragma once
#include <stdbool.h>

typedef struct { float x, y, w, h; } ov_rect;

typedef struct {
    ov_rect r;        /* 最终位置与尺寸（窗口坐标，左上角原点） */
    bool flip_x;      /* 向点 / 锚点左侧展开（右缘对齐） */
    bool flip_y;      /* 向点 / 锚点上方展开 */
    bool clipped;     /* 内容高度超过可用高度，被压缩 */
} ov_place;

#define OV_MARGIN 8.0f
#define OV_GAP 6.0f

/* 在点 (px, py) 弹出（右键菜单）；prefer_leading 为 true 时优先向左展开（己方消息）。 */
ov_place ov_place_at_point(float px, float py, float w, float h, float vw, float vh, float margin, bool prefer_leading);

typedef enum { OV_ALIGN_START, OV_ALIGN_CENTER, OV_ALIGN_END } ov_align;
/* 在锚点矩形旁弹出：above 为 true 时优先上方，否则下方；放不下翻到另一侧。
 * align：与锚点左缘 / 中线 / 右缘对齐，随后夹回窗口（留 margin）。 */
ov_place ov_place_around(ov_rect anchor, float w, float h, float vw, float vh, float gap, float margin, bool above, ov_align align);

/* 菜单行的标志 */
enum {
    OV_ITEM_DISABLED = 1u << 0,
    OV_ITEM_SEPARATOR = 1u << 1,  /* 分隔线（不可选） */
    OV_ITEM_HEADER = 1u << 2,     /* 标题 / 说明行（不可选） */
    OV_ITEM_DANGER = 1u << 3,     /* 危险操作（红色） */
    OV_ITEM_CHECKED = 1u << 4,    /* 行尾对勾（下拉的当前项、开关类菜单项） */
    OV_ITEM_SUBMENU = 1u << 5,    /* 有子菜单（行尾箭头，→ / 回车 / 点击进入） */
};
static inline bool ov_item_selectable(unsigned flags) { return !(flags & (OV_ITEM_DISABLED | OV_ITEM_SEPARATOR | OV_ITEM_HEADER)); }

/* ↑↓ 移动高亮：跳过分隔线、标题与禁用项，首尾循环；cur 无效（< 0 或不可选）时 delta ≥ 0 取第一项、否则取最后一项。
 * 没有可选项时返回 -1。 */
int ov_menu_move(const unsigned *flags, int n, int cur, int delta);
/* Home / End：第一 / 最后一个可选项，没有时 -1 */
int ov_menu_first(const unsigned *flags, int n);
int ov_menu_last(const unsigned *flags, int n);

/* 快捷键：key 为调用方的键码（CUI_KEY_*），mods 为修饰键位（CUI_MOD_*）。
 * 菜单打开时按下的键对应的菜单项（只匹配可选项、修饰键完全一致），没有返回 -1。key ≤ 0 的项不参与匹配。 */
typedef struct { int key, mods; } ov_shortcut;
int ov_menu_shortcut_target(const unsigned *flags, const ov_shortcut *sc, int n, int key, int mods);

/* 关闭条件 */
typedef enum { OV_KIND_MENU, OV_KIND_DIALOG, OV_KIND_TOOLTIP } ov_kind;
typedef struct {
    bool esc;            /* 按下 Esc */
    bool press_outside;  /* 在浮层卡片以外按下鼠标（左或右键） */
    bool focus_lost;     /* 窗口失去焦点 */
    bool scroll;         /* 滚轮 */
    bool resized;        /* 窗口尺寸变化 */
    bool key_other;      /* 其他按键（悬浮提示用） */
} ov_events;
/* 菜单：Esc、点外部、失焦、滚动、改变窗口大小都关闭（宿主只把“菜单外的滚轮”和“打开后由有焦点变失焦”传进来）。
 * 弹窗：Esc、点遮罩关闭（persistent 时都不关）；失焦、滚动、改变大小不关。
 * 悬浮提示：任何按下、按键、失焦、滚动都关闭（CUI 1.5 无公开的滚轮 / 任意按键查询，宿主目前只传 Esc、按下、失焦，
 * 滚动与打字靠鼠标离开目标后不再调用 overlay_tooltip 收起）。 */
bool ov_should_close(ov_kind kind, bool persistent, ov_events ev);

/* 悬浮提示计时：同一个目标停留 delay 秒后显示；换目标时，若刚有提示显示（warm 内）则立即显示（与 macOS 一致）。 */
typedef struct {
    unsigned key;        /* 当前悬停目标（0 无） */
    double since;        /* 开始悬停的时间 */
    bool shown;          /* 当前目标的提示是否已显示 */
    double last_shown;   /* 上次有提示显示的时间（用于 warm） */
    bool ever_shown;     /* last_shown 是否有效 */
} ov_tip_timer;
#define OV_TIP_DELAY 0.5
#define OV_TIP_WARM 0.6
/* 每帧调用：key 为本帧悬停的目标（0 表示没有），返回本帧是否显示 */
bool ov_tip_update(ov_tip_timer *t, unsigned key, double now);

/* ---- 重绘闸门（性能：阻断浮层 / 全屏查看器静止时不再每帧请求重绘） ----
 * 即时模式界面里，输入用的是上一帧的布局，所以一次可见状态变化后还要再来一帧才稳定；除此之外，只有“持续在变”的内容
 * （转圈、视频播放、拖动）才需要逐帧。每帧开头与结尾各取一次状态签名（只放会影响画面的量，鼠标位置要放进去：悬停高亮
 * 由它决定），调用 ov_redraw_gate 得到本帧结束时是否还要请求下一帧：
 *   busy 或 状态变了 或 上一帧状态变了（pending）→ 要；否则不要，帧率归零，等下一次输入 / 唤醒事件。 */
typedef struct {
    int kind;                /* 0 无，1 菜单，2 对话框（查看器用 0/1 表示是否打开） */
    int a, b, c;             /* 当前页深度 / 高亮 / 焦点 / 当前下标等整数状态 */
    float x, y, z, u, v;     /* 滚动 / 缩放 / 平移 / 鼠标位置等浮点状态 */
    unsigned flags;          /* 布尔状态位 */
} ov_sig;
bool ov_sig_equal(const ov_sig *p, const ov_sig *q);
#define OV_SETTLE_FRAMES 2
/* settle 为调用方保存的“还要补几帧”计数（打开时置 OV_SETTLE_FRAMES + 1）：状态变了就重置为 OV_SETTLE_FRAMES，之后每帧减一直到 0。
 * 返回本帧是否还要请求重绘。 */
bool ov_redraw_gate(bool busy, bool changed, int *settle);
