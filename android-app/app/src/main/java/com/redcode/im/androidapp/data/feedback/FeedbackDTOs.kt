package com.redcode.im.androidapp.data.feedback

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

@Serializable
data class SubmitFeedbackRequest(
    val content: String,
    val contact: String? = null,
    /** 019 FR-032：`experience` | `feature` | `performance` | `other`。 */
    val category: String? = null,
    @SerialName("attachment_keys")
    val attachmentKeys: List<String>? = null,
    @SerialName("diagnostic_log_key")
    val diagnosticLogKey: String? = null,
    @SerialName("client_info")
    val clientInfo: FeedbackClientInfo? = null,
)

/** `client_info` 只允许这 6 个字段（服务端拒绝其它字段）；不含账号、令牌、手机号。字段不设默认值：APIClient 不编码默认值。 */
@Serializable
data class FeedbackClientInfo(
    @SerialName("app_version")
    val appVersion: String,
    val build: String,
    val platform: String,
    val os: String,
    val model: String,
    val network: String,
)

@Serializable
data class SubmitFeedbackResponse(
    val success: Boolean,
    val message: String = "",
    @SerialName("feedback_id")
    val feedbackId: String? = null,
)

@Serializable
data class FeedbackAttachmentSignatureRequest(
    val purpose: String,
    @SerialName("content_type")
    val contentType: String,
    @SerialName("file_size")
    val fileSize: Long,
    @SerialName("hash_value")
    val hashValue: String,
    /** 2 = sha256。 */
    @SerialName("hash_alg")
    val hashAlg: Int,
)

@Serializable
data class FeedbackDirectUploadSignature(
    val url: String,
    val method: String = "PUT",
    val headers: Map<String, String> = emptyMap(),
    val key: String? = null,
)

@Serializable
data class FeedbackAttachmentSignatureResponse(
    val success: Boolean = true,
    val message: String = "",
    val key: String? = null,
    val signature: FeedbackDirectUploadSignature? = null,
)

@Serializable
data class FeedbackAttachmentCommitRequest(val key: String)

@Serializable
data class FeedbackAttachmentCommitResponse(
    val success: Boolean = true,
    val message: String = "",
    val key: String? = null,
)
