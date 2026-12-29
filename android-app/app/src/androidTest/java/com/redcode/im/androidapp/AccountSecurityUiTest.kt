package com.redcode.im.androidapp

import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performScrollToNode
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import com.redcode.im.androidapp.feature.settings.SettingsViewModel
import com.redcode.im.androidapp.feature.settings.v4.V4StAccountPage
import com.redcode.im.androidapp.feature.settings.v4.V4UserSettingsController
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

// 011 T031：v3 `SettingsScreen` 已删除，改测 v4 设置栈（V4SettingsScreen + V4SettingsAccountPages）。
class AccountSecurityUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun accountSecurityPageGroupsLoginSecurityAndAccountActions() {
        composeRule.setContent { V4SettingsTestHost(V4SettingsTestDeps()) }

        composeRule.onNodeWithTag("settings-account").performScrollTo().performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("account-security-screen").assertExists()
        composeRule.onNodeWithTag("account-security-account").assertExists()
        composeRule.onNodeWithTag("account-security-list").performScrollToNode(hasTestTag("settings-deactivate"))
        composeRule.onNodeWithTag("settings-deactivate").assertExists()
        composeRule.onNodeWithTag("account-security-list").performScrollToNode(hasTestTag("settings-login-devices"))
        composeRule.onNodeWithTag("settings-login-devices").assertExists()
    }

    @Test
    fun directAccountEntryReturnsToCallerInsteadOfSettingsRoot() {
        var backCalls = 0

        composeRule.setContent {
            V4SettingsTestHost(
                V4SettingsTestDeps(),
                initialAccountPage = V4StAccountPage.Account,
                onExit = { backCalls += 1 },
            )
        }

        composeRule.onNodeWithTag("account-security-screen").assertExists()
        composeRule.onNodeWithTag("account-v4-back").performClick()
        composeRule.runOnIdle { assertEquals(1, backCalls) }
        composeRule.onNodeWithTag("settings-list").assertDoesNotExist()
    }

    @Test
    fun privacySwitchesPersistLocally() {
        val preferences = InMemoryUserPreferenceStore()
        val userSettings = V4UserSettingsController(InMemoryUserSettingsRepository())
        val deps =
            V4SettingsTestDeps(
                settings = SettingsViewModel(InMemorySettingsRepository(), preferences),
                userSettings = userSettings,
            )

        composeRule.setContent { V4SettingsTestHost(deps) }

        composeRule.onNodeWithTag("settings-privacy").performScrollTo().performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("toggle-read-receipt").assertExists() }.isSuccess
        }
        // v4 开关行没有 ToggleableState 语义，改为断言状态源：已读回执是服务端项，输入状态与自动下载是本机项。
        assertEquals(true, userSettings.state.value.settings?.readReceiptsEnabled)
        composeRule.onNodeWithTag("toggle-read-receipt").performScrollTo().performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) { userSettings.state.value.settings?.readReceiptsEnabled == false }

        assertEquals(true, preferences.privacy.value.typingStatus)
        composeRule.onNodeWithTag("toggle-typing-status").performScrollTo().performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) { !preferences.privacy.value.typingStatus }

        composeRule.onNodeWithTag("settings-v4-back").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("settings-data").performScrollTo().performClick()
        composeRule.waitForIdle()
        // 019 FR-031：自动下载改为“网络 × 会话类型 × 媒体类型”矩阵（设备级），选项写入本机存储；测试后恢复原值。
        val store =
            com.redcode.im.androidapp.data.preferences.SharedPreferencesAutoDownloadPreferenceStore.get(
                androidx.test.platform.app.InstrumentationRegistry.getInstrumentation().targetContext,
            )
        val original = store.state.value
        try {
            store.update { com.redcode.im.androidapp.data.preferences.AutoDownloadPreferences() }
            composeRule.onNodeWithTag("autodl-cellular-video").performScrollTo().performClick()
            composeRule.waitUntil(timeoutMillis = 5_000) { runCatching { composeRule.onNodeWithTag("autodl-option-3").assertExists() }.isSuccess }
            composeRule.onNodeWithTag("autodl-option-3").performClick()
            composeRule.waitUntil(timeoutMillis = 5_000) { store.state.value.cellular.video.direct && store.state.value.cellular.video.group }
        } finally {
            store.update { original }
        }
    }
}
