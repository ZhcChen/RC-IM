package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageStatus
import java.time.Instant
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 015 FR-021/FR-022/FR-023：视口已读目标与跳到底部按钮的纯逻辑。 */
class V4ViewportReadTest {
    private val base = Instant.parse("2026-12-07T10:00:00Z")

    private fun msg(id: String, seconds: Long, sender: String = "peer", status: MessageStatus = MessageStatus.Sent) =
        ChatMessage(id, "room", sender, sender, id, status, base.plusSeconds(seconds))

    private val messages =
        listOf(msg("o1", 1), msg("o2", 2), msg("m1", 3, sender = "me"), msg("o3", 4), msg("local-1", 5, status = MessageStatus.Pending))
            .associateBy { it.id }

    private fun target(vararg items: V4VisibleItem, start: Int = 0, end: Int = 1_000, minVisible: Int = 40) =
        v4ViewportReadTarget(items.toList(), start, end, minVisible, "me") { key -> messages[key as? String] }

    @Test
    fun viewportReadTarget_picksNewestIncomingMessageSufficientlyVisible() {
        // 视口内 o1、o2、自己的 m1：取最新的他人消息 o2（日期胶囊等非消息项忽略）。
        assertEquals(
            "o2",
            target(V4VisibleItem("day-o1", 0, 30), V4VisibleItem("o1", 30, 100), V4VisibleItem("o2", 130, 100), V4VisibleItem("m1", 230, 100))?.id,
        )
        // o3 只露出 20px（不足 40px）：不算看到，停在 o2（已读闸门：视口下方的新消息不标已读）。
        assertEquals("o2", target(V4VisibleItem("o2", 800, 100), V4VisibleItem("o3", 980, 200))?.id)
        // 露出足够：算 o3。
        assertEquals("o3", target(V4VisibleItem("o2", 700, 100), V4VisibleItem("o3", 900, 200))?.id)
        // 比阈值矮的项须完整露出。
        assertNull(target(V4VisibleItem("o1", 990, 30)))
        assertEquals("o1", target(V4VisibleItem("o1", 960, 30))?.id)
        // 视口里只有自己的消息与本地待发：没有目标。
        assertNull(target(V4VisibleItem("m1", 0, 100), V4VisibleItem("local-1", 100, 100)))
        // 只露出在视口上方之外的部分：不算。
        assertNull(target(V4VisibleItem("o1", -200, 150)))
    }

    @Test
    fun scrollDownJumpsToFirstUnreadOnlyOnceWhileUnread() {
        assertTrue(v4ScrollDownShouldJumpToFirstUnread(unreadCount = 3, alreadyJumped = false, firstUnreadId = "o2"))
        assertFalse(v4ScrollDownShouldJumpToFirstUnread(unreadCount = 3, alreadyJumped = true, firstUnreadId = "o2"))
        assertFalse(v4ScrollDownShouldJumpToFirstUnread(unreadCount = 0, alreadyJumped = false, firstUnreadId = "o2"))
        assertFalse(v4ScrollDownShouldJumpToFirstUnread(unreadCount = 3, alreadyJumped = false, firstUnreadId = null))
    }
}
