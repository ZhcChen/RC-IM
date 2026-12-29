package com.redcode.im.androidapp.core.model

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.GROUP_ANNOUNCEMENT_SYSTEM_EVENT
import com.redcode.im.androidapp.ui.i18n.GroupAnnouncementAction
import com.redcode.im.androidapp.ui.i18n.GroupAnnouncementNotice
import com.redcode.im.androidapp.ui.i18n.groupAnnouncementNotice
import com.redcode.im.androidapp.ui.i18n.isFriendAcceptedNotice
import com.redcode.im.androidapp.ui.i18n.localizeSystemMessage
import java.time.Instant
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.contentOrNull

enum class ChatRoomType {
    Direct,
    Group,
    Favorite,
}

enum class ChatNotificationMode {
    All,
    MentionsOnly,
    Muted,
    ;

    val wireValue: Int
        get() =
            when (this) {
                ChatNotificationMode.All -> 0
                ChatNotificationMode.MentionsOnly -> 1
                ChatNotificationMode.Muted -> 2
            }

    companion object {
        fun fromWire(value: Int?): ChatNotificationMode =
            when (value) {
                1 -> ChatNotificationMode.MentionsOnly
                2 -> ChatNotificationMode.Muted
                else -> ChatNotificationMode.All
            }
    }
}

data class ChatSummary(
    val roomId: String,
    val title: String,
    val roomType: ChatRoomType,
    val lastMessagePreview: String,
    val avatarUrl: String? = null,
    val avatarObjectKey: String? = null,
    val friendUserId: String? = null,
    val unreadCount: Int = 0,
    val isPinned: Boolean = false,
    val isMuted: Boolean = false,
    val notificationMode: ChatNotificationMode = ChatNotificationMode.All,
    val updatedAt: Instant = Instant.EPOCH,
    /** 011 FR-028：本人手动标为未读（`/chats` 的 `marked_unread`）；v3 服务端没有该字段，恒为 false。 */
    val markedUnread: Boolean = false,
    /** 最后一条消息的发送者（v4 会话行的“发送者: ”前缀与己方发送状态）；未知为 null。 */
    /** 最后一条消息的服务端 id：从列表“标为已读”时，本地没有该会话消息缓存也能上报已读。 */
    val lastMessageId: String? = null,
    val lastMessageSenderId: String? = null,
    val lastMessageSenderName: String? = null,
    /** 最后一条消息的服务端原始类型（text / image / file / voice…），v4 会话行据此显示类型图标。 */
    val lastMessageType: String? = null,
    /**
     * 最后一条消息是己方消息且已被他人读到（会话行双勾）。会话列表接口不带该字段，
     * 由本地消息缓存的 [ChatMessage.readByOthers] 推出；本地没有这条消息时为 false（单勾）。
     */
    val lastMessageReadByOthers: Boolean = false,
    /** 019 FR-015：私聊对方已注销（`/chats` 的 `peer_deleted`）。 */
    val peerDeleted: Boolean = false,
    /** 019 FR-020：定时静音到期时间（`muted_until`，仅定时静音且未到期时有值）。 */
    val mutedUntil: Instant? = null,
    /** 019 FR-030：按会话自动翻译（0 跟随账号、1 开启、2 关闭）与对方语言（null 自动识别）。 */
    val translateMode: Int = 0,
    val translatePeerLang: String? = null,
    /** 024 FR-003：未读且 @ 到本人的消息数（群聊；`/chats` 的 `unread_mention_count`，旧服务端恒为 0）。 */
    val unreadMentionCount: Int = 0,
    /** 024 FR-003：最早一条未读 @ 本人的消息 id（`first_unread_mention_message_id`）；没有为 null。 */
    val firstUnreadMentionMessageId: String? = null,
)

enum class MessageStatus {
    Pending,
    Sent,
    Failed,
    Interrupted,
}

data class ChatMessage(
    val id: String,
    val roomId: String,
    val senderId: String,
    val senderName: String,
    val text: String,
    val status: MessageStatus,
    val createdAt: Instant,
    val isDeleted: Boolean = false,
    val isPinned: Boolean = false,
    val pinnedAt: Instant? = null,
    val pinnedBy: String? = null,
    val reactions: List<MessageReactionSummary> = emptyList(),
    val quotedMessage: ChatMessageQuote? = null,
    val parts: List<MessagePart> = emptyList(),
    val isEdited: Boolean = false,
    val editedAt: Instant? = null,
    /** 被群主/管理员撤回（WS recalled_by_admin=true）；仅 isDeleted 时有意义。 */
    val recalledByAdmin: Boolean = false,
    /** 服务端原始 `message_type`（不做归一化）；本地生成或旧缓存为 null。 */
    val messageType: String? = null,
    /** 服务端原始消息 JSON（FR-051）；以后升级可据此重新渲染。本地生成的消息为 null。 */
    val rawJson: String? = null,
    /**
     * 己方消息已被他人读到（私聊＝对方已读，群聊＝任一成员已读）：气泡显示双勾。
     * 来源：REST `status=read`，或他人 `message_read` 事件按水位线推断（读到某条＝之前全部已读）。
     * 水位只前进，本地一旦置为 true，后续同步不再改回 false。他人消息恒为 false。
     */
    val readByOthers: Boolean = false,
    /** 019 FR-004：删除原因（[MessageDeletedReason]）；旧服务端 / 本地消息为 null。仅 [isDeleted] 时有意义。 */
    val deletedReason: Int? = null,
    /**
     * 019 FR-010：已删除消息的保留原文（服务端按权益返回，或撤回事件到达时本地已有的原文）。
     * 只有当前账号权益允许时才显示（见 [retainedNoticeFor]）；权益失效时由本地库擦除。
     */
    val retainedText: String? = null,
    /** 只用于展示：按权益可见的保留原文标注；为 null 表示不显示原文。由 [presentRetained] 设置，不落库。 */
    val retainedNotice: RetainedNotice? = null,
    /** 019 FR-015：发送者已注销账号（服务端 `sender_account_deleted`）。 */
    val senderAccountDeleted: Boolean = false,
    /**
     * 017 房间内单调序号（服务端按提交顺序分配，1 起）；旧服务端、本地待发消息、迁移前的旧缓存为 null。
     * 有序号的消息之间按它排序（见 `orderMessages`），缺口检测与补拉也以它为准。
     */
    val roomSeq: Long? = null,
    /**
     * 发送前翻译时发送人输入的原文（`original_text`）：只有自己发出的消息才有，对方的消息恒为 null；
     * [text] 是对方看到的译文。WS 推送不带该字段，更新同一条消息时必须沿用本地已有的值。
     */
    val originalText: String? = null,
    /** 024 FR-002：被 @ 的成员 id（服务端 `mentioned_user_ids`，不含发送者本人）；旧服务端 / 本地消息为空。 */
    val mentionedUserIds: List<String> = emptyList(),
    /** 024 FR-002：是否 @所有人（`mention_all`）。 */
    val mentionAll: Boolean = false,
) {
    /**
     * FR-050：消息类型或部件类型本版本不认识，且没有任何可显示内容（文字或已知附件）。
     * 有文字时显示文字（服务端给旧版的降级文字在 `content`），无文字时统一显示占位文案。
     */
    val isUnsupported: Boolean
        get() =
            !isDeleted &&
                hasUnknownContentType &&
                text.isBlank() &&
                unknownFallbackText == null &&
                parts.none { it.isKnownType && it.type != MessagePartType.Text && it.attachment != null }

    /** 消息类型或任一部件类型本版本不认识。 */
    val hasUnknownContentType: Boolean
        get() = !MessageCompatibility.isKnownMessageType(messageType) || parts.any { !it.isKnownType }

    /** `content` 为空时可显示的部件文字（未知类型的降级文字也可能只放在部件里）。 */
    internal val unknownFallbackText: String?
        get() = parts.mapNotNull { part -> part.text?.takeIf { it.isNotBlank() } }.joinToString("\n").ifBlank { null }
}

/** 019 FR-004：消息删除原因（服务端 `deleted_reason`）。 */
object MessageDeletedReason {
    const val RECALL = 1
    const val ADMIN_RECALL = 2
    const val CLEARED = 3
    const val DELETED_FOR_BOTH = 4
    const val ACCOUNT_PURGED = 5
    const val OTHER = 6
}

/** 019 FR-011：保留原文的标注（气泡页脚文案）。 */
enum class RetainedNotice {
    /** 已撤回（撤回原文保留，`msg.view_recalled`）。 */
    Recalled,

    /** 对方已删除聊天记录（删除聊天并同时为对方删除）。 */
    PeerDeletedChat,

    /** 对方已清空聊天记录（`chat.peer_history_view`）。 */
    PeerClearedChat,
}

/** 已删除消息是否带有可保留的内容（文字或附件）。 */
val ChatMessage.hasRetainedContent: Boolean
    get() = !retainedText.isNullOrBlank() || parts.any { it.attachment != null }

/**
 * 019 FR-010～012：按当前权益决定已删除消息能否显示原文，返回标注；不能显示时为 null。
 * - 管理员撤回（2）一律不显示；
 * - 撤回（1 / 旧数据无原因）需要 `msg.view_recalled`；
 * - 对方清空（3）需要 `chat.peer_history_view`；
 * - 为对方删除（4）两项任一即可；
 * - 删号清除（5）与其它（6）不显示。
 */
fun ChatMessage.retainedNoticeFor(entitlements: com.redcode.im.androidapp.data.entitlements.Entitlements): RetainedNotice? {
    if (!isDeleted || recalledByAdmin || !hasRetainedContent) return null
    return retainedNoticeKindFor(entitlements)
}

/** 不看本地是否还有内容：按删除原因与当前权益，这条已删除消息的原文是否允许保留（[retainedNoticeFor] 同口径）。 */
private fun ChatMessage.retainedNoticeKindFor(entitlements: com.redcode.im.androidapp.data.entitlements.Entitlements): RetainedNotice? {
    if (!isDeleted || recalledByAdmin) return null
    return when (deletedReason) {
        MessageDeletedReason.ADMIN_RECALL, MessageDeletedReason.ACCOUNT_PURGED, MessageDeletedReason.OTHER -> null
        MessageDeletedReason.CLEARED -> RetainedNotice.PeerClearedChat.takeIf { entitlements.peerHistoryView }
        MessageDeletedReason.DELETED_FOR_BOTH -> RetainedNotice.PeerDeletedChat.takeIf { entitlements.retainsDeletedContent }
        else -> RetainedNotice.Recalled.takeIf { entitlements.viewRecalled }
    }
}

/**
 * 019 FR-012 / T045：已删除消息在当前权益下不允许保留原文，但本地仍有残留（保留原文、部件或原始 JSON）——需要擦除。
 * 未删除的消息恒为 false。
 */
fun ChatMessage.hasUnentitledRetainedContent(entitlements: com.redcode.im.androidapp.data.entitlements.Entitlements): Boolean =
    isDeleted && retainedNoticeKindFor(entitlements) == null && (!retainedText.isNullOrEmpty() || parts.isNotEmpty() || rawJson != null)

/** 019 T045：写入本地前去掉当前权益不允许保留的原文（保留原文、部件、原始 JSON）；允许保留或未删除时原样返回。 */
fun ChatMessage.withoutUnentitledRetained(entitlements: com.redcode.im.androidapp.data.entitlements.Entitlements): ChatMessage =
    if (hasUnentitledRetainedContent(entitlements)) copy(retainedText = null, parts = emptyList(), rawJson = null) else this

/** 019 FR-012：已删除（含按权益保留原文）的消息不能表态；服务端同样拒绝。 */
val ChatMessage.acceptsReactions: Boolean
    get() = !isDeleted

/**
 * 时间线展示用：可见的保留原文换成原文并带上标注（仍是 [ChatMessage.isDeleted]，所以转发 / 收藏 / 置顶 / 编辑 / 多选
 * 等入口照旧关闭，只开放复制与翻译）；不可见时去掉本地残留的部件，只显示“已撤回”占位（忽略本地缓存）。
 */
fun List<ChatMessage>.presentRetained(entitlements: com.redcode.im.androidapp.data.entitlements.Entitlements): List<ChatMessage> =
    map { message -> message.presentRetained(entitlements) }

fun ChatMessage.presentRetained(entitlements: com.redcode.im.androidapp.data.entitlements.Entitlements): ChatMessage {
    if (!isDeleted) return this
    val notice = retainedNoticeFor(entitlements)
    return when {
        notice != null -> copy(text = retainedText.orEmpty(), retainedNotice = notice)
        parts.isEmpty() && retainedNotice == null -> this
        else -> copy(parts = emptyList(), retainedNotice = null)
    }
}

/** 已删除且没有可见的保留原文（显示为居中占位）。 */
val ChatMessage.isRemovedPlaceholder: Boolean
    get() = isDeleted && retainedNotice == null

/** 服务端明确标记的系统消息（`message_type=system`）。 */
val ChatMessage.isSystemType: Boolean
    get() = messageType.equals("system", ignoreCase = true)

/** 没有 extra 时是否允许按群公告句式回退：system 消息或无类型的旧缓存行；明确的普通消息不猜测。 */
private val ChatMessage.allowsAnnouncementSentenceFallback: Boolean
    get() = messageType == null || isSystemType

data class ChatMessageQuote(
    val id: String,
    val roomId: String,
    val senderId: String,
    val senderName: String,
    val text: String,
    val createdAt: Instant? = null,
    val isDeleted: Boolean = false,
)

/**
 * 未知内容防御（FR-050）的统一判定与文案：新类型不新增取值（FR-040），但 v4 客户端仍要对
 * 以后可能出现的未知 `message_type` / `part_type` 显示统一占位而不是空白气泡。
 */
object MessageCompatibility {
    private val knownMessageTypes = setOf("text", "image", "file", "system", "video", "audio", "voice", "mixed")
    private val knownPartTypes = setOf("text", "image", "video", "audio", "voice", "file")

    /** null/空白视为已知（旧服务端、本地生成消息）。 */
    fun isKnownMessageType(raw: String?): Boolean =
        raw.isNullOrBlank() || raw.trim().lowercase() in knownMessageTypes

    fun isKnownPartType(raw: String?): Boolean =
        raw.isNullOrBlank() || raw.trim().lowercase() in knownPartTypes

    fun unsupportedText(): String = AppText.string(R.string.message_unsupported_version)

    /** 只有类型与文字、没有部件上下文的场景（会话预览、通知、引用、搜索、收藏）：有文字显示文字，无文字且类型未知显示占位。 */
    fun displayText(content: String?, messageType: String?, extraKnownTypes: Set<String> = emptySet()): String? {
        if (!content.isNullOrBlank()) return content
        val known = isKnownMessageType(messageType) || messageType!!.trim().lowercase() in extraKnownTypes
        return if (known) content else unsupportedText()
    }

    /** 收藏接口额外使用的类型标签（见收藏页 `favoriteTypeLabel`），不算未知。 */
    val favoriteExtraTypes: Set<String> = setOf("link", "contact_card", "contact")
}

enum class MessagePartType {
    Text,
    Image,
    Video,
    Audio,
    File,
}

enum class AttachmentUploadProtection {
    NotStarted,
    Plaintext,
    Encrypted,
}

data class MessageAttachment(
    val key: String,
    val name: String? = null,
    val mime: String? = null,
    val size: Long? = null,
    val width: Int? = null,
    val height: Int? = null,
    val durationMs: Int? = null,
    val thumbnailKey: String? = null,
    val localPath: String? = null,
    val thumbnailLocalPath: String? = null,
    val uploadProtection: AttachmentUploadProtection? = null,
) {
    val displayName: String
        get() = name?.takeIf { it.isNotBlank() } ?: key.substringAfterLast('/').ifBlank { AppText.string(R.string.g3_attachment_default_name) }
}

data class VideoThumbnailPayload(
    val bytes: ByteArray,
    val fileName: String = "cover.jpg",
    val mime: String = "image/jpeg",
    val localPath: String? = null,
)

class AttachmentUploadPayload(
    /** 内存内容；文件型载荷（[sourceFile] 非空）可留空，由上传管线按需流式读取，避免大文件进堆。 */
    val bytes: ByteArray = ByteArray(0),
    val fileName: String,
    val mime: String? = null,
    size: Long? = null,
    val width: Int? = null,
    val height: Int? = null,
    val durationMs: Int? = null,
    val thumbnailKey: String? = null,
    val localPath: String? = null,
    val videoThumbnail: VideoThumbnailPayload? = null,
    val expectedUploadEncrypted: Boolean? = null,
    /** 文件型载荷：上传时从该文件流式读取（明文走分片/流式 PUT；E2EE 才整体读入内存加密）。 */
    val sourceFile: java.io.File? = null,
) {
    val size: Long = size ?: sourceFile?.length() ?: bytes.size.toLong()

    /** 实际内容字节数：有内存字节时以其为准（元数据 size 可能与真实读取不一致），否则取 [size]。 */
    val contentSize: Long get() = if (bytes.isNotEmpty()) bytes.size.toLong() else size

    /** 取得完整内容。仅在必须整体处理（E2EE 加密、旧版内存通道）时调用。 */
    fun readAllBytes(): ByteArray = if (bytes.isNotEmpty() || sourceFile == null) bytes else sourceFile.readBytes()
}

data class MessagePart(
    val position: Int,
    val type: MessagePartType,
    val text: String? = null,
    val attachment: MessageAttachment? = null,
    val pollId: String? = null,
    /** 服务端原始 `part_type`；未知值时 [type] 回落为 Text，原值保留在这里。 */
    val rawType: String? = null,
    /** 011 FR-020：image 部件 `extra.sticker`（贴纸消息）。 */
    val sticker: MessageSticker? = null,
    /** 011 FR-022：text 部件 `extra.link_preview`（服务端写入的快照；本地发送中的气泡为草稿预览）。 */
    val linkPreview: MessageLinkPreview? = null,
    /** 只用于发送：`POST /link-previews/resolve` 返回的 token（不落盘，服务端据此写快照）。 */
    val linkPreviewToken: String? = null,
    /** 文本部件 extra 中的服务端系统事件标记（如群公告变更），普通消息为 null。 */
    val systemEvent: MessageSystemEvent? = null,
) {
    val isKnownType: Boolean
        get() = MessageCompatibility.isKnownPartType(rawType)
}

/**
 * 服务端系统消息在文本部件 extra 中携带的结构化标记，例如群公告变更：
 * `{"system_event":"group_announcement","action":"updated","actor_id":"<uuid>"}`。
 */
data class MessageSystemEvent(
    val event: String,
    val action: String? = null,
    val actorId: String? = null,
) {
    fun toJson(): JsonObject =
        JsonObject(
            buildMap {
                put("system_event", JsonPrimitive(event))
                action?.let { put("action", JsonPrimitive(it)) }
                actorId?.let { put("actor_id", JsonPrimitive(it)) }
            },
        )

    companion object {
        /** 从部件 extra 读取系统事件；没有 `system_event` 或字段类型不符时返回 null，不抛异常。 */
        fun fromExtra(extra: JsonElement?): MessageSystemEvent? {
            val obj = extra as? JsonObject ?: return null
            val event = obj.stringField("system_event") ?: return null
            return MessageSystemEvent(event = event, action = obj.stringField("action"), actorId = obj.stringField("actor_id"))
        }

        private fun JsonObject.stringField(key: String): String? =
            (this[key] as? JsonPrimitive)?.takeIf { it.isString }?.contentOrNull?.trim()?.takeIf(String::isNotEmpty)
    }
}

/** 部件回写到线上格式时的 extra：保留投票、贴纸、链接预览与系统事件标记（同 [MessagePartExtras.encode]）。 */
fun MessagePart.wireExtra(): JsonObject? = MessagePartExtras.encode(this)

val ChatMessage.pollId: String?
    get() = parts.firstNotNullOfOrNull { it.pollId?.takeIf(String::isNotBlank) }

val ChatMessage.systemEvent: MessageSystemEvent?
    get() = parts.firstNotNullOfOrNull { it.systemEvent }

private val mediaMessageTypes = setOf("image", "video", "audio", "file", "mixed")

private val attachmentPlaceholderTokens = setOf("[图片]", "[视频]", "[语音]", "[文件]", "[消息]", STICKER_CONTENT_PLACEHOLDER)

/**
 * 011 FR-020：v4 内部表示“贴纸”的摘要占位（会话列表、引用卡片据此本地化为“贴纸”）。
 * 早期服务端把它写进贴纸消息的 `content`；011 T032 起服务端改写 `[图片]`（旧版与普通图片一致），
 * 贴纸改由部件 `extra.sticker` 与会话列表 `last_message.is_sticker` 识别，再在本地映射成这个占位。
 */
const val STICKER_CONTENT_PLACEHOLDER = "[Sticker]"

/** 引用卡片 / 摘要用的文字：贴纸消息（任一部件带贴纸标识）用贴纸占位，其余原样。 */
fun quoteSourceText(text: String, parts: List<MessagePart>): String =
    if (parts.any { it.type == MessagePartType.Image && it.sticker != null }) STICKER_CONTENT_PLACEHOLDER else text

/**
 * 消息正文里过滤服务端为附件消息生成的占位摘要（如 `[图片]`）。
 * UI 设计源中附件消息只展示 caption，附件本体由 parts 渲染。
 */
fun ChatMessage.visibleText(): String {
    if (isUnsupported) return MessageCompatibility.unsupportedText()
    if (!isDeleted && hasUnknownContentType && text.isBlank()) return unknownFallbackText.orEmpty()
    val raw = localizeSystemMessage(text.trim(), systemEvent, allowsAnnouncementSentenceFallback).orEmpty()
    val hasAttachments = parts.any { it.type != MessagePartType.Text && it.attachment != null }
    if (raw.isBlank()) return raw
    if (!hasAttachments) {
        // 附件部件缺失（附件字段未解析、旧缓存、实时事件不带 parts）但类型明确是媒体/图文：
        // 正文仍带服务端中文占位，不能原样露出，改为本地化文案（不丢文字）。
        val mediaHint = parts.any { it.type != MessagePartType.Text } || messageType?.trim()?.lowercase() in mediaMessageTypes
        return if (mediaHint) com.redcode.im.androidapp.ui.i18n.localizeChatPreview(raw).orEmpty() else raw
    }
    return raw
        .split(Regex("\\s+"))
        .filterNot { it in attachmentPlaceholderTokens }
        .joinToString(" ")
}

/**
 * 会话列表摘要：优先显示真实文本，纯附件消息回退为类型占位。
 * UI 设计源聊天列表仍使用 `[视频]`、`[语音]` 这类摘要。
 */
fun ChatMessage.summaryPreview(): String {
    visibleText().takeIf { it.isNotBlank() }?.let { return it }
    val labels =
        parts
            .filter { it.isKnownType && it.type != MessagePartType.Text && it.attachment != null }
            .mapNotNull { part ->
                when (part.type) {
                    MessagePartType.Image -> AppText.string(if (part.sticker != null) R.string.v4_preview_sticker else R.string.g3_preview_image)
                    MessagePartType.Video -> AppText.string(R.string.g3_preview_video)
                    MessagePartType.Audio -> AppText.string(R.string.g3_preview_audio)
                    MessagePartType.File -> AppText.string(R.string.g3_preview_file)
                    MessagePartType.Text -> null
                }
            }
    return labels.joinToString(" ").ifBlank { AppText.string(R.string.g3_preview_message) }
}

/**
 * 系统消息：聊天页居中弱化展示、不出普通长按菜单、本地不计未读（与服务端口径一致）。
 * 判定顺序：`message_type=system` → 部件 extra 的群公告 `system_event`（action 未知时仍居中展示原文）→
 * 好友通过固定中文句式 → 无类型旧缓存行按群公告西语句式回退。
 */
val ChatMessage.isSystemNotice: Boolean
    get() =
        isSystemType ||
            systemEvent?.event == GROUP_ANNOUNCEMENT_SYSTEM_EVENT ||
            isFriendAcceptedNotice(text) ||
            (allowsAnnouncementSentenceFallback && groupAnnouncementNotice(text, systemEvent) != null)

/** 识别出的群公告变更提示；明确的普通消息（非 system 且无 extra）不按句式猜测。 */
val ChatMessage.groupAnnouncement: GroupAnnouncementNotice?
    get() =
        if (systemEvent == null && !allowsAnnouncementSentenceFallback) null else groupAnnouncementNotice(text, systemEvent)

/** 群公告“已更新”系统消息后显示可点的“查看”入口；删除、未知 action 或非群聊不显示。 */
fun showsGroupAnnouncementViewAction(message: ChatMessage, roomType: ChatRoomType): Boolean =
    roomType == ChatRoomType.Group &&
        !message.isDeleted &&
        message.groupAnnouncement?.action == GroupAnnouncementAction.Updated

/** 引用卡片等无 parts 上下文中过滤附件占位摘要。 */
fun String.withoutAttachmentPlaceholders(): String =
    localizeSystemMessage(trim()).orEmpty()
        .split(Regex("\\s+"))
        .filterNot { it in attachmentPlaceholderTokens }
        .joinToString(" ")

@Serializable
data class MessageReactionSummary(
    @SerialName("reaction_key")
    val reactionKey: String,
    val count: Long,
    @SerialName("has_self")
    val hasSelf: Boolean = false,
)
