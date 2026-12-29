package com.redcode.im.androidapp.feature.chat

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertSame
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.io.IOException

class PickedAttachmentCacheTest {
    @get:Rule
    val temporaryFolder = TemporaryFolder()

    @Test
    fun sameNameSelectionsKeepIndependentRetryBytes() {
        val firstBytes = "first image".encodeToByteArray()
        val secondBytes = "different image".encodeToByteArray()
        val first = cachePickedAttachment(temporaryFolder.root, "photo.jpg", firstBytes)
        val second = cachePickedAttachment(temporaryFolder.root, "photo.jpg", secondBytes)

        assertNotEquals(first.absolutePath, second.absolutePath)
        assertEquals("photo.jpg", first.name)
        assertEquals("photo.jpg", second.name)
        assertArrayEquals(firstBytes, first.readBytes())
        assertArrayEquals(secondBytes, second.readBytes())
    }

    @Test
    fun failedWriteRemovesPartialDirectoryAndPreservesExistingFiles() {
        val attachmentRoot = File(temporaryFolder.root, "redcode-attachments").apply { mkdirs() }
        val existingFile = File(attachmentRoot, "existing").apply { mkdirs() }
            .resolve("photo.jpg").apply { writeBytes("existing image".encodeToByteArray()) }
        val existingBytes = existingFile.readBytes()
        val partialBytes = "partial image".encodeToByteArray()
        val writeFailure = IOException("simulated write failure")
        var partialDirectory: File? = null

        val thrown = try {
            cachePickedAttachment(temporaryFolder.root, "photo.jpg", "full image".encodeToByteArray()) { file, _ ->
                partialDirectory = requireNotNull(file.parentFile)
                file.writeBytes(partialBytes)
                throw writeFailure
            }
            throw AssertionError("Expected attachment write to fail")
        } catch (failure: IOException) {
            failure
        }

        assertSame(writeFailure, thrown)
        assertFalse(requireNotNull(partialDirectory).exists())
        assertArrayEquals(existingBytes, existingFile.readBytes())
        assertEquals(listOf("existing"), attachmentRoot.list()?.toList())
    }
}
