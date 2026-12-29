import Foundation

/// 把服务端 `/ws?format=proto` / `format=proto2` 下行的 `ws.ServerEvent`（`api/proto/ws.proto`）二进制帧
/// 还原成与 `format=json` 完全同形的 JSON，再交给现有文本 JSON 解码路径。
///
/// `format=proto2` 只把新消息推送换成 `message_v2`（字段 27，`ServerMessageV2`）：16 字节 UUID、
/// Unix 微秒时间戳、纯文本消息省略 parts。还原规则与服务端
/// `api/src/websocket/protocol_fixtures.rs` 的 `restore_v1` 一致，输出与 v1 `message` 同形。
///
/// 不依赖 SwiftProtobuf：手写 wire 解码 + 字段表驱动转换。字段表与服务端
/// `api/src/websocket/protocol.rs` 的 `to_json_value` / `to_protobuf_event` 对齐，
/// 以 `api/proto/fixtures/ws_server_events.json` 夹具为验收基准。
public enum WebSocketProtobufDecodingError: Error, Equatable, Sendable {
    case truncated
    case malformedVarint
    case unsupportedWireType(Int)
    case wireTypeMismatch(field: String)
    case invalidUTF8(field: String)
    case invalidEmbeddedJSON(field: String)
    case invalidFieldNumber
    case invalidUUID(field: String)
    case invalidTimestamp(field: String)
}

public enum WebSocketProtobufEventDecoder {
    /// 解码一帧 `ServerEvent`，返回 JSON 字节；未知 oneof（新版本服务端事件）或空 payload 返回 `nil`。
    public static func jsonData(fromServerEvent data: Data) throws -> Data? {
        guard let object = try jsonObject(fromServerEvent: data) else {
            return nil
        }
        return try JSONSerialization.data(withJSONObject: object, options: [])
    }

    /// 解码一帧 `ServerEvent`，返回与服务端 JSON 同形的字典（值为 Foundation JSON 类型）。
    public static func jsonObject(fromServerEvent data: Data) throws -> [String: Any]? {
        let fields = try ProtobufWireReader.readFields(Array(data))
        // oneof 语义：最后出现的已知 case 生效；同一 case 多次出现按 protobuf 规则合并（拼接字节等价于 merge）。
        // 只含未知 oneof（更新版本服务端新增事件）或空 payload 时忽略该帧。
        guard
            let lastNumber = fields.last(where: { ServerEventSchema.variants[$0.number] != nil })?.number,
            let variant = ServerEventSchema.variants[lastNumber]
        else {
            return nil
        }
        var payload: [UInt8] = []
        for field in fields where field.number == lastNumber {
            guard case .lengthDelimited(let bytes) = field.value else {
                throw WebSocketProtobufDecodingError.wireTypeMismatch(field: variant.type)
            }
            payload.append(contentsOf: bytes)
        }
        var object = try decodeMessage(payload, schema: variant.schema)
        if variant.restoration == .messageV2 {
            restoreMessageV2(&object)
        }
        object["type"] = variant.type
        return object
    }

    /// `ServerMessageV2` → v1 `message` 同形：`message_id` 等于 `id`；
    /// `parts_from_content=true` 时 parts 还原为一段与正文相同的纯文本。
    private static func restoreMessageV2(_ object: inout [String: Any]) {
        object["message_id"] = object["id"]
        let partsFromContent = object.removeValue(forKey: ServerEventSchema.partsFromContentKey) as? Bool ?? false
        guard partsFromContent else {
            return
        }
        let content = object["content"] as? String ?? ""
        object["parts"] = [[
            "position": NSNumber(value: 0),
            "part_type": "text",
            // 与 v1 text part 还原一致：proto3 空字符串还原为 null。
            "text": content.isEmpty ? NSNull() : content as Any,
            "attachment": NSNull(),
            "extra": NSNull(),
        ] as [String: Any]]
    }

    /// Unix 微秒 → RFC 3339，与服务端 chrono `DateTime<Utc>::to_rfc3339()` 一致：
    /// UTC、`+00:00` 后缀，小数位取 0/3/6 位中能精确表示的最短位数。
    static func rfc3339(unixMicros: Int64) -> String? {
        let (secondsQuotient, microsRemainder) = unixMicros.quotientAndRemainder(dividingBy: 1_000_000)
        var seconds = secondsQuotient
        var micros = microsRemainder
        if micros < 0 {
            seconds -= 1
            micros += 1_000_000
        }
        let (daysQuotient, secondsRemainder) = seconds.quotientAndRemainder(dividingBy: 86_400)
        var days = daysQuotient
        var secondOfDay = secondsRemainder
        if secondOfDay < 0 {
            days -= 1
            secondOfDay += 86_400
        }

        // Howard Hinnant civil_from_days（proleptic Gregorian）。
        let z = days + 719_468
        let era = (z >= 0 ? z : z - 146_096) / 146_097
        let dayOfEra = z - era * 146_097
        let yearOfEra = (dayOfEra - dayOfEra / 1_460 + dayOfEra / 36_524 - dayOfEra / 146_096) / 365
        let dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100)
        let mp = (5 * dayOfYear + 2) / 153
        let day = dayOfYear - (153 * mp + 2) / 5 + 1
        let month = mp < 10 ? mp + 3 : mp - 9
        let year = yearOfEra + era * 400 + (month <= 2 ? 1 : 0)
        // chrono RFC 3339 只支持 0000...9999 年；超出范围视为非法时间戳。
        guard (0...9_999).contains(year) else {
            return nil
        }

        var text = pad(year, 4) + "-" + pad(month, 2) + "-" + pad(day, 2)
        text += "T" + pad(secondOfDay / 3_600, 2) + ":" + pad(secondOfDay % 3_600 / 60, 2) + ":" + pad(secondOfDay % 60, 2)
        if micros != 0 {
            text += micros % 1_000 == 0 ? "." + pad(micros / 1_000, 3) : "." + pad(micros, 6)
        }
        return text + "+00:00"
    }

    private static func pad(_ value: Int64, _ width: Int) -> String {
        let digits = String(value)
        return digits.count >= width ? digits : String(repeating: "0", count: width - digits.count) + digits
    }

    /// 16 字节 UUID → 小写带连字符字符串。
    private static func uuidString(_ bytes: [UInt8]) -> String {
        let hex = bytes.map { byte -> String in
            let digits = String(byte, radix: 16)
            return digits.count == 1 ? "0" + digits : digits
        }
        return [hex[0..<4], hex[4..<6], hex[6..<8], hex[8..<10], hex[10..<16]]
            .map { $0.joined() }
            .joined(separator: "-")
    }

    // MARK: - 表驱动转换

    static func decodeMessage(_ bytes: [UInt8], schema: ProtobufMessageSchema) throws -> [String: Any] {
        let fields = try ProtobufWireReader.readFields(bytes)
        var grouped: [Int: [ProtobufWireValue]] = [:]
        for field in fields {
            grouped[field.number, default: []].append(field.value)
        }

        var object: [String: Any] = [:]
        for spec in schema.fields {
            let values = grouped[spec.number] ?? []
            object[spec.jsonKey] = try convert(values, spec: spec)
        }
        return object
    }

    private static func convert(_ values: [ProtobufWireValue], spec: ProtobufFieldSpec) throws -> Any {
        switch spec.kind {
        case .repeatedMessage(let schema):
            return try values.map { value -> Any in
                try decodeMessage(lengthDelimited(value, spec: spec), schema: schema)
            }
        case .repeatedString:
            // nullable 的重复字段没有元素时还原为 null（与标量 nullable 一致）。
            if values.isEmpty, spec.presence == .nullable { return NSNull() }
            return try values.map { value -> Any in
                let bytes = try lengthDelimited(value, spec: spec)
                guard let string = String(bytes: bytes, encoding: .utf8) else {
                    throw WebSocketProtobufDecodingError.invalidUTF8(field: spec.jsonKey)
                }
                return string
            }
        case .message(let schema):
            guard !values.isEmpty else {
                return NSNull()
            }
            var merged: [UInt8] = []
            for value in values {
                merged.append(contentsOf: try lengthDelimited(value, spec: spec))
            }
            return try decodeMessage(merged, schema: schema)
        default:
            break
        }

        // 单值标量：protobuf 规则为最后出现的值生效。
        guard let value = values.last else {
            if case .uuidBytes = spec.kind {
                // 服务端总会填 16 字节 UUID；缺失与 Rust `Uuid::from_slice(&[])` 一样视为非法帧。
                throw WebSocketProtobufDecodingError.invalidUUID(field: spec.jsonKey)
            }
            return absentValue(spec)
        }

        switch spec.kind {
        case .string:
            let bytes = try lengthDelimited(value, spec: spec)
            guard let string = String(bytes: bytes, encoding: .utf8) else {
                throw WebSocketProtobufDecodingError.invalidUTF8(field: spec.jsonKey)
            }
            if string.isEmpty, spec.presence == .nullable {
                return NSNull()
            }
            return string
        case .bytesBase64:
            let bytes = try lengthDelimited(value, spec: spec)
            if bytes.isEmpty, spec.presence == .nullable {
                return NSNull()
            }
            return Data(bytes).base64EncodedString()
        case .uuidBytes:
            let bytes = try lengthDelimited(value, spec: spec)
            guard bytes.count == 16 else {
                throw WebSocketProtobufDecodingError.invalidUUID(field: spec.jsonKey)
            }
            return uuidString(bytes)
        case .unixMicrosTimestamp:
            let micros = Int64(bitPattern: try varint(value, spec: spec))
            guard let text = rfc3339(unixMicros: micros) else {
                throw WebSocketProtobufDecodingError.invalidTimestamp(field: spec.jsonKey)
            }
            return text
        case .embeddedJSON:
            let bytes = try lengthDelimited(value, spec: spec)
            if bytes.isEmpty {
                return spec.presence == .required ? "" : NSNull()
            }
            do {
                return try JSONSerialization.jsonObject(with: Data(bytes), options: [.fragmentsAllowed])
            } catch {
                throw WebSocketProtobufDecodingError.invalidEmbeddedJSON(field: spec.jsonKey)
            }
        case .bool:
            let raw = try varint(value, spec: spec)
            if raw == 0, spec.presence == .nullable {
                return NSNull()
            }
            return raw != 0
        case .int32:
            let number = Int32(truncatingIfNeeded: try varint(value, spec: spec))
            if number == 0, spec.presence == .nullable {
                return NSNull()
            }
            return NSNumber(value: number)
        case .int64:
            let number = Int64(bitPattern: try varint(value, spec: spec))
            if number == 0, spec.presence == .nullable {
                return NSNull()
            }
            return NSNumber(value: number)
        case .message, .repeatedMessage, .repeatedString:
            preconditionFailure("message kinds handled above")
        }
    }

    private static func absentValue(_ spec: ProtobufFieldSpec) -> Any {
        switch spec.presence {
        case .nullable, .explicitOptional:
            return NSNull()
        case .required:
            switch spec.kind {
            case .string, .bytesBase64:
                return ""
            case .uuidBytes:
                // 实际不会走到：缺失 UUID 已在 convert 中抛错。
                return ""
            case .unixMicrosTimestamp:
                return rfc3339(unixMicros: 0) ?? ""
            case .embeddedJSON:
                return NSNull()
            case .bool:
                return false
            case .int32, .int64:
                return NSNumber(value: 0)
            case .message:
                return NSNull()
            case .repeatedMessage, .repeatedString:
                return [Any]()
            }
        }
    }

    private static func lengthDelimited(_ value: ProtobufWireValue, spec: ProtobufFieldSpec) throws -> [UInt8] {
        guard case .lengthDelimited(let bytes) = value else {
            throw WebSocketProtobufDecodingError.wireTypeMismatch(field: spec.jsonKey)
        }
        return bytes
    }

    private static func varint(_ value: ProtobufWireValue, spec: ProtobufFieldSpec) throws -> UInt64 {
        guard case .varint(let raw) = value else {
            throw WebSocketProtobufDecodingError.wireTypeMismatch(field: spec.jsonKey)
        }
        return raw
    }
}

// MARK: - Wire 解码

enum ProtobufWireValue: Equatable {
    case varint(UInt64)
    case lengthDelimited([UInt8])
    /// fixed32 / fixed64 / group：当前字段表不使用，只为正确跳过未知字段而保留。
    case skipped
}

struct ProtobufWireField: Equatable {
    let number: Int
    let value: ProtobufWireValue
}

struct ProtobufWireReader {
    private let bytes: [UInt8]
    private var offset: Int
    private let end: Int

    private init(bytes: [UInt8], offset: Int, end: Int) {
        self.bytes = bytes
        self.offset = offset
        self.end = end
    }

    static func readFields(_ bytes: [UInt8]) throws -> [ProtobufWireField] {
        var reader = ProtobufWireReader(bytes: bytes, offset: 0, end: bytes.count)
        var fields: [ProtobufWireField] = []
        while reader.offset < reader.end {
            let (number, wireType) = try reader.readTag()
            if wireType == 4 {
                // 顶层出现 end-group 说明字节非法。
                throw WebSocketProtobufDecodingError.unsupportedWireType(wireType)
            }
            let value = try reader.readValue(wireType: wireType, fieldNumber: number)
            fields.append(ProtobufWireField(number: number, value: value))
        }
        return fields
    }

    private mutating func readTag() throws -> (Int, Int) {
        let key = try readVarint()
        let wireType = Int(key & 0x7)
        let number = key >> 3
        guard number >= 1, number <= 0x1FFF_FFFF else {
            throw WebSocketProtobufDecodingError.invalidFieldNumber
        }
        return (Int(number), wireType)
    }

    private mutating func readValue(wireType: Int, fieldNumber: Int) throws -> ProtobufWireValue {
        switch wireType {
        case 0:
            return .varint(try readVarint())
        case 1:
            try skip(8)
            return .skipped
        case 2:
            let length = try readVarint()
            guard length <= UInt64(end - offset) else {
                throw WebSocketProtobufDecodingError.truncated
            }
            let count = Int(length)
            let slice = Array(bytes[offset..<(offset + count)])
            offset += count
            return .lengthDelimited(slice)
        case 3:
            try skipGroup(fieldNumber: fieldNumber, depth: 0)
            return .skipped
        case 5:
            try skip(4)
            return .skipped
        default:
            throw WebSocketProtobufDecodingError.unsupportedWireType(wireType)
        }
    }

    private mutating func skipGroup(fieldNumber: Int, depth: Int) throws {
        guard depth < 64 else {
            throw WebSocketProtobufDecodingError.unsupportedWireType(3)
        }
        while true {
            guard offset < end else {
                throw WebSocketProtobufDecodingError.truncated
            }
            let (number, wireType) = try readTag()
            if wireType == 4 {
                guard number == fieldNumber else {
                    throw WebSocketProtobufDecodingError.unsupportedWireType(4)
                }
                return
            }
            if wireType == 3 {
                try skipGroup(fieldNumber: number, depth: depth + 1)
            } else {
                _ = try readValue(wireType: wireType, fieldNumber: number)
            }
        }
    }

    private mutating func skip(_ count: Int) throws {
        guard end - offset >= count else {
            throw WebSocketProtobufDecodingError.truncated
        }
        offset += count
    }

    private mutating func readVarint() throws -> UInt64 {
        var result: UInt64 = 0
        var shift: UInt64 = 0
        for index in 0..<10 {
            guard offset < end else {
                throw WebSocketProtobufDecodingError.truncated
            }
            let byte = bytes[offset]
            offset += 1
            if index == 9, byte > 0x01 {
                throw WebSocketProtobufDecodingError.malformedVarint
            }
            result |= UInt64(byte & 0x7F) << shift
            if byte & 0x80 == 0 {
                return result
            }
            shift += 7
        }
        throw WebSocketProtobufDecodingError.malformedVarint
    }
}

// MARK: - 字段表

enum ProtobufFieldPresence: Equatable, Sendable {
    /// 服务端 JSON 中非可空：缺失时输出类型默认值。
    case required
    /// 服务端 Rust 为 `Option`、proto 为普通 proto3 字段：缺失或默认值（""/0/空 bytes）输出 null。
    case nullable
    /// proto 标注 `optional`：有值（哪怕是 ""）原样输出，缺失输出 null。
    case explicitOptional
}

indirect enum ProtobufFieldKind: Sendable {
    case string
    case bool
    case int32
    case int64
    /// bytes → 标准 Base64 字符串。
    case bytesBase64
    /// 以字符串承载的 JSON（`*_json`），输出解析后的 JSON 值。
    case embeddedJSON
    /// 16 字节 bytes → 小写带连字符 UUID 字符串（proto2 `ServerMessageV2`）。
    case uuidBytes
    /// int64 Unix 微秒 → chrono `to_rfc3339()` 同形字符串（proto2 `ServerMessageV2`）。
    case unixMicrosTimestamp
    case message(ProtobufMessageSchema)
    case repeatedMessage(ProtobufMessageSchema)
    /// repeated string → 字符串数组（缺失输出空数组）。
    case repeatedString
}

struct ProtobufFieldSpec: Sendable {
    let number: Int
    let jsonKey: String
    let kind: ProtobufFieldKind
    let presence: ProtobufFieldPresence

    init(_ number: Int, _ jsonKey: String, _ kind: ProtobufFieldKind, _ presence: ProtobufFieldPresence = .required) {
        self.number = number
        self.jsonKey = jsonKey
        self.kind = kind
        self.presence = presence
    }
}

struct ProtobufMessageSchema: Sendable {
    let fields: [ProtobufFieldSpec]

    init(_ fields: [ProtobufFieldSpec]) {
        self.fields = fields
    }
}

enum ServerEventRestoration: Equatable, Sendable {
    case none
    /// `ServerMessageV2` 还原成 v1 `message`。
    case messageV2
}

struct ServerEventVariant: Sendable {
    let type: String
    let schema: ProtobufMessageSchema
    let restoration: ServerEventRestoration

    init(type: String, schema: ProtobufMessageSchema, restoration: ServerEventRestoration = .none) {
        self.type = type
        self.schema = schema
        self.restoration = restoration
    }
}

enum ServerEventSchema {
    private static let attachment = ProtobufMessageSchema([
        .init(1, "key", .string, .nullable),
        .init(2, "name", .string, .nullable),
        .init(3, "mime", .string, .nullable),
        .init(4, "size", .int64, .nullable),
        .init(5, "width", .int32, .nullable),
        .init(6, "height", .int32, .nullable),
        .init(7, "duration_ms", .int32, .nullable),
        .init(8, "thumbnail_key", .string, .nullable),
    ])

    private static let part = ProtobufMessageSchema([
        .init(1, "position", .int32),
        .init(2, "part_type", .string),
        .init(3, "text", .string, .nullable),
        .init(4, "attachment", .message(attachment), .nullable),
        .init(5, "extra", .embeddedJSON, .nullable),
    ])

    private static let quotedMessage = ProtobufMessageSchema([
        .init(1, "id", .string),
        .init(2, "room_id", .string),
        .init(3, "sender_id", .string),
        .init(4, "sender_username", .string, .nullable),
        .init(5, "sender_nickname", .string, .nullable),
        .init(6, "sender_avatar_url", .string, .nullable),
        .init(7, "content", .string, .nullable),
        .init(8, "message_type", .string),
        .init(9, "created_at", .string, .nullable),
        .init(10, "is_deleted", .bool),
        .init(11, "parts", .repeatedMessage(part)),
    ])

    private static let forwardMessage = ProtobufMessageSchema([
        .init(1, "message_id", .string),
        .init(2, "room_id", .string),
        .init(3, "sender_id", .string),
        .init(4, "sender_username", .string, .nullable),
        .init(5, "sender_nickname", .string, .nullable),
    ])

    /// 会话分组（`ChatFolder`）：`emoji`、`deleted_at` 为空串表示没有，还原为 null。
    private static let chatFolder = ProtobufMessageSchema([
        .init(1, "id", .string),
        .init(2, "name", .string),
        .init(3, "emoji", .string, .nullable),
        .init(4, "include_types", .int32),
        .init(5, "include_room_ids", .repeatedString),
        .init(6, "exclude_flags", .int32),
        .init(7, "exclude_room_ids", .repeatedString),
        .init(8, "position", .int32),
        .init(9, "created_at", .string),
        .init(10, "updated_at", .string),
        .init(11, "deleted_at", .string, .nullable),
    ])

    /// proto2 内部标记字段，还原后从 JSON 中移除。
    static let partsFromContentKey = "parts_from_content"

    private static func strings(_ names: String...) -> ProtobufMessageSchema {
        ProtobufMessageSchema(names.enumerated().map { .init($0.offset + 1, $0.element, .string) })
    }

    static let variants: [Int: ServerEventVariant] = [
        1: .init(type: "authed", schema: strings("user_id", "conn_id")),
        2: .init(type: "joined", schema: strings("room_id")),
        3: .init(type: "left", schema: strings("room_id")),
        4: .init(type: "message", schema: ProtobufMessageSchema([
            .init(1, "id", .string),
            .init(2, "message_id", .string),
            .init(3, "room_id", .string),
            .init(4, "sender_id", .string),
            .init(5, "sender_username", .string, .nullable),
            .init(6, "sender_nickname", .string, .nullable),
            .init(7, "sender_avatar_url", .string, .nullable),
            .init(8, "content", .string),
            .init(9, "message_type", .string),
            .init(10, "timestamp", .string),
            .init(11, "quoted_message", .message(quotedMessage), .nullable),
            .init(12, "forward_message", .message(forwardMessage), .nullable),
            .init(13, "parts", .repeatedMessage(part)),
            .init(14, "encrypted_content", .bytesBase64, .nullable),
            .init(15, "encryption_metadata", .embeddedJSON, .nullable),
            .init(16, "room_seq", .int64, .nullable),
            // 024：@ 提及；空数组 / false 还原为 null（旧服务端不带）。
            .init(17, "mentioned_user_ids", .repeatedString, .nullable),
            .init(18, "mention_all", .bool, .nullable),
        ])),
        5: .init(type: "message_read", schema: ProtobufMessageSchema([
            .init(1, "room_id", .string),
            .init(2, "message_id", .string),
            .init(3, "reader_id", .string),
            .init(4, "read_at", .string),
            // 水位时间（ISO8601）与读者本人的剩余未读；旧服务端不带 → null。
            .init(5, "read_until_at", .string, .nullable),
            .init(6, "unread_count", .int64, .nullable),
        ])),
        6: .init(type: "message_update", schema: ProtobufMessageSchema([
            .init(1, "room_id", .string),
            .init(2, "message_id", .string),
            .init(3, "is_deleted", .bool),
            .init(4, "deleted_at", .string, .nullable),
            .init(5, "update_type", .string),
            .init(6, "edited_at", .string, .nullable),
            .init(7, "content", .string, .nullable),
            .init(8, "recalled_by_admin", .bool),
            .init(9, "recalled_by", .string, .nullable),
            // 019：删除原因与执行者；0 / 空串表示未携带（JSON 省略）。
            .init(10, "deleted_reason", .int32, .nullable),
            .init(11, "deleted_by", .string, .nullable),
        ])),
        7: .init(type: "pin_update", schema: ProtobufMessageSchema([
            .init(1, "room_id", .string),
            .init(2, "message_id", .string, .nullable),
            .init(3, "is_pinned", .bool),
            .init(4, "pinned_at", .string, .nullable),
            .init(5, "pinned_by", .string, .nullable),
        ])),
        8: .init(type: "error", schema: strings("message")),
        9: .init(type: "pong", schema: ProtobufMessageSchema([])),
        10: .init(type: "friend_request_update", schema: ProtobufMessageSchema([
            .init(1, "pending_count", .int32),
        ])),
        11: .init(type: "room_created", schema: ProtobufMessageSchema([
            .init(1, "room_id", .string),
            .init(2, "room_name", .string),
            .init(3, "room_type", .string),
            .init(4, "initiator_id", .string),
            .init(5, "owner_id", .string),
            .init(6, "description", .string, .nullable),
            .init(7, "avatar_url", .string, .nullable),
            .init(8, "created_at", .string, .nullable),
        ])),
        12: .init(type: "user_banned", schema: strings("user_id", "reason")),
        13: .init(type: "group_dissolved", schema: strings("room_id")),
        14: .init(type: "group_owner_transferred", schema: strings("room_id", "old_owner_id", "new_owner_id")),
        15: .init(type: "room_updated", schema: ProtobufMessageSchema([
            .init(1, "room_id", .string),
            .init(2, "room_name", .string),
            .init(3, "room_type", .string),
            .init(4, "avatar_url", .string, .nullable),
            .init(5, "avatar_object_key", .string, .nullable),
            .init(6, "description", .string, .nullable),
        ])),
        16: .init(type: "group_settings_updated", schema: ProtobufMessageSchema([
            .init(1, "room_id", .string),
            .init(2, "global_mute_enabled", .bool),
            .init(3, "global_mute_reason", .string, .explicitOptional),
            .init(4, "global_mute_until", .string, .explicitOptional),
            .init(5, "global_mute_set_by", .string, .explicitOptional),
        ])),
        17: .init(type: "group_member_changed", schema: ProtobufMessageSchema([
            .init(1, "room_id", .string),
            .init(2, "member_id", .string),
            .init(3, "change_type", .string),
            .init(4, "new_role", .string, .explicitOptional),
            .init(5, "operator_id", .string, .explicitOptional),
            .init(6, "reason", .string, .explicitOptional),
            .init(7, "until", .string, .explicitOptional),
        ])),
        18: .init(type: "friend_profile_updated", schema: ProtobufMessageSchema([
            .init(1, "user_id", .string),
            .init(2, "username", .string, .nullable),
            .init(3, "nickname", .string, .nullable),
            .init(4, "avatar_url", .string, .nullable),
            .init(5, "avatar_object_key", .string, .nullable),
        ])),
        19: .init(type: "room_history_cleared", schema: ProtobufMessageSchema([
            .init(1, "room_id", .string),
            .init(2, "cleared_by", .string, .nullable),
            .init(3, "cleared_at", .string),
            // 019：3 清空 / 4 为对方删除；for_both、retained 仅为 true 时出现。
            .init(4, "deleted_reason", .int32, .nullable),
            .init(5, "for_both", .bool, .nullable),
            .init(6, "retained", .bool, .nullable),
        ])),
        20: .init(type: "friendship_deleted", schema: strings("user_id")),
        21: .init(type: "reaction_update", schema: strings("room_id", "message_id", "reaction_key", "user_id", "action")),
        22: .init(type: "typing_update", schema: ProtobufMessageSchema([
            .init(1, "room_id", .string),
            .init(2, "user_id", .string),
            .init(3, "is_typing", .bool),
            .init(4, "expires_in_ms", .int32),
        ])),
        23: .init(type: "group_announcement_updated", schema: ProtobufMessageSchema([
            .init(1, "room_id", .string),
            .init(2, "content", .string, .nullable),
            .init(3, "updated_by", .string),
            .init(4, "updated_at", .string),
        ])),
        24: .init(type: "qr_status_changed", schema: ProtobufMessageSchema([
            .init(1, "qr_id", .string),
            .init(2, "status", .string),
            .init(3, "login_code", .string, .nullable),
        ])),
        25: .init(type: "poll_update", schema: strings("room_id", "poll_id")),
        26: .init(type: "group_invitation", schema: strings(
            "invitation_id", "room_id", "room_name", "inviter_id", "inviter_name"
        )),
        27: .init(type: "message", schema: ProtobufMessageSchema([
            .init(1, "id", .uuidBytes),
            .init(2, "room_id", .uuidBytes),
            .init(3, "sender_id", .uuidBytes),
            .init(4, "sender_username", .string, .nullable),
            .init(5, "sender_nickname", .string, .nullable),
            .init(6, "sender_avatar_url", .string, .nullable),
            .init(7, "content", .string),
            .init(8, "message_type", .string),
            .init(9, "timestamp", .unixMicrosTimestamp),
            .init(10, "quoted_message", .message(quotedMessage), .nullable),
            .init(11, "forward_message", .message(forwardMessage), .nullable),
            .init(12, "parts", .repeatedMessage(part)),
            .init(13, "encrypted_content", .bytesBase64, .nullable),
            .init(14, "encryption_metadata", .embeddedJSON, .nullable),
            .init(15, partsFromContentKey, .bool),
            .init(16, "room_seq", .int64, .nullable),
            .init(17, "mentioned_user_ids", .repeatedString, .nullable),
            .init(18, "mention_all", .bool, .nullable),
        ]), restoration: .messageV2),
        // 用户级服务端设置（011 FR-024～026）：proto3 省略的 false / 0 由 absentValue 补回；
        // `updated_at` 空串（从未保存过）还原为 null。
        28: .init(type: "user_settings_update", schema: ProtobufMessageSchema([
            .init(1, "last_seen_visibility", .int32),
            .init(2, "phone_visibility", .int32),
            .init(3, "friend_request_policy", .int32),
            .init(4, "discoverable_by_phone", .bool),
            .init(5, "read_receipts_enabled", .bool),
            .init(6, "notify_private", .bool),
            .init(7, "notify_group", .bool),
            .init(8, "notify_show_preview", .bool),
            .init(9, "link_preview_enabled", .bool),
            .init(10, "updated_at", .string, .nullable),
            .init(11, "room_notifications_reset", .bool),
            // 019 FR-034 / FR-030。
            .init(12, "group_invite_policy", .int32),
            .init(20, "translate_receive_auto", .bool),
            .init(21, "translate_keep_original", .bool),
            .init(22, "translate_target_lang", .string, .nullable),
            .init(23, "translate_skip_langs", .repeatedString),
        ])),
        29: .init(type: "chat_folders_update", schema: ProtobufMessageSchema([
            .init(1, "folders", .repeatedMessage(chatFolder)),
        ])),
        30: .init(type: "room_marked_unread_update", schema: ProtobufMessageSchema([
            .init(1, "room_ids", .repeatedString),
            .init(2, "marked_unread", .bool),
            .init(3, "marked_unread_at", .string, .nullable),
            .init(4, "read_all", .bool),
        ])),
        // 014：`data_json` 是 `GET /users/me/entitlements` 的完整响应体，JSON 里为 `data`。
        31: .init(type: "entitlements_update", schema: ProtobufMessageSchema([
            .init(1, "reason", .string),
            .init(2, "plan_code", .string),
            .init(3, "data", .embeddedJSON),
        ])),
        // 019 FR-001 / FR-003 / FR-023：本人设备事件。
        40: .init(type: "messages_hidden", schema: ProtobufMessageSchema([
            .init(1, "room_id", .string),
            .init(2, "message_ids", .repeatedString),
        ])),
        41: .init(type: "chat_deleted", schema: ProtobufMessageSchema([
            .init(1, "room_id", .string),
            .init(2, "deleted_at", .string),
            .init(3, "for_both", .bool),
            .init(4, "left_group", .bool),
        ])),
        42: .init(type: "user_qr_token_update", schema: strings("token", "created_at", "url", "qr_content")),
        43: .init(type: "diagnostic_log_request", schema: ProtobufMessageSchema([
            .init(1, "request_id", .string),
            .init(2, "platform", .string),
            .init(3, "days", .int32),
            .init(4, "silent", .bool),
            .init(5, "expires_at", .string),
            .init(6, "reason", .string),
        ])),
    ]
}
