package com.redcode.im.androidapp.core.logging

import android.content.ClipData
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.Process
import androidx.core.content.FileProvider
import com.redcode.im.androidapp.BuildConfig
import java.io.File
import java.net.URI
import java.util.Locale
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * 本地诊断日志的进程级装配：日志目录 `<filesDir>/logs`、文件去处、导出信息与系统分享。
 *
 * 由 `RedCodeApplication.onCreate`（主进程）最早调用 [start]；建目录失败时不启用文件日志，
 * 其它功能不受影响（[current] 为 null，「诊断日志」入口随之隐藏）。
 */
class DiagnosticLogs private constructor(
    private val appContext: Context,
    val directory: File,
    val sink: FileLogSink,
    val exporter: LogExporter,
) {
    /** 用户在应用内选择的语言（`system` / `es` …），由 Application 读到偏好后更新。 */
    @Volatile
    var appLanguage: String? = null

    fun exportInfo(): LogExportInfo =
        LogExportInfo(
            appVersion = BuildConfig.VERSION_NAME,
            buildNumber = BuildConfig.VERSION_CODE,
            edition = BuildConfig.REDCODE_EDITION,
            operatingSystemVersion = "Android ${Build.VERSION.RELEASE} (SDK ${Build.VERSION.SDK_INT})",
            locale = Locale.getDefault().toLanguageTag(),
            apiHost = hostOf(BuildConfig.REDCODE_API_BASE_URL),
            distribution = BuildConfig.REDCODE_DISTRIBUTION,
            appLanguage = appLanguage,
            wsHost = hostOf(BuildConfig.REDCODE_WS_URL),
            deviceManufacturer = Build.MANUFACTURER,
            deviceModel = Build.MODEL,
            deviceBrand = Build.BRAND,
            sdkInt = Build.VERSION.SDK_INT,
            abis = Build.SUPPORTED_ABIS.joinToString(","),
        )

    /**
     * 先把缓冲写完，再在 IO 线程把近 [days] 天日志打包到 `cacheDir/diagnostic-logs/`（只保留这一份），
     * 返回可交给系统分享的 content URI。
     */
    suspend fun exportForShare(days: Int, nowMillis: Long = System.currentTimeMillis()): LogShareFile {
        val count = LogExporter.clampDays(days)
        AppLog.i("log", "export start days=$count")
        return withContext(Dispatchers.IO) {
            try {
                AppLog.flushBlocking(2_000)
                val info = exportInfo()
                val outDir = File(appContext.cacheDir, EXPORT_CACHE_DIR).apply { mkdirs() }
                outDir.listFiles()?.forEach { runCatching { it.delete() } }
                val name = LogExporter.suggestedFileName(info.appVersion, info.buildNumber, nowMillis)
                val target = File(outDir, name)
                val limits = runCatching { SystemLimitsSnapshot.read(appContext) }.getOrNull()
                val extra =
                    limits?.let {
                        listOf(
                            "notification_state: ${it.notificationLine().removePrefix("system ")}",
                            "power_state: ${it.powerLine().removePrefix("limits ")}",
                        )
                    }.orEmpty()
                val selection = exporter.exportZip(count, info, target, extra)
                AppLog.i("log", "export done days=$count files=${selection.files.size} bytes=${selection.totalBytes} zip_bytes=${target.length()}")
                val uri = FileProvider.getUriForFile(appContext, "${appContext.packageName}.fileprovider", target)
                LogShareFile(uri = uri, fileName = name, fileCount = selection.files.size)
            } catch (error: Throwable) {
                AppLog.e("log", "export failed days=$count", error)
                throw error
            }
        }
    }

    companion object {
        const val DIRECTORY_NAME = "logs"
        const val EXPORT_CACHE_DIR = "diagnostic-logs"
        const val ZIP_MIME_TYPE = "application/zip"

        @Volatile
        var current: DiagnosticLogs? = null
            private set

        /** 打开 `<filesDir>/logs`，后台清理过期文件，安装为 [AppLog] 的去处并写一条启动记录。 */
        fun start(context: Context): DiagnosticLogs? {
            current?.let { return it }
            val app = context.applicationContext
            if (BuildConfig.DEBUG) {
                AppLog.mirror = { level, tag, message ->
                    runCatching {
                        when (level) {
                            LogLevel.Debug -> android.util.Log.d("Chatly/$tag", message)
                            LogLevel.Info -> android.util.Log.i("Chatly/$tag", message)
                            LogLevel.Warn -> android.util.Log.w("Chatly/$tag", message)
                            LogLevel.Error -> android.util.Log.e("Chatly/$tag", message)
                        }
                    }
                }
            }
            return runCatching {
                val directory = File(app.filesDir, DIRECTORY_NAME)
                val sink = FileLogSink.open(directory)
                DiagnosticLogs(app, directory, sink, LogExporter(directory)).also {
                    AppLog.install(sink)
                    current = it
                }
            }.getOrNull()
        }

        /** 启动记录：版本、构建号、版本形态、设备、系统版本、语言与 API 主机（不含账号）。 */
        fun logLaunch(processName: String?) {
            val locales =
                runCatching {
                    val list = android.content.res.Resources.getSystem().configuration.locales
                    (0 until list.size()).joinToString(",") { list[it].toLanguageTag() }
                }.getOrDefault("-")
            AppLog.i(
                "app",
                "launch version=${BuildConfig.VERSION_NAME} build=${BuildConfig.VERSION_CODE} " +
                    "edition=${BuildConfig.REDCODE_EDITION} distribution=${BuildConfig.REDCODE_DISTRIBUTION} " +
                    "debug=${BuildConfig.DEBUG} device=\"${Build.MANUFACTURER} ${Build.MODEL}\" brand=${Build.BRAND} " +
                    "android=${Build.VERSION.RELEASE} sdk=${Build.VERSION.SDK_INT} " +
                    "locale=${Locale.getDefault().toLanguageTag()} locales=$locales " +
                    "pid=${Process.myPid()} process=${processName ?: "-"}",
            )
            AppLog.i(
                "app",
                "environment api_host=${hostOf(BuildConfig.REDCODE_API_BASE_URL)} ws_host=${hostOf(BuildConfig.REDCODE_WS_URL)}",
            )
        }

        /** 系统分享面板：`ACTION_SEND` + 只读授权的 content URI。 */
        fun shareIntent(file: LogShareFile, chooserTitle: String): Intent {
            val send =
                Intent(Intent.ACTION_SEND).apply {
                    type = ZIP_MIME_TYPE
                    putExtra(Intent.EXTRA_STREAM, file.uri)
                    putExtra(Intent.EXTRA_SUBJECT, file.fileName.removeSuffix(".zip"))
                    clipData = ClipData.newRawUri(file.fileName, file.uri)
                    addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                }
            return Intent.createChooser(send, chooserTitle).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }

        internal fun hostOf(url: String): String = runCatching { URI(url).host }.getOrNull() ?: "-"
    }
}

/** 一次导出的结果：可分享的 URI、文件名与包含的日志文件数。 */
data class LogShareFile(
    val uri: Uri,
    val fileName: String,
    val fileCount: Int,
)
