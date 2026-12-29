package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.click
import androidx.compose.runtime.mutableStateOf
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.feature.chat.ChatDetailScreen
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import java.time.Instant
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import org.junit.Rule
import org.junit.Test
import org.junit.Assert.assertEquals

class ChatInitialLoadingUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    // 时间线是倒排列表，本机有缓存且没有未读时不等网络：缓存直接显示在底部，刷新结果回来后原地更新。
    @Test
    fun cachedTimelineShowsWhileRefreshIsStillRunning() {
        val repository = BlockingInitialRefreshRepository(cached = List(80) { index -> message("stale-$index", index.toLong()) })
        val viewModel = viewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary = summary(title = "加载测试群", preview = "stale-79"),
                    viewModel = viewModel,
                    onBack = {},
                    isEntryTransitionSettled = false,
                )
            }
        }

        composeRule.waitUntil(3_000) { repository.refreshStarted.isCompleted }
        waitNoLoadingOverlay()
        // 刷新还没返回：最新一条缓存已经在屏幕上，没有遮罩、没有转圈、没有重试。
        composeRule.onNodeWithText("stale-79").assertIsDisplayed()
        composeRule.onNodeWithTag("initial-message-spinner").assertDoesNotExist()
        composeRule.onNodeWithTag("retry-initial-messages").assertDoesNotExist()

        repository.allowRefresh.complete(Unit)

        composeRule.waitUntil(3_000) {
            runCatching { composeRule.onNodeWithText("latest-2").assertIsDisplayed() }.isSuccess
        }
        composeRule.onNodeWithTag("initial-message-loading").assertDoesNotExist()
    }

    // 有未读时落点要等刷新带回阅读位置：刷新期间保持遮罩，不先露出缓存再跳。
    @Test
    fun cachedTimelineWithUnreadWaitsForRefreshBeforeReveal() {
        val repository = BlockingInitialRefreshRepository(cached = List(80) { index -> message("stale-$index", index.toLong()) })
        val viewModel = viewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary = summary(title = "未读测试群", preview = "latest-2", unreadCount = 2),
                    viewModel = viewModel,
                    onBack = {},
                    isEntryTransitionSettled = true,
                )
            }
        }

        composeRule.waitUntil(3_000) { repository.refreshStarted.isCompleted }
        composeRule.onNodeWithTag("initial-message-loading").assertIsDisplayed()
        // 列表此时已排好但整体透明、被遮罩挡住（语义树里查得到，所以不断言消息节点不可见）。
        composeRule.onNodeWithTag("initial-message-spinner").assertIsDisplayed()
        composeRule.onNodeWithTag("initial-message-input-blocker").assertIsDisplayed()

        repository.allowRefresh.complete(Unit)

        waitNoLoadingOverlay()
        composeRule.onNodeWithText("latest-2").assertIsDisplayed()
    }

    @Test
    fun emptyCacheKeepsLoadingOverlayUntilRefreshCompletes() {
        val repository = BlockingInitialRefreshRepository(cached = emptyList())
        val transitionSettled = mutableStateOf(false)
        val viewModel = viewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary = summary(title = "加载测试群", preview = "latest-2"),
                    viewModel = viewModel,
                    onBack = {},
                    isEntryTransitionSettled = transitionSettled.value,
                )
            }
        }

        composeRule.waitUntil(3_000) { repository.refreshStarted.isCompleted }
        composeRule.onNodeWithTag("initial-message-loading").assertIsDisplayed()
        composeRule.onNodeWithTag("initial-message-input-blocker").assertIsDisplayed()
        // 转场动画没结束前不显示转圈，避免推入过程中闪一下。
        composeRule.onNodeWithTag("initial-message-spinner").assertDoesNotExist()
        composeRule.onNodeWithTag("initial-message-input-blocker").performTouchInput { click() }
        composeRule.onNodeWithTag("message-action-sheet").assertDoesNotExist()

        composeRule.runOnIdle { transitionSettled.value = true }
        composeRule.onNodeWithTag("initial-message-spinner").assertIsDisplayed()

        repository.allowRefresh.complete(Unit)

        waitNoLoadingOverlay()
        composeRule.onNodeWithText("latest-2").assertIsDisplayed()
    }

    @Test
    fun failedInitialRefreshWithoutCacheCanRetry() {
        val repository = FailOnceInitialRefreshRepository(cached = emptyList())
        val viewModel = viewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary = summary(title = "重试测试群", preview = "retry-latest"),
                    viewModel = viewModel,
                    onBack = {},
                    isEntryTransitionSettled = true,
                )
            }
        }

        composeRule.waitUntil(3_000) { repository.refreshCount >= 1 }
        composeRule.waitUntil(3_000) {
            runCatching { composeRule.onNodeWithTag("retry-initial-messages").assertIsDisplayed() }.isSuccess
        }
        composeRule.onNodeWithTag("initial-message-spinner").assertDoesNotExist()
        composeRule.onNodeWithTag("initial-message-input-blocker").assertIsDisplayed()
        // 连接一直正常时不自动重试，等用户点。
        assertEquals(1, repository.refreshCount)

        composeRule.onNodeWithTag("retry-initial-messages").performClick()

        composeRule.waitUntil(3_000) { repository.refreshCount == 2 }
        waitNoLoadingOverlay()
        composeRule.onNodeWithText("retry-latest").assertIsDisplayed()
    }

    // 刷新失败但本机有缓存：照样显示缓存（断网也能看历史），不用错误卡片挡住。
    @Test
    fun failedInitialRefreshStillShowsCachedTimeline() {
        val repository = FailOnceInitialRefreshRepository(cached = listOf(message("stale-before-retry", 1)))
        val viewModel = viewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                ChatDetailScreen(
                    summary = summary(title = "重试测试群", preview = "stale-before-retry"),
                    viewModel = viewModel,
                    onBack = {},
                    isEntryTransitionSettled = true,
                )
            }
        }

        composeRule.waitUntil(3_000) { repository.refreshCount >= 1 }
        waitNoLoadingOverlay()
        composeRule.onNodeWithText("stale-before-retry").assertIsDisplayed()
        composeRule.onNodeWithTag("retry-initial-messages").assertDoesNotExist()
        composeRule.onNodeWithTag("message-timeline-host").assertIsDisplayed()
    }

    private fun viewModel(repository: ChatRepository) =
        ChatDetailViewModel(
            chatRepository = repository,
            roomId = ROOM_ID,
            currentUserId = "user-me",
            currentUserName = "Me",
        )

    private fun summary(title: String, preview: String, unreadCount: Int = 0) =
        ChatSummary(
            roomId = ROOM_ID,
            title = title,
            roomType = ChatRoomType.Group,
            lastMessagePreview = preview,
            unreadCount = unreadCount,
        )

    private fun waitNoLoadingOverlay() {
        composeRule.waitUntil(3_000) {
            runCatching {
                composeRule.onNodeWithTag("initial-message-loading").assertDoesNotExist()
            }.isSuccess
        }
    }

    private class BlockingInitialRefreshRepository(cached: List<ChatMessage>) : ChatRepository {
        private val roomMessages = MutableStateFlow(cached)
        val refreshStarted = CompletableDeferred<Unit>()
        val allowRefresh = CompletableDeferred<Unit>()

        override val chats: Flow<List<ChatSummary>> = MutableStateFlow(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = roomMessages

        override suspend fun refreshMessages(roomId: String, limit: Int) {
            refreshStarted.complete(Unit)
            allowRefresh.await()
            roomMessages.value = listOf(message("latest-1", 1_000), message("latest-2", 1_001))
        }

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage = error("not used")

        override suspend fun markRead(roomId: String) = Unit
    }

    private class FailOnceInitialRefreshRepository(cached: List<ChatMessage>) : ChatRepository {
        private val roomMessages = MutableStateFlow(cached)
        @Volatile
        var refreshCount = 0

        override val chats: Flow<List<ChatSummary>> = MutableStateFlow(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = roomMessages

        override suspend fun refreshMessages(roomId: String, limit: Int) {
            refreshCount += 1
            if (refreshCount == 1) error("首次加载失败")
            roomMessages.value = listOf(message("retry-latest", 2_000))
        }

        override suspend fun sendText(
            roomId: String,
            senderId: String,
            senderName: String,
            text: String,
            quotedMessageId: String?,
        ): ChatMessage = error("not used")

        override suspend fun markRead(roomId: String) = Unit
    }

    private companion object {
        const val ROOM_ID = "room-loading"

        fun message(id: String, millis: Long) =
            ChatMessage(
                id = id,
                roomId = ROOM_ID,
                senderId = "user-other",
                senderName = "Other",
                text = id,
                status = MessageStatus.Sent,
                createdAt = Instant.ofEpochMilli(millis),
            )
    }
}
