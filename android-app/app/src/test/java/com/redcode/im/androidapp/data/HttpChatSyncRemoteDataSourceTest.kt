package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.BackendChatSummary
import com.redcode.im.androidapp.data.chat.ChatAPIEndpoint
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.RecordingTransport
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 017 T018：`messages/sync` 请求与解析、`room_seq` / `latest_seq` 字段、旧服务端（404 / 缺字段）回退。 */
class HttpChatSyncRemoteDataSourceTest {
    private val json = Json { ignoreUnknownKeys = true }
    private val env = RedCodeEnvironment.localEmulator()

    private fun source(response: HttpResponse): Pair<HttpChatRemoteDataSource, RecordingTransport> {
        val transport = RecordingTransport(response)
        return HttpChatRemoteDataSource(APIClient(env, transport)) to transport
    }

    @Test
    fun syncEndpoint_usesAfterSeqAndClampedLimit() {
        val endpoint = ChatAPIEndpoint.syncMessages("room-1", afterSeq = 42, limit = 999)
        assertEquals(HTTPMethod.GET, endpoint.method)
        assertEquals("http://10.0.2.2:8010/rooms/room-1/messages/sync?after_seq=42&limit=200", endpoint.url(env))
        assertTrue(ChatAPIEndpoint.syncMessages("room-1", afterSeq = -3, limit = 0).url(env).endsWith("after_seq=0&limit=1"))
    }

    @Test
    fun sync_parsesMessagesThroughSeqAndLatestSeq() =
        runTest {
            val (dataSource, transport) =
                source(
                    HttpResponse(
                        200,
                        """{"messages":[
                          {"id":"m4","room_id":"room-1","sender_id":"u","content":"a","created_at":"2026-12-09T00:00:01Z","room_seq":4},
                          {"id":"m6","room_id":"room-1","sender_id":"u","content":"b","created_at":"2026-12-09T00:00:02Z","room_seq":6}
                        ],"through_seq":7,"latest_seq":240,"has_more":true}""",
                    ),
                )
            val page = dataSource.syncMessages("room-1", "tok", afterSeq = 3, limit = 100)!!
            assertEquals("http://10.0.2.2:8010/rooms/room-1/messages/sync?after_seq=3&limit=100", transport.lastRequest.url)
            assertEquals("Bearer tok", transport.lastRequest.headers["Authorization"])
            assertEquals(listOf(4L, 6L), page.messages.map { it.roomSeq })
            assertEquals(7L, page.throughSeq)
            assertEquals(240L, page.latestSeq)
            assertTrue(page.hasMore)
            // 空号：5 不在 messages 里，但 through_seq 覆盖它。
            assertEquals(listOf("m4", "m6"), page.messages.map { it.id })
        }

    @Test
    fun sync_notFoundWithBusinessCode_isNotTreatedAsUnsupportedRoute() =
        runTest {
            val (coded, _) = source(HttpResponse(404, """{"code":40401,"message":"房间不存在"}"""))
            val failure =
                try {
                    coded.syncMessages("room-1", "tok", afterSeq = 0)
                    null
                } catch (error: com.redcode.im.androidapp.network.NetworkFailure) {
                    error
                }
            assertEquals(404, failure?.statusCode)
            assertEquals(40401, failure?.code)
        }

    @Test
    fun sync_oldServerOrIncompleteBody_returnsNullSoCallerFallsBack() =
        runTest {
            val (notFound, _) = source(HttpResponse(404, """{"error":"not found"}"""))
            assertNull(notFound.syncMessages("room-1", "tok", afterSeq = 0))
            // 200 但不是 017 契约（没有 through_seq / latest_seq）：不推进序号。
            val (partial, _) = source(HttpResponse(200, """{"messages":[]}"""))
            assertNull(partial.syncMessages("room-1", "tok", afterSeq = 0))
        }

    @Test
    fun sync_latestSeqNeverBelowThroughSeqAndHasMoreDefaultsFromSeqs() =
        runTest {
            val (dataSource, _) = source(HttpResponse(200, """{"messages":[],"through_seq":9,"latest_seq":3}"""))
            val page = dataSource.syncMessages("room-1", "tok", afterSeq = 0)!!
            assertEquals(9L, page.latestSeq)
            assertEquals(false, page.hasMore)
        }

    @Test
    fun messageAndSummary_decodeSeqFieldsAndStayCompatibleWithoutThem() {
        val withSeq = json.decodeFromString<BackendChatMessage>("""{"id":"m","room_id":"r","sender_id":"u","room_seq":17}""")
        assertEquals(17L, withSeq.roomSeq)
        assertEquals(17L, withSeq.toDomain().roomSeq)
        val without = json.decodeFromString<BackendChatMessage>("""{"id":"m","room_id":"r","sender_id":"u"}""")
        assertNull(without.roomSeq)
        assertNull(without.toDomain().roomSeq)
        assertNull(json.decodeFromString<BackendChatMessage>("""{"id":"m","room_id":"r","sender_id":"u","room_seq":0}""").toDomain().roomSeq)
        assertEquals(128L, json.decodeFromString<BackendChatSummary>("""{"room_id":"r","latest_seq":128}""").latestSeq)
        assertNull(json.decodeFromString<BackendChatSummary>("""{"room_id":"r"}""").latestSeq)
    }

    @Test
    fun sync_reportsUndecodableMessagesAndTheirMinSeq() =
        runTest {
            val (dataSource, _) =
                source(
                    HttpResponse(
                        200,
                        """{"messages":[
                          {"id":"m4","room_id":"room-1","sender_id":"u","room_seq":4},
                          {"id":"m6","room_id":"room-1","room_seq":6},
                          {"id":"m5","room_id":"room-1","room_seq":5}
                        ],"through_seq":7,"latest_seq":7,"has_more":false}""",
                    ),
                )
            val page = dataSource.syncMessages("room-1", "tok", afterSeq = 3)!!
            assertEquals(listOf("m4"), page.messages.map { it.id })
            assertEquals(2, page.droppedCount)
            assertEquals("被丢弃的最小序号，调用方只能推进到它之前", 5L, page.droppedMinSeq)
        }

    @Test
    fun sync_undecodableMessageWithoutReadableSeq_hasNullMinSeq() =
        runTest {
            val (dataSource, _) =
                source(
                    HttpResponse(
                        200,
                        """{"messages":[{"id":"m5","room_id":"room-1","room_seq":"x"},{"id":"m6","room_id":"room-1","room_seq":6}],
                           "through_seq":7,"latest_seq":7}""",
                    ),
                )
            val page = dataSource.syncMessages("room-1", "tok", afterSeq = 3)!!
            assertEquals(2, page.droppedCount)
            assertNull("序号读不出时为 null（一步也不推进）", page.droppedMinSeq)
        }

    @Test
    fun sync_fullyDecodable_reportsNoDrops() =
        runTest {
            val (dataSource, _) =
                source(HttpResponse(200, """{"messages":[{"id":"m4","room_id":"r","sender_id":"u","room_seq":4}],"through_seq":4,"latest_seq":4}"""))
            val page = dataSource.syncMessages("r", "tok", afterSeq = 3)!!
            assertEquals(0, page.droppedCount)
            assertNull(page.droppedMinSeq)
        }
}
