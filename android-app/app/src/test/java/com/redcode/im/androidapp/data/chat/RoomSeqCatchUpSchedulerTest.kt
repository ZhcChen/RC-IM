package com.redcode.im.androidapp.data.chat

import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.async
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** 017 T018：乱序窗口（800 ms）、单飞、失败退避 1/2/5/10 s 与放弃。虚拟时间，不真等。 */
@OptIn(ExperimentalCoroutinesApi::class)
class RoomSeqCatchUpSchedulerTest {
    private class Probe {
        var gapOpen = true
        val calls = mutableListOf<Pair<String, Long>>()
        var failures = 0
        var running = 0
        var maxRunning = 0
        var work: suspend () -> Unit = {}
    }

    private fun TestScope.scheduler(probe: Probe, maxFailures: Int = 6) =
        RoomSeqCatchUpScheduler(
            scope = backgroundScope,
            hasOpenGap = { probe.gapOpen },
            catchUp = { room ->
                probe.running++
                probe.maxRunning = maxOf(probe.maxRunning, probe.running)
                try {
                    probe.calls += room to currentTime
                    probe.work()
                    if (probe.failures > 0) {
                        probe.failures--
                        error("sync failed")
                    }
                } finally {
                    probe.running--
                }
            },
            maxFailures = maxFailures,
        )

    @Test
    fun gapWaitsForReorderWindowThenCatchesUpOnce() = runTest {
        val probe = Probe()
        val scheduler = scheduler(probe)
        scheduler.onGap("room-1")
        runCurrent()
        advanceTimeBy(799)
        runCurrent()
        assertTrue("乱序窗口内不补拉", probe.calls.isEmpty())
        advanceTimeBy(2)
        runCurrent()
        assertEquals(listOf("room-1" to 800L), probe.calls)
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun gapClosedByOutOfOrderFrameWithinWindow_skipsCatchUp() = runTest {
        val probe = Probe()
        val scheduler = scheduler(probe)
        scheduler.onGap("room-1")
        runCurrent()
        advanceTimeBy(300)
        probe.gapOpen = false // 乱序帧到齐，连续序号已追上
        advanceTimeBy(600)
        runCurrent()
        assertTrue(probe.calls.isEmpty())
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun manyGapFramesInOneRoom_areSingleFlight() = runTest {
        val probe = Probe()
        probe.work = { delay(500) }
        val scheduler = scheduler(probe)
        repeat(10) { scheduler.onGap("room-1") }
        runCurrent()
        advanceTimeBy(800)
        runCurrent()
        // 补拉进行中又来跳号帧：不并发第二个请求。
        repeat(5) { scheduler.onGap("room-1") }
        advanceTimeBy(600)
        runCurrent()
        assertEquals(1, probe.maxRunning)
        // 补拉期间新来的跳号只在仍有缺口时再补一轮（等乱序窗口后）。
        probe.gapOpen = false
        advanceTimeBy(2_000)
        runCurrent()
        assertEquals("缺口已补齐，不再补拉", 1, probe.calls.size)
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun differentRoomsRunIndependently() = runTest {
        val probe = Probe()
        val scheduler = scheduler(probe)
        scheduler.onGap("room-1")
        scheduler.onGap("room-2")
        runCurrent()
        advanceTimeBy(801)
        runCurrent()
        assertEquals(setOf("room-1", "room-2"), probe.calls.map { it.first }.toSet())
    }

    @Test
    fun failures_backOffOneTwoFiveSecondsThenSucceed() = runTest {
        val probe = Probe()
        probe.failures = 3
        val scheduler = scheduler(probe)
        scheduler.onGap("room-1")
        advanceTimeBy(60_000)
        runCurrent()
        // 800 ms 首次补拉失败 → +1 s → +2 s → +5 s 成功。
        assertEquals(listOf(800L, 1_800L, 3_800L, 8_800L), probe.calls.map { it.second })
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun repeatedFailures_giveUpAfterMaxAndNextGapRestarts() = runTest {
        val probe = Probe()
        probe.failures = 100
        val scheduler = scheduler(probe, maxFailures = 4)
        scheduler.onGap("room-1")
        advanceTimeBy(120_000)
        runCurrent()
        assertEquals("连续失败 4 次后放弃本轮", 4, probe.calls.size)
        assertEquals(0, scheduler.activeRooms)
        // 之后新的跳号 / 重连重新开始。
        probe.failures = 0
        scheduler.requestNow("room-1")
        runCurrent()
        assertEquals(5, probe.calls.size)
    }

    @Test
    fun requestNow_skipsReorderWindow() = runTest {
        val probe = Probe()
        probe.gapOpen = false // 没有缺口也照追（重连 / 打开房间）
        val scheduler = scheduler(probe)
        scheduler.requestNow("room-1")
        runCurrent()
        assertEquals(listOf("room-1" to 0L), probe.calls)
    }

    @Test
    fun cancelAll_dropsPendingWait() = runTest {
        val probe = Probe()
        val scheduler = scheduler(probe)
        scheduler.onGap("room-1")
        runCurrent()
        scheduler.cancelAll()
        advanceTimeBy(5_000)
        runCurrent()
        assertTrue(probe.calls.isEmpty())
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun requestAndAwait_doesNotRunConcurrentlyWithGapFlight_andReturnsAfterRound() = runTest {
        val probe = Probe()
        probe.work = { delay(1_000) }
        val scheduler = scheduler(probe)
        scheduler.onGap("r1")
        advanceTimeBy(800) // 乱序窗口到，补拉在途
        runCurrent()
        var returnedAt = -1L
        backgroundScope.launch {
            scheduler.requestAndAwait("r1")
            returnedAt = currentTime
        }
        runCurrent()
        scheduler.requestNow("r1")
        advanceTimeBy(10_000)
        runCurrent()
        assertEquals("同一房间任何时刻只有一个补拉在途", 1, probe.maxRunning)
        assertEquals("在途一轮 + 请求触发的下一轮", 2, probe.calls.size)
        // 等待者要等到“请求之后的那一轮”结束：第二轮 1800..2800。
        assertEquals(2_800L, returnedAt)
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun requestAndAwait_returnsEvenWhenCatchUpFails_withoutWaitingForBackoff() = runTest {
        val probe = Probe()
        probe.failures = 100
        val scheduler = scheduler(probe)
        var returnedAt = -1L
        backgroundScope.launch {
            scheduler.requestAndAwait("r1")
            returnedAt = currentTime
        }
        advanceTimeBy(100)
        runCurrent()
        assertEquals(0L, returnedAt)
    }

    @Test
    fun hasOpenGapThrowing_doesNotCrashAndStillCatchesUp() = runTest {
        val probe = Probe()
        var checks = 0
        val scheduler =
            RoomSeqCatchUpScheduler(
                scope = backgroundScope, // 没有 CoroutineExceptionHandler：未捕获异常会让测试失败（应用里会崩溃）
                hasOpenGap = {
                    checks++
                    error("db closed")
                },
                catchUp = { room -> probe.calls += room to currentTime },
            )
        scheduler.onGap("r1")
        advanceTimeBy(10_000)
        runCurrent()
        assertTrue(checks >= 1)
        assertEquals("查库失败按仍有缺口处理，补拉照常进行", 1, probe.calls.size)
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun hasOpenGapAlwaysThrowing_afterCatchUp_doesNotCrash() = runTest {
        val probe = Probe()
        val scheduler =
            RoomSeqCatchUpScheduler(
                scope = backgroundScope,
                hasOpenGap = { error("db closed") },
                catchUp = { room -> probe.calls += room to currentTime },
            )
        scheduler.requestNow("r1")
        runCurrent()
        scheduler.onGap("r1") // 补拉期间的跳号请求，收尾时会再查一次缺口
        advanceTimeBy(20_000)
        runCurrent()
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun pageLimitReached_isRescheduledAfterShortBackoffWithoutCountingAsFailure() = runTest {
        val probe = Probe()
        var incomplete = 3
        val scheduler =
            RoomSeqCatchUpScheduler(
                scope = backgroundScope,
                hasOpenGap = { true },
                catchUp = { room ->
                    probe.calls += room to currentTime
                    if (incomplete-- > 0) throw CatchUpIncompleteException()
                },
                maxFailures = 2, // 若被当作失败，第二次就会放弃
            )
        scheduler.requestNow("r1")
        advanceTimeBy(10_000)
        runCurrent()
        assertEquals(listOf(0L, 1_000L, 2_000L, 3_000L), probe.calls.map { it.second })
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun consecutiveIncomplete_giveUpAfterLimitAndNextRequestRestarts() = runTest {
        val probe = Probe()
        var alwaysIncomplete = true
        val scheduler =
            RoomSeqCatchUpScheduler(
                scope = backgroundScope,
                hasOpenGap = { true },
                catchUp = { room ->
                    probe.calls += room to currentTime
                    if (alwaysIncomplete) throw CatchUpIncompleteException()
                },
                maxIncomplete = 5,
            )
        scheduler.requestNow("r1")
        advanceTimeBy(60_000)
        runCurrent()
        assertEquals("连续 5 次不完整后放弃，不再无限重试", 5, probe.calls.size)
        assertEquals(0, scheduler.activeRooms)
        alwaysIncomplete = false
        scheduler.requestNow("r1")
        runCurrent()
        assertEquals("下一次请求重新开始", 6, probe.calls.size)
    }

    @Test
    fun incompleteWithProgress_neverCountsTowardLimit() = runTest {
        val probe = Probe()
        var rounds = 12
        val scheduler =
            RoomSeqCatchUpScheduler(
                scope = backgroundScope,
                hasOpenGap = { true },
                catchUp = { room ->
                    probe.calls += room to currentTime
                    if (rounds-- > 0) throw CatchUpIncompleteException(progressed = true)
                },
                maxIncomplete = 5,
            )
        scheduler.requestNow("r1")
        advanceTimeBy(60_000)
        runCurrent()
        assertEquals("有进展的不完整轮不触发放弃，直到追平", 13, probe.calls.size)
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun incompleteCounter_resetsAfterSuccessWithinSameFlight() = runTest {
        val probe = Probe()
        val script = ArrayDeque(listOf(true, true, true, true, false, true, true, true, true, false))
        lateinit var scheduler: RoomSeqCatchUpScheduler
        scheduler =
            RoomSeqCatchUpScheduler(
                scope = backgroundScope,
                hasOpenGap = { true },
                catchUp = { room ->
                    probe.calls += room to currentTime
                    if (script.removeFirst()) throw CatchUpIncompleteException()
                    // 第一次成功时补拉期间又来了请求：同一流程继续下一轮（计数必须已清零）。
                    if (probe.calls.size == 5) scheduler.requestNow(room)
                },
                maxIncomplete = 5,
            )
        scheduler.requestNow("r1")
        advanceTimeBy(60_000)
        runCurrent()
        assertEquals("成功清零后又连续 4 次不完整仍未放弃，第二次成功收尾", 10, probe.calls.size)
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun cancelAll_releasesWaiters_evenWhenJobNeverStarted() = runTest {
        val probe = Probe()
        val scheduler = scheduler(probe)
        // UNDISPATCHED：先登记等待者、排队启动 job，随后立刻 cancelAll（job 还没启动，不会进入自己的 finally）。
        val waiter = async(start = CoroutineStart.UNDISPATCHED) { scheduler.requestAndAwait("r1") }
        scheduler.cancelAll()
        withTimeout(1_000) { waiter.await() }
        advanceTimeBy(10_000)
        runCurrent()
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun requestAndAwait_returnsWhenScopeAlreadyCancelled() = runTest {
        val probe = Probe()
        val dead = kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.Job())
        dead.cancel()
        val scheduler = RoomSeqCatchUpScheduler(dead, hasOpenGap = { true }, catchUp = { probe.calls += it to currentTime })
        withTimeout(1_000) { scheduler.requestAndAwait("r1") }
        assertEquals(0, probe.calls.size)
    }

    @Test
    fun unresolvedRetries_useSteadyIntervalWithoutCountingAsFailures() = runTest {
        val probe = Probe()
        var left = 8
        val scheduler =
            RoomSeqCatchUpScheduler(
                scope = backgroundScope,
                hasOpenGap = { true },
                catchUp = { room ->
                    probe.calls += room to currentTime
                    if (left-- > 0) throw CatchUpUnresolvedException("unresolved")
                },
                maxFailures = 2,
            )
        scheduler.requestNow("r1")
        advanceTimeBy(200_000)
        runCurrent()
        assertEquals((0L..8L).map { it * 10_000 }, probe.calls.map { it.second })
        assertEquals(0, scheduler.activeRooms)
    }

    @Test
    fun waiterIsReleased_whenJobEndsForReasonOtherThanCancelAll() = runTest {
        val probe = Probe()
        val ownScope =
            kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.test.StandardTestDispatcher(testScheduler) + kotlinx.coroutines.Job())
        val scheduler = RoomSeqCatchUpScheduler(ownScope, hasOpenGap = { true }, catchUp = { probe.calls += it to currentTime })
        val waiter = async(start = CoroutineStart.UNDISPATCHED) { scheduler.requestAndAwait("r1") }
        ownScope.cancel() // 不是 cancelAll：scope 在 job 启动前被取消
        withTimeout(1_000) { waiter.await() }
        assertEquals(0, scheduler.activeRooms)
    }
}
