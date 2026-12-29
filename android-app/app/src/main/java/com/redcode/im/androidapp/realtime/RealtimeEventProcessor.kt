package com.redcode.im.androidapp.realtime

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatMessageQuote
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessageCompatibility
import com.redcode.im.androidapp.crash.RedCodeChatTrace
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartExtras
import com.redcode.im.androidapp.core.model.MessageSystemEvent
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.memberFallbackDisplayName
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.wireExtra
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.BackendMessageAttachment
import com.redcode.im.androidapp.data.chat.BackendMessagePart
import com.redcode.im.androidapp.data.chat.BackendQuotedMessage
import com.redcode.im.androidapp.data.chat.ChatEncryptionMetadata
import com.redcode.im.androidapp.data.chat.ReadWatermark
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.e2ee.E2eeMessageSource
import com.redcode.im.androidapp.e2ee.IncomingChatMessageResolver
import com.redcode.im.androidapp.e2ee.PlaintextIncomingMessageResolver
import com.redcode.im.androidapp.e2ee.E2eeRoomEventHandling
import com.redcode.im.androidapp.e2ee.PlaintextE2eeRoomEventHandler
import com.redcode.im.androidapp.persistence.RoomChatRepository
import java.time.Instant
import java.time.OffsetDateTime
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicBoolean
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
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
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

class RealtimeEventProcessor(
    private val chatCache: RealtimeChatCache,
    private val contactsRepository: ContactsRepository,
    private val currentUserIdProvider: () -> String?,
    incomingResolver: IncomingChatMessageResolver? = null,
    private val roomEvents: E2eeRoomEventHandling = PlaintextE2eeRoomEventHandler,
    private val refreshRoomMembers: suspend (String) -> Unit = {},
    private val refreshPolls: () -> Unit = {},
    private val refreshGroupInvitations: () -> Unit = {},
    /** 011 T030：WS `user_settings_update`（本人其它设备修改了隐私 / 通知等服务端设置）。 */
    private val applyUserSettings: (JsonObject) -> Unit = {},
    /** 014 T026：WS `entitlements_update`（本人权益变更）。 */
    private val applyEntitlements: suspend (JsonObject) -> Unit = {},
    /** 019 FR-023：WS `user_qr_token_update`（本人二维码已在其它设备重置）。 */
    private val applyQrTokenUpdate: (JsonObject) -> Unit = {},
    /** 管理后台下发诊断日志上报请求。 */
    private val onDiagnosticLogRequest: () -> Unit = {},
    /** 011 T044：本人账号被封禁（WS `user_banned`，随后服务端以 1008 关闭连接）：带“已封禁”原因结束会话。 */
    private val onUserBanned: suspend () -> Unit = {},
    /** 011 T045：重读群资料（`GET /rooms/{id}`，含群主）写入房间仓储。 */
    private val refreshGroupRoom: suspend (String) -> Unit = {},
    /** 011 T045：重读群设置（`GET /rooms/{id}/settings`，含全员禁言与本人禁言）写入房间仓储。 */
    private val refreshGroupSettings: suspend (String) -> Unit = {},
    /** 011 T044 / T045：通知打开中的会话页、群资料页（公告、移出等仓储外状态）。 */
    private val groupSignals: (GroupRealtimeSignal) -> Unit = {},
    /** 011 T052（W5）：好友关系被删除（对方 user_id），打开中的私聊据此重读对方操作记录（“对方已删除你”）。 */
    private val peerSignals: (String) -> Unit = {},
    /** 对方“正在输入”（WS `typing_update`）：只通知打开中的会话页，不落库。 */
    private val typingSignals: (TypingUpdate) -> Unit = {},
    /** 当前账号权益：撤回事件到达时决定本地是否保留原文。 */
    private val entitlements: () -> com.redcode.im.androidapp.data.entitlements.Entitlements = {
        com.redcode.im.androidapp.data.entitlements.AccountEntitlements.current
    },
) {
    private val incomingResolver = incomingResolver ?: PlaintextIncomingMessageResolver

    private companion object {
        /** 本人离开群的变化类型：服务端踢人发 `kicked`（`left` 已定义但目前不发，兼容）；`removed` / `banned` 兼容旧口径。 */
        val SELF_REMOVAL_CHANGES = setOf("kicked", "left", "removed", "banned")

        /** 本人禁言状态变化：重读群设置里的 `my_mute`。 */
        val SELF_MUTE_CHANGES = setOf("muted", "unmuted")
    }
    var lastError: String? = null
        private set

    suspend fun handle(event: WebSocketServerEvent) {
        runCatching {
            when (event.type) {
                "message" -> applyMessage(event.payload)
                "message_read" -> applyMessageRead(event.payload)
                "message_update" -> applyMessageUpdate(event.payload)
                "pin_update" -> applyPinUpdate(event.payload)
                "reaction_update" -> applyReactionUpdate(event.payload)
                "poll_update" -> refreshPolls()
                // 011 T044：会话列表重读一律走合并去抖入口，不在串行事件循环里逐条同步请求 `/chats` 与 `/unread_counts`。
                "room_created" -> chatCache.requestChatsResync()
                // 011 T052：群名 / 头像 / 简介变化，除合并重读会话列表外，再重读群资料写入房间仓储，
                // 打开中的群资料页、群管理页（订阅仓储 Flow）随之更新，不必退出重进。
                "room_updated" -> applyRoomUpdated(event.payload)
                "group_member_changed" -> applyGroupMemberChanged(event.payload)
                "group_owner_transferred" -> applyGroupOwnerTransferred(event.payload)
                "group_settings_updated" -> applyGroupSettingsUpdated(event.payload)
                "group_announcement_updated" ->
                    event.payload.string("room_id")?.let { groupSignals(GroupRealtimeSignal(it, GroupRealtimeSignal.Kind.Announcement)) }
                "user_banned" -> applyUserBanned(event.payload)
                "room_history_cleared" -> applyHistoryCleared(event.payload)
                "group_dissolved" -> removeRoom(event.payload)
                // 019 FR-001 / FR-003：本人在其它设备“仅自己删除”了消息 / 删除了聊天。
                "messages_hidden" -> applyMessagesHidden(event.payload)
                "chat_deleted" -> applyChatDeleted(event.payload)
                "entitlements_update" -> applyEntitlements(event.payload)
                "user_qr_token_update" -> applyQrTokenUpdate(event.payload)
                "diagnostic_log_request" -> onDiagnosticLogRequest()
                "friend_request_update" -> contactsRepository.refreshFriendRequests()
                // 对方删除好友：重读好友列表，备注随之消失，群聊里的名字回落为昵称/账号（V23-30）。
                // 011 T052（W5）：同时合并重读会话列表（备注名 / 好友态），并通知打开中的私聊重读对方操作记录。
                "friendship_deleted" -> applyFriendshipDeleted(event.payload)
                "typing_update" -> TypingUpdate.from(event.payload)?.let(typingSignals)
                // 019 FR-015：好友资料变化（含对方注销：保留原昵称、标已注销）——重读好友与会话列表。
                "friend_profile_updated" -> {
                    contactsRepository.refreshContacts()
                    chatCache.requestChatsResync()
                }
                "group_invitation" -> refreshGroupInvitations()
                // 011 FR-021：本人会话分组在其它设备上变化，按增量重新拉取（事件体里的分组不直接使用，
                // 保证与 HTTP 增量同一条合并路径）。
                "chat_folders_update" -> chatCache.refreshChatFolders()
                "room_marked_unread_update" -> applyMarkedUnreadUpdate(event.payload)
                "user_settings_update" -> {
                    applyUserSettings(event.payload)
                    // 重置通知时服务端同时恢复了各会话的通知设置，重读会话列表刷新静音状态。
                    if (event.payload.boolean("room_notifications_reset") == true) chatCache.requestChatsResync()
                }
            }
        }.onFailure { error ->
            lastError = error.message ?: AppText.string(R.string.g4_ws_event_failed)
        }
    }

    /**
     * `group_member_changed`（011 T044 / T045，对齐 iOS `ChatRealtimeController`）：
     * - 本人被移出 / 退出（kicked / left）：群立即出列表，通知打开中的会话进入不可发送态，再合并重读 `/chats`；
     *   不再请求成员（服务端会拒绝，原来的异常还会吞掉后面的 E2EE reconcile）。
     * - 其他变化：重读成员（失败不影响后续步骤）；本人被禁言 / 解禁时重读群设置（本人禁言状态）；合并重读会话列表。
     */
    private suspend fun applyGroupMemberChanged(payload: JsonObject) {
        val roomId = payload.string("room_id") ?: return
        val memberId = payload.string("member_id")
        val change = (payload.string("change_type") ?: payload.string("action"))?.lowercase()
        val isSelf = memberId != null && memberId == currentUserIdProvider()
        if (isSelf && change in SELF_REMOVAL_CHANGES) {
            chatCache.removeRoom(roomId)
            groupSignals(GroupRealtimeSignal(roomId, GroupRealtimeSignal.Kind.RemovedSelf))
            attempt("group-reconcile") { roomEvents.reconcile(roomId) }
            chatCache.requestChatsResync()
            return
        }
        attempt("group-members") { refreshRoomMembers(roomId) }
        if (isSelf && change in SELF_MUTE_CHANGES) attempt("group-settings") { refreshGroupSettings(roomId) }
        groupSignals(GroupRealtimeSignal(roomId, GroupRealtimeSignal.Kind.Members))
        attempt("group-reconcile") { roomEvents.reconcile(roomId) }
        chatCache.requestChatsResync()
    }

    private suspend fun applyRoomUpdated(payload: JsonObject) {
        chatCache.requestChatsResync()
        val roomId = payload.string("room_id") ?: return
        // 私聊没有群资料页；room_type 缺省时按群处理（服务端目前只对群发 room_updated）。
        if (payload.string("room_type")?.equals("group", ignoreCase = true) == false) return
        attempt("room-updated") { refreshGroupRoom(roomId) }
    }

    private suspend fun applyFriendshipDeleted(payload: JsonObject) {
        attempt("friendship-contacts") { contactsRepository.refreshContacts() }
        chatCache.requestChatsResync()
        payload.string("user_id")?.takeIf { it.isNotBlank() }?.let(peerSignals)
    }

    /** `group_owner_transferred`：服务端只发这一条（不另发成员变化），重读群资料（群主）与成员角色。 */
    private suspend fun applyGroupOwnerTransferred(payload: JsonObject) {
        val roomId = payload.string("room_id") ?: return
        attempt("group-room") { refreshGroupRoom(roomId) }
        attempt("group-members") { refreshRoomMembers(roomId) }
        groupSignals(GroupRealtimeSignal(roomId, GroupRealtimeSignal.Kind.OwnerTransferred))
    }

    /** `group_settings_updated`：事件只带全员禁言字段，其它开关（置顶、投票等）以 `GET settings` 为准。 */
    private suspend fun applyGroupSettingsUpdated(payload: JsonObject) {
        val roomId = payload.string("room_id") ?: return
        attempt("group-settings") { refreshGroupSettings(roomId) }
        groupSignals(GroupRealtimeSignal(roomId, GroupRealtimeSignal.Kind.Settings))
    }

    private suspend fun applyUserBanned(payload: JsonObject) {
        val bannedId = payload.string("user_id")
        val currentId = currentUserIdProvider()
        // 推送只投给被封禁本人的连接；带了别人的 id 时不处理。
        if (!bannedId.isNullOrBlank() && !currentId.isNullOrBlank() && bannedId != currentId) return
        onUserBanned()
    }

    /** 单步失败只记日志，不中断同一事件的后续步骤（取消照常传播）。 */
    private suspend fun attempt(stage: String, block: suspend () -> Unit) {
        try {
            block()
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (error: Exception) {
            RedCodeChatTrace.append("ws stage=$stage-failed error=${error::class.simpleName}")
        }
    }

    private suspend fun applyMessage(payload: JsonObject) {
        val backend =
            payload.toBackendChatMessage() ?: run {
                // FR-050：缺必填字段的单条推送只跳过并记日志（不含正文）。
                RedCodeChatTrace.append("ws stage=skip-undecodable-message id=${payload.string("message_id") ?: payload.string("id") ?: "-"}")
                return
            }
        val message = incomingResolver.resolve(backend, E2eeMessageSource.WebSocket)
        chatCache.applyIncomingMessage(message, currentUserIdProvider())
    }

    /**
     * `message_read`（水位线语义）：
     * - 本人他端已读：清本地未读；新服务端带 `unread_count` 时以它为准（部分已读不清零）。
     * - 他人已读：把 `read_until_at`（缺失时回退为点名消息的本地时间）之前的己方消息全部标为已读，不只点名那条。
     */
    private suspend fun applyMessageRead(payload: JsonObject) {
        val roomId = payload.string("room_id") ?: return
        val readerId = payload.string("reader_id") ?: return
        val currentUserId = currentUserIdProvider()
        if (readerId == currentUserId) {
            val messageId = payload.string("message_id")
            val readUntilAt = parseInstantOrNull(payload.string("read_until_at"))
            if (!chatCache.shouldApplyOwnRead(roomId, messageId, readUntilAt)) return
            val remaining = payload.long("unread_count")?.takeIf { it > 0 }?.coerceAtMost(Int.MAX_VALUE.toLong())?.toInt()
            // 部分已读一次写入剩余数（通知只撤已读部分）；0 或旧服务端缺字段时清零。
            if (remaining != null) {
                chatCache.applyOwnPartialRead(roomId, remaining)
                if (readUntilAt != null) {
                    // 024：他端已读推进水位，未读 @ 随之重算。
                    chatCache.recomputeMentionsAfterRead(roomId, readUntilAt, currentUserId)
                } else if (chatCache.hasUnreadMentions(roomId)) {
                    // 缺 read_until_at（或时间解析为空）时无法按水位重算 @：若本地仍有未读 @，合并去抖重读 /chats 校准。
                    chatCache.requestChatsResync()
                }
            } else {
                chatCache.markRead(roomId)
            }
            return
        }
        if (currentUserId.isNullOrBlank()) return
        chatCache.applyOthersRead(
            roomId = roomId,
            messageId = payload.string("message_id"),
            readUntilAt = parseInstantOrNull(payload.string("read_until_at")),
            currentUserId = currentUserId,
        )
    }

    /** 011 FR-028：本人在其它设备标为未读 / 取消标记 / 全部已读。 */
    private suspend fun applyMarkedUnreadUpdate(payload: JsonObject) {
        if (payload.boolean("read_all") == true) {
            chatCache.markAllRead()
            return
        }
        val marked = payload.boolean("marked_unread") ?: return
        val roomIds =
            (payload["room_ids"] as? kotlinx.serialization.json.JsonArray)
                ?.mapNotNull { (it as? JsonPrimitive)?.contentOrNull?.takeIf(String::isNotBlank) }
                .orEmpty()
        roomIds.forEach { roomId -> chatCache.setMarkedUnread(roomId, marked) }
    }

    private suspend fun applyMessageUpdate(payload: JsonObject) {
        val roomId = payload.string("room_id") ?: return
        val messageId = payload.string("message_id") ?: return
        when (payload.string("update_type") ?: if (payload.boolean("is_deleted") == true) "deleted" else return) {
            "edited" -> {
                val content = payload.string("content").orEmpty()
                if (content.isBlank()) return
                chatCache.updateMessageEdit(
                    roomId = roomId,
                    messageId = messageId,
                    text = content,
                    editedAt = parseInstantOrNull(payload.string("edited_at")),
                )
            }
            "deleted" -> {
                // 019：优先看 `deleted_reason`（2 = 管理员撤回）；旧服务端只有 `recalled_by_admin`（缺字段按 false）。
                val reason = payload.long("deleted_reason")?.toInt()?.takeIf { it > 0 }
                val byAdmin = reason == com.redcode.im.androidapp.core.model.MessageDeletedReason.ADMIN_RECALL ||
                    (reason == null && payload.boolean("recalled_by_admin") == true)
                if (byAdmin) {
                    chatCache.markMessageRecalledByAdmin(roomId = roomId, messageId = messageId)
                } else {
                    // 开通 `msg.view_recalled`：撤回事件不带原文，保留本地已有的原文（服务端列表也会按权益返回）。
                    chatCache.markMessageRecalled(
                        roomId = roomId,
                        messageId = messageId,
                        reason = reason ?: com.redcode.im.androidapp.core.model.MessageDeletedReason.RECALL,
                        retain = entitlements().viewRecalled,
                    )
                }
            }
        }
    }

    /**
     * `room_history_cleared`：带 `retained = true`（本人按权益保留原文）时不清本地历史，只把清空时间之前的消息标为
     * 已删除并保留原文（显示“对方已清空 / 删除聊天记录”）；否则沿用旧语义清空本地会话。
     */
    private suspend fun applyHistoryCleared(payload: JsonObject) {
        val roomId = payload.string("room_id") ?: return
        if (payload.boolean("retained") == true) {
            val at = parseInstantOrNull(payload.string("cleared_at")) ?: Instant.now()
            val reason =
                payload.long("deleted_reason")?.toInt()?.takeIf { it > 0 }
                    ?: if (payload.boolean("for_both") == true) {
                        com.redcode.im.androidapp.core.model.MessageDeletedReason.DELETED_FOR_BOTH
                    } else {
                        com.redcode.im.androidapp.core.model.MessageDeletedReason.CLEARED
                    }
            chatCache.markHistoryRetained(roomId = roomId, until = at, reason = reason)
            return
        }
        chatCache.removeRoom(roomId)
    }

    private suspend fun applyMessagesHidden(payload: JsonObject) {
        val roomId = payload.string("room_id") ?: return
        val ids =
            (payload["message_ids"] as? kotlinx.serialization.json.JsonArray)
                ?.mapNotNull { (it as? JsonPrimitive)?.contentOrNull?.takeIf(String::isNotBlank) }
                .orEmpty()
        if (ids.isEmpty()) return
        chatCache.removeMessages(roomId, ids)
    }

    private suspend fun applyChatDeleted(payload: JsonObject) {
        val roomId = payload.string("room_id") ?: return
        if (payload.boolean("left_group") == true) {
            chatCache.removeRoom(roomId)
            return
        }
        chatCache.applyChatDeleted(roomId = roomId, deletedAt = parseInstantOrNull(payload.string("deleted_at")) ?: Instant.now())
    }

    private suspend fun applyPinUpdate(payload: JsonObject) {
        val roomId = payload.string("room_id") ?: return
        val messageId = payload.string("message_id") ?: return
        val isPinned = payload.boolean("is_pinned") ?: false
        chatCache.updateMessagePin(
            roomId = roomId,
            messageId = messageId,
            pinned = isPinned,
            pinnedAt = if (isPinned) parseInstantOrNull(payload.string("pinned_at")) else null,
            pinnedBy = if (isPinned) payload.string("pinned_by") else null,
        )
    }

    private suspend fun applyReactionUpdate(payload: JsonObject) {
        val roomId = payload.string("room_id") ?: return
        val messageId = payload.string("message_id") ?: return
        val reactionKey = payload.string("reaction_key") ?: return
        val userId = payload.string("user_id") ?: return
        val added = payload.string("action") != "remove"
        chatCache.applyReactionUpdate(
            roomId = roomId,
            messageId = messageId,
            reactionKey = reactionKey,
            userId = userId,
            added = added,
            currentUserId = currentUserIdProvider(),
        )
    }

    private suspend fun removeRoom(payload: JsonObject) {
        val roomId = payload.string("room_id") ?: return
        chatCache.removeRoom(roomId)
    }
}

private fun JsonObject.toBackendChatMessage(): BackendChatMessage? {
    val domain = toChatMessage() ?: return null
    val metadata =
        jsonObject("encryption_metadata")?.let { value ->
            ChatEncryptionMetadata(
                protocol = value.string("protocol").orEmpty(),
                version = value.long("version")?.toInt() ?: 0,
                epoch = value.long("epoch") ?: 0,
                senderDeviceId = value.string("sender_device_id").orEmpty(),
                contentType = value.string("content_type").orEmpty(),
                controlMessageId = value.string("control_message_id"),
            )
        }
    return BackendChatMessage(
        id = domain.id,
        roomId = domain.roomId,
        senderId = domain.senderId,
        senderUsername = string("sender_username"),
        senderNickname = string("sender_nickname"),
        content = string("content").orEmpty(),
        encryptedContent = string("encrypted_content"),
        encryptionMetadata = metadata,
        messageType = string("message_type"),
        status = "sent",
        createdAt = string("timestamp") ?: string("created_at"),
        isDeleted = domain.isDeleted,
        isPinned = domain.isPinned,
        pinnedAt = string("pinned_at"),
        pinnedBy = domain.pinnedBy,
        rawJson = domain.rawJson,
        deletedReason = domain.deletedReason,
        senderAccountDeleted = domain.senderAccountDeleted,
        roomSeq = long("room_seq")?.takeIf { it > 0 },
        mentionedUserIds = domain.mentionedUserIds,
        mentionAll = domain.mentionAll,
        quotedMessage =
            domain.quotedMessage?.let { quote ->
                BackendQuotedMessage(
                    id = quote.id,
                    roomId = quote.roomId,
                    senderId = quote.senderId,
                    senderNickname = quote.senderName,
                    content = quote.text,
                    createdAt = quote.createdAt?.toString(),
                    isDeleted = quote.isDeleted,
                )
            },
        parts =
            domain.parts.map { part ->
                BackendMessagePart(
                    position = part.position,
                    partType = part.rawType ?: part.type.toWireName(),
                    text = part.text,
                    extra = MessagePartExtras.encode(part),
                    attachment =
                        part.attachment?.let { attachment ->
                            BackendMessageAttachment(
                                key = attachment.key,
                                name = attachment.name,
                                mime = attachment.mime,
                                size = attachment.size,
                                width = attachment.width,
                                height = attachment.height,
                                durationMs = attachment.durationMs,
                                thumbnailKey = attachment.thumbnailKey,
                            )
                        },
                )
            },
    )
}

interface RealtimeChatCache {
    suspend fun applyIncomingMessage(message: ChatMessage, currentUserId: String?)

    suspend fun markRead(roomId: String)

    /** 本人他端部分已读：新服务端事件带回的剩余未读数。 */
    suspend fun updateUnreadCount(roomId: String, unreadCount: Int) = Unit

    /**
     * 015 FR-024：本人他端部分已读（`unread_count` > 0）：直接把未读数覆盖为剩余数并清除“标为未读”，
     * 不先清零再写回——中间的 0 会让通知跟踪误判“读完”而撤掉整条通知。默认（单测替身）沿用旧的两步写法。
     */
    suspend fun applyOwnPartialRead(roomId: String, unreadCount: Int) {
        markRead(roomId)
        updateUnreadCount(roomId, unreadCount)
    }

    /** 024：本人他端已读推进到 [readUntilAt] 后重算未读 @（默认空实现，单测替身可忽略）。 */
    suspend fun recomputeMentionsAfterRead(roomId: String, readUntilAt: Instant, currentUserId: String?) = Unit

    /** 024：本地摘要是否仍有未读 @（缺 `read_until_at` 的部分已读据此决定是否补拉 `/chats`）。默认 false。 */
    suspend fun hasUnreadMentions(roomId: String): Boolean = false

    /** 本人 `message_read` 水位单调保护：返回 false 表示乱序旧事件，应跳过以免回退本地已读基线。 */
    suspend fun shouldApplyOwnRead(roomId: String, messageId: String?, readUntilAt: Instant?): Boolean = true

    /** 他人读到水位：[readUntilAt] 为事件水位时间（旧服务端为 null，按 [messageId] 的本地消息时间推断）。 */
    suspend fun applyOthersRead(roomId: String, messageId: String?, readUntilAt: Instant?, currentUserId: String) = Unit

    suspend fun markMessageDeleted(roomId: String, messageId: String)

    /** 群主/管理员撤回他人消息；默认退化为普通撤回。 */
    suspend fun markMessageRecalledByAdmin(roomId: String, messageId: String) = markMessageDeleted(roomId, messageId)

    /** 019：带删除原因的撤回；[retain] 为真时本地保留撤回前的原文。默认退化为普通撤回。 */
    suspend fun markMessageRecalled(roomId: String, messageId: String, reason: Int, retain: Boolean) = markMessageDeleted(roomId, messageId)

    /** 019 FR-001：本人“仅自己删除”的消息。 */
    suspend fun removeMessages(roomId: String, messageIds: List<String>) = Unit

    /** 019 FR-003：本人删除了聊天（不含退群）。 */
    suspend fun applyChatDeleted(roomId: String, deletedAt: Instant) = removeRoom(roomId)

    /** 019：对方清空 / 为对方删除，本人按权益保留原文。 */
    suspend fun markHistoryRetained(roomId: String, until: Instant, reason: Int) = Unit

    suspend fun updateMessageEdit(roomId: String, messageId: String, text: String, editedAt: Instant?)

    suspend fun updateMessagePin(roomId: String, messageId: String, pinned: Boolean, pinnedAt: Instant?, pinnedBy: String?)

    suspend fun applyReactionUpdate(
        roomId: String,
        messageId: String,
        reactionKey: String,
        userId: String,
        added: Boolean,
        currentUserId: String?,
    )

    suspend fun removeRoom(roomId: String)

    suspend fun refreshChats()

    /** 合并去抖地重读会话列表（011 T044）；默认（单测）同步执行 [refreshChats]。 */
    suspend fun requestChatsResync() = refreshChats()

    suspend fun refreshChatFolders() = Unit

    suspend fun setMarkedUnread(roomId: String, marked: Boolean) = Unit

    suspend fun markAllRead() = Unit
}

class RoomRealtimeChatCache(
    private val chatRepository: ChatRepository,
    private val localRepository: RoomChatRepository,
    /**
     * 回应校正请求在这里异步执行，不阻塞后续 WS 事件；为 null 时（单测）同步执行。
     */
    private val reconcileScope: CoroutineScope? = null,
) : RealtimeChatCache {
    // 同一时刻只跑一个校正请求（Mutex 先到先得），保证后发的请求结果最后写入。
    private val reactionReconcile = Mutex()

    // 会话末条被撤回 / 删除后重读 `/chats`：等待窗口内的多次请求合并成一次（批量撤回不连发）；
    // 请求发出后再来的事件另排一次，保证最后一次读取晚于最后一个事件。
    private val chatsResyncPending = AtomicBoolean(false)
    private val chatsResyncRunning = Mutex()
    // 已接收的本人 `message_read` 最大水位 `(created_at, id)`，避免乱序旧事件回退本地未读基线。
    private val ownReadWatermarks = ConcurrentHashMap<String, Pair<Instant, String?>>()

    override suspend fun applyIncomingMessage(message: ChatMessage, currentUserId: String?) {
        localRepository.applyIncomingMessage(message = message, currentUserId = currentUserId)
    }

    override suspend fun markRead(roomId: String) {
        localRepository.markRead(roomId)
    }

    override suspend fun updateUnreadCount(roomId: String, unreadCount: Int) {
        localRepository.updateUnreadCount(roomId = roomId, unreadCount = unreadCount)
    }

    override suspend fun applyOwnPartialRead(roomId: String, unreadCount: Int) {
        localRepository.applyPartialRead(roomId = roomId, unreadCount = unreadCount)
    }

    override suspend fun recomputeMentionsAfterRead(roomId: String, readUntilAt: Instant, currentUserId: String?) {
        localRepository.recomputeMentionsAfterRead(roomId = roomId, watermark = readUntilAt, watermarkId = null, currentUserId = currentUserId)
    }

    override suspend fun hasUnreadMentions(roomId: String): Boolean {
        val summary = localRepository.findSummary(roomId) ?: return false
        return summary.unreadMentionCount > 0 || summary.firstUnreadMentionMessageId != null
    }

    override suspend fun shouldApplyOwnRead(roomId: String, messageId: String?, readUntilAt: Instant?): Boolean {
        val eventMessage = if (readUntilAt == null) messageId?.let { localRepository.findMessage(it) } else null
        val resolvedAt = ReadWatermark.resolve(roomId = roomId, readUntilAt = readUntilAt, eventMessage = eventMessage) ?: return true
        var accepted = false
        ownReadWatermarks.compute(roomId) { _, prev ->
            if (prev != null && isOlderOwnReadWatermark(resolvedAt, messageId, prev.first, prev.second)) {
                accepted = false
                prev
            } else {
                accepted = true
                resolvedAt to (messageId ?: if (prev != null && prev.first == resolvedAt) prev.second else null)
            }
        }
        return accepted
    }

    private fun isOlderOwnReadWatermark(
        at: Instant,
        id: String?,
        prevAt: Instant,
        prevId: String?,
    ): Boolean =
        at.isBefore(prevAt) || (at == prevAt && id != null && prevId != null && id < prevId)

    override suspend fun applyOthersRead(roomId: String, messageId: String?, readUntilAt: Instant?, currentUserId: String) {
        val eventMessage = if (readUntilAt == null) messageId?.let { localRepository.findMessage(it) } else null
        val watermark = ReadWatermark.resolve(roomId = roomId, readUntilAt = readUntilAt, eventMessage = eventMessage)
        if (watermark == null) {
            // 旧服务端事件且点名消息不在本地缓存：无法推断，等下次拉取历史按 REST status 更新。
            RedCodeChatTrace.append("ws stage=read-watermark-skip room=$roomId message=${messageId ?: "-"}")
            return
        }
        localRepository.markOwnMessagesReadUntil(roomId = roomId, currentUserId = currentUserId, until = watermark)
    }

    override suspend fun markMessageDeleted(roomId: String, messageId: String) {
        localRepository.markMessageDeleted(roomId = roomId, messageId = messageId)
    }

    override suspend fun markMessageRecalledByAdmin(roomId: String, messageId: String) {
        // 命中会话末条：预览已换占位，再按服务端回退到上一条正常消息；非末条不重读。
        if (localRepository.markMessageRecalledByAdmin(roomId = roomId, messageId = messageId)) requestChatsResync()
    }

    override suspend fun markMessageRecalled(roomId: String, messageId: String, reason: Int, retain: Boolean) {
        if (localRepository.markMessageRecalled(roomId = roomId, messageId = messageId, reason = reason, retain = retain)) requestChatsResync()
    }

    override suspend fun removeMessages(roomId: String, messageIds: List<String>) {
        localRepository.removeMessages(roomId, messageIds)
        requestChatsResync()
    }

    override suspend fun applyChatDeleted(roomId: String, deletedAt: Instant) {
        ownReadWatermarks.remove(roomId)
        localRepository.applyChatDeleted(roomId, deletedAt)
    }

    override suspend fun markHistoryRetained(roomId: String, until: Instant, reason: Int) {
        if (localRepository.markHistoryRetained(roomId = roomId, until = until, reason = reason)) requestChatsResync()
    }

    /**
     * 按服务端重读会话列表（含未读数）。有 [reconcileScope] 时异步执行并合并去抖；为 null 时（单测）同步执行。
     * 失败只记日志：本地占位已生效，下一次刷新 / 重连会再校正。
     */
    override suspend fun requestChatsResync() {
        val scope = reconcileScope
        if (scope == null) {
            runChatsResync()
            return
        }
        if (!chatsResyncPending.compareAndSet(false, true)) return
        scope.launch {
            delay(CHATS_RESYNC_DEBOUNCE_MS)
            chatsResyncRunning.withLock {
                chatsResyncPending.set(false)
                runChatsResync()
            }
        }
    }

    private suspend fun runChatsResync() {
        try {
            refreshChats()
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (error: Exception) {
            RedCodeChatTrace.append("ws stage=chats-resync-failed error=${error::class.simpleName}")
        }
    }

    override suspend fun updateMessageEdit(roomId: String, messageId: String, text: String, editedAt: Instant?) {
        localRepository.updateMessageEdited(roomId = roomId, messageId = messageId, text = text, editedAt = editedAt)
    }

    override suspend fun updateMessagePin(roomId: String, messageId: String, pinned: Boolean, pinnedAt: Instant?, pinnedBy: String?) {
        localRepository.updateMessagePin(
            roomId = roomId,
            messageId = messageId,
            pinned = pinned,
            pinnedAt = pinnedAt,
            pinnedBy = pinnedBy,
        )
        // 目标消息可能不在本地缓存（上面的更新为空操作）：通知聊天页按服务端置顶列表刷新。
        chatRepository.notifyPinnedMessagesChanged(roomId)
    }

    override suspend fun applyReactionUpdate(
        roomId: String,
        messageId: String,
        reactionKey: String,
        userId: String,
        added: Boolean,
        currentUserId: String?,
    ) {
        // 先按事件增量更新，界面立即有反馈；再按服务端汇总校正。历史消息接口不带回应，本地计数只靠增量累加，
        // 重复投递的 add（旧服务端对重复添加也会广播）会让计数永久翻倍且重启不恢复（011 T032 观察 O1）。
        localRepository.applyReactionUpdate(
            roomId = roomId,
            messageId = messageId,
            reactionKey = reactionKey,
            userId = userId,
            added = added,
            currentUserId = currentUserId,
        )
        val reconcile: suspend () -> Unit = {
            reactionReconcile.withLock {
                try {
                    chatRepository.refreshMessageReactions(roomId, messageId)
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (error: Exception) {
                    // 校正失败保留增量结果，下一次事件或本人操作时再校正。
                    RedCodeChatTrace.append("ws stage=reaction-reconcile-failed message=$messageId error=${error::class.simpleName}")
                }
            }
        }
        val scope = reconcileScope
        if (scope == null) reconcile() else scope.launch { reconcile() }
    }

    override suspend fun removeRoom(roomId: String) {
        ownReadWatermarks.remove(roomId)
        localRepository.removeRoom(roomId)
    }

    override suspend fun refreshChats() {
        chatRepository.refreshChats()
        chatRepository.refreshUnreadCounts()
    }

    override suspend fun refreshChatFolders() {
        chatRepository.refreshChatFolders()
    }

    override suspend fun setMarkedUnread(roomId: String, marked: Boolean) {
        if (marked) ownReadWatermarks.remove(roomId)
        localRepository.updateMarkedUnread(roomId = roomId, marked = marked)
    }

    override suspend fun markAllRead() {
        ownReadWatermarks.clear()
        localRepository.markAllRead()
    }

    internal companion object {
        const val CHATS_RESYNC_DEBOUNCE_MS = 300L
    }
}

private fun JsonObject.toChatMessage(): ChatMessage? {
    val id = string("message_id") ?: string("id") ?: return null
    val roomId = string("room_id") ?: return null
    val senderId = string("sender_id") ?: return null
    val senderName = memberFallbackDisplayName(string("sender_nickname"), string("sender_username"), senderId)
    val isDeleted = boolean("is_deleted") == true
    return ChatMessage(
        id = id,
        roomId = roomId,
        senderId = senderId,
        senderName = senderName,
        text = if (isDeleted) AppText.string(R.string.message_deleted) else string("content").orEmpty(),
        status = MessageStatus.Sent,
        createdAt = parseInstant(string("timestamp") ?: string("created_at")),
        isDeleted = isDeleted,
        isPinned = boolean("is_pinned") == true,
        pinnedAt = parseInstantOrNull(string("pinned_at")),
        pinnedBy = string("pinned_by"),
        quotedMessage = jsonObject("quoted_message")?.toQuote(),
        parts = parts(),
        messageType = string("message_type"),
        rawJson = toString(),
        deletedReason = long("deleted_reason")?.toInt()?.takeIf { isDeleted && it > 0 },
        senderAccountDeleted = boolean("sender_account_deleted") == true,
        mentionedUserIds = stringList("mentioned_user_ids"),
        mentionAll = boolean("mention_all") == true,
    )
}

private fun JsonObject.toQuote(): ChatMessageQuote? {
    val id = string("message_id") ?: string("id") ?: return null
    val senderId = string("sender_id") ?: return null
    val isDeleted = boolean("is_deleted") == true
    return ChatMessageQuote(
        id = id,
        roomId = string("room_id").orEmpty(),
        senderId = senderId,
        senderName = memberFallbackDisplayName(string("sender_nickname"), string("sender_username"), senderId),
        text = if (isDeleted) AppText.string(R.string.message_deleted) else quoteText(),
        createdAt = parseInstantOrNull(string("timestamp") ?: string("created_at")),
        isDeleted = isDeleted,
    )
}

/** 引用卡片文字：有文字显示文字；类型未知且无文字时显示统一占位（FR-050）。 */
private fun JsonObject.quoteText(): String {
    val quoteParts = parts()
    // 引用贴纸：按部件 `extra.sticker` 显示为贴纸（正文与普通图片同为 `[图片]`）。
    if (quoteParts.any { it.type == MessagePartType.Image && it.sticker != null }) return com.redcode.im.androidapp.core.model.STICKER_CONTENT_PLACEHOLDER
    string("content")?.let { return it }
    val unknown = !MessageCompatibility.isKnownMessageType(string("message_type")) || quoteParts.any { !it.isKnownType }
    if (!unknown) return ""
    return quoteParts.mapNotNull { it.text }.joinToString("\n").ifBlank { MessageCompatibility.unsupportedText() }
}

private fun JsonObject.string(key: String): String? =
    value(key)?.jsonPrimitive?.contentOrNull?.takeIf { it.isNotBlank() }

/** 字符串数组字段（缺失、null、类型不符都按空）；024 `mentioned_user_ids`。 */
private fun JsonObject.stringList(key: String): List<String> =
    (value(key) as? JsonArray)?.mapNotNull { (it as? JsonPrimitive)?.contentOrNull?.takeIf(String::isNotBlank) }?.distinct().orEmpty()

private fun JsonObject.boolean(key: String): Boolean? =
    value(key)?.jsonPrimitive?.booleanOrNull

private fun JsonObject.value(key: String): JsonElement? = this[key]?.takeIf { it !is JsonPrimitive || !it.isStringNull() }

private fun JsonObject.jsonObject(key: String): JsonObject? = value(key) as? JsonObject

private fun JsonObject.parts(): List<MessagePart> =
    runCatching {
        (value("parts") ?: value("attachments"))
            ?.jsonArray
            ?.mapNotNull { element ->
                val obj = element.jsonObject
                val rawType = obj.string("part_type") ?: obj.string("type")
                val type = rawType.toPartType()
                val attachmentObj = obj.jsonObject("attachment") ?: obj
                val attachment =
                    attachmentObj.string("key")?.let { key ->
                        MessageAttachment(
                            key = key,
                            name = attachmentObj.string("name"),
                            mime = attachmentObj.string("mime"),
                            size = attachmentObj.long("size"),
                            width = attachmentObj.long("width")?.toInt(),
                            height = attachmentObj.long("height")?.toInt(),
                            durationMs = attachmentObj.long("duration_ms")?.toInt(),
                            thumbnailKey = attachmentObj.string("thumbnail_key"),
                        )
                    }
                MessagePart(
                    position = obj.long("position")?.toInt() ?: 0,
                    type = type,
                    text = obj.string("text"),
                    pollId = obj.jsonObject("extra")?.string("poll_id"),
                    systemEvent = MessageSystemEvent.fromExtra(obj.jsonObject("extra")),
                    attachment = attachment,
                    rawType = rawType,
                    sticker = MessagePartExtras.sticker(obj.jsonObject("extra"))?.takeIf { rawType == "image" },
                    linkPreview = MessagePartExtras.linkPreview(obj.jsonObject("extra"))?.takeIf { rawType == "text" },
                )
            }
            .orEmpty()
    }.getOrDefault(emptyList())

private fun JsonObject.long(key: String): Long? =
    value(key)?.jsonPrimitive?.longOrNull

private fun String?.toPartType(): MessagePartType =
    when (this?.lowercase()) {
        "image" -> MessagePartType.Image
        "video" -> MessagePartType.Video
        "audio", "voice" -> MessagePartType.Audio
        "file" -> MessagePartType.File
        else -> MessagePartType.Text
    }

private fun MessagePartType.toWireName(): String =
    when (this) {
        MessagePartType.Text -> "text"
        MessagePartType.Image -> "image"
        MessagePartType.Video -> "video"
        MessagePartType.Audio -> "audio"
        MessagePartType.File -> "file"
    }

private fun JsonPrimitive.isStringNull(): Boolean = contentOrNull == null || contentOrNull == "null"

private fun parseInstant(value: String?): Instant =
    value
        ?.let { raw ->
            runCatching { Instant.parse(raw) }
                .recoverCatching { OffsetDateTime.parse(raw).toInstant() }
                .getOrNull()
        }
        ?: Instant.EPOCH

private fun parseInstantOrNull(value: String?): Instant? =
    value
        ?.let { raw ->
            runCatching { Instant.parse(raw) }
                .recoverCatching { OffsetDateTime.parse(raw).toInstant() }
                .getOrNull()
        }
