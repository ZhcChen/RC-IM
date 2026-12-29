package com.redcode.im.androidapp.data.reports

import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod

class HttpReportRemoteDataSource(
    private val apiClient: APIClient,
) : ReportRemoteDataSource {
    override suspend fun requestAttachmentSignature(
        file: AttachmentUploadPayload,
        token: String,
    ): ReportAttachmentSignatureResponse =
        apiClient.post(
            ReportAPIEndpoint.signature,
            ReportAttachmentSignatureRequest(
                filename = file.fileName,
                contentType = file.mime ?: "application/octet-stream",
                fileSize = file.size,
            ),
            bearerToken = token,
        )

    override suspend fun uploadAttachment(signature: ReportDirectUploadSignature, bytes: ByteArray, contentType: String?) {
        apiClient.uploadBytes(
            url = signature.url,
            method = signature.method.toHttpMethod(),
            headers = signature.headers,
            bytes = bytes,
            contentType = contentType,
        )
    }

    override suspend fun commitAttachment(key: String, fileSize: Long?, token: String): ReportAttachmentUploadCommitResponse =
        apiClient.post(
            ReportAPIEndpoint.commit,
            ReportAttachmentUploadCommitRequest(key = key, fileSize = fileSize),
            bearerToken = token,
        )

    override suspend fun createReport(request: CreateReportRequest, token: String): CreateReportResponse =
        apiClient.post(ReportAPIEndpoint.create, request, bearerToken = token)

    private fun String.toHttpMethod(): HTTPMethod =
        when (uppercase()) {
            "POST" -> HTTPMethod.POST
            "PATCH" -> HTTPMethod.PATCH
            "DELETE" -> HTTPMethod.DELETE
            else -> HTTPMethod.PUT
        }
}
