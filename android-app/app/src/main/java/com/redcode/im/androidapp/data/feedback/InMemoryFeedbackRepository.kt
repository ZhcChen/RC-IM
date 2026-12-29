package com.redcode.im.androidapp.data.feedback

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

class InMemoryFeedbackRepository : FeedbackRepository {
    val submissions = mutableListOf<FeedbackPayload>()
    val uploads = mutableListOf<Pair<FeedbackAttachmentPurpose, Int>>()

    override suspend fun submit(payload: FeedbackPayload): String {
        val normalizedContent = payload.content.trim()
        require(normalizedContent.isNotBlank()) { AppText.string(R.string.g3_feedback_empty) }
        require(normalizedContent.length <= FeedbackLimits.MAX_CONTENT_LENGTH) { AppText.string(R.string.g3_feedback_too_long) }
        submissions += payload.copy(content = normalizedContent, contact = payload.contact?.trim()?.takeIf { it.isNotEmpty() })
        return AppText.string(R.string.g3_feedback_success_thanks)
    }

    override suspend fun uploadAttachment(purpose: FeedbackAttachmentPurpose, bytes: ByteArray, contentType: String): String {
        require(bytes.isNotEmpty()) { AppText.string(R.string.g3_screenshot_empty) }
        uploads += purpose to bytes.size
        return "feedbacks/mock/${purpose.wire}-${uploads.size}"
    }
}
