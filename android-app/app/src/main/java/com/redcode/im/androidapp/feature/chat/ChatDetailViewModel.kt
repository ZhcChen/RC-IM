package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.foundation.text.input.setTextAndPlaceCursorAtEnd
import androidx.compose.runtime.snapshotFlow
import androidx.compose.runtime.snapshots.Snapshot
import androidx.compose.ui.text.TextRange
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.network.networkErrorPresentation
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.acceptsReactions
import com.redcode.im.androidapp.core.model.ChatRoomPreferences
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.GroupAnnouncement
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessageSticker
import com.redcode.im.androidapp.data.linkpreview.LinkPreviewRepository
import com.redcode.im.androidapp.data.linkpreview.LinkPreviewResolution
import com.redcode.im.androidapp.data.linkpreview.UnavailableLinkPreviewRepository
import com.redcode.im.androidapp.feature.chat.v4.V4LinkPreviewDraft
import com.redcode.im.androidapp.feature.chat.v4.v4LinkPreviewTokenForSend
import com.redcode.im.androidapp.feature.chat.v4.v4NextLinkPreviewDraft
import com.redcode.im.androidapp.feature.chat.v4.v4StickerKey
import com.redcode.im.androidapp.feature.chat.v4.v4UpdateRecents
import com.redcode.im.androidapp.ui.v4.V4ComposerRecentsStore
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.core.model.attachmentFileName
import com.redcode.im.androidapp.core.model.chatBackgroundOptions
import com.redcode.im.androidapp.core.model.redCodeBuiltInEmoji
import com.redcode.im.androidapp.core.model.redCodeDefaultStickerPacks
import com.redcode.im.androidapp.core.model.visibleText
import com.redcode.im.androidapp.core.model.pollId
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.orderMessages
import com.redcode.im.androidapp.data.chat.isPeerAccountDeletedInChain
import com.redcode.im.androidapp.data.chat.MESSAGE_CONTEXT_LIMIT
import com.redcode.im.androidapp.data.chat.MessageUnavailableException
import com.redcode.im.androidapp.data.chat.withAttachmentLocalPath
import com.redcode.im.androidapp.data.chat.PendingAcceptanceResult
import com.redcode.im.androidapp.data.chat.PendingAttachmentAcceptanceUnknownException
import com.redcode.im.androidapp.data.chat.PendingAttachmentReconciliation
import com.redcode.im.androidapp.data.emoji.EmojiRepository
import com.redcode.im.androidapp.data.preferences.ChatPreferenceStore
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.data.settings.SettingsRepository
import com.redcode.im.androidapp.data.preferences.TranslationConsentStore
import com.redcode.im.androidapp.data.translation.TranslationFailureKind
import com.redcode.im.androidapp.data.translation.TranslationLanguage
import com.redcode.im.androidapp.data.translation.TranslationRepository
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import com.redcode.im.androidapp.ui.i18n.serverMessageRes
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.asStateFlow
import com.redcode.im.androidapp.core.model.presentRetained
import com.redcode.im.androidapp.data.chat.toDomain
import com.redcode.im.androidapp.data.entitlements.AccountEntitlements
import com.redcode.im.androidapp.data.chat.editMessageWithOriginal
import com.redcode.im.androidapp.data.chat.sendAttachmentReferenceWithOriginal
import com.redcode.im.androidapp.data.chat.sendLinkPreviewWithOriginal
import com.redcode.im.androidapp.data.chat.sendTextWithOriginal
import com.redcode.im.androidapp.data.chat.uploadAttachmentWithOriginal
import com.redcode.im.androidapp.data.usersettings.TranslateLanguages
import com.redcode.im.androidapp.data.uploads.UploadPolicyRepository
import com.redcode.im.androidapp.data.uploads.UploadPolicy
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.atomic.AtomicReference
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.debounce
import kotlinx.coroutines.flow.filterNotNull
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.flow.onStart
import kotlinx.coroutines.flow.transformLatest
import kotlinx.coroutines.delay
import kotlinx.coroutines.async
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.conflate
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.coroutineScope
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.data.chat.ChatReadPosition
import com.redcode.im.androidapp.data.chat.ReadWatermark
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull

/** 015 FR-021：视口已读上报的节流间隔（规格 300–500ms）。 */
internal const val VIEWPORT_READ_THROTTLE_MS = 400L

/** 视口已读上报结果。 */
internal enum class ViewportReadResult { Reported, Skipped, Failed }

/** 视口已读失败后的重试间隔：1s、2s、4s … 至多 30s。 */
internal fun viewportReadRetryDelayMs(attempt: Int): Long = (1_000L shl (attempt - 1).coerceIn(0, 5)).coerceAtMost(30_000L)

/**
 * 024 FR-007：结合服务端阅读位置与刷新后的本地消息校验打开会话时的最早未读 @。
 * - `unreadCount <= 0` 时一定不保留；
 * - 有水位时，若候选与 `lastReadMessageId` 相同、对应消息已不晚于水位或已删除，均过滤为 null。
 */
internal fun resolveOpenMentionMessageId(
    candidateMentionId: String?,
    position: ChatReadPosition,
    messages: List<ChatMessage>,
): String? {
    val mentionId = candidateMentionId?.takeIf { it.isNotBlank() } ?: return null
    if (position.unreadCount <= 0) return null
    val lastReadAt = position.lastReadAt ?: return mentionId
    if (position.lastReadMessageId != null && mentionId == position.lastReadMessageId) return null
    val mentionMessage = messages.firstOrNull { it.id == mentionId } ?: return mentionId
    if (mentionMessage.isDeleted || !ReadWatermark.isAfter(mentionMessage, lastReadAt, position.lastReadMessageId)) return null
    return mentionId
}

/** 打开会话时等待本地会话摘要（用于首屏页大小）的上限；超时按默认页大小。 */
private const val INITIAL_SUMMARY_WAIT_MS = 300L

/** 输入框草稿写盘防抖：停顿这么久才写一次，离开会话时立即补写。 */
private const val DRAFT_PERSIST_DEBOUNCE_MS = 400L

/**
 * 往上翻时每次补的更早历史条数。本机只缓存最近一段，更早的每页都走网络（到生产环境约 0.5–0.8 秒）：
 * 一页 100 条约等于连续快速上甩两三下的距离，配合提前预加载，正常翻看不会停在已加载内容的顶端等待。
 */
internal const val OLDER_HISTORY_PAGE_SIZE = 100

/**
 * 015 FR-020：首屏页大小＝未读数 + 20 条上文，至少 100，至多 200（服务端单页上限）。
 * 下限原为 50；提到 100 是为了刚打开就往上甩时，第一页更早历史还没回来也有两三屏可看（同一次刷新多带些，不增加请求）。
 */
internal fun initialMessagePageSize(unreadCount: Int): Int = (unreadCount.coerceAtLeast(0) + 20).coerceIn(100, 200)

enum class VoiceMessageTranscriptPhase {
    Idle,
    LoadingAudio,
    DownloadingModel,
    Transcribing,
    Success,
    Error,
}

data class VoiceMessageTranscriptState(
    val phase: VoiceMessageTranscriptPhase = VoiceMessageTranscriptPhase.Idle,
    val progress: Float = 0f,
    val packLabel: String? = null,
    val text: String? = null,
    val expanded: Boolean = false,
    val errorMessage: String? = null,
)

data class ChatDetailFormState(
    val draft: String = "",
    val draftInputRevision: Long = 0,
    val errorMessage: String? = null,
    // 非空时界面用该本地化资源替换 errorMessage（例如置顶权限被拒）。
    @androidx.annotation.StringRes val errorMessageRes: Int? = null,
    // Distinguish successive failures even when their diagnostic text is identical.
    val errorToken: Any? = null,
    val networkError: com.redcode.im.androidapp.network.NetworkErrorPresentation? = null,
    val sendProgress: Map<String, Float> = emptyMap(),
    val isInitialMessagesLoading: Boolean = true,
    val initialMessagesError: String? = null,
    val isLoadingOlder: Boolean = false,
    val hasOlderMessages: Boolean = true,
    val quotedMessage: ChatMessage? = null,
    val searchQuery: String = "",
    val searchResults: List<ChatMessage> = emptyList(),
    val isSearching: Boolean = false,
    val highlightedMessageId: String? = null,
    val isUploadingAttachment: Boolean = false,
    val uncertainAttachmentId: String? = null,
    val isReconcilingAttachment: Boolean = false,
    val attachmentCacheStatus: Map<String, String> = emptyMap(),
    val audioPlaybackStatus: Map<String, AudioPlaybackState> = emptyMap(),
    val favoritedMessageIds: Set<String> = emptySet(),
    val isClearingHistory: Boolean = false,
    val canClearHistory: Boolean = false,
    val isForwarding: Boolean = false,
    val isEmojiPanelVisible: Boolean = false,
    val isStickerPanelVisible: Boolean = false,
    val isLoadingStickers: Boolean = false,
    val stickerPacks: List<StickerPack> = redCodeDefaultStickerPacks,
    val editingMessageId: String? = null,
    val editDraft: String = "",
    val announcement: GroupAnnouncement? = null,
    val voiceTranscription: VoiceTranscriptionState = VoiceTranscriptionState(),
    val voiceMessageTranscripts: Map<String, VoiceMessageTranscriptState> = emptyMap(),
    // 服务端置顶列表（最近置顶在前）；null 表示尚未取到或服务端不支持，回退到已加载消息。
    val serverPinnedMessages: List<ChatMessage>? = null,
    // 每次定位请求递增，界面据此重复滚动到同一条消息。
    val highlightRequest: Long = 0,
    val contextWindow: MessageContextWindow? = null,
    val isJumpingToMessage: Boolean = false,
    val scrollToLatestRequest: Long = 0,
    /** 015 FR-020：本次打开时的阅读位置（服务端未读数 + 水位；取不到时为本地未读数、无水位），首屏定位后不再变。 */
    val initialReadPosition: com.redcode.im.androidapp.data.chat.ChatReadPosition? = null,
    /** 首屏刷新后本地最新一条消息 id：界面等时间线里出现它再定位第一条未读。 */
    val initialTimelineLatestId: String? = null,
)

/**
 * 跳到本地未加载的消息时展示的“上下文窗口”（从旧到新）。只存在于聊天页内存，不写本地消息缓存，
 * 因为它与缓存中的连续历史之间可能有缺口。[joinedLive] 表示窗口已与缓存（最新消息所在的连续段）重叠，
 * 此时时间线展示“窗口 ∪ 缓存”，等价于一段连续历史。
 */
data class MessageContextWindow(
    val id: Long,
    val anchorId: String,
    val messages: List<ChatMessage>,
    val hasOlder: Boolean,
    val hasNewer: Boolean,
    val joinedLive: Boolean,
    val isLoadingOlder: Boolean = false,
    val isLoadingNewer: Boolean = false,
    val revision: Long = 0,
)

/** 019：时间线里插入的对方操作提示（本地合成的系统消息，id 前缀固定，不上报已读、不进菜单）。 */
internal const val PEER_EVENT_NOTICE_PREFIX = "peer-event-"

/**
 * 019 FR-011：把私聊对方的操作记录（对方清空聊天记录 / 删除聊天记录 / 删除你）按时间插入时间线，显示为居中提示。
 * 只插入不早于已加载最早一条消息的记录（更早的随翻页出现），避免提示堆在顶部错位。
 */
internal fun withPeerEventNotices(
    messages: List<ChatMessage>,
    events: List<com.redcode.im.androidapp.data.chat.PeerEvent>,
    roomId: String,
): List<ChatMessage> {
    if (events.isEmpty()) return messages
    val earliest = messages.minOfOrNull { it.createdAt }
    val notices =
        events
            .filter { earliest == null || !it.at.isBefore(earliest) }
            .map { event ->
                val text =
                    AppText.string(
                        when (event.kind) {
                            com.redcode.im.androidapp.data.chat.PeerEventKind.HistoryCleared -> R.string.v4_019c_retained_peer_cleared
                            com.redcode.im.androidapp.data.chat.PeerEventKind.ChatDeleted -> R.string.v4_019c_retained_peer_deleted
                            com.redcode.im.androidapp.data.chat.PeerEventKind.FriendRemoved -> R.string.v4_019c_peer_removed_you
                        },
                    )
                ChatMessage(
                    id = "$PEER_EVENT_NOTICE_PREFIX${event.kind.wire}-${event.at.toEpochMilli()}",
                    roomId = roomId,
                    senderId = "",
                    senderName = "",
                    text = text,
                    status = MessageStatus.Sent,
                    createdAt = event.at,
                    messageType = "system",
                )
            }
    if (notices.isEmpty()) return messages
    return orderMessages(messages + notices)
}

/** 上下文窗口模式下的时间线：窗口消息优先取缓存中的最新版本；与缓存重叠后并入缓存。 */
internal fun mergeContextTimeline(window: MessageContextWindow, live: List<ChatMessage>): List<ChatMessage> {
    val liveById = live.associateBy { it.id }
    val base = window.messages.map { liveById[it.id] ?: it }
    if (!window.joinedLive) return base
    val merged = LinkedHashMap<String, ChatMessage>()
    base.forEach { merged[it.id] = it }
    live.forEach { merged[it.id] = it }
    return orderMessages(merged.values.toList())
}

/**
 * 置顶栏数据：有服务端列表时以其为准（内容取缓存中的最新版本，已删除的剔除）；
 * 否则回退到已加载消息中的置顶，按置顶时间倒序。
 */
internal fun resolvePinnedMessages(server: List<ChatMessage>?, live: List<ChatMessage>): List<ChatMessage> {
    if (server == null) {
        return live
            .filter { it.isPinned && !it.isDeleted }
            .sortedWith(compareByDescending<ChatMessage> { it.pinnedAt ?: it.createdAt }.thenByDescending { it.createdAt })
    }
    val liveById = live.associateBy { it.id }
    return server.mapNotNull { pinned ->
        val cached = liveById[pinned.id]
        when {
            cached == null -> pinned
            cached.isDeleted -> null
            else -> cached.copy(isPinned = true, pinnedAt = pinned.pinnedAt ?: cached.pinnedAt, pinnedBy = pinned.pinnedBy ?: cached.pinnedBy)
        }
    }
}

private fun ChatDetailFormState.withDraft(value: String): ChatDetailFormState =
    if (draft == value) this else copy(draft = value, draftInputRevision = draftInputRevision + 1)

internal fun composerSendAllowed(composition: TextRange?, attachmentBusy: Boolean, closed: Boolean): Boolean =
    composition == null && !attachmentBusy && !closed

private enum class AttachmentHandoffState { Accepted, Unknown }

data class AttachmentSendDraftSnapshot internal constructor(
    val text: String,
    internal val quoteId: String?,
    internal val revision: Long,
    internal val editRevision: Long,
)

enum class VoiceTranscriptionPhase {
    Idle,
    PreparingModel,
    Transcribing,
    Success,
    Error,
}

data class VoiceTranscriptionState(
    val phase: VoiceTranscriptionPhase = VoiceTranscriptionPhase.Idle,
    val progress: Float? = null,
    val message: String? = null,
    val text: String? = null,
)

data class ChatDetailUiState(
    val messages: List<ChatMessage> = emptyList(),
    val draft: String = "",
    val draftInputRevision: Long = 0,
    val errorMessage: String? = null,
    @androidx.annotation.StringRes val errorMessageRes: Int? = null,
    val networkError: com.redcode.im.androidapp.network.NetworkErrorPresentation? = null,
    val sendProgress: Map<String, Float> = emptyMap(),
    val isInitialMessagesLoading: Boolean = true,
    val initialMessagesError: String? = null,
    val isLoadingOlder: Boolean = false,
    val hasOlderMessages: Boolean = true,
    val quotedMessage: ChatMessage? = null,
    val searchQuery: String = "",
    val searchResults: List<ChatMessage> = emptyList(),
    val isSearching: Boolean = false,
    val highlightedMessageId: String? = null,
    val isUploadingAttachment: Boolean = false,
    val uncertainAttachmentId: String? = null,
    val isReconcilingAttachment: Boolean = false,
    val attachmentCacheStatus: Map<String, String> = emptyMap(),
    val audioPlaybackStatus: Map<String, AudioPlaybackState> = emptyMap(),
    val favoritedMessageIds: Set<String> = emptySet(),
    val isClearingHistory: Boolean = false,
    val canClearHistory: Boolean = false,
    val isForwarding: Boolean = false,
    val isEmojiPanelVisible: Boolean = false,
    val isStickerPanelVisible: Boolean = false,
    val isLoadingStickers: Boolean = false,
    val builtInEmoji: List<String> = redCodeBuiltInEmoji,
    val stickerPacks: List<StickerPack> = redCodeDefaultStickerPacks,
    val chatPreferences: ChatRoomPreferences = ChatRoomPreferences(),
    val editingMessageId: String? = null,
    val editDraft: String = "",
    val announcement: GroupAnnouncement? = null,
    val voiceTranscription: VoiceTranscriptionState = VoiceTranscriptionState(),
    val voiceMessageTranscripts: Map<String, VoiceMessageTranscriptState> = emptyMap(),
    val asrEnabled: Boolean = true,
    val translation: TranslationUiState = TranslationUiState(),
    // 群聊置顶权限输入：当前用户群角色与群设置开关（私聊/收藏夹不使用）。
    val myGroupRole: GroupMemberRole = GroupMemberRole.Member,
    val memberCanPinMessages: Boolean = false,
    val memberCanCreatePolls: Boolean = false,
    /** 群设置 member_can_contact_admins：普通成员可点群主/管理员头像直接私聊。 */
    val memberCanContactAdmins: Boolean = false,
    /** 群成员快照（点头像联系时按 senderId 查角色/头像）；私聊为空。 */
    val groupMembers: List<com.redcode.im.androidapp.core.model.RoomMember> = emptyList(),
    val groupOwnerId: String? = null,
    /** 011 T044 / T045：群聊输入栏不可发送的原因（已被移出 / 全员禁言 / 本人被禁言）；null 为可发送。 */
    val groupComposerBlock: GroupComposerBlock? = null,
    /** 置顶消息，最近置顶在前；首项即置顶栏展示的消息。 */
    val pinnedMessages: List<ChatMessage> = emptyList(),
    val highlightRequest: Long = 0,
    /** 正在查看定位得到的上下文窗口（非最新消息段）；界面提供“回到最新”。 */
    val isViewingMessageContext: Boolean = false,
    /** 上下文窗口已与最新消息所在的连续段接上：内容就是最新的一段，不再需要“回到最新”。 */
    val isContextJoinedLive: Boolean = false,
    val hasNewerContextMessages: Boolean = false,
    val isLoadingNewerContext: Boolean = false,
    /** 时间线数据源标识；变化时界面立即替换列表快照，不走远端批处理延迟。 */
    val timelineSourceKey: String = "live",
    val isJumpingToMessage: Boolean = false,
    val scrollToLatestRequest: Long = 0,
    /** 015 FR-020：本次打开时的阅读位置，界面据此定位第一条未读并固定“未读消息”分隔条。 */
    val initialReadPosition: com.redcode.im.androidapp.data.chat.ChatReadPosition? = null,
    /** 首屏刷新后本地最新一条消息 id（等它进入时间线再定位，复核 #1）。 */
    val initialTimelineLatestId: String? = null,
    /** 正在输入的对方（按开始输入先后）；标题下显示“正在输入…”，群聊再加名字。 */
    val typingUserIds: List<String> = emptyList(),
)

/** 本人在群里的角色：群主以 ownerId 为准，其次管理员列表，最后成员列表里的 role（与管理页 `V4GroupPermissions.viewerRole` 一致）。 */
internal fun groupViewerRole(
    currentUserId: String,
    ownerId: String?,
    adminIds: Set<String>,
    members: List<com.redcode.im.androidapp.core.model.RoomMember>,
): GroupMemberRole =
    when {
        currentUserId.isNotBlank() && ownerId == currentUserId -> GroupMemberRole.Owner
        currentUserId in adminIds -> GroupMemberRole.Admin
        else -> GroupMemberRole.fromWire(members.firstOrNull { it.userId == currentUserId }?.role)
    }

/** 把管理员列表里的人在成员快照里标成 admin（仅提升 role 为空 / member 的行，不改群主），供点头像联系等按目标角色判定的地方使用。 */
internal fun mergeAdminRoles(
    members: List<com.redcode.im.androidapp.core.model.RoomMember>,
    adminIds: Set<String>,
): List<com.redcode.im.androidapp.core.model.RoomMember> =
    if (adminIds.isEmpty()) {
        members
    } else {
        members.map { member ->
            if (member.userId in adminIds && GroupMemberRole.fromWire(member.role) == GroupMemberRole.Member) member.copy(role = "admin") else member
        }
    }

private data class ChatDetailLiveInputs(
    val pin: GroupPermissionInputs,
    val removed: Boolean,
    val typing: List<String>,
    val asrEnabled: Boolean,
)

private data class PermissionSource(
    val rooms: List<RoomInfo>,
    val members: List<com.redcode.im.androidapp.core.model.RoomMember>,
    val settings: com.redcode.im.androidapp.core.model.GroupSettingsSnapshot?,
    val admins: Set<String>,
)

/** 群聊权限判定输入（角色 + 群设置开关 + 群主）。 */
internal data class GroupPermissionInputs(
    val role: GroupMemberRole = GroupMemberRole.Member,
    val memberCanPin: Boolean = false,
    val memberCanCreatePolls: Boolean = false,
    val memberCanContactAdmins: Boolean = false,
    val members: List<com.redcode.im.androidapp.core.model.RoomMember> = emptyList(),
    val ownerId: String? = null,
    /** 群设置全员禁言生效中（未到期）。 */
    val globalMuteActive: Boolean = false,
    /** 本人被单独禁言且未到期（群设置 `my_mute`）。 */
    val selfMuted: Boolean = false,
)

/** 群聊输入栏不可发送的原因（011 T044 / T045）。 */
enum class GroupComposerBlock {
    /** 本人已被移出群（WS `group_member_changed` kicked 指向自己）。 */
    RemovedFromGroup,

    /** 全员禁言，本人不是群主 / 管理员。 */
    GlobalMute,

    /** 本人被单独禁言。 */
    SelfMuted,
    ;

    companion object {
        /** 服务端裁决口径（`handlers/message.rs` `ensure_group_message_permissions`）：单独禁言对所有人生效，全员禁言豁免群主与管理员。 */
        fun resolve(removed: Boolean, role: GroupMemberRole, globalMuteActive: Boolean, selfMuted: Boolean): GroupComposerBlock? =
            when {
                removed -> RemovedFromGroup
                selfMuted -> SelfMuted
                globalMuteActive && !role.isManager -> GlobalMute
                else -> null
            }

        /** 未设截止时间为永久；截止时间已过视为不生效（服务端到期自动解除）。 */
        fun isActive(enabled: Boolean, until: java.time.Instant?, now: java.time.Instant = java.time.Instant.now()): Boolean =
            enabled && (until == null || until.isAfter(now))

        /**
         * 仍在生效的限时禁言里最早的截止时间；到点需要重算输入栏（服务端到期自动解除，不一定推送事件）。
         * 永久禁言或都已过期返回 null。
         */
        fun nextExpiry(settings: com.redcode.im.androidapp.core.model.GroupSettingsSnapshot?, now: java.time.Instant): java.time.Instant? =
            listOfNotNull(
                settings?.settings?.globalMuteUntil?.takeIf { settings.settings.globalMuteEnabled },
                settings?.myMute?.muteUntil?.takeIf { settings.myMute?.isMuted == true },
            ).filter { it.isAfter(now) }.minOrNull()

        /** 服务端“不是该群成员”（`handlers/room.rs` get_room / list_members：403 / 40301）。 */
        fun isNotMemberRejection(error: Throwable): Boolean {
            val failure = error as? com.redcode.im.androidapp.network.NetworkFailure ?: return false
            return failure.statusCode == 403 && failure.code == 40301
        }
    }
}

private const val CONTEXT_PAGE_LIMIT = 30

// 权限类错误（置顶/撤回被拒）的兜底占位；errorMessage 仍为该值时界面改用 errorMessageRes 本地化资源。
private const val PIN_DENIED_FALLBACK = "没有置顶消息的权限"

class ChatDetailViewModel(
    private val chatRepository: ChatRepository,
    private val roomId: String,
    private val currentUserId: String,
    private val currentUserName: String,
    private val audioPlaybackController: AudioPlaybackController = NoopAudioPlaybackController,
    private val chatPreferenceStore: ChatPreferenceStore = InMemoryUserPreferenceStore(),
    private val emojiRepository: EmojiRepository? = null,
    private val uploadPolicyRepository: UploadPolicyRepository? = null,
    private val roomRepository: RoomRepository? = null,
    private val voiceTranscriber: VoiceTranscriber = UnavailableVoiceTranscriber,
    private val voiceTranscriptCacheStore: VoiceTranscriptCacheStore = InMemoryVoiceTranscriptCacheStore(),
    private val settingsRepository: SettingsRepository? = null,
    val pollRepository: com.redcode.im.androidapp.data.polls.PollRepository? = null,
    private val translationRepository: TranslationRepository? = null,
    private val translationConsentStore: TranslationConsentStore? = null,
    /** 上传进度/取消/保活总线；气泡只订阅自己那一项。 */
    val uploadProgressHub: com.redcode.im.androidapp.data.upload.UploadProgressHub =
        com.redcode.im.androidapp.data.upload.UploadProgressHub.shared,
    /**
     * 附件上传所在作用域。传入应用级作用域后，离开聊天页（VM 关闭）不会中断上传；
     * 缺省使用 viewModelScope（旧行为，单测使用）。
     */
    private val uploadScope: kotlinx.coroutines.CoroutineScope? = null,
    /** 011 FR-022：链接预览（v3 服务端或无服务端时为不支持，静默降级）。 */
    private val linkPreviewRepository: LinkPreviewRepository = UnavailableLinkPreviewRepository,
    /** 011 T044 / T045：群实时事件（公告更新、本人被移出）；成员 / 群主 / 设置经房间仓储 Flow 自动更新。 */
    groupSignals: Flow<com.redcode.im.androidapp.realtime.GroupRealtimeSignal> =
        com.redcode.im.androidapp.realtime.GroupRealtimeSignals.events,
    /** 当前时间（禁言到期重算用；单测注入虚拟时钟）。 */
    private val clock: () -> java.time.Instant = java.time.Instant::now,
    /** 对方“正在输入”（WS `typing_update`）。 */
    typingUpdates: Flow<com.redcode.im.androidapp.realtime.TypingUpdate> = com.redcode.im.androidapp.realtime.TypingSignals.events,
    /** 本人输入状态上报通道（返回是否已交给连接）；缺省不上报。 */
    private val typingSender: (roomId: String, isTyping: Boolean) -> Boolean = { _, _ -> false },
    /** 隐私开关“输入状态”；关闭时不上报。读到第一个值之前按关闭处理。 */
    typingEnabled: Flow<Boolean> = kotlinx.coroutines.flow.flowOf(true),
    /** WS 每次鉴权成功：服务端的输入状态已随旧连接重置，本机收尾并清空对方的输入状态。 */
    typingReconnects: Flow<Unit> = kotlinx.coroutines.flow.emptyFlow(),
    /** 账号设置（接收自动翻译、保留原文等）；未读到时为 null。 */
    userSettings: Flow<com.redcode.im.androidapp.data.usersettings.UserSettings?> = kotlinx.coroutines.flow.flowOf(null),
    /** 输入框草稿的本机持久化（按账号 + 会话）；缺省不持久化（旧行为，单测使用）。 */
    private val draftStore: com.redcode.im.androidapp.data.chat.ChatDraftStore? = null,
    /** 草稿写盘防抖（输入停顿多久后写一次）。 */
    private val draftDebounceMs: Long = DRAFT_PERSIST_DEBOUNCE_MS,
    /** 当前账号仍在线时才写草稿：退出登录清空草稿后，随页面关闭补写的文字不能再落盘。 */
    private val draftWriteAllowed: () -> Boolean = { true },
    /** 离开会话补写草稿所在的调度器（单测注入测试调度器以便确定性等待）。 */
    draftFlushDispatcher: kotlinx.coroutines.CoroutineDispatcher = Dispatchers.IO,
) : ViewModel() {
    private val attachmentScope: kotlinx.coroutines.CoroutineScope
        get() = uploadScope ?: viewModelScope

    /** 当前附件是否会被 E2EE 整体加密（选取文件时据此应用 E2EE 大小上限）。 */
    fun uploadsEncrypted(): Boolean = chatRepository.uploadsEncrypted()

    /** 气泡上的“取消”：按消息 id 取消对应上传（可跨 VM 实例，例如离开再进入聊天页之后）。 */
    fun cancelUpload(messageId: String) {
        if (!uploadProgressHub.cancel(messageId)) cancelAttachmentUpload()
    }

    private val translation =
        MessageTranslationController(
            repository = translationRepository,
            consentStore = translationConsentStore,
            scope = viewModelScope,
            // 全局 E2EE 下服务端拒绝云翻译：客户端也不提供入口、不发请求。
            isEndToEndEncrypted = { settingsRepository?.settings?.value?.messageRuntime?.isE2ee == true },
        )

    val composerState = TextFieldState()

    // 草稿持久化：打开会话时先恢复，恢复完成（[draftReady]）后才写盘，避免把尚未读回的草稿当成“空输入”覆盖掉。
    private val draftMutex = Mutex()
    @Volatile private var persistedDraft: String? = null
    @Volatile private var draftReady = false
    private val draftFlushScope = CoroutineScope(SupervisorJob() + draftFlushDispatcher)
    private val formState = MutableStateFlow(ChatDetailFormState())

    @Volatile private var userSettingsNow: com.redcode.im.androidapp.data.usersettings.UserSettings? = null
    private val sendTranslationOptionalOn = MutableStateFlow(false)
    private val sendTranslationBusy = MutableStateFlow(false)
    private val sendTranslationFailure = MutableStateFlow<com.redcode.im.androidapp.data.translation.TranslationFailureKind?>(null)
    private val sendTranslationDisclosure = MutableStateFlow(false)
    private var sendTranslationJob: Job? = null

    /** “译到输入框”后暂存的原文（输入框里是填入的译文）；输入框被清空或大改即丢弃，见 [TranslateToInputPolicy]。 */
    @Volatile private var translateStash: TranslateToInputStash? = null
    private val stashActive = MutableStateFlow(false)

    /** 首次使用说明确认后要继续的那次发送（文字发送 / 编辑）；附件、转发附言不自动重发，确认后用户再点发送。 */
    private var disclosureResume: (() -> Unit)? = null

    private val typingEnabledNow = AtomicBoolean(false)
    private val typingReporter =
        TypingReporter(
            scope = viewModelScope,
            isEnabled = typingEnabledNow::get,
            send = { typing -> typingSender(roomId, typing) },
            clock = { clock().toEpochMilli() },
        )
    private val peerTyping = PeerTypingTracker(viewModelScope, roomId, currentUserId)

    /** 程序化写入输入框的文字（草稿恢复、发送后清空）：不当作用户输入上报“正在输入”。 */
    @Volatile private var programmaticComposerText: String? = null

    private val peerAccountDeletedBySendState = MutableStateFlow(false)

    /**
     * 019 FR-015 / T045：会话打开期间对方注销——发送被拒（403/40306）后界面立即切到“对方已注销账号”禁用态，
     * 不必等好友 / 会话列表刷新。
     */
    val peerAccountDeletedBySend: StateFlow<Boolean> = peerAccountDeletedBySendState.asStateFlow()

    private fun notePeerAccountDeleted(error: Throwable) {
        if (error.isPeerAccountDeletedInChain()) peerAccountDeletedBySendState.value = true
    }

    /** 019：私聊对方的操作记录（对方清空 / 删除聊天 / 删除你），开通 `chat.peer_history_view` 时在时间线插入提示。 */
    private val _peerEvents = MutableStateFlow<List<com.redcode.im.androidapp.data.chat.PeerEvent>>(emptyList())
    val peerEvents: StateFlow<List<com.redcode.im.androidapp.data.chat.PeerEvent>> = _peerEvents.asStateFlow()

    /** 011 T049：对方已删除你（`/rooms/{id}/peer-events` 的 `removed_by_peer`，仅开通 `chat.peer_history_view` 时读取）。 */
    private val _peerRemovedYou = MutableStateFlow(false)
    val peerRemovedYou: StateFlow<Boolean> = _peerRemovedYou.asStateFlow()
    private val composerEditRevision = AtomicLong()
    private val composerStateObjects = mutableSetOf<Any>()
    private val composerObserver = run {
        Snapshot.observe(readObserver = { composerStateObjects.add(it) }, writeObserver = null) {
            composerState.text
        }
        Snapshot.registerApplyObserver { changed, _ ->
            if (changed.any { it in composerStateObjects }) composerEditRevision.incrementAndGet()
        }
    }
    private val autoDownloadInFlight = mutableSetOf<String>()
    private val attachmentCacheLocks = mutableMapOf<String, Mutex>()
    private val activeUploadMessageIds = mutableSetOf<String>()
    private val lastUploadProgress = mutableMapOf<String, Float>()
    private var transcriptionJob: Job? = null
    private var pendingEmojiJob: Job? = null
    private var pendingEmoji = ""
    private var preparingPastedImage = false
    private data class UncertainAttachment(
        val messageId: String,
        val onAccepted: () -> Unit,
        val onNotAccepted: () -> Unit,
    )
    private val uncertainAttachment = AtomicReference<UncertainAttachment?>(null)
    private val reconcilingAttachment = AtomicBoolean(false)
    private val closed = AtomicBoolean(false)
    private val pollModeVerified = MutableStateFlow(false)
    private var pollModeJob: Job? = null
    private var initialRefreshStarted = false

    /** 本会话的实时摘要（未读数、标为未读）：跳到底部按钮的角标与视口已读的去重依据。 */
    val liveSummary: StateFlow<ChatSummary?> =
        chatRepository.chats
            .map { chats -> chats.firstOrNull { it.roomId == roomId } }
            .distinctUntilChanged()
            .stateIn(viewModelScope, SharingStarted.Eagerly, null)

    /**
     * 已上报（或打开时服务端给出）的本人水位 `(created_at, id)`：视口已读只在越过它时上报，避免停在历史里来回滚动重复请求。
     * 只前进不后退；只在主线程（viewModelScope / 界面收集）读写。
     */
    private var readBaseline: Pair<java.time.Instant, String?>? = null
    private var jumpJob: Job? = null
    private var pinnedRefreshJob: Job? = null
    @Volatile private var pinnedEndpointSupported = true
    private val contextWindowIds = AtomicLong()
    private val roomLifecycleMutex = Mutex()
    private val textSendMutex = Mutex()
    private var draftRevision = 0L
    private data class RecoveredDraft(val messageId: String, val revision: Long, val editRevision: Long, val text: String, val quoteId: String?, val errorToken: Any?)
    private var recoveredDraft: RecoveredDraft? = null
    private var roomActivated = false
    private var audioPlaybackJob: Job? = null
    private var audioPlaybackGeneration = 0L
    private val voiceMessageTranscribeJobs = mutableMapOf<String, Job>()
    private val roomCleanupScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val chatPreferences =
        chatPreferenceStore.chatPreferences(roomId)
            .stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), ChatRoomPreferences())
    private val roomInfo =
        (roomRepository?.rooms
            ?: flowOf(emptyList()))
            .map { rooms -> rooms.firstOrNull { it.id == roomId } }
            .stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), null)
    /** 管理员列表（`/rooms/{id}/admins`）的用户 id：成员列表的 role 可能没有标出管理员，与管理页一样合并后再算角色。 */
    private val adminIds = MutableStateFlow<Set<String>>(emptySet())
    @OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
    private val pinPermissionInputs: Flow<GroupPermissionInputs> =
        if (roomRepository == null) {
            flowOf(GroupPermissionInputs())
        } else {
            combine(roomRepository.rooms, roomRepository.members(roomId), roomRepository.settings(roomId), adminIds) { rooms, members, settings, admins ->
                PermissionSource(rooms, mergeAdminRoles(members, admins), settings, admins)
            }.transformLatest { (rooms, members, settings, admins) ->
                // 011 审查 #8：限时禁言到期时服务端自动解除但不一定推送，按最早截止时间到点重算一次输入栏。
                while (true) {
                    val now = clock()
                    emit(permissionInputs(rooms, members, settings, admins, now))
                    val next = GroupComposerBlock.nextExpiry(settings, now) ?: break
                    delay(java.time.Duration.between(now, next).toMillis().coerceAtLeast(1L))
                }
            }
        }

    private fun permissionInputs(
        rooms: List<RoomInfo>,
        members: List<com.redcode.im.androidapp.core.model.RoomMember>,
        settings: com.redcode.im.androidapp.core.model.GroupSettingsSnapshot?,
        admins: Set<String>,
        now: java.time.Instant,
    ): GroupPermissionInputs {
        val ownerId = rooms.firstOrNull { it.id == roomId }?.ownerId
        val role = groupViewerRole(currentUserId, ownerId, admins, members)
        return GroupPermissionInputs(
            role = role,
            memberCanPin = settings?.settings?.memberCanPinMessages == true,
            memberCanCreatePolls = settings?.settings?.memberCanCreatePolls == true,
            memberCanContactAdmins = settings?.settings?.memberCanContactAdmins == true,
            members = members,
            ownerId = ownerId ?: members.firstOrNull { it.role.equals("owner", ignoreCase = true) }?.userId,
            globalMuteActive =
                GroupComposerBlock.isActive(settings?.settings?.globalMuteEnabled == true, settings?.settings?.globalMuteUntil, now),
            selfMuted = GroupComposerBlock.isActive(settings?.myMute?.isMuted == true, settings?.myMute?.muteUntil, now),
        )
    }

    /**
     * 011 T044：本人已被移出群，会话进入不可发送态。来源：会话打开期间的 `RemovedSelf` 信号，
     * 或进入会话 / 成员变化 / 群重新出现在列表时向服务端校验（`getRoom` 403 / 40301 = 不是成员）。
     * 服务端校验成功（重新入群）即解除；校验期间又收到移出信号时以信号为准（[membershipGeneration]）。
     */
    private val removedFromGroup = MutableStateFlow(false)
    private val membershipGeneration = AtomicLong()
    private var membershipJob: Job? = null
    private val membershipSubscribedOnce = AtomicBoolean(false)
    val uiState: StateFlow<ChatDetailUiState> =
        combine(
            combine(chatRepository.messages(roomId), AccountEntitlements.flow, _peerEvents) { messages, entitlements, peer ->
                withPeerEventNotices(messages.presentRetained(entitlements), peer.takeIf { entitlements.peerHistoryView }.orEmpty(), roomId)
            },
            formState,
            chatPreferences,
            roomInfo,
            translation.state,
        ) { messages, form, preferences, room, translationState ->
            val window = form.contextWindow
            ChatDetailUiState(
                messages = window?.let { mergeContextTimeline(it, messages).presentRetained(AccountEntitlements.current) } ?: messages,
                pinnedMessages = resolvePinnedMessages(form.serverPinnedMessages, messages),
                highlightRequest = form.highlightRequest,
                isViewingMessageContext = window != null,
                isContextJoinedLive = window?.joinedLive == true,
                hasNewerContextMessages = window?.hasNewer == true,
                isLoadingNewerContext = window?.isLoadingNewer == true,
                timelineSourceKey = window?.let { "context-${it.id}-${it.revision}" } ?: "live",
                isJumpingToMessage = form.isJumpingToMessage,
                scrollToLatestRequest = form.scrollToLatestRequest,
                initialReadPosition = form.initialReadPosition,
                initialTimelineLatestId = form.initialTimelineLatestId,
                draft = form.draft,
                draftInputRevision = form.draftInputRevision,
                errorMessage = form.errorMessage,
                errorMessageRes = form.errorMessageRes.takeIf { form.errorMessage == PIN_DENIED_FALLBACK },
                networkError = form.networkError,
                sendProgress = form.sendProgress,
                isInitialMessagesLoading = form.isInitialMessagesLoading,
                initialMessagesError = form.initialMessagesError,
                isLoadingOlder = window?.isLoadingOlder ?: form.isLoadingOlder,
                hasOlderMessages = window?.hasOlder ?: form.hasOlderMessages,
                quotedMessage = form.quotedMessage,
                searchQuery = form.searchQuery,
                searchResults = form.searchResults,
                isSearching = form.isSearching,
                highlightedMessageId = form.highlightedMessageId,
                isUploadingAttachment = form.isUploadingAttachment,
                uncertainAttachmentId = form.uncertainAttachmentId,
                isReconcilingAttachment = form.isReconcilingAttachment,
                attachmentCacheStatus = form.attachmentCacheStatus,
                audioPlaybackStatus = form.audioPlaybackStatus,
                favoritedMessageIds = form.favoritedMessageIds,
                isClearingHistory = form.isClearingHistory,
                canClearHistory = form.canClearHistory,
                isForwarding = form.isForwarding,
                isEmojiPanelVisible = form.isEmojiPanelVisible,
                isStickerPanelVisible = form.isStickerPanelVisible,
                isLoadingStickers = form.isLoadingStickers,
                stickerPacks = form.stickerPacks,
                chatPreferences = preferences,
                editingMessageId = form.editingMessageId,
                editDraft = form.editDraft,
                announcement = form.announcement,
                voiceTranscription = form.voiceTranscription,
                voiceMessageTranscripts = form.voiceMessageTranscripts,
                translation = translationState,
            )
        }.combine(
            combine(
                pinPermissionInputs,
                removedFromGroup,
                peerTyping.typingUserIds,
                settingsRepository?.settings?.map { it.asrEnabled }?.distinctUntilChanged() ?: flowOf(true),
            ) { pin, removed, typing, asrOn ->
                ChatDetailLiveInputs(pin, removed, typing, asrOn)
            }
                // 聊天页 VM 会被缓存：重新进入（重新订阅）时再向服务端校验一次成员身份（离线期间被踢 / 重新入群）。
                .onStart { if (membershipSubscribedOnce.getAndSet(true)) refreshPinPermission() },
        ) { state, live ->
            state.copy(
                typingUserIds = live.typing,
                groupComposerBlock = GroupComposerBlock.resolve(live.removed, live.pin.role, live.pin.globalMuteActive, live.pin.selfMuted),
                myGroupRole = live.pin.role,
                memberCanPinMessages = live.pin.memberCanPin,
                memberCanCreatePolls = live.pin.memberCanCreatePolls,
                memberCanContactAdmins = live.pin.memberCanContactAdmins,
                groupMembers = live.pin.members,
                groupOwnerId = live.pin.ownerId,
                asrEnabled = live.asrEnabled,
            )
        }.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), ChatDetailUiState())

    val currentUserIdForUi: String
        get() = currentUserId

    // ── 发送前翻译（014 `msg.send_translation`，019 FR-030）──
    private val e2eeFlow: Flow<Boolean> =
        settingsRepository?.settings?.map { it.messageRuntime.isE2ee }?.distinctUntilChanged() ?: kotlinx.coroutines.flow.flowOf(false)

    private val favoriteRoomFlow: Flow<Boolean> =
        liveSummary.map { it?.roomType == ChatRoomType.Favorite }.distinctUntilChanged()

    val sendTranslationState: StateFlow<SendTranslationUiState> =
        combine(
            combine(AccountEntitlements.flow, e2eeFlow, favoriteRoomFlow) { entitlements, e2ee, favorite -> Triple(entitlements, e2ee, favorite) },
            sendTranslationOptionalOn,
            sendTranslationBusy,
            sendTranslationFailure,
            combine(sendTranslationDisclosure, stashActive) { disclosure, stash -> disclosure to stash },
        ) { (entitlements, e2ee, favorite), optionalOn, busy, failure, (disclosure, stash) ->
            val (source, target) = SendTranslationPolicy.pair(entitlements)
            SendTranslationUiState(
                tier = SendTranslationPolicy.effectiveTier(entitlements, translationRepository != null, e2ee, favoriteRoom = favorite),
                source = source,
                target = target,
                optionalOn = optionalOn,
                busy = busy,
                failure = failure,
                needsDisclosure = disclosure,
                hasStashedOriginal = stash,
            )
        }.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), SendTranslationUiState())

    /** OPTIONAL 档的开关。 */
    fun setSendTranslationOn(on: Boolean) {
        sendTranslationOptionalOn.value = on
        sendTranslationFailure.value = null
    }

    /** 首次使用说明：确认后记住选择并继续发送。 */
    fun confirmSendTranslationDisclosure() {
        viewModelScope.launch {
            translationConsentStore?.setTranslationDisclosureAccepted(true)
            sendTranslationDisclosure.value = false
            val resume = disclosureResume
            disclosureResume = null
            resume?.invoke()
        }
    }

    /** 不同意：不发送任何文字，也不记住选择；正文留在输入框。 */
    fun dismissSendTranslationDisclosure() {
        sendTranslationDisclosure.value = false
        disclosureResume = null
    }

    // ── 消息翻译（服务端 AI 翻译）；逻辑在 MessageTranslationController ──
    fun canTranslate(message: ChatMessage): Boolean = translation.canOffer(message)

    fun translationFor(message: ChatMessage): MessageTranslation? = translation.translationFor(message)

    fun refreshTranslationAvailability() = translation.refreshAvailability()

    /** 点“翻译”：返回 false 表示可用性未知（查询失败），界面应提示稍后重试。 */
    fun beginTranslate(): Boolean = translation.beginTranslateOrNotifyUnavailable()

    fun translateMessage(message: ChatMessage, source: TranslationLanguage, target: TranslationLanguage) {
        val context = TranslationContextBuilder.build(uiState.value.messages, message, currentUserId)
        translation.request(message, source, target, context)
    }

    fun confirmTranslationDisclosure() = translation.confirmDisclosure()

    fun dismissTranslationDisclosure() = translation.dismissDisclosure()

    fun retryTranslation(messageId: String) = translation.retry(messageId)

    fun toggleTranslationCollapsed(messageId: String) = translation.toggleCollapsed(messageId)

    /** 离开会话（返回、切后台、关闭）：立刻发“已停止输入”，并清掉对方的输入状态。 */
    fun onConversationLeft() {
        typingReporter.stop()
        peerTyping.clear()
    }

    init {
        translation.refreshAvailability()
        peerTyping.collect(typingUpdates)
        viewModelScope.launch { userSettings.collect { userSettingsNow = it } }
        if (translationRepository != null) {
            viewModelScope.launch {
                combine(
                    chatRepository.messages(roomId),
                    liveSummary,
                    userSettings,
                    AccountEntitlements.flow,
                    translation.state.map { it.available to it.disclosureAccepted }.distinctUntilChanged(),
                ) { messages, summary, settings, entitlements, _ ->
                    ReceiveAutoTranslatePolicy.candidates(
                        messages = messages,
                        selfUserId = currentUserId,
                        settings = settings,
                        roomMode = summary?.translateMode ?: 0,
                        peerLang = summary?.translatePeerLang,
                        entitlements = entitlements,
                        uiLanguageTag = AppText.currentLanguage().languageTag,
                        canOffer = translation::canOffer,
                    )
                }.collect { translation.autoTranslate(it) }
            }
        }
        viewModelScope.launch { typingReconnects.collect { onConversationLeft() } }
        viewModelScope.launch {
            typingEnabled.collect { enabled ->
                typingEnabledNow.set(enabled)
                if (!enabled) typingReporter.stop()
            }
        }
        viewModelScope.launch {
            snapshotFlow { composerState.text.toString() }.collect { text ->
                // “译到输入框”的暂存原文：输入框被清空或改得面目全非就不再算同一条消息。
                translateStash?.let { if (!TranslateToInputPolicy.stillApplies(it.filled, text)) setTranslateStash(null) }
                if (text == programmaticComposerText) {
                    programmaticComposerText = null
                    if (text.isBlank()) typingReporter.stop()
                } else {
                    typingReporter.onTextChanged(text)
                    sendTranslationFailure.value = null
                }
                if (text == composerState.text.toString()) {
                    formState.update {
                        if (it.draft == text) it else it.withDraft(text).copy(errorToken = Any(), networkError = null, errorMessage = null)
                    }
                }
            }
        }
        startDraftPersistence()
        if (pollRepository != null) {
            viewModelScope.launch { pollRepository.revision.collect { refreshPollRuntime() } }
        }
        emojiRepository?.let { repository ->
            // 聊天页实例会被缓存：在贴纸商店 / 我的贴纸增删包后，已加载的贴纸面板随之刷新（011 T032 O2）。
            viewModelScope.launch { repository.stickerPacksVersion.drop(1).collect { reloadStickerPacksAfterChange() } }
        }
        viewModelScope.launch {
            groupSignals.collect { signal ->
                if (signal.roomId != roomId) return@collect
                when (signal.kind) {
                    com.redcode.im.androidapp.realtime.GroupRealtimeSignal.Kind.RemovedSelf -> markRemovedFromGroup()
                    // 被移出后又收到本群成员变化（多为本人被重新拉入）：向服务端确认后解除锁定。
                    com.redcode.im.androidapp.realtime.GroupRealtimeSignal.Kind.Members -> if (removedFromGroup.value) refreshPinPermission()
                    com.redcode.im.androidapp.realtime.GroupRealtimeSignal.Kind.Announcement -> reloadAnnouncement()
                    // 成员角色、群主、群设置已由实时处理写入房间仓储，权限入口经 Flow 自动更新。
                    else -> Unit
                }
            }
        }
        refreshClearHistoryPermission()
        refreshPinPermission()
        roomRepository?.let { repository ->
            // 群重新出现在“我的群组”（邀请 / 链接重新入群后列表刷新）：被移出状态下向服务端确认后解除。
            viewModelScope.launch {
                repository.rooms
                    .map { rooms -> rooms.any { it.id == roomId } }
                    .distinctUntilChanged()
                    .drop(1)
                    .collect { present -> if (present && removedFromGroup.value) refreshPinPermission() }
            }
        }
        retryInitialMessages()
        refreshPinnedMessages()
        viewModelScope.launch {
            chatRepository.pinnedMessageChanges.collect { changedRoomId ->
                if (changedRoomId == roomId) refreshPinnedMessages()
            }
        }
        viewModelScope.launch {
            delay(300)
            runCatchingCancellable {
                chatRepository.fetchFavorites(limit = 100)
                    .filter { it.roomId == roomId }
                    .map { it.messageId }
                    .toSet()
            }.onSuccess { favoriteIds ->
                formState.update { it.copy(favoritedMessageIds = favoriteIds) }
            }
        }
        if (roomRepository != null) {
            viewModelScope.launch {
                delay(300)
                reloadAnnouncement()
            }
        }
    }

    /** 重读群公告（进入时与 WS `group_announcement_updated`）；失败保留原值。 */
    private suspend fun reloadAnnouncement() {
        val repository = roomRepository ?: return
        runCatchingCancellable { repository.fetchAnnouncement(roomId) }
            .onSuccess { announcement ->
                formState.update { it.copy(announcement = announcement) }
            }.onFailure { if (it is CancellationException) throw it }
    }

    val pollCreationAllowed: StateFlow<Boolean> =
        if (pollRepository == null || settingsRepository == null) MutableStateFlow(false)
        else combine(settingsRepository.settings, pollModeVerified) { settings, verified ->
            verified && settings.messageRuntime.serverStorageMode == "persist" && settings.messageRuntime.contentAuditMode == "plaintext"
        }.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), false)

    private fun refreshPollRuntime() {
        pollModeJob?.cancel()
        pollModeVerified.value = false
        pollModeJob = viewModelScope.launch {
            try {
                val runtime = settingsRepository?.refreshGeneralSettings()?.messageRuntime?.requireSupported()
                pollModeVerified.value = runtime?.serverStorageMode == "persist" && runtime.contentAuditMode == "plaintext"
            } catch (cancelled: CancellationException) { throw cancelled
            } catch (_: Exception) { pollModeVerified.value = false }
        }
    }

    fun retryPollAvailability() {
        if (!closed.get()) refreshPollRuntime()
    }

    suspend fun createPoll(question: String, options: List<String>, multiple: Boolean) {
        check(com.redcode.im.androidapp.data.polls.validPollDraft(question, options)) { AppText.string(R.string.g1_poll_invalid_content) }
        val runtime = settingsRepository?.refreshGeneralSettings()?.messageRuntime
        check(runtime?.serverStorageMode == "persist" && runtime.contentAuditMode == "plaintext") { AppText.string(R.string.g1_poll_unsupported_mode) }
        check(chatRepository.chats.first().firstOrNull { it.roomId == roomId }?.roomType == ChatRoomType.Group) { AppText.string(R.string.g1_poll_group_only) }
        val polls = checkNotNull(pollRepository)
        try {
            polls.create(roomId, question.trim(), options.map(String::trim), multiple)
        } catch (error: Exception) {
            // 403：角色或“允许普通成员发起投票”开关已变化，静默刷新权限使入口随之隐藏。
            if (error !is CancellationException && error.isPinPermissionDenied()) refreshPinPermission()
            throw error
        }
    }

    suspend fun refreshAfterPollCreation() { chatRepository.recoverRecentMessages(roomId) }

    fun requestPollRefresh() { viewModelScope.launch { runCatchingCancellable { refreshAfterPollCreation() } } }

    fun retryInitialMessages() {
        if (closed.get() || formState.value.isInitialMessagesLoading && initialRefreshStarted) return
        initialRefreshStarted = true
        formState.update {
            it.copy(
                isInitialMessagesLoading = true,
                initialMessagesError = null,
                errorToken = Any(), networkError = null, errorMessage = null,
            )
        }
        viewModelScope.launch {
            // 015 FR-020：与首屏消息并行取服务端阅读位置（水位），定位第一条未读；首屏页按本地未读数放大，
            // 让第一条未读尽量落在已加载范围内（服务端单页上限 200）。
            val openSummary =
                liveSummary.value
                    ?: withTimeoutOrNull(INITIAL_SUMMARY_WAIT_MS) { chatRepository.chats.first() }
                        ?.firstOrNull { it.roomId == roomId }
            val localUnread = openSummary?.unreadCount ?: 0
            // 024 FR-007：打开时的最早一条未读 @，界面据此优先落在那条（不可用时回落第一条未读）。
            val mentionAtOpen = openSummary?.firstUnreadMentionMessageId?.takeIf { (openSummary.unreadMentionCount) > 0 }
            val readPosition =
                if (formState.value.initialReadPosition == null) async { fetchInitialReadPosition() } else null
            runCatchingCancellable {
                if (!ensureRoomActivated()) return@runCatchingCancellable
                chatRepository.refreshMessages(roomId, limit = initialMessagePageSize(localUnread))
            }.onFailure { error ->
                val message = localizeServerError(error) ?: AppText.string(R.string.g1_messages_load_failed_retry)
                formState.update { it.copy(initialMessagesError = message) }
            }
            val fetchedPosition = readPosition?.await()
            val position =
                fetchedPosition
                    ?: ChatReadPosition(
                        unreadCount = liveSummary.value?.unreadCount ?: localUnread,
                        lastReadAt = null,
                        fromFallback = true,
                    )
            position.lastReadAt?.let { at -> advanceReadBaseline(at, position.lastReadMessageId) }
            // 刷新写入本地库后，界面订阅的消息流要等库重新查询才更新：记下刷新后的最新一条，界面等时间线里出现它再定位第一条未读，
            // 避免按刷新前的旧列表定位（复核 #1）。
            val messagesAfterRefresh =
                runCatchingCancellable { withTimeoutOrNull(INITIAL_SUMMARY_WAIT_MS) { chatRepository.messages(roomId).first() } }
                    .getOrNull()
            val latestAfterRefresh =
                messagesAfterRefresh
                    ?.lastOrNull { !it.id.startsWith("local-") }
                    ?.id
            val validatedMentionAtOpen =
                resolveOpenMentionMessageId(
                    candidateMentionId = position.firstUnreadMentionMessageId ?: mentionAtOpen,
                    position = position,
                    messages = messagesAfterRefresh.orEmpty(),
                )
            val positionWithMention = position.copy(firstUnreadMentionMessageId = validatedMentionAtOpen)
            formState.update {
                it.copy(
                    isInitialMessagesLoading = false,
                    initialReadPosition = it.initialReadPosition ?: positionWithMention,
                    initialTimelineLatestId = it.initialTimelineLatestId ?: latestAfterRefresh,
                )
            }
        }
    }

    private suspend fun fetchInitialReadPosition(): ChatReadPosition? =
        try {
            chatRepository.fetchReadPosition(roomId)
        } catch (cancelled: CancellationException) {
            // 本页被关闭时照常取消；仓库内部的取消（如账号切换校验）只当作取不到阅读位置，不让首屏一直转圈（复核 #7）。
            currentCoroutineContext().ensureActive()
            null
        } catch (_: Exception) {
            // 离线 / 旧服务端：退回本地未读数倒数定位（不阻塞首屏）。
            null
        }

    private var lastMentionJumpId: String? = null

    /**
     * 024 FR-008：会话内“@”按钮的下一跳（按时间顺序逐条，绕回最早一条）；没有未读 @ 时为 null。
     * 候选取已加载消息里晚于本页已读水位的 @ 我的消息，数量以会话摘要的未读 @ 数为上限；
     * 没加载到（更早的未读 @）时用摘要给的最早一条，由 [jumpToMessage] 拉上下文窗口。
     */
    fun nextUnreadMentionTarget(messages: List<ChatMessage>): String? {
        val summary = liveSummary.value
        val count = summary?.unreadMentionCount ?: 0
        if (count <= 0) return null
        val baseline = readBaseline
        val ids = com.redcode.im.androidapp.data.chat.unreadMentionMessageIds(messages, currentUserId, baseline?.first, baseline?.second, count)
        val target = com.redcode.im.androidapp.data.chat.nextMentionJumpTarget(ids, lastMentionJumpId, summary?.firstUnreadMentionMessageId)
        lastMentionJumpId = target
        return target
    }

    private fun advanceReadBaseline(at: java.time.Instant, id: String?) {
        val current = readBaseline
        if (current == null || at.isAfter(current.first) || (at == current.first && id != null && (current.second == null || id > current.second!!))) {
            readBaseline = at to id
        }
    }

    /**
     * 015 FR-021/FR-022 视口已读：[targets] 为界面算出的“视口内最新的他人消息”（由界面只在前台、首屏定位完成后提供，
     * 离开 RESUMED 时取消收集＝后台不读；回到前台时重新收集，只补报当时视口里的消息）。
     * 每次上报（成功或失败）后节流 [VIEWPORT_READ_THROTTLE_MS]，期间的变化合并为最新一个；失败按退避重试当前目标，
     * 新目标到达（含滚离他人消息变为 null）时立即取消旧目标退避重试并改报最新目标；只在一轮失败的第一次提示错误（复核 #3）。
     */
    suspend fun observeViewportReads(targets: Flow<ChatMessage?>) {
        coroutineScope {
            var throttleJob: Job? = null
            targets
                .distinctUntilChanged { old, new -> old?.id == new?.id }
                .collectLatest { target ->
                    if (target == null) return@collectLatest
                    var attempt = 0
                    while (true) {
                        throttleJob?.join()
                        val result = reportViewportRead(target, showError = attempt == 0)
                        if (result == ViewportReadResult.Skipped) break
                        val nextThrottle = launch { delay(VIEWPORT_READ_THROTTLE_MS) }
                        throttleJob = nextThrottle
                        if (result == ViewportReadResult.Reported) {
                            nextThrottle.join()
                            break
                        }
                        attempt += 1
                        delay(VIEWPORT_READ_THROTTLE_MS + viewportReadRetryDelayMs(attempt))
                    }
                }
        }
    }

    /** 上报读到 [target] 为止。 */
    internal suspend fun reportViewportRead(target: ChatMessage, showError: Boolean = true): ViewportReadResult {
        if (target.roomId != roomId || !ReadWatermark.isReadable(target, currentUserId)) return ViewportReadResult.Skipped
        val baseline = readBaseline
        val markedUnread = liveSummary.value?.markedUnread == true
        if (baseline != null && !markedUnread && !ReadWatermark.isAfter(target, baseline.first, baseline.second)) return ViewportReadResult.Skipped
        return try {
            chatRepository.markReadUpTo(roomId, target)
            advanceReadBaseline(target.createdAt, target.id)
            ViewportReadResult.Reported
        } catch (error: CancellationException) {
            throw error
        } catch (error: Exception) {
            if (showError) {
                formState.update { it.copy(errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_update_read_state_failed)) }
            }
            ViewportReadResult.Failed
        }
    }

    /**
     * 015 FR-023：跳到底部按钮第一次点击的目标——当前第一条未读，没有未读时为 null（直接到底部）。
     * 本页水位（打开时的服务端水位 / 本页上报）可能落后于他端已读；未读数随本人 `message_read` 的 `unread_count` 实时更新，
     * 所以取“按水位”和“按未读数倒数”两者中较晚的一条（复核 #5）。
     */
    fun firstUnreadMessageId(messages: List<ChatMessage>): String? {
        val unread = liveSummary.value?.unreadCount ?: 0
        val baseline = readBaseline
        val byWatermark = com.redcode.im.androidapp.feature.chat.v4.v4FirstUnreadAnchor(messages, currentUserId, unread, baseline?.first, baseline?.second)
        val byCount = com.redcode.im.androidapp.feature.chat.v4.v4FirstUnreadAnchor(messages, currentUserId, unread, null)
        if (byWatermark == null || byCount == null) return byWatermark ?: byCount.takeIf { baseline == null }
        val indexOf = messages.withIndex().associate { it.value.id to it.index }
        return if ((indexOf[byCount] ?: -1) > (indexOf[byWatermark] ?: -1)) byCount else byWatermark
    }

    fun close() {
        if (!closed.compareAndSet(false, true)) return
        composerObserver.dispose()
        typingReporter.stop()
        transcriptionJob?.cancel()
        transcriptionJob = null
        audioPlaybackController.stop()
        // 离开会话时把防抖中还没写盘的草稿立即落盘（viewModelScope 取消后协程不会再执行）。
        // 草稿还没读回时 persistedDraft 为空，空输入框与它相等，不会误删已保存的草稿。
        val leavingText = composerState.text.toString()
        draftFlushScope.launch {
            try {
                persistDraft(leavingText)
            } finally {
                draftFlushScope.cancel()
            }
        }
        viewModelScope.cancel()
        uncertainAttachment.set(null)
        roomCleanupScope.launch {
            try {
                roomLifecycleMutex.withLock {
                    if (roomActivated) {
                        try {
                            chatRepository.deactivateRoom(roomId)
                        } finally {
                            roomActivated = false
                        }
                    }
                }
            } finally {
                roomCleanupScope.cancel()
            }
        }
    }

    override fun onCleared() {
        close()
        super.onCleared()
    }

    private fun currentEditRevision(): Long {
        Snapshot.sendApplyNotifications()
        return composerEditRevision.get()
    }

    private fun setComposerText(text: String, userInput: Boolean = false) {
        if (!userInput) programmaticComposerText = text
        composerState.setTextAndPlaceCursorAtEnd(text)
        formState.update { it.withDraft(text) }
        // 发送 / 清空：立即删除已落盘的草稿，不等防抖，避免进程在这之间被杀后又恢复出已发送的文字。
        if (text.isEmpty() && draftReady) viewModelScope.launch { persistDraft("") }
    }

    /**
     * 草稿持久化：先读回本会话已保存的草稿填进输入框（用户已经开始输入时不覆盖），
     * 之后输入框文字每次停顿 [draftDebounceMs] 写一次；写入空白即删除。
     */
    @OptIn(kotlinx.coroutines.FlowPreview::class)
    private fun startDraftPersistence() {
        val store = draftStore ?: return
        if (currentUserId.isBlank()) return
        viewModelScope.launch {
            val saved = try {
                store.activate(currentUserId)
                store.draft(currentUserId, roomId)
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (_: Exception) {
                null
            }
            persistedDraft = saved
            if (!saved.isNullOrEmpty() && composerState.text.isEmpty() && draftRevision == 0L) setComposerText(saved)
            draftReady = true
            snapshotFlow { composerState.text.toString() }
                .debounce(draftDebounceMs)
                .collect { persistDraft(it) }
        }
    }

    private suspend fun persistDraft(text: String) {
        val store = draftStore ?: return
        val normalized = com.redcode.im.androidapp.data.chat.ChatDraftStore.normalize(text)
        draftMutex.withLock {
            if (normalized == persistedDraft) return
            if (!draftWriteAllowed()) return
            try {
                if (normalized == null) store.clear(currentUserId, roomId) else store.setDraft(currentUserId, roomId, normalized)
                persistedDraft = normalized
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (_: Exception) {
                // 草稿只是便利功能：写盘失败不打断输入，下次变化再试。
            }
        }
    }

    private suspend fun ensureRoomActivated(): Boolean =
        withContext(NonCancellable) {
            roomLifecycleMutex.withLock {
                if (closed.get()) return@withLock false
                if (!roomActivated) {
                    chatRepository.activateRoom(roomId)
                    roomActivated = true
                }
                !closed.get()
            }
        }

    fun onDraftChange(value: String): Long {
        draftRevision += 1
        setComposerText(value, userInput = true)
        formState.update { it.copy(draftInputRevision = it.draftInputRevision + 1, errorToken = Any(), networkError = null, errorMessage = null) }
        return formState.value.draftInputRevision
    }

    internal suspend fun policyForPastedImage(): UploadPolicy =
        checkNotNull(uploadPolicyRepository) { AppText.string(R.string.g1_upload_policy_unavailable) }.policy()

    val isAttachmentUploading: Boolean
        get() = preparingPastedImage || formState.value.isUploadingAttachment || formState.value.uncertainAttachmentId != null

    val canSendComposer: Boolean
        get() = composerSendAllowed(composerState.composition, isAttachmentUploading, closed.get())

    /**
     * 点击发送时结束输入法组合态：保留组合中的文字（视为已确认），不再因 composition != null 静默拒绝发送。
     * setTextAndPlaceCursorAtEnd 会清除 composition 并通知 IME 重置。
     */
    fun commitComposerComposition() {
        if (composerState.composition == null) return
        composerState.setTextAndPlaceCursorAtEnd(composerState.text.toString())
    }

    fun beginPastedImagePreparation(): AttachmentSendDraftSnapshot? {
        if (!canSendComposer) return null
        val snapshot = attachmentSendDraftSnapshot()
        preparingPastedImage = true
        return snapshot
    }

    fun endPastedImagePreparation() {
        preparingPastedImage = false
    }

    fun attachmentSendDraftSnapshot(): AttachmentSendDraftSnapshot {
        flushPendingEmoji()
        val state = formState.value
        return AttachmentSendDraftSnapshot(composerState.text.toString(), state.quotedMessage?.id, draftRevision, currentEditRevision())
    }

    fun toggleEmojiPanel() {
        formState.update {
            it.copy(
                isEmojiPanelVisible = !it.isEmojiPanelVisible,
                isStickerPanelVisible = false,
                errorToken = Any(), networkError = null, errorMessage = null,
            )
        }
    }

    fun toggleStickerPanel() {
        val shouldLoad = !formState.value.isStickerPanelVisible
        formState.update {
            it.copy(
                isStickerPanelVisible = !it.isStickerPanelVisible,
                isEmojiPanelVisible = false,
                errorToken = Any(), networkError = null, errorMessage = null,
            )
        }
        if (shouldLoad) loadStickerPacks()
    }

    fun closeComposerPanels() {
        formState.update {
            it.copy(isEmojiPanelVisible = false, isStickerPanelVisible = false, errorToken = Any(), networkError = null, errorMessage = null)
        }
    }

    // region v4 输入区（011 T027 第二部分 2b）：最近使用、退格、链接预览草稿

    private val recentsStore: V4ComposerRecentsStore? = chatPreferenceStore as? V4ComposerRecentsStore

    /** 表情面板“最近使用”（本机）。 */
    val recentEmoji: StateFlow<List<String>> =
        (recentsStore?.recentEmoji ?: flowOf(emptyList())).stateIn(viewModelScope, SharingStarted.Eagerly, emptyList())

    /** 贴纸面板“最近使用”（`<pack_id>/<item_id>`，本机）。 */
    val recentStickers: StateFlow<List<String>> =
        (recentsStore?.recentStickers ?: flowOf(emptyList())).stateIn(viewModelScope, SharingStarted.Eagerly, emptyList())

    private fun recordRecentEmoji(emoji: String) {
        val store = recentsStore ?: return
        viewModelScope.launch { runCatchingCancellable { store.setRecentEmoji(v4UpdateRecents(recentEmoji.value, emoji, limit = 8)) } }
    }

    private fun recordRecentSticker(packId: String, itemId: String) {
        val store = recentsStore ?: return
        viewModelScope.launch { runCatchingCancellable { store.setRecentStickers(v4UpdateRecents(recentStickers.value, v4StickerKey(packId, itemId), limit = 8)) } }
    }

    /** 表情面板的退格键（原型 `.ep-back`）：删掉末尾一个字符簇（表情可能由多个码点组成）。 */
    fun deleteLastComposerCharacter() {
        flushPendingEmoji()
        if (composerState.composition != null) return
        val text = composerState.text.toString()
        if (text.isEmpty()) return
        val iterator = java.text.BreakIterator.getCharacterInstance()
        iterator.setText(text)
        val end = iterator.last()
        val start = iterator.previous().takeIf { it != java.text.BreakIterator.DONE } ?: 0
        onDraftChange(text.substring(0, start) + text.substring(end))
    }

    private val linkPreviewDraftState = MutableStateFlow<V4LinkPreviewDraft>(V4LinkPreviewDraft.None)

    /** 输入框上方的链接预览条。 */
    val linkPreviewDraft: StateFlow<V4LinkPreviewDraft> = linkPreviewDraftState

    /** 单测入口：直接放一条已就绪的链接预览草稿。 */
    internal fun setLinkPreviewForTest(url: String, token: String) {
        linkPreviewDraftState.value = V4LinkPreviewDraft.Ready(url, MessageLinkPreview(url = url, title = "t"), token)
    }

    private var linkPreviewServerSupported = true
    private var linkPreviewJob: Job? = null

    /**
     * 输入变化（调用方已防抖）后检测首个链接并按需 resolve。[displayEnabled] 为本机“链接预览显示”；
     * 加密会话不请求（服务端看不到明文，也不应替客户端抓取）。404/接口不存在后本页不再请求。
     */
    fun updateLinkPreviewDraft(text: String, displayEnabled: Boolean) {
        val enabled = displayEnabled && !isEndToEndEncryptedForUi && formState.value.editingMessageId == null
        val (next, request) = v4NextLinkPreviewDraft(linkPreviewDraftState.value, text, enabled, linkPreviewServerSupported)
        if (next != linkPreviewDraftState.value && next !is V4LinkPreviewDraft.Loading) linkPreviewJob?.cancel()
        linkPreviewDraftState.value = next
        if (!request || next !is V4LinkPreviewDraft.Loading) return
        linkPreviewJob?.cancel()
        val url = next.url
        linkPreviewJob =
            viewModelScope.launch {
                val result = linkPreviewRepository.resolve(url)
                if (linkPreviewDraftState.value != next) return@launch
                linkPreviewDraftState.value =
                    when (result) {
                        is LinkPreviewResolution.Ready -> V4LinkPreviewDraft.Ready(url, result.preview, result.token)
                        LinkPreviewResolution.Unsupported -> {
                            linkPreviewServerSupported = false
                            V4LinkPreviewDraft.None
                        }
                        LinkPreviewResolution.NoPreview, LinkPreviewResolution.Failed -> V4LinkPreviewDraft.Empty(url)
                    }
            }
    }

    /** 预览条上的 ×：本条消息不带预览（同一网址不再出现）。 */
    fun dismissLinkPreview() {
        val url = linkPreviewDraftState.value.draftUrl ?: return
        linkPreviewJob?.cancel()
        linkPreviewDraftState.value = V4LinkPreviewDraft.Dismissed(url)
    }

    /** 卡片封面：经服务端取签名地址并缓存到本地（失败为 null，卡片不显示图片）。 */
    suspend fun linkPreviewCover(preview: MessageLinkPreview): String? = linkPreviewRepository.cachedCover(preview)

    // endregion

    fun insertEmoji(emoji: String) {
        if (emoji !in redCodeBuiltInEmoji) return
        recordRecentEmoji(emoji)
        if (composerState.composition != null) {
            pendingEmoji += emoji
            if (pendingEmojiJob?.isActive != true) {
                pendingEmojiJob = viewModelScope.launch {
                    snapshotFlow { composerState.composition }.first { it == null }
                    flushPendingEmoji()
                }
            }
            return
        }
        flushPendingEmoji()
        onDraftChange(composerState.text.toString() + emoji)
    }

    private fun flushPendingEmoji() {
        val emoji = pendingEmoji
        if (emoji.isEmpty()) return
        pendingEmoji = ""
        pendingEmojiJob?.cancel()
        pendingEmojiJob = null
        onDraftChange(composerState.text.toString() + emoji)
    }

    /**
     * 发送贴纸。服务端贴纸（[packId] 与贴纸 id 都是 uuid）按 v4 贴纸消息发送：单个图片部件带 `extra.sticker`、
     * 不带输入框文字（服务端拒绝带文字的贴纸消息，草稿保留）；内置兜底贴纸沿用 v3 行为（草稿作为说明一起发送）。
     */
    fun sendSticker(sticker: StickerItem, packId: String? = null) {
        if (!canSendComposer) return
        val stickerRef = MessageSticker.forSend(packId, sticker.id)
        if (stickerRef != null && emojiRepository != null) {
            sendV4Sticker(sticker, stickerRef)
            return
        }
        leaveMessageContextForSend()
        flushPendingEmoji()
        val draftAtSend = composerState.text.toString()
        val text = draftAtSend.takeIf { it.isNotBlank() }
        val quotedMessageId = formState.value.quotedMessage?.id
        val draftRevisionAtSend = draftRevision
        val editRevisionAtSend = currentEditRevision()
        formState.update {
            it.copy(isStickerPanelVisible = false, isUploadingAttachment = true, errorToken = Any(), networkError = null, errorMessage = null)
        }
        viewModelScope.launch {
            runCatchingCancellable {
                val upload = emojiRepository?.prepareStickerUpload(sticker)
                if (upload != null) {
                    chatRepository.uploadAndSendAttachment(
                        roomId = roomId,
                        senderId = currentUserId,
                        senderName = currentUserName,
                        file = upload,
                        type = MessagePartType.Image,
                        text = text,
                        quotedMessageId = quotedMessageId,
                        onProgress = ::updateSendProgress,
                    )
                } else {
                    val objectKey = sticker.imageObjectKey?.takeIf { it.isNotBlank() } ?: error(AppText.string(R.string.g1_sticker_unavailable))
                    chatRepository.sendAttachmentReference(
                        roomId = roomId,
                        senderId = currentUserId,
                        senderName = currentUserName,
                        text = text,
                        parts =
                            listOf(
                                MessagePart(
                                    position = 0,
                                    type = MessagePartType.Image,
                                    attachment =
                                        MessageAttachment(
                                            key = objectKey,
                                            name = sticker.attachmentFileName(),
                                            mime = sticker.mime,
                                        ),
                                ),
                            ),
                        quotedMessageId = quotedMessageId,
                    )
                }
            }.onSuccess {
                clearUploadProgress()
                val clearSentDraft = draftRevision == draftRevisionAtSend && currentEditRevision() == editRevisionAtSend &&
                    composerState.composition == null && composerState.text.toString() == draftAtSend && formState.value.quotedMessage?.id == quotedMessageId
                if (clearSentDraft) setComposerText("")
                formState.update { state ->
                    state.copy(
                        quotedMessage = if (clearSentDraft) null else state.quotedMessage,
                        errorToken = Any(), networkError = null, errorMessage = null, isUploadingAttachment = false,
                    )
                }
            }.onFailure { error ->
                clearUploadProgress()
                notePeerAccountDeleted(error)
                formState.update {
                    it.copy(errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_send_sticker_failed), isUploadingAttachment = false)
                }
            }
        }
    }

    private fun sendV4Sticker(sticker: StickerItem, stickerRef: MessageSticker) {
        val emojiRepository = emojiRepository ?: return
        leaveMessageContextForSend()
        flushPendingEmoji()
        val quotedMessageId = formState.value.quotedMessage?.id
        formState.update {
            it.copy(isStickerPanelVisible = false, isUploadingAttachment = true, errorToken = Any(), networkError = null, errorMessage = null)
        }
        recordRecentSticker(stickerRef.packId, stickerRef.itemId)
        viewModelScope.launch {
            runCatchingCancellable {
                val upload = emojiRepository.prepareStickerUpload(sticker) ?: error(AppText.string(R.string.g1_sticker_unavailable))
                chatRepository.uploadAndSendSticker(
                    roomId = roomId,
                    senderId = currentUserId,
                    senderName = currentUserName,
                    file = upload,
                    sticker = stickerRef,
                    quotedMessageId = quotedMessageId,
                    onProgress = ::updateSendProgress,
                )
            }.onSuccess {
                clearUploadProgress()
                formState.update { state ->
                    state.copy(
                        quotedMessage = if (state.quotedMessage?.id == quotedMessageId) null else state.quotedMessage,
                        errorToken = Any(), networkError = null, errorMessage = null, isUploadingAttachment = false,
                    )
                }
            }.onFailure { error ->
                clearUploadProgress()
                notePeerAccountDeleted(error)
                formState.update {
                    it.copy(errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_send_sticker_failed), isUploadingAttachment = false)
                }
            }
        }
    }

    /** 贴纸包增删后静默刷新：从未加载且面板未打开时留到下次打开再加载；失败保留当前列表，不提示。 */
    private suspend fun reloadStickerPacksAfterChange() {
        val repository = emojiRepository ?: return
        val state = formState.value
        if (state.stickerPacks == redCodeDefaultStickerPacks && !state.isStickerPanelVisible && !state.isEmojiPanelVisible) return
        runCatchingCancellable { repository.loadStickerPacks().ifEmpty { redCodeDefaultStickerPacks } }
            .onSuccess { packs -> formState.update { it.copy(stickerPacks = packs) } }
    }

    fun loadStickerPacks(force: Boolean = false) {
        if (formState.value.isLoadingStickers) return
        if (!force && formState.value.stickerPacks != redCodeDefaultStickerPacks) return
        viewModelScope.launch {
            formState.update { it.copy(isLoadingStickers = true, errorToken = Any(), networkError = null, errorMessage = null) }
            runCatchingCancellable {
                emojiRepository?.loadStickerPacks().orEmpty().ifEmpty { redCodeDefaultStickerPacks }
            }.onSuccess { packs ->
                formState.update {
                    it.copy(stickerPacks = packs, isLoadingStickers = false)
                }
            }.onFailure { error ->
                formState.update {
                    it.copy(
                        stickerPacks = redCodeDefaultStickerPacks,
                        isLoadingStickers = false,
                        errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_sticker_pack_load_failed_default),
                    )
                }
            }
        }
    }

    fun setChatBackground(backgroundKey: String) {
        updateChatPreferences {
            it.copy(backgroundKey = backgroundKey).normalized()
        }
    }

    fun cycleChatBackground() {
        val options = chatBackgroundOptions.map { it.key }
        val current = chatPreferences.value.backgroundKey
        val next = options[(options.indexOf(current).takeIf { it >= 0 } ?: 0).let { (it + 1) % options.size }]
        setChatBackground(next)
    }

    fun setFontScale(fontScale: Float) {
        updateChatPreferences {
            it.copy(fontScale = fontScale).normalized()
        }
    }

    fun cycleFontScale() {
        val current = chatPreferences.value.fontScale
        val next =
            when {
                current < 0.95f -> 1.0f
                current < 1.15f -> 1.2f
                else -> 0.9f
            }
        setFontScale(next)
    }

    fun toggleEnterToSend() {
        updateChatPreferences {
            it.copy(enterToSend = !it.enterToSend)
        }
    }

    fun toggleAutoDownloadMedia() {
        updateChatPreferences {
            it.copy(autoDownloadMedia = !it.autoDownloadMedia)
        }
    }

    fun autoDownloadMissingAttachments(attachments: List<MessageAttachment>) {
        val pending =
            attachments
                .filter { it.localPath.isNullOrBlank() }
                .distinctBy { it.key }
                .filter { it.key !in autoDownloadInFlight && formState.value.attachmentCacheStatus[it.key] == null }
        if (pending.isEmpty()) return
        viewModelScope.launch {
            pending.forEach { attachment ->
                autoDownloadInFlight += attachment.key
                try {
                    cacheAttachmentNow(attachment)
                } finally {
                    autoDownloadInFlight -= attachment.key
                }
            }
        }
    }

    fun showError(message: String) {
        formState.update { it.copy(errorToken = Any(), networkError = null, errorMessage = message) }
    }

    fun clearError() {
        formState.update { it.copy(errorToken = Any(), networkError = null, errorMessage = null, errorMessageRes = null) }
    }

    fun transcribeVoice(audioPath: String) {
        val currentPhase = formState.value.voiceTranscription.phase
        if (currentPhase == VoiceTranscriptionPhase.PreparingModel ||
            currentPhase == VoiceTranscriptionPhase.Transcribing
        ) {
            return
        }
        transcriptionJob?.cancel()
        transcriptionJob =
            viewModelScope.launch {
            try {
                if (!voiceTranscriber.isModelReady()) {
                    formState.update {
                        it.copy(
                            voiceTranscription =
                                VoiceTranscriptionState(
                                    phase = VoiceTranscriptionPhase.PreparingModel,
                                    progress = 0f,
                                    message = null,
                                ),
                            errorToken = Any(), networkError = null, errorMessage = null,
                        )
                    }
                    voiceTranscriber.prepareModel { progress ->
                        formState.update {
                            it.copy(
                                voiceTranscription =
                                    it.voiceTranscription.copy(
                                        progress = progress.coerceIn(0f, 1f),
                                    ),
                            )
                        }
                    }
                }
                formState.update {
                    it.copy(
                        voiceTranscription =
                            VoiceTranscriptionState(
                                phase = VoiceTranscriptionPhase.Transcribing,
                                progress = 0f,
                                message = null,
                            ),
                        errorToken = Any(), networkError = null, errorMessage = null,
                    )
                }
                val text =
                    voiceTranscriber.transcribeWithStage(audioPath) { update ->
                        val nextPhase =
                            when (update.stage) {
                                VoiceTranscribeStage.PreparingRuntime,
                                VoiceTranscribeStage.DownloadingPack -> VoiceTranscriptionPhase.PreparingModel
                                VoiceTranscribeStage.Transcribing -> VoiceTranscriptionPhase.Transcribing
                            }
                        formState.update {
                            it.copy(
                                voiceTranscription =
                                    it.voiceTranscription.copy(
                                        phase = nextPhase,
                                        progress = update.progress.coerceIn(0f, 1f),
                                    ),
                            )
                        }
                    }
                formState.update { state ->
                    val normalized = text.trim()
                    if (normalized.isBlank()) {
                        state.copy(
                            voiceTranscription =
                                VoiceTranscriptionState(
                                    phase = VoiceTranscriptionPhase.Error,
                                    message = AppText.string(R.string.g1_voice_not_recognized_retry),
                                ),
                            errorToken = Any(), networkError = null, errorMessage = AppText.string(R.string.g1_voice_not_recognized_retry),
                        )
                    } else {
                        state.copy(
                            voiceTranscription =
                                VoiceTranscriptionState(
                                    phase = VoiceTranscriptionPhase.Success,
                                    progress = 1f,
                                    message = AppText.string(R.string.g1_voice_transcribe_done),
                                    text = normalized,
                                ),
                        )
                    }
                }
            } catch (error: Throwable) {
                if (error is kotlinx.coroutines.CancellationException) throw error
                formState.update {
                    it.copy(
                        voiceTranscription =
                            VoiceTranscriptionState(
                                phase = VoiceTranscriptionPhase.Error,
                                message = localizeServerError(error) ?: AppText.string(R.string.g1_voice_transcribe_failed),
                            ),
                        errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_voice_transcribe_failed),
                    )
                }
            } finally {
                runCatching { File(audioPath).delete() }
            }
        }
    }

    fun sendVoiceTranscription() {
        if (!canSendComposer) return
        leaveMessageContextForSend()
        flushPendingEmoji()
        val transcription = formState.value.voiceTranscription
        val normalized = transcription.text?.trim().orEmpty()
        if (transcription.phase != VoiceTranscriptionPhase.Success || normalized.isBlank()) {
            dismissVoiceTranscription()
            return
        }
        val currentDraft = composerState.text.toString()
        onDraftChange(if (currentDraft.isBlank()) normalized else "${currentDraft.trimEnd()} $normalized")
        formState.update { state ->
            state.copy(
                voiceTranscription = VoiceTranscriptionState(),
                errorToken = Any(), networkError = null, errorMessage = null,
            )
        }
        sendDraft()
    }

    fun dismissVoiceTranscription() {
        transcriptionJob?.cancel()
        transcriptionJob = null
        if (formState.value.voiceTranscription.phase != VoiceTranscriptionPhase.Idle) {
            formState.update {
                it.copy(
                    voiceTranscription =
                        VoiceTranscriptionState(
                            phase = VoiceTranscriptionPhase.Idle,
                            message = null,
                        ),
                    errorToken = Any(), networkError = null, errorMessage = null,
                )
            }
        }
    }

    /** 读取本地已持久化的语音消息转文字结果（供气泡秒开复用）。 */
    fun cachedVoiceTranscript(attachmentKey: String): String? =
        voiceTranscriptCacheStore.get(attachmentKey)

    /** 切换已转写语音消息的展开/收起状态。 */
    fun toggleVoiceTranscriptExpanded(attachmentKey: String) {
        val existing = formState.value.voiceMessageTranscripts[attachmentKey]
        if (existing?.phase == VoiceMessageTranscriptPhase.Success && !existing.text.isNullOrBlank()) {
            updateVoiceMessageTranscript(attachmentKey, existing.copy(expanded = !existing.expanded))
            return
        }
        val cached = voiceTranscriptCacheStore.get(attachmentKey)?.trim()
        if (!cached.isNullOrEmpty()) {
            updateVoiceMessageTranscript(
                attachmentKey,
                VoiceMessageTranscriptState(
                    phase = VoiceMessageTranscriptPhase.Success,
                    progress = 1f,
                    text = cached,
                    expanded = true,
                ),
            )
        }
    }

    /** 对收到的/发出的语音消息气泡执行离线转文字（自动按需下载语言包并缓存结果）。 */
    fun transcribeVoiceMessage(attachment: MessageAttachment) {
        val key = attachment.key
        val current = formState.value.voiceMessageTranscripts[key]
        if (current?.phase == VoiceMessageTranscriptPhase.LoadingAudio ||
            current?.phase == VoiceMessageTranscriptPhase.DownloadingModel ||
            current?.phase == VoiceMessageTranscriptPhase.Transcribing
        ) {
            return
        }
        if (current?.phase == VoiceMessageTranscriptPhase.Success && !current.text.isNullOrBlank()) {
            updateVoiceMessageTranscript(key, current.copy(expanded = !current.expanded))
            return
        }
        val cached = voiceTranscriptCacheStore.get(key)?.trim()
        if (!cached.isNullOrEmpty()) {
            updateVoiceMessageTranscript(
                key,
                VoiceMessageTranscriptState(
                    phase = VoiceMessageTranscriptPhase.Success,
                    progress = 1f,
                    text = cached,
                    expanded = true,
                ),
            )
            return
        }
        voiceMessageTranscribeJobs[key]?.cancel()
        voiceMessageTranscribeJobs[key] =
            viewModelScope.launch {
                try {
                    val existingPath =
                        usableLocalPath(formState.value.audioPlaybackStatus[key]?.localPath)
                            ?: usableLocalPath(attachment.localPath)
                    updateVoiceMessageTranscript(
                        key,
                        VoiceMessageTranscriptState(
                            phase = VoiceMessageTranscriptPhase.LoadingAudio,
                            expanded = true,
                        ),
                    )
                    val localPath =
                        existingPath
                            ?: usableLocalPath(downloadAttachmentOnIo(attachment).localPath)
                            ?: error(AppText.string(R.string.g1_audio_unavailable))
                    val text =
                        voiceTranscriber.transcribeWithStage(localPath) { update ->
                            val phase =
                                when (update.stage) {
                                    VoiceTranscribeStage.PreparingRuntime,
                                    VoiceTranscribeStage.DownloadingPack -> VoiceMessageTranscriptPhase.DownloadingModel
                                    VoiceTranscribeStage.Transcribing -> VoiceMessageTranscriptPhase.Transcribing
                                }
                            updateVoiceMessageTranscript(
                                key,
                                VoiceMessageTranscriptState(
                                    phase = phase,
                                    progress = update.progress.coerceIn(0f, 1f),
                                    packLabel = update.packLabel,
                                    expanded = true,
                                ),
                            )
                        }.trim()
                    if (text.isBlank()) {
                        updateVoiceMessageTranscript(
                            key,
                            VoiceMessageTranscriptState(
                                phase = VoiceMessageTranscriptPhase.Error,
                                expanded = true,
                                errorMessage = AppText.string(R.string.g1_voice_not_recognized_retry),
                            ),
                        )
                    } else {
                        voiceTranscriptCacheStore.put(key, text)
                        updateVoiceMessageTranscript(
                            key,
                            VoiceMessageTranscriptState(
                                phase = VoiceMessageTranscriptPhase.Success,
                                progress = 1f,
                                text = text,
                                expanded = true,
                            ),
                        )
                    }
                } catch (error: Throwable) {
                    if (error is kotlinx.coroutines.CancellationException) throw error
                    updateVoiceMessageTranscript(
                        key,
                        VoiceMessageTranscriptState(
                            phase = VoiceMessageTranscriptPhase.Error,
                            expanded = true,
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_voice_transcribe_failed),
                        ),
                    )
                } finally {
                    voiceMessageTranscribeJobs.remove(key)
                }
            }
    }

    private fun updateVoiceMessageTranscript(key: String, state: VoiceMessageTranscriptState) {
        formState.update { current ->
            current.copy(voiceMessageTranscripts = current.voiceMessageTranscripts + (key to state))
        }
    }

    fun quoteMessage(message: ChatMessage) {
        if (message.isDeleted || message.id.startsWith("local-")) return
        draftRevision += 1
        formState.update { it.copy(quotedMessage = message, errorToken = Any(), networkError = null, errorMessage = null) }
    }

    fun clearQuote() {
        draftRevision += 1
        formState.update { it.copy(quotedMessage = null) }
    }

    fun startEditMessage(message: ChatMessage) {
        if (
            message.senderId != currentUserId ||
            message.status != MessageStatus.Sent ||
            message.isDeleted ||
            message.text.isBlank() || message.pollId != null
        ) {
            return
        }
        // 已先译后发的消息：发送翻译仍生效时，编辑框从发送人原文开始，改完按当前输入重新翻译（不把旧原文拼进译文）；
        // 发送翻译已关闭时仍是译文，免得把原文语言直接发给对方。
        val draft =
            message.originalText?.takeIf { it.isNotBlank() && sendTranslationState.value.active }
                ?: message.visibleText()
        formState.update {
            it.copy(editingMessageId = message.id, editDraft = draft, errorToken = Any(), networkError = null, errorMessage = null)
        }
    }

    fun onEditDraftChange(value: String) {
        formState.update { it.copy(editDraft = value, errorToken = Any(), networkError = null, errorMessage = null) }
    }

    fun cancelEditMessage() {
        formState.update { it.copy(editingMessageId = null, editDraft = "", errorToken = Any(), networkError = null, errorMessage = null) }
    }

    fun saveMessageEdit() {
        val messageId = formState.value.editingMessageId ?: return
        val content = formState.value.editDraft.trim()
        if (content.isBlank()) {
            formState.update { it.copy(errorToken = Any(), networkError = null, errorMessage = AppText.string(R.string.g1_message_empty)) }
            return
        }
        val plan = planOutgoing(content)
        if (plan == OutgoingPlan.Blocked) return
        viewModelScope.launch {
            // 编辑也先译后发：译文进 content，原文进 original_text；没带原文服务端会清空旧原文。
            val outgoing =
                when (plan) {
                    is OutgoingPlan.Translate -> translateOutgoing(content, plan, resume = { saveMessageEdit() }) ?: return@launch
                    else -> ComposedSend(content, null)
                }
            runCatchingCancellable {
                chatRepository.editMessageWithOriginal(roomId = roomId, messageId = messageId, content = outgoing.content, originalText = outgoing.originalText)
            }.onSuccess { edited ->
                patchContextMessage(edited)
                formState.update { it.copy(editingMessageId = null, editDraft = "", errorToken = Any(), networkError = null, errorMessage = null) }
            }.onFailure { error ->
                formState.update { it.copy(errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_edit_message_failed)) }
            }
        }
    }

    fun onSearchQueryChange(value: String) {
        formState.update {
            it.copy(searchQuery = value, searchResults = emptyList(), errorToken = Any(), networkError = null, errorMessage = null)
        }
    }

    fun clearSearch() {
        formState.update {
            it.copy(
                searchQuery = "",
                searchResults = emptyList(),
                isSearching = false,
                errorToken = Any(), networkError = null, errorMessage = null,
            )
        }
    }

    fun highlightMessage(messageId: String) {
        formState.update { it.copy(highlightedMessageId = messageId, highlightRequest = it.highlightRequest + 1) }
    }

    /**
     * 置顶栏/置顶列表的定位：每次调用都会滚动并高亮。已在当前时间线中直接定位；
     * 否则按 around_id 取上下文窗口展示（不写缓存）；服务端 404 时提示消息已不可用。
     */
    fun jumpToMessage(messageId: String) {
        if (closed.get() || messageId.isBlank()) return
        jumpJob?.cancel()
        jumpJob =
            viewModelScope.launch {
                val live = chatRepository.messages(roomId).first()
                val window = formState.value.contextWindow
                when {
                    window != null && mergeContextTimeline(window, live).any { it.id == messageId } -> highlightMessage(messageId)
                    live.any { it.id == messageId } -> {
                        formState.update { it.copy(contextWindow = null) }
                        highlightMessage(messageId)
                    }
                    else -> loadContextAndHighlight(messageId)
                }
            }
    }

    private suspend fun loadContextAndHighlight(messageId: String) {
        formState.update { it.copy(isJumpingToMessage = true, errorToken = Any(), networkError = null, errorMessage = null, errorMessageRes = null) }
        try {
            val context = chatRepository.fetchMessageContext(roomId = roomId, messageId = messageId, limit = MESSAGE_CONTEXT_LIMIT)
            val liveIds = chatRepository.messages(roomId).first().mapTo(HashSet()) { it.id }
            val targetIndex = context.indexOfFirst { it.id == messageId }
            val olderLimit = (MESSAGE_CONTEXT_LIMIT / 2).coerceAtLeast(1)
            val newerLimit = (MESSAGE_CONTEXT_LIMIT - olderLimit - 1).coerceAtLeast(1)
            val joined = context.any { it.id in liveIds }
            val window =
                MessageContextWindow(
                    id = contextWindowIds.incrementAndGet(),
                    anchorId = messageId,
                    messages = context,
                    hasOlder = targetIndex >= olderLimit,
                    hasNewer = !joined && context.size - targetIndex - 1 >= newerLimit,
                    joinedLive = joined,
                )
            formState.update {
                it.copy(
                    contextWindow = window,
                    isJumpingToMessage = false,
                    highlightedMessageId = messageId,
                    highlightRequest = it.highlightRequest + 1,
                )
            }
        } catch (cancelled: CancellationException) {
            formState.update { it.copy(isJumpingToMessage = false) }
            throw cancelled
        } catch (_: MessageUnavailableException) {
            formState.update {
                it.copy(isJumpingToMessage = false, errorToken = Any(), networkError = null, errorMessageRes = null, errorMessage = AppText.string(R.string.pinned_message_unavailable))
            }
            // 置顶目标已不可用：同步刷新置顶栏。
            refreshPinnedMessages()
        } catch (error: Exception) {
            formState.update {
                it.copy(
                    isJumpingToMessage = false,
                    errorToken = Any(),
                    networkError = null,
                    errorMessageRes = null,
                    errorMessage = error.message?.takeIf { it.isNotBlank() }?.let { localizeServerError(error) } ?: AppText.string(R.string.pinned_message_jump_failed),
                )
            }
        }
    }

    /** 离开上下文窗口，回到最新消息（缓存中的连续历史）并滚到底部。 */
    fun returnToLatestMessages() {
        jumpJob?.cancel()
        formState.update { it.copy(contextWindow = null, isJumpingToMessage = false, scrollToLatestRequest = it.scrollToLatestRequest + 1) }
    }

    /** 动作结果回写到上下文窗口（窗口中未缓存的消息不会随缓存更新）。 */
    private fun patchContextMessage(updated: ChatMessage?) {
        if (updated == null) return
        formState.update { state ->
            val window = state.contextWindow ?: return@update state
            if (window.messages.none { it.id == updated.id }) return@update state
            state.copy(contextWindow = window.copy(messages = window.messages.map { if (it.id == updated.id) updated else it }))
        }
    }

    private fun leaveMessageContextForSend() {
        if (formState.value.contextWindow != null) returnToLatestMessages()
    }

    private fun updateContextWindow(windowId: Long, transform: (MessageContextWindow) -> MessageContextWindow) {
        formState.update { state ->
            val window = state.contextWindow?.takeIf { it.id == windowId } ?: return@update state
            state.copy(contextWindow = transform(window))
        }
    }

    private fun loadOlderContextMessages(window: MessageContextWindow) {
        if (window.isLoadingOlder || !window.hasOlder) return
        val beforeId = window.messages.firstOrNull()?.id ?: return
        updateContextWindow(window.id) { it.copy(isLoadingOlder = true) }
        viewModelScope.launch {
            try {
                val older = chatRepository.fetchMessagesDetached(roomId = roomId, beforeId = beforeId, limit = CONTEXT_PAGE_LIMIT)
                updateContextWindow(window.id) { current ->
                    val ids = current.messages.mapTo(HashSet()) { it.id }
                    val added = older.filterNot { it.id in ids }
                    current.copy(
                        messages = added + current.messages,
                        hasOlder = added.isNotEmpty() && older.size >= CONTEXT_PAGE_LIMIT,
                        isLoadingOlder = false,
                        revision = current.revision + 1,
                    )
                }
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                updateContextWindow(window.id) { it.copy(isLoadingOlder = false) }
                formState.update { it.copy(errorToken = Any(), networkError = null, errorMessageRes = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_load_history_failed)) }
            }
        }
    }

    /** 上下文窗口滚到底部附近时向后翻页；与缓存重叠后不再翻页，时间线并入缓存。 */
    fun loadNewerContextMessages() {
        val window = formState.value.contextWindow ?: return
        if (window.isLoadingNewer || !window.hasNewer) return
        val sinceId = window.messages.lastOrNull()?.id ?: return
        updateContextWindow(window.id) { it.copy(isLoadingNewer = true) }
        viewModelScope.launch {
            try {
                val newer = chatRepository.fetchMessagesDetached(roomId = roomId, sinceId = sinceId, limit = CONTEXT_PAGE_LIMIT)
                val liveIds = chatRepository.messages(roomId).first().mapTo(HashSet()) { it.id }
                val joined = newer.any { it.id in liveIds }
                updateContextWindow(window.id) { current ->
                    val ids = current.messages.mapTo(HashSet()) { it.id }
                    val added = newer.filterNot { it.id in ids }
                    current.copy(
                        messages = current.messages + added,
                        hasNewer = !joined && added.isNotEmpty() && newer.size >= CONTEXT_PAGE_LIMIT,
                        joinedLive = current.joinedLive || joined,
                        isLoadingNewer = false,
                        revision = current.revision + 1,
                    )
                }
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                updateContextWindow(window.id) { it.copy(isLoadingNewer = false) }
                formState.update { it.copy(errorToken = Any(), networkError = null, errorMessageRes = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_load_history_failed)) }
            }
        }
    }

    /** 刷新置顶栏（进入聊天、pin_update、自己置顶/取消置顶之后）；失败时保留当前展示。 */
    fun refreshPinnedMessages() {
        if (closed.get() || !pinnedEndpointSupported) return
        pinnedRefreshJob?.cancel()
        pinnedRefreshJob =
            viewModelScope.launch {
                try {
                    val pinned = chatRepository.fetchPinnedMessages(roomId)
                    if (pinned == null) pinnedEndpointSupported = false
                    formState.update { it.copy(serverPinnedMessages = pinned) }
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (_: Exception) {
                    // 静默：置顶栏保留上一次结果（或回退到已加载消息）。
                }
            }
    }

    fun openLocalSearchResult(messageId: String) {
        formState.update {
            it.copy(
                searchQuery = "",
                searchResults = emptyList(),
                isSearching = false,
                highlightedMessageId = messageId,
                highlightRequest = it.highlightRequest + 1,
                errorToken = Any(), networkError = null, errorMessage = null,
            )
        }
    }

    fun searchMessages() {
        val query = formState.value.searchQuery
        viewModelScope.launch {
            val normalized = query.trim()
            if (normalized.isBlank()) {
                formState.update {
                    it.copy(searchQuery = "", searchResults = emptyList(), isSearching = false, errorToken = Any(), networkError = null, errorMessage = null)
                }
                return@launch
            }
            formState.update { it.copy(searchQuery = normalized, isSearching = true, errorToken = Any(), networkError = null, errorMessage = null) }
            runCatchingCancellable {
                chatRepository.searchMessages(roomId = roomId, query = normalized)
            }.onSuccess { results ->
                formState.update { it.copy(searchResults = results, isSearching = false) }
            }.onFailure { error ->
                formState.update {
                    it.copy(searchResults = emptyList(), isSearching = false, errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_search_messages_failed))
                }
            }
        }
    }

    fun loadOlderMessages() {
        formState.value.contextWindow?.let { window ->
            loadOlderContextMessages(window)
            return
        }
        if (formState.value.isLoadingOlder || !formState.value.hasOlderMessages) return
        viewModelScope.launch {
            formState.update { it.copy(isLoadingOlder = true, errorToken = Any(), networkError = null, errorMessage = null) }
            runCatchingCancellable {
                chatRepository.loadOlderMessages(roomId, limit = OLDER_HISTORY_PAGE_SIZE)
            }.onSuccess { loaded ->
                formState.update { it.copy(isLoadingOlder = false, hasOlderMessages = loaded) }
            }.onFailure { error ->
                formState.update { it.copy(isLoadingOlder = false, errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_load_history_failed)) }
            }
        }
    }

    fun sendDraft(): Boolean {
        commitComposerComposition()
        if (!canSendComposer) return false
        val translation = sendTranslationState.value
        if (translation.active) return sendDraftTranslated(translation)
        return dispatchDraft(sendText = null)
    }

    /** 发送前翻译对一段待发文字的处理方式。 */
    private sealed interface OutgoingPlan {
        /** 不翻译，按原文发送（没开 / 没有可翻译内容 / 已是目标语言 / 收藏夹）。 */
        data object AsIs : OutgoingPlan

        /** 不能发送：原因已写入 [sendTranslationFailure]，正文留在输入框。 */
        data object Blocked : OutgoingPlan

        data class Translate(val source: TranslationLanguage, val target: TranslationLanguage) : OutgoingPlan
    }

    /**
     * 判定 [text] 发送前是否翻译。[state] 默认取当前会话的发送翻译状态；转发附言等发往别的会话时传入按目标会话算出的状态。
     * E2EE 下锁定档一律不发（给出原因），可选档在 [SendTranslationPolicy.effectiveTier] 已关闭入口。
     */
    private fun planOutgoing(text: String, state: SendTranslationUiState = sendTranslationState.value, target: TranslationLanguage = state.target): OutgoingPlan {
        if (!state.active) return OutgoingPlan.AsIs
        val trimmed = text.trim()
        if (trimmed.isEmpty()) return OutgoingPlan.AsIs
        if (settingsRepository?.settings?.value?.messageRuntime?.isE2ee == true) {
            sendTranslationFailure.value = TranslationFailureKind.E2eeDisabled
            return OutgoingPlan.Blocked
        }
        return when (val decision = SendTranslationPolicy.decide(trimmed, target)) {
            SendTranslationPolicy.Decision.TooLong -> {
                sendTranslationFailure.value = TranslationFailureKind.TextTooLong
                OutgoingPlan.Blocked
            }
            SendTranslationPolicy.Decision.SendOriginal -> OutgoingPlan.AsIs
            is SendTranslationPolicy.Decision.Translate -> OutgoingPlan.Translate(decision.source, decision.target)
        }
    }

    /** 译文回来后的组合：保留原文的开关取账号设置“发出翻译时保留原文”（缺省开）。 */
    private fun composeTranslated(original: String, translated: String?): ComposedSend =
        SendTranslationComposer.compose(original, translated, userSettingsNow?.translateKeepOriginal ?: true)

    private fun translationFailureKindOf(error: Throwable): com.redcode.im.androidapp.data.translation.TranslationFailureKind =
        (error as? com.redcode.im.androidapp.data.translation.TranslationFailure)?.kind ?: TranslationFailureKind.Unknown

    /** “译到输入框”暂存的原文（仍与输入框里的译文对得上，且账号设置要求保留原文）；用于 AsIs 路径的 `original_text`。 */
    private fun stashedOriginalFor(text: String): String? {
        val stash = translateStash ?: return null
        if (userSettingsNow?.translateKeepOriginal == false) return null
        return stash.original.takeIf { TranslateToInputPolicy.stillApplies(stash.filled, text) }
    }

    private fun setTranslateStash(stash: TranslateToInputStash?) {
        translateStash = stash
        stashActive.value = stash != null
    }

    /**
     * 附件说明文字 / 编辑 / 转发附言这类“一次性”文字的发送前翻译：按 [plan] 译好并组合成 [ComposedSend]；
     * 失败返回 null（原因已写入 [sendTranslationFailure]，不发原文）。首次使用说明未确认时不发任何文字，弹出说明并返回 null。
     */
    private suspend fun translateOutgoing(
        text: String,
        plan: OutgoingPlan.Translate,
        resume: (() -> Unit)?,
        showBusy: Boolean = true,
    ): ComposedSend? {
        val repository = translationRepository ?: return null
        if (translationConsentStore?.translationDisclosureAccepted?.first() != true) {
            disclosureResume = resume
            sendTranslationDisclosure.value = true
            return null
        }
        sendTranslationFailure.value = null
        if (showBusy) sendTranslationBusy.value = true
        return try {
            composeTranslated(text, repository.translate(text.trim(), plan.source, plan.target).text)
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (error: Throwable) {
            sendTranslationFailure.value = translationFailureKindOf(error)
            null
        } finally {
            if (showBusy) sendTranslationBusy.value = false
        }
    }

    /**
     * 发送前翻译：先把正文译成目标语言；对方只收到译文，“保留原文”开启时原文随请求的 `original_text` 发给服务端
     * （只回给发送人本人，气泡里显示在译文下方）。
     * 译文回来之前输入框保持原样；翻译失败（含离线、服务端未启用、E2EE）一律不发原文，
     * 正文与引用留在输入框，提示原因后可重试（可选档也可关掉开关再发原文）。
     */
    private fun sendDraftTranslated(state: SendTranslationUiState): Boolean {
        if (state.busy) return false
        flushPendingEmoji()
        val original = composerState.text.toString().trim()
        if (original.isBlank()) return false
        val plan = planOutgoing(original, state)
        if (plan == OutgoingPlan.Blocked) return false
        // 没有可翻译内容 / 已是目标语言：按原文发（“译到输入框”后改过的译文在这里带上暂存原文）。
        if (plan !is OutgoingPlan.Translate) return dispatchDraft(sendText = null)
        val repository = translationRepository ?: return false
        sendTranslationFailure.value = null
        sendTranslationBusy.value = true
        val revisionAtStart = draftRevision
        val editRevisionAtStart = currentEditRevision()
        val quoteAtStart = formState.value.quotedMessage
        val linkPreviewAtStart = linkPreviewDraftState.value
        sendTranslationJob?.cancel()
        sendTranslationJob =
            viewModelScope.launch {
                try {
                    if (translationConsentStore?.translationDisclosureAccepted?.first() != true) {
                        disclosureResume = { sendDraft() }
                        sendTranslationDisclosure.value = true
                        return@launch
                    }
                    val result = repository.translate(original, plan.source, plan.target)
                    val composed = composeTranslated(original, result.text)
                    val unchanged = draftRevision == revisionAtStart && currentEditRevision() == editRevisionAtStart &&
                        composerState.text.toString().trim() == original
                    if (unchanged) {
                        dispatchDraft(sendText = composed.content, originalText = composed.originalText)
                    } else {
                        // 等译文期间用户又改了输入框：译文照发，输入框与引用保持用户当前的样子；链接预览令牌沿用发送那一刻的。
                        sendTranslatedDetached(composed, quoteAtStart?.id, linkPreviewAtStart)
                    }
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (error: Throwable) {
                    sendTranslationFailure.value = translationFailureKindOf(error)
                } finally {
                    sendTranslationBusy.value = false
                }
            }
        return true
    }

    /** “译到输入框”：把输入框正文译成目标语言填回输入框（原文暂存在内存），发送人可以先改再发。 */
    fun translateDraftToInput(): Boolean {
        commitComposerComposition()
        val state = sendTranslationState.value
        if (!state.visible || state.busy) return false
        flushPendingEmoji()
        val original = composerState.text.toString().trim()
        if (original.isBlank()) return false
        if (settingsRepository?.settings?.value?.messageRuntime?.isE2ee == true) {
            sendTranslationFailure.value = TranslationFailureKind.E2eeDisabled
            return false
        }
        val translate =
            when (val decision = SendTranslationPolicy.decide(original, state.target)) {
                SendTranslationPolicy.Decision.TooLong -> {
                    sendTranslationFailure.value = TranslationFailureKind.TextTooLong
                    return false
                }
                // 已经是目标语言或没有可翻译文字：没有可填的译文。
                SendTranslationPolicy.Decision.SendOriginal -> return false
                is SendTranslationPolicy.Decision.Translate -> decision
            }
        val repository = translationRepository ?: return false
        sendTranslationFailure.value = null
        sendTranslationBusy.value = true
        val revisionAtStart = draftRevision
        sendTranslationJob?.cancel()
        sendTranslationJob =
            viewModelScope.launch {
                try {
                    if (translationConsentStore?.translationDisclosureAccepted?.first() != true) {
                        disclosureResume = { translateDraftToInput() }
                        sendTranslationDisclosure.value = true
                        return@launch
                    }
                    val translated = repository.translate(original, translate.source, translate.target).text.trim()
                    val unchanged = draftRevision == revisionAtStart && composerState.text.toString().trim() == original
                    // 等译文期间用户又改了输入框：不覆盖用户正在写的内容。
                    if (!unchanged || translated.isEmpty() || translated == original) return@launch
                    setTranslateStash(TranslateToInputStash(original = original, filled = translated))
                    draftRevision += 1
                    setComposerText(translated)
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (error: Throwable) {
                    sendTranslationFailure.value = translationFailureKindOf(error)
                } finally {
                    sendTranslationBusy.value = false
                }
            }
        return true
    }

    private suspend fun sendTranslatedDetached(composed: ComposedSend, quotedMessageId: String?, linkPreview: V4LinkPreviewDraft) {
        textSendMutex.withLock {
            runCatchingCancellable {
                val preview = v4LinkPreviewTokenForSend(linkPreview, composed.content)
                if (preview != null) {
                    chatRepository.sendLinkPreviewWithOriginal(
                        roomId = roomId,
                        senderId = currentUserId,
                        senderName = currentUserName,
                        text = composed.content,
                        quotedMessageId = quotedMessageId,
                        linkPreviewToken = preview.token,
                        draftPreview = preview.preview,
                        originalText = composed.originalText,
                    )
                } else {
                    chatRepository.sendTextWithOriginal(
                        roomId = roomId,
                        senderId = currentUserId,
                        senderName = currentUserName,
                        text = composed.content,
                        quotedMessageId = quotedMessageId,
                        originalText = composed.originalText,
                    )
                }
            }.onFailure { error ->
                if (error is CancellationException) throw error
                notePeerAccountDeleted(error)
                formState.update {
                    it.copy(
                        errorToken = Any(),
                        errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_send_failed),
                        networkError = error.networkErrorPresentation(),
                    )
                }
            }
        }
    }

    /**
     * 发出输入框里的文字；[sendText] 非空时发它（发送前翻译的译文），[originalText] 是随它发给服务端的发送人原文。
     * 没给 [originalText] 时取“译到输入框”暂存的原文（输入框里的译文仍对得上时）。失败时仍把原正文还给输入框。
     */
    private fun dispatchDraft(sendText: String?, originalText: String? = null): Boolean {
        leaveMessageContextForSend()
        flushPendingEmoji()
        recoveredDraft = null
        val stateAtSend = formState.value
        val composerText = composerState.text.toString()
        val text = sendText ?: composerText
        val stashAtSend = translateStash
        val originalForSend = originalText ?: if (sendText == null) stashedOriginalFor(composerText) else null
        setTranslateStash(null)
        val quotedMessage = stateAtSend.quotedMessage
        val quotedMessageId = quotedMessage?.id
        val draftRevisionAtSend = draftRevision
        typingReporter.stop()
        // 011 FR-022：预览条为 Ready 且网址仍在正文里才带 token；发送后预览条清空。
        val linkPreviewForSend = v4LinkPreviewTokenForSend(linkPreviewDraftState.value, text)
        linkPreviewJob?.cancel()
        linkPreviewDraftState.value = V4LinkPreviewDraft.None
        setComposerText("")
        val editRevisionAtSend = currentEditRevision()
        formState.update { it.copy(quotedMessage = null, errorToken = Any(), networkError = null, errorMessage = null) }
        viewModelScope.launch {
            textSendMutex.withLock {
                runCatchingCancellable {
                    if (linkPreviewForSend != null) {
                        chatRepository.sendLinkPreviewWithOriginal(
                            roomId = roomId,
                            senderId = currentUserId,
                            senderName = currentUserName,
                            text = text,
                            quotedMessageId = quotedMessageId,
                            linkPreviewToken = linkPreviewForSend.token,
                            draftPreview = linkPreviewForSend.preview,
                            originalText = originalForSend,
                        )
                    } else {
                        chatRepository.sendTextWithOriginal(
                            roomId = roomId,
                            senderId = currentUserId,
                            senderName = currentUserName,
                            text = text,
                            quotedMessageId = quotedMessageId,
                            originalText = originalForSend,
                        )
                    }
                }.onSuccess {
                    val unchanged = draftRevision == draftRevisionAtSend && currentEditRevision() == editRevisionAtSend
                    formState.update { state ->
                        if (unchanged) state.copy(errorToken = Any(), networkError = null, errorMessage = null) else state
                    }
                }.onFailure { error ->
                    if (error is CancellationException) throw error
                    notePeerAccountDeleted(error)
                    val failureToken = Any()
                    val unchanged = draftRevision == draftRevisionAtSend && currentEditRevision() == editRevisionAtSend &&
                        composerState.text.isEmpty() && composerState.composition == null
                    if (unchanged) {
                        setComposerText(composerText)
                        // 译到输入框的暂存原文随正文一起还给输入框，下次发送仍带上。
                        if (stashAtSend != null) setTranslateStash(stashAtSend)
                    }
                    val recoveryEditRevision = currentEditRevision()
                    formState.update { state ->
                        if (unchanged) {
                            (error as? com.redcode.im.androidapp.data.chat.MessageSendFailure)?.let {
                                recoveredDraft = RecoveredDraft(it.localMessageId, draftRevisionAtSend, recoveryEditRevision, composerText, quotedMessageId, failureToken)
                            }
                            state.copy(
                                quotedMessage = quotedMessage,
                                errorToken = failureToken, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_send_failed),
                                networkError = error.networkErrorPresentation(),
                            )
                        } else {
                            state
                        }
                    }
                }
            }
        }
        return true
    }

    /**
     * 011 T052：直接发送一段文字（空会话问候 👋），不经输入框、不影响草稿与引用；失败给出错误提示。
     */
    fun sendQuickText(text: String) {
        if (text.isBlank()) return
        viewModelScope.launch {
            textSendMutex.withLock {
                try {
                    chatRepository.sendText(roomId = roomId, senderId = currentUserId, senderName = currentUserName, text = text, quotedMessageId = null)
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (error: Exception) {
                    notePeerAccountDeleted(error)
                    formState.update {
                        it.copy(
                            errorToken = Any(),
                            errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_send_failed),
                            networkError = error.networkErrorPresentation(),
                        )
                    }
                }
            }
        }
    }

    /**
     * 附件说明文字先译后发：返回要发的说明文字与原文；翻译被拦下或失败返回 null（原因已提示，不发附件）。
     * 没有说明文字、发送翻译未生效、说明文字无需翻译时原样发送（输入框里“译到输入框”的译文带上暂存原文）。
     */
    private suspend fun outgoingCaptionFor(caption: String?, fromComposer: Boolean): ComposedSend? {
        val text = caption.orEmpty()
        if (text.isBlank()) return ComposedSend(text, null)
        val plan = planOutgoing(text)
        val outgoing =
            when (plan) {
                OutgoingPlan.Blocked -> null
                is OutgoingPlan.Translate -> translateOutgoing(text, plan, resume = null)
                OutgoingPlan.AsIs -> ComposedSend(text, if (fromComposer) stashedOriginalFor(text) else null)
            }
        if (outgoing == null) reportTranslationFailureToUser()
        return outgoing
    }

    /** 发送前翻译失败：把原因放到页面提示（附件发送面板盖住了输入栏上的翻译条）；首次使用说明弹层另有提示，不重复。 */
    private fun reportTranslationFailureToUser() {
        val kind = sendTranslationFailure.value ?: return
        showError(AppText.string(R.string.send_translation_failed) + "\n" + AppText.string(translationFailureRes(kind)))
    }

    fun sendAttachmentReference(
        attachment: MessageAttachment,
        type: MessagePartType = MessagePartType.File,
        text: String? = composerState.text.toString() + pendingEmoji,
    ) {
        if (!canSendComposer) return
        leaveMessageContextForSend()
        flushPendingEmoji()
        val draftAtSend = composerState.text.toString()
        val quotedMessageId = formState.value.quotedMessage?.id
        val draftRevisionAtSend = draftRevision
        val editRevisionAtSend = currentEditRevision()
        viewModelScope.launch {
            val outgoingCaption = outgoingCaptionFor(text, fromComposer = text == draftAtSend) ?: return@launch
            runCatchingCancellable {
                chatRepository.sendAttachmentReferenceWithOriginal(
                    roomId = roomId,
                    senderId = currentUserId,
                    senderName = currentUserName,
                    text = if (text == null) null else outgoingCaption.content,
                    originalText = outgoingCaption.originalText,
                    parts =
                        listOf(
                            MessagePart(
                                position = 0,
                                type = type,
                                attachment = attachment,
                            ),
                        ),
                    quotedMessageId = quotedMessageId,
                )
            }.onSuccess {
                val clearSentDraft = draftRevision == draftRevisionAtSend && currentEditRevision() == editRevisionAtSend &&
                    composerState.composition == null && composerState.text.toString() == draftAtSend && formState.value.quotedMessage?.id == quotedMessageId
                if (clearSentDraft) setComposerText("")
                formState.update { state ->
                    state.copy(
                        quotedMessage = if (clearSentDraft) null else state.quotedMessage,
                        errorToken = Any(), networkError = null, errorMessage = null,
                    )
                }
            }.onFailure { error ->
                notePeerAccountDeleted(error)
                formState.update { it.copy(errorToken = Any(), networkError = error.networkErrorPresentation(), errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_send_attachment_failed)) }
            }
        }
    }

    fun uploadAndSendAttachment(
        file: AttachmentUploadPayload,
        type: MessagePartType,
        snapshot: AttachmentSendDraftSnapshot? = null,
        requirePolicy: Boolean = false,
        onAccepted: () -> Unit = {},
        onNotAccepted: () -> Unit = {},
        onUnknown: () -> Unit = {},
    ) = uploadAndSendAttachment(file, type, null, true, snapshot, requirePolicy, onAccepted, onNotAccepted, onUnknown)

    fun uploadAndSendAttachment(
        file: AttachmentUploadPayload,
        type: MessagePartType,
        text: String?,
        snapshot: AttachmentSendDraftSnapshot? = null,
        requirePolicy: Boolean = false,
        onAccepted: () -> Unit = {},
        onNotAccepted: () -> Unit = {},
        onUnknown: () -> Unit = {},
    ) = uploadAndSendAttachment(file, type, text, false, snapshot, requirePolicy, onAccepted, onNotAccepted, onUnknown)

    private fun uploadAndSendAttachment(
        file: AttachmentUploadPayload,
        type: MessagePartType,
        text: String?,
        useComposerText: Boolean,
        snapshot: AttachmentSendDraftSnapshot?,
        requirePolicy: Boolean,
        onAccepted: () -> Unit,
        onNotAccepted: () -> Unit,
        onUnknown: () -> Unit,
    ) {
        if (closed.get() || isAttachmentUploading) {
            if (!closed.get()) showError(if (formState.value.uncertainAttachmentId != null) AppText.string(R.string.g1_attachment_state_uncertain) else AppText.string(R.string.g1_attachment_sending_wait))
            onNotAccepted()
            return
        }
        leaveMessageContextForSend()
        val waitingForComposition = snapshot == null && composerState.composition != null
        val initialSnapshot = snapshot ?: if (!waitingForComposition) attachmentSendDraftSnapshot() else null
        formState.update { it.copy(isUploadingAttachment = true, errorToken = Any(), networkError = null, errorMessage = null) }
        if (waitingForComposition) showError(AppText.string(R.string.g1_attachment_finish_input))
        attachmentUploadJob = attachmentScope.launch(start = CoroutineStart.UNDISPATCHED) {
            val ownership = AtomicReference<AttachmentHandoffState?>(null)
            val selfJob = coroutineContext[Job]
            var hubMessageId: String? = null
            val accept = {
                if (ownership.compareAndSet(null, AttachmentHandoffState.Accepted)) onAccepted()
            }
            val markUnknown: (String) -> Unit = { messageId ->
                if (ownership.compareAndSet(null, AttachmentHandoffState.Unknown)) {
                    uncertainAttachment.set(UncertainAttachment(messageId, onAccepted, onNotAccepted))
                    formState.update { it.copy(uncertainAttachmentId = messageId, errorToken = Any(), networkError = null, errorMessage = AppText.string(R.string.g1_attachment_state_uncertain)) }
                    onUnknown()
                }
            }
            try {
            val draftSnapshot = initialSnapshot ?: run {
                val finished = withTimeoutOrNull(30_000) {
                    do {
                        snapshotFlow { composerState.composition }.first { it == null }
                    } while (composerState.composition != null)
                    true
                } ?: false
                if (!finished) {
                    showError(AppText.string(R.string.g1_attachment_input_incomplete))
                    return@launch
                }
                attachmentSendDraftSnapshot()
            }
            val quotedMessageId = draftSnapshot.quoteId
            val draftRevisionAtSend = draftSnapshot.revision
            val editRevisionAtSend = draftSnapshot.editRevision
            val sentText = if (snapshot != null || useComposerText) draftSnapshot.text else text
            val policy = try {
                uploadPolicyRepository?.policy()
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                if (requirePolicy) {
                    formState.update { it.copy(errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_upload_policy_unavailable)) }
                    return@launch
                }
                null
            }
            if (requirePolicy && policy == null) {
                formState.update { it.copy(errorToken = Any(), networkError = null, errorMessage = AppText.string(R.string.g1_upload_policy_unavailable)) }
                return@launch
            }
            val policyError = when {
                requirePolicy && policy != null && policy.maxAttachmentsPerMessage == 0 -> AppText.string(R.string.g1_attachment_not_allowed)
                requirePolicy && policy != null && policy.maxTotalSizeMb > 0 && file.size > policy.maxTotalSizeMb.toLong() * 1024 * 1024 -> AppText.string(R.string.g1_attachment_total_too_large)
                else -> policy?.validationError(
                    partType = type.uploadPolicyPartType(),
                    mime = file.mime ?: "application/octet-stream",
                    sizeBytes = file.size,
                )
            }
            if (policyError != null) {
                formState.update { it.copy(errorToken = Any(), networkError = null, errorMessage = policyError) }
                return@launch
            }
            // 说明文字（caption）与普通文字同样先译后发；文件名与附件本身不翻译。失败不发，原因提示给用户（附件仍留在选择里可重试）。
            val outgoingCaption = outgoingCaptionFor(sentText, fromComposer = snapshot != null || useComposerText) ?: return@launch
            runCatchingCancellable {
                chatRepository.uploadAttachmentWithOriginal(
                    roomId = roomId,
                    senderId = currentUserId,
                    senderName = currentUserName,
                    file = file,
                    type = type,
                    text = if (sentText == null) null else outgoingCaption.content,
                    originalText = outgoingCaption.originalText,
                    quotedMessageId = quotedMessageId,
                    onProgress = ::updateSendProgress,
                    onPendingAcceptance = { result ->
                        when (result) {
                            is PendingAcceptanceResult.Accepted -> {
                                if (selfJob != null && hubMessageId == null) {
                                    hubMessageId = result.messageId
                                    uploadProgressHub.attach(result.messageId, selfJob)
                                }
                                accept()
                            }
                            is PendingAcceptanceResult.NotAccepted -> Unit
                            is PendingAcceptanceResult.Unknown -> markUnknown(result.messageId)
                        }
                    },
                )
            }.onSuccess {
                if (ownership.get() == AttachmentHandoffState.Unknown) return@onSuccess
                accept()
                clearUploadProgress()
                val clearSentDraft = draftRevision == draftRevisionAtSend && currentEditRevision() == editRevisionAtSend &&
                    composerState.composition == null && composerState.text.toString() == sentText && formState.value.quotedMessage?.id == quotedMessageId
                if (clearSentDraft) setComposerText("")
                formState.update { state ->
                    state.copy(
                        quotedMessage = if (clearSentDraft) null else state.quotedMessage,
                        errorToken = Any(), networkError = null, errorMessage = null,
                    )
                }
            }.onFailure { error ->
                if (error is PendingAttachmentAcceptanceUnknownException) markUnknown(error.messageId)
                if (error is CancellationException) throw error
                clearUploadProgress()
                notePeerAccountDeleted(error)
                if (ownership.get() != AttachmentHandoffState.Unknown) formState.update {
                    it.copy(errorToken = Any(), networkError = error.networkErrorPresentation(), errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_upload_attachment_failed))
                }
            }
            } finally {
                hubMessageId?.let(uploadProgressHub::detach)
                clearUploadProgress()
                formState.update { it.copy(isUploadingAttachment = false) }
                if (ownership.get() == null) onNotAccepted()
            }
        }
    }

    fun reconcileUncertainAttachment() {
        val pending = uncertainAttachment.get() ?: return
        if (closed.get() || formState.value.isUploadingAttachment || !reconcilingAttachment.compareAndSet(false, true)) return
        formState.update { it.copy(isReconcilingAttachment = true) }
        viewModelScope.launch {
            try {
                val result = chatRepository.reconcilePendingAttachment(roomId, currentUserId, pending.messageId)
                if (!closed.get() && uncertainAttachment.compareAndSet(pending, null)) {
                    try {
                        when (result) {
                            PendingAttachmentReconciliation.Accepted -> pending.onAccepted()
                            PendingAttachmentReconciliation.NotAccepted -> pending.onNotAccepted()
                        }
                    } finally {
                        formState.update {
                            it.copy(uncertainAttachmentId = null, errorToken = Any(), networkError = null, errorMessage = null)
                        }
                    }
                }
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (_: Exception) {
                if (!closed.get()) showError(AppText.string(R.string.g1_attachment_state_uncertain))
            } finally {
                reconcilingAttachment.set(false)
                formState.update { it.copy(isReconcilingAttachment = false) }
            }
        }
    }

    private fun updateSendProgress(messageId: String, progress: Float) {
        activeUploadMessageIds += messageId
        val normalized = progress.coerceIn(0f, 1f)
        val last = lastUploadProgress[messageId]
        if (normalized >= 1f || last == null || normalized - last >= 0.02f) {
            lastUploadProgress[messageId] = normalized
            formState.update {
                it.copy(sendProgress = it.sendProgress + (messageId to normalized))
            }
        }
    }

    private fun clearUploadProgress() {
        val activeIds = activeUploadMessageIds.toSet()
        if (activeIds.isEmpty()) return
        activeUploadMessageIds.clear()
        activeIds.forEach(lastUploadProgress::remove)
        formState.update {
            it.copy(sendProgress = it.sendProgress - activeIds)
        }
    }

    fun onAttachmentPickerCancelled() = Unit

    fun cacheAttachment(attachment: MessageAttachment) {
        viewModelScope.launch {
            cacheAttachmentNow(attachment)
        }
    }

    fun markAttachmentThumbnailFailed(attachment: MessageAttachment) {
        val key = attachment.thumbnailKey ?: return
        formState.update { it.copy(attachmentCacheStatus = it.attachmentCacheStatus + (key to "缓存失败")) }
    }

    fun cacheAttachmentThumbnail(attachment: MessageAttachment): Job? {
        val thumbnailKey = attachment.thumbnailKey?.takeIf { it.isNotBlank() } ?: return null
        val status = formState.value.attachmentCacheStatus[thumbnailKey]
        if (thumbnailKey in autoDownloadInFlight || status != null && status != "缓存失败") {
            return null
        }
        autoDownloadInFlight += thumbnailKey
        return viewModelScope.launch {
            try {
                cacheAttachmentNow(
                    attachment.copy(
                        key = thumbnailKey,
                        name = attachment.name?.let { it.substringBeforeLast('.') + "-thumbnail" } ?: "thumbnail",
                        mime = "image/jpeg",
                        size = null,
                    ),
                    forceRefresh = status == "缓存失败",
                )
            } finally {
                autoDownloadInFlight -= thumbnailKey
            }
        }
    }

    fun playOrPauseAudio(attachment: MessageAttachment) {
        val current = formState.value.audioPlaybackStatus[attachment.key]
        if (current?.phase == AudioPlaybackPhase.Playing) {
            audioPlaybackController.pause()
            updateAudioState(attachment.key, current.copy(phase = AudioPlaybackPhase.Paused, message = AppText.string(R.string.g1_paused)))
            return
        }
        audioPlaybackJob?.cancel()
        val generation = ++audioPlaybackGeneration
        formState.update { state ->
            state.copy(audioPlaybackStatus = state.audioPlaybackStatus.mapValues { (key, playback) ->
                if (key != attachment.key && playback.phase in setOf(AudioPlaybackPhase.Playing, AudioPlaybackPhase.Paused, AudioPlaybackPhase.Loading)) {
                    playback.copy(phase = AudioPlaybackPhase.Idle, message = null)
                } else playback
            })
        }
        if (current?.phase != AudioPlaybackPhase.Paused) audioPlaybackController.stop()
        audioPlaybackJob = viewModelScope.launch {
            val existingPath =
                usableLocalPath(current?.localPath)
                    ?: usableLocalPath(attachment.localPath)
            updateAudioState(attachment.key, AudioPlaybackState(phase = AudioPlaybackPhase.Loading, localPath = existingPath))
            runCatchingCancellable {
                val localPath =
                    existingPath
                        ?: usableLocalPath(downloadAttachmentOnIo(attachment).localPath)
                        ?: error(AppText.string(R.string.g1_audio_unavailable))
                audioPlaybackController.play(localPath) {
                    if (generation == audioPlaybackGeneration) updateAudioState(
                        attachment.key,
                        AudioPlaybackState(phase = AudioPlaybackPhase.Completed, localPath = localPath),
                    )
                }
                updateAudioState(attachment.key, AudioPlaybackState(phase = AudioPlaybackPhase.Playing, localPath = localPath))
            }.onFailure { error ->
                if (error is kotlinx.coroutines.CancellationException) throw error
                updateAudioState(
                    attachment.key,
                    AudioPlaybackState(phase = AudioPlaybackPhase.Failed, localPath = existingPath, message = localizeServerError(error) ?: AppText.string(R.string.g1_play_failed)),
                )
            }
        }
    }

    fun releaseAudio() {
        audioPlaybackJob?.cancel()
        ++audioPlaybackGeneration
        audioPlaybackController.stop()
        formState.update { state ->
            state.copy(
                audioPlaybackStatus =
                    state.audioPlaybackStatus.mapValues { (_, playback) ->
                        if (playback.phase in setOf(AudioPlaybackPhase.Playing, AudioPlaybackPhase.Paused, AudioPlaybackPhase.Loading)) {
                            playback.copy(phase = AudioPlaybackPhase.Idle, message = null)
                        } else {
                            playback
                        }
                    },
            )
        }
    }

    @Volatile
    private var attachmentUploadJob: Job? = null

    /** 用户主动取消正在进行的附件上传；传输层会随协程取消中断 OkHttp call，finally 负责清理进度与占位状态。 */
    fun cancelAttachmentUpload() {
        attachmentUploadJob?.takeIf { it.isActive }?.cancel()
    }

    fun resendMessage(messageId: String) {
        if (formState.value.uncertainAttachmentId == messageId) {
            showError(AppText.string(R.string.g1_attachment_state_uncertain))
            return
        }
        val recovery = recoveredDraft?.takeIf { it.messageId == messageId }
        val isAttachmentRetry =
            uiState.value.messages.firstOrNull { it.id == messageId }
                ?.parts?.any { it.type != MessagePartType.Text } == true
        (if (isAttachmentRetry) attachmentScope else viewModelScope).launch {
            val retryJob = coroutineContext[Job]
            if (isAttachmentRetry && retryJob != null) uploadProgressHub.attach(messageId, retryJob)
            try {
            runCatchingCancellable {
                chatRepository.resendMessage(messageId)
            }.onSuccess { sent ->
                if (sent != null && recovery != null) {
                    val sameDraft = recoveredDraft == recovery && draftRevision == recovery.revision &&
                        currentEditRevision() == recovery.editRevision && composerState.composition == null &&
                        composerState.text.toString() == recovery.text && formState.value.quotedMessage?.id == recovery.quoteId
                    if (sameDraft) setComposerText("")
                    formState.update { state ->
                        val sameError = state.errorToken === recovery.errorToken
                        state.copy(
                            quotedMessage = if (sameDraft) null else state.quotedMessage,
                            errorToken = if (sameError) null else state.errorToken,
                            networkError = if (sameError) null else state.networkError,
                            errorMessage = if (sameError) null else state.errorMessage,
                        )
                    }
                    if (recoveredDraft == recovery) recoveredDraft = null
                }
            }.onFailure { error ->
                if (error is CancellationException) throw error
                val message = localizeServerError(error) ?: AppText.string(R.string.g1_retry_failed)
                val failureToken = Any()
                if (recoveredDraft == recovery && recovery != null) recoveredDraft = recovery.copy(errorToken = failureToken)
                formState.update { it.copy(errorToken = failureToken, errorMessage = message, networkError = error.networkErrorPresentation()) }
            }
            } finally {
                if (isAttachmentRetry) uploadProgressHub.detach(messageId)
            }
        }
    }

    fun deleteMessage(messageId: String) {
        viewModelScope.launch {
            runCatchingCancellable {
                chatRepository.deleteMessage(roomId = roomId, messageId = messageId)
            }.onSuccess { deleted ->
                patchContextMessage(deleted)
            }.onFailure { error ->
                formState.update { it.copy(errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_delete_message_failed)) }
            }
        }
    }

    /** 群主/管理员撤回他人消息（DELETE /rooms/{id}/messages/{mid}）；403 时刷新权限并给出本地化提示。 */
    fun recallOthersMessage(messageId: String) {
        viewModelScope.launch {
            runCatchingCancellable {
                chatRepository.recallMessageAsManager(roomId = roomId, messageId = messageId)
            }.onSuccess { recalled ->
                patchContextMessage(recalled)
            }.onFailure { error ->
                if (error is CancellationException) throw error
                if (error.isPinPermissionDenied()) {
                    refreshPinPermission()
                    val res = serverMessageRes(error.message) ?: R.string.recall_permission_denied
                    formState.update {
                        it.copy(errorToken = Any(), networkError = null, errorMessage = PIN_DENIED_FALLBACK, errorMessageRes = res)
                    }
                } else {
                    formState.update { it.copy(errorToken = Any(), networkError = null, errorMessageRes = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_delete_message_failed)) }
                }
            }
        }
    }

    /** 刷新群成员与群设置，使置顶权限判定与服务端一致；失败静默（服务端仍会裁决）。 */
    /** 重读群资料、成员与群设置；同时按服务端结果校验本人是否仍在群里（011 审查 #6）。 */
    fun refreshPinPermission() {
        val repo = roomRepository ?: return
        membershipJob?.cancel()
        val generation = membershipGeneration.get()
        membershipJob = viewModelScope.launch {
            try {
                if (repo.getRoom(roomId) != null) {
                    if (membershipGeneration.get() == generation) removedFromGroup.value = false
                    repo.refreshMembers(roomId)
                    repo.fetchGroupSettings(roomId)
                    // 管理员列表失败（旧服务端 / 无权限）不影响成员身份判断，保留上次结果。
                    runCatchingCancellable { repo.listAdmins(roomId) }
                        .onSuccess { admins -> adminIds.value = admins.map { it.adminId }.toSet() }
                        .onFailure { if (it is CancellationException) throw it }
                }
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                if (GroupComposerBlock.isNotMemberRejection(error)) removedFromGroup.value = true
            }
        }
    }

    private fun markRemovedFromGroup() {
        membershipGeneration.incrementAndGet()
        membershipJob?.cancel()
        removedFromGroup.value = true
    }

    fun toggleMessagePinned(message: ChatMessage) {
        viewModelScope.launch {
            runCatchingCancellable {
                chatRepository.setMessagePinned(roomId = roomId, messageId = message.id, pinned = !message.isPinned)
            }.onSuccess { updated ->
                patchContextMessage(updated ?: if (message.isPinned) message.copy(isPinned = false, pinnedAt = null, pinnedBy = null) else null)
                refreshPinnedMessages()
            }.onFailure { error ->
                if (error is CancellationException) throw error
                if (error.isPinPermissionDenied()) {
                    // 权限可能已变化（被取消管理员/开关被关闭）：静默刷新权限输入，并给出本地化提示。
                    refreshPinPermission()
                    formState.update {
                        it.copy(errorToken = Any(), networkError = null, errorMessage = PIN_DENIED_FALLBACK, errorMessageRes = R.string.pin_permission_denied)
                    }
                } else {
                    formState.update { it.copy(errorToken = Any(), networkError = null, errorMessageRes = null, errorMessage = localizeServerError(error) ?: if (message.isPinned) AppText.string(R.string.g1_unpin_failed) else AppText.string(R.string.g1_pin_failed)) }
                }
            }
        }
    }

    fun toggleThumbReaction(message: ChatMessage) {
        // 019 FR-012：已删除（含按权益保留原文）的消息不能表态，服务端同样拒绝。
        if (!message.acceptsReactions) return
        val selected = message.reactions.firstOrNull { it.reactionKey == "👍" }?.hasSelf != true
        viewModelScope.launch {
            runCatchingCancellable {
                chatRepository.setReaction(roomId = roomId, messageId = message.id, reactionKey = "👍", selected = selected)
            }.onFailure { error ->
                formState.update { it.copy(errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_update_reaction_failed)) }
            }
        }
    }

    fun toggleReaction(message: ChatMessage, reactionKey: String) {
        if (!message.acceptsReactions) return
        val selected = message.reactions.firstOrNull { it.reactionKey == reactionKey }?.hasSelf != true
        viewModelScope.launch {
            runCatchingCancellable {
                chatRepository.setReaction(roomId = roomId, messageId = message.id, reactionKey = reactionKey, selected = selected)
            }.onFailure { error ->
                formState.update { it.copy(errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_update_reaction_failed)) }
            }
        }
    }

    fun toggleFavorite(message: ChatMessage) {
        val favorite = message.id !in formState.value.favoritedMessageIds
        viewModelScope.launch {
            runCatchingCancellable {
                chatRepository.favoriteMessage(roomId = roomId, messageId = message.id, favorite = favorite)
                formState.update { state ->
                    state.copy(
                        favoritedMessageIds =
                            if (favorite) {
                                state.favoritedMessageIds + message.id
                            } else {
                                state.favoritedMessageIds - message.id
                            },
                        errorToken = Any(), networkError = null, errorMessage = null,
                    )
                }
            }.onFailure { error ->
                formState.update {
                    it.copy(errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: if (favorite) AppText.string(R.string.g1_favorite_failed) else AppText.string(R.string.g1_unfavorite_failed))
                }
            }
        }
    }

    /**
     * 011 T052：多选“收藏”（原型 `sel-fav`）。逐条收藏（已收藏的不重复请求、计入成功），结束回报成功 / 失败条数；
     * 全部失败时同时给出错误提示。
     */
    fun favoriteMessages(messageIds: List<String>, onFinished: (favorited: Int, failed: Int) -> Unit = { _, _ -> }) {
        if (messageIds.isEmpty()) return
        viewModelScope.launch {
            var failed = 0
            var lastError: Exception? = null
            val done = mutableListOf<String>()
            messageIds.forEach { id ->
                if (id in formState.value.favoritedMessageIds) {
                    done += id
                    return@forEach
                }
                try {
                    chatRepository.favoriteMessage(roomId = roomId, messageId = id, favorite = true)
                    done += id
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (error: Exception) {
                    failed++
                    lastError = error
                }
            }
            formState.update { state ->
                val next = state.copy(favoritedMessageIds = state.favoritedMessageIds + done)
                if (done.isEmpty() && lastError != null) {
                    next.copy(errorToken = Any(), networkError = null, errorMessage = lastError?.let { localizeServerError(it) } ?: AppText.string(R.string.g1_favorite_failed))
                } else {
                    next
                }
            }
            onFinished(done.size, failed)
        }
    }

    fun refreshClearHistoryPermission() {
        formState.update { it.copy(canClearHistory = false) }
        viewModelScope.launch {
            val allowed = runCatchingCancellable { resolveClearHistoryPermission() }.getOrElse {
                if (it is CancellationException) throw it
                false
            }
            formState.update { it.copy(canClearHistory = allowed) }
        }
    }

    private suspend fun resolveClearHistoryPermission(): Boolean {
        val runtime = settingsRepository?.refreshGeneralSettings()?.messageRuntime ?: return false
        if (runtime.serverStorageMode != "persist") return false
        val summary = chatRepository.chats.first().firstOrNull { it.roomId == roomId } ?: return false
        return when (summary.roomType) {
            ChatRoomType.Direct -> true
            ChatRoomType.Group -> roomRepository?.getRoom(roomId)?.ownerId == currentUserId && currentUserId.isNotBlank()
            else -> false
        }
    }

    fun clearHistory() {
        if (formState.value.isClearingHistory) return
        viewModelScope.launch {
            formState.update { it.copy(isClearingHistory = true, errorToken = Any(), networkError = null, errorMessage = null) }
            runCatchingCancellable {
                val allowed = resolveClearHistoryPermission()
                formState.update { it.copy(canClearHistory = allowed) }
                check(allowed) { AppText.string(R.string.g1_clear_history_not_allowed) }
                chatRepository.clearMessages(roomId)
            }.onSuccess {
                formState.update { it.copy(isClearingHistory = false, errorToken = Any(), networkError = null, errorMessage = null) }
            }.onFailure { error ->
                if (error is CancellationException) throw error
                formState.update {
                    it.copy(isClearingHistory = false, canClearHistory = false, errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_clear_history_failed))
                }
            }
        }
    }

    // region v4 聊天页交互（011 T027 第二部分 2a）：只组合现有仓库接口，不改既有行为。

    /** 全局 E2EE 模式：转发页不提供附言（附言走明文发送接口）。 */
    val isEndToEndEncryptedForUi: Boolean
        get() = settingsRepository?.settings?.value?.messageRuntime?.isE2ee == true

    /** 长按菜单“N 人已读”与已读详情：这条消息的已读名单（现有 `GET …/reads`）。 */
    suspend fun loadMessageReads(messageId: String): List<com.redcode.im.androidapp.core.model.MessageReadInfo> =
        chatRepository.fetchMessageReads(roomId, messageId)

    /** 已读名单 + 服务端“不可查看”标志（≥100 人群 / 超过 7 天的消息不返回名单）。 */
    suspend fun loadMessageReadList(messageId: String): com.redcode.im.androidapp.core.model.MessageReadList =
        chatRepository.fetchMessageReadList(roomId, messageId)

    /** 已读详情“未读”分段：刷新群成员（失败时退回当前快照）。 */
    suspend fun loadMembersForReads(): List<com.redcode.im.androidapp.core.model.RoomMember> =
        roomRepository?.refreshMembers(roomId)?.takeIf { it.isNotEmpty() } ?: uiState.value.groupMembers

    /** v4 会话内搜索：只搜本会话（现有 `searchMessages`：本地索引 + 服务端，E2EE 只有本地）。 */
    suspend fun searchInRoom(query: String): List<ChatMessage> =
        query.trim().takeIf { it.isNotEmpty() }?.let { chatRepository.searchMessages(roomId = roomId, query = it) }.orEmpty()

    /** 转发附言：以明文文本消息发到目标会话（仅明文模式提供）。 */
    suspend fun sendPlainNote(targetRoomId: String, text: String) {
        val outgoing = translateNote(targetRoomId, text)
        chatRepository.sendTextWithOriginal(
            roomId = targetRoomId,
            senderId = currentUserId,
            senderName = currentUserName,
            text = outgoing.content,
            quotedMessageId = null,
            originalText = outgoing.originalText,
        )
    }

    /**
     * 转发附言 / 分享到会话的附言先译后发：语对按目标会话取——目标语言用目标会话的“对方语言”（会话翻译偏好
     * `translatePeerLang`），取不到就沿用账号默认语对的目标语言；原文语言按文字识别。收藏夹目标、发送翻译未生效、
     * E2EE 都按原文发。翻译失败抛 [com.redcode.im.androidapp.data.translation.TranslationFailure]（不发原文，调用方提示原因）。
     */
    private suspend fun translateNote(targetRoomId: String, text: String): ComposedSend {
        val asIs = ComposedSend(text, null)
        val entitlements = AccountEntitlements.current
        val targetSummary = chatRepository.chats.first().firstOrNull { it.roomId == targetRoomId }
        val tier = SendTranslationPolicy.effectiveTier(entitlements, translationRepository != null, endToEnd = isEndToEndEncryptedForUi, favoriteRoom = targetSummary?.roomType == ChatRoomType.Favorite)
        val (defaultSource, defaultTarget) = SendTranslationPolicy.pair(entitlements)
        val state = SendTranslationUiState(tier = tier, source = defaultSource, target = defaultTarget, optionalOn = sendTranslationOptionalOn.value)
        if (!state.active) return asIs
        val peer = targetSummary?.translatePeerLang?.let(TranslateLanguages::normalize)?.let(TranslationLanguage::fromCode)
        val target = peer ?: state.target
        return when (val decision = SendTranslationPolicy.decide(text, target)) {
            SendTranslationPolicy.Decision.TooLong ->
                throw com.redcode.im.androidapp.data.translation.TranslationFailure(TranslationFailureKind.TextTooLong)
            SendTranslationPolicy.Decision.SendOriginal -> asIs
            is SendTranslationPolicy.Decision.Translate -> {
                val repository = translationRepository ?: return asIs
                // 转发页没有说明弹层：首次使用说明未确认时不发任何文字，提示去聊天页确认。
                if (translationConsentStore?.translationDisclosureAccepted?.first() != true) {
                    throw com.redcode.im.androidapp.data.translation.TranslationFailure(TranslationFailureKind.Disabled, code = "disclosure_required")
                }
                composeTranslated(text, repository.translate(text.trim(), decision.source, decision.target).text)
            }
        }
    }

    /** v4 转发页：多条消息按时间顺序转发；明文模式才带附言能力。 */
    fun createForwardViewModel(messages: List<ChatMessage>): MessageForwardViewModel {
        val ordered = com.redcode.im.androidapp.feature.chat.v4.v4ChronologicalOrder(messages)
        return MessageForwardViewModel(
            chatRepository = chatRepository,
            sourceRoomId = roomId,
            messageIds = ordered.map { it.id },
            messagePreview = ordered.firstOrNull()?.visibleText().orEmpty(),
            noteSender = if (isEndToEndEncryptedForUi) null else ::sendPlainNote,
        )
    }

    /** 多选删除：逐条调用现有删除接口，结束后回报成功 / 失败条数。 */
    fun deleteMessages(messageIds: List<String>, onFinished: (deleted: Int, failed: Int) -> Unit) =
        hideMessages(messageIds, onFinished)

    /**
     * 019 FR-001 删除（仅自己）：从本人全部设备移除，其他人不受影响；relay_only 只删本地。
     * 结果回调成功 / 失败条数；全部失败时同时给出错误提示。
     */
    fun hideMessages(messageIds: List<String>, onFinished: (deleted: Int, failed: Int) -> Unit = { _, _ -> }) {
        if (messageIds.isEmpty()) return
        viewModelScope.launch {
            try {
                val result = chatRepository.hideMessages(roomId = roomId, messageIds = messageIds)
                removeContextMessages(result.succeededIds)
                onFinished(result.succeededIds.size, result.failedCount)
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                formState.update {
                    it.copy(errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.v4_019c_delete_failed))
                }
                onFinished(0, messageIds.size)
            }
        }
    }

    /**
     * 019 FR-002 撤回（双方不可见）：自己的消息，或群主 / 管理员撤回群里的消息；私聊删除确认框勾选“同时为对方删除”也走这里。
     * 403 时刷新群权限并提示。
     */
    fun recallMessages(messageIds: List<String>, onFinished: (recalled: Int, failed: Int) -> Unit = { _, _ -> }) {
        if (messageIds.isEmpty()) return
        viewModelScope.launch {
            try {
                val result = chatRepository.recallMessages(roomId = roomId, messageIds = messageIds)
                result.succeededIds.forEach { id -> chatRepository.messages(roomId).first().firstOrNull { it.id == id }?.let(::patchContextMessage) }
                onFinished(result.succeededIds.size, result.failedCount)
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                if (error.isPinPermissionDenied()) refreshPinPermission()
                val res = serverMessageRes(error.message)
                formState.update {
                    if (res != null) {
                        it.copy(errorToken = Any(), networkError = null, errorMessage = PIN_DENIED_FALLBACK, errorMessageRes = res)
                    } else {
                        it.copy(errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.v4_019c_recall_failed))
                    }
                }
                onFinished(0, messageIds.size)
            }
        }
    }

    private fun removeContextMessages(ids: Collection<String>) {
        if (ids.isEmpty()) return
        val removed = ids.toSet()
        formState.update { state ->
            val window = state.contextWindow ?: return@update state
            if (window.messages.none { it.id in removed }) return@update state
            state.copy(contextWindow = window.copy(messages = window.messages.filterNot { it.id in removed }))
        }
    }

    fun refreshPeerEvents() {
        viewModelScope.launch {
            val response =
                try {
                    chatRepository.fetchPeerEvents(roomId)
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (_: Exception) {
                    null
                }
            _peerEvents.value = response?.toDomain().orEmpty()
            // 读取失败时保持上次结果，不因一次网络错误解除锁定。
            if (response != null) _peerRemovedYou.value = response.removedByPeer
        }
    }

    /** 置顶列表“全部取消”：逐条取消置顶，结束后刷新置顶栏并回报失败条数。 */
    fun unpinAll(messages: List<ChatMessage>, onFinished: (failed: Int) -> Unit) {
        viewModelScope.launch {
            var failed = 0
            messages.forEach { message ->
                try {
                    val updated = chatRepository.setMessagePinned(roomId = roomId, messageId = message.id, pinned = false)
                    patchContextMessage(updated ?: message.copy(isPinned = false, pinnedAt = null, pinnedBy = null))
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (_: Exception) {
                    failed += 1
                }
            }
            refreshPinnedMessages()
            onFinished(failed)
        }
    }

    // endregion

    fun forwardTo(targetRoomId: String, message: ChatMessage) {
        if (formState.value.isForwarding || message.id.startsWith("local-") || message.pollId != null) return
        viewModelScope.launch {
            formState.update { it.copy(isForwarding = true, errorToken = Any(), networkError = null, errorMessage = null) }
            runCatchingCancellable {
                chatRepository.forwardMessage(targetRoomId = targetRoomId, originalMessageId = message.id)
            }.onSuccess {
                formState.update { it.copy(isForwarding = false, errorToken = Any(), networkError = null, errorMessage = null) }
            }.onFailure { error ->
                formState.update {
                    it.copy(isForwarding = false, errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_forward_message_failed))
                }
            }
        }
    }

    fun markRead() {
        viewModelScope.launch {
            markReadNow()
        }
    }

    private suspend fun markReadNow() {
        try {
            chatRepository.markRead(roomId)
        } catch (error: CancellationException) {
            throw error
        } catch (error: Exception) {
            formState.update { it.copy(errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_update_read_state_failed)) }
        }
    }

    private fun updateAudioState(key: String, playback: AudioPlaybackState) {
        formState.update { state ->
            state.copy(audioPlaybackStatus = state.audioPlaybackStatus + (key to playback))
        }
    }

    private suspend fun cacheAttachmentNow(attachment: MessageAttachment, forceRefresh: Boolean = false) {
        formState.update {
            it.copy(
                attachmentCacheStatus = it.attachmentCacheStatus + (attachment.key to "缓存中"),
                errorToken = Any(), networkError = null, errorMessage = null,
            )
        }
        // Room 的 Flow.first 与消息 local_path 回写不能继承 Compose 的 Main dispatcher。
        // 先在调用线程取得锁，再把下载、解密、文件缓存和 Room 更新整体移到 IO。
        val cacheLock = attachmentCacheLock(attachment.key)
        runCatchingCancellable {
            withContext(Dispatchers.IO) {
                cacheLock.withLock {
                    chatRepository.downloadAndCacheAttachment(roomId = roomId, attachment = attachment, forceRefresh = forceRefresh)
                }
            }
        }.onSuccess { cached ->
            formState.update {
                it.copy(
                    attachmentCacheStatus =
                        it.attachmentCacheStatus + (attachment.key to (cached.localPath ?: "已缓存")),
                    // 上下文窗口中未缓存的消息不会随 Room 回写更新：同步本地路径。
                    contextWindow =
                        it.contextWindow?.let { window ->
                            val localPath = cached.localPath ?: return@let window
                            window.copy(messages = window.messages.map { message -> message.withAttachmentLocalPath(attachment.key, localPath) })
                        },
                )
            }
        }.onFailure { error ->
            formState.update {
                it.copy(
                    attachmentCacheStatus = it.attachmentCacheStatus + (attachment.key to "缓存失败"),
                    errorToken = Any(), networkError = null, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_attachment_cache_failed),
                )
            }
        }
    }

    private suspend fun downloadAttachmentOnIo(attachment: MessageAttachment): MessageAttachment =
        attachmentCacheLock(attachment.key).let { cacheLock ->
            withContext(Dispatchers.IO) {
                cacheLock.withLock {
                    chatRepository.downloadAndCacheAttachment(roomId = roomId, attachment = attachment)
                }
            }
        }

    private fun usableLocalPath(path: String?): String? =
        path?.takeIf { it.isNotBlank() && File(it).isFile }

    private fun attachmentCacheLock(key: String): Mutex =
        attachmentCacheLocks.getOrPut(key) { Mutex() }

    private fun updateChatPreferences(transform: (ChatRoomPreferences) -> ChatRoomPreferences) {
        viewModelScope.launch {
            chatPreferenceStore.updateChatPreferences(roomId, transform)
        }
    }
}

private fun MessagePartType.uploadPolicyPartType(): String =
    when (this) {
        MessagePartType.Image -> "image"
        MessagePartType.Video -> "video"
        MessagePartType.Audio -> "audio"
        MessagePartType.Text, MessagePartType.File -> "file"
    }
