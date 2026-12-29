/* cui_shot 场景（022 T050 服务端部分）：通知（服务端开关、一键重置）、隐私（规则、例外名单与选人）、翻译、隐私政策。
 * 夹具 t050.json（t040.json + "user_settings"），界面简体中文。设置弹窗直接用 page_settings_open 打开，用 settings_debug_rect
 * 取上一帧矩形再点；断言走 bridge_us（视图模型）与假核心的命令计数、失败注入。 */
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "bridge_usersettings.h"
#include "fake/fake_core.h"
#include "i18n/i18n.h"
#include "pages/pages.h"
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
    for (int i = 0; i < 12 && (r.y + r.h > 725 || r.y < 90); i++) {   /* 不在弹窗可见区：滚进来 */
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
static bool toast_is(const char *t) {
    const char *now = overlay_debug_toast(H->ui);
    if (now && !strcmp(now, t)) return true;
    fprintf(stderr, "  toast「%s」，期望「%s」\n", now ? now : "(无)", t);
    return false;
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
static void begin(int page) {
    ui_i18n_set_lang(UI_LANG_ZH);
    bridge_relabel(BR);
    H->frames(10);
    page_settings_open(page);
    wait_s(0.8f);   /* 假核心 op_delay 0.2 秒：加载完成 */
}
static const vm_usersettings *V(void) { return bridge_us(BR); }

/* 通知：服务端开关乐观更新与“保存中”、失败回滚提示、一键重置确认 */
static void sc_notify(void) {
    begin(SET_NOTIFY);
    EXPECT(V()->supported == 1 && V()->notify_private && V()->notify_group && V()->notify_preview);
    EXPECT(has("us:notify_private") && has("us:notify_group") && has("us:notify_reset"));
    H->shot("t050s_01_notify");
    EXPECT(click("us:notify_private"));
    H->frames(2);
    EXPECT(!V()->notify_private && (V()->pending & BUS_F_NOTIFY_PRIVATE));   /* 立即显示新值，在途显示“保存中” */
    H->shot("t050s_02_notify_saving");
    wait_s(0.6f);
    EXPECT(!V()->notify_private && !V()->pending);
    EXPECT(fake_core_us_calls(FK, 1) == 1);
    /* 失败：回滚并提示 */
    fake_core_us_fail(FK, 1, 500);
    EXPECT(click("us:notify_group"));
    H->frames(2);
    EXPECT(!V()->notify_group);
    wait_s(0.6f);
    EXPECT(V()->notify_group && !V()->pending);
    EXPECT(toast_is(TR(usSaveFailed)));
    H->shot("t050s_03_notify_rollback");
    wait_toast_gone();
    /* 一键重置 */
    EXPECT(click("us:notify_reset"));
    EXPECT(overlay_is_open());
    H->shot("t050s_04_notify_reset_confirm");
    EXPECT(dialog_ok());
    wait_s(0.6f);
    EXPECT(V()->notify_private && fake_core_us_calls(FK, 2) == 1);
    EXPECT(toast_is(TR(v4NotificationsResetDone)));
    page_settings_close();
}

/* 隐私：规则单选、按手机号找到我、已读回执、例外名单（删除、选人添加并从另一张表移走） */
static void sc_privacy(void) {
    begin(SET_PRIVACY);
    EXPECT(V()->phone == BUS_VIS_CONTACTS && V()->friend_req == 0);
    EXPECT(has("us:phone") && has("us:last_seen") && has("us:discoverable") && has("us:read_receipts") && has("us:exc:1"));
    H->shot("t050s_05_privacy");
    EXPECT(click("us:phone"));
    EXPECT(has("us:phone:radio"));
    cui_rect r;
    settings_debug_rect("us:phone:radio", &r);
    click_at(r.x + 60, r.y + 38 * 2 + 19);   /* 没有人 */
    H->frames(2);
    EXPECT(V()->phone == BUS_VIS_NOBODY && (V()->pending & BUS_F_PHONE));
    H->shot("t050s_06_privacy_radio");
    wait_s(0.6f);
    EXPECT(V()->phone == BUS_VIS_NOBODY && !V()->pending);
    EXPECT(click("us:discoverable"));
    wait_s(0.6f);
    EXPECT(!V()->discoverable);
    fake_core_us_fail(FK, 1, 500);
    EXPECT(click("us:read_receipts"));
    wait_s(0.6f);
    EXPECT(V()->read_receipts && toast_is(TR(usSaveFailed)));   /* 回滚 */
    wait_toast_gone();
    /* 输入状态：本机偏好（服务端用户设置没有该字段），默认开；切换后写入核心偏好 */
    EXPECT(has("us:typing_status") && g_ui.rt->prefs.typing_status);
    EXPECT(click("us:typing_status"));
    H->frames(4);
    EXPECT(!g_ui.rt->prefs.typing_status);
    EXPECT(click("us:typing_status"));
    H->frames(4);
    EXPECT(g_ui.rt->prefs.typing_status);
    /* 例外名单 */
    const vm_us_exc *e = bridge_us_exc(BR, 1);
    EXPECT(e->state == VM_LOAD_READY && e->n_always == 1 && e->n_never == 1);
    EXPECT(click("us:exc:1"));
    wait_s(0.4f);
    EXPECT(page_settings_page() == SET_PRIVACY_EXC && has("us:exc-a:0") && has("us:exc-n:0"));
    H->shot("t050s_07_exceptions");
    EXPECT(click("us:exc-a:0"));   /* 移除“总是允许”里的人 */
    wait_s(0.6f);
    EXPECT(bridge_us_exc(BR, 1)->n_always == 0 && bridge_us_exc(BR, 1)->n_never == 1);
    EXPECT(click("us:exc-add-a"));
    wait_s(0.4f);
    EXPECT(page_settings_page() == SET_PRIVACY_PICK && has("us:pick:0"));
    H->shot("t050s_08_picker");
    for (int i = 0; i < 6; i++) {   /* 全选联系人：从“从不允许”里的 u-jorge-user 会被移走 */
        char id[24];
        snprintf(id, sizeof id, "us:pick:%d", i);
        if (has(id)) click(id);
    }
    EXPECT(click("us:pick-done"));
    wait_s(0.6f);
    EXPECT(page_settings_page() == SET_PRIVACY_EXC);
    e = bridge_us_exc(BR, 1);
    EXPECT(e->n_always >= 1 && e->n_never == 0);
    H->shot("t050s_09_exceptions_saved");
    /* 保存失败：名单不变并提示 */
    fake_core_us_fail(FK, 1, 500);
    int before = e->n_always;
    EXPECT(click("us:exc-a:0"));
    wait_s(0.6f);
    EXPECT(bridge_us_exc(BR, 1)->n_always == before && toast_is(TR(usSaveFailed)));
    page_settings_close();
}

/* 翻译与隐私政策 */
static void sc_translate_policy(void) {
    begin(SET_TRANSLATE);
    EXPECT(!V()->tr_receive && V()->tr_keep && V()->n_skip == 1 && !V()->tr_target[0]);
    H->shot("t050s_10_translate");
    EXPECT(click("us:tr_receive"));
    wait_s(0.6f);
    EXPECT(V()->tr_receive);
    EXPECT(click("us:tr_target"));
    cui_rect r;
    EXPECT(has("us:tr_target:radio"));
    settings_debug_rect("us:tr_target:radio", &r);
    click_at(r.x + 60, r.y + 38 * 2 + 19);   /* 英语 */
    wait_s(0.6f);
    EXPECT(!strcmp(V()->tr_target, "en"));
    EXPECT(click("us:tr_skip:es"));
    wait_s(0.6f);
    EXPECT(V()->n_skip == 2);
    EXPECT(click("us:tr_skip:zh"));
    wait_s(0.6f);
    EXPECT(V()->n_skip == 1 && !strncmp(V()->tr_skip[0], "es", 2));
    H->shot("t050s_11_translate_set");
    page_settings_close();
    /* 隐私政策：加载失败重试，再显示正文 */
    begin(SET_PRIVACY);
    fake_core_us_fail_loads(FK, 1);
    EXPECT(click("us:policy"));
    wait_s(0.6f);
    EXPECT(page_settings_page() == SET_PRIVACY_POLICY && has("us:policy-retry"));
    H->shot("t050s_12_policy_failed");
    EXPECT(click("us:policy-retry"));
    wait_s(0.6f);
    EXPECT(bridge_us_policy(BR)->state == VM_LOAD_READY && !has("us:policy-retry"));
    H->shot("t050s_13_policy");
    page_settings_close();
}

/* 权益（同 Android）：中文翻译未开通时目标语言与不翻译列表都没有中文；发送翻译未开通时没有“保留原文”；自动翻译设置页未开通时入口隐藏 */
static void sc_translate_entitlements(void) {
    char rid[24];
    snprintf(rid, sizeof rid, "row:%d", SET_TRANSLATE);
    fake_core_us_set_feature(FK, CC_FEAT_TRANSLATION_ZH, false);
    fake_core_us_set_feature(FK, CC_FEAT_SEND_TRANSLATION, false);
    begin(SET_TRANSLATE);
    EXPECT(page_settings_page() == SET_TRANSLATE && has("us:tr_target") && !has("us:tr_keep"));
    EXPECT(!has("us:tr_skip:zh") && has("us:tr_skip:en") && has("us:tr_skip:es"));
    EXPECT(click("us:tr_target"));
    cui_rect r;
    EXPECT(settings_debug_rect("us:tr_target:radio", &r));
    click_at(r.x + 60, r.y + 38 * 1 + 19);   /* 去掉中文后第二项是英语 */
    wait_s(0.6f);
    EXPECT(!strcmp(V()->tr_target, "en"));
    H->shot("t051_50_translate_no_zh");
    page_settings_close();
    fake_core_us_set_feature(FK, CC_FEAT_TRANSLATION_ZH, true);
    fake_core_us_set_feature(FK, CC_FEAT_SEND_TRANSLATION, true);
    begin(SET_TRANSLATE);
    EXPECT(has("us:tr_keep") && has("us:tr_skip:zh"));
    page_settings_close();
    fake_core_us_set_feature(FK, CC_FEAT_AUTO_TRANSLATE_SETTINGS, false);
    begin(SET_HOME);
    EXPECT(!has(rid));
    page_settings_open(SET_TRANSLATE);
    wait_s(0.3f);
    EXPECT(page_settings_page() != SET_TRANSLATE);
    H->shot("t051_51_translate_hidden");
    page_settings_close();
    fake_core_us_set_feature(FK, CC_FEAT_AUTO_TRANSLATE_SETTINGS, true);
    begin(SET_HOME);
    EXPECT(has(rid));
    page_settings_close();
}

static const struct { const char *name; void (*fn)(void); } SCN[] = {
    { "t050s_notify", sc_notify }, { "t050s_privacy", sc_privacy }, { "t050s_translate_policy", sc_translate_policy }, { "t051_translate_ent", sc_translate_entitlements },
};
int usersettings_scene_count(void) { return (int)(sizeof SCN / sizeof SCN[0]); }
const char *usersettings_scene_name(int i) { return SCN[i].name; }
void usersettings_scene_run(int i, const shot_host *h, struct fake_core *fk, struct bridge *br) {
    H = h;
    FK = fk;
    BR = br;
    SC = SCN[i].name;
    SCN[i].fn();
    ui_i18n_set_lang(UI_LANG_ES);
}
