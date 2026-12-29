package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.click
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.size
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.reports.InMemoryReportRepository
import com.redcode.im.androidapp.feature.contacts.ContactProfileScreen
import com.redcode.im.androidapp.feature.contacts.ContactReportScreen
import com.redcode.im.androidapp.feature.contacts.ReportViewModel
import com.redcode.im.androidapp.feature.contacts.ContactsViewModel
import com.redcode.im.androidapp.feature.rooms.v4.V4GroupReportPage
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class ContactProfileAndReportUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun contactProfileEditsRemarkAndOpensReport() {
        var openedReport = false
        var openedChat = false
        var deleted = false
        val viewModel = ContactsViewModel(InMemoryContactsRepository())
        val contact = Contact("user-alice", "alice", "Alice")

        composeRule.setContent {
            RedCodeTheme {
                var currentContact by remember { mutableStateOf(contact) }
                ContactProfileScreen(
                    contact = currentContact,
                    viewModel = viewModel,
                    accessToken = "token",
                    avatarCacheRepository = null,
                    onBack = {},
                    onOpenPrivateChat = { openedChat = true },
                    onOpenReport = { openedReport = true },
                    onDeleted = { deleted = true },
                    onContactUpdated = { updated -> currentContact = updated },
                )
            }
        }

        composeRule.onNodeWithTag("contact-profile-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("contact-profile-info-card").assertIsDisplayed()
        composeRule.onNodeWithTag("contact-profile-actions-card").assertIsDisplayed()
        composeRule.onNodeWithTag("contact-profile-actions-dock").assertIsDisplayed()
        composeRule.onNodeWithTag("contact-profile-report").performClick()
        assertTrue(openedReport)

        composeRule.onNodeWithTag("contact-profile-remark").performClick()
        composeRule.onNodeWithTag("contact-remark-input").performTextInput("小艾")
        composeRule.onNodeWithTag("contact-remark-save").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithText("小艾").assertExists() }.isSuccess
        }

        composeRule.onNodeWithTag("contact-profile-message").performClick()
        assertTrue(openedChat)
        composeRule.onNodeWithTag("contact-profile-delete").performScrollTo().assertIsDisplayed().performTouchInput { click() }
        composeRule.onAllNodesWithText("删除好友").assertCountEquals(2)
        composeRule.onAllNodesWithText("删除好友")[0].assertIsDisplayed()
        composeRule.onAllNodesWithText("删除好友")[1].assertIsDisplayed()
        composeRule.onNodeWithText("删除后将解除好友关系，但已有聊天记录仍会保留。").assertIsDisplayed()
    }

    @Test
    fun contactReportUploadsSubmitsAndShowsSuccess() {
        val viewModel = ReportViewModel(InMemoryReportRepository())
        viewModel.uploadScreenshots(
            listOf(
                AttachmentUploadPayload(
                    bytes = "screenshot".encodeToByteArray(),
                    fileName = "proof.png",
                    mime = "image/png",
                ),
            ),
        )

        composeRule.setContent {
            RedCodeTheme {
                ContactReportScreen(
                    contact = Contact("user-b", "bob", "Bob"),
                    viewModel = viewModel,
                    accessToken = "token",
                    avatarCacheRepository = null,
                    onBack = {},
                )
            }
        }

        composeRule.onNodeWithTag("contact-report-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("report-file-0").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("report-reason-骚扰信息").performClick()
        composeRule.onNodeWithTag("report-detail").performTextInput("持续发送骚扰消息")
        composeRule.onNodeWithTag("report-submit").performScrollTo().performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("report-success").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("举报已提交").assertIsDisplayed()
    }

    @Test
    fun smallScreenReportHasReachableChoicesUploadAndSubmit() {
        val viewModel = ReportViewModel(InMemoryReportRepository())
        composeRule.setContent {
            RedCodeTheme {
                Box(Modifier.size(320.dp, 480.dp)) {
                    ContactReportScreen(Contact("user-b", "bob", "Bob"), viewModel, "token", null, {})
                }
            }
        }
        listOf("骚扰信息", "欺诈风险", "不当内容", "其他").forEach { reason ->
            composeRule.onNodeWithTag("report-reason-$reason").performScrollTo().assertIsDisplayed().performClick()
            composeRule.onNodeWithTag("report-reason-$reason").assertIsSelected()
            org.junit.Assert.assertEquals(reason, viewModel.uiState.value.reason)
        }
        composeRule.onNodeWithTag("report-detail").performScrollTo().performTextInput("小屏提交举报")
        composeRule.onNodeWithTag("report-add-screenshots").performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithTag("report-submit").performScrollTo().assertIsDisplayed().assertIsNotEnabled()
        viewModel.uploadScreenshots(listOf(AttachmentUploadPayload("proof".encodeToByteArray(), "proof.png", "image/png")))
        composeRule.waitUntil(5_000) { viewModel.uiState.value.canSubmit }
        composeRule.onNodeWithTag("report-submit").performScrollTo().assertIsDisplayed().performTouchInput { click() }
        composeRule.waitUntil(5_000) { viewModel.uiState.value.success }
        composeRule.onNodeWithTag("report-success").assertIsDisplayed()
    }

    @Test
    fun smallScreenGroupReportKeepsReasonPayloadAndSubmitReachable() {
        val viewModel = ReportViewModel(InMemoryReportRepository())
        composeRule.setContent {
            RedCodeTheme {
                Box(Modifier.size(320.dp, 480.dp)) {
                    V4Theme { V4GroupReportPage(RoomInfo("group-a", "测试群"), viewModel, "token", null, {}) }
                }
            }
        }
        listOf("垃圾广告", "欺诈风险", "违法内容", "其他").forEach { reason ->
            composeRule.onNodeWithTag("group-report-reason-$reason").performScrollTo().assertIsDisplayed().performClick()
            composeRule.onNodeWithTag("group-report-reason-$reason").assertIsSelected()
            org.junit.Assert.assertEquals(reason, viewModel.uiState.value.reason)
        }
        composeRule.onNodeWithTag("group-report-detail").performScrollTo().performTextInput("小屏群举报")
        composeRule.onNodeWithTag("group-report-add-screenshots").performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithTag("group-report-submit").performScrollTo().assertIsDisplayed().assertIsNotEnabled()
        viewModel.uploadScreenshots(listOf(AttachmentUploadPayload("proof".encodeToByteArray(), "proof.png", "image/png")))
        composeRule.waitUntil(5_000) { viewModel.uiState.value.canSubmit }
        composeRule.onNodeWithTag("group-report-submit").performScrollTo().assertIsDisplayed().performTouchInput { click() }
        composeRule.waitUntil(5_000) { viewModel.uiState.value.success }
        composeRule.onNodeWithTag("group-report-finish").assertIsDisplayed()
    }
}
