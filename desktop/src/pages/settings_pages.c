/* 设置的本机子页（022 T050 本机部分、T053）：外观、聊天设置、语言、通知与声音（本机部分）、数据与存储、代理设置、关于、诊断日志。
 * 设计稿 ui-v4/desktop/pages.js SUB.appearance / chat / language / notifications / data / network（代理部分）/ about。
 * 改动经 router_set_prefs / router_set_* 写回核心偏好（失败撤回并提示“保存失败，已恢复原设置”）；更新经 router 与后端
 * update_*；文件夹 / 保存对话框、在访达中显示、启动安装程序与导出日志经 settings_ops（无头场景换替身）。
 * 与设计稿的差异（证据里登记）：字号为核心的四档（13/15/17/19）分段而不是 12–20 滑杆，没有预览气泡与聊天背景；
 * 语言改了立即生效（不提示重启）；数据与存储只有文件保存位置（核心没有媒体缓存统计与清除接口，缓存卡片不显示）；
 * 代理只支持 HTTP（核心 netProxyNote），没有 SOCKS5。 */
#include "settings_internal.h"
#include "bridge_settings.h"
#include "desktop_shell.h"
#include "platform/platform.h"
#include "platform/platform_shell.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "theme/v4_tokens.h"
#include "ui/controls.h"
#include "ui/geom.h"
#include "ui/icon.h"
#include "ui/overlay.h"
#include "ui/text.h"
#include "ui/widgets.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define FRAME_NEW(ui, T) ((T *)cui_frame_alloc((ui), sizeof(T)))

/* ------------------------------------------------------------------ 草稿 */
static int px_mode = -1;          /* 代理：单选下标（0 自动 1 直连 2 手动），-1 未初始化 */
static char px_text[300];         /* “主机:端口” */
static bool px_err;
static char log_days[8];
static bool log_err;

static const int PX_MODES[3] = { CC_PROXY_MODE_AUTO, CC_PROXY_MODE_DIRECT, CC_PROXY_MODE_MANUAL };

void set_pages_enter(int page) {
    const cc_app_prefs *p = &g_ui.rt->prefs;
    if (page == SET_PROXY) {
        px_mode = 0;
        for (int i = 0; i < 3; i++)
            if (PX_MODES[i] == p->proxy_mode) px_mode = i;
        bset_proxy_format(p, px_text, sizeof px_text);
        px_err = false;
    } else if (page == SET_NOTIFY) {
        plat_notify_refresh_auth();   /* 用户可能刚在系统设置里改了开关：重新取授权状态 */
    } else if (page == SET_LOGS) {
        snprintf(log_days, sizeof log_days, "%d", BSET_LOG_DAYS_DEFAULT);
        log_err = false;
    }
}
void set_pages_reset(void) {
    px_mode = -1;
    px_text[0] = log_days[0] = 0;
    px_err = log_err = false;
}
void set_pages_errors(bool *proxy, bool *days) {
    if (proxy) *proxy = px_err;
    if (days) *days = log_err;
}
void set_pages_text(const char *proxy, const char *days) {
    if (proxy) snprintf(px_text, sizeof px_text, "%s", proxy);
    if (days) snprintf(log_days, sizeof log_days, "%s", days);
}

static bool save(const cc_app_prefs *p) { return router_set_prefs(g_ui.rt, p, false) == 0; }

const char *set_theme_value(void) {
    switch (g_ui.rt->prefs.theme) {
    case CC_THEME_LIGHT: return TR(mePrefThemeLight);
    case CC_THEME_DARK: return TR(mePrefThemeDark);
    default: return TR(mePrefThemeSystem);
    }
}
const char *set_lang_value(void) {
    const char *cur = g_ui.rt->prefs.language;
    if (!cur[0]) return TR(mePrefLanguageSystem);
    for (int l = 0; l < UI_LANG_COUNT; l++)
        if (!strcmp(app_lang_tag(1 + l), cur)) return ui_lang_native_name((ui_lang)l);
    return cur;
}

/* ------------------------------------------------------------------ 外观 */
typedef struct {
    int kind;   /* CC_THEME_* */
    bool on, hovered;
    char label[64];
    cui_color accent;
} theme_card;
static void paint_theme_card(cui_ctx *ui, cui_rect r, void *user) {
    const theme_card *d = user;
    cui_rect pv = RECT(r.x, r.y, r.w, 74);
    cui_color light = CUI_RGB(0xf4f4f5), dark = CUI_RGB(0x181818);
    cui_color border = d->on ? d->accent : d->hovered ? P.badge_muted : P.sep;
    cui_draw_rect(ui, pv, CUI_CORNERS(10), border);
    cui_rect in = RECT(pv.x + 2, pv.y + 2, pv.w - 4, pv.h - 4);
    if (d->kind == CC_THEME_SYSTEM) {
        cui_draw_rect(ui, in, CUI_CORNERS(8), dark);
        cui_draw_rect(ui, RECT(in.x, in.y, in.w / 2, in.h), (cui_corners){ 8, 0, 0, 8 }, light);
    } else cui_draw_rect(ui, in, CUI_CORNERS(8), d->kind == CC_THEME_DARK ? dark : light);
    cui_color bar = d->kind == CC_THEME_DARK ? CUI_RGB(0x2b2b2b) : CUI_RGB(0xffffff);
    float bx = in.x + 8, bw = in.w - 16;
    cui_draw_rect(ui, RECT(bx, in.y + 8, bw * 0.70f, 12), CUI_CORNERS(6), bar);
    cui_draw_rect(ui, RECT(bx + bw * 0.40f, in.y + 26, bw * 0.60f, 12), CUI_CORNERS(6), d->accent);
    cui_draw_rect(ui, RECT(bx, in.y + 44, bw * 0.45f, 12), CUI_CORNERS(6), d->kind == CC_THEME_SYSTEM ? CUI_RGB(0x2b2b2b) : bar);
    /* 标签行：单选圈 18 + 文字 13，居中 */
    float lw = text_w(ui, F_REG, 13, d->label, -1), tw = 18 + 8 + lw;
    float lx = r.x + (r.w - tw) / 2, ly = r.y + 74 + 8;
    cui_draw_circle(ui, V2(lx + 9, ly + 9), 9, d->on ? d->accent : P.badge_muted);
    cui_draw_circle(ui, V2(lx + 9, ly + 9), 7, P.bg);
    if (d->on) cui_draw_circle(ui, V2(lx + 9, ly + 9), 4.5f, d->accent);
    draw_str(ui, F_REG, 13, lx + 26, ly, 18, P.text, d->label, -1);
}
typedef struct {
    char label[64];
    cui_color dot, accent;
    bool on, hovered;
} swatch;
static void paint_swatch(cui_ctx *ui, cui_rect r, void *user) {
    const swatch *d = user;
    cui_draw_rect(ui, r, CUI_CORNERS(10), d->on ? d->accent : d->hovered ? P.badge_muted : P.sep);
    cui_draw_rect(ui, RECT(r.x + 2, r.y + 2, r.w - 4, r.h - 4), CUI_CORNERS(8), P.bg);
    cui_draw_circle(ui, V2(r.x + 14 + 11, r.y + r.h / 2), 11, d->dot);
    draw_line_ell(ui, F_MED, 13, r.x + 14 + 22 + 10, r.y + (r.h - 18) / 2, 18, d->on ? d->accent : P.text, d->label, r.w - 14 - 22 - 10 - 8);
}
static bool hovered_last(cui_ctx *ui, const char *id) {
    cui_rect pr = cui_get_rect(ui, cui_make_id(ui, id));
    return pr.w > 0 && in_rect(cui_mouse_pos(ui), pr);
}
static const ui_msg_id ACCENT_KEYS[V4_ACCENT_COUNT] = { I18N_v4AccentTelegram, I18N_v4AccentChatly, I18N_v4AccentViolet,
                                                         I18N_v4AccentPink, I18N_v4AccentOrange, I18N_v4AccentGreen,
                                                         I18N_v4AccentIndigo, I18N_v4AccentRose, I18N_v4AccentGraphite };

void set_build_appearance(cui_ctx *ui) {
    router *r = g_ui.rt;
    const cc_app_prefs *p = &r->prefs;
    set_sec(ui, TR(v4AppearanceTheme));
    static const int THEMES[3] = { CC_THEME_LIGHT, CC_THEME_DARK, CC_THEME_SYSTEM };
    const char *tl[3] = { TR(mePrefThemeLight), TR(mePrefThemeDark), TR(mePrefThemeSystem) };
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 4, .pad_bottom = 8, .gap = 10) {
        for (int i = 0; i < 3; i++) {
            char id[16];
            snprintf(id, sizeof id, "theme%d", i);
            theme_card d;
            memset(&d, 0, sizeof d);
            d.kind = THEMES[i];
            d.on = p->theme == THEMES[i];
            d.hovered = hovered_last(ui, id);
            d.accent = P.accent;
            snprintf(d.label, sizeof d.label, "%s", tl[i]);
            cui_canvas_result cr = cui_canvas(ui, id, CUI_FILL, CUI_PX(74 + 8 + 18), paint_theme_card, &d, sizeof d);
            set_dbg_put(id, cr.rect);
            if (cr.clicked && !d.on) router_set_theme(r, THEMES[i]);
        }
    }
    set_sec(ui, TR(v4AppearanceAccent));
    cui_column(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_top = 4, .pad_bottom = 10, .gap = 8) {
        for (int row = 0; row < 3; row++) {
            cui_row(ui, .width = CUI_FILL, .gap = 8) {
                for (int c = 0; c < 3; c++) {
                    int i = row * 3 + c;
                    char id[16];
                    snprintf(id, sizeof id, "accent%d", i);
                    swatch d;
                    memset(&d, 0, sizeof d);
                    snprintf(d.label, sizeof d.label, "%s", ui_tr(ACCENT_KEYS[i]));
                    d.dot = CUI_RGBA(v4_accents[i].theme[P.dark ? V4_THEME_DARK : V4_THEME_LIGHT].accent);
                    d.on = !strcmp(p->accent, v4_accents[i].id);
                    d.accent = P.accent;
                    d.hovered = hovered_last(ui, id);
                    cui_canvas_result cr = cui_canvas(ui, id, CUI_FILL, CUI_PX(44), paint_swatch, &d, sizeof d);
                    set_dbg_put(id, cr.rect);
                    if (cr.clicked && !d.on) router_set_accent(r, v4_accents[i].id);
                }
            }
        }
    }
    set_gap(ui);
    /* 字号：核心四档（13 / 15 / 17 / 19） */
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 12, .pad_bottom = 6) {
        cui_text_ex(ui, TR(v4AppearanceFontSize), &(cui_text_opts){ .font = F_SEMI, .size = 13, .color = P.accent, .width = CUI_FILL });
        char px[16];
        snprintf(px, sizeof px, "%d px", (int)bset_font_px(p->font_scale));
        cui_text_ex(ui, px, &(cui_text_opts){ .font = F_MED, .size = 13, .color = P.text2 });
    }
    const char *fl[4] = { TR(v4FontScaleSmall), TR(v4FontScaleStandard), TR(v4FontScaleLarge), TR(v4FontScaleExtraLarge) };
    int fs = p->font_scale < CC_FONT_SMALL || p->font_scale > CC_FONT_XLARGE ? CC_FONT_STANDARD : p->font_scale;
    cui_row(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 12) {
        if (ui_segmented(ui, "font", fl, 4, &fs, NULL, CUI_FILL)) {
            cc_app_prefs np = *p;
            np.font_scale = fs;
            save(&np);
        }
        set_dbg_put("font", cui_last_rect(ui));
    }
    set_hint(ui, TR(mePrefLocalNote));
}

/* ------------------------------------------------------------------ 聊天设置 */
void set_build_chat(cui_ctx *ui) {
    const cc_app_prefs *p = &g_ui.rt->prefs;
    set_sec(ui, TR(mePrefSendShortcut));
    const char *items[2] = { TR(mePrefSendShortcutEnter), TR(mePrefSendShortcutCtrlEnter) };
    int idx = p->send_key == CC_SEND_MOD_ENTER ? 1 : 0;
    cui_column(ui, .id = "send-box", .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
        if (ui_radio_group(ui, "send", items, 2, &idx, NULL)) {
            cc_app_prefs np = *p;
            np.send_key = idx ? CC_SEND_MOD_ENTER : CC_SEND_ENTER;
            save(&np);
        }
        set_dbg_put("send", cui_get_rect(ui, cui_make_id(ui, "send-box")));   /* 单选组整体（上一帧） */
    }
    set_hint(ui, TR(mePrefLocalNote));
    /* 大表情动画（022 T096）：本机偏好，关闭后大表情画静态图 */
    cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
        bool an = p->emoji_anim;
        if (ui_switch_row(ui, "emojianim", TR(v4SetEmojiAnim), &an, false)) {
            cc_app_prefs np = *p;
            np.emoji_anim = an;
            save(&np);
        }
        set_dbg_put("emojianim", cui_last_rect(ui));
    }
    set_hint(ui, TR(v4SetEmojiAnimHint));
}

/* ------------------------------------------------------------------ 语言 */
void set_build_language(cui_ctx *ui) {
    const char *items[UI_LANG_COUNT + 1];
    items[0] = TR(mePrefLanguageSystem);
    for (int l = 0; l < UI_LANG_COUNT; l++) items[1 + l] = ui_lang_native_name((ui_lang)l);
    const char *cur = g_ui.rt->prefs.language;
    int idx = 0;
    for (int l = 0; cur[0] && l < UI_LANG_COUNT; l++)
        if (!strcmp(app_lang_tag(1 + l), cur)) idx = 1 + l;
    set_sec(ui, TR(v4LangInterface));
    cui_column(ui, .id = "lang-box", .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
        if (ui_radio_group(ui, "lang", items, UI_LANG_COUNT + 1, &idx, NULL)) router_set_language(g_ui.rt, app_lang_tag(idx));
        set_dbg_put("lang", cui_get_rect(ui, cui_make_id(ui, "lang-box")));
    }
    set_hint(ui, TR(v4LangFooter));
}

/* ------------------------------------------------------------------ 通知与声音（本机部分） */
static bool resident_ok(void) {
    if (!strcmp(set_platform(), "macos")) return true;
    return !strcmp(set_platform(), "windows") && dsh_tray_ready();
}

/* 系统通知被关闭（授权状态 DENIED）时页顶的提示条：说明、“打开通知设置”按钮（对照 Android V4PermissionGuidePage） */
static void notify_denied_banner(cui_ctx *ui) {
    if (plat_notify_auth() != PLAT_NOTIFY_AUTH_DENIED) return;
    char body[512];
    TRF(body, v4SysPermBody, UI_ARG_STR("app", plat_app_display_name()));
    cui_column(ui, .id = "notif-denied", .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 10, .pad_bottom = 6, .gap = 6) {
        cui_text_ex(ui, TR(v4SysPermHeadline), &(cui_text_opts){ .font = F_SEMI, .size = 15, .color = P.danger, .width = CUI_FILL });
        cui_text_ex(ui, body, &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2, .width = CUI_FILL });
        cui_row(ui, .width = CUI_FILL, .pad_top = 4) {
            if (set_btn(ui, "notif-open-sys", TR(v4SysPermOpenSettings), "bell", UI_BTN_ACCENT, false) && plat_open_notify_settings() != PLAT_URL_OPENED)
                overlay_toast(TR(v4SysPermOpenFailed), 0);
        }
    }
    set_gap(ui);
}
void set_build_notify(cui_ctx *ui, settings_build_fn server_part) {
    notify_denied_banner(ui);
    if (server_part) {
        server_part(ui);
        set_gap(ui);
    }
    const cc_app_prefs *p = &g_ui.rt->prefs;
    set_sec(ui, TR(v4NotifDevice));
    cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
        bool on = p->notify;
        if (ui_switch_row(ui, "notify", TR(notifSettingTitle), &on, false)) {
            cc_app_prefs np = *p;
            np.notify = on;
            save(&np);
        }
        set_dbg_put("notify", cui_last_rect(ui));
        /* 关窗驻留：macOS 恒可用；Windows 只在托盘图标确实进了通知区域时（否则关窗后找不回窗口，T051b）；Linux 不显示 */
        if (resident_ok()) {
            bool res = p->resident;
            if (ui_switch_row(ui, "resident", TR(traySetting), &res, false)) {
                cc_app_prefs np = *p;
                np.resident = res;
                save(&np);
            }
            set_dbg_put("resident", cui_last_rect(ui));
        }
        /* 菜单栏图标（macOS，T051b）：默认开；关掉后靠 Dock 恢复窗口 */
        if (!strcmp(set_platform(), "macos")) {
            bool mb = p->menu_bar_icon;
            if (ui_switch_row(ui, "menubar", TR(v4SetMenuBarIcon), &mb, false)) {
                cc_app_prefs np = *p;
                np.menu_bar_icon = mb;
                save(&np);
            }
            set_dbg_put("menubar", cui_last_rect(ui));
        }
    }
    if (resident_ok()) set_hint(ui, TR(trayHint));
    set_hint(ui, TR(v4NotifDeviceFooter));
}

/* ------------------------------------------------------------------ 数据与存储 */
void set_build_data(cui_ctx *ui) {
    const cc_app_prefs *p = &g_ui.rt->prefs;
    set_sec(ui, TR(v4SetDownloads));
    bool custom = p->download_dir[0] != 0;
    if (set_row(ui, "row:dldir", &(set_row_opts){ .icon = "folder", .label = TR(mePrefDownloadDir),
                                                  .sub = custom ? p->download_dir : TR(mePrefDownloadDirSystem),
                                                  .value = TR(mePrefDownloadDirChoose) })) {
        char dir[4096];   /* 比偏好字段大：选到放不下的路径时能认出来并拒绝 */
        const settings_ops *o = set_ops();
        if (!o->pick_folder) overlay_toast(TR(mePrefDownloadDirFailed), 0);
        else if (o->pick_folder(TR(mePrefDownloadDir), dir, sizeof dir)) {
            if (strlen(dir) >= sizeof p->download_dir) overlay_toast(TR(v4SetSaveFailed), 0);   /* 放不下：不截断成别的目录 */
            else {
                cc_app_prefs np = *p;
                snprintf(np.download_dir, sizeof np.download_dir, "%s", dir);
                save(&np);
            }
        }
    }
    if (custom) {
        cui_row(ui, .width = CUI_FILL, .pad_left = 60, .pad_right = 22, .pad_bottom = 4) {
            if (set_btn(ui, "btn:dlreset", TR(mePrefDownloadDirSystem), NULL, UI_BTN_TEXT, false)) {
                cc_app_prefs np = *p;
                np.download_dir[0] = 0;
                save(&np);
            }
        }
    }
    set_hint(ui, TR(mePrefLocalNote));
    set_build_storage_links(ui);   /* 022 T050 */
}

/* ------------------------------------------------------------------ 代理设置 */
void set_build_proxy(cui_ctx *ui) {
    router *r = g_ui.rt;
    if (px_mode < 0) set_pages_enter(SET_PROXY);
    const char *items[3] = { TR(netProxyAuto), TR(netProxyDirect), TR(netProxyManual) };
    cui_gap(ui, 6);
    cui_column(ui, .id = "mode-box", .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
        if (ui_radio_group(ui, "mode", items, 3, &px_mode, NULL)) px_err = false;
        set_dbg_put("mode", cui_get_rect(ui, cui_make_id(ui, "mode-box")));
    }
    if (px_mode == 2) {
        cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 4, .pad_bottom = 4) {
            int f = ui_input(ui, "px-addr", px_text, sizeof px_text,
                             &(ui_input_opts){ .placeholder = TR(netProxyHint), .error = px_err ? TR(netProxyInvalid) : NULL });
            if (f & CUI_CHANGED) px_err = false;
            set_dbg_put("px-addr", cui_last_rect(ui));
        }
    }
    set_hint(ui, TR(netProxyNote));
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 6, .pad_bottom = 14, .justify = CUI_JUSTIFY_END) {
        if (set_btn(ui, "btn:pxsave", TR(netProxySave), NULL, UI_BTN_ACCENT, false)) {
            cc_app_prefs np = r->prefs;
            np.proxy_mode = PX_MODES[px_mode < 0 || px_mode > 2 ? 0 : px_mode];
            /* 手动：先拆“主机:端口”；主机合法性以核心为准（不合法时核心不改动，显示字段错误而不是“保存失败”）。
             * 存好后打开网络诊断（“保存并检测”）；落盘失败等其他错误已撤回并提示，不再检测 */
            if (np.proxy_mode == CC_PROXY_MODE_MANUAL && !bset_proxy_parse(px_text, np.proxy_host, sizeof np.proxy_host, &np.proxy_port))
                px_err = true;
            else {
                int rc = router_set_prefs(r, &np, true);
                if (rc == CC_ERR_INVALID) px_err = true;
                else if (rc == 0) router_diag_open(r, true);
            }
        }
    }
}

/* ------------------------------------------------------------------ 关于（检查、下载、取消、安装更新；022 T053） */
typedef struct { float frac; } prog_data;
static void paint_prog(cui_ctx *ui, cui_rect r, void *user) {
    const prog_data *d = user;
    cui_draw_rect(ui, r, CUI_CORNERS(r.h / 2), P.sep);
    if (d->frac < 0) return;
    float w = r.w * d->frac;
    if (w > 0) cui_draw_rect(ui, RECT(r.x, r.y, MAX(w, r.h), r.h), CUI_CORNERS(r.h / 2), P.accent);
}
static void paint_mark(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    float s = 72;
    cui_rect b = RECT(r.x + (r.w - s) / 2, r.y, s, s);
    cui_draw_rect_gradient(ui, b, CUI_CORNERS(s * 0.28f), cui_alpha(P.accent, 0.82f), P.accent);
    icon_c(ui, "send", b, 36, CUI_RGB(0xffffff));
}
typedef struct { const char *icon; cui_color col; } icon_paint;
static void paint_icon(cui_ctx *ui, cui_rect r, void *user) {
    const icon_paint *d = user;
    icon_c(ui, d->icon, r, 24, d->col);
}
static void upd_head(cui_ctx *ui, const char *icon, cui_color ic, const char *title, const char *tag) {
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        icon_paint ip = { icon, ic };
        cui_canvas(ui, "uh-ic", CUI_PX(24), CUI_PX(24), paint_icon, &ip, sizeof ip);
        cui_text_ex(ui, title, &(cui_text_opts){ .font = F_SEMI, .size = 15, .color = P.text, .width = CUI_FILL });
        if (tag && *tag) cui_text_ex(ui, tag, &(cui_text_opts){ .font = F_REG, .size = 12, .color = P.text2 });
    }
}
static void text_s(cui_ctx *ui, const char *t, cui_color c, bool center) {
    cui_text_ex(ui, t, &(cui_text_opts){ .font = F_REG, .size = 13, .color = c, .width = CUI_PX(420 - 40 - 32) /* 卡片内宽：长文案按它换行 */, .line_height = 1.45f,
                                          .align = center ? CUI_TEXT_CENTER : CUI_TEXT_LEFT });
}

void set_build_about(cui_ctx *ui) {
    router *r = g_ui.rt;
    cc_update_status st;
    memset(&st, 0, sizeof st);
    if (r->be.update_status) r->be.update_status(r->be.core, &st);
    bset_upd_view v = bset_update_view(&st, r->upd_check_req != 0, r->upd_last_result);
    const char *latest = st.has_release ? st.version : r->upd_version;
    char buf[512];
    cui_column(ui, .width = CUI_FILL, .pad_top = 10, .pad_bottom = 14, .gap = 6, .align = CUI_ALIGN_CENTER) {
        cui_canvas(ui, "mark", CUI_FILL, CUI_PX(72), paint_mark, NULL, 0);
        cui_gap(ui, 4);
        cui_text_ex(ui, "Chatly", &(cui_text_opts){ .font = F_SEMI, .size = 17, .color = P.text, .align = CUI_TEXT_CENTER, .width = CUI_FILL });
        TRF(buf, v4MenuVersion, UI_ARG_STR("version", g_ui.app_version ? g_ui.app_version : ""));
        text_s(ui, buf, P.text2, true);
    }
    bool can_update = r->be.update_status != NULL;
    if (can_update) cui_column(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20) {
        cui_column(ui, .id = "upd", .width = CUI_FILL, .pad = 16, .gap = 8, .radius = 12, .bg = P.dark ? CUI_RGB(0x2a2a2a) : P.bg2,
                   .align = v >= BSET_UPD_AVAILABLE ? CUI_ALIGN_START : CUI_ALIGN_CENTER) {
            char sz[32] = "";
            if (st.file_size) bset_format_bytes(st.file_size, sz, sizeof sz);
            switch (v) {
            case BSET_UPD_CHECKING: ui_loading(ui, "upd-load", TR(meAboutChecking), 22); break;
            case BSET_UPD_LATEST:
            case BSET_UPD_IDLE:
                if (v == BSET_UPD_LATEST) upd_head(ui, "dpCheckCircle", P.success, TR(meAboutUpToDate), NULL);
                if (set_btn(ui, "btn:check", TR(meAboutCheck), "dpRefresh", UI_BTN_TEXT, false)) router_update_check(r);
                break;
            case BSET_UPD_CHECK_FAILED:
                upd_head(ui, "alert", P.danger, TR(updateFailNetwork), NULL);
                if (set_btn(ui, "btn:check", TR(updateRetry), "dpRefresh", UI_BTN_TEXT, false)) router_update_check(r);
                break;
            case BSET_UPD_AVAILABLE:
            case BSET_UPD_DOWNLOADING:
            case BSET_UPD_READY:
            case BSET_UPD_FAILED: {
                if (v == BSET_UPD_READY) TRF(buf, updateReadyTitle, UI_ARG_STR("version", latest));
                else TRF(buf, updateAvailableTitle, UI_ARG_STR("version", latest));
                upd_head(ui, "dpDownload", P.accent, buf, sz);
                if (r->upd_notes[0] && (!r->upd_version[0] || !strcmp(r->upd_version, latest))) text_s(ui, r->upd_notes, P.text2, false);
                if (v == BSET_UPD_AVAILABLE) {
                    if (set_btn(ui, "btn:download", TR(updateDownloadNow), "dpDownload", UI_BTN_ACCENT, false)) router_update_download(r);
                } else if (v == BSET_UPD_DOWNLOADING) {
                    prog_data pd = { bset_update_frac(&st) };
                    cui_canvas(ui, "prog", CUI_FILL, CUI_PX(6), paint_prog, &pd, sizeof pd);
                    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER) {
                        if (pd.frac >= 0) {
                            char pct[16], rcv[32], tot[32];
                            snprintf(pct, sizeof pct, "%d%%", (int)(pd.frac * 100 + 0.5f));
                            bset_format_bytes(st.done, rcv, sizeof rcv);
                            bset_format_bytes(st.total, tot, sizeof tot);
                            TRF(buf, v4SysUpdateProgress, UI_ARG_STR("percent", pct), UI_ARG_STR("received", rcv), UI_ARG_STR("total", tot));
                        } else TRF0(buf, updateDownloadingIndeterminate);
                        /* 与“取消”同行：占剩余宽度（text_s 的固定卡片内宽会把按钮挤出卡片） */
                        cui_text_ex(ui, buf, &(cui_text_opts){ .font = F_REG, .size = 13, .color = P.text2, .width = CUI_FILL });
                        if (r->be.update_cancel && set_btn(ui, "btn:cancel", TR(meCancel), NULL, UI_BTN_TEXT, false)) router_update_cancel(r);
                    }
                } else if (v == BSET_UPD_READY) {
                    text_s(ui, TR(v4SysUpdateVerified), P.success, false);
                    int act = bset_install_action(set_platform(), st.path);
                    if (act == BSET_INSTALL_RUN) {
                        text_s(ui, TR(updateReadyHint), P.text2, false);
                        if (set_btn(ui, "btn:install", TR(updateRestartNow), NULL, UI_BTN_ACCENT, false)) page_settings_install_update(st.path);
                    } else if (act == BSET_INSTALL_REVEAL) {
                        if (set_btn(ui, "btn:install", TR(updateOpenPackage), "folder", UI_BTN_ACCENT, false)) page_settings_install_update(st.path);
                    } else text_s(ui, TR(updateFailUnsupported), P.danger, false);
                } else {
                    text_s(ui, ui_tr(bset_update_fail_key(st.fail)), P.danger, false);
                    if (set_btn(ui, "btn:download", TR(updateRetry), "dpRefresh", UI_BTN_ACCENT, false)) router_update_download(r);
                }
                break;
            }
            }
        }
        set_dbg_put("upd", cui_last_rect(ui));
    }
    cui_gap(ui, 10);
    set_gap(ui);
    if (set_row(ui, "row:logs", &(set_row_opts){ .icon = "file", .label = TR(meLogExportTitle), .chevron = true }))
        page_settings_push(SET_LOGS);
    cui_gap(ui, 12);
}

/* ------------------------------------------------------------------ 诊断日志导出（022 T053） */
void set_build_logs(cui_ctx *ui) {
    set_hint(ui, TR(meLogExportHint));
    char helper[128], err[128];
    TRF(helper, meLogExportDaysHelper, UI_ARG_INT("max", BSET_LOG_DAYS_MAX), UI_ARG_INT("def", BSET_LOG_DAYS_DEFAULT));
    TRF(err, meLogExportDaysInvalid, UI_ARG_INT("max", BSET_LOG_DAYS_MAX));
    cui_column(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 6, .gap = 4) {
        int f = ui_input(ui, "log-days", log_days, sizeof log_days,
                         &(ui_input_opts){ .label = TR(meLogExportDaysLabel), .error = log_err ? err : NULL });
        if (f & CUI_CHANGED) log_err = false;
        set_dbg_put("log-days", cui_last_rect(ui));
        if (!log_err) cui_text_ex(ui, helper, &(cui_text_opts){ .font = F_REG, .size = 12, .color = P.text3, .width = CUI_FILL });
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 12, .pad_bottom = 14, .justify = CUI_JUSTIFY_END) {
        if (set_btn(ui, "btn:export", TR(meLogExportAction), "dpDownload", UI_BTN_ACCENT, false)) {
            int days;
            if (!bset_log_days_parse(log_days, &days)) log_err = true;
            else {
                const settings_ops *o = set_ops();
                char name[64], path[1024];
                bset_log_default_name(time(NULL), name, sizeof name);
                /* 导出在界面线程同步进行（日志总量核心限 200 MB，常见几 MB）；取消保存对话框什么都不做 */
                if (o->save_file && o->save_file(name, path, sizeof path)) {
                    int rc = o->log_export ? o->log_export(path, days) : CC_ERR_INVALID;
                    char msg[1200];
                    if (rc == 0) {
                        TRF(msg, meLogExportSaved, UI_ARG_STR("path", path));
                        overlay_toast(msg, 0);
                    } else {
                        cc_log(CC_LOG_WARN, "settings", "log export failed rc=%d", rc);
                        overlay_toast(TR(meLogExportFailed), 0);
                    }
                }
            }
        }
    }
}
