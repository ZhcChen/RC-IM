package com.redcode.im.androidapp.data.feedback

import java.security.MessageDigest

/** 019 FR-032：反馈分类（服务端取值）。 */
enum class FeedbackCategory(val wire: String) {
    Experience("experience"),
    Feature("feature"),
    Performance("performance"),
    Other("other"),
    ;

    companion object {
        fun fromWire(value: String?): FeedbackCategory? = entries.firstOrNull { it.wire == value }
    }
}

/** 附件用途与大小上限（与服务端一致）。 */
enum class FeedbackAttachmentPurpose(val wire: String, val maxBytes: Long) {
    Screenshot("screenshot", 10L * 1024 * 1024),
    DiagnosticLog("diagnostic_log", 5L * 1024 * 1024),
}

/** 一次反馈提交的内容。 */
data class FeedbackPayload(
    val category: FeedbackCategory,
    val content: String,
    val contact: String? = null,
    val attachmentKeys: List<String> = emptyList(),
    val diagnosticLogKey: String? = null,
    val clientInfo: FeedbackClientInfo? = null,
)

object FeedbackLimits {
    const val MAX_CONTENT_LENGTH = 1000
    const val MAX_SCREENSHOTS = 4

    fun sha256Hex(bytes: ByteArray): String = MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it) }
}

interface FeedbackRepository {
    suspend fun submit(payload: FeedbackPayload): String

    /** 签名 → 直传 → 确认；返回对象 key。 */
    suspend fun uploadAttachment(purpose: FeedbackAttachmentPurpose, bytes: ByteArray, contentType: String): String
}
