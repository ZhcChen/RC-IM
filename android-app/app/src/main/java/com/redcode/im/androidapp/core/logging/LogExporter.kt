package com.redcode.im.androidapp.core.logging

import java.io.File
import java.io.FileOutputStream
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.util.Locale
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

/** 导出天数的允许范围与默认值（与桌面端一致）。 */
const val LOG_EXPORT_MIN_DAYS = 1
const val LOG_EXPORT_MAX_DAYS = 30
const val LOG_EXPORT_DEFAULT_DAYS = 7

/** 导出包 `summary.txt` 的内容来源：前 8 项与桌面端字段相同，其余是 Android 设备信息。 */
data class LogExportInfo(
    val appVersion: String,
    val buildNumber: Int,
    val edition: String,
    val operatingSystem: String = "android",
    val operatingSystemVersion: String,
    val locale: String,
    val apiHost: String? = null,
    val environmentId: String? = null,
    val distribution: String? = null,
    val appLanguage: String? = null,
    val wsHost: String? = null,
    val deviceManufacturer: String? = null,
    val deviceModel: String? = null,
    val deviceBrand: String? = null,
    val sdkInt: Int? = null,
    val abis: String? = null,
)

/** 一次导出选中的内容（[files] 按时间顺序，[firstDay]..[lastDay] 含首尾）。 */
data class LogExportSelection(
    val files: List<LogFileEntry>,
    val firstDay: LocalDate,
    val lastDay: LocalDate,
) {
    val totalBytes: Long get() = files.sumOf { it.size }
}

/** 导出近 N 天日志为 zip（内含 `summary.txt` 与 `logs/` 下的日志文件）。 */
class LogExporter(
    val directory: File,
    private val clock: () -> Long = System::currentTimeMillis,
    private val zone: () -> ZoneId = ZoneId::systemDefault,
) {
    /** 选出最近 [days] 天（含今天）的日志文件。 */
    fun select(days: Int): LogExportSelection {
        val count = clampDays(days)
        val lastDay = logDay(clock(), zone())
        val firstDay = lastDay.minusDays((count - 1).toLong())
        val files = listLogFiles(directory).filter { !it.day.isBefore(firstDay) && !it.day.isAfter(lastDay) }
        return LogExportSelection(files, firstDay, lastDay)
    }

    /**
     * `summary.txt` 正文（英文键名，便于不同语言的同事阅读与检索）。[extraLines] 追加在文件列表前，
     * 用于写入导出时刻的系统通知/省电状态。
     */
    fun summary(
        info: LogExportInfo,
        selection: LogExportSelection,
        days: Int,
        extraLines: List<String> = emptyList(),
    ): String =
        buildString {
            appendLine("Chatly ${info.operatingSystem} diagnostic logs")
            appendLine("app_version: ${info.appVersion}")
            appendLine("build_number: ${info.buildNumber}")
            appendLine("edition: ${info.edition}")
            appendLine("os: ${info.operatingSystem}")
            appendLine("os_version: ${info.operatingSystemVersion}")
            appendLine("locale: ${info.locale}")
            appendLine("exported_at: ${formatLogTimestamp(clock(), zone())}")
            appendLine("requested_days: ${clampDays(days)}")
            appendLine("date_range: ${logDayStamp(selection.firstDay)} ~ ${logDayStamp(selection.lastDay)}")
            info.apiHost?.let { appendLine("api_host: $it") }
            info.environmentId?.let { appendLine("environment: $it") }
            info.wsHost?.let { appendLine("ws_host: $it") }
            info.distribution?.let { appendLine("distribution: $it") }
            info.appLanguage?.let { appendLine("app_language: $it") }
            info.deviceManufacturer?.let { appendLine("device_manufacturer: $it") }
            info.deviceBrand?.let { appendLine("device_brand: $it") }
            info.deviceModel?.let { appendLine("device_model: $it") }
            info.sdkInt?.let { appendLine("sdk_int: $it") }
            info.abis?.let { appendLine("abis: $it") }
            extraLines.forEach { appendLine(LogRedactor.redact(it)) }
            appendLine("files: ${selection.files.size}")
            selection.files.forEach { appendLine("  ${it.name} ${it.size} bytes") }
            if (selection.files.isEmpty()) appendLine("  (no log files in the selected range)")
            appendLine(
                "privacy: message content, tokens, passwords, verification codes, " +
                    "phone numbers, emails and signed URLs are not recorded.",
            )
        }

    /** 写出 zip 到 [target]（调用方负责在 IO 线程调用）；返回选中的内容。 */
    fun exportZip(
        days: Int,
        info: LogExportInfo,
        target: File,
        extraLines: List<String> = emptyList(),
    ): LogExportSelection {
        val selection = select(days)
        val summaryText = summary(info, selection, days, extraLines)
        target.parentFile?.mkdirs()
        val temp = File(target.parentFile, target.name + ".part")
        try {
            ZipOutputStream(FileOutputStream(temp)).use { zip ->
                zip.putNextEntry(ZipEntry("summary.txt"))
                zip.write(summaryText.toByteArray(Charsets.UTF_8))
                zip.closeEntry()
                selection.files.forEach { entry ->
                    if (!entry.file.isFile) return@forEach
                    zip.putNextEntry(ZipEntry("logs/${entry.name}"))
                    entry.file.inputStream().use { it.copyTo(zip) }
                    zip.closeEntry()
                }
            }
            if (target.exists()) target.delete()
            check(temp.renameTo(target)) { "rename failed" }
        } finally {
            if (temp.exists()) temp.delete()
        }
        return selection
    }

    companion object {
        fun clampDays(days: Int): Int = days.coerceIn(LOG_EXPORT_MIN_DAYS, LOG_EXPORT_MAX_DAYS)

        /** 建议的文件名：`Chatly-logs-<version>-<build>-<yyyyMMdd-HHmm>.zip`（与桌面端相同）。 */
        fun suggestedFileName(
            version: String,
            buildNumber: Int,
            nowMillis: Long,
            zone: ZoneId = ZoneId.systemDefault(),
        ): String {
            val stamp = DateTimeFormatter.ofPattern("yyyyMMdd-HHmm", Locale.US).format(Instant.ofEpochMilli(nowMillis).atZone(zone))
            val safeVersion = version.replace(Regex("[^A-Za-z0-9._-]"), "_")
            return "Chatly-logs-$safeVersion-$buildNumber-$stamp.zip"
        }
    }
}
