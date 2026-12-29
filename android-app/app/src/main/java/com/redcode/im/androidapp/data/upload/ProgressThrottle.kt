package com.redcode.im.androidapp.data.upload

/**
 * 进度节流：限制回调频率（默认最小间隔 80ms，约 12 次/秒），且保证单调不回退。
 * 最终态（sent >= total）总是放行且只放行一次。线程安全。
 */
class ProgressThrottle(
    private val minIntervalMs: Long = 80L,
    private val now: () -> Long = System::currentTimeMillis,
    private val sink: (sent: Long, total: Long) -> Unit,
) {
    private var lastEmitAt = Long.MIN_VALUE
    private var highWater = -1L
    private var lastEmitted = -1L
    private var finished = false

    @Synchronized
    fun report(sent: Long, total: Long) {
        if (finished) return
        highWater = maxOf(sent, highWater).coerceAtMost(total.coerceAtLeast(0L))
        val isFinal = total > 0 && highWater >= total
        val t = now()
        if (!isFinal) {
            if (highWater == lastEmitted) return
            if (lastEmitAt != Long.MIN_VALUE && t - lastEmitAt < minIntervalMs) return
        }
        lastEmitAt = t
        lastEmitted = highWater
        if (isFinal) finished = true
        sink(highWater, total)
    }
}
