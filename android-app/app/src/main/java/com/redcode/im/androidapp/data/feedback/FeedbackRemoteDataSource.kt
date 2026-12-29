package com.redcode.im.androidapp.data.feedback

interface FeedbackRemoteDataSource {
    /** 提交反馈；返回服务端提示文案。 */
    suspend fun submit(token: String, request: SubmitFeedbackRequest): String

    suspend fun requestAttachmentSignature(token: String, request: FeedbackAttachmentSignatureRequest): FeedbackAttachmentSignatureResponse

    suspend fun uploadAttachment(signature: FeedbackDirectUploadSignature, bytes: ByteArray, contentType: String)

    suspend fun commitAttachment(token: String, key: String): FeedbackAttachmentCommitResponse
}
