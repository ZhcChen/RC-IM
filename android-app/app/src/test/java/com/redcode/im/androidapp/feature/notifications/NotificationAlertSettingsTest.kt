package com.redcode.im.androidapp.feature.notifications

import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 011 T050：通知提醒方式、角标口径、读后撤销、会话聚合与快捷回复文本。 */
class NotificationAlertSettingsTest {
    private fun chat(
        id: String,
        unread: Int,
        muted: Boolean = false,
        mode: ChatNotificationMode = ChatNotificationMode.All,
    ) = ChatSummary(roomId = id, title = id, roomType = ChatRoomType.Direct, lastMessagePreview = "", unreadCount = unread, isMuted = muted, notificationMode = mode)

    @Test
    fun alertPolicy_picksChannelBySoundAndVibration() {
        val bg = false
        assertEquals(MessageAlertChannel.SoundVibrate, NotificationAlertPolicy.decide(NotificationAlertPreferences(), bg)!!.channel)
        assertEquals(MessageAlertChannel.SoundOnly, NotificationAlertPolicy.decide(NotificationAlertPreferences(vibrate = false), bg)!!.channel)
        assertEquals(MessageAlertChannel.VibrateOnly, NotificationAlertPolicy.decide(NotificationAlertPreferences(sound = false), bg)!!.channel)
        assertEquals(MessageAlertChannel.Silent, NotificationAlertPolicy.decide(NotificationAlertPreferences(sound = false, vibrate = false), bg)!!.channel)
        // 主渠道沿用原 id，用户已有的系统渠道设置不丢；四个渠道 id 互不相同。
        assertEquals("redcode_messages", MessageAlertChannel.SoundVibrate.id)
        assertEquals(4, MessageAlertChannel.entries.map { it.id }.toSet().size)
    }

    @Test
    fun alertPolicy_inAppBannerAndSoundOnlyAffectForeground() {
        val noBanner = NotificationAlertPreferences(inAppBanner = false)
        assertNull(NotificationAlertPolicy.decide(noBanner, appInForeground = true))
        assertFalse(NotificationAlertPolicy.decide(noBanner, appInForeground = false)!!.silent)
        val quiet = NotificationAlertPreferences(inAppSound = false)
        assertTrue(NotificationAlertPolicy.decide(quiet, appInForeground = true)!!.silent)
        assertFalse(NotificationAlertPolicy.decide(quiet, appInForeground = false)!!.silent)
        assertFalse(NotificationAlertPolicy.decide(NotificationAlertPreferences(), appInForeground = true)!!.silent)
    }

    @Test
    fun badge_countsMutedChatsOnlyWhenEnabled() {
        val chats =
            listOf(
                chat("a", 3),
                chat("b", 2, muted = true),
                chat("c", 4, mode = ChatNotificationMode.Muted),
                chat("d", 1, mode = ChatNotificationMode.MentionsOnly),
            )
        assertEquals(10, NotificationRoomTracker.badgeCount(chats, includeMuted = true))
        assertEquals(4, NotificationRoomTracker.badgeCount(chats, includeMuted = false))
    }

    @Test
    fun tracker_capsLauncherBadgeAt99() {
        val tracker = NotificationRoomTracker()
        tracker.update(listOf(chat("a", 99)), includeMuted = true)
        assertEquals(99, tracker.badgeCount)
        tracker.update(listOf(chat("a", 120), chat("b", 30)), includeMuted = true)
        assertEquals(99, tracker.badgeCount)
        tracker.update(listOf(chat("a", 3)), includeMuted = true)
        assertEquals(3, tracker.badgeCount)
    }

    @Test
    fun tracker_reportsOnlyRoomsWhoseUnreadDroppedToZero() {
        val tracker = NotificationRoomTracker()
        // 首次只记基线：未读本来就是 0 的会话不撤（可能是刚弹出通知、列表还没刷新）。
        assertEquals(emptySet<String>(), tracker.update(listOf(chat("a", 2), chat("b", 0)), includeMuted = true))
        assertEquals(2, tracker.badgeCount)
        // a 被读完（本机或他端已读同步）→ 撤销 a；b 仍为 0 不撤。
        assertEquals(setOf("a"), tracker.update(listOf(chat("a", 0), chat("b", 0)), includeMuted = true))
        assertEquals(0, tracker.badgeCount)
        // 再次为 0 不重复撤销；b 来了新消息又读完才撤销。
        assertEquals(emptySet<String>(), tracker.update(listOf(chat("a", 0), chat("b", 1)), includeMuted = true))
        assertEquals(setOf("b"), tracker.update(listOf(chat("a", 0), chat("b", 0)), includeMuted = true))
    }

    @Test
    fun tracker_reportsPartialReadsWithRemainingUnread() {
        // 015 FR-024：未读减少但仍 >0（本机视口已读 / 他端 unread_count 覆盖）→ 只裁掉已读部分。
        val tracker = NotificationRoomTracker()
        tracker.updateReads(listOf(chat("a", 5), chat("b", 2)), includeMuted = true)
        val partial = tracker.updateReads(listOf(chat("a", 2), chat("b", 3)), includeMuted = true)
        assertEquals(mapOf("a" to 2), partial.partiallyRead)
        assertEquals(emptySet<String>(), partial.read)
        // 再读完：整条撤销，不再算部分已读。
        val done = tracker.updateReads(listOf(chat("a", 0), chat("b", 3)), includeMuted = true)
        assertEquals(setOf("a"), done.read)
        assertEquals(emptyMap<String, Int>(), done.partiallyRead)
        // 未变化不重复上报。
        assertEquals(NotificationReadChanges(emptySet(), emptyMap()), tracker.updateReads(listOf(chat("a", 0), chat("b", 3)), includeMuted = true))
    }

    @Test
    fun trim_keepsOnlyUnreadLinesAndLaterReplies() {
        fun line(sender: String?, text: String) = ConversationNotificationLine(sender, text, 0)
        val lines = listOf(line("Bob", "o1"), line(null, "me1"), line("Bob", "o2"), line("Bob", "o3"), line(null, "me2"))
        // 剩 1 条未读：只留 o3 与其后的回复。
        assertEquals(listOf("o3", "me2"), ConversationNotificationTrim.keepUnread(lines, 1).map { it.text })
        assertEquals(listOf("o2", "o3", "me2"), ConversationNotificationTrim.keepUnread(lines, 2).map { it.text })
        // 未读数不少于他人行：原样保留。
        assertEquals(lines, ConversationNotificationTrim.keepUnread(lines, 3))
        assertEquals(lines, ConversationNotificationTrim.keepUnread(lines, 10))
        // 剩 0、或只剩“我”的回复：整条撤销。
        assertEquals(emptyList<ConversationNotificationLine>(), ConversationNotificationTrim.keepUnread(lines, 0))
        assertEquals(emptyList<ConversationNotificationLine>(), ConversationNotificationTrim.keepUnread(listOf(line(null, "me")), 2))

        val history = ConversationNotificationHistory()
        lines.forEach { history.append("r1", it) }
        assertEquals(listOf("o3", "me2"), history.trimToUnread("r1", 1)!!.map { it.text })
        assertEquals(listOf("o3", "me2"), history.lines("r1").map { it.text })
        // 无变化 / 没有历史：不需要重发。
        assertNull(history.trimToUnread("r1", 1))
        assertNull(history.trimToUnread("missing", 1))
        // 全部读完：历史清掉。
        assertEquals(emptyList<ConversationNotificationLine>(), history.trimToUnread("r1", 0))
        assertEquals(emptySet<String>(), history.activeRoomIds())
    }

    @Test
    fun history_groupsLinesPerRoomAndKeepsTheLatest() {
        val history = ConversationNotificationHistory(maxLines = 3)
        (1..5).forEach { history.append("r1", ConversationNotificationLine("Bob", "m$it", it.toLong())) }
        history.append("r2", ConversationNotificationLine("Ann", "hi", 9))
        assertEquals(listOf("m3", "m4", "m5"), history.lines("r1").map { it.text })
        assertEquals(setOf("r1", "r2"), history.activeRoomIds())
        assertTrue(history.remove("r1"))
        assertFalse(history.remove("r1"))
        assertEquals(emptyList<ConversationNotificationLine>(), history.lines("r1"))
        assertEquals(setOf("r2"), history.activeRoomIds())
    }

    @Test
    fun ids_roomNotificationNeverCollidesWithSummary() {
        assertEquals("room-1".hashCode(), MessageNotificationIds.forRoom("room-1"))
        assertTrue((0 until 2000).none { MessageNotificationIds.forRoom("room-$it") == MessageNotificationIds.SUMMARY_ID })
    }

    @Test
    fun replyText_trimsAndRejectsBlank() {
        assertEquals("hola", NotificationReplyText.normalize("  hola \n"))
        assertNull(NotificationReplyText.normalize("   "))
        assertNull(NotificationReplyText.normalize(null))
    }

    @Test
    fun inMemoryDispatcher_recordsCancelledRooms() {
        val dispatcher = InMemoryNotificationDispatcher()
        dispatcher.cancelRoom("r1")
        assertEquals(listOf("r1"), dispatcher.cancelledRooms)
        assertEquals("in-app-banner-off", NotificationSkipReason.InAppBannerOff.code)
    }
}
