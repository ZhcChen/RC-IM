import XCTest
@testable import RedCodeNetworking

/// T022（FR-050/FR-051）：未知消息/分片/会话类型保留原始值；单条坏数据只跳过该条；保留服务端原始 JSON。
final class UnknownContentDecodingTests: XCTestCase {
    private func decode<T: Decodable>(_ type: T.Type, _ json: String) throws -> T {
        try JSONDecoder().decode(type, from: Data(json.utf8))
    }

    // MARK: - 类型保留

    func testUnknownMessageTypeKeepsRawValueAndContent() throws {
        let message = try decode(ChatMessage.self, """
        {"id":"m1","room_id":"r1","sender_id":"u2","content":"hola","message_type":"Sticker","created_at":"2026-11-19T10:00:00Z"}
        """)
        XCTAssertEqual(message.messageType, .unknown("Sticker"))
        XCTAssertEqual(message.messageType.rawValue, "Sticker")
        XCTAssertFalse(message.messageType.isKnown)
        XCTAssertEqual(message.content, "hola")
        XCTAssertTrue(message.hasUnsupportedContent)
    }

    func testUnknownMessageTypeWithoutContentDecodes() throws {
        let message = try decode(ChatMessage.self, """
        {"id":"m1","room_id":"r1","sender_id":"u2","message_type":"location","created_at":"2026-11-19T10:00:00Z"}
        """)
        XCTAssertEqual(message.messageType, .unknown("location"))
        XCTAssertEqual(message.content, "")
        XCTAssertTrue(message.hasUnsupportedContent)
    }

    func testKnownTypesStillCaseInsensitiveAndMissingTypeIsText() throws {
        XCTAssertEqual(ChatMessageType(rawValue: "IMAGE"), .image)
        XCTAssertEqual(ChatMessageType(rawValue: "mixed"), .mixed)
        XCTAssertEqual(ChatMessageType(knownRawValue: "video"), .video)
        XCTAssertNil(ChatMessageType(knownRawValue: "sticker"))
        let message = try decode(ChatMessage.self, """
        {"id":"m1","room_id":"r1","sender_id":"u2","content":"x"}
        """)
        XCTAssertEqual(message.messageType, .text)
        XCTAssertFalse(message.hasUnsupportedContent)
        let encoded = try JSONEncoder().encode([ChatMessageType.unknown("poll_v2"), .file])
        XCTAssertEqual(String(decoding: encoded, as: UTF8.self), #"["poll_v2","file"]"#)
    }

    func testUnknownPartTypeIsUnsupportedAndExcludedFromAttachments() throws {
        let message = try decode(ChatMessage.self, """
        {"id":"m1","room_id":"r1","sender_id":"u2","content":"","message_type":"mixed",
         "parts":[
           {"position":0,"part_type":"image","attachment":{"key":"k-img","mime":"image/png"}},
           {"position":1,"part_type":"sticker","attachment":{"key":"k-sticker"},"extra":{"sticker":{"pack_id":"p"}}}
         ]}
        """)
        XCTAssertEqual(message.parts.map(\.partType), [.image, .unknown("sticker")])
        XCTAssertEqual(message.parts.map(\.isSupported), [true, false])
        XCTAssertEqual(message.attachments.map(\.key), ["k-img"])
        XCTAssertTrue(message.hasUnsupportedContent)
    }

    func testPartMissingTypeIsUnsupportedAndMissingPositionFallsBackToIndex() throws {
        let message = try decode(ChatMessage.self, """
        {"id":"m1","room_id":"r1","sender_id":"u2","content":"c",
         "parts":[
           {"part_type":"text","text":"a"},
           {"text":"no type"},
           {"part_type":"text","position":"bad","text":"c"},
           {"part_type":"file","position":9,"attachment":{"name":"missing key"}}
         ]}
        """)
        XCTAssertEqual(message.parts.map(\.position), [0, 1, 2, 9])
        XCTAssertEqual(message.parts[1].partType, .unknown(""))
        XCTAssertFalse(message.parts[1].isSupported)
        // 附件结构不对时只把附件置空，不让整条消息失败。
        XCTAssertNil(message.parts[3].attachment)
        XCTAssertEqual(message.parts[3].partType, .file)
    }

    func testMalformedNestedFieldsDoNotFailMessage() throws {
        let message = try decode(ChatMessage.self, """
        {"id":"m1","room_id":"r1","sender_id":"u2","content":"ok",
         "quoted_message":{"content":"missing ids"},
         "parts":[{"part_type":"text","text":"ok"}, 42],
         "reactions":[{"reaction_key":"👍","count":1,"has_self":false},{"reaction_key":"x"}]}
        """)
        XCTAssertNil(message.quotedMessage)
        XCTAssertEqual(message.parts.count, 1)
        XCTAssertEqual(message.reactions.map(\.reactionKey), ["👍"])
    }

    func testUnknownChatTypeIsNotPrivate() throws {
        let summary = try decode(ChatSummary.self, """
        {"room_id":"r9","room_type":"channel","name":"News"}
        """)
        XCTAssertEqual(summary.roomType, .unknown("channel"))
        XCTAssertNotEqual(summary.roomType, .privateChat)
        XCTAssertFalse(summary.roomType.isKnown)
        XCTAssertEqual(summary.displayName, "News")

        let unnamed = try decode(ChatSummary.self, """
        {"room_id":"r10","room_type":"broadcast"}
        """)
        XCTAssertEqual(unnamed.displayName, ChatSummary.unsupportedConversationName)

        XCTAssertEqual(ChatType(rawValue: "public"), .group)
        XCTAssertEqual(ChatType(rawValue: "private"), .privateChat)
        XCTAssertEqual(ChatType.unknown("channel").rawValue, "channel")
        // 字段缺失时沿用旧行为（旧服务端只有私聊返回不带 room_type）。
        let legacy = try decode(ChatSummary.self, #"{"room_id":"r11","friend_username":"bob"}"#)
        XCTAssertEqual(legacy.roomType, .privateChat)
    }

    func testChatSummaryPreviewForUnknownLastMessageType() throws {
        let summary = try decode(ChatSummary.self, """
        {"room_id":"r1","room_type":"group","name":"g",
         "last_message":{"id":"m1","content":"","message_type":"sticker","sender_id":"u2"}}
        """)
        XCTAssertEqual(summary.lastMessagePreview, ChatSummary.unsupportedMessageToken)

        let withText = try decode(ChatSummary.self, """
        {"room_id":"r1","room_type":"group","name":"g",
         "last_message":{"id":"m1","content":"hola","message_type":"sticker","sender_id":"u2"}}
        """)
        XCTAssertEqual(withText.lastMessagePreview, "hola")
    }

    func testMediaPartTypeDecodesUnknownAsFile() throws {
        XCTAssertEqual(try decode([MediaPartType].self, #"["image","Video","sticker",1]"#), [.image, .video, .file, .file])
    }

    // MARK: - lossy 数组

    func testLossyArraySkipsBrokenElementsAndKeepsOrder() throws {
        let list = try decode(LossyDecodableArray<ChatMessage>.self, """
        [
          {"id":"m1","room_id":"r1","sender_id":"u2","content":"first"},
          {"room_id":"r1","sender_id":"u2","content":"missing id"},
          "garbage",
          {"id":"m3","room_id":"r1","sender_id":"u2","content":"third","message_type":"future"}
        ]
        """)
        XCTAssertEqual(list.elements.map(\.id), ["m1", "m3"])
        XCTAssertEqual(list.skippedCount, 2)
    }

    func testLossyArrayRejectsNonArrayRoot() {
        XCTAssertThrowsError(try decode(LossyDecodableArray<ChatMessage>.self, #"{"id":"m1"}"#))
    }

    func testLoadMessagesSkipsBrokenMessageAndReturnsRest() async throws {
        let client = makeClient(json: """
        [
          {"id":"m2","room_id":"r1","sender_id":"u2","content":"later","created_at":"2026-11-19T10:00:02Z"},
          {"id":"bad","room_id":"r1","content":"no sender"},
          {"id":"m1","room_id":"r1","sender_id":"u2","content":"","message_type":"sticker","created_at":"2026-11-19T10:00:01Z"}
        ]
        """)
        let messages = try await client.loadMessages(roomID: "r1", token: "t", limit: 50, beforeID: nil, sinceID: nil)
        XCTAssertEqual(messages.map(\.id), ["m1", "m2"])
        XCTAssertEqual(messages.first?.messageType, .unknown("sticker"))
    }

    func testPinnedAndAroundMessagesAreLossy() async throws {
        let json = """
        [{"id":"m1","room_id":"r1","sender_id":"u2","content":"a"},{"id":"m2"}]
        """
        let pinned = try await makeClient(json: json).fetchPinnedMessages(roomID: "r1", token: "t")
        XCTAssertEqual(pinned.map(\.id), ["m1"])
        let around = try await makeClient(json: json).loadMessagesAround(roomID: "r1", messageID: "m1", limit: 10, token: "t")
        XCTAssertEqual(around.map(\.id), ["m1"])
    }

    func testFetchChatsSkipsBrokenSummaryAndKeepsUnknownType() async throws {
        let chats = try await makeClient(json: """
        [
          {"room_id":"r1","room_type":"group","name":"g"},
          {"name":"no id"},
          {"room_id":"r2","room_type":"channel","name":"c"}
        ]
        """).fetchChats(token: "t")
        XCTAssertEqual(Set(chats.map(\.roomID)), ["r1", "r2"])
        XCTAssertEqual(chats.first { $0.roomID == "r2" }?.roomType, .unknown("channel"))
    }

    func testSearchResultsAndReactionsAreLossy() async throws {
        let response = try await makeClient(json: """
        {"results":[
          {"id":"s1","room_id":"r1","content":"hit","message_type":"sticker","timestamp":"2026-11-19T10:00:00Z"},
          {"id":"s2"}
         ],
         "stats":{"total_results":2,"search_time_ms":3,"query":"hit"},"has_more":false}
        """).searchMessages(query: "hit", roomID: nil, messageType: nil, limit: 20, offset: 0, token: "t")
        XCTAssertEqual(response.results.map(\.id), ["s1"])
        XCTAssertEqual(response.results.first?.messageType, .unknown("sticker"))

        let reactions = try await makeClient(json: """
        {"summaries":[{"reaction_key":"👍","count":2,"has_self":true},{"count":1}]}
        """).fetchMessageReactions(roomID: "r1", messageID: "m1", token: "t")
        XCTAssertEqual(reactions.map(\.reactionKey), ["👍"])
    }

    // MARK: - 原始 JSON 保留

    func testDecodedMessageKeepsServerRawPayloadIncludingUnknownFields() throws {
        let message = try decode(ChatMessage.self, """
        {"id":"m1","room_id":"r1","sender_id":"u2","content":"","message_type":"sticker",
         "future_field":{"nested":[1,true,null,"x"]},
         "parts":[{"position":0,"part_type":"sticker","extra":{"sticker":{"pack_id":"p","item_id":"i"}}}]}
        """)
        let raw = try XCTUnwrap(message.rawPayload)
        guard case .object(let object) = raw.json else { return XCTFail("原始 JSON 应为对象") }
        XCTAssertEqual(object["message_type"], .string("sticker"))
        XCTAssertEqual(object["future_field"], .object(["nested": .array([.number(1), .bool(true), .null, .string("x")])]))
        guard case .array(let parts) = object["parts"], case .object(let part) = parts.first else {
            return XCTFail("parts 应原样保留")
        }
        XCTAssertEqual(part["extra"], .object(["sticker": .object(["pack_id": .string("p"), "item_id": .string("i")])]))

        // 文本往返后可被重新解码为同一条消息。
        let restored = try XCTUnwrap(ChatMessageRawPayload(jsonString: try XCTUnwrap(raw.jsonString)))
        let redecoded = try XCTUnwrap(ChatMessage.redecoded(from: restored))
        XCTAssertEqual(redecoded.id, "m1")
        XCTAssertEqual(redecoded.messageType, .unknown("sticker"))
        XCTAssertEqual(redecoded.parts.first?.partType, .unknown("sticker"))
    }

    func testRawPayloadDoesNotAffectEquality() throws {
        let decoded = try decode(ChatMessage.self, #"{"id":"m1","room_id":"r1","sender_id":"u2","sender_username":"u2","content":"x","created_at":"2026-11-19T10:00:00Z"}"#)
        let built = ChatMessage(
            id: "m1", roomID: "r1", senderID: "u2", senderName: "u2", content: "x",
            status: nil, timestamp: try XCTUnwrap(ISO8601DateFormatter().date(from: "2026-11-19T10:00:00Z"))
        )
        XCTAssertNotNil(decoded.rawPayload)
        XCTAssertNil(built.rawPayload)
        XCTAssertEqual(decoded, built)
    }

    // MARK: - WebSocket

    func testWebSocketUnknownEventDecodesWithoutError() throws {
        let event = try decode(WebSocketServerEvent.self, #"{"type":"story_posted","story_id":"s1","extra":{"a":1}}"#)
        XCTAssertEqual(event.type, "story_posted")
        XCTAssertNil(event.deduplicationKey)
        XCTAssertThrowsError(try ChatMessage(webSocketEvent: event))
    }

    func testWebSocketMessageWithUnknownTypeKeepsRawPayload() throws {
        let event = try decode(WebSocketServerEvent.self, """
        {"type":"message","id":"m1","room_id":"r1","sender_id":"u1","content":"","message_type":"sticker",
         "parts":[{"part_type":"sticker"}]}
        """)
        let message = try ChatMessage(webSocketEvent: event, currentUserID: "u1")
        XCTAssertEqual(message.messageType, .unknown("sticker"))
        XCTAssertEqual(message.status, .sent)
        XCTAssertEqual(message.parts.first?.position, 0)
        XCTAssertNotNil(message.rawPayload)
    }

    func testUnknownProtobufEventIsIgnored() throws {
        // 字段号 1999（未知 oneof），长度 0：新版本服务端事件，旧客户端忽略该帧。
        let frame = Data([0xFA, 0x7C, 0x00])
        XCTAssertNil(try WebSocketProtobufEventDecoder.jsonData(fromServerEvent: frame))
    }

    // MARK: - helpers

    private func makeClient(json: String) -> ChatAPIClient {
        ChatAPIClient(apiClient: APIClient(
            environment: .simulatorDevelopment(),
            transport: StaticJSONTransport(data: Data(json.utf8)),
            requestLog: nil
        ))
    }
}

private struct StaticJSONTransport: HTTPTransport {
    let data: Data

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        (data, HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: "HTTP/1.1", headerFields: [:])!)
    }
}
