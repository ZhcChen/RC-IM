package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import com.redcode.im.androidapp.feature.settings.v4.V4DataPage
import com.redcode.im.androidapp.feature.settings.ChatSettingsViewModel
import com.redcode.im.androidapp.feature.settings.SettingsViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import org.junit.Rule
import org.junit.Test

class ChatSettingsUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun chatSettingsRendersSectionsAndTogglesAutoDownload() {
        val viewModel =
            ChatSettingsViewModel(
                userPreferenceStore = InMemoryUserPreferenceStore(),
                mediaCacheSize = { 1024L },
                clearMediaCache = {},
            )

        composeRule.setContent {
            RedCodeTheme {
                V4DataPage(chatSettingsViewModel = viewModel, autoDownloadStore = com.redcode.im.androidapp.data.preferences.InMemoryAutoDownloadPreferenceStore(), onNetworkDiagnostics = {}, onBack = {})
            }
        }

        composeRule.onNodeWithTag("chat-settings-screen").assertIsDisplayed()
        listOf("显示与媒体", "消息与存储").forEach { title ->
            composeRule.onNodeWithText(title).performScrollTo().assertIsDisplayed()
            val card = composeRule.onNodeWithTag("chat-settings-group-$title").fetchSemanticsNode().boundsInRoot
            val heading = composeRule.onNodeWithText(title, useUnmergedTree = true).fetchSemanticsNode().boundsInRoot
            org.junit.Assert.assertTrue("Section heading must be inside its card", card.contains(heading.topLeft) && card.contains(heading.bottomRight))
        }
        composeRule.onNodeWithTag("chat-settings-background").performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithTag("chat-settings-retention").performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithText("1.0 KB").performScrollTo().assertIsDisplayed()

        composeRule.onNodeWithTag("chat-settings-auto-download").performScrollTo().assertIsDisplayed().performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("chat-settings-auto-download").assertIsOn() }.isSuccess
        }
    }

    @Test
    fun clearCacheSuccessShowsMessage() {
        var cleared = false
        var size = 2048L
        val viewModel =
            ChatSettingsViewModel(
                userPreferenceStore = InMemoryUserPreferenceStore(),
                mediaCacheSize = { size },
                clearMediaCache = {
                    cleared = true
                    size = 0L
                },
            )

        composeRule.setContent {
            RedCodeTheme {
                V4DataPage(chatSettingsViewModel = viewModel, autoDownloadStore = com.redcode.im.androidapp.data.preferences.InMemoryAutoDownloadPreferenceStore(), onNetworkDiagnostics = {}, onBack = {})
            }
        }

        composeRule.onNodeWithTag("chat-settings-clear-cache").performScrollTo().performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("chat-settings-cache-message").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("缓存已清理").assertExists()
        composeRule.onNodeWithText("0 B").performScrollTo().assertIsDisplayed()
    }

    @Test
    fun clearCacheFailureShowsError() {
        val viewModel =
            ChatSettingsViewModel(
                userPreferenceStore = InMemoryUserPreferenceStore(),
                mediaCacheSize = { 64L },
                clearMediaCache = { error("清理失败，请稍后重试。") },
            )

        composeRule.setContent {
            RedCodeTheme {
                V4DataPage(chatSettingsViewModel = viewModel, autoDownloadStore = com.redcode.im.androidapp.data.preferences.InMemoryAutoDownloadPreferenceStore(), onNetworkDiagnostics = {}, onBack = {})
            }
        }

        composeRule.onNodeWithTag("chat-settings-clear-cache").performScrollTo().performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("chat-settings-cache-error").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("清理失败，请稍后重试。").assertExists()
    }

    // 011 T031：v4 设置首页没有“聊天设置”入口，缓存与自动下载归入“数据与存储”页（V4DataPage）。
    @Test
    fun settingsOpensDataPage() {
        val chatSettingsViewModel =
            ChatSettingsViewModel(
                userPreferenceStore = InMemoryUserPreferenceStore(),
                mediaCacheSize = { 0L },
                clearMediaCache = {},
            )

        composeRule.setContent { V4SettingsTestHost(V4SettingsTestDeps(chat = chatSettingsViewModel)) }

        composeRule.onNodeWithTag("settings-data").performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithTag("settings-data").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("settings-data-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("data-clear-cache").performScrollTo().assertIsDisplayed()
    }

    @Test
    fun settingsNotificationSwitchesPersist() {
        val preferences = InMemoryUserPreferenceStore()
        val settingsViewModel =
            SettingsViewModel(
                settingsRepository = InMemorySettingsRepository(),
                userPreferenceStore = preferences,
            )

        composeRule.setContent { V4SettingsTestHost(V4SettingsTestDeps(settings = settingsViewModel)) }

        composeRule.onNodeWithTag("settings-notifications").performScrollTo().performClick()
        composeRule.waitForIdle()
        // v4 开关行没有 ToggleableState 语义，改为断言本机通知偏好。
        val initial = preferences.notifications.value.mentions
        val mentions = composeRule.onNodeWithTag("toggle-notification-mentions")
        mentions.performScrollTo().performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) { preferences.notifications.value.mentions != initial }
        mentions.performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) { preferences.notifications.value.mentions == initial }
    }
}
