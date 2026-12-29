package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import java.time.Instant
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flowOf
import org.junit.Assert.assertFalse
import org.junit.Rule
import org.junit.Test

class ChatDetailSendingUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun pendingSelfMessageShowsCornerSpinnerOnlyAfterDelay() {
        val viewModel =
            ChatDetailViewModel(
                chatRepository = PendingMessageRepository(),
                roomId = "room-pending",
                currentUserId = "user-me",
                currentUserName = "Me",
            )

        composeRule.mainClock.autoAdvance = false
        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary =
                        ChatSummary(
                            roomId = "room-pending",
                            title = "发送测试",
                            roomType = ChatRoomType.Direct,
                            lastMessagePreview = "pending",
                        ),
                    viewModel = viewModel,
                    onBack = {},
                )
            }
        }
        composeRule.mainClock.advanceTimeByFrame()

        assertFalse(
            runCatching { composeRule.onNodeWithTag("message-send-loading-pending-1").assertIsDisplayed() }.isSuccess,
        )
        composeRule.mainClock.advanceTimeBy(350)
        composeRule.onNodeWithTag("message-send-loading-pending-1").assertIsDisplayed()
    }
}

private class PendingMessageRepository : ChatRepository {
    override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

    override fun messages(roomId: String): Flow<List<ChatMessage>> =
        flowOf(
            listOf(
                ChatMessage(
                    id = "pending-1",
                    roomId = roomId,
                    senderId = "user-me",
                    senderName = "Me",
                    text = "发送中",
                    status = MessageStatus.Pending,
                    createdAt = Instant.now(),
                ),
            ),
        )

    override suspend fun sendText(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
    ): ChatMessage = error("not used")

    override suspend fun markRead(roomId: String) = Unit
}
