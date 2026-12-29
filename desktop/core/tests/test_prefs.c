/* 本机偏好（022 T086）：默认值、校验、宽松读取、未知键保留、损坏文件改名、落盘失败重试、账号级偏好。
 * 测试目录在可执行文件旁的 prefs-test/，每个用例开始前清空。 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../include/chatly_core.h"
#include "../src/fileio.h"
#include "../src/json.h"
#include "../src/prefs.h"
#include "../src/store.h"
#include "../src/thread.h"
#include "test.h"

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif

static char g_dir[1024];
static char g_path[1100];

static void fresh(void) {
    snprintf(g_dir, sizeof g_dir, "%s" SEP ".." SEP "prefs-test", t_fixtures_dir);
    cc_path_remove_tree(g_dir);
    CHECK_INT(cc_path_mkdirs(g_dir), 0);
    snprintf(g_path, sizeof g_path, "%s" SEP "prefs.json", g_dir);
}

static void put_file(const char *path, const char *s) { CHECK_INT(cc_file_write_atomic(path, s, strlen(s)), 0); }

static char *get_file(const char *path) {
    char *d = NULL;
    size_t n = 0;
    if (cc_file_read_all(path, 0, &d, &n) != 0) return NULL;
    return d;
}

static bool exists(const char *path) {
    char *d = get_file(path);
    free(d);
    return d != NULL;
}

static bool same(const cc_app_prefs *a, const cc_app_prefs *b) {
    return strcmp(a->language, b->language) == 0 && a->theme == b->theme && strcmp(a->accent, b->accent) == 0 &&
           a->font_scale == b->font_scale && a->proxy_mode == b->proxy_mode &&
           strcmp(a->proxy_host, b->proxy_host) == 0 && a->proxy_port == b->proxy_port && a->send_key == b->send_key &&
           a->resident == b->resident && a->notify == b->notify && a->notify_preview == b->notify_preview &&
           a->notify_sound == b->notify_sound && a->group_mentions_only == b->group_mentions_only &&
           strcmp(a->notify_sound_name, b->notify_sound_name) == 0 && a->badge_count == b->badge_count &&
           a->badge_include_muted == b->badge_include_muted && a->dock_bounce == b->dock_bounce &&
           strcmp(a->download_dir, b->download_dir) == 0;
}

void test_prefs_defaults_roundtrip(void) {
    fresh();
    cc_app_prefs d, p;
    cc_prefs_defaults(&d);
    CHECK_INT(d.theme, CC_THEME_SYSTEM);
    CHECK_STR(d.accent, "telegram");
    CHECK_INT(d.font_scale, CC_FONT_STANDARD);
    CHECK_INT(d.proxy_mode, CC_PROXY_MODE_AUTO);
    CHECK_INT(d.send_key, CC_SEND_ENTER);
    CHECK(d.notify && !d.notify_preview && d.notify_sound && !d.group_mentions_only);
    CHECK_STR(d.notify_sound_name, "system");
    CHECK(d.badge_count && !d.badge_include_muted && d.dock_bounce && !d.resident);
    CHECK_STR(d.language, "");
    CHECK_STR(d.download_dir, "");

    /* 没有文件：默认值，且只读不写盘 */
    cc_prefs *h = cc_prefs_open(g_path);
    CHECK(h != NULL);
    cc_prefs_read(h, &p);
    CHECK(same(&p, &d));
    CHECK(!exists(g_path));

    /* 改几项：变化位准确，文件写出 */
    p.theme = CC_THEME_DARK;
    snprintf(p.accent, sizeof p.accent, "violet");
    p.font_scale = CC_FONT_XLARGE;
    p.proxy_mode = CC_PROXY_MODE_MANUAL;
    snprintf(p.proxy_host, sizeof p.proxy_host, "127.0.0.1");
    p.proxy_port = 7890;
    p.send_key = CC_SEND_MOD_ENTER;
    p.notify_preview = true;
    snprintf(p.notify_sound_name, sizeof p.notify_sound_name, "bell");
    snprintf(p.language, sizeof p.language, "es");
    snprintf(p.download_dir, sizeof p.download_dir, "C:\\Users\\测试\\下载");
    uint32_t ch = 0;
    CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
    CHECK_INT(ch, CC_PREF_THEME | CC_PREF_ACCENT | CC_PREF_FONT | CC_PREF_PROXY | CC_PREF_SEND_KEY | CC_PREF_NOTIFY |
                      CC_PREF_LANGUAGE | CC_PREF_DOWNLOAD_DIR);
    CHECK(exists(g_path));
    char *txt = get_file(g_path);
    CHECK(txt && strstr(txt, "\"theme\":\"dark\"") && strstr(txt, "\"font_scale\":\"extra_large\"") &&
          strstr(txt, "\"send_key\":\"mod_enter\"") && strstr(txt, "\"mode\":\"manual\""));
    free(txt);

    /* 同样的值再写：没有变化，不重写文件 */
    CHECK_INT(cc_path_remove(g_path), 0);
    CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
    CHECK_INT(ch, 0);
    CHECK(!exists(g_path));
    p.resident = true;
    CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
    CHECK_INT(ch, CC_PREF_RESIDENT);
    p.badge_include_muted = true;
    CHECK_INT(cc_prefs_write(h, &p, NULL), 0);
    /* 通知组里每一项单独改动都报 CC_PREF_NOTIFY */
    bool *flags[] = { &p.notify, &p.notify_preview, &p.notify_sound, &p.group_mentions_only, &p.badge_count,
                      &p.badge_include_muted, &p.dock_bounce };
    for (size_t i = 0; i < sizeof flags / sizeof *flags; i++) {
        *flags[i] = !*flags[i];
        CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
        CHECK_INT(ch, CC_PREF_NOTIFY);
        *flags[i] = !*flags[i];
        CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
        CHECK_INT(ch, CC_PREF_NOTIFY);
    }
    snprintf(p.notify_sound_name, sizeof p.notify_sound_name, "drop");
    CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
    CHECK_INT(ch, CC_PREF_NOTIFY);
    cc_prefs_close(h);

    /* 重新打开读回一致 */
    h = cc_prefs_open(g_path);
    cc_app_prefs q;
    cc_prefs_read(h, &q);
    CHECK(same(&p, &q));
    cc_prefs_close(h);

    /* 只在内存 */
    h = cc_prefs_open(NULL);
    CHECK(h != NULL);
    CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
    CHECK(ch != 0);
    cc_prefs_read(h, &q);
    CHECK(same(&p, &q));
    cc_prefs_close(h);
}

void test_prefs_validation(void) {
    fresh();
    cc_prefs *h = cc_prefs_open(g_path);
    cc_app_prefs base, p, q;
    cc_prefs_read(h, &base);
    uint32_t ch = 99;
#define BAD(stmt)                                                    \
    do {                                                             \
        p = base;                                                    \
        stmt;                                                        \
        CHECK_INT(cc_prefs_write(h, &p, &ch), CC_ERR_INVALID);       \
        CHECK_INT(ch, 0);                                            \
        cc_prefs_read(h, &q);                                        \
        CHECK(same(&q, &base));                                      \
    } while (0)
    BAD(p.theme = 3);
    BAD(p.theme = -1);
    BAD(p.font_scale = 4);
    BAD(p.send_key = 2);
    BAD(p.proxy_mode = 3);
    BAD(snprintf(p.accent, sizeof p.accent, "red"));
    BAD(snprintf(p.notify_sound_name, sizeof p.notify_sound_name, "boom"));
    BAD(snprintf(p.language, sizeof p.language, "e"));
    BAD(snprintf(p.language, sizeof p.language, "zh_Hans"));
    BAD(p.proxy_mode = CC_PROXY_MODE_MANUAL);                                       /* 手动但没有地址 */
    BAD((p.proxy_mode = CC_PROXY_MODE_MANUAL, snprintf(p.proxy_host, sizeof p.proxy_host, "h"), p.proxy_port = 0));
    BAD(p.proxy_port = 65536);
    BAD(p.proxy_port = -1);
    BAD(snprintf(p.proxy_host, sizeof p.proxy_host, "a b"));
    BAD(snprintf(p.download_dir, sizeof p.download_dir, "a\nb"));
    BAD(snprintf(p.download_dir, sizeof p.download_dir, "\xff\xfe"));
    BAD(memset(p.accent, 'a', sizeof p.accent)); /* 没有结尾 0 */
    BAD(memset(p.download_dir, 'a', sizeof p.download_dir));
    /* 第二轮复核：地址、语言、目录收紧 */
    static const char *bad_hosts[] = { "a:1", "host:8080", "]]][[[", ":::", "-", ".", "a..b", "-a.com", "a-.com", "[]", "[zz::1]", "a_b",
                                       /* 第五轮复核：IPv6 按 RFC 4291 校验 */
                                       "[:::::]", "[1:2:3:4:5:6:7:8:9]", "[1::2::3]", "[::1:]", "[:1::]", "[1.2.3.4]",
                                       "[::256.1.1.1]", "[::1.2.3]", "[12345::1]", "[1:2:3:4:5:6:7:8::]",
                                       "[::ffff:1.2.3.4.]", "[::1.2.3.4.5]" };
    for (size_t i = 0; i < sizeof bad_hosts / sizeof *bad_hosts; i++) {
        BAD((p.proxy_mode = CC_PROXY_MODE_MANUAL, p.proxy_port = 8080,
             snprintf(p.proxy_host, sizeof p.proxy_host, "%s", bad_hosts[i])));
    }
    static const char *bad_langs[] = { "----", "a-", "-a", "e1", "zh--Hans", "es-123456789" };
    for (size_t i = 0; i < sizeof bad_langs / sizeof *bad_langs; i++)
        BAD(snprintf(p.language, sizeof p.language, "%s", bad_langs[i]));
    static const char *bad_dirs[] = { "relative/dir", "C:\\a*b", "/tmp/x\x7f", "C:", "\\\\", "/a/\"b\"",
                                      "\\\\.\\pipe\\x", "\\\\?\\C:\\x", "//./C:/x",
                                      "\\\\.", "//.", "\\\\..\\x", "//../x" };
    for (size_t i = 0; i < sizeof bad_dirs / sizeof *bad_dirs; i++)
        BAD(snprintf(p.download_dir, sizeof p.download_dir, "%s", bad_dirs[i]));
#undef BAD
    static const char *good_hosts[] = { "[::1]", "10.0.0.1", "proxy-1.example.com", "localhost", "[fe80::1]",
                                        "[::ffff:1.2.3.4]", "[1:2:3:4:5:6:7:8]", "[::]", "[1::]", "[2001:db8::8:800:200c:417a]" };
    for (size_t i = 0; i < sizeof good_hosts / sizeof *good_hosts; i++) {
        p = base;
        p.proxy_mode = CC_PROXY_MODE_MANUAL;
        p.proxy_port = 3128;
        snprintf(p.proxy_host, sizeof p.proxy_host, "%s", good_hosts[i]);
        CHECK_INT(cc_prefs_write(h, &p, NULL), 0);
    }
    static const char *good_langs[] = { "es", "zh-Hans", "es-419", "fil", "" };
    for (size_t i = 0; i < sizeof good_langs / sizeof *good_langs; i++) {
        p = base;
        snprintf(p.language, sizeof p.language, "%s", good_langs[i]);
        CHECK_INT(cc_prefs_write(h, &p, NULL), 0);
    }
    static const char *good_dirs[] = { "/Users/a/Downloads", "C:\\Users\\a", "D:/x", "\\\\nas\\share", "\\\\.nas\\share", "/..x" };
    for (size_t i = 0; i < sizeof good_dirs / sizeof *good_dirs; i++) {
        p = base;
        snprintf(p.download_dir, sizeof p.download_dir, "%s", good_dirs[i]);
        CHECK_INT(cc_prefs_write(h, &p, NULL), 0);
    }
    CHECK_INT(cc_prefs_write(h, &base, NULL), 0);
    cc_path_remove(g_path);
    cc_prefs_close(h);
    h = cc_prefs_open(g_path);
    CHECK(!exists(g_path));
    /* 非手动模式下保留上次填写的地址；端口可为 0 */
    p = base;
    snprintf(p.proxy_host, sizeof p.proxy_host, "proxy.example.com");
    CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
    CHECK_INT(ch, CC_PREF_PROXY);
    p.proxy_mode = CC_PROXY_MODE_MANUAL;
    p.proxy_port = 8080;
    CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
    p.proxy_mode = CC_PROXY_MODE_DIRECT;
    CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
    cc_prefs_close(h);
    h = cc_prefs_open(g_path);
    cc_prefs_read(h, &q);
    CHECK_INT(q.proxy_mode, CC_PROXY_MODE_DIRECT);
    CHECK_STR(q.proxy_host, "proxy.example.com");
    CHECK_INT(q.proxy_port, 8080);
    CHECK_INT(cc_prefs_write(NULL, &p, &ch), CC_ERR_INVALID);
    CHECK_INT(cc_prefs_write(h, NULL, &ch), CC_ERR_INVALID);
    cc_prefs_close(h);
}

void test_prefs_lenient_load(void) {
    fresh();
    /* 每个字段的类型或取值都不对：逐项退回默认值，合法的照常读取 */
    put_file(g_path, "{\"language\":5,\"theme\":\"blue\",\"accent\":\"green\",\"font_scale\":2,"
                     "\"proxy\":{\"mode\":\"manual\",\"host\":\"\",\"port\":8080},"
                     "\"send_key\":\"mod_enter\",\"resident\":\"yes\","
                     "\"notifications\":{\"enabled\":false,\"preview\":1,\"sound_name\":\"tap\",\"dock_bounce\":null},"
                     "\"download_dir\":\"a\\u0000b\"}");
    cc_prefs *h = cc_prefs_open(g_path);
    cc_app_prefs p, d;
    cc_prefs_defaults(&d);
    cc_prefs_read(h, &p);
    CHECK_STR(p.language, "");
    CHECK_INT(p.theme, CC_THEME_SYSTEM);
    CHECK_STR(p.accent, "green");
    CHECK_INT(p.font_scale, CC_FONT_STANDARD);
    CHECK_INT(p.proxy_mode, CC_PROXY_MODE_AUTO); /* 手动但没有地址：退回自动 */
    CHECK_INT(p.proxy_port, 8080);
    CHECK_INT(p.send_key, CC_SEND_MOD_ENTER);
    CHECK(!p.resident);
    CHECK(!p.notify);
    CHECK(!p.notify_preview);
    CHECK_STR(p.notify_sound_name, "tap");
    CHECK(p.dock_bounce);
    CHECK_STR(p.download_dir, "");
    cc_prefs_close(h);
    CHECK(exists(g_path)); /* 能解析的文件不改名 */

    /* 太长的字符串与超范围端口 */
    char big[3000];
    int n = snprintf(big, sizeof big, "{\"accent\":\"%0300d\",\"proxy\":{\"host\":\"h\",\"port\":70000,\"mode\":\"manual\"}}", 0);
    CHECK(n > 0 && n < (int)sizeof big);
    put_file(g_path, big);
    h = cc_prefs_open(g_path);
    cc_prefs_read(h, &p);
    CHECK_STR(p.accent, "telegram");
    CHECK_INT(p.proxy_port, 0);
    CHECK_INT(p.proxy_mode, CC_PROXY_MODE_AUTO);
    CHECK_STR(p.proxy_host, "h");
    cc_prefs_close(h);

    /* 超过字段容量的字符串（即使字符本身合法）保持默认，不溢出 */
    {
        size_t dn = 1500;
        char *js = malloc(dn + 64);
        int k = snprintf(js, 64, "{\"download_dir\":\"");
        memset(js + k, 'd', dn);
        snprintf(js + k + dn, 64, "\",\"language\":\"es-419-x-abcdefgh\"}");
        put_file(g_path, js);
        free(js);
        h = cc_prefs_open(g_path);
        cc_prefs_read(h, &p);
        CHECK_STR(p.download_dir, "");
        CHECK_STR(p.language, "");
        cc_prefs_close(h);
    }

    /* 合法的手动代理 */
    put_file(g_path, "{\"proxy\":{\"host\":\"[::1]\",\"port\":1080,\"mode\":\"manual\"}}");
    h = cc_prefs_open(g_path);
    cc_prefs_read(h, &p);
    CHECK_INT(p.proxy_mode, CC_PROXY_MODE_MANUAL);
    CHECK_STR(p.proxy_host, "[::1]");
    CHECK_INT(p.proxy_port, 1080);
    cc_prefs_close(h);
}

void test_prefs_unknown_keys(void) {
    fresh();
    put_file(g_path, "{\"theme\":\"light\",\"future\":{\"x\":[1,2]},\"proxy\":{\"mode\":\"auto\",\"pac\":\"u\"},"
                     "\"notifications\":{\"enabled\":true,\"vibrate\":false},\"z\":null}");
    cc_prefs *h = cc_prefs_open(g_path);
    cc_app_prefs p;
    cc_prefs_read(h, &p);
    CHECK_INT(p.theme, CC_THEME_LIGHT);
    p.theme = CC_THEME_DARK;
    CHECK_INT(cc_prefs_write(h, &p, NULL), 0);
    p.font_scale = CC_FONT_LARGE; /* 第二次写：来源换成上次写出的文档，未知键仍在 */
    CHECK_INT(cc_prefs_write(h, &p, NULL), 0);
    cc_prefs_close(h);
    char *txt = get_file(g_path);
    CHECK(txt != NULL);
    cj_doc *d = cj_read(txt, strlen(txt), NULL);
    const cj_val *r = cj_doc_get_root(d);
    CHECK_STR(cj_get_str(cj_obj_get(r, "theme")), "dark");
    CHECK_STR(cj_get_str(cj_obj_get(r, "font_scale")), "large");
    CHECK_INT((int)cj_get_sint(cj_arr_get(cj_obj_get(cj_obj_get(r, "future"), "x"), 1)), 2);
    CHECK_STR(cj_get_str(cj_obj_get(cj_obj_get(r, "proxy"), "pac")), "u");
    CHECK(cj_is_bool(cj_obj_get(cj_obj_get(r, "notifications"), "vibrate")));
    CHECK(cj_is_null(cj_obj_get(r, "z")));
    /* 已知键不重复出现 */
    CHECK(strstr(txt, "\"theme\"") == strrchr(txt, 't') - 4 || strstr(strstr(txt, "\"theme\"") + 1, "\"theme\"") == NULL);
    CHECK_INT((int)cj_obj_size(r), 15); /* 含 menu_bar_icon、auto_download、emoji_anim、typing_status */
    cj_doc_free(d);
    free(txt);
}

void test_prefs_corrupt_file(void) {
    char bad[1200];
    const char *cases[] = { "{\"theme\":", "[1,2]", "\"x\"", "", "\xef\xbb\xbf{}" };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        fresh();
        snprintf(bad, sizeof bad, "%s.bad", g_path);
        put_file(g_path, cases[i]);
        cc_prefs *h = cc_prefs_open(g_path);
        cc_app_prefs p, d;
        cc_prefs_defaults(&d);
        cc_prefs_read(h, &p);
        CHECK(same(&p, &d));
        CHECK(!exists(g_path) || i == 3); /* 空文件读到的长度为 0，同样改名 */
        char *saved = get_file(bad);
        CHECK(saved != NULL && strcmp(saved, cases[i]) == 0);
        free(saved);
        /* 改设置后写出新文件，.bad 保持原样 */
        p.theme = CC_THEME_DARK;
        CHECK_INT(cc_prefs_write(h, &p, NULL), 0);
        CHECK(exists(g_path));
        saved = get_file(bad);
        CHECK(saved != NULL && strcmp(saved, cases[i]) == 0);
        free(saved);
        cc_prefs_close(h);
    }
    /* 超过 256 KiB：同样当作损坏 */
    fresh();
    snprintf(bad, sizeof bad, "%s.bad", g_path);
    size_t big = 300 * 1024;
    char *s = malloc(big + 1);
    memset(s, ' ', big);
    s[0] = '{';
    s[big - 1] = '}';
    s[big] = 0;
    put_file(g_path, s);
    free(s);
    cc_prefs *h = cc_prefs_open(g_path);
    CHECK(!exists(g_path));
    CHECK(exists(bad));
    cc_prefs_close(h);
}

void test_prefs_write_failure_retry(void) {
    fresh();
    char path[1200];
    snprintf(path, sizeof path, "%s" SEP "sub" SEP "prefs.json", g_dir);
    cc_prefs *h = cc_prefs_open(path); /* 目录不存在：写入失败 */
    cc_app_prefs p, q;
    cc_prefs_read(h, &p);
    p.theme = CC_THEME_LIGHT;
    uint32_t ch = 0;
    CHECK(cc_prefs_write(h, &p, &ch) != 0);
    CHECK_INT(ch, CC_PREF_THEME); /* 内存里已生效 */
    cc_prefs_read(h, &q);
    CHECK_INT(q.theme, CC_THEME_LIGHT);
    /* 目录有了之后，用同样的值再写一次也会落盘 */
    char sub[1200];
    snprintf(sub, sizeof sub, "%s" SEP "sub", g_dir);
    CHECK_INT(cc_path_mkdirs(sub), 0);
    CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
    CHECK_INT(ch, 0);
    CHECK(exists(path));
    cc_prefs_close(h);
    h = cc_prefs_open(path);
    cc_prefs_read(h, &q);
    CHECK_INT(q.theme, CC_THEME_LIGHT);
    cc_prefs_close(h);
}

void test_account_prefs(void) {
    fresh();
    cc_store *s = NULL;
    CHECK_INT(cc_store_open(g_dir, "u1", &s), 0);
    cc_account_prefs *a = cc_account_prefs_load(s);
    CHECK(a != NULL);
    CHECK(!cc_account_prefs_auto_translate(a));
    CHECK_STR(cc_account_prefs_translate_lang(a), "");
    CHECK(cc_account_prefs_chat_get(a, "r1") == NULL);

    CHECK_INT(cc_account_prefs_set_translate(a, true, "es"), 0);
    CHECK_INT(cc_account_prefs_set_translate(a, true, "x y"), CC_ERR_INVALID);
    CHECK_INT(cc_account_prefs_set_translate(a, true, NULL), CC_ERR_INVALID);
    CHECK_STR(cc_account_prefs_translate_lang(a), "es");
    CHECK_INT(cc_account_prefs_chat_set(a, "r1", "{ \"collapsed\" : true }"), 0);
    CHECK_INT(cc_account_prefs_chat_set(a, "r2", "{\"draft_seen\":3}"), 0);
    CHECK_INT(cc_account_prefs_chat_set(a, "r3", "[1]"), CC_ERR_INVALID);
    CHECK_INT(cc_account_prefs_chat_set(a, "r3", "{bad"), CC_ERR_INVALID);
    CHECK_INT(cc_account_prefs_chat_set(a, "", "{}"), CC_ERR_INVALID);
    CHECK_INT(cc_account_prefs_chat_set(a, "r9", NULL), 0); /* 删除不存在的 */
    char *j = cc_account_prefs_chat_get(a, "r1");
    CHECK_STR(j, "{\"collapsed\":true}");
    free(j);
    CHECK_INT(cc_account_prefs_chat_set(a, "r1", "{\"collapsed\":false}"), 0);
    CHECK_INT(cc_account_prefs_save(a, s), 0);
    cc_account_prefs_free(a);

    a = cc_account_prefs_load(s);
    CHECK(cc_account_prefs_auto_translate(a));
    CHECK_STR(cc_account_prefs_translate_lang(a), "es");
    j = cc_account_prefs_chat_get(a, "r1");
    CHECK_STR(j, "{\"collapsed\":false}");
    free(j);
    j = cc_account_prefs_chat_get(a, "r2");
    CHECK_STR(j, "{\"draft_seen\":3}");
    free(j);
    CHECK_INT(cc_account_prefs_chat_set(a, "r2", NULL), 0);
    CHECK(cc_account_prefs_chat_get(a, "r2") == NULL);
    CHECK_INT(cc_account_prefs_save(a, s), 0);
    cc_account_prefs_free(a);

    /* 未知键保留；损坏或类型不对按默认值 */
    const char *withx = "{\"auto_translate\":true,\"translate_lang\":\"bad lang\",\"chats\":{\"r1\":{\"a\":1},\"r2\":5},"
                        "\"later\":[true]}";
    CHECK_INT(cc_store_write(s, "prefs", withx, strlen(withx)), 0);
    a = cc_account_prefs_load(s);
    CHECK(cc_account_prefs_auto_translate(a));
    CHECK_STR(cc_account_prefs_translate_lang(a), "");
    CHECK(cc_account_prefs_chat_get(a, "r2") == NULL);
    CHECK_INT(cc_account_prefs_save(a, s), 0);
    cc_account_prefs_free(a);
    char *raw = NULL;
    size_t rn = 0;
    CHECK_INT(cc_store_read(s, "prefs", &raw, &rn), 0);
    CHECK(raw && strstr(raw, "\"later\":[true]") != NULL);
    free(raw);

    CHECK_INT(cc_store_write(s, "prefs", "not json", 8), 0);
    a = cc_account_prefs_load(s);
    CHECK(a != NULL && !cc_account_prefs_auto_translate(a));
    cc_account_prefs_free(a);
    cc_store_close(s);

    a = cc_account_prefs_load(NULL);
    CHECK(a != NULL);
    CHECK_INT(cc_account_prefs_save(a, NULL), CC_ERR_INVALID);
    cc_account_prefs_free(a);
}

/* 经核心：数据目录（不存在时自动创建）里读写，有变化才推送 CC_EV_PREFS_CHANGED，重建核心后读回 */
void test_core_prefs(void) {
    fresh();
    char data[1200];
    snprintf(data, sizeof data, "%s" SEP "data", g_dir);
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = "http://127.0.0.1";
    cfg.platform = "test";
    cfg.data_dir = data;
    cc_core *c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (!c) return;
    cc_app_prefs p, d;
    cc_prefs_defaults(&d);
    cc_prefs_get(c, &p);
    CHECK(same(&p, &d));
    const cc_event *ev = NULL;
    p.theme = CC_THEME_DARK;
    p.send_key = CC_SEND_MOD_ENTER;
    CHECK_INT(cc_prefs_set(c, &p), 0);
    size_t n = cc_events_poll(c, &ev);
    CHECK_INT((int)n, 1);
    if (n == 1) {
        CHECK_INT((int)ev[0].kind, CC_EV_PREFS_CHANGED);
        CHECK_INT(ev[0].code, CC_PREF_THEME | CC_PREF_SEND_KEY);
        CHECK(ev[0].req == 0);
        CHECK_STR(ev[0].payload_json, "");
    }
    CHECK_INT(cc_prefs_set(c, &p), 0); /* 没变化：不推送 */
    CHECK_INT((int)cc_events_poll(c, &ev), 0);
    p.theme = 9;
    CHECK_INT(cc_prefs_set(c, &p), CC_ERR_INVALID);
    CHECK_INT((int)cc_events_poll(c, &ev), 0);
    CHECK_INT(cc_prefs_set(NULL, &p), CC_ERR_INVALID);
    cc_core_destroy(c);

    char path[1300];
    snprintf(path, sizeof path, "%s" SEP "prefs.json", data);
    CHECK(exists(path));
    c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (!c) return;
    cc_prefs_get(c, &p);
    CHECK_INT(p.theme, CC_THEME_DARK);
    CHECK_INT(p.send_key, CC_SEND_MOD_ENTER);
    cc_core_destroy(c);

    /* 没有数据目录：只在内存 */
    cfg.data_dir = NULL;
    c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (!c) return;
    cc_prefs_get(c, &p);
    CHECK(same(&p, &d));
    p.accent[0] = 0;
    snprintf(p.accent, sizeof p.accent, "rose");
    CHECK_INT(cc_prefs_set(c, &p), 0);
    cc_core_destroy(c);
    cc_prefs_get(NULL, &p);
    CHECK(same(&p, &d));
}

/* 文件存在但读不了（这里用另一把独占锁模拟：Windows 上共享冲突，macOS 上 flock 不挡读，改用去掉读权限）：
 * 默认值、写入返回 IO 且不覆盖原文件；读得到之后原有设置都在 */
void test_prefs_unreadable(void) {
    fresh();
    put_file(g_path, "{\"theme\":\"dark\",\"accent\":\"rose\",\"future\":{\"x\":1}}");
#ifdef _WIN32
    cc_file *blocker = NULL;
    CHECK_INT(cc_file_lock(g_path, &blocker), 0);
#else
    CHECK_INT(chmod(g_path, 0), 0);
    if (geteuid() == 0) { /* root 不受权限限制，跳过 */
        chmod(g_path, 0600);
        return;
    }
#endif
    cc_prefs *h = cc_prefs_open(g_path);
    cc_app_prefs p, d;
    cc_prefs_defaults(&d);
    cc_prefs_read(h, &p);
    CHECK(same(&p, &d));
    p.font_scale = CC_FONT_LARGE;
    uint32_t ch = 0;
    CHECK_INT(cc_prefs_write(h, &p, &ch), CC_ERR_IO);
    CHECK_INT(ch, CC_PREF_FONT); /* 内存里生效 */
    CHECK_INT(cc_prefs_write(h, &p, &ch), 0); /* 没变化：不再尝试 */
    cc_prefs_close(h);
#ifdef _WIN32
    cc_file_close(blocker);
#else
    chmod(g_path, 0600);
#endif
    h = cc_prefs_open(g_path);
    cc_prefs_read(h, &p);
    CHECK_INT(p.theme, CC_THEME_DARK);
    CHECK_STR(p.accent, "rose");
    CHECK_INT(p.font_scale, CC_FONT_STANDARD);
    cc_prefs_close(h);
    char *txt = get_file(g_path);
    CHECK(txt && strstr(txt, "\"future\"") != NULL);
    free(txt);
}

/* 落盘失败后换一个新值重试；不认识的键撑过 256 KiB 时丢掉它们以保证设置能读回；键含 \u0000、重复键 */
/* 损坏文件改名失败（.bad 的位置被一个非空目录占着）：不落盘，原文件保持原样 */
static void corrupt_rename_fails(void) {
    char bad[1300], inner[1400];
    snprintf(bad, sizeof bad, "%s.bad", g_path);
    snprintf(inner, sizeof inner, "%s" SEP "x", bad);
    CHECK_INT(cc_path_mkdirs(bad), 0);
    put_file(inner, "x");
    put_file(g_path, "{broken");
    cc_prefs *h = cc_prefs_open(g_path);
    cc_app_prefs p;
    cc_prefs_read(h, &p);
    p.theme = CC_THEME_DARK;
    CHECK_INT(cc_prefs_write(h, &p, NULL), CC_ERR_IO);
    cc_prefs_close(h);
    char *txt = get_file(g_path);
    CHECK_STR(txt, "{broken");
    free(txt);
    cc_path_remove_tree(bad);
    cc_path_remove(g_path);
}

void test_prefs_edge_docs(void) {
    fresh();
    char path[1200];
    snprintf(path, sizeof path, "%s" SEP "sub" SEP "prefs.json", g_dir);
    cc_prefs *h = cc_prefs_open(path);
    cc_app_prefs p, q;
    cc_prefs_read(h, &p);
    p.theme = CC_THEME_LIGHT;
    CHECK(cc_prefs_write(h, &p, NULL) != 0);
    char sub[1200];
    snprintf(sub, sizeof sub, "%s" SEP "sub", g_dir);
    CHECK_INT(cc_path_mkdirs(sub), 0);
    p.send_key = CC_SEND_MOD_ENTER;
    uint32_t ch = 0;
    CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
    CHECK_INT(ch, CC_PREF_SEND_KEY);
    cc_prefs_close(h);
    h = cc_prefs_open(path);
    cc_prefs_read(h, &q);
    CHECK_INT(q.theme, CC_THEME_LIGHT);
    CHECK_INT(q.send_key, CC_SEND_MOD_ENTER);
    cc_prefs_close(h);
    corrupt_rename_fails();

    /* 未知键约 255 KiB：读得进来，写回会超过上限 → 丢掉未知键 */
    size_t big = 255 * 1024;
    char *js = malloc(big + 64);
    int k = snprintf(js, 64, "{\"theme\":\"dark\",\"blob\":\"");
    memset(js + k, 'b', big - (size_t)k - 8);
    snprintf(js + big - 8, 64, "\"}");
    put_file(g_path, js);
    free(js);
    h = cc_prefs_open(g_path);
    cc_prefs_read(h, &p);
    CHECK_INT(p.theme, CC_THEME_DARK);
    snprintf(p.download_dir, sizeof p.download_dir, "/%01000d", 0);
    CHECK_INT(cc_prefs_write(h, &p, NULL), 0);
    cc_prefs_close(h);
    h = cc_prefs_open(g_path);
    cc_prefs_read(h, &q);
    CHECK(same(&p, &q));
    cc_prefs_close(h);
    char *txt = get_file(g_path);
    CHECK(txt && !strstr(txt, "\"blob\""));
    free(txt);

    /* 含 \u0000 的键丢弃（截断后会和已知键或彼此混淆）；重复的已知键取第一个 */
    put_file(g_path, "{\"theme\":\"light\",\"theme\":\"dark\",\"language\\u0000x\":1,\"foo\\u0000bar\":2,\"foo\\u0000baz\":3,\"ok\":4}");
    h = cc_prefs_open(g_path);
    cc_prefs_read(h, &p);
    CHECK_INT(p.theme, CC_THEME_LIGHT);
    p.resident = true;
    CHECK_INT(cc_prefs_write(h, &p, NULL), 0);
    cc_prefs_close(h);
    txt = get_file(g_path);
    CHECK(txt && strstr(txt, "\"ok\":4") && !strstr(txt, "\"foo\"") && !strstr(txt, "\"language\":1"));
    free(txt);
}

void test_account_prefs_limits(void) {
    fresh();
    cc_store *s = NULL;
    CHECK_INT(cc_store_open(g_dir, "u2", &s), 0);
    if (!s) return;
    cc_account_prefs *a = cc_account_prefs_load(s);
    /* 层数与大小 */
    char deep[200];
    int n = 0;
    for (int i = 0; i < 33; i++) n += snprintf(deep + n, sizeof deep - (size_t)n, i ? "[" : "{\"a\":");
    for (int i = 1; i < 33; i++) n += snprintf(deep + n, sizeof deep - (size_t)n, "]");
    snprintf(deep + n, sizeof deep - (size_t)n, "}");
    CHECK_INT(cc_account_prefs_chat_set(a, "r", deep), CC_ERR_INVALID);
    char *big = malloc(20000);
    memcpy(big, "{\"a\":\"", 6);
    memset(big + 6, 'x', 17000);
    memcpy(big + 17006, "\"}", 3);
    CHECK_INT(cc_account_prefs_chat_set(a, "r", big), CC_ERR_TOO_BIG);
    /* 总量：每条约 15 KiB，到 4 MiB 附近被拒；已接受的全部能存能读回 */
    memset(big + 6, 'y', 15000);
    memcpy(big + 15006, "\"}", 3);
    int accepted = 0, rc = 0;
    char room[32];
    for (int i = 0; i < 400 && rc == 0; i++) {
        snprintf(room, sizeof room, "room-%03d", i);
        rc = cc_account_prefs_chat_set(a, room, big);
        if (rc == 0) accepted++;
    }
    CHECK_INT(rc, CC_ERR_TOO_BIG);
    CHECK(accepted > 200 && accepted < 300);
    CHECK_INT(cc_account_prefs_set_translate(a, true, "es"), 0);
    CHECK_INT(cc_account_prefs_save(a, s), 0);
    cc_account_prefs_free(a);
    a = cc_account_prefs_load(s);
    CHECK(cc_account_prefs_auto_translate(a));
    snprintf(room, sizeof room, "room-%03d", accepted - 1);
    char *j = cc_account_prefs_chat_get(a, room);
    CHECK(j && strlen(j) == 15008);
    free(j);
    cc_account_prefs_free(a);
    free(big);

    /* 第五轮复核：总量按转义后的键计算——键里全是 " 时也不会接受了之后存不进去 */
    {
        cc_account_prefs *q = cc_account_prefs_load(NULL);
        char qroom[260];
        memset(qroom, '"', 250);
        int qrc = 0, qn = 0;
        for (int i = 0; i < 20000 && qrc == 0; i++) {
            snprintf(qroom + 250, 10, "%06d", i);
            qrc = cc_account_prefs_chat_set(q, qroom, "{}");
            if (qrc == 0) qn++;
        }
        CHECK_INT(qrc, CC_ERR_TOO_BIG);
        CHECK(qn > 7000 && qn < 9000);
        cc_store *qs = NULL;
        CHECK_INT(cc_store_open(g_dir, "u_quote", &qs), 0);
        if (qs) {
            CHECK_INT(cc_account_prefs_save(q, qs), 0);
            cc_account_prefs *r = cc_account_prefs_load(qs);
            snprintf(qroom + 250, 10, "%06d", qn - 1);
            j = cc_account_prefs_chat_get(r, qroom);
            CHECK_STR(j, "{}");
            free(j);
            cc_account_prefs_free(r);
            cc_store_close(qs);
        }
        cc_account_prefs_free(q);
    }

    /* 第五、六轮复核：超过上限的文件不读进内存，整个改名成 prefs-bad，按默认值重新开始 */
    {
        size_t hn = (4u << 20) + 10;
        char *huge = malloc(hn);
        memset(huge, ' ', hn);
        memcpy(huge, "{\"auto_translate\":true}", 23);
        CHECK_INT(cc_store_write(s, "prefs", huge, hn), 0);
        free(huge);
        a = cc_account_prefs_load(s);
        CHECK(!cc_account_prefs_auto_translate(a));
        char *bad = NULL;
        size_t bn = 0;
        CHECK_INT(cc_store_read(s, "prefs-bad", &bad, &bn), 0); /* 整个改名留作诊断 */
        CHECK_INT(bn, hn);
        free(bad);
        CHECK_INT(cc_store_read(s, "prefs", &bad, &bn), 1);
        free(bad);
        CHECK_INT(cc_account_prefs_save(a, s), 0);
        cc_account_prefs_free(a);
    }

    /* 损坏：另存 prefs-bad，再保存时写新文件 */
    CHECK_INT(cc_store_write(s, "prefs", "{\"auto_translate\":true,\"chats\":{\"r\":{}}", 38), 0);
    a = cc_account_prefs_load(s);
    CHECK(!cc_account_prefs_auto_translate(a));
    char *raw = NULL;
    size_t rn = 0;
    CHECK_INT(cc_store_read(s, "prefs-bad", &raw, &rn), 0);
    CHECK(raw && rn == 38);
    free(raw);
    CHECK_INT(cc_account_prefs_save(a, s), 0);
    cc_account_prefs_free(a);

    /* 重复的会话取第一个；2 万个会话加载不是平方级 */
    {
        size_t cap = 20000 * 40 + 64;
        char *doc = malloc(cap);
        size_t m = (size_t)snprintf(doc, cap, "{\"chats\":{\"dup\":{\"v\":1},\"dup\":{\"v\":2}");
        for (int i = 0; i < 20000; i++) m += (size_t)snprintf(doc + m, cap - m, ",\"c%05d\":{\"v\":%d}", 19999 - i, i);
        m += (size_t)snprintf(doc + m, cap - m, "}}");
        CHECK_INT(cc_store_write(s, "prefs", doc, m), 0);
        free(doc);
        uint64_t t0 = cc_now_ms();
        a = cc_account_prefs_load(s);
        uint64_t ms = cc_now_ms() - t0;
        if (ms >= 1000) printf("  2 万个会话加载 %llu ms\n", (unsigned long long)ms);
        CHECK(ms < 1000);
        j = cc_account_prefs_chat_get(a, "dup");
        CHECK_STR(j, "{\"v\":1}");
        free(j);
        j = cc_account_prefs_chat_get(a, "c00000");
        CHECK_STR(j, "{\"v\":19999}");
        free(j);
        CHECK_INT(cc_account_prefs_chat_set(a, "c00000", NULL), 0);
        CHECK(cc_account_prefs_chat_get(a, "c00000") == NULL);
        j = cc_account_prefs_chat_get(a, "c00001");
        CHECK_STR(j, "{\"v\":19998}");
        free(j);
        /* 删除后其余会话仍按序可查（首、中、尾） */
        CHECK_INT(cc_account_prefs_chat_set(a, "c10000", NULL), 0);
        static const char *probe[] = { "c19999", "c09999", "c10001", "c00002", "dup" };
        for (size_t pi = 0; pi < sizeof probe / sizeof *probe; pi++) {
            j = cc_account_prefs_chat_get(a, probe[pi]);
            CHECK(j != NULL);
            free(j);
        }
        cc_account_prefs_free(a);
    }

    /* 读不了：保存返回 IO，不覆盖 */
    char pf[1300];
    snprintf(pf, sizeof pf, "%s" SEP "prefs.dat", cc_store_dir(s));
    CHECK_INT(cc_store_write(s, "prefs", "{\"auto_translate\":true}", 23), 0);
#ifdef _WIN32
    cc_file *blocker = NULL;
    CHECK_INT(cc_file_lock(pf, &blocker), 0);
#else
    CHECK_INT(chmod(pf, 0), 0);
#endif
    a = cc_account_prefs_load(s);
    CHECK(!cc_account_prefs_auto_translate(a));
    CHECK_INT(cc_account_prefs_save(a, s), CC_ERR_IO);
    cc_account_prefs_free(a);
#ifdef _WIN32
    cc_file_close(blocker);
#else
    chmod(pf, 0600);
#endif
    a = cc_account_prefs_load(s);
    CHECK(cc_account_prefs_auto_translate(a));
    cc_account_prefs_free(a);
    cc_store_close(s);
}

/* 经核心：读不了时 set 返回 IO 但事件照推；data_dir 末尾带分隔符 */
void test_core_prefs_io(void) {
    fresh();
    char data[1200], path[1300];
    snprintf(data, sizeof data, "%s" SEP, g_dir);
    snprintf(path, sizeof path, "%s" SEP "prefs.json", g_dir);
    put_file(path, "{\"theme\":\"light\"}");
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = "http://127.0.0.1";
    cfg.platform = "test";
    cfg.data_dir = data;
    cc_core *c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (!c) return;
    cc_app_prefs p;
    cc_prefs_get(c, &p);
    CHECK_INT(p.theme, CC_THEME_LIGHT); /* 末尾分隔符不影响路径 */
    cc_core_destroy(c);
#ifdef _WIN32
    cc_file *blocker = NULL;
    CHECK_INT(cc_file_lock(path, &blocker), 0);
#else
    CHECK_INT(chmod(path, 0), 0);
#endif
    c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (c) {
        cc_prefs_get(c, &p);
        CHECK_INT(p.theme, CC_THEME_SYSTEM);
        p.theme = CC_THEME_DARK;
        CHECK_INT(cc_prefs_set(c, &p), CC_ERR_IO);
        const cc_event *ev = NULL;
        size_t n = cc_events_poll(c, &ev);
        CHECK_INT((int)n, 1);
        if (n == 1) CHECK_INT(ev[0].code, CC_PREF_THEME);
        cc_core_destroy(c);
    }
#ifdef _WIN32
    cc_file_close(blocker);
#else
    chmod(path, 0600);
#endif
    char *txt = get_file(path);
    CHECK(txt && strstr(txt, "light"));
    free(txt);
}

/* ---------------------------------------------------------------- T020/T021 登记的核心缺口 3：请求头语言 */

/* 不建核心读保存的偏好：只读、不改名损坏文件、不落盘 */
void test_prefs_peek(void) {
    fresh();
    cc_app_prefs p, d;
    cc_prefs_defaults(&d);
    CHECK_INT(cc_prefs_peek(NULL, &p), CC_ERR_INVALID);
    CHECK(same(&p, &d));
    CHECK_INT(cc_prefs_peek("", &p), CC_ERR_INVALID);
    CHECK_INT(cc_prefs_peek(g_dir, NULL), CC_ERR_INVALID);
    CHECK_INT(cc_prefs_peek(g_dir, &p), 1); /* 没保存过 */
    CHECK(same(&p, &d));
    CHECK(!exists(g_path));                 /* 不落盘 */
    put_file(g_path, "{\"language\":\"zh-Hans\",\"accent\":\"rose\",\"zz\":1}");
    p.language[0] = 0;
    CHECK_INT(cc_prefs_peek(g_dir, &p), 0);
    CHECK_STR(p.language, "zh-Hans");
    CHECK_STR(p.accent, "rose");
    char withsep[1100];
    snprintf(withsep, sizeof withsep, "%s" SEP, g_dir);
    CHECK_INT(cc_prefs_peek(withsep, &p), 0);
    CHECK_STR(p.language, "zh-Hans");
    /* 损坏：默认值，文件原样留着（不改名 .bad，交给核心打开时处理） */
    put_file(g_path, "{\"language\":");
    CHECK_INT(cc_prefs_peek(g_dir, &p), CC_ERR_FORMAT);
    CHECK(same(&p, &d));
    char bad[1200];
    snprintf(bad, sizeof bad, "%s.bad", g_path);
    CHECK(exists(g_path) && !exists(bad));
    char *raw = get_file(g_path);
    CHECK(raw && !strcmp(raw, "{\"language\":"));
    free(raw);
}

static struct {
    cc_mutex mu;
    char lang[32];
    int n;
} g_hl;

static void hl_srv(void *user, const char *method, const char *path, const char *head, const char *body, testsrv_reply *out) {
    (void)user;
    (void)method;
    (void)path;
    (void)body;
    cc_mutex_lock(&g_hl.mu);
    g_hl.lang[0] = 0;
    static const char name[] = "x-app-lang";
    size_t nl = strlen(name);
    for (const char *p = strstr(head, "\r\n"); p; p = strstr(p + 2, "\r\n")) {
        const char *l = p + 2;
        size_t i = 0;
        for (; i < nl; i++) {
            char a = l[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (a != name[i]) break;
        }
        if (i < nl || l[nl] != ':') continue;
        const char *v = l + nl + 1;
        while (*v == ' ') v++;
        const char *e = strstr(v, "\r\n");
        size_t n = e ? (size_t)(e - v) : strlen(v);
        if (n >= sizeof g_hl.lang) n = sizeof g_hl.lang - 1;
        memcpy(g_hl.lang, v, n);
        g_hl.lang[n] = 0;
        break;
    }
    g_hl.n++;
    cc_mutex_unlock(&g_hl.mu);
    out->status = 200;
    snprintf(out->body, sizeof out->body, "{}");
}

/* 发一个诊断请求，取服务端收到的 X-App-Lang */
static void hl_req(cc_core *c, char *lang, size_t cap) {
    cc_mutex_lock(&g_hl.mu);
    int before = g_hl.n;
    cc_mutex_unlock(&g_hl.mu);
    cc_req r = cc_diag_api_get(c, "/settings/general", NULL);
    CHECK(r != 0);
    uint64_t end = cc_now_ms() + 5000;
    bool done = false;
    while (!done && cc_now_ms() < end) {
        const cc_event *ev = NULL;
        size_t n = cc_events_poll(c, &ev);
        for (size_t i = 0; i < n; i++) done |= ev[i].req == r && (ev[i].kind == CC_EV_DONE || ev[i].kind == CC_EV_FAILED);
        if (!done) cc_sleep_ms(5);
    }
    CHECK(done);
    cc_mutex_lock(&g_hl.mu);
    CHECK(g_hl.n == before + 1);
    snprintf(lang, cap, "%s", g_hl.lang);
    cc_mutex_unlock(&g_hl.mu);
}

/* 运行中设定请求头语言：立即生效；设过之后保存的语言偏好变化不再改请求头；参数校验 */
void test_core_set_language(void) {
    fresh();
    cc_mutex_init(&g_hl.mu);
    g_hl.n = 0;
    testsrv_handler = hl_srv;
    testsrv_handler_user = NULL;
    int port = 0;
    testsrv *s = testsrv_start(SRV_HTTP_FN, &port);
    CHECK(s != NULL);
    if (!s) return;
    char base[64], data[1200], lang[32];
    snprintf(base, sizeof base, "http://127.0.0.1:%d", port);
    snprintf(data, sizeof data, "%s" SEP "data", g_dir);
    CHECK_INT(cc_path_mkdirs(data), 0);
    char pf[1300];
    snprintf(pf, sizeof pf, "%s" SEP "prefs.json", data);
    put_file(pf, "{\"language\":\"zh-Hans\"}");
    cc_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.api_base_url = base;
    cfg.platform = "macos";
    cfg.app_version = "4.2.0";
    cfg.ui_language = "es";
    cfg.data_dir = data;
    cc_core *c = cc_core_create(&cfg);
    CHECK(c != NULL);
    if (!c) {
        testsrv_stop(s, NULL);
        return;
    }
    hl_req(c, lang, sizeof lang);
    CHECK_STR(lang, "zh"); /* 没设过：保存的偏好优先（原有行为） */
    /* 参数不合法：不改 */
    CHECK_INT(cc_core_set_language(NULL, "es"), CC_ERR_INVALID);
    CHECK_INT(cc_core_set_language(c, NULL), CC_ERR_INVALID);
    CHECK_INT(cc_core_set_language(c, ""), CC_ERR_INVALID);
    CHECK_INT(cc_core_set_language(c, "es\r\nX: 1"), CC_ERR_INVALID);
    CHECK_INT(cc_core_set_language(c, "es-aaaaaaaaaaaaaaaaaa"), CC_ERR_INVALID);
    hl_req(c, lang, sizeof lang);
    CHECK_STR(lang, "zh");
    /* 设定（版本策略算出的西语）：下一个请求就用它 */
    CHECK_INT(cc_core_set_language(c, "es"), 0);
    hl_req(c, lang, sizeof lang);
    CHECK_STR(lang, "es");
    /* 之后保存的语言偏好变了：请求头仍由界面决定 */
    cc_app_prefs p;
    cc_prefs_get(c, &p);
    snprintf(p.language, sizeof p.language, "zh-Hant");
    CHECK_INT(cc_prefs_set(c, &p), 0);
    hl_req(c, lang, sizeof lang);
    CHECK_STR(lang, "es");
    CHECK_INT(cc_core_set_language(c, "zh-Hant"), 0);
    hl_req(c, lang, sizeof lang);
    CHECK_STR(lang, "zh");
    cc_core_destroy(c);
    testsrv_stop(s, NULL);
    cc_mutex_destroy(&g_hl.mu);
}

/* 022 T050：自动下载偏好：默认值、判断函数、落盘往返、取值校验、宽松读取与未知键保留 */
void test_prefs_auto_download(void) {
    fresh();
    cc_app_prefs p;
    cc_prefs_defaults(&p);
    CHECK_INT(p.auto_dl_max_mb, 20);
    CHECK(p.auto_dl[CC_AD_IMAGE][0] && p.auto_dl[CC_AD_IMAGE][1] && p.auto_dl[CC_AD_VOICE][1]);
    CHECK(p.auto_dl[CC_AD_VIDEO][0] && !p.auto_dl[CC_AD_VIDEO][1] && p.auto_dl[CC_AD_FILE][0] && !p.auto_dl[CC_AD_FILE][1]);
    /* 判断：开关、上限（含边界）、大小未知、不限、类型越界 */
    CHECK(cc_prefs_auto_download(&p, CC_AD_IMAGE, true, 20u * 1024 * 1024));
    CHECK(!cc_prefs_auto_download(&p, CC_AD_IMAGE, true, 20u * 1024 * 1024 + 1));
    CHECK(!cc_prefs_auto_download(&p, CC_AD_IMAGE, true, 0));
    CHECK(!cc_prefs_auto_download(&p, CC_AD_FILE, true, 1));
    CHECK(!cc_prefs_auto_download(&p, -1, false, 1) && !cc_prefs_auto_download(&p, 4, false, 1));
    p.auto_dl_max_mb = 0;
    CHECK(cc_prefs_auto_download(&p, CC_AD_IMAGE, false, 0) && cc_prefs_auto_download(&p, CC_AD_IMAGE, false, (uint64_t)1 << 40));
    /* 往返，变化位 */
    cc_prefs *h = cc_prefs_open(g_path);
    uint32_t ch = 0;
    p.auto_dl[CC_AD_FILE][1] = true;
    p.auto_dl[CC_AD_VOICE][0] = false;
    p.auto_dl_max_mb = 50;
    CHECK_INT(cc_prefs_write(h, &p, &ch), 0);
    CHECK_INT((int)ch, (int)CC_PREF_AUTO_DOWNLOAD);
    cc_prefs_close(h);
    h = cc_prefs_open(g_path);
    cc_app_prefs q;
    cc_prefs_read(h, &q);
    CHECK(q.auto_dl[CC_AD_FILE][1] && !q.auto_dl[CC_AD_VOICE][0] && q.auto_dl[CC_AD_IMAGE][0]);
    CHECK_INT(q.auto_dl_max_mb, 50);
    /* 越界上限拒绝 */
    q.auto_dl_max_mb = 5000;
    CHECK_INT(cc_prefs_write(h, &q, NULL), CC_ERR_INVALID);
    q.auto_dl_max_mb = -1;
    CHECK_INT(cc_prefs_write(h, &q, NULL), CC_ERR_INVALID);
    cc_prefs_close(h);
    /* 宽松读取：坏字段用默认，其余照常；未知键保留 */
    put_file(g_path, "{\"auto_download\":{\"image\":{\"group\":false,\"x\":1},\"video\":5,\"max_mb\":\"big\",\"future\":[1]}}");
    h = cc_prefs_open(g_path);
    cc_prefs_read(h, &q);
    CHECK(!q.auto_dl[CC_AD_IMAGE][1] && q.auto_dl[CC_AD_IMAGE][0] && !q.auto_dl[CC_AD_VIDEO][1]);
    CHECK_INT(q.auto_dl_max_mb, 20);
    q.auto_dl_max_mb = 8;
    CHECK_INT(cc_prefs_write(h, &q, NULL), 0);
    cc_prefs_close(h);
    char *txt = get_file(g_path);
    CHECK(txt && strstr(txt, "\"future\":[1]") != NULL && strstr(txt, "\"max_mb\":8") != NULL);
    free(txt);
}
