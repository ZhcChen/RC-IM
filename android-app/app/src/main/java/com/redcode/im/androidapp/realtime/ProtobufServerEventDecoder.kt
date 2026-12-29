package com.redcode.im.androidapp.realtime

import java.nio.ByteBuffer
import java.nio.charset.CharacterCodingException
import java.nio.charset.CodingErrorAction
import java.time.LocalDateTime
import java.time.ZoneOffset
import java.time.format.DateTimeFormatter
import java.util.Base64
import java.util.Locale
import java.util.UUID
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive

/** Protobuf 推送帧的解码结果。 */
sealed interface ProtobufDecodeResult {
    /** 解码成功：[payload] 与服务端 `format=json` 下行 JSON 同形。 */
    data class Event(val payload: JsonObject) : ProtobufDecodeResult

    /** 合法帧但 oneof 字段号未知（服务端新增事件）或为空：按向前兼容忽略，不计入失败。 */
    data object Ignored : ProtobufDecodeResult

    /** 截断、非法 wire type、非法 UTF-8 或内嵌 JSON 非法。 */
    data class Failure(val reason: String) : ProtobufDecodeResult
}

/**
 * 把 `api/proto/ws.proto` 的 `ServerEvent` 二进制帧还原为服务端 JSON 推送同形的 [JsonObject]。
 *
 * 不依赖 protobuf 运行时：手写 wire 解码 + 字段表驱动。字段表与服务端
 * `api/src/websocket/protocol.rs` 的 `to_json_value` / `to_protobuf_event` 对齐；
 * 契约夹具为 `api/proto/fixtures/ws_server_events.json`。
 *
 * `format=proto2` 的 `message_v2`（字段 27）按 `api/src/websocket/protocol_fixtures.rs`
 * 的 `restore_v1` 还原为与 `message`（字段 4）完全同形的 JSON。
 */
object ProtobufServerEventDecoder {
    fun decode(bytes: ByteArray): ProtobufDecodeResult =
        try {
            decodeOrThrow(bytes)
        } catch (error: ProtobufWireException) {
            ProtobufDecodeResult.Failure(error.message ?: "invalid protobuf")
        } catch (error: RuntimeException) {
            ProtobufDecodeResult.Failure("unexpected ${error.javaClass.simpleName}")
        }

    private fun decodeOrThrow(bytes: ByteArray): ProtobufDecodeResult {
        val reader = WireReader(bytes, 0, bytes.size)
        var selected: Pair<String, JsonObject>? = null
        var selectedField = 0
        while (!reader.isAtEnd()) {
            val tag = reader.readTag()
            val fieldNumber = tag ushr 3
            val wireType = tag and 0x7
            val event = ServerEventSchema.events[fieldNumber]
            if (event == null) {
                reader.skip(wireType)
                continue
            }
            if (wireType != WIRE_LEN) throw ProtobufWireException("event $fieldNumber: unexpected wire type $wireType")
            // oneof 多次出现时以最后一次为准（protobuf 语义）。
            selected = event.first to decodeMessage(reader.readLengthDelimited(), event.second)
            selectedField = fieldNumber
        }
        val (type, decoded) = selected ?: return ProtobufDecodeResult.Ignored
        val body = if (selectedField == ServerEventSchema.MESSAGE_V2_FIELD) restoreMessageV1(decoded) else decoded
        return ProtobufDecodeResult.Event(JsonObject(linkedMapOf<String, JsonElement>("type" to JsonPrimitive(type)) + body))
    }

    private fun decodeMessage(reader: WireReader, schema: MessageSchema): JsonObject {
        val values = HashMap<Int, JsonElement>()
        val repeated = HashMap<Int, MutableList<JsonElement>>()
        while (!reader.isAtEnd()) {
            val tag = reader.readTag()
            val fieldNumber = tag ushr 3
            val wireType = tag and 0x7
            val field = schema.fields[fieldNumber]
            if (field == null) {
                reader.skip(wireType)
                continue
            }
            if (wireType != field.kind.wireType) {
                throw ProtobufWireException("${field.jsonKey}: unexpected wire type $wireType")
            }
            when (val kind = field.kind) {
                is FieldKind.RepeatedMessage ->
                    repeated.getOrPut(fieldNumber) { mutableListOf() } += decodeMessage(reader.readLengthDelimited(), kind.schema)
                FieldKind.RepeatedStr ->
                    repeated.getOrPut(fieldNumber) { mutableListOf() } += JsonPrimitive(reader.readString())
                else -> values[fieldNumber] = readValue(reader, field)
            }
        }
        val result = LinkedHashMap<String, JsonElement>()
        schema.fields.forEach { (number, field) ->
            // 017：room_seq 为 0 / 缺失表示无序号，键整体省略（与服务端 JSON 推送一致）。
            if (field.presence == Presence.OmitIfDefault) {
                // repeated：没有任何元素时键整体省略（024 mentioned_user_ids）；标量：缺失或默认值省略。
                val omitted =
                    if (field.kind == FieldKind.RepeatedStr) repeated[number].isNullOrEmpty() else values[number].let { it == null || isDefault(it) }
                if (omitted) return@forEach
            }
            result[field.jsonKey] =
                when (field.kind) {
                    is FieldKind.RepeatedMessage, FieldKind.RepeatedStr -> JsonArray(repeated[number].orEmpty())
                    else -> normalize(values[number], field)
                }
        }
        return JsonObject(result)
    }

    /** `ServerMessageV2` → v1 `message` 同形：补 `message_id`，`parts_from_content` 还原纯文本 part，键序与 v1 一致。 */
    private fun restoreMessageV1(v2: JsonObject): JsonObject {
        val content = v2.getValue("content")
        val partsFromContent = (v2.getValue("parts_from_content") as JsonPrimitive).content == "true"
        val parts =
            if (partsFromContent) {
                val text = if ((content as JsonPrimitive).content.isEmpty()) JsonNull else content
                JsonArray(
                    listOf(
                        JsonObject(
                            linkedMapOf(
                                "position" to JsonPrimitive(0),
                                "part_type" to JsonPrimitive("text"),
                                "text" to text,
                                "attachment" to JsonNull,
                                "extra" to JsonNull,
                            ),
                        ),
                    ),
                )
            } else {
                v2.getValue("parts")
            }
        val result = LinkedHashMap<String, JsonElement>()
        MESSAGE_V1_KEYS.forEach { key ->
            // 可省略的键（room_seq、024 的 @ 字段）：v2 解码结果里没有就不输出，与 v1 帧一致。
            if (key in OMITTABLE_V1_KEYS && key !in v2) return@forEach
            result[key] =
                when (key) {
                    "message_id" -> v2.getValue("id")
                    "parts" -> parts
                    else -> v2.getValue(key)
                }
        }
        return JsonObject(result)
    }

    /** 与服务端 chrono `DateTime<Utc>::to_rfc3339()` 一致：UTC、`+00:00`，小数位取 0/3/6 中最短的精确位数。 */
    internal fun formatTimestampMicros(micros: Long): String {
        val seconds = Math.floorDiv(micros, MICROS_PER_SECOND)
        val fraction = Math.floorMod(micros, MICROS_PER_SECOND).toInt()
        val base = LocalDateTime.ofEpochSecond(seconds, 0, ZoneOffset.UTC).format(RFC3339_SECONDS)
        val fractionText =
            when {
                fraction == 0 -> ""
                fraction % 1000 == 0 -> String.format(Locale.ROOT, ".%03d", fraction / 1000)
                else -> String.format(Locale.ROOT, ".%06d", fraction)
            }
        return "$base$fractionText+00:00"
    }

    private fun readUuid(reader: WireReader, field: FieldSpec): String {
        val bytes = reader.readBytes()
        if (bytes.isEmpty()) return ""
        if (bytes.size != 16) throw ProtobufWireException("${field.jsonKey}: uuid must be 16 bytes")
        val buffer = ByteBuffer.wrap(bytes)
        return UUID(buffer.long, buffer.long).toString()
    }

    private fun readValue(reader: WireReader, field: FieldSpec): JsonElement =
        when (val kind = field.kind) {
            FieldKind.Uuid -> JsonPrimitive(readUuid(reader, field))
            FieldKind.TimestampMicros -> JsonPrimitive(formatTimestampMicros(reader.readVarint()))
            FieldKind.Str -> JsonPrimitive(reader.readString())
            FieldKind.Bool -> JsonPrimitive(reader.readVarint() != 0L)
            FieldKind.Int32 -> JsonPrimitive(reader.readVarint().toInt())
            FieldKind.Int64 -> JsonPrimitive(reader.readVarint())
            FieldKind.Base64Bytes -> JsonPrimitive(Base64.getEncoder().encodeToString(reader.readBytes()))
            FieldKind.JsonText -> {
                val text = reader.readString()
                if (text.isEmpty()) {
                    JsonNull
                } else {
                    try {
                        JSON.parseToJsonElement(text)
                    } catch (error: IllegalArgumentException) {
                        throw ProtobufWireException("${field.jsonKey}: invalid embedded json")
                    }
                }
            }
            is FieldKind.Message -> decodeMessage(reader.readLengthDelimited(), kind.schema)
            is FieldKind.RepeatedMessage, FieldKind.RepeatedStr -> error("handled by caller")
        }

    /** proto3 默认值不上线：可空字段缺失/默认值 → null；非可空字段缺失 → 类型默认值；`optional` 字段按存在性。 */
    private fun normalize(value: JsonElement?, field: FieldSpec): JsonElement =
        when (field.presence) {
            Presence.Optional -> value ?: JsonNull
            Presence.OmitIfDefault -> value ?: JsonNull // 调用方已按 [omitted] 跳过默认值
            Presence.Nullable -> if (value == null || isDefault(value)) JsonNull else value
            Presence.Required -> value ?: defaultValue(field.kind)
        }

    private fun isDefault(value: JsonElement): Boolean {
        if (value !is JsonPrimitive) return false
        if (value.isString) return value.content.isEmpty()
        return value.content == "0" || value.content == "false"
    }

    private fun defaultValue(kind: FieldKind): JsonElement =
        when (kind) {
            FieldKind.Str, FieldKind.Base64Bytes, FieldKind.Uuid -> JsonPrimitive("")
            FieldKind.TimestampMicros -> JsonPrimitive(formatTimestampMicros(0))
            FieldKind.Bool -> JsonPrimitive(false)
            FieldKind.Int32, FieldKind.Int64 -> JsonPrimitive(0)
            FieldKind.JsonText, is FieldKind.Message -> JsonNull
            is FieldKind.RepeatedMessage, FieldKind.RepeatedStr -> JsonArray(emptyList())
        }

    private val JSON = Json

    private const val MICROS_PER_SECOND = 1_000_000L

    private val RFC3339_SECONDS = DateTimeFormatter.ofPattern("uuuu-MM-dd'T'HH:mm:ss", Locale.ROOT)

    /** v1 `message` 的键序（`ServerEventSchema.message` 字段表顺序）。 */
    private val MESSAGE_V1_KEYS =
        listOf(
            "id", "message_id", "room_id", "sender_id", "sender_username", "sender_nickname", "sender_avatar_url",
            "content", "message_type", "timestamp", "quoted_message", "forward_message", "parts",
            "encrypted_content", "encryption_metadata", "room_seq", "mentioned_user_ids", "mention_all",
        )

    private val OMITTABLE_V1_KEYS = setOf("room_seq", "mentioned_user_ids", "mention_all")

    private const val WIRE_VARINT = 0
    private const val WIRE_FIXED64 = 1
    private const val WIRE_LEN = 2
    private const val WIRE_FIXED32 = 5

    private class ProtobufWireException(message: String) : Exception(message)

    private class WireReader(
        private val buffer: ByteArray,
        private var position: Int,
        private val limit: Int,
    ) {
        fun isAtEnd(): Boolean = position >= limit

        fun readTag(): Int {
            val tag = readVarint()
            if (tag <= 0L || tag > 0xFFFF_FFFFL) throw ProtobufWireException("invalid tag")
            val fieldNumber = tag ushr 3
            if (fieldNumber == 0L) throw ProtobufWireException("field number 0")
            return tag.toInt()
        }

        fun readVarint(): Long {
            var result = 0L
            var shift = 0
            while (shift < 64) {
                if (position >= limit) throw ProtobufWireException("truncated varint")
                val byte = buffer[position++].toInt()
                result = result or ((byte and 0x7F).toLong() shl shift)
                if (byte and 0x80 == 0) return result
                shift += 7
            }
            throw ProtobufWireException("malformed varint")
        }

        fun readBytes(): ByteArray {
            val (start, end) = readLengthBounds()
            return buffer.copyOfRange(start, end)
        }

        fun readString(): String {
            val (start, end) = readLengthBounds()
            return try {
                Charsets.UTF_8
                    .newDecoder()
                    .onMalformedInput(CodingErrorAction.REPORT)
                    .onUnmappableCharacter(CodingErrorAction.REPORT)
                    .decode(ByteBuffer.wrap(buffer, start, end - start))
                    .toString()
            } catch (error: CharacterCodingException) {
                throw ProtobufWireException("invalid utf-8")
            }
        }

        fun readLengthDelimited(): WireReader {
            val (start, end) = readLengthBounds()
            return WireReader(buffer, start, end)
        }

        fun skip(wireType: Int) {
            when (wireType) {
                WIRE_VARINT -> readVarint()
                WIRE_FIXED64 -> advance(8)
                WIRE_LEN -> readLengthBounds()
                WIRE_FIXED32 -> advance(4)
                else -> throw ProtobufWireException("unsupported wire type $wireType")
            }
        }

        private fun readLengthBounds(): Pair<Int, Int> {
            val length = readVarint()
            if (length < 0 || length > (limit - position).toLong()) throw ProtobufWireException("truncated length-delimited field")
            val start = position
            position += length.toInt()
            return start to position
        }

        private fun advance(count: Int) {
            if (limit - position < count) throw ProtobufWireException("truncated fixed field")
            position += count
        }
    }

    internal enum class Presence {
        /** 服务端非 Option 字段：缺失输出类型默认值。 */
        Required,

        /** 服务端 Option 字段经 `unwrap_or_default` 编码：缺失或默认值输出 null。 */
        Nullable,

        /** proto3 `optional`：有值即输出（含 ""），缺失输出 null。 */
        Optional,

        /** 017 `room_seq`：缺失或 0 表示无序号，JSON 键整体省略（不输出 null）。 */
        OmitIfDefault,
    }

    internal sealed class FieldKind(val wireType: Int) {
        data object Str : FieldKind(WIRE_LEN)

        data object Bool : FieldKind(WIRE_VARINT)

        data object Int32 : FieldKind(WIRE_VARINT)

        data object Int64 : FieldKind(WIRE_VARINT)

        /** bytes → 标准 Base64 字符串。 */
        data object Base64Bytes : FieldKind(WIRE_LEN)

        /** 字符串承载的 JSON 文本 → 解析后的 JSON 值；空串 → null。 */
        data object JsonText : FieldKind(WIRE_LEN)

        /** 16 字节 UUID → 小写带连字符字符串；空 bytes → ""。 */
        data object Uuid : FieldKind(WIRE_LEN)

        /** int64 Unix 微秒 → RFC 3339 字符串（见 [formatTimestampMicros]）。 */
        data object TimestampMicros : FieldKind(WIRE_VARINT)

        class Message(val schema: MessageSchema) : FieldKind(WIRE_LEN)

        class RepeatedMessage(val schema: MessageSchema) : FieldKind(WIRE_LEN)

        /** `repeated string` → 字符串数组。 */
        data object RepeatedStr : FieldKind(WIRE_LEN)
    }

    internal class FieldSpec(
        val jsonKey: String,
        val kind: FieldKind,
        val presence: Presence,
    )

    internal class MessageSchema(val fields: Map<Int, FieldSpec>)

    private object ServerEventSchema {
        private fun schema(vararg fields: Pair<Int, FieldSpec>) = MessageSchema(linkedMapOf(*fields))

        private fun str(key: String) = FieldSpec(key, FieldKind.Str, Presence.Required)

        private fun nullableStr(key: String) = FieldSpec(key, FieldKind.Str, Presence.Nullable)

        private fun optionalStr(key: String) = FieldSpec(key, FieldKind.Str, Presence.Optional)

        private fun bool(key: String) = FieldSpec(key, FieldKind.Bool, Presence.Required)

        private fun int32(key: String) = FieldSpec(key, FieldKind.Int32, Presence.Required)

        private fun nullableInt32(key: String) = FieldSpec(key, FieldKind.Int32, Presence.Nullable)

        private fun nullableBool(key: String) = FieldSpec(key, FieldKind.Bool, Presence.Nullable)

        private val attachment =
            schema(
                1 to nullableStr("key"),
                2 to nullableStr("name"),
                3 to nullableStr("mime"),
                4 to FieldSpec("size", FieldKind.Int64, Presence.Nullable),
                5 to FieldSpec("width", FieldKind.Int32, Presence.Nullable),
                6 to FieldSpec("height", FieldKind.Int32, Presence.Nullable),
                7 to FieldSpec("duration_ms", FieldKind.Int32, Presence.Nullable),
                8 to nullableStr("thumbnail_key"),
            )

        private val part =
            schema(
                1 to int32("position"),
                2 to str("part_type"),
                3 to nullableStr("text"),
                4 to FieldSpec("attachment", FieldKind.Message(attachment), Presence.Optional),
                5 to FieldSpec("extra", FieldKind.JsonText, Presence.Optional),
            )

        private val parts = { number: Int -> number to FieldSpec("parts", FieldKind.RepeatedMessage(part), Presence.Required) }

        private val quoted =
            schema(
                1 to str("id"),
                2 to str("room_id"),
                3 to str("sender_id"),
                4 to nullableStr("sender_username"),
                5 to nullableStr("sender_nickname"),
                6 to nullableStr("sender_avatar_url"),
                7 to nullableStr("content"),
                8 to str("message_type"),
                9 to nullableStr("created_at"),
                10 to bool("is_deleted"),
                parts(11),
            )

        private val forward =
            schema(
                1 to str("message_id"),
                2 to str("room_id"),
                3 to str("sender_id"),
                4 to nullableStr("sender_username"),
                5 to nullableStr("sender_nickname"),
            )

        private val message =
            schema(
                1 to str("id"),
                2 to str("message_id"),
                3 to str("room_id"),
                4 to str("sender_id"),
                5 to nullableStr("sender_username"),
                6 to nullableStr("sender_nickname"),
                7 to nullableStr("sender_avatar_url"),
                8 to str("content"),
                9 to str("message_type"),
                10 to str("timestamp"),
                11 to FieldSpec("quoted_message", FieldKind.Message(quoted), Presence.Optional),
                12 to FieldSpec("forward_message", FieldKind.Message(forward), Presence.Optional),
                parts(13),
                14 to FieldSpec("encrypted_content", FieldKind.Base64Bytes, Presence.Nullable),
                15 to FieldSpec("encryption_metadata", FieldKind.JsonText, Presence.Optional),
                16 to FieldSpec("room_seq", FieldKind.Int64, Presence.OmitIfDefault),
                // 024：@ 提及；字段号按 plan“现有最大号递增”取 17 / 18，没有 @ 时键整体省略（旧服务端同样没有）。
                17 to FieldSpec("mentioned_user_ids", FieldKind.RepeatedStr, Presence.OmitIfDefault),
                18 to FieldSpec("mention_all", FieldKind.Bool, Presence.OmitIfDefault),
            )

        /** `format=proto2` 的紧凑消息；解码后经 [restoreMessageV1] 还原为 [message] 同形。 */
        private val messageV2 =
            schema(
                1 to FieldSpec("id", FieldKind.Uuid, Presence.Required),
                2 to FieldSpec("room_id", FieldKind.Uuid, Presence.Required),
                3 to FieldSpec("sender_id", FieldKind.Uuid, Presence.Required),
                4 to nullableStr("sender_username"),
                5 to nullableStr("sender_nickname"),
                6 to nullableStr("sender_avatar_url"),
                7 to str("content"),
                8 to str("message_type"),
                9 to FieldSpec("timestamp", FieldKind.TimestampMicros, Presence.Required),
                10 to FieldSpec("quoted_message", FieldKind.Message(quoted), Presence.Optional),
                11 to FieldSpec("forward_message", FieldKind.Message(forward), Presence.Optional),
                parts(12),
                13 to FieldSpec("encrypted_content", FieldKind.Base64Bytes, Presence.Nullable),
                14 to FieldSpec("encryption_metadata", FieldKind.JsonText, Presence.Optional),
                15 to bool("parts_from_content"),
                16 to FieldSpec("room_seq", FieldKind.Int64, Presence.OmitIfDefault),
                17 to FieldSpec("mentioned_user_ids", FieldKind.RepeatedStr, Presence.OmitIfDefault),
                18 to FieldSpec("mention_all", FieldKind.Bool, Presence.OmitIfDefault),
            )

        /** 011 FR-021：会话分组（`ChatFolder`）；`emoji`、`deleted_at` 为空即 null。 */
        private val chatFolder =
            schema(
                1 to str("id"),
                2 to str("name"),
                3 to nullableStr("emoji"),
                4 to int32("include_types"),
                5 to FieldSpec("include_room_ids", FieldKind.RepeatedStr, Presence.Required),
                6 to int32("exclude_flags"),
                7 to FieldSpec("exclude_room_ids", FieldKind.RepeatedStr, Presence.Required),
                8 to int32("position"),
                9 to str("created_at"),
                10 to str("updated_at"),
                11 to nullableStr("deleted_at"),
            )

        const val MESSAGE_V2_FIELD = 27

        val events: Map<Int, Pair<String, MessageSchema>> =
            mapOf(
                1 to ("authed" to schema(1 to str("user_id"), 2 to str("conn_id"))),
                2 to ("joined" to schema(1 to str("room_id"))),
                3 to ("left" to schema(1 to str("room_id"))),
                4 to ("message" to message),
                // 水位线已读（2026-11-24 新契约）：5 `read_until_at`（被读消息 created_at）、6 `unread_count`（只发给读者本人设备）；
                // 旧服务端没有这两个字段，按 proto3 `optional` 处理，缺失输出 null。
                5 to (
                    "message_read" to
                        schema(
                            1 to str("room_id"),
                            2 to str("message_id"),
                            3 to str("reader_id"),
                            4 to str("read_at"),
                            5 to optionalStr("read_until_at"),
                            6 to FieldSpec("unread_count", FieldKind.Int64, Presence.Optional),
                        )
                ),
                6 to (
                    "message_update" to
                        schema(
                            1 to str("room_id"),
                            2 to str("message_id"),
                            3 to bool("is_deleted"),
                            4 to nullableStr("deleted_at"),
                            5 to str("update_type"),
                            6 to nullableStr("edited_at"),
                            7 to nullableStr("content"),
                            8 to bool("recalled_by_admin"),
                            9 to nullableStr("recalled_by"),
                            // 019 FR-004：删除原因（0 = 未携带 → null）与执行人（空串 → null）；JSON 只在有值时输出。
                            10 to nullableInt32("deleted_reason"),
                            11 to nullableStr("deleted_by"),
                        )
                ),
                7 to (
                    "pin_update" to
                        schema(
                            1 to str("room_id"),
                            2 to nullableStr("message_id"),
                            3 to bool("is_pinned"),
                            4 to nullableStr("pinned_at"),
                            5 to nullableStr("pinned_by"),
                        )
                ),
                8 to ("error" to schema(1 to str("message"))),
                9 to ("pong" to schema()),
                10 to ("friend_request_update" to schema(1 to int32("pending_count"))),
                11 to (
                    "room_created" to
                        schema(
                            1 to str("room_id"),
                            2 to str("room_name"),
                            3 to str("room_type"),
                            4 to str("initiator_id"),
                            5 to str("owner_id"),
                            6 to nullableStr("description"),
                            7 to nullableStr("avatar_url"),
                            8 to nullableStr("created_at"),
                        )
                ),
                12 to ("user_banned" to schema(1 to str("user_id"), 2 to str("reason"))),
                13 to ("group_dissolved" to schema(1 to str("room_id"))),
                14 to ("group_owner_transferred" to schema(1 to str("room_id"), 2 to str("old_owner_id"), 3 to str("new_owner_id"))),
                15 to (
                    "room_updated" to
                        schema(
                            1 to str("room_id"),
                            2 to str("room_name"),
                            3 to str("room_type"),
                            4 to nullableStr("avatar_url"),
                            5 to nullableStr("avatar_object_key"),
                            6 to nullableStr("description"),
                        )
                ),
                16 to (
                    "group_settings_updated" to
                        schema(
                            1 to str("room_id"),
                            2 to bool("global_mute_enabled"),
                            3 to optionalStr("global_mute_reason"),
                            4 to optionalStr("global_mute_until"),
                            5 to optionalStr("global_mute_set_by"),
                        )
                ),
                17 to (
                    "group_member_changed" to
                        schema(
                            1 to str("room_id"),
                            2 to str("member_id"),
                            3 to str("change_type"),
                            4 to optionalStr("new_role"),
                            5 to optionalStr("operator_id"),
                            6 to optionalStr("reason"),
                            7 to optionalStr("until"),
                        )
                ),
                18 to (
                    "friend_profile_updated" to
                        schema(
                            1 to str("user_id"),
                            2 to nullableStr("username"),
                            3 to nullableStr("nickname"),
                            4 to nullableStr("avatar_url"),
                            5 to nullableStr("avatar_object_key"),
                        )
                ),
                // 019：4 删除原因（3 清空 / 4 为对方删除）、5 for_both、6 retained；JSON 只在为真 / 有值时输出，默认值还原为 null。
                19 to (
                    "room_history_cleared" to
                        schema(
                            1 to str("room_id"),
                            2 to nullableStr("cleared_by"),
                            3 to str("cleared_at"),
                            4 to nullableInt32("deleted_reason"),
                            5 to nullableBool("for_both"),
                            6 to nullableBool("retained"),
                        )
                ),
                20 to ("friendship_deleted" to schema(1 to str("user_id"))),
                21 to (
                    "reaction_update" to
                        schema(
                            1 to str("room_id"),
                            2 to str("message_id"),
                            3 to str("reaction_key"),
                            4 to str("user_id"),
                            5 to str("action"),
                        )
                ),
                22 to (
                    "typing_update" to
                        schema(1 to str("room_id"), 2 to str("user_id"), 3 to bool("is_typing"), 4 to int32("expires_in_ms"))
                ),
                23 to (
                    "group_announcement_updated" to
                        schema(1 to str("room_id"), 2 to nullableStr("content"), 3 to str("updated_by"), 4 to str("updated_at"))
                ),
                24 to ("qr_status_changed" to schema(1 to str("qr_id"), 2 to str("status"), 3 to nullableStr("login_code"))),
                25 to ("poll_update" to schema(1 to str("room_id"), 2 to str("poll_id"))),
                26 to (
                    "group_invitation" to
                        schema(
                            1 to str("invitation_id"),
                            2 to str("room_id"),
                            3 to str("room_name"),
                            4 to str("inviter_id"),
                            5 to str("inviter_name"),
                        )
                ),
                MESSAGE_V2_FIELD to ("message" to messageV2),
                // 011 T030：用户级服务端设置（隐私 / 通知 / 已读 / 发送链接预览）。proto3 省略的 false / 0 由 Required 补回，
                // `updated_at` 空串还原为 null（从未保存过的默认值）。
                28 to (
                    "user_settings_update" to
                        schema(
                            1 to int32("last_seen_visibility"),
                            2 to int32("phone_visibility"),
                            3 to int32("friend_request_policy"),
                            4 to bool("discoverable_by_phone"),
                            5 to bool("read_receipts_enabled"),
                            6 to bool("notify_private"),
                            7 to bool("notify_group"),
                            8 to bool("notify_show_preview"),
                            9 to bool("link_preview_enabled"),
                            10 to nullableStr("updated_at"),
                            11 to bool("room_notifications_reset"),
                            // 019 FR-034 / FR-030：拉群策略与自动翻译设置（`translate_target_lang` 空串 = 跟随界面语言 → null）。
                            // T045：proto3 不区分“未发送”与 0 / false——旧服务端不发这些字段时不能补成 0 / false 覆盖本地，
                            // 所以缺失输出 null，由 `UserSettingsJson.event` 结合是否像 019 服务端判断（缺字段不覆盖本地并补一次 GET）。
                            12 to nullableInt32("group_invite_policy"),
                            20 to nullableBool("translate_receive_auto"),
                            21 to nullableBool("translate_keep_original"),
                            22 to nullableStr("translate_target_lang"),
                            23 to FieldSpec("translate_skip_langs", FieldKind.RepeatedStr, Presence.Required),
                        )
                ),
                29 to (
                    "chat_folders_update" to
                        schema(1 to FieldSpec("folders", FieldKind.RepeatedMessage(chatFolder), Presence.Required))
                ),
                30 to (
                    "room_marked_unread_update" to
                        schema(
                            1 to FieldSpec("room_ids", FieldKind.RepeatedStr, Presence.Required),
                            2 to bool("marked_unread"),
                            3 to nullableStr("marked_unread_at"),
                            4 to bool("read_all"),
                        )
                ),
                // 014：本人权益变更；`data_json` 与 `GET /users/me/entitlements` 同形，JSON 推送的键为 `data`。
                31 to (
                    "entitlements_update" to
                        schema(1 to str("reason"), 2 to str("plan_code"), 3 to FieldSpec("data", FieldKind.JsonText, Presence.Optional))
                ),
                // 019 FR-001：本人“仅自己删除”的消息。
                40 to (
                    "messages_hidden" to
                        schema(1 to str("room_id"), 2 to FieldSpec("message_ids", FieldKind.RepeatedStr, Presence.Required))
                ),
                // 019 FR-003：本人删除了聊天。
                41 to (
                    "chat_deleted" to
                        schema(1 to str("room_id"), 2 to str("deleted_at"), 3 to bool("for_both"), 4 to bool("left_group"))
                ),
                // 019 FR-023：本人二维码令牌已重置。
                42 to (
                    "user_qr_token_update" to
                        schema(1 to str("token"), 2 to str("created_at"), 3 to str("url"), 4 to str("qr_content"))
                ),
                // 管理后台指定账号诊断日志上报请求。
                43 to (
                    "diagnostic_log_request" to
                        schema(
                            1 to str("request_id"),
                            2 to str("platform"),
                            3 to int32("days"),
                            4 to bool("silent"),
                            5 to str("expires_at"),
                            6 to str("reason"),
                        )
                ),
            )
    }
}
