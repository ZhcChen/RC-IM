package com.redcode.im.androidapp.persistence

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.BackendChatMessageSerializer
import com.redcode.im.androidapp.data.chat.BackendSyncPage
import com.redcode.im.androidapp.data.chat.RoomSeq
import com.redcode.im.androidapp.e2ee.E2eeIncomingMessageException
import com.redcode.im.androidapp.e2ee.E2eeMessageSource
import com.redcode.im.androidapp.e2ee.IncomingChatMessageResolver
import java.time.Instant
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

/**
 * 017 T018 复核修复：解不出的消息不能当成已同步；同一位置失败计数退避；放弃后降级并记缺口；上滑回填替换占位；
 * 补拉统一走调度器；登出后在途补拉的结果被丢弃。
 */
@OptIn(ExperimentalCoroutinesApi::class)
class RoomSeqDegradeRepositoryTest {
    private val roomId = "room-1"
    private val json = Json { ignoreUnknownKeys = true }

    /** 可编程的解析器：[failing] 里的消息 id 抛 [failure]，其余照常转换。 */
    private class ScriptedResolver : IncomingChatMessageResolver {
        val failing = mutableSetOf<String>()
        var failure: () -> Exception = { E2eeIncomingMessageException("session not ready") }
        val resolveCalls = mutableListOf<String>()
        val cachedSeen = mutableMapOf<String, ChatMessage?>()

        override suspend fun resolve(message: BackendChatMessage, source: E2eeMessageSource, cachedMessage: ChatMessage?): ChatMessage {
            resolveCalls += message.id
            cachedSeen[message.id] = cachedMessage
            if (message.id in failing) throw failure()
            return message.toDomain()
        }
    }

    private inner class Env(val scope: TestScope) {
        val dao = FakeChatDao()
        val local = RoomChatRepository(dao, maxMessagesPerRoom = 1000)
        val remote = FakeChatRemoteDataSource()
        val resolver = ScriptedResolver()
        var nowMs = 0L
        var useVirtualTime = false
        val session =
            MutableStateFlow<AuthSession?>(
                AuthSession(
                    user = AuthUser(id = "user-me", accountName = "me", displayName = "Me"),
                    tokens = TokenPair(accessToken = "access-token", refreshToken = "refresh-token"),
                ),
            )
        val repo =
            CachedRemoteChatRepository(
                remote,
                session,
                local,
                incomingResolver = resolver,
                seqScope = scope.backgroundScope,
                seqClockMs = { nowMs + if (useVirtualTime) scope.testScheduler.currentTime else 0L },
            )
        var latest = 0L
        val dropped = mutableSetOf<Long>() // HTTP 解码失败被丢弃的序号
        var droppedSeqUnknown = false

        fun message(seq: Long): BackendChatMessage {
            val base =
                BackendChatMessage(
                    id = "m$seq",
                    roomId = roomId,
                    senderId = "user-1",
                    senderNickname = "Alice",
                    content = "m$seq",
                    createdAt = Instant.ofEpochMilli(seq * 1_000).toString(),
                    roomSeq = seq,
                )
            return base.copy(rawJson = json.encodeToString(BackendChatMessageSerializer, base))
        }

        fun page(after: Long, limit: Int, cap: Long = Long.MAX_VALUE): BackendSyncPage {
            val scanned = ((after + 1)..minOf(latest, after + limit, cap)).toList()
            val through = scanned.lastOrNull() ?: after
            val drops = scanned.filter { it in dropped }
            return BackendSyncPage(
                messages = scanned.filter { it !in dropped }.map(::message),
                throughSeq = through,
                latestSeq = latest,
                hasMore = through < latest,
                droppedCount = drops.size,
                droppedMinSeq = if (droppedSeqUnknown) null else drops.minOrNull(),
            )
        }

        init {
            remote.syncHandler = { _, after, limit -> page(after, limit) }
            kotlinx.coroutines.runBlocking { local.activateRoom(roomId) }
        }

        /** 服务端有 [n] 条，本地已打开房间（synced_seq = n）。 */
        suspend fun open(n: Long) {
            latest = n
            remote.latestPage = (1..n).toList().takeLast(100).reversed().map(::message)
            repo.refreshMessages(roomId, limit = 100)
        }

        suspend fun ids() = local.messages(roomId).first().map { it.id }

        suspend fun state() = local.syncState(roomId)

        suspend fun row(id: String) = local.messages(roomId).first().firstOrNull { it.id == id }
    }

    private fun TestScope.env() = Env(this)

    private suspend fun Env.catchUpExpectingFailure() {
        try {
            repo.catchUpRoom(roomId)
            fail("应因解不出的消息而失败")
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
        }
    }

    // region H1：解码失败 / 解析返回失败时序号不越过

    @Test
    fun decodeFailure_doesNotAdvancePastDroppedSeq() = runTest {
        val env = env()
        env.open(3)
        env.latest = 8
        env.dropped += 5
        env.catchUpExpectingFailure()
        assertEquals("只推进到被丢那条之前", 4L, env.state()?.syncedSeq)
        assertTrue(env.ids().containsAll(listOf("m4", "m6", "m7", "m8")))
        assertFalse(env.ids().contains("m5"))
        assertNull(env.state()?.gapTo)
    }

    @Test
    fun decodeFailureWithUnreadableSeq_doesNotAdvanceAtAll() = runTest {
        val env = env()
        env.open(3)
        env.latest = 8
        env.dropped += 5
        env.droppedSeqUnknown = true
        env.catchUpExpectingFailure()
        assertEquals("序号读不出时一步也不推进", 3L, env.state()?.syncedSeq)
    }

    @Test
    fun resolverFailureNonE2ee_isTreatedAsDroppedAndDoesNotAdvancePast() = runTest {
        val env = env()
        env.open(3)
        env.latest = 6
        env.resolver.failing += "m5"
        env.resolver.failure = { IllegalStateException("bad content") }
        env.catchUpExpectingFailure()
        assertEquals(4L, env.state()?.syncedSeq)
        assertFalse(env.ids().contains("m5"))
    }

    @Test
    fun persistentDecodeFailure_givesUpAfterRetriesAndAge_recordsGapAndSteps() = runTest {
        val env = env()
        env.open(3)
        env.latest = 6
        env.dropped += 5
        // 次数到了但首次失败不足 60 秒：仍不越过。
        repeat(RoomSeq.MAX_AUTOMATIC_RETRIES + 2) {
            env.nowMs += 1_000
            env.catchUpExpectingFailure()
        }
        assertEquals(4L, env.state()?.syncedSeq)
        assertNull(env.state()?.gapTo)
        // 超过 60 秒后下一次放弃：越过，记缺口，没有占位（解码类没有可用内容）。
        env.nowMs += RoomSeq.DEGRADE_AFTER_MS
        env.repo.catchUpRoom(roomId)
        assertEquals(6L, env.state()?.syncedSeq)
        assertEquals(6L, env.state()?.gapTo)
        assertFalse(env.ids().contains("m5"))
    }

    // endregion

    // region M2：E2EE 持续解密失败

    @Test
    fun e2eeFailure_retriesThenDegradesToPlaceholderAndRecordsGap() = runTest {
        val env = env()
        env.open(3)
        env.latest = 6
        env.resolver.failing += "m5"
        env.catchUpExpectingFailure()
        assertEquals("解不出的不当成已同步", 4L, env.state()?.syncedSeq)
        repeat(RoomSeq.MAX_AUTOMATIC_RETRIES - 1) { // 共 4 次失败（第 4 次已 60 秒）；第 5 次才超过上限
            env.nowMs += 20_000
            env.catchUpExpectingFailure()
        }
        // 第 5 次：次数超过 4，且首次失败已过 60 秒，放弃。
        env.nowMs += 20_000
        env.repo.catchUpRoom(roomId)
        assertEquals(6L, env.state()?.syncedSeq)
        assertEquals(5L, env.state()?.gapTo)
        val placeholder = env.row("m5")!!
        assertEquals(RoomSeq.UNDECRYPTED_MESSAGE_TYPE, placeholder.messageType)
        assertEquals(5L, placeholder.roomSeq)
        assertTrue("其余消息照常", env.ids().containsAll(listOf("m4", "m6")))
    }

    @Test
    fun e2eeFailure_overFiveAttemptsButUnder60s_doesNotDegrade() = runTest {
        val env = env()
        env.open(3)
        env.latest = 5
        env.resolver.failing += "m5"
        repeat(10) {
            env.nowMs += 1_000
            env.catchUpExpectingFailure()
        }
        assertEquals(4L, env.state()?.syncedSeq)
        assertNull(env.row("m5"))
    }

    @Test
    fun networkErrors_areNotCounted_onlyBackOff() = runTest {
        val env = env()
        env.open(3)
        env.latest = 5
        env.resolver.failing += "m5"
        env.resolver.failure = { E2eeIncomingMessageException("decrypt call failed", java.net.SocketTimeoutException("timeout")) }
        repeat(10) {
            env.nowMs += 30_000
            env.catchUpExpectingFailure()
        }
        // 传输类失败不计数：换成一次真正的 E2EE 失败，计数从 1 开始，不会立刻放弃。
        env.resolver.failure = { E2eeIncomingMessageException("session not ready") }
        env.nowMs += 30_000
        env.catchUpExpectingFailure()
        assertEquals(4L, env.state()?.syncedSeq)
        assertNull(env.row("m5"))
        // 具体的网络异常（DNS 失败）同样只退避；5xx / 429 的 NetworkFailure 也是。
        env.resolver.failure = { java.net.UnknownHostException("dns") }
        repeat(10) {
            env.nowMs += 30_000
            env.catchUpExpectingFailure()
        }
        assertEquals(4L, env.state()?.syncedSeq)
        assertNull(env.row("m5"))
    }

    @Test
    fun placeholderGap_scrollBackReResolvesPlaceholderAndClearsGap() = runTest {
        val env = env()
        env.open(3)
        env.latest = 6
        env.resolver.failing += "m5"
        env.catchUpExpectingFailure()
        repeat(RoomSeq.MAX_AUTOMATIC_RETRIES - 1) { // 共 4 次失败（第 4 次已 60 秒）；第 5 次才超过上限
            env.nowMs += 20_000
            env.catchUpExpectingFailure()
        }
        env.nowMs += 20_000
        env.repo.catchUpRoom(roomId)
        assertEquals(5L, env.state()?.gapTo)
        assertEquals(RoomSeq.UNDECRYPTED_MESSAGE_TYPE, env.row("m5")?.messageType)

        // 会话恢复：上滑回填先重新解析占位，成功就替换写库，缺口随之清除。
        env.resolver.failing.clear()
        assertTrue(env.repo.loadOlderMessages(roomId, 50))
        val replaced = env.row("m5")!!
        assertNull(replaced.messageType)
        assertEquals("m5", replaced.text)
        assertNull("区间内没有缺号也没有占位", env.state()?.gapTo)
    }

    @Test
    fun placeholderGap_stillUnresolvable_isNotStuckForever() = runTest {
        val env = env()
        env.open(3)
        env.latest = 6
        env.resolver.failing += "m5"
        env.catchUpExpectingFailure()
        repeat(RoomSeq.MAX_AUTOMATIC_RETRIES - 1) { // 共 4 次失败（第 4 次已 60 秒）；第 5 次才超过上限
            env.nowMs += 20_000
            env.catchUpExpectingFailure()
        }
        env.nowMs += 20_000
        env.repo.catchUpRoom(roomId)
        // 仍然解不出：确认无法恢复后不再卡住缺口，占位保留。
        env.repo.loadOlderMessages(roomId, 50)
        assertEquals(RoomSeq.UNDECRYPTED_MESSAGE_TYPE, env.row("m5")?.messageType)
        assertNull(env.state()?.gapTo)
    }

    // endregion

    // region L2：回填 through 不覆盖缺口边界

    private suspend fun Env.seedGap(gapTo: Long) {
        open(3)
        latest = gapTo + 5
        local.withRoomWriteLock(roomId) { local.setGapLocked(roomId, gapTo) }
    }

    @Test
    fun fillGap_throughBelowGapTo_keepsFetchingByThroughInsteadOfLeavingHole() = runTest {
        val env = env()
        env.seedGap(5)
        env.remote.syncCalls.clear()
        // 服务端一页只给到 3（through < gapTo）。
        env.remote.syncHandler = { _, after, limit -> env.page(after, limit, cap = if (after < 3) 3 else Long.MAX_VALUE) }
        assertTrue(env.repo.loadOlderMessages(roomId, 50))
        assertEquals(listOf(0L, 3L), env.remote.syncCalls.toList())
        assertNull(env.state()?.gapTo)
        assertTrue(env.ids().containsAll(listOf("m1", "m2", "m3", "m4", "m5")))
    }

    @Test
    fun fillGap_noProgress_keepsGapUnchanged() = runTest {
        val env = env()
        env.seedGap(5)
        env.remote.syncCalls.clear()
        env.remote.syncHandler = { _, after, _ -> BackendSyncPage(emptyList(), throughSeq = after, latestSeq = env.latest, hasMore = true) }
        assertFalse("无进展返回 false，上层不再反复触发", env.repo.loadOlderMessages(roomId, 50))
        assertEquals("无进展只试一次，不空转", 1, env.remote.syncCalls.size)
        assertEquals(5L, env.state()?.gapTo)
    }

    // endregion

    // region L3 / L4 / M1

    @Test
    fun catchUp_pageLimitReached_isRescheduledAndEventuallyCatchesUp() = runTest {
        val env = env()
        env.open(3)
        // 落后 400 条（未超积压阈值 500），服务端每页只给 1 条：一轮 20 页追不完，必须由调度器再来几轮。
        env.latest = 403
        env.remote.syncHandler = { _, after, _ -> env.page(after, 1) }
        val scheduled = launchRequest(env)
        advanceTimeBy(60_000)
        runCurrent()
        scheduled.join()
        assertTrue("页数用尽后调度器至少再来过一轮", env.remote.syncCalls.size > RoomSeq.MAX_CATCH_UP_PAGES)
        assertEquals(403L, env.state()?.syncedSeq)
    }

    private fun TestScope.launchRequest(env: Env) = launch { env.repo.recoverRecentMessages(roomId) }

    @Test
    fun firstRefresh_withHigherLocalSeqRows_schedulesCatchUp() = runTest {
        val env = env()
        // 本地先有一条序号 9 的乱序行（旧缓存房间没有状态，不触发检测）。
        env.local.applyIncomingMessage(env.message(9).toDomain(), "user-me")
        env.latest = 5
        env.remote.latestPage = (1L..5L).toList().reversed().map(env::message)
        env.latest = 9
        env.repo.refreshMessages(roomId, limit = 100)
        advanceTimeBy(5_000)
        runCurrent()
        assertTrue("首次建立 synced_seq 后发现仍有缺口，立即追平", env.remote.syncCalls.isNotEmpty())
        assertEquals(9L, env.state()?.syncedSeq)
    }

    @Test
    fun refreshAndGapCatchUp_neverRunConcurrently() = runTest {
        val env = env()
        env.open(3)
        env.latest = 6
        var running = 0
        var maxRunning = 0
        env.remote.syncHandler = { _, after, limit ->
            running++
            maxRunning = maxOf(maxRunning, running)
            try {
                delay(3_000)
                env.page(after, limit)
            } finally {
                running--
            }
        }
        env.local.applyIncomingMessage(env.message(6).toDomain(), "user-me") // 跳号：调度器补拉
        advanceTimeBy(900) // 乱序窗口到，补拉在途
        runCurrent()
        val refresh = launch { env.repo.refreshMessages(roomId, limit = 100) }
        val recover = launch { env.repo.recoverRecentMessages(roomId) }
        advanceTimeBy(60_000)
        runCurrent()
        refresh.join()
        recover.join()
        assertEquals("刷新 / 恢复与调度器补拉不会同时在途", 1, maxRunning)
        assertEquals(6L, env.state()?.syncedSeq)
    }

    // endregion

    // region 登出：在途补拉的旧结果被丢弃

    @Test
    fun logoutDuringCatchUp_discardsOldResult() = runTest {
        val env = env()
        env.open(3)
        env.latest = 8
        env.remote.syncHandler = { _, after, limit ->
            delay(5_000)
            env.page(after, limit)
        }
        val direct = launch { runCatching { env.repo.catchUpRoom(roomId) } }
        runCurrent()
        advanceTimeBy(1_000)
        env.session.value = null
        env.repo.clearLocalState()
        advanceTimeBy(10_000)
        runCurrent()
        direct.join()
        assertNull("退出登录后旧补拉不再写入", env.state())
        assertTrue(env.ids().isEmpty())
    }

    // endregion

    // region 复核二轮：M2 / M3 / M4 / M5 / L1 / L2 / L6

    @Test
    fun serverErrorsAndTimeouts_areTransport_butOther4xxAndLocalIoErrorsAreCounted() = runTest {
        val env = env()
        env.open(3)
        env.latest = 5
        env.resolver.failing += "m5"
        // 503 / 429：传输类，不计数，永远不会放弃。
        env.resolver.failure = { com.redcode.im.androidapp.network.NetworkFailure(statusCode = 503, message = "busy") }
        repeat(10) {
            env.nowMs += 30_000
            env.catchUpExpectingFailure()
        }
        assertNull(env.row("m5"))
        // 404：不是传输类，按解码类计数，次数与时长到了就放弃（越过且没有占位）。
        env.resolver.failure = { com.redcode.im.androidapp.network.NetworkFailure(statusCode = 404, message = "gone") }
        repeat(RoomSeq.MAX_AUTOMATIC_RETRIES) {
            env.nowMs += 30_000
            env.catchUpExpectingFailure()
        }
        env.nowMs += 30_000
        env.repo.catchUpRoom(roomId)
        assertEquals(5L, env.state()?.syncedSeq)
    }

    @Test
    fun localFileIoException_isCountedNotTreatedAsNetwork() = runTest {
        val env = env()
        env.open(3)
        env.latest = 5
        env.resolver.failing += "m5"
        env.resolver.failure = { java.io.FileNotFoundException("state file missing") }
        repeat(RoomSeq.MAX_AUTOMATIC_RETRIES) {
            env.nowMs += 30_000
            env.catchUpExpectingFailure()
        }
        env.nowMs += 30_000
        env.repo.catchUpRoom(roomId)
        assertEquals("本地文件类 IOException 不是网络错误，计数后放弃", 5L, env.state()?.syncedSeq)
    }

    @Test
    fun lastMessageFailingForever_degradesWithoutAnyExternalTrigger() = runTest {
        val env = env()
        env.useVirtualTime = true
        env.open(3)
        env.latest = 5
        env.resolver.failing += "m5" // 持续失败的正好是最后一条消息：之后不会再有实时帧 / 重连触发
        env.repo.recoverRecentMessages(roomId)
        assertNull(env.row("m5"))
        advanceTimeBy(120_000)
        runCurrent()
        assertEquals("调度器按稳定间隔重试到降级条件满足", RoomSeq.UNDECRYPTED_MESSAGE_TYPE, env.row("m5")?.messageType)
        assertEquals(5L, env.state()?.syncedSeq)
        assertEquals(5L, env.state()?.gapTo)
    }

    @Test
    fun networkErrors_stillGiveUpAtBackoffLimit_notRetriedForever() = runTest {
        val env = env()
        env.useVirtualTime = true
        env.open(3)
        env.latest = 5
        env.remote.syncHandler = { _, _, _ -> throw java.net.SocketTimeoutException("timeout") }
        env.repo.recoverRecentMessages(roomId)
        advanceTimeBy(600_000)
        runCurrent()
        val calls = env.remote.syncCalls.size
        advanceTimeBy(600_000)
        runCurrent()
        assertEquals("网络类错误按退避上限放弃，不无限重试", calls, env.remote.syncCalls.size)
    }

    private suspend fun Env.degradePlaceholderAt5() {
        open(3)
        latest = 6
        resolver.failing += "m5"
        catchUpExpectingFailure()
        repeat(RoomSeq.MAX_AUTOMATIC_RETRIES - 1) {
            nowMs += 20_000
            catchUpExpectingFailure()
        }
        nowMs += 20_000
        repo.catchUpRoom(roomId)
        assertEquals(5L, state()?.gapTo)
    }

    @Test
    fun fillGap_placeholderFailingByTransport_doesNotBlockGap_andIsRetriedOnEntry() = runTest {
        val env = env()
        env.degradePlaceholderAt5()
        env.resolver.failure = { java.net.SocketTimeoutException("timeout") }
        assertTrue(env.repo.loadOlderMessages(roomId, 50))
        // 占位不再挡住缺口：补到 0 即清除；占位留在库里等进房重试。
        assertNull(env.state()?.gapTo)
        assertEquals(RoomSeq.UNDECRYPTED_MESSAGE_TYPE, env.row("m5")?.messageType)
        env.resolver.failing.clear()
        env.repo.recoverRecentMessages(roomId) // 进房 / 恢复：重试占位
        assertNull(env.row("m5")?.messageType)
        assertEquals("m5", env.row("m5")?.text)
    }

    @Test
    fun repeatedScrollWithPlaceholderStuckByRetryableError_keepsLoadingOlderHistory_noHotLoop() = runTest {
        val env = env()
        env.open(3)
        env.latest = 400
        val placeholder =
            env.message(350).toDomain().copy(text = "?", messageType = RoomSeq.UNDECRYPTED_MESSAGE_TYPE, rawJson = env.message(350).rawJson)
        env.local.applyIncomingMessage(placeholder, "user-me")
        env.local.withRoomWriteLock(roomId) { env.local.setGapLocked(roomId, 350) }
        env.resolver.failing += "m350"
        env.resolver.failure = { java.net.SocketTimeoutException("timeout") } // 一直失败且可重试
        val gaps = mutableListOf<Long?>()
        repeat(5) {
            if (env.state()?.gapTo == null) return@repeat
            assertTrue(env.repo.loadOlderMessages(roomId, 50))
            gaps += env.state()?.gapTo
        }
        assertEquals("每次上滑缺口下移一页，不被占位卡住", listOf<Long?>(250L, 150L, 50L, null), gaps)
        assertTrue(env.ids().containsAll(listOf("m260", "m160", "m60", "m10")))
        assertEquals(RoomSeq.UNDECRYPTED_MESSAGE_TYPE, env.row("m350")?.messageType)
        // 一页都拿不到进展（服务端不前进）时明确停止，返回 false。
        env.local.withRoomWriteLock(roomId) { env.local.setGapLocked(roomId, 90) }
        env.remote.syncHandler = { _, after, _ -> BackendSyncPage(emptyList(), throughSeq = after, latestSeq = env.latest, hasMore = true) }
        assertFalse(env.repo.loadOlderMessages(roomId, 50))
        assertEquals(90L, env.state()?.gapTo)
    }

    @Test
    fun fillGap_movedBelowPlaceholder_gapStillMovesDown() = runTest {
        val env = env()
        env.open(3)
        env.latest = 260
        val placeholder =
            env.message(200).toDomain().copy(text = "?", messageType = RoomSeq.UNDECRYPTED_MESSAGE_TYPE, rawJson = env.message(200).rawJson)
        env.local.applyIncomingMessage(placeholder, "user-me")
        env.local.withRoomWriteLock(roomId) { env.local.setGapLocked(roomId, 250) }
        env.resolver.failing += "m200"
        env.resolver.failure = { java.net.SocketTimeoutException("timeout") }
        // 服务端这一页不含 200（对本人不可见 / 稍后再给）：只测占位不掉出范围。
        env.remote.syncHandler = { _, after, limit ->
            val page = env.page(after, limit)
            page.copy(messages = page.messages.filter { it.id != "m200" })
        }
        env.repo.loadOlderMessages(roomId, 50)
        assertEquals("占位不阻塞：缺口照常下移到 after", 150L, env.state()?.gapTo)
    }

    @Test
    fun fillGap_givenUpDecodeMessages_gapIsTerminal() = runTest {
        val env = env()
        env.seedGap(5)
        env.dropped += 2
        // 未放弃前：回填失败（抛出）、缺口原样保留，不会静默清掉。
        repeat(RoomSeq.MAX_AUTOMATIC_RETRIES + 1) {
            env.nowMs += 1_000
            try {
                env.repo.loadOlderMessages(roomId, 50)
                fail("应因解码失败而失败")
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (_: Exception) {
            }
        }
        assertEquals(5L, env.state()?.gapTo)
        // 满足“次数 + 60 秒”后放弃：位置记入已放弃集合，视为已处理，缺口清除（不会永远清不掉）。
        env.nowMs += RoomSeq.DEGRADE_AFTER_MS
        assertTrue(env.repo.loadOlderMessages(roomId, 50))
        assertNull("放弃后越过，缺口清除", env.state()?.gapTo)
    }

    @Test
    fun placeholderRetry_sessionStateErrorIsRetryable_realDecryptFailureIsNot() = runTest {
        val env = env()
        env.degradePlaceholderAt5()
        // 会话状态类错误（未就绪）：占位按可重试处理，下次恢复后仍能替换。
        env.resolver.failure = { E2eeIncomingMessageException("not ready", sessionState = true) }
        env.repo.loadOlderMessages(roomId, 50)
        env.resolver.failing.clear()
        env.repo.recoverRecentMessages(roomId) // 会话就绪后进房：仍可重试并替换
        assertNull(env.row("m5")?.messageType)
        assertEquals("m5", env.row("m5")?.text)
    }

    @Test
    fun failureBook_isKeyedByRoomAndPosition_andClearedOnLogout() = runTest {
        val book = com.redcode.im.androidapp.data.chat.RoomSeqFailureBook { 1_000 }
        assertEquals(1, book.record("r", 5))
        assertEquals(2, book.record("r", 5))
        // 回填在另一个位置失败：不重置补拉的计数。
        assertEquals(1, book.record("r", 0))
        assertEquals(3, book.record("r", 5))
        assertEquals(2, book.record("r", 0))
        book.reset("r")
        assertTrue(book.isEmpty())

        val env = env()
        env.open(3)
        env.latest = 5
        env.resolver.failing += "m5"
        env.catchUpExpectingFailure()
        assertFalse(env.repo.seqFailureBookEmpty())
        env.repo.clearLocalState()
        assertTrue(env.repo.seqFailureBookEmpty())
    }

    @Test
    fun cachedPlaceholder_isNotHandedToResolverAsCachedPlaintext() = runTest {
        val env = env()
        env.open(3)
        val placeholder = env.message(2).toDomain().copy(text = "[x]", messageType = RoomSeq.UNDECRYPTED_MESSAGE_TYPE)
        env.local.applyIncomingMessage(placeholder, "user-me")
        env.remote.latestPage = listOf(env.message(2))
        env.repo.recoverRecentMessages(roomId)
        assertTrue("m2" in env.resolver.cachedSeen)
        assertNull(env.resolver.cachedSeen["m2"])
    }

    // endregion

    private fun legacy(id: String, millis: Long) =
        ChatMessage(id, roomId, "user-1", "Alice", id, MessageStatus.Sent, Instant.ofEpochMilli(millis))
}
