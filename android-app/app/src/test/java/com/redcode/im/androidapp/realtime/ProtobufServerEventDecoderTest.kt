package com.redcode.im.androidapp.realtime

import java.io.File
import java.math.BigDecimal
import java.util.Base64
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test

class ProtobufServerEventDecoderTest {
    @Test
    fun serverFixtures_decodeToSameShapeAsServerJson() {
        val events = fixtureEvents()
        val names = events.map { it.jsonObject.getValue("name").jsonPrimitive.content }.toSet()
        // 019：夹具并入 entitlements_update、messages_hidden、chat_deleted、user_qr_token_update（26 → 30 种），
        // 以及 message_update 的 recall 变体（deleted_reason / deleted_by）与 room_history_cleared 的 for_both 变体（for_both / retained）。
        assertEquals("夹具应覆盖全部 30 种 ServerEvent", 30, names.size)
        assertTrue(names.containsAll(setOf("entitlements_update", "messages_hidden", "chat_deleted", "user_qr_token_update")))
        val variants = events.map { it.jsonObject.getValue("name").jsonPrimitive.content to it.jsonObject.getValue("variant").jsonPrimitive.content }.toSet()
        assertTrue(("message_update" to "recall") in variants && ("room_history_cleared" to "for_both") in variants)

        events.forEach { item ->
            val entry = item.jsonObject
            val label = "${entry.getValue("name").jsonPrimitive.content}/${entry.getValue("variant").jsonPrimitive.content}"
            val bytes = Base64.getDecoder().decode(entry.getValue("protobuf_base64").jsonPrimitive.content)
            val result = ProtobufServerEventDecoder.decode(bytes)
            if (result !is ProtobufDecodeResult.Event) fail("$label 解码失败: $result")
            result as ProtobufDecodeResult.Event
            assertJsonEquivalent(label, entry.getValue("json"), result.payload)
        }
    }

    @Test
    fun proto2Fixtures_restoreToSameShapeAsServerJson() {
        val messages = fixtureEvents().map { it.jsonObject }.filter { it.containsKey("protobuf2_base64") }
        assertEquals(
            "夹具中全部消息事件都应带 protobuf2_base64",
            fixtureEvents().map { it.jsonObject }.filter { it.getValue("name").jsonPrimitive.content == "message" }.size,
            messages.size,
        )
        assertEquals(setOf("text", "full", "minimal"), messages.map { it.getValue("variant").jsonPrimitive.content }.toSet())

        messages.forEach { entry ->
            val label = "message_v2/${entry.getValue("variant").jsonPrimitive.content}"
            val bytes = Base64.getDecoder().decode(entry.getValue("protobuf2_base64").jsonPrimitive.content)
            val result = ProtobufServerEventDecoder.decode(bytes)
            if (result !is ProtobufDecodeResult.Event) fail("$label 解码失败: $result")
            result as ProtobufDecodeResult.Event
            assertJsonEquivalent(label, entry.getValue("json"), result.payload)
            // 与 v1 帧还原结果键集合、键序完全一致。
            val v1 = fixture("message", entry.getValue("variant").jsonPrimitive.content)
            assertEquals(label, v1.keys.toList(), result.payload.keys.toList())
            assertEquals(label, v1, result.payload)
        }
    }

    @Test
    fun roomSeq_decodesFromProtoAndProto2AndIsOmittedWhenAbsentOrZero() {
        fun varint(value: Long): ByteArray {
            val out = java.io.ByteArrayOutputStream()
            var v = value
            while (v >= 0x80) {
                out.write(((v and 0x7F) or 0x80).toInt())
                v = v ushr 7
            }
            out.write(v.toInt())
            return out.toByteArray()
        }
        fun field(number: Int, wire: Int, payload: ByteArray) = varint(((number shl 3) or wire).toLong()) + payload
        fun lenField(number: Int, bytes: ByteArray) = field(number, 2, varint(bytes.size.toLong()) + bytes)
        fun decode(eventField: Int, inner: ByteArray): JsonObject =
            (ProtobufServerEventDecoder.decode(lenField(eventField, inner)) as ProtobufDecodeResult.Event).payload

        // ServerMessage（oneof 字段 4）：room_id = 3，room_seq = 16。
        val withSeq = decode(4, lenField(3, "room-1".toByteArray()) + field(16, 0, varint(42)))
        assertEquals("42", withSeq.getValue("room_seq").jsonPrimitive.content)
        val zero = decode(4, lenField(3, "room-1".toByteArray()) + field(16, 0, varint(0)))
        assertFalse("0 表示无序号，键省略", zero.containsKey("room_seq"))
        val absent = decode(4, lenField(3, "room-1".toByteArray()))
        assertFalse(absent.containsKey("room_seq"))

        // ServerMessageV2（oneof 字段 27）：还原为 v1 同形后同样带 room_seq。
        val v2 = decode(27, field(16, 0, varint(1_000_000_007)))
        assertEquals("1000000007", v2.getValue("room_seq").jsonPrimitive.content)
        val v2Absent = decode(27, ByteArray(0))
        assertFalse(v2Absent.containsKey("room_seq"))
    }

    @Test
    fun mentionFields_decodeFromProtoAndProto2AndAreOmittedWhenAbsent() {
        fun varint(value: Long): ByteArray {
            val out = java.io.ByteArrayOutputStream()
            var v = value
            while (v >= 0x80) {
                out.write(((v and 0x7F) or 0x80).toInt())
                v = v ushr 7
            }
            out.write(v.toInt())
            return out.toByteArray()
        }
        fun field(number: Int, wire: Int, payload: ByteArray) = varint(((number shl 3) or wire).toLong()) + payload
        fun lenField(number: Int, bytes: ByteArray) = field(number, 2, varint(bytes.size.toLong()) + bytes)
        fun decode(eventField: Int, inner: ByteArray): JsonObject =
            (ProtobufServerEventDecoder.decode(lenField(eventField, inner)) as ProtobufDecodeResult.Event).payload

        // ServerMessage（oneof 字段 4）：17 repeated string mentioned_user_ids、18 bool mention_all。
        val message =
            decode(
                4,
                lenField(3, "room-1".toByteArray()) + lenField(17, "u1".toByteArray()) + lenField(17, "u2".toByteArray()) + field(18, 0, varint(1)),
            )
        assertEquals(listOf("u1", "u2"), message.getValue("mentioned_user_ids").jsonArray.map { it.jsonPrimitive.content })
        assertEquals("true", message.getValue("mention_all").jsonPrimitive.content)
        // 没有 @（旧服务端 / 未设置）：两个键整体省略；mention_all=false 同样省略。
        val plain = decode(4, lenField(3, "room-1".toByteArray()) + field(18, 0, varint(0)))
        assertFalse(plain.containsKey("mentioned_user_ids"))
        assertFalse(plain.containsKey("mention_all"))
        // ServerMessageV2（oneof 字段 27）：还原为 v1 同形后同样带两个字段，键序在 room_seq 之后。
        val v2 = decode(27, field(16, 0, varint(7)) + lenField(17, "u9".toByteArray()) + field(18, 0, varint(1)))
        assertEquals(listOf("u9"), v2.getValue("mentioned_user_ids").jsonArray.map { it.jsonPrimitive.content })
        assertEquals("true", v2.getValue("mention_all").jsonPrimitive.content)
        assertEquals(listOf("room_seq", "mentioned_user_ids", "mention_all"), v2.keys.toList().takeLast(3))
        val v2Absent = decode(27, ByteArray(0))
        assertFalse(v2Absent.containsKey("mentioned_user_ids"))
        assertFalse(v2Absent.containsKey("mention_all"))
    }

    @Test
    fun proto2Timestamp_matchesChronoRfc3339Precision() {
        // 2026-11-15T08:30:01Z = 1_794_731_401 秒
        val base = 1_794_731_401_000_000L
        assertEquals("2026-11-15T08:30:01+00:00", ProtobufServerEventDecoder.formatTimestampMicros(base))
        assertEquals("2026-11-15T08:30:01.123456+00:00", ProtobufServerEventDecoder.formatTimestampMicros(base + 123_456))
        assertEquals("2026-11-15T08:30:01.120+00:00", ProtobufServerEventDecoder.formatTimestampMicros(base + 120_000))
        assertEquals("2026-11-15T08:30:01.001+00:00", ProtobufServerEventDecoder.formatTimestampMicros(base + 1_000))
        assertEquals("2026-11-15T08:30:01.000001+00:00", ProtobufServerEventDecoder.formatTimestampMicros(base + 1))
        assertEquals("2026-11-15T08:30:01.100010+00:00", ProtobufServerEventDecoder.formatTimestampMicros(base + 100_010))
        assertEquals("1970-01-01T00:00:00+00:00", ProtobufServerEventDecoder.formatTimestampMicros(0))
        assertEquals("1969-12-31T23:59:59.999999+00:00", ProtobufServerEventDecoder.formatTimestampMicros(-1))
    }

    @Test
    fun proto2InvalidUuidLength_returnsFailure() {
        // message_v2(27){ id = 3 字节 }
        val body = byteArrayOf(0x0A, 0x03, 0x01, 0x02, 0x03)
        val frame = byteArrayOf(0xDA.toByte(), 0x01, body.size.toByte()) + body
        assertTrue(ProtobufServerEventDecoder.decode(frame) is ProtobufDecodeResult.Failure)
    }

    @Test
    fun largeInt64AndNegativeInt32_followProtobufRules() {
        val message = fixture("message", "full")
        val attachment =
            message.getValue("parts").jsonArray[1].jsonObject.getValue("attachment").jsonObject
        assertEquals(123_456_789_012L, attachment.getValue("size").jsonPrimitive.content.toLong())

        // typing_update(22){ room_id="r", expires_in_ms=-1 }：负数 int32 是 10 字节补码 varint。
        val negative = byteArrayOf(0x08, 0xFF.toByte(), 0xFF.toByte(), 0xFF.toByte(), 0xFF.toByte(), 0xFF.toByte(), 0xFF.toByte(), 0xFF.toByte(), 0xFF.toByte(), 0xFF.toByte(), 0x01)
        val body = byteArrayOf(0x0A, 0x01, 'r'.code.toByte()) + byteArrayOf(0x20) + negative.copyOfRange(1, negative.size)
        val frame = byteArrayOf(0xB2.toByte(), 0x01, body.size.toByte()) + body
        val payload = (ProtobufServerEventDecoder.decode(frame) as ProtobufDecodeResult.Event).payload
        assertEquals("typing_update", payload.getValue("type").jsonPrimitive.content)
        assertEquals(-1, payload.getValue("expires_in_ms").jsonPrimitive.content.toInt())
        assertEquals(false, payload.getValue("is_typing").jsonPrimitive.content.toBoolean())
        assertEquals("", payload.getValue("user_id").jsonPrimitive.content)
    }

    // ---------- 011：会话分组与标为未读事件（服务端夹具尚未收录，按 api/proto/ws.proto 手工编码） ----------

    private fun varint(value: Int): ByteArray {
        var v = value
        val out = mutableListOf<Byte>()
        while (v >= 0x80) {
            out += ((v and 0x7F) or 0x80).toByte()
            v = v ushr 7
        }
        out += v.toByte()
        return out.toByteArray()
    }

    private fun len(field: Int, body: ByteArray): ByteArray = varint((field shl 3) or 2) + varint(body.size) + body

    private fun str(field: Int, value: String): ByteArray = len(field, value.toByteArray(Charsets.UTF_8))

    private fun int(field: Int, value: Int): ByteArray = varint(field shl 3) + varint(value)

    @Test
    fun messageRead_decodesOptionalWatermarkFields() {
        // ServerEvent.message_read = 5 { room_id 1, message_id 2, reader_id 3, read_at 4, read_until_at 5 (optional), unread_count 6 (optional) }
        val base = str(1, "room-a") + str(2, "m-2") + str(3, "user-b") + str(4, "2026-11-24T10:00:05+00:00")
        val withWatermark =
            (ProtobufServerEventDecoder.decode(len(5, base + str(5, "2026-11-24T09:59:58.123456+00:00") + int(6, 3))) as ProtobufDecodeResult.Event).payload
        assertEquals("message_read", withWatermark.getValue("type").jsonPrimitive.content)
        assertEquals("2026-11-24T09:59:58.123456+00:00", withWatermark.getValue("read_until_at").jsonPrimitive.content)
        assertEquals(3L, withWatermark.getValue("unread_count").jsonPrimitive.content.toLong())

        // 旧服务端：没有 5 / 6，输出 null（与 JSON 缺失等价），其余字段不变。
        val legacy = (ProtobufServerEventDecoder.decode(len(5, base)) as ProtobufDecodeResult.Event).payload
        assertEquals("m-2", legacy.getValue("message_id").jsonPrimitive.content)
        assertEquals(JsonNull, legacy.getValue("read_until_at"))
        assertEquals(JsonNull, legacy.getValue("unread_count"))
    }

    @Test
    fun roomMarkedUnreadUpdate_decodesRepeatedRoomIdsAndFlags() {
        // ServerEvent.room_marked_unread_update = 30 { room_ids = 1 (repeated), marked_unread = 2, marked_unread_at = 3, read_all = 4 }
        val body = str(1, "room-a") + str(1, "room-b") + int(2, 1) + str(3, "2026-11-20T10:00:00+00:00")
        val payload = (ProtobufServerEventDecoder.decode(len(30, body)) as ProtobufDecodeResult.Event).payload
        assertEquals("room_marked_unread_update", payload.getValue("type").jsonPrimitive.content)
        assertEquals(listOf("room-a", "room-b"), payload.getValue("room_ids").jsonArray.map { it.jsonPrimitive.content })
        assertEquals(JsonPrimitive(true), payload.getValue("marked_unread"))
        assertEquals("2026-11-20T10:00:00+00:00", payload.getValue("marked_unread_at").jsonPrimitive.content)
        assertEquals(JsonPrimitive(false), payload.getValue("read_all"))

        // 全部已读：没有房间、没有时间（proto3 默认值不上线）→ 空数组、null、read_all = true。
        val readAll = (ProtobufServerEventDecoder.decode(len(30, int(4, 1))) as ProtobufDecodeResult.Event).payload
        assertEquals(JsonArray(emptyList()), readAll.getValue("room_ids"))
        assertEquals(JsonPrimitive(false), readAll.getValue("marked_unread"))
        assertEquals(JsonNull, readAll.getValue("marked_unread_at"))
        assertEquals(JsonPrimitive(true), readAll.getValue("read_all"))
    }

    @Test
    fun chatFoldersUpdate_decodesFoldersWithRoomArraysAndNullableFields() {
        // ChatFolder { id=1, name=2, emoji=3, include_types=4, include_room_ids=5, exclude_flags=6, exclude_room_ids=7, position=8, created_at=9, updated_at=10, deleted_at=11 }
        val active =
            str(1, "f1") + str(2, "Clientes") + str(3, "⭐") + int(4, 9) + str(5, "r1") + str(5, "r2") + int(6, 1) + str(7, "r9") + int(8, 3) +
                str(9, "2026-11-20T08:00:00.000000Z") + str(10, "2026-11-20T09:00:00.000000Z")
        val deleted = str(1, "f2") + str(2, "Viejo") + str(10, "2026-11-20T09:30:00.000000Z") + str(11, "2026-11-20T09:30:00.000000Z")
        val payload = (ProtobufServerEventDecoder.decode(len(29, len(1, active) + len(1, deleted))) as ProtobufDecodeResult.Event).payload
        assertEquals("chat_folders_update", payload.getValue("type").jsonPrimitive.content)
        val folders = payload.getValue("folders").jsonArray.map { it.jsonObject }
        assertEquals(2, folders.size)
        assertEquals("Clientes", folders[0].getValue("name").jsonPrimitive.content)
        assertEquals("⭐", folders[0].getValue("emoji").jsonPrimitive.content)
        assertEquals(JsonPrimitive(9), folders[0].getValue("include_types"))
        assertEquals(listOf("r1", "r2"), folders[0].getValue("include_room_ids").jsonArray.map { it.jsonPrimitive.content })
        assertEquals(JsonPrimitive(1), folders[0].getValue("exclude_flags"))
        assertEquals(listOf("r9"), folders[0].getValue("exclude_room_ids").jsonArray.map { it.jsonPrimitive.content })
        assertEquals(JsonPrimitive(3), folders[0].getValue("position"))
        assertEquals(JsonNull, folders[0].getValue("deleted_at"))
        // 第二个分组：没有表情、没有房间，已软删除。
        assertEquals(JsonNull, folders[1].getValue("emoji"))
        assertEquals(JsonArray(emptyList()), folders[1].getValue("include_room_ids"))
        assertEquals(JsonPrimitive(0), folders[1].getValue("include_types"))
        assertEquals("2026-11-20T09:30:00.000000Z", folders[1].getValue("deleted_at").jsonPrimitive.content)
        // 解码结果可以直接按 HTTP 的分组对象解析。
        val dto = Json { ignoreUnknownKeys = true }.decodeFromJsonElement(com.redcode.im.androidapp.data.chat.BackendChatFolder.serializer(), folders[0])
        assertEquals(setOf("r1", "r2"), dto.toDomain().includeRoomIds)
    }

    @Test
    fun userSettingsUpdate_decodesFieldsAndRestoresProto3Defaults() {
        // ServerEvent.user_settings_update = 28：只编码非默认值；省略的 false / 0 由解码器补回，空 updated_at 为 null。
        val body = int(1, 2) + int(3, 1) + int(5, 0) + int(6, 1) + int(9, 1) + str(10, "2026-11-20T10:00:00.000001Z") + int(11, 1)
        val payload = (ProtobufServerEventDecoder.decode(len(28, body)) as ProtobufDecodeResult.Event).payload
        assertEquals("user_settings_update", payload.getValue("type").jsonPrimitive.content)
        assertEquals(2, payload.getValue("last_seen_visibility").jsonPrimitive.content.toInt())
        assertEquals(0, payload.getValue("phone_visibility").jsonPrimitive.content.toInt())
        assertEquals(1, payload.getValue("friend_request_policy").jsonPrimitive.content.toInt())
        assertEquals("false", payload.getValue("discoverable_by_phone").jsonPrimitive.content)
        assertEquals("true", payload.getValue("notify_private").jsonPrimitive.content)
        assertEquals("true", payload.getValue("room_notifications_reset").jsonPrimitive.content)
        val event = com.redcode.im.androidapp.data.usersettings.UserSettingsJson.event(payload)
        assertEquals(com.redcode.im.androidapp.data.usersettings.V4PrivacyAudience.Nobody, event.settings.lastSeenVisibility)
        assertEquals(com.redcode.im.androidapp.data.usersettings.V4PrivacyAudience.Everyone, event.settings.phoneVisibility)
        assertEquals(false, event.settings.notifyGroup)
        assertEquals(java.time.Instant.parse("2026-11-20T10:00:00.000001Z"), event.settings.updatedAt)
        assertEquals(true, event.roomNotificationsReset)

        val empty = (ProtobufServerEventDecoder.decode(len(28, ByteArray(0))) as ProtobufDecodeResult.Event).payload
        assertEquals(JsonNull, empty.getValue("updated_at"))
        assertEquals(null, com.redcode.im.androidapp.data.usersettings.UserSettingsJson.event(empty).settings.updatedAt)
    }

    // ---------- 014 / 019：权益、仅自己删除、删除聊天、二维码令牌与新增字段（按 api/proto/ws.proto 手工编码） ----------

    @Test
    fun messageUpdate_decodesDeletedReasonAndDeletedBy() {
        // ServerMessageUpdate { room_id 1, message_id 2, is_deleted 3, deleted_at 4, update_type 5, ..., deleted_reason 10, deleted_by 11 }
        val base = str(1, "room-a") + str(2, "m-1") + int(3, 1) + str(4, "2026-11-26T08:00:00+00:00") + str(5, "deleted")
        val withReason = (ProtobufServerEventDecoder.decode(len(6, base + int(10, 2) + str(11, "admin-1"))) as ProtobufDecodeResult.Event).payload
        assertEquals("message_update", withReason.getValue("type").jsonPrimitive.content)
        assertEquals(2, withReason.getValue("deleted_reason").jsonPrimitive.content.toInt())
        assertEquals("admin-1", withReason.getValue("deleted_by").jsonPrimitive.content)
        // 旧服务端：0 / 空串 = 未携带 → null（与 JSON 缺失等价）。
        val legacy = (ProtobufServerEventDecoder.decode(len(6, base)) as ProtobufDecodeResult.Event).payload
        assertEquals(JsonNull, legacy.getValue("deleted_reason"))
        assertEquals(JsonNull, legacy.getValue("deleted_by"))
    }

    @Test
    fun roomHistoryCleared_decodesRetainedForBothAndReason() {
        val base = str(1, "room-a") + str(2, "user-b") + str(3, "2026-11-26T08:00:00+00:00")
        val retained = (ProtobufServerEventDecoder.decode(len(19, base + int(4, 4) + int(5, 1) + int(6, 1))) as ProtobufDecodeResult.Event).payload
        assertEquals(4, retained.getValue("deleted_reason").jsonPrimitive.content.toInt())
        assertEquals(JsonPrimitive(true), retained.getValue("for_both"))
        assertEquals(JsonPrimitive(true), retained.getValue("retained"))
        // 未携带新字段：全部为 null（JSON 推送不输出这些键）。
        val legacy = (ProtobufServerEventDecoder.decode(len(19, base)) as ProtobufDecodeResult.Event).payload
        assertEquals(JsonNull, legacy.getValue("deleted_reason"))
        assertEquals(JsonNull, legacy.getValue("for_both"))
        assertEquals(JsonNull, legacy.getValue("retained"))
    }

    @Test
    fun messagesHiddenChatDeletedAndQrToken_decodeToJsonShape() {
        val hidden = (ProtobufServerEventDecoder.decode(len(40, str(1, "room-a") + str(2, "m-1") + str(2, "m-2"))) as ProtobufDecodeResult.Event).payload
        assertEquals("messages_hidden", hidden.getValue("type").jsonPrimitive.content)
        assertEquals(listOf("m-1", "m-2"), hidden.getValue("message_ids").jsonArray.map { it.jsonPrimitive.content })

        val deleted = (ProtobufServerEventDecoder.decode(len(41, str(1, "room-a") + str(2, "2026-11-26T12:00:00.123456+00:00") + int(4, 1))) as ProtobufDecodeResult.Event).payload
        assertEquals("chat_deleted", deleted.getValue("type").jsonPrimitive.content)
        assertEquals("2026-11-26T12:00:00.123456+00:00", deleted.getValue("deleted_at").jsonPrimitive.content)
        assertEquals(JsonPrimitive(false), deleted.getValue("for_both"))
        assertEquals(JsonPrimitive(true), deleted.getValue("left_group"))

        val qr =
            (ProtobufServerEventDecoder.decode(len(42, str(1, "tok") + str(2, "2026-11-26T12:00:00+00:00") + str(3, "https://www.imchatly.com/u/tok") + str(4, "redcode-im://u/tok")))
                as ProtobufDecodeResult.Event).payload
        assertEquals("user_qr_token_update", qr.getValue("type").jsonPrimitive.content)
        assertEquals("redcode-im://u/tok", qr.getValue("qr_content").jsonPrimitive.content)
    }

    @Test
    fun entitlementsUpdate_restoresDataObject() {
        val data = """{"version":"v1","entitlements":{"msg.view_recalled":true,"chat.peer_history_view":false},"next_change_at":null}"""
        val payload = (ProtobufServerEventDecoder.decode(len(31, str(1, "granted") + str(2, "zh_customer") + str(3, data))) as ProtobufDecodeResult.Event).payload
        assertEquals("entitlements_update", payload.getValue("type").jsonPrimitive.content)
        assertEquals("zh_customer", payload.getValue("plan_code").jsonPrimitive.content)
        val parsed = com.redcode.im.androidapp.data.entitlements.EntitlementsJson.fromEvent(payload)!!
        assertEquals(true, parsed.viewRecalled)
        assertEquals(false, parsed.peerHistoryView)
        assertEquals("v1", parsed.version)
    }

    @Test
    fun userSettingsUpdate_decodes019Fields() {
        val body = int(12, 1) + int(20, 1) + str(22, "es") + str(23, "zh") + str(23, "en")
        val payload = (ProtobufServerEventDecoder.decode(len(28, body)) as ProtobufDecodeResult.Event).payload
        assertEquals(1, payload.getValue("group_invite_policy").jsonPrimitive.content.toInt())
        assertEquals(JsonPrimitive(true), payload.getValue("translate_receive_auto"))
        // T045：proto3 省略的 false 不补成 false（无法与旧服务端没发区分），交给 UserSettingsJson.event 判断。
        assertEquals(JsonNull, payload.getValue("translate_keep_original"))
        assertEquals("es", payload.getValue("translate_target_lang").jsonPrimitive.content)
        assertEquals(listOf("zh", "en"), payload.getValue("translate_skip_langs").jsonArray.map { it.jsonPrimitive.content })
        // 带了 019 字段 = 019 服务端：缺失的按 proto3 默认 false。
        val local = com.redcode.im.androidapp.data.usersettings.UserSettings(translateKeepOriginal = true)
        val event = com.redcode.im.androidapp.data.usersettings.UserSettingsJson.event(payload, current = local)
        assertEquals(false, event.settings.translateKeepOriginal)
        assertEquals(true, event.settings.translateReceiveAuto)
        assertFalse(event.needsRefresh)
        // 跟随界面语言：空串 → null。
        val follow = (ProtobufServerEventDecoder.decode(len(28, int(20, 1))) as ProtobufDecodeResult.Event).payload
        assertEquals(JsonNull, follow.getValue("translate_target_lang"))
        assertEquals(JsonArray(emptyList()), follow.getValue("translate_skip_langs"))
    }

    /** 019 T045：旧服务端不发 019 字段（或新服务端全是默认值）：不把本地 true 覆盖成 false，并要求补拉一次。 */
    @Test
    fun userSettingsUpdate_without019Fields_keepsLocalAndRequestsRefresh() {
        val body = int(6, 1) + str(10, "2026-11-27T10:00:00Z")
        val payload = (ProtobufServerEventDecoder.decode(len(28, body)) as ProtobufDecodeResult.Event).payload
        assertEquals(JsonNull, payload.getValue("translate_receive_auto"))
        assertEquals(JsonNull, payload.getValue("group_invite_policy"))
        val local =
            com.redcode.im.androidapp.data.usersettings.UserSettings(
                translateReceiveAuto = true,
                translateKeepOriginal = true,
                groupInvitePolicy = com.redcode.im.androidapp.data.usersettings.V4PrivacyAudience.Contacts,
                translateTargetLang = "es",
                translateSkipLangs = listOf("en"),
            )
        val event = com.redcode.im.androidapp.data.usersettings.UserSettingsJson.event(payload, current = local)
        assertEquals(true, event.settings.translateReceiveAuto)
        assertEquals(true, event.settings.translateKeepOriginal)
        assertEquals(com.redcode.im.androidapp.data.usersettings.V4PrivacyAudience.Contacts, event.settings.groupInvitePolicy)
        assertEquals("es", event.settings.translateTargetLang)
        assertEquals(listOf("en"), event.settings.translateSkipLangs)
        assertTrue(event.needsRefresh)
        // 011 字段照常更新。
        assertEquals(true, event.settings.notifyPrivate)
    }

    @Test
    fun unknownOneofField_isIgnored() {
        // field 99, LEN, 内容任意。
        val frame = byteArrayOf(0x9A.toByte(), 0x06, 0x03, 0x0A, 0x01, 'x'.code.toByte())
        assertEquals(ProtobufDecodeResult.Ignored, ProtobufServerEventDecoder.decode(frame))
        assertEquals(ProtobufDecodeResult.Ignored, ProtobufServerEventDecoder.decode(ByteArray(0)))
    }

    @Test
    fun unknownFieldsOfEveryWireType_areSkipped() {
        val unknown =
            byteArrayOf(0x50, 0x96.toByte(), 0x01) + // field 10 varint
                byteArrayOf(0x59) + ByteArray(8) + // field 11 fixed64
                byteArrayOf(0x62, 0x02, 0x01, 0x02) + // field 12 len
                byteArrayOf(0x6D) + ByteArray(4) // field 13 fixed32
        // 顶层未知字段号取 90～93（29～31、40～42 已是 011 / 014 / 019 的事件）。
        val topLevelUnknown =
            byteArrayOf(0xD0.toByte(), 0x05, 0x05) + // field 90 varint
                byteArrayOf(0xD9.toByte(), 0x05) + ByteArray(8) + // field 91 fixed64
                byteArrayOf(0xE2.toByte(), 0x05, 0x01, 0x00) + // field 92 len
                byteArrayOf(0xED.toByte(), 0x05) + ByteArray(4) // field 93 fixed32
        val body = unknown + byteArrayOf(0x0A, 0x01, 'r'.code.toByte()) + unknown
        val frame = topLevelUnknown + byteArrayOf(0x12, body.size.toByte()) + body + topLevelUnknown
        val payload = (ProtobufServerEventDecoder.decode(frame) as ProtobufDecodeResult.Event).payload
        assertEquals(JsonObject(mapOf("type" to JsonPrimitive("joined"), "room_id" to JsonPrimitive("r"))), payload)
    }

    @Test
    fun truncatedOrIllegalBytes_returnFailure() {
        val full = Base64.getDecoder().decode(fixtureEntry("message", "full").getValue("protobuf_base64").jsonPrimitive.content)
        for (length in 1 until full.size) {
            val result = ProtobufServerEventDecoder.decode(full.copyOf(length))
            assertTrue("前缀 $length 字节应失败: $result", result is ProtobufDecodeResult.Failure)
        }
        val fullV2 = Base64.getDecoder().decode(fixtureEntry("message", "full").getValue("protobuf2_base64").jsonPrimitive.content)
        for (length in 1 until fullV2.size) {
            val result = ProtobufServerEventDecoder.decode(fullV2.copyOf(length))
            assertTrue("proto2 前缀 $length 字节应失败: $result", result is ProtobufDecodeResult.Failure)
        }
        val illegal =
            listOf(
                byteArrayOf(0x0F), // wire type 7
                byteArrayOf(0x00), // field number 0
                byteArrayOf(0x08) + ByteArray(11) { 0xFF.toByte() }, // 超长 varint
                byteArrayOf(0x08, 0x01), // authed 用了 varint wire type
                byteArrayOf(0x12, 0x03, 0x0A, 0x01, 0xFF.toByte()), // 非法 UTF-8
                byteArrayOf(0x12, 0x7F), // 长度越界
                byteArrayOf(0x22, 0x03, 0x7A, 0x01, '{'.code.toByte()), // encryption_metadata_json 非法 JSON
                byteArrayOf(0x12, 0x03, 0x0A, 0x01), // 嵌套截断
            )
        illegal.forEach { bytes ->
            val result = ProtobufServerEventDecoder.decode(bytes)
            assertTrue("${bytes.joinToString { "%02x".format(it) }} 应失败: $result", result is ProtobufDecodeResult.Failure)
        }
    }

    private fun fixture(name: String, variant: String): JsonObject {
        val bytes = Base64.getDecoder().decode(fixtureEntry(name, variant).getValue("protobuf_base64").jsonPrimitive.content)
        return (ProtobufServerEventDecoder.decode(bytes) as ProtobufDecodeResult.Event).payload
    }

    private fun fixtureEntry(name: String, variant: String): JsonObject =
        fixtureEvents()
            .map { it.jsonObject }
            .first {
                it.getValue("name").jsonPrimitive.content == name && it.getValue("variant").jsonPrimitive.content == variant
            }

    private fun fixtureEvents(): JsonArray = Json.parseToJsonElement(locateFixture().readText()).jsonObject.getValue("events").jsonArray

    /** 从工作目录向上查找服务端导出的夹具，避免在 android-app 内维护副本。 */
    private fun locateFixture(): File {
        var dir: File? = File(System.getProperty("user.dir")).absoluteFile
        while (dir != null) {
            val candidate = File(dir, FIXTURE_PATH)
            if (candidate.isFile) return candidate
            dir = dir.parentFile
        }
        error("未找到 $FIXTURE_PATH（从 ${System.getProperty("user.dir")} 向上查找）")
    }

    /** 深度比较：null 与缺失等价，数字按数值比较。 */
    private fun assertJsonEquivalent(path: String, expected: JsonElement?, actual: JsonElement?) {
        val left = expected ?: JsonNull
        val right = actual ?: JsonNull
        when {
            left is JsonNull || right is JsonNull ->
                assertTrue("$path: 期望 $left 实际 $right", left is JsonNull && right is JsonNull)
            left is JsonObject && right is JsonObject ->
                (left.keys + right.keys).forEach { key -> assertJsonEquivalent("$path.$key", left[key], right[key]) }
            left is JsonArray && right is JsonArray -> {
                assertEquals("$path: 数组长度", left.size, right.size)
                left.indices.forEach { index -> assertJsonEquivalent("$path[$index]", left[index], right[index]) }
            }
            left is JsonPrimitive && right is JsonPrimitive -> {
                val leftNumber = left.takeUnless { it.isString }?.content?.toBigDecimalOrNull()
                val rightNumber = right.takeUnless { it.isString }?.content?.toBigDecimalOrNull()
                if (leftNumber != null || rightNumber != null) {
                    assertTrue("$path: 期望 $left 实际 $right", leftNumber != null && rightNumber != null && leftNumber.compareTo(rightNumber) == 0)
                } else {
                    assertEquals("$path: 类型", left.isString, right.isString)
                    assertEquals(path, left.content, right.content)
                }
            }
            else -> fail("$path: 期望 $left 实际 $right")
        }
    }

    private fun String.toBigDecimalOrNull(): BigDecimal? = runCatching { BigDecimal(this) }.getOrNull()

    private companion object {
        const val FIXTURE_PATH = "api/proto/fixtures/ws_server_events.json"
    }
}
