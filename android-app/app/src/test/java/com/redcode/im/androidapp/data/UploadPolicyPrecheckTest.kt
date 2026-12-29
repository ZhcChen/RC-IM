package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.data.uploads.UploadPolicy
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

/** 单测里 AppText 按简体中文资源解析，断言中的数字即 policy 上限。 */
class UploadPolicyPrecheckTest {
    private val mb = 1024L * 1024L
    private val policy = UploadPolicy.default()

    @Test
    fun builtinDefaults_matchRaisedServerLimits() {
        listOf("image", "video", "audio", "file").forEach { assertEquals(it, 100, policy.maxSizeMbByPartType[it]) }
        assertEquals(1024, policy.maxTotalSizeMb)
        assertEquals(100 * mb, policy.maxSizeBytes("image"))
    }

    @Test
    fun validationError_imageOverLimit_mentionsLimit() {
        val error = policy.validationError("image", "image/jpeg", 101 * mb)
        assertNotNull(error)
        assert(error!!.contains("100")) { error }
        assertNull(policy.validationError("image", "image/jpeg", 100 * mb))
    }

    @Test
    fun validationError_unsupportedMime() {
        assertNotNull(policy.validationError("file", "application/octet-stream", 10))
        assertNull(policy.validationError("file", "application/pdf", 10))
    }

    @Test
    fun preReadError_skipsImageLimitWhenCompressing() {
        assertNull(policy.preReadError("image", 140 * mb, willCompressImage = true))
        val original = policy.preReadError("image", 140 * mb, willCompressImage = false)
        assertNotNull(original)
        assert(original!!.contains("100")) { original }
    }

    @Test
    fun preReadError_plaintextLargeFilesAreNotLimitedByDeviceMemory() {
        // 明文附件走流式分片：只受服务端 policy 约束，不再有 100MB 设备内存上限。
        val big = policy.copy(maxSizeMbByPartType = mapOf("file" to 2048))
        assertNull(big.preReadError("file", 500 * mb, willCompressImage = false))
        assertNull(big.preReadError("file", 2048 * mb, willCompressImage = false))
        assertNotNull(big.preReadError("file", 2049 * mb, willCompressImage = false))
    }

    @Test
    fun preReadError_e2eeAttachmentsKeepWholeFileLimitWithExplicitMessage() {
        val cap = UploadPolicy.MAX_E2EE_ATTACHMENT_BYTES
        assertNull(policy.preReadError("file", cap, willCompressImage = false, encryptedUpload = true))
        val error = policy.preReadError("file", cap + 1, willCompressImage = false, encryptedUpload = true)
        assertNotNull(error)
        assert(error!!.contains("100")) { error }
        // 同样大小的明文文件放行
        // 明文附件不受 E2EE 整块加密上限约束，只受 policy 约束（默认已是 100MB，所以这里用调大后的策略）。
        val big = policy.copy(maxSizeMbByPartType = mapOf("file" to 2048))
        assertNull(big.preReadError("file", cap + 1, willCompressImage = false, encryptedUpload = false))
    }

    @Test
    fun preReadError_unknownSizeIsAllowed() {
        assertNull(policy.preReadError("file", null, willCompressImage = false))
    }

    @Test
    fun preReadError_overServerLimitUsesServerLimit() {
        val small = policy.copy(maxSizeMbByPartType = mapOf("file" to 5))
        val error = small.preReadError("file", 6 * mb, willCompressImage = false)
        assertNotNull(error)
        assert(error!!.contains("5")) { error }
    }
}
