/* 平台最小层纯逻辑单测（022 T093 / T009）：链接白名单、窗口位置修正、位置文件格式与读写、环境变量开关、换行转换。
 * 不开窗口、不碰系统剪贴板与浏览器；位置文件读写只用构建目录下的临时文件。 */
#include "platform/platform_common.h"
#include "paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#include <direct.h>
#include <sys/utime.h>
#define rmdir_utf8 _rmdir
#else
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#define rmdir_utf8 rmdir
#endif

#include "ui_check.h"

void test_platform_url(void);
void test_platform_window_fix(void);
void test_platform_state_file(void);
void test_platform_env_text(void);

void test_platform_url(void) {
    static const char *ok[] = {
        "https://example.com", "http://example.com/a?b=c#d", "HTTPS://Example.com", "HtTp://x",
        "https://user@host/path", "https://例子.测试/路径", "mailto:a@b.c", "MAILTO:a@b.c?subject=hi",
        "tel:+86-10-1234-5678", "tel:(010)1234", "tel:+1.555.0100;ext=12",
        "https://u:p@host:8080/x", "https://a@b@host/", "https://x/%E4%B8%AD", "mailto:a@b.c?subject=attach&body=x",
        "https://x/\xf0\x9f\x98\x80",
    };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        bool r = plat_url_allowed(ok[i]);
        if (!r) fprintf(stderr, "  应允许：%s\n", ok[i]);
        CHECK(r);
    }
    static const char *bad[] = {
        NULL, "", "javascript:alert(1)", "file:///etc/passwd", "ftp://x", "data:text/html,hi", "vbscript:x",
        "chatly://open", "about:blank", "https:", "https:/x", "https://", "https:///path", "https://?q", "https://#f",
        "https://:80", "https://@host", "http:example.com", "https:/example.com", " https://x", "https://x y", "https://x\n", "https://x\t",
        "https:\\\\evil", "https://x\\y", "mailto:", "tel:", "tel:123abc", "tel:+1 555", "httpx://x", "http", "ht",
        "mailtox:a", "https://x\x7f", "\x01https://x", "c:\\windows\\system32\\calc.exe", "ms-settings:", "shell:startup",
        "https://x/<script>", "https://x/\"a", "https://x/{a}", "https://x/a|b", "https://x/a^b", "https://x/`a`",
        "https://user@", "https://user@/path", "https://user@?q", "https://a@b@", "https://user@:80",
        "https://x/\xff", "https://x/\xc0\xaf", "https://x/\xed\xa0\x80", "https://x/\xe4\xb8", "https://x/\xf4\x90\x80\x80",
        "mailto:a@b.c?attach=/etc/passwd", "mailto:a@b.c?subject=x&Attachment=C:/x", "MAILTO:a@b.c?ATTACH=x",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        bool r = plat_url_allowed(bad[i]);
        if (r) fprintf(stderr, "  应拒绝：%s\n", bad[i] ? bad[i] : "(null)");
        CHECK(!r);
    }
    /* 长度上限：恰好 PLAT_URL_MAX 允许，多 1 字节拒绝 */
    char *u = malloc(PLAT_URL_MAX + 2);
    memcpy(u, "https://x/", 10);
    memset(u + 10, 'a', PLAT_URL_MAX - 10);
    u[PLAT_URL_MAX] = 0;
    CHECK(plat_url_allowed(u));
    u[PLAT_URL_MAX] = 'a';
    u[PLAT_URL_MAX + 1] = 0;
    CHECK(!plat_url_allowed(u));
    free(u);
}

static plat_window_state ws(int x, int y, int w, int h, bool pos) {
    plat_window_state s = { x, y, w, h, false, pos };
    return s;
}

void test_platform_window_fix(void) {
    const plat_insets none = { 0, 0, 0, 0 }, mac = { 0, 28, 0, 0 }, win = { 8, 31, 8, 8 };
    /* 单屏 macOS：1440×900，菜单栏 25，Dock 在下 70 → 可用 0,25 1440×805 */
    plat_monitor one[] = { { { 0, 25, 1440, 805 }, 1.0f } };
    plat_window_state s;

    /* 外框按左上角所在显示器的缩放估算：主屏 200% 在右，副屏 100% 在左；左上角在副屏、宽 400 点
     * → 外框 -300..100，多数落在副屏 → 留在副屏、贴右边；若误用主屏缩放（外框 -300..500）会被挪到主屏 */
    plat_monitor mixed[] = { { { 0, 0, 1000, 1000 }, 2.0f }, { { -2000, 0, 2000, 1000 }, 1.0f } };
    plat_window_state left = { -300, 0, 400, 300, false, true };
    s = plat_window_fix(&left, mixed, 2, none, 100, 100, 800, 600);
    CHECK(s.has_position && s.x == -400 && s.y == 0 && s.width == 400 && s.height == 300);

    /* 没有记忆：默认尺寸，交给系统摆放；默认尺寸超出可用区域时缩小 */
    s = plat_window_fix(NULL, one, 1, mac, 960, 600, 1280, 800);
    CHECK(!s.has_position && s.width == 1280 && s.height == 805 - 28);
    s = plat_window_fix(NULL, one, 1, none, 960, 600, 1280, 770);
    CHECK(s.width == 1280 && s.height == 770);
    /* 尺寸无效用默认；小于最小尺寸取最小 */
    s = ws(100, 100, 0, 500, true);
    s = plat_window_fix(&s, one, 1, none, 960, 600, 1280, 770);
    CHECK(s.width == 1280 && s.height == 770);
    s = ws(100, 100, 500, 400, true);
    s = plat_window_fix(&s, one, 1, none, 960, 600, 1280, 770);
    CHECK(s.width == 960 && s.height == 600 && s.has_position);
    /* 完全在屏内：原样保留 */
    s = ws(100, 60, 1000, 700, true);
    s = plat_window_fix(&s, one, 1, mac, 960, 600, 1280, 770);
    CHECK(s.x == 100 && s.y == 60 && s.width == 1000 && s.height == 700 && s.has_position);
    /* 标题栏顶到菜单栏下：内容区 y 至少为 25 + 28 */
    s = ws(100, 30, 1000, 700, true);
    s = plat_window_fix(&s, one, 1, mac, 960, 600, 1280, 770);
    CHECK(s.x == 100 && s.y == 53);
    /* 右下越界：平移回可用区域 */
    s = ws(1000, 600, 1000, 700, true);
    s = plat_window_fix(&s, one, 1, mac, 960, 600, 1280, 770);
    CHECK(s.x == 440 && s.y == 25 + 805 - 700 && s.width == 1000);
    /* 左上越界（部分可见） */
    s = ws(-300, -100, 1000, 650, true);
    s = plat_window_fix(&s, one, 1, mac, 960, 600, 1280, 770);
    CHECK(s.x == 0 && s.y == 53);
    /* 完全不在任何屏上（显示器被拔掉）：居中到主屏 */
    s = ws(3000, 200, 1000, 700, true);
    s = plat_window_fix(&s, one, 1, mac, 960, 600, 1280, 770);
    CHECK(s.x == (1440 - 1000) / 2 && s.y == 25 + (805 - 700 - 28) / 2 + 28 && s.has_position);
    /* 比屏幕大：缩到可用区域，最大化标记保留 */
    s = ws(0, 60, 3000, 2000, true);
    s.maximized = true;
    s = plat_window_fix(&s, one, 1, mac, 960, 600, 1280, 770);
    CHECK(s.width == 1440 && s.height == 805 - 28 && s.x == 0 && s.y == 53 && s.maximized);
    /* 最小尺寸大于屏幕：保持最小尺寸，左上对齐保证标题栏可见 */
    plat_monitor tiny[] = { { { 0, 0, 800, 500 }, 1.0f } };
    s = ws(300, 300, 960, 600, true);
    s = plat_window_fix(&s, tiny, 1, mac, 960, 600, 1280, 770);
    CHECK(s.width == 960 && s.height == 600 && s.x == 0 && s.y == 28);

    /* 双屏 Windows：主屏 1920×1080（任务栏 40）缩放 1.0，副屏在右 2560×1440 缩放 1.5（像素） */
    plat_monitor two[] = { { { 0, 0, 1920, 1040 }, 1.0f }, { { 1920, -200, 2560, 1400 }, 1.5f } };
    /* 在副屏内：保留；尺寸按副屏缩放换算像素后检查边界 */
    s = ws(2000, 0, 1280, 770, true);
    s = plat_window_fix(&s, two, 2, win, 960, 600, 1280, 770);
    CHECK(s.x == 2000 && s.y == 0 && s.width == 1280);
    /* 副屏右侧越界：平移到副屏内（1280×1.5 = 1920 像素宽） */
    s = ws(4000, 0, 1280, 770, true);
    s = plat_window_fix(&s, two, 2, win, 960, 600, 1280, 770);
    CHECK(s.x == 1920 + 2560 - 8 - 1920 && s.y == 0);
    /* 横跨两屏：取相交面积大的屏 */
    s = ws(1800, 100, 1000, 700, true);
    s = plat_window_fix(&s, two, 2, win, 960, 600, 1280, 770);
    CHECK(s.x == 1920 + 8);
    s = ws(1000, 100, 1000, 700, true);
    s = plat_window_fix(&s, two, 2, win, 960, 600, 1280, 770);
    CHECK(s.x == 1920 - 8 - 1000);
    /* 副屏被拔掉：位置回主屏居中 */
    s = ws(3000, 0, 1280, 770, true);
    s = plat_window_fix(&s, two, 1, win, 960, 600, 1280, 770);
    CHECK(s.x == (1920 - 1280 - 16) / 2 + 8 && s.y == (1040 - 770 - 39) / 2 + 31);
    /* 没有显示器信息：不给位置，尺寸只按最小值修正 */
    s = ws(100, 100, 500, 5000, true);
    s = plat_window_fix(&s, NULL, 0, win, 960, 600, 1280, 770);
    CHECK(!s.has_position && s.width == 960 && s.height == 5000);
    /* scale 未填（0）按 1 处理，不除零 */
    plat_monitor zero[] = { { { 0, 0, 1000, 800 }, 0.0f } };
    s = ws(10, 10, 2000, 2000, true);
    s = plat_window_fix(&s, zero, 1, none, 100, 100, 500, 400);
    CHECK(s.width == 1000 && s.height == 800 && s.x == 0 && s.y == 0);
}

void test_platform_state_file(void) {
    char buf[256], tmp_missing[1300];
    plat_window_state a = { -120, 45, 1280, 770, true, true }, b;
    int n = plat_window_state_format(&a, buf, sizeof buf);
    CHECK(n > 0 && (size_t)n == strlen(buf));
    CHECK_STR(buf, "chatly-window 1\nx -120\ny 45\nwidth 1280\nheight 770\nmaximized 1\n");
    CHECK(plat_window_state_parse(buf, &b));
    CHECK(b.x == -120 && b.y == 45 && b.width == 1280 && b.height == 770 && b.maximized && b.has_position);
    /* 没有位置的状态不写 x/y，读回 has_position = false */
    plat_window_state c = { 5, 5, 960, 600, false, false };
    CHECK(plat_window_state_format(&c, buf, sizeof buf) > 0);
    CHECK(strstr(buf, "\nx ") == NULL);
    CHECK(plat_window_state_parse(buf, &b) && !b.has_position && b.width == 960 && !b.maximized);
    /* 放不下 */
    CHECK(plat_window_state_format(&a, buf, 10) == -1 && buf[0] == 0);
    /* 容错：CRLF、未知键、行序 */
    CHECK(plat_window_state_parse("chatly-window 1\r\nheight 700\r\nfuture 3\r\nwidth 900\r\ny 2\r\nx 1\r\n", &b));
    CHECK(b.width == 900 && b.height == 700 && b.x == 1 && b.y == 2 && b.has_position);
    /* 只有 x 没有 y：视为没有位置 */
    CHECK(plat_window_state_parse("chatly-window 1\nx 1\nwidth 900\nheight 700\n", &b) && !b.has_position);
    /* 拒绝：版本不符、缺尺寸、数值非法或越界 */
    static const char *bad[] = {
        "", "chatly-window 2\nwidth 1\nheight 1\n", "chatly-window 1", "chatly-window 10\nwidth 1\nheight 1\n",
        "chatly-window 1\nheight 700\n", "chatly-window 1\nwidth 0\nheight 700\n", "chatly-window 1\nwidth -5\nheight 700\n",
        "chatly-window 1\nwidth 9x\nheight 700\n", "chatly-window 1\nwidth \nheight 700\n",
        "chatly-window 1\nwidth 1000001\nheight 700\n", "chatly-window 1\nx 99999999999\nwidth 10\nheight 10\n",
        "chatly-window 1\nwidth 10\nheight 10\nmaximized 2\n", "chatly-window 1\nx -\nwidth 10\nheight 10\n",
        "window 1\nwidth 10\nheight 10\n",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        bool r = plat_window_state_parse(bad[i], &b);
        if (r) fprintf(stderr, "  应拒绝的位置文件 #%zu\n", i);
        CHECK(!r);
    }
    CHECK(!plat_window_state_parse(NULL, &b));

    /* 读写：目录逐级创建、原子替换、读回一致；空文件与超长文件视为无效 */
    char exe[1024], root[1200], dir[1300], path[1400];
    if (!chatly_exe_dir(exe, sizeof exe)) snprintf(exe, sizeof exe, ".");
    snprintf(root, sizeof root, "%s/platform-test-%ld", exe, (long)time(NULL));
    snprintf(dir, sizeof dir, "%s/a/b", root);
    snprintf(path, sizeof path, "%s/window.txt", dir);
    CHECK(plat_window_state_save(path, &a));
    CHECK(plat_window_state_load(path, &b) && b.x == a.x && b.width == a.width && b.maximized);
    plat_window_state d = { 7, 8, 1000, 650, false, true };
    CHECK(plat_window_state_save(path, &d));   /* 覆盖已有文件 */
    CHECK(plat_window_state_load(path, &b) && b.x == 7 && b.y == 8 && !b.maximized);
    FILE *f = fopen(path, "wb");
    if (f) fclose(f);
    CHECK(!plat_window_state_load(path, &b));
    f = fopen(path, "wb");
    if (f) {
        fputs("chatly-window 1\nwidth 10\nheight 10\n", f);
        for (int i = 0; i < PLAT_STATE_MAX; i++) fputc('#', f);
        fclose(f);
    }
    CHECK(!plat_window_state_load(path, &b));
    f = fopen(path, "wb");
    if (f) {
        /* 有效内容后夹带 NUL 与垃圾：文件已损坏，整体拒绝 */
        static const char nul[] = "chatly-window 1\nwidth 10\nheight 10\n\0junk";
        fwrite(nul, 1, sizeof nul - 1, f);
        fclose(f);
    }
    CHECK(!plat_window_state_load(path, &b));
    snprintf(tmp_missing, sizeof tmp_missing, "%s/none.txt", root);
    CHECK(!plat_window_state_load(tmp_missing, &b));
    remove(path);
    char tmp[1420];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    f = fopen(tmp, "rb");
    CHECK(f == NULL);   /* 临时文件已改名，不残留 */
    if (f) fclose(f);
    rmdir_utf8(dir);
    snprintf(dir, sizeof dir, "%s/a", root);
    rmdir_utf8(dir);

    /* plat_mkdirs：已存在的目录、末尾分隔符为真；与文件同名、上级是文件为假 */
    CHECK(plat_mkdirs(root));
    snprintf(dir, sizeof dir, "%s/m/n/", root);
    CHECK(plat_mkdirs(dir));
    snprintf(path, sizeof path, "%s/file", root);
    f = fopen(path, "wb");
    if (f) fclose(f);
    CHECK(!plat_mkdirs(path));
    snprintf(dir, sizeof dir, "%s/file/sub", root);
    CHECK(!plat_mkdirs(dir));
    /* plat_file_kind（022 T032 附件检查）：普通文件给大小，目录、不存在、空路径分别判出 */
    f = fopen(path, "wb");
    if (f) { fputs("hola", f); fclose(f); }
    int64_t fsz = -1;
    CHECK(plat_file_kind(path, &fsz) == PLAT_FILE_REGULAR && fsz == 4);
    fsz = -1;
    CHECK(plat_file_kind(root, &fsz) == PLAT_FILE_DIR && fsz == 0);
    CHECK(plat_file_kind(dir, NULL) == PLAT_FILE_NONE && plat_file_kind("", NULL) == PLAT_FILE_NONE && plat_file_kind(NULL, NULL) == PLAT_FILE_NONE);
    remove(path);
#if defined(_WIN32)
    /* \\?\ 前缀：前缀本身与盘符那级建不了，中间层级失败不能让整体失败 */
    char longp[1500];
    int k = snprintf(longp, sizeof longp, "\\\\?\\%s\\w\\x", root);
    for (int i = 4; i < k; i++)
        if (longp[i] == '/') longp[i] = '\\';
    CHECK(plat_mkdirs(longp));
    snprintf(dir, sizeof dir, "%s/w/x", root);
    CHECK(rmdir_utf8(dir) == 0);   /* 确实建在了 root 下 */
    snprintf(dir, sizeof dir, "%s/w", root);
    rmdir_utf8(dir);
#endif
    snprintf(dir, sizeof dir, "%s/m/n", root);
    rmdir_utf8(dir);
    snprintf(dir, sizeof dir, "%s/m", root);
    rmdir_utf8(dir);
    CHECK(rmdir_utf8(root) == 0);   /* 目录已清空并删除 */
}

/* plat_dir_prune（022 T032 复核 M2 / L11）：按修改时间、按总量从最旧的删，跳过刚改过的；删掉空的子目录、保留 dir 本身 */
static void prune_file(const char *path, int bytes, long age_s) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    for (int i = 0; i < bytes; i++) fputc('x', f);
    fclose(f);
    struct utimbuf tb;
    tb.actime = tb.modtime = time(NULL) - age_s;
    utime(path, &tb);
}
static bool exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}
void test_platform_dir_prune(void) {
    char exe[1024], root[1200], sub[1300], a[1400], b[1400], c[1400], d[1400];
    if (!chatly_exe_dir(exe, sizeof exe)) snprintf(exe, sizeof exe, ".");
    snprintf(root, sizeof root, "%s/prune-test-%ld", exe, (long)time(NULL));
    snprintf(sub, sizeof sub, "%s/x/y", root);
    CHECK(plat_mkdirs(sub));
    snprintf(a, sizeof a, "%s/old.bin", root);
    snprintf(b, sizeof b, "%s/x/y/mid.bin", root);
    snprintf(c, sizeof c, "%s/x/new.bin", root);
    snprintf(d, sizeof d, "%s/x/fresh.bin", root);
    prune_file(a, 10, 3 * 86400);   /* 三天前 */
    prune_file(b, 100, 3600);       /* 一小时前 */
    prune_file(c, 100, 600);        /* 十分钟前 */
    prune_file(d, 100, 0);          /* 刚写的 */
    CHECK(plat_dir_prune(root, 86400, -1, 0) == 1 && !exists(a) && exists(b) && exists(c) && exists(d));   /* 超过一天的 */
    CHECK(plat_dir_prune(root, -1, 250, 120) == 1 && !exists(b) && exists(c) && exists(d));   /* 超过 250 字节：删最旧的 */
    CHECK(plat_dir_prune(root, -1, 0, 120) == 1 && !exists(c) && exists(d));   /* 两分钟内写过的不按总量删 */
    snprintf(sub, sizeof sub, "%s/x/y", root);
    CHECK(plat_file_kind(sub, NULL) == PLAT_FILE_NONE);   /* 空的子目录删掉 */
    CHECK(plat_dir_prune(root, -1, 0, 0) == 1 && !exists(d));   /* 全部删掉 */
    CHECK(plat_file_kind(root, NULL) == PLAT_FILE_DIR);   /* dir 本身保留 */
    CHECK(rmdir_utf8(root) == 0);
    CHECK(plat_dir_prune(root, -1, 0, 0) == 0 && plat_dir_prune(NULL, -1, 0, 0) == -1);   /* 不存在：0 */

    /* 复核修复轮：空目录（不排序）、按总量删时不动 .part / .chatly-part（按时间仍删）、plat_rmdir_empty */
    CHECK(plat_mkdirs(root));
    CHECK(plat_dir_prune(root, 0, 0, 0) == 0);
    snprintf(a, sizeof a, "%s/dl.bin.part", root);
    snprintf(b, sizeof b, "%s/img.chatly-part", root);
    snprintf(c, sizeof c, "%s/done.bin", root);
    prune_file(a, 10, 3600);
    prune_file(b, 10, 3600);
    prune_file(c, 10, 60);
    CHECK(plat_dir_prune(root, -1, 0, 0) == 1 && exists(a) && exists(b) && !exists(c));
    CHECK(plat_dir_prune(root, 600, -1, 0) == 2 && !exists(a) && !exists(b));
    CHECK(plat_rmdir_empty(root) && plat_file_kind(root, NULL) == PLAT_FILE_NONE);
    CHECK(!plat_rmdir_empty(root) && !plat_rmdir_empty(NULL));
#if !defined(_WIN32)
    /* 不跟随链接：根是链接、中间组件是链接时不清理（-1，目标不动）；里面的目录链接不进入，只删链接本身 */
    char out[1300], lnk[1300], deep[1500], inner[1500];
    struct stat st;
    snprintf(out, sizeof out, "%s-outside", root);
    snprintf(sub, sizeof sub, "%s/sub", out);
    CHECK(plat_mkdirs(sub));
    snprintf(a, sizeof a, "%s/keep.bin", out);
    snprintf(b, sizeof b, "%s/sub/keep2.bin", out);
    prune_file(a, 10, 3 * 86400);
    prune_file(b, 10, 3 * 86400);
    CHECK(plat_mkdirs(root));
    snprintf(lnk, sizeof lnk, "%s/link", root);
    CHECK(symlink(out, lnk) == 0);
    CHECK(plat_dir_prune(lnk, 0, 0, 0) == -1 && exists(a) && exists(b));   /* 根是链接 */
    snprintf(deep, sizeof deep, "%s/link/sub", root);
    CHECK(plat_dir_prune(deep, 0, 0, 0) == -1 && exists(b));                /* 中间组件是链接 */
    CHECK(!plat_rmdir_empty(lnk) && lstat(lnk, &st) == 0 && plat_file_kind(sub, NULL) == PLAT_FILE_DIR);   /* 链接不当目录删 */
    snprintf(inner, sizeof inner, "%s/real", root);
    CHECK(plat_mkdirs(inner));
    snprintf(c, sizeof c, "%s/real/old.bin", root);
    prune_file(c, 10, 3 * 86400);
    CHECK(plat_dir_prune(root, 86400, 0, 0) == 2 && !exists(c) && exists(a) && exists(b));   /* old.bin 与链接本身 */
    CHECK(lstat(lnk, &st) != 0 && plat_file_kind(inner, NULL) == PLAT_FILE_NONE);
    CHECK(rmdir_utf8(root) == 0);
    remove(a);
    remove(b);
    CHECK(rmdir_utf8(sub) == 0 && rmdir_utf8(out) == 0);
#endif
}

void test_platform_env_text(void) {
    CHECK(plat_env_flag_value(NULL, 0) == 0 && plat_env_flag_value(NULL, 1) == 1);
    CHECK(plat_env_flag_value("", 1) == 1);
    CHECK(plat_env_flag_value("1", 0) == 1 && plat_env_flag_value("TRUE", 0) == 1 && plat_env_flag_value("yes", 0) == 1 &&
          plat_env_flag_value("On", 0) == 1);
    CHECK(plat_env_flag_value("0", 1) == 0 && plat_env_flag_value("false", 1) == 0 && plat_env_flag_value("NO", 1) == 0 &&
          plat_env_flag_value("off", 1) == 0);
    CHECK(plat_env_flag_value("maybe", 0) == 0 && plat_env_flag_value("maybe", 1) == 1);
    CHECK(plat_env_flag_value("10", 0) == 0 && plat_env_flag_value("onn", 0) == 0 && plat_env_flag_value("o", 1) == 1);

    char *s = plat_text_lf_to_crlf("a\nb\r\nc\n\n");
    CHECK_STR(s, "a\r\nb\r\nc\r\n\r\n");
    free(s);
    s = plat_text_lf_to_crlf("\n");
    CHECK_STR(s, "\r\n");
    free(s);
    s = plat_text_lf_to_crlf("中文😀");
    CHECK_STR(s, "中文😀");
    free(s);
    CHECK(plat_text_lf_to_crlf(NULL) == NULL);
    char t[] = "a\r\nb\rc\n\r\n\r";
    plat_text_crlf_to_lf(t);
    CHECK_STR(t, "a\nb\nc\n\n\n");
    char e[] = "";
    plat_text_crlf_to_lf(e);
    CHECK_STR(e, "");
    plat_text_crlf_to_lf(NULL);
}
