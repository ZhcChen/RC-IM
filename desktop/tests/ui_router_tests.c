/* 路由与登录状态机（022 T020 / T021）、外壳列宽、已读上报去重的单测。用假服务（fake/fake_backend），不依赖 CUI。 */
#include "bridge.h"
#include "bridge_subscription.h"
#include "fake/fake_backend.h"
#include "fake/fake_core.h"
#include "i18n/i18n.h"
#include "paths.h"
#include "router.h"
#include "shell_layout.h"
#include "ui_check.h"

#include <stdlib.h>

/* ---------------------------------------------------------------- 工具 */

typedef struct {
    fake_backend *fb;
    app_backend be;
    router r;
    double t;
} rig;

static void rig_init(rig *g) {
    memset(g, 0, sizeof *g);
    g->fb = fake_backend_create();
    fake_backend_add_account(g->fb, "ana", "secret1", "Ana", "u-ana");
    fake_backend_get(g->fb, &g->be);
}
static void rig_start(rig *g) { router_init(&g->r, &g->be); }
static void rig_free(rig *g) {
    fake_backend_destroy(g->fb);
    g->fb = NULL;
}
/* 推进 secs 秒（每步 50ms 一帧） */
static void step(rig *g, double secs) {
    for (double s = 0; s <= secs; s += 0.05) {
        g->t += 0.05;
        router_frame(&g->r, g->t);
    }
}
static void type_login(router *r, const char *acct, const char *pw) {
    snprintf(r->account, sizeof r->account, "%s", acct);
    snprintf(r->password, sizeof r->password, "%s", pw);
}

/* ---------------------------------------------------------------- 启动与预填 */

void test_router_start(void) {
    /* 没有历史账号：默认扫码页，开始扫码 */
    rig g;
    rig_init(&g);
    rig_start(&g);
    CHECK(!g.r.demo);
    CHECK(g.r.route == RT_QR);
    CHECK(!router_in_main(&g.r));
    step(&g, 0.5);
    CHECK(fake_backend_qr_starts(g.fb) == 1);
    CHECK(g.r.qr_active && g.r.qr.phase == CC_QRL_WAITING);
    CHECK(g.r.qr_size >= 21 && g.r.qr_size <= 177); /* 二维码矩阵已生成 */
    /* 换到账号密码页：取消扫码 */
    router_go(&g.r, RT_LOGIN);
    step(&g, 0.1);
    CHECK(g.r.route == RT_LOGIN);
    CHECK(fake_backend_qr_cancels(g.fb) == 1);
    CHECK(!g.r.qr_active && g.r.qr_size == 0);
    rig_free(&g);

    /* 有历史账号且保存了密码：预填账号与密码，停在账号密码页，“记住密码”勾选 */
    rig_init(&g);
    fake_backend_remember(g.fb, "ana", "Ana", "secret1", -1);
    rig_start(&g);
    CHECK(g.r.route == RT_LOGIN);
    CHECK_STR(g.r.account, "ana");
    CHECK_STR(g.r.password, "secret1");
    CHECK(g.r.remember);
    CHECK(g.r.remembered_n == 1);
    rig_free(&g);

    /* 上次明确取消了“记住密码”：只预填账号，不带密码，回到扫码页 */
    rig_init(&g);
    fake_backend_remember(g.fb, "ana", "Ana", "secret1", 0);
    rig_start(&g);
    CHECK_STR(g.r.account, "ana");
    CHECK(g.r.password[0] == 0);
    CHECK(!g.r.remember);
    CHECK(g.r.route == RT_QR);
    rig_free(&g);

    /* 已登录（假服务预置会话）：直接主界面，开启实时连接 */
    rig_init(&g);
    fake_backend_sign_in(g.fb, "ana");
    rig_start(&g);
    CHECK(router_in_main(&g.r));
    CHECK(fake_backend_ws_starts(g.fb) == 1);
    rig_free(&g);

    /* 演示模式：固定主界面，命令都不生效 */
    router r;
    router_init(&r, NULL);
    CHECK(r.demo && router_in_main(&r));
    router_frame(&r, 1);
    router_go(&r, RT_LOGIN);
    CHECK(!router_submit(&r));
    router_logout(&r);
    CHECK(router_in_main(&r));
}

/* ---------------------------------------------------------------- 登录 */

void test_router_login(void) {
    rig g;
    rig_init(&g);
    rig_start(&g);
    router_go(&g.r, RT_LOGIN);
    /* 本地校验：账号、密码必填；不发请求 */
    CHECK(!router_submit(&g.r));
    CHECK(g.r.field_err[RT_FIELD_ACCOUNT] == I18N_authAccountRequired);
    CHECK(g.r.field_err[RT_FIELD_PASSWORD] == I18N_authPasswordRequired);
    CHECK(fake_backend_logins(g.fb) == 0);
    router_edited(&g.r, RT_FIELD_ACCOUNT);
    CHECK(g.r.field_err[RT_FIELD_ACCOUNT] == -1);
    /* 未勾选协议：弹条款确认，不发请求；同意后继续提交 */
    type_login(&g.r, "  Ana ", "secret1");
    g.r.remember = true;
    CHECK(!router_submit(&g.r));
    CHECK(g.r.terms_prompt);
    CHECK(fake_backend_logins(g.fb) == 0);
    router_accept_terms(&g.r);
    CHECK(!g.r.terms_prompt && g.r.agreed);
    CHECK(g.r.submitting);
    CHECK(fake_backend_logins(g.fb) == 1);
    CHECK_STR(fake_backend_last_login_account(g.fb), "ana"); /* 账号去空白、转小写 */
    /* 提交中：不能换页、不能重复提交 */
    router_go(&g.r, RT_REGISTER);
    CHECK(g.r.route == RT_LOGIN);
    CHECK(!router_submit(&g.r));
    step(&g, 0.5);
    CHECK(router_in_main(&g.r));
    CHECK(!g.r.submitting);
    CHECK_STR(g.r.user_id, "u-ana");
    CHECK_STR(g.r.self_name, "Ana");
    CHECK(g.r.password[0] == 0); /* 内存里的密码已清零 */
    CHECK_STR(fake_backend_saved_password(g.fb, "ana"), "secret1");
    CHECK(fake_backend_ws_starts(g.fb) == 1);
    /* 退出登录：回登录页，预填刚才的账号与保存的密码 */
    router_logout(&g.r);
    CHECK(g.r.signing_out);
    router_logout(&g.r); /* 退出中重复点：不重复发 */
    CHECK(fake_backend_logouts(g.fb) == 1);
    step(&g, 0.5);
    CHECK(!g.r.logged_in && !g.r.signing_out);
    CHECK(g.r.route == RT_LOGIN);
    CHECK(g.r.ended == 0);
    CHECK(router_ended_text(&g.r) == NULL);
    CHECK_STR(g.r.account, "ana");
    CHECK_STR(g.r.password, "secret1");
    rig_free(&g);
}

void test_router_login_failures(void) {
    rig g;
    rig_init(&g);
    fake_backend_remember(g.fb, "ana", "Ana", "secret1", 1);
    rig_start(&g);
    router_set_agreed(&g.r, true);
    /* 密码错误：账号或密码错误，清掉密码 */
    snprintf(g.r.password, sizeof g.r.password, "wrong-pass");
    CHECK(router_submit(&g.r));
    step(&g, 0.5);
    CHECK(g.r.fail == RF_CREDENTIALS);
    CHECK(g.r.password[0] == 0);
    CHECK(!g.r.logged_in && g.r.route == RT_LOGIN);
    CHECK_STR(router_fail_title(&g.r), TR(v4SysAuthWrongCredentials));
    CHECK_STR(fake_backend_saved_password(g.fb, "ana"), "secret1"); /* 失败不动保存的密码 */
    router_edited(&g.r, RT_FIELD_PASSWORD);
    CHECK(g.r.fail == RF_NONE);
    /* 断网：网络失败（带诊断入口），密码保留 */
    fake_backend_set_offline(g.fb, true);
    snprintf(g.r.password, sizeof g.r.password, "secret1");
    CHECK(router_submit(&g.r));
    step(&g, 0.5);
    CHECK(g.r.fail == RF_NETWORK);
    CHECK_STR(g.r.password, "secret1");
    CHECK_STR(router_fail_body(&g.r), TR(v4SysAuthNetworkBody));
    fake_backend_set_offline(g.fb, false);
    /* 封禁：显示服务端说明 */
    fake_backend_fail_next(g.fb, CC_FAIL_FORBIDDEN, 403, 40301, "账号已被封禁");
    CHECK(router_submit(&g.r));
    step(&g, 0.5);
    CHECK(g.r.fail == RF_BANNED);
    CHECK_STR(router_fail_title(&g.r), "账号已被封禁");
    /* 需要升级：进入强制升级页（盖住其余页面） */
    fake_backend_fail_next(g.fb, CC_FAIL_UPGRADE_REQUIRED, 426, 42601, "");
    CHECK(router_submit(&g.r));
    step(&g, 0.5);
    CHECK(g.r.fail == RF_UPGRADE);
    CHECK(g.r.upgrade);
    CHECK(!router_in_main(&g.r));
    rig_free(&g);

    /* 不勾选“记住密码”登录成功：删掉该账号此前保存的密码 */
    rig_init(&g);
    fake_backend_remember(g.fb, "ana", "Ana", "old-pass", -1);
    rig_start(&g);
    CHECK(g.r.remember);
    snprintf(g.r.password, sizeof g.r.password, "secret1");
    router_set_remember(&g.r, false);
    CHECK(fake_backend_saved_password(g.fb, "ana") == NULL); /* 取消时立即删除 */
    router_set_agreed(&g.r, true);
    CHECK(router_submit(&g.r));
    step(&g, 0.5);
    CHECK(router_in_main(&g.r));
    CHECK(fake_backend_saved_password(g.fb, "ana") == NULL);
    rig_free(&g);
}

void test_router_classify(void) {
    char msg[64];
    CHECK(router_classify("{\"fail\":4,\"status\":401,\"code\":40004}", 40004, false, msg, sizeof msg, "x") == RF_CREDENTIALS);
    CHECK_STR(msg, "x");
    CHECK(router_classify("{\"fail\":1,\"status\":0,\"code\":null}", -5, false, NULL, 0, NULL) == RF_NETWORK);
    CHECK(router_classify("{\"fail\":2}", 0, true, NULL, 0, NULL) == RF_REG_UNCERTAIN);
    CHECK(router_classify("{\"fail\":10,\"status\":426}", 0, false, NULL, 0, NULL) == RF_UPGRADE);
    CHECK(router_classify("{\"fail\":11,\"status\":400,\"code\":42601}", 0, true, NULL, 0, NULL) == RF_UPGRADE);
    CHECK(router_classify("{\"fail\":5,\"status\":403,\"code\":40301}", 0, false, NULL, 0, NULL) == RF_BANNED);
    CHECK(router_classify("{\"fail\":6,\"status\":404,\"code\":40410}", 0, false, NULL, 0, NULL) == RF_DELETED);
    CHECK(router_classify("{\"fail\":11,\"status\":409,\"code\":40901}", 0, true, NULL, 0, NULL) == RF_ALREADY);
    CHECK(router_classify("{\"fail\":11,\"status\":409,\"code\":\"40901\"}", 0, true, NULL, 0, NULL) == RF_ALREADY);
    CHECK(router_classify("{\"fail\":7,\"status\":500}", 0, false, NULL, 0, NULL) == RF_OTHER);
    CHECK(router_classify("{\"fail\":4,\"status\":401}", 0, true, NULL, 0, NULL) == RF_OTHER); /* 注册没有“账号或密码错误” */
    CHECK(router_classify(NULL, 0, false, NULL, 0, NULL) == RF_OTHER);
    CHECK(router_classify("not json", 40004, false, NULL, 0, NULL) == RF_CREDENTIALS);
}

/* ---------------------------------------------------------------- 注册 */

void test_router_register(void) {
    rig g;
    rig_init(&g);
    fake_backend_remember(g.fb, "ana", "Ana", "secret1", 1);
    rig_start(&g);
    step(&g, 0.5); /* 协议预取完成 */
    CHECK(g.r.agreement == RT_AGR_READY && g.r.agreement_configured);
    router_go(&g.r, RT_REGISTER);
    CHECK(g.r.route == RT_REGISTER);
    CHECK(g.r.account[0] == 0 && g.r.password[0] == 0); /* 不沿用登录页预填 */
    CHECK(!g.r.agreed);
    /* 校验：密码过短、确认不一致、昵称超长 */
    snprintf(g.r.account, sizeof g.r.account, "Nuevo");
    snprintf(g.r.password, sizeof g.r.password, "123");
    snprintf(g.r.confirm, sizeof g.r.confirm, "124");
    char nick[256] = "";
    for (int i = 0; i < 51; i++) strcat(nick, "\xE5\xAD\x97");
    snprintf(g.r.nickname, sizeof g.r.nickname, "%s", nick);
    CHECK(!router_submit(&g.r));
    CHECK(g.r.field_err[RT_FIELD_PASSWORD] == I18N_mePasswordTooShort);
    CHECK(g.r.field_err[RT_FIELD_CONFIRM] == I18N_authPasswordMismatch);
    CHECK(g.r.field_err[RT_FIELD_NICKNAME] == I18N_authNicknameHint);
    CHECK(fake_backend_registers(g.fb) == 0);
    /* 50 个字的昵称可以；已被使用的账号 */
    nick[50 * 3] = 0;
    snprintf(g.r.nickname, sizeof g.r.nickname, "%s", nick);
    snprintf(g.r.account, sizeof g.r.account, "ana");
    snprintf(g.r.password, sizeof g.r.password, "secret9");
    snprintf(g.r.confirm, sizeof g.r.confirm, "secret9");
    router_set_agreed(&g.r, true);
    CHECK(router_submit(&g.r));
    step(&g, 0.5);
    CHECK(g.r.fail == RF_ALREADY);
    CHECK_STR(router_fail_body(&g.r), TR(authHaveAccount));
    /* 新账号：注册即登录，记录历史账号，不保存密码 */
    snprintf(g.r.account, sizeof g.r.account, "Nuevo");
    snprintf(g.r.nickname, sizeof g.r.nickname, "Nuevo usuario");
    CHECK(router_submit(&g.r));
    step(&g, 0.5);
    CHECK(router_in_main(&g.r));
    CHECK(fake_backend_registers(g.fb) == 2);
    CHECK(fake_backend_saved_password(g.fb, "nuevo") == NULL);
    CHECK(g.r.password[0] == 0 && g.r.confirm[0] == 0);
    rig_free(&g);

    /* 注册页返回登录页：还原预填的历史账号 */
    rig_init(&g);
    fake_backend_remember(g.fb, "ana", "Ana", NULL, 0);
    rig_start(&g);
    router_go(&g.r, RT_REGISTER);
    CHECK(g.r.account[0] == 0);
    router_go(&g.r, RT_LOGIN);
    CHECK_STR(g.r.account, "ana");
    rig_free(&g);

    /* 服务端没有配置用户协议：不能注册 */
    rig_init(&g);
    fake_backend_set_agreement(g.fb, false, false);
    rig_start(&g);
    step(&g, 0.5);
    router_go(&g.r, RT_REGISTER);
    snprintf(g.r.account, sizeof g.r.account, "otro");
    snprintf(g.r.password, sizeof g.r.password, "secret9");
    snprintf(g.r.confirm, sizeof g.r.confirm, "secret9");
    router_set_agreed(&g.r, true);
    CHECK(!router_submit(&g.r));
    CHECK(g.r.fail == RF_AGREEMENT);
    CHECK_STR(router_fail_title(&g.r), TR(authAgreementRequired));
    CHECK(fake_backend_registers(g.fb) == 0);
    rig_free(&g);

    /* 注册请求发出后断网：结果不确定 */
    rig_init(&g);
    rig_start(&g);
    step(&g, 0.5);
    router_go(&g.r, RT_REGISTER);
    snprintf(g.r.account, sizeof g.r.account, "otro");
    snprintf(g.r.password, sizeof g.r.password, "secret9");
    snprintf(g.r.confirm, sizeof g.r.confirm, "secret9");
    router_set_agreed(&g.r, true);
    fake_backend_set_offline(g.fb, true);
    CHECK(router_submit(&g.r));
    step(&g, 0.5);
    CHECK(g.r.fail == RF_REG_UNCERTAIN);
    CHECK_STR(router_fail_title(&g.r), TR(meFailureUncertain));
    rig_free(&g);
}

/* ---------------------------------------------------------------- 扫码 */

void test_router_qr(void) {
    rig g;
    rig_init(&g);
    rig_start(&g);
    step(&g, 0.5);
    CHECK(g.r.qr.phase == CC_QRL_WAITING);
    char first[40];
    snprintf(first, sizeof first, "%s", g.r.qr_text);
    CHECK(first[0] != 0);
    /* 过期：不再显示二维码；刷新重新开始 */
    fake_backend_qr_expire(g.fb);
    step(&g, 0.1);
    CHECK(g.r.qr.phase == CC_QRL_EXPIRED);
    CHECK(g.r.qr_size == 0);
    router_qr_retry(&g.r);
    step(&g, 0.5);
    CHECK(fake_backend_qr_starts(g.fb) == 2);
    CHECK(g.r.qr.phase == CC_QRL_WAITING && g.r.qr_size > 0);
    CHECK(strcmp(g.r.qr_text, first) != 0);
    /* 手机确认：登录中 → 主界面，记录历史账号 */
    fake_backend_qr_confirm(g.fb, "ana");
    step(&g, 0.05);
    CHECK(g.r.qr.phase == CC_QRL_SIGNING_IN);
    step(&g, 0.5);
    CHECK(router_in_main(&g.r));
    CHECK(!g.r.qr_active);
    /* 会话被动结束：回账号密码页（扫码登录的账号已记录并预填）并显示原因 */
    fake_backend_end_session(g.fb, CC_SESSION_REVOKED, "");
    step(&g, 0.1);
    CHECK(!g.r.logged_in);
    CHECK(g.r.route == RT_LOGIN);
    CHECK(g.r.ended == CC_SESSION_REVOKED);
    CHECK_STR(router_ended_text(&g.r), TR(sessionCredentialsRejected));
    CHECK_STR(g.r.account, "ana");
    CHECK(g.r.remembered_n == 1);
    rig_free(&g);
}

/* ---------------------------------------------------------------- 会话结束、升级、诊断、偏好 */

void test_router_session_end(void) {
    rig g;
    rig_init(&g);
    fake_backend_sign_in(g.fb, "ana");
    rig_start(&g);
    CHECK(router_in_main(&g.r));
    /* 会话结束的 message 不区分服务端说明与内部诊断：一律按 code 用本地文案（复核 H1） */
    fake_backend_end_session(g.fb, CC_SESSION_BANNED, "Tu sesión ha caducado");
    step(&g, 0.1);
    CHECK(g.r.route == RT_LOGIN && !g.r.logged_in);
    CHECK_STR(router_ended_text(&g.r), TR(meFailureUnauthorized));
    /* 再次登录后提示清掉 */
    type_login(&g.r, "ana", "secret1");
    router_set_agreed(&g.r, true);
    CHECK(router_submit(&g.r));
    CHECK(g.r.ended == 0);
    step(&g, 0.5);
    CHECK(router_in_main(&g.r));
    /* 实时连接被服务端以 1008 终止（在别处下线）：界面退出登录并提示；核心的诊断原文不显示 */
    fake_backend_ws_stop(g.fb, CC_WS_STOP_POLICY, "服务端终止了连接（1008）");
    step(&g, 0.05);
    CHECK(g.r.signing_out);
    CHECK(fake_backend_end_passives(g.fb) == 1 && fake_backend_logouts(g.fb) == 0); /* 被动结束，不走手动退出 */
    step(&g, 0.5);
    CHECK(!g.r.logged_in && g.r.route == RT_LOGIN);
    CHECK(g.r.ended == RT_END_KICKED);
    CHECK_STR(router_ended_text(&g.r), TR(meFailureUnauthorized));
    rig_free(&g);

    /* 实时连接 426：强制升级 */
    rig_init(&g);
    fake_backend_sign_in(g.fb, "ana");
    rig_start(&g);
    fake_backend_ws_stop(g.fb, CC_WS_STOP_UPGRADE, "");
    step(&g, 0.1);
    CHECK(g.r.upgrade && !router_in_main(&g.r));
    CHECK(g.r.logged_in); /* 不退出登录 */
    rig_free(&g);
}

void test_router_upgrade(void) {
    rig g;
    rig_init(&g);
    rig_start(&g);
    fake_backend_set_update(g.fb, "4.1.0", 410, true, "Correcciones");
    step(&g, 0.1);
    CHECK(g.r.upgrade);
    CHECK(g.r.upd_last_result == CC_UPDATE_RESULT_MANDATORY);
    CHECK_STR(g.r.upd_version, "4.1.0");
    CHECK(!g.r.qr_active); /* 升级页不保持扫码 */
    /* 升级页上换页、提交都无效（仍盖住） */
    router_go(&g.r, RT_LOGIN);
    CHECK(g.r.upgrade);
    router_update_download(&g.r);
    cc_update_status us;
    g.be.update_status(g.be.core, &us);
    CHECK(us.phase == CC_UPDATE_DOWNLOADING);
    rig_free(&g);
}

void test_router_diag_prefs(void) {
    rig g;
    rig_init(&g);
    rig_start(&g);
    router_diag_open(&g.r, true);
    CHECK(g.r.diag_open && g.r.diag_state == RT_DIAG_RUNNING);
    step(&g, 0.5);
    CHECK(g.r.diag_state == RT_DIAG_OK);
    CHECK(g.r.diag_status == 200);
    fake_backend_set_offline(g.fb, true);
    router_diag_run(&g.r);
    step(&g, 0.5);
    CHECK(g.r.diag_state == RT_DIAG_FAIL);
    CHECK(g.r.diag_fail == CC_FAIL_OFFLINE);
    router_diag_open(&g.r, false);
    CHECK(!g.r.diag_open);
    /* 偏好：写回后端，后端推 PREFS_CHANGED 时重读 */
    router_set_theme(&g.r, CC_THEME_DARK);
    router_set_accent(&g.r, "violet");
    router_set_language(&g.r, "es");
    cc_app_prefs p;
    g.be.prefs_get(g.be.core, &p);
    CHECK(p.theme == CC_THEME_DARK);
    CHECK_STR(p.accent, "violet");
    CHECK_STR(p.language, "es");
    router_set_theme(&g.r, 99); /* 越界忽略 */
    CHECK(g.r.prefs.theme == CC_THEME_DARK);
    rig_free(&g);
}

void test_router_remembered(void) {
    rig g;
    rig_init(&g);
    fake_backend_add_account(g.fb, "luis", "secret2", "Luis", "u-luis");
    fake_backend_remember(g.fb, "ana", "Ana", "secret1", -1);
    fake_backend_remember(g.fb, "luis", "Luis", NULL, -1);
    rig_start(&g);
    CHECK(g.r.remembered_n == 2);
    /* 最近一个是 luis，没有保存密码：扫码页，账号预填 */
    CHECK_STR(g.r.account, g.r.remembered[0].username);
    int ana = strcmp(g.r.remembered[0].username, "ana") == 0 ? 0 : 1;
    router_select_remembered(&g.r, ana);
    CHECK_STR(g.r.account, "ana");
    CHECK_STR(g.r.password, "secret1");
    router_forget_remembered(&g.r, ana);
    CHECK(g.r.remembered_n == 1);
    CHECK(g.r.password[0] == 0); /* 当前账号被移除：清掉密码 */
    CHECK(fake_backend_saved_password(g.fb, "ana") == NULL);
    router_select_remembered(&g.r, 5); /* 越界忽略 */
    router_forget_remembered(&g.r, -1);
    CHECK(g.r.remembered_n == 1);
    rig_free(&g);
}

/* ---------------------------------------------------------------- 外壳列宽 */

void test_shell_layout(void) {
    shell_layout l;
    /* 设计稿 1280：与设计一致 */
    shell_layout_calc(1280, false, &l);
    CHECK(l.rail == 76 && l.list == 340 && l.chat == 1280 - 76 - 340 && l.info == 0 && !l.info_over_chat);
    shell_layout_calc(1280, true, &l);
    CHECK(l.list == 340 && l.info == 340 && l.chat == 1280 - 76 - 340 - 340);
    /* 窄：会话列收到 260 */
    shell_layout_calc(800, false, &l);
    CHECK(l.list == 324 && l.chat == 400);
    shell_layout_calc(700, false, &l);
    CHECK(l.list == 260 && l.chat == 700 - 76 - 260);
    /* 资料面板打开且放不下：先收起会话列 */
    shell_layout_calc(1000, true, &l);
    CHECK(l.list == 0 && l.info == 340 && l.chat == 1000 - 76 - 340 && !l.info_over_chat);
    /* 再窄：资料面板盖住聊天区 */
    shell_layout_calc(700, true, &l);
    CHECK(l.info_over_chat && l.chat == 0 && l.info > 0);
    /* 各列加起来等于窗口宽度，没有负宽度（含窗口尚未套用最小尺寸时的极窄宽度，复核 L6） */
    for (int w = 0; w <= 2000; w += (w < 600 ? 7 : 37))
        for (int open = 0; open < 2; open++) {
            shell_layout_calc((float)w, open, &l);
            float sum = l.rail + l.list + l.chat + (l.info_over_chat ? 0 : l.info);
            if (l.info_over_chat) sum = l.rail + l.list + l.info;
            CHECK(sum > w - 0.5f && sum < w + 0.5f);
            CHECK(l.rail >= 0 && l.list >= 0 && l.chat >= 0 && l.info >= 0);
        }
    shell_layout_calc(300, false, &l);
    CHECK(l.rail == 76 && l.list == 224 && l.chat == 0);
    shell_layout_calc(40, true, &l);
    CHECK(l.rail == 40 && l.list == 0 && l.chat == 0 && l.info == 0);
    shell_layout_calc(500, true, &l);
    CHECK(l.info_over_chat && l.list == 0 && l.info == 424);
}

/* ---------------------------------------------------------------- 已读上报去重 */

static int n_read;
static char read_room[64], read_vis[64];
static bool read_active, read_visible, read_latest, read_ctx;
static void (*inner_read)(void *core, const char *room, const cc_read_cond *c);
static void rec_read(void *core, const char *room, const cc_read_cond *c) {
    n_read++;
    snprintf(read_room, sizeof read_room, "%s", room ? room : "");
    read_active = room && c->window_active, read_visible = room && c->visible, read_latest = room && c->at_latest;
    read_ctx = room && c->viewing_context;
    snprintf(read_vis, sizeof read_vis, "%s", room && c->visible_latest_id ? c->visible_latest_id : "");
    if (inner_read) inner_read(core, room, c);
}

void test_bridge_read_update(void) {
    char path[2048], err[256];
    chatly_fixture_path("demo.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    CHECK(fk != NULL);
    if (!fk) return;
    bridge_source src;
    fake_core_source(fk, &src);
    inner_read = src.read_update;
    src.read_update = rec_read;
    n_read = 0;
    bridge *b = bridge_create(&src);
    bridge_read_update(b, true, true, true, NULL); /* 没有会话：不上报 */
    CHECK(n_read == 0);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, fake_core_initial_room(fk)));
    bridge_sync(b, 0);
    bridge_read_update(b, true, true, true, NULL);
    CHECK(n_read == 1);
    CHECK_STR(read_room, fake_core_initial_room(fk));
    CHECK(read_active && read_visible && read_latest && !read_ctx && read_vis[0] == 0);
    bridge_read_update(b, true, true, true, NULL); /* 条件不变：不重复 */
    CHECK(n_read == 1);
    bridge_read_update(b, false, true, true, NULL); /* 窗口失焦 */
    CHECK(n_read == 2 && !read_active);
    bridge_read_update(b, false, true, false, NULL);
    CHECK(n_read == 3 && !read_latest);
    /* 视口内最新一条变了（015：按视口逐步上报）：再转一次，原样带上 id；空串当没有 */
    bridge_read_update(b, true, true, false, "5");
    CHECK(n_read == 4);
    CHECK_STR(read_vis, "5");
    bridge_read_update(b, true, true, false, "5");
    CHECK(n_read == 4);
    bridge_read_update(b, true, true, false, "7");
    CHECK(n_read == 5);
    CHECK_STR(read_vis, "7");
    bridge_read_update(b, true, true, false, "");
    CHECK(n_read == 6 && read_vis[0] == 0);
    /* 离开会话：报一次 NULL */
    bridge_close_room(b);
    CHECK(n_read == 7 && read_room[0] == 0);
    bridge_read_update(b, true, true, true, NULL);
    CHECK(n_read == 7);
    bridge_close_room(b); /* 已关闭：不重复 */
    CHECK(n_read == 7);
    bridge_destroy(b);
    fake_core_destroy(fk);
}

/* ---------------------------------------------------------------- T020/T021 独立复核 */

static void sign_in_rig(rig *g) {
    rig_init(g);
    fake_backend_sign_in(g->fb, "ana");
    rig_start(g);
}

/* H1：核心的内部诊断（中文、“HTTP 401”“握手被拒（403）”“响应解析失败”）不出现在登录页 */
void test_router_hidden_diagnostics(void) {
    char msg[64];
    /* 失败分类：payload 带业务码且 message 不是核心补的“HTTP <状态>”才算服务端说明 */
    CHECK(router_classify("{\"fail\":5,\"status\":403,\"code\":40301}", 40301, false, msg, sizeof msg, "Cuenta bloqueada") == RF_BANNED);
    CHECK_STR(msg, "Cuenta bloqueada");
    CHECK(router_classify("{\"fail\":7,\"status\":502,\"code\":null}", 502, false, msg, sizeof msg, "HTTP 502") == RF_OTHER);
    CHECK_STR(msg, "");
    CHECK(router_classify("{\"fail\":8,\"status\":200,\"code\":null}", 0, false, msg, sizeof msg, "响应解析失败") == RF_OTHER);
    CHECK_STR(msg, "");
    CHECK(router_classify("{\"fail\":5,\"status\":403,\"code\":40301}", 40301, false, msg, sizeof msg, "HTTP 403") == RF_BANNED);
    CHECK_STR(msg, ""); /* 有业务码但服务端没给说明：核心补的状态码文字也不显示 */
    CHECK(router_classify("{\"fail\":11,\"status\":409,\"code\":40901}", 40901, true, msg, sizeof msg, "HTTP 409 conflict") == RF_ALREADY);
    CHECK_STR(msg, "HTTP 409 conflict"); /* 只排除纯“HTTP <数字>” */
    CHECK(router_classify("{\"fail\":1,\"status\":0,\"code\":null}", -5, false, msg, sizeof msg, "The Internet connection appears to be offline.") == RF_NETWORK);
    CHECK_STR(msg, "");

    /* 登录失败：没有业务码的诊断文字不进提示，标题用通用文案 */
    rig g;
    rig_init(&g);
    rig_start(&g);
    router_go(&g.r, RT_LOGIN);
    router_set_agreed(&g.r, true);
    type_login(&g.r, "ana", "secret1");
    fake_backend_fail_next(g.fb, CC_FAIL_SERVER, 502, 0, "HTTP 502");
    CHECK(router_submit(&g.r));
    step(&g, 0.5);
    CHECK(g.r.fail == RF_OTHER);
    CHECK_STR(router_fail_title(&g.r), TR(authRequestFailed));
    fake_backend_fail_next(g.fb, CC_FAIL_DECODING, 200, 0, "响应解析失败");
    CHECK(router_submit(&g.r));
    step(&g, 0.5);
    CHECK_STR(router_fail_title(&g.r), TR(authRequestFailed));
    /* 封禁但服务端没给说明（核心补了“HTTP 403”）：通用文案 */
    fake_backend_fail_next(g.fb, CC_FAIL_FORBIDDEN, 403, 40301, "HTTP 403");
    CHECK(router_submit(&g.r));
    step(&g, 0.5);
    CHECK(g.r.fail == RF_BANNED);
    CHECK_STR(router_fail_title(&g.r), TR(authRequestFailed));
    rig_free(&g);

    /* 会话被动结束：message 是“HTTP 401”或中文“登录已过期”——都按 code 用本地文案 */
    sign_in_rig(&g);
    fake_backend_end_session(g.fb, CC_SESSION_REVOKED, "HTTP 401");
    step(&g, 0.1);
    CHECK(g.r.ended == CC_SESSION_REVOKED);
    CHECK_STR(router_ended_text(&g.r), TR(sessionCredentialsRejected));
    rig_free(&g);
    sign_in_rig(&g);
    fake_backend_end_session(g.fb, CC_SESSION_ACCOUNT_DELETED, "登录已过期，请重新登录");
    step(&g, 0.1);
    CHECK_STR(router_ended_text(&g.r), TR(meFailureUnauthorized));
    rig_free(&g);

    /* 被踢：握手 403 的诊断原文不显示 */
    sign_in_rig(&g);
    fake_backend_ws_stop(g.fb, CC_WS_STOP_FORBIDDEN, "握手被拒（403）");
    step(&g, 0.5);
    CHECK(g.r.route == RT_LOGIN && g.r.ended == RT_END_KICKED);
    CHECK_STR(router_ended_text(&g.r), TR(meFailureUnauthorized));
    rig_free(&g);
}

/* M2：刷新后仍 401、用户不符同样按被踢退出；自己停、退出、会话已结束不处理 */
void test_router_ws_stop_reasons(void) {
    static const int kick[] = { CC_WS_STOP_UNAUTHORIZED, CC_WS_STOP_USER_MISMATCH, CC_WS_STOP_FORBIDDEN, CC_WS_STOP_POLICY };
    for (size_t i = 0; i < sizeof kick / sizeof kick[0]; i++) {
        rig g;
        sign_in_rig(&g);
        fake_backend_ws_stop(g.fb, kick[i], "");
        step(&g, 0.05);
        CHECK(g.r.signing_out);
        CHECK(fake_backend_end_passives(g.fb) == 1 && fake_backend_logouts(g.fb) == 0);
        step(&g, 0.5);
        CHECK(!g.r.logged_in && g.r.route == RT_LOGIN && g.r.ended == RT_END_KICKED);
        rig_free(&g);
    }
    static const int keep[] = { CC_WS_STOP_REQUESTED, CC_WS_STOP_LOGOUT, CC_WS_STOP_SESSION, CC_WS_STOP_NONE };
    for (size_t i = 0; i < sizeof keep / sizeof keep[0]; i++) {
        rig g;
        sign_in_rig(&g);
        fake_backend_ws_stop(g.fb, keep[i], "");
        step(&g, 0.5);
        CHECK(router_in_main(&g.r) && !g.r.signing_out && g.r.ended == 0);
        CHECK(fake_backend_logouts(g.fb) == 0 && fake_backend_end_passives(g.fb) == 0);
        rig_free(&g);
    }
}

/* L1：退出命令发不出去（返回 0）时不留在“正在退出”：手动退出与被踢都一样 */
void test_router_logout_refused(void) {
    rig g;
    sign_in_rig(&g);
    fake_backend_refuse_logout(g.fb, true);
    router_logout(&g.r);
    CHECK(!g.r.signing_out && g.r.logged_in);
    CHECK(fake_backend_logouts(g.fb) == 1);
    fake_backend_ws_stop(g.fb, CC_WS_STOP_POLICY, "");
    step(&g, 0.1);
    CHECK(fake_backend_end_passives(g.fb) == 1 && fake_backend_logouts(g.fb) == 1);
    CHECK(!g.r.signing_out);
    /* 之后退出能发出去：照常退出 */
    fake_backend_refuse_logout(g.fb, false);
    router_logout(&g.r);
    CHECK(g.r.signing_out);
    step(&g, 0.5);
    CHECK(!g.r.logged_in && !g.r.signing_out && !router_in_main(&g.r));
    CHECK(g.r.ended == 0); /* 手动退出：不带上次被踢的提示 */
    rig_free(&g);
}

/* 核心缺口 1/2 接入：失败与会话结束的 payload 带 server_message 时只认它（message 是内部诊断也不显示）；被踢走被动结束入口 */
void test_router_server_message(void) {
    char msg[128];
    /* 有业务码但 server_message 为 null（核心补的说明）：不显示 message */
    CHECK(router_classify("{\"fail\":5,\"status\":403,\"code\":40301,\"server_message\":null}", 40301, false, msg, sizeof msg,
                          "Cuenta bloqueada") == RF_BANNED);
    CHECK_STR(msg, "");
    /* 服务端说明：显示 server_message，不显示 message */
    CHECK(router_classify("{\"fail\":5,\"status\":403,\"code\":40301,\"server_message\":\"Cuenta bloqueada\"}", 40301, false, msg,
                          sizeof msg, "HTTP 403") == RF_BANNED);
    CHECK_STR(msg, "Cuenta bloqueada");
    /* 没有业务码但服务端给了说明（旧判断会丢掉）：照显示 */
    CHECK(router_classify("{\"fail\":7,\"status\":503,\"code\":null,\"server_message\":\"Mantenimiento\"}", 503, false, msg,
                          sizeof msg, "Mantenimiento") == RF_OTHER);
    CHECK_STR(msg, "Mantenimiento");
    /* 会话结束：server_message 有则显示，没有用本地文案 */
    rig g;
    sign_in_rig(&g);
    fake_backend_end_session_server(g.fb, CC_SESSION_BANNED, "HTTP 403", "Tu cuenta fue suspendida");
    step(&g, 0.1);
    CHECK(g.r.route == RT_LOGIN && g.r.ended == CC_SESSION_BANNED);
    CHECK_STR(router_ended_text(&g.r), "Tu cuenta fue suspendida");
    {
        /* 非西语/简中界面：服务端说明是中文原文，不显示，用本地文案 */
        ui_lang saved = ui_i18n_lang();
        ui_i18n_set_lang(UI_LANG_EN);
        CHECK_STR(router_ended_text(&g.r), TR(meFailureUnauthorized));
        ui_i18n_set_lang(saved);
    }
    rig_free(&g);
    /* 登录失效即使带服务端说明也用本地文案 */
    sign_in_rig(&g);
    fake_backend_end_session_server(g.fb, CC_SESSION_REVOKED, "HTTP 401", "令牌已过期，请重新登录");
    step(&g, 0.1);
    CHECK_STR(router_ended_text(&g.r), TR(sessionCredentialsRejected));
    rig_free(&g);
    /* 超长说明按 UTF-8 字符边界截断 */
    sign_in_rig(&g);
    {
        char longmsg[600];
        size_t k = 0;
        while (k + 3 < sizeof longmsg) { memcpy(longmsg + k, "\xE5\xB0\x81", 3); k += 3; } /* “封” */
        longmsg[k] = 0;
        fake_backend_end_session_server(g.fb, CC_SESSION_BANNED, "HTTP 403", longmsg);
        step(&g, 0.1);
        size_t m = strlen(g.r.ended_msg);
        CHECK(m > 0 && m < sizeof g.r.ended_msg && m % 3 == 0);
    }
    rig_free(&g);
    sign_in_rig(&g);
    fake_backend_end_session_server(g.fb, CC_SESSION_REVOKED, "登录已过期，请重新登录", NULL);
    step(&g, 0.1);
    CHECK_STR(router_ended_text(&g.r), TR(sessionCredentialsRejected));
    rig_free(&g);
    /* 被踢：走被动结束（不走手动退出），结束后停在登录页、本地文案 */
    sign_in_rig(&g);
    fake_backend_ws_stop(g.fb, CC_WS_STOP_POLICY, "服务端终止了连接（1008）");
    step(&g, 0.05);
    CHECK(g.r.signing_out);
    step(&g, 0.5);
    CHECK(!g.r.logged_in && g.r.route == RT_LOGIN && g.r.ended == RT_END_KICKED && !g.r.signing_out);
    CHECK(fake_backend_end_passives(g.fb) == 1 && fake_backend_logouts(g.fb) == 0);
    CHECK_STR(router_ended_text(&g.r), TR(meFailureUnauthorized));
    rig_free(&g);
}

/* L2：手机已确认（兑换中）时切到账号密码页，兑换仍成功：照样记录为历史账号 */
void test_router_qr_switch_signing_in(void) {
    rig g;
    rig_init(&g);
    fake_backend_qr_signin_wins(g.fb, true);
    rig_start(&g);
    step(&g, 0.5);
    CHECK(g.r.qr.phase == CC_QRL_WAITING);
    fake_backend_qr_confirm(g.fb, "ana");
    step(&g, 0.05);
    CHECK(g.r.qr.phase == CC_QRL_SIGNING_IN);
    router_go(&g.r, RT_LOGIN);
    CHECK(g.r.route == RT_LOGIN);
    step(&g, 0.5);
    CHECK(router_in_main(&g.r));
    cc_remembered_account acc[CC_REMEMBERED_MAX];
    size_t n = g.be.remembered_list(g.be.core, acc, CC_REMEMBERED_MAX);
    CHECK(n == 1 && strcmp(acc[0].username, "ana") == 0);
    CHECK(g.r.qr.phase == CC_QRL_IDLE); /* 登录后扫码状态复位，不影响之后的判断 */
    rig_free(&g);
}

/* L3：开始扫码失败停在“失败”，不每帧重试；用户点重试才再开始 */
void test_router_qr_start_failed(void) {
    rig g;
    rig_init(&g);
    fake_backend_refuse_qr_start(g.fb, true);
    rig_start(&g);
    step(&g, 3.0);
    CHECK(fake_backend_qr_starts(g.fb) == 1);
    CHECK(!g.r.qr_active && g.r.qr_start_failed);
    CHECK(g.r.qr.phase == CC_QRL_FAILED);
    fake_backend_refuse_qr_start(g.fb, false);
    router_qr_retry(&g.r);
    step(&g, 0.5);
    CHECK(fake_backend_qr_starts(g.fb) == 2);
    CHECK(g.r.qr_active && !g.r.qr_start_failed && g.r.qr.phase == CC_QRL_WAITING);
    /* 换页再回来：重新开始 */
    fake_backend_refuse_qr_start(g.fb, true);
    router_go(&g.r, RT_LOGIN);
    step(&g, 0.1);
    router_go(&g.r, RT_QR);
    step(&g, 1.0);
    CHECK(fake_backend_qr_starts(g.fb) == 3 && g.r.qr_start_failed);
    router_go(&g.r, RT_LOGIN);
    step(&g, 0.1);
    CHECK(!g.r.qr_start_failed);
    rig_free(&g);
}

/* L7：网络诊断每次打开都重测；L8：偏好写回失败撤回并提示 */
void test_router_diag_reopen_prefs_fail(void) {
    rig g;
    rig_init(&g);
    rig_start(&g);
    fake_backend_set_offline(g.fb, true);
    router_diag_open(&g.r, true);
    step(&g, 0.5);
    CHECK(g.r.diag_state == RT_DIAG_FAIL);
    router_diag_open(&g.r, false);
    fake_backend_set_offline(g.fb, false);
    router_diag_open(&g.r, true);
    CHECK(g.r.diag_state == RT_DIAG_RUNNING); /* 不显示上次的失败 */
    router_diag_open(&g.r, true);             /* 已打开：重复调用不重复发 */
    step(&g, 0.5);
    CHECK(g.r.diag_state == RT_DIAG_OK);

    router_set_theme(&g.r, CC_THEME_LIGHT);
    CHECK(!g.r.prefs_save_failed);
    fake_backend_set_prefs_rc(g.fb, CC_ERR_INVALID);
    router_set_theme(&g.r, CC_THEME_DARK);
    CHECK(g.r.prefs_save_failed);
    CHECK(g.r.prefs.theme == CC_THEME_LIGHT);
    g.r.prefs_save_failed = false;
    fake_backend_set_prefs_rc(g.fb, CC_ERR_IO); /* 新值已生效但没落盘：写回旧值 */
    router_set_accent(&g.r, "violet");
    CHECK(g.r.prefs_save_failed);
    CHECK(strcmp(g.r.prefs.accent, "violet") != 0);
    cc_app_prefs p;
    g.be.prefs_get(g.be.core, &p);
    CHECK(strcmp(p.accent, "violet") != 0);
    fake_backend_set_prefs_rc(g.fb, 0);
    g.r.prefs_save_failed = false;
    router_set_language(&g.r, "es");
    CHECK(!g.r.prefs_save_failed && strcmp(g.r.prefs.language, "es") == 0);
    rig_free(&g);
}

/* M3：请求头与界面语言同一规则：版本策略 → 保存的偏好 → 系统语言 */
void test_router_resolve_lang(void) {
    const char *fr[] = { "fr-FR" }, *pt[] = { "pt-BR" }, *tw[] = { "zh-TW" };
    CHECK(router_resolve_lang(CC_EDITION_NORMAL, NULL, fr, 1) == UI_LANG_FR);
    CHECK(router_resolve_lang(CC_EDITION_NORMAL, "", pt, 1) == UI_LANG_ES);   /* 不支持：正常版回退西语 */
    CHECK(router_resolve_lang(CC_EDITION_ZH, NULL, pt, 1) == UI_LANG_ZH);     /* 中文特供版回退简体中文 */
    CHECK(router_resolve_lang(CC_EDITION_NORMAL, "ja", fr, 1) == UI_LANG_JA); /* 保存的偏好优先于系统 */
    CHECK(router_resolve_lang(CC_EDITION_NORMAL, "zh-Hant", NULL, 0) == UI_LANG_ZH_HANT);
    CHECK(router_resolve_lang(CC_EDITION_ES, "ja", tw, 1) == UI_LANG_ES);     /* 西语固定版恒为西语 */
    CHECK(router_resolve_lang(CC_EDITION_ES, NULL, tw, 1) == UI_LANG_ES);
    CHECK(router_resolve_lang(-1, NULL, tw, 1) == UI_LANG_ZH_HANT);           /* 未知版本按正常版 */
}

/* M4：正在退出时 bridge 不转发改动类命令；L5：语言变了视图模型文案按新语言重建 */
static int n_sent;
static cc_req (*inner_send)(void *core, const char *room, const char *text);
static cc_req rec_send(void *core, const char *room, const char *text) {
    n_sent++;
    return inner_send ? inner_send(core, room, text) : 0;
}

void test_bridge_blocked_relabel(void) {
    char path[2048], err[256];
    chatly_fixture_path("demo.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    CHECK(fk != NULL);
    if (!fk) return;
    ui_lang lang0 = ui_i18n_lang();
    ui_i18n_set_lang(UI_LANG_ZH);
    bridge_source src;
    fake_core_source(fk, &src);
    inner_send = src.send_text;
    src.send_text = rec_send;
    n_sent = 0;
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "g-vip"));
    bridge_sync(b, 0);
    bridge_set_blocked(b, true);
    CHECK(bridge_blocked(b));
    CHECK(!bridge_send_text(b, "hola"));
    CHECK(n_sent == 0);
    bridge_set_blocked(b, false);
    CHECK(bridge_send_text(b, "hola"));
    CHECK(n_sent == 1);
    bridge_sync(b, 0.1);
    bridge_sync(b, 0.2);
    const vm_chat *c = bridge_find_chat(b, "g-vip");
    CHECK(c && c->last_out);
    CHECK(c && c->last_sender && strcmp(c->last_sender, ui_tr_in(UI_LANG_ZH, I18N_v4GrpYou)) == 0);
    /* 换语言：没通知 bridge 时仍是旧文案；通知后快照没变也按新语言重建 */
    ui_i18n_set_lang(UI_LANG_ES);
    bridge_sync(b, 0.3);
    c = bridge_find_chat(b, "g-vip");
    CHECK(c && c->last_sender && strcmp(c->last_sender, ui_tr_in(UI_LANG_ZH, I18N_v4GrpYou)) == 0);
    bridge_relabel(b);
    CHECK(bridge_sync(b, 0.4));
    c = bridge_find_chat(b, "g-vip");
    CHECK(c && c->last_sender && strcmp(c->last_sender, ui_tr_in(UI_LANG_ES, I18N_v4GrpYou)) == 0);
    bridge_destroy(b);
    fake_core_destroy(fk);
    ui_i18n_set_lang(lang0);
}

/* 兑换中文特供套餐（zh_customer）后自动切简体中文：桥接带出 plan code，路由按版本与结果决定 */
static bool redeem_via_fake_core(const char *code, vm_redeem *out) {
    char path[2048], err[256];
    chatly_fixture_path("t023_zh.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    CHECK(fk != NULL);
    if (!fk) return false;
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    double t = 0;
    bridge_sync(b, t);
    bool got = false;
    CHECK(bridge_sub_redeem(b, code));
    for (int i = 0; i < 20 && !got; i++) {
        t += 0.3;
        bridge_sync(b, t);
        got = bridge_sub_take_result(b, out);
    }
    bridge_destroy(b);
    fake_core_destroy(fk);
    return got;
}

void test_router_redeem_zh_language(void) {
    vm_redeem r;
    memset(&r, 0, sizeof r);
    CHECK(redeem_via_fake_core("ZHCUSTOM1", &r));
    CHECK(r.ok && !strcmp(r.plan_code, "zh_customer"));
    vm_redeem pro;
    memset(&pro, 0, sizeof pro);
    CHECK(redeem_via_fake_core("PRO30DAY", &pro));
    CHECK(pro.ok && !strcmp(pro.plan_code, "pro"));
    vm_redeem bad;
    memset(&bad, 0, sizeof bad);
    CHECK(redeem_via_fake_core("USEDUP01", &bad));
    CHECK(!bad.ok);

    rig g;
    /* 正常版：手动选过西语也被切到简体中文并持久化 */
    rig_init(&g);
    fake_backend_set_edition(g.fb, CC_EDITION_NORMAL);
    rig_start(&g);
    router_set_language(&g.r, "es");
    CHECK(router_apply_redeem_language(&g.r, r.ok, r.plan_code));
    CHECK_STR(g.r.prefs.language, "zh-Hans");
    cc_app_prefs p;
    g.be.prefs_get(g.be.core, &p);
    CHECK_STR(p.language, "zh-Hans");
    CHECK(!router_apply_redeem_language(&g.r, r.ok, r.plan_code));   /* 已是中文：不重复 */
    rig_free(&g);
    /* 其他套餐、失败、空 code：不切 */
    rig_init(&g);
    rig_start(&g);
    router_set_language(&g.r, "es");
    CHECK(!router_apply_redeem_language(&g.r, pro.ok, pro.plan_code));
    CHECK(!router_apply_redeem_language(&g.r, bad.ok, "zh_customer"));
    CHECK(!router_apply_redeem_language(&g.r, true, ""));
    CHECK(!router_apply_redeem_language(&g.r, true, NULL));
    CHECK_STR(g.r.prefs.language, "es");
    rig_free(&g);
    /* 西语固定版：不切 */
    rig_init(&g);
    fake_backend_set_edition(g.fb, CC_EDITION_ES);
    rig_start(&g);
    router_set_language(&g.r, "es");
    CHECK(!router_apply_redeem_language(&g.r, r.ok, r.plan_code));
    CHECK_STR(g.r.prefs.language, "es");
    rig_free(&g);
    /* 中文特供版：同样生效 */
    rig_init(&g);
    fake_backend_set_edition(g.fb, CC_EDITION_ZH);
    rig_start(&g);
    router_set_language(&g.r, "ja");
    CHECK(router_apply_redeem_language(&g.r, r.ok, r.plan_code));
    CHECK_STR(g.r.prefs.language, "zh-Hans");
    rig_free(&g);
}
