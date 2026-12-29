package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.*
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.settings.SettingsRepository
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ChatClearPermissionTest {
    @get:Rule val mainDispatcherRule = MainDispatcherRule()
    private var clears = 0
    private var mode = "persist"
    private var owner: String? = "me"
    private var offline = false

    private fun model(type: ChatRoomType, knownSettings: Boolean = true): ChatDetailViewModel {
        val chats = object : ChatRepository by InMemoryChatRepository() {
            override val chats = flowOf(listOf(ChatSummary("room", "Room", type, "")))
            override suspend fun clearMessages(roomId: String): Long { clears++; return 1L }
        }
        val rooms = object : RoomRepository by InMemoryRoomRepository() {
            override suspend fun getRoom(roomId: String) = RoomInfo(roomId, "Room", ownerId = owner)
        }
        val settings = object : SettingsRepository by InMemorySettingsRepository() {
            override suspend fun refreshGeneralSettings(): AppSettings {
                if (offline) error("offline")
                return AppSettings(messageRuntime = MessageRuntimeSettings(serverStorageMode = mode))
            }
        }
        return ChatDetailViewModel(chats, "room", "me", "Me", roomRepository = rooms,
            settingsRepository = settings.takeIf { knownSettings })
    }

    @Test fun directDoesNotRequireGroupOwnership() = runTest {
        owner = null
        val model = model(ChatRoomType.Direct)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { model.uiState.collect() }
        advanceUntilIdle()
        assertTrue(model.uiState.value.canClearHistory)
        model.clearHistory()
        advanceUntilIdle()
        assertEquals(1, clears)
    }

    @Test fun finalExecutionRechecksOwnerAndCanRecover() = runTest {
        val model = model(ChatRoomType.Group)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { model.uiState.collect() }
        advanceUntilIdle()
        assertTrue(model.uiState.value.canClearHistory)
        owner = "someone-else"
        model.clearHistory()
        advanceUntilIdle()
        assertEquals(0, clears)
        assertFalse(model.uiState.value.canClearHistory)
        owner = "me"
        model.refreshClearHistoryPermission()
        advanceUntilIdle()
        assertTrue(model.uiState.value.canClearHistory)
        model.clearHistory()
        advanceUntilIdle()
        assertEquals(1, clears)
    }

    @Test fun relayUnknownAndFailedRuntimeAreClosed() = runTest {
        val model = model(ChatRoomType.Direct)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { model.uiState.collect() }
        advanceUntilIdle()
        mode = "relay_only"
        model.clearHistory()
        advanceUntilIdle()
        assertFalse(model.uiState.value.canClearHistory)
        mode = "persist"
        offline = true
        model.clearHistory()
        advanceUntilIdle()
        assertEquals(0, clears)
        assertFalse(model.uiState.value.canClearHistory)
        val unknown = model(ChatRoomType.Direct, knownSettings = false)
        unknown.clearHistory()
        advanceUntilIdle()
        assertEquals(0, clears)
    }
}
