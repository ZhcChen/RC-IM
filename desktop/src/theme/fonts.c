#include "fonts.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <glob.h>
#endif
#endif

static bool select_ttc_face(unsigned char *p, size_t size, int index) {
    if (size < 16) return false;
    if (memcmp(p, "ttcf", 4) != 0) return true;   /* 普通字体文件 */
    uint32_t n = (uint32_t)p[8] << 24 | (uint32_t)p[9] << 16 | (uint32_t)p[10] << 8 | p[11];
    if (index < 0 || (uint32_t)index >= n || 12 + 4 * (size_t)n > size) return false;
    memcpy(p + 12, p + 12 + 4 * (size_t)index, 4);
    return true;
}

#if defined(_WIN32)
static wchar_t *utf8_to_wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = malloc(sizeof(wchar_t) * (size_t)n);
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

cui_font chatly_font_load_face(cui_ctx *ui, const char *path, int index) {
    wchar_t *wp = utf8_to_wide(path);
    if (!wp) return -1;
    HANDLE f = CreateFileW(wp, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wp);
    if (f == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart < 16) { CloseHandle(f); return -1; }
    /* PAGE_WRITECOPY + FILE_MAP_COPY：写时复制，只复制被改动的首页 */
    HANDLE m = CreateFileMappingW(f, NULL, PAGE_WRITECOPY, 0, 0, NULL);
    CloseHandle(f);
    if (!m) return -1;
    unsigned char *p = MapViewOfFile(m, FILE_MAP_COPY, 0, 0, 0);
    CloseHandle(m);
    if (!p) return -1;
    size_t size = (size_t)sz.QuadPart;
    if (!select_ttc_face(p, size, index)) { UnmapViewOfFile(p); return -1; }
    cui_font font = cui_font_load_memory(ui, p, size, false);
    if (font < 0) UnmapViewOfFile(p);
    return font;
}
#else
cui_font chatly_font_load_face(cui_ctx *ui, const char *path, int index) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 16) { close(fd); return -1; }
    size_t size = (size_t)st.st_size;
    unsigned char *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return -1;
    if (!select_ttc_face(p, size, index)) { munmap(p, size); return -1; }
    cui_font font = cui_font_load_memory(ui, p, size, false);
    if (font < 0) munmap(p, size);
    return font;
}
#endif

#if defined(__APPLE__)
static void load_macos(cui_ctx *ui, chatly_fonts *o) {
    char pingfang[1024] = "";
    glob_t g;
    if (glob("/System/Library/AssetsV2/com_apple_MobileAsset_Font*/*/AssetData/PingFang.ttc", 0, NULL, &g) == 0) {
        if (g.gl_pathc > 0) snprintf(pingfang, sizeof pingfang, "%s", g.gl_pathv[0]);
        globfree(&g);
    }
    if (!pingfang[0] && access("/System/Library/Fonts/PingFang.ttc", R_OK) == 0)
        snprintf(pingfang, sizeof pingfang, "/System/Library/Fonts/PingFang.ttc");
    cui_font r = -1, m = -1, s = -1;
    if (pingfang[0]) {   /* 3 SC Regular · 7 SC Medium · 11 SC Semibold */
        r = chatly_font_load_face(ui, pingfang, 3);
        m = chatly_font_load_face(ui, pingfang, 7);
        s = chatly_font_load_face(ui, pingfang, 11);
    }
    const char *hira = "/System/Library/Fonts/Hiragino Sans GB.ttc";   /* 0 W3 · 2 W6 */
    if (r < 0) r = chatly_font_load_face(ui, hira, 0);
    if (s < 0) s = chatly_font_load_face(ui, hira, 2);
    if (m < 0) m = s;
    /* 英文正文用系统 SF（SFNS 为可变字体，stb_truetype 取默认实例即 Regular），中文回退到苹方 */
    const char *sfns = "/System/Library/Fonts/SFNS.ttf";
    cui_font sf = access(sfns, R_OK) == 0 ? cui_font_load_file(ui, sfns) : -1;
    if (sf >= 0 && r >= 0) { cui_font_add_fallback(ui, sf, r); r = sf; o->regular_is_sf = true; }
    /* 半粗体：SF 只有可变字体，stb_truetype 取不到 600 字重 → 拉丁字母用 SF Regular 合成加粗 + 字距，
     * 宽度按 Chrome 实测（-apple-system 600 15px）校准；中文回退到苹方 Semibold（真字重）。 */
    cui_font sf_semi = sf >= 0 ? cui_font_load_file(ui, sfns) : -1;
    if (sf_semi >= 0 && s >= 0) { cui_font_add_fallback(ui, sf_semi, s); s = sf_semi; o->semibold_synth = true; }
    o->regular = r; o->medium = m; o->semibold = s;
}
#endif

#if defined(_WIN32)
/* Windows：拉丁用 Segoe UI（Regular / Semibold），中文回落微软雅黑（Regular / Bold），日文再回落 Yu Gothic UI。 */
static void load_windows(cui_ctx *ui, chatly_fonts *o) {
    char dir[MAX_PATH] = "C:\\Windows\\Fonts";
    const char *win = getenv("WINDIR");
    if (win && *win) snprintf(dir, sizeof dir, "%s\\Fonts", win);
    char p[MAX_PATH + 64];
#define FONT(name, idx) (snprintf(p, sizeof p, "%s\\%s", dir, name), chatly_font_load_face(ui, p, idx))
    cui_font seg_r = FONT("segoeui.ttf", 0);
    cui_font seg_s = FONT("seguisb.ttf", 0);
    cui_font yh_r = FONT("msyh.ttc", 0);
    cui_font yh_b = FONT("msyhbd.ttc", 0);
    cui_font yu_r = FONT("YuGothR.ttc", 0);
    cui_font yu_b = FONT("YuGothB.ttc", 0);
#undef FONT
    cui_font r = seg_r >= 0 ? seg_r : yh_r;
    cui_font s = seg_s >= 0 ? seg_s : yh_b;
    if (r >= 0) {
        if (r != yh_r && yh_r >= 0) cui_font_add_fallback(ui, r, yh_r);
        if (yu_r >= 0) cui_font_add_fallback(ui, r, yu_r);
    }
    if (s >= 0) {
        if (s != yh_b && yh_b >= 0) cui_font_add_fallback(ui, s, yh_b);
        if (yu_b >= 0) cui_font_add_fallback(ui, s, yu_b);
    }
    o->regular = r; o->medium = s; o->semibold = s;
}
#endif

void chatly_fonts_load(cui_ctx *ui, chatly_fonts *out) {
    memset(out, 0, sizeof *out);
    out->regular = out->medium = out->semibold = -1;
#if defined(__APPLE__)
    load_macos(ui, out);
#elif defined(_WIN32)
    load_windows(ui, out);
#else
    (void)ui;   /* Linux 只保持可编译：使用 CUI 内嵌字体 */
#endif
}
