/* 界面多语言运行时：查找、回退、参数与复数（规则见 i18n.h）。纯 C99，无依赖。 */
#include "i18n.h"
#include "i18n_data.h"

#include <ctype.h>
#include <string.h>

static const char *const LANG_CODES[UI_LANG_COUNT] = { "en", "es", "de", "fr", "ja", "ru", "hi", "zh", "zh_Hant" };
static const char *const LANG_NATIVE[UI_LANG_COUNT] = {
    "English", "Español", "Deutsch", "Français", "日本語", "Русский", "हिन्दी", "简体中文", "繁體中文",
};

/* 界面线程专用（见 i18n.h 线程约定） */
static ui_lang g_lang = UI_LANG_ZH;

static int lang_ok(int lang) { return lang >= 0 && lang < UI_LANG_COUNT; }

const char *ui_lang_code(ui_lang lang) { return lang_ok((int)lang) ? LANG_CODES[lang] : ""; }
const char *ui_lang_native_name(ui_lang lang) { return lang_ok((int)lang) ? LANG_NATIVE[lang] : ""; }

int ui_lang_from_code(const char *code) {
    if (!code) return -1;
    for (int i = 0; i < UI_LANG_COUNT; i++)
        if (strcmp(LANG_CODES[i], code) == 0) return i;
    if (strcmp(code, "zhHant") == 0) return UI_LANG_ZH_HANT;
    return -1;
}

static int ieq(const char *a, size_t an, const char *b) {
    size_t bn = strlen(b);
    if (an != bn) return 0;
    for (size_t i = 0; i < an; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    return 1;
}

/* 单个标签 → 支持的语言下标，无法匹配返回 -1。*exact 置 1 表示归一后与支持列表某项完全相同
 * （Flutter basicLocaleListResolution 的 perfect match）：中文经 canonicalChineseLocale 归一后总是 zh 或 zh-Hant，
 * 必然完全匹配；其它语言只有不带脚本、地区的纯语言标签（如 "en"）才算。 */
static int resolve_tag(const char *tag, int *exact) {
    *exact = 0;
    if (!tag || !*tag) return -1;
    if (strcmp(tag, "zhHant") == 0) {
        *exact = 1;
        return UI_LANG_ZH_HANT;
    }
    /* 子标签：语言[-脚本][-地区]…；POSIX 形式的 .UTF-8 / @modifier 后缀忽略 */
    const char *sub[4];
    size_t len[4];
    int n = 0;
    const char *p = tag;
    while (*p && *p != '.' && *p != '@' && n < 4) {
        const char *q = p;
        while (*q && *q != '-' && *q != '_' && *q != '.' && *q != '@') q++;
        sub[n] = p;
        len[n] = (size_t)(q - p);
        n++;
        p = (*q == '-' || *q == '_') ? q + 1 : q;
    }
    if (n == 0 || len[0] == 0) return -1;
    for (int i = 0; i < UI_LANG_ZH; i++)
        if (ieq(sub[0], len[0], LANG_CODES[i])) {
            *exact = n == 1;
            return i;
        }
    if (!ieq(sub[0], len[0], "zh")) return -1;
    *exact = 1;
    for (int i = 1; i < n; i++) {
        if (len[i] == 4) return ieq(sub[i], 4, "Hant") ? UI_LANG_ZH_HANT : UI_LANG_ZH; /* 脚本优先 */
    }
    for (int i = 1; i < n; i++) {
        if (len[i] == 2 && (ieq(sub[i], 2, "TW") || ieq(sub[i], 2, "HK") || ieq(sub[i], 2, "MO")))
            return UI_LANG_ZH_HANT;
    }
    return UI_LANG_ZH;
}

ui_lang ui_lang_resolve(const char *tag, ui_lang fallback) {
    int exact, r = resolve_tag(tag, &exact);
    return r >= 0 ? (ui_lang)r : fallback;
}

/* 对齐 desktop-flutter resolveAppLocale → Flutter basicLocaleListResolution（flutter 3.50 widgets/app.dart）：
 * 逐个首选标签：完全匹配立即返回；否则若前面已有“仅语言匹配”则返回它；否则记下本项的仅语言匹配，
 * 第一项且下一项语言不同时立即返回。走完列表取记下的仅语言匹配，没有就 fallback。
 * 支持列表都不带地区，故地区匹配与仅地区回退不会命中，不复刻。 */
static int resolve_list(const char *const *tags, int count) {
    int lang_only = -1;
    for (int i = 0; tags && i < count; i++) {
        int exact, r = resolve_tag(tags[i], &exact);
        if (r >= 0 && exact) return r;
        if (lang_only >= 0) return lang_only;
        if (r < 0) continue;
        lang_only = r;
        if (i == 0) {
            /* 走到这里 r 一定不是中文（中文总是完全匹配），下一项语言相同即同一个下标 */
            int next_exact, next = i + 1 < count ? resolve_tag(tags[i + 1], &next_exact) : -1;
            if (next != r) return r;
        }
    }
    return lang_only;
}

ui_lang ui_lang_resolve_list(const char *const *tags, int count, ui_lang fallback) {
    int r = resolve_list(tags, count);
    return r >= 0 ? (ui_lang)r : fallback;
}

void ui_i18n_set_lang(ui_lang lang) {
    if (lang_ok((int)lang)) g_lang = lang;
}
ui_lang ui_i18n_lang(void) { return g_lang; }

int ui_i18n_find(const char *key) {
    if (!key) return -1;
    int lo = 0, hi = I18N_KEY_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, r = strcmp(ui_i18n_key_names[mid], key);
        if (r == 0) return mid;
        if (r < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

const char *ui_i18n_key_name(ui_msg_id id) {
    return ((int)id >= 0 && id < I18N_KEY_COUNT) ? ui_i18n_key_names[id] : "";
}

int ui_i18n_fallback_chain(ui_lang lang, ui_lang out[4]) {
    if (!lang_ok((int)lang)) lang = UI_LANG_ZH;
    /* 回退链：当前 →（繁體 → 简体）→ English → 简体中文（模板），去重 */
    ui_lang cand[4];
    int nc = 0, n = 0;
    cand[nc++] = lang;
    if (lang == UI_LANG_ZH_HANT) cand[nc++] = UI_LANG_ZH;
    cand[nc++] = UI_LANG_EN;
    cand[nc++] = UI_LANG_ZH;
    for (int i = 0; i < nc; i++) {
        int dup = 0;
        for (int j = 0; j < n; j++) dup |= out[j] == cand[i];
        if (!dup) out[n++] = cand[i];
    }
    return n;
}

const char *ui_i18n_lookup(const char *const *const *tables, ui_lang lang, ui_msg_id id) {
    if ((int)id < 0 || id >= I18N_KEY_COUNT) return "";
    ui_lang chain[4];
    int n = ui_i18n_fallback_chain(lang, chain);
    for (int i = 0; i < n; i++) {
        const char *s = tables[chain[i]] ? tables[chain[i]][id] : NULL;
        if (s) return s;
    }
    return ui_i18n_key_names[id];
}

const char *ui_tr_in(ui_lang lang, ui_msg_id id) { return ui_i18n_lookup(ui_i18n_tables, lang, id); }

const char *ui_tr(ui_msg_id id) { return ui_tr_in(g_lang, id); }

/* ---------------- 复数 ---------------- */

/* 与 Dart 一致的取模（结果非负）：intl plural_rules.dart 里 _i % 10 对负数也得到非负值 */
static long long emod(long long a, long long m) {
    long long r = a % m;
    return r < 0 ? r + m : r;
}

/* 整数的 CLDR 类别，逐条对应 intl 0.20.2 lib/src/plural_rules.dart（en/de → _ast_rule，es → _es_rule，
 * fr → _fr_rule，hi → _am_rule，ru → _ru_rule，ja/zh → _default_rule；整数时 v = 0、i = n）。 */
const char *ui_i18n_plural_category(ui_lang lang, long long n) {
    switch (lang) {
    case UI_LANG_EN:
    case UI_LANG_DE:
        return n == 1 ? "one" : "other";
    case UI_LANG_ES:
        if (n == 1) return "one";
        return (n != 0 && emod(n, 1000000) == 0) ? "many" : "other";
    case UI_LANG_FR:
        if (n == 0 || n == 1) return "one";
        return (n != 0 && emod(n, 1000000) == 0) ? "many" : "other";
    case UI_LANG_HI:
        return (n == 0 || n == 1) ? "one" : "other";
    case UI_LANG_RU: {
        long long m10 = emod(n, 10), m100 = emod(n, 100);
        if (m10 == 1 && m100 != 11) return "one";
        if (m10 >= 2 && m10 <= 4 && !(m100 >= 12 && m100 <= 14)) return "few";
        if (m10 == 0 || (m10 >= 5 && m10 <= 9) || (m100 >= 11 && m100 <= 14)) return "many";
        return "other";
    }
    default: /* ja zh zh_Hant */
        return "other";
    }
}

/* ---------------- 格式化：先解析（校验）、后求值 ---------------- */

#define FMT_MAX_DEPTH 8       /* 参数块最多嵌套层数，超过按字面输出 */
#define FMT_MAX_SEL_DIGITS 18 /* =N 最多 18 位十进制，不会溢出 long long */

typedef struct {
    char *buf;
    size_t cap, len;
    ui_lang lang;
    const char *spec;
    const ui_arg *args;
    int nargs;
} out_t;

static void put(out_t *o, const char *s, size_t n) {
    if (o->cap > 0 && o->len < o->cap - 1) {
        size_t room = o->cap - 1 - o->len;
        memcpy(o->buf + o->len, s, n < room ? n : room);
    }
    o->len += n;
}

static void put_int(out_t *o, long long v, int group) {
    char digits[24];
    int nd = 0;
    unsigned long long n = v < 0 ? 0ull - (unsigned long long)v : (unsigned long long)v;
    do {
        digits[nd++] = (char)('0' + (int)(n % 10));
        n /= 10;
    } while (n);
    if (v < 0) put(o, "-", 1);
    const char *sep = ",";
    if (o->lang == UI_LANG_DE || o->lang == UI_LANG_ES) sep = ".";
    else if (o->lang == UI_LANG_FR) sep = "\xE2\x80\xAF"; /* U+202F 窄不换行空格 */
    else if (o->lang == UI_LANG_RU) sep = "\xC2\xA0";     /* U+00A0 不换行空格 */
    size_t sl = strlen(sep);
    for (int i = nd - 1; i >= 0; i--) {
        put(o, &digits[i], 1);
        if (!group || i == 0) continue;
        /* i 为该位右侧还剩的位数：西式每 3 位；印地语先 3 位后每 2 位 */
        int boundary = o->lang == UI_LANG_HI ? (i == 3 || (i > 3 && (i - 3) % 2 == 0)) : (i % 3 == 0);
        if (boundary) put(o, sep, sl);
    }
}

static const ui_arg *find_arg(const out_t *o, const char *name, size_t n) {
    for (int i = 0; i < o->nargs; i++) {
        const char *a = o->args[i].name;
        if (a && strlen(a) == n && memcmp(a, name, n) == 0) return &o->args[i];
    }
    return NULL;
}

/* 参数说明里 name 的类型字符，没有返回 0 */
static char spec_type(const char *spec, const char *name, size_t n) {
    const char *p = spec;
    while (p && *p) {
        while (*p == ' ') p++;
        const char *colon = strchr(p, ':');
        if (!colon) break;
        if ((size_t)(colon - p) == n && memcmp(p, name, n) == 0) return colon[1];
        p = strchr(colon, ' ');
    }
    return 0;
}

/* 空白与生成器一致：[ \t\r\n] */
static int is_ws(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static int is_ident(char c, int first) {
    return c == '_' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (!first && c >= '0' && c <= '9');
}
static const char *skip_ws(const char *p, const char *end) {
    while (p < end && is_ws(*p)) p++;
    return p;
}
static int word_is(const char *s, size_t n, const char *w) { return strlen(w) == n && memcmp(s, w, n) == 0; }

/* 复数分支名 → 类别槽（同 Flutter gen-l10n pluralCases：=0/=1/=2 并入 zero/one/two）；不是合法分支名返回 -1 */
enum { PC_ZERO, PC_ONE, PC_TWO, PC_FEW, PC_MANY, PC_OTHER, PC_COUNT };
static int plural_case(const char *s, size_t n) {
    static const char *const names[PC_COUNT] = { "zero", "one", "two", "few", "many", "other" };
    if (n == 2 && s[0] == '=' && s[1] >= '0' && s[1] <= '2') return PC_ZERO + (s[1] - '0');
    for (int i = 0; i < PC_COUNT; i++)
        if (word_is(s, n, names[i])) return i;
    return -1;
}

enum { BLK_ARG, BLK_PLURAL, BLK_SELECT };
typedef struct {
    const char *open;  /* '{' */
    const char *close; /* 与之配对的 '}' */
    const char *name;
    size_t nl;
    int kind;
    const char *opts;  /* 选项区开始（类型后的逗号之后） */
} block_t;

/* 不解析语法、只按花括号配对跳过一段字面量；p 指向 '{' 之后，返回配对 '}' 之后的位置，到 end 仍不配对返回 NULL */
static const char *skip_literal(const char *p, const char *end) {
    int depth = 1;
    for (; p < end; p++) {
        if (*p == '{') depth++;
        else if (*p == '}' && --depth == 0) return p + 1;
    }
    return NULL;
}

static int scan_block(const char *open, const char *end, int depth, block_t *b);

/* 选项体：从 p 扫到同层 '}'（返回其位置），中途的参数块递归校验，不合法的按字面量跳过；到 end 没有 '}' 返回 NULL */
static const char *scan_body(const char *p, const char *end, int depth) {
    while (p < end) {
        if (*p == '}') return p;
        if (*p != '{') { p++; continue; }
        block_t nb;
        if (scan_block(p, end, depth + 1, &nb)) p = nb.close + 1;
        else if (!(p = skip_literal(p + 1, end))) return NULL;
    }
    return NULL;
}

/* 选择器：=N 或标识符；返回选择器之后的位置，不合法返回 NULL。
 * plural 只接受 =0/=1/=2（同 Flutter gen-l10n 的 pluralCases，其它 =N 生成期即报错）与 CLDR 类别名；
 * select 的 =N 按 1..18 位数字接受（作字符串比较）。 */
static const char *scan_selector(const char *q, const char *end, int plural, int *is_other) {
    const char *s = q;
    *is_other = 0;
    if (q < end && *q == '=') {
        q++;
        const char *d = q;
        while (q < end && *q >= '0' && *q <= '9') q++;
        size_t nd = (size_t)(q - d);
        if (plural) return (nd == 1 && *d <= '2') ? q : NULL;
        return (nd >= 1 && nd <= FMT_MAX_SEL_DIGITS) ? q : NULL;
    }
    while (q < end && is_ident(*q, 0)) q++;
    size_t n = (size_t)(q - s);
    if (n == 0) return NULL;
    *is_other = word_is(s, n, "other");
    if (plural && plural_case(s, n) < 0) return NULL;
    return q;
}

/* 解析 open（'{'）处的参数块，只校验不输出；合法返回 1 并填 b */
static int scan_block(const char *open, const char *end, int depth, block_t *b) {
    if (depth > FMT_MAX_DEPTH) return 0;
    const char *q = skip_ws(open + 1, end);
    b->open = open;
    b->name = q;
    if (q >= end || !is_ident(*q, 1)) return 0;
    while (q < end && is_ident(*q, 0)) q++;
    b->nl = (size_t)(q - b->name);
    q = skip_ws(q, end);
    if (q >= end) return 0;
    if (*q == '}') {
        b->kind = BLK_ARG;
        b->close = q;
        return 1;
    }
    if (*q != ',') return 0;
    q = skip_ws(q + 1, end);
    const char *t = q;
    while (q < end && is_ident(*q, 0)) q++;
    if (word_is(t, (size_t)(q - t), "plural")) b->kind = BLK_PLURAL;
    else if (word_is(t, (size_t)(q - t), "select")) b->kind = BLK_SELECT;
    else return 0;
    q = skip_ws(q, end);
    if (q >= end || *q != ',') return 0;
    b->opts = ++q;
    int n = 0, other = 0;
    for (;;) {
        q = skip_ws(q, end);
        if (q >= end) return 0;
        if (*q == '}') break;
        int is_other;
        q = scan_selector(q, end, b->kind == BLK_PLURAL, &is_other);
        if (!q) return 0;
        other |= is_other;
        q = skip_ws(q, end);
        if (q >= end || *q != '{') return 0;
        const char *e = scan_body(q + 1, end, depth);
        if (!e) return 0;
        q = e + 1;
        n++;
    }
    if (!n || !other) return 0;
    b->close = q;
    return 1;
}

static void format_body(out_t *o, const char *p, const char *end, int depth, int in_plural, long long num,
                        int num_group);

static void put_arg_value(out_t *o, const ui_arg *a, int group) {
    if (a->kind == UI_ARG_KIND_INT) put_int(o, a->i, group);
    else if (a->s) put(o, a->s, strlen(a->s));
}

/* 已校验的块求值 */
static void eval_block(out_t *o, const block_t *b, int depth, int in_plural, long long num, int num_group) {
    const ui_arg *a = find_arg(o, b->name, b->nl);
    int group = spec_type(o->spec, b->name, b->nl) == 'n';
    int ok = a && (b->kind == BLK_ARG || (b->kind == BLK_PLURAL ? a->kind == UI_ARG_KIND_INT : a->kind == UI_ARG_KIND_STR));
    if (!ok) { /* 缺参数或类型不符：整块原样输出，便于发现漏传 */
        put(o, b->open, (size_t)(b->close + 1 - b->open));
        return;
    }
    if (b->kind == BLK_ARG) {
        put_arg_value(o, a, group);
        return;
    }
    /* plural：各分支先按 Flutter gen-l10n 归到 zero/one/two/few/many/other 六个槽（=0/=1/=2 即 zero/one/two，
     * 同一槽后写的覆盖先写的），再按 Dart Intl.pluralLogic（intl 0.20.2/0.20.3 lib/intl.dart）选：
     * 值为 0/1/2 且有 zero/one/two → 该槽；否则按 CLDR 类别：zero→zero??other、one→one??other、
     * two→two??few??other、few→few??other、many→many??other、other→other。
     * select：字符串相等的第一个分支 → 第一个 other。 */
    const char *slot_b[PC_COUNT] = { 0 }, *slot_e[PC_COUNT] = { 0 };
    const char *sel_b = NULL, *sel_e = NULL;
    const char *q = b->opts;
    for (;;) {
        q = skip_ws(q, b->close);
        if (q >= b->close) break;
        const char *sel = q;
        int is_other;
        q = scan_selector(q, b->close, b->kind == BLK_PLURAL, &is_other);
        size_t sl = (size_t)(q - sel);
        q = skip_ws(q, b->close);
        const char *bb = q + 1, *be = scan_body(bb, b->close, depth);
        q = be + 1;
        if (b->kind == BLK_PLURAL) {
            int c = plural_case(sel, sl); /* scan_block 已校验，必为合法分支名 */
            slot_b[c] = bb;
            slot_e[c] = be;
        } else if (is_other) {
            if (!slot_b[PC_OTHER]) {
                slot_b[PC_OTHER] = bb;
                slot_e[PC_OTHER] = be;
            }
        } else if (!sel_b && a->s && word_is(sel, sl, a->s)) {
            sel_b = bb;
            sel_e = be;
        }
    }
    if (b->kind == BLK_SELECT) {
        if (!sel_b) {
            sel_b = slot_b[PC_OTHER];
            sel_e = slot_e[PC_OTHER];
        }
        if (sel_b) format_body(o, sel_b, sel_e, depth, in_plural, num, num_group);
        return;
    }
    static const int chain[PC_COUNT][3] = {
        { PC_ZERO, PC_OTHER, -1 }, { PC_ONE, PC_OTHER, -1 },  { PC_TWO, PC_FEW, PC_OTHER },
        { PC_FEW, PC_OTHER, -1 },  { PC_MANY, PC_OTHER, -1 }, { PC_OTHER, -1, -1 },
    };
    int pick = -1;
    if (a->i >= 0 && a->i <= 2 && slot_b[PC_ZERO + (int)a->i]) pick = PC_ZERO + (int)a->i;
    const char *cat = ui_i18n_plural_category(o->lang, a->i);
    int c = plural_case(cat, strlen(cat));
    if (c < 0) c = PC_OTHER; /* 语言规则返回了未知类别：按 other */
    for (int k = 0; k < 3 && pick < 0 && chain[c][k] >= 0; k++)
        if (slot_b[chain[c][k]]) pick = chain[c][k];
    if (pick >= 0) format_body(o, slot_b[pick], slot_e[pick], depth, 1, a->i, group);
}

static void format_body(out_t *o, const char *p, const char *end, int depth, int in_plural, long long num,
                        int num_group) {
    while (p < end) {
        const char *run = p;
        while (p < end && *p != '{' && !(in_plural && *p == '#')) p++;
        if (p > run) put(o, run, (size_t)(p - run));
        if (p >= end) break;
        if (*p == '#') {
            put_int(o, num, num_group);
            p++;
            continue;
        }
        block_t b;
        if (scan_block(p, end, depth + 1, &b)) {
            eval_block(o, &b, depth + 1, in_plural, num, num_group);
            p = b.close + 1;
            continue;
        }
        /* 不合法的块：按花括号配对整段原样输出一次；不配对则输出到结尾 */
        const char *q = skip_literal(p + 1, end);
        if (!q) q = end;
        put(o, p, (size_t)(q - p));
        p = q;
    }
}

size_t ui_i18n_format(ui_lang lang, const char *msg, const char *spec, char *buf, size_t cap, const ui_arg *args,
                      int nargs) {
    out_t o = { buf, cap, 0, lang_ok((int)lang) ? lang : UI_LANG_ZH, spec, args, nargs < 0 ? 0 : nargs };
    if (msg) format_body(&o, msg, msg + strlen(msg), 0, 0, 0, 0);
    if (cap == 0) return o.len;
    size_t t = o.len < cap ? o.len : cap - 1;
    if (o.len >= cap) {
        /* 截断时不留下半个 UTF-8 字符：最后一个字符不完整就整个去掉 */
        size_t s = t;
        while (s > 0 && ((unsigned char)buf[s - 1] & 0xC0) == 0x80) s--;
        if (s > 0) {
            unsigned char lead = (unsigned char)buf[s - 1];
            size_t need = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
            if (s - 1 + need > t) t = s - 1;
        }
    }
    buf[t] = 0;
    return o.len;
}

size_t ui_trf_in(ui_lang lang, char *buf, size_t cap, ui_msg_id id, const ui_arg *args, int nargs) {
    const char *spec = ((int)id >= 0 && id < I18N_KEY_COUNT) ? ui_i18n_param_specs[id] : NULL;
    return ui_i18n_format(lang, ui_tr_in(lang, id), spec, buf, cap, args, nargs);
}

size_t ui_trf(char *buf, size_t cap, ui_msg_id id, const ui_arg *args, int nargs) {
    return ui_trf_in(g_lang, buf, cap, id, args, nargs);
}
