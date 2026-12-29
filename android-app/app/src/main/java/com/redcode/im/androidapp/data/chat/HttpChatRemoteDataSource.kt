package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.MessageReactionSummary
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartExtras
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.FavoriteMessage
import com.redcode.im.androidapp.core.model.GlobalMessageSearchResult
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.TrendingKeyword
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.data.upload.*
import com.redcode.im.androidapp.network.NetworkFailure
import java.io.File
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.longOrNull

class HttpChatRemoteDataSource(
    private val apiClient: APIClient,
) : ChatRemoteDataSource, MultipartUploadRemote {
    override suspend fun fetchChats(token: String): List<BackendChatSummary> =
        apiClient.get(ChatAPIEndpoint.chats, bearerToken = token)

    override suspend fun fetchUnreadCounts(token: String): List<BackendUnreadCount> =
        apiClient.get(ChatAPIEndpoint.unreadCounts, bearerToken = token)

    override suspend fun fetchUnreadCount(roomId: String, token: String): BackendUnreadCount =
        apiClient.get(ChatAPIEndpoint.unreadCount(roomId), bearerToken = token)

    override suspend fun loadMessages(
        roomId: String,
        token: String,
        limit: Int,
        beforeId: String?,
        sinceId: String?,
    ): List<BackendChatMessage> =
        getMessageList(
            ChatAPIEndpoint.messages(roomId = roomId, limit = limit, beforeId = beforeId, sinceId = sinceId),
            token = token,
            source = "history",
        )

    override suspend fun syncMessages(roomId: String, token: String, afterSeq: Long, limit: Int): BackendSyncPage? =
        try {
            val body = apiClient.get<JsonObject>(ChatAPIEndpoint.syncMessages(roomId, afterSeq, limit), bearerToken = token)
            val through = body["through_seq"]?.jsonPrimitive?.longOrNull
            val latest = body["latest_seq"]?.jsonPrimitive?.longOrNull
            // 响应缺 through_seq / latest_seq：不是 017 的契约，按“服务端不支持”回退旧逻辑，不让半个响应推进序号。
            if (through == null || latest == null) {
                null
            } else {
                val decoded =
                    decodeBackendMessagesWithDrops(
                        json = apiClient.json,
                        elements = (body["messages"] as? JsonArray) ?: JsonArray(emptyList()),
                        source = "sync",
                        log = { apiClient.crashLog.append("Chat", it) },
                    )
                BackendSyncPage(
                    messages = decoded.messages,
                    throughSeq = through,
                    latestSeq = maxOf(latest, through),
                    hasMore = body["has_more"]?.jsonPrimitive?.booleanOrNull ?: (through < latest),
                    droppedCount = decoded.droppedCount,
                    droppedMinSeq = decoded.droppedMinSeq,
                )
            }
        } catch (error: NetworkFailure) {
            // 只有“404 且没有服务端业务码”才是旧服务端 / 网关没有该路由；带业务码的 404 是真实业务错误，照常抛出。
            if (error.statusCode == 404 && error.code == null) null else throw error
        }

    override suspend fun loadMessagesAround(roomId: String, messageId: String, token: String, limit: Int): List<BackendChatMessage> =
        getMessageList(
            ChatAPIEndpoint.messages(roomId = roomId, limit = limit, aroundId = messageId),
            token = token,
            source = "around",
        )

    override suspend fun fetchPinnedMessages(roomId: String, token: String): List<BackendChatMessage>? =
        try {
            getMessageList(ChatAPIEndpoint.pinnedMessages(roomId), token = token, source = "pinned")
        } catch (error: NetworkFailure) {
            // 旧服务端没有该路由：交由调用方回退到“已加载消息中的置顶”。
            if (error.statusCode == 404) null else throw error
        }

    /** FR-050：消息列表逐条解码，单条坏消息只跳过并记日志（不含正文），不让整页失败。 */
    private suspend fun getMessageList(endpoint: APIEndpoint, token: String, source: String): List<BackendChatMessage> =
        decodeBackendMessagesLeniently(
            json = apiClient.json,
            elements = apiClient.get<JsonArray>(endpoint, bearerToken = token),
            source = source,
            log = { apiClient.crashLog.append("Chat", it) },
        )

    override suspend fun sendTextMessage(roomId: String, content: String, token: String, quotedMessageId: String?, idempotencyKey: String?): BackendChatMessage =
        sendTextMessage(roomId, content, token, quotedMessageId, idempotencyKey, originalText = null)

    override suspend fun sendTextMessage(roomId: String, content: String, token: String, quotedMessageId: String?, idempotencyKey: String?, originalText: String?): BackendChatMessage =
        apiClient
            .post<SendTextMessageRequest, SendMessageResponse>(
                ChatAPIEndpoint.sendMessage(roomId),
                SendTextMessageRequest(
                    content = content,
                    quotedMessageId = quotedMessageId,
                    originalText = originalText?.trim()?.takeIf { it.isNotBlank() },
                    idempotencyKey = idempotencyKey,
                ),
                bearerToken = token,
            )
            .message

    override suspend fun sendRichMessage(
        roomId: String,
        content: String?,
        parts: List<MessagePart>,
        token: String,
        quotedMessageId: String?,
        idempotencyKey: String?,
    ): BackendChatMessage = sendRichMessage(roomId, content, parts, token, quotedMessageId, idempotencyKey, originalText = null)

    override suspend fun sendRichMessage(
        roomId: String,
        content: String?,
        parts: List<MessagePart>,
        token: String,
        quotedMessageId: String?,
        idempotencyKey: String?,
        originalText: String?,
    ): BackendChatMessage =
        apiClient
            .post<SendRichMessageRequest, SendMessageResponse>(
                ChatAPIEndpoint.sendMessage(roomId),
                SendRichMessageRequest(
                    content = content?.trim()?.takeIf { it.isNotBlank() },
                    parts = parts.map { it.toRequest() },
                    quotedMessageId = quotedMessageId,
                    originalText = originalText?.trim()?.takeIf { it.isNotBlank() },
                    idempotencyKey = idempotencyKey,
                ),
                bearerToken = token,
            )
            .message

    override suspend fun requestAttachmentSignature(
        roomId: String,
        partType: String,
        filename: String?,
        contentType: String?,
        fileSize: Long?,
        token: String,
        hashValue: String?,
        hashAlg: Int?,
        purpose: String?,
    ): MessageAttachmentSignatureResponse =
        apiClient.post(
            ChatAPIEndpoint.attachmentSignature(roomId),
            MessageAttachmentSignatureRequest(
                partType = partType,
                purpose = purpose,
                filename = filename,
                contentType = contentType,
                fileSize = fileSize,
                hashValue = hashValue,
                hashAlg = hashAlg,
            ),
            bearerToken = token,
        )

    override suspend fun commitAttachmentUpload(
        roomId: String,
        key: String,
        fileSize: Long?,
        token: String,
        hashValue: String?,
        hashAlg: Int?,
    ): MessageAttachmentCommitResponse =
        apiClient.post(
            ChatAPIEndpoint.attachmentCommit(roomId),
            MessageAttachmentCommitRequest(key = key, fileSize = fileSize, hashValue = hashValue, hashAlg = hashAlg),
            bearerToken = token,
        )

    override suspend fun uploadAttachmentBytes(signature: DirectUploadSignature, bytes: ByteArray, contentType: String?) {
        apiClient.uploadBytes(
            url = signature.url,
            method = signature.method.toHttpMethod(),
            headers = signature.headers,
            bytes = bytes,
            contentType = contentType,
        )
    }

    override suspend fun uploadAttachmentBytesWithProgress(
        signature: DirectUploadSignature,
        bytes: ByteArray,
        contentType: String?,
        onProgress: (Long, Long) -> Unit,
    ) {
        apiClient.uploadBytes(
            url = signature.url,
            method = signature.method.toHttpMethod(),
            headers = signature.headers,
            bytes = bytes,
            contentType = contentType,
            onProgress = onProgress,
        )
    }

    override suspend fun fetchAttachmentDownloadUrl(roomId: String, key: String, token: String, expiresInSeconds: Int): String? =
        apiClient
            .get<MessageAttachmentDownloadResponse>(
                ChatAPIEndpoint.attachmentDownload(roomId = roomId, key = key, expiresInSeconds = expiresInSeconds),
                bearerToken = token,
            )
            .downloadUrl

    override suspend fun downloadAttachmentBytes(url: String): ByteArray =
        apiClient.downloadBytes(url, longRunning = true)

    override suspend fun downloadAttachmentToFile(url: String, destination: File) {
        apiClient.downloadToFile(url, destination, longRunning = true)
    }

    override suspend fun markMessagesRead(roomId: String, messageId: String, token: String) {
        apiClient.post<MarkMessageReadRequest, JsonObject>(
            ChatAPIEndpoint.markMessagesRead(roomId),
            MarkMessageReadRequest(messageId),
            bearerToken = token,
        )
    }

    override suspend fun pinRoom(roomId: String, pinned: Boolean, token: String) {
        apiClient.send<JsonObject>(ChatAPIEndpoint.pinRoom(roomId, pinned), bearerToken = token)
    }

    override suspend fun updateNotificationSettings(roomId: String, notificationSettings: Int, token: String) {
        apiClient.post<UpdateNotificationSettingsRequest, JsonObject>(
            ChatAPIEndpoint.updateNotificationSettings(roomId),
            UpdateNotificationSettingsRequest(notificationSettings),
            bearerToken = token,
        )
    }

    override suspend fun muteRoom(roomId: String, muteDurationSeconds: Long?, token: String): java.time.Instant? =
        apiClient.post<UpdateNotificationSettingsRequest, NotificationSettingsResponse>(
            ChatAPIEndpoint.updateNotificationSettings(roomId),
            UpdateNotificationSettingsRequest(notificationSettings = 2, muteDurationSeconds = muteDurationSeconds),
            bearerToken = token,
        ).mutedUntilInstant()

    override suspend fun deleteMessage(roomId: String, messageId: String, token: String): BackendChatMessage =
        apiClient.send(ChatAPIEndpoint.deleteMessage(roomId, messageId), bearerToken = token)

    override suspend fun editMessage(roomId: String, messageId: String, content: String, token: String): BackendChatMessage =
        editMessage(roomId, messageId, content, token, originalText = null)

    override suspend fun editMessage(roomId: String, messageId: String, content: String, token: String, originalText: String?): BackendChatMessage =
        apiClient.patch(
            ChatAPIEndpoint.editMessage(roomId, messageId),
            EditMessageRequest(content = content, originalText = originalText?.trim()?.takeIf { it.isNotBlank() }),
            bearerToken = token,
        )

    override suspend fun pinMessage(roomId: String, messageId: String, pinned: Boolean, token: String): BackendChatMessage? =
        apiClient
            .send<PinMessageResponse>(ChatAPIEndpoint.pinMessage(roomId, messageId, pinned), bearerToken = token)
            .message

    override suspend fun addReaction(roomId: String, messageId: String, reactionKey: String, token: String): List<MessageReactionSummary> =
        apiClient
            .post<AddReactionRequest, ReactionResponse>(
                ChatAPIEndpoint.addReaction(roomId, messageId),
                AddReactionRequest(reactionKey),
                bearerToken = token,
            )
            .summaries

    override suspend fun removeReaction(roomId: String, messageId: String, reactionKey: String, token: String): List<MessageReactionSummary> =
        apiClient
            .send<ReactionResponse>(
                ChatAPIEndpoint.removeReaction(roomId, messageId, reactionKey),
                bearerToken = token,
            )
            .summaries

    override suspend fun fetchReactions(roomId: String, messageId: String, token: String): List<MessageReactionSummary> =
        apiClient
            .get<ReactionResponse>(ChatAPIEndpoint.messageReactions(roomId, messageId), bearerToken = token)
            .summaries

    override suspend fun fetchChatFolders(token: String, since: String?): BackendChatFoldersResponse? =
        try {
            apiClient.get<BackendChatFoldersResponse>(ChatAPIEndpoint.chatFolders(since), bearerToken = token)
        } catch (error: NetworkFailure) {
            // v3 服务端没有会话分组接口：不算错误，只显示内置分组。
            if (error.isMissingRoute()) null else throw error
        }

    override suspend fun setRoomMarkedUnread(roomId: String, marked: Boolean, token: String) {
        apiClient.send<JsonObject>(ChatAPIEndpoint.markedUnread(roomId, marked), bearerToken = token)
    }

    override suspend fun markAllRoomsRead(token: String): Boolean =
        try {
            apiClient.send<JsonObject>(ChatAPIEndpoint.readAllRooms, bearerToken = token)
            true
        } catch (error: NetworkFailure) {
            if (error.isMissingRoute()) false else throw error
        }

    override suspend fun archiveChat(roomId: String, token: String) {
        apiClient.send<JsonObject>(ChatAPIEndpoint.archiveChat(roomId), bearerToken = token)
    }

    override suspend fun restoreChat(roomId: String, token: String) {
        apiClient.send<JsonObject>(ChatAPIEndpoint.restoreChat(roomId), bearerToken = token)
    }

    override suspend fun clearMessages(roomId: String, token: String): Long =
        apiClient
            .send<ClearRoomMessagesResponse>(ChatAPIEndpoint.clearMessages(roomId), bearerToken = token)
            .deletedCount

    override suspend fun forwardMessage(targetRoomId: String, originalMessageId: String, token: String): BackendChatMessage =
        apiClient
            .post<ForwardMessageRequest, SendMessageResponse>(
                ChatAPIEndpoint.forwardMessage(targetRoomId),
                ForwardMessageRequest(originalMessageId = originalMessageId),
                bearerToken = token,
            )
            .message

    override suspend fun fetchMessageReads(roomId: String, messageId: String, token: String): List<MessageReadInfo> =
        fetchMessageReadList(roomId, messageId, token).readers

    override suspend fun fetchMessageReadList(roomId: String, messageId: String, token: String): com.redcode.im.androidapp.core.model.MessageReadList =
        parseMessageReadList(apiClient.get<kotlinx.serialization.json.JsonElement>(ChatAPIEndpoint.messageReads(roomId, messageId), bearerToken = token))

    override suspend fun favoriteMessage(roomId: String, messageId: String, favorite: Boolean, token: String) {
        apiClient.send<JsonObject>(ChatAPIEndpoint.favoriteMessage(roomId, messageId, favorite), bearerToken = token)
    }

    override suspend fun fetchFavorites(limit: Int, offset: Int, token: String): List<FavoriteMessage> =
        apiClient
            .get<ListFavoritesResponse>(ChatAPIEndpoint.favorites(limit = limit, offset = offset), bearerToken = token)
            .items
            .map { it.toDomain() }

    override suspend fun searchMessagesGlobal(
        query: String,
        roomId: String?,
        limit: Int,
        offset: Int,
        token: String,
    ): List<GlobalMessageSearchResult> =
        apiClient
            .get<MessageSearchResponse>(
                ChatAPIEndpoint.searchMessagesGlobal(query = query, roomId = roomId, limit = limit, offset = offset),
                bearerToken = token,
            )
            .results
            .map { it.toDomain() }

    override suspend fun searchSuggestions(prefix: String, token: String): List<String> =
        apiClient.get(ChatAPIEndpoint.searchSuggestions(prefix = prefix), bearerToken = token)

    override suspend fun fetchTrendingKeywords(token: String): List<TrendingKeyword> =
        apiClient
            .get<List<BackendTrendingKeyword>>(ChatAPIEndpoint.trendingKeywords, bearerToken = token)
            .map { it.toDomain() }

    private fun MessagePart.toRequest(): SendMessagePartRequest {
        val attachment = attachment
        return SendMessagePartRequest(
            type = type.toWireName(),
            text = text?.trim()?.takeIf { it.isNotBlank() },
            key = attachment?.key,
            name = attachment?.name,
            mime = attachment?.mime,
            size = attachment?.size,
            width = attachment?.width?.takeIf { type == MessagePartType.Image || type == MessagePartType.Video },
            height = attachment?.height?.takeIf { type == MessagePartType.Image || type == MessagePartType.Video },
            durationMs = attachment?.durationMs?.takeIf { type == MessagePartType.Audio || type == MessagePartType.Video },
            thumbnailKey = attachment?.thumbnailKey?.takeIf { type == MessagePartType.Image || type == MessagePartType.Video },
            extra = MessagePartExtras.encodeSendExtra(this),
            linkPreviewToken = linkPreviewToken?.takeIf { type == MessagePartType.Text && it.isNotBlank() },
        )
    }

    private fun String.toHttpMethod(): HTTPMethod =
        when (uppercase()) {
            "POST" -> HTTPMethod.POST
            "PATCH" -> HTTPMethod.PATCH
            "DELETE" -> HTTPMethod.DELETE
            else -> HTTPMethod.PUT
        }

    // ---- 分片上传（契约：docs/reference/api/api-reference.md「分片上传 API」） ----

    override suspend fun initiateMultipart(
        roomId: String,
        partType: String,
        filename: String?,
        contentType: String?,
        fileSize: Long,
        token: String,
    ): MultipartPlan {
        val response =
            apiClient.post<MultipartInitiateRequestDto, MultipartInitiateResponseDto>(
                APIEndpoint(HTTPMethod.POST, "/rooms/$roomId/messages/attachments/multipart/initiate"),
                MultipartInitiateRequestDto(partType = partType, filename = filename, contentType = contentType, fileSize = fileSize),
                bearerToken = token,
            )
        if (!response.success) throw IllegalStateException(response.message.ifBlank { "initiate multipart failed" })
        return MultipartPlan(
            sessionId = response.sessionId?.takeIf { it.isNotBlank() } ?: throw IllegalStateException("分片初始化响应缺少 session_id"),
            key = response.key?.takeIf { it.isNotBlank() } ?: throw IllegalStateException("分片初始化响应缺少 key"),
            partSize = response.partSize?.takeIf { it > 0 } ?: throw IllegalStateException("分片初始化响应缺少 part_size"),
            totalParts = response.totalParts?.takeIf { it > 0 } ?: throw IllegalStateException("分片初始化响应缺少 total_parts"),
        )
    }

    override suspend fun getMultipartSession(sessionId: String, token: String): MultipartSessionState? {
        val response =
            try {
                apiClient.get<MultipartSessionResponseDto>(
                    APIEndpoint(HTTPMethod.GET, "/uploads/multipart/sessions/$sessionId"),
                    bearerToken = token,
                )
            } catch (error: NetworkFailure) {
                if (error.statusCode == 404 || error.statusCode == 403) return null
                throw error
            }
        val info = response.session ?: return null
        val parts = linkedMapOf<Int, String>()
        (info.uploadedParts as? JsonObject)?.forEach { (number, etag) ->
            val partNumber = number.toIntOrNull() ?: return@forEach
            val tag = runCatching { etag.jsonPrimitive.content }.getOrNull()?.takeIf { it.isNotBlank() } ?: return@forEach
            parts[partNumber] = tag
        }
        return MultipartSessionState(
            sessionId = info.sessionId.ifBlank { sessionId },
            key = info.objectKey,
            partSize = info.partSize,
            totalParts = info.totalParts,
            status = info.status,
            uploadedParts = parts,
        )
    }

    override suspend fun signMultipartPart(sessionId: String, partNumber: Int, token: String): DirectUploadSignature {
        val response =
            apiClient.post<PartSignatureRequestDto, PartSignatureResponseDto>(
                APIEndpoint(HTTPMethod.POST, "/uploads/multipart/sessions/$sessionId/parts/signature"),
                PartSignatureRequestDto(partNumber),
                bearerToken = token,
            )
        return response.signature?.takeIf { response.success } ?: throw IllegalStateException(response.message.ifBlank { "part signature failed" })
    }

    override suspend fun commitMultipartPart(sessionId: String, partNumber: Int, etag: String, token: String) {
        apiClient.post<PartCommitRequestDto, SimpleSuccessResponseDto>(
            APIEndpoint(HTTPMethod.POST, "/uploads/multipart/sessions/$sessionId/parts/commit"),
            PartCommitRequestDto(partNumber, etag),
            bearerToken = token,
        )
    }

    override suspend fun completeMultipart(sessionId: String, parts: List<Pair<Int, String>>, token: String) {
        val response =
            apiClient.post<CompleteMultipartRequestDto, SimpleSuccessResponseDto>(
                APIEndpoint(HTTPMethod.POST, "/uploads/multipart/sessions/$sessionId/complete"),
                CompleteMultipartRequestDto(parts.map { CompletedPartDto(it.first, it.second) }),
                bearerToken = token,
            )
        if (!response.success) throw IllegalStateException(response.message.ifBlank { "complete multipart failed" })
    }

    override suspend fun abortMultipart(sessionId: String, token: String) {
        apiClient.send<SimpleSuccessResponseDto>(
            APIEndpoint(HTTPMethod.POST, "/uploads/multipart/sessions/$sessionId/abort"),
            bearerToken = token,
        )
    }

    override suspend fun putFileRange(
        signature: DirectUploadSignature,
        file: File,
        offset: Long,
        length: Long,
        contentType: String?,
        onProgress: (Long) -> Unit,
    ): String? =
        apiClient
            .uploadFileRange(
                url = signature.url,
                method = signature.method.toHttpMethod(),
                headers = signature.headers,
                file = file,
                offset = offset,
                length = length,
                contentType = contentType,
                onProgress = { written, _ -> onProgress(written) },
            )["etag"]
}

/**
 * 路由不存在（v3 等旧服务端没有该接口）：
 * - 404；
 * - 405：路径被其它路由的不同方法占用（如 `POST /rooms/read-all` 撞上 `/rooms/{room_id}`）；
 * - 403 且响应体里没有业务码：服务端把未匹配的路径交给后台管理路由，非管理员得到一个空响应体的 403
 *   （2026-11-20 在本机 v3 服务端实测 `GET /chat-folders`、`PUT /rooms/{id}/marked-unread` 均如此）。
 *   真正的业务拒绝（如非成员）带 JSON 错误体与业务码，不会被当成“接口不存在”。
 */
internal fun NetworkFailure.isMissingRoute(): Boolean =
    statusCode == 404 || statusCode == 405 || (statusCode == 403 && code == null)
