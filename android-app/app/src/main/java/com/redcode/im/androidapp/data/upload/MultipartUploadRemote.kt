package com.redcode.im.androidapp.data.upload

import com.redcode.im.androidapp.data.chat.DirectUploadSignature
import java.io.File
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

/** 分片会话：由 initiate 返回，或由 GET session 校验后用于续传。 */
data class MultipartPlan(
    val sessionId: String,
    val key: String,
    val partSize: Long,
    val totalParts: Int,
)

/** GET /uploads/multipart/sessions/:id 的结果；[status] 0=进行中，其它=已结束。 */
data class MultipartSessionState(
    val sessionId: String,
    val key: String,
    val partSize: Long,
    val totalParts: Int,
    val status: Int,
    /** part_number -> etag（服务端已确认的分片）。 */
    val uploadedParts: Map<Int, String>,
)

/**
 * 分片上传所需的远端能力（服务端契约见 docs/reference/api/api-reference.md「分片上传 API」）。
 * 与具体 HTTP 实现解耦，便于用假对象存储做状态机和集成测试。
 */
interface MultipartUploadRemote {
    suspend fun initiateMultipart(
        roomId: String,
        partType: String,
        filename: String?,
        contentType: String?,
        fileSize: Long,
        token: String,
    ): MultipartPlan

    suspend fun getMultipartSession(sessionId: String, token: String): MultipartSessionState?

    suspend fun signMultipartPart(sessionId: String, partNumber: Int, token: String): DirectUploadSignature

    suspend fun commitMultipartPart(sessionId: String, partNumber: Int, etag: String, token: String)

    suspend fun completeMultipart(sessionId: String, parts: List<Pair<Int, String>>, token: String)

    suspend fun abortMultipart(sessionId: String, token: String)

    /**
     * 把文件区间 PUT 到对象存储预签名地址；返回响应头 ETag（分片必需，单文件可为空）。
     * [onProgress] 为本次请求已写出的字节数（重试时从 0 重新计数）。
     */
    suspend fun putFileRange(
        signature: DirectUploadSignature,
        file: File,
        offset: Long,
        length: Long,
        contentType: String?,
        onProgress: (Long) -> Unit,
    ): String?
}

@Serializable
internal data class MultipartInitiateRequestDto(
    @SerialName("part_type") val partType: String,
    val filename: String? = null,
    @SerialName("content_type") val contentType: String? = null,
    @SerialName("file_size") val fileSize: Long,
)

@Serializable
internal data class MultipartInitiateResponseDto(
    val success: Boolean = true,
    val message: String = "",
    val key: String? = null,
    @SerialName("session_id") val sessionId: String? = null,
    @SerialName("part_size") val partSize: Long? = null,
    @SerialName("total_parts") val totalParts: Int? = null,
)

@Serializable
internal data class MultipartSessionInfoDto(
    @SerialName("session_id") val sessionId: String = "",
    @SerialName("object_key") val objectKey: String = "",
    @SerialName("part_size") val partSize: Long = 0,
    @SerialName("total_parts") val totalParts: Int = 0,
    val status: Int = 0,
    @SerialName("uploaded_parts") val uploadedParts: kotlinx.serialization.json.JsonElement? = null,
)

@Serializable
internal data class MultipartSessionResponseDto(
    val success: Boolean = true,
    val message: String = "",
    val session: MultipartSessionInfoDto? = null,
)

@Serializable
internal data class PartSignatureRequestDto(@SerialName("part_number") val partNumber: Int)

@Serializable
internal data class PartSignatureResponseDto(
    val success: Boolean = true,
    val message: String = "",
    val signature: DirectUploadSignature? = null,
)

@Serializable
internal data class PartCommitRequestDto(
    @SerialName("part_number") val partNumber: Int,
    val etag: String,
)

@Serializable
internal data class CompletedPartDto(
    @SerialName("part_number") val partNumber: Int,
    val etag: String,
)

@Serializable
internal data class CompleteMultipartRequestDto(val parts: List<CompletedPartDto>)

@Serializable
internal data class SimpleSuccessResponseDto(
    val success: Boolean = true,
    val message: String = "",
)
