package com.redcode.im.androidapp.core.logging

import org.junit.Assert.assertEquals
import org.junit.Test

class SystemLimitsSnapshotTest {
    private val restricted =
        SystemLimitsSnapshot(
            sdkInt = 34,
            postNotificationsGranted = false,
            notificationsEnabled = false,
            messageChannelImportance = 0,
            messageChannelGroupBlocked = false,
            interruptionFilter = 2,
            ignoringBatteryOptimizations = false,
            backgroundRestricted = true,
            standbyBucket = 45,
            powerSaveMode = true,
            dataSaverStatus = 3,
        )

    @Test
    fun lines_describeEverySystemLimit() {
        assertEquals(
            "system post_notifications=denied app_notifications=off channel=redcode_messages importance=none " +
                "channel_group_blocked=false dnd=priority",
            restricted.notificationLine(),
        )
        assertEquals(
            "limits battery_optimization=optimized background_restricted=true standby_bucket=restricted power_save=true data_saver=enabled",
            restricted.powerLine(),
        )
        assertEquals(
            listOf(
                "post-notifications-denied",
                "app-notifications-off",
                "message-channel-off",
                "background-restricted",
                "standby-bucket-restricted",
                "battery-optimized",
            ),
            restricted.blockers(),
        )
    }

    @Test
    fun olderSystems_reportNotRequiredOrNa() {
        val legacy =
            SystemLimitsSnapshot(
                sdkInt = 24,
                postNotificationsGranted = null,
                notificationsEnabled = true,
                messageChannelImportance = null,
                messageChannelGroupBlocked = null,
                interruptionFilter = 1,
                ignoringBatteryOptimizations = true,
                backgroundRestricted = null,
                standbyBucket = null,
                powerSaveMode = false,
                dataSaverStatus = 1,
            )
        assertEquals(
            "system post_notifications=not-required app_notifications=on channel=redcode_messages importance=n/a " +
                "channel_group_blocked=unknown dnd=off",
            legacy.notificationLine(),
        )
        assertEquals(emptyList<String>(), legacy.blockers())
        assertEquals("active", SystemLimitsSnapshot.standbyBucketName(10))
        assertEquals("high", SystemLimitsSnapshot.importanceName(4))
        assertEquals("missing", SystemLimitsSnapshot.importanceName(-1))
    }
}
