package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.FavoriteMessage
import com.redcode.im.androidapp.core.model.GlobalMessageSearchResult
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageReactionSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.summaryPreview
import com.redcode.im.androidapp.core.model.TrendingKeyword
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import java.util.UUID
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.map

class InMemoryChatRepository(
    private val maxMessagesPerRoom: Int = 200,
) : ChatRepository {
    private val seedSummaries =
        listOf(
            ChatSummary(
                roomId = "room-general",
                title = "RedCode 测试群",
                roomType = ChatRoomType.Group,
                lastMessagePreview = "原生 Android 迁移基座已就绪",
                unreadCount = 1,
                updatedAt = Instant.parse("2026-07-04T00:00:00Z"),
            ),
        )
    private val seedMessages =
        mapOf(
            "room-general" to
                listOf(
                    ChatMessage(
                        id = "seed-1",
                        roomId = "room-general",
                        senderId = "system",
                        senderName = "RedCode",
                        text = "原生 Android 迁移基座已就绪",
                        status = MessageStatus.Sent,
                        createdAt = Instant.parse("2026-07-04T00:00:00Z"),
                    ),
                ),
        )
    private val summaries =
        MutableStateFlow(seedSummaries)
    private val messageState =
        MutableStateFlow(seedMessages)
    private val favoriteIds = MutableStateFlow<Set<String>>(emptySet())

    override val chats: Flow<List<ChatSummary>> = summaries.asStateFlow()

    override fun messages(roomId: String): Flow<List<ChatMessage>> =
        messageState.map { it[roomId].orEmpty() }

    override suspend fun searchMessages(roomId: String, query: String, limit: Int): List<ChatMessage> {
        val normalized = query.trim()
        if (normalized.isBlank()) return emptyList()
        val cappedLimit = limit.coerceIn(1, 100)
        return messageState.value[roomId]
            .orEmpty()
            .asReversed()
            .filter { message ->
                !message.isDeleted &&
                    (
                        message.text.contains(normalized, ignoreCase = true) ||
                            message.senderName.contains(normalized, ignoreCase = true) ||
                            message.quotedMessage?.text?.contains(normalized, ignoreCase = true) == true ||
                            message.parts.any { part ->
                                part.text?.contains(normalized, ignoreCase = true) == true ||
                                    part.attachment?.displayName?.contains(normalized, ignoreCase = true) == true
                            }
                    )
            }
            .take(cappedLimit)
    }

    override suspend fun sendText(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
    ): ChatMessage = sendText(roomId, senderId, senderName, text, quotedMessageId, originalText = null)

    override suspend fun sendText(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
        originalText: String?,
    ): ChatMessage {
        val normalized = text.trim()
        require(normalized.isNotBlank()) { AppText.string(R.string.g3_message_empty) }
        val now = Instant.now()
        val quotedMessage =
            quotedMessageId?.let { quoteId ->
                messageState.value[roomId].orEmpty().firstOrNull { it.id == quoteId }?.toQuote()
            }
        val message =
            ChatMessage(
                id = UUID.randomUUID().toString(),
                roomId = roomId,
                senderId = senderId,
                senderName = senderName,
                text = normalized,
                status = MessageStatus.Sent,
                createdAt = now,
                quotedMessage = quotedMessage,
                originalText = originalText.normalizedOriginal(normalized),
            )
        val nextMessages = (messageState.value[roomId].orEmpty() + message).takeLast(maxMessagesPerRoom)
        messageState.value = messageState.value + (roomId to nextMessages)
        summaries.value =
            summaries.value
                .map { summary ->
                    if (summary.roomId == roomId) {
                        summary.copy(lastMessagePreview = normalized, updatedAt = now)
                    } else {
                        summary
                    }
                }
                .sortedWith(compareByDescending<ChatSummary> { it.isPinned }.thenByDescending { it.updatedAt })
        return message
    }

    override suspend fun sendAttachmentReference(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String?,
        parts: List<MessagePart>,
        quotedMessageId: String?,
    ): ChatMessage = sendAttachmentReference(roomId, senderId, senderName, text, parts, quotedMessageId, originalText = null)

    override suspend fun sendAttachmentReference(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String?,
        parts: List<MessagePart>,
        quotedMessageId: String?,
        originalText: String?,
    ): ChatMessage {
        val normalizedText = text?.trim().orEmpty()
        val normalizedParts = parts.normalizedForSend(normalizedText)
        require(normalizedText.isNotBlank() || normalizedParts.isNotEmpty()) { AppText.string(R.string.g3_message_content_empty) }
        val now = Instant.now()
        val quotedMessage =
            quotedMessageId?.let { quoteId ->
                messageState.value[roomId].orEmpty().firstOrNull { it.id == quoteId }?.toQuote()
            }
        val message =
            ChatMessage(
                id = UUID.randomUUID().toString(),
                roomId = roomId,
                senderId = senderId,
                senderName = senderName,
                text = normalizedText,
                status = MessageStatus.Sent,
                createdAt = now,
                quotedMessage = quotedMessage,
                parts = normalizedParts,
                originalText = originalText.normalizedOriginal(normalizedText),
            )
        val nextMessages = (messageState.value[roomId].orEmpty() + message).takeLast(maxMessagesPerRoom)
        messageState.value = messageState.value + (roomId to nextMessages)
        updateSummary(roomId) { it.copy(lastMessagePreview = message.summaryPreview(), updatedAt = now) }
        return message
    }

    override suspend fun markRead(roomId: String) {
        summaries.value =
            summaries.value.map { summary ->
                if (summary.roomId == roomId) summary.copy(unreadCount = 0) else summary
            }
    }

    override suspend fun markReadUpTo(roomId: String, message: ChatMessage) {
        val cached = messageState.value[roomId].orEmpty()
        summaries.value =
            summaries.value.map { summary ->
                if (summary.roomId != roomId) return@map summary
                summary.copy(unreadCount = ReadWatermark.remainingUnreadAfter(cached, message, null, summary.unreadCount))
            }
    }

    override suspend fun setChatPinned(roomId: String, pinned: Boolean) {
        updateSummary(roomId) { it.copy(isPinned = pinned) }
    }

    override suspend fun setChatMuted(roomId: String, muted: Boolean) {
        updateSummary(roomId) { it.copy(isMuted = muted) }
    }

    override suspend fun setNotificationMode(roomId: String, mode: ChatNotificationMode) {
        updateSummary(roomId) {
            it.copy(
                notificationMode = mode,
                isMuted = mode == ChatNotificationMode.Muted,
            )
        }
    }

    override suspend fun deleteMessage(roomId: String, messageId: String): ChatMessage? {
        var updated: ChatMessage? = null
        messageState.value =
            messageState.value + (
                roomId to
                    messageState.value[roomId].orEmpty().map { message ->
                        if (message.id == messageId) {
                            message.copy(text = AppText.string(R.string.message_deleted), isDeleted = true).also { updated = it }
                        } else {
                            message
                        }
                    }
            )
        return updated
    }

    override suspend fun editMessage(roomId: String, messageId: String, content: String): ChatMessage? =
        editMessage(roomId, messageId, content, originalText = null)

    override suspend fun editMessage(roomId: String, messageId: String, content: String, originalText: String?): ChatMessage? {
        val normalized = content.trim()
        if (normalized.isBlank()) error(AppText.string(R.string.g3_message_content_empty))
        var updated: ChatMessage? = null
        messageState.value =
            messageState.value + (
                roomId to
                    messageState.value[roomId].orEmpty().map { message ->
                        if (message.id == messageId) {
                            message.copy(
                                text = normalized,
                                originalText = originalText.normalizedOriginal(normalized),
                                isEdited = true,
                                editedAt = Instant.now(),
                            ).also { updated = it }
                        } else {
                            message
                        }
                    }
            )
        return updated
    }

    override suspend fun uploadAndSendAttachmentWithAcceptance(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        type: MessagePartType,
        text: String?,
        quotedMessageId: String?,
        onProgress: (String, Float) -> Unit,
        onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
        originalText: String?,
    ): ChatMessage =
        sendAttachmentReference(
            roomId = roomId,
            senderId = senderId,
            senderName = senderName,
            text = text,
            parts =
                listOf(
                    MessagePart(
                        position = 0,
                        type = type,
                        attachment =
                            MessageAttachment(
                                key = "local/${file.fileName}",
                                name = file.fileName,
                                mime = file.mime,
                                size = file.size,
                                width = file.width,
                                height = file.height,
                                durationMs = file.durationMs,
                                thumbnailKey = file.thumbnailKey,
                            ),
                    ),
                ),
            quotedMessageId = quotedMessageId,
            originalText = originalText,
        )

    override suspend fun setMessagePinned(roomId: String, messageId: String, pinned: Boolean): ChatMessage? {
        var updated: ChatMessage? = null
        val now = Instant.now()
        messageState.value =
            messageState.value + (
                roomId to
                    messageState.value[roomId].orEmpty().map { message ->
                        if (message.id == messageId) {
                            message.copy(
                                isPinned = pinned,
                                pinnedAt = if (pinned) now else null,
                                pinnedBy = if (pinned) "local" else null,
                            ).also { updated = it }
                        } else {
                            message
                        }
                    }
            )
        return updated
    }

    override suspend fun setReaction(
        roomId: String,
        messageId: String,
        reactionKey: String,
        selected: Boolean,
    ): List<MessageReactionSummary> {
        val current = messageState.value[roomId].orEmpty().firstOrNull { it.id == messageId } ?: return emptyList()
        val reactions = current.reactions.toMutableList()
        val index = reactions.indexOfFirst { it.reactionKey == reactionKey }
        if (selected) {
            if (index >= 0) {
                val existing = reactions[index]
                reactions[index] = existing.copy(count = maxOf(existing.count, 1), hasSelf = true)
            } else {
                reactions += MessageReactionSummary(reactionKey = reactionKey, count = 1L, hasSelf = true)
            }
        } else if (index >= 0) {
            val existing = reactions[index]
            val nextCount = (existing.count - if (existing.hasSelf) 1L else 0L).coerceAtLeast(0L)
            if (nextCount == 0L) {
                reactions.removeAt(index)
            } else {
                reactions[index] = existing.copy(count = nextCount, hasSelf = false)
            }
        }
        messageState.value =
            messageState.value + (
                roomId to messageState.value[roomId].orEmpty().map { if (it.id == messageId) it.copy(reactions = reactions) else it }
            )
        return reactions
    }

    override suspend fun setChatArchived(roomId: String, archived: Boolean) {
        if (archived) {
            summaries.value = summaries.value.filterNot { it.roomId == roomId }
            messageState.value = messageState.value - roomId
        } else {
            summaries.value = seedSummaries.filter { it.roomId == roomId } + summaries.value
        }
    }

    override suspend fun clearMessages(roomId: String): Long {
        val deleted = messageState.value[roomId].orEmpty().size.toLong()
        messageState.value = messageState.value + (roomId to emptyList())
        updateSummary(roomId) { it.copy(lastMessagePreview = AppText.string(R.string.chat_no_messages), unreadCount = 0) }
        return deleted
    }

    override suspend fun forwardMessage(targetRoomId: String, originalMessageId: String): ChatMessage? {
        val original =
            messageState.value.values
                .flatten()
                .firstOrNull { it.id == originalMessageId && !it.isDeleted }
                ?: return null
        val forwarded =
            original.copy(
                id = "forwarded-${UUID.randomUUID()}",
                roomId = targetRoomId,
                senderId = "local-user",
                senderName = "我",
                text = "转发：${original.text}",
                createdAt = Instant.now(),
                quotedMessage = null,
            )
        messageState.value = messageState.value + (targetRoomId to (messageState.value[targetRoomId].orEmpty() + forwarded))
        updateSummary(targetRoomId) { it.copy(lastMessagePreview = forwarded.summaryPreview(), updatedAt = forwarded.createdAt) }
        return forwarded
    }

    override suspend fun fetchMessageReads(roomId: String, messageId: String): List<MessageReadInfo> = emptyList()

    override suspend fun favoriteMessage(roomId: String, messageId: String, favorite: Boolean) {
        favoriteIds.value =
            if (favorite) {
                favoriteIds.value + messageId
            } else {
                favoriteIds.value - messageId
            }
    }

    override suspend fun fetchFavorites(limit: Int, offset: Int): List<FavoriteMessage> {
        val favorites =
            messageState.value.entries
                .flatMap { (roomId, messages) ->
                    messages
                        .filter { it.id in favoriteIds.value }
                        .map { message ->
                            FavoriteMessage(
                                messageId = message.id,
                                roomId = roomId,
                                senderId = message.senderId,
                                content = message.text,
                                messageType = "text",
                                messageCreatedAt = message.createdAt,
                                favoritedAt = message.createdAt,
                            )
                        }
                }
                .sortedByDescending { it.favoritedAt }
        return favorites.drop(offset.coerceAtLeast(0)).take(limit.coerceIn(1, 100))
    }

    override suspend fun searchMessagesGlobal(query: String, roomId: String?, limit: Int): List<GlobalMessageSearchResult> {
        val normalized = query.trim()
        if (normalized.isBlank()) return emptyList()
        return messageState.value.entries
            .filter { (id, _) -> roomId == null || id == roomId }
            .flatMap { (roomId, messages) ->
                messages
                    .filter { !it.isDeleted && it.text.contains(normalized, ignoreCase = true) }
                    .map { message ->
                        GlobalMessageSearchResult(
                            id = message.id,
                            roomId = roomId,
                            roomName = summaries.value.firstOrNull { it.roomId == roomId }?.title ?: roomId,
                            senderId = message.senderId,
                            senderName = message.senderName,
                            content = message.text,
                            messageType = "text",
                            timestamp = message.createdAt,
                        )
                    }
            }
            .sortedByDescending { it.timestamp }
            .take(limit.coerceIn(1, 100))
    }

    override suspend fun searchSuggestions(prefix: String): List<String> {
        val normalized = prefix.trim()
        if (normalized.length < 2) return emptyList()
        return messageState.value.values
            .flatten()
            .map { it.text }
            .filter { it.contains(normalized, ignoreCase = true) }
            .distinct()
            .take(10)
    }

    override suspend fun fetchTrendingKeywords(): List<TrendingKeyword> =
        listOf(
            TrendingKeyword(keyword = "RedCode", frequency = 12),
            TrendingKeyword(keyword = "Android", frequency = 8),
        )

    override suspend fun clearLocalState() {
        summaries.value = emptyList()
        messageState.value = emptyMap()
        favoriteIds.value = emptySet()
    }

    private fun ChatMessage.toQuote(): com.redcode.im.androidapp.core.model.ChatMessageQuote =
        com.redcode.im.androidapp.core.model.ChatMessageQuote(
            id = id,
            roomId = roomId,
            senderId = senderId,
            senderName = senderName,
            text = if (isUnsupported) com.redcode.im.androidapp.core.model.MessageCompatibility.unsupportedText() else text,
            createdAt = createdAt,
            isDeleted = isDeleted,
        )

    private fun updateSummary(roomId: String, transform: (ChatSummary) -> ChatSummary) {
        summaries.value =
            summaries.value
                .map { if (it.roomId == roomId) transform(it) else it }
                .sortedWith(compareByDescending<ChatSummary> { it.isPinned }.thenByDescending { it.updatedAt })
    }

    private fun List<MessagePart>.normalizedForSend(text: String): List<MessagePart> {
        val normalized = mutableListOf<MessagePart>()
        if (text.isNotBlank()) normalized += MessagePart(position = 0, type = MessagePartType.Text, text = text)
        filter { it.type != MessagePartType.Text && it.attachment?.key?.isNotBlank() == true }
            .forEach { normalized += it.copy(position = normalized.size) }
        return normalized
    }

}
