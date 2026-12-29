import Foundation
import XCTest
import RedCodeCore
@testable import RedCodeNetworking

/// 017 T019：`room_seq` / `latest_seq` 的解码（REST JSON、会话列表、WS JSON 与 protobuf v1 / v2）、`messages/sync` 接口与显示顺序。
final class RoomSeqNetworkingTests: XCTestCase {
    private func decodeMessage(_ json: String) throws -> ChatMessage {
        try JSONDecoder().decode(ChatMessage.self, from: Data(json.utf8))
    }

    // MARK: 消息 JSON

    func testMessageDecodesRoomSeqAndOldServersHaveNone() throws {
        let withSeq = try decodeMessage(#"{"id":"m1","room_id":"r1","sender_id":"u1","content":"x","created_at":"2026-12-01T10:00:00Z","room_seq":42}"#)
        XCTAssertEqual(withSeq.roomSeq, 42)
        let legacy = try decodeMessage(#"{"id":"m1","room_id":"r1","sender_id":"u1","content":"x","created_at":"2026-12-01T10:00:00Z"}"#)
        XCTAssertNil(legacy.roomSeq, "旧服务端不返回 room_seq：无序号，按旧逻辑处理")
        let zero = try decodeMessage(#"{"id":"m1","room_id":"r1","sender_id":"u1","content":"x","room_seq":0}"#)
        XCTAssertNil(zero.roomSeq, "0 表示无序号（protobuf 缺省值）")
        let wrongType = try decodeMessage(#"{"id":"m1","room_id":"r1","sender_id":"u1","content":"x","room_seq":{"a":1}}"#)
        XCTAssertNil(wrongType.roomSeq, "类型不对不让整条消息解析失败")
        let big = try decodeMessage(#"{"id":"m1","room_id":"r1","sender_id":"u1","content":"x","room_seq":9007199254740991}"#)
        XCTAssertEqual(big.roomSeq, 9_007_199_254_740_991)
        XCTAssertEqual(withSeq.rawPayload?.json != nil, true, "原始 JSON 里保留 room_seq，升级后重新解码仍有序号")
        let redecoded = try XCTUnwrap(ChatMessage.redecoded(from: try XCTUnwrap(withSeq.rawPayload)))
        XCTAssertEqual(redecoded.roomSeq, 42)
    }

    func testSummaryDecodesLatestSeq() throws {
        let decoder = JSONDecoder()
        let json = #"[{"room_id":"r1","room_type":"private","friend_nickname":"A","latest_seq":240},{"room_id":"r2","room_type":"group","room_name":"G"}]"#
        let chats = try decoder.decode(LossyDecodableArray<ChatSummary>.self, from: Data(json.utf8)).elements
        XCTAssertEqual(chats.first { $0.roomID == "r1" }?.latestSeq, 240)
        XCTAssertNil(chats.first { $0.roomID == "r2" }?.latestSeq)
        // updating(...) 等改写点保留 latest_seq。
        XCTAssertEqual(chats.first { $0.roomID == "r1" }?.updating(unreadCount: 3).latestSeq, 240)
    }

    // MARK: sync 接口

    func testSyncPageDecodesAndFallsBackWhenFieldsMissing() throws {
        let json = """
        {"messages":[{"id":"m1","room_id":"r1","sender_id":"u","content":"a","room_seq":101},{"bad":true}],
         "through_seq":180,"latest_seq":240,"has_more":true}
        """
        let page = try JSONDecoder().decode(ChatMessageSyncPage.self, from: Data(json.utf8))
        XCTAssertEqual(page.messages.map(\.id), ["m1"], "坏条目跳过")
        XCTAssertEqual(page.messages.first?.roomSeq, 101)
        XCTAssertEqual(page.throughSeq, 180)
        XCTAssertEqual(page.latestSeq, 240)
        XCTAssertTrue(page.hasMore)

        // latest_seq 小于 through_seq 时以 through_seq 为准；缺 has_more 时由两者推出。
        let loose = try JSONDecoder().decode(ChatMessageSyncPage.self, from: Data(#"{"messages":[],"through_seq":10,"latest_seq":3}"#.utf8))
        XCTAssertEqual(loose.latestSeq, 10)
        XCTAssertFalse(loose.hasMore)
        let more = try JSONDecoder().decode(ChatMessageSyncPage.self, from: Data(#"{"messages":[],"through_seq":10,"latest_seq":30}"#.utf8))
        XCTAssertTrue(more.hasMore)
        // 缺 through_seq：响应不合法（调用方视为不可用，回退旧逻辑）。
        XCTAssertThrowsError(try JSONDecoder().decode(ChatMessageSyncPage.self, from: Data(#"{"messages":[]}"#.utf8)))
    }

    func testSyncEndpointAndClientRequest() async throws {
        let endpoint = ChatAPIEndpoint.syncMessages(roomID: "room-1", afterSeq: 180, limit: 100)
        XCTAssertEqual(endpoint.method, .get)
        XCTAssertEqual(endpoint.path, "/rooms/room-1/messages/sync")
        XCTAssertEqual(endpoint.queryItems.map { "\($0.name)=\($0.value ?? "")" }, ["after_seq=180", "limit=100"])
        // after_seq 与旧游标互斥：旧接口不带 after_seq。
        let legacy = ChatAPIEndpoint.messages(roomID: "room-1", limit: 50, sinceID: "m1")
        XCTAssertFalse(legacy.queryItems.contains { $0.name == "after_seq" })
    }

    func testProtocolDefaultSyncBehavesLikeOldServer() async {
        struct Bare: ChatAPIService {
            func fetchChats(token: String) async throws -> [ChatSummary] { [] }
            func loadMessages(roomID: String, token: String, limit: Int, beforeID: String?, sinceID: String?) async throws -> [ChatMessage] { [] }
            func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, token: String) async throws -> ChatMessage { throw NetworkFailure(kind: .unknown, message: "") }
            func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {}
            func deleteChat(roomID: String, token: String) async throws {}
            func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage { throw NetworkFailure(kind: .unknown, message: "") }
            func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {}
            func addMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
            func removeMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
            func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] { [] }
        }
        do {
            _ = try await Bare().syncMessages(roomID: "r", afterSeq: 0, limit: 100, token: "t")
            XCTFail("默认实现应表现为旧服务端")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .notFound)
            XCTAssertNil(failure.serverCode, "404 且无业务错误码 = 接口不存在，客户端回退旧逻辑")
        } catch {
            XCTFail("\(error)")
        }
    }

    // MARK: WebSocket protobuf

    func testProtobufV1MessageCarriesRoomSeqField16() throws {
        // ServerEvent.message(4){ id(1)="a", room_id(3)="r", sender_id(4)="s", room_seq(16)=42 }
        var inner: [UInt8] = [0x0A, 0x01, 0x61, 0x1A, 0x01, 0x72, 0x22, 0x01, 0x73]
        inner += [0x80, 0x01, 0x2A]
        let frame = Data([0x22, UInt8(inner.count)] + inner)
        let object = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: frame))
        XCTAssertEqual((object["room_seq"] as? NSNumber)?.int64Value, 42)
        let data = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonData(fromServerEvent: frame))
        let event = try JSONDecoder().decode(WebSocketServerEvent.self, from: data)
        let message = try ChatMessage(webSocketEvent: event, currentUserID: "me")
        XCTAssertEqual(message.roomSeq, 42)
        XCTAssertEqual(message.roomID, "r")
    }

    func testProtobufMessageWithoutRoomSeqIsNullAndDecodesAsUnsequenced() throws {
        let inner: [UInt8] = [0x0A, 0x01, 0x61, 0x1A, 0x01, 0x72, 0x22, 0x01, 0x73]
        let frame = Data([0x22, UInt8(inner.count)] + inner)
        let object = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: frame))
        XCTAssertTrue(object["room_seq"] is NSNull, "0 / 缺省 = 无序号（旧服务端帧）")
        let data = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonData(fromServerEvent: frame))
        let event = try JSONDecoder().decode(WebSocketServerEvent.self, from: data)
        XCTAssertNil(try ChatMessage(webSocketEvent: event, currentUserID: "me").roomSeq)
    }

    func testProtobufV2MessageCarriesRoomSeqField16() throws {
        // ServerEvent.message_v2(27) = tag 0xDA 0x01；id / room_id / sender_id 为 16 字节 UUID。
        let uuid = [UInt8](repeating: 0x11, count: 16)
        var inner: [UInt8] = [0x0A, 0x10] + uuid + [0x12, 0x10] + uuid + [0x1A, 0x10] + uuid
        inner += [0x48, 0x00]              // timestamp(9) = 0
        inner += [0x80, 0x01, 0xD2, 0x09]  // room_seq(16) = 1234
        let frame = Data([0xDA, 0x01, UInt8(inner.count)] + inner)
        let object = try XCTUnwrap(try WebSocketProtobufEventDecoder.jsonObject(fromServerEvent: frame))
        XCTAssertEqual(object["type"] as? String, "message")
        XCTAssertEqual((object["room_seq"] as? NSNumber)?.int64Value, 1234)
        XCTAssertEqual(object["message_id"] as? String, object["id"] as? String)
    }

    // MARK: 显示顺序

    func testRoomOrderingUsesSeqAmongSequencedAndTimestampForOthers() {
        let base = Date(timeIntervalSince1970: 1_800_000_000)
        func msg(_ id: String, _ t: Double, seq: Int64? = nil) -> ChatMessage {
            ChatMessage(id: id, roomID: "r", senderID: "u", senderName: "u", content: id,
                        timestamp: base.addingTimeInterval(t), roomSeq: seq)
        }
        // 同一毫秒窗口内时间与序号相反：按序号；无序号的旧消息 / 待发消息仍按时间。
        let ordered = [
            msg("pending", 9), msg("b", 2.002, seq: 11), msg("old", 0), msg("a", 2.001, seq: 12), msg("c", 3, seq: 13),
        ].roomOrdered()
        XCTAssertEqual(ordered.map(\.id), ["old", "b", "a", "c", "pending"])
        // 全部无序号：与旧逻辑一致（时间，id 兜底）。
        XCTAssertEqual([msg("y", 2), msg("x", 1), msg("z", 1)].roomOrdered().map(\.id), ["x", "z", "y"])
        // 混排不依赖输入顺序，结果稳定（可传递）。
        let input = [msg("o1", 0), msg("n1", 5, seq: 2), msg("o2", 6), msg("n2", 4, seq: 3), msg("o3", 1)]
        XCTAssertEqual(input.roomOrdered().map(\.id), input.reversed().roomOrdered().map(\.id))
    }
}
