package com.redcode.im.androidapp.feature.chat.v4

import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.ui.v4.v4Colors
import java.time.Instant
import java.time.ZoneId
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** v4 聊天页纯逻辑：气泡类型选择、连续消息合并、未读分隔线、转发来源、发送者名与顶栏规则、气泡外形与配色。 */
class V4ChatTimelineModelsTest {
    private val zone = ZoneId.of("UTC")
    private val base = Instant.parse("2026-11-20T10:00:00Z")

    private fun message(
        id: String,
        sender: String = "u-1",
        text: String = "hola",
        minutes: Long = 0,
        status: MessageStatus = MessageStatus.Sent,
        parts: List<MessagePart> = emptyList(),
        deleted: Boolean = false,
        recalledByAdmin: Boolean = false,
        messageType: String? = null,
        rawJson: String? = null,
    ) = ChatMessage(
        id = id,
        roomId = "room",
        senderId = sender,
        senderName = sender,
        text = text,
        status = status,
        createdAt = base.plusSeconds(minutes * 60),
        isDeleted = deleted,
        recalledByAdmin = recalledByAdmin,
        parts = parts,
        messageType = messageType,
        rawJson = rawJson,
    )

    private fun part(type: MessagePartType, key: String = "k-${type.name}", rawType: String? = null, pollId: String? = null, text: String? = null) =
        MessagePart(
            position = 0,
            type = type,
            text = text,
            attachment = if (type == MessagePartType.Text) null else MessageAttachment(key = key),
            pollId = pollId,
            rawType = rawType,
        )

    // ---------- 气泡类型 ----------

    @Test
    fun bubbleKind_textMediaFileVoice() {
        assertEquals(V4BubbleKind.Text, v4BubbleKind(message("t"), pollsAvailable = true))
        assertEquals(V4BubbleKind.Media, v4BubbleKind(message("i", text = "[图片]", parts = listOf(part(MessagePartType.Image))), true))
        // 相册（多张图片 / 视频）仍是媒体气泡。
        assertEquals(
            V4BubbleKind.Media,
            v4BubbleKind(message("a", text = "", parts = listOf(part(MessagePartType.Image, "a"), part(MessagePartType.Video, "b"))), true),
        )
        // 图片 + 说明文字。
        assertEquals(V4BubbleKind.MediaCaption, v4BubbleKind(message("c", text = "mira esto", parts = listOf(part(MessagePartType.Image))), true))
        assertEquals(V4BubbleKind.File, v4BubbleKind(message("f", text = "[文件]", parts = listOf(part(MessagePartType.File))), true))
        assertEquals(V4BubbleKind.File, v4BubbleKind(message("f2", text = "contrato", parts = listOf(part(MessagePartType.File))), true))
        assertEquals(V4BubbleKind.Voice, v4BubbleKind(message("v", text = "[语音]", parts = listOf(part(MessagePartType.Audio))), true))
        // 图片与语音混排按带说明的媒体气泡处理。
        assertEquals(
            V4BubbleKind.MediaCaption,
            v4BubbleKind(message("m", text = "", parts = listOf(part(MessagePartType.Image, "a"), part(MessagePartType.Audio, "b"))), true),
        )
    }

    @Test
    fun bubbleKind_recalledSystemPollAndUnknown() {
        // 撤回优先于其它类型；管理员撤回单独区分。两者都是居中胶囊，不是气泡。
        val recalled = v4BubbleKind(message("r", deleted = true, parts = listOf(part(MessagePartType.Image))), true)
        assertEquals(V4BubbleKind.Recalled, recalled)
        assertFalse(recalled.isBubble)
        val byAdmin = v4BubbleKind(message("ra", deleted = true, recalledByAdmin = true), true)
        assertEquals(V4BubbleKind.RecalledByAdmin, byAdmin)
        assertFalse(byAdmin.isBubble)
        // 投票：有投票仓库时是投票卡片，没有时按普通消息。
        val poll = message("p", text = "¿Almuerzo?", parts = listOf(part(MessagePartType.Text, pollId = "poll-1", text = "¿Almuerzo?")))
        assertEquals(V4BubbleKind.Poll, v4BubbleKind(poll, pollsAvailable = true))
        assertEquals(V4BubbleKind.Text, v4BubbleKind(poll, pollsAvailable = false))
        // 未知类型（T021 规则）：有文字显示文字，没有文字显示占位。
        assertEquals(V4BubbleKind.Text, v4BubbleKind(message("u1", text = "texto de respaldo", messageType = "hologram"), true))
        assertEquals(V4BubbleKind.Unsupported, v4BubbleKind(message("u2", text = "", messageType = "hologram"), true))
        assertEquals(
            V4BubbleKind.Unsupported,
            v4BubbleKind(message("u3", text = "", parts = listOf(MessagePart(position = 0, type = MessagePartType.Text, rawType = "sticker_v9"))), true),
        )
        // 未知部件但带降级文字：按文字显示。
        assertEquals(
            V4BubbleKind.Text,
            v4BubbleKind(message("u4", text = "", parts = listOf(MessagePart(position = 0, type = MessagePartType.Text, text = "ver en v5", rawType = "sticker_v9"))), true),
        )
        assertTrue(V4BubbleKind.entries.filter { !it.isBubble }.toSet() == setOf(V4BubbleKind.System, V4BubbleKind.RecalledByAdmin, V4BubbleKind.Recalled))
    }

    // ---------- 连续消息合并 ----------

    @Test
    fun groupings_sameSenderRunsShareNameAvatarAndTail() {
        val messages =
            listOf(
                message("a1", sender = "ana", minutes = 0),
                message("a2", sender = "ana", minutes = 1),
                message("a3", sender = "ana", minutes = 2),
                message("b1", sender = "beto", minutes = 3),
                message("m1", sender = "me", minutes = 4),
            )
        val g = v4MessageGroupings(messages, pollsAvailable = true, zone = zone)
        // 组内首条显示名字，末条显示头像和尾巴。
        assertTrue(g.getValue("a1").showSenderName(isGroup = true, isSelf = false))
        assertFalse(g.getValue("a2").showSenderName(isGroup = true, isSelf = false))
        assertFalse(g.getValue("a3").showSenderName(isGroup = true, isSelf = false))
        assertFalse(g.getValue("a1").showAvatar(isGroup = true, isSelf = false))
        assertFalse(g.getValue("a2").showAvatar(isGroup = true, isSelf = false))
        assertTrue(g.getValue("a3").showAvatar(isGroup = true, isSelf = false))
        assertEquals(listOf(false, false, true, true, true), messages.map { g.getValue(it.id).showTail })
        assertEquals(listOf(false, true, true, false, false), messages.map { g.getValue(it.id).continuesPrevious })
        // 私聊、自己的消息不显示名字和头像。
        assertFalse(g.getValue("a1").showSenderName(isGroup = false, isSelf = false))
        assertFalse(g.getValue("a3").showAvatar(isGroup = false, isSelf = false))
        assertFalse(g.getValue("m1").showSenderName(isGroup = true, isSelf = true))
        assertFalse(g.getValue("m1").showAvatar(isGroup = true, isSelf = true))
    }

    @Test
    fun groupings_breakOnDayChangeSystemMessagesAndUnreadSeparator() {
        val day1 = message("d1", sender = "ana", minutes = 0)
        val day2 = message("d2", sender = "ana", minutes = 24 * 60)
        val recalled = message("r", sender = "ana", minutes = 24 * 60 + 1, deleted = true)
        val after = message("d3", sender = "ana", minutes = 24 * 60 + 2)
        val last = message("d4", sender = "ana", minutes = 24 * 60 + 3)
        val g = v4MessageGroupings(listOf(day1, day2, recalled, after, last), pollsAvailable = true, zone = zone)
        // 跨天不合并（中间有日期胶囊）。
        assertFalse(g.getValue("d1").continuesNext)
        assertFalse(g.getValue("d2").continuesPrevious)
        // 撤回提示是居中胶囊，把前后拆成两组。
        assertFalse(g.getValue("d2").continuesNext)
        assertFalse(g.getValue("d3").continuesPrevious)
        assertTrue(g.getValue("d3").continuesNext)
        // 未读分隔线所在的消息另起一组。
        val split = v4MessageGroupings(listOf(after, last), pollsAvailable = true, breakBefore = "d4", zone = zone)
        assertFalse(split.getValue("d3").continuesNext)
        assertFalse(split.getValue("d4").continuesPrevious)
        assertEquals(V4MessageGrouping.Standalone, v4MessageGroupings(listOf(day1), true, zone = zone).getValue("d1"))
    }

    // ---------- 未读分隔线 ----------

    @Test
    fun unreadSeparator_anchorsAtEarliestOfLastUnreadIncomingMessages() {
        val messages =
            listOf(
                message("o1", sender = "ana", minutes = 0),
                message("m1", sender = "me", minutes = 1),
                message("o2", sender = "ana", minutes = 2),
                message("o3", sender = "ana", minutes = 3),
                message("m2", sender = "me", minutes = 4, status = MessageStatus.Pending),
                message("o4", sender = "ana", minutes = 5),
            )
        assertEquals("o4", v4UnreadSeparatorAnchor(messages, "me", unreadCount = 1))
        assertEquals("o2", v4UnreadSeparatorAnchor(messages, "me", unreadCount = 3))
        // 未读数多于已加载的他人消息：取已加载的最早一条。
        assertEquals("o1", v4UnreadSeparatorAnchor(messages, "me", unreadCount = 50))
        // 没有未读、或全是自己的消息：不显示。
        assertNull(v4UnreadSeparatorAnchor(messages, "me", unreadCount = 0))
        assertNull(v4UnreadSeparatorAnchor(messages.filter { it.senderId == "me" }, "me", unreadCount = 2))
        assertNull(v4UnreadSeparatorAnchor(emptyList(), "me", unreadCount = 2))
    }

    @Test
    fun firstUnreadAnchor_followsServerWatermarkNotUnreadCountdown() {
        // 015 FR-020：锚点按服务端水位；本地未读数与水位不一致时以水位为准。
        val messages =
            listOf(
                message("o1", sender = "ana", minutes = 0),
                message("o2", sender = "ana", minutes = 1),
                message("m1", sender = "me", minutes = 2),
                message("s1", sender = "ana", minutes = 3, messageType = "system"),
                message("o3", sender = "ana", minutes = 4),
                message("o4", sender = "ana", minutes = 5),
            )
        val watermarkAtO2 = base.plusSeconds(60)
        // 水位在 o2：第一条未读是 o3（跳过自己的消息与系统提示），与未读数倒数（=1 → o4）不同。
        assertEquals("o3", v4FirstUnreadAnchor(messages, "me", unreadCount = 1, lastReadAt = watermarkAtO2, lastReadMessageId = "o2"))
        // 同一时间戳按 id 排序：水位点名 o2 时同刻更大的 id 仍算未读。
        val sameInstant = listOf(message("o2", sender = "ana", minutes = 1), message("o2b", sender = "ana", minutes = 1))
        assertEquals("o2b", v4FirstUnreadAnchor(sameInstant, "me", unreadCount = 1, lastReadAt = watermarkAtO2, lastReadMessageId = "o2"))
        // 第一条未读不在已加载范围（水位早于已加载的最早消息）：取已加载的最早一条未读。
        assertEquals("o1", v4FirstUnreadAnchor(messages, "me", unreadCount = 80, lastReadAt = base.minusSeconds(3_600)))
        // 未读为 0、或水位之后没有他人消息：落在底部（null）。
        assertNull(v4FirstUnreadAnchor(messages, "me", unreadCount = 0, lastReadAt = watermarkAtO2))
        assertNull(v4FirstUnreadAnchor(messages, "me", unreadCount = 2, lastReadAt = base.plusSeconds(600)))
        // 没有水位（取阅读位置失败 / 旧服务端）：退回按未读数倒数，并忽略本地合成的对方操作记录。
        val withPeerEvent = messages + message("peer-event-1", sender = "ana", minutes = 6)
        assertEquals("o4", v4FirstUnreadAnchor(withPeerEvent, "me", unreadCount = 1, lastReadAt = null))
        // 拉取阅读位置失败且无水位（allowOldestFallback = false）：未读数超出已加载他人消息时不盲目退到最老缓存；小未读数仍精准落点。
        assertNull(v4FirstUnreadAnchor(withPeerEvent, "me", unreadCount = 10, lastReadAt = null, allowOldestFallback = false))
        assertEquals("o4", v4FirstUnreadAnchor(withPeerEvent, "me", unreadCount = 1, lastReadAt = null, allowOldestFallback = false))
        assertEquals("o1", v4FirstUnreadAnchor(withPeerEvent, "me", unreadCount = 4, lastReadAt = null, allowOldestFallback = false))
        assertEquals("o1", v4FirstUnreadAnchor(withPeerEvent, "me", unreadCount = 10, lastReadAt = null, allowOldestFallback = true))
    }

    // ---------- 转发来源 ----------

    @Test
    fun forwardSource_readsRawJsonAndHonoursMemberProfilePrivacy() {
        val raw =
            """{"id":"m","content":"hola","forward_message":{"message_id":"o","room_id":"r","sender_id":"0123456789abcdef","sender_username":"5215512345678","sender_nickname":"Laura"}}"""
        assertEquals(V4ForwardSource("0123456789abcdef", "Laura"), v4ForwardSource(raw, adminOnly = false))
        // 昵称为空：开关关闭回落账号；开关开启不回落账号（显示 id 前 8 位）。
        val noNickname = raw.replace("\"sender_nickname\":\"Laura\"", "\"sender_nickname\":null")
        assertEquals("5215512345678", v4ForwardSource(noNickname, adminOnly = false)!!.senderName)
        assertEquals("01234567", v4ForwardSource(noNickname, adminOnly = true)!!.senderName)
        // 不是转发、旧缓存没有原始 JSON、JSON 损坏、字段类型不对：都不显示来源，也不抛异常。
        assertNull(v4ForwardSource("""{"id":"m","content":"hola"}""", adminOnly = false))
        assertNull(v4ForwardSource("""{"id":"m","forward_message":null}""", adminOnly = false))
        assertNull(v4ForwardSource(null, adminOnly = false))
        assertNull(v4ForwardSource("", adminOnly = false))
        assertNull(v4ForwardSource("""{"forward_message":{"sender_id":""", adminOnly = false))
        assertNull(v4ForwardSource("""{"forward_message":"x"}""", adminOnly = false))
        assertNull(v4ForwardSource("""{"forward_message":{"sender_nickname":"sin id"}}""", adminOnly = false))
    }

    // ---------- 顶栏 ----------

    @Test
    fun groupMemberCount_hiddenFromPlainMembersWhenProfilesAreAdminOnly() {
        GroupMemberRole.entries.forEach { role -> assertTrue(v4GroupMemberCountVisible(adminOnly = false, role = role)) }
        assertTrue(v4GroupMemberCountVisible(adminOnly = true, role = GroupMemberRole.Owner))
        assertTrue(v4GroupMemberCountVisible(adminOnly = true, role = GroupMemberRole.Admin))
        assertFalse(v4GroupMemberCountVisible(adminOnly = true, role = GroupMemberRole.Member))
    }

    @Test
    fun backUnreadLabel_hidesZeroAndCapsAt99() {
        assertNull(v4BackUnreadLabel(0))
        assertNull(v4BackUnreadLabel(-3))
        assertEquals("1", v4BackUnreadLabel(1))
        assertEquals("99", v4BackUnreadLabel(99))
        assertEquals("99+", v4BackUnreadLabel(100))
    }

    @Test
    fun senderNameColorIndex_isStableAndInRange() {
        val ids = listOf("u-1", "u-2", "0123456789abcdef", "", "张三")
        ids.forEach { id ->
            val index = v4SenderNameColorIndex(id, 7)
            assertTrue(index in 0 until 7)
            assertEquals(index, v4SenderNameColorIndex(id, 7))
        }
        assertEquals(0, v4SenderNameColorIndex("u-1", 0))
    }

    // ---------- 相册 / 气泡外形与配色 ----------

    @Test
    fun albumLayout_followsPrototypeCounts() {
        assertEquals(V4AlbumLayout.Single, v4AlbumLayout(1))
        assertEquals(V4AlbumLayout.Pair, v4AlbumLayout(2))
        assertEquals(V4AlbumLayout.OneLargeTwoSmall, v4AlbumLayout(3))
        assertEquals(V4AlbumLayout.Grid2, v4AlbumLayout(4))
        assertEquals(V4AlbumLayout.Grid3, v4AlbumLayout(5))
        assertEquals(V4AlbumLayout.Grid3, v4AlbumLayout(9))
    }

    @Test
    fun bubbleShape_tailCornerIsSmallOnTheSenderSide() {
        assertEquals(RoundedCornerShape(topStart = 18.dp, topEnd = 18.dp, bottomEnd = 18.dp, bottomStart = 4.dp), v4BubbleShape(isSelf = false, tail = true))
        assertEquals(RoundedCornerShape(topStart = 18.dp, topEnd = 18.dp, bottomEnd = 4.dp, bottomStart = 18.dp), v4BubbleShape(isSelf = true, tail = true))
        // 组内非末条没有尾巴：四角同为 18dp。
        assertEquals(RoundedCornerShape(18.dp), v4BubbleShape(isSelf = false, tail = false))
        assertEquals(RoundedCornerShape(18.dp), v4BubbleShape(isSelf = true, tail = false))
    }

    @Test
    fun bubblePalette_incomingUsesLinkColor_outgoingUsesUnderlinedTextColor() {
        listOf(false, true).forEach { dark ->
            val colors = v4Colors(dark, "telegram")
            val incoming = v4BubblePalette(colors, isSelf = false)
            assertEquals(colors.bubbleIn, incoming.background)
            assertEquals(colors.text, incoming.text)
            assertEquals(colors.bubbleInMeta, incoming.meta)
            assertEquals(colors.link, incoming.link)
            assertFalse(incoming.linkUnderline)
            assertEquals(colors.accent, incoming.accent)

            val outgoing = v4BubblePalette(colors, isSelf = true)
            assertEquals(colors.bubbleOut, outgoing.background)
            assertEquals(colors.bubbleOutMeta, outgoing.meta)
            // 己方气泡里的片段用当前文字色 + 下划线（原型：保证浅色主色底上的对比度）。
            assertEquals(outgoing.text, outgoing.link)
            assertTrue(outgoing.linkUnderline)
            // 深色主题下己方气泡是主色实底，正文与强调色为白色。
            assertEquals(if (dark) Color.White else colors.text, outgoing.text)
            assertEquals(if (dark) Color.White else colors.bubbleOutMeta, outgoing.accent)
        }
    }
}
