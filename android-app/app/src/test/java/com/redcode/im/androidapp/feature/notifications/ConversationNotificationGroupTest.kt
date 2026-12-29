package com.redcode.im.androidapp.feature.notifications

import com.redcode.im.androidapp.di.SessionNotificationCleanup
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 审查 #5：撤销单会话通知时以系统显示的子通知判断是否撤摘要；历史可从系统通知恢复。 */
class ConversationNotificationGroupTest {
    private val a = MessageNotificationIds.forRoom("room-a")
    private val b = MessageNotificationIds.forRoom("room-b")

    @Test
    fun keepsSummaryWhileOtherChildrenAreShownEvenWithEmptyHistory() {
        // 进程重启：内存历史为空，但系统里还有上一进程发出的 A、B 两条会话通知。
        assertFalse(ConversationNotificationGroup.shouldCancelSummary(setOf(a, b), cancelledId = a, historyRoomIds = emptySet()))
    }

    @Test
    fun cancelsSummaryOnlyWhenLastChildGone() {
        assertTrue(ConversationNotificationGroup.shouldCancelSummary(setOf(a), cancelledId = a, historyRoomIds = emptySet()))
        assertTrue(ConversationNotificationGroup.shouldCancelSummary(emptySet(), cancelledId = a, historyRoomIds = emptySet()))
        // 刚发出、系统还没列出的会话仍在历史里：保守保留摘要。
        assertFalse(ConversationNotificationGroup.shouldCancelSummary(setOf(a), cancelledId = a, historyRoomIds = setOf("room-b")))
    }

    @Test
    fun fallsBackToHistoryWhenSystemUnavailable() {
        assertTrue(ConversationNotificationGroup.shouldCancelSummary(null, a, emptySet()))
        assertFalse(ConversationNotificationGroup.shouldCancelSummary(null, a, setOf("room-b")))
    }

    @Test
    fun summaryCountUsesSystemOrHistory() {
        assertEquals(2, ConversationNotificationGroup.summaryCount(setOf(a, b), setOf("room-a")))
        assertEquals(1, ConversationNotificationGroup.summaryCount(null, setOf("room-a")))
    }

    @Test
    fun historyRestoreOnlyFillsEmptyRoom() {
        val history = ConversationNotificationHistory(maxLines = 3)
        val restored = (1..5).map { ConversationNotificationLine("Ana", "m$it", it.toLong()) }
        history.restore("room-a", restored)
        assertEquals(listOf("m3", "m4", "m5"), history.lines("room-a").map { it.text })
        history.restore("room-a", listOf(ConversationNotificationLine("Ana", "x", 9)))
        assertEquals(listOf("m3", "m4", "m5"), history.lines("room-a").map { it.text })
        // 划掉（deleteIntent）后历史清空，下一条消息不再带旧行。
        history.remove("room-a")
        assertEquals(listOf("new"), history.append("room-a", ConversationNotificationLine("Ana", "new", 10)).map { it.text })
    }

    @Test
    fun sessionCleanupOnEndOrSwitch() {
        assertTrue(SessionNotificationCleanup.shouldClear("u1", null))
        assertTrue(SessionNotificationCleanup.shouldClear("u1", "u2"))
        assertFalse(SessionNotificationCleanup.shouldClear(null, "u1"))
        assertFalse(SessionNotificationCleanup.shouldClear("u1", "u1"))
    }

    @Test
    fun alternateChannelsInheritMainImportance() {
        assertEquals(MessageAlertChannelSeed.IMPORTANCE_HIGH, MessageAlertChannelSeed.importanceFor(null))
        assertEquals(MessageAlertChannelSeed.IMPORTANCE_HIGH, MessageAlertChannelSeed.importanceFor(MessageAlertChannelSeed.IMPORTANCE_UNSPECIFIED))
        assertEquals(0, MessageAlertChannelSeed.importanceFor(0))
        assertEquals(3, MessageAlertChannelSeed.importanceFor(3))
    }
}
