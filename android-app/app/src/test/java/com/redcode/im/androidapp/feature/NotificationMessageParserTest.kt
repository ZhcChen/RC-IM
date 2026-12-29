package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.feature.notifications.NotificationMessageParser
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class NotificationMessageParserTest {
    @Test
    fun fromWebSocket_usesKnownDirectChatForRealServerMessageWithoutRoutingMetadata() {
        val payload = buildJsonObject {
            put("type", "message")
            put("room_id", "room-1")
            put("message_id", "message-1")
            put("sender_id", "user-other")
            put("content", "hello")
        }

        val message = NotificationMessageParser.fromWebSocket(
            payload,
            listOf(chat("unrelated", "Other", ChatRoomType.Group), chat("room-1", "Alice", ChatRoomType.Direct)),
        )

        assertEquals("private", message?.roomType)
        assertEquals("Alice", message?.chatName)
        assertEquals("message-1", message?.messageId)
        assertEquals("hello", message?.text)
    }

    @Test
    fun fromWebSocket_usesKnownGroupTitleInsteadOfSenderOrStaleMetadata() {
        val payload = buildJsonObject {
            put("room_id", "room-1")
            put("room_type", "private")
            put("chat_name", "Old name")
            put("sender_nickname", "Alice")
        }

        val message = NotificationMessageParser.fromWebSocket(payload, listOf(chat("room-1", "Team", ChatRoomType.Group)))

        assertEquals("group", message?.roomType)
        assertEquals("Team", message?.chatName)
        assertEquals("Alice", message?.senderName)
    }

    @Test
    fun fromWebSocket_unknownRoomPreservesExplicitRoutingAndTitle() {
        val payload = buildJsonObject {
            put("room_id", "new-room")
            put("room_type", "direct")
            put("chat_name", "New chat")
        }

        val message = NotificationMessageParser.fromWebSocket(payload, listOf(chat("other", "Other", ChatRoomType.Group)))

        assertEquals("direct", message?.roomType)
        assertEquals("New chat", message?.chatName)
    }

    @Test
    fun fromWebSocket_blankKnownTitleRetainsPayloadFallback() {
        val payload = buildJsonObject {
            put("room_id", "room-1")
            put("chat_name", "Alice")
        }

        val message = NotificationMessageParser.fromWebSocket(payload, listOf(chat("room-1", " ", ChatRoomType.Direct)))

        assertEquals("private", message?.roomType)
        assertEquals("Alice", message?.chatName)
    }

    private fun chat(id: String, title: String, type: ChatRoomType) =
        ChatSummary(roomId = id, title = title, roomType = type, lastMessagePreview = "")

    @Test
    fun fromWebSocket_parsesMessageFields() {
        val payload =
            buildJsonObject {
                put("type", "message")
                put("room_id", "room-1")
                put("room_type", "private")
                put("message_id", "message-1")
                put("chat_name", "Alice")
                put("sender_name", "Alice")
                put("content", "你好")
            }

        val message = NotificationMessageParser.fromWebSocket(payload)

        assertEquals("room-1", message?.roomId)
        assertEquals("private", message?.roomType)
        assertEquals("message-1", message?.messageId)
        assertEquals("Alice", message?.chatName)
        assertEquals("Alice", message?.senderName)
        assertEquals("你好", message?.text)
    }

    @Test
    fun fromWebSocket_usesFallbacksForOptionalFields() {
        val payload =
            buildJsonObject {
                put("room_id", "room-1")
                put("sender_nickname", "Bob")
            }

        val message = NotificationMessageParser.fromWebSocket(payload)

        assertEquals("group", message?.roomType)
        assertEquals("新消息", message?.chatName)
        assertEquals("Bob", message?.senderName)
        assertEquals("收到一条新消息", message?.text)
        assertNull(message?.messageId)
    }

    @Test
    fun fromWebSocket_returnsNullWithoutRoomId() {
        val payload = buildJsonObject { put("type", "ping") }

        assertNull(NotificationMessageParser.fromWebSocket(payload))
    }

    @Test
    fun fromWebSocket_marksSystemMessagesForDedicatedPresentationAndPolicy() {
        val payload =
            buildJsonObject {
                put("room_id", "room-1")
                put("message_id", "message-system")
                put("sender_id", "user-a")
                put("message_type", "system")
                put("content", "你与 Alice 已成为好友，开始聊天吧！")
            }

        val message = NotificationMessageParser.fromWebSocket(payload)

        assertEquals("系统消息", message?.chatName)
        assertEquals("user-a", message?.senderId)
        assertEquals("system", message?.messageType)
        assertEquals(true, message?.isSystemMessage)
        assertEquals("", message?.senderName)
    }
}
