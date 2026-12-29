package com.redcode.im.androidapp.crash

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class InMemoryLogBufferTest {
    @Test
    fun append300_keepsOnlyLast200() {
        val buffer = InMemoryLogBuffer()

        repeat(300) { buffer.append("line-$it") }

        val snapshot = buffer.snapshot()
        assertEquals(200, snapshot.size)
        assertEquals("line-100", snapshot.first())
        assertEquals("line-299", snapshot.last())
    }

    @Test
    fun longLine_truncatedTo512Chars() {
        val buffer = InMemoryLogBuffer()

        buffer.append("a".repeat(600))

        assertEquals(512, buffer.snapshot().single().length)
    }

    @Test
    fun totalBytesOver64KB_truncatedByDroppingOldest() {
        val buffer = InMemoryLogBuffer()

        // 每行截断后 512 字节；300 行远超 64KB，必须淘汰最旧行
        repeat(300) { buffer.append("a".repeat(600)) }

        val snapshot = buffer.snapshot()
        val totalBytes = snapshot.sumOf { it.toByteArray(Charsets.UTF_8).size }
        assertTrue("总字节 $totalBytes 应 ≤ 64KB", totalBytes <= 64 * 1024)
        assertTrue("应淘汰到 200 行以下，实际 ${snapshot.size}", snapshot.size < 200)
    }

    @Test
    fun snapshot_preservesOldestFirstOrder() {
        val buffer = InMemoryLogBuffer()

        buffer.append("first")
        buffer.append("second")
        buffer.append("third")

        assertEquals(listOf("first", "second", "third"), buffer.snapshot())
    }
}
