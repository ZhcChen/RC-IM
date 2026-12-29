package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.chat.ChatAPIEndpoint
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.data.chat.MessageUnavailableException
import com.redcode.im.androidapp.data.chat.RemoteChatRepository
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class PinnedMessagesEndpointTest {
    private val pinnedJson =
        """
        [
          {"id":"p2","room_id":"room-1","sender_id":"u1","sender_username":"alice","sender_nickname":"Alice",
           "content":"Línea uno\nLínea dos con un texto bastante largo que no se debe recortar",
           "created_at":"2026-11-10T08:00:00Z","is_pinned":true,"pinned_at":"2026-11-14T06:00:00Z","pinned_by":"u9"},
          {"id":"p1","room_id":"room-1","sender_id":"u2","sender_username":"bob","content":"[图片]",
           "message_type":"rich","created_at":"2026-11-01T08:00:00Z","is_pinned":true,"pinned_at":"2026-11-12T06:00:00Z",
           "parts":[{"position":0,"part_type":"image","attachment":{"key":"messages/room-1/a.jpg","name":"a.jpg"}}]}
        ]
        """.trimIndent()

    @Test
    fun pinnedEndpoint_parsesFullMessagesNewestPinFirst() =
        runTest {
            val transport = QueueTransport(HttpResponse(200, pinnedJson))
            val source = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val pinned = source.fetchPinnedMessages("room-1", "token").orEmpty()

            val request = transport.requests.single()
            assertEquals(HTTPMethod.GET, request.method)
            assertTrue(request.url.endsWith("/rooms/room-1/pinned-messages"))
            assertEquals("Bearer token", request.headers["Authorization"])
            assertEquals(listOf("p2", "p1"), pinned.map { it.id })
            assertTrue(pinned.first().content.endsWith("que no se debe recortar"))
            assertEquals("2026-11-14T06:00:00Z", pinned.first().pinnedAt)
            assertEquals("image", pinned.last().parts.single().partType)
        }

    @Test
    fun pinnedEndpoint_404FromOldServerMeansUnsupported() =
        runTest {
            val transport = QueueTransport(HttpResponse(404, """{"error":"Not Found"}"""))
            val source = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            assertNull(source.fetchPinnedMessages("room-1", "token"))
        }

    @Test
    fun pinnedEndpoint_otherErrorsAreNotMistakenForUnsupported() =
        runTest {
            val transport = QueueTransport(HttpResponse(403, """{"error":"forbidden"}"""))
            val source = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val failure = runCatching { source.fetchPinnedMessages("room-1", "token") }.exceptionOrNull()
            assertTrue(failure is NetworkFailure && failure.statusCode == 403)
        }

    @Test
    fun aroundEndpoint_buildsQueryAndRepositoryReturnsOldestFirst() =
        runTest {
            val page =
                """
                [
                  {"id":"n1","room_id":"room-1","sender_id":"u1","content":"después","created_at":"2026-11-10T08:00:02Z"},
                  {"id":"t","room_id":"room-1","sender_id":"u1","content":"objetivo","created_at":"2026-11-10T08:00:01Z","is_pinned":true},
                  {"id":"o1","room_id":"room-1","sender_id":"u1","content":"antes","created_at":"2026-11-10T08:00:00Z"}
                ]
                """.trimIndent()
            val transport = QueueTransport(HttpResponse(200, page))
            val repository =
                RemoteChatRepository(
                    remoteDataSource = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
                    session = MutableStateFlow(session()),
                )

            val context = repository.fetchMessageContext("room-1", "t", limit = 40)

            val url = transport.requests.single().url
            assertTrue(url.contains("/rooms/room-1/messages?"))
            assertTrue(url.contains("around_id=t"))
            assertTrue(url.contains("limit=40"))
            assertTrue(!url.contains("before_id") && !url.contains("since_id"))
            assertEquals(listOf("o1", "t", "n1"), context.map { it.id })
            // 上下文不写入仓库消息流。
            assertTrue(repository.messages("room-1").first().isEmpty())
        }

    @Test
    fun aroundEndpoint_404MapsToMessageUnavailable() =
        runTest {
            val transport = QueueTransport(HttpResponse(404, """{"error":"消息不存在"}"""))
            val repository =
                RemoteChatRepository(
                    remoteDataSource = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
                    session = MutableStateFlow(session()),
                )

            val failure = runCatching { repository.fetchMessageContext("room-1", "gone") }.exceptionOrNull()
            assertTrue(failure is MessageUnavailableException)
            assertEquals("gone", (failure as MessageUnavailableException).messageId)
        }

    @Test
    fun messagesEndpoint_omitsAroundIdByDefault() {
        val endpoint = ChatAPIEndpoint.messages("room-1", limit = 30, sinceId = "x")
        assertTrue(endpoint.path.contains("since_id=x"))
        assertTrue(!endpoint.path.contains("around_id"))
    }

    private fun session(): AuthSession =
        AuthSession(
            user = AuthUser(id = "me", accountName = "me", displayName = "Me"),
            tokens = TokenPair(accessToken = "token", refreshToken = "refresh"),
        )

    private class QueueTransport(vararg responses: HttpResponse) : HttpTransport {
        private val responses = ArrayDeque(responses.toList())
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }
}
