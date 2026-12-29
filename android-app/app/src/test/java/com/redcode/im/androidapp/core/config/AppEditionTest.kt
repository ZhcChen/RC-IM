package com.redcode.im.androidapp.core.config

import com.redcode.im.androidapp.BuildConfig
import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import com.redcode.im.androidapp.feature.settings.SettingsViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** 011 FR-030：西语固定版编译开关。 */
@OptIn(ExperimentalCoroutinesApi::class)
class AppEditionTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @After
    fun tearDown() {
        AppEdition.debugOverride(null)
        SystemLocale.debugOverride(null)
    }

    @Test
    fun buildConfigEdition_defaultsToNormal() {
        // 单测按默认 Gradle 属性构建：未传 redcode.edition 即正常版。
        assertEquals("normal", BuildConfig.REDCODE_EDITION)
        assertEquals(AppEdition.Normal, AppEdition.current)
    }

    @Test
    fun parse_acceptsKnownValuesAndFallsBackToNormal() {
        assertEquals(AppEdition.Normal, AppEdition.parse("normal"))
        assertEquals(AppEdition.SpanishFixed, AppEdition.parse("es"))
        assertEquals(AppEdition.SpanishFixed, AppEdition.parse(" es "))
        assertEquals(AppEdition.Normal, AppEdition.parse(null))
        assertEquals(AppEdition.Normal, AppEdition.parse("zh"))
    }

    @Test
    fun spanishFixed_alwaysResolvesSpanish_ignoringSavedPreference() {
        for (saved in listOf(null, "en", "ja", "zh-CN", "zh-TW", "system", "fr", "unknown")) {
            assertEquals(AppLanguage.Spanish, AppLanguage.fromPersisted(saved, AppEdition.SpanishFixed))
        }
        for (language in AppLanguage.entries) {
            assertEquals(AppLanguage.Spanish, AppLanguage.effective(language, AppEdition.SpanishFixed))
        }
        assertEquals(AppLanguage.Spanish, AppLanguage.startupLanguage(AppEdition.SpanishFixed))
        // 西语固定版不随系统语言变化。
        assertEquals(AppLanguage.Spanish, AppLanguage.startupLanguage(AppEdition.SpanishFixed, java.util.Locale.forLanguageTag("zh-TW")))
        assertEquals(AppLanguage.Spanish, AppLanguage.effective(AppLanguage.FollowSystem, AppEdition.SpanishFixed, java.util.Locale.forLanguageTag("ja")))
        assertFalse(AppFeatureFlags.languageSwitcherVisible(AppEdition.SpanishFixed))
    }

    @Test
    fun normal_showsSwitcherAndAppliesSelectableLanguagesOnly() {
        assertNull(AppEdition.Normal.fixedLanguage)
        assertTrue(AppFeatureFlags.normalEditionLanguageSwitcherVisible)
        assertTrue(AppFeatureFlags.languageSwitcherVisible(AppEdition.Normal))
        for (language in AppLanguage.selectable) {
            assertEquals(language, AppLanguage.effective(language, AppEdition.Normal))
            assertEquals(language, AppLanguage.fromPersisted(language.languageTag, AppEdition.Normal))
        }
        // 2026-11-21 起简体与繁体中文可选：旧中文偏好恢复为中文，不再落到西语。
        assertEquals(9, AppLanguage.selectable.size)
        assertEquals(AppLanguage.SimplifiedChinese, AppLanguage.effective(AppLanguage.SimplifiedChinese, AppEdition.Normal))
        assertEquals(AppLanguage.TraditionalChinese, AppLanguage.effective(AppLanguage.TraditionalChinese, AppEdition.Normal))
        assertEquals(AppLanguage.SimplifiedChinese, AppLanguage.fromPersisted("zh-CN", AppEdition.Normal))
        assertEquals(AppLanguage.TraditionalChinese, AppLanguage.fromPersisted("zh-TW", AppEdition.Normal))
        // 缺失、"system"、未知值 → 跟随系统；系统语言不受支持时回落西语。
        for (saved in listOf(null, "", "system", "unknown")) {
            assertEquals(AppLanguage.FollowSystem, AppLanguage.fromPersisted(saved, AppEdition.Normal))
        }
        assertEquals(AppLanguage.Default, AppLanguage.startupLanguage(AppEdition.Normal, java.util.Locale.forLanguageTag("pt-BR")))
        assertEquals(AppLanguage.English, AppLanguage.startupLanguage(AppEdition.Normal, java.util.Locale.forLanguageTag("en-US")))
    }

    @Test
    fun settingsViewModel_spanishFixed_hidesEntryAndForcesSpanish() =
        runTest {
            AppEdition.debugOverride(AppEdition.SpanishFixed)
            val preferences = InMemoryUserPreferenceStore(initialAppLanguage = AppLanguage.Japanese)
            val viewModel = SettingsViewModel(InMemorySettingsRepository(), preferences)

            assertFalse(viewModel.languageEntryVisible)
            assertEquals(AppLanguage.Spanish, viewModel.appLanguage.first())

            viewModel.setAppLanguage(AppLanguage.English)
            advanceUntilIdle()
            // 切换请求被忽略，偏好保持原值，生效语言仍为西语。
            assertEquals(AppLanguage.Japanese, preferences.appLanguage.first())
            assertEquals(AppLanguage.Spanish, viewModel.appLanguage.first())
        }

    @Test
    fun settingsViewModel_normal_followsPreference() =
        runTest {
            AppEdition.debugOverride(AppEdition.Normal)
            val preferences = InMemoryUserPreferenceStore(initialAppLanguage = AppLanguage.Spanish)
            val viewModel = SettingsViewModel(InMemorySettingsRepository(), preferences)

            assertTrue(viewModel.languageEntryVisible)
            assertEquals(AppLanguage.Spanish, viewModel.appLanguage.first())
            viewModel.setAppLanguage(AppLanguage.Japanese)
            advanceUntilIdle()
            assertEquals(AppLanguage.Japanese, preferences.appLanguage.first())
            assertEquals(AppLanguage.Japanese, viewModel.appLanguage.first())
            // 简体、繁体中文均可选。
            viewModel.setAppLanguage(AppLanguage.SimplifiedChinese)
            advanceUntilIdle()
            assertEquals(AppLanguage.SimplifiedChinese, viewModel.appLanguage.first())
            viewModel.setAppLanguage(AppLanguage.TraditionalChinese)
            advanceUntilIdle()
            assertEquals(AppLanguage.TraditionalChinese, preferences.appLanguage.first())
            assertEquals(AppLanguage.TraditionalChinese, viewModel.appLanguage.first())
        }

    @Test
    fun settingsViewModel_normal_legacyChinesePreferenceRendersChinese() =
        runTest {
            AppEdition.debugOverride(AppEdition.Normal)
            val preferences = InMemoryUserPreferenceStore(initialAppLanguage = AppLanguage.SimplifiedChinese)
            val viewModel = SettingsViewModel(InMemorySettingsRepository(), preferences)

            assertEquals(AppLanguage.SimplifiedChinese, viewModel.appLanguage.first())
        }

    @Test
    fun settingsViewModel_spanishFixed_ignoresChineseRequests() =
        runTest {
            AppEdition.debugOverride(AppEdition.SpanishFixed)
            val preferences = InMemoryUserPreferenceStore(initialAppLanguage = AppLanguage.TraditionalChinese)
            val viewModel = SettingsViewModel(InMemorySettingsRepository(), preferences)

            assertEquals(AppLanguage.Spanish, viewModel.appLanguage.first())
            viewModel.setAppLanguage(AppLanguage.SimplifiedChinese)
            advanceUntilIdle()
            assertEquals(AppLanguage.TraditionalChinese, preferences.appLanguage.first())
            assertEquals(AppLanguage.Spanish, viewModel.appLanguage.first())
        }

    @Test
    fun settingsViewModel_normal_followSystemOptionPersistsAndResolvesBySystemLocale() =
        runTest {
            AppEdition.debugOverride(AppEdition.Normal)
            SystemLocale.debugOverride(java.util.Locale.forLanguageTag("zh-HK"))
            val preferences = InMemoryUserPreferenceStore(initialAppLanguage = AppLanguage.Japanese)
            val viewModel = SettingsViewModel(InMemorySettingsRepository(), preferences)

            viewModel.setAppLanguage(AppLanguage.FollowSystem)
            advanceUntilIdle()
            assertEquals(AppLanguage.FollowSystem, preferences.appLanguage.first())
            assertEquals(AppLanguage.FollowSystem, viewModel.appLanguageChoice.first())
            assertEquals(AppLanguage.TraditionalChinese, viewModel.appLanguage.first())
            // 手动选择具体语言后不再跟随系统。
            viewModel.setAppLanguage(AppLanguage.German)
            advanceUntilIdle()
            SystemLocale.debugOverride(java.util.Locale.forLanguageTag("ja"))
            assertEquals(AppLanguage.German, viewModel.appLanguageChoice.first())
            assertEquals(AppLanguage.German, viewModel.appLanguage.first())
        }

    @Test
    fun settingsViewModel_spanishFixed_choiceIsSpanishAndFollowSystemIgnored() =
        runTest {
            AppEdition.debugOverride(AppEdition.SpanishFixed)
            SystemLocale.debugOverride(java.util.Locale.forLanguageTag("zh-TW"))
            val preferences = InMemoryUserPreferenceStore(initialAppLanguage = AppLanguage.FollowSystem)
            val viewModel = SettingsViewModel(InMemorySettingsRepository(), preferences)

            assertEquals(AppLanguage.Spanish, viewModel.appLanguageChoice.first())
            assertEquals(AppLanguage.Spanish, viewModel.appLanguage.first())
            viewModel.setAppLanguage(AppLanguage.English)
            advanceUntilIdle()
            assertEquals(AppLanguage.FollowSystem, preferences.appLanguage.first())
        }
}
