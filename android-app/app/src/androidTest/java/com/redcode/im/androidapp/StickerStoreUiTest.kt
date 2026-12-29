package com.redcode.im.androidapp

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.runtime.remember
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextInput
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.data.emoji.InMemoryEmojiRepository
import com.redcode.im.androidapp.feature.stickers.MyStickersScreen
import com.redcode.im.androidapp.feature.stickers.MyStickersViewModel
import com.redcode.im.androidapp.feature.stickers.StickerPackDetailScreen
import com.redcode.im.androidapp.feature.stickers.StickerPackDetailViewModel
import com.redcode.im.androidapp.feature.stickers.StickerStoreScreen
import com.redcode.im.androidapp.feature.stickers.StickerStoreViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class StickerStoreUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun emptyCatalogueAndUnmatchedSearchHaveDifferentGuidance() {
        val viewModel = StickerStoreViewModel(InMemoryEmojiRepository(userPacks = emptyList(), availablePacks = emptyList()))
        composeRule.setContent {
            RedCodeTheme { StickerStoreScreen(viewModel = viewModel, onBack = {}, onOpenPack = {}) }
        }
        waitForTag("sticker-store-empty")
        composeRule.onNodeWithText("暂无可用贴纸包").assertIsDisplayed()
        composeRule.onNodeWithText("换个关键词试试。").assertDoesNotExist()
        composeRule.onNodeWithTag("sticker-search").performTextInput("missing")
        composeRule.waitUntil(5_000) { !viewModel.uiState.value.isLoading && viewModel.uiState.value.query == "missing" }
        composeRule.onNodeWithText("没有匹配的贴纸包").assertExists()
        composeRule.onNodeWithTag("sticker-search-clear").performClick()
        waitForTag("sticker-store-empty")
        composeRule.onNodeWithText("暂无可用贴纸包").assertExists()
    }

    @Test
    fun myStickersEmptyOpensStore() {
        var storeOpened = false
        val viewModel = MyStickersViewModel(emptyRepository())

        composeRule.setContent {
            RedCodeTheme {
                MyStickersScreen(
                    viewModel = viewModel,
                    onBack = {},
                    onOpenStore = { storeOpened = true },
                )
            }
        }

        waitForTag("my-stickers-empty")
        composeRule.onNodeWithText("还没有贴纸包").assertIsDisplayed()
        composeRule.onNodeWithTag("my-stickers-empty-store").performClick()
        composeRule.waitForIdle()
        assertTrue(storeOpened)
    }

    @Test
    fun myStickersRemovesPack() {
        val userPacks = listOf(pack("pack-1", "RedCode", "默认贴纸"))
        val viewModel = MyStickersViewModel(InMemoryEmojiRepository(userPacks = userPacks))
        var openedPack: String? = null

        composeRule.setContent {
            RedCodeTheme {
                MyStickersScreen(viewModel = viewModel, onBack = {}, onOpenStore = {}, onOpenPack = { openedPack = it })
            }
        }

        waitForTag("my-sticker-pack-1")
        composeRule.onNodeWithText("RedCode").assertIsDisplayed()
        composeRule.onNodeWithTag("my-sticker-pack-1").performClick()
        composeRule.waitForIdle()
        assertTrue(openedPack == "pack-1")
        composeRule.onNodeWithTag("my-sticker-remove-pack-1").performClick()
        waitForTag("my-stickers-empty")
        composeRule.onNodeWithText("还没有贴纸包").assertIsDisplayed()
    }

    @Test
    fun storeShowsAvailableAndTogglesPack() {
        val available =
            listOf(
                pack("pack-1", "RedCode", "默认贴纸"),
                pack("pack-2", "Design", "设计贴纸"),
            )
        val repository =
            InMemoryEmojiRepository(
                userPacks = listOf(pack("pack-1", "RedCode", "默认贴纸")),
                availablePacks = available,
            )
        val viewModel = StickerStoreViewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                StickerStoreScreen(viewModel = viewModel, onBack = {}, onOpenPack = {})
            }
        }

        waitForTag("sticker-pack-pack-1")
        composeRule.onNodeWithTag("sticker-pack-remove-pack-1").assertIsDisplayed()
        composeRule.onNodeWithTag("sticker-pack-add-pack-2").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("sticker-pack-remove-pack-2").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("sticker-pack-remove-pack-2").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("sticker-pack-add-pack-2").assertExists() }.isSuccess
        }
    }

    @Test
    fun storeSearchFiltersAndOpensDetail() {
        val available =
            listOf(
                pack("pack-1", "RedCode", "默认贴纸"),
                pack("pack-2", "Design", "设计贴纸"),
            )
        val viewModel = StickerStoreViewModel(InMemoryEmojiRepository(availablePacks = available))
        var openedPackId: String? = null

        composeRule.setContent {
            RedCodeTheme {
                StickerStoreScreen(viewModel = viewModel, onBack = {}, onOpenPack = { openedPackId = it })
            }
        }

        waitForTag("sticker-pack-pack-1")
        composeRule.onNodeWithTag("sticker-search").performTextInput("design")
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("sticker-pack-pack-2").assertExists() }.isSuccess
        }
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("sticker-pack-pack-1").assertDoesNotExist() }.isSuccess
        }
        composeRule.onNodeWithTag("sticker-pack-pack-2").performClick()
        composeRule.waitForIdle()
        assertEquals("pack-2", openedPackId)
    }

    @Test
    fun detailAddsThenRemovesPack() {
        val available =
            listOf(
                pack(
                    id = "pack-1",
                    name = "RedCode",
                    description = "默认贴纸",
                    items = listOf(StickerItem(id = "sticker-1", label = "OK", imageObjectKey = "emoji-items/ok.gif")),
                ),
            )
        val repository = InMemoryEmojiRepository(userPacks = emptyList(), availablePacks = available)
        val viewModel = StickerPackDetailViewModel(repository, "pack-1")

        composeRule.setContent {
            RedCodeTheme {
                StickerPackDetailScreen(viewModel = viewModel, onBack = {})
            }
        }

        waitForTag("sticker-pack-detail-name")
        composeRule.onNodeWithText("RedCode").assertIsDisplayed()
        composeRule.onNodeWithTag("sticker-pack-detail-add").performClick()
        waitForTag("sticker-pack-detail-grid")
        composeRule.onNodeWithText("OK").assertIsDisplayed()

        composeRule.onNodeWithTag("sticker-pack-detail-remove").performClick()
        waitForTag("sticker-pack-detail-boundary")
        composeRule.onNodeWithText("添加后可查看和使用套装中的贴纸。").assertIsDisplayed()
    }

    @Test
    fun settingsOpensMyStickers() {
        val myStickersViewModel = MyStickersViewModel(emptyRepository())

        composeRule.setContent {
            var stickersOpened by remember { mutableStateOf(false) }
            RedCodeTheme {
                if (stickersOpened) {
                    MyStickersScreen(
                        viewModel = myStickersViewModel,
                        onBack = { stickersOpened = false },
                        onOpenStore = {},
                    )
                } else {
                    V4SettingsTestHost(
                        V4SettingsTestDeps(),
                        onOpenMyStickers = { stickersOpened = true },
                        withTheme = false,
                    )
                }
            }
        }

        composeRule.onNodeWithTag("settings-stickers").performScrollTo().performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("my-stickers-screen").assertIsDisplayed()
    }

    private fun emptyRepository(): InMemoryEmojiRepository =
        InMemoryEmojiRepository(
            userPacks = emptyList(),
            availablePacks =
                listOf(
                    pack("pack-1", "RedCode", "默认贴纸"),
                ),
        )

    private fun pack(
        id: String,
        name: String,
        description: String,
        items: List<StickerItem> = emptyList(),
    ): StickerPack =
        StickerPack(
            id = id,
            name = name,
            items = items,
            description = description,
        )

    private fun waitForTag(tag: String) {
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag(tag).assertExists() }.isSuccess
        }
    }
}
