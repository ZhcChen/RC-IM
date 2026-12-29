/* 设置页纯逻辑（022 T050 本机部分、T053）：代理地址拆分、字号、更新卡片状态与失败文案、安装方式、日志天数与文件名、
 * 字节数显示、Windows 安装参数；路由的整体写偏好（撤回与静默不合法）、手动检查的进行中标记与取消下载。不依赖 CUI。 */
#include "bridge_settings.h"
#include "fake/fake_backend.h"
#include "platform/platform_common.h"
#include "router.h"
#include "ui_check.h"

#include <stdlib.h>

void test_settings_proxy_parse(void) {
    char host[256] = "keep";
    int port = -7;
    CHECK(bset_proxy_parse("127.0.0.1:7890", host, sizeof host, &port));
    CHECK_STR(host, "127.0.0.1");
    CHECK(port == 7890);
    CHECK(bset_proxy_parse("  proxy.example.com:8080 \t", host, sizeof host, &port));
    CHECK_STR(host, "proxy.example.com");
    CHECK(port == 8080);
    CHECK(bset_proxy_parse("[::1]:3128", host, sizeof host, &port));
    CHECK_STR(host, "[::1]");
    CHECK(port == 3128);
    CHECK(bset_proxy_parse("h:1", host, sizeof host, &port) && port == 1);
    CHECK(bset_proxy_parse("h:65535", host, sizeof host, &port) && port == 65535);
    /* 不合法：不改输出 */
    snprintf(host, sizeof host, "keep");
    port = -7;
    static const char *const BAD[] = { "", "   ", "host", "host:", ":80", "host:0", "host:65536", "host:99999", "host:123456",
                                       "host:8o", "host:+80", "host:-1", "::1:80", "a:b:80", "[::1]", "[::1]80", "[::1]:", "[::1]x80", "h:0000080",
                                       "ho st:80", "host :80", "host: 80" };
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        bool ok = bset_proxy_parse(BAD[i], host, sizeof host, &port);
        if (ok) fprintf(stderr, "    误收：[%s]\n", BAD[i]);
        CHECK(!ok);
    }
    CHECK_STR(host, "keep");
    CHECK(port == -7);
    /* 主机放不下（不截断成别的主机） */
    char small[4];
    CHECK(!bset_proxy_parse("abcd:80", small, sizeof small, &port));
    CHECK(bset_proxy_parse("abc:80", small, sizeof small, &port));
    CHECK(!bset_proxy_parse(NULL, host, sizeof host, &port));
    /* 拼接 */
    cc_app_prefs p;
    cc_prefs_defaults(&p);
    char out[300];
    bset_proxy_format(&p, out, sizeof out);
    CHECK_STR(out, "");
    snprintf(p.proxy_host, sizeof p.proxy_host, "[fe80::1]");
    p.proxy_port = 8888;
    bset_proxy_format(&p, out, sizeof out);
    CHECK_STR(out, "[fe80::1]:8888");
    p.proxy_port = 0;
    bset_proxy_format(&p, out, sizeof out);
    CHECK_STR(out, "[fe80::1]");
}

void test_settings_font_and_bytes(void) {
    CHECK(bset_font_px(CC_FONT_SMALL) == 13);
    CHECK(bset_font_px(CC_FONT_STANDARD) == 15);
    CHECK(bset_font_px(CC_FONT_LARGE) == 17);
    CHECK(bset_font_px(CC_FONT_XLARGE) == 19);
    CHECK(bset_font_px(-1) == 15 && bset_font_px(9) == 15);
    CHECK(bset_font_line_h(CC_FONT_STANDARD) > 20.69f && bset_font_line_h(CC_FONT_STANDARD) < 20.71f);   /* 同原来的 TEXT_LH */
    CHECK(bset_font_line_h(CC_FONT_XLARGE) > 26.2f && bset_font_line_h(CC_FONT_XLARGE) < 26.3f);
    char b[32];
    bset_format_bytes(0, b, sizeof b);
    CHECK_STR(b, "0 B");
    bset_format_bytes(1023, b, sizeof b);
    CHECK_STR(b, "1023 B");
    bset_format_bytes(1024, b, sizeof b);
    CHECK_STR(b, "1.0 KB");
    bset_format_bytes(90597376, b, sizeof b);
    CHECK_STR(b, "86.4 MB");
    bset_format_bytes(3ull << 30, b, sizeof b);
    CHECK_STR(b, "3.0 GB");
    bset_format_bytes(5ull << 40, b, sizeof b);
    CHECK_STR(b, "5.0 TB");
}

void test_settings_update_view(void) {
    cc_update_status st;
    memset(&st, 0, sizeof st);
    CHECK(bset_update_view(NULL, false, -1) == BSET_UPD_IDLE);
    CHECK(bset_update_view(&st, false, -1) == BSET_UPD_IDLE);
    CHECK(bset_update_view(&st, true, -1) == BSET_UPD_CHECKING);
    st.checking = true;
    CHECK(bset_update_view(&st, false, -1) == BSET_UPD_CHECKING);
    st.checking = false;
    CHECK(bset_update_view(&st, false, CC_UPDATE_RESULT_FAILED) == BSET_UPD_CHECK_FAILED);
    CHECK(bset_update_view(&st, false, CC_UPDATE_RESULT_NONE) == BSET_UPD_LATEST);
    st.phase = CC_UPDATE_UP_TO_DATE;
    CHECK(bset_update_view(&st, false, -1) == BSET_UPD_LATEST);
    CHECK(bset_update_view(&st, false, CC_UPDATE_RESULT_FAILED) == BSET_UPD_CHECK_FAILED);   /* 最近一次失败优先 */
    /* 有版本：下载阶段优先于检查结果，检查中也保持 */
    st.has_release = true;
    st.phase = CC_UPDATE_AVAILABLE;
    CHECK(bset_update_view(&st, true, CC_UPDATE_RESULT_FAILED) == BSET_UPD_AVAILABLE);
    st.phase = CC_UPDATE_DOWNLOADING;
    CHECK(bset_update_view(&st, false, -1) == BSET_UPD_DOWNLOADING);
    st.phase = CC_UPDATE_READY;
    CHECK(bset_update_view(&st, true, -1) == BSET_UPD_READY);
    st.phase = CC_UPDATE_FAILED;
    st.fail = CC_UPDATE_FAIL_CHECKSUM_MISMATCH;
    CHECK(bset_update_view(&st, false, -1) == BSET_UPD_FAILED);
    st.fail = CC_UPDATE_FAIL_CANCELLED;   /* 取消：回到可下载（已下的部分保留） */
    CHECK(bset_update_view(&st, false, -1) == BSET_UPD_AVAILABLE);
    /* phase 说有版本但没有版本信息：不显示下载卡片 */
    st.has_release = false;
    st.phase = CC_UPDATE_AVAILABLE;
    CHECK(bset_update_view(&st, false, -1) == BSET_UPD_IDLE);
    st.phase = CC_UPDATE_FAILED;
    CHECK(bset_update_view(&st, false, CC_UPDATE_RESULT_NONE) == BSET_UPD_LATEST);
    /* 失败文案（同强制升级页） */
    CHECK(bset_update_fail_key(CC_UPDATE_FAIL_NO_PACKAGE) == I18N_updateFailNoPackage);
    CHECK(bset_update_fail_key(CC_UPDATE_FAIL_MISSING_CHECKSUM) == I18N_updateFailMissingChecksum);
    CHECK(bset_update_fail_key(CC_UPDATE_FAIL_SIZE_MISMATCH) == I18N_updateFailIntegrity);
    CHECK(bset_update_fail_key(CC_UPDATE_FAIL_CHECKSUM_MISMATCH) == I18N_updateFailIntegrity);
    CHECK(bset_update_fail_key(CC_UPDATE_FAIL_STORAGE) == I18N_updateFailStorage);
    CHECK(bset_update_fail_key(CC_UPDATE_FAIL_NETWORK) == I18N_updateFailNetwork);
    CHECK(bset_update_fail_key(CC_UPDATE_FAIL_REJECTED) == I18N_updateFailNetwork);
    /* 进度 */
    st.total = 0;
    CHECK(bset_update_frac(&st) < 0);
    st.total = 200;
    st.done = 50;
    CHECK(bset_update_frac(&st) > 0.249f && bset_update_frac(&st) < 0.251f);
    st.done = 400;
    CHECK(bset_update_frac(&st) == 1.0f);
    CHECK(bset_update_frac(NULL) < 0);
}

void test_settings_install_and_logs(void) {
    CHECK(bset_install_action("windows", "C:\\Users\\a\\AppData\\updates\\Chatly-setup.exe") == BSET_INSTALL_RUN);
    CHECK(bset_install_action("windows", "C:\\u\\Chatly-SETUP.EXE") == BSET_INSTALL_RUN);
    CHECK(bset_install_action("windows", "C:\\u\\Chatly-windows.zip") == BSET_INSTALL_UNSUPPORTED);   /* 便携包：缺口 */
    CHECK(bset_install_action("windows", "C:\\u\\.exe") == BSET_INSTALL_UNSUPPORTED);
    CHECK(bset_install_action("windows", "") == BSET_INSTALL_UNSUPPORTED);
    CHECK(bset_install_action("macos", "/Users/a/Library/Application Support/Chatly/updates/package.dmg") == BSET_INSTALL_REVEAL);
    CHECK(bset_install_action("linux", "/home/a/pkg.tar.gz") == BSET_INSTALL_REVEAL);
    CHECK(bset_install_action("plan9", "/a.exe") == BSET_INSTALL_UNSUPPORTED);
    CHECK(bset_install_action(NULL, "/a.exe") == BSET_INSTALL_UNSUPPORTED);
    CHECK(bset_install_action("macos", NULL) == BSET_INSTALL_UNSUPPORTED);
#if defined(_WIN32)
    CHECK_STR(bset_platform(), "windows");
#elif defined(__APPLE__)
    CHECK_STR(bset_platform(), "macos");
#endif
    int d = -1;
    CHECK(bset_log_days_parse("7", &d) && d == 7);
    CHECK(bset_log_days_parse(" 30 ", &d) && d == 30);
    CHECK(bset_log_days_parse("01", &d) && d == 1);
    d = -1;
    static const char *const BAD[] = { "", " ", "0", "31", "100", "-1", "+5", "5.0", "5d", "007" };
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) CHECK(!bset_log_days_parse(BAD[i], &d));
    CHECK(d == -1);
    CHECK(!bset_log_days_parse(NULL, &d));
    char name[64];
    bset_log_default_name((time_t)1700000000, name, sizeof name);
    CHECK(strncmp(name, "chatly-logs-2023111", 19) == 0 && strlen(name) == strlen("chatly-logs-20231114-221320.zip"));
    CHECK(strcmp(name + strlen(name) - 4, ".zip") == 0);
    /* Windows 安装参数（同 Flutter innoSetupArguments） */
    char a[512];
    CHECK(plat_installer_args("C:\\Users\\a\\AppData\\Local\\Programs\\Chatly", true, a, sizeof a) > 0);
    CHECK_STR(a, "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS /DIR=\"C:\\Users\\a\\AppData\\Local\\Programs\\Chatly\" /RELAUNCH=1");
    CHECK(plat_installer_args("D:\\Chatly\\\\", true, a, sizeof a) > 0);   /* 末尾的 \ 去掉：免得 \" 被当转义 */
    CHECK_STR(a, "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS /DIR=\"D:\\Chatly\" /RELAUNCH=1");
    CHECK(plat_installer_args("D:\\", true, a, sizeof a) > 0);   /* 盘符根目录保留 */
    CHECK_STR(a, "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS /DIR=\"D:\\\" /RELAUNCH=1");
    CHECK(plat_installer_args("C:\\Program Files\\Chatly", false, a, sizeof a) > 0);
    CHECK_STR(a, "/CLOSEAPPLICATIONS /RELAUNCH=1");
    CHECK(plat_installer_args("C:\\a\"b", true, a, sizeof a) > 0);   /* 含引号：按不可写 */
    CHECK_STR(a, "/CLOSEAPPLICATIONS /RELAUNCH=1");
    CHECK(plat_installer_args("", true, a, sizeof a) > 0);
    CHECK_STR(a, "/CLOSEAPPLICATIONS /RELAUNCH=1");
    char tiny[16];
    CHECK(plat_installer_args("C:\\x", true, tiny, sizeof tiny) == -1 && tiny[0] == 0);
}

/* 路由：整体写偏好（撤回、静默不合法）、手动检查标记、取消下载 */
static void step(router *r, double *t, double secs) {
    for (double s = 0; s <= secs; s += 0.05) {
        *t += 0.05;
        router_frame(r, *t);
    }
}
void test_settings_router(void) {
    fake_backend *fb = fake_backend_create();
    app_backend be;
    fake_backend_get(fb, &be);
    router r;
    router_init(&r, &be);
    double t = 0;
    cc_app_prefs p = r.prefs;
    p.font_scale = CC_FONT_XLARGE;
    p.send_key = CC_SEND_MOD_ENTER;
    CHECK(router_set_prefs(&r, &p, false) == 0 && !r.prefs_save_failed);
    CHECK(fake_backend_prefs(fb)->font_scale == CC_FONT_XLARGE && fake_backend_prefs(fb)->send_key == CC_SEND_MOD_ENTER);
    /* 手动代理：主机不合法 → CC_ERR_INVALID，静默（字段错误由页面显示），偏好不变 */
    cc_app_prefs bad = r.prefs;
    bad.proxy_mode = CC_PROXY_MODE_MANUAL;
    snprintf(bad.proxy_host, sizeof bad.proxy_host, "bad host");
    bad.proxy_port = 80;
    CHECK(router_set_prefs(&r, &bad, true) == CC_ERR_INVALID);
    CHECK(!r.prefs_save_failed && r.prefs.proxy_mode == CC_PROXY_MODE_AUTO && fake_backend_prefs(fb)->proxy_mode == CC_PROXY_MODE_AUTO);
    CHECK(router_set_prefs(&r, &bad, false) == CC_ERR_INVALID && r.prefs_save_failed);   /* 不静默：照常提示 */
    r.prefs_save_failed = false;
    bad.proxy_port = 0;
    snprintf(bad.proxy_host, sizeof bad.proxy_host, "127.0.0.1");
    CHECK(router_set_prefs(&r, &bad, true) == CC_ERR_INVALID);
    cc_app_prefs good = r.prefs;
    good.proxy_mode = CC_PROXY_MODE_MANUAL;
    snprintf(good.proxy_host, sizeof good.proxy_host, "127.0.0.1");
    good.proxy_port = 7890;
    CHECK(router_set_prefs(&r, &good, true) == 0 && r.prefs.proxy_port == 7890 && fake_backend_prefs(fb)->proxy_port == 7890);
    /* 落盘失败（CC_ERR_IO）：撤回到原值并提示，静默也照样提示 */
    fake_backend_set_prefs_rc(fb, CC_ERR_IO);
    cc_app_prefs io = r.prefs;
    io.font_scale = CC_FONT_SMALL;
    CHECK(router_set_prefs(&r, &io, true) == CC_ERR_IO && r.prefs_save_failed && r.prefs.font_scale == CC_FONT_XLARGE);
    CHECK(fake_backend_prefs(fb)->font_scale == CC_FONT_XLARGE);
    fake_backend_set_prefs_rc(fb, 0);
    r.prefs_save_failed = false;
    CHECK(router_set_prefs(&r, NULL, false) == CC_ERR_INVALID);
    /* 手动检查：结果回来之前算“正在检查”，同一 req 的结果清掉；自动检查（req 0）的结果不清 */
    router_update_check(&r);
    CHECK(r.upd_check_req != 0);
    step(&r, &t, 0.5);
    CHECK(r.upd_check_req == 0 && r.upd_last_result == CC_UPDATE_RESULT_NONE);
    fake_backend_set_update_check_fail(fb, true);
    router_update_check(&r);
    step(&r, &t, 0.5);
    CHECK(r.upd_check_req == 0 && r.upd_last_result == CC_UPDATE_RESULT_FAILED);
    fake_backend_set_update_check_fail(fb, false);
    /* 下载与取消 */
    CHECK(!router_update_cancel(&r));   /* 没在下载 */
    fake_backend_set_update(fb, "4.1.0", 410, false, "Notas");
    router_update_download(&r);
    cc_update_status st;
    be.update_status(be.core, &st);
    CHECK(st.phase == CC_UPDATE_DOWNLOADING && fake_backend_update_downloads(fb) == 1);
    CHECK(router_update_cancel(&r) && fake_backend_update_cancels(fb) == 1);
    be.update_status(be.core, &st);
    CHECK(st.phase == CC_UPDATE_FAILED && st.fail == CC_UPDATE_FAIL_CANCELLED);
    CHECK(bset_update_view(&st, false, r.upd_last_result) == BSET_UPD_AVAILABLE);
    /* 没有取消接口的后端 */
    r.be.update_cancel = NULL;
    CHECK(!router_update_cancel(&r));
    fake_backend_destroy(fb);
}
