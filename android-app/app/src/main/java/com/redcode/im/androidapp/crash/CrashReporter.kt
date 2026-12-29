package com.redcode.im.androidapp.crash

import android.os.Build
import com.redcode.im.androidapp.BuildConfig
import java.io.File
import java.io.IOException
import java.time.Instant
import java.time.ZoneOffset
import java.time.format.DateTimeFormatter
import java.util.Locale
import java.util.UUID
import java.util.concurrent.atomic.AtomicBoolean
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json

/**
 * 崩溃捕获器（U4）：注册全局未捕获异常钩子（链式保留原默认处理器），
 * 崩溃时把崩溃记录同步落盘到 crash-pending 目录（KTD1：崩溃时不直接上传）。
 *
 * 写入失败静默降级（绝不阻断崩溃流程）；随后链式调用旧 handler。
 *
 * JVM 可测试性：crash-pending 目录、崩溃日志门面、设备/版本信息均可注入，
 * 只有默认参数才触碰 android.os / BuildConfig。
 */
class CrashReporter(
    private val crashPendingDirectory: File,
    private val crashLog: CrashLog = CrashLog.instance,
    private val json: Json = CrashReportJson.json,
    private val appVersion: String = defaultAppVersion(),
    private val deviceModel: String = defaultDeviceModel(),
    private val androidSdk: Int = Build.VERSION.SDK_INT,
) {
    private val installed = AtomicBoolean(false)
    private var previousHandler: Thread.UncaughtExceptionHandler? = null

    /**
     * 崩溃回调：构建记录 + 原子落盘，然后链式调用旧 handler。
     * 落盘异常被吞掉，保证崩溃流程不被日志链路再次打断。
     */
    val handler =
        Thread.UncaughtExceptionHandler { thread, throwable ->
            try {
                handleCrash(thread, throwable)
            } catch (_: Throwable) {
                // 写入失败静默降级
            }
            previousHandler?.uncaughtException(thread, throwable)
        }

    /** 注册全局未捕获异常钩子，链式保留 [previousHandler]（默认系统当前默认处理器）。 */
    fun install(previousHandler: Thread.UncaughtExceptionHandler? = Thread.getDefaultUncaughtExceptionHandler()) {
        if (!installed.compareAndSet(false, true)) return
        this.previousHandler = previousHandler
        Thread.setDefaultUncaughtExceptionHandler(handler)
    }

    internal fun handleCrash(thread: Thread, throwable: Throwable) {
        // T040：未捕获异常同时写进本地诊断日志（带栈，经脱敏），并同步落盘后再交给系统处理。
        runCatching {
            com.redcode.im.androidapp.core.logging.AppLog.e("crash", "uncaught thread=${thread.name}", throwable)
            com.redcode.im.androidapp.core.logging.AppLog.flushBlocking(1_500)
        }
        val record = buildCrashRecord(thread, throwable)
        writePendingFile(record)
    }

    internal fun buildCrashRecord(thread: Thread, throwable: Throwable): CrashRecord =
        CrashRecord(
            occurred_at = Instant.now().toString(),
            app_version = truncateToBytes(appVersion, MAX_APP_VERSION_BYTES),
            device_model = truncateToBytes(deviceModel, MAX_DEVICE_MODEL_BYTES),
            android_sdk = androidSdk,
            thread_name = truncateToBytes(thread.name, MAX_THREAD_NAME_BYTES),
            exception_class = truncateToBytes(throwable.javaClass.name, MAX_EXCEPTION_CLASS_BYTES),
            exception_message =
                throwable.message?.let { truncateToBytes(it, MAX_EXCEPTION_MESSAGE_BYTES) },
            stack = truncateToBytes(throwable.stackTraceToString(), MAX_STACK_BYTES),
            log_lines =
                crashLog.buffer
                    .snapshot()
                    .joinToString("\n")
                    .takeIf { it.isNotBlank() }
                    ?.let { truncateToBytes(it, MAX_LOG_LINES_BYTES) },
            current_page = crashLog.currentPage()?.let { truncateToBytes(it, MAX_CURRENT_PAGE_BYTES) },
            media_message_key =
                crashLog.currentMediaMessageKey()?.let { truncateToBytes(it, MAX_MEDIA_MESSAGE_KEY_BYTES) },
        )

    /** 原子落盘：先写临时文件再 rename，进程中途被杀不留半截文件。 */
    internal fun writePendingFile(record: CrashRecord): File {
        val directory = crashPendingDirectory
        if (!directory.isDirectory && !directory.mkdirs()) {
            throw IOException("无法创建崩溃待上报目录: ${directory.path}")
        }
        val timestamp =
            DateTimeFormatter
                .ofPattern(FILE_NAME_TIME_PATTERN, Locale.US)
                .withZone(ZoneOffset.UTC)
                .format(Instant.now())
        val random = UUID.randomUUID().toString().replace("-", "").take(8)
        val target = File(directory, "$timestamp-$random.json")
        val temp = File(directory, "$timestamp-$random.json.tmp")
        temp.writeText(json.encodeToString(record), Charsets.UTF_8)
        if (!temp.renameTo(target)) {
            temp.delete()
            throw IOException("崩溃记录原子重命名失败: ${target.name}")
        }
        return target
    }

    companion object {
        /** 堆栈上限（服务端 MAX_CRASH_STACK_BYTES=64KB）。 */
        const val MAX_STACK_BYTES = 64 * 1024

        /** 日志拼接后上限（服务端 MAX_CRASH_LOG_BYTES=64KB，含 joinToString 分隔符字节）。 */
        const val MAX_LOG_LINES_BYTES = 64 * 1024

        /** 异常消息上限（服务端 MAX_EXCEPTION_MESSAGE_BYTES=16KB）。 */
        const val MAX_EXCEPTION_MESSAGE_BYTES = 16 * 1024

        /** app_version 上限（服务端 MAX_APP_VERSION_BYTES=128）。 */
        const val MAX_APP_VERSION_BYTES = 128

        /** 异常类名上限（服务端 MAX_EXCEPTION_CLASS_BYTES=256）。 */
        const val MAX_EXCEPTION_CLASS_BYTES = 256

        /** 设备型号上限（服务端 MAX_DEVICE_MODEL_BYTES=256）。 */
        const val MAX_DEVICE_MODEL_BYTES = 256

        /** 线程名上限（服务端 MAX_THREAD_NAME_BYTES=256）。 */
        const val MAX_THREAD_NAME_BYTES = 256

        /** 当前页面上限（服务端 MAX_CURRENT_PAGE_BYTES=512）。 */
        const val MAX_CURRENT_PAGE_BYTES = 512

        /** 媒体消息 key 上限（服务端 MAX_MEDIA_MESSAGE_KEY_BYTES=256）。 */
        const val MAX_MEDIA_MESSAGE_KEY_BYTES = 256

        /** 文件名时间戳格式：yyyyMMdd-HHmmss-SSS（UTC）。 */
        const val FILE_NAME_TIME_PATTERN = "yyyyMMdd-HHmmss-SSS"

        private fun defaultAppVersion(): String = "${BuildConfig.VERSION_NAME} (${BuildConfig.VERSION_CODE})"

        private fun defaultDeviceModel(): String = "${Build.MANUFACTURER} ${Build.MODEL}"

        /** 按 UTF-8 字节数截断文本，保留头部（堆栈头部为崩溃点，最有价值）。堆栈与日志等自由文本共用。 */
        internal fun truncateToBytes(text: String, maxBytes: Int): String {
            if (text.toByteArray(Charsets.UTF_8).size <= maxBytes) return text
            var low = 0
            var high = text.length
            while (low < high) {
                val mid = (low + high + 1) ushr 1
                if (text.substring(0, mid).toByteArray(Charsets.UTF_8).size <= maxBytes) {
                    low = mid
                } else {
                    high = mid - 1
                }
            }
            return text.substring(0, low)
        }
    }
}
