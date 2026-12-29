import Foundation
import XCTest
@testable import RedCodeNetworking

/// 以服务端导出的 `api/proto/fixtures/ws_server_events.json` 为契约基准：
/// 每项 `protobuf_base64` 经本地解码还原的 JSON 必须与 `json` 深度相等（null 与缺失视为相同，数字按数值比较）。
final class WebSocketProtobufDecoderTests: XCTestCase {
    func testEveryServerFixtureDecodesToIdenticalJSON() throws {
        let events = try loadFixtureEvents()
        XCTAssertGreaterThanOrEqual(events.count, 26)

        var coveredTypes = Set<String>()
        for event in events {
            let name = event["name"] as? String ?? "?"
            let variant = event["variant"] as? String ?? "?"
            let label = "\(name)/\(variant)"
            let base64 = try XCTUnwrap(event["protobuf_base64"] as? String, label)
            let expected = try XCTUnwrap(event["json"] as? [String: Any], label)
            let bytes = try XCTUnwrap(Data(base64Encoded: base64), label)

            let decoded = try XCTUnwrap(
                try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: bytes),
                "\(label) 不应被当作未知事件忽略"
            )
            // 经 JSONSerialization 往返，确认输出可被现有文本 JSON 路径消费。
            let data = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonData(fromServerEvent: bytes), label)
            let roundTripped = try XCTUnwrap(try JSONSerialization.jsonObject(with: data) as? [String: Any], label)

            assertJSONEqual(decoded, expected, path: label)
            assertJSONEqual(roundTripped, expected, path: label)

            let typed = try JSONDecoder().decode(WebSocketServerEvent.self, from: data)
            XCTAssertEqual(typed.type, name, label)
            coveredTypes.insert(name)
        }

        let distinctFixtureNames = Set(events.compactMap { $0["name"] as? String })
        XCTAssertEqual(coveredTypes, distinctFixtureNames)
        XCTAssertGreaterThanOrEqual(coveredTypes.count, 26)
    }

    /// `format=proto2`：消息事件的 `protobuf2_base64`（`message_v2`）还原后与 `json` 深度相等。
    func testEveryProto2FixtureDecodesToIdenticalJSON() throws {
        let events = try loadFixtureEvents()
        var coveredVariants = Set<String>()
        for event in events {
            guard let base64 = event["protobuf2_base64"] as? String else {
                continue
            }
            let name = event["name"] as? String ?? "?"
            let variant = event["variant"] as? String ?? "?"
            let label = "\(name)/\(variant)/proto2"
            let expected = try XCTUnwrap(event["json"] as? [String: Any], label)
            let bytes = try XCTUnwrap(Data(base64Encoded: base64), label)
            // ServerEvent 顶层 tag 必须是字段 27（0xDA 0x01）。
            XCTAssertEqual(Array(bytes.prefix(2)), [0xDA, 0x01], label)

            let decoded = try XCTUnwrap(
                try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: bytes),
                "\(label) 不应被当作未知事件忽略"
            )
            let data = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonData(fromServerEvent: bytes), label)
            let roundTripped = try XCTUnwrap(try JSONSerialization.jsonObject(with: data) as? [String: Any], label)

            assertJSONEqual(decoded, expected, path: label)
            assertJSONEqual(roundTripped, expected, path: label)
            XCTAssertNil(decoded["parts_from_content"], "\(label) 内部标记不应泄漏到 JSON")

            // proto2 与 proto 还原结果也必须一致。
            let v1Bytes = try XCTUnwrap(Data(base64Encoded: try XCTUnwrap(event["protobuf_base64"] as? String)), label)
            let v1 = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: v1Bytes), label)
            assertJSONEqual(decoded, v1, path: "\(label) vs proto")

            let typed = try JSONDecoder().decode(WebSocketServerEvent.self, from: data)
            XCTAssertEqual(typed.type, "message", label)
            coveredVariants.insert(variant)
        }
        XCTAssertEqual(coveredVariants, ["text", "full", "minimal"])
    }

    func testProto2TimestampMatchesChronoRFC3339FractionDigits() {
        let base: Int64 = 1_783_080_000_000_000 // 2026-07-03T12:00:00Z
        let cases: [(Int64, String)] = [
            (base, "2026-07-03T12:00:00+00:00"),
            (base + 120_000, "2026-07-03T12:00:00.120+00:00"),
            (base + 1_000, "2026-07-03T12:00:00.001+00:00"),
            (base + 123_456, "2026-07-03T12:00:00.123456+00:00"),
            (base + 123_450, "2026-07-03T12:00:00.123450+00:00"),
            (base + 1, "2026-07-03T12:00:00.000001+00:00"),
            (base + 999_999, "2026-07-03T12:00:00.999999+00:00"),
            (0, "1970-01-01T00:00:00+00:00"),
            (-1, "1969-12-31T23:59:59.999999+00:00"),
            (-1_000_000, "1969-12-31T23:59:59+00:00"),
            (951_782_400_000_000, "2000-02-29T00:00:00+00:00"),
            (1_763_195_401_123_456, "2025-11-15T08:30:01.123456+00:00"),
            (253_402_300_799_999_999, "9999-12-31T23:59:59.999999+00:00"),
        ]
        for (micros, expected) in cases {
            XCTAssertEqual(WebSocketProtobufEventDecoder.rfc3339(unixMicros: micros), expected, "\(micros)")
        }
        XCTAssertNil(WebSocketProtobufEventDecoder.rfc3339(unixMicros: 253_402_300_800_000_000))
        XCTAssertNil(WebSocketProtobufEventDecoder.rfc3339(unixMicros: Int64.min))
    }

    func testProto2MessageWithInvalidUUIDThrows() {
        // message_v2{id: 3 字节} → 非法 UUID。
        let message: [UInt8] = [0x0A, 0x03, 0x01, 0x02, 0x03]
        XCTAssertThrowsError(
            try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data([0xDA, 0x01, UInt8(message.count)] + message))
        )
        // message_v2 缺少 id/room_id/sender_id。
        XCTAssertThrowsError(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data([0xDA, 0x01, 0x00])))
    }

    func testLargeInt64SizeAndBase64AreExact() throws {
        let events = try loadFixtureEvents()
        let full = try XCTUnwrap(events.first { $0["name"] as? String == "message" && $0["variant"] as? String == "full" })
        let bytes = try XCTUnwrap(Data(base64Encoded: try XCTUnwrap(full["protobuf_base64"] as? String)))
        let object = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: bytes))

        let parts = try XCTUnwrap(object["parts"] as? [[String: Any]])
        let attachment = try XCTUnwrap(parts[1]["attachment"] as? [String: Any])
        XCTAssertEqual((attachment["size"] as? NSNumber)?.int64Value, 123_456_789_012)
        XCTAssertEqual(object["encrypted_content"] as? String, "AAEC+v8=")
    }

    func testNegativeInt32DecodesWithProtobufSignExtension() throws {
        // ServerEvent{friend_request_update{pending_count: -5}}：int32 负数以 10 字节 varint 编码。
        let inner: [UInt8] = [0x08, 0xFB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01]
        let frame = Data([0x52, UInt8(inner.count)] + inner)
        let object = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: frame))

        XCTAssertEqual(object["type"] as? String, "friend_request_update")
        XCTAssertEqual((object["pending_count"] as? NSNumber)?.intValue, -5)
    }

    /// 024：`message`（field 4）新增 `mentioned_user_ids`（17，repeated string）与 `mention_all`（18，bool）；缺省还原为 null。
    func testMessageMentionFieldsDecodeAndDefaultToNull() throws {
        var inner: [UInt8] = [0x0A, 0x02, 0x6D, 0x31]            // id = "m1"
        inner += [0x12, 0x02, 0x6D, 0x31]                         // message_id
        inner += [0x1A, 0x02, 0x72, 0x31]                         // room_id = "r1"
        inner += [0x22, 0x02, 0x75, 0x32]                         // sender_id = "u2"
        inner += [0x42, 0x02, 0x68, 0x69]                         // content = "hi"
        inner += [0x8A, 0x01, 0x02, 0x75, 0x31]                   // 17: "u1"
        inner += [0x8A, 0x01, 0x02, 0x75, 0x33]                   // 17: "u3"
        inner += [0x90, 0x01, 0x01]                               // 18: true
        let withMentions = try XCTUnwrap(
            try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data([0x22, UInt8(inner.count)] + inner))
        )
        XCTAssertEqual(withMentions["mentioned_user_ids"] as? [String], ["u1", "u3"])
        XCTAssertEqual(withMentions["mention_all"] as? Bool, true)

        let typed = try JSONDecoder().decode(
            ChatMessage.self,
            from: try XCTUnwrap(
                try WebSocketProtobufEventDecoder.jsonData(fromServerEvent: Data([0x22, UInt8(inner.count)] + inner))
            )
        )
        XCTAssertEqual(typed.mentionedUserIDs, ["u1", "u3"])
        XCTAssertTrue(typed.mentionAll)

        let plain = Array(inner.dropLast(13))
        let without = try XCTUnwrap(
            try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data([0x22, UInt8(plain.count)] + plain))
        )
        XCTAssertTrue(without["mentioned_user_ids"] is NSNull)
        XCTAssertTrue(without["mention_all"] is NSNull)
    }

    func testUnknownOneofFieldIsIgnored() throws {
        // field 200, wire type 2, payload 为任意子消息。
        let frame = Data([0xC2, 0x0C, 0x03, 0x0A, 0x01, 0x78])
        XCTAssertNil(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: frame))
        XCTAssertNil(try WebSocketProtobufEventDecoder.jsonData(fromServerEvent: frame))
        XCTAssertNil(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data()))
    }

    func testUnknownFieldsInsideKnownMessageAreSkippedByWireType() throws {
        // joined{room_id:"r", 99:varint, 98:fixed64, 97:fixed32, 96:bytes, 95:group{1:varint}}
        var inner: [UInt8] = [0x0A, 0x01, 0x72]
        inner += [0x98, 0x06, 0x96, 0x01]                           // field 99 varint 150
        inner += [0x91, 0x06] + [UInt8](repeating: 0xAB, count: 8)  // field 98 fixed64
        inner += [0x8D, 0x06] + [UInt8](repeating: 0xCD, count: 4)  // field 97 fixed32
        inner += [0x82, 0x06, 0x02, 0x01, 0x02]                     // field 96 bytes
        inner += [0xFB, 0x05, 0x08, 0x01, 0xFC, 0x05]               // field 95 start-group / 1:1 / end-group
        let frame = Data([0x12, UInt8(inner.count)] + inner)

        let object = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: frame))
        XCTAssertEqual(object["type"] as? String, "joined")
        XCTAssertEqual(object["room_id"] as? String, "r")
        XCTAssertEqual(object.count, 2)
    }

    func testExplicitOptionalEmptyStringIsPreservedWhileNullableEmptyBecomesNull() throws {
        // group_settings_updated{room_id:"r", global_mute_reason:""}
        let settings: [UInt8] = [0x0A, 0x01, 0x72, 0x1A, 0x00]
        let settingsFrame = Data([0x82, 0x01, UInt8(settings.count)] + settings)
        let settingsObject = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: settingsFrame))
        XCTAssertEqual(settingsObject["global_mute_reason"] as? String, "")
        XCTAssertTrue(settingsObject["global_mute_until"] is NSNull)
        XCTAssertEqual(settingsObject["global_mute_enabled"] as? Bool, false)

        // room_updated{room_id:"r", avatar_url:""} → avatar_url 为 null，room_name 缺失 → ""。
        let room: [UInt8] = [0x0A, 0x01, 0x72, 0x22, 0x00]
        let roomFrame = Data([0x7A, UInt8(room.count)] + room)
        let roomObject = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: roomFrame))
        XCTAssertTrue(roomObject["avatar_url"] is NSNull)
        XCTAssertEqual(roomObject["room_name"] as? String, "")
    }

    func testTruncatedOrMalformedBytesThrowWithoutCrashing() {
        let malformed: [(String, [UInt8])] = [
            ("长度超出剩余字节", [0x22, 0x0A, 0x01]),
            ("varint 未结束", [0x22, 0xFF]),
            ("tag 截断", [0x80]),
            ("varint 超过 10 字节", [0x08] + [UInt8](repeating: 0xFF, count: 11)),
            ("非法 wire type 7", [0x0F]),
            ("字段号 0", [0x02, 0x00]),
            ("顶层孤立 end-group", [0x0C]),
            ("未闭合 group", [0xFB, 0x05, 0x08, 0x01]),
            ("fixed64 截断", [0x09, 0x01, 0x02]),
            ("子消息截断", [0x12, 0x03, 0x0A, 0x05, 0x72]),
            ("子消息字符串非法 UTF-8", [0x12, 0x03, 0x0A, 0x01, 0xFF]),
            ("子消息 wire type 不匹配", [0x12, 0x02, 0x08, 0x01]),
            ("oneof 不是 length-delimited", [0x10, 0x01]),
            ("extra_json 非法", messageWithPartExtra("{not json")),
        ]
        for (label, bytes) in malformed {
            XCTAssertThrowsError(
                try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: Data(bytes)),
                label
            )
        }
    }

    func testRandomBytesNeverCrash() {
        var generator = SystemRandomNumberGenerator()
        for _ in 0..<2_000 {
            let count = Int.random(in: 0..<64, using: &generator)
            let bytes = (0..<count).map { _ in UInt8.random(in: 0...255, using: &generator) }
            _ = try? WebSocketProtobufEventDecoder.jsonData(fromServerEvent: Data(bytes))
        }
    }
}

private func messageWithPartExtra(_ extraJSON: String) -> [UInt8] {
    let extra = Array(extraJSON.utf8)
    let part: [UInt8] = [0x2A, UInt8(extra.count)] + extra
    let message: [UInt8] = [0x6A, UInt8(part.count)] + part
    return [0x22, UInt8(message.count)] + message
}

private func loadFixtureEvents(file: StaticString = #filePath) throws -> [[String: Any]] {
    var directory = URL(fileURLWithPath: "\(file)").deletingLastPathComponent()
    let relative = "api/proto/fixtures/ws_server_events.json"
    while directory.path != "/" {
        let candidate = directory.appendingPathComponent(relative)
        if FileManager.default.fileExists(atPath: candidate.path) {
            let data = try Data(contentsOf: candidate)
            let root = try XCTUnwrap(try JSONSerialization.jsonObject(with: data) as? [String: Any])
            return try XCTUnwrap(root["events"] as? [[String: Any]])
        }
        directory.deleteLastPathComponent()
    }
    throw XCTSkip("未找到仓库夹具 \(relative)")
}

/// 深度比较：null 与缺失等价；数字按数值比较（区分 Bool 与数字）。
private func assertJSONEqual(
    _ actual: Any?,
    _ expected: Any?,
    path: String,
    file: StaticString = #filePath,
    line: UInt = #line
) {
    let actualIsNull = actual == nil || actual is NSNull
    let expectedIsNull = expected == nil || expected is NSNull
    if actualIsNull || expectedIsNull {
        XCTAssertEqual(actualIsNull, expectedIsNull, "\(path): \(String(describing: actual)) != \(String(describing: expected))", file: file, line: line)
        return
    }

    switch (actual, expected) {
    case (let lhs as [String: Any], let rhs as [String: Any]):
        for key in Set(lhs.keys).union(rhs.keys) {
            assertJSONEqual(lhs[key], rhs[key], path: "\(path).\(key)", file: file, line: line)
        }
    case (let lhs as [Any], let rhs as [Any]):
        XCTAssertEqual(lhs.count, rhs.count, "\(path): 数组长度不一致", file: file, line: line)
        for (index, pair) in zip(lhs, rhs).enumerated() {
            assertJSONEqual(pair.0, pair.1, path: "\(path)[\(index)]", file: file, line: line)
        }
    case (let lhs as String, let rhs as String):
        XCTAssertEqual(lhs, rhs, path, file: file, line: line)
    case (let lhs as NSNumber, let rhs as NSNumber):
        XCTAssertEqual(isBoolean(lhs), isBoolean(rhs), "\(path): Bool/数字类型不一致", file: file, line: line)
        if isBoolean(lhs) {
            XCTAssertEqual(lhs.boolValue, rhs.boolValue, path, file: file, line: line)
        } else {
            XCTAssertEqual(lhs.compare(rhs), .orderedSame, "\(path): \(lhs) != \(rhs)", file: file, line: line)
        }
    default:
        XCTFail("\(path): 类型不一致 \(String(describing: actual)) vs \(String(describing: expected))", file: file, line: line)
    }
}

private func isBoolean(_ number: NSNumber) -> Bool {
    CFGetTypeID(number) == CFBooleanGetTypeID()
}
