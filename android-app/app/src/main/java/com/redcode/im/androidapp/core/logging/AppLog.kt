package com.redcode.im.androidapp.core.logging

import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.util.Locale

/** 日志级别；[label] 写进日志行（左对齐补到 5 位）。 */
enum class LogLevel(val label: String) {
    Debug("DEBUG"),
    Info("INFO"),
    Warn("WARN"),
    Error("ERROR"),
}

/** 一条日志：时间（epoch 毫秒）、级别、模块标签与已脱敏的消息。 */
data class LogRecord(
    val timeMillis: Long,
    val level: LogLevel,
    val tag: String,
    val message: String,
)

/** 日志去处；生产是 [FileLogSink]，测试用 [MemoryLogSink]。 */
interface LogSink {
    /** 不阻塞调用方：实现只入缓冲，异步落盘。 */
    fun write(record: LogRecord)

    /** 异步把缓冲写盘（不等待）。 */
    fun flush()

    /** 同步把缓冲写完，最多等 [timeoutMillis]；崩溃与导出前调用。 */
    fun flushBlocking(timeoutMillis: Long)
}

/** 测试与调试用：只记在内存里。 */
class MemoryLogSink(private val zone: ZoneId = ZoneId.systemDefault()) : LogSink {
    private val items = mutableListOf<LogRecord>()

    val records: List<LogRecord>
        @Synchronized get() = items.toList()

    /** 已写入的日志行（与文件里的格式一致）。 */
    val lines: List<String>
        get() = records.map { formatLogLine(it, zone) }

    @Synchronized
    override fun write(record: LogRecord) {
        items += record
    }

    override fun flush() = Unit

    override fun flushBlocking(timeoutMillis: Long) = Unit
}

/**
 * Android 端本地诊断日志的统一入口（进程级），格式与桌面端（`desktop-flutter/lib/core/logging/`）一致。
 *
 * 没有安装去处（[install]）时所有调用都是空操作：JVM 单测与未初始化的启动阶段不会写文件。
 *
 * 约定：
 * - `tag` 是模块名（`app`、`realtime`、`notify`、`push`、`http`、`lifecycle`、`network`、`power`、`crash`、`log`）；
 * - 消息里**只写 ID、状态、数字**，不写消息正文、token、密码、验证码、手机号、邮箱、签名 URL；
 *   即便误写，[LogRedactor] 也会兜底脱敏。
 */
object AppLog {
    @Volatile
    private var sink: LogSink? = null

    @Volatile
    private var clock: () -> Long = System::currentTimeMillis

    /** 低于该级别的日志直接丢弃。 */
    @Volatile
    var minLevel: LogLevel = LogLevel.Info

    /** 同时输出到 logcat（仅 debug 构建由 Application 打开）；参数为级别、标签、已脱敏消息。 */
    @Volatile
    var mirror: ((LogLevel, String, String) -> Unit)? = null

    val installedSink: LogSink?
        get() = sink

    /** 安装日志去处；传 null 卸载。[clock] 仅测试注入。 */
    fun install(sink: LogSink?, clock: (() -> Long)? = null) {
        this.sink = sink
        this.clock = clock ?: System::currentTimeMillis
    }

    fun d(tag: String, message: String) = log(LogLevel.Debug, tag, message)

    fun i(tag: String, message: String) = log(LogLevel.Info, tag, message)

    fun w(tag: String, message: String, error: Throwable? = null, withStack: Boolean = false) =
        log(LogLevel.Warn, tag, message, error, withStack)

    fun e(tag: String, message: String, error: Throwable? = null, withStack: Boolean = true) =
        log(LogLevel.Error, tag, message, error, withStack)

    fun log(
        level: LogLevel,
        tag: String,
        message: String,
        error: Throwable? = null,
        withStack: Boolean = false,
    ) {
        if (level.ordinal < minLevel.ordinal) return
        val target = sink
        val mirrorTarget = mirror
        if (target == null && mirrorTarget == null) return
        try {
            val text =
                buildString {
                    append(message)
                    if (error != null) {
                        append(" error=").append(error.javaClass.simpleName).append(": ").append(error.message ?: "-")
                        if (withStack) append('\n').append(trimStack(error))
                    }
                }.let(LogRedactor::redact)
            target?.write(LogRecord(clock(), level, tag, text))
            mirrorTarget?.invoke(level, tag, text)
        } catch (_: Throwable) {
            // 日志自身出错绝不能影响业务。
        }
    }

    /** 异步写盘；没有去处时立即返回。 */
    fun flush() {
        runCatching { sink?.flush() }
    }

    /** 同步写盘（崩溃、导出前）。 */
    fun flushBlocking(timeoutMillis: Long = 1_500) {
        runCatching { sink?.flushBlocking(timeoutMillis) }
    }

    /** 栈只保留前 40 行，避免一次异常写出几百行。 */
    internal fun trimStack(error: Throwable, keep: Int = 40): String {
        val lines = error.stackTraceToString().trimEnd().lines()
        if (lines.size <= keep) return lines.joinToString("\n")
        return (lines.take(keep) + "... (${lines.size - keep} more frames)").joinToString("\n")
    }
}

private val timestampFormatter: DateTimeFormatter = DateTimeFormatter.ofPattern("yyyy-MM-dd'T'HH:mm:ss.SSSxxx", Locale.US)

/**
 * 一条日志在文件里的样子（与桌面端相同）：
 *
 * `2026-11-23T14:03:05.123+08:00 INFO  [realtime] state Connecting -> Connected`
 *
 * 时间是本地时间并带时区偏移；多行消息（栈）后续行缩进两格，便于按行 grep。
 */
fun formatLogLine(record: LogRecord, zone: ZoneId = ZoneId.systemDefault()): String {
    val message = record.message.replace("\r\n", "\n").replace("\r", "")
    val indented = if ('\n' in message) message.split('\n').joinToString("\n  ") else message
    return "${formatLogTimestamp(record.timeMillis, zone)} ${record.level.label.padEnd(5)} [${record.tag}] $indented"
}

/** `yyyy-MM-ddTHH:mm:ss.SSS±HH:MM`（本地时间）。 */
fun formatLogTimestamp(timeMillis: Long, zone: ZoneId = ZoneId.systemDefault()): String =
    timestampFormatter.format(Instant.ofEpochMilli(timeMillis).atZone(zone))

/** 日志里的 ID：保留原值（ID 不是隐私数据），空值写 `-`。 */
fun logId(value: Any?): String {
    val text = value?.toString()?.trim().orEmpty()
    return if (text.isEmpty() || text == "null") "-" else text
}
