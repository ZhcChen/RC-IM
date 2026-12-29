package com.redcode.im.androidapp.feature.chat

import androidx.compose.runtime.snapshots.Snapshot
import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.data.chat.ChatDraftStore
import com.redcode.im.androidapp.data.chat.InMemoryChatDraftStore
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** 草稿落盘：打开时恢复、输入防抖写入、发送 / 清空即删、离开会话补写、账号隔离、登出后不再写。 */
@OptIn(ExperimentalCoroutinesApi::class)
class ChatDraftPersistenceTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val room = "room-general"

    private fun TestScope.viewModel(
        store: ChatDraftStore,
        userId: String = "user-me",
        roomId: String = room,
        allowed: () -> Boolean = { true },
    ): ChatDetailViewModel {
        val vm = ChatDetailViewModel(
            chatRepository = InMemoryChatRepository(),
            roomId = roomId,
            currentUserId = userId,
            currentUserName = "Me",
            draftStore = store,
            draftDebounceMs = 400,
            draftWriteAllowed = allowed,
            draftFlushDispatcher = kotlinx.coroutines.test.UnconfinedTestDispatcher(testScheduler),
        )
        runCurrent()
        return vm
    }

    /** 模拟用户打字（生产里快照通知由 Compose 帧发出）。 */
    private fun type(vm: ChatDetailViewModel, text: String) {
        vm.onDraftChange(text)
        Snapshot.sendApplyNotifications()
    }

    @Test
    fun typingIsDebouncedBeforeWriting() = runTest {
        val store = InMemoryChatDraftStore()
        val vm = viewModel(store)
        type(vm, "ho")
        advanceTimeBy(300)
        type(vm, "hola")
        advanceTimeBy(300)
        // 距上次输入不足 400ms：还没写。
        assertNull(store.draft("user-me", room))
        advanceTimeBy(150)
        runCurrent()
        assertEquals("hola", store.draft("user-me", room))
    }

    @Test
    fun savedDraftIsRestoredWhenOpeningTheConversation() = runTest {
        val store = InMemoryChatDraftStore()
        store.setDraft("user-me", room, "pendiente")
        val vm = viewModel(store)
        advanceUntilIdle()
        assertEquals("pendiente", vm.composerState.text.toString())
    }

    /** 读取草稿时卡住，直到 [gate] 完成：模拟磁盘读取还没返回。 */
    private class GatedStore(val inner: InMemoryChatDraftStore, val gate: kotlinx.coroutines.CompletableDeferred<Unit>) : ChatDraftStore by inner {
        override suspend fun draft(userId: String, roomId: String): String? {
            gate.await()
            return inner.draft(userId, roomId)
        }
    }

    @Test
    fun restoreDoesNotOverwriteWhatTheUserAlreadyTyped() = runTest {
        val inner = InMemoryChatDraftStore()
        inner.setDraft("user-me", room, "viejo")
        val gate = kotlinx.coroutines.CompletableDeferred<Unit>()
        val vm = viewModel(GatedStore(inner, gate))
        // 磁盘读取返回之前，用户已经输入。
        type(vm, "nuevo")
        gate.complete(Unit)
        advanceUntilIdle()
        assertEquals("nuevo", vm.composerState.text.toString())
        advanceTimeBy(500)
        runCurrent()
        assertEquals("nuevo", inner.draft("user-me", room))
    }

    @Test
    fun draftsAreIsolatedPerAccountAndPerRoom() = runTest {
        val store = InMemoryChatDraftStore()
        store.setDraft("user-other", room, "ajeno")
        val vm = viewModel(store)
        advanceUntilIdle()
        assertEquals("", vm.composerState.text.toString())

        val otherRoom = viewModel(store, roomId = "room-2")
        type(otherRoom, "solo sala 2")
        advanceTimeBy(500)
        runCurrent()
        assertEquals("solo sala 2", store.draft("user-me", "room-2"))
        assertNull(store.draft("user-me", room))
        assertEquals("ajeno", store.draft("user-other", room))
    }

    @Test
    fun sendingDeletesThePersistedDraftImmediately() = runTest {
        val store = InMemoryChatDraftStore()
        val vm = viewModel(store)
        type(vm, "enviar esto")
        advanceTimeBy(500)
        runCurrent()
        assertEquals("enviar esto", store.draft("user-me", room))

        assertTrue(vm.sendDraft())
        // 不等防抖：发送当下就已删除，进程此刻被杀也不会恢复出已发送的文字。
        runCurrent()
        assertNull(store.draft("user-me", room))
        advanceUntilIdle()
        assertNull(store.draft("user-me", room))
    }

    @Test
    fun clearingTheInputDeletesTheDraft() = runTest {
        val store = InMemoryChatDraftStore()
        val vm = viewModel(store)
        type(vm, "borrame")
        advanceTimeBy(500)
        runCurrent()
        assertEquals("borrame", store.draft("user-me", room))
        type(vm, "")
        advanceTimeBy(500)
        runCurrent()
        assertNull(store.draft("user-me", room))
    }

    @Test
    fun leavingTheConversationFlushesPendingDraft() = runTest {
        val store = InMemoryChatDraftStore()
        val vm = viewModel(store)
        type(vm, "a medias")
        advanceTimeBy(100)
        assertNull(store.draft("user-me", room))
        vm.close()
        runCurrent()
        assertEquals("a medias", store.draft("user-me", room))
    }

    @Test
    fun closingBeforeRestoreCompletesNeverErasesTheSavedDraft() = runTest {
        val inner = InMemoryChatDraftStore()
        inner.setDraft("user-me", room, "guardado")
        val vm = viewModel(GatedStore(inner, kotlinx.coroutines.CompletableDeferred()))
        // 草稿还没读回，输入框是空的：此时离开不能把“空”当成用户清空而删掉已保存的草稿。
        vm.close()
        advanceUntilIdle()
        assertEquals("guardado", inner.draft("user-me", room))
    }

    @Test
    fun nothingIsWrittenAfterTheSessionEnded() = runTest {
        val store = InMemoryChatDraftStore()
        var online = true
        val vm = viewModel(store, allowed = { online })
        type(vm, "antes de salir")
        online = false
        advanceTimeBy(500)
        runCurrent()
        assertFalse(store.drafts("user-me").isNotEmpty())
        vm.close()
        advanceUntilIdle()
        assertTrue(store.drafts("user-me").isEmpty())
    }

    @Test
    fun accountLogoutClearsOnlyThatAccountsDrafts() = runTest {
        val store = InMemoryChatDraftStore()
        val vm = viewModel(store)
        type(vm, "mío")
        advanceTimeBy(500)
        runCurrent()
        store.setDraft("user-other", room, "ajeno")
        store.clearAccount("user-me")
        assertTrue(store.drafts("user-me").isEmpty())
        assertEquals("ajeno", store.draft("user-other", room))
    }

    @Test
    fun sendingWhileDebounceIsQueuedNeverWritesTheSentTextBack() = runTest {
        val store = InMemoryChatDraftStore()
        val vm = viewModel(store)
        type(vm, "ya enviado")
        advanceTimeBy(100)
        // 防抖已排队、尚未写盘时发送。
        assertNull(store.draft("user-me", room))
        assertTrue(vm.sendDraft())
        Snapshot.sendApplyNotifications()
        runCurrent()
        advanceTimeBy(2_000)
        runCurrent()
        assertNull(store.draft("user-me", room))
    }

    private class FailingSendRepository(private val inner: InMemoryChatRepository = InMemoryChatRepository()) :
        com.redcode.im.androidapp.data.chat.ChatRepository by inner {
        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): com.redcode.im.androidapp.core.model.ChatMessage = error("offline")
    }

    @Test
    fun failedSendRestoresTheTextAndPersistsItAgain() = runTest {
        val store = InMemoryChatDraftStore()
        val vm = ChatDetailViewModel(
            chatRepository = FailingSendRepository(),
            roomId = room,
            currentUserId = "user-me",
            currentUserName = "Me",
            draftStore = store,
            draftDebounceMs = 400,
            draftFlushDispatcher = kotlinx.coroutines.test.UnconfinedTestDispatcher(testScheduler),
        )
        runCurrent()
        type(vm, "no llegó")
        advanceTimeBy(500)
        runCurrent()
        assertEquals("no llegó", store.draft("user-me", room))

        assertTrue(vm.sendDraft())
        Snapshot.sendApplyNotifications()
        runCurrent()
        // 发送失败，文字还回输入框，并重新落盘。
        assertEquals("no llegó", vm.composerState.text.toString())
        advanceTimeBy(500)
        runCurrent()
        assertEquals("no llegó", store.draft("user-me", room))
    }

    @Test
    fun editingAMessageNeverTouchesThePersistedDraft() = runTest {
        val store = InMemoryChatDraftStore()
        val vm = viewModel(store)
        type(vm, "borrador real")
        advanceTimeBy(500)
        runCurrent()
        val mine = com.redcode.im.androidapp.core.model.ChatMessage(
            id = "m1",
            roomId = room,
            senderId = "user-me",
            senderName = "Me",
            text = "mensaje original",
            status = com.redcode.im.androidapp.core.model.MessageStatus.Sent,
            createdAt = java.time.Instant.EPOCH,
        )
        vm.startEditMessage(mine)
        vm.onEditDraftChange("texto editado")
        Snapshot.sendApplyNotifications()
        advanceTimeBy(2_000)
        runCurrent()
        assertEquals("borrador real", store.draft("user-me", room))
        vm.cancelEditMessage()
        advanceTimeBy(2_000)
        runCurrent()
        assertEquals("borrador real", store.draft("user-me", room))
    }

    @Test
    fun lateWriteAfterAccountClearIsDroppedUntilReactivated() = runTest {
        val store = InMemoryChatDraftStore()
        val vm = viewModel(store)
        type(vm, "pendiente")
        store.clearAccount("user-me")
        // 页面此后关闭，补写迟到：存储已对该账号封锁，丢弃。
        vm.close()
        runCurrent()
        assertTrue(store.drafts("user-me").isEmpty())
        // 重新登录后聊天页打开（activate）即可再写。
        store.activate("user-me")
        store.setDraft("user-me", room, "nuevo")
        assertEquals("nuevo", store.draft("user-me", room))
    }
}
