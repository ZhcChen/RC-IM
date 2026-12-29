package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performScrollToNode
import com.redcode.im.androidapp.core.model.LoginHistoryRecord
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.feature.settings.v4.V4LoginHistoryPage
import com.redcode.im.androidapp.feature.settings.LoginHistoryViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import org.junit.Rule
import org.junit.Test

class LoginHistoryUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun loginHistoryRendersSuccessAndFailureRecords() {
        val viewModel = LoginHistoryViewModel(FakeLoginHistoryRepository(records()))

        composeRule.setContent {
            RedCodeTheme {
                V4LoginHistoryPage(viewModel = viewModel, onBack = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("login-history-record-log-1").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("Pixel 8 Pro").assertIsDisplayed()
        composeRule.onNodeWithText("Mi MIX 2S").assertIsDisplayed()
        composeRule.onNodeWithText("异常").assertIsDisplayed()
        composeRule.onAllNodesWithText("账号密码", substring = true).assertCountEquals(2)
    }

    @Test
    fun loginHistoryShowsEmptyState() {
        val viewModel = LoginHistoryViewModel(FakeLoginHistoryRepository(emptyList()))

        composeRule.setContent {
            RedCodeTheme {
                V4LoginHistoryPage(viewModel = viewModel, onBack = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("login-history-empty").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("暂无登录记录").assertIsDisplayed()
    }

    @Test
    fun loginHistoryFailureShowsRetryAndRecovers() {
        val repository = FailingLoginHistoryRepository("网络不可用", records())
        val viewModel = LoginHistoryViewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                V4LoginHistoryPage(viewModel = viewModel, onBack = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("login-history-error").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("网络不可用").assertIsDisplayed()

        repository.fail = false
        composeRule.onNodeWithTag("login-history-retry").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("login-history-record-log-1").assertExists() }.isSuccess
        }
    }

    @Test
    fun settingsOpensLoginHistoryPage() {

        composeRule.setContent {
            V4SettingsTestHost(V4SettingsTestDeps())
        }

        composeRule.onNodeWithTag("settings-account").performScrollTo().performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("account-security-list").performScrollToNode(hasTestTag("settings-login-history"))
        composeRule.onNodeWithTag("settings-login-history").assertIsDisplayed()
        composeRule.onNodeWithTag("settings-login-history").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("login-history-screen").assertIsDisplayed()
    }

    private fun records(): List<LoginHistoryRecord> =
        listOf(
            LoginHistoryRecord(
                id = "log-1",
                ipAddress = "203.0.113.10",
                loginMethod = "password",
                loginAt = "2026-08-10T08:00:00Z",
                success = true,
                deviceName = "Pixel 8 Pro",
                platform = "android",
                locationCity = "深圳",
            ),
            LoginHistoryRecord(
                id = "log-2",
                ipAddress = "203.0.113.20",
                loginMethod = "password",
                loginAt = "2026-08-09T23:17:00Z",
                success = false,
                failureReason = "密码验证失败",
                deviceName = "Mi MIX 2S",
                platform = "android",
            ),
        )

    private class FakeLoginHistoryRepository(
        private val result: List<LoginHistoryRecord>,
    ) : AuthRepository {
        private val _session = MutableStateFlow<com.redcode.im.androidapp.core.model.AuthSession?>(null)
        override val session: StateFlow<com.redcode.im.androidapp.core.model.AuthSession?> = _session

        override suspend fun login(accountName: String, password: String) = error("不应调用")

        override suspend fun register(accountName: String, password: String, nickname: String) = error("不应调用")

        override suspend fun logout() {
            _session.value = null
        }

        override suspend fun loginHistory(): List<LoginHistoryRecord> = result
    }

    private class FailingLoginHistoryRepository(
        private val failureMessage: String,
        private val result: List<LoginHistoryRecord>,
    ) : AuthRepository {
        var fail = true
        private val _session = MutableStateFlow<com.redcode.im.androidapp.core.model.AuthSession?>(null)
        override val session: StateFlow<com.redcode.im.androidapp.core.model.AuthSession?> = _session

        override suspend fun login(accountName: String, password: String) = error("不应调用")

        override suspend fun register(accountName: String, password: String, nickname: String) = error("不应调用")

        override suspend fun logout() {
            _session.value = null
        }

        override suspend fun loginHistory(): List<LoginHistoryRecord> {
            if (fail) throw IllegalArgumentException(failureMessage)
            return result
        }
    }
}
