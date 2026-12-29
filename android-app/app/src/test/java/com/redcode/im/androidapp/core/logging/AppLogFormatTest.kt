package com.redcode.im.androidapp.core.logging

import java.time.ZoneId
import java.time.ZoneOffset
import java.time.ZonedDateTime
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class AppLogFormatTest {
    private val shanghai = ZoneId.of("Asia/Shanghai")
    private val t0 = ZonedDateTime.of(2026, 11, 23, 10, 21, 16, 340_000_000, shanghai).toInstant().toEpochMilli()

    @After
    fun tearDown() {
        AppLog.install(null)
        AppLog.mirror = null
        AppLog.minLevel = LogLevel.Info
    }

    @Test
    fun lineFormat_matchesDesktop() {
        val line = formatLogLine(LogRecord(t0, LogLevel.Info, "badge", "set count=1 label=1"), shanghai)
        assertEquals("2026-11-23T10:21:16.340+08:00 INFO  [badge] set count=1 label=1", line)
        val warn = formatLogLine(LogRecord(t0, LogLevel.Warn, "realtime", "x"), shanghai)
        assertEquals("2026-11-23T10:21:16.340+08:00 WARN  [realtime] x", warn)
        val error = formatLogLine(LogRecord(t0, LogLevel.Error, "crash", "x"), shanghai)
        assertEquals("2026-11-23T10:21:16.340+08:00 ERROR [crash] x", error)
    }

    @Test
    fun timestamp_utcUsesNumericOffset() {
        assertEquals("2026-11-23T02:21:16.340+00:00", formatLogTimestamp(t0, ZoneOffset.UTC))
        assertEquals("2026-11-22T21:21:16.340-05:00", formatLogTimestamp(t0, ZoneId.of("America/Bogota")))
    }

    @Test
    fun multilineMessage_indentsContinuationLines() {
        val line = formatLogLine(LogRecord(t0, LogLevel.Error, "crash", "boom\r\nat a\nat b"), shanghai)
        assertEquals("2026-11-23T10:21:16.340+08:00 ERROR [crash] boom\n  at a\n  at b", line)
    }

    @Test
    fun appLog_withoutSink_isNoOp_andWithSinkRedacts() {
        AppLog.i("http", "nothing installed")
        val sink = MemoryLogSink(shanghai)
        AppLog.install(sink, clock = { t0 })
        AppLog.d("http", "debug dropped")
        AppLog.w("http", "fail GET https://api.example.com/rooms/123/messages?token=abc", IllegalStateException("password=hunter2"))
        assertEquals(1, sink.records.size)
        val line = sink.lines.single()
        assertTrue(line, line.startsWith("2026-11-23T10:21:16.340+08:00 WARN  [http] fail GET https://api.example.com/rooms/:id/messages?…"))
        assertTrue(line, line.contains("error=IllegalStateException: password=<redacted>"))
        assertFalse(line, line.contains("hunter2"))
        assertFalse(line, line.contains("token=abc"))
    }

    @Test
    fun errorLevel_includesTrimmedStack() {
        val sink = MemoryLogSink(shanghai)
        AppLog.install(sink, clock = { t0 })
        AppLog.e("crash", "uncaught thread=main", RuntimeException("boom"))
        val message = sink.records.single().message
        assertTrue(message.startsWith("uncaught thread=main error=RuntimeException: boom\njava.lang.RuntimeException: boom"))
        assertTrue(message.lines().size <= 42)
    }

    @Test
    fun logId_rendersBlankAsDash() {
        assertEquals("-", logId(null))
        assertEquals("-", logId("  "))
        assertEquals("room-1", logId(" room-1 "))
    }
}
