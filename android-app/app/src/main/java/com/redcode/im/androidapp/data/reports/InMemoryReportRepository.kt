package com.redcode.im.androidapp.data.reports

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.ui.i18n.AppText
import java.util.UUID

class InMemoryReportRepository : ReportRepository {
    override suspend fun uploadScreenshot(file: AttachmentUploadPayload): String {
        require(file.bytes.isNotEmpty()) { AppText.string(R.string.g3_screenshot_empty) }
        return "reports/mock/${UUID.randomUUID()}.png"
    }

    override suspend fun submit(
        targetType: ReportTargetType,
        targetId: String,
        content: String,
        attachmentKeys: List<String>,
        context: ReportContextOptions,
    ): String {
        require(content.isNotBlank()) { AppText.string(R.string.g3_report_desc_required) }
        require(!reportRequiresScreenshot(context) || attachmentKeys.isNotEmpty()) { AppText.string(R.string.g3_report_screenshot_required) }
        return AppText.string(R.string.report_submitted)
    }
}
