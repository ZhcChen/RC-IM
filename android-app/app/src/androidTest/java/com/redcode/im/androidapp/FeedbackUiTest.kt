package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.size
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.data.feedback.FeedbackRepository
import com.redcode.im.androidapp.data.feedback.InMemoryFeedbackRepository
import com.redcode.im.androidapp.feature.settings.v4.V4FeedbackPage
import com.redcode.im.androidapp.feature.settings.FeedbackViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import org.junit.Rule
import org.junit.Test

class FeedbackUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun feedbackFormSubmitsAndContinueResets() {
        val viewModel = FeedbackViewModel(InMemoryFeedbackRepository())

        composeRule.setContent {
            RedCodeTheme {
                V4FeedbackPage(viewModel = viewModel, onBack = {})
            }
        }

        composeRule.onNodeWithTag("feedback-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("feedback-content").performTextInput("登录页按钮在小屏上显示不完整")
        composeRule.onNodeWithTag("feedback-submit").performScrollTo().performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("feedback-success-icon").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("反馈已提交").assertIsDisplayed()

        composeRule.onNodeWithTag("feedback-continue").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("feedback-content").performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithText("请详细描述你的体验或建议").assertIsDisplayed()
    }

    @Test
    fun feedbackFailureKeepsDraft() {
        val viewModel = FeedbackViewModel(FailingFeedbackRepository("提交失败，请检查网络后重试。"))

        composeRule.setContent {
            RedCodeTheme {
                V4FeedbackPage(viewModel = viewModel, onBack = {})
            }
        }

        composeRule.onNodeWithTag("feedback-content").performTextInput("打开消息列表偶尔卡顿")
        composeRule.onNodeWithTag("feedback-submit").performScrollTo().performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("feedback-error").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("提交失败，请检查网络后重试。").assertIsDisplayed()
        composeRule.onNodeWithTag("feedback-content").performScrollTo().assertIsDisplayed()
    }

    @Test
    fun settingsOpensFeedbackPage() {

        composeRule.setContent {
            V4SettingsTestHost(V4SettingsTestDeps())
        }

        composeRule.onNodeWithTag("settings-feedback").performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithTag("settings-feedback").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("feedback-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("feedback-submit").performScrollTo().assertIsDisplayed()
    }

    @Test
    fun smallScreenCategoryGridKeepsEveryChoiceAndSubmitReachable() {
        val viewModel = FeedbackViewModel(InMemoryFeedbackRepository())
        composeRule.setContent {
            RedCodeTheme {
                Box(Modifier.size(320.dp, 480.dp)) {
                    V4FeedbackPage(viewModel, onBack = {})
                }
            }
        }
        com.redcode.im.androidapp.feature.settings.FeedbackCategories.all.forEach { category ->
            composeRule.onNodeWithTag("feedback-category-${category.wire}").performScrollTo().assertIsDisplayed().performClick()
            composeRule.onNodeWithTag("feedback-category-${category.wire}").assertIsSelected()
            org.junit.Assert.assertEquals(category, viewModel.uiState.value.category)
        }
        composeRule.onNodeWithTag("feedback-content").performScrollTo().performTextInput("小屏反馈保留输入且提交可达")
        composeRule.onNodeWithTag("feedback-submit").performScrollTo().assertIsDisplayed().performClick()
        composeRule.waitUntil(5_000) { viewModel.uiState.value.isSuccess }
        composeRule.onNodeWithTag("feedback-success-icon").assertIsDisplayed()
    }

    private class FailingFeedbackRepository(
        private val failureMessage: String,
    ) : FeedbackRepository {
        override suspend fun submit(payload: com.redcode.im.androidapp.data.feedback.FeedbackPayload): String {
            throw IllegalArgumentException(failureMessage)
        }

        override suspend fun uploadAttachment(
            purpose: com.redcode.im.androidapp.data.feedback.FeedbackAttachmentPurpose,
            bytes: ByteArray,
            contentType: String,
        ): String = throw IllegalArgumentException(failureMessage)
    }
}
