package com.redcode.im.androidapp.data.feedback

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.flow.StateFlow

class RemoteFeedbackRepository(
    private val remoteDataSource: FeedbackRemoteDataSource,
    private val session: StateFlow<AuthSession?>,
) : FeedbackRepository {
    override suspend fun submit(payload: FeedbackPayload): String {
        val token = requireToken()
        val normalizedContent = payload.content.trim()
        require(normalizedContent.isNotBlank()) { AppText.string(R.string.g3_feedback_empty) }
        require(normalizedContent.length <= FeedbackLimits.MAX_CONTENT_LENGTH) { AppText.string(R.string.g3_feedback_too_long) }
        val keys = payload.attachmentKeys.map(String::trim).filter(String::isNotEmpty).distinct().take(FeedbackLimits.MAX_SCREENSHOTS)
        // 019 起分类走独立字段 `category`，不再拼进正文前缀。
        return remoteDataSource.submit(
            token,
            SubmitFeedbackRequest(
                content = normalizedContent,
                contact = payload.contact?.trim()?.takeIf { it.isNotEmpty() },
                category = payload.category.wire,
                attachmentKeys = keys.takeIf { it.isNotEmpty() },
                diagnosticLogKey = payload.diagnosticLogKey?.takeIf { it.isNotBlank() },
                clientInfo = payload.clientInfo,
            ),
        )
    }

    override suspend fun uploadAttachment(purpose: FeedbackAttachmentPurpose, bytes: ByteArray, contentType: String): String {
        val token = requireToken()
        require(bytes.isNotEmpty()) { AppText.string(R.string.g3_screenshot_empty) }
        require(bytes.size <= purpose.maxBytes) { AppText.string(R.string.v4_019s_feedback_error_too_large) }
        val signature =
            remoteDataSource.requestAttachmentSignature(
                token,
                FeedbackAttachmentSignatureRequest(
                    purpose = purpose.wire,
                    contentType = contentType,
                    fileSize = bytes.size.toLong(),
                    hashValue = FeedbackLimits.sha256Hex(bytes),
                    hashAlg = 2,
                ),
            )
        require(signature.success) { signature.message.ifBlank { AppText.string(R.string.v4_019s_feedback_error_upload) } }
        val descriptor = signature.signature ?: error(AppText.string(R.string.v4_019s_feedback_error_upload))
        val key = signature.key?.takeIf { it.isNotBlank() } ?: descriptor.key?.takeIf { it.isNotBlank() } ?: error(AppText.string(R.string.v4_019s_feedback_error_upload))
        // 对象存储直传失败时错误体是存储服务的 XML，不展示给用户。
        try {
            remoteDataSource.uploadAttachment(descriptor, bytes, contentType)
        } catch (cancelled: kotlinx.coroutines.CancellationException) {
            throw cancelled
        } catch (error: Exception) {
            throw IllegalStateException(AppText.string(R.string.v4_019s_feedback_error_upload), error)
        }
        val commit = remoteDataSource.commitAttachment(token, key)
        require(commit.success) { commit.message.ifBlank { AppText.string(R.string.v4_019s_feedback_error_upload) } }
        return commit.key?.takeIf { it.isNotBlank() } ?: key
    }

    private fun requireToken(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw IllegalStateException(AppText.string(R.string.g3_login_first))
}
