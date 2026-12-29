package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.core.model.MessageSticker
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.emoji.EmojiRepository
import com.redcode.im.androidapp.data.linkpreview.LinkPreviewRepository
import com.redcode.im.androidapp.data.linkpreview.LinkPreviewResolution
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.feature.chat.v4.V4LinkPreviewDraft
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** 011 T027 2b：ViewModel 的链接预览草稿、带 token 发送、v4 贴纸发送、最近使用与退格。 */
@OptIn(ExperimentalCoroutinesApi::class)
class ChatDetailComposerV4Test {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val packId = "0b8a3c1e-7d2f-4c55-9a61-3f0e2d1c4b5a"
    private val itemId = "9f1e2d3c-4b5a-4c69-8d7e-6f5a4b3c2d1e"

    private class RecordingRepository(private val inner: InMemoryChatRepository = InMemoryChatRepository()) : ChatRepository by inner {
        val linkPreviewSends = mutableListOf<Triple<String, String, MessageLinkPreview?>>()
        val plainSends = mutableListOf<String>()
        val stickerSends = mutableListOf<Pair<MessageSticker, String?>>()

        override suspend fun sendText(roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?): ChatMessage {
            plainSends += text
            return inner.sendText(roomId, senderId, senderName, text, quotedMessageId)
        }

        override suspend fun sendTextWithLinkPreview(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
            linkPreviewToken: String,
            draftPreview: MessageLinkPreview?,
        ): ChatMessage {
            linkPreviewSends += Triple(text, linkPreviewToken, draftPreview)
            return inner.sendText(roomId, senderId, senderName, text, quotedMessageId)
        }

        override suspend fun uploadAndSendSticker(
            roomId: String,
            senderId: String,
            senderName: String,
            file: AttachmentUploadPayload,
            sticker: MessageSticker,
            quotedMessageId: String?,
            onProgress: (String, Float) -> Unit,
        ): ChatMessage {
            stickerSends += sticker to file.fileName
            return inner.uploadAndSendSticker(roomId, senderId, senderName, file, sticker, quotedMessageId, onProgress)
        }
    }

    private class FakeLinkPreviews(var result: LinkPreviewResolution) : LinkPreviewRepository {
        val requested = mutableListOf<String>()

        override suspend fun resolve(url: String): LinkPreviewResolution {
            requested += url
            return result
        }
    }

    private class Emoji : EmojiRepository {
        override suspend fun loadStickerPacks(): List<StickerPack> = emptyList()

        override suspend fun prepareStickerUpload(sticker: StickerItem): AttachmentUploadPayload =
            AttachmentUploadPayload(bytes = "webp".encodeToByteArray(), fileName = "${sticker.id}.webp", mime = "image/webp")
    }

    private fun viewModel(
        repository: ChatRepository,
        previews: LinkPreviewRepository,
        preferences: InMemoryUserPreferenceStore = InMemoryUserPreferenceStore(),
    ) = ChatDetailViewModel(
        chatRepository = repository,
        roomId = "room-general",
        currentUserId = "user-me",
        currentUserName = "Me",
        chatPreferenceStore = preferences,
        emojiRepository = Emoji(),
        linkPreviewRepository = previews,
    )

    private val ready = LinkPreviewResolution.Ready(MessageLinkPreview(url = "https://a.mx", title = "A"), "tok-1")

    @Test
    fun readyDraftSendsTokenAndClearsBar() =
        runTest {
            val repository = RecordingRepository()
            val previews = FakeLinkPreviews(ready)
            val vm = viewModel(repository, previews)
            vm.onDraftChange("mira https://a.mx")
            vm.updateLinkPreviewDraft(vm.composerState.text.toString(), displayEnabled = true)
            advanceUntilIdle()
            assertEquals(V4LinkPreviewDraft.Ready("https://a.mx", ready.preview, "tok-1"), vm.linkPreviewDraft.value)
            // 同一网址继续输入：不再请求。
            vm.onDraftChange("mira https://a.mx ya")
            vm.updateLinkPreviewDraft(vm.composerState.text.toString(), displayEnabled = true)
            advanceUntilIdle()
            assertEquals(listOf("https://a.mx"), previews.requested)

            assertTrue(vm.sendDraft())
            advanceUntilIdle()
            assertEquals(listOf(Triple("mira https://a.mx ya", "tok-1", ready.preview)), repository.linkPreviewSends)
            assertTrue(repository.plainSends.isEmpty())
            assertEquals(V4LinkPreviewDraft.None, vm.linkPreviewDraft.value)
            vm.close()
        }

    @Test
    fun dismissedOrRemovedLinkSendsPlainText() =
        runTest {
            val repository = RecordingRepository()
            val vm = viewModel(repository, FakeLinkPreviews(ready))
            vm.onDraftChange("https://a.mx")
            vm.updateLinkPreviewDraft("https://a.mx", displayEnabled = true)
            advanceUntilIdle()
            vm.dismissLinkPreview()
            assertEquals(V4LinkPreviewDraft.Dismissed("https://a.mx"), vm.linkPreviewDraft.value)
            vm.updateLinkPreviewDraft("https://a.mx", displayEnabled = true)
            assertEquals(V4LinkPreviewDraft.Dismissed("https://a.mx"), vm.linkPreviewDraft.value)
            assertTrue(vm.sendDraft())
            advanceUntilIdle()
            assertEquals(listOf("https://a.mx"), repository.plainSends)
            assertTrue(repository.linkPreviewSends.isEmpty())
            vm.close()
        }

    @Test
    fun unsupportedServerStopsRequestingAndDisplayOffNeverRequests() =
        runTest {
            val previews = FakeLinkPreviews(LinkPreviewResolution.Unsupported)
            val vm = viewModel(RecordingRepository(), previews)
            vm.updateLinkPreviewDraft("https://a.mx", displayEnabled = true)
            advanceUntilIdle()
            assertEquals(V4LinkPreviewDraft.None, vm.linkPreviewDraft.value)
            vm.updateLinkPreviewDraft("https://b.mx", displayEnabled = true)
            advanceUntilIdle()
            assertEquals(listOf("https://a.mx"), previews.requested)

            val off = FakeLinkPreviews(ready)
            val vm2 = viewModel(RecordingRepository(), off)
            vm2.updateLinkPreviewDraft("https://a.mx", displayEnabled = false)
            advanceUntilIdle()
            assertTrue(off.requested.isEmpty())
            assertEquals(V4LinkPreviewDraft.None, vm2.linkPreviewDraft.value)
            vm.close()
            vm2.close()
        }

    @Test
    fun failedOrEmptyResolveHidesBarAndSendsPlain() =
        runTest {
            val repository = RecordingRepository()
            val previews = FakeLinkPreviews(LinkPreviewResolution.Failed)
            val vm = viewModel(repository, previews)
            vm.onDraftChange("https://a.mx")
            vm.updateLinkPreviewDraft("https://a.mx", displayEnabled = true)
            advanceUntilIdle()
            assertEquals(V4LinkPreviewDraft.Empty("https://a.mx"), vm.linkPreviewDraft.value)
            previews.result = LinkPreviewResolution.NoPreview
            vm.updateLinkPreviewDraft("https://b.mx", displayEnabled = true)
            advanceUntilIdle()
            assertEquals(V4LinkPreviewDraft.Empty("https://b.mx"), vm.linkPreviewDraft.value)
            assertTrue(vm.sendDraft())
            advanceUntilIdle()
            assertEquals(listOf("https://a.mx"), repository.plainSends)
            vm.close()
        }

    @Test
    fun serverStickerSendsStickerExtraWithoutDraftAndRecordsRecent() =
        runTest {
            val repository = RecordingRepository()
            val preferences = InMemoryUserPreferenceStore()
            val vm = viewModel(repository, FakeLinkPreviews(ready), preferences)
            vm.onDraftChange("borrador")
            vm.sendSticker(StickerItem(id = itemId, label = "ok", imageObjectKey = "emoji/x.webp", mime = "image/webp"), packId = packId)
            advanceUntilIdle()
            assertEquals(listOf(MessageSticker(packId, itemId) to "$itemId.webp"), repository.stickerSends)
            // 贴纸消息不带输入框文字，草稿保留。
            assertEquals("borrador", vm.composerState.text.toString())
            assertEquals(listOf("$packId/$itemId"), vm.recentStickers.value)
            vm.close()
        }

    @Test
    fun builtInStickerKeepsLegacyPathAndEmojiRecentsAndBackspace() =
        runTest {
            val repository = RecordingRepository()
            val vm = viewModel(repository, FakeLinkPreviews(ready))
            vm.sendSticker(StickerItem(id = "local-ok", label = "ok", imageObjectKey = "emoji/x.gif"), packId = "default")
            advanceUntilIdle()
            assertTrue(repository.stickerSends.isEmpty())

            vm.insertEmoji("👍")
            vm.insertEmoji("❤️")
            advanceUntilIdle()
            assertEquals(listOf("❤️", "👍"), vm.recentEmoji.value)
            assertEquals("👍❤️", vm.composerState.text.toString())
            // 退格按字符簇删：❤️（两个 UTF-16 单元）一次删掉。
            vm.deleteLastComposerCharacter()
            assertEquals("👍", vm.composerState.text.toString())
            vm.deleteLastComposerCharacter()
            assertEquals("", vm.composerState.text.toString())
            vm.deleteLastComposerCharacter()
            assertEquals("", vm.composerState.text.toString())
            vm.close()
        }
}
