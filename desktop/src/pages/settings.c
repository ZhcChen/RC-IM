/* 设置弹窗框架与首页（022 T050 本机部分）。设计稿 ui-v4/desktop/pages.js settingsHome / mHead(back)：
 * 首页 = 资料卡 + 分组行（资料、账号、通知与声音、隐私与安全、数据与存储、外观、聊天设置、设备、语言 | 代理设置、网络诊断、
 * 帮助与反馈、关于、退出登录），子页标题栏带返回按钮（Esc 也是返回），关闭按钮与点遮罩关闭整个设置。
 * 依赖服务端的页由 page_settings_register 登记（另外的代理实现），没登记的入口不显示。
 * 与设计稿的差异（证据里登记）：分组栏“设置”仍打开应用菜单（菜单第一项“设置”），保留菜单里的收藏、主题快捷切换；
 * “网络诊断”沿用已有的诊断弹窗（打开时设置弹窗让位，关掉后回到原来的子页）；“聊天分组”“自动翻译”不在本轮范围。
 * 只在界面线程使用。 */
#include "settings_internal.h"
#include "bridge_account.h"
#include "bridge_usersettings.h"
#include "bridge_settings.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/controls.h"
#include "ui/geom.h"
#include "ui/icon.h"
#include "ui/overlay.h"
#include "ui/text.h"
#include "ui/widgets.h"
#include "platform/platform.h"

#include <stdio.h>
#include <string.h>

#define SET_W 420.0f
#define STACK_MAX 8

static int stack[STACK_MAX];
static int depth;   /* 0 = 没打开 */
static struct { int title; settings_build_fn build; } reg[SET_PAGE_COUNT];

/* ------------------------------------------------------------------ 平台能力 */
static bool def_pick(const char *title, char *out, size_t cap) { return plat_folder_pick(NULL, title, out, cap); }
static bool def_save(const char *name, char *out, size_t cap) {
    plat_file_dialog d = { .title = TR(meLogExportTitle), .filter_name = "Zip", .filter = "zip", .default_name = name };
    return plat_file_save(NULL, &d, out, cap);
}
static bool def_pick_image(const char *title, char *out, size_t cap) {
    plat_file_dialog d = { .title = title, .filter_name = "Image", .filter = "jpg;jpeg;png;gif;webp;heic;heif;bmp;tif;tiff" };
    bool ok = plat_file_open(NULL, &d, out, cap);
    if (!ok) cc_log(CC_LOG_INFO, "settings", "image picker closed without selection");
    return ok;
}
static bool def_crop_avatar(const char *src, double cx, double cy, double side, char *out, size_t cap) {
    char dir[900];
    if (!plat_data_dir(dir, sizeof dir)) {
        cc_log(CC_LOG_WARN, "settings", "avatar crop: plat_data_dir failed");
        return false;
    }
    if (!plat_mkdirs(dir)) {
        cc_log(CC_LOG_WARN, "settings", "avatar crop: plat_mkdirs failed");
        return false;
    }
    snprintf(out, cap, "%s/avatar-crop.jpg", dir);
    int rc = cc_image_crop_square(src, cx, cy, side, 1024, out);
    if (rc == 0) return true;
    cc_log(CC_LOG_WARN, "settings", "avatar crop failed rc=%d src=%s", rc, src ? src : "");
    plat_remove_file(out);   /* 失败也可能留下半个文件 */
    return false;
}
static const settings_ops DEF_OPS = { def_pick, def_save, plat_reveal_file, plat_launch_installer, cc_log_export_zip, NULL, def_pick_image, def_crop_avatar };
static const settings_ops *ops = &DEF_OPS;
void page_settings_set_ops(const settings_ops *o) { ops = o ? o : &DEF_OPS; }
const settings_ops *set_ops(void) { return ops; }
const char *set_platform(void) { return ops->platform ? ops->platform : bset_platform(); }
const char *page_settings_platform(void) { return set_platform(); }

/* ------------------------------------------------------------------ 调试矩形（无头场景） */
static struct { char name[64]; cui_rect r; } dbg[96];
static int ndbg;
void set_dbg_put(const char *name, cui_rect r) {
    if (ndbg >= (int)(sizeof dbg / sizeof dbg[0])) return;
    snprintf(dbg[ndbg].name, sizeof dbg[0].name, "%s", name);
    dbg[ndbg++].r = r;
}
bool settings_debug_rect(const char *name, cui_rect *out) {
    for (int i = 0; i < ndbg; i++)
        if (!strcmp(dbg[i].name, name)) {
            if (out) *out = dbg[i].r;
            return true;
        }
    return false;
}

/* ------------------------------------------------------------------ 导航 */
void page_settings_register(int page, int title, settings_build_fn build) {
    if (page < SET_PROFILE || page >= SET_PAGE_COUNT) return;   /* 本机页不可替换 */
    reg[page].title = title;
    reg[page].build = build;
}
bool page_settings_registered(int page) { return page >= SET_PROFILE && page < SET_PAGE_COUNT && reg[page].build; }

static bool page_ok(int page) {
    if (page <= SET_NONE || page >= SET_PAGE_COUNT) return false;
    if (page == SET_SUBSCRIPTION) return set_sub_ok();   /* 023：订阅与兑换，来源支持才有入口 */
    if (set_acct_page(page)) return set_acct_ok() || (page != SET_AGREEMENT && reg[page].build);   /* 账号页（settings_account.c）；没有来源时仍可用登记的入口位 */
    if (page == SET_TRANSLATE) return set_server_ok() && bridge_us_feature(g_ui.b, CC_FEAT_AUTO_TRANSLATE_SETTINGS);   /* 权益未开通：隐藏入口 */
    switch (page) {   /* 服务端用户设置的内置页（022 T050）：明确列出，不按枚举区间判断（追加枚举不会误伤或漏掉） */
    case SET_PRIVACY_POLICY: case SET_PRIVACY_EXC: case SET_PRIVACY_PICK: return set_server_ok();
    default: break;
    }
    if (page == SET_PRIVACY) return set_server_ok();
    if (page >= SET_PROFILE) return page != SET_NOTIFY_SERVER && reg[page].build;   /* 服务端通知只嵌在“通知与声音”里 */
    if (page == SET_LANGUAGE) return app_lang_switchable();
    return true;
}
static void enter(int page) {
    stack[depth++] = page;
    set_pages_enter(page);
    set_server_enter(page);
    set_acct_enter(page);
    set_sub_enter(page);
}
void page_settings_open(int page) {
    settings_storage_register();   /* 022 T050：存储与自动下载页 */
    if (!page_ok(page)) page = SET_HOME;
    depth = 0;
    enter(SET_HOME);
    if (page != SET_HOME) enter(page);
}
void page_settings_push(int page) {
    if (!depth || !page_ok(page) || page == SET_HOME) return;
    if (depth >= STACK_MAX) depth = STACK_MAX - 1;   /* 满了：替换最上层（不会发生：本机页最多两级） */
    enter(page);
}
void page_settings_back(void) {
    if (depth > 0) depth--;
    if (depth > 0) set_pages_enter(stack[depth - 1]);   /* 回到的页重新取草稿（偏好可能被别处改过） */
}
void page_settings_close(void) { depth = 0; }
int page_settings_page(void) { return depth ? stack[depth - 1] : SET_NONE; }
void page_settings_reset(void) {
    depth = 0;
    ndbg = 0;
    set_pages_reset();
    set_server_reset();
    set_acct_reset();
    set_sub_reset();
}
void page_settings_set_text(const char *proxy, const char *log_days) { set_pages_text(proxy, log_days); }
void page_settings_debug_errors(bool *proxy, bool *log_days) { set_pages_errors(proxy, log_days); }

/* ------------------------------------------------------------------ 行、分节、提示 */
typedef struct {
    char label[160], sub[320], value[96];
    const char *icon;
    bool danger, accent, disabled, chevron, hovered;
} row_paint;
static void paint_row(cui_ctx *ui, cui_rect r, void *user) {
    const row_paint *d = user;
    if (d->hovered && !d->disabled) cui_draw_rect(ui, r, CUI_CORNERS(0), P.bg_hover);
    float a = d->disabled ? 0.5f : 1.0f;
    cui_color tc = d->danger ? P.danger : d->accent ? P.accent : P.text;
    float x = r.x + 22;
    if (d->icon) {
        cui_color ic = d->danger ? P.danger : d->accent ? P.accent : P.icon;
        icon_c(ui, d->icon, RECT(x, r.y + (r.h - 24) / 2, 24, 24), 24, cui_alpha(ic, a));
        x += 24 + 22;
    }
    float right = r.x + r.w - 22;
    if (d->chevron) {
        icon_c(ui, "next", RECT(right - 18, r.y + (r.h - 18) / 2, 18, 18), 18, cui_alpha(P.text3, a));
        right -= 18 + 8;
    }
    if (d->value[0]) {
        float vw = MIN(text_w(ui, F_REG, 13, d->value, -1), (right - x) * 0.5f);
        draw_line_ell(ui, F_REG, 13, right - vw, r.y + (r.h - 18) / 2, 18, cui_alpha(P.accent, a), d->value, vw);
        right -= vw + 12;
    }
    if (d->sub[0]) {
        draw_line_ell(ui, F_REG, 15, x, r.y + 10, 20, cui_alpha(tc, a), d->label, right - x);
        draw_line_ell(ui, F_REG, 13, x, r.y + 31, 18, cui_alpha(P.text2, a), d->sub, right - x);
    } else draw_line_ell(ui, F_REG, 15, x, r.y + (r.h - 20) / 2, 20, cui_alpha(tc, a), d->label, right - x);
}
bool set_row(cui_ctx *ui, const char *id, const set_row_opts *o) {
    row_paint d;
    memset(&d, 0, sizeof d);
    snprintf(d.label, sizeof d.label, "%s", o->label ? o->label : "");
    snprintf(d.sub, sizeof d.sub, "%s", o->sub ? o->sub : "");
    snprintf(d.value, sizeof d.value, "%s", o->value ? o->value : "");
    d.icon = o->icon;
    d.danger = o->danger;
    d.accent = o->accent;
    d.disabled = o->disabled;
    d.chevron = o->chevron;
    cui_rect prev = cui_get_rect(ui, cui_make_id(ui, id));
    d.hovered = prev.w > 0 && in_rect(cui_mouse_pos(ui), prev);
    cui_canvas_result r = cui_canvas(ui, id, CUI_FILL, CUI_PX(d.sub[0] ? 60 : 48), paint_row, &d, sizeof d);
    set_dbg_put(id, r.rect);
    return r.clicked && !o->disabled;
}
void set_sec(cui_ctx *ui, const char *t) {
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 12, .pad_bottom = 6) {
        cui_text_ex(ui, t, &(cui_text_opts){ .font = F_SEMI, .size = 13, .color = P.accent, .width = CUI_FILL });
    }
}
void set_hint(cui_ctx *ui, const char *t) {
    cui_column(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 4, .pad_bottom = 6) {   /* 列：文字按内容宽换行 */
        cui_text_ex(ui, t, &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2, .width = CUI_PX(SET_W - 44), .line_height = 1.45f });
    }
}
void set_gap(cui_ctx *ui) { cui_box(ui, .width = CUI_FILL, .height = CUI_PX(8), .bg = P.bg2) {} }
bool set_btn(cui_ctx *ui, const char *id, const char *label, const char *icon, int kind, bool disabled) {
    char bid[80];
    snprintf(bid, sizeof bid, "%s-box", id);
    bool r = false;
    cui_box(ui, .id = bid) { r = ui_button(ui, id, label, icon, (ui_btn_kind)kind, CUI_FIT, disabled); }
    set_dbg_put(id, cui_get_rect(ui, cui_make_id(ui, bid)));   /* 按钮外框（上一帧布局） */
    return r;
}

/* ------------------------------------------------------------------ 首页 */
typedef struct {
    char name[160], sub[160];
    int av;
    vm_avsrc avs;
    bool hovered, link;
} me_paint;
static void paint_me(cui_ctx *ui, cui_rect r, void *user) {
    const me_paint *d = user;
    if (d->hovered && d->link) cui_draw_rect(ui, r, CUI_CORNERS(0), P.bg_hover);
    float s = 64, x = r.x + 22, y = r.y + 6;
    draw_avatar_src(ui, x, y, s, d->name, d->av, false, false, P.bg, &d->avs);
    float tx = x + s + 18, tw = r.x + r.w - 22 - tx;
    draw_line_ell(ui, F_SEMI, 19, tx, y + (d->sub[0] ? 8 : 20), 26, P.text, d->name, tw);
    if (d->sub[0]) draw_line_ell(ui, F_REG, 13, tx, y + 36, 18, P.text2, d->sub, tw);
}
static void build_home(cui_ctx *ui) {
    router *r = g_ui.rt;
    if (set_acct_ok() && bridge_acct_me(g_ui.b)->state == VM_LOAD_NONE) bridge_acct_me_load(g_ui.b);
    const vm_me *vm = bridge_acct_me(g_ui.b);
    me_paint me;
    memset(&me, 0, sizeof me);
    snprintf(me.name, sizeof me.name, "%s", r->self_name[0] ? r->self_name : r->account);
    if (r->account[0] && strcmp(r->account, me.name) != 0) snprintf(me.sub, sizeof me.sub, "%s", r->account);
    me.av = 1;
    me.avs = vm->avs;
    me.link = page_ok(SET_PROFILE);
    cui_rect pm = cui_get_rect(ui, cui_make_id(ui, "me"));
    me.hovered = pm.w > 0 && in_rect(cui_mouse_pos(ui), pm);
    cui_canvas_result mr = cui_canvas(ui, "me", CUI_FILL, CUI_PX(86), paint_me, &me, sizeof me);
    set_dbg_put("me", mr.rect);
    if (mr.clicked && me.link) page_settings_push(SET_PROFILE);
    set_gap(ui);
    /* 设计稿顺序；入口位只在登记后显示 */
    static const struct { int page; const char *icon; int title; } ROWS[] = {
        { SET_PROFILE, "user", I18N_meNavProfile },       { SET_ACCOUNT, "dpKey", I18N_v4SetAccount },
        { SET_SUBSCRIPTION, "star", I18N_v4SubTitle },
        { SET_NOTIFY, "bell", I18N_v4SetNotifications },  { SET_PRIVACY, "lock", I18N_v4SetPrivacy },
        { SET_DATA, "data", I18N_v4SetData },             { SET_APPEARANCE, "palette", I18N_v4SetAppearance },
        { SET_CHAT, "chats", I18N_v4SetChat },            { SET_TRANSLATE, "translate", I18N_v4AutoTranslateTitle },            { SET_DEVICES, "devices", I18N_meNavDevices },
        { SET_LANGUAGE, "globe", I18N_mePrefLanguage },
    };
    char id[32];
    for (size_t i = 0; i < sizeof ROWS / sizeof ROWS[0]; i++) {
        int p = ROWS[i].page;
        if (!page_ok(p)) continue;
        const char *val = p == SET_APPEARANCE ? set_theme_value() : p == SET_LANGUAGE ? set_lang_value() : NULL;
        snprintf(id, sizeof id, "row:%d", p);
        if (set_row(ui, id, &(set_row_opts){ .icon = ROWS[i].icon, .label = ui_tr((ui_msg_id)ROWS[i].title), .value = val }))
            page_settings_push(p);
    }
    set_gap(ui);
    if (set_row(ui, "row:proxy", &(set_row_opts){ .icon = "link", .label = TR(netProxyTitle) })) page_settings_push(SET_PROXY);
    if (set_row(ui, "row:netdiag", &(set_row_opts){ .icon = "dpNet", .label = TR(netDiagTitle) })) router_diag_open(r, true);
    if (page_ok(SET_FEEDBACK) && set_row(ui, "row:feedback", &(set_row_opts){ .icon = "help", .label = TR(meNavFeedback) }))
        page_settings_push(SET_FEEDBACK);
    if (page_ok(SET_AGREEMENT) && set_row(ui, "row:agreement", &(set_row_opts){ .icon = "dpDoc", .label = TR(usAgreementTitle) })) page_settings_push(SET_AGREEMENT);
    char ver[64];
    snprintf(ver, sizeof ver, "v%s", g_ui.app_version ? g_ui.app_version : "");
    if (set_row(ui, "row:about", &(set_row_opts){ .icon = "info", .label = TR(v4SetAbout), .value = ver })) page_settings_push(SET_ABOUT);
    if (!r->demo && set_row(ui, "row:logout", &(set_row_opts){ .icon = "logout", .label = TR(sessionLogout), .danger = true }))
        overlay_dialog(TAG_LOGOUT_CONFIRM, &(ov_dialog){ .title = TR(v4SetLogoutTitle), .body = TR(v4SetLogoutBody),
                                                         .ok = TR(sessionLogout), .icon = "logout", .danger = true });
    cui_gap(ui, 12);
}

static const char *title_of(int page) {
    switch (page) {
    case SET_HOME: return TR(navSettings);
    case SET_APPEARANCE: return TR(v4SetAppearance);
    case SET_CHAT: return TR(v4SetChat);
    case SET_LANGUAGE: return TR(mePrefLanguage);
    case SET_NOTIFY: return TR(v4SetNotifications);
    case SET_DATA: return TR(v4SetData);
    case SET_PROXY: return TR(netProxyTitle);
    case SET_ABOUT: return TR(v4SetAbout);
    case SET_SUBSCRIPTION: return set_sub_title();
    case SET_LOGS: return TR(meLogExportTitle);
    case SET_PRIVACY: case SET_TRANSLATE: case SET_PRIVACY_POLICY: case SET_PRIVACY_EXC: case SET_PRIVACY_PICK: return set_server_title(page);
    case SET_PROFILE: case SET_ACCOUNT: case SET_PASSWORD: case SET_HISTORY: case SET_DEACTIVATE: case SET_DEVICES: case SET_FEEDBACK: case SET_AGREEMENT:
        if (set_acct_ok()) return set_acct_title(page);
        /* fallthrough */
    default: return page >= SET_PROFILE && page < SET_PAGE_COUNT && reg[page].build ? ui_tr((ui_msg_id)reg[page].title) : "";
    }
}

void page_settings(cui_ctx *ui) {
    ndbg = 0;
    set_acct_gc(ui);
    if (!depth) return;
    router *r = g_ui.rt;
    if (r->diag_open) return;   /* 网络诊断弹窗在上面：让位，关掉后回到原来的页 */
    set_server_poll();
    set_acct_poll();
    int page = stack[depth - 1];
    if (!page_ok(page)) {   /* 入口位被取消登记、或语言切换不可用：回上一级 */
        page_settings_back();
        return;
    }
    bool open = true, back = false;
    char mid[24];
    snprintf(mid, sizeof mid, "settings-%d", page);   /* 每页一个作用域：切页后滚动与控件状态不串 */
    if (!overlay_modal_begin_ex(ui, mid, title_of(page), SET_W, &open, false, depth > 1 ? &back : NULL)) {
        if (!open) page_settings_close();
        return;
    }
    float vh = cui_viewport_size(ui).y;
    float h = MIN(640.0f, vh * 0.92f - 56);
    cui_scroll(ui, .id = "body", .width = CUI_FILL, .height = CUI_PX(h)) cui_column(ui, .width = CUI_FILL) {
        switch (page) {
        case SET_HOME: build_home(ui); break;
        case SET_APPEARANCE: set_build_appearance(ui); break;
        case SET_CHAT: set_build_chat(ui); break;
        case SET_LANGUAGE: set_build_language(ui); break;
        case SET_NOTIFY: set_build_notify(ui, set_server_ok() ? set_build_notify_server : NULL); break;
        case SET_PRIVACY: set_build_privacy(ui); break;
        case SET_TRANSLATE: set_build_translate(ui); break;
        case SET_PRIVACY_POLICY: set_build_policy(ui); break;
        case SET_PRIVACY_EXC: set_build_privacy_exc(ui); break;
        case SET_PRIVACY_PICK: set_build_privacy_pick(ui); break;
        case SET_DATA: set_build_data(ui); break;
        case SET_PROXY: set_build_proxy(ui); break;
        case SET_ABOUT: set_build_about(ui); break;
        case SET_SUBSCRIPTION: set_build_subscription(ui); break;
        case SET_LOGS: set_build_logs(ui); break;
        case SET_PROFILE: case SET_ACCOUNT: case SET_PASSWORD: case SET_HISTORY: case SET_DEACTIVATE: case SET_DEVICES: case SET_FEEDBACK: case SET_AGREEMENT:
            if (!set_acct_ok()) { reg[page].build(ui); break; }
            switch (page) {
            case SET_PROFILE: set_build_profile(ui); break;
            case SET_ACCOUNT: set_build_account(ui); break;
            case SET_PASSWORD: set_build_password(ui); break;
            case SET_HISTORY: set_build_history(ui); break;
            case SET_DEACTIVATE: set_build_deactivate(ui); break;
            case SET_DEVICES: set_build_devices(ui); break;
            case SET_FEEDBACK: set_build_feedback(ui); break;
            default: set_build_agreement(ui); break;
            }
            break;
        default: reg[page].build(ui); break;
        }
    }
    overlay_modal_end(ui);
    if (!open) page_settings_close();
    else if (back && depth > 0 && stack[depth - 1] == page) page_settings_back();
}

/* ------------------------------------------------------------------ 安装更新（关于页与强制升级页共用；022 T053） */
void page_settings_install_update(const char *path) {
    int act = bset_install_action(set_platform(), path);
    if (act == BSET_INSTALL_REVEAL) {
        if (!ops->reveal || !ops->reveal(path)) overlay_toast(TR(updateFailInstall), 0);
    } else if (act == BSET_INSTALL_RUN) {
        if (ops->launch_installer && ops->launch_installer(path)) {
            cc_log(CC_LOG_INFO, "update", "installer launched, quitting");
            overlay_toast(TR(updateInstalling), 0);
            g_ui.rt->quit = true;   /* 安装程序 /CLOSEAPPLICATIONS 等本进程退出后替换文件，装完 /RELAUNCH=1 重新打开 */
        } else {
            cc_log(CC_LOG_WARN, "update", "installer launch failed");
            overlay_toast(TR(updateFailInstall), 0);
        }
    } else overlay_toast(TR(updateFailUnsupported), 0);
}
