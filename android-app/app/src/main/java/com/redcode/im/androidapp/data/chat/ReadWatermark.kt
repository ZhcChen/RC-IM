package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.isSystemNotice
import java.time.Instant

/**
 * 已读统一为水位线语义：读到某条＝该会话里不晚于这条的消息全部已读（对齐 Telegram `read_outbox_max_id`）。
 * 这里放 Android 端水位推断与上报目标选择的纯函数，便于单测。
 */
object ReadWatermark {
    /**
     * 他人 `message_read` 事件的水位时间：优先事件里的 `read_until_at`（新服务端：被读消息的 `created_at`）；
     * 旧服务端没有该字段时，回退为事件点名消息在本地缓存里的创建时间（须属于同一会话）；都拿不到时返回 null（不推断）。
     */
    fun resolve(
        roomId: String,
        readUntilAt: Instant?,
        eventMessage: ChatMessage?,
    ): Instant? =
        readUntilAt ?: eventMessage?.takeIf { it.roomId == roomId && !it.id.startsWith(LOCAL_PREFIX) }?.createdAt

    /** 水位覆盖的己方消息：本人发送、已发送（非本地待发送 / 失败）、创建时间不晚于水位。 */
    fun covers(
        message: ChatMessage,
        currentUserId: String,
        watermark: Instant,
    ): Boolean =
        message.senderId == currentUserId &&
            message.status == MessageStatus.Sent &&
            !message.id.startsWith(LOCAL_PREFIX) &&
            !message.createdAt.isAfter(watermark)

    /**
     * 上报已读的目标：最新一条**他人**已发送消息（含系统消息，与桌面一致）。
     * 不报自己的消息：自己每发一条都会重复上报；旧服务端单条接口只给被点名那条写已读记录，
     * 报自己的消息时对方发来的消息一条已读记录都没有。没有他人消息时返回 null。
     */
    fun reportTarget(
        messages: List<ChatMessage>,
        currentUserId: String?,
    ): ChatMessage? =
        messages.lastOrNull { message ->
            message.status == MessageStatus.Sent &&
                !message.id.startsWith(LOCAL_PREFIX) &&
                (currentUserId.isNullOrBlank() || message.senderId != currentUserId)
        }

    /**
     * 015 FR-021 视口已读的候选：他人发送、服务端已确认的消息（含系统消息，与 [reportTarget] 一致）。
     * 本地待发 / 失败、对方操作记录等本地合成行不算。
     */
    fun isReadable(
        message: ChatMessage,
        currentUserId: String?,
    ): Boolean =
        message.status == MessageStatus.Sent &&
            !message.id.startsWith(LOCAL_PREFIX) &&
            !message.id.startsWith(PEER_EVENT_PREFIX) &&
            message.senderId.isNotBlank() &&
            (currentUserId.isNullOrBlank() || message.senderId != currentUserId)

    /** 消息顺序（水位比较键）：`(created_at, id)`，与服务端一致（UUID v7 时间有序）。 */
    fun isAfter(
        message: ChatMessage,
        createdAt: Instant,
        id: String?,
    ): Boolean =
        message.createdAt.isAfter(createdAt) ||
            (message.createdAt == createdAt && id != null && message.id > id)

    /**
     * 读到 [target] 为止后，本地估算的剩余未读数：本地缓存里晚于 [target] 的他人非系统消息数，且不超过原未读数
     * （本地缓存可能缺历史或多出已撤回占位，以较小值为准；服务端随后的本人 `message_read` 会用 `unread_count` 校正）。
     */
    fun remainingUnreadAfter(
        messages: List<ChatMessage>,
        target: ChatMessage,
        currentUserId: String?,
        previousUnread: Int,
    ): Int {
        if (previousUnread <= 0) return 0
        val after =
            messages.count { message ->
                isReadable(message, currentUserId) &&
                    !message.isSystemNotice &&
                    isAfter(message, target.createdAt, target.id)
            }
        return minOf(previousUnread, after)
    }

    private const val LOCAL_PREFIX = "local-"
    private const val PEER_EVENT_PREFIX = "peer-event-"
}

/** 015 FR-020：服务端阅读位置（`GET /rooms/{id}/unread_count`）：未读数与本人水位。 */
data class ChatReadPosition(
    val unreadCount: Int,
    val lastReadAt: Instant?,
    val lastReadMessageId: String? = null,
    /** 024 FR-007：打开会话时的最早一条未读 @ 本人的消息 id（来自会话摘要）；没有为 null。 */
    val firstUnreadMentionMessageId: String? = null,
    /** 拉取服务端阅读位置失败时回退为本地未读数（无可靠水位）。 */
    val fromFallback: Boolean = false,
)
