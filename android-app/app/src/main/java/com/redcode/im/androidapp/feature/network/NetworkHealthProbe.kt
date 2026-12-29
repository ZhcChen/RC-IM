package com.redcode.im.androidapp.feature.network

import com.redcode.im.androidapp.network.ClientVersionHeaders
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.JavaNetHttpTransport
import com.redcode.im.androidapp.network.NetworkFailureCause
import com.redcode.im.androidapp.network.classifyNetworkFailure
import kotlinx.coroutines.CancellationException

/** 连通性探测结果：可达（2xx）、HTTP 非 2xx、或网络层失败（带归类）。 */
sealed interface HealthProbeResult {
    val durationMs: Long

    data class Reachable(val statusCode: Int, override val durationMs: Long) : HealthProbeResult

    data class HttpError(val statusCode: Int, override val durationMs: Long) : HealthProbeResult

    data class Unreachable(val cause: NetworkFailureCause, override val durationMs: Long) : HealthProbeResult
}

/**
 * 011 T052（AR2）：网络诊断页的主动探测，对 API 服务 `GET /healthz`（匿名、无请求体，对齐 iOS
 * `NetworkConnectivityProbe` 与 macOS 网络诊断）。经 [JavaNetHttpTransport] 发出，结果同时写入“最近请求”。
 * 不带令牌、不经 APIClient（不触发 401 刷新），登录前也能用。
 */
class NetworkHealthProbe(
    private val apiBaseUrl: String,
    private val transport: HttpTransport = JavaNetHttpTransport(),
    private val nanoTime: () -> Long = System::nanoTime,
) {
    val url: String get() = apiBaseUrl.trimEnd('/') + HEALTH_PATH

    suspend fun run(): HealthProbeResult {
        val started = nanoTime()
        fun elapsed() = (nanoTime() - started) / 1_000_000
        return try {
            val response =
                transport.execute(
                    HttpRequest(method = HTTPMethod.GET, url = url, headers = ClientVersionHeaders.headers(), maxResponseBytes = 4_096),
                )
            if (response.statusCode in 200..299) {
                HealthProbeResult.Reachable(response.statusCode, elapsed())
            } else {
                HealthProbeResult.HttpError(response.statusCode, elapsed())
            }
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (error: Exception) {
            HealthProbeResult.Unreachable(classifyNetworkFailure(error), elapsed())
        }
    }

    companion object {
        const val HEALTH_PATH = "/healthz"
    }
}
