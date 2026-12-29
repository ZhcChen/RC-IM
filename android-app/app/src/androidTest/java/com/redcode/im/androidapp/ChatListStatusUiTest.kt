package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.captureToImage
import androidx.compose.ui.test.hasAnyAncestor
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.toPixelMap
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.feature.chat.ChatListScreen
import com.redcode.im.androidapp.feature.chat.ChatListViewModel
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flowOf
import org.junit.Rule
import org.junit.Test
import org.junit.Assert.assertEquals

class ChatListStatusUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun statusIconsPreservePreviewAndMutedUnreadCount() {
        val summaries = listOf(
            ChatSummary("muted", "Pinned muted", ChatRoomType.Group, "Latest message", unreadCount = 7,
                isPinned = true, isMuted = true, notificationMode = ChatNotificationMode.Muted),
            ChatSummary("quiet", "No unread", ChatRoomType.Direct, "Already read", isMuted = true,
                notificationMode = ChatNotificationMode.Muted),
            ChatSummary("mentions", "Mentions preference", ChatRoomType.Group, "Ordinary message",
                notificationMode = ChatNotificationMode.MentionsOnly),
        )
        val repository = object : ChatRepository by InMemoryChatRepository() {
            override val chats: Flow<List<ChatSummary>> = flowOf(summaries)
        }
        val viewModel = ChatListViewModel(repository)
        composeRule.setContent {
            TestAppTheme {
                ChatListScreen(viewModel, "fixture", "fixture-token", null, {}, {}, active = false)
            }
        }
        composeRule.waitUntil(15_000) {
            runCatching { composeRule.onNodeWithTag("chat-row-muted").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("chat-pinned-muted", useUnmergedTree = true).assertIsDisplayed()
        composeRule.onNodeWithTag("chat-avatar-muted", useUnmergedTree = true).assertIsDisplayed()
        val pinnedPixels = composeRule.onNodeWithTag("chat-row-muted").captureToImage().toPixelMap()
        val recentPixels = composeRule.onNodeWithTag("chat-row-quiet").captureToImage().toPixelMap()
        assertEquals(Color(0xFFF2F2F3), pinnedPixels[1, 1])
        assertEquals(Color.White, recentPixels[1, 1])
        composeRule.onNodeWithTag("chat-muted-muted", useUnmergedTree = true).assertIsDisplayed()
        composeRule.onNodeWithText("Latest message", useUnmergedTree = true).assertIsDisplayed()
        composeRule.onNode(hasText("7") and hasAnyAncestor(hasTestTag("unread-badge-muted")), useUnmergedTree = true).assertIsDisplayed()
        composeRule.onNodeWithTag("chat-muted-quiet", useUnmergedTree = true).assertIsDisplayed()
        composeRule.onNodeWithTag("unread-badge-quiet", useUnmergedTree = true).assertDoesNotExist()
        composeRule.onNodeWithTag("chat-mentions-only-mentions", useUnmergedTree = true).assertIsDisplayed()
        composeRule.onNodeWithTag("unread-badge-mentions", useUnmergedTree = true).assertDoesNotExist()
        composeRule.onNodeWithText("Ordinary message", useUnmergedTree = true).assertIsDisplayed()
        captureUiAlignmentEvidence("chat-status-fixture")
    }
}
