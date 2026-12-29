package com.redcode.im.androidapp.data.reports

import com.redcode.im.androidapp.core.model.AttachmentUploadPayload

interface ReportRemoteDataSource {
    suspend fun requestAttachmentSignature(
        file: AttachmentUploadPayload,
        token: String,
    ): ReportAttachmentSignatureResponse

    suspend fun uploadAttachment(signature: ReportDirectUploadSignature, bytes: ByteArray, contentType: String?)

    suspend fun commitAttachment(key: String, fileSize: Long?, token: String): ReportAttachmentUploadCommitResponse

    suspend fun createReport(
        targetType: String,
        targetId: String,
        content: String,
        attachmentKeys: List<String>,
        token: String,
    ): CreateReportResponse =
        createReport(CreateReportRequest(targetType = targetType, targetId = targetId, content = content, attachmentKeys = attachmentKeys), token)

    suspend fun createReport(request: CreateReportRequest, token: String): CreateReportResponse
}
