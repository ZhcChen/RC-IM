package com.redcode.im.androidapp.feature.notifications

interface AppNotificationDispatcher {
    fun ensureChannels()

    fun showMessageNotification(message: NotificationMessage)

    fun clearAll()

    /** 撤销某会话的系统通知（打开 / 读完该会话后，011 T050）。 */
    fun cancelRoom(roomId: String) {}

    /**
     * 015 FR-024：会话部分已读（剩余 [unreadCount] 条未读）时撤回通知里已读的部分；
     * 剩余为 0 或裁剪后没有他人消息时整条撤销。
     */
    fun trimRoomToUnread(roomId: String, unreadCount: Int) {
        if (unreadCount <= 0) cancelRoom(roomId)
    }
}

class InMemoryNotificationDispatcher(
    private val enabled: Boolean = true,
) : AppNotificationDispatcher {
    val shown = mutableListOf<NotificationMessage>()
    var channelsCreated = false
    var cleared = false
    val cancelledRooms = mutableListOf<String>()

    override fun ensureChannels() {
        channelsCreated = true
    }

    override fun showMessageNotification(message: NotificationMessage) {
        if (enabled) {
            shown += message
        }
    }

    override fun clearAll() {
        cleared = true
    }

    override fun cancelRoom(roomId: String) {
        cancelledRooms += roomId
    }

    val trimmedRooms = mutableListOf<Pair<String, Int>>()

    override fun trimRoomToUnread(roomId: String, unreadCount: Int) {
        if (unreadCount <= 0) cancelRoom(roomId) else trimmedRooms += roomId to unreadCount
    }
}
