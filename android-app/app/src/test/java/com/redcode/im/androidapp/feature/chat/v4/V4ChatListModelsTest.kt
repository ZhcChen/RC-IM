package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.hasUnreadMark
import com.redcode.im.androidapp.core.model.matches
import com.redcode.im.androidapp.core.model.mergeChatFolders
import java.time.Instant
import java.time.ZoneId
import java.util.Locale
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** v4 会话列表纯逻辑：行渲染各状态、分组筛选与降级、标未读、菜单、时间、新建聊天选人。 */
class V4ChatListModelsTest {
    private val me = "me"

    private fun chat(
        id: String,
        type: ChatRoomType = ChatRoomType.Direct,
        unread: Int = 0,
        marked: Boolean = false,
        muted: Boolean = false,
        pinned: Boolean = false,
        friend: String? = if (type == ChatRoomType.Direct) "u-$id" else null,
        title: String = id,
        preview: String = "hola",
        lastSender: String? = null,
        lastSenderName: String? = null,
        lastType: String? = "text",
        mode: ChatNotificationMode = ChatNotificationMode.All,
    ) = ChatSummary(
        roomId = id,
        title = title,
        roomType = type,
        lastMessagePreview = preview,
        friendUserId = friend,
        unreadCount = unread,
        isPinned = pinned,
        isMuted = muted,
        notificationMode = mode,
        markedUnread = marked,
        lastMessageSenderId = lastSender,
        lastMessageSenderName = lastSenderName,
        lastMessageType = lastType,
    )

    private fun row(chat: ChatSummary, remarks: Map<String, String> = emptyMap(), preview: String = chat.lastMessagePreview) =
        v4ChatRowState(chat, currentUserId = me, remarks = remarks, savedTitle = "Favoritos", previewText = preview)

    // ---------- 会话行 ----------

    @Test
    fun rowTitle_prefersFriendRemarkForDirectChats_andFixedNameForSavedMessages() {
        val direct = chat("a", title = "Ana", friend = "u-ana")
        assertEquals("Ana", row(direct).title)
        // 备注优先，且不依赖会话列表重新拉取。
        assertEquals("Cliente Ana", row(direct, remarks = mapOf("u-ana" to "Cliente Ana")).title)
        // 群名不受备注影响。
        assertEquals("Ventas", row(chat("g", type = ChatRoomType.Group, title = "Ventas"), remarks = mapOf("g" to "x")).title)
        val saved = row(chat("s", type = ChatRoomType.Favorite, title = "favorite-room"))
        assertEquals("Favoritos", saved.title)
        assertTrue(saved.isSaved)
    }

    @Test
    fun rowBadge_countMutedMarkedAndPin() {
        assertEquals(V4RowBadge.Count("3", muted = false), row(chat("a", unread = 3)).badge)
        // 静音会话的未读角标为灰色。
        assertEquals(V4RowBadge.Count("12", muted = true), row(chat("a", unread = 12, muted = true)).badge)
        assertEquals(V4RowBadge.Count("999+", muted = false), row(chat("a", unread = 1000)).badge)
        // 手动标为未读且没有未读消息：空角标；有未读消息时仍显示数字。
        assertEquals(V4RowBadge.Marked(muted = false), row(chat("a", marked = true)).badge)
        assertEquals(V4RowBadge.Marked(muted = true), row(chat("a", marked = true, muted = true)).badge)
        assertEquals(V4RowBadge.Count("2", muted = false), row(chat("a", unread = 2, marked = true)).badge)
        assertEquals(V4RowBadge.None, row(chat("a")).badge)
        // 置顶图标只在没有角标时显示。
        assertTrue(row(chat("a", pinned = true)).showPin)
        assertFalse(row(chat("a", pinned = true, unread = 1)).showPin)
        assertFalse(row(chat("a", pinned = true, marked = true)).showPin)
        assertFalse(row(chat("a")).showPin)
    }

    @Test
    fun rowMutedAndMentionsOnlyIcons() {
        assertTrue(row(chat("a", muted = true)).muted)
        assertFalse(row(chat("a", muted = true)).mentionsOnly)
        val mentionsOnly = row(chat("g", type = ChatRoomType.Group, mode = ChatNotificationMode.MentionsOnly))
        assertFalse(mentionsOnly.muted)
        assertTrue(mentionsOnly.mentionsOnly)
    }

    @Test
    fun rowPreview_senderPrefixOutgoingStatusAndTypeIcon() {
        // 群聊里他人的消息带发送者前缀（备注优先）。
        val group = chat("g", type = ChatRoomType.Group, lastSender = "u-lau", lastSenderName = "Laura", preview = "Listo")
        assertEquals("Laura", row(group).senderPrefix)
        assertEquals("Jefa", row(group, remarks = mapOf("u-lau" to "Jefa")).senderPrefix)
        assertFalse(row(group).outgoing)
        // 自己发的：显示发送状态，不带前缀。
        val mine = chat("g", type = ChatRoomType.Group, lastSender = me, lastSenderName = "Yo")
        assertTrue(row(mine).outgoing)
        assertNull(row(mine).senderPrefix)
        // 水位线已读：最后一条己方消息已被他人读到 → 双勾；他人消息即使带标记也不显示状态。
        assertFalse(row(mine).outgoingRead)
        assertTrue(row(mine.copy(lastMessageReadByOthers = true)).outgoingRead)
        assertFalse(row(group.copy(lastMessageReadByOthers = true)).outgoingRead)
        // 私聊、系统消息不带前缀。
        assertNull(row(chat("a", lastSender = "u-a", lastSenderName = "Ana")).senderPrefix)
        assertNull(row(chat("g", type = ChatRoomType.Group, lastSender = "u-x", lastSenderName = "X", lastType = "system")).senderPrefix)
        // 类型前缀图标；只有占位文字时去掉方括号。
        val image = row(chat("a", lastType = "image"), preview = "[Imagen]")
        assertEquals(V4PreviewKind.Image, image.previewKind)
        assertEquals("Imagen", image.previewText)
        assertEquals("Comprobante [1]", row(chat("a", lastType = "image"), preview = "Comprobante [1]").previewText)
        assertEquals("[Mensaje]", row(chat("a", lastType = "text"), preview = "[Mensaje]").previewText)
        assertEquals(V4PreviewKind.Voice, v4PreviewKind("voice"))
        assertEquals(V4PreviewKind.Voice, v4PreviewKind("AUDIO"))
        assertEquals(V4PreviewKind.File, v4PreviewKind("file"))
        assertEquals(V4PreviewKind.Video, v4PreviewKind("video"))
        assertEquals(V4PreviewKind.None, v4PreviewKind("mixed"))
        assertEquals(V4PreviewKind.None, v4PreviewKind(null))
    }

    @Test
    fun rowMention_onlyForUnreadGroupMentionAll() {
        val mention = chat("g", type = ChatRoomType.Group, unread = 2, preview = "@all junta a las 5")
        assertTrue(row(mention).mention)
        assertFalse(row(mention.copy(unreadCount = 0)).mention)
        assertFalse(row(chat("a", unread = 2, preview = "@all hola")).mention)
    }

    @Test
    fun rowMention_followsServerUnreadMentionCount_024() {
        val group = chat("g", type = ChatRoomType.Group, unread = 3)
        // 服务端给出未读 @ 数：显示，且与最后一条是不是 @所有人 无关。
        assertTrue(row(group.copy(unreadMentionCount = 1)).mention)
        assertFalse(row(group.copy(unreadMentionCount = 0)).mention)
        // 静音会话同样显示 @ 标记，未读数角标变灰（@ 标记本身不带静音态，保持强调色）。
        val muted = row(group.copy(isMuted = true, unreadMentionCount = 2))
        assertTrue(muted.mention)
        assertEquals(V4RowBadge.Count("3", true), muted.badge)
        // 没有未读数只有未读 @（极端口径差）：@ 标记仍显示。
        assertTrue(row(group.copy(unreadCount = 0, unreadMentionCount = 1)).mention)
        // 私聊恒不显示。
        assertFalse(row(chat("a", unread = 1).copy(unreadMentionCount = 1)).mention)
        // 角标口径不变：@ 不改变未读数。
        assertEquals(V4RowBadge.Count("3", false), row(group.copy(unreadMentionCount = 2)).badge)
    }

    @Test
    fun rowTime_todayYesterdayWeekdayAndDates() {
        val zone = ZoneId.of("UTC")
        val now = Instant.parse("2026-11-20T15:00:00Z")
        fun time(value: String) = v4ChatRowTime(Instant.parse(value), now, "Ayer", Locale.forLanguageTag("es"), zone)
        assertEquals("09:05", time("2026-11-20T09:05:00Z"))
        assertEquals("Ayer", time("2026-11-19T23:59:00Z"))
        // 近 7 天内显示星期缩写（西语）。
        assertEquals(Instant.parse("2026-11-16T10:00:00Z").atZone(zone).dayOfWeek.getDisplayName(java.time.format.TextStyle.SHORT, Locale.forLanguageTag("es")), time("2026-11-16T10:00:00Z"))
        assertEquals("11/08", time("2026-11-08T10:00:00Z"))
        assertEquals("25/12/31", time("2025-12-31T10:00:00Z"))
        assertEquals("", v4ChatRowTime(Instant.EPOCH, now, "Ayer", Locale.ROOT, zone))
    }

    // ---------- 分组 ----------

    @Test
    fun folderTabs_builtInOrderThenServerFolders_andV3ServerDegradesToBuiltInOnly() {
        // v3 服务端：没有分组接口，只有内置四项。
        assertEquals(listOf("all", "unread", "private", "group"), v4FolderTabs(emptyList()).map { it.key })
        val server =
            listOf(
                ChatFolder(id = "f1", name = "Clientes", emoji = "⭐", includeTypes = ChatFolder.INCLUDE_CUSTOMER),
                ChatFolder(id = "f2", name = "Viejo", deletedAt = Instant.parse("2026-11-20T00:00:00Z")),
            )
        val tabs = v4FolderTabs(server)
        assertEquals(listOf("all", "unread", "private", "group", "folder:f1"), tabs.map { it.key })
        assertEquals("⭐ Clientes", tabs.last().serverLabel)
        assertNull(tabs.first().serverLabel)
    }

    @Test
    fun selectedFolder_fallsBackToAllWhenServerFolderDisappears() {
        val tabs = v4FolderTabs(listOf(ChatFolder(id = "f1", name = "A", includeTypes = ChatFolder.INCLUDE_GROUP)))
        assertEquals("folder:f1", v4SelectedFolder(tabs, "folder:f1").key)
        // 分组在其它设备上被删除后，本机回到“全部”。
        assertEquals("all", v4SelectedFolder(v4FolderTabs(emptyList()), "folder:f1").key)
        assertEquals("all", v4SelectedFolder(tabs, null).key)
    }

    @Test
    fun builtInFolders_filterByTypeAndUnread() {
        val chats =
            listOf(
                chat("p1"),
                chat("p2", unread = 2),
                chat("g1", type = ChatRoomType.Group),
                chat("g2", type = ChatRoomType.Group, marked = true),
                chat("s", type = ChatRoomType.Favorite),
            )
        val tabs = v4FolderTabs(emptyList()).associateBy { it.key }
        fun ids(key: String) = v4FilterChats(tabs.getValue(key), chats, emptySet()).map { it.roomId }
        assertEquals(listOf("p1", "p2", "g1", "g2", "s"), ids("all"))
        // 未读：有未读消息或手动标为未读。
        assertEquals(listOf("p2", "g2"), ids("unread"))
        assertEquals(listOf("p1", "p2"), ids("private"))
        assertEquals(listOf("g1", "g2"), ids("group"))
        // 角标 = 分组内有未读的会话个数；“未读”分组本身不显示角标。
        assertEquals(2, v4FolderBadgeCount(tabs.getValue("all"), chats, emptySet()))
        assertEquals(0, v4FolderBadgeCount(tabs.getValue("unread"), chats, emptySet()))
        assertEquals(1, v4FolderBadgeCount(tabs.getValue("private"), chats, emptySet()))
        assertEquals(1, v4FolderBadgeCount(tabs.getValue("group"), chats, emptySet()))
    }

    @Test
    fun serverFolder_matchesTypesRoomsAndExclusions() {
        val private = chat("p", friend = "u-p")
        val customer = chat("c", friend = "u-c")
        val group = chat("g", type = ChatRoomType.Group)
        val mutedGroup = chat("gm", type = ChatRoomType.Group, muted = true)
        val unreadGroup = chat("gu", type = ChatRoomType.Group, unread = 1)
        val customers = setOf("u-c")
        fun folder(include: Int = 0, exclude: Int = 0, rooms: Set<String> = emptySet(), excludeRooms: Set<String> = emptySet()) =
            ChatFolder(id = "f", name = "f", includeTypes = include, excludeFlags = exclude, includeRoomIds = rooms, excludeRoomIds = excludeRooms)

        // 类型任一命中。
        assertTrue(folder(include = ChatFolder.INCLUDE_PRIVATE).matches(private, customers))
        assertFalse(folder(include = ChatFolder.INCLUDE_PRIVATE).matches(group, customers))
        assertTrue(folder(include = ChatFolder.INCLUDE_PRIVATE or ChatFolder.INCLUDE_GROUP).matches(group, customers))
        // 客户 = 设了好友备注的私聊。
        assertTrue(folder(include = ChatFolder.INCLUDE_CUSTOMER).matches(customer, customers))
        assertFalse(folder(include = ChatFolder.INCLUDE_CUSTOMER).matches(private, customers))
        assertFalse(folder(include = ChatFolder.INCLUDE_CUSTOMER).matches(group, customers))
        // 未读、已静音类型。
        assertTrue(folder(include = ChatFolder.INCLUDE_UNREAD).matches(unreadGroup, customers))
        assertFalse(folder(include = ChatFolder.INCLUDE_UNREAD).matches(group, customers))
        assertTrue(folder(include = ChatFolder.INCLUDE_MUTED).matches(mutedGroup, customers))
        // 指定会话直接命中，即使类型不符。
        assertTrue(folder(include = ChatFolder.INCLUDE_PRIVATE, rooms = setOf("g")).matches(group, customers))
        // 排除优先：排除名单、已静音、已读。
        assertFalse(folder(include = ChatFolder.INCLUDE_GROUP, excludeRooms = setOf("g")).matches(group, customers))
        assertFalse(folder(include = ChatFolder.INCLUDE_GROUP, rooms = setOf("g"), excludeRooms = setOf("g")).matches(group, customers))
        assertFalse(folder(include = ChatFolder.INCLUDE_GROUP, exclude = ChatFolder.EXCLUDE_MUTED).matches(mutedGroup, customers))
        assertTrue(folder(include = ChatFolder.INCLUDE_GROUP, exclude = ChatFolder.EXCLUDE_MUTED).matches(group, customers))
        assertFalse(folder(include = ChatFolder.INCLUDE_GROUP, exclude = ChatFolder.EXCLUDE_READ).matches(group, customers))
        assertTrue(folder(include = ChatFolder.INCLUDE_GROUP, exclude = ChatFolder.EXCLUDE_READ).matches(unreadGroup, customers))
        // 没有任何包含条件的空分组不含会话。
        assertFalse(folder().matches(private, customers))
        // 只含未读的分组不显示角标。
        assertTrue(V4FolderTab("folder:f", folder = folder(include = ChatFolder.INCLUDE_GROUP, exclude = ChatFolder.EXCLUDE_READ)).unreadOnly)
        assertTrue(V4FolderTab("folder:f", folder = folder(include = ChatFolder.INCLUDE_UNREAD)).unreadOnly)
        assertFalse(V4FolderTab("folder:f", folder = folder(include = ChatFolder.INCLUDE_GROUP)).unreadOnly)
    }

    @Test
    fun customerUserIds_onlyNonBlankRemarks() {
        assertEquals(setOf("u-a"), v4CustomerUserIds(mapOf("u-a" to "Cliente", "u-b" to " ")))
    }

    @Test
    fun mergeChatFolders_fullReplacesIncrementalMergesByUpdatedAtAndDropsDeleted() {
        val t0 = Instant.parse("2026-11-20T10:00:00Z")
        val a = ChatFolder(id = "a", name = "A", position = 1, updatedAt = t0)
        val b = ChatFolder(id = "b", name = "B", position = 0, updatedAt = t0)
        // 全量：以服务端为准并按 position 排序。
        assertEquals(listOf("b", "a"), mergeChatFolders(listOf(ChatFolder(id = "x", name = "X")), listOf(a, b), full = true).map { it.id })
        // 增量：新版本覆盖、软删除移除、未变化的保留。
        val renamed = a.copy(name = "A2", updatedAt = t0.plusSeconds(5))
        val deleted = b.copy(deletedAt = t0.plusSeconds(6), updatedAt = t0.plusSeconds(6))
        val merged = mergeChatFolders(listOf(a, b), listOf(renamed, deleted), full = false)
        assertEquals(listOf("A2"), merged.map { it.name })
        // 比本地旧的版本不覆盖（冲突以最后写入为准）。
        val stale = a.copy(name = "viejo", updatedAt = t0.minusSeconds(60))
        assertEquals(listOf("A2"), mergeChatFolders(merged, listOf(stale), full = false).map { it.name })
        // 新增分组进入列表。
        val c = ChatFolder(id = "c", name = "C", position = 0, updatedAt = t0)
        assertEquals(listOf("c", "a"), mergeChatFolders(merged, listOf(c), full = false).map { it.id })
    }

    // ---------- 菜单 / 左滑 ----------

    @Test
    fun menuActions_followChatStateAndHideMarkUnreadOnV3Server() {
        val plain = chat("a")
        assertEquals(
            listOf(V4ChatMenuAction.Pin, V4ChatMenuAction.Mute, V4ChatMenuAction.MarkUnread, V4ChatMenuAction.Archive, V4ChatMenuAction.Delete),
            v4ChatMenuActions(plain, archived = false, markUnreadSupported = true),
        )
        // v3 服务端没有“标为未读”接口：入口隐藏，其余不变。
        assertEquals(
            listOf(V4ChatMenuAction.Pin, V4ChatMenuAction.Mute, V4ChatMenuAction.Archive, V4ChatMenuAction.Delete),
            v4ChatMenuActions(plain, archived = false, markUnreadSupported = false),
        )
        // 有未读或已手动标记：显示“标为已读”（v3 服务端同样可用）。
        listOf(chat("a", unread = 3), chat("a", marked = true)).forEach { unread ->
            listOf(true, false).forEach { supported ->
                assertTrue(V4ChatMenuAction.MarkRead in v4ChatMenuActions(unread, archived = false, markUnreadSupported = supported))
                assertFalse(V4ChatMenuAction.MarkUnread in v4ChatMenuActions(unread, archived = false, markUnreadSupported = supported))
            }
        }
        // 置顶 / 静音为开关文案；群聊删除为“删除并退出”。
        val group = chat("g", type = ChatRoomType.Group, pinned = true, muted = true)
        assertEquals(
            listOf(V4ChatMenuAction.Unpin, V4ChatMenuAction.Unmute, V4ChatMenuAction.MarkUnread, V4ChatMenuAction.Archive, V4ChatMenuAction.DeleteAndLeave),
            v4ChatMenuActions(group, archived = false, markUnreadSupported = true),
        )
        // 收藏夹：不能静音、归档、删除。
        assertEquals(
            listOf(V4ChatMenuAction.Pin, V4ChatMenuAction.MarkUnread),
            v4ChatMenuActions(chat("s", type = ChatRoomType.Favorite), archived = false, markUnreadSupported = true),
        )
        // 已归档列表。
        // 011 T052：归档菜单也有“标为已读 / 未读”（原型 chatlist.js 归档菜单）。
        assertEquals(
            listOf(V4ChatMenuAction.Unarchive, V4ChatMenuAction.MarkUnread, V4ChatMenuAction.Delete),
            v4ChatMenuActions(group, archived = true, markUnreadSupported = true),
        )
        assertEquals(listOf(V4ChatMenuAction.Unarchive, V4ChatMenuAction.Delete), v4ChatMenuActions(group, archived = true, markUnreadSupported = false))
        assertEquals(
            listOf(V4ChatMenuAction.Unarchive, V4ChatMenuAction.MarkRead, V4ChatMenuAction.Delete),
            v4ChatMenuActions(chat("u", unread = 2), archived = true, markUnreadSupported = true),
        )
        assertTrue(V4ChatMenuAction.Delete.danger && V4ChatMenuAction.DeleteAndLeave.danger)
        assertEquals(V4ChatMenuAction.entries.size, V4ChatMenuAction.entries.map { it.testTag }.toSet().size)
    }

    @Test
    fun unreadMark_countsManualMark() {
        assertTrue(chat("a", unread = 1).hasUnreadMark)
        assertTrue(chat("a", marked = true).hasUnreadMark)
        assertFalse(chat("a").hasUnreadMark)
    }

    // ---------- 空 / 加载 / 错误态 ----------

    @Test
    fun listBody_loadingErrorEmptyFolderEmptyAndList() {
        assertEquals(V4ChatListBody.Loading, v4ChatListBody(totalChats = 0, visibleChats = 0, initialLoadDone = false, hasError = false))
        assertEquals(V4ChatListBody.Error, v4ChatListBody(totalChats = 0, visibleChats = 0, initialLoadDone = true, hasError = true))
        assertEquals(V4ChatListBody.Empty, v4ChatListBody(totalChats = 0, visibleChats = 0, initialLoadDone = true, hasError = false))
        assertEquals(V4ChatListBody.FolderEmpty, v4ChatListBody(totalChats = 3, visibleChats = 0, initialLoadDone = true, hasError = false))
        assertEquals(V4ChatListBody.List, v4ChatListBody(totalChats = 3, visibleChats = 2, initialLoadDone = true, hasError = false))
        // 有缓存会话时加载失败不挡列表（错误走轻提示）。
        assertEquals(V4ChatListBody.List, v4ChatListBody(totalChats = 3, visibleChats = 3, initialLoadDone = true, hasError = true))
        // 本地已有缓存时不显示加载态。
        assertEquals(V4ChatListBody.List, v4ChatListBody(totalChats = 1, visibleChats = 1, initialLoadDone = false, hasError = false))
    }

    // ---------- 新建聊天 ----------

    @Test
    fun newChatSections_searchByRemarkNameOrAccount_groupedByFoldedInitial() {
        val contacts =
            listOf(
                Contact(userId = "1", accountName = "5215512345678", displayName = "Óscar"),
                Contact(userId = "2", accountName = "ana.g", displayName = "Ana García", remark = "Cliente VIP"),
                Contact(userId = "3", accountName = "beto", displayName = "beto"),
                Contact(userId = "4", accountName = "x9", displayName = "张三"),
                Contact(userId = "5", accountName = "x10", displayName = "Álvaro"),
            )
        val all = v4NewChatSections(contacts, "")
        // 备注优先参与排序与分段；重音字母折叠；非字母归 #，排最后。
        assertEquals(listOf("A", "B", "C", "O", "#"), all.map { it.letter })
        assertEquals(listOf("Álvaro"), all[0].contacts.map { it.displayName })
        assertEquals(listOf("Ana García"), all[2].contacts.map { it.displayName })
        assertEquals("Cliente VIP", all[2].contacts.single().v4PrimaryName)
        // 按备注、昵称、账号搜索；忽略重音与大小写。
        assertEquals(listOf("2"), v4NewChatSections(contacts, "vip").flatMap { it.contacts }.map { it.userId })
        assertEquals(listOf("2"), v4NewChatSections(contacts, "garcia").flatMap { it.contacts }.map { it.userId })
        assertEquals(listOf("1"), v4NewChatSections(contacts, "oscar").flatMap { it.contacts }.map { it.userId })
        assertEquals(listOf("1"), v4NewChatSections(contacts, " 5512 ").flatMap { it.contacts }.map { it.userId })
        assertTrue(v4NewChatSections(contacts, "zzz").isEmpty())
        assertTrue(v4NewChatSections(emptyList(), "").isEmpty())
        assertEquals("jose", v4SearchFold("José"))
    }
}
