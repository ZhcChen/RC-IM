package com.redcode.im.androidapp.feature.chat.v4

import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.core.model.isSystemNotice
import com.redcode.im.androidapp.core.model.pollId
import com.redcode.im.androidapp.core.model.visibleText
import com.redcode.im.androidapp.feature.chat.MessageTranslation
import com.redcode.im.androidapp.feature.chat.TranslationPhase
import com.redcode.im.androidapp.feature.chat.messageCopyText
import com.redcode.im.androidapp.feature.rooms.groupMemberLabel
import java.text.Normalizer
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter

// v4 聊天页交互的纯逻辑（011 T027 第二部分 2a，与 iOS `V4ChatActionModels.swift` 同一套规则）：
// 消息长按菜单、已读头像堆叠、已读详情分组、多选、置顶条轮换、会话内搜索与高亮、多条转发顺序。
// 不依赖 Compose 运行时，全部在 JVM 单测里验证；渲染在 `V4ChatActionViews.kt` / `V4ChatSubpages.kt`。

// region 消息长按菜单

/**
 * 菜单条目，声明顺序即展示顺序（`ui-v4/README.md`“消息菜单顺序与 v3 统一”）：
 * 重试（失败消息首位）、回复、复制、转发、收藏、翻译 / 隐藏译文 / 显示译文、已读（群聊 N 人已读 / 私聊已读时间）、
 * 置顶 / 取消置顶、编辑、多选、撤回、删除。
 */
enum class V4MessageMenuItem(@param:DrawableRes val icon: Int, @param:StringRes val title: Int, val danger: Boolean = false) {
    Retry(R.drawable.v4_ic_refresh, R.string.retry),
    Reply(R.drawable.v4_ic_reply, R.string.v4_chat_menu_reply),
    Copy(R.drawable.v4_ic_copy, R.string.message_action_copy),
    Forward(R.drawable.v4_ic_forward, R.string.forward),
    Favorite(R.drawable.v4_ic_bookmark, R.string.favorite),
    Unfavorite(R.drawable.v4_ic_bookmark, R.string.unfavorite),
    Translate(R.drawable.v4_ic_translate, R.string.translation_action),
    HideTranslation(R.drawable.v4_ic_translate, R.string.v4_chat_menu_hide_translation),
    ShowTranslation(R.drawable.v4_ic_translate, R.string.v4_chat_menu_show_translation),
    Reads(R.drawable.v4_ic_eye, R.string.chat_read_details),
    ReadTime(R.drawable.v4_ic_eye, R.string.v4_chat_read_time),
    Pin(R.drawable.v4_ic_pin, R.string.pin),
    Unpin(R.drawable.v4_ic_pin_off, R.string.unpin),
    Edit(R.drawable.v4_ic_edit, R.string.edit),
    Select(R.drawable.v4_ic_select, R.string.v4_chat_menu_select),
    Recall(R.drawable.v4_ic_recall, R.string.recall_message, danger = true),
    Delete(R.drawable.v4_ic_trash, R.string.delete, danger = true),
}

/** 译文在菜单里的状态：没有成功的译文 → “翻译”；译文展开 → “隐藏译文”；译文被收起 → “显示译文”。 */
enum class V4TranslationMenuState {
    None,
    Shown,
    Hidden,
    ;

    companion object {
        fun of(translation: MessageTranslation?): V4TranslationMenuState =
            when {
                translation == null || translation.phase != TranslationPhase.Success -> None
                translation.collapsed -> Hidden
                else -> Shown
            }
    }
}

/**
 * 菜单可用条件的输入。权限类判断沿用现有逻辑，由调用方算好传入：
 * [canTranslate] = 服务端翻译可用 && `MessageTranslationController.canOffer`；
 * [canPin] = `canPinMessages`；[canRecallOthers] = `canRecallOthersMessage`（群主 / 管理员撤回他人消息）。
 */
data class V4MessageMenuContext(
    val message: ChatMessage,
    val currentUserId: String,
    val roomType: ChatRoomType,
    val isFavorited: Boolean = false,
    val canTranslate: Boolean = false,
    val translationState: V4TranslationMenuState = V4TranslationMenuState.None,
    val canPin: Boolean = true,
    val canRecallOthers: Boolean = false,
) {
    val isOwn: Boolean get() = message.senderId == currentUserId
    val isLocal: Boolean get() = message.id.startsWith("local-")
    val isFailed: Boolean get() = message.status == MessageStatus.Failed || message.status == MessageStatus.Interrupted

    /** 服务端已确认、未撤回。 */
    val isDelivered: Boolean get() = !isLocal && !message.isDeleted && message.status == MessageStatus.Sent
}

fun v4MessageMenuItems(context: V4MessageMenuContext): List<V4MessageMenuItem> {
    val message = context.message
    // 019 FR-012：按权益保留的原文只允许复制、翻译与（仅自己）删除。
    if (message.isDeleted && message.retainedNotice != null) {
        return buildList {
            if (messageCopyText(message) != null) add(V4MessageMenuItem.Copy)
            if (context.canTranslate) {
                add(
                    when (context.translationState) {
                        V4TranslationMenuState.None -> V4MessageMenuItem.Translate
                        V4TranslationMenuState.Shown -> V4MessageMenuItem.HideTranslation
                        V4TranslationMenuState.Hidden -> V4MessageMenuItem.ShowTranslation
                    },
                )
            }
            add(V4MessageMenuItem.Delete)
        }
    }
    // 未知类型（FR-050）：没有复制 / 编辑 / 翻译，占位只用于显示。
    val known = !message.hasUnknownContentType
    // 大表情（原型 `big`）：没有复制 / 翻译 / 编辑。
    val big = v4BigEmojiOf(message) != null
    return buildList {
        if (context.isOwn && context.isFailed) add(V4MessageMenuItem.Retry)
        add(V4MessageMenuItem.Reply)
        if (known && !big && messageCopyText(message) != null) add(V4MessageMenuItem.Copy)
        // 转发：v3 规则（投票不转发）；本地未发出的消息没有服务端 id，不能转发 / 收藏。
        if (message.pollId == null && !context.isLocal && !message.isDeleted) add(V4MessageMenuItem.Forward)
        if (!context.isLocal && !message.isDeleted) add(if (context.isFavorited) V4MessageMenuItem.Unfavorite else V4MessageMenuItem.Favorite)
        if (known && !big && context.canTranslate && !message.isDeleted) {
            add(
                when (context.translationState) {
                    V4TranslationMenuState.None -> V4MessageMenuItem.Translate
                    V4TranslationMenuState.Shown -> V4MessageMenuItem.HideTranslation
                    V4TranslationMenuState.Hidden -> V4MessageMenuItem.ShowTranslation
                },
            )
        }
        if (context.isOwn && context.isDelivered) {
            when (context.roomType) {
                ChatRoomType.Group -> add(V4MessageMenuItem.Reads)
                ChatRoomType.Direct -> add(V4MessageMenuItem.ReadTime)
                ChatRoomType.Favorite -> Unit
            }
        }
        if (context.canPin && !context.isLocal && !message.isDeleted) add(if (message.isPinned) V4MessageMenuItem.Unpin else V4MessageMenuItem.Pin)
        if (known && !big && context.isOwn && context.isDelivered && message.pollId == null && message.visibleText().isNotBlank()) add(V4MessageMenuItem.Edit)
        if (!message.isDeleted) add(V4MessageMenuItem.Select)
        // 019 FR-005 撤回（双方不可见）：自己已发出的消息；群主 / 管理员撤回群内他人消息。服务端没有时间限制，客户端不另加时限。
        if (V4MessageSelection.canRecall(message, context.currentUserId, context.roomType, context.canRecallOthers)) {
            add(V4MessageMenuItem.Recall)
        }
        // 019 FR-005 删除（仅自己）：任何消息都可从自己这边删除；私聊里自己的消息可在确认框勾选“同时为对方删除”（= 撤回）。
        if (!message.isDeleted) add(V4MessageMenuItem.Delete)
    }
}

// endregion

// region 已读头像堆叠与已读详情

/** 群聊本人消息菜单里的“N 人已读”：最多叠 5 个已读成员头像（最近读的在前）；无人已读时文案“暂无人已读”、不叠头像。 */
data class V4ReadStack(val total: Int, val avatars: List<MessageReadInfo>) {
    val isEmpty: Boolean get() = total <= 0

    companion object {
        const val MAX_AVATARS = 5

        fun of(readers: List<MessageReadInfo>, total: Int? = null, max: Int = MAX_AVATARS): V4ReadStack =
            V4ReadStack(
                total = total ?: readers.size,
                avatars = readers.withIndex().sortedWith(compareByDescending<IndexedValue<MessageReadInfo>> { it.value.readAt }.thenBy { it.index }).map { it.value }.take(max),
            )
    }
}

/** 已读名单去掉发送者本人（服务端把发送者自己的已读游标也算在内）。 */
fun v4ReadersExcludingSender(readers: List<MessageReadInfo>, senderId: String): List<MessageReadInfo> =
    readers.filter { it.userId != senderId }

/**
 * 已读详情的一行成员。名字：好友备注 > 昵称 > 账号（资料仅管理员可见时不回落账号）；有备注时 [originalName] 为原名；
 * [account] 为 `@账号`，服务端在“群成员资料仅群主 / 管理员可见”下把受限成员的账号置空，此时为 null（界面显示“成员”）。
 */
data class V4ReadsRow(
    val userId: String,
    val name: String,
    val originalName: String?,
    val account: String?,
    val readAt: Instant?,
    val avatarObjectKey: String?,
)

private fun readsRow(
    userId: String,
    username: String,
    nickname: String?,
    remark: String?,
    readAt: Instant?,
    avatarObjectKey: String?,
    adminOnly: Boolean,
): V4ReadsRow {
    val label = groupMemberLabel(RoomMember(userId = userId, username = username, nickname = nickname), remark, adminOnly)
    val cleanRemark = remark?.trim()?.takeIf { it.isNotEmpty() }
    val original =
        cleanRemark?.let {
            (nickname?.trim()?.takeIf { n -> n.isNotEmpty() } ?: username.trim().takeIf { u -> u.isNotEmpty() && !adminOnly })
                ?.takeIf { o -> o != label.primary }
        }
    return V4ReadsRow(
        userId = userId,
        name = label.primary,
        originalName = original,
        account = username.trim().takeIf { it.isNotEmpty() }?.let { "@$it" },
        readAt = readAt,
        avatarObjectKey = avatarObjectKey,
    )
}

/** 已读成员：先读的在前（同原型）。 */
fun v4ReadRows(
    readers: List<MessageReadInfo>,
    members: List<RoomMember>,
    remarks: Map<String, String>,
    adminOnly: Boolean,
): List<V4ReadsRow> =
    readers.withIndex()
        .sortedWith(compareBy<IndexedValue<MessageReadInfo>> { it.value.readAt }.thenBy { it.index })
        .map { (_, reader) ->
            readsRow(
                userId = reader.userId,
                username = reader.username,
                nickname = reader.nickname,
                remark = remarks[reader.userId],
                readAt = reader.displayReadAt,
                avatarObjectKey = reader.avatarObjectKey ?: members.firstOrNull { it.userId == reader.userId }?.avatarObjectKey,
                adminOnly = adminOnly,
            )
        }

/** 未读成员：群成员里除发送者与已读者以外的人，保持成员列表顺序。 */
fun v4UnreadRows(
    members: List<RoomMember>,
    readers: List<MessageReadInfo>,
    senderId: String,
    remarks: Map<String, String>,
    adminOnly: Boolean,
): List<V4ReadsRow> {
    val readIds = readers.mapTo(mutableSetOf()) { it.userId }
    return members
        .filter { it.userId != senderId && it.userId !in readIds }
        .map { member ->
            readsRow(member.userId, member.username, member.nickname, remarks[member.userId], null, member.avatarObjectKey, adminOnly)
        }
}

/**
 * 私聊本人消息的已读状态：对方在已读名单里 → 已读（带时间）；名单里没有但消息已按水位线标为已读
 * （名单超过保留期 / 旧服务端只有逐条记录）→ 已读（无时间）；否则已送达 / 发送中。
 */
sealed interface V4PrivateReadStatus {
    data class Read(val at: Instant?) : V4PrivateReadStatus

    data object Delivered : V4PrivateReadStatus

    data object Sending : V4PrivateReadStatus
}

fun v4PrivateReadStatus(message: ChatMessage, readers: List<MessageReadInfo>, peerId: String?): V4PrivateReadStatus {
    val reader = readers.firstOrNull { peerId.isNullOrBlank() || it.userId == peerId }
    return when {
        reader != null -> V4PrivateReadStatus.Read(reader.displayReadAt)
        message.readByOthers && !message.isDeleted -> V4PrivateReadStatus.Read(null)
        message.id.startsWith("local-") || message.status == MessageStatus.Pending -> V4PrivateReadStatus.Sending
        else -> V4PrivateReadStatus.Delivered
    }
}

private val readClock: DateTimeFormatter = DateTimeFormatter.ofPattern("HH:mm")
private val readDate: DateTimeFormatter = DateTimeFormatter.ofPattern("MM-dd HH:mm")

/** 已读时间：今天 `HH:mm`；昨天 “昨天 HH:mm”；更早 `MM-dd HH:mm`（与 iOS / 桌面一致）。 */
fun v4ReadTimeLabel(at: Instant, now: Instant, zone: ZoneId, yesterdayLabel: String): String {
    val time = at.atZone(zone)
    val today = LocalDate.ofInstant(now, zone)
    return when (time.toLocalDate()) {
        today -> readClock.format(time)
        today.minusDays(1) -> "$yesterdayLabel ${readClock.format(time)}"
        else -> readDate.format(time)
    }
}

// endregion

// region 多选

/** 多选状态：消息 id 集合 + 底栏三项（转发、复制、删除）的可用性。系统提示与已撤回消息不可选。 */
data class V4MessageSelection(val ids: Set<String> = emptySet()) {
    val count: Int get() = ids.size

    operator fun contains(id: String): Boolean = id in ids

    fun toggle(message: ChatMessage): V4MessageSelection =
        when {
            !isSelectable(message) -> this
            message.id in ids -> copy(ids = ids - message.id)
            else -> copy(ids = ids + message.id)
        }

    /** 消息被撤回 / 删除 / 移出时间线后移出选择。 */
    fun prune(messages: List<ChatMessage>): V4MessageSelection {
        val alive = messages.filter(::isSelectable).mapTo(mutableSetOf()) { it.id }
        val kept = ids.intersect(alive)
        return if (kept.size == ids.size) this else copy(ids = kept)
    }

    /** 按时间顺序取出已选消息。 */
    fun selected(messages: List<ChatMessage>): List<ChatMessage> = v4ChronologicalOrder(messages.filter { it.id in ids })

    data class Actions(val forward: Boolean, val copy: Boolean, val delete: Boolean, val recall: Boolean = false, val favorite: Boolean = false)

    companion object {
        fun isSelectable(message: ChatMessage): Boolean = !message.isDeleted && !message.isSystemNotice

        /**
         * 转发：全部可转发；复制：至少一条有文字；删除（仅自己）：任何可选消息；
         * 撤回：全部是自己已发出的消息，或（群主 / 管理员 [canRecallOthers]）群里的消息。
         */
        fun actions(
            selected: List<ChatMessage>,
            currentUserId: String,
            roomType: ChatRoomType = ChatRoomType.Direct,
            canRecallOthers: (ChatMessage) -> Boolean = { false },
        ): Actions {
            if (selected.isEmpty()) return Actions(forward = false, copy = false, delete = false, recall = false, favorite = false)
            return Actions(
                forward = selected.all(::canForward),
                copy = selected.any { copyPiece(it) != null },
                delete = selected.all { canDelete(it, currentUserId) },
                recall = selected.all { canRecall(it, currentUserId, roomType, canRecallOthers(it)) },
                favorite = selected.all(::canFavorite),
            )
        }

        /** 011 T052：批量收藏（原型 `sel-fav`）——与单条菜单同口径：服务端已有 id、未撤回。 */
        fun canFavorite(message: ChatMessage): Boolean = !message.isDeleted && !message.isSystemNotice && !message.id.startsWith("local-")

        fun canForward(message: ChatMessage): Boolean = message.pollId == null && !message.isDeleted && !message.id.startsWith("local-")

        /** 019：仅自己删除对任何未撤回消息可用（本地未发出的只删本地）。 */
        @Suppress("UNUSED_PARAMETER")
        fun canDelete(message: ChatMessage, currentUserId: String): Boolean = !message.isDeleted && !message.isSystemNotice

        /** 019：撤回——自己已送达的消息（收藏夹除外），或群主 / 管理员撤回群里他人的消息。 */
        fun canRecall(message: ChatMessage, currentUserId: String, roomType: ChatRoomType, canRecallOthers: Boolean): Boolean {
            if (message.isDeleted || message.id.startsWith("local-") || message.isSystemNotice) return false
            if (message.status != MessageStatus.Sent) return false
            return when {
                message.senderId == currentUserId -> roomType != ChatRoomType.Favorite
                else -> canRecallOthers && roomType == ChatRoomType.Group
            }
        }

        private fun copyPiece(message: ChatMessage): String? = if (message.hasUnknownContentType) null else messageCopyText(message)

        /** 复制多条：按时间顺序、每条一段（空行分隔），跳过没有文字的消息。 */
        fun copyText(selected: List<ChatMessage>): String? =
            v4ChronologicalOrder(selected).mapNotNull(::copyPiece).filter { it.isNotEmpty() }.takeIf { it.isNotEmpty() }?.joinToString("\n\n")
    }
}

/** 时间顺序（同一时刻按 id 稳定排序）：多条转发、多选复制都按它执行。 */
fun v4ChronologicalOrder(messages: List<ChatMessage>): List<ChatMessage> =
    com.redcode.im.androidapp.data.chat.orderMessages(messages)

// endregion

// region 置顶条

/**
 * 置顶条轮换（原型 `pinBar`）：`pinned` 为现有顺序（最近置顶在前）；先显示最新一条，点一下跳到当前这条并切到更早的一条，
 * 到最早后回到最新。多条时标题“置顶消息 i/n”（i 按时间先后编号），左侧最多 4 段指示条。
 */
data class V4PinnedCarousel(val position: Int = 0) {
    fun clamped(count: Int): Int = if (count <= 0) 0 else position.coerceIn(0, count - 1)

    fun <T> current(pinned: List<T>): T? = if (pinned.isEmpty()) null else pinned[clamped(pinned.size)]

    /** 点置顶条：返回要跳转的那条与下一状态（更早一条，循环）。 */
    fun <T> advance(pinned: List<T>): Pair<T?, V4PinnedCarousel> {
        if (pinned.isEmpty()) return null to V4PinnedCarousel()
        val index = clamped(pinned.size)
        return pinned[index] to V4PinnedCarousel((index + 1) % pinned.size)
    }

    /** 按时间先后的序号（1 起）。 */
    fun ordinal(count: Int): Int = count - clamped(count)

    fun segmentCount(count: Int): Int = count.coerceIn(1, MAX_SEGMENTS)

    /** 高亮第几段（0 起，自上而下）：同原型 `min(时间序下标, 3)`。 */
    fun activeSegment(count: Int): Int = minOf(ordinal(count) - 1, MAX_SEGMENTS - 1)

    companion object {
        const val MAX_SEGMENTS = 4
    }
}

// endregion

// region 会话内搜索

/** 会话内搜索：结果按时间倒序（最新为第 1 条）；“上一条”去更早、“下一条”去更新。 */
data class V4ChatSearchState(
    val query: String = "",
    val resultIds: List<String> = emptyList(),
    val index: Int = 0,
    val searchedQuery: String? = null,
    val isSearching: Boolean = false,
) {
    val trimmedQuery: String get() = query.trim()
    val currentId: String? get() = resultIds.getOrNull(index)
    val canGoOlder: Boolean get() = index + 1 < resultIds.size
    val canGoNewer: Boolean get() = index > 0 && resultIds.isNotEmpty()

    fun withQuery(value: String): V4ChatSearchState = copy(query = value, isSearching = value.isNotBlank())

    /** 新结果：去重、按时间倒序，回到最新一条。 */
    fun applyResults(results: List<ChatMessage>, forQuery: String): V4ChatSearchState =
        copy(
            resultIds = results.distinctBy { it.id }.sortedWith(compareByDescending<ChatMessage> { it.createdAt }.thenByDescending { it.id }).map { it.id },
            index = 0,
            searchedQuery = forQuery,
            isSearching = false,
        )

    fun older(): V4ChatSearchState = if (canGoOlder) copy(index = index + 1) else this

    fun newer(): V4ChatSearchState = if (canGoNewer) copy(index = index - 1) else this

    sealed interface Status {
        data object Prompt : Status

        data object Searching : Status

        data object None : Status

        data class Position(val current: Int, val total: Int) : Status
    }

    val status: Status
        get() =
            when {
                trimmedQuery.isEmpty() -> Status.Prompt
                searchedQuery != trimmedQuery || (isSearching && resultIds.isEmpty()) -> Status.Searching
                resultIds.isEmpty() -> Status.None
                else -> Status.Position(index + 1, resultIds.size)
            }
}

/** 搜索比较用的折叠：忽略大小写与重音（同原型 `fold`），逐字符折叠保证下标与原文一一对应。 */
internal fun v4FoldChar(c: Char): Char {
    val stripped = Normalizer.normalize(c.toString(), Normalizer.Form.NFD).filter { Character.getType(it) != Character.NON_SPACING_MARK.toInt() }
    return (stripped.singleOrNull() ?: c).lowercaseChar()
}

/** 正文里所有命中的区间（左闭右开，原文下标）。 */
fun v4SearchHighlightRanges(text: String, query: String): List<IntRange> {
    val needle = query.trim()
    if (needle.isEmpty() || text.isEmpty()) return emptyList()
    val haystack = String(CharArray(text.length) { v4FoldChar(text[it]) })
    val folded = String(CharArray(needle.length) { v4FoldChar(needle[it]) })
    val result = mutableListOf<IntRange>()
    var from = 0
    while (from <= haystack.length - folded.length) {
        val found = haystack.indexOf(folded, from)
        if (found < 0) break
        result += found until found + folded.length
        from = found + folded.length
    }
    return result
}

// endregion

// region 多条转发

/** 转发执行计划的一步：先按时间顺序逐条转发，再（明文模式且有附言时）发附言。 */
sealed interface V4ForwardStep {
    data class Forward(val targetRoomId: String, val messageId: String) : V4ForwardStep

    data class Note(val targetRoomId: String, val text: String) : V4ForwardStep
}

/** 每个目标会话：按 [messageIds]（已是时间顺序）逐条转发，最后发附言（[note] 为空或不支持附言时不发）。 */
fun v4ForwardPlan(targets: List<String>, messageIds: List<String>, note: String?): List<List<V4ForwardStep>> {
    val cleanNote = note?.trim()?.takeIf { it.isNotEmpty() }
    return targets.map { target ->
        messageIds.map { V4ForwardStep.Forward(target, it) } + listOfNotNull(cleanNote?.let { V4ForwardStep.Note(target, it) })
    }
}

// endregion
