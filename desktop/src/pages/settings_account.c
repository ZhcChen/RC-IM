/* 设置里的账号页（022 T050 账号部分）：资料（昵称、简介、换头像）、账号入口（改密码 / 登录设备 / 登录记录 / 删除账号）、改密码、
 * 登录设备（下线单台 / 其他全部）、登录记录（分页）、删除账号（勾选 + 输入确认语 + 二次确认）、反馈（类别、正文、联系方式、截图、诊断日志）、
 * 用户协议。字段与交互对照 iOS V4AccountPages / V4AccountContainers / V4GapsFeedback；文案复用 Flutter 移植的 me* 键与 iOS 补充键。
 * 数据与命令经 bridge_account（核心缓存 + 命令结果）。与移动端的差异（证据里登记）：换头像没有裁剪框（核心按长边 1024 压缩）。 */
#include "settings_internal.h"
#include "bridge_account.h"
#include "i18n/i18n.h"
#include "platform/image.h"
#include "platform/platform.h"
#include "theme/palette.h"
#include "theme/typography.h"
#include "ui/avatar.h"
#include "ui/controls.h"
#include "ui/editor_view.h"
#include "ui/geom.h"
#include "ui/icon.h"
#include "ui/overlay.h"
#include "ui/text.h"
#include "ui/widgets.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SET_W 420.0f
#define TAG_AC_REVOKE 741
#define TAG_AC_REVOKE_ALL 742
#define TAG_AC_DELETE 743
#define FB_MAX_SHOTS 4

static bridge *BR(void) { return g_ui.b; }
bool set_acct_ok(void) { return bridge_acct_supported(BR()); }
bool set_acct_page(int page) {
    return page == SET_PROFILE || page == SET_ACCOUNT || page == SET_PASSWORD || page == SET_HISTORY || page == SET_DEACTIVATE ||
           page == SET_DEVICES || page == SET_FEEDBACK || page == SET_AGREEMENT;
}

/* ------------------------------------------------------------------ 草稿与状态 */
static char nick[256], sig[256];
static bool prof_inited, prof_err_nick, prof_err_sig;
static char pw_old[130], pw_new[130], pw_cf[130];
static int pw_err;                 /* ui_msg_id，-1 无 */
static char pw_msg[256];
#define WIPE(b) memset((b), 0, sizeof(b))   /* 密码、确认短语这类敏感输入：整块清零，不只清首字节 */           /* 服务端失败说明 */
static bool pw_done;
static char revoke_id[64], revoke_name[128];
static bool del_agree;
static char del_phrase[64];
static int fb_cat;                 /* 0 体验 1 功能 2 性能 3 其他 */
static char fb_contact[256];
static char fb_shots[FB_MAX_SHOTS][1024];
static int fb_nshots;
static bool fb_log, fb_done, fb_empty_err, fb_ready;
static ed_view fb_ed;
static char fb_path_scratch[1100];

static void line(cui_ctx *ui, const char *t, cui_color c, bool center);
static void crop_abort(void);
static void clear_drafts(void) {
    nick[0] = sig[0] = 0;
    prof_inited = prof_err_nick = prof_err_sig = false;
    WIPE(pw_old), WIPE(pw_new), WIPE(pw_cf), pw_msg[0] = 0;
    pw_err = -1;
    pw_done = false;
    del_agree = false;
    WIPE(del_phrase);
    fb_cat = 0;
    fb_contact[0] = 0;
    fb_nshots = 0;
    fb_log = fb_done = fb_empty_err = false;
    if (fb_ready) editor_clear(&fb_ed.ed), ed_view_touch(&fb_ed);
}
void set_acct_reset(void) {
    clear_drafts();
    crop_abort();   /* 纹理由 set_acct_gc 下一帧释放 */
}
void set_acct_enter(int page) {
    if (!set_acct_ok()) return;
    crop_abort();
    if (page == SET_PROFILE) {
        prof_inited = prof_err_nick = prof_err_sig = false;
        bridge_acct_me_load(BR());
    } else if (page == SET_PASSWORD) {
        WIPE(pw_old), WIPE(pw_new), WIPE(pw_cf), pw_msg[0] = 0;
        pw_err = -1;
        pw_done = false;
    } else if (page == SET_DEVICES) bridge_acct_devices_load(BR());
    else if (page == SET_HISTORY) bridge_acct_history_load(BR(), false);
    else if (page == SET_DEACTIVATE) {
        del_agree = false;
        WIPE(del_phrase);
    } else if (page == SET_FEEDBACK) {
        if (fb_done) clear_drafts();
    } else if (page == SET_AGREEMENT) bridge_acct_agreement_load(BR());
}

const char *set_acct_title(int page) {
    switch (page) {
    case SET_PROFILE: return TR(meProfileTitle);
    case SET_ACCOUNT: return TR(v4SetAccount);
    case SET_PASSWORD: return TR(mePasswordTitle);
    case SET_HISTORY: return TR(meHistoryTitle);
    case SET_DEACTIVATE: return TR(meDeactivateTitle);
    case SET_DEVICES: return TR(meDevicesTitle);
    case SET_FEEDBACK: return TR(meFeedbackTitle);
    case SET_AGREEMENT: return TR(usAgreementTitle);
    default: return "";
    }
}

/* 每帧（设置打开时）：命令结果给提示、确认框结果 */
void set_acct_poll(void) {
    if (!set_acct_ok()) return;
    bridge_acct_result r;
    while (bridge_acct_take_result(BR(), &r)) {
        char t[300];
        if (r.op == BACCT_OP_PASSWORD) {
            if (r.status == BRIDGE_RES_OK) {
                pw_done = true;
                WIPE(pw_old), WIPE(pw_new), WIPE(pw_cf);
            } else if (bridge_acct_notice(&r, t, sizeof t)) snprintf(pw_msg, sizeof pw_msg, "%s", t);
            continue;
        }
        if (r.op == BACCT_OP_FEEDBACK) {
            if (r.status == BRIDGE_RES_OK) fb_done = true;
            else overlay_toast(TR(usFeedbackFailed), 0);
            continue;
        }
        if (r.op == BACCT_OP_PROFILE && r.status == BRIDGE_RES_OK) prof_inited = false;   /* 以服务端回的为准 */
        if (bridge_acct_notice(&r, t, sizeof t)) overlay_toast(t, 0);
    }
    ov_result res;
    while (overlay_take_tag(TAG_AC_REVOKE, &res))
        if (res.id == OV_DLG_OK && !bridge_acct_device_revoke(BR(), revoke_id)) overlay_toast(TR(mineDevicesRevokeFailed), 0);
    while (overlay_take_tag(TAG_AC_REVOKE_ALL, &res))
        if (res.id == OV_DLG_OK && !bridge_acct_devices_revoke_others(BR())) overlay_toast(TR(mineDevicesRevokeFailed), 0);
    while (overlay_take_tag(TAG_AC_DELETE, &res))
        if (res.id == OV_DLG_OK && !bridge_acct_account_delete(BR())) overlay_toast(TR(mineDeactivateFailed), 0);
}

/* ------------------------------------------------------------------ 头像裁剪框
 * 选图后在资料页内换成取景界面（不用系统原生外观）：方形取景框 + 圆形参考线；拖动平移、滚轮或按钮缩放（1–5 倍，最小为
 * “填满取景框”），确认后经 settings_ops.crop_avatar 裁出正方形 JPEG 再交给 cc_me_avatar_set。取景坐标全部用占原图的比例，
 * 与解码缩小后的预览尺寸无关。 */
#define CROP_V 280.0f
#define CROP_ZMAX 5.0f
static struct {
    bool active;
    char path[1100];
    cui_texture tex;
    int iw, ih;
    float zoom, cx, cy;   /* 缩放（1 = 填满）、取景中心（占原图宽高比例） */
    bool dragging;
    cui_vec2 last;
    cui_id wheel;
} CR;
static cui_texture crop_bury;   /* 本帧可能已画用：下一帧开头再销毁（同 mediaplay.c 的 drop_tex） */
static void crop_free(cui_ctx *ui) {
    if (crop_bury && ui) cui_image_destroy(ui, crop_bury);
    crop_bury = CR.tex;
    CR.tex = 0;
    CR.active = CR.dragging = false;
}
static void crop_abort(void) { CR.active = CR.dragging = false; }
/* 每帧（设置关着也调）：裁剪框已不在（退出资料页 / 关设置 / 切页）时释放预览纹理 */
bool page_settings_debug_crop_tex(void) { return CR.tex != 0; }
void set_acct_gc(cui_ctx *ui) {
    if (crop_bury && ui) {   /* 上一帧释放的裁剪纹理，到这一帧才真正销毁 */
        cui_image_destroy(ui, crop_bury);
        crop_bury = 0;
    }
    if (CR.tex && (!CR.active || page_settings_page() != SET_PROFILE)) crop_free(ui);
}
static void crop_clamp(void) {
    if (CR.zoom < 1) CR.zoom = 1;
    if (CR.zoom > CROP_ZMAX) CR.zoom = CROP_ZMAX;
    float m = (float)(CR.iw < CR.ih ? CR.iw : CR.ih);
    float hw = m / CR.zoom / 2 / (float)CR.iw, hh = m / CR.zoom / 2 / (float)CR.ih;   /* 取景框半宽、半高占原图比例 */
    if (CR.cx < hw) CR.cx = hw;
    if (CR.cx > 1 - hw) CR.cx = 1 - hw;
    if (CR.cy < hh) CR.cy = hh;
    if (CR.cy > 1 - hh) CR.cy = 1 - hh;
}
static bool crop_open(cui_ctx *ui, const char *path) {
    plat_image img;
    int drc = plat_image_decode_file(path, 1024, &img);
    if (drc != PLAT_IMG_OK) {
        cc_log(CC_LOG_WARN, "settings", "avatar preview decode failed rc=%d path=%s", drc, path ? path : "");
        return false;
    }
    crop_free(ui);
    CR.tex = cui_image_create(ui, img.w, img.h, img.rgba);
    CR.iw = img.w;
    CR.ih = img.h;
    plat_image_free(&img);
    if (!CR.tex) return false;
    snprintf(CR.path, sizeof CR.path, "%s", path);
    CR.zoom = 1;
    CR.cx = CR.cy = 0.5f;
    CR.active = true;
    crop_clamp();
    return true;
}
typedef struct { cui_rect view; } crop_paint;
static void paint_crop(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_draw_rect(ui, r, CUI_CORNERS(10), CUI_RGB(0x101010));
    if (!CR.tex) return;
    float m = (float)(CR.iw < CR.ih ? CR.iw : CR.ih);
    float uw = m / CR.zoom / (float)CR.iw, uh = m / CR.zoom / (float)CR.ih;
    cui_draw_image(ui, CR.tex, r, RECT(CR.cx - uw / 2, CR.cy - uh / 2, uw, uh), CUI_CORNERS(10), CUI_RGB(0xffffff));
    /* 圆形参考线（头像显示成圆）与三分线 */
    cui_draw_rect_border(ui, r, CUI_CORNERS(r.w / 2), CUI_RGBA(0x00000000), CUI_RGBA(0xffffffcc), 2);
    cui_color g = CUI_RGBA(0xffffff40);
    cui_draw_line(ui, V2(r.x + r.w / 3, r.y), V2(r.x + r.w / 3, r.y + r.h), 1, g);
    cui_draw_line(ui, V2(r.x + r.w * 2 / 3, r.y), V2(r.x + r.w * 2 / 3, r.y + r.h), 1, g);
    cui_draw_line(ui, V2(r.x, r.y + r.h / 3), V2(r.x + r.w, r.y + r.h / 3), 1, g);
    cui_draw_line(ui, V2(r.x, r.y + r.h * 2 / 3), V2(r.x + r.w, r.y + r.h * 2 / 3), 1, g);
}
/* 返回 true 表示已确认并交给上传 */
static void crop_build(cui_ctx *ui) {
    line(ui, TR(v4AvatarCropHint), P.text2, true);
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .pad_top = 4, .pad_bottom = 8) {
        cui_canvas_result res = cui_canvas(ui, "acct:crop", CUI_PX(CROP_V), CUI_PX(CROP_V), paint_crop, &(crop_paint){ 0 }, sizeof(crop_paint));
        set_dbg_put("acct:crop", res.rect);
        if (!CR.wheel) CR.wheel = cui_make_id(ui, "acct:crop-wheel");
        cui_wheel_region(ui, CR.wheel, res.rect);
        cui_vec2 wd;
        if (cui_wheel_take(ui, CR.wheel, &wd) && wd.y != 0) CR.zoom *= powf(1.1f, wd.y);
        cui_vec2 mp = cui_mouse_pos(ui);
        bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
        if (CR.dragging && !down) CR.dragging = false;
        if (res.pressed && down && !CR.dragging) {
            CR.dragging = true;
            CR.last = mp;
        }
        if (CR.dragging && down) {
            float m = (float)(CR.iw < CR.ih ? CR.iw : CR.ih);
            float k = m / CR.zoom / CROP_V;   /* 取景框一个像素对应的原图像素 */
            CR.cx -= (mp.x - CR.last.x) * k / (float)CR.iw;
            CR.cy -= (mp.y - CR.last.y) * k / (float)CR.ih;
            CR.last = mp;
        }
        crop_clamp();
    }
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER, .gap = 10, .pad_bottom = 6) {
        if (set_btn(ui, "acct:crop-out", TR(v4AvatarCropZoomOut), NULL, UI_BTN_TEXT, CR.zoom <= 1.001f)) CR.zoom /= 1.25f;
        if (set_btn(ui, "acct:crop-in", TR(v4AvatarCropZoomIn), "plus", UI_BTN_TEXT, CR.zoom >= CROP_ZMAX - 0.001f)) CR.zoom *= 1.25f;
    }
    crop_clamp();
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 8, .pad_bottom = 14, .gap = 10, .justify = CUI_JUSTIFY_END) {
        if (set_btn(ui, "acct:crop-cancel", TR(meCancel), NULL, UI_BTN_TEXT, false)) crop_free(ui);
        else if (set_btn(ui, "acct:crop-use", TR(v4AvatarCropUse), NULL, UI_BTN_ACCENT, false)) {
            const settings_ops *o = set_ops();
            char out[1100];
            float m = (float)(CR.iw < CR.ih ? CR.iw : CR.ih);
            (void)m;
            if (!o->crop_avatar || !o->crop_avatar(CR.path, CR.cx, CR.cy, 1.0 / CR.zoom, out, sizeof out) || !bridge_acct_avatar_set(BR(), out)) {
                cc_log(CC_LOG_WARN, "settings", "avatar crop or submit failed path=%s", CR.path);
                overlay_toast(TR(meProfileAvatarFailed), 0);
            }
            crop_free(ui);
        }
    }
}

/* ------------------------------------------------------------------ 公共 */
static void line(cui_ctx *ui, const char *t, cui_color c, bool center) {
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 10, .pad_bottom = 6) {
        cui_text_ex(ui, t, &(cui_text_opts){ .font = F_REG, .size = 14, .color = c, .width = CUI_FILL, .align = center ? CUI_TEXT_CENTER : CUI_TEXT_LEFT });
    }
}
static void loading_row(cui_ctx *ui, const char *id, const char *text) {
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_top = 14, .pad_bottom = 14) { ui_loading(ui, id, text, 22); }
}
static void failed_row(cui_ctx *ui, const char *id, const char *msg, bool *retry) {
    line(ui, msg, P.text2, false);
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_bottom = 8) { *retry = set_btn(ui, id, TR(meRetry), "dpRefresh", UI_BTN_TEXT, false); }
}
static void field_row(cui_ctx *ui, const char *id, char *buf, size_t cap, const char *label, const char *ph, const char *err, bool password, int *flags) {
    cui_column(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 6, .pad_bottom = 4) {
        int f = ui_input(ui, id, buf, cap, &(ui_input_opts){ .label = label, .placeholder = ph, .error = err, .password = password });
        if (flags) *flags = f;
        set_dbg_put(id, cui_last_rect(ui));
    }
}
static void fmt_time(int64_t ms, char *out, size_t cap) {
    if (ms <= 0) {
        snprintf(out, cap, "%s", TR(meDevicesUnknownTime));
        return;
    }
    time_t t = (time_t)(ms / 1000);
    struct tm tmv;
#if defined(_WIN32)
    bool tm_ok = localtime_s(&tmv, &t) == 0;
#else
    bool tm_ok = localtime_r(&t, &tmv) != NULL;
#endif
    if (!tm_ok) {   /* 转换失败：给占位，不读未初始化的 tmv */
        snprintf(out, cap, "%s", TR(meDevicesUnknownTime));
        return;
    }
    strftime(out, cap, "%Y-%m-%d %H:%M", &tmv);
}

/* ------------------------------------------------------------------ 账号入口 */
void set_build_account(cui_ctx *ui) {
    set_gap(ui);
    if (set_row(ui, "acct:password", &(set_row_opts){ .icon = "dpKey", .label = TR(mePasswordTitle), .chevron = true })) page_settings_push(SET_PASSWORD);
    if (set_row(ui, "acct:devices", &(set_row_opts){ .icon = "devices", .label = TR(meDevicesTitle), .chevron = true })) page_settings_push(SET_DEVICES);
    if (set_row(ui, "acct:history", &(set_row_opts){ .icon = "dpList", .label = TR(meHistoryTitle), .chevron = true })) page_settings_push(SET_HISTORY);
    set_gap(ui);
    if (set_row(ui, "acct:deactivate", &(set_row_opts){ .icon = "trash", .label = TR(meDeactivateTitle), .danger = true, .chevron = true }))
        page_settings_push(SET_DEACTIVATE);
    set_hint(ui, TR(usAccountRowHint));
}

/* ------------------------------------------------------------------ 资料 */
static int cps(const char *s) {   /* 去首尾空白后的字符数 */
    while (*s == ' ' || *s == '\t' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n')) n--;
    int c = 0;
    for (size_t i = 0; i < n; i++) if (((unsigned char)s[i] & 0xC0) != 0x80) c++;
    return c;
}
typedef struct {
    char name[160];
    int av;
    vm_avsrc avs;
} self_av_paint;
static void paint_self_avatar(cui_ctx *ui, cui_rect r, void *user) {
    const self_av_paint *d = user;
    draw_avatar_src(ui, r.x, r.y, r.w, d->name, d->av, false, false, P.bg, &d->avs);
}
void set_build_profile(cui_ctx *ui) {
    const vm_me *me = bridge_acct_me(BR());
    router *r = g_ui.rt;
    if (me->state == VM_LOAD_NONE) bridge_acct_me_load(BR());   /* 加载被取消后回到 NONE：重新拉，不能一直停着 */
    if (!prof_inited) {
        if (me->state == VM_LOAD_READY) {
            snprintf(nick, sizeof nick, "%s", me->nickname[0] ? me->nickname : r->self_name);
            snprintf(sig, sizeof sig, "%s", me->signature);
            prof_inited = true;
        } else if (me->state == VM_LOAD_FAILED) {
            snprintf(nick, sizeof nick, "%s", r->self_name);
            sig[0] = 0;
            prof_inited = true;   /* 取不到资料：先用会话里的昵称，简介留空（保存时只提交改过的字段） */
        }
    }
    if (CR.active) {
        crop_build(ui);
        return;
    }
    bool busy = bridge_acct_busy(BR(), BACCT_OP_PROFILE);
    bool up = bridge_acct_busy(BR(), BACCT_OP_AVATAR);
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 14, .pad_bottom = 6, .gap = 16, .align = CUI_ALIGN_CENTER) {
        self_av_paint sav;
        memset(&sav, 0, sizeof sav);
        snprintf(sav.name, sizeof sav.name, "%s", nick[0] ? nick : r->self_name);
        sav.av = 1;
        sav.avs = me->avs;
        cui_canvas(ui, "acct:avatar", CUI_PX(64), CUI_PX(64), paint_self_avatar, &sav, sizeof sav);
        cui_column(ui, .gap = 4) {
            cui_text_ex(ui, r->self_name, &(cui_text_opts){ .font = F_SEMI, .size = 17, .color = P.text });
            if (up) ui_loading(ui, "acct:avatar-busy", TR(meProfileAvatarUploading), 18);
            else if (set_btn(ui, "acct:avatar-change", TR(meProfileAvatarChange), "camera", UI_BTN_TEXT, false)) {
                const settings_ops *o = set_ops();
                char path[1100];
                if (!o->pick_image) {
                    cc_log(CC_LOG_WARN, "settings", "avatar picker unavailable");
                    overlay_toast(TR(meProfileAvatarPickerFailed), 0);
                } else if (o->pick_image(TR(meProfileAvatarChange), path, sizeof path) && !crop_open(ui, path))
                    overlay_toast(TR(meProfileAvatarFailed), 0);
            }
        }
    }
    if (!prof_inited) {
        loading_row(ui, "acct:me-loading", TR(meLoading));
        return;
    }
    const char *uname = me->username[0] ? me->username : r->account;
    if (uname[0]) set_row(ui, "acct:username", &(set_row_opts){ .label = TR(meProfileAccount), .value = uname });
    char eb[160] = "";
    field_row(ui, "acct:nick", nick, sizeof nick, TR(meProfileNickname), TR(meProfileNicknameHint),
              prof_err_nick ? (cps(nick) < 1 ? TR(meProfileNicknameEmpty) : TR(meProfileNicknameTooLong)) : NULL, false, NULL);
    field_row(ui, "acct:sig", sig, sizeof sig, TR(meProfileSignature), NULL, prof_err_sig ? TR(meProfileSignatureTooLong) : NULL, false, NULL);
    (void)eb;
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 8, .pad_bottom = 14) {
        if (set_btn(ui, "acct:save", busy ? TR(meSaving) : TR(meSave), NULL, UI_BTN_ACCENT, busy)) {
            prof_err_nick = cps(nick) < 1 || cps(nick) > BACCT_NICK_MAX;
            prof_err_sig = cps(sig) > BACCT_SIG_MAX;
            if (!prof_err_nick && !prof_err_sig) {
                /* 只提交改过的字段 */
                const char *nn = strcmp(nick, me->nickname) != 0 ? nick : NULL;
                const char *ss = strcmp(sig, me->signature) != 0 ? sig : NULL;
                if (!nn && !ss) overlay_toast(TR(meProfileSaved), 0);
                else if (!bridge_acct_profile_save(BR(), nn, ss)) overlay_toast(TR(meFailureUnknown), 0);
            }
        }
    }
}

/* ------------------------------------------------------------------ 改密码 */
void set_build_password(cui_ctx *ui) {
    if (pw_done) {
        cui_column(ui, .width = CUI_FILL, .pad = 22, .gap = 10, .align = CUI_ALIGN_CENTER) {
            icon_c(ui, "dpCheckCircle", RECT(0, 0, 48, 48), 48, P.success);
        }
        line(ui, TR(mePasswordSuccess), P.text, true);
        set_hint(ui, TR(usPasswordChangedHint));
        cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_top = 8) {
            if (set_btn(ui, "acct:pw-done", TR(usPickDone), NULL, UI_BTN_ACCENT, false)) page_settings_back();
        }
        return;
    }
    bool busy = bridge_acct_busy(BR(), BACCT_OP_PASSWORD);
    field_row(ui, "acct:pw-old", pw_old, sizeof pw_old, TR(mePasswordOld), NULL, pw_err == I18N_mePasswordOldEmpty ? TR(mePasswordOldEmpty) : NULL, true, NULL);
    field_row(ui, "acct:pw-new", pw_new, sizeof pw_new, TR(mePasswordNew), NULL,
              pw_err == I18N_mePasswordTooShort ? TR(mePasswordTooShort) : pw_err == I18N_mePasswordSame ? TR(mePasswordSame) : NULL, true, NULL);
    field_row(ui, "acct:pw-cf", pw_cf, sizeof pw_cf, TR(mePasswordConfirm), NULL, pw_err == I18N_mePasswordMismatch ? TR(mePasswordMismatch) : NULL, true, NULL);
    if (pw_msg[0]) {
        line(ui, pw_msg, P.danger, false);
        set_dbg_put("acct:pw-msg", cui_last_rect(ui));
    }
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 8, .pad_bottom = 6) {
        if (set_btn(ui, "acct:pw-submit", busy ? TR(meSubmitting) : TR(mePasswordSubmit), NULL, UI_BTN_ACCENT, busy)) {
            pw_msg[0] = 0;
            pw_err = !pw_old[0] ? I18N_mePasswordOldEmpty : strlen(pw_new) < BACCT_PASSWORD_MIN ? I18N_mePasswordTooShort
                   : strcmp(pw_new, pw_cf) != 0 ? I18N_mePasswordMismatch : !strcmp(pw_old, pw_new) ? I18N_mePasswordSame : -1;
            if (pw_err < 0 && !bridge_acct_password_change(BR(), pw_old, pw_new)) snprintf(pw_msg, sizeof pw_msg, "%s", TR(meFailureUnknown));
        }
    }
    set_hint(ui, TR(mePasswordNote));
}

/* ------------------------------------------------------------------ 登录设备 */
void set_build_devices(cui_ctx *ui) {
    const vm_devices *dv = bridge_acct_devices(BR());
    bool retry = false;
    if (dv->state == VM_LOAD_LOADING || dv->state == VM_LOAD_NONE) {
        if (dv->state == VM_LOAD_NONE) bridge_acct_devices_load(BR());
        loading_row(ui, "acct:dev-loading", TR(meLoading));
    } else if (dv->state == VM_LOAD_FAILED) {
        failed_row(ui, "acct:dev-retry", TR(meLoadFailed), &retry);
        if (retry) bridge_acct_devices_load(BR());
    } else if (dv->count == 0) {
        line(ui, TR(meDevicesEmpty), P.text2, true);
    } else {
        set_hint(ui, TR(v4DevicesHero));
        int nother = 0;
        for (int i = 0; i < dv->count; i++) if (!dv->items[i].current) nother++;
        set_sec(ui, TR(meDevicesCurrent));
        for (int pass = 0; pass < 2; pass++) {
            if (pass == 1) {
                if (nother == 0) {
                    set_sec(ui, TR(meDevicesTitle));
                    line(ui, TR(v4DevicesNoOthers), P.text2, false);
                    break;
                }
                char sec[100];
                TRF(sec, v4DevicesOthersSection, UI_ARG_INT("count", nother));
                set_sec(ui, sec);
            }
            for (int i = 0; i < dv->count; i++) {
                const vm_device *d = &dv->items[i];
                if (d->current == (pass == 1)) continue;
                char id[80], tm[40], sub[200];
                snprintf(id, sizeof id, "acct:dev:%s", d->id);
                fmt_time(d->last_seen_ms, tm, sizeof tm);
                snprintf(sub, sizeof sub, "%s%s%s%s", d->platform, d->platform[0] ? " · " : "", d->current ? "" : TR(meDevicesLastSeen), d->current ? "" : " ");
                if (!d->current) {
                    size_t n = strlen(sub);
                    snprintf(sub + n, sizeof sub - n, "%s", tm);
                } else if (sub[0]) sub[strlen(sub) - 3 >= 0 ? strlen(sub) - 3 : 0] = 0;
                bool busy = bridge_acct_device_busy(BR(), d->id);
                const char *name = d->name[0] ? d->name : TR(meDevicesUnnamed);
                if (set_row(ui, id, &(set_row_opts){ .icon = "dpMonitor", .label = name, .sub = sub[0] ? sub : NULL,
                                                      .value = d->current ? TR(meDevicesCurrent) : busy ? TR(meDevicesRevoking) : TR(meDevicesRevoke),
                                                      .disabled = d->current || busy }) && !d->current) {
                    snprintf(revoke_id, sizeof revoke_id, "%s", d->id);
                    snprintf(revoke_name, sizeof revoke_name, "%s", name);
                    overlay_dialog(TAG_AC_REVOKE, &(ov_dialog){ .title = TR(meDevicesRevokeTitle), .body = TR(mineDevicesRevokeBody),
                                                               .ok = TR(meDevicesRevoke), .icon = "dpUserMinus", .danger = true });
                }
            }
        }
        if (nother > 0) {
            set_hint(ui, TR(v4DevicesOthersFooter));
            bool busy = bridge_acct_busy(BR(), BACCT_OP_REVOKE_OTHERS);
            if (set_row(ui, "acct:revoke-all", &(set_row_opts){ .icon = "logout", .label = busy ? TR(meDevicesRevoking) : TR(usRevokeOthers), .danger = true, .disabled = busy }))
                overlay_dialog(TAG_AC_REVOKE_ALL, &(ov_dialog){ .title = TR(usRevokeOthersTitle), .body = TR(mineDevicesRevokeBody),
                                                               .ok = TR(meDevicesRevoke), .icon = "logout", .danger = true });
        }
    }
    set_gap(ui);
    if (set_row(ui, "acct:to-history", &(set_row_opts){ .icon = "dpList", .label = TR(meHistoryTitle), .chevron = true })) page_settings_push(SET_HISTORY);
    set_hint(ui, TR(meDevicesNote));
}

/* ------------------------------------------------------------------ 登录记录 */
static const char *method_name(const char *m) {
    if (!strcmp(m, "password")) return TR(mineHistoryMethodPassword);
    if (!strcmp(m, "qr") || !strcmp(m, "qr_code")) return TR(mineHistoryMethodQr);
    if (!strcmp(m, "refresh") || !strcmp(m, "token_refresh")) return TR(mineHistoryMethodRefresh);
    if (!strcmp(m, "sms")) return TR(mineHistoryMethodSms);
    if (!strcmp(m, "websocket")) return TR(mineHistoryMethodWebsocket);
    return TR(mineHistoryMethodUnknown);
}
void set_build_history(cui_ctx *ui) {
    const vm_history *h = bridge_acct_history(BR());
    bool retry = false;
    if (h->state == VM_LOAD_LOADING || h->state == VM_LOAD_NONE) {
        if (h->state == VM_LOAD_NONE) bridge_acct_history_load(BR(), false);
        loading_row(ui, "acct:hist-loading", TR(meLoading));
        return;
    }
    if (h->state == VM_LOAD_FAILED) {
        failed_row(ui, "acct:hist-retry", TR(meLoadFailed), &retry);
        if (retry) bridge_acct_history_load(BR(), false);
        return;
    }
    if (h->count == 0) {
        line(ui, TR(meHistoryEmpty), P.text2, true);
        set_hint(ui, TR(mineHistoryEmptyHint));
        return;
    }
    if (h->failures > 0) {
        char t[200];
        TRF(t, v4HistoryFailedNote, UI_ARG_INT("count", h->failures));
        set_hint(ui, t);
        if (set_row(ui, "acct:hist-pw", &(set_row_opts){ .icon = "dpKey", .label = TR(mePasswordTitle), .chevron = true })) page_settings_push(SET_PASSWORD);
    }
    for (int i = 0; i < h->count; i++) {
        const vm_login *v = &h->items[i];
        char id[24], tm[40], sub[260];
        snprintf(id, sizeof id, "acct:hist:%d", i);
        fmt_time(v->login_ms, tm, sizeof tm);
        snprintf(sub, sizeof sub, "%s%s%s · %s", method_name(v->method), v->ip[0] ? " · " : "", v->ip, v->success ? TR(meHistorySuccess) : v->failure[0] ? v->failure : TR(meHistoryFailed));
        set_row(ui, id, &(set_row_opts){ .icon = v->success ? "dpMonitor" : "alert", .label = v->device[0] ? v->device : TR(meHistoryUnknownDevice),
                                         .sub = sub, .value = tm, .danger = !v->success });
    }
    if (h->more_loading) loading_row(ui, "acct:hist-more-loading", TR(meLoading));
    else if (h->has_more) {
        if (set_row(ui, "acct:hist-more", &(set_row_opts){ .label = h->more_failed ? TR(meRetry) : TR(meHistoryLoadMore), .accent = true })) bridge_acct_history_load(BR(), true);
    } else set_hint(ui, TR(meHistoryNoMore));
}

/* ------------------------------------------------------------------ 删除账号 */
void set_build_deactivate(cui_ctx *ui) {
    cui_column(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 14, .gap = 6) {
        cui_text_ex(ui, TR(mineDeactivateWarningTitle), &(cui_text_opts){ .font = F_SEMI, .size = 16, .color = P.danger, .width = CUI_PX(SET_W - 44) });
        cui_text_ex(ui, TR(mineDeactivateWarningBody), &(cui_text_opts){ .font = F_REG, .size = 14, .color = P.text2, .width = CUI_PX(SET_W - 44), .line_height = 1.45f });
    }
    set_hint(ui, TR(meDeactivateWarning));
    bool busy = bridge_acct_busy(BR(), BACCT_OP_DELETE);
    cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
        bool a = del_agree;
        if (ui_switch_row(ui, "acct:del-agree", TR(mineDeactivateAgree), &a, busy)) del_agree = a;
        set_dbg_put("acct:del-agree", cui_last_rect(ui));
    }
    char prompt[160];
    TRF(prompt, mineDeactivateInputPrompt, UI_ARG_STR("phrase", TR(meDeactivateConfirmPhrase)));
    field_row(ui, "acct:del-phrase", del_phrase, sizeof del_phrase, prompt, NULL, NULL, false, NULL);
    bool ready = del_agree && !strcmp(del_phrase, TR(meDeactivateConfirmPhrase)) && !busy;
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 8, .pad_bottom = 14) {
        if (set_btn(ui, "acct:del-submit", busy ? TR(meSubmitting) : TR(usDeactivateSubmit), "trash", UI_BTN_DANGER, !ready))
            overlay_dialog(TAG_AC_DELETE, &(ov_dialog){ .title = TR(usDeactivateConfirmTitle), .body = TR(usDeactivateConfirmBody),
                                                       .ok = TR(meDeactivateConfirm), .icon = "trash", .danger = true });
    }
}

/* ------------------------------------------------------------------ 反馈 */
static const char *CATS[4] = { "experience", "feature", "performance", "other" };
void set_build_feedback(cui_ctx *ui) {
    if (!fb_ready) fb_ready = ed_view_init(&fb_ed, BACCT_FEEDBACK_MAX * 4, 6);
    if (fb_done) {
        cui_column(ui, .width = CUI_FILL, .pad = 22, .align = CUI_ALIGN_CENTER) { icon_c(ui, "dpCheckCircle", RECT(0, 0, 48, 48), 48, P.success); }
        line(ui, TR(usFeedbackSubmitted), P.text, true);
        set_hint(ui, TR(meFeedbackSuccess));
        cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_top = 8) {
            if (set_btn(ui, "acct:fb-again", TR(usFeedbackContinue), NULL, UI_BTN_ACCENT, false)) clear_drafts();
        }
        return;
    }
    bool busy = bridge_acct_busy(BR(), BACCT_OP_FEEDBACK);
    set_sec(ui, TR(v4FeedbackCategory));
    const char *cats[4] = { TR(v4FeedbackCategoryExperience), TR(v4FeedbackCategoryFeature), TR(v4FeedbackCategoryPerformance), TR(v4FeedbackCategoryOther) };
    cui_column(ui, .id = "acct:fb-cat-box", .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_bottom = 6) {
        ui_segmented(ui, "acct:fb-cat", cats, 4, &fb_cat, NULL, CUI_FILL);
    }
    set_dbg_put("acct:fb-cat", cui_get_rect(ui, cui_make_id(ui, "acct:fb-cat-box")));
    set_sec(ui, TR(meFeedbackContent));
    if (fb_ready) {
        ed_view_style est = ed_view_default_style(ui, TR(meFeedbackEmpty));
        ed_view_update(&fb_ed, ui, &est);
        cui_column(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22) {
            cui_column(ui, .id = "acct:fb-box", .width = CUI_FILL, .pad = 10, .radius = 10, .bg = P.bg2) {
                ed_view_build(&fb_ed, ui, "acct:fb-content", CUI_FILL, &est);
            }
        }
        cui_rect br_ = cui_get_rect(ui, cui_make_id(ui, "acct:fb-box"));
        set_dbg_put("acct:fb-box", br_);
        int n = cps(editor_text(&fb_ed.ed));
        if (n > 0) fb_empty_err = false;
        char cnt[40];
        snprintf(cnt, sizeof cnt, "%d/%d", n, BACCT_FEEDBACK_MAX);
        cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 4) {
            cui_text_ex(ui, fb_empty_err ? TR(meFeedbackEmpty) : n > BACCT_FEEDBACK_MAX ? TR(meFeedbackTooLong) : "",
                        &(cui_text_opts){ .font = F_REG, .size = 12, .color = P.danger, .width = CUI_FILL });
            cui_text_ex(ui, cnt, &(cui_text_opts){ .font = F_REG, .size = 12, .color = n > BACCT_FEEDBACK_MAX ? P.danger : P.text3 });
        }
    }
    field_row(ui, "acct:fb-contact", fb_contact, sizeof fb_contact, TR(meFeedbackContact), NULL, NULL, false, NULL);
    char st[100];
    TRF(st, v4FeedbackScreenshots, UI_ARG_INT("count", FB_MAX_SHOTS));
    set_sec(ui, st);
    for (int i = 0; i < fb_nshots; i++) {
        char id[24];
        snprintf(id, sizeof id, "acct:fb-shot:%d", i);
        const char *base = strrchr(fb_shots[i], '/');
        const char *bs = strrchr(fb_shots[i], '\\');
        if (bs && (!base || bs > base)) base = bs;
        if (set_row(ui, id, &(set_row_opts){ .icon = "image", .label = base ? base + 1 : fb_shots[i], .value = TR(v4PrivacyExceptionsRemove) })) {
            memmove(fb_shots[i], fb_shots[i + 1], sizeof fb_shots[0] * (size_t)(fb_nshots - i - 1));
            fb_nshots--;
            break;
        }
    }
    if (fb_nshots < FB_MAX_SHOTS && set_row(ui, "acct:fb-add", &(set_row_opts){ .icon = "plus", .label = TR(v4FeedbackAddScreenshot), .accent = true })) {
        const settings_ops *o = set_ops();
        if (o->pick_image && o->pick_image(TR(v4FeedbackAddScreenshot), fb_path_scratch, sizeof fb_path_scratch) && strlen(fb_path_scratch) < sizeof fb_shots[0])
            snprintf(fb_shots[fb_nshots++], sizeof fb_shots[0], "%s", fb_path_scratch);
    }
    set_gap(ui);
    cui_column(ui, .width = CUI_FILL, .pad_left = 12, .pad_right = 12) {
        bool lg = fb_log;
        if (ui_switch_row(ui, "acct:fb-log", TR(v4FeedbackAttachLog), &lg, false)) fb_log = lg;
        set_dbg_put("acct:fb-log", cui_last_rect(ui));
    }
    set_hint(ui, TR(v4FeedbackAttachLogFooter));
    set_hint(ui, TR(v4FeedbackDeviceInfo));
    cui_row(ui, .width = CUI_FILL, .pad_left = 22, .pad_right = 22, .pad_top = 6, .pad_bottom = 14) {
        if (set_btn(ui, "acct:fb-submit", busy ? TR(meSubmitting) : TR(meFeedbackSubmit), NULL, UI_BTN_ACCENT, busy)) {
            const char *txt = fb_ready ? editor_text(&fb_ed.ed) : "";
            int n = cps(txt);
            fb_empty_err = n < 1;
            if (n >= 1 && n <= BACCT_FEEDBACK_MAX) {
                char log[1100] = "";
                const settings_ops *o = set_ops();
                if (fb_log && o->log_export) {
                    char dir[900];
                    if (plat_data_dir(dir, sizeof dir)) {
                        snprintf(log, sizeof log, "%s/feedback-logs.zip", dir);
                        if (o->log_export(log, 7) != 0) {
                            plat_remove_file(log);   /* 导出失败可能留下半个 zip */
                            log[0] = 0;
                        }
                    }
                }
                const char *shots[FB_MAX_SHOTS];
                for (int i = 0; i < fb_nshots; i++) shots[i] = fb_shots[i];
                if (!bridge_acct_feedback(BR(), txt, fb_contact, CATS[fb_cat < 0 || fb_cat > 3 ? 3 : fb_cat], shots, fb_nshots, log[0] ? log : NULL, NULL))
                    overlay_toast(TR(usFeedbackFailed), 0);
            }
        }
    }
}

/* ------------------------------------------------------------------ 用户协议 */
void set_build_agreement(cui_ctx *ui) {
    bridge_acct_agreement_load(BR());
    const vm_agreement *a = bridge_acct_agreement(BR());
    bool retry = false;
    if (a->state == VM_LOAD_READY) {
        if (!a->configured) {
            line(ui, TR(meLegalUnconfigured), P.text, false);
            set_hint(ui, TR(meLegalUnconfiguredBody));
            return;
        }
        if (a->title) set_sec(ui, a->title);
        set_text_paragraphs(ui, a->text);
        return;
    }
    if (a->state == VM_LOAD_FAILED) {
        failed_row(ui, "acct:agr-retry", TR(authAgreementLoadFailed), &retry);
        if (retry) {
            bridge_acct_agreement_retry(BR());
        }
        return;
    }
    loading_row(ui, "acct:agr-loading", TR(authAgreementLoading));
}
