package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.isSystemNotice
import com.redcode.im.androidapp.core.model.memberFallbackDisplayName
import com.redcode.im.androidapp.core.model.pollId
import com.redcode.im.androidapp.core.model.visibleText
import java.time.LocalDate
import java.time.ZoneId
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.contentOrNull

/**
 * v4 聊天页时间线的纯逻辑（011 T027）：气泡类型选择、连续消息合并、未读分隔线、转发来源、顶栏副标题规则。
 * 不依赖 Compose 运行时，全部在 JVM 单测里验证；渲染在 `ChatDetailScreen` 与 [V4ChatBubbles]。
 */

/** 一条消息在 v4 时间线里的呈现方式（原型 `shared/render.js` 的 `messageList` 各分支）。 */
enum class V4BubbleKind {
    /** 居中的系统胶囊（好友通过提示等服务端固定文案）。 */
    System,

    /** 群主 / 管理员撤回：居中的系统胶囊。 */
    RecalledByAdmin,

    /** 已撤回：居中的系统胶囊（正常版不保留原文；保留原文的气泡样式只属于桌面的中文特供版）。 */
    Recalled,

    /** 投票卡片。 */
    Poll,

    /** 纯图片 / 视频（单张或相册），时间叠在媒体右下角。 */
    Media,

    /** 图片 / 视频 + 说明文字。 */
    MediaCaption,

    /** 文件（可带说明文字）。 */
    File,

    /** 语音。 */
    Voice,

    /** 本版本不认识的类型且没有任何可显示文字：统一占位（FR-050 / T021）。 */
    Unsupported,

    /** 文字（含未知类型但带降级文字的消息）。 */
    Text,

    /** 贴纸（011 FR-020）：无气泡大图，下方时间胶囊。 */
    Sticker,

    /** 单发 1～3 个面板表情（011 FR-013）：无气泡、放大并播放动效。 */
    BigEmoji,
    ;

    /** 是否画成气泡；否则是居中的系统胶囊。 */
    val isBubble: Boolean get() = this != System && this != RecalledByAdmin && this != Recalled
}

/**
 * 选择气泡类型。顺序即优先级：撤回 > 系统 > 投票 > 未知占位 > 贴纸 > 附件 > 大表情 > 文字。
 * [pollsAvailable] 为 false（没有投票仓库）时投票消息按普通消息渲染，与 v3 一致。
 */
fun v4BubbleKind(message: ChatMessage, pollsAvailable: Boolean): V4BubbleKind {
    // 019：按权益可见的保留原文照常按内容画气泡（页脚标注“已撤回 / 对方已删除聊天记录…”），其余已删除消息为居中占位。
    if (message.isDeleted && message.retainedNotice == null) return if (message.recalledByAdmin) V4BubbleKind.RecalledByAdmin else V4BubbleKind.Recalled
    if (message.isSystemNotice) return V4BubbleKind.System
    if (pollsAvailable && message.pollId != null) return V4BubbleKind.Poll
    if (message.isUnsupported) return V4BubbleKind.Unsupported
    if (v4IsStickerMessage(message)) return V4BubbleKind.Sticker
    val attachments = message.parts.filter { it.type != MessagePartType.Text && it.attachment != null }
    if (attachments.isEmpty()) return if (v4BigEmojiOf(message) != null) V4BubbleKind.BigEmoji else V4BubbleKind.Text
    val hasText = message.visibleText().isNotBlank()
    return when {
        attachments.all { it.type == MessagePartType.Image || it.type == MessagePartType.Video } ->
            if (hasText) V4BubbleKind.MediaCaption else V4BubbleKind.Media
        attachments.any { it.type == MessagePartType.File } -> V4BubbleKind.File
        attachments.all { it.type == MessagePartType.Audio } -> V4BubbleKind.Voice
        // 图片与语音等混排：按带说明的媒体气泡处理（各附件块依次排列）。
        else -> V4BubbleKind.MediaCaption
    }
}

/**
 * 连续消息合并（原型：同一发送者相邻的气泡合并为一组）：
 * - 组内第一条显示发送者名（群聊、对方消息）；
 * - 组内最后一条带气泡尾巴，群聊里对方消息在最后一条旁显示头像，其余留出头像位；
 * - 组内间距 2dp，组间 8dp。
 */
data class V4MessageGrouping(
    val continuesPrevious: Boolean,
    val continuesNext: Boolean,
) {
    val showTail: Boolean get() = !continuesNext

    fun showSenderName(isGroup: Boolean, isSelf: Boolean): Boolean = isGroup && !isSelf && !continuesPrevious

    fun showAvatar(isGroup: Boolean, isSelf: Boolean): Boolean = isGroup && !isSelf && !continuesNext

    companion object {
        val Standalone = V4MessageGrouping(continuesPrevious = false, continuesNext = false)
    }
}

/** 两条消息能否合并为一组：同一发送者、同一天、都是气泡消息。 */
fun v4CanGroup(a: ChatMessage, b: ChatMessage, pollsAvailable: Boolean, zone: ZoneId = ZoneId.systemDefault()): Boolean =
    a.senderId == b.senderId &&
        v4BubbleKind(a, pollsAvailable).isBubble &&
        v4BubbleKind(b, pollsAvailable).isBubble &&
        a.localDate(zone) == b.localDate(zone)

private fun ChatMessage.localDate(zone: ZoneId): LocalDate = createdAt.atZone(zone).toLocalDate()

/**
 * 按消息 id 给出合并信息。[breakBefore] 是“未读分隔线”所在消息的 id：分隔线会把一组消息拆开。
 */
fun v4MessageGroupings(
    messages: List<ChatMessage>,
    pollsAvailable: Boolean,
    breakBefore: String? = null,
    zone: ZoneId = ZoneId.systemDefault(),
): Map<String, V4MessageGrouping> {
    val result = HashMap<String, V4MessageGrouping>(messages.size)
    messages.forEachIndexed { index, message ->
        val previous = messages.getOrNull(index - 1)
        val next = messages.getOrNull(index + 1)
        result[message.id] =
            V4MessageGrouping(
                continuesPrevious = previous != null && message.id != breakBefore && v4CanGroup(previous, message, pollsAvailable, zone),
                continuesNext = next != null && next.id != breakBefore && v4CanGroup(message, next, pollsAvailable, zone),
            )
    }
    return result
}

/**
 * 未读分隔线（“以下为新消息”）所在的消息 id：进入会话时有 [unreadCount] 条未读，取最后 [unreadCount] 条
 * 他人消息里最早的一条；已加载的他人消息不足时取已加载的最早一条。没有未读、或全是自己的消息时为 null。
 * 只在进入会话时计算一次，之后收到的新消息不移动分隔线。
 */
fun v4UnreadSeparatorAnchor(messages: List<ChatMessage>, currentUserId: String, unreadCount: Int): String? {
    if (unreadCount <= 0) return null
    val others = messages.filter { it.senderId != currentUserId && !it.isSystemNotice && it.status == MessageStatus.Sent }
    if (others.isEmpty()) return null
    return others[(others.size - unreadCount).coerceAtLeast(0)].id
}

/**
 * 015 FR-020：第一条未读（“未读消息”分隔条与打开落点）。锚点按服务端水位：晚于 `(lastReadAt, lastReadMessageId)`
 * 的第一条他人消息（不含系统提示、本地待发与对方操作记录）；第一条未读不在已加载范围时取已加载的最早一条未读。
 * 没有水位（取阅读位置失败 / 旧服务端 / 从未读过）时退回按未读数倒数（[v4UnreadSeparatorAnchor]）。
 * 未读数为 0、或水位之后没有他人消息时为 null（落在底部）。
 */
fun v4FirstUnreadAnchor(
    messages: List<ChatMessage>,
    currentUserId: String,
    unreadCount: Int,
    lastReadAt: java.time.Instant?,
    lastReadMessageId: String? = null,
    allowOldestFallback: Boolean = true,
): String? {
    if (unreadCount <= 0) return null
    if (lastReadAt == null) {
        val candidates = messages.filterNot { it.id.startsWith("peer-event-") }
        if (!allowOldestFallback) {
            val othersCount = candidates.count { it.senderId != currentUserId && !it.isSystemNotice && it.status == MessageStatus.Sent }
            if (othersCount == 0 || unreadCount > othersCount) return null
        }
        return v4UnreadSeparatorAnchor(candidates, currentUserId, unreadCount)
    }
    return messages.firstOrNull { message ->
        !message.isSystemNotice &&
            com.redcode.im.androidapp.data.chat.ReadWatermark.isReadable(message, currentUserId) &&
            com.redcode.im.androidapp.data.chat.ReadWatermark.isAfter(message, lastReadAt, lastReadMessageId)
    }?.id
}

/** 转发来源（消息原始 JSON 的 `forward_message`）。 */
data class V4ForwardSource(
    val senderId: String,
    /** 原发送者显示名：昵称优先；「群成员资料仅群主/管理员可见」开启时不回落账号。 */
    val senderName: String,
)

private val lenientJson = Json { ignoreUnknownKeys = true }

/**
 * 从服务端原始消息 JSON（FR-051 保存的 `rawJson`）里取转发来源；不是转发消息、旧缓存（无原始 JSON）
 * 或 JSON 损坏时为 null，消息照常显示，只是没有“转发自”一行。
 */
fun v4ForwardSource(rawJson: String?, adminOnly: Boolean): V4ForwardSource? {
    if (rawJson.isNullOrBlank() || !rawJson.contains("forward_message")) return null
    return runCatching {
        val root = lenientJson.parseToJsonElement(rawJson) as? JsonObject ?: return null
        val forward = root["forward_message"] as? JsonObject ?: return null
        fun text(key: String): String? =
            (forward[key] as? JsonPrimitive)?.takeIf { it !is JsonNull }?.contentOrNull?.takeIf { it.isNotBlank() }
        val senderId = text("sender_id") ?: return null
        V4ForwardSource(
            senderId = senderId,
            senderName = memberFallbackDisplayName(text("sender_nickname"), text("sender_username"), senderId, adminOnly = adminOnly),
        )
    }.getOrNull()
}

/**
 * 群聊顶栏副标题是否显示成员数：「群成员资料仅群主/管理员可见」开启时，普通成员不显示
 * （沿用 v3 顶栏对普通成员不展示成员数的隐私口径）；群主、管理员始终显示。
 */
fun v4GroupMemberCountVisible(adminOnly: Boolean, role: GroupMemberRole): Boolean =
    !adminOnly || role != GroupMemberRole.Member

/** 顶栏返回按钮上的未读数（其它会话里有未读的个数）：0 不显示，超过 99 显示 “99+”。 */
fun v4BackUnreadLabel(count: Int): String? =
    when {
        count <= 0 -> null
        count > 99 -> "99+"
        else -> count.toString()
    }

/** 发送者名字颜色序号（原型 `--name-1…7`，与头像色号同一套散列）。 */
fun v4SenderNameColorIndex(senderId: String, paletteSize: Int): Int {
    if (paletteSize <= 0) return 0
    var h = 0L
    senderId.forEach { h = (h * 31 + it.code) % 1_000_000_007L }
    return (h % paletteSize).toInt()
}

/** 相册布局（原型 `.album.n2…n5`）。 */
enum class V4AlbumLayout {
    /** 单张：铺满气泡宽度。 */
    Single,

    /** 2 张：并排。 */
    Pair,

    /** 3 张：左边一大、右边上下两小。 */
    OneLargeTwoSmall,

    /** 4 张：田字。 */
    Grid2,

    /** 5 张及以上：三列。 */
    Grid3,
}

fun v4AlbumLayout(count: Int): V4AlbumLayout =
    when {
        count <= 1 -> V4AlbumLayout.Single
        count == 2 -> V4AlbumLayout.Pair
        count == 3 -> V4AlbumLayout.OneLargeTwoSmall
        count == 4 -> V4AlbumLayout.Grid2
        else -> V4AlbumLayout.Grid3
    }
