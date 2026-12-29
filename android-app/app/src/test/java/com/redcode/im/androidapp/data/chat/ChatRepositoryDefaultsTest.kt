package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageAttachment
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.flow.toList
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 没有服务端的仓库（离线预览、测试替身）沿用接口默认实现：都安全地什么也不做或返回空，
 * 会话分组管理（011 T030）的默认实现也不抛错，界面据此降级。
 */
class ChatRepositoryDefaultsTest {
    private class MinimalRepository : ChatRepository {
        val read = mutableListOf<String>()
        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = flowOf(emptyList())

        override suspend fun sendText(roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?): ChatMessage = error("unused")

        override suspend fun markRead(roomId: String) {
            read += roomId
        }
    }

    @Test
    fun defaultsAreSafeNoOps() =
        runTest {
            val repo = MinimalRepository()
            repo.recoverRecentMessages("r")
            repo.notifyPinnedMessagesChanged("r")
            assertTrue(repo.pinnedMessageChanges.toList().isEmpty())
            assertTrue(runCatching { repo.fetchMessageContext("r", "m") }.exceptionOrNull() is MessageUnavailableException)
            assertTrue(repo.fetchMessagesDetached("r", beforeId = "m").isEmpty())
            assertFalse(repo.uploadsEncrypted())
            assertTrue(runCatching { repo.reconcilePendingAttachment("r", "s", "m") }.isFailure)
            val attachment = MessageAttachment(key = "k")
            assertEquals(attachment, repo.downloadAndCacheAttachment("r", attachment))
            assertNull(repo.fetchAttachmentDownloadUrl("r", "k"))
            assertNull(repo.resendMessage("m"))
            repo.setChatPinned("r", true)
            repo.setChatMuted("r", true)
            repo.setNotificationMode("r", ChatNotificationMode.Muted)
            assertNull(repo.deleteMessage("r", "m"))
            assertNull(repo.recallMessageAsManager("r", "m"))
            assertNull(repo.editMessage("r", "m", "x"))
            assertNull(repo.setMessagePinned("r", "m", true))
            assertTrue(repo.setReaction("r", "m", "like", true).isEmpty())
            repo.setChatArchived("r", true)
            repo.deleteChat("r")
            assertTrue(repo.archivedChats.first().isEmpty())
            assertEquals(DEFAULT_CHAT_FOLDER_LIMIT, repo.chatFolderLimit.first())
            repo.applyChatFolderChanges(listOf(ChatFolder(id = "f", name = "F")))
            repo.replaceChatFolders(emptyList())
            assertTrue(repo.chatFolders.first().isEmpty())
            assertNull(repo.chatV4ApiSupported.first())
            repo.setChatMarkedUnread("r", true)
            repo.markChatRead("r2")
            assertEquals(listOf("r2"), repo.read)
            repo.markAllChatsRead()
            assertEquals(0L, repo.clearMessages("r"))
            assertNull(repo.forwardMessage("r", "m"))
            assertTrue(repo.fetchMessageReads("r", "m").isEmpty())
            repo.favoriteMessage("r", "m", true)
            assertTrue(repo.fetchFavorites().isEmpty())
            assertTrue(repo.searchMessagesGlobal("q").isEmpty())
            assertTrue(repo.searchSuggestions("q").isEmpty())
            assertTrue(repo.fetchTrendingKeywords().isEmpty())
            repo.clearLocalState()
        }

    @Test
    fun inMemoryRepository_editsPinsReactsForwardsAndClears() =
        runTest {
            val repo = InMemoryChatRepository()
            val edited = repo.editMessage("room-general", "seed-1", "  hola  ")
            assertEquals("hola", edited?.text)
            assertEquals(true, edited?.isEdited)
            assertTrue(runCatching { repo.editMessage("room-general", "seed-1", " ") }.isFailure)
            assertEquals(true, repo.setMessagePinned("room-general", "seed-1", true)?.isPinned)
            assertEquals(null, repo.setMessagePinned("room-general", "seed-1", false)?.pinnedAt)
            assertEquals(1L, repo.setReaction("room-general", "seed-1", "like", true).single().count)
            assertEquals(1L, repo.setReaction("room-general", "seed-1", "like", true).single().count)
            assertTrue(repo.setReaction("room-general", "seed-1", "like", false).isEmpty())
            assertTrue(repo.setReaction("room-general", "missing", "like", true).isEmpty())
            val forwarded = repo.forwardMessage("room-other", "seed-1")
            assertEquals("room-other", forwarded?.roomId)
            assertNull(repo.forwardMessage("room-other", "missing"))
            assertTrue(repo.searchMessages("room-general", "hola").isNotEmpty())
            assertEquals(true, repo.deleteMessage("room-general", "seed-1")?.isDeleted)
            assertTrue(repo.fetchMessageReads("room-general", "seed-1").isEmpty())
            repo.clearLocalState()
            assertTrue(repo.chats.first().isEmpty())
        }
}
