package com.redcode.im.androidapp.core.logging

import java.io.File
import java.io.FileOutputStream
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.TimeUnit

/** 日志文件名：`chatly-YYYY-MM-DD.log`，单日超限轮转出的旧段为 `chatly-YYYY-MM-DD.1.log`。 */
val logFileNamePattern = Regex("""^chatly-(\d{4})-(\d{2})-(\d{2})(?:\.(\d+))?\.log$""")

/** 日志文件名里的日期（本地日期）。 */
fun logDay(timeMillis: Long, zone: ZoneId = ZoneId.systemDefault()): LocalDate = Instant.ofEpochMilli(timeMillis).atZone(zone).toLocalDate()

/** `YYYY-MM-DD`。 */
fun logDayStamp(day: LocalDate): String = day.toString()

/** 当天主日志文件名。 */
fun logFileNameFor(timeMillis: Long, zone: ZoneId = ZoneId.systemDefault()): String = "chatly-${logDayStamp(logDay(timeMillis, zone))}.log"

/** 目录里的一个日志文件及其日期/分段（[part] 0 是当天主文件，1 是轮转出的旧段）。 */
data class LogFileEntry(
    val file: File,
    val day: LocalDate,
    val part: Int,
    val size: Long,
) {
    val name: String get() = file.name
}

/** 列出目录里所有符合命名规则的日志文件，按日期、分段（旧段在前）排序。 */
fun listLogFiles(directory: File): List<LogFileEntry> {
    val files = directory.listFiles() ?: return emptyList()
    return files
        .filter { it.isFile }
        .mapNotNull { file ->
            val match = logFileNamePattern.matchEntire(file.name) ?: return@mapNotNull null
            val (y, m, d) = match.destructured
            val day = runCatching { LocalDate.of(y.toInt(), m.toInt(), d.toInt()) }.getOrNull() ?: return@mapNotNull null
            LogFileEntry(file, day, match.groupValues[4].toIntOrNull() ?: 0, runCatching { file.length() }.getOrDefault(0L))
        }
        .sortedWith(compareBy<LogFileEntry> { it.day }.thenByDescending { it.part })
}

/**
 * 按天滚动、异步缓冲写入的本地日志文件（与桌面端 `FileLogSink` 同规则）。
 *
 * - [write] 只进内存缓冲；[flushIntervalMillis] 或缓冲行数到达 [flushThreshold] 时由后台单线程批量追加，不阻塞 UI；
 * - 单日主文件超过 [maxFileBytes] 时轮转为 `.1`（覆盖旧的 `.1`），所以单日最多约 2 倍上限；
 * - 打开时清理：超过 [retentionDays] 天的文件删除；总量超过 [maxTotalBytes] 从最旧的删起（当天主文件不删）；
 * - 写盘失败只丢日志、不抛出；缓冲超过 [maxBufferedLines] 丢最旧的，并在下一批写一条丢弃数。
 */
class FileLogSink(
    val directory: File,
    private val clock: () -> Long = System::currentTimeMillis,
    private val zone: () -> ZoneId = ZoneId::systemDefault,
    val maxFileBytes: Long = 10L * 1024 * 1024,
    val retentionDays: Int = 30,
    val maxTotalBytes: Long = 200L * 1024 * 1024,
    private val flushIntervalMillis: Long = 1_000,
    private val flushThreshold: Int = 200,
    private val maxBufferedLines: Int = 20_000,
    executor: ScheduledExecutorService? = null,
) : LogSink {
    private val executor: ScheduledExecutorService =
        executor ?: Executors.newSingleThreadScheduledExecutor { runnable ->
            Thread(runnable, "chatly-log-writer").apply {
                isDaemon = true
                priority = Thread.MIN_PRIORITY
            }
        }
    private val buffer = ArrayDeque<Pending>()
    private val ioLock = Any()
    private var pendingFlush: ScheduledFuture<*>? = null
    private var dropped = 0

    @Volatile
    private var closed = false

    /** 本进程累计因写盘失败或缓冲溢出丢掉、尚未报告的行数。 */
    val droppedLines: Int
        @Synchronized get() = dropped

    override fun write(record: LogRecord) {
        if (closed) return
        val zoneId = zone()
        synchronized(this) {
            buffer.addLast(Pending(logFileNameFor(record.timeMillis, zoneId), formatLogLine(record, zoneId) + "\n"))
            while (buffer.size > maxBufferedLines) {
                buffer.removeFirst()
                dropped += 1
            }
            val immediate = buffer.size >= flushThreshold
            if (!immediate && pendingFlush != null) return
            pendingFlush?.cancel(false)
            pendingFlush =
                runCatching {
                    executor.schedule({ drainNow() }, if (immediate) 0 else flushIntervalMillis, TimeUnit.MILLISECONDS)
                }.getOrNull()
        }
    }

    override fun flush() {
        runCatching { executor.execute { drainNow() } }
    }

    override fun flushBlocking(timeoutMillis: Long) {
        val future = runCatching { executor.submit { drainNow() } }.getOrNull()
        if (future == null) {
            drainNow()
            return
        }
        runCatching { future.get(timeoutMillis, TimeUnit.MILLISECONDS) }
    }

    /** 立即在调用线程把缓冲写完（后台线程与测试使用）。 */
    fun drainNow() {
        synchronized(ioLock) {
            val batch: List<Pending>
            val droppedNow: Int
            synchronized(this) {
                pendingFlush = null
                if (buffer.isEmpty() && dropped == 0) return
                batch = buffer.toList()
                buffer.clear()
                droppedNow = dropped
                dropped = 0
            }
            val lines = batch.toMutableList()
            if (droppedNow > 0) {
                val now = clock()
                val note = LogRecord(now, LogLevel.Warn, "log", "dropped $droppedNow log lines (buffer overflow or write error)")
                lines += Pending(logFileNameFor(now, zone()), formatLogLine(note, zone()) + "\n")
            }
            // 按目标文件分组，保持组内顺序。
            val grouped = linkedMapOf<String, StringBuilder>()
            lines.forEach { grouped.getOrPut(it.fileName) { StringBuilder() }.append(it.line) }
            grouped.forEach { (name, text) ->
                try {
                    append(name, text.toString())
                } catch (_: Throwable) {
                    synchronized(this) { dropped += text.count { it == '\n' } }
                }
            }
        }
    }

    private fun append(fileName: String, text: String) {
        val bytes = text.toByteArray(Charsets.UTF_8)
        if (!directory.isDirectory) directory.mkdirs()
        val file = File(directory, fileName)
        val size = if (file.exists()) file.length() else 0L
        if (size > 0 && size + bytes.size > maxFileBytes) {
            rotate(file)
            // 轮转后检查总量，避免一天内反复轮转把总量撑爆。
            enforceTotal()
        }
        FileOutputStream(file, true).use { it.write(bytes) }
    }

    private fun rotate(file: File) {
        val rotated = File(file.parentFile, file.name.removeSuffix(".log") + ".1.log")
        if (rotated.exists()) rotated.delete()
        if (!file.renameTo(rotated)) file.delete()
    }

    /** 删除过期文件并把总量压到上限以内。 */
    fun cleanup() {
        synchronized(ioLock) {
            runCatching {
                val today = logDay(clock(), zone())
                val oldest = today.minusDays((retentionDays - 1).toLong())
                listLogFiles(directory).filter { it.day.isBefore(oldest) }.forEach { runCatching { it.file.delete() } }
                enforceTotal()
            }
        }
    }

    private fun enforceTotal() {
        val entries = listLogFiles(directory)
        var total = entries.sumOf { it.size }
        if (total <= maxTotalBytes) return
        val todayMain = logFileNameFor(clock(), zone())
        for (entry in entries) {
            if (total <= maxTotalBytes) break
            if (entry.name == todayMain) continue
            if (runCatching { entry.file.delete() }.getOrDefault(false)) total -= entry.size
        }
    }

    /** 写完缓冲并停止接收。 */
    fun close() {
        flushBlocking(2_000)
        closed = true
        executor.shutdown()
    }

    private data class Pending(val fileName: String, val line: String)

    companion object {
        /** 创建目录并做一次过期清理（在后台线程执行）。 */
        fun open(directory: File): FileLogSink {
            directory.mkdirs()
            return FileLogSink(directory).also { sink -> sink.executor.execute { sink.cleanup() } }
        }
    }
}
