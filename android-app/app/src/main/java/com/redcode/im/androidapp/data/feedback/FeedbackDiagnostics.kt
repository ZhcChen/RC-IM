package com.redcode.im.androidapp.data.feedback

import android.content.Context
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import android.os.Build
import com.redcode.im.androidapp.BuildConfig
import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.core.logging.DiagnosticLogs
import com.redcode.im.androidapp.core.logging.FeedbackLogPackager
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** 反馈附带的设备信息与诊断日志（019 FR-032）。 */
interface FeedbackDiagnostics {
    fun clientInfo(): FeedbackClientInfo

    /** 已脱敏的 `text/plain` 日志（≤ 5 MB）；本机没有日志时返回 null。 */
    suspend fun diagnosticLog(): ByteArray?
}

object FeedbackClientInfoBuilder {
    private const val MAX_FIELD = 128

    /** 只含契约规定的 6 个字段，每个 ≤ 128 字符。 */
    fun build(appVersion: String, build: Int, osRelease: String, sdkInt: Int, manufacturer: String?, model: String?, network: String): FeedbackClientInfo {
        val device =
            listOfNotNull(manufacturer, model)
                .map(String::trim)
                .filter { it.isNotEmpty() && !it.equals("unknown", ignoreCase = true) }
                .distinct()
                .joinToString(" ")
                .ifEmpty { "unknown" }
        return FeedbackClientInfo(
            appVersion = appVersion.take(MAX_FIELD),
            build = build.toString(),
            platform = "android",
            os = "Android $osRelease (SDK $sdkInt)".take(MAX_FIELD),
            model = device.take(MAX_FIELD),
            network = network.take(MAX_FIELD),
        )
    }
}

class AndroidFeedbackDiagnostics(context: Context) : FeedbackDiagnostics {
    private val appContext = context.applicationContext

    override fun clientInfo(): FeedbackClientInfo =
        FeedbackClientInfoBuilder.build(
            appVersion = BuildConfig.VERSION_NAME,
            build = BuildConfig.VERSION_CODE,
            osRelease = Build.VERSION.RELEASE.orEmpty(),
            sdkInt = Build.VERSION.SDK_INT,
            manufacturer = Build.MANUFACTURER,
            model = Build.MODEL,
            network = networkType(),
        )

    override suspend fun diagnosticLog(): ByteArray? {
        val logs = DiagnosticLogs.current ?: return null
        return withContext(Dispatchers.IO) {
            AppLog.flushBlocking(2_000)
            runCatching { FeedbackLogPackager.build(logs.exporter, logs.exportInfo()) }.getOrNull()?.takeIf { it.isNotEmpty() }
        }
    }

    private fun networkType(): String {
        val manager = appContext.getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return "unknown"
        val caps = runCatching { manager.getNetworkCapabilities(manager.activeNetwork) }.getOrNull() ?: return "none"
        return when {
            caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) -> "wifi"
            caps.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR) -> "cellular"
            caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET) -> "ethernet"
            caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN) -> "vpn"
            else -> "other"
        }
    }
}
