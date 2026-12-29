package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.data.media.FileResourceCache
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File

class FileResourceCacheTest {
    @get:Rule
    val temporaryFolder = TemporaryFolder()

    @Test
    fun putAndGet_returnsCachedFileForSameKey() =
        runTest {
            val cache = FileResourceCache(temporaryFolder.newFolder("attachments"))
            val bytes = "file-bytes".encodeToByteArray()

            val saved = cache.put(key = "messages/room-1/files/a.txt", bytes = bytes)
            val cached = cache.get(key = "messages/room-1/files/a.txt", expectedSize = bytes.size.toLong())

            assertEquals(saved.localPath, cached?.localPath)
            assertEquals(bytes.toList(), File(saved.localPath).readBytes().toList())
        }

    @Test
    fun get_removesCorruptedSizeMismatch() =
        runTest {
            val cache = FileResourceCache(temporaryFolder.newFolder("attachments"))
            val saved = cache.put(key = "messages/room-1/files/a.txt", bytes = "ok".encodeToByteArray())

            val cached = cache.get(key = "messages/room-1/files/a.txt", expectedSize = 99)

            assertNull(cached)
            assertEquals(false, File(saved.localPath).exists())
        }

    @Test
    fun getOrPut_doesNotCreateFileWhenLoaderFails() =
        runTest {
            val root = temporaryFolder.newFolder("attachments")
            val cache = FileResourceCache(root)

            val error =
                runCatching {
                    cache.getOrPut(key = "messages/room-1/files/a.txt") {
                        error("download failed")
                    }
                }.exceptionOrNull()

            assertEquals("download failed", error?.message)
            assertTrue(root.listFiles().orEmpty().isEmpty())
        }

    @Test
    fun clear_removesAllCachedFiles() =
        runTest {
            val root = temporaryFolder.newFolder("attachments")
            val cache = FileResourceCache(root)
            cache.put(key = "messages/room-1/files/a.txt", bytes = "a".encodeToByteArray())
            cache.put(key = "messages/room-1/files/b.txt", bytes = "b".encodeToByteArray())

            cache.clear()

            assertTrue(root.listFiles().orEmpty().isEmpty())
        }

    @Test
    fun totalSize_sumsCachedFilesAndClearsToZero() =
        runTest {
            val root = temporaryFolder.newFolder("size")
            val cache = FileResourceCache(root)

            assertEquals(0L, cache.totalSize())

            cache.put(key = "messages/room-1/files/a.txt", bytes = "hello".encodeToByteArray())
            cache.put(key = "messages/room-1/files/b.txt", bytes = "world!".encodeToByteArray())
            assertEquals(11L, cache.totalSize())

            cache.clear()
            assertEquals(0L, cache.totalSize())
        }

    @Test
    fun put_evictsOldestDownTo85PercentAndSkipsTmp() =
        runTest {
            val root = temporaryFolder.newFolder("lru")
            val cache = FileResourceCache(root, maxTotalBytes = 100L)
            val tmpFile = File(root, "downloading.tmp").apply { writeBytes(ByteArray(50)) }
            val a = cache.put("messages/r/a.bin", ByteArray(40))
            File(a.localPath).setLastModified(1_000L)
            val b = cache.put("messages/r/b.bin", ByteArray(40))
            File(b.localPath).setLastModified(2_000L)
            val c = cache.put("messages/r/c.bin", ByteArray(40))
            File(c.localPath).setLastModified(3_000L)

            assertEquals(false, File(a.localPath).exists())
            assertTrue(File(b.localPath).exists())
            assertTrue(File(c.localPath).exists())
            assertTrue(tmpFile.exists())
        }

    @Test
    fun allocateTempFileAndPutFile_cachesWithoutDeletingTmpPrematurely() =
        runTest {
            val root = temporaryFolder.newFolder("putfile")
            val cache = FileResourceCache(root, maxTotalBytes = 200L)
            val temp = cache.allocateTempFile()
            val payload = "streamed-video-bytes".encodeToByteArray()
            temp.writeBytes(payload)

            val saved = cache.putFile(key = "messages/r/v.mp4", source = temp, expectedSize = payload.size.toLong())
            temp.delete()

            assertTrue(temp.name.endsWith(".tmp"))
            assertEquals(payload.toList(), File(saved.localPath).readBytes().toList())
        }
}
