package com.redcode.im.androidapp.feature.notifications

import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.core.logging.logId
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.feature.chat.containsMentionAll
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.contentOrNull

/**
 * 一条消息没有弹本地通知的原因（写进本地诊断日志 `[notify] skip reason=<code>`，代码与桌面端一致，
 * Android 另有系统层面的 `permission-denied` / `system-notifications-off` / `channel-off`）。
 */
enum class NotificationSkipReason(val code: String) {
    NotificationsDisabled("notifications-disabled"),
    OwnMessage("own-message"),
    RoomMuted("room-muted"),
    MentionsOnlyNotMentioned("mentions-only-not-mentioned"),
    ForegroundViewingRoom("foreground-viewing-room"),
    Duplicate("duplicate"),
    MalformedEvent("malformed-event"),
    EmptyContent("empty-content"),
    NoRegisteredAccount("no-registered-account"),
    PermissionDenied("permission-denied"),
    SystemNotificationsOff("system-notifications-off"),
    ChannelOff("channel-off"),

    /** 011 T050：正在使用应用时关闭了“应用内横幅提醒”。 */
    InAppBannerOff("in-app-banner-off"),
}

/** WebSocket 消息到达时决定是否弹本地通知的运行时输入。 */
data class LiveNotificationInput(
    val appInForeground: Boolean,
    val notificationsEnabled: Boolean,
    val activeRoomId: String?,
    val currentUserId: String?,
    /** 该会话的通知模式；会话不在本地列表里时为 null（按“全部”处理）。 */
    val roomMode: ChatNotificationMode?,
    val isGroup: Boolean,
    /** 事件里带的被提及用户（服务端当前不下发时为空）。 */
    val mentionedUserIds: Set<String> = emptySet(),
)

object LiveNotificationDecider {
    /** 返回跳过原因；null 表示应弹通知。去重与系统开关由 [AndroidNotificationDispatcher] 判断。 */
    fun decide(message: NotificationMessage, input: LiveNotificationInput): NotificationSkipReason? {
        if (!input.notificationsEnabled) return NotificationSkipReason.NotificationsDisabled
        if (!message.isSystemMessage && message.senderId != null && message.senderId == input.currentUserId) {
            return NotificationSkipReason.OwnMessage
        }
        when (input.roomMode) {
            ChatNotificationMode.Muted -> return NotificationSkipReason.RoomMuted
            ChatNotificationMode.MentionsOnly ->
                if (!mentionsSelf(message, input)) return NotificationSkipReason.MentionsOnlyNotMentioned
            ChatNotificationMode.All, null -> Unit
        }
        // 系统消息（入群、被移出等）沿用原行为：前台正看着该会话也提醒。
        if (message.isSystemMessage) return null
        if (input.appInForeground && input.activeRoomId == message.roomId) return NotificationSkipReason.ForegroundViewingRoom
        return null
    }

    /** 事件显式提及自己，或群消息正文含「@所有人」记号（服务端只允许群主/管理员发出）。 */
    private fun mentionsSelf(message: NotificationMessage, input: LiveNotificationInput): Boolean {
        val self = input.currentUserId
        if (self != null && self in input.mentionedUserIds) return true
        return input.isGroup && !message.isSystemMessage && containsMentionAll(message.text)
    }

    /** WebSocket 事件里的 `mentions` / `mentioned_user_ids`（字符串数组）。 */
    fun mentionedUserIds(payload: JsonObject): Set<String> =
        listOf("mentions", "mentioned_user_ids")
            .flatMap { key -> (payload[key] as? JsonArray).orEmpty() }
            .mapNotNull { (it as? JsonPrimitive)?.contentOrNull?.takeIf(String::isNotBlank) }
            .toSet()
}

/** 通知诊断日志的统一写法；只记 ID、模式与状态，不记标题与正文。 */
object NotificationDecisionLog {
    fun modeName(mode: ChatNotificationMode?): String =
        when (mode) {
            null -> "unknown-room"
            ChatNotificationMode.All -> "all"
            ChatNotificationMode.MentionsOnly -> "mentions-only"
            ChatNotificationMode.Muted -> "muted"
        }

    /** `source=ws mode=all foreground=false open_room=- preview=true`：随 [NotificationMessage.diagnostics] 带到分发器。 */
    fun context(
        source: String,
        mode: ChatNotificationMode?,
        appInForeground: Boolean,
        activeRoomId: String?,
        preview: Boolean?,
    ): String =
        "source=$source mode=${modeName(mode)} foreground=$appInForeground open_room=${logId(activeRoomId)}" +
            (preview?.let { " preview=$it" } ?: "")

    fun skip(reason: NotificationSkipReason, message: NotificationMessage?, context: String) {
        AppLog.i("notify", "skip reason=${reason.code} ${ids(message)} $context".trimEnd())
    }

    fun skip(reason: NotificationSkipReason, roomId: String?, messageId: String?, type: String?, context: String) {
        AppLog.i("notify", "skip reason=${reason.code} room=${logId(roomId)} msg=${logId(messageId)} type=${logId(type)} $context".trimEnd())
    }

    fun shown(message: NotificationMessage, channelImportance: String) {
        AppLog.i("notify", "shown ${ids(message)} channel_importance=$channelImportance ${message.diagnostics.orEmpty()}".trimEnd())
    }

    fun ids(message: NotificationMessage?): String =
        "room=${logId(message?.roomId)} msg=${logId(message?.messageId)} type=${logId(message?.messageType ?: "text")}"
}
