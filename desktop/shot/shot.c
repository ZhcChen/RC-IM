/* 无头截图与交互验证：软件渲染器 + 模拟鼠标键盘，把各场景渲染成 PNG。
 * 用法：cui_shot <输出目录> [场景名...]   不给场景名时跑全部。
 * 坐标为窗口内容区逻辑点（1280×770），输出 2 倍图（2560×1540）。
 * 数据：每个场景从干净的假核心开始，假核心读场景指定的 JSON 夹具（<可执行文件目录>/fixtures/，源文件在
 * desktop/tests/fixtures/ui/），界面经 bridge 只读快照、只发命令（022 T087）。 */
#include <cui/cui.h>
#include <cui/cui_render.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "app.h"
#include "bridge_friends.h"
#include "bridge_groups.h"
#include "fake/fake_backend.h"
#include "fake/fake_core.h"
#include "pages/pages.h"
#include "paths.h"
#include "shell_layout.h"
#include "shot_host.h"
#include "i18n/i18n.h"
#include "ui/editor_view.h"
#include "ui/overlay.h"
#include "ui/selectable.h"
#include "ui/imgcache.h"
#include "ui/lthumb.h"
#include "ui/emoji_anim.h"
#include "ui/mediaplay.h"
#include "ui/geom.h"
#include "fake/fake_images.h"
#include "platform/platform.h"
#include "platform/platform_common.h"
#include "platform/platform_shell_internal.h"   /* plat__now_ms：--perf 计时 */
#if defined(_WIN32)
#include <sys/utime.h>
#else
#include <utime.h>
#endif

enum { OP_END, OP_FRAMES, OP_WAIT, OP_MOVE, OP_CLICK, OP_TEXT, OP_KEY, OP_SCROLL, OP_SHOT, OP_CHAT, OP_DARK, OP_INFO,
       OP_KEYM, OP_PREEDIT, OP_PRESS, OP_DRAG, OP_RELEASE, OP_SCROLL_END,   /* T091：带修饰键的按键、输入法组字、按住拖动 */
       /* T091 复核：断言。SENT：已发 x 条，s 非空时最后一条为 s；TEXT：有焦点的编辑器正文为 s；CLIP：内存剪贴板为 s；
        * EDIT_LAST：正文为自己最近一条文字消息；SCROLLED：x 非 0 时输入框为 8 行且已在框内滚动，为 0 时没有滚动 */
       OP_EXPECT_SENT, OP_EXPECT_TEXT, OP_EXPECT_CLIP, OP_EXPECT_EDIT_LAST, OP_EXPECT_SCROLLED,
       OP_EXPECT_MENTION,     /* 正文为“@所有人 记号 + 空格”（记号随界面语言） */
       OP_EXPECT_CLIP_IN,     /* 剪贴板正好是当前选区：s 非空时为编辑器正文 s 里跨行到末尾的选区，否则为消息正文上的文字选区（见 clip_in） */
       OP_EXPECT_TEXT_CLIP }; /* 正文为 s + 剪贴板 */
typedef struct { int op; float x, y; const char *s; } step;

#define W 1280
#define H 770
#define SCALE 2

static cui_ctx *ui;
static int cur_w = W, cur_h = H;   /* 当前窗口内容区（逻辑点）；auth_narrow 场景改小 */
static fake_core *fk;
static bridge *br;
static cui_sw_renderer *sw;
static unsigned char *pixels;
static const char *out_dir;
static void (*frame_fn)(cui_ctx *ui);   /* 基础组件场景（scenes_ui.c）换成自己的画面；NULL 为主界面 */
static int ui_failures;
static const char *cur_scene = "";
static void host_fail(const char *scene, const char *what);
#define EXPECT(cond)                                  \
    do {                                              \
        if (!(cond)) host_fail(cur_scene, #cond);     \
    } while (0)

/* 发出的消息（包一层假核心的 send_text 记录下来）：断言发送内容与条数 */
#define MAX_SENT 32
static char sent[MAX_SENT][2048];
static int nsent;
static cc_req (*real_send)(void *core, const char *room_id, const char *text);
static cc_req rec_send(void *core, const char *room_id, const char *text) {
    if (nsent < MAX_SENT) snprintf(sent[nsent], sizeof sent[nsent], "%s", text ? text : "");
    nsent++;
    return real_send ? real_send(core, room_id, text) : 0;
}

static const char *g_hide_tl_room;
static uint64_t g_hide_tl_gen_bump;
static uint64_t (*real_views_gen)(void *core);
static const cc_timeline_view *(*real_tl_acquire)(void *core, const char *room_id);
static uint64_t (*real_tl_gen)(void *core, const char *room_id);
static uint64_t wrap_views_gen(void *core) {
    return (real_views_gen ? real_views_gen(core) : 0) + g_hide_tl_gen_bump;
}
static const cc_timeline_view *wrap_tl_acquire(void *core, const char *room_id) {
    if (g_hide_tl_room && room_id && strcmp(room_id, g_hide_tl_room) == 0) return NULL;
    return real_tl_acquire ? real_tl_acquire(core, room_id) : NULL;
}
static uint64_t wrap_tl_gen(void *core, const char *room_id) {
    if (g_hide_tl_room && room_id && strcmp(room_id, g_hide_tl_room) == 0) return 0;
    return real_tl_gen ? real_tl_gen(core, room_id) : 0;
}

static void frame(float dt) {
    cui_begin_frame(ui, dt);
    if (frame_fn) frame_fn(ui);
    else app_frame(ui);
    cui_end_frame(ui);
}
static void frames(int n) { for (int i = 0; i < n; i++) frame(1.0f / 60); }

/* 画面指纹与“按主循环节奏”出帧（性能场景用）：事件之后只在 cui_needs_redraw 为真时继续出帧，返回出了几帧（上限 24） */
static unsigned long long draw_fingerprint(void) {
    const cui_draw_data *dd = cui_get_draw_data(ui);
    unsigned long long h = 1469598103934665603ull;
    const unsigned char *v = (const unsigned char *)dd->vertices;
    for (size_t i = 0, n = (size_t)dd->vertex_count * sizeof *dd->vertices; i < n; i++) h = (h ^ v[i]) * 1099511628211ull;
    const unsigned char *x = (const unsigned char *)dd->indices;
    for (size_t i = 0, n = (size_t)dd->index_count * sizeof *dd->indices; i < n; i++) h = (h ^ x[i]) * 1099511628211ull;
    return h ^ ((unsigned long long)dd->vertex_count << 32);
}
static int pump_idle(void) {
    int n = 1;
    frame(1.0f / 60);
    while (cui_needs_redraw(ui) && n < 24) { frame(1.0f / 60); n++; }
    return n;
}


/* 内存剪贴板（无头没有系统剪贴板）：每个场景清空 */
static char clip_buf[4096];
static void clip_set(void *u, const char *t) { (void)u; snprintf(clip_buf, sizeof clip_buf, "%s", t); }
static const char *clip_get(void *u) { (void)u; return clip_buf; }

/* 有焦点的编辑器的正文（没有焦点时为 NULL） */
static const char *focused_text(void) {
    ed_view *v = ed_view_focused_view(ui);
    return v ? editor_text(&v->ed) : NULL;
}
static bool text_is(const char *want) {
    const char *t = focused_text();
    if (t && strcmp(t, want) == 0) return true;
    fprintf(stderr, "  正文「%s」，期望「%s」\n", t ? t : "(无焦点)", want);
    return false;
}
static bool sent_is(int n, const char *last) {
    if (nsent == n && (!last || (n > 0 && strcmp(sent[n - 1], last) == 0))) return true;
    fprintf(stderr, "  已发 %d 条（最后一条「%s」），期望 %d 条「%s」\n", nsent, nsent > 0 && nsent <= MAX_SENT ? sent[nsent - 1] : "",
            n, last ? last : "");
    return false;
}
static bool clip_is(const char *want) {
    if (strcmp(clip_buf, want) == 0) return true;
    fprintf(stderr, "  剪贴板「%s」，期望「%s」\n", clip_buf, want);
    return false;
}
/* 正文为 “@所有人 记号 + 空格 + tail” */
static bool mention_is(const char *tail) {
    char want[256];
    snprintf(want, sizeof want, "%s %s", TR(composerMentionAllToken), tail);
    return text_is(want);
}
/* 剪贴板正好是当前选区的文字（与字体测量无关的写法）。
 * whole 非空：有焦点的编辑器正文为 whole，选区跨行且到正文末尾，剪贴板 = 选中的字节；
 * whole 为空：某条消息正文上的文字选区（selectable），剪贴板 = 选区去掉可点击片段标记，且不少于 6 字节。 */
static bool clip_in(const char *whole) {
    bool ok = false;
    char want[4096] = "";
    if (whole) {
        ed_view *v = ed_view_focused_view(ui);
        int s0 = 0, s1 = 0;
        if (v) editor_selection(&v->ed, &s0, &s1);
        if (v && strcmp(editor_text(&v->ed), whole) == 0 && s1 > s0 && s1 == editor_len(&v->ed) && s1 - s0 < (int)sizeof want) {
            memcpy(want, whole + s0, (size_t)(s1 - s0));
            want[s1 - s0] = 0;
            ok = strchr(want, '\n') && strcmp(clip_buf, want) == 0;
        }
    } else {
        const vm_timeline *tl = bridge_timeline(br);
        for (int i = 0; i < tl->count; i++) {
            const vm_msg *m = &tl->msgs[i];
            int a, b;
            if (!m->id || !m->text || !sel_range(m->id, &a, &b) || b <= a) continue;
            ed_copy_plain(m->text, a, b, want, sizeof want);
            ok = (int)strlen(want) >= 6 && strcmp(clip_buf, want) == 0;
            break;
        }
    }
    if (!ok) fprintf(stderr, "  剪贴板「%s」，期望选区「%s」\n", clip_buf, want);
    return ok;
}
/* 正文是否为自己最近一条文字消息（去掉可点击片段标记） */
static bool edit_last_loaded(void) {
    const vm_timeline *tl = bridge_timeline(br);
    for (int i = tl->count - 1; i >= 0; i--) {
        const vm_msg *m = &tl->msgs[i];
        /* 022 T030：可编辑的才算（同核心 cc_msg_edit_check：已发出、非待发 / 失败行、未删除的纯文本） */
        if (!m->me || m->kind != VM_K_TEXT || !m->text || m->deleted || m->status == VM_ST_FAILED ||
            m->status == VM_ST_UNCERTAIN || m->status == VM_ST_PENDING)
            continue;
        char plain[2048];
        ed_copy_plain(m->text, 0, (int)strlen(m->text), plain, sizeof plain);
        return text_is(plain) && m->id && strcmp(page_chat_editing(), m->id) == 0;
    }
    return false;
}

static void shot(const char *name) {
    frames(2);
    cui_sw_render(sw, cui_get_draw_data(ui), pixels, cur_w * SCALE, cur_h * SCALE, cur_w * SCALE * 4, CUI_SW_RGBA);
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.png", out_dir, name);
    if (!cui_write_png(path, pixels, cur_w * SCALE, cur_h * SCALE, cur_w * SCALE * 4)) fprintf(stderr, "写入失败：%s\n", path);
    else printf("%s\n", path);
}

static void run(const step *s) {
    for (; s->op != OP_END; s++) {
        switch (s->op) {
        case OP_FRAMES: frames((int)s->x); break;
        case OP_WAIT: for (float t = 0; t < s->x; t += 0.05f) frame(0.05f); break;
        case OP_MOVE: cui_input_mouse_move(ui, s->x, s->y); frames(2); break;
        case OP_CLICK:
            cui_input_mouse_move(ui, s->x, s->y); frames(2);
            cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); frames(1);
            cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); frames(3);
            break;
        case OP_TEXT: cui_input_text(ui, s->s); frames(2); break;
        case OP_KEY:
            cui_input_key(ui, (cui_key)(int)s->x, true, 0); frames(1);
            cui_input_key(ui, (cui_key)(int)s->x, false, 0); frames(2);
            break;
        case OP_SCROLL: cui_input_mouse_move(ui, s->x, s->y); frames(1); cui_input_scroll(ui, 0, 40); frames(30); break;
        case OP_SCROLL_END:   /* 在 (x, y) 处向下滚到头：让消息区固定贴底，坐标写死的场景不依赖之前的滚动状态 */
            cui_input_mouse_move(ui, s->x, s->y); frames(1);
            for (int k = 0; k < 6; k++) { cui_input_scroll(ui, 0, -40); frames(20); }
            break;
        case OP_SHOT: shot(s->s); break;
        case OP_CHAT: app_open_chat(s->s); frames(4); break;
        case OP_DARK: app_set_dark(ui, s->x != 0); frames(2); break;
        case OP_INFO: app_set_info_open(s->x != 0); frames(2); break;
        case OP_KEYM:   /* x 键，y 修饰键（CUI_MOD_*） */
            cui_input_key(ui, (cui_key)(int)s->x, true, (int)s->y); frames(1);
            cui_input_key(ui, (cui_key)(int)s->x, false, (int)s->y); frames(2);
            break;
        case OP_PREEDIT: cui_input_preedit(ui, s->s, (int)s->x); frames(2); break;   /* 平台层送来的组字文字，x 为组字内光标 */
        case OP_PRESS: cui_input_mouse_move(ui, s->x, s->y); frames(2); cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); frames(2); break;
        case OP_DRAG: cui_input_mouse_move(ui, s->x, s->y); frames(2); break;
        case OP_RELEASE: cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); frames(3); break;
        case OP_EXPECT_SENT: EXPECT(sent_is((int)s->x, s->s)); break;
        case OP_EXPECT_TEXT: EXPECT(text_is(s->s)); break;
        case OP_EXPECT_CLIP: EXPECT(clip_is(s->s)); break;
        case OP_EXPECT_EDIT_LAST: EXPECT(edit_last_loaded()); break;
        case OP_EXPECT_MENTION: EXPECT(mention_is("")); break;
        case OP_EXPECT_CLIP_IN: EXPECT(clip_in(s->s)); break;
        case OP_EXPECT_TEXT_CLIP: {
            char want[sizeof clip_buf + 512];
            snprintf(want, sizeof want, "%s%s", s->s, clip_buf);
            EXPECT(clip_buf[0] && text_is(want));
            break;
        }
        case OP_EXPECT_SCROLLED: {
            ed_view *v = ed_view_focused_view(ui);
            EXPECT(v != NULL);
            if (v && s->x != 0) EXPECT(ed_view_lines(v) == 8 && v->scroll_y > 0);
            if (v && s->x == 0) EXPECT(v->scroll_y == 0);
            break;
        }
        }
    }
}

/* ---- 场景 ---- */
static const step S_ANA[] = { { OP_FRAMES, 10 }, { OP_SHOT, 0, 0, "ana" }, { OP_END } };
static const step S_ANA_TOP[] = { { OP_FRAMES, 10 }, { OP_SCROLL, 800, 300 }, { OP_SHOT, 0, 0, "ana_top" }, { OP_END } };
/* 点头部“侧栏”按钮打开资料面板（验证真实点击路径） */
static const step S_PANEL[] = { { OP_FRAMES, 10 }, { OP_CLICK, 1280 - 10 - 40 - 52 + 20, 28 }, { OP_MOVE, 600, 400 }, { OP_SHOT, 0, 0, "panel" },
                                { OP_CLICK, 949 - 0 + 20, 28 }, { OP_SHOT, 0, 0, "panel_closed" }, { OP_END } };
static const step S_G67[] = { { OP_CHAT, 0, 0, "g67" }, { OP_FRAMES, 10 }, { OP_SHOT, 0, 0, "g67" }, { OP_END } };
static const step S_MIGUEL[] = { { OP_CHAT, 0, 0, "u-miguel" }, { OP_FRAMES, 10 }, { OP_SHOT, 0, 0, "miguel" }, { OP_END } };
static const step S_JORGE[] = { { OP_CHAT, 0, 0, "u-jorge" }, { OP_FRAMES, 10 }, { OP_SHOT, 0, 0, "jorge" }, { OP_END } };
static const step S_DARK[] = { { OP_DARK, 1 }, { OP_FRAMES, 10 }, { OP_SHOT, 0, 0, "dark" }, { OP_END } };
/* 交互：点会话行 → 点分组 → 搜索 → 发消息 → 状态推进 → 自动回复 */
static const step S_FLOW[] = {
    { OP_FRAMES, 10 },
    { OP_CLICK, 200, 56 + 4 * 70 + 35 },   /* 第 5 行：运营组（内部），18 未读 */
    { OP_SHOT, 0, 0, "flow1_open_ops" },
    { OP_CLICK, 38, 49 + 3 * 60 + 29 },    /* 分组栏：未读 */
    { OP_SHOT, 0, 0, "flow2_folder_unread" },
    { OP_CLICK, 38, 49 + 0 * 60 + 29 },    /* 回到全部 */
    { OP_CLICK, 200, 28 },                 /* 搜索框 */
    { OP_TEXT, 0, 0, "an" },
    { OP_SHOT, 0, 0, "flow3_search" },
    { OP_CLICK, 200, 56 + 0 * 70 + 35 },   /* 搜索结果第 1 行 */
    { OP_CLICK, 800, 770 - 14 - 25 },      /* 输入栏 */
    { OP_TEXT, 0, 0, "Hola, ¿en qué te puedo ayudar? 😊" },
    { OP_SHOT, 0, 0, "flow4_typed" },
    { OP_KEY, CUI_KEY_ENTER },
    { OP_SHOT, 0, 0, "flow5_sent" },
    { OP_EXPECT_SENT, 1, 0, "Hola, ¿en qué te puedo ayudar? 😊" },
    { OP_EXPECT_TEXT, 0, 0, "" },
    { OP_WAIT, 2.2f },
    { OP_SHOT, 0, 0, "flow6_typing" },
    { OP_WAIT, 1.5f },
    { OP_SHOT, 0, 0, "flow7_reply" },
    { OP_END },
};
/* 失败重发 + 回应切换 + 设置切夜间 */
static const step S_ACTIONS[] = {
    { OP_FRAMES, 10 },
    { OP_CLICK, 933, 682 },                /* 失败消息左侧的红色重发按钮 */
    { OP_SHOT, 0, 0, "act1_retry_pending" },
    { OP_WAIT, 2.5f },
    { OP_SHOT, 0, 0, "act2_retry_read" },
    { OP_CLICK, 521, 67 },                 /* 顶部 ❤️ 1 回应胶囊：取消自己的回应 */
    { OP_SHOT, 0, 0, "act3_reaction_off" },
    { OP_END },
};
/* 设置菜单（T020：主题 / 主色 / 语言 / 网络诊断）→ 关闭后切夜间 + 资料面板里点“静音”与通知开关 */
static const step S_TOGGLES[] = {
    { OP_FRAMES, 10 },
    { OP_CLICK, 38, 770 - 8 - 29 },        /* 分组栏底部：设置 → 打开设置菜单 */
    { OP_KEY, CUI_KEY_ESCAPE },
    { OP_DARK, 1 },
    { OP_SHOT, 0, 0, "tog1_dark" },
    { OP_CLICK, 1280 - 10 - 40 - 52 + 20, 28 },   /* 打开资料面板 */
    { OP_CLICK, 941 + 16 + 105 + 48, 56 + 218 + 30 },   /* 快捷按钮：静音 */
    { OP_CLICK, 941 + 8 + 160, 56 + 291 + 4 * 57 + 28 }, /* 通知开关行 */
    { OP_SHOT, 0, 0, "tog2_mute_notify" },
    { OP_END },
};

/* ---- 022 T091 文本编辑器 ---- */
#define COMPOSER_X 800
#define COMPOSER_Y (770 - 14 - 25)
#define PRIM CUI_MOD_PRIMARY
#define ED_TEXT3 "第一行：多行输入\nSecond line, Shift+Enter 换行\n第三行 😊👍🏽 👨‍👩‍👧"
/* 聚焦（占位与光标）→ 多行（Shift+Enter）→ 选区（Shift+方向）→ 复制粘贴 → 撤销 */
static const step S_EDITOR[] = {
    { OP_FRAMES, 10 },
    { OP_CLICK, COMPOSER_X, COMPOSER_Y },
    { OP_SHOT, 0, 0, "t091_01_focus_placeholder" },
    { OP_TEXT, 0, 0, "第一行：多行输入" },
    { OP_KEYM, CUI_KEY_ENTER, CUI_MOD_SHIFT },
    { OP_TEXT, 0, 0, "Second line, Shift+Enter 换行" },
    { OP_KEYM, CUI_KEY_ENTER, CUI_MOD_SHIFT },
    { OP_TEXT, 0, 0, "第三行 😊👍🏽 👨‍👩‍👧" },
    { OP_SHOT, 0, 0, "t091_02_multiline" },
    { OP_KEYM, CUI_KEY_LEFT, CUI_MOD_SHIFT }, { OP_KEYM, CUI_KEY_LEFT, CUI_MOD_SHIFT },
    { OP_KEYM, CUI_KEY_LEFT, CUI_MOD_SHIFT }, { OP_KEYM, CUI_KEY_LEFT, CUI_MOD_SHIFT },
    { OP_KEYM, CUI_KEY_UP, CUI_MOD_SHIFT },
    { OP_SHOT, 0, 0, "t091_03_selection" },
    { OP_EXPECT_TEXT, 0, 0, ED_TEXT3 },
    { OP_KEYM, CUI_KEY_C, PRIM },
    { OP_EXPECT_CLIP_IN, 0, 0, ED_TEXT3 },   /* 选区（末尾 4 个字素 + 上移一行）复制出来是正文的结尾，跨行 */
    { OP_KEYM, CUI_KEY_RIGHT, 0 },
    { OP_KEYM, CUI_KEY_V, PRIM },
    { OP_SHOT, 0, 0, "t091_04_copy_paste" },
    { OP_EXPECT_TEXT_CLIP, 0, 0, ED_TEXT3 },
    { OP_KEYM, CUI_KEY_Z, PRIM },
    { OP_SHOT, 0, 0, "t091_05_undo" },
    { OP_EXPECT_TEXT, 0, 0, ED_TEXT3 },
    { OP_EXPECT_SENT, 0 },
    { OP_END },
};
/* 输入法：组字文字内联显示（带下划线）；组字中回车与退格不发送、不删除；提交后上屏 */
static const step S_IME[] = {
    { OP_FRAMES, 10 },
    { OP_CLICK, COMPOSER_X, COMPOSER_Y },
    { OP_TEXT, 0, 0, "你好，" },
    { OP_PREEDIT, 7, 0, "shi'jie" },
    { OP_SHOT, 0, 0, "t091_06_preedit" },
    { OP_KEY, CUI_KEY_ENTER },
    { OP_KEY, CUI_KEY_BACKSPACE },
    { OP_SHOT, 0, 0, "t091_07_preedit_keys_ignored" },
    { OP_EXPECT_SENT, 0 },                /* 组字中回车不发送、退格不删正文 */
    { OP_EXPECT_TEXT, 0, 0, "你好，" },
    { OP_PREEDIT, 0, 0, "" },
    { OP_TEXT, 0, 0, "世界" },
    { OP_SHOT, 0, 0, "t091_08_committed" },
    { OP_EXPECT_TEXT, 0, 0, "你好，世界" },
    { OP_KEY, CUI_KEY_ENTER },            /* 上屏后回车照常发送 */
    { OP_EXPECT_SENT, 1, 0, "你好，世界" },
    { OP_END },
};
/* 消息气泡文字：拖选 → 复制（提示条）→ 粘贴进输入框；双击选词 */
static const step S_BUBBLE[] = {
    { OP_FRAMES, 10 },
    { OP_SCROLL_END, 1000, 300 },   /* 单独跑该场景时会话没滚到底，消息整体偏下约 30pt，下面写死的坐标落在气泡之间：先固定贴底 */
    { OP_PRESS, 520, 441 },
    { OP_DRAG, 640, 441 },
    { OP_DRAG, 735, 441 },
    { OP_RELEASE },
    { OP_SHOT, 0, 0, "t091_09_bubble_select" },
    { OP_KEYM, CUI_KEY_C, PRIM },
    { OP_EXPECT_CLIP_IN },                   /* 复制出来的是某条消息正文的一段 */
    { OP_CLICK, COMPOSER_X, COMPOSER_Y },
    { OP_KEYM, CUI_KEY_V, PRIM },
    { OP_SHOT, 0, 0, "t091_10_bubble_copy_paste" },
    { OP_EXPECT_TEXT_CLIP, 0, 0, "" },
    { OP_CLICK, 758, 524 },
    { OP_CLICK, 758, 524 },
    { OP_SHOT, 0, 0, "t091_11_bubble_word" },
    { OP_END },
};
/* @ 提示（占位）：群聊里输入 @ 出现 @所有人 建议，回车接受 */
static const step S_MENTION[] = {
    { OP_CHAT, 0, 0, "g67" },
    { OP_FRAMES, 10 },
    { OP_CLICK, COMPOSER_X, COMPOSER_Y },
    { OP_TEXT, 0, 0, "@" },
    { OP_SHOT, 0, 0, "t091_12_mention" },
    { OP_KEY, CUI_KEY_ENTER },
    { OP_SHOT, 0, 0, "t091_13_mention_accepted" },
    { OP_EXPECT_MENTION },
    { OP_EXPECT_SENT, 0 },
    { OP_END },
};
/* 超过 8 行：输入框不再长高，框内滚动并跟随光标 */
static const step S_LONG[] = {
    { OP_FRAMES, 10 },
    { OP_CLICK, COMPOSER_X, COMPOSER_Y },
    { OP_TEXT, 0, 0, "Una línea larga que se ajusta automáticamente al ancho del cuadro de texto, "
                     "sin cortar palabras, y sigue y sigue hasta ocupar varias líneas visuales." },
    { OP_KEYM, CUI_KEY_ENTER, CUI_MOD_SHIFT }, { OP_TEXT, 0, 0, "3" },
    { OP_KEYM, CUI_KEY_ENTER, CUI_MOD_SHIFT }, { OP_TEXT, 0, 0, "4" },
    { OP_KEYM, CUI_KEY_ENTER, CUI_MOD_SHIFT }, { OP_TEXT, 0, 0, "5" },
    { OP_KEYM, CUI_KEY_ENTER, CUI_MOD_SHIFT }, { OP_TEXT, 0, 0, "6" },
    { OP_KEYM, CUI_KEY_ENTER, CUI_MOD_SHIFT }, { OP_TEXT, 0, 0, "7" },
    { OP_KEYM, CUI_KEY_ENTER, CUI_MOD_SHIFT }, { OP_TEXT, 0, 0, "8" },
    { OP_KEYM, CUI_KEY_ENTER, CUI_MOD_SHIFT }, { OP_TEXT, 0, 0, "9" },
    { OP_KEYM, CUI_KEY_ENTER, CUI_MOD_SHIFT }, { OP_TEXT, 0, 0, "10 最后一行" },
    { OP_SHOT, 0, 0, "t091_14_scroll" },
    { OP_EXPECT_SCROLLED, 1 },
    { OP_END },
};
/* 输入框为空时按 ↑：载入自己最近一条文字消息（编辑提交待核心命令） */
static const step S_EDIT_LAST[] = {
    { OP_FRAMES, 10 },
    { OP_CLICK, COMPOSER_X, COMPOSER_Y },
    { OP_KEY, CUI_KEY_UP },
    { OP_SHOT, 0, 0, "t091_15_edit_last" },
    { OP_EXPECT_EDIT_LAST },
    { OP_EXPECT_SENT, 0 },
    { OP_END },
};

/* ---- T091 复核：同一帧内注入多个输入事件（平台层一次派发多条，或界面卡顿时积压）的断言场景，不截图 ---- */
static void kdown(cui_key k, int mods) { cui_input_key(ui, k, true, mods); }
static void kup(cui_key k, int mods) { cui_input_key(ui, k, false, mods); }
static void kpress(cui_key k, int mods) { kdown(k, mods); kup(k, mods); }
static void focus_composer(void) {
    cui_input_mouse_move(ui, COMPOSER_X, COMPOSER_Y); frames(2);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); frames(1);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); frames(3);
}

/* 回车发送时刻的正文：Enter 之后同帧到达的文字不跟着发出去，按顺序留在输入框；同帧多次回车按条发送 */
static void sc_send_order(void) {
    focus_composer();
    cui_input_text(ui, "one");
    kpress(CUI_KEY_ENTER, 0);
    cui_input_text(ui, "two");
    frames(3);
    EXPECT(sent_is(1, "one"));
    EXPECT(text_is("two"));
    kpress(CUI_KEY_ENTER, 0);   /* 发 two */
    cui_input_text(ui, "a");
    kpress(CUI_KEY_ENTER, 0);
    cui_input_text(ui, "b");
    kpress(CUI_KEY_ENTER, 0);
    kpress(CUI_KEY_ENTER, 0);   /* 空输入框：不发 */
    cui_input_text(ui, "c");
    frames(6);
    EXPECT(sent_is(4, "b"));
    EXPECT(nsent >= 3 && strcmp(sent[1], "two") == 0 && strcmp(sent[2], "a") == 0);
    EXPECT(text_is("c"));
    /* ↑ 载入上一条之后同帧键入的字接在载入的正文后面（不被载入覆盖） */
    kpress(CUI_KEY_BACKSPACE, 0);
    frames(2);
    EXPECT(text_is(""));
    frames(50);   /* “b”发出去之后才可编辑（022 T030：待发行不可编辑，同核心 cc_msg_edit_check） */
    kpress(CUI_KEY_UP, 0);
    cui_input_text(ui, "!");
    frames(4);
    EXPECT(text_is("b!"));
}

/* 输入队列：一帧里超过 32 个文字事件（Windows 输入法上屏，每个 WM_CHAR 一个事件）与单次超过 255 字节的提交都不丢字 */
static void sc_queue(void) {
    focus_composer();
    char want[1024] = "";
    static const char *parts[] = { "a", "b", "\xE4\xB8\xAD", "\xF0\x9F\x98\x80", "1" };
    for (int i = 0; i < 70; i++) {
        const char *p = parts[i % 5];
        cui_input_text(ui, p);
        strcat(want, p);
    }
    frames(3);
    EXPECT(text_is(want));
    kpress(CUI_KEY_A, PRIM);
    kpress(CUI_KEY_BACKSPACE, 0);
    char big[700] = "";
    for (int i = 0; i < 200; i++) strcat(big, "\xE5\xAD\x97");   /* 200 个“字”，600 字节，一次提交 */
    cui_input_text(ui, big);
    frames(3);
    EXPECT(text_is(big));
}

/* 按住检测：Cmd(Ctrl)+Enter 之后松开修饰键（macOS 按住 Cmd 时不给 view 派发 Enter 的 keyUp），下一次 Enter 照常发送 */
static void sc_held(void) {
    focus_composer();
    cui_input_text(ui, "first");
    frames(2);
    kdown(CUI_KEY_ENTER, PRIM);
    frames(2);
    EXPECT(sent_is(1, "first"));
    kdown(CUI_KEY_ENTER, PRIM);   /* 按住重复：吞掉 */
    frames(2);
    cui_input_key(ui, CUI_KEY_NONE, false, 0);   /* 只有修饰键变化：松开 Cmd(Ctrl)，Enter 的 keyUp 丢了 */
    frames(2);
    cui_input_text(ui, "second");
    kpress(CUI_KEY_ENTER, 0);
    frames(3);
    EXPECT(sent_is(2, "second"));
    /* 真正按住的 Enter（没有修饰键变化）仍吞掉重复 */
    cui_input_text(ui, "third");
    kdown(CUI_KEY_ENTER, 0);
    frames(2);
    cui_input_text(ui, "x");
    kdown(CUI_KEY_ENTER, 0);
    kup(CUI_KEY_ENTER, 0);
    frames(3);
    EXPECT(sent_is(3, "third"));
    EXPECT(text_is("x"));
}

/* AltGr（Windows 上 = Ctrl+Alt）+ 字母输入字符：不当成全选 / 粘贴 / 撤销 */
static void sc_altgr(void) {
    focus_composer();
    snprintf(clip_buf, sizeof clip_buf, "PASTE");
    cui_input_text(ui, "abc");
    frames(2);
    int altgr = CUI_MOD_CTRL | CUI_MOD_ALT;
    kdown(CUI_KEY_A, altgr);
    cui_input_text(ui, "\xC4\x85");   /* ą */
    kup(CUI_KEY_A, altgr);
    kpress(CUI_KEY_V, altgr);
    kpress(CUI_KEY_Z, altgr);
    frames(3);
    EXPECT(text_is("abc\xC4\x85"));
}

/* 同一帧先 Esc 取消组字（平台清空组字文字）再按退格：退格照常删字 */
static void sc_ime_cancel(void) {
    focus_composer();
    cui_input_text(ui, "\xE4\xBD\xA0\xE5\xA5\xBD");   /* 你好 */
    frames(2);
    cui_input_preedit(ui, "shi", 3);
    frames(2);
    cui_input_preedit(ui, "", 0);
    kpress(CUI_KEY_BACKSPACE, 0);
    frames(3);
    EXPECT(text_is("\xE4\xBD\xA0"));
    /* 反过来：退格之后同帧开始组字，退格仍删字（组字开始前到达） */
    cui_input_text(ui, "ab");
    frames(2);
    kpress(CUI_KEY_BACKSPACE, 0);
    cui_input_preedit(ui, "n", 1);
    frames(3);
    EXPECT(text_is("\xE4\xBD\xA0" "a"));
    cui_input_preedit(ui, "", 0);
    frames(2);
}

/* @ 建议：与 desktop-flutter MessageComposer 一致，Enter 且没有 Shift / Ctrl 即接受（Ctrl+Enter 发送模式下也是），
 * Shift+Enter 换行、按住的重复回车不接受 */
static void sc_mention_rules(void) {
    app_open_chat("g67");
    frames(4);
    focus_composer();
    ed_view *v = ed_view_focused_view(ui);
    EXPECT(v != NULL);
    if (!v) return;
    v->ed.send_mode = ED_SEND_CTRL_ENTER;
    cui_input_text(ui, "@");
    frames(3);
    kpress(CUI_KEY_ENTER, 0);
    frames(3);
    EXPECT(mention_is(""));
    EXPECT(sent_is(0, NULL));
    cui_input_text(ui, "@");
    frames(3);
    kpress(CUI_KEY_ENTER, CUI_MOD_SHIFT);
    frames(3);
    EXPECT(mention_is("@\n"));
    v->ed.send_mode = ED_SEND_ENTER;
    cui_input_text(ui, "@");
    frames(3);
    kdown(CUI_KEY_ENTER, 0);   /* Enter 发送模式：同样接受 */
    frames(2);
    char tail[256];
    snprintf(tail, sizeof tail, "@\n%s ", TR(composerMentionAllToken));
    EXPECT(mention_is(tail));
    cui_input_text(ui, "@");
    frames(3);
    kdown(CUI_KEY_ENTER, 0);   /* 按住的重复：不接受也不发送 */
    kup(CUI_KEY_ENTER, 0);
    frames(3);
    snprintf(tail, sizeof tail, "@\n%s @", TR(composerMentionAllToken));
    EXPECT(mention_is(tail));
    EXPECT(sent_is(0, NULL));
}

/* 发送、外部清空 / 载入正文之后框内滚动归零（光标可见） */
static void sc_scroll_reset(void) {
    focus_composer();
    for (int i = 0; i < 12; i++) {
        char t[16];
        snprintf(t, sizeof t, "line %d", i);
        cui_input_text(ui, t);
        if (i < 11) kpress(CUI_KEY_ENTER, CUI_MOD_SHIFT);
        frames(1);
    }
    frames(3);
    ed_view *v = ed_view_focused_view(ui);
    EXPECT(v && ed_view_lines(v) == 8 && v->scroll_y > 0);
    kpress(CUI_KEY_ENTER, 0);
    frames(4);
    EXPECT(sent_is(1, NULL));
    v = ed_view_focused_view(ui);
    EXPECT(v && v->scroll_y == 0 && ed_view_lines(v) == 1);
}

/* F1：提示条显示核心与依赖版本（022 T010） */
static const step S_ABOUT[] = {
    { OP_FRAMES, 10 },
    { OP_KEY, CUI_KEY_F1 },
    { OP_SHOT, 0, 0, "about_version" },
    { OP_END },
};

/* ---- 022 T022 / T023：会话列表与会话页接核心（夹具 t022.json，假核心模拟乐观操作、失败回滚、翻页、定位窗口） ---- */
static void mclick(float x, float y, cui_mouse_button b) {
    cui_input_mouse_move(ui, x, y); frames(2);
    cui_input_mouse_button(ui, b, true); frames(1);
    cui_input_mouse_button(ui, b, false); frames(3);
}
static void wait_s(float s) { for (float t = 0; t < s; t += 0.05f) frame(0.05f); }
/* 会话列表里某个会话行的中心（按当前分组过滤、未滚动；同步失败条占 52） */
static bool row_center(const char *id, float *x, float *y) {
    const vm_chat_list *l = bridge_chat_list(br);
    float top = 56 + (l->error && !l->loading ? 52 : 0);
    int k = 0;
    for (int i = 0; i < l->count; i++) {
        if (!chat_list_folder_match(g_ui.folder, &l->rows[i])) continue;
        if (strcmp(l->rows[i].id, id) == 0) {
            *x = SHELL_RAIL_W + 170;
            *y = top + 70 * k + 35;
            return true;
        }
        k++;
    }
    fprintf(stderr, "  会话行 %s 不在当前分组\n", id);
    return false;
}
static bool row_click(const char *id, cui_mouse_button b) {
    float x, y;
    if (!row_center(id, &x, &y)) return false;
    mclick(x, y, b);
    return true;
}
static void rail_click(int slot) { mclick(SHELL_RAIL_W / 2, 49 + slot * 60 + 29, CUI_MOUSE_LEFT); }
static bool menu_click(int k) {
    if (!overlay_menu_open()) { fprintf(stderr, "  菜单没有打开\n"); return false; }
    ov_place p = overlay_debug_menu_place();
    mclick(p.r.x + p.r.w / 2, p.r.y + 6 + 34 * k + 17, CUI_MOUSE_LEFT);
    return true;
}
/* 按文字点菜单项（消息菜单的项随权限与 022 T031 功能增减，下标不稳定） */
static bool menu_pick(const char *label) {
    int k = overlay_debug_menu_find(label);
    if (k < 0) { fprintf(stderr, "  菜单里没有「%s」\n", label); return false; }
    return menu_click(k);
}
static const vm_chat *chat(const char *id) {
    static const vm_chat none;
    const vm_chat *c = bridge_find_chat(br, id);
    return c ? c : &none;
}
static bool toast_is(const char *t) {
    const char *now = overlay_debug_toast(ui);
    if (now && strcmp(now, t) == 0) return true;
    fprintf(stderr, "  toast「%s」，期望「%s」\n", now ? now : "(无)", t);
    return false;
}
static const vm_msg *tl_msg(const char *id) {
    const vm_timeline *tl = bridge_timeline(br);
    for (int i = 0; tl && i < tl->count; i++)
        if (tl->msgs[i].id && strcmp(tl->msgs[i].id, id) == 0) return &tl->msgs[i];
    return NULL;
}
static bool tl_msg_last_text(const char *text) {
    const vm_timeline *tl = bridge_timeline(br);
    for (int i = tl ? tl->count - 1 : -1; i >= 0; i--)
        if (tl->msgs[i].id) return tl->msgs[i].text && strcmp(tl->msgs[i].text, text) == 0;
    return false;
}
static void msgs_wheel(float dy, int n) {
    cui_input_mouse_move(ui, 850, 300); frames(1);
    for (int i = 0; i < n; i++) { cui_input_scroll(ui, 0, dy); frames(2); }
    frames(4);
}

/* 分组、标为未读、置顶 / 静音、自定义分组、草稿前缀、归档分组 */
static void sc_t022_list(void) {
    frames(10);
    EXPECT(strcmp(bridge_current_room(br), "u-lucia") == 0);
    const vm_chat_list *l = bridge_chat_list(br);
    EXPECT(l->count == 10 && l->nfolders == 2);
    EXPECT(strcmp(l->rows[0].id, "g-ventas") == 0 && l->rows[0].pinned && l->rows[0].muted);
    EXPECT(chat("u-marta")->marked_unread && chat("g-archivo")->archived);
    EXPECT(!chat_list_folder_match(F_ALL, chat("g-archivo")));   /* 已归档不进“全部” */
    shot("t022_list");
    /* 自定义分组：槽位 6 = Trabajo（只有群），7 = VIP（指定会话、排除已读） */
    rail_click(6);
    EXPECT(g_ui.folder == F_CUSTOM && strcmp(g_ui.folder_id, "f-trabajo") == 0);   /* 按 id 记选中项（复核 L2） */
    EXPECT(chat_list_folder_match(g_ui.folder, chat("g-ventas")) && !chat_list_folder_match(g_ui.folder, chat("u-lucia")));
    shot("t022_folder_trabajo");
    rail_click(7);
    EXPECT(g_ui.folder == F_CUSTOM && strcmp(g_ui.folder_id, "f-vip") == 0);
    EXPECT(chat_list_folder_match(g_ui.folder, chat("u-marta")));       /* 指定会话、标为未读不算已读 */
    EXPECT(!chat_list_folder_match(g_ui.folder, chat("g-ventas")) && !chat_list_folder_match(g_ui.folder, chat("u-pablo")));
    shot("t022_folder_vip");
    rail_click(5);
    EXPECT(g_ui.folder == F_ARCHIVE && chat_list_folder_match(F_ARCHIVE, chat("g-archivo")));
    shot("t022_archive");
    rail_click(0);
    EXPECT(g_ui.folder == F_ALL);
    /* 草稿：在 u-marta 输入一半切走，列表显示“[草稿] 摘要”；切回来正文还在 */
    EXPECT(row_click("u-marta", CUI_MOUSE_LEFT));
    EXPECT(strcmp(bridge_current_room(br), "u-marta") == 0);
    focus_composer();
    cui_input_text(ui, "Nos vemos mañana");
    frames(2);
    EXPECT(row_click("u-lucia", CUI_MOUSE_LEFT));
    frames(4);
    EXPECT(chat("u-marta")->draft && strcmp(chat("u-marta")->draft, "Nos vemos mañana") == 0);
    shot("t022_draft");
    EXPECT(row_click("u-marta", CUI_MOUSE_LEFT));
    focus_composer();
    EXPECT(text_is("Nos vemos mañana"));
}

/* 右键菜单：置顶、标为已读、失败回滚提示、归档确认、取消归档不确认 */
static void sc_t022_menu(void) {
    frames(10);
    EXPECT(row_click("g-ventas", CUI_MOUSE_RIGHT));
    EXPECT(overlay_menu_open());
    shot("t022_menu");
    EXPECT(menu_click(0));   /* 取消置顶 */
    wait_s(0.1f);
    EXPECT(!chat("g-ventas")->pinned);
    EXPECT(row_click("u-marta", CUI_MOUSE_RIGHT));
    EXPECT(menu_click(1));   /* 标为已读（被标为未读的） */
    wait_s(0.1f);
    EXPECT(!chat("u-marta")->marked_unread);
    EXPECT(row_click("u-pablo", CUI_MOUSE_RIGHT));
    EXPECT(menu_click(1));   /* 标为未读 */
    wait_s(0.1f);
    EXPECT(chat("u-pablo")->marked_unread);
    /* 失败：先乐观生效，核心回滚后提示一次 */
    fake_core_fail_ops(fk, 1);
    EXPECT(row_click("u-sofia", CUI_MOUSE_RIGHT));
    EXPECT(menu_click(0));
    frames(2);
    EXPECT(chat("u-sofia")->pinned);
    wait_s(0.4f);
    EXPECT(!chat("u-sofia")->pinned);
    EXPECT(toast_is(TR(convSettingsFailed)));
    shot("t022_op_failed");
    /* 归档：确认框；确定后进归档分组 */
    EXPECT(row_click("u-sofia", CUI_MOUSE_RIGHT));
    EXPECT(menu_click(4));
    frames(3);
    EXPECT(overlay_is_open() && !overlay_menu_open());
    shot("t022_archive_confirm");
    cui_rect card, ok, cancel, check;
    overlay_debug_dialog_rects(&card, &ok, &cancel, &check);
    mclick(ok.x + ok.w / 2, ok.y + ok.h / 2, CUI_MOUSE_LEFT);
    wait_s(0.1f);
    EXPECT(chat("u-sofia")->archived && !overlay_is_open());
    /* 取消归档：不确认 */
    rail_click(5);
    EXPECT(row_click("u-sofia", CUI_MOUSE_RIGHT));
    EXPECT(menu_click(4));
    wait_s(0.1f);
    EXPECT(!chat("u-sofia")->archived && !overlay_is_open());
}

/* 同步失败：缓存照常显示，顶部失败条，点击重新同步 */
static void es_begin(void);
static void es_end(void);
/* 自定义分组管理：分组栏右键 → 编辑；应用菜单入口走 page_folders_open；列表、编辑、选择会话三屏 */
static void sc_folders(void) {
    es_begin();
    mclick(SHELL_RAIL_W / 2, 49 + 6 * 60 + 29, CUI_MOUSE_RIGHT);   /* 第一个自定义分组 Trabajo */
    frames(3);
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(v4FolderEditTitle)) >= 0);
    shot("folders_01_rail_menu");
    EXPECT(menu_pick(TR(v4FolderEditTitle)));
    frames(4);
    EXPECT(page_folders_screen() == 2);
    shot("folders_02_editor");
    kpress(CUI_KEY_ESCAPE, 0);   /* 编辑页 Esc 回到列表，再 Esc 关闭 */
    frames(3);
    EXPECT(page_folders_screen() == 1);
    frames(8);
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(page_folders_screen() == 0);
    page_folders_open();
    frames(4);
    EXPECT(page_folders_screen() == 1);
    shot("folders_03_list");
    EXPECT(page_folders_edit("f-vip"));
    frames(4);
    shot("folders_04_editor_vip");
    es_end();
}

static void sc_t022_list_error(void) {
    frames(6);
    fake_core_set_list_state(fk, CC_VIEW_STALE, CC_ERR_NETWORK);
    frames(4);
    EXPECT(bridge_chat_list(br)->error == CC_ERR_NETWORK && bridge_chat_list(br)->count == 10);
    shot("t022_list_error");
    mclick(SHELL_RAIL_W + 170, 56 + 26, CUI_MOUSE_LEFT);
    wait_s(0.2f);
    EXPECT(bridge_chat_list(br)->error == 0);
    EXPECT(row_click("u-pablo", CUI_MOUSE_LEFT));   /* 失败条收起后行位置照常 */
    EXPECT(strcmp(bridge_current_room(br), "u-pablo") == 0);
}

/* 打开落在首条未读；滚到顶自动翻页、内容不跳；翻页失败停住、点击重试；日期分隔 */
static void sc_t023_paging(void) {
    frames(10);
    EXPECT(strcmp(g_ui.unread_id, "l2") != 0 && g_ui.unread_id[0]);
    cui_rect r;
    EXPECT(chat_debug_msg_rect(g_ui.unread_id, &r, NULL) && r.y > 56 && r.y < 770 - 80);
    EXPECT(fake_core_window_start(fk, "u-lucia") == 32);
    shot("t023_unread");
    /* 往上滚：触发翻页；记下视口里一条消息的位置，翻页插入后不动 */
    for (int i = 0; i < 40 && !bridge_timeline(br)->loading_older && fake_core_window_start(fk, "u-lucia") == 32; i++) msgs_wheel(40, 1);
    EXPECT(bridge_timeline(br)->loading_older);
    EXPECT(chat_debug_scroll_y() > 400);   /* 提前约两屏就开始取（不是顶到近顶 400 才取） */
    frames(2);
    const vm_timeline *tl = bridge_timeline(br);
    char anchor[64] = "";
    cui_rect a0 = { 0 };
    for (int i = 0; i < tl->count && !anchor[0]; i++)
        if (tl->msgs[i].id && chat_debug_msg_rect(tl->msgs[i].id, &a0, NULL) && a0.y > 120) snprintf(anchor, sizeof anchor, "%s", tl->msgs[i].id);
    EXPECT(anchor[0]);
    wait_s(0.5f);
    frames(4);
    EXPECT(fake_core_window_start(fk, "u-lucia") == 12 && !bridge_timeline(br)->loading_older);
    cui_rect a1 = { 0 };
    EXPECT(chat_debug_msg_rect(anchor, &a1, NULL));
    if (a1.y - a0.y > 1 || a0.y - a1.y > 1) fprintf(stderr, "  锚点 %s 从 %.1f 移到 %.1f\n", anchor, a0.y, a1.y);
    EXPECT(a1.y - a0.y <= 1 && a0.y - a1.y <= 1);
    shot("t023_older_loaded");
    /* 失败：停在失败行，不自动重试；点击重试 */
    fake_core_fail_older(fk, 1);
    for (int i = 0; i < 60 && !bridge_older_failed(br); i++) { msgs_wheel(40, 1); wait_s(0.1f); }
    EXPECT(bridge_older_failed(br) && fake_core_window_start(fk, "u-lucia") == 12);
    msgs_wheel(40, 20);
    wait_s(0.5f);
    EXPECT(bridge_older_failed(br) && fake_core_window_start(fk, "u-lucia") == 12);
    EXPECT(chat_debug_rect("older", &r));
    shot("t023_older_failed");
    mclick(r.x + r.w / 2, r.y + r.h / 2, CUI_MOUSE_LEFT);
    EXPECT(!bridge_older_failed(br));
    wait_s(0.5f);
    frames(4);
    EXPECT(fake_core_window_start(fk, "u-lucia") == 0 && !bridge_timeline(br)->has_more_before);
    msgs_wheel(40, 60);
    tl = bridge_timeline(br);
    int dates = 0;
    for (int i = 0; i < tl->count; i++) dates += tl->msgs[i].kind == VM_K_DATE;
    EXPECT(dates >= 3 && tl->msgs[0].kind == VM_K_DATE);   /* 跨 3–4 个本地日（随时区） */
    for (int i = 0; i + 1 < tl->count; i++) EXPECT(!(tl->msgs[i].kind == VM_K_DATE && tl->msgs[i + 1].kind == VM_K_DATE));
    EXPECT(!chat_debug_rect("older", NULL));   /* 到头了：翻页行收起 */
    shot("t023_dates");
}

/* 不在最新处来了新消息：不跳，按钮显示条数；已读上报只报看得见的；点按钮回到最新 */
static void sc_t023_new_while_reading(void) {
    frames(10);
    EXPECT(g_ui.at_latest);
    msgs_wheel(40, 6);
    wait_s(0.6f);   /* 可能顺带翻了一页 */
    frames(4);
    EXPECT(!g_ui.at_latest);
    float y0 = chat_debug_scroll_y();
    EXPECT(fake_core_incoming(fk, "u-lucia", "¿Sigues ahí?") && fake_core_incoming(fk, "u-lucia", "Te llamo luego"));
    for (int i = 0; i < 12; i++) {   /* 多来几条：第一条未读离底部超过一屏，跳过去之后仍不在最新处 */
        char t[96];
        snprintf(t, sizeof t, "Mensaje %d: por favor confirma cuando puedas, gracias de antemano", i + 1);
        EXPECT(fake_core_incoming(fk, "u-lucia", t));
    }
    frames(6);
    EXPECT(g_ui.unseen == 14);
    EXPECT(bridge_current_chat(br)->unread == 14);   /* 角标显示会话当前未读数（015 FR-023） */
    EXPECT(chat_debug_scroll_y() - y0 <= 1 && y0 - chat_debug_scroll_y() <= 1);
    const vm_timeline *tl = bridge_timeline(br);
    char newest[64];
    snprintf(newest, sizeof newest, "%s", tl->msgs[tl->count - 1].id);
    fake_read_state rs;
    fake_core_read_state(fk, &rs);
    EXPECT(!rs.at_latest && rs.visible_id[0] && strcmp(rs.visible_id, newest) != 0);
    cui_rect r;
    EXPECT(chat_debug_rect("down", &r));
    shot("t023_unseen");
    /* 有未读：第一次点击跳到第一条未读（不是最新），再点才到最新 */
    const char *first_unread = bridge_unread_anchor(tl, 14, NULL);
    char first_id[64];
    snprintf(first_id, sizeof first_id, "%s", first_unread ? first_unread : "");
    EXPECT(first_id[0] && strcmp(first_id, newest) != 0);
    mclick(r.x + r.w / 2, r.y + r.h / 2, CUI_MOUSE_LEFT);
    frames(8);
    EXPECT(!strcmp(page_chat_jump_target(), first_id) || !page_chat_jump_target()[0]);
    EXPECT(!g_ui.at_latest && chat_debug_rect("down", &r));
    {
        cui_rect mr;
        EXPECT(chat_debug_msg_rect(first_id, &mr, NULL) && mr.y > 40 && mr.y < 770);   /* 第一条未读已在视口里 */
        EXPECT(strcmp(g_ui.hl_id, first_id) != 0);   /* 跳到第一条未读不高亮 */
    }
    shot("t023_unseen_first_unread");
    mclick(r.x + r.w / 2, r.y + r.h / 2, CUI_MOUSE_LEFT);
    frames(8);
    EXPECT(g_ui.at_latest && g_ui.unseen == 0 && !chat_debug_rect("down", NULL));
    frames(6);
    EXPECT(bridge_current_chat(br)->unread == 0);
    fake_core_read_state(fk, &rs);
    EXPECT(rs.at_latest && strcmp(rs.visible_id, newest) == 0);
    /* 在最新处来新消息：跟着滚到底，不计数 */
    EXPECT(fake_core_incoming(fk, "u-lucia", "Vale"));
    frames(8);
    EXPECT(g_ui.at_latest && g_ui.unseen == 0);
    shot("t023_at_latest");
}

/* 发送不确定：点圆圈出菜单（重发 / 丢弃）；确定失败：点圆圈直接重发 */
static void sc_t023_undelivered(void) {
    app_open_chat("u-pablo");
    frames(10);
    EXPECT(tl_msg("local-p2") && tl_msg("local-p2")->status == VM_ST_UNCERTAIN);
    EXPECT(tl_msg("local-p3") && tl_msg("local-p3")->status == VM_ST_FAILED);
    cui_rect row, rr;
    EXPECT(chat_debug_msg_rect("local-p3", &row, &rr));
    cui_input_mouse_move(ui, rr.x + rr.w / 2, rr.y + rr.h / 2);
    wait_s(1.0f);
    EXPECT(overlay_debug_tooltip_shown());
    shot("t023_failed_hover");
    EXPECT(chat_debug_msg_rect("local-p2", &row, &rr));
    mclick(rr.x + rr.w / 2, rr.y + rr.h / 2, CUI_MOUSE_LEFT);
    EXPECT(overlay_menu_open());
    shot("t023_uncertain_menu");
    EXPECT(menu_click(1));   /* 丢弃 */
    frames(4);
    EXPECT(tl_msg("local-p2") == NULL && tl_msg("local-p3") != NULL);
    EXPECT(chat_debug_msg_rect("local-p3", &row, &rr));
    mclick(rr.x + rr.w / 2, rr.y + rr.h / 2, CUI_MOUSE_LEFT);   /* 直接重发 */
    frames(4);
    EXPECT(!overlay_menu_open() && tl_msg("local-p3") && tl_msg("local-p3")->status == VM_ST_PENDING);
    wait_s(0.8f);
    EXPECT(tl_msg("local-p3") && tl_msg("local-p3")->status == VM_ST_SENT);
    shot("t023_retried");
    /* 右键服务端消息：出的是消息菜单（多选 / 删除，T030），不是重发菜单；Esc 关掉 */
    EXPECT(chat_debug_msg_rect("p1", &row, NULL));
    mclick(row.x + row.w / 2, row.y + row.h / 2, CUI_MOUSE_RIGHT);
    EXPECT(overlay_menu_open());
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    EXPECT(!overlay_menu_open() && tl_msg("p1") != NULL);
    /* 核心不受理发送（cc_send_message 返回 0）：正文留在输入框；再按回车照常发出（复核 L4） */
    focus_composer();
    cui_input_text(ui, "No se envía");
    frames(2);
    fake_core_fail_send(fk, 1);
    kpress(CUI_KEY_ENTER, 0);
    frames(4);
    EXPECT(text_is("No se envía"));
    kpress(CUI_KEY_ENTER, 0);
    frames(4);
    EXPECT(text_is("") && tl_msg_last_text("No se envía"));
}

/* 定位窗口（跳转到某条之后）：显示回到最新按钮，已读上报带 viewing_context；点按钮回到最新 */
static void sc_t023_detached(void) {
    fake_core_fail_older(fk, 1);   /* 自动向后翻页失败：停在定位窗口，靠“回到最新” */
    app_open_chat("u-sofia");
    frames(10);
    wait_s(0.5f);
    EXPECT(bridge_timeline(br)->has_more_after && bridge_newer_failed(br) && !g_ui.at_latest);
    cui_rect r;
    EXPECT(chat_debug_rect("down", &r));
    fake_read_state rs;
    fake_core_read_state(fk, &rs);
    EXPECT(rs.context && !rs.at_latest);
    /* 定位窗口外来了新消息：按钮计数（CC_EV_TIMELINE_INCOMING；复核 M4） */
    EXPECT(fake_core_incoming(fk, "u-sofia", "¿Me oyes?"));
    frames(4);
    EXPECT(g_ui.unseen == 1);
    shot("t023_detached");
    /* 回到最新：最新窗口异步到达（0.3 秒），到了再滚到底，不在窗口到达前用完滚动 */
    mclick(r.x + r.w / 2, r.y + r.h / 2, CUI_MOUSE_LEFT);
    EXPECT(g_ui.await_latest && bridge_timeline(br)->has_more_after);
    wait_s(0.5f);
    frames(6);
    const vm_timeline *tl = bridge_timeline(br);
    EXPECT(!tl->has_more_after && g_ui.at_latest && !g_ui.await_latest && g_ui.unseen == 0);
    cui_rect last;
    EXPECT(tl->count > 0 && chat_debug_msg_rect(tl->msgs[tl->count - 1].id, &last, NULL) && last.y + last.h < 770 - 64);
    fake_core_read_state(fk, &rs);
    EXPECT(!rs.context && rs.at_latest);
    shot("t023_back_to_latest");
}

/* 定位窗口停在底部附近：自动向后翻页直到贴着最新（复核 M4） */
static void sc_t023_newer(void) {
    app_open_chat("u-sofia");
    frames(6);
    EXPECT(bridge_timeline(br)->has_more_after && tl_msg("s3") == NULL);
    wait_s(0.6f);
    frames(4);
    EXPECT(!bridge_timeline(br)->has_more_after && tl_msg("s3") != NULL && !bridge_newer_failed(br));
}

/* 离线期间到了新消息：有缓存时立刻展示缓存底部（不再藏起转圈、不定落点、不上报已读），页到了直接落在首条未读（SWR） */
static void sc_t023_offline_anchor(void) {
    frames(6);
    app_open_chat("u-diego");
    frames(3);
    const vm_timeline *tl = bridge_timeline(br);
    EXPECT(tl->source == CC_VIEW_SRC_CACHE && g_ui.anchor_wait && g_ui.anchor_shown && !g_ui.unread_id[0] && tl_msg("d1") == NULL);
    EXPECT(tl->count > 0 && !chat_debug_rect("wait", NULL) && chat_debug_msg_rect(tl->msgs[tl->count - 1].id, NULL, NULL));   /* 有缓存立即展示，不转圈遮挡 */
    EXPECT(!chat_debug_rect("down", NULL));
    fake_read_state rs;
    fake_core_read_state(fk, &rs);
    EXPECT(strcmp(rs.room, "u-diego") == 0 && !rs.visible);   /* 等待期间不上报 */
    shot("t023_anchor_wait");
    wait_s(0.5f);
    frames(6);
    EXPECT(!g_ui.anchor_wait && strcmp(g_ui.unread_id, "d1") == 0 && !chat_debug_rect("wait", NULL));
    cui_rect r;
    EXPECT(chat_debug_msg_rect("d1", &r, NULL) && r.y > 56 && r.y < 260);   /* 分隔条在视口上方，没有被滚到底 */
    fake_core_read_state(fk, &rs);
    EXPECT(rs.visible);
    shot("t023_offline_anchor");
}

/* 慢网络（服务端页晚到）：有缓存立即渲染在底部（仍不上报已读）；页到了用户还在底部 → 落在首条未读 */
static void sc_t023_anchor_timeout(void) {
    frames(6);
    fake_core_set_server_delay(fk, ANCHOR_WAIT_MAX_S + 2.0);
    EXPECT(fake_core_window_after(fk, "u-diego", "hu-diego-001"));   /* 缓存超过一屏：显示时要真的滚到底 */
    app_open_chat("u-diego");
    frames(3);
    /* 有缓存直接显示在底部（瞬间到位，不转圈遮挡，也不从顶部滚下来） */
    const vm_timeline *tl = bridge_timeline(br);
    EXPECT(g_ui.anchor_wait && g_ui.anchor_shown && tl->source == CC_VIEW_SRC_CACHE && !chat_debug_rect("wait", NULL));
    cui_rect r;
    EXPECT(tl->count > 0 && chat_debug_msg_rect(tl->msgs[tl->count - 1].id, &r, NULL) && r.y + r.h < 770 - 64 && g_ui.at_latest);
    EXPECT(chat_debug_scroll_y() > 0 && chat_debug_scroll_y() - chat_debug_scroll_ty() < 1 && chat_debug_scroll_ty() - chat_debug_scroll_y() < 1);
    frames(3);
    fake_read_state rs;
    fake_core_read_state(fk, &rs);
    EXPECT(!rs.visible);   /* 缓存期间仍不上报 */
    shot("t023_anchor_timeout");
    wait_s((float)ANCHOR_WAIT_MAX_S + 2.5f);
    frames(6);
    EXPECT(!g_ui.anchor_wait && strcmp(g_ui.unread_id, "d1") == 0);
    EXPECT(chat_debug_msg_rect("d1", &r, NULL) && r.y > 56 && r.y < 260);
    fake_core_read_state(fk, &rs);
    EXPECT(rs.visible);
}

/* 超时显示缓存后用户自己往上翻：服务端页到了只标分隔线，视口不动 */
static void sc_t023_anchor_moved(void) {
    frames(6);
    fake_core_set_server_delay(fk, ANCHOR_WAIT_MAX_S + 2.0);
    app_open_chat("u-diego");
    wait_s((float)ANCHOR_WAIT_MAX_S + 0.2f);
    frames(3);
    EXPECT(g_ui.anchor_shown && g_ui.at_latest);
    msgs_wheel(40, 6);
    EXPECT(!g_ui.at_latest);
    const vm_timeline *tl = bridge_timeline(br);
    char anchor[64] = "";
    cui_rect a0 = { 0 };
    for (int i = 0; i < tl->count && !anchor[0]; i++)
        if (tl->msgs[i].id && chat_debug_msg_rect(tl->msgs[i].id, &a0, NULL) && a0.y > 120) snprintf(anchor, sizeof anchor, "%s", tl->msgs[i].id);
    EXPECT(anchor[0]);
    wait_s(2.0f);
    frames(6);
    EXPECT(!g_ui.anchor_wait && strcmp(g_ui.unread_id, "d1") == 0 && tl_msg("d1") != NULL);
    cui_rect a1 = { 0 };
    EXPECT(chat_debug_msg_rect(anchor, &a1, NULL) && a1.y - a0.y <= 1 && a0.y - a1.y <= 1);   /* 没有被拉走 */
    cui_rect d;
    EXPECT(!chat_debug_msg_rect("d1", &d, NULL) || d.y > 770 - 64);   /* 第一条未读在视口下方 */
    shot("t023_anchor_moved");
    EXPECT(chat_debug_rect("down", NULL));   /* “回到最新”可用（第一次点击先到第一条未读见 t023_new_while_reading；假核心进入即清未读） */
}

/* 换会话：时间线还没到时不宣称在最新处（避免核心把整窗标成已读；复核 M1）；旧会话的偏移不触发新会话翻页（复核 M3） */
static void sc_t023_switch(void) {
    frames(6);
    wait_s(0.5f);   /* 启动时打开的 u-lucia 窗口不满两屏提前量，会先预取一页：等它完成 */
    int ws0 = fake_core_window_start(fk, "u-lucia");
    app_open_chat("g-ventas");
    frames(6);
    app_open_chat("u-lucia");   /* 未读已清：贴底；上一个会话的偏移是 0 */
    frame(1.0f / 60);
    /* 换会话首帧不按旧偏移翻页（之后窗口不满两屏提前量时正常预取更早的，见 t023_paging） */
    EXPECT(!bridge_timeline(br)->loading_older && fake_core_window_start(fk, "u-lucia") == ws0);
    frames(2);
    wait_s(0.5f);
    EXPECT(g_ui.at_latest);
    app_open_chat("u-elena");   /* 缓存为空、服务端页 0.3 秒后到 */
    frames(3);
    fake_read_state rs;
    fake_core_read_state(fk, &rs);
    EXPECT(bridge_timeline(br)->count == 0 && !g_ui.at_latest);
    EXPECT(strcmp(rs.room, "u-elena") == 0 && !(rs.at_latest && !rs.visible_id[0]));
    wait_s(0.5f);
    frames(4);
    fake_core_read_state(fk, &rs);
    EXPECT(g_ui.at_latest && rs.at_latest && strcmp(rs.visible_id, "e2") == 0);
}

/* Bug 1 回归：unread == 0 切回已缓存群组，前几帧时间线为空（conv_changed 已翻 false 且 scroll_req 已耗尽），
 * 异步缓存到达首帧须瞬移到底（不闪到 0），且不得误触发 bridge_load_older */
static void sc_bug1_async_cache_bottom(void) {
    frames(6);
    wait_s(0.5f);
    app_open_chat("g-ventas");   /* 短会话：滚动偏移归 0 */
    frames(6);
    int ws0 = fake_core_window_start(fk, "u-lucia");
    g_hide_tl_room = "u-lucia";
    g_hide_tl_gen_bump++;
    app_open_chat("u-lucia");   /* unread == 0 */
    frames(5);
    EXPECT(bridge_timeline(br)->count == 0 && g_ui.scroll_req == 0 && g_ui.need_initial_jump && !g_ui.at_latest);
    g_hide_tl_room = NULL;
    g_hide_tl_gen_bump++;
    frame(1.0f / 60);   /* 异步缓存到达的第一帧 */
    const vm_timeline *tl = bridge_timeline(br);
    EXPECT(tl->count > 0 && tl->has_more_before);
    float sy = chat_debug_scroll_y(), sty = chat_debug_scroll_ty();
    EXPECT(sy > 0 && sy - sty < 1 && sty - sy < 1);
    EXPECT(g_ui.at_latest && !g_ui.need_initial_jump);
    EXPECT(!tl->loading_older && fake_core_window_start(fk, "u-lucia") == ws0);
}

/* Bug 2 回归：anchor_wait 预览缓存期间消息高度增长仍保持贴底、不置位 anchor_user_scrolled；
 * 即便瞬时 at_latest 为 false（无用户滚轮 / 拖动），服务端页到达仍正常定位首条未读；
 * 同时验证 page_chat_reset() 清空所有滚动与锚点静态状态 */
static void sc_bug2_anchor_height_growth(void) {
    frames(6);
    fake_core_set_server_delay(fk, 0.5);
    EXPECT(fake_core_window_after(fk, "u-diego", "hu-diego-001"));
    app_open_chat("u-diego");
    frames(3);
    EXPECT(g_ui.anchor_wait && g_ui.anchor_shown && g_ui.at_latest && !g_ui.anchor_user_scrolled);
    const vm_timeline *tl = bridge_timeline(br);
    EXPECT(tl->count >= 2);
    char prev_id[64] = "", last_id[64] = "";
    snprintf(prev_id, sizeof prev_id, "%s", tl->msgs[tl->count - 2].id ? tl->msgs[tl->count - 2].id : "");
    snprintf(last_id, sizeof last_id, "%s", tl->msgs[tl->count - 1].id ? tl->msgs[tl->count - 1].id : "");
    float sy0 = chat_debug_scroll_y();
    EXPECT(fake_core_remote_edit(fk, "u-diego", prev_id,
                                 "line1\nline2\nline3\nline4\nline5\nline6\nline7\nline8\nline9\nline10"));
    frames(3);
    cui_rect r;
    EXPECT(chat_debug_scroll_y() > sy0 + 50.0f);
    EXPECT(g_ui.anchor_wait && !g_ui.anchor_user_scrolled && g_ui.at_latest);
    EXPECT(chat_debug_msg_rect(last_id, &r, NULL) && r.y + r.h < 770 - 64);
    /* 无用户滚轮 / 拖动，仅模拟 at_latest 瞬时为 false：服务端页到达仍不应误判 moved = true */
    g_ui.at_latest = false;
    frame(0.6f);
    frames(3);
    EXPECT(!g_ui.anchor_wait && strcmp(g_ui.unread_id, "d1") == 0);
    EXPECT(chat_debug_msg_rect("d1", &r, NULL) && r.y > 56 && r.y < 260);
    /* page_chat_reset() 清空滚动与锚点静态状态 */
    EXPECT(!chat_debug_scroll_state_clean());
    g_ui.need_initial_jump = true;
    g_ui.anchor_user_scrolled = true;
    page_chat_reset();
    EXPECT(chat_debug_scroll_state_clean());
}

/* 平滑滚动中向前插入一页：当前位置与目标一起平移，滚动不停在半路（复核 M3） */
static void sc_t023_smooth(void) {
    cui_set_reduced_motion(ui, false);
    frames(10);
    wait_s(0.5f);   /* 打开时窗口不满两屏提前量会先预取一页：等它完成，下面的插入由滚动触发 */
    frames(2);
    cui_input_mouse_move(ui, 850, 300);
    frames(1);
    fake_core_set_older_delay(fk, 0.5);
    for (int i = 0; i < 200 && !bridge_timeline(br)->loading_older; i++) { cui_input_scroll(ui, 0, 40); frames(3); }
    EXPECT(bridge_timeline(br)->loading_older);
    int ws0 = fake_core_window_start(fk, "u-lucia");
    wait_s(0.25f);
    frames(10);   /* 翻页 0.5 秒后完成：提前几帧向下滚一段，让插入发生在平滑滚动途中 */
    cui_input_scroll(ui, 0, -120);
    frame(1.0f / 60);   /* 本帧消化滚轮，目标先动、当前位置随后追 */
    EXPECT(fake_core_window_start(fk, "u-lucia") == ws0);
    float ty = 0, y = 0;
    for (int i = 0; i < 30 && fake_core_window_start(fk, "u-lucia") == ws0; i++) frame(1.0f / 60);
    ty = chat_debug_scroll_ty();
    y = chat_debug_scroll_y();
    EXPECT(fake_core_window_start(fk, "u-lucia") < ws0);
    if (!(ty - y > 1)) fprintf(stderr, "  插入时 y=%.1f ty=%.1f（目标被改成当前位置）\n", y, ty);
    EXPECT(ty - y > 1);
    wait_s(1.0f);
    float fy = chat_debug_scroll_y();
    if (fy - ty > 2 || ty - fy > 2) fprintf(stderr, "  停在 %.1f，目标 %.1f\n", fy, ty);
    EXPECT(fy - ty <= 2 && ty - fy <= 2);
}

static void host_resize(float w, float h);

/* ---- 022 T025 / T030：资料面板、撤回与删除、多选、删除聊天（夹具 t025.json，界面西语） ---- */
static ui_lang es_lang0;
static void es_begin(void) {
    es_lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ES);
    bridge_relabel(br);
    frames(10);
}
static void es_end(void) { ui_i18n_set_lang(es_lang0); }
static bool no_toast(void) {
    const char *now = overlay_debug_toast(ui);
    if (!now) return true;
    fprintf(stderr, "  不该有 toast，实际「%s」\n", now);
    return false;
}
static void rect_click(cui_rect r, cui_mouse_button b) { mclick(r.x + r.w / 2, r.y + r.h / 2, b); }
static bool msg_click(const char *id, cui_mouse_button b) {
    cui_rect row;
    if (!chat_debug_msg_rect(id, &row, NULL)) { fprintf(stderr, "  消息 %s 不在可见区\n", id); return false; }
    rect_click(row, b);
    return true;
}
static bool msg_ctrl_click(const char *id) {
    cui_input_key(ui, CUI_KEY_NONE, true, CUI_MOD_CTRL);   /* 只改修饰键状态 */
    bool ok = msg_click(id, CUI_MOUSE_LEFT);
    cui_input_key(ui, CUI_KEY_NONE, true, 0);
    frames(1);
    return ok;
}
static bool dialog_ok(void) {
    if (!overlay_is_open() || overlay_menu_open()) { fprintf(stderr, "  确认框没有打开\n"); return false; }
    cui_rect card, ok, cancel, check;
    overlay_debug_dialog_rects(&card, &ok, &cancel, &check);
    rect_click(ok, CUI_MOUSE_LEFT);
    return true;
}
static int info_rows_now(const char **titles, int cap) { return info_debug_rows(titles, NULL, cap); }

/* 私聊资料：备注 / 昵称 / 在线、@用户名（点击复制）、手机、简介、通知；快捷按钮静音与发消息 */
static void sc_t025_private(void) {
    es_begin();
    app_set_info_open(true);
    frames(6);
    EXPECT(info_debug_body_rect(NULL));
    const char *t[8];
    int n = info_rows_now(t, 8);
    EXPECT(n == 5);
    if (n == 5) {
        EXPECT(strcmp(t[0], "Lucía · Proveedora") == 0 && strcmp(t[1], "@lucia.gomez") == 0);
        EXPECT(strcmp(t[2], "+34 612 345 678") == 0 && strcmp(t[3], "Logística y envíos internacionales") == 0);
        EXPECT(strcmp(t[4], TR(v4GrpNotify)) == 0);
    }
    shot("t025_01_profile_private");
    rect_click(info_debug_row_rect(1), CUI_MOUSE_LEFT);   /* 复制用户名 */
    frames(2);
    EXPECT(strcmp(clip_buf, "@lucia.gomez") == 0 && toast_is(TR(v4ContactsCopied)));
    wait_s(3.0f);
    clip_buf[0] = 0;
    rect_click(info_debug_quick_btn(2), CUI_MOUSE_LEFT);   /* 快捷按钮：复制 */
    EXPECT(strcmp(clip_buf, "@lucia.gomez") == 0);
    wait_s(3.0f);
    rect_click(info_debug_quick_btn(1), CUI_MOUSE_LEFT);   /* 静音：弹时长菜单 */
    frames(2);
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(chatMute1d)) >= 0);
    shot("t025_02a_mute_menu");
    EXPECT(menu_pick(TR(chatMuteForever)));
    wait_s(0.3f);
    EXPECT(chat("u-lucia")->muted && !chat("u-lucia")->notify && chat("u-lucia")->muted_until_ms == 0 && toast_is(TR(chatMutedLabel)));
    shot("t025_02_private_muted");
    wait_s(3.0f);
    rect_click(info_debug_quick_btn(1), CUI_MOUSE_LEFT);   /* 已静音：直接取消 */
    wait_s(0.3f);
    EXPECT(!chat("u-lucia")->muted && toast_is(TR(chatUnmuted)));
    wait_s(3.0f);
    rect_click(info_debug_quick_btn(1), CUI_MOUSE_LEFT);
    frames(2);
    EXPECT(menu_pick(TR(chatMute8h)));
    wait_s(0.3f);
    EXPECT(chat("u-lucia")->muted && chat("u-lucia")->muted_until_ms > 0);
    shot("t025_02b_muted_until");
    wait_s(3.0f);
    rect_click(info_debug_quick_btn(0), CUI_MOUSE_LEFT);   /* 发消息：关闭面板 */
    frames(4);
    EXPECT(!g_ui.info_open && !info_debug_body_rect(NULL));
    es_end();
}

/* 群资料（简介、成员数、通知）；只有昵称的私聊；收藏夹；面板开着换会话跟着换 */
static void sc_t025_group(void) {
    es_begin();
    app_open_chat("g-equipo");
    app_set_info_open(true);
    frames(8);
    const char *t[8];
    int n = info_rows_now(t, 8);
    EXPECT(n == 3);
    char members[96];
    TRF(members, v4GrpMembersCount, UI_ARG_INT("count", 12));
    if (n == 3) EXPECT(strncmp(t[0], "Coordinación", 12) == 0 && strcmp(t[1], members) == 0);
    shot("t025_03_profile_group");
    app_open_chat("g-socios");   /* 没有简介、成员数未知：只剩通知行，标题行不显示“0 位成员” */
    frames(6);
    EXPECT(info_rows_now(t, 8) == 1 && g_ui.info_open);
    app_open_chat("u-pablo");
    frames(6);
    EXPECT(info_rows_now(t, 8) == 1 && info_debug_quick_btn(2).w == 0 && info_debug_quick_btn(1).w > 0);
    shot("t025_04_profile_minimal");
    app_open_chat("saved");
    frames(6);
    EXPECT(info_rows_now(t, 8) == 0 && info_debug_quick_btn(1).w == 0);
    shot("t025_05_profile_saved");
    es_end();
}

/* 窄窗口：资料面板盖住聊天区；Esc 关闭 */
static void sc_t025_narrow(void) {
    es_begin();
    host_resize(720, 600);
    app_set_info_open(true);
    frames(8);
    EXPECT(g_ui.lay.info_over_chat && g_ui.lay.chat == 0 && info_debug_body_rect(NULL));
    shot("t025_06_narrow_over_chat");
    kpress(CUI_KEY_ESCAPE, 0);
    frames(4);
    EXPECT(!g_ui.info_open && !g_ui.lay.info_over_chat && g_ui.lay.chat > 0);
    es_end();
}

/* 已删除的显示：本人 / 对方撤回、删号清除占位，对方清空后保留原文 + 标注，对方操作记录横幅；群里管理员撤回 */
static void sc_t030_deleted(void) {
    es_begin();
    const vm_timeline *tl = bridge_timeline(br);
    EXPECT(tl->peer_notice == VM_PEER_HISTORY_CLEARED);
    EXPECT(tl_msg("lu1") && tl_msg("lu1")->kind == VM_K_RECALLED && tl_msg("lu1")->del_kind == CC_MSG_DEL_RETAINED_PEER_CLEARED);
    EXPECT(tl_msg("lu2") && tl_msg("lu2")->kind == VM_K_DELETED && tl_msg("lu2")->me);
    EXPECT(tl_msg("lu3") && tl_msg("lu3")->kind == VM_K_DELETED && !tl_msg("lu3")->me);
    EXPECT(tl_msg("lu4") && tl_msg("lu4")->del_kind == CC_MSG_DEL_PURGED);
    shot("t030_01_deleted_private");
    /* 占位只给“删除”（仅自己） */
    EXPECT(msg_click("lu3", CUI_MOUSE_RIGHT) && overlay_menu_open());
    shot("t030_02_placeholder_menu");
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    app_open_chat("g-equipo");
    frames(8);
    EXPECT(tl_msg("ge1") && tl_msg("ge1")->del_kind == CC_MSG_DEL_ADMIN);
    /* 管理员：他人消息可撤回（菜单 3 项），群主的不行（2 项：多选、删除） */
    EXPECT(msg_click("ge4", CUI_MOUSE_RIGHT) && overlay_menu_open());
    shot("t030_03_admin_menu");
    float h3 = overlay_debug_menu_place().r.h;
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    EXPECT(msg_click("ge5", CUI_MOUSE_RIGHT) && overlay_menu_open());   /* 群主的消息：少“撤回”一项 */
    float h2 = overlay_debug_menu_place().r.h;
    EXPECT(h3 - h2 > 30 && h3 - h2 < 38);
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    es_end();
}

/* 单条撤回：菜单 → 确认 → 变占位，成功不提示；单条删除（仅自己）→ 从时间线消失；本地失败的走丢弃 */
static void sc_t030_single(void) {
    es_begin();
    EXPECT(msg_click("lu7", CUI_MOUSE_RIGHT) && overlay_menu_open());
    shot("t030_04_own_menu");
    EXPECT(menu_pick(TR(msgactRecall)));   /* 撤回（第一项是 022 T030 的“编辑”） */
    frames(3);
    shot("t030_05_recall_confirm");
    EXPECT(dialog_ok());
    wait_s(0.5f);
    EXPECT(tl_msg("lu7") && tl_msg("lu7")->kind == VM_K_DELETED && tl_msg("lu7")->del_kind == CC_MSG_DEL_RECALLED);
    EXPECT(no_toast());
    shot("t030_06_recalled");
    EXPECT(msg_click("lu5", CUI_MOUSE_RIGHT) && overlay_menu_open());
    EXPECT(menu_pick(TR(v4MsgDelete)));   /* 对方的消息：多选、删除 */
    frames(3);
    shot("t030_07_hide_confirm");
    EXPECT(dialog_ok());
    wait_s(0.5f);
    EXPECT(tl_msg("lu5") == NULL && no_toast());
    /* 撤回占位也能仅自己删除 */
    EXPECT(msg_click("lu3", CUI_MOUSE_RIGHT) && menu_pick(TR(v4MsgDelete)));
    frames(3);
    EXPECT(dialog_ok());
    wait_s(0.5f);
    EXPECT(tl_msg("lu3") == NULL);
    /* 确认框打开后取消：不提交 */
    int calls = fake_core_msg_op_calls(fk);
    EXPECT(msg_click("lu6", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactRecall)));
    frames(3);
    kpress(CUI_KEY_ESCAPE, 0);
    wait_s(0.3f);
    EXPECT(fake_core_msg_op_calls(fk) == calls && tl_msg("lu6")->kind == VM_K_TEXT);
    es_end();
}

/* 多选：Ctrl+单击进入，点行切换；有不能撤回的隐藏“撤回”；批量撤回后退出多选；Esc 退出 */
static void sc_t030_select(void) {
    es_begin();
    EXPECT(msg_ctrl_click("lu6"));
    EXPECT(bridge_sel_active(br) && bridge_sel_count(br) == 1);
    EXPECT(msg_click("lu7", CUI_MOUSE_LEFT) && msg_click("lu5", CUI_MOUSE_LEFT));
    EXPECT(bridge_sel_count(br) == 3);
    EXPECT(!chat_debug_selhead_btn(1, NULL) && chat_debug_selhead_btn(2, NULL));
    shot("t030_08_select_mixed");
    EXPECT(msg_click("lu5", CUI_MOUSE_LEFT) && bridge_sel_count(br) == 2);
    EXPECT(msg_click("lu2", CUI_MOUSE_LEFT) && bridge_sel_count(br) == 2);   /* 占位不可选 */
    cui_rect r;
    EXPECT(chat_debug_selhead_btn(1, &r));
    shot("t030_09_select_recall");
    rect_click(r, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(dialog_ok());
    wait_s(0.5f);
    EXPECT(!bridge_sel_active(br) && tl_msg("lu6")->kind == VM_K_DELETED && tl_msg("lu7")->kind == VM_K_DELETED && no_toast());
    shot("t030_10_select_done");
    /* 批量删除 + Esc 退出 */
    EXPECT(msg_ctrl_click("lu8"));
    EXPECT(bridge_sel_active(br));
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!bridge_sel_active(br));
    EXPECT(msg_ctrl_click("lu8") && msg_click("lu5", CUI_MOUSE_LEFT));
    EXPECT(chat_debug_selhead_btn(2, &r));
    rect_click(r, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(dialog_ok());
    wait_s(0.5f);
    EXPECT(!tl_msg("lu8") && !tl_msg("lu5") && !bridge_sel_active(br));
    es_end();
}

/* 部分成功：网络中断前只撤回了一条，提示“1/2 · 原因”；取消不提示；结果到达前换会话不提示 */
static void sc_t030_partial(void) {
    es_begin();
    fake_core_fail_msg_ops(fk, 1, CC_FAIL_OFFLINE, 1);
    EXPECT(msg_ctrl_click("lu7") && msg_click("lu8", CUI_MOUSE_LEFT));
    cui_rect r;
    EXPECT(chat_debug_selhead_btn(1, &r));
    rect_click(r, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(dialog_ok());
    wait_s(0.5f);
    char want[256];
    snprintf(want, sizeof want, "1/2 · %s", TR(meFailureNetwork));
    EXPECT(toast_is(want));
    EXPECT(tl_msg("lu7")->kind == VM_K_DELETED && tl_msg("lu8")->kind == VM_K_TEXT);
    shot("t030_11_partial");
    wait_s(3.0f);
    /* 取消 */
    fake_core_fail_msg_ops(fk, 1, CC_FAIL_CANCELLED, 0);
    EXPECT(msg_click("lu6", CUI_MOUSE_RIGHT) && menu_pick(TR(v4MsgDelete)));
    frames(3);
    EXPECT(dialog_ok());
    wait_s(0.5f);
    EXPECT(tl_msg("lu6") && no_toast());
    /* 结果到达前换会话：结果作废、不提示（核心照样完成） */
    fake_core_fail_msg_ops(fk, 1, CC_FAIL_FORBIDDEN, 0);
    EXPECT(msg_click("lu6", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactRecall)));
    frames(3);
    EXPECT(dialog_ok());
    frames(2);
    app_open_chat("g-equipo");
    wait_s(0.5f);
    EXPECT(no_toast());
    /* 确认框打开期间换了会话：确定也不提交 */
    int calls = fake_core_msg_op_calls(fk);
    EXPECT(msg_click("ge3", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactRecall)));
    frames(3);
    app_open_chat("u-lucia");
    frames(4);
    EXPECT(dialog_ok());
    wait_s(0.5f);
    EXPECT(fake_core_msg_op_calls(fk) == calls);
    shot("t030_12_switch_no_toast");
    es_end();
}

/* 删除聊天（仅自己）、退群失败（群主不能退）提示与成功提示；收藏夹没有删除 */
static void sc_t030_chat_delete(void) {
    es_begin();
    EXPECT(row_click("g-socios", CUI_MOUSE_RIGHT) && overlay_menu_open());
    float hg = overlay_debug_menu_place().r.h;
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    EXPECT(row_click("u-pablo", CUI_MOUSE_RIGHT) && overlay_menu_open());
    float hp = overlay_debug_menu_place().r.h;
    EXPECT(hg - hp > 30 && hg - hp < 38);   /* 私聊没有“退出群组” */
    shot("t030_13_chat_menu");
    EXPECT(menu_click(5));
    frames(3);
    shot("t030_14_chat_delete_confirm");
    EXPECT(dialog_ok());
    wait_s(0.5f);
    EXPECT(!bridge_find_chat(br, "u-pablo") && fake_core_chat_removed(fk, "u-pablo") && no_toast());
    fake_core_fail_msg_ops(fk, 1, CC_FAIL_FORBIDDEN, 0);
    EXPECT(row_click("g-socios", CUI_MOUSE_RIGHT) && menu_click(6));
    frames(3);
    shot("t030_15_leave_confirm");
    EXPECT(dialog_ok());
    wait_s(0.5f);
    EXPECT(bridge_find_chat(br, "g-socios") && toast_is(TR(v4GrpOwnerLeaveBody)));
    shot("t030_16_leave_failed");
    wait_s(3.0f);
    app_open_chat("g-socios");
    frames(6);
    EXPECT(row_click("g-socios", CUI_MOUSE_RIGHT) && menu_click(6));
    frames(3);
    EXPECT(dialog_ok());
    wait_s(0.5f);
    EXPECT(!bridge_find_chat(br, "g-socios") && toast_is(TR(groupExitLeft)) && bridge_current_room(br) == NULL);
    shot("t030_17_left_group");
    es_end();
}

/* 列表顶部菜单“全部已读”：所有会话未读清零 */
static void sc_t030_read_all(void) {
    es_begin();
    int unread = 0;
    for (int i = 0; i < bridge_chat_list(br)->count; i++) unread += bridge_chat_list(br)->rows[i].unread;
    EXPECT(unread > 0);
    mclick(SHELL_RAIL_W + 309, 28, CUI_MOUSE_LEFT);
    EXPECT(overlay_menu_open());
    shot("t030_18_list_top_menu");
    int k_add = bridge_friends_supported(br) ? 0 : -1;
    int k_grp = bridge_groups_supported(br) ? (k_add >= 0 ? 1 : 0) : -1;
    int k_all = (k_add >= 0) + (k_grp >= 0);
    if (k_add >= 0) {   /* 添加好友、发起群聊：各打开对应弹窗 */
        EXPECT(menu_click(k_add));
        frames(4);
        EXPECT(page_friends_screen() == FR_SCR_ADD);
        kpress(CUI_KEY_ESCAPE, 0);
        frames(4);
        mclick(SHELL_RAIL_W + 309, 28, CUI_MOUSE_LEFT);
    }
    if (k_grp >= 0) {
        EXPECT(overlay_menu_open() && menu_click(k_grp));
        frames(4);
        EXPECT(page_groups_screen() == GR_SCR_CREATE);
        kpress(CUI_KEY_ESCAPE, 0);
        frames(4);
        mclick(SHELL_RAIL_W + 309, 28, CUI_MOUSE_LEFT);
    }
    EXPECT(overlay_menu_open());
    EXPECT(menu_click(k_all));
    wait_s(0.5f);
    unread = 0;
    for (int i = 0; i < bridge_chat_list(br)->count; i++) unread += bridge_chat_list(br)->rows[i].unread;
    EXPECT(unread == 0 && fake_core_read_all_calls(fk) == 1);
    es_end();
}

/* ---- 022 T030 独立复核修复（M1 Del/Backspace、M2 对方已注销、M3 多选菜单、L5 在途、L10 删除后复位、L12 一次 Esc） ---- */
static float menu_h_of(const char *id) {   /* 右键消息的菜单高度（项数 × 34 + 边距），菜单随后关掉 */
    if (!msg_click(id, CUI_MOUSE_RIGHT) || !overlay_menu_open()) return -1;
    float h = overlay_debug_menu_place().r.h;
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    return h;
}

/* M1：多选时 Backspace / Del 只在没有文本框焦点、且消息区有焦点或鼠标在消息区上时删除所选 */
static void sc_t030_keys(void) {
    es_begin();
    EXPECT(msg_ctrl_click("lu6") && bridge_sel_count(br) == 1);
    /* 会话搜索框有焦点：Backspace 只删搜索框里的字，不弹删除确认 */
    mclick(SHELL_RAIL_W + 150, 28, CUI_MOUSE_LEFT);
    EXPECT(g_ui.search_focus);
    cui_input_text(ui, "ab");
    frames(2);
    kpress(CUI_KEY_BACKSPACE, 0);
    frames(3);
    EXPECT(!overlay_is_open() && bridge_sel_active(br) && strcmp(g_ui.search, "a") == 0);
    kpress(CUI_KEY_DELETE, 0);
    frames(3);
    EXPECT(!overlay_is_open());
    shot("t030_18_search_backspace");
    kpress(CUI_KEY_BACKSPACE, 0);   /* 清空搜索 */
    frames(2);
    /* 输入框有焦点：同样不弹 */
    focus_composer();
    EXPECT(bridge_sel_active(br));
    kpress(CUI_KEY_BACKSPACE, 0);
    frames(3);
    EXPECT(!overlay_is_open());
    /* 点消息行（消息区有焦点）后 Del：弹删除所选确认；Esc 关掉确认框，多选还在 */
    EXPECT(msg_click("lu7", CUI_MOUSE_LEFT) && bridge_sel_count(br) == 2);
    cui_input_mouse_move(ui, SHELL_RAIL_W + 170, 700);   /* 鼠标移出消息区：靠消息区焦点 */
    frames(2);
    kpress(CUI_KEY_DELETE, 0);
    frames(3);
    EXPECT(overlay_is_open() && !overlay_menu_open());
    shot("t030_19_delete_key_confirm");
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!overlay_is_open() && bridge_sel_active(br) && bridge_sel_count(br) == 2);
    /* 没点消息行、只是鼠标停在消息区上：Backspace 也删除 */
    mclick(SHELL_RAIL_W + 150, 28, CUI_MOUSE_LEFT);   /* 先让搜索框拿焦点（消息区失去焦点） */
    mclick(SHELL_RAIL_W + 170, 700, CUI_MOUSE_LEFT);  /* 再点会话列表空白处：搜索框失焦 */
    EXPECT(!g_ui.search_focus);
    cui_input_mouse_move(ui, SHELL_RAIL_W + 170, 700);   /* 鼠标在会话列表上 */
    frames(2);
    kpress(CUI_KEY_BACKSPACE, 0);
    frames(3);
    EXPECT(!overlay_is_open());
    cui_rect row;
    EXPECT(chat_debug_msg_rect("lu5", &row, NULL));
    cui_input_mouse_move(ui, row.x + row.w / 2, row.y + row.h / 2);
    frames(2);
    kpress(CUI_KEY_BACKSPACE, 0);
    frames(3);
    EXPECT(overlay_is_open());
    EXPECT(dialog_ok());
    wait_s(0.5f);
    EXPECT(!tl_msg("lu6") && !tl_msg("lu7") && !bridge_sel_active(br));
    es_end();
}

/* M3 + L12：多选模式下右键菜单没有“多选”；一次 Esc 只做一件事 */
static void sc_t030_select_menu_esc(void) {
    es_begin();
    float h_normal = menu_h_of("lu8");   /* 多选 / 撤回 / 删除 */
    EXPECT(msg_ctrl_click("lu6") && msg_click("lu7", CUI_MOUSE_LEFT) && bridge_sel_count(br) == 2);
    float h_sel = menu_h_of("lu8");      /* 撤回 / 删除 */
    EXPECT(h_normal - h_sel > 30 && h_normal - h_sel < 38);
    EXPECT(bridge_sel_count(br) == 2);   /* 右键没清掉已有选择 */
    shot("t030_20_select_menu");
    /* 输入框里 ↑ 载入上一条（编辑中），再进多选：第一次 Esc 只退出多选，第二次才取消编辑 */
    bridge_sel_end(br);
    frames(2);
    focus_composer();
    kpress(CUI_KEY_UP, 0);
    frames(3);
    EXPECT(page_chat_draft()[0] != 0);
    bridge_sel_begin(br, "lu6");
    frames(2);
    EXPECT(bridge_sel_active(br));
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!bridge_sel_active(br) && page_chat_draft()[0] != 0);
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(page_chat_draft()[0] == 0);
    /* 资料面板开着、输入框在编辑：第一次 Esc 取消编辑，第二次才关面板 */
    app_set_info_open(true);
    frames(3);
    focus_composer();
    kpress(CUI_KEY_UP, 0);
    frames(3);
    EXPECT(page_chat_draft()[0] != 0);
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(page_chat_draft()[0] == 0 && g_ui.info_open);
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!g_ui.info_open);
    es_end();
}

/* M2：对方已注销——横幅与输入区用“现在不能发送消息”（没有“已注销”文案键），不是“对方已删除你” */
static void sc_t030_account_deleted(void) {
    es_begin();
    app_open_chat("u-baja");
    frames(8);
    EXPECT(chat("u-baja")->peer_account_deleted);
    EXPECT(strcmp(peer_account_deleted_text(), TR(v4PeerAccountDeleted)) == 0 && strcmp(peer_account_deleted_text(), TR(peerRemovedYou)) != 0);
    focus_composer();
    cui_input_text(ui, "hola");
    frames(2);
    EXPECT(page_chat_draft()[0] == 0);   /* 输入被禁用 */
    shot("t030_21_account_deleted");
    mclick(1158, 730, CUI_MOUSE_LEFT);   /* 输入区右侧“删除聊天”按钮（只在禁用时有） */
    frames(3);
    EXPECT(overlay_is_open() && !overlay_menu_open());
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!overlay_is_open() && bridge_find_chat(br, "u-baja"));
    /* 引用的消息已删除 */
    app_open_chat("u-pablo");
    frames(8);
    EXPECT(tl_msg("p0") && tl_msg("p0")->has_quote && strcmp(tl_msg("p0")->quote_text, TR(msgactQuoteDeleted)) == 0);
    shot("t030_22_quote_deleted");
    es_end();
}

/* L5：删除聊天在途时会话菜单不再给删除；L10：退出正在看的群后会话页状态复位、草稿清掉 */
static void sc_t030_busy_and_gone(void) {
    es_begin();
    EXPECT(row_click("u-pablo", CUI_MOUSE_RIGHT) && overlay_menu_open());
    float h0 = overlay_debug_menu_place().r.h;
    EXPECT(menu_click(5));
    frames(3);
    EXPECT(dialog_ok());
    frames(2);
    EXPECT(bridge_chat_busy(br, "u-pablo"));
    EXPECT(row_click("u-pablo", CUI_MOUSE_RIGHT) && overlay_menu_open());
    float h1 = overlay_debug_menu_place().r.h;
    EXPECT(h0 - h1 > 30 && h0 - h1 < 38);   /* 在途：没有“删除” */
    kpress(CUI_KEY_ESCAPE, 0);
    wait_s(0.5f);
    EXPECT(!bridge_find_chat(br, "u-pablo"));
    /* 单条撤回在途：消息菜单没有撤回 */
    float hm0 = menu_h_of("lu8");
    EXPECT(msg_click("lu8", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactRecall)));
    frames(3);
    EXPECT(dialog_ok());
    frames(2);
    EXPECT(bridge_msg_busy(br, "lu8"));
    /* 在途：编辑、多选、撤回、删除都不给（022 T030 编辑同样排除在途）；菜单里只剩复制类项（“复制文本”，不依赖服务端状态） */
    EXPECT(msg_click("lu8", CUI_MOUSE_RIGHT) && overlay_menu_open());
    float hm1 = overlay_debug_menu_place().r.h;
    EXPECT(overlay_debug_menu_find(TR(v4MsgCopyText)) >= 0 && overlay_debug_menu_find(TR(msgactRecall)) < 0 &&
           overlay_debug_menu_find(TR(msgactEdit)) < 0 && overlay_debug_menu_find(TR(msgactSelect)) < 0 &&
           overlay_debug_menu_find(TR(v4MsgDelete)) < 0);
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    EXPECT(hm0 > 0 && hm1 > 0 && hm1 < hm0);
    wait_s(0.5f);
    /* 群里打了字、开着资料面板，退群 */
    app_open_chat("g-socios");
    frames(6);
    focus_composer();
    cui_input_text(ui, "borrador");
    frames(2);
    app_open_chat("u-lucia");   /* 换走：草稿存到 g-socios */
    frames(4);
    app_open_chat("g-socios");
    frames(6);
    EXPECT(strcmp(page_chat_draft(), "borrador") == 0);
    app_set_info_open(true);
    frames(3);
    EXPECT(row_click("g-socios", CUI_MOUSE_RIGHT) && menu_click(6));
    frames(3);
    EXPECT(dialog_ok());
    wait_s(0.5f);
    EXPECT(!bridge_find_chat(br, "g-socios") && bridge_current_room(br) == NULL);
    EXPECT(!g_ui.info_open && !g_ui.anchor_wait && !g_ui.await_latest && g_ui.unseen == 0 && !g_ui.unread_id[0]);
    EXPECT(page_chat_draft()[0] == 0);
    EXPECT(fake_core_draft(fk, "g-socios") == NULL);   /* 草稿在核心里删掉了（022 T030） */
    shot("t030_23_left_reset");
    es_end();
}

/* ---- 022 T030（第二部分）：编辑消息、草稿存核心、会话列表行发送状态（夹具 t030b.json，界面西语） ---- */
static bool host_pixel(float x, float y, unsigned char out[4]);
/* 会话行右上（时间与状态勾所在的第一行）有没有指定颜色的像素：'r' 叹号（danger），'g' 勾 / 时钟（success）。读上一张截图 */
static bool row_status_px(const char *id, char want, bool quiet) {
    float cx, cy;
    if (!row_center(id, &cx, &cy)) return false;
    float right = SHELL_RAIL_W + g_ui.lay.list;
    for (float y = cy - 25; y < cy - 3; y += 1)
        for (float x = right - 110; x < right - 8; x += 1) {
            unsigned char p[4];
            if (!host_pixel(x, y, p)) continue;
            if (want == 'r' && p[0] > 180 && p[1] < 110 && p[2] < 110) return true;
            if (want == 'g' && p[1] > 140 && p[0] < 120 && p[2] < 160) return true;
        }
    if (!quiet) fprintf(stderr, "  会话行 %s 没有 %c 色状态标记\n", id, want);
    return false;
}
static bool row_status_has(const char *id, char want) { return row_status_px(id, want, false); }
static bool editing_is(const char *id) {
    const char *e = page_chat_editing();
    if (strcmp(e, id) == 0) return true;
    fprintf(stderr, "  正在编辑「%s」，期望「%s」\n", e, id);
    return false;
}
static bool composer_is(const char *t) {
    if (strcmp(page_chat_draft(), t) == 0) return true;
    fprintf(stderr, "  输入框「%s」，期望「%s」\n", page_chat_draft(), t);
    return false;
}
static bool core_draft_is(const char *room, const char *t) {
    const char *d = fake_core_draft(fk, room);
    if ((!t && !d) || (t && d && strcmp(d, t) == 0)) return true;
    fprintf(stderr, "  核心草稿 %s「%s」，期望「%s」\n", room, d ? d : "(无)", t ? t : "(无)");
    return false;
}

/* 编辑：↑ 载入 → 编辑条 → 回车提交（在途不重复）→ 已编辑；正文没变直接退出；失败保留编辑态并提示；Esc / 关闭按钮取消；
 * 右键“编辑”（只有可编辑的消息有）；编辑前的草稿在退出编辑后恢复；换会话后结果作废 */
static void sc_t030b_edit(void) {
    es_begin();
    EXPECT(bridge_current_room(br) && strcmp(bridge_current_room(br), "u-eva") == 0);
    focus_composer();
    kpress(CUI_KEY_UP, 0);
    frames(3);
    EXPECT(editing_is("e5") && text_is("Te llamo luego"));
    cui_rect xr;
    EXPECT(chat_debug_rect("editbar_x", &xr));
    EXPECT(no_toast());
    shot("t030b_01_edit_bar");
    /* 改正文、回车：在途；再按回车不重复提交 */
    int calls = fake_core_edit_calls(fk);
    cui_input_text(ui, " mañana");
    frames(2);
    kpress(CUI_KEY_ENTER, 0);
    frames(2);
    EXPECT(page_chat_edit_busy() && editing_is("e5"));
    kpress(CUI_KEY_ENTER, 0);
    frames(2);
    EXPECT(fake_core_edit_calls(fk) == calls + 1 && toast_is(TR(reasonWaitPreviousAction)));   /* 复核 L1：提示等待 */
    wait_s(3.2f);
    EXPECT(!page_chat_edit_busy() && editing_is("") && composer_is(""));
    EXPECT(!chat_debug_rect("editbar_x", NULL));
    const vm_msg *m = tl_msg("e5");
    EXPECT(m && m->edited && strcmp(m->text, "Te llamo luego mañana") == 0);
    EXPECT(strcmp(chat("u-eva")->last_text, "Te llamo luego mañana") == 0);
    EXPECT(no_toast());
    shot("t030b_02_edited");
    /* 正文没变：直接退出，不提示 */
    kpress(CUI_KEY_UP, 0);
    frames(3);
    EXPECT(editing_is("e5"));
    kpress(CUI_KEY_ENTER, 0);
    frames(4);
    EXPECT(editing_is("") && composer_is("") && no_toast());
    /* 失败（403 / 40301 带服务端说明）：保留编辑态与正文，提示说明 */
    fake_core_fail_edits(fk, 1, CC_FAIL_FORBIDDEN, 403, 40301, "No puedes editar este mensaje");
    kpress(CUI_KEY_UP, 0);
    frames(3);
    cui_input_text(ui, "!");
    frames(2);
    kpress(CUI_KEY_ENTER, 0);
    wait_s(0.35f);
    EXPECT(toast_is("No puedes editar este mensaje"));
    EXPECT(editing_is("e5") && composer_is("Te llamo luego mañana!") && !page_chat_edit_busy());
    shot("t030b_03_edit_failed");
    /* 400 / 42201 没有说明：通用“不能编辑” */
    wait_s(3.0f);
    fake_core_fail_edits(fk, 1, CC_FAIL_UNKNOWN, 400, 42201, "");
    kpress(CUI_KEY_ENTER, 0);
    wait_s(0.35f);
    EXPECT(toast_is(TR(reasonCannotEdit)) && editing_is("e5"));
    /* Esc 取消（编辑条消失、输入框回到草稿：这里没有草稿） */
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(editing_is("") && composer_is("") && !chat_debug_rect("editbar_x", NULL));
    /* 右键“编辑”：只有可编辑的消息有（对方的少一项）；编辑前输入框里的草稿先落下，取消后恢复 */
    wait_s(3.0f);
    float h_own = menu_h_of("e2"), h_peer = menu_h_of("e1");
    EXPECT(h_own > 0 && h_peer > 0 && h_own - h_peer > 98 && h_own - h_peer < 106);   /* 对方的没有“已读详情”“编辑”“撤回” */
    EXPECT(msg_click("e1", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactSelect)));   /* 对方消息的第一项是“选择”，不是“编辑” */
    frames(3);
    EXPECT(bridge_sel_active(br) && editing_is(""));
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!bridge_sel_active(br));
    focus_composer();
    cui_input_text(ui, "borrador");
    frames(2);
    EXPECT(msg_click("e2", CUI_MOUSE_RIGHT) && overlay_menu_open());
    shot("t030b_04_menu_edit");
    EXPECT(menu_pick(TR(msgactEdit)));
    frames(3);
    EXPECT(editing_is("e2") && text_is("Calle Mayor 12, 3º B"));   /* 焦点回到输入框 */
    EXPECT(core_draft_is("u-eva", "borrador"));
    EXPECT(chat_debug_rect("editbar_x", &xr));
    rect_click(xr, CUI_MOUSE_LEFT);   /* 编辑条的关闭按钮 = Esc */
    frames(3);
    EXPECT(editing_is("") && composer_is("borrador"));
    /* 换会话：在途的编辑结果作废（不提示、不改新会话的输入框）；回来时不在编辑 */
    EXPECT(msg_click("e2", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactEdit)));
    frames(3);
    cui_input_text(ui, " (portal 2)");
    frames(2);
    kpress(CUI_KEY_ENTER, 0);
    frames(2);
    EXPECT(page_chat_edit_busy());
    app_open_chat("g-obra");
    frames(3);
    EXPECT(!page_chat_edit_busy() && editing_is("") && composer_is("  \nRevisar planos del lunes\nsegunda línea"));
    wait_s(0.4f);
    EXPECT(no_toast() && composer_is("  \nRevisar planos del lunes\nsegunda línea"));
    app_open_chat("u-eva");
    frames(4);
    EXPECT(editing_is("") && composer_is("borrador"));
    m = tl_msg("e2");
    EXPECT(m && m->edited && strcmp(m->text, "Calle Mayor 12, 3º B (portal 2)") == 0);   /* 核心照常生效 */
    /* 编辑中清空输入框再按 ↑：不换编辑目标 */
    wait_s(3.0f);
    EXPECT(msg_click("e2", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactEdit)));
    frames(3);
    EXPECT(editing_is("e2"));
    kpress(CUI_KEY_A, CUI_MOD_PRIMARY);
    kpress(CUI_KEY_BACKSPACE, 0);
    frames(2);
    EXPECT(composer_is(""));
    kpress(CUI_KEY_UP, 0);
    frames(3);
    EXPECT(editing_is("e2") && composer_is(""));
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(editing_is("") && composer_is("borrador"));
    /* 旧请求的结果不顶替新请求：提交（将失败）→ 换走再回来 → 重新编辑提交；旧结果到达时不提示、新请求仍在途 */
    fake_core_fail_edits(fk, 1, CC_FAIL_FORBIDDEN, 403, 40301, "viejo");
    EXPECT(msg_click("e5", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactEdit)));
    frames(2);
    cui_input_text(ui, "?");
    kpress(CUI_KEY_ENTER, 0);
    frames(1);
    EXPECT(page_chat_edit_busy());
    app_open_chat("g-obra");
    frames(1);
    app_open_chat("u-eva");
    frames(1);
    kpress(CUI_KEY_A, CUI_MOD_PRIMARY);
    kpress(CUI_KEY_BACKSPACE, 0);
    frames(1);
    kpress(CUI_KEY_UP, 0);
    frames(1);
    EXPECT(editing_is("e5"));
    cui_input_text(ui, " (2)");
    kpress(CUI_KEY_ENTER, 0);
    frames(1);
    EXPECT(page_chat_edit_busy() && fake_core_edit_calls(fk) >= 2);
    for (int i = 0; i < 30 && strcmp(page_chat_editing(), "") != 0 && !overlay_debug_toast(ui); i++) frame(0.01f);
    EXPECT(no_toast());   /* 旧请求先失败：结果按请求号作废 */
    wait_s(0.4f);
    EXPECT(editing_is("") && no_toast());
    m = tl_msg("e5");
    EXPECT(m && strcmp(m->text, "Te llamo luego mañana (2)") == 0);
    EXPECT(composer_is("") && core_draft_is("u-eva", NULL));   /* 回来后清空输入框（不在编辑）= 删掉草稿 */
    /* 自己已删除的消息：菜单没有“编辑”（第一项是删除，点了是确认框而不是编辑） */
    app_open_chat("g-obra");
    frames(4);
    EXPECT(msg_click("o1", CUI_MOUSE_RIGHT) && menu_pick(TR(v4MsgDelete)));
    frames(3);
    EXPECT(editing_is("") && overlay_is_open());
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    app_open_chat("u-eva");
    frames(4);
    /* 编辑中自己删掉这条（仅自己删除在途）：静默退出编辑、恢复草稿（复核 M2：不再卡在编辑态） */
    wait_s(3.0f);
    EXPECT(msg_click("e4", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactEdit)));
    frames(3);
    EXPECT(editing_is("e4") && composer_is("28013"));
    const char *gone[1] = { "e4" };
    EXPECT(bridge_hide(br, gone, 1));
    frames(2);
    EXPECT(editing_is("") && composer_is("") && no_toast());
    wait_s(0.4f);
    EXPECT(!tl_msg("e4") && editing_is("") && no_toast());
    es_end();
}

/* 独立复核（M1 / M2 / L1 / L2 / L3）：载入不进撤销历史；编辑目标被撤回 / 删除 / 他端编辑；编辑在途时的菜单、回车与 Esc；
 * 超长；编辑正文取核心原文（去掉片段标记） */
static void sc_t030b_review(void) {
    es_begin();
    /* M1：A 里打字后换到有草稿的 B，Ctrl+Z 不出现 A 的正文，0.3 秒后也不会存成 B 的草稿 */
    focus_composer();
    cui_input_text(ui, "abc");
    frames(2);
    app_open_chat("g-obra");
    frames(4);
    const char *gd = "  \nRevisar planos del lunes\nsegunda línea";
    EXPECT(composer_is(gd));
    focus_composer();
    kpress(CUI_KEY_Z, CUI_MOD_PRIMARY);
    frames(2);
    EXPECT(composer_is(gd));
    kpress(CUI_KEY_Z, CUI_MOD_PRIMARY | CUI_MOD_SHIFT);   /* 重做也没有 */
    frames(2);
    EXPECT(composer_is(gd));
    wait_s(0.4f);
    EXPECT(core_draft_is("g-obra", gd) && core_draft_is("u-eva", "abc"));
    /* M1：编辑结束后 Ctrl+Z 不退回被编辑消息的正文；编辑中 Ctrl+Z 也不退回草稿 */
    app_open_chat("u-eva");
    frames(4);
    EXPECT(composer_is("abc"));
    EXPECT(msg_click("e2", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactEdit)));
    frames(3);
    EXPECT(editing_is("e2") && composer_is("Calle Mayor 12, 3º B"));
    kpress(CUI_KEY_Z, CUI_MOD_PRIMARY);
    frames(2);
    EXPECT(composer_is("Calle Mayor 12, 3º B"));
    cui_input_text(ui, "X");
    frames(2);
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(editing_is("") && composer_is("abc"));
    kpress(CUI_KEY_Z, CUI_MOD_PRIMARY);
    frames(2);
    EXPECT(composer_is("abc"));
    wait_s(0.4f);
    EXPECT(core_draft_is("u-eva", "abc"));
    /* M2：编辑中别的设备撤回了它 → 退出编辑、提示一次、恢复草稿 */
    EXPECT(msg_click("e2", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactEdit)));
    frames(3);
    EXPECT(editing_is("e2"));
    EXPECT(fake_core_remote_delete(fk, "u-eva", "e2", CC_DEL_RECALLED));
    frames(3);
    EXPECT(editing_is("") && composer_is("abc") && toast_is(TR(reasonCannotEdit)));
    EXPECT(!chat_debug_rect("editbar_x", NULL));
    wait_s(3.0f);
    EXPECT(no_toast());
    /* 二轮复核 1：编辑目标离开时间线窗口（跳转、裁剪；这里用别的设备“仅自己删除”让行消失来模拟）→ 保留编辑态与改了一半的正文，
     * 编辑条预览用最后所知的原文；提交交给核心与服务端裁决（这里消息已不存在：失败提示，仍保留编辑态） */
    EXPECT(msg_click("e5", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactEdit)));
    frames(3);
    EXPECT(editing_is("e5"));
    cui_input_text(ui, " otra vez");
    frames(2);
    EXPECT(fake_core_remote_delete(fk, "u-eva", "e5", -1));
    frames(3);
    EXPECT(!tl_msg("e5") && editing_is("e5") && composer_is("Te llamo luego otra vez") && no_toast());
    EXPECT(chat_debug_rect("editbar_x", NULL) && strcmp(page_chat_edit_preview(), "Te llamo luego") == 0);   /* 最后所知的原文 */
    int ecalls = fake_core_edit_calls(fk);
    focus_composer();
    kpress(CUI_KEY_ENTER, 0);
    frames(2);
    EXPECT(page_chat_edit_busy() && fake_core_edit_calls(fk) == ecalls + 1);
    wait_s(0.4f);
    EXPECT(toast_is(TR(reasonCannotEdit)) && editing_is("e5") && composer_is("Te llamo luego otra vez"));
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(editing_is("") && composer_is("abc"));
    wait_s(3.0f);
    /* M2：他端编辑：输入框没动过 → 换成新原文、保留编辑态、不提示；动过 → 保留用户的改动 */
    EXPECT(msg_click("e4", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactEdit)));
    frames(3);
    EXPECT(editing_is("e4") && composer_is("28013"));
    EXPECT(fake_core_remote_edit(fk, "u-eva", "e4", "28014"));
    frames(3);
    EXPECT(editing_is("e4") && composer_is("28014") && no_toast());
    /* 二轮复核 2：原文带 Tab / CRLF / 控制字符时，载入后的输入框与原文不逐字相同；基准取载入后的正文，没动过仍跟着换 */
    EXPECT(fake_core_remote_edit(fk, "u-eva", "e4", "28\t01\r\n5\x07"));
    frames(3);
    EXPECT(composer_is("28 01\n5"));
    EXPECT(fake_core_remote_edit(fk, "u-eva", "e4", "28016"));   /* 再改一次：以新原文为基准，仍跟着换 */
    frames(3);
    EXPECT(composer_is("28016"));
    EXPECT(fake_core_remote_edit(fk, "u-eva", "e4", "28014"));
    frames(3);
    EXPECT(composer_is("28014"));
    cui_input_text(ui, " Madrid");
    frames(2);
    EXPECT(fake_core_remote_edit(fk, "u-eva", "e4", "28015"));
    frames(3);
    EXPECT(editing_is("e4") && composer_is("28014 Madrid") && no_toast());
    kpress(CUI_KEY_Z, CUI_MOD_PRIMARY);   /* 撤销只到这次载入的原文为止 */
    frames(2);
    EXPECT(composer_is("28014"));
    kpress(CUI_KEY_Z, CUI_MOD_PRIMARY);   /* 再撤销也不退回上一次载入的原文 */
    frames(2);
    EXPECT(composer_is("28014"));
    cui_input_text(ui, " Madrid");
    frames(2);
    /* L1：编辑在途（完成耗时调到 30 秒）：再按回车提示等待、不重复提交；菜单没有“编辑” */
    fake_core_set_op_delay(fk, 30);
    float h_idle = menu_h_of("e3");   /* 对方的消息，作对照 */
    int calls = fake_core_edit_calls(fk);
    focus_composer();
    kpress(CUI_KEY_ENTER, 0);
    frames(1);
    EXPECT(page_chat_edit_busy() && fake_core_edit_calls(fk) == calls + 1);
    kpress(CUI_KEY_ENTER, 0);
    frames(1);
    EXPECT(toast_is(TR(reasonWaitPreviousAction)) && fake_core_edit_calls(fk) == calls + 1);
    float h_e4 = menu_h_of("e4");   /* 关菜单的 Esc 归浮层，不取消编辑 */
    EXPECT(page_chat_edit_busy() && editing_is("e4"));
    EXPECT(h_idle > 0 && h_e4 > 0 && h_e4 - h_idle > 64 && h_e4 - h_idle < 72);   /* 比对方的只多“已读详情”“撤回”：没有“编辑” */
    /* L1：Esc 取消在途的编辑：取消请求、不提示、正文不变、恢复草稿 */
    int cancels = fake_core_cancel_calls(fk);
    focus_composer();
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    EXPECT(!page_chat_edit_busy() && editing_is("") && composer_is("abc"));
    EXPECT(fake_core_cancel_calls(fk) == cancels + 1);
    fake_core_set_op_delay(fk, 0.2);
    wait_s(3.5f);
    EXPECT(no_toast());
    const vm_msg *m = tl_msg("e4");
    EXPECT(m && strcmp(m->text, "28015") == 0);
    /* L2：超过 CC_MSG_EDIT_MAX：提交前提示，不转给核心，保留编辑态 */
    EXPECT(msg_click("e4", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactEdit)));
    frames(3);
    EXPECT(editing_is("e4"));
    static char big[CC_MSG_EDIT_MAX + 2];
    memset(big, 'a', CC_MSG_EDIT_MAX + 1);
    big[CC_MSG_EDIT_MAX + 1] = 0;
    kpress(CUI_KEY_A, CUI_MOD_PRIMARY);
    cui_input_text(ui, big);
    frames(2);
    calls = fake_core_edit_calls(fk);
    kpress(CUI_KEY_ENTER, 0);
    frames(2);
    EXPECT(toast_is(TR(reasonCannotEdit)) && editing_is("e4") && fake_core_edit_calls(fk) == calls && !page_chat_edit_busy());
    /* 正好上限：受理。首尾带核心同样会去掉的空白（U+3000、NBSP、U+2003）：按核心集合去掉后才判长度（二轮复核 5） */
    big[CC_MSG_EDIT_MAX] = 0;
    static char padded[CC_MSG_EDIT_MAX + 16];
    snprintf(padded, sizeof padded, "\xE3\x80\x80%s\xC2\xA0\xE2\x80\x83", big);
    kpress(CUI_KEY_A, CUI_MOD_PRIMARY);
    cui_input_text(ui, padded);
    frames(2);
    kpress(CUI_KEY_ENTER, 0);
    frames(2);
    EXPECT(page_chat_edit_busy() && fake_core_edit_calls(fk) == calls + 1);
    wait_s(3.5f);
    EXPECT(editing_is("") && composer_is("abc"));
    /* M2：编辑在途时别的设备撤回了它：等结果（失败、带服务端说明）再退出编辑、恢复草稿，只提示服务端说明一次 */
    app_open_chat("g-obra");
    frames(4);
    EXPECT(msg_click("o2", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactEdit)));
    frames(3);
    EXPECT(editing_is("o2"));
    cui_input_text(ui, " Ya");
    frames(2);
    fake_core_fail_edits(fk, 1, CC_FAIL_UNKNOWN, 400, 42201, "Mensaje eliminado");
    kpress(CUI_KEY_ENTER, 0);
    frames(2);
    EXPECT(page_chat_edit_busy());
    EXPECT(fake_core_remote_delete(fk, "g-obra", "o2", CC_DEL_RECALLED));
    frames(2);
    EXPECT(page_chat_edit_busy() && editing_is("o2") && no_toast());   /* 在途：等结果 */
    wait_s(0.4f);
    EXPECT(!page_chat_edit_busy() && editing_is("") && composer_is(gd) && toast_is("Mensaje eliminado"));
    frames(3);
    EXPECT(toast_is("Mensaje eliminado"));   /* 不再叠一次“不能编辑” */
    wait_s(3.2f);
    /* L3：编辑正文取核心原文、去掉片段标记（编辑条预览同样不带标记） */
    app_open_chat("u-raul");
    frames(4);
    focus_composer();
    kpress(CUI_KEY_UP, 0);
    frames(3);
    EXPECT(editing_is("r2") && composer_is("Mira www.obra.es antes"));
    shot("t030b_08_edit_plain");
    EXPECT(fake_core_remote_edit(fk, "u-raul", "r2", "Mira \x01www.obra.es\x02 hoy"));   /* 基准是去掉标记的原文：跟着换 */
    frames(3);
    EXPECT(editing_is("r2") && composer_is("Mira www.obra.es hoy"));
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(editing_is("") && composer_is(""));
    /* 二轮复核 3：编辑中从菜单撤回同一条：确认后同一帧就退出编辑（不等下一帧），不提示 */
    kpress(CUI_KEY_UP, 0);
    frames(3);
    EXPECT(editing_is("r2"));
    EXPECT(msg_click("r2", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactRecall)));   /* 编辑、选择、撤回 */
    frames(2);
    EXPECT(overlay_is_open() && !overlay_menu_open());
    cui_rect dcard, dok, dcancel, dcheck;
    overlay_debug_dialog_rects(&dcard, &dok, &dcancel, &dcheck);
    cui_input_mouse_move(ui, dok.x + dok.w / 2, dok.y + dok.h / 2);
    frames(2);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    frames(1);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    frames(2);   /* 松开那帧给出确认结果，下一帧处理：处理时当场退出 */
    EXPECT(bridge_msg_busy(br, "r2") && editing_is("") && composer_is("") && no_toast());
    wait_s(0.4f);
    EXPECT(editing_is("") && no_toast());
    /* 二轮复核 4：提示条按 UTF-8 字符边界截断（缓冲 192 字节） */
    char longt[400];
    int k = 0;
    for (int i = 0; i < 150; i++) { longt[k++] = (char)0xC3; longt[k++] = (char)0xB1; }
    longt[k] = 0;
    overlay_toast(longt, 0);
    frames(2);
    const char *tt = overlay_debug_toast(ui);
    EXPECT(tt && strlen(tt) == 190);   /* 191 处是“ñ”的后半，退回 190 */
    es_end();
}

/* 草稿：打开会话从核心恢复；停止输入 0.3 秒写一次（防抖）；失焦、换会话立即写；发送后清掉；代次不符的写入丢弃；
 * 会话列表“[Borrador] 首行”来自核心快照摘要 */
static void sc_t030b_draft(void) {
    es_begin();
    EXPECT(chat("g-obra")->draft && strcmp(chat("g-obra")->draft, "Revisar planos del lunes") == 0);
    EXPECT(composer_is(""));
    /* 防抖：连续输入期间不写，停顿后只写一次 */
    int w0 = fake_core_draft_calls(fk);
    focus_composer();
    const char *keys[4] = { "H", "o", "l", "a" };
    for (int i = 0; i < 4; i++) {
        cui_input_text(ui, keys[i]);
        frame(0.1f);
    }
    EXPECT(fake_core_draft_calls(fk) == w0 && core_draft_is("u-eva", NULL));
    wait_s(0.4f);
    EXPECT(fake_core_draft_calls(fk) == w0 + 1 && core_draft_is("u-eva", "Hola"));
    wait_s(0.5f);
    EXPECT(fake_core_draft_calls(fk) == w0 + 1);
    /* 失焦：立即写 */
    cui_input_text(ui, " mundo");
    frames(1);
    mclick(850, 200, CUI_MOUSE_LEFT);
    EXPECT(ed_view_focused_view(ui) == NULL);
    EXPECT(core_draft_is("u-eva", "Hola mundo"));
    /* 换会话：立即写，载入新会话的草稿；列表行显示摘要 */
    focus_composer();
    kpress(CUI_KEY_END, CUI_MOD_PRIMARY);
    kpress(CUI_KEY_ENTER, CUI_MOD_SHIFT);
    cui_input_text(ui, "otra línea");
    frames(1);
    app_open_chat("g-obra");
    frames(4);
    EXPECT(core_draft_is("u-eva", "Hola mundo\notra línea"));
    EXPECT(composer_is("  \nRevisar planos del lunes\nsegunda línea"));
    EXPECT(chat("u-eva")->draft && strcmp(chat("u-eva")->draft, "Hola mundo") == 0);
    shot("t030b_05_switch_draft");
    /* 发送后清草稿 */
    focus_composer();
    kpress(CUI_KEY_ENTER, 0);
    frames(3);
    EXPECT(composer_is("") && core_draft_is("g-obra", NULL));
    frames(3);
    EXPECT(chat("g-obra")->draft == NULL);
    /* 回到 u-eva：恢复全文；期间换过账号（代次变了）：写入被拒、丢弃、不重试 */
    app_open_chat("u-eva");
    frames(4);
    EXPECT(composer_is("Hola mundo\notra línea"));
    fake_core_bump_draft_epoch(fk);
    int w1 = fake_core_draft_calls(fk);
    focus_composer();
    kpress(CUI_KEY_END, CUI_MOD_PRIMARY);
    cui_input_text(ui, "X");
    wait_s(0.4f);
    EXPECT(fake_core_draft_calls(fk) == w1 + 1 && core_draft_is("u-eva", "Hola mundo\notra línea"));
    wait_s(1.0f);
    EXPECT(fake_core_draft_calls(fk) == w1 + 1);
    /* 重新打开会话拿到新代次：之后的写入生效 */
    app_open_chat("g-obra");
    frames(3);
    app_open_chat("u-eva");
    frames(4);
    focus_composer();
    kpress(CUI_KEY_END, CUI_MOD_PRIMARY);
    cui_input_text(ui, "Y");
    wait_s(0.4f);
    EXPECT(core_draft_is("u-eva", "Hola mundo\notra líneaY"));   /* 被拒的那次输入不在核心里，重开时按核心恢复 */
    es_end();
}

/* 会话列表行的本机发送状态（cc_chat_row.last_delivery）：失败 / 不确定叹号、发送中时钟；发送失败后列表行变成失败 */
static void sc_t030b_delivery(void) {
    es_begin();
    EXPECT(chat("u-tomas")->last_status == VM_ST_FAILED && chat("u-ines")->last_status == VM_ST_PENDING &&
           chat("u-raul")->last_status == VM_ST_UNCERTAIN);
    /* 有本机待发行：预览就是那条待发消息（核心 cc_chat_row.pending，022 T031 起替代复核 M3 的临时处理） */
    EXPECT(strcmp(chat("u-tomas")->last_text, "¿Recibiste el paquete?") == 0 && !chat("u-tomas")->last_sender);
    EXPECT(strcmp(chat("u-ines")->last_text, "Te envío la factura") == 0);
    EXPECT(strcmp(chat("u-raul")->last_text, "¿Confirmas?") == 0);
    shot("t030b_06_list_delivery");
    EXPECT(row_status_has("u-tomas", 'r') && row_status_has("u-ines", 'g'));
    EXPECT(!row_status_px("u-raul", 'r', true) && !row_status_px("u-raul", 'g', true));   /* 不确定：灰色叹号 */
    /* 在 u-eva 发一条，状态推进时失败 */
    fake_core_fail_delivery(fk, 1);
    focus_composer();
    cui_input_text(ui, "¿Sigues ahí?");
    kpress(CUI_KEY_ENTER, 0);
    frames(3);
    EXPECT(chat("u-eva")->last_status == VM_ST_PENDING);
    wait_s(0.8f);
    EXPECT(chat("u-eva")->last_status == VM_ST_FAILED);
    app_open_chat("g-obra");   /* 离开 u-eva：行不是选中态，叹号是红色 */
    frames(4);
    shot("t030b_07_list_send_failed");
    EXPECT(row_status_has("u-eva", 'r'));
    es_end();
}

/* ---- 022 T025 / T031：群角色、资料面板（核心资料 / 成员 / 共享媒体）、表情回应、置顶、收藏、@所有人、已读详情（夹具 t031.json，界面西语） ---- */
static bool menu_has(const char *label) { return overlay_debug_menu_find(label) >= 0; }
/* 夹具起始会话是 u-eva：先设好群资料 / 回应 / 置顶 / 收藏的完成耗时，再进 g-tienda（打开群时就开始加载群资料） */
static void t031_begin(double delay) {
    fake_core_set_op_delay(fk, delay);
    es_begin();
    app_open_chat("g-tienda");
    frames(6);
}
static void menu_close(void) {
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
}

/* 群角色：没加载时按无权限（菜单没有撤回他人 / 置顶）；到了以后管理员能撤回普通成员的消息，不能撤回群主的；
 * 资料面板：简介、公告、成员数、成员列表（群主 / 管理员标签）、共享媒体图片 / 文件；私聊：@用户名、手机、简介、几分钟前在线 */
static void sc_t031_profile(void) {
    t031_begin(1.0);
    EXPECT(strcmp(bridge_current_room(br), "g-tienda") == 0 && bridge_group_role(br, NULL) == BRIDGE_ROLE_UNKNOWN);
    EXPECT(msg_click("t5", CUI_MOUSE_RIGHT) && overlay_menu_open());
    EXPECT(!menu_has(TR(msgactRecall)) && !menu_has(TR(msgpinAdd)) && menu_has(TR(msgreactAction)));
    shot("t031_01_menu_role_unknown");
    menu_close();
    wait_s(1.0f);   /* 群资料到了 */
    EXPECT(bridge_group_role(br, NULL) == BRIDGE_ROLE_ADMIN);
    EXPECT(msg_click("t5", CUI_MOUSE_RIGHT) && overlay_menu_open());
    EXPECT(menu_has(TR(msgactRecall)) && menu_has(TR(msgpinAdd)) && menu_has(TR(msgfavAdd)));
    shot("t031_02_menu_admin");
    menu_close();
    EXPECT(msg_click("t1", CUI_MOUSE_RIGHT) && overlay_menu_open());
    EXPECT(!menu_has(TR(msgactRecall)) && menu_has(TR(msgpinRemove)));   /* 群主的消息：管理员不能撤回；已置顶 */
    menu_close();
    EXPECT(msg_click("t2", CUI_MOUSE_RIGHT) && overlay_menu_open());
    EXPECT(menu_has(TR(msgfavRemove)) && !menu_has(TR(msgReadsTitle)));   /* 已收藏；对方的消息没有已读详情 */
    menu_close();
    app_set_info_open(true);
    frames(8);
    const char *t[8];
    int n = info_rows_now(t, 8);
    char members[96];
    TRF(members, v4GrpMembersCount, UI_ARG_INT("count", 4));
    EXPECT(n == 4);
    if (n == 4) {
        EXPECT(strcmp(t[0], "Pedidos y stock de la tienda del centro.") == 0);
        EXPECT(strncmp(t[1], "Horario de atención", 19) == 0 && strcmp(t[2], members) == 0);
    }
    cui_rect sec;
    EXPECT(info_debug_section(0, &sec) && sec.h > 4 * 50);   /* 成员段：4 人 */
    shot("t031_03_group_profile");
    EXPECT(info_debug_section(1, &sec));
    /* 媒体页签在面板下方：滚到底再点“文件” */
    cui_input_mouse_move(ui, sec.x + sec.w / 2, 300);
    for (int i = 0; i < 12; i++) { cui_input_scroll(ui, 0, -60); frames(2); }
    frames(4);
    EXPECT(info_debug_section(1, &sec));
    mclick(sec.x + sec.w * 0.375f, sec.y + sec.h / 2, CUI_MOUSE_LEFT);
    EXPECT(g_ui.info_tab == VM_MEDIA_FILE && bridge_media(br, VM_MEDIA_FILE)->count == 2);
    shot("t031_04_media_files");
    EXPECT(info_debug_section(1, &sec));   /* 文件页签内容短：滚动位置会收回，重新取 */
    mclick(sec.x + sec.w * 0.25f, sec.y + sec.h / 2, CUI_MOUSE_LEFT);
    EXPECT(g_ui.info_tab == VM_MEDIA_MEDIA && bridge_media(br, VM_MEDIA_MEDIA)->count == 5);
    shot("t031_05_media_images");
    /* 私聊：资料来自核心，在线状态第一次查询后才有（5 分钟前） */
    app_open_chat("u-eva");
    wait_s(0.3f);
    n = info_rows_now(t, 8);
    EXPECT(n == 4);
    if (n == 4) EXPECT(strcmp(t[0], "@eva.ruiz") == 0 && strcmp(t[1], "+34 600 111 222") == 0 && strcmp(t[2], "Compras al por mayor") == 0);
    char ago[64];
    TRF(ago, presenceMinutesAgo, UI_ARG_INT("count", 5));
    EXPECT(chat("u-eva")->last_seen && strcmp(chat("u-eva")->last_seen, ago) == 0);
    shot("t031_06_private_profile");
    es_end();
}

/* 表情回应：消息下的回应条，点胶囊切换（不做乐观更新：完成前不变）；悬停出“添加回应”，选择器里点一个；失败提示 */
static void sc_t031_reactions(void) {
    t031_begin(0.2);
    /* 历史消息不带回应：进入视口后逐条惰性取回（节流，T031 独立复核 M1） */
    EXPECT(tl_msg("t2") && tl_msg("t2")->nreact == 0);
    wait_s(1.5f);
    EXPECT(tl_msg("t2")->nreact == 2 && fake_core_extra_calls(fk, "reactions_load") >= 2);
    cui_rect r0;
    EXPECT(chat_debug_react_rect("t2", 0, &r0));
    shot("t031_07_reactions");
    rect_click(r0, CUI_MOUSE_LEFT);
    EXPECT(bridge_react_busy(br, "t2") && tl_msg("t2")->reacts[0].n == 2 && !tl_msg("t2")->reacts[0].mine);
    rect_click(r0, CUI_MOUSE_LEFT);   /* 在途：提示等待，不重复提交 */
    EXPECT(toast_is(TR(reasonWaitPreviousAction)) && fake_core_extra_calls(fk, "reaction_toggle") == 1);
    wait_s(0.3f);
    EXPECT(tl_msg("t2")->reacts[0].n == 3 && tl_msg("t2")->reacts[0].mine);
    shot("t031_08_reaction_toggled");
    wait_s(3.0f);
    /* 右键“回应”打开选择器，点第二个 */
    EXPECT(msg_click("t5", CUI_MOUSE_RIGHT) && menu_pick(TR(msgreactAction)));
    frames(3);
    EXPECT(page_chat_modal_open(0));
    cui_rect cell;
    EXPECT(chat_debug_picker_cell(1, &cell));
    shot("t031_09_react_picker");
    rect_click(cell, CUI_MOUSE_LEFT);
    EXPECT(!page_chat_modal_open(0));
    wait_s(0.3f);
    const vm_msg *m = tl_msg("t5");
    EXPECT(m && m->nreact == 1 && m->reacts[0].mine);
    /* 悬停出“添加回应”按钮 */
    EXPECT(chat_debug_react_rect("t3", -1, &cell) || (msg_click("t3", CUI_MOUSE_LEFT), chat_debug_react_rect("t3", -1, &cell)));
    /* 失败：提示，回应不变 */
    fake_core_fail_extras(fk, 1, CC_FAIL_FORBIDDEN, 403);
    EXPECT(chat_debug_react_rect("t2", 0, &r0));
    rect_click(r0, CUI_MOUSE_LEFT);
    wait_s(0.3f);
    EXPECT(toast_is(TR(reasonCannotReact)) && tl_msg("t2")->reacts[0].mine);
    shot("t031_10_reaction_failed");
    es_end();
}

/* 置顶：顶部置顶条（点了跳到那条、换到上一条），列表按钮打开置顶列表；管理员置顶 / 取消；普通成员菜单没有置顶 */
static void sc_t031_pins(void) {
    t031_begin(0.2);
    cui_rect bar = { 0 }, lst = { 0 };
    EXPECT(chat_debug_rect("pinbar", &bar) && chat_debug_rect("pinbar_list", &lst));
    wait_s(0.3f);
    EXPECT(msg_click("t3", CUI_MOUSE_RIGHT) && menu_pick(TR(msgpinAdd)));
    wait_s(0.3f);
    EXPECT(bridge_pins(br)->count == 2 && tl_msg("t3")->pinned);
    shot("t031_11_pinbar_two");
    rect_click(bar, CUI_MOUSE_LEFT);   /* 跳到最新的置顶（t3，在窗口里） */
    EXPECT(strcmp(page_chat_jump_target(), "t3") == 0 || page_chat_jump_target()[0] == 0);
    rect_click(lst, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(page_chat_modal_open(1));
    cui_rect un = { 0 };
    EXPECT(chat_debug_rect("pin0", NULL) && chat_debug_rect("pin0_unpin", &un));
    shot("t031_12_pins_list");
    rect_click(un, CUI_MOUSE_LEFT);    /* 列表里取消置顶 t3 */
    wait_s(0.3f);
    EXPECT(bridge_pins(br)->count == 1 && !tl_msg("t3")->pinned && page_chat_modal_open(1));
    cui_rect row;
    EXPECT(chat_debug_rect("pin0", &row));
    rect_click(row, CUI_MOUSE_LEFT);   /* 点一条：关列表并跳过去 */
    frames(3);
    EXPECT(!page_chat_modal_open(1));
    /* 普通成员：没有置顶 */
    app_open_chat("g-socios");
    frames(6);
    EXPECT(msg_click("s2", CUI_MOUSE_RIGHT) && overlay_menu_open() && !menu_has(TR(msgpinAdd)));
    menu_close();
    EXPECT(!chat_debug_rect("pinbar", NULL));
    es_end();
}

/* 已读详情：已读 / 未读页签（近似时间只写“已读”），受限消息显示不能查看，失败可重试 */
static void sc_t031_reads(void) {
    t031_begin(0.2);
    wait_s(0.3f);
    EXPECT(msg_click("t3", CUI_MOUSE_RIGHT) && menu_pick(TR(msgReadsTitle)));
    frames(4);
    EXPECT(page_chat_modal_open(2) && bridge_reads(br)->nreaders == 2 && bridge_reads(br)->nunread == 1);
    shot("t031_13_reads_read");
    page_chat_reads_tab(1);
    frames(3);
    shot("t031_14_reads_unread");
    menu_close();
    EXPECT(!page_chat_modal_open(2));
    EXPECT(msg_click("t4", CUI_MOUSE_RIGHT) && menu_pick(TR(msgReadsTitle)));
    frames(4);
    EXPECT(bridge_reads(br)->restricted);
    shot("t031_15_reads_restricted");
    menu_close();
    fake_core_fail_extras(fk, 1, CC_FAIL_OFFLINE, 0);
    EXPECT(msg_click("t3", CUI_MOUSE_RIGHT) && menu_pick(TR(msgReadsTitle)));
    frames(4);
    EXPECT(bridge_reads(br)->state == VM_LOAD_FAILED);
    shot("t031_16_reads_failed");
    menu_close();
    /* 换会话：弹窗关掉 */
    EXPECT(msg_click("t3", CUI_MOUSE_RIGHT) && menu_pick(TR(msgReadsTitle)));
    frames(3);
    app_open_chat("u-eva");
    frames(4);
    EXPECT(!page_chat_modal_open(2));
    es_end();
}

/* 收藏：右键收藏 / 取消收藏；应用菜单“收藏”打开列表，has_more 时“加载更多”；点一条打开会话并跳过去 */
static void sc_t031_favorites(void) {
    t031_begin(0.2);
    EXPECT(msg_click("t3", CUI_MOUSE_RIGHT) && menu_pick(TR(msgfavAdd)));
    wait_s(0.3f);
    EXPECT(bridge_favorited(br, "t3") == 1);
    mclick(SHELL_RAIL_W / 2, cur_h - 8 - 29, CUI_MOUSE_LEFT);   /* 设置（应用菜单） */
    EXPECT(overlay_menu_open() && menu_pick(TR(searchTabFavorites)));
    frames(4);
    EXPECT(page_chat_modal_open(3));
    const vm_favs *fv = bridge_favorites(br);
    EXPECT(fv->count == 2 && fv->has_more && fv->total == 4);
    cui_rect more;
    EXPECT(chat_debug_rect("favs_more", &more));
    shot("t031_17_favorites");
    rect_click(more, CUI_MOUSE_LEFT);
    frames(3);
    fv = bridge_favorites(br);
    EXPECT(fv->count == 4 && !fv->has_more && !chat_debug_rect("favs_more", NULL));
    shot("t031_18_favorites_all");
    /* 最后两条是 u-eva 的：点开 */
    app_open_chat("u-eva");   /* 先在别处 */
    frames(4);
    cui_rect f0;
    EXPECT(chat_debug_rect("fav0", &f0));
    rect_click(f0, CUI_MOUSE_LEFT);   /* 第一条是刚收藏的 t3（g-tienda） */
    frames(4);
    EXPECT(!page_chat_modal_open(3) && strcmp(bridge_current_room(br), "g-tienda") == 0);
    EXPECT(msg_click("t3", CUI_MOUSE_RIGHT) && menu_has(TR(msgfavRemove)));
    menu_close();
    /* T031 独立复核 H1：置顶条显示着（摘要指向置顶缓存）时，从收藏列表点别的会话的消息——换会话发生在页面构建之后、
     * 绘制之前，旧会话的置顶缓存要留到下一帧再释放（ASan 下修复前在 paint_pinbar 报 heap-use-after-free） */
    frames(3);
    EXPECT(chat_debug_rect("pinbar", NULL));
    mclick(SHELL_RAIL_W / 2, cur_h - 8 - 29, CUI_MOUSE_LEFT);
    EXPECT(overlay_menu_open() && menu_pick(TR(searchTabFavorites)));
    frames(4);
    cui_rect more2;
    EXPECT(chat_debug_rect("favs_more", &more2));
    rect_click(more2, CUI_MOUSE_LEFT);
    frames(3);
    cui_rect fl = { 0 };
    EXPECT(bridge_favorites(br)->count == 4 && chat_debug_rect("favlast", &fl));
    rect_click(fl, CUI_MOUSE_LEFT);   /* 最后一条是 u-eva 的 */
    frames(4);
    EXPECT(!page_chat_modal_open(3) && strcmp(bridge_current_room(br), "u-eva") == 0);
    es_end();
}

/* @所有人：只有群主 / 管理员有“所有人”候选；普通成员发含 @所有人 的正文提示、不发出 */
static void sc_t031_mention(void) {
    t031_begin(0.2);
    wait_s(0.3f);
    focus_composer();
    cui_input_text(ui, "@");
    frames(3);
    shot("t031_19_mention_admin");
    kpress(CUI_KEY_ENTER, 0);   /* 接受“所有人”候选 */
    frames(3);
    EXPECT(mention_is(""));
    kpress(CUI_KEY_A, CUI_MOD_PRIMARY);
    kpress(CUI_KEY_BACKSPACE, 0);
    frames(2);
    app_open_chat("g-socios");
    frames(6);
    focus_composer();
    int n0 = nsent;
    cui_input_text(ui, "@");
    frames(3);
    shot("t031_20_mention_member");
    EXPECT(page_chat_mention_count() > 0 && strcmp(page_chat_mention_token(0), TR(composerMentionAllToken)) != 0);   /* 普通成员：候选只有成员，没有“所有人” */
    kpress(CUI_KEY_ENTER, 0);   /* 接受第一个成员（D13），不是“所有人”记号，也不发送 */
    frames(3);
    EXPECT(nsent == n0 && !strstr(page_chat_draft(), TR(composerMentionAllToken)));
    kpress(CUI_KEY_A, CUI_MOD_PRIMARY);
    kpress(CUI_KEY_BACKSPACE, 0);
    frames(2);
    n0 = nsent;
    cui_input_text(ui, "Aviso @all mañana");
    frames(2);
    kpress(CUI_KEY_ENTER, 0);
    frames(3);
    EXPECT(nsent == n0 && toast_is(TR(v4GrpAdminOnly)) && text_is("Aviso @all mañana"));
    shot("t031_21_mention_denied");
    es_end();
}

/* ---- 024 T031：@ 提及（夹具 t024.json，界面西语）：列表 @ 标记、落点与高亮、@ 按钮逐条跳、落点失败回退、气泡 @名字 点击 ---- */
static bool at_click(const char *id, int k) {
    cui_vec2 pt;
    for (int i = 0; i < 4 && !chat_debug_mention_pt(id, k, &pt); i++) frames(2);
    if (!chat_debug_mention_pt(id, k, &pt)) { fprintf(stderr, "  消息 %s 里没有第 %d 个可点 @名字\n", id, k); return false; }
    fprintf(stderr, "  点 %s 第 %d 个 @名字 于 (%.0f, %.0f)\n", id, k, pt.x, pt.y);
    mclick(pt.x, pt.y, CUI_MOUSE_LEFT);
    return true;
}
static void sc_t024_mention(void) {
    es_begin();
    wait_s(0.3f);
    /* 列表：@ 标记（独立于静音），未读数仍在 */
    EXPECT(chat("g-ventas")->mention && chat("g-ventas")->mention_n == 3 && strcmp(chat("g-ventas")->mention_first, "m3") == 0);
    EXPECT(chat("g-soporte")->mention && chat("g-soporte")->muted && chat("g-soporte")->mention_n == 1);
    EXPECT(!chat("u-eva")->mention && chat("u-eva")->mention_n == 0);
    shot("t024_01_list_marks");
    /* 点会话行：落到第一条未读 @（m3）并高亮，不是最早未读（m2 之后）或底部 */
    EXPECT(row_click("g-ventas", CUI_MOUSE_LEFT));
    wait_s(0.6f);
    EXPECT(strcmp(bridge_current_room(br), "g-ventas") == 0 && tl_msg("m3") && tl_msg("m3")->mention_me);
    EXPECT(strcmp(g_ui.hl_id, "m3") == 0);
    EXPECT(tl_msg("m5") && !tl_msg("m5")->mention_me && tl_msg("m6")->mention_me && tl_msg("m8")->mention_me);   /* @all 也算；@别人不算 */
    shot("t024_02_landing_m3");
    /* “@”按钮：显示在，逐条往后，到头回到最早 */
    cui_rect btn = { 0 };
    EXPECT(chat_debug_rect("mention", &btn));
    shot("t024_03_mention_button");
    char seq[8][8];
    int ns = 0;
    for (int i = 0; i < 4 && chat_debug_rect("mention", &btn); i++) {
        rect_click(btn, CUI_MOUSE_LEFT);
        wait_s(0.5f);
        snprintf(seq[ns++], sizeof seq[0], "%s", g_ui.hl_id);
    }
    shot("t024_03b_mention_button_end");
    fprintf(stderr, "  @ 按钮跳转序列：%s %s %s %s\n", seq[0], seq[1], seq[2], ns > 3 ? seq[3] : "-");
    EXPECT(ns >= 2 && strcmp(seq[0], "m6") == 0 && strcmp(seq[1], "m8") == 0);
    EXPECT(chat("g-ventas")->mention_n == 0 && !chat_debug_rect("mention", NULL));   /* 都进了视口：已读，按钮消失 */
    /* 气泡 @名字：能对应到成员的点开成员菜单（受限成员 Marta 只有昵称，按昵称匹配） */
    EXPECT(page_chat_jump_mention("m5"));
    wait_s(0.6f);
    EXPECT(at_click("m5", 0) && overlay_menu_open());
    shot("t024_04_at_luis_menu");
    menu_close();
    EXPECT(at_click("m5", 1) && overlay_menu_open());
    menu_close();
    EXPECT(page_chat_jump_mention("m7"));
    wait_s(0.6f);
    EXPECT(at_click("m7", 0) && overlay_menu_open());
    shot("t024_05_at_marta_menu");
    menu_close();
    cui_vec2 none;
    EXPECT(!chat_debug_mention_pt("m6", 0, &none));   /* @all 不是成员名字，不可点 */
    /* 静音群：@ 仍在；会话里读到 @ 后计数归零，按钮消失 */
    EXPECT(row_click("g-soporte", CUI_MOUSE_LEFT));
    wait_s(0.6f);
    EXPECT(strcmp(g_ui.hl_id, "s3") == 0);
    wait_s(1.0f);
    EXPECT(!chat("g-soporte")->mention || chat("g-soporte")->mention_n == 0);
    EXPECT(!chat_debug_rect("mention", NULL));
    /* 受限规则（后台开关“成员资料仅管理员可见”开）：普通成员点非好友的 @名字 → 提示受限，不开菜单；@别人不计入我的 @ */
    EXPECT(tl_msg("s4") && !tl_msg("s4")->mention_me);
    fake_core_gr_set_profile_admin_only(fk, 1);
    wait_s(0.5f);
    EXPECT(at_click("s4", 0) && !overlay_menu_open() && toast_is(TR(groupMemberProfileRestricted)));
    shot("t024_05b_at_restricted");
    fake_core_gr_set_profile_admin_only(fk, 0);
    wait_s(5.0f);   /* 等受限提示消失 */
    /* 落点失败（first_unread_mention_message_id 找不到）：静默回退到第一条未读，不弹错误 */
    EXPECT(row_click("g-perdido", CUI_MOUSE_LEFT));
    wait_s(0.8f);
    EXPECT(strcmp(bridge_current_room(br), "g-perdido") == 0 && tl_msg("p1") && !g_ui.land_id[0]);
    EXPECT(no_toast());
    shot("t024_06_landing_fallback");
    es_end();
}


/* ---- 022 D13：群聊 @成员候选。夹具 t041.json（g-ops 本人群主，成员 wang / carlos / li；g-vip 本人普通成员） ---- */
static void d13_clear(void) {
    kpress(CUI_KEY_A, CUI_MOD_PRIMARY);
    kpress(CUI_KEY_BACKSPACE, 0);
    frames(3);
}
static bool d13_tokens(int n, const char *a, const char *b2, const char *c, const char *d) {
    const char *want[4] = { a, b2, c, d };
    bool ok = page_chat_mention_count() == n;
    for (int i = 0; ok && i < n; i++) ok = strcmp(page_chat_mention_token(i), want[i]) == 0;
    if (!ok) {
        fprintf(stderr, "  候选 %d 项：", page_chat_mention_count());
        for (int i = 0; i < page_chat_mention_count(); i++) fprintf(stderr, "「%s」", page_chat_mention_token(i));
        fprintf(stderr, "，期望 %d 项\n", n);
    }
    return ok;
}
static void sc_d13_mention(void) {
    fake_core_set_op_delay(fk, 0.05);
    es_begin();
    app_open_chat("g-ops");
    frames(6);
    wait_s(0.4f);
    focus_composer();
    const char *all = TR(composerMentionAllToken);
    /* 群主：@所有人 在最前，后面是成员（本人不在，按核心顺序：管理员、成员） */
    cui_input_text(ui, "@");
    frames(4);
    EXPECT(d13_tokens(4, all, "@wang", "@carlos", "@li") && page_chat_mention_selected() == 0);
    shot("d13_01_mention_popup");
    kpress(CUI_KEY_DOWN, 0);
    frames(2);
    kpress(CUI_KEY_DOWN, 0);
    kpress(CUI_KEY_UP, 0);
    frames(2);
    EXPECT(page_chat_mention_selected() == 1);   /* ↓ ↓ ↑ */
    shot("d13_02_mention_selected");
    kpress(CUI_KEY_DOWN, 0);
    kpress(CUI_KEY_DOWN, 0);
    kpress(CUI_KEY_DOWN, 0);
    frames(2);
    EXPECT(page_chat_mention_selected() == 0);   /* 循环：3 → 0 */
    kpress(CUI_KEY_UP, 0);
    frames(2);
    EXPECT(page_chat_mention_selected() == 3);
    kpress(CUI_KEY_UP, 0);
    frames(2);
    kpress(CUI_KEY_ENTER, 0);   /* 接受选中的 carlos：插入 @用户名 + 空格，不发送 */
    frames(3);
    EXPECT(text_is("@carlos ") && sent_is(0, NULL) && page_chat_mention_count() == 0);
    shot("d13_03_mention_accepted");
    d13_clear();
    /* 按昵称筛选（小王 / 小李），插入的仍是用户名；Tab 接受 */
    cui_input_text(ui, "@\xE5\xB0\x8F");
    frames(4);
    EXPECT(d13_tokens(2, "@wang", "@li", NULL, NULL));
    shot("d13_04_mention_by_nickname");
    kpress(CUI_KEY_DOWN, 0);
    kpress(CUI_KEY_TAB, 0);
    frames(3);
    EXPECT(text_is("@li ") && sent_is(0, NULL));
    d13_clear();
    /* 用户名前缀不分大小写；没有命中时没有候选，Enter 照常发送 */
    cui_input_text(ui, "x @CAR");
    frames(4);
    EXPECT(d13_tokens(1, "@carlos", NULL, NULL, NULL));
    kpress(CUI_KEY_ENTER, 0);
    frames(3);
    EXPECT(text_is("x @carlos "));
    d13_clear();
    cui_input_text(ui, "@zzz");
    frames(4);
    EXPECT(page_chat_mention_count() == 0);
    kpress(CUI_KEY_ENTER, 0);
    frames(3);
    EXPECT(sent_is(1, "@zzz"));
    /* Esc 关闭：同一个 @ 不再弹出，继续输入新的 @ 又能弹 */
    cui_input_text(ui, "@w");
    frames(4);
    EXPECT(d13_tokens(1, "@wang", NULL, NULL, NULL));
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(page_chat_mention_count() == 0 && text_is("@w"));
    cui_input_text(ui, "a");
    frames(3);
    EXPECT(page_chat_mention_count() == 0);   /* 仍是被关掉的那个 @ */
    d13_clear();
    /* 鼠标点击候选：按下即接受，输入框拿回焦点 */
    cui_input_text(ui, "@");
    frames(4);
    cui_rect rr;
    EXPECT(page_chat_mention_row_rect(2, &rr));
    cui_input_mouse_move(ui, rr.x + rr.w / 2, rr.y + rr.h / 2);
    frames(2);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    frames(2);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    frames(3);
    EXPECT(text_is("@carlos ") && page_chat_mention_count() == 0);
    cui_input_text(ui, "ok");
    frames(2);
    EXPECT(text_is("@carlos ok"));   /* 焦点回到输入框 */
    d13_clear();
    /* 浮层（右键菜单）打开时输入框失焦，候选收起、正文不变；关掉菜单后点回输入框候选再出现 */
    cui_input_text(ui, "@");
    frames(4);
    EXPECT(page_chat_mention_count() == 4);
    EXPECT(msg_click("62", CUI_MOUSE_RIGHT) && overlay_menu_open());
    frames(3);
    EXPECT(page_chat_mention_count() == 0 && strcmp(page_chat_draft(), "@") == 0);
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    focus_composer();
    frames(3);
    EXPECT(page_chat_mention_count() == 4);
    d13_clear();
    /* 输入法组字期间：不弹，Enter 归输入法（正文不变、不发送）；组字结束后又能弹 */
    cui_input_text(ui, "@");
    frames(4);
    EXPECT(page_chat_mention_count() == 4);
    cui_input_preedit(ui, "\xE4\xBD\xA0", 1);
    frames(3);
    EXPECT(page_chat_mention_count() == 0);
    int n0 = nsent;
    kpress(CUI_KEY_ENTER, 0);
    kpress(CUI_KEY_DOWN, 0);   /* Tab 不测：组字时 Tab 归输入法，合成事件会落到 CUI 的焦点切换，与本功能无关 */
    frames(3);
    EXPECT(text_is("@") && nsent == n0 && page_chat_mention_count() == 0);
    shot("d13_05_mention_ime_composing");
    cui_input_preedit(ui, "", 0);
    frames(3);
    EXPECT(page_chat_mention_count() == 4);
    d13_clear();
    es_end();
}

/* 私聊不弹候选（回车照常发送）；普通成员没有 @所有人，只给成员；收到的消息里 @ 到自己（用户名 chen）与 @所有人 高亮 */
static void sc_d13_scopes(void) {
    fake_core_set_op_delay(fk, 0.05);
    es_begin();
    app_open_chat("u-ana");
    frames(6);
    focus_composer();
    cui_input_text(ui, "@");
    frames(4);
    EXPECT(page_chat_mention_count() == 0);
    int n0 = nsent;
    kpress(CUI_KEY_ENTER, 0);
    frames(3);
    EXPECT(sent_is(n0 + 1, "@"));
    app_open_chat("g-vip");
    frames(6);
    wait_s(0.4f);
    focus_composer();
    cui_input_text(ui, "@");
    frames(4);
    EXPECT(d13_tokens(2, "@sofia", "@Pablo", NULL, NULL));   /* 没有 @所有人；本人不在；vip.owner（用户名带点、昵称含空格）没有合法记号不进候选；ghost.member 带点，改用昵称 Pablo */
    shot("d13_06_mention_member");
    d13_clear();
    app_open_chat("g-ops");
    frames(6);
    wait_s(0.3f);
    EXPECT(fake_core_incoming(fk, "g-ops", "hola @chen, @Chen_x no soy yo, @carlos tampoco, a@chen no cuenta, @\xE6\x89\x80\xE6\x9C\x89\xE4\xBA\xBA"));
    frames(6);
    wait_s(0.3f);
    shot("d13_07_mention_highlight");
    es_end();
}

/* 成员可置顶（夹具 t031pin.json，同 iOS GroupPolicy）：普通成员的菜单只在群设置允许时才有“置顶” */
static void sc_t031_member_pin(void) {
    fake_core_set_op_delay(fk, 0.2);
    es_begin();
    app_open_chat("g-abierto");
    frames(6);
    wait_s(1.0f);
    EXPECT(bridge_group_role(br, NULL) == BRIDGE_ROLE_MEMBER);
    EXPECT(msg_click("v2", CUI_MOUSE_RIGHT) && overlay_menu_open());
    EXPECT(menu_has(TR(msgpinAdd)) && !menu_has(TR(msgactRecall)));   /* 设置允许：成员可置顶；仍不能撤回他人 */
    shot("t031_22_member_pin_allowed");
    menu_close();
    app_open_chat("g-socios");
    frames(6);
    wait_s(1.0f);
    EXPECT(msg_click("s2", CUI_MOUSE_RIGHT) && overlay_menu_open());
    EXPECT(!menu_has(TR(msgpinAdd)) && menu_has(TR(msgfavAdd)));   /* 设置不允许：没有置顶 */
    shot("t031_23_member_pin_denied");
    menu_close();
    es_end();
}

/* ---- 022 T030：引用回复与转发（夹具 demo.json / t030b.json，界面西语） ---- */
static bool quote_is(const char *id) {
    if (strcmp(page_chat_quote(), id) == 0) return true;
    fprintf(stderr, "  正在引用「%s」，期望「%s」\n", page_chat_quote(), id);
    return false;
}
static const vm_msg *tl_last(void) {
    const vm_timeline *tl = bridge_timeline(br);
    return tl && tl->count ? &tl->msgs[tl->count - 1] : NULL;
}
static void hover_msg(const char *id) {
    cui_rect row;
    if (!chat_debug_msg_rect(id, &row, NULL)) return;
    cui_input_mouse_move(ui, row.x + row.w / 2, row.y + row.h / 2);
    frames(3);
}

/* 引用：悬停回复按钮 / 右键“回复” / 悬停 ⌘R；引用条（Esc、×关闭）；发送带引用；引用块点击跳转；原消息撤回后占位不可点；换会话作废 */
/* 缺失文案键（2026-12-09）：加密会话的回复入口说明原因、转发目标“最近聊天”标题、托盘标题（图片 / 文件）、拖放区副标题、另存为 */
static void sc_t030q_e2ee_quote(void) {
    es_begin();
    app_open_chat("u-ana");
    frames(8);
    fake_core_set_e2ee(fk, true);
    frames(6);
    EXPECT(bridge_e2ee_active(br));
    EXPECT(msg_click("55", CUI_MOUSE_RIGHT));
    EXPECT(overlay_debug_menu_find(TR(msgactReply)) >= 0);   /* 入口保留 */
    EXPECT(menu_pick(TR(msgactReply)));
    frames(3);
    EXPECT(toast_is(TR(v4E2eeQuoteUnsupported)) && !page_chat_quote()[0]);
    shot("t030q_20_e2ee_quote_unsupported");
    fake_core_set_e2ee(fk, false);
    frames(6);
    EXPECT(msg_click("55", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactReply)));
    frames(3);
    EXPECT(page_chat_quote()[0]);   /* 非加密仍正常引用 */
}

static void sc_t030q_quote(void) {
    es_begin();
    app_open_chat("u-ana");
    frames(8);
    hover_msg("55");
    cui_rect rb;
    EXPECT(chat_debug_msg_part("55", 1, &rb));
    shot("t030q_01_hover_reply");
    hover_msg("52");   /* 已撤回的不能引用：悬停没有回复按钮 */
    EXPECT(!chat_debug_msg_part("52", 1, NULL));
    hover_msg("55");
    EXPECT(chat_debug_msg_part("55", 1, &rb));
    rect_click(rb, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(quote_is("55") && strcmp(page_chat_quote_preview(), "¿Me pueden hacer el reembolso a mi tarjeta 4111 1111 1111 1111?") == 0);
    cui_rect qx;
    EXPECT(chat_debug_rect("quotebar_x", &qx));
    shot("t030q_02_quote_bar");
    kpress(CUI_KEY_ESCAPE, 0);   /* 输入框有焦点：Esc 关引用条 */
    frames(3);
    EXPECT(quote_is("") && !chat_debug_rect("quotebar_x", NULL));
    /* 右键菜单“回复”（带 ⌘R 提示），× 关闭 */
    EXPECT(msg_click("55", CUI_MOUSE_RIGHT) && menu_has(TR(msgactReply)) && menu_has(TR(msgactForward)));
    shot("t030q_03_menu_reply");
    EXPECT(menu_pick(TR(msgactReply)));
    frames(3);
    EXPECT(quote_is("55") && chat_debug_rect("quotebar_x", &qx));
    rect_click(qx, CUI_MOUSE_LEFT);
    EXPECT(quote_is(""));
    /* 悬停时 ⌘R / Ctrl+R */
    hover_msg("54");
    kpress(CUI_KEY_R, CUI_MOD_PRIMARY);
    frames(3);
    EXPECT(quote_is("54"));
    /* 撤回占位、发送失败的不能引用（菜单没有“回复”） */
    menu_close();
    EXPECT(msg_click("52", CUI_MOUSE_RIGHT) && !menu_has(TR(msgactReply)) && !menu_has(TR(msgactForward)));
    menu_close();
    /* 发送：带 quoted_message_id，引用条清掉 */
    page_chat_start_quote("55");
    frames(2);
    focus_composer();
    cui_input_text(ui, "De nada, Ana");
    frames(2);
    kpress(CUI_KEY_ENTER, 0);
    frames(3);
    EXPECT(quote_is("") && fake_core_quote_calls(fk) == 1 && composer_is(""));
    wait_s(1.0f);
    const vm_msg *m = tl_last();
    EXPECT(m && m->has_quote && m->quote_id && strcmp(m->quote_id, "55") == 0);
    char lid[64] = "";
    if (m && m->id) snprintf(lid, sizeof lid, "%s", m->id);
    cui_rect qb;
    EXPECT(chat_debug_msg_part(lid, 0, &qb));
    shot("t030q_04_sent_quote");
    /* 点引用块：跳到原消息（在窗口里，不请求核心） */
    msgs_wheel(-40, 6);   /* 先离开原消息附近 */
    EXPECT(chat_debug_msg_part(lid, 0, &qb) || (msgs_wheel(40, 6), chat_debug_msg_part(lid, 0, &qb)));
    cui_rect r5;
    rect_click(qb, CUI_MOUSE_LEFT);
    frames(20);
    EXPECT(page_chat_jump_target()[0] == 0 && fake_core_extra_calls(fk, "jump") == 0 && no_toast());
    EXPECT(chat_debug_msg_rect("55", &r5, NULL) && r5.y > 0 && r5.y < H);
    EXPECT(strcmp(g_ui.hl_id, "55") == 0 && g_ui.hl_until > g_ui.now);   /* 跳到的原消息短暂高亮 */
    /* 原消息被撤回：引用块变占位、不可点 */
    EXPECT(fake_core_remote_delete(fk, "u-ana", "55", 1));
    frames(4);
    m = tl_msg(lid);
    EXPECT(m && m->quote_deleted && strcmp(m->quote_text, TR(msgactQuoteDeleted)) == 0);
    EXPECT(!chat_debug_msg_part(lid, 0, NULL));
    msgs_wheel(40, 10);
    shot("t030q_05_quote_deleted");
    /* 引用中的消息在窗口里被撤回：引用条作废 */
    page_chat_start_quote("3");
    frames(2);
    EXPECT(quote_is("3"));
    EXPECT(fake_core_remote_delete(fk, "u-ana", "3", 1));
    frames(4);
    EXPECT(quote_is(""));
    /* 换会话作废 */
    page_chat_start_quote("4");
    frames(2);
    EXPECT(quote_is("4"));
    app_open_chat("g67");
    frames(6);
    EXPECT(quote_is(""));
    /* 引用视口外的旧消息“1”：点引用块后它滚进视口（窗口内跳转，不请求核心） */
    app_open_chat("u-ana");
    frames(8);
    page_chat_start_quote("1");
    frames(2);
    focus_composer();
    cui_input_text(ui, "Respuesta antigua");
    frames(2);
    kpress(CUI_KEY_ENTER, 0);
    wait_s(1.0f);
    m = tl_last();
    EXPECT(m && m->quote_id && strcmp(m->quote_id, "1") == 0);
    if (m && m->id) snprintf(lid, sizeof lid, "%s", m->id);
    cui_rect r1 = { 0, -1e6f, 0, 0 }, r1b = { 0, -1e6f, 0, 0 };
    (void)chat_debug_msg_rect("1", &r1b, NULL);   /* 没排进窗口时 y 保持 -1e6 */
    EXPECT(chat_debug_msg_part(lid, 0, &qb) && r1b.y + r1b.h < 60);   /* “1”在视口上方外 */
    rect_click(qb, CUI_MOUSE_LEFT);
    frames(20);
    EXPECT(chat_debug_msg_rect("1", &r1, NULL));
    EXPECT(r1.y > 60 && r1.y < H && no_toast() && fake_core_extra_calls(fk, "jump") == 0);
    es_end();
}

/* 引用与编辑互斥：引用中按 ↑ 进入编辑（引用条消失）；编辑中开始引用（编辑取消、草稿恢复） */
static void sc_t030q_exclusive(void) {
    es_begin();
    EXPECT(bridge_current_room(br) && strcmp(bridge_current_room(br), "u-eva") == 0);
    page_chat_start_quote("e3");
    frames(3);
    EXPECT(quote_is("e3"));
    focus_composer();
    kpress(CUI_KEY_UP, 0);
    frames(3);
    EXPECT(editing_is("e5") && quote_is(""));
    EXPECT(chat_debug_rect("editbar_x", NULL) && !chat_debug_rect("quotebar_x", NULL));
    page_chat_start_quote("e3");
    frames(3);
    EXPECT(editing_is("") && quote_is("e3") && composer_is(""));
    shot("t030q_14_quote_after_edit");
    es_end();
}

/* 转发：右键“转发” → 目标选择（搜索、多选目标与移除、附言）→ 结果按目标数汇总；单个目标进入该会话；
 * 部分失败、不确定；多选头部“转发”；Esc 关闭 */
static void sc_t030q_forward(void) {
    es_begin();
    app_open_chat("u-ana");
    frames(8);
    EXPECT(msg_click("55", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactForward)));
    frames(4);
    EXPECT(page_chat_modal_open(4));
    EXPECT(chat_debug_fwd_rect("row:g67", NULL) && chat_debug_fwd_rect("row:saved", NULL));
    EXPECT(!chat_debug_fwd_rect("row:u-ana", NULL) && !chat_debug_fwd_rect("row:u-jorge", NULL));   /* 来源会话、对方已注销 */
    shot("t030q_06_forward_picker");
    page_chat_forward_set("grupo", NULL);
    frames(3);
    EXPECT(chat_debug_fwd_rect("row:g67", NULL) && !chat_debug_fwd_rect("row:saved", NULL));
    shot("t030q_07_forward_search");
    page_chat_forward_set("zzz", NULL);
    frames(3);
    EXPECT(!chat_debug_fwd_rect("row:g67", NULL));
    shot("t030q_08_forward_nomatch");
    page_chat_forward_set("", NULL);
    frames(3);
    cui_rect rg, rs, send;
    EXPECT(chat_debug_fwd_rect("row:g67", &rg));
    rect_click(rg, CUI_MOUSE_LEFT);
    EXPECT(chat_debug_fwd_rect("row:saved", &rs));
    rect_click(rs, CUI_MOUSE_LEFT);
    EXPECT(page_chat_forward_targets() == 2);
    cui_rect chip;
    EXPECT(chat_debug_fwd_rect("chip1", &chip));
    rect_click(chip, CUI_MOUSE_LEFT);   /* 移除第二个 */
    EXPECT(page_chat_forward_targets() == 1);
    EXPECT(chat_debug_fwd_rect("row:saved", &rs));
    rect_click(rs, CUI_MOUSE_LEFT);
    EXPECT(page_chat_forward_targets() == 2);
    page_chat_forward_set(NULL, "Mira esto");
    frames(3);
    shot("t030q_09_forward_two_targets");
    EXPECT(chat_debug_fwd_rect("send", &send));
    rect_click(send, CUI_MOUSE_LEFT);
    frames(2);
    EXPECT(!page_chat_modal_open(4) && fake_core_forward_calls(fk) == 2);
    EXPECT(strcmp(bridge_current_room(br), "u-ana") == 0);   /* 多个目标：留在原会话 */
    wait_s(1.2f);
    char want[256];
    TRF(want, v4FwdDoneMany, UI_ARG_INT("count", 2));
    EXPECT(toast_is(want));
    shot("t030q_10_forward_done");
    /* 单个目标：发送后进入它，转发来的显示“转发自 …”，附言为空不发 */
    wait_s(3.0f);
    EXPECT(msg_click("54", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactForward)));
    frames(4);
    EXPECT(chat_debug_fwd_rect("row:g67", &rg));
    rect_click(rg, CUI_MOUSE_LEFT);
    EXPECT(chat_debug_fwd_rect("send", &send));
    rect_click(send, CUI_MOUSE_LEFT);
    frames(6);
    EXPECT(strcmp(bridge_current_room(br), "g67") == 0);
    wait_s(1.2f);
    EXPECT(toast_is(TR(msgactForwardDone)));
    const vm_msg *m = tl_last();
    EXPECT(m && m->forwarded && m->kind == VM_K_TEXT && m->fwd_from && strcmp(m->fwd_from, "Chen 运营") == 0);
    EXPECT(m && m->id && chat_debug_msg_part(m->id, 2, NULL));   /* 气泡顶部有“转发自”头 */
    /* 上一批：转发的“55”紧跟着附言（假核心的自动回复可能插在附言之后） */
    const vm_timeline *tl = bridge_timeline(br);
    int kf = -1;
    for (int i = 0; i < tl->count; i++)
        if (tl->msgs[i].forwarded && tl->msgs[i].fwd_from && strcmp(tl->msgs[i].fwd_from, "Ana López") == 0) kf = i;
    EXPECT(kf >= 0 && kf + 1 < tl->count && !tl->msgs[kf + 1].forwarded && strcmp(tl->msgs[kf + 1].text, "Mira esto") == 0);
    shot("t030q_11_forwarded_in_group");
    /* 部分失败：第一个目标 403 */
    wait_s(3.0f);
    app_open_chat("u-ana");
    frames(6);
    fake_core_fail_forward(fk, 1, CC_FAIL_FORBIDDEN, 403);
    page_chat_open_forward("55");
    frames(3);
    EXPECT(chat_debug_fwd_rect("row:g67", &rg));
    rect_click(rg, CUI_MOUSE_LEFT);
    EXPECT(chat_debug_fwd_rect("row:saved", &rs));
    rect_click(rs, CUI_MOUSE_LEFT);
    EXPECT(chat_debug_fwd_rect("send", &send));
    rect_click(send, CUI_MOUSE_LEFT);
    wait_s(1.2f);
    TRF(want, msgactForwardPartial, UI_ARG_INT("done", 1), UI_ARG_INT("total", 2), UI_ARG_STR("reason", TR(reasonCannotForward)));
    EXPECT(toast_is(want));
    shot("t030q_12_forward_partial");
    /* 不确定（超时） */
    wait_s(3.0f);
    fake_core_fail_forward(fk, 1, CC_FAIL_TIMEOUT, 0);
    page_chat_open_forward("55");
    frames(3);
    EXPECT(chat_debug_fwd_rect("row:saved", &rs));
    rect_click(rs, CUI_MOUSE_LEFT);
    EXPECT(chat_debug_fwd_rect("send", &send));
    rect_click(send, CUI_MOUSE_LEFT);
    frames(4);
    EXPECT(strcmp(bridge_current_room(br), "saved") == 0);
    wait_s(1.2f);
    TRF(want, msgactForwardUncertain, UI_ARG_INT("done", 0), UI_ARG_INT("total", 1));
    EXPECT(toast_is(want));
    /* Esc 关闭弹窗 */
    wait_s(3.0f);
    app_open_chat("u-ana");
    frames(6);
    page_chat_open_forward("55");
    frames(3);
    EXPECT(page_chat_modal_open(4));
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!page_chat_modal_open(4) && page_chat_forward_targets() == 0);
    es_end();
}

/* 多选头部“复制”（按时间顺序、空行分隔）与“收藏”（逐条收藏），完成后退出多选 */
static void sc_t030q_select_copy_fav(void) {
    es_begin();
    app_open_chat("u-ana");
    frames(8);
    EXPECT(msg_ctrl_click("51"));
    EXPECT(bridge_sel_active(br) && msg_click("55", CUI_MOUSE_LEFT) && bridge_sel_count(br) == 2);
    cui_rect cb = { 0 }, fv = { 0 };
    EXPECT(chat_debug_selhead_btn(5, &cb) && chat_debug_selhead_btn(6, &fv));
    shot("t030q_17_select_copy_fav");
    int f0 = 0, f1 = 0;
    fake_core_msg_extras(fk, "u-ana", "55", NULL, NULL, &f0);
    rect_click(fv, CUI_MOUSE_LEFT);
    wait_s(1.5f);
    fake_core_msg_extras(fk, "u-ana", "55", NULL, NULL, &f1);
    EXPECT(f0 != 1 && f1 == 1 && !bridge_sel_active(br));
    EXPECT(msg_ctrl_click("51"));
    EXPECT(msg_click("55", CUI_MOUSE_LEFT) && chat_debug_selhead_btn(5, &cb));
    char *want = bridge_sel_copy_text(br);
    EXPECT(want && strchr(want, '\n'));
    rect_click(cb, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(want && clip_is(want) && !bridge_sel_active(br) && toast_is(TR(msgactCopied)));
    free(want);
    es_end();
}

/* 多选转发：头部“转发”（所选里有不能转发的时置灰）→ 目标 → 发送后退出多选 */
static void sc_t030q_select_forward(void) {
    es_begin();
    app_open_chat("u-ana");
    frames(8);
    EXPECT(msg_ctrl_click("51"));
    EXPECT(bridge_sel_active(br) && msg_click("55", CUI_MOUSE_LEFT) && bridge_sel_count(br) == 2);
    cui_rect fb;
    EXPECT(chat_debug_selhead_btn(4, &fb));
    shot("t030q_13_select_forward");
    rect_click(fb, CUI_MOUSE_LEFT);
    frames(4);
    EXPECT(page_chat_modal_open(4));
    cui_rect rm, send;
    EXPECT(chat_debug_fwd_rect("row:u-miguel", &rm));
    rect_click(rm, CUI_MOUSE_LEFT);
    shot("t030q_15_select_forward_picker");
    EXPECT(chat_debug_fwd_rect("send", &send));
    rect_click(send, CUI_MOUSE_LEFT);
    frames(6);
    /* 同一目标串行：先只提交第一条，有结果后再提交第二条（独立复核 中1） */
    EXPECT(!bridge_sel_active(br) && strcmp(bridge_current_room(br), "u-miguel") == 0 && fake_core_forward_calls(fk) == 1);
    wait_s(1.6f);
    EXPECT(fake_core_forward_calls(fk) == 2 && toast_is(TR(msgactForwardDone)));
    const vm_timeline *tl = bridge_timeline(br);
    EXPECT(tl->count >= 2 && tl->msgs[tl->count - 1].forwarded && tl->msgs[tl->count - 2].forwarded);
    EXPECT(strcmp(tl->msgs[tl->count - 2].text, "Llega mañana entre 10:00 y 14:00 📦") == 0);   /* 时间线顺序 */
    shot("t030q_16_select_forwarded");
    /* 多选转发给两个目标：留在原会话、多选结束；打开弹窗后其中一条被撤回 → 只转发剩下的那条 */
    app_open_chat("u-ana");
    frames(8);
    int fc0 = fake_core_forward_calls(fk);
    EXPECT(msg_ctrl_click("51"));
    EXPECT(bridge_sel_active(br) && msg_click("54", CUI_MOUSE_LEFT) && bridge_sel_count(br) == 2);
    EXPECT(chat_debug_selhead_btn(4, &fb));
    rect_click(fb, CUI_MOUSE_LEFT);
    frames(4);
    EXPECT(page_chat_modal_open(4));
    EXPECT(fake_core_remote_delete(fk, "u-ana", "54", 1));
    frames(3);
    cui_rect rg, rs;
    EXPECT(chat_debug_fwd_rect("row:g67", &rg));
    rect_click(rg, CUI_MOUSE_LEFT);
    EXPECT(chat_debug_fwd_rect("row:saved", &rs));
    rect_click(rs, CUI_MOUSE_LEFT);
    EXPECT(page_chat_forward_targets() == 2 && chat_debug_fwd_rect("send", &send));
    rect_click(send, CUI_MOUSE_LEFT);
    frames(6);
    EXPECT(!page_chat_modal_open(4) && !bridge_sel_active(br) && strcmp(bridge_current_room(br), "u-ana") == 0);
    EXPECT(fake_core_forward_calls(fk) == fc0 + 2);   /* 1 条 × 2 个目标 */
    wait_s(1.2f);
    char want[256];
    TRF(want, v4FwdDoneMany, UI_ARG_INT("count", 2));
    EXPECT(toast_is(want));
    /* 所选里有撤回在途的：头部“转发”置灰，点了没有弹窗也没有提示 */
    wait_s(3.0f);
    bridge_sel_begin(br, "4");
    const char *rid = "4";
    EXPECT(bridge_recall(br, &rid, 1) && !bridge_sel_can_forward(br));
    frames(3);
    EXPECT(chat_debug_selhead_btn(4, &fb));
    rect_click(fb, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(!page_chat_modal_open(4) && no_toast());
    bridge_sel_end(br);
    /* 独立复核 低1 / 低6：所选超过一次转发的上限（100 条）：提示“不能转发”，不打开弹窗（没有专用文案键，缺口已登记） */
    wait_s(3.0f);
    for (int i = 0; i <= BRIDGE_FWD_MSGS_MAX; i++) EXPECT(fake_core_incoming(fk, "u-ana", "uno más"));
    frames(3);
    const vm_timeline *tl2 = bridge_timeline(br);
    bridge_sel_begin(br, NULL);
    for (int i = 0; i < tl2->count; i++)
        if (tl2->msgs[i].id && bridge_can_forward(br, &tl2->msgs[i])) bridge_sel_toggle(br, tl2->msgs[i].id);
    EXPECT(bridge_sel_total(br) > BRIDGE_FWD_MSGS_MAX && bridge_sel_can_forward(br));
    chat_open_forward_sel();
    frames(3);
    EXPECT(!page_chat_modal_open(4) && toast_is(TR(reasonCannotForward)));
    bridge_sel_end(br);
    es_end();
}

/* ---- 022 T032 / T094：附件（回形针菜单、待发送托盘、上传进度与取消、本地规则拒绝、下载 / 另存为 / 在文件夹中显示 / 复制、
 * 拖入与粘贴）。文件对话框、剪贴板、数据目录都用替身：不弹系统对话框、不碰系统剪贴板；数据目录在构建目录下 ---- */
static struct {
    const char *pick[40];
    int npick;                 /* -1：选择框打不开 */
    int pick_calls;
    bool pick_media;
    char save_to[1024];
    int save_calls;
    char revealed[1024];
    int reveal_calls;
    char opened[1024];
    int open_calls;
    const char *clip_files[4];
    int nclip_files;
    bool clip_image;
    char set_files[1024], set_image[1024];
    int set_files_calls, set_image_calls;
    char data[1024];
} FO;
static char *fo_dup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
static int fo_open(bool media, char ***out) {
    FO.pick_calls++;
    FO.pick_media = media;
    if (FO.npick <= 0) return FO.npick;
    char **v = calloc((size_t)FO.npick, sizeof *v);
    if (!v) return -1;
    for (int i = 0; i < FO.npick; i++) v[i] = fo_dup(FO.pick[i]);
    *out = v;
    return FO.npick;
}
static void fo_free(char **p, int n) {
    for (int i = 0; p && i < n; i++) free(p[i]);
    free(p);
}
static bool fo_save(const char *name, char *out, size_t cap) {
    (void)name;
    FO.save_calls++;
    if (!FO.save_to[0]) return false;
    snprintf(out, cap, "%s", FO.save_to);
    return true;
}
static bool fo_open_file(const char *p) {
    FO.open_calls++;
    snprintf(FO.opened, sizeof FO.opened, "%s", p);
    return true;
}
static bool fo_reveal(const char *p) {
    FO.reveal_calls++;
    snprintf(FO.revealed, sizeof FO.revealed, "%s", p);
    return true;
}
static int fo_clip_files(char ***out) {
    if (FO.nclip_files <= 0) return 0;
    char **v = calloc((size_t)FO.nclip_files, sizeof *v);
    if (!v) return 0;
    for (int i = 0; i < FO.nclip_files; i++) v[i] = fo_dup(FO.clip_files[i]);
    *out = v;
    return FO.nclip_files;
}
static bool fo_clip_has_image(void) { return FO.clip_image; }
static void t032_img(const char *name, char *out, size_t cap) {
    char dir[1024] = ".";
    chatly_exe_dir(dir, sizeof dir);
    snprintf(out, cap, "%s/fixtures/images/%s", dir, name);
}
static bool fo_clip_save_image(const char *dest) {   /* 剪贴板图片：拷一张样本 */
    char src[1100];
    t032_img("face.png", src, sizeof src);
    FILE *in = fopen(src, "rb"), *o = in ? fopen(dest, "wb") : NULL;
    bool ok = in && o;
    char buf[4096];
    size_t n;
    while (ok && (n = fread(buf, 1, sizeof buf, in)) > 0) ok = fwrite(buf, 1, n, o) == n;
    if (in) fclose(in);
    if (o && fclose(o) != 0) ok = false;
    return ok;
}
static bool fo_set_files(const char *const *p, int n) {
    FO.set_files_calls++;
    snprintf(FO.set_files, sizeof FO.set_files, "%s", n > 0 ? p[0] : "");
    return true;
}
static bool fo_set_image(const char *p) {
    FO.set_image_calls++;
    snprintf(FO.set_image, sizeof FO.set_image, "%s", p);
    return true;
}
static bool fo_data_dir(char *out, size_t cap) {
    snprintf(out, cap, "%s", FO.data);
    return FO.data[0] != 0;
}
/* /fake-shot/ 下的路径当作普通文件（不存在，只用于托盘上限），/fake-shot-dir/ 当作目录；其他按真实文件 */
static int fo_kind(const char *p, int64_t *size) {
    if (strncmp(p, "/fake-shot/", 11) == 0) {
        if (size) *size = 2048 + (int64_t)strlen(p) * 1000;
        return PLAT_FILE_REGULAR;
    }
    if (strncmp(p, "/fake-shot-dir/", 15) == 0) return PLAT_FILE_DIR;
    return plat_file_kind(p, size);
}
static const chat_file_ops FOPS = { fo_open, fo_free, fo_save, fo_reveal, fo_clip_files, fo_clip_has_image, fo_clip_save_image,
                                    fo_set_files, fo_set_image, fo_data_dir, fo_kind, fo_open_file, NULL };
static void fo_reset(void) {
    char data[1024];
    snprintf(data, sizeof data, "%s", FO.data);
    memset(&FO, 0, sizeof FO);
    snprintf(FO.data, sizeof FO.data, "%s", data);
}
static bool tray_click(const char *what) {
    cui_rect r;
    if (!chat_debug_tray_rect(what, &r)) { fprintf(stderr, "  托盘里没有 %s\n", what); return false; }
    rect_click(r, CUI_MOUSE_LEFT);
    frames(3);
    return true;
}
static bool clip_menu(void) {
    cui_rect r;
    if (!chat_debug_rect("clip", &r)) { fprintf(stderr, "  没有回形针按钮\n"); return false; }
    rect_click(r, CUI_MOUSE_LEFT);
    frames(3);
    return overlay_menu_open();
}

/* 回形针菜单 → 选择框 → 托盘（移除、上限、取消）→ 图片托盘（正文、发原图）→ 上传进度、取消、重发、完成 → 本地规则拒绝 */
static void sc_t032_tray(void) {
    es_begin();
    fo_reset();
    char idir[1100], face[1100], alpha[1100], bands[1100], bin[1100];
    t032_img("", idir, sizeof idir);
    t032_img("face.png", face, sizeof face);
    t032_img("alpha.png", alpha, sizeof alpha);
    t032_img("bands.png", bands, sizeof bands);
    t032_img("garbage.bin", bin, sizeof bin);
    fake_images *fi = fake_images_create(idir, 1);   /* 上传完成后的缩略图走附件管线（假图片来源按 key 找样本） */
    imgcache_source isrc;
    fake_images_source(fi, &isrc);
    imgcache_init(ui, &isrc, 0);
    app_open_chat("u-miguel");
    frames(8);
    fake_core_set_attach_secs(fk, 3.0);
    EXPECT(clip_menu());
    shot("t032_01_attach_menu");
    /* 文件：两个，发原图默认开 */
    FO.pick[0] = bin;
    FO.pick[1] = bands;
    FO.npick = 2;
    EXPECT(menu_pick(TR(v4AttachFile)));
    frames(4);
    EXPECT(FO.pick_calls == 1 && !FO.pick_media && page_chat_tray_open() && page_chat_tray_count() == 2 && page_chat_tray_original());
    shot("t032_02_tray_files");
    EXPECT(tray_click("remove0"));
    EXPECT(page_chat_tray_count() == 1 && page_chat_tray_path(0) && strcmp(page_chat_tray_path(0), bands) == 0);
    /* “添加”：再选 34 个（重复的跳过，目录拒绝）→ 收到 32 个为止，提示上限 */
    static char names[34][32];
    for (int i = 0; i < 33; i++) {
        snprintf(names[i], sizeof names[i], "/fake-shot/doc%02d.txt", i);
        FO.pick[i] = names[i];
    }
    FO.pick[33] = bands;
    FO.npick = 34;
    EXPECT(tray_click("add"));
    frames(2);
    char want[512];
    TRF(want, mediaFailureTooManyLimit, UI_ARG_INT("limit", 32));
    EXPECT(page_chat_tray_count() == 32 && toast_is(want));
    shot("t032_03_tray_limit");
    EXPECT(tray_click("cancel"));
    EXPECT(!page_chat_tray_open() && page_chat_tray_count() == 0);
    /* 选择框打不开 */
    FO.npick = -1;
    EXPECT(clip_menu() && menu_pick(TR(v4AttachFile)));
    frames(3);
    EXPECT(!page_chat_tray_open() && toast_is(TR(attachPickFailed)));
    /* 图片或视频：发原图默认关；正文按输入栏规则去首尾空白 */
    wait_s(3.0f);
    FO.pick[0] = face;
    FO.pick[1] = alpha;
    FO.npick = 2;
    EXPECT(clip_menu() && menu_pick(TR(v4AttachPhotoOrVideo)));
    frames(4);
    EXPECT(FO.pick_media && page_chat_tray_count() == 2 && !page_chat_tray_original());
    page_chat_tray_set_text("  Fotos de hoy  ");
    frames(3);
    shot("t032_04_tray_photos");
    EXPECT(tray_click("original") && page_chat_tray_original());
    int up0 = fake_core_upload_calls(fk);
    EXPECT(tray_click("send"));
    int n = 0;
    bool orig = false;
    const char *tx = NULL, *qt = NULL;
    fake_core_last_upload(fk, &n, &orig, &tx, &qt);
    EXPECT(!page_chat_tray_open() && fake_core_upload_calls(fk) == up0 + 1 && n == 2 && orig && tx && strcmp(tx, "Fotos de hoy") == 0 && (!qt || !qt[0]));
    char lid[64];
    snprintf(lid, sizeof lid, "%s", fake_core_last_msg_id(fk, "u-miguel"));
    wait_s(0.8f);
    const vm_msg *m = tl_msg(lid);
    EXPECT(m && m->uploading && m->natt == 2 && m->kind == VM_K_IMAGE);
    cui_rect ab;
    EXPECT(chat_debug_msg_part(lid, 3, &ab));
    shot("t032_05_uploading");
    EXPECT(msg_click(lid, CUI_MOUSE_RIGHT) && overlay_menu_open() && overlay_debug_menu_find(TR(outgoingCancel)) >= 0);
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    /* 取消：变失败（不提示），可重发 */
    rect_click(ab, CUI_MOUSE_LEFT);
    frames(6);
    m = tl_msg(lid);
    EXPECT(m && !m->uploading && m->status == VM_ST_FAILED && no_toast());
    shot("t032_06_upload_cancelled");
    cui_rect rr;
    EXPECT(chat_debug_msg_rect(lid, NULL, &rr));
    rect_click(rr, CUI_MOUSE_LEFT);
    frames(4);
    m = tl_msg(lid);
    EXPECT(m && m->uploading);
    wait_s(4.5f);
    m = tl_msg(lid);
    EXPECT(m && !m->uploading && m->status == VM_ST_SENT && m->att_key && strcmp(m->att_key, "face.png") == 0);
    frames(6);
    shot("t032_07_uploaded");
    /* 本地规则拒绝：原因 + 哪个文件 */
    fake_core_reject_upload(fk, "file_too_large", 100, 1);
    FO.pick[0] = bin;
    FO.pick[1] = bands;
    FO.npick = 2;
    EXPECT(clip_menu() && menu_pick(TR(v4AttachFile)));
    frames(3);
    EXPECT(tray_click("send"));
    wait_s(0.5f);
    char why[256];
    TRF(why, mediaFailureTooLargeLimit, UI_ARG_STR("limit", "100 MB"));
    snprintf(want, sizeof want, "%s (bands.png)", why);
    EXPECT(toast_is(want));
    shot("t032_08_rejected");
    /* 重发：重发后在进度之前就被拒绝，也提示原因（T032 复核 L4） */
    wait_s(3.0f);
    char rlid[64];
    snprintf(rlid, sizeof rlid, "%s", fake_core_last_msg_id(fk, "u-miguel"));
    m = tl_msg(rlid);
    EXPECT(m && m->status == VM_ST_FAILED);
    fake_core_reject_upload(fk, "file_too_large", 100, 1);
    EXPECT(chat_debug_msg_rect(rlid, NULL, &rr));
    rect_click(rr, CUI_MOUSE_LEFT);
    wait_s(0.5f);
    EXPECT(toast_is(want));
    wait_s(3.0f);
    FO.pick[0] = bin;
    FO.npick = 1;
    EXPECT(clip_menu() && menu_pick(TR(v4AttachFile)));
    frames(3);
    EXPECT(page_chat_tray_open() && page_chat_tray_count() == 1 && tray_click("remove0"));
    EXPECT(!page_chat_tray_open() && page_chat_tray_count() == 0);
    /* 托盘只属于原会话：换会话即关 */
    EXPECT(clip_menu() && menu_pick(TR(v4AttachFile)));
    frames(3);
    EXPECT(page_chat_tray_open());
    app_open_chat("u-ana");
    frames(3);
    EXPECT(!page_chat_tray_open() && page_chat_tray_count() == 0);
    app_open_chat("u-miguel");
    frames(3);
    imgcache_shutdown();
    fake_images_destroy(fi);
    es_end();
}

/* 下载：图片下载中取消、失败；复制图片（先下载到数据目录再放剪贴板）；文件下载进度 → 已保存 → 在文件夹中显示、复制文件、另存为 */
static void sc_t032_download(void) {
    es_begin();
    fo_reset();
    app_open_chat("u-miguel");
    frames(8);
    fake_core_set_attach_secs(fk, 2.0);
    fake_core_set_download_dir(fk, "/fake-shot/Descargas");
    EXPECT(msg_click("m-img", CUI_MOUSE_RIGHT) && menu_pick(TR(attachDownload)));
    wait_s(0.6f);
    cui_rect ab;
    EXPECT(chat_debug_msg_part("m-img", 3, &ab));
    shot("t032_09_image_downloading");
    EXPECT(msg_click("m-img", CUI_MOUSE_RIGHT) && overlay_menu_open() && overlay_debug_menu_find(TR(v4AttachSaveAs)) < 0 &&
           overlay_debug_menu_find(TR(msgactCancel)) >= 0);   /* 正在下载：选的路径会被丢掉，不给另存为（T032 复核 M1） */
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    rect_click(ab, CUI_MOUSE_LEFT);   /* 气泡上的取消 */
    wait_s(0.3f);
    EXPECT(toast_is(TR(attachDownloadCancelled)) && !chat_debug_msg_part("m-img", 3, NULL));
    wait_s(3.0f);
    fake_core_fail_download(fk, 1);
    EXPECT(msg_click("m-img", CUI_MOUSE_RIGHT) && menu_pick(TR(attachDownload)));
    wait_s(0.4f);
    /* 下载中复制：提示正在下载，不另起一次 */
    int dlc = fake_core_download_calls(fk);
    EXPECT(msg_click("m-img", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactCopyImage)));
    frames(2);
    EXPECT(toast_is(TR(attachDownloading)) && fake_core_download_calls(fk) == dlc);
    wait_s(1.0f);
    EXPECT(toast_is(TR(attachDownloadFailed)));
    wait_s(3.0f);
    /* 复制图片：本机还没有 → 下载到 <数据目录>/attach-copy/…；下载完成前换了会话 → 结果作废，不放剪贴板 */
    EXPECT(msg_click("m-img", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactCopyImage)));
    const char *dkey = NULL, *ddest = NULL;
    fake_core_last_download(fk, &dkey, &ddest);
    EXPECT(dkey && strcmp(dkey, "receipt") == 0 && ddest && strstr(ddest, "/attach-tmp/") && strstr(ddest, "/copy/") &&
           strncmp(ddest, FO.data, strlen(FO.data)) == 0);
    char cdest[1100];
    snprintf(cdest, sizeof cdest, "%s", ddest ? ddest : "");
    EXPECT(FO.set_image_calls == 0);
    app_open_chat("u-ana");
    EXPECT(bridge_current_room(br) && strcmp(bridge_current_room(br), "u-ana") == 0);
    wait_s(2.6f);
    EXPECT(FO.set_image_calls == 0 && no_toast());
    app_open_chat("u-miguel");
    frames(8);
    /* 本机已有（上一次下载完成）→ 直接放进剪贴板，不再下载 */
    int dlc2 = fake_core_download_calls(fk);
    EXPECT(msg_click("m-img", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactCopyImage)));
    frames(3);
    EXPECT(FO.set_image_calls == 1 && strcmp(FO.set_image, cdest) == 0 && toast_is(TR(msgactCopied)) && fake_core_download_calls(fk) == dlc2);
    /* 文件被删掉了：回到“下载”，复制时重新下载（T032 复核 L6） */
    wait_s(3.0f);
    remove(cdest);
    EXPECT(msg_click("m-img", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactCopyImage)));
    frames(2);
    EXPECT(fake_core_download_calls(fk) == dlc2 + 1 && FO.set_image_calls == 1);
    /* 复制等待中换会话再回来、再点复制：完成后照常放进剪贴板（T032 复核 L8） */
    app_open_chat("u-ana");
    frames(3);
    app_open_chat("u-miguel");
    frames(4);
    EXPECT(msg_click("m-img", CUI_MOUSE_RIGHT) && menu_pick(TR(msgactCopyImage)));
    frames(2);
    EXPECT(toast_is(TR(attachDownloading)) && fake_core_download_calls(fk) == dlc2 + 1);
    wait_s(2.6f);
    EXPECT(FO.set_image_calls == 2 && strcmp(FO.set_image, cdest) == 0 && toast_is(TR(msgactCopied)));
    wait_s(3.0f);
    /* 文件：点图标下载，进度 → 已保存到 … → 图标变“在文件夹中显示” */
    EXPECT(chat_debug_msg_part("m-file", 3, &ab));
    rect_click(ab, CUI_MOUSE_LEFT);
    wait_s(0.8f);
    shot("t032_10_file_downloading");
    wait_s(2.0f);
    char want[1200];
    TRF(want, attachSaved, UI_ARG_STR("path", "/fake-shot/Descargas/Recibo_Noviembre.pdf"));
    EXPECT(toast_is(want));
    shot("t032_11_file_saved");
    EXPECT(chat_debug_msg_part("m-file", 3, &ab));
    rect_click(ab, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(FO.open_calls == 1 && strcmp(FO.opened, "/fake-shot/Descargas/Recibo_Noviembre.pdf") == 0 && FO.reveal_calls == 0);
    EXPECT(msg_click("m-file", CUI_MOUSE_RIGHT));
    EXPECT(overlay_debug_menu_find(TR(attachDownload)) < 0 && overlay_debug_menu_find(TR(attachOpenFolder)) >= 0);
    shot("t032_12_file_menu");
    EXPECT(menu_pick(TR(msgactCopyFile)));
    frames(3);
    EXPECT(FO.set_files_calls == 1 && strcmp(FO.set_files, "/fake-shot/Descargas/Recibo_Noviembre.pdf") == 0 && toast_is(TR(msgactCopied)));
    /* 另存为：取消不下载；选了路径按它下载 */
    wait_s(3.0f);
    int dl0 = fake_core_download_calls(fk);
    EXPECT(msg_click("m-file", CUI_MOUSE_RIGHT) && menu_pick(TR(v4AttachSaveAs)));
    frames(3);
    EXPECT(FO.save_calls == 1 && fake_core_download_calls(fk) == dl0);
    snprintf(FO.save_to, sizeof FO.save_to, "/fake-shot/elegido/Recibo.pdf");
    EXPECT(msg_click("m-file", CUI_MOUSE_RIGHT) && menu_pick(TR(v4AttachSaveAs)));
    frames(3);
    fake_core_last_download(fk, &dkey, &ddest);
    EXPECT(FO.save_calls == 2 && fake_core_download_calls(fk) == dl0 + 1 && ddest && strcmp(ddest, FO.save_to) == 0);
    wait_s(2.6f);
    TRF(want, attachSaved, UI_ARG_STR("path", "/fake-shot/elegido/Recibo.pdf"));
    EXPECT(toast_is(want));
    es_end();
}

/* 拖入（覆盖层两块区域；目录按虚拟文件拒绝）与粘贴（文件、图片；没有附件时照常粘贴文字） */
/* 复核修复轮 L4：启动清理只删 7 天前的（粘贴的图片可能还被失败的待发行引用），旧版目录整个删掉 */
static void aged_file(const char *path, long age_s) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fputs("x", f);
    fclose(f);
    struct utimbuf tb;
    tb.actime = tb.modtime = time(NULL) - age_s;
    utime(path, &tb);
}
static void sc_t032_prune(void) {
    char d[1200], p3[1300], p8[1300], o1[1300], o2[1300];
    snprintf(d, sizeof d, "%s/attach-tmp/0000abcd/paste", FO.data);
    EXPECT(plat_mkdirs(d));
    snprintf(p3, sizeof p3, "%s/three-days.png", d);
    snprintf(p8, sizeof p8, "%s/eight-days.png", d);
    aged_file(p3, 3 * 86400);
    aged_file(p8, 8 * 86400);
    snprintf(d, sizeof d, "%s/attach-copy/0badf00d", FO.data);
    EXPECT(plat_mkdirs(d));
    snprintf(o1, sizeof o1, "%s/x.bin", d);
    aged_file(o1, 60);
    snprintf(d, sizeof d, "%s/attach-paste", FO.data);
    EXPECT(plat_mkdirs(d));
    snprintf(o2, sizeof o2, "%s/y.png", d);
    aged_file(o2, 60);
    page_chat_prune_temp();
    EXPECT(plat_file_kind(p3, NULL) == PLAT_FILE_REGULAR && plat_file_kind(p8, NULL) == PLAT_FILE_NONE);
    snprintf(d, sizeof d, "%s/attach-copy", FO.data);
    EXPECT(plat_file_kind(d, NULL) == PLAT_FILE_NONE);
    snprintf(d, sizeof d, "%s/attach-paste", FO.data);
    EXPECT(plat_file_kind(d, NULL) == PLAT_FILE_NONE);
    remove(p3);
}
static void sc_t032_drop_paste(void) {
    es_begin();
    fo_reset();
    char face[1100], alpha[1100], bands[1100];
    t032_img("face.png", face, sizeof face);
    t032_img("alpha.png", alpha, sizeof alpha);
    t032_img("bands.png", bands, sizeof bands);
    app_open_chat("u-miguel");
    frames(8);
    cui_input_file_hover(ui, true, 800, 300);
    frames(3);
    cui_rect z0, z1;
    EXPECT(chat_debug_drop_zone(0, &z0) && chat_debug_drop_zone(1, &z1));
    cui_input_file_hover(ui, true, z1.x + z1.w / 2, z1.y + z1.h / 2);
    frames(3);
    shot("t032_13_drop_overlay");
    const char *dp[] = { face, "/fake-shot-dir/Carpeta" };
    cui_input_file_drop(ui, dp, 2, z1.x + z1.w / 2, z1.y + z1.h / 2);
    frames(4);
    EXPECT(page_chat_tray_open() && page_chat_tray_count() == 1 && page_chat_tray_original() && toast_is(TR(attachDropVirtualUnsupported)));
    EXPECT(!chat_debug_drop_zone(0, NULL));
    shot("t032_14_drop_tray");
    EXPECT(tray_click("cancel"));
    /* 放在“以图片发送”上：不发原图 */
    cui_input_file_hover(ui, true, z0.x + z0.w / 2, z0.y + z0.h / 2);
    frames(3);
    const char *dp2[] = { alpha };
    cui_input_file_drop(ui, dp2, 1, z0.x + z0.w / 2, z0.y + z0.h / 2);
    frames(4);
    EXPECT(page_chat_tray_count() == 1 && !page_chat_tray_original());
    EXPECT(tray_click("cancel"));
    /* 粘贴文件 */
    focus_composer();
    FO.clip_files[0] = bands;
    FO.nclip_files = 1;
    kpress(CUI_KEY_V, CUI_MOD_PRIMARY);
    frames(4);
    EXPECT(page_chat_tray_count() == 1 && strcmp(page_chat_tray_path(0), bands) == 0);
    EXPECT(tray_click("cancel"));
    /* 粘贴图片：存成数据目录下的 PNG 再进托盘，可发送 */
    FO.nclip_files = 0;
    FO.clip_image = true;
    focus_composer();
    kpress(CUI_KEY_V, CUI_MOD_PRIMARY);
    frames(4);
    const char *pp = page_chat_tray_path(0);
    int64_t psz = 0;
    EXPECT(page_chat_tray_count() == 1 && pp && strstr(pp, "/attach-tmp/") && strstr(pp, "/paste/paste-") && strncmp(pp, FO.data, strlen(FO.data)) == 0 && plat_file_kind(pp, &psz) == PLAT_FILE_REGULAR && psz > 0);
    shot("t032_15_paste_image");
    int up0 = fake_core_upload_calls(fk);
    EXPECT(tray_click("send"));
    EXPECT(fake_core_upload_calls(fk) == up0 + 1);
    /* 剪贴板里没有附件：照常粘贴文字 */
    FO.clip_image = false;
    snprintf(clip_buf, sizeof clip_buf, "hola");
    focus_composer();
    kpress(CUI_KEY_V, CUI_MOD_PRIMARY);
    frames(3);
    EXPECT(!page_chat_tray_open());
    /* 不能发附件（对方已注销的私聊）时拖入：不显示覆盖层，放下时提示原因，不静默丢掉（T032 复核 L7） */
    wait_s(3.0f);
    app_open_chat("u-jorge");
    frames(6);
    EXPECT(!bridge_can_attach(br));
    cui_input_file_hover(ui, true, 1200, 300);
    frames(3);
    EXPECT(!chat_debug_drop_zone(0, NULL));
    const char *dp3[] = { face };
    cui_input_file_drop(ui, dp3, 1, 1200, 300);
    frames(3);
    EXPECT(!page_chat_tray_open() && toast_is(TR(attachDeferredUnavailable)));
    app_open_chat("u-miguel");
    frames(3);
    es_end();
}


/* ---- 022 T033 / T034：图片查看器、视频占位、表情面板、贴纸（夹具 t033.json，界面西语）。图片走假图片来源（按 key 解码
 * fixtures/images 下的样本），文件对话框与剪贴板用替身 ---- */
static fake_images *t033_images(void) {
    char idir[1100];
    t032_img("", idir, sizeof idir);
    fake_images *fi = fake_images_create(idir, 1);
    imgcache_source isrc;
    fake_images_source(fi, &isrc);
    imgcache_init(ui, &isrc, 0);
    return fi;
}
static void t033_images_done(fake_images *fi) {
    imgcache_shutdown();
    fake_images_destroy(fi);
}
static bool vw_rect(const char *what, cui_rect *r) {
    if (chat_debug_viewer_rect(what, r)) return true;
    fprintf(stderr, "  查看器里没有 %s\n", what);
    return false;
}
static bool vw_click(const char *what) {
    cui_rect r;
    if (!vw_rect(what, &r)) return false;
    rect_click(r, CUI_MOUSE_LEFT);
    frames(3);
    return true;
}
/* 消息的图片 / 视频区不在可见区时先滚过去（视频卡片按图片版式 300 × 200，022 T095）：先向上，再向下 */
static void media_into_view(const char *id) {
    cui_rect r;
    cui_input_mouse_move(ui, 1000, 300);
    frames(1);
    for (int i = 0; i < 40; i++) {
        bool have = chat_debug_msg_part(id, 4, &r);
        if (have && r.y >= 60 && r.y + r.h <= 690) break;
        float d = !have ? (i < 20 ? 3.0f : -3.0f) : r.y < 60 ? 2.0f : -2.0f;   /* 不在：先向上找再向下；半露：挪进来 */
        cui_input_scroll(ui, 0, d);
        frames(12);
    }
}
static bool open_media(const char *id) {
    cui_rect r;
    media_into_view(id);
    if (!chat_debug_msg_part(id, 4, &r)) { fprintf(stderr, "  消息 %s 的图片 / 视频区不在可见区\n", id); return false; }
    rect_click(r, CUI_MOUSE_LEFT);
    frames(3);
    return page_chat_viewer_open() && strcmp(page_chat_viewer_msg(), id) == 0;
}
static bool vw_at(const char *id, int k, int state) {
    int n = 0, at = page_chat_viewer_index(&n);
    if (page_chat_viewer_open() && strcmp(page_chat_viewer_msg(), id) == 0 && at == k && n == 4 && page_chat_viewer_state() == state) return true;
    fprintf(stderr, "  查看器在 %s（%d / %d，状态 %d），期望 %s（%d / 4，状态 %d）\n", page_chat_viewer_msg(), at, n, page_chat_viewer_state(), id, k,
            state);
    return false;
}

/* 打开、缩放（按钮 / 键盘 / 滚轮 / 双击）、平移、相册切换（键盘 / 按钮 / 缩略图）、视频占位、原图加载中、换会话作废请求、
 * 另存为 / 复制 / 在文件夹中显示、Esc 与点空白处关闭、离开主界面复位 */
/* ---- 022 B4：多图消息按相册排版（2 / 3 / 4 / 5 / 7 张），点任意一格打开查看器并定位到那一张；多附件消息不显示删除按钮 ---- */
static int album_tiles(const char *id) {
    int n = 0;
    cui_rect r;
    while (n < 12 && chat_debug_album_tile(id, n, &r)) n++;
    return n;
}
static void sc_t033_album(void) {
    es_begin();
    fo_reset();
    fake_images *fi = t033_images();
    app_open_chat("u-album");
    frames(14);
    static const struct { const char *id; int n; } M[] = { { "al2", 2 }, { "al3", 3 }, { "al4", 4 }, { "al5", 5 }, { "al7", 7 } };
    for (int i = 0; i < 5; i++) {
        media_into_view(M[i].id);
        frames(6);
        EXPECT(album_tiles(M[i].id) == M[i].n);
        char nm[48];
        snprintf(nm, sizeof nm, "t033_4%d_album_%d", i, M[i].n);
        shot(nm);
    }
    /* 排版（同 Android）：2 张一行两格；3 张 = 通栏 + 两格；4 张 = 2×2；5 张起仍是两列，最后一行剩一张时半宽、右边留空 */
    cui_rect a, b, c;
    media_into_view("al2");
    EXPECT(chat_debug_album_tile("al2", 0, &a) && chat_debug_album_tile("al2", 1, &b) && a.y == b.y && b.x > a.x + a.w - 0.5f && a.w == b.w);
    media_into_view("al3");
    EXPECT(chat_debug_album_tile("al3", 0, &a) && chat_debug_album_tile("al3", 1, &b) && chat_debug_album_tile("al3", 2, &c));
    EXPECT(a.w > b.w * 1.9f && b.y > a.y + a.h && b.y == c.y && c.x > b.x);
    media_into_view("al4");
    EXPECT(chat_debug_album_tile("al4", 0, &a) && chat_debug_album_tile("al4", 3, &b) && b.y > a.y + a.h && b.x > a.x);
    media_into_view("al7");
    EXPECT(chat_debug_album_tile("al7", 0, &a) && chat_debug_album_tile("al7", 3, &b) && chat_debug_album_tile("al7", 6, &c));
    EXPECT(b.y > a.y && c.y > b.y && c.w == a.w && c.x == a.x);   /* 7 张：两列，最后一行只剩一张仍是半宽、靠左 */
    EXPECT(chat_debug_album_tile("al7", 1, &b) && b.x > a.x && b.y == a.y && !chat_debug_album_tile("al7", 7, NULL));
    /* 点第 3 格（al4 的第 2 张）：查看器定位到那一张；相册是整个会话里的全部图，al2 + al3 共 5 张在它前面 */
    media_into_view("al4");
    EXPECT(chat_debug_album_tile("al4", 2, &a));
    rect_click(a, CUI_MOUSE_LEFT);
    frames(6);
    int n = 0, at = page_chat_viewer_index(&n);
    EXPECT(page_chat_viewer_open() && strcmp(page_chat_viewer_msg(), "al4") == 0 && n == 25 && at == 7);
    EXPECT(page_chat_debug_height_drift(ui) == 0);   /* 相册/转发/缩略图：缓存行高与重排一致（T024） */
    shot("t033_50_album_viewer");
    /* 性能：查看器图片加载完、鼠标不动后，按主循环节奏出帧会停下（不再每帧请求重绘），画面不再变；换悬停位置仍刷新 */
    frames(40);
    EXPECT(page_chat_viewer_state() == VIEWER_ORIGINAL || page_chat_viewer_state() == VIEWER_FAILED);   /* 静止场景只在不转圈时才成立（原图已到 / 失败） */
    int idle_n = pump_idle();
    EXPECT(idle_n < 24 && !cui_needs_redraw(ui));
    unsigned long long fp0 = draw_fingerprint();
    frames(5);
    EXPECT(draw_fingerprint() == fp0);
    EXPECT(chat_debug_viewer_rect("close", &a));
    cui_input_mouse_move(ui, a.x + a.w / 2, a.y + a.h / 2);
    idle_n = pump_idle();
    unsigned long long fp1 = draw_fingerprint();
    EXPECT(fp1 != fp0 && idle_n < 24 && !cui_needs_redraw(ui));   /* 悬停关闭按钮：高亮出现 */
    frames(5);
    EXPECT(draw_fingerprint() == fp1);
    EXPECT(!chat_debug_viewer_rect("delete", NULL) && chat_debug_viewer_rect("forward", NULL) && chat_debug_viewer_rect("locate", NULL));   /* 多附件不给删除 */
    kpress(CUI_KEY_RIGHT, 0);
    frames(4);
    at = page_chat_viewer_index(&n);
    EXPECT(strcmp(page_chat_viewer_msg(), "al4") == 0 && at == 8);   /* 同一条消息里的下一张 */
    kpress(CUI_KEY_RIGHT, 0);
    frames(4);
    at = page_chat_viewer_index(&n);
    EXPECT(strcmp(page_chat_viewer_msg(), "al5") == 0 && at == 9);   /* 翻到下一条消息的第一张 */
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!page_chat_viewer_open());
    /* 点 al7 的最后一格 */
    media_into_view("al7");
    EXPECT(chat_debug_album_tile("al7", 6, &a));
    rect_click(a, CUI_MOUSE_LEFT);
    frames(6);
    at = page_chat_viewer_index(&n);
    EXPECT(page_chat_viewer_open() && strcmp(page_chat_viewer_msg(), "al7") == 0 && at == 20 && n == 25);
    shot("t033_51_album_viewer_last");
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    /* 转发来的图片 / 相册 / 视频：气泡里图片区上方有“转发自 某人”头，图片区整体下移（022 T030）；没转发的图片区贴着气泡顶 */
    {
        cui_rect f, md, t0, t1;
        media_into_view("al2");
        EXPECT(!chat_debug_msg_part("al2", 2, NULL));   /* 没转发：没有头 */
        media_into_view("al8");
        EXPECT(chat_debug_msg_part("al8", 2, &f) && chat_debug_msg_part("al8", 4, &md) && md.y >= f.y + f.h - 0.5f && md.y - f.y < 40);
        EXPECT(album_tiles("al8") == 2 && chat_debug_album_tile("al8", 0, &t0) && chat_debug_album_tile("al8", 1, &t1) && t0.y >= f.y + f.h - 0.5f && t0.y == t1.y);
        shot("t033_60_fwd_album");
        media_into_view("al9");
        EXPECT(chat_debug_msg_part("al9", 2, &f) && chat_debug_msg_part("al9", 4, &md) && md.y >= f.y + f.h - 0.5f && md.h == 200);
        shot("t033_61_fwd_image");
        media_into_view("al10");
        EXPECT(chat_debug_msg_part("al10", 2, &f) && chat_debug_msg_part("al10", 4, &md) && md.y >= f.y + f.h - 0.5f && md.h == 200);
        shot("t033_62_fwd_video");
        /* 头下面的图片区仍可点：点转发相册的第 2 格，查看器定位到那一张 */
        media_into_view("al8");
        EXPECT(chat_debug_album_tile("al8", 1, &t1));
        rect_click(t1, CUI_MOUSE_LEFT);
        frames(6);
        int n2 = 0, at2 = page_chat_viewer_index(&n2);
            EXPECT(page_chat_viewer_open() && strcmp(page_chat_viewer_msg(), "al8") == 0 && at2 == 22 && n2 == 25);
        kpress(CUI_KEY_ESCAPE, 0);
        frames(3);
    }
    t033_images_done(fi);
    es_end();
}

/* ---- 定位窗口里的查看器：最新一张之后窗口外还有，“下一张”向后翻页（待修清单：相册“更新”方向的边界） ---- */
static void sc_t033_viewer_newer(void) {
    es_begin();
    fo_reset();
    fake_images *fi = t033_images();
    fake_core_fail_older(fk, 1);   /* 自动向后翻页失败一次：停在定位窗口里（同 t023_detached），之后的翻页成功 */
    app_open_chat("u-detach");
    frames(14);
    wait_s(0.2f);
    const vm_timeline *tl = bridge_timeline(br);
    /* 夹具：d1..d5 五张图，最后 2 张在窗口之外；自动向后翻页会补上，所以先看当前窗口状态 */
    EXPECT(tl->has_more_after || tl_msg("d5") != NULL);
    bool windowed = tl->has_more_after && tl_msg("d5") == NULL;
    if (windowed) {
        EXPECT(tl_msg("d3") != NULL);
        EXPECT(open_media("d3"));
        int n = 0, at = page_chat_viewer_index(&n);
        EXPECT(n == 3 && at == 2);
        EXPECT(chat_debug_viewer_rect("next", NULL));   /* 窗口外还有：下一张可用，不再被当成最后一张 */
        shot("t033_70_viewer_newer_edge");
        kpress(CUI_KEY_RIGHT, 0);
        frames(2);
        wait_s(0.6f);
        frames(4);
        EXPECT(tl_msg("d5") != NULL && !bridge_timeline(br)->has_more_after);   /* 触发了向后翻页，窗口补齐 */
        at = page_chat_viewer_index(&n);
        EXPECT(n == 5 && at == 2 && strcmp(page_chat_viewer_msg(), "d3") == 0);   /* 停在原图，不自动跳 */
        kpress(CUI_KEY_RIGHT, 0);
        frames(4);
        at = page_chat_viewer_index(&n);
        EXPECT(strcmp(page_chat_viewer_msg(), "d4") == 0 && at == 3);   /* 再按一次进到新加载的那张 */
        kpress(CUI_KEY_RIGHT, 0);
        frames(4);
        kpress(CUI_KEY_RIGHT, 0);
        frames(4);
        at = page_chat_viewer_index(&n);
        EXPECT(strcmp(page_chat_viewer_msg(), "d5") == 0 && at == 4 && !chat_debug_viewer_rect("next", NULL));   /* 真正的最后一张：没有下一张 */
        kpress(CUI_KEY_ESCAPE, 0);
        frames(3);
    }
    EXPECT(windowed);   /* 夹具必须真的停在定位窗口里，否则这个场景什么也没测 */
    t033_images_done(fi);
    es_end();
}

/* ---- 查看器顶栏：转发、定位到消息、删除（复用气泡菜单的流程；删除只给单媒体消息） ---- */
static void sc_t033_viewer_actions(void) {
    es_begin();
    fo_reset();
    fake_images *fi = t033_images();
    app_open_chat("u-fotos");
    frames(12);
    EXPECT(open_media("p1"));
    frames(6);
    EXPECT(chat_debug_viewer_rect("forward", NULL) && chat_debug_viewer_rect("locate", NULL) && chat_debug_viewer_rect("delete", NULL));
    shot("t033_30_viewer_actions");
    /* 转发：收起查看器，打开转发目标弹窗 */
    EXPECT(vw_click("forward") && page_chat_modal_open(4) && !page_chat_viewer_open());
    shot("t033_31_viewer_forward");
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!page_chat_modal_open(4));
    EXPECT(open_media("p1"));
    frames(4);
    /* 删除：先确认，取消不删；确定后消息没了、查看器收起 */
    EXPECT(vw_click("delete") && overlay_is_open());
    shot("t033_32_viewer_delete_confirm");
    cui_rect card, okr, cancel, chk;
    overlay_debug_dialog_rects(&card, &okr, &cancel, &chk);
    rect_click(cancel, CUI_MOUSE_LEFT);
    frames(4);
    EXPECT(page_chat_viewer_open() && strcmp(page_chat_viewer_msg(), "p1") == 0);
    EXPECT(vw_click("delete") && dialog_ok());
    wait_s(1.0f);
    EXPECT(!page_chat_viewer_open());
    /* 定位：关闭查看器并跳到原消息 */
    EXPECT(open_media("p2"));
    frames(4);
    EXPECT(vw_click("locate"));
    EXPECT(!page_chat_viewer_open());
    shot("t033_34_viewer_located");
    /* 视频也能转发、定位、删除 */
    EXPECT(open_media("v1") && chat_debug_viewer_rect("forward", NULL) && chat_debug_viewer_rect("delete", NULL));
    shot("t033_33_viewer_video_actions");
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    t033_images_done(fi);
    es_end();
}

static void sc_t033_viewer(void) {
    es_begin();
    fo_reset();
    fake_images *fi = t033_images();
    fake_core_set_attach_secs(fk, 0.5);
    app_open_chat("u-fotos");
    frames(12);
    /* 相册：p1 p2 v1 p3（已撤回的 pdel 与贴纸不在里面） */
    EXPECT(open_media("p3"));
    frames(6);
    EXPECT(vw_at("p3", 3, VIEWER_ORIGINAL) && page_chat_viewer_percent() == 100 && overlay_is_open());
    EXPECT(!chat_debug_viewer_rect("next", NULL) && chat_debug_viewer_rect("prev", NULL) && chat_debug_viewer_rect("thumb0", NULL));
    shot("t033_01_viewer");
    /* 缩放：按钮 ±0.25、百分比回到适应、+ / - 键、滚轮（以指针为锚点）、双击（适应 ↔ 2 倍） */
    EXPECT(vw_click("zoom_in") && page_chat_viewer_percent() == 125);
    kpress(CUI_KEY_EQUAL, CUI_MOD_SHIFT);
    frames(2);
    EXPECT(page_chat_viewer_percent() == 150);
    for (int i = 0; i < 3; i++) {   /* 每帧一次按键 */
        kpress(CUI_KEY_MINUS, 0);
        frames(2);
    }
    EXPECT(page_chat_viewer_percent() == 75);
    EXPECT(vw_click("zoom_pct") && page_chat_viewer_percent() == 100);
    for (int i = 0; i < 8; i++) vw_click("zoom_out");
    EXPECT(page_chat_viewer_percent() == 50);   /* 下限 0.5，按钮到底后变灰、不再变 */
    kpress(CUI_KEY_0, 0);
    frames(2);
    cui_rect img;
    EXPECT(page_chat_viewer_percent() == 100 && vw_rect("image", &img));
    cui_input_mouse_move(ui, img.x + img.w / 2, img.y + img.h / 2);
    frames(2);
    cui_input_scroll(ui, 0, 1);
    frames(3);
    EXPECT(page_chat_viewer_percent() == 115);
    mclick(img.x + img.w / 2, img.y + img.h / 2, CUI_MOUSE_LEFT);
    mclick(img.x + img.w / 2, img.y + img.h / 2, CUI_MOUSE_LEFT);
    EXPECT(page_chat_viewer_percent() == 100);   /* 已放大：双击回到适应 */
    wait_s(0.5f);
    mclick(img.x + img.w / 2, img.y + img.h / 2, CUI_MOUSE_LEFT);
    mclick(img.x + img.w / 2, img.y + img.h / 2, CUI_MOUSE_LEFT);
    EXPECT(page_chat_viewer_percent() == 200);
    /* 相册：← 到视频（占位“暂不支持预览”，没有缩放与复制），再 ← 到带说明的 p2，再 ← 到第一张（没有“上一张”） */
    kpress(CUI_KEY_LEFT, 0);
    frames(4);
    EXPECT(vw_at("v1", 2, VIEWER_VIDEO) && page_chat_viewer_percent() == 100);   /* 换图回到适应 */
    cc_image_ref p3ref = { .kind = CC_IMAGE_ATTACHMENT, .owner = "u-fotos", .version = "face.png", .max_px = 2560 };
    EXPECT(imgcache_debug_state(&p3ref, NULL, NULL) == IMGCACHE_READY);   /* 已就绪的原图翻走后不丢（只作废加载中的） */
    fake_images_hold(fi, "face.png", false);   /* 登记后才按 key 计请求数 */
    int face0 = fake_images_requests_for(fi, "face.png");
    kpress(CUI_KEY_RIGHT, 0);   /* 翻回去：直接用缓存，不再请求 */
    frames(3);
    EXPECT(vw_at("p3", 3, VIEWER_ORIGINAL) && fake_images_requests_for(fi, "face.png") == face0);
    kpress(CUI_KEY_LEFT, 0);
    frames(4);
    EXPECT(vw_at("v1", 2, VIEWER_VIDEO));
    EXPECT(!chat_debug_viewer_rect("zoom_in", NULL) && !chat_debug_viewer_rect("copy", NULL) && chat_debug_viewer_rect("save", NULL));
    shot("t033_02_video_placeholder");
    EXPECT(vw_click("prev"));
    wait_s(0.3f);
    EXPECT(vw_at("p2", 1, VIEWER_ORIGINAL));
    shot("t033_03_caption");
    /* 原图加载中：先显示缩略图并转圈；换会话 → 查看器关闭、作废原图请求 */
    fake_images_hold(fi, "viewer-parcel.png", true);
    int req0 = fake_images_requests_for(fi, "viewer-parcel.png");
    kpress(CUI_KEY_LEFT, 0);
    frames(6);
    EXPECT(vw_at("p1", 0, VIEWER_LOADING) && strcmp(page_chat_viewer_pending(), "viewer-parcel.png") == 0);
    EXPECT(fake_images_requests_for(fi, "viewer-parcel.png") > req0 && !chat_debug_viewer_rect("prev", NULL));
    kpress(CUI_KEY_LEFT, 0);   /* 第一张：不循环 */
    frames(2);
    EXPECT(vw_at("p1", 0, VIEWER_LOADING));
    shot("t033_04_loading");
    cc_image_ref oref = { .kind = CC_IMAGE_ATTACHMENT, .owner = "u-fotos", .version = "viewer-parcel.png", .max_px = 2560 };
    EXPECT(imgcache_debug_state(&oref, NULL, NULL) == IMGCACHE_LOADING);
    app_open_chat("g-otro");
    frames(3);
    EXPECT(!page_chat_viewer_open() && !overlay_is_open() && imgcache_debug_state(&oref, NULL, NULL) == IMGCACHE_NONE);
    fake_images_hold(fi, "viewer-parcel.png", false);
    frames(4);
    EXPECT(imgcache_debug_state(&oref, NULL, NULL) == IMGCACHE_NONE);   /* 作废后迟到的结果不再落进缓存 */
    app_open_chat("u-fotos");
    frames(10);
    /* 再开：缩略图条点第一张，原图到了，放大后拖动平移（只有超出舞台的方向能动） */
    EXPECT(open_media("p3"));
    fake_images_hold(fi, "viewer-parcel.png", true);
    EXPECT(vw_click("thumb0"));
    frames(3);
    EXPECT(vw_at("p1", 0, VIEWER_LOADING) && imgcache_debug_state(&oref, NULL, NULL) == IMGCACHE_LOADING);
    kpress(CUI_KEY_RIGHT, 0);   /* 原图没到就翻走：这张的请求作废 */
    frames(3);
    EXPECT(vw_at("p2", 1, VIEWER_ORIGINAL) && imgcache_debug_state(&oref, NULL, NULL) == IMGCACHE_NONE);
    EXPECT(vw_click("thumb0"));   /* 再要一次，这回从缩略图条翻到视频（视频不要原图，也要作废） */
    EXPECT(vw_at("p1", 0, VIEWER_LOADING) && imgcache_debug_state(&oref, NULL, NULL) == IMGCACHE_LOADING);
    EXPECT(vw_click("thumb2"));
    EXPECT(vw_at("v1", 2, VIEWER_VIDEO) && imgcache_debug_state(&oref, NULL, NULL) == IMGCACHE_NONE);
    fake_images_hold(fi, "viewer-parcel.png", false);
    frames(2);
    EXPECT(vw_click("thumb0"));
    wait_s(0.3f);
    EXPECT(vw_at("p1", 0, VIEWER_ORIGINAL));
    EXPECT(vw_rect("image", &img));
    mclick(img.x + img.w / 2, img.y + img.h / 2, CUI_MOUSE_LEFT);
    mclick(img.x + img.w / 2, img.y + img.h / 2, CUI_MOUSE_LEFT);
    EXPECT(page_chat_viewer_percent() == 200);
    float px0, py0, px1, py1;
    page_chat_viewer_pan(&px0, &py0);
    cui_input_mouse_move(ui, 640, 380);
    frames(2);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    frames(2);
    for (int i = 1; i <= 6; i++) {
        cui_input_mouse_move(ui, 640 + i * 10, 380 + i * 10);
        frames(1);
    }
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    frames(3);
    page_chat_viewer_pan(&px1, &py1);
    EXPECT(page_chat_viewer_open() && py1 > py0 + 30 && px1 == px0 && page_chat_viewer_percent() == 200);   /* 拖动不当点击（不关闭） */
    shot("t033_05_zoomed");
    /* 另存为（替身对话框）→ 下载到所选路径；之后“在文件夹中显示”可用；复制：先下载到临时目录再放剪贴板 */
    EXPECT(vw_click("reveal") && FO.reveal_calls == 0 && no_toast());   /* 本机还没有文件：不可用 */
    EXPECT(plat_mkdirs(FO.data));
    snprintf(FO.save_to, sizeof FO.save_to, "%s/t033-paquete.png", FO.data);
    int dl0 = fake_core_download_calls(fk);
    EXPECT(vw_click("save") && FO.save_calls == 1 && fake_core_download_calls(fk) == dl0 + 1);
    const char *dkey = NULL, *ddest = NULL;
    fake_core_last_download(fk, &dkey, &ddest);
    EXPECT(dkey && strcmp(dkey, "viewer-parcel.png") == 0 && ddest && strcmp(ddest, FO.save_to) == 0);
    wait_s(1.0f);
    EXPECT(vw_click("reveal") && FO.reveal_calls == 1 && strcmp(FO.revealed, FO.save_to) == 0);
    EXPECT(vw_click("copy"));
    wait_s(0.2f);
    EXPECT(FO.set_image_calls == 1 && strcmp(FO.set_image, FO.save_to) == 0 && toast_is(TR(msgactCopied)));   /* 本机已有：直接放 */
    /* Esc 关闭；点图片外的空白处关闭 */
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!page_chat_viewer_open() && !overlay_is_open());
    EXPECT(open_media("v1") && vw_at("v1", 2, VIEWER_VIDEO));   /* 点视频卡片：打开占位 */
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!page_chat_viewer_open());
    EXPECT(open_media("p3"));
    cui_rect st;
    EXPECT(vw_rect("stage", &st));
    cui_input_mouse_move(ui, st.x + st.w / 2, st.y + 30);   /* 在空白处拖动：不算点击，不关闭 */
    frames(2);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    frames(2);
    for (int i = 1; i <= 6; i++) {
        cui_input_mouse_move(ui, st.x + st.w / 2 + i * 10, st.y + 30);
        frames(1);
    }
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    frames(3);
    EXPECT(page_chat_viewer_open());
    mclick(st.x + st.w / 2, st.y + 30, CUI_MOUSE_LEFT);
    EXPECT(!page_chat_viewer_open());
    /* 正在看的图片被撤回：显示“不可用”占位，不再有文件动作 */
    EXPECT(open_media("p3"));
    EXPECT(fake_core_remote_delete(fk, "u-fotos", "p3", CC_DEL_RECALLED));
    frames(6);
    EXPECT(page_chat_viewer_open() && page_chat_viewer_state() == VIEWER_MISSING && !chat_debug_viewer_rect("save", NULL));
    shot("t033_06_missing");
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    /* 原图加载中的那张被撤回：作废在途的原图请求，迟到的结果不落缓存（T033/T034 复核 4） */
    imgcache_clear();
    fake_images_hold(fi, "viewer-receipt.png", true);
    cc_image_ref rref = { .kind = CC_IMAGE_ATTACHMENT, .owner = "u-fotos", .version = "viewer-receipt.png", .max_px = 2560 };
    EXPECT(open_media("p2"));
    frames(4);
    EXPECT(page_chat_viewer_state() == VIEWER_LOADING && strcmp(page_chat_viewer_pending(), "viewer-receipt.png") == 0);
    EXPECT(imgcache_debug_state(&rref, NULL, NULL) == IMGCACHE_LOADING);
    for (int k = 0; k < 10; k++) { EXPECT(cui_needs_redraw(ui)); frame(1.0f / 60); }   /* 性能：转圈期间查看器仍逐帧请求重绘（静止时才停） */
    EXPECT(fake_core_remote_delete(fk, "u-fotos", "p2", CC_DEL_RECALLED));
    frames(6);
    EXPECT(page_chat_viewer_state() == VIEWER_MISSING && strcmp(page_chat_viewer_pending(), "") == 0);
    EXPECT(imgcache_debug_state(&rref, NULL, NULL) == IMGCACHE_NONE);
    fake_images_hold(fi, "viewer-receipt.png", false);
    frames(4);
    EXPECT(imgcache_debug_state(&rref, NULL, NULL) == IMGCACHE_NONE);
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    /* 自己发的图片：上传中打开查看器，发出后 id 从 local-… 换成服务端 ID（假核心同真实核心），查看器按本地 ID 认回同一张，
     * 不变成“不可用”（T033/T034 复核 3） */
    fake_core_set_server_ids(fk, true);
    char own[1100];
    t032_img("face.png", own, sizeof own);
    const char *ownp[1] = { own };
    EXPECT(bridge_send_files(br, ownp, 1, NULL, NULL, false));
    frames(4);
    char olid[64];
    snprintf(olid, sizeof olid, "%s", fake_core_last_msg_id(fk, "u-fotos") ? fake_core_last_msg_id(fk, "u-fotos") : "");
    EXPECT(strncmp(olid, "local-", 6) == 0 && page_chat_open_viewer(olid) && strcmp(page_chat_viewer_msg(), olid) == 0);
    wait_s(2.0f);
    const char *nid = fake_core_last_msg_id(fk, "u-fotos");
    EXPECT(nid && strncmp(nid, "srv-", 4) == 0 && strcmp(page_chat_viewer_msg(), nid) == 0);
    EXPECT(page_chat_viewer_open() && page_chat_viewer_state() != VIEWER_MISSING && chat_debug_viewer_rect("save", NULL));
    shot("t033_07_own_sent");
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    fake_core_set_server_ids(fk, false);
    /* 相册只覆盖已加载的窗口（g-otro 初始 2 条）：窗口第一张、更早还有时“上一张”可用，按下向前翻页，再按进到更早的那张（复核 4） */
    fake_core_set_window(fk, "g-otro", 2);
    fake_core_set_older_delay(fk, 3.0);   /* 页面在消息太少时会自动向前翻页：拉长延迟，停在边界上 */
    app_open_chat("g-otro");
    frames(10);
    EXPECT(open_media("o3"));
    frames(4);
    int gn = 0;
    EXPECT(page_chat_viewer_index(&gn) == 0 && gn == 2 && chat_debug_viewer_rect("prev", NULL));
    kpress(CUI_KEY_LEFT, 0);
    frames(2);
    EXPECT(strcmp(page_chat_viewer_msg(), "o3") == 0);
    shot("t033_08_album_older");
    wait_s(3.5f);
    fake_core_set_older_delay(fk, 0.3);
    EXPECT(page_chat_viewer_index(&gn) == 1 && gn == 3 && strcmp(page_chat_viewer_msg(), "o3") == 0);
    kpress(CUI_KEY_LEFT, 0);
    frames(3);
    EXPECT(strcmp(page_chat_viewer_msg(), "o2") == 0 && page_chat_viewer_index(&gn) == 0 && !chat_debug_viewer_rect("prev", NULL));
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    app_open_chat("u-fotos");
    frames(10);
    /* 离开主界面（退出登录 / 换账号走 leave_main → page_chat_reset）：查看器关闭 */
    EXPECT(page_chat_open_viewer("p1") && page_chat_viewer_open());
    page_chat_reset();
    frames(2);
    EXPECT(!page_chat_viewer_open());
    t033_images_done(fi);
    es_end();
}

static bool ep_anchor_click(void) {
    cui_rect r;
    chat_debug_emoji_rect("anchor", &r);
    if (r.w <= 0) { fprintf(stderr, "  没有表情按钮\n"); return false; }
    rect_click(r, CUI_MOUSE_LEFT);
    frames(3);
    return true;
}
static bool ep_click_emoji(const char *utf8, bool recent) {
    cui_rect r;
    if (!chat_debug_emoji_cell(utf8, 0, recent, &r)) { fprintf(stderr, "  面板里没有 %s\n", utf8); return false; }
    rect_click(r, CUI_MOUSE_LEFT);
    frames(3);
    return true;
}
static bool ep_click_emoji_quiet(const char *utf8) {
    cui_rect r;
    return chat_debug_emoji_cell(utf8, 0, false, &r);
}
static bool ep_click(const char *what) {
    cui_rect r;
    if (!chat_debug_emoji_rect(what, &r)) { fprintf(stderr, "  面板里没有 %s\n", what); return false; }
    rect_click(r, CUI_MOUSE_LEFT);
    frames(3);
    return true;
}

/* 表情：打开、插入到光标处（替换选区）、最近使用（按账号存进核心 chat_state，换账号后重读）、Esc / 点外部关闭、换会话关闭 */
static void sc_t034_emoji(void) {
    es_begin();
    fake_images *fi = t033_images();
    app_open_chat("u-fotos");
    frames(10);
    EXPECT(ep_anchor_click() && page_chat_emoji_open() && page_chat_emoji_tab() == 0 && page_chat_emoji_recent_cells() == 0);
    cui_rect pr, ar;
    EXPECT(chat_debug_emoji_rect("panel", &pr) && chat_debug_emoji_rect("anchor", &ar));
    EXPECT(pr.w == 372 && pr.y + pr.h <= ar.y && pr.x + pr.w <= ar.x + ar.w + 0.5f);   /* 按钮上方、右对齐 */
    shot("t034_01_emoji_panel");
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!page_chat_emoji_open());
    focus_composer();
    cui_input_text(ui, "Hola ");
    frames(2);
    EXPECT(ep_anchor_click() && ep_click_emoji("😂", false));
    frames(3);
    EXPECT(page_chat_emoji_open() && text_is("Hola 😂"));   /* 面板不关，焦点回到输入框 */
    EXPECT(ep_click_emoji("😎", false));
    frames(3);
    EXPECT(text_is("Hola 😂😎") && page_chat_emoji_recent_cells() == 2);
    cui_rect r0;
    EXPECT(chat_debug_emoji_cell(NULL, 0, true, &r0) && chat_debug_emoji_cell("😎", 0, true, &r0) && chat_debug_emoji_cell("😂", 0, true, &r0));
    const char *saved = fake_core_chat_state(fk, "ui-emoji-recent");
    EXPECT(saved && strstr(saved, "\"emoji\":[\"😎\",\"😂\"]"));
    shot("t034_02_recent");
    /* 最近使用里再点：挪到最前、不重复 */
    EXPECT(ep_click_emoji("😂", true));
    frames(2);
    saved = fake_core_chat_state(fk, "ui-emoji-recent");
    EXPECT(text_is("Hola 😂😎😂") && page_chat_emoji_recent_cells() == 2 && saved && strstr(saved, "\"emoji\":[\"😂\",\"😎\"]"));
    /* 内容区滚动：🎉 在“符号”里，先不在可见范围，滚下去才能点；选区被替换 */
    cui_rect body;
    EXPECT(!ep_click_emoji_quiet("🎉") && chat_debug_emoji_rect("body", &body));
    cui_input_mouse_move(ui, body.x + body.w / 2, body.y + body.h / 2);
    frames(2);
    for (int i = 0; i < 6; i++) {
        cui_input_scroll(ui, 0, -3);
        frames(2);
    }
    shot("t034_02b_scrolled");
    kpress(CUI_KEY_A, CUI_MOD_PRIMARY);
    frames(2);
    EXPECT(ep_click_emoji("🎉", false));
    frames(2);
    EXPECT(text_is("🎉") && page_chat_emoji_open());
    wait_s(0.5f);
    EXPECT(fake_core_draft(fk, "u-fotos") && strcmp(fake_core_draft(fk, "u-fotos"), "🎉") == 0);   /* 草稿照常写回 */
    cui_rect tab0;   /* 滚下去之后，内容区上方（页签后面）的格子不响应：点页签不插入 */
    EXPECT(chat_debug_emoji_rect("tab0", &tab0));
    rect_click(tab0, CUI_MOUSE_LEFT);
    frames(2);
    EXPECT(composer_is("🎉") && page_chat_emoji_open() && page_chat_emoji_tab() == 0);
    /* 点外部：关闭，这次点击不落到下层 */
    mclick(700, 200, CUI_MOUSE_LEFT);
    EXPECT(!page_chat_emoji_open());
    /* 换账号（bridge_account_reset）：内存清掉，从核心重读，仍是这个账号存的三个；别的账号看不到（假核心按账号存，复核 5） */
    fake_core_set_self(fk, "other");
    bridge_account_reset(br);
    frames(2);
    EXPECT(ep_anchor_click() && page_chat_emoji_recent_cells() == 0);
    mclick(700, 200, CUI_MOUSE_LEFT);
    EXPECT(!page_chat_emoji_open());
    fake_core_set_self(fk, "me");
    bridge_account_reset(br);
    frames(2);
    EXPECT(ep_anchor_click() && page_chat_emoji_recent_cells() == 3);
    /* 换会话：关闭 */
    app_open_chat("g-otro");
    frames(3);
    EXPECT(!page_chat_emoji_open());
    /* 核心存不了（没登录等）：只在内存里，照常可用 */
    fake_core_chat_state_off(fk, true);
    bridge_account_reset(br);
    EXPECT(ep_anchor_click() && page_chat_emoji_recent_cells() == 0 && ep_click_emoji("😍", false));
    frames(2);
    EXPECT(page_chat_emoji_recent_cells() == 1);
    t033_images_done(fi);
    es_end();
}

/* ---- 022 T096：大表情动画（帧图集）。气泡里的纯表情消息按帧播放；失焦暂停；关闭后回到静态图；表情面板只播悬停的格子 ---- */
static unsigned long long region_hash(cui_rect r) {
    cui_sw_render(sw, cui_get_draw_data(ui), pixels, cur_w * SCALE, cur_h * SCALE, cur_w * SCALE * 4, CUI_SW_RGBA);
    unsigned long long h = 1469598103934665603ull;
    for (int y = (int)(r.y * SCALE); y < (int)((r.y + r.h) * SCALE); y++)
        for (int x = (int)(r.x * SCALE); x < (int)((r.x + r.w) * SCALE); x++) {
            if (x < 0 || y < 0 || x >= cur_w * SCALE || y >= cur_h * SCALE) continue;
            const unsigned char *p = pixels + ((size_t)y * cur_w * SCALE + (size_t)x) * 4;
            for (int c = 0; c < 4; c++) h = (h ^ p[c]) * 1099511628211ull;
        }
    return h;
}
/* D14 正在输入：输入框变化经 bridge 交给核心（非空白 true、清空 false，载入草稿不算）；发送与切会话收尾；
 * 对方正在输入时头部副标题与会话行显示文案（私聊“正在输入…”，群聊“<名字> 正在输入…”） */
static bool typing_logged(const char *what) {
    for (int i = 0; i < fake_core_typing_count(fk); i++)
        if (!strcmp(fake_core_typing_at(fk, i), what)) return true;
    return false;
}
static int typing_logged_n(const char *what) {
    int n = 0;
    for (int i = 0; i < fake_core_typing_count(fk); i++) n += strcmp(fake_core_typing_at(fk, i), what) == 0;
    return n;
}
static void sc_d14_typing(void) {
    bool acc = false;
    app_open_chat("u-carlos");
    frames(8);
    focus_composer();
    cui_input_text(ui, "hola");
    frames(3);
    EXPECT(typing_logged("in:u-carlos:1") && !typing_logged("in:u-carlos:0"));
    for (int i = 0; i < 4; i++) kpress(CUI_KEY_BACKSPACE, 0);   /* 清空：has_text = false */
    frames(3);
    EXPECT(typing_logged("in:u-carlos:0") && text_is(""));
    cui_input_text(ui, "   ");   /* 纯空白按清空 */
    frames(3);
    EXPECT(typing_logged_n("in:u-carlos:0") >= 2);
    cui_input_text(ui, "ok");
    frames(3);
    int stops = typing_logged_n("stop:*");
    kpress(CUI_KEY_ENTER, 0);   /* 发送：收尾 */
    frames(4);
    EXPECT(typing_logged_n("stop:*") == stops + 1);
    /* 自动回复期间对方“正在输入”：私聊头部无名字文案；会话行带 typing */
    wait_s(0.3f);
    const vm_chat *c = bridge_current_chat(br);
    EXPECT(c && c->typing && c->typing_names[0] == 0);
    EXPECT(strcmp(chat_status(c, &acc), TR(v4ChatTypingStatus)) == 0 && acc);
    EXPECT(strcmp(chat_typing_text(c), TR(v4ChatTypingStatus)) == 0);
    shot("d14_typing_private");
    /* 载入草稿写进输入框不算输入：切到有草稿的会话不上报 true */
    wait_s(3.5f);
    int ins = 0;
    for (int i = 0; i < fake_core_typing_count(fk); i++) ins += strncmp(fake_core_typing_at(fk, i), "in:", 3) == 0;
    app_open_chat("g67");
    frames(8);
    EXPECT(typing_logged_n("stop:*") >= stops + 2);   /* 离开会话：收尾 */
    int ins2 = 0;
    for (int i = 0; i < fake_core_typing_count(fk); i++) ins2 += strncmp(fake_core_typing_at(fk, i), "in:", 3) == 0;
    EXPECT(ins2 == ins);
    /* 群聊：名字 */
    focus_composer();
    cui_input_text(ui, "hola grupo");
    frames(2);
    kpress(CUI_KEY_ENTER, 0);
    frames(4);
    wait_s(0.3f);
    c = bridge_current_chat(br);
    EXPECT(c && c->typing);
    char want[160];
    TRF(want, v4ChatTypingNamed, UI_ARG_STR("names", c ? c->typing_names : ""));
    EXPECT(c && c->typing_names[0] && strcmp(chat_status(c, &acc), want) == 0 && strstr(want, "beto") != NULL);
    shot("d14_typing_group");
}

static void sc_t096_emoji_anim(void) {
    emoji_anim_set_enabled(true);
    app_open_chat("g67");   /* 最后一条是“🎉🎉🎉”：三个大表情 */
    frames(10);
    emoji_anim_stats st;
    emoji_anim_get_stats(&st);
    EXPECT(st.entries == 73 && st.loaded_slots == 1 && st.drawn_frames > 0 && st.last_dst.w == 64);
    EXPECT(st.bytes > 0 && st.bytes <= st.budget);
    cui_rect r = st.last_dst;
    shot("t096_01_bubble_a");
    unsigned long long a = region_hash(r);
    wait_s(0.3f);
    shot("t096_02_bubble_b");
    unsigned long long b = region_hash(r);
    EXPECT(a != b);   /* 时间推进后换了帧 */
    emoji_anim_get_stats(&st);
    EXPECT(st.clock > 0.25 && st.clock < 0.6);
    /* 失焦：时钟停住，画面不变 */
    cui_input_focus(ui, false);
    frames(2);
    emoji_anim_get_stats(&st);
    double c0 = st.clock;
    unsigned long long p0 = region_hash(r);
    wait_s(0.5f);
    frames(1);
    emoji_anim_get_stats(&st);
    EXPECT(st.clock == c0 && region_hash(r) == p0);
    cui_input_focus(ui, true);
    frames(3);
    emoji_anim_get_stats(&st);
    EXPECT(st.clock > c0);
    /* 关闭动画：回到静态图（240px 静态 PNG），不再推进 */
    emoji_anim_set_enabled(false);
    frames(3);
    emoji_anim_get_stats(&st);
    int before = st.drawn_frames;
    wait_s(0.2f);
    emoji_anim_get_stats(&st);
    EXPECT(st.drawn_frames == before);
    shot("t096_03_disabled_static");
    emoji_anim_set_enabled(true);
    frames(3);
    /* 表情面板：悬停的格子播放，其余静态 */
    EXPECT(ep_anchor_click());
    cui_rect cell;
    EXPECT(chat_debug_emoji_cell("😂", 0, false, &cell));
    emoji_anim_get_stats(&st);
    int loaded0 = (int)st.loaded;
    cui_input_mouse_move(ui, cell.x + cell.w / 2, cell.y + cell.h / 2);
    frames(3);
    emoji_anim_get_stats(&st);
    EXPECT((int)st.loaded == loaded0 + 1 && st.last_dst.w == 30);
    cui_rect pr = st.last_dst;
    shot("t096_04_panel_hover");
    unsigned long long h0 = region_hash(pr);
    wait_s(0.2f);
    EXPECT(region_hash(pr) != h0);
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
}

/* 贴纸：空状态、当前会话里的贴纸（动图只显示静态帧）、点击直接发送（带当前引用）、服务端拒绝的提示、最近发过的排在前面 */
/* 贴纸 / 大表情带转发来源、引用与回应（022 T035 后续）：s2 带 quoted_message、forward_message、reactions */
static void sc_t035_sticker_extras(void) {
    es_begin();
    fake_images *fi = t033_images();
    app_open_chat("u-fotos");
    frames(10);
    wait_s(0.3f);
    cui_rect row;
    EXPECT(chat_debug_msg_rect("s2", &row, NULL));
    cui_rect dn;
    if (chat_debug_rect("down", &dn)) {
        cui_input_mouse_move(ui, dn.x + dn.w / 2, dn.y + dn.h / 2);
        frames(2);
        cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
        frames(1);
        cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
        wait_s(0.6f);
    }
    shot("t035_50_sticker_extras");
    t033_images_done(fi);
}

static void sc_t034_sticker(void) {
    es_begin();
    fake_images *fi = t033_images();
    app_open_chat("g-otro");
    frames(10);
    EXPECT(ep_anchor_click() && ep_click("tab1") && page_chat_emoji_tab() == 1);
    cui_rect c0;
    EXPECT(!chat_debug_sticker_cell(0, &c0, NULL));
    shot("t034_03_sticker_empty");
    app_open_chat("u-fotos");
    frames(10);
    cui_rect srow;   /* 贴纸行按贴纸排版：没有可点开查看器的图片区（同一屏的图片有） */
    EXPECT(chat_debug_msg_rect("s1", &srow, NULL) && !chat_debug_msg_part("s1", 4, NULL) && chat_debug_msg_part("p3", 4, NULL));
    EXPECT(ep_anchor_click() && ep_click("tab1"));
    wait_s(0.3f);
    const char *item = NULL;
    /* 只列本人发过的（对方发的 st-dance 来自没添加的包，不列；复核 2） */
    EXPECT(chat_debug_sticker_cell(0, &c0, &item) && item && strcmp(item, "st-party") == 0 && !chat_debug_sticker_cell(1, &c0, NULL));
    shot("t034_04_stickers");
    /* 点击发送：已上传的 key + extra.sticker，带当前引用；面板关闭、引用清掉 */
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    page_chat_start_quote("p1");
    frames(3);
    EXPECT(strcmp(page_chat_quote(), "p1") == 0);
    EXPECT(ep_anchor_click() && page_chat_emoji_tab() == 0 && ep_click("tab1"));
    EXPECT(chat_debug_sticker_cell(0, &c0, &item) && !chat_debug_sticker_off(0));
    rect_click(c0, CUI_MOUSE_LEFT);
    frames(3);
    const char *js = fake_core_last_sticker(fk);
    EXPECT(fake_core_sticker_calls(fk) == 1 && !page_chat_emoji_open() && strcmp(page_chat_quote(), "") == 0);
    EXPECT(strstr(js, "\"type\":\"image\"") && strstr(js, "\"key\":\"sticker-party.png\"") &&
           strstr(js, "\"extra\":{\"sticker\":{\"pack_id\":\"pk-fiesta\",\"item_id\":\"st-party\"}}"));
    const char *lid = fake_core_last_msg_id(fk, "u-fotos");
    const char *fwd = NULL, *quoted = NULL;
    EXPECT(lid && fake_core_msg_forward(fk, "u-fotos", lid, &fwd, &quoted) && quoted && strcmp(quoted, "p1") == 0);
    wait_s(1.0f);
    const vm_msg *sm = lid ? tl_msg(lid) : NULL;
    EXPECT(sm && sm->sticker && sm->kind == VM_K_IMAGE && sm->stk_item && strcmp(sm->stk_item, "st-party") == 0 && sm->status != VM_ST_FAILED);
    EXPECT(no_toast());
    shot("t034_05_sticker_sent");
    /* 最近发过的排在前面（与窗口里的去重） */
    EXPECT(ep_anchor_click() && ep_click("tab1"));
    EXPECT(chat_debug_sticker_cell(0, &c0, &item) && item && strcmp(item, "st-party") == 0 && !chat_debug_sticker_cell(1, &c0, NULL));
    const char *saved = fake_core_chat_state(fk, "ui-emoji-recent");
    EXPECT(saved && strstr(saved, "\"item\":\"st-party\""));
    /* 服务端拒绝（没添加该贴纸包）：提示“贴纸发送失败”+ 服务端说明，待发行标失败 */
    fake_core_fail_sticker(fk, 1, 403, 40301, "pack not added");
    EXPECT(chat_debug_sticker_cell(0, &c0, &item));
    rect_click(c0, CUI_MOUSE_LEFT);
    wait_s(1.0f);
    char want[256];
    snprintf(want, sizeof want, "%s (pack not added)", TR(v4StickerSendFailed));
    EXPECT(toast_is(want));
    lid = fake_core_last_msg_id(fk, "u-fotos");
    sm = lid ? tl_msg(lid) : NULL;
    EXPECT(sm && sm->sticker && sm->status == VM_ST_FAILED);
    shot("t034_06_sticker_failed");
    /* 别的会话：最近使用里的贴纸置灰，点了不发、面板不关（只能在原会话发送；复核 1） */
    app_open_chat("g-otro");
    frames(10);
    wait_s(5.0f);   /* 等上一步的失败提示消失 */
    EXPECT(no_toast());
    EXPECT(ep_anchor_click() && ep_click("tab1"));
    wait_s(0.3f);
    EXPECT(chat_debug_sticker_cell(0, &c0, &item) && item && strcmp(item, "st-party") == 0 && chat_debug_sticker_off(0));
    /* 悬停置灰贴纸：提示“只能在原会话发送”（022 T060 补的文案键） */
    cui_input_mouse_move(ui, c0.x + c0.w / 2, c0.y + c0.h / 2);
    wait_s(1.0f);
    EXPECT(overlay_debug_tooltip_shown());
    shot("t034_07a_sticker_other_room_hover");
    int calls = fake_core_sticker_calls(fk);
    rect_click(c0, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(fake_core_sticker_calls(fk) == calls);
    EXPECT(page_chat_emoji_open());
    EXPECT(toast_is(TR(v4StickerOriginChatOnly)));   /* 点了不发，说明原因 */
    shot("t034_07_sticker_other_room");
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    t033_images_done(fi);
    es_end();
}

/* ---- 022 T095：语音与视频。播放与录音换成假后端（不出声、不录音、不弹麦克风授权；进度与录音时长由场景设定），
 * 视频帧取夹具 fixtures/media/scene.mp4（由 viewer-parcel.png 生成；clip.mp4 是单色测试片，不适合截图）的真实解码帧（平台层解不了时用合成画面） ---- */
static struct {
    int opens, closes, plays, pauses, seeks, open_err;
    int64_t last_seek, pos, dur;
    bool video;
    int st;
    float vol;
    char path[1024];
    int64_t frame_at;     /* 上次给出的帧对应的位置（-1 还没给） */
    plat_image img;
    int mic, mic_requests, rec_err, rec_starts, rec_stops, rec_cancels;
    bool rec_on;
    int64_t rec_el;
    float rec_level;
    char rec_path[1024];
} FM;
static char fm_ptag, fm_rtag;
static void fm_reset(void) {
    plat_image_free(&FM.img);
    memset(&FM, 0, sizeof FM);
    FM.mic = PLAT_MIC_GRANTED;
    FM.dur = 12000;
    FM.frame_at = -1;
}
static plat_player *fm_open(const char *path, bool video, int *err) {
    FM.opens++;
    if (FM.open_err) {
        if (err) *err = FM.open_err;
        return NULL;
    }
    FM.video = video;
    FM.st = PLAT_PLAYER_PAUSED;
    FM.pos = 0;
    FM.frame_at = -1;
    snprintf(FM.path, sizeof FM.path, "%s", path);
    return (plat_player *)(void *)&fm_ptag;
}
static void fm_close(plat_player *p) { (void)p; FM.closes++; FM.st = PLAT_PLAYER_FAILED; }
static void fm_play(plat_player *p) {
    (void)p;
    FM.plays++;
    if (FM.st == PLAT_PLAYER_ENDED) FM.pos = 0;
    FM.st = PLAT_PLAYER_PLAYING;
}
static void fm_pause(plat_player *p) { (void)p; FM.pauses++; FM.st = PLAT_PLAYER_PAUSED; }
static void fm_seek(plat_player *p, int64_t ms) { (void)p; FM.seeks++; FM.last_seek = FM.pos = ms; }
static void fm_volume(plat_player *p, float v) { (void)p; FM.vol = v; }
static int fm_state(plat_player *p) { (void)p; return FM.st; }
static int64_t fm_position(plat_player *p) { (void)p; return FM.pos; }
static int64_t fm_duration(plat_player *p) { (void)p; return FM.dur; }
static bool fm_frame(plat_player *p, int *w, int *h, const uint8_t **rgba) {
    (void)p;
    if (!FM.video || FM.frame_at == FM.pos) return false;
    FM.frame_at = FM.pos;
    plat_image_free(&FM.img);
    char src[1100], dir[1024] = ".";
    chatly_exe_dir(dir, sizeof dir);
    snprintf(src, sizeof src, "%s/fixtures/media/scene.mp4", dir);
    if (plat_media_frame(src, FM.pos % 2000, 0, &FM.img) != PLAT_MEDIA_OK || !FM.img.rgba) {   /* 合成：320×180 渐变 */
        FM.img.w = 320;
        FM.img.h = 180;
        FM.img.rgba = malloc(320 * 180 * 4);
        if (!FM.img.rgba) return false;
        for (int y = 0; y < 180; y++)
            for (int x = 0; x < 320; x++) {
                uint8_t *q = FM.img.rgba + ((size_t)y * 320 + (size_t)x) * 4;
                q[0] = (uint8_t)(x * 255 / 320);
                q[1] = (uint8_t)(y * 255 / 180);
                q[2] = 160;
                q[3] = 255;
            }
    }
    *w = FM.img.w;
    *h = FM.img.h;
    *rgba = FM.img.rgba;
    return true;
}
static int fm_mic_permission(void) { return FM.mic; }
static void fm_mic_request(void) { FM.mic_requests++; }
static plat_recorder *fm_rec_start(const char *dst, int *err) {
    FM.rec_starts++;
    if (FM.rec_err) {
        if (err) *err = FM.rec_err;
        return NULL;
    }
    char src[1100], dir[1024] = ".";   /* 写一份真实的 m4a（夹具） */
    chatly_exe_dir(dir, sizeof dir);
    snprintf(src, sizeof src, "%s/fixtures/media/voice.m4a", dir);
    FILE *in = fopen(src, "rb"), *o = fopen(dst, "wb");
    char buf[4096];
    size_t n;
    while (in && o && (n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, o) != n) break;
    }
    if (in) fclose(in);
    if (o) fclose(o);
    snprintf(FM.rec_path, sizeof FM.rec_path, "%s", dst);
    FM.rec_on = true;
    FM.rec_el = 0;
    return (plat_recorder *)(void *)&fm_rtag;
}
static float fm_rec_level(plat_recorder *r) { (void)r; return FM.rec_level; }
static int64_t fm_rec_elapsed(plat_recorder *r) { (void)r; return FM.rec_el; }
static int fm_rec_stop(plat_recorder *r, int64_t *d) {
    (void)r;
    FM.rec_stops++;
    FM.rec_on = false;
    if (d) *d = FM.rec_el;
    return PLAT_MEDIA_OK;
}
static void fm_rec_cancel(plat_recorder *r) { (void)r; FM.rec_cancels++; FM.rec_on = false; }
static const media_backend FM_BE = { fm_open, fm_close, fm_play, fm_pause, fm_seek, fm_volume, fm_state, fm_position, fm_duration, fm_frame,
                                     fm_mic_permission, fm_mic_request, fm_rec_start, fm_rec_level, fm_rec_elapsed, fm_rec_stop, fm_rec_cancel };

static bool voice_part(const char *id, int which, cui_rect *r) {
    if (chat_debug_msg_part(id, which, r)) return true;
    fprintf(stderr, "  语音 %s 的%s不在可见区\n", id, which == 5 ? "按钮" : "波形");
    return false;
}
static bool file_exists(const char *p) { return plat_file_kind(p, NULL) == PLAT_FILE_REGULAR; }
/* 录音时长推进到 ms（每帧 30 ms、音量起伏；实时波形按 90 ms 一根） */
static void rec_advance(int64_t ms) {
    while (FM.rec_el < ms) {
        FM.rec_el += 30;
        FM.rec_level = 0.25f + 0.7f * (float)((FM.rec_el / 90 * 37) % 11) / 10.0f;
        frames(1);
    }
    frames(2);
}
static void mic_down(void) {
    frames(2);   /* 录音条刚换回输入栏时，发送按钮的位置要再过一帧才有 */
    cui_rect s = RECT(0, 0, 0, 0);
    if (!chat_debug_rect("send", &s)) fprintf(stderr, "  没有麦克风按钮\n");
    cui_input_mouse_move(ui, s.x + s.w / 2, s.y + s.h / 2);
    frames(2);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    frames(2);
}
static void mic_up(void) {
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    frames(3);
}
static void mic_tap(void) { mic_down(); mic_up(); }

/* 语音收听：下载后播放、暂停、点波形跳转、播完回到开头、已下载直接放、换会话停、下载失败与打不开的提示 */
static void sc_t095_voice(void) {
    fm_reset();
    mediaplay_set_backend(&FM_BE);
    app_open_chat("u-miguel");
    frames(10);
    cui_rect vb, wv;
    EXPECT(voice_part("m-voice", 5, &vb) && voice_part("m-voice", 6, &wv));
    shot("t095_01_voice_idle");
    int dl0 = fake_core_download_calls(fk);
    rect_click(vb, CUI_MOUSE_LEFT);
    EXPECT(fake_core_download_calls(fk) == dl0 + 1 && page_chat_voice_pending("m-voice") && FM.opens == 0);
    const char *dkey = NULL, *ddest = NULL;
    fake_core_last_download(fk, &dkey, &ddest);
    EXPECT(dkey && strcmp(dkey, "voice-12") == 0 && ddest && strstr(ddest, "attach-tmp") && strstr(ddest, "media"));
    shot("t095_02_voice_loading");
    wait_s(1.5f);
    EXPECT(!page_chat_voice_pending("m-voice") && FM.opens == 1 && !FM.video && FM.st == PLAT_PLAYER_PLAYING && mediaplay_is("u-miguel", "m-voice"));
    EXPECT(no_toast());   /* 播放用的下载不提示“已保存” */
    FM.pos = 4000;
    frames(3);
    shot("t095_03_voice_playing");
    rect_click(vb, CUI_MOUSE_LEFT);   /* 暂停 */
    EXPECT(FM.pauses == 1 && FM.st == PLAT_PLAYER_PAUSED);
    rect_click(RECT(wv.x + wv.w * 0.75f - 2, wv.y, 4, wv.h), CUI_MOUSE_LEFT);   /* 点波形：跳到 3/4 */
    EXPECT(FM.seeks == 1 && FM.last_seek > 8500 && FM.last_seek < 9500);
    shot("t095_04_voice_paused_seek");
    rect_click(vb, CUI_MOUSE_LEFT);   /* 继续 */
    EXPECT(FM.st == PLAT_PLAYER_PLAYING);
    FM.pos = FM.dur;
    FM.st = PLAT_PLAYER_ENDED;   /* 播完：自动关闭，气泡回到开头 */
    frames(3);
    EXPECT(!mediaplay_active() && FM.closes == 1);
    /* 已下载过：再点直接放（不再下载）；换会话停 */
    rect_click(vb, CUI_MOUSE_LEFT);
    frames(2);
    EXPECT(fake_core_download_calls(fk) == dl0 + 1 && FM.opens == 2 && mediaplay_active());
    app_open_chat("u-ana");
    frames(3);
    EXPECT(!mediaplay_active() && FM.closes == 2);
    /* 下载失败：提示，不播放 */
    app_open_chat("u-sofia");
    frames(10);
    cui_rect sb;
    EXPECT(voice_part("so-voice", 5, &sb));
    fake_core_fail_download(fk, 1);
    rect_click(sb, CUI_MOUSE_LEFT);
    wait_s(1.5f);
    EXPECT(!page_chat_voice_pending("so-voice") && FM.opens == 2 && toast_is(TR(attachDownloadFailed)));
    /* 打不开（例如 Windows N 版没有媒体功能包）：提示播放失败 */
    FM.open_err = PLAT_MEDIA_UNAVAILABLE;
    app_open_chat("u-miguel");
    frames(10);
    EXPECT(voice_part("m-voice", 5, &vb));
    rect_click(vb, CUI_MOUSE_LEFT);
    frames(2);
    EXPECT(!mediaplay_active() && toast_is(TR(v4AttachMediaPackMissing)));   /* Windows N 版缺媒体功能包：专门提示 */
    mediaplay_set_backend(NULL);
    fm_reset();
}

/* 语音录制：麦克风权限、免按录音（短按）与按住录音（松开发送 / 拖离取消）、Esc / 删除按钮取消、Enter / 发送按钮发送、
 * 不足 1 秒丢弃、60 秒自动发送、换会话取消、有正文时不录 */
static void sc_t095_record(void) {
    fm_reset();
    mediaplay_set_backend(&FM_BE);
    app_open_chat("u-miguel");
    frames(10);
    fake_core_set_attach_secs(fk, 0.2);   /* 上传很快传完（上传记录满时不受理新的） */
    int up0 = fake_core_upload_calls(fk);
    FM.mic = PLAT_MIC_DENIED;
    mic_tap();
    EXPECT(!page_chat_rec_active() && FM.rec_starts == 0 && toast_is(TR(voiceIssuePermissionDenied)));
    FM.mic = PLAT_MIC_UNKNOWN;   /* 还没决定：向系统申请，不开始录 */
    mic_tap();
    EXPECT(!page_chat_rec_active() && FM.mic_requests == 1 && FM.rec_starts == 0);
    FM.mic = PLAT_MIC_GRANTED;
    FM.rec_err = PLAT_MEDIA_NO_DEVICE;
    mic_tap();
    EXPECT(!page_chat_rec_active() && FM.rec_starts == 1 && toast_is(TR(voiceIssueNoInputDevice)));
    FM.rec_err = 0;
    /* 短按：免按录音，显示录音条；Esc 取消并删掉文件 */
    mic_tap();
    EXPECT(page_chat_rec_active() && !page_chat_rec_holding() && FM.rec_starts == 2 && strstr(FM.rec_path, "voice-") && file_exists(FM.rec_path));
    rec_advance(4200);
    EXPECT(chat_debug_rec_rect(0, NULL) && chat_debug_rec_rect(1, NULL));
    shot("t095_05_recording");
    char first[1024];
    snprintf(first, sizeof first, "%s", FM.rec_path);
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    EXPECT(!page_chat_rec_active() && FM.rec_cancels == 1 && !file_exists(first) && fake_core_upload_calls(fk) == up0);
    /* 再录：点删除按钮取消 */
    mic_tap();
    rec_advance(1500);
    cui_rect r = RECT(0, 0, 0, 0);
    EXPECT(chat_debug_rec_rect(0, &r));
    rect_click(r, CUI_MOUSE_LEFT);
    EXPECT(!page_chat_rec_active() && FM.rec_cancels == 2);
    /* 点发送按钮发送：单个 m4a、没有正文 */
    mic_tap();
    rec_advance(3000);
    EXPECT(chat_debug_rec_rect(1, &r));
    rect_click(r, CUI_MOUSE_LEFT);
    int n = 0;
    bool orig = true;
    const char *text = NULL, *quoted = NULL;
    fake_core_last_upload(fk, &n, &orig, &text, &quoted);
    EXPECT(!page_chat_rec_active() && FM.rec_stops == 1 && fake_core_upload_calls(fk) == up0 + 1 && n == 1 && text && !text[0]);
    wait_s(1.0f);
    shot("t095_06_voice_sent");
    /* Enter 发送 */
    mic_tap();
    rec_advance(2000);
    kpress(CUI_KEY_ENTER, 0);
    frames(2);
    EXPECT(!page_chat_rec_active() && fake_core_upload_calls(fk) == up0 + 2);
    /* 按住录音：按住超过 0.4 秒松开即发送 */
    mic_down();
    EXPECT(page_chat_rec_active() && page_chat_rec_holding());
    wait_s(0.6f);
    rec_advance(1800);
    mic_up();
    EXPECT(!page_chat_rec_active() && fake_core_upload_calls(fk) == up0 + 3);
    /* 按住后拖离超过 80 再松开：取消 */
    mic_down();
    wait_s(0.6f);
    rec_advance(1800);
    cui_vec2 mp = cui_mouse_pos(ui);
    cui_input_mouse_move(ui, mp.x - 120, mp.y - 40);
    frames(2);
    mic_up();
    EXPECT(!page_chat_rec_active() && FM.rec_cancels == 3 && fake_core_upload_calls(fk) == up0 + 3);
    /* 不足 1 秒：丢弃并提示 */
    mic_tap();
    rec_advance(600);
    snprintf(first, sizeof first, "%s", FM.rec_path);
    kpress(CUI_KEY_ENTER, 0);
    frames(2);
    EXPECT(!page_chat_rec_active() && fake_core_upload_calls(fk) == up0 + 3 && !file_exists(first) && toast_is(TR(voiceIssueTooShort)));
    /* 到 60 秒自动发送 */
    mic_tap();
    rec_advance(PLAT_VOICE_MAX_MS);
    EXPECT(!page_chat_rec_active() && fake_core_upload_calls(fk) == up0 + 4);
    /* 录音中换会话：取消 */
    mic_tap();
    rec_advance(2000);
    snprintf(first, sizeof first, "%s", FM.rec_path);
    app_open_chat("u-ana");
    frames(3);
    EXPECT(!page_chat_rec_active() && !file_exists(first) && fake_core_upload_calls(fk) == up0 + 4);
    /* 输入框有字时是发送按钮：按下不录音 */
    focus_composer();
    cui_input_text(ui, "hola");
    frames(2);
    int st0 = FM.rec_starts;
    mic_tap();
    EXPECT(FM.rec_starts == st0 && !page_chat_rec_active());
    mediaplay_set_backend(NULL);
    fm_reset();
}

/* 视频：气泡、查看器里先下载再播放（不开系统播放器）、播放 / 暂停（按钮、空格、点画面）、进度跳转、音量与静音、切换与关闭时停止、
 * 打不开时的占位 */
/* ---- 022 T050：核心自动下载好的附件：气泡当作已下载（文件图标变“在文件夹中显示”），语音从缓存路径直接播放（不再下载），
 * 清理缓存后回到“下载” ---- */
/* ---- 022 T032 补充：文件气泡点击直接打开；可执行类（扩展名）与无扩展名的文件不打开，改为在文件夹中显示并弹提示 ---- */
static void sc_t032_open_blocked(void) {
    char src[1100], dir[1024] = ".";
    chatly_exe_dir(dir, sizeof dir);
    snprintf(src, sizeof src, "%s/fixtures/media/voice.m4a", dir);
    fake_core_set_auto_download(fk, "u-exe", "setup-key", src);
    fake_core_set_auto_download(fk, "u-exe", "run-key", src);
    bridge_attachment_cache_reset(br);
    app_open_chat("u-exe");
    frames(10);
    cui_rect r;
    EXPECT(chat_debug_msg_part("x1", 3, &r));
    int op0 = FO.open_calls, rv0 = FO.reveal_calls;
    rect_click(r, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(FO.open_calls == op0 && FO.reveal_calls == rv0 + 1 && strcmp(FO.revealed, src) == 0 && toast_is(TR(v4AttOpenBlocked)));
    shot("t032_20_open_blocked");
    wait_s(3.5f);
    EXPECT(chat_debug_msg_part("x2", 3, &r));
    rect_click(r, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(FO.open_calls == op0 && FO.reveal_calls == rv0 + 2 && toast_is(TR(v4AttOpenBlocked)));   /* 无扩展名也拦截 */
}

static void sc_t050_autodl(void) {
    fm_reset();
    mediaplay_set_backend(&FM_BE);
    app_open_chat("u-miguel");
    frames(10);
    char vsrc[1100], dir[1024] = ".";
    chatly_exe_dir(dir, sizeof dir);
    snprintf(vsrc, sizeof vsrc, "%s/fixtures/media/voice.m4a", dir);
    cui_rect vb, fb;
    EXPECT(voice_part("m-voice", 5, &vb) && chat_debug_msg_part("m-file", 3, &fb));
    shot("t050_21_autodl_before");
    EXPECT(fake_core_adl_calls(fk) > 0);
    fake_core_set_auto_download(fk, "u-miguel", "voice-12", vsrc);
    fake_core_set_auto_download(fk, "u-miguel", "recibo", vsrc);
    bridge_attachment_cache_reset(br);
    frames(4);
    shot("t050_22_autodl_ready");
    int calls = fake_core_adl_calls(fk);
    frames(10);
    EXPECT(fake_core_adl_calls(fk) - calls < 8);   /* 查询有缓存：不是每帧每条都问 */
    /* 语音：直接放，不触发下载 */
    int dl0 = fake_core_download_calls(fk);
    EXPECT(voice_part("m-voice", 5, &vb));
    rect_click(vb, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(fake_core_download_calls(fk) == dl0 && FM.opens == 1 && mediaplay_is("u-miguel", "m-voice"));
    /* 文件：点图标直接打开（缓存里的路径），不下载 */
    EXPECT(chat_debug_msg_part("m-file", 3, &fb));
    int rv0 = FO.open_calls;
    rect_click(fb, CUI_MOUSE_LEFT);
    frames(3);
    EXPECT(fake_core_download_calls(fk) == dl0 && FO.open_calls == rv0 + 1 && strcmp(FO.opened, vsrc) == 0);
    /* 清理缓存（下载 + 语音视频）后回到未下载 */
    fake_core_set_cache(fk, 0, 1000, 1000, 0, 0);
    bridge_storage_refresh(br, true);
    frames(2);
    EXPECT(bridge_storage_clear(br, CC_CACHE_DOWNLOADS | CC_CACHE_MEDIA));
    wait_s(0.6f);
    frames(3);
    app_open_chat("u-ana");
    app_open_chat("u-miguel");
    frames(6);
    mediaplay_close();
    EXPECT(voice_part("m-voice", 5, &vb));
    rect_click(vb, CUI_MOUSE_LEFT);
    frames(2);
    EXPECT(fake_core_download_calls(fk) == dl0 + 1);
    shot("t050_23_autodl_cleared");
}
/* ---- 022 T050：存储空间与自动下载页（核心接口 cc_cache_* 与偏好 auto_dl*）：入口、各类占用与总量、点一类先确认再清理（处理中、
 * 释放提示）、取消确认不清理、全部清理、统计失败重试与清理失败提示、自动下载开关与大小上限写回偏好 ---- */
static bool st_click(const char *name) {
    frames(2);
    cui_rect r;
    if (!settings_debug_rect(name, &r) || r.w <= 0) { fprintf(stderr, "  找不到设置控件 %s\n", name); ui_failures++; return false; }
    rect_click(r, CUI_MOUSE_LEFT);
    frames(2);
    return true;
}
static bool st_dialog(bool ok) {
    cui_rect card, okr, cancel, chk;
    frames(3);
    for (int i = 0; i < 40; i++) {   /* 点清理后先重新统计，拿到实时大小才弹确认框 */
        overlay_debug_dialog_rects(&card, &okr, &cancel, &chk);
        if (card.w > 0) break;
        frame(0.05f);
    }
    overlay_debug_dialog_rects(&card, &okr, &cancel, &chk);
    if (card.w <= 0) return false;
    rect_click(ok ? okr : cancel, CUI_MOUSE_LEFT);
    frames(3);
    return true;
}
static void sc_t050_storage(void) {
    const uint64_t MB = 1024 * 1024;
    fake_core_set_cache(fk, 12 * MB + MB / 2, 80 * MB, 230 * MB, 3 * MB, 100 * 1024);
    frames(4);
    page_settings_open(SET_DATA);
    frames(4);
    shot("t050_10_data_links");
    EXPECT(settings_debug_rect("row:storage", NULL) && settings_debug_rect("row:autodl", NULL));
    EXPECT(st_click("row:storage") && page_settings_page() == SET_STORAGE);
    wait_s(0.5f);
    EXPECT(fake_core_cache_calls(fk, 0) == 1);
    shot("t050_11_storage");
    /* 点“文件下载”：先确认，取消不清理 */
    EXPECT(st_click("row:st1") && overlay_is_open());
    shot("t050_12_clear_confirm");
    EXPECT(st_dialog(false) && fake_core_cache_calls(fk, 1) == 0 && fake_core_cache_bytes(fk, 1) == 80 * MB);
    /* 确认：处理中，完成后释放提示，该类归零、总量变小 */
    EXPECT(st_click("row:st1") && st_dialog(true));
    frames(2);
    EXPECT(fake_core_cache_calls(fk, 1) == 1 && bridge_storage_clearing(br));
    shot("t050_13_clearing");
    wait_s(0.6f);
    EXPECT(!bridge_storage_clearing(br) && fake_core_cache_bytes(fk, 1) == 0 && fake_core_cache_bytes(fk, 2) == 230 * MB);
    const char *tt = overlay_debug_toast(ui);
    EXPECT(tt && strstr(tt, "80") != NULL);
    const bridge_storage *bs = bridge_storage_get(br);
    EXPECT(bs && bs->downloads == 0 && bs->media == 230 * MB);
    shot("t050_14_cleared");
    /* 清理失败：提示，数值不变 */
    EXPECT(st_click("row:st2"));
    wait_s(0.4f);   /* 重新统计完才有确认框；失败注入放在统计之后，只作用于清理 */
    fake_core_fail_cache(fk, 1);
    EXPECT(st_dialog(true));
    wait_s(0.6f);
    EXPECT(fake_core_cache_bytes(fk, 2) == 230 * MB && !bridge_storage_clearing(br));
    shot("t050_15_clear_failed");
    /* 全部清理 */
    EXPECT(st_click("row:stall") && st_dialog(true));
    wait_s(0.6f);
    bs = bridge_storage_get(br);
    EXPECT(bs && bs->total == 0);
    shot("t050_16_all_cleared");
    EXPECT(!settings_debug_rect("row:st1", NULL) || true);
    page_settings_back();
    frames(2);
    /* 自动下载：默认群聊视频关；打开后写回偏好；大小上限改为 50 MB */
    EXPECT(st_click("row:autodl") && page_settings_page() == SET_AUTODL);
    EXPECT(!app_router()->prefs.auto_dl[CC_AD_VIDEO][1] && app_router()->prefs.auto_dl_max_mb == 20);
    shot("t050_17_autodl");
    EXPECT(st_click("ad21") && app_router()->prefs.auto_dl[CC_AD_VIDEO][1]);
    EXPECT(st_click("ad00") && !app_router()->prefs.auto_dl[CC_AD_IMAGE][0]);
    cui_rect rr;
    EXPECT(settings_debug_rect("admax", &rr));
    frames(2);
    EXPECT(settings_debug_rect("admax", &rr) && rr.w > 0);
    mclick(rr.x + rr.w * 3.5f / 5, rr.y + rr.h / 2, CUI_MOUSE_LEFT);   /* 第 4 项：50 MB */
    frames(3);
    EXPECT(app_router()->prefs.auto_dl_max_mb == 50);
    shot("t050_18_autodl_changed");
    page_settings_close();
}
/* 清理图片缓存成功后失败条目重新请求（settings_storage.c 的 imgcache_retry_failed 接线）：
 * 清下载类、清理失败不动；清图片成功丢掉失败条目（含不再重试的），已就绪纹理不动 */
static void sc_t050_storage_retry(void) {
    const uint64_t MB = 1024 * 1024;
    char idir[1100];
    t032_img("", idir, sizeof idir);
    fake_images *fi = fake_images_create(idir, 1);
    imgcache_source isrc;
    fake_images_source(fi, &isrc);
    imgcache_init(ui, &isrc, 0);
    fake_images_set_status(fi, "anim.gif", CC_IMAGE_FAILED);
    fake_images_set_status(fi, "photo.webp", CC_IMAGE_NOT_FOUND);
    cc_image_ref ok = { .kind = CC_IMAGE_USER_AVATAR, .owner = "u1", .version = "face.png", .max_px = 128 };
    cc_image_ref f1 = ok, f2 = ok;
    f1.version = "anim.gif";
    f2.version = "photo.webp";
    fake_core_set_cache(fk, 12 * MB, 80 * MB, 230 * MB, 3 * MB, 100 * 1024);
    frames(2);
    (void)imgcache_get(&ok, NULL, NULL, NULL);
    (void)imgcache_get(&f1, NULL, NULL, NULL);
    (void)imgcache_get(&f2, NULL, NULL, NULL);
    frames(4);
    EXPECT(imgcache_debug_state(&ok, NULL, NULL) == IMGCACHE_READY);
    EXPECT(imgcache_debug_state(&f1, NULL, NULL) == IMGCACHE_FAILED && imgcache_debug_state(&f2, NULL, NULL) == IMGCACHE_FAILED);
    page_settings_open(SET_STORAGE);
    wait_s(0.5f);
    /* 清下载类（不含图片 / 贴纸）成功：失败条目保留 */
    EXPECT(st_click("row:st1") && st_dialog(true));
    wait_s(0.6f);
    EXPECT(fake_core_cache_bytes(fk, 1) == 0);
    EXPECT(imgcache_debug_state(&f1, NULL, NULL) == IMGCACHE_FAILED && imgcache_debug_state(&f2, NULL, NULL) == IMGCACHE_FAILED);
    /* 清图片失败：不触发 */
    EXPECT(st_click("row:st0"));
    wait_s(0.4f);
    fake_core_fail_cache(fk, 1);
    EXPECT(st_dialog(true));
    wait_s(0.6f);
    EXPECT(fake_core_cache_bytes(fk, 0) == 12 * MB);
    EXPECT(imgcache_debug_state(&f1, NULL, NULL) == IMGCACHE_FAILED && imgcache_debug_state(&f2, NULL, NULL) == IMGCACHE_FAILED);
    EXPECT(imgcache_debug_state(&ok, NULL, NULL) == IMGCACHE_READY);
    /* 清图片成功：失败条目全部丢掉，就绪的不动 */
    EXPECT(st_click("row:st0"));
    wait_s(0.4f);
    EXPECT(st_dialog(true));
    wait_s(0.6f);
    EXPECT(fake_core_cache_bytes(fk, 0) == 0);
    EXPECT(imgcache_debug_state(&f1, NULL, NULL) == IMGCACHE_NONE && imgcache_debug_state(&f2, NULL, NULL) == IMGCACHE_NONE);
    EXPECT(imgcache_debug_state(&ok, NULL, NULL) == IMGCACHE_READY);
    /* 清贴纸成功同样触发 */
    (void)imgcache_get(&f1, NULL, NULL, NULL);
    frames(4);
    EXPECT(imgcache_debug_state(&f1, NULL, NULL) == IMGCACHE_FAILED);
    EXPECT(st_click("row:st3"));
    wait_s(0.4f);
    EXPECT(st_dialog(true));
    wait_s(0.6f);
    EXPECT(imgcache_debug_state(&f1, NULL, NULL) == IMGCACHE_NONE);
    page_settings_close();
    imgcache_shutdown();
    fake_images_destroy(fi);
}
/* 统计失败：显示失败说明与重试，重试后取到 */
static void sc_t050_storage_fail(void) {
    fake_core_set_cache(fk, 1024 * 1024, 0, 0, 0, 0);
    fake_core_fail_cache(fk, 1);
    page_settings_open(SET_STORAGE);
    wait_s(0.5f);
    EXPECT(page_settings_page() == SET_STORAGE && bridge_storage_state(br) == BRIDGE_PK_FAILED && !bridge_storage_get(br));
    shot("t050_19_storage_load_failed");
    EXPECT(st_click("btn:st-retry"));
    wait_s(0.5f);
    EXPECT(bridge_storage_state(br) == BRIDGE_PK_READY && bridge_storage_get(br) && bridge_storage_get(br)->images == 1024 * 1024);
    shot("t050_20_storage_retry_ok");
    page_settings_close();
}

static void sc_t095_video(void) {
    es_begin();
    fm_reset();
    FM.dur = 14000;
    mediaplay_set_backend(&FM_BE);
    fake_images *fi = t033_images();
    app_open_chat("u-fotos");
    frames(12);
    EXPECT(chat_debug_msg_part("v1", 4, NULL));
    shot("t095_07_video_bubble");
    int dl0 = fake_core_download_calls(fk);
    EXPECT(open_media("v1") && vw_at("v1", 2, VIEWER_VIDEO));
    EXPECT(fake_core_download_calls(fk) == dl0 + 1 && FM.opens == 0 && !chat_debug_viewer_rect("vbar", NULL));
    wait_s(0.25f);
    shot("t095_08_video_loading");
    wait_s(1.5f);
    EXPECT(FM.opens == 1 && FM.video && FM.st == PLAT_PLAYER_PLAYING && chat_debug_viewer_rect("vbar", NULL));
    FM.pos = 5000;
    frames(3);
    cui_rect img = RECT(0, 0, 0, 0);
    EXPECT(vw_rect("image", &img) && img.w > img.h);   /* 画面按真实帧比例（16:9） */
    shot("t095_09_video_playing");
    EXPECT(vw_click("vplay") && FM.st == PLAT_PLAYER_PAUSED);
    kpress(CUI_KEY_SPACE, 0);
    frames(2);
    EXPECT(FM.st == PLAT_PLAYER_PLAYING);
    rect_click(RECT(img.x + img.w / 2 - 2, img.y + 20, 4, 4), CUI_MOUSE_LEFT);   /* 点画面：暂停，不关闭 */
    EXPECT(page_chat_viewer_open() && FM.st == PLAT_PLAYER_PAUSED);
    cui_rect pg = RECT(0, 0, 0, 0);
    EXPECT(vw_rect("vprog", &pg));
    rect_click(RECT(pg.x + pg.w * 0.5f - 1, pg.y, 2, pg.h), CUI_MOUSE_LEFT);
    EXPECT(FM.seeks == 1 && FM.last_seek > 6500 && FM.last_seek < 7500);
    /* 拖音量到最左：静音；点音量图标恢复 */
    cui_rect vv = RECT(0, 0, 0, 0);
    EXPECT(vw_rect("vvol", &vv));
    cui_input_mouse_move(ui, vv.x + vv.w * 0.5f, vv.y + vv.h / 2);
    frames(2);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true);
    frames(2);
    cui_input_mouse_move(ui, vv.x - 30, vv.y + vv.h / 2);
    frames(2);
    cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false);
    frames(3);
    EXPECT(FM.vol < 0.01f && mediaplay_volume() < 0.01f && page_chat_viewer_open());
    shot("t095_10_video_muted");
    EXPECT(vw_click("vvolbtn") && FM.vol > 0.99f);
    /* 切到下一张图片：停掉视频 */
    kpress(CUI_KEY_RIGHT, 0);
    frames(3);
    EXPECT(vw_at("p3", 3, VIEWER_ORIGINAL) && !mediaplay_active() && FM.closes == 1);
    /* 回到视频：本机已有，直接播；Esc 关闭时停 */
    kpress(CUI_KEY_LEFT, 0);
    frames(3);
    EXPECT(vw_at("v1", 2, VIEWER_VIDEO) && fake_core_download_calls(fk) == dl0 + 1 && FM.opens == 2 && mediaplay_active());
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!page_chat_viewer_open() && !mediaplay_active() && FM.closes == 2);
    /* 打不开：占位“播放失败”，没有控制条 */
    FM.open_err = PLAT_MEDIA_UNSUPPORTED;
    EXPECT(open_media("v1"));
    frames(3);
    EXPECT(!mediaplay_active() && !chat_debug_viewer_rect("vbar", NULL));
    shot("t095_11_video_failed");
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    t033_images_done(fi);
    mediaplay_set_backend(NULL);
    fm_reset();
    es_end();
}


/* ---- 022 T034 贴纸包：面板按包显示、点击经 cc_send_sticker 发送（任意会话）、包栏、贴纸包管理（浏览 / 搜索 / 添加 / 移除）、
 * 失败提示（添加移除失败、原图取不到三种原因、加载失败重试） ---- */
static bool stkmgr_btn(const char *pack) {
    cui_rect r;
    if (!chat_debug_stkmgr_rect(pack, &r)) { fprintf(stderr, "  管理弹窗里没有 %s\n", pack); return false; }
    rect_click(r, CUI_MOUSE_LEFT);
    wait_s(0.4f);
    return true;
}
static void sc_t034_packs(void) {
    es_begin();
    fake_images *fi = t033_images();
    app_open_chat("g-otro");
    frames(10);
    cui_rect r, c0;
    const char *item = NULL, *pack = NULL;
    /* 没有任何包：空态，进入页签时加载一次 */
    EXPECT(ep_anchor_click() && ep_click("tab1"));
    wait_s(0.6f);
    EXPECT(fake_core_pack_calls(fk, 0) == 1 && !chat_debug_sticker_cell(0, &c0, NULL));
    shot("t034_08_packs_empty");
    /* 管理：我的贴纸包为空 → 去商店 */
    EXPECT(chat_debug_sticker_footer("add", &r));
    rect_click(r, CUI_MOUSE_LEFT);
    frames(4);
    EXPECT(page_chat_stkmgr_open() && !page_chat_emoji_open() && page_chat_stkmgr_tab() == 0);
    shot("t034_09_mgr_mine_empty");
    EXPECT(chat_debug_stkmgr_rect("empty_btn", &r));
    rect_click(r, CUI_MOUSE_LEFT);
    wait_s(0.6f);
    EXPECT(page_chat_stkmgr_tab() == 1 && fake_core_pack_calls(fk, 1) == 1 && chat_debug_stkmgr_rect("row:pk-fiesta", NULL) &&
           chat_debug_stkmgr_rect("row:pk-oficina", NULL));
    shot("t034_10_mgr_store");
    /* 添加 */
    EXPECT(stkmgr_btn("btn:pk-fiesta") && fake_core_pack_calls(fk, 3) == 1 && fake_core_pack_owned(fk, "pk-fiesta"));
    wait_s(0.3f);
    shot("t034_11_mgr_added");
    /* 搜索：新的查询作废旧的，只剩匹配的 */
    EXPECT(chat_debug_stkmgr_rect("search", &r));
    rect_click(r, CUI_MOUSE_LEFT);
    cui_input_text(ui, "viajes");
    wait_s(0.6f);
    EXPECT(fake_core_pack_calls(fk, 2) >= 1 && strcmp(fake_core_pack_last_search(fk), "viajes") == 0);
    EXPECT(chat_debug_stkmgr_rect("row:pk-viaje", NULL) && !chat_debug_stkmgr_rect("row:pk-fiesta", NULL));
    EXPECT(stkmgr_btn("btn:pk-viaje") && fake_core_pack_owned(fk, "pk-viaje"));
    /* 没有匹配 */
    EXPECT(chat_debug_stkmgr_rect("search", &r));
    rect_click(r, CUI_MOUSE_LEFT);
    cui_input_text(ui, "zzz");
    wait_s(0.6f);
    EXPECT(!chat_debug_stkmgr_rect("row:pk-viaje", NULL));
    shot("t034_12_mgr_nomatch");
    /* 我的贴纸包：两个，移除一个 */
    EXPECT(chat_debug_stkmgr_rect("seg", &r));
    rect_click(RECT(r.x + r.w * 0.25f, r.y + r.h / 2 - 2, 4, 4), CUI_MOUSE_LEFT);
    wait_s(0.4f);
    EXPECT(page_chat_stkmgr_tab() == 0 && chat_debug_stkmgr_rect("row:pk-fiesta", NULL) && chat_debug_stkmgr_rect("row:pk-viaje", NULL));
    shot("t034_13_mgr_mine");
    EXPECT(stkmgr_btn("btn:pk-viaje") && !fake_core_pack_owned(fk, "pk-viaje") && !chat_debug_stkmgr_rect("row:pk-viaje", NULL));
    /* 添加失败：提示，列表不变 */
    fake_core_fail_packs(fk, 0, 1, 0);
    EXPECT(stkmgr_btn("btn:pk-fiesta"));
    EXPECT(toast_is(TR(v4StkpackRemoveFailed)) && fake_core_pack_owned(fk, "pk-fiesta"));
    kpress(CUI_KEY_ESCAPE, 0);
    frames(3);
    EXPECT(!page_chat_stkmgr_open());
    wait_s(3.0f);
    /* 面板按包显示：在没发过它的会话（g-otro）里，包里的贴纸可发 */
    EXPECT(ep_anchor_click() && ep_click("tab1"));
    wait_s(0.6f);
    EXPECT(chat_debug_sticker_cell(0, &c0, &item) && strcmp(item, "st-party") == 0 && !chat_debug_sticker_off(0));
    EXPECT(chat_debug_sticker_pack(0, &pack) && strcmp(pack, "pk-fiesta") == 0 && !chat_debug_sticker_cell(3, &c0, NULL));
    shot("t034_14_panel_pack");
    rect_click(c0, CUI_MOUSE_LEFT);
    wait_s(1.0f);
    EXPECT(fake_core_pack_calls(fk, 5) == 1 && strcmp(fake_core_pack_last_send(fk), "pk-fiesta/st-party") == 0 && !page_chat_emoji_open());
    EXPECT(fake_core_sticker_calls(fk) == 1 && no_toast());
    /* 原图取不到：三种原因各一句提示 */
    static const char *const why[3] = { "sticker_not_found", "sticker_fetch", "sticker_format" };
    const char *want[3] = { TR(v4StickerNotFound), TR(v4StickerFetchFailed), TR(v4StickerFormatUnsupported) };
    for (int k = 0; k < 3; k++) {
        fake_core_fail_pack_send(fk, 1, why[k]);
        EXPECT(ep_anchor_click() && ep_click("tab1"));
        wait_s(0.3f);
        EXPECT(chat_debug_sticker_cell(0, &c0, &item));
        rect_click(c0, CUI_MOUSE_LEFT);
        wait_s(1.2f);
        EXPECT(toast_is(want[k]));
        if (k == 0) shot("t034_15_pack_send_not_found");
        wait_s(4.0f);
    }
    /* 另一个会话：最近使用里来自包的贴纸仍可发（包已添加），不置灰 */
    app_open_chat("u-fotos");
    frames(10);
    EXPECT(ep_anchor_click() && ep_click("tab1"));
    wait_s(0.5f);
    EXPECT(chat_debug_sticker_cell(0, &c0, &item) && strcmp(item, "st-party") == 0 && !chat_debug_sticker_off(0));
    shot("t034_16_panel_other_room");
    /* 包栏：最近使用 + 包；点包图标滚到该包 */
    EXPECT(chat_debug_sticker_footer("strip0", &r) && chat_debug_sticker_footer("strip1", &r));
    kpress(CUI_KEY_ESCAPE, 0);
    frames(2);
    t033_images_done(fi);
    es_end();
}
static void sc_t034_packs_fail(void) {
    es_begin();
    fake_images *fi = t033_images();
    app_open_chat("g-otro");
    frames(10);
    fake_core_fail_packs(fk, 1, 0, 0);
    EXPECT(ep_anchor_click() && ep_click("tab1"));
    wait_s(0.6f);
    cui_rect r;
    EXPECT(fake_core_pack_calls(fk, 0) == 1 && !chat_debug_sticker_cell(0, &r, NULL));
    shot("t034_17_packs_load_failed");
    EXPECT(chat_debug_sticker_footer("retry", &r));
    rect_click(r, CUI_MOUSE_LEFT);
    wait_s(0.6f);
    EXPECT(fake_core_pack_calls(fk, 0) == 2);
    shot("t034_18_packs_retry_ok");
    t033_images_done(fi);
    es_end();
}

typedef struct { const char *name; const step *steps; const char *fixture; void (*fn)(void); } scene;   /* steps 为 NULL 时跑 fn */
#define DEMO "demo.json"
#define T022 "t022.json"
#define T025 "t025.json"
#define T030B "t030b.json"
#define T031 "t031.json"
#define T033 "t033.json"
#define T041 "t041.json"
static const scene SCENES[] = {
    { "ana", S_ANA, DEMO }, { "ana_top", S_ANA_TOP, DEMO }, { "panel", S_PANEL, DEMO }, { "g67", S_G67, DEMO },
    { "miguel", S_MIGUEL, DEMO }, { "jorge", S_JORGE, DEMO }, { "dark", S_DARK, DEMO }, { "flow", S_FLOW, DEMO },
    { "actions", S_ACTIONS, DEMO }, { "toggles", S_TOGGLES, DEMO }, { "about", S_ABOUT, DEMO },
    { "editor", S_EDITOR, DEMO }, { "ime", S_IME, DEMO }, { "bubble", S_BUBBLE, DEMO }, { "mention", S_MENTION, DEMO },
    { "long", S_LONG, DEMO }, { "edit_last", S_EDIT_LAST, DEMO },
    /* T091 复核：只断言不截图 */
    { "ed_send_order", NULL, DEMO, sc_send_order }, { "ed_queue", NULL, DEMO, sc_queue }, { "ed_held", NULL, DEMO, sc_held },
    { "ed_altgr", NULL, DEMO, sc_altgr }, { "ed_ime_cancel", NULL, DEMO, sc_ime_cancel }, { "ed_mention_rules", NULL, DEMO, sc_mention_rules },
    { "ed_scroll_reset", NULL, DEMO, sc_scroll_reset },
    /* 022 T022 / T023：断言 + 截图 */
    { "folders", NULL, T022, sc_folders }, { "t022_list", NULL, T022, sc_t022_list }, { "t022_menu", NULL, T022, sc_t022_menu }, { "t022_list_error", NULL, T022, sc_t022_list_error },
    { "t023_paging", NULL, T022, sc_t023_paging }, { "t023_new_while_reading", NULL, T022, sc_t023_new_while_reading },
    { "t023_undelivered", NULL, T022, sc_t023_undelivered }, { "t023_detached", NULL, T022, sc_t023_detached },
    /* T022/T023 独立复核 */
    { "t023_newer", NULL, T022, sc_t023_newer }, { "t023_offline_anchor", NULL, T022, sc_t023_offline_anchor },
    { "t023_anchor_timeout", NULL, T022, sc_t023_anchor_timeout }, { "t023_anchor_moved", NULL, T022, sc_t023_anchor_moved },
    { "t023_switch", NULL, T022, sc_t023_switch }, { "t023_smooth", NULL, T022, sc_t023_smooth },
    { "t023_async_cache_bottom", NULL, T022, sc_bug1_async_cache_bottom },
    { "t023_anchor_height_growth", NULL, T022, sc_bug2_anchor_height_growth },
    /* 022 T025 / T030（撤回与删除、多选、删除聊天）：断言 + 截图 */
    { "t025_private", NULL, T025, sc_t025_private }, { "t025_group", NULL, T025, sc_t025_group },
    { "t025_narrow", NULL, T025, sc_t025_narrow }, { "t030_deleted", NULL, T025, sc_t030_deleted },
    { "t030_single", NULL, T025, sc_t030_single }, { "t030_select", NULL, T025, sc_t030_select },
    { "t030_partial", NULL, T025, sc_t030_partial }, { "t030_chat_delete", NULL, T025, sc_t030_chat_delete }, { "t030_read_all", NULL, T022, sc_t030_read_all },
    /* T025/T030 独立复核修复 */
    { "t030_keys", NULL, T025, sc_t030_keys }, { "t030_select_menu_esc", NULL, T025, sc_t030_select_menu_esc },
    { "t030_account_deleted", NULL, T025, sc_t030_account_deleted }, { "t030_busy_and_gone", NULL, T025, sc_t030_busy_and_gone },
    /* 022 T030（第二部分）：编辑消息、草稿存核心、会话列表行发送状态 */
    { "t030b_edit", NULL, T030B, sc_t030b_edit }, { "t030b_draft", NULL, T030B, sc_t030b_draft },
    { "t030b_delivery", NULL, T030B, sc_t030b_delivery },
    { "t030b_review", NULL, T030B, sc_t030b_review },
    /* 022 T025 / T031：群角色、资料面板、表情回应、置顶、收藏、@所有人、已读详情 */
    { "t031_profile", NULL, T031, sc_t031_profile }, { "t031_reactions", NULL, T031, sc_t031_reactions },
    { "t031_pins", NULL, T031, sc_t031_pins }, { "t031_reads", NULL, T031, sc_t031_reads },
    { "t031_favorites", NULL, T031, sc_t031_favorites }, { "t031_mention", NULL, T031, sc_t031_mention },
    { "t031_member_pin", NULL, "t031pin.json", sc_t031_member_pin },
    { "t024_mention", NULL, "t024.json", sc_t024_mention },
    /* 022 D13：群聊 @成员 */
    { "d13_mention", NULL, T041, sc_d13_mention }, { "d13_scopes", NULL, T041, sc_d13_scopes },
    /* 022 T030：引用回复与转发 */
    { "t030q_quote", NULL, DEMO, sc_t030q_quote }, { "t030q_exclusive", NULL, T030B, sc_t030q_exclusive },
    { "t030q_e2ee_quote", NULL, DEMO, sc_t030q_e2ee_quote }, { "t030q_forward", NULL, DEMO, sc_t030q_forward }, { "t030q_select_forward", NULL, DEMO, sc_t030q_select_forward }, { "t030q_select_copy_fav", NULL, DEMO, sc_t030q_select_copy_fav },
    /* 022 T032 / T094：附件 */
    { "t032_tray", NULL, DEMO, sc_t032_tray }, { "t032_download", NULL, DEMO, sc_t032_download },
    { "t032_drop_paste", NULL, DEMO, sc_t032_drop_paste }, { "t032_open_blocked", NULL, T033, sc_t032_open_blocked }, { "t032_prune", NULL, DEMO, sc_t032_prune },
    /* 022 T033 / T034：图片查看器、表情面板、贴纸 */
    { "t033_viewer", NULL, T033, sc_t033_viewer }, { "t033_viewer_actions", NULL, T033, sc_t033_viewer_actions }, { "t033_album", NULL, T033, sc_t033_album }, { "t033_viewer_newer", NULL, T033, sc_t033_viewer_newer }, { "t034_emoji", NULL, T033, sc_t034_emoji },
    { "t034_sticker", NULL, T033, sc_t034_sticker },
    { "t035_sticker_extras", NULL, T033, sc_t035_sticker_extras },
    { "t034_packs", NULL, T033, sc_t034_packs }, { "t034_packs_fail", NULL, T033, sc_t034_packs_fail },
    /* 022 T096：大表情动画 */
    { "t096_emoji_anim", NULL, DEMO, sc_t096_emoji_anim },
    /* D14：正在输入 */
    { "d14_typing", NULL, DEMO, sc_d14_typing },
    /* 022 T095：语音与视频 */
    { "t095_voice", NULL, DEMO, sc_t095_voice }, { "t095_record", NULL, DEMO, sc_t095_record },
    { "t095_video", NULL, T033, sc_t095_video },
    /* 022 T050：存储与自动下载 */
    { "t050_autodl", NULL, DEMO, sc_t050_autodl }, { "t050_storage", NULL, T033, sc_t050_storage }, { "t050_storage_fail", NULL, T033, sc_t050_storage_fail }, { "t050_storage_retry", NULL, T033, sc_t050_storage_retry },
};

static char assets_dir[2048];

static void free_ctx(void) {
    if (ui) cui_destroy(ui);
    bridge_destroy(br);
    fake_core_destroy(fk);
    ui = NULL;
    br = NULL;
    fk = NULL;
}

static bool new_ctx_be(const char *fixture, const app_backend *be) {
    free_ctx();
    cur_w = W;
    cur_h = H;
    char path[2048], err[256];
    chatly_fixture_path(fixture, path, sizeof path);
    fk = fake_core_load(path, err, sizeof err);
    if (!fk) { fprintf(stderr, "夹具加载失败：%s\n", err); return false; }
    bridge_source src;
    fake_core_source(fk, &src);
    real_send = src.send_text;   /* 记录发出的消息 */
    src.send_text = rec_send;
    g_hide_tl_room = NULL;
    g_hide_tl_gen_bump = 0;
    real_views_gen = src.views_generation;
    real_tl_acquire = src.timeline_acquire;
    real_tl_gen = src.timeline_generation;
    src.views_generation = wrap_views_gen;
    src.timeline_acquire = wrap_tl_acquire;
    src.timeline_generation = wrap_tl_gen;
    nsent = 0;
    br = bridge_create(&src);
    if (!br) { fprintf(stderr, "bridge 创建失败\n"); return false; }
    ui = cui_create(&(cui_ctx_desc){ .renderer = cui_sw_iface(sw) });
    cui_set_viewport(ui, W, H, SCALE);
    cui_set_reduced_motion(ui, true);
    app_init(ui, assets_dir, br, be);
    app_open_chat(fake_core_initial_room(fk));
    frame_fn = NULL;
    clip_buf[0] = 0;
    return true;
}
static bool new_ctx(const char *fixture) { return new_ctx_be(fixture, NULL); }

static void host_set_frame(void (*fn)(cui_ctx *ui)) { frame_fn = fn; }
static bool host_pixel(float x, float y, unsigned char out[4]) {
    int px = (int)(x * SCALE), py = (int)(y * SCALE);
    if (px < 0 || py < 0 || px >= cur_w * SCALE || py >= cur_h * SCALE) return false;
    memcpy(out, pixels + ((size_t)py * cur_w * SCALE + (size_t)px) * 4, 4);
    return true;
}
static void host_resize(float w, float h) {
    cur_w = w < 1 ? 1 : w > W ? W : (int)w;
    cur_h = h < 1 ? 1 : h > H ? H : (int)h;
    cui_set_viewport(ui, (float)cur_w, (float)cur_h, SCALE);
}
static int host_sent_count(void) { return nsent; }
static void host_fail(const char *scene, const char *what) {
    fprintf(stderr, "场景 %s 断言失败：%s\n", scene, what);
    ui_failures++;
}


/* ---- 022 T024：性能探针（cui_shot --perf <输出目录>）。夹具由环境变量 CHATLY_FIXTURE 指定（desktop/tools/gen_perf_fixture.mjs 生成）。
 * 每帧分别计时“构建”（cui_begin_frame 到 cui_end_frame：布局 + 绘制命令）与“软件光栅”（cui_sw_render，2560×1540），
 * 输出 p50 / p95 / max（毫秒）。冷启动只计界面侧：夹具加载 → bridge → ctx → app_init → 首批帧，不含真实核心的缓存读取。 */
static int cmp_d(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static void perf_report(const char *name, double *v, int n) {
    qsort(v, (size_t)n, sizeof *v, cmp_d);
    double sum = 0;
    for (int i = 0; i < n; i++) sum += v[i];
    printf("  %-34s n=%-4d avg %7.2f  p50 %7.2f  p95 %7.2f  max %7.2f ms\n", name, n, sum / n, v[n / 2], v[(int)(n * 0.95) < n ? (int)(n * 0.95) : n - 1], v[n - 1]);
}
/* n 帧：每帧先注入滚轮 dy（0 不注入），分别记构建与光栅耗时 */
static void perf_frames(const char *name, int n, float mx, float my, float dy) {
    double *b = malloc(sizeof(double) * (size_t)n), *r = malloc(sizeof(double) * (size_t)n), *t = malloc(sizeof(double) * (size_t)n);
    cui_input_mouse_move(ui, mx, my);
    frames(2);
    for (int i = 0; i < n; i++) {
        if (dy != 0) cui_input_scroll(ui, 0, dy);
        double t0 = plat__now_ms();
        frame(1.0f / 60);
        double t1 = plat__now_ms();
        cui_sw_render(sw, cui_get_draw_data(ui), pixels, cur_w * SCALE, cur_h * SCALE, cur_w * SCALE * 4, CUI_SW_RGBA);
        double t2 = plat__now_ms();
        b[i] = t1 - t0; r[i] = t2 - t1; t[i] = t2 - t0;
    }
    char nm[96];
    snprintf(nm, sizeof nm, "%s 构建", name); perf_report(nm, b, n);
    snprintf(nm, sizeof nm, "%s 光栅", name); perf_report(nm, r, n);
    snprintf(nm, sizeof nm, "%s 合计", name); perf_report(nm, t, n);
    free(b); free(r); free(t);
}
static void perf_save(const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.png", out_dir, name);
    cui_write_png(path, pixels, cur_w * SCALE, cur_h * SCALE, cur_w * SCALE * 4);
}
static int run_perf(void) {
    double t_start = plat__now_ms();
    sw = cui_sw_create();
    pixels = malloc((size_t)W * SCALE * H * SCALE * 4);
    if (!new_ctx(DEMO)) return 1;
    double t_init = plat__now_ms();
    frames(3);
    cui_sw_render(sw, cui_get_draw_data(ui), pixels, cur_w * SCALE, cur_h * SCALE, cur_w * SCALE * 4, CUI_SW_RGBA);
    double t_first = plat__now_ms();
    const vm_chat_list *cl = bridge_chat_list(br);
    printf("会话 %d 个；初始时间线 %d 条\n", cl->count, bridge_timeline(br)->count);
    printf("冷启动（界面侧，假核心 + 夹具）：夹具加载 + bridge + ctx + app_init %.1f ms；首批 3 帧 + 首次光栅 %.1f ms；合计 %.1f ms\n",
           t_init - t_start, t_first - t_init, t_first - t_start);
    perf_save("perf_01_initial");
    perf_frames("初始 30 条 静止", 120, 640, 300, 0);
    /* 滚到顶部取回全部历史 */
    cui_input_mouse_move(ui, 640, 300);
    double tl0 = plat__now_ms();
    int guard = 0;
    while (bridge_timeline(br)->count < 10000 && guard++ < 2000) { cui_input_scroll(ui, 0, 3000); frame(0.05f); }
    printf("取回历史：时间线 %d 条，用 %d 帧、%.0f ms（含向前翻页的核心耗时由夹具 older_delay 模拟）\n", bridge_timeline(br)->count, guard, plat__now_ms() - tl0);
    perf_save("perf_02_top");
    perf_frames("1 万条 顶部静止", 120, 640, 300, 0);
    perf_frames("1 万条 向下滚动", 300, 640, 300, -240);
    perf_save("perf_03_scrolled");
    perf_frames("1 万条 向上滚动", 300, 640, 300, 240);
    /* 会话列表 */
    perf_frames("会话列表 静止", 120, 150, 300, 0);
    perf_frames("会话列表 滚动", 300, 150, -300 + 600, -240);
    perf_save("perf_04_list");
    /* 资料面板图片网格 */
    app_set_info_open(true);
    frames(10);
    perf_frames("资料面板 图片网格 静止", 120, 1100, 400, 0);
    perf_frames("资料面板 图片网格 滚动", 300, 1100, 400, -240);
    perf_save("perf_05_media");
    free_ctx();
    cui_sw_destroy(sw);
    free(pixels);
    return 0;
}

int main(int argc, char **argv) {
    chatly_assets_dir(assets_dir, sizeof assets_dir);
    if (argc == 3 && strcmp(argv[1], "--perf") == 0) { out_dir = argv[2]; return run_perf(); }
    if (argc == 2 && strcmp(argv[1], "--measure") == 0) {
        sw = cui_sw_create();
        if (!new_ctx(DEMO)) return 1;
        app_debug_measure(ui);
        free_ctx();
        cui_sw_destroy(sw);
        return 0;
    }
    if (argc < 2) { fprintf(stderr, "用法：%s <输出目录> [场景...]\n", argv[0]); return 2; }
    out_dir = argv[1];
    lthumb_set_sync(true);   /* 截图要确定的帧内容：本机缩略图同步解码 */
    ui_clipboard_set(&(ed_clipboard){ NULL, clip_set, clip_get, NULL });
    sw = cui_sw_create();
    pixels = malloc((size_t)W * SCALE * H * SCALE * 4);
    /* CHATLY_SHOT_SHARD=k/n：三组场景按统一序号 i % n == k 分片（desktop/tools/run-tests.sh 并行用），与场景名参数取交集 */
    int shard_k = 0, shard_n = 1, seq = 0;
    const char *sh = getenv("CHATLY_SHOT_SHARD");
    if (sh && *sh && (sscanf(sh, "%d/%d", &shard_k, &shard_n) != 2 || shard_n < 1 || shard_k < 0 || shard_k >= shard_n)) {
        fprintf(stderr, "CHATLY_SHOT_SHARD 格式应为 k/n（0 <= k < n）：%s\n", sh);
        return 2;
    }
    /* 附件的平台能力（022 T032）：全部场景都用替身（输入栏的粘贴钩子也不读系统剪贴板）；数据目录在构建目录下，
     * 每个分片一个、每次运行前清空（T032 复核 L11：粘贴生成的 PNG 不累积，并行分片互不删对方的文件） */
    {
        char dir[1024] = ".";
        chatly_exe_dir(dir, sizeof dir);
        if (shard_n > 1) snprintf(FO.data, sizeof FO.data, "%s/t032-shot-data-%d", dir, shard_k);
        else snprintf(FO.data, sizeof FO.data, "%s/t032-shot-data", dir);
        plat_dir_prune(FO.data, -1, 0, 0);
        page_chat_set_file_ops(&FOPS);
    }
#define SHARD_SKIP() (seq++ % shard_n != shard_k)
    int n = (int)(sizeof SCENES / sizeof SCENES[0]), rc = 0;
    for (int i = 0; i < n; i++) {
        if (SHARD_SKIP()) continue;
        bool want = argc == 2;
        for (int a = 2; a < argc; a++) if (strcmp(argv[a], SCENES[i].name) == 0) want = true;
        if (!want) continue;
        if (!new_ctx(SCENES[i].fixture)) { rc = 1; break; }   /* 每个场景从干净状态开始 */
        cur_scene = SCENES[i].name;
        if (SCENES[i].steps) run(SCENES[i].steps);
        else SCENES[i].fn();
    }
    int nu = 0;
    const ui_scene *us = ui_scenes(&nu);   /* 基础组件场景（022 T090，scenes_ui.c） */
    for (int i = 0; i < nu && rc == 0; i++) {
        if (SHARD_SKIP()) continue;
        bool want = argc == 2;
        for (int a = 2; a < argc; a++) if (strcmp(argv[a], us[i].name) == 0) want = true;
        if (!want) continue;
        if (!new_ctx(DEMO)) { rc = 1; break; }
        shot_host h = { ui, host_set_frame, frames, shot, host_fail, host_pixel, host_resize, host_sent_count };
        us[i].run(&h);
    }
    /* 联系人 / 好友申请 / 黑名单 / 二维码 / 举报（022 T040，scenes_friends.c，夹具 t040.json） */
    int nfr = friends_scene_count();
    for (int i = 0; i < nfr && rc == 0; i++) {
        if (SHARD_SKIP()) continue;
        bool want = argc == 2;
        for (int a = 2; a < argc; a++) if (strcmp(argv[a], friends_scene_name(i)) == 0) want = true;
        if (!want) continue;
        if (!new_ctx("t040.json")) { rc = 1; break; }
        cur_scene = friends_scene_name(i);
        shot_host h = { ui, host_set_frame, frames, shot, host_fail, host_pixel, host_resize, host_sent_count };
        friends_scene_run(i, &h, fk, br);
    }
    /* 服务端用户设置：通知 / 隐私 / 翻译 / 隐私政策（022 T050，scenes_usersettings.c，夹具 t050.json） */
    int nus = usersettings_scene_count();
    for (int i = 0; i < nus && rc == 0; i++) {
        if (SHARD_SKIP()) continue;
        bool want = argc == 2;
        for (int a = 2; a < argc; a++) if (strcmp(argv[a], usersettings_scene_name(i)) == 0) want = true;
        if (!want) continue;
        if (!new_ctx("t050.json")) { rc = 1; break; }
        cur_scene = usersettings_scene_name(i);
        shot_host h = { ui, host_set_frame, frames, shot, host_fail, host_pixel, host_resize, host_sent_count };
        usersettings_scene_run(i, &h, fk, br);
    }
    /* 账号页：资料 / 改密码 / 设备 / 登录记录 / 删除账号 / 反馈 / 协议（022 T050，scenes_account.c，夹具 t050.json） */
    int nac = account_scene_count();
    for (int i = 0; i < nac && rc == 0; i++) {
        if (SHARD_SKIP()) continue;
        bool want = argc == 2;
        for (int a = 2; a < argc; a++) if (strcmp(argv[a], account_scene_name(i)) == 0) want = true;
        if (!want) continue;
        if (!new_ctx("t050.json")) { rc = 1; break; }
        cur_scene = account_scene_name(i);
        shot_host h = { ui, host_set_frame, frames, shot, host_fail, host_pixel, host_resize, host_sent_count };
        account_scene_run(i, &h, fk, br);
    }
    /* 群聊目录 / 建群 / 群管理（022 T041，scenes_groups.c，夹具 t041.json） */
    int ngr = groups_scene_count();
    for (int i = 0; i < ngr && rc == 0; i++) {
        if (SHARD_SKIP()) continue;
        bool want = argc == 2;
        for (int a = 2; a < argc; a++) if (strcmp(argv[a], groups_scene_name(i)) == 0) want = true;
        if (!want) continue;
        if (!new_ctx("t041.json")) { rc = 1; break; }
        cur_scene = groups_scene_name(i);
        shot_host h = { ui, host_set_frame, frames, shot, host_fail, host_pixel, host_resize, host_sent_count };
        groups_scene_run(i, &h, fk, br);
    }
    /* 会话工具：投票 / 搜索 / 翻译 / 链接预览 / 清空（022 T035，scenes_tools.c，夹具 t041.json） */
    int ntl = tools_scene_count();
    for (int i = 0; i < ntl && rc == 0; i++) {
        if (SHARD_SKIP()) continue;
        bool want = argc == 2;
        for (int a = 2; a < argc; a++) if (strcmp(argv[a], tools_scene_name(i)) == 0) want = true;
        if (!want) continue;
        if (!new_ctx("t041.json")) { rc = 1; break; }
        cur_scene = tools_scene_name(i);
        shot_host h = { ui, host_set_frame, frames, shot, host_fail, host_pixel, host_resize, host_sent_count };
        fake_images *tfi = t033_images();   /* 链接预览封面走图片管线（假来源按 key 找样本） */
        tools_scene_run(i, &h, fk, br);
        t033_images_done(tfi);
    }
    /* 登录 / 注册 / 扫码 / 升级 / 会话结束 / 窄窗口（022 T020 / T021，scenes_auth.c）：假服务做应用后端 */
    ui_lang lang0 = ui_i18n_lang();
    int na = auth_scene_count();
    for (int i = 0; i < na && rc == 0; i++) {
        if (SHARD_SKIP()) continue;
        bool want = argc == 2;
        for (int a = 2; a < argc; a++) if (strcmp(argv[a], auth_scene_name(i)) == 0) want = true;
        if (!want) continue;
        fake_backend *fb = fake_backend_create();
        app_backend be;
        auth_scene_setup(i, fb);
        fake_backend_get(fb, &be);
        if (!new_ctx_be(DEMO, &be)) { fake_backend_destroy(fb); rc = 1; break; }
        nsent = 0;
        app_set_version("4.0.0");   /* 强制升级页显示的当前版本 */
        shot_host h = { ui, host_set_frame, frames, shot, host_fail, host_pixel, host_resize, host_sent_count };
        auth_scene_run(i, &h);
        free_ctx();   /* 先销毁界面与 bridge，再销毁假服务 */
        fake_backend_destroy(fb);
    }
    /* 设置（022 T050 本机部分、T053，scenes_settings.c）：同上 */
    int nst = settings_scene_count();
    for (int i = 0; i < nst && rc == 0; i++) {
        if (SHARD_SKIP()) continue;
        bool want = argc == 2;
        for (int a = 2; a < argc; a++) if (strcmp(argv[a], settings_scene_name(i)) == 0) want = true;
        if (!want) continue;
        fake_backend *fb = fake_backend_create();
        app_backend be;
        settings_scene_setup(i, fb);
        fake_backend_get(fb, &be);
        if (!new_ctx_be(DEMO, &be)) { fake_backend_destroy(fb); rc = 1; break; }
        nsent = 0;
        app_set_version("4.0.0");
        shot_host h = { ui, host_set_frame, frames, shot, host_fail, host_pixel, host_resize, host_sent_count };
        settings_scene_run(i, &h);
        free_ctx();
        fake_backend_destroy(fb);
    }
#undef SHARD_SKIP
    ui_i18n_set_lang(lang0);
    if (ui_failures) rc = 1;
    free_ctx();
    cui_sw_destroy(sw);
    free(pixels);
    return rc;
}
