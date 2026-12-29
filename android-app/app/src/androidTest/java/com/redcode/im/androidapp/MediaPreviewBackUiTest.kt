package com.redcode.im.androidapp

import androidx.activity.ComponentActivity
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performClick
import androidx.test.espresso.Espresso
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import java.time.Instant
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flowOf
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class MediaPreviewBackUiTest {
    @get:Rule
    val composeRule = createAndroidComposeRule<ComponentActivity>()

    @Test
    fun systemBackFromMediaPreviewReturnsToChatDetail() {
        val attachment =
            MessageAttachment(
                key = "messages/room-preview/images_20260705/a.png",
                name = "a.png",
                mime = "image/png",
                size = 128,
            )
        val viewModel =
            ChatDetailViewModel(
                chatRepository = ImageMessageRepository(attachment),
                roomId = "room-preview",
                currentUserId = "user-me",
                currentUserName = "Me",
            )
        var backInvoked = false

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary =
                        ChatSummary(
                            roomId = "room-preview",
                            title = "预览返回测试",
                            roomType = ChatRoomType.Direct,
                            lastMessagePreview = "图片",
                        ),
                    viewModel = viewModel,
                    onBack = { backInvoked = true },
                )
            }
        }
        composeRule.waitForIdle()

        composeRule
            .onNodeWithTag("media-image-${attachment.key.hashCode()}")
            .performClick()
        composeRule.onNodeWithTag("media-preview").assertIsDisplayed()

        Espresso.pressBack()
        composeRule.waitForIdle()

        composeRule.onNodeWithTag("media-preview").assertDoesNotExist()
        assertFalse("预览关闭不应触发会话页返回", backInvoked)
        assertTrue("返回后应停留在会话页", composeRule.onAllNodes(androidx.compose.ui.test.hasTestTag("message-timeline-host")).fetchSemanticsNodes().isNotEmpty())
    }
}

private class ImageMessageRepository(private val attachment: MessageAttachment) : ChatRepository {
    override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

    override fun messages(roomId: String): Flow<List<ChatMessage>> =
        flowOf(
            listOf(
                ChatMessage(
                    id = "m-image",
                    roomId = roomId,
                    senderId = "user-me",
                    senderName = "Me",
                    text = "",
                    status = MessageStatus.Sent,
                    createdAt = Instant.now(),
                    parts =
                        listOf(
                            MessagePart(
                                position = 0,
                                type = MessagePartType.Image,
                                attachment = attachment,
                            ),
                        ),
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
