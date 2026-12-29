/* Chatly v4 桌面端（CUI）窗口入口（022 T020）。
 *
 * 默认启动真实核心：数据目录（plat_data_dir：环境变量 CHATLY_DATA_DIR 优先，否则正式 / dev 版各自的目录）、日志
 * （<数据目录>/logs）、API 地址（环境变量 CHATLY_API_BASE，没有时 Debug 构建用本机 http://127.0.0.1:8010、Release 用
 * 生产环境2；CHATLY_WS_URL 不给时由 API 地址推出 ws(s)://…/ws）。令牌只在内存（FR-011），启动总是先到登录页：
 * 预填最近登录的账号，保存了密码时带出密码（记住密码文件由核心按 0600 / 仅当前用户 ACL 落盘，不用钥匙串）。
 * 演示模式（--demo 或 CHATLY_DEMO=1）：假核心 + 演示夹具（fixtures/demo.json，可用 CHATLY_FIXTURE 指定）离线演示，不连网络。
 *
 * 平台层（src/platform/platform.h，022 T093）：窗口首次尺寸 / 最小尺寸 / 位置记忆（应用数据目录 window.txt）、深浅色跟随系统、
 * 跨线程唤醒。无干扰模式（T009）：CHATLY_NO_DISTURB=1，或设置了 CUI_SCREENSHOT（自动截图）且未显式 CHATLY_NO_DISTURB=0。 */
#include <cui/cui.h>
#include <cui/cui_app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "backend.h"
#include "desktop_shell.h"
#include "edition.h"
#include "fake/fake_core.h"
#include "i18n/i18n.h"
#include "pages/pages.h"
#include "paths.h"
#include "perf.h"
#include "router.h"
#include "platform/image.h"
#include "platform/media.h"
#include "platform/platform.h"
#include "platform/platform_shell.h"
#ifdef _WIN32
#include "platform/platform_shell_internal.h"   /* --version 打印运行时 AUMID（安装包快捷方式对照，T062） */
#include "platform/platform_win_dll.h"
#endif
#include "syslocale.h"
#include "ui/imgcache.h"

#ifndef CHATLY_APP_VERSION
#define CHATLY_APP_VERSION "4.0.0"
#endif
#ifndef CHATLY_BUILD_NUMBER
#define CHATLY_BUILD_NUMBER 403
#endif
#ifdef NDEBUG
#define DEFAULT_API "https://redcode-im-api.imchatly.com"
#else
#define DEFAULT_API "http://127.0.0.1:8010"
#endif

static void on_theme(bool dark, void *user) {
    cui_app *app = user;
    app_set_system_dark(cui_app_ui(app), dark);
    plat_window_set_dark(app, app_effective_dark());
}

static bool env_on(const char *name) {
    const char *v = getenv(name);
    return v && *v && strcmp(v, "0") != 0;
}

/* http(s)://host → ws(s)://host/ws */
static void derive_ws(const char *api, char *out, size_t cap) {
    if (strncmp(api, "https://", 8) == 0) snprintf(out, cap, "wss://%s/ws", api + 8);
    else if (strncmp(api, "http://", 7) == 0) snprintf(out, cap, "ws://%s/ws", api + 7);
    else snprintf(out, cap, "%s/ws", api);
}

/* 启动失败：写 stderr，并（非自动截图时）弹一个错误框。Windows 是 GUI 子系统，stderr 没人看，不弹框用户只会看到
 * “双击后什么都没发生”。语言：中文特供版中文，其余西语（此时核心与界面语言都还没建成，按编译版本定）。 */
static void startup_failed(const char *es, const char *zh, const char *detail) {
    bool zh_edition = strcmp(cc_build_edition(), "zh") == 0;
    char msg[640];
    snprintf(msg, sizeof msg, zh_edition ? "Chatly 无法启动：%s%s%s" : "Chatly no pudo iniciarse: %s%s%s",
             zh_edition ? zh : es, detail && *detail ? "\n\n" : "", detail ? detail : "");
    fprintf(stderr, "%s\n", msg);
    if (!getenv("CUI_SCREENSHOT")) plat_fatal_notice("Chatly", msg);
}

/* --version：不建窗口、不建核心、不读写数据目录，打印版本、编译版本与随包素材目录后退出（打包自检用，022 T061）。
 * 素材目录可读时 assets_ok=1（以 photo_parcel.png 为探测文件）。 */
static int print_version(void) {
    cc_edition_policy pol;
    cc_edition_policy_for(cc_edition_from_name(cc_build_edition()), &pol);
    char assets[2048], probe[2100];
    chatly_assets_dir(assets, sizeof assets);
    snprintf(probe, sizeof probe, "%s/photo_parcel.png", assets);
    FILE *f = fopen(probe, "rb");
    int ok = f != NULL;
    if (f) fclose(f);
    app_edition_identity id;
    app_edition_identity_build(&id);
    printf("Chatly %s (%d)\nedition=%s\nsuffix=%s\ndisplay_name=%s\nassets=%s\nassets_ok=%d\n", CHATLY_APP_VERSION,
           CHATLY_BUILD_NUMBER, pol.name, pol.package_suffix, id.display_name, assets, ok);
#ifdef _WIN32
    /* 运行时实际使用的 AUMID（与正常启动同一来源）：打包脚本与安装验收核对开始菜单快捷方式与它一致（T062） */
    plat_set_app_identity(id.display_name, id.id_suffix);
    printf("aumid=%s\n", plat__win_toast_aumid());
#endif
    return ok ? 0 : 2;
}

int main(int argc, char **argv) {
#ifdef _WIN32
    plat_win_lock_dll_search();   /* 最早：系统 DLL 只从 System32 加载（不受安装目录、当前目录里同名文件影响） */
#endif
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "--version") == 0) return print_version();
    bool demo = env_on("CHATLY_DEMO");
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "--demo") == 0) demo = true;

    /* 系统首选语言：核心的请求头语言与界面“跟随系统” */
    char langs[8][32];
    int nlang = sys_preferred_languages(langs, 8);
    const char *lang_ptrs[8];
    for (int i = 0; i < nlang; i++) lang_ptrs[i] = langs[i];

    fake_core *fk = NULL;
    cc_core *core = NULL;
    bridge_source src;
    app_backend be;
    char data_dir[2048] = "";
    int hdr_lang = -1; /* 交给核心的请求头语言（ui_lang；演示模式没有核心） */
    if (demo) {
        char path[2048], err[256];
        chatly_fixture_path("demo.json", path, sizeof path);
        fk = fake_core_load(path, err, sizeof err);
        if (!fk) {
            fprintf(stderr, "演示夹具加载失败：%s\n", err);
            return 1;
        }
        fake_core_source(fk, &src);
    } else {
        if (!plat_data_dir(data_dir, sizeof data_dir)) {
            startup_failed("no se pudo abrir la carpeta de datos de la aplicación.", "取不到应用数据目录。", NULL);
            return 1;
        }
        /* 多实例登录（2026-12-23）：默认允许双击图标打开全新登录态（各账号目录有独立 LOCK 防冲突，
         * 记住账号列表使用原子写）；仅显式设 CHATLY_SINGLE_INSTANCE=1 时启用单实例锁。 */
        const char *single = getenv("CHATLY_SINGLE_INSTANCE");
        if (single && strcmp(single, "1") == 0 && !getenv("CUI_SCREENSHOT") &&
            plat_single_instance_begin(NULL) == PLAT_INSTANCE_SECONDARY) {
            fprintf(stderr, "已有实例在运行，已请它显示窗口\n");
            return 0;
        }
        char logs[2100];
        snprintf(logs, sizeof logs, "%s/logs", data_dir);
        cc_log_open(logs);
        const char *api = getenv("CHATLY_API_BASE");
        if (!api || !*api) api = DEFAULT_API;
        char ws[2048];
        const char *ws_env = getenv("CHATLY_WS_URL");
        if (ws_env && *ws_env) snprintf(ws, sizeof ws, "%s", ws_env);
        else derive_ws(api, ws, sizeof ws);
        cc_config cfg;
        memset(&cfg, 0, sizeof cfg);
        plat_core_config(&cfg);
        cfg.api_base_url = api;
        cfg.ws_url = ws;
        cfg.data_dir = data_dir;
        cfg.app_version = CHATLY_APP_VERSION;
        cfg.build_number = CHATLY_BUILD_NUMBER;
        /* 请求头语言（复核 M3）：与界面同一规则（router_resolve_lang）——版本策略（西语固定版恒为西语，回退语言按版本）
         * → 保存的语言偏好 → 系统首选语言。保存的偏好不建核心就能读（cc_prefs_peek，只读），建核心前算好；建好后再用
         * cc_core_set_language 交给核心（之后界面语言变化时在主循环里同步，保存的偏好不再直接改请求头）。 */
        int ed = cc_edition_from_name(cfg.edition ? cfg.edition : cc_build_edition());
        cc_app_prefs saved;
        cc_prefs_peek(data_dir, &saved);
        hdr_lang = (int)router_resolve_lang(ed, saved.language, lang_ptrs, nlang);
        cfg.ui_language = app_lang_tag(1 + hdr_lang);
        core = cc_core_create(&cfg);
        if (core) cc_core_set_language(core, cfg.ui_language);
        if (!core) {
            startup_failed("fallo el arranque del núcleo (revise el espacio en disco y los permisos de la carpeta de datos).",
                           "核心启动失败（请检查磁盘空间与数据目录权限）。", cc_last_error());
            cc_log_close();
            return 1;
        }
        cc_log(CC_LOG_INFO, "app", "start %s build %d api %s", CHATLY_APP_VERSION, CHATLY_BUILD_NUMBER, api);
        cc_image_set_decoder(core, plat_image_core_decoder, NULL);
        cc_media_set_probe(core, plat_media_core_probe, plat_media_core_thumb, NULL); /* T095 语音 / 视频时长与视频缩略图 */
        cc_asr_set_pcm_decoder(core, plat_media_core_decode_pcm16k, NULL);           /* TinyASR 语音转文字解码回调 */
        cc_update_start(core, NULL); /* 启动后与定时检查更新；需要升级时核心自动再查一次 */
        bridge_source_from_core(&src, core);
        backend_from_core(&be, core);
    }
    bridge_set_download_mark(plat_mark_downloaded);
    bridge *b = bridge_create(&src);
    bool sys_dark = plat_system_dark() == 1;
    /* 编译版本的显示名（窗口标题、Windows Toast 发送者名）与通知归属（AUMID 后缀），022 T060；建窗口前设置 */
    app_edition_identity ident;
    app_edition_identity_build(&ident);
    plat_set_app_identity(ident.display_name, ident.id_suffix);
    chatly_perf_apply_env();   /* 仅排查用的实验开关（CHATLY_RENDERER / CHATLY_SW_THREADS），不设置时无任何作用 */
    /* 设计稿窗口 1280×800（含 30px 标题栏）；原生标题栏由系统绘制，内容区取 1280×770。最小 800×600（FR-043）。 */
    cui_app *app = plat_window_create(&(plat_window_desc){
        .title = ident.display_name,
        .width = 1280, .height = 770,
        .min_width = 800, .min_height = 600,
        .dark = sys_dark,
        .state_file = "window.txt",
        .no_disturb_default = getenv("CUI_SCREENSHOT") != NULL,   /* 自动截图默认不打扰 */
    });
    if (!app || !b) {
        startup_failed("no se pudo crear la ventana principal.", "无法创建主窗口。", NULL);
        return 1;
    }
    cui_ctx *ui = cui_app_ui(app);
    char assets[2048];
    chatly_assets_dir(assets, sizeof assets);
    chatly_perf_start(app, demo);   /* CHATLY_MOTION=0 与 CHATLY_PERF=1 遥测，默认都关闭 */
    app_set_version(CHATLY_APP_VERSION);
    app_set_system_languages(lang_ptrs, nlang);
    app_set_system_dark(NULL, sys_dark);
    app_init(ui, assets, b, demo ? NULL : &be);
    if (demo) {
        if (sys_dark) app_set_dark(ui, true);
        app_open_chat(fake_core_initial_room(fk));
    } else {
        imgcache_source isrc;
        imgcache_source_from_core(&isrc, core);
        imgcache_init(ui, &isrc, 0);
    }
    bool dark = app_effective_dark();
    plat_window_set_dark(app, dark);
    plat_on_theme_changed(on_theme, app);
    /* 系统集成（022 T051b）：睡眠唤醒 / 网络变化重连、托盘、关窗驻留、角标、新消息通知与点击跳转 */
    dsh_init(core);
    app_set_event_hook(dsh_on_event);
    app_set_diag_log_responder(dsh_diag_log_respond);
    while (cui_app_frame(app)) {
        chatly_perf_frame_begin(app);
        plat_poll();
        app_frame(ui);
        dsh_frame();
        chatly_perf_frame_built(ui);
        if (core && (int)ui_i18n_lang() != hdr_lang) { /* 运行中切换语言：请求头跟着界面语言走 */
            hdr_lang = (int)ui_i18n_lang();
            cc_core_set_language(core, app_lang_tag(1 + hdr_lang));
        }
        if (app_effective_dark() != dark) {
            dark = app_effective_dark();
            plat_window_set_dark(app, dark);
        }
        if (app_quit_requested()) cui_app_quit(app);
    }
    chatly_perf_stop();
    app_set_event_hook(NULL);
    dsh_shutdown();
    imgcache_shutdown();
    plat_window_destroy(app);
    plat_single_instance_end();
    bridge_destroy(b);
    if (core) cc_core_destroy(core);
    fake_core_destroy(fk);
    cc_log_close();
    return 0;
}
