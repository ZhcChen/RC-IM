/* 基础组件纯逻辑单测（022 T090）：浮层定位翻转、菜单键盘导航与快捷键、关闭条件、悬浮提示计时、
 * 可变行高虚拟列表的可见区 / 命中 / 锚点、细滚动条、头像色号与首字母、分段 / 单选移动。 */
#include "ui/comp_logic.h"
#include "ui/motion_logic.h"
#include "ui/overlay_logic.h"
#include "ui/vlist.h"

#include <math.h>
#include <stdlib.h>

#include "ui_check.h"

#define NEAR(a, b) (fabsf((float)(a) - (float)(b)) < 0.01f)

void test_ov_place_point(void) {
    /* 窗口 1280×770，菜单 220×300，margin 8 */
    ov_place p = ov_place_at_point(100, 100, 220, 300, 1280, 770, 8, false);
    CHECK(!p.flip_x && !p.flip_y && !p.clipped);
    CHECK(NEAR(p.r.x, 100) && NEAR(p.r.y, 100) && NEAR(p.r.w, 220) && NEAR(p.r.h, 300));
    /* 右侧放不下：向左翻，右缘对齐鼠标 */
    p = ov_place_at_point(1200, 100, 220, 300, 1280, 770, 8, false);
    CHECK(p.flip_x && !p.flip_y && NEAR(p.r.x, 980));
    /* 正好放下（x + w == vw - margin）不翻 */
    p = ov_place_at_point(1052, 100, 220, 300, 1280, 770, 8, false);
    CHECK(!p.flip_x && NEAR(p.r.x, 1052));
    p = ov_place_at_point(1053, 100, 220, 300, 1280, 770, 8, false);
    CHECK(p.flip_x && NEAR(p.r.x, 833));
    /* 下方放不下：向上翻，下缘对齐鼠标 */
    p = ov_place_at_point(100, 700, 220, 300, 1280, 770, 8, false);
    CHECK(p.flip_y && NEAR(p.r.y, 400));
    /* 上下都放不下：贴底 */
    p = ov_place_at_point(100, 200, 220, 600, 1280, 770, 8, false);
    CHECK(p.flip_y && NEAR(p.r.y, 770 - 8 - 600));
    /* 左侧也放不下（窄窗口）：不翻，夹回窗口 */
    p = ov_place_at_point(150, 100, 220, 300, 300, 770, 8, false);
    CHECK(!p.flip_x && NEAR(p.r.x, 300 - 8 - 220));
    /* prefer_leading：默认向左；左侧放不下时改回向右 */
    p = ov_place_at_point(600, 100, 220, 300, 1280, 770, 8, true);
    CHECK(p.flip_x && NEAR(p.r.x, 380));
    p = ov_place_at_point(100, 100, 220, 300, 1280, 770, 8, true);
    CHECK(!p.flip_x && NEAR(p.r.x, 100));
    /* 比窗口高：压到窗口高度并标记 clipped */
    p = ov_place_at_point(100, 100, 220, 900, 1280, 770, 8, false);
    CHECK(p.clipped && NEAR(p.r.h, 754) && NEAR(p.r.y, 8));
    /* 比窗口宽：压到窗口宽度 */
    p = ov_place_at_point(10, 10, 500, 100, 300, 770, 8, false);
    CHECK(NEAR(p.r.w, 284) && NEAR(p.r.x, 8));
    /* 锚点在窗口底边之外（键盘 / 程序触发）：向上翻后仍夹回窗口内 */
    p = ov_place_at_point(100, 900, 220, 300, 1280, 770, 8, false);
    CHECK(p.flip_y && NEAR(p.r.y, 770 - 8 - 300));
}

void test_ov_place_around(void) {
    ov_rect a = { 100, 100, 200, 40 };
    ov_place p = ov_place_around(a, 220, 300, 1280, 770, 6, 8, false, OV_ALIGN_START);
    CHECK(!p.flip_y && NEAR(p.r.y, 146) && NEAR(p.r.x, 100));
    /* 下方放不下、上方放得下：翻到上方 */
    a.y = 600;
    p = ov_place_around(a, 220, 300, 1280, 770, 6, 8, false, OV_ALIGN_START);
    CHECK(p.flip_y && NEAR(p.r.y, 600 - 6 - 300));
    /* 优先上方但上方放不下：放下方 */
    a.y = 100;
    p = ov_place_around(a, 220, 300, 1280, 770, 6, 8, true, OV_ALIGN_START);
    CHECK(!p.flip_y && NEAR(p.r.y, 146));
    /* 优先上方且放得下 */
    a.y = 600;
    p = ov_place_around(a, 220, 300, 1280, 770, 6, 8, true, OV_ALIGN_START);
    CHECK(p.flip_y && NEAR(p.r.y, 294));
    /* 两边都放不下：取优先侧并夹回窗口 */
    a.y = 300;
    p = ov_place_around(a, 220, 500, 1280, 770, 6, 8, false, OV_ALIGN_START);
    CHECK(!p.flip_y && NEAR(p.r.y, 770 - 8 - 500));
    p = ov_place_around(a, 220, 500, 1280, 770, 6, 8, true, OV_ALIGN_START);
    CHECK(p.flip_y && NEAR(p.r.y, 8));
    /* 对齐：右缘、居中；靠窗口边夹回 */
    a = (ov_rect){ 1000, 100, 100, 40 };
    p = ov_place_around(a, 220, 100, 1280, 770, 6, 8, false, OV_ALIGN_END);
    CHECK(p.flip_x && NEAR(p.r.x, 880));
    p = ov_place_around(a, 220, 100, 1280, 770, 6, 8, false, OV_ALIGN_CENTER);
    CHECK(NEAR(p.r.x, 940));
    a.x = 1200;
    p = ov_place_around(a, 220, 100, 1280, 770, 6, 8, false, OV_ALIGN_START);
    CHECK(NEAR(p.r.x, 1280 - 8 - 220));
    a.x = 0;
    p = ov_place_around(a, 220, 100, 1280, 770, 6, 8, false, OV_ALIGN_END);
    CHECK(NEAR(p.r.x, 8));
    /* 正好放下的边界：below_y + h == vh - margin */
    a = (ov_rect){ 0, 400, 100, 50 };
    p = ov_place_around(a, 100, 306, 1280, 770, 6, 8, false, OV_ALIGN_START);
    CHECK(!p.flip_y && NEAR(p.r.y, 456));
    p = ov_place_around(a, 100, 307, 1280, 770, 6, 8, false, OV_ALIGN_START);
    CHECK(p.flip_y && NEAR(p.r.y, 400 - 6 - 307));
}

void test_ov_menu_nav(void) {
    /* 0 回复 1 分隔 2 禁用 3 标题 4 复制 5 删除 */
    unsigned f[6] = { 0, OV_ITEM_SEPARATOR, OV_ITEM_DISABLED, OV_ITEM_HEADER, 0, OV_ITEM_DANGER };
    CHECK(ov_menu_move(f, 6, -1, 1) == 0);
    CHECK(ov_menu_move(f, 6, -1, -1) == 5);
    CHECK(ov_menu_move(f, 6, 0, 1) == 4);    /* 跳过分隔、禁用、标题 */
    CHECK(ov_menu_move(f, 6, 4, 1) == 5);
    CHECK(ov_menu_move(f, 6, 5, 1) == 0);    /* 首尾循环 */
    CHECK(ov_menu_move(f, 6, 0, -1) == 5);
    CHECK(ov_menu_move(f, 6, 4, -1) == 0);
    CHECK(ov_menu_move(f, 6, 2, 1) == 0);    /* 当前在不可选项上：按无高亮处理 */
    CHECK(ov_menu_move(f, 6, 2, -1) == 5);
    CHECK(ov_menu_move(f, 6, 0, 2) == 5);
    CHECK(ov_menu_move(f, 6, 0, -5) == 4);   /* 多步取模 */
    CHECK(ov_menu_first(f, 6) == 0 && ov_menu_last(f, 6) == 5);
    unsigned none[2] = { OV_ITEM_SEPARATOR, OV_ITEM_DISABLED };
    CHECK(ov_menu_move(none, 2, -1, 1) == -1 && ov_menu_first(none, 2) == -1);
    CHECK(ov_menu_move(f, 0, -1, 1) == -1);
    unsigned one[1] = { 0 };
    CHECK(ov_menu_move(one, 1, 0, 1) == 0 && ov_menu_move(one, 1, 0, -1) == 0);
    CHECK(ov_item_selectable(OV_ITEM_DANGER | OV_ITEM_CHECKED | OV_ITEM_SUBMENU));
}

void test_ov_shortcut(void) {
    unsigned f[4] = { 0, OV_ITEM_DISABLED, 0, 0 };
    ov_shortcut sc[4] = { { 0, 0 }, { 30, 8 }, { 30, 8 }, { 31, 0 } };
    CHECK(ov_menu_shortcut_target(f, sc, 4, 30, 8) == 2);   /* 禁用项不匹配 */
    CHECK(ov_menu_shortcut_target(f, sc, 4, 30, 0) == -1);  /* 修饰键须一致 */
    CHECK(ov_menu_shortcut_target(f, sc, 4, 31, 0) == 3);
    CHECK(ov_menu_shortcut_target(f, sc, 4, 31, 1) == -1);
    CHECK(ov_menu_shortcut_target(f, sc, 4, 0, 0) == -1);   /* 无键的项不匹配 */
    CHECK(ov_menu_shortcut_target(f, sc, 4, 99, 0) == -1);
}

void test_ov_close(void) {
    ov_events none = { 0 };
    CHECK(!ov_should_close(OV_KIND_MENU, false, none));
    CHECK(!ov_should_close(OV_KIND_DIALOG, false, none));
    CHECK(!ov_should_close(OV_KIND_TOOLTIP, false, none));
    ov_events e;
    e = none; e.esc = true;
    CHECK(ov_should_close(OV_KIND_MENU, false, e) && ov_should_close(OV_KIND_DIALOG, false, e) && !ov_should_close(OV_KIND_DIALOG, true, e));
    e = none; e.press_outside = true;
    CHECK(ov_should_close(OV_KIND_MENU, false, e) && ov_should_close(OV_KIND_DIALOG, false, e) && !ov_should_close(OV_KIND_DIALOG, true, e));
    CHECK(ov_should_close(OV_KIND_TOOLTIP, false, e));
    e = none; e.focus_lost = true;
    CHECK(ov_should_close(OV_KIND_MENU, false, e) && !ov_should_close(OV_KIND_DIALOG, false, e) && ov_should_close(OV_KIND_TOOLTIP, false, e));
    e = none; e.scroll = true;
    CHECK(ov_should_close(OV_KIND_MENU, false, e) && !ov_should_close(OV_KIND_DIALOG, false, e) && ov_should_close(OV_KIND_TOOLTIP, false, e));
    e = none; e.resized = true;
    CHECK(ov_should_close(OV_KIND_MENU, false, e) && !ov_should_close(OV_KIND_DIALOG, false, e));
    e = none; e.key_other = true;
    CHECK(!ov_should_close(OV_KIND_MENU, false, e) && ov_should_close(OV_KIND_TOOLTIP, false, e));
    /* persistent 只影响弹窗 */
    e = none; e.esc = true;
    CHECK(ov_should_close(OV_KIND_MENU, true, e));
}

void test_ov_tip(void) {
    ov_tip_timer t = { 0 };
    CHECK(!ov_tip_update(&t, 7, 0.1));
    CHECK(!ov_tip_update(&t, 7, 0.55));
    CHECK(ov_tip_update(&t, 7, 0.65));       /* 停留 0.5 秒后显示 */
    CHECK(ov_tip_update(&t, 7, 0.7));
    CHECK(ov_tip_update(&t, 8, 0.75));      /* 刚有提示显示：换目标立即显示 */
    CHECK(!ov_tip_update(&t, 0, 0.8));      /* 离开 */
    CHECK(ov_tip_update(&t, 9, 1.3));       /* 0.5 秒内回来（warm 0.6）：立即显示 */
    CHECK(!ov_tip_update(&t, 0, 1.4));
    CHECK(!ov_tip_update(&t, 10, 2.1));     /* 超过 warm：重新计时 */
    CHECK(!ov_tip_update(&t, 10, 2.5));
    CHECK(ov_tip_update(&t, 10, 2.7));
    ov_tip_timer z = { 0 };
    CHECK(!ov_tip_update(&z, 3, 0.2));      /* 从未显示过：启动时刻 0 不算 warm */
}

void test_ov_redraw_gate(void) {
    /* 静止：不请求 */
    int settle = 0;
    CHECK(!ov_redraw_gate(false, false, &settle) && settle == 0);
    /* 状态变了：本帧要，之后再补 OV_SETTLE_FRAMES 帧，然后归零（帧率为 0） */
    CHECK(ov_redraw_gate(false, true, &settle) && settle == OV_SETTLE_FRAMES);
    int frames = 0;
    while (ov_redraw_gate(false, false, &settle)) frames++;
    CHECK(frames == OV_SETTLE_FRAMES && settle == 0);
    CHECK(!ov_redraw_gate(false, false, &settle));
    /* 刚打开（调用方置 OV_SETTLE_FRAMES + 1）：补满 3 帧 */
    settle = OV_SETTLE_FRAMES + 1;
    frames = 0;
    while (ov_redraw_gate(false, false, &settle)) frames++;
    CHECK(frames == OV_SETTLE_FRAMES + 1);
    /* 忙（转圈、视频、拖动）：逐帧，不影响计数；忙完静止下来 */
    for (int i = 0; i < 5; i++) CHECK(ov_redraw_gate(true, false, &settle));
    CHECK(!ov_redraw_gate(false, false, &settle));
    /* 补帧期间又变了：重新计数 */
    CHECK(ov_redraw_gate(false, true, &settle));
    CHECK(ov_redraw_gate(false, false, &settle));
    CHECK(ov_redraw_gate(false, true, &settle) && settle == OV_SETTLE_FRAMES);
    CHECK(ov_redraw_gate(false, false, NULL) == false && ov_redraw_gate(true, false, NULL));
    /* 签名比较：每个字段都参与 */
    ov_sig a = { .kind = 1, .a = 2, .b = 3, .c = 4, .x = 1, .y = 2, .z = 3, .u = 4, .v = 5, .flags = 6 }, b = a;
    CHECK(ov_sig_equal(&a, &b));
    b.kind = 2; CHECK(!ov_sig_equal(&a, &b)); b = a;
    b.a = 9; CHECK(!ov_sig_equal(&a, &b)); b = a;
    b.b = 9; CHECK(!ov_sig_equal(&a, &b)); b = a;
    b.c = 9; CHECK(!ov_sig_equal(&a, &b)); b = a;
    b.x = 9; CHECK(!ov_sig_equal(&a, &b)); b = a;
    b.y = 9; CHECK(!ov_sig_equal(&a, &b)); b = a;
    b.z = 9; CHECK(!ov_sig_equal(&a, &b)); b = a;
    b.u = 9; CHECK(!ov_sig_equal(&a, &b)); b = a;
    b.v = 9; CHECK(!ov_sig_equal(&a, &b)); b = a;
    b.flags = 9; CHECK(!ov_sig_equal(&a, &b));
}

void test_motion_logic(void) {
    /* GL：不设时原样；软件渲染：不设时缩短 */
    CHECK(motion_scale(NULL, false) == 1.0f && motion_scale("", false) == 1.0f);
    CHECK(motion_scale(NULL, true) == SW_MOTION_SCALE && motion_scale("", true) == SW_MOTION_SCALE);
    CHECK(SW_MOTION_SCALE > 0.0f && SW_MOTION_SCALE < 1.0f);   /* 缩短但不取消：滚动仍有过渡帧 */
    /* CHATLY_MOTION 覆盖软件默认 */
    CHECK(motion_scale("0", true) == 0.0f && motion_scale("off", true) == 0.0f && motion_scale("0", false) == 0.0f);
    CHECK(motion_scale("1", true) == 1.0f && motion_scale("1", false) == 1.0f);
    CHECK(NEAR(motion_scale("0.25", true), 0.25f) && NEAR(motion_scale("2", false), 2.0f));
    /* 看不懂 / 越界：按没设处理 */
    CHECK(motion_scale("abc", true) == SW_MOTION_SCALE && motion_scale("abc", false) == 1.0f);
    CHECK(motion_scale("-1", true) == SW_MOTION_SCALE && motion_scale("9", false) == 1.0f && motion_scale("1x", false) == 1.0f);
    /* 大表情帧率上限 */
    CHECK(emoji_fps_cap(NULL, false) == 0 && emoji_fps_cap(NULL, true) == SW_EMOJI_FPS_CAP);
    CHECK(emoji_fps_cap("0", true) == 0 && emoji_fps_cap("8", true) == 8 && emoji_fps_cap("8", false) == 8);
    CHECK(emoji_fps_cap("x", true) == SW_EMOJI_FPS_CAP && emoji_fps_cap("999", true) == SW_EMOJI_FPS_CAP);
}

void test_vlist_basic(void) {
    vlist v = { 0 };
    float h[5] = { 10, 20, 30, 40, 50 };
    v.gap = 2;
    v.pad_top = 5;
    v.pad_bottom = 7;
    CHECK(vlist_set_heights(&v, h, 5));
    /* off: 0 12 34 66 108，末行后不加间距 → 内容 158 */
    CHECK(NEAR(vlist_total(&v), 5 + 158 + 7));
    CHECK(NEAR(vlist_row_top(&v, 0), 5) && NEAR(vlist_row_top(&v, 3), 71) && NEAR(vlist_row_top(&v, 9), 113));
    CHECK(NEAR(vlist_row_height(&v, 0), 10) && NEAR(vlist_row_height(&v, 4), 50) && NEAR(vlist_row_height(&v, 5), 0));
    CHECK(vlist_index_at(&v, 0) == 0 && vlist_index_at(&v, 5) == 0 && vlist_index_at(&v, 14.9f) == 0);
    CHECK(vlist_index_at(&v, 15) == 1);     /* 落在第 0 行后的间距里：算下一行 */
    CHECK(vlist_index_at(&v, 17) == 1);
    CHECK(vlist_index_at(&v, 1000) == 4);
    CHECK(vlist_hit(&v, 14.9f) == 0 && vlist_hit(&v, 15) == -1 && vlist_hit(&v, 16.9f) == -1 && vlist_hit(&v, 17) == 1);
    CHECK(vlist_hit(&v, 4) == -1 && vlist_hit(&v, 5 + 158) == -1 && vlist_hit(&v, 5 + 157.9f) == 4);
    int a, b;
    vlist_visible(&v, 0, 20, 0, &a, &b);     /* [0,20)：第 0 行 5..15、第 1 行 17..37 */
    CHECK(a == 0 && b == 1);
    vlist_visible(&v, 0, 12, 0, &a, &b);     /* [0,12) 只到第 0 行 */
    CHECK(a == 0 && b == 0);
    vlist_visible(&v, 0, 17, 0, &a, &b);     /* 底边正好在第 1 行顶部：不含第 1 行 */
    CHECK(a == 0 && b == 0);
    vlist_visible(&v, 40, 30, 0, &a, &b);    /* [40,70)：第 1 行到 37，第 2 行 39..69，第 3 行 71 起 */
    CHECK(a == 2 && b == 2);
    vlist_visible(&v, 40, 30, 3, &a, &b);    /* overscan 3：[37,73) → 第 2..3 行（第 1 行底在 37，不含） */
    CHECK(a == 2 && b == 3);
    vlist_visible(&v, 1000, 30, 0, &a, &b);  /* 内容之后：空 */
    CHECK(a == 0 && b == -1);
    vlist_visible(&v, 0, 0, 0, &a, &b);
    CHECK(b == -1);
    vlist_visible(&v, -100, 50, 0, &a, &b);  /* [-100,-50) 在内容之前 */
    CHECK(b == -1);
    vlist_visible(&v, 54, 3, 0, &a, &b);     /* [54,57)：第 2 行内部 */
    CHECK(a == 2 && b == 2);
    vlist_visible(&v, 69.5f, 1, 0, &a, &b);  /* [69.5,70.5)：只在第 2、3 行之间的间距里 → 空 */
    CHECK(b == -1);
    vlist_visible(&v, -10, 30, 0, &a, &b);   /* [-10,20) */
    CHECK(a == 0 && b == 1);
    CHECK(NEAR(vlist_max_scroll(&v, 100), 170 - 100) && NEAR(vlist_max_scroll(&v, 500), 0));
    CHECK(NEAR(vlist_clamp_scroll(&v, -5, 100), 0) && NEAR(vlist_clamp_scroll(&v, 500, 100), 70));
    /* reveal：已可见不动；在下方贴底；在上方贴顶；比视口高贴顶 */
    CHECK(NEAR(vlist_reveal(&v, 1, 0, 100), 0));
    CHECK(NEAR(vlist_reveal(&v, 3, 0, 60), 71 + 40 - 60));
    CHECK(NEAR(vlist_reveal(&v, 0, 50, 60), 5));
    CHECK(NEAR(vlist_reveal(&v, 2, 0, 60), 39 + 30 - 60));   /* 只露出上半截：底边对齐视口底 */
    CHECK(NEAR(vlist_reveal(&v, 4, 0, 30), 113));      /* 比视口高：贴顶 */
    CHECK(NEAR(vlist_reveal(&v, 4, 0, 100), 63));      /* 在下方：底边对齐视口底 */
    CHECK(NEAR(vlist_reveal(&v, 99, 500, 100), 70));
    vlist_free(&v);
    CHECK(v.off == NULL && v.count == 0);
    /* 空列表 */
    vlist e = { 0 };
    CHECK(vlist_set_heights(&e, NULL, 0));
    CHECK(vlist_index_at(&e, 10) == -1 && vlist_hit(&e, 0) == -1);
    vlist_visible(&e, 0, 100, 10, &a, &b);
    CHECK(a == 0 && b == -1);
    CHECK(NEAR(vlist_total(&e), 0));
    vlist_free(&e);
    /* 负高度按 0 */
    vlist z = { 0 };
    float zh[3] = { -5, 10, 0 };
    CHECK(vlist_set_heights(&z, zh, 3));
    CHECK(NEAR(vlist_total(&z), 10) && NEAR(vlist_row_height(&z, 0), 0));
    vlist_free(&z);
}

/* 1 万行可变高度：可见区与暴力扫描一致 */
void test_vlist_large(void) {
    enum { N = 10000 };
    float *h = malloc(sizeof(float) * N);
    for (int i = 0; i < N; i++) h[i] = 20.0f + (float)((i * 7919) % 97);
    vlist v = { 0 };
    v.gap = 2;
    v.pad_top = 12;
    v.pad_bottom = 8;
    CHECK(vlist_set_heights(&v, h, N));
    int mism = 0;
    for (int k = 0; k < 400; k++) {
        float scroll = (float)((k * 104729) % (int)vlist_total(&v)) - 50;
        float view = 300 + (float)(k % 5) * 100;
        float over = (float)(k % 3) * 40;
        int a, b;
        vlist_visible(&v, scroll, view, over, &a, &b);
        int ea = -1, eb = -1;
        for (int i = 0; i < N; i++) {
            float top = vlist_row_top(&v, i), bot = top + vlist_row_height(&v, i);
            if (bot > scroll - over && top < scroll + view + over) {
                if (ea < 0) ea = i;
                eb = i;
            }
        }
        if (ea < 0) { if (b != -1) mism++; }
        else if (a != ea || b != eb) mism++;
    }
    CHECK(mism == 0);
    /* 锚点：顶部插入 50 行后视口顶部内容不跳 */
    float scroll = vlist_row_top(&v, 5000) + 13;
    vlist_anchor an = vlist_anchor_capture(&v, scroll);
    CHECK(an.index == 5000 && NEAR(an.delta, 13));
    float *h2 = malloc(sizeof(float) * (N + 50));
    for (int i = 0; i < 50; i++) h2[i] = 33;
    for (int i = 0; i < N; i++) h2[50 + i] = h[i];
    CHECK(vlist_set_heights(&v, h2, N + 50));
    float s2 = vlist_anchor_restore(&v, an, 50, 600);
    CHECK(NEAR(s2, vlist_row_top(&v, 5050) + 13));
    CHECK(NEAR(s2 - scroll, 50 * 35));
    /* 行高变化（无插入）：锚点行顶部 + 原偏移 */
    for (int i = 0; i < N + 50; i++) h2[i] += 1;
    CHECK(vlist_set_heights(&v, h2, N + 50));
    CHECK(NEAR(vlist_anchor_restore(&v, an, 0, 600), vlist_row_top(&v, 5000) + 13));
    /* 越界锚点夹到最后一行；空锚点 */
    vlist_anchor far = { N + 999, 0 };
    CHECK(NEAR(vlist_anchor_restore(&v, far, 0, 600), vlist_clamp_scroll(&v, vlist_row_top(&v, N + 49), 600)));
    vlist_anchor none = { -1, 0 };
    CHECK(NEAR(vlist_anchor_restore(&v, none, 0, 600), 0));
    free(h);
    free(h2);
    vlist_free(&v);
}

void test_vscrollbar(void) {
    vscrollbar s = vscrollbar_metrics(400, 400, 0, 2, 24);
    CHECK(!s.visible);                       /* 不超出：不显示 */
    s = vscrollbar_metrics(400, 800, 0, 2, 24);
    CHECK(s.visible && NEAR(s.h, 396 * 0.5f) && NEAR(s.y, 2));
    s = vscrollbar_metrics(400, 800, 400, 2, 24);
    CHECK(NEAR(s.y, 2 + 396 - 198));         /* 到底：滑块贴底 */
    s = vscrollbar_metrics(400, 800, 9999, 2, 24);
    CHECK(NEAR(s.y, 200));                   /* 滚动越界被夹住 */
    s = vscrollbar_metrics(400, 1e6f, 0, 2, 24);
    CHECK(NEAR(s.h, 24));                    /* 最小滑块 */
    s = vscrollbar_metrics(0, 800, 0, 2, 24);
    CHECK(!s.visible);
    /* 拖动：滑块移动 room 像素 = 滚到底 */
    float room = 396 - 198;
    CHECK(NEAR(vscrollbar_drag(400, 800, 0, room, 2, 24), 400));
    CHECK(NEAR(vscrollbar_drag(400, 800, 0, room / 2, 2, 24), 200));
    CHECK(NEAR(vscrollbar_drag(400, 800, 100, -500, 2, 24), 0));
    CHECK(NEAR(vscrollbar_drag(400, 400, 100, 50, 2, 24), 0));
    /* 最小滑块时：room = 396 - 24 */
    CHECK(NEAR(vscrollbar_drag(400, 100400, 0, 372, 2, 24), 100000));
}

void test_comp_logic(void) {
    CHECK(comp_avatar_color(NULL) == 1 && comp_avatar_color("") == 1);
    CHECK(comp_avatar_color("a") == 97 % 7 + 1);
    CHECK(comp_avatar_color("ab") == (97 + 98) % 7 + 1);
    CHECK(comp_avatar_color("李") == 0x674E % 7 + 1);        /* 按码点而非字节 */
    CHECK(comp_avatar_color("😀") == 0x1F600 % 7 + 1);
    for (int i = 0; i < 50; i++) {
        char k[16];
        snprintf(k, sizeof k, "user-%d", i * 31);
        int c = comp_avatar_color(k);
        CHECK(c >= 1 && c <= 7);
    }
    char o[16];
    comp_initials("Ana Martínez", o, sizeof o);
    CHECK_STR(o, "AM");
    comp_initials("  jorge  ", o, sizeof o);
    CHECK_STR(o, "J");
    comp_initials("李雷", o, sizeof o);
    CHECK_STR(o, "李");
    comp_initials("王 小明", o, sizeof o);
    CHECK_STR(o, "王小");
    comp_initials("(Équipe) paris", o, sizeof o);           /* 去掉开头标点 */
    CHECK_STR(o, "ÉP");
    comp_initials("... !!", o, sizeof o);                   /* 全是标点：用原词首字 */
    CHECK_STR(o, ".!");
    comp_initials("", o, sizeof o);
    CHECK_STR(o, "");
    comp_initials(NULL, o, sizeof o);
    CHECK_STR(o, "");
    comp_initials("😀 Fiesta", o, sizeof o);                 /* emoji 不是字母：整词跳过 */
    CHECK_STR(o, "F");
    comp_initials("「李雷」 ⭐️Ana", o, sizeof o);             /* 中日韩标点、符号与变体选择符 */
    CHECK_STR(o, "李A");
    comp_initials("@soporte técnico", o, sizeof o);
    CHECK_STR(o, "ST");
    /* 复核补测：西语开头标点、非 ASCII 小写转大写、Unicode 空白分词、整字素（组合符号、国旗、ZWJ） */
    comp_initials("¿Quién sabe?", o, sizeof o);
    CHECK_STR(o, "QS");
    comp_initials("¡hola! «amigo»", o, sizeof o);
    CHECK_STR(o, "HA");
    comp_initials("élodie ñoño", o, sizeof o);
    CHECK_STR(o, "ÉÑ");
    comp_initials("łukasz", o, sizeof o);
    CHECK_STR(o, "Ł");
    comp_initials("иван петров", o, sizeof o);
    CHECK_STR(o, "ИП");
    comp_initials("ana\xc2\xa0lópez", o, sizeof o);           /* NBSP 分词 */
    CHECK_STR(o, "AL");
    comp_initials("李\xe3\x80\x80雷", o, sizeof o);           /* 全角空格分词 */
    CHECK_STR(o, "李雷");
    comp_initials("e\xcc\x81mile", o, sizeof o);              /* NFD：e + 组合尖音符整体取 */
    CHECK_STR(o, "E\xcc\x81");
    char big[32];
    comp_initials("\xf0\x9f\x87\xaa\xf0\x9f\x87\xb8", big, sizeof big);   /* 国旗 🇪🇸（全是非字母：回落原词） */
    CHECK_STR(big, "\xf0\x9f\x87\xaa\xf0\x9f\x87\xb8");
    comp_initials("\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9 x", big, sizeof big);   /* 👨‍👩 后有字母词：取字母词 */
    CHECK_STR(big, "X");
    comp_initials("\xf0\x9f\x91\x8d\xf0\x9f\x8f\xbd", big, sizeof big);   /* 👍🏽 肤色整体取 */
    CHECK_STR(big, "\xf0\x9f\x91\x8d\xf0\x9f\x8f\xbd");
    comp_initials("ana", o, 2);                              /* 容量不够时截断在字符边界 */
    CHECK_STR(o, "A");
    comp_initials("李雷", o, 3);
    CHECK_STR(o, "");
    bool dis[5] = { false, true, false, false, true };
    CHECK(comp_index_step(dis, 5, 0, 1, false) == 2);       /* 跳过禁用 */
    CHECK(comp_index_step(dis, 5, 3, 1, false) == 3);       /* 末尾只剩禁用：不循环则不动 */
    CHECK(comp_index_step(dis, 5, 3, 1, true) == 0);
    CHECK(comp_index_step(dis, 5, 0, -1, false) == 0);
    CHECK(comp_index_step(dis, 5, 0, -1, true) == 3);
    CHECK(comp_index_step(dis, 5, 2, -1, false) == 0);
    CHECK(comp_index_step(NULL, 3, 2, 1, true) == 0);
    CHECK(comp_index_step(NULL, 3, -1, 1, false) == 0);
    CHECK(comp_index_step(NULL, 3, 3, -1, false) == 2);
    bool all[2] = { true, true };
    CHECK(comp_index_step(all, 2, 0, 1, true) == 0);
    CHECK(comp_index_step(NULL, 0, 0, 1, true) == 0);
}
