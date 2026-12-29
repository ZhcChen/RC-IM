package com.redcode.im.androidapp.core.model

import com.redcode.im.androidapp.core.config.AppEdition
import com.redcode.im.androidapp.core.config.AppFeatureFlags
import com.redcode.im.androidapp.core.config.SystemLocale
import java.util.Locale

/**
 * 界面语言选项（011 FR-030，2026-11-21 补充）。
 *
 * - 9 种具体语言（[selectable]）一律按 [nativeName]（该语言自己的写法）显示；
 * - [FollowSystem]“跟随系统”是正常版语言列表的第一项，文案随界面语言翻译；正常版从未手动选过语言时默认即为它，
 *   按设备真实系统语言（[SystemLocale]）解析成 9 种之一，系统语言不在其中时回落 [Default]（西班牙语）。
 *
 * [languageTag] 是持久化值；具体语言的 tag 也是切换资源用的 Locale：繁體中文显式用 `zh-TW`（`values-zh-rTW`），
 * 不依赖系统对 `zh-HK`/`zh-MO`/`zh-Hant` 的资源回落。[FollowSystem] 的 `"system"` 只用于持久化，渲染前一律经
 * [effective] 解析成具体语言。
 */
enum class AppLanguage(
    val languageTag: String,
    val nativeName: String,
) {
    FollowSystem("system", ""),
    English("en", "English"),
    SimplifiedChinese("zh-CN", "简体中文"),
    TraditionalChinese("zh-TW", "繁體中文"),
    Spanish("es", "Español"),
    Japanese("ja", "日本語"),
    German("de", "Deutsch"),
    French("fr", "Français"),
    Russian("ru", "Русский"),
    Hindi("hi", "हिन्दी"),
    ;

    /** 是否为中文界面（简体或繁体）。 */
    val isChinese: Boolean
        get() = this == SimplifiedChinese || this == TraditionalChinese

    companion object {
        /** 系统语言不受支持（或语言入口隐藏）时使用的回落语言。 */
        val Default = Spanish

        /** 9 种具体界面语言及其在列表中的顺序。 */
        val selectable: List<AppLanguage> =
            listOf(English, Spanish, German, French, Japanese, Russian, Hindi, SimplifiedChinese, TraditionalChinese)

        private val traditionalChineseRegions = setOf("TW", "HK", "MO")

        /** 语言选择界面的选项：正常版为“跟随系统” + 9 种语言；西语固定版（无入口）为空。 */
        fun options(edition: AppEdition = AppEdition.current): List<AppLanguage> =
            if (AppFeatureFlags.languageSwitcherVisible(edition)) listOf(FollowSystem) + selectable else emptyList()

        /**
         * 把系统 / 平台 Locale 解析成具体界面语言（纯函数，可单测）。
         * `zh-Hant*`、`zh-TW`、`zh-HK`、`zh-MO` → 繁體中文；其余 `zh*`（含 `zh`、`zh-CN`、`zh-SG`、`zh-Hans*`）→ 简体中文；
         * 其它语言按语言代码匹配（`es-MX` → Español），不支持的返回 null。
         */
        fun fromLocale(locale: Locale): AppLanguage? {
            val language = locale.language.lowercase(Locale.ROOT)
            if (language == "zh") {
                val script = locale.script
                return when {
                    script.equals("Hant", ignoreCase = true) -> TraditionalChinese
                    script.equals("Hans", ignoreCase = true) -> SimplifiedChinese
                    locale.country.uppercase(Locale.ROOT) in traditionalChineseRegions -> TraditionalChinese
                    else -> SimplifiedChinese
                }
            }
            return selectable.firstOrNull { !it.isChinese && it.languageTag == language }
        }

        /** 同 [fromLocale]，入参为 BCP 47 标签（也容忍 `zh_TW` 这类下划线写法）。 */
        fun fromLanguageTag(tag: String?): AppLanguage? {
            val normalized = tag?.trim()?.replace('_', '-')
            if (normalized.isNullOrEmpty()) return null
            return fromLocale(Locale.forLanguageTag(normalized))
        }

        /** “跟随系统”的解析结果：系统语言是 9 种之一则用它，否则回落西班牙语。 */
        fun resolveSystem(systemLocale: Locale?): AppLanguage = systemLocale?.let(::fromLocale) ?: Default

        fun fromPersisted(value: String?): AppLanguage = fromPersisted(value, AppEdition.current)

        /**
         * 读取已保存的语言选择（返回值可能是 [FollowSystem]，渲染前需经 [effective]）。
         * 正常版：保存的具体语言标签精确匹配优先（旧版本的 `"zh-CN"` 恢复为简体中文）；其它可解析的标签按
         * [fromLanguageTag] 归一（如 `"zh-HK"` → 繁體中文）；`"system"`、从未选择（缺失）或无法识别的值 → 跟随系统。
         */
        fun fromPersisted(value: String?, edition: AppEdition): AppLanguage {
            // 西语固定版：恒为西语，不读取任何已保存偏好。
            edition.fixedLanguage?.let { return it }
            // 语言切换入口隐藏时固定为默认语言：不读取旧的偏好（保存的偏好与逻辑保留，入口恢复后再生效）。
            if (!AppFeatureFlags.languageSwitcherVisible(edition)) return Default
            return selectable.firstOrNull { it.languageTag == value }
                ?: fromLanguageTag(value)
                ?: FollowSystem
        }

        /** 尚未读到偏好时的初始选择（与“从未选过”一致），避免先按西语渲染再切换。 */
        fun initialChoice(edition: AppEdition = AppEdition.current): AppLanguage = fromPersisted(null, edition)

        /**
         * 实际生效的具体界面语言：西语固定版恒为西语；正常版 [FollowSystem] 按系统语言解析，其余为传入的语言
         * （不在 [selectable] 中的落到默认语言）。
         */
        fun effective(
            language: AppLanguage,
            edition: AppEdition = AppEdition.current,
            systemLocale: Locale? = SystemLocale.current(),
        ): AppLanguage {
            edition.fixedLanguage?.let { return it }
            if (language == FollowSystem) {
                return if (AppFeatureFlags.languageSwitcherVisible(edition)) resolveSystem(systemLocale) else Default
            }
            return language.takeIf { it in selectable } ?: Default
        }

        /**
         * 未读偏好处（Activity / Application / Service 的 base context、登录前首帧）使用的界面语言：
         * 西语固定版恒为西语；正常版按“从未选过 = 跟随系统”解析设备系统语言。
         */
        fun startupLanguage(
            edition: AppEdition = AppEdition.current,
            systemLocale: Locale? = SystemLocale.current(),
        ): AppLanguage = effective(initialChoice(edition), edition, systemLocale)
    }
}
