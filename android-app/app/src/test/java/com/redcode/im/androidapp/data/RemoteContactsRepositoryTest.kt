package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.FriendRequestStatus
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.contacts.BackendFriendRequest
import com.redcode.im.androidapp.data.contacts.BackendUser
import com.redcode.im.androidapp.data.contacts.FriendAPIEndpoint
import com.redcode.im.androidapp.data.contacts.HttpFriendRemoteDataSource
import com.redcode.im.androidapp.data.contacts.RemoteContactsRepository
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class RemoteContactsRepositoryTest {
    @Test
    fun friendEndpoint_buildsSearchAndRequestQueries() {
        assertEquals(
            "http://10.0.2.2:8010/users/search?keyword=alice+bob&limit=50",
            FriendAPIEndpoint.searchUsers("alice bob", limit = 99).url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/users/search?keyword=alice&limit=20",
            FriendAPIEndpoint.searchUsers(" alice ").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/friends/requests?direction=incoming&status=pending",
            FriendAPIEndpoint.friendRequests(direction = "incoming", status = "pending").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/friends/requests",
            FriendAPIEndpoint.friendRequests().url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/users/user-a",
            FriendAPIEndpoint.user("user-a").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(
            "http://10.0.2.2:8010/friends/user-a/remark",
            FriendAPIEndpoint.updateFriendRemark("user-a").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(HTTPMethod.PATCH, FriendAPIEndpoint.updateFriendRemark("user-a").method)
        assertEquals(
            "http://10.0.2.2:8010/friends/user-a",
            FriendAPIEndpoint.deleteFriend("user-a").url(RedCodeEnvironment.localEmulator()),
        )
        assertEquals(HTTPMethod.DELETE, FriendAPIEndpoint.deleteFriend("user-a").method)
    }

    @Test
    fun refreshAndSearch_useRemoteFriendEndpoints() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(200, """[{"id":"f-1","friend_remark":"Ali","user":{"id":"user-a","username":"alice","nickname":"Alice","avatar_object_key":"avatars/user-a/a.png"}}]"""),
                    HttpResponse(200, """[{"id":"user-b","username":"bob","nickname":"Bob","avatar_object_key":"avatars/user-b/b.png"}]"""),
                )
            val repository = repository(transport)

            repository.refreshContacts()
            val results = repository.search("bob")

            assertEquals("Ali", repository.contacts.value.single().displayName)
            assertEquals("Ali", repository.contacts.value.single().remark)
            assertEquals("avatars/user-a/a.png", repository.contacts.value.single().avatarObjectKey)
            assertEquals("Bob", results.single().displayName)
            assertEquals("avatars/user-b/b.png", results.single().avatarObjectKey)
            assertEquals("http://10.0.2.2:8010/friends", transport.requests[0].url)
            assertEquals("http://10.0.2.2:8010/users/search?keyword=bob&limit=20", transport.requests[1].url)
            assertEquals("Bearer access-token", transport.requests[1].headers["Authorization"])
        }

    @Test
    fun fetchUserRemarkAndDeleteFriend_useExpectedApis() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(200, """[{"id":"f-1","user":{"id":"user-a","username":"alice","nickname":"Alice","signature":"hi","status":"online"}}]"""),
                    HttpResponse(200, """{"id":"user-a","username":"alice","nickname":"Alice","signature":"hi","status":"online","avatar_object_key":"avatars/user-a/a.png"}"""),
                    HttpResponse(200, """{"remark":"Ali"}"""),
                    HttpResponse(200, """{"success":true,"message":"好友已删除"}"""),
                )
            val repository = repository(transport)

            repository.refreshContacts()
            val user = repository.fetchUser("user-a")
            repository.updateFriendRemark("user-a", " Ali ")

            assertEquals("Alice", user.displayName)
            assertEquals("hi", user.signature)
            assertEquals("online", user.status)
            assertEquals("Ali", repository.contacts.value.single().remark)
            repository.deleteFriend("user-a")
            assertEquals(emptyList<Any>(), repository.contacts.value)
            assertEquals("http://10.0.2.2:8010/users/user-a", transport.requests[1].url)
            assertEquals("""{"remark":"Ali"}""", transport.requests[2].body)
            assertEquals(HTTPMethod.PATCH, transport.requests[2].method)
            assertEquals("http://10.0.2.2:8010/friends/user-a/remark", transport.requests[2].url)
            assertEquals(HTTPMethod.DELETE, transport.requests[3].method)
            assertEquals("http://10.0.2.2:8010/friends/user-a", transport.requests[3].url)
            assertTrue(transport.requests.all { it.headers["Authorization"] == "Bearer access-token" })
        }

    @Test
    fun blankSearch_skipsNetwork() =
        runTest {
            val transport = QueueTransport()
            val dataSource = HttpFriendRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val results = dataSource.searchUsers("   ", token = "token")

            assertEquals(emptyList<Contact>(), results.map { it.toContact() })
            assertEquals(emptyList<HttpRequest>(), transport.requests)
        }

    @Test
    fun fetchAndDeclineFriendRequests_useExpectedEndpoints() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """[{"id":"req-1","requester":{"id":"user-b","username":"bob"},"addressee":{"id":"user-me","username":"me"},"status":"pending","is_incoming":true}]""",
                    ),
                    HttpResponse(
                        200,
                        """{"id":"req-1","requester":{"id":"user-b","username":"bob"},"addressee":{"id":"user-me","username":"me"},"status":"declined","is_incoming":true}""",
                    ),
                )
            val dataSource = HttpFriendRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val requests = dataSource.fetchFriendRequests(direction = "incoming", status = "pending", token = "token")
            val declined = dataSource.respondFriendRequest(requestId = "req-1", accept = false, token = "token")

            assertEquals(FriendRequestStatus.Pending, requests.single().toDomain().status)
            assertEquals(FriendRequestStatus.Declined, declined.toDomain().status)
            assertEquals("user-b", requests.single().toDomain().counterpartyUserId)
            assertEquals("http://10.0.2.2:8010/friends/requests?direction=incoming&status=pending", transport.requests[0].url)
            assertEquals("""{"action":"decline"}""", transport.requests[1].body)
        }

    @Test
    fun refreshFriendRequests_loadsIncomingAndOutgoingFullHistory() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """[{"id":"req-in","requester":{"id":"user-b","username":"bob"},"addressee":{"id":"user-me","username":"me"},"status":"pending","message":"hi","is_incoming":true}]""",
                    ),
                    HttpResponse(
                        200,
                        """[{"id":"req-out","requester":{"id":"user-me","username":"me"},"addressee":{"id":"user-c","username":"cici"},"status":"pending","is_incoming":false}]""",
                    ),
                )
            val repository = repository(transport)

            repository.refreshFriendRequests()

            assertEquals("bob", repository.incomingRequests.value.single().counterpartyDisplayName)
            assertEquals("hi", repository.incomingRequests.value.single().message)
            assertEquals("cici", repository.outgoingRequests.value.single().counterpartyDisplayName)
            assertEquals("http://10.0.2.2:8010/friends/requests?direction=incoming", transport.requests[0].url)
            assertEquals("http://10.0.2.2:8010/friends/requests?direction=outgoing", transport.requests[1].url)
        }

    @Test
    fun addContactAndEnsurePrivateChat_callFriendApis() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """{"id":"req-1","requester":{"id":"user-me","username":"me"},"addressee":{"id":"user-b","username":"bob"},"status":"pending","is_incoming":false}""",
                    ),
                    HttpResponse(200, """{"room_id":"room-private","room_name":"Bob"}"""),
                )
            val repository = repository(transport)

            repository.addLocalContact(Contact(userId = "user-b", accountName = "bob", displayName = "Bob"))
            val roomId = repository.ensurePrivateChat("user-b")

            assertEquals("room-private", roomId)
            assertEquals("user-b", repository.outgoingRequests.value.single().counterpartyUserId)
            assertEquals(HTTPMethod.POST, transport.requests[0].method)
            assertEquals("http://10.0.2.2:8010/friends/requests", transport.requests[0].url)
            assertEquals("""{"target_user_id":"user-b"}""", transport.requests[0].body)
            assertEquals("http://10.0.2.2:8010/friends/user-b/chat", transport.requests[1].url)
        }

    @Test
    fun respondFriendRequest_refreshesContactsWhenAccepted() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """[{"id":"req-1","requester":{"id":"user-b","username":"bob"},"addressee":{"id":"user-me","username":"me"},"status":"pending","is_incoming":true}]""",
                    ),
                    HttpResponse(200, "[]"),
                    HttpResponse(
                        200,
                        """{"id":"req-1","requester":{"id":"user-b","username":"bob"},"addressee":{"id":"user-me","username":"me"},"status":"accepted","is_incoming":true}""",
                    ),
                    HttpResponse(200, """[{"id":"f-1","user":{"id":"user-b","username":"bob","nickname":"Bob"}}]"""),
                )
            val repository = repository(transport)

            repository.refreshFriendRequests()
            repository.respondFriendRequest("req-1", accept = true)

            assertEquals("""{"action":"accept"}""", transport.requests[2].body)
            assertEquals("Bob", repository.contacts.value.single().displayName)
            val kept = repository.incomingRequests.value.single()
            assertEquals("req-1", kept.id)
            assertEquals(FriendRequestStatus.Accepted, kept.status)
        }

    @Test
    fun respondFriendRequest_keepsHandledIncomingRequestWhenDeclined() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """[{"id":"req-1","requester":{"id":"user-b","username":"bob"},"addressee":{"id":"user-me","username":"me"},"status":"pending","is_incoming":true}]""",
                    ),
                    HttpResponse(200, "[]"),
                    HttpResponse(
                        200,
                        """{"id":"req-1","requester":{"id":"user-b","username":"bob"},"addressee":{"id":"user-me","username":"me"},"status":"declined","is_incoming":true}""",
                    ),
                )
            val repository = repository(transport)

            repository.refreshFriendRequests()
            repository.respondFriendRequest("req-1", accept = false)

            val kept = repository.incomingRequests.value.single()
            assertEquals("req-1", kept.id)
            assertEquals(FriendRequestStatus.Declined, kept.status)
            assertEquals("""{"action":"decline"}""", transport.requests[2].body)
        }

    @Test
    fun withdrawFriendRequest_updatesOutgoingRequestToWithdrawn() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(200, "[]"),
                    HttpResponse(
                        200,
                        """[{"id":"req-1","requester":{"id":"user-me","username":"me"},"addressee":{"id":"user-b","username":"bob"},"status":"pending","is_incoming":false}]""",
                    ),
                    HttpResponse(
                        200,
                        """{"id":"req-1","requester":{"id":"user-me","username":"me"},"addressee":{"id":"user-b","username":"bob"},"status":"withdrawn","is_incoming":false}""",
                    ),
                )
            val repository = repository(transport)

            repository.refreshFriendRequests()
            repository.withdrawFriendRequest("req-1")

            val kept = repository.outgoingRequests.value.single()
            assertEquals("req-1", kept.id)
            assertEquals(FriendRequestStatus.Withdrawn, kept.status)
            assertEquals(HTTPMethod.POST, transport.requests[2].method)
            assertEquals("http://10.0.2.2:8010/friends/requests/req-1/withdraw", transport.requests[2].url)
        }

    @Test
    fun backendFriendRequest_mapsCounterpartyAndStatus() {
        val request =
            BackendFriendRequest(
                id = "req-1",
                requester = BackendUser(id = "user-a", username = "alice"),
                addressee = BackendUser(id = "user-b", nickname = "Bob"),
                status = "declined",
                isIncoming = false,
            ).toDomain()
        val accepted =
            BackendFriendRequest(
                id = "req-2",
                requester = BackendUser(id = "user-a", username = "alice"),
                addressee = BackendUser(id = "user-b", username = "bob"),
                status = "accepted",
                isIncoming = true,
            ).toDomain()
        val withdrawn =
            BackendFriendRequest(
                id = "req-3",
                requester = BackendUser(id = "user-a", username = "alice"),
                addressee = BackendUser(id = "user-b", username = "bob"),
                status = "withdrawn",
                isIncoming = false,
                createdAt = "2026-08-16T00:00:00Z",
                respondedAt = "2026-08-16T01:00:00Z",
            ).toDomain()

        assertEquals("user-b", request.counterpartyUserId)
        assertEquals("Bob", request.counterpartyDisplayName)
        assertEquals(false, request.isIncoming)
        assertEquals("user-a", accepted.counterpartyUserId)
        assertEquals(true, accepted.isIncoming)
        assertEquals(FriendRequestStatus.Declined, request.status)
        assertEquals(FriendRequestStatus.Accepted, accepted.status)
        assertEquals(FriendRequestStatus.Withdrawn, withdrawn.status)
        assertEquals("2026-08-16T00:00:00Z", withdrawn.createdAt)
        assertEquals("2026-08-16T01:00:00Z", withdrawn.respondedAt)
    }

    @Test
    fun missingToken_rejectsRemoteContactsOperations() =
        runTest {
            val repository =
                RemoteContactsRepository(
                    remoteDataSource = HttpFriendRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), QueueTransport())),
                    session = MutableStateFlow(null),
                )

            assertTrue(runCatching { repository.refreshContacts() }.exceptionOrNull() is IllegalStateException)
        }

    @Test
    fun blankToken_rejectsRemoteContactsOperations() =
        runTest {
            val repository =
                RemoteContactsRepository(
                    remoteDataSource = HttpFriendRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), QueueTransport())),
                    session =
                        MutableStateFlow(
                            session().copy(tokens = TokenPair(accessToken = " ", refreshToken = "refresh-token")),
                        ),
                )

            assertTrue(runCatching { repository.ensurePrivateChat("user-b") }.exceptionOrNull() is IllegalStateException)
        }

    private fun repository(transport: QueueTransport): RemoteContactsRepository =
        RemoteContactsRepository(
            remoteDataSource = HttpFriendRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
            session = MutableStateFlow(session()),
        )

    private fun session(): AuthSession =
        AuthSession(
            user = AuthUser(id = "user-me", accountName = "me", displayName = "Me"),
            tokens = TokenPair(accessToken = "access-token", refreshToken = "refresh-token"),
        )

    private class QueueTransport(
        vararg responses: HttpResponse,
    ) : HttpTransport {
        private val responses = ArrayDeque(responses.toList())
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }
}
