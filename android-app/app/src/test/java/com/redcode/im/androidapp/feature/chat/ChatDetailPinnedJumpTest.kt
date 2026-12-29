package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.MessageUnavailableException
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ChatDetailPinnedJumpTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    // ── 置顶栏状态 ──

    @Test
    fun pinnedBar_showsLatestServerPinAndCount() =
        runTest {
            val repo = FakePinnedRepository(live = listOf(msg("m1", 1)))
            repo.serverPinned = listOf(msg("p2", 50, pinnedAt = 200), msg("p1", 40, pinnedAt = 100))
            val viewModel = subscribedViewModel(repo)

            val pinned = viewModel.uiState.value.pinnedMessages
            assertEquals(listOf("p2", "p1"), pinned.map { it.id })
            assertEquals(PinnedBarAction.OpenList, pinnedBarAction(pinned.size))
            assertEquals(PinnedBarAction.JumpToMessage, pinnedBarAction(1))
            assertEquals(PinnedBarAction.None, pinnedBarAction(0))
        }

    @Test
    fun pinnedBar_fallsBackToLoadedPinsWhenEndpointUnsupported() =
        runTest {
            val repo =
                FakePinnedRepository(
                    live = listOf(msg("a", 1, pinnedAt = 10), msg("b", 2), msg("c", 3, pinnedAt = 30), msg("d", 4, pinnedAt = 40).copy(isDeleted = true)),
                )
            repo.serverPinned = null
            val viewModel = subscribedViewModel(repo)

            assertEquals(listOf("c", "a"), viewModel.uiState.value.pinnedMessages.map { it.id })
            // 旧服务端 404 之后不再反复请求。
            repo.pinChanges.emit(ROOM)
            advanceUntilIdle()
            assertEquals(1, repo.pinnedFetches)
        }

    @Test
    fun pinnedBar_refreshesOnPinUpdateForThisRoomOnly() =
        runTest {
            val repo = FakePinnedRepository(live = listOf(msg("m1", 1)))
            repo.serverPinned = listOf(msg("p1", 40, pinnedAt = 100))
            val viewModel = subscribedViewModel(repo)
            assertEquals(1, repo.pinnedFetches)

            repo.serverPinned = listOf(msg("p3", 60, pinnedAt = 300), msg("p1", 40, pinnedAt = 100))
            repo.pinChanges.emit("other-room")
            advanceUntilIdle()
            assertEquals(1, repo.pinnedFetches)

            repo.pinChanges.emit(ROOM)
            advanceUntilIdle()
            assertEquals(2, repo.pinnedFetches)
            assertEquals(listOf("p3", "p1"), viewModel.uiState.value.pinnedMessages.map { it.id })
        }

    @Test
    fun pinnedBar_refreshesAfterOwnUnpinAndDropsLocallyDeletedPins() =
        runTest {
            val repo = FakePinnedRepository(live = listOf(msg("p1", 40, pinnedAt = 100)))
            repo.serverPinned = listOf(msg("p2", 50, pinnedAt = 200), msg("p1", 40, pinnedAt = 100))
            val viewModel = subscribedViewModel(repo)
            val target = viewModel.uiState.value.pinnedMessages.first()

            repo.serverPinned = listOf(msg("p1", 40, pinnedAt = 100))
            viewModel.toggleMessagePinned(target)
            advanceUntilIdle()

            assertEquals(listOf("p2" to false), repo.pinActions)
            assertEquals(2, repo.pinnedFetches)
            assertEquals(listOf("p1"), viewModel.uiState.value.pinnedMessages.map { it.id })

            // 缓存中已撤回的置顶即使服务端列表尚未刷新也不展示。
            repo.live.value = listOf(msg("p1", 40, pinnedAt = 100).copy(isDeleted = true))
            advanceUntilIdle()
            assertTrue(viewModel.uiState.value.pinnedMessages.isEmpty())
        }

    // ── 定位 ──

    @Test
    fun jump_toLoadedMessage_scrollsAgainOnEveryTap() =
        runTest {
            val repo = FakePinnedRepository(live = listOf(msg("m1", 1), msg("m2", 2)))
            val viewModel = subscribedViewModel(repo)

            viewModel.jumpToMessage("m1")
            advanceUntilIdle()
            val first = viewModel.uiState.value.highlightRequest
            viewModel.jumpToMessage("m1")
            advanceUntilIdle()

            assertEquals("m1", viewModel.uiState.value.highlightedMessageId)
            assertEquals(first + 1, viewModel.uiState.value.highlightRequest)
            assertTrue(first > 0)
            assertTrue(repo.contextRequests.isEmpty())
            assertFalse(viewModel.uiState.value.isViewingMessageContext)
        }

    @Test
    fun jump_toUnloadedMessage_loadsAroundContextWithoutTouchingCache() =
        runTest {
            val live = listOf(msg("m1", 1_000), msg("m2", 1_001))
            val repo = FakePinnedRepository(live = live)
            repo.context["far"] = (1..41).map { msg(if (it == 21) "far" else "c$it", it.toLong()) }
            val viewModel = subscribedViewModel(repo)

            viewModel.jumpToMessage("far")
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertEquals(listOf("far"), repo.contextRequests)
            assertTrue(state.isViewingMessageContext)
            assertFalse(state.isContextJoinedLive)
            assertEquals("far", state.highlightedMessageId)
            assertTrue(state.messages.any { it.id == "far" })
            assertTrue(state.messages.none { it.id == "m1" })
            assertTrue(state.hasOlderMessages)
            assertTrue(state.hasNewerContextMessages)
            assertTrue(state.timelineSourceKey.startsWith("context-"))
            // 缓存（仓库消息流）保持原样。
            assertEquals(live, repo.live.value)

            // 再次点击同一条：已在窗口中，不重复请求，但仍触发滚动。
            val request = state.highlightRequest
            viewModel.jumpToMessage("far")
            advanceUntilIdle()
            assertEquals(1, repo.contextRequests.size)
            assertEquals(request + 1, viewModel.uiState.value.highlightRequest)

            // 回到最新：时间线换回缓存并请求滚到底部。
            val scrollRequest = viewModel.uiState.value.scrollToLatestRequest
            viewModel.returnToLatestMessages()
            advanceUntilIdle()
            assertFalse(viewModel.uiState.value.isViewingMessageContext)
            assertEquals(live.map { it.id }, viewModel.uiState.value.messages.map { it.id })
            assertEquals("live", viewModel.uiState.value.timelineSourceKey)
            assertEquals(scrollRequest + 1, viewModel.uiState.value.scrollToLatestRequest)
        }

    @Test
    fun jump_fromContextToLoadedMessage_leavesContext() =
        runTest {
            val repo = FakePinnedRepository(live = listOf(msg("m1", 1_000)))
            repo.context["far"] = listOf(msg("far", 1))
            val viewModel = subscribedViewModel(repo)
            viewModel.jumpToMessage("far")
            advanceUntilIdle()
            assertTrue(viewModel.uiState.value.isViewingMessageContext)

            viewModel.jumpToMessage("m1")
            advanceUntilIdle()

            assertFalse(viewModel.uiState.value.isViewingMessageContext)
            assertEquals("m1", viewModel.uiState.value.highlightedMessageId)
        }

    @Test
    fun jump_unavailableMessageShowsLocalizedErrorAndRefreshesPins() =
        runTest {
            val repo = FakePinnedRepository(live = listOf(msg("m1", 1)))
            repo.serverPinned = listOf(msg("gone", 0, pinnedAt = 1))
            val viewModel = subscribedViewModel(repo)

            viewModel.jumpToMessage("gone")
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertEquals(AppText.string(R.string.pinned_message_unavailable), state.errorMessage)
            assertEquals("该消息已不存在或无法查看", state.errorMessage)
            assertFalse(state.isViewingMessageContext)
            assertFalse(state.isJumpingToMessage)
            assertEquals(2, repo.pinnedFetches)
        }

    @Test
    fun jump_networkFailureShowsRetryMessage() =
        runTest {
            val repo = FakePinnedRepository(live = listOf(msg("m1", 1)))
            repo.contextFailure = IllegalStateException("")
            val viewModel = subscribedViewModel(repo)

            viewModel.jumpToMessage("x")
            advanceUntilIdle()

            assertEquals(AppText.string(R.string.pinned_message_jump_failed), viewModel.uiState.value.errorMessage)
            assertFalse(viewModel.uiState.value.isViewingMessageContext)
        }

    @Test
    fun context_pagesOlderAndJoinsLiveWhenNewerPageOverlaps() =
        runTest {
            val live = listOf(msg("l1", 1_000), msg("l2", 1_001))
            val repo = FakePinnedRepository(live = live)
            repo.context["far"] = (1..40).map { msg(if (it == 21) "far" else "c$it", it.toLong() + 100) }
            repo.olderPage = (1..30).map { msg("o$it", it.toLong()) }
            repo.newerPage = (151..179).map { msg("n$it", it.toLong()) } + msg("l1", 1_000)
            val viewModel = subscribedViewModel(repo)
            viewModel.jumpToMessage("far")
            advanceUntilIdle()

            viewModel.loadOlderMessages()
            advanceUntilIdle()
            assertEquals("c1", repo.detachedRequests.first().first)
            assertEquals("o1", viewModel.uiState.value.messages.first().id)
            assertTrue(viewModel.uiState.value.hasOlderMessages)

            viewModel.loadNewerContextMessages()
            advanceUntilIdle()
            val state = viewModel.uiState.value
            assertEquals("c40", repo.detachedRequests.last().second)
            assertFalse(state.hasNewerContextMessages)
            // 已接上最新消息：界面按普通的“是否在底部”显示回到底部按钮。
            assertTrue(state.isContextJoinedLive)
            // 与缓存重叠后时间线 = 窗口 ∪ 缓存，按时间排序且去重。
            assertEquals(listOf("l1", "l2"), state.messages.takeLast(2).map { it.id })
            assertEquals(state.messages.size, state.messages.distinctBy { it.id }.size)
            assertEquals(live, repo.live.value)
        }

    @Test
    fun sendingWhileViewingContextReturnsToLatest() =
        runTest {
            val repo = FakePinnedRepository(live = listOf(msg("m1", 1_000)))
            repo.context["far"] = listOf(msg("far", 1))
            val viewModel = subscribedViewModel(repo)
            viewModel.jumpToMessage("far")
            advanceUntilIdle()

            viewModel.onDraftChange("hola")
            viewModel.sendDraft()
            advanceUntilIdle()

            assertFalse(viewModel.uiState.value.isViewingMessageContext)
        }

    // ── 纯函数 ──

    @Test
    fun mergeContextTimeline_prefersCachedVersionAndOnlyMergesWhenJoined() {
        val window =
            MessageContextWindow(
                id = 1, anchorId = "a", messages = listOf(msg("a", 1), msg("b", 2)),
                hasOlder = false, hasNewer = true, joinedLive = false,
            )
        val live = listOf(msg("b", 2).copy(text = "editado"), msg("z", 9))
        assertEquals(listOf("a", "b"), mergeContextTimeline(window, live).map { it.id })
        assertEquals("editado", mergeContextTimeline(window, live)[1].text)
        assertEquals(listOf("a", "b", "z"), mergeContextTimeline(window.copy(joinedLive = true), live).map { it.id })
    }

    @Test
    fun resolvePinnedMessages_keepsServerOrderAndCachedContent() {
        val server = listOf(msg("p2", 2, pinnedAt = 20), msg("p1", 1, pinnedAt = 10))
        val live = listOf(msg("p1", 1).copy(text = "contenido completo editado"))
        val resolved = resolvePinnedMessages(server, live)
        assertEquals(listOf("p2", "p1"), resolved.map { it.id })
        assertEquals("contenido completo editado", resolved[1].text)
        assertTrue(resolved[1].isPinned)
    }

    @Test
    fun pinnedPresentation_fullTextAndAttachmentLabels() {
        val longText = "Primera línea\n" + "texto ".repeat(80).trim()
        val message =
            msg("f", 1).copy(
                text = longText,
                parts =
                    listOf(
                        MessagePart(position = 1, type = MessagePartType.File, attachment = MessageAttachment(key = "k/informe.pdf", name = "informe.pdf")),
                        MessagePart(position = 2, type = MessagePartType.Image, attachment = MessageAttachment(key = "k/a.jpg")),
                    ),
            )
        assertEquals(longText, pinnedMessageBody(message))
        assertEquals(
            listOf("${AppText.string(R.string.g3_preview_file)} informe.pdf", AppText.string(R.string.g3_preview_image)),
            pinnedAttachmentLabels(message),
        )
        val imageOnly = msg("i", 1).copy(text = "[图片]", parts = listOf(MessagePart(position = 0, type = MessagePartType.Image, attachment = MessageAttachment(key = "k/b.jpg"))))
        assertEquals("", pinnedMessageBody(imageOnly))
        assertEquals(AppText.string(R.string.g3_preview_image), pinnedBarPreview(imageOnly))
    }

    private fun TestScope.subscribedViewModel(repo: FakePinnedRepository): ChatDetailViewModel {
        val viewModel = ChatDetailViewModel(chatRepository = repo, roomId = ROOM, currentUserId = "me", currentUserName = "Me")
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        advanceUntilIdle()
        return viewModel
    }

    private class FakePinnedRepository(live: List<ChatMessage>) : ChatRepository {
        val live = MutableStateFlow(live)
        val pinChanges = MutableSharedFlow<String>(extraBufferCapacity = 8)
        var serverPinned: List<ChatMessage>? = emptyList()
        var pinnedFetches = 0
        val context = mutableMapOf<String, List<ChatMessage>>()
        var contextFailure: Exception? = null
        val contextRequests = mutableListOf<String>()
        var olderPage: List<ChatMessage> = emptyList()
        var newerPage: List<ChatMessage> = emptyList()
        val detachedRequests = mutableListOf<Pair<String?, String?>>()
        val pinActions = mutableListOf<Pair<String, Boolean>>()

        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = live

        override val pinnedMessageChanges: Flow<String> = pinChanges

        override suspend fun fetchPinnedMessages(roomId: String): List<ChatMessage>? {
            pinnedFetches += 1
            return serverPinned
        }

        override suspend fun fetchMessageContext(roomId: String, messageId: String, limit: Int): List<ChatMessage> {
            contextRequests += messageId
            contextFailure?.let { throw it }
            return context[messageId] ?: throw MessageUnavailableException(messageId)
        }

        override suspend fun fetchMessagesDetached(roomId: String, beforeId: String?, sinceId: String?, limit: Int): List<ChatMessage> {
            detachedRequests += beforeId to sinceId
            return if (beforeId != null) olderPage else newerPage
        }

        override suspend fun setMessagePinned(roomId: String, messageId: String, pinned: Boolean): ChatMessage? {
            pinActions += messageId to pinned
            return null
        }

        override suspend fun sendText(roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?): ChatMessage {
            val sent = ChatMessage(id = "sent-${live.value.size}", roomId = roomId, senderId = senderId, senderName = senderName, text = text, status = MessageStatus.Sent, createdAt = Instant.now())
            live.value = live.value + sent
            return sent
        }

        override suspend fun markRead(roomId: String) = Unit
    }

    private companion object {
        const val ROOM = "room-1"

        fun msg(id: String, seconds: Long, pinnedAt: Long? = null): ChatMessage =
            ChatMessage(
                id = id,
                roomId = ROOM,
                senderId = "u1",
                senderName = "Alice",
                text = "texto $id",
                status = MessageStatus.Sent,
                createdAt = Instant.ofEpochSecond(seconds),
                isPinned = pinnedAt != null,
                pinnedAt = pinnedAt?.let(Instant::ofEpochSecond),
            )
    }
}
