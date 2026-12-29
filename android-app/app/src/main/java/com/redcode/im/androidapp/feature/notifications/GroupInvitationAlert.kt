package com.redcode.im.androidapp.feature.notifications

import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonPrimitive

/** 群邀请推送的识别规则：`type=group_event` 且 `event=invited`。 */
object GroupInvitationPush {
    const val WS_EVENT_TYPE = "group_invitation"

    fun matches(type: String?, event: String?): Boolean =
        type.equals(PushPayload.TYPE_GROUP_EVENT, ignoreCase = true) &&
            event.equals(PushPayload.EVENT_INVITED, ignoreCase = true)
}

/** WebSocket `group_invitation` 事件中提醒所需的字段。 */
data class GroupInvitationAlert(
    val invitationId: String,
    val roomId: String,
    val roomName: String,
    val inviterName: String,
) {
    /** 邀请通知使用独立的 dedupe / 通知 id 命名空间，不与该群的消息通知冲突。 */
    val dedupeKey: String get() = "$DEDUPE_PREFIX$invitationId"

    fun toNotificationMessage(title: String, text: String): NotificationMessage =
        NotificationMessage(
            roomId = roomId,
            roomType = "group",
            chatName = title,
            senderName = "",
            text = text,
            messageId = dedupeKey,
            messageType = PushPayload.TYPE_GROUP_EVENT,
            event = PushPayload.EVENT_INVITED,
        )

    companion object {
        const val DEDUPE_PREFIX = "group_invitation:"

        fun fromWebSocket(payload: JsonObject): GroupInvitationAlert? {
            fun str(key: String): String? =
                (payload[key] as? JsonPrimitive)?.takeIf { it.isString }?.contentOrNull?.trim()?.takeIf { it.isNotEmpty() }
            val invitationId = str("invitation_id") ?: return null
            return GroupInvitationAlert(
                invitationId = invitationId,
                roomId = str("room_id").orEmpty(),
                roomName = str("room_name").orEmpty(),
                inviterName = str("inviter_name").orEmpty(),
            )
        }
    }
}

/** 按 invitation_id 去重：同一个邀请只提醒一次。 */
class GroupInvitationAlertGate(private val deduper: RecentMessageDeduper = RecentMessageDeduper()) {
    fun accept(alert: GroupInvitationAlert): Boolean = deduper.firstSeen(alert.dedupeKey)
}

/** 通知点击后要打开的目标页。 */
enum class NotificationDestination {
    GroupInvitations,
}
