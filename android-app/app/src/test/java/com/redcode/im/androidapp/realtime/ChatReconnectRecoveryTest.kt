package com.redcode.im.androidapp.realtime

import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ChatReconnectRecoveryTest {
    @Test fun initialAuthenticationIsSkippedAndReconnectMergesCurrentRoomAfterUnreadRefresh() = runTest {
        val calls = mutableListOf<String>()
        val repo = object : ChatRepository by InMemoryChatRepository() {
            override suspend fun refreshChats() { calls += "chats" }
            override suspend fun refreshUnreadCounts() { calls += "unread" }
            override suspend fun refreshUnreadCount(roomId: String) { calls += "unread:$roomId" }
            override suspend fun recoverRecentMessages(roomId: String) { calls += "messages:$roomId" }
            override suspend fun refreshChatFolders() { calls += "folders" }
        }
        val status = MutableStateFlow(WebSocketConnectionStatus.Authenticated)
        var active = "old-room"
        backgroundScope.launch { recoverChatOnReconnect(status, repo) { active } }
        runCurrent()
        assertTrue(calls.isEmpty())
        status.value = WebSocketConnectionStatus.Disconnected
        runCurrent()
        active = "current-room"
        status.value = WebSocketConnectionStatus.Authenticated
        runCurrent()
        // 011 T052（W7）：重连后同时补拉会话分组。
        assertEquals(listOf("unread:current-room", "messages:current-room", "chats", "unread", "folders"), calls)
        status.value = WebSocketConnectionStatus.Authenticated
        runCurrent()
        assertEquals(5, calls.size)
    }

    @Test fun everyAuthenticationNotifiesRepositoryBeforeRecovery() = runTest {
        val calls = mutableListOf<String>()
        val repo = object : ChatRepository by InMemoryChatRepository() {
            override fun onRealtimeAuthenticated() { calls += "authed" }
            override suspend fun recoverRecentMessages(roomId: String) { calls += "messages" }
        }
        val status = MutableStateFlow(WebSocketConnectionStatus.Authenticated)
        backgroundScope.launch { recoverChatOnReconnect(status, repo) { "room" } }
        runCurrent()
        assertEquals(listOf("authed"), calls)
        status.value = WebSocketConnectionStatus.Disconnected
        runCurrent()
        status.value = WebSocketConnectionStatus.Authenticated
        runCurrent()
        assertEquals(listOf("authed", "authed", "messages"), calls)
    }

    @Test fun failedSummaryDoesNotBlockMessageRecovery() = runTest {
        var recovered = false
        val repo = object : ChatRepository by InMemoryChatRepository() {
            override suspend fun refreshChats() { error("offline endpoint") }
            override suspend fun recoverRecentMessages(roomId: String) { recovered = true }
        }
        val status = MutableStateFlow(WebSocketConnectionStatus.Authenticated)
        backgroundScope.launch { recoverChatOnReconnect(status, repo) { "room" } }
        runCurrent()
        status.value = WebSocketConnectionStatus.Disconnected
        runCurrent()
        status.value = WebSocketConnectionStatus.Authenticated
        runCurrent()
        assertTrue(recovered)
    }

    @Test fun disconnectOrAccountScopeCancellationCancelsPendingRecovery() = runTest {
        for (accountChanged in listOf(false, true)) {
            val gate = CompletableDeferred<Unit>()
            var recovered = false
            val repo = object : ChatRepository by InMemoryChatRepository() {
                override suspend fun refreshUnreadCount(roomId: String) { gate.await() }
                override suspend fun recoverRecentMessages(roomId: String) { recovered = true }
            }
            val status = MutableStateFlow(WebSocketConnectionStatus.Authenticated)
            val job = backgroundScope.launch { recoverChatOnReconnect(status, repo) { "room" } }
            runCurrent()
            status.value = WebSocketConnectionStatus.Disconnected
            runCurrent()
            status.value = WebSocketConnectionStatus.Authenticated
            runCurrent()
            if (accountChanged) job.cancelAndJoin() else status.value = WebSocketConnectionStatus.Disconnected
            runCurrent()
            gate.complete(Unit)
            runCurrent()
            assertEquals(false, recovered)
            job.cancelAndJoin()
        }
    }
}
