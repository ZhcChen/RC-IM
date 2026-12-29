package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageStatus
import java.time.Instant
import kotlinx.serialization.json.Json
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 水位线已读（2026-11-24）：REST 状态解析、水位推断、上报目标选择、已读名单不可查看标志。 */
class ReadWatermarkTest {
    private val json = Json { ignoreUnknownKeys = true }

    private fun msg(
        id: String,
        millis: Long,
        sender: String = "me",
        status: MessageStatus = MessageStatus.Sent,
        roomId: String = "r",
    ) = ChatMessage(id = id, roomId = roomId, senderId = sender, senderName = sender, text = id, status = status, createdAt = Instant.ofEpochMilli(millis))

    @Test
    fun restStatusRead_mapsToReadByOthers_andKeepsSentStatus() {
        fun decode(status: String?): ChatMessage {
            val statusField = status?.let { ""","status":"$it"""" }.orEmpty()
            return json.decodeFromString<BackendChatMessage>(
                """{"id":"m","room_id":"r","sender_id":"me","content":"hola","created_at":"2026-11-24T10:00:00Z"$statusField}""",
            ).toDomain()
        }
        val read = decode("read")
        assertTrue(read.readByOthers)
        assertEquals(MessageStatus.Sent, read.status)
        assertTrue(decode("READ").readByOthers)
        assertFalse(decode("sent").readByOthers)
        assertEquals(MessageStatus.Sent, decode("sent").status)
        // 他人消息不带 status：单勾以外的状态都不推断。
        assertFalse(decode(null).readByOthers)
        assertEquals(MessageStatus.Pending, decode("sending").status)
        assertFalse(decode("sending").readByOthers)
    }

    @Test
    fun resolve_prefersReadUntilAt_thenEventMessageTime() {
        val until = Instant.parse("2026-11-24T09:59:58.123456Z")
        assertEquals(until, ReadWatermark.resolve("r", until, msg("b", 2_000)))
        assertEquals(Instant.ofEpochMilli(2_000), ReadWatermark.resolve("r", null, msg("b", 2_000)))
        // 缺字段且点名消息不在本地 / 属于别的会话 / 是本地待发送：不推断。
        assertNull(ReadWatermark.resolve("r", null, null))
        assertNull(ReadWatermark.resolve("r", null, msg("b", 2_000, roomId = "other")))
        assertNull(ReadWatermark.resolve("r", null, msg("local-1", 2_000)))
    }

    @Test
    fun covers_onlyOwnSentMessagesNotAfterWatermark() {
        val watermark = Instant.ofEpochMilli(2_000)
        assertTrue(ReadWatermark.covers(msg("a", 1_000), "me", watermark))
        assertTrue(ReadWatermark.covers(msg("b", 2_000), "me", watermark))
        assertFalse(ReadWatermark.covers(msg("c", 2_001), "me", watermark))
        assertFalse(ReadWatermark.covers(msg("x", 1_000, sender = "peer"), "me", watermark))
        assertFalse(ReadWatermark.covers(msg("local-1", 1_000), "me", watermark))
        assertFalse(ReadWatermark.covers(msg("p", 1_000, status = MessageStatus.Pending), "me", watermark))
        assertFalse(ReadWatermark.covers(msg("f", 1_000, status = MessageStatus.Failed), "me", watermark))
    }

    @Test
    fun reportTarget_isLatestOthersSentMessage() {
        val messages =
            listOf(
                msg("x1", 1_000, sender = "peer"),
                msg("sys", 1_500, sender = "system"),
                msg("a", 2_000),
                msg("x2", 2_500, sender = "peer", status = MessageStatus.Pending),
                msg("local-1", 3_000, sender = "peer"),
                msg("b", 3_500),
            )
        // 最后一条是自己的消息时不报自己（旧逻辑会报 b）。
        assertEquals("sys", ReadWatermark.reportTarget(messages, "me")?.id)
        assertNull(ReadWatermark.reportTarget(listOf(msg("a", 1), msg("b", 2)), "me"))
        assertNull(ReadWatermark.reportTarget(emptyList(), "me"))
        // 会话未知（未登录）时退回旧行为：最后一条已发送消息。
        assertEquals("b", ReadWatermark.reportTarget(messages, null)?.id)
    }

    @Test
    fun readList_parsesLegacyArrayAndMetaObject() {
        val reader = """{"user_id":"u1","username":"ana","nickname":"Ana","read_at":"2026-11-24T10:00:00+00:00"}"""
        val legacy = parseMessageReadList(json.parseToJsonElement("[$reader]"))
        assertEquals(listOf("u1"), legacy.readers.map { it.userId })
        assertFalse(legacy.restricted)
        assertFalse(legacy.showsUnavailableHint)

        val restricted =
            parseMessageReadList(
                json.parseToJsonElement(
                    """{"readers":[],"restricted":true,"restricted_reason":"group_too_large","member_limit":100,"expire_seconds":604800}""",
                ),
            )
        assertTrue(restricted.readers.isEmpty())
        assertTrue(restricted.restricted)
        assertEquals("group_too_large", restricted.restrictedReason)
        assertEquals(100, restricted.memberLimit)
        assertEquals(604800L, restricted.expireSeconds)
        assertTrue(restricted.showsUnavailableHint)
        assertEquals("message_too_old", parseMessageReadList(json.parseToJsonElement("""{"readers":[],"restricted":true,"restricted_reason":"message_too_old"}""")).restrictedReason)

        // 不受限对象：restricted_reason 为 null；坏条目只跳过该条。
        val open = parseMessageReadList(json.parseToJsonElement("""{"readers":[$reader,{"user_id":1}],"restricted":false,"restricted_reason":null}"""))
        assertEquals(listOf("u1"), open.readers.map { it.userId })
        assertFalse(open.restricted)
        assertNull(open.restrictedReason)
        assertFalse(open.showsUnavailableHint)
    }

    @Test
    fun readList_approximateReadAtIsNotDisplayed() {
        val list =
            parseMessageReadList(
                json.parseToJsonElement(
                    """{"readers":[
                      {"user_id":"u1","username":"ana","read_at":"2026-11-24T10:00:00+00:00","read_at_approximate":true},
                      {"user_id":"u2","username":"bea","read_at":"2026-11-24T10:05:00+00:00"}
                    ],"restricted":false}""",
                ),
            )
        val (approx, exact) = list.readers
        assertTrue(approx.readAtApproximate)
        assertNull(approx.displayReadAt)
        assertFalse(exact.readAtApproximate)
        assertEquals(Instant.parse("2026-11-24T10:05:00Z"), exact.displayReadAt)
    }

    @Test
    fun remainingUnreadAfter_countsLaterIncomingMessages_cappedByPreviousUnread() {
        // 015 FR-021：视口读到 o2 后剩余未读 = o2 之后的他人非系统消息（o3、o4），且不超过原未读数。
        val messages =
            listOf(
                msg("o1", 1_000, sender = "peer"),
                msg("o2", 2_000, sender = "peer"),
                msg("m1", 3_000),
                msg("o3", 4_000, sender = "peer"),
                msg("s1", 5_000, sender = "peer").copy(messageType = "system"),
                msg("local-x", 6_000, sender = "peer", status = MessageStatus.Pending),
                msg("o4", 7_000, sender = "peer"),
            )
        val o2 = messages[1]
        assertEquals(2, ReadWatermark.remainingUnreadAfter(messages, o2, "me", previousUnread = 4))
        // 本地缓存多出更早的已读消息时，以较小的原未读数为准（不会因停在历史而回升）。
        assertEquals(1, ReadWatermark.remainingUnreadAfter(messages, messages[0], "me", previousUnread = 1))
        // 读到最新：剩余 0；原未读为 0 时保持 0。
        assertEquals(0, ReadWatermark.remainingUnreadAfter(messages, messages.last(), "me", previousUnread = 4))
        assertEquals(0, ReadWatermark.remainingUnreadAfter(messages, o2, "me", previousUnread = 0))
    }

    @Test
    fun isReadableAndIsAfter_followServerOrdering() {
        assertTrue(ReadWatermark.isReadable(msg("o1", 1, sender = "peer"), "me"))
        assertFalse(ReadWatermark.isReadable(msg("m1", 1), "me"))
        assertFalse(ReadWatermark.isReadable(msg("local-1", 1, sender = "peer", status = MessageStatus.Pending), "me"))
        assertFalse(ReadWatermark.isReadable(msg("o1", 1, sender = "peer", status = MessageStatus.Failed), "me"))
        assertFalse(ReadWatermark.isReadable(msg("peer-event-1", 1, sender = "peer"), "me"))
        val at = Instant.ofEpochMilli(2_000)
        assertTrue(ReadWatermark.isAfter(msg("b", 3_000), at, "a"))
        assertTrue(ReadWatermark.isAfter(msg("b", 2_000), at, "a"))
        assertFalse(ReadWatermark.isAfter(msg("a", 2_000), at, "a"))
        assertFalse(ReadWatermark.isAfter(msg("z", 2_000), at, null))
        assertFalse(ReadWatermark.isAfter(msg("z", 1_000), at, "a"))
    }
}
