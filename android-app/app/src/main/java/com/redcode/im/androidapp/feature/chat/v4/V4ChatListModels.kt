package com.redcode.im.androidapp.feature.chat.v4

import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.friendAwareSenderName
import com.redcode.im.androidapp.core.model.hasUnreadMark
import com.redcode.im.androidapp.core.model.matches
import com.redcode.im.androidapp.feature.chat.shouldShowMentionAllTag
import java.text.Normalizer
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.TextStyle
import java.util.Locale

/**
 * v4 会话列表的纯逻辑（011 T027）：分组胶囊、会话行、长按菜单、时间文案、新建聊天选人。
 * 不依赖 Compose 运行时，全部在 JVM 单测里验证；界面在 [V4ChatListScreen]。
 */

// ---------- 分组 ----------

/** 内置分组（任务约定顺序：全部 / 未读 / 私聊 / 群组）；服务端自定义分组排在其后。 */
enum class V4BuiltInFolder(val key: String, @param:StringRes val labelRes: Int) {
    All("all", R.string.v4_chat_folder_all),
    Unread("unread", R.string.v4_chat_folder_unread),
    Private("private", R.string.v4_chat_folder_private),
    Group("group", R.string.v4_chat_folder_group),
    ;

    fun matches(chat: ChatSummary): Boolean =
        when (this) {
            All -> true
            Unread -> chat.hasUnreadMark
            Private -> chat.roomType == ChatRoomType.Direct
            Group -> chat.roomType == ChatRoomType.Group
        }
}

/** 分组胶囊里的一项：内置分组（[builtIn]）或服务端分组（[folder]），二者有且只有一个。 */
data class V4FolderTab(
    val key: String,
    val builtIn: V4BuiltInFolder? = null,
    val folder: ChatFolder? = null,
) {
    /** 服务端分组显示它的名称（可带表情前缀）；内置分组的名称走本地化资源。 */
    val serverLabel: String?
        get() = folder?.let { f -> listOfNotNull(f.emoji?.takeIf(String::isNotBlank), f.name).joinToString(" ") }

    /** 分组本身只含未读会话时不显示角标（原型：`exclude` 含 `read` 的分组不重复显示未读数）。 */
    val unreadOnly: Boolean
        get() = builtIn == V4BuiltInFolder.Unread ||
            (folder != null && folder.excludeFlags and ChatFolder.EXCLUDE_READ != 0) ||
            (folder != null && folder.includeTypes == ChatFolder.INCLUDE_UNREAD && folder.includeRoomIds.isEmpty())

    fun matches(chat: ChatSummary, customerUserIds: Set<String>): Boolean =
        builtIn?.matches(chat) ?: folder?.matches(chat, customerUserIds) ?: false
}

/**
 * 分组胶囊列表：内置四项 + 服务端分组（已删除的不显示）。
 * v3 服务端没有分组接口时 [serverFolders] 为空，只剩内置四项（优雅降级）。
 */
fun v4FolderTabs(serverFolders: List<ChatFolder>): List<V4FolderTab> =
    V4BuiltInFolder.entries.map { V4FolderTab(key = it.key, builtIn = it) } +
        serverFolders.filterNot { it.isDeleted }.map { V4FolderTab(key = "folder:${it.id}", folder = it) }

/** 当前选中的分组；选中的服务端分组被删除（其它设备操作）后回到“全部”。 */
fun v4SelectedFolder(tabs: List<V4FolderTab>, selectedKey: String?): V4FolderTab =
    tabs.firstOrNull { it.key == selectedKey } ?: tabs.first()

fun v4FilterChats(tab: V4FolderTab, chats: List<ChatSummary>, customerUserIds: Set<String>): List<ChatSummary> =
    chats.filter { tab.matches(it, customerUserIds) }

/** 胶囊角标：该分组内有未读（含手动标为未读）的会话个数；只含未读会话的分组不显示。 */
fun v4FolderBadgeCount(tab: V4FolderTab, chats: List<ChatSummary>, customerUserIds: Set<String>): Int =
    if (tab.unreadOnly) 0 else chats.count { it.hasUnreadMark && tab.matches(it, customerUserIds) }

/** “客户”类型的判定依据：设了好友备注的用户。 */
fun v4CustomerUserIds(remarks: Map<String, String>): Set<String> =
    remarks.filterValues { it.isNotBlank() }.keys

// ---------- 会话行 ----------

/** 最后一条消息的类型前缀图标（原型 `.preview-thumb` / `.preview-kind`）。 */
enum class V4PreviewKind(@param:DrawableRes val iconRes: Int?) {
    None(null),
    Image(R.drawable.v4_ic_image),
    Video(R.drawable.v4_ic_video),
    Voice(R.drawable.v4_ic_mic),
    File(R.drawable.v4_ic_file),
}

fun v4PreviewKind(messageType: String?): V4PreviewKind =
    when (messageType?.trim()?.lowercase()) {
        "image" -> V4PreviewKind.Image
        "video" -> V4PreviewKind.Video
        "audio", "voice" -> V4PreviewKind.Voice
        "file" -> V4PreviewKind.File
        else -> V4PreviewKind.None
    }

/** 行右下角角标。 */
sealed interface V4RowBadge {
    data object None : V4RowBadge

    /** 未读数；[muted] 为免打扰会话（灰色）。 */
    data class Count(val text: String, val muted: Boolean) : V4RowBadge

    /** 手动标为未读且没有未读消息：只显示一个空角标。 */
    data class Marked(val muted: Boolean) : V4RowBadge
}

data class V4ChatRowState(
    val title: String,
    /** 收藏夹（自己的备忘会话）：主色底星标头像。 */
    val isSaved: Boolean,
    /** 群聊里他人发的最后一条消息：发送者名（备注优先）；己方消息、私聊、系统消息为 null。 */
    val senderPrefix: String?,
    val previewKind: V4PreviewKind,
    val previewText: String,
    /** 最后一条是自己发的：时间前显示发送状态。 */
    val outgoing: Boolean,
    /** 最后一条己方消息已被他人读到：双勾（否则单勾）；仅 [outgoing] 时有意义。 */
    val outgoingRead: Boolean = false,
    val badge: V4RowBadge,
    /** 有未读且最后一条 @所有人：角标前加 @ 标记。 */
    val mention: Boolean,
    /** 置顶图标：没有任何角标时才显示（原型右下角二选一）。 */
    val showPin: Boolean,
    val muted: Boolean,
    /** v3 的“仅 @ 提醒”通知模式：名称后显示 @ 小图标。 */
    val mentionsOnly: Boolean,
)

const val V4_ROW_MAX_UNREAD: Int = 999

fun v4UnreadBadgeText(count: Int): String = if (count > V4_ROW_MAX_UNREAD) "$V4_ROW_MAX_UNREAD+" else count.toString()

/**
 * 024 FR-006：会话行“@”圆形标记。服务端给出未读 @ 数（`unread_mention_count` > 0）即显示；
 * 旧服务端没有该字段时沿用本地对最后一条 @所有人 的判断。私聊恒不显示。
 * 静音会话同样显示，颜色保持强调色（未读数气泡才变灰）。
 */
fun v4RowShowsMention(chat: ChatSummary): Boolean =
    chat.roomType == ChatRoomType.Group &&
        (chat.unreadMentionCount > 0 || shouldShowMentionAllTag(chat.roomType, chat.unreadCount, chat.lastMessagePreview))

/**
 * 会话行状态。
 * - 名称：收藏夹用固定名称；私聊按好友备注优先（备注改动后不等会话列表刷新即生效）。
 * - 预览：[previewText] 是调用方已本地化的摘要；有类型图标且文字只是 `[类型]` 占位时去掉方括号。
 * - 角标：未读数（静音灰）> 手动标未读空角标 > 置顶图标。
 */
fun v4ChatRowState(
    chat: ChatSummary,
    currentUserId: String,
    remarks: Map<String, String>,
    savedTitle: String,
    previewText: String,
): V4ChatRowState {
    val isSaved = chat.roomType == ChatRoomType.Favorite
    val title =
        when {
            isSaved -> savedTitle
            chat.roomType == ChatRoomType.Direct -> friendAwareSenderName(chat.friendUserId, chat.title, remarks)
            else -> chat.title
        }
    val outgoing = chat.lastMessageSenderId != null && chat.lastMessageSenderId == currentUserId
    val isSystem = chat.lastMessageType?.trim()?.lowercase() == "system"
    val senderPrefix =
        if (chat.roomType == ChatRoomType.Group && !outgoing && !isSystem) {
            chat.lastMessageSenderName
                ?.takeIf { it.isNotBlank() }
                ?.let { friendAwareSenderName(chat.lastMessageSenderId, it, remarks) }
        } else {
            null
        }
    val kind = v4PreviewKind(chat.lastMessageType)
    val text = previewText.trim()
    val bracketOnly = text.length > 2 && text.startsWith("[") && text.endsWith("]") && text.indexOf(']') == text.lastIndex
    val badge =
        when {
            chat.unreadCount > 0 -> V4RowBadge.Count(v4UnreadBadgeText(chat.unreadCount), chat.isMuted)
            chat.markedUnread -> V4RowBadge.Marked(chat.isMuted)
            else -> V4RowBadge.None
        }
    return V4ChatRowState(
        title = title,
        isSaved = isSaved,
        senderPrefix = senderPrefix,
        previewKind = kind,
        previewText = if (kind != V4PreviewKind.None && bracketOnly) text.substring(1, text.length - 1) else text,
        outgoing = outgoing,
        outgoingRead = outgoing && chat.lastMessageReadByOthers,
        badge = badge,
        mention = v4RowShowsMention(chat),
        showPin = chat.isPinned && badge == V4RowBadge.None,
        muted = chat.isMuted,
        mentionsOnly = !chat.isMuted && chat.notificationMode == ChatNotificationMode.MentionsOnly,
    )
}

/**
 * 会话行时间：当天 `HH:mm`、昨天、近 7 天内显示星期缩写、同年 `MM/dd`、更早 `yy/MM/dd`；
 * 没有消息（EPOCH）不显示。
 */
fun v4ChatRowTime(
    value: Instant,
    now: Instant,
    yesterdayLabel: String,
    locale: Locale,
    zone: ZoneId = ZoneId.systemDefault(),
): String {
    if (value == Instant.EPOCH) return ""
    val zoned = value.atZone(zone)
    val date = zoned.toLocalDate()
    val today: LocalDate = now.atZone(zone).toLocalDate()
    return when {
        date == today -> ROW_TIME.format(zoned)
        date == today.minusDays(1) -> yesterdayLabel
        date.isAfter(today.minusDays(7)) && date.isBefore(today) -> date.dayOfWeek.getDisplayName(TextStyle.SHORT, locale)
        date.year == today.year -> ROW_DATE.format(zoned)
        else -> ROW_DATE_YEAR.format(zoned)
    }
}

private val ROW_TIME: DateTimeFormatter = DateTimeFormatter.ofPattern("HH:mm", Locale.ROOT)
private val ROW_DATE: DateTimeFormatter = DateTimeFormatter.ofPattern("MM/dd", Locale.ROOT)
private val ROW_DATE_YEAR: DateTimeFormatter = DateTimeFormatter.ofPattern("yy/MM/dd", Locale.ROOT)

// ---------- 长按菜单 ----------

enum class V4ChatMenuAction(
    @param:StringRes val labelRes: Int,
    @param:DrawableRes val iconRes: Int,
    val danger: Boolean = false,
) {
    Pin(R.string.v4_chat_pin, R.drawable.v4_ic_pin),
    Unpin(R.string.v4_chat_unpin, R.drawable.v4_ic_pin_off),
    Mute(R.string.v4_chat_mute, R.drawable.v4_ic_mute),
    Unmute(R.string.v4_chat_unmute, R.drawable.v4_ic_bell),
    MarkRead(R.string.v4_chat_mark_read, R.drawable.v4_ic_checks),
    MarkUnread(R.string.v4_chat_mark_unread, R.drawable.v4_ic_mark_unread_mobile),
    Archive(R.string.v4_chat_archive, R.drawable.v4_ic_archive),
    Unarchive(R.string.v4_chat_unarchive, R.drawable.v4_ic_unarchive),
    Delete(R.string.v4_chat_delete, R.drawable.v4_ic_trash, danger = true),
    DeleteAndLeave(R.string.v4_chat_delete_leave, R.drawable.v4_ic_trash, danger = true),
    ;

    val testTag: String get() = "chat-menu-${name.lowercase()}"
}

/**
 * 长按菜单项（原型 `openMenu`）。
 * - 收藏夹只有置顶和已读类操作（不能静音、归档、删除）。
 * - 已归档列表：取消归档、标为已读 / 未读（原型归档菜单，011 T052）、删除。
 * - “标为未读”需要 v4 服务端：[markUnreadSupported] 为 false（v3 服务端）时不显示；有未读时显示“标为已读”
 *   （v3 服务端同样可用，走已读上报）。
 */
fun v4ChatMenuActions(chat: ChatSummary, archived: Boolean, markUnreadSupported: Boolean): List<V4ChatMenuAction> {
    if (archived) {
        return buildList {
            add(V4ChatMenuAction.Unarchive)
            when {
                chat.hasUnreadMark -> add(V4ChatMenuAction.MarkRead)
                markUnreadSupported -> add(V4ChatMenuAction.MarkUnread)
            }
            add(V4ChatMenuAction.Delete)
        }
    }
    val saved = chat.roomType == ChatRoomType.Favorite
    return buildList {
        add(if (chat.isPinned) V4ChatMenuAction.Unpin else V4ChatMenuAction.Pin)
        if (!saved) add(if (chat.isMuted) V4ChatMenuAction.Unmute else V4ChatMenuAction.Mute)
        when {
            chat.hasUnreadMark -> add(V4ChatMenuAction.MarkRead)
            markUnreadSupported -> add(V4ChatMenuAction.MarkUnread)
        }
        if (!saved) {
            add(V4ChatMenuAction.Archive)
            add(if (chat.roomType == ChatRoomType.Group) V4ChatMenuAction.DeleteAndLeave else V4ChatMenuAction.Delete)
        }
    }
}

/** 列表主体显示什么（空 / 加载 / 错误态）。 */
enum class V4ChatListBody { Loading, Error, Empty, FolderEmpty, List }

/**
 * - 没有任何会话：首次加载未完成 → 加载态；加载失败 → 错误态（可重试）；否则空态。
 * - 有会话但加载失败：仍显示列表（错误走轻提示，不挡住已缓存的会话）。
 * - 有会话但当前分组为空：分组空态。
 */
fun v4ChatListBody(totalChats: Int, visibleChats: Int, initialLoadDone: Boolean, hasError: Boolean): V4ChatListBody =
    when {
        totalChats == 0 && hasError -> V4ChatListBody.Error
        totalChats == 0 && !initialLoadDone -> V4ChatListBody.Loading
        totalChats == 0 -> V4ChatListBody.Empty
        visibleChats == 0 -> V4ChatListBody.FolderEmpty
        else -> V4ChatListBody.List
    }

// ---------- 新建聊天：选人 ----------

/** 搜索用折叠：去重音、转小写（原型 `fold`），“jose” 能搜到 “José”。 */
fun v4SearchFold(text: String): String =
    Normalizer.normalize(text, Normalizer.Form.NFD).replace(COMBINING_MARKS, "").lowercase(Locale.ROOT)

private val COMBINING_MARKS = Regex("\\p{Mn}+")

/** 联系人显示名：备注优先，其次昵称（[Contact.displayName]）。 */
val Contact.v4PrimaryName: String
    get() = remark?.trim()?.takeIf { it.isNotEmpty() } ?: displayName

data class V4ContactSection(val letter: String, val contacts: List<Contact>)

/**
 * 新建聊天的联系人列表：按备注 / 昵称 / 账号搜索，按显示名排序后以首字母分段（非字母归入 `#`，排在最后）。
 */
fun v4NewChatSections(contacts: List<Contact>, query: String): List<V4ContactSection> {
    val key = v4SearchFold(query.trim())
    val matched =
        contacts.filter { contact ->
            key.isEmpty() ||
                listOf(contact.remark, contact.displayName, contact.accountName).any { !it.isNullOrBlank() && v4SearchFold(it).contains(key) }
        }
    return matched
        .sortedWith(compareBy<Contact> { v4SearchFold(it.v4PrimaryName) }.thenBy { it.userId })
        .groupBy { contact ->
            val first = v4SearchFold(contact.v4PrimaryName).firstOrNull()?.uppercaseChar()
            if (first != null && first in 'A'..'Z') first.toString() else "#"
        }
        .map { (letter, list) -> V4ContactSection(letter, list) }
        .sortedWith(compareBy<V4ContactSection> { it.letter == "#" }.thenBy { it.letter })
}
