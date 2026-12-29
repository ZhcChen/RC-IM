package com.redcode.im.androidapp.feature.notifications

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class GroupInvitationNotificationTest {
    private fun ws(raw: String) = Json.parseToJsonElement(raw) as JsonObject

    private val wsInvite =
        """{"type":"group_invitation","invitation_id":"inv-1","room_id":"r-1","room_name":"Team","inviter_id":"u-1","inviter_name":"Ann"}"""

    @Test
    fun parsesWebSocketPayload() {
        val alert = GroupInvitationAlert.fromWebSocket(ws(wsInvite))!!
        assertEquals("inv-1", alert.invitationId)
        assertEquals("Team", alert.roomName)
        assertEquals("Ann", alert.inviterName)
        assertNull(GroupInvitationAlert.fromWebSocket(ws("""{"type":"group_invitation","room_id":"r"}""")))
    }

    @Test
    fun alertGate_deduplicatesByInvitationId() {
        val gate = GroupInvitationAlertGate()
        val first = GroupInvitationAlert.fromWebSocket(ws(wsInvite))!!
        assertTrue(gate.accept(first))
        assertFalse(gate.accept(first.copy(roomName = "renamed")))
        assertTrue(gate.accept(first.copy(invitationId = "inv-2")))
    }

    @Test
    fun alertNotification_usesIndependentIdSpaceAndInvitationRoute() {
        val message = GroupInvitationAlert.fromWebSocket(ws(wsInvite))!!.toNotificationMessage("T", "B")
        assertTrue(message.isGroupInvitation)
        assertEquals("group_invitation:inv-1", message.messageId)
        assertEquals("T", message.chatName)
        assertEquals("B", message.text)
    }

    @Test
    fun routing_recognizesOnlyGroupEventInvited() {
        assertTrue(GroupInvitationPush.matches("group_event", "invited"))
        assertFalse(GroupInvitationPush.matches("group_event", "removed"))
        assertFalse(GroupInvitationPush.matches("group_event", null))
        assertFalse(GroupInvitationPush.matches("message", "invited"))
        assertFalse(GroupInvitationPush.matches(null, null))
        assertEquals("redcode.notification.type", NotificationIntents.EXTRA_TYPE)
    }

    @Test
    fun pushPayload_parsesGroupInvitationAndPolicyShowsIt() {
        val payload =
            PushPayload.parse(
                data = mapOf("type" to "group_event", "event" to "invited", "room_id" to "r-1", "room_name" to "Team"),
                notificationTitle = "Te han invitado a un grupo",
                notificationBody = "Team",
            )
        assertEquals("group_event", payload.type)
        assertEquals("invited", payload.event)
        val decision =
            PushMessagePolicy.decide(payload, PushPresence(appInForeground = true, activeRoomId = "r-1"), true, "me")
        val message = (decision as PushRenderDecision.Show).message
        assertTrue(message.isGroupInvitation)
        assertNotNull(message.roomId)
        // 非邀请的 group_event 不应被识别为邀请。
        val other = PushPayload.parse(mapOf("type" to "group_event", "event" to "dissolved", "room_id" to "r-1"), "t", "b")
        val otherMessage = (PushMessagePolicy.decide(other, PushPresence(false, null), true, "me") as PushRenderDecision.Show).message
        assertFalse(otherMessage.isGroupInvitation)
    }
}
