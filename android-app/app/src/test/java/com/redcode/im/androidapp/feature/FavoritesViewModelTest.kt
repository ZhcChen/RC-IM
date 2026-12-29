package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.FavoriteMessage
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.feature.chat.FavoritesViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class FavoritesViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun load_successExposesFavorites() =
        runTest {
            val repository = InMemoryChatRepository()
            repository.favoriteMessage("room-general", "seed-1", favorite = true)
            val viewModel = FavoritesViewModel(repository)
            advanceUntilIdle()

            val favorites = viewModel.uiState.value.favorites
            assertEquals(1, favorites.size)
            assertEquals("seed-1", favorites.single().messageId)
            assertEquals("原生 Android 迁移基座已就绪", favorites.single().content)
            assertNull(viewModel.uiState.value.errorMessage)
        }

    @Test
    fun load_failureShowsError() =
        runTest {
            val viewModel = FavoritesViewModel(FailingLoadRepository("收藏加载失败"))
            advanceUntilIdle()

            assertTrue(viewModel.uiState.value.favorites.isEmpty())
            assertEquals("收藏加载失败", viewModel.uiState.value.errorMessage)
        }

    @Test
    fun removeFavorite_successRemovesFromList() =
        runTest {
            val repository = InMemoryChatRepository()
            repository.favoriteMessage("room-general", "seed-1", favorite = true)
            val viewModel = FavoritesViewModel(repository)
            advanceUntilIdle()
            val favorite = viewModel.uiState.value.favorites.single()

            viewModel.removeFavorite(favorite)
            advanceUntilIdle()

            assertTrue(viewModel.uiState.value.favorites.isEmpty())
            assertNull(viewModel.uiState.value.removalError)
            assertTrue(viewModel.uiState.value.removingIds.isEmpty())
        }

    @Test
    fun removeFavorite_failureKeepsListAndShowsError() =
        runTest {
            val delegate = InMemoryChatRepository()
            val repository = FailingFavoriteMutationRepository(delegate)
            delegate.favoriteMessage("room-general", "seed-1", favorite = true)
            val viewModel = FavoritesViewModel(repository)
            advanceUntilIdle()
            val favorite = viewModel.uiState.value.favorites.single()

            viewModel.removeFavorite(favorite)
            advanceUntilIdle()

            assertEquals(1, viewModel.uiState.value.favorites.size)
            assertEquals("取消收藏失败，请重试", viewModel.uiState.value.removalError)
            assertTrue(viewModel.uiState.value.removingIds.isEmpty())
        }

    @Test
    fun refresh_afterFailureCanReload() =
        runTest {
            val delegate = InMemoryChatRepository()
            val repository = FailingOnceFavoritesRepository(delegate)
            delegate.favoriteMessage("room-general", "seed-1", favorite = true)
            val viewModel = FavoritesViewModel(repository)
            advanceUntilIdle()
            assertEquals("收藏加载失败", viewModel.uiState.value.errorMessage)

            repository.fail = false
            viewModel.refresh()
            advanceUntilIdle()

            assertEquals("seed-1", viewModel.uiState.value.favorites.single().messageId)
            assertNull(viewModel.uiState.value.errorMessage)
        }

    private class FailingLoadRepository(
        private val failureMessage: String,
    ) : ChatRepository by InMemoryChatRepository() {
        override suspend fun fetchFavorites(limit: Int, offset: Int): List<FavoriteMessage> {
            throw IllegalStateException(failureMessage)
        }
    }

    private class FailingFavoriteMutationRepository(
        private val delegate: InMemoryChatRepository,
    ) : ChatRepository by delegate {
        override suspend fun favoriteMessage(roomId: String, messageId: String, favorite: Boolean) {
            throw IllegalStateException("取消收藏失败，请重试")
        }
    }

    private class FailingOnceFavoritesRepository(
        private val delegate: InMemoryChatRepository = InMemoryChatRepository(),
    ) : ChatRepository by delegate {
        private val failureMessage = "收藏加载失败"
        var fail = true

        override suspend fun fetchFavorites(limit: Int, offset: Int): List<FavoriteMessage> {
            if (fail) throw IllegalStateException(failureMessage)
            return delegate.fetchFavorites(limit, offset)
        }
    }
}
