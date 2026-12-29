package com.redcode.im.androidapp.ui.i18n

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.MessageSystemEvent
import com.redcode.im.androidapp.core.model.groupAnnouncement
import com.redcode.im.androidapp.core.model.isSystemNotice
import com.redcode.im.androidapp.core.model.isSystemType
import com.redcode.im.androidapp.core.model.showsGroupAnnouncementViewAction
import com.redcode.im.androidapp.core.model.summaryPreview
import com.redcode.im.androidapp.core.model.systemEvent
import com.redcode.im.androidapp.core.model.visibleText
import com.redcode.im.androidapp.core.model.wireExtra
import com.redcode.im.androidapp.data.chat.BackendMessagePart
import com.redcode.im.androidapp.persistence.ChatMessageEntity
import java.io.File
import java.time.Instant
import javax.xml.parsers.DocumentBuilderFactory
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 群公告变更系统消息：识别、本地化（单测按简体中文资源解析）、无 extra 回退与未知 action 原样显示。 */
class GroupAnnouncementSystemMessageTest {
    private val updatedRaw = "Ana María actualizó el anuncio del grupo"
    private val deletedRaw = "Ana María eliminó el anuncio del grupo"

    private fun event(action: String?) =
        MessageSystemEvent(event = GROUP_ANNOUNCEMENT_SYSTEM_EVENT, action = action, actorId = "6f1c1b7e-0000-4000-8000-000000000001")

    private fun message(text: String, systemEvent: MessageSystemEvent? = null) =
        ChatMessage(
            id = "m1",
            roomId = "r1",
            senderId = "u1",
            senderName = "Ana María",
            text = text,
            status = MessageStatus.Sent,
            createdAt = Instant.EPOCH,
            parts = listOf(MessagePart(position = 0, type = MessagePartType.Text, text = text, systemEvent = systemEvent)),
        )

    @Test
    fun extraUpdated_isLocalizedAndShowsViewAction() {
        val msg = message(updatedRaw, event("updated"))
        assertEquals(GroupAnnouncementNotice(GroupAnnouncementAction.Updated, "Ana María"), groupAnnouncementNotice(updatedRaw, msg.systemEvent))
        assertTrue(msg.isSystemNotice)
        assertEquals("Ana María 更新了群公告", msg.visibleText())
        assertEquals("Ana María 更新了群公告", msg.summaryPreview())
        assertTrue(showsGroupAnnouncementViewAction(msg, ChatRoomType.Group))
        assertFalse(showsGroupAnnouncementViewAction(msg, ChatRoomType.Direct))
        assertFalse(showsGroupAnnouncementViewAction(msg.copy(isDeleted = true), ChatRoomType.Group))
    }

    @Test
    fun extraDeleted_isLocalizedWithoutViewAction() {
        val msg = message(deletedRaw, event("deleted"))
        assertTrue(msg.isSystemNotice)
        assertEquals("Ana María 删除了群公告", msg.visibleText())
        assertFalse(showsGroupAnnouncementViewAction(msg, ChatRoomType.Group))
    }

    @Test
    fun extraActionWins_overSentenceWording() {
        // extra 优先：正文是“更新”句式但 action=deleted 时以 extra 为准。
        assertEquals(GroupAnnouncementAction.Deleted, groupAnnouncementNotice(updatedRaw, event("deleted"))?.action)
    }

    @Test
    fun withoutExtra_fallsBackToSpanishSentences() {
        assertEquals(GroupAnnouncementNotice(GroupAnnouncementAction.Updated, "Ana María"), groupAnnouncementNotice(updatedRaw))
        assertEquals(GroupAnnouncementNotice(GroupAnnouncementAction.Deleted, "Ana María"), groupAnnouncementNotice("  $deletedRaw\n"))
        // 会话列表/通知只有字符串摘要，同样本地化。
        assertEquals("Ana María 更新了群公告", localizeChatPreview(updatedRaw))
        assertEquals("Ana María 删除了群公告", localizeSystemMessage(deletedRaw))
        val msg = message(updatedRaw)
        assertNull(msg.systemEvent)
        assertTrue(msg.isSystemNotice)
        assertTrue(showsGroupAnnouncementViewAction(msg, ChatRoomType.Group))
        listOf("%1\$s \$1 {x}", "O'Brien <b>", "😀 test").forEach { name ->
            assertEquals(name, groupAnnouncementNotice("$name actualizó el anuncio del grupo")?.actorName)
        }
    }

    @Test
    fun unknownActionOrForeignEvent_keepsRawText() {
        listOf(event("archived"), event(null), MessageSystemEvent(event = "member_joined", action = "updated")).forEach { systemEvent ->
            assertNull(groupAnnouncementNotice(updatedRaw, systemEvent))
            assertEquals(updatedRaw, localizeSystemMessage(updatedRaw, systemEvent))
            assertFalse(showsGroupAnnouncementViewAction(message(updatedRaw, systemEvent), ChatRoomType.Group))
        }
        // 群公告事件但 action 未知：仍居中按系统消息展示原文，不崩溃。
        val unknown = message("Ana cambió algo", event("archived"))
        assertTrue(unknown.isSystemNotice)
        assertEquals("Ana cambió algo", unknown.visibleText())
        // extra 有效但正文取不到显示名：原样显示。
        assertEquals("texto libre", localizeSystemMessage("texto libre", event("updated")))
    }

    @Test
    fun nonMatchingText_passesThrough() {
        listOf(
            "actualizó el anuncio del grupo",
            "Ana actualizó el anuncio del grupo hoy",
            "Ana actualizo el anuncio del grupo",
            "hola",
            "",
        ).forEach { raw ->
            assertNull(groupAnnouncementNotice(raw))
            assertEquals(raw, localizeSystemMessage(raw))
        }
        assertNull(groupAnnouncementNotice(null))
        assertFalse(message("hola").isSystemNotice)
    }

    @Test
    fun extraParsing_isTolerant() {
        val ok = JsonObject(mapOf("system_event" to JsonPrimitive("group_announcement"), "action" to JsonPrimitive("updated"), "actor_id" to JsonPrimitive("a1")))
        assertEquals(MessageSystemEvent("group_announcement", "updated", "a1"), MessageSystemEvent.fromExtra(ok))
        assertNull(MessageSystemEvent.fromExtra(null))
        assertNull(MessageSystemEvent.fromExtra(JsonPrimitive("x")))
        assertNull(MessageSystemEvent.fromExtra(JsonObject(mapOf("poll_id" to JsonPrimitive("p1")))))
        assertNull(MessageSystemEvent.fromExtra(JsonObject(mapOf("system_event" to JsonPrimitive(3)))))
        val badAction = JsonObject(mapOf("system_event" to JsonPrimitive("group_announcement"), "action" to JsonObject(emptyMap())))
        assertEquals(MessageSystemEvent("group_announcement", null, null), MessageSystemEvent.fromExtra(badAction))
    }

    @Test
    fun backendPartAndRoomCache_keepSystemEvent() {
        val json = Json { ignoreUnknownKeys = true }
        val part =
            json.decodeFromString(
                BackendMessagePart.serializer(),
                """{"position":0,"part_type":"text","text":"$updatedRaw","extra":{"system_event":"group_announcement","action":"updated","actor_id":"a1"}}""",
            ).toDomain()
        assertEquals(MessageSystemEvent("group_announcement", "updated", "a1"), part.systemEvent)
        assertEquals("group_announcement", part.wireExtra()?.get("system_event")?.let { (it as JsonPrimitive).content })

        val restored = ChatMessageEntity.fromDomain(message(updatedRaw, part.systemEvent)).toDomain()
        assertEquals(part.systemEvent, restored.systemEvent)
        assertEquals("Ana María 更新了群公告", restored.visibleText())
        val encoded = json.parseToJsonElement(ChatMessageEntity.encodeParts(restored.parts))
        assertTrue(encoded.toString().contains("\"system_event\""))
        assertTrue(encoded.toString().let { it.contains("group_announcement") && it.contains("updated") })
        assertNull(MessagePart(0, MessagePartType.Text, text = "x").wireExtra())
        assertEquals("p1", MessagePart(0, MessagePartType.Text, pollId = "p1").wireExtra()?.jsonObject?.get("poll_id")?.let { (it as JsonPrimitive).content })
    }

    @Test
    fun messageType_drivesSystemNoticeAndSentenceFallback() {
        val system = message(updatedRaw).copy(messageType = "system")
        assertTrue(system.isSystemType)
        assertTrue(system.isSystemNotice)
        assertEquals("Ana María 更新了群公告", system.visibleText())
        assertTrue(showsGroupAnnouncementViewAction(system, ChatRoomType.Group))
        // 其它 system 消息（无固定句式）同样居中展示原文。
        val otherSystem = message("Aviso del sistema").copy(messageType = "system")
        assertTrue(otherSystem.isSystemNotice)
        assertEquals("Aviso del sistema", otherSystem.visibleText())
        assertFalse(showsGroupAnnouncementViewAction(otherSystem, ChatRoomType.Group))
        // 明确的普通文字消息：同句式不当成系统消息、不本地化、无“查看”。
        val text = message(updatedRaw).copy(messageType = "text")
        assertFalse(text.isSystemNotice)
        assertNull(text.groupAnnouncement)
        assertEquals(updatedRaw, text.visibleText())
        assertFalse(showsGroupAnnouncementViewAction(text, ChatRoomType.Group))
        // 但普通消息若带群公告 extra，仍以 extra 为准。
        val tagged = message(updatedRaw, event("updated")).copy(messageType = "text")
        assertTrue(tagged.isSystemNotice)
        assertEquals("Ana María 更新了群公告", tagged.visibleText())
        // 系统消息不可复制，不出普通长按菜单里的正文复制。
        assertNull(com.redcode.im.androidapp.feature.chat.messageCopyText(system))
    }

    @Test
    fun systemEvent_coexistsWithV4ExtrasAndCacheFallbacks() {
        // v4 的 extra 编码（贴纸 / 链接预览 / 投票）同时带系统事件；WS 转换走同一个编码。
        val part =
            MessagePart(
                position = 0,
                type = MessagePartType.Text,
                text = updatedRaw,
                pollId = "p1",
                systemEvent = event("updated"),
            )
        val extra = com.redcode.im.androidapp.core.model.MessagePartExtras.encode(part)!!
        assertEquals("p1", (extra["poll_id"] as JsonPrimitive).content)
        assertEquals(event("updated"), MessageSystemEvent.fromExtra(extra))
        // 本地缓存：系统事件单独落 `system_event` 键，`extra` 键里不重复。
        val encoded = Json.parseToJsonElement(ChatMessageEntity.encodeParts(listOf(part))).toString()
        assertTrue(encoded.contains("\"system_event\":{"))
        assertFalse(encoded.contains("\"extra\":{\"system_event\""))
        assertEquals(event("updated"), ChatMessageEntity.fromDomain(message(updatedRaw, event("updated"))).toDomain().systemEvent)
        // 只在 `extra` 里带系统事件的缓存行（防御）同样能读出。
        val entity = ChatMessageEntity.fromDomain(message(updatedRaw))
        val extraOnly =
            entity.copy(
                partsJson =
                    "[{\"position\":0,\"type\":\"Text\",\"text\":\"$updatedRaw\"," +
                        "\"extra\":{\"system_event\":\"group_announcement\",\"action\":\"deleted\"}}]",
            )
        assertEquals("deleted", extraOnly.toDomain().systemEvent?.action)
        assertEquals("Ana María 删除了群公告", extraOnly.toDomain().visibleText())
    }

    @Test
    fun messageType_isParsedAndCached() {
        val json = Json { ignoreUnknownKeys = true }
        val parsed =
            json.decodeFromString(
                com.redcode.im.androidapp.data.chat.BackendChatMessage.serializer(),
                """{"id":"m1","room_id":"r1","sender_id":"u1","content":"$updatedRaw","message_type":"system",""" +
                    """"created_at":"2026-11-21T00:00:00Z","parts":[{"position":0,"part_type":"text","text":"$updatedRaw",""" +
                    """"extra":{"system_event":"group_announcement","action":"updated","actor_id":"u1"}}]}""",
            ).toDomain()
        assertEquals("system", parsed.messageType)
        assertEquals("updated", parsed.systemEvent?.action)
        val restored = ChatMessageEntity.fromDomain(parsed).toDomain()
        assertEquals("system", restored.messageType)
        assertEquals(parsed.systemEvent, restored.systemEvent)
        assertNull(ChatMessageEntity.fromDomain(message("hola")).toDomain().messageType)
    }

    @Test
    fun allLocales_haveSinglePlaceholderAndViewLabel() {
        val root = listOf(File("src/main/res"), File("app/src/main/res")).first { it.isDirectory }
        val dirs = listOf("values", "values-zh-rCN", "values-es", "values-de", "values-fr", "values-hi", "values-ja", "values-ru")
        dirs.forEach { dir ->
            val nodes = DocumentBuilderFactory.newInstance().newDocumentBuilder()
                .parse(File(root, "$dir/strings.xml")).getElementsByTagName("string")
            val strings = (0 until nodes.length).map { nodes.item(it) }.associate { it.attributes.getNamedItem("name").nodeValue to it.textContent }
            listOf("system_msg_group_announcement_updated", "system_msg_group_announcement_deleted").forEach { key ->
                val text = strings.getValue(key)
                assertEquals("$dir $key 占位符", 1, Regex("%1\\\$s").findAll(text).count())
                assertFalse("$dir $key 不应残留其它占位符", Regex("%(?!1\\\$s)\\S").containsMatchIn(text))
            }
            assertTrue("$dir 查看文案", strings.getValue("system_msg_group_announcement_view").isNotBlank())
        }
        val es = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(File(root, "values-es/strings.xml")).getElementsByTagName("string")
        val esStrings = (0 until es.length).map { es.item(it) }.associate { it.attributes.getNamedItem("name").nodeValue to it.textContent }
        // 西语模板与服务端原文句式一致，保证西语界面显示与服务端写入一致。
        assertEquals("%1\$s actualizó el anuncio del grupo", esStrings["system_msg_group_announcement_updated"])
        assertEquals("%1\$s eliminó el anuncio del grupo", esStrings["system_msg_group_announcement_deleted"])
        assertEquals("Ver", esStrings["system_msg_group_announcement_view"])
    }
}
