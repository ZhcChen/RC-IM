package com.redcode.im.androidapp.data.feedback

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.ui.i18n.AppText

class HttpFeedbackRemoteDataSource(
    private val apiClient: APIClient,
) : FeedbackRemoteDataSource {
    override suspend fun submit(token: String, request: SubmitFeedbackRequest): String {
        val response =
            apiClient.post<SubmitFeedbackRequest, SubmitFeedbackResponse>(
                FeedbackAPIEndpoint.submit,
                request.copy(contact = request.contact?.trim()?.takeIf { it.isNotEmpty() }),
                bearerToken = token,
            )
        require(response.success) { response.message.ifBlank { AppText.string(R.string.g3_feedback_failed) } }
        return response.message.ifBlank { AppText.string(R.string.g3_feedback_success) }
    }

    override suspend fun requestAttachmentSignature(token: String, request: FeedbackAttachmentSignatureRequest): FeedbackAttachmentSignatureResponse =
        apiClient.post(FeedbackAPIEndpoint.attachmentSignature, request, bearerToken = token)

    override suspend fun uploadAttachment(signature: FeedbackDirectUploadSignature, bytes: ByteArray, contentType: String) {
        apiClient.uploadBytes(
            url = signature.url,
            method =
                when (signature.method.uppercase()) {
                    "POST" -> HTTPMethod.POST
                    "PATCH" -> HTTPMethod.PATCH
                    else -> HTTPMethod.PUT
                },
            headers = signature.headers,
            bytes = bytes,
            contentType = contentType,
        )
    }

    override suspend fun commitAttachment(token: String, key: String): FeedbackAttachmentCommitResponse =
        apiClient.post(FeedbackAPIEndpoint.attachmentCommit, FeedbackAttachmentCommitRequest(key), bearerToken = token)
}
