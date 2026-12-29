package com.redcode.im.androidapp.feature.permissions

import org.junit.Assert.assertEquals
import org.junit.Test

class NotificationPermissionAccessTest {
    @Test fun firstClickOnAndroid13RequestsRuntimePermission() {
        assertEquals(NotificationPermissionAction.RequestRuntimePermission, action())
    }

    @Test fun previouslyRequestedPermissionOpensSettingsRatherThanRepeatingDialog() {
        assertEquals(NotificationPermissionAction.OpenSettings, action(requested = true))
    }

    @Test fun existingDenialRationaleOpensSettingsEvenWithoutLocalFlag() {
        assertEquals(NotificationPermissionAction.OpenSettings, action(rationale = true))
    }

    @Test fun grantedRuntimePermissionWithSystemNotificationsDisabledOpensSettings() {
        assertEquals(NotificationPermissionAction.OpenSettings, action(granted = true))
    }

    @Test fun enabledNotificationsCanStillOpenSystemManagement() {
        assertEquals(NotificationPermissionAction.OpenSettings, action(granted = true, enabled = true, requested = true))
    }

    @Test fun preAndroid13DisabledNotificationsGoDirectlyToSettings() {
        for (sdk in listOf(24, 26, 32)) assertEquals(NotificationPermissionAction.OpenSettings, action(sdk = sdk))
    }

    @Test fun preAndroid13EnabledNotificationsOpenManagementWithoutRuntimePermission() {
        assertEquals(NotificationPermissionAction.OpenSettings, action(sdk = 32, enabled = true))
    }

    @Test fun rapidRepeatedClicksDoNothingDuringRequestOrSettingsLaunch() {
        assertEquals(NotificationPermissionAction.None, action(inFlight = true))
        assertEquals(NotificationPermissionAction.None, action(requested = true, inFlight = true))
    }

    @Test fun runtimeDenialCannotBeMaskedByManagerReportingEnabled() {
        assertEquals(NotificationPermissionAction.OpenSettings, action(enabled = true, requested = true))
    }

    private fun action(
        sdk: Int = 33,
        granted: Boolean = false,
        enabled: Boolean = false,
        requested: Boolean = false,
        rationale: Boolean = false,
        inFlight: Boolean = false,
    ) = notificationPermissionAction(sdk, granted, enabled, requested, rationale, inFlight)
}
