package com.redcode.im.androidapp.feature.chat

import org.junit.Assert.assertEquals
import org.junit.Test

class ChatVoiceRecordingBarTest {
    @Test
    fun elapsedSecondsClampAndHandleNotStarted() {
        assertEquals(0, voiceRecordingElapsedSeconds(null, 5_000L))
        assertEquals(0, voiceRecordingElapsedSeconds(10_000L, 9_000L))
        assertEquals(5, voiceRecordingElapsedSeconds(1_000L, 6_400L))
    }

    @Test
    fun durationFormatsAsMinutesAndPaddedSeconds() {
        assertEquals("0:05", formatVoiceBarDuration(5))
        assertEquals("1:00", formatVoiceBarDuration(60))
        assertEquals("1:09", formatVoiceBarDuration(69))
        assertEquals("0:00", formatVoiceBarDuration(-3))
    }
}
