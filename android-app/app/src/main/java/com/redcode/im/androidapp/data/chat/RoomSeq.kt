package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.ChatMessage

/**
 * 017 房间消息序号：缺口检测、排序与补拉节奏的纯逻辑（无 IO，便于单测）。
 * 取值与 specs/017-room-seq plan D4、桌面核心（`desktop/core/src/timeline.c`）一致。
 */
object RoomSeq {
    /** 实时帧跳号后等待乱序帧补齐的时间（plan 建议值，覆盖跨节点乱序）。 */
    const val REORDER_WAIT_MS = 800L

    /** 补拉失败的退避：1 / 2 / 5 / 10 s，之后一直 10 s（与桌面核心一致）。 */
    val BACKOFF_MS = longArrayOf(1_000, 2_000, 5_000, 10_000)

    /** 积压阈值（spec Q5）：`latest_seq - synced_seq` 超过它不逐页追平，改为只加载最新一页并记缺口边界。 */
    const val BACKLOG_THRESHOLD = 500L

    /** `sync` 单页条数（服务端默认 100、上限 200）。 */
    const val SYNC_PAGE = 100

    /** 一次追平最多拉的页数（防御：服务端异常时不无限翻页）；积压阈值 500 / 100 = 5 页，留足余量。 */
    const val MAX_CATCH_UP_PAGES = 20

    /**
     * `messages/sync` 因 404（无业务错误码）降级后，隔这么久的下一次补拉机会再试一次：
     * 滚动发布时可能只是命中了尚无该路由的旧节点，不能让进程永久退回 `since_id` 逻辑（会重现乱序漏消息）。
     */
    const val SYNC_UNSUPPORTED_RETRY_MS = 10 * 60_000L

    /** 调度器连续遇到 [CatchUpIncompleteException]（页数用尽仍落后）这么多次后放弃本轮，成功一次清零。 */
    const val MAX_INCOMPLETE_ROUNDS = 5

    /** 同一位置解不出（E2EE 类 / 解码类）自动重试超过这个次数，且首次失败已过 [DEGRADE_AFTER_MS]，才放弃该条（与 iOS 一致）。 */
    const val MAX_AUTOMATIC_RETRIES = 4

    const val DEGRADE_AFTER_MS = 60_000L

    /** 降级占位的 `messageType`：正文无可用内容，`rawJson` 保留密文，上滑回填缺口时会重新解析。 */
    const val UNDECRYPTED_MESSAGE_TYPE = "e2ee_undecrypted"

    fun backoffMs(attempt: Int): Long = BACKOFF_MS[attempt.coerceIn(0, BACKOFF_MS.lastIndex)]

    /** 实时帧相对本地连续已同步序号的判定。 */
    enum class Verdict {
        /** 无序号（旧服务端、relay_only、滚动发布中的无序号帧）或本地还没有该房间的序号状态：沿用旧逻辑，不检测。 */
        Untracked,

        /** 序号不超过已同步序号：重复 / 迟到，按 id 合并。 */
        Duplicate,

        /** 恰为已同步序号 + 1：应用并推进。 */
        Contiguous,

        /** 跳号：先显示，等待乱序窗口后仍未补齐则按序号补拉。 */
        Gap,
    }

    /**
     * 本地没有该房间状态（[synced] 为 null）时只有序号 1（房间第一条消息）可以建立状态；
     * 其余视为旧缓存房间，等首次打开时按最新一页建立（plan D4 第 0 步）。
     */
    fun classify(synced: Long?, seq: Long?): Verdict =
        when {
            seq == null || seq <= 0 -> Verdict.Untracked
            synced == null -> if (seq == 1L) Verdict.Contiguous else Verdict.Untracked
            seq <= synced -> Verdict.Duplicate
            seq == synced + 1 -> Verdict.Contiguous
            else -> Verdict.Gap
        }

    /** 在 [synced] 之上，把已在本地、连续的序号（[knownSeqsAscending]，升序）并入，返回新的连续已同步序号。 */
    fun extendContiguous(synced: Long, knownSeqsAscending: List<Long>): Long {
        var next = synced
        for (seq in knownSeqsAscending) {
            if (seq <= next) continue
            if (seq == next + 1) next = seq else break
        }
        return next
    }

    /** 积压判定：已知最新序号比已同步序号多出超过阈值。 */
    fun isBacklog(synced: Long, latest: Long?): Boolean = latest != null && latest - synced > BACKLOG_THRESHOLD
}

private val timeOrder = compareBy<ChatMessage> { it.createdAt }.thenBy { it.id }

/**
 * 序号优先排序（D6）：有序号的消息之间按 `room_seq`；没有序号的消息（本地待发、旧缓存、旧服务端）按时间，
 * 并按创建时间归并进有序号的序列（两个有序序列的稳定归并，保证全序，不会出现比较器不传递）。
 * 全部没有序号时退化为原来的 `(createdAt, id)`。
 */
fun orderMessages(messages: List<ChatMessage>): List<ChatMessage> {
    if (messages.size < 2) return messages
    val sequenced = messages.filter { it.roomSeq != null }
    if (sequenced.isEmpty()) return messages.sortedWith(timeOrder)
    val bySeq = sequenced.sortedWith(compareBy<ChatMessage> { it.roomSeq }.thenBy { it.createdAt }.thenBy { it.id })
    val unsequenced = messages.filter { it.roomSeq == null }.sortedWith(timeOrder)
    if (unsequenced.isEmpty()) return bySeq
    val merged = ArrayList<ChatMessage>(messages.size)
    var i = 0
    var j = 0
    while (i < bySeq.size && j < unsequenced.size) {
        // 同一时刻有序号的先排：待发消息只会在已确认消息之后。
        if (unsequenced[j].createdAt < bySeq[i].createdAt) merged += unsequenced[j++] else merged += bySeq[i++]
    }
    while (i < bySeq.size) merged += bySeq[i++]
    while (j < unsequenced.size) merged += unsequenced[j++]
    return merged
}

/**
 * 按（房间，位置）计数的失败簿（内存，进程内有效，与 iOS 同口径）：位置（anchor）相同则次数累加并保留首次失败时间。
 * 键含位置，补拉与回填交替失败时互不重置。
 */
class RoomSeqFailureBook(private val nowMs: () -> Long = System::currentTimeMillis) {
    private class Entry(var count: Int, val firstAtMs: Long)

    private val entries = java.util.concurrent.ConcurrentHashMap<Pair<String, Long>, Entry>()

    fun record(roomId: String, anchor: Long): Int {
        val entry = entries.computeIfAbsent(roomId to anchor) { Entry(0, nowMs()) }
        synchronized(entry) {
            entry.count++
            return entry.count
        }
    }

    fun ageMs(roomId: String, anchor: Long): Long = entries[roomId to anchor]?.let { nowMs() - it.firstAtMs } ?: 0L

    fun reset(roomId: String) {
        entries.keys.removeIf { it.first == roomId }
    }

    fun isEmpty(): Boolean = entries.isEmpty()

    fun clear() = entries.clear()
}

/**
 * 传输错误（只退避、不计数）：
 * - [NetworkFailure] 带状态码：仅 408 / 429 / 5xx；不带状态码：除响应解析失败（cause 是序列化异常）外都是连接类失败；
 * - 非 [NetworkFailure]：cause 链里的 [java.io.IOException]（超时、DNS、TLS、连接被重置 / 中止、流被重置等，
 *   `JavaNetHttpTransport` 可能直接抛出）和 [java.util.concurrent.TimeoutException] 默认算传输错误，
 *   但本地文件 / 存储类（[java.io.FileNotFoundException]、[java.nio.file.FileSystemException]）排除；
 * - E2EE / 业务异常不按消息文案判断（文案里碰巧有 “timed out” 也不算）。
 */
fun isTransportFailure(error: Throwable): Boolean {
    var current: Throwable? = error
    var depth = 0
    while (current != null && depth++ < 16) {
        when (current) {
            is com.redcode.im.androidapp.network.NetworkFailure -> {
                val status = current.statusCode
                if (status != null) return status == 408 || status == 429 || status in 500..599
                var cause = current.cause
                var d = 0
                while (cause != null && d++ < 16) {
                    if (cause is IllegalArgumentException) return false // SerializationException 等：响应解析失败，按解码类计数
                    cause = cause.cause
                }
                return true
            }
            is java.io.FileNotFoundException -> return false
            // java.nio.file.FileSystemException 自 API 26 才有（minSdk 24）：按类名判断，避免低版本上 instanceof 触发 NoClassDefFoundError。
            is java.io.IOException -> return current.javaClass.name != "java.nio.file.FileSystemException"
            is java.util.concurrent.TimeoutException -> return true
            else -> Unit
        }
        current = current.cause
    }
    return false
}
