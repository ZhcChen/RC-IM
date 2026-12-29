package com.redcode.im.androidapp.crash

/**
 * 进程内内存环形缓冲（KTD3/U5）：保留最近约 [capacity] 行应用日志，
 * 崩溃时随崩溃记录落盘。纯 Kotlin 实现，JVM 单测可直接使用。
 *
 * - 单行截断至 [maxLineLength] 字符；
 * - 日志总量（UTF-8 字节）截断至 [maxTotalBytes]，与 KTD5 体积上限一致；
 * - [snapshot] 返回最旧在前、最新在后的快照。
 */
class InMemoryLogBuffer(
    private val capacity: Int = DEFAULT_CAPACITY,
    private val maxLineLength: Int = DEFAULT_MAX_LINE_LENGTH,
    private val maxTotalBytes: Int = DEFAULT_MAX_TOTAL_BYTES,
) {
    private val lines = ArrayDeque<String>()
    private var totalBytes = 0

    @Synchronized
    fun append(line: String) {
        val truncated = line.take(maxLineLength)
        val lineBytes = truncated.toByteArray(Charsets.UTF_8).size
        lines.addLast(truncated)
        totalBytes += lineBytes
        // 先按行数、再按总字节上限从最旧开始淘汰
        while (lines.size > capacity || totalBytes > maxTotalBytes) {
            if (lines.isEmpty()) break
            totalBytes -= lines.removeFirst().toByteArray(Charsets.UTF_8).size
        }
    }

    @Synchronized
    fun snapshot(): List<String> = lines.toList()

    @Synchronized
    fun clear() {
        lines.clear()
        totalBytes = 0
    }

    companion object {
        const val DEFAULT_CAPACITY = 200
        const val DEFAULT_MAX_LINE_LENGTH = 512
        const val DEFAULT_MAX_TOTAL_BYTES = 64 * 1024
    }
}
