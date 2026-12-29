package com.redcode.im.androidapp.persistence

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.MessageDeletedReason
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.isSystemNotice
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageReactionSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.summaryPreview
import com.redcode.im.androidapp.data.chat.PendingAcceptanceResult
import com.redcode.im.androidapp.data.chat.PendingAttachmentAcceptanceUnknownException
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.RoomSeq
import com.redcode.im.androidapp.data.chat.orderMessages
import com.redcode.im.androidapp.data.chat.withAttachmentLocalPathsFrom
import com.redcode.im.androidapp.core.model.hasUnentitledRetainedContent
import com.redcode.im.androidapp.core.model.withoutUnentitledRetained
import com.redcode.im.androidapp.data.entitlements.AccountEntitlements
import com.redcode.im.androidapp.data.entitlements.Entitlements
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.data.chat.MentionTracking
import java.time.Instant
import java.util.UUID
import java.util.concurrent.ConcurrentHashMap
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.withContext

class RoomChatRepository(
    private val chatDao: ChatDao,
    private val maxMessagesPerRoom: Int = 1000,
    /** 019 T045：写入本地前按当前权益去掉不允许保留的原文（fail closed：未读到权益按未开通）。 */
    private val entitlements: () -> Entitlements = { AccountEntitlements.current },
) : ChatRepository {
    private val activeRoomCounts = ConcurrentHashMap<String, Int>()
    private val roomWrites = KeyedMutex<String>()

    /**
     * 017：实时帧 / 发送回执相对本房间连续已同步序号出现跳号时通知（在房间写锁内调用，监听方只做登记，不在里面做 IO）。
     * 由 [CachedRemoteChatRepository] 设置，把跳号交给补拉调度器。
     */
    @Volatile
    internal var onSeqGap: ((String) -> Unit)? = null

    override val chats: Flow<List<ChatSummary>> =
        combine(chatDao.observeSummaries(), chatDao.observeReadLastMessageIds()) { summaries, readLastIds ->
            val readIds = readLastIds.toSet()
            summaries.map { entity ->
                entity.toDomain().let { summary ->
                    if (summary.lastMessageId != null && summary.lastMessageId in readIds) summary.copy(lastMessageReadByOthers = true) else summary
                }
            }
        }

    override fun messages(roomId: String): Flow<List<ChatMessage>> =
        chatDao.observeMessages(roomId).map { messages -> orderMessages(messages.map { it.toDomain() }) }

    override suspend fun searchMessages(roomId: String, query: String, limit: Int): List<ChatMessage> {
        val normalized = query.trim()
        if (normalized.isBlank()) return emptyList()
        return chatDao
            .searchMessages(roomId = roomId, pattern = normalized.toLikePattern(), limit = limit.coerceIn(1, 100))
            .map { it.toDomain() }
    }

    override suspend fun sendText(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
    ): ChatMessage {
        val normalized = text.trim()
        require(normalized.isNotBlank()) { AppText.string(R.string.g3_message_empty) }
        val now = Instant.now()
        val quotedMessage = quotedMessageId?.let { findMessage(it)?.toQuote() }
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
            )
        chatDao.upsertMessage(ChatMessageEntity.fromDomain(message))
        chatDao.upsertSummary(
            ChatSummaryEntity.fromDomain(
                ChatSummary(
                    roomId = roomId,
                    title = roomId,
                    roomType = ChatRoomType.Group,
                    lastMessagePreview = normalized,
                    updatedAt = now,
                ),
            ),
        )
        pruneRoomMessages(roomId, maxMessagesPerRoom)
        return message
    }

    override suspend fun sendAttachmentReference(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String?,
        parts: List<MessagePart>,
        quotedMessageId: String?,
    ): ChatMessage {
        val normalizedText = text?.trim().orEmpty()
        val normalizedParts = parts.normalizedForSend(normalizedText)
        require(normalizedText.isNotBlank() || normalizedParts.isNotEmpty()) { AppText.string(R.string.g3_message_content_empty) }
        val now = Instant.now()
        val quotedMessage = quotedMessageId?.let { findMessage(it)?.toQuote() }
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
            )
        chatDao.upsertMessage(ChatMessageEntity.fromDomain(message))
        chatDao.upsertSummary(
            ChatSummaryEntity.fromDomain(
                ChatSummary(
                    roomId = roomId,
                    title = roomId,
                    roomType = ChatRoomType.Group,
                    lastMessagePreview = message.summaryPreview(),
                    updatedAt = now,
                ),
            ),
        )
        pruneRoomMessages(roomId, maxMessagesPerRoom)
        return message
    }

    override suspend fun markRead(roomId: String) {
        chatDao.markRead(roomId)
    }

    override suspend fun activateRoom(roomId: String) {
        roomWrites.withLock(roomId) {
            activeRoomCounts.compute(roomId) { _, count -> (count ?: 0) + 1 }
        }
    }

    override suspend fun deactivateRoom(roomId: String) {
        roomWrites.withLock(roomId) {
            val remaining = (activeRoomCounts[roomId] ?: 0) - 1
            if (remaining > 0) {
                activeRoomCounts[roomId] = remaining
            } else {
                activeRoomCounts.remove(roomId)
                pruneRoomMessages(roomId, messageLimit(roomId))
            }
        }
    }

    override suspend fun clearMessages(roomId: String): Long {
        val deletedCount = messages(roomId).first().size.toLong()
        chatDao.clearMessages(roomId)
        updateSummary(roomId) {
            it.copy(lastMessagePreview = AppText.string(R.string.chat_no_messages), unreadCount = 0, unreadMentionCount = 0, firstUnreadMentionMessageId = null)
        }
        return deletedCount
    }

    suspend fun removeSummary(roomId: String) {
        chatDao.deleteSummary(roomId)
    }

    suspend fun upsertSummary(summary: ChatSummary) {
        chatDao.upsertSummary(ChatSummaryEntity.fromDomain(summary))
    }

    suspend fun replaceSummaries(summaries: List<ChatSummary>) {
        chatDao.replaceSummaries(summaries.map(ChatSummaryEntity::fromDomain))
    }

    suspend fun updateUnreadCount(roomId: String, unreadCount: Int) {
        chatDao.updateUnreadCount(roomId = roomId, unreadCount = unreadCount)
        // 服务端说没有未读时，不可能还有未读 @。
        if (unreadCount <= 0) chatDao.updateMentions(roomId = roomId, count = 0, firstMessageId = null)
    }

    suspend fun updateMentions(roomId: String, count: Int, firstMessageId: String?) {
        chatDao.updateMentions(roomId = roomId, count = count, firstMessageId = firstMessageId)
    }

    /**
     * 024 FR-005：已读水位推进到 ([watermark], [watermarkId]) 后重算未读 @（本机视口已读与他端已读同步共用）。
     * 本地缓存不全时以较小值为准，下次 `/chats` 返回再校正；[remainingUnread] 已知且为 0 时直接清零。
     */
    suspend fun recomputeMentionsAfterRead(
        roomId: String,
        watermark: Instant,
        watermarkId: String?,
        currentUserId: String?,
    ) {
        val summary = chatDao.findSummary(roomId)?.toDomain() ?: return
        val previous = MentionTracking.stateOf(summary)
        if (previous.count <= 0) return
        val next = MentionTracking.afterRead(previous, messages(roomId).first(), currentUserId, watermark, watermarkId)
        if (next != previous) chatDao.updateMentions(roomId = roomId, count = next.count, firstMessageId = next.firstMessageId)
    }

    /**
     * 015 FR-024：部分已读（本机视口已读或他端 `unread_count`）：清除“标为未读”（任何已读上报都会清除），
     * 再把未读覆盖为剩余数；不经过 0，避免通知跟踪误判为读完。
     */
    suspend fun applyPartialRead(roomId: String, unreadCount: Int) {
        if (unreadCount <= 0) {
            chatDao.markRead(roomId)
            return
        }
        chatDao.updateMarkedUnread(roomId = roomId, marked = false)
        chatDao.updateUnreadCount(roomId = roomId, unreadCount = unreadCount)
    }

    suspend fun findSummary(roomId: String): ChatSummary? = chatDao.findSummary(roomId)?.toDomain()

    suspend fun updateMarkedUnread(roomId: String, marked: Boolean) {
        chatDao.updateMarkedUnread(roomId = roomId, marked = marked)
    }

    /** 全部已读：未读数清零并清除全部“标为未读”。 */
    suspend fun markAllRead() {
        chatDao.markAllRead()
    }

    suspend fun updateSummary(roomId: String, transform: (ChatSummary) -> ChatSummary) {
        val entity = chatDao.findSummary(roomId) ?: return
        // 只改摘要字段，不改变本机归档状态。
        chatDao.upsertSummary(ChatSummaryEntity.fromDomain(transform(entity.toDomain())).copy(archivedAtMillis = entity.archivedAtMillis))
    }

    /** 本机已归档的会话（011 T027：v4“已归档”入口的数据源）。 */
    override val archivedChats: Flow<List<ChatSummary>> =
        chatDao.observeArchivedSummaries().map { summaries -> summaries.map { it.toDomain() } }

    /** 归档：从会话列表移到“已归档”；之后来新消息或取消归档会回到会话列表。 */
    /** 019：服务端已归档列表（`GET /chats/archived`）整体替换本机已归档会话。 */
    suspend fun replaceArchivedSummaries(summaries: List<ChatSummary>, archivedAt: Instant = Instant.now()) {
        chatDao.replaceArchivedSummaries(
            summaries.mapIndexed { index, summary ->
                ChatSummaryEntity.fromDomain(summary).copy(archivedAtMillis = archivedAt.toEpochMilli() - index)
            },
        )
    }

    suspend fun archiveSummary(roomId: String, archivedAt: Instant = Instant.now()) {
        chatDao.archiveSummary(roomId = roomId, archivedAtMillis = archivedAt.toEpochMilli())
    }

    suspend fun upsertMessage(message: ChatMessage) {
        roomWrites.withLock(message.roomId) {
            upsertMessageLocked(message)
        }
    }

    suspend fun findMessage(messageId: String): ChatMessage? =
        chatDao.findMessage(messageId)?.toDomain()

    suspend fun updateMessageStatus(messageId: String, status: MessageStatus) {
        chatDao.updateMessageStatus(messageId = messageId, status = status.name)
    }

    suspend fun updatePendingMessageStatus(message: ChatMessage, status: MessageStatus): Boolean =
        chatDao.updatePendingMessageStatus(message.id, message.roomId, message.senderId, status.name) == 1

    suspend fun recoverInterruptedMessages(): Int = chatDao.recoverInterruptedMessages()

    suspend fun claimMessageRetry(messageId: String, expectedStatus: MessageStatus): Boolean =
        chatDao.claimMessageRetry(messageId, expectedStatus.name) == 1

    internal suspend fun restoreRetryRecordLocked(original: ChatMessage) {
        val current = chatDao.findMessage(original.id) ?: return
        if (current.status == MessageStatus.Pending.name && current.roomId == original.roomId && current.senderId == original.senderId) {
            chatDao.upsertMessage(ChatMessageEntity.fromDomain(original))
        }
    }

    suspend fun updateMessageEdited(roomId: String, messageId: String, text: String, editedAt: Instant?) {
        roomWrites.withLock(roomId) {
            updateMessageEditedLocked(roomId, messageId, text, editedAt)
        }
    }

    internal suspend fun updateMessageEditedLocked(roomId: String, messageId: String, text: String, editedAt: Instant?) {
        chatDao.updateMessageEdited(
            roomId = roomId,
            messageId = messageId,
            text = text,
            editedAtMillis = editedAt?.toEpochMilli(),
        )
        // 编辑的是会话末条：列表预览同步换成新文本（与消息行同一预览口径）；不是末条不动。
        val summary = chatDao.findSummary(roomId) ?: return
        if (summary.lastMessageId != messageId) return
        val preview = chatDao.findMessage(messageId)?.toDomain()?.takeIf { !it.isDeleted }?.summaryPreview() ?: text
        if (preview != summary.lastMessagePreview) chatDao.upsertSummary(summary.copy(lastMessagePreview = preview))
    }

    /**
     * 撤回 / 管理员撤回 / 为对方删除命中会话末条：预览立即换成占位，去掉旧末条的发送者与类型（不留原文、
     * 不显示己方发送状态），排序位置与归档状态不变。服务端会话末条口径（`message_visibility::shown_as_normal_sql`）
     * 一律排除这几类，开通 `msg.view_recalled` 也一样，所以这里不按权益保留原文；调用方随后重读 `/chats`
     * 以服务端为准（回退到上一条正常消息）。返回是否命中末条。
     */
    private suspend fun replaceLastMessageWithPlaceholderLocked(roomId: String, byAdmin: Boolean, matches: suspend (ChatSummaryEntity) -> Boolean): Boolean {
        val summary = chatDao.findSummary(roomId) ?: return false
        if (summary.lastMessageId == null || !matches(summary)) return false
        val placeholder = AppText.string(if (byAdmin) R.string.message_recalled_by_admin else R.string.message_deleted)
        chatDao.upsertSummary(
            summary.copy(
                lastMessagePreview = placeholder,
                lastMessageSenderId = null,
                lastMessageSenderName = null,
                lastMessageType = null,
            ),
        )
        return true
    }

    suspend fun removeMessage(messageId: String) {
        chatDao.deleteMessage(messageId)
    }

    suspend fun applyIncomingMessage(message: ChatMessage, currentUserId: String?) {
        roomWrites.withLock(message.roomId) {
            applyIncomingMessageLocked(message, currentUserId)
        }
    }

    internal suspend fun acceptPendingMessageLocked(
        message: ChatMessage,
        currentUserId: String?,
        onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
    ) {
        currentCoroutineContext().ensureActive()
        applyIncomingMessageLocked(message, currentUserId, onPendingAcceptance)
    }

    internal suspend fun applyIncomingMessageLocked(
        message: ChatMessage,
        currentUserId: String?,
        onPendingAcceptance: ((PendingAcceptanceResult) -> Unit)? = null,
    ) {
        val existing = chatDao.findMessage(message.id)?.toDomain()
        val alreadyCached = existing != null
        val cachedPinIsMissingFromEvent =
            !message.isDeleted &&
                !message.isPinned &&
                message.pinnedAt == null &&
                message.pinnedBy == null &&
                existing?.isPinned == true
        val messageForCache =
            message.copy(
                isPinned = if (cachedPinIsMissingFromEvent) true else message.isPinned,
                pinnedAt = if (cachedPinIsMissingFromEvent) existing.pinnedAt else message.pinnedAt,
                pinnedBy = if (cachedPinIsMissingFromEvent) existing.pinnedBy else message.pinnedBy,
                reactions = if (message.reactions.isEmpty()) existing?.reactions.orEmpty() else message.reactions,
                // 水位只前进：WS 回显 / 重发的同一条消息不带已读状态，不覆盖已推断的双勾。
                readByOthers = message.readByOthers || existing?.readByOthers == true,
                // 017：重放 / 回显的同一条消息缺序号时沿用已缓存的序号。
                roomSeq = message.roomSeq ?: existing?.roomSeq,
                // 发送前翻译的发送人原文：WS 帧 / 重放不带，沿用本地已有的（HTTP 响应与历史带的值优先）；已删除的不留。
                originalText = if (message.isDeleted) null else message.originalText ?: existing?.originalText,
            ).withAttachmentLocalPathsFrom(existing)
                .withoutUnentitledRetained(entitlements())
        val messageEntity = ChatMessageEntity.fromDomain(messageForCache)
        if (onPendingAcceptance == null) {
            chatDao.upsertMessage(messageEntity)
        } else {
            persistPendingMessage(messageEntity, messageForCache, onPendingAcceptance)
        }
        trackIncomingSeqLocked(messageForCache)
        val currentSummary = chatDao.findSummary(message.roomId)?.toDomain()
        val isSelf = message.senderId == currentUserId
        // 系统消息（加好友后的「已成为好友」）不计未读，与服务端口径一致。
        val noUnread = isSelf || alreadyCached || message.isSystemNotice
        val nextUnread =
            when {
                currentSummary == null -> if (noUnread) 0 else 1
                noUnread -> currentSummary.unreadCount
                else -> currentSummary.unreadCount + 1
            }
        // 024 FR-005：@ 到本人的新消息本地增量（不依赖是否当前打开的会话；视口已读推进后按水位重算下降）。
        val nextMention = MentionTracking.afterIncoming(MentionTracking.stateOf(currentSummary), messageForCache, currentUserId, alreadyCached)
        val nextSummary =
            currentSummary
                ?.let { summary ->
                    if (message.createdAt >= summary.updatedAt) {
                        summary.copy(
                            lastMessagePreview = message.summaryPreview(),
                            unreadCount = nextUnread,
                            unreadMentionCount = nextMention.count,
                            firstUnreadMentionMessageId = nextMention.firstMessageId,
                            updatedAt = message.createdAt,
                            lastMessageId = message.id,
                            lastMessageSenderId = message.senderId,
                            lastMessageSenderName = message.senderName,
                            lastMessageType = message.summaryMessageType(),
                        )
                    } else {
                        summary.copy(
                            unreadCount = nextUnread,
                            unreadMentionCount = nextMention.count,
                            firstUnreadMentionMessageId = nextMention.firstMessageId,
                        )
                    }
                }
                ?: ChatSummary(
                    roomId = message.roomId,
                    title = message.senderName.ifBlank { AppText.string(R.string.g3_new_conversation) },
                    roomType = ChatRoomType.Direct,
                    lastMessagePreview = message.summaryPreview(),
                    unreadCount = nextUnread,
                    unreadMentionCount = nextMention.count,
                    firstUnreadMentionMessageId = nextMention.firstMessageId,
                    updatedAt = message.createdAt,
                    lastMessageId = message.id,
                    lastMessageSenderId = message.senderId,
                    lastMessageSenderName = message.senderName,
                    lastMessageType = message.summaryMessageType(),
                )
        chatDao.upsertSummary(ChatSummaryEntity.fromDomain(nextSummary))
        pruneRoomMessages(message.roomId, messageLimit(message.roomId))
    }

    private suspend fun persistPendingMessage(
        entity: ChatMessageEntity,
        expected: ChatMessage,
        onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
    ) {
        try {
            chatDao.persistPendingMessage(entity)
        } catch (writeError: Throwable) {
            withContext(NonCancellable) {
                val persisted =
                    try {
                        chatDao.findMessage(expected.id)?.toDomain()?.also {
                            check(it.referencesPendingHandoff(expected)) { "附件待发送记录不匹配" }
                        }
                    } catch (verificationError: Throwable) {
                        val unknown =
                            PendingAttachmentAcceptanceUnknownException(
                                messageId = expected.id,
                                writeFailure = writeError,
                                verificationFailure = verificationError,
                            )
                        try {
                            onPendingAcceptance(
                                PendingAcceptanceResult.Unknown(
                                    messageId = expected.id,
                                    writeFailure = writeError,
                                    verificationFailure = verificationError,
                                ),
                            )
                        } catch (callbackError: Throwable) {
                            if (callbackError !== unknown) unknown.addSuppressed(callbackError)
                        }
                        throw unknown
                    }
                val acceptance =
                    if (persisted != null) {
                        PendingAcceptanceResult.Accepted(expected.id)
                    } else {
                        PendingAcceptanceResult.NotAccepted(expected.id, writeError)
                    }
                try {
                    onPendingAcceptance(acceptance)
                } catch (callbackError: Throwable) {
                    if (callbackError !== writeError) writeError.addSuppressed(callbackError)
                }
            }
            throw writeError
        }
        withContext(NonCancellable) {
            onPendingAcceptance(PendingAcceptanceResult.Accepted(expected.id))
        }
        currentCoroutineContext().ensureActive()
    }

    private fun ChatMessage.referencesPendingHandoff(expected: ChatMessage): Boolean =
        id == expected.id &&
            roomId == expected.roomId &&
            senderId == expected.senderId &&
            parts.map { it.attachment?.let { attachment -> attachment.localPath to attachment.thumbnailLocalPath } } ==
            expected.parts.map { it.attachment?.let { attachment -> attachment.localPath to attachment.thumbnailLocalPath } }

    suspend fun markMessageDeleted(roomId: String, messageId: String) {
        roomWrites.withLock(roomId) {
            markMessageDeletedLocked(roomId, messageId)
        }
    }

    /** 管理员撤回；返回是否命中会话末条（命中时列表预览已换成占位）。 */
    suspend fun markMessageRecalledByAdmin(roomId: String, messageId: String): Boolean =
        roomWrites.withLock(roomId) {
            chatDao.markMessageRemoved(
                roomId = roomId,
                messageId = messageId,
                text = AppText.string(R.string.message_deleted),
                reason = MessageDeletedReason.ADMIN_RECALL,
                byAdmin = true,
                retain = false,
            )
            replaceLastMessageWithPlaceholderLocked(roomId, byAdmin = true) { it.lastMessageId == messageId }
        }

    /**
     * 019：撤回事件（带删除原因）；[retain] 由调用方按当前权益判断，只决定会话页是否保留原文，列表预览一律换占位。
     * 返回是否命中会话末条。
     */
    suspend fun markMessageRecalled(roomId: String, messageId: String, reason: Int?, retain: Boolean): Boolean =
        roomWrites.withLock(roomId) {
            val byAdmin = reason == MessageDeletedReason.ADMIN_RECALL
            chatDao.markMessageRemoved(
                roomId = roomId,
                messageId = messageId,
                text = AppText.string(R.string.message_deleted),
                reason = reason,
                byAdmin = byAdmin,
                retain = retain && !byAdmin,
            )
            replaceLastMessageWithPlaceholderLocked(roomId, byAdmin = byAdmin) { it.lastMessageId == messageId }
        }

    /** 019 FR-001：仅自己删除（本机或他端 `messages_hidden`）。 */
    suspend fun removeMessages(roomId: String, messageIds: Collection<String>) {
        if (messageIds.isEmpty()) return
        roomWrites.withLock(roomId) {
            messageIds.chunked(500).forEach { chatDao.deleteMessages(roomId, it) }
        }
    }

    /**
     * 019：对方清空 / 为对方删除且本人按权益保留原文。为对方删除（4）且会话末条不晚于 [until] 时列表预览换占位
     * （服务端末条口径排除 4）；对方清空（3）且保留时服务端仍把它当作末条，预览不动。返回是否改了预览。
     */
    suspend fun markHistoryRetained(roomId: String, until: Instant, reason: Int): Boolean =
        roomWrites.withLock(roomId) {
            val untilMillis = until.toEpochMilli()
            chatDao.markHistoryRetained(roomId = roomId, untilMillis = untilMillis, text = AppText.string(R.string.message_deleted), reason = reason)
            if (reason == MessageDeletedReason.CLEARED) return@withLock false
            replaceLastMessageWithPlaceholderLocked(roomId, byAdmin = false) { summary ->
                // 末条在本地缓存里按消息时间判断，否则按会话时间（即末条时间）判断。
                val lastAt = summary.lastMessageId?.let { chatDao.findMessage(it) }?.createdAtMillis ?: summary.updatedAtMillis
                lastAt <= untilMillis
            }
        }

    /**
     * 019 FR-012 / T045：按当前权益幂等擦除本地不允许保留的原文（保留原文、部件、原始 JSON），并把以它为末条的会话预览改为占位。
     * 只要当前未开通任一项就可反复调用（冷启动、每次权益刷新）；返回被擦除的消息（擦除前的内容，供调用方删除已下载的附件文件）。
     */
    suspend fun wipeUnentitledRetainedContent(entitlements: Entitlements = entitlements()): List<ChatMessage> {
        val targets =
            chatDao.findDeletedMessagesWithContent()
                .map(ChatMessageEntity::toDomain)
                .filter { it.hasUnentitledRetainedContent(entitlements) }
        if (targets.isEmpty()) return emptyList()
        val placeholder = AppText.string(R.string.message_deleted)
        targets.map { it.id }.chunked(SQL_ID_CHUNK).forEach { ids ->
            chatDao.wipeRetainedContent(ids)
            chatDao.resetSummaryPreviews(ids, placeholder)
        }
        return targets
    }

    /**
     * 019 T045 离线对账：[serverIds] 是服务端最新窗口返回的全部消息 id（含按权益返回的已删除保留行，不能误删）。
     * 窗口为 [from, to]；服务端返回不足一页时调用方把 [from] 设为 null，表示更早的本地行也以服务端为准。
     */
    internal suspend fun reconcileWindowLocked(roomId: String, serverIds: Collection<String>, from: Instant?, to: Instant): Int {
        // 空窗口（relay_only 服务端不存历史）不对账；超过 SQLite 变量上限时宁可不删。
        if (serverIds.isEmpty() || serverIds.size > SQL_ID_CHUNK) return 0
        return chatDao.deleteMessagesInWindowExcept(
            roomId = roomId,
            fromMillis = from?.toEpochMilli() ?: Long.MIN_VALUE,
            toMillis = to.toEpochMilli(),
            keepIds = serverIds.distinct(),
        )
    }

    /**
     * 019 T045：按 `/chats` 的本人可见起点（`history_cleared_at`，删除聊天时与 `chat_deleted_at` 同时写入）截断本地历史：
     * 不晚于 [until] 的已发送消息全部移除（离线期间在他端清空 / 删除聊天）。
     */
    suspend fun truncateHistoryUntil(roomId: String, until: Instant) {
        roomWrites.withLock(roomId) {
            chatDao.deleteMessagesUntil(roomId, until.toEpochMilli())
        }
    }

    /** 019 FR-003：删除聊天（只删自己这边）：移除截至 [until] 的本地历史与会话摘要。 */
    suspend fun applyChatDeleted(roomId: String, until: Instant) {
        roomWrites.withLock(roomId) {
            chatDao.deleteMessagesUntil(roomId, until.toEpochMilli())
            chatDao.deleteSummary(roomId)
        }
    }

    suspend fun updateMessagePin(roomId: String, messageId: String, pinned: Boolean, pinnedAt: Instant?, pinnedBy: String?) {
        roomWrites.withLock(roomId) {
            updateMessagePinLocked(roomId, messageId, pinned, pinnedAt, pinnedBy)
        }
    }

    internal suspend fun updateMessagePinLocked(
        roomId: String,
        messageId: String,
        pinned: Boolean,
        pinnedAt: Instant?,
        pinnedBy: String?,
    ) {
        chatDao.updateMessagePin(
            roomId = roomId,
            messageId = messageId,
            isPinned = pinned,
            pinnedAtMillis = pinnedAt?.toEpochMilli(),
            pinnedBy = pinnedBy,
        )
    }

    suspend fun updateMessageReactions(roomId: String, messageId: String, reactions: List<MessageReactionSummary>) {
        roomWrites.withLock(roomId) {
            updateMessageReactionsLocked(roomId, messageId, reactions)
        }
    }

    internal suspend fun updateMessageReactionsLocked(
        roomId: String,
        messageId: String,
        reactions: List<MessageReactionSummary>,
    ) {
        chatDao.updateMessageReactions(
            roomId = roomId,
            messageId = messageId,
            reactionsJson = ChatMessageEntity.encodeReactions(reactions),
        )
    }

    suspend fun applyReactionUpdate(
        roomId: String,
        messageId: String,
        reactionKey: String,
        userId: String,
        added: Boolean,
        currentUserId: String?,
    ) {
        roomWrites.withLock(roomId) {
            applyReactionUpdateLocked(roomId, messageId, reactionKey, userId, added, currentUserId)
        }
    }

    private suspend fun applyReactionUpdateLocked(
        roomId: String,
        messageId: String,
        reactionKey: String,
        userId: String,
        added: Boolean,
        currentUserId: String?,
    ) {
        val current = findMessageLocked(messageId) ?: return
        val isSelf = userId == currentUserId
        val reactions = current.reactions.toMutableList()
        val index = reactions.indexOfFirst { it.reactionKey == reactionKey }
        if (added) {
            if (index >= 0) {
                val existing = reactions[index]
                val shouldIncrement = !isSelf || !existing.hasSelf
                reactions[index] =
                    existing.copy(
                        count = existing.count + if (shouldIncrement) 1L else 0L,
                        hasSelf = existing.hasSelf || isSelf,
                    )
            } else {
                reactions += MessageReactionSummary(reactionKey = reactionKey, count = 1L, hasSelf = isSelf)
            }
        } else if (index >= 0) {
            val existing = reactions[index]
            val shouldDecrement = !isSelf || existing.hasSelf
            val nextCount = (existing.count - if (shouldDecrement) 1L else 0L).coerceAtLeast(0L)
            if (nextCount == 0L) {
                reactions.removeAt(index)
            } else {
                reactions[index] = existing.copy(count = nextCount, hasSelf = existing.hasSelf && !isSelf)
            }
        }
        updateMessageReactionsLocked(roomId = roomId, messageId = messageId, reactions = reactions)
    }

    override suspend fun resendMessage(messageId: String): ChatMessage? {
        val failed = findMessage(messageId)?.takeIf { it.status == MessageStatus.Failed } ?: return null
        val sent = failed.copy(status = MessageStatus.Sent, createdAt = Instant.now())
        applyIncomingMessage(sent, currentUserId = failed.senderId)
        return sent
    }

    suspend fun replaceMessages(roomId: String, messages: List<ChatMessage>) {
        roomWrites.withLock(roomId) {
            val currentEntitlements = entitlements()
            val mergedMessages = messages.map { preserveCachedMessageFields(it).withoutUnentitledRetained(currentEntitlements) }
            chatDao.replaceMessages(
                roomId = roomId,
                messages = mergedMessages.map(ChatMessageEntity::fromDomain),
                keep = maxMessagesPerRoom,
            )
        }
    }

    /** 进入会话刷新最新页：先清空该房间旧缓存，再写入服务端最新页与本地未发送消息。 */
    suspend fun replaceMessagesForRefresh(
        roomId: String,
        messages: List<ChatMessage>,
    ) {
        roomWrites.withLock(roomId) {
            replaceMessagesForRefreshLocked(roomId, messages)
        }
    }

    internal suspend fun replaceMessagesForRefreshLocked(roomId: String, messages: List<ChatMessage>) {
        val latestFetched = messages.maxWithOrNull(compareBy<ChatMessage> { it.createdAt }.thenBy { it.id })
        val protectedMessages =
            chatDao.findRefreshProtectedMessages(
                roomId = roomId,
                latestFetchedAtMillis = latestFetched?.createdAt?.toEpochMilli(),
                latestFetchedId = latestFetched?.id,
            ).map(ChatMessageEntity::toDomain)
        // 刷新会先清空本房间：保留本地已推断的“已被他人读到”（旧服务端 REST 只按逐条记录判断，可能仍是 sent）。
        val readIds = chatDao.readByOthersMessageIds(roomId).toSet()
        val currentEntitlements = entitlements()
        val merged =
            (messages + protectedMessages)
                .distinctBy { it.id }
                .sortedWith(compareBy<ChatMessage> { it.createdAt }.thenBy { it.id })
                .map { if (!it.readByOthers && it.id in readIds) it.copy(readByOthers = true) else it }
                .map { it.withoutUnentitledRetained(currentEntitlements) }
        chatDao.replaceMessagesForRefresh(
            roomId = roomId,
            messages = merged.map(ChatMessageEntity::fromDomain),
        )
        pruneRoomMessages(roomId, messageLimit(roomId))
    }

    /** 把更早的历史消息追加到本地，不裁剪当前已加载的最新消息。 */
    suspend fun appendOlderMessages(roomId: String, messages: List<ChatMessage>) {
        if (messages.isEmpty()) return
        val readIds = chatDao.readByOthersMessageIds(roomId).toSet()
        val currentEntitlements = entitlements()
        chatDao.upsertMessages(
            messages.map { message ->
                val read = if (!message.readByOthers && message.id in readIds) message.copy(readByOthers = true) else message
                ChatMessageEntity.fromDomain(read.withoutUnentitledRetained(currentEntitlements))
            },
        )
    }

    /**
     * 他人读到 [until]（水位时间）为止：本人在该会话里不晚于该时间的已发送消息全部标为已被他人读到。
     * 返回实际变化的条数。
     */
    suspend fun markOwnMessagesReadUntil(roomId: String, currentUserId: String, until: Instant): Int =
        roomWrites.withLock(roomId) {
            chatDao.markOwnMessagesReadUntil(roomId = roomId, senderId = currentUserId, untilMillis = until.toEpochMilli())
        }

    private suspend fun preserveCachedMessageFields(message: ChatMessage): ChatMessage {
        val existing = findMessage(message.id) ?: return message
        val withReactions = if (message.reactions.isEmpty() && existing.reactions.isNotEmpty()) message.copy(reactions = existing.reactions) else message
        // REST 历史不带 recalled_by_admin：已记录为管理员撤回的消息不被后续同步覆盖回普通撤回。
        val withAdminFlag = if (withReactions.isDeleted && existing.isDeleted && existing.recalledByAdmin && !withReactions.recalledByAdmin) withReactions.copy(recalledByAdmin = true) else withReactions
        // 019 T045：已删除消息的保留原文以服务端这次返回为准（服务端按权益决定是否带原文），不再沿用本地残留的保留文本，
        // 否则权益收窄后旧原文会被后续同步一直带下去。删除原因缺失时沿用本地记录。
        val withReason =
            if (withAdminFlag.isDeleted && withAdminFlag.deletedReason == null && existing.isDeleted && existing.deletedReason != null) {
                withAdminFlag.copy(deletedReason = existing.deletedReason)
            } else {
                withAdminFlag
            }
        // 水位线已读只前进：同步回来的同一条消息不把已推断的双勾改回单勾。
        val withRead = if (existing.readByOthers && !withReason.readByOthers) withReason.copy(readByOthers = true) else withReason
        val withSeq = if (withRead.roomSeq == null && existing.roomSeq != null) withRead.copy(roomSeq = existing.roomSeq) else withRead
        return withSeq.withAttachmentLocalPathsFrom(existing)
    }

    private suspend fun upsertMessageEntity(message: ChatMessage) {
        chatDao.upsertMessage(ChatMessageEntity.fromDomain(message.withoutUnentitledRetained(entitlements())))
        pruneRoomMessages(message.roomId, messageLimit(message.roomId))
    }

    internal suspend fun <T> withRoomWriteLock(roomId: String, block: suspend () -> T): T =
        roomWrites.withLock(roomId, block)

    internal suspend fun messagesSnapshotLocked(roomId: String): List<ChatMessage> =
        orderMessages(chatDao.observeMessages(roomId).first().map(ChatMessageEntity::toDomain))

    internal suspend fun findMessageLocked(messageId: String): ChatMessage? =
        chatDao.findMessage(messageId)?.toDomain()

    internal suspend fun upsertMessageLocked(message: ChatMessage) {
        upsertMessageEntity(preserveCachedMessageFields(message))
    }

    private suspend fun markMessageDeletedLocked(roomId: String, messageId: String) {
        chatDao.updateMessageDeleted(roomId = roomId, messageId = messageId, text = AppText.string(R.string.message_deleted))
    }

    private fun messageLimit(roomId: String): Int =
        if ((activeRoomCounts[roomId] ?: 0) > 0) maxMessagesPerRoom else minOf(INACTIVE_ROOM_MESSAGES, maxMessagesPerRoom)

    internal fun trackedRoomWriteCount(): Int = roomWrites.size

    // region 017 房间消息序号

    /** 本房间的序号同步状态；没有（旧缓存房间、从未拿到过序号）为 null。 */
    internal suspend fun syncState(roomId: String): RoomSyncStateEntity? = chatDao.findSyncState(roomId)

    /** 本房间是否有“已到本地但还没并入连续序号”的消息（跳号缺口仍开着）。 */
    internal suspend fun hasOpenSeqGap(roomId: String): Boolean {
        val state = chatDao.findSyncState(roomId) ?: return false
        return (chatDao.maxSeq(roomId) ?: 0L) > state.syncedSeq
    }

    /**
     * 把连续已同步序号推进到至少 [candidate]（只前进），再并入本地已有的连续序号；没有状态时创建。
     * 必须在房间写锁内调用。返回推进后的状态。
     */
    internal suspend fun advanceSyncedLocked(roomId: String, candidate: Long): RoomSyncStateEntity {
        val state = chatDao.findSyncState(roomId)
        val base = maxOf(state?.syncedSeq ?: 0L, candidate)
        val extended = RoomSeq.extendContiguous(base, chatDao.seqsAbove(roomId, base))
        val next = (state ?: RoomSyncStateEntity(roomId, extended)).copy(syncedSeq = extended)
        if (state != next) chatDao.upsertSyncState(next)
        return next
    }

    /** 序号同步页的消息 upsert（保留已缓存的已读 / 附件本地路径等）；向前追平时按房间上限裁剪，补缺口（更早的历史）不裁剪。必须在房间写锁内调用。 */
    internal suspend fun appendSyncedMessagesLocked(roomId: String, messages: List<ChatMessage>, prune: Boolean = true) {
        if (messages.isEmpty()) return
        appendOlderMessages(roomId, messages)
        if (prune) pruneRoomMessages(roomId, messageLimit(roomId))
    }

    /** 记录 / 修改缺口边界（[gapTo] 为 null 表示补完）。必须在房间写锁内调用。 */
    internal suspend fun setGapLocked(roomId: String, gapTo: Long?) {
        val state = chatDao.findSyncState(roomId) ?: return
        if (state.gapTo != gapTo) chatDao.upsertSyncState(state.copy(gapTo = gapTo))
    }

    /** 缺口边界只升不降（放弃降级 / 丢弃留下的新缺口并入已有缺口）。必须在房间写锁内调用。 */
    internal suspend fun raiseGapLocked(roomId: String, gapTo: Long) {
        val state = chatDao.findSyncState(roomId) ?: return
        if ((state.gapTo ?: -1L) < gapTo) chatDao.upsertSyncState(state.copy(gapTo = gapTo))
    }

    /**
     * 积压后只保留最新一页：删除缺口以下的已确认旧行，缺口边界记为 [gapTo]，连续已同步序号为 [syncedSeq]。
     * [oldestPageMillis] 是最新一页里最早一条的创建时间（没有序号的旧缓存行按它截断）。必须在房间写锁内调用。
     */
    internal suspend fun enterBacklogGapLocked(roomId: String, syncedSeq: Long, gapTo: Long, oldestPageMillis: Long) {
        chatDao.deleteBelowGap(roomId, gapTo, oldestPageMillis)
        val state = chatDao.findSyncState(roomId)
        val merged = RoomSyncStateEntity(roomId, maxOf(state?.syncedSeq ?: 0L, syncedSeq), gapTo)
        chatDao.upsertSyncState(merged)
    }

    /** 实时帧 / 回执写入后按序号推进或登记跳号（房间写锁内）。 */
    private suspend fun trackIncomingSeqLocked(message: ChatMessage) {
        val seq = message.roomSeq ?: return
        val state = chatDao.findSyncState(message.roomId)
        when (RoomSeq.classify(state?.syncedSeq, seq)) {
            RoomSeq.Verdict.Contiguous -> advanceSyncedLocked(message.roomId, seq)
            RoomSeq.Verdict.Gap -> onSeqGap?.invoke(message.roomId)
            RoomSeq.Verdict.Duplicate, RoomSeq.Verdict.Untracked -> Unit
        }
    }

    /**
     * 裁剪房间已确认消息到 [keep] 条：按序号优先的显示顺序保留最新的。待发 / 失败 / 中断不计入也不删除。
     * 超过上限才取排序键，稳态下每条新消息只多一次 COUNT。
     */
    private suspend fun pruneRoomMessages(roomId: String, keep: Int) {
        if (chatDao.countConfirmedMessages(roomId) <= keep) return
        val keys = chatDao.confirmedMessageKeys(roomId)
        if (keys.size <= keep) return
        val ordered =
            orderMessages(
                keys.map {
                    ChatMessage(
                        id = it.id,
                        roomId = roomId,
                        senderId = "",
                        senderName = "",
                        text = "",
                        status = MessageStatus.Sent,
                        createdAt = Instant.ofEpochMilli(it.createdAtMillis),
                        roomSeq = it.roomSeq,
                    )
                },
            )
        val dropped = ordered.take(ordered.size - keep)
        dropped.map { it.id }.chunked(SQL_ID_CHUNK).forEach { chatDao.deleteMessagesByIds(roomId, it) }
        // 有缺口边界时，被裁掉的最新页最旧部分也成了缺口的一部分：边界上移，上滑补回时不留空洞。
        val state = chatDao.findSyncState(roomId)
        val gapTo = state?.gapTo
        val droppedMaxSeq = dropped.mapNotNull { it.roomSeq }.maxOrNull()
        if (state != null && gapTo != null && droppedMaxSeq != null && droppedMaxSeq > gapTo) {
            chatDao.upsertSyncState(state.copy(gapTo = droppedMaxSeq))
        }
    }

    // endregion

    private companion object {
        const val INACTIVE_ROOM_MESSAGES = 200

        /** SQLite 单条语句的变量上限（999）以内分批。 */
        const val SQL_ID_CHUNK = 500
    }

    private fun ChatMessage.toQuote(): com.redcode.im.androidapp.core.model.ChatMessageQuote =
        com.redcode.im.androidapp.core.model.ChatMessageQuote(
            id = id,
            roomId = roomId,
            senderId = senderId,
            senderName = senderName,
            text = if (isUnsupported) com.redcode.im.androidapp.core.model.MessageCompatibility.unsupportedText() else com.redcode.im.androidapp.core.model.quoteSourceText(text, parts),
            createdAt = createdAt,
            isDeleted = isDeleted,
        )

    suspend fun clear() {
        chatDao.clearAll()
    }

    override suspend fun clearLocalState() {
        clear()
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

    override suspend fun editMessage(roomId: String, messageId: String, content: String): ChatMessage? {
        val normalized = content.trim()
        if (normalized.isBlank()) error(AppText.string(R.string.g3_message_content_empty))
        return roomWrites.withLock(roomId) {
            val current = findMessageLocked(messageId) ?: return@withLock null
            if (current.isDeleted) error(AppText.string(R.string.g3_message_deleted_cannot_edit))
            updateMessageEditedLocked(roomId, messageId, normalized, Instant.now())
            findMessageLocked(messageId)
        }
    }

    override suspend fun deleteMessage(roomId: String, messageId: String): ChatMessage? {
        return roomWrites.withLock(roomId) {
            markMessageDeletedLocked(roomId, messageId)
            findMessageLocked(messageId)
        }
    }

    override suspend fun setMessagePinned(roomId: String, messageId: String, pinned: Boolean): ChatMessage? {
        return roomWrites.withLock(roomId) {
            updateMessagePinLocked(
                roomId = roomId,
                messageId = messageId,
                pinned = pinned,
                pinnedAt = if (pinned) Instant.now() else null,
                pinnedBy = if (pinned) "local" else null,
            )
            findMessageLocked(messageId)
        }
    }

    override suspend fun setReaction(
        roomId: String,
        messageId: String,
        reactionKey: String,
        selected: Boolean,
    ): List<MessageReactionSummary> {
        return roomWrites.withLock(roomId) {
            val current = findMessageLocked(messageId) ?: return@withLock emptyList()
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
            updateMessageReactionsLocked(roomId, messageId, reactions)
            reactions
        }
    }

    suspend fun removeRoom(roomId: String) {
        chatDao.deleteRoom(roomId)
    }

    private fun String.toLikePattern(): String =
        "%" +
            replace("\\", "\\\\")
                .replace("%", "\\%")
                .replace("_", "\\_") +
            "%"

    private fun List<MessagePart>.normalizedForSend(text: String): List<MessagePart> {
        val normalized = mutableListOf<MessagePart>()
        if (text.isNotBlank()) normalized += MessagePart(position = 0, type = MessagePartType.Text, text = text)
        filter { it.type != MessagePartType.Text && it.attachment?.key?.isNotBlank() == true }
            .forEach { normalized += it.copy(position = normalized.size) }
        return normalized
    }

}

private class KeyedMutex<K> {
    private data class Entry(
        val mutex: Mutex = Mutex(),
        var references: Int = 0,
    )

    private val monitor = Any()
    private val entries = mutableMapOf<K, Entry>()

    val size: Int
        get() = synchronized(monitor) { entries.size }

    suspend fun <T> withLock(
        key: K,
        block: suspend () -> T,
    ): T {
        val entry =
            synchronized(monitor) {
                entries.getOrPut(key) { Entry() }.also { it.references += 1 }
            }
        var acquired = false
        try {
            entry.mutex.lock()
            acquired = true
            return block()
        } finally {
            if (acquired) entry.mutex.unlock()
            synchronized(monitor) {
                entry.references -= 1
                if (entry.references == 0 && entries[key] === entry) {
                    entries.remove(key)
                }
            }
        }
    }
}

/**
 * 019 FR-012 / T045：被擦除的保留原文消息里可能已下载到本地的附件（原文件与缩略图）的缓存 key，
 * 供调用方从附件缓存删除；文件按对象 key 落盘，同一 key 被其它可见消息引用时之后会重新下载。
 */
internal fun retainedAttachmentCacheKeys(messages: List<ChatMessage>): Set<String> =
    messages
        .flatMap { it.parts }
        .mapNotNull { it.attachment }
        .flatMap { listOfNotNull(it.key, it.thumbnailKey) }
        .map(String::trim)
        .filter(String::isNotEmpty)
        .toSet()

/**
 * 会话行“最后一条消息”的类型（与 `/chats` 的 `last_message.message_type` 同口径）：服务端原始类型优先；
 * 本地生成的消息按部件推断，纯文本为 `text`。
 */
internal fun ChatMessage.summaryMessageType(): String =
    messageType?.takeIf { it.isNotBlank() }
        ?: parts.firstOrNull { it.type != MessagePartType.Text && it.attachment != null }?.let { part ->
            when (part.type) {
                MessagePartType.Image -> "image"
                MessagePartType.Video -> "video"
                MessagePartType.Audio -> "voice"
                MessagePartType.File -> "file"
                MessagePartType.Text -> "text"
            }
        }
        ?: "text"
