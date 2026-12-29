/* 平台层纯逻辑（022 T093）：链接白名单、窗口位置修正、位置文件格式与读写、环境变量开关、换行转换。
 * 不依赖 CUI 与系统窗口，ui_tests 直接测试（tests/ui_platform_tests.c）。
 *
 * 位置文件格式（UTF-8 文本，每行“键 值”，未知键忽略，便于以后加字段）：
 *     chatly-window 1
 *     x 120
 *     y 80
 *     width 1280
 *     height 770
 *     maximized 0
 * x、y 缺一则视为没有位置（交给系统摆放）；width、height 必须有。 */
#include "platform_common.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* ---------------- 链接白名单 ---------------- */

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static bool has_scheme(const char *url, const char *scheme) {
    size_t n = strlen(scheme);
    for (size_t i = 0; i < n; i++)
        if (lower((unsigned char)url[i]) != scheme[i]) return false;   /* url 更短时 url[i]==0 也会在这里返回 */
    return url[n] == ':';
}

/* 严格 UTF-8：拒绝过长编码、代理区、超出 U+10FFFF 与截断序列 */
static bool utf8_valid(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        unsigned c = *p;
        int n;
        unsigned cp;
        if (c < 0x80) { p++; continue; }
        if (c >= 0xc2 && c <= 0xdf) { n = 1; cp = c & 0x1f; }
        else if (c >= 0xe0 && c <= 0xef) { n = 2; cp = c & 0x0f; }
        else if (c >= 0xf0 && c <= 0xf4) { n = 3; cp = c & 0x07; }
        else return false;
        for (int i = 1; i <= n; i++) {
            if ((p[i] & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (p[i] & 0x3f);
        }
        if ((n == 2 && cp < 0x800) || (n == 3 && (cp < 0x10000 || cp > 0x10ffff)) || (cp >= 0xd800 && cp <= 0xdfff))
            return false;
        p += n + 1;
    }
    return true;
}

bool plat_url_allowed(const char *url) {
    if (!url || !*url) return false;
    size_t len = strlen(url);
    if (len > PLAT_URL_MAX) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 0x20 || c == 0x7f || c == '\\') return false;   /* 控制字符、空白、反斜杠（Windows 会当作 /） */
        if (strchr("\"<>^`{|}", c)) return false;                   /* RFC 3986 不允许出现的字符，系统解析各异 */
    }
    if (!utf8_valid(url)) return false;
    if (has_scheme(url, "http") || has_scheme(url, "https")) {
        const char *p = strchr(url, ':') + 1;
        if (p[0] != '/' || p[1] != '/') return false;
        p += 2;
        /* 主机名非空：第一个字符不能是路径、查询、片段或端口分隔；有 userinfo 时 @ 之后同样要有主机名 */
        if (!*p || *p == '/' || *p == '?' || *p == '#' || *p == ':' || *p == '@') return false;
        size_t auth = strcspn(p, "/?#");
        const char *at = NULL;
        for (size_t i = 0; i < auth; i++)
            if (p[i] == '@') at = p + i;
        if (at && (at + 1 == p + auth || at[1] == ':')) return false;
        return true;
    }
    if (has_scheme(url, "mailto")) {
        if (!url[7]) return false;
        /* 部分邮件客户端支持 attach/attachment 参数直接附加本地文件，拒绝 */
        const char *q = strchr(url, '?');
        for (; q; q = strchr(q + 1, '&')) {
            const char *k = q + 1;
            if (lower((unsigned char)k[0]) == 'a' && lower((unsigned char)k[1]) == 't' &&
                lower((unsigned char)k[2]) == 't' && lower((unsigned char)k[3]) == 'a' &&
                lower((unsigned char)k[4]) == 'c' && lower((unsigned char)k[5]) == 'h')
                return false;
        }
        return true;
    }
    if (has_scheme(url, "tel")) {
        const char *p = url + 4;
        if (!*p) return false;
        for (; *p; p++)
            if (!strchr("0123456789+-.()*#;=pPwWextEXT", *p)) return false;   /* 数字、分隔符、分机号参数 */
        return true;
    }
    return false;
}

/* ---------------- 窗口位置修正 ---------------- */

static long long inter_area(plat_rect a, plat_rect b) {
    long long x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
    long long x1 = (long long)a.x + a.w < (long long)b.x + b.w ? (long long)a.x + a.w : (long long)b.x + b.w;
    long long y1 = (long long)a.y + a.h < (long long)b.y + b.h ? (long long)a.y + a.h : (long long)b.y + b.h;
    return (x1 > x0 && y1 > y0) ? (x1 - x0) * (y1 - y0) : 0;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static float mon_scale(const plat_monitor *m) { return m->scale > 0.01f ? m->scale : 1.0f; }

plat_window_state plat_window_fix(const plat_window_state *saved, const plat_monitor *mons, int n, plat_insets frame,
                                  int min_w, int min_h, int def_w, int def_h) {
    plat_window_state s = saved ? *saved : (plat_window_state){ 0 };
    if (min_w < 1) min_w = 1;
    if (min_h < 1) min_h = 1;
    if (s.width <= 0 || s.height <= 0) { s.width = def_w; s.height = def_h; }
    if (s.width < min_w) s.width = min_w;
    if (s.height < min_h) s.height = min_h;
    if (n <= 0 || !mons) { s.has_position = false; return s; }
    if (n > PLAT_MAX_MONITORS) n = PLAT_MAX_MONITORS;

    int target = 0;
    bool centre = !s.has_position;
    if (s.has_position) {
        /* 以第一块包含左上角的显示器的缩放估算外框；找不到用主显示器 */
        float sc = mon_scale(&mons[0]);
        for (int i = 0; i < n; i++) {
            plat_rect w = mons[i].work;
            if (s.x >= w.x && s.x < w.x + w.w && s.y >= w.y && s.y < w.y + w.h) { sc = mon_scale(&mons[i]); break; }
        }
        plat_rect outer = { s.x - frame.left, s.y - frame.top, (int)(s.width * sc) + frame.left + frame.right,
                            (int)(s.height * sc) + frame.top + frame.bottom };
        long long best = 0;
        for (int i = 0; i < n; i++) {
            long long a = inter_area(outer, mons[i].work);
            if (a > best) { best = a; target = i; }
        }
        if (best == 0) centre = true;   /* 不在任何显示器上：回到主显示器 */
        if (centre) target = 0;
    }

    const plat_monitor *m = &mons[target];
    float sc = mon_scale(m);
    /* 可用区域能容纳的内容区最大逻辑尺寸 */
    int max_w = (int)((m->work.w - frame.left - frame.right) / sc);
    int max_h = (int)((m->work.h - frame.top - frame.bottom) / sc);
    if (s.width > max_w) s.width = max_w > min_w ? max_w : min_w;
    if (s.height > max_h) s.height = max_h > min_h ? max_h : min_h;
    if (!s.has_position) return s;   /* 交给系统摆放，只修正尺寸 */

    int cw = (int)(s.width * sc), ch = (int)(s.height * sc);
    int lo_x = m->work.x + frame.left, hi_x = m->work.x + m->work.w - frame.right - cw;
    int lo_y = m->work.y + frame.top, hi_y = m->work.y + m->work.h - frame.bottom - ch;
    if (centre) {
        s.x = m->work.x + (m->work.w - cw - frame.left - frame.right) / 2 + frame.left;
        s.y = m->work.y + (m->work.h - ch - frame.top - frame.bottom) / 2 + frame.top;
    }
    /* 窗口比可用区域还大（最小尺寸放不下）时左上角对齐，保证标题栏可见 */
    s.x = hi_x < lo_x ? lo_x : clampi(s.x, lo_x, hi_x);
    s.y = hi_y < lo_y ? lo_y : clampi(s.y, lo_y, hi_y);
    return s;
}

/* ---------------- 位置文件 ---------------- */

#define STATE_MAGIC "chatly-window 1"
#define COORD_LIMIT 1000000

int plat_window_state_format(const plat_window_state *s, char *out, size_t cap) {
    if (!s || !out || cap == 0) return -1;
    int n;
    if (s->has_position)
        n = snprintf(out, cap, STATE_MAGIC "\nx %d\ny %d\nwidth %d\nheight %d\nmaximized %d\n", s->x, s->y, s->width,
                     s->height, s->maximized ? 1 : 0);
    else
        n = snprintf(out, cap, STATE_MAGIC "\nwidth %d\nheight %d\nmaximized %d\n", s->width, s->height,
                     s->maximized ? 1 : 0);
    if (n < 0 || (size_t)n >= cap) { out[0] = 0; return -1; }
    return n;
}

/* 解析一个十进制整数（可带负号），整行必须只有这个数。 */
static bool parse_int(const char *p, const char *end, long *v) {
    bool neg = false;
    if (p < end && *p == '-') { neg = true; p++; }
    if (p >= end) return false;
    long x = 0;
    for (; p < end; p++) {
        if (*p < '0' || *p > '9') return false;
        x = x * 10 + (*p - '0');
        if (x > COORD_LIMIT) return false;
    }
    *v = neg ? -x : x;
    return true;
}

bool plat_window_state_parse(const char *text, plat_window_state *out) {
    if (!text || !out) return false;
    size_t ml = strlen(STATE_MAGIC);
    if (strncmp(text, STATE_MAGIC, ml) != 0 || (text[ml] != '\n' && text[ml] != '\r')) return false;
    plat_window_state s = { 0 };
    bool hx = false, hy = false, hw = false, hh = false;
    const char *p = text + ml;
    while (*p) {
        while (*p == '\n' || *p == '\r') p++;
        if (!*p) break;
        const char *eol = p;
        while (*eol && *eol != '\n' && *eol != '\r') eol++;
        const char *sp = memchr(p, ' ', (size_t)(eol - p));
        if (sp) {
            size_t kl = (size_t)(sp - p);
            long v;
            bool ok = parse_int(sp + 1, eol, &v);
#define KEY(k) (kl == sizeof(k) - 1 && memcmp(p, k, kl) == 0)
            if (KEY("x")) { if (!ok) return false; s.x = (int)v; hx = true; }
            else if (KEY("y")) { if (!ok) return false; s.y = (int)v; hy = true; }
            else if (KEY("width")) { if (!ok || v <= 0) return false; s.width = (int)v; hw = true; }
            else if (KEY("height")) { if (!ok || v <= 0) return false; s.height = (int)v; hh = true; }
            else if (KEY("maximized")) { if (!ok || (v != 0 && v != 1)) return false; s.maximized = v == 1; }
#undef KEY
        }
        p = eol;
    }
    if (!hw || !hh) return false;
    s.has_position = hx && hy;
    *out = s;
    return true;
}

#if defined(_WIN32)
static wchar_t *widen(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = malloc((size_t)n * sizeof *w);
    if (w && MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n) <= 0) { free(w); w = NULL; }
    return w;
}
static FILE *open_utf8(const char *path, const wchar_t *mode) {
    wchar_t *w = widen(path);
    FILE *f = w ? _wfopen(w, mode) : NULL;
    free(w);
    return f;
}
static bool make_dir(const char *dir) {
    wchar_t *w = widen(dir);
    bool ok = w && (CreateDirectoryW(w, NULL) || GetLastError() == ERROR_ALREADY_EXISTS);
    free(w);
    return ok;
}
static bool is_dir(const char *dir) {
    wchar_t *w = widen(dir);
    DWORD a = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
    free(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static bool replace_file(const char *from, const char *to) {
    wchar_t *a = widen(from), *b = widen(to);
    bool ok = a && b && MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    free(a);
    free(b);
    return ok;
}
#define SEP_CHARS "\\/"
#else
static FILE *open_utf8(const char *path, const char *mode) { return fopen(path, mode); }
static bool make_dir(const char *dir) { return mkdir(dir, 0700) == 0 || errno == EEXIST; }
static bool is_dir(const char *dir) {
    struct stat st;
    return stat(dir, &st) == 0 && S_ISDIR(st.st_mode);
}
static bool replace_file(const char *from, const char *to) { return rename(from, to) == 0; }
#define SEP_CHARS "/"
#endif

/* 附件（022 T032 / T094）：路径是什么（PLAT_FILE_*）；普通文件时给出大小。Windows 按 UTF-8 转宽字符查（GetFileAttributesExW）；
 * 云端占位、离线文件、设备与目录都不算普通文件 */
int plat_file_kind(const char *path, int64_t *size) {
    if (size) *size = 0;
    if (!path || !*path) return PLAT_FILE_NONE;
#if defined(_WIN32)
    wchar_t *w = widen(path);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    BOOL ok = w && GetFileAttributesExW(w, GetFileExInfoStandard, &fa);
    free(w);
    if (!ok) return PLAT_FILE_NONE;
    if (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return PLAT_FILE_DIR;
    /* 只在云端、要按需取回的占位（RECALL_ON_DATA_ACCESS / RECALL_ON_OPEN）、离线文件与设备不收；已下载到本机的
     * OneDrive 文件同样带重解析点，照常收 */
    if (fa.dwFileAttributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_DEVICE | 0x00400000 /* RECALL_ON_DATA_ACCESS */ | 0x00040000 /* RECALL_ON_OPEN */))
        return PLAT_FILE_OTHER;
    if (size) *size = (int64_t)(((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow);
    return PLAT_FILE_REGULAR;
#else
    struct stat st;
    if (stat(path, &st) != 0) return PLAT_FILE_NONE;
    if (S_ISDIR(st.st_mode)) return PLAT_FILE_DIR;
    if (!S_ISREG(st.st_mode)) return PLAT_FILE_OTHER;
#if defined(SF_DATALESS)
    if (st.st_flags & SF_DATALESS) return PLAT_FILE_OTHER;   /* macOS：iCloud 等已移出本机、只剩占位的文件（T032 复核 L3） */
#endif
    if (size) *size = (int64_t)st.st_size;
    return PLAT_FILE_REGULAR;
#endif
}

/* ---- 临时目录清理（plat_dir_prune） ----
 * 目录不跟随链接（T032 复核修复轮 L1）：dir 本身与它的各级组件、以及遍历到的子目录都不能是符号链接 / 重解析点。
 * POSIX：从 "/"（相对路径从当前目录）起逐级 openat(O_NOFOLLOW)，属主是 root 的链接（macOS 的 /var、/tmp 这类系统链接）
 * 允许在中间组件出现；之后全程按目录 fd 操作（fstatat / openat / unlinkat），路径被换成链接也不会删到别处。
 * Windows：各级组件与子目录都以 FILE_FLAG_OPEN_REPARSE_POINT 打开并核对属性，句柄不带 FILE_SHARE_DELETE 一直握到清理结束
 * （期间这些目录不能被改名或换成连接点）；文件按句柄删（打开的是重解析点本身，删的也是它）。 */
#define PRUNE_DIRS_MAX 256   /* 同时握着的子目录句柄上限；再多的这次不进入 */
typedef struct {
    char *path;   /* POSIX：名字（相对 parent）；Windows：完整路径 */
    int64_t mtime, size;
    int parent;   /* dirs 里的下标；根为 0 */
    intptr_t h;   /* 目录：POSIX fd / Windows HANDLE；文件不用 */
} prune_ent;
typedef struct { prune_ent *v; int n, cap; bool err; } prune_list;

static int prune_push(prune_list *l, const char *path, int64_t mtime, int64_t size, int parent, intptr_t h) {
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 32;
        prune_ent *v = realloc(l->v, (size_t)cap * sizeof *v);
        if (!v) { l->err = true; return -1; }
        l->v = v;
        l->cap = cap;
    }
    char *p = NULL;
    if (path) {
        size_t n = strlen(path);
        p = malloc(n + 1);
        if (!p) { l->err = true; return -1; }
        memcpy(p, path, n + 1);
    }
    l->v[l->n] = (prune_ent){ p, mtime, size, parent, h };
    return l->n++;
}
/* 下载中的部分文件（核心 .part、平台 .chatly-part）：按总量删时不动 */
static bool prune_partial(const char *path) {
    size_t n = strlen(path);
    return (n >= 5 && !strcmp(path + n - 5, ".part")) || (n >= 12 && !strcmp(path + n - 12, ".chatly-part"));
}

#if defined(_WIN32)
static char *narrow(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    char *s = malloc((size_t)n);
    if (s && WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL) <= 0) { free(s); s = NULL; }
    return s;
}
/* 以不跟随重解析点的方式打开目录：是目录且不是重解析点时返回句柄（不带 FILE_SHARE_DELETE）；不存在时 *missing 为真 */
static HANDLE prune_open_dir(const char *path, bool *missing) {
    if (missing) *missing = false;
    wchar_t *w = widen(path);
    HANDLE h = w ? CreateFileW(w, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL)
                 : INVALID_HANDLE_VALUE;
    DWORD e = GetLastError();
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        if (missing) *missing = e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
        return INVALID_HANDLE_VALUE;
    }
    BY_HANDLE_FILE_INFORMATION fi;
    if (!GetFileInformationByHandle(h, &fi) || !(fi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (fi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        CloseHandle(h);
        return INVALID_HANDLE_VALUE;
    }
    return h;
}
/* 根：盘符根 / UNC 共享根之后的每一级都按 prune_open_dir 打开并握住（dirs 里，parent -1）。返回根在 dirs 里的下标，
 * 不存在 -2，有链接或打不开 -1 */
static int prune_open_root(const char *dir, prune_list *dirs) {
    char buf[2048];
    size_t n = strlen(dir);
    if (n >= sizeof buf) return -1;
    memcpy(buf, dir, n + 1);
    for (size_t i = 0; i < n; i++)
        if (buf[i] == '/') buf[i] = '\\';
    while (n > 3 && buf[n - 1] == '\\') buf[--n] = 0;
    size_t start = 0;
    if (n >= 2 && buf[1] == ':') start = n >= 3 && buf[2] == '\\' ? 3 : 2;   /* C:\ */
    else if (n >= 2 && buf[0] == '\\' && buf[1] == '\\') {                   /* \\server\share\ */
        int seps = 0;
        for (start = 2; start < n && seps < 2; start++)
            if (buf[start] == '\\') seps++;
        if (seps < 2) start = n;
    }
    int last = -1;
    for (size_t i = start; i <= n; i++) {
        if (i < n && buf[i] != '\\') continue;
        if (i == start) continue;
        char c = buf[i];
        buf[i] = 0;
        const char *comp = strrchr(buf, '\\');
        comp = comp ? comp + 1 : buf;
        if (!strcmp(comp, "..")) { buf[i] = c; return -1; }
        bool missing = false;
        HANDLE h = prune_open_dir(buf, &missing);
        buf[i] = c;
        if (h == INVALID_HANDLE_VALUE) return missing ? -2 : -1;
        last = prune_push(dirs, NULL, 0, 0, -1, (intptr_t)h);
        if (last < 0) { CloseHandle(h); return -1; }
    }
    if (last < 0) return -1;   /* 盘符根本身不清理 */
    dirs->v[last].path = malloc(n + 1);
    if (!dirs->v[last].path) { dirs->err = true; return -1; }
    memcpy(dirs->v[last].path, buf, n + 1);
    return last;
}
/* 收集 dir 下的文件（递归，不进重解析点目录）；子目录先序记进 dirs（之后倒序删空目录） */
static void prune_walk(int self, prune_list *files, prune_list *dirs, int depth) {
    if (depth > 16) return;
    char pat[2048];
    if (snprintf(pat, sizeof pat, "%s\\*", dirs->v[self].path) >= (int)sizeof pat) return;
    wchar_t *w = widen(pat);
    WIN32_FIND_DATAW fd;
    HANDLE h = w ? FindFirstFileW(w, &fd) : INVALID_HANDLE_VALUE;
    free(w);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        char *name = narrow(fd.cFileName);
        if (!name) continue;
        char path[2048];
        int pn = snprintf(path, sizeof path, "%s\\%s", dirs->v[self].path, name);
        free(name);
        if (pn < 0 || pn >= (int)sizeof path) continue;   /* 路径放不下：跳过，不拿截断的路径去删 */
        bool d = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0, rp = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        if (d && !rp) {
            if (dirs->n >= PRUNE_DIRS_MAX) continue;
            HANDLE dh = prune_open_dir(path, NULL);   /* 列出之后被换成连接点：这里打不开，不进入 */
            if (dh == INVALID_HANDLE_VALUE) continue;
            int k = prune_push(dirs, path, 0, 0, self, (intptr_t)dh);
            if (k < 0) { CloseHandle(dh); continue; }
            prune_walk(k, files, dirs, depth + 1);
        } else if (!d) {
            /* FILETIME：1601 起的 100 ns → Unix 秒 */
            uint64_t t = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
            int64_t mt = (int64_t)(t / 10000000ULL) - 11644473600LL;
            prune_push(files, path, mt, (int64_t)(((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow), self, 0);
        }
        /* 目录重解析点（连接点、目录符号链接）：既不进入也不删除 */
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
/* 按句柄删：打开重解析点本身；是目录（含目录链接）就不删 */
static bool prune_unlink(const prune_list *dirs, const prune_ent *f) {
    (void)dirs;
    wchar_t *w = widen(f->path);
    HANDLE h = w ? CreateFileW(w, DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL)
                 : INVALID_HANDLE_VALUE;
    free(w);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION fi;
    bool ok = false;
    if (GetFileInformationByHandle(h, &fi) && !(fi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        FILE_DISPOSITION_INFO di = { TRUE };
        ok = SetFileInformationByHandle(h, FileDispositionInfo, &di, sizeof di) != 0;
    }
    CloseHandle(h);
    return ok;
}
static void prune_close(prune_ent *d) {
    if (d->h) CloseHandle((HANDLE)d->h);
    d->h = 0;
}
/* 关掉句柄后删（不空时失败，正好保留；此刻被换成连接点时 RemoveDirectoryW 删的是连接点本身） */
static void prune_rmdir(prune_list *dirs, int i) {
    prune_close(&dirs->v[i]);
    wchar_t *w = widen(dirs->v[i].path);
    if (w) RemoveDirectoryW(w);
    free(w);
}
#else
/* 根：逐级 openat(O_NOFOLLOW)；中间组件是 root 的链接时才跟随。返回根 fd，不存在 -2，有链接或打不开 -1 */
static int prune_open_root(const char *dir) {
    char buf[2048];
    size_t n = strlen(dir);
    if (n >= sizeof buf) return -1;
    memcpy(buf, dir, n + 1);
    int fd = open(buf[0] == '/' ? "/" : ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return -1;
    char *save = NULL, *comp = strtok_r(buf, "/", &save);
    if (!comp) { close(fd); return -1; }   /* "/" 本身不清理 */
    while (comp) {
        char *next = strtok_r(NULL, "/", &save);
        if (!strcmp(comp, "..")) { close(fd); return -1; }
        if (strcmp(comp, ".") != 0) {
            int nfd = openat(fd, comp, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            int e = errno;
            if (nfd < 0 && next && (e == ELOOP || e == ENOTDIR)) {
                struct stat st;
                if (fstatat(fd, comp, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode) && st.st_uid == 0)
                    nfd = openat(fd, comp, O_RDONLY | O_DIRECTORY | O_CLOEXEC);   /* 系统自带的链接 */
                e = errno;
            }
            close(fd);
            if (nfd < 0) return e == ENOENT ? -2 : -1;
            fd = nfd;
        }
        comp = next;
    }
    return fd;
}
static void prune_walk(int self, prune_list *files, prune_list *dirs, int depth) {
    if (depth > 16) return;
    int dfd = (int)dirs->v[self].h;
    int dup_fd = dup(dfd);
    DIR *d = dup_fd >= 0 ? fdopendir(dup_fd) : NULL;
    if (!d) {
        if (dup_fd >= 0) close(dup_fd);
        files->err = true;   /* 列不出来：这次不删（总量算不准） */
        return;
    }
    rewinddir(d);
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        struct stat st;
        if (fstatat(dfd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (dirs->n >= PRUNE_DIRS_MAX) continue;
            int cfd = openat(dfd, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);   /* 刚被换成链接：打不开，不进入 */
            if (cfd < 0) continue;
            int k = prune_push(dirs, e->d_name, 0, 0, self, cfd);
            if (k < 0) { close(cfd); continue; }
            prune_walk(k, files, dirs, depth + 1);
        } else prune_push(files, e->d_name, (int64_t)st.st_mtime, (int64_t)st.st_size, self, 0);   /* 链接本身当文件 */
    }
    closedir(d);
}
/* 相对所在目录的 fd 删：名字此刻是链接也只删链接本身 */
static bool prune_unlink(const prune_list *dirs, const prune_ent *f) { return unlinkat((int)dirs->v[f->parent].h, f->path, 0) == 0; }
static void prune_close(prune_ent *d) {
    if (d->h >= 0) close((int)d->h);
    d->h = -1;
}
static void prune_rmdir(prune_list *dirs, int i) {
    prune_close(&dirs->v[i]);
    (void)unlinkat((int)dirs->v[dirs->v[i].parent].h, dirs->v[i].path, AT_REMOVEDIR);   /* 不空时失败，正好保留 */
}
#endif

static int prune_cmp(const void *a, const void *b) {
    const prune_ent *x = a, *y = b;
    if (x->mtime != y->mtime) return x->mtime < y->mtime ? -1 : 1;
    if (x->parent != y->parent) return x->parent < y->parent ? -1 : 1;
    return strcmp(x->path, y->path);
}

int plat_dir_prune(const char *dir, int64_t max_age_s, int64_t max_bytes, int64_t keep_recent_s) {
    if (!dir || !*dir) return -1;
    prune_list files = { 0 }, dirs = { 0 };
#if defined(_WIN32)
    int root = prune_open_root(dir, &dirs);
#else
    int rfd = prune_open_root(dir), root = -1;
    if (rfd >= 0) {
        root = prune_push(&dirs, NULL, 0, 0, -1, rfd);
        if (root < 0) close(rfd);
    } else root = rfd;
#endif
    int removed = 0;
    if (root == -2) removed = 0;   /* 不存在 */
    else if (root < 0) removed = -1;
    else {
        prune_walk(root, &files, &dirs, 0);
        if (files.err || dirs.err) removed = -1;   /* 没列全：不按不完整的清单删 */
        else {
            int64_t now = (int64_t)time(NULL), total = 0;
            if (files.n > 1) qsort(files.v, (size_t)files.n, sizeof *files.v, prune_cmp);   /* 最旧的在前 */
            for (int i = 0; i < files.n; i++) {
                if (max_age_s >= 0 && files.v[i].mtime < now - max_age_s && prune_unlink(&dirs, &files.v[i])) {
                    removed++;
                    files.v[i].size = -1;   /* 已删 */
                } else total += files.v[i].size;
            }
            for (int i = 0; max_bytes >= 0 && total > max_bytes && i < files.n; i++) {
                if (files.v[i].size < 0 || (keep_recent_s > 0 && files.v[i].mtime > now - keep_recent_s) || prune_partial(files.v[i].path))
                    continue;
                if (prune_unlink(&dirs, &files.v[i])) {
                    removed++;
                    total -= files.v[i].size;
                }
            }
            for (int i = dirs.n - 1; i > root; i--) prune_rmdir(&dirs, i);   /* 先序记下的：倒序即子目录在父目录之前 */
        }
    }
    for (int i = 0; i < dirs.n; i++) {
        prune_close(&dirs.v[i]);
        free(dirs.v[i].path);
    }
    for (int i = 0; i < files.n; i++) free(files.v[i].path);
    free(files.v);
    free(dirs.v);
    return removed;
}

int plat_installer_args(const char *install_dir, bool writable, char *out, size_t cap) {
    if (!out || cap == 0) return -1;
    size_t dl = install_dir ? strlen(install_dir) : 0;
    if (dl == 0 || strchr(install_dir, '"')) writable = false;
    int n;
    if (writable) {
        while (dl > 3 && (install_dir[dl - 1] == '\\' || install_dir[dl - 1] == '/')) dl--;
        n = snprintf(out, cap, "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS /DIR=\"%.*s\" /RELAUNCH=1", (int)dl, install_dir);
    } else n = snprintf(out, cap, "/CLOSEAPPLICATIONS /RELAUNCH=1");
    if (n < 0 || (size_t)n >= cap) {
        out[0] = 0;
        return -1;
    }
    return n;
}

bool plat_rmdir_empty(const char *dir) {
    if (!dir || !*dir) return false;
#if defined(_WIN32)
    HANDLE h = prune_open_dir(dir, NULL);   /* 是连接点 / 目录链接时打不开：不删 */
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    wchar_t *w = widen(dir);
    bool ok = w && RemoveDirectoryW(w);
    free(w);
    return ok;
#else
    return rmdir(dir) == 0;   /* 链接：ENOTDIR */
#endif
}

bool plat_mkdirs(const char *dir) {
    if (!dir || !*dir) return false;
    size_t n = strlen(dir);
    char *buf = malloc(n + 1);
    if (!buf) return false;
    memcpy(buf, dir, n + 1);
    /* 逐级创建，中间层级失败不算错：UNC（\\server\share）、\\?\ 前缀、盘符和无权限的上级目录本来就建不了，
     * 只要最终目录存在且确实是目录即可（同名文件不算） */
    for (size_t i = 1; i < n; i++) {
        if (strchr(SEP_CHARS, buf[i])) {
            char c = buf[i];
            buf[i] = 0;
            if (!(i == 2 && buf[1] == ':')) (void)make_dir(buf);
            buf[i] = c;
        }
    }
    free(buf);
    (void)make_dir(dir);
    return is_dir(dir);
}

bool plat_window_state_load(const char *path, plat_window_state *out) {
    if (!path) return false;
#if defined(_WIN32)
    FILE *f = open_utf8(path, L"rb");
#else
    FILE *f = open_utf8(path, "rb");
#endif
    if (!f) return false;
    char buf[PLAT_STATE_MAX + 1];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    if (n == 0 || n > PLAT_STATE_MAX) return false;   /* 空文件或超长都视为无效 */
    buf[n] = 0;
    if (strlen(buf) != n) return false;               /* 含 NUL 字节 */
    return plat_window_state_parse(buf, out);
}

bool plat_window_state_save(const char *path, const plat_window_state *s) {
    if (!path || !s) return false;
    char text[256];
    int n = plat_window_state_format(s, text, sizeof text);
    if (n < 0) return false;
    size_t pl = strlen(path);
    char *dir = malloc(pl + 1), *tmp = malloc(pl + 8);
    if (!dir || !tmp) { free(dir); free(tmp); return false; }
    memcpy(dir, path, pl + 1);
    char *slash = NULL;
    for (char *p = dir; *p; p++)
        if (strchr(SEP_CHARS, *p)) slash = p;
    bool ok = true;
    if (slash && slash != dir) { *slash = 0; ok = plat_mkdirs(dir); }
    snprintf(tmp, pl + 8, "%s.tmp", path);
    if (ok) {
#if defined(_WIN32)
        FILE *f = open_utf8(tmp, L"wb");
#else
        FILE *f = open_utf8(tmp, "wb");
#endif
        ok = f != NULL;
        if (f) {
            ok = fwrite(text, 1, (size_t)n, f) == (size_t)n;
            ok = (fclose(f) == 0) && ok;
        }
        if (ok) ok = replace_file(tmp, path);
        if (!ok) remove(tmp);
    }
    free(dir);
    free(tmp);
    return ok;
}

/* 删除普通文件（UTF-8 路径；Windows 走宽字符，stdio remove 按 ANSI 代码页会在非 ASCII 用户目录下删不掉）。不存在也算成功 */
bool plat_remove_file(const char *path) {
    if (!path || !*path) return false;
#if defined(_WIN32)
    wchar_t *w = widen(path);
    bool ok = w && (DeleteFileW(w) || GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND);
    free(w);
    return ok;
#else
    return unlink(path) == 0 || errno == ENOENT;
#endif
}

/* ---------------- 环境变量开关 ---------------- */

static bool ieq(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if (lower((unsigned char)*a) != *b) return false;
    return *a == 0 && *b == 0;
}

int plat_env_flag_value(const char *v, int def) {
    if (!v || !*v) return def;
    if (ieq(v, "1") || ieq(v, "true") || ieq(v, "yes") || ieq(v, "on")) return 1;
    if (ieq(v, "0") || ieq(v, "false") || ieq(v, "no") || ieq(v, "off")) return 0;
    return def;
}

/* ---------------- 换行转换 ---------------- */

char *plat_text_lf_to_crlf(const char *s) {
    if (!s) return NULL;
    size_t n = 0, extra = 0;
    for (; s[n]; n++)
        if (s[n] == '\n' && (n == 0 || s[n - 1] != '\r')) extra++;
    char *out = malloc(n + extra + 1);
    if (!out) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\n' && (i == 0 || s[i - 1] != '\r')) out[o++] = '\r';
        out[o++] = s[i];
    }
    out[o] = 0;
    return out;
}

void plat_text_crlf_to_lf(char *s) {
    if (!s) return;
    char *o = s;
    for (const char *p = s; *p; p++) {
        if (*p == '\r') {
            *o++ = '\n';
            if (p[1] == '\n') p++;
        } else {
            *o++ = *p;
        }
    }
    *o = 0;
}
