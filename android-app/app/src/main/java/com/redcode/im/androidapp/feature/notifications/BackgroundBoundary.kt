package com.redcode.im.androidapp.feature.notifications

enum class AppForegroundEvent {
    Resume,
    Pause,
    Stop,
}

object AppForegroundTracker {
    fun next(
        current: Boolean,
        event: AppForegroundEvent,
    ): Boolean =
        when (event) {
            AppForegroundEvent.Resume -> true
            AppForegroundEvent.Pause,
            AppForegroundEvent.Stop -> false
        }
}

object BackgroundNotificationPolicy {
    fun shouldNotify(
        appInForeground: Boolean,
        notificationsEnabled: Boolean,
    ): Boolean = !appInForeground && notificationsEnabled
}

object LiveWebSocketNotificationPolicy {
    fun shouldNotify(
        appInForeground: Boolean,
        notificationsEnabled: Boolean,
        activeRoomId: String?,
        currentUserId: String?,
        message: NotificationMessage,
    ): Boolean {
        if (!notificationsEnabled) return false
        if (message.isSystemMessage) return true
        if (message.senderId != null && message.senderId == currentUserId) return false
        return !appInForeground || activeRoomId != message.roomId
    }
}
