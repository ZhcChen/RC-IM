package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatMessageQuote
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.FavoriteMessage
import com.redcode.im.androidapp.core.model.GlobalMessageSearchResult
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessageCompatibility
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.MessageReadList
import com.redcode.im.androidapp.core.model.memberFallbackDisplayName
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartExtras
import com.redcode.im.androidapp.core.model.STICKER_CONTENT_PLACEHOLDER
import com.redcode.im.androidapp.core.model.MessageSystemEvent
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageReactionSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.MessageSearchSuggestion
import com.redcode.im.androidapp.core.model.TrendingKeyword
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import java.time.OffsetDateTime
import kotlinx.serialization.ExperimentalSerializationApi
import kotlinx.serialization.KSerializer
import kotlinx.serialization.KeepGeneratedSerializer
import kotlinx.serialization.MissingFieldException
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.Transient
import kotlinx.serialization.descriptors.SerialDescriptor
import kotlinx.serialization.encoding.Decoder
import kotlinx.serialization.encoding.Encoder
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonDecoder
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.longOrNull
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull

private val API_UUID_PATTERN =
    Regex("[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}")

internal fun String.isApiUuid(): Boolean = API_UUID_PATTERN.matches(this)

@Serializable
data class BackendChatSummary(
    @SerialName("room_id")
    val roomId: String,
    val name: String? = null,
    @SerialName("room_type")
    val roomType: String? = null,
    @SerialName("avatar_url")
    val avatarUrl: String? = null,
    @SerialName("avatar_object_key")
    val avatarObjectKey: String? = null,
    @SerialName("room_avatar_object_key")
    val roomAvatarObjectKey: String? = null,
    @SerialName("unread_count")
    val unreadCount: Int = 0,
    @SerialName("is_pinned")
    val isPinned: Boolean = false,
    @SerialName("is_muted")
    val isMuted: Boolean = false,
    @SerialName("notification_settings")
    val notificationSettings: Int = 0,
    @SerialName("last_message")
    val lastMessage: BackendChatMessagePreview? = null,
    @SerialName("friend_nickname")
    val friendNickname: String? = null,
    @SerialName("friend_username")
    val friendUsername: String? = null,
    @SerialName("friend_remark")
    val friendRemark: String? = null,
    @SerialName("friend_user_id")
    val friendUserId: String? = null,
    @SerialName("friend_avatar_object_key")
    val friendAvatarObjectKey: String? = null,
    /** 011 FR-028：v4 服务端新增；v3 服务端不返回，按 false。 */
    @SerialName("marked_unread")
    val markedUnread: Boolean = false,
    /** 019 FR-015：私聊对方已注销。 */
    @SerialName("peer_deleted")
    val peerDeleted: Boolean = false,
    /** 019 FR-020：定时静音到期（仅定时静音且未到期时出现）。 */
    @SerialName("muted_until")
    val mutedUntil: String? = null,
    /** 019 FR-030：按会话自动翻译（0 跟随账号、1 开、2 关）与对方语言。 */
    @SerialName("translate_mode")
    val translateMode: Int = 0,
    @SerialName("translate_peer_lang")
    val translatePeerLang: String? = null,
    /** 019 T043/T045：本人可见起点（清空 / 删除聊天写入）；离线对账时截断本地历史。旧服务端不返回。 */
    @SerialName("history_cleared_at")
    val historyClearedAt: String? = null,
    /** 019 T043/T045：本人删除聊天的时间；晚于本地最新消息时清空本地会话缓存。旧服务端不返回。 */
    @SerialName("chat_deleted_at")
    val chatDeletedAt: String? = null,
    /** 最近活动时间（`COALESCE(last_message.created_at, room.updated_at, room.created_at)`）；无消息空群排序兜底。 */
    @SerialName("last_activity_at")
    val lastActivityAt: String? = null,
    /** 017：房间当前最大消息序号（含本人不可见的行）；只用于判断本地是否落后，旧服务端不返回。 */
    @SerialName("latest_seq")
    val latestSeq: Long? = null,
    /** 024 FR-003：未读 @ 本人的消息数与最早一条的 id；旧服务端不返回（按 0 / null）。 */
    @SerialName("unread_mention_count")
    val unreadMentionCount: Int? = null,
    @SerialName("first_unread_mention_message_id")
    val firstUnreadMentionMessageId: String? = null,
) {
    /**
     * 019 T045：本地历史应截断到的时间（`history_cleared_at` 与 `chat_deleted_at` 取较晚者）；都没有时为 null。
     * 删除聊天时两者同时写入，所以按它截断即“`chat_deleted_at` 晚于本地最新消息时清空本地会话缓存”。
     */
    val localHistoryCutoff: Instant?
        get() = listOfNotNull(parseNullableInstant(historyClearedAt), parseNullableInstant(chatDeletedAt)).maxOrNull()

    fun toDomain(): ChatSummary {
        val type = roomType.toRoomType()
        val title =
            if (type == ChatRoomType.Direct) {
                firstNotBlank(friendRemark, friendNickname, friendUsername, name, AppText.string(R.string.g3_private_chat))
            } else {
                firstNotBlank(name, AppText.string(R.string.g3_group_chat_default))
            }
        return ChatSummary(
            roomId = roomId,
            // 019 FR-015：私聊对方已注销显示“昵称（已注销）”（备注优先）。
            title = if (type == ChatRoomType.Direct && peerDeleted) AppText.string(R.string.v4_019c_name_account_deleted, title) else title,
            roomType = type,
            // 011 T032：贴纸正文与普通图片同为 `[图片]`，v4 服务端用 `is_sticker` 标明；本地映射为贴纸占位以显示“贴纸”。
            lastMessagePreview =
                if (lastMessage?.isSticker == true) {
                    STICKER_CONTENT_PLACEHOLDER
                } else {
                    MessageCompatibility.displayText(lastMessage?.content, lastMessage?.messageType).orEmpty()
                },
            avatarUrl = avatarUrl,
            avatarObjectKey =
                if (type == ChatRoomType.Direct) {
                    firstNotBlankNullable(friendAvatarObjectKey, avatarObjectKey, roomAvatarObjectKey)
                } else {
                    firstNotBlankNullable(roomAvatarObjectKey, avatarObjectKey, friendAvatarObjectKey)
                },
            friendUserId = friendUserId?.takeIf { it.isNotBlank() },
            unreadCount = unreadCount,
            isPinned = isPinned,
            notificationMode = ChatNotificationMode.fromWire(notificationSettings),
            isMuted = isMuted || ChatNotificationMode.fromWire(notificationSettings) == ChatNotificationMode.Muted,
            updatedAt = parseNullableInstant(lastMessage?.createdAt) ?: parseInstant(lastActivityAt),
            markedUnread = markedUnread,
            lastMessageId = lastMessage?.id?.takeIf { it.isNotBlank() },
            lastMessageSenderId = lastMessage?.senderId?.takeIf { it.isNotBlank() },
            // 「群成员资料仅群主/管理员可见」开启时昵称为空不回落账号（见 memberFallbackDisplayName）。
            lastMessageSenderName =
                lastMessage?.senderId?.takeIf { it.isNotBlank() }?.let { senderId ->
                    memberFallbackDisplayName(lastMessage.senderNickname, lastMessage.senderUsername, senderId)
                },
            lastMessageType = lastMessage?.messageType?.takeIf { it.isNotBlank() },
            peerDeleted = type == ChatRoomType.Direct && peerDeleted,
            mutedUntil = parseNullableInstant(mutedUntil),
            translateMode = translateMode.takeIf { it in 0..2 } ?: 0,
            translatePeerLang = translatePeerLang?.trim()?.takeIf { it.isNotEmpty() },
            unreadMentionCount = (unreadMentionCount ?: 0).coerceAtLeast(0),
            firstUnreadMentionMessageId = firstUnreadMentionMessageId?.takeIf { it.isNotBlank() && (unreadMentionCount ?: 0) > 0 },
        )
    }
}

@Serializable
data class BackendUnreadCount(
    @SerialName("room_id")
    val roomId: String,
    @SerialName("unread_count")
    val unreadCount: Int = 0,
    @SerialName("last_read_message_id")
    val lastReadMessageId: String? = null,
    @SerialName("last_read_at")
    val lastReadAt: String? = null,
) {
    /** 015 FR-020：本人水位时间（RFC 3339，可能带 `+00:00`）；缺失或无法解析为 null。 */
    val lastReadInstant: Instant?
        get() = parseNullableInstant(lastReadAt)
}

@Serializable
data class BackendChatMessagePreview(
    val id: String,
    val content: String = "",
    @SerialName("message_type")
    val messageType: String? = null,
    @SerialName("created_at")
    val createdAt: String? = null,
    @SerialName("sender_id")
    val senderId: String? = null,
    @SerialName("sender_username")
    val senderUsername: String? = null,
    @SerialName("sender_nickname")
    val senderNickname: String? = null,
    /** 011 FR-020：v4 服务端只在贴纸消息上返回 true；v3 服务端没有该字段。 */
    @SerialName("is_sticker")
    val isSticker: Boolean = false,
)

@OptIn(ExperimentalSerializationApi::class)
@KeepGeneratedSerializer
@Serializable(with = BackendChatMessageSerializer::class)
data class BackendChatMessage(
    val id: String,
    @SerialName("room_id")
    val roomId: String,
    @SerialName("sender_id")
    val senderId: String,
    @SerialName("sender_username")
    val senderUsername: String? = null,
    @SerialName("sender_nickname")
    val senderNickname: String? = null,
    val content: String = "",
    @SerialName("encrypted_content")
    val encryptedContent: String? = null,
    @SerialName("encryption_metadata")
    val encryptionMetadata: ChatEncryptionMetadata? = null,
    @SerialName("message_type")
    val messageType: String? = null,
    val status: String? = null,
    @SerialName("created_at")
    val createdAt: String? = null,
    @SerialName("is_deleted")
    val isDeleted: Boolean = false,
    @SerialName("is_pinned")
    val isPinned: Boolean = false,
    @SerialName("pinned_at")
    val pinnedAt: String? = null,
    @SerialName("pinned_by")
    val pinnedBy: String? = null,
    @SerialName("is_edited")
    val isEdited: Boolean = false,
    @SerialName("edited_at")
    val editedAt: String? = null,
    @SerialName("quoted_message")
    val quotedMessage: BackendQuotedMessage? = null,
    val parts: List<BackendMessagePart> = emptyList(),
    /** 019 FR-004：删除原因（1 撤回、2 管理员撤回、3 清空、4 为对方删除…）；未删除或旧服务端为 null。 */
    @SerialName("deleted_reason")
    val deletedReason: Int? = null,
    /** 019 FR-015：发送者已注销（未注销时省略）。 */
    @SerialName("sender_account_deleted")
    val senderAccountDeleted: Boolean = false,
    /** 017：房间内单调序号（relay_only 与旧服务端省略）。 */
    @SerialName("room_seq")
    val roomSeq: Long? = null,
    /** 发送前翻译的发送人原文：服务端只对发送人本人返回（WS 帧不带）；其余人 / 旧服务端为 null。 */
    @SerialName("original_text")
    val originalText: String? = null,
    /** 024 FR-002：被 @ 的成员 id 与是否 @所有人；旧服务端 / null 一律按“没有 @”。 */
    @SerialName("mentioned_user_ids")
    val mentionedUserIds: List<String>? = null,
    @SerialName("mention_all")
    val mentionAll: Boolean? = null,
    /** 服务端原始 JSON（FR-051），由 [BackendChatMessageSerializer] 解码时填入，不参与编码。 */
    @Transient
    val rawJson: String? = null,
) {
    fun toDomain(): ChatMessage {
        // 019：已删除消息的原文只在服务端按权益返回时保留；管理员撤回一律不保留。原始 JSON 不落库，避免原文留在本地。
        val adminRecall = isDeleted && deletedReason == com.redcode.im.androidapp.core.model.MessageDeletedReason.ADMIN_RECALL
        val retained = isDeleted && !adminRecall
        return ChatMessage(
            id = id,
            roomId = roomId,
            senderId = senderId,
            senderName = memberFallbackDisplayName(senderNickname, senderUsername, senderId),
            text = if (isDeleted) AppText.string(R.string.message_deleted) else content,
            status = status.toMessageStatus(),
            createdAt = parseInstant(createdAt),
            isDeleted = isDeleted,
            isPinned = isPinned,
            pinnedAt = parseNullableInstant(pinnedAt),
            pinnedBy = pinnedBy?.takeIf { it.isNotBlank() },
            isEdited = isEdited,
            editedAt = parseNullableInstant(editedAt),
            quotedMessage = quotedMessage?.toDomainOrNull(),
            parts = if (!isDeleted || retained) parts.map { it.toDomain() } else emptyList(),
            messageType = messageType,
            rawJson = if (isDeleted) null else rawJson,
            readByOthers = status.isReadByOthersStatus(),
            recalledByAdmin = adminRecall,
            deletedReason = deletedReason?.takeIf { isDeleted && it > 0 },
            retainedText = content.takeIf { retained && it.isNotBlank() },
            senderAccountDeleted = senderAccountDeleted,
            roomSeq = roomSeq?.takeIf { it > 0 },
            originalText = originalText?.takeIf { !isDeleted && it.isNotBlank() },
            mentionedUserIds = if (isDeleted) emptyList() else mentionedUserIds.orEmpty().filter { it.isNotBlank() }.distinct(),
            mentionAll = !isDeleted && mentionAll == true,
        )
    }
}

/**
 * 解码时保留原始 JSON（FR-051）；字段解析仍交给插件生成的序列化器。
 * 编码只输出已知字段，[BackendChatMessage.rawJson] 不回写。
 */
@OptIn(ExperimentalSerializationApi::class)
object BackendChatMessageSerializer : KSerializer<BackendChatMessage> {
    private val generated: KSerializer<BackendChatMessage> = BackendChatMessage.generatedSerializer()

    override val descriptor: SerialDescriptor = generated.descriptor

    override fun deserialize(decoder: Decoder): BackendChatMessage {
        val jsonDecoder = decoder as? JsonDecoder ?: return generated.deserialize(decoder)
        val element = jsonDecoder.decodeJsonElement()
        return jsonDecoder.json.decodeFromJsonElement(generated, element).copy(rawJson = element.toString())
    }

    override fun serialize(encoder: Encoder, value: BackendChatMessage) = generated.serialize(encoder, value)
}

/**
 * FR-050 单条容错：逐条解码消息数组，无法解析（缺 `id`/`room_id`/`sender_id` 等必填字段、类型错误）
 * 的那一条跳过并记日志，其余照常返回。日志只含来源、序号、消息 id 与错误类别，不含消息正文。
 */
fun decodeBackendMessagesLeniently(
    json: Json,
    elements: JsonArray,
    source: String,
    log: (String) -> Unit = {},
): List<BackendChatMessage> =
    elements.mapIndexedNotNull { index, element ->
        decodeBackendMessageOrNull(json, element, source, index, log)
    }

/** [decodeBackendMessagesLeniently] 的带丢弃信息版本（017 sync 用）：丢弃的条数与最小序号。 */
data class LenientDecodeResult(val messages: List<BackendChatMessage>, val droppedCount: Int, val droppedMinSeq: Long?)

fun decodeBackendMessagesWithDrops(
    json: Json,
    elements: JsonArray,
    source: String,
    log: (String) -> Unit = {},
): LenientDecodeResult {
    val messages = ArrayList<BackendChatMessage>(elements.size)
    var dropped = 0
    var minSeq: Long? = null
    var unknownSeq = false
    elements.forEachIndexed { index, element ->
        val decoded = decodeBackendMessageOrNull(json, element, source, index, log)
        if (decoded != null) {
            messages += decoded
        } else {
            dropped++
            val seq = ((element as? JsonObject)?.get("room_seq") as? JsonPrimitive)?.longOrNull?.takeIf { it > 0 }
            if (seq == null) unknownSeq = true else minSeq = minOf(minSeq ?: seq, seq)
        }
    }
    return LenientDecodeResult(messages, dropped, if (unknownSeq) null else minSeq)
}

fun decodeBackendMessageOrNull(
    json: Json,
    element: JsonElement,
    source: String,
    index: Int = 0,
    log: (String) -> Unit = {},
): BackendChatMessage? {
    val decoded =
        try {
            json.decodeFromJsonElement(BackendChatMessageSerializer, element)
        } catch (error: IllegalArgumentException) {
            // SerializationException 是 IllegalArgumentException 的子类。
            log("skip undecodable message source=$source index=$index id=${element.messageIdForLog()} reason=${error.reasonForLog()}")
            return null
        }
    if (decoded.id.isBlank() || decoded.roomId.isBlank() || decoded.senderId.isBlank()) {
        log("skip undecodable message source=$source index=$index id=${element.messageIdForLog()} reason=blank_required_field")
        return null
    }
    return decoded
}

private fun JsonElement.messageIdForLog(): String =
    ((this as? JsonObject)?.get("id") as? JsonPrimitive)?.contentOrNull?.take(64) ?: "-"

@OptIn(ExperimentalSerializationApi::class)
private fun Throwable.reasonForLog(): String =
    when (this) {
        is MissingFieldException -> "missing_fields=${missingFields.joinToString(",")}"
        else -> javaClass.simpleName
    }

@Serializable
data class ChatEncryptionMetadata(
    val protocol: String,
    val version: Int,
    val epoch: Long,
    @SerialName("sender_device_id")
    val senderDeviceId: String,
    @SerialName("content_type")
    val contentType: String,
    @SerialName("control_message_id")
    val controlMessageId: String? = null,
)

@Serializable
data class BackendMessageAttachment(
    /** 缺省给空串：坏附件只丢弃附件本身，不让整条消息无法解析。 */
    val key: String = "",
    val name: String? = null,
    val mime: String? = null,
    val size: Long? = null,
    val width: Int? = null,
    val height: Int? = null,
    @SerialName("duration_ms")
    val durationMs: Int? = null,
    @SerialName("thumbnail_key")
    val thumbnailKey: String? = null,
) {
    fun toDomain(): MessageAttachment =
        MessageAttachment(
            key = key,
            name = name,
            mime = mime,
            size = size,
            width = width,
            height = height,
            durationMs = durationMs,
            thumbnailKey = thumbnailKey,
        )
}

@Serializable
data class BackendMessagePart(
    val position: Int = 0,
    @SerialName("part_type")
    val partType: String? = null,
    val text: String? = null,
    val attachment: BackendMessageAttachment? = null,
    val extra: JsonObject? = null,
) {
    fun toDomain(): MessagePart =
        MessagePart(
            position = position,
            type = partType.toMessagePartType(),
            text = text,
            attachment = attachment?.takeIf { it.key.isNotBlank() }?.toDomain(),
            pollId = MessagePartExtras.pollId(extra),
            rawType = partType,
            sticker = MessagePartExtras.sticker(extra)?.takeIf { partType == "image" },
            linkPreview = MessagePartExtras.linkPreview(extra)?.takeIf { partType == "text" },
            systemEvent = MessageSystemEvent.fromExtra(extra),
        )
}

@Serializable
data class BackendQuotedMessage(
    /** 引用字段缺失只丢弃引用卡片，不让整条消息无法解析。 */
    val id: String = "",
    @SerialName("room_id")
    val roomId: String = "",
    @SerialName("sender_id")
    val senderId: String = "",
    @SerialName("sender_username")
    val senderUsername: String? = null,
    @SerialName("sender_nickname")
    val senderNickname: String? = null,
    val content: String? = null,
    @SerialName("created_at")
    val createdAt: String? = null,
    @SerialName("is_deleted")
    val isDeleted: Boolean = false,
    @SerialName("message_type")
    val messageType: String? = null,
    val parts: List<BackendMessagePart> = emptyList(),
) {
    fun toDomainOrNull(): ChatMessageQuote? = if (id.isBlank()) null else toDomain()

    fun toDomain(): ChatMessageQuote =
        ChatMessageQuote(
            id = id,
            roomId = roomId,
            senderId = senderId,
            senderName = memberFallbackDisplayName(senderNickname, senderUsername, senderId),
            text = if (isDeleted) AppText.string(R.string.message_deleted) else quotePreviewText(content, messageType, parts),
            createdAt = parseNullableInstant(createdAt),
            isDeleted = isDeleted,
        )
}

@Serializable
data class SendTextMessageRequest(
    val content: String,
    @SerialName("quoted_message_id")
    val quotedMessageId: String? = null,
    /** 发送前翻译：content 是译文，这里放发送人输入的原文；null 时不编码。 */
    @SerialName("original_text")
    val originalText: String? = null,
    /** 016 P4：明文发送幂等键（UUID），同一条待发消息的所有重试复用同一个；null 时不编码。 */
    @SerialName("idempotency_key")
    val idempotencyKey: String? = null,
)

@Serializable
data class EditMessageRequest(
    val content: String,
    /** 编辑已翻译的消息：带上新原文；不带则服务端清空。 */
    @SerialName("original_text")
    val originalText: String? = null,
)

@Serializable
data class SendRichMessageRequest(
    val content: String? = null,
    val parts: List<SendMessagePartRequest> = emptyList(),
    @SerialName("quoted_message_id")
    val quotedMessageId: String? = null,
    /** 发送前翻译：content（或 text 部件）是译文，这里放发送人输入的原文；null 时不编码。 */
    @SerialName("original_text")
    val originalText: String? = null,
    /** 016 P4：明文发送幂等键（UUID），同一条待发消息的所有重试复用同一个；null 时不编码。 */
    @SerialName("idempotency_key")
    val idempotencyKey: String? = null,
)

@Serializable
data class SendMessagePartRequest(
    val type: String,
    val text: String? = null,
    val key: String? = null,
    val name: String? = null,
    val mime: String? = null,
    val size: Long? = null,
    val width: Int? = null,
    val height: Int? = null,
    @SerialName("duration_ms")
    val durationMs: Int? = null,
    @SerialName("thumbnail_key")
    val thumbnailKey: String? = null,
    /** 011 FR-020：image 部件的 `{"sticker":{...}}`；旧服务端忽略。 */
    val extra: JsonObject? = null,
    /** 011 FR-022：text 部件的链接预览 token；旧服务端忽略。 */
    @SerialName("link_preview_token")
    val linkPreviewToken: String? = null,
)

@Serializable
data class MessageAttachmentSignatureRequest(
    val purpose: String? = null,
    @SerialName("part_type")
    val partType: String,
    val filename: String? = null,
    @SerialName("content_type")
    val contentType: String? = null,
    @SerialName("file_size")
    val fileSize: Long? = null,
    @SerialName("hash_value")
    val hashValue: String? = null,
    @SerialName("hash_alg")
    val hashAlg: Int? = null,
)

@Serializable
data class MessageAttachmentSignatureResponse(
    val success: Boolean,
    val message: String = "",
    val key: String? = null,
    val signature: DirectUploadSignature? = null,
)

@Serializable
data class DirectUploadSignature(
    val url: String,
    val method: String = "PUT",
    val headers: Map<String, String> = emptyMap(),
    val key: String? = null,
)

@Serializable
data class MessageAttachmentCommitRequest(
    val key: String,
    @SerialName("hash_value")
    val hashValue: String? = null,
    @SerialName("hash_alg")
    val hashAlg: Int? = null,
    @SerialName("file_size")
    val fileSize: Long? = null,
)

@Serializable
data class MessageAttachmentCommitResponse(
    val success: Boolean,
    val message: String = "",
)

@Serializable
data class MessageAttachmentDownloadResponse(
    val success: Boolean,
    val message: String = "",
    @SerialName("download_url")
    val downloadUrl: String? = null,
)

@Serializable
data class MarkMessageReadRequest(
    @SerialName("message_id")
    val messageId: String,
)

@Serializable
data class UpdateNotificationSettingsRequest(
    @SerialName("notification_settings")
    val notificationSettings: Int,
    /** 019 FR-020：定时静音时长（秒），仅 `notification_settings = 2`；不带表示永久静音（null 不序列化）。 */
    @SerialName("mute_duration_seconds")
    val muteDurationSeconds: Long? = null,
)

/** 019 FR-020：`POST /rooms/{room_id}/notification-settings` 响应（旧服务端只回 `{}`，字段均有默认）。 */
@Serializable
data class NotificationSettingsResponse(
    @SerialName("notification_settings")
    val notificationSettings: Int? = null,
    @SerialName("muted_until")
    val mutedUntil: String? = null,
) {
    fun mutedUntilInstant(): Instant? = parseNullableInstant(mutedUntil)
}

@Serializable
data class AddReactionRequest(
    @SerialName("reaction_key")
    val reactionKey: String,
)

@Serializable
data class SendMessageResponse(
    val message: BackendChatMessage,
)

@Serializable
data class PinMessageResponse(
    @SerialName("room_id")
    val roomId: String,
    @SerialName("is_pinned")
    val isPinned: Boolean,
    val message: BackendChatMessage? = null,
    @SerialName("pinned_at")
    val pinnedAt: String? = null,
    @SerialName("pinned_by")
    val pinnedBy: String? = null,
)

@Serializable
data class ReactionResponse(
    val success: Boolean,
    val message: String = "",
    val summaries: List<MessageReactionSummary> = emptyList(),
)

@Serializable
data class BackendMessageReadInfo(
    @SerialName("user_id")
    val userId: String,
    val username: String,
    val nickname: String? = null,
    @SerialName("avatar_url")
    val avatarUrl: String? = null,
    @SerialName("read_at")
    val readAt: String,
    /** 水位推出的近似已读时间（新服务端）；旧服务端没有该字段。 */
    @SerialName("read_at_approximate")
    val readAtApproximate: Boolean = false,
) {
    fun toDomain(): MessageReadInfo =
        MessageReadInfo(
            userId = userId,
            username = username,
            nickname = nickname,
            avatarUrl = avatarUrl,
            readAt = parseInstant(readAt),
            readAtApproximate = readAtApproximate,
        )
}

/**
 * 已读名单响应（`GET …/reads?meta=1`，见 docs/reference/api/messages.md 水位线章节）兼容两种形状：
 * - 对象：`{"readers": [...], "restricted": bool, "restricted_reason": "group_too_large" | "message_too_old" | null,
 *   "member_limit": 100, "expire_seconds": 604800}`；
 * - 旧服务端忽略 `meta` 仍返回数组 `[MessageReadInfo…]`，视为不受限。
 * 单条成员解析失败只跳过该条。
 */
internal fun parseMessageReadList(element: JsonElement): MessageReadList {
    val obj = element as? JsonObject
    val items = (element as? JsonArray) ?: (obj?.get("readers") as? JsonArray)
    val readers =
        items.orEmpty().mapNotNull { item ->
            runCatching { MESSAGE_READ_JSON.decodeFromJsonElement(BackendMessageReadInfo.serializer(), item).toDomain() }.getOrNull()
        }
    fun primitive(key: String) = obj?.get(key) as? JsonPrimitive
    return MessageReadList(
        readers = readers,
        restricted = primitive("restricted")?.booleanOrNull == true,
        restrictedReason = primitive("restricted_reason")?.takeIf { it.isString }?.content?.takeIf { it.isNotBlank() },
        memberLimit = primitive("member_limit")?.content?.toIntOrNull(),
        expireSeconds = primitive("expire_seconds")?.content?.toLongOrNull(),
    )
}

private val MESSAGE_READ_JSON = Json { ignoreUnknownKeys = true }

@Serializable
data class BackendFavoriteMessage(
    @SerialName("messageId")
    val messageId: String,
    @SerialName("roomId")
    val roomId: String,
    @SerialName("senderId")
    val senderId: String,
    val content: String = "",
    @SerialName("messageType")
    val messageType: String = "text",
    @SerialName("messageCreatedAt")
    val messageCreatedAt: String,
    @SerialName("favoritedAt")
    val favoritedAt: String,
) {
    fun toDomain(): FavoriteMessage =
        FavoriteMessage(
            messageId = messageId,
            roomId = roomId,
            senderId = senderId,
            content = MessageCompatibility.displayText(content, messageType, MessageCompatibility.favoriteExtraTypes).orEmpty(),
            messageType = messageType,
            messageCreatedAt = parseInstant(messageCreatedAt),
            favoritedAt = parseInstant(favoritedAt),
        )
}

@Serializable
data class ListFavoritesResponse(
    val items: List<BackendFavoriteMessage> = emptyList(),
    val total: Long = 0,
)

@Serializable
data class ForwardMessageRequest(
    @SerialName("original_message_id")
    val originalMessageId: String,
)

@Serializable
data class ClearRoomMessagesResponse(
    @SerialName("room_id")
    val roomId: String,
    @SerialName("deleted_count")
    val deletedCount: Long = 0,
)

@Serializable
data class BackendMessageSearchResult(
    val id: String,
    @SerialName("room_id")
    val roomId: String,
    @SerialName("room_name")
    val roomName: String,
    @SerialName("sender_id")
    val senderId: String,
    @SerialName("sender_name")
    val senderName: String,
    val content: String = "",
    @SerialName("message_type")
    val messageType: String = "text",
    val timestamp: String,
) {
    fun toDomain(): GlobalMessageSearchResult =
        GlobalMessageSearchResult(
            id = id,
            roomId = roomId,
            roomName = roomName,
            senderId = senderId,
            senderName = senderName,
            content = MessageCompatibility.displayText(content, messageType).orEmpty(),
            messageType = messageType,
            timestamp = parseInstant(timestamp),
        )
}

@Serializable
data class MessageSearchStats(
    @SerialName("total_results")
    val totalResults: Long = 0,
    @SerialName("search_time_ms")
    val searchTimeMs: Long = 0,
    val query: String = "",
)

@Serializable
data class MessageSearchResponse(
    val results: List<BackendMessageSearchResult> = emptyList(),
    val stats: MessageSearchStats = MessageSearchStats(),
    @SerialName("has_more")
    val hasMore: Boolean = false,
)

@Serializable
data class BackendTrendingKeyword(
    val keyword: String,
    val frequency: Long = 0,
) {
    fun toDomain(): TrendingKeyword =
        TrendingKeyword(keyword = keyword, frequency = frequency)
}

private fun String?.toRoomType(): ChatRoomType =
    when (this?.lowercase()) {
        "group", "public" -> ChatRoomType.Group
        "favorite" -> ChatRoomType.Favorite
        else -> ChatRoomType.Direct
    }

/** REST 己方消息 `status=read`：已被他人读到（服务端按水位线判断；他人消息不带 status）。 */
internal fun String?.isReadByOthersStatus(): Boolean = this?.trim()?.lowercase() == "read"

private fun String?.toMessageStatus(): MessageStatus =
    when (this?.lowercase()) {
        "sending" -> MessageStatus.Pending
        "failed" -> MessageStatus.Failed
        else -> MessageStatus.Sent
    }

fun MessagePartType.toWireName(): String =
    when (this) {
        MessagePartType.Text -> "text"
        MessagePartType.Image -> "image"
        MessagePartType.Video -> "video"
        MessagePartType.Audio -> "audio"
        MessagePartType.File -> "file"
    }

private fun String?.toMessagePartType(): MessagePartType =
    when (this?.lowercase()) {
        "image" -> MessagePartType.Image
        "video" -> MessagePartType.Video
        "audio", "voice" -> MessagePartType.Audio
        "file" -> MessagePartType.File
        else -> MessagePartType.Text
    }

/** 引用卡片文字：有文字显示文字；消息或部件类型未知且无文字时显示统一占位。 */
internal fun quotePreviewText(content: String?, messageType: String?, parts: List<BackendMessagePart>): String {
    // 引用贴纸：正文是 `[图片]`（或早期的 `[Sticker]`），按部件 `extra.sticker` 显示为贴纸。
    if (parts.any { it.partType == "image" && MessagePartExtras.sticker(it.extra) != null }) return STICKER_CONTENT_PLACEHOLDER
    if (!content.isNullOrBlank()) return content
    val unknown = !MessageCompatibility.isKnownMessageType(messageType) || parts.any { !MessageCompatibility.isKnownPartType(it.partType) }
    if (!unknown) return content.orEmpty()
    return parts.mapNotNull { it.text?.takeIf(String::isNotBlank) }.joinToString("\n").ifBlank { MessageCompatibility.unsupportedText() }
}

private fun parseInstant(value: String?): Instant =
    value
        ?.takeIf { it.isNotBlank() }
        ?.let { raw ->
            // Android 运行时 Instant.parse 对 RFC3339 "+00:00" 可能失败，回退 OffsetDateTime 解析。
            runCatching { Instant.parse(raw) }
                .recoverCatching { OffsetDateTime.parse(raw).toInstant() }
                .getOrNull()
        }
        ?: Instant.EPOCH

private fun parseNullableInstant(value: String?): Instant? =
    value
        ?.takeIf { it.isNotBlank() }
        ?.let { raw ->
            // Android 运行时 Instant.parse 对 RFC3339 "+00:00" 可能失败，回退 OffsetDateTime 解析。
            runCatching { Instant.parse(raw) }
                .recoverCatching { OffsetDateTime.parse(raw).toInstant() }
                .getOrNull()
        }

private fun firstNotBlank(vararg values: String?): String =
    values.firstOrNull { !it.isNullOrBlank() }.orEmpty()

private fun firstNotBlankNullable(vararg values: String?): String? =
    values.firstOrNull { !it.isNullOrBlank() }

/** 会话分组（011 FR-021，`GET /chat-folders`）。字段全部带默认值：个别字段缺失或以后新增都不影响解码。 */
@Serializable
data class BackendChatFolder(
    val id: String,
    val name: String = "",
    val emoji: String? = null,
    @SerialName("include_types")
    val includeTypes: Int = 0,
    @SerialName("include_room_ids")
    val includeRoomIds: List<String> = emptyList(),
    @SerialName("exclude_flags")
    val excludeFlags: Int = 0,
    @SerialName("exclude_room_ids")
    val excludeRoomIds: List<String> = emptyList(),
    val position: Int = 0,
    @SerialName("created_at")
    val createdAt: String? = null,
    @SerialName("updated_at")
    val updatedAt: String? = null,
    @SerialName("deleted_at")
    val deletedAt: String? = null,
) {
    fun toDomain(): ChatFolder =
        ChatFolder(
            id = id,
            name = name.trim(),
            emoji = emoji?.takeIf { it.isNotBlank() },
            includeTypes = includeTypes,
            includeRoomIds = includeRoomIds.toSet(),
            excludeFlags = excludeFlags,
            excludeRoomIds = excludeRoomIds.toSet(),
            position = position,
            createdAt = parseInstant(createdAt),
            updatedAt = parseInstant(updatedAt),
            deletedAt = deletedAt?.takeIf { it.isNotBlank() }?.let(::parseInstant),
        )
}

@Serializable
data class BackendChatFoldersResponse(
    val folders: List<BackendChatFolder> = emptyList(),
    /** 下次增量拉取用的 `since`。 */
    @SerialName("server_time")
    val serverTime: String? = null,
    @SerialName("max_folders")
    val maxFolders: Int? = null,
)

/** 017 `GET /rooms/{id}/messages/sync` 响应；[messages] 已逐条容错解码（坏消息跳过并记日志）。 */
data class BackendSyncPage(
    val messages: List<BackendChatMessage>,
    val throughSeq: Long,
    val latestSeq: Long,
    val hasMore: Boolean,
    /** 解码失败被跳过的消息数；这些序号没有拿到，不能被当成已同步。 */
    val droppedCount: Int = 0,
    /** 被跳过消息里读得出的最小序号；有丢弃但序号读不出（任一条读不出）时为 null，调用方一步也不推进。 */
    val droppedMinSeq: Long? = null,
)
