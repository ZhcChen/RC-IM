package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatMessageQuote
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageReactionSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.MessageSticker
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import java.time.Instant
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flowOf
import org.junit.Rule
import org.junit.Test

/**
 * 011 T032 缺陷 D1 回归：非媒体气泡按内容定宽（`Modifier.width(IntrinsicSize.Max)`），气泡里任何
 * SubcomposeLayout（BoxWithConstraints、Lazy 列表等）都会在 intrinsic 测量时抛 `IllegalStateException`。
 * 修复前“发送中的文件气泡”（不定进度条）一渲染就崩溃；这里把每种气泡（含上传中 / 处理中 / 失败）
 * 都放进真实的 [ChatDetailScreen] 时间线渲染一遍，任何一种崩溃都会让用例失败。
 */
class ChatBubbleIntrinsicsUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun pendingFileWithoutProgressRendersIndeterminateBar() {
        // 修复前：选中文件回到聊天页的同一帧崩溃（D1 的真实路径，进度尚未上报 → 不定进度条）。
        render(listOf(selfFile("file-pending", MessageStatus.Pending)))
        composeRule.onNodeWithTag("upload-overlay-file-pending", useUnmergedTree = true).assertIsDisplayed()
        composeRule.onNodeWithTag("upload-bar", useUnmergedTree = true).assertIsDisplayed()
    }

    @Test
    fun pendingFileUploadingAndProcessingRender() {
        render(
            listOf(selfFile("file-half", MessageStatus.Pending), selfFile("file-done", MessageStatus.Pending)),
        ) { viewModel ->
            viewModel.uploadProgressHub.report("file-half", sentBytes = 2_048, totalBytes = 4_096)
            // 全部字节送达、等待服务端确认：回到不定进度（“处理中”）。
            viewModel.uploadProgressHub.report("file-done", sentBytes = 4_096, totalBytes = 4_096)
        }
        composeRule.onNodeWithTag("upload-label-file-half", useUnmergedTree = true).assertIsDisplayed()
        composeRule.onNodeWithTag("upload-label-file-done", useUnmergedTree = true).assertIsDisplayed()
    }

    @Test
    fun failedFileShowsRetry() {
        render(listOf(selfFile("file-failed", MessageStatus.Failed)))
        composeRule.onNodeWithTag("upload-failed-file-failed", useUnmergedTree = true).assertIsDisplayed()
    }

    @Test
    fun pendingImageVideoAndAlbumRender() {
        render(
            listOf(
                selfMedia("img-pending", listOf(MessagePartType.Image)),
                selfMedia("video-pending", listOf(MessagePartType.Video)),
                selfMedia("album-pending", listOf(MessagePartType.Image, MessagePartType.Image, MessagePartType.Image)),
            ),
        )
        composeRule.onNodeWithTag("upload-overlay-img-pending", useUnmergedTree = true).assertIsDisplayed()
    }

    @Test
    fun receivedFileAndVoiceRender() {
        render(
            listOf(
                peerMessage("peer-file", parts = listOf(attachmentPart(MessagePartType.File, "files/a.pdf", "application/pdf"))),
                peerMessage("peer-voice", parts = listOf(attachmentPart(MessagePartType.Audio, "voice/a.m4a", "audio/mp4", durationMs = 3_000))),
            ),
        )
        composeRule.onNodeWithTag("message-bubble-peer-file").assertIsDisplayed()
        composeRule.onNodeWithTag("message-bubble-peer-voice").assertIsDisplayed()
    }

    @Test
    fun linkPreviewQuoteAndReactionsRender() {
        val preview = MessageLinkPreview(url = "https://mercado.chatly-demo.mx/oferta", title = "Oferta", description = "Descripción", siteName = "Mercado")
        render(
            listOf(
                peerMessage(
                    "peer-link",
                    text = preview.url,
                    parts = listOf(MessagePart(position = 0, type = MessagePartType.Text, text = preview.url, linkPreview = preview)),
                ),
                peerMessage(
                    "peer-quote",
                    text = "Respuesta con cita",
                    quote = ChatMessageQuote(id = "peer-link", roomId = ROOM, senderId = "user-peer", senderName = "Peer", text = "Texto citado"),
                    reactions = listOf(MessageReactionSummary("👍", 1), MessageReactionSummary("❤️", 2, hasSelf = true)),
                ),
            ),
        )
        composeRule.onNodeWithTag("message-bubble-peer-link").assertIsDisplayed()
        composeRule.onNodeWithTag("message-bubble-peer-quote").assertIsDisplayed()
    }

    @Test
    fun stickerAndBigEmojiRender() {
        render(
            listOf(
                peerMessage(
                    "peer-sticker",
                    parts =
                        listOf(
                            attachmentPart(MessagePartType.Image, "stickers/a.webp", "image/webp").copy(
                                sticker = MessageSticker("00000000-0000-4000-8000-000000000001", "00000000-0000-4000-8000-000000000002"),
                            ),
                        ),
                ),
                peerMessage("peer-emoji", text = "😂"),
            ),
        )
        composeRule.waitForIdle()
    }

    private fun render(messages: List<ChatMessage>, prepare: (ChatDetailViewModel) -> Unit = {}) {
        val viewModel =
            ChatDetailViewModel(
                chatRepository = FixedMessagesRepository(messages),
                roomId = ROOM,
                currentUserId = SELF,
                currentUserName = "Me",
            )
        prepare(viewModel)
        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary = ChatSummary(roomId = ROOM, title = "Intrinsics", roomType = ChatRoomType.Direct, lastMessagePreview = ""),
                    viewModel = viewModel,
                    onBack = {},
                )
            }
        }
        composeRule.waitForIdle()
    }

    private fun selfFile(id: String, status: MessageStatus) =
        ChatMessage(
            id = id,
            roomId = ROOM,
            senderId = SELF,
            senderName = "Me",
            text = "",
            status = status,
            createdAt = Instant.now(),
            messageType = "file",
            parts = listOf(attachmentPart(MessagePartType.File, "local/$id.txt", "text/plain", size = 4_096)),
        )

    private fun selfMedia(id: String, types: List<MessagePartType>) =
        ChatMessage(
            id = id,
            roomId = ROOM,
            senderId = SELF,
            senderName = "Me",
            text = "",
            status = MessageStatus.Pending,
            createdAt = Instant.now(),
            parts =
                types.mapIndexed { index, type ->
                    attachmentPart(type, "local/$id-$index", if (type == MessagePartType.Video) "video/mp4" else "image/jpeg").copy(position = index)
                },
        )

    private fun peerMessage(
        id: String,
        text: String = "",
        parts: List<MessagePart> = emptyList(),
        quote: ChatMessageQuote? = null,
        reactions: List<MessageReactionSummary> = emptyList(),
    ) = ChatMessage(
        id = id,
        roomId = ROOM,
        senderId = "user-peer",
        senderName = "Peer",
        text = text,
        status = MessageStatus.Sent,
        createdAt = Instant.now(),
        parts = parts,
        quotedMessage = quote,
        reactions = reactions,
    )

    private fun attachmentPart(
        type: MessagePartType,
        key: String,
        mime: String,
        size: Long = 1_024,
        durationMs: Int? = null,
    ) = MessagePart(
        position = 0,
        type = type,
        attachment = MessageAttachment(key = key, name = key.substringAfterLast('/'), mime = mime, size = size, durationMs = durationMs),
    )

    private companion object {
        const val ROOM = "room-intrinsics"
        const val SELF = "user-me"
    }
}

private class FixedMessagesRepository(private val items: List<ChatMessage>) : ChatRepository {
    override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

    override fun messages(roomId: String): Flow<List<ChatMessage>> = flowOf(items)

    override suspend fun sendText(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
    ): ChatMessage = error("not used")

    override suspend fun markRead(roomId: String) = Unit
}
