/* 基础组件（022 T090）的无头截图场景：控件陈列、头像与空态 / 加载态、可变行高虚拟列表、菜单 / 右键菜单 / 下拉、
 * 确认框、自定义弹窗、提示条与悬浮提示。场景里同时断言交互结果（键盘导航、翻转、关闭条件、虚拟列表可见区），
 * 断言失败时 cui_shot 以非 0 退出（make desktop.test 会失败）。陈列页的文案全部走多语言键。 */
#include <cui/cui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "fake/fake_images.h"
#include "i18n/i18n.h"
#include "paths.h"
#include "pages/pages.h"
#include "shot_host.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/assets.h"
#include "ui/avatar.h"
#include "ui/controls.h"
#include "ui/geom.h"
#include "ui/imgcache.h"
#include "ui/overlay.h"
#include "ui/text.h"
#include "ui/vlist.h"

static const shot_host *S;
static const char *scene_name;

#define EXPECT(cond)                                  \
    do {                                              \
        if (!(cond)) S->fail(scene_name, #cond);      \
    } while (0)

/* ---------------- 输入 ---------------- */

static void move(float x, float y) { cui_input_mouse_move(S->ui, x, y); S->frames(2); }
static void click_btn(float x, float y, cui_mouse_button b) {
    cui_input_mouse_move(S->ui, x, y);
    S->frames(2);
    cui_input_mouse_button(S->ui, b, true);
    S->frames(1);
    cui_input_mouse_button(S->ui, b, false);
    S->frames(3);
}
static void click(float x, float y) { click_btn(x, y, CUI_MOUSE_LEFT); }
static void key_mod(cui_key k, int mods) {
    cui_input_key(S->ui, k, true, mods);
    S->frames(1);
    cui_input_key(S->ui, k, false, mods);
    S->frames(2);
}
static void key(cui_key k) { key_mod(k, 0); }
static void type(const char *t) { cui_input_text(S->ui, t); S->frames(2); }

/* 控件矩形（上一帧布局）；scope 非空时在 cui_push_id(scope) 之下取 id */
static cui_rect rect_of(const char *scope, const char *id) {
    if (scope) cui_push_id(S->ui, scope);
    cui_rect r = cui_get_rect(S->ui, cui_make_id(S->ui, id));
    if (scope) cui_pop_id(S->ui);
    return r;
}
static void click_rect(cui_rect r) { click(r.x + r.w / 2, r.y + r.h / 2); }

static int take_all(ov_result *last) {
    int n = 0;
    ov_result r;
    while (overlay_take(&r)) { *last = r; n++; }
    return n;
}

/* ---------------- 陈列页 ---------------- */

enum { PG_CONTROLS, PG_AVATARS, PG_VLIST, PG_MODAL };
static struct {
    int page;
    bool sw[3], sr[3], ck[3];
    int seg, seg2, radio, select;
    char nick[64], acct[64], pwd[64], err[64], dis[64];
    vlist v;
    ui_vlist_state vs;
    int vlist_clicked;
    bool modal_open;
    char modal_name[64];
    bool modal_sw;
    int dropdown_tag_results;
    /* 复核补测（打开当帧的输入）：页面在本帧的回车 / 点击里打开浮层 */
    const ov_dialog *dialog_on_enter;
    const ov_item *menu_on_click;
    int menu_on_click_n;
    bool bg_field;   /* 弹窗页：下层放一个输入框 */
    int nres;        /* 非下拉（tag ≠ 7）结果计数与最后一个 */
    ov_result last;
} G;

static const char *seg_items[3];
static const char *radio_items[4];

static void section_gap(cui_ctx *ui) { cui_gap(ui, 18); }

static void controls_col_a(cui_ctx *ui) {
    cui_column(ui, .width = CUI_PX(380), .gap = 10) {
        cui_row(ui, .gap = 10) {
            ui_button(ui, "b.primary", TR(msgactForwardConfirm), "forward", UI_BTN_PRIMARY, CUI_FIT, false);
            ui_button(ui, "b.soft", TR(msgactEditSave), NULL, UI_BTN_SOFT, CUI_FIT, false);
            ui_button(ui, "b.dis", TR(authLoginAction), NULL, UI_BTN_PRIMARY, CUI_FIT, true);
        }
        cui_row(ui, .gap = 6) {
            ui_button(ui, "b.text", TR(meCancel), NULL, UI_BTN_TEXT, CUI_FIT, false);
            ui_button(ui, "b.accent", TR(groupConfirm), NULL, UI_BTN_ACCENT, CUI_FIT, false);
            ui_button(ui, "b.danger", TR(convClearHistoryConfirm), "trash", UI_BTN_DANGER, CUI_FIT, false);
        }
        cui_row(ui, .gap = 4) {
            ui_icon_button(ui, "i.search", "search", TR(chatListSearchHint), false);
            ui_icon_button(ui, "i.more", "more", TR(msgactMenuTooltip), false);
            ui_icon_button(ui, "i.set", "settings", NULL, false);
            ui_icon_button(ui, "i.dis", "phone", NULL, true);
        }
        section_gap(ui);
        cui_row(ui, .gap = 16, .align = CUI_ALIGN_CENTER) {
            ui_switch(ui, "s0", &G.sw[0], false);
            ui_switch(ui, "s1", &G.sw[1], false);
            ui_switch(ui, "s2", &G.sw[2], true);
        }
        section_gap(ui);
        ui_segmented(ui, "seg", seg_items, 3, &G.seg, NULL, CUI_FILL);
        static const bool seg_dis[3] = { false, false, true };
        ui_segmented(ui, "seg2", seg_items, 3, &G.seg2, seg_dis, CUI_FILL);
        section_gap(ui);
        /* 下拉：按钮显示当前项，点开在下方（放不下翻到上方）弹出，当前项打勾 */
        const char *sel = ui_lang_native_name((ui_lang)G.select);
        if (ui_button(ui, "dd", sel, "down", UI_BTN_SOFT, CUI_FILL, false)) {
            ov_item items[UI_LANG_COUNT];
            for (int i = 0; i < UI_LANG_COUNT; i++)
                items[i] = (ov_item){ .label = ui_lang_native_name((ui_lang)i), .flags = i == G.select ? OV_ITEM_CHECKED : 0, .id = i };
            overlay_menu_around(7, items, UI_LANG_COUNT, cui_get_rect(ui, cui_make_id(ui, "dd")), false, OV_ALIGN_START,
                                cui_get_rect(ui, cui_make_id(ui, "dd")).w);
        }
    }
}

static void controls_col_b(cui_ctx *ui) {
    cui_column(ui, .width = CUI_PX(360), .gap = 2) {
        ui_checkbox(ui, "c0", TR(v4SetShortcuts), &G.ck[0], false);
        ui_checkbox(ui, "c1", TR(v4SetDownloads), &G.ck[1], false);
        ui_checkbox(ui, "c2", TR(v4SetStorage), &G.ck[2], true);
        section_gap(ui);
        static const bool rdis[4] = { false, false, false, true };
        ui_radio_group(ui, "radio", radio_items, 4, &G.radio, rdis);
        section_gap(ui);
        ui_switch_row(ui, "sr0", TR(v4SetNotifications), &G.sr[0], false);
        ui_switch_row(ui, "sr1", TR(v4SetPrivacy), &G.sr[1], false);
        ui_switch_row(ui, "sr2", TR(v4SetData), &G.sr[2], true);
    }
}

static void controls_col_c(cui_ctx *ui) {
    cui_column(ui, .width = CUI_PX(380), .gap = 12) {
        ui_input(ui, "in.nick", G.nick, sizeof G.nick, &(ui_input_opts){ .label = TR(meProfileNickname), .placeholder = TR(chatListSearchHint) });
        ui_input(ui, "in.acct", G.acct, sizeof G.acct, &(ui_input_opts){ .label = TR(authAccountLabel), .placeholder = TR(authAccountHint) });
        ui_input(ui, "in.pwd", G.pwd, sizeof G.pwd, &(ui_input_opts){ .label = TR(authPasswordLabel), .placeholder = TR(authPasswordHint), .password = true });
        ui_input(ui, "in.err", G.err, sizeof G.err,
                 &(ui_input_opts){ .label = TR(authConfirmPasswordLabel), .placeholder = TR(authConfirmPasswordHint), .password = true,
                                   .error = TR(authPasswordMismatch) });
        ui_input(ui, "in.dis", G.dis, sizeof G.dis, &(ui_input_opts){ .label = TR(authPhoneLabel), .placeholder = TR(v4SetPhoneHint), .disabled = true });
    }
}

typedef struct { int i; } vrow;
static const char *const VNAMES[8] = { "Ana Martínez", "Jorge Ruiz", "李雷", "Équipe Paris", "@soporte", "Miguel Á.", "😀 Fiesta", "Grupo 67" };
static float vheight(int i) { return 52.0f + (float)((i * 37) % 5) * 14.0f; }
static void paint_vrow(cui_ctx *ui, int i, cui_rect r, bool hovered, void *user) {
    (void)user;
    if (i == G.vlist_clicked) cui_draw_rect(ui, r, CUI_CORNERS(0), P.accent_soft);
    else if (hovered) cui_draw_rect(ui, r, CUI_CORNERS(0), P.bg_hover);
    const char *name = VNAMES[i % 8];
    char key[16];
    snprintf(key, sizeof key, "u%d", i);
    ui_avatar_spec a = { .name = name, .key = key, .online = i % 3 == 0, .ring = P.bg };
    ui_avatar_paint(ui, RECT(r.x + 12, r.y + 6, 40, 40), &a);
    char line[64];
    snprintf(line, sizeof line, "#%d · %.0f px", i, r.h);
    draw_line_ell(ui, F_SEMI, 15, r.x + 64, r.y + 6, 20, P.text, name, r.w - 80);
    draw_line_ell(ui, F_REG, 13, r.x + 64, r.y + 28, 18, P.text2, line, r.w - 80);
    cui_draw_rect(ui, RECT(r.x + 64, r.y + r.h - 1, r.w - 64, 1), CUI_CORNERS(0), P.sep);
}

static void page_controls(cui_ctx *ui) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 32, .gap = 40, .bg = P.bg, .align = CUI_ALIGN_START) {
        controls_col_a(ui);
        controls_col_b(ui);
        controls_col_c(ui);
    }
}

static void page_avatars(cui_ctx *ui) {
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 32, .gap = 18, .bg = P.bg) {
        cui_row(ui, .gap = 14, .align = CUI_ALIGN_CENTER) {
            static const char *const names[] = { "Ana Martínez", "jorge", "李雷", "王 小明", "(Équipe) Paris", "😀 Fiesta", "...", "" };
            for (int i = 0; i < 8; i++) {
                char id[8];
                snprintf(id, sizeof id, "a%d", i);
                ui_avatar(ui, id, 54, &(ui_avatar_spec){ .name = names[i], .online = i == 1, .ring = P.bg });
            }
            ui_avatar(ui, "img", 54, &(ui_avatar_spec){ .name = "Ana", .image = assets_photo("receipt"), .online = true, .ring = P.bg });
            ui_avatar(ui, "saved", 54, &(ui_avatar_spec){ .name = "", .saved = true });
        }
        cui_row(ui, .gap = 10, .align = CUI_ALIGN_CENTER) {
            for (int k = 1; k <= 7; k++) {
                char id[8];
                snprintf(id, sizeof id, "k%d", k);
                ui_avatar(ui, id, 34, &(ui_avatar_spec){ .name = VNAMES[k], .color = k });
            }
            ui_avatar(ui, "s22", 22, &(ui_avatar_spec){ .name = "Ana Martínez" });
            ui_avatar(ui, "s80", 80, &(ui_avatar_spec){ .name = "Grupo 67", .online = true, .ring = P.bg });
        }
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(250), .gap = 24) {
            cui_column(ui, .width = CUI_GROW(1), .height = CUI_FILL, .bg = P.bg2, .radius = 12, .justify = CUI_JUSTIFY_CENTER) {
                ui_empty(ui, "e1", "chats", TR(chatListEmptyTitle), TR(chatListEmptyDescription));
            }
            cui_column(ui, .width = CUI_GROW(1), .height = CUI_FILL, .bg = P.bg2, .radius = 12, .justify = CUI_JUSTIFY_CENTER) {
                ui_empty(ui, "e2", "archive", TR(v4ArchiveEmptyTitle), NULL);
            }
            cui_column(ui, .width = CUI_GROW(1), .height = CUI_FILL, .bg = P.bg2, .radius = 12, .justify = CUI_JUSTIFY_CENTER) {
                ui_loading(ui, "l1", TR(chatListLoading), 32);
                ui_loading(ui, "l2", NULL, 20);
            }
        }
    }
}

static void page_vlist(cui_ctx *ui) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 24, .gap = 24, .bg = P.bg2) {
        cui_column(ui, .width = CUI_PX(420), .height = CUI_FILL, .bg = P.bg, .radius = 12, .clip = true) {
            int c = ui_vlist(ui, "vl", &G.v, &G.vs, CUI_FILL, CUI_FILL, paint_vrow, NULL, 120);
            if (c >= 0) G.vlist_clicked = c;
        }
    }
}

static void page_modal(cui_ctx *ui) {
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = P.bg2, .pad = 40) {
        if (G.bg_field) ui_input(ui, "bg.field", G.nick, sizeof G.nick, &(ui_input_opts){ .placeholder = "" });
    }
    if (overlay_modal_begin(ui, "m.edit", TR(meProfileNickname), 420, &G.modal_open, false)) {
        cui_column(ui, .width = CUI_FILL, .pad_x = 20, .pad_bottom = 8, .gap = 6) {
            ui_input(ui, "m.name", G.modal_name, sizeof G.modal_name, &(ui_input_opts){ .label = TR(meProfileNickname), .placeholder = TR(chatListSearchHint) });
        }
        cui_column(ui, .width = CUI_FILL, .pad_x = 8) {
            ui_switch_row(ui, "m.sw", TR(v4SetNotifications), &G.modal_sw, false);
        }
        cui_row(ui, .width = CUI_FILL, .pad_x = 14, .pad_top = 10, .pad_bottom = 14, .gap = 6, .justify = CUI_JUSTIFY_END) {
            if (ui_button(ui, "m.cancel", TR(meCancel), NULL, UI_BTN_TEXT, CUI_FIT, false)) G.modal_open = false;
            if (ui_button(ui, "m.ok", TR(msgactEditSave), NULL, UI_BTN_ACCENT, CUI_FIT, false)) G.modal_open = false;
        }
        overlay_modal_end(ui);
    }
}

static void gallery_frame(cui_ctx *ui) {
    g_ui.now = cui_time(ui);
    ov_result r;
    while (overlay_take(&r)) {
        if (r.tag == 7 && r.id >= 0) G.select = r.id;
        if (r.tag == 7) G.dropdown_tag_results++;
        else { G.last = r; G.nres++; }
    }
    switch (G.page) {
    case PG_CONTROLS: page_controls(ui); break;
    case PG_AVATARS: page_avatars(ui); break;
    case PG_VLIST: page_vlist(ui); break;
    case PG_MODAL: page_modal(ui); break;
    }
    if (G.dialog_on_enter && cui_key_pressed(ui, CUI_KEY_ENTER)) {
        overlay_dialog(9, G.dialog_on_enter);
        G.dialog_on_enter = NULL;
    }
    if (G.menu_on_click && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) {
        overlay_menu_at(10, G.menu_on_click, G.menu_on_click_n, 900, 300, false);   /* 离点击处很远：点击在菜单外 */
        G.menu_on_click = NULL;
    }
    overlay_frame(ui);
}

static void gallery(int page) {
    vlist_free(&G.v);
    memset(&G, 0, sizeof G);
    G.page = page;
    G.vlist_clicked = -1;
    G.sw[1] = true;
    G.sr[0] = true;
    G.ck[0] = true;
    G.seg = 1;
    G.select = UI_LANG_ES;
    seg_items[0] = TR(chatFilterAll);
    seg_items[1] = TR(v4FolderPrivate);
    seg_items[2] = TR(v4FolderGroups);
    for (int i = 0; i < 4; i++) radio_items[i] = ui_lang_native_name((ui_lang)i);
    snprintf(G.acct, sizeof G.acct, "ana.martinez");
    snprintf(G.pwd, sizeof G.pwd, "secret-123");
    snprintf(G.err, sizeof G.err, "secret-12");
    S->set_frame(gallery_frame);
    S->frames(6);
}

/* ---------------- 场景 ---------------- */

static void sc_controls(const shot_host *h) {
    S = h;
    scene_name = "ui_controls";
    gallery(PG_CONTROLS);
    click_rect(rect_of(NULL, "c1"));                     /* 勾选第二项 */
    EXPECT(G.ck[1]);
    click_rect(rect_of(NULL, "c2"));                     /* 禁用项不响应 */
    EXPECT(!G.ck[2]);
    click_rect(rect_of(NULL, "s0"));                     /* 开关 */
    EXPECT(G.sw[0]);
    click_rect(rect_of(NULL, "s2"));
    EXPECT(!G.sw[2]);
    cui_rect seg = rect_of(NULL, "seg");
    click(seg.x + seg.w * 5 / 6, seg.y + seg.h / 2);     /* 分段第 3 项 */
    EXPECT(G.seg == 2);
    cui_rect seg2 = rect_of(NULL, "seg2");
    click(seg2.x + seg2.w * 5 / 6, seg2.y + seg2.h / 2); /* 禁用的分段项不响应 */
    EXPECT(G.seg2 == 0);
    click_rect(rect_of("radio", "r2"));
    EXPECT(G.radio == 2);
    click_rect(rect_of("radio", "r3"));                  /* 禁用 */
    EXPECT(G.radio == 2);
    click_rect(rect_of("in.nick", "field"));
    type("Ana Martínez");
    EXPECT(strcmp(G.nick, "Ana Martínez") == 0);
    cui_rect b = rect_of(NULL, "b.primary");
    move(b.x + 10, b.y + 10);                            /* 悬停主按钮 */
    S->shot("ui_controls");
    app_set_dark(S->ui, true);
    S->frames(2);
    S->shot("ui_controls_dark");
}

/* 键盘：分段 ←→、单选 ↑↓（跳过禁用、不循环）、Tab 焦点环 */
static void sc_keyboard(const shot_host *h) {
    S = h;
    scene_name = "ui_keyboard";
    gallery(PG_CONTROLS);
    cui_rect seg = rect_of(NULL, "seg");
    click(seg.x + seg.w / 6, seg.y + seg.h / 2);         /* 点第 1 项并获得焦点 */
    EXPECT(G.seg == 0);
    key(CUI_KEY_RIGHT);
    EXPECT(G.seg == 1);
    key(CUI_KEY_END);
    EXPECT(G.seg == 2);
    key(CUI_KEY_RIGHT);                                  /* 不循环 */
    EXPECT(G.seg == 2);
    cui_rect seg2 = rect_of(NULL, "seg2");
    click(seg2.x + seg2.w / 2, seg2.y + seg2.h / 2);     /* 第二个分段：第 3 项禁用 */
    EXPECT(G.seg2 == 1);
    key(CUI_KEY_RIGHT);
    EXPECT(G.seg2 == 1);
    click_rect(rect_of("radio", "r0"));
    EXPECT(G.radio == 0);
    key(CUI_KEY_DOWN);
    key(CUI_KEY_DOWN);
    EXPECT(G.radio == 2);
    key(CUI_KEY_DOWN);                                   /* r3 禁用：停在 2 */
    EXPECT(G.radio == 2);
    key(CUI_KEY_UP);
    EXPECT(G.radio == 1);
    move(1200, 740);
    key(CUI_KEY_TAB);                                    /* 键盘移焦：焦点环可见 */
    S->shot("ui_keyboard");
}

static void sc_avatars(const shot_host *h) {
    S = h;
    scene_name = "ui_avatar_states";
    gallery(PG_AVATARS);
    S->frames(10);
    S->shot("ui_avatar_states");
}

static void sc_vlist(const shot_host *h) {
    S = h;
    scene_name = "ui_vlist";
    gallery(PG_VLIST);
    enum { N = 10000 };
    static float hs[N];
    for (int i = 0; i < N; i++) hs[i] = vheight(i);
    G.v.gap = 0;
    EXPECT(vlist_set_heights(&G.v, hs, N));
    S->frames(3);
    cui_rect r = rect_of(NULL, "vl");
    EXPECT(r.h > 600);
    EXPECT(G.vs.first == 0 && G.vs.last >= 8 && G.vs.last <= 20);
    /* 滚轮 3 格 = 120 px */
    cui_input_mouse_move(S->ui, r.x + 100, r.y + 100);
    S->frames(2);
    cui_input_scroll(S->ui, 0, -3);
    S->frames(3);
    EXPECT(G.vs.scroll == 120);
    /* 跳到第 5000 行 */
    ui_vlist_reveal(S->ui, "vl", &G.v, &G.vs, 5000);
    S->frames(2);
    EXPECT(G.vs.first <= 5000 && G.vs.last >= 5000);
    EXPECT(G.vs.last - G.vs.first < 30);   /* 1 万行只画可见区（含上下 120 px 预留） */
    float top5000 = vlist_row_top(&G.v, 5000);
    float y = r.y + top5000 - G.vs.scroll + 10;
    click(r.x + 200, y);
    EXPECT(G.vlist_clicked == 5000);
    move(r.x + 200, y + vlist_row_height(&G.v, 5000) + 10);   /* 悬停下一行，滚动条可见 */
    S->shot("ui_vlist");
    /* 拖动滑块：向下 100 px */
    float s0 = G.vs.scroll;
    vscrollbar sb = vscrollbar_metrics(r.h, vlist_total(&G.v), s0, 2, 24);
    float tx = r.x + r.w - 5, ty = r.y + sb.y + sb.h / 2;
    cui_input_mouse_move(S->ui, tx, ty);
    S->frames(2);
    cui_input_mouse_button(S->ui, CUI_MOUSE_LEFT, true);
    S->frames(2);
    cui_input_mouse_move(S->ui, tx, ty + 100);
    S->frames(2);
    float expect_s = vscrollbar_drag(r.h, vlist_total(&G.v), s0, 100, 2, 24);
    EXPECT(G.vs.dragging);
    EXPECT(G.vs.scroll > s0 + 1000 && (G.vs.scroll - expect_s) < 0.5f && (expect_s - G.vs.scroll) < 0.5f);
    S->shot("ui_vlist_drag");
    cui_input_mouse_button(S->ui, CUI_MOUSE_LEFT, false);
    S->frames(2);
    EXPECT(!G.vs.dragging);
    EXPECT(G.vlist_clicked == 5000);   /* 拖滑块不算点行 */
    vlist_free(&G.v);
}

enum { A_REPLY = 1, A_COPY, A_FORWARD, A_PIN, A_TRANSLATE, A_SELECT, A_RECALL, A_DELETE, A_LANG0 = 100 };

static int message_menu(ov_item *items, ov_item *sub) {
    for (int i = 0; i < 4; i++)
        sub[i] = (ov_item){ .label = ui_lang_native_name((ui_lang)i), .flags = i == 1 ? OV_ITEM_CHECKED : 0, .id = A_LANG0 + i };
    int n = 0;
    items[n++] = (ov_item){ .label = TR(msgactReply), .icon = "reply", .id = A_REPLY };
    items[n++] = (ov_item){ .label = TR(msgactCopy), .icon = "copy", .kbd = "⌘C", .key = CUI_KEY_C, .mods = CUI_MOD_SUPER, .id = A_COPY };
    items[n++] = (ov_item){ .label = TR(msgactForward), .icon = "forward", .id = A_FORWARD };
    items[n++] = (ov_item){ .label = TR(msgpinAdd), .icon = "pin", .id = A_PIN };
    items[n++] = (ov_item){ .label = TR(msgactTranslate), .icon = "translate", .flags = OV_ITEM_SUBMENU, .sub = sub, .sub_n = 4, .id = A_TRANSLATE };
    items[n++] = (ov_item){ .label = TR(msgactSelect), .icon = "select", .id = A_SELECT };
    items[n++] = (ov_item){ .flags = OV_ITEM_SEPARATOR };
    items[n++] = (ov_item){ .label = TR(msgactRecall), .icon = "recall", .flags = OV_ITEM_DISABLED, .id = A_RECALL };
    items[n++] = (ov_item){ .label = TR(contactsDeleteConfirm), .icon = "trash", .kbd = "⌫", .key = CUI_KEY_BACKSPACE, .flags = OV_ITEM_DANGER, .id = A_DELETE };
    return n;
}

/* 主界面上的右键菜单：翻转、键盘导航、子菜单、关闭条件、快捷键、点击执行、拦截下层点击 */
static void sc_menu(const shot_host *h) {
    S = h;
    scene_name = "ui_menu";
    S->frames(10);
    ov_item items[12], sub[4];
    int n = message_menu(items, sub);
    ov_result r;
    /* 1. 窗口右下角：向左、向上翻转 */
    move(1200, 700);
    overlay_menu_at(1, items, n, 1200, 700, false);
    S->frames(3);
    ov_place pl = overlay_debug_menu_place();
    EXPECT(pl.flip_x && pl.flip_y);
    EXPECT(pl.r.x + pl.r.w <= 1200.5f && pl.r.y + pl.r.h <= 700.5f);
    /* 键盘：↓ 第一项；End 最后一项（删除）；↑ 跳过禁用的“撤回”与分隔线 → 多选 */
    key(CUI_KEY_DOWN);
    EXPECT(overlay_debug_menu_highlight() == 0);
    key(CUI_KEY_END);
    EXPECT(overlay_debug_menu_highlight() == 8);
    key(CUI_KEY_UP);
    EXPECT(overlay_debug_menu_highlight() == 5);
    key(CUI_KEY_UP);
    EXPECT(overlay_debug_menu_highlight() == 4);         /* 翻译（有子菜单） */
    S->shot("ui_menu_ctx");
    key(CUI_KEY_RIGHT);                                  /* 进入子菜单：高亮第一项（返回行之后） */
    EXPECT(overlay_debug_menu_highlight() == 2);
    S->shot("ui_menu_sub");
    key(CUI_KEY_LEFT);                                   /* 返回上一页 */
    EXPECT(overlay_menu_open());
    key(CUI_KEY_ESCAPE);                                 /* Esc 关闭，结果为未选择 */
    EXPECT(!overlay_menu_open());
    EXPECT(take_all(&r) == 1 && r.tag == 1 && r.id == OV_DISMISSED);
    EXPECT(g_ui.info_open == false);
    /* 2. 左上方不翻转；点外部关闭且不穿透到下层（会话不切换） */
    const vm_chat *before = bridge_current_chat(g_ui.b);
    char before_id[64];
    snprintf(before_id, sizeof before_id, "%s", before ? before->id : "");
    overlay_menu_at(2, items, n, 300, 200, false);
    S->frames(3);
    pl = overlay_debug_menu_place();
    EXPECT(!pl.flip_x && !pl.flip_y && pl.r.x == 300 && pl.r.y == 200);
    click(200, 56 + 4 * 70 + 35);                         /* 会话列表第 5 行（在菜单外） */
    EXPECT(!overlay_menu_open());
    EXPECT(take_all(&r) == 1 && r.tag == 2 && r.id == OV_DISMISSED);
    const vm_chat *after = bridge_current_chat(g_ui.b);
    EXPECT(after && strcmp(after->id, before_id) == 0);
    /* 3. 窗口失焦关闭 */
    overlay_menu_at(3, items, n, 600, 300, false);
    S->frames(3);
    cui_input_focus(S->ui, false);
    S->frames(2);
    EXPECT(!overlay_menu_open());
    cui_input_focus(S->ui, true);
    S->frames(2);
    EXPECT(take_all(&r) == 1 && r.id == OV_DISMISSED);
    /* 4. 菜单项快捷键 ⌘C；禁用项与修饰键不符不触发 */
    overlay_menu_at(4, items, n, 600, 300, false);
    S->frames(3);
    key(CUI_KEY_C);                                      /* 没有 ⌘：不触发 */
    EXPECT(overlay_menu_open());
    key_mod(CUI_KEY_C, CUI_MOD_SUPER);
    EXPECT(!overlay_menu_open());
    EXPECT(take_all(&r) == 1 && r.tag == 4 && r.id == A_COPY);
    /* 5. 鼠标点击执行；点禁用项不关闭 */
    overlay_menu_at(5, items, n, 600, 300, false);
    S->frames(3);
    pl = overlay_debug_menu_place();
    float row_y = pl.r.y + 6 + 6 * 34 + 11 + 17;          /* 第 8 行（分隔线之后）：撤回（禁用） */
    click(pl.r.x + 60, row_y);
    EXPECT(overlay_menu_open());
    click(pl.r.x + 60, pl.r.y + 6 + 2 * 34 + 17);         /* 第 3 行：转发 */
    EXPECT(!overlay_menu_open());
    EXPECT(take_all(&r) == 1 && r.tag == 5 && r.id == A_FORWARD);
    /* 6. 滚轮关闭 */
    overlay_menu_at(6, items, n, 600, 300, false);
    S->frames(3);
    cui_input_mouse_move(S->ui, 100, 100);
    S->frames(1);
    cui_input_scroll(S->ui, 0, -1);
    S->frames(3);
    EXPECT(!overlay_menu_open());
    take_all(&r);
    /* 7. 右键菜单的子菜单经鼠标进入并选择 */
    overlay_menu_at(8, items, n, 600, 300, false);
    S->frames(3);
    pl = overlay_debug_menu_place();
    click(pl.r.x + 60, pl.r.y + 6 + 4 * 34 + 17);         /* 翻译 */
    EXPECT(overlay_menu_open());
    pl = overlay_debug_menu_place();
    click(pl.r.x + 60, pl.r.y + 6 + 34 + 11 + 2 * 34 + 17);  /* 子菜单第 3 项 */
    EXPECT(take_all(&r) == 1 && r.tag == 8 && r.id == A_LANG0 + 2);
}

/* 复核补测：打开当帧的输入、失焦时打开、改窗口大小、菜单内滚轮、条目过多、弹窗焦点 */
static void sc_overlay_edges(const shot_host *h) {
    S = h;
    scene_name = "ui_overlay_edges";
    gallery(PG_CONTROLS);
    ov_item items[12], sub[4];
    int n = message_menu(items, sub);
    /* 1. 回车打开确认框：打开它的那次回车不能当帧就作答（非危险默认“确定”，危险默认“取消”） */
    ov_dialog d = { .title = TR(v4SetLogoutTitle), .body = TR(v4SetLogoutBody) };
    G.dialog_on_enter = &d;
    key(CUI_KEY_ENTER);
    EXPECT(overlay_is_open() && G.nres == 0);
    key(CUI_KEY_ENTER);
    EXPECT(!overlay_is_open() && G.nres == 1 && G.last.tag == 9 && G.last.id == OV_DLG_OK);
    ov_dialog dd = { .title = TR(convClearHistoryTitle), .body = TR(convClearHistoryBody), .ok = TR(convClearHistoryConfirm),
                     .cancel = TR(convClearHistoryCancel), .danger = true };
    G.dialog_on_enter = &dd;
    key(CUI_KEY_ENTER);
    EXPECT(overlay_is_open() && G.nres == 1);
    key(CUI_KEY_ESCAPE);
    EXPECT(!overlay_is_open() && G.nres == 2 && G.last.id == OV_DISMISSED);
    /* 2. 点击里打开的菜单：这次点击在菜单外，也不能当帧关掉 */
    G.menu_on_click = items;
    G.menu_on_click_n = n;
    click(100, 100);
    EXPECT(overlay_menu_open());
    key(CUI_KEY_ESCAPE);
    EXPECT(!overlay_menu_open() && G.nres == 3 && G.last.tag == 10);
    /* 3. 改变窗口大小关闭菜单 */
    overlay_menu_at(11, items, n, 600, 300, false);
    S->frames(3);
    cui_set_viewport(S->ui, 1100, 700, 2);
    S->frames(3);
    EXPECT(!overlay_menu_open() && G.nres == 4 && G.last.tag == 11 && G.last.id == OV_DISMISSED);
    cui_set_viewport(S->ui, 1280, 770, 2);
    S->frames(3);
    /* 4. 窗口失焦时打开的菜单不被立即关掉；之后再失焦才关 */
    cui_input_focus(S->ui, false);
    S->frames(2);
    overlay_menu_at(12, items, n, 600, 300, false);
    S->frames(3);
    EXPECT(overlay_menu_open());
    cui_input_focus(S->ui, true);
    S->frames(2);
    EXPECT(overlay_menu_open());
    cui_input_focus(S->ui, false);
    S->frames(2);
    EXPECT(!overlay_menu_open() && G.nres == 5 && G.last.tag == 12);
    cui_input_focus(S->ui, true);
    S->frames(2);
    /* 5. 菜单内滚轮（未超高）不关菜单；菜单外滚轮关 */
    overlay_menu_at(13, items, n, 600, 300, false);
    S->frames(3);
    move(660, 320);
    cui_input_scroll(S->ui, 0, -1);
    S->frames(3);
    EXPECT(overlay_menu_open());
    move(100, 100);
    cui_input_scroll(S->ui, 0, -1);
    S->frames(3);
    EXPECT(!overlay_menu_open() && G.nres == 6 && G.last.tag == 13);
    /* 6. 条目超过上限：不打开，已打开的旧菜单保持不变、不产生结果 */
    static ov_item big[97];
    for (int i = 0; i < 97; i++) big[i] = (ov_item){ .label = "x", .id = i };
    EXPECT(!overlay_menu_at(14, big, 97, 600, 300, false));
    S->frames(2);
    EXPECT(!overlay_menu_open() && G.nres == 6);
    EXPECT(overlay_menu_at(15, items, n, 600, 300, false));
    S->frames(2);
    EXPECT(!overlay_menu_at(14, big, 97, 600, 300, false));
    S->frames(2);
    EXPECT(overlay_menu_open() && G.nres == 6);
    key(CUI_KEY_ESCAPE);
    EXPECT(G.nres == 7 && G.last.tag == 15);
    /* 7. 自定义弹窗拦截键盘：打开后下层输入框不再收字，Tab 不移到下层 */
    gallery(PG_MODAL);
    G.bg_field = true;
    S->frames(3);
    cui_rect bf = rect_of("bg.field", "field");
    EXPECT(bf.w > 0);
    click_rect(bf);
    type("A");
    EXPECT(strcmp(G.nick, "A") == 0);
    G.modal_open = true;
    S->frames(4);
    type("B");
    EXPECT(strcmp(G.nick, "A") == 0);
    key(CUI_KEY_TAB);
    key(CUI_KEY_TAB);
    key(CUI_KEY_TAB);
    type("C");
    EXPECT(strcmp(G.nick, "A") == 0);
    G.modal_open = false;
    S->frames(3);
}

/* 下拉：在按钮下方放不下时翻到上方，当前项打勾，选择后更新 */
static void sc_dropdown(const shot_host *h) {
    S = h;
    scene_name = "ui_dropdown";
    gallery(PG_CONTROLS);
    cui_rect dd = rect_of(NULL, "dd");
    EXPECT(dd.w > 0);
    click_rect(dd);
    EXPECT(overlay_menu_open());
    ov_place pl = overlay_debug_menu_place();
    EXPECT(pl.r.x == dd.x && pl.r.w >= dd.w);
    /* 9 项 × 34 + 12 = 318；按钮下方剩余 770 - (dd.y + dd.h) */
    bool room_below = dd.y + dd.h + 6 + 318 <= 770 - 8;
    EXPECT(pl.flip_y == !room_below);
    key(CUI_KEY_DOWN);
    key(CUI_KEY_DOWN);
    S->shot("ui_dropdown");
    key(CUI_KEY_ENTER);
    EXPECT(!overlay_menu_open());
    S->frames(2);
    EXPECT(G.select == 1);
}

static void sc_dialog(const shot_host *h) {
    S = h;
    scene_name = "ui_confirm";
    S->frames(10);
    ov_result r;
    ov_dialog d = { .title = TR(convClearHistoryTitle), .body = TR(convClearHistoryBody), .ok = TR(convClearHistoryConfirm),
                    .cancel = TR(convClearHistoryCancel), .check = TR(v4SetLocalOnly), .icon = "trash", .danger = true };
    overlay_dialog(1, &d);
    S->frames(3);
    EXPECT(overlay_is_open());
    /* 勾选项 */
    move(640, 385);
    click(640, 385 + 0);   /* 先点一次空白卡片区域：不关闭 */
    EXPECT(overlay_is_open());
    /* 用 Tab 切到“清空”并显示焦点环 */
    key(CUI_KEY_TAB);
    S->shot("ui_confirm");
    key(CUI_KEY_ENTER);                                  /* 回车执行焦点所在的“清空” */
    EXPECT(!overlay_is_open());
    EXPECT(take_all(&r) == 1 && r.tag == 1 && r.id == OV_DLG_OK);
    overlay_dialog(6, &d);                               /* Tab 两次回到“取消”；Tab 不把焦点移到下层 */
    S->frames(3);
    key(CUI_KEY_TAB);
    key(CUI_KEY_TAB);
    key(CUI_KEY_ENTER);
    EXPECT(take_all(&r) == 1 && r.tag == 6 && r.id == OV_DLG_CANCEL);
    /* Esc 关闭；点遮罩关闭 */
    overlay_dialog(2, &d);
    S->frames(3);
    key(CUI_KEY_ESCAPE);
    EXPECT(take_all(&r) == 1 && r.tag == 2 && r.id == OV_DISMISSED);
    overlay_dialog(3, &d);
    S->frames(3);
    click(60, 60);
    EXPECT(take_all(&r) == 1 && r.tag == 3 && r.id == OV_DISMISSED);
    /* persistent：Esc、遮罩、失焦都不关；点“确定”关闭 */
    ov_dialog p = { .title = TR(v4SetLogoutTitle), .body = TR(v4SetLogoutBody), .persistent = true, .no_cancel = true };
    overlay_dialog(4, &p);
    S->frames(3);
    key(CUI_KEY_ESCAPE);
    click(60, 60);
    cui_input_focus(S->ui, false);
    S->frames(2);
    cui_input_focus(S->ui, true);
    S->frames(2);
    EXPECT(overlay_is_open());
    app_set_dark(S->ui, true);
    S->frames(2);
    S->shot("ui_confirm_dark");
    key(CUI_KEY_ENTER);
    EXPECT(take_all(&r) == 1 && r.tag == 4 && r.id == OV_DLG_OK);
    /* 勾选项 + 鼠标点“清空” */
    app_set_dark(S->ui, false);
    overlay_dialog(5, &d);
    S->frames(3);
    EXPECT(overlay_is_open());
    cui_rect card, ok, cancel, check;
    overlay_debug_dialog_rects(&card, &ok, &cancel, &check);
    EXPECT(card.w == 400 && check.w > 0 && cancel.x + cancel.w < ok.x);
    click_rect(check);
    click_rect(ok);
    EXPECT(!overlay_is_open());
    EXPECT(take_all(&r) == 1 && r.tag == 5 && r.id == OV_DLG_OK && r.checked);
    /* 按 tag 取结果：只取自己的，别人的留在队列里 */
    overlay_dialog(20, &d);
    S->frames(3);
    key(CUI_KEY_ESCAPE);
    overlay_dialog(21, &d);
    S->frames(3);
    key(CUI_KEY_ESCAPE);
    EXPECT(overlay_take_tag(21, &r) && r.tag == 21 && r.id == OV_DISMISSED);
    EXPECT(!overlay_take_tag(21, &r));
    EXPECT(overlay_take(&r) && r.tag == 20 && !overlay_take(&r));
}

static void sc_modal(const shot_host *h) {
    S = h;
    scene_name = "ui_modal";
    gallery(PG_MODAL);
    G.modal_open = true;
    S->frames(4);
    EXPECT(overlay_is_open());
    cui_push_id(S->ui, "m.edit");                        /* 弹窗内容在 overlay_modal_begin 的 id 范围里 */
    cui_rect f = rect_of("m.name", "field");
    cui_pop_id(S->ui);
    EXPECT(f.w > 0);
    click_rect(f);
    EXPECT(G.modal_open);
    type("Ana");
    EXPECT(strcmp(G.modal_name, "Ana") == 0);
    move(640, 300);
    S->shot("ui_modal");
    key(CUI_KEY_ESCAPE);
    EXPECT(!G.modal_open);
    G.modal_open = true;
    S->frames(4);
    click(40, 40);                                       /* 点遮罩关闭 */
    EXPECT(!G.modal_open);
}

static void sc_toast_tip(const shot_host *h) {
    S = h;
    scene_name = "ui_toast_tooltip";
    gallery(PG_CONTROLS);
    cui_rect ib = rect_of(NULL, "i.more");
    move(ib.x + 20, ib.y + 20);
    S->frames(10);                                       /* 0.2 秒：还没显示 */
    EXPECT(!overlay_debug_tooltip_shown());
    overlay_toast(TR(msgactCopied), 0);
    S->frames(30);                                       /* 0.5 秒后显示 */
    EXPECT(overlay_debug_tooltip_shown());
    EXPECT(!overlay_is_open());                          /* 提示与 toast 不是阻断浮层 */
    S->shot("ui_toast_tooltip");
    cui_input_mouse_button(S->ui, CUI_MOUSE_LEFT, true);  /* 按下：提示收起 */
    S->frames(1);
    cui_input_mouse_button(S->ui, CUI_MOUSE_LEFT, false);
    S->frames(2);
    EXPECT(!overlay_debug_tooltip_shown());
    S->shot("ui_tooltip_hidden");
}

/* ---------------- 头像图片（022 T092） ---------------- */

/* 假图片来源读 fixtures/images/ 下的样本，用平台解码器真解码；与真实核心同一条“请求 → 取结果 → 上传纹理”路径 */
static const struct {
    const char *id, *file, *name;
} IMGS[] = {
    { "im.face", "face.png", "Ana Martínez" },   { "im.face2", "face.png", "Ana Martínez" }, /* 同一张图两处用：只请求一次 */
    { "im.orient", "orient6.jpg", "Jorge" },     { "im.alpha", "alpha.png", "李雷" },
    { "im.heic", "photo.heic", "Équipe" },       { "im.gif", "anim.gif", "Grupo 67" },
    { "im.webp", "photo.webp", "Miguel" },       { "im.corrupt", "truncated.png", "Rota" },
    { "im.missing", "missing.png", "Sin foto" }, { "im.garbage", "garbage.bin", "Basura" },
    { "im.bands", "bands.png", "Bandas" }, /* 24×8 红绿蓝：填满裁切后只剩中间绿色 */
};
enum { NIMGS = (int)(sizeof IMGS / sizeof IMGS[0]) };
static struct {
    fake_images *fk;
    unsigned show; /* 本帧画哪些（IMGS 下标位图） */
    double t_off;  /* 加到界面时钟上（模拟过了 30 秒） */
} IM;

static cc_image_ref img_ref(int i) {
    return (cc_image_ref){ .kind = CC_IMAGE_USER_AVATAR, .owner = "u1", .version = IMGS[i].file, .max_px = 128 };
}

static void images_frame(cui_ctx *ui) {
    imgcache_begin(ui, cui_time(ui) + IM.t_off);
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 32, .gap = 18, .bg = P.bg) {
        cui_row(ui, .gap = 16, .align = CUI_ALIGN_CENTER) {
            for (int i = 0; i < NIMGS; i++) {
                if (!(IM.show & (1u << i))) continue;
                cc_image_ref r = img_ref(i);
                ui_avatar(ui, IMGS[i].id, 72, &(ui_avatar_spec){ .name = IMGS[i].name, .key = IMGS[i].id, .src = &r });
            }
        }
        cui_row(ui, .gap = 16, .align = CUI_ALIGN_CENTER) { /* 小尺寸同图：同一纹理缩小 */
            if (IM.show & 1u) {
                cc_image_ref r = img_ref(0);
                ui_avatar(ui, "im.s34", 34, &(ui_avatar_spec){ .name = "Ana", .src = &r, .online = true, .ring = P.bg });
                ui_avatar(ui, "im.s22", 22, &(ui_avatar_spec){ .name = "Ana", .src = &r });
            }
        }
    }
    imgcache_end();
}

static int img_state(int i, int *w, int *h) {
    cc_image_ref r = img_ref(i);
    return imgcache_debug_state(&r, w, h);
}

/* 头像 id 内相对位置 (fx, fy) 的像素（上一张截图） */
static bool avatar_px(const char *id, float fx, float fy, unsigned char out[4]) {
    cui_rect r = rect_of(NULL, id);
    if (r.w < 1) return false;
    return S->pixel(r.x + r.w * fx, r.y + r.h * fy, out);
}
static bool px_near(const char *id, float fx, float fy, int cr, int cg, int cb, int tol) {
    unsigned char p[4];
    if (!avatar_px(id, fx, fy, p)) return false;
    bool ok = abs(p[0] - cr) <= tol && abs(p[1] - cg) <= tol && abs(p[2] - cb) <= tol;
    if (!ok) fprintf(stderr, "  %s (%.2f,%.2f) = %d,%d,%d，期望 %d,%d,%d ±%d\n", id, fx, fy, p[0], p[1], p[2], cr, cg, cb, tol);
    return ok;
}

static void sc_avatar_images(const shot_host *h) {
    S = h;
    scene_name = "ui_avatar_images";
    char dir[1024] = ".", idir[1100];
    chatly_exe_dir(dir, sizeof dir);
    snprintf(idir, sizeof idir, "%s/fixtures/images", dir);
    memset(&IM, 0, sizeof IM);
    IM.fk = fake_images_create(idir, 6); /* 提交后第 6 次取结果才给：先截一张加载中 */
    imgcache_source src;
    fake_images_source(IM.fk, &src);
    imgcache_init(S->ui, &src, 0);
    IM.show = (1u << NIMGS) - 1;
    S->set_frame(images_frame);
    S->frames(1);
    /* 第一帧：全部加载中（回落首字母），同一张图只请求一次 */
    imgcache_stats st;
    imgcache_debug_stats(&st);
    EXPECT(st.requests == 10 && fake_images_requests(IM.fk) == 10 && st.ready == 0);
    for (int i = 0; i < NIMGS; i++) EXPECT(img_state(i, NULL, NULL) == IMGCACHE_LOADING);
    S->shot("ui_avatar_images_loading");
    EXPECT(img_state(0, NULL, NULL) == IMGCACHE_LOADING);
    unsigned char lp[4];
    EXPECT(avatar_px("im.face", 0.2f, 0.5f, lp) && (abs(lp[0] - 104) > 24 || abs(lp[1] - 132) > 24 || abs(lp[2] - 200) > 24));
    S->frames(6);
    /* 解码完成、上传纹理 */
    int w, hh;
    EXPECT(img_state(0, &w, &hh) == IMGCACHE_READY && w == 64 && hh == 64);
    EXPECT(img_state(2, &w, &hh) == IMGCACHE_READY && w == 16 && hh == 32); /* EXIF 方向 6 已转正 */
    EXPECT(img_state(3, &w, &hh) == IMGCACHE_READY && w == 8 && hh == 8);
    EXPECT(img_state(4, &w, &hh) == IMGCACHE_READY && w == 16 && hh == 8);
    EXPECT(img_state(5, &w, &hh) == IMGCACHE_READY && w == 8 && hh == 8); /* GIF 只取第一帧 */
    EXPECT(img_state(6, &w, &hh) == IMGCACHE_READY && w == 16 && hh == 8);
    EXPECT(img_state(7, NULL, NULL) == IMGCACHE_FAILED); /* 截断（ImageIO 损坏 / WIC 认不出）；IDAT 坏的 corrupt.png WIC 会宽松解出，不用 */
    EXPECT(img_state(8, NULL, NULL) == IMGCACHE_FAILED); /* 文件不存在 */
    EXPECT(img_state(9, NULL, NULL) == IMGCACHE_FAILED); /* 不支持的格式 */
    imgcache_debug_stats(&st);
    EXPECT(img_state(10, &w, &hh) == IMGCACHE_READY && w == 24 && hh == 8);
    EXPECT(st.ready == 7 && st.uploaded == 7 && st.requests == 10 && fake_images_decodes(IM.fk) == 10);
    S->shot("ui_avatar_images");
    /* 截图像素：face 左侧是渐变底 (104,132,200)；方向转正后的象限；HEIC / WebP 填满裁切后左右两色；GIF 第一帧红 */
    EXPECT(px_near("im.face", 0.2f, 0.5f, 104, 132, 200, 24));
    EXPECT(px_near("im.face2", 0.2f, 0.5f, 104, 132, 200, 24));
    EXPECT(px_near("im.orient", 0.3f, 0.3f, 0, 0, 255, 70));
    EXPECT(px_near("im.orient", 0.7f, 0.3f, 255, 0, 0, 70));
    EXPECT(px_near("im.orient", 0.3f, 0.7f, 255, 255, 255, 70));
    EXPECT(px_near("im.orient", 0.7f, 0.7f, 0, 255, 0, 70));
    EXPECT(px_near("im.heic", 0.3f, 0.5f, 255, 0, 0, 70) && px_near("im.heic", 0.7f, 0.5f, 0, 0, 255, 70));
    EXPECT(px_near("im.webp", 0.3f, 0.5f, 0, 255, 0, 70) && px_near("im.webp", 0.7f, 0.5f, 0, 0, 255, 70));
    EXPECT(px_near("im.gif", 0.5f, 0.3f, 255, 0, 0, 30));
    EXPECT(px_near("im.bands", 0.2f, 0.5f, 0, 255, 0, 40) && px_near("im.bands", 0.8f, 0.5f, 0, 255, 0, 40)); /* 不拉伸 */
    { /* PNG 左半透明：透出页面底色；右半半透明红叠在底色上 */
        unsigned char bg[4], l[4], r[4];
        cui_rect ar = rect_of(NULL, "im.alpha");
        EXPECT(S->pixel(ar.x + ar.w * 0.5f, ar.y - 6, bg) && avatar_px("im.alpha", 0.25f, 0.5f, l) && avatar_px("im.alpha", 0.75f, 0.5f, r));
        EXPECT(abs(l[0] - bg[0]) <= 4 && abs(l[1] - bg[1]) <= 4 && abs(l[2] - bg[2]) <= 4);
        EXPECT(r[0] > r[1] + 60 && r[1] < bg[1] - 40);
    }
    { /* 失败的回落首字母渐变圆：不是页面底色 */
        unsigned char bg[4], f[4];
        cui_rect ar = rect_of(NULL, "im.corrupt");
        EXPECT(S->pixel(ar.x + ar.w * 0.5f, ar.y - 6, bg) && avatar_px("im.corrupt", 0.2f, 0.5f, f));
        EXPECT(abs(f[0] - bg[0]) + abs(f[1] - bg[1]) + abs(f[2] - bg[2]) > 60);
    }

    /* 内存预算：只放得下 face（64×64×4）+ 一张 8×8。换成只显示 gif + webp 后 face 被淘汰、纹理释放；
     * 再显示 face 时重新请求、重新解码上传，没用到的按最近使用淘汰回预算内 */
    fake_images_destroy(IM.fk);
    IM.fk = fake_images_create(idir, 1);
    fake_images_source(IM.fk, &src);
    imgcache_init(S->ui, &src, 64 * 64 * 4 + 256);
    IM.show = 1u;
    S->frames(3);
    imgcache_debug_stats(&st);
    EXPECT(img_state(0, NULL, NULL) == IMGCACHE_READY && st.bytes == 16384 && st.evicted == 0);
    IM.show = (1u << 5) | (1u << 6);
    S->frames(3);
    imgcache_debug_stats(&st);
    EXPECT(img_state(5, NULL, NULL) == IMGCACHE_READY && img_state(6, NULL, NULL) == IMGCACHE_READY);
    EXPECT(img_state(0, NULL, NULL) == IMGCACHE_NONE && st.evicted == 1 && st.bytes == 768);
    IM.show = 1u;
    S->frames(3);
    imgcache_debug_stats(&st);
    EXPECT(img_state(0, NULL, NULL) == IMGCACHE_READY && fake_images_requests(IM.fk) == 4 && fake_images_decodes(IM.fk) == 4);
    /* face 上传后超预算：gif、webp 同帧最后使用，先淘汰的那张（webp 512 字节）就回到预算内 */
    EXPECT(st.bytes <= st.budget && st.evicted == 2 && st.uploaded == 4 && st.ready == 2);
    S->shot("ui_avatar_images_evicted");

    /* 失败与恢复（T092 复核）：取消的结果不当永久失败（下次用到重新请求）；只有网络类失败 30 秒后重试，
     * 没有头像 / 不支持 / 损坏不重试；过期（请求号对不上）的结果不覆盖加载中的条目；换账号时清空 */
    fake_images_destroy(IM.fk);
    IM.fk = fake_images_create(idir, 1);
    fake_images_source(IM.fk, &src);
    imgcache_init(S->ui, &src, 0);
    imgcache_set_account("u1");
    fake_images_set_status(IM.fk, "face.png", CC_IMAGE_CANCELLED);
    fake_images_set_status(IM.fk, "anim.gif", CC_IMAGE_FAILED);
    fake_images_set_status(IM.fk, "photo.webp", CC_IMAGE_NOT_FOUND);
    fake_images_hold(IM.fk, "alpha.png", true);
    IM.show = 1u | (1u << 3) | (1u << 5) | (1u << 6);
    S->frames(2);
    EXPECT(fake_images_requests_for(IM.fk, "face.png") >= 2); /* 取消后重新请求 */
    EXPECT(img_state(5, NULL, NULL) == IMGCACHE_FAILED && img_state(6, NULL, NULL) == IMGCACHE_FAILED);
    EXPECT(img_state(3, NULL, NULL) == IMGCACHE_LOADING);
    {   /* 过期结果：请求号不是当前的，加载中的 alpha 不受影响 */
        cc_image_ref ar = img_ref(3);
        fake_images_inject(IM.fk, &ar, 999999, CC_IMAGE_NOT_FOUND);
        S->frames(1);
        EXPECT(img_state(3, NULL, NULL) == IMGCACHE_LOADING);
    }
    fake_images_set_status(IM.fk, "face.png", -1);
    fake_images_set_status(IM.fk, "anim.gif", -1);
    fake_images_set_status(IM.fk, "photo.webp", -1);
    fake_images_hold(IM.fk, "alpha.png", false);
    S->frames(3);
    EXPECT(img_state(0, NULL, NULL) == IMGCACHE_READY && img_state(3, NULL, NULL) == IMGCACHE_READY);
    int gif_req = fake_images_requests_for(IM.fk, "anim.gif"), webp_req = fake_images_requests_for(IM.fk, "photo.webp");
    EXPECT(img_state(5, NULL, NULL) == IMGCACHE_FAILED && img_state(6, NULL, NULL) == IMGCACHE_FAILED); /* 30 秒内不重试 */
    IM.t_off = 31;
    S->frames(3);
    EXPECT(img_state(5, NULL, NULL) == IMGCACHE_READY && fake_images_requests_for(IM.fk, "anim.gif") == gif_req + 1);
    EXPECT(img_state(6, NULL, NULL) == IMGCACHE_FAILED && fake_images_requests_for(IM.fk, "photo.webp") == webp_req);
    /* 同一账号不清；换账号 / 退出清空（纹理释放），之后重新请求 */
    imgcache_set_account("u1");
    imgcache_debug_stats(&st);
    EXPECT(st.ready == 3);
    imgcache_set_account("u2");
    imgcache_debug_stats(&st);
    EXPECT(st.entries == 0 && st.ready == 0 && st.bytes == 0);
    S->frames(3);
    imgcache_debug_stats(&st);
    EXPECT(st.ready == 4); /* webp 的覆盖已去掉：重新请求后也就绪 */
    imgcache_set_account(NULL);
    imgcache_debug_stats(&st);
    EXPECT(st.entries == 0 && st.bytes == 0);
    IM.t_off = 0;
    {   /* 超长账号 ID：整串比较——同一个不清（不会每帧清空），只在 200 字节之后不同也算换账号 */
        char la[300], lb[300];
        memset(la, 'a', sizeof la - 1);
        la[sizeof la - 1] = 0;
        memcpy(lb, la, sizeof la);
        lb[250] = 'b';
        imgcache_set_account(la);
        S->frames(3);
        imgcache_set_account(la);
        S->frames(1);
        imgcache_set_account(la);
        imgcache_debug_stats(&st);
        EXPECT(st.ready == 4);
        imgcache_set_account(lb);
        imgcache_debug_stats(&st);
        EXPECT(st.entries == 0);
    }
    {   /* app_frame 每帧按当前登录账号（bridge_self_id）调用 imgcache_set_account：从别的账号切到主界面时清空；
         * 之后同一账号的帧不清 */
        imgcache_set_account("someone-else");
        S->frames(3);
        imgcache_debug_stats(&st);
        EXPECT(st.ready == 4);
        S->set_frame(NULL);
        S->frames(1);
        imgcache_debug_stats(&st);
        /* 已清空（纹理释放）；会话页的图片附件缩略图（022 T032）在这一帧重新请求，条目只算它们、都还没就绪 */
        EXPECT(st.ready == 0 && st.bytes == 0);
        size_t napp = st.entries;
        cc_image_ref r0 = img_ref(0);
        imgcache_get(&r0, NULL, NULL, NULL);
        S->frames(3);
        imgcache_debug_stats(&st);
        EXPECT(st.entries == napp + 1 && st.ready == 1);   /* 夹具附件的 key 在样本目录里没有：失败，不算就绪 */
        S->set_frame(images_frame);
    }

    imgcache_shutdown();
    fake_images_destroy(IM.fk);
    IM.fk = NULL;
    S->set_frame(NULL);
}

static const ui_scene SCENES[] = {
    { "ui_controls", sc_controls }, { "ui_keyboard", sc_keyboard }, { "ui_avatar_states", sc_avatars }, { "ui_vlist", sc_vlist },
    { "ui_menu", sc_menu },         { "ui_dropdown", sc_dropdown }, { "ui_confirm", sc_dialog },        { "ui_modal", sc_modal },
    { "ui_toast_tooltip", sc_toast_tip }, { "ui_overlay_edges", sc_overlay_edges }, { "ui_avatar_images", sc_avatar_images },
};

const ui_scene *ui_scenes(int *count) {
    *count = (int)(sizeof SCENES / sizeof SCENES[0]);
    return SCENES;
}
