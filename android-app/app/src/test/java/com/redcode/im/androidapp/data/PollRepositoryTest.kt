package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.*
import com.redcode.im.androidapp.data.polls.*
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.network.*
import com.redcode.im.androidapp.persistence.ChatMessageEntity
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.*
import org.junit.Assert.*
import org.junit.Test

class PollRepositoryTest {
    @Test fun requestsUseAuthenticatedPollContractAndRestoreMySelection() = runTest {
        val requests = mutableListOf<HttpRequest>()
        val json = """{"poll":{"id":"p","room_id":"r","creator_id":"u","question":"Q","multiple":false},"options":[{"id":"a","label":"A","position":0,"vote_count":3}],"my_option_ids":["a"]}"""
        val transport = object : HttpTransport { override suspend fun execute(request: HttpRequest): HttpResponse { requests += request; return HttpResponse(200, json) } }
        val session = MutableStateFlow<AuthSession?>(AuthSession(AuthUser("u", "user", "User"), TokenPair("token", "refresh")))
        val repo = HttpPollRepository(APIClient(RedCodeEnvironment("http://localhost", "ws://localhost/ws"), transport), session)
        assertEquals(listOf("a"), repo.create("r", " Q ", listOf(" A ", "B"), true).myOptionIds)
        repo.get("p"); repo.vote("p", listOf("a")); repo.clear("p"); repo.close("p")
        assertEquals(listOf("POST /polls", "GET /polls/p", "POST /polls/p/vote", "DELETE /polls/p/vote", "DELETE /polls/p"), requests.map { "${it.method} ${java.net.URI(it.url).path}" })
        assertTrue(requests.all { it.headers["Authorization"] == "Bearer token" })
        val body = Json.parseToJsonElement(requests.first().body!!).jsonObject
        assertEquals("Q", body["question"]!!.jsonPrimitive.content)
        assertEquals("A", body["options"]!!.jsonArray.first().jsonPrimitive.content)
        assertEquals(3L, repo.revision.value)
        session.value = null
        assertTrue(runCatching { repo.get("p") }.isFailure)
    }
    @Test fun pollMetadataSurvivesHistoryAndLocalDatabaseRoundTrip() {
        val backend = Json { ignoreUnknownKeys = true }.decodeFromString<BackendChatMessage>("""{"id":"m","room_id":"r","sender_id":"u","content":"Q","parts":[{"position":0,"part_type":"text","text":"Q","extra":{"poll_id":"p"}}]}""")
        val message = backend.toDomain()
        assertEquals("p", message.pollId)
        assertEquals("p", ChatMessageEntity.fromDomain(message).toDomain().pollId)
    }
}
