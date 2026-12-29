package com.redcode.im.androidapp.feature.chat

import java.io.ByteArrayInputStream
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** 审查 #11：分享 / 相册图片读取有上限，提供方不给大小时也不会整份无上限读入内存。 */
class PickedImageReadLimitTest {
    private val mb = 1024L * 1024

    @Test
    fun limitRespectsPolicyAndHardCap() {
        assertEquals(20 * mb, pickedImageReadLimit(policyMaxBytes = 20 * mb, willCompress = false))
        assertEquals(PICKED_IMAGE_MAX_READ_BYTES, pickedImageReadLimit(policyMaxBytes = 20 * mb, willCompress = true))
        assertEquals(PICKED_IMAGE_MAX_READ_BYTES, pickedImageReadLimit(policyMaxBytes = null, willCompress = false))
        assertEquals(PICKED_IMAGE_MAX_READ_BYTES, pickedImageReadLimit(policyMaxBytes = 500 * mb, willCompress = false))
    }

    @Test
    fun oversizedStreamWithoutReportedSizeIsRejected() = runTest {
        val error = runCatching { readPastedImage(ByteArrayInputStream(ByteArray(4096)), 1024L) }.exceptionOrNull()
        assertTrue(error is PastedImageTooLargeException)
    }
}
