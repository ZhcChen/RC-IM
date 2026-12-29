package com.redcode.im.androidapp.feature.chat

import java.io.IOException
import java.io.InputStream
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.job
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test

class PastedImageReaderTest {
    @Test
    fun selectsOnlyUriItemsWithoutTextAndKeepsMultipleCandidatesDistinct() {
        val items = listOf(
            null to true,
            "image" to false,
            "text-and-uri" to true,
            "document" to false,
        )
        assertEquals(listOf("image", "document"), pastedImageUriCandidates(items))
        assertEquals(listOf("image"), pastedImageUriCandidates(items.take(3)))
        assertEquals(emptyList<String>(), pastedImageUriCandidates(listOf(null to true, "text-and-uri" to true)))
        assertEquals(listOf("image", "image"), pastedImageUriCandidates(listOf("image" to false, "image" to false)))
    }

    @Test
    fun identifiesImageContentsWithoutTrustingTheNameOrProvider() {
        assertEquals("image/png", pastedImageMime(byteArrayOf(-119, 80, 78, 71, 13, 10, 26, 10)))
        assertEquals("image/jpeg", pastedImageMime(byteArrayOf(-1, -40, -1)))
        assertEquals("image/gif", pastedImageMime("GIF89a".encodeToByteArray()))
        assertEquals("image/webp", pastedImageMime("RIFF0000WEBP".encodeToByteArray()))
        assertEquals("image/heic", pastedImageMime("0000ftypheic".encodeToByteArray()))
        assertEquals(null, pastedImageMime("not an image".encodeToByteArray()))
        assertEquals(null, pastedImageMime(byteArrayOf(-119, 80)))
    }

    @Test
    fun readsAtLimitAndRejectsEmptyAndOversizedContent() = runTest {
        val bytes = ByteArray(8193) { (it % 251).toByte() }
        assertArrayEquals(bytes, readPastedImage(bytes.inputStream(), bytes.size.toLong()))
        assertThrows(PastedImageEmptyException::class.java) {
            kotlinx.coroutines.runBlocking { readPastedImage(ByteArray(0).inputStream(), 10) }
        }
        assertThrows(PastedImageTooLargeException::class.java) {
            kotlinx.coroutines.runBlocking { readPastedImage(bytes.inputStream(), 8192) }
        }
    }

    @Test
    fun propagatesReadFailuresAndRejectsNonProgressingStreams() = runTest {
        for (returnsZero in listOf(false, true)) {
            val stream = object : InputStream() {
                override fun read(): Int = error("not used")
                override fun read(buffer: ByteArray, offset: Int, length: Int): Int {
                    if (returnsZero) return 0
                    throw IOException("unavailable")
                }
            }
            assertThrows(IOException::class.java) {
                kotlinx.coroutines.runBlocking { readPastedImage(stream, 10) }
            }
        }
    }

    @Test
    fun stopsWhenCancelled() {
        assertThrows(CancellationException::class.java) {
            runBlocking {
                val job = coroutineContext.job
                val stream = object : InputStream() {
                    override fun read(): Int = error("not used")
                    override fun read(buffer: ByteArray, offset: Int, length: Int): Int {
                        job.cancel()
                        buffer[offset] = 1
                        return 1
                    }
                }
                readPastedImage(stream, 10)
            }
        }
    }
}
