package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.chat.PendingAcceptanceResult
import com.redcode.im.androidapp.data.upload.UploadProgressHub
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** 上传脱离聊天页生命周期、按消息 id 取消、保活计数的 ViewModel 行为。 */
@OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
class ChatDetailViewModelUploadLifecycleTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private class HangingUploadRepository(
        private val gate: CompletableDeferred<Unit>,
        private val started: CompletableDeferred<Unit>,
        private val delegate: ChatRepository = InMemoryChatRepository(),
        var encrypted: Boolean = false,
    ) : ChatRepository by delegate {
        override fun uploadsEncrypted(): Boolean = encrypted

        override suspend fun uploadAndSendAttachmentWithAcceptance(
            roomId: String,
            senderId: String,
            senderName: String,
            file: AttachmentUploadPayload,
            type: MessagePartType,
            text: String?,
            quotedMessageId: String?,
            onProgress: (String, Float) -> Unit,
            onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
        ): ChatMessage {
            onPendingAcceptance(PendingAcceptanceResult.Accepted("local-1"))
            started.complete(Unit)
            gate.await()
            throw IllegalStateException("not reached when cancelled")
        }
    }

    private fun payload() = AttachmentUploadPayload(bytes = ByteArray(10), fileName = "a.zip", mime = "application/zip")

    @Test
    fun uploadSurvivesViewModelCloseAndCanBeCancelledByMessageIdFromANewInstance() = runTest {
        val hub = UploadProgressHub()
        val started = CompletableDeferred<Unit>()
        val repository = HangingUploadRepository(CompletableDeferred(), started)
        val activeChanges = mutableListOf<Boolean>()
        hub.setActiveListener { activeChanges += it }
        val first =
            ChatDetailViewModel(repository, "room-general", "user-me", "Me", uploadProgressHub = hub, uploadScope = backgroundScope)

        first.uploadAndSendAttachment(file = payload(), type = MessagePartType.File)
        advanceUntilIdle()
        started.await()
        assertEquals(1, hub.activeUploads.value)
        assertEquals(listOf(true), activeChanges)

        // 离开聊天页：VM 关闭，但上传仍在进行（应用级作用域）。
        first.close()
        advanceUntilIdle()
        assertEquals(1, hub.activeUploads.value)

        // 重新进入聊天页后，用另一个 VM 实例按消息 id 取消。
        val second =
            ChatDetailViewModel(repository, "room-general", "user-me", "Me", uploadProgressHub = hub, uploadScope = backgroundScope)
        second.cancelUpload("local-1")
        advanceUntilIdle()

        assertEquals(0, hub.activeUploads.value)
        assertEquals(listOf(true, false), activeChanges)
        assertFalse(hub.cancel("local-1"))
    }

    @Test
    fun cancelUploadFallsBackToCurrentJobWhenMessageIsNotRegistered() = runTest {
        val hub = UploadProgressHub()
        val started = CompletableDeferred<Unit>()
        val repository = HangingUploadRepository(CompletableDeferred(), started)
        val viewModel =
            ChatDetailViewModel(repository, "room-general", "user-me", "Me", uploadProgressHub = hub, uploadScope = backgroundScope)
        viewModel.uploadAndSendAttachment(file = payload(), type = MessagePartType.File)
        advanceUntilIdle()
        started.await()

        viewModel.cancelUpload("unknown-id")
        advanceUntilIdle()
        kotlinx.coroutines.yield()
        advanceUntilIdle()

        assertEquals(0, hub.activeUploads.value)
        assertFalse(viewModel.uiState.value.isUploadingAttachment)
    }

    @Test
    fun uploadsEncryptedReflectsRepositoryRouting() = runTest {
        val repository = HangingUploadRepository(CompletableDeferred(), CompletableDeferred(), encrypted = true)
        val viewModel = ChatDetailViewModel(repository, "room-general", "user-me", "Me")
        assertTrue(viewModel.uploadsEncrypted())
        repository.encrypted = false
        assertFalse(viewModel.uploadsEncrypted())
    }
}
