package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.core.model.ChatMessage
import java.time.Instant

/**
 * 会话页“回到底部”（011 T046，原型 `chat.js` `.scroll-down.glass` + `.badge`）：
 * 上翻离开底部后常驻显示；离开底部期间对方发来的新消息计数显示在角标上，回到底部清零。
 */

/**
 * 时间线是否在底部。时间线是倒排列表（第 0 项是最新一条、贴在视口底部）：视口里最靠下的就是第 0 项，
 * 且它被滚出底边的部分不超过 [tolerancePx]（空列表视为在底部）。
 */
fun v4TimelineAtBottom(
    totalItems: Int,
    firstVisibleIndex: Int,
    firstVisibleScrollOffset: Int,
    tolerancePx: Int,
): Boolean {
    if (totalItems <= 0) return true
    return firstVisibleIndex == 0 && firstVisibleScrollOffset <= tolerancePx
}

/** 离开底部时记下的基线：此后（晚于基线时间）对方发来的消息才计数，翻页加载的更早历史不计。 */
// 只取服务端已确认的消息：本地待发 / 失败消息的时间是设备时钟，偏快时会把之后的对方消息都挡在基线之前（审查 #14）。
fun v4ScrollDownBaseline(messages: List<ChatMessage>): Instant? =
    messages
        .filter { it.status == com.redcode.im.androidapp.core.model.MessageStatus.Sent && !it.id.startsWith("local-") }
        .maxOfOrNull { it.createdAt }

/**
 * 离开底部后的新消息数：晚于 [baseline] 的、非自己发送、非系统 / 本地合成提示的消息。
 * [baseline] 为空（离开时没有消息）时，所有对方消息都算新消息。
 */
fun v4ScrollDownNewCount(messages: List<ChatMessage>, baseline: Instant?, currentUserId: String): Int =
    messages.count { message ->
        (baseline == null || message.createdAt.isAfter(baseline)) &&
            message.senderId.isNotBlank() &&
            message.senderId != currentUserId &&
            message.messageType != "system" &&
            !message.id.startsWith("peer-event-")
    }

/** 是否显示回到底部按钮：已完成首屏定位、不在会话内搜索，且离开了底部或正在看跳转上下文。 */
fun v4ScrollDownVisible(revealed: Boolean, searching: Boolean, atBottom: Boolean, viewingContext: Boolean): Boolean =
    revealed && !searching && (!atBottom || viewingContext)

/**
 * 024 FR-008 会话内“@”快捷按钮：已完成首屏定位、不在会话内搜索，且仍有未读 @ 时显示（在回到底部按钮上方；
 * 回到底部按钮不显示时落在它的位置）。读完（未读 @ 数为 0）后消失。
 */
fun v4MentionButtonVisible(revealed: Boolean, searching: Boolean, unreadMentionCount: Int): Boolean =
    revealed && !searching && unreadMentionCount > 0

/** 视口里一项的布局（LazyColumn `visibleItemsInfo` 的纯数据投影，便于单测）。 */
data class V4VisibleItem(
    val key: Any?,
    val offset: Int,
    val size: Int,
)

/**
 * 015 FR-021 视口已读的目标：视口内露出足够（至少 [minVisiblePx]，比它矮的项要求完整露出）的消息里，
 * 最新的一条他人消息（`(created_at, id)` 最大）；没有则为 null。停在历史位置时只会得到视口里的消息，
 * 视口下方的新消息不算已读（FR-022 已读闸门）。
 */
fun v4ViewportReadTarget(
    visible: List<V4VisibleItem>,
    viewportStart: Int,
    viewportEnd: Int,
    minVisiblePx: Int,
    currentUserId: String,
    messageFor: (Any?) -> ChatMessage?,
): ChatMessage? =
    visible
        .mapNotNull { item ->
            val shown = minOf(item.offset + item.size, viewportEnd) - maxOf(item.offset, viewportStart)
            if (shown <= 0 || shown < minOf(item.size, minVisiblePx)) return@mapNotNull null
            messageFor(item.key)?.takeIf { com.redcode.im.androidapp.data.chat.ReadWatermark.isReadable(it, currentUserId) }
        }.maxWithOrNull(compareBy<ChatMessage>({ it.createdAt }, { it.id }))

/**
 * 015 FR-023 跳到底部按钮：角标为会话当前未读数（随视口已读递减）；有未读且本次离开底部后还没跳过时，
 * 第一次点击跳到第一条未读，否则到底部。
 */
fun v4ScrollDownShouldJumpToFirstUnread(unreadCount: Int, alreadyJumped: Boolean, firstUnreadId: String?): Boolean =
    unreadCount > 0 && !alreadyJumped && firstUnreadId != null
