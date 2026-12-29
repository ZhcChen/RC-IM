package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.PrivacyPreferences
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.feature.settings.ChatSettingsViewModel
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ChatSettingsViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun load_readsAutoDownloadAndCacheSize() =
        runTest {
            val store =
                InMemoryUserPreferenceStore().apply {
                    setPrivacy(PrivacyPreferences(autoDownloadMedia = true))
                }
            val viewModel =
                ChatSettingsViewModel(
                    userPreferenceStore = store,
                    mediaCacheSize = { 2048L },
                    clearMediaCache = {},
                )

            viewModel.load()
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertTrue(state.autoDownloadMedia)
            assertEquals(2048L, state.cacheSizeBytes)
            assertFalse(state.isClearingCache)
            assertNull(state.cacheMessage)
            assertNull(state.cacheError)
        }

    @Test
    fun setAutoDownloadMedia_persistsPreference() =
        runTest {
            val store = InMemoryUserPreferenceStore()
            val viewModel =
                ChatSettingsViewModel(
                    userPreferenceStore = store,
                    mediaCacheSize = { 0L },
                    clearMediaCache = {},
                )

            viewModel.setAutoDownloadMedia(true)
            advanceUntilIdle()

            assertTrue(viewModel.uiState.value.autoDownloadMedia)
            assertTrue(store.privacy.first().autoDownloadMedia)

            viewModel.setAutoDownloadMedia(false)
            advanceUntilIdle()

            assertFalse(viewModel.uiState.value.autoDownloadMedia)
            assertFalse(store.privacy.first().autoDownloadMedia)
        }

    @Test
    fun clearCache_successRefreshesSizeAndShowsMessage() =
        runTest {
            val store = InMemoryUserPreferenceStore()
            var size = 4096L
            var cleared = false
            val viewModel =
                ChatSettingsViewModel(
                    userPreferenceStore = store,
                    mediaCacheSize = { size },
                    clearMediaCache = {
                        cleared = true
                        size = 0L
                    },
                )

            viewModel.load()
            advanceUntilIdle()
            assertEquals(4096L, viewModel.uiState.value.cacheSizeBytes)

            viewModel.clearCache()
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertTrue(cleared)
            assertFalse(state.isClearingCache)
            assertEquals(0L, state.cacheSizeBytes)
            assertEquals("缓存已清理", state.cacheMessage)
            assertNull(state.cacheError)
        }

    @Test
    fun clearCache_failureKeepsSizeAndShowsError() =
        runTest {
            val store = InMemoryUserPreferenceStore()
            val viewModel =
                ChatSettingsViewModel(
                    userPreferenceStore = store,
                    mediaCacheSize = { 128L },
                    clearMediaCache = { error("清理失败") },
                )

            viewModel.load()
            advanceUntilIdle()
            viewModel.clearCache()
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertFalse(state.isClearingCache)
            assertEquals(128L, state.cacheSizeBytes)
            assertEquals("清理失败", state.cacheError)
            assertNull(state.cacheMessage)
        }

    @Test
    fun clearCache_ignoresConcurrentCalls() =
        runTest {
            val store = InMemoryUserPreferenceStore()
            val gate = CompletableDeferred<Unit>()
            var clearCalls = 0
            val viewModel =
                ChatSettingsViewModel(
                    userPreferenceStore = store,
                    mediaCacheSize = { 0L },
                    clearMediaCache = {
                        clearCalls += 1
                        gate.await()
                    },
                )

            viewModel.clearCache()
            advanceUntilIdle()
            assertTrue(viewModel.uiState.value.isClearingCache)

            viewModel.clearCache()
            advanceUntilIdle()
            assertEquals(1, clearCalls)

            gate.complete(Unit)
            advanceUntilIdle()
            assertFalse(viewModel.uiState.value.isClearingCache)
        }
}
