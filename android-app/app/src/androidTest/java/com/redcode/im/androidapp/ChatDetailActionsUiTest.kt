package com.redcode.im.androidapp

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.toPixelMap
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.captureToImage
import androidx.compose.ui.test.assertIsEnabled
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onFirst
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.click
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performTextClearance
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatMessageQuote
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.feature.chat.ChatConversationDetailScreen
import com.redcode.im.androidapp.feature.chat.ChatDetailAction
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.feature.chat.v4.V4ForwardPage
import com.redcode.im.androidapp.feature.chat.MessageForwardViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class ChatDetailActionsUiTest {
    @Test
    fun ownMessageUsesV3ColorAndKeepsQuoteVisible() {
        val message = ChatMessage(
            "own-v3", "room-general", "user-me", "Me", "自己的消息",
            com.redcode.im.androidapp.core.model.MessageStatus.Sent, java.time.Instant.now(),
            quotedMessage = ChatMessageQuote("quoted", "room-general", "other", "Other", "引用内容"),
        )
        val repository = object : ChatRepository by InMemoryChatRepository() {
            override fun messages(roomId: String) = flowOf(listOf(message))
        }
        val model = ChatDetailViewModel(
            chatRepository = repository, roomId = "room-general",
            currentUserId = "user-me", currentUserName = "Me",
        )
        composeRule.setContent { RedCodeTheme { ChatDetailWithActions(groupSummary(), model) } }
        waitForTag("message-bubble-own-v3")
        val pixels = composeRule.onNodeWithTag("message-bubble-own-v3").captureToImage().toPixelMap()
        assertEquals(Color(0xFF00C2B3), pixels[pixels.width / 2, 1])
        composeRule.onNodeWithText("自己的消息").assertIsDisplayed()
        composeRule.onNodeWithText("引用内容").assertIsDisplayed()
    }

    @Test
    fun missingContactCanRetryWithoutInventingAccountName() {
        var retries = 0
        composeRule.setContent {
            RedCodeTheme {
                ChatConversationDetailScreen(
                    summary = directSummary(), onBack = {}, onOpenSearch = {},
                    onOpenChatSettings = {}, onClearHistory = {},
                    contactFailed = true, onRetryContact = { retries++ },
                )
            }
        }
        composeRule.onNodeWithTag("chat-contact-retry").performClick()
        composeRule.runOnIdle { assertEquals(1, retries) }
        composeRule.onNodeWithText("@${directSummary().friendUserId}").assertDoesNotExist()
    }

    @Test
    fun unknownPermissionDisablesClearAndMissingContactKeepsProfileCard() {
        composeRule.setContent {
            RedCodeTheme {
                ChatConversationDetailScreen(
                    summary = directSummary(), onBack = {}, onOpenSearch = {},
                    onOpenChatSettings = {}, onClearHistory = {},
                )
            }
        }
        composeRule.onNodeWithTag("clear-history-action").assertIsNotEnabled()
        composeRule.onNodeWithTag("chat-detail-profile-open").assertIsDisplayed()
    }

    @Test
    fun timelineDateChangesWithApplicationLanguageWithoutReloadingMessages() {
        val base = InMemoryChatRepository()
        val summary = runBlocking { base.chats.first().single() }
        val message = runBlocking { base.messages(summary.roomId).first().first() }.copy(createdAt = java.time.Instant.now())
        val repository = object : ChatRepository by base {
            override fun messages(roomId: String) = flowOf(listOf(message))
        }
        val model = ChatDetailViewModel(
            chatRepository = repository, roomId = summary.roomId,
            currentUserId = "local-user", currentUserName = "我",
        )
        var language by mutableStateOf(com.redcode.im.androidapp.core.model.AppLanguage.SimplifiedChinese)
        composeRule.setContent {
            com.redcode.im.androidapp.ui.i18n.AppLocalization(language) {
                com.redcode.im.androidapp.ui.theme.RedCodeTheme {
                    ChatDetailScreen(summary, model, onBack = {})
                }
            }
        }
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithText("今天").assertIsDisplayed() }.isSuccess
        }
        composeRule.runOnIdle { language = com.redcode.im.androidapp.core.model.AppLanguage.English }
        composeRule.onNodeWithText("Today").assertIsDisplayed()
        composeRule.onNodeWithText("今天").assertDoesNotExist()
        composeRule.runOnIdle { language = com.redcode.im.androidapp.core.model.AppLanguage.SimplifiedChinese }
        composeRule.onNodeWithText("今天").assertIsDisplayed()
    }

    @Test
    fun interruptedMessageRequiresConfirmationAndCancellationDoesNotSend() {
        var retries = 0
        val message = ChatMessage("local-interrupted", "room-1", "user-me", "Me", "draft",
            com.redcode.im.androidapp.core.model.MessageStatus.Interrupted, java.time.Instant.now())
        val repository = object : ChatRepository by InMemoryChatRepository() {
            override val chats = flowOf(listOf(groupSummary()))
            override fun messages(roomId: String) = flowOf(listOf(message))
            override suspend fun resendMessage(messageId: String): ChatMessage? { retries++; return null }
        }
        val model = ChatDetailViewModel(roomId = "room-1", currentUserId = "user-me", currentUserName = "Me",
            chatRepository = repository)
        composeRule.setContent { RedCodeTheme { ChatDetailWithActions(groupSummary(), model) } }
        waitForTag("interrupted-message-local-interrupted")
        assertEquals(0, retries)
        composeRule.onNodeWithTag("interrupted-message-local-interrupted").performClick()
        composeRule.onNodeWithText("取消").performClick()
        assertEquals(0, retries)
        composeRule.onNodeWithTag("interrupted-message-local-interrupted").performClick()
        composeRule.onNodeWithTag("interrupted-retry-confirm-local-interrupted").performClick()
        composeRule.waitUntil { retries == 1 }
    }
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun chatDetailOffersReadForwardFavoriteAndClearActions() {
        // “已读详情”只对本人已发送的群消息显示；种子消息 seed-1 的发送者是 system，以其身份登录。
        val viewModel = detailViewModel(currentUserId = "system")

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailWithActions(
                    summary = groupSummary(),
                    viewModel = viewModel,
                )
            }
        }

        composeRule.onNodeWithTag("message-actions-seed-1").performClick()
        waitForTag("message-action-sheet")
        composeRule.onNodeWithTag("message-reads-seed-1").performClick()
        waitForTag("message-reads-screen")
        composeRule.onNodeWithTag("v4-reads-back").performClick()
        waitForTagGone("message-reads-screen")
        composeRule.onNodeWithTag("message-actions-seed-1").performClick()
        waitForTag("message-action-sheet")
        composeRule.onNodeWithTag("forward-message-seed-1").performClick()
        waitForTag("v4-forward-page")
        composeRule.onNodeWithTag("v4-forward-cancel").performClick()
        waitForTagGone("v4-forward-page")
        composeRule.onNodeWithTag("message-actions-seed-1").performClick()
        waitForTag("message-action-sheet")
        composeRule.onNodeWithTag("favorite-message-seed-1").performClick()
        composeRule.waitForIdle()

        assertTrue("seed-1" in viewModel.uiState.value.favoritedMessageIds)

        composeRule.onNodeWithTag("chat-actions-more").performClick()
        waitForTag("chat-conversation-detail")
        composeRule.onNodeWithTag("clear-history-action").performClick()
        composeRule.onNodeWithText("清空聊天记录").assertIsDisplayed()
        composeRule.onNodeWithText("确定继续吗？", substring = true).assertIsDisplayed()
    }

    @Test
    fun chatConversationDetailOffersGroupSettingsAndAnnouncement() {
        var groupSettingsOpened = false
        var announcementOpened = false
        val viewModel = detailViewModel()

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailWithActions(
                    summary = groupSummary(),
                    viewModel = viewModel,
                    onOpenGroupSettings = { groupSettingsOpened = true },
                    onOpenAnnouncement = { announcementOpened = true },
                    memberCount = 18,
                )
            }
        }

        composeRule.onNodeWithTag("chat-actions-more").performClick()
        waitForTag("chat-conversation-detail")
        composeRule.onNodeWithTag("chat-info-settings-card").assertIsDisplayed()
        composeRule.onNodeWithTag("chat-detail-group-settings-open").assertIsDisplayed()
        composeRule.onNodeWithTag("chat-detail-announcement-open").assertIsDisplayed()
        composeRule.onNodeWithTag("chat-detail-profile-open").assertDoesNotExist()
        composeRule.onNodeWithTag("chat-search-open").assertIsDisplayed()
        composeRule.onNodeWithTag("chat-settings-open").assertIsDisplayed()
        composeRule.onNodeWithTag("clear-history-action").assertIsDisplayed()
        composeRule.onNodeWithText("18 位成员 · 群聊").assertIsDisplayed()
        composeRule.onNodeWithTag("chat-detail-announcement-open").performClick()
        assertTrue(announcementOpened)
        composeRule.onNodeWithTag("chat-actions-more").performClick()
        waitForTag("chat-conversation-detail")
        composeRule.onNodeWithTag("chat-detail-group-settings-open").performClick()
        assertTrue(groupSettingsOpened)
    }

    @Test
    fun chatDetailTopBarDoesNotInventPresenceOrOfferDuplicateScan() {
        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(summary = groupSummary(), viewModel = detailViewModel(), onBack = {})
            }
        }

        waitForTag("chat-detail")
        composeRule.onNodeWithTag("chat-header-presence-dot").assertDoesNotExist()
        composeRule.onNodeWithTag("chat-open-scan").assertDoesNotExist()
        composeRule.onNodeWithText("在线").assertDoesNotExist()
        composeRule.onNodeWithText("位成员", substring = true).assertDoesNotExist()
    }

    @Test
    fun chatConversationDetailOffersContactProfile() {
        var profileOpened = false
        val viewModel =
            ChatDetailViewModel(
                chatRepository = InMemoryChatRepository(),
                roomId = "room-direct",
                currentUserId = "user-me",
                currentUserName = "Me",
            )

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailWithActions(
                    summary =
                        ChatSummary(
                            roomId = "room-direct",
                        title = "批量验收好友01",
                        roomType = ChatRoomType.Direct,
                        lastMessagePreview = "",
                        friendUserId = "user-friend-01",
                    ),
                    viewModel = viewModel,
                    contact = directContact(),
                    onOpenContactProfile = { profileOpened = true },
                )
            }
        }

        composeRule.onNodeWithTag("chat-actions-more").performClick()
        waitForTag("chat-conversation-detail")
        composeRule.onNodeWithTag("chat-info-settings-card").assertIsDisplayed()
        composeRule.onNodeWithTag("chat-detail-profile-open").assertIsDisplayed()
        composeRule.onAllNodesWithText("批量验收好友01").onFirst().assertIsDisplayed()
        composeRule.onNodeWithText("@user-friend-01").assertIsDisplayed()
        composeRule.onNodeWithTag("chat-detail-group-settings-open").assertDoesNotExist()
        composeRule.onNodeWithTag("chat-detail-profile-open").performClick()
        assertTrue(profileOpened)
    }

    @Test
    fun chatInfoTogglesMuteAndPinState() {
        var muted = false
        var pinned = false

        composeRule.setContent {
            RedCodeTheme {
                ChatConversationDetailScreen(
                    summary = directSummary(),
                    onBack = {},
                    onOpenSearch = {},
                    onOpenChatSettings = {},
                    onClearHistory = {},
                    muted = muted,
                    pinned = pinned,
                    onToggleMuted = { muted = it },
                    onTogglePinned = { pinned = it },
                )
            }
        }

        waitForTag("chat-conversation-detail")
        composeRule.onNodeWithTag("chat-info-settings-card").assertIsDisplayed()
        composeRule.onNodeWithTag("chat-info-muted-toggle-switch").performClick()
        composeRule.onNodeWithTag("chat-info-pinned-toggle-switch").performClick()
        composeRule.waitForIdle()
        assertTrue(muted)
        assertTrue(pinned)
    }

    @Test
    fun chatDetailClearHistoryMovesBehindConversationActionsMenu() {
        val viewModel = detailViewModel()

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailWithActions(summary = groupSummary(), viewModel = viewModel)
            }
        }

        waitForTag("chat-actions-more")
        composeRule.onNodeWithTag("clear-history").assertDoesNotExist()
        composeRule.onNodeWithTag("chat-actions-more").performClick()
        waitForTag("chat-conversation-detail")
        composeRule.onNodeWithTag("clear-history-action").assertIsDisplayed()
    }

    @Test
    fun messageForwardFooterRemainsReachableWithLongListAndEmptySearch() {
        val base = InMemoryChatRepository()
        val seed = runBlocking { base.chats.first().single() }
        val calls = mutableListOf<String>()
        val repository = object : ChatRepository by base {
            override val chats = flowOf((0..30).map { seed.copy(roomId = if (it == 0) seed.roomId else "target-$it", title = "会话$it") })
            override suspend fun forwardMessage(targetRoomId: String, originalMessageId: String): ChatMessage? {
                calls.add(targetRoomId)
                return base.forwardMessage(targetRoomId, originalMessageId)
            }
        }
        val model = MessageForwardViewModel(repository, "room-source", "seed-1", "测试消息")
        composeRule.setContent {
            RedCodeTheme {
                Box(Modifier.size(360.dp, 600.dp)) { ForwardPage(model) }
            }
        }
        waitForTag("forward-target-${seed.roomId}")
        composeRule.onNodeWithTag("forward-target-${seed.roomId}").performTouchInput { click() }
        composeRule.onNodeWithTag("forward-search").performTextInput("不存在的会话")
        composeRule.onNodeWithTag("forward-target-${seed.roomId}").assertDoesNotExist()
        composeRule.onNodeWithTag("forward-selected-count").assertIsDisplayed()
        composeRule.onNodeWithTag("forward-dock").assertIsDisplayed()
        composeRule.onNodeWithTag("forward-submit").assertIsDisplayed().assertIsEnabled().performTouchInput { click() }
        composeRule.waitUntil { model.uiState.value.forwardedCount == 1 }
        composeRule.runOnIdle { assertEquals(listOf(seed.roomId), calls) }
    }

    @Test
    fun messageForwardSelectsTargetAndShowsSuccessState() {
        var completedCount = 0
        val viewModel =
            MessageForwardViewModel(
                chatRepository = InMemoryChatRepository(),
                sourceRoomId = "room-source",
                messageId = "seed-1",
                messagePreview = "原生 Android 迁移基座已就绪",
            )

        composeRule.setContent {
            RedCodeTheme {
                Box(Modifier.size(360.dp, 600.dp)) {
                    ForwardPage(viewModel, onCompleted = { completedCount = it })
                }
            }
        }

        waitForTag("forward-target-room-general")
        composeRule.onNodeWithTag("v4-forward-page").assertIsDisplayed()
        composeRule.onNodeWithTag("forward-target-room-general").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("forward-submit").assertIsEnabled() }.isSuccess
        }
        composeRule.onNodeWithTag("forward-submit").assertIsDisplayed().assertIsEnabled().performTouchInput { click() }
        composeRule.waitForIdle()
        assertEquals(1, viewModel.uiState.value.forwardedCount)
        // v4 转发页完成后交还聊天页（聊天页弹“已转发”轻提示），这里只核对完成回调。
        composeRule.waitUntil(timeoutMillis = 5_000) { completedCount == 1 }
    }

    @Test
    fun messageForwardFailureKeepsSelectedTarget() {
        val viewModel =
            MessageForwardViewModel(
                chatRepository = FailingForwardRepository(),
                sourceRoomId = "room-source",
                messageId = "seed-1",
                messagePreview = "失败消息",
            )

        composeRule.setContent {
            RedCodeTheme {
                ForwardPage(viewModel)
            }
        }

        waitForTag("forward-target-room-general")
        composeRule.onNodeWithTag("forward-target-room-general").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("forward-submit").assertIsEnabled() }.isSuccess
        }
        composeRule.onNodeWithTag("forward-submit").assertIsDisplayed().assertIsEnabled().performTouchInput { click() }
        composeRule.waitForIdle()
        assertEquals("转发失败", viewModel.uiState.value.errorMessage)
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("forward-error").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("转发失败").assertIsDisplayed()
        composeRule.onNodeWithTag("forward-target-room-general").assertIsDisplayed()
        composeRule.onNodeWithTag("forward-selected-count").assertIsDisplayed()
    }

    @Test
    fun standaloneEmojiMessageRendersInsideBubble() {
        val repository = InMemoryChatRepository()
        val messageId =
            runBlocking {
                repository
                    .sendText(
                        roomId = "room-general",
                        senderId = "user-me",
                        senderName = "Me",
                        text = "😀",
                        quotedMessageId = null,
                    )
                    .id
            }
        val viewModel =
            ChatDetailViewModel(
                chatRepository = repository,
                roomId = "room-general",
                currentUserId = "user-me",
                currentUserName = "Me",
            )

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(summary = groupSummary(), viewModel = viewModel, onBack = {})
            }
        }

        waitForTag("message-bubble-$messageId")
        composeRule.onNodeWithTag("message-bubble-$messageId").assertExists()
    }

    @Test
    fun pinnedSummaryClickHighlightsPinnedMessage() {
        val repository = InMemoryChatRepository()
        val messageId =
            runBlocking {
                val message =
                    repository.sendText(
                        roomId = "room-general",
                        senderId = "user-me",
                        senderName = "Me",
                        text = "需要置顶的消息",
                        quotedMessageId = null,
                    )
                repository.setMessagePinned("room-general", message.id, pinned = true)
                message.id
            }
        val viewModel =
            ChatDetailViewModel(
                chatRepository = repository,
                roomId = "room-general",
                currentUserId = "user-me",
                currentUserName = "Me",
            )

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(summary = groupSummary(), viewModel = viewModel, onBack = {})
            }
        }

        waitForTag("pinned-message-summary")
        composeRule.onNodeWithTag("pinned-message-summary").performClick()
        composeRule.waitForIdle()
        assertEquals(messageId, viewModel.uiState.value.highlightedMessageId)
    }

    @Test
    fun localSearchResultJumpsToHighlightedMessage() {
        val viewModel = detailViewModel()

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailWithActions(summary = groupSummary(), viewModel = viewModel)
            }
        }

        waitForTag("message-bubble-seed-1")
        composeRule.onNodeWithTag("chat-actions-more").performClick()
        waitForTag("chat-conversation-detail")
        composeRule.onNodeWithTag("chat-search-open").performClick()
        composeRule.onNodeWithTag("message-search-input").performTextInput("迁移基座")
        composeRule.onNodeWithTag("message-search-button").performClick()
        waitForTag("local-search-result-seed-1")
        composeRule.onNodeWithTag("local-search-result-seed-1").performClick()
        composeRule.waitForIdle()
        assertEquals("seed-1", viewModel.uiState.value.highlightedMessageId)
    }

    @Test
    fun chatDetailErrorShowsTransientToastInsteadOfInlineText() {
        val viewModel = detailViewModel()

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(summary = groupSummary(), viewModel = viewModel, onBack = {})
            }
        }

        waitForTag("message-bubble-seed-1")
        viewModel.showError("表情资源不可访问")
        waitForTag("redcode-toast")
        composeRule.onNodeWithText("表情资源不可访问").assertIsDisplayed()
        viewModel.clearError()
        waitForTagGone("redcode-toast")
    }

    @Composable
    private fun ForwardPage(viewModel: MessageForwardViewModel, onCompleted: (Int) -> Unit = {}) {
        V4ForwardPage(
            viewModel = viewModel,
            accessToken = "",
            avatarCacheRepository = null,
            onlineUserIds = emptySet(),
            onCancel = {},
            onCompleted = onCompleted,
        )
    }

    @Composable
    private fun ChatDetailWithActions(
        summary: ChatSummary,
        viewModel: ChatDetailViewModel,
        contact: Contact? = null,
        onOpenContactProfile: (() -> Unit)? = null,
        onOpenGroupSettings: (() -> Unit)? = null,
        onOpenAnnouncement: (() -> Unit)? = null,
        memberCount: Int? = null,
    ) {
        var actionsOpen by remember { mutableStateOf(false) }
        var action by remember { mutableStateOf<ChatDetailAction?>(null) }
        val uiState by viewModel.uiState.collectAsState()
        Box(modifier = Modifier.fillMaxSize()) {
            ChatDetailScreen(
                summary = summary,
                viewModel = viewModel,
                onBack = {},
                onOpenConversationDetail = { actionsOpen = true },
                pendingAction = action,
                onActionConsumed = { action = null },
            )
            if (actionsOpen) {
                ChatConversationDetailScreen(
                    summary = summary,
                    onBack = { actionsOpen = false },
                    onOpenSearch = {
                        actionsOpen = false
                        action = ChatDetailAction.Search
                    },
                    onOpenChatSettings = {
                        actionsOpen = false
                        action = ChatDetailAction.Settings
                    },
                    contact = contact,
                    onOpenContactProfile = {
                        actionsOpen = false
                        onOpenContactProfile?.invoke()
                    },
                    onOpenGroupSettings = {
                        actionsOpen = false
                        onOpenGroupSettings?.invoke()
                    },
                    onOpenAnnouncement = {
                        actionsOpen = false
                        onOpenAnnouncement?.invoke()
                    },
                    memberCount = memberCount,
                    canClearHistory = uiState.canClearHistory,
                    onClearHistory = {
                        actionsOpen = false
                        action = ChatDetailAction.ClearHistory
                    },
                )
            }
        }
    }

    private fun detailViewModel(currentUserId: String = "user-me"): ChatDetailViewModel =
        ChatDetailViewModel(
            chatRepository = InMemoryChatRepository(),
            roomId = "room-general",
            currentUserId = currentUserId,
            currentUserName = "Me",
            settingsRepository = com.redcode.im.androidapp.data.settings.InMemorySettingsRepository(),
            roomRepository = object : com.redcode.im.androidapp.data.rooms.RoomRepository by com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository() {
                override suspend fun getRoom(roomId: String) = com.redcode.im.androidapp.core.model.RoomInfo(roomId, "Group", ownerId = "user-me")
            },
        )

    private fun groupSummary(): ChatSummary =
        ChatSummary(
            roomId = "room-general",
            title = "聊天详情动作测试",
            roomType = ChatRoomType.Group,
            lastMessagePreview = "",
        )

    private fun directSummary(): ChatSummary =
        ChatSummary(
            roomId = "room-direct",
            title = "批量验收好友01",
            roomType = ChatRoomType.Direct,
            lastMessagePreview = "",
            friendUserId = "user-friend-01",
        )

    private fun directContact(): Contact =
        Contact(
            userId = "user-friend-01",
            accountName = "user-friend-01",
            displayName = "批量验收好友01",
        )

    private fun waitForTag(tag: String) {
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag(tag).assertExists() }.isSuccess
        }
    }

    private fun waitForTagGone(tag: String) {
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag(tag).assertDoesNotExist() }.isSuccess
        }
    }

    private class FailingForwardRepository : ChatRepository {
        override val chats: Flow<List<ChatSummary>> =
            flowOf(
                listOf(
                    ChatSummary(
                        roomId = "room-general",
                        title = "RedCode 测试群",
                        roomType = ChatRoomType.Group,
                        lastMessagePreview = "",
                    ),
                ),
            )

        override fun messages(roomId: String): Flow<List<ChatMessage>> =
            flowOf(emptyList())

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage = error("not used")

        override suspend fun markRead(roomId: String) = Unit

        override suspend fun forwardMessage(targetRoomId: String, originalMessageId: String): ChatMessage? {
            throw IllegalStateException("转发失败")
        }
    }
}
