package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.data.emoji.EmojiRepository
import com.redcode.im.androidapp.data.emoji.InMemoryEmojiRepository
import com.redcode.im.androidapp.feature.stickers.MyStickersViewModel
import com.redcode.im.androidapp.feature.stickers.StickerPackDetailViewModel
import com.redcode.im.androidapp.feature.stickers.StickerStoreViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class StickerViewModelsTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun myStickers_loadSuccessAndRemove() =
        runTest {
            val repository = InMemoryEmojiRepository(userPacks = listOf(pack("pack-1", "RedCode")))
            val viewModel = MyStickersViewModel(repository)
            advanceUntilIdle()

            assertEquals("pack-1", viewModel.uiState.value.packs.single().id)

            viewModel.removePack(viewModel.uiState.value.packs.single())
            advanceUntilIdle()

            assertTrue(viewModel.uiState.value.packs.isEmpty())
            assertEquals("贴纸包已移除", viewModel.uiState.value.operationMessage)
        }

    @Test
    fun myStickers_loadFailureAndRemoveFailure() =
        runTest {
            val loadRepository = FailingStickerRepository()
            loadRepository.failFetch = true
            val loadViewModel = MyStickersViewModel(loadRepository)
            advanceUntilIdle()
            assertEquals("贴纸加载失败", loadViewModel.uiState.value.errorMessage)

            loadRepository.failFetch = false
            loadRepository.failRemove = true
            loadViewModel.refresh()
            advanceUntilIdle()
            assertEquals(1, loadViewModel.uiState.value.packs.size)

            loadViewModel.removePack(loadViewModel.uiState.value.packs.single())
            advanceUntilIdle()

            assertEquals(1, loadViewModel.uiState.value.packs.size)
            assertEquals("移除失败，请重试", loadViewModel.uiState.value.errorMessage)
        }

    @Test
    fun store_loadsAvailableAndTogglesPack() =
        runTest {
            val available =
                listOf(
                    pack("pack-1", "RedCode", description = "默认贴纸"),
                    pack("pack-2", "Design", description = "设计贴纸"),
                )
            val repository =
                InMemoryEmojiRepository(
                    userPacks = listOf(pack("pack-1", "RedCode", description = "默认贴纸")),
                    availablePacks = available,
                )
            val viewModel = StickerStoreViewModel(repository)
            advanceUntilIdle()

            assertEquals(2, viewModel.uiState.value.packs.size)
            assertTrue(viewModel.uiState.value.packs.first { it.id == "pack-1" }.isAdded)
            assertFalse(viewModel.uiState.value.packs.first { it.id == "pack-2" }.isAdded)

            viewModel.togglePack(viewModel.uiState.value.packs.first { it.id == "pack-2" })
            advanceUntilIdle()
            assertTrue(viewModel.uiState.value.packs.first { it.id == "pack-2" }.isAdded)

            viewModel.togglePack(viewModel.uiState.value.packs.first { it.id == "pack-1" })
            advanceUntilIdle()
            assertFalse(viewModel.uiState.value.packs.first { it.id == "pack-1" }.isAdded)
        }

    @Test
    fun store_searchFiltersAndFailureKeepsState() =
        runTest {
            val available =
                listOf(
                    pack("pack-1", "RedCode", description = "默认贴纸"),
                    pack("pack-2", "Design", description = "设计贴纸"),
                )
            val repository =
                InMemoryEmojiRepository(
                    userPacks = emptyList(),
                    availablePacks = available,
                )
            val viewModel = StickerStoreViewModel(repository)
            advanceUntilIdle()

            viewModel.onQueryChange("design")
            advanceUntilIdle()
            assertEquals(listOf("pack-2"), viewModel.uiState.value.packs.map { it.id })

            val failing =
                FailingStickerRepository(
                    delegate =
                        InMemoryEmojiRepository(
                            userPacks = emptyList(),
                            availablePacks = listOf(pack("pack-1", "RedCode", description = "默认贴纸")),
                        ),
                )
            failing.failAdd = true
            val failingViewModel = StickerStoreViewModel(failing)
            advanceUntilIdle()
            failingViewModel.togglePack(failingViewModel.uiState.value.packs.single())
            advanceUntilIdle()
            assertEquals("操作失败，请重试", failingViewModel.uiState.value.errorMessage)
            assertFalse(failingViewModel.uiState.value.packs.single().isAdded)
        }

    @Test
    fun detail_loadsSingleAndSuitePacks() =
        runTest {
            val suite =
                pack(
                    id = "suite-1",
                    name = "启动套装",
                    description = "套装",
                    isSuite = true,
                )
            val child =
                pack(
                    id = "child-1",
                    name = "启动",
                    suiteId = "suite-1",
                    items =
                        listOf(
                            StickerItem(id = "sticker-1", label = "OK", imageObjectKey = "emoji-items/ok.gif"),
                        ),
                )
            val repository =
                InMemoryEmojiRepository(
                    userPacks = listOf(suite, child),
                    availablePacks = listOf(suite),
                )
            val viewModel = StickerPackDetailViewModel(repository, "suite-1")
            advanceUntilIdle()

            assertTrue(viewModel.uiState.value.pack?.isSuite == true)
            assertTrue(viewModel.uiState.value.pack?.isAdded == true)
            assertEquals(listOf("sticker-1"), viewModel.uiState.value.pack?.items?.map { it.id })
        }

    @Test
    fun detail_notFoundAndToggleAdd() =
        runTest {
            val repository =
                InMemoryEmojiRepository(
                    userPacks = emptyList(),
                    availablePacks =
                        listOf(
                            pack(
                                id = "pack-1",
                                name = "RedCode",
                                items =
                                    listOf(
                                        StickerItem(id = "sticker-1", label = "OK", imageObjectKey = "emoji-items/ok.gif"),
                                    ),
                            ),
                        ),
                )
            val notFound = StickerPackDetailViewModel(repository, "missing")
            advanceUntilIdle()
            assertNull(notFound.uiState.value.pack)

            val viewModel = StickerPackDetailViewModel(repository, "pack-1")
            advanceUntilIdle()
            assertFalse(viewModel.uiState.value.pack?.isAdded == true)

            viewModel.togglePack()
            advanceUntilIdle()
            assertTrue(viewModel.uiState.value.pack?.isAdded == true)
            assertTrue(viewModel.uiState.value.pack?.items?.isNotEmpty() == true)
        }

    /** 011 T032 观察 O2：商店里添加贴纸包后，常驻的“我的贴纸”立即出现该包（修复前仍显示空列表）。 */
    @Test
    fun myStickers_refreshesAfterPackAddedInStoreOrDetail() =
        runTest {
            val available = listOf(pack("pack-1", "RedCode"), pack("pack-2", "Design"))
            val repository = InMemoryEmojiRepository(userPacks = emptyList(), availablePacks = available)
            val myStickers = MyStickersViewModel(repository)
            val store = StickerStoreViewModel(repository)
            advanceUntilIdle()
            assertTrue(myStickers.uiState.value.packs.isEmpty())

            store.togglePack(store.uiState.value.packs.first { it.id == "pack-1" })
            advanceUntilIdle()
            assertEquals(listOf("pack-1"), myStickers.uiState.value.packs.map { it.id })

            val detail = StickerPackDetailViewModel(repository, "pack-2")
            advanceUntilIdle()
            detail.togglePack()
            advanceUntilIdle()
            assertEquals(listOf("pack-1", "pack-2"), myStickers.uiState.value.packs.map { it.id })
            // 商店列表里的“已添加”状态也同步（详情页添加的包）。
            assertTrue(store.uiState.value.packs.single { it.id == "pack-2" }.isAdded)
            assertFalse(myStickers.uiState.value.isLoading)
        }

    @Test
    fun store_andDetailReflectRemovalFromMyStickers() =
        runTest {
            val available = listOf(pack("pack-1", "RedCode"))
            val repository = InMemoryEmojiRepository(userPacks = available, availablePacks = available)
            val myStickers = MyStickersViewModel(repository)
            val store = StickerStoreViewModel(repository)
            val detail = StickerPackDetailViewModel(repository, "pack-1")
            advanceUntilIdle()
            assertTrue(store.uiState.value.packs.single().isAdded)
            assertTrue(detail.uiState.value.pack!!.isAdded)

            myStickers.removePack(myStickers.uiState.value.packs.single())
            advanceUntilIdle()

            assertFalse(store.uiState.value.packs.single().isAdded)
            assertFalse(detail.uiState.value.pack!!.isAdded)
            assertEquals("贴纸包已移除", myStickers.uiState.value.operationMessage)
        }

    @Test
    fun store_silentRefreshFailureKeepsCurrentList() =
        runTest {
            val repository = FailingStickerRepository(InMemoryEmojiRepository(userPacks = emptyList(), availablePacks = listOf(pack("pack-1", "RedCode"))))
            val store = StickerStoreViewModel(repository)
            advanceUntilIdle()
            repository.failFetch = true

            store.togglePack(store.uiState.value.packs.single())
            advanceUntilIdle()

            // 自身切换成功即更新为“已添加”；随后的静默刷新失败不清空列表、不显示错误。
            assertTrue(store.uiState.value.packs.single().isAdded)
            assertNull(store.uiState.value.errorMessage)
        }

    private fun pack(
        id: String,
        name: String,
        description: String? = null,
        isSuite: Boolean = false,
        suiteId: String? = null,
        items: List<StickerItem> = emptyList(),
    ): StickerPack =
        StickerPack(
            id = id,
            name = name,
            items = items,
            description = description,
            isSuite = isSuite,
            suiteId = suiteId,
        )

    private class FailingStickerRepository(
        private val delegate: InMemoryEmojiRepository = InMemoryEmojiRepository(),
    ) : EmojiRepository by delegate {
        var failFetch = false
        var failRemove = false
        var failAdd = false

        override suspend fun fetchMyStickers(): List<StickerPack> {
            if (failFetch) throw IllegalStateException("贴纸加载失败")
            return delegate.fetchMyStickers()
        }

        override suspend fun fetchAvailablePacks(): List<StickerPack> {
            if (failFetch) throw IllegalStateException("贴纸商店加载失败")
            return delegate.fetchAvailablePacks()
        }

        override suspend fun removePack(packId: String) {
            if (failRemove) throw IllegalStateException("移除失败，请重试")
            return delegate.removePack(packId)
        }

        override suspend fun addPack(packId: String, isSuite: Boolean) {
            if (failAdd) throw IllegalStateException("操作失败，请重试")
            return delegate.addPack(packId, isSuite)
        }
    }
}
