import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

final class WebSocketClientTests: XCTestCase {
    func testConnectUsesProtobufHandshakeByDefaultAndSendsJSONAuthCommand() async throws {
        let transport = MockWebSocketTransport()
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: .simulatorDevelopment(),
                accessToken: "access-token"
            ),
            transportFactory: { transport }
        )

        try await client.connect()

        let connectedURL = await transport.recordedConnectedURL()
        let sentPayloads = try await decodedPayloads(from: transport)

        XCTAssertEqual(connectedURL?.absoluteString, "ws://127.0.0.1:8010/ws?format=proto2")
        XCTAssertEqual(sentPayloads.count, 1)
        XCTAssertEqual(sentPayloads[0]["type"] as? String, "auth")
        XCTAssertEqual(sentPayloads[0]["token"] as? String, "access-token")
        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .connected)

        await client.disconnect()
    }

    func testAuthenticatedFrameRestoresDesiredRoomSubscriptions() async throws {
        let transport = MockWebSocketTransport()
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: .simulatorDevelopment(),
                accessToken: "access-token"
            ),
            transportFactory: { transport }
        )
        let roomID = "11111111-1111-1111-1111-111111111111"

        try await client.connect()
        await client.ensureRoomsSubscribed([roomID])
        try await client.processFrameForTests(#"{"type":"authed","user_id":"u1","conn_id":"conn-1"}"#)

        let sentPayloads = try await decodedPayloads(from: transport)
        // 鉴权成功后先补发前后台状态，再恢复房间订阅。
        XCTAssertEqual(sentPayloads.map { $0["type"] as? String }, ["auth", "presence", "join"])
        XCTAssertEqual(sentPayloads[1]["state"] as? String, "foreground")
        XCTAssertEqual(sentPayloads[2]["room_id"] as? String, roomID)

        var snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .authenticated)
        XCTAssertEqual(snapshot.connectionID, "conn-1")
        XCTAssertEqual(snapshot.desiredRooms, [roomID])
        XCTAssertEqual(snapshot.pendingRooms, [roomID])
        XCTAssertTrue(snapshot.subscribedRooms.isEmpty)

        try await client.processFrameForTests(#"{"type":"joined","room_id":"\#(roomID)"}"#)
        snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.subscribedRooms, [roomID])
        XCTAssertTrue(snapshot.pendingRooms.isEmpty)

        await client.disconnect()
    }

    func testPruneMissingRoomSendsLeaveAndClearsLocalRoomState() async throws {
        let transport = MockWebSocketTransport()
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: .simulatorDevelopment(),
                accessToken: "access-token"
            ),
            transportFactory: { transport }
        )
        let keptRoomID = "11111111-1111-1111-1111-111111111111"
        let removedRoomID = "22222222-2222-2222-2222-222222222222"

        try await client.connect()
        await client.ensureRoomsSubscribed([keptRoomID, removedRoomID])
        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-1"}"#)
        try await client.processFrameForTests(#"{"type":"joined","room_id":"\#(keptRoomID)"}"#)
        try await client.processFrameForTests(#"{"type":"joined","room_id":"\#(removedRoomID)"}"#)

        await client.ensureRoomsSubscribed([keptRoomID], pruneMissing: true)

        let sentPayloads = try await decodedPayloads(from: transport)
        XCTAssertEqual(sentPayloads.last?["type"] as? String, "leave")
        XCTAssertEqual(sentPayloads.last?["room_id"] as? String, removedRoomID)

        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.desiredRooms, [keptRoomID])
        XCTAssertEqual(snapshot.subscribedRooms, [keptRoomID])
        XCTAssertFalse(snapshot.pendingRooms.contains(removedRoomID))

        await client.disconnect()
    }

    func testTypingCommandOnlySendsForSubscribedRooms() async throws {
        let transport = MockWebSocketTransport()
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: .simulatorDevelopment(),
                accessToken: "access-token"
            ),
            transportFactory: { transport }
        )
        let roomID = "11111111-1111-1111-1111-111111111111"

        try await client.connect()
        await client.setTyping(roomID: roomID, isTyping: true)
        let payloadCountBeforeSubscribe = try await decodedPayloads(from: transport).count
        XCTAssertEqual(payloadCountBeforeSubscribe, 1)

        await client.ensureRoomsSubscribed([roomID])
        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-1"}"#)
        try await client.processFrameForTests(#"{"type":"joined","room_id":"\#(roomID)"}"#)
        await client.setTyping(roomID: roomID, isTyping: true)

        let sentPayloads = try await decodedPayloads(from: transport)
        let typingPayload = try XCTUnwrap(sentPayloads.last)
        XCTAssertEqual(typingPayload["type"] as? String, "typing")
        XCTAssertEqual(typingPayload["room_id"] as? String, roomID)
        XCTAssertEqual(typingPayload["is_typing"] as? Bool, true)

        await client.disconnect()
    }

    func testReconnectReauthenticatesAndRestoresDesiredSubscriptions() async throws {
        let firstTransport = MockWebSocketTransport()
        let secondTransport = MockWebSocketTransport()
        let factory = MockTransportFactory([firstTransport, secondTransport])
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: .simulatorDevelopment(),
                accessToken: "access-token"
            ),
            transportFactory: { factory.next() },
            reconnectDelayProvider: { _ in 0 }
        )
        let roomID = "11111111-1111-1111-1111-111111111111"

        try await client.connect()
        await client.ensureRoomsSubscribed([roomID])
        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-1"}"#)
        await firstTransport.failReceive(.network("closed"))

        try await waitUntil {
            await secondTransport.recordedSentTexts().count == 1
        }
        let secondAuthPayloads = try await decodedPayloads(from: secondTransport)
        XCTAssertEqual(secondAuthPayloads.first?["type"] as? String, "auth")

        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-2"}"#)

        try await waitUntil {
            try await decodedPayloads(from: secondTransport)
                .contains { $0["type"] as? String == "join" }
        }
        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .authenticated)
        XCTAssertEqual(snapshot.connectionID, "conn-2")
        XCTAssertEqual(snapshot.desiredRooms, [roomID])
        XCTAssertEqual(snapshot.pendingRooms, [roomID])

        await client.disconnect()
    }

    func testConnectUsesJSONHandshakeWhenConfigured() async throws {
        let transport = MockWebSocketTransport()
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: .simulatorDevelopment(),
                accessToken: "access-token",
                format: WebSocketConfiguration.jsonFormat
            ),
            transportFactory: { transport }
        )

        try await client.connect()

        let connectedURL = await transport.recordedConnectedURL()
        XCTAssertEqual(connectedURL?.absoluteString, "ws://127.0.0.1:8010/ws?format=json")
        await client.disconnect()
    }

    func testBinaryProtobufFramesFlowThroughReceiveLoopLikeText() async throws {
        let transport = MockWebSocketTransport()
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: .simulatorDevelopment(),
                accessToken: "access-token"
            ),
            transportFactory: { transport }
        )
        let roomID = "01920000-0000-7000-8000-000000000002"
        let events = await client.events()
        var iterator = events.makeAsyncIterator()

        try await client.connect()
        await client.ensureRoomsSubscribed([roomID])

        // ServerEvent{authed{user_id:"u1", conn_id:"conn-1"}}
        let authed = protobufEvent(field: 1, payload: protobufString(1, "u1") + protobufString(2, "conn-1"))
        await transport.deliver(.binary(authed))
        let authedEvent = await iterator.next()
        XCTAssertEqual(authedEvent?.type, "authed")
        try await waitUntil {
            try await decodedPayloads(from: transport).contains { $0["type"] as? String == "join" }
        }

        // ServerEvent{joined{room_id}}
        await transport.deliver(.binary(protobufEvent(field: 2, payload: protobufString(1, roomID))))
        let joinedEvent = await iterator.next()
        XCTAssertEqual(joinedEvent?.stringValue(for: "room_id"), roomID)

        // proto 连接上的文本帧照常处理。
        await transport.deliver(.text(#"{"type":"pong"}"#))
        let pongEvent = await iterator.next()
        XCTAssertEqual(pongEvent?.type, "pong")

        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .authenticated)
        XCTAssertEqual(snapshot.connectionID, "conn-1")
        XCTAssertEqual(snapshot.subscribedRooms, [roomID])

        await client.disconnect()
    }

    func testBinaryMessageFrameDecodesIntoChatMessage() async throws {
        let transport = MockWebSocketTransport()
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: .simulatorDevelopment(),
                accessToken: "access-token"
            ),
            transportFactory: { transport }
        )
        let events = await client.events()
        var iterator = events.makeAsyncIterator()
        try await client.connect()

        let message = protobufString(1, "m1") + protobufString(2, "m1") + protobufString(3, "r1")
            + protobufString(4, "u1") + protobufString(6, "Alice") + protobufString(8, "hello")
            + protobufString(9, "text") + protobufString(10, "2026-07-03T12:00:00+00:00")
        await transport.deliver(.binary(protobufEvent(field: 4, payload: message)))

        let received = await iterator.next()
        let event = try XCTUnwrap(received)
        XCTAssertEqual(event.type, "message")
        XCTAssertEqual(event["sender_username"], .null)
        XCTAssertEqual(event["parts"], .array([]))
        let chatMessage = try ChatMessage(webSocketEvent: event, currentUserID: "u1")
        XCTAssertEqual(chatMessage.id, "m1")
        XCTAssertEqual(chatMessage.roomID, "r1")
        XCTAssertEqual(chatMessage.senderName, "Alice")
        XCTAssertEqual(chatMessage.content, "hello")

        await client.disconnect()
    }

    func testBinaryMessageV2FrameDecodesIntoChatMessage() async throws {
        let transport = MockWebSocketTransport()
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: .simulatorDevelopment(),
                accessToken: "access-token"
            ),
            transportFactory: { transport }
        )
        let events = await client.events()
        var iterator = events.makeAsyncIterator()
        try await client.connect()

        // ServerEvent{message_v2{id, room_id, sender_id, sender_nickname, content, message_type, timestamp_us, parts_from_content}}
        let uuid: (UInt8) -> Data = { last in Data([0x01, 0x92] + [UInt8](repeating: 0, count: 13) + [last]) }
        let message = protobufLengthDelimited(1, uuid(0x01)) + protobufLengthDelimited(2, uuid(0x02))
            + protobufLengthDelimited(3, uuid(0x03)) + protobufString(5, "Alice") + protobufString(7, "hello")
            + protobufString(8, "text")
            + protobufVarint(9 << 3) + protobufVarint(1_783_080_000_120_000)
            + protobufVarint(15 << 3) + protobufVarint(1)
        await transport.deliver(.binary(protobufEvent(field: 27, payload: message)))

        let received = await iterator.next()
        let event = try XCTUnwrap(received)
        XCTAssertEqual(event.type, "message")
        XCTAssertEqual(event.stringValue(for: "id"), "01920000-0000-0000-0000-000000000001")
        XCTAssertEqual(event.stringValue(for: "message_id"), "01920000-0000-0000-0000-000000000001")
        XCTAssertEqual(event.stringValue(for: "timestamp"), "2026-07-03T12:00:00.120+00:00")
        XCTAssertNil(event["parts_from_content"])
        let chatMessage = try ChatMessage(webSocketEvent: event, currentUserID: "01920000-0000-0000-0000-000000000003")
        XCTAssertEqual(chatMessage.id, "01920000-0000-0000-0000-000000000001")
        XCTAssertEqual(chatMessage.roomID, "01920000-0000-0000-0000-000000000002")
        XCTAssertEqual(chatMessage.senderName, "Alice")
        XCTAssertEqual(chatMessage.content, "hello")
        XCTAssertEqual(chatMessage.status, .sent)
        XCTAssertEqual(chatMessage.parts.count, 1)
        XCTAssertEqual(chatMessage.parts.first?.text, "hello")
        let format = await client.activeFormat
        XCTAssertEqual(format, "proto2")

        await client.disconnect()
    }

    /// 尚未支持 `proto2` 的旧服务端会把 `format=proto2` 当作 json，只下发文本帧：
    /// 客户端在默认 proto2 连接上照常按文本 JSON 处理，不计入二进制解码失败、不降级重连。
    func testProto2HandshakeAgainstOldServerSendingTextFramesStillWorks() async throws {
        let transport = MockWebSocketTransport()
        let factory = MockTransportFactory([transport])
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: .simulatorDevelopment(),
                accessToken: "access-token"
            ),
            transportFactory: { factory.next() }
        )
        let roomID = "01920000-0000-7000-8000-000000000002"
        let events = await client.events()
        var iterator = events.makeAsyncIterator()

        try await client.connect()
        await client.ensureRoomsSubscribed([roomID])
        let connectedURL = await transport.recordedConnectedURL()
        XCTAssertEqual(connectedURL?.absoluteString, "ws://127.0.0.1:8010/ws?format=proto2")

        await transport.deliver(.text(#"{"type":"authed","user_id":"u1","conn_id":"conn-1"}"#))
        let authed = await iterator.next()
        XCTAssertEqual(authed?.type, "authed")
        try await waitUntil {
            try await decodedPayloads(from: transport).contains { $0["type"] as? String == "join" }
        }
        await transport.deliver(.text(#"{"type":"joined","room_id":"\#(roomID)"}"#))
        let joined = await iterator.next()
        XCTAssertEqual(joined?.stringValue(for: "room_id"), roomID)

        for index in 1...4 {
            let messageJSON = #"{"type":"message","id":"m\#(index)","message_id":"m\#(index)","room_id":"\#(roomID)","sender_id":"u2","sender_username":null,"sender_nickname":"Bob","sender_avatar_url":null,"content":"hi","message_type":"text","timestamp":"2026-11-15T08:30:01.123456+00:00","quoted_message":null,"forward_message":null,"parts":[],"encrypted_content":null,"encryption_metadata":null}"#
            await transport.deliver(.text(messageJSON))
            let received = await iterator.next()
            let event = try XCTUnwrap(received)
            XCTAssertEqual(event.type, "message")
            XCTAssertEqual(try ChatMessage(webSocketEvent: event).id, "m\(index)")
        }

        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .authenticated)
        XCTAssertEqual(snapshot.connectionID, "conn-1")
        XCTAssertEqual(factory.createdCount(), 1)
        let format = await client.activeFormat
        XCTAssertEqual(format, "proto2")

        await client.disconnect()
    }

    func testUndecodableBinaryFrameIsDroppedWithoutDisconnecting() async throws {
        let transport = MockWebSocketTransport()
        let factory = MockTransportFactory([transport])
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: .simulatorDevelopment(),
                accessToken: "access-token"
            ),
            transportFactory: { factory.next() }
        )
        let events = await client.events()
        var iterator = events.makeAsyncIterator()
        try await client.connect()

        // 截断帧：声明 10 字节 payload 只给 1 字节。
        await transport.deliver(.binary(Data([0x22, 0x0A, 0x01])))
        // 未知 oneof 字段（999）：忽略。
        await transport.deliver(.binary(protobufEvent(field: 999, payload: protobufString(1, "x"))))
        await transport.deliver(.binary(protobufEvent(field: 9, payload: Data())))

        let pong = await iterator.next()
        XCTAssertEqual(pong?.type, "pong")
        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .connected)
        XCTAssertEqual(factory.createdCount(), 1)
        let format = await client.activeFormat
        XCTAssertEqual(format, "proto2")

        await client.disconnect()
    }

    func testThreeConsecutiveBinaryDecodeFailuresFallBackToJSONAndReconnect() async throws {
        let firstTransport = MockWebSocketTransport()
        let secondTransport = MockWebSocketTransport()
        let factory = MockTransportFactory([firstTransport, secondTransport])
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: .simulatorDevelopment(),
                accessToken: "access-token"
            ),
            transportFactory: { factory.next() },
            reconnectDelayProvider: { _ in 0 }
        )
        let roomID = "11111111-1111-1111-1111-111111111111"

        try await client.connect()
        await client.ensureRoomsSubscribed([roomID])
        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-1"}"#)

        let garbage = Data([0x22, 0xFF])
        await firstTransport.deliver(.binary(garbage))
        await firstTransport.deliver(.binary(garbage))
        // 中间一帧成功会重置计数。
        await firstTransport.deliver(.binary(protobufEvent(field: 9, payload: Data())))
        await firstTransport.deliver(.binary(garbage))
        await firstTransport.deliver(.binary(garbage))
        try await Task.sleep(nanoseconds: 100_000_000)
        XCTAssertEqual(factory.createdCount(), 1)

        await firstTransport.deliver(.binary(garbage))
        try await waitUntil {
            await secondTransport.recordedSentTexts().count == 1
        }

        let secondURL = await secondTransport.recordedConnectedURL()
        XCTAssertEqual(secondURL?.absoluteString, "ws://127.0.0.1:8010/ws?format=json")
        let secondPayloads = try await decodedPayloads(from: secondTransport)
        XCTAssertEqual(secondPayloads.first?["type"] as? String, "auth")
        let format = await client.activeFormat
        XCTAssertEqual(format, "json")

        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-2"}"#)
        try await waitUntil {
            try await decodedPayloads(from: secondTransport).contains { $0["type"] as? String == "join" }
        }
        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .authenticated)
        XCTAssertEqual(snapshot.connectionID, "conn-2")
        XCTAssertEqual(snapshot.desiredRooms, [roomID])
        XCTAssertEqual(snapshot.reconnectAttempts, 0)

        await client.disconnect()
    }

    func testEventDeduplicatorDropsRepeatedMessageEvents() {
        var deduplicator = WebSocketEventDeduplicator(capacity: 2)
        let firstMessage = WebSocketServerEvent(
            type: "message",
            fields: ["message_id": .string("m1")]
        )
        let duplicateMessage = WebSocketServerEvent(
            type: "message",
            fields: ["message_id": .string("m1")]
        )
        let secondMessage = WebSocketServerEvent(
            type: "message",
            fields: ["message_id": .string("m2")]
        )
        let thirdMessage = WebSocketServerEvent(
            type: "message",
            fields: ["message_id": .string("m3")]
        )

        XCTAssertTrue(deduplicator.shouldAccept(firstMessage))
        XCTAssertFalse(deduplicator.shouldAccept(duplicateMessage))
        XCTAssertTrue(deduplicator.shouldAccept(secondMessage))
        XCTAssertTrue(deduplicator.shouldAccept(thirdMessage))
        XCTAssertTrue(deduplicator.shouldAccept(firstMessage))
    }

    func testChatMessageDecodesFromWebSocketMessageEvent() throws {
        let event = WebSocketServerEvent(
            type: "message",
            fields: [
                "message_id": .string("m1"),
                "room_id": .string("r1"),
                "sender_id": .string("u1"),
                "sender_username": .string("alice"),
                "sender_nickname": .string("Alice"),
                "content": .string("hello"),
                "message_type": .string("text"),
                "timestamp": .string("2026-07-03T12:00:00Z"),
                "quoted_message": .object([
                    "message_id": .string("q1"),
                    "room_id": .string("r1"),
                    "sender_id": .string("u2"),
                    "sender_username": .string("bob"),
                    "content": .string("quoted"),
                ]),
            ]
        )

        let message = try ChatMessage(webSocketEvent: event, currentUserID: "u1")

        XCTAssertEqual(message.id, "m1")
        XCTAssertEqual(message.roomID, "r1")
        XCTAssertEqual(message.senderName, "Alice")
        XCTAssertEqual(message.content, "hello")
        XCTAssertEqual(message.status, .sent)
        XCTAssertEqual(message.quotedMessage?.id, "q1")
        XCTAssertEqual(message.quotedMessage?.content, "quoted")
    }
}

extension WebSocketClientTests {
    func testPresenceStateBeforeAuthIsSentOnceAuthedAndChangesAreSentImmediately() async throws {
        let transport = MockWebSocketTransport()
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(environment: .simulatorDevelopment(), accessToken: "access-token"),
            transportFactory: { transport }
        )

        try await client.connect()
        // 未鉴权：只记录状态，不发送。
        await client.setPresenceState(.background)
        var payloads = try await decodedPayloads(from: transport)
        XCTAssertEqual(payloads.map { $0["type"] as? String }, ["auth"])

        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-1"}"#)
        payloads = try await decodedPayloads(from: transport)
        XCTAssertEqual(payloads.map { $0["type"] as? String }, ["auth", "presence"])
        XCTAssertEqual(payloads[1]["state"] as? String, "background")

        await client.setPresenceState(.foreground)
        await client.setPresenceState(.foreground) // 相同状态不重复发送
        await client.setPresenceState(.background)
        payloads = try await decodedPayloads(from: transport)
        XCTAssertEqual(payloads.dropFirst().map { $0["state"] as? String }, ["background", "foreground", "background"])
        XCTAssertEqual(Set(payloads.dropFirst().compactMap { $0["type"] as? String }), ["presence"])

        await client.disconnect()
    }

    func testPresenceRejectedByOldServerIsIgnoredWithoutErrorStateOrDispatch() async throws {
        let transport = MockWebSocketTransport()
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(environment: .simulatorDevelopment(), accessToken: "access-token"),
            transportFactory: { transport }
        )
        let events = await client.events()
        var iterator = events.makeAsyncIterator()

        try await client.connect()
        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-1"}"#)
        let next_authed = await iterator.next()
        XCTAssertEqual(next_authed?.type, "authed")

        try await client.processFrameForTests(
            #"{"type":"error","message":"Parse error: unknown variant `presence`, expected one of `auth`, `join`"}"#
        )
        var snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .authenticated)
        XCTAssertEqual(snapshot.lastError, "")

        // presence 的 error 不分发给上层：下一条收到的是 pong。
        try await client.processFrameForTests(#"{"type":"pong"}"#)
        let next_pong = await iterator.next()
        XCTAssertEqual(next_pong?.type, "pong")

        // 本连接内不再上报，避免旧服务端反复回错。
        await client.setPresenceState(.background)
        let payloads = try await decodedPayloads(from: transport)
        XCTAssertEqual(payloads.map { $0["type"] as? String }, ["auth", "presence"])
        let state = await client.currentPresenceState()
        XCTAssertEqual(state, .background)

        // 其它 error 仍按原逻辑处理。
        try await client.processFrameForTests(#"{"type":"error","message":"room not found"}"#)
        snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .error)
        let next_error = await iterator.next()
        XCTAssertEqual(next_error?.type, "error")

        await client.disconnect()
    }

    func testPresenceRejectionResetsOnReconnect() async throws {
        let firstTransport = MockWebSocketTransport()
        let secondTransport = MockWebSocketTransport()
        let factory = MockTransportFactory([firstTransport, secondTransport])
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(environment: .simulatorDevelopment(), accessToken: "access-token"),
            transportFactory: { factory.next() },
            reconnectDelayProvider: { _ in 0 }
        )

        try await client.connect()
        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-1"}"#)
        try await client.processFrameForTests(#"{"type":"error","message":"unknown variant `presence`"}"#)
        await firstTransport.failReceive(.network("closed"))
        try await waitUntil { await secondTransport.recordedSentTexts().count == 1 }

        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-2"}"#)
        let payloads = try await decodedPayloads(from: secondTransport)
        XCTAssertEqual(payloads.map { $0["type"] as? String }, ["auth", "presence"])

        await client.disconnect()
    }
}

private actor MockWebSocketTransport: WebSocketTransport {
    private var connectedURL: URL?
    private var sentTexts: [String] = []
    private var continuations: [CheckedContinuation<WebSocketFrame, Error>] = []
    private var queuedReceives: [Result<WebSocketFrame, Error>] = []

    func connect(url: URL) async throws {
        connectedURL = url
    }

    func sendText(_ text: String) async throws {
        sentTexts.append(text)
    }

    func receiveText() async throws -> String {
        guard case .text(let text) = try await receiveFrame() else {
            throw RedCodeError.network("binary frame")
        }
        return text
    }

    func receiveFrame() async throws -> WebSocketFrame {
        if !queuedReceives.isEmpty {
            return try queuedReceives.removeFirst().get()
        }
        return try await withCheckedThrowingContinuation { continuation in
            continuations.append(continuation)
        }
    }

    func deliver(_ frame: WebSocketFrame) {
        if continuations.isEmpty {
            queuedReceives.append(.success(frame))
        } else {
            continuations.removeFirst().resume(returning: frame)
        }
    }

    func failReceive(_ error: RedCodeError) {
        if let continuation = continuations.popLast() {
            continuation.resume(throwing: error)
        } else {
            queuedReceives.append(.failure(error))
        }
    }

    func close() async {
        for continuation in continuations {
            continuation.resume(throwing: CancellationError())
        }
        continuations.removeAll()
    }

    func recordedConnectedURL() -> URL? {
        connectedURL
    }

    func recordedSentTexts() -> [String] {
        sentTexts
    }
}

private final class MockTransportFactory: @unchecked Sendable {
    private let lock = NSLock()
    private var transports: [MockWebSocketTransport]
    private var index = 0

    init(_ transports: [MockWebSocketTransport]) {
        self.transports = transports
    }

    func next() -> any WebSocketTransport {
        lock.lock()
        defer { lock.unlock() }
        let transport = transports[min(index, transports.count - 1)]
        index += 1
        return transport
    }

    func createdCount() -> Int {
        lock.lock()
        defer { lock.unlock() }
        return index
    }
}

private func protobufVarint(_ value: UInt64) -> Data {
    var value = value
    var bytes: [UInt8] = []
    repeat {
        var byte = UInt8(value & 0x7F)
        value >>= 7
        if value != 0 {
            byte |= 0x80
        }
        bytes.append(byte)
    } while value != 0
    return Data(bytes)
}

private func protobufLengthDelimited(_ field: Int, _ payload: Data) -> Data {
    protobufVarint(UInt64(field) << 3 | 2) + protobufVarint(UInt64(payload.count)) + payload
}

private func protobufString(_ field: Int, _ value: String) -> Data {
    protobufLengthDelimited(field, Data(value.utf8))
}

/// 构造 `ServerEvent{<oneof field>: payload}`。
private func protobufEvent(field: Int, payload: Data) -> Data {
    protobufLengthDelimited(field, payload)
}

private func decodedPayloads(from transport: MockWebSocketTransport) async throws -> [[String: Any]] {
    let sentTexts = await transport.recordedSentTexts()
    return try sentTexts.map { text in
        let data = Data(text.utf8)
        let payload = try JSONSerialization.jsonObject(with: data) as? [String: Any]
        return try XCTUnwrap(payload)
    }
}

private func waitUntil(
    timeout: TimeInterval = 2,
    predicate: () async throws -> Bool
) async throws {
    let deadline = Date().addingTimeInterval(timeout)
    while Date() < deadline {
        if try await predicate() {
            return
        }
        try await Task.sleep(nanoseconds: 50_000_000)
    }
    XCTFail("Condition was not met before timeout")
}
