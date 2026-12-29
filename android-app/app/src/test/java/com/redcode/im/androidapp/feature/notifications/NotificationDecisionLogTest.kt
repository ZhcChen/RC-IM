package com.redcode.im.androidapp.feature.notifications

import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.core.logging.MemoryLogSink
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import java.time.ZoneOffset
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

/** 本地通知是否显示与跳过原因（T040）：决策覆盖每个原因，日志只含 ID 与状态、不含正文。 */
class NotificationDecisionLogTest {
    private val sink = MemoryLogSink(ZoneOffset.UTC)

    @Before
    fun setUp() = AppLog.install(sink, clock = { 0L })

    @After
    fun tearDown() = AppLog.install(null)

    private val secret = "texto privado 13812345678"

    private fun message(
        roomId: String = "room-1",
        senderId: String? = "user-b",
        text: String = secret,
        type: String? = "text",
    ) = NotificationMessage(roomId, "group", "Grupo", "B", text, messageId = "msg-1", senderId = senderId, messageType = type)

    private fun input(
        enabled: Boolean = true,
        foreground: Boolean = false,
        activeRoomId: String? = null,
        mode: ChatNotificationMode? = ChatNotificationMode.All,
        isGroup: Boolean = true,
        mentions: Set<String> = emptySet(),
    ) = LiveNotificationInput(foreground, enabled, activeRoomId, "user-a", mode, isGroup, mentions)

    @Test
    fun decide_coversEverySkipReason() {
        assertEquals(NotificationSkipReason.NotificationsDisabled, LiveNotificationDecider.decide(message(), input(enabled = false)))
        assertEquals(NotificationSkipReason.OwnMessage, LiveNotificationDecider.decide(message(senderId = "user-a"), input()))
        assertEquals(NotificationSkipReason.RoomMuted, LiveNotificationDecider.decide(message(), input(mode = ChatNotificationMode.Muted)))
        assertEquals(
            NotificationSkipReason.MentionsOnlyNotMentioned,
            LiveNotificationDecider.decide(message(), input(mode = ChatNotificationMode.MentionsOnly)),
        )
        assertEquals(
            NotificationSkipReason.ForegroundViewingRoom,
            LiveNotificationDecider.decide(message(), input(foreground = true, activeRoomId = "room-1")),
        )
    }

    @Test
    fun decide_showsWhenAllowed() {
        assertNull(LiveNotificationDecider.decide(message(), input()))
        // 未知会话按“全部”处理；前台但看的是别的会话照常提醒。
        assertNull(LiveNotificationDecider.decide(message(), input(mode = null, foreground = true, activeRoomId = "room-2")))
        // 仅提及：@所有人 或事件里显式提及自己。
        assertNull(LiveNotificationDecider.decide(message(text = "hola @all"), input(mode = ChatNotificationMode.MentionsOnly)))
        assertNull(LiveNotificationDecider.decide(message(), input(mode = ChatNotificationMode.MentionsOnly, mentions = setOf("user-a"))))
        // 系统消息沿用旧行为：前台正看着也提醒，但静音会话不提醒。
        assertNull(LiveNotificationDecider.decide(message(type = "system", senderId = "user-a"), input(foreground = true, activeRoomId = "room-1")))
        assertEquals(
            NotificationSkipReason.RoomMuted,
            LiveNotificationDecider.decide(message(type = "system"), input(mode = ChatNotificationMode.Muted)),
        )
    }

    @Test
    fun mentionedUserIds_readsBothKeys() {
        val payload = Json.parseToJsonElement("""{"mentions":["u1"],"mentioned_user_ids":["u2",""],"content":"x"}""") as JsonObject
        assertEquals(setOf("u1", "u2"), LiveNotificationDecider.mentionedUserIds(payload))
    }

    @Test
    fun logLines_containIdsAndContextButNoContent() {
        val context =
            NotificationDecisionLog.context(source = "ws", mode = ChatNotificationMode.MentionsOnly, appInForeground = true, activeRoomId = null, preview = false)
        NotificationDecisionLog.skip(NotificationSkipReason.MentionsOnlyNotMentioned, message(), context)
        NotificationDecisionLog.skip(NotificationSkipReason.PermissionDenied, message(), "source=fcm foreground=false open_room=-")
        NotificationDecisionLog.skip(NotificationSkipReason.Duplicate, message(), "")
        NotificationDecisionLog.shown(message().copy(diagnostics = context), channelImportance = "high")
        assertEquals(
            listOf(
                "1970-01-01T00:00:00.000+00:00 INFO  [notify] skip reason=mentions-only-not-mentioned room=room-1 msg=msg-1 type=text " +
                    "source=ws mode=mentions-only foreground=true open_room=- preview=false",
                "1970-01-01T00:00:00.000+00:00 INFO  [notify] skip reason=permission-denied room=room-1 msg=msg-1 type=text source=fcm foreground=false open_room=-",
                "1970-01-01T00:00:00.000+00:00 INFO  [notify] skip reason=duplicate room=room-1 msg=msg-1 type=text",
                "1970-01-01T00:00:00.000+00:00 INFO  [notify] shown room=room-1 msg=msg-1 type=text channel_importance=high " +
                    "source=ws mode=mentions-only foreground=true open_room=- preview=false",
            ),
            sink.lines,
        )
        sink.lines.forEach { assertFalse(it, it.contains("privado") || it.contains("13812345678")) }
    }

    @Test
    fun blockAndPushReasons_mapToLogCodes() {
        assertEquals("notifications-disabled", NotificationBlockReason.AppDisabled.skipReason().code)
        assertEquals("system-notifications-off", NotificationBlockReason.SystemDisabled.skipReason().code)
        assertEquals("permission-denied", NotificationBlockReason.RuntimePermissionDenied.skipReason().code)
        assertEquals("foreground-viewing-room", PushSkipReason.ActiveRoomInForeground.logReason().code)
        assertEquals("own-message", PushSkipReason.OwnMessage.logReason().code)
        assertTrue(NotificationSkipReason.entries.map { it.code }.toSet().size == NotificationSkipReason.entries.size)
    }
}
