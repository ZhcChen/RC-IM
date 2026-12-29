/* 022 T033 / T034 单测：查看器纯逻辑（适应、锚点缩放、钳制、步进、滚轮、双击、切换）；最近使用的存储格式（解析 / 写出、
 * 校验与去重、上限）；贴纸附件 JSON；bridge 转换（视频、贴纸）、贴纸发送（JSON、引用、请求结果与提示）、最近使用（按账号读写、
 * 核心存不了时只在内存、换账号重读）。 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge.h"
#include "bridge_asr.h"
#include "fake/fake_core.h"
#include "i18n/i18n.h"
#include "paths.h"
#include "platform/media.h"
#include "ui/lthumb.h"
#include "ui/near_view.h"
#include "ui/open_policy.h"
#include "ui/viewer_logic.h"
#include "ui_check.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef near   /* windows.h 把 near 定义成空宏，和下面的辅助函数重名 */
#undef far
#define NAP() Sleep(5)
#else
#include <unistd.h>
#define NAP() usleep(5000)
#endif

static bool near(float a, float b) { return fabsf(a - b) < 0.01f; }

/* 共享媒体缩略图只请求可见区域附近：可见区 [0, 600)，margin 50 */
void test_near_view(void) {
    CHECK(near_view_y(100, 100, 0, 600, 50));            /* 完全可见 */
    CHECK(!near_view_y(-170, 100, 0, 600, 50));            /* 上方整格在 margin 之外 */
    CHECK(near_view_y(-120, 100, 0, 600, 30));            /* 下沿 -20 在 margin 30 之内 */
    CHECK(near_view_y(-120, 100, 0, 600, 50));
    CHECK(near_view_y(-30, 100, 0, 600, 0));              /* 部分可见 */
    CHECK(near_view_y(620, 100, 0, 600, 50));             /* 下方在 margin 之内 */
    CHECK(!near_view_y(650, 100, 0, 600, 50));            /* 下方恰在 margin 边界：不算 */
    CHECK(!near_view_y(100, 0, 0, 600, 50) && !near_view_y(100, 50, 300, 300, 50));   /* 零高 / 空可见区 */
}

/* 文件气泡直接打开的安全规则：可执行与脚本类扩展名、没有扩展名的一律拦截（不区分大小写、末尾点与空格、双扩展名、带路径），普通文档放行 */
void test_open_policy(void) {
    static const char *const bad[] = { "a.exe", "a.bat", "a.cmd", "a.com", "a.scr", "a.msi", "a.ps1", "a.vbs", "a.js", "a.jar", "a.app",
                                       "a.command", "a.sh", "a.pkg", "a.dmg", "a.lnk", "SETUP.EXE", "Run.Bat", "a.PS1", "a.exe.", "a.exe ",
                                       "a.exe. .", "recibo.pdf.exe", "/tmp/dir.v1/x.sh", "C:\\Users\\x\\y.cmd", ".sh", "x.tar.sh", "a.hta", "a.reg", "a.py", "a.pl", "a.rb", "a.php", "a.tool", "a.mobileconfig", "a.prefpane", "a.kext", "a.xpi", "a.desktop", "a.AppImage",
                                       "a.terminal", "a.csh", "a.ksh", "a.bash", "a.zsh",
                                       "a.chm", "a.settingcontent-ms", "a.SettingContent-MS", "a.scf", "a.library-ms", "a.search-ms", "a.appref-ms", "a.application", "a.jnlp", "a.vhdx", "a.img", "a.xll", "a.pyw", "a.ws", "a.wsh", "a.vb", "a.gadget", "a.msc",
                                       "a.rdp", "a.wsc", "a.msh", "a.ps2", "a.psc1", "a.diagcab", "a.theme", "a.themepack", "a.iqy", "a.slk", "a.docm", "a.xlsm", "a.pptm", "a.DOCM",
                                       "a.msu", "a.appinstaller", "a.wsb", "a.shs", "a.sct", "a.XLAM", "a.dotm", "a.ppsm", "a.xlsb", "a.osax", "a.service", "a.qlgenerator", "a.pyz",
                                       /* 末尾的 Unicode 空白、点、空格会被落盘名去掉：NBSP、U+3000、U+200B、U+2000、U+2028、U+202F、U+205F、U+1680、U+0085 */
                                       "invoice.exe\xC2\xA0", "invoice.exe\xE3\x80\x80", "invoice.exe\xE2\x80\x8B", "invoice.exe\xE2\x80\x80", "invoice.exe\xE2\x80\xA8",
                                       "invoice.exe\xE2\x80\xAF", "invoice.exe\xE2\x81\x9F", "invoice.exe\xE1\x9A\x80", "invoice.exe\xC2\x85", "invoice.exe\t\r\n",
                                       "invoice.exe. ", "invoice.exe .\xE3\x80\x80", "invoice.exe\xE3\x80\x80 .", "invoice.exe.\xC2\xA0.", "invoice.ExE\xC2\xA0\xC2\xA0", "invoice.Exe\xE3\x80\x80\xE3\x80\x80",
                                       "C:\\x\\invoice.exe\xE3\x80\x80", "/tmp/a.sh\xC2\xA0", "a.settingcontent-ms\xE3\x80\x80",
                                       "\xE3\x80\x80", "\xC2\xA0\xC2\xA0",                              /* 全是空白：没有扩展名 */
                                       "a.abcdefghijklmnopqrstuvwxyz", "a.123456789012345678901",           /* 超长“扩展名”：看不出是什么，拦截 */
                                       "a.fileloc", "a.inetloc", "a.applescript", "a.scpt", "a.saver", "a.plugin", "a.bundle", "a.dylib", "a.webloc", "readme", "a", "exe", "sh", "a.", "a. .", "a.exe/readme", "dir.exe/file", "/tmp/x.pdf/run" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) CHECK(open_policy_blocked(bad[i]));
    static const char *const ok[] = { "Recibo_Noviembre.pdf", "a.docx", "a.PNG", "a.jpg", "a.mp4", "a.txt", "a.exe\\b.pdf", "a.executable", "a.jsx", "archive.zip", "a.shx", "x.pdf ", "a.pdf\xC2\xA0", "a.pdf\xE3\x80\x80", "a.pdf\xE2\x80\x8B .", "a.img1", "a.settingcontent", "a.wsx" };
    for (size_t i = 0; i < sizeof ok / sizeof *ok; i++) CHECK(!open_policy_blocked(ok[i]));
    CHECK(open_policy_blocked(NULL) && open_policy_blocked(""));   /* 无法确认类型：拦截 */
    /* 显示名与实际打开的本地路径都要通过：显示名无害而路径是可执行 / 脚本 / 无扩展名文件时拦截（以前只查显示名） */
    CHECK(!open_policy_blocked_open("recibo.pdf", "/cache/files/recibo.pdf"));
    CHECK(!open_policy_blocked_open(NULL, "/cache/files/recibo.pdf") && !open_policy_blocked_open("", "C:\\cache\\recibo.docx"));
    CHECK(open_policy_blocked_open("recibo.pdf", "/cache/files/recibo.pdf.exe"));
    CHECK(open_policy_blocked_open("recibo.pdf", "/cache/files/run.command"));
    CHECK(open_policy_blocked_open("recibo.pdf", "/cache/files/recibo"));            /* 路径没有扩展名 */
    CHECK(open_policy_blocked_open("setup.exe", "/cache/files/setup.txt"));           /* 显示名命中 */
    CHECK(open_policy_blocked_open("a.settingcontent-ms", "/cache/a.pdf"));
    CHECK(open_policy_blocked_open("recibo.pdf", NULL) && open_policy_blocked_open("recibo.pdf", ""));   /* 路径为空：拦截 */
}

/* 自己发送的图片按舞台显示尺寸解码：长边 × 缩放倍数，向上取 512 的倍数，夹在 [1024, 2560] */
void test_viewer_local_px(void) {
    CHECK(vw_local_px(1232, 632, 1.0f) == 1536);   /* 1232 → 向上取到 1536 */
    CHECK(vw_local_px(1232, 632, 2.0f) == 2560);   /* 2464 → 2560 */
    CHECK(vw_local_px(900, 500, 1.0f) == 1024);    /* 900 → 512 的倍数是 1024 */
    CHECK(vw_local_px(300, 200, 1.0f) == 1024);    /* 不低于 1024 */
    CHECK(vw_local_px(3000, 2000, 2.0f) == 2560);  /* 不超过 2560 */
    CHECK(vw_local_px(632, 1232, 2.0f) == 2560);   /* 竖版舞台取长边 */
    CHECK(vw_local_px(0, 0, 2.0f) == 1024);        /* 无舞台尺寸 */
    CHECK(vw_local_px(1000, 600, 0.0f) == 1024);   /* 倍数无效按 1 */
}

static bool lthumb_wait(lthumb_job *j, bool *ok, plat_image *img) {
    for (int i = 0; i < 1000; i++) {   /* 最多约 5 秒 */
        if (lthumb_poll(j, ok, img)) return true;
        NAP();
    }
    return false;
}

/* 本机缩略图后台解码：异步出结果、尺寸受 max_px 限制；坏文件 / 不存在的文件失败且不崩；取消（排队中与在途）不泄漏、
 * 不影响后面的任务；同步模式返回时已解完 */
void test_lthumb(void) {
    char dir[1024] = ".", good[1100], bad[1100], gone[1100];
    chatly_exe_dir(dir, sizeof dir);
    snprintf(good, sizeof good, "%s/fixtures/images/viewer-parcel.png", dir);
    snprintf(bad, sizeof bad, "%s/fixtures/images/garbage.bin", dir);
    snprintf(gone, sizeof gone, "%s/fixtures/images/no-such-file.png", dir);
    lthumb_set_sync(false);
    bool ok = false;
    plat_image img;
    memset(&img, 0, sizeof img);
    lthumb_job *j = lthumb_submit(good, 300);
    CHECK(j != NULL);
    CHECK(lthumb_wait(j, &ok, &img) && ok && img.rgba && img.w > 0 && img.w <= 300 && img.h <= 300);
    plat_image_free(&img);
    j = lthumb_submit(bad, 300);
    CHECK(j && lthumb_wait(j, &ok, &img) && !ok && !img.rgba);
    j = lthumb_submit(gone, 300);
    CHECK(j && lthumb_wait(j, &ok, &img) && !ok && !img.rgba);
    CHECK(lthumb_submit(NULL, 300) == NULL && lthumb_submit("", 300) == NULL);
    /* 一批任务：前面的取消（有的还在排队、有的已在解），最后一个仍要正常出结果 */
    lthumb_job *js[20];
    for (int i = 0; i < 20; i++) js[i] = lthumb_submit(good, 600 + i);
    for (int i = 0; i < 19; i++) lthumb_cancel(js[i]);
    CHECK(js[19] && lthumb_wait(js[19], &ok, &img) && ok && img.rgba);
    plat_image_free(&img);
    /* 取消后同一路径再提交：不受上一个影响 */
    j = lthumb_submit(good, 128);
    lthumb_cancel(j);
    j = lthumb_submit(good, 128);
    CHECK(j && lthumb_wait(j, &ok, &img) && ok && img.w <= 128);
    plat_image_free(&img);
    /* 同步模式：提交返回时已解完，第一次轮询就拿到 */
    lthumb_set_sync(true);
    j = lthumb_submit(good, 200);
    CHECK(j && lthumb_poll(j, &ok, &img) && ok && img.rgba && img.w <= 200);
    plat_image_free(&img);
    j = lthumb_submit(bad, 200);
    CHECK(j && lthumb_poll(j, &ok, &img) && !ok);
    lthumb_set_sync(false);
}

void test_viewer_logic(void) {
    /* 适应：小图不放大；大图按较紧的一边 */
    CHECK(near(vw_fit_scale(64, 64, 1000, 600), 1));
    CHECK(near(vw_fit_scale(2000, 1000, 1000, 600), 0.5f));
    CHECK(near(vw_fit_scale(1000, 2000, 1000, 600), 0.3f));
    CHECK(near(vw_fit_scale(0, 10, 100, 100), 1) && near(vw_fit_scale(10, 10, 0, 100), 1));
    vw_view v = { 0, 0, 0 };
    vw_rect r = vw_image_rect(&v, 2000, 1000, 1000, 600);   /* zoom 0 视为 1 */
    CHECK(near(r.w, 1000) && near(r.h, 500) && near(r.x, 0) && near(r.y, 50));
    CHECK(vw_percent(&v) == 100);
    /* 外部设的倍数：钳制时夹回 0.5–4 */
    v = (vw_view){ 10, 0, 0 };
    vw_clamp(&v, 2000, 1000, 1000, 600);
    CHECK(near(v.zoom, VW_ZOOM_MAX));
    v = (vw_view){ 0.1f, 0, 0 };
    vw_clamp(&v, 2000, 1000, 1000, 600);
    CHECK(near(v.zoom, VW_ZOOM_MIN));
    /* 步进：0.25，上下限 0.5 / 4 */
    v = (vw_view){ 1, 0, 0 };
    CHECK(vw_step(&v, 1, 2000, 1000, 1000, 600) && vw_percent(&v) == 125);
    for (int i = 0; i < 40; i++) vw_step(&v, 1, 2000, 1000, 1000, 600);
    CHECK(vw_percent(&v) == 400 && !vw_step(&v, 1, 2000, 1000, 1000, 600));
    for (int i = 0; i < 40; i++) vw_step(&v, -1, 2000, 1000, 1000, 600);
    CHECK(vw_percent(&v) == 50 && !vw_step(&v, -1, 2000, 1000, 1000, 600));
    /* 不在网格上的倍数先对齐到网格 */
    v = (vw_view){ 1.15f, 0, 0 };
    CHECK(vw_step(&v, 1, 2000, 1000, 1000, 600) && vw_percent(&v) == 125);
    v = (vw_view){ 1.15f, 0, 0 };
    CHECK(vw_step(&v, -1, 2000, 1000, 1000, 600) && vw_percent(&v) == 100);
    /* 以锚点缩放：锚点下的内容不动 */
    v = (vw_view){ 1, 0, 0 };
    float ax = 900, ay = 300;   /* 舞台右侧 */
    r = vw_image_rect(&v, 2000, 1000, 1000, 600);
    float u = (ax - r.x) / r.w, w = (ay - r.y) / r.h;
    vw_zoom_at(&v, 2, ax, ay, 2000, 1000, 1000, 600);
    r = vw_image_rect(&v, 2000, 1000, 1000, 600);
    CHECK(near(r.w, 2000) && near((ax - r.x) / r.w, u) && near((ay - r.y) / r.h, w));
    /* 钳制：不超出舞台的方向居中；超出的方向边缘不离开舞台 */
    v = (vw_view){ 2, 0, 0 };
    vw_pan(&v, -5000, 5000, 2000, 1000, 1000, 600);
    r = vw_image_rect(&v, 2000, 1000, 1000, 600);
    CHECK(near(r.x + r.w, 1000) && near(r.y, 0));
    v = (vw_view){ 1, 0, 0 };
    vw_pan(&v, 300, 300, 2000, 1000, 1000, 600);   /* 适应窗口时不能动 */
    CHECK(near(v.px, 0) && near(v.py, 0));
    /* 滚轮：向上放大、向下缩小，以指针为锚点；到上限不再变 */
    v = (vw_view){ 1, 0, 0 };
    vw_wheel(&v, 1, 500, 300, 2000, 1000, 1000, 600);
    CHECK(vw_percent(&v) == 115);
    vw_wheel(&v, -2, 500, 300, 2000, 1000, 1000, 600);
    CHECK(vw_percent(&v) < 100);
    vw_wheel(&v, 100, 500, 300, 2000, 1000, 1000, 600);
    CHECK(vw_percent(&v) == 400);
    /* 双击：适应 → 2 倍（以指针为锚点）→ 回到适应且居中 */
    v = (vw_view){ 1, 0, 0 };
    vw_double(&v, 900, 300, 2000, 1000, 1000, 600);
    CHECK(vw_percent(&v) == 200 && v.px < 0);
    vw_double(&v, 900, 300, 2000, 1000, 1000, 600);
    CHECK(vw_percent(&v) == 100 && near(v.px, 0) && near(v.py, 0));
    vw_reset(&v);
    CHECK(vw_percent(&v) == 100);
    /* 相册切换：不循环 */
    CHECK(vw_nav(0, 4, -1) == 0 && vw_nav(0, 4, 1) == 1 && vw_nav(3, 4, 1) == 3 && vw_nav(2, 4, -1) == 1 && vw_nav(0, 0, 1) == 0);
    {   /* EXIF：附件宽高与缩略图方向相反时对调；方向一致、正方形、缩略图未知时照原样（复核 4） */
        int w = 0, h = 0;
        vw_meta_size(4032, 3024, 450, 600, &w, &h);
        CHECK(w == 3024 && h == 4032);
        vw_meta_size(4032, 3024, 600, 450, &w, &h);
        CHECK(w == 4032 && h == 3024);
        vw_meta_size(4032, 3024, 0, 0, &w, &h);
        CHECK(w == 4032 && h == 3024);
        vw_meta_size(600, 600, 450, 600, &w, &h);
        CHECK(w == 600 && h == 600);
        vw_meta_size(4032, 3024, 600, 600, &w, &h);
        CHECK(w == 4032 && h == 3024);
    }
}

void test_recent_format(void) {
    char em[BRIDGE_RECENT_EMOJI_MAX][32];
    bridge_sticker st[BRIDGE_RECENT_STICKER_MAX];
    int ne = -1, ns = -1;
    /* 不是对象、版本不对、坏 JSON */
    CHECK(!bridge_recent_parse(NULL, em, &ne, st, &ns) && ne == 0 && ns == 0);
    CHECK(!bridge_recent_parse("[]", em, &ne, st, &ns));
    CHECK(!bridge_recent_parse("{\"v\":2,\"emoji\":[\"😀\"]}", em, &ne, st, &ns) && ne == 0);
    /* FE0F：带不带的同一个表情只留一条，按清单写法（带 FE0F）存（T033/T034 复核 4） */
    CHECK(bridge_recent_parse("{\"v\":1,\"emoji\":[\"\xe2\x9d\xa4\",\"\xe2\x9d\xa4\xef\xb8\x8f\"]}", em, &ne, st, &ns) && ne == 1);
    CHECK(strcmp(em[0], "\xe2\x9d\xa4\xef\xb8\x8f") == 0);
    CHECK(!bridge_recent_parse("{\"v\":1,", em, &ne, st, &ns));
    /* 不在面板里的、重复的、非字符串的丢掉；贴纸缺字段的丢掉，按 item 去重 */
    CHECK(bridge_recent_parse("{\"v\":1,\"emoji\":[\"😀\",\"x\",\"😮\",\"😀\",3,\"👍\"],\"stickers\":["
                              "{\"room\":\"r1\",\"key\":\"k1\",\"pack\":\"p\",\"item\":\"i1\",\"w\":240,\"h\":240,\"size\":99},"
                              "{\"room\":\"r1\",\"key\":\"k2\",\"pack\":\"p\"},"
                              "{\"room\":\"r2\",\"key\":\"k3\",\"pack\":\"p\",\"item\":\"i1\"}]}",
                              em, &ne, st, &ns));
    CHECK(ne == 2 && strcmp(em[0], "😀") == 0 && strcmp(em[1], "👍") == 0);
    CHECK(ns == 1 && strcmp(st[0].key, "k1") == 0 && st[0].w == 240 && st[0].size == 99);
    /* 超长字段整条丢掉（不截断：截断的 key 发出去必然被拒） */
    char big[700];
    memset(big, 'a', 400);
    big[400] = 0;
    char js[1200];
    snprintf(js, sizeof js, "{\"v\":1,\"stickers\":[{\"room\":\"r\",\"key\":\"%s\",\"pack\":\"p\",\"item\":\"i\"}]}", big);
    CHECK(bridge_recent_parse(js, em, &ne, st, &ns) && ns == 0);
    snprintf(js, sizeof js, "{\"v\":1,\"stickers\":[{\"room\":\"r\",\"key\":\"k\",\"name\":\"%s\",\"pack\":\"p\",\"item\":\"i\"}]}", big);
    CHECK(bridge_recent_parse(js, em, &ne, st, &ns) && ns == 0);   /* 名字超长也一样 */
    /* 写出 → 读回一致；引号、反斜杠、控制字符转义 */
    bridge_sticker s2[2];
    memset(s2, 0, sizeof s2);
    snprintf(s2[0].room, sizeof s2[0].room, "r\"1");
    snprintf(s2[0].key, sizeof s2[0].key, "k\\1");
    snprintf(s2[0].name, sizeof s2[0].name, "a\nb");
    snprintf(s2[0].pack, sizeof s2[0].pack, "p");
    snprintf(s2[0].item, sizeof s2[0].item, "i");
    s2[0].w = 10;
    char e2[1][32] = { "😂" };
    char out[4096];
    CHECK(bridge_recent_write(e2, 1, s2, 1, out, sizeof out));
    CHECK(strstr(out, "\"room\":\"r\\\"1\"") && strstr(out, "\"key\":\"k\\\\1\"") && strstr(out, "\"name\":\"a\\u000ab\""));
    CHECK(bridge_recent_parse(out, em, &ne, st, &ns) && ne == 1 && ns == 1 && strcmp(st[0].room, "r\"1") == 0 &&
          strcmp(st[0].key, "k\\1") == 0 && strcmp(st[0].name, "a\nb") == 0 && st[0].w == 10);
    /* 放不下：失败且输出空串，不写半截 */
    char tiny[16];
    CHECK(!bridge_recent_write(e2, 1, s2, 1, tiny, sizeof tiny) && tiny[0] == 0);
}

void test_sticker_json(void) {
    bridge_sticker s;
    memset(&s, 0, sizeof s);
    char out[1024];
    CHECK(!bridge_sticker_json(&s, out, sizeof out) && out[0] == 0);   /* 缺 key / 包 / 贴纸 id */
    snprintf(s.key, sizeof s.key, "stk/1.png");
    snprintf(s.pack, sizeof s.pack, "pk");
    snprintf(s.item, sizeof s.item, "it");
    CHECK(bridge_sticker_json(&s, out, sizeof out));
    CHECK_STR(out, "[{\"type\":\"image\",\"key\":\"stk/1.png\",\"extra\":{\"sticker\":{\"pack_id\":\"pk\",\"item_id\":\"it\"}}}]");
    snprintf(s.name, sizeof s.name, "x.png");
    snprintf(s.mime, sizeof s.mime, "image/png");
    snprintf(s.thumb, sizeof s.thumb, "th");
    s.size = 5;
    s.w = 240;
    s.h = 200;
    CHECK(bridge_sticker_json(&s, out, sizeof out));
    CHECK_STR(out, "[{\"type\":\"image\",\"key\":\"stk/1.png\",\"name\":\"x.png\",\"mime\":\"image/png\",\"size\":5,\"width\":240,"
                   "\"height\":200,\"thumbnail_key\":\"th\",\"extra\":{\"sticker\":{\"pack_id\":\"pk\",\"item_id\":\"it\"}}}]");
    CHECK(!bridge_sticker_json(&s, out, 40) && out[0] == 0);
}

static fake_core *load_t033(void) {
    char path[2048], err[256];
    chatly_fixture_path("t033.json", path, sizeof path);
    fake_core *fk = fake_core_load(path, err, sizeof err);
    if (!fk) fprintf(stderr, "  夹具加载失败：%s\n", err);
    return fk;
}
static const vm_msg *find(const bridge *b, const char *id) {
    const vm_timeline *tl = bridge_timeline(b);
    for (int i = 0; tl && i < tl->count; i++)
        if (tl->msgs[i].id && strcmp(tl->msgs[i].id, id) == 0) return &tl->msgs[i];
    return NULL;
}

void test_bridge_media(void) {
    fake_core *fk = load_t033();
    if (!fk) { CHECK(fk); return; }
    bridge_source src;
    fake_core_source(fk, &src);
    bridge *b = bridge_create(&src);
    bridge_sync(b, 0);
    CHECK(bridge_open_room(b, "u-fotos"));
    bridge_sync(b, 0.01);
    /* 转换：视频按文件显示并标 att_video；贴纸两个 id 都有才算 */
    const vm_msg *m = find(b, "v1");
    CHECK(m && m->kind == VM_K_FILE && m->att_video && !m->sticker);
    m = find(b, "p1");
    CHECK(m && m->kind == VM_K_IMAGE && !m->att_video && !m->sticker && m->att_w == 600);
    m = find(b, "s1");
    CHECK(m && m->kind == VM_K_IMAGE && m->sticker && m->stk_pack && strcmp(m->stk_pack, "pk-fiesta") == 0 && strcmp(m->stk_item, "st-party") == 0);
    bridge_sticker st;
    CHECK(m && bridge_sticker_from_msg(b, m, &st) && strcmp(st.room, "u-fotos") == 0 && strcmp(st.key, "sticker-party.png") == 0 && st.w == 240);
    CHECK(!bridge_sticker_from_msg(b, find(b, "p1"), &st));
    {   /* 加密的贴纸消息不算（复核 4） */
        vm_msg enc = *find(b, "s1");
        enc.encrypted = true;
        bridge_sticker tmp;
        CHECK(!bridge_sticker_from_msg(b, &enc, &tmp));
    }
    /* 面板里的贴纸：当前会话里本人发过的（对方发的 s2 来自没添加的包，不列；复核 2） */
    bridge_sticker list[BRIDGE_STICKERS_MAX];
    int n = bridge_stickers(b, list, BRIDGE_STICKERS_MAX);
    CHECK(n == 1 && strcmp(list[0].item, "st-party") == 0);
    CHECK(bridge_stickers(b, list, 1) == 1 && bridge_stickers(b, list, 0) == 0);
    /* 最近使用的表情：不在面板里的拒绝；新的在前、去重、上限 16 */
    const char *rec[BRIDGE_RECENT_EMOJI_MAX];
    CHECK(bridge_recent_emoji(b, rec, BRIDGE_RECENT_EMOJI_MAX) == 0);
    CHECK(!bridge_recent_emoji_push(b, "x") && !bridge_recent_emoji_push(b, NULL) && !bridge_recent_emoji_push(b, "😮"));   /* 😮 只用于快捷回应 */
    CHECK(bridge_recent_emoji_push(b, "😀") && bridge_recent_emoji_push(b, "😂") && bridge_recent_emoji_push(b, "😀"));
    CHECK(bridge_recent_emoji(b, rec, BRIDGE_RECENT_EMOJI_MAX) == 2 && strcmp(rec[0], "😀") == 0 && strcmp(rec[1], "😂") == 0);
    CHECK(bridge_recent_emoji_push(b, "😀") && bridge_recent_emoji(b, rec, BRIDGE_RECENT_EMOJI_MAX) == 2);   /* 已在最前：照常成功 */
    static const char *many[] = { "😃", "😄", "😁", "😆", "😅", "🤣", "😊", "🙂", "😉", "😍", "🥰", "😘", "😋", "😎", "🤩", "🥳" };
    for (int i = 0; i < 16; i++) CHECK(bridge_recent_emoji_push(b, many[i]));
    CHECK(bridge_recent_emoji(b, rec, BRIDGE_RECENT_EMOJI_MAX) == 16 && strcmp(rec[0], "🥳") == 0 && strcmp(rec[15], "😃") == 0);
    const char *saved = fake_core_chat_state(fk, BRIDGE_RECENT_KEY);
    CHECK(saved && strstr(saved, "\"v\":1") && !strstr(saved, "😀"));   /* 挤出去的不再保存 */
    /* 发送贴纸：附件 JSON、引用；成功不提示，最近发过的排在前面 */
    CHECK(bridge_can_send_sticker(b));
    m = find(b, "s1");
    CHECK(m && bridge_sticker_from_msg(b, m, &st));
    CHECK(bridge_send_sticker(b, &st, "p1"));
    CHECK(fake_core_sticker_calls(fk) == 1 && strstr(fake_core_last_sticker(fk), "\"item_id\":\"st-party\""));
    const char *lid = fake_core_last_msg_id(fk, "u-fotos"), *fwd = NULL, *q = NULL;
    CHECK(lid && fake_core_msg_forward(fk, "u-fotos", lid, &fwd, &q) && q && strcmp(q, "p1") == 0);
    saved = fake_core_chat_state(fk, BRIDGE_RECENT_KEY);
    CHECK(saved && !strstr(saved, "st-party"));   /* 服务端收下之前不记入最近使用 */
    for (double t = 0.1; t < 2; t += 0.1) bridge_sync(b, t);
    bridge_op_result r;
    CHECK(!bridge_take_op_result(b, &r));   /* 成功：没有提示 */
    m = lid ? find(b, lid) : NULL;
    CHECK(m && m->sticker && m->status != VM_ST_FAILED);
    n = bridge_stickers(b, list, BRIDGE_STICKERS_MAX);   /* 收下之后：排在最前（与窗口里的去重） */
    CHECK(n == 1 && strcmp(list[0].item, "st-party") == 0);
    saved = fake_core_chat_state(fk, BRIDGE_RECENT_KEY);
    CHECK(saved && strstr(saved, "\"item\":\"st-party\""));
    /* 服务端拒绝（对方发的、没添加的包：假核心按 403 拒绝，同服务端）：一次失败结果，提示带服务端说明；不记入最近使用 */
    bridge_sticker st2;
    m = find(b, "s2");
    CHECK(m && bridge_sticker_from_msg(b, m, &st2));
    CHECK(bridge_send_sticker(b, &st2, NULL));
    for (double t = 2; t < 4; t += 0.1) bridge_sync(b, t);
    CHECK(fake_core_sticker_refused(fk) == 1);
    CHECK(bridge_take_op_result(b, &r) && r.op == BRIDGE_OP_STICKER && r.status == BRIDGE_RES_FAILED && strcmp(r.room, "u-fotos") == 0);
    char text[600], want[600];
    snprintf(want, sizeof want, "%s (sticker not available)", TR(v4StickerSendFailed));
    CHECK(bridge_op_notice(&r, text, sizeof text) && strcmp(text, want) == 0);
    CHECK(!bridge_take_op_result(b, &r));   /* 只有一个终态 */
    saved = fake_core_chat_state(fk, BRIDGE_RECENT_KEY);
    CHECK(saved && !strstr(saved, "st-dance"));
    /* 服务端说明由注入给出 */
    fake_core_fail_sticker(fk, 1, 403, 40301, "pack not added");
    CHECK(bridge_send_sticker(b, &st, NULL));
    for (double t = 4; t < 5; t += 0.1) bridge_sync(b, t);
    snprintf(want, sizeof want, "%s (pack not added)", TR(v4StickerSendFailed));
    CHECK(bridge_take_op_result(b, &r) && bridge_op_notice(&r, text, sizeof text) && strcmp(text, want) == 0);
    /* 被拒的新贴纸：待发行在时间线里标失败，但不进面板 */
    bridge_sticker st3 = st;
    snprintf(st3.item, sizeof st3.item, "st-nuevo");
    fake_core_fail_sticker(fk, 1, 404, 0, NULL);
    CHECK(bridge_send_sticker(b, &st3, NULL));
    for (double t = 5; t < 6; t += 0.1) bridge_sync(b, t);
    CHECK(bridge_take_op_result(b, &r) && r.op == BRIDGE_OP_STICKER && bridge_op_notice(&r, text, sizeof text) && strcmp(text, TR(v4StickerSendFailed)) == 0);
    const char *nuevo_id = fake_core_last_msg_id(fk, "u-fotos");
    m = find(b, nuevo_id);
    CHECK(m && m->sticker && m->status == VM_ST_FAILED && strcmp(m->stk_item, "st-nuevo") == 0);
    n = bridge_stickers(b, list, BRIDGE_STICKERS_MAX);
    CHECK(n == 1 && strcmp(list[0].item, "st-party") == 0);
    /* 重发失败的贴纸：服务端收下后同样记入最近使用（复核 4） */
    CHECK(bridge_retry(b, nuevo_id));
    for (double t = 6; t < 7; t += 0.1) bridge_sync(b, t);
    CHECK(!bridge_take_op_result(b, &r));
    n = bridge_stickers(b, list, BRIDGE_STICKERS_MAX);
    CHECK(n == 2 && strcmp(list[0].item, "st-nuevo") == 0 && strcmp(list[1].item, "st-party") == 0);
    saved = fake_core_chat_state(fk, BRIDGE_RECENT_KEY);
    CHECK(saved && strstr(saved, "\"item\":\"st-nuevo\""));
    /* 结果不确定（5xx，可能已发出）：不提示，待发行上有标记 */
    fake_core_fail_sticker(fk, 1, 503, 0, NULL);
    CHECK(bridge_send_sticker(b, &st3, NULL));
    for (double t = 7; t < 8; t += 0.1) bridge_sync(b, t);
    CHECK(!bridge_take_op_result(b, &r));
    /* 发送中被取消：不提示 */
    fake_core_fail_sticker(fk, 1, 0, 0, NULL);
    CHECK(bridge_send_sticker(b, &st3, NULL));
    for (double t = 8; t < 10; t += 0.1) bridge_sync(b, t);
    CHECK(!bridge_take_op_result(b, &r));
    /* 同一贴纸再发一次：最近使用里仍只有一条 */
    CHECK(bridge_send_sticker(b, &st, NULL));
    for (double t = 10; t < 12; t += 0.1) bridge_sync(b, t);
    CHECK(!bridge_take_op_result(b, &r));
    saved = fake_core_chat_state(fk, BRIDGE_RECENT_KEY);
    const char *first = saved ? strstr(saved, "\"item\":\"st-party\"") : NULL;
    CHECK(first && !strstr(first + 1, "\"item\":\"st-party\""));
    /* 不合法的贴纸不发 */
    bridge_sticker bad = st;
    bad.item[0] = 0;
    int calls = fake_core_sticker_calls(fk);
    CHECK(!bridge_send_sticker(b, &bad, NULL) && fake_core_sticker_calls(fk) == calls);
    /* 附件 JSON 放不下（字段都到上限且全要转义）：不发，不发半截 */
    bridge_sticker big = st;
    memset(big.key, '"', sizeof big.key - 1);
    memset(big.thumb, '"', sizeof big.thumb - 1);
    memset(big.name, 1, sizeof big.name - 1);
    memset(big.mime, '"', sizeof big.mime - 1);
    memset(big.pack, '"', sizeof big.pack - 1);
    memset(big.item, '"', sizeof big.item - 1);
    char bj[2048];
    CHECK(!bridge_sticker_json(&big, bj, sizeof bj) && bj[0] == 0);
    CHECK(!bridge_send_sticker(b, &big, NULL) && fake_core_sticker_calls(fk) == calls);
    /* 转换：只靠 mime 识别的视频；extra.sticker 不完整的图片不算贴纸 */
    CHECK(bridge_open_room(b, "g-otro"));
    bridge_sync(b, 12.1);
    CHECK(!find(b, "o2") && bridge_timeline(b)->has_more_before && bridge_load_older(b));   /* 夹具初始窗口 2 条 */
    for (double t = 12.15; t < 12.6; t += 0.05) bridge_sync(b, t);
    m = find(b, "o2");
    CHECK(m && m->kind == VM_K_FILE && m->att_video);
    m = find(b, "o3");
    CHECK(m && m->kind == VM_K_IMAGE && !m->sticker);
    /* 别的会话的贴纸（最近使用里来自 u-fotos）：列出但不能发（复核 1） */
    n = bridge_stickers(b, list, BRIDGE_STICKERS_MAX);
    CHECK(n == 2 && strcmp(list[0].room, "u-fotos") == 0 && !bridge_sticker_sendable(b, &list[0]) && !bridge_sticker_sendable(b, &list[1]));
    calls = fake_core_sticker_calls(fk);
    CHECK(!bridge_send_sticker(b, &list[0], NULL) && fake_core_sticker_calls(fk) == calls);
    {   /* 假核心同服务端：key 不属于这个会话的贴纸拒绝（绕过 bridge 直接发） */
        char sj[2048];
        CHECK(bridge_sticker_json(&st, sj, sizeof sj));
        int refused = fake_core_sticker_refused(fk);
        CHECK(src.send_sticker(src.core, "g-otro", sj, NULL, NULL, 0) != 0);
        for (double t = 12.6; t < 13; t += 0.1) bridge_sync(b, t);
        CHECK(fake_core_sticker_refused(fk) == refused + 1);
    }
    /* 对方已注销：不能发贴纸 */
    CHECK(bridge_open_room(b, "u-baja"));
    bridge_sync(b, 13.1);
    CHECK(bridge_current_chat(b) && !bridge_can_send_sticker(b));
    /* 换账号：内存清掉，从核心重读 */
    bridge_account_reset(b);
    CHECK(bridge_recent_emoji(b, rec, BRIDGE_RECENT_EMOJI_MAX) == 16);
    /* chat_state 按账号（复核 5）：别的账号看不到；新版本写的只读、不覆盖并记日志（复核 4） */
    fake_core_set_self(fk, "other");
    bridge_account_reset(b);
    CHECK(bridge_recent_emoji(b, rec, BRIDGE_RECENT_EMOJI_MAX) == 0 && !fake_core_chat_state(fk, BRIDGE_RECENT_KEY));
    CHECK(src.chat_state_set(src.core, BRIDGE_RECENT_KEY, "{\"v\":2,\"emoji\":[\"😀\"]}") == 0);
    bridge_account_reset(b);
    CHECK(bridge_recent_emoji_push(b, "😂") && bridge_recent_emoji(b, rec, BRIDGE_RECENT_EMOJI_MAX) == 1);
    saved = fake_core_chat_state(fk, BRIDGE_RECENT_KEY);
    CHECK(saved && strstr(saved, "\"v\":2") && !strstr(saved, "😂"));
    /* FE0F：带不带的同一个表情只留一条，按清单写法存（复核 4） */
    fake_core_set_self(fk, "third");
    bridge_account_reset(b);
    CHECK(bridge_recent_emoji_push(b, "\xe2\x9d\xa4\xef\xb8\x8f") && bridge_recent_emoji_push(b, "\xe2\x9d\xa4"));
    CHECK(bridge_recent_emoji(b, rec, BRIDGE_RECENT_EMOJI_MAX) == 1 && strcmp(rec[0], "\xe2\x9d\xa4\xef\xb8\x8f") == 0);
    fake_core_set_self(fk, "me");
    bridge_account_reset(b);
    CHECK(bridge_recent_emoji(b, rec, BRIDGE_RECENT_EMOJI_MAX) == 16);
    /* 在途的贴纸发送满 8 个：拒绝（调用方提示），不顶掉最旧的（复核 4） */
    CHECK(bridge_open_room(b, "u-fotos"));
    bridge_sync(b, 13.2);
    for (int i = 0; i < 8; i++) CHECK(bridge_send_sticker(b, &st, NULL));
    CHECK(bridge_sticker_busy_full(b));
    calls = fake_core_sticker_calls(fk);
    CHECK(!bridge_send_sticker(b, &st, NULL) && fake_core_sticker_calls(fk) == calls);
    for (double t = 13.3; t < 15; t += 0.1) bridge_sync(b, t);
    CHECK(!bridge_sticker_busy_full(b) && !bridge_take_op_result(b, &r));
    /* 核心存不了：只在内存 */
    fake_core_chat_state_off(fk, true);
    bridge_account_reset(b);
    CHECK(bridge_recent_emoji(b, rec, BRIDGE_RECENT_EMOJI_MAX) == 0);
    CHECK(bridge_recent_emoji_push(b, "😀") && bridge_recent_emoji(b, rec, BRIDGE_RECENT_EMOJI_MAX) == 1);
    fake_core_chat_state_off(fk, false);
    /* 来源不支持贴纸发送：不能发 */
    bridge_destroy(b);
    src.send_sticker = NULL;
    src.send_pack_sticker = NULL;
    src.chat_state_get = NULL;
    src.chat_state_set = NULL;
    b = bridge_create(&src);
    bridge_sync(b, 16);
    CHECK(bridge_open_room(b, "u-fotos"));
    bridge_sync(b, 16.1);
    CHECK(!bridge_can_send_sticker(b) && !bridge_send_sticker(b, &st, NULL));
    CHECK(bridge_recent_emoji_push(b, "😀") && bridge_recent_emoji(b, rec, BRIDGE_RECENT_EMOJI_MAX) == 1);   /* 没有来源：只在内存 */
    bridge_destroy(b);
    fake_core_destroy(fk);
}

static cc_req mock_asr_submit(void *core, const char *key, const char *path, const char *lang) {
    (void)core; (void)key; (void)path; (void)lang;
    static cc_req seq = 9000;
    return ++seq;
}
static int mock_asr_enabled_val = 1;
static int mock_asr_enabled_fn(void *core) { (void)core; return mock_asr_enabled_val; }
static bool mock_asr_cached_fn(void *core, const char *key, char *buf, size_t cap) {
    (void)core;
    if (key && strcmp(key, "voice/cached.m4a") == 0) {
        if (buf && cap) snprintf(buf, cap, "Hola desde cache");
        return true;
    }
    return false;
}

void test_bridge_asr_and_wav(void) {
    /* 1. RIFF/WAV 32kHz 立体声 -> 16kHz 单声道 float32 重采样 */
    char wav_path[512];
#ifdef _WIN32
    snprintf(wav_path, sizeof wav_path, "%s\\chatly-test-pcm16k.wav", getenv("TEMP") ? getenv("TEMP") : ".");
#else
    snprintf(wav_path, sizeof wav_path, "/tmp/chatly-test-pcm16k.wav");
#endif
    FILE *wf = fopen(wav_path, "wb");
    CHECK(wf != NULL);
    if (wf) {
        uint32_t frames = 320, rate = 32000, data_sz = frames * 4;
        uint8_t hdr[44] = { 'R','I','F','F', 0,0,0,0, 'W','A','V','E', 'f','m','t',' ',
                            16,0,0,0, 1,0, 2,0, 0,0,0,0, 0,0,0,0, 4,0, 16,0, 'd','a','t','a', 0,0,0,0 };
        uint32_t riff_sz = 36 + data_sz, byte_rate = rate * 4;
        memcpy(hdr + 4, &riff_sz, 4);
        memcpy(hdr + 24, &rate, 4);
        memcpy(hdr + 28, &byte_rate, 4);
        memcpy(hdr + 40, &data_sz, 4);
        fwrite(hdr, 1, 44, wf);
        for (uint32_t i = 0; i < frames * 2; i++) {
            int16_t s = 16384;
            fwrite(&s, 2, 1, wf);
        }
        fclose(wf);
    }
    float *pcm = NULL;
    size_t pcm_n = 0;
    CHECK(plat_media_wav_pcm16k(wav_path, &pcm, &pcm_n) == PLAT_MEDIA_OK);
    CHECK(pcm != NULL && pcm_n == 160 && fabsf(pcm[0] - 0.5f) < 0.02f);
    free(pcm);
    remove(wav_path);

    /* 2. bridge_asr 状态机：进度 -> 完成 -> 折叠/展开 -> 磁盘缓存秒开 -> 录音转文字 */
    fake_core *fk = load_t033();
    CHECK(fk != NULL);
    if (!fk) return;
    bridge_source src;
    fake_core_source(fk, &src);
    src.asr_transcribe = mock_asr_submit;
    src.asr_cached_get = mock_asr_cached_fn;
    src.asr_enabled = mock_asr_enabled_fn;
    mock_asr_enabled_val = 1;
    bridge *b = bridge_create(&src);
    CHECK(b != NULL);
    CHECK(bridge_asr_enabled(b));
    CHECK(bridge_asr_has_cached(b, "voice/cached.m4a"));
    CHECK(bridge_asr_toggle_or_start(b, "voice/cached.m4a", NULL, "es"));
    const bridge_asr_item *cit = bridge_asr_get(b, "voice/cached.m4a");
    CHECK(cit && cit->state == BRIDGE_ASR_DONE && cit->expanded && strcmp(cit->text, "Hola desde cache") == 0);
    /* 再次点击折叠 */
    CHECK(bridge_asr_toggle_or_start(b, "voice/cached.m4a", NULL, "es"));
    cit = bridge_asr_get(b, "voice/cached.m4a");
    CHECK(cit && !cit->expanded);

    /* 异步转写 */
    CHECK(bridge_asr_toggle_or_start(b, "voice/new.m4a", "/tmp/a.m4a", "zh-Hans"));
    cc_event ev = { 0 };
    ev.kind = CC_EV_ASR_PROGRESS;
    ev.req = 9001;
    ev.payload_json = "{\"key\":\"voice/new.m4a\",\"stage\":\"pack\",\"progress\":0.5,\"pack_label\":\"西班牙语\"}";
    bridge_on_event(b, &ev);
    const bridge_asr_item *nit = bridge_asr_get(b, "voice/new.m4a");
    CHECK(nit && nit->state == BRIDGE_ASR_DOWNLOADING_PACK && strcmp(nit->pack_label, "西班牙语") == 0);
    ev.kind = CC_EV_DONE;
    ev.payload_json = "{\"key\":\"voice/new.m4a\",\"text\":\"Buenos días\",\"lang\":\"es\"}";
    bridge_on_event(b, &ev);
    nit = bridge_asr_get(b, "voice/new.m4a");
    CHECK(nit && nit->state == BRIDGE_ASR_DONE && strcmp(nit->text, "Buenos días") == 0);

    /* 后台关闭开关 */
    mock_asr_enabled_val = 0;
    cc_event sev = { .kind = CC_EV_CHAT_SETTINGS };
    bridge_on_event(b, &sev);
    CHECK(!bridge_asr_enabled(b));

    bridge_destroy(b);
    fake_core_destroy(fk);
}
