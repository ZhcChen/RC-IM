package com.redcode.im.androidapp.data.chat

import java.util.concurrent.ConcurrentHashMap
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.isActive
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * 017 实时帧跳号后的补拉调度：每房间同一时刻只有一个补拉流程（单飞）。
 *
 * - [onGap]：先等 [reorderWaitMs]（让乱序帧自己补齐），到点仍有缺口（[hasOpenGap]）才补拉。
 * - [requestNow]：重连 / 回前台 / 打开房间等明确需要追平的场景，不等乱序窗口。
 * - 补拉（[catchUp]）抛异常：按 [backoffMs] 退避后重试，直到成功或被取消；取消异常向上传。
 * - 流程运行（等待或补拉）期间又来的请求只置位“脏”标记，当前轮结束后若仍需要再补一轮，不并发起第二个请求。
 */
class RoomSeqCatchUpScheduler(
    private val scope: CoroutineScope,
    private val hasOpenGap: suspend (String) -> Boolean,
    private val catchUp: suspend (String) -> Unit,
    private val reorderWaitMs: Long = RoomSeq.REORDER_WAIT_MS,
    private val backoffMs: (Int) -> Long = RoomSeq::backoffMs,
    /** 连续失败这么多次后放弃本轮（下一次跳号 / 重连 / 打开房间会重新开始），避免永久失败时一直轮询。 */
    private val maxFailures: Int = 6,
    /** [CatchUpUnresolvedException]（有消息暂时解不出、等降级条件满足）时的稳定重试间隔，不计入 [maxFailures]。 */
    private val steadyRetryMs: Long = 10_000,
    /** 连续 [CatchUpIncompleteException] 这么多次（服务端 has_more 恒真而窗口为空之类）后放弃本轮，成功一次清零。 */
    private val maxIncomplete: Int = RoomSeq.MAX_INCOMPLETE_ROUNDS,
) {
    private class Flight(
        var job: Job? = null,
        var dirtyForce: Boolean = false,
        var dirtyGap: Boolean = false,
        /** [requestAndAwait] 的等待者：下一轮补拉开始时转入 [running]，该轮结束（成败均可）或流程结束时完成。 */
        val waiting: MutableList<CompletableDeferred<Unit>> = mutableListOf(),
        val running: MutableList<CompletableDeferred<Unit>> = mutableListOf(),
    )

    private val lock = Any()
    private val flights = ConcurrentHashMap<String, Flight>()

    /** 单飞用：当前有补拉流程的房间数（测试断言“同一房间只有一个”）。 */
    val activeRooms: Int get() = flights.size

    fun onGap(roomId: String) = start(roomId, force = false)

    fun requestNow(roomId: String) = start(roomId, force = true)

    /**
     * 同 [requestNow]，并等到“这次请求之后的一轮补拉”结束（成功或失败都返回，失败由调度器自己退避重试；
     * 不等退避重试）。用于刷新 / 恢复这类需要补拉完成后再返回、又不能与调度器并发补拉的调用方。
     */
    suspend fun requestAndAwait(roomId: String) {
        if (!scope.isActive) return
        val waiter = CompletableDeferred<Unit>()
        synchronized(lock) {
            val existing = flights[roomId]
            if (existing != null) {
                existing.dirtyForce = true
                existing.waiting += waiter
            } else {
                start(roomId, force = true, waiter = waiter)
            }
        }
        waiter.await()
    }

    /** 账号切换 / 退出登录：丢弃全部进行中的流程。 */
    fun cancelAll() {
        // 锁内取出全部流程与等待者并直接完成：job 可能还没来得及启动（不会进入它自己的 finally），等待者不能挂起。
        val (snapshot, waiters) =
            synchronized(lock) {
                val flightsNow = flights.values.toList().also { flights.clear() }
                val all = flightsNow.flatMap { it.running + it.waiting }
                flightsNow.forEach {
                    it.running.clear()
                    it.waiting.clear()
                }
                flightsNow to all
            }
        snapshot.forEach { it.job?.cancel() }
        waiters.forEach { it.complete(Unit) }
    }

    private fun start(roomId: String, force: Boolean, waiter: CompletableDeferred<Unit>? = null) {
        synchronized(lock) {
            val existing = flights[roomId]
            if (existing != null) {
                if (force) existing.dirtyForce = true else existing.dirtyGap = true
                return
            }
            val flight = Flight()
            if (waiter != null) flight.waiting += waiter
            flights[roomId] = flight
            flight.job =
                scope.launch(start = CoroutineStart.ATOMIC) {
                    try {
                        run(roomId, flight, firstForce = force)
                    } catch (cancelled: CancellationException) {
                        throw cancelled
                    } catch (_: Exception) {
                        // 兜底：补拉流程里任何意外异常都不能冒泡成未捕获异常（会让应用崩溃）；下一次跳号 / 重连 / 打开房间会重新开始。
                    } finally {
                        val toRelease =
                            synchronized(lock) {
                                if (flights[roomId] === flight) flights.remove(roomId)
                                (flight.running + flight.waiting).also {
                                    flight.running.clear()
                                    flight.waiting.clear()
                                }
                            }
                        toRelease.forEach { it.complete(Unit) }
                    }
                }
            // 兜底：无论 job 以何种方式结束（含启动前被取消），都释放它的等待者并摘掉登记。
            flight.job?.invokeOnCompletion {
                val toRelease =
                    synchronized(lock) {
                        flights.remove(roomId, flight)
                        (flight.running + flight.waiting).also {
                            flight.running.clear()
                            flight.waiting.clear()
                        }
                    }
                toRelease.forEach { it.complete(Unit) }
            }
        }
    }

    private suspend fun run(roomId: String, flight: Flight, firstForce: Boolean) {
        var force = firstForce
        var attempt = 0
        var incomplete = 0
        while (true) {
            if (!force) {
                delay(reorderWaitMs)
                if (!gapOpen(roomId)) {
                    if (finishIfIdle(flight, roomId)) return else { force = consumeForce(flight); continue }
                }
            }
            beginRound(flight)
            try {
                catchUp(roomId)
                attempt = 0
                incomplete = 0
                endRound(flight)
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (_: CatchUpUnresolvedException) {
                // 有消息暂时解不出：降级要“次数 + 首次失败满 60 秒”，退避上限（约 28 秒）到不了，
                // 所以改为稳定间隔继续重试直到调用方放弃该条（不抛了）；不计失败次数。网络类错误不走这里，仍按原退避上限放弃。
                endRound(flight)
                attempt = 0
                delay(steadyRetryMs)
                force = true
                continue
            } catch (incompleteRound: CatchUpIncompleteException) {
                // 页数用尽仍落后：不是失败，稍等一个最短退避后再来一轮。
                endRound(flight)
                attempt = 0
                // 连续不完整超过上限：服务端可能 has_more 恒真，每轮 20 请求会形成风暴；放弃本轮，下一次跳号 / 重连 / 打开房间重新开始。
                incomplete = if (incompleteRound.progressed) 0 else incomplete + 1
                if (incomplete >= maxIncomplete) {
                    synchronized(lock) { flights.remove(roomId, flight) }
                    return
                }
                delay(backoffMs(0))
                force = true
                continue
            } catch (_: Exception) {
                endRound(flight)
                if (attempt + 1 >= maxFailures) {
                    synchronized(lock) { flights.remove(roomId, flight) }
                    return
                }
                delay(backoffMs(attempt))
                attempt++
                force = true
                continue
            }
            // 补拉期间又来了请求：强制请求直接再补一轮，跳号请求只在仍有缺口时再补。
            val again =
                synchronized(lock) {
                    val wantForce = flight.dirtyForce
                    val wantGap = flight.dirtyGap
                    flight.dirtyForce = false
                    flight.dirtyGap = false
                    if (!wantForce && !wantGap) {
                        flights.remove(roomId, flight)
                        null
                    } else {
                        wantForce
                    }
                } ?: return
            force = again
            if (!force && !gapOpen(roomId)) {
                if (finishIfIdle(flight, roomId)) return
                force = consumeForce(flight)
            }
        }
    }

    /** 判断是否仍有缺口；查库抛异常时按“仍有缺口”处理（交给补拉与退避），不让异常逃出协程。 */
    private suspend fun gapOpen(roomId: String): Boolean =
        try {
            hasOpenGap(roomId)
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            true
        }

    private fun beginRound(flight: Flight) {
        synchronized(lock) {
            flight.running += flight.waiting
            flight.waiting.clear()
        }
    }

    private fun endRound(flight: Flight) {
        val done = synchronized(lock) { flight.running.toList().also { flight.running.clear() } }
        done.forEach { it.complete(Unit) }
    }

    /** 没有要补的缺口时收尾；收尾瞬间又来了请求则返回 false，让流程继续。 */
    private fun finishIfIdle(flight: Flight, roomId: String): Boolean =
        synchronized(lock) {
            if (flight.dirtyForce || flight.dirtyGap) {
                false
            } else {
                flights.remove(roomId, flight)
                true
            }
        }

    private fun consumeForce(flight: Flight): Boolean =
        synchronized(lock) {
            val wantForce = flight.dirtyForce
            flight.dirtyForce = false
            flight.dirtyGap = false
            wantForce
        }
}

/** 一轮补拉用完页数上限后仍落后：由调度器稍后再来一轮，不算失败（不累计失败次数）。 */
class CatchUpIncompleteException(
    /** 本轮已把连续已同步序号往前推进了（慢但有进展，如服务端每页只给 1 条）：不计入“连续不完整”上限。 */
    val progressed: Boolean = false,
) : Exception("room seq catch-up page limit reached")

/** 本轮有消息暂时解不出（已把其余部分写入并推进到安全位置）：调度器按稳定间隔重试，直到降级条件满足。 */
open class CatchUpUnresolvedException(message: String) : Exception(message)
