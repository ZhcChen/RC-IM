/* 文本编辑器模型单测（022 T091）：UTF-8 / 字素移动与删除、选区、撤销重做合并、输入法组字期间的按键、
 * 回车与 ↑ 规则、剪贴板与粘贴图片钩子、折行与命中、@ 提示、复制去标记。不依赖 CUI。 */
#include "ui_check.h"
#include "ui/editor.h"

#include <stdlib.h>

#define FAMILY "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7"   /* 👨‍👩‍👧 18 字节 */
#define FLAG_CN "\xF0\x9F\x87\xA8\xF0\x9F\x87\xB3"                                         /* 🇨🇳 8 字节 */
#define THUMB_TONE "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD"                                      /* 👍🏽 8 字节 */
#define E_ACUTE "e\xCC\x81"                                                                /* e + U+0301，3 字节 */
#define ZHONG "\xE4\xB8\xAD"                                                               /* 中 */
#define GRIN "\xF0\x9F\x98\x80"                                                            /* 😀 */

/* 整段是否为合法 UTF-8（删除、截断后不能留下半个字符） */
static bool valid_utf8(const char *s) {
    int len = (int)strlen(s);
    for (int i = 0; i < len;) {
        unsigned cp;
        int n = ed_utf8_decode(s, len, i, &cp);
        if (cp == 0xFFFD && n == 1) return false;
        i += n;
    }
    return true;
}

static editor mk(bool mac, bool multiline) {
    editor ed;
    editor_init(&ed, 4096, multiline);
    ed.mac = mac;
    return ed;
}

static int key(editor *ed, ed_key k, int mods) { return editor_key(ed, k, mods, false, NULL); }

void test_editor_grapheme(void) {
    const char *s = "a" E_ACUTE FAMILY FLAG_CN THUMB_TONE ZHONG "\r\n" "\xFF" "z";
    int len = (int)strlen(s);
    int want[] = { 0, 1, 4, 22, 30, 38, 41, 43, 44, 45 };
    int n = (int)(sizeof want / sizeof want[0]);
    int p = 0;
    for (int i = 1; i < n; i++) {
        p = ed_next_grapheme(s, len, p);
        CHECK(p == want[i]);
    }
    CHECK(ed_next_grapheme(s, len, len) == len);
    for (int i = n - 1; i > 0; i--) CHECK(ed_prev_grapheme(s, len, want[i]) == want[i - 1]);
    CHECK(ed_prev_grapheme(s, len, 0) == 0);
    /* 对齐：落在簇中间时退到簇起点 */
    CHECK(ed_snap_grapheme(s, len, 2) == 1);       /* é 中间 */
    CHECK(ed_snap_grapheme(s, len, 10) == 4);      /* 家庭 emoji 中间 */
    CHECK(ed_snap_grapheme(s, len, 26) == 22);     /* 旗帜第二个区域指示符 */
    CHECK(ed_snap_grapheme(s, len, 42) == 41);     /* \r\n 中间 */
    CHECK(ed_snap_grapheme(s, len, 30) == 30);
    /* 三面旗帜：区域指示符两两配对 */
    const char *f3 = FLAG_CN FLAG_CN FLAG_CN;
    CHECK(ed_next_grapheme(f3, 24, 0) == 8);
    CHECK(ed_prev_grapheme(f3, 24, 24) == 16);
    /* 截断的多字节序列按单字节前进 */
    const char *bad = "\xE4\xB8";
    CHECK(ed_next_grapheme(bad, 2, 0) == 1);
    unsigned cp;
    CHECK(ed_utf8_decode(bad, 2, 0, &cp) == 1 && cp == 0xFFFD);
}

void test_editor_delete(void) {
    editor ed = mk(true, true);
    editor_insert_text(&ed, "ab" GRIN ZHONG FAMILY E_ACUTE);
    CHECK(ed.caret == ed.len);
    CHECK(key(&ed, ED_KEY_BACKSPACE, 0) & ED_ACT_CHANGED);
    CHECK_STR(editor_text(&ed), "ab" GRIN ZHONG FAMILY);   /* é 整个删掉（含组合符） */
    key(&ed, ED_KEY_BACKSPACE, 0);
    CHECK_STR(editor_text(&ed), "ab" GRIN ZHONG);          /* 家庭 emoji 一次删掉 */
    key(&ed, ED_KEY_BACKSPACE, 0);
    CHECK_STR(editor_text(&ed), "ab" GRIN);
    CHECK(valid_utf8(editor_text(&ed)));
    editor_set_caret(&ed, 0, false);
    key(&ed, ED_KEY_DELETE, 0);
    CHECK_STR(editor_text(&ed), "b" GRIN);
    key(&ed, ED_KEY_RIGHT, 0);
    key(&ed, ED_KEY_DELETE, 0);
    CHECK_STR(editor_text(&ed), "b");
    key(&ed, ED_KEY_DELETE, 0);   /* 末尾向前删：不变 */
    CHECK_STR(editor_text(&ed), "b");
    /* 光标放在多字节字符中间会被对齐，不会切出半个字符 */
    editor_set_text(&ed, ZHONG ZHONG);
    editor_set_caret(&ed, 4, false);
    CHECK(ed.caret == 3);
    key(&ed, ED_KEY_BACKSPACE, 0);
    CHECK_STR(editor_text(&ed), ZHONG);
    /* 按词删除：mac 用 Option，其他平台用 Ctrl */
    editor_set_text(&ed, "hello brave world");
    key(&ed, ED_KEY_BACKSPACE, ED_MOD_ALT);
    CHECK_STR(editor_text(&ed), "hello brave ");
    editor_free(&ed);
    ed = mk(false, true);
    editor_set_text(&ed, "hello brave world");
    key(&ed, ED_KEY_BACKSPACE, ED_MOD_CTRL);
    CHECK_STR(editor_text(&ed), "hello brave ");
    key(&ed, ED_KEY_BACKSPACE, ED_MOD_ALT);   /* Windows 上 Alt 不是按词：删一个字符 */
    CHECK_STR(editor_text(&ed), "hello brave");
    editor_free(&ed);
}

void test_editor_move_select(void) {
    editor ed = mk(true, true);
    editor_insert_text(&ed, "one two" GRIN);
    key(&ed, ED_KEY_LEFT, 0);
    CHECK(ed.caret == 7);
    key(&ed, ED_KEY_LEFT, ED_MOD_SHIFT);
    key(&ed, ED_KEY_LEFT, ED_MOD_SHIFT);
    int s0, s1;
    editor_selection(&ed, &s0, &s1);
    CHECK(s0 == 5 && s1 == 7 && editor_has_selection(&ed));
    key(&ed, ED_KEY_RIGHT, 0);   /* 有选区时不带 Shift：收到选区右端 */
    CHECK(ed.caret == 7 && !editor_has_selection(&ed));
    key(&ed, ED_KEY_LEFT, ED_MOD_SHIFT);
    key(&ed, ED_KEY_LEFT, 0);
    CHECK(ed.caret == 6 && !editor_has_selection(&ed));
    key(&ed, ED_KEY_LEFT, ED_MOD_ALT);   /* mac：Option+← 按词 */
    CHECK(ed.caret == 4);
    key(&ed, ED_KEY_LEFT, ED_MOD_ALT);
    CHECK(ed.caret == 0);
    key(&ed, ED_KEY_RIGHT, ED_MOD_ALT);
    CHECK(ed.caret == 3);
    key(&ed, ED_KEY_RIGHT, ED_MOD_SUPER);   /* mac：Cmd+→ 到行尾 */
    CHECK(ed.caret == ed.len);
    key(&ed, ED_KEY_HOME, ED_MOD_SHIFT);
    editor_selection(&ed, &s0, &s1);
    CHECK(s0 == 0 && s1 == ed.len);
    key(&ed, ED_KEY_END, 0);
    CHECK(ed.caret == ed.len && !editor_has_selection(&ed));
    /* 全选：mac 是 Cmd+A，Ctrl+A 不处理 */
    CHECK(key(&ed, ED_KEY_A, ED_MOD_CTRL) == ED_ACT_NONE);
    CHECK(key(&ed, ED_KEY_A, ED_MOD_SUPER) & ED_ACT_MOVED);
    editor_selection(&ed, &s0, &s1);
    CHECK(s0 == 0 && s1 == ed.len);
    editor_free(&ed);
    ed = mk(false, true);
    editor_insert_text(&ed, "one two");
    CHECK(key(&ed, ED_KEY_A, ED_MOD_SUPER) == ED_ACT_NONE);
    CHECK(key(&ed, ED_KEY_A, ED_MOD_CTRL) & ED_ACT_MOVED);
    key(&ed, ED_KEY_END, 0);
    key(&ed, ED_KEY_LEFT, ED_MOD_CTRL);   /* 其他平台：Ctrl+← 按词 */
    CHECK(ed.caret == 4);
    /* 词边界：中文按连续的字算一个词，标点断开 */
    int a, b;
    const char *w = "hi " ZHONG ZHONG "\xEF\xBC\x8C" "ok";
    ed_word_bounds(w, (int)strlen(w), 4, &a, &b);
    CHECK(a == 3 && b == 9);
    ed_word_bounds(w, (int)strlen(w), 2, &a, &b);   /* 空格上：只选这个字符 */
    CHECK(a == 2 && b == 3);
    editor_free(&ed);
}

void test_editor_undo(void) {
    editor ed = mk(true, true);
    const char *typed[] = { "h", "e", "l", "l", "o" };
    for (int i = 0; i < 5; i++) editor_insert_text(&ed, typed[i]);
    editor_insert_text(&ed, " ");   /* 非空白后的空白：断开（按词撤销） */
    editor_insert_text(&ed, "w");
    editor_insert_text(&ed, "o");
    CHECK_STR(editor_text(&ed), "hello wo");
    CHECK(editor_undo(&ed));
    CHECK_STR(editor_text(&ed), "hello");
    CHECK(editor_undo(&ed));
    CHECK_STR(editor_text(&ed), "");
    CHECK(!editor_undo(&ed));
    CHECK(editor_redo(&ed));
    CHECK_STR(editor_text(&ed), "hello");
    CHECK(ed.caret == 5);
    CHECK(editor_redo(&ed));
    CHECK_STR(editor_text(&ed), "hello wo");
    CHECK(!editor_redo(&ed));
    /* 连续退格合并成一步 */
    key(&ed, ED_KEY_BACKSPACE, 0);
    key(&ed, ED_KEY_BACKSPACE, 0);
    key(&ed, ED_KEY_BACKSPACE, 0);
    CHECK_STR(editor_text(&ed), "hello");
    CHECK(key(&ed, ED_KEY_Z, ED_MOD_SUPER) & ED_ACT_CHANGED);
    CHECK_STR(editor_text(&ed), "hello wo");
    /* 移动光标断开合并：两段输入分两步撤销 */
    editor_insert_text(&ed, "r");
    key(&ed, ED_KEY_LEFT, 0);
    key(&ed, ED_KEY_RIGHT, 0);
    editor_insert_text(&ed, "l");
    CHECK_STR(editor_text(&ed), "hello worl");
    editor_undo(&ed);
    CHECK_STR(editor_text(&ed), "hello wor");
    /* 新编辑清空重做栈 */
    editor_insert_text(&ed, "X");
    CHECK(!editor_redo(&ed));
    /* 重做：Cmd+Shift+Z 与 Cmd+Y */
    editor_undo(&ed);
    CHECK(key(&ed, ED_KEY_Z, ED_MOD_SUPER | ED_MOD_SHIFT) & ED_ACT_CHANGED);
    CHECK_STR(editor_text(&ed), "hello worX");
    editor_undo(&ed);
    CHECK(key(&ed, ED_KEY_Y, ED_MOD_SUPER) & ED_ACT_CHANGED);
    CHECK_STR(editor_text(&ed), "hello worX");
    /* 换行单独成一步；粘贴单独成一步 */
    editor_clear(&ed);
    editor_insert_text(&ed, "ab");
    key(&ed, ED_KEY_ENTER, ED_MOD_SHIFT);
    editor_insert_text(&ed, "c");
    CHECK_STR(editor_text(&ed), "ab\nc");
    editor_undo(&ed);
    CHECK_STR(editor_text(&ed), "ab\n");
    editor_undo(&ed);
    CHECK_STR(editor_text(&ed), "ab");
    /* 撤销栈有上限：超出后丢最旧的，不崩 */
    editor_clear(&ed);
    for (int i = 0; i < ED_UNDO_MAX + 10; i++) { key(&ed, ED_KEY_LEFT, 0); editor_insert_text(&ed, "x"); }
    CHECK(ed.nundo == ED_UNDO_MAX);
    int n = 0;
    while (editor_undo(&ed)) n++;
    CHECK(n == ED_UNDO_MAX);
    CHECK(ed.len == 10);
    /* 发送后清空：撤销历史也清掉 */
    editor_clear(&ed);
    CHECK(!editor_undo(&ed) && ed.len == 0);
    editor_free(&ed);
}

void test_editor_ime(void) {
    editor ed = mk(true, true);
    editor_insert_text(&ed, "ab");
    editor_set_preedit(&ed, "ni'hao", 6);
    CHECK(editor_composing(&ed));
    /* 组字期间：回车不发送、不换行；退格不删正文；方向键与粘贴也不处理 */
    CHECK(key(&ed, ED_KEY_ENTER, 0) == ED_ACT_NONE);
    CHECK(key(&ed, ED_KEY_ENTER, ED_MOD_SHIFT) == ED_ACT_NONE);
    CHECK(key(&ed, ED_KEY_BACKSPACE, 0) == ED_ACT_NONE);
    CHECK(key(&ed, ED_KEY_DELETE, 0) == ED_ACT_NONE);
    CHECK(key(&ed, ED_KEY_LEFT, 0) == ED_ACT_NONE);
    CHECK(key(&ed, ED_KEY_UP, 0) == ED_ACT_NONE);
    CHECK(key(&ed, ED_KEY_V, ED_MOD_SUPER) == ED_ACT_NONE);
    CHECK_STR(editor_text(&ed), "ab");
    CHECK(ed.caret == 2);
    CHECK(ed_enter_action(ED_SEND_ENTER, 0, true, false) == ED_ENTER_IME);
    CHECK(ed_enter_action(ED_SEND_CTRL_ENTER, ED_MOD_CTRL, true, false) == ED_ENTER_IME);
    /* 显示：组字文字插在光标处 */
    char d[512];
    int c, p0, p1;
    int n = editor_display(&ed, d, sizeof d, &c, &p0, &p1);
    CHECK_STR(d, "abni'hao");
    CHECK(n == 8 && p0 == 2 && p1 == 8 && c == 8);
    editor_set_preedit(&ed, "ni'hao", 2);
    editor_display(&ed, d, sizeof d, &c, &p0, &p1);
    CHECK(c == 4);
    /* 有选区时组字：显示里选中的文字被组字文字取代，提交时替换选区 */
    editor_set_preedit(&ed, NULL, 0);
    editor_select(&ed, 0, 1);
    editor_set_preedit(&ed, "x", 1);
    editor_display(&ed, d, sizeof d, &c, &p0, &p1);
    CHECK_STR(d, "xb");
    editor_insert_text(&ed, ZHONG);
    CHECK(!editor_composing(&ed));
    CHECK_STR(editor_text(&ed), ZHONG "b");
    /* 提交后回车照常发送 */
    CHECK(key(&ed, ED_KEY_ENTER, 0) & ED_ACT_SEND);
    /* 组字文字过长：在码点边界截断 */
    char longp[400];
    for (int i = 0; i < 133; i++) memcpy(longp + i * 3, ZHONG, 3);
    longp[399] = 0;
    editor_set_preedit(&ed, longp, 1000);
    CHECK(valid_utf8(ed.preedit));
    CHECK((int)strlen(ed.preedit) <= 255 && ed.preedit_caret == (int)strlen(ed.preedit));
    /* @ 提示在组字时不出现 */
    int at, end;
    CHECK(!editor_mention_query(&ed, &at, &end));
    editor_free(&ed);
}

void test_editor_enter_rules(void) {
    /* 默认 Enter 发送 */
    CHECK(ed_enter_action(ED_SEND_ENTER, 0, false, false) == ED_ENTER_SEND);
    CHECK(ed_enter_action(ED_SEND_ENTER, ED_MOD_SHIFT, false, false) == ED_ENTER_NEWLINE);
    CHECK(ed_enter_action(ED_SEND_ENTER, ED_MOD_CTRL, false, false) == ED_ENTER_SEND);
    CHECK(ed_enter_action(ED_SEND_ENTER, ED_MOD_SUPER, false, false) == ED_ENTER_SEND);
    CHECK(ed_enter_action(ED_SEND_ENTER, 0, false, true) == ED_ENTER_SWALLOW);
    CHECK(ed_enter_action(ED_SEND_ENTER, ED_MOD_SHIFT, false, true) == ED_ENTER_NEWLINE);
    /* Ctrl(Cmd)+Enter 发送模式 */
    CHECK(ed_enter_action(ED_SEND_CTRL_ENTER, 0, false, false) == ED_ENTER_NEWLINE);
    CHECK(ed_enter_action(ED_SEND_CTRL_ENTER, ED_MOD_SHIFT, false, false) == ED_ENTER_NEWLINE);
    CHECK(ed_enter_action(ED_SEND_CTRL_ENTER, ED_MOD_CTRL, false, false) == ED_ENTER_SEND);
    CHECK(ed_enter_action(ED_SEND_CTRL_ENTER, ED_MOD_SUPER, false, false) == ED_ENTER_SEND);
    CHECK(ed_enter_action(ED_SEND_CTRL_ENTER, ED_MOD_CTRL, false, true) == ED_ENTER_SWALLOW);
    /* 经 editor_key：发送不改文本；Shift+Enter 插入换行；重复回车吞掉 */
    editor ed = mk(true, true);
    editor_insert_text(&ed, "hi");
    int a = key(&ed, ED_KEY_ENTER, 0);
    CHECK((a & ED_ACT_SEND) && !(a & ED_ACT_CHANGED));
    CHECK_STR(editor_text(&ed), "hi");
    a = key(&ed, ED_KEY_ENTER, ED_MOD_SHIFT);
    CHECK(!(a & ED_ACT_SEND) && (a & ED_ACT_CHANGED));
    CHECK_STR(editor_text(&ed), "hi\n");
    a = editor_key(&ed, ED_KEY_ENTER, 0, true, NULL);
    CHECK(a == ED_ACT_HANDLED);
    CHECK_STR(editor_text(&ed), "hi\n");
    ed.send_mode = ED_SEND_CTRL_ENTER;
    a = key(&ed, ED_KEY_ENTER, 0);
    CHECK(!(a & ED_ACT_SEND));
    CHECK_STR(editor_text(&ed), "hi\n\n");
    CHECK(key(&ed, ED_KEY_ENTER, ED_MOD_SUPER) & ED_ACT_SEND);
    /* 空输入框按回车：报告发送（由调用方判断空），不插入换行 */
    editor_clear(&ed);
    ed.send_mode = ED_SEND_ENTER;
    CHECK(key(&ed, ED_KEY_ENTER, 0) & ED_ACT_SEND);
    CHECK(ed.len == 0);
    editor_free(&ed);
    /* 单行编辑器：Shift+Enter 不插入换行 */
    ed = mk(true, false);
    editor_insert_text(&ed, "a");
    key(&ed, ED_KEY_ENTER, ED_MOD_SHIFT);
    CHECK_STR(editor_text(&ed), "a");
    editor_insert_text(&ed, "b\nc");   /* 单行：换行变空格 */
    CHECK_STR(editor_text(&ed), "ab c");
    editor_free(&ed);
}

void test_editor_up_edit_last(void) {
    editor ed = mk(true, true);
    CHECK(key(&ed, ED_KEY_UP, 0) & ED_ACT_EDIT_LAST);
    CHECK(!(key(&ed, ED_KEY_UP, ED_MOD_SHIFT) & ED_ACT_EDIT_LAST));
    CHECK(!(key(&ed, ED_KEY_DOWN, 0) & ED_ACT_EDIT_LAST));
    editor_set_preedit(&ed, "a", 1);
    CHECK(key(&ed, ED_KEY_UP, 0) == ED_ACT_NONE);
    editor_set_preedit(&ed, "", 0);
    editor_insert_text(&ed, "x");
    int a = key(&ed, ED_KEY_UP, 0);
    CHECK(!(a & ED_ACT_EDIT_LAST) && ed.caret == 0);   /* 有文字：↑ 只是移动光标 */
    editor_free(&ed);
}

typedef struct { char text[256]; bool image; int sets; } fake_clip;
static void fc_set(void *u, const char *t) { fake_clip *c = u; snprintf(c->text, sizeof c->text, "%s", t); c->sets++; }
static const char *fc_get(void *u) { return ((fake_clip *)u)->text; }
static bool fc_img(void *u) { return ((fake_clip *)u)->image; }

void test_editor_clipboard(void) {
    fake_clip fc = { "", false, 0 };
    editor ed = mk(false, true);
    ed.clip = (ed_clipboard){ &fc, fc_set, fc_get, fc_img };
    editor_insert_text(&ed, "copy " GRIN " me");
    editor_select(&ed, 5, 9);
    CHECK(key(&ed, ED_KEY_C, ED_MOD_SUPER) == ED_ACT_NONE);   /* 其他平台：Super+C 不是复制 */
    CHECK(key(&ed, ED_KEY_C, ED_MOD_CTRL) & ED_ACT_COPIED);
    CHECK_STR(fc.text, GRIN);
    CHECK_STR(editor_text(&ed), "copy " GRIN " me");
    int a = key(&ed, ED_KEY_X, ED_MOD_CTRL);
    CHECK((a & ED_ACT_COPIED) && (a & ED_ACT_CHANGED));
    CHECK_STR(editor_text(&ed), "copy  me");
    /* 没有选区时复制不写剪贴板 */
    int sets = fc.sets;
    key(&ed, ED_KEY_C, ED_MOD_CTRL);
    CHECK(fc.sets == sets);
    /* 粘贴：\r\n 变 \n、控制字符丢掉、制表符变空格；整次粘贴一步撤销 */
    snprintf(fc.text, sizeof fc.text, "x\r\ny\x01\tz");
    CHECK(key(&ed, ED_KEY_V, ED_MOD_CTRL) & ED_ACT_CHANGED);
    CHECK_STR(editor_text(&ed), "copy x\ny z me");
    editor_undo(&ed);
    CHECK_STR(editor_text(&ed), "copy  me");
    /* 剪贴板里是图片：交给调用方转附件，文本不变 */
    fc.image = true;
    a = key(&ed, ED_KEY_V, ED_MOD_CTRL);
    CHECK(a & ED_ACT_PASTE_IMAGE);
    CHECK(!(a & ED_ACT_CHANGED));
    CHECK_STR(editor_text(&ed), "copy  me");
    fc.image = false;
    /* 没有剪贴板实现也不崩 */
    ed.clip = (ed_clipboard){ 0 };
    CHECK(key(&ed, ED_KEY_V, ED_MOD_CTRL) == ED_ACT_HANDLED);
    editor_free(&ed);
    /* 上限：粘贴超出时在字素边界截断，留下的总是完整字符 */
    editor small;
    editor_init(&small, 10, true);
    small.mac = true;
    small.clip = (ed_clipboard){ &fc, fc_set, fc_get, fc_img };
    snprintf(fc.text, sizeof fc.text, "ab" FAMILY);
    key(&small, ED_KEY_V, ED_MOD_SUPER);
    CHECK_STR(editor_text(&small), "ab");   /* 家庭 emoji 放不下：整个不插入 */
    snprintf(fc.text, sizeof fc.text, ZHONG ZHONG ZHONG);
    key(&small, ED_KEY_V, ED_MOD_SUPER);
    CHECK_STR(editor_text(&small), "ab" ZHONG ZHONG);
    CHECK(valid_utf8(editor_text(&small)) && small.len <= 10);
    editor_free(&small);
}

/* 假测量：ASCII 每个 10，其余（中文、emoji）每个码点 20 */
static float fake_measure(void *u, const char *s, int n) {
    (void)u;
    float w = 0;
    for (int i = 0; i < n;) {
        unsigned cp;
        i += ed_utf8_decode(s, n, i, &cp);
        if (cp == 0x200D || (cp >= 0x1F3FB && cp <= 0x1F3FF) || cp == 0x301) continue;
        w += cp < 0x80 ? 10 : 20;
    }
    return w;
}

void test_editor_wrap(void) {
    ed_line L[16];
    const char *s = "hello world foo";
    int n = ed_wrap(s, (int)strlen(s), 60, fake_measure, NULL, L, 16);
    CHECK(n == 3);
    CHECK(L[0].start == 0 && L[0].end == 6 && L[0].next == 6);     /* "hello " 行尾空白可以超出 */
    CHECK(L[1].start == 6 && L[1].end == 12);
    CHECK(L[2].start == 12 && L[2].end == 15 && L[2].next == 15);
    /* 硬换行与末尾换行 */
    s = "ab\ncd\n";
    n = ed_wrap(s, 6, 100, fake_measure, NULL, L, 16);
    CHECK(n == 3);
    CHECK(L[0].end == 2 && L[0].next == 3 && L[1].start == 3 && L[1].end == 5 && L[2].start == 6 && L[2].end == 6);
    /* 空文本一行 */
    n = ed_wrap("", 0, 100, fake_measure, NULL, L, 16);
    CHECK(n == 1 && L[0].start == 0 && L[0].end == 0);
    /* 超长单词按字素切开 */
    s = "abcdefghij";
    n = ed_wrap(s, 10, 35, fake_measure, NULL, L, 16);
    CHECK(n == 4 && L[0].end == 3 && L[1].start == 3 && L[3].end == 10);
    /* 中文按字断行，emoji 簇不被拆开（家庭 emoji 宽 60 > 45：独占一行，不切开） */
    s = ZHONG ZHONG FAMILY ZHONG;
    n = ed_wrap(s, (int)strlen(s), 45, fake_measure, NULL, L, 16);
    CHECK(n == 3 && L[0].end == 6 && L[1].start == 6 && L[1].end == 24);
    CHECK(L[2].start == 24 && L[2].end == (int)strlen(s));
    /* 中文字后可断行：“中中abc” 宽 55 时在中文后折（不是按字素硬切成“中中a”） */
    s = ZHONG ZHONG "abc";
    n = ed_wrap(s, (int)strlen(s), 55, fake_measure, NULL, L, 16);
    CHECK(n == 2 && L[0].end == 6 && L[1].start == 6 && L[1].end == 9);
    /* 行数上限：最后一行装下剩余 */
    s = "a\nb\nc\nd";
    n = ed_wrap(s, 7, 100, fake_measure, NULL, L, 2);
    CHECK(n == 2 && L[1].start == 2 && L[1].end == 7);
    /* 行定位：软折行位置归下一行；硬换行行尾归本行 */
    s = "hello world foo";
    n = ed_wrap(s, (int)strlen(s), 60, fake_measure, NULL, L, 16);
    CHECK(ed_line_of(L, n, 0) == 0 && ed_line_of(L, n, 5) == 0 && ed_line_of(L, n, 6) == 1 && ed_line_of(L, n, 15) == 2);
    ed_line H[4];
    int hn = ed_wrap("ab\ncd", 5, 100, fake_measure, NULL, H, 4);
    CHECK(ed_line_of(H, hn, 2) == 0 && ed_line_of(H, hn, 3) == 1);
    /* 命中：最近的字素边界 */
    CHECK(ed_hit_line(s, &L[1], 14, fake_measure, NULL) == 7);
    CHECK(ed_hit_line(s, &L[1], 16, fake_measure, NULL) == 8);
    CHECK(ed_hit_line(s, &L[1], -5, fake_measure, NULL) == 6);
    CHECK(ed_hit_line(s, &L[1], 999, fake_measure, NULL) == 12);
    const char *f = "a" FAMILY "b";
    ed_line fl = { 0, (int)strlen(f), (int)strlen(f) };
    CHECK(ed_hit_line(f, &fl, 25, fake_measure, NULL) == 1);   /* emoji 簇内部不会成为光标位置 */
    CHECK(ed_hit_line(f, &fl, 70, fake_measure, NULL) == 19);
}

void test_editor_vertical(void) {
    editor ed = mk(false, true);
    editor_insert_text(&ed, "hello world foo");
    ed_line L[8];
    int n = ed_wrap(ed.buf, ed.len, 60, fake_measure, NULL, L, 8);
    ed_layout lay = { L, n, fake_measure, NULL };
    editor_set_caret(&ed, 2, false);   /* 第 0 行 x = 20 */
    editor_key(&ed, ED_KEY_DOWN, 0, false, &lay);
    CHECK(ed.caret == 8);
    editor_key(&ed, ED_KEY_DOWN, 0, false, &lay);
    CHECK(ed.caret == 14);
    editor_key(&ed, ED_KEY_DOWN, 0, false, &lay);   /* 最后一行再 ↓：到末尾 */
    CHECK(ed.caret == 15);
    editor_set_caret(&ed, 14, false);
    editor_key(&ed, ED_KEY_UP, ED_MOD_SHIFT, false, &lay);
    CHECK(ed.caret == 8 && ed.anchor == 14);
    editor_key(&ed, ED_KEY_UP, 0, false, &lay);
    CHECK(ed.caret == 2);
    editor_key(&ed, ED_KEY_UP, 0, false, &lay);   /* 第一行再 ↑：到开头 */
    CHECK(ed.caret == 0);
    /* 横坐标保持：经过短行后回到长行时回到原来的列 */
    editor_set_text(&ed, "abcdef\nab\nabcdef");
    n = ed_wrap(ed.buf, ed.len, 1000, fake_measure, NULL, L, 8);
    lay.n = n;
    editor_set_caret(&ed, 5, false);
    editor_key(&ed, ED_KEY_DOWN, 0, false, &lay);
    CHECK(ed.caret == 9);
    editor_key(&ed, ED_KEY_DOWN, 0, false, &lay);
    CHECK(ed.caret == 15);
    /* Home / End 按视觉行；主修饰键到全文首尾 */
    editor_key(&ed, ED_KEY_HOME, 0, false, &lay);
    CHECK(ed.caret == 10);
    editor_key(&ed, ED_KEY_HOME, ED_MOD_CTRL, false, &lay);
    CHECK(ed.caret == 0);
    editor_key(&ed, ED_KEY_END, 0, false, &lay);
    CHECK(ed.caret == 6);
    editor_free(&ed);
}

void test_editor_mention(void) {
    editor ed = mk(true, true);
    int at = -1, end = -1;
    editor_insert_text(&ed, "hi @al");
    CHECK(editor_mention_query(&ed, &at, &end) && at == 3 && end == 6);
    editor_clear(&ed);
    editor_insert_text(&ed, "@");
    CHECK(editor_mention_query(&ed, &at, &end) && at == 0 && end == 1);
    editor_clear(&ed);
    editor_insert_text(&ed, "mail@x");   /* @ 前不是空白：不是提及 */
    CHECK(!editor_mention_query(&ed, &at, &end));
    editor_clear(&ed);
    editor_insert_text(&ed, "@al ok");   /* 光标前有空白：结束 */
    CHECK(!editor_mention_query(&ed, &at, &end));
    editor_clear(&ed);
    editor_insert_text(&ed, ZHONG " @" ZHONG);
    CHECK(editor_mention_query(&ed, &at, &end) && at == 4);
    /* 接受建议：替换成记号 + 空格，可撤销 */
    editor_replace(&ed, at, end, "@all ");
    CHECK_STR(editor_text(&ed), ZHONG " @all ");
    CHECK(!editor_mention_query(&ed, &at, &end));
    editor_undo(&ed);
    CHECK_STR(editor_text(&ed), ZHONG " @" ZHONG);
    editor_free(&ed);
}

void test_editor_misc(void) {
    char out[64];
    CHECK(ed_copy_plain("see \x01link\x02 ok", 0, 13, out, sizeof out) == 11);
    CHECK_STR(out, "see link ok");
    ed_copy_plain("ab" ZHONG "cd", 1, 6, out, sizeof out);
    CHECK_STR(out, "b" ZHONG "c");
    ed_copy_plain(ZHONG ZHONG, 0, 6, out, 5);   /* 放不下：在字符边界停 */
    CHECK_STR(out, ZHONG);
    editor ed = mk(true, true);
    /* 键入：控制字符丢掉，\r 变换行 */
    editor_insert_text(&ed, "a\x07" "b\rc");
    CHECK_STR(editor_text(&ed), "ab\nc");
    CHECK(editor_insert_text(&ed, "\x01") == ED_ACT_NONE);
    /* 整体替换可撤销，光标到末尾 */
    editor_set_text(&ed, "new");
    CHECK(ed.caret == 3);
    editor_undo(&ed);
    CHECK_STR(editor_text(&ed), "ab\nc");
    /* 载入不进撤销历史（022 T030 复核 M1）：清掉撤销 / 重做与组字，Ctrl+Z 不退回载入前的正文 */
    editor_insert_text(&ed, "x");
    editor_undo(&ed);                      /* 留一条重做 */
    editor_set_preedit(&ed, "ni", 2);
    editor_load_text(&ed, "draft");
    CHECK_STR(editor_text(&ed), "draft");
    CHECK(ed.caret == 5 && ed.anchor == 5);
    CHECK(!editor_composing(&ed));
    CHECK(ed.nundo == 0 && ed.nredo == 0);
    CHECK(!editor_undo(&ed) && !editor_redo(&ed));
    CHECK_STR(editor_text(&ed), "draft");
    editor_insert_text(&ed, "!");
    editor_undo(&ed);
    CHECK_STR(editor_text(&ed), "draft");   /* 载入后的输入照常可撤销，撤到载入的正文为止 */
    CHECK(!editor_undo(&ed));
    editor_load_text(&ed, NULL);
    CHECK_STR(editor_text(&ed), "");
    CHECK(ed.nundo == 0);
    editor_set_text(&ed, "ab\nc");
    /* set_caret 钳制范围 */
    editor_set_caret(&ed, 99, false);
    CHECK(ed.caret == ed.len);
    editor_set_caret(&ed, -3, false);
    CHECK(ed.caret == 0);
    /* 未知键不处理 */
    CHECK(key(&ed, ED_KEY_NONE, 0) == ED_ACT_NONE);
    CHECK(key(&ed, ED_KEY_Z, 0) == ED_ACT_NONE);
    editor_free(&ed);
}

/* 复核修复（T091 复核）：键入的换行单独一步撤销、AltGr 不当快捷键、插入后光标对齐到字素簇尾 */
void test_editor_review(void) {
    /* 键入（文本事件）的 \n 与 Shift+Enter 一样单独成一步，后面的字不与它合并 */
    editor ed = mk(true, true);
    editor_insert_text(&ed, "ab");
    editor_insert_text(&ed, "\n");
    editor_insert_text(&ed, "c");
    CHECK_STR(editor_text(&ed), "ab\nc");
    editor_undo(&ed);
    CHECK_STR(editor_text(&ed), "ab\n");
    editor_undo(&ed);
    CHECK_STR(editor_text(&ed), "ab");
    editor_free(&ed);

    /* Windows AltGr（= Ctrl+Alt）：不是全选 / 复制 / 剪切 / 粘贴 / 撤销 / 重做 */
    fake_clip fc = { "PASTE", false, 0 };
    ed = mk(false, true);
    ed.clip = (ed_clipboard){ &fc, fc_set, fc_get, fc_img };
    editor_insert_text(&ed, "abc");
    editor_select(&ed, 0, 2);
    int altgr = ED_MOD_CTRL | ED_MOD_ALT;
    CHECK(key(&ed, ED_KEY_A, altgr) == ED_ACT_NONE);
    CHECK(ed.anchor == 0 && ed.caret == 2);
    CHECK(key(&ed, ED_KEY_C, altgr) == ED_ACT_NONE);
    CHECK(key(&ed, ED_KEY_X, altgr) == ED_ACT_NONE);
    CHECK(fc.sets == 0);
    CHECK(key(&ed, ED_KEY_V, altgr) == ED_ACT_NONE);
    CHECK(key(&ed, ED_KEY_Z, altgr) == ED_ACT_NONE);
    CHECK(key(&ed, ED_KEY_Y, altgr) == ED_ACT_NONE);
    CHECK_STR(editor_text(&ed), "abc");
    editor_set_caret(&ed, 3, false);
    editor_insert_text(&ed, "\xC4\x85");   /* AltGr+A 送来的 ą */
    CHECK_STR(editor_text(&ed), "abc\xC4\x85");
    CHECK(key(&ed, ED_KEY_A, ED_MOD_CTRL) & ED_ACT_MOVED);   /* 单独 Ctrl 仍是快捷键 */
    CHECK(ed.anchor == 0 && ed.caret == ed.len);
    editor_free(&ed);
    /* macOS：主修饰键是 Cmd，Cmd+Option+A 仍是全选 */
    ed = mk(true, true);
    editor_insert_text(&ed, "abc");
    CHECK(key(&ed, ED_KEY_A, ED_MOD_SUPER | ED_MOD_ALT) & ED_ACT_MOVED);
    CHECK(ed.anchor == 0 && ed.caret == 3);
    editor_free(&ed);

    /* 插入的字与后面的字符合成同一字素簇：光标到簇尾，不停在簇中间 */
    ed = mk(true, true);
    editor_set_text(&ed, "\xCC\x81" "y");    /* 开头孤立的组合符 U+0301 */
    editor_set_caret(&ed, 0, false);
    editor_insert_text(&ed, "e");            /* e + U+0301 = é */
    CHECK_STR(editor_text(&ed), E_ACUTE "y");
    CHECK(ed.caret == 3 && ed.anchor == 3);
    editor_set_text(&ed, FLAG_CN);
    editor_set_caret(&ed, 0, false);
    editor_insert_text(&ed, "\xF0\x9F\x87\xBA");   /* 区域指示符 U：与 🇨 配成一面旗 */
    CHECK(ed_snap_grapheme(ed.buf, ed.len, ed.caret) == ed.caret);
    CHECK(ed.caret == 8 && ed.anchor == 8);
    editor_free(&ed);
}
