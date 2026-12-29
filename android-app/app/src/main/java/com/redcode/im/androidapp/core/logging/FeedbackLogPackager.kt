package com.redcode.im.androidapp.core.logging

import java.io.File

/**
 * 反馈附带的诊断日志（019 FR-032）：`text/plain`，≤ [MAX_BYTES]。
 *
 * 内容为导出摘要（与“导出诊断日志”同一份 summary）+ 近几天的日志文件，逐段经 [LogRedactor.redactForUpload] 脱敏
 * （无令牌、无消息正文、无手机号）；超出上限时保留摘要，丢弃最早的日志，只留最新的尾部。
 */
object FeedbackLogPackager {
    const val MAX_BYTES = 5 * 1024 * 1024
    const val DEFAULT_DAYS = 3
    const val TRUNCATED_MARKER = "…(earlier log lines truncated)"

    /**
     * 纯函数：[header] 原样保留在开头（已脱敏），[chunks] 按时间先后排列；总字节超过 [maxBytes] 时从最早的内容开始丢弃，
     * 被截断的那一段只保留其尾部（按行对齐）。
     */
    fun pack(header: String, chunks: List<String>, maxBytes: Int = MAX_BYTES): ByteArray {
        val head = (LogRedactor.redactForUpload(header).trimEnd() + "\n\n").toByteArray(Charsets.UTF_8)
        val bodies = chunks.map { LogRedactor.redactForUpload(it).toByteArray(Charsets.UTF_8) }
        val bodyTotal = bodies.sumOf { it.size.toLong() }
        if (head.size + bodyTotal <= maxBytes) {
            val out = java.io.ByteArrayOutputStream((head.size + bodyTotal).toInt())
            out.write(head)
            bodies.forEach { out.write(it) }
            return out.toByteArray()
        }
        val marker = (TRUNCATED_MARKER + "\n").toByteArray(Charsets.UTF_8)
        val budget = (maxBytes - head.size - marker.size).coerceAtLeast(0)
        // 从最新的一段往前取，直到用完预算。
        val kept = ArrayDeque<ByteArray>()
        var used = 0
        for (bytes in bodies.asReversed()) {
            if (used >= budget) break
            val remain = budget - used
            if (bytes.size <= remain) {
                kept.addFirst(bytes)
                used += bytes.size
            } else {
                kept.addFirst(tailAlignedToLine(bytes, remain))
                used = budget
            }
        }
        val result = java.io.ByteArrayOutputStream(maxBytes.coerceAtMost(head.size + marker.size + used))
        result.write(head)
        result.write(marker)
        kept.forEach { result.write(it) }
        return result.toByteArray()
    }

    /** 取 [bytes] 末尾不超过 [limit] 字节，并从第一个换行之后开始（不留半行、不切断 UTF-8 字符）。 */
    internal fun tailAlignedToLine(bytes: ByteArray, limit: Int): ByteArray {
        if (limit <= 0) return ByteArray(0)
        if (bytes.size <= limit) return bytes
        var start = bytes.size - limit
        val newline = (start until bytes.size).firstOrNull { bytes[it] == '\n'.code.toByte() }
        start = if (newline != null) newline + 1 else bytes.size
        return bytes.copyOfRange(start, bytes.size)
    }

    /** 读取 [exporter] 目录下近 [days] 天的日志文件内容，组装上传包（调用方在 IO 线程调用）。 */
    fun build(exporter: LogExporter, info: LogExportInfo, days: Int = DEFAULT_DAYS, maxBytes: Int = MAX_BYTES): ByteArray {
        val selection = exporter.select(days)
        val header = exporter.summary(info, selection, days)
        // 只读最新的若干文件，单文件过大时读尾部，避免整包读进内存。
        val chunks = ArrayDeque<String>()
        var total = 0L
        for (entry in selection.files.asReversed()) {
            if (total >= maxBytes) break
            val text = readTail(entry.file, maxBytes.toLong()) ?: continue
            chunks.addFirst("===== ${entry.name} =====\n$text\n")
            total += text.length
        }
        return pack(header, chunks.toList(), maxBytes)
    }

    private fun readTail(file: File, maxBytes: Long): String? =
        runCatching {
            if (!file.isFile) return@runCatching null
            val length = file.length()
            if (length <= maxBytes) return@runCatching file.readText(Charsets.UTF_8)
            java.io.RandomAccessFile(file, "r").use { raf ->
                raf.seek(length - maxBytes)
                val buffer = ByteArray(maxBytes.toInt())
                raf.readFully(buffer)
                String(tailAlignedToLine(buffer, buffer.size - 1), Charsets.UTF_8)
            }
        }.getOrNull()
}
