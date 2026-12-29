package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.data.chat.BackendChatFolder
import com.redcode.im.androidapp.data.chat.BackendChatFoldersResponse
import com.redcode.im.androidapp.data.chat.BackendChatSummary
import com.redcode.im.androidapp.data.chat.ChatAPIEndpoint
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.isMissingRoute
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.feature.chat.ChatListViewModel
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.NetworkFailure
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/**
 * v4 会话列表在 ViewModel 与数据层 DTO 上的行为：标未读 / 已读 / 全部已读、v3 服务端降级、归档与删除、
 * 分组读取、首次加载状态，以及接口字段的宽松解码。
 */
@OptIn(ExperimentalCoroutinesApi::class)
class V4ChatListViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val json = Json { ignoreUnknownKeys = true }

    /** 可配置的会话仓库：记录调用，并按需模拟 v3 服务端（没有 v4 接口）。 */
    private class FakeChats(
        initial: List<ChatSummary>,
        private val v4Server: Boolean = true,
        private val refreshFailure: Throwable? = null,
    ) : ChatRepository {
        val summaries = MutableStateFlow(initial)
        val archived = MutableStateFlow<List<ChatSummary>>(emptyList())
        val folderState = MutableStateFlow<List<ChatFolder>>(emptyList())
        val supported = MutableStateFlow<Boolean?>(null)
        val calls = mutableListOf<String>()
        var folderRefreshes = 0
        var refreshes = 0

        override val chats: Flow<List<ChatSummary>> = summaries
        override val archivedChats: Flow<List<ChatSummary>> = archived
        override val chatFolders: Flow<List<ChatFolder>> = folderState
        override val chatV4ApiSupported: Flow<Boolean?> = supported

        override fun messages(roomId: String): Flow<List<ChatMessage>> = flowOf(emptyList())

        override suspend fun refreshChats() {
            refreshes++
            refreshFailure?.let { throw it }
        }

        override suspend fun refreshChatFolders() {
            folderRefreshes++
            supported.value = v4Server
        }

        override suspend fun sendText(roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?): ChatMessage =
            error("unused")

        override suspend fun markRead(roomId: String) {
            calls += "read:$roomId"
            summaries.update { list -> list.map { if (it.roomId == roomId) it.copy(unreadCount = 0, markedUnread = false) else it } }
        }

        override suspend fun setChatPinned(roomId: String, pinned: Boolean) {
            calls += "pin:$roomId:$pinned"
            summaries.update { list -> list.map { if (it.roomId == roomId) it.copy(isPinned = pinned) else it } }
        }

        override suspend fun setChatMuted(roomId: String, muted: Boolean) {
            calls += "mute:$roomId:$muted"
        }

        override suspend fun setChatMarkedUnread(roomId: String, marked: Boolean) {
            if (!v4Server) {
                supported.value = false
                throw NetworkFailure(statusCode = 403, message = "HTTP 403")
            }
            calls += "marked:$roomId:$marked"
            summaries.update { list -> list.map { if (it.roomId == roomId) it.copy(markedUnread = marked) else it } }
        }

        override suspend fun markAllChatsRead() {
            calls += "read-all"
            summaries.update { list -> list.map { it.copy(unreadCount = 0, markedUnread = false) } }
        }

        override suspend fun setChatArchived(roomId: String, archived: Boolean) {
            calls += "archive:$roomId:$archived"
            if (archived) {
                val chat = summaries.value.first { it.roomId == roomId }
                summaries.update { list -> list.filterNot { it.roomId == roomId } }
                this.archived.update { listOf(chat) + it }
            } else {
                val chat = this.archived.value.first { it.roomId == roomId }
                this.archived.update { list -> list.filterNot { it.roomId == roomId } }
                summaries.update { it + chat }
            }
        }

        override suspend fun deleteChat(roomId: String) {
            calls += "delete:$roomId"
            summaries.update { list -> list.filterNot { it.roomId == roomId } }
            archived.update { list -> list.filterNot { it.roomId == roomId } }
        }

        /** 019：删除聊天带方式；[deleteFailure] 模拟服务端拒绝（如群主不能退群）。 */
        var deleteFailure: Throwable? = null

        override suspend fun deleteChat(roomId: String, mode: com.redcode.im.androidapp.data.chat.DeleteChatMode) {
            deleteFailure?.let { throw it }
            calls += "delete:$roomId:${mode.name}"
            summaries.update { list -> list.filterNot { it.roomId == roomId } }
            archived.update { list -> list.filterNot { it.roomId == roomId } }
        }
    }

    private class FakeRooms(private val leaveFailure: Throwable? = null) : RoomRepository {
        val left = mutableListOf<String>()
        override val rooms: Flow<List<RoomInfo>> = flowOf(emptyList())

        override suspend fun createGroup(name: String, description: String?, memberIds: List<String>): RoomInfo = error("unused")

        override suspend fun getRoom(roomId: String): RoomInfo? = null

        override suspend fun updateRoom(roomId: String, name: String?, description: String?): RoomInfo = error("unused")

        override suspend fun dissolveRoom(roomId: String) = Unit

        override suspend fun leaveRoom(roomId: String) {
            leaveFailure?.let { throw it }
            left += roomId
        }
    }

    private fun chat(id: String, type: ChatRoomType = ChatRoomType.Direct, unread: Int = 0, marked: Boolean = false) =
        ChatSummary(roomId = id, title = id, roomType = type, lastMessagePreview = "hola", unreadCount = unread, markedUnread = marked, updatedAt = Instant.EPOCH.plusSeconds(60))

    private fun TestScope.viewModel(chats: FakeChats, rooms: FakeRooms = FakeRooms()): ChatListViewModel {
        val viewModel = ChatListViewModel(chats, rooms)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiChats.collect {} }
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.chats.collect {} }
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.folders.collect {} }
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.archivedChats.collect {} }
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.markUnreadSupported.collect {} }
        return viewModel
    }

    @Test
    fun markUnreadAndRead_updateListImmediatelyAndNotify() = runTest {
        val chats = FakeChats(listOf(chat("a"), chat("b", unread = 2)))
        val viewModel = viewModel(chats)
        advanceUntilIdle()
        assertTrue(viewModel.initialLoadDone.value)
        assertTrue(viewModel.markUnreadSupported.value)

        viewModel.markChatUnread(viewModel.uiChats.value.first { it.roomId == "a" })
        advanceUntilIdle()
        assertEquals(listOf("marked:a:true"), chats.calls)
        // 操作结果不等 3 秒安静窗口，立即出现在列表里。
        assertTrue(viewModel.uiChats.value.first { it.roomId == "a" }.markedUnread)
        assertEquals(R.string.v4_chat_toast_marked_unread, viewModel.notice.value?.messageRes)
        viewModel.consumeNotice()
        assertNull(viewModel.notice.value)

        viewModel.markChatRead(viewModel.uiChats.value.first { it.roomId == "a" })
        advanceUntilIdle()
        assertEquals("read:a", chats.calls.last())
        assertFalse(viewModel.uiChats.value.first { it.roomId == "a" }.markedUnread)
        assertEquals(R.string.v4_chat_toast_marked_read, viewModel.notice.value?.messageRes)
    }

    @Test
    fun v3Server_markUnreadIsHiddenAfterProbe_andAFailedCallOnlyShowsAHint() = runTest {
        val chats = FakeChats(listOf(chat("a")), v4Server = false)
        val viewModel = viewModel(chats)
        advanceUntilIdle()
        // 进入列表时探测一次分组接口：v3 服务端 → 隐藏“标为未读”，分组只剩内置四项。
        assertEquals(1, chats.folderRefreshes)
        assertFalse(viewModel.markUnreadSupported.value)
        assertTrue(viewModel.folders.value.isEmpty())
        assertEquals(listOf("all", "unread", "private", "group"), v4FolderTabs(viewModel.folders.value).map { it.key })

        // 即使入口还没来得及隐藏就被点到：只提示“服务器暂不支持”，不报错、不崩溃。
        viewModel.markChatUnread(chat("a"))
        advanceUntilIdle()
        assertEquals(R.string.v4_chat_server_unsupported, viewModel.notice.value?.messageRes)
        assertNull(viewModel.errorMessage.value)
        assertFalse(viewModel.uiChats.value.single().markedUnread)
        assertTrue(NetworkFailure(statusCode = 404, message = "x").isMissingRoute())
        assertTrue(NetworkFailure(statusCode = 405, message = "x").isMissingRoute())
        // v3 服务端对未匹配路径返回空响应体的 403（落到后台管理路由）；带业务码的 403 才是真正的拒绝。
        assertTrue(NetworkFailure(statusCode = 403, message = "HTTP 403").isMissingRoute())
        assertFalse(NetworkFailure(statusCode = 403, message = "x", code = 40301).isMissingRoute())
        assertFalse(NetworkFailure(statusCode = 500, message = "x").isMissingRoute())
        assertFalse(NetworkFailure(message = "offline").isMissingRoute())
    }

    @Test
    fun readAll_clearsCountsAndMarks() = runTest {
        val chats = FakeChats(listOf(chat("a", unread = 3), chat("b", marked = true), chat("c")))
        val viewModel = viewModel(chats)
        advanceUntilIdle()
        viewModel.markAllRead()
        advanceUntilIdle()
        assertEquals(listOf("read-all"), chats.calls)
        assertTrue(viewModel.uiChats.value.none { it.unreadCount > 0 || it.markedUnread })
        assertEquals(R.string.v4_chat_toast_all_read, viewModel.notice.value?.messageRes)

        // 编辑模式下选中的会话逐个标为已读。
        viewModel.markChatsRead(listOf(chat("a"), chat("c")))
        advanceUntilIdle()
        assertEquals(listOf("read-all", "read:a", "read:c"), chats.calls)
    }

    @Test
    fun pinMuteArchiveUnarchive_reportThroughNotices() = runTest {
        val chats = FakeChats(listOf(chat("a"), chat("b")))
        val viewModel = viewModel(chats)
        advanceUntilIdle()

        viewModel.setPinnedWithNotice(chat("a"), pinned = true)
        advanceUntilIdle()
        assertEquals(R.string.v4_chat_toast_pinned, viewModel.notice.value?.messageRes)
        viewModel.setMutedWithNotice(chat("a"), muted = true)
        advanceUntilIdle()
        assertEquals(R.string.v4_chat_toast_muted, viewModel.notice.value?.messageRes)
        viewModel.setMutedWithNotice(chat("a"), muted = false)
        advanceUntilIdle()
        assertEquals(R.string.v4_chat_toast_unmuted, viewModel.notice.value?.messageRes)
        viewModel.setPinnedWithNotice(chat("a"), pinned = false)
        advanceUntilIdle()
        assertEquals(R.string.v4_chat_toast_unpinned, viewModel.notice.value?.messageRes)

        viewModel.archiveChats(listOf(chat("a")))
        advanceUntilIdle()
        assertEquals(listOf("b"), viewModel.uiChats.value.map { it.roomId })
        assertEquals(listOf("a"), viewModel.archivedChats.value.map { it.roomId })
        assertEquals(R.string.v4_chat_toast_archived, viewModel.notice.value?.messageRes)

        viewModel.unarchiveChat(viewModel.archivedChats.value.single())
        advanceUntilIdle()
        assertTrue(viewModel.archivedChats.value.isEmpty())
        assertEquals(setOf("a", "b"), viewModel.uiChats.value.map { it.roomId }.toSet())
        assertEquals(R.string.v4_chat_toast_unarchived, viewModel.notice.value?.messageRes)
    }

    @Test
    fun delete_privateChatOnlyMeOrForBoth_groupLeaveAndDelete() = runTest {
        val chats = FakeChats(listOf(chat("p"), chat("p2"), chat("g", type = ChatRoomType.Group)))
        val rooms = FakeRooms()
        val viewModel = viewModel(chats, rooms)
        advanceUntilIdle()

        // 019：私聊只删自己这边。
        viewModel.deleteChats(listOf(chat("p")), leaveGroups = true)
        advanceUntilIdle()
        assertEquals(listOf("delete:p:OnlyMe"), chats.calls)
        assertTrue(rooms.left.isEmpty())
        assertEquals(R.string.v4_chat_toast_deleted, viewModel.notice.value?.messageRes)

        // 私聊勾选“同时为对方删除”。
        viewModel.deleteChats(listOf(chat("p2")), leaveGroups = true, forPeer = true)
        advanceUntilIdle()
        assertEquals("delete:p2:ForBoth", chats.calls.last())

        // 群聊：退出并删除（服务端同一接口退群）。
        viewModel.deleteChats(listOf(chat("g", type = ChatRoomType.Group)), leaveGroups = true)
        advanceUntilIdle()
        assertEquals("delete:g:LeaveGroup", chats.calls.last())
        assertTrue(rooms.left.isEmpty())

        // 已归档列表里的群：只删自己这边，不退群。
        viewModel.deleteChats(listOf(chat("g2", type = ChatRoomType.Group)), leaveGroups = false)
        advanceUntilIdle()
        assertEquals("delete:g2:OnlyMe", chats.calls.last())
        assertTrue(rooms.left.isEmpty())
    }

    @Test
    fun deleteAndLeave_relayOnlyFallsBackToLeaveRoom() = runTest {
        val chats = FakeChats(listOf(chat("g", type = ChatRoomType.Group)))
        chats.deleteFailure = com.redcode.im.androidapp.network.NetworkFailure(statusCode = 409, message = "relay", code = 40902)
        val rooms = FakeRooms()
        val viewModel = viewModel(chats, rooms)
        advanceUntilIdle()
        val refreshesBefore = chats.refreshes
        viewModel.deleteChats(listOf(chat("g", type = ChatRoomType.Group)), leaveGroups = true)
        advanceUntilIdle()
        assertEquals(listOf("g"), rooms.left)
        assertEquals(refreshesBefore + 1, chats.refreshes)
        assertEquals(R.string.v4_chat_toast_deleted, viewModel.notice.value?.messageRes)
    }

    @Test
    fun deleteFailure_isReportedAsErrorNotCrash() = runTest {
        val chats = FakeChats(listOf(chat("g", type = ChatRoomType.Group)))
        chats.deleteFailure = com.redcode.im.androidapp.network.NetworkFailure(statusCode = 403, message = "群主不能退群，请先转让群主身份", code = 40301)
        val viewModel = viewModel(chats, FakeRooms())
        advanceUntilIdle()
        viewModel.deleteChats(listOf(chat("g", type = ChatRoomType.Group)), leaveGroups = true)
        advanceUntilIdle()
        assertNotNull(viewModel.errorMessage.value)
        assertNull(viewModel.notice.value)
        assertEquals(listOf("g"), viewModel.uiChats.value.map { it.roomId })
    }

    @Test
    fun initialLoad_failureEndsLoadingAndRetryRecovers() = runTest {
        val failing = FakeChats(emptyList(), refreshFailure = java.io.IOException("sin red"))
        val viewModel = viewModel(failing)
        advanceUntilIdle()
        // 首次加载失败：结束加载态并给出错误（没有会话时界面显示整页错误态）。
        assertTrue(viewModel.initialLoadDone.value)
        assertNotNull(viewModel.errorMessage.value)
        assertEquals(V4ChatListBody.Error, v4ChatListBody(0, 0, viewModel.initialLoadDone.value, viewModel.errorMessage.value != null))

        val refreshes = failing.refreshes
        val folderRefreshes = failing.folderRefreshes
        viewModel.retryLoad()
        advanceUntilIdle()
        assertEquals(refreshes + 1, failing.refreshes)
        assertEquals(folderRefreshes + 1, failing.folderRefreshes)
    }

    @Test
    fun folders_areExposedFromRepository() = runTest {
        val chats = FakeChats(listOf(chat("a")))
        val viewModel = viewModel(chats)
        advanceUntilIdle()
        chats.folderState.value = listOf(ChatFolder(id = "f1", name = "VIP", includeTypes = ChatFolder.INCLUDE_CUSTOMER))
        advanceUntilIdle()
        assertEquals(listOf("f1"), viewModel.folders.value.map { it.id })
        assertEquals("folder:f1", v4FolderTabs(viewModel.folders.value).last().key)
    }

    // ---------- 接口字段 ----------

    @Test
    fun chatSummaryDto_readsMarkedUnreadAndLastMessageFields_v3PayloadStillDecodes() {
        val v4 =
            json.decodeFromString<BackendChatSummary>(
                """{"room_id":"r1","name":"Ventas","room_type":"group","unread_count":0,"marked_unread":true,
                   "last_message":{"id":"0f8fad5b-d9cb-469f-a165-70867728950e","content":"[图片]","message_type":"image",
                   "created_at":"2026-11-20T10:00:00Z","sender_id":"u-1","sender_username":"5215500000000","sender_nickname":"Laura"}}""",
            ).toDomain()
        assertTrue(v4.markedUnread)
        assertEquals("0f8fad5b-d9cb-469f-a165-70867728950e", v4.lastMessageId)
        assertEquals("u-1", v4.lastMessageSenderId)
        assertEquals("Laura", v4.lastMessageSenderName)
        assertEquals("image", v4.lastMessageType)
        // v3 服务端没有 marked_unread，也可能没有最后一条消息：按默认值处理。
        val v3 = json.decodeFromString<BackendChatSummary>("""{"room_id":"r2","name":"Ana","room_type":"direct","unread_count":2}""").toDomain()
        assertFalse(v3.markedUnread)
        assertNull(v3.lastMessageId)
        assertNull(v3.lastMessageSenderName)
        assertNull(v3.lastMessageType)
    }

    @Test
    fun chatFolderDto_decodesLenientlyAndEndpointsMatchContract() {
        val response =
            json.decodeFromString<BackendChatFoldersResponse>(
                """{"folders":[
                     {"id":"f1","name":" Clientes ","emoji":"⭐","include_types":9,"include_room_ids":["r1","r1"],"exclude_flags":1,
                      "exclude_room_ids":["r9"],"position":2,"created_at":"2026-11-20T08:00:00.000000Z","updated_at":"2026-11-20T09:00:00.123456Z","deleted_at":null,"future_field":1},
                     {"id":"f2","deleted_at":"2026-11-20T09:30:00Z"}
                   ],"server_time":"2026-11-20T10:00:00.000001Z","max_folders":20}""",
            )
        assertEquals("2026-11-20T10:00:00.000001Z", response.serverTime)
        val first = response.folders[0].toDomain()
        assertEquals("Clientes", first.name)
        assertEquals("⭐", first.emoji)
        assertEquals(ChatFolder.INCLUDE_PRIVATE or ChatFolder.INCLUDE_CUSTOMER, first.includeTypes)
        assertEquals(setOf("r1"), first.includeRoomIds)
        assertEquals(ChatFolder.EXCLUDE_MUTED, first.excludeFlags)
        assertEquals(setOf("r9"), first.excludeRoomIds)
        assertEquals(2, first.position)
        assertEquals(Instant.parse("2026-11-20T09:00:00.123456Z"), first.updatedAt)
        assertFalse(first.isDeleted)
        // 只有 id 和删除时间的精简对象也能解码（增量里的软删除项）。
        val deleted = response.folders[1].toDomain()
        assertTrue(deleted.isDeleted)
        assertEquals("", deleted.name)
        // 空响应。
        assertTrue(json.decodeFromString<BackendChatFoldersResponse>("{}").folders.isEmpty())
        assertEquals(BackendChatFolder(id = "x").toDomain().includeRoomIds, emptySet<String>())

        // 路由不带 /api 前缀；since 需 URL 编码（`+08:00` 不能被还原成空格）。
        assertEquals("/chat-folders", ChatAPIEndpoint.chatFolders().path)
        assertEquals(HTTPMethod.GET, ChatAPIEndpoint.chatFolders().method)
        assertEquals("/chat-folders?since=2026-11-20T10%3A00%3A00%2B08%3A00", ChatAPIEndpoint.chatFolders("2026-11-20T10:00:00+08:00").path)
        assertEquals(HTTPMethod.PUT, ChatAPIEndpoint.markedUnread("r1", marked = true).method)
        assertEquals(HTTPMethod.DELETE, ChatAPIEndpoint.markedUnread("r1", marked = false).method)
        assertEquals("/rooms/r1/marked-unread", ChatAPIEndpoint.markedUnread("r1", marked = true).path)
        assertEquals(HTTPMethod.POST, ChatAPIEndpoint.readAllRooms.method)
        assertEquals("/rooms/read-all", ChatAPIEndpoint.readAllRooms.path)
    }
}
