package com.redcode.im.androidapp.persistence

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.BackendChatSummary
import com.redcode.im.androidapp.data.chat.BackendSyncPage
import com.redcode.im.androidapp.data.chat.RoomSeq
import com.redcode.im.androidapp.realtime.RoomRealtimeChatCache
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 017 T018：Android 缺口检测与追平在仓库层的行为。
 * 用内存假 DAO 与一个“服务端模型”（按 room_seq 存行，部分行本人不可见）驱动 `messages/sync` 与最新页接口。
 */
@OptIn(ExperimentalCoroutinesApi::class)
class RoomSeqRepositoryTest {
    private val roomId = "room-1"

    /** 服务端房间：[rows] 的序号即 `room_seq`；[invisible] 中的序号对本人不可见（撤回 / 入群前 / 清空）。 */
    private class ServerRoom(val roomId: String) {
        var latest = 0L
        val invisible = mutableSetOf<Long>()

        fun message(seq: Long) =
            BackendChatMessage(
                id = "m$seq",
                roomId = roomId,
                senderId = "user-1",
                senderNickname = "Alice",
                content = "m$seq",
                createdAt = Instant.ofEpochMilli(seq * 1_000).toString(),
                roomSeq = seq,
            )

        fun syncPage(after: Long, limit: Int): BackendSyncPage {
            val scanned = ((after + 1)..minOf(latest, after + limit)).toList()
            val through = scanned.lastOrNull() ?: after
            return BackendSyncPage(
                messages = scanned.filter { it !in invisible }.map(::message),
                throughSeq = through,
                latestSeq = latest,
                hasMore = through < latest,
            )
        }

        /** 最新一页（新到旧，与 REST 列表一致）。 */
        fun latestPage(limit: Int): List<BackendChatMessage> =
            (1..latest).filter { it !in invisible }.takeLast(limit).reversed().map(::message)
    }

    private class Env(val scope: TestScope, val roomId: String, maxMessages: Int = 1000, active: Boolean = true) {
        /** 仓库的墙钟（降级后的时间性重试窗口用）；测试里手动推进。 */
        var nowMs = 1_700_000_000_000L
        val dao = FakeChatDao()
        val local = RoomChatRepository(dao, maxMessagesPerRoom = maxMessages)
        val remote = FakeChatRemoteDataSource()
        val server = ServerRoom(roomId)
        val repo =
            CachedRemoteChatRepository(
                remote,
                MutableStateFlow(
                    AuthSession(
                        user = AuthUser(id = "user-me", accountName = "me", displayName = "Me"),
                        tokens = TokenPair(accessToken = "access-token", refreshToken = "refresh-token"),
                    ),
                ),
                local,
                seqScope = scope.backgroundScope,
                seqClockMs = { nowMs },
            )
        val cache = RoomRealtimeChatCache(chatRepository = repo, localRepository = local)

        init {
            remote.syncHandler = { _, after, limit -> server.syncPage(after, limit) }
            if (active) kotlinx.coroutines.runBlocking { local.activateRoom(roomId) }
        }

        /** 服务端最新序号为 [n]；最新页大小 [page] 要与调用 `loadMessages` 的 limit 一致（不足一页才表示“只有这些历史”）。 */
        fun serverLatest(n: Long, page: Int = 100) {
            server.latest = n
            remote.latestPage = server.latestPage(page)
        }

        suspend fun ids() = local.messages(roomId).first().map { it.id }

        suspend fun state() = local.syncState(roomId)
    }

    private fun TestScope.env(maxMessages: Int = 1000, active: Boolean = true) = Env(this, roomId, maxMessages, active)

    private fun frame(server: ServerRoom, seq: Long): ChatMessage = server.message(seq).toDomain().copy(senderId = "user-1")

    // region 首次打开与状态建立

    @Test
    fun firstOpen_establishesSyncedSeqFromLatestPage() = runTest {
        val env = env()
        env.serverLatest(120)
        env.repo.refreshMessages(roomId, limit = 100)
        assertEquals(120L, env.state()?.syncedSeq)
        assertNull(env.state()?.gapTo)
        assertEquals(100, env.ids().size)
    }

    @Test
    fun firstOpen_serverWithoutSeq_keepsLegacyBehaviourAndCreatesNoState() = runTest {
        val env = env()
        env.remote.latestPage = listOf(BackendChatMessage(id = "m1", roomId = roomId, senderId = "u", content = "x", createdAt = "2026-07-04T00:00:00Z"))
        env.repo.refreshMessages(roomId, limit = 100)
        assertNull(env.state())
        assertEquals(listOf("m1"), env.ids())
        // 无序号的实时帧同样不做检测、不触发补拉。
        env.cache.applyIncomingMessage(ChatMessage("m2", roomId, "u", "U", "y", MessageStatus.Sent, Instant.ofEpochMilli(5_000)), "user-me")
        advanceTimeBy(10_000)
        runCurrent()
        assertTrue(env.remote.syncCalls.isEmpty())
        assertNull(env.state())
    }

    @Test
    fun refreshWithExistingState_keepsPagedHistoryInsteadOfReplacing() = runTest {
        val env = env()
        env.serverLatest(150, page = 50)
        env.repo.refreshMessages(roomId, limit = 50)
        assertEquals(150L, env.state()?.syncedSeq)
        // 用户上拉加载了更早的 50 条历史（序号 51..100）。
        env.local.appendOlderMessages(roomId, (51L..100L).map { frame(env.server, it) })
        assertEquals(100, env.ids().size)
        env.repo.refreshMessages(roomId, limit = 50)
        assertTrue("已上拉的历史不被刷新丢掉", env.ids().containsAll((51..100).map { "m$it" }))
        assertEquals(100, env.ids().size)
        assertEquals(150L, env.state()?.syncedSeq)
    }

    // endregion

    // region 实时帧：连续、乱序窗口、跳号补拉、合法空号

    @Test
    fun contiguousFrames_advanceSyncedWithoutAnyRequest() = runTest {
        val env = env()
        env.serverLatest(3)
        env.repo.refreshMessages(roomId, limit = 100)
        env.server.latest = 5
        env.cache.applyIncomingMessage(frame(env.server, 4), "user-me")
        env.cache.applyIncomingMessage(frame(env.server, 5), "user-me")
        env.cache.applyIncomingMessage(frame(env.server, 5), "user-me") // 重复
        advanceTimeBy(5_000)
        runCurrent()
        assertEquals(5L, env.state()?.syncedSeq)
        assertTrue(env.remote.syncCalls.isEmpty())
    }

    @Test
    fun outOfOrderFramesWithinWindow_doNotTriggerSync() = runTest {
        val env = env()
        env.serverLatest(2)
        env.repo.refreshMessages(roomId, limit = 100)
        env.server.latest = 6
        // 6、5 先到（跳号），4 在乱序窗口内补上：连续序号一次推进到 6。
        env.cache.applyIncomingMessage(frame(env.server, 6), "user-me")
        env.cache.applyIncomingMessage(frame(env.server, 5), "user-me")
        advanceTimeBy(300)
        env.cache.applyIncomingMessage(frame(env.server, 3), "user-me")
        env.cache.applyIncomingMessage(frame(env.server, 4), "user-me")
        assertEquals(6L, env.state()?.syncedSeq)
        advanceTimeBy(5_000)
        runCurrent()
        assertTrue("乱序已自行补齐，不应补拉", env.remote.syncCalls.isEmpty())
        assertEquals(listOf("m1", "m2", "m3", "m4", "m5", "m6"), env.ids().takeLast(6))
    }

    @Test
    fun gapFrames_syncOnceAfterWindowAndFillMiddle() = runTest {
        val env = env()
        env.serverLatest(3)
        env.repo.refreshMessages(roomId, limit = 100)
        env.server.latest = 7
        env.cache.applyIncomingMessage(frame(env.server, 5), "user-me")
        env.cache.applyIncomingMessage(frame(env.server, 7), "user-me")
        // 跳号帧先显示出来（不阻塞）。
        assertTrue(env.ids().containsAll(listOf("m5", "m7")))
        advanceTimeBy(799)
        runCurrent()
        assertTrue(env.remote.syncCalls.isEmpty())
        advanceTimeBy(2)
        runCurrent()
        assertEquals("同一房间只补拉一次，且从连续已同步序号起", listOf(3L), env.remote.syncCalls)
        assertEquals(7L, env.state()?.syncedSeq)
        assertEquals((1..7).map { "m$it" }, env.ids().takeLast(7))
    }

    @Test
    fun invisibleRowsInGap_areLegalEmptySeqsAndAdvanceToThroughSeq() = runTest {
        val env = env()
        env.serverLatest(3)
        env.repo.refreshMessages(roomId, limit = 100)
        env.server.latest = 6
        env.server.invisible += 5 // 序号 5 是本人不可见的行（撤回 / 清空）
        env.cache.applyIncomingMessage(frame(env.server, 6), "user-me")
        advanceTimeBy(900)
        runCurrent()
        assertEquals(listOf(3L), env.remote.syncCalls)
        assertEquals(6L, env.state()?.syncedSeq)
        assertFalse(env.ids().contains("m5"))
        // 空号已被推进，不会反复补拉。
        advanceTimeBy(30_000)
        runCurrent()
        assertEquals(1, env.remote.syncCalls.size)
    }

    @Test
    fun syncFailure_retriesWithBackoffAndEventuallyFillsGap() = runTest {
        val env = env()
        env.serverLatest(3)
        env.repo.refreshMessages(roomId, limit = 100)
        env.server.latest = 5
        var failures = 2
        val times = mutableListOf<Long>()
        env.remote.syncHandler = { _, after, limit ->
            times += currentTime
            if (failures-- > 0) throw java.io.IOException("offline")
            env.server.syncPage(after, limit)
        }
        env.cache.applyIncomingMessage(frame(env.server, 5), "user-me")
        advanceTimeBy(20_000)
        runCurrent()
        assertEquals("首次 800 ms 后失败，再按 1 s、2 s 退避", listOf(800L, 1_800L, 3_800L), times)
        assertEquals(5L, env.state()?.syncedSeq)
        assertTrue(env.ids().contains("m4"))
    }

    // endregion

    // region 重连追平、积压与缺口边界

    @Test
    fun reconnectRecovery_catchesUpOpenRoomPageByPage() = runTest {
        val env = env()
        env.serverLatest(3)
        env.repo.refreshMessages(roomId, limit = 100)
        // 断线期间服务端又来了 247 条（未超过积压阈值）。
        env.serverLatest(250)
        env.repo.recoverRecentMessages(roomId)
        assertEquals(250L, env.state()?.syncedSeq)
        assertNull(env.state()?.gapTo)
        // 最新页（151..250）已在本地：第二页写入后连续序号直接并入本地已有的 151..250，不再多拉第三页。
        assertEquals("逐页追平：after 3 / 103", listOf(3L, 103L), env.remote.syncCalls)
        assertEquals((1..250).map { "m$it" }, env.ids())
    }

    @Test
    fun backlogOverThreshold_loadsLatestPageAndRecordsGapThenScrollFillsBySeq() = runTest {
        val env = env()
        env.serverLatest(10)
        env.repo.refreshMessages(roomId, limit = 100)
        assertEquals(10, env.ids().size)
        env.serverLatest(1_000) // 积压 990 > 500
        env.remote.syncCalls.clear()
        env.repo.recoverRecentMessages(roomId)
        val state = env.state()!!
        assertEquals("连续序号推到最新页的 through_seq", 1_000L, state.syncedSeq)
        assertEquals("缺口边界在最新页之下", 900L, state.gapTo)
        assertEquals("先探测积压（after 10），再按序号取最新一页（after 900），不逐页追平", listOf(10L, 900L), env.remote.syncCalls)
        val shown = env.ids()
        assertFalse("缺口之下的旧缓存不再悬在最新页之上", shown.contains("m1"))
        assertTrue(shown.contains("m1000") && shown.contains("m901"))

        // 上滑：每次按序号补回一页，补完前一律“还有更早”。
        var fills = 0
        while (env.state()?.gapTo != null) {
            assertTrue(env.repo.loadOlderMessages(roomId))
            fills++
            assertTrue("补缺口不应无限循环", fills <= 10)
        }
        assertEquals(9, fills)
        assertEquals((1..1_000).map { "m$it" }, env.ids())
        // 缺口补完后回到普通的 before_id 翻页（这里服务端无更早历史）。
        assertFalse(env.repo.loadOlderMessages(roomId))
    }

    @Test
    fun backlogDecidedFromChatListLatestSeq_skipsProbePage() = runTest {
        val env = env()
        env.serverLatest(10)
        env.repo.refreshMessages(roomId, limit = 100)
        env.serverLatest(900)
        env.remote.chatSummariesOverride = listOf(BackendChatSummary(roomId = roomId, name = "R", roomType = "group", latestSeq = 900))
        env.repo.refreshChats()
        env.remote.syncCalls.clear()
        // 打开房间：列表给出的 latest_seq 已判定落后超过阈值，直接按序号取最新一页。
        env.repo.refreshMessages(roomId, limit = 100)
        assertEquals(listOf(800L), env.remote.syncCalls)
        assertEquals(900L, env.state()?.syncedSeq)
        assertEquals(800L, env.state()?.gapTo)
    }

    @Test
    fun backgroundRoomBehind_isCaughtUpWhenOpened_notBefore() = runTest {
        val env = env(active = false)
        env.serverLatest(5)
        env.repo.refreshMessages(roomId, limit = 100)
        env.serverLatest(40)
        env.remote.chatSummariesOverride = listOf(BackendChatSummary(roomId = roomId, name = "R", roomType = "group", latestSeq = 40))
        env.repo.refreshChats()
        assertTrue("未打开的房间只记录落后，不后台追平", env.remote.syncCalls.isEmpty())
        env.repo.refreshMessages(roomId, limit = 100)
        assertEquals(40L, env.state()?.syncedSeq)
    }

    // endregion

    // region 回退与旧服务端

    @Test
    fun oldServerWithoutSyncRoute_fallsBackToLegacyAndStopsAskingAgain() = runTest {
        val env = env()
        env.serverLatest(3)
        env.repo.refreshMessages(roomId, limit = 100)
        env.remote.syncHandler = null // 服务端回滚到没有 sync 路由的版本（404）
        env.server.latest = 9
        env.remote.latestPage = env.server.latestPage(100)
        env.repo.recoverRecentMessages(roomId)
        assertEquals(1, env.remote.syncCalls.size)
        // 最新页照常合并（旧逻辑），之后不再请求 sync，刷新退回整页替换。
        env.repo.recoverRecentMessages(roomId)
        env.repo.refreshMessages(roomId, limit = 100)
        assertEquals(1, env.remote.syncCalls.size)
        assertEquals(9, env.ids().size)
    }

    /** 让 [env] 因 sync 404 降级，并确认降级生效（再恢复路由前不再请求）。 */
    private suspend fun degrade(env: Env) {
        env.serverLatest(3)
        env.repo.refreshMessages(roomId, limit = 100)
        val handler = env.remote.syncHandler
        env.remote.syncHandler = null
        env.server.latest = 9
        env.remote.latestPage = env.server.latestPage(100)
        env.repo.recoverRecentMessages(roomId)
        assertEquals(1, env.remote.syncCalls.size)
        env.remote.syncHandler = handler // 路由恢复（滚动发布结束）
    }

    @Test
    fun degraded_retriesAfterRetryWindowAndRecoversSeqSync() = runTest {
        val env = env()
        degrade(env)
        env.nowMs += RoomSeq.SYNC_UNSUPPORTED_RETRY_MS - 1
        env.repo.recoverRecentMessages(roomId)
        assertEquals("窗口内仍沿用旧逻辑，不请求 sync", 1, env.remote.syncCalls.size)
        env.nowMs += 1
        env.server.latest = 12
        env.remote.latestPage = env.server.latestPage(100)
        env.repo.recoverRecentMessages(roomId)
        assertTrue("窗口过后的下一次补拉机会重试 sync", env.remote.syncCalls.size > 1)
        assertEquals(12L, env.state()?.syncedSeq)
    }

    @Test
    fun degraded_retryStillFailing_degradesAgainForAnotherWindow() = runTest {
        val env = env()
        degrade(env)
        env.nowMs += RoomSeq.SYNC_UNSUPPORTED_RETRY_MS
        env.remote.syncHandler = null
        env.repo.recoverRecentMessages(roomId)
        assertEquals(2, env.remote.syncCalls.size)
        env.repo.recoverRecentMessages(roomId)
        assertEquals("再次 404 后重新计时，窗口内不再请求", 2, env.remote.syncCalls.size)
    }

    @Test
    fun degraded_realtimeReauthenticationResetsImmediately() = runTest {
        val env = env()
        degrade(env)
        env.repo.onRealtimeAuthenticated()
        env.server.latest = 12
        env.remote.latestPage = env.server.latestPage(100)
        env.repo.recoverRecentMessages(roomId)
        assertTrue(env.remote.syncCalls.size > 1)
        assertEquals(12L, env.state()?.syncedSeq)
    }

    @Test
    fun degraded_clearLocalStateResetsSoNextAccountUsesSeqSync() = runTest {
        val env = env()
        degrade(env)
        env.repo.clearLocalState()
        env.serverLatest(5)
        env.repo.refreshMessages(roomId, limit = 100)
        assertEquals("换账号后首次打开重新按序号建立状态", 5L, env.state()?.syncedSeq)
    }

    @Test
    fun mixedLegacyAndSequencedRows_areOrderedByTimeThenSeqAndPendingLast() = runTest {
        val env = env()
        // 迁移后的旧消息没有序号；之后的新消息有序号；本地待发消息没有序号且最新。
        env.local.appendOlderMessages(roomId, listOf(legacy("old-1", 1_000), legacy("old-2", 2_000)))
        env.local.appendOlderMessages(roomId, listOf(seqMsg("n2", 5_000, 8), seqMsg("n1", 5_500, 7)))
        env.local.appendOlderMessages(roomId, listOf(legacy("local-p", 9_000).copy(status = MessageStatus.Pending)))
        assertEquals(listOf("old-1", "old-2", "n1", "n2", "local-p"), env.ids())
    }

    // endregion

    // region 裁剪、清理与持久化

    @Test
    fun pruning_prefersSeqOrderOverCreatedAt() = runTest {
        val env = env(maxMessages = 3)
        // created_at 顺序与序号相反：保留序号最大的 3 条，而不是 created_at 最新的 3 条。
        env.local.applyIncomingMessage(seqMsg("s1", 9_000, 1), "user-me")
        env.local.applyIncomingMessage(seqMsg("s2", 8_000, 2), "user-me")
        env.local.applyIncomingMessage(seqMsg("s3", 7_000, 3), "user-me")
        env.local.applyIncomingMessage(seqMsg("s4", 6_000, 4), "user-me")
        assertEquals(listOf("s2", "s3", "s4"), env.ids())
    }

    @Test
    fun clearLocalState_dropsSyncStateAndCancelsPendingCatchUp() = runTest {
        val env = env()
        env.serverLatest(3)
        env.repo.refreshMessages(roomId, limit = 100)
        env.server.latest = 9
        env.cache.applyIncomingMessage(frame(env.server, 9), "user-me")
        env.repo.clearLocalState()
        advanceTimeBy(10_000)
        runCurrent()
        assertNull(env.state())
        assertTrue(env.remote.syncCalls.isEmpty())
    }

    @Test
    fun seqIsKeptWhenReplayedFrameHasNone() = runTest {
        val env = env()
        env.local.applyIncomingMessage(seqMsg("m1", 1_000, 5), "user-me")
        env.local.applyIncomingMessage(legacy("m1", 1_000), "user-me")
        assertEquals(5L, env.local.findMessage("m1")?.roomSeq)
        assertNotNull(env.local.messages(roomId).first().single().roomSeq)
    }

    // endregion

    private fun legacy(id: String, millis: Long) =
        ChatMessage(id, roomId, "user-1", "Alice", id, MessageStatus.Sent, Instant.ofEpochMilli(millis))

    private fun seqMsg(id: String, millis: Long, seq: Long) = legacy(id, millis).copy(roomSeq = seq)
}
