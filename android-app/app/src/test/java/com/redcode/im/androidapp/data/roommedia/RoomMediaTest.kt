package com.redcode.im.androidapp.data.roommedia

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageSticker
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import java.time.Instant
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class RoomMediaTest {
    @Test
    fun parsesServerPageWithAttachmentsLinksAndCursor() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        {"kind":"media","available":true,"has_more":true,"next_cursor":"c/1+2",
                         "items":[
                           {"message_id":"m2","sender_id":"u1","created_at":"2026-11-26T09:00:00+00:00","item_type":"video","position":1,
                            "attachment_key":"messages/r/v.mp4","attachment_name":"v.mp4","attachment_mime":"video/mp4","attachment_size":2048,
                            "width":640,"height":360,"duration_ms":15000,"thumbnail_key":"messages/r/thumbnails_v.jpg","future_field":1},
                           {"message_id":"m1","item_type":"image","attachment_key":"messages/r/a.png"},
                           {"message_id":"m0","item_type":"sticker","attachment_key":"x"},
                           {"message_id":"m0","item_type":"image"}
                         ]}
                        """.trimIndent(),
                    ),
                )
            val repository = HttpRoomMediaRepository(APIClient(RedCodeEnvironment.localEmulator(), transport), MutableStateFlow(session()))

            val page = repository.page("room-1", RoomMediaKind.Media, before = "c/0")

            val url = transport.requests.single().url
            assertTrue(url, url.contains("/rooms/room-1/media?kind=media&before=c%2F0&limit=50"))
            assertEquals("Bearer token-1", transport.requests.single().headers["Authorization"])
            assertTrue(page.available)
            assertTrue(page.hasMore)
            assertEquals("c/1+2", page.nextCursor)
            // 未知类型与缺 key 的项被丢弃
            assertEquals(listOf("m2", "m1"), page.items.map { it.messageId })
            val video = page.items.first()
            assertEquals(RoomMediaItemType.Video, video.type)
            assertEquals(15000, video.attachment?.durationMs)
            assertEquals("messages/r/thumbnails_v.jpg", video.attachment?.thumbnailKey)
            assertEquals(Instant.parse("2026-11-26T09:00:00Z"), video.createdAt)
        }

    @Test
    fun parsesLinkItemsWithPreviewSnapshot() {
        val response =
            kotlinx.serialization.json.Json { ignoreUnknownKeys = true }.decodeFromString(
                BackendRoomMediaResponse.serializer(),
                """{"kind":"link","available":true,"items":[{"message_id":"m1","item_type":"link","url":"https://a.mx/x",
                   "link_preview":{"url":"https://a.mx/x","title":"Ofertas","site_name":"67 Mall"}},
                   {"message_id":"m2","item_type":"link"}],"has_more":false}""",
            )

        val page = response.toDomain(RoomMediaKind.Link)

        assertEquals(1, page.items.size)
        assertEquals("https://a.mx/x", page.items[0].link?.url)
        assertEquals("Ofertas", page.items[0].link?.title)
        assertEquals("67 Mall", page.items[0].link?.siteName)
        assertNull(page.nextCursor)
        assertFalse(page.hasMore)
    }

    @Test
    fun linkItemsWithNullPositionFromServerAreParsed() {
        // 本机 API 实测：链接项 `position` 为 null、`next_cursor` 为 null（不是省略）。
        val response =
            kotlinx.serialization.json.Json { ignoreUnknownKeys = true }.decodeFromString(
                BackendRoomMediaResponse.serializer(),
                """{"kind":"link","available":true,"items":[
                   {"message_id":"m1","sender_id":"u","created_at":"2026-11-26T15:45:57.111431+00:00","item_type":"link","position":null,"url":"https://www.imchatly.com"},
                   {"message_id":"m1","sender_id":"u","created_at":"2026-11-26T15:45:57.111431+00:00","item_type":"link","position":null,"url":"https://example.com/docs"}],
                   "has_more":false,"next_cursor":null}""",
            )
        val page = response.toDomain(RoomMediaKind.Link)
        assertEquals(listOf("https://www.imchatly.com", "https://example.com/docs"), page.items.map { it.link?.url })
        assertEquals(2, page.items.map { it.stableKey }.toSet().size)
        // 019 T043：服务端改为省略 `position`（不再给 null），同样解析。
        val omitted =
            kotlinx.serialization.json.Json { ignoreUnknownKeys = true }.decodeFromString(
                BackendRoomMediaResponse.serializer(),
                """{"kind":"link","available":true,"items":[{"message_id":"m2","item_type":"link","url":"https://a.example"}],"has_more":false}""",
            ).toDomain(RoomMediaKind.Link)
        assertEquals(listOf(0), omitted.items.map { it.position })
    }

    @Test
    fun hasMoreWithoutCursorStopsPaging() {
        val page = BackendRoomMediaResponse(kind = "file", hasMore = true, nextCursor = "").toDomain(RoomMediaKind.File)
        assertFalse(page.hasMore)
        val state = RoomMediaListState().merge(page, isFirstPage = true) { emptyList() }
        assertNull(state.cursorForNextPage)
    }

    @Test
    fun unavailableFallsBackToLocalMessagesAndStopsPaging() {
        val page = BackendRoomMediaResponse(kind = "media", available = false, unavailableReason = "e2ee", hasMore = true, nextCursor = "x").toDomain(RoomMediaKind.Media)
        assertFalse(page.available)
        assertEquals("e2ee", page.unavailableReason)
        assertTrue(page.items.isEmpty())

        val local =
            listOf(
                message("old", 1, MessagePart(0, MessagePartType.Image, attachment = MessageAttachment("k-old"))),
                message("new", 5, MessagePart(0, MessagePartType.Image, attachment = MessageAttachment("k1")), MessagePart(1, MessagePartType.Video, attachment = MessageAttachment("k2"))),
                message("file", 4, MessagePart(0, MessagePartType.File, attachment = MessageAttachment("f"))),
                message("sticker", 3, MessagePart(0, MessagePartType.Image, attachment = MessageAttachment("s"), sticker = MessageSticker(packId = "p", itemId = "s"))),
                message("gone", 6, MessagePart(0, MessagePartType.Image, attachment = MessageAttachment("g")), deleted = true),
            )
        val state = RoomMediaListState().merge(page, isFirstPage = true) { local }

        assertTrue(state.localOnly)
        assertNull(state.cursorForNextPage)
        // 倒序：同一消息内后面的部件在前；贴纸、已删除、文件不进媒体
        assertEquals(listOf("k2", "k1", "k-old"), state.items.map { it.attachment?.key })
        assertEquals(listOf("f"), RoomMediaLocal.items(local, RoomMediaKind.File).map { it.attachment?.key })
    }

    @Test
    fun mergeAppendsNextPageAndDedupes() {
        val first =
            RoomMediaPage(
                kind = RoomMediaKind.File,
                available = true,
                items = listOf(item("m3"), item("m2")),
                hasMore = true,
                nextCursor = "c1",
            )
        val second =
            RoomMediaPage(kind = RoomMediaKind.File, available = true, items = listOf(item("m2"), item("m1")), hasMore = false, nextCursor = null)

        val afterFirst = RoomMediaListState().merge(first, isFirstPage = true) { emptyList() }
        assertEquals("c1", afterFirst.cursorForNextPage)
        val afterSecond = afterFirst.merge(second, isFirstPage = false) { emptyList() }

        assertEquals(listOf("m3", "m2", "m1"), afterSecond.items.map { it.messageId })
        assertNull(afterSecond.cursorForNextPage)
        assertTrue(afterSecond.loaded)
    }

    @Test
    fun localLinksAndVoiceAreExtractedFromMessages() {
        val messages =
            listOf(
                message(
                    "t1",
                    2,
                    MessagePart(
                        0,
                        MessagePartType.Text,
                        text = "mira www.67mall.mx/ofertas, y https://estafeta.com/rastreo. https://estafeta.com/rastreo",
                        linkPreview = MessageLinkPreview(url = "https://estafeta.com/rastreo", title = "Rastreo"),
                    ),
                ),
                message("v1", 1, MessagePart(0, MessagePartType.Audio, attachment = MessageAttachment("voice", durationMs = 12000))),
            )

        val links = RoomMediaLocal.items(messages, RoomMediaKind.Link)
        assertEquals(listOf("https://estafeta.com/rastreo", "https://www.67mall.mx/ofertas"), links.map { it.link?.url })
        assertEquals("Rastreo", links.first().link?.title)
        assertEquals(listOf("voice"), RoomMediaLocal.items(messages, RoomMediaKind.Voice).map { it.attachment?.key })
        assertEquals(emptyList<String>(), RoomMediaLocal.linksIn("no links here"))
    }

    private fun item(id: String) =
        RoomMediaItem(messageId = id, senderId = null, createdAt = null, type = RoomMediaItemType.File, attachment = MessageAttachment("k-$id"))

    private fun message(id: String, second: Long, vararg parts: MessagePart, deleted: Boolean = false) =
        ChatMessage(
            id = id,
            roomId = "room-1",
            senderId = "u1",
            senderName = "U1",
            text = parts.firstOrNull { it.type == MessagePartType.Text }?.text.orEmpty(),
            status = MessageStatus.Sent,
            createdAt = Instant.ofEpochSecond(second),
            isDeleted = deleted,
            parts = parts.toList(),
        )

    private fun session() =
        AuthSession(AuthUser(id = "me", accountName = "me", displayName = "Me"), TokenPair("token-1", "refresh"))

    private class QueueTransport(vararg responses: HttpResponse) : HttpTransport {
        private val responses = ArrayDeque(responses.toList())
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }
}
