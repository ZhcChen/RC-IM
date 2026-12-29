package com.redcode.im.androidapp.realtime

import com.redcode.im.androidapp.network.ClientUpgradeRequiredException
import kotlin.math.pow

/**
 * 实时连接重连退避：指数增长 + 抖动 + 上限，不设最大次数（016 FR-040，与 iOS 一致）。
 *
 * 第 n 次（从 1 开始）的基准延迟为 `min(initial × multiplier^(n-1), max)`，
 * 再乘以 `[1 - jitter, 1 + jitter]` 内的随机系数，结果不超过 `max`。
 * 默认 1 s 起、×2、上限 30 s、±20%：1, 2, 4, 8, 16, 30, 30… 秒。
 */
data class WebSocketReconnectPolicy(
    val initialDelayMillis: Long = 1_000,
    val multiplier: Double = 2.0,
    val maxDelayMillis: Long = 30_000,
    /** 抖动比例（0～1），避免同一节点下线时大量客户端同时重连。 */
    val jitter: Double = 0.2,
) {
    private val initial = initialDelayMillis.coerceAtLeast(0)
    private val factor = multiplier.coerceAtLeast(1.0)
    private val max = maxDelayMillis.coerceAtLeast(initial)
    private val jitterRatio = jitter.coerceIn(0.0, 1.0)

    /** 第 [attempt] 次重连的基准延迟（毫秒，不含抖动）。指数溢出为无穷时仍取上限。 */
    fun baseDelayMillis(attempt: Int): Long {
        val exponent = (attempt.coerceAtLeast(1) - 1).toDouble()
        val raw = initial * factor.pow(exponent)
        return if (raw.isNaN() || raw >= max) max else raw.toLong()
    }

    /** 第 [attempt] 次重连的延迟（毫秒）。[random] 取 `[0, 1]`，0.5 表示不抖动。 */
    fun delayMillis(attempt: Int, random: Double): Long {
        val unit = random.coerceIn(0.0, 1.0)
        val scale = 1 + jitterRatio * (unit * 2 - 1)
        val value = (baseDelayMillis(attempt) * scale).coerceAtMost(max.toDouble())
        return Math.round(value.coerceAtLeast(0.0))
    }

    companion object {
        val Default = WebSocketReconnectPolicy()
    }
}

/** 立即重连的触发源（诊断日志记录 `reason`）。 */
enum class WebSocketReconnectTrigger(val reason: String) {
    /** 默认网络从不可用恢复为可用。 */
    NetworkRestored("network-restored"),

    /** 默认网络切换到另一条（如 Wi-Fi → 蜂窝），旧连接通常已失效。 */
    NetworkChanged("network-changed"),

    /** App 从后台回到前台。 */
    Foreground("foreground"),
}

/** 刷新访问令牌的结果：实时连接鉴权失败后由上层（AuthRepository）执行刷新。 */
sealed interface AccessTokenRefreshResult {
    /** 刷新成功，携带新的访问令牌。 */
    data class Refreshed(val accessToken: String) : AccessTokenRefreshResult

    /** 刷新令牌无效/已撤销或本地没有会话：停止重连并回到登录。 */
    data object Rejected : AccessTokenRefreshResult

    /** 暂时失败（离线、超时、5xx）：按退避稍后重试，不登出。 */
    data object Failed : AccessTokenRefreshResult
}

/** 握手阶段被服务端以非 101 的 HTTP 状态拒绝（426 另走 [ClientUpgradeRequiredException]）。 */
class WebSocketHandshakeException(
    val statusCode: Int,
    message: String,
    cause: Throwable? = null,
) : Exception(message, cause)

/** 连接断开的分类，决定重连方式。 */
sealed interface WebSocketDisconnectKind {
    /** 服务端优雅停机/重启（1001 Going Away、1012 Service Restart、1013 Try Again Later）：立即重连。 */
    data class ServerRestart(val code: Int) : WebSocketDisconnectKind

    /** 鉴权被拒（握手 401/403、`unauthorized`、设备撤销）：走刷新令牌流程。 */
    data object AuthenticationRejected : WebSocketDisconnectKind

    /** 握手 426：客户端版本过低，停止重连等待升级。 */
    data object UpgradeRequired : WebSocketDisconnectKind

    /** 其它网络错误或关闭：按退避重连。 */
    data object Other : WebSocketDisconnectKind
}

object WebSocketDisconnectClassifier {
    val serverRestartCloseCodes: Set<Int> = setOf(1001, 1012, 1013)

    /** 服务端撤销设备 / 封禁账号后的关闭码（RFC 6455 1008 Policy Violation，`api/src/websocket/mod.rs`）。 */
    const val POLICY_VIOLATION_CLOSE_CODE: Int = 1008

    /**
     * 1008：设备被撤销或账号被封禁，直接走刷新令牌流程（011 T044）——刷新 401 退出为“登录已失效”、403 为“账号已被封禁”，
     * 不再按普通断线退避重连后才在握手阶段发现。
     */
    fun classifyClose(code: Int): WebSocketDisconnectKind =
        when (code) {
            in serverRestartCloseCodes -> WebSocketDisconnectKind.ServerRestart(code)
            POLICY_VIOLATION_CLOSE_CODE -> WebSocketDisconnectKind.AuthenticationRejected
            else -> WebSocketDisconnectKind.Other
        }

    fun classifyFailure(error: Throwable): WebSocketDisconnectKind =
        when {
            error is ClientUpgradeRequiredException -> WebSocketDisconnectKind.UpgradeRequired
            error is WebSocketHandshakeException && error.statusCode == ClientUpgradeRequiredException.HTTP_STATUS ->
                WebSocketDisconnectKind.UpgradeRequired
            error is WebSocketHandshakeException && (error.statusCode == 401 || error.statusCode == 403) ->
                WebSocketDisconnectKind.AuthenticationRejected
            else -> WebSocketDisconnectKind.Other
        }

    /** 服务端 `error` 事件是否表示鉴权失败：`auth` 被拒（`unauthorized`）或设备被撤销。 */
    fun isAuthenticationError(message: String?): Boolean {
        val text = message?.trim().orEmpty()
        if (text.isEmpty()) return false
        if (text.equals("unauthorized", ignoreCase = true)) return true
        return text.contains("设备已被撤销")
    }
}
