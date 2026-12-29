/* 登录、注册、扫码登录整窗页（022 T021）。外观取设计稿 ui-v4/desktop pages.js viewLogin / viewRegister 与 pages.css .dl-*：
 * 顶栏（品牌、语言、深浅色、网络诊断）+ 居中卡片（360 / 注册 440）；扫码页左侧 260 二维码、右侧说明。
 * 状态全在 router（router.h）：页面只把输入写进 router 的缓冲区、调 router_* 命令。只在界面线程使用。 */
#include "pages.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/controls.h"
#include "ui/geom.h"
#include "ui/icon.h"
#include "ui/text.h"

#include <stdio.h>
#include <string.h>

#define FRAME_NEW(ui, T) ((T *)cui_frame_alloc((ui), sizeof(T)))

/* ------------------------------------------------------------------ 小部件 */

typedef struct { const char *name; float size; cui_color col; } icon_data;
static void paint_icon(cui_ctx *ui, cui_rect r, void *user) {
    icon_data *d = user;
    icon_c(ui, d->name, r, d->size, d->col);
}
static void icon_box(cui_ctx *ui, const char *id, const char *name, float box, float size, cui_color col) {
    icon_data *d = FRAME_NEW(ui, icon_data);
    *d = (icon_data){ name, size, col };
    cui_canvas(ui, id, CUI_PX(box), CUI_PX(box), paint_icon, d, 0);
}

/* 应用标记（设计稿 appIcon）：主色渐变圆角方块 + 白色纸飞机 */
typedef struct { float size; } mark_data;
static void paint_mark(cui_ctx *ui, cui_rect r, void *user) {
    mark_data *d = user;
    float s = d->size;
    cui_rect b = RECT(r.x + (r.w - s) / 2, r.y, s, s);
    cui_draw_rect_gradient(ui, b, CUI_CORNERS(s * 0.28f), cui_alpha(P.accent, 0.82f), P.accent);
    icon_c(ui, "send", b, s * 0.5f, CUI_RGB(0xffffff));
}
static void app_mark(cui_ctx *ui, const char *id, float size, cui_size width) {
    mark_data *d = FRAME_NEW(ui, mark_data);
    d->size = size;
    cui_canvas(ui, id, width, CUI_PX(size), paint_mark, d, 0);
}

static void text_c(cui_ctx *ui, const char *t, cui_font f, float size, cui_color col) {
    cui_text_ex(ui, t, &(cui_text_opts){ .font = f, .size = size, .color = col, .align = CUI_TEXT_CENTER, .width = CUI_FILL, .line_height = 1.5f });
}
static void text_l(cui_ctx *ui, const char *t, cui_font f, float size, cui_color col) {
    cui_text_ex(ui, t, &(cui_text_opts){ .font = f, .size = size, .color = col, .width = CUI_FILL, .line_height = 1.5f });
}

/* 提示条（.dp-banner）：danger 红色，否则主色；title 加粗，body 可空；link 非空时右侧一个文字按钮，返回是否点击 */
static bool banner(cui_ctx *ui, const char *id, bool danger, const char *icon, const char *title, const char *body, const char *link) {
    bool clicked = false;
    cui_color fg = danger ? P.danger : P.accent;
    cui_push_id(ui, id);
    cui_row(ui, .width = CUI_FILL, .pad = 12, .gap = 10, .radius = 12, .bg = cui_alpha(fg, 0.10f), .align = CUI_ALIGN_START) {
        icon_box(ui, "ic", icon, 22, 20, fg);
        cui_column(ui, .width = CUI_FILL, .gap = 2) {
            text_l(ui, title, F_SEMI, 14, fg);
            if (body && *body) text_l(ui, body, F_REG, 13, P.text2);
            if (link && ui_button(ui, "link", link, NULL, UI_BTN_TEXT, CUI_FIT, false)) clicked = true;
        }
    }
    cui_pop_id(ui);
    return clicked;
}

/* 换页后焦点放在第一个要填的框：每次进入登录 / 注册页时页面在新的 id 作用域下构建（见 page_auth），
 * 输入框是新建的，autofocus 生效（CUI 只在输入框第一次出现时取焦点） */
static bool autofocus(const char *id) {
    const router *r = g_ui.rt;
    const char *want = r->route == RT_LOGIN && r->account[0] ? "pw" : "acc";
    return (r->route == RT_LOGIN || r->route == RT_REGISTER) && strcmp(want, id) == 0;
}

static const char *field_err(int field) {
    int id = g_ui.rt->field_err[field];
    return id >= 0 ? ui_tr((ui_msg_id)id) : NULL;
}

/* 失败与会话结束提示 */
static void auth_banners(cui_ctx *ui) {
    router *r = g_ui.rt;
    const char *ended = router_ended_text(r);
    if (ended && r->fail == RF_NONE) {
        banner(ui, "ended", true, "alert", ended, NULL, NULL);
        cui_gap(ui, 14);
    }
    const char *t = router_fail_title(r);
    if (t) {
        bool net = r->fail == RF_NETWORK || r->fail == RF_REG_UNCERTAIN;
        bool go_login = r->fail == RF_ALREADY;
        if (banner(ui, "fail", r->fail != RF_AGREEMENT || r->agreement != RT_AGR_LOADING, "alert", t, router_fail_body(r),
                   net ? TR(netDiagLink) : go_login ? TR(authLoginAction) : NULL)) {
            if (net) router_diag_open(r, true);
            else router_go(r, RT_LOGIN);
        }
        cui_gap(ui, 14);
    }
}

/* 协议勾选行：“我已阅读并同意《用户协议》”；协议更新时下面再提示一行 */
static void agreement_row(cui_ctx *ui) {
    router *r = g_ui.rt;
    char label[256];
    snprintf(label, sizeof label, "%s%s", TR(v4SysAuthAgreePrefix), TR(authAgreement));
    bool on = r->agreed;
    if (ui_checkbox(ui, "agree", label, &on, r->submitting)) router_set_agreed(r, on);
    if (r->agreement_updated) text_l(ui, TR(authAgreementUpdated), F_REG, 12, P.danger);
    if (r->route == RT_REGISTER && r->agreement == RT_AGR_LOADING) text_l(ui, TR(authAgreementLoading), F_REG, 12, P.text3);
}

/* 居中整窗：顶栏 + 可滚动的居中内容 */
#define CENTER_BEGIN(ui)                                                                                                 \
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = P.bg) {                                                  \
        page_full_top(ui);                                                                                                \
        cui_scroll(ui, .id = "auth-scroll", .width = CUI_FILL, .height = CUI_FILL) {                                      \
            cui_column(ui, .width = CUI_FILL, .min_height = cui_viewport_size(ui).y - 56, .align = CUI_ALIGN_CENTER,       \
                       .justify = CUI_JUSTIFY_CENTER, .pad_left = 24, .pad_right = 24, .pad_bottom = 24) {
#define CENTER_END() \
    }                \
    }                \
    }

/* ------------------------------------------------------------------ 顶栏 */

typedef struct { bool hovered; } brand_data;
static void paint_brand(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_rect b = RECT(r.x, r.y + (r.h - 28) / 2, 28, 28);
    cui_draw_rect_gradient(ui, b, CUI_CORNERS(8), cui_alpha(P.accent, 0.82f), P.accent);
    icon_c(ui, "send", b, 15, CUI_RGB(0xffffff));
    draw_str(ui, F_SEMI, 17, r.x + 38, r.y + (r.h - 22) / 2, 22, P.text, "Chatly", -1);
}

void page_full_top(cui_ctx *ui) {
    router *r = g_ui.rt;
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(56), .pad_left = 20, .pad_right = 12, .gap = 6, .align = CUI_ALIGN_CENTER) {
        cui_canvas(ui, "brand", CUI_PX(120), CUI_PX(40), paint_brand, NULL, 0);
        cui_spacer(ui);
        if (app_lang_switchable()) {
            const char *cur = r->prefs.language[0] ? ui_lang_native_name(ui_i18n_lang()) : TR(mePrefLanguageSystem);
            if (ui_button(ui, "lang", cur, "globe", UI_BTN_TEXT, CUI_FIT, false)) {
                static ov_item items[UI_LANG_COUNT + 1];
                int n = app_lang_menu(items, UI_LANG_COUNT + 1);
                cui_rect a = cui_get_rect(ui, cui_make_id(ui, "lang"));
                overlay_menu_around(TAG_LANG_MENU, items, n, a, false, OV_ALIGN_END, 180);
            }
        }
        if (ui_icon_button(ui, "netdiag", "dpNet", TR(netDiagTitle), false)) router_diag_open(r, true);
        if (ui_icon_button(ui, "theme", P.dark ? "sun" : "moon", P.dark ? TR(mePrefThemeLight) : TR(mePrefThemeDark), false))
            router_set_theme(r, P.dark ? CC_THEME_LIGHT : CC_THEME_DARK);
    }
}

/* ------------------------------------------------------------------ 账号密码登录 */

static void open_history(cui_ctx *ui) {
    router *r = g_ui.rt;
    static ov_item items[CC_REMEMBERED_MAX * 2 + 2];
    static char labels[CC_REMEMBERED_MAX][400];
    int n = 0;
    for (int i = 0; i < r->remembered_n; i++) {
        const cc_remembered_account *a = &r->remembered[i];
        if (a->display_name[0] && strcmp(a->display_name, a->username) != 0)
            snprintf(labels[i], sizeof labels[i], "%s（%s）", a->display_name, a->username);
        else snprintf(labels[i], sizeof labels[i], "%s", a->username);
        items[n++] = (ov_item){ .label = labels[i], .icon = a->has_password ? "lock" : "user", .id = i };
    }
    items[n++] = (ov_item){ .flags = OV_ITEM_SEPARATOR };
    items[n++] = (ov_item){ .label = TR(authForgetAccount), .flags = OV_ITEM_HEADER };
    for (int i = 0; i < r->remembered_n; i++) items[n++] = (ov_item){ .label = r->remembered[i].username, .icon = "trash", .id = 100 + i, .flags = OV_ITEM_DANGER };
    cui_rect a = cui_get_rect(ui, cui_make_id(ui, "history"));
    overlay_menu_around(TAG_HISTORY_MENU, items, n, a, false, OV_ALIGN_END, 260);
}

static void take_results(void) {
    router *r = g_ui.rt;
    ov_result res;
    while (overlay_take_tag(TAG_HISTORY_MENU, &res)) {
        if (res.id >= 100) router_forget_remembered(r, res.id - 100);
        else if (res.id >= 0) router_select_remembered(r, res.id);
    }
    while (overlay_take_tag(TAG_TERMS, &res))
        if (res.id == OV_DLG_OK) router_accept_terms(r);
        else r->terms_prompt = false;
    while (overlay_take_tag(TAG_RESET_INFO, &res)) {
    }
}

static void submit_button(cui_ctx *ui, const char *idle, const char *busy) {
    router *r = g_ui.rt;
    cui_gap(ui, 18);
    if (ui_button(ui, "submit", r->submitting ? busy : idle, NULL, UI_BTN_PRIMARY, CUI_FILL, r->submitting)) router_submit(r);
}

static void page_login(cui_ctx *ui) {
    router *r = g_ui.rt;
    CENTER_BEGIN(ui)
    cui_column(ui, .width = CUI_PX(360), .gap = 0) {
        app_mark(ui, "mark", 72, CUI_FILL);
        cui_gap(ui, 18);
        text_c(ui, TR(v4SysAuthAccountTitle), F_SEMI, 24, P.text);
        cui_gap(ui, 6);
        text_c(ui, TR(v4SysAuthAccountLead), F_REG, 13, P.text2);
        cui_gap(ui, 18);
        auth_banners(ui);
        cui_column(ui, .width = CUI_FILL, .gap = 12) {
            cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_END) {
                int f = ui_input(ui, "acc", r->account, sizeof r->account,
                                 &(ui_input_opts){ .label = TR(authAccountLabel), .placeholder = TR(authAccountHint),
                                                   .error = field_err(RT_FIELD_ACCOUNT), .disabled = r->submitting,
                                                   .autofocus = autofocus("acc") });
                if (f & CUI_CHANGED) router_edited(r, RT_FIELD_ACCOUNT);
                if (f & CUI_SUBMITTED) router_submit(r);
                if (r->remembered_n > 0 && ui_icon_button(ui, "history", "down", TR(authAccountHistory), r->submitting)) open_history(ui);
            }
            int f = ui_input(ui, "pw", r->password, sizeof r->password,
                             &(ui_input_opts){ .label = TR(authPasswordLabel), .placeholder = TR(authPasswordHint), .password = true,
                                               .error = field_err(RT_FIELD_PASSWORD), .disabled = r->submitting,
                                               .autofocus = autofocus("pw") });
            if (f & CUI_CHANGED) router_edited(r, RT_FIELD_PASSWORD);
            if (f & CUI_SUBMITTED) router_submit(r);
        }
        cui_gap(ui, 8);
        bool rem = r->remember;
        if (ui_checkbox(ui, "remember", TR(authRememberPassword), &rem, r->submitting)) router_set_remember(r, rem);
        agreement_row(ui);
        submit_button(ui, TR(authLoginAction), TR(authSubmittingLogin));
        cui_gap(ui, 10);
        cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER) {
            if (ui_button(ui, "forgot", TR(v4SysAuthForgot), NULL, UI_BTN_TEXT, CUI_FIT, r->submitting))
                overlay_dialog(TAG_RESET_INFO, &(ov_dialog){ .title = TR(v4SysResetTitle), .body = TR(v4SysResetLead), .icon = "dpKey",
                                                             .no_cancel = true });
            cui_spacer(ui);
            cui_text_ex(ui, TR(authNoAccount), &(cui_text_opts){ .size = 13, .color = P.text2, .nowrap = true });
            if (ui_button(ui, "to-register", TR(authRegisterAction), NULL, UI_BTN_TEXT, CUI_FIT, r->submitting)) router_go(r, RT_REGISTER);
        }
        cui_gap(ui, 14);
        cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
            if (ui_button(ui, "to-qr", TR(authQrLogin), "qr", UI_BTN_TEXT, CUI_FIT, r->submitting)) router_go(r, RT_QR);
        }
    }
    CENTER_END()
}

/* ------------------------------------------------------------------ 注册 */

static void page_register(cui_ctx *ui) {
    router *r = g_ui.rt;
    CENTER_BEGIN(ui)
    cui_column(ui, .width = CUI_PX(440), .gap = 0) {
        text_c(ui, TR(authRegisterTitle), F_SEMI, 24, P.text);
        cui_gap(ui, 6);
        text_c(ui, TR(authRegisterSubtitle), F_REG, 13, P.text2);
        cui_gap(ui, 18);
        auth_banners(ui);
        cui_column(ui, .width = CUI_FILL, .gap = 12) {
            int f = ui_input(ui, "acc", r->account, sizeof r->account,
                             &(ui_input_opts){ .label = TR(authAccountLabel), .placeholder = TR(authAccountHint),
                                               .error = field_err(RT_FIELD_ACCOUNT), .disabled = r->submitting,
                                                   .autofocus = autofocus("acc") });
            if (f & CUI_CHANGED) router_edited(r, RT_FIELD_ACCOUNT);
            f = ui_input(ui, "nick", r->nickname, sizeof r->nickname,
                         &(ui_input_opts){ .label = TR(authNicknameLabel), .placeholder = TR(authNicknameHint),
                                           .error = field_err(RT_FIELD_NICKNAME), .disabled = r->submitting });
            if (f & CUI_CHANGED) router_edited(r, RT_FIELD_NICKNAME);
            cui_row(ui, .width = CUI_FILL, .gap = 12, .align = CUI_ALIGN_START) {
                f = ui_input(ui, "pw", r->password, sizeof r->password,
                             &(ui_input_opts){ .label = TR(authPasswordLabel), .placeholder = TR(authPasswordHint), .password = true,
                                               .error = field_err(RT_FIELD_PASSWORD), .disabled = r->submitting, .width = CUI_FILL });
                if (f & CUI_CHANGED) router_edited(r, RT_FIELD_PASSWORD);
                f = ui_input(ui, "pw2", r->confirm, sizeof r->confirm,
                             &(ui_input_opts){ .label = TR(authConfirmPasswordLabel), .placeholder = TR(authConfirmPasswordHint),
                                               .password = true, .error = field_err(RT_FIELD_CONFIRM), .disabled = r->submitting,
                                               .width = CUI_FILL });
                if (f & CUI_CHANGED) router_edited(r, RT_FIELD_CONFIRM);
                if (f & CUI_SUBMITTED) router_submit(r);
            }
        }
        cui_gap(ui, 8);
        agreement_row(ui);
        submit_button(ui, TR(authRegisterAction), TR(authSubmittingRegister));
        cui_gap(ui, 12);
        cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .align = CUI_ALIGN_CENTER) {
            cui_text_ex(ui, TR(authHaveAccount), &(cui_text_opts){ .size = 13, .color = P.text2, .nowrap = true });
            if (ui_button(ui, "to-login", TR(authBackToLogin), NULL, UI_BTN_TEXT, CUI_FIT, r->submitting)) router_go(r, RT_LOGIN);
        }
    }
    CENTER_END()
}

/* ------------------------------------------------------------------ 扫码登录 */

typedef struct {
    const uint8_t *mods;
    int n;
    int phase;
    bool hovered;
} qr_data;

#define QR_BOX 260.0f
#define QR_PAD 18.0f

void auth_qr_geometry(int n, float *inset, float *cell) {
    /* 二维码规范的静区是四周各 4 个模块：白底按 n + 8 个模块均分（复核 L4） */
    float c = n > 0 ? QR_BOX / (float)(n + 8) : 0;
    if (cell) *cell = c;
    if (inset) *inset = 4 * c;
}

static void paint_qr(cui_ctx *ui, cui_rect r, void *user) {
    qr_data *d = user;
    cui_rect b = RECT(r.x, r.y, QR_BOX, QR_BOX);
    cui_draw_shadow(ui, b, CUI_CORNERS(20), 16, 0, V2(0, 4), CUI_RGBA(0x0000001f));
    cui_draw_rect(ui, b, CUI_CORNERS(20), CUI_RGB(0xffffff));
    if (d->n > 0) {
        float inset, cell;
        auth_qr_geometry(d->n, &inset, &cell);
        for (int y = 0; y < d->n; y++)
            for (int x = 0; x < d->n; x++)
                if (d->mods[y * d->n + x]) cui_draw_rect(ui, RECT(b.x + inset + x * cell, b.y + inset + y * cell, cell + 0.3f, cell + 0.3f),
                                                         CUI_CORNERS(0), CUI_RGB(0x111111));
        /* 中心标记（设计稿 .qr-logo）：白底 + 主色圆 + 纸飞机 */
        float cx = b.x + QR_BOX / 2, cy = b.y + QR_BOX / 2;
        cui_draw_rect(ui, RECT(cx - 22, cy - 22, 44, 44), CUI_CORNERS(12), CUI_RGB(0xffffff));
        cui_draw_circle(ui, V2(cx, cy), 17, P.accent);
        icon_c(ui, "send", RECT(cx - 17, cy - 17, 34, 34), 18, CUI_RGB(0xffffff));
    } else {
        /* 生成中：浅灰占位格 */
        for (int i = 0; i < 3; i++) {
            float s = 56;
            float px = i == 0 ? b.x + QR_PAD : i == 1 ? b.x + QR_BOX - QR_PAD - s : b.x + QR_PAD;
            float py = i == 2 ? b.y + QR_BOX - QR_PAD - s : b.y + QR_PAD;
            cui_draw_rect_border(ui, RECT(px, py, s, s), CUI_CORNERS(8), CUI_RGBA(0x00000000), CUI_RGB(0xe3e5e8), 8);
        }
    }
    if (d->phase == CC_QRL_EXPIRED || d->phase == CC_QRL_CANCELLED || d->phase == CC_QRL_FAILED || d->phase == CC_QRL_SIGNING_IN ||
        d->phase == CC_QRL_DONE) {
        /* .dl-qr-exp：白 88% 遮罩 + 主色圆形刷新图标 */
        cui_draw_rect(ui, b, CUI_CORNERS(20), CUI_RGBA(0xffffffe0));
        float cx = b.x + QR_BOX / 2, cy = b.y + QR_BOX / 2 - 16;
        bool busy = d->phase == CC_QRL_SIGNING_IN || d->phase == CC_QRL_DONE;
        cui_draw_circle(ui, V2(cx, cy), 28, busy ? P.success : d->hovered ? cui_alpha(P.accent, 0.85f) : P.accent);
        icon_c(ui, busy ? "check" : "dpRefresh", RECT(cx - 28, cy - 28, 56, 56), 28, CUI_RGB(0xffffff));
        const char *t = busy ? TR(qrSigningIn) : d->phase == CC_QRL_EXPIRED ? TR(qrExpired) : d->phase == CC_QRL_CANCELLED ? TR(qrCancelled) : TR(qrRefresh);
        float tw = text_w(ui, F_SEMI, 14, t, -1);
        if (tw > QR_BOX - 24) tw = QR_BOX - 24;
        draw_line_ell(ui, F_SEMI, 14, cx - tw / 2, cy + 40, 20, CUI_RGB(0x111111), t, QR_BOX - 24);
    }
}

static const char *qr_status_text(const router *r, char *buf, size_t cap) {
    const cc_qr_login_status *q = &r->qr;
    switch (q->phase) {
    case CC_QRL_IDLE:
    case CC_QRL_CREATING: return TR(qrCreating);
    case CC_QRL_WAITING: {
        int s = (int)(q->expires_in_ms / 1000);
        if (s < 0) s = 0;
        snprintf(buf, cap, "%d:%02d", s / 60, s % 60);
        return buf;
    }
    case CC_QRL_SIGNING_IN: return TR(qrSigningIn);
    case CC_QRL_DONE: return TR(qrDone);
    case CC_QRL_CANCELLED: return TR(qrCancelled);
    case CC_QRL_EXPIRED: return TR(qrExpired);
    case CC_QRL_FAILED:
        switch (q->fail) {
        case CC_FAIL_OFFLINE: return TR(qrFailureNetwork);
        case CC_FAIL_TIMEOUT: return TR(qrFailureTimeout);
        case CC_FAIL_SERVER: return TR(qrFailureServer);
        case CC_FAIL_FORBIDDEN:
        case CC_FAIL_UNAUTHORIZED: return TR(qrFailureRejected);
        default: return TR(qrFailureUnknown);
        }
    }
    return "";
}

static void page_qr(cui_ctx *ui) {
    router *r = g_ui.rt;
    CENTER_BEGIN(ui)
    cui_row(ui, .gap = 64, .align = CUI_ALIGN_CENTER) {
        cui_column(ui, .width = CUI_PX(QR_BOX), .gap = 14, .align = CUI_ALIGN_CENTER) {
            qr_data *d = FRAME_NEW(ui, qr_data);
            static bool qr_hover;
            d->mods = r->qr_modules;
            d->n = r->qr_size;
            d->phase = r->qr_active || r->qr_start_failed ? r->qr.phase : CC_QRL_CREATING;
            d->hovered = qr_hover;
            cui_canvas_result res = cui_canvas(ui, "qr", CUI_PX(QR_BOX), CUI_PX(QR_BOX), paint_qr, d, 0);
            qr_hover = res.hovered;
            bool stale = d->phase == CC_QRL_EXPIRED || d->phase == CC_QRL_CANCELLED || d->phase == CC_QRL_FAILED;
            if (stale && res.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
            if (stale && res.clicked) router_qr_retry(r);
            char buf[32];
            cui_text_ex(ui, qr_status_text(r, buf, sizeof buf),
                        &(cui_text_opts){ .size = 12, .color = r->qr.phase == CC_QRL_FAILED ? P.danger : P.text3, .align = CUI_TEXT_CENTER,
                                          .width = CUI_FILL });
        }
        cui_column(ui, .width = CUI_PX(360), .gap = 0) {
            text_l(ui, TR(qrTitle), F_SEMI, 24, P.text);
            cui_gap(ui, 18);
            auth_banners(ui);
            text_l(ui, TR(qrWaitingHint), F_REG, 15, P.text2);
            cui_gap(ui, 26);
            if (r->qr.phase == CC_QRL_FAILED || r->qr.phase == CC_QRL_EXPIRED || r->qr.phase == CC_QRL_CANCELLED) {
                if (ui_button(ui, "qr-refresh", r->qr.phase == CC_QRL_FAILED ? TR(qrRetry) : TR(qrRefresh), "dpRefresh", UI_BTN_PRIMARY,
                              CUI_FILL, false))
                    router_qr_retry(r);
                cui_gap(ui, 10);
            }
            if (ui_button(ui, "to-password", TR(qrBackToPassword), "user", UI_BTN_SOFT, CUI_FILL, false)) router_go(r, RT_LOGIN);
            cui_gap(ui, 16);
            cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .align = CUI_ALIGN_CENTER) {
                cui_text_ex(ui, TR(authNoAccount), &(cui_text_opts){ .size = 13, .color = P.text2, .nowrap = true });
                if (ui_button(ui, "to-register", TR(authRegisterAction), NULL, UI_BTN_TEXT, CUI_FIT, false)) router_go(r, RT_REGISTER);
            }
        }
    }
    cui_gap(ui, 28);
    char foot[256];
    snprintf(foot, sizeof foot, "%s%s", TR(authAgreementPrefix), TR(authAgreement));
    cui_text_ex(ui, foot, &(cui_text_opts){ .size = 12, .color = P.text3, .align = CUI_TEXT_CENTER, .width = CUI_FILL });
    CENTER_END()
}

/* ------------------------------------------------------------------ 入口 */

void page_auth(cui_ctx *ui) {
    router *r = g_ui.rt;
    take_results();
    if (r->terms_prompt && !overlay_is_open()) {
        r->terms_prompt = false;
        overlay_dialog(TAG_TERMS, &(ov_dialog){ .title = TR(v4SysAuthTermsTitle), .body = TR(v4SysAuthTermsBody),
                                                .ok = TR(v4SysAuthTermsAgree), .cancel = TR(v4SysAuthTermsBack), .icon = "info" });
    }
    /* 每次换页在新的 id 作用域下构建：输入框、滚动等状态从头开始，首个要填的框自动取得焦点（见 autofocus） */
    char scope[32];
    auth_page_scope(r, scope, sizeof scope);
    cui_push_id(ui, scope);
    switch (r->route) {
    case RT_REGISTER: page_register(ui); break;
    case RT_QR: page_qr(ui); break;
    default: page_login(ui); break;
    }
    cui_pop_id(ui);
}

void auth_page_scope(const router *r, char *out, size_t cap) { snprintf(out, cap, "auth-%llu", (unsigned long long)r->route_gen); }
