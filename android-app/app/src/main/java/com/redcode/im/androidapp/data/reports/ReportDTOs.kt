package com.redcode.im.androidapp.data.reports

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

@Serializable
data class ReportAttachmentSignatureRequest(
    val filename: String? = null,
    @SerialName("content_type")
    val contentType: String,
    @SerialName("file_size")
    val fileSize: Long,
)

@Serializable
data class ReportAttachmentSignatureResponse(
    val success: Boolean,
    val message: String = "",
    val key: String? = null,
    val signature: ReportDirectUploadSignature? = null,
)

@Serializable
data class ReportDirectUploadSignature(
    val url: String,
    val method: String = "PUT",
    val headers: Map<String, String> = emptyMap(),
    val key: String? = null,
)

@Serializable
data class ReportAttachmentUploadCommitRequest(
    val key: String,
    @SerialName("file_size")
    val fileSize: Long? = null,
)

@Serializable
data class ReportAttachmentUploadCommitResponse(
    val success: Boolean,
    val message: String = "",
)

@Serializable
data class CreateReportRequest(
    @SerialName("target_type")
    val targetType: String,
    @SerialName("target_id")
    val targetId: String,
    val content: String,
    @SerialName("attachment_keys")
    val attachmentKeys: List<String>,
    /** 019 FR-033：附带最近 20 条聊天记录（false 时不序列化，旧语义不变）。 */
    @SerialName("include_recent_messages")
    val includeRecentMessages: Boolean = false,
    /** 上下文会话：`user` 举报可指定双方共同会话，缺省由服务端取私聊。 */
    @SerialName("room_id")
    val roomId: String? = null,
    /** E2EE / relay_only 运行时由客户端提交的最近消息（≤20 条）；非 E2EE 不传。 */
    @SerialName("context_messages")
    val contextMessages: List<ReportContextMessage>? = null,
)

@Serializable
data class ReportContextMessage(
    @SerialName("message_id")
    val messageId: String,
    @SerialName("sender_id")
    val senderId: String? = null,
    @SerialName("sender_name")
    val senderName: String? = null,
    @SerialName("message_type")
    val messageType: String? = null,
    val text: String? = null,
    @SerialName("created_at")
    val createdAt: String? = null,
    val attachments: List<ReportContextAttachment> = emptyList(),
)

@Serializable
data class ReportContextAttachment(
    val type: String,
    val name: String? = null,
)

@Serializable
data class CreateReportResponse(
    val success: Boolean,
    val message: String = "",
    @SerialName("report_id")
    val reportId: String = "",
)
