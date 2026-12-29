package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.auth.SessionEndReason
import com.redcode.im.androidapp.crash.CrashLog
import kotlinx.serialization.SerializationException
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonPrimitive
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

/**
 * 请求头 `X-App-Lang`：服务端错误文案语言随界面语言（T051）——中文界面 `zh`，其余回落 `es`
 * （服务端只认这两个值）。每次请求实时取值，切换语言后立即生效。
 */
internal fun appLangHeaderValue(): String = AppText.serverLanguageHeader()

class APIClient(
    @PublishedApi internal val environment: RedCodeEnvironment,
    @PublishedApi internal val transport: HttpTransport = JavaNetHttpTransport(),
    @PublishedApi internal val json: Json =
        Json {
            ignoreUnknownKeys = true
        },
    @PublishedApi internal val crashLog: CrashLog = CrashLog.instance,
    /**
     * 令牌类 401 的恢复入口（011 T044，对齐 T091）：参数为被拒的访问令牌与“原请求文案表明账号已删除”线索，
     * 返回新令牌则用它重试一次；返回 null 表示不可恢复（会话已按原因结束）。
     */
    private val refreshAccessToken: (suspend (staleToken: String, accountDeletedHint: Boolean) -> String?)? = null,
    /** 收到 426 / 42601 时通知更新控制器显示强制更新（011 T031）。 */
    private val upgradeSignal: ClientUpgradeSignal? = ClientUpgradeSignal.shared,
) {
    suspend inline fun <reified Response : Any> get(
        endpoint: APIEndpoint,
        bearerToken: String? = null,
    ): Response =
        send(endpoint = endpoint, bearerToken = bearerToken, body = null)

    suspend inline fun <reified Body : Any, reified Response : Any> post(
        endpoint: APIEndpoint,
        body: Body,
        bearerToken: String? = null,
    ): Response =
        send(endpoint = endpoint, bearerToken = bearerToken, body = json.encodeToString(body))

    suspend inline fun <reified Body : Any, reified Response : Any> patch(
        endpoint: APIEndpoint,
        body: Body,
        bearerToken: String? = null,
    ): Response =
        send(endpoint = endpoint, bearerToken = bearerToken, body = json.encodeToString(body))

    suspend inline fun <reified Body : Any> postNoResponse(
        endpoint: APIEndpoint,
        body: Body,
        bearerToken: String? = null,
    ) {
        sendNoResponse(endpoint = endpoint, bearerToken = bearerToken, body = json.encodeToString(body))
    }

    suspend inline fun <reified Body : Any> patchNoResponse(
        endpoint: APIEndpoint,
        body: Body,
        bearerToken: String? = null,
    ) {
        sendNoResponse(endpoint = endpoint, bearerToken = bearerToken, body = json.encodeToString(body))
    }

    suspend fun sendNoResponse(
        endpoint: APIEndpoint,
        bearerToken: String? = null,
        body: String? = null,
    ) {
        executeRaw(endpoint = endpoint, bearerToken = bearerToken, body = body)
    }

    suspend fun uploadBytes(
        url: String,
        method: HTTPMethod,
        headers: Map<String, String>,
        bytes: ByteArray,
        contentType: String? = null,
        onProgress: (Long, Long) -> Unit = { _, _ -> },
    ) {
        val uploadHeaders = linkedMapOf<String, String>()
        uploadHeaders += headers
        if (!contentType.isNullOrBlank() && uploadHeaders.keys.none { it.equals("Content-Type", ignoreCase = true) }) {
            uploadHeaders["Content-Type"] = contentType
        }
        val total = bytes.size.toLong().coerceAtLeast(1L)
        val response =
            transport.execute(
                HttpRequest(
                    method = method,
                    url = url,
                    headers = uploadHeaders,
                    bodyBytes = bytes,
                    contentType = contentType,
                    onBytesWritten = { written -> onProgress(written.coerceAtMost(total), total) },
                    longRunning = true,
                ),
            )
        if (response.statusCode !in 200..299) {
            // 对象存储直传 / 下载：响应体是 COS / S3 的 XML 或网关 HTML（含存储桶、签名等内部细节），
            // 不当服务端原文，只保留状态码（T051 审查 F2）。
            throw NetworkFailure(
                statusCode = response.statusCode,
                message = "HTTP ${response.statusCode}",
            )
        }
    }

    /**
     * 流式上传文件区间 [offset, offset+length)；返回响应头（小写键），用于读取分片 ETag。
     * [onProgress] 回调参数为本次请求已写出字节与区间总字节。
     */
    suspend fun uploadFileRange(
        url: String,
        method: HTTPMethod,
        headers: Map<String, String>,
        file: java.io.File,
        offset: Long,
        length: Long,
        contentType: String? = null,
        onProgress: (Long, Long) -> Unit = { _, _ -> },
    ): Map<String, String> {
        val uploadHeaders = linkedMapOf<String, String>()
        uploadHeaders += headers
        if (!contentType.isNullOrBlank() && uploadHeaders.keys.none { it.equals("Content-Type", ignoreCase = true) }) {
            uploadHeaders["Content-Type"] = contentType
        }
        val total = length.coerceAtLeast(1L)
        val response =
            transport.execute(
                HttpRequest(
                    method = method,
                    url = url,
                    headers = uploadHeaders,
                    bodyFile = file,
                    bodyFileOffset = offset,
                    bodyFileLength = length,
                    contentType = contentType,
                    onBytesWritten = { written -> onProgress(written.coerceAtMost(total), total) },
                    longRunning = true,
                ),
            )
        if (response.statusCode !in 200..299) {
            // 对象存储直传 / 下载：响应体是 COS / S3 的 XML 或网关 HTML（含存储桶、签名等内部细节），
            // 不当服务端原文，只保留状态码（T051 审查 F2）。
            throw NetworkFailure(
                statusCode = response.statusCode,
                message = "HTTP ${response.statusCode}",
            )
        }
        return response.headers
    }

    suspend fun downloadBytes(
        url: String,
        headers: Map<String, String> = emptyMap(),
        maxBytes: Long? = null,
        longRunning: Boolean = false,
    ): ByteArray {
        val response =
            transport.execute(
                HttpRequest(
                    method = HTTPMethod.GET,
                    url = url,
                    headers = headers,
                    maxResponseBytes = maxBytes,
                    longRunning = longRunning,
                ),
            )
        if (response.statusCode !in 200..299) {
            // 对象存储直传 / 下载：响应体是 COS / S3 的 XML 或网关 HTML（含存储桶、签名等内部细节），
            // 不当服务端原文，只保留状态码（T051 审查 F2）。
            throw NetworkFailure(
                statusCode = response.statusCode,
                message = "HTTP ${response.statusCode}",
            )
        }
        return response.bodyBytes
    }

    /** 流式下载到 [destination]；底层的 [JavaNetHttpTransport] 直接写文件而不整包缓冲到内存。 */
    suspend fun downloadToFile(
        url: String,
        destination: java.io.File,
        headers: Map<String, String> = emptyMap(),
        longRunning: Boolean = true,
    ) {
        if (transport is JavaNetHttpTransport) {
            val statusCode =
                transport.downloadToFile(
                    url = url,
                    destination = destination,
                    headers = headers,
                    longRunning = longRunning,
                )
            if (statusCode !in 200..299) {
                runCatching { destination.delete() }
                throw NetworkFailure(
                    statusCode = statusCode,
                    message = "HTTP $statusCode",
                )
            }
            return
        }
        val bytes = downloadBytes(url = url, headers = headers, longRunning = longRunning)
        destination.parentFile?.mkdirs()
        destination.writeBytes(bytes)
    }

    suspend inline fun <reified Response : Any> send(
        endpoint: APIEndpoint,
        bearerToken: String? = null,
        body: String? = null,
    ): Response {
        val responseBody = executeRaw(endpoint = endpoint, bearerToken = bearerToken, body = body)
        return try {
            json.decodeFromString(responseBody)
        } catch (error: SerializationException) {
            // U5：网络错误路径写入崩溃日志缓冲
            crashLog.append("Net", "API ${endpoint.method.name} ${endpoint.path} 响应解析失败: ${error.message}")
            throw NetworkFailure(message = AppText.string(R.string.g4_response_parse_failed), cause = error)
        }
    }

    @PublishedApi
    internal suspend fun executeRaw(
        endpoint: APIEndpoint,
        bearerToken: String? = null,
        body: String? = null,
    ): String {
        val headers = linkedMapOf("Accept" to "application/json", "X-App-Lang" to appLangHeaderValue())
        headers += ClientVersionHeaders.headers()
        if (body != null) headers["Content-Type"] = "application/json"
        if (!bearerToken.isNullOrBlank()) headers["Authorization"] = "Bearer $bearerToken"

        var response =
            transport.execute(
                HttpRequest(
                    method = endpoint.method,
                    url = endpoint.url(environment),
                    headers = headers,
                    body = body,
                ),
            )
        // A precise 401 is rejected before the handler mutates state. Never replay ambiguous failures.
        // 只有令牌类 401（无业务码或 40001/40002/40003）才刷新；40004 等业务 401 直接抛出。刷新后只重试一次。
        if (!bearerToken.isNullOrBlank() &&
            SessionEndReason.isTokenRejection(response.statusCode, extractErrorCode(response.body))
        ) {
            val deletedHint = SessionEndReason.isDeletedAccountTokenMessage(extractErrorMessage(response.body))
            val refreshed = refreshAccessToken?.invoke(bearerToken, deletedHint)
            if (!refreshed.isNullOrBlank()) {
                response = transport.execute(
                    HttpRequest(
                        method = endpoint.method,
                        url = endpoint.url(environment),
                        headers = headers + ("Authorization" to "Bearer $refreshed"),
                        body = body,
                    ),
                )
            }
        }
        if (response.statusCode !in 200..299) {
            val message = extractErrorMessage(response.body) ?: "HTTP ${response.statusCode}"
            // U5：网络错误路径写入崩溃日志缓冲
            crashLog.append("Net", "API ${endpoint.method.name} ${endpoint.path} 返回 ${response.statusCode}: $message")
            if (ClientUpgradeRequiredException.matches(response.statusCode, extractErrorCode(response.body))) {
                // 011 FR-052：版本过低，抛出专用类型，并通知更新控制器立即显示强制更新（T031）。
                upgradeSignal?.raise()
                throw ClientUpgradeRequiredException(statusCode = response.statusCode, message = message)
            }
            throw NetworkFailure(
                statusCode = response.statusCode,
                message = message,
                code = extractErrorCode(response.body),
                responseHeaders = response.headers,
                responseBody = response.body,
            )
        }
        return response.body
    }

    /** 服务端错误体 `{"code": 40305, "message": ...}` 的业务码；缺失或非整数时为 null。 */
    fun extractErrorCode(body: String): Int? =
        runCatching {
            val obj = json.parseToJsonElement(body) as? JsonObject ?: return null
            obj["code"]?.jsonPrimitive?.content?.trim()?.toIntOrNull()
        }.getOrNull()

    fun extractErrorMessage(body: String): String? =
        runCatching {
            val element = json.parseToJsonElement(body)
            val obj = element as? JsonObject ?: return null
            listOf("message", "error", "detail")
                .firstNotNullOfOrNull { key ->
                    obj[key]?.jsonPrimitive?.content?.trim()?.takeIf { it.isNotBlank() }
                }
        }.getOrNull()
}
