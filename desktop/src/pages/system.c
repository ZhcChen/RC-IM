/* 系统页（022 T020 / T021）：强制升级整窗页（设计稿 pages.js viewUpdate、.dl-update）、网络诊断弹窗、退出中提示。
 * 升级状态读后端 update_status（每帧），版本说明取自最近一次检查结果（router.upd_*）。 */
#include "pages.h"
#include "bridge_settings.h"
#include "i18n/i18n.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/controls.h"
#include "ui/editor_view.h"
#include "ui/geom.h"
#include "ui/icon.h"
#include "ui/text.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define FRAME_NEW(ui, T) ((T *)cui_frame_alloc((ui), sizeof(T)))
#define APP_NAME "Chatly"

static void text_c(cui_ctx *ui, const char *t, cui_font f, float size, cui_color col) {
    cui_text_ex(ui, t, &(cui_text_opts){ .font = f, .size = size, .color = col, .align = CUI_TEXT_CENTER, .width = CUI_FILL, .line_height = 1.5f });
}
static void text_l(cui_ctx *ui, const char *t, cui_font f, float size, cui_color col) {
    cui_text_ex(ui, t, &(cui_text_opts){ .font = f, .size = size, .color = col, .width = CUI_FILL, .line_height = 1.5f });
}

static void fmt_mb(unsigned long long bytes, char *out, size_t cap) { snprintf(out, cap, "%.1f MB", (double)bytes / (1024.0 * 1024.0)); }

/* ------------------------------------------------------------------ 强制升级 */

typedef struct { float size; } upmark_data;
static void paint_upmark(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    float s = 84;
    cui_rect b = RECT(r.x + (r.w - s) / 2, r.y, s, s);
    cui_draw_rect_gradient(ui, b, CUI_CORNERS(s * 0.28f), cui_alpha(P.accent, 0.82f), P.accent);
    icon_c(ui, "send", b, 42, CUI_RGB(0xffffff));
    /* .dl-up-badge：右下角 32 圆、在线绿、3px 背景色描边 */
    float cx = b.x + s + 6 - 16, cy = b.y + s + 6 - 16;
    cui_draw_circle(ui, V2(cx, cy), 19, P.bg);
    cui_draw_circle(ui, V2(cx, cy), 16, P.online);
    icon_c(ui, "dpUp", RECT(cx - 16, cy - 16, 32, 32), 18, CUI_RGB(0xffffff));
}

typedef struct { float frac; } prog_data;
static void paint_prog(cui_ctx *ui, cui_rect r, void *user) {
    prog_data *d = user;
    cui_draw_rect(ui, r, CUI_CORNERS(r.h / 2), P.bg2);
    float w = r.w * (d->frac < 0 ? 0 : d->frac > 1 ? 1 : d->frac);
    if (w > 0) cui_draw_rect(ui, RECT(r.x, r.y, MAX(w, r.h), r.h), CUI_CORNERS(r.h / 2), P.accent);
}

static const char *update_fail_text(int fail) {
    switch (fail) {
    case CC_UPDATE_FAIL_NO_PACKAGE: return TR(updateFailNoPackage);
    case CC_UPDATE_FAIL_MISSING_CHECKSUM: return TR(updateFailMissingChecksum);
    case CC_UPDATE_FAIL_SIZE_MISMATCH:
    case CC_UPDATE_FAIL_CHECKSUM_MISMATCH: return TR(updateFailIntegrity);
    case CC_UPDATE_FAIL_STORAGE: return TR(updateFailStorage);
    default: return TR(updateFailNetwork);
    }
}

void page_upgrade(cui_ctx *ui) {
    router *r = g_ui.rt;
    cc_update_status st;
    memset(&st, 0, sizeof st);
    if (r->be.update_status) r->be.update_status(r->be.core, &st);
    const char *latest = st.has_release ? st.version : r->upd_version;
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = P.bg) {
        page_full_top(ui);
        cui_scroll(ui, .id = "upd-scroll", .width = CUI_FILL, .height = CUI_FILL) {
            cui_column(ui, .width = CUI_FILL, .min_height = cui_viewport_size(ui).y - 56, .align = CUI_ALIGN_CENTER,
                       .justify = CUI_JUSTIFY_CENTER, .pad_left = 24, .pad_right = 24, .pad_bottom = 24) {
                cui_column(ui, .width = CUI_PX(440), .gap = 0) {
                    cui_canvas(ui, "upmark", CUI_FILL, CUI_PX(92), paint_upmark, NULL, 0);
                    cui_gap(ui, 12);
                    char buf[512];
                    TRF(buf, v4SysUpdateForcedTitle, UI_ARG_STR("app", APP_NAME));
                    text_c(ui, buf, F_SEMI, 24, P.text);
                    cui_gap(ui, 6);
                    if (latest[0]) TRF(buf, v4SysUpdateForcedBody, UI_ARG_STR("current", g_ui.app_version), UI_ARG_STR("latest", latest));
                    else TRF0(buf, v4SysUpdateForcedUnknown);
                    text_c(ui, buf, F_REG, 13, P.text2);
                    cui_gap(ui, 18);
                    if (r->upd_notes[0] && latest[0]) {
                        cui_column(ui, .width = CUI_FILL, .pad = 14, .gap = 6, .radius = 12, .bg = P.bg2) {
                            TRF(buf, v4SysUpdateNotesTitle, UI_ARG_STR("version", latest));
                            text_l(ui, buf, F_SEMI, 13, P.text);
                            text_l(ui, r->upd_notes, F_REG, 13, P.text2);
                        }
                        cui_gap(ui, 18);
                    }
                    if (st.checking) {
                        text_c(ui, TR(v4SysUpdateChecking), F_REG, 14, P.text2);
                    } else if (!st.has_release) {
                        text_c(ui, TR(v4SysUpdateNoInfoTitle), F_SEMI, 15, P.text);
                        cui_gap(ui, 4);
                        text_c(ui, TR(v4SysUpdateNoInfoBody), F_REG, 13, P.text2);
                        cui_gap(ui, 14);
                        if (ui_button(ui, "recheck", TR(v4SysUpdateRecheck), "dpRefresh", UI_BTN_PRIMARY, CUI_FILL, false)) router_update_check(r);
                    } else if (st.phase == CC_UPDATE_DOWNLOADING) {
                        prog_data *pd = FRAME_NEW(ui, prog_data);
                        pd->frac = st.total ? (float)((double)st.done / (double)st.total) : 0;
                        cui_canvas(ui, "prog", CUI_FILL, CUI_PX(6), paint_prog, pd, 0);
                        cui_gap(ui, 8);
                        char pct[16], rcv[32], tot[32];
                        snprintf(pct, sizeof pct, "%d%%", (int)(pd->frac * 100 + 0.5f));
                        fmt_mb(st.done, rcv, sizeof rcv);
                        fmt_mb(st.total, tot, sizeof tot);
                        if (st.total) TRF(buf, v4SysUpdateProgress, UI_ARG_STR("percent", pct), UI_ARG_STR("received", rcv), UI_ARG_STR("total", tot));
                        else TRF0(buf, updateDownloadingIndeterminate);
                        text_c(ui, buf, F_REG, 13, P.text2);
                    } else if (st.phase == CC_UPDATE_READY) {
                        text_c(ui, TR(v4SysUpdateVerified), F_SEMI, 14, P.success);
                        cui_gap(ui, 6);
                        text_c(ui, st.path, F_REG, 12, P.text3);
                        cui_gap(ui, 4);
                        text_c(ui, TR(updateInstallIncompleteHint), F_REG, 12, P.text3);
                        /* 安装（022 T053）：macOS 在访达中显示安装包，Windows 启动安装程序后退出；不支持的包只提示 */
                        int act = bset_install_action(page_settings_platform(), st.path);
                        if (act != BSET_INSTALL_UNSUPPORTED) {
                            cui_gap(ui, 12);
                            const char *lb = act == BSET_INSTALL_RUN ? TR(updateRestartNow) : TR(updateOpenPackage);
                            if (ui_button(ui, "install", lb, act == BSET_INSTALL_RUN ? NULL : "folder", UI_BTN_PRIMARY, CUI_FILL, false))
                                page_settings_install_update(st.path);
                        } else {
                            cui_gap(ui, 8);
                            text_c(ui, TR(updateFailUnsupported), F_REG, 13, P.danger);
                        }
                    } else if (st.phase == CC_UPDATE_FAILED) {
                        cui_row(ui, .width = CUI_FILL, .pad = 12, .gap = 10, .radius = 12, .bg = cui_alpha(P.danger, 0.10f)) {
                            text_l(ui, update_fail_text(st.fail), F_SEMI, 13, P.danger);
                        }
                        cui_gap(ui, 12);
                        if (ui_button(ui, "retry", TR(updateRetry), "dpRefresh", UI_BTN_PRIMARY, CUI_FILL, false)) router_update_download(r);
                    } else {
                        char sz[32], label[160];
                        fmt_mb(st.file_size, sz, sizeof sz);
                        if (st.file_size) snprintf(label, sizeof label, "%s · %s", TR(updateDownloadNow), sz);
                        else snprintf(label, sizeof label, "%s", TR(updateDownloadNow));
                        if (ui_button(ui, "download", label, "dpDownload", UI_BTN_PRIMARY, CUI_FILL, false)) router_update_download(r);
                    }
                    cui_gap(ui, 18);
                    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
                        TRF(buf, v4SysUpdateQuit, UI_ARG_STR("app", APP_NAME));
                        if (ui_button(ui, "quit", buf, NULL, UI_BTN_TEXT, CUI_FIT, false)) r->quit = true;
                    }
                }
            }
        }
    }
}

/* ------------------------------------------------------------------ 网络诊断 */

/* 文字拷进帧数据：取值可能来自 page_netdiag 栈上的缓冲区，绘制在函数返回后才发生 */
typedef struct { char label[96], value[320]; cui_color col; } check_row;
static void paint_check_row(cui_ctx *ui, cui_rect r, void *user) {
    check_row *d = user;
    cui_draw_rect(ui, RECT(r.x, r.y + r.h - 1, r.w, 1), CUI_CORNERS(0), P.sep);
    draw_str(ui, F_REG, 14, r.x, r.y + (r.h - 20) / 2, 20, P.text, d->label, -1);
    float w = text_w(ui, F_MED, 14, d->value, -1);
    if (w > r.w * 0.6f) w = r.w * 0.6f;
    draw_line_ell(ui, F_MED, 14, r.x + r.w - w, r.y + (r.h - 20) / 2, 20, d->col, d->value, r.w * 0.6f);
}
static void check_line(cui_ctx *ui, const char *id, const char *label, const char *value, cui_color col) {
    check_row *d = FRAME_NEW(ui, check_row);
    snprintf(d->label, sizeof d->label, "%s", label ? label : "");
    snprintf(d->value, sizeof d->value, "%s", value ? value : "");
    d->col = col;
    cui_canvas(ui, id, CUI_FILL, CUI_PX(40), paint_check_row, d, 0);
}

static const char *proxy_text(const cc_app_prefs *p, char *buf, size_t cap) {
    if (p->proxy_mode == CC_PROXY_MODE_DIRECT) return TR(netRouteModeDirect);
    if (p->proxy_mode == CC_PROXY_MODE_MANUAL) {
        char hp[300];
        snprintf(hp, sizeof hp, "%s:%d", p->proxy_host, p->proxy_port);
        ui_trf(buf, cap, I18N_netRouteModeManual, &UI_ARG_STR("proxy", hp), 1);
        return buf;
    }
    return TR(netRouteModeAuto);
}

/* 诊断信息：不含账号、密码与聊天内容（同 netDiagIntro 的承诺） */
static void build_report(const router *r, const char *api, const char *ws, const char *route, char *out, size_t cap) {
    char t[64], line[256];
    time_t now = time(NULL);
    struct tm tmv;
#if defined(_WIN32)
    gmtime_s(&tmv, &now);
#else
    gmtime_r(&now, &tmv);
#endif
    strftime(t, sizeof t, "%Y-%m-%d %H:%M:%S", &tmv);
    size_t n = 0;
    n += (size_t)snprintf(out + n, cap - n, "%s\n", TR(netRptTitle));
    ui_trf(line, sizeof line, I18N_netRptTime, &UI_ARG_STR("value", t), 1);
    if (n < cap) n += (size_t)snprintf(out + n, cap - n, "%s\n", line);
    if (n < cap) n += (size_t)snprintf(out + n, cap - n, "%s\n", cc_version());
    if (n < cap) n += (size_t)snprintf(out + n, cap - n, "%s: %s\n%s: %s\n%s: %s\n", TR(v4SysNetApi), api, TR(v4SysNetRealtime), ws, TR(v4SysNetExit), route);
    (void)r;
}

void page_netdiag(cui_ctx *ui) {
    router *r = g_ui.rt;
    if (!r->diag_open) return;
    bool open = true;
    if (!overlay_modal_begin(ui, "netdiag", TR(netDiagTitle), 460, &open, false)) {
        r->diag_open = open;
        return;
    }
    char api[96], route[320], report[1024];
    const char *api_v;
    cui_color api_c = P.text2;
    if (r->diag_state == RT_DIAG_RUNNING) api_v = TR(v4SysNetDetecting);
    else if (r->diag_state == RT_DIAG_OK) {
        snprintf(api, sizeof api, "%s · %d ms", TR(v4SysNetConnected), (int)(r->diag_ms + 0.5));
        api_v = api;
        api_c = P.success;
    } else if (r->diag_state == RT_DIAG_FAIL) {
        api_v = TR(v4SysNetDisconnected);
        api_c = P.danger;
    } else api_v = TR(v4SysNetNoRequest);
    cc_ws_status ws;
    memset(&ws, 0, sizeof ws);
    if (r->be.ws_status) r->be.ws_status(r->be.core, CC_WS_SESSION, &ws);
    const char *ws_v = !r->logged_in ? TR(v4SysNetAfterLogin) : ws.state == CC_WS_STATE_READY ? TR(v4SysNetConnected) : TR(v4SysNetDisconnected);
    cui_color ws_c = !r->logged_in ? P.text2 : ws.state == CC_WS_STATE_READY ? P.success : P.danger;
    const char *route_v = proxy_text(&r->prefs, route, sizeof route);
    cui_column(ui, .width = CUI_FILL, .pad_left = 20, .pad_right = 20, .pad_bottom = 20, .gap = 0) {
        bool ok = r->diag_state == RT_DIAG_OK, fail = r->diag_state == RT_DIAG_FAIL;
        if (ok || fail) {
            cui_row(ui, .width = CUI_FILL, .pad = 12, .radius = 12, .bg = cui_alpha(ok ? P.success : P.danger, 0.10f)) {
                cui_column(ui, .width = CUI_FILL, .gap = 2) {
                    text_l(ui, ok ? TR(v4SysNetOkTitle) : TR(v4SysNetFailTitle), F_SEMI, 14, ok ? P.success : P.danger);
                    text_l(ui, ok ? TR(v4SysNetOkBody) : TR(v4SysNetFailBody), F_REG, 13, P.text2);
                }
            }
            cui_gap(ui, 12);
        }
        text_l(ui, TR(v4SysNetChecks), F_SEMI, 13, P.accent);
        check_line(ui, "c-api", TR(v4SysNetApi), api_v, api_c);
        check_line(ui, "c-ws", TR(v4SysNetRealtime), ws_v, ws_c);
        check_line(ui, "c-exit", TR(v4SysNetExit), route_v, P.text2);
        cui_gap(ui, 14);
        text_l(ui, TR(netDiagIntro), F_REG, 12, P.text3);
        cui_gap(ui, 14);
        cui_row(ui, .width = CUI_FILL, .gap = 10) {
            if (ui_button(ui, "detect", r->diag_state == RT_DIAG_RUNNING ? TR(v4SysNetDetecting) : TR(v4SysNetDetect), "dpRefresh",
                          UI_BTN_SOFT, CUI_FILL, r->diag_state == RT_DIAG_RUNNING))
                router_diag_run(r);
            if (ui_button(ui, "copy", TR(netDiagCopy), "copy", UI_BTN_PRIMARY, CUI_FILL, false)) {
                build_report(r, api_v, ws_v, route_v, report, sizeof report);
                ed_clipboard c = ui_clipboard(ui);
                if (c.set_text) c.set_text(c.user, report);
                overlay_toast(TR(msgactCopied), 0);
            }
        }
    }
    overlay_modal_end(ui);
    r->diag_open = open;
}

/* ------------------------------------------------------------------ 退出中 */

static void paint_signing_out(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_draw_rect(ui, r, CUI_CORNERS(0), CUI_RGBA(0x00000059));
    const char *t = TR(sessionSigningOut);
    float w = text_w(ui, F_MED, 14, t, -1) + 48;
    cui_rect b = RECT(r.x + (r.w - w) / 2, r.y + (r.h - 48) / 2, w, 48);
    cui_draw_rect(ui, b, CUI_CORNERS(12), P.bg);
    draw_str(ui, F_MED, 14, b.x + 24, b.y + 14, 20, P.text, t, -1);
}

/* CUI 内部的整窗浮动层（同 ui/overlay.c 的用法），z 取弹窗层之下 */
int cui__float_begin(cui_ctx *ui, cui_id id, int z, cui_id anchor, int placement, float offset);
void cui__float_end(cui_ctx *ui);
enum { SIGNOUT_PLACE_FULL = 100, SIGNOUT_Z = 0x7E000000 };

void page_signing_out(cui_ctx *ui) {
    router *r = g_ui.rt;
    if (!r->signing_out) return;
    /* 已打开的菜单、确认框、网络诊断一并关掉，退出完成前不能再操作（T020/T021 复核 M4） */
    if (overlay_is_open()) overlay_close();
    r->diag_open = false;
    cui__float_begin(ui, cui_make_id(ui, "signing-out"), SIGNOUT_Z, 0, SIGNOUT_PLACE_FULL, 0);
    /* 整窗画布挡住下层的鼠标；独占焦点范围并每帧把焦点放在画布上，输入框不再收字、回车不会发送（同 overlay.c 的弹窗） */
    cui_push_focus_scope(ui, cui_make_id(ui, "signing-out-scope"), true);
    cui_canvas_ex(ui, "signing-out-c", CUI_FILL, CUI_FILL, paint_signing_out, NULL, 0,
                  &(cui_canvas_opts){ .focusable = true, .component_input = true });
    cui_request_component_focus(ui, cui_last_id(ui));
    cui_pop_focus_scope(ui);
    cui__float_end(ui);
}
