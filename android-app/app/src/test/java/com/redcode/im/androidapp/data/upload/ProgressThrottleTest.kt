package com.redcode.im.androidapp.data.upload

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ProgressThrottleTest {
    @Test
    fun emitsAtMost12PerSecondEvenForTenThousandUpdates() {
        var clock = 0L
        val emitted = mutableListOf<Long>()
        val throttle = ProgressThrottle(minIntervalMs = 80, now = { clock }) { sent, _ -> emitted += sent }
        // 1 秒内每 0.1ms 一次更新，共 10000 次
        for (i in 1..10_000) {
            clock = i / 10L
            throttle.report(i.toLong(), 100_000L)
        }
        // 1 秒窗口内：<= 1000/80 + 1 次
        assertTrue("emitted=${emitted.size}", emitted.size <= 13)
        assertTrue(emitted.size >= 10)
        assertTrue(emitted.zipWithNext().all { (a, b) -> b > a })
    }

    @Test
    fun finalProgressAlwaysPassesOnceAndIsMonotonic() {
        var clock = 0L
        val emitted = mutableListOf<Pair<Long, Long>>()
        val throttle = ProgressThrottle(minIntervalMs = 80, now = { clock }) { s, t -> emitted += s to t }
        throttle.report(10, 100)
        clock = 10
        throttle.report(50, 100) // 被节流
        throttle.report(30, 100) // 回退值被忽略（单调）
        throttle.report(100, 100) // 最终态立即放行，不受节流
        throttle.report(100, 100) // 不重复
        throttle.report(20, 100)
        assertEquals(listOf(10L to 100L, 100L to 100L), emitted)
    }

    @Test
    fun throttledValueIsEmittedLaterWhenIntervalElapses() {
        var clock = 0L
        val emitted = mutableListOf<Long>()
        val throttle = ProgressThrottle(minIntervalMs = 80, now = { clock }) { s, _ -> emitted += s }
        throttle.report(10, 100)
        clock = 20
        throttle.report(40, 100) // 节流中
        clock = 120
        throttle.report(40, 100) // 间隔已过且值有变化：放行
        assertEquals(listOf(10L, 40L), emitted)
    }

    @Test
    fun valuesAreClampedToTotal() {
        val emitted = mutableListOf<Long>()
        val throttle = ProgressThrottle(minIntervalMs = 0, now = { 0 }) { s, _ -> emitted += s }
        throttle.report(500, 100)
        assertEquals(listOf(100L), emitted)
    }
}
