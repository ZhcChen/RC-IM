/* 本机偏好（见 prefs.h，022 T086）。 */
#include "prefs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fileio.h"
#include "json.h"
#include "net.h"
#include "thread.h"
#include "utf8.h"

#define PREFS_FILE_MAX (256 * 1024)       /* 应用级文件读写上限 */
#define ACCT_FILE_MAX (4 * 1024 * 1024)   /* 账号级文件读写上限 */
#define CHAT_STATE_MAX (16 * 1024)        /* 单个会话本地状态 */
#define CHAT_STATE_DEPTH 32               /* 单个会话本地状态的嵌套层数（放进文件后再加 2 层，远低于 CJ_MAX_DEPTH） */
#define ROOM_ID_MAX 256

/* 公开的代理模式取值与网络层一致，直接传给 cc_net 配置 */
typedef char cc_proxy_mode_matches[(CC_PROXY_MODE_AUTO == CC_PROXY_AUTO && CC_PROXY_MODE_MANUAL == CC_PROXY_MANUAL &&
                                    CC_PROXY_MODE_DIRECT == CC_PROXY_DIRECT) ? 1 : -1];

/* ================================================================ 取值表与校验 */

static const char *k_theme[] = { "system", "light", "dark", NULL };
static const char *k_font[] = { "small", "standard", "large", "extra_large", NULL };
static const char *k_proxy[] = { "auto", "manual", "direct", NULL };
static const char *k_send[] = { "enter", "mod_enter", NULL };
/* 顺序与 ui-v4/shared/accents.js、V4Tokens.accents 一致 */
static const char *k_accent[] = { "telegram", "chatly", "violet", "pink", "orange", "green", "indigo", "rose", "graphite", NULL };
static const char *k_sound[] = { "system", "drop", "bell", "tap", NULL };

static int index_of(const char *const *tab, const char *s) {
    if (!s) return -1;
    for (int i = 0; tab[i]; i++)
        if (strcmp(tab[i], s) == 0) return i;
    return -1;
}

static bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_alnum(char c) { return is_alpha(c) || is_digit(c); }
static bool is_hex(char c) { return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

static bool terminated(const char *s, size_t cap) { return memchr(s, 0, cap) != NULL; }

/* 语言标签：空串（跟随系统），或 2–3 个字母后跟若干段 "-" + 1–8 个字母数字（es、zh-Hans、es-419），总长 ≤ 15 */
static bool lang_ok(const char *s) {
    size_t n = strlen(s);
    if (n == 0) return true;
    if (n > 15) return false;
    size_t i = 0;
    while (i < n && is_alpha(s[i])) i++;
    if (i < 2 || i > 3) return false;
    while (i < n) {
        if (s[i] != '-') return false;
        size_t b = ++i;
        while (i < n && is_alnum(s[i])) i++;
        if (i - b < 1 || i - b > 8) return false;
    }
    return true;
}

/* 主机名（点分的标签，每段 1–63 个字母数字或 '-'，不以 '-' 开头结尾）、IPv4（同样满足主机名规则）或 [IPv6]。
 * 不允许端口（端口单独填），否则 Windows 拼代理串时会成为 host:port:port */
/* 点分十进制 IPv4（每段 0–255、不带前导零） */
static bool ipv4_ok(const char *s, size_t n) {
    int parts = 0;
    size_t i = 0;
    while (i <= n && parts < 4) {
        size_t b = i;
        int v = 0;
        while (i < n && s[i] >= '0' && s[i] <= '9' && i - b < 3) v = v * 10 + (s[i++] - '0');
        if (i == b || v > 255 || (i - b > 1 && s[b] == '0')) return false;
        parts++;
        if (i == n || parts == 4) break; /* 第 4 段之后不能再有 '.' */
        if (s[i] != '.') return false;
        i++;
    }
    return parts == 4 && i == n;
}

/* IPv6 文本（RFC 4291 2.2）：8 组 1–4 位十六进制，最多一个 ::，最后可以是 IPv4 */
static bool ipv6_ok(const char *s, size_t n) {
    int groups = 0;
    bool gap = false;
    size_t i = 0;
    if (n >= 2 && s[0] == ':' && s[1] == ':') {
        gap = true;
        i = 2;
        if (i == n) return true;
    } else if (n >= 1 && s[0] == ':') {
        return false;
    }
    while (i < n) {
        size_t b = i;
        while (i < n && is_hex(s[i]) && i - b < 5) i++;
        if (i < n && s[i] == '.') { /* 结尾的 IPv4 占两组 */
            if (!ipv4_ok(s + b, n - b)) return false;
            groups += 2;
            i = n;
            break;
        }
        if (i == b || i - b > 4) return false;
        groups++;
        if (i == n) break;
        if (s[i] != ':') return false;
        i++;
        if (i < n && s[i] == ':') {
            if (gap) return false;
            gap = true;
            i++;
            if (i == n) break;
        } else if (i == n) {
            return false; /* 以单个 : 结尾 */
        }
    }
    return gap ? groups <= 7 : groups == 8;
}

static bool host_ok(const char *s) {
    size_t n = strlen(s);
    if (n == 0 || n > 253) return false;
    if (s[0] == '[') {
        if (n < 4 || s[n - 1] != ']') return false;
        return ipv6_ok(s + 1, n - 2);
    }
    size_t label = 0;
    for (size_t i = 0; i <= n; i++) {
        char c = s[i];
        if (c == '.' || c == 0) {
            if (label == 0 || label > 63 || s[i - 1] == '-') return false;
            label = 0;
            continue;
        }
        if (!(is_alnum(c) || c == '-')) return false;
        if (label == 0 && c == '-') return false;
        label++;
    }
    return true;
}

static bool text_ok(const char *s) {
    size_t n = strlen(s);
    if (!cc_utf8_valid((const uint8_t *)s, n)) return false;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)s[i] < 0x20 || s[i] == 0x7f) return false;
    return true;
}

/* 下载目录：空串（系统下载目录），或绝对路径（/…、X:\…、X:/…、\\server\…），不含控制字符与 Windows 不允许的 * ? < > | " */
static bool dir_ok(const char *s) {
    if (!*s) return true;
    if (!text_ok(s) || strpbrk(s, "*?<>|\"")) return false;
    /* \\.\ 、//./ 设备路径，以及服务器名为 . 或 .. 的 UNC 不收（\\?\ 已因 ? 被拒）；逐个短路判断，不读过结尾 */
    if ((s[0] == '/' || s[0] == '\\') && (s[1] == '/' || s[1] == '\\') && s[2] == '.') {
        size_t k = s[3] == '.' ? 4 : 3;
        if (s[k] == 0 || s[k] == '/' || s[k] == '\\') return false;
    }
    bool posix_abs = s[0] == '/';
    bool drive = is_alpha(s[0]) && s[1] == ':' && (s[2] == '\\' || s[2] == '/');
    bool unc = s[0] == '\\' && s[1] == '\\' && s[2] && s[2] != '\\';
    return posix_abs || drive || unc;
}

void cc_prefs_defaults(cc_app_prefs *p) {
    if (!p) return;
    memset(p, 0, sizeof *p);
    p->theme = CC_THEME_SYSTEM;
    snprintf(p->accent, sizeof p->accent, "%s", k_accent[0]);
    p->font_scale = CC_FONT_STANDARD;
    p->proxy_mode = CC_PROXY_MODE_AUTO;
    p->send_key = CC_SEND_ENTER;
    p->notify = true;
    p->notify_preview = false; /* 与移动端一致：默认不在通知里显示正文 */
    p->notify_sound = true;
    snprintf(p->notify_sound_name, sizeof p->notify_sound_name, "%s", k_sound[0]);
    p->badge_count = true;
    p->dock_bounce = true;
    p->menu_bar_icon = true;
    for (int t = 0; t < 4; t++) {
        p->auto_dl[t][0] = true;
        p->auto_dl[t][1] = t == CC_AD_IMAGE || t == CC_AD_VOICE;
    }
    p->auto_dl_max_mb = 20;
    p->emoji_anim = true;
    p->typing_status = true;
}

bool cc_prefs_auto_download(const cc_app_prefs *p, int media, bool is_group, uint64_t size_bytes) {
    if (!p || media < CC_AD_IMAGE || media > CC_AD_FILE || !p->auto_dl[media][is_group ? 1 : 0]) return false;
    if (p->auto_dl_max_mb <= 0) return true;
    return size_bytes > 0 && size_bytes <= (uint64_t)p->auto_dl_max_mb * 1024u * 1024u;
}

/* 整体校验（写入前）；不合法返回 false */
static bool prefs_valid(const cc_app_prefs *p) {
    if (!terminated(p->language, sizeof p->language) || !terminated(p->accent, sizeof p->accent) ||
        !terminated(p->proxy_host, sizeof p->proxy_host) || !terminated(p->notify_sound_name, sizeof p->notify_sound_name) ||
        !terminated(p->download_dir, sizeof p->download_dir))
        return false;
    if (!lang_ok(p->language)) return false;
    if (p->theme < 0 || p->theme > CC_THEME_DARK) return false;
    if (index_of(k_accent, p->accent) < 0) return false;
    if (p->font_scale < 0 || p->font_scale > CC_FONT_XLARGE) return false;
    if (p->proxy_mode < 0 || p->proxy_mode > CC_PROXY_MODE_DIRECT) return false;
    /* 手动代理必须给出可用的地址；其他模式下保留用户上次填写的地址（可为空） */
    if (p->proxy_mode == CC_PROXY_MODE_MANUAL && (!host_ok(p->proxy_host) || p->proxy_port < 1 || p->proxy_port > 65535))
        return false;
    if (p->proxy_host[0] && !host_ok(p->proxy_host)) return false;
    if (p->proxy_port < 0 || p->proxy_port > 65535) return false;
    if (p->send_key < 0 || p->send_key > CC_SEND_MOD_ENTER) return false;
    if (index_of(k_sound, p->notify_sound_name) < 0) return false;
    if (!dir_ok(p->download_dir)) return false;
    if (p->auto_dl_max_mb < 0 || p->auto_dl_max_mb > 4096) return false;
    return true;
}

static uint32_t diff(const cc_app_prefs *a, const cc_app_prefs *b) {
    uint32_t m = 0;
    if (strcmp(a->language, b->language)) m |= CC_PREF_LANGUAGE;
    if (a->theme != b->theme) m |= CC_PREF_THEME;
    if (strcmp(a->accent, b->accent)) m |= CC_PREF_ACCENT;
    if (a->font_scale != b->font_scale) m |= CC_PREF_FONT;
    if (a->proxy_mode != b->proxy_mode || strcmp(a->proxy_host, b->proxy_host) || a->proxy_port != b->proxy_port)
        m |= CC_PREF_PROXY;
    if (a->send_key != b->send_key) m |= CC_PREF_SEND_KEY;
    if (a->resident != b->resident) m |= CC_PREF_RESIDENT;
    if (a->notify != b->notify || a->notify_preview != b->notify_preview || a->notify_sound != b->notify_sound ||
        a->group_mentions_only != b->group_mentions_only || strcmp(a->notify_sound_name, b->notify_sound_name) ||
        a->badge_count != b->badge_count || a->badge_include_muted != b->badge_include_muted ||
        a->dock_bounce != b->dock_bounce)
        m |= CC_PREF_NOTIFY;
    if (strcmp(a->download_dir, b->download_dir)) m |= CC_PREF_DOWNLOAD_DIR;
    if (a->menu_bar_icon != b->menu_bar_icon) m |= CC_PREF_MENU_BAR;
    if (memcmp(a->auto_dl, b->auto_dl, sizeof a->auto_dl) || a->auto_dl_max_mb != b->auto_dl_max_mb) m |= CC_PREF_AUTO_DOWNLOAD;
    if (a->emoji_anim != b->emoji_anim) m |= CC_PREF_EMOJI_ANIM;
    if (a->typing_status != b->typing_status) m |= CC_PREF_TYPING_STATUS;
    return m;
}

/* ================================================================ JSON 辅助 */

/* 键名是不含 \u0000 的普通字符串（含 \u0000 的键无法原样写回，读取时忽略） */
static const char *plain_key(const cj_val *k) {
    const char *s = cj_get_str(k);
    return s && strlen(s) == cj_get_len(k) ? s : NULL;
}

static void get_bool(const cj_val *o, const char *k, bool *dst) {
    const cj_val *v = cj_obj_get(o, k);
    if (cj_is_bool(v)) *dst = cj_get_bool(v);
}

static void get_enum(const cj_val *o, const char *k, const char *const *tab, int *dst) {
    const cj_val *v = cj_obj_get(o, k);
    if (!cj_is_str(v) || strlen(cj_get_str(v)) != cj_get_len(v)) return;
    int i = index_of(tab, cj_get_str(v));
    if (i >= 0) *dst = i;
}

static void get_text(const cj_val *o, const char *k, char *dst, size_t cap, bool (*ok)(const char *)) {
    const cj_val *v = cj_obj_get(o, k);
    if (!cj_is_str(v)) return;
    size_t n = cj_get_len(v);
    const char *s = cj_get_str(v);
    if (n >= cap || strlen(s) != n || !ok(s)) return; /* 太长、含 \u0000、取值不合法：保持默认 */
    memcpy(dst, s, n + 1);
}

static bool accent_ok(const char *s) { return index_of(k_accent, s) >= 0; }
static bool sound_ok(const char *s) { return index_of(k_sound, s) >= 0; }
static bool host_or_empty(const char *s) { return !*s || host_ok(s); }

/* 写出 orig 对象里 known 之外的键（原样保留不认识的字段；含 \u0000 的键丢弃） */
static void write_unknown(cj_writer *w, const cj_val *orig, const char *const *known) {
    size_t n = cj_obj_size(orig);
    for (size_t i = 0; i < n; i++) {
        const char *k = plain_key(cj_obj_key_at(orig, i));
        if (!k || index_of(known, k) >= 0) continue;
        cj_w_key(w, k);
        cj_w_val(w, cj_obj_val_at(orig, i));
    }
}

/* 读文件：0 成功；1 不存在；其他为读不了（权限、I/O、内存）——这时不能当作“没有设置”，否则下次写入会覆盖原文件 */
static int read_file(const char *path, size_t max, char **data, size_t *n) {
    *data = NULL;
    *n = 0;
    int rc = cc_file_read_all(path, max, data, n);
    if (rc == 0 || rc == CC_ERR_TOO_BIG) return rc;
    free(*data);
    *data = NULL;
    return cc_path_exists(path) ? rc : 1;
}

/* ================================================================ 应用级 */

static const char *k_top_keys[] = { "language", "theme", "accent", "font_scale", "proxy", "send_key", "resident",
                                    "notifications", "download_dir", "menu_bar_icon", "auto_download", "emoji_anim", "typing_status", NULL };
static const char *k_ad_names[4] = { "image", "voice", "video", "file" };
static const char *k_ad_keys[] = { "image", "voice", "video", "file", "max_mb", NULL };
static const char *k_proxy_keys[] = { "mode", "host", "port", NULL };
static const char *k_notify_keys[] = { "enabled", "preview", "sound", "sound_name", "group_mentions_only",
                                       "badge_count", "badge_include_muted", "dock_bounce", NULL };

struct cc_prefs {
    cc_mutex mu;  /* 保护内存状态；读取只拿这把锁 */
    cc_mutex wmu; /* 串行化落盘（在 mu 之外做，读取不必等磁盘） */
    char *path;
    cc_app_prefs cur;
    cj_doc *orig;   /* 打开时读到的文档：写回时原样带上其中不认识的键 */
    bool dirty;     /* 上次落盘失败，下次写入时即使取值没变也重写 */
    bool unreadable; /* 文件存在但读不了：这次运行不落盘，免得用默认值覆盖用户原有的设置 */
};

static void parse_prefs(const cj_val *root, cc_app_prefs *p) {
    cc_prefs_defaults(p);
    if (!cj_is_obj(root)) return;
    get_text(root, "language", p->language, sizeof p->language, lang_ok);
    get_enum(root, "theme", k_theme, &p->theme);
    get_text(root, "accent", p->accent, sizeof p->accent, accent_ok);
    get_enum(root, "font_scale", k_font, &p->font_scale);
    const cj_val *px = cj_obj_get(root, "proxy");
    if (cj_is_obj(px)) {
        int mode = p->proxy_mode;
        get_enum(px, "mode", k_proxy, &mode);
        get_text(px, "host", p->proxy_host, sizeof p->proxy_host, host_or_empty);
        const cj_val *port = cj_obj_get(px, "port");
        if (cj_is_int(port) && cj_get_sint(port) >= 0 && cj_get_sint(port) <= 65535) p->proxy_port = (int)cj_get_sint(port);
        /* 手动模式但地址不可用：退回自动，免得启动后所有请求都连不上 */
        if (mode == CC_PROXY_MODE_MANUAL && (!host_ok(p->proxy_host) || p->proxy_port < 1)) mode = CC_PROXY_MODE_AUTO;
        p->proxy_mode = mode;
    }
    get_enum(root, "send_key", k_send, &p->send_key);
    get_bool(root, "resident", &p->resident);
    const cj_val *nt = cj_obj_get(root, "notifications");
    if (cj_is_obj(nt)) {
        get_bool(nt, "enabled", &p->notify);
        get_bool(nt, "preview", &p->notify_preview);
        get_bool(nt, "sound", &p->notify_sound);
        get_text(nt, "sound_name", p->notify_sound_name, sizeof p->notify_sound_name, sound_ok);
        get_bool(nt, "group_mentions_only", &p->group_mentions_only);
        get_bool(nt, "badge_count", &p->badge_count);
        get_bool(nt, "badge_include_muted", &p->badge_include_muted);
        get_bool(nt, "dock_bounce", &p->dock_bounce);
    }
    get_text(root, "download_dir", p->download_dir, sizeof p->download_dir, dir_ok);
    get_bool(root, "menu_bar_icon", &p->menu_bar_icon);
    const cj_val *ad = cj_obj_get(root, "auto_download");
    if (cj_is_obj(ad)) {
        for (int t = 0; t < 4; t++) {
            const cj_val *o = cj_obj_get(ad, k_ad_names[t]);
            if (!cj_is_obj(o)) continue;
            get_bool(o, "private", &p->auto_dl[t][0]);
            get_bool(o, "group", &p->auto_dl[t][1]);
        }
        const cj_val *mb = cj_obj_get(ad, "max_mb");
        if (cj_is_int(mb) && cj_get_sint(mb) >= 0 && cj_get_sint(mb) <= 4096) p->auto_dl_max_mb = (int)cj_get_sint(mb);
    }
    get_bool(root, "emoji_anim", &p->emoji_anim);
    get_bool(root, "typing_status", &p->typing_status);
}

static char *render_prefs(const cc_app_prefs *p, const cj_val *orig, size_t *len) {
    cj_writer w;
    cj_w_init(&w);
    cj_w_obj_begin(&w);
    cj_w_key(&w, "language");
    cj_w_str(&w, p->language);
    cj_w_key(&w, "theme");
    cj_w_str(&w, k_theme[p->theme]);
    cj_w_key(&w, "accent");
    cj_w_str(&w, p->accent);
    cj_w_key(&w, "font_scale");
    cj_w_str(&w, k_font[p->font_scale]);
    cj_w_key(&w, "proxy");
    cj_w_obj_begin(&w);
    cj_w_key(&w, "mode");
    cj_w_str(&w, k_proxy[p->proxy_mode]);
    cj_w_key(&w, "host");
    cj_w_str(&w, p->proxy_host);
    cj_w_key(&w, "port");
    cj_w_int(&w, p->proxy_port);
    write_unknown(&w, cj_obj_get(orig, "proxy"), k_proxy_keys);
    cj_w_obj_end(&w);
    cj_w_key(&w, "send_key");
    cj_w_str(&w, k_send[p->send_key]);
    cj_w_key(&w, "resident");
    cj_w_bool(&w, p->resident);
    cj_w_key(&w, "notifications");
    cj_w_obj_begin(&w);
    cj_w_key(&w, "enabled");
    cj_w_bool(&w, p->notify);
    cj_w_key(&w, "preview");
    cj_w_bool(&w, p->notify_preview);
    cj_w_key(&w, "sound");
    cj_w_bool(&w, p->notify_sound);
    cj_w_key(&w, "sound_name");
    cj_w_str(&w, p->notify_sound_name);
    cj_w_key(&w, "group_mentions_only");
    cj_w_bool(&w, p->group_mentions_only);
    cj_w_key(&w, "badge_count");
    cj_w_bool(&w, p->badge_count);
    cj_w_key(&w, "badge_include_muted");
    cj_w_bool(&w, p->badge_include_muted);
    cj_w_key(&w, "dock_bounce");
    cj_w_bool(&w, p->dock_bounce);
    write_unknown(&w, cj_obj_get(orig, "notifications"), k_notify_keys);
    cj_w_obj_end(&w);
    cj_w_key(&w, "download_dir");
    cj_w_str(&w, p->download_dir);
    cj_w_key(&w, "menu_bar_icon");
    cj_w_bool(&w, p->menu_bar_icon);
    cj_w_key(&w, "auto_download");
    cj_w_obj_begin(&w);
    for (int t = 0; t < 4; t++) {
        cj_w_key(&w, k_ad_names[t]);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "private");
        cj_w_bool(&w, p->auto_dl[t][0]);
        cj_w_key(&w, "group");
        cj_w_bool(&w, p->auto_dl[t][1]);
        cj_w_obj_end(&w);
    }
    cj_w_key(&w, "max_mb");
    cj_w_int(&w, p->auto_dl_max_mb);
    write_unknown(&w, cj_obj_get(orig, "auto_download"), k_ad_keys);
    cj_w_obj_end(&w);
    cj_w_key(&w, "emoji_anim");
    cj_w_bool(&w, p->emoji_anim);
    cj_w_key(&w, "typing_status");
    cj_w_bool(&w, p->typing_status);
    write_unknown(&w, orig, k_top_keys);
    cj_w_obj_end(&w);
    return cj_w_finish(&w, len);
}

/* 把损坏的文件改名为 <path>.bad 留作诊断（覆盖上一次的 .bad）；改名失败返回 false */
static bool keep_bad(const char *path) {
    size_t pl = strlen(path);
    char *bad = malloc(pl + 5);
    if (!bad) return false;
    memcpy(bad, path, pl);
    memcpy(bad + pl, ".bad", 5);
    bool ok = cc_path_replace(path, bad) == 0;
    free(bad);
    return ok;
}

/* cj_read 失败是因为内存不足（而不是内容损坏） */
static bool is_oom(const cj_err *e) { return e->msg == cj_err_nomem; }

cc_prefs *cc_prefs_open(const char *path) {
    cc_prefs *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    cc_mutex_init(&p->mu);
    cc_mutex_init(&p->wmu);
    cc_prefs_defaults(&p->cur);
    if (!path) return p;
    p->path = malloc(strlen(path) + 1);
    if (!p->path) {
        cc_prefs_close(p);
        return NULL;
    }
    strcpy(p->path, path);
    char *data = NULL;
    size_t n = 0;
    int rc = read_file(path, PREFS_FILE_MAX, &data, &n);
    if (rc == 0) {
        cj_err jerr = { 0 };
        cj_doc *d = cj_read(data, n, &jerr);
        if (d && cj_is_obj(cj_doc_get_root(d))) {
            parse_prefs(cj_doc_get_root(d), &p->cur);
            p->orig = d;
        } else if (!d && is_oom(&jerr)) {
            p->unreadable = true; /* 内存不足不是损坏：不改名、不覆盖 */
        } else {
            /* 损坏：留一份给诊断，之后按默认值重新开始；改名失败就不落盘，免得覆盖原文件 */
            cj_doc_free(d);
            if (!keep_bad(path)) p->unreadable = true;
        }
    } else if (rc == CC_ERR_TOO_BIG) {
        if (!keep_bad(path)) p->unreadable = true;
    } else if (rc != 1) {
        p->unreadable = true;
    }
    free(data);
    return p;
}

int cc_prefs_read_file(const char *path, cc_app_prefs *out) {
    cc_prefs_defaults(out);
    if (!path) return CC_ERR_INVALID;
    char *data = NULL;
    size_t n = 0;
    int rc = read_file(path, PREFS_FILE_MAX, &data, &n);
    if (rc == 0) {
        cj_doc *d = cj_read(data, n, NULL);
        if (d && cj_is_obj(cj_doc_get_root(d))) parse_prefs(cj_doc_get_root(d), out);
        else rc = CC_ERR_FORMAT;
        cj_doc_free(d);
    } else if (rc == CC_ERR_TOO_BIG) {
        rc = CC_ERR_FORMAT;
    }
    free(data);
    return rc;
}

void cc_prefs_close(cc_prefs *p) {
    if (!p) return;
    cj_doc_free(p->orig);
    free(p->path);
    cc_mutex_destroy(&p->wmu);
    cc_mutex_destroy(&p->mu);
    free(p);
}

void cc_prefs_read(cc_prefs *p, cc_app_prefs *out) {
    cc_mutex_lock(&p->mu);
    *out = p->cur;
    cc_mutex_unlock(&p->mu);
}

int cc_prefs_write(cc_prefs *p, const cc_app_prefs *in_ptr, uint32_t *changed) {
    if (changed) *changed = 0;
    if (!p || !in_ptr) return CC_ERR_INVALID;
    cc_app_prefs in = *in_ptr; /* 先拷贝：校验、内存与落盘用的是同一份值，调用方之后改动也不影响 */
    if (!prefs_valid(&in)) return CC_ERR_INVALID;
    cc_mutex_lock(&p->wmu);
    cc_mutex_lock(&p->mu);
    uint32_t m = diff(&p->cur, &in);
    bool write = (m || p->dirty) && p->path;
    p->cur = in;
    p->dirty = false;
    int rc = 0;
    char *json = NULL;
    size_t len = 0;
    if (write && p->unreadable) {
        rc = CC_ERR_IO; /* 原文件读不了：这次运行只改内存 */
        write = false;
    } else if (write) {
        const cj_val *orig = p->orig ? cj_doc_get_root(p->orig) : NULL;
        json = render_prefs(&in, orig, &len);
        /* 不认识的键把文件撑过读取上限时丢掉它们，保证设置本身能读回 */
        if (json && len > PREFS_FILE_MAX) {
            free(json);
            json = render_prefs(&in, NULL, &len);
        }
        if (!json) rc = CC_ERR_NOMEM;
    }
    cc_mutex_unlock(&p->mu);
    if (json) {
        rc = cc_file_write_atomic(p->path, json, len);
        free(json);
    }
    if (rc != 0 && !p->unreadable) {
        cc_mutex_lock(&p->mu);
        p->dirty = true;
        cc_mutex_unlock(&p->mu);
    }
    cc_mutex_unlock(&p->wmu);
    if (changed) *changed = m;
    return rc;
}

/* ================================================================ 账号级 */

typedef struct {
    char *room;
    char *json;
    size_t order; /* 加载时在文件里的顺序（重复键取第一个） */
} chat_state;

struct cc_account_prefs {
    bool auto_translate;
    char translate_lang[16];
    chat_state *chats; /* 按 room 排序，二分查找 */
    size_t n, cap;
    size_t bytes; /* 各会话在文件里占的字节之和（chat_cost） */
    cj_doc *orig;
    bool unreadable;
};

static const char *k_acct_keys[] = { "auto_translate", "translate_lang", "chats", NULL };

static char *dupn(const char *s, size_t n) {
    char *d = malloc(n + 1);
    if (!d) return NULL;
    memcpy(d, s, n);
    d[n] = 0;
    return d;
}

/* 二分查找：找到返回 true 与下标；否则 *at 为插入位置 */
static bool chat_find(const cc_account_prefs *a, const char *room, size_t *at) {
    size_t lo = 0, hi = a->n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = strcmp(a->chats[mid].room, room);
        if (c == 0) {
            *at = mid;
            return true;
        }
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    *at = lo;
    return false;
}

static bool grow(cc_account_prefs *a) {
    if (a->n < a->cap) return true;
    size_t nc = a->cap ? a->cap * 2 : 16;
    chat_state *nv = realloc(a->chats, nc * sizeof *nv);
    if (!nv) return false;
    a->chats = nv;
    a->cap = nc;
    return true;
}

/* 嵌套层数（只数字符串外的 { [） */
static int json_depth(const char *s) {
    int d = 0, max = 0;
    bool str = false;
    for (; *s; s++) {
        if (str) {
            if (*s == '\\' && s[1]) s++;
            else if (*s == '"') str = false;
        } else if (*s == '"') {
            str = true;
        } else if (*s == '{' || *s == '[') {
            if (++d > max) max = d;
        } else if (*s == '}' || *s == ']') {
            d--;
        }
    }
    return max;
}

/* 会话在文件里占的字节：转义后的键（room_ok 保证没有控制字符，只有 " 与 \ 变成两个字节）+ 引号、冒号、逗号 + 状态 JSON */
static size_t chat_cost(const char *room, const char *json) {
    size_t n = 4 + strlen(json);
    for (const char *p = room; *p; p++) n += (*p == '"' || *p == '\\') ? 2 : 1;
    return n;
}

static bool room_ok(const char *room) {
    size_t n = strlen(room);
    return n >= 1 && n <= ROOM_ID_MAX && text_ok(room);
}

static int cmp_room_order(const void *x, const void *y) {
    const chat_state *a = (const chat_state *)x, *b = (const chat_state *)y;
    int c = strcmp(a->room, b->room);
    if (c) return c;
    return (a->order > b->order) - (a->order < b->order);
}

cc_account_prefs *cc_account_prefs_load(cc_store *s) {
    cc_account_prefs *a = calloc(1, sizeof *a);
    if (!a) return NULL;
    if (!s) return a;
    char *data = NULL;
    size_t n = 0;
    int rc = cc_store_read_max(s, "prefs", ACCT_FILE_MAX, &data, &n);
    if (rc == 1) return a; /* 不存在 */
    if (rc == CC_ERR_TOO_BIG) {
        /* 不可能是自己写的（写入有总量上限）：不读进内存，整个改名成 prefs-bad 留作诊断，按默认值重新开始；
         * 改名失败就不落盘，免得覆盖原文件 */
        cc_log(CC_LOG_WARN, "prefs", "account prefs over %u bytes, moved to prefs-bad", (unsigned)ACCT_FILE_MAX);
        if (cc_store_rename(s, "prefs", "prefs-bad") != 0) a->unreadable = true;
        return a;
    }
    if (rc != 0) {
        a->unreadable = true; /* 读不了：不当作“没有设置”，保存时拒绝覆盖 */
        free(data);
        return a;
    }
    cj_err jerr = { 0 };
    cj_doc *d = cj_read(data, n, &jerr);
    const cj_val *root = cj_doc_get_root(d);
    if (!d && is_oom(&jerr)) {
        a->unreadable = true; /* 内存不足不是损坏：不改名、不覆盖 */
        free(data);
        return a;
    }
    if (!cj_is_obj(root)) {
        /* 损坏或过大：原样留一份 prefs-bad 给诊断，之后按默认值重新开始 */
        cj_doc_free(d);
        if (cc_store_write(s, "prefs-bad", data, n) != 0) a->unreadable = true;
        free(data);
        return a;
    }
    free(data);
    get_bool(root, "auto_translate", &a->auto_translate);
    get_text(root, "translate_lang", a->translate_lang, sizeof a->translate_lang, lang_ok);
    const cj_val *chats = cj_obj_get(root, "chats");
    size_t cn = cj_obj_size(chats);
    for (size_t i = 0; i < cn; i++) {
        const char *room = plain_key(cj_obj_key_at(chats, i));
        const cj_val *v = cj_obj_val_at(chats, i);
        if (!room || !room_ok(room) || !cj_is_obj(v)) continue;
        size_t jl = 0;
        char *json = cj_val_write(v, &jl);
        if (!json) {
            a->unreadable = true; /* 内存不足：保存时会丢掉这一项，所以整体不落盘 */
            continue;
        }
        if (jl > CHAT_STATE_MAX || json_depth(json) > CHAT_STATE_DEPTH) {
            free(json);
            continue;
        }
        char *r = grow(a) ? dupn(room, strlen(room)) : NULL;
        if (!r) {
            a->unreadable = true;
            free(json);
            continue;
        }
        a->chats[a->n].room = r;
        a->chats[a->n].json = json;
        a->chats[a->n].order = i;
        a->n++;
    }
    /* 排序后去重（同一会话出现多次取文件里的第一个，与 cj_obj_get 一致） */
    if (a->n > 1) qsort(a->chats, a->n, sizeof *a->chats, cmp_room_order);
    size_t w = 0;
    for (size_t i = 0; i < a->n; i++) {
        if (w && strcmp(a->chats[w - 1].room, a->chats[i].room) == 0) {
            free(a->chats[i].room);
            free(a->chats[i].json);
            continue;
        }
        a->chats[w++] = a->chats[i];
    }
    a->n = w;
    for (size_t i = 0; i < a->n; i++) a->bytes += chat_cost(a->chats[i].room, a->chats[i].json);
    a->orig = d;
    return a;
}

void cc_account_prefs_free(cc_account_prefs *a) {
    if (!a) return;
    for (size_t i = 0; i < a->n; i++) {
        free(a->chats[i].room);
        free(a->chats[i].json);
    }
    free(a->chats);
    cj_doc_free(a->orig);
    free(a);
}

bool cc_account_prefs_auto_translate(const cc_account_prefs *a) { return a && a->auto_translate; }
const char *cc_account_prefs_translate_lang(const cc_account_prefs *a) { return a ? a->translate_lang : ""; }

int cc_account_prefs_set_translate(cc_account_prefs *a, bool on, const char *lang) {
    if (!a || !lang || strlen(lang) >= sizeof a->translate_lang || !lang_ok(lang)) return CC_ERR_INVALID;
    a->auto_translate = on;
    snprintf(a->translate_lang, sizeof a->translate_lang, "%s", lang);
    return 0;
}

char *cc_account_prefs_chat_get(const cc_account_prefs *a, const char *room_id) {
    size_t i;
    if (!a || !room_id || !chat_find(a, room_id, &i)) return NULL;
    return dupn(a->chats[i].json, strlen(a->chats[i].json));
}

int cc_account_prefs_chat_set(cc_account_prefs *a, const char *room_id, const char *json) {
    if (!a || !room_id || !room_ok(room_id)) return CC_ERR_INVALID;
    size_t i;
    bool found = chat_find(a, room_id, &i);
    if (!json) {
        if (!found) return 0;
        a->bytes -= chat_cost(a->chats[i].room, a->chats[i].json);
        free(a->chats[i].room);
        free(a->chats[i].json);
        memmove(a->chats + i, a->chats + i + 1, (a->n - i - 1) * sizeof *a->chats);
        a->n--;
        return 0;
    }
    /* 校验并规范化成紧凑形式；限制大小与层数，保证写出的文件一定能读回 */
    if (strlen(json) > CHAT_STATE_MAX * 4) return CC_ERR_TOO_BIG;
    cj_doc *d = cj_read(json, strlen(json), NULL);
    if (!d || !cj_is_obj(cj_doc_get_root(d))) {
        cj_doc_free(d);
        return CC_ERR_INVALID;
    }
    size_t nl = 0;
    char *norm = cj_val_write(cj_doc_get_root(d), &nl);
    cj_doc_free(d);
    if (!norm) return CC_ERR_NOMEM;
    if (nl > CHAT_STATE_MAX || json_depth(norm) > CHAT_STATE_DEPTH) {
        free(norm);
        return nl > CHAT_STATE_MAX ? CC_ERR_TOO_BIG : CC_ERR_INVALID;
    }
    size_t old = found ? chat_cost(a->chats[i].room, a->chats[i].json) : 0;
    size_t cost = chat_cost(room_id, norm);
    /* 总量：按写出的实际字节算，留 4 KiB 给外层结构与其他字段 */
    if (a->bytes - old + cost > ACCT_FILE_MAX - 4096) {
        free(norm);
        return CC_ERR_TOO_BIG;
    }
    if (found) {
        free(a->chats[i].json);
        a->chats[i].json = norm;
        a->bytes = a->bytes - old + cost;
        return 0;
    }
    char *r = dupn(room_id, strlen(room_id));
    if (!r || !grow(a)) {
        free(r);
        free(norm);
        return CC_ERR_NOMEM;
    }
    memmove(a->chats + i + 1, a->chats + i, (a->n - i) * sizeof *a->chats);
    a->chats[i].room = r;
    a->chats[i].json = norm;
    a->chats[i].order = 0;
    a->n++;
    a->bytes += cost;
    return 0;
}

int cc_account_prefs_save(cc_account_prefs *a, cc_store *s) {
    if (!a || !s) return CC_ERR_INVALID;
    char *json = NULL;
    size_t len = 0;
    int rc = cc_account_prefs_encode(a, &json, &len);
    if (rc != 0) return rc;
    rc = cc_store_write(s, "prefs", json, len);
    free(json);
    return rc;
}

int cc_account_prefs_encode(const cc_account_prefs *a, char **out, size_t *out_len) {
    *out = NULL;
    *out_len = 0;
    if (!a) return CC_ERR_INVALID;
    if (a->unreadable) return CC_ERR_IO;
    const cj_val *orig = a->orig ? cj_doc_get_root(a->orig) : NULL;
    for (int pass = 0; pass < 2; pass++) {
        cj_writer w;
        cj_w_init(&w);
        cj_w_obj_begin(&w);
        cj_w_key(&w, "auto_translate");
        cj_w_bool(&w, a->auto_translate);
        cj_w_key(&w, "translate_lang");
        cj_w_str(&w, a->translate_lang);
        cj_w_key(&w, "chats");
        cj_w_obj_begin(&w);
        for (size_t i = 0; i < a->n; i++) {
            cj_w_key(&w, a->chats[i].room);
            cj_w_raw(&w, a->chats[i].json, strlen(a->chats[i].json));
        }
        cj_w_obj_end(&w);
        if (pass == 0) write_unknown(&w, orig, k_acct_keys);
        cj_w_obj_end(&w);
        size_t len = 0;
        char *json = cj_w_finish(&w, &len);
        if (!json) return CC_ERR_NOMEM;
        if (len > ACCT_FILE_MAX) {
            /* 不认识的键把文件撑过读取上限：第二遍丢掉它们 */
            free(json);
            if (pass == 0) continue;
            return CC_ERR_TOO_BIG;
        }
        *out = json;
        *out_len = len;
        return 0;
    }
    return CC_ERR_TOO_BIG;
}
