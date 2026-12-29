package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.feature.notifications.AppForegroundEvent
import com.redcode.im.androidapp.feature.notifications.AppForegroundTracker
import com.redcode.im.androidapp.feature.notifications.BackgroundNotificationPolicy
import com.redcode.im.androidapp.feature.notifications.LiveWebSocketNotificationPolicy
import com.redcode.im.androidapp.feature.notifications.NotificationMessage
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class BackgroundBoundaryTest {
    @Test
    fun foregroundTracker_movesToFalseOnPauseAndStop() {
        assertTrue(AppForegroundTracker.next(current = true, event = AppForegroundEvent.Resume))
        assertFalse(AppForegroundTracker.next(current = true, event = AppForegroundEvent.Pause))
        assertFalse(AppForegroundTracker.next(current = true, event = AppForegroundEvent.Stop))
        assertTrue(AppForegroundTracker.next(current = false, event = AppForegroundEvent.Resume))
        assertFalse(AppForegroundTracker.next(current = false, event = AppForegroundEvent.Stop))
    }

    @Test
    fun notificationPolicy_onlyNotifiesWhenBackgroundAndEnabled() {
        assertFalse(BackgroundNotificationPolicy.shouldNotify(appInForeground = true, notificationsEnabled = true))
        assertFalse(BackgroundNotificationPolicy.shouldNotify(appInForeground = false, notificationsEnabled = false))
        assertTrue(BackgroundNotificationPolicy.shouldNotify(appInForeground = false, notificationsEnabled = true))
    }

    @Test
    fun liveWebSocketPolicy_notifiesForegroundMessagesOutsideTheActiveChat() {
        val incoming = notificationMessage(roomId = "room-other", senderId = "user-other")

        assertTrue(
            LiveWebSocketNotificationPolicy.shouldNotify(
                appInForeground = true,
                notificationsEnabled = true,
                activeRoomId = "room-current",
                currentUserId = "user-me",
                message = incoming,
            ),
        )
        assertTrue(
            LiveWebSocketNotificationPolicy.shouldNotify(
                appInForeground = false,
                notificationsEnabled = true,
                activeRoomId = "room-other",
                currentUserId = "user-me",
                message = incoming,
            ),
        )
    }

    @Test
    fun liveWebSocketPolicy_suppressesOwnAndActiveChatMessagesButKeepsSystemMessages() {
        assertFalse(
            LiveWebSocketNotificationPolicy.shouldNotify(
                appInForeground = true,
                notificationsEnabled = true,
                activeRoomId = "room-1",
                currentUserId = "user-me",
                message = notificationMessage(roomId = "room-1", senderId = "user-other"),
            ),
        )
        assertFalse(
            LiveWebSocketNotificationPolicy.shouldNotify(
                appInForeground = false,
                notificationsEnabled = true,
                activeRoomId = null,
                currentUserId = "user-me",
                message = notificationMessage(roomId = "room-1", senderId = "user-me"),
            ),
        )
        assertTrue(
            LiveWebSocketNotificationPolicy.shouldNotify(
                appInForeground = true,
                notificationsEnabled = true,
                activeRoomId = "room-1",
                currentUserId = "user-me",
                message = notificationMessage(roomId = "room-1", senderId = "user-me", messageType = "system"),
            ),
        )
        assertFalse(
            LiveWebSocketNotificationPolicy.shouldNotify(
                appInForeground = true,
                notificationsEnabled = false,
                activeRoomId = null,
                currentUserId = "user-me",
                message = notificationMessage(roomId = "room-1", senderId = "user-other"),
            ),
        )
    }

    private fun notificationMessage(
        roomId: String,
        senderId: String,
        messageType: String = "text",
    ) =
        NotificationMessage(
            roomId = roomId,
            roomType = "private",
            chatName = "Chat",
            senderName = "Sender",
            text = "message",
            senderId = senderId,
            messageType = messageType,
        )
}
