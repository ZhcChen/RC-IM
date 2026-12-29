package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class MessageForwardLoadingTest {
    @get:Rule val mainDispatcherRule = MainDispatcherRule()

    @Test fun emptyResultFinishesLoading() = runTest {
        val repository = object : ChatRepository by InMemoryChatRepository() {
            override val chats = flowOf(emptyList<ChatSummary>())
            override suspend fun refreshChats() = Unit
        }
        val model = MessageForwardViewModel(repository, "source", "message", "preview")
        advanceUntilIdle()
        assertFalse(model.uiState.value.isLoading)
        assertTrue(model.uiState.value.filteredChats.isEmpty())
        assertNull(model.uiState.value.loadError)
    }

    @Test fun failedLoadSurvivesQueryAndRetryRecovers() = runTest {
        var fail = true
        val repository = object : ChatRepository by InMemoryChatRepository() {
            override val chats = flowOf(emptyList<ChatSummary>())
            override suspend fun refreshChats() { if (fail) error("offline") }
        }
        val model = MessageForwardViewModel(repository, "source", "message", "preview")
        advanceUntilIdle()
        model.onQueryChange("other")
        assertEquals("offline", model.uiState.value.loadError)
        assertFalse(model.uiState.value.isLoading)
        fail = false
        model.loadTargets()
        advanceUntilIdle()
        assertNull(model.uiState.value.loadError)
        assertFalse(model.uiState.value.isLoading)
    }
}
