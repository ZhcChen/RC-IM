package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.isSystemNotice
import java.time.Instant

/**
 * 024 @ 提及：未读 @ 计数的纯函数（口径与服务端一致，便于单测）。
 * - 消息“对我是否 @”：`mention_all || mentioned_user_ids 含我`，且发送者不是我、未删除、非系统消息；
 * - 冷启动用服务端 `/chats` 给的数；实时新消息本地增量；已读水位推进时按本地缓存重算（缓存不全以较小值为准，下次服务端返回校正）。
 */
object MentionTracking {
    /** 未读 @ 状态：数量与最早一条未读 @ 的消息 id。 */
    data class State(val count: Int, val firstMessageId: String?) {
        companion object {
            val None = State(0, null)
        }
    }

    fun stateOf(summary: ChatSummary?): State =
        summary?.let { State(it.unreadMentionCount.coerceAtLeast(0), it.firstUnreadMentionMessageId) } ?: State.None

    /** 消息是否 @ 到 [userId]（FR-005 口径）。 */
    fun mentionsUser(message: ChatMessage, userId: String?): Boolean =
        !userId.isNullOrBlank() &&
            message.senderId != userId &&
            !message.isDeleted &&
            !message.isSystemNotice &&
            message.status == MessageStatus.Sent &&
            !message.id.startsWith(LOCAL_PREFIX) &&
            (message.mentionAll || userId in message.mentionedUserIds)

    /**
     * 实时新消息到达后的状态：已缓存过的同一条消息（回显 / 重放）不重复计；
     * 之前没有未读 @ 时它就是最早一条，否则最早一条不变。
     */
    fun afterIncoming(
        previous: State,
        message: ChatMessage,
        userId: String?,
        alreadyCached: Boolean,
    ): State {
        if (alreadyCached || !mentionsUser(message, userId)) return previous
        val count = previous.count.coerceAtLeast(0)
        return State(count + 1, if (count == 0) message.id else previous.firstMessageId)
    }

    /**
     * 已读水位推进到 ([watermark], [watermarkId]) 后的状态：只数本地缓存里晚于水位、@ 到我的消息。
     * 缓存里没有的更早消息（含服务端给的最早一条已不在缓存）视为已读；不超过原数量。
     */
    fun afterRead(
        previous: State,
        messages: List<ChatMessage>,
        userId: String?,
        watermark: Instant,
        watermarkId: String?,
    ): State {
        if (previous.count <= 0) return State.None
        val after =
            messages
                .filter { mentionsUser(it, userId) && ReadWatermark.isAfter(it, watermark, watermarkId) }
                .sortedWith(compareBy<ChatMessage>({ it.createdAt }, { it.id }))
        if (after.isEmpty()) return State.None
        return State(minOf(previous.count, after.size), after.first().id)
    }

    private const val LOCAL_PREFIX = "local-"
}

/** 打开会话时的落点：优先最早一条未读 @，不可用时回落到第一条未读，再回落到底部。 */
sealed interface ChatOpenLanding {
    /** 定位并高亮这条 @ 我的消息。 */
    data class Mention(val messageId: String) : ChatOpenLanding

    /** 015 的第一条未读落点。 */
    data class FirstUnread(val messageId: String) : ChatOpenLanding

    data object Bottom : ChatOpenLanding
}

/**
 * FR-007 落点选择。[mentionMessageId] 为会话摘要的 `first_unread_mention_message_id`；
 * [hasUnread] 为 false（调用方已确认没有未读）时不跳 @，直接落在底部；
 * [isAvailable] 判断该消息当前是否可定位（已加载在时间线里）；删除 / 隐藏 / 超出加载范围时为 false，回落到 [unreadAnchorId]。
 */
fun chooseOpenLanding(
    mentionMessageId: String?,
    unreadAnchorId: String?,
    hasUnread: Boolean = true,
    isAvailable: (String) -> Boolean,
): ChatOpenLanding =
    when {
        !hasUnread -> ChatOpenLanding.Bottom
        !mentionMessageId.isNullOrBlank() && isAvailable(mentionMessageId) -> ChatOpenLanding.Mention(mentionMessageId)
        unreadAnchorId != null -> ChatOpenLanding.FirstUnread(unreadAnchorId)
        else -> ChatOpenLanding.Bottom
    }

/**
 * FR-008 会话内“@”按钮的下一跳：按时间顺序逐条。
 * [unreadMentionIds] 为当前仍未读的 @ 消息 id（时间升序）；[lastJumpedId] 为上一次跳到的那条：
 * 取排在它之后的第一条，没有更后的则回到最早一条；从未跳过时取最早一条。
 * 没有加载到的未读 @（候选为空）时用摘要给的 [fallbackFirstId]。
 */
fun nextMentionJumpTarget(
    unreadMentionIds: List<String>,
    lastJumpedId: String?,
    fallbackFirstId: String?,
): String? {
    if (unreadMentionIds.isEmpty()) return fallbackFirstId?.takeIf { it.isNotBlank() }
    val index = lastJumpedId?.let { unreadMentionIds.indexOf(it) } ?: -1
    return unreadMentionIds.getOrNull(index + 1) ?: unreadMentionIds.first()
}

/**
 * 会话内仍未读的 @ 消息（时间升序）：晚于本页已读水位（[baselineAt]/[baselineId]，空为不限）；
 * 未读的一定是最新的几条，所以再按会话当前未读 @ 数 [maxCount] 取最后若干条（水位未知时避免把更早已读的 @ 算进来）。
 */
fun unreadMentionMessageIds(
    messages: List<ChatMessage>,
    userId: String?,
    baselineAt: Instant?,
    baselineId: String?,
    maxCount: Int,
): List<String> =
    messages
        .filter { message ->
            MentionTracking.mentionsUser(message, userId) &&
                (baselineAt == null || ReadWatermark.isAfter(message, baselineAt, baselineId))
        }
        .sortedWith(compareBy<ChatMessage>({ it.createdAt }, { it.id }))
        .map { it.id }
        .takeLast(maxCount.coerceAtLeast(0))
