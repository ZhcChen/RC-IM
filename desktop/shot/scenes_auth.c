/* 登录 / 注册 / 扫码 / 强制升级 / 会话结束 / 设置菜单 / 窄窗口外壳的无头截图场景（022 T020 / T021）。
 * 每个场景从干净的假服务（fake/fake_backend）开始：setup 预置账号、历史账号、偏好、更新，run 里经真实点击与键盘
 * 驱动页面（按控件 id 取上一帧矩形再点），少量用 router 命令推进假服务；断言失败时 cui_shot 以非 0 退出。
 * 界面语言固定为简体中文（偏好 zh-Hans），截图跨机器可比。 */
#include <cui/cui.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "bridge.h"
#include "fake/fake_backend.h"
#include "i18n/i18n.h"
#include "pages/pages.h"
#include "shot_host.h"
#include "ui/overlay.h"

static const shot_host *S;
static fake_backend *FB;
static const char *scene_name;

#define EXPECT(cond)                                  \
    do {                                              \
        if (!(cond)) S->fail(scene_name, #cond);      \
    } while (0)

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
/* Ctrl/Cmd + 键，然后放开修饰键（CUI 只在按下事件里更新修饰键状态，补一个无键事件把它清零，免得后面输入的文字被当成快捷键） */
static void ctrl_key(cui_key k) {
    cui_input_key(S->ui, k, true, CUI_MOD_PRIMARY);
    S->frames(1);
    cui_input_key(S->ui, k, false, CUI_MOD_PRIMARY);
    cui_input_key(S->ui, CUI_KEY_NONE, false, 0);
    S->frames(2);
}
static void type(const char *t) { cui_input_text(S->ui, t); S->frames(2); }
/* 控件矩形：先在登录页内容的 id 作用域（auth_page_scope）下找，再在顶层找（顶栏、主界面） */
static cui_rect rect_in(const char *id, const char *sub) {
    char scope[32];
    auth_page_scope(app_router(), scope, sizeof scope);
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 0) cui_push_id(S->ui, scope);
        if (sub) cui_push_id(S->ui, id);
        cui_rect r = cui_get_rect(S->ui, cui_make_id(S->ui, sub ? sub : id));
        if (sub) cui_pop_id(S->ui);
        if (pass == 0) cui_pop_id(S->ui);
        if (r.w > 0 && r.h > 0) return r;
    }
    return (cui_rect){ 0 };
}
static cui_rect rect_of(const char *id) { return rect_in(id, NULL); }
/* 输入框（ui_input）的编辑区：在 cui_push_id(id) 之下的 "field" */
static cui_rect field_of(const char *id) { return rect_in(id, "field"); }
static bool click_field(const char *id) {
    S->frames(2);
    cui_rect r = field_of(id);
    if (r.w <= 0 || r.h <= 0) {
        char what[96];
        snprintf(what, sizeof what, "找不到输入框 %s", id);
        S->fail(scene_name, what);
        return false;
    }
    click(r.x + r.w / 2, r.y + r.h / 2);
    return true;
}
/* 点控件中心；控件不在上一帧里时记一次断言失败 */
static bool click_id(const char *id) {
    S->frames(2);   /* 先让布局跟上刚改的状态，再取矩形 */
    cui_rect r = rect_of(id);
    if (r.w <= 0 || r.h <= 0) {
        char what[96];
        snprintf(what, sizeof what, "找不到控件 %s", id);
        S->fail(scene_name, what);
        return false;
    }
    click(r.x + r.w / 2, r.y + r.h / 2);
    return true;
}
/* 推进假服务的延迟（默认 0.3 秒）：每帧 1/60 秒，跑够 n 秒 */
static void settle(float secs) { S->frames((int)(secs * 60) + 2); }

static router *R(void) { return app_router(); }

/* ---------------- 预置 ---------------- */

static void base_setup(void) {
    fake_backend_add_account(FB, "ana.garcia", "secreto1", "Ana García", "u-ana");
    cc_app_prefs p;
    cc_prefs_defaults(&p);
    snprintf(p.language, sizeof p.language, "zh-Hans");
    p.theme = CC_THEME_LIGHT;
    fake_backend_set_prefs(FB, &p);
}
static void setup_plain(void) { base_setup(); }
static void setup_remembered(void) {
    base_setup();
    fake_backend_add_account(FB, "luis", "secreto2", "Luis", "u-luis");
    fake_backend_remember(FB, "luis", "Luis", NULL, -1);
    fake_backend_remember(FB, "ana.garcia", "Ana García", "secreto1", 1);
}
static void setup_signed_in(void) {
    base_setup();
    fake_backend_remember(FB, "ana.garcia", "Ana García", "secreto1", 1);
    fake_backend_sign_in(FB, "ana.garcia");
}
static void setup_upgrade(void) {
    base_setup();
    fake_backend_set_update(FB, "4.1.0", 410, true,
                            "· 修复了群聊中偶发的消息顺序错乱\n· 登录与扫码更稳定\n· 安全更新：必须升级后才能继续使用");
}

/* ---------------- 场景 ---------------- */

/* 扫码登录：默认页（没有历史账号）→ 二维码过期 → 刷新 → 手机确认登录 → 主界面 */
static void sc_qr(void) {
    S->frames(4);
    settle(0.4f);
    EXPECT(R()->route == RT_QR && R()->qr.phase == CC_QRL_WAITING && R()->qr_size > 0);
    S->shot("t021_01_qr");
    {   /* 静区 4 个模块（复核 L4）：左上定位图形第 0 列是深色，它左边 0.5～3.5 个模块都是白色 */
        cui_rect q = rect_of("qr");
        float inset, cell;
        auth_qr_geometry(R()->qr_size, &inset, &cell);
        unsigned char px[4];
        EXPECT(q.w > 0 && cell > 0);
        EXPECT(S->pixel(q.x + inset + cell * 0.5f, q.y + inset + cell * 3.5f, px) && px[0] < 0x40);
        for (float m = 0.5f; m < 4; m += 1)
            EXPECT(S->pixel(q.x + inset - cell * m, q.y + inset + cell * 3.5f, px) && px[0] > 0xF0 && px[1] > 0xF0);
        EXPECT(inset >= 4 * cell - 0.01f);
    }
    fake_backend_qr_expire(FB);
    S->frames(3);
    EXPECT(R()->qr.phase == CC_QRL_EXPIRED && R()->qr_size == 0);
    S->shot("t021_02_qr_expired");
    EXPECT(click_id("qr-refresh"));
    settle(0.4f);
    EXPECT(fake_backend_qr_starts(FB) == 2 && R()->qr.phase == CC_QRL_WAITING);
    fake_backend_qr_confirm(FB, "ana.garcia");
    S->frames(3);
    EXPECT(R()->qr.phase == CC_QRL_SIGNING_IN);
    S->shot("t021_03_qr_signing_in");
    settle(0.4f);
    EXPECT(router_in_main(R()));
    EXPECT(fake_backend_ws_starts(FB) == 1);
}

/* 账号密码登录：预填历史账号与保存的密码 → 历史账号菜单 → 改错密码提交 → 错误提示 → 正确密码回车登录 */
static void sc_login(void) {
    S->frames(6);
    EXPECT(R()->route == RT_LOGIN);
    EXPECT(strcmp(R()->account, "ana.garcia") == 0 && strcmp(R()->password, "secreto1") == 0 && R()->remember);
    S->shot("t021_04_login_prefilled");
    EXPECT(click_id("history"));
    EXPECT(overlay_is_open());
    S->shot("t021_05_login_history");
    key(CUI_KEY_ESCAPE);
    EXPECT(!overlay_is_open());
    /* 清空密码框后输入错误密码，点登录 → 未勾选协议：条款确认框 → 同意并继续 → 账号或密码错误 */
    EXPECT(click_field("pw"));
    cui_input_key(S->ui, CUI_KEY_A, true, CUI_MOD_PRIMARY);
    S->frames(1);
    cui_input_key(S->ui, CUI_KEY_A, false, CUI_MOD_PRIMARY);
    key(CUI_KEY_BACKSPACE);
    type("equivocada");
    EXPECT(strcmp(R()->password, "equivocada") == 0);
    EXPECT(click_id("submit"));
    EXPECT(overlay_is_open() && fake_backend_logins(FB) == 0);
    S->shot("t021_06_login_terms");
    key(CUI_KEY_ENTER);   /* 确认框默认按钮：同意并继续 */
    EXPECT(R()->agreed && R()->submitting && fake_backend_logins(FB) == 1);
    S->shot("t021_07_login_submitting");
    settle(0.4f);
    EXPECT(R()->fail == RF_CREDENTIALS && R()->password[0] == 0);
    S->shot("t021_08_login_wrong_password");
    /* 已清掉的错误密码不能用 Ctrl+Z 找回：密码框不留撤销快照（CUI 补丁 cui-password-no-undo，复核 M5） */
    EXPECT(click_field("pw"));
    for (int i = 0; i < 4; i++) {   /* 历史里依次是：输入前的空串、全选删除前预填的“secreto1”…… */
        ctrl_key(CUI_KEY_Z);
        EXPECT(R()->password[0] == 0);
    }
    /* 普通输入框照常能撤销 */
    EXPECT(click_field("acc"));
    key(CUI_KEY_END);
    type("x");
    EXPECT(strcmp(R()->account, "ana.garciax") == 0);
    ctrl_key(CUI_KEY_Z);
    EXPECT(strcmp(R()->account, "ana.garcia") == 0);
    /* 正确密码，回车提交 → 主界面（提交中输入框禁用会失去焦点，先点回密码框） */
    EXPECT(click_field("pw"));
    type("secreto1");
    key(CUI_KEY_ENTER);
    settle(0.4f);
    EXPECT(router_in_main(R()));
    EXPECT(fake_backend_saved_password(FB, "ana.garcia") && strcmp(fake_backend_saved_password(FB, "ana.garcia"), "secreto1") == 0);
}

/* 断网：登录失败带网络诊断入口 → 打开网络诊断 */
static void sc_network(void) {
    S->frames(4);
    router *r = R();
    router_set_agreed(r, true);
    fake_backend_set_offline(FB, true);
    EXPECT(click_id("submit"));
    settle(0.4f);
    EXPECT(r->fail == RF_NETWORK);
    S->shot("t021_09_login_network");
    EXPECT(click_id("netdiag"));
    settle(0.4f);
    EXPECT(r->diag_open && r->diag_state == RT_DIAG_FAIL);
    S->shot("t021_10_netdiag_fail");
    fake_backend_set_offline(FB, false);
    router_diag_run(r);
    settle(0.4f);
    EXPECT(r->diag_state == RT_DIAG_OK);
    S->shot("t021_11_netdiag_ok");
}

/* 注册：从登录页进入 → 本地校验错误 → 填写正确 → 账号已被使用 → 换账号注册成功 */
static void sc_register(void) {
    S->frames(4);
    EXPECT(click_id("to-password"));
    EXPECT(R()->route == RT_LOGIN);
    EXPECT(click_id("to-register"));
    S->frames(3);
    EXPECT(R()->route == RT_REGISTER);
    S->shot("t021_12_register");
    /* 账号 + 过短且不一致的密码 */
    type("nuevo");
    EXPECT(strcmp(R()->account, "nuevo") == 0);   /* 进注册页后焦点自动在账号框 */
    EXPECT(click_field("pw"));
    type("123");
    EXPECT(click_field("pw2"));
    type("124");
    EXPECT(strcmp(R()->password, "123") == 0 && strcmp(R()->confirm, "124") == 0);
    EXPECT(click_id("submit"));
    EXPECT(R()->field_err[RT_FIELD_PASSWORD] >= 0 && R()->field_err[RT_FIELD_CONFIRM] >= 0);
    EXPECT(fake_backend_registers(FB) == 0);
    S->shot("t021_13_register_invalid");
    router *r = R();
    snprintf(r->account, sizeof r->account, "ana.garcia");
    snprintf(r->nickname, sizeof r->nickname, "Ana Nueva");
    snprintf(r->password, sizeof r->password, "secreto9");
    snprintf(r->confirm, sizeof r->confirm, "secreto9");
    for (int i = 0; i < RT_FIELD_COUNT; i++) router_edited(r, i);
    EXPECT(click_id("agree"));
    EXPECT(r->agreed);
    EXPECT(click_id("submit"));
    settle(0.4f);
    EXPECT(r->fail == RF_ALREADY);
    S->shot("t021_14_register_taken");
    snprintf(r->account, sizeof r->account, "ana.nueva");
    router_edited(r, RT_FIELD_ACCOUNT);
    EXPECT(click_id("submit"));
    settle(0.4f);
    EXPECT(router_in_main(r) && fake_backend_registers(FB) == 2);
}

/* 强制升级：可用 → 下载中 → 已下载 */
static void sc_upgrade(void) {
    S->frames(4);
    settle(0.1f);
    EXPECT(R()->upgrade);
    S->shot("t021_15_upgrade");
    router_update_download(R());
    fake_backend_set_update_phase(FB, CC_UPDATE_DOWNLOADING, 38u << 20, 86u << 20);
    S->frames(3);
    S->shot("t021_16_upgrade_downloading");
    fake_backend_set_update_phase(FB, CC_UPDATE_READY, 86u << 20, 86u << 20);
    S->frames(3);
    S->shot("t021_17_upgrade_ready");
    EXPECT(!app_quit_requested());
}

/* 主界面设置菜单（主题 / 主色 / 语言 / 网络诊断 / 退出登录）→ 切主色与深色 → 退出确认 → 退出中 → 登录页 */
static void sc_settings_logout(void) {
    S->frames(6);
    EXPECT(router_in_main(R()));
    click(38, 770 - 8 - 29);   /* 分组栏底部：设置 */
    for (int i = 0; i < 30 && !overlay_is_open(); i++) S->frames(1);   /* 高负载下菜单可能晚几帧出现 */
    EXPECT(overlay_is_open());
    S->shot("t020_01_settings_menu");
    key(CUI_KEY_ESCAPE);
    router_set_accent(R(), "violet");
    router_set_theme(R(), CC_THEME_DARK);
    S->frames(3);
    EXPECT(app_effective_dark());
    S->shot("t020_02_dark_violet");
    router_set_theme(R(), CC_THEME_LIGHT);
    router_set_accent(R(), "telegram");
    S->frames(3);
    /* 退出登录：菜单最后一项 → 确认框 → 退出中 → 登录页（预填） */
    click(38, 770 - 8 - 29);
    for (int i = 0; i < 30 && !overlay_is_open(); i++) S->frames(1);   /* 菜单出现后再按键，否则按键落空 */
    key(CUI_KEY_END);   /* 菜单键盘导航：最后一项为退出登录 */
    key(CUI_KEY_ENTER);
    S->frames(3);
    for (int i = 0; i < 30 && !overlay_is_open(); i++) S->frames(1);
    EXPECT(overlay_is_open());
    S->shot("t020_03_logout_confirm");
    fake_backend_hold(FB, true);
    key(CUI_KEY_RIGHT);   /* 危险操作默认焦点在“取消”：切到“退出登录”再回车 */
    key(CUI_KEY_ENTER);
    EXPECT(R()->signing_out && fake_backend_logouts(FB) == 1);
    S->shot("t020_04_signing_out");
    fake_backend_hold(FB, false);
    settle(0.4f);
    EXPECT(!R()->logged_in && R()->route == RT_LOGIN);
    EXPECT(strcmp(R()->account, "ana.garcia") == 0);
}

/* 会话被动结束（401 / 设备被撤销）：回登录页并显示原因 */
static void sc_session_ended(void) {
    S->frames(6);
    EXPECT(router_in_main(R()));
    fake_backend_end_session(FB, CC_SESSION_REVOKED, "");
    S->frames(4);
    EXPECT(!R()->logged_in && R()->route == RT_LOGIN && R()->ended == CC_SESSION_REVOKED);
    S->shot("t020_05_session_ended");
}

/* 退出登录 / 会话结束后界面状态清空（独立复核 2026-12-09）：全局搜索弹窗不带到下一个账号 */
static void sc_ended_clears_ui(void) {
    S->frames(6);
    EXPECT(router_in_main(R()));
    gsearch_open("hola");
    S->frames(2);
    EXPECT(gsearch_is_open());
    fake_backend_end_session(FB, CC_SESSION_REVOKED, "");
    S->frames(4);
    EXPECT(!R()->logged_in && R()->route == RT_LOGIN);
    EXPECT(!gsearch_is_open());
}

/* 实时连接被服务端以 1008 终止（在别处下线）：界面退出并提示 */
static void sc_kicked(void) {
    S->frames(6);
    fake_backend_ws_stop(FB, CC_WS_STOP_POLICY, "");
    S->frames(2);
    EXPECT(R()->signing_out);
    settle(0.4f);
    EXPECT(R()->route == RT_LOGIN && R()->ended == RT_END_KICKED);
    S->shot("t020_06_kicked");
}

/* 窗口变窄：会话列收窄；资料面板打开时先收起会话列，再窄则盖住聊天区 */
static void sc_narrow(void) {
    S->resize(1000, 700);
    S->frames(6);
    EXPECT(router_in_main(R()));
    S->shot("t020_07_narrow_1000");
    app_set_info_open(true);
    S->frames(4);
    EXPECT(g_ui.lay.list == 0 && !g_ui.lay.info_over_chat);
    S->shot("t020_08_narrow_1000_info");
    S->resize(800, 600);   /* 最小窗口：会话列收起，聊天区 384（> 320，不盖住） */
    S->frames(6);
    EXPECT(g_ui.lay.list == 0 && g_ui.lay.chat == 384 && !g_ui.lay.info_over_chat);
    S->shot("t020_09_narrow_800_info");
    app_set_info_open(false);
    S->frames(4);
    EXPECT(g_ui.lay.list == 324 && g_ui.lay.chat == 400);
    S->shot("t020_10_narrow_800");
}

/* 登录页深色 + 语言菜单 */
static void sc_login_dark_lang(void) {
    S->frames(4);
    EXPECT(click_id("theme"));
    S->frames(3);
    EXPECT(app_effective_dark() && R()->prefs.theme == CC_THEME_DARK);
    EXPECT(click_id("lang"));
    EXPECT(overlay_is_open());
    S->shot("t021_18_dark_lang_menu");
    key(CUI_KEY_ESCAPE);
}

/* 被踢退出期间（复核 M4）：输入框不再收字，回车也不会发送；登录页只显示本地文案（复核 H1） */
static void sc_signout_blocks(void) {
    S->frames(6);
    EXPECT(router_in_main(R()));
    click(800, 770 - 14 - 25);   /* 输入框 */
    type("hola");
    EXPECT(strcmp(page_chat_draft(), "hola") == 0);
    fake_backend_ws_stop(FB, CC_WS_STOP_POLICY, "服务端终止了连接（1008）");
    S->frames(2);
    EXPECT(R()->signing_out);
    key(CUI_KEY_TAB);            /* Tab 也不能把焦点移回下层控件 */
    type("x");
    key(CUI_KEY_ENTER);
    EXPECT(strcmp(page_chat_draft(), "hola") == 0);
    EXPECT(S->sent_count() == 0);
    EXPECT(R()->signing_out);   /* 仍在退出中（假服务延迟 0.3 秒） */
    S->shot("t020_11_signing_out_blocks");
    settle(0.4f);
    EXPECT(R()->route == RT_LOGIN && R()->ended == RT_END_KICKED);
    EXPECT(strcmp(router_ended_text(R()), TR(meFailureUnauthorized)) == 0);
}

/* 退出开始时已打开的设置菜单一并关掉（复核 M4） */
static void sc_signout_menu(void) {
    S->frames(6);
    click(38, 770 - 8 - 29);     /* 设置菜单 */
    EXPECT(overlay_is_open());
    fake_backend_ws_stop(FB, CC_WS_STOP_POLICY, "");
    S->frames(2);
    EXPECT(R()->signing_out);
    EXPECT(!overlay_is_open());
    settle(0.4f);
    EXPECT(R()->route == RT_LOGIN);
}

/* 主界面切语言（复核 L5）：会话列表里由 bridge 转换的文案（群聊“你”）跟着换 */
static void sc_lang_relabel(void) {
    S->frames(6);
    app_open_chat("g-vip");
    S->frames(2);
    EXPECT(bridge_send_text(g_ui.b, "Hola a todos"));
    S->frames(4);
    const vm_chat *c = bridge_find_chat(g_ui.b, "g-vip");
    EXPECT(c && c->last_out && c->last_sender && strcmp(c->last_sender, ui_tr_in(UI_LANG_ZH, I18N_v4GrpYou)) == 0);
    router_set_language(R(), "es");
    S->frames(3);
    c = bridge_find_chat(g_ui.b, "g-vip");
    EXPECT(c && c->last_sender && strcmp(c->last_sender, ui_tr_in(UI_LANG_ES, I18N_v4GrpYou)) == 0);
    S->shot("t020_12_lang_es_relabel");
}

typedef struct {
    const char *name;
    void (*setup)(void);
    void (*run)(void);
} auth_scene_def;

static const auth_scene_def DEFS[] = {
    { "auth_qr", setup_plain, sc_qr },
    { "auth_login", setup_remembered, sc_login },
    { "auth_network", setup_remembered, sc_network },
    { "auth_register", setup_plain, sc_register },
    { "auth_upgrade", setup_upgrade, sc_upgrade },
    { "auth_settings_logout", setup_signed_in, sc_settings_logout },
    { "auth_session_ended", setup_signed_in, sc_session_ended },
    { "auth_kicked", setup_signed_in, sc_kicked },
    { "auth_narrow", setup_signed_in, sc_narrow },
    { "auth_dark_lang", setup_remembered, sc_login_dark_lang },
    { "auth_signout_blocks", setup_signed_in, sc_signout_blocks },
    { "auth_ended_clears_ui", setup_signed_in, sc_ended_clears_ui },
    { "auth_signout_menu", setup_signed_in, sc_signout_menu },
    { "auth_lang_relabel", setup_signed_in, sc_lang_relabel },
};

int auth_scene_count(void) { return (int)(sizeof DEFS / sizeof DEFS[0]); }
const char *auth_scene_name(int i) { return DEFS[i].name; }
void auth_scene_setup(int i, fake_backend *fb) {
    FB = fb;
    DEFS[i].setup();
}
void auth_scene_run(int i, const shot_host *h) {
    S = h;
    scene_name = DEFS[i].name;
    DEFS[i].run();
}
