package com.redcode.im.androidapp.persistence

import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import java.time.Instant
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 发送前翻译“发送人看原文”（`original_text`）在数据层的契约：
 * 请求 content = 译文、original_text = 原文；待发 / 失败记录持久化原文，重试沿用；WS 帧（不带原文）不冲掉本地原文；
 * 历史 / 编辑响应以服务端为准；附件说明文字、链接预览、编辑都走同一契约。
 */
class SentOriginalTextTest {
    private val room = "room-1"

    private fun session() =
        AuthSession(
            user = AuthUser(id = "user-me", accountName = "me", displayName = "Me"),
            tokens = TokenPair(accessToken = "access-token", refreshToken = "refresh-token"),
        )

    private class Rig(val local: RoomChatRepository, val remote: FakeChatRemoteDataSource, val repository: CachedRemoteChatRepository)

    private fun rig(): Rig {
        val local = RoomChatRepository(FakeChatDao())
        val remote = FakeChatRemoteDataSource()
        return Rig(local, remote, CachedRemoteChatRepository(remote, MutableStateFlow(session()), local))
    }

    private suspend fun Rig.cached(): List<ChatMessage> = local.messages(room).first()

    @Test
    fun sendText_putsTranslationInContentAndOriginalInOriginalText_andKeepsItAfterAnOldServerResponse() =
        runTest {
            val rig = rig()
            // 旧服务端：回包没有 original_text（responseOriginalText = null），本地仍要显示原文。
            val sent = rig.repository.sendText(room, "user-me", "Me", "Hola", null, "你好")

            assertEquals(listOf<String?>("你好"), rig.remote.sentOriginalTexts)
            assertEquals("Hola", sent.text)
            assertEquals("你好", sent.originalText)
            assertEquals("你好", rig.cached().single().originalText)
        }

    @Test
    fun sendText_withoutOriginalOrSameAsContent_sendsNoOriginalText() =
        runTest {
            val rig = rig()
            rig.repository.sendText(room, "user-me", "Me", "Hola", null, null)
            rig.repository.sendText(room, "user-me", "Me", "Hola", null, "  Hola ")
            rig.repository.sendText(room, "user-me", "Me", "Hola", null, "   ")

            assertEquals(listOf<String?>(null, null, null), rig.remote.sentOriginalTexts)
            assertTrue(rig.cached().all { it.originalText == null })
        }

    @Test
    fun failedSend_keepsTheFinalizedTranslationAndOriginal_andRetryReusesThemWithoutNewTranslation() =
        runTest {
            val rig = rig()
            rig.remote.failNextSend = true
            val failure = runCatching { rig.repository.sendText(room, "user-me", "Me", "Hola", null, "你好") }.exceptionOrNull()
            assertTrue(failure is com.redcode.im.androidapp.data.chat.MessageSendFailure)

            val failed = rig.cached().single()
            assertEquals(MessageStatus.Failed, failed.status)
            assertEquals("Hola", failed.text)
            assertEquals("你好", failed.originalText)

            // 应用重启后（新的仓库实例）重试：同一译文、同一原文，请求里照样带 original_text。
            val recreated = CachedRemoteChatRepository(rig.remote, MutableStateFlow(session()), rig.local)
            val sent = recreated.resendMessage(failed.id)

            assertEquals(2, rig.remote.sentOriginalTexts.size)
            assertEquals(listOf<String?>("你好", "你好"), rig.remote.sentOriginalTexts)
            assertEquals("Hola", sent?.text)
            assertEquals("你好", sent?.originalText)
            assertEquals("你好", rig.cached().single().originalText)
        }

    @Test
    fun wsEchoWithoutOriginalText_doesNotWipeTheLocalOne_butHistoryIsAuthoritative() =
        runTest {
            val rig = rig()
            val sent = rig.repository.sendText(room, "user-me", "Me", "Hola", null, "你好")

            // WS 帧不带 original_text：同一条消息更新时沿用本地已有的（含乐观消息、HTTP 响应里的值）。
            rig.local.applyIncomingMessage(sent.copy(originalText = null, isPinned = true), currentUserId = "user-me")
            assertEquals("你好", rig.cached().single().originalText)
            assertTrue(rig.cached().single().isPinned)

            // 其它设备编辑后历史刷新带回新原文：以服务端为准。
            rig.local.replaceMessagesForRefresh(room, listOf(sent.copy(originalText = "你好吗")))
            assertEquals("你好吗", rig.cached().single().originalText)

            // 服务端不再有原文（编辑时没带 / 被清空）：历史刷新后不再显示。
            rig.local.replaceMessagesForRefresh(room, listOf(sent.copy(originalText = null)))
            assertNull(rig.cached().single().originalText)
        }

    @Test
    fun serverResponseOriginalTextWinsOverThePendingOne() =
        runTest {
            val rig = rig()
            rig.remote.responseOriginalText = "服务端回的原文"
            val sent = rig.repository.sendText(room, "user-me", "Me", "Hola", null, "你好")
            assertEquals("服务端回的原文", sent.originalText)
            assertEquals("服务端回的原文", rig.cached().single().originalText)
        }

    @Test
    fun linkPreviewSend_keepsTokenAndCarriesOriginalText() =
        runTest {
            val rig = rig()
            rig.repository.sendTextWithLinkPreview(
                roomId = room,
                senderId = "user-me",
                senderName = "Me",
                text = "Mira https://example.com/a",
                quotedMessageId = null,
                linkPreviewToken = "token-1",
                draftPreview = null,
                originalText = "看这个 https://example.com/a",
            )

            assertEquals(1, rig.remote.richSendCalls)
            assertEquals("token-1", rig.remote.lastRichParts.single().linkPreviewToken)
            assertEquals("Mira https://example.com/a", rig.remote.lastRichParts.single().text)
            assertEquals(listOf<String?>("看这个 https://example.com/a"), rig.remote.sentOriginalTexts)
            assertEquals("看这个 https://example.com/a", rig.cached().single().originalText)
        }

    @Test
    fun attachmentCaption_isTranslatedButFileNameAndAttachmentAreUntouched() =
        runTest {
            val rig = rig()
            rig.repository.uploadAndSendAttachmentWithAcceptance(
                roomId = room,
                senderId = "user-me",
                senderName = "Me",
                file = AttachmentUploadPayload("attachment".encodeToByteArray(), "报告 final.pdf", "application/pdf"),
                type = MessagePartType.File,
                text = " Informe adjunto ",
                quotedMessageId = null,
                onProgress = { _, _ -> },
                onPendingAcceptance = {},
                originalText = "附上报告",
            )

            assertEquals("Informe adjunto", rig.remote.lastRichContent)
            assertEquals(listOf<String?>("附上报告"), rig.remote.sentOriginalTexts)
            assertEquals("报告 final.pdf", rig.remote.lastRichParts.single().attachment?.name)
            assertEquals(MessagePartType.File, rig.remote.lastRichParts.single().type)
            assertEquals("附上报告", rig.cached().single().originalText)
        }

    @Test
    fun editMessage_sendsNewOriginal_andWithoutOriginalClearsIt() =
        runTest {
            val rig = rig()
            val sent = rig.repository.sendText(room, "user-me", "Me", "Hola", null, "你好")

            val edited = rig.repository.editMessage(room, sent.id, "Buenos días", "早上好")
            assertEquals(listOf<String?>("早上好"), rig.remote.editedOriginalTexts)
            assertEquals("Buenos días", edited.text)
            assertEquals("早上好", edited.originalText)
            assertEquals("早上好", rig.cached().single().originalText)

            // 编辑时没带原文（关了发送翻译 / 无需翻译）：服务端清空，本地也不再显示旧原文。
            val plain = rig.repository.editMessage(room, sent.id, "Hola de nuevo", null)
            assertEquals(listOf<String?>("早上好", null), rig.remote.editedOriginalTexts)
            assertNull(plain.originalText)
            assertNull(rig.cached().single().originalText)
        }

    @Test
    fun wsEditEvent_clearsAStaleOriginalButEchoOfOurOwnEditKeepsIt() =
        runTest {
            val rig = rig()
            val sent = rig.repository.sendText(room, "user-me", "Me", "Hola", null, "你好")

            // 本机编辑后 WS 回显同一正文：保留 HTTP 响应里的新原文。
            rig.repository.editMessage(room, sent.id, "Buenos días", "早上好")
            rig.local.updateMessageEdited(room, sent.id, "Buenos días", Instant.ofEpochMilli(10))
            assertEquals("早上好", rig.cached().single().originalText)

            // 本人另一台设备把正文改成别的：这台设备上的旧原文已对不上，不能继续显示。
            rig.local.updateMessageEdited(room, sent.id, "Hasta luego", Instant.ofEpochMilli(20))
            assertNull(rig.cached().single().originalText)
        }

    @Test
    fun entityRoundTripKeepsOriginalText_andLegacyRowsDecodeAsNull() {
        val message =
            ChatMessage(
                id = "m1", roomId = room, senderId = "user-me", senderName = "Me", text = "Hola",
                status = MessageStatus.Sent, createdAt = Instant.ofEpochMilli(1), originalText = "你好",
            )
        assertEquals("你好", ChatMessageEntity.fromDomain(message).toDomain().originalText)
        assertNull(ChatMessageEntity.fromDomain(message.copy(originalText = null)).toDomain().originalText)
        // 迁移前的旧行没有该列值（NULL）。
        assertNull(ChatMessageEntity.fromDomain(message).copy(originalText = null).toDomain().originalText)
    }

    @Test
    fun backendMessage_originalTextOnlyForNonDeleted_andBlankIsNone() {
        val base = BackendChatMessage(id = "m1", roomId = room, senderId = "user-me", content = "Hola", createdAt = "2026-12-15T00:00:00Z")
        assertEquals("你好", base.copy(originalText = "你好").toDomain().originalText)
        assertNull(base.copy(originalText = "  ").toDomain().originalText)
        assertNull(base.copy(originalText = null).toDomain().originalText)
        // 已删除 / 撤回的消息不留原文。
        assertNull(base.copy(originalText = "你好", isDeleted = true).toDomain().originalText)
    }

    @Test
    fun inMemoryRepositoryStoresOriginalForTheViewModelLayerTests() =
        runTest {
            val repository = InMemoryChatRepository()
            val sent = repository.sendText(room, "user-me", "Me", "Hola", null, "你好")
            assertEquals("你好", sent.originalText)
            assertNull(repository.sendText(room, "user-me", "Me", "Hola", null, "Hola").originalText)
        }
}
