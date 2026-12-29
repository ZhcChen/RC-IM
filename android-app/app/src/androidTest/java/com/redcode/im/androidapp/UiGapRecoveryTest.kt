package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTextInput
import com.redcode.im.androidapp.e2ee.E2eeDeviceInfo
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.feature.contacts.ContactsViewModel
import com.redcode.im.androidapp.feature.contacts.v4.V4AddFriendScreen
import com.redcode.im.androidapp.feature.settings.E2eeDeviceManagementUiState
import com.redcode.im.androidapp.feature.settings.v4.V4E2eeDevicesPage
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

class UiGapRecoveryTest {
    @get:Rule val composeRule = createComposeRule()

    // 011 T031：v3 `AddFriendScreen` 已删除，改测 T028 的 v4 添加好友页（数据来自 InMemoryContactsRepository 种子）。
    private fun setAddFriend(viewModel: ContactsViewModel) {
        composeRule.setContent {
            TestAppTheme {
                V4AddFriendScreen(
                    viewModel = viewModel,
                    currentUserId = "me",
                    currentAccount = "me",
                    phoneRule = null,
                    accessToken = "",
                    avatarCacheRepository = null,
                    onBack = {},
                    onOpenProfile = {},
                    onOpenChat = {},
                    onOpenScan = {},
                    onOpenMyQr = {},
                )
            }
        }
    }

    @Test
    fun friendSearchShowsEmptyStateForUnknownAccount() {
        setAddFriend(ContactsViewModel(InMemoryContactsRepository()))
        composeRule.onNodeWithTag("add-friend-empty").assertDoesNotExist()
        composeRule.onNodeWithTag("add-friend-query").performTextInput("nobody")
        composeRule.onNodeWithTag("add-friend-search").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("add-friend-empty").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("add-friend-error").assertDoesNotExist()
    }

    @Test
    fun friendSearchShowsMatchingCard() {
        setAddFriend(ContactsViewModel(InMemoryContactsRepository()))
        composeRule.onNodeWithTag("add-friend-query").performTextInput("alice")
        composeRule.onNodeWithTag("add-friend-search").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("add-friend-card-user-alice").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("add-friend-card-user-alice").assertIsDisplayed()
    }

    // 011 T031：v3 `E2eeDevicesScreen` 已删除，改测 v4 加密设备页（有设备时错误以提示条 + “重试”链接显示）。
    @Test
    fun deviceFailureCanRetryAndFingerprintRemainsVisible() {
        var retries = 0
        composeRule.setContent {
            V4TestTheme {
                V4E2eeDevicesPage(
                    uiState = E2eeDeviceManagementUiState(
                        devices = listOf(E2eeDeviceInfo("device", "Test device", 1, "ABCD-EF12", "pending_approval")),
                        errorMessage = "Offline",
                    ),
                    viewModel = null,
                    onBack = {},
                    onRetry = { retries++ },
                )
            }
        }
        composeRule.onNodeWithTag("e2ee-devices-retry").performClick()
        composeRule.runOnIdle { assertEquals(1, retries) }
        composeRule.onNodeWithTag("e2ee-device-fingerprint-device").assertIsDisplayed()
        composeRule.onNodeWithText("ABCD-EF12", substring = true).assertIsDisplayed()
        captureUiAlignmentEvidence("e2ee-device-recovery-fixture")
    }
}
