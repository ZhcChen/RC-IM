package com.redcode.im.androidapp.data.uploads

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

data class UploadPolicy(
    val version: String,
    val maxTotalSizeMb: Int,
    val maxAttachmentsPerMessage: Int,
    val maxSizeMbByPartType: Map<String, Int>,
    val mimeByPartType: Map<String, List<String>>,
    val mimeWhitelist: List<String>,
    val audioOnly: AudioOnlyPolicy,
) {
    fun maxSizeBytes(partType: String): Long? =
        maxSizeMbByPartType[partType]
            ?.coerceAtLeast(1)
            ?.toLong()
            ?.times(MB)

    fun isMimeAllowed(
        partType: String,
        mime: String,
    ): Boolean {
        val normalized = mime.trim().lowercase()
        if (normalized.isEmpty()) return false
        return mimeByPartType[partType].orEmpty().any { it.equals(normalized, ignoreCase = true) }
    }

    fun validationError(
        partType: String,
        mime: String,
        sizeBytes: Long,
    ): String? {
        val maxBytes = maxSizeBytes(partType)
        if (maxBytes != null && sizeBytes > maxBytes) {
            return sizeExceededMessage(partType, maxBytes)
        }
        if (!isMimeAllowed(partType, mime)) {
            return AppText.string(R.string.g3_attachment_type_unsupported)
        }
        return null
    }

    /**
     * 复制/读取前的本地预检（此时还没有 MIME 校验所需的最终类型）：
     * 1. 超过服务端分类型上限 -> 带具体上限的提示（图片开启压缩时跳过，压缩后再按上限校验）；
     * 2. E2EE 附件必须整体加密，超过 [MAX_E2EE_ATTACHMENT_BYTES] -> 明确的加密上限提示。
     * 明文附件走流式/分片上传，不再受设备内存限制，唯一上限是服务端 policy。
     */
    fun preReadError(
        partType: String,
        sizeBytes: Long?,
        willCompressImage: Boolean,
        encryptedUpload: Boolean = false,
    ): String? {
        if (sizeBytes == null) return null
        val maxBytes = maxSizeBytes(partType)
        if (!(willCompressImage && partType == "image") && maxBytes != null && sizeBytes > maxBytes) {
            return sizeExceededMessage(partType, maxBytes)
        }
        if (encryptedUpload && sizeBytes > MAX_E2EE_ATTACHMENT_BYTES) {
            return AppText.string(R.string.attachment_too_large_for_e2ee, MAX_E2EE_ATTACHMENT_BYTES / MB)
        }
        return null
    }

    private fun sizeExceededMessage(
        partType: String,
        maxBytes: Long,
    ): String =
        if (partType == "image") {
            AppText.string(R.string.attachment_image_too_large, maxBytes / MB)
        } else {
            AppText.string(R.string.g3_attachment_too_large, maxBytes / MB)
        }

    companion object {
        private const val MB = 1024L * 1024L

        /**
         * E2EE 附件为单块 AEAD，需要完整明文与密文同时在内存（约 2 倍）；保持原有 100MB 的可靠上限，
         * 超出时明确提示。明文附件走流式分片，不受此限制。
         */
        const val MAX_E2EE_ATTACHMENT_BYTES = 100L * 1024L * 1024L

        fun default(): UploadPolicy =
            UploadPolicy(
                version = "builtin-v2",
                maxTotalSizeMb = 1024,
                maxAttachmentsPerMessage = 10,
                maxSizeMbByPartType =
                    mapOf(
                        "image" to 100,
                        "video" to 100,
                        "audio" to 100,
                        "file" to 100,
                    ),
                mimeByPartType =
                    mapOf(
                        "image" to listOf("image/jpeg", "image/png", "image/gif", "image/webp", "image/heic"),
                        "video" to listOf("video/mp4", "video/quicktime", "video/webm"),
                        "audio" to listOf("audio/mp4", "audio/mpeg", "audio/x-m4a", "audio/wav", "audio/aac"),
                        "file" to
                            listOf(
                                "application/pdf",
                                "application/msword",
                                "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
                                "application/vnd.ms-excel",
                                "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
                                "application/vnd.ms-powerpoint",
                                "application/vnd.openxmlformats-officedocument.presentationml.presentation",
                                "text/plain",
                                "application/zip",
                                "application/x-rar-compressed",
                                "application/x-7z-compressed",
                            ),
                    ),
                mimeWhitelist =
                    listOf(
                        "image/jpeg",
                        "image/png",
                        "image/gif",
                        "image/webp",
                        "image/heic",
                        "video/mp4",
                        "video/quicktime",
                        "video/webm",
                        "audio/mp4",
                        "audio/mpeg",
                        "audio/x-m4a",
                        "audio/wav",
                        "audio/aac",
                        "application/pdf",
                    ),
                audioOnly = AudioOnlyPolicy(enabled = true, forceSingleAttachment = true, allowText = false),
            )
    }
}

data class AudioOnlyPolicy(
    val enabled: Boolean,
    val forceSingleAttachment: Boolean,
    val allowText: Boolean,
)
