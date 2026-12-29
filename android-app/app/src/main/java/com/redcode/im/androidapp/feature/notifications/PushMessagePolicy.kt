package com.redcode.im.androidapp.feature.notifications

/**
 * 服务端 FCM 消息体（api/src/services/push.rs）：notification{title, body} + data{type, room_id, message_id,
 * room_type, sender_id, sender_name, chat_name, push_id ...}。
 * 应用在后台/被杀时系统直接显示 notification，点击以 data 作为 launcher intent extras 打开应用；
 * 前台时才会回调 onMessageReceived，由这里的策略决定是否自己渲染。
 */
data class PushPayload(
    val type: String,
    val title: String,
    val body: String,
    val roomId: String?,
    val roomType: String?,
    val chatName: String?,
    val messageId: String?,
    val senderId: String?,
    val senderName: String?,
    val requestId: String?,
    val event: String? = null,
) {
    companion object {
        const val TYPE_MESSAGE = "message"
        const val TYPE_FRIEND_REQUEST = "friend_request"
        const val TYPE_GROUP_EVENT = "group_event"
        const val EVENT_INVITED = "invited"

        fun parse(
            data: Map<String, String>,
            notificationTitle: String? = null,
            notificationBody: String? = null,
        ): PushPayload {
            fun value(key: String): String? = data[key]?.trim()?.takeIf { it.isNotEmpty() }
            val chatName = value("chat_name") ?: value("room_name")
            return PushPayload(
                type = value("type") ?: TYPE_MESSAGE,
                title = notificationTitle?.takeIf { it.isNotBlank() } ?: chatName ?: value("requester_name").orEmpty(),
                body = notificationBody.orEmpty(),
                roomId = value("room_id"),
                roomType = value("room_type"),
                chatName = chatName,
                messageId = value("message_id"),
                senderId = value("sender_id"),
                senderName = value("sender_name"),
                requestId = value("request_id"),
                event = value("event"),
            )
        }
    }
}

/** 渲染决策的运行时输入。 */
data class PushPresence(
    val appInForeground: Boolean,
    val activeRoomId: String?,
)

enum class PushSkipReason {
    NotificationsDisabled,
    EmptyContent,
    OwnMessage,
    ActiveRoomInForeground,
}

/** 与 WebSocket 路径共用的诊断日志原因码。 */
fun PushSkipReason.logReason(): NotificationSkipReason =
    when (this) {
        PushSkipReason.NotificationsDisabled -> NotificationSkipReason.NotificationsDisabled
        PushSkipReason.EmptyContent -> NotificationSkipReason.EmptyContent
        PushSkipReason.OwnMessage -> NotificationSkipReason.OwnMessage
        PushSkipReason.ActiveRoomInForeground -> NotificationSkipReason.ForegroundViewingRoom
    }

sealed interface PushRenderDecision {
    data class Show(val message: NotificationMessage) : PushRenderDecision

    data class Skip(val reason: PushSkipReason) : PushRenderDecision
}

object PushMessagePolicy {
    fun decide(
        payload: PushPayload,
        presence: PushPresence,
        notificationsEnabled: Boolean,
        currentUserId: String?,
    ): PushRenderDecision {
        if (!notificationsEnabled) return PushRenderDecision.Skip(PushSkipReason.NotificationsDisabled)
        if (payload.title.isBlank() && payload.body.isBlank()) return PushRenderDecision.Skip(PushSkipReason.EmptyContent)
        if (payload.type == PushPayload.TYPE_MESSAGE) {
            if (payload.senderId != null && payload.senderId == currentUserId) {
                return PushRenderDecision.Skip(PushSkipReason.OwnMessage)
            }
            if (presence.appInForeground && payload.roomId != null && payload.roomId == presence.activeRoomId) {
                return PushRenderDecision.Skip(PushSkipReason.ActiveRoomInForeground)
            }
        }
        return PushRenderDecision.Show(
            NotificationMessage(
                // 好友请求等没有会话的通知用空 roomId：点击只打开应用，不跳转聊天。
                roomId = payload.roomId.orEmpty(),
                roomType = payload.roomType ?: "group",
                chatName = payload.title.ifBlank { payload.chatName.orEmpty() },
                senderName = "",
                text = payload.body.ifBlank { payload.title },
                messageId = payload.messageId ?: payload.requestId,
                senderId = payload.senderId,
                messageType = payload.type,
                event = payload.event,
            ),
        )
    }
}

/** 进程内“应用是否在前台、当前打开的会话”，由界面层更新，FCM Service 读取。 */
object AppPresence {
    @Volatile private var inForeground = false

    @Volatile private var activeRoomId: String? = null

    fun update(appInForeground: Boolean, activeRoomId: String?) {
        this.inForeground = appInForeground
        this.activeRoomId = activeRoomId
    }

    fun snapshot(): PushPresence = PushPresence(inForeground, activeRoomId)
}

/** 最近处理过的 message_id，避免 WebSocket 通知与 FCM 通知对同一条消息重复提醒。 */
class RecentMessageDeduper(private val capacity: Int = 200) {
    private val seen =
        object : LinkedHashMap<String, Unit>(capacity, 0.75f, false) {
            override fun removeEldestEntry(eldest: MutableMap.MutableEntry<String, Unit>?): Boolean = size > capacity
        }

    /** 首次出现返回 true；没有 id 的消息无法去重，一律放行。 */
    @Synchronized
    fun firstSeen(messageId: String?): Boolean {
        if (messageId.isNullOrBlank()) return true
        return seen.put(messageId, Unit) == null
    }

    companion object {
        val shared = RecentMessageDeduper()
    }
}
