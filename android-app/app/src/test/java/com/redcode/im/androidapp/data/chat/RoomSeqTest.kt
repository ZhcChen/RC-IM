package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageStatus
import java.time.Instant
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 017 T018：缺口检测判定、连续序号推进、序号优先排序（含无序号回退）、积压阈值与退避取值。 */
class RoomSeqTest {
    @Test
    fun constants_matchPlanAndDesktopCore() {
        assertEquals(800L, RoomSeq.REORDER_WAIT_MS)
        assertEquals(500L, RoomSeq.BACKLOG_THRESHOLD)
        assertEquals(100, RoomSeq.SYNC_PAGE)
        assertEquals(listOf(1_000L, 2_000L, 5_000L, 10_000L), RoomSeq.BACKOFF_MS.toList())
        assertEquals(10_000L, RoomSeq.backoffMs(99))
    }

    @Test
    fun classify_coversContiguousDuplicateGapAndUntracked() {
        assertEquals(RoomSeq.Verdict.Contiguous, RoomSeq.classify(synced = 10, seq = 11))
        assertEquals(RoomSeq.Verdict.Duplicate, RoomSeq.classify(synced = 10, seq = 10))
        assertEquals(RoomSeq.Verdict.Duplicate, RoomSeq.classify(synced = 10, seq = 3))
        assertEquals(RoomSeq.Verdict.Gap, RoomSeq.classify(synced = 10, seq = 12))
        assertEquals(RoomSeq.Verdict.Gap, RoomSeq.classify(synced = 10, seq = 900))
    }

    @Test
    fun classify_missingSeqOrNoStateFallsBackToLegacy() {
        // 旧服务端 / relay_only：帧没有序号，不做检测。
        assertEquals(RoomSeq.Verdict.Untracked, RoomSeq.classify(synced = 10, seq = null))
        assertEquals(RoomSeq.Verdict.Untracked, RoomSeq.classify(synced = 10, seq = 0))
        // 旧缓存房间（没有序号状态）：只有房间第一条消息可以建立状态，其余等首次打开按最新页建立。
        assertEquals(RoomSeq.Verdict.Contiguous, RoomSeq.classify(synced = null, seq = 1))
        assertEquals(RoomSeq.Verdict.Untracked, RoomSeq.classify(synced = null, seq = 57))
        assertEquals(RoomSeq.Verdict.Untracked, RoomSeq.classify(synced = null, seq = null))
    }

    @Test
    fun extendContiguous_absorbsOutOfOrderFramesAlreadyHeld() {
        assertEquals(6L, RoomSeq.extendContiguous(synced = 3, knownSeqsAscending = listOf(4, 5, 6)))
        // 中间还缺 5：停在 4。
        assertEquals(4L, RoomSeq.extendContiguous(synced = 3, knownSeqsAscending = listOf(4, 6, 7)))
        assertEquals(3L, RoomSeq.extendContiguous(synced = 3, knownSeqsAscending = listOf(5, 6)))
        // 重复与不大于已同步的序号被忽略。
        assertEquals(5L, RoomSeq.extendContiguous(synced = 3, knownSeqsAscending = listOf(2, 3, 4, 4, 5)))
        assertEquals(3L, RoomSeq.extendContiguous(synced = 3, knownSeqsAscending = emptyList()))
    }

    @Test
    fun isBacklog_usesStrictThreshold() {
        assertEquals(false, RoomSeq.isBacklog(synced = 100, latest = 600))
        assertEquals(true, RoomSeq.isBacklog(synced = 100, latest = 601))
        assertEquals(false, RoomSeq.isBacklog(synced = 100, latest = null))
        assertEquals(false, RoomSeq.isBacklog(synced = 100, latest = 50))
    }

    @Test
    fun orderMessages_withoutSeq_isLegacyTimeOrder() {
        val ordered = orderMessages(listOf(msg("b", 2_000), msg("c", 2_000), msg("a", 1_000)))
        assertEquals(listOf("a", "b", "c"), ordered.map { it.id })
    }

    @Test
    fun orderMessages_seqWinsOverCreatedAt() {
        // 并发提交：序号 2 的消息 created_at 更早（事务先开始、后提交）；排序以序号为准。
        val ordered = orderMessages(listOf(msg("seq3", 1_500, seq = 3), msg("seq2", 1_000, seq = 2), msg("seq1", 900, seq = 1)))
        assertEquals(listOf("seq1", "seq2", "seq3"), ordered.map { it.id })
        val inverted = orderMessages(listOf(msg("later-seq", 1_000, seq = 5), msg("earlier-seq", 2_000, seq = 4)))
        assertEquals(listOf("earlier-seq", "later-seq"), inverted.map { it.id })
    }

    @Test
    fun orderMessages_mixesLegacyRowsAndPendingWithSequencedRowsByTime() {
        val ordered =
            orderMessages(
                listOf(
                    msg("new-2", 5_000, seq = 12),
                    msg("legacy-b", 2_000),
                    msg("pending", 9_000, status = MessageStatus.Pending),
                    msg("new-1", 4_000, seq = 11),
                    msg("legacy-a", 1_000),
                    msg("legacy-after-new1", 4_500),
                ),
            )
        // 旧消息（无序号）早于有序号的在前，待发消息在最后，夹在中间的无序号消息按时间归位。
        assertEquals(listOf("legacy-a", "legacy-b", "new-1", "legacy-after-new1", "new-2", "pending"), ordered.map { it.id })
    }

    @Test
    fun orderMessages_isAStableTotalOrderEvenWhenTimeAndSeqDisagree() {
        // 构造时间与序号互相矛盾的一组：不允许出现“比较器违反约定”，任意输入顺序结果相同。
        val rows =
            listOf(
                msg("a", 10, seq = 5),
                msg("b", 11, seq = 4),
                msg("c", 10, seq = null),
                msg("d", 12, seq = 6),
                msg("e", 9, seq = null),
            )
        val expected = orderMessages(rows).map { it.id }
        repeat(20) { seed -> assertEquals(expected, orderMessages(rows.shuffled(java.util.Random(seed.toLong()))).map { it.id }) }
        // 序号之间严格按序号。
        assertEquals(listOf("b", "a", "d"), expected.filter { it in setOf("a", "b", "d") })
    }

    private fun msg(id: String, millis: Long, seq: Long? = null, status: MessageStatus = MessageStatus.Sent) =
        ChatMessage(
            id = id,
            roomId = "room-1",
            senderId = "u",
            senderName = "U",
            text = id,
            status = status,
            createdAt = Instant.ofEpochMilli(millis),
            roomSeq = seq,
        )

    @Test
    fun isTransportFailure_onlyConnectionLevelAndRetryableStatus() {
        fun failure(status: Int?, cause: Throwable? = null) =
            com.redcode.im.androidapp.network.NetworkFailure(statusCode = status, message = "x", cause = cause)
        assertTrue(isTransportFailure(failure(503)))
        assertTrue(isTransportFailure(failure(429)))
        assertTrue(isTransportFailure(failure(408)))
        assertFalse(isTransportFailure(failure(404)))
        assertFalse(isTransportFailure(failure(401)))
        assertFalse(isTransportFailure(failure(400)))
        assertTrue(isTransportFailure(failure(null, java.net.SocketTimeoutException("t"))))
        assertFalse("响应解析失败按解码类", isTransportFailure(failure(null, kotlinx.serialization.SerializationException("bad"))))
        assertTrue(isTransportFailure(java.net.UnknownHostException("dns")))
        assertTrue(isTransportFailure(javax.net.ssl.SSLException("handshake")))
        // 移动网络常见的原始 IOException（JavaNetHttpTransport 直接抛出）。
        assertTrue(isTransportFailure(java.net.SocketException("Software caused connection abort")))
        assertTrue(isTransportFailure(java.net.SocketException("Socket closed")))
        assertTrue(isTransportFailure(java.io.IOException("stream was reset: CANCEL"))) // OkHttp StreamResetException 同语义
        assertTrue(isTransportFailure(java.io.IOException("unexpected end of stream")))
        // 本地文件 / 存储类、E2EE / 业务异常（含碰巧带 “timed out” 文案的）不算。
        assertFalse(isTransportFailure(java.io.FileNotFoundException("state.bin")))
        assertFalse("FileSystemException 按类名判断（API 26+ 才有该类，minSdk 24）", isTransportFailure(java.nio.file.FileSystemException("state.bin")))
        assertFalse(isTransportFailure(com.redcode.im.androidapp.e2ee.E2eeIncomingMessageException("operation timed out")))
        assertFalse(isTransportFailure(IllegalStateException("connection reset by timed out")))
        assertFalse(isTransportFailure(com.redcode.im.androidapp.e2ee.E2eeIncomingMessageException("w", java.io.FileNotFoundException("x"))))
        assertFalse(isTransportFailure(IllegalStateException("x")))
        assertTrue(isTransportFailure(com.redcode.im.androidapp.e2ee.E2eeIncomingMessageException("w", failure(503))))
        assertFalse(isTransportFailure(com.redcode.im.androidapp.e2ee.E2eeIncomingMessageException("w", failure(404))))
    }
}
