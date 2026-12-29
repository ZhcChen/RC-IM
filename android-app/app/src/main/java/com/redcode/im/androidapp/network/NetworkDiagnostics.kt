package com.redcode.im.androidapp.network

import java.net.URI
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.TimeZone
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

/** 一次网络请求的结果记录。只含方法、主机、路径（不含查询串）、状态码、耗时与脱敏后的错误。 */
data class NetworkDiagnosticEvent(
    val timeMillis: Long,
    val method: String,
    val host: String,
    val path: String,
    val durationMs: Long,
    val statusCode: Int? = null,
    val cause: NetworkFailureCause? = null,
    val detail: String? = null,
) {
    val succeeded: Boolean get() = cause == null
}

/** 生成诊断报告所需的环境信息，生产环境由 [DiagnosticsEnvironment.current] 提供，测试直接构造。 */
data class DiagnosticsEnvironment(
    val appVersionName: String,
    val appVersionCode: Int,
    val androidRelease: String,
    val sdkInt: Int,
    val deviceModel: String,
    val apiHost: String,
    /** 系统代理的说明，只含“已设置 host:port”或“未设置”，不含凭据。 */
    val proxy: String,
    val nowMillis: Long,
    val timeZoneId: String,
) {
    companion object {
        /** 读取当前环境；不读取账号、令牌或任何聊天内容。 */
        fun current(
            appVersionName: String,
            appVersionCode: Int,
            apiBaseUrl: String,
        ): DiagnosticsEnvironment =
            DiagnosticsEnvironment(
                appVersionName = appVersionName,
                appVersionCode = appVersionCode,
                androidRelease = runCatching { android.os.Build.VERSION.RELEASE }.getOrNull() ?: "?",
                sdkInt = runCatching { android.os.Build.VERSION.SDK_INT }.getOrNull() ?: 0,
                deviceModel = runCatching { "${android.os.Build.MANUFACTURER} ${android.os.Build.MODEL}" }.getOrNull() ?: "?",
                apiHost = runCatching { URI(apiBaseUrl).host }.getOrNull() ?: "?",
                proxy = describeSystemProxy(),
                nowMillis = System.currentTimeMillis(),
                timeZoneId = TimeZone.getDefault().id,
            )

        private fun describeSystemProxy(): String {
            val host = System.getProperty("https.proxyHost") ?: System.getProperty("http.proxyHost")
            val port = System.getProperty("https.proxyPort") ?: System.getProperty("http.proxyPort")
            return if (host.isNullOrBlank()) AppText.string(R.string.not_set) else AppText.string(R.string.g4_proxy_set, "$host${port?.let { ":$it" } ?: ""}")
        }
    }
}

/**
 * 最近网络请求的进程内记录（环形缓冲，默认 40 条，线程安全），供“网络诊断”对话框展示与复制。
 * 不保存请求体、响应体、令牌；detail 已脱敏。生产代码使用 [instance]，JVM 单测各自构造。
 */
class NetworkDiagnostics(
    val capacity: Int = DEFAULT_CAPACITY,
) {
    private val lock = Any()
    private val events = ArrayDeque<NetworkDiagnosticEvent>()

    fun recordSuccess(
        method: String,
        url: String,
        statusCode: Int,
        durationMs: Long,
        nowMillis: Long = System.currentTimeMillis(),
    ) = add(event(nowMillis, method, url, durationMs, statusCode = statusCode))

    fun recordFailure(
        method: String,
        url: String,
        error: Throwable,
        durationMs: Long,
        nowMillis: Long = System.currentTimeMillis(),
    ) = add(
        event(
            nowMillis,
            method,
            url,
            durationMs,
            cause = classifyNetworkFailure(error),
            detail = sanitizeNetworkDetail(error),
        ),
    )

    fun snapshot(): List<NetworkDiagnosticEvent> = synchronized(lock) { events.toList() }

    fun lastFailure(): NetworkDiagnosticEvent? = snapshot().lastOrNull { !it.succeeded }

    /** 生成可复制的诊断文本，不含账号、密码、令牌与聊天内容。 */
    fun buildReport(env: DiagnosticsEnvironment): String {
        val recent = snapshot()
        val timeFormat =
            SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss'Z'", Locale.US).apply { timeZone = TimeZone.getTimeZone("UTC") }
        return buildString {
            appendLine(AppText.string(R.string.g4_diag_title))
            appendLine(AppText.string(R.string.g4_diag_time_utc, timeFormat.format(Date(env.nowMillis))))
            appendLine(AppText.string(R.string.g4_diag_app_version, env.appVersionName, env.appVersionCode))
            appendLine(AppText.string(R.string.g4_diag_system, env.androidRelease, env.sdkInt, env.deviceModel))
            appendLine(AppText.string(R.string.g4_diag_timezone, env.timeZoneId))
            appendLine(AppText.string(R.string.g4_diag_api_host, env.apiHost))
            appendLine(AppText.string(R.string.g4_diag_proxy, env.proxy))
            appendLine(AppText.string(R.string.g4_diag_recent, recent.size))
            if (recent.isEmpty()) appendLine("  " + AppText.string(R.string.g4_diag_no_records))
            for (event in recent.asReversed()) {
                val status = if (event.succeeded) "HTTP ${event.statusCode}" else AppText.string(R.string.g4_diag_failed_status, event.cause!!.label)
                appendLine(
                    "  ${timeFormat.format(Date(event.timeMillis))} ${event.method} ${event.host}${event.path} → $status ${event.durationMs}ms",
                )
                event.detail?.let { appendLine("      $it") }
            }
        }
    }

    private fun add(event: NetworkDiagnosticEvent) {
        synchronized(lock) {
            events.addLast(event)
            while (events.size > capacity) events.removeFirst()
        }
    }

    private fun event(
        nowMillis: Long,
        method: String,
        url: String,
        durationMs: Long,
        statusCode: Int? = null,
        cause: NetworkFailureCause? = null,
        detail: String? = null,
    ): NetworkDiagnosticEvent {
        val (host, path) = hostAndPath(url)
        return NetworkDiagnosticEvent(nowMillis, method, host, path, durationMs, statusCode, cause, detail)
    }

    private fun hostAndPath(url: String): Pair<String, String> {
        val uri = runCatching { URI(url) }.getOrNull()
        val host = uri?.host ?: "?"
        val path = (uri?.rawPath ?: "").ifEmpty { "/" }
        return host to path
    }

    companion object {
        const val DEFAULT_CAPACITY = 40

        /** 全局单例，传输层统一埋点。 */
        val instance = NetworkDiagnostics()
    }
}
