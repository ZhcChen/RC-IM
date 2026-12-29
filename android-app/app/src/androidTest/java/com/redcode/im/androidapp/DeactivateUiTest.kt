package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.click
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performTextInput
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.feature.settings.v4.V4DeactivatePage
import com.redcode.im.androidapp.feature.settings.DeactivateViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class DeactivateUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun deactivateFormGatesAndCompletes() {
        val repository = InMemoryAuthRepository()
        runBlocking { repository.register("tester", "password1", "Tester") }
        val viewModel = DeactivateViewModel(repository)
        var completed = false

        composeRule.setContent {
            RedCodeTheme {
                V4DeactivatePage(
                    viewModel = viewModel,
                    onBack = {},
                    onComplete = { completed = true },
                )
            }
        }

        composeRule.onNodeWithTag("deactivate-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("deactivate-submit").assertIsNotEnabled()
        composeRule.onNodeWithTag("deactivate-confirmation").performTextInput("注销账号")
        composeRule.onNodeWithTag("deactivate-submit").assertIsNotEnabled()
        composeRule.onNodeWithTag("deactivate-agreement").performScrollTo().assertIsDisplayed().performTouchInput { click() }
        composeRule.onNodeWithTag("deactivate-agreement").assertIsOn()
        composeRule.onNodeWithTag("deactivate-submit").performScrollTo().assertIsDisplayed().performTouchInput { click() }
        composeRule.onNodeWithTag("deactivate-confirmation-dialog").assertIsDisplayed()

        composeRule.onNodeWithText("确认注销").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("deactivate-success").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("注销申请已完成").assertIsDisplayed()

        composeRule.onNodeWithTag("deactivate-complete").performClick()
        composeRule.waitForIdle()
        assertTrue(completed)
    }

    @Test
    fun deactivateFailureKeepsDraft() {
        val viewModel = DeactivateViewModel(FailingAuthRepository("注销请求失败，账号仍保持正常状态。"))

        composeRule.setContent {
            RedCodeTheme {
                V4DeactivatePage(viewModel = viewModel, onBack = {}, onComplete = {})
            }
        }

        composeRule.onNodeWithTag("deactivate-confirmation").performTextInput("注销账号")
        composeRule.onNodeWithTag("deactivate-agreement").performScrollTo().assertIsDisplayed().performTouchInput { click() }
        composeRule.onNodeWithTag("deactivate-agreement").assertIsOn()
        composeRule.onNodeWithTag("deactivate-submit").performScrollTo().assertIsDisplayed().performTouchInput { click() }
        composeRule.onNodeWithText("确认注销").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("deactivate-error").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("注销请求失败，账号仍保持正常状态。").performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithTag("deactivate-confirmation").performScrollTo().assertIsDisplayed()
    }

    @Test
    fun settingsOpensDeactivatePage() {

        composeRule.setContent {
            V4SettingsTestHost(V4SettingsTestDeps())
        }

        composeRule.onNodeWithTag("settings-account").performScrollTo().performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("account-security-list").performScrollToNode(hasTestTag("settings-deactivate"))
        composeRule.onNodeWithTag("settings-deactivate").assertIsDisplayed()
        composeRule.onNodeWithTag("settings-deactivate").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("deactivate-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("deactivate-submit").assertIsNotEnabled()
    }

    private class FailingAuthRepository(
        private val failureMessage: String,
    ) : AuthRepository {
        private val _session = MutableStateFlow<AuthSession?>(null)
        override val session: StateFlow<AuthSession?> = _session

        override suspend fun login(accountName: String, password: String): AuthSession = error("不应调用")

        override suspend fun register(accountName: String, password: String, nickname: String): AuthSession = error("不应调用")

        override suspend fun deactivateAccount(): String = throw IllegalArgumentException(failureMessage)

        override suspend fun logout() {
            _session.value = null
        }
    }
}
