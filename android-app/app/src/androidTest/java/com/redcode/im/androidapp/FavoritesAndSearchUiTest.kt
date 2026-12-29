package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasAnyAncestor
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.getUnclippedBoundsInRoot
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.size
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.FavoriteMessage
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.feature.chat.ChatListViewModel
import com.redcode.im.androidapp.feature.chat.ChatListScreen
import com.redcode.im.androidapp.feature.chat.FavoritesScreen
import com.redcode.im.androidapp.feature.chat.FavoritesViewModel
import com.redcode.im.androidapp.feature.chat.GlobalSearchScreen
import com.redcode.im.androidapp.feature.chat.GlobalSearchViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import java.time.Instant
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class FavoritesAndSearchUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun favoritesScreenShowsEmptyState() {
        val viewModel = FavoritesViewModel(InMemoryChatRepository())

        composeRule.setContent {
            RedCodeTheme {
                FavoritesScreen(viewModel = viewModel, onBack = {}, onOpenFavorite = {})
            }
        }

        waitForTag("favorites-empty")
        composeRule.onNodeWithText("还没有收藏").assertIsDisplayed()
    }

    @Test
    fun favoritesScreenShowsContentAndOpensMessage() {
        val repository = seededFavoritesRepository()
        val viewModel = FavoritesViewModel(repository)
        var opened: FavoriteMessage? = null

        composeRule.setContent {
            RedCodeTheme {
                FavoritesScreen(
                    viewModel = viewModel,
                    chats = favoriteChats(),
                    onBack = {},
                    onOpenFavorite = { opened = it },
                )
            }
        }

        waitForTag("favorite-seed-1")
        composeRule.onNodeWithTag("favorite-seed-1").assertIsDisplayed()
        composeRule.onNodeWithText("RedCode 测试群", substring = true).assertIsDisplayed()
        composeRule.onNodeWithText("文本 ·", substring = true).assertExists()
        composeRule.onNodeWithText("原生 Android 迁移基座已就绪", substring = true).assertIsDisplayed()
        composeRule.onNodeWithTag("favorite-seed-1").performClick()
        composeRule.waitForIdle()

        assertEquals("seed-1", opened?.messageId)
        assertEquals("room-general", opened?.roomId)
    }

    @Test
    fun favoritesScreenRemoveUpdatesList() {
        val repository = seededFavoritesRepository()
        val viewModel = FavoritesViewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                FavoritesScreen(viewModel = viewModel, onBack = {}, onOpenFavorite = {})
            }
        }

        waitForTag("favorite-seed-1")
        composeRule.onNodeWithTag("favorite-remove-seed-1").performClick()
        waitForTag("favorites-empty")
        composeRule.onNodeWithText("还没有收藏").assertIsDisplayed()
        assertTrue(viewModel.uiState.value.favorites.isEmpty())
    }

    @Test
    fun shortFavoriteListWrapsContentInsteadOfPaintingWholePage() {
        val viewModel = FavoritesViewModel(seededFavoritesRepository())
        composeRule.setContent {
            RedCodeTheme {
                Box(Modifier.size(320.dp, 480.dp)) {
                    FavoritesScreen(viewModel, onBack = {}, onOpenFavorite = {})
                }
            }
        }
        waitForTag("favorite-seed-1")
        val card = composeRule.onNodeWithTag("favorites-list").getUnclippedBoundsInRoot()
        assertTrue("短收藏卡片不应铺满剩余页面", card.bottom - card.top < 200.dp)
        composeRule.onNodeWithTag("favorite-remove-seed-1").assertIsDisplayed()
    }

    @Test
    fun longFavoriteListStillScrollsAndOpensLastMessage() {
        val instant = Instant.parse("2026-10-09T00:00:00Z")
        val favorites = (1..30).map {
            FavoriteMessage("favorite-$it", "room-general", "sender", "收藏内容 $it", "text", instant, instant)
        }
        val repository = object : ChatRepository by InMemoryChatRepository() {
            override suspend fun fetchFavorites(limit: Int, offset: Int) = favorites
        }
        val viewModel = FavoritesViewModel(repository)
        var opened: FavoriteMessage? = null
        composeRule.setContent {
            RedCodeTheme {
                Box(Modifier.size(320.dp, 480.dp)) {
                    FavoritesScreen(viewModel, onBack = {}, onOpenFavorite = { opened = it })
                }
            }
        }
        waitForTag("favorites-items")
        composeRule.onNodeWithTag("favorites-items").performScrollToNode(hasTestTag("favorite-favorite-30"))
        composeRule.onNodeWithTag("favorite-favorite-30").assertIsDisplayed().performClick()
        assertEquals("favorite-30", opened?.messageId)
    }

    @Test
    fun globalSearchTrendingChipRunsSearch() {
        val viewModel = GlobalSearchViewModel(InMemoryChatRepository())

        composeRule.setContent {
            RedCodeTheme {
                GlobalSearchScreen(viewModel = viewModel, chats = emptyList(), onBack = {}, onOpenChat = { _, _ -> })
            }
        }

        waitForTag("search-trending-Android")
        composeRule.onNodeWithTag("search-trending-Android").performClick()
        waitForTag("search-result-seed-1")
        composeRule.onNodeWithTag("search-result-seed-1").assertIsDisplayed()
    }

    @Test
    fun globalSearchManualSearchShowsEmptyState() {
        val viewModel = GlobalSearchViewModel(InMemoryChatRepository())

        composeRule.setContent {
            RedCodeTheme {
                GlobalSearchScreen(viewModel = viewModel, chats = emptyList(), onBack = {}, onOpenChat = { _, _ -> })
            }
        }

        // 011 T047：边输边搜（300ms 防抖），三段都为空时只显示一个“没有找到结果”。
        composeRule.onNode(hasSetTextAction() and hasAnyAncestor(hasTestTag("global-search-input")), useUnmergedTree = true).performTextInput("不存在的关键词XYZ")
        waitForTag("global-search-empty")
        composeRule.onNodeWithText("没有找到结果").assertIsDisplayed()
    }

    @Test
    fun globalSearchResultOpensChat() {
        val viewModel = GlobalSearchViewModel(InMemoryChatRepository())
        var opened: ChatSummary? = null
        var openedMessageId: String? = null

        composeRule.setContent {
            RedCodeTheme {
                GlobalSearchScreen(
                    viewModel = viewModel,
                    chats = emptyList(),
                    onBack = {},
                    onOpenChat = { summary, messageId ->
                        opened = summary
                        openedMessageId = messageId
                    },
                )
            }
        }

        // 聊天、联系人无结果时自动落到“消息”分段。
        composeRule.onNode(hasSetTextAction() and hasAnyAncestor(hasTestTag("global-search-input")), useUnmergedTree = true).performTextInput("迁移基座")
        waitForTag("search-result-seed-1")
        composeRule.onNodeWithTag("search-result-seed-1").performClick()
        composeRule.waitForIdle()

        assertEquals("room-general", opened?.roomId)
        assertEquals("RedCode 测试群", opened?.title)
        assertEquals("seed-1", openedMessageId)
    }

    @Test
    fun chatListSearchButtonOpensGlobalSearch() {
        var opened = false
        var groupOpened = false
        val viewModel = ChatListViewModel(InMemoryChatRepository())

        composeRule.setContent {
            RedCodeTheme {
                ChatListScreen(
                    viewModel = viewModel,
                    currentUserId = "local-owner",
                    accessToken = "token",
                    avatarCacheRepository = null,
                    onOpenChat = {},
                    onCreateGroup = { groupOpened = true },
                    onOpenGlobalSearch = { opened = true },
                )
            }
        }

        composeRule.onNodeWithTag("chat-list").assertIsDisplayed()
        composeRule.onNodeWithTag("chat-search").performClick()
        composeRule.waitForIdle()
        assertTrue(opened)
        composeRule.onNodeWithTag("chat-list-menu").performClick()
        composeRule.onNodeWithTag("chat-list-create-group").performClick()
        composeRule.waitForIdle()
        assertTrue(groupOpened)
    }

    @Test
    fun chatListTitleScanButtonOpensScanner() {
        var opened = false
        val viewModel = ChatListViewModel(InMemoryChatRepository())

        composeRule.setContent {
            RedCodeTheme {
                ChatListScreen(
                    viewModel = viewModel,
                    currentUserId = "local-owner",
                    accessToken = "token",
                    avatarCacheRepository = null,
                    onOpenChat = {},
                    onOpenScan = { opened = true },
                )
            }
        }

        composeRule.onNodeWithTag("chat-list-menu").performClick()
        composeRule.onNodeWithTag("chat-list-scan").performClick()
        composeRule.waitForIdle()
        assertTrue(opened)
    }

    @Test
    fun chatListFavoriteRoomIsFixedAtTop() {
        val repository =
            object : ChatRepository by InMemoryChatRepository() {
                override val chats: Flow<List<ChatSummary>> =
                    flowOf(
                        listOf(
                            ChatSummary(
                                roomId = "room-general",
                                title = "RedCode 测试群",
                                roomType = ChatRoomType.Group,
                                lastMessagePreview = "hi",
                                isPinned = true,
                                updatedAt = Instant.parse("2026-07-04T00:00:00Z"),
                            ),
                            ChatSummary(
                                roomId = "room-favorite",
                                title = "收藏夹",
                                roomType = ChatRoomType.Favorite,
                                lastMessagePreview = "",
                                updatedAt = Instant.EPOCH,
                            ),
                        ),
                    )
            }
        val viewModel = ChatListViewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                ChatListScreen(
                    viewModel = viewModel,
                    currentUserId = "local-owner",
                    accessToken = "token",
                    avatarCacheRepository = null,
                    onOpenChat = {},
                    onCreateGroup = {},
                    onOpenGlobalSearch = {},
                )
            }
        }

        waitForTag("chat-list-pinned-card")
        composeRule.onNodeWithTag("chat-section-favorite").assertDoesNotExist()
        composeRule.onNodeWithTag("chat-section-pinned").assertDoesNotExist()
        composeRule.onNodeWithTag("chat-section-recent").assertDoesNotExist()
        composeRule.onNodeWithTag("chat-row-room-favorite").assertIsDisplayed()
        val favoriteTop =
            composeRule.onNodeWithTag("chat-row-room-favorite").fetchSemanticsNode().boundsInRoot.top
        val pinnedTop =
            composeRule.onNodeWithTag("chat-row-room-general").fetchSemanticsNode().boundsInRoot.top
        assertTrue("收藏夹应位于置顶群聊之前", favoriteTop < pinnedTop)
    }

    private fun seededFavoritesRepository(): InMemoryChatRepository {
        val repository = InMemoryChatRepository()
        runBlocking { repository.favoriteMessage("room-general", "seed-1", favorite = true) }
        return repository
    }

    private fun favoriteChats(): List<ChatSummary> =
        listOf(
            ChatSummary(
                roomId = "room-general",
                title = "RedCode 测试群",
                roomType = com.redcode.im.androidapp.core.model.ChatRoomType.Group,
                lastMessagePreview = "原生 Android 迁移基座已就绪",
                updatedAt = java.time.Instant.parse("2026-07-04T00:00:00Z"),
            ),
        )

    private fun waitForTag(tag: String) {
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag(tag).assertExists() }.isSuccess
        }
    }
}
