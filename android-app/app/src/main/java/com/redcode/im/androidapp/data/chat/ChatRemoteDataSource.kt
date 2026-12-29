package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.MessageReactionSummary
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.FavoriteMessage
import com.redcode.im.androidapp.core.model.GlobalMessageSearchResult
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.TrendingKeyword
import com.redcode.im.androidapp.network.NetworkFailure

interface ChatRemoteDataSource {
    suspend fun fetchChats(token: String): List<BackendChatSummary>

    suspend fun fetchUnreadCounts(token: String): List<BackendUnreadCount>

    suspend fun fetchUnreadCount(roomId: String, token: String): BackendUnreadCount

    suspend fun loadMessages(roomId: String, token: String, limit: Int = 50, beforeId: String? = null, sinceId: String? = null): List<BackendChatMessage>

    /**
     * 017：`GET /rooms/{id}/messages/sync`，返回 `room_seq > afterSeq` 的消息（升序）与本页覆盖到的 `through_seq`。
     * 返回 null 表示服务端没有该接口（旧版本 404），调用方回退到旧的 `since_id` / 最新一页逻辑。
     */
    suspend fun syncMessages(roomId: String, token: String, afterSeq: Long, limit: Int = 100): BackendSyncPage? = null

    /**
     * 目标消息及其前后上下文（`around_id`），整体按新到旧返回。
     * 目标不存在或对当前成员不可见时服务端返回 404（[NetworkFailure.statusCode]）。
     */
    suspend fun loadMessagesAround(roomId: String, messageId: String, token: String, limit: Int = 40): List<BackendChatMessage> =
        throw UnsupportedOperationException("loadMessagesAround")

    /** 置顶消息列表（最近置顶在前）；返回 null 表示服务端不支持该接口（旧版本 404），调用方应回退到已加载消息。 */
    suspend fun fetchPinnedMessages(roomId: String, token: String): List<BackendChatMessage>? = null

    /** [idempotencyKey]：016 P4 明文发送幂等键（UUID）；重试同一条待发消息时必须传同一个。 */
    suspend fun sendTextMessage(roomId: String, content: String, token: String, quotedMessageId: String? = null, idempotencyKey: String? = null): BackendChatMessage

    /** 发送前翻译：[content] 是译文，[originalText] 是发送人原文（请求体 `original_text`）；默认实现忽略原文。 */
    suspend fun sendTextMessage(roomId: String, content: String, token: String, quotedMessageId: String?, idempotencyKey: String?, originalText: String?): BackendChatMessage =
        sendTextMessage(roomId = roomId, content = content, token = token, quotedMessageId = quotedMessageId, idempotencyKey = idempotencyKey)

    suspend fun sendRichMessage(
        roomId: String,
        content: String?,
        parts: List<MessagePart>,
        token: String,
        quotedMessageId: String? = null,
        idempotencyKey: String? = null,
    ): BackendChatMessage

    suspend fun sendRichMessage(
        roomId: String,
        content: String?,
        parts: List<MessagePart>,
        token: String,
        quotedMessageId: String?,
        idempotencyKey: String?,
        originalText: String?,
    ): BackendChatMessage =
        sendRichMessage(roomId = roomId, content = content, parts = parts, token = token, quotedMessageId = quotedMessageId, idempotencyKey = idempotencyKey)

    suspend fun requestAttachmentSignature(
        roomId: String,
        partType: String,
        filename: String?,
        contentType: String?,
        fileSize: Long?,
        token: String,
        hashValue: String? = null,
        hashAlg: Int? = null,
        purpose: String? = null,
    ): MessageAttachmentSignatureResponse

    suspend fun commitAttachmentUpload(
        roomId: String,
        key: String,
        fileSize: Long?,
        token: String,
        hashValue: String? = null,
        hashAlg: Int? = null,
    ): MessageAttachmentCommitResponse

    suspend fun uploadAttachmentBytes(signature: DirectUploadSignature, bytes: ByteArray, contentType: String?)

    suspend fun uploadAttachmentBytesWithProgress(
        signature: DirectUploadSignature,
        bytes: ByteArray,
        contentType: String?,
        onProgress: (Long, Long) -> Unit = { _, _ -> },
    ) {
        uploadAttachmentBytes(signature = signature, bytes = bytes, contentType = contentType)
    }

    suspend fun fetchAttachmentDownloadUrl(roomId: String, key: String, token: String, expiresInSeconds: Int = 600): String?

    suspend fun downloadAttachmentBytes(url: String): ByteArray

    /** 流式下载到本地临时文件，避免大视频/大文件整包读入内存。 */
    suspend fun downloadAttachmentToFile(url: String, destination: java.io.File) {
        destination.parentFile?.mkdirs()
        destination.writeBytes(downloadAttachmentBytes(url))
    }

    suspend fun markMessagesRead(roomId: String, messageId: String, token: String)

    suspend fun pinRoom(roomId: String, pinned: Boolean, token: String)

    suspend fun updateNotificationSettings(roomId: String, notificationSettings: Int, token: String)

    /**
     * 019 FR-020：静音会话，[muteDurationSeconds] 为 null 表示永久静音；返回服务端 `muted_until`（永久或旧服务端为 null）。
     * 默认实现退回旧接口（不带时长）。
     */
    suspend fun muteRoom(roomId: String, muteDurationSeconds: Long?, token: String): java.time.Instant? {
        updateNotificationSettings(roomId = roomId, notificationSettings = 2, token = token)
        return null
    }

    suspend fun deleteMessage(roomId: String, messageId: String, token: String): BackendChatMessage

    suspend fun editMessage(roomId: String, messageId: String, content: String, token: String): BackendChatMessage

    suspend fun editMessage(roomId: String, messageId: String, content: String, token: String, originalText: String?): BackendChatMessage =
        editMessage(roomId = roomId, messageId = messageId, content = content, token = token)

    suspend fun pinMessage(roomId: String, messageId: String, pinned: Boolean, token: String): BackendChatMessage?

    suspend fun addReaction(roomId: String, messageId: String, reactionKey: String, token: String): List<MessageReactionSummary>

    suspend fun removeReaction(roomId: String, messageId: String, reactionKey: String, token: String): List<MessageReactionSummary>

    /**
     * 服务端当前的回应汇总（`GET /rooms/{room}/messages/{id}/reactions`）。历史消息接口不带回应，
     * WS `reaction_update` 只是增量；用它把本地计数校正为服务端值。返回 null 表示不支持。
     */
    suspend fun fetchReactions(roomId: String, messageId: String, token: String): List<MessageReactionSummary>? = null

    /**
     * 会话分组（011 FR-021）；[since] 为上次返回的 `server_time`，带上即增量。
     * 返回 null 表示服务端没有该接口（v3 服务端 404），调用方只显示内置分组。
     */
    suspend fun fetchChatFolders(token: String, since: String? = null): BackendChatFoldersResponse? = null

    /** 标为未读 / 取消标记（011 FR-028）。 */
    suspend fun setRoomMarkedUnread(roomId: String, marked: Boolean, token: String): Unit =
        throw UnsupportedOperationException("setRoomMarkedUnread")

    /** 全部已读（011 FR-028）；返回 false 表示服务端没有该接口（v3），调用方逐个会话上报已读。 */
    suspend fun markAllRoomsRead(token: String): Boolean = false

    suspend fun archiveChat(roomId: String, token: String)

    suspend fun restoreChat(roomId: String, token: String)

    suspend fun clearMessages(roomId: String, token: String): Long

    suspend fun forwardMessage(targetRoomId: String, originalMessageId: String, token: String): BackendChatMessage

    suspend fun fetchMessageReads(roomId: String, messageId: String, token: String): List<MessageReadInfo>

    /** 已读名单 + 服务端“不可查看”标志（新契约）；默认实现退回纯名单。 */
    suspend fun fetchMessageReadList(roomId: String, messageId: String, token: String): com.redcode.im.androidapp.core.model.MessageReadList =
        com.redcode.im.androidapp.core.model.MessageReadList(fetchMessageReads(roomId, messageId, token))

    suspend fun favoriteMessage(roomId: String, messageId: String, favorite: Boolean, token: String)

    suspend fun fetchFavorites(limit: Int, offset: Int, token: String): List<FavoriteMessage>

    suspend fun searchMessagesGlobal(query: String, roomId: String?, limit: Int, offset: Int, token: String): List<GlobalMessageSearchResult>

    suspend fun searchSuggestions(prefix: String, token: String): List<String>

    suspend fun fetchTrendingKeywords(token: String): List<TrendingKeyword>
}
