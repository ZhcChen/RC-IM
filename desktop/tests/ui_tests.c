/* 界面层纯 C 单测（不依赖 CUI、不开窗口）：设计资源表（T088）、多语言底座（T089）、bridge 与假核心（T087，见 ui_bridge_tests.c）、基础组件纯逻辑（T090，见 ui_comp_tests.c）。
 * 运行：make desktop.test（会先跑 core_tests），或单独 desktop/build/ui_tests。 */
#include <stdlib.h>
#include "theme/v4_emoji.h"
#include "theme/v4_icons.h"
#include "theme/v4_tokens.h"
#include "i18n/i18n.h"
#include "i18n/i18n_data.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "ui_check.h"

int g_fail, g_checks;

/* 编译期常量的检查（不计入运行时断言） */
#define STATIC_CHECK(cond, tag) typedef char static_check_##tag[(cond) ? 1 : -1]

/* ---------------- T088 设计资源 ---------------- */

STATIC_CHECK(V4_ACCENT_COUNT == 9, accent_count);
STATIC_CHECK(V4_AVATAR_GRADIENT_COUNT == 7, avatar_count);
STATIC_CHECK(V4_FS_MD == 15 && V4_R_BUBBLE == 18 && V4_DUR_MS == 180, common_tokens);
STATIC_CHECK(V4_EMOJI_COUNT == 73, emoji_count);
STATIC_CHECK(I18N_KEY_COUNT >= 1688, i18n_key_count);   /* 桌面端文案源（T060）只增不减；用 >= 避免并行加键互相冲突 */

static void test_tokens(void) {
    /* 与 ui-v4/shared/tokens.css 抽查：浅色 --bg、深色 --bubble-out（telegram）、--accent-soft 带透明度 */
    CHECK(v4_themes[V4_THEME_LIGHT].bg == 0xffffffffu);
    CHECK(v4_themes[V4_THEME_DARK].bg == 0x212121ffu);
    CHECK(v4_accents[V4_ACCENT_TELEGRAM].theme[V4_THEME_LIGHT].accent == 0x3390ecffu);
    CHECK(v4_accents[V4_ACCENT_TELEGRAM].theme[V4_THEME_DARK].bubble_out == 0x2b5278ffu);
    CHECK(v4_accents[V4_ACCENT_TELEGRAM].theme[V4_THEME_LIGHT].accent_soft == 0x3390ec1fu);
    CHECK(v4_accent_find("telegram") == V4_ACCENT_TELEGRAM);
    CHECK(v4_accent_find("graphite") == V4_ACCENT_GRAPHITE);
    CHECK(v4_accent_find("nope") == -1);
    CHECK(v4_accent_find(NULL) == -1);
    /* 9 个主色逐个对照 ui-v4/shared/accents.js（id、浅色主色、深色主色），并确认 accent 字段没有串位：
     * 主色派生的 link 与 accent 相同、accent_soft 是 accent 同色带透明度 */
    static const struct { const char *id; uint32_t light, dark; } want[V4_ACCENT_COUNT] = {
        { "telegram", 0x3390ecffu, 0x5aa7f2ffu }, { "chatly", 0x14b8a6ffu, 0x2dd4bfffu },
        { "violet", 0x8b5cf6ffu, 0xa78bfaffu },   { "pink", 0xec4899ffu, 0xf472b6ffu },
        { "orange", 0xf2700cffu, 0xfb923cffu },   { "green", 0x16a34affu, 0x4ade80ffu },
        { "indigo", 0x4f46e5ffu, 0x818cf8ffu },   { "rose", 0xe11d48ffu, 0xfb7185ffu },
        { "graphite", 0x4b5563ffu, 0x9ca3afffu },
    };
    for (int i = 0; i < V4_ACCENT_COUNT; i++) {
        CHECK_STR(v4_accents[i].id, want[i].id);
        CHECK(v4_accent_find(want[i].id) == i);
        CHECK(v4_accents[i].theme[V4_THEME_LIGHT].accent == want[i].light);
        CHECK(v4_accents[i].theme[V4_THEME_DARK].accent == want[i].dark);
        for (int t = 0; t < V4_THEME_COUNT; t++) {
            const v4_accent_tokens *a = &v4_accents[i].theme[t];
            CHECK((a->accent_soft & 0xffffff00u) == (a->accent & 0xffffff00u) && (a->accent_soft & 0xff) < 0xff);
            CHECK(a->accent_text == 0xffffffffu);
        }
    }
    CHECK(v4_avatar_gradients[0].from == 0xff885effu && v4_avatar_gradients[0].to == 0xff516affu);
    CHECK(v4_wallpaper.dot_count == 4 && v4_wallpaper.tile == 120.0f);
    CHECK(V4_FS_MD == 15 && V4_R_BUBBLE == 18 && V4_DUR_MS == 180);
}

static void test_icons(void) {
    /* 排序且无重复（二分查找的前提） */
    for (int i = 1; i < V4_ICON_COUNT; i++) CHECK(strcmp(v4_icons[i - 1].name, v4_icons[i].name) < 0);
    for (int i = 0; i < V4_ICON_COUNT; i++) {
        const v4_icon_def *d = v4_icon_find(v4_icons[i].name);
        CHECK(d == &v4_icons[i]);
        /* 编码自洽：逐个图形走到末尾正好等于 len，点数不超过 V4_ICON_MAX_POINTS */
        int k = 0, ok = 1;
        while (k < d->len) {
            int kind = (int)d->data[k], n = (int)d->data[k + 1];
            if (kind < 0 || kind > 3 || n > V4_ICON_MAX_POINTS) { ok = 0; break; }
            k += 2 + (kind == 3 ? 3 : 2 * n);
        }
        CHECK(ok && k == d->len);
    }
    /* 原型界面在用的名字与新名字（设计稿两端不同的图标在 export 里带 _desktop 后缀） */
    const char *used[] = { "menu", "search", "moreH", "dpNet", "markUnread", "wifiOff", "smile", "send" };
    for (size_t i = 0; i < sizeof used / sizeof used[0]; i++) CHECK(v4_icon_find(used[i]) != NULL);
    const v4_icon_def *flag = v4_icon_find("flag"), *more = v4_icon_find("moreH");
    CHECK(flag != NULL && more != NULL);
    if (flag) CHECK_STR(flag->file, "flag_desktop");
    if (more) CHECK_STR(more->file, "more_h");
    CHECK(v4_icon_find("arrowUp") == NULL); /* 只有手机端用的图标不进桌面表 */
    CHECK(v4_icon_find("") == NULL && v4_icon_find(NULL) == NULL);
}

static void test_emoji(void) {
    const v4_emoji_def *e = v4_emoji_find("\xF0\x9F\x98\x80", -1); /* 😀 */
    CHECK(e && strcmp(e->asset, "1f600") == 0 && e->panel == 1 && e->has_image == 1);
    /* ❤️ 带/不带 FE0F 都能找到 */
    const v4_emoji_def *h1 = v4_emoji_find("\xE2\x9D\xA4\xEF\xB8\x8F", -1);
    const v4_emoji_def *h2 = v4_emoji_find("\xE2\x9D\xA4", -1);
    CHECK(h1 && h1 == h2 && strcmp(h1->asset, "2764") == 0);
    /* 😮 只用于快捷回应，没有入库的预渲染图 */
    const v4_emoji_def *o = v4_emoji_find("\xF0\x9F\x98\xAE", -1);
    CHECK(o && o->panel == 0 && o->has_image == 0);
    CHECK(v4_emoji_find("a", -1) == NULL);
    CHECK(v4_emoji_find("\xF0\x9F\x98\x80x", -1) == NULL); /* 多出字符不算匹配 */
    int panel = 0;
    for (int i = 0; i < V4_EMOJI_COUNT; i++) panel += v4_emojis[i].panel;
    CHECK(panel == 72);
}

/* ---------------- T089 多语言 ---------------- */

/* D42：中文界面的“归档会话”不能写成“删除会话”（归档确认框、会话菜单项）；各语言键完整性由 test_i18n_keys 保证 */
static void test_i18n_archive_zh(void) {
    CHECK(!strcmp(ui_tr_in(UI_LANG_ZH, I18N_chatMenuArchive), "归档会话"));
    CHECK(!strcmp(ui_tr_in(UI_LANG_ZH, I18N_chatMenuArchiveTitle), "归档会话？"));
    CHECK(!strcmp(ui_tr_in(UI_LANG_ZH_HANT, I18N_chatMenuArchive), "歸檔會話"));
    CHECK(!strcmp(ui_tr_in(UI_LANG_ZH_HANT, I18N_chatMenuArchiveTitle), "歸檔會話？"));
    for (int l = 0; l < UI_LANG_COUNT; l++)
        CHECK(ui_tr_in((ui_lang)l, I18N_chatMenuArchive)[0] && ui_tr_in((ui_lang)l, I18N_chatMenuArchiveTitle)[0]);
}

static void test_i18n_keys(void) {
    CHECK(ui_i18n_find("convComposerPlaceholder") == I18N_convComposerPlaceholder);
    CHECK(ui_i18n_find("noSuchKey") == -1 && ui_i18n_find("") == -1 && ui_i18n_find(NULL) == -1);
    for (int i = 0; i < I18N_KEY_COUNT; i++) {
        CHECK(ui_i18n_find(ui_i18n_key_name((ui_msg_id)i)) == i);
        if (i) CHECK(strcmp(ui_i18n_key_name((ui_msg_id)(i - 1)), ui_i18n_key_name((ui_msg_id)i)) < 0);
    }
    /* 9 种语言的生成表本身每个键都有非空文案（直接查表，不经回退） */
    int empty = 0;
    for (int l = 0; l < UI_LANG_COUNT; l++)
        for (int i = 0; i < I18N_KEY_COUNT; i++) {
            const char *s = ui_i18n_tables[l][i];
            if (!s || !*s) {
                if (empty++ < 5) fprintf(stderr, "  %s 缺译：%s\n", ui_lang_code((ui_lang)l), ui_i18n_key_name((ui_msg_id)i));
            }
        }
    CHECK(empty == 0);
    CHECK_STR(ui_tr_in(UI_LANG_EN, (ui_msg_id)-1), "");
    CHECK_STR(ui_tr_in(UI_LANG_EN, I18N_KEY_COUNT), "");
}

static void test_i18n_switch(void) {
    CHECK(ui_i18n_lang() == UI_LANG_ZH); /* 默认简体中文 */
    CHECK_STR(TR(convComposerPlaceholder), "输入消息…");
    const char *before = TR(convComposerPlaceholder);
    ui_i18n_set_lang(UI_LANG_EN);
    CHECK_STR(TR(convComposerPlaceholder), "Type a message…");
    CHECK_STR(before, "输入消息…"); /* 切换前拿到的指针仍有效（静态数据） */
    ui_i18n_set_lang(UI_LANG_ZH_HANT);
    CHECK_STR(TR(convComposerPlaceholder), "輸入訊息…");
    ui_i18n_set_lang(UI_LANG_JA);
    CHECK_STR(TR(convComposerPlaceholder), "メッセージを入力してください…");
    ui_i18n_set_lang((ui_lang)99); /* 非法值忽略 */
    CHECK(ui_i18n_lang() == UI_LANG_JA);
    ui_i18n_set_lang(UI_LANG_ZH);
    CHECK_STR(ui_tr_in((ui_lang)-5, I18N_convComposerPlaceholder), "输入消息…");
}

static void test_i18n_fallback(void) {
    ui_lang ch[4];
    int n = ui_i18n_fallback_chain(UI_LANG_ZH_HANT, ch);
    CHECK(n == 3 && ch[0] == UI_LANG_ZH_HANT && ch[1] == UI_LANG_ZH && ch[2] == UI_LANG_EN);
    n = ui_i18n_fallback_chain(UI_LANG_RU, ch);
    CHECK(n == 3 && ch[0] == UI_LANG_RU && ch[1] == UI_LANG_EN && ch[2] == UI_LANG_ZH);
    n = ui_i18n_fallback_chain(UI_LANG_EN, ch);
    CHECK(n == 2 && ch[0] == UI_LANG_EN && ch[1] == UI_LANG_ZH);
    n = ui_i18n_fallback_chain(UI_LANG_ZH, ch);
    CHECK(n == 2 && ch[0] == UI_LANG_ZH && ch[1] == UI_LANG_EN);

    /* 构造缺译表：key 在 ru 缺译 → en；en 也缺 → zh；只有 zh_Hant 缺 → zh；全缺 → 键名 */
    static const char *zh[I18N_KEY_COUNT], *en[I18N_KEY_COUNT], *ru[I18N_KEY_COUNT], *hant[I18N_KEY_COUNT];
    const char *const *tables[UI_LANG_COUNT] = { 0 };
    tables[UI_LANG_ZH] = zh;
    tables[UI_LANG_EN] = en;
    tables[UI_LANG_RU] = ru;
    tables[UI_LANG_ZH_HANT] = hant;
    ui_msg_id k = I18N_convComposerPlaceholder;
    zh[k] = "中";
    en[k] = "EN";
    CHECK_STR(ui_i18n_lookup(tables, UI_LANG_RU, k), "EN");
    CHECK_STR(ui_i18n_lookup(tables, UI_LANG_ZH_HANT, k), "中");
    CHECK_STR(ui_i18n_lookup(tables, UI_LANG_DE, k), "EN"); /* tables[de] 为 NULL */
    ru[k] = "RU";
    CHECK_STR(ui_i18n_lookup(tables, UI_LANG_RU, k), "RU");
    en[k] = NULL;
    CHECK_STR(ui_i18n_lookup(tables, UI_LANG_FR, k), "中");
    zh[k] = NULL;
    CHECK_STR(ui_i18n_lookup(tables, UI_LANG_FR, k), "convComposerPlaceholder");
}

static void test_i18n_params(void) {
    char buf[256];
    ui_i18n_set_lang(UI_LANG_EN);
    TRF(buf, unreadCountLabel, UI_ARG_INT("count", 1234));
    CHECK_STR(buf, "1,234 unread messages");
    TRF(buf, groupBanTitle, UI_ARG_STR("name", "Ana"));
    CHECK_STR(buf, "Ban Ana?");
    /* index/total 是普通 int（不分组），date/time 由调用方传字符串 */
    TRF(buf, attachViewerMeta, UI_ARG_INT("index", 1234), UI_ARG_INT("total", 5000), UI_ARG_STR("date", "Dec 6"),
        UI_ARG_STR("time", "14:05"));
    CHECK_STR(buf, "1234 / 5000 • Dec 6 14:05");
    /* 缺参数原样保留 */
    TRF(buf, groupBanTitle, UI_ARG_STR("other", "x"));
    CHECK_STR(buf, "Ban {name}?");
    TRF0(buf, convComposerPlaceholder);
    CHECK_STR(buf, "Type a message…");
    ui_i18n_set_lang(UI_LANG_ZH);
    TRF(buf, unreadCountLabel, UI_ARG_INT("count", -1234567));
    CHECK_STR(buf, "-1,234,567 条未读消息");

    ui_arg c = UI_ARG_INT("count", 1234567);
    ui_trf_in(UI_LANG_DE, buf, sizeof buf, I18N_unreadCountLabel, &c, 1);
    CHECK_STR(buf, "1.234.567 ungelesene Nachrichten");
    ui_trf_in(UI_LANG_FR, buf, sizeof buf, I18N_unreadCountLabel, &c, 1);
    CHECK_STR(buf, "1\xE2\x80\xAF" "234\xE2\x80\xAF" "567 messages non lus");
    ui_trf_in(UI_LANG_RU, buf, sizeof buf, I18N_unreadCountLabel, &c, 1);
    CHECK_STR(buf, "Непрочитанных сообщений: 1\xC2\xA0" "234\xC2\xA0" "567");
    ui_trf_in(UI_LANG_HI, buf, sizeof buf, I18N_unreadCountLabel, &c, 1);
    CHECK_STR(buf, "12,34,567 अपठित संदेश");
    c.i = 999;
    ui_trf_in(UI_LANG_HI, buf, sizeof buf, I18N_unreadCountLabel, &c, 1);
    CHECK_STR(buf, "999 अपठित संदेश");
    c.i = 0;
    ui_trf_in(UI_LANG_ES, buf, sizeof buf, I18N_unreadCountLabel, &c, 1);
    CHECK_STR(buf, "0 mensajes no leídos");
}

static void test_i18n_plural_select(void) {
    char buf[128];
    ui_arg a = UI_ARG_INT("n", 0);
#define FMT(lang, msg, spec) ui_i18n_format((lang), (msg), (spec), buf, sizeof buf, &a, 1)
    const char *m = "{n, plural, =0{none} one{# item} other{# items}}";
    FMT(UI_LANG_EN, m, NULL);
    CHECK_STR(buf, "none");
    a.i = 1;
    FMT(UI_LANG_EN, m, NULL);
    CHECK_STR(buf, "1 item");
    a.i = 1234;
    FMT(UI_LANG_EN, m, "n:n");
    CHECK_STR(buf, "1,234 items");
    FMT(UI_LANG_EN, m, NULL);
    CHECK_STR(buf, "1234 items");

    /* Dart Intl.pluralLogic：值为 0/1/2 且有 zero/one/two 分支时先取该分支，再按语言类别 */
    a.i = 1;
    FMT(UI_LANG_JA, "{n, plural, one{X} other{#件}}", NULL); /* ja 类别只有 other，但 1 有 one 分支 */
    CHECK_STR(buf, "X");
    a.i = 5;
    FMT(UI_LANG_JA, "{n, plural, one{X} other{#件}}", NULL);
    CHECK_STR(buf, "5件");
    a.i = 0;
    FMT(UI_LANG_EN, "{n, plural, zero{Z} one{O} other{#}}", NULL); /* en 类别里 0 是 other */
    CHECK_STR(buf, "Z");
    FMT(UI_LANG_RU, "{n, plural, zero{Z} few{F} many{M} other{X}}", NULL);
    CHECK_STR(buf, "Z");
    FMT(UI_LANG_RU, "{n, plural, few{F} many{M} other{X}}", NULL); /* 没有 zero 分支时按类别 many */
    CHECK_STR(buf, "M");
    a.i = 2;
    FMT(UI_LANG_RU, "{n, plural, two{T} few{F} other{X}}", NULL); /* 2 的显式 two 先于类别 few */
    CHECK_STR(buf, "T");
    FMT(UI_LANG_EN, "{n, plural, two{T} other{X}}", NULL);
    CHECK_STR(buf, "T");
    a.i = 0;
    FMT(UI_LANG_FR, "{n, plural, one{# fichier} other{# fichiers}}", NULL); /* fr：0 属于 one */
    CHECK_STR(buf, "0 fichier");
    /* =0/=1/=2 与 Flutter gen-l10n 相同：并入 zero/one/two 类别（flutter_tools gen_l10n.dart pluralCases），
     * 同一类别后写的覆盖先写的（倒序遍历、已有则跳过），再交给 Intl.pluralLogic */
    a.i = 1;
    FMT(UI_LANG_EN, "{n, plural, one{O} =1{E} other{X}}", NULL); /* =1 写在后面，生效 */
    CHECK_STR(buf, "E");
    FMT(UI_LANG_EN, "{n, plural, =1{E} one{O} other{X}}", NULL); /* one 写在后面，生效 */
    CHECK_STR(buf, "O");
    FMT(UI_LANG_EN, "{n, plural, one{A} one{B} other{X}}", NULL); /* 重复分支：后写的生效 */
    CHECK_STR(buf, "B");
    a.i = 5;
    FMT(UI_LANG_EN, "{n, plural, one{A} other{X} other{Y}}", NULL);
    CHECK_STR(buf, "Y");
    a.i = 21;
    FMT(UI_LANG_RU, "{n, plural, =1{X} other{Y}}", NULL); /* =1 即 one：ru 的 21 类别是 one */
    CHECK_STR(buf, "X");
    a.i = 0;
    FMT(UI_LANG_FR, "{n, plural, =1{X} other{Y}}", NULL); /* fr 的 0 类别是 one */
    CHECK_STR(buf, "X");
    FMT(UI_LANG_EN, "{n, plural, =0{Z} other{Y}}", NULL);
    CHECK_STR(buf, "Z");
    a.i = 2;
    FMT(UI_LANG_EN, "{n, plural, =2{T} other{Y}}", NULL);
    CHECK_STR(buf, "T");
    a.i = 3;
    FMT(UI_LANG_RU, "{n, plural, two{T} other{Y}}", NULL); /* 3 不是显式值；ru 类别 few、没有 few 分支 → other */
    CHECK_STR(buf, "Y");
    /* =0/=1/=2 以外的 =N 不合法（gen-l10n 报错），运行时整段原样输出 */
    a.i = 3;
    FMT(UI_LANG_EN, "{n, plural, =3{three} other{X}}", NULL);
    CHECK_STR(buf, "{n, plural, =3{three} other{X}}");
    a.i = 1;
    FMT(UI_LANG_EN, "{n, plural, =01{E} other{X}}", NULL);
    CHECK_STR(buf, "{n, plural, =01{E} other{X}}");

    /* ru one/few/many，含负数（Dart 的 % 结果非负：-1 % 10 = 9） */
    const char *rm = "{n, plural, one{#o} few{#f} many{#m} other{#x}}";
    struct { long long n; const char *want; } ru[] = {
        { 1, "1o" },     { 2, "2f" },     { 4, "4f" },     { 5, "5m" },     { 11, "11m" },  { 12, "12m" },
        { 14, "14m" },   { 21, "21o" },   { 22, "22f" },   { 25, "25m" },   { 111, "111m" }, { 112, "112m" },
        { 3, "3f" },     { -1, "-1m" },   { -21, "-21m" }, { -2, "-2m" },
    };
    for (size_t i = 0; i < sizeof ru / sizeof ru[0]; i++) {
        a.i = ru[i].n;
        FMT(UI_LANG_RU, rm, NULL);
        CHECK_STR(buf, ru[i].want);
    }
    CHECK_STR(ui_i18n_plural_category(UI_LANG_RU, 0), "many");
    CHECK_STR(ui_i18n_plural_category(UI_LANG_HI, 0), "one");
    CHECK_STR(ui_i18n_plural_category(UI_LANG_ES, 1000000), "many");
    CHECK_STR(ui_i18n_plural_category(UI_LANG_ES, -1000000), "many");
    CHECK_STR(ui_i18n_plural_category(UI_LANG_FR, 2000000), "many");
    CHECK_STR(ui_i18n_plural_category(UI_LANG_DE, 0), "other");
    CHECK_STR(ui_i18n_plural_category(UI_LANG_EN, -1), "other"); /* Dart：i == 1 才是 one */
    CHECK_STR(ui_i18n_plural_category(UI_LANG_ZH, 1), "other");

    /* select、嵌套、# 在 plural 外是普通字符、单引号是普通字符 */
    ui_arg sa[2] = { UI_ARG_STR("g", "female"), UI_ARG_INT("n", 3) };
    const char *sm = "{g, select, male{He} female{She} other{They}} has {n, plural, one{# msg} other{# msgs}} #1 'ok'";
    ui_i18n_format(UI_LANG_EN, sm, NULL, buf, sizeof buf, sa, 2);
    CHECK_STR(buf, "She has 3 msgs #1 'ok'");
    sa[0].s = "robot";
    ui_i18n_format(UI_LANG_EN, sm, NULL, buf, sizeof buf, sa, 2);
    CHECK_STR(buf, "They has 3 msgs #1 'ok'");
    ui_i18n_format(UI_LANG_EN, "{n, plural, one{{g, select, female{her #} other{their #}}} other{x}}", NULL, buf,
                   sizeof buf, (ui_arg[]){ UI_ARG_INT("n", 1), UI_ARG_STR("g", "female") }, 2);
    CHECK_STR(buf, "her 1");

    /* 缺参数或类型不符：整块原样输出 */
    ui_i18n_format(UI_LANG_EN, "x " "{n, plural, one{# a} other{# b}}" " y", NULL, buf, sizeof buf, NULL, 0);
    CHECK_STR(buf, "x {n, plural, one{# a} other{# b}} y");
    ui_arg wrong = UI_ARG_STR("n", "3");
    ui_i18n_format(UI_LANG_EN, "{n, plural, one{a} other{b}}", NULL, buf, sizeof buf, &wrong, 1);
    CHECK_STR(buf, "{n, plural, one{a} other{b}}");
    ui_arg wrong2 = UI_ARG_INT("g", 1);
    ui_i18n_format(UI_LANG_EN, "{g, select, a{A} other{O}}", NULL, buf, sizeof buf, &wrong2, 1);
    CHECK_STR(buf, "{g, select, a{A} other{O}}");
#undef FMT
}

/* 非法模板：整段原样输出一次，不重复、不越界、不会指数级耗时 */
static void test_i18n_malformed(void) {
    char buf[256];
    ui_arg a = UI_ARG_INT("n", 1);
    struct { const char *msg, *want; } t[] = {
        { "a { b } {1x}", "a { b } {1x}" },
        { "a {n, plural, one{x} other{y}", "a {n, plural, one{x} other{y}" },            /* 不配对：输出到结尾 */
        { "{n, plural, one{x}} z", "{n, plural, one{x}} z" },                            /* 缺 other */
        { "{n, plural, lots{x} other{y}}", "{n, plural, lots{x} other{y}}" },            /* 选项名不合法 */
        { "{n, plural, =1234567890123456789{x} other{y}}", "{n, plural, =1234567890123456789{x} other{y}}" },
        { "{n, plural, ={x} other{y}}", "{n, plural, ={x} other{y}}" },
        { "{n, plural, one{{bad syntax}} other{y}}", "{bad syntax}" },                   /* 内层非法、外层合法：内层只输出一次 */
        { "}}{n}{{", "}}1{{" },
        { "{n\xC2\xA0}", "{n\xC2\xA0}" },                                                /* NBSP 不是空白 */
        { "{\tn\r\n}", "1" },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        ui_i18n_format(UI_LANG_EN, t[i].msg, NULL, buf, sizeof buf, &a, 1);
        CHECK_STR(buf, t[i].want);
    }
    /* 嵌套：8 层求值，9 层整段原样输出 */
    char nest[512], want[512];
    for (int depth = 8; depth <= 9; depth++) {
        nest[0] = 0;
        for (int d = 0; d < depth; d++) strcat(nest, "{n, plural, other{");
        strcat(nest, "#");
        for (int d = 0; d < depth; d++) strcat(nest, "}}");
        ui_i18n_format(UI_LANG_EN, nest, NULL, buf, sizeof buf, &a, 1);
        /* 第 9 层的块不合法，在第 8 层的分支里按字面输出一次 */
        snprintf(want, sizeof want, "%s", depth == 8 ? "1" : "{n, plural, other{#}}");
        CHECK_STR(buf, want);
    }
    /* 病态输入：两万层未闭合的块、两万个左括号，线性完成（指数级会超时） */
    static char big[20000 * 18 + 1];
    big[0] = 0;
    size_t n = 0;
    for (int i = 0; i < 20000; i++) {
        memcpy(big + n, "{n, select, x{", 14);
        n += 14;
    }
    big[n] = 0;
    clock_t t0 = clock();
    size_t need = ui_i18n_format(UI_LANG_EN, big, NULL, buf, sizeof buf, &a, 1);
    CHECK(need == n); /* 原样输出一次 */
    memset(big, '{', 40000);
    big[40000] = 0;
    need = ui_i18n_format(UI_LANG_EN, big, NULL, buf, sizeof buf, &a, 1);
    CHECK(need == 40000);
    double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
    if (secs >= 1.0) fprintf(stderr, "  病态输入耗时 %.3f s\n", secs);
    CHECK(secs < 1.0);
}

static void test_i18n_truncate(void) {
    char buf[8];
    ui_arg a = UI_ARG_STR("name", "Ana");
    size_t need = ui_trf_in(UI_LANG_ZH, buf, sizeof buf, I18N_groupBanTitle, &a, 1);
    CHECK(need == strlen("封禁 Ana？"));
    /* “封禁 ” 7 字节，第 8 字节放不下下一个字符；结果必须是完整 UTF-8 */
    CHECK_STR(buf, "封禁 ");
    char tiny[5];
    ui_trf_in(UI_LANG_ZH, tiny, sizeof tiny, I18N_groupBanTitle, &a, 1);
    CHECK_STR(tiny, "封"); /* 4 字节空间只放下 1 个汉字（3 字节） */
    char one[1] = { 'x' };
    ui_trf_in(UI_LANG_ZH, one, 1, I18N_groupBanTitle, &a, 1);
    CHECK(one[0] == 0);
    CHECK(ui_trf_in(UI_LANG_EN, NULL, 0, I18N_groupBanTitle, &a, 1) == strlen("Ban Ana?"));
}

static void test_i18n_resolve(void) {
    struct { const char *tag; int want; } t[] = {
        { "zh-Hant-TW", UI_LANG_ZH_HANT }, { "zh-TW", UI_LANG_ZH_HANT }, { "zh_HK", UI_LANG_ZH_HANT },
        { "zh-MO", UI_LANG_ZH_HANT },      { "zh-Hans-HK", UI_LANG_ZH },    { "zh_CN.UTF-8", UI_LANG_ZH },
        { "zh", UI_LANG_ZH },              { "zh-SG", UI_LANG_ZH },         { "zhHant", UI_LANG_ZH_HANT },
        { "es-MX", UI_LANG_ES },           { "fr-CA", UI_LANG_FR },         { "en_US.UTF-8", UI_LANG_EN },
        { "RU", UI_LANG_RU },              { "hi-IN", UI_LANG_HI },         { "pt-BR", UI_LANG_DE },
        { "", UI_LANG_DE },                { "C", UI_LANG_DE },             { NULL, UI_LANG_DE },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        int got = ui_lang_resolve(t[i].tag, UI_LANG_DE);
        if (got != t[i].want) fprintf(stderr, "  resolve(%s) = %d，期望 %d\n", t[i].tag ? t[i].tag : "NULL", got, t[i].want);
        CHECK(got == t[i].want);
    }
    const char *list1[] = { "pt-BR", "zh-TW", "en-US" }, *list2[] = { "pt", "xx-YY" }, *list3[] = { "fr_FR.UTF-8", "zh" };
    CHECK(ui_lang_resolve_list(list1, 3, UI_LANG_EN) == UI_LANG_ZH_HANT);
    CHECK(ui_lang_resolve_list(list2, 2, UI_LANG_EN) == UI_LANG_EN);
    CHECK(ui_lang_resolve_list(list3, 2, UI_LANG_EN) == UI_LANG_FR);
    /* Flutter basicLocaleListResolution（支持列表 zh de en es fr hi ja ru zh-Hant，均不带地区）：
     * 非第一项的仅语言匹配要先看下一项有没有完全匹配 */
    struct { const char *tags[3]; int n, want; } lt[] = {
        { { "pt-BR", "fr-FR", "en" }, 3, UI_LANG_EN },       /* fr 仅语言匹配，下一项 en 完全匹配 */
        { { "pt-BR", "fr-FR", "en-US" }, 3, UI_LANG_FR },    /* en-US 不是完全匹配 → 用前面的 fr */
        { { "pt-BR", "fr-FR", "zh-HK" }, 3, UI_LANG_ZH_HANT }, /* 中文归一后完全匹配 */
        { { "pt-BR", "fr-FR", "ja-JP" }, 3, UI_LANG_FR },
        { { "pt-BR", "fr-FR" }, 2, UI_LANG_FR },               /* 列表走完取仅语言匹配 */
        { { "fr-FR", "en" }, 2, UI_LANG_FR },                  /* 第一项、下一项语言不同：立即采用 */
        { { "fr-FR", "fr", "en" }, 3, UI_LANG_FR },            /* 第一项、下一项同语言：延后，下一项完全匹配 */
        { { "fr-FR", "fr-CA", "en" }, 3, UI_LANG_FR },         /* 延后后下一项仍只是仅语言匹配 → fr */
        { { "es-MX", "es-ES", "en" }, 3, UI_LANG_ES },
        { { "xx", "en" }, 2, UI_LANG_EN },
    };
    for (size_t i = 0; i < sizeof lt / sizeof lt[0]; i++) {
        int got = ui_lang_resolve_list(lt[i].tags, lt[i].n, UI_LANG_DE);
        if (got != lt[i].want) fprintf(stderr, "  resolve_list #%zu = %d，期望 %d\n", i, got, lt[i].want);
        CHECK(got == lt[i].want);
    }
    CHECK(ui_lang_resolve_list(NULL, 3, UI_LANG_JA) == UI_LANG_JA);
    CHECK(ui_lang_resolve_list(list1, 0, UI_LANG_JA) == UI_LANG_JA);
    CHECK(ui_lang_from_code("zh_Hant") == UI_LANG_ZH_HANT && ui_lang_from_code("zhHant") == UI_LANG_ZH_HANT);
    CHECK(ui_lang_from_code("pt") == -1 && ui_lang_from_code(NULL) == -1);
    CHECK_STR(ui_lang_code(UI_LANG_HI), "hi");
    CHECK_STR(ui_lang_native_name(UI_LANG_ZH_HANT), "繁體中文");
}

void test_platform_url(void);
void test_platform_window_fix(void);
void test_platform_state_file(void);
void test_platform_dir_prune(void);
void test_platform_env_text(void);
/* ui_platform_shell_tests.c（T051） */
void test_shell_events(void);
void test_shell_events_threads(void);
void test_shell_notify(void);
void test_shell_badge_close(void);
void test_shell_instance(void);
void test_shell_autosave_net(void);
void test_shell_tray_logic(void);
void test_edition_identity(void);   /* ui_shell_app_tests.c（022 T060） */
void test_notify_rules_decide(void); /* ui_shell_app_tests.c（022 T051b） */
void test_notify_rules_body(void);
void test_notify_rules_missed(void);

/* ui_emoji_anim_tests.c（T096） */
void test_emoji_anim_index(void);
void test_emoji_anim_frames(void);
void test_emoji_anim_clock(void);
void test_emoji_anim_budget(void);
void test_emoji_anim_assets(void);

int main(void) {
    struct { const char *name; void (*fn)(void); } tests[] = {
        { "test_tokens", test_tokens },
        { "test_icons", test_icons },
        { "test_emoji", test_emoji },
        { "test_emoji_anim_index", test_emoji_anim_index },
        { "test_emoji_anim_frames", test_emoji_anim_frames },
        { "test_emoji_anim_clock", test_emoji_anim_clock },
        { "test_emoji_anim_budget", test_emoji_anim_budget },
        { "test_emoji_anim_assets", test_emoji_anim_assets },
        { "test_i18n_keys", test_i18n_keys },
        { "test_i18n_archive_zh", test_i18n_archive_zh },
        { "test_i18n_switch", test_i18n_switch },
        { "test_i18n_fallback", test_i18n_fallback },
        { "test_i18n_params", test_i18n_params },
        { "test_i18n_plural_select", test_i18n_plural_select },
        { "test_i18n_malformed", test_i18n_malformed },
        { "test_i18n_truncate", test_i18n_truncate },
        { "test_i18n_resolve", test_i18n_resolve },
        { "test_jsonl", test_jsonl },
        { "test_bridge_format", test_bridge_format },
        { "test_fake_fixture_errors", test_fake_fixture_errors },
        { "test_bridge_convert", test_bridge_convert },
        { "test_bridge_generation", test_bridge_generation },
        { "test_bridge_room_switch", test_bridge_room_switch },
        { "test_bridge_status_skew", test_bridge_status_skew },
        { "test_fake_core_flow", test_fake_core_flow },
        { "test_bridge_day_label", test_bridge_day_label },
        { "test_bridge_draft_summary", test_bridge_draft_summary },
        { "test_bridge_folder_match", test_bridge_folder_match },
        { "test_bridge_unread_anchor", test_bridge_unread_anchor },
        { "test_bridge_t022_list", test_bridge_t022_list },
        { "test_bridge_folders", test_bridge_folders },
        { "test_qr_png_save", test_qr_png_save },
        { "test_bridge_t030_rules", test_bridge_t030_rules },
        { "test_bridge_t030_flow", test_bridge_t030_flow },
        { "test_bridge_t030_events", test_bridge_t030_events },
        { "test_bridge_t030_review", test_bridge_t030_review },
        { "test_bridge_t030_forbidden_notice", test_bridge_t030_forbidden_notice },
        { "test_bridge_events", test_bridge_events },
        { "test_bridge_t023_timeline", test_bridge_t023_timeline },
        { "test_bridge_drafts", test_bridge_drafts },
        { "test_bridge_review_fixes", test_bridge_review_fixes },
        { "test_bridge_edit", test_bridge_edit },
        { "test_bridge_last_delivery", test_bridge_last_delivery },
        { "test_bridge_edit_review", test_bridge_edit_review },
        { "test_bridge_t031_roles", test_bridge_t031_roles },
        { "test_bridge_t031_member_pin", test_bridge_t031_member_pin },
        { "test_bridge_link_badge", test_bridge_link_badge },
        { "test_bridge_t031_profile", test_bridge_t031_profile },
        { "test_bridge_t031_reactions", test_bridge_t031_reactions },
        { "test_bridge_t031_pins", test_bridge_t031_pins },
        { "test_bridge_t031_favorites", test_bridge_t031_favorites },
        { "test_bridge_t031_reads", test_bridge_t031_reads },
        { "test_bridge_t031_jump", test_bridge_t031_jump },
        { "test_bridge_t031_lifetime", test_bridge_t031_lifetime },
        { "test_bridge_t031_review", test_bridge_t031_review },
        { "test_bridge_room_switch_cancels_extras", test_bridge_room_switch_cancels_extras },
        { "test_bridge_t030_quote", test_bridge_t030_quote },
        { "test_bridge_t030_forward", test_bridge_t030_forward },
        { "test_bridge_t030_forward_sel", test_bridge_t030_forward_sel },
        { "test_bridge_t030_forward_review", test_bridge_t030_forward_review },
        { "test_bridge_t030_forward_review2", test_bridge_t030_forward_review2 },
        { "test_bridge_t032_upload", test_bridge_t032_upload },
        { "test_bridge_t032_download", test_bridge_t032_download },
        { "test_bridge_t032_mixed", test_bridge_t032_mixed },
        { "test_bridge_placeholder_i18n", test_bridge_placeholder_i18n },
        { "test_bridge_t032_review", test_bridge_t032_review },
        { "test_bridge_t032_fixround", test_bridge_t032_fixround },
        { "test_bridge_t040_lists", test_bridge_t040_lists },
        { "test_bridge_t040_avatar_src", test_bridge_t040_avatar_src },
        { "test_bridge_t040_ops", test_bridge_t040_ops },
        { "test_bridge_t040_qr_report_reset", test_bridge_t040_qr_report_reset },
        { "test_bridge_t040_unsupported", test_bridge_t040_unsupported },
        { "test_bridge_t040_guards", test_bridge_t040_guards },
        { "test_settings_proxy_parse", test_settings_proxy_parse },
        { "test_settings_font_and_bytes", test_settings_font_and_bytes },
        { "test_settings_update_view", test_settings_update_view },
        { "test_settings_install_and_logs", test_settings_install_and_logs },
        { "test_settings_router", test_settings_router },
        { "test_lowfix_us_grow", test_lowfix_us_grow },
        { "test_lowfix_policy_race", test_lowfix_policy_race },
        { "test_lowfix_card_link", test_lowfix_card_link },
        { "test_lowfix_idlist", test_lowfix_idlist },
        { "test_lowfix_idlist_oom", test_lowfix_idlist_oom },
        { "test_lowfix_fake_folders_oom", test_lowfix_fake_folders_oom },
        { "test_lowfix_acct_tmp_files", test_lowfix_acct_tmp_files },
        { "test_lowfix_me_grow", test_lowfix_me_grow },
        { "test_lowfix_stkpack_bounds", test_lowfix_stkpack_bounds },
        { "test_lowfix_recent_sticker_cap", test_lowfix_recent_sticker_cap },
        { "test_lowfix_debounce", test_lowfix_debounce },
        { "test_lowfix_imglru_forget_failed", test_lowfix_imglru_forget_failed },
        { "test_bridge_t040_review", test_bridge_t040_review },
        { "test_bridge_friend_withdraw_policy", test_bridge_friend_withdraw_policy },
        { "test_bridge_t041_lists", test_bridge_t041_lists },
        { "test_bridge_t041_room_lists", test_bridge_t041_room_lists },
        { "test_bridge_t041_edit_ops", test_bridge_t041_edit_ops },
        { "test_bridge_t041_members", test_bridge_t041_members },
        { "test_bridge_d15_bans", test_bridge_d15_bans },
        { "test_bridge_d15_bans_more", test_bridge_d15_bans_more },
        { "test_bridge_d13_mention", test_bridge_d13_mention },
        { "test_unicode_mention", test_unicode_mention },
        { "test_bridge_t041_links", test_bridge_t041_links },
        { "test_bridge_t041_reviews", test_bridge_t041_reviews },
        { "test_bridge_t041_leave", test_bridge_t041_leave },
        { "test_bridge_t041_failures", test_bridge_t041_failures },
        { "test_bridge_t041_privacy", test_bridge_t041_privacy },
        { "test_bridge_member_message_perm", test_bridge_member_message_perm },
        { "test_bridge_avatar_sources", test_bridge_avatar_sources },
        { "test_bridge_remark_refreshes_chat_title", test_bridge_remark_refreshes_chat_title },
        { "test_bridge_fr027_send_check", test_bridge_fr027_send_check },
        { "test_bridge_t035_poll", test_bridge_t035_poll },
        { "test_bridge_poll_many_one_frame", test_bridge_poll_many_one_frame },
        { "test_bridge_t035_search", test_bridge_t035_search },
        { "test_bridge_t036_global_search", test_bridge_t036_global_search },
        { "test_bridge_t035_translate", test_bridge_t035_translate },
        { "test_bridge_translate_target_from_settings", test_bridge_translate_target_from_settings },
        { "test_bridge_auto_translate_visible_and_filter", test_bridge_auto_translate_visible_and_filter },
        { "test_bridge_send_translation", test_bridge_send_translation },
        { "test_bridge_send_translation_original", test_bridge_send_translation_original },
        { "test_bridge_t035_link_clear", test_bridge_t035_link_clear },
        { "test_platform_url", test_platform_url },
        { "test_platform_window_fix", test_platform_window_fix },
        { "test_platform_state_file", test_platform_state_file },
        { "test_platform_dir_prune", test_platform_dir_prune },
        { "test_platform_env_text", test_platform_env_text },
        { "test_shell_events", test_shell_events },
        { "test_shell_events_threads", test_shell_events_threads },
        { "test_shell_notify", test_shell_notify },
        { "test_shell_badge_close", test_shell_badge_close },
        { "test_shell_instance", test_shell_instance },
        { "test_shell_autosave_net", test_shell_autosave_net },
        { "test_shell_tray_logic", test_shell_tray_logic },
        { "test_edition_identity", test_edition_identity },
        { "test_notify_rules_decide", test_notify_rules_decide },
        { "test_notify_rules_body", test_notify_rules_body },
        { "test_notify_rules_missed", test_notify_rules_missed },
        { "test_ov_place_point", test_ov_place_point },
        { "test_ov_place_around", test_ov_place_around },
        { "test_ov_menu_nav", test_ov_menu_nav },
        { "test_ov_shortcut", test_ov_shortcut },
        { "test_ov_close", test_ov_close },
        { "test_ov_tip", test_ov_tip },
        { "test_ov_redraw_gate", test_ov_redraw_gate },
        { "test_motion_logic", test_motion_logic },
        { "test_vlist_basic", test_vlist_basic },
        { "test_vlist_large", test_vlist_large },
        { "test_vscrollbar", test_vscrollbar },
        { "test_comp_logic", test_comp_logic },
        { "test_editor_grapheme", test_editor_grapheme },
        { "test_editor_delete", test_editor_delete },
        { "test_editor_move_select", test_editor_move_select },
        { "test_editor_undo", test_editor_undo },
        { "test_editor_ime", test_editor_ime },
        { "test_editor_enter_rules", test_editor_enter_rules },
        { "test_editor_up_edit_last", test_editor_up_edit_last },
        { "test_editor_clipboard", test_editor_clipboard },
        { "test_editor_wrap", test_editor_wrap },
        { "test_editor_vertical", test_editor_vertical },
        { "test_editor_mention", test_editor_mention },
        { "test_editor_misc", test_editor_misc },
        { "test_editor_review", test_editor_review },
        { "test_viewer_logic", test_viewer_logic },
        { "test_viewer_local_px", test_viewer_local_px },
        { "test_lthumb", test_lthumb },
        { "test_open_policy", test_open_policy },
        { "test_near_view", test_near_view },
        { "test_recent_format", test_recent_format },
        { "test_sticker_json", test_sticker_json },
        { "test_bridge_media", test_bridge_media },
        { "test_image_fit", test_image_fit },
        { "test_image_orient", test_image_orient },
        { "test_image_unpremultiply", test_image_unpremultiply },
        { "test_image_decode_jpeg_orientation", test_image_decode_jpeg_orientation },
        { "test_image_decode_scaled_upright", test_image_decode_scaled_upright },
        { "test_image_decode_png_alpha", test_image_decode_png_alpha },
        { "test_image_decode_huge", test_image_decode_huge },
        { "test_image_decode_formats", test_image_decode_formats },
        { "test_image_decode_errors", test_image_decode_errors },
        { "test_image_core_decoder", test_image_core_decoder },
        { "test_image_decode_threads", test_image_decode_threads },
        { "test_media_pure", test_media_pure },
        { "test_media_probe", test_media_probe },
        { "test_media_frame_thumb", test_media_frame_thumb },
        { "test_media_aac_encode", test_media_aac_encode },
        { "test_media_player", test_media_player },
        { "test_imglru_budget", test_imglru_budget },
        { "test_imglru_failures", test_imglru_failures },
        { "test_router_start", test_router_start },
        { "test_router_login", test_router_login },
        { "test_router_login_failures", test_router_login_failures },
        { "test_router_classify", test_router_classify },
        { "test_router_server_message", test_router_server_message },
        { "test_router_register", test_router_register },
        { "test_router_qr", test_router_qr },
        { "test_router_session_end", test_router_session_end },
        { "test_router_upgrade", test_router_upgrade },
        { "test_router_diag_prefs", test_router_diag_prefs },
        { "test_router_remembered", test_router_remembered },
        { "test_shell_layout", test_shell_layout },
        { "test_bridge_read_update", test_bridge_read_update },
        { "test_router_hidden_diagnostics", test_router_hidden_diagnostics },
        { "test_router_ws_stop_reasons", test_router_ws_stop_reasons },
        { "test_router_logout_refused", test_router_logout_refused },
        { "test_router_qr_switch_signing_in", test_router_qr_switch_signing_in },
        { "test_router_qr_start_failed", test_router_qr_start_failed },
        { "test_router_diag_reopen_prefs_fail", test_router_diag_reopen_prefs_fail },
        { "test_router_resolve_lang", test_router_resolve_lang },
        { "test_router_redeem_zh_language", test_router_redeem_zh_language },
        { "test_bridge_blocked_relabel", test_bridge_blocked_relabel },
        { "test_bridge_asr_and_wav", test_bridge_asr_and_wav },
    };
    int n = (int)(sizeof tests / sizeof tests[0]), failed_tests = 0;
    const char *pc = getenv("CHATLY_UI_TESTS_COUNTS");   /* 设为 1：每个用例后打印它的断言数 */
    int per_test_counts = pc && pc[0] == 49;
    for (int i = 0; i < n; i++) {
        int before = g_fail, checks0 = g_checks;
        printf("%s\n", tests[i].name);
        tests[i].fn();
        if (g_fail != before) failed_tests++;
        if (per_test_counts) printf("  断言数 %d\n", g_checks - checks0);   /* 跨平台对比断言差异用 */
    }
    printf("ui_tests：%d 个测试，%d 个断言，%d 个测试失败（%d 个断言失败）\n", n, g_checks, failed_tests, g_fail);
    return g_fail ? 1 : 0;
}
