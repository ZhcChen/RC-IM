package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.chat.ChatReadPosition
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import java.time.Instant
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.Job
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.job
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/**
 * 015 FR-020/FR-021/FR-022/FR-023（Android T050～T052）：聊天页视口已读、已读闸门、打开时的阅读位置与跳到第一条未读。
 * 视口目标由界面算出（[com.redcode.im.androidapp.feature.chat.v4.v4ViewportReadTarget]），这里直接喂目标流。
 */
@OptIn(ExperimentalCoroutinesApi::class)
class ChatDetailViewportReadTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val t0 = Instant.parse("2026-12-07T10:00:00Z")

    private fun peer(id: String, seconds: Long) =
        ChatMessage(id, ROOM, "user-peer", "Peer", id, MessageStatus.Sent, t0.plusSeconds(seconds))

    private fun own(id: String, seconds: Long) = peer(id, seconds).copy(senderId = ME, senderName = "Me")

    private class FakeRepo(
        val position: ChatReadPosition?,
        val positionError: Exception? = null,
        initialSummary: ChatSummary,
        val readGate: CompletableDeferred<Unit>? = null,
        val readError: Exception? = null,
        initialMessages: List<ChatMessage> = emptyList(),
    ) : ChatRepository by InMemoryChatRepository() {
        val summaries = MutableStateFlow(listOf(initialSummary))
        val messageFlow = MutableStateFlow(initialMessages)
        val reads = mutableListOf<String>()
        val refreshLimits = mutableListOf<Int>()
        var readJob: Job? = null
        var wholeRoomReads = 0
        var failTimes = 0
        var attempts = 0
        var failTargets: MutableSet<String> = mutableSetOf()

        override val chats: Flow<List<ChatSummary>> = summaries

        override fun messages(roomId: String): Flow<List<ChatMessage>> = messageFlow

        override suspend fun refreshMessages(roomId: String, limit: Int) {
            refreshLimits += limit
        }

        override suspend fun fetchReadPosition(roomId: String): ChatReadPosition? {
            positionError?.let { throw it }
            return position
        }

        override suspend fun markRead(roomId: String) {
            wholeRoomReads += 1
        }

        override suspend fun markReadUpTo(roomId: String, message: ChatMessage) {
            readJob = currentCoroutineContext().job
            readGate?.await()
            readError?.let { throw it }
            attempts += 1
            if (message.id in failTargets || failTimes > 0) {
                if (failTimes > 0) failTimes -= 1
                throw java.io.IOException("flaky")
            }
            reads += message.id
            summaries.value = summaries.value.map { it.copy(unreadCount = (it.unreadCount - 1).coerceAtLeast(0), markedUnread = false) }
        }
    }

    private fun summary(unread: Int, markedUnread: Boolean = false) =
        ChatSummary(ROOM, "Peer", ChatRoomType.Direct, "", unreadCount = unread, markedUnread = markedUnread)

    @Test
    fun viewportRead_reportsOnlyTargetsPastWatermark_andStopsWhileNotObserved() = runTest {
        // 服务端水位在 m-1：打开时取到阅读位置，首屏页按未读数放大。
        val repo = FakeRepo(ChatReadPosition(unreadCount = 3, lastReadAt = t0.plusSeconds(1), lastReadMessageId = "m-1"), initialSummary = summary(3))
        val viewModel = ChatDetailViewModel(repo, ROOM, ME, "Me")
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        advanceUntilIdle()
        assertEquals(listOf(initialMessagePageSize(3)), repo.refreshLimits)
        assertEquals(t0.plusSeconds(1), viewModel.uiState.value.initialReadPosition?.lastReadAt)

        val targets = MutableStateFlow<ChatMessage?>(null)
        var observer = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.observeViewportReads(targets) }
        // 停在历史：视口里是水位之前的旧消息，不上报。
        targets.value = peer("m-0", 0)
        runCurrent()
        targets.value = peer("m-1", 1)
        runCurrent()
        assertEquals(emptyList<String>(), repo.reads)
        // 自己的消息、本地待发、对方操作记录不算视口已读目标。
        targets.value = own("own-9", 9)
        runCurrent()
        targets.value = peer("local-1", 9).copy(status = MessageStatus.Pending)
        runCurrent()
        targets.value = peer("peer-event-1", 9)
        runCurrent()
        assertEquals(emptyList<String>(), repo.reads)

        // 滚到 m-2：越过水位，读到这条为止（不是最新一条）。
        targets.value = peer("m-2", 2)
        runCurrent()
        assertEquals(listOf("m-2"), repo.reads)
        // 节流窗口内连续变化只保留最新一个。
        targets.value = peer("m-3", 3)
        runCurrent()
        targets.value = peer("m-4", 4)
        runCurrent()
        assertEquals(listOf("m-2"), repo.reads)
        advanceTimeBy(VIEWPORT_READ_THROTTLE_MS + 1)
        runCurrent()
        assertEquals(listOf("m-2", "m-4"), repo.reads)
        // 回滚到已读过的位置：水位只前进，不重复上报。
        advanceTimeBy(VIEWPORT_READ_THROTTLE_MS + 1)
        targets.value = peer("m-3", 3)
        runCurrent()
        assertEquals(listOf("m-2", "m-4"), repo.reads)

        // 退到后台（停止收集）：期间视口变化不上报；回到前台只补报当时视口里的那条。
        observer.cancel()
        runCurrent()
        targets.value = peer("m-5", 5)
        runCurrent()
        targets.value = peer("m-6", 6)
        runCurrent()
        assertEquals(listOf("m-2", "m-4"), repo.reads)
        observer = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.observeViewportReads(targets) }
        runCurrent()
        assertEquals(listOf("m-2", "m-4", "m-6"), repo.reads)
        observer.cancel()
        // 从不整会话上报“最新一条”。
        assertEquals(0, repo.wholeRoomReads)
    }

    @Test
    fun viewportRead_failureShowsErrorAndRetriesOnNextTarget_cancellationCancelsRequest() = runTest {
        val failing = FakeRepo(ChatReadPosition(1, null), initialSummary = summary(1), readError = java.io.IOException("read unavailable"))
        val viewModel = ChatDetailViewModel(failing, ROOM, ME, "Me")
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        advanceUntilIdle()
        val targets = MutableStateFlow<ChatMessage?>(peer("m-1", 1))
        val observer = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.observeViewportReads(targets) }
        runCurrent()
        assertEquals("read unavailable", viewModel.uiState.value.errorMessage)
        assertEquals(emptyList<String>(), failing.reads)
        observer.cancel()
        // 失败不推进水位：同一条在下次（回前台重新收集）仍会再报。
        val recovered = FakeRepo(ChatReadPosition(1, null), initialSummary = summary(1))
        val viewModel2 = ChatDetailViewModel(recovered, ROOM, ME, "Me")
        advanceUntilIdle()
        assertEquals(ViewportReadResult.Reported, viewModel2.reportViewportRead(peer("m-1", 1)))
        assertEquals(listOf("m-1"), recovered.reads)

        // 视口已读请求进行中离开前台：请求随收集一起取消。
        val gate = CompletableDeferred<Unit>()
        val slow = FakeRepo(ChatReadPosition(1, null), initialSummary = summary(1), readGate = gate)
        val viewModel3 = ChatDetailViewModel(slow, ROOM, ME, "Me")
        advanceUntilIdle()
        val slowObserver = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel3.observeViewportReads(MutableStateFlow(peer("m-1", 1))) }
        runCurrent()
        assertTrue(slow.readJob != null)
        slowObserver.cancel()
        runCurrent()
        assertTrue(slow.readJob!!.isCancelled)
        assertEquals(emptyList<String>(), slow.reads)
    }

    @Test
    fun viewportRead_retriesSameTargetWithBackoffAndShowsErrorOnce() = runTest {
        // 复核 #3：停在底部时上报失败，网络恢复后无需新目标也会重试；失败也节流，错误只提示一次。
        val repo = FakeRepo(ChatReadPosition(1, null), initialSummary = summary(1))
        repo.failTimes = 2
        val viewModel = ChatDetailViewModel(repo, ROOM, ME, "Me")
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        advanceUntilIdle()
        val observer = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.observeViewportReads(MutableStateFlow(peer("m-1", 1))) }
        runCurrent()
        assertEquals(1, repo.attempts)
        assertEquals("flaky", viewModel.uiState.value.errorMessage)
        viewModel.clearError()
        // 第一次重试：节流 400ms + 退避 1s。
        advanceTimeBy(VIEWPORT_READ_THROTTLE_MS + viewportReadRetryDelayMs(1) - 1)
        runCurrent()
        assertEquals(1, repo.attempts)
        advanceTimeBy(2)
        runCurrent()
        assertEquals(2, repo.attempts)
        // 第二次重试（退避 2s）成功；重试期间不再弹错误。
        advanceTimeBy(VIEWPORT_READ_THROTTLE_MS + viewportReadRetryDelayMs(2) + 1)
        runCurrent()
        assertEquals(3, repo.attempts)
        assertEquals(listOf("m-1"), repo.reads)
        assertNull(viewModel.uiState.value.errorMessage)
        assertEquals(30_000L, viewportReadRetryDelayMs(20))
        observer.cancel()
    }

    @Test
    fun viewportRead_markedUnreadChatReportsEvenAtWatermark() = runTest {
        // 手动“标为未读”的会话：水位已在最新，但打开看到消息仍需上报一次以清除标记。
        val repo = FakeRepo(ChatReadPosition(0, t0.plusSeconds(5), "m-5"), initialSummary = summary(0, markedUnread = true))
        val viewModel = ChatDetailViewModel(repo, ROOM, ME, "Me")
        advanceUntilIdle()
        assertEquals(ViewportReadResult.Reported, viewModel.reportViewportRead(peer("m-5", 5)))
        assertEquals(listOf("m-5"), repo.reads)
        // 标记清除后同一位置不再重复上报。
        advanceUntilIdle()
        assertEquals(ViewportReadResult.Skipped, viewModel.reportViewportRead(peer("m-5", 5)))
    }

    @Test
    fun initialReadPosition_fallsBackToLocalUnreadWithoutWatermarkWhenFetchFails() = runTest {
        val repo = FakeRepo(null, positionError = java.io.IOException("offline"), initialSummary = summary(250))
        val viewModel = ChatDetailViewModel(repo, ROOM, ME, "Me")
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        advanceUntilIdle()
        val position = viewModel.uiState.value.initialReadPosition
        assertEquals(250, position?.unreadCount)
        assertNull(position?.lastReadAt)
        assertEquals(true, position?.fromFallback)
        assertEquals(false, viewModel.uiState.value.isInitialMessagesLoading)
        // 首屏页至多 200（服务端单页上限），至少 100。
        assertEquals(listOf(200), repo.refreshLimits)
        assertEquals(100, initialMessagePageSize(0))
        assertEquals(100, initialMessagePageSize(50))
        assertEquals(120, initialMessagePageSize(100))
    }

    @Test
    fun mentionAtOpen_filteredWhenUnreadZeroOrAtOrBeforeWatermark() = runTest {
        val m1 = peer("m-1", 1).copy(mentionedUserIds = listOf(ME))
        val m2 = peer("m-2", 2).copy(mentionedUserIds = listOf(ME))
        val m3 = peer("m-3", 3).copy(mentionedUserIds = listOf(ME), isDeleted = true)
        val messages = listOf(m1, m2, m3)

        // 纯函数边界覆盖
        assertNull(resolveOpenMentionMessageId("m-2", ChatReadPosition(unreadCount = 0, lastReadAt = t0), messages))
        assertNull(resolveOpenMentionMessageId("m-1", ChatReadPosition(unreadCount = 2, lastReadAt = t0.plusSeconds(1), lastReadMessageId = "m-1"), messages))
        assertNull(resolveOpenMentionMessageId("m-1", ChatReadPosition(unreadCount = 2, lastReadAt = t0.plusSeconds(2)), messages))
        assertNull(resolveOpenMentionMessageId("m-3", ChatReadPosition(unreadCount = 2, lastReadAt = t0.plusSeconds(1)), messages))
        assertEquals("m-2", resolveOpenMentionMessageId("m-2", ChatReadPosition(unreadCount = 2, lastReadAt = t0.plusSeconds(1), lastReadMessageId = "m-1"), messages))
        assertEquals("m-2", resolveOpenMentionMessageId("m-2", ChatReadPosition(unreadCount = 2, lastReadAt = null, fromFallback = true), messages))

        // 端到端：本地摘要残留旧 @，服务端返回 unreadCount == 0 时必须过滤为 null。
        val zeroSummary = summary(unread = 2).copy(roomType = ChatRoomType.Group, unreadMentionCount = 1, firstUnreadMentionMessageId = "m-2")
        val zeroRepo = FakeRepo(ChatReadPosition(unreadCount = 0, lastReadAt = t0.plusSeconds(5), lastReadMessageId = "m-5"), initialSummary = zeroSummary, initialMessages = messages)
        val zeroVm = ChatDetailViewModel(zeroRepo, ROOM, ME, "Me")
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { zeroVm.uiState.collect() }
        advanceUntilIdle()
        assertNull(zeroVm.uiState.value.initialReadPosition?.firstUnreadMentionMessageId)

        // 端到端：服务端仍有未读，但旧 @ 消息早于服务端 lastReadAt 时也过滤为 null。
        val staleRepo = FakeRepo(ChatReadPosition(unreadCount = 2, lastReadAt = t0.plusSeconds(2), lastReadMessageId = "m-2"), initialSummary = zeroSummary, initialMessages = messages)
        val staleVm = ChatDetailViewModel(staleRepo, ROOM, ME, "Me")
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { staleVm.uiState.collect() }
        advanceUntilIdle()
        assertNull(staleVm.uiState.value.initialReadPosition?.firstUnreadMentionMessageId)
    }

    @Test
    fun viewportRead_newTargetCancelsFailingTargetBackoff_andNullStopsRetries() = runTest {
        val repo = FakeRepo(ChatReadPosition(unreadCount = 3, lastReadAt = t0), initialSummary = summary(3))
        repo.failTargets.add("m-1")
        val viewModel = ChatDetailViewModel(repo, ROOM, ME, "Me")
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        advanceUntilIdle()

        val targets = MutableStateFlow<ChatMessage?>(peer("m-1", 1))
        val observer = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.observeViewportReads(targets) }
        runCurrent()
        assertEquals(1, repo.attempts)
        assertTrue(repo.reads.isEmpty())

        // m-1 正处于 1s 退避等待中；用户滚到更新目标 m-4，立即取消 m-1 退避并在节流窗口结束后改报 m-4。
        targets.value = peer("m-4", 4)
        advanceTimeBy(VIEWPORT_READ_THROTTLE_MS - 1)
        runCurrent()
        assertEquals(1, repo.attempts)
        advanceTimeBy(2)
        runCurrent()
        assertEquals(2, repo.attempts)
        assertEquals(listOf("m-4"), repo.reads)

        // m-5 失败后发出 null（滚离他人消息）：不再盲目退避重试不可见的 m-5。
        repo.failTargets.add("m-5")
        advanceTimeBy(VIEWPORT_READ_THROTTLE_MS + 1)
        targets.value = peer("m-5", 5)
        runCurrent()
        assertEquals(3, repo.attempts)
        targets.value = null
        advanceTimeBy(10_000L)
        runCurrent()
        assertEquals(3, repo.attempts)
        observer.cancel()
    }

    @Test
    fun firstUnreadMessageId_followsReportedWatermarkAndLiveUnread() = runTest {
        val repo = FakeRepo(ChatReadPosition(3, t0.plusSeconds(1), "m-1"), initialSummary = summary(3))
        val viewModel = ChatDetailViewModel(repo, ROOM, ME, "Me")
        advanceUntilIdle()
        val messages = listOf(peer("m-1", 1), own("own-2", 2), peer("m-2", 3), peer("m-3", 4), peer("m-4", 5))
        assertEquals("m-2", viewModel.firstUnreadMessageId(messages))
        // 视口读到 m-2 后，第一条未读前进到 m-3。
        viewModel.reportViewportRead(messages[2])
        assertEquals("m-3", viewModel.firstUnreadMessageId(messages))
        // 复核 #5：他端已读到 m-3（unread_count 覆盖为 1），本页水位仍在 m-2：按未读数取较晚的 m-4。
        repo.summaries.value = listOf(summary(1))
        advanceUntilIdle()
        assertEquals("m-4", viewModel.firstUnreadMessageId(messages))
        // 未读清零后没有目标（直接到底部）。
        repo.summaries.value = listOf(summary(0))
        advanceUntilIdle()
        assertNull(viewModel.firstUnreadMessageId(messages))
    }

    private companion object {
        const val ROOM = "room-1"
        const val ME = "user-me"
    }
}
