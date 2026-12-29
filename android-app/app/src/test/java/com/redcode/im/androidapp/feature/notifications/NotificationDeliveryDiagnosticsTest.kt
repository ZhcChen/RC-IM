package com.redcode.im.androidapp.feature.notifications

import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class NotificationDeliveryDiagnosticsTest {
    @After
    fun reset() {
        NotificationDeliveryDiagnostics.report(null)
    }

    @Test
    fun blockReasonPrioritisesAppThenSystemThenRuntime() {
        assertEquals(NotificationBlockReason.AppDisabled, notificationBlockReason(false, false, 34, false))
        assertEquals(NotificationBlockReason.SystemDisabled, notificationBlockReason(true, false, 34, true))
        assertEquals(NotificationBlockReason.RuntimePermissionDenied, notificationBlockReason(true, true, 34, false))
        assertNull(notificationBlockReason(true, true, 34, true))
    }

    @Test
    fun runtimePermissionIsIgnoredBelowAndroid13() {
        assertNull(notificationBlockReason(true, true, 32, false))
    }

    @Test
    fun systemBlockIsRecordedForSettingsAndLoggedOnlyOnChange() {
        assertTrue(NotificationDeliveryDiagnostics.report(NotificationBlockReason.SystemDisabled))
        assertFalse(NotificationDeliveryDiagnostics.report(NotificationBlockReason.SystemDisabled))
        assertEquals(NotificationBlockReason.SystemDisabled, NotificationDeliveryDiagnostics.systemBlockedReason.value)
        assertTrue(NotificationDeliveryDiagnostics.report(null))
        assertNull(NotificationDeliveryDiagnostics.systemBlockedReason.value)
    }

    @Test
    fun userChoiceToDisableInAppIsNotShownAsSystemProblem() {
        NotificationDeliveryDiagnostics.report(NotificationBlockReason.AppDisabled)
        assertNull(NotificationDeliveryDiagnostics.systemBlockedReason.value)
    }
}
