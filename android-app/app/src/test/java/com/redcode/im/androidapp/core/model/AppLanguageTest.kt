package com.redcode.im.androidapp.core.model

import com.redcode.im.androidapp.core.config.AppEdition
import com.redcode.im.androidapp.core.config.SystemLocale
import java.util.Locale
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class AppLanguageTest {
    @After
    fun tearDown() {
        SystemLocale.debugOverride(null)
        AppEdition.debugOverride(null)
    }

    @Test
    fun neverChosenOrUnknownPreferenceFollowsSystem() {
        // 2026-11-21：从未手动选过语言时默认“跟随系统”；"system"、空值与无法识别的值同样视为跟随系统。
        for (saved in listOf(null, "", "system", "pt-BR", "unknown")) {
            assertEquals(saved, AppLanguage.FollowSystem, AppLanguage.fromPersisted(saved, AppEdition.Normal))
        }
        assertEquals(AppLanguage.FollowSystem, AppLanguage.initialChoice(AppEdition.Normal))
        assertEquals("system", AppLanguage.FollowSystem.languageTag)
        // 回落语言仍是西班牙语。
        assertEquals(AppLanguage.Spanish, AppLanguage.Default)
    }

    @Test
    fun normalEditionListsFollowSystemFirstThenNineLanguages() {
        val languages = listOf(
            AppLanguage.English,
            AppLanguage.Spanish,
            AppLanguage.German,
            AppLanguage.French,
            AppLanguage.Japanese,
            AppLanguage.Russian,
            AppLanguage.Hindi,
            AppLanguage.SimplifiedChinese,
            AppLanguage.TraditionalChinese,
        )
        assertEquals(languages, AppLanguage.selectable)
        assertEquals(listOf(AppLanguage.FollowSystem) + languages, AppLanguage.options(AppEdition.Normal))
        assertEquals(AppLanguage.entries.toSet(), AppLanguage.options(AppEdition.Normal).toSet())
        assertEquals(emptyList<AppLanguage>(), AppLanguage.options(AppEdition.SpanishFixed))
    }

    @Test
    fun persistedChoiceRoundTripsThroughLanguageTag() {
        AppLanguage.options(AppEdition.Normal).forEach { option ->
            assertEquals(option, AppLanguage.fromPersisted(option.languageTag, AppEdition.Normal))
        }
    }

    @Test
    fun legacyChinesePreferenceIsRestoredInsteadOfFallingBackToSpanish() {
        // 旧版本保存的 "zh-CN" 恢复为简体中文；繁体保存为 "zh-TW"。
        assertEquals(AppLanguage.SimplifiedChinese, AppLanguage.fromPersisted("zh-CN", AppEdition.Normal))
        assertEquals(AppLanguage.TraditionalChinese, AppLanguage.fromPersisted("zh-TW", AppEdition.Normal))
        // 非标准写法按 locale 规则归一。
        assertEquals(AppLanguage.SimplifiedChinese, AppLanguage.fromPersisted("zh", AppEdition.Normal))
        assertEquals(AppLanguage.TraditionalChinese, AppLanguage.fromPersisted("zh-HK", AppEdition.Normal))
        assertEquals(AppLanguage.English, AppLanguage.fromPersisted("en-US", AppEdition.Normal))
    }

    @Test
    fun languageSelectorUsesEachLanguageNativeName() {
        val expected = mapOf(
            AppLanguage.English to "English",
            AppLanguage.Spanish to "Español",
            AppLanguage.German to "Deutsch",
            AppLanguage.French to "Français",
            AppLanguage.Japanese to "日本語",
            AppLanguage.Russian to "Русский",
            AppLanguage.Hindi to "हिन्दी",
            AppLanguage.SimplifiedChinese to "简体中文",
            AppLanguage.TraditionalChinese to "繁體中文",
        )
        assertEquals(expected.keys, AppLanguage.selectable.toSet())
        expected.forEach { (language, name) -> assertEquals(name, language.nativeName) }
    }

    @Test
    fun traditionalChineseUsesExplicitTaiwanLocaleForResources() {
        assertEquals("zh-TW", AppLanguage.TraditionalChinese.languageTag)
        val locale = Locale.forLanguageTag(AppLanguage.TraditionalChinese.languageTag)
        assertEquals("zh", locale.language)
        assertEquals("TW", locale.country)
        assertTrue(AppLanguage.TraditionalChinese.isChinese)
        assertTrue(AppLanguage.SimplifiedChinese.isChinese)
        assertEquals(false, AppLanguage.Japanese.isChinese)
    }

    @Test
    fun systemLocaleMapsChineseScriptsAndRegions() {
        listOf("zh-TW", "zh-HK", "zh-MO", "zh-Hant", "zh-Hant-TW", "zh-Hant-HK", "zh-Hant-CN", "zh_TW", "ZH-hk").forEach { tag ->
            assertEquals(tag, AppLanguage.TraditionalChinese, AppLanguage.fromLanguageTag(tag))
        }
        listOf("zh", "zh-CN", "zh-SG", "zh-Hans", "zh-Hans-CN", "zh-Hans-HK", "zh-Hans-TW", "zh-MY", "zh_CN").forEach { tag ->
            assertEquals(tag, AppLanguage.SimplifiedChinese, AppLanguage.fromLanguageTag(tag))
        }
        assertEquals(AppLanguage.TraditionalChinese, AppLanguage.fromLocale(Locale.TRADITIONAL_CHINESE))
        assertEquals(AppLanguage.SimplifiedChinese, AppLanguage.fromLocale(Locale.SIMPLIFIED_CHINESE))
        assertEquals(AppLanguage.TraditionalChinese, AppLanguage.fromLocale(Locale.Builder().setLanguage("zh").setScript("Hant").build()))
    }

    @Test
    fun systemLocaleMapsOtherLanguagesByLanguageCode() {
        assertEquals(AppLanguage.English, AppLanguage.fromLanguageTag("en-GB"))
        assertEquals(AppLanguage.Spanish, AppLanguage.fromLanguageTag("es-419"))
        assertEquals(AppLanguage.Spanish, AppLanguage.fromLanguageTag("es-MX"))
        assertEquals(AppLanguage.German, AppLanguage.fromLanguageTag("de-AT"))
        assertEquals(AppLanguage.French, AppLanguage.fromLanguageTag("fr-CA"))
        assertEquals(AppLanguage.Japanese, AppLanguage.fromLanguageTag("ja-JP"))
        assertEquals(AppLanguage.Russian, AppLanguage.fromLanguageTag("ru"))
        assertEquals(AppLanguage.Hindi, AppLanguage.fromLanguageTag("hi-IN"))
        assertNull(AppLanguage.fromLanguageTag("pt-BR"))
        assertNull(AppLanguage.fromLanguageTag("ko"))
        assertNull(AppLanguage.fromLanguageTag("system"))
        assertNull(AppLanguage.fromLanguageTag(""))
        assertNull(AppLanguage.fromLanguageTag(null))
    }

    @Test
    fun neverChosenResolvesBySystemLanguage_unsupportedFallsBackToSpanish() {
        val expected = linkedMapOf(
            "zh-Hans" to AppLanguage.SimplifiedChinese,
            "zh-Hans-CN" to AppLanguage.SimplifiedChinese,
            "zh-TW" to AppLanguage.TraditionalChinese,
            "zh-HK" to AppLanguage.TraditionalChinese,
            "es-MX" to AppLanguage.Spanish,
            "en-US" to AppLanguage.English,
            "ja" to AppLanguage.Japanese,
            "pt-BR" to AppLanguage.Spanish,
        )
        expected.forEach { (tag, language) ->
            val system = Locale.forLanguageTag(tag)
            val choice = AppLanguage.fromPersisted(null, AppEdition.Normal)
            assertEquals(tag, language, AppLanguage.effective(choice, AppEdition.Normal, system))
            assertEquals(tag, language, AppLanguage.startupLanguage(AppEdition.Normal, system))
            assertEquals(tag, language, AppLanguage.resolveSystem(system))
        }
        assertEquals(AppLanguage.Spanish, AppLanguage.resolveSystem(null))
    }

    @Test
    fun manualChoiceNoLongerFollowsSystem() {
        val choice = AppLanguage.fromPersisted("ja", AppEdition.Normal)
        listOf("zh-TW", "en-US", "es-MX", "pt-BR").forEach { tag ->
            assertEquals(AppLanguage.Japanese, AppLanguage.effective(choice, AppEdition.Normal, Locale.forLanguageTag(tag)))
        }
        // 手动选“跟随系统”后又回到按系统解析。
        val follow = AppLanguage.fromPersisted("system", AppEdition.Normal)
        assertEquals(AppLanguage.TraditionalChinese, AppLanguage.effective(follow, AppEdition.Normal, Locale.forLanguageTag("zh-MO")))
    }

    @Test
    fun defaultSystemLocaleComesFromSystemLocaleProvider() {
        SystemLocale.debugOverride(Locale.forLanguageTag("zh-HK"))
        assertEquals(AppLanguage.TraditionalChinese, AppLanguage.effective(AppLanguage.FollowSystem, AppEdition.Normal))
        assertEquals(AppLanguage.TraditionalChinese, AppLanguage.startupLanguage(AppEdition.Normal))
        SystemLocale.debugOverride(Locale.forLanguageTag("fr-BE"))
        assertEquals(AppLanguage.French, AppLanguage.startupLanguage(AppEdition.Normal))
        // 进程默认 Locale 被改写后也不影响系统语言判断。
        val previous = Locale.getDefault()
        try {
            Locale.setDefault(Locale.forLanguageTag("es"))
            assertEquals(AppLanguage.French, AppLanguage.startupLanguage(AppEdition.Normal))
        } finally {
            Locale.setDefault(previous)
        }
    }
}
