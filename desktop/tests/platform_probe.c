/* 平台最小层探针（022 T093 / T009）。不进 desktop.test 默认集合。
 *
 *   platform_probe nowindow   不创建窗口：链接白名单 + 打开钩子、剪贴板往返（macOS 用私有命名剪贴板，不碰用户剪贴板；
 *                             Windows 用系统剪贴板，先保存原文本、结束后恢复）、数据目录、核心唤醒配置、深浅色查询、位置文件读写。
 *                             本机 macOS 可跑（不开窗口、不激活）。
 *   platform_probe window     创建窗口（强制无干扰模式）：不激活/屏幕外/不进任务栏检查、跨线程唤醒延迟与合并、空闲帧、
 *                             深浅色通知回调、位置修正后应用并读回、最小尺寸、剪贴板（窗口为属主）、
 *                             Windows 上原生打开/保存对话框弹出后由自动化线程取消。
 *                             只在 Windows CI 运行（make desktop.win.run EXE=platform_probe.exe ARGS=window）；
 *                             macOS 上运行需先征得用户同意（会创建屏幕外的透明窗口）。
 *
 * 需要环境变量 CHATLY_DATA_DIR 指向临时目录（探针会在里面写 window.txt），未设置时用可执行文件旁的 probe-data/。
 * 输出每项“通过/失败”，最后一行 JSON 汇总；退出码 0 = 全部通过。 */
#include <cui/cui.h>
#include <cui/cui_app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__APPLE__)
#include <sys/xattr.h>
#endif

#include "paths.h"
#include "platform/platform.h"
#include "platform/platform_internal.h"
#include "platform/media.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static double now_ms(void) { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart * 1000.0 / (double)f.QuadPart; }
static void sleep_ms(int ms) { Sleep((DWORD)ms); }
typedef HANDLE thread_t;
typedef DWORD(WINAPI *thread_fn)(LPVOID);
#define THREAD_RET DWORD WINAPI
static void start_thread(thread_t *t, thread_fn fn) { *t = CreateThread(NULL, 0, fn, NULL, 0, NULL); }
static void join_thread(thread_t t) { WaitForSingleObject(t, INFINITE); CloseHandle(t); }
static void set_env(const char *k, const char *v) { _putenv_s(k, v); }
#else
#include <pthread.h>
#include <time.h>
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6; }
static void sleep_ms(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }
typedef pthread_t thread_t;
typedef void *(*thread_fn)(void *);
#define THREAD_RET void *
static void start_thread(thread_t *t, thread_fn fn) { pthread_create(t, NULL, fn, NULL); }
static void join_thread(thread_t t) { pthread_join(t, NULL); }
static void set_env(const char *k, const char *v) { setenv(k, v, 1); }
#endif

static int g_pass, g_fail;
#define EXPECT(cond, name)                                                         \
    do {                                                                           \
        if (cond) { g_pass++; printf("通过 %s\n", name); }                          \
        else { g_fail++; printf("失败 %s（%s:%d）\n", name, __FILE__, __LINE__); } \
        fflush(stdout);                                                            \
    } while (0)

/* ---------------- 无窗口部分 ---------------- */

static char g_opened[256];
static int g_open_calls;
static bool g_open_result = true;
static bool fake_opener(const char *url) {
    g_open_calls++;
    snprintf(g_opened, sizeof g_opened, "%s", url);
    return g_open_result;
}

static void check_url(void) {
    plat_test_set_url_opener(fake_opener);
    g_open_calls = 0;
    EXPECT(plat_open_url("https://example.com/a?b=1") == PLAT_URL_OPENED && g_open_calls == 1 &&
               strcmp(g_opened, "https://example.com/a?b=1") == 0, "链接：https 交给系统打开");
    EXPECT(plat_open_url("mailto:a@b.c") == PLAT_URL_OPENED && plat_open_url("tel:+8610") == PLAT_URL_OPENED &&
               g_open_calls == 3, "链接：mailto、tel 交给系统打开");
    static const char *bad[] = { "javascript:alert(1)", "file:///C:/Windows/System32/calc.exe", "ms-settings:",
                                 "C:\\Windows\\System32\\calc.exe", "chatly://x", "https:\\\\evil", "" };
    bool all = true;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) all = all && plat_open_url(bad[i]) == PLAT_URL_REJECTED;
    EXPECT(all && g_open_calls == 3, "链接：白名单外全部拒绝且不调用系统");
    g_open_result = false;
    EXPECT(plat_open_url("https://example.com") == PLAT_URL_FAILED, "链接：系统打开失败时报告 FAILED");
    g_open_result = true;
    plat_test_set_url_opener(NULL);
}

static void check_clipboard(const char *tag) {
    char name[96];
    plat_test_use_private_clipboard(true);   /* macOS：私有命名剪贴板；Windows 无效果 */
    char *saved = plat_clipboard_get_text();  /* Windows：保存测试机原有文本，结束后恢复 */
    const char *text = "第一行 line1\n第二行 😀 ünï\n";
    bool set = plat_clipboard_set_text(text);
    char *got = plat_clipboard_get_text();
    snprintf(name, sizeof name, "剪贴板（%s）：UTF-8 多行文本写入后读回一致", tag);
    EXPECT(set && got && strcmp(got, text) == 0, name);
#if defined(_WIN32)
    /* 系统里存的是 CRLF（其他 Windows 程序粘贴时换行正确） */
    bool crlf = false;
    if (OpenClipboard(NULL)) {
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        const wchar_t *w = h ? (const wchar_t *)GlobalLock(h) : NULL;
        if (w) { crlf = wcsstr(w, L"line1\r\n") != NULL; GlobalUnlock(h); }
        CloseClipboard();
    }
    snprintf(name, sizeof name, "剪贴板（%s）：系统中为 CRLF", tag);
    EXPECT(crlf, name);
#endif
    plat_free(got);
    EXPECT(!plat_clipboard_set_text(NULL), "剪贴板：NULL 拒绝");
    if (saved) plat_clipboard_set_text(saved);
    plat_free(saved);
    plat_test_use_private_clipboard(false);
}

/* ---------------- 附件（022 T032 / T094）：纯逻辑 ---------------- */

/* ASCII（可含 \0）→ UTF-16 缓冲区 */
static void to_u16(const char *s, size_t n, unsigned short *out) {
    for (size_t i = 0; i < n; i++) out[i] = (unsigned char)s[i];
}
static bool u16_eq(const unsigned short *w, const char *s) {
    size_t i = 0;
    for (; s[i]; i++)
        if (w[i] != (unsigned char)s[i]) return false;
    return w[i] == 0;
}
/* 解析 n 字节的输入，期望 want_n 个结果依次等于 want[] */
static bool multisel_case(const char *in, size_t n, int want_n, const char *const *want) {
    unsigned short buf[128];
    to_u16(in, n, buf);
    unsigned short **v = NULL;
    int got = plat__multisel_parse(buf, n, &v);
    bool ok = got == want_n;
    for (int i = 0; ok && i < got; i++) ok = u16_eq(v[i], want[i]);
    if (got > 0) plat__wpaths_free(v, got);
    else ok = ok && v == NULL;
    return ok;
}

static void wr32le(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24); }
/* 组一个 DIB 头：hs 字节头，w×h（h 负为顶朝下），bpp，compression */
static void dib_header(unsigned char *d, unsigned hs, int w, int h, int bpp, unsigned comp) {
    memset(d, 0, hs);
    wr32le(d, hs);
    wr32le(d + 4, (unsigned)w);
    wr32le(d + 8, (unsigned)h);
    d[12] = 1;
    d[14] = (unsigned char)bpp;
    wr32le(d + 16, comp);
}

static void check_attach_logic(void) {
    {
        static const char *const w1[] = { "C:\\dir\\a.png", "C:\\dir\\b c.txt" };
        static const char in1[] = "C:\\dir\0a.png\0b c.txt\0\0";
        static const char *const w2[] = { "C:\\a.png", "C:\\b" };
        static const char in2[] = "C:\\\0a.png\0b\0\0";
        static const char *const w3[] = { "D:\\x\\only.jpg" };
        static const char in3[] = "D:\\x\\only.jpg\0\0";
        static const char *const w4[] = { "\\\\srv\\share\\d\\f1" };
        static const char in4[] = "\\\\srv\\share\\d\0f1\0\0";
        EXPECT(multisel_case(in1, sizeof in1 - 1, 2, w1), "多选解析：目录 + 两个文件名拼成两个完整路径");
        EXPECT(multisel_case(in2, sizeof in2 - 1, 2, w2), "多选解析：目录以 \\ 结尾（盘符根）时不重复补分隔符");
        EXPECT(multisel_case(in3, sizeof in3 - 1, 1, w3), "多选解析：只选一个文件时整段为完整路径");
        EXPECT(multisel_case(in4, sizeof in4 - 1, 1, w4), "多选解析：UNC 目录 + 一个文件名");
        EXPECT(multisel_case("\0\0", 2, 0, NULL), "多选解析：空缓冲区返回 0");
        EXPECT(multisel_case("C:\\dir\0a.png", 12, -1, NULL) && multisel_case("C:\\dir", 6, -1, NULL) &&
                   multisel_case("C:\\dir\0a.png\0", 13, -1, NULL),
               "多选解析：缓冲区内缺结尾 0（截断）返回 -1");
    }
    {
        /* RGBA 2×3 → CF_DIB → BGRA：通道顺序、行方向与 alpha 都对 */
        unsigned char rgba[2 * 3 * 4];
        for (int i = 0; i < 6; i++) {
            rgba[i * 4] = (unsigned char)(10 + i), rgba[i * 4 + 1] = (unsigned char)(100 + i);
            rgba[i * 4 + 2] = (unsigned char)(200 + i), rgba[i * 4 + 3] = (unsigned char)(i * 40);
        }
        size_t sz = 0;
        unsigned char *dib = plat__rgba_to_dib(rgba, 2, 3, &sz);
        bool hdr = dib && sz == 40 + 24 && dib[0] == 40 && dib[8] == 3 && dib[14] == 32 && dib[16] == 0;
        bool bottom_up = dib && dib[40 + 2 * 4 * 2] == 200 && dib[40 + 2 * 4 * 2 + 2] == 10;   /* 最后一行存在最前，BGRA */
        int w = 0, h = 0;
        unsigned char *bgra = dib ? plat__dib_to_bgra(dib, sz, &w, &h) : NULL;
        bool same = bgra && w == 2 && h == 3;
        for (int i = 0; same && i < 6; i++)
            same = bgra[i * 4] == rgba[i * 4 + 2] && bgra[i * 4 + 1] == rgba[i * 4 + 1] && bgra[i * 4 + 2] == rgba[i * 4] &&
                   bgra[i * 4 + 3] == rgba[i * 4 + 3];
        EXPECT(hdr && bottom_up && same, "DIB：RGBA → 32 位底朝上 BI_RGB → BGRA 往返一致（含 alpha）");
        free(dib);
        free(bgra);
    }
    {
        /* 24 位底朝上，宽 1 行宽补齐到 4 字节 */
        unsigned char d[40 + 4 * 2];
        dib_header(d, 40, 1, 2, 24, 0);
        memset(d + 40, 0, 8);
        d[40] = 1, d[41] = 2, d[42] = 3;   /* 底行 */
        d[44] = 4, d[45] = 5, d[46] = 6;   /* 顶行 */
        int w = 0, h = 0;
        unsigned char *p = plat__dib_to_bgra(d, sizeof d, &w, &h);
        EXPECT(p && w == 1 && h == 2 && p[0] == 4 && p[1] == 5 && p[2] == 6 && p[3] == 255 && p[4] == 1 && p[7] == 255,
               "DIB：24 位底朝上、行宽补齐、alpha 补 255");
        free(p);
    }
    {
        /* 32 位顶朝下 BI_RGB，第四字节全 0 → 不透明 */
        unsigned char d[40 + 8];
        dib_header(d, 40, 1, -2, 32, 0);
        unsigned char px[8] = { 9, 8, 7, 0, 6, 5, 4, 0 };
        memcpy(d + 40, px, 8);
        int w = 0, h = 0;
        unsigned char *p = plat__dib_to_bgra(d, sizeof d, &w, &h);
        EXPECT(p && w == 1 && h == 2 && p[0] == 9 && p[3] == 255 && p[4] == 6 && p[7] == 255, "DIB：32 位顶朝下、第四字节全 0 按不透明");
        free(p);
    }
    {
        /* 40 字节头 + BI_BITFIELDS 掩码（RGBX，R 在低字节） */
        unsigned char d[40 + 12 + 4];
        dib_header(d, 40, 1, 1, 32, 3);
        wr32le(d + 40, 0x000000ffu), wr32le(d + 44, 0x0000ff00u), wr32le(d + 48, 0x00ff0000u);
        d[52] = 11, d[53] = 22, d[54] = 33, d[55] = 0;
        int w = 0, h = 0;
        unsigned char *p = plat__dib_to_bgra(d, sizeof d, &w, &h);
        EXPECT(p && p[2] == 11 && p[1] == 22 && p[0] == 33 && p[3] == 255, "DIB：40 字节头后的 BI_BITFIELDS 掩码");
        free(p);
    }
    {
        /* 头长 44（> 40 但放不下三个掩码）+ BI_BITFIELDS：拒绝，不越界读（T032 复核 L1） */
        unsigned char *d = malloc(44);
        if (d) {
            dib_header(d, 44, 1, 1, 32, 3);
            int w = 0, h = 0;
            unsigned char *p = plat__dib_to_bgra(d, 44, &w, &h);
            EXPECT(p == NULL, "DIB：头长 41–51 的 BI_BITFIELDS 拒绝");
            free(p);
            free(d);
        }
    }
    {
        /* PNG 长度：到 IEND 截止（尾部多余字节不算）；块长度越界、没有 IEND、不是 PNG 为 0（T032 复核 L2） */
        static const unsigned char png[] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n',
                                             0, 0, 0, 1, 'a', 'b', 'c', 'd', 7, 1, 2, 3, 4,
                                             0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82,
                                             0xEE, 0xEE, 0xEE, 0xEE };
        size_t full = sizeof png - 4;
        bool cut = plat__png_length(png, sizeof png) == full && plat__png_length(png, full) == full;
        bool bad = plat__png_length(png, full - 1) == 0 && plat__png_length(png + 1, sizeof png - 1) == 0 && plat__png_length(png, 8) == 0;
        unsigned char big[sizeof png];
        memcpy(big, png, sizeof png);
        big[8] = 0x7f;   /* 第一块长度巨大 */
        EXPECT(cut && bad && plat__png_length(big, sizeof big) == 0, "PNG：长度到 IEND 截止，损坏的为 0");
    }
    {
        /* V5 头（124 字节）BI_BITFIELDS，带 alpha 掩码（CF_DIBV5 的常见形式） */
        unsigned char d[124 + 4];
        dib_header(d, 124, 1, 1, 32, 3);
        wr32le(d + 40, 0x00ff0000u), wr32le(d + 44, 0x0000ff00u), wr32le(d + 48, 0x000000ffu), wr32le(d + 52, 0xff000000u);
        d[124] = 1, d[125] = 2, d[126] = 3, d[127] = 128;
        int w = 0, h = 0;
        unsigned char *p = plat__dib_to_bgra(d, sizeof d, &w, &h);
        EXPECT(p && p[0] == 1 && p[1] == 2 && p[2] == 3 && p[3] == 128, "DIB：V5 头 BI_BITFIELDS 带 alpha 掩码");
        free(p);
    }
    {
        unsigned char d[40 + 8];
        dib_header(d, 40, 2, 2, 16, 0);
        int w = 0, h = 0;
        unsigned char *a = plat__dib_to_bgra(d, sizeof d, &w, &h);   /* 16 位不支持 */
        dib_header(d, 40, 2, 2, 32, 0);
        unsigned char *b = plat__dib_to_bgra(d, sizeof d, &w, &h);   /* 需要 16 字节像素，只有 8 */
        unsigned char *c = plat__dib_to_bgra(d, 20, &w, &h);          /* 头都不完整 */
        EXPECT(!a && !b && !c, "DIB：不支持的位深、像素不足、头不完整都返回 NULL");
        free(a);
        free(b);
        free(c);
    }
}

#if defined(__APPLE__) || defined(_WIN32)
#include "platform/image.h"

#ifdef _WIN32
static bool exists_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}
#endif
static bool write_bytes(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static bool copy_file(const char *from, const char *to) {
    FILE *f = fopen(from, "rb");
    if (!f) return false;
    char buf[65536];
    size_t n;
    bool ok = true;
    FILE *t = fopen(to, "wb");
    if (!t) { fclose(f); return false; }
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) ok = ok && fwrite(buf, 1, n, t) == n;
    fclose(f);
    return fclose(t) == 0 && ok;
}

/* 附件剪贴板（macOS 私有命名剪贴板，不碰用户剪贴板；Windows 只在 SSH 会话自己的窗口站里跑，见 main 里的开关）：文件往返、图片放入 / 存 PNG / 解码尺寸、清空 */
#if defined(_WIN32)   /* 探针用 fopen（ANSI 代码页）造文件，Windows 下用 ASCII 文件名 */
#define PSEP "\\"
#define NAME_A "attach a.txt"
#define NAME_SRC "src image.png"
#else
#define PSEP "/"
#define NAME_A "附件 a.txt"
#define NAME_SRC "源图.png"
#endif
/* 下载文件的来源标记：macOS 读回 com.apple.quarantine（0081 开头、含应用名、重复调用不改动已有值），Windows 读回 Zone.Identifier 数据流；
 * 其他平台没有对应机制，只核对返回 true。不弹窗口、不打开文件 */
static void check_mark_downloaded(const char *dir) {
    char f[1200];
    snprintf(f, sizeof f, "%s" PSEP "probe" PSEP "marked.bin", dir);
    plat_window_state tmp = { 0, 0, 100, 100, false, false };
    char st[1200];
    snprintf(st, sizeof st, "%s" PSEP "probe" PSEP "mkdir.txt", dir);
    plat_window_state_save(st, &tmp);
    remove(st);
    EXPECT(write_bytes(f, "x", 1), "来源标记：建测试文件");
    EXPECT(plat_mark_downloaded(f), "来源标记：写入成功");
    EXPECT(!plat_mark_downloaded(NULL) && !plat_mark_downloaded(""), "来源标记：空路径失败");
#if defined(__APPLE__)
    char v1[128] = { 0 }, v2[128] = { 0 };
    ssize_t n1 = getxattr(f, "com.apple.quarantine", v1, sizeof v1 - 1, 0, 0);
    EXPECT(n1 > 0 && strncmp(v1, "0081;", 5) == 0 && strstr(v1, ";RedCode IM;") != NULL, "来源标记：读回 com.apple.quarantine");
    printf("  quarantine = %s\n", v1);
    EXPECT(plat_mark_downloaded(f), "来源标记：重复调用成功");
    ssize_t n2 = getxattr(f, "com.apple.quarantine", v2, sizeof v2 - 1, 0, 0);
    EXPECT(n2 == n1 && strcmp(v1, v2) == 0, "来源标记：已有的值不改动");
    char missing[1200];
    snprintf(missing, sizeof missing, "%s" PSEP "probe" PSEP "nope.bin", dir);
    EXPECT(!plat_mark_downloaded(missing), "来源标记：文件不存在失败");
#elif defined(_WIN32)
    char ads[1300];
    snprintf(ads, sizeof ads, "%s:Zone.Identifier", f);
    FILE *z = fopen(ads, "rb");
    char body[128] = { 0 };
    size_t got = z ? fread(body, 1, sizeof body - 1, z) : 0;
    if (z) fclose(z);
    EXPECT(got > 0 && strstr(body, "ZoneId=3") != NULL, "来源标记：读回 Zone.Identifier");
    /* 已有 Zone.Identifier 不覆盖（用户“解除锁定”后的 ZoneId=0 或带 HostUrl 的内容原样保留）；文件不存在失败且不建文件 */
    static const char custom[] = "[ZoneTransfer]\r\nZoneId=2\r\nHostUrl=https://example.test/a\r\n";
    FILE *cz = fopen(ads, "wb");
    EXPECT(cz != NULL && fwrite(custom, 1, sizeof custom - 1, cz) == sizeof custom - 1, "来源标记：写入自定义 Zone.Identifier");
    if (cz) fclose(cz);
    EXPECT(plat_mark_downloaded(f), "来源标记：已有时重复调用成功");
    z = fopen(ads, "rb");
    char body2[256] = { 0 };
    got = z ? fread(body2, 1, sizeof body2 - 1, z) : 0;
    if (z) fclose(z);
    EXPECT(got == sizeof custom - 1 && strcmp(body2, custom) == 0, "来源标记：已有的内容不改动");
    char missing[1200];
    snprintf(missing, sizeof missing, "%s" PSEP "probe" PSEP "nope.bin", dir);
    EXPECT(!plat_mark_downloaded(missing), "来源标记：文件不存在失败");
    FILE *mf = fopen(missing, "rb");
    EXPECT(mf == NULL, "来源标记：文件不存在时没有被建出来");
    if (mf) fclose(mf);
#endif
    if (!getenv("CHATLY_PROBE_KEEP")) remove(f);   /* 保留文件供外部用 xattr -p 再核对 */
}

#ifdef _WIN32
/* 录音器（Windows）：启动、取消、停止都在有限时间内回来；没有麦克风 / 没有录音设备的机器（例如 Windows CI 的会话 0）
 * 启动按 NO_DEVICE 等错误返回，取消后不留文件。真有设备时才会走到取消与停止；没有的只验证启动失败路径不卡死、不泄漏文件。
 * 不弹窗口；不会真的录到声音（会话 0 没有音频设备时直接失败）。 */
static void check_recorder(const char *dir) {
    char f[1200];
    snprintf(f, sizeof f, "%s" PSEP "probe" PSEP "rec.m4a", dir);
    plat_window_state tmp = { 0, 0, 100, 100, false, false };
    char st[1200];
    snprintf(st, sizeof st, "%s" PSEP "probe" PSEP "mkdir.txt", dir);
    plat_window_state_save(st, &tmp);
    remove(st);
    DWORD t0 = GetTickCount();
    int err = -1;
    plat_recorder *r = plat_rec_start(f, &err);
    DWORD took = GetTickCount() - t0;
    printf("  plat_rec_start：%s，err=%d，%lu ms\n", r ? "成功" : "失败", err, (unsigned long)took);
    EXPECT(took < 8000, "录音：启动在有限时间内返回");
    if (!r) {
        EXPECT(err != PLAT_MEDIA_OK, "录音：启动失败时给出错误码");
        EXPECT(!exists_file(f), "录音：启动失败不留文件");
        return;
    }
    sleep_ms(400);
    t0 = GetTickCount();
    plat_rec_cancel(r);
    EXPECT(GetTickCount() - t0 < 4000, "录音：取消在有限时间内返回");
    EXPECT(!exists_file(f), "录音：取消后不留文件");
    err = -1;
    r = plat_rec_start(f, &err);
    if (r) {
        sleep_ms(400);
        int64_t dur = -1;
        t0 = GetTickCount();
        int rc = plat_rec_stop(r, &dur);
        EXPECT(GetTickCount() - t0 < 4000, "录音：停止在有限时间内返回");
        EXPECT(rc == PLAT_MEDIA_OK && dur >= 0, "录音：停止成功给出时长");
        remove(f);
    }
}
#endif

#if defined(__APPLE__) || defined(_WIN32)
/* 录音目标为空串 / NULL：直接失败（IO），不碰麦克风、不弹授权 */
static void check_recorder_args(void) {
    int err = -1;
    EXPECT(plat_rec_start("", &err) == NULL && err == PLAT_MEDIA_IO, "录音：空路径直接失败");
    err = -1;
    EXPECT(plat_rec_start(NULL, &err) == NULL && err == PLAT_MEDIA_IO, "录音：NULL 路径直接失败");
}
#endif

static void check_attach_clipboard(const char *dir) {
    plat_test_use_private_clipboard(true);
    char a[1200], b[1200], src[1200], saved[1200], exe[1024], asset[1200];
    snprintf(a, sizeof a, "%s" PSEP "probe" PSEP NAME_A, dir);
    snprintf(b, sizeof b, "%s" PSEP "probe" PSEP "b.bin", dir);
    plat_window_state tmp = { 0, 0, 100, 100, false, false };
    char st[1200];
    snprintf(st, sizeof st, "%s" PSEP "probe" PSEP "mkdir.txt", dir);
    plat_window_state_save(st, &tmp);   /* 借位置文件逐级建 probe/ 目录 */
    remove(st);
    bool made = write_bytes(a, "hello", 5) && write_bytes(b, "\x01\x02", 2);
    const char *two[2] = { a, b };
    char **got = NULL;
    bool set = made && plat_clipboard_set_files(two, 2);
    int n = plat_clipboard_get_files(&got);
    EXPECT(set && n == 2 && got && strcmp(got[0], a) == 0 && strcmp(got[1], b) == 0, "附件剪贴板：放入两个文件后读回同样的两个路径");
    plat_paths_free(got, n);
    EXPECT(!plat_clipboard_has_image(), "附件剪贴板：只有文件时没有图片数据");

    chatly_assets_dir(exe, sizeof exe);
    snprintf(asset, sizeof asset, "%s" PSEP "photo_parcel.png", exe);
    bool have_src = true;
    snprintf(src, sizeof src, "%s" PSEP "probe" PSEP NAME_SRC, dir);
    snprintf(saved, sizeof saved, "%s" PSEP "probe" PSEP "saved.png", dir);
    remove(saved);
    have_src = have_src && copy_file(asset, src);
    plat_image orig = { 0 }, back = { 0 };
    have_src = have_src && plat_image_decode_file(src, 0, &orig) == PLAT_IMG_OK;
    printf("测试图片：%s（%dx%d）\n", have_src ? src : asset, orig.w, orig.h);
    EXPECT(have_src, "附件剪贴板：准备测试 PNG");
    bool si = have_src && plat_clipboard_set_image(src);
    EXPECT(si && plat_clipboard_has_image(), "附件剪贴板：放入图片后有图片数据");
    bool sv = si && plat_clipboard_save_image(saved);
    bool dec = sv && plat_image_decode_file(saved, 0, &back) == PLAT_IMG_OK;
    FILE *f = fopen(saved, "rb");
    unsigned char sig[8] = { 0 };
    if (f) { if (fread(sig, 1, 8, f) != 8) memset(sig, 0, 8); fclose(f); }
    EXPECT(dec && back.w == orig.w && back.h == orig.h && sig[0] == 0x89 && sig[1] == 'P',
           "附件剪贴板：存成 PNG 文件，解码尺寸与原图一致");
    printf("存出的 PNG：%dx%d\n", back.w, back.h);
    plat_image_free(&orig);
    plat_image_free(&back);
    got = NULL;
    n = plat_clipboard_get_files(&got);
    EXPECT(si && n == 1 && got && strcmp(got[0], src) == 0, "附件剪贴板：放入图片后也能取到该文件");
    plat_paths_free(got, n);
    EXPECT(!plat_clipboard_save_image(""), "附件剪贴板：空目标路径拒绝");

    plat_clipboard_set_text("清空");   /* clearContents 后只剩文本 */
    got = NULL;
    n = plat_clipboard_get_files(&got);
    EXPECT(!plat_clipboard_has_image() && n == 0 && got == NULL, "附件剪贴板：清空后没有图片、没有文件");
    char sv2[1200];
    snprintf(sv2, sizeof sv2, "%s" PSEP "probe" PSEP "none.png", dir);
    EXPECT(!plat_clipboard_save_image(sv2), "附件剪贴板：没有图片时存 PNG 失败");
    EXPECT(!plat_clipboard_set_files(NULL, 0) && !plat_clipboard_set_image("/nonexistent/x.png"),
           "附件剪贴板：空列表、不存在的图片拒绝");
    plat_paths_free(NULL, 0);
    remove(a);
    remove(b);
    remove(src);
    remove(saved);
    plat_test_use_private_clipboard(false);
}
#endif

static void check_nowindow(void) {
    check_url();
    check_clipboard("无窗口");
    check_attach_logic();

    char dir[1024], want[1024];
    EXPECT(plat_data_dir(dir, sizeof dir) && strcmp(dir, getenv("CHATLY_DATA_DIR")) == 0, "数据目录：CHATLY_DATA_DIR 优先");

    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    plat_core_config(&cfg);
#if defined(_WIN32)
    const char *plat = "windows";
#elif defined(__APPLE__)
    const char *plat = "macos";
#else
    const char *plat = "linux";
#endif
    EXPECT(cfg.wake == plat_core_wake && cfg.wake_user == NULL && cfg.platform && strcmp(cfg.platform, plat) == 0,
           "核心配置：cc_config.wake = plat_core_wake，platform 正确");
    plat_core_wake(NULL);   /* 没有窗口时调用无副作用 */
    plat_wake();

    int dark = plat_system_dark();
    printf("系统深浅色：%d\n", dark);
#if defined(_WIN32) || defined(__APPLE__)
    EXPECT(dark == 0 || dark == 1, "深浅色：可读取系统设置");
#endif

    snprintf(want, sizeof want, "%s/probe/window.txt", dir);
    plat_window_state a = { 120, 80, 1100, 700, true, true }, b;
    EXPECT(plat_window_state_save(want, &a) && plat_window_state_load(want, &b) && b.x == 120 && b.y == 80 &&
               b.width == 1100 && b.height == 700 && b.maximized, "位置文件：在数据目录下逐级建目录、写入、读回");
    remove(want);
    check_mark_downloaded(dir);    /* 各平台都核对（函数内按平台分支） */
#if defined(__APPLE__) || defined(_WIN32)
    check_recorder_args();
#endif
#ifdef _WIN32
    check_recorder(dir);
#endif
#if defined(__APPLE__)
    check_attach_clipboard(dir);   /* 私有命名剪贴板 */
#elif defined(_WIN32)
    /* Windows 的系统剪贴板无法完整恢复文件 / 图片内容，默认只跑纯逻辑部分。经 SSH 运行时进程在自己的服务窗口站里，
     * 剪贴板与桌面用户的不共享，显式设 CHATLY_PROBE_SESSION_CLIPBOARD=1 才跑（022 T052：Windows 剪贴板图片实测）。 */
    if (getenv("CHATLY_PROBE_SESSION_CLIPBOARD") && strcmp(getenv("CHATLY_PROBE_SESSION_CLIPBOARD"), "1") == 0)
        check_attach_clipboard(dir);
    else
        printf("跳过 Windows 附件剪贴板（未设 CHATLY_PROBE_SESSION_CLIPBOARD=1）\n");
#endif
}

/* ---------------- 窗口部分 ---------------- */

static cui_app *g_app;
static volatile double g_posted[16];
static volatile int g_posts;
static int g_theme_calls, g_theme_value = -1;

static void on_theme(bool dark, void *user) {
    (void)user;
    g_theme_calls++;
    g_theme_value = dark ? 1 : 0;
}

static THREAD_RET wake_thread(void *p) {
    (void)p;
    sleep_ms(300);
    for (int i = 0; i < 10; i++) {
        g_posted[i] = now_ms();
        g_posts = i + 1;
        plat_wake();
        sleep_ms(100);
    }
    return 0;
}

static THREAD_RET burst_thread(void *p) {
    (void)p;
    for (int i = 0; i < 1000; i++) plat_wake();
    return 0;
}

/* 跑若干帧直到 until 返回 true 或超时；返回帧数。界面循环是事件驱动的，每帧请求在截止时刻醒来一次，
 * 所以每段至少有“开头一帧 + 截止一帧”，空闲与合并的阈值按此放宽。 */
static int run_frames(double timeout_ms, bool (*until)(void)) {
    double end = now_ms() + timeout_ms;
    int frames = 0;
    while (now_ms() < end && cui_app_frame(g_app)) {
        plat_poll();
        cui_ctx *ui = cui_app_ui(g_app);
        cui_text(ui, "platform probe");
        double left = end - now_ms();
        cui_request_wakeup(ui, left > 0 ? (float)(left / 1000.0) : 0.0f);
        frames++;
        if (until && until()) break;
    }
    return frames;
}

static int g_seen;
static double g_lat[16];
static bool wake_done(void) {
    double t = now_ms();
    while (g_seen < g_posts) { g_lat[g_seen] = t - g_posted[g_seen]; g_seen++; }
    return g_seen >= 10;
}

static int cmpd(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

#if defined(_WIN32)
static volatile HWND g_dialog;
static volatile HWND g_dialog_owner;
static BOOL CALLBACK find_dialog(HWND h, LPARAM lp) {
    (void)lp;
    wchar_t cls[32];
    if (GetClassNameW(h, cls, 32) && wcscmp(cls, L"#32770") == 0 && GetWindowThreadProcessId(h, NULL) &&
        GetWindow(h, GW_OWNER) == (HWND)cui_app_native_window(g_app)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId()) { g_dialog = h; return FALSE; }
    }
    return TRUE;
}
/* 自动化：等对话框出现（属主为本窗口），记录后发“取消”；15 秒没出现就结束进程，避免卡住。 */
static THREAD_RET dialog_thread(void *p) {
    (void)p;
    for (int i = 0; i < 300; i++) {
        g_dialog = NULL;
        EnumWindows(find_dialog, 0);
        if (g_dialog) {
            g_dialog_owner = GetWindow(g_dialog, GW_OWNER);
            sleep_ms(300);   /* 让对话框完成初始化 */
            PostMessageW(g_dialog, WM_COMMAND, IDCANCEL, 0);
            return 0;
        }
        sleep_ms(50);
    }
    printf("失败 文件对话框 15 秒内未出现\n");
    fflush(stdout);
    ExitProcess(3);
    return 0;
}

static void check_dialog(bool save) {
    g_dialog = NULL;
    g_dialog_owner = NULL;
    thread_t t;
    start_thread(&t, dialog_thread);
    char out[1024] = "x";
    plat_file_dialog d = { "探针对话框", "Images", "png;jpg", "探针.png" };
    double t0 = now_ms();
    bool ok = save ? plat_file_save(g_app, &d, out, sizeof out) : plat_file_open(g_app, &d, out, sizeof out);
    double dt = now_ms() - t0;
    join_thread(t);
    printf("%s对话框：弹出到取消 %.0f ms\n", save ? "保存" : "打开", dt);
    EXPECT(g_dialog_owner == (HWND)cui_app_native_window(g_app), save ? "保存对话框：原生对话框弹出，属主为本窗口" : "打开对话框：原生对话框弹出，属主为本窗口");
    EXPECT(!ok && out[0] == 0, save ? "保存对话框：取消返回 false、路径清空" : "打开对话框：取消返回 false、路径清空");
}
#endif

static void check_window(void) {
    set_env("CHATLY_NO_DISTURB", "1");
    g_app = plat_window_create(&(plat_window_desc){ .title = "platform-probe", .width = 640, .height = 420, .min_width = 480,
                                                    .min_height = 320, .state_file = "probe-window.txt", .no_disturb_default = 1 });
    EXPECT(g_app != NULL, "窗口：创建");
    if (!g_app) return;
    EXPECT(plat_no_disturb(), "无干扰：已开启");
    run_frames(300, NULL);
    plat_test_window_info info;
    plat_test_window_info_get(g_app, &info);
    printf("窗口信息：visible=%d focused=%d offscreen=%d no_activate=%d in_taskbar=%d\n", info.visible, info.focused,
           info.offscreen, info.no_activate, info.in_taskbar);
    EXPECT(info.visible && !info.focused && info.offscreen && info.no_activate && !info.in_taskbar,
           "无干扰：已显示、未激活、在所有显示器之外、带不激活标记、不进任务栏");

    /* 跨线程唤醒延迟 */
    thread_t t;
    g_seen = 0;
    g_posts = 0;
    start_thread(&t, wake_thread);
    run_frames(4000, wake_done);
    join_thread(t);
    qsort(g_lat, (size_t)g_seen, sizeof g_lat[0], cmpd);
    double med = g_seen ? g_lat[g_seen / 2] : -1, mx = g_seen ? g_lat[g_seen - 1] : -1;
    printf("唤醒：%d/10，延迟中位 %.2f ms，最大 %.2f ms\n", g_seen, med, mx);
    EXPECT(g_seen == 10 && med <= 16.0, "唤醒：后台线程 10 次全部唤醒，中位延迟 ≤ 16 ms");

    /* 空闲帧（无输入、无唤醒时不轮询） */
    int idle = run_frames(1500, NULL);
    printf("空闲 1.5 秒帧数：%d\n", idle);
    EXPECT(idle <= 3, "空闲：1.5 秒内帧数 ≤ 3");

    /* 合并：1000 次 plat_wake 只触发很少几帧 */
    long posts0 = plat_test_wake_posts();
    start_thread(&t, burst_thread);
    join_thread(t);
    long posts = plat_test_wake_posts() - posts0;   /* 期间没有跑帧（没有 plat_poll 复位），只能投递一次 */
    int burst = run_frames(400, NULL);
    printf("1000 次唤醒后的帧数：%d，实际投递：%ld\n", burst, posts);
    EXPECT(burst >= 1 && burst <= 4, "唤醒合并：1000 次连续唤醒触发 1–4 帧");
    EXPECT(posts == 1, "唤醒合并：1000 次连续唤醒只向系统投递 1 次");

    /* 深浅色通知 → 下一次 plat_poll 回调一次；没有新通知不再回调 */
    plat_on_theme_changed(on_theme, NULL);
    int cur = plat_system_dark();
    plat_test_set_last_dark(cur == 1 ? 0 : 1);
    plat_test_post_theme_notification();
    run_frames(300, NULL);
    EXPECT(g_theme_calls == 1 && g_theme_value == cur, "深浅色：系统通知后回调一次，值为系统当前设置");
    run_frames(200, NULL);
    plat_test_post_theme_notification();   /* 值没变：不回调 */
    run_frames(200, NULL);
    EXPECT(g_theme_calls == 1, "深浅色：值未变化的通知不回调");
    plat_window_set_dark(g_app, true);
    plat_window_set_dark(g_app, false);
    EXPECT(true, "深浅色：标题栏切换调用不崩溃");

    /* 位置记忆：无干扰模式不保存 */
    EXPECT(!plat_window_save_state(g_app), "位置记忆：无干扰模式下不保存");
    /* 越界位置经修正后应用，读回与修正结果一致（会把窗口移到屏幕内，随后移回屏幕外） */
    plat_window_state outside = { 30000, 30000, 700, 460, false, true };
    plat_window_state fixed = plat_test_apply_state(g_app, &outside);
    run_frames(200, NULL);
    cui_window_placement pl;
    cui_app_placement(g_app, &pl);
    printf("越界位置修正：(%d,%d %dx%d) → (%d,%d %dx%d)，读回 (%d,%d %dx%d)\n", outside.x, outside.y, outside.width, outside.height, fixed.x,
           fixed.y, fixed.width, fixed.height, pl.x, pl.y, pl.width, pl.height);
    EXPECT(fixed.has_position && fixed.x < 30000 && pl.x == fixed.x && pl.y == fixed.y && pl.width == fixed.width &&
               pl.height == fixed.height, "位置记忆：越界位置回到可见区域并按修正结果应用");
    plat_test_window_info_get(g_app, &info);
    EXPECT(!info.offscreen && !info.focused, "位置记忆：应用后窗口在显示器内且仍未激活");
    /* 尺寸小于最小值：按最小尺寸应用 */
    plat_window_state small = { fixed.x, fixed.y, 100, 80, false, true };
    plat_window_state fs = plat_test_apply_state(g_app, &small);
    run_frames(200, NULL);
    cui_vec2 sz = cui_app_size(g_app);
    printf("最小尺寸：请求 100x80 → 修正 %dx%d，窗口 %.0fx%.0f\n", fs.width, fs.height, sz.x, sz.y);
    EXPECT(fs.width == 480 && fs.height == 320 && (int)(sz.x + 0.5f) == 480 && (int)(sz.y + 0.5f) == 320,
           "最小尺寸：小于最小值时按最小尺寸");
    /* 直接设成更小：系统按最小尺寸限制 */
    plat__set_size(g_app, 200, 150);   /* 不激活的设置尺寸 */
    run_frames(200, NULL);
    sz = cui_app_size(g_app);
    printf("直接设 200x150 后窗口 %.0fx%.0f\n", sz.x, sz.y);
    EXPECT((int)(sz.x + 0.5f) >= 480 && (int)(sz.y + 0.5f) >= 320, "最小尺寸：系统拒绝缩到最小值以下");
    plat__show_no_disturb(g_app);   /* 移回屏幕外 */
    run_frames(100, NULL);
    plat_test_window_info_get(g_app, &info);
    EXPECT(info.offscreen && !info.focused, "无干扰：移回屏幕外后仍未激活");

    check_clipboard("有窗口");
#if defined(_WIN32)
    check_dialog(false);
    check_dialog(true);
    plat_test_window_info_get(g_app, &info);
    printf("对话框之后：focused=%d\n", info.focused);
#endif
    plat_window_destroy(g_app);
    g_app = NULL;
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "nowindow";
    if (!getenv("CHATLY_DATA_DIR") || !*getenv("CHATLY_DATA_DIR")) {
        char exe[1024], dir[1200];
        if (!chatly_exe_dir(exe, sizeof exe)) snprintf(exe, sizeof exe, ".");
        snprintf(dir, sizeof dir, "%s/probe-data", exe);
        set_env("CHATLY_DATA_DIR", dir);
    }
    if (strcmp(mode, "nowindow") == 0) check_nowindow();
    else if (strcmp(mode, "window") == 0) check_window();
    else { fprintf(stderr, "用法：platform_probe nowindow|window\n"); return 2; }
    printf("{\"mode\":\"%s\",\"pass\":%d,\"fail\":%d}\n", mode, g_pass, g_fail);
    return g_fail ? 1 : 0;
}
