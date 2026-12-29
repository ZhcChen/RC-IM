package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.summaryPreview
import com.redcode.im.androidapp.core.model.visibleText
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.BackendChatSummary
import com.redcode.im.androidapp.data.chat.BackendFavoriteMessage
import com.redcode.im.androidapp.data.chat.BackendMessageSearchResult
import com.redcode.im.androidapp.data.chat.SendMessageResponse
import com.redcode.im.androidapp.data.chat.decodeBackendMessagesLeniently
import com.redcode.im.androidapp.feature.chat.messageCopyText
import com.redcode.im.androidapp.feature.chat.messageMenuActions
import com.redcode.im.androidapp.feature.chat.MessageMenuAction
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.feature.notifications.NotificationMessageParser
import com.redcode.im.androidapp.persistence.ChatMessageEntity
import com.redcode.im.androidapp.persistence.MIGRATION_12_13
import com.redcode.im.androidapp.persistence.REDCODE_DATABASE_MIGRATIONS
import androidx.sqlite.db.SupportSQLiteDatabase
import java.lang.reflect.Proxy
import java.time.Instant
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 011 T021（FR-050/051）：未知内容占位、单条容错、原始数据保留。 */
class UnknownContentDefenseTest {
    private val json = Json { ignoreUnknownKeys = true }
    private val placeholder = "当前版本不支持此消息"

    private fun decode(raw: String): BackendChatMessage = json.decodeFromString(raw)

    @Test
    fun unknownMessageTypeWithoutContentShowsPlaceholderAndKeepsRawData() {
        val raw = """{"id":"m-1","room_id":"r","sender_id":"u","content":"","message_type":"hologram","future":{"a":1}}"""
        val backend = decode(raw)
        val message = backend.toDomain()

        assertEquals("hologram", message.messageType)
        assertTrue(message.isUnsupported)
        assertEquals(placeholder, message.visibleText())
        assertEquals(placeholder, message.summaryPreview())
        // 原始 JSON 完整保留（含未知字段），以后升级可以重新渲染。
        val rawJson = json.parseToJsonElement(message.rawJson!!) as JsonObject
        assertEquals("hologram", rawJson["message_type"]!!.jsonPrimitive.content)
        assertTrue(rawJson.containsKey("future"))
    }

    @Test
    fun unknownMessageTypeWithContentShowsContent() {
        val message = decode("""{"id":"m-1","room_id":"r","sender_id":"u","content":"Actualiza la app","message_type":"hologram"}""").toDomain()

        assertFalse(message.isUnsupported)
        assertTrue(message.hasUnknownContentType)
        assertEquals("Actualiza la app", message.visibleText())
        assertEquals("Actualiza la app", message.summaryPreview())
    }

    @Test
    fun unknownPartTypeKeepsRawTypeAndFallsBackToPlaceholderOrPartText() {
        val withoutText =
            decode(
                """{"id":"m-1","room_id":"r","sender_id":"u","message_type":"mixed",
                   "parts":[{"position":0,"part_type":"sticker3d","attachment":{"key":"k/1"}}]}""",
            ).toDomain()
        val part = withoutText.parts.single()
        assertEquals("sticker3d", part.rawType)
        assertFalse(part.isKnownType)
        // 未知部件不当作已知附件渲染。
        assertEquals(MessagePartType.Text, part.type)
        assertTrue(withoutText.isUnsupported)
        assertEquals(placeholder, withoutText.visibleText())
        assertEquals(placeholder, withoutText.summaryPreview())

        val withText =
            decode(
                """{"id":"m-2","room_id":"r","sender_id":"u","content":"",
                   "parts":[{"position":0,"part_type":"sticker3d","text":"[Sticker]"}]}""",
            ).toDomain()
        assertFalse(withText.isUnsupported)
        assertEquals("[Sticker]", withText.visibleText())
    }

    @Test
    fun knownTypesAreUnaffected() {
        val message =
            decode(
                """{"id":"m-1","room_id":"r","sender_id":"u","content":"hi","message_type":"text",
                   "parts":[{"position":0,"part_type":"text","text":"hi"}]}""",
            ).toDomain()
        assertFalse(message.hasUnknownContentType)
        assertFalse(message.isUnsupported)
        assertEquals("text", message.parts.single().rawType)
        assertEquals("hi", message.visibleText())

        val legacyLocal = ChatMessage("local-1", "r", "u", "me", "", MessageStatus.Pending, Instant.EPOCH)
        assertFalse(legacyLocal.isUnsupported)
        val deleted = decode("""{"id":"m-3","room_id":"r","sender_id":"u","message_type":"hologram","is_deleted":true}""").toDomain()
        assertFalse(deleted.isUnsupported)
    }

    @Test
    fun unknownTypeWithKnownAttachmentIsNotUnsupported() {
        val message =
            decode(
                """{"id":"m-1","room_id":"r","sender_id":"u","message_type":"album",
                   "parts":[{"position":0,"part_type":"image","attachment":{"key":"img/1"}}]}""",
            ).toDomain()
        assertFalse(message.isUnsupported)
    }

    @Test
    fun lenientPageSkipsOnlyUndecodableMessages() {
        val page =
            json.parseToJsonElement(
                """
                [
                  {"id":"m-1","room_id":"r","sender_id":"u","content":"ok-1"},
                  {"room_id":"r","sender_id":"u","content":"secret body without id"},
                  {"id":"m-3","sender_id":"u","content":"no room"},
                  {"id":"m-4","room_id":"r","sender_id":"u","is_deleted":"not-a-bool"},
                  {"id":"","room_id":"r","sender_id":"u"},
                  "not-an-object",
                  {"id":"m-7","room_id":"r","sender_id":"u","message_type":"hologram",
                   "parts":[{"part_type":"x"},{"position":1,"attachment":{"name":"no-key"}}],
                   "quoted_message":{"content":"quote without id"}}
                ]
                """.trimIndent(),
            ) as JsonArray
        val logs = mutableListOf<String>()

        val decoded = decodeBackendMessagesLeniently(json, page, "history", logs::add)

        assertEquals(listOf("m-1", "m-7"), decoded.map { it.id })
        assertEquals(5, logs.size)
        assertTrue(logs.none { it.contains("secret body") || it.contains("no room") })
        assertTrue(logs.any { it.contains("missing_fields=id") })
        // 可缺省字段给默认值：缺 part_type、缺附件 key、引用缺 id 都不让整条失败。
        val tolerant = decoded.last().toDomain()
        assertNull(tolerant.quotedMessage)
        assertNull(tolerant.parts[1].attachment)
        assertTrue(decoded.first().rawJson!!.contains("ok-1"))
    }

    @Test
    fun sendResponseAlsoCapturesRawJson() {
        val response =
            json.decodeFromString<SendMessageResponse>(
                """{"message":{"id":"m-1","room_id":"r","sender_id":"u","content":"hi","message_type":"text"}}""",
            )
        assertTrue(response.message.rawJson!!.contains("\"message_type\":\"text\""))
        // 编码不回写 rawJson。
        assertFalse(json.encodeToString(response.message).contains("rawJson"))
    }

    @Test
    fun previewsSearchFavoritesAndQuotesUsePlaceholderOnlyWhenTextMissing() {
        val summary =
            json.decodeFromString<BackendChatSummary>(
                """{"room_id":"r","room_type":"group","name":"G","last_message":{"id":"m","content":"","message_type":"hologram"}}""",
            ).toDomain()
        assertEquals(placeholder, summary.lastMessagePreview)
        val summaryWithText =
            json.decodeFromString<BackendChatSummary>(
                """{"room_id":"r","room_type":"group","name":"G","last_message":{"id":"m","content":"txt","message_type":"hologram"}}""",
            ).toDomain()
        assertEquals("txt", summaryWithText.lastMessagePreview)

        val search =
            BackendMessageSearchResult(
                id = "m", roomId = "r", roomName = "G", senderId = "u", senderName = "U",
                content = "", messageType = "hologram", timestamp = "2026-11-19T00:00:00Z",
            ).toDomain()
        assertEquals(placeholder, search.content)

        val favorite =
            BackendFavoriteMessage(
                messageId = "m", roomId = "r", senderId = "u", content = "", messageType = "hologram",
                messageCreatedAt = "2026-11-19T00:00:00Z", favoritedAt = "2026-11-19T00:00:00Z",
            ).toDomain()
        assertEquals(placeholder, favorite.content)
        val linkFavorite = favorite.copy(messageType = "link")
        assertEquals(
            "",
            BackendFavoriteMessage(
                messageId = "m", roomId = "r", senderId = "u", content = "", messageType = linkFavorite.messageType,
                messageCreatedAt = "2026-11-19T00:00:00Z", favoritedAt = "2026-11-19T00:00:00Z",
            ).toDomain().content,
        )

        val quoted =
            decode(
                """{"id":"m-2","room_id":"r","sender_id":"u","content":"reply",
                   "quoted_message":{"id":"m-1","room_id":"r","sender_id":"u","content":"","message_type":"hologram"}}""",
            ).toDomain()
        assertEquals(placeholder, quoted.quotedMessage!!.text)
    }

    @Test
    fun notificationUsesPlaceholderForUnknownTypeWithoutContent() {
        val unknown =
            NotificationMessageParser.fromWebSocket(
                json.parseToJsonElement("""{"room_id":"r","message_id":"m","message_type":"hologram","sender_id":"u"}""") as JsonObject,
            )!!
        assertEquals(placeholder, unknown.text)
        val unknownPart =
            NotificationMessageParser.fromWebSocket(
                json.parseToJsonElement("""{"room_id":"r","message_id":"m","sender_id":"u","parts":[{"part_type":"orb"}]}""") as JsonObject,
            )!!
        assertEquals(placeholder, unknownPart.text)
        val withContent =
            NotificationMessageParser.fromWebSocket(
                json.parseToJsonElement("""{"room_id":"r","message_id":"m","message_type":"hologram","content":"txt"}""") as JsonObject,
            )!!
        assertEquals("txt", withContent.text)
    }

    @Test
    fun unsupportedMessageHasNoCopyOrEditActions() {
        val message = decode("""{"id":"m-1","room_id":"r","sender_id":"me","message_type":"hologram"}""").toDomain()

        assertNull(messageCopyText(message))
        val actions = messageMenuActions(message, ChatRoomType.Direct, "me", canTranslate = false, canPin = false, canRecall = true)
        assertFalse(MessageMenuAction.Edit in actions)
        assertFalse(MessageMenuAction.Copy in actions)
    }

    @Test
    fun entityRoundTripKeepsMessageTypeRawJsonAndRawPartType() {
        val message =
            ChatMessage(
                id = "m-1",
                roomId = "r",
                senderId = "u",
                senderName = "U",
                text = "",
                status = MessageStatus.Sent,
                createdAt = Instant.parse("2026-11-19T00:00:00Z"),
                parts = listOf(MessagePart(position = 0, type = MessagePartType.Text, rawType = "orb", attachment = MessageAttachment(key = "k"))),
                messageType = "hologram",
                rawJson = """{"id":"m-1","message_type":"hologram"}""",
            )

        val entity = ChatMessageEntity.fromDomain(message)
        assertEquals("hologram", entity.messageType)
        assertEquals(message.rawJson, entity.rawJson)
        val restored = entity.toDomain()
        assertEquals(message.messageType, restored.messageType)
        assertEquals(message.rawJson, restored.rawJson)
        assertEquals("orb", restored.parts.single().rawType)
        assertTrue(restored.isUnsupported)

        // 旧行（迁移前写入）没有新字段：按已知处理，不误判为不支持。
        val legacy = entity.copy(messageType = null, rawJson = null, partsJson = "[{\"position\":0,\"type\":\"Text\",\"text\":\"hi\"}]", text = "hi")
        val legacyDomain = legacy.toDomain()
        assertNull(legacyDomain.messageType)
        assertNull(legacyDomain.parts.single().rawType)
        assertFalse(legacyDomain.isUnsupported)
    }

    @Test
    fun migration12To13AddsNullableColumnsAndIsRegistered() {
        val executed = mutableListOf<String>()
        val db =
            Proxy.newProxyInstance(
                SupportSQLiteDatabase::class.java.classLoader,
                arrayOf(SupportSQLiteDatabase::class.java),
            ) { _, method, args ->
                if (method.name == "execSQL") executed += args!![0] as String
                null
            } as SupportSQLiteDatabase

        MIGRATION_12_13.migrate(db)

        assertEquals(12, MIGRATION_12_13.startVersion)
        assertEquals(13, MIGRATION_12_13.endVersion)
        assertEquals(
            listOf(
                "ALTER TABLE chat_messages ADD COLUMN message_type TEXT",
                "ALTER TABLE chat_messages ADD COLUMN raw_json TEXT",
            ),
            executed,
        )
        // 迁移链连续，应用启动注册的就是这一份列表；终点随数据库版本走（当前 v20，@ 提及列）。
        REDCODE_DATABASE_MIGRATIONS.toList().zipWithNext().forEach { (a, b) -> assertEquals(a.endVersion, b.startVersion) }
        assertEquals(1, REDCODE_DATABASE_MIGRATIONS.first().startVersion)
        assertEquals(20, REDCODE_DATABASE_MIGRATIONS.last().endVersion)
        assertTrue(MIGRATION_12_13 in REDCODE_DATABASE_MIGRATIONS)
    }

    @Test
    fun migration13To14AddsChatSummaryColumnsForMarkedUnreadLastMessageAndLocalArchive() {
        val executed = mutableListOf<String>()
        val db =
            Proxy.newProxyInstance(
                SupportSQLiteDatabase::class.java.classLoader,
                arrayOf(SupportSQLiteDatabase::class.java),
            ) { _, method, args ->
                if (method.name == "execSQL") executed += args!![0] as String
                null
            } as SupportSQLiteDatabase

        com.redcode.im.androidapp.persistence.MIGRATION_13_14.migrate(db)

        assertEquals(13, com.redcode.im.androidapp.persistence.MIGRATION_13_14.startVersion)
        assertEquals(14, com.redcode.im.androidapp.persistence.MIGRATION_13_14.endVersion)
        // 只新增列：旧行分别得到默认值 0 / NULL，不动已有数据。
        assertEquals(
            listOf(
                "ALTER TABLE chat_summaries ADD COLUMN markedUnread INTEGER NOT NULL DEFAULT 0",
                "ALTER TABLE chat_summaries ADD COLUMN lastMessageId TEXT",
                "ALTER TABLE chat_summaries ADD COLUMN lastMessageSenderId TEXT",
                "ALTER TABLE chat_summaries ADD COLUMN lastMessageSenderName TEXT",
                "ALTER TABLE chat_summaries ADD COLUMN lastMessageType TEXT",
                "ALTER TABLE chat_summaries ADD COLUMN archivedAtMillis INTEGER",
            ),
            executed,
        )
        // 实体往返：新字段全部落库并读回；归档时间不属于领域模型，转换时不带出。
        val summary =
            com.redcode.im.androidapp.core.model.ChatSummary(
                roomId = "r",
                title = "Ana",
                roomType = com.redcode.im.androidapp.core.model.ChatRoomType.Direct,
                lastMessagePreview = "hola",
                markedUnread = true,
                lastMessageId = "m-9",
                lastMessageSenderId = "u-1",
                lastMessageSenderName = "Ana",
                lastMessageType = "voice",
            )
        val entity = com.redcode.im.androidapp.persistence.ChatSummaryEntity.fromDomain(summary)
        assertEquals(null, entity.archivedAtMillis)
        assertEquals(summary, entity.copy(archivedAtMillis = 5L).toDomain())
    }
}
