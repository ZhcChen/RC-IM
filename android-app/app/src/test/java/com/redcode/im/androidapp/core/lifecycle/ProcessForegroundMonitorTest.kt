package com.redcode.im.androidapp.core.lifecycle

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class ProcessForegroundMonitorTest {
    @Test
    fun countsStartedActivitiesAndIgnoresConfigurationChanges() {
        val monitor = ProcessForegroundMonitor()
        assertFalse(monitor.foreground.value)

        monitor.onActivityStarted()
        assertTrue(monitor.foreground.value)

        // 第二个 Activity 覆盖后第一个 stop，仍在前台
        monitor.onActivityStarted()
        monitor.onActivityStopped(changingConfigurations = false)
        assertTrue(monitor.foreground.value)

        // 旋转：stop(changing) → start，不算切后台
        monitor.onActivityStopped(changingConfigurations = true)
        assertTrue(monitor.foreground.value)
        monitor.onActivityStarted()
        assertTrue(monitor.foreground.value)

        monitor.onActivityStopped(changingConfigurations = false)
        assertFalse(monitor.foreground.value)

        // 多余的 stop 不会使计数为负
        monitor.onActivityStopped(changingConfigurations = false)
        monitor.onActivityStarted()
        assertTrue(monitor.foreground.value)
    }
}
