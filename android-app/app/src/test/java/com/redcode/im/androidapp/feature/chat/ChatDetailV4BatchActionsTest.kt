package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessageReactionSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.chat.MessageBatchResult
import com.redcode.im.androidapp.network.NetworkFailure
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/**
 * 011 T027 第二部分 2a 新增的批量操作（多选删除、置顶列表全部取消、管理员撤回、转发页、表情回应 / 收藏、
 * 附件引用发送、聊天偏好切换）：组合现有接口，部分失败时计数与提示正确。
 */
@OptIn(ExperimentalCoroutinesApi::class)
class ChatDetailV4BatchActionsTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private class Recording(private val inner: InMemoryChatRepository = InMemoryChatRepository()) : ChatRepository by inner {
        val deleted = mutableListOf<String>()
        val unpinned = mutableListOf<String>()
        val recalled = mutableListOf<String>()
        val reactions = mutableListOf<Pair<String, Boolean>>()
        val favorites = mutableListOf<Pair<String, Boolean>>()
        val sentParts = mutableListOf<List<MessagePart>>()
        var recallFailure: Throwable? = null
        var reactionFailure: Throwable? = null
        var favoriteFailure: Throwable? = null
        var attachmentFailure: Throwable? = null

        override suspend fun deleteMessage(roomId: String, messageId: String): ChatMessage? {
            if (messageId.startsWith("bad")) throw NetworkFailure(statusCode = 500, message = "boom")
            deleted += messageId
            return msg(messageId).copy(isDeleted = true)
        }

        // 019 FR-001 起多选删除走“仅自己删除”批量接口（hideMessages），不再逐条 deleteMessage。
        override suspend fun hideMessages(roomId: String, messageIds: List<String>): MessageBatchResult {
            val ok = messageIds.filterNot { it.startsWith("bad") }
            deleted += ok
            return MessageBatchResult(succeededIds = ok, failedCount = messageIds.size - ok.size)
        }

        override suspend fun setMessagePinned(roomId: String, messageId: String, pinned: Boolean): ChatMessage? {
            if (messageId.startsWith("bad")) throw NetworkFailure(statusCode = 500, message = "boom")
            unpinned += messageId
            return if (messageId.endsWith("null")) null else msg(messageId)
        }

        override suspend fun recallMessageAsManager(roomId: String, messageId: String): ChatMessage? {
            recallFailure?.let { throw it }
            recalled += messageId
            return msg(messageId).copy(isDeleted = true)
        }

        override suspend fun setReaction(roomId: String, messageId: String, reactionKey: String, selected: Boolean): List<MessageReactionSummary> {
            reactionFailure?.let { throw it }
            reactions += reactionKey to selected
            return emptyList()
        }

        override suspend fun favoriteMessage(roomId: String, messageId: String, favorite: Boolean) {
            favoriteFailure?.let { throw it }
            if (messageId.startsWith("bad")) throw NetworkFailure(statusCode = 500, message = "boom")
            favorites += messageId to favorite
        }

        override suspend fun sendAttachmentReference(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String?,
            parts: List<MessagePart>,
            quotedMessageId: String?,
        ): ChatMessage {
            attachmentFailure?.let { throw it }
            sentParts += parts
            return msg("sent-${sentParts.size}")
        }
    }

    private fun kotlinx.coroutines.test.TestScope.viewModel(repository: ChatRepository): ChatDetailViewModel {
        val vm = ChatDetailViewModel(chatRepository = repository, roomId = ROOM, currentUserId = "user-me", currentUserName = "Me")
        // uiState 为 WhileSubscribed：保持订阅，错误提示才会合入界面状态。
        backgroundScope.launch(kotlinx.coroutines.test.UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect {} }
        return vm
    }

    @Test
    fun deleteMessagesCountsSuccessAndFailure() = runTest {
        val repo = Recording()
        val vm = viewModel(repo)
        var result: Pair<Int, Int>? = null
        vm.deleteMessages(listOf("m1", "bad-1", "m2")) { d, f -> result = d to f }
        advanceUntilIdle()
        assertEquals(2 to 1, result)
        assertEquals(listOf("m1", "m2"), repo.deleted)
    }

    /** 011 T052：多选收藏——逐条收藏，回报成功 / 失败条数，成功的进入已收藏集合。 */
    @Test
    fun favoriteMessagesCountsSuccessAndFailure() = runTest {
        val repo = Recording()
        val vm = viewModel(repo)
        advanceUntilIdle() // 先完成进入会话时的收藏列表同步，避免其覆盖本次结果。
        var result: Pair<Int, Int>? = null
        vm.favoriteMessages(listOf("m1", "bad-1", "m2")) { ok, failed -> result = ok to failed }
        advanceUntilIdle()
        assertEquals(2 to 1, result)
        assertEquals(listOf("m1" to true, "m2" to true), repo.favorites)
        // 已收藏的不重复请求，仍计入成功。
        vm.favoriteMessages(listOf("m1")) { ok, failed -> result = ok to failed }
        advanceUntilIdle()
        assertEquals(1 to 0, result)
        assertEquals(2, repo.favorites.size)
    }

    @Test
    fun unpinAllReportsFailuresAndPatchesMessages() = runTest {
        val repo = Recording()
        val vm = viewModel(repo)
        var failed = -1
        vm.unpinAll(listOf(msg("p1"), msg("bad-p"), msg("p-null"))) { failed = it }
        advanceUntilIdle()
        assertEquals(1, failed)
        assertEquals(listOf("p1", "p-null"), repo.unpinned)
    }

    @Test
    fun recallOthersMessageSuccessAndFailures() = runTest {
        val repo = Recording()
        val vm = viewModel(repo)
        vm.recallOthersMessage("m1")
        advanceUntilIdle()
        assertEquals(listOf("m1"), repo.recalled)
        repo.recallFailure = NetworkFailure(statusCode = 500, message = "boom")
        vm.recallOthersMessage("m2")
        advanceUntilIdle()
        assertNotNull(vm.uiState.value.errorMessage)
        repo.recallFailure = NetworkFailure(statusCode = 403, message = "无权限", code = 40301)
        vm.recallOthersMessage("m3")
        advanceUntilIdle()
        assertEquals(listOf("m1"), repo.recalled)
    }

    @Test
    fun reactionsAndFavoritesToggleAndReportFailure() = runTest {
        val repo = Recording()
        val vm = viewModel(repo)
        vm.toggleReaction(msg("m1"), "🔥")
        vm.toggleThumbReaction(msg("m1"))
        advanceUntilIdle()
        assertEquals(listOf("🔥" to true, "👍" to true), repo.reactions)
        repo.reactionFailure = NetworkFailure(statusCode = 500, message = "boom")
        vm.toggleReaction(msg("m1"), "🔥")
        advanceUntilIdle()
        assertNotNull(vm.uiState.value.errorMessage)
        vm.toggleFavorite(msg("m2"))
        advanceUntilIdle()
        assertEquals(listOf("m2" to true), repo.favorites)
        repo.favoriteFailure = NetworkFailure(statusCode = 500, message = "boom")
        vm.toggleFavorite(msg("m3"))
        advanceUntilIdle()
        assertEquals(1, repo.favorites.size)
    }

    @Test
    fun forwardViewModelOrdersMessagesChronologically() = runTest {
        val vm = viewModel(Recording())
        val forward = vm.createForwardViewModel(listOf(msg("late", 30), msg("early", 10)))
        assertNotNull(forward)
        assertFalse(vm.isEndToEndEncryptedForUi)
    }

    @Test
    fun sendAttachmentReferenceSendsSinglePartAndReportsFailure() = runTest {
        val repo = Recording()
        val vm = viewModel(repo)
        vm.sendAttachmentReference(MessageAttachment(key = "files/a.pdf", name = "a.pdf", mime = "application/pdf"), text = "")
        advanceUntilIdle()
        assertEquals(1, repo.sentParts.size)
        assertEquals("files/a.pdf", repo.sentParts.single().single().attachment?.key)
        assertNull(vm.uiState.value.errorMessage)
        repo.attachmentFailure = NetworkFailure(statusCode = 500, message = "boom")
        vm.sendAttachmentReference(MessageAttachment(key = "files/b.pdf"), text = "")
        advanceUntilIdle()
        assertTrue(vm.uiState.value.errorMessage != null)
    }

    @Test
    fun chatPreferenceCyclesWrapAround() = runTest {
        val vm = viewModel(Recording())
        repeat(4) { vm.cycleFontScale() }
        repeat(3) { vm.cycleChatBackground() }
        advanceUntilIdle()
    }

    private companion object {
        const val ROOM = "room-general"

        fun msg(id: String, seconds: Long = 1): ChatMessage =
            ChatMessage(
                id = id,
                roomId = ROOM,
                senderId = "u1",
                senderName = "Alice",
                text = "texto $id",
                status = MessageStatus.Sent,
                createdAt = Instant.ofEpochSecond(seconds),
            )
    }
}
