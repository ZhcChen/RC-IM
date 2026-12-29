package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollToNode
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
import kotlinx.coroutines.flow.MutableStateFlow
import org.junit.Rule
import org.junit.Test

class AttachmentMessageUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun chatDetailRendersMediaFileAndVoiceBubbles() {
        val imageAttachment =
            MessageAttachment(
                key = "messages/room-a/images/a.png",
                name = "a.png",
                mime = "image/png",
                size = 2048,
                width = 640,
                height = 480,
            )
        val videoAttachment =
            MessageAttachment(
                key = "messages/room-a/videos/b.mp4",
                name = "b.mp4",
                mime = "video/mp4",
                size = 4096,
                durationMs = 18_000,
            )
        val fileAttachment =
            MessageAttachment(
                key = "messages/room-a/files/c.zip",
                name = "design-assets-2026-08.zip",
                mime = "application/zip",
                size = 12L * 1024L * 1024L,
            )
        val voiceAttachment =
            MessageAttachment(
                key = "messages/room-a/voices/d.m4a",
                name = "d.m4a",
                mime = "audio/mp4",
                size = 5120,
                durationMs = 18_000,
            )
        val viewModel =
            ChatDetailViewModel(
                chatRepository =
                    AttachmentMessagesRepository(
                        listOf(
                            ChatMessage(
                                id = "media-1",
                                roomId = "room-a",
                                senderId = "user-a",
                                senderName = "Alice",
                                text = "媒体消息",
                                status = MessageStatus.Sent,
                                createdAt = Instant.parse("2026-07-05T00:00:00Z"),
                                parts =
                                    listOf(
                                        MessagePart(0, MessagePartType.Image, attachment = imageAttachment),
                                        MessagePart(1, MessagePartType.Video, attachment = videoAttachment),
                                    ),
                            ),
                            ChatMessage(
                                id = "file-1",
                                roomId = "room-a",
                                senderId = "user-a",
                                senderName = "Alice",
                                text = "文件消息",
                                status = MessageStatus.Sent,
                                createdAt = Instant.parse("2026-07-05T00:01:00Z"),
                                parts =
                                    listOf(
                                        MessagePart(0, MessagePartType.File, attachment = fileAttachment),
                                    ),
                            ),
                            ChatMessage(
                                id = "voice-1",
                                roomId = "room-a",
                                senderId = "user-a",
                                senderName = "Alice",
                                text = "语音消息",
                                status = MessageStatus.Sent,
                                createdAt = Instant.parse("2026-07-05T00:02:00Z"),
                                parts =
                                    listOf(
                                        MessagePart(0, MessagePartType.Audio, attachment = voiceAttachment),
                                    ),
                            ),
                        ),
                    ),
                roomId = "room-a",
                currentUserId = "user-me",
                currentUserName = "Me",
            )

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary =
                        ChatSummary(
                            roomId = "room-a",
                            title = "附件测试",
                            roomType = ChatRoomType.Group,
                            lastMessagePreview = "媒体消息",
                        ),
                    viewModel = viewModel,
                    onBack = {},
                )
            }
        }

        val timeline = composeRule.onNodeWithTag("message-timeline")
        timeline.performScrollToNode(hasTestTag("media-image-${imageAttachment.key.hashCode()}"))
        composeRule.onNodeWithTag("media-image-${imageAttachment.key.hashCode()}").assertIsDisplayed()
        timeline.performScrollToNode(hasTestTag("media-video-${videoAttachment.key.hashCode()}"))
        composeRule.onNodeWithTag("media-video-${videoAttachment.key.hashCode()}").assertIsDisplayed()
        timeline.performScrollToNode(hasTestTag("file-attachment-${fileAttachment.key.hashCode()}"))
        composeRule.onNodeWithTag("file-attachment-${fileAttachment.key.hashCode()}").assertIsDisplayed()
        composeRule
            .onNodeWithTag("file-icon-${fileAttachment.key.hashCode()}", useUnmergedTree = true)
            .assertExists()
        timeline.performScrollToNode(hasTestTag("play-audio-${voiceAttachment.key.hashCode()}"))
        composeRule.onNodeWithTag("play-audio-${voiceAttachment.key.hashCode()}").assertIsDisplayed()
    }

    @Test
    fun chatDetailHidesLegacyAttachmentPlaceholderText() {
        val imageAttachment =
            MessageAttachment(
                key = "messages/room-a/images/legacy.png",
                name = "legacy.png",
                mime = "image/png",
                size = 1024,
            )
        val viewModel =
            ChatDetailViewModel(
                chatRepository =
                    AttachmentMessagesRepository(
                        listOf(
                            ChatMessage(
                                id = "legacy-label-1",
                                roomId = "room-a",
                                senderId = "user-a",
                                senderName = "Alice",
                                text = "[图片]",
                                status = MessageStatus.Sent,
                                createdAt = Instant.parse("2026-07-05T00:00:00Z"),
                                parts =
                                    listOf(
                                        MessagePart(0, MessagePartType.Image, attachment = imageAttachment),
                                    ),
                            ),
                            ChatMessage(
                                id = "legacy-label-2",
                                roomId = "room-a",
                                senderId = "user-a",
                                senderName = "Alice",
                                text = "caption [图片]",
                                status = MessageStatus.Sent,
                                createdAt = Instant.parse("2026-07-05T00:01:00Z"),
                                parts =
                                    listOf(
                                        MessagePart(0, MessagePartType.Image, attachment = imageAttachment),
                                    ),
                            ),
                        ),
                    ),
                roomId = "room-a",
                currentUserId = "user-me",
                currentUserName = "Me",
            )

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary =
                        ChatSummary(
                            roomId = "room-a",
                            title = "附件测试",
                            roomType = ChatRoomType.Group,
                            lastMessagePreview = "[图片]",
                        ),
                    viewModel = viewModel,
                    onBack = {},
                )
            }
        }

        composeRule.onNodeWithTag("message-timeline")
            .performScrollToNode(hasText("caption", substring = true))
        composeRule.onNodeWithText("[图片]", substring = true).assertDoesNotExist()
        composeRule.onNodeWithText("caption", substring = true).assertIsDisplayed()
    }

    @Test
    fun chatDetailOpensInAppMediaPreviewForImageAndVideo() {
        val imageAttachment =
            MessageAttachment(
                key = "messages/room-a/images/preview.png",
                name = "preview.png",
                mime = "image/png",
                size = 2048,
                width = 640,
                height = 480,
            )
        val videoAttachment =
            MessageAttachment(
                key = "messages/room-a/videos/preview.mp4",
                name = "preview.mp4",
                mime = "video/mp4",
                size = 4096,
                durationMs = 18_000,
            )
        val viewModel =
            ChatDetailViewModel(
                chatRepository =
                    AttachmentMessagesRepository(
                        listOf(
                            ChatMessage(
                                id = "preview-media-1",
                                roomId = "room-a",
                                senderId = "user-a",
                                senderName = "Alice",
                                text = "媒体预览",
                                status = MessageStatus.Sent,
                                createdAt = Instant.parse("2026-07-05T00:00:00Z"),
                                parts =
                                    listOf(
                                        MessagePart(0, MessagePartType.Image, attachment = imageAttachment),
                                        MessagePart(1, MessagePartType.Video, attachment = videoAttachment),
                                    ),
                            ),
                        ),
                    ),
                roomId = "room-a",
                currentUserId = "user-me",
                currentUserName = "Me",
            )

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary =
                        ChatSummary(
                            roomId = "room-a",
                            title = "媒体预览",
                            roomType = ChatRoomType.Group,
                            lastMessagePreview = "媒体预览",
                        ),
                    viewModel = viewModel,
                    onBack = {},
                )
            }
        }

        composeRule.onNodeWithTag("media-image-${imageAttachment.key.hashCode()}").performClick()
        composeRule.onNodeWithTag("media-preview").assertIsDisplayed()
        composeRule.onNodeWithText("1/2").assertIsDisplayed()
        composeRule.onNodeWithTag("media-preview-close").performClick()
        composeRule.onNodeWithTag("media-preview").assertDoesNotExist()

        composeRule.onNodeWithTag("media-video-${videoAttachment.key.hashCode()}").performClick()
        composeRule.onNodeWithTag("media-preview").assertIsDisplayed()
        composeRule.onNodeWithText("2/2").assertIsDisplayed()
    }

    private class AttachmentMessagesRepository(
        private val seed: List<ChatMessage>,
    ) : ChatRepository {
        private val messages = MutableStateFlow(seed)

        override val chats: Flow<List<ChatSummary>> = MutableStateFlow(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = messages

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage = error("not used")

        override suspend fun downloadAndCacheAttachment(
            roomId: String,
            attachment: MessageAttachment,
            forceRefresh: Boolean,
        ): MessageAttachment = attachment.copy(localPath = "/tmp/${attachment.displayName}")

        override suspend fun markRead(roomId: String) = Unit
    }
}
