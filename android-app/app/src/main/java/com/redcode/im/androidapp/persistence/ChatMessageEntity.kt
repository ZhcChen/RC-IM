package com.redcode.im.androidapp.persistence

import androidx.room.ColumnInfo
import androidx.room.Entity
import androidx.room.Index
import androidx.room.PrimaryKey
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.AttachmentUploadProtection
import com.redcode.im.androidapp.core.model.ChatMessageQuote
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartExtras
import com.redcode.im.androidapp.core.model.MessageSystemEvent
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageReactionSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.longOrNull

@Entity(
    tableName = "chat_messages",
    indices = [
        Index(value = ["roomId", "createdAtMillis"]),
        // 017：按房间序号查补拉区间与排序；旧行 room_seq 为 NULL。
        Index(value = ["roomId", "room_seq"]),
    ],
)
data class ChatMessageEntity(
    @PrimaryKey val id: String,
    val roomId: String,
    val senderId: String,
    val senderName: String,
    val text: String,
    val status: String,
    val createdAtMillis: Long,
    val isDeleted: Boolean = false,
    val isPinned: Boolean = false,
    val pinnedAtMillis: Long? = null,
    val pinnedBy: String? = null,
    val reactionsJson: String = "[]",
    val partsJson: String = "[]",
    val quotedMessageId: String? = null,
    val quotedRoomId: String? = null,
    val quotedSenderId: String? = null,
    val quotedSenderName: String? = null,
    val quotedText: String? = null,
    val quotedCreatedAtMillis: Long? = null,
    val quotedIsDeleted: Boolean = false,
    val isEdited: Boolean = false,
    val editedAtMillis: Long? = null,
    val recalledByAdmin: Boolean = false,
    /** 服务端原始 `message_type`（v13 新增，FR-050）。 */
    @ColumnInfo(name = "message_type")
    val messageType: String? = null,
    /** 服务端原始消息 JSON（v13 新增，FR-051）；以后升级可据此重新渲染。 */
    @ColumnInfo(name = "raw_json")
    val rawJson: String? = null,
    /** 己方消息已被他人读到（v15 新增，水位线已读）；旧行为 0。 */
    @ColumnInfo(name = "read_by_others")
    val readByOthers: Boolean = false,
    /** 019 删除原因（v16 新增）；旧行为 NULL。 */
    @ColumnInfo(name = "deleted_reason")
    val deletedReason: Int? = null,
    /** 019 已删除消息的保留原文（v16 新增）；权益失效时擦除。 */
    @ColumnInfo(name = "retained_text")
    val retainedText: String? = null,
    /** 019 发送者已注销（v16 新增）。 */
    @ColumnInfo(name = "sender_account_deleted")
    val senderAccountDeleted: Boolean = false,
    /** 017 房间内单调序号（v17 新增）；旧行与旧服务端为 NULL。 */
    @ColumnInfo(name = "room_seq")
    val roomSeq: Long? = null,
    /** 发送前翻译时发送人输入的原文（v19 新增）；只有自己发出的消息有值，旧行为 NULL。 */
    @ColumnInfo(name = "original_text")
    val originalText: String? = null,
    /** 024 被 @ 的成员 id（JSON 字符串数组，v20 新增）；旧行与没有 @ 的消息为 NULL。 */
    @ColumnInfo(name = "mentioned_user_ids")
    val mentionedUserIdsJson: String? = null,
    /** 024 @所有人（v20 新增）；旧行为 0。 */
    @ColumnInfo(name = "mention_all")
    val mentionAll: Boolean = false,
) {
    fun toDomain(): ChatMessage =
        ChatMessage(
            id = id,
            roomId = roomId,
            senderId = senderId,
            senderName = senderName,
            text = text,
            status = MessageStatus.valueOf(status),
            createdAt = Instant.ofEpochMilli(createdAtMillis),
            isDeleted = isDeleted,
            isPinned = isPinned,
            pinnedAt = pinnedAtMillis?.let(Instant::ofEpochMilli),
            pinnedBy = pinnedBy,
            isEdited = isEdited,
            editedAt = editedAtMillis?.let(Instant::ofEpochMilli),
            recalledByAdmin = recalledByAdmin,
            messageType = messageType,
            rawJson = rawJson,
            readByOthers = readByOthers,
            deletedReason = deletedReason,
            retainedText = retainedText,
            senderAccountDeleted = senderAccountDeleted,
            roomSeq = roomSeq,
            originalText = originalText,
            mentionedUserIds = decodeMentionedUserIds(mentionedUserIdsJson),
            mentionAll = mentionAll,
            reactions = decodeReactions(reactionsJson),
            parts = decodeParts(partsJson),
            quotedMessage =
                quotedMessageId?.let {
                    ChatMessageQuote(
                        id = it,
                        roomId = quotedRoomId.orEmpty(),
                        senderId = quotedSenderId.orEmpty(),
                        senderName = quotedSenderName.orEmpty(),
                        text = if (quotedIsDeleted) AppText.string(R.string.message_deleted) else quotedText.orEmpty(),
                        createdAt = quotedCreatedAtMillis?.let(Instant::ofEpochMilli),
                        isDeleted = quotedIsDeleted,
                    )
                },
        )

    companion object {
        private val json =
            Json {
                ignoreUnknownKeys = true
            }

        fun fromDomain(message: ChatMessage): ChatMessageEntity =
            ChatMessageEntity(
                id = message.id,
                roomId = message.roomId,
                senderId = message.senderId,
                senderName = message.senderName,
                text = message.text,
                status = message.status.name,
                createdAtMillis = message.createdAt.toEpochMilli(),
                isDeleted = message.isDeleted,
                isPinned = message.isPinned,
                pinnedAtMillis = message.pinnedAt?.toEpochMilli(),
                pinnedBy = message.pinnedBy,
                reactionsJson = encodeReactions(message.reactions),
                partsJson = encodeParts(message.parts),
                quotedMessageId = message.quotedMessage?.id,
                quotedRoomId = message.quotedMessage?.roomId,
                quotedSenderId = message.quotedMessage?.senderId,
                quotedSenderName = message.quotedMessage?.senderName,
                quotedText = message.quotedMessage?.text,
                quotedCreatedAtMillis = message.quotedMessage?.createdAt?.toEpochMilli(),
                quotedIsDeleted = message.quotedMessage?.isDeleted == true,
                isEdited = message.isEdited,
                editedAtMillis = message.editedAt?.toEpochMilli(),
                recalledByAdmin = message.recalledByAdmin,
                messageType = message.messageType,
                rawJson = message.rawJson,
                readByOthers = message.readByOthers,
                deletedReason = message.deletedReason,
                retainedText = message.retainedText,
                senderAccountDeleted = message.senderAccountDeleted,
                roomSeq = message.roomSeq,
                originalText = message.originalText,
                mentionedUserIdsJson = encodeMentionedUserIds(message.mentionedUserIds),
                mentionAll = message.mentionAll,
            )

        fun encodeMentionedUserIds(ids: List<String>): String? =
            ids.takeIf { it.isNotEmpty() }?.let { list -> JsonArray(list.map(::JsonPrimitive)).toString() }

        fun decodeMentionedUserIds(raw: String?): List<String> {
            if (raw.isNullOrBlank()) return emptyList()
            return runCatching { json.parseToJsonElement(raw).jsonArray.mapNotNull { it.jsonPrimitive.contentOrNull } }.getOrDefault(emptyList())
        }

        fun encodeReactions(reactions: List<MessageReactionSummary>): String =
            JsonArray(
                reactions.map { reaction ->
                    JsonObject(
                        mapOf(
                            "reaction_key" to JsonPrimitive(reaction.reactionKey),
                            "count" to JsonPrimitive(reaction.count),
                            "has_self" to JsonPrimitive(reaction.hasSelf),
                        ),
                    )
                },
            ).toString()

        fun encodeParts(parts: List<MessagePart>): String =
            JsonArray(
                parts.map { part ->
                    val values =
                        mutableMapOf<String, JsonElement>(
                            "position" to JsonPrimitive(part.position),
                            "type" to JsonPrimitive(part.type.name),
                        )
                    part.text?.let { values["text"] = JsonPrimitive(it) }
                    part.pollId?.let { values["poll_id"] = JsonPrimitive(it) }
                    // 011：贴纸 / 链接预览按服务端 `extra` 形状落盘（列结构不变，旧行没有该键）。
                    MessagePartExtras.encode(part.copy(pollId = null, systemEvent = null))?.let { values["extra"] = it }
                    part.rawType?.let { values["raw_type"] = JsonPrimitive(it) }
                    // 群公告系统事件单独落 `system_event` 键（与 v3 缓存格式一致，v3 升级上来的旧行可直接读出）。
                    part.systemEvent?.let { values["system_event"] = it.toJson() }
                    part.attachment?.let { attachment ->
                        val attachmentValues =
                            mutableMapOf<String, JsonElement>(
                                "key" to JsonPrimitive(attachment.key),
                            )
                        attachment.name?.let { attachmentValues["name"] = JsonPrimitive(it) }
                        attachment.mime?.let { attachmentValues["mime"] = JsonPrimitive(it) }
                        attachment.size?.let { attachmentValues["size"] = JsonPrimitive(it) }
                        attachment.width?.let { attachmentValues["width"] = JsonPrimitive(it) }
                        attachment.height?.let { attachmentValues["height"] = JsonPrimitive(it) }
                        attachment.durationMs?.let { attachmentValues["duration_ms"] = JsonPrimitive(it) }
                        attachment.thumbnailKey?.let { attachmentValues["thumbnail_key"] = JsonPrimitive(it) }
                        attachment.localPath?.let { attachmentValues["local_path"] = JsonPrimitive(it) }
                        attachment.thumbnailLocalPath?.let { attachmentValues["thumbnail_local_path"] = JsonPrimitive(it) }
                        attachment.uploadProtection?.let { attachmentValues["upload_protection"] = JsonPrimitive(it.name) }
                        values["attachment"] = JsonObject(attachmentValues)
                    }
                    JsonObject(values)
                },
            ).toString()

        private fun decodeReactions(value: String): List<MessageReactionSummary> =
            try {
                json.parseToJsonElement(value).jsonArray.mapNotNull { element ->
                    val obj = element.jsonObject
                    val reactionKey = obj["reaction_key"]?.jsonPrimitive?.contentOrNull?.takeIf { it.isNotBlank() }
                    val count = obj["count"]?.jsonPrimitive?.longOrNull ?: 0L
                    if (reactionKey == null || count <= 0L) {
                        null
                    } else {
                        MessageReactionSummary(
                            reactionKey = reactionKey,
                            count = count,
                            hasSelf = obj["has_self"]?.jsonPrimitive?.booleanOrNull == true,
                        )
                    }
                }
            } catch (_: Exception) {
                emptyList()
            }

        private fun decodeParts(value: String): List<MessagePart> =
            try {
                json.parseToJsonElement(value).jsonArray.mapNotNull { element ->
                    val obj = element.jsonObject
                    val type = obj["type"]?.jsonPrimitive?.contentOrNull.toMessagePartType()
                    val attachmentObj = obj["attachment"]?.jsonObject
                    val attachment =
                        attachmentObj?.let {
                            val key = it["key"]?.jsonPrimitive?.contentOrNull?.takeIf { key -> key.isNotBlank() } ?: return@let null
                            MessageAttachment(
                                key = key,
                                name = it["name"]?.jsonPrimitive?.contentOrNull,
                                mime = it["mime"]?.jsonPrimitive?.contentOrNull,
                                size = it["size"]?.jsonPrimitive?.longOrNull,
                                width = it["width"]?.jsonPrimitive?.longOrNull?.toInt(),
                                height = it["height"]?.jsonPrimitive?.longOrNull?.toInt(),
                                durationMs = it["duration_ms"]?.jsonPrimitive?.longOrNull?.toInt(),
                                thumbnailKey = it["thumbnail_key"]?.jsonPrimitive?.contentOrNull,
                                localPath = it["local_path"]?.jsonPrimitive?.contentOrNull,
                                thumbnailLocalPath = it["thumbnail_local_path"]?.jsonPrimitive?.contentOrNull,
                                uploadProtection = it["upload_protection"]?.jsonPrimitive?.contentOrNull?.let { name ->
                                    AttachmentUploadProtection.entries.firstOrNull { protection -> protection.name == name }
                                },
                            )
                        }
                    MessagePart(
                        position = obj["position"]?.jsonPrimitive?.longOrNull?.toInt() ?: 0,
                        type = type,
                        text = obj["text"]?.jsonPrimitive?.contentOrNull,
                        pollId = obj["poll_id"]?.jsonPrimitive?.contentOrNull,
                        systemEvent = MessageSystemEvent.fromExtra(obj["system_event"]) ?: MessageSystemEvent.fromExtra(obj["extra"]),
                        attachment = attachment,
                        rawType = obj["raw_type"]?.jsonPrimitive?.contentOrNull,
                        sticker = MessagePartExtras.sticker(obj["extra"] as? JsonObject)?.takeIf { type == MessagePartType.Image },
                        linkPreview = MessagePartExtras.linkPreview(obj["extra"] as? JsonObject)?.takeIf { type == MessagePartType.Text },
                    )
                }
            } catch (_: Exception) {
                emptyList()
            }

        private fun String?.toMessagePartType(): MessagePartType =
            when (this) {
                MessagePartType.Image.name -> MessagePartType.Image
                MessagePartType.Video.name -> MessagePartType.Video
                MessagePartType.Audio.name -> MessagePartType.Audio
                MessagePartType.File.name -> MessagePartType.File
                else -> MessagePartType.Text
            }
    }
}
