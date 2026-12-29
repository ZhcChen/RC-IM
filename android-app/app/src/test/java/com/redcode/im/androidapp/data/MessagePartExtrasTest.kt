package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeChatPreview
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartExtras
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.MessageSticker
import com.redcode.im.androidapp.core.model.linkPreview
import com.redcode.im.androidapp.core.model.stickerPart
import com.redcode.im.androidapp.core.model.summaryPreview
import com.redcode.im.androidapp.core.model.visibleText
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.persistence.ChatMessageEntity
import java.time.Instant
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 011 FR-020/022：部件 `extra` 的贴纸与链接预览编解码、本地缓存往返、发送请求与旧版兼容。 */
class MessagePartExtrasTest {
    private val json = Json { ignoreUnknownKeys = true }
    private val packId = "0b8a3c1e-7d2f-4c55-9a61-3f0e2d1c4b5a"
    private val itemId = "9f1e2d3c-4b5a-4c69-8d7e-6f5a4b3c2d1e"
    private val imageKey = "link_previews/ab/" + "c".repeat(64) + ".jpg"

    private fun parse(raw: String): JsonObject = json.parseToJsonElement(raw).jsonObject

    @Test
    fun stickerExtraDecodesUuidStringsAndRejectsIncompleteObjects() {
        assertEquals(MessageSticker(packId, itemId), MessagePartExtras.sticker(parse("""{"sticker":{"pack_id":"$packId","item_id":"$itemId"}}""")))
        assertNull(MessagePartExtras.sticker(parse("""{"sticker":{"pack_id":"$packId"}}""")))
        assertNull(MessagePartExtras.sticker(parse("""{"sticker":{"pack_id":1,"item_id":2}}""")))
        assertNull(MessagePartExtras.sticker(parse("""{"sticker":"x"}""")))
        assertNull(MessagePartExtras.sticker(parse("""{"poll_id":"p1"}""")))
        assertNull(MessagePartExtras.sticker(null))
    }

    @Test
    fun stickerForSendOnlyForUuidIdsAndLowercases() {
        assertEquals(MessageSticker(packId, itemId), MessageSticker.forSend(packId.uppercase(), itemId))
        assertNull(MessageSticker.forSend("default-pack", itemId))
        assertNull(MessageSticker.forSend(packId, "ok"))
        assertNull(MessageSticker.forSend(null, itemId))
    }

    @Test
    fun linkPreviewExtraToleratesMissingFields() {
        val full =
            MessagePartExtras.linkPreview(
                parse("""{"link_preview":{"url":"https://a.mx/x","title":" T ","description":"D","site_name":"A","image_key":"$imageKey","image_width":800,"image_height":420}}"""),
            )!!
        assertEquals(MessageLinkPreview("https://a.mx/x", "T", "D", "A", imageKey, 800, 420), full)
        val minimal = MessagePartExtras.linkPreview(parse("""{"link_preview":{"url":"https://a.mx"}}"""))!!
        assertNull(minimal.title)
        assertNull(minimal.imageKey)
        assertFalse(minimal.hasDisplayableContent)
        // 缺 url、宽高非正数、类型不对的字段按缺省处理。
        assertNull(MessagePartExtras.linkPreview(parse("""{"link_preview":{"title":"T"}}""")))
        val odd = MessagePartExtras.linkPreview(parse("""{"link_preview":{"url":"https://a.mx","title":5,"image_width":0,"image_height":"x"}}"""))!!
        assertNull(odd.title)
        assertNull(odd.imageWidth)
        assertNull(odd.imageHeight)
    }

    @Test
    fun backendPartsMapStickerOnlyOnImageAndPreviewOnlyOnText() {
        val message =
            json.decodeFromString<BackendChatMessage>(
                """
                {"id":"m1","room_id":"r","sender_id":"u","content":"[Sticker]","message_type":"image","created_at":"2026-11-20T00:00:00Z",
                 "parts":[
                   {"position":0,"part_type":"image","attachment":{"key":"messages/r/s.webp"},"extra":{"sticker":{"pack_id":"$packId","item_id":"$itemId"}}},
                   {"position":1,"part_type":"text","text":"x","extra":{"sticker":{"pack_id":"$packId","item_id":"$itemId"},"link_preview":{"url":"https://a.mx","title":"T"}}}
                 ]}
                """.trimIndent(),
            ).toDomain()
        assertEquals(MessageSticker(packId, itemId), message.parts[0].sticker)
        assertNull(message.parts[0].linkPreview)
        assertNull(message.parts[1].sticker)
        assertEquals("T", message.parts[1].linkPreview?.title)
        assertEquals(message.parts[0], message.stickerPart)
        assertEquals("https://a.mx", message.linkPreview?.url)
    }

    /**
     * 011 T032：服务端把贴纸正文改为与普通图片相同的 `[图片]`（v3 不再多显示一行 “[Sticker]”）。
     * v4 依据部件 `extra.sticker` / 会话列表 `is_sticker` 识别贴纸，会话列表、引用、正文的显示不变。
     */
    @Test
    fun stickerWithImagePlaceholderContentStillLocalizesAsSticker() {
        val summary =
            json.decodeFromString<com.redcode.im.androidapp.data.chat.BackendChatSummary>(
                """{"room_id":"r","name":"G","room_type":"group","last_message":{"id":"m1","content":"[图片]","message_type":"image","is_sticker":true}}""",
            ).toDomain()
        assertEquals(AppText.string(R.string.v4_preview_sticker), localizeChatPreview(summary.lastMessagePreview))
        // v3 服务端（无该字段）与普通图片：仍按图片。
        val plain =
            json.decodeFromString<com.redcode.im.androidapp.data.chat.BackendChatSummary>(
                """{"room_id":"r","name":"G","room_type":"group","last_message":{"id":"m2","content":"[图片]","message_type":"image"}}""",
            ).toDomain()
        assertEquals(AppText.string(R.string.g3_preview_image), localizeChatPreview(plain.lastMessagePreview))

        val reply =
            json.decodeFromString<BackendChatMessage>(
                """
                {"id":"m3","room_id":"r","sender_id":"u","content":"jaja","message_type":"text","created_at":"2026-11-21T00:00:00Z",
                 "quoted_message":{"id":"m1","room_id":"r","sender_id":"u2","content":"[图片]","message_type":"image",
                   "parts":[{"position":0,"part_type":"image","attachment":{"key":"messages/r/s.webp"},"extra":{"sticker":{"pack_id":"$packId","item_id":"$itemId"}}}]}}
                """.trimIndent(),
            ).toDomain()
        assertEquals("[Sticker]", reply.quotedMessage?.text)

        val sticker =
            ChatMessage(
                id = "m1", roomId = "r", senderId = "u", senderName = "Ana", text = "[图片]", status = MessageStatus.Sent,
                createdAt = Instant.EPOCH, messageType = "image",
                parts = listOf(MessagePart(0, MessagePartType.Image, attachment = MessageAttachment("messages/r/s.webp"), rawType = "image", sticker = MessageSticker(packId, itemId))),
            )
        assertEquals("", sticker.visibleText())
        assertEquals(AppText.string(R.string.v4_preview_sticker), sticker.summaryPreview())
        // 本地引用（回复自己缓存里的贴纸）同样用贴纸占位。
        assertEquals("[Sticker]", com.redcode.im.androidapp.core.model.quoteSourceText(sticker.text, sticker.parts))
        assertEquals("[图片]", com.redcode.im.androidapp.core.model.quoteSourceText("[图片]", sticker.parts.map { it.copy(sticker = null) }))
    }

    @Test
    fun stickerContentPlaceholderIsHiddenAndSummaryShowsStickerLabel() {
        val sticker =
            ChatMessage(
                id = "m1", roomId = "r", senderId = "u", senderName = "Ana", text = "[Sticker]", status = MessageStatus.Sent,
                createdAt = Instant.EPOCH, messageType = "image",
                parts = listOf(MessagePart(0, MessagePartType.Image, attachment = MessageAttachment("messages/r/s.webp"), rawType = "image", sticker = MessageSticker(packId, itemId))),
            )
        assertEquals("", sticker.visibleText())
        assertEquals(AppText.string(R.string.v4_preview_sticker), sticker.summaryPreview())
        assertEquals(AppText.string(R.string.g3_preview_image), sticker.copy(parts = sticker.parts.map { it.copy(sticker = null) }).summaryPreview())
        // 服务端写的 `[Sticker]` 摘要（会话列表、通知、转发）同样本地化。
        assertEquals(AppText.string(R.string.v4_preview_sticker), localizeChatPreview("[Sticker]"))
    }

    @Test
    fun roomCacheRoundTripsStickerAndLinkPreviewButNotToken() {
        val parts =
            listOf(
                MessagePart(0, MessagePartType.Image, attachment = MessageAttachment("messages/r/s.webp"), rawType = "image", sticker = MessageSticker(packId, itemId)),
                MessagePart(
                    1, MessagePartType.Text, text = "https://a.mx", rawType = "text", pollId = "p1",
                    linkPreview = MessageLinkPreview("https://a.mx", "T", null, "A", imageKey, 800, 420, draftImageUrl = "https://signed"),
                    linkPreviewToken = "secret-token",
                ),
            )
        val message = ChatMessage("m1", "r", "u", "Ana", "x", MessageStatus.Sent, Instant.EPOCH, parts = parts)
        val encoded = ChatMessageEntity.encodeParts(parts)
        assertFalse(encoded.contains("secret-token"))
        assertFalse(encoded.contains("https://signed"))
        val restored = ChatMessageEntity.fromDomain(message).toDomain().parts
        assertEquals(MessageSticker(packId, itemId), restored[0].sticker)
        assertEquals(MessageLinkPreview("https://a.mx", "T", null, "A", imageKey, 800, 420), restored[1].linkPreview)
        assertEquals("p1", restored[1].pollId)
        assertNull(restored[1].linkPreviewToken)
        // 旧行（没有 extra 键）照常解码。
        val legacy = ChatMessageEntity.encodeParts(parts.map { it.copy(sticker = null, linkPreview = null) })
        assertFalse(legacy.contains("\"extra\""))
    }

    @Test
    fun encodeWritesKnownSemanticsAndNothingWhenEmpty() {
        assertNull(MessagePartExtras.encode(MessagePart(0, MessagePartType.Text, text = "x")))
        val encoded = MessagePartExtras.encode(MessagePart(0, MessagePartType.Image, sticker = MessageSticker(packId, itemId), pollId = "p"))!!
        assertEquals("p", encoded["poll_id"]!!.jsonPrimitive.content)
        assertEquals(packId, encoded["sticker"]!!.jsonObject["pack_id"]!!.jsonPrimitive.content)
        assertNull(MessagePartExtras.encodeSendExtra(MessagePart(0, MessagePartType.Text, sticker = MessageSticker(packId, itemId))))
    }

    @Test
    fun sendRequestCarriesStickerExtraAndLinkPreviewTokenOnlyWhenPresent() =
        runTest {
            val transport = Recording(HttpResponse(200, sendResponse), HttpResponse(200, sendResponse), HttpResponse(200, sendResponse))
            val source = HttpChatRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))
            source.sendRichMessage(
                "r", null,
                listOf(MessagePart(0, MessagePartType.Image, attachment = MessageAttachment("messages/r/s.webp", mime = "image/webp"), sticker = MessageSticker(packId, itemId))),
                "tok",
            )
            source.sendRichMessage("r", null, listOf(MessagePart(0, MessagePartType.Text, text = " mira https://a.mx ", linkPreviewToken = "pt")), "tok")
            source.sendRichMessage("r", "pie", listOf(MessagePart(0, MessagePartType.Image, attachment = MessageAttachment("messages/r/a.jpg"))), "tok")

            val sticker = json.parseToJsonElement(transport.requests[0].body!!).jsonObject
            val stickerPart = sticker["parts"]!!.jsonArray.single().jsonObject
            assertEquals(itemId, stickerPart["extra"]!!.jsonObject["sticker"]!!.jsonObject["item_id"]!!.jsonPrimitive.content)
            assertNull(sticker["content"])
            val text = json.parseToJsonElement(transport.requests[1].body!!).jsonObject["parts"]!!.jsonArray.single().jsonObject
            assertEquals("text", text["type"]!!.jsonPrimitive.content)
            assertEquals("mira https://a.mx", text["text"]!!.jsonPrimitive.content)
            assertEquals("pt", text["link_preview_token"]!!.jsonPrimitive.content)
            // 普通图片：没有 extra / token 键（旧服务端看到的请求与 v3 相同）。
            val plain = transport.requests[2].body!!
            assertFalse(plain.contains("extra"))
            assertFalse(plain.contains("link_preview_token"))
            assertTrue(plain.contains("\"content\":\"pie\""))
        }

    private val sendResponse = """{"message":{"id":"m9","room_id":"r","sender_id":"u","content":"","created_at":"2026-11-20T00:00:00Z"}}"""

    private class Recording(vararg responses: HttpResponse) : HttpTransport {
        private val responses = ArrayDeque(responses.toList())
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }
}
