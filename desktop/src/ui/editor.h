/* 文本编辑器模型（022 T091）：纯 C，不依赖 CUI，便于单测；绘制与输入接入见 ui/editor_view.h。
 *
 * - 文本为 UTF-8，光标、选区都是字节偏移，且总落在字素簇边界上（emoji ZWJ 序列、肤色、旗帜、组合附加符号、
 *   变体选择符、韩文字母组合按一个单位移动与删除；规则是简化版 UAX #29，见 editor.c）。非法 UTF-8 按单字节处理。
 * - 撤销重做：快照栈。连续输入、连续退格、连续向前删除各自合并成一步；移动光标、改选区、粘贴、剪切、换行、
 *   输入法以外的整体替换都会断开合并；在非空白后输入空白也断开（按词撤销）。
 * - 输入法组字（preedit）：组字期间编辑器不处理任何按键（回车、退格、方向键归输入法），提交的文字经
 *   editor_insert_text 进入，同时结束组字。组字文字只用于显示（editor_display），不进入正文与撤销栈。
 * - 按键规则与 desktop-flutter MessageComposer 一致（见 ed_enter_action、ed_up_edits_last）。
 * 只在界面线程使用。 */
#pragma once
#include <stdbool.h>
#include <stddef.h>

/* 按键（与 cui_key 无关；editor_view.c 负责映射） */
typedef enum {
    ED_KEY_NONE = 0,
    ED_KEY_ENTER, ED_KEY_BACKSPACE, ED_KEY_DELETE,
    ED_KEY_LEFT, ED_KEY_RIGHT, ED_KEY_UP, ED_KEY_DOWN, ED_KEY_HOME, ED_KEY_END,
    ED_KEY_A, ED_KEY_C, ED_KEY_V, ED_KEY_X, ED_KEY_Y, ED_KEY_Z,
} ed_key;
/* 修饰键：取值与 CUI_MOD_* 相同 */
enum { ED_MOD_SHIFT = 1, ED_MOD_CTRL = 2, ED_MOD_ALT = 4, ED_MOD_SUPER = 8 };

/* 发送快捷键偏好：默认 Enter 发送、Shift+Enter 换行；Ctrl(Cmd)+Enter 模式下反过来 */
typedef enum { ED_SEND_ENTER = 0, ED_SEND_CTRL_ENTER } ed_send_mode;

/* 回车的处理结果 */
typedef enum {
    ED_ENTER_SEND,     /* 发送 */
    ED_ENTER_NEWLINE,  /* 插入换行 */
    ED_ENTER_SWALLOW,  /* 吞掉：按住回车的重复事件，既不连发也不插入换行 */
    ED_ENTER_IME,      /* 输入法组字中：回车属于输入法（上屏），编辑器不处理 */
} ed_enter_rule;
ed_enter_rule ed_enter_action(ed_send_mode mode, int mods, bool composing, bool repeat);

/* editor_key / editor_insert_text 的返回位 */
enum {
    ED_ACT_NONE = 0,
    ED_ACT_CHANGED = 1,      /* 文本变了 */
    ED_ACT_MOVED = 2,        /* 光标或选区变了 */
    ED_ACT_SEND = 4,         /* 按回车规则应发送（由调用方取文本、发送、清空） */
    ED_ACT_EDIT_LAST = 8,    /* 输入框为空时按 ↑：编辑自己最近一条消息（调用方决定能否编辑） */
    ED_ACT_PASTE_IMAGE = 16, /* 粘贴时剪贴板里是图片：交给调用方转附件，文本不变 */
    ED_ACT_COPIED = 32,      /* 复制或剪切写入了剪贴板 */
    ED_ACT_HANDLED = 64,     /* 按键被编辑器消费（即使没有可见变化） */
};

/* 剪贴板接口：默认实现见 editor_view.h（经 CUI 平台钩子），平台层（T093）可替换。任一指针可为 NULL。 */
typedef struct ed_clipboard {
    void *user;
    void (*set_text)(void *user, const char *utf8);
    const char *(*get_text)(void *user);   /* 返回的字符串到下次调用前有效；NULL 视为空 */
    bool (*has_image)(void *user);         /* 剪贴板里是否有图片（粘贴图片转附件的钩子） */
} ed_clipboard;

/* 排版：测量回调与折行结果（视觉行）。start..end 为该行显示的字节（不含换行符），next 为下一行起点。 */
typedef float (*ed_measure_fn)(void *user, const char *s, int n);
typedef struct { int start, end, next; } ed_line;
typedef struct {
    const ed_line *lines;
    int n;
    ed_measure_fn measure;
    void *user;
} ed_layout;

typedef struct { char *text; int len, caret, anchor; } ed_snapshot;
#define ED_UNDO_MAX 64

typedef struct editor {
    char *buf;            /* 正文，NUL 结尾 */
    int len, max;         /* 当前字节数、上限（不含 NUL） */
    int caret, anchor;    /* 字节偏移；anchor == caret 表示没有选区 */
    float preferred_x;    /* 上下移动时保持的横坐标，< 0 表示未设定 */
    bool multiline;
    bool mac;             /* 键位：macOS（Cmd 为主修饰键、Option 按词、Cmd+方向到行首尾）或其他平台（Ctrl） */
    ed_send_mode send_mode;
    ed_clipboard clip;
    char preedit[256];    /* 输入法正在组字的文字，空串表示没有组字 */
    int preedit_caret;    /* 组字文字内的光标（字节） */
    /* 撤销重做 */
    ed_snapshot undo[ED_UNDO_MAX], redo[ED_UNDO_MAX];
    int nundo, nredo;
    int merge_kind;       /* 上一次编辑的种类（可合并时），0 表示断开 */
    int merge_at;         /* 上一次编辑后的光标位置 */
} editor;

/* max：正文字节上限（不含 NUL）。失败（内存不足）返回 false。 */
bool editor_init(editor *ed, int max, bool multiline);
void editor_free(editor *ed);

const char *editor_text(const editor *ed);
int editor_len(const editor *ed);
bool editor_composing(const editor *ed);
/* 选区（规范化，s0 <= s1）；没有选区时 s0 == s1 == caret */
void editor_selection(const editor *ed, int *s0, int *s1);
bool editor_has_selection(const editor *ed);

/* 整体替换正文（可撤销），光标到末尾。超出上限时在字素边界截断。 */
void editor_set_text(editor *ed, const char *utf8);
/* 载入正文（不可撤销）：清掉撤销 / 重做历史与组字，光标到末尾。换会话载入草稿、进入 / 退出编辑用，
 * 撤销不会退回上一个会话或被编辑消息的正文（022 T030 复核 M1） */
void editor_load_text(editor *ed, const char *utf8);
/* 发送后清空：正文、选区、组字与撤销历史都清掉 */
void editor_clear(editor *ed);
/* 设置光标与选区（会对齐到字素边界并钳制范围）；extend 为 true 时保留 anchor */
void editor_set_caret(editor *ed, int pos, bool extend);
void editor_select(editor *ed, int anchor, int caret);
void editor_select_all(editor *ed);

/* 键入或输入法提交的文字：替换选区、结束组字。控制字符被丢弃；单行模式下换行变空格。返回 ED_ACT_* */
int editor_insert_text(editor *ed, const char *utf8);
/* 把 [a, b) 替换成 utf8（可撤销，断开合并），光标到插入文字之后；用于 @ 补全等 */
int editor_replace(editor *ed, int a, int b, const char *utf8);
/* 输入法组字：utf8 为空或 NULL 结束组字（不改正文）。caret 为组字文字内的字节位置。 */
void editor_set_preedit(editor *ed, const char *utf8, int caret);

/* 一次按下（repeat 为按住产生的重复事件）。layout 为当前视觉行（可为 NULL：按一行处理），用于上下移动与行首尾。
 * 组字期间一律不处理（返回 ED_ACT_NONE）。返回 ED_ACT_* */
int editor_key(editor *ed, ed_key key, int mods, bool repeat, const ed_layout *layout);

bool editor_undo(editor *ed);
bool editor_redo(editor *ed);

/* 显示用文本：组字文字插在选区起点（选区在组字期间不显示）。返回长度；out 至少 len + 257 字节。
 * caret_out 为显示文本里的光标；pre0/pre1 为组字文字范围（没有组字时相等）。 */
int editor_display(const editor *ed, char *out, int cap, int *caret_out, int *pre0, int *pre1);

/* @ 提示：光标前紧挨着的 “@前缀”（@ 位于开头或空白之后，中间没有空白，最长 64 字节）。
 * 有时返回 true，at 为 @ 的位置，end 为光标位置。组字或有选区时为 false。 */
bool editor_mention_query(const editor *ed, int *at, int *end);

/* 输入框为空、未组字、未按 Shift 时按 ↑ 编辑上一条（desktop-flutter `onEditLast` 规则） */
bool ed_up_edits_last(const editor *ed, int mods);
/* 主修饰键（macOS Cmd，其他平台 Ctrl）是否按下；非 macOS 上 Ctrl+Alt 是 AltGr（输入字符），不算 */
bool ed_primary_mod(const editor *ed, int mods);

/* ---- UTF-8 与字素工具（单测直接用） ---- */
int ed_utf8_decode(const char *s, int len, int pos, unsigned *cp);   /* 返回字节数（非法时 1，cp = 0xFFFD） */
int ed_next_grapheme(const char *s, int len, int pos);
int ed_prev_grapheme(const char *s, int len, int pos);
int ed_snap_grapheme(const char *s, int len, int pos);              /* 向前对齐到所在字素簇的起点 */
int ed_word_left(const char *s, int len, int pos);
int ed_word_right(const char *s, int len, int pos);
/* pos 处的词（双击选词）：[a, b)；pos 不在词上时为该字素簇本身 */
void ed_word_bounds(const char *s, int len, int pos, int *a, int *b);

/* 折行：贪心，英文按词、中日韩与 emoji 按簇断行，超长单词按字素切开，硬换行另起一行；行尾空白可以超出宽度。
 * 至少返回一行；超过 max 行时截断（最后一行到文本末尾）。 */
int ed_wrap(const char *s, int len, float width, ed_measure_fn measure, void *user, ed_line *lines, int max);
/* 视觉行内命中：x 处最近的字素边界（字节偏移，范围 line.start..line.end） */
int ed_hit_line(const char *s, const ed_line *line, float x, ed_measure_fn measure, void *user);
/* pos 所在的视觉行（行尾软折行的位置归下一行） */
int ed_line_of(const ed_line *lines, int n, int pos);

/* 复制可见文本：[a, b) 中去掉 \x01 / \x02（消息正文里的可点击片段标记）。返回写入长度。 */
int ed_copy_plain(const char *s, int a, int b, char *out, int cap);
