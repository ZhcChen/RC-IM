package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.upload.streamSource
import com.redcode.im.androidapp.data.upload.streamUploadMainAttachment
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.AttachmentUploadProtection
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.FavoriteMessage
import com.redcode.im.androidapp.core.model.GlobalMessageSearchResult
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.core.model.MessageSticker
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageReactionSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.TrendingKeyword
import com.redcode.im.androidapp.core.model.VideoThumbnailPayload
import com.redcode.im.androidapp.core.model.visibleText
import com.redcode.im.androidapp.crash.RedCodeChatTrace
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.CancellationException
import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.e2ee.E2eeMessageSource
import com.redcode.im.androidapp.e2ee.IncomingChatMessageResolver
import com.redcode.im.androidapp.e2ee.PlaintextIncomingMessageResolver
import com.redcode.im.androidapp.e2ee.OutgoingTextMessageRouter
import com.redcode.im.androidapp.e2ee.PlaintextOutgoingTextMessageRouter
import com.redcode.im.androidapp.e2ee.AttachmentMessageRouter
import com.redcode.im.androidapp.e2ee.E2eeAttachmentPart
import com.redcode.im.androidapp.e2ee.PlaintextAttachmentMessageRouter
import java.time.Instant
import java.io.File
import java.util.UUID
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.ensureActive

class RemoteChatRepository(
    private val remoteDataSource: ChatRemoteDataSource,
    private val session: StateFlow<AuthSession?>,
    private val attachmentFileCache: FileResourceCache? = null,
    incomingResolver: IncomingChatMessageResolver? = null,
    outgoingRouter: OutgoingTextMessageRouter? = null,
    attachmentRouter: AttachmentMessageRouter? = null,
    private val plaintextThumbnailMode: suspend () -> Boolean = { false },
    private val streamingUploader: com.redcode.im.androidapp.data.upload.StreamingAttachmentUploader? = null,
    private val uploadProgressHub: com.redcode.im.androidapp.data.upload.UploadProgressHub? = null,
    private val thumbnailValidator: (ByteArray) -> Boolean = { com.redcode.im.androidapp.data.media.isValidThumbnail(it) },
    private val sendRetryPolicy: MessageSendRetryPolicy = MessageSendRetryPolicy.Default,
) : ChatRepository {
    private val incomingResolver = incomingResolver ?: PlaintextIncomingMessageResolver
    private val outgoingRouter = outgoingRouter ?: PlaintextOutgoingTextMessageRouter
    private val attachmentRouter = attachmentRouter ?: PlaintextAttachmentMessageRouter
    private val summaryState = MutableStateFlow<List<ChatSummary>>(emptyList())
    private val messageState = MutableStateFlow<Map<String, List<ChatMessage>>>(emptyMap())

    override val chats: Flow<List<ChatSummary>> = summaryState

    override fun messages(roomId: String): Flow<List<ChatMessage>> =
        messageState.map { it[roomId].orEmpty() }

    override suspend fun refreshChats() {
        val accountId = session.value?.user?.id
        val summaries =
            remoteDataSource
                .fetchChats(requireToken())
                .map { it.toDomain() }
                .sortedWith(compareByDescending<ChatSummary> { it.isPinned }.thenByDescending { it.updatedAt })
        ensureRecoveryAccount(accountId)
        summaryState.value = summaries
    }

    override suspend fun refreshUnreadCounts() {
        val accountId = session.value?.user?.id
        val counts = remoteDataSource.fetchUnreadCounts(requireToken()).associate { it.roomId to it.unreadCount }
        ensureRecoveryAccount(accountId)
        summaryState.value =
            summaryState.value.map { summary ->
                summary.copy(unreadCount = counts[summary.roomId] ?: summary.unreadCount)
            }
    }

    override suspend fun refreshUnreadCount(roomId: String) {
        val accountId = session.value?.user?.id
        val count = remoteDataSource.fetchUnreadCount(roomId = roomId, token = requireToken())
        ensureRecoveryAccount(accountId)
        summaryState.value =
            summaryState.value.map { summary ->
                if (summary.roomId == roomId) summary.copy(unreadCount = count.unreadCount) else summary
            }
    }

    override suspend fun refreshMessages(roomId: String, limit: Int) {
        val messages =
            remoteDataSource
                .loadMessages(roomId = roomId, token = requireToken(), limit = limit)
                .map { incoming ->
                    val cached = messageState.value[roomId].orEmpty().firstOrNull { it.id == incoming.id }
                    val message = incomingResolver.resolve(incoming, E2eeMessageSource.History, cached)
                    message.withAttachmentLocalPathsFrom(messageState.value[roomId].orEmpty().firstOrNull { it.id == message.id })
                }
                .sortedWith(compareBy<ChatMessage> { it.createdAt }.thenBy { it.id })
        messageState.value = messageState.value + (roomId to messages)
    }

    override suspend fun recoverRecentMessages(roomId: String) {
        val accountId = session.value?.user?.id
        val incoming = remoteDataSource.loadMessages(roomId, requireToken(), limit = 100)
        val recovered = incoming.map { dto ->
            val cached = messageState.value[roomId].orEmpty().firstOrNull { it.id == dto.id }
            incomingResolver.resolve(dto, E2eeMessageSource.History, cached).withAttachmentLocalPathsFrom(cached)
        }
        ensureRecoveryAccount(accountId)
        val merged = (messageState.value[roomId].orEmpty() + recovered).associateBy { it.id }.values
            .sortedWith(compareBy<ChatMessage> { it.createdAt }.thenBy { it.id })
        messageState.value = messageState.value + (roomId to merged)
    }

    private suspend fun ensureRecoveryAccount(accountId: String?) {
        kotlinx.coroutines.currentCoroutineContext().ensureActive()
        if (accountId == null || session.value?.user?.id != accountId) throw kotlinx.coroutines.CancellationException("Chat account changed")
    }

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

    override suspend fun loadOlderMessages(roomId: String, limit: Int): Boolean {
        val currentMessages = messageState.value[roomId].orEmpty()
        val beforeId = currentMessages.firstOrNull { it.id.isApiUuid() }?.id ?: return false
        val existingIds = currentMessages.map { it.id }.toSet()
        val older =
            remoteDataSource
                .loadMessages(roomId = roomId, token = requireToken(), limit = limit, beforeId = beforeId)
                .map { incoming ->
                    val cached = currentMessages.firstOrNull { it.id == incoming.id }
                    val message = incomingResolver.resolve(incoming, E2eeMessageSource.History, cached)
                    message.withAttachmentLocalPathsFrom(currentMessages.firstOrNull { it.id == message.id })
                }
                .filterNot { it.id in existingIds }
        if (older.isEmpty()) return false
        val merged =
            (older + currentMessages)
                .distinctBy { it.id }
                .sortedWith(compareBy<ChatMessage> { it.createdAt }.thenBy { it.id })
        messageState.value = messageState.value + (roomId to merged)
        return true
    }

    private val pinnedChanges =
        kotlinx.coroutines.flow.MutableSharedFlow<String>(
            extraBufferCapacity = 16,
            onBufferOverflow = kotlinx.coroutines.channels.BufferOverflow.DROP_OLDEST,
        )
    private val detachedLoader by lazy {
        DetachedMessageLoader(
            remote = remoteDataSource,
            resolver = this.incomingResolver,
            token = ::requireToken,
            cachedMessages = { roomId -> messageState.value[roomId].orEmpty() },
        )
    }

    override val pinnedMessageChanges: Flow<String> = pinnedChanges

    override fun notifyPinnedMessagesChanged(roomId: String) {
        pinnedChanges.tryEmit(roomId)
    }

    override suspend fun fetchPinnedMessages(roomId: String): List<ChatMessage>? {
        val accountId = session.value?.user?.id
        return detachedLoader.pinned(roomId).also { ensureRecoveryAccount(accountId) }
    }

    override suspend fun fetchMessageContext(roomId: String, messageId: String, limit: Int): List<ChatMessage> {
        val accountId = session.value?.user?.id
        return detachedLoader.around(roomId, messageId, limit).also { ensureRecoveryAccount(accountId) }
    }

    override suspend fun fetchMessagesDetached(roomId: String, beforeId: String?, sinceId: String?, limit: Int): List<ChatMessage> {
        val accountId = session.value?.user?.id
        return detachedLoader.page(roomId, beforeId, sinceId, limit).also { ensureRecoveryAccount(accountId) }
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
        val quotedMessage =
            quotedMessageId?.let { quoteId ->
                messageState.value[roomId].orEmpty().firstOrNull { it.id == quoteId }?.toQuote()
            }
        val pending =
            ChatMessage(
                id = "local-${UUID.randomUUID()}",
                roomId = roomId,
                senderId = senderId,
                senderName = senderName,
                text = normalized,
                status = MessageStatus.Pending,
                createdAt = Instant.now(),
                quotedMessage = quotedMessage,
                originalText = originalText.normalizedOriginal(normalized),
            )
        upsertLocalMessage(pending)
        return try {
            sendPending(pending, quotedMessageId = quotedMessageId, retry = false)
        } catch (error: kotlinx.coroutines.CancellationException) {
            throw error
        } catch (error: Exception) {
            throw MessageSendFailure(pending.id, error)
        }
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
        val quotedMessage =
            quotedMessageId?.let { quoteId ->
                messageState.value[roomId].orEmpty().firstOrNull { it.id == quoteId }?.toQuote()
            }
        val pending =
            ChatMessage(
                id = "local-${UUID.randomUUID()}",
                roomId = roomId,
                senderId = senderId,
                senderName = senderName,
                text = normalizedText,
                status = MessageStatus.Pending,
                createdAt = Instant.now(),
                quotedMessage = quotedMessage,
                parts = normalizedParts,
                originalText = originalText.normalizedOriginal(normalizedText),
            )
        upsertLocalMessage(pending)
        return sendPending(pending, quotedMessageId = quotedMessageId, retry = false)
    }

    override fun uploadsEncrypted(): Boolean = attachmentRouter.encryptsUploads()

    override suspend fun fetchAttachmentDownloadUrl(roomId: String, key: String, expiresInSeconds: Int): String? =
        remoteDataSource.fetchAttachmentDownloadUrl(
            roomId = roomId,
            key = key,
            token = requireToken(),
            expiresInSeconds = expiresInSeconds,
        )

    override suspend fun uploadAndSendAttachment(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        type: MessagePartType,
        text: String?,
        quotedMessageId: String?,
        onProgress: (String, Float) -> Unit,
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
            onPendingAcceptance = {},
        )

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
    ): ChatMessage =
        uploadAttachmentInternal(roomId, senderId, senderName, file, type, text, quotedMessageId, onProgress, onPendingAcceptance, sticker = null, originalText = null)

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
        uploadAttachmentInternal(roomId, senderId, senderName, file, type, text, quotedMessageId, onProgress, onPendingAcceptance, sticker = null, originalText = originalText)

    override suspend fun uploadAndSendSticker(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        sticker: MessageSticker,
        quotedMessageId: String?,
        onProgress: (String, Float) -> Unit,
    ): ChatMessage =
        uploadAttachmentInternal(roomId, senderId, senderName, file, MessagePartType.Image, null, quotedMessageId, onProgress, {}, sticker, originalText = null)

    override suspend fun sendTextWithLinkPreview(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
        linkPreviewToken: String,
        draftPreview: MessageLinkPreview?,
    ): ChatMessage =
        sendTextWithLinkPreview(roomId, senderId, senderName, text, quotedMessageId, linkPreviewToken, draftPreview, originalText = null)

    override suspend fun sendTextWithLinkPreview(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
        linkPreviewToken: String,
        draftPreview: MessageLinkPreview?,
        originalText: String?,
    ): ChatMessage {
        val normalized = text.trim()
        require(normalized.isNotBlank()) { AppText.string(R.string.g3_message_empty) }
        val quotedMessage =
            quotedMessageId?.let { quoteId ->
                messageState.value[roomId].orEmpty().firstOrNull { it.id == quoteId }?.toQuote()
            }
        val pending =
            ChatMessage(
                id = "local-${UUID.randomUUID()}",
                roomId = roomId,
                senderId = senderId,
                senderName = senderName,
                text = normalized,
                status = MessageStatus.Pending,
                createdAt = Instant.now(),
                quotedMessage = quotedMessage,
                parts = listOf(linkPreviewTextPart(normalized, linkPreviewToken, draftPreview)),
                originalText = originalText.normalizedOriginal(normalized),
            )
        upsertLocalMessage(pending)
        return try {
            sendPending(pending, quotedMessageId = quotedMessageId, retry = false)
        } catch (error: kotlinx.coroutines.CancellationException) {
            throw error
        } catch (error: Exception) {
            throw MessageSendFailure(pending.id, error)
        }
    }

    private suspend fun uploadAttachmentInternal(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        type: MessagePartType,
        text: String?,
        quotedMessageId: String?,
        onProgress: (String, Float) -> Unit,
        onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
        sticker: MessageSticker?,
        originalText: String?,
    ): ChatMessage {
        val active = session.value ?: error(AppText.string(R.string.g3_login_first))
        check(active.user.id == senderId) { AppText.string(R.string.g3_attach_sender_mismatch) }
        val token = active.tokens.accessToken.takeIf { it.isNotBlank() } ?: error(AppText.string(R.string.g3_login_first))
        suspend fun checkAccount() = ensureRecoveryAccount(senderId)
        checkAccount()
        val normalizedText = text?.trim().orEmpty()
        require(normalizedText.isNotBlank() || file.contentSize > 0L) { AppText.string(R.string.g3_message_content_empty) }
        val quotedMessage = quotedMessageId?.let { id -> messageState.value[roomId].orEmpty().firstOrNull { it.id == id }?.toQuote() }
        var pending =
            ChatMessage(
                id = "local-${UUID.randomUUID()}",
                roomId = roomId,
                senderId = senderId,
                senderName = senderName,
                text = normalizedText,
                status = MessageStatus.Pending,
                createdAt = Instant.now(),
                quotedMessage = quotedMessage,
                originalText = originalText.normalizedOriginal(normalizedText),
                parts =
                    listOf(
                        MessagePart(
                            position = 0,
                            type = type,
                            sticker = sticker?.takeIf { type == MessagePartType.Image },
                            attachment =
                                MessageAttachment(
                                    key = "local/${file.fileName}",
                                    name = file.fileName,
                                    mime = file.mime,
                                    size = file.contentSize,
                                    width = file.width,
                                    height = file.height,
                                    durationMs = file.durationMs,
                                    localPath = file.localPath,
                                    thumbnailLocalPath = file.videoThumbnail?.localPath,
                                    uploadProtection = when (file.expectedUploadEncrypted) {
                                        true -> AttachmentUploadProtection.Encrypted
                                        false -> AttachmentUploadProtection.Plaintext
                                        null -> AttachmentUploadProtection.NotStarted
                                    },
                                ),
                        ),
                    ),
            )
        kotlinx.coroutines.currentCoroutineContext().ensureActive()
        upsertLocalMessage(pending)
        try {
            onPendingAcceptance(PendingAcceptanceResult.Accepted(pending.id))
            checkAccount()
            onProgress(pending.id, 0.05f)
            checkAccount()
            val thumbnailAllowed = file.expectedUploadEncrypted != true && (file.thumbnailKey != null || file.videoThumbnail != null) &&
                attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()
            val thumbnailKey = if (!thumbnailAllowed) null else
                file.thumbnailKey
                    ?.takeIf { it.isNotBlank() }
                    ?: file.videoThumbnail?.let { thumbnail ->
                        // 封面只是增强：上传失败（超时/网络/签名）时降级为无封面继续发主附件；
                        // 取消必须原样抛出，账号切换由 checkAccount 再次抛出。
                        val uploadedThumbnail =
                            try {
                                uploadThumbnail(
                                    roomId = roomId,
                                    thumbnail = thumbnail,
                                    token = token,
                                    messageId = pending.id,
                                    onProgress = onProgress,
                                    checkAccount = ::checkAccount,
                                )
                            } catch (cancelled: CancellationException) {
                                throw cancelled
                            } catch (error: Exception) {
                                // 仅传输/HTTP 类失败降级；runtime 模式变化等状态错误仍须中止发送。
                                if (error !is java.io.IOException && error !is com.redcode.im.androidapp.network.NetworkFailure) throw error
                                RedCodeChatTrace.append("attachment room=$roomId stage=thumbnail-degraded error=${error.javaClass.simpleName}")
                                null
                            }
                        checkAccount()
                        uploadedThumbnail?.also { (key, localPath) ->
                            pending = pending.withAttachment { it.copy(thumbnailKey = key, thumbnailLocalPath = localPath ?: it.thumbnailLocalPath) }
                            upsertLocalMessage(pending)
                        }?.first
                    }
            pending = pending.withAttachment { it.copy(thumbnailKey = thumbnailKey) }
            checkAccount()
            if (thumbnailKey != null) {
                upsertLocalMessage(pending)
            }
            onProgress(pending.id, 0.25f)
            checkAccount()
            val uploaded =
                uploadMainAttachment(
                    roomId = roomId,
                    file = file,
                    type = type,
                    token = token,
                    messageId = pending.id,
                    progressFrom = if (thumbnailKey != null) 0.25f else 0.15f,
                    progressTo = 0.85f,
                    onProgress = onProgress,
                    checkAccount = ::checkAccount,
                    onProtectionKnown = { encrypted ->
                        checkAccount()
                        pending = pending.withAttachment { it.copy(uploadProtection = if (encrypted) AttachmentUploadProtection.Encrypted else AttachmentUploadProtection.Plaintext) }
                        upsertLocalMessage(pending)
                    },
                )
            checkAccount()
            pending =
                pending.withAttachment {
                    it.copy(
                        key = uploaded.key,
                        localPath = uploaded.localPath,
                    )
                }
            upsertLocalMessage(pending)
            if (thumbnailKey != null) check(attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()) { "附件上传期间 runtime 已变化" }
            onProgress(pending.id, 0.9f)
            checkAccount()
            val sent =
                sendPending(
                    pending,
                    quotedMessageId = quotedMessageId,
                    retry = false,
                    attachmentParts = uploaded.attachmentParts,
                    requestAccountId = senderId,
                    requestToken = token,
                )
            onProgress(pending.id, 1f)
            return sent
        } catch (error: Throwable) {
            RedCodeChatTrace.append("attachment room=$roomId stage=upload-failed message=${pending.id} error=${error.javaClass.simpleName}:${error.message}")
            if (session.value?.user?.id == senderId) upsertLocalMessage(pending.copy(status = MessageStatus.Failed))
            throw error
        } finally {
            uploadProgressHub?.clear(pending.id)
        }
    }

    private suspend fun uploadThumbnail(
        roomId: String,
        thumbnail: com.redcode.im.androidapp.core.model.VideoThumbnailPayload,
        token: String,
        messageId: String,
        onProgress: (String, Float) -> Unit,
        checkAccount: suspend () -> Unit,
    ): Pair<String, String?> {
        require(thumbnail.bytes.isNotEmpty() && thumbnail.bytes.size <= 1024 * 1024) { "缩略图大小无效" }
        require(thumbnail.mime in setOf("image/jpeg", "image/png")) { "缩略图类型无效" }
        check(attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()) { "当前模式不支持明文缩略图" }
        checkAccount()
        val descriptor =
            remoteDataSource.requestAttachmentSignature(
                roomId = roomId,
                partType = "image",
                purpose = "thumbnail",
                filename = thumbnail.fileName,
                contentType = thumbnail.mime,
                fileSize = thumbnail.bytes.size.toLong(),
                token = token,
            )
        checkAccount()
        if (!descriptor.success) {
            error(descriptor.message.ifBlank { AppText.string(R.string.g3_video_cover_sign_failed) })
        }
        val key =
            descriptor.key
                ?.takeIf { it.isNotBlank() }
                ?: descriptor.signature?.key?.takeIf { it.isNotBlank() }
                ?: error("视频封面签名响应缺少 key")
        descriptor.signature?.let { signature ->
            check(attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()) { "缩略图上传期间 runtime 已变化" }
            checkAccount()
            remoteDataSource.uploadAttachmentBytesWithProgress(
                signature = signature,
                bytes = thumbnail.bytes,
                contentType = thumbnail.mime,
            ) { written, total ->
                onProgress(messageId, progressInRange(from = 0.05f, to = 0.25f, written = written, total = total))
            }
            checkAccount()
        }
        check(attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()) { "缩略图上传期间 runtime 已变化" }
        checkAccount()
        val commit = remoteDataSource.commitAttachmentUpload(roomId = roomId, key = key, fileSize = thumbnail.bytes.size.toLong(), token = token)
        checkAccount()
        if (!commit.success) {
            error(commit.message.ifBlank { AppText.string(R.string.g3_video_cover_commit_failed) })
        }
        val cached = attachmentFileCache?.put(key = key, bytes = thumbnail.bytes, expectedSize = thumbnail.bytes.size.toLong())
        checkAccount()
        return key to (thumbnail.localPath?.takeIf { File(it).isFile } ?: cached?.localPath ?: thumbnail.localPath)
    }

    private data class UploadedMainAttachment(
        val key: String,
        val localPath: String?,
        val attachmentParts: List<E2eeAttachmentPart>,
    )

    private suspend fun uploadMainAttachment(
        roomId: String,
        file: AttachmentUploadPayload,
        type: MessagePartType,
        token: String,
        messageId: String,
        progressFrom: Float,
        progressTo: Float,
        onProgress: (String, Float) -> Unit,
        checkAccount: suspend () -> Unit,
        onProtectionKnown: suspend (Boolean) -> Unit,
    ): UploadedMainAttachment {
        val uploader = streamingUploader
        val streamSource = file.streamSource()
        if (uploader != null && streamSource != null && !attachmentRouter.encryptsUploads()) {
            val streamed =
                streamUploadMainAttachment(
                    uploader = uploader,
                    hub = uploadProgressHub,
                    roomId = roomId,
                    file = file,
                    source = streamSource,
                    type = type,
                    token = token,
                    messageId = messageId,
                    onFraction = { fraction -> onProgress(messageId, progressFrom + (progressTo - progressFrom) * fraction) },
                    checkAccount = checkAccount,
                    onProtectionKnown = onProtectionKnown,
                    stillPlaintext = { !attachmentRouter.encryptsUploads() },
                    commit = { key, size -> remoteDataSource.commitAttachmentUpload(roomId = roomId, key = key, fileSize = size, token = token) },
                    cache = attachmentFileCache,
                )
            return UploadedMainAttachment(key = streamed.key, localPath = streamed.localPath, attachmentParts = emptyList())
        }
        // 内存通道（E2EE 整体加密 / 无本地文件的小载荷）：E2EE 在读入前先做大小保护。
        if (attachmentRouter.encryptsUploads() && file.contentSize > com.redcode.im.androidapp.data.uploads.UploadPolicy.MAX_E2EE_ATTACHMENT_BYTES) {
            throw IllegalArgumentException(AppText.string(R.string.attachment_too_large_for_e2ee, com.redcode.im.androidapp.data.uploads.UploadPolicy.MAX_E2EE_ATTACHMENT_BYTES / (1024L * 1024L)))
        }
        val plainBytes = file.readAllBytes().takeIf { it.isNotEmpty() }
            ?: file.localPath?.let(::File)?.takeIf { it.isFile }?.readBytes()
            ?: error(AppText.string(R.string.attachment_read_failed))
        val descriptor =
            remoteDataSource.requestAttachmentSignature(
                roomId = roomId,
                partType = type.toWireName(),
                filename = file.fileName,
                contentType = file.mime,
                fileSize = plainBytes.size.toLong(),
                token = token,
            )
        checkAccount()
        if (!descriptor.success) {
            error(descriptor.message.ifBlank { AppText.string(R.string.g3_upload_sign_failed) })
        }
        val key =
            descriptor.key
                ?.takeIf { it.isNotBlank() }
                ?: descriptor.signature?.key?.takeIf { it.isNotBlank() }
                ?: error("上传签名响应缺少 key")
        val prepared =
            attachmentRouter.prepareUpload(
                roomId = roomId,
                objectKey = key,
                name = file.fileName,
                mimeType = file.mime ?: "application/octet-stream",
                size = plainBytes.size.toLong(),
                partPosition = 0,
                plaintext = plainBytes,
            )
        val encrypted = prepared != null
        check(file.expectedUploadEncrypted == null || file.expectedUploadEncrypted == encrypted) { AppText.string(R.string.g3_attach_encrypt_mode_changed) }
        onProtectionKnown(encrypted)
        checkAccount()
        val uploadBytes = prepared?.ciphertext ?: plainBytes
        val legacyThrottle =
            com.redcode.im.androidapp.data.upload.ProgressThrottle { written, total ->
                uploadProgressHub?.report(messageId, written, total)
                onProgress(messageId, progressInRange(from = progressFrom, to = progressTo, written = written, total = total))
            }
        descriptor.signature?.let { signature ->
            remoteDataSource.uploadAttachmentBytesWithProgress(
                signature = signature,
                bytes = uploadBytes,
                contentType = file.mime,
            ) { written, total ->
                legacyThrottle.report(written, total)
            }
            checkAccount()
        }
        val commit = remoteDataSource.commitAttachmentUpload(roomId = roomId, key = key, fileSize = uploadBytes.size.toLong(), token = token)
        checkAccount()
        if (!commit.success) {
            error(commit.message.ifBlank { AppText.string(R.string.g3_attach_commit_failed) })
        }
        val actualSize = plainBytes.size.toLong()
        val cached = attachmentFileCache?.put(key = key, bytes = plainBytes, expectedSize = actualSize)
        checkAccount()
        return UploadedMainAttachment(
            key = key,
            localPath = file.localPath?.takeIf { File(it).isFile } ?: cached?.localPath ?: file.localPath,
            attachmentParts = prepared?.let { listOf(it.part) }.orEmpty(),
        )
    }

    private fun ChatMessage.withAttachment(transform: (MessageAttachment) -> MessageAttachment): ChatMessage =
        copy(
            parts =
                parts.map { part ->
                    part.attachment?.let { attachment -> part.copy(attachment = transform(attachment)) } ?: part
                },
        )

    private fun progressInRange(from: Float, to: Float, written: Long, total: Long): Float {
        val fraction = if (total <= 0L) 0f else written.toFloat() / total.toFloat()
        return from + (to - from) * fraction.coerceIn(0f, 1f)
    }

    override suspend fun downloadAndCacheAttachment(
        roomId: String,
        attachment: MessageAttachment,
        forceRefresh: Boolean,
    ): MessageAttachment {
        val isThumbnail = attachment.key == attachment.thumbnailKey ||
            Regex("^messages/[^/]+/thumbnails_").containsMatchIn(attachment.key)
        if (isThumbnail) check(attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()) {
            "当前模式不支持明文缩略图"
        }
        val cache = attachmentFileCache ?: return attachment
        RedCodeChatTrace.append(
            "attachment room=$roomId stage=start key=${attachment.key} expected=${attachment.size} force=$forceRefresh",
        )
        return try {
            val cached =
                if (forceRefresh) {
                    null
                } else {
                    // 服务端 metadata 可能来自旧客户端；命中缓存时以文件自身存在性为准，
                    // 下载成功后才用实际字节数校验写入结果。
                    cache.get(key = attachment.key)?.let { entry ->
                        if (!isThumbnail || entry.size <= 1024 * 1024 && thumbnailValidator(File(entry.localPath).readBytes())) entry
                        else { cache.remove(attachment.key); null }
                    }
                }
            val resolved =
                cached ?: run {
                    RedCodeChatTrace.append("attachment room=$roomId stage=cache-miss key=${attachment.key}")
                    val downloadUrl =
                        fetchAttachmentDownloadUrl(roomId = roomId, key = attachment.key)
                            ?: error(AppText.string(R.string.g3_attach_download_unavailable))
                    RedCodeChatTrace.append(
                        "attachment room=$roomId stage=download-url key=${attachment.key} endpoint=${RedCodeChatTrace.endpoint(downloadUrl)}",
                    )
                    val downloaded = remoteDataSource.downloadAttachmentBytes(downloadUrl)
                    if (isThumbnail && !thumbnailValidator(downloaded)) {
                        cache.remove(attachment.key)
                        error(AppText.string(R.string.g3_thumbnail_invalid_redownload))
                    }
                    RedCodeChatTrace.append(
                        "attachment room=$roomId stage=downloaded key=${attachment.key} bytes=${downloaded.size}",
                    )
                    val messageId =
                        messageState.value[roomId].orEmpty()
                            .firstOrNull { message -> message.parts.any { it.attachment?.key == attachment.key } }
                            ?.id
                    val bytes =
                        messageId?.let { attachmentRouter.decryptDownload(roomId, it, attachment.key, downloaded) }
                            ?: downloaded
                    RedCodeChatTrace.append(
                        "attachment room=$roomId stage=decrypted key=${attachment.key} message=${messageId ?: "none"} bytes=${bytes.size}",
                    )
                    cache.put(key = attachment.key, bytes = bytes, expectedSize = bytes.size.toLong()).also {
                        RedCodeChatTrace.append(
                            "attachment room=$roomId stage=cache-put key=${attachment.key} bytes=${it.size}",
                        )
                    }
                }
            updateAttachmentLocalPath(roomId = roomId, key = attachment.key, localPath = resolved.localPath)
            RedCodeChatTrace.append(
                "attachment room=$roomId stage=room-path-updated key=${attachment.key} path=${resolved.localPath}",
            )
            attachment.copy(
                localPath = if (attachment.key == resolved.key) resolved.localPath else attachment.localPath,
                thumbnailLocalPath =
                    if (attachment.thumbnailKey == resolved.key) resolved.localPath else attachment.thumbnailLocalPath,
            )
        } catch (error: Throwable) {
            RedCodeChatTrace.append(
                "attachment room=$roomId stage=failed key=${attachment.key} error=${error.javaClass.simpleName}:${error.message}",
            )
            throw error
        }
    }

    override suspend fun resendMessage(messageId: String): ChatMessage? {
        val failed =
            messageState.value.values
                .flatten()
                .firstOrNull { it.id == messageId && it.status == MessageStatus.Failed }
                ?: return null
        val active = session.value ?: error(AppText.string(R.string.g3_login_first))
        check(failed.senderId == active.user.id) { AppText.string(R.string.g3_resend_account_mismatch) }
        val retryToken = active.tokens.accessToken.takeIf { it.isNotBlank() } ?: error(AppText.string(R.string.g3_login_first))
        ensureRecoveryAccount(failed.senderId)
        failed.parts
            .firstOrNull { part ->
                part.type != MessagePartType.Text &&
                    part.attachment?.key?.startsWith("local/") == true &&
                    part.attachment.localPath?.isNotBlank() == true
            }
            ?.let { part -> return resendAttachmentUpload(failed, part) }
        val pending = failed.copy(status = MessageStatus.Pending, createdAt = Instant.now())
        upsertLocalMessage(pending)
        return sendPending(pending, quotedMessageId = failed.quotedMessage?.id, retry = true, requestAccountId = failed.senderId, requestToken = retryToken)
    }

    private suspend fun resendAttachmentUpload(failed: ChatMessage, part: MessagePart): ChatMessage? {
        requireToken()
        val attachment = part.attachment ?: return null
        check(attachment.uploadProtection != null) { AppText.string(R.string.g3_retry_attach_protection_unknown) }
        val localPath = attachment.localPath?.takeIf { it.isNotBlank() } ?: return null
        val localFile = File(localPath)
        if (!localFile.isFile || localFile.length() == 0L) return null
        val thumbnail =
            attachment.thumbnailLocalPath
                ?.takeIf { it.isNotBlank() }
                ?.let { path ->
                    val thumbnailFile = File(path)
                    if (!thumbnailFile.isFile || thumbnailFile.length() == 0L) {
                        null
                    } else {
                        VideoThumbnailPayload(
                            bytes = thumbnailFile.readBytes(),
                            fileName = "cover.jpg",
                            mime = "image/jpeg",
                            localPath = path,
                        )
                    }
                }
        ensureRecoveryAccount(failed.senderId)
        removeLocalMessage(failed.roomId, failed.id)
        return uploadAndSendAttachment(
            roomId = failed.roomId,
            senderId = failed.senderId,
            senderName = failed.senderName,
            file =
                AttachmentUploadPayload(
                    sourceFile = localFile,
                    fileName = attachment.name ?: localFile.name,
                    mime = attachment.mime,
                    size = localFile.length(),
                    width = attachment.width,
                    height = attachment.height,
                    durationMs = attachment.durationMs,
                    localPath = localPath,
                    videoThumbnail = thumbnail,
                    thumbnailKey = attachment.thumbnailKey,
                    expectedUploadEncrypted = when (attachment.uploadProtection) {
                        AttachmentUploadProtection.Encrypted -> true
                        AttachmentUploadProtection.Plaintext -> false
                        else -> null
                    },
                ),
            type = part.type,
            text = failed.visibleText().takeIf { it.isNotBlank() },
            quotedMessageId = failed.quotedMessage?.id,
        )
    }

    override suspend fun markRead(roomId: String) {
        val latest = ReadWatermark.reportTarget(messageState.value[roomId].orEmpty(), session.value?.user?.id) ?: return
        remoteDataSource.markMessagesRead(roomId = roomId, messageId = latest.id, token = requireToken())
        summaryState.value = summaryState.value.map { if (it.roomId == roomId) it.copy(unreadCount = 0) else it }
    }

    override suspend fun markReadUpTo(roomId: String, message: ChatMessage) {
        val userId = session.value?.user?.id
        if (message.roomId != roomId || !ReadWatermark.isReadable(message, userId)) return
        remoteDataSource.markMessagesRead(roomId = roomId, messageId = message.id, token = requireToken())
        val cached = messageState.value[roomId].orEmpty()
        summaryState.value =
            summaryState.value.map { summary ->
                if (summary.roomId != roomId) return@map summary
                summary.copy(
                    unreadCount = ReadWatermark.remainingUnreadAfter(cached, message, userId, summary.unreadCount),
                    markedUnread = false,
                )
            }
    }

    override suspend fun setChatPinned(roomId: String, pinned: Boolean) {
        remoteDataSource.pinRoom(roomId = roomId, pinned = pinned, token = requireToken())
        updateSummary(roomId) { it.copy(isPinned = pinned) }
    }

    override suspend fun setChatMuted(roomId: String, muted: Boolean) {
        remoteDataSource.updateNotificationSettings(roomId = roomId, notificationSettings = if (muted) 2 else 0, token = requireToken())
        updateSummary(roomId) { it.copy(isMuted = muted, mutedUntil = null) }
    }

    override suspend fun muteChat(roomId: String, durationSeconds: Long?) {
        val mutedUntil = remoteDataSource.muteRoom(roomId = roomId, muteDurationSeconds = durationSeconds, token = requireToken())
        updateSummary(roomId) { it.copy(isMuted = true, notificationMode = ChatNotificationMode.Muted, mutedUntil = mutedUntil) }
    }

    override suspend fun setNotificationMode(roomId: String, mode: ChatNotificationMode) {
        remoteDataSource.updateNotificationSettings(roomId = roomId, notificationSettings = mode.wireValue, token = requireToken())
        updateSummary(roomId) {
            it.copy(
                notificationMode = mode,
                isMuted = mode == ChatNotificationMode.Muted,
            )
        }
    }

    override suspend fun deleteMessage(roomId: String, messageId: String): ChatMessage {
        val deleted =
            remoteDataSource
                .deleteMessage(roomId = roomId, messageId = messageId, token = requireToken())
                .toDomain()
        upsertLocalMessage(deleted)
        refreshChats()
        return deleted
    }

    override suspend fun recallMessageAsManager(roomId: String, messageId: String): ChatMessage {
        val deleted =
            remoteDataSource
                .deleteMessage(roomId = roomId, messageId = messageId, token = requireToken())
                .toDomain()
                .copy(recalledByAdmin = true)
        upsertLocalMessage(deleted)
        refreshChats()
        return deleted
    }

    override suspend fun editMessage(roomId: String, messageId: String, content: String): ChatMessage =
        editMessage(roomId, messageId, content, originalText = null)

    override suspend fun editMessage(roomId: String, messageId: String, content: String, originalText: String?): ChatMessage {
        val normalized = content.trim()
        require(normalized.isNotBlank()) { AppText.string(R.string.g3_message_content_empty) }
        val cached = messageState.value[roomId].orEmpty().firstOrNull { it.id == messageId }
        val updated =
            remoteDataSource
                .editMessage(roomId = roomId, messageId = messageId, content = normalized, token = requireToken(), originalText = originalText)
                .let { incoming -> incomingResolver.resolve(incoming, E2eeMessageSource.History, cached) }
        upsertLocalMessage(updated)
        return updated
    }

    override suspend fun setMessagePinned(roomId: String, messageId: String, pinned: Boolean): ChatMessage? {
        val cached = messageState.value[roomId].orEmpty().firstOrNull { it.id == messageId }
        val updated =
            remoteDataSource
                .pinMessage(roomId = roomId, messageId = messageId, pinned = pinned, token = requireToken())
                ?.let { incoming -> incomingResolver.resolve(incoming, E2eeMessageSource.History, cached) }
        if (updated != null) {
            upsertLocalMessage(updated)
        } else {
            updateLocalMessage(roomId, messageId) {
                it.copy(isPinned = false, pinnedAt = null, pinnedBy = null)
            }
        }
        return updated ?: messageState.value[roomId].orEmpty().firstOrNull { it.id == messageId }
    }

    override suspend fun setReaction(
        roomId: String,
        messageId: String,
        reactionKey: String,
        selected: Boolean,
    ): List<MessageReactionSummary> {
        val reactions =
            if (selected) {
                remoteDataSource.addReaction(roomId = roomId, messageId = messageId, reactionKey = reactionKey, token = requireToken())
            } else {
                remoteDataSource.removeReaction(roomId = roomId, messageId = messageId, reactionKey = reactionKey, token = requireToken())
            }
        updateLocalMessage(roomId, messageId) { it.copy(reactions = reactions) }
        return reactions
    }

    override suspend fun setChatArchived(roomId: String, archived: Boolean) {
        val token = requireToken()
        if (archived) {
            remoteDataSource.archiveChat(roomId = roomId, token = token)
            messageState.value = messageState.value - roomId
            summaryState.value = summaryState.value.filterNot { it.roomId == roomId }
        } else {
            remoteDataSource.restoreChat(roomId = roomId, token = token)
            refreshChats()
        }
    }

    override suspend fun clearMessages(roomId: String): Long {
        val deletedCount = remoteDataSource.clearMessages(roomId = roomId, token = requireToken())
        messageState.value = messageState.value + (roomId to emptyList())
        refreshChats()
        return deletedCount
    }

    override suspend fun forwardMessage(targetRoomId: String, originalMessageId: String): ChatMessage {
        val incoming =
            remoteDataSource.forwardMessage(
                targetRoomId = targetRoomId,
                originalMessageId = originalMessageId,
                token = requireToken(),
            )
        val cached = messageState.value[targetRoomId].orEmpty().firstOrNull { it.id == incoming.id }
        val forwarded = incomingResolver.resolve(incoming, E2eeMessageSource.History, cached)
        upsertLocalMessage(forwarded)
        refreshChats()
        return forwarded
    }

    override suspend fun fetchMessageReads(roomId: String, messageId: String): List<MessageReadInfo> =
        remoteDataSource.fetchMessageReads(roomId = roomId, messageId = messageId, token = requireToken())

    override suspend fun fetchMessageReadList(roomId: String, messageId: String): com.redcode.im.androidapp.core.model.MessageReadList =
        remoteDataSource.fetchMessageReadList(roomId = roomId, messageId = messageId, token = requireToken())

    override suspend fun favoriteMessage(roomId: String, messageId: String, favorite: Boolean) {
        remoteDataSource.favoriteMessage(roomId = roomId, messageId = messageId, favorite = favorite, token = requireToken())
    }

    override suspend fun fetchFavorites(limit: Int, offset: Int): List<FavoriteMessage> =
        remoteDataSource.fetchFavorites(limit = limit, offset = offset, token = requireToken())

    override suspend fun searchMessagesGlobal(query: String, roomId: String?, limit: Int): List<GlobalMessageSearchResult> {
        val normalized = query.trim()
        if (normalized.isBlank()) return emptyList()
        return remoteDataSource.searchMessagesGlobal(
            query = normalized,
            roomId = roomId,
            limit = limit.coerceIn(1, 100),
            offset = 0,
            token = requireToken(),
        )
    }

    override suspend fun searchSuggestions(prefix: String): List<String> {
        val normalized = prefix.trim()
        if (normalized.length < 2) return emptyList()
        return remoteDataSource.searchSuggestions(prefix = normalized, token = requireToken())
    }

    override suspend fun fetchTrendingKeywords(): List<TrendingKeyword> =
        remoteDataSource.fetchTrendingKeywords(token = requireToken())

    override suspend fun clearLocalState() {
        summaryState.value = emptyList()
        messageState.value = emptyMap()
    }

    private suspend fun sendPending(
        pending: ChatMessage,
        quotedMessageId: String?,
        retry: Boolean,
        attachmentParts: List<E2eeAttachmentPart> = emptyList(),
        requestAccountId: String? = null,
        requestToken: String? = null,
    ): ChatMessage {
        // 016 P4：键由待发消息 ID 确定性得出，自动重试与手动重发复用同一个。
        val idempotencyKey = MessageSendIdempotency.keyFor(pending.id)
        val checkRequest: suspend () -> Unit = {
            kotlinx.coroutines.currentCoroutineContext().ensureActive()
            requestAccountId?.let { ensureRecoveryAccount(it) }
        }
        return runCatching {
            requestAccountId?.let { ensureRecoveryAccount(it) }
            val linkPreviewPart = pending.linkPreviewSendPart()
            if (pending.parts.isEmpty() || linkPreviewPart != null) {
                val peerUserId = summaryState.value.firstOrNull { it.roomId == pending.roomId }?.friendUserId
                val encryptedId = outgoingRouter.send(pending.roomId, peerUserId, pending.text, retry, quotedMessageId)
                requestAccountId?.let { ensureRecoveryAccount(it) }
                if (encryptedId != null) {
                    // E2EE 会话不带链接预览（服务端看不到明文）。
                    pending.copy(id = encryptedId, status = MessageStatus.Sent, parts = emptyList()).also {
                        incomingResolver.rememberResolved(it, requestAccountId)
                    }
                } else if (linkPreviewPart != null) {
                    sendRetryPolicy.run(beforeAttempt = checkRequest) {
                        remoteDataSource.sendRichMessage(
                            roomId = pending.roomId,
                            content = null,
                            parts = listOf(linkPreviewPart),
                            token = requestToken ?: requireToken(),
                            quotedMessageId = quotedMessageId,
                            idempotencyKey = idempotencyKey,
                            originalText = pending.originalText,
                        )
                    }.toDomain()
                } else {
                    sendRetryPolicy.run(beforeAttempt = checkRequest) {
                        remoteDataSource.sendTextMessage(
                            roomId = pending.roomId,
                            content = pending.text,
                            token = requestToken ?: requireToken(),
                            quotedMessageId = quotedMessageId,
                            idempotencyKey = idempotencyKey,
                            originalText = pending.originalText,
                        )
                    }.toDomain()
                }
            } else {
                val peerUserId = summaryState.value.firstOrNull { it.roomId == pending.roomId }?.friendUserId
                val pendingContent =
                    pending.parts.firstOrNull { it.type == MessagePartType.Text }?.text
                        ?: pending.text.takeIf { it.isNotBlank() }
                val encryptedId =
                    attachmentRouter.send(
                        pending.roomId,
                        peerUserId,
                        attachmentParts,
                        pendingContent,
                        retry,
                        quotedMessageId,
                        pending.parts.filter { it.type != MessagePartType.Text }.map { it.attachment?.key.orEmpty() },
                    )
                requestAccountId?.let { ensureRecoveryAccount(it) }
                if (attachmentParts.isNotEmpty() && encryptedId == null) {
                    throw IllegalStateException("E2EE 附件发送期间 runtime 已变化")
                }
                if (retry && encryptedId == null && pending.parts.any { it.type != MessagePartType.Text && it.attachment?.uploadProtection != AttachmentUploadProtection.Plaintext }) {
                    throw IllegalStateException("无法确认待重试附件为明文，不能发送普通附件引用")
                }
                if (encryptedId != null) {
                    pending.copy(id = encryptedId, status = MessageStatus.Sent).also {
                        incomingResolver.rememberResolved(it, requestAccountId)
                    }
                } else {
                    val sendParts = pending.parts.filterNot { it.type == MessagePartType.Text }.let { parts ->
                        if (parts.none { it.attachment?.thumbnailKey != null } ||
                            attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()) parts
                        else parts.map { part -> part.copy(attachment = part.attachment?.copy(thumbnailKey = null)) }
                    }
                    sendRetryPolicy.run(beforeAttempt = checkRequest) {
                        remoteDataSource.sendRichMessage(
                            roomId = pending.roomId,
                            content = pendingContent,
                            parts = sendParts,
                            token = requestToken ?: requireToken(),
                            quotedMessageId = quotedMessageId,
                            idempotencyKey = idempotencyKey,
                            originalText = pending.originalText,
                        )
                    }.toDomain()
                }
            }
                .withAttachmentLocalPathsFrom(pending)
                .let { sent -> if (sent.originalText == null && pending.originalText != null && !sent.isDeleted) sent.copy(originalText = pending.originalText) else sent }
        }.fold(
            onSuccess = { sent ->
                requestAccountId?.let { ensureRecoveryAccount(it) }
                removeLocalMessage(pending.roomId, pending.id)
                upsertLocalMessage(sent)
                refreshChats()
                sent
            },
            onFailure = { error ->
                if (requestAccountId == null || session.value?.user?.id == requestAccountId) {
                    upsertLocalMessage(pending.copy(status = MessageStatus.Failed))
                }
                throw error
            },
        )
    }

    private fun List<MessagePart>.normalizedForSend(text: String): List<MessagePart> {
        val normalized = mutableListOf<MessagePart>()
        if (text.isNotBlank()) {
            normalized += MessagePart(position = 0, type = MessagePartType.Text, text = text)
        }
        filter { it.type != MessagePartType.Text && it.attachment?.key?.isNotBlank() == true }
            .forEach { part ->
                normalized += part.copy(position = normalized.size)
            }
        return normalized
    }

    private fun AttachmentUploadPayload.toMessagePart(type: MessagePartType, key: String, localPath: String? = null): MessagePart =
        MessagePart(
            position = 0,
            type = type,
            attachment =
                MessageAttachment(
                    key = key,
                    name = fileName,
                    mime = mime,
                    size = size,
                    width = width,
                    height = height,
                    durationMs = durationMs,
                    thumbnailKey = thumbnailKey,
                    localPath = localPath,
                    thumbnailLocalPath = videoThumbnail?.localPath,
                ),
        )

    private fun upsertLocalMessage(message: ChatMessage) {
        val nextMessages =
            (
                messageState.value[message.roomId].orEmpty().filterNot { it.id == message.id } +
                    message
            ).sortedWith(compareBy<ChatMessage> { it.createdAt }.thenBy { it.id })
        messageState.value = messageState.value + (message.roomId to nextMessages)
    }

    private fun removeLocalMessage(roomId: String, messageId: String) {
        messageState.value =
            messageState.value +
            (roomId to messageState.value[roomId].orEmpty().filterNot { it.id == messageId })
    }

    private fun updateLocalMessage(roomId: String, messageId: String, transform: (ChatMessage) -> ChatMessage) {
        messageState.value =
            messageState.value +
            (roomId to messageState.value[roomId].orEmpty().map { if (it.id == messageId) transform(it) else it })
    }

    private fun updateAttachmentLocalPath(roomId: String, key: String, localPath: String) {
        messageState.value =
            messageState.value +
            (
                roomId to messageState.value[roomId].orEmpty().map { message ->
                    if (message.parts.any { it.attachment?.key == key }) {
                        message.withAttachmentLocalPath(key = key, localPath = localPath)
                    } else {
                        message
                    }
                }
            )
    }

    private fun updateSummary(roomId: String, transform: (ChatSummary) -> ChatSummary) {
        summaryState.value =
            summaryState.value
                .map { if (it.roomId == roomId) transform(it) else it }
                .sortedWith(compareByDescending<ChatSummary> { it.isPinned }.thenByDescending { it.updatedAt })
    }

    private fun requireToken(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw IllegalStateException(AppText.string(R.string.g3_login_first))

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
}

/** 带链接预览 token 的待发文字部件（011 FR-022）。 */
internal fun linkPreviewTextPart(text: String, token: String, draft: MessageLinkPreview?): MessagePart =
    MessagePart(position = 0, type = MessagePartType.Text, text = text, linkPreview = draft, linkPreviewToken = token)

/** 待发消息是否走“文字 + 链接预览 token”路径：只有一个带 token 的 text 部件。 */
internal fun ChatMessage.linkPreviewSendPart(): MessagePart? =
    parts.singleOrNull()?.takeIf { it.type == MessagePartType.Text && !it.linkPreviewToken.isNullOrBlank() && !it.text.isNullOrBlank() }
