package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.crash.CrashLog
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.MediaType.Companion.toMediaTypeOrNull
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody
import okhttp3.RequestBody.Companion.toRequestBody
import okio.Buffer
import okio.BufferedSink
import okio.ForwardingSink
import okio.buffer
import okio.source
import kotlinx.coroutines.suspendCancellableCoroutine
import okhttp3.Call
import okhttp3.Callback
import okhttp3.Response
import java.io.IOException
import java.time.Duration
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

/**
 * 上传专用超时：不设 30s 总调用限制；read/write 作为“无进展”超时
 * （OkHttp 的 read/write 超时按单次阻塞 IO 计，字节有进展即自动重置），另设总时长兜底。
 * 与桌面端 object_transport.dart 的 75s 无进展 / 10min 总超时一致。
 */
data class UploadTimeouts(
    val connect: Duration = Duration.ofSeconds(15),
    val noProgress: Duration = Duration.ofSeconds(75),
    val total: Duration = Duration.ofMinutes(10),
)

class JavaNetHttpTransport(
    private val client: OkHttpClient = defaultOkHttpClient(),
    private val uploadTimeouts: UploadTimeouts = UploadTimeouts(),
    private val crashLog: CrashLog = CrashLog.instance,
    private val diagnostics: NetworkDiagnostics = NetworkDiagnostics.instance,
) : HttpTransport {
    override suspend fun execute(request: HttpRequest): HttpResponse =
        withContext(Dispatchers.IO) {
            val startedAt = System.nanoTime()
            val elapsedMs = { (System.nanoTime() - startedAt) / 1_000_000 }
            try {
                executeInternal(request).also { response ->
                    // 收到任何 HTTP 响应都说明链路通；4xx/5xx 是业务/服务端问题，不算网络失败。
                    diagnostics.recordSuccess(request.method.name, request.url, response.statusCode, elapsedMs())
                    if (response.statusCode >= 400) {
                        logHttpFailure(request.method.name, request.url, "status=${response.statusCode} kind=http", elapsedMs())
                    }
                }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Throwable) {
                diagnostics.recordFailure(request.method.name, request.url, error, elapsedMs())
                logHttpFailure(request.method.name, request.url, "status=- kind=transport", elapsedMs(), error)
                // U5：网络错误路径写入崩溃日志缓冲（凭证脱敏在 U6 上报前统一处理）
                crashLog.append(
                    "Net",
                    "HTTP ${request.method.name} ${request.url} 失败 ${error.javaClass.simpleName}: ${error.message}",
                )
                throw error
            }
        }

    private val uploadClient: OkHttpClient by lazy {
        client.newBuilder()
            .connectTimeout(uploadTimeouts.connect)
            .readTimeout(uploadTimeouts.noProgress)
            .writeTimeout(uploadTimeouts.noProgress)
            .callTimeout(uploadTimeouts.total)
            .build()
    }

    private suspend fun Call.awaitResponse(): Response =
        suspendCancellableCoroutine { cont ->
            cont.invokeOnCancellation { runCatching { cancel() } }
            enqueue(
                object : Callback {
                    override fun onFailure(call: Call, e: IOException) {
                        if (cont.isActive) cont.resumeWith(Result.failure(e))
                    }

                    override fun onResponse(call: Call, response: Response) {
                        if (cont.isActive) cont.resumeWith(Result.success(response)) else response.close()
                    }
                },
            )
        }

    private suspend fun executeInternal(request: HttpRequest): HttpResponse {
        val requestMediaType =
            request.contentType
                ?.takeIf { it.isNotBlank() }
                ?.toMediaTypeOrNull()
                ?: request.headers.entries
                    .firstOrNull { it.key.equals("Content-Type", ignoreCase = true) }
                    ?.value
                    ?.takeIf { it.isNotBlank() }
                    ?.toMediaTypeOrNull()
        val rawBody =
            request.bodyFile?.let { file ->
                FileRangeRequestBody(
                    file = file,
                    offset = request.bodyFileOffset,
                    length = if (request.bodyFileLength >= 0L) request.bodyFileLength else (file.length() - request.bodyFileOffset),
                    mediaType = requestMediaType ?: BINARY_MEDIA_TYPE,
                )
            } ?: request.bodyBytes?.toRequestBody(requestMediaType ?: BINARY_MEDIA_TYPE)
                ?: request.body?.toRequestBody(requestMediaType ?: JSON_MEDIA_TYPE)
        val requestBody =
            rawBody?.let { body ->
                request.onBytesWritten?.let { callback ->
                    ProgressRequestBody(body, callback)
                } ?: body
            }
        val bodyForMethod =
            when {
                request.method == HTTPMethod.GET -> null
                requestBody != null -> requestBody
                request.method == HTTPMethod.POST || request.method == HTTPMethod.PUT || request.method == HTTPMethod.PATCH ->
                    ByteArray(0).toRequestBody(requestMediaType ?: JSON_MEDIA_TYPE)
                else -> null
            }
        val okHttpRequest =
            Request.Builder()
                .url(request.url)
                .also { builder ->
                    request.headers.forEach { (key, value) -> builder.header(key, value) }
                }
                .method(request.method.name, bodyForMethod)
                .build()

        val callClient = if (request.longRunning) uploadClient else client
        return callClient.newCall(okHttpRequest).awaitResponse().use { response ->
            val body = response.body
            val bytes =
                request.maxResponseBytes?.let { maxBytes ->
                    val contentLength = body.contentLength()
                    if (contentLength > maxBytes) {
                        throw NetworkFailure(statusCode = response.code, message = AppText.string(R.string.g4_response_too_large), clientLocalized = true)
                    }
                    body.byteStream().use { stream ->
                        stream.readLimited(maxBytes)
                    }
                } ?: body.bytes()
            HttpResponse(
                statusCode = response.code,
                body = bytes.toString(Charsets.UTF_8),
                bodyBytes = bytes,
                headers = response.headers.toMultimap().mapValues { it.value.firstOrNull().orEmpty() }.mapKeys { it.key.lowercase() },
            )
        }
    }

    /** 流式 GET 到 [destination]，避免大视频/大文件整包进入内存；返回 HTTP 状态码，非 2xx 不落盘。 */
    internal suspend fun downloadToFile(
        url: String,
        destination: java.io.File,
        headers: Map<String, String> = emptyMap(),
        longRunning: Boolean = true,
    ): Int =
        withContext(Dispatchers.IO) {
            val startedAt = System.nanoTime()
            val elapsedMs = { (System.nanoTime() - startedAt) / 1_000_000 }
            val okHttpRequest =
                Request.Builder()
                    .url(url)
                    .also { builder -> headers.forEach { (key, value) -> builder.header(key, value) } }
                    .get()
                    .build()
            val callClient = if (longRunning) uploadClient else client
            try {
                callClient.newCall(okHttpRequest).awaitResponse().use { response ->
                    diagnostics.recordSuccess("GET", url, response.code, elapsedMs())
                    if (response.code !in 200..299) {
                        logHttpFailure("GET", url, "status=${response.code} kind=http", elapsedMs())
                        return@withContext response.code
                    }
                    destination.parentFile?.mkdirs()
                    response.body.byteStream().use { input ->
                        destination.outputStream().use { output ->
                            input.copyTo(output, bufferSize = 64 * 1024)
                        }
                    }
                    response.code
                }
            } catch (error: CancellationException) {
                runCatching { destination.delete() }
                throw error
            } catch (error: Throwable) {
                runCatching { destination.delete() }
                diagnostics.recordFailure("GET", url, error, elapsedMs())
                logHttpFailure("GET", url, "status=- kind=transport", elapsedMs(), error)
                crashLog.append(
                    "Net",
                    "HTTP GET $url 流式下载失败 ${error.javaClass.simpleName}: ${error.message}",
                )
                throw error
            }
        }

    private fun java.io.InputStream.readLimited(maxBytes: Long): ByteArray {
        val buffer = ByteArray(DEFAULT_BUFFER_SIZE)
        val output = java.io.ByteArrayOutputStream()
        var total = 0L
        while (true) {
            val read = read(buffer)
            if (read == -1) break
            total += read
            if (total > maxBytes) {
                throw NetworkFailure(message = AppText.string(R.string.g4_response_too_large))
            }
            output.write(buffer, 0, read)
        }
        return output.toByteArray()
    }

    /** 文件区间请求体：每次 writeTo 重新打开文件，固定内存占用（64KB 缓冲），支持 OkHttp 重放。 */
    private class FileRangeRequestBody(
        private val file: java.io.File,
        private val offset: Long,
        private val length: Long,
        private val mediaType: okhttp3.MediaType,
    ) : RequestBody() {
        override fun contentType() = mediaType

        override fun contentLength() = length

        override fun writeTo(sink: BufferedSink) {
            java.io.FileInputStream(file).use { stream ->
                stream.channel.position(offset)
                val source = stream.source()
                val buffer = Buffer()
                var remaining = length
                while (remaining > 0L) {
                    val read = source.read(buffer, minOf(remaining, CHUNK_BYTES))
                    if (read == -1L) throw IOException("file shorter than expected range")
                    sink.write(buffer, read)
                    remaining -= read
                }
            }
        }

        private companion object {
            const val CHUNK_BYTES = 64L * 1024L
        }
    }

    private class ProgressRequestBody(
        private val delegate: RequestBody,
        private val onBytesWritten: (Long) -> Unit,
    ) : RequestBody() {
        override fun contentType() = delegate.contentType()

        override fun contentLength() = delegate.contentLength()

        override fun writeTo(sink: BufferedSink) {
            val countingSink =
                object : ForwardingSink(sink) {
                    private var written = 0L

                    override fun write(source: Buffer, byteCount: Long) {
                        super.write(source, byteCount)
                        written += byteCount
                        onBytesWritten(written)
                    }
                }
            val bufferedSink = countingSink.buffer()
            delegate.writeTo(bufferedSink)
            bufferedSink.flush()
        }
    }

    private companion object {
        val DEFAULT_TIMEOUT: Duration = Duration.ofSeconds(15)
        val CALL_TIMEOUT: Duration = Duration.ofSeconds(30)
        val JSON_MEDIA_TYPE = "application/json; charset=utf-8".toMediaType()
        val BINARY_MEDIA_TYPE = "application/octet-stream".toMediaType()

        /** 默认 OkHttpClient：固定超时（15s 连接/读写 + 30s 总调用）。测试可注入替代 client。 */
        fun defaultOkHttpClient(): OkHttpClient =
            OkHttpClient
                .Builder()
                .connectTimeout(DEFAULT_TIMEOUT)
                .readTimeout(DEFAULT_TIMEOUT)
                .writeTimeout(DEFAULT_TIMEOUT)
                .callTimeout(CALL_TIMEOUT)
                .build()
    }
}

/**
 * T040：HTTP 失败写进本地诊断日志 `[http]`：方法、主机、路径模板（ID 段为 `:id`，无 query）、状态码、失败类型、耗时。
 * 不记请求/响应体与请求头；取消（协程取消）不算失败、不记录。
 */
internal fun logHttpFailure(
    method: String,
    url: String,
    outcome: String,
    elapsedMs: Long,
    error: Throwable? = null,
) {
    val uri = runCatching { java.net.URI(url) }.getOrNull()
    val host = uri?.host ?: "-"
    val path = com.redcode.im.androidapp.core.logging.LogRedactor.pathTemplate(uri?.rawPath ?: "-")
    com.redcode.im.androidapp.core.logging.AppLog.w(
        "http",
        "fail $method $path host=$host $outcome elapsed_ms=$elapsedMs",
        error = error,
    )
}
