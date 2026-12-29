package com.redcode.im.androidapp

import android.content.ContentUris
import android.os.Build
import android.provider.MediaStore
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertTextEquals
import androidx.compose.ui.test.hasAnyAncestor
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performTextReplacement
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.swipeDown
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.chat.PeerEventsResponse
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.entitlements.AccountEntitlements
import com.redcode.im.androidapp.data.entitlements.Entitlements
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.feature.chat.ChatDetailAction
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.ChatListScreen
import com.redcode.im.androidapp.feature.chat.ChatListViewModel
import com.redcode.im.androidapp.feature.chat.GlobalSearchScreen
import com.redcode.im.androidapp.feature.chat.GlobalSearchViewModel
import com.redcode.im.androidapp.feature.chat.v4.GlobalSearchLocalData
import com.redcode.im.androidapp.feature.chat.v4.V4ConnectionBanner
import com.redcode.im.androidapp.feature.chat.v4.rememberV4ConnectionBanner
import com.redcode.im.androidapp.feature.discover.UserQrCodeScreen
import com.redcode.im.androidapp.feature.rooms.GroupLandingPage
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.feature.rooms.v4.V4GroupsChatBridge
import com.redcode.im.androidapp.realtime.WebSocketConnectionStatus
import java.time.Instant
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/**
 * 011 T046 / T047 / T049（Android）真实交互用例：在设备上走 Compose 命中与手势路径（L2）。
 * 只用内存仓库，不登录、不改服务端数据；断网用飞行模式，用例结束恢复。
 */
class MobileGapsT046T049UiTest {
    @get:Rule
    val composeRule = createComposeRule()

    private fun waitTag(tag: String, timeout: Long = 8_000) =
        composeRule.waitUntil(timeout) { composeRule.onAllNodes(hasTestTag(tag), useUnmergedTree = true).fetchSemanticsNodes().isNotEmpty() }

    private fun waitNoTag(tag: String, timeout: Long = 8_000) =
        composeRule.waitUntil(timeout) { composeRule.onAllNodes(hasTestTag(tag), useUnmergedTree = true).fetchSemanticsNodes().isEmpty() }

    private fun shell(command: String): String {
        val fd = InstrumentationRegistry.getInstrumentation().uiAutomation.executeShellCommand(command)
        return android.os.ParcelFileDescriptor.AutoCloseInputStream(fd).bufferedReader().use { it.readText() }.trim()
    }

    // region T046 连接状态

    @Test
    fun realNetworkLossShowsWaitingForNetworkImmediatelyInChatHeader() {
        // 真实网络监听：飞行模式开启后会话顶栏立即“等待网络…”，关闭后消失（3 秒宽限的计时由 JVM 单测覆盖）。
        val status = MutableStateFlow(WebSocketConnectionStatus.Authenticated)
        val repository = TimelineRepository(count = 3)
        val viewModel = ChatDetailViewModel(chatRepository = repository, roomId = ROOM, currentUserId = "me", currentUserName = "Me")
        composeRule.setContent {
            RedCodeThemeForTest {
                ChatDetailScreen(summary = groupSummary(), viewModel = viewModel, onBack = {}, connectionBanner = rememberV4ConnectionBanner(status))
            }
        }
        composeRule.waitUntil(8_000) { composeRule.onAllNodes(hasText("msg-2")).fetchSemanticsNodes().isNotEmpty() }
        assertTrue(composeRule.onAllNodes(hasTestTag("connection-status"), useUnmergedTree = true).fetchSemanticsNodes().isEmpty())
        // 关闭 Wi‑Fi 与移动数据（不用飞行模式：本机飞行模式下 Wi‑Fi 会自动重连），结束按原状态恢复。
        val wifiBefore = shell("settings get global wifi_on")
        val dataBefore = shell("settings get global mobile_data")
        try {
            shell("svc wifi disable")
            shell("svc data disable")
            composeRule.waitUntil(10_000) { composeRule.onAllNodes(hasText("等待网络…"), useUnmergedTree = true).fetchSemanticsNodes().isNotEmpty() }
            captureUiAlignmentEvidence("t046-chat-header-offline")
        } finally {
            if (wifiBefore != "0") shell("svc wifi enable")
            if (dataBefore != "0") shell("svc data enable")
        }
        composeRule.waitUntil(20_000) { composeRule.onAllNodes(hasText("等待网络…"), useUnmergedTree = true).fetchSemanticsNodes().isEmpty() }
    }

    @Test
    fun chatHeaderReplacesSubtitleWithConnectionStatus() {
        val banner = mutableStateOf(V4ConnectionBanner.WaitingForNetwork)
        val repository = TimelineRepository(count = 3)
        val viewModel = ChatDetailViewModel(chatRepository = repository, roomId = ROOM, currentUserId = "me", currentUserName = "Me")
        composeRule.setContent {
            RedCodeThemeForTest {
                val current by banner
                ChatDetailScreen(summary = groupSummary(), viewModel = viewModel, onBack = {}, connectionBanner = current)
            }
        }
        waitTag("connection-status")
        composeRule.onNodeWithText("等待网络…").assertIsDisplayed()
        captureUiAlignmentEvidence("t046-chat-header-waiting-network")
        composeRule.runOnIdle { banner.value = V4ConnectionBanner.Connecting }
        composeRule.onNodeWithText("连接中…").assertIsDisplayed()
        composeRule.runOnIdle { banner.value = V4ConnectionBanner.Hidden }
        waitNoTag("connection-status")
    }

    // endregion

    // region T046 回到底部

    @Test
    fun scrollDownButtonAppearsWhenAwayFromBottomAndCountsNewMessages() {
        val repository = TimelineRepository(count = 60)
        val viewModel = ChatDetailViewModel(chatRepository = repository, roomId = ROOM, currentUserId = "me", currentUserName = "Me")
        composeRule.setContent {
            RedCodeThemeForTest {
                ChatDetailScreen(summary = groupSummary(), viewModel = viewModel, onBack = {})
            }
        }
        composeRule.waitUntil(8_000) { composeRule.onAllNodes(hasText("msg-59")).fetchSemanticsNodes().isNotEmpty() }
        waitNoTag("initial-message-loading")
        // 在底部时不显示。
        composeRule.onAllNodes(hasTestTag("back-to-latest-messages")).fetchSemanticsNodes().let { assertTrue(it.isEmpty()) }
        // 手指下滑（内容上翻）离开底部 → 按钮常驻。
        composeRule.onNodeWithTag("message-timeline").performTouchInput { swipeDown(startY = centerY - 300f, endY = centerY + 500f, durationMillis = 300) }
        captureUiAlignmentEvidence("t046-debug-after-swipe")
        waitTag("back-to-latest-messages")
        // 离开期间对方发来 2 条、自己发 1 条 → 角标 2。
        repository.append(message("new-1", "peer", 100_000), message("new-mine", "me", 100_001), message("new-2", "peer", 100_002))
        waitTag("back-to-latest-count")
        composeRule.onNodeWithTag("back-to-latest-count", useUnmergedTree = true).assertIsDisplayed()
        composeRule.onNode(hasText("2") and hasTestTagAncestor("back-to-latest-count"), useUnmergedTree = true).assertIsDisplayed()
        captureUiAlignmentEvidence("t046-scroll-down-badge")
        // 点按钮回到底部 → 按钮消失、计数清零。
        composeRule.onNodeWithTag("back-to-latest-messages").performClick()
        waitNoTag("back-to-latest-messages")
        // 远端新消息按批（约 800ms）渲染进时间线后，底部是最新一条。
        composeRule.waitUntil(5_000) { composeRule.onAllNodes(hasText("new-2")).fetchSemanticsNodes().isNotEmpty() }
        composeRule.onNodeWithText("new-2").assertIsDisplayed()
        captureUiAlignmentEvidence("t046-scroll-down-after-click")
    }

    // endregion

    // region T047 全局搜索

    @Test
    fun globalSearchSegmentsSearchAsYouTypeAndOpenPerson() {
        val now = Instant.parse("2026-12-01T08:00:00Z")
        val local =
            GlobalSearchLocalData(
                currentUserId = "me",
                chats = listOf(ChatSummary(roomId = "d1", title = "Ana López", roomType = ChatRoomType.Direct, lastMessagePreview = "hola", friendUserId = "u-ana", updatedAt = now)),
                friends = listOf(Contact(userId = "u-ana", accountName = "ana2026", displayName = "Ana López", nickname = "Ana")),
                groupMembers = mapOf("g1" to listOf(RoomMember(userId = "u-anabel", username = "secret", nickname = "Anabel"))),
            )
        var userQuery: String? = null
        val viewModel =
            GlobalSearchViewModel(
                chatRepository = InMemoryChatRepository(),
                searchUsers = { q -> userQuery = q; listOf(Contact(userId = "u-new", accountName = "ana_new", displayName = "Ana Nueva")) },
                localData = { local },
            )
        var openedPerson: Contact? = null
        var openedChat: ChatSummary? = null
        composeRule.setContent {
            RedCodeThemeForTest {
                GlobalSearchScreen(
                    viewModel = viewModel,
                    chats = local.chats,
                    onBack = {},
                    onOpenChat = { _, _ -> },
                    onOpenConversation = { openedChat = it },
                    onOpenPerson = { openedPerson = it },
                )
            }
        }
        composeRule.onNodeWithTag("global-search-idle").assertIsDisplayed()
        composeRule.onNode(hasSetTextAction() and hasAnyAncestor(hasTestTag("global-search-input")), useUnmergedTree = true).performTextInput("@ana")
        // 本机“聊天”段即时出现；@用户名在防抖后出现。
        waitTag("global-search-segments")
        composeRule.onNodeWithText("联系人").performClick()
        waitTag("global-search-people")
        composeRule.onNodeWithTag("global-search-person-friend-u-ana").assertIsDisplayed()
        composeRule.onNodeWithTag("global-search-person-groupmember-u-anabel").assertIsDisplayed()
        waitTag("global-search-usernames")
        assertEquals("ana", userQuery)
        composeRule.onNodeWithTag("global-search-person-username-u-new").assertIsDisplayed()
        captureUiAlignmentEvidence("t047-search-contacts")
        composeRule.onNodeWithTag("global-search-person-username-u-new").performClick()
        composeRule.runOnIdle { assertEquals("u-new", openedPerson?.userId) }
        composeRule.onNode(hasSetTextAction() and hasAnyAncestor(hasTestTag("global-search-input")), useUnmergedTree = true).performTextReplacement("lopez")
        waitTag("global-search-chat-d1")
        captureUiAlignmentEvidence("t047-search-chats")
        composeRule.onNodeWithTag("global-search-chat-d1").performClick()
        composeRule.runOnIdle { assertEquals("d1", openedChat?.roomId) }
    }

    // endregion

    // region T049

    @Test
    fun peerRemovedYouShowsBannerLocksComposerAndOffersDeleteChat() {
        val previous = AccountEntitlements.current
        AccountEntitlements.update(Entitlements(peerHistoryView = true))
        try {
            val repository = TimelineRepository(count = 3, peerEvents = PeerEventsResponse(roomId = ROOM, removedByPeer = true))
            val viewModel = ChatDetailViewModel(chatRepository = repository, roomId = ROOM, currentUserId = "me", currentUserName = "Me")
            var deleted = false
            composeRule.setContent {
                RedCodeThemeForTest {
                    ChatDetailScreen(
                        summary = ChatSummary(roomId = ROOM, title = "Ana", roomType = ChatRoomType.Direct, lastMessagePreview = "", friendUserId = "u-ana"),
                        viewModel = viewModel,
                        onBack = {},
                        onDeleteChat = { deleted = true },
                    )
                }
            }
            waitTag("peer-removed-banner")
            composeRule.onNodeWithText("对方已删除你", substring = true).assertIsDisplayed()
            composeRule.onAllNodes(hasTestTag("message-input")).fetchSemanticsNodes().let { assertTrue("输入框应禁用", it.isEmpty()) }
            captureUiAlignmentEvidence("t049-peer-removed")
            composeRule.onNodeWithTag("peer-removed-delete-chat").performClick()
            waitTag("peer-removed-delete-confirm")
            composeRule.onNodeWithTag("peer-removed-delete-confirm").performClick()
            composeRule.waitUntil(3_000) { deleted }
        } finally {
            AccountEntitlements.update(previous)
        }
    }

    @Test
    fun groupProfileMoreOffersPinnedAndClearForOwner() {
        val rooms = InMemoryRoomRepository()
        val room = runBlocking { rooms.createGroup("T049 群", "", listOf("user-alice")) }
        val viewModel = GroupManagementViewModel(rooms, InMemoryContactsRepository())
        var pinnedRoom: RoomInfo? = null
        var clearRoom: RoomInfo? = null
        composeRule.setContent {
            V4GroupsTestHost(
                viewModel,
                rooms,
                "local-owner",
                GroupLandingPage.Settings,
                room.id,
                bridge =
                    V4GroupsChatBridge(
                        onOpenPinnedMessages = { pinnedRoom = it },
                        onClearHistory = { clearRoom = it },
                        serverStoresMessages = { true },
                    ),
            )
        }
        waitTag("groups-qa-more", timeout = 15_000)
        composeRule.onNodeWithTag("groups-qa-more").performClick()
        composeRule.onNodeWithText("查看置顶消息").assertIsDisplayed()
        captureUiAlignmentEvidence("t049-group-more")
        composeRule.onNodeWithText("查看置顶消息").performClick()
        composeRule.runOnIdle { assertEquals(room.id, pinnedRoom?.id) }
        composeRule.onNodeWithTag("groups-qa-more").performClick()
        composeRule.onNodeWithText("清空聊天记录").performClick()
        composeRule.runOnIdle { assertEquals(room.id, clearRoom?.id) }
    }

    @Test
    fun pinnedMessagesActionWithoutPinsShowsToast() {
        val repository = TimelineRepository(count = 3)
        val viewModel = ChatDetailViewModel(chatRepository = repository, roomId = ROOM, currentUserId = "me", currentUserName = "Me")
        val action = mutableStateOf<ChatDetailAction?>(null)
        composeRule.setContent {
            RedCodeThemeForTest {
                val pending by action
                ChatDetailScreen(summary = groupSummary(), viewModel = viewModel, onBack = {}, pendingAction = pending, onActionConsumed = { action.value = null })
            }
        }
        composeRule.waitUntil(8_000) { composeRule.onAllNodes(hasText("msg-2")).fetchSemanticsNodes().isNotEmpty() }
        composeRule.runOnIdle { action.value = ChatDetailAction.PinnedMessages }
        composeRule.waitUntil(5_000) { composeRule.onAllNodes(hasText("暂无置顶消息")).fetchSemanticsNodes().isNotEmpty() }
    }

    @Test
    fun myQrCodeSaveWritesGalleryImageAndShareOpensChooser() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val startedAt = System.currentTimeMillis() / 1000 - 2
        composeRule.setContent {
            RedCodeThemeForTest {
                UserQrCodeScreen(currentUser = AuthUser(id = "7d3c2a51-4b8e-4f0a-9c61-2e5d8b9a1f40", accountName = "qa_me", displayName = "QA Me"), accessToken = "", avatarCacheRepository = null, onBack = {})
            }
        }
        captureUiAlignmentEvidence("t049-my-qr")
        waitTag("my-qr-code-image")
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            composeRule.onNodeWithTag("my-qr-code-save").performClick()
            composeRule.waitUntil(8_000) { composeRule.onAllNodes(hasText("已保存到相册")).fetchSemanticsNodes().isNotEmpty() }
            // 相册里出现本次保存的 PNG（Pictures/Chatly），核对后删除，不留测试图片。
            val resolver = context.contentResolver
            val collection = MediaStore.Images.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
            val found = mutableListOf<Pair<Long, String>>()
            resolver.query(
                collection,
                arrayOf(MediaStore.Images.Media._ID, MediaStore.Images.Media.DISPLAY_NAME, MediaStore.Images.Media.WIDTH),
                "${MediaStore.Images.Media.DISPLAY_NAME} LIKE ? AND ${MediaStore.Images.Media.DATE_ADDED} >= ?",
                arrayOf("Chatly_QR_%", startedAt.toString()),
                null,
            )?.use { cursor ->
                while (cursor.moveToNext()) found += cursor.getLong(0) to cursor.getString(1)
            }
            assertTrue("相册中应有刚保存的二维码图片", found.isNotEmpty())
            android.util.Log.i("T049", "saved qr image ${found.map { it.second }}")
            found.forEach { (id, _) -> resolver.delete(ContentUris.withAppendedId(collection, id), null, null) }
        }
        composeRule.onNodeWithTag("my-qr-code-share").performClick()
        // 系统分享面板（chooser）出现在前台。
        val chooserShown =
            (0 until 20).any {
                Thread.sleep(300)
                shell("dumpsys activity activities").let { dump -> dump.contains("ChooserActivity") || dump.contains("intentresolver") }
            }
        captureUiAlignmentEvidence("t049-my-qr-share-sheet")
        shell("input keyevent KEYCODE_BACK")
        assertTrue("应弹出系统分享面板", chooserShown)
    }

    // endregion

    private fun groupSummary() = ChatSummary(roomId = ROOM, title = "T046 群", roomType = ChatRoomType.Group, lastMessagePreview = "")

    private class TimelineRepository(
        count: Int,
        private val peerEvents: PeerEventsResponse? = null,
    ) : ChatRepository by InMemoryChatRepository() {
        private val roomMessages = MutableStateFlow(List(count) { message("msg-$it", if (it % 3 == 0) "me" else "peer", it.toLong() * 1_000) })

        override val chats: Flow<List<ChatSummary>> = MutableStateFlow(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = roomMessages

        override suspend fun refreshMessages(roomId: String, limit: Int) = Unit

        override suspend fun markRead(roomId: String) = Unit

        override suspend fun fetchPeerEvents(roomId: String): PeerEventsResponse? = peerEvents

        fun append(vararg messages: ChatMessage) {
            roomMessages.value = roomMessages.value + messages
        }
    }

    private companion object {
        const val ROOM = "room-t046"

        fun message(id: String, sender: String, millis: Long) =
            ChatMessage(
                id = id,
                roomId = ROOM,
                senderId = sender,
                senderName = sender,
                text = id,
                status = MessageStatus.Sent,
                createdAt = Instant.ofEpochMilli(1_764_576_000_000 + millis),
            )
    }
}

@androidx.compose.runtime.Composable
private fun RedCodeThemeForTest(content: @androidx.compose.runtime.Composable () -> Unit) = TestAppTheme(content)

private fun hasTestTagAncestor(tag: String) = androidx.compose.ui.test.hasAnyAncestor(hasTestTag(tag))
