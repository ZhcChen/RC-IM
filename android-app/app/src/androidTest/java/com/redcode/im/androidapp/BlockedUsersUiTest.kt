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
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.BlockedUser
import com.redcode.im.androidapp.data.blocked.BlockedRepository
import com.redcode.im.androidapp.data.blocked.InMemoryBlockedRepository
import com.redcode.im.androidapp.feature.contacts.v4.V4BlockedScreen
import com.redcode.im.androidapp.feature.settings.BlockedUsersViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import org.junit.Rule
import org.junit.Test

class BlockedUsersUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun blockedUsersRendersUsersAndUnblockRemovesRow() {
        val repository = InMemoryBlockedRepository(users())
        val viewModel = BlockedUsersViewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                V4BlockedScreen(viewModel = viewModel, accessToken = "", avatarCacheRepository = null, onBack = {}, onOpenProfile = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("blocked-users-content").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("Pixel 8 Pro").assertIsDisplayed()
        composeRule.onNodeWithText("@pixel8").assertIsDisplayed()
        composeRule.onAllNodesWithText("对方无法向你发送消息或好友申请").assertCountEquals(2)
        composeRule.onNodeWithText("Mi MIX 2S").assertIsDisplayed()

        composeRule.onNodeWithTag("unblock-user-2").performClick()
        composeRule.onNodeWithTag("unblock-confirm-user-2").assertIsDisplayed().performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("blocked-users-success").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("已解除黑名单，对方可以重新向你发送好友申请。").assertIsDisplayed()
        composeRule.onNodeWithTag("blocked-user-user-2").assertDoesNotExist()
        composeRule.onNodeWithTag("blocked-user-user-1").assertIsDisplayed()
    }

    @Test
    fun blockedUsersShowsEmptyState() {
        val viewModel = BlockedUsersViewModel(InMemoryBlockedRepository())

        composeRule.setContent {
            RedCodeTheme {
                V4BlockedScreen(viewModel = viewModel, accessToken = "", avatarCacheRepository = null, onBack = {}, onOpenProfile = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("blocked-users-empty").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("黑名单为空").assertIsDisplayed()
    }

    @Test
    fun blockedUsersFailureShowsRetryAndRecovers() {
        val repository = FailingBlockedRepository("网络不可用", users())
        val viewModel = BlockedUsersViewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                V4BlockedScreen(viewModel = viewModel, accessToken = "", avatarCacheRepository = null, onBack = {}, onOpenProfile = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("blocked-users-error").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("网络不可用").assertIsDisplayed()

        repository.fail = false
        composeRule.onNodeWithTag("blocked-users-retry").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("blocked-user-user-1").assertExists() }.isSuccess
        }
    }

    @Test
    fun settingsOpensBlockedUsersPage() {

        composeRule.setContent {
            V4SettingsTestHost(V4SettingsTestDeps())
        }

        composeRule.onNodeWithTag("settings-account").performScrollTo().performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("account-security-list").performScrollToNode(hasTestTag("settings-blocked"))
        composeRule.onNodeWithTag("settings-blocked").assertIsDisplayed()
        composeRule.onNodeWithTag("settings-blocked").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("blocked-users-screen").assertIsDisplayed()
    }

    private fun users(): List<BlockedUser> =
        listOf(
            BlockedUser(
                userId = "user-1",
                username = "pixel8",
                nickname = "Pixel 8 Pro",
                blockedAt = "2026-08-10T08:00:00Z",
            ),
            BlockedUser(
                userId = "user-2",
                username = "mimix2s",
                nickname = "Mi MIX 2S",
                blockedAt = "2026-08-10T07:00:00Z",
            ),
        )

    private class FailingBlockedRepository(
        private val failureMessage: String,
        private val result: List<BlockedUser>,
    ) : BlockedRepository {
        var fail = true
        private val _session = MutableStateFlow<AuthSession?>(null)
        override val session: StateFlow<AuthSession?> = _session

        override suspend fun listBlocked(): List<BlockedUser> {
            if (fail) throw IllegalArgumentException(failureMessage)
            return result
        }

        override suspend fun blockUser(userId: String) = Unit

        override suspend fun unblockUser(userId: String) = Unit
    }
}
