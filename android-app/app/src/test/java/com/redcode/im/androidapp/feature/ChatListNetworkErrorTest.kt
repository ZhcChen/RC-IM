package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.feature.chat.ChatListViewModel
import com.redcode.im.androidapp.network.NetworkErrorKind
import java.io.IOException
import java.net.UnknownHostException
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ChatListNetworkErrorTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun offlineChatListLoad_exposesNetworkKindWithoutRawDnsText() =
        runTest {
            val viewModel = ChatListViewModel(OfflineChatRepository(IOException(RAW_DNS_MESSAGE, UnknownHostException("demo-api.example.com"))))
            advanceUntilIdle()

            val error = viewModel.errorMessage.value!!
            assertEquals(NetworkErrorKind.Connection, error.network?.kind)
            assertNull("原始 DNS 文本不得进入界面状态", error.message)
        }

    @Test
    fun businessFailure_keepsServerMessage() =
        runTest {
            val viewModel = ChatListViewModel(OfflineChatRepository(IllegalStateException("会话服务维护中")))
            advanceUntilIdle()

            val error = viewModel.errorMessage.value!!
            assertEquals("会话服务维护中", error.message)
            assertNull(error.network)
        }

    @Test
    fun chatActionFailures_surfaceErrorAndUnreadFailureAfterChatsLoad() =
        runTest {
            val failure = IllegalStateException("fallo")
            val repository =
                object : ChatRepository {
                    override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

                    override fun messages(roomId: String): Flow<List<ChatMessage>> = flowOf(emptyList())

                    override suspend fun refreshChats() = Unit

                    override suspend fun refreshUnreadCounts() = throw failure

                    override suspend fun refreshChatFolders() = throw failure

                    override suspend fun sendText(roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?): ChatMessage = error("not used")

                    override suspend fun markRead(roomId: String) = Unit

                    override suspend fun setChatPinned(roomId: String, pinned: Boolean) = throw failure

                    override suspend fun setChatMuted(roomId: String, muted: Boolean) = throw failure

                    override suspend fun setNotificationMode(roomId: String, mode: com.redcode.im.androidapp.core.model.ChatNotificationMode) = throw failure

                    override suspend fun setChatArchived(roomId: String, archived: Boolean) = throw failure
                }
            val viewModel = ChatListViewModel(repository)
            advanceUntilIdle()
            assertEquals("fallo", viewModel.errorMessage.value?.message)
            val chat = ChatSummary(roomId = "r1", title = "Grupo", roomType = com.redcode.im.androidapp.core.model.ChatRoomType.Group, lastMessagePreview = "", updatedAt = java.time.Instant.EPOCH)
            listOf<() -> Unit>(
                { viewModel.setChatPinned(chat, pinned = true) },
                { viewModel.toggleMuted(chat) },
                { viewModel.setNotificationMode(chat, com.redcode.im.androidapp.core.model.ChatNotificationMode.entries.first()) },
                { viewModel.archiveChat(chat) },
            ).forEach { action ->
                action()
                advanceUntilIdle()
                assertEquals("fallo", viewModel.errorMessage.value?.message)
            }
            viewModel.restoreArchivedChat()
            viewModel.dismissArchivedChat()
            advanceUntilIdle()
        }

    private class OfflineChatRepository(private val failure: Throwable) : ChatRepository {
        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = flowOf(emptyList())

        override suspend fun refreshChats() {
            throw failure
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
        const val RAW_DNS_MESSAGE = "HTTP GET https://demo-api.example.com/chats 失败 UnknownHostException: Unable to resolve host"
    }
}
