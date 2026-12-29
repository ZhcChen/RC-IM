package com.redcode.im.androidapp.data.reports

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.flow.StateFlow

class RemoteReportRepository(
    private val remoteDataSource: ReportRemoteDataSource,
    private val session: StateFlow<AuthSession?>,
) : ReportRepository {
    override suspend fun uploadScreenshot(file: AttachmentUploadPayload): String {
        val token = requireToken()
        require(file.bytes.isNotEmpty()) { AppText.string(R.string.g3_screenshot_empty) }
        val signature = remoteDataSource.requestAttachmentSignature(file = file, token = token)
        require(signature.success) { signature.message.ifBlank { AppText.string(R.string.g3_report_screenshot_sign_failed) } }
        val key =
            signature.key
                ?.takeIf { it.isNotBlank() }
                ?: signature.signature?.key?.takeIf { it.isNotBlank() }
                ?: error("上传签名响应缺少 key")
        val descriptor = signature.signature ?: error("上传签名响应缺少上传地址")
        remoteDataSource.uploadAttachment(
            signature = descriptor,
            bytes = file.bytes,
            contentType = file.mime,
        )
        val commit = remoteDataSource.commitAttachment(key = key, fileSize = file.size, token = token)
        require(commit.success) { commit.message.ifBlank { AppText.string(R.string.g3_report_screenshot_commit_failed) } }
        return key
    }

    override suspend fun submit(
        targetType: ReportTargetType,
        targetId: String,
        content: String,
        attachmentKeys: List<String>,
        context: ReportContextOptions,
    ): String {
        val normalizedContent = content.trim()
        require(normalizedContent.isNotBlank()) { AppText.string(R.string.g3_report_desc_required) }
        require(normalizedContent.length <= 500) { AppText.string(R.string.g3_report_desc_too_long) }
        require(!reportRequiresScreenshot(context) || attachmentKeys.isNotEmpty()) { AppText.string(R.string.g3_report_screenshot_required) }
        val response =
            remoteDataSource.createReport(
                request =
                    CreateReportRequest(
                        targetType = targetType.wireName,
                        targetId = targetId.trim(),
                        content = normalizedContent,
                        attachmentKeys = attachmentKeys.distinct(),
                        includeRecentMessages = context.includeRecentMessages,
                        roomId = context.roomId?.trim()?.takeIf { context.includeRecentMessages && it.isNotEmpty() },
                        contextMessages = context.contextMessages?.take(REPORT_CONTEXT_MAX_MESSAGES)?.takeIf { context.includeRecentMessages },
                    ),
                token = requireToken(),
            )
        require(response.success) { response.message.ifBlank { AppText.string(R.string.g3_report_submit_failed) } }
        return response.message.ifBlank { AppText.string(R.string.report_submitted) }
    }

    private fun requireToken(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw IllegalStateException(AppText.string(R.string.g3_login_first))
}
