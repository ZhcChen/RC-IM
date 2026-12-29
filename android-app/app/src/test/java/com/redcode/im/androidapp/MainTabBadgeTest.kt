package com.redcode.im.androidapp

import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.core.model.FriendRequestStatus
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class MainTabBadgeTest {
    @Test
    fun mainTabBadgeCounts_aggregatesUnreadMessagesAndIncomingRequests() {
        val counts =
            mainTabBadgeCounts(
                chats =
                    listOf(
                        chatSummary("room-a", unreadCount = 2),
                        chatSummary("room-b", unreadCount = 3),
                        chatSummary("room-c", unreadCount = -1),
                    ),
                incomingRequests =
                    listOf(
                        FriendRequest("pending", FriendRequestStatus.Pending, "user-a", "A"),
                        FriendRequest("accepted", FriendRequestStatus.Accepted, "user-b", "B"),
                        FriendRequest("outgoing", FriendRequestStatus.Pending, "user-c", "C", isIncoming = false),
                    ),
            )

        assertEquals(5, counts[MainTab.Chats])
        assertEquals(1, counts[MainTab.Contacts])
        assertNull(counts[MainTab.Settings])
        assertNull(counts[MainTab.Mine])
    }

    @Test
    fun mainTabBadgeCounts_contactsTabIsFriendRequestsPlusGroupInvitations() {
        val requests = listOf(FriendRequest("pending", FriendRequestStatus.Pending, "user-a", "A"))
        assertEquals(3, mainTabBadgeCounts(emptyList(), requests, pendingGroupInvitations = 2)[MainTab.Contacts])
        assertEquals(2, mainTabBadgeCounts(emptyList(), emptyList(), pendingGroupInvitations = 2)[MainTab.Contacts])
        assertNull(mainTabBadgeCounts(emptyList(), emptyList(), pendingGroupInvitations = 0)[MainTab.Contacts])
    }

    @Test
    fun mainTabBadgeCounts_excludesMutedChatsUntilTimedMuteExpires() {
        // 015 FR-025：静音会话（is_muted 或通知模式静音）不计入底栏总未读；定时静音到期后重新计入。
        val now = java.time.Instant.parse("2026-12-07T10:00:00Z")
        val chats =
            listOf(
                chatSummary("plain", unreadCount = 2),
                chatSummary("muted-forever", unreadCount = 5).copy(isMuted = true),
                chatSummary("muted-mode", unreadCount = 7).copy(notificationMode = com.redcode.im.androidapp.core.model.ChatNotificationMode.Muted),
                chatSummary("muted-timed", unreadCount = 11).copy(isMuted = true, mutedUntil = now.plusSeconds(60)),
                chatSummary("muted-expired", unreadCount = 3).copy(isMuted = true, mutedUntil = now.minusSeconds(1)),
            )

        assertEquals(5, mainTabBadgeCounts(chats, emptyList(), now = now)[MainTab.Chats])
        // 全部会话都静音时不显示角标。
        assertNull(mainTabBadgeCounts(chats.filter { it.roomId.startsWith("muted-") && it.roomId != "muted-expired" }, emptyList(), now = now)[MainTab.Chats])
    }

    @Test
    fun bottomTabBadgeLabel_hidesEmptyAndCapsLargeCounts() {
        assertNull(bottomTabBadgeLabel(0))
        assertNull(bottomTabBadgeLabel(-1))
        assertEquals("1", bottomTabBadgeLabel(1))
        assertEquals("99", bottomTabBadgeLabel(99))
        assertEquals("99+", bottomTabBadgeLabel(100))
    }

    private fun chatSummary(
        roomId: String,
        unreadCount: Int,
    ) =
        ChatSummary(
            roomId = roomId,
            title = roomId,
            roomType = ChatRoomType.Group,
            lastMessagePreview = "",
            unreadCount = unreadCount,
        )
}
