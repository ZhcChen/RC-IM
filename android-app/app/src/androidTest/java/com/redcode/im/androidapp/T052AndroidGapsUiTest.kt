package com.redcode.im.androidapp

import android.content.Context
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.longClick
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTouchInput
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.chat.MessageBatchResult
import com.redcode.im.androidapp.data.chat.PeerEventsResponse
import com.redcode.im.androidapp.data.entitlements.AccountEntitlements
import com.redcode.im.androidapp.data.entitlements.Entitlements
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.ChatListViewModel
import com.redcode.im.androidapp.feature.chat.v4.V4ArchivedChatsScreen
import com.redcode.im.androidapp.feature.chat.v4.V4NotificationsOffBanner
import com.redcode.im.androidapp.feature.network.NetworkDiagnosticsPage
import com.redcode.im.androidapp.realtime.PeerRealtimeSignals
import java.time.Instant
import java.util.Collections
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.flowOf
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/**
 * 011 T052（Android 低优先级缺漏）真实交互用例：在设备上走 Compose 命中与手势路径（L2）。
 * 只用内存仓库，不登录、不改服务端数据。网络探测会真实请求测试包配置的 API 地址的 `/healthz`（匿名）。
 */
class T052AndroidGapsUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    private fun waitTag(tag: String, timeout: Long = 8_000) =
        composeRule.waitUntil(timeout) { composeRule.onAllNodes(hasTestTag(tag), useUnmergedTree = true).fetchSemanticsNodes().isNotEmpty() }

    private fun waitNoTag(tag: String, timeout: Long = 8_000) =
        composeRule.waitUntil(timeout) { composeRule.onAllNodes(hasTestTag(tag), useUnmergedTree = true).fetchSemanticsNodes().isEmpty() }

    private fun waitText(text: String, timeout: Long = 8_000) =
        composeRule.waitUntil(timeout) { composeRule.onAllNodes(hasText(text, substring = true), useUnmergedTree = true).fetchSemanticsNodes().isNotEmpty() }

    private fun shell(command: String): String {
        val fd = InstrumentationRegistry.getInstrumentation().uiAutomation.executeShellCommand(command)
        return android.os.ParcelFileDescriptor.AutoCloseInputStream(fd).bufferedReader().use { it.readText() }.trim()
    }

    @Test
    fun emptyChatGreetingTapSendsWave() {
        val repository = Recording(count = 0)
        val viewModel = ChatDetailViewModel(chatRepository = repository, roomId = ROOM, currentUserId = "me", currentUserName = "Me")
        composeRule.setContent { TestAppTheme { ChatDetailScreen(summary = direct(), viewModel = viewModel, onBack = {}) } }
        waitTag("chat-empty-greet")
        waitText("点按上方的问候表情")
        captureUiAlignmentEvidence("t052-greeting")
        composeRule.onNodeWithTag("chat-empty-greet", useUnmergedTree = true).performClick()
        composeRule.waitUntil(5_000) { repository.sentTexts.isNotEmpty() }
        assertEquals(listOf("👋"), repository.sentTexts.toList())
    }

    @Test
    fun friendshipDeletedSignalShowsPeerRemovedWithoutReopening() {
        val previous = AccountEntitlements.current
        AccountEntitlements.update(Entitlements(peerHistoryView = true))
        try {
            val repository = Recording(count = 3)
            val viewModel = ChatDetailViewModel(chatRepository = repository, roomId = ROOM, currentUserId = "me", currentUserName = "Me")
            composeRule.setContent { TestAppTheme { ChatDetailScreen(summary = direct(), viewModel = viewModel, onBack = {}) } }
            waitText("msg-2")
            composeRule.waitForIdle()
            assertTrue(composeRule.onAllNodes(hasTestTag("peer-removed-banner"), useUnmergedTree = true).fetchSemanticsNodes().isEmpty())
            // 会话打开期间对方删除好友：服务端 peer-events 变为 removed，WS friendship_deleted 到达。
            repository.peerEvents = PeerEventsResponse(roomId = ROOM, removedByPeer = true)
            PeerRealtimeSignals.emitFriendshipDeleted("u-ana")
            waitTag("peer-removed-banner")
            captureUiAlignmentEvidence("t052-peer-removed-live")
        } finally {
            AccountEntitlements.update(previous)
        }
    }

    @Test
    fun selectionBarFavoritesSelectedMessages() {
        val repository = Recording(count = 3)
        val viewModel = ChatDetailViewModel(chatRepository = repository, roomId = ROOM, currentUserId = "me", currentUserName = "Me")
        composeRule.setContent { TestAppTheme { ChatDetailScreen(summary = direct(), viewModel = viewModel, onBack = {}) } }
        waitText("msg-2")
        composeRule.onNodeWithText("msg-1").performTouchInput { longClick() }
        waitText("多选")
        composeRule.onNodeWithText("多选").performClick()
        waitTag("v4-select-bar")
        composeRule.onNodeWithText("msg-2").performClick()
        waitTag("v4-select-favorite")
        captureUiAlignmentEvidence("t052-select-favorite")
        composeRule.onNodeWithTag("v4-select-favorite").performClick()
        composeRule.waitUntil(5_000) { repository.favorited.size == 2 }
        assertEquals(setOf("msg-1", "msg-2"), repository.favorited.toSet())
        waitText("已收藏 2 条消息")
        waitNoTag("v4-select-bar")
    }

    @Test
    fun mediaViewerMoreDeletesSingleImageMessageAfterConfirm() {
        val repository = Recording(count = 0, extra = listOf(imageMessage()))
        val viewModel = ChatDetailViewModel(chatRepository = repository, roomId = ROOM, currentUserId = "me", currentUserName = "Me")
        composeRule.setContent { TestAppTheme { ChatDetailScreen(summary = direct(), viewModel = viewModel, onBack = {}) } }
        waitTag("media-image-${IMAGE.key.hashCode()}")
        composeRule.onNodeWithTag("media-image-${IMAGE.key.hashCode()}").performClick()
        waitTag("media-preview")
        composeRule.onNodeWithTag("media-preview-more").performClick()
        waitText("删除")
        captureUiAlignmentEvidence("t052-media-more")
        composeRule.onNode(hasText("删除") and androidx.compose.ui.test.hasClickAction()).performClick()
        waitTag("media-preview-delete-confirm")
        composeRule.onNodeWithTag("media-preview-delete-confirm").performClick()
        composeRule.waitUntil(5_000) { repository.hidden.isNotEmpty() }
        assertEquals(listOf("m-image"), repository.hidden.toList())
        waitNoTag("media-preview")
    }

    @Test
    fun attachFilesTabImageAsFileOpensSystemPicker() {
        val repository = Recording(count = 1)
        val viewModel = ChatDetailViewModel(chatRepository = repository, roomId = ROOM, currentUserId = "me", currentUserName = "Me")
        composeRule.setContent { TestAppTheme { ChatDetailScreen(summary = direct(), viewModel = viewModel, onBack = {}) } }
        waitTag("composer-more")
        composeRule.onNodeWithTag("composer-more").performClick()
        waitTag("attach-tab-file")
        composeRule.onNodeWithTag("attach-tab-file").performClick()
        waitTag("pick-image-as-file")
        waitText("以文件形式发送图片")
        captureUiAlignmentEvidence("t052-attach-image-as-file")
        composeRule.onNodeWithTag("pick-image-as-file").performClick()
        // 系统文档选择器（DocumentsUI / 照片选择器）接管前台。
        val deadline = System.currentTimeMillis() + 8_000
        var focus = ""
        while (System.currentTimeMillis() < deadline) {
            focus = shell("dumpsys window displays").lineSequence().firstOrNull { "mCurrentFocus" in it }.orEmpty()
            if ("documentsui" in focus.lowercase() || "photopicker" in focus.lowercase() || "providers.media" in focus.lowercase()) break
            Thread.sleep(200)
        }
        captureUiAlignmentEvidence("t052-attach-picker-opened")
        shell("input keyevent 4")
        assertTrue("应打开系统选择器，实际焦点：$focus", "documentsui" in focus.lowercase() || "photopicker" in focus.lowercase() || "providers.media" in focus.lowercase())
    }

    @Test
    fun archivedMenuOffersMarkUnread() {
        val repository = ArchivedRepository()
        val viewModel = ChatListViewModel(repository)
        composeRule.setContent {
            TestAppTheme { V4ArchivedChatsScreen(viewModel = viewModel, accessToken = "", avatarCacheRepository = null, onOpenChat = {}, onBack = {}) }
        }
        waitTag("chat-row-archived-1")
        composeRule.onNodeWithTag("chat-row-archived-1").performTouchInput { longClick() }
        waitText("标为未读")
        captureUiAlignmentEvidence("t052-archived-menu")
        composeRule.onNode(hasText("标为未读") and androidx.compose.ui.test.hasClickAction()).performClick()
        composeRule.waitUntil(5_000) { repository.markedUnread.isNotEmpty() }
        assertEquals(listOf("archived-1"), repository.markedUnread.toList())
        composeRule.waitUntil(5_000) { repository.archivedRefreshes >= 2 }
    }

    @Test
    fun notificationsOffBannerShowsAndCloses() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val allowed = androidx.core.app.NotificationManagerCompat.from(context).areNotificationsEnabled() &&
            (android.os.Build.VERSION.SDK_INT < 33 ||
                context.checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS) == android.content.pm.PackageManager.PERMISSION_GRANTED)
        org.junit.Assume.assumeFalse("本用例需要测试包未授予通知权限（新装、未 grant）", allowed)
        context.getSharedPreferences("v4_chat_list_banners", Context.MODE_PRIVATE).edit().clear().commit()
        composeRule.setContent { TestAppTheme { V4NotificationsOffBanner() } }
        waitTag("chat-list-notify-banner")
        waitText("通知已关闭")
        captureUiAlignmentEvidence("t052-notify-banner")
        composeRule.onNodeWithTag("chat-list-notify-banner-close").performClick()
        waitNoTag("chat-list-notify-banner")
        assertTrue(context.getSharedPreferences("v4_chat_list_banners", Context.MODE_PRIVATE).getLong("notify_dismissed_at", 0L) > 0L)
    }

    @Test
    fun networkDiagnosticsProbeReportsHealthz() {
        composeRule.setContent { TestAppTheme { NetworkDiagnosticsPage(onDismiss = {}) } }
        waitTag("network-diagnostics-probe")
        waitText("向服务器发送一次健康检查")
        composeRule.onNodeWithTag("network-diagnostics-probe").performClick()
        composeRule.waitUntil(20_000) {
            composeRule.onAllNodes(hasText("服务器可达", substring = true) or hasText("服务器返回", substring = true) or hasText("无法连接服务器", substring = true), useUnmergedTree = true)
                .fetchSemanticsNodes().isNotEmpty()
        }
        captureUiAlignmentEvidence("t052-network-probe")
        // 探测记入“最近请求”。
        waitText("/healthz")
        assertFalse(composeRule.onAllNodes(hasText("正在检测", substring = true)).fetchSemanticsNodes().isNotEmpty())
    }

    // region fixtures

    private class Recording(count: Int, extra: List<ChatMessage> = emptyList()) : ChatRepository by InMemoryChatRepository() {
        private val roomMessages = MutableStateFlow(List(count) { message("msg-$it", if (it % 2 == 0) "u-ana" else "me", it.toLong() * 1_000) } + extra)
        val sentTexts: MutableList<String> = Collections.synchronizedList(mutableListOf())
        val favorited: MutableList<String> = Collections.synchronizedList(mutableListOf())
        val hidden: MutableList<String> = Collections.synchronizedList(mutableListOf())

        @Volatile var peerEvents: PeerEventsResponse? = PeerEventsResponse(roomId = ROOM, removedByPeer = false)

        override val chats: Flow<List<ChatSummary>> = MutableStateFlow(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = roomMessages

        override suspend fun refreshMessages(roomId: String, limit: Int) = Unit

        override suspend fun markRead(roomId: String) = Unit

        override suspend fun fetchPeerEvents(roomId: String): PeerEventsResponse? = peerEvents

        override suspend fun sendText(roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?): ChatMessage {
            sentTexts += text
            val sent = message("sent-${sentTexts.size}", senderId, 900_000).copy(text = text)
            roomMessages.value = roomMessages.value + sent
            return sent
        }

        override suspend fun favoriteMessage(roomId: String, messageId: String, favorite: Boolean) {
            if (favorite) favorited += messageId
        }

        override suspend fun hideMessages(roomId: String, messageIds: List<String>): MessageBatchResult {
            hidden += messageIds
            roomMessages.value = roomMessages.value.filterNot { it.id in messageIds }
            return MessageBatchResult(succeededIds = messageIds, failedCount = 0)
        }
    }

    private class ArchivedRepository : ChatRepository by InMemoryChatRepository() {
        val markedUnread: MutableList<String> = Collections.synchronizedList(mutableListOf())

        @Volatile var archivedRefreshes = 0
        override val archivedChats: Flow<List<ChatSummary>> =
            flowOf(listOf(ChatSummary(roomId = "archived-1", title = "归档的 Ana", roomType = ChatRoomType.Direct, lastMessagePreview = "hola", friendUserId = "u-ana")))
        override val chatV4ApiSupported: Flow<Boolean?> = flowOf(true)

        override suspend fun refreshArchivedChats() {
            archivedRefreshes++
        }

        override suspend fun setChatMarkedUnread(roomId: String, marked: Boolean) {
            if (marked) markedUnread += roomId
        }
    }

    private companion object {
        const val ROOM = "room-t052"
        val IMAGE = MessageAttachment(key = "messages/room-t052/images_20261201/a.png", name = "a.png", mime = "image/png", size = 128)

        fun direct() = ChatSummary(roomId = ROOM, title = "Ana", roomType = ChatRoomType.Direct, lastMessagePreview = "", friendUserId = "u-ana")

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

        fun imageMessage() =
            message("m-image", "u-ana", 5_000).copy(text = "", parts = listOf(MessagePart(position = 0, type = MessagePartType.Image, attachment = IMAGE)))
    }

    // endregion
}
