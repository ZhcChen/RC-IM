package com.redcode.im.androidapp.feature.notifications

import android.content.Context
import android.content.Intent
import com.redcode.im.androidapp.MainActivity
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.ui.i18n.AppText

object NotificationIntents {
    const val EXTRA_ROOM_ID = "redcode.notification.room_id"
    const val EXTRA_ROOM_TYPE = "redcode.notification.room_type"
    const val EXTRA_CHAT_NAME = "redcode.notification.chat_name"
    const val EXTRA_MESSAGE_ID = "redcode.notification.message_id"
    const val EXTRA_TYPE = "redcode.notification.type"
    const val EXTRA_EVENT = "redcode.notification.event"

    fun messageIntent(
        context: Context,
        message: NotificationMessage,
    ): Intent =
        Intent(context, MainActivity::class.java).apply {
            flags = Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_SINGLE_TOP
            putExtra(EXTRA_ROOM_ID, message.roomId)
            putExtra(EXTRA_ROOM_TYPE, message.roomType)
            putExtra(EXTRA_CHAT_NAME, message.chatName)
            putExtra(EXTRA_MESSAGE_ID, message.messageId)
            message.messageType?.let { putExtra(EXTRA_TYPE, it) }
            message.event?.let { putExtra(EXTRA_EVENT, it) }
        }

    /** 取本应用自建通知的 extra；没有时回退到 FCM data 键（后台时系统通知点击会把 data 原样放进 launcher intent）。 */
    private fun Intent.extra(key: String, fcmKey: String): String? =
        getStringExtra(key)?.takeIf { it.isNotBlank() } ?: getStringExtra(fcmKey)?.takeIf { it.isNotBlank() }

    /** 按推送类型路由；目前只有群邀请需要打开专门页面，其余沿用聊天跳转。 */
    fun parseDestination(intent: Intent?): NotificationDestination? {
        if (intent == null) return null
        return if (GroupInvitationPush.matches(intent.extra(EXTRA_TYPE, "type"), intent.extra(EXTRA_EVENT, "event"))) {
            NotificationDestination.GroupInvitations
        } else {
            null
        }
    }

    fun parseChatSummary(intent: Intent?): ChatSummary? {
        if (intent == null) return null
        // 群邀请推送带 room_id，但用户尚未入群，不能当作聊天会话打开。
        if (parseDestination(intent) != null) return null
        val roomId = intent.extra(EXTRA_ROOM_ID, "room_id") ?: return null
        val roomType =
            when (intent.extra(EXTRA_ROOM_TYPE, "room_type")?.lowercase()) {
                "private", "direct" -> ChatRoomType.Direct
                else -> ChatRoomType.Group
            }
        return ChatSummary(
            roomId = roomId,
            title = intent.extra(EXTRA_CHAT_NAME, "chat_name") ?: AppText.string(R.string.g1_notification_new_message),
            roomType = roomType,
            lastMessagePreview = intent.extra(EXTRA_MESSAGE_ID, "message_id")?.let { AppText.string(R.string.g1_notification_message_with_id, it) } ?: AppText.string(R.string.g1_notification_new_message),
            // 通知说明至少有一条新消息：聊天页据此等首屏刷新给出阅读位置再落点，不先显示旧缓存再跳到未读。
            unreadCount = 1,
        )
    }
}
