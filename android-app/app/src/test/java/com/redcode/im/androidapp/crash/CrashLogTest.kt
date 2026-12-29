package com.redcode.im.androidapp.crash

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class CrashLogTest {
    @Test
    fun append_writesTaggedLineToBuffer() {
        val buffer = InMemoryLogBuffer()
        val log = CrashLog(buffer = buffer, logcatWriter = { _, _ -> })

        log.append("Net", "boom")

        assertEquals(listOf("[Net] boom"), buffer.snapshot())
    }

    @Test
    fun append_delegatesToLogcatWriter() {
        val written = mutableListOf<Pair<String, String>>()
        val log = CrashLog(buffer = InMemoryLogBuffer(), logcatWriter = { tag, message -> written += tag to message })

        log.append("Media", "hello")

        assertEquals(listOf("Media" to "hello"), written)
    }

    @Test
    fun activePageAndMediaKey_settersAreReflected() {
        val log = CrashLog(buffer = InMemoryLogBuffer(), logcatWriter = { _, _ -> })
        assertNull(log.currentPage())
        assertNull(log.currentMediaMessageKey())

        log.setActivePage("chat:room-1")
        log.setActiveMediaKey("messages/r1/att-42")

        assertEquals("chat:room-1", log.currentPage())
        assertEquals("messages/r1/att-42", log.currentMediaMessageKey())

        log.setActivePage(null)
        log.setActiveMediaKey(null)
        assertNull(log.currentPage())
        assertNull(log.currentMediaMessageKey())
    }
}
