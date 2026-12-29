package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import java.time.Instant
import kotlinx.serialization.json.Json
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 024 T010/T011/T012：@ 提及的解码缺省、计数口径、落点选择与逐条跳转（纯函数）。 */
class MentionTrackingTest {
    private val json = Json { ignoreUnknownKeys = true }
    private val me = "me"

    private fun msg(
        id: String,
        millis: Long,
        sender: String = "peer",
        mentioned: List<String> = emptyList(),
        all: Boolean = false,
        deleted: Boolean = false,
        status: MessageStatus = MessageStatus.Sent,
        type: String? = null,
    ) = ChatMessage(
        id = id,
        roomId = "r",
        senderId = sender,
        senderName = sender,
        text = id,
        status = status,
        createdAt = Instant.ofEpochMilli(millis),
        isDeleted = deleted,
        messageType = type,
        mentionedUserIds = mentioned,
        mentionAll = all,
    )

    // region 解码缺省（旧服务端兼容，US5）

    @Test
    fun messageDto_missingFieldsDefaultToNoMention() {
        val message = json.decodeFromString<BackendChatMessage>("""{"id":"m","room_id":"r","sender_id":"u","content":"hola"}""").toDomain()
        assertEquals(emptyList<String>(), message.mentionedUserIds)
        assertFalse(message.mentionAll)
    }

    @Test
    fun messageDto_nullFieldsDoNotFailDecoding() {
        val message =
            json.decodeFromString<BackendChatMessage>(
                """{"id":"m","room_id":"r","sender_id":"u","mentioned_user_ids":null,"mention_all":null}""",
            ).toDomain()
        assertEquals(emptyList<String>(), message.mentionedUserIds)
        assertFalse(message.mentionAll)
    }

    @Test
    fun messageDto_decodesMentionFields_dedupesAndDropsBlank() {
        val message =
            json.decodeFromString<BackendChatMessage>(
                """{"id":"m","room_id":"r","sender_id":"u","mentioned_user_ids":["a","b","a",""],"mention_all":true}""",
            ).toDomain()
        assertEquals(listOf("a", "b"), message.mentionedUserIds)
        assertTrue(message.mentionAll)
    }

    @Test
    fun chatSummaryDto_missingFieldsDefaultToZeroAndNull() {
        val summary = json.decodeFromString<BackendChatSummary>("""{"room_id":"r","room_type":"group","name":"g"}""").toDomain()
        assertEquals(0, summary.unreadMentionCount)
        assertNull(summary.firstUnreadMentionMessageId)
    }

    @Test
    fun chatSummaryDto_decodesCountAndFirstId_andIgnoresIdWhenCountIsZero() {
        val with =
            json.decodeFromString<BackendChatSummary>(
                """{"room_id":"r","room_type":"group","name":"g","unread_mention_count":2,"first_unread_mention_message_id":"m1"}""",
            ).toDomain()
        assertEquals(2, with.unreadMentionCount)
        assertEquals("m1", with.firstUnreadMentionMessageId)
        val zero =
            json.decodeFromString<BackendChatSummary>(
                """{"room_id":"r","room_type":"group","name":"g","unread_mention_count":0,"first_unread_mention_message_id":"m1"}""",
            ).toDomain()
        assertEquals(0, zero.unreadMentionCount)
        assertNull(zero.firstUnreadMentionMessageId)
        val nulls =
            json.decodeFromString<BackendChatSummary>(
                """{"room_id":"r","room_type":"group","name":"g","unread_mention_count":null,"first_unread_mention_message_id":null}""",
            ).toDomain()
        assertEquals(0, nulls.unreadMentionCount)
    }

    // endregion

    // region 口径

    @Test
    fun mentionsUser_byIdOrMentionAll_excludesSelfDeletedSystemAndLocal() {
        assertTrue(MentionTracking.mentionsUser(msg("a", 1, mentioned = listOf(me)), me))
        assertTrue(MentionTracking.mentionsUser(msg("a", 1, all = true), me))
        assertFalse("没 @ 我", MentionTracking.mentionsUser(msg("a", 1, mentioned = listOf("other")), me))
        assertFalse("自己 @ 自己不计", MentionTracking.mentionsUser(msg("a", 1, sender = me, mentioned = listOf(me)), me))
        assertFalse("已撤回不计", MentionTracking.mentionsUser(msg("a", 1, mentioned = listOf(me), deleted = true), me))
        assertFalse("系统消息不计", MentionTracking.mentionsUser(msg("a", 1, all = true, type = "system"), me))
        assertFalse("本地待发不计", MentionTracking.mentionsUser(msg("local-1", 1, all = true), me))
        assertFalse("未发送成功不计", MentionTracking.mentionsUser(msg("a", 1, all = true, status = MessageStatus.Pending), me))
        assertFalse("没有当前用户不计", MentionTracking.mentionsUser(msg("a", 1, all = true), null))
    }

    @Test
    fun afterIncoming_incrementsAndKeepsEarliest() {
        var state = MentionTracking.State.None
        state = MentionTracking.afterIncoming(state, msg("m1", 1, mentioned = listOf(me)), me, alreadyCached = false)
        assertEquals(MentionTracking.State(1, "m1"), state)
        // 之后的 @ 只加计数，最早一条不变。
        state = MentionTracking.afterIncoming(state, msg("m2", 2, all = true), me, alreadyCached = false)
        assertEquals(MentionTracking.State(2, "m1"), state)
    }

    @Test
    fun afterIncoming_ignoresNonMentionsSelfAndAlreadyCached() {
        val start = MentionTracking.State(1, "m1")
        assertEquals(start, MentionTracking.afterIncoming(start, msg("m2", 2), me, alreadyCached = false))
        assertEquals(start, MentionTracking.afterIncoming(start, msg("m3", 3, sender = me, mentioned = listOf(me)), me, alreadyCached = false))
        assertEquals("回显 / 重放的同一条不重复计", start, MentionTracking.afterIncoming(start, msg("m1", 1, mentioned = listOf(me)), me, alreadyCached = true))
    }

    @Test
    fun afterRead_dropsReadMentionsAndMovesFirst() {
        val messages =
            listOf(
                msg("m1", 1_000, mentioned = listOf(me)),
                msg("m2", 2_000),
                msg("m3", 3_000, all = true),
                msg("m4", 4_000, mentioned = listOf(me)),
            )
        val previous = MentionTracking.State(3, "m1")
        // 读到 m1：还剩 m3、m4，最早一条是 m3。
        assertEquals(
            MentionTracking.State(2, "m3"),
            MentionTracking.afterRead(previous, messages, me, Instant.ofEpochMilli(1_000), "m1"),
        )
        // 读到 m3：只剩 m4。
        assertEquals(
            MentionTracking.State(1, "m4"),
            MentionTracking.afterRead(previous, messages, me, Instant.ofEpochMilli(3_000), "m3"),
        )
        // 读到最新：全部读完。
        assertEquals(MentionTracking.State.None, MentionTracking.afterRead(previous, messages, me, Instant.ofEpochMilli(4_000), "m4"))
    }

    @Test
    fun afterRead_neverExceedsPreviousCount_andNoopWhenNone() {
        val messages = listOf(msg("m3", 3_000, mentioned = listOf(me)), msg("m4", 4_000, mentioned = listOf(me)))
        // 服务端说只有 1 条未读 @（缓存里多出来的是已读的更早消息之外的重复）：以较小值为准。
        assertEquals(1, MentionTracking.afterRead(MentionTracking.State(1, "m3"), messages, me, Instant.ofEpochMilli(0), null).count)
        assertEquals(MentionTracking.State.None, MentionTracking.afterRead(MentionTracking.State.None, messages, me, Instant.ofEpochMilli(0), null))
    }

    @Test
    fun stateOf_readsSummaryFields() {
        val summary =
            ChatSummary(roomId = "r", title = "g", roomType = ChatRoomType.Group, lastMessagePreview = "", unreadMentionCount = 3, firstUnreadMentionMessageId = "m9")
        assertEquals(MentionTracking.State(3, "m9"), MentionTracking.stateOf(summary))
        assertEquals(MentionTracking.State.None, MentionTracking.stateOf(null))
    }

    // endregion

    // region 落点（T011）

    @Test
    fun openLanding_prefersMentionWhenAvailable() {
        assertEquals(ChatOpenLanding.Mention("m5"), chooseOpenLanding("m5", "m2") { it == "m5" })
    }

    @Test
    fun openLanding_fallsBackToFirstUnreadThenBottom() {
        // @ 的那条已不可见（被删 / 隐藏 / 超出加载范围）：回落到第一条未读，不报错。
        assertEquals(ChatOpenLanding.FirstUnread("m2"), chooseOpenLanding("m5", "m2") { false })
        assertEquals(ChatOpenLanding.FirstUnread("m2"), chooseOpenLanding(null, "m2") { true })
        assertEquals(ChatOpenLanding.FirstUnread("m2"), chooseOpenLanding("", "m2") { true })
        assertEquals(ChatOpenLanding.Bottom, chooseOpenLanding("m5", null) { false })
        assertEquals(ChatOpenLanding.Bottom, chooseOpenLanding(null, null) { true })
    }

    @Test
    fun openLanding_returnsBottomWhenCallerConfirmsNoUnread() {
        assertEquals(ChatOpenLanding.Bottom, chooseOpenLanding("m5", "m2", hasUnread = false) { true })
        assertEquals(ChatOpenLanding.Bottom, chooseOpenLanding("m5", null, hasUnread = false) { true })
        assertEquals(ChatOpenLanding.Mention("m5"), chooseOpenLanding("m5", "m2", hasUnread = true) { true })
    }

    // endregion

    // region 会话内“@”按钮（T012）

    @Test
    fun unreadMentionIds_filtersByBaselineAndCapsToCount() {
        val messages =
            listOf(
                msg("m1", 1_000, mentioned = listOf(me)),
                msg("m2", 2_000, mentioned = listOf(me)),
                msg("m3", 3_000, all = true),
                msg("m4", 4_000),
            )
        assertEquals(listOf("m2", "m3"), unreadMentionMessageIds(messages, me, Instant.ofEpochMilli(1_000), "m1", maxCount = 5))
        // 水位未知：未读的一定是最新的几条，按会话未读 @ 数截取。
        assertEquals(listOf("m3"), unreadMentionMessageIds(messages, me, null, null, maxCount = 1))
        assertEquals(emptyList<String>(), unreadMentionMessageIds(messages, me, null, null, maxCount = 0))
    }

    @Test
    fun nextMentionJump_walksInTimeOrderAndWraps() {
        val ids = listOf("m2", "m3", "m5")
        assertEquals("m2", nextMentionJumpTarget(ids, null, null))
        assertEquals("m3", nextMentionJumpTarget(ids, "m2", null))
        assertEquals("m5", nextMentionJumpTarget(ids, "m3", null))
        assertEquals("绕回最早一条", "m2", nextMentionJumpTarget(ids, "m5", null))
        // 上一条已读掉（不在列表里）：从头取最早未读。
        assertEquals("m2", nextMentionJumpTarget(ids, "m1", null))
    }

    @Test
    fun nextMentionJump_usesSummaryFirstIdWhenNothingLoaded() {
        assertEquals("m9", nextMentionJumpTarget(emptyList(), null, "m9"))
        assertNull(nextMentionJumpTarget(emptyList(), null, null))
        assertNull(nextMentionJumpTarget(emptyList(), null, ""))
    }

    // endregion
}
