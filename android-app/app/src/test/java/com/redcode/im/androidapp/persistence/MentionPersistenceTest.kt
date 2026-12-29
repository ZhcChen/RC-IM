package com.redcode.im.androidapp.persistence

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import java.time.Instant
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 024 T010：@ 字段的缓存往返与仓库层增量 / 水位重算。 */
class MentionPersistenceTest {
    private val me = "me"

    private fun msg(
        id: String,
        millis: Long,
        sender: String = "peer",
        mentioned: List<String> = emptyList(),
        all: Boolean = false,
    ) = ChatMessage(
        id = id,
        roomId = "room-1",
        senderId = sender,
        senderName = sender,
        text = id,
        status = MessageStatus.Sent,
        createdAt = Instant.ofEpochMilli(millis),
        mentionedUserIds = mentioned,
        mentionAll = all,
    )

    private fun group() = ChatSummary(roomId = "room-1", title = "g", roomType = ChatRoomType.Group, lastMessagePreview = "", updatedAt = Instant.ofEpochMilli(1))

    @Test
    fun messageEntity_roundTripsMentionFields_andOldRowsDecodeAsNone() {
        val original = msg("m1", 1_000, mentioned = listOf("a", "b"), all = true)
        val restored = ChatMessageEntity.fromDomain(original).toDomain()
        assertEquals(listOf("a", "b"), restored.mentionedUserIds)
        assertTrue(restored.mentionAll)
        // 没有 @ 的消息不写列（NULL），旧行同样读成“没有 @”；损坏内容不崩溃。
        val plain = ChatMessageEntity.fromDomain(msg("m2", 2_000))
        assertNull(plain.mentionedUserIdsJson)
        assertFalse(plain.mentionAll)
        assertEquals(emptyList<String>(), plain.toDomain().mentionedUserIds)
        assertEquals(emptyList<String>(), plain.copy(mentionedUserIdsJson = "not json").toDomain().mentionedUserIds)
    }

    @Test
    fun summaryEntity_roundTripsMentionState() {
        val restored = ChatSummaryEntity.fromDomain(group().copy(unreadMentionCount = 2, firstUnreadMentionMessageId = "m1")).toDomain()
        assertEquals(2, restored.unreadMentionCount)
        assertEquals("m1", restored.firstUnreadMentionMessageId)
    }

    @Test
    fun incomingMentions_incrementSummary_withoutNeedingTheRoomToBeClosed() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        local.upsertSummary(group())
        local.applyIncomingMessage(msg("m1", 1_000, mentioned = listOf(me)), currentUserId = me)
        local.applyIncomingMessage(msg("m2", 2_000), currentUserId = me)
        local.applyIncomingMessage(msg("m3", 3_000, all = true), currentUserId = me)
        val summary = local.findSummary("room-1")!!
        assertEquals(3, summary.unreadCount)
        assertEquals(2, summary.unreadMentionCount)
        assertEquals("m1", summary.firstUnreadMentionMessageId)
    }

    @Test
    fun incomingOwnMessageAndDuplicate_doNotCountMentions() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        local.upsertSummary(group())
        local.applyIncomingMessage(msg("s1", 1_000, sender = me, mentioned = listOf(me)), currentUserId = me)
        local.applyIncomingMessage(msg("m1", 2_000, mentioned = listOf(me)), currentUserId = me)
        // 同一条消息重放（WS 回显 / 补拉）不重复计。
        local.applyIncomingMessage(msg("m1", 2_000, mentioned = listOf(me)), currentUserId = me)
        val summary = local.findSummary("room-1")!!
        assertEquals(1, summary.unreadMentionCount)
        assertEquals("m1", summary.firstUnreadMentionMessageId)
    }

    @Test
    fun readWatermark_recomputesMentions_andFullReadClearsThem() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        local.upsertSummary(group())
        listOf(
            msg("m1", 1_000, mentioned = listOf(me)),
            msg("m2", 2_000),
            msg("m3", 3_000, mentioned = listOf(me)),
            msg("m4", 4_000, all = true),
        ).forEach { local.applyIncomingMessage(it, currentUserId = me) }
        assertEquals(3, local.findSummary("room-1")!!.unreadMentionCount)

        // 读到 m2（水位 2000）：m1 读完，剩 m3、m4，最早一条变 m3。
        local.recomputeMentionsAfterRead("room-1", Instant.ofEpochMilli(2_000), "m2", me)
        local.findSummary("room-1")!!.let {
            assertEquals(2, it.unreadMentionCount)
            assertEquals("m3", it.firstUnreadMentionMessageId)
        }
        // 他端已读同步（只有 read_until_at 没有消息 id）读到 m3：剩 m4。
        local.recomputeMentionsAfterRead("room-1", Instant.ofEpochMilli(3_000), null, me)
        local.findSummary("room-1")!!.let {
            assertEquals(1, it.unreadMentionCount)
            assertEquals("m4", it.firstUnreadMentionMessageId)
        }
        // 全部已读：清零。
        local.markRead("room-1")
        local.findSummary("room-1")!!.let {
            assertEquals(0, it.unreadMentionCount)
            assertNull(it.firstUnreadMentionMessageId)
        }
    }

    @Test
    fun serverSaysNoUnread_clearsMentions() = runTest {
        val local = RoomChatRepository(FakeChatDao())
        local.upsertSummary(group().copy(unreadCount = 2, unreadMentionCount = 2, firstUnreadMentionMessageId = "m1"))
        local.updateUnreadCount("room-1", 0)
        assertEquals(0, local.findSummary("room-1")!!.unreadMentionCount)
        assertNull(local.findSummary("room-1")!!.firstUnreadMentionMessageId)
    }
}
