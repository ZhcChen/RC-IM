/* cui_shot 场景（022 T050 账号部分）：资料与换头像、改密码、登录设备与下线、登录记录分页、删除账号、反馈、用户协议。
 * 夹具 t050.json 的 "account" 块，界面简体中文。设置弹窗用 page_settings_open 直接打开；断言走 bridge_account 视图模型与假核心的命令记录。 */
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "bridge_account.h"
#include "bridge_subscription.h"
#include "fake/fake_core.h"
#include "i18n/i18n.h"
#include "pages/pages.h"
#include "paths.h"
#include "shot_host.h"
#include "ui/overlay.h"

static const shot_host *H;
static fake_core *FK;
static bridge *BR;
static const char *SC = "";
#define EXPECT(cond)                         \
    do {                                     \
        if (!(cond)) H->fail(SC, #cond);     \
    } while (0)

static void click_at(float x, float y) {
    cui_input_mouse_move(H->ui, x, y);
    H->frames(2);
    cui_input_mouse_button(H->ui, CUI_MOUSE_LEFT, true);
    H->frames(1);
    cui_input_mouse_button(H->ui, CUI_MOUSE_LEFT, false);
    H->frames(3);
}
static bool click(const char *name) {
    H->frames(2);
    cui_rect r;
    if (!settings_debug_rect(name, &r)) {
        fprintf(stderr, "  设置页没有控件 %s\n", name);
        return false;
    }
    for (int i = 0; i < 14 && (r.y + r.h > 725 || r.y < 90); i++) {
        cui_input_mouse_move(H->ui, 640, 400);
        cui_input_scroll(H->ui, 0, r.y < 90 ? 3 : -3);
        H->frames(3);
        settings_debug_rect(name, &r);
    }
    click_at(r.x + r.w / 2, r.y + r.h / 2);
    return true;
}
static bool has(const char *name) { return settings_debug_rect(name, NULL); }
static void wait_s(float s) {
    for (float t = 0; t < s; t += 0.05f) H->frames(3);
}
static void wait_toast_gone(void) {
    for (int i = 0; i < 200 && overlay_debug_toast(H->ui); i++) H->frames(3);
}
static bool dialog_ok(void) {
    cui_rect card, ok, cancel, check;
    overlay_debug_dialog_rects(&card, &ok, &cancel, &check);
    if (!overlay_is_open() || ok.w <= 0) {
        fprintf(stderr, "  确认框没有打开\n");
        return false;
    }
    click_at(ok.x + ok.w / 2, ok.y + ok.h / 2);
    return true;
}
static void type_into(const char *name, const char *text) {
    if (!click(name)) return;
    cui_input_key(H->ui, CUI_KEY_A, true, CUI_MOD_PRIMARY);
    H->frames(1);
    cui_input_key(H->ui, CUI_KEY_A, false, CUI_MOD_PRIMARY);
    H->frames(2);
    cui_input_key(H->ui, CUI_KEY_BACKSPACE, true, 0);
    H->frames(1);
    cui_input_key(H->ui, CUI_KEY_BACKSPACE, false, 0);
    H->frames(2);
    if (text[0]) cui_input_text(H->ui, text);
    H->frames(3);
}
static void begin(int page) {
    ui_i18n_set_lang(UI_LANG_ZH);
    bridge_relabel(BR);
    H->frames(10);
    page_settings_open(page);
    wait_s(0.8f);
}
static char PICKED[1100];
static bool fake_pick(const char *title, char *out, size_t cap) {
    (void)title;
    snprintf(out, cap, "%s", PICKED);
    return true;
}
static double CROP_ARGS[3];
static int CROP_CALLS;
static bool fake_crop(const char *src, double cx, double cy, double side, char *out, size_t cap) {
    (void)src;
    CROP_ARGS[0] = cx;
    CROP_ARGS[1] = cy;
    CROP_ARGS[2] = side;
    CROP_CALLS++;
    snprintf(out, cap, "avatar-cropped.jpg");
    return true;
}
static int fake_log(const char *zip, int days) {
    (void)zip;
    (void)days;
    return 0;
}

static void sc_profile_password(void) {
    static const settings_ops OPS = { NULL, NULL, NULL, NULL, fake_log, NULL, fake_pick, fake_crop };
    page_settings_set_ops(&OPS);
    char adir[1024];
    chatly_assets_dir(adir, sizeof adir);   /* 不依赖当前目录（make desktop.test 不在 build 目录下运行） */
    snprintf(PICKED, sizeof PICKED, "%s/photo_parcel.png", adir);
    begin(SET_HOME);
    EXPECT(click("me"));   /* 资料卡进资料页 */
    wait_s(0.6f);
    EXPECT(page_settings_page() == SET_PROFILE && has("acct:nick") && has("acct:save"));
    H->shot("t050a_01_profile");
    type_into("acct:nick", "");
    EXPECT(click("acct:save"));
    H->frames(2);
    H->shot("t050a_02_profile_nick_empty");
    EXPECT(fake_core_acct_calls(FK, 1) == 0);
    type_into("acct:nick", "陈运营");
    EXPECT(click("acct:save"));
    wait_s(0.6f);
    EXPECT(fake_core_acct_calls(FK, 1) == 1 && !strcmp(fake_core_acct_text(FK, 0), "陈运营"));
    wait_toast_gone();
    EXPECT(click("acct:avatar-change"));
    wait_s(0.3f);
    EXPECT(has("acct:crop") && has("acct:crop-use") && fake_core_acct_calls(FK, 2) == 0);   /* 先裁剪，确认后才上传 */
    H->shot("t050a_01b_crop");
    cui_rect cr;
    settings_debug_rect("acct:crop", &cr);
    EXPECT(click("acct:crop-in"));
    EXPECT(click("acct:crop-in"));
    H->shot("t050a_01c_crop_zoomed");
    click_at(cr.x + 140, cr.y + 140);   /* 拖动：按下、移动、松开 */
    cui_input_mouse_button(H->ui, CUI_MOUSE_LEFT, true);
    H->frames(2);
    for (int i = 1; i <= 6; i++) {
        cui_input_mouse_move(H->ui, cr.x + 140 - i * 10, cr.y + 140 - i * 8);
        H->frames(2);
    }
    cui_input_mouse_button(H->ui, CUI_MOUSE_LEFT, false);
    H->frames(3);
    H->shot("t050a_01d_crop_dragged");
    EXPECT(click("acct:crop-use"));
    wait_s(0.6f);
    EXPECT(CROP_CALLS == 1 && CROP_ARGS[2] < 0.7 && CROP_ARGS[2] > 0.5);   /* 放大两次：1/1.25² = 0.64 */
    EXPECT(CROP_ARGS[0] > 0.5 && CROP_ARGS[1] > 0.5);                     /* 往左上拖，取景中心移向右下 */
    EXPECT(fake_core_acct_calls(FK, 2) == 1 && !strcmp(fake_core_acct_text(FK, 4), "avatar-cropped.jpg"));
    /* 取消：不上传 */
    EXPECT(click("acct:avatar-change"));
    wait_s(0.3f);
    EXPECT(click("acct:crop-cancel"));
    H->frames(3);
    EXPECT(!has("acct:crop") && has("acct:save") && fake_core_acct_calls(FK, 2) == 1);
    EXPECT(!page_settings_debug_crop_tex());   /* 取消即释放 */
    /* 打开裁剪框后直接退出资料页：预览纹理随即释放，不留到下次打开 */
    EXPECT(click("acct:avatar-change"));
    wait_s(0.3f);
    EXPECT(has("acct:crop") && page_settings_debug_crop_tex());
    page_settings_back();
    H->frames(3);
    EXPECT(!page_settings_debug_crop_tex());
    /* 账号入口 → 改密码 */
    page_settings_open(SET_ACCOUNT);
    wait_s(0.4f);
    H->shot("t050a_03_account");
    EXPECT(click("acct:password"));
    H->frames(3);
    EXPECT(page_settings_page() == SET_PASSWORD);
    EXPECT(click("acct:pw-submit"));
    H->frames(2);
    EXPECT(fake_core_acct_calls(FK, 3) == 0);   /* 旧密码为空：本地拦下 */
    H->shot("t050a_04_password_empty");
    type_into("acct:pw-old", "wrong-old");
    type_into("acct:pw-new", "newpass1");
    type_into("acct:pw-cf", "newpass2");
    EXPECT(click("acct:pw-submit"));
    H->frames(2);
    EXPECT(fake_core_acct_calls(FK, 3) == 0);   /* 两次不一致 */
    type_into("acct:pw-cf", "newpass1");
    EXPECT(click("acct:pw-submit"));
    wait_s(0.6f);
    EXPECT(fake_core_acct_calls(FK, 3) == 1 && has("acct:pw-msg"));   /* 旧密码错 */
    H->shot("t050a_05_password_wrong_old");
    type_into("acct:pw-old", "secreto1");
    EXPECT(click("acct:pw-submit"));
    wait_s(0.6f);
    EXPECT(!strcmp(fake_core_acct_text(FK, 6), "newpass1") && has("acct:pw-done"));
    H->shot("t050a_06_password_done");
    page_settings_close();
    page_settings_set_ops(NULL);
}

static void sc_devices_history(void) {
    begin(SET_DEVICES);
    EXPECT(bridge_acct_devices(BR)->count == 3 && bridge_acct_devices(BR)->items[0].current);
    EXPECT(has("acct:dev:dev-2") && has("acct:revoke-all"));
    H->shot("t050a_07_devices");
    EXPECT(click("acct:dev:dev-2"));
    EXPECT(overlay_is_open());
    EXPECT(dialog_ok());
    wait_s(0.8f);
    EXPECT(fake_core_acct_calls(FK, 5) == 1 && bridge_acct_devices(BR)->count == 2);
    EXPECT(click("acct:revoke-all"));
    EXPECT(dialog_ok());
    wait_s(0.8f);
    EXPECT(fake_core_acct_calls(FK, 6) == 1 && bridge_acct_devices(BR)->count == 1 && !has("acct:revoke-all"));
    H->shot("t050a_08_devices_after");
    page_settings_close();
    wait_toast_gone();
    /* 登录记录加载失败 → 重试 */
    fake_core_acct_fail_loads(FK, 1);
    begin(SET_HISTORY);
    wait_s(0.6f);
    EXPECT(bridge_acct_history(BR)->state == VM_LOAD_FAILED && has("acct:hist-retry"));
    H->shot("t050a_11_history_failed");
    EXPECT(click("acct:hist-retry"));
    wait_s(0.8f);
    EXPECT(bridge_acct_history(BR)->state == VM_LOAD_READY);
    page_settings_close();
    /* 登录记录：分页 */
    begin(SET_HISTORY);
    EXPECT(bridge_acct_history(BR)->count == BACCT_HISTORY_PAGE && bridge_acct_history(BR)->has_more && bridge_acct_history(BR)->failures >= 1);
    H->shot("t050a_09_history");
    EXPECT(click("acct:hist-more"));
    wait_s(0.8f);
    EXPECT(bridge_acct_history(BR)->count == 25 && !bridge_acct_history(BR)->has_more);
    H->shot("t050a_10_history_all");
    page_settings_close();
}

static void sc_delete_feedback_agreement(void) {
    static const settings_ops OPS = { NULL, NULL, NULL, NULL, fake_log, NULL, fake_pick, fake_crop };
    page_settings_set_ops(&OPS);
    begin(SET_DEACTIVATE);
    H->shot("t050a_12_deactivate");
    EXPECT(click("acct:del-submit"));
    EXPECT(fake_core_acct_calls(FK, 8) == 0);   /* 没勾选、没输入确认语：按钮不可用 */
    EXPECT(click("acct:del-agree"));
    type_into("acct:del-phrase", TR(meDeactivateConfirmPhrase));
    H->shot("t050a_13_deactivate_ready");
    EXPECT(click("acct:del-submit"));
    EXPECT(overlay_is_open());
    H->shot("t050a_14_deactivate_confirm");
    EXPECT(dialog_ok());
    wait_s(0.8f);
    EXPECT(fake_core_acct_calls(FK, 8) == 1 && fake_core_acct_value(FK, 2) == 1);
    page_settings_close();
    /* 反馈 */
    begin(SET_FEEDBACK);
    H->shot("t050a_15_feedback");
    EXPECT(click("acct:fb-submit"));
    H->frames(2);
    EXPECT(fake_core_acct_calls(FK, 9) == 0);   /* 正文为空 */
    EXPECT(click("acct:fb-box"));
    cui_input_text(H->ui, "界面很好，但是搜索偏慢");
    H->frames(3);
    type_into("acct:fb-contact", "ops@example.com");
    snprintf(PICKED, sizeof PICKED, "shot1.png");
    EXPECT(click("acct:fb-add"));
    H->frames(3);
    EXPECT(click("acct:fb-log"));
    H->shot("t050a_16_feedback_filled");
    EXPECT(click("acct:fb-submit"));
    wait_s(1.0f);
    EXPECT(fake_core_acct_calls(FK, 9) == 1 && fake_core_acct_value(FK, 0) == 1 && fake_core_acct_text(FK, 2)[0]);
    EXPECT(fake_core_acct_text(FK, 5)[0]);
    EXPECT(has("acct:fb-again"));
    H->shot("t050a_17_feedback_done");
    page_settings_close();
    /* 用户协议 */
    begin(SET_AGREEMENT);
    EXPECT(bridge_acct_agreement(BR)->state == VM_LOAD_READY && bridge_acct_agreement(BR)->configured);
    H->shot("t050a_18_agreement");
    page_settings_close();
    page_settings_set_ops(NULL);
}

/* 订阅与兑换（023）：设置首页有入口；已有套餐列表；输入非法码、不存在的码、失败码、顺延、新套餐（长期）与重复兑换 */
static void sc_subscription(void) {
    static const settings_ops OPS = { NULL, NULL, NULL, NULL, fake_log, NULL, fake_pick, fake_crop };
    page_settings_set_ops(&OPS);
    begin(SET_HOME);
    char rid[24];
    snprintf(rid, sizeof rid, "row:%d", SET_SUBSCRIPTION);
    EXPECT(click(rid));
    wait_s(0.5f);
    EXPECT(page_settings_page() == SET_SUBSCRIPTION && has("sub:plan:pro") && has("sub:code") && has("sub:redeem"));
    H->shot("t050b_01_subscription");
    type_into("sub:code", "ab");   /* 太短：核心按格式不合法结束 */
    EXPECT(click("sub:redeem"));
    wait_s(0.6f);
    EXPECT(fake_core_sub_last_reason(FK) == CC_REDEEM_INVALID_FORMAT && has("sub:msg"));
    H->shot("t050b_02_invalid");
    type_into("sub:code", "nope-1234");
    EXPECT(click("sub:redeem"));
    wait_s(0.6f);
    EXPECT(fake_core_sub_last_reason(FK) == CC_REDEEM_NOT_FOUND);
    type_into("sub:code", "usedup01");
    EXPECT(click("sub:redeem"));
    wait_s(0.6f);
    EXPECT(fake_core_sub_last_reason(FK) == CC_REDEEM_EXHAUSTED);
    type_into("sub:code", "later001");
    EXPECT(click("sub:redeem"));
    wait_s(0.6f);
    EXPECT(fake_core_sub_last_reason(FK) == CC_REDEEM_NOT_STARTED);
    H->shot("t050b_03_not_started");
    type_into("sub:code", "slowdown");
    EXPECT(click("sub:redeem"));
    wait_s(0.6f);
    EXPECT(fake_core_sub_last_reason(FK) == CC_REDEEM_RATE_LIMITED);
    type_into("sub:code", "pro3-0day");   /* 带连字符、小写：规范化后 PRO30DAY，在专业版上顺延 */
    EXPECT(click("sub:redeem"));
    wait_s(0.6f);
    EXPECT(fake_core_sub_last_reason(FK) == CC_REDEEM_OK && fake_core_sub_calls(FK) == 6);
    H->shot("t050b_04_extended");
    type_into("sub:code", "teamforever");   /* 新套餐，长期 */
    EXPECT(click("sub:redeem"));
    wait_s(0.6f);
    EXPECT(has("sub:plan:team") && bridge_sub_list(BR)->count == 2);
    H->shot("t050b_05_permanent");
    type_into("sub:code", "teamforever");   /* 已兑换过 */
    EXPECT(click("sub:redeem"));
    wait_s(0.6f);
    EXPECT(fake_core_sub_last_reason(FK) == CC_REDEEM_ALREADY_REDEEMED);
    page_settings_close();
    page_settings_set_ops(NULL);
}

static const struct { const char *name; void (*fn)(void); } SCN[] = {
    { "t050a_profile_password", sc_profile_password },
    { "t050a_devices_history", sc_devices_history },
    { "t050a_delete_feedback_agreement", sc_delete_feedback_agreement },
    { "t050b_subscription", sc_subscription },
};
int account_scene_count(void) { return (int)(sizeof SCN / sizeof SCN[0]); }
const char *account_scene_name(int i) { return SCN[i].name; }
void account_scene_run(int i, const shot_host *h, struct fake_core *fk, struct bridge *br) {
    H = h;
    FK = fk;
    BR = br;
    SC = SCN[i].name;
    SCN[i].fn();
    ui_i18n_set_lang(UI_LANG_ES);
}
