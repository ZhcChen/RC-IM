package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.data.media.StorageCategory
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/** 019 FR-031：附件缓存按类别统计与分类清理。 */
class FileResourceCacheCategoryTest {
    @get:Rule
    val folder = TemporaryFolder()

    @Test
    fun categorySizes_groupByExtensionAndClearCategoryOnlyRemovesThatType() =
        runTest {
            val cache = FileResourceCache(folder.newFolder("attachments"))
            cache.put("chat/r1/photo.JPG", ByteArray(10))
            cache.put("chat/r1/shot.webp", ByteArray(5))
            cache.put("chat/r1/clip.mp4", ByteArray(20))
            cache.put("chat/r1/voice-1.m4a", ByteArray(7))
            cache.put("chat/r1/report.pdf", ByteArray(3))
            cache.put("chat/r1/blob", ByteArray(2))

            val sizes = cache.categorySizes()
            assertEquals(15L, sizes[StorageCategory.Image])
            assertEquals(20L, sizes[StorageCategory.Video])
            assertEquals(7L, sizes[StorageCategory.Voice])
            assertEquals(3L, sizes[StorageCategory.File])
            assertEquals(2L, sizes[StorageCategory.Other])
            assertEquals(StorageCategory.entries.toSet(), sizes.keys)

            assertEquals(20L, cache.clearCategory(StorageCategory.Video))
            val after = cache.categorySizes()
            assertEquals(0L, after[StorageCategory.Video])
            assertEquals(15L, after[StorageCategory.Image])
            assertEquals(27L, cache.totalSize())
            // 被清掉的条目视为未缓存，其它照常命中。
            assertEquals(null, cache.get("chat/r1/clip.mp4"))
            assertEquals(10L, cache.get("chat/r1/photo.JPG")?.size)
        }

    @Test
    fun emptyCache_reportsZeroForEveryCategory() =
        runTest {
            val cache = FileResourceCache(folder.root.resolve("missing"))
            assertEquals(StorageCategory.entries.associateWith { 0L }, cache.categorySizes())
            assertEquals(0L, cache.clearCategory(StorageCategory.Image))
        }

    @Test
    fun forFileName_mapsKnownExtensions() {
        assertEquals(StorageCategory.Image, StorageCategory.forFileName("abc.heic"))
        assertEquals(StorageCategory.Voice, StorageCategory.forFileName("abc.opus"))
        assertEquals(StorageCategory.File, StorageCategory.forFileName("abc.docx"))
        assertEquals(StorageCategory.Other, StorageCategory.forFileName("abc.bin"))
        assertEquals(StorageCategory.Other, StorageCategory.forFileName("abc.jpg.tmp"))
    }
}
