package com.redcode.im.androidapp.data.reports

import com.redcode.im.androidapp.core.model.AttachmentUploadPayload

enum class ReportTargetType(val wireName: String) {
    User("user"),
    Room("room"),
}

/**
 * 019 FR-033：举报附带最近聊天记录的选项。[includeRecentMessages] 为 true 时截图可选（服务端取不到共同会话会回 400）；
 * [contextMessages] 只在 E2EE / relay_only 运行时由客户端从本地缓存组装。
 */
data class ReportContextOptions(
    val includeRecentMessages: Boolean = false,
    val roomId: String? = null,
    val contextMessages: List<ReportContextMessage>? = null,
)

interface ReportRepository {
    suspend fun uploadScreenshot(file: AttachmentUploadPayload): String

    suspend fun submit(
        targetType: ReportTargetType,
        targetId: String,
        content: String,
        attachmentKeys: List<String>,
    ): String = submit(targetType, targetId, content, attachmentKeys, ReportContextOptions())


    suspend fun submit(
        targetType: ReportTargetType,
        targetId: String,
        content: String,
        attachmentKeys: List<String>,
        context: ReportContextOptions,
    ): String
}

/** 截图是否必填：未勾选附带记录时 user / room 举报至少 1 张。 */
fun reportRequiresScreenshot(context: ReportContextOptions): Boolean = !context.includeRecentMessages

/** 最近消息上限与单条正文上限（与服务端一致）。 */
const val REPORT_CONTEXT_MAX_MESSAGES = 20
const val REPORT_CONTEXT_MAX_TEXT = 2000
const val REPORT_CONTEXT_MAX_ATTACHMENTS = 10
