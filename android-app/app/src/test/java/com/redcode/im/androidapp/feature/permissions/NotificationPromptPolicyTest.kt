package com.redcode.im.androidapp.feature.permissions

import org.junit.Assert.assertEquals
import org.junit.Test

class NotificationPromptPolicyTest {
    private val day = 24L * 60 * 60 * 1000
    private val now = 100 * day

    private fun decide(
        sdk: Int = 34,
        allowed: Boolean = false,
        appEnabled: Boolean = true,
        requestedBefore: Boolean = false,
        record: NotificationPromptRecord = NotificationPromptRecord(),
        at: Long = now,
        version: Int = 90,
    ) = decideNotificationPrompt(sdk, allowed, appEnabled, requestedBefore, record, at, version)

    @Test
    fun grantedOrAppDisabledNeverPrompts() {
        assertEquals(NotificationPromptDecision.None, decide(allowed = true))
        assertEquals(NotificationPromptDecision.None, decide(appEnabled = false))
    }

    @Test
    fun firstLaunchOnAndroid13RequestsRuntimePermission() {
        assertEquals(NotificationPromptDecision.RequestRuntimePermission, decide())
    }

    @Test
    fun firstLaunchBelowAndroid13OrAlreadyRequestedShowsGuide() {
        assertEquals(NotificationPromptDecision.ShowSettingsGuide, decide(sdk = 32))
        assertEquals(NotificationPromptDecision.ShowSettingsGuide, decide(requestedBefore = true))
    }

    @Test
    fun deniedUserIsNotPromptedWithinCooldownOnSameVersion() {
        val record = NotificationPromptRecord(lastPromptAtMillis = now - 3 * day, lastPromptVersionCode = 90)
        assertEquals(NotificationPromptDecision.None, decide(requestedBefore = true, record = record))
        val almost = NotificationPromptRecord(now - 7 * day + 1, 90)
        assertEquals(NotificationPromptDecision.None, decide(requestedBefore = true, record = almost))
    }

    @Test
    fun guideReturnsAfterSevenDays() {
        val record = NotificationPromptRecord(now - 7 * day, 90)
        assertEquals(NotificationPromptDecision.ShowSettingsGuide, decide(requestedBefore = true, record = record))
    }

    @Test
    fun newVersionAllowsOneMorePromptEvenInsideCooldown() {
        val record = NotificationPromptRecord(now - day, 90)
        assertEquals(NotificationPromptDecision.ShowSettingsGuide, decide(requestedBefore = true, record = record, version = 91))
    }

    @Test
    fun clockGoingBackwardsStaysInCooldown() {
        val record = NotificationPromptRecord(now + 30 * day, 90)
        assertEquals(NotificationPromptDecision.None, decide(requestedBefore = true, record = record))
    }

    @Test
    fun grantedAfterPriorPromptStaysQuiet() {
        val record = NotificationPromptRecord(now - 30 * day, 80)
        assertEquals(NotificationPromptDecision.None, decide(allowed = true, record = record, version = 91))
    }
}
