package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.FavoriteMessage
import com.redcode.im.androidapp.core.model.GlobalMessageSearchResult
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.core.model.MessageSticker
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageReactionSummary
import com.redcode.im.androidapp.core.model.TrendingKeyword
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.emptyFlow
import kotlinx.coroutines.flow.flowOf

interface ChatRepository {
    val chats: Flow<List<ChatSummary>>

    fun messages(roomId: String): Flow<List<ChatMessage>>

    suspend fun refreshChats() = Unit

    suspend fun refreshUnreadCounts() = Unit

    suspend fun refreshUnreadCount(roomId: String) = Unit

    suspend fun refreshMessages(roomId: String, limit: Int = 50) = Unit

    /** Merge the recent window after reconnect without discarding already loaded history. */
    suspend fun recoverRecentMessages(roomId: String) = Unit

    /** WS（重新）通过鉴权：017 补拉接口的“不支持”降级在此重置，让下一次补拉重新探测。 */
    fun onRealtimeAuthenticated() = Unit

    suspend fun activateRoom(roomId: String) = Unit

    suspend fun deactivateRoom(roomId: String) = Unit

    suspend fun searchMessages(roomId: String, query: String, limit: Int = 50): List<ChatMessage> = emptyList()

    suspend fun loadOlderMessages(roomId: String, limit: Int = 50): Boolean = false

    /** 某房间置顶集合可能变化（WS pin_update）时发出房间 id；聊天页据此刷新置顶栏。 */
    val pinnedMessageChanges: Flow<String>
        get() = emptyFlow()

    fun notifyPinnedMessagesChanged(roomId: String) = Unit

    /** 置顶消息（最近置顶在前，完整内容）；null 表示服务端不支持，调用方回退到已加载消息。 */
    suspend fun fetchPinnedMessages(roomId: String): List<ChatMessage>? = null

    /**
     * 目标消息及其上下文（从旧到新），不写入本地消息缓存。
     * 目标已删除、不存在或不可见时抛 [MessageUnavailableException]。
     */
    suspend fun fetchMessageContext(roomId: String, messageId: String, limit: Int = MESSAGE_CONTEXT_LIMIT): List<ChatMessage> =
        throw MessageUnavailableException(messageId)

    /** 上下文窗口内翻页（before_id / since_id 二选一，从旧到新），不写入本地消息缓存。 */
    suspend fun fetchMessagesDetached(
        roomId: String,
        beforeId: String? = null,
        sinceId: String? = null,
        limit: Int = 50,
    ): List<ChatMessage> = emptyList()

    suspend fun sendText(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String? = null,
    ): ChatMessage

    /**
     * 发送前翻译：[text] 是译文（对方看到的正文），[originalText] 是发送人输入的原文（只有自己看得到）。
     * 默认实现（测试替身等）忽略原文；真实仓库把它随消息发给服务端并持久化到待发记录，重试沿用。
     */
    suspend fun sendText(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
        originalText: String?,
    ): ChatMessage = sendText(roomId = roomId, senderId = senderId, senderName = senderName, text = text, quotedMessageId = quotedMessageId)

    suspend fun sendAttachmentReference(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String? = null,
        parts: List<MessagePart>,
        quotedMessageId: String? = null,
    ): ChatMessage =
        sendText(roomId = roomId, senderId = senderId, senderName = senderName, text = text.orEmpty(), quotedMessageId = quotedMessageId)

    /** 附件说明文字先译后发：[text] 译文，[originalText] 发送人原文。 */
    suspend fun sendAttachmentReference(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String?,
        parts: List<MessagePart>,
        quotedMessageId: String?,
        originalText: String?,
    ): ChatMessage =
        sendAttachmentReference(roomId = roomId, senderId = senderId, senderName = senderName, text = text, parts = parts, quotedMessageId = quotedMessageId)

    /**
     * 011 FR-022：发送带链接预览的文字。[linkPreviewToken] 放在 text 部件上，服务端校验后写快照；
     * [draftPreview] 只用于发送中的本地气泡。默认实现（无服务端的仓库）按普通文字发送。
     */
    suspend fun sendTextWithLinkPreview(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String? = null,
        linkPreviewToken: String,
        draftPreview: MessageLinkPreview? = null,
    ): ChatMessage = sendText(roomId = roomId, senderId = senderId, senderName = senderName, text = text, quotedMessageId = quotedMessageId)

    /** 带链接预览且已先译后发：[text] 译文，[originalText] 发送人原文（不再丢链接预览令牌）。 */
    suspend fun sendTextWithLinkPreview(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
        linkPreviewToken: String,
        draftPreview: MessageLinkPreview?,
        originalText: String?,
    ): ChatMessage =
        sendTextWithLinkPreview(
            roomId = roomId, senderId = senderId, senderName = senderName, text = text, quotedMessageId = quotedMessageId,
            linkPreviewToken = linkPreviewToken, draftPreview = draftPreview,
        )

    /**
     * 011 FR-020：上传并发送贴纸（单个 image 部件带 `extra.sticker`，不带文字）。
     * 默认实现（无服务端的仓库）按普通图片发送。
     */
    suspend fun uploadAndSendSticker(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        sticker: MessageSticker,
        quotedMessageId: String? = null,
        onProgress: (String, Float) -> Unit = { _, _ -> },
    ): ChatMessage =
        uploadAndSendAttachment(
            roomId = roomId,
            senderId = senderId,
            senderName = senderName,
            file = file,
            type = MessagePartType.Image,
            text = null,
            quotedMessageId = quotedMessageId,
            onProgress = onProgress,
        )

    /** 当前附件是否会被 E2EE 整体加密（此时无法流式分片，只能内存处理并受大小上限限制）。 */
    fun uploadsEncrypted(): Boolean = false

    suspend fun uploadAndSendAttachment(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        type: MessagePartType,
        text: String? = null,
        quotedMessageId: String? = null,
        onProgress: (String, Float) -> Unit = { _, _ -> },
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
        )

    /**
     * [onPendingAccepted] runs after an implementation exposes the Pending record in its local store.
     * Implementations that do not stage Pending records leave the callback uncalled.
     * This callback does not imply disk durability for an in-memory store.
     */
    suspend fun uploadAndSendAttachment(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        type: MessagePartType,
        text: String? = null,
        quotedMessageId: String? = null,
        onProgress: (String, Float) -> Unit = { _, _ -> },
        onPendingAccepted: () -> Unit,
    ): ChatMessage =
        uploadAndSendAttachmentWithAcceptance(
            roomId = roomId,
            senderId = senderId,
            senderName = senderName,
            file = file,
            type = type,
            text = text,
            quotedMessageId = quotedMessageId,
            onProgress = onProgress,
            onPendingAcceptance = { result ->
                if (result is PendingAcceptanceResult.Accepted) onPendingAccepted()
            },
        )

    /**
     * Reports whether the local Pending record definitely owns the payload. On Unknown, the call throws
     * [PendingAttachmentAcceptanceUnknownException] and must not start a network upload; callers must retain
     * the local file and reconcile the record before retrying.
     */
    suspend fun uploadAndSendAttachmentWithAcceptance(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        type: MessagePartType,
        text: String? = null,
        quotedMessageId: String? = null,
        onProgress: (String, Float) -> Unit = { _, _ -> },
        onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
    ): ChatMessage =
        uploadAndSendAttachment(
            roomId = roomId,
            senderId = senderId,
            senderName = senderName,
            file = file,
            type = type,
            text = text,
            quotedMessageId = quotedMessageId,
            onProgress = onProgress,
        )

    /** 附件说明文字先译后发：[text] 译文，[originalText] 发送人原文；其余同 [uploadAndSendAttachmentWithAcceptance]。 */
    suspend fun uploadAndSendAttachmentWithAcceptance(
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
        uploadAndSendAttachmentWithAcceptance(
            roomId = roomId,
            senderId = senderId,
            senderName = senderName,
            file = file,
            type = type,
            text = text,
            quotedMessageId = quotedMessageId,
            onProgress = onProgress,
            onPendingAcceptance = onPendingAcceptance,
        )

    suspend fun reconcilePendingAttachment(roomId: String, senderId: String, messageId: String): PendingAttachmentReconciliation =
        throw IllegalStateException("附件交接状态无法核对")

    suspend fun fetchAttachmentDownloadUrl(roomId: String, key: String, expiresInSeconds: Int = 600): String? = null

    suspend fun downloadAndCacheAttachment(
        roomId: String,
        attachment: MessageAttachment,
        forceRefresh: Boolean = false,
    ): MessageAttachment = attachment

    suspend fun resendMessage(messageId: String): ChatMessage? = null

    suspend fun markRead(roomId: String)

    /**
     * 015 FR-021 视口已读：读到 [message]（视口内最新的他人消息）为止——服务端按水位处理，
     * 本地未读下调为剩余数（见 [ReadWatermark.remainingUnreadAfter]）。默认退化为整会话已读。
     */
    suspend fun markReadUpTo(roomId: String, message: ChatMessage) = markRead(roomId)

    /** 015 FR-020：服务端阅读位置（未读数 + 本人水位），打开会话时定位第一条未读；不支持时为 null。 */
    suspend fun fetchReadPosition(roomId: String): ChatReadPosition? = null

    suspend fun setChatPinned(roomId: String, pinned: Boolean) = Unit

    suspend fun setChatMuted(roomId: String, muted: Boolean) = Unit

    /**
     * 019 FR-020：静音会话一段时间（[durationSeconds] 为 null 表示永久）；成功后本地摘要写入 `mutedUntil`。
     * 默认退回永久静音（内存仓储、旧实现）。取消静音仍用 [setChatMuted]（false）。
     */
    suspend fun muteChat(roomId: String, durationSeconds: Long?) = setChatMuted(roomId, muted = true)

    suspend fun setNotificationMode(roomId: String, mode: ChatNotificationMode) = Unit

    suspend fun deleteMessage(roomId: String, messageId: String): ChatMessage? = null

    /** 群主/管理员撤回他人消息：同一 DELETE 接口，本地额外标记为“被管理员撤回”。 */
    suspend fun recallMessageAsManager(roomId: String, messageId: String): ChatMessage? = deleteMessage(roomId, messageId)

    suspend fun editMessage(roomId: String, messageId: String, content: String): ChatMessage? = null

    /** 编辑已先译后发的消息：[content] 新译文，[originalText] 新原文；不带原文则清空服务端旧原文。 */
    suspend fun editMessage(roomId: String, messageId: String, content: String, originalText: String?): ChatMessage? =
        editMessage(roomId = roomId, messageId = messageId, content = content)

    suspend fun setMessagePinned(roomId: String, messageId: String, pinned: Boolean): ChatMessage? = null

    /**
     * 按服务端汇总校正某条已缓存消息的回应计数（WS `reaction_update` 之后调用）。
     * 本地不存在该消息、服务端不支持或请求失败时不改动本地。
     */
    suspend fun refreshMessageReactions(roomId: String, messageId: String) = Unit

    suspend fun setReaction(roomId: String, messageId: String, reactionKey: String, selected: Boolean): List<MessageReactionSummary> =
        emptyList()

    suspend fun setChatArchived(roomId: String, archived: Boolean) = Unit

    /**
     * 已归档的会话（来新消息后自动回到会话列表）。019 起由 [refreshArchivedChats] 从服务端 `GET /chats/archived`
     * 同步，旧服务端退回只在归档操作所在设备保留的本机记录。
     */
    val archivedChats: Flow<List<ChatSummary>>
        get() = flowOf(emptyList())

    /**
     * 从会话列表删除：沿用现有归档接口从收件箱隐藏，但不进入“已归档”；聊天记录不删除，
     * 来新消息后会话会重新出现。已归档的会话调用它即从“已归档”里移除。
     */
    suspend fun deleteChat(roomId: String) = setChatArchived(roomId = roomId, archived = true)

    /**
     * 019 FR-001：仅自己删除（只影响本人全部设备）。relay_only（409/40902）或本地未发出的消息只删本地。
     * 默认实现（无服务端）当作全部失败。
     */
    suspend fun hideMessages(roomId: String, messageIds: List<String>): MessageBatchResult =
        MessageBatchResult(succeededIds = emptyList(), failedCount = messageIds.size)

    /** 019 FR-002：撤回（双方不可见，逐条按服务端权限）；群主 / 管理员撤回他人消息也走这里。 */
    suspend fun recallMessages(roomId: String, messageIds: List<String>): MessageBatchResult =
        MessageBatchResult(succeededIds = emptyList(), failedCount = messageIds.size)

    /** 019 FR-003：删除聊天（只删自己这边 / 私聊同时为对方删除 / 群聊退出并删除）。旧服务端退回旧的移除会话。 */
    suspend fun deleteChat(roomId: String, mode: DeleteChatMode) = deleteChat(roomId)

    /** 019：从服务端拉取已归档会话（`GET /chats/archived`），跨设备一致。 */
    suspend fun refreshArchivedChats() = Unit

    /** 019：私聊里对方的操作记录（需要 `chat.peer_history_view`）；未开通、群聊或不支持时为 null。 */
    suspend fun fetchPeerEvents(roomId: String): PeerEventsResponse? = null

    /**
     * 服务端会话分组（011 FR-021）：未删除的分组，按服务端顺序。v3 服务端、未登录或尚未拉取时为空，
     * 界面只显示内置分组。
     */
    val chatFolders: Flow<List<ChatFolder>>
        get() = flowOf(emptyList())

    /**
     * 服务端是否提供 v4 会话接口（分组、标为未读、全部已读）：null 尚未探测，false 为 v3 服务端。
     * 界面据此隐藏“标为未读”入口；“全部已读”在 v3 服务端上退回逐个会话上报。
     */
    val chatV4ApiSupported: Flow<Boolean?>
        get() = flowOf(null)

    /** 拉取会话分组：首次全量，之后按上次的 `server_time` 增量（WS `chat_folders_update` 也走这里）。 */
    suspend fun refreshChatFolders() = Unit

    /** 每人最多可建的分组数（`GET /chat-folders` 的 `max_folders`，缺省 20）。 */
    val chatFolderLimit: Flow<Int>
        get() = flowOf(DEFAULT_CHAT_FOLDER_LIMIT)

    /**
     * 合并本机分组管理（011 T030：新建 / 编辑 / 删除）的接口返回：按 id 与 `updated_at` 合并，软删除的移除，
     * 会话列表顶部的分组胶囊随之即时变化。
     */
    suspend fun applyChatFolderChanges(changes: List<ChatFolder>) = Unit

    /** 整体替换分组顺序（排序的乐观更新与失败回滚）。 */
    suspend fun replaceChatFolders(folders: List<ChatFolder>) = Unit

    /** 标为未读 / 取消标记（011 FR-028）。 */
    suspend fun setChatMarkedUnread(roomId: String, marked: Boolean) = Unit

    /**
     * 从会话列表把一个会话标为已读：上报到最后一条消息（服务端同时清除“标为未读”）；
     * 没有可上报的消息时只取消标记。
     */
    suspend fun markChatRead(roomId: String) = markRead(roomId)

    /** 全部已读（011 FR-028）；v3 服务端没有该接口时逐个会话上报已读。 */
    suspend fun markAllChatsRead() = Unit

    suspend fun clearMessages(roomId: String): Long = 0

    suspend fun forwardMessage(targetRoomId: String, originalMessageId: String): ChatMessage? = null

    suspend fun fetchMessageReads(roomId: String, messageId: String): List<MessageReadInfo> = emptyList()

    /** 已读名单 + 服务端“不可查看”标志；默认退回 [fetchMessageReads]。 */
    suspend fun fetchMessageReadList(roomId: String, messageId: String): com.redcode.im.androidapp.core.model.MessageReadList =
        com.redcode.im.androidapp.core.model.MessageReadList(fetchMessageReads(roomId, messageId))

    suspend fun favoriteMessage(roomId: String, messageId: String, favorite: Boolean) = Unit

    suspend fun fetchFavorites(limit: Int = 50, offset: Int = 0): List<FavoriteMessage> = emptyList()

    suspend fun searchMessagesGlobal(query: String, roomId: String? = null, limit: Int = 50): List<GlobalMessageSearchResult> = emptyList()

    suspend fun searchSuggestions(prefix: String): List<String> = emptyList()

    suspend fun fetchTrendingKeywords(): List<TrendingKeyword> = emptyList()

    suspend fun clearLocalState() = Unit
}

sealed interface PendingAcceptanceResult {
    val messageId: String

    data class Accepted(override val messageId: String) : PendingAcceptanceResult

    data class NotAccepted(override val messageId: String, val writeFailure: Throwable) : PendingAcceptanceResult

    data class Unknown(
        override val messageId: String,
        val writeFailure: Throwable,
        val verificationFailure: Throwable,
    ) : PendingAcceptanceResult
}

enum class PendingAttachmentReconciliation { Accepted, NotAccepted }

class PendingAttachmentAcceptanceUnknownException(
    val messageId: String,
    val writeFailure: Throwable,
    val verificationFailure: Throwable,
) : IllegalStateException("无法确认附件待发送记录是否已落库", writeFailure) {
    init {
        if (verificationFailure !== writeFailure) addSuppressed(verificationFailure)
    }
}

const val DEFAULT_CHAT_FOLDER_LIMIT: Int = 20

/** 发送前翻译的原文：trim 后为空，或与实际发出的正文相同（无需翻译）时按没有原文处理。 */
internal fun String?.normalizedOriginal(sentText: String): String? =
    this?.trim()?.takeIf { it.isNotEmpty() && it != sentText.trim() }

// 没有原文（未走发送前翻译）时调用方仍走旧签名：包装 / 委托型仓库只重写旧签名也能照常工作；有原文才走带 originalText 的新签名。
internal suspend fun ChatRepository.sendTextWithOriginal(
    roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?, originalText: String?,
): ChatMessage =
    if (originalText == null) sendText(roomId = roomId, senderId = senderId, senderName = senderName, text = text, quotedMessageId = quotedMessageId)
    else sendText(roomId, senderId, senderName, text, quotedMessageId, originalText)

internal suspend fun ChatRepository.sendLinkPreviewWithOriginal(
    roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?,
    linkPreviewToken: String, draftPreview: MessageLinkPreview?, originalText: String?,
): ChatMessage =
    if (originalText == null) {
        sendTextWithLinkPreview(roomId, senderId, senderName, text, quotedMessageId, linkPreviewToken, draftPreview)
    } else {
        sendTextWithLinkPreview(roomId, senderId, senderName, text, quotedMessageId, linkPreviewToken, draftPreview, originalText)
    }

internal suspend fun ChatRepository.sendAttachmentReferenceWithOriginal(
    roomId: String, senderId: String, senderName: String, text: String?, parts: List<MessagePart>, quotedMessageId: String?, originalText: String?,
): ChatMessage =
    if (originalText == null) sendAttachmentReference(roomId = roomId, senderId = senderId, senderName = senderName, text = text, parts = parts, quotedMessageId = quotedMessageId)
    else sendAttachmentReference(roomId, senderId, senderName, text, parts, quotedMessageId, originalText)

internal suspend fun ChatRepository.uploadAttachmentWithOriginal(
    roomId: String, senderId: String, senderName: String, file: AttachmentUploadPayload, type: MessagePartType, text: String?,
    quotedMessageId: String?, onProgress: (String, Float) -> Unit, onPendingAcceptance: (PendingAcceptanceResult) -> Unit, originalText: String?,
): ChatMessage =
    if (originalText == null) {
        uploadAndSendAttachmentWithAcceptance(
            roomId = roomId, senderId = senderId, senderName = senderName, file = file, type = type, text = text,
            quotedMessageId = quotedMessageId, onProgress = onProgress, onPendingAcceptance = onPendingAcceptance,
        )
    } else {
        uploadAndSendAttachmentWithAcceptance(roomId, senderId, senderName, file, type, text, quotedMessageId, onProgress, onPendingAcceptance, originalText)
    }

internal suspend fun ChatRepository.editMessageWithOriginal(roomId: String, messageId: String, content: String, originalText: String?): ChatMessage? =
    if (originalText == null) editMessage(roomId = roomId, messageId = messageId, content = content)
    else editMessage(roomId, messageId, content, originalText)
