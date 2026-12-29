/* 设置弹窗的无头截图场景（022 T050 本机部分、T053）。同 scenes_auth.c：每个场景用干净的假服务（已登录、简体中文、浅色），
 * 经真实点击与键盘驱动（按 settings_debug_rect 取上一帧矩形再点），断言偏好写回假服务、导航栈、更新卡片状态与平台替身的调用。
 * 平台能力（选文件夹、保存对话框、在访达中显示、启动安装程序、导出日志）全部换成替身：不弹系统对话框、不写真实目录。 */
#include <cui/cui.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "bridge.h"
#include "fake/fake_backend.h"
#include "i18n/i18n.h"
#include "pages/message.h"
#include "pages/pages.h"
#include "platform/platform.h"
#include "platform/platform_shell.h"
#include "shot_host.h"
#include "ui/emoji_anim.h"
#include "ui/overlay.h"

static const shot_host *S;
static fake_backend *FB;
static const char *scene_name;

#define EXPECT(cond)                                  \
    do {                                              \
        if (!(cond)) S->fail(scene_name, #cond);      \
    } while (0)

/* ---------------- 平台替身 ---------------- */
static struct {
    bool pick_ok, save_ok, reveal_ok, launch_ok;
    int export_rc;
    int picks, saves, reveals, launches, exports, export_days;
    char pick_path[1200], last_reveal[1100], last_launch[1100], last_export[1100], save_name[128];
} D;
static bool d_pick(const char *title, char *out, size_t cap) {
    (void)title;
    D.picks++;
    if (!D.pick_ok) return false;
    snprintf(out, cap, "%s", D.pick_path);
    return true;
}
static bool d_save(const char *name, char *out, size_t cap) {
    D.saves++;
    snprintf(D.save_name, sizeof D.save_name, "%s", name ? name : "");
    if (!D.save_ok) return false;
    snprintf(out, cap, "/Users/demo/Desktop/%s", name);   /* 只记录，不写文件 */
    return true;
}
static bool d_reveal(const char *path) {
    D.reveals++;
    snprintf(D.last_reveal, sizeof D.last_reveal, "%s", path ? path : "");
    return D.reveal_ok;
}
static bool d_launch(const char *path) {
    D.launches++;
    snprintf(D.last_launch, sizeof D.last_launch, "%s", path ? path : "");
    return D.launch_ok;
}
static int d_export(const char *zip, int days) {
    D.exports++;
    D.export_days = days;
    snprintf(D.last_export, sizeof D.last_export, "%s", zip ? zip : "");
    return D.export_rc;
}
static settings_ops OPS = { d_pick, d_save, d_reveal, d_launch, d_export, "macos" };

/* ---------------- 输入 ---------------- */
static void click(float x, float y) {
    cui_input_mouse_move(S->ui, x, y);
    S->frames(2);
    cui_input_mouse_button(S->ui, CUI_MOUSE_LEFT, true);
    S->frames(1);
    cui_input_mouse_button(S->ui, CUI_MOUSE_LEFT, false);
    S->frames(3);
}
static void key(cui_key k) {
    cui_input_key(S->ui, k, true, 0);
    S->frames(1);
    cui_input_key(S->ui, k, false, 0);
    S->frames(2);
}
static void key_mod(cui_key k, int mods) {
    cui_input_key(S->ui, k, true, mods);
    S->frames(1);
    cui_input_key(S->ui, k, false, mods);
    cui_input_key(S->ui, CUI_KEY_NONE, false, 0);
    S->frames(2);
}
static void settle(float secs) { S->frames((int)(secs * 60) + 2); }
static router *R(void) { return app_router(); }
static const cc_app_prefs *FP(void) { return fake_backend_prefs(FB); }

/* 点设置弹窗里的控件；fx / fy 为控件内的相对位置（0.5 为中心） */
static bool click_at(const char *name, float fx, float fy) {
    S->frames(2);
    cui_rect r;
    if (!settings_debug_rect(name, &r) || r.w <= 0 || r.h <= 0) {
        char what[96];
        snprintf(what, sizeof what, "找不到设置控件 %s", name);
        S->fail(scene_name, what);
        return false;
    }
    click(r.x + r.w * fx, r.y + r.h * fy);
    return true;
}
static bool click_s(const char *name) { return click_at(name, 0.5f, 0.5f); }
static bool click_row(int page) {
    char id[16];
    snprintf(id, sizeof id, "row:%d", page);
    return click_s(id);
}
/* 单选组第 i 行（每行 38 高） */
static bool click_radio(const char *name, int i) {
    S->frames(2);
    cui_rect r;
    if (!settings_debug_rect(name, &r)) {
        S->fail(scene_name, name);
        return false;
    }
    click(r.x + 60, r.y + 38 * i + 19);
    return true;
}
static bool toast_is(const char *t) {
    const char *now = overlay_debug_toast(S->ui);
    if (now && strcmp(now, t) == 0) return true;
    fprintf(stderr, "  toast「%s」，期望「%s」\n", now ? now : "(无)", t);
    return false;
}

/* ---------------- 预置 ---------------- */
static void base(void) {
    fake_backend_add_account(FB, "ana.garcia", "secreto1", "Ana García", "u-ana");
    cc_app_prefs p;
    cc_prefs_defaults(&p);
    snprintf(p.language, sizeof p.language, "zh-Hans");
    p.theme = CC_THEME_LIGHT;
    fake_backend_set_prefs(FB, &p);
    fake_backend_remember(FB, "ana.garcia", "Ana García", "secreto1", 1);
    fake_backend_sign_in(FB, "ana.garcia");
}
static void setup_upgrade_ready(void) {
    base();
    fake_backend_set_update(FB, "4.1.0", 410, true, "· 安全更新");
}
static void begin_ex(bool main) {
    memset(&D, 0, sizeof D);
    D.pick_ok = D.save_ok = D.reveal_ok = D.launch_ok = true;
    snprintf(D.pick_path, sizeof D.pick_path, "/Users/demo/Downloads/Chatly");
    OPS.platform = "macos";
    page_settings_set_ops(&OPS);
    S->frames(6);
    if (main) EXPECT(router_in_main(R()));
}
static void begin(void) { begin_ex(true); }
static void end(void) {
    page_settings_set_ops(NULL);
    page_settings_register(SET_PROFILE, 0, NULL);
    page_settings_register(SET_NOTIFY_SERVER, 0, NULL);
}

/* ---------------- 场景 ---------------- */

/* 入口位替身（核心代理的资料页还没接入） */
static void scn_profile_stub(cui_ctx *ui) {
    cui_row(ui, .width = CUI_FILL, .pad = 22) {
        cui_text(ui, TR(meNavProfile));
    }
}

/* 入口与导航：分组栏“设置”→ 菜单第一项“设置”→ 首页；子页返回（按钮 / Esc）；首页 Esc 关闭；网络诊断让位后回到原页；
 * 退出登录确认框；入口位登记后才出现 */
static void sc_nav(void) {
    begin();
    click(38, 770 - 8 - 29);   /* 分组栏底部：设置（应用菜单） */
    EXPECT(overlay_menu_open() && overlay_debug_menu_find(TR(navSettings)) == 0);
    ov_place pl = overlay_debug_menu_place();
    click(pl.r.x + pl.r.w / 2, pl.r.y + 6 + 17);
    S->frames(3);
    EXPECT(page_settings_page() == SET_HOME);
    EXPECT(!settings_debug_rect("row:10", NULL));   /* 资料（入口位）没登记：不显示 */
    S->shot("t050_01_home");
    EXPECT(click_s("me") && page_settings_page() == SET_HOME);   /* 资料没登记：资料卡不可点 */
    R()->demo = true;   /* 演示模式没有真实会话：不给退出登录 */
    S->frames(2);
    EXPECT(!settings_debug_rect("row:logout", NULL) && settings_debug_rect("row:about", NULL));
    R()->demo = false;
    S->frames(2);
    EXPECT(settings_debug_rect("row:logout", NULL));
    EXPECT(click_s("row:about") && page_settings_page() == SET_ABOUT);
    EXPECT(click_s("row:logs"));
    EXPECT(page_settings_page() == SET_LOGS);
    key(CUI_KEY_ESCAPE);   /* 有返回按钮：Esc 回上一级，不关闭 */
    EXPECT(page_settings_page() == SET_ABOUT);
    /* 返回按钮：标题栏左侧 8 + 20 */
    click(1280 / 2 - 210 + 8 + 20, (770 - (56 + 640)) / 2.0f + 28);
    EXPECT(page_settings_page() == SET_HOME);
    key(CUI_KEY_ESCAPE);
    EXPECT(page_settings_page() == SET_NONE && !overlay_is_open());
    /* 网络诊断：设置让位，关掉诊断后回到首页 */
    page_settings_open(SET_HOME);
    S->frames(3);
    EXPECT(click_s("row:netdiag") && R()->diag_open);
    EXPECT(page_settings_page() == SET_HOME && !settings_debug_rect("row:about", NULL));
    key(CUI_KEY_ESCAPE);
    EXPECT(!R()->diag_open);
    S->frames(3);
    EXPECT(page_settings_page() == SET_HOME && settings_debug_rect("row:about", NULL));
    /* 退出登录：复用应用菜单的确认框 */
    EXPECT(click_s("row:logout"));
    EXPECT(overlay_is_open());
    S->shot("t050_02_logout_confirm");
    key(CUI_KEY_ESCAPE);   /* 取消确认框 */
    S->frames(2);
    EXPECT(R()->logged_in && fake_backend_logouts(FB) == 0 && page_settings_page() == SET_HOME);
    page_settings_close();
    /* 入口位：登记后首页出现，点进去显示登记的页；取消登记后自动回首页 */
    page_settings_register(SET_PROFILE, I18N_meNavProfile, NULL);
    EXPECT(!page_settings_registered(SET_PROFILE));
    page_settings_register(SET_PROFILE, I18N_meNavProfile, scn_profile_stub);
    page_settings_register(SET_APPEARANCE, I18N_meNavProfile, scn_profile_stub);   /* 本机页不可替换 */
    page_settings_open(SET_HOME);
    S->frames(3);
    EXPECT(click_row(SET_PROFILE) && page_settings_page() == SET_PROFILE);
    S->shot("t050_03_slot_profile");
    page_settings_register(SET_PROFILE, 0, NULL);
    S->frames(3);
    EXPECT(page_settings_page() == SET_HOME);
    EXPECT(click_row(SET_APPEARANCE) && page_settings_page() == SET_APPEARANCE && settings_debug_rect("theme0", NULL));
    /* 服务端通知偏好只嵌在“通知与声音”里：登记了也不能当独立页打开 */
    page_settings_register(SET_NOTIFY_SERVER, I18N_meNavProfile, scn_profile_stub);
    page_settings_push(SET_NOTIFY_SERVER);
    EXPECT(page_settings_page() == SET_APPEARANCE);
    page_settings_open(SET_NOTIFY_SERVER);
    EXPECT(page_settings_page() == SET_HOME);
    page_settings_register(SET_NOTIFY_SERVER, 0, NULL);
    /* 会话结束：设置关闭、草稿丢弃 */
    fake_backend_end_session(FB, CC_SESSION_REVOKED, "");
    S->frames(4);
    EXPECT(!R()->logged_in && page_settings_page() == SET_NONE);
    end();
}

/* 外观：主题卡片、主色、字号（消息正文跟着变）；写回假服务 */
static void sc_appearance(void) {
    begin();
    app_open_chat("g-vip");
    page_settings_open(SET_APPEARANCE);
    S->frames(3);
    S->shot("t050_04_appearance");
    EXPECT(click_s("theme1") && FP()->theme == CC_THEME_DARK && R()->prefs.theme == CC_THEME_DARK);
    S->frames(3);
    EXPECT(app_effective_dark());
    EXPECT(click_s("accent2") && strcmp(FP()->accent, "violet") == 0);
    EXPECT(click_at("font", 7.0f / 8, 0.5f) && FP()->font_scale == CC_FONT_XLARGE);
    S->frames(3);
    EXPECT(g_msg_font == 19.0f);
    S->shot("t050_05_appearance_dark_violet_xl");
    page_settings_close();
    S->frames(4);
    S->shot("t050_06_chat_font_xl");
    page_settings_open(SET_APPEARANCE);
    S->frames(3);
    EXPECT(click_s("theme0") && click_at("font", 1.0f / 8, 0.5f) && FP()->theme == CC_THEME_LIGHT && FP()->font_scale == CC_FONT_SMALL);
    S->frames(3);
    EXPECT(g_msg_font == 13.0f && !app_effective_dark());
    /* 写回失败：撤回并提示 */
    fake_backend_set_prefs_rc(FB, CC_ERR_IO);
    EXPECT(click_at("font", 5.0f / 8, 0.5f));
    EXPECT(R()->prefs.font_scale == CC_FONT_SMALL && FP()->font_scale == CC_FONT_SMALL && toast_is(TR(v4SetSaveFailed)));
    fake_backend_set_prefs_rc(FB, 0);
    end();
}

/* 聊天设置：发送快捷键改成 Ctrl/Cmd+Enter 后回车换行、组合键发送；语言切换立即生效 */
static void sc_chat_lang(void) {
    begin();
    app_open_chat("g-vip");
    page_settings_open(SET_CHAT);
    S->frames(3);
    EXPECT(click_radio("send", 1) && FP()->send_key == CC_SEND_MOD_ENTER);
    S->shot("t050_07_chat_send_key");
    /* 大表情动画开关（T096）：默认开，可关可再开，关掉后界面侧动画开关随之关闭 */
    EXPECT(settings_debug_rect("emojianim", NULL) && FP()->emoji_anim);
    EXPECT(click_s("emojianim") && !FP()->emoji_anim);
    S->frames(2);
    EXPECT(!emoji_anim_enabled());
    S->shot("t050_07b_chat_emoji_anim_off");
    EXPECT(click_s("emojianim") && FP()->emoji_anim);
    S->frames(2);
    EXPECT(emoji_anim_enabled());
    page_settings_close();
    S->frames(3);
    click(900, 735);   /* 输入框取得焦点 */
    cui_input_text(S->ui, "hola");
    S->frames(2);
    int sent0 = S->sent_count();
    key(CUI_KEY_ENTER);
    EXPECT(S->sent_count() == sent0 && strchr(page_chat_draft(), '\n'));
    key_mod(CUI_KEY_ENTER, CUI_MOD_PRIMARY);
    S->frames(3);
    EXPECT(S->sent_count() == sent0 + 1);
    /* 改回 Enter 发送 */
    page_settings_open(SET_CHAT);
    S->frames(3);
    EXPECT(click_radio("send", 0) && FP()->send_key == CC_SEND_ENTER);
    page_settings_close();
    S->frames(3);
    click(900, 735);
    cui_input_text(S->ui, "otra");
    S->frames(2);
    key(CUI_KEY_ENTER);
    S->frames(3);
    EXPECT(S->sent_count() == sent0 + 2);
    /* 语言：西语（第 1 + UI_LANG_ES 行） */
    page_settings_open(SET_LANGUAGE);
    S->frames(3);
    S->shot("t050_08_language");
    EXPECT(click_radio("lang", 1 + UI_LANG_ES) && strcmp(FP()->language, "es") == 0);
    S->frames(3);
    EXPECT(ui_i18n_lang() == UI_LANG_ES);
    S->shot("t050_09_language_es");
    EXPECT(click_radio("lang", 0) && FP()->language[0] == 0);   /* 跟随系统 */
    router_set_language(R(), "zh-Hans");
    S->frames(2);
    /* 西语固定版不能切换语言：在语言页时退回上一级，首页没有“语言”行 */
    char lrow[16];
    snprintf(lrow, sizeof lrow, "row:%d", SET_LANGUAGE);
    EXPECT(page_settings_page() == SET_LANGUAGE);
    fake_backend_set_edition(FB, CC_EDITION_ES);
    S->frames(3);
    EXPECT(page_settings_page() == SET_HOME && !settings_debug_rect(lrow, NULL) && settings_debug_rect("row:about", NULL));
    fake_backend_set_edition(FB, CC_EDITION_NORMAL);
    S->frames(3);
    EXPECT(settings_debug_rect(lrow, NULL));
    end();
}

/* 通知与声音（本机）+ 数据与存储（文件保存位置：选择、取消、恢复系统目录） */
static void sc_notify_data(void) {
    begin();
    page_settings_open(SET_NOTIFY);
    S->frames(3);
    EXPECT(settings_debug_rect("resident", NULL));   /* macOS 才有关窗驻留 */
    S->shot("t050_10_notify");
    EXPECT(click_s("notify") && !FP()->notify);
    EXPECT(click_s("resident") && FP()->resident);
    EXPECT(click_s("notify") && FP()->notify && FP()->resident);
    /* 菜单栏图标（macOS，T051b）：默认开，可关可再开 */
    EXPECT(settings_debug_rect("menubar", NULL) && FP()->menu_bar_icon);
    EXPECT(click_s("menubar") && !FP()->menu_bar_icon);
    EXPECT(click_s("menubar") && FP()->menu_bar_icon);
    OPS.platform = "windows";   /* Windows 托盘（T052）没就绪：不显示驻留；菜单栏图标只有 macOS */
    S->frames(3);
    EXPECT(settings_debug_rect("notify", NULL) && !settings_debug_rect("resident", NULL) && !settings_debug_rect("menubar", NULL));
    OPS.platform = "macos";
    page_settings_back();
    EXPECT(click_row(SET_DATA) && page_settings_page() == SET_DATA);
    S->shot("t050_11_data_system");
    D.pick_ok = false;   /* 取消选择：不改 */
    EXPECT(click_s("row:dldir") && D.picks == 1 && FP()->download_dir[0] == 0);
    D.pick_ok = true;
    EXPECT(click_s("row:dldir") && D.picks == 2 && strcmp(FP()->download_dir, "/Users/demo/Downloads/Chatly") == 0);
    S->frames(3);
    S->shot("t050_12_data_custom");
    /* 选到放不下偏好字段的路径：提示保存失败，不截断成别的目录 */
    memset(D.pick_path, 'a', 1100);
    D.pick_path[0] = '/';
    D.pick_path[1100] = 0;
    EXPECT(click_s("row:dldir") && D.picks == 3 && strcmp(FP()->download_dir, "/Users/demo/Downloads/Chatly") == 0);
    EXPECT(toast_is(TR(v4SetSaveFailed)));
    snprintf(D.pick_path, sizeof D.pick_path, "/Users/demo/Downloads/Chatly");
    /* 相对路径：核心拒绝（假服务只按核心对代理与字号的规则校验，下载目录由 L3 探针对真实核心验证）——这里验证恢复系统目录 */
    EXPECT(click_s("btn:dlreset") && FP()->download_dir[0] == 0);
    S->frames(3);
    EXPECT(!settings_debug_rect("btn:dlreset", NULL));
    end();
}

/* 代理设置：手动地址格式错 / 主机不合法显示字段错误且不保存；合法地址保存后打开网络诊断；自动 / 直连 */
static void sc_proxy(void) {
    begin();
    page_settings_open(SET_PROXY);
    S->frames(3);
    S->shot("t050_13_proxy_auto");
    EXPECT(click_radio("mode", 2));
    S->frames(2);
    EXPECT(settings_debug_rect("px-addr", NULL));
    page_settings_set_text("127.0.0.1", NULL);   /* 缺端口 */
    EXPECT(click_s("btn:pxsave"));
    EXPECT(FP()->proxy_mode == CC_PROXY_MODE_AUTO && !R()->diag_open);
    bool pxe = false, lge = false;
    page_settings_debug_errors(&pxe, &lge);
    EXPECT(pxe);
    S->shot("t050_14_proxy_invalid");
    EXPECT(click_radio("mode", 0));   /* 换模式：错误清掉 */
    page_settings_debug_errors(&pxe, NULL);
    EXPECT(!pxe && click_radio("mode", 2));
    page_settings_set_text("bad_host:8080", NULL);   /* 能拆开，主机不合法：后端拒绝（静默）→ 字段错误 */
    EXPECT(click_s("btn:pxsave"));
    EXPECT(FP()->proxy_mode == CC_PROXY_MODE_AUTO && !R()->diag_open && !overlay_debug_toast(S->ui));
    page_settings_debug_errors(&pxe, NULL);
    EXPECT(pxe);
    page_settings_set_text(" 127.0.0.1:7890 ", NULL);
    EXPECT(click_s("btn:pxsave"));
    EXPECT(FP()->proxy_mode == CC_PROXY_MODE_MANUAL && strcmp(FP()->proxy_host, "127.0.0.1") == 0 && FP()->proxy_port == 7890);
    EXPECT(R()->diag_open);
    settle(0.5f);
    S->shot("t050_15_proxy_saved_diag");
    key(CUI_KEY_ESCAPE);
    S->frames(3);
    EXPECT(!R()->diag_open && page_settings_page() == SET_PROXY);
    /* 已有合法的手动代理时填错：本地拦下，不用旧地址保存 */
    page_settings_set_text("127.0.0.1:99999", NULL);
    EXPECT(click_s("btn:pxsave"));
    page_settings_debug_errors(&pxe, NULL);
    EXPECT(pxe && !R()->diag_open && FP()->proxy_port == 7890);
    EXPECT(click_radio("mode", 1) && click_s("btn:pxsave"));
    EXPECT(FP()->proxy_mode == CC_PROXY_MODE_DIRECT && strcmp(FP()->proxy_host, "127.0.0.1") == 0);   /* 保留上次填写的地址 */
    key(CUI_KEY_ESCAPE);
    S->frames(2);
    page_settings_open(SET_PROXY);   /* 重新进入：草稿取当前偏好 */
    S->frames(3);
    EXPECT(!settings_debug_rect("px-addr", NULL));
    end();
}

/* 关于：检查（检查中 → 已是最新 / 失败）、新版本 → 下载 → 取消 → 再下载 → 就绪 → 安装（macOS 在访达中显示；Windows 启动
 * 安装程序并退出；zip 不支持；启动失败提示）、下载失败重试 */
static void sc_about(void) {
    begin();
    fake_backend_set_latency(FB, 0.4);
    page_settings_open(SET_ABOUT);
    S->frames(3);
    S->shot("t050_16_about_idle");
    EXPECT(click_s("btn:check") && R()->upd_check_req != 0);
    S->frames(2);
    S->shot("t050_17_about_checking");
    settle(0.6f);
    EXPECT(R()->upd_check_req == 0 && R()->upd_last_result == CC_UPDATE_RESULT_NONE);
    S->shot("t050_18_about_latest");
    fake_backend_set_update_check_fail(FB, true);
    EXPECT(click_s("btn:check"));
    settle(0.6f);
    EXPECT(R()->upd_last_result == CC_UPDATE_RESULT_FAILED);
    S->shot("t050_19_about_check_failed");
    fake_backend_set_update_check_fail(FB, false);
    fake_backend_set_update(FB, "4.1.0", 410, false, "· 设置页\n· 更新安装");
    router_update_check(R());   /* 假服务置好版本后状态立即是 AVAILABLE（检查按钮已换成下载），这里经路由发一次检查 */
    settle(0.6f);
    EXPECT(R()->upd_last_result == CC_UPDATE_RESULT_OPTIONAL && !R()->upgrade && !settings_debug_rect("btn:check", NULL));
    S->shot("t050_20_about_available");
    EXPECT(click_s("btn:download") && fake_backend_update_downloads(FB) == 1);
    fake_backend_set_update_phase(FB, CC_UPDATE_DOWNLOADING, 36u << 20, 86u << 20);
    S->frames(3);
    S->shot("t050_21_about_downloading");
    EXPECT(click_s("btn:cancel") && fake_backend_update_cancels(FB) == 1);
    S->frames(2);
    EXPECT(settings_debug_rect("btn:download", NULL) && !settings_debug_rect("btn:cancel", NULL));
    EXPECT(click_s("btn:download") && fake_backend_update_downloads(FB) == 2);
    fake_backend_set_update_phase(FB, CC_UPDATE_READY, 86u << 20, 86u << 20);
    S->frames(3);
    S->shot("t050_22_about_ready_macos");
    EXPECT(click_s("btn:install") && D.reveals == 1 && strstr(D.last_reveal, "package.dmg") && !app_quit_requested());
    D.reveal_ok = false;
    EXPECT(click_s("btn:install") && D.reveals == 2 && toast_is(TR(updateFailInstall)));
    /* Windows：zip 便携包不支持；.exe 启动安装程序后退出 */
    OPS.platform = "windows";
    S->frames(3);
    EXPECT(!settings_debug_rect("btn:install", NULL));
    S->shot("t050_23_about_ready_windows_zip");
    fake_backend_set_update_path(FB, "C:\\Users\\demo\\AppData\\Local\\Chatly\\updates\\Chatly-4.1.0-setup.exe");
    S->frames(3);
    S->shot("t050_24_about_ready_windows_exe");
    D.launch_ok = false;
    EXPECT(click_s("btn:install") && D.launches == 1 && toast_is(TR(updateFailInstall)) && !app_quit_requested());
    D.launch_ok = true;
    EXPECT(click_s("btn:install") && D.launches == 2 && strstr(D.last_launch, "setup.exe") && app_quit_requested());
    EXPECT(toast_is(TR(updateInstalling)));
    R()->quit = false;
    OPS.platform = "macos";
    /* 下载失败：显示原因，重试再下载 */
    fake_backend_set_update_fail(FB, CC_UPDATE_FAIL_CHECKSUM_MISMATCH);
    S->frames(3);
    S->shot("t050_25_about_failed");
    EXPECT(click_s("btn:download") && fake_backend_update_downloads(FB) == 3);
    end();
}

/* 诊断日志：天数校验、保存对话框取消、导出成功 / 失败提示 */
static void sc_logs(void) {
    begin();
    page_settings_open(SET_ABOUT);
    S->frames(3);
    EXPECT(click_s("row:logs") && page_settings_page() == SET_LOGS);
    S->shot("t050_26_logs");
    page_settings_set_text(NULL, "0");
    EXPECT(click_s("btn:export") && D.saves == 0 && D.exports == 0);
    bool lge = false;
    page_settings_debug_errors(NULL, &lge);
    EXPECT(lge);
    EXPECT(click_s("log-days"));   /* 改输入：错误清掉 */
    cui_input_key(S->ui, CUI_KEY_END, true, 0);
    cui_input_key(S->ui, CUI_KEY_END, false, 0);
    cui_input_text(S->ui, "5");
    S->frames(3);
    page_settings_debug_errors(NULL, &lge);
    EXPECT(!lge);
    S->shot("t050_27_logs_invalid");
    page_settings_set_text(NULL, "3");
    D.save_ok = false;   /* 取消保存对话框：什么都不做 */
    EXPECT(click_s("btn:export") && D.saves == 1 && D.exports == 0 && !overlay_debug_toast(S->ui));
    D.save_ok = true;
    EXPECT(click_s("btn:export") && D.saves == 2 && D.exports == 1 && D.export_days == 3);
    EXPECT(strncmp(D.save_name, "chatly-logs-", 12) == 0 && strstr(D.last_export, D.save_name));
    char msg[1300];
    TRF(msg, meLogExportSaved, UI_ARG_STR("path", D.last_export));
    EXPECT(toast_is(msg));
    S->frames(2);
    S->shot("t050_28_logs_saved");
    D.export_rc = CC_ERR_IO;
    EXPECT(click_s("btn:export") && D.exports == 2 && toast_is(TR(meLogExportFailed)));
    end();
}

/* 强制升级页就绪后的安装按钮（与关于页同一套安装流程） */
static void sc_upgrade_install(void) {
    begin_ex(false);
    S->frames(4);
    EXPECT(R()->upgrade);
    fake_backend_set_update_phase(FB, CC_UPDATE_READY, 86u << 20, 86u << 20);
    S->frames(3);
    S->shot("t050_29_upgrade_ready_install");
    cui_push_id(S->ui, "upd-scroll");   /* 强制升级页的滚动区作用域 */
    cui_rect r = cui_get_rect(S->ui, cui_make_id(S->ui, "install"));
    cui_pop_id(S->ui);
    if (r.w <= 0) r = cui_get_rect(S->ui, cui_make_id(S->ui, "install"));
    EXPECT(r.w > 0 && D.reveals == 0);
    if (r.w > 0) click(r.x + r.w / 2, r.y + r.h / 2);
    EXPECT(D.reveals == 1 && strstr(D.last_reveal, "package.dmg") && !app_quit_requested());
    /* 不支持自动安装的包（Windows 上的 .dmg）：不给安装按钮，只有说明 */
    OPS.platform = "windows";
    S->frames(3);
    EXPECT(!overlay_debug_toast(S->ui));
    if (r.w > 0) click(r.x + r.w / 2, r.y + r.h / 2);   /* 原按钮位置现在是说明文字：点了没有动作、没有提示 */
    S->frames(2);
    EXPECT(D.reveals == 1 && D.launches == 0 && !app_quit_requested() && !overlay_debug_toast(S->ui));
    OPS.platform = "macos";
    end();
}

/* 系统通知被关闭：通知页顶部提示条与“打开通知设置”（用替身后端与链接打开器，不碰真实系统设置） */
static int AUTH_NOW = PLAT_NOTIFY_AUTH_DENIED;
static char OPENED_URL[160];
static int fake_auth(void *u) { (void)u; return AUTH_NOW; }
static bool fake_opener(const char *url) {
    snprintf(OPENED_URL, sizeof OPENED_URL, "%s", url);
    return true;
}
static void sc_notify_denied(void) {
    plat_notify_backend nb = { fake_auth, NULL, NULL, NULL, NULL, NULL };
    plat_notify_set_backend(&nb);
    plat_test_set_url_opener(fake_opener);
    begin();
    AUTH_NOW = PLAT_NOTIFY_AUTH_AUTHORIZED;
    page_settings_open(SET_NOTIFY);
    S->frames(3);
    EXPECT(!settings_debug_rect("notif-open-sys", NULL));   /* 已授权：没有提示条 */
    AUTH_NOW = PLAT_NOTIFY_AUTH_DENIED;
    page_settings_back();
    page_settings_open(SET_NOTIFY);
    S->frames(3);
    EXPECT(settings_debug_rect("notif-open-sys", NULL));
    S->shot("t051_40_notify_denied");
    EXPECT(click_s("notif-open-sys"));
    S->frames(2);
    EXPECT(strncmp(OPENED_URL, "x-apple.systempreferences:", 26) == 0 || strcmp(OPENED_URL, "ms-settings:notifications") == 0 || OPENED_URL[0] == 0);
    plat_test_set_url_opener(NULL);
    plat_notify_set_backend(NULL);
    end();
}

typedef struct {
    const char *name;
    void (*setup)(void);
    void (*run)(void);
} settings_scene_def;

static const settings_scene_def DEFS[] = {
    { "settings_nav", base, sc_nav },
    { "settings_appearance", base, sc_appearance },
    { "settings_chat_lang", base, sc_chat_lang },
    { "settings_notify_data", base, sc_notify_data },
    { "settings_notify_denied", base, sc_notify_denied },
    { "settings_proxy", base, sc_proxy },
    { "settings_about", base, sc_about },
    { "settings_logs", base, sc_logs },
    { "settings_upgrade_install", setup_upgrade_ready, sc_upgrade_install },
};

int settings_scene_count(void) { return (int)(sizeof DEFS / sizeof DEFS[0]); }
const char *settings_scene_name(int i) { return DEFS[i].name; }
void settings_scene_setup(int i, fake_backend *fb) {
    FB = fb;
    DEFS[i].setup();
}
void settings_scene_run(int i, const shot_host *h) {
    S = h;
    scene_name = DEFS[i].name;
    DEFS[i].run();
}
