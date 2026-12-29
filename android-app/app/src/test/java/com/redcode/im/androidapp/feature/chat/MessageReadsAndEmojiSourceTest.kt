package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.emoji.HttpEmojiRemoteDataSource
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.NetworkFailure
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** 已读名单（v3 已读详情页的 ViewModel，v4 已读详情沿用其数据）与贴纸包 HTTP 数据源的映射。 */
@OptIn(ExperimentalCoroutinesApi::class)
class MessageReadsAndEmojiSourceTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private fun members(vararg ids: String) = ids.map { RoomMember(userId = it, username = "acc-$it") }

    @Test
    fun readsSplitIntoReadAndUnreadExcludingSender() = runTest {
        var fail = false
        val chat =
            object : ChatRepository by InMemoryChatRepository() {
                override suspend fun fetchMessageReads(roomId: String, messageId: String): List<MessageReadInfo> {
                    if (fail) throw NetworkFailure(statusCode = 500, message = "boom")
                    return listOf(MessageReadInfo(userId = "u2", username = "acc-u2", readAt = Instant.EPOCH))
                }
            }
        val rooms =
            object : RoomRepository by InMemoryRoomRepository() {
                override suspend fun refreshMembers(roomId: String): List<RoomMember> = members("sender", "u2", "u3")
            }
        val vm = MessageReadsViewModel(chat, rooms, roomId = "r", messageId = "m", senderId = "sender")
        advanceUntilIdle()
        val state = vm.uiState.value
        assertEquals(setOf("u2"), state.readUserIds)
        assertEquals(listOf("u3"), state.unreadMembers.map { it.userId })
        assertFalse(state.isLoading)
        vm.setTab(MessageReadsTab.Unread)
        assertEquals(MessageReadsTab.Unread, vm.uiState.value.tab)
        fail = true
        vm.refresh()
        advanceUntilIdle()
        assertTrue(vm.uiState.value.errorMessage != null)
    }

    @Test
    fun emojiDataSourceMapsPacksAndDownloadUrl() = runTest {
        val requests = mutableListOf<HttpRequest>()
        val pack = """{"id":"p","name":"Caritas"}"""
        val withItems = """{"pack":$pack,"items":[{"id":"i2","pack_id":"p","image_url":"https://x/2.png","sort_order":2},{"id":"i1","pack_id":"p","image_url":"https://x/1.gif","sort_order":1}]}"""
        val transport =
            object : HttpTransport {
                override suspend fun execute(request: HttpRequest): HttpResponse {
                    requests += request
                    return when {
                        request.url.contains("download") && request.url.contains("missing") -> HttpResponse(200, """{"success":false}""")
                        request.url.contains("download") -> HttpResponse(200, """{"success":true,"download_url":"https://cdn/x.png"}""")
                        request.method != HTTPMethod.GET -> HttpResponse(200, "{}")
                        request.url.contains("suite") || request.url.contains("/my") -> HttpResponse(200, "[$withItems]")
                        else -> HttpResponse(200, "[$pack]")
                    }
                }
            }
        val source = HttpEmojiRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))
        val mine = source.fetchMyPacks("t")
        assertEquals(listOf("i1", "i2"), mine.single().items.map { it.id })
        assertEquals("p", source.fetchAvailablePacks("t").single().id)
        assertEquals("p", source.searchPacks("t", "cari").single().id)
        assertEquals(2, source.fetchSuitePacks("t", "s1").single().items.size)
        source.addUserPack("t", "p")
        source.addUserSuite("t", "s1")
        source.removeUserPack("t", "p")
        assertEquals("https://cdn/x.png", source.fetchDownloadUrl("emoji/x.png", "t", 600))
        assertNull(source.fetchDownloadUrl("emoji/missing.png", "t", 600))
        assertTrue(requests.any { it.method == HTTPMethod.DELETE })
    }
}
