package com.redcode.im.androidapp.feature.notifications

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class PushMessagePolicyTest {
    private val messageData =
        mapOf(
            "type" to "message",
            "room_id" to "room-1",
            "message_id" to "m-1",
            "room_type" to "private",
            "sender_id" to "u-bob",
            "sender_name" to "Bob",
            "chat_name" to "Bob",
            "push_id" to "p-1",
        )
    private val background = PushPresence(appInForeground = false, activeRoomId = null)

    private fun decide(
        payload: PushPayload,
        presence: PushPresence = background,
        enabled: Boolean = true,
        me: String? = "u-alice",
    ) = PushMessagePolicy.decide(payload, presence, enabled, me)

    @Test
    fun parsesServerMessagePayload() {
        val payload = PushPayload.parse(messageData, "Bob", "你好")
        assertEquals("message", payload.type)
        assertEquals("room-1", payload.roomId)
        assertEquals("m-1", payload.messageId)
        assertEquals("private", payload.roomType)
        assertEquals("Bob", payload.title)
        assertEquals("你好", payload.body)
    }

    @Test
    fun missingTypeDefaultsToMessageAndTitleFallsBackToChatName() {
        val payload = PushPayload.parse(mapOf("room_id" to "r", "chat_name" to "群聊"), null, "hi")
        assertEquals(PushPayload.TYPE_MESSAGE, payload.type)
        assertEquals("群聊", payload.title)
    }

    @Test
    fun blankValuesAreTreatedAsAbsent() {
        val payload = PushPayload.parse(mapOf("room_id" to "  ", "message_id" to ""), "t", "b")
        assertEquals(null, payload.roomId)
        assertEquals(null, payload.messageId)
    }

    @Test
    fun showsMessageNotificationInBackground() {
        val decision = decide(PushPayload.parse(messageData, "Bob", "你好"))
        val message = (decision as PushRenderDecision.Show).message
        assertEquals("room-1", message.roomId)
        assertEquals("Bob", message.chatName)
        assertEquals("你好", message.text)
        assertEquals("m-1", message.messageId)
        assertEquals("private", message.roomType)
    }

    @Test
    fun skipsWhenForegroundInSameRoomButShowsForOtherRoom() {
        val payload = PushPayload.parse(messageData, "Bob", "你好")
        assertEquals(
            PushRenderDecision.Skip(PushSkipReason.ActiveRoomInForeground),
            decide(payload, PushPresence(true, "room-1")),
        )
        assertTrue(decide(payload, PushPresence(true, "room-2")) is PushRenderDecision.Show)
        // 在后台时即使记录的 activeRoom 相同也要提醒
        assertTrue(decide(payload, PushPresence(false, "room-1")) is PushRenderDecision.Show)
    }

    @Test
    fun skipsWhenDisabledEmptyOrOwnMessage() {
        val payload = PushPayload.parse(messageData, "Bob", "你好")
        assertEquals(PushRenderDecision.Skip(PushSkipReason.NotificationsDisabled), decide(payload, enabled = false))
        assertEquals(PushRenderDecision.Skip(PushSkipReason.OwnMessage), decide(payload, me = "u-bob"))
        assertEquals(
            PushRenderDecision.Skip(PushSkipReason.EmptyContent),
            decide(PushPayload.parse(emptyMap(), null, null)),
        )
    }

    @Test
    fun friendRequestHasNoRoomAndOpensAppOnly() {
        val payload =
            PushPayload.parse(
                mapOf("type" to "friend_request", "request_id" to "req-1", "requester_name" to "Carol"),
                "好友请求",
                "Carol 请求添加你为好友",
            )
        val message = (decide(payload, PushPresence(true, "room-1")) as PushRenderDecision.Show).message
        assertEquals("", message.roomId)
        assertEquals("req-1", message.messageId)
        assertEquals("好友请求", message.chatName)
    }

    @Test
    fun groupEventKeepsRoomForNavigation() {
        val payload =
            PushPayload.parse(mapOf("type" to "group_event", "event" to "invited", "room_id" to "g-1", "room_name" to "项目群"), null, "你被邀请")
        val message = (decide(payload) as PushRenderDecision.Show).message
        assertEquals("g-1", message.roomId)
        assertEquals("项目群", message.chatName)
    }

    @Test
    fun deduperAllowsFirstOccurrenceOnly() {
        val deduper = RecentMessageDeduper(capacity = 2)
        assertTrue(deduper.firstSeen("a"))
        assertFalse(deduper.firstSeen("a"))
        assertTrue(deduper.firstSeen(null))
        assertTrue(deduper.firstSeen(null))
        assertTrue(deduper.firstSeen(""))
        // 超过容量后最旧的被淘汰
        assertTrue(deduper.firstSeen("b"))
        assertTrue(deduper.firstSeen("c"))
        assertTrue(deduper.firstSeen("a"))
    }
}
