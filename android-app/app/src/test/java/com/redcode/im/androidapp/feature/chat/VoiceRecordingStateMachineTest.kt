package com.redcode.im.androidapp.feature.chat

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Test

class VoiceRecordingStateMachineTest {
    private fun recording(): VoiceRecordingStateMachine =
        VoiceRecordingStateMachine().also {
            assertEquals(VoiceRecordingCommand.StartRecorder, it.press())
            assertEquals(VoiceRecordingCommand.None, it.onStarted())
        }

    @Test
    fun normalHoldAndReleaseSends() {
        val m = recording()
        assertEquals(VoiceRecordingPhase.Recording, m.phase)
        assertEquals(VoiceRecordingCommand.FinishAndSend, m.release(VoiceReleaseAction.Send))
        assertFalse(m.isActive)
    }

    @Test
    fun releaseOnTranscribeAndCancelTargets() {
        assertEquals(VoiceRecordingCommand.FinishAndTranscribe, recording().release(VoiceReleaseAction.Transcribe))
        assertEquals(VoiceRecordingCommand.CancelRecorder, recording().release(VoiceReleaseAction.Cancel))
    }

    @Test
    fun releaseBeforeRecorderStartedCancelsRecorderOnceItStartsAndLeavesNothingBehind() {
        val m = VoiceRecordingStateMachine()
        assertEquals(VoiceRecordingCommand.StartRecorder, m.press())
        assertEquals(VoiceRecordingCommand.None, m.release(VoiceReleaseAction.Send))
        assertEquals(VoiceRecordingPhase.Starting, m.phase)
        assertEquals(VoiceRecordingCommand.CancelRecorder, m.onStarted())
        assertEquals(VoiceRecordingPhase.Idle, m.phase)
        assertEquals(VoiceRecordingCommand.None, m.release(VoiceReleaseAction.Send))
        assertEquals(VoiceRecordingCommand.None, m.onTick(120_000))
    }

    @Test
    fun cancelWhileStartingAlsoCancelsOnStart() {
        val m = VoiceRecordingStateMachine()
        m.press()
        assertEquals(VoiceRecordingCommand.None, m.cancel())
        assertEquals(VoiceRecordingCommand.CancelRecorder, m.onStarted())
        assertFalse(m.isActive)
    }

    @Test
    fun startedAfterAlreadyIdleIsCancelledDefensively() {
        assertEquals(VoiceRecordingCommand.CancelRecorder, VoiceRecordingStateMachine().onStarted())
    }

    @Test
    fun startFailureResetsSoUserCanRetry() {
        val m = VoiceRecordingStateMachine()
        m.press()
        m.release(VoiceReleaseAction.Send)
        m.onStartFailed()
        assertFalse(m.isActive)
        assertEquals(VoiceRecordingCommand.StartRecorder, m.press())
        assertEquals(VoiceRecordingCommand.None, m.onStarted())
        assertEquals(VoiceRecordingPhase.Recording, m.phase)
    }

    @Test
    fun secondPressWhileActiveIsIgnored() {
        assertEquals(VoiceRecordingCommand.None, recording().press())
    }

    @Test
    fun backOrStopWhileRecordingCancels() {
        val m = recording()
        assertEquals(VoiceRecordingCommand.CancelRecorder, m.cancel())
        assertFalse(m.isActive)
        assertEquals(VoiceRecordingCommand.None, m.cancel())
    }

    @Test
    fun maxDurationAutoFinishesAndSendsOnlyOnce() {
        val m = recording()
        assertEquals(VoiceRecordingCommand.None, m.onTick(59_999))
        assertEquals(VoiceRecordingCommand.FinishAndSend, m.onTick(60_000))
        assertFalse(m.isActive)
        assertEquals(VoiceRecordingCommand.None, m.release(VoiceReleaseAction.Send))
        assertEquals(VoiceRecordingCommand.None, m.onTick(61_000))
    }

    @Test
    fun tickIsIgnoredBeforeRecordingActuallyStarted() {
        val m = VoiceRecordingStateMachine(maxDurationMs = 10)
        m.press()
        assertEquals(VoiceRecordingCommand.None, m.onTick(1_000))
    }

    // region 011 T027 2b：锁定

    @Test
    fun lockedRecordingIgnoresFingerReleaseAndSendsFromButton() {
        val m = recording()
        assertEquals(true, m.lock())
        assertEquals(true, m.isLocked)
        assertEquals(VoiceRecordingCommand.None, m.release(VoiceReleaseAction.Send))
        assertEquals(VoiceRecordingPhase.Recording, m.phase)
        assertEquals(VoiceRecordingCommand.FinishAndSend, m.sendLocked())
        assertFalse(m.isActive)
        assertFalse(m.isLocked)
    }

    @Test
    fun lockedRecordingCanStillCancelOrTranscribe() {
        val cancel = recording().also { it.lock() }
        assertEquals(VoiceRecordingCommand.CancelRecorder, cancel.cancel())
        assertFalse(cancel.isLocked)
        val transcribe = recording().also { it.lock() }
        assertEquals(VoiceRecordingCommand.FinishAndTranscribe, transcribe.release(VoiceReleaseAction.Transcribe))
    }

    @Test
    fun cannotLockBeforeRecorderStartsAndSendLockedNeedsLock() {
        val m = VoiceRecordingStateMachine()
        assertEquals(false, m.lock())
        m.press()
        assertEquals(false, m.lock())
        assertEquals(VoiceRecordingCommand.None, m.onStarted())
        assertEquals(VoiceRecordingCommand.None, m.sendLocked())
        assertEquals(VoiceRecordingCommand.FinishAndSend, m.release(VoiceReleaseAction.Send))
    }

    @Test
    fun lockedRecordingStillAutoSendsAtMaxDurationAndNextPressStartsUnlocked() {
        val m = VoiceRecordingStateMachine(maxDurationMs = 10)
        m.press()
        m.onStarted()
        m.lock()
        assertEquals(VoiceRecordingCommand.FinishAndSend, m.onTick(10))
        assertFalse(m.isLocked)
        assertEquals(VoiceRecordingCommand.StartRecorder, m.press())
        assertFalse(m.isLocked)
    }

    // endregion
}
