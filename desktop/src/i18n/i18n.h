/* 界面多语言（022 T089）：9 种语言的字符串表由 tools/gen_i18n.mjs 从桌面端自己的文案源 desktop/i18n/app_<语言>.arb 生成（T060，不再依赖 desktop-flutter）。
 *
 * 用法：
 *   TR(convComposerPlaceholder)                          无参数文案，返回静态字符串（永不为 NULL）
 *   char buf[128];
 *   TRF(buf, unreadCountLabel, UI_ARG_INT("count", 1234)) 带参数文案，写入 buf（截断时保证以 0 结尾）
 *   TRF0(buf, convComposerPlaceholder)                   无参数文案写入 buf（TRF 至少要一个参数，C99 不允许空的 ...）
 *   buf 必须是字符数组（用 sizeof 取容量）；GCC/Clang（含 zig cc）下传指针会编译失败，其他编译器靠代码审查。
 *   ui_i18n_find("unreadCountLabel")                     运行时按键名查找（如来自配置），找不到为 -1
 *
 * 规则：
 * - 从 T089 起界面文案只走键（完整性检查在 T060）。键名与 arb 完全一致，枚举为 I18N_<键名>。
 * - 缺译回退：当前语言 → （繁體中文先回简体中文）→ English → 简体中文（模板）→ 键名本身。
 *   当前 9 种 arb 键集合完全一致（生成器统计缺译为 0），回退只在以后新增键漏译时生效。
 * - 参数：{name} 直接替换。{name, plural, …} 与 Flutter gen-l10n + Dart Intl.pluralLogic（intl 0.20.2/0.20.3
 *   lib/intl.dart）一致：分支名只能是 =0/=1/=2/zero/one/two/few/many/other，=0/=1/=2 分别并入 zero/one/two，
 *   同一类别写了多次时后写的生效；求值时值为 0/1/2 且有 zero/one/two 分支直接取该分支，否则按 CLDR 整数类别
 *   （规则同 intl lib/src/plural_rules.dart）取对应分支，缺省 other（two 先退 few 再退 other）。
 *   {name, select, …} 按字符串匹配 → other（select 的 =N 分支是本实现的扩展，gen-l10n 不认，arb 里勿用）。# 在 plural 分支里替换为数字。单引号是普通字符（同 Flutter，未开 use-escaping）。
 *   先解析后求值：不合法的块（不配对、嵌套超过 8 层、plural 用了 =0/=1/=2 以外的 =N、select 的 =N 超过 18 位、
 *   plural 选项名不合法、缺 other 等）
 *   按花括号配对整段原样输出一次，不配对时输出到结尾。
 *   int 参数在键声明为 decimalPattern 时按语言加千分位（en/ja/zh “1,234”，de/es “1.234”，fr U+202F，ru U+00A0，hi 印度分组 “12,34,567”）。
 *   DateTime 参数（目前只有 attachViewerMeta 的 date/time）由调用方传格式化好的字符串。
 *   缺参数（或 plural 传了字符串、select 传了整数）时，整个参数块原样输出（“{name}” 或整段 “{n, plural, …}”），便于发现漏传。
 * - 线程：当前语言是进程级状态，ui_i18n_set_lang / ui_i18n_lang / TR / TRF 只在界面线程调用。
 *   切换语言后，此后的每次查找立即返回新语言；之前拿到的指针仍然有效（全部是静态只读数据，不释放），
 *   只是仍为旧语言文案，所以界面每帧重新查找、不跨帧缓存文案。
 *   其他线程（核心、日志）需要文案时用显式语言的 ui_tr_in / ui_trf_in：纯函数，不读写全局状态，可并发调用。 */
#pragma once
#include <stddef.h>

typedef enum {
    UI_LANG_EN,
    UI_LANG_ES,
    UI_LANG_DE,
    UI_LANG_FR,
    UI_LANG_JA,
    UI_LANG_RU,
    UI_LANG_HI,
    UI_LANG_ZH,
    UI_LANG_ZH_HANT,
    UI_LANG_COUNT
} ui_lang;

#include "i18n_keys.h"

typedef enum { UI_ARG_KIND_INT, UI_ARG_KIND_STR } ui_arg_kind;
typedef struct {
    const char *name;
    ui_arg_kind kind;
    long long i;
    const char *s;
} ui_arg;
#define UI_ARG_INT(n, v) ((ui_arg){ (n), UI_ARG_KIND_INT, (long long)(v), NULL })
#define UI_ARG_STR(n, v) ((ui_arg){ (n), UI_ARG_KIND_STR, 0, (v) })

/* 语言代码（arb 的 @@locale：en es de fr ja ru hi zh zh_Hant）与本语言写法的名称（设置页语言列表用，不翻译）。 */
const char *ui_lang_code(ui_lang lang);
const char *ui_lang_native_name(ui_lang lang);
/* 语言代码 → 语言；也接受 desktop-flutter 偏好存储值 "zhHant"。不认识返回 -1。 */
int ui_lang_from_code(const char *code);
/* 系统语言（BCP 47，如 "zh-Hant-TW"、"zh_TW"、"es-MX"、"pt-BR"）→ 支持的语言；无法匹配返回 fallback。
 * 中文：有 script 时 Hant → 繁體、Hans → 简体；无 script 时 TW/HK/MO → 繁體，其余 → 简体。 */
ui_lang ui_lang_resolve(const char *bcp47, ui_lang fallback);
/* 系统首选语言列表 → 支持的语言，对齐 desktop-flutter resolveAppLocale（中文先按上面规则归一，再走 Flutter
 * basicLocaleListResolution）：完全匹配（中文、或不带地区/脚本的纯语言标签如 "en"）优先；仅语言匹配（如 "fr-FR"）
 * 只在第一项且下一项语言不同时立即采用，否则看下一项有没有完全匹配，没有才用它。
 * 例：["pt-BR","fr-FR","en"] → en；["pt-BR","fr-FR","en-US"] → fr；["fr-FR","zh-TW"] → fr。都不支持返回 fallback。 */
ui_lang ui_lang_resolve_list(const char *const *tags, int count, ui_lang fallback);

/* 当前界面语言（默认简体中文）。只在界面线程调用。 */
void ui_i18n_set_lang(ui_lang lang);
ui_lang ui_i18n_lang(void);

/* 键名 → ui_msg_id，找不到返回 -1。 */
int ui_i18n_find(const char *key);
const char *ui_i18n_key_name(ui_msg_id id);

/* 查找文案（含回退），永不返回 NULL；id 越界返回 ""。返回的是原始消息（未做参数替换）。 */
const char *ui_tr(ui_msg_id id);
const char *ui_tr_in(ui_lang lang, ui_msg_id id);

/* 带参数格式化，snprintf 语义：返回完整结果需要的字节数（不含结尾 0），cap > 0 时 buf 总以 0 结尾。 */
size_t ui_trf(char *buf, size_t cap, ui_msg_id id, const ui_arg *args, int nargs);
size_t ui_trf_in(ui_lang lang, char *buf, size_t cap, ui_msg_id id, const ui_arg *args, int nargs);
/* 底层：按 lang 的复数与数字规则格式化任意消息；spec 为参数说明（name:t 空格分隔，可为 NULL）。 */
size_t ui_i18n_format(ui_lang lang, const char *msg, const char *spec, char *buf, size_t cap, const ui_arg *args,
                      int nargs);

/* 缺译回退链（含 lang 本身，去重），返回个数；非法 lang 按简体中文。 */
int ui_i18n_fallback_chain(ui_lang lang, ui_lang out[4]);
/* 按回退链在给定表集合中查找（tables[lang] 可为 NULL，表项为 NULL 表示缺译）；ui_tr_in 用生成的表调用它，
 * 单测用构造的缺译表验证回退。全部缺失时返回键名。 */
const char *ui_i18n_lookup(const char *const *const *tables, ui_lang lang, ui_msg_id id);

/* CLDR 整数复数类别（测试与调试用）："zero" "one" "two" "few" "many" "other" */
const char *ui_i18n_plural_category(ui_lang lang, long long n);

#define TR(key) ui_tr(I18N_##key)
/* 编译期确认 a 是数组而不是指针（GCC/Clang 扩展；其他编译器不检查） */
#if defined(__GNUC__) || defined(__clang__)
#define UI_I18N_ARRAY_SIZE(a) \
    (sizeof(a) + 0 * sizeof(char[1 - 2 * __builtin_types_compatible_p(__typeof__(a), __typeof__(&(a)[0]))]))
#else
#define UI_I18N_ARRAY_SIZE(a) sizeof(a)
#endif
#define TRF(buf, key, ...)                                                                    \
    ui_trf((buf), UI_I18N_ARRAY_SIZE(buf), I18N_##key, (const ui_arg[]){ __VA_ARGS__ },      \
           (int)(sizeof((const ui_arg[]){ __VA_ARGS__ }) / sizeof(ui_arg)))
#define TRF0(buf, key) ui_trf((buf), UI_I18N_ARRAY_SIZE(buf), I18N_##key, NULL, 0)
