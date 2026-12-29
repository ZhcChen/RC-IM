package com.redcode.im.androidapp.network

import java.io.File

data class HttpRequest(
    val method: HTTPMethod,
    val url: String,
    val headers: Map<String, String> = emptyMap(),
    val body: String? = null,
    val bodyBytes: ByteArray? = null,
    /** 流式请求体：从文件 [bodyFileOffset] 起读取 [bodyFileLength] 字节，不整体载入内存。 */
    val bodyFile: File? = null,
    val bodyFileOffset: Long = 0L,
    val bodyFileLength: Long = -1L,
    val contentType: String? = null,
    val maxResponseBytes: Long? = null,
    val onBytesWritten: ((Long) -> Unit)? = null,
    /** 大对象上传：使用无进展超时 + 总时长兜底，而不是普通请求的 30s 总调用超时。 */
    val longRunning: Boolean = false,
)

data class HttpResponse(
    val statusCode: Int,
    val body: String,
    val bodyBytes: ByteArray = body.toByteArray(Charsets.UTF_8),
    /** 响应头，键统一为小写。 */
    val headers: Map<String, String> = emptyMap(),
)

interface HttpTransport {
    suspend fun execute(request: HttpRequest): HttpResponse
}
