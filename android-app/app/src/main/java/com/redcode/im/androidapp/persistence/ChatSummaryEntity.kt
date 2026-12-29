package com.redcode.im.androidapp.persistence

import androidx.room.Entity
import androidx.room.PrimaryKey
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import java.time.Instant

@Entity(tableName = "chat_summaries")
data class ChatSummaryEntity(
    @PrimaryKey val roomId: String,
    val title: String,
    val roomType: String,
    val lastMessagePreview: String,
    val avatarUrl: String? = null,
    val avatarObjectKey: String? = null,
    val friendUserId: String? = null,
    val unreadCount: Int,
    val isPinned: Boolean,
    val isMuted: Boolean,
    val notificationMode: String = ChatNotificationMode.All.name,
    val updatedAtMillis: Long,
    /** v14（011 T027）：手动标为未读、最后一条消息的发送者与类型；旧行为默认值 / NULL。 */
    val markedUnread: Boolean = false,
    val lastMessageId: String? = null,
    val lastMessageSenderId: String? = null,
    val lastMessageSenderName: String? = null,
    val lastMessageType: String? = null,
    /**
     * 本机归档时间（v14）。服务端没有“已归档会话”列表接口（归档 = 从收件箱隐藏，来新消息后重新出现），
     * v4 的“已归档”入口用本机保留的会话摘要实现；非空的行不出现在会话列表里。
     */
    val archivedAtMillis: Long? = null,
    /** v16（019）：私聊对方已注销、定时静音到期、按会话翻译偏好。 */
    val peerDeleted: Boolean = false,
    val mutedUntilMillis: Long? = null,
    val translateMode: Int = 0,
    val translatePeerLang: String? = null,
    /** v20（024）：未读 @ 本人的消息数与最早一条的 id；旧行为 0 / NULL。 */
    val unreadMentionCount: Int = 0,
    val firstUnreadMentionMessageId: String? = null,
) {
    fun toDomain(): ChatSummary =
        ChatSummary(
            roomId = roomId,
            title = title,
            roomType = ChatRoomType.valueOf(roomType),
            lastMessagePreview = lastMessagePreview,
            avatarUrl = avatarUrl,
            avatarObjectKey = avatarObjectKey,
            friendUserId = friendUserId,
            unreadCount = unreadCount,
            isPinned = isPinned,
            isMuted = isMuted,
            notificationMode = ChatNotificationMode.fromWire(notificationMode.toIntOrNull() ?: ChatNotificationMode.All.wireValue),
            updatedAt = Instant.ofEpochMilli(updatedAtMillis),
            markedUnread = markedUnread,
            lastMessageId = lastMessageId,
            lastMessageSenderId = lastMessageSenderId,
            lastMessageSenderName = lastMessageSenderName,
            lastMessageType = lastMessageType,
            peerDeleted = peerDeleted,
            mutedUntil = mutedUntilMillis?.let(Instant::ofEpochMilli),
            translateMode = translateMode,
            translatePeerLang = translatePeerLang,
            unreadMentionCount = unreadMentionCount,
            firstUnreadMentionMessageId = firstUnreadMentionMessageId,
        )

    companion object {
        fun fromDomain(summary: ChatSummary): ChatSummaryEntity =
            ChatSummaryEntity(
                roomId = summary.roomId,
                title = summary.title,
                roomType = summary.roomType.name,
                lastMessagePreview = summary.lastMessagePreview,
                avatarUrl = summary.avatarUrl,
                avatarObjectKey = summary.avatarObjectKey,
                friendUserId = summary.friendUserId,
                unreadCount = summary.unreadCount,
                isPinned = summary.isPinned,
                isMuted = summary.isMuted,
                notificationMode = summary.notificationMode.wireValue.toString(),
                updatedAtMillis = summary.updatedAt.toEpochMilli(),
                markedUnread = summary.markedUnread,
                lastMessageId = summary.lastMessageId,
                lastMessageSenderId = summary.lastMessageSenderId,
                lastMessageSenderName = summary.lastMessageSenderName,
                lastMessageType = summary.lastMessageType,
                peerDeleted = summary.peerDeleted,
                mutedUntilMillis = summary.mutedUntil?.toEpochMilli(),
                translateMode = summary.translateMode,
                translatePeerLang = summary.translatePeerLang,
                unreadMentionCount = summary.unreadMentionCount,
                firstUnreadMentionMessageId = summary.firstUnreadMentionMessageId,
            )
    }
}
