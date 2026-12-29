import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

@MainActor
final class ChatRealtimeControllerTests: XCTestCase {
    func testPollUpdateAndRejoinRefreshActivePoll() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let messages = GRDBMessageCacheStore(database: db)
        let list = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db))
        let pollAPI = RealtimePollAPI()
        let detail = ChatDetailController(api: RealtimeMockChatAPIService(), pollAPI: pollAPI, messageCacheStore: messages)
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        let socket = MockChatWebSocketService()
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: messages)
        await realtime.start(token: "t", currentUserID: "u1")
        await realtime.attachDetailController(detail, roomID: "r1")
        await socket.emit(WebSocketServerEvent(type: "poll_update", fields: ["room_id": .string("other"), "poll_id": .string("p")]))
        await socket.emit(WebSocketServerEvent(type: "poll_update", fields: ["room_id": .string("r1"), "poll_id": .string("p")]))
        try await waitUntil { await pollAPI.loads == 1 }
        XCTAssertNotNil(detail.polls?.polls["p"])
        await socket.emit(WebSocketServerEvent(type: "joined", fields: ["room_id": .string("r1")]))
        try await waitUntil { await pollAPI.loads == 2 }
        await realtime.stop()
    }

    func testTypingUpdateEventDrivesTrackerAndReconnectClearsIt() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let messages = GRDBMessageCacheStore(database: db)
        let list = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db))
        let socket = MockChatWebSocketService()
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: messages)
        await realtime.start(token: "t", currentUserID: "me")
        await socket.emit(WebSocketServerEvent(type: "typing_update", fields: [
            "room_id": .string("r1"), "user_id": .string("u2"), "is_typing": .bool(true), "expires_in_ms": .number(6000),
        ]))
        await socket.emit(WebSocketServerEvent(type: "typing_update", fields: [
            "room_id": .string("r1"), "user_id": .string("me"), "is_typing": .bool(true), "expires_in_ms": .number(6000),
        ]))
        try await waitUntil { realtime.typing.typingUserIDs(roomID: "r1") == ["u2"] }
        await socket.emit(WebSocketServerEvent(type: "typing_update", fields: [
            "room_id": .string("r1"), "user_id": .string("u2"), "is_typing": .bool(false), "expires_in_ms": .number(0),
        ]))
        try await waitUntil { realtime.typing.typingUserIDs(roomID: "r1").isEmpty }
        await socket.emit(WebSocketServerEvent(type: "typing_update", fields: [
            "room_id": .string("r1"), "user_id": .string("u3"), "is_typing": .bool(true), "expires_in_ms": .number(6000),
        ]))
        try await waitUntil { realtime.typing.typingUserIDs(roomID: "r1") == ["u3"] }
        // 重连（再次 authed）：输入状态不补拉，旧状态作废。
        await socket.emit(WebSocketServerEvent(type: "authed"))
        try await waitUntil { realtime.typing.typers.isEmpty }
        await realtime.stop()
    }

    func testTypingOutputForwardsToSocketOnlyWhenPrivacyAllows() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let messages = GRDBMessageCacheStore(database: db)
        let list = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db))
        let socket = MockChatWebSocketService()
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: messages)
        var allowed = true
        realtime.typingEnabledProvider = { allowed }
        await realtime.start(token: "t", currentUserID: "me")
        realtime.typingOutput.textChanged(roomID: "r1", text: "hi")
        realtime.typingOutput.stop(roomID: "r1")
        await realtime.typingOutput.drainForTests()
        var typing = await socket.recordedCalls().filter { if case .typing = $0 { true } else { false } }
        XCTAssertEqual(typing, [.typing(roomID: "r1", isTyping: true), .typing(roomID: "r1", isTyping: false)])
        allowed = false
        realtime.typingOutput.textChanged(roomID: "r1", text: "again")
        await realtime.typingOutput.drainForTests()
        typing = await socket.recordedCalls().filter { if case .typing = $0 { true } else { false } }
        XCTAssertEqual(typing.count, 2, "隐私开关关闭后不再上报")
        await realtime.stop()
    }

    func testEncryptedMessageEventResolvesBeforeUpdatingListAndCache() async throws {
        let container = try RedCodeDatabase.makeDatabase(inMemory: true)
        let chatCache = GRDBChatSummaryCacheStore(database: container)
        let messageCache = GRDBMessageCacheStore(database: container)
        let listController = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: chatCache)
        try listController.upsertChatSummary(
            ChatSummary(roomID: "r1", displayName: "Alice", roomType: .privateChat)
        )
        let resolved = ChatMessage(
            id: "m-encrypted",
            roomID: "r1",
            senderID: "u2",
            senderName: "Alice",
            content: "decrypted over ws",
            timestamp: Date(timeIntervalSince1970: 100)
        )
        let resolver = RealtimeIncomingResolverStub(result: resolved)
        let webSocket = MockChatWebSocketService()
        let realtimeController = ChatRealtimeController(
            webSocket: webSocket,
            listController: listController,
            messageCacheStore: messageCache,
            incomingResolver: resolver
        )

        await realtimeController.start(token: "access-token", currentUserID: "u1")
        await webSocket.emit(encryptedMessageEvent())

        try await waitUntil {
            listController.chats.first?.lastMessageID == "m-encrypted"
        }

        XCTAssertEqual(listController.chats.first?.lastMessagePreview, "decrypted over ws")
        XCTAssertEqual(try messageCache.loadMessages(roomID: "r1").first?.content, "decrypted over ws")
        XCTAssertEqual(resolver.sources, [.webSocket])
    }

    func testMessageEventUpdatesChatListAndMessageCache() async throws {
        let container = try RedCodeDatabase.makeDatabase(inMemory: true)
        let chatCache = GRDBChatSummaryCacheStore(database: container)
        let messageCache = GRDBMessageCacheStore(database: container)
        let listController = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: chatCache)
        try listController.upsertChatSummary(
            ChatSummary(roomID: "r1", displayName: "Alice", roomType: .privateChat)
        )
        let webSocket = MockChatWebSocketService()
        let realtimeController = ChatRealtimeController(
            webSocket: webSocket,
            listController: listController,
            messageCacheStore: messageCache
        )

        await realtimeController.start(token: "access-token", currentUserID: "u1")
        await webSocket.emit(messageEvent(messageID: "m1", senderID: "u2", content: "hello"))

        try await waitUntil {
            listController.chats.first?.lastMessageID == "m1"
        }

        let chat = try XCTUnwrap(listController.chats.first)
        XCTAssertEqual(chat.lastMessagePreview, "hello")
        XCTAssertEqual(chat.unreadCount, 1)
        XCTAssertEqual(try messageCache.loadMessages(roomID: "r1").map(\.id), ["m1"])
        let calls = await webSocket.recordedCalls()
        XCTAssertTrue(calls.contains(.connect(token: "access-token")))
        XCTAssertTrue(calls.contains(.ensureRooms(roomIDs: ["r1"], pruneMissing: true)))
    }

    func testActiveDetailReceivesMessageAndMarksIncomingRead() async throws {
        let container = try RedCodeDatabase.makeDatabase(inMemory: true)
        let chatCache = GRDBChatSummaryCacheStore(database: container)
        let messageCache = GRDBMessageCacheStore(database: container)
        let listController = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: chatCache)
        try listController.upsertChatSummary(
            ChatSummary(roomID: "r1", displayName: "Alice", roomType: .privateChat)
        )
        let detailAPI = RealtimeMockChatAPIService()
        let detailController = ChatDetailController(api: detailAPI, messageCacheStore: messageCache)
        try await detailController.enterRoom(roomID: "r1", token: "access-token", currentUserID: "u1")
        let webSocket = MockChatWebSocketService()
        let realtimeController = ChatRealtimeController(
            webSocket: webSocket,
            listController: listController,
            messageCacheStore: messageCache
        )

        await realtimeController.start(token: "access-token", currentUserID: "u1")
        await realtimeController.attachDetailController(detailController, roomID: "r1")
        await webSocket.emit(messageEvent(messageID: "m1", senderID: "u2", content: "hello"))

        try await waitUntil {
            detailController.messages.map(\.id) == ["m1"]
                && listController.chats.first?.unreadCount == 0
        }

        let calls = await detailAPI.recordedCalls()
        XCTAssertTrue(calls.contains(.markRead(roomID: "r1", messageID: "m1", token: "access-token")))
    }

    func testReadAndPinEventsUpdateActiveDetailAndCache() async throws {
        let container = try RedCodeDatabase.makeDatabase(inMemory: true)
        let chatCache = GRDBChatSummaryCacheStore(database: container)
        let messageCache = GRDBMessageCacheStore(database: container)
        try messageCache.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(
                id: "m1",
                roomID: "r1",
                senderID: "u1",
                senderName: "Me",
                content: "mine",
                timestamp: Date(timeIntervalSince1970: 100)
            ),
            RedCodeMessageDraft(
                id: "m2",
                roomID: "r1",
                senderID: "u2",
                senderName: "Alice",
                content: "theirs",
                timestamp: Date(timeIntervalSince1970: 200)
            ),
        ])
        let listController = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: chatCache)
        try listController.upsertChatSummary(
            ChatSummary(roomID: "r1", displayName: "Alice", roomType: .privateChat)
        )
        let detailController = ChatDetailController(
            api: RealtimeMockChatAPIService(),
            messageCacheStore: messageCache
        )
        try await detailController.enterRoom(roomID: "r1", token: "access-token", currentUserID: "u1")
        let webSocket = MockChatWebSocketService()
        let realtimeController = ChatRealtimeController(
            webSocket: webSocket,
            listController: listController,
            messageCacheStore: messageCache
        )

        await realtimeController.start(token: "access-token", currentUserID: "u1")
        await realtimeController.attachDetailController(detailController, roomID: "r1")
        await webSocket.emit(WebSocketServerEvent(
            type: "message_read",
            fields: [
                "room_id": .string("r1"),
                "message_id": .string("m1"),
                "reader_id": .string("u2"),
            ]
        ))
        await webSocket.emit(WebSocketServerEvent(
            type: "pin_update",
            fields: [
                "room_id": .string("r1"),
                "message_id": .string("m2"),
                "is_pinned": .bool(true),
                "pinned_by": .string("u2"),
                "pinned_at": .string("2026-07-03T12:00:00Z"),
            ]
        ))

        try await waitUntil {
            detailController.messages.first(where: { $0.id == "m1" })?.status == .read
                && detailController.messages.first(where: { $0.id == "m2" })?.isPinned == true
        }

        let cached = try messageCache.loadMessages(roomID: "r1")
        XCTAssertEqual(cached.first(where: { $0.id == "m1" })?.status, "read")
        XCTAssertEqual(cached.first(where: { $0.id == "m2" })?.isPinned, true)
    }

    func testRealtimeReadEventPrefersReadUntilAtForActiveDetailAndCache() async throws {
        let container = try RedCodeDatabase.makeDatabase(inMemory: true)
        let messageCache = GRDBMessageCacheStore(database: container)
        let listController = ChatListController(
            api: RealtimeMockChatAPIService(),
            cacheStore: GRDBChatSummaryCacheStore(database: container)
        )
        func readMessage(_ id: String, at seconds: TimeInterval) -> ChatMessage {
            ChatMessage(id: id, roomID: "r1", senderID: "u1", senderName: "Me", content: id, timestamp: Date(timeIntervalSince1970: seconds))
        }
        let api = MockChatDetailAPIService(messages: [
            readMessage("a", at: 100),
            readMessage("b", at: 200),
        ])
        let detail = ChatDetailController(api: api, messageCacheStore: messageCache)
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        let socket = MockChatWebSocketService()
        let realtime = ChatRealtimeController(
            webSocket: socket,
            listController: listController,
            messageCacheStore: messageCache
        )
        await realtime.start(token: "t", currentUserID: "u1")
        await realtime.attachDetailController(detail, roomID: "r1")

        // 点名的消息本机没有，水位只覆盖 A。
        await socket.emit(WebSocketServerEvent(
            type: "message_read",
            fields: [
                "room_id": .string("r1"),
                "message_id": .string("elsewhere"),
                "reader_id": .string("u2"),
                "read_until_at": .string("1970-01-01T00:02:30Z"),
            ]
        ))

        try await waitUntil { detail.messages.first { $0.id == "a" }?.status == .read }
        XCTAssertEqual(detail.messages.first { $0.id == "b" }?.status, .sent)
        let cached = try messageCache.loadMessages(roomID: "r1")
        XCTAssertEqual(cached.first { $0.id == "a" }?.status, "read")
        XCTAssertEqual(cached.first { $0.id == "b" }?.status, "sent")
        await realtime.stop()
    }

    func testPinUpdateRefreshesActiveDetailPinnedList() async throws {
        let container = try RedCodeDatabase.makeDatabase(inMemory: true)
        let messageCache = GRDBMessageCacheStore(database: container)
        let listController = ChatListController(
            api: RealtimeMockChatAPIService(),
            cacheStore: GRDBChatSummaryCacheStore(database: container)
        )
        let unloadedPinned = ChatMessage(
            id: "m-old",
            roomID: "r1",
            senderID: "u2",
            senderName: "Alice",
            content: "mensaje antiguo fijado",
            timestamp: Date(timeIntervalSince1970: 1),
            isPinned: true
        )
        let detailAPI = RealtimeMockChatAPIService(pinnedMessages: [unloadedPinned])
        let detailController = ChatDetailController(api: detailAPI, messageCacheStore: messageCache)
        try await detailController.enterRoom(roomID: "r1", token: "access-token", currentUserID: "u1")
        let webSocket = MockChatWebSocketService()
        let realtimeController = ChatRealtimeController(
            webSocket: webSocket,
            listController: listController,
            messageCacheStore: messageCache
        )

        await realtimeController.start(token: "access-token", currentUserID: "u1")
        await realtimeController.attachDetailController(detailController, roomID: "r1")
        let before = await detailAPI.recordedCalls().filter { $0 == .fetchPinned(roomID: "r1", token: "access-token") }.count
        await webSocket.emit(WebSocketServerEvent(
            type: "pin_update",
            fields: [
                "room_id": .string("r1"),
                "message_id": .string("m-old"),
                "is_pinned": .bool(true),
                "pinned_by": .string("u2"),
            ]
        ))

        try await waitUntil {
            detailController.pinnedMessages.map(\.id) == ["m-old"]
        }
        try await waitUntil {
            await detailAPI.recordedCalls().filter { $0 == .fetchPinned(roomID: "r1", token: "access-token") }.count > before
        }
    }

    func testReactionUpdateRefreshesActiveDetailReactions() async throws {
        let container = try RedCodeDatabase.makeDatabase(inMemory: true)
        let chatCache = GRDBChatSummaryCacheStore(database: container)
        let messageCache = GRDBMessageCacheStore(database: container)
        let listController = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: chatCache)
        let detailAPI = RealtimeMockChatAPIService(
            fetchedReactionSummaries: [
                MessageReactionSummary(reactionKey: "👍", count: 2, hasSelf: true),
            ]
        )
        let detailController = ChatDetailController(api: detailAPI, messageCacheStore: messageCache)
        try await detailController.enterRoom(roomID: "r1", token: "access-token", currentUserID: "u1")
        try detailController.applyIncomingMessage(
            ChatMessage(
                id: "m1",
                roomID: "r1",
                senderID: "u2",
                senderName: "Alice",
                content: "hello",
                timestamp: Date(timeIntervalSince1970: 100)
            )
        )
        let webSocket = MockChatWebSocketService()
        let realtimeController = ChatRealtimeController(
            webSocket: webSocket,
            listController: listController,
            messageCacheStore: messageCache
        )

        await realtimeController.start(token: "access-token", currentUserID: "u1")
        await realtimeController.attachDetailController(detailController, roomID: "r1")
        await webSocket.emit(WebSocketServerEvent(
            type: "reaction_update",
            fields: [
                "room_id": .string("r1"),
                "message_id": .string("m1"),
                "reaction_key": .string("👍"),
                "user_id": .string("u2"),
                "action": .string("add"),
            ]
        ))

        try await waitUntil {
            detailController.messages.first?.reactions.first?.count == 2
        }

        let calls = await detailAPI.recordedCalls()
        XCTAssertTrue(calls.contains(.fetchReactions(roomID: "r1", messageID: "m1", token: "access-token")))
    }

    func testGroupMemberChangedReconcilesAndRefreshesActiveGroup() async throws {
        let container = try RedCodeDatabase.makeDatabase(inMemory: true)
        let listController = ChatListController(
            api: RealtimeMockChatAPIService(),
            cacheStore: GRDBChatSummaryCacheStore(database: container)
        )
        let webSocket = MockChatWebSocketService()
        let handler = RealtimeRoomEventHandler()
        let group = RealtimeGroupMemberRefresher()
        let realtimeController = ChatRealtimeController(
            webSocket: webSocket,
            listController: listController,
            messageCacheStore: GRDBMessageCacheStore(database: container),
            roomEventHandler: handler
        )

        await realtimeController.start(token: "access-token", currentUserID: "u1")
        realtimeController.attachGroupController(group, roomID: "r1")
        await webSocket.emit(WebSocketServerEvent(
            type: "group_member_changed",
            fields: [
                "room_id": .string("r1"),
                "member_id": .string("u2"),
                "change_type": .string("added"),
            ]
        ))

        try await waitUntil {
            handler.roomIDs == ["r1"] && group.calls == ["r1:access-token:u1"]
        }
    }

    func testGroupMemberChangedStillRefreshesMembersWhenE2eeReconcileFails() async throws {
        let container = try RedCodeDatabase.makeDatabase(inMemory: true)
        let listController = ChatListController(
            api: RealtimeMockChatAPIService(),
            cacheStore: GRDBChatSummaryCacheStore(database: container)
        )
        let webSocket = MockChatWebSocketService()
        let handler = RealtimeRoomEventHandler(error: RealtimeGroupEventError.blocked)
        let group = RealtimeGroupMemberRefresher()
        let realtimeController = ChatRealtimeController(
            webSocket: webSocket,
            listController: listController,
            messageCacheStore: GRDBMessageCacheStore(database: container),
            roomEventHandler: handler
        )

        await realtimeController.start(token: "access-token", currentUserID: "u1")
        realtimeController.attachGroupController(group, roomID: "r1")
        await webSocket.emit(WebSocketServerEvent(
            type: "group_member_changed",
            fields: ["room_id": .string("r1")]
        ))

        try await waitUntil {
            group.calls == ["r1:access-token:u1"] && realtimeController.errorMessage == "E2EE blocked"
        }
    }
}

extension ChatRealtimeControllerTests {
    func testGroupInvitationEventIsForwardedToHandlerAndOtherUnknownEventsAreIgnored() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let messages = GRDBMessageCacheStore(database: db)
        let list = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db))
        let socket = MockChatWebSocketService()
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: messages)
        var received: [String] = []
        realtime.groupInvitationHandler = { event in received.append(event.stringValue(for: "invitation_id") ?? "") }
        await realtime.start(token: "t", currentUserID: "u1")
        await socket.emit(WebSocketServerEvent(type: "totally_unknown", fields: [:]))
        await socket.emit(WebSocketServerEvent(type: "group_invitation", fields: ["invitation_id": .string("inv-1")]))
        try await waitUntil { received == ["inv-1"] }
        XCTAssertNil(realtime.errorMessage)
        await realtime.stop()
    }

    /// T022：未知事件被忽略；未知类型的消息事件进入列表（占位摘要）与缓存（原始类型 + 原始 JSON）。
    func testUnknownEventIgnoredAndUnknownMessageTypeCachedWithRawPayload() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let messages = GRDBMessageCacheStore(database: db)
        let list = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db))
        try list.upsertChatSummary(ChatSummary(roomID: "r1", displayName: "Alice", roomType: .privateChat))
        let socket = MockChatWebSocketService()
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: messages)
        await realtime.start(token: "t", currentUserID: "u1")

        await socket.emit(WebSocketServerEvent(type: "story_posted", fields: ["room_id": .string("r1"), "story": .object(["x": .number(1)])]))
        await socket.emit(WebSocketServerEvent(type: "message", fields: [
            "message_id": .string("m-sticker"),
            "room_id": .string("r1"),
            "sender_id": .string("u2"),
            "sender_username": .string("u2"),
            "content": .string(""),
            "message_type": .string("sticker"),
            "parts": .array([.object(["part_type": .string("sticker"), "extra": .object(["sticker": .object(["pack_id": .string("p")])])])]),
            "timestamp": .string("2026-07-03T12:00:00Z"),
        ]))

        try await waitUntil { list.chats.first?.lastMessageID == "m-sticker" }
        XCTAssertEqual(list.chats.first?.lastMessagePreview, UnsupportedMessageText.bracketedPlaceholder)
        XCTAssertNil(realtime.errorMessage)
        let cached = try XCTUnwrap(try messages.loadMessages(roomID: "r1").first)
        XCTAssertEqual(cached.messageType, "sticker")
        let payload = try XCTUnwrap(cached.serverPayloadJSON)
        XCTAssertTrue(payload.contains(#""pack_id":"p""#))
        XCTAssertTrue(payload.contains(#""message_type":"sticker""#))
        await realtime.stop()
    }

    func testFriendshipDeletedEventInvokesHandlerSoRemarksRefresh() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let messages = GRDBMessageCacheStore(database: db)
        let list = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db))
        let socket = MockChatWebSocketService()
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: messages)
        var calls = 0
        realtime.friendshipDeletedHandler = { calls += 1 }
        await realtime.start(token: "t", currentUserID: "u1")
        await socket.emit(WebSocketServerEvent(type: "friendship_deleted", fields: ["user_id": .string("u2")]))
        try await waitUntil { calls == 1 }
        await realtime.stop()
    }

    /// 011 T043：好友申请实时变化交给组合根刷新角标与列表。
    func testFriendRequestUpdateEventInvokesHandler() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let list = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db))
        let socket = MockChatWebSocketService()
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: GRDBMessageCacheStore(database: db))
        var calls = 0
        realtime.friendRequestUpdateHandler = { calls += 1 }
        await realtime.start(token: "t", currentUserID: "u1")
        await socket.emit(WebSocketServerEvent(type: "friend_request_update", fields: ["pending_count": .number(1)]))
        try await waitUntil { calls == 1 }
        await realtime.stop()
    }

    /// 审查 M5：好友申请重读（组合根两次 HTTP）卡住时，后续消息仍然上屏；重读期间再来的申请事件合并成一次补读。
    func testFriendRequestRefreshDoesNotBlockLaterMessagesAndCoalesces() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let list = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db))
        try list.upsertChatSummary(ChatSummary(roomID: "r1", displayName: "Alice", roomType: .privateChat))
        let socket = MockChatWebSocketService()
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: GRDBMessageCacheStore(database: db))
        let gate = RealtimeTestGate()
        var calls = 0
        realtime.friendRequestUpdateHandler = {
            calls += 1
            await gate.wait()
        }
        await realtime.start(token: "t", currentUserID: "u1")
        await socket.emit(WebSocketServerEvent(type: "friend_request_update", fields: ["pending_count": .number(1)]))
        try await waitUntil { calls == 1 }
        await socket.emit(WebSocketServerEvent(type: "friend_request_update", fields: ["pending_count": .number(2)]))
        await socket.emit(WebSocketServerEvent(type: "friend_request_update", fields: ["pending_count": .number(3)]))
        await socket.emit(messageEvent(messageID: "m1", senderID: "u2", content: "hello"))

        // 重读仍卡在网络上，消息已经上屏。
        try await waitUntil { list.chats.first?.lastMessageID == "m1" }
        XCTAssertEqual(calls, 1)

        await gate.open()
        await realtime.backgroundRefreshes.waitUntilIdle()
        XCTAssertEqual(calls, 2, "重读期间的两条事件合并成结束后的一次补读")
        await realtime.stop()
    }

    /// 界面不再提供下拉刷新：好友类事件只投递在线连接，断线重连后要自动重读申请与好友列表；首次鉴权不重读（页面进入时已加载）。
    func testReconnectResyncsFriendDataButFirstAuthDoesNot() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let list = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db))
        let socket = MockChatWebSocketService()
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: GRDBMessageCacheStore(database: db))
        var calls = 0
        var authed = 0
        realtime.friendRequestUpdateHandler = { calls += 1 }
        realtime.authenticatedHandler = { authed += 1 }
        await realtime.start(token: "t", currentUserID: "u1")
        await socket.emit(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("c1")]))
        try await waitUntil { authed == 1 }
        await realtime.backgroundRefreshes.waitUntilIdle()
        XCTAssertEqual(calls, 0, "首次鉴权不重读")

        await socket.emit(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("c2")]))
        try await waitUntil { calls == 1 }
        await realtime.backgroundRefreshes.waitUntilIdle()
        XCTAssertEqual(calls, 1)
        await realtime.stop()
    }

    /// 回前台（后台 → 前台的那一次）重读申请与好友列表；一直在前台时不重复。
    func testReturningToForegroundResyncsFriendData() async throws {
        let (realtime, _, _) = try makeReconnectFixture()
        var calls = 0
        realtime.friendRequestUpdateHandler = { calls += 1 }
        await realtime.start(token: "t", currentUserID: "u1")

        await realtime.updatePresence(foreground: true)
        await realtime.backgroundRefreshes.waitUntilIdle()
        XCTAssertEqual(calls, 0)

        await realtime.updatePresence(foreground: false)
        await realtime.updatePresence(foreground: true)
        try await waitUntil { calls == 1 }
        await realtime.updatePresence(foreground: true)
        await realtime.backgroundRefreshes.waitUntilIdle()
        XCTAssertEqual(calls, 1)
        await realtime.stop()
    }

    func testAuthedEventInvokesAuthenticatedHandlerOnEveryReconnect() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let messages = GRDBMessageCacheStore(database: db)
        let list = ChatListController(api: RealtimeMockChatAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db))
        let socket = MockChatWebSocketService()
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: messages)
        var authedCount = 0
        realtime.authenticatedHandler = { authedCount += 1 }
        await realtime.start(token: "t", currentUserID: "u1")
        await socket.emit(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("c1")]))
        await socket.emit(WebSocketServerEvent(type: "joined", fields: ["room_id": .string("r1")]))
        await socket.emit(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("c2")]))
        try await waitUntil { authedCount == 2 }
        await realtime.stop()
    }

    // MARK: - 016 FR-040 重连触发与补拉

    func testReturningToForegroundTriggersImmediateReconnectOnlyOnTransition() async throws {
        let (realtime, socket, _) = try makeReconnectFixture()
        await realtime.start(token: "t", currentUserID: "u1")

        await realtime.updatePresence(foreground: true)
        await realtime.updatePresence(foreground: false)
        await realtime.updatePresence(foreground: false)
        await realtime.updatePresence(foreground: true)
        await realtime.updatePresence(foreground: true)

        let reconnects = await socket.recordedCalls().filter {
            if case .reconnectNow = $0 { return true } else { return false }
        }
        XCTAssertEqual(reconnects, [.reconnectNow(.foreground)])
        await realtime.stop()
    }

    func testForegroundBeforeStartDoesNotReconnect() async throws {
        let (realtime, socket, _) = try makeReconnectFixture()
        await realtime.updatePresence(foreground: false)
        await realtime.updatePresence(foreground: true)
        let calls = await socket.recordedCalls()
        XCTAssertFalse(calls.contains(.reconnectNow(.foreground)))
    }

    func testNetworkRestoredFromMonitorTriggersImmediateReconnectAndStopsMonitor() async throws {
        let monitor = FakeRealtimeNetworkMonitor()
        let (realtime, socket, _) = try makeReconnectFixture(monitor: monitor)
        await realtime.start(token: "t", currentUserID: "u1")
        XCTAssertEqual(monitor.startCount, 1)

        monitor.fireRestored()
        try await waitUntil { await socket.recordedCalls().contains(.reconnectNow(.networkRestored)) }

        await realtime.stop()
        XCTAssertEqual(monitor.stopCount, 1)
        // stop 之后网络恢复不再重连。
        monitor.fireRestored()
        try await Task.sleep(nanoseconds: 100_000_000)
        let count = await socket.recordedCalls().filter { $0 == .reconnectNow(.networkRestored) }.count
        XCTAssertEqual(count, 1)
    }

    func testTokenRefresherIsInjectedAndRefreshedTokenIsUsedForResync() async throws {
        let (realtime, socket, api) = try makeReconnectFixture()
        var refreshCalls = 0
        realtime.tokenRefresher = {
            refreshCalls += 1
            return .refreshed("t2")
        }
        await realtime.start(token: "t1", currentUserID: "u1")
        let injected = await socket.hasTokenRefresher()
        XCTAssertTrue(injected)

        let result = await socket.invokeTokenRefresher()
        XCTAssertEqual(result, .refreshed("t2"))
        XCTAssertEqual(refreshCalls, 1)

        // 重连后的补拉使用刷新后的令牌。
        await socket.emit(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("c1")]))
        await socket.emit(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("c2")]))
        try await waitUntil { await api.recordedCalls().contains(.fetchChats(token: "t2")) }

        await realtime.stop()
        let afterStop = await socket.hasTokenRefresher()
        XCTAssertFalse(afterStop)
    }

    func testTokenRefresherMissingReturnsRejected() async throws {
        let (realtime, socket, _) = try makeReconnectFixture()
        await realtime.start(token: "t1", currentUserID: "u1")
        let result = await socket.invokeTokenRefresher()
        XCTAssertEqual(result, .rejected)
        await realtime.stop()
    }

    func testReconnectAuthedResyncsChatListButFirstAuthedDoesNot() async throws {
        let (realtime, socket, api) = try makeReconnectFixture()
        await realtime.start(token: "t", currentUserID: "u1")

        await socket.emit(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("c1")]))
        try await Task.sleep(nanoseconds: 150_000_000)
        var fetches = await api.recordedCalls().filter { $0 == .fetchChats(token: "t") }.count
        XCTAssertEqual(fetches, 0, "首次鉴权由页面自己加载会话列表，不重复补拉")

        await socket.emit(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("c2")]))
        try await waitUntil { await api.recordedCalls().contains(.fetchChats(token: "t")) }
        fetches = await api.recordedCalls().filter { $0 == .fetchChats(token: "t") }.count
        XCTAssertEqual(fetches, 1)
        await realtime.stop()
    }

    func testNetworkRestoreDetectorFiresOnlyOnUnsatisfiedToSatisfied() {
        var detector = NetworkRestoreDetector()
        XCTAssertFalse(detector.update(satisfied: true), "首次回调只记录初始状态")
        XCTAssertFalse(detector.update(satisfied: true), "同一状态重复回调不触发")
        XCTAssertFalse(detector.update(satisfied: false))
        XCTAssertFalse(detector.update(satisfied: false))
        XCTAssertTrue(detector.update(satisfied: true))
        XCTAssertFalse(detector.update(satisfied: true))
        detector.reset()
        XCTAssertFalse(detector.update(satisfied: false))
        XCTAssertTrue(detector.update(satisfied: true))
    }

    private func makeReconnectFixture(
        monitor: FakeRealtimeNetworkMonitor? = nil
    ) throws -> (ChatRealtimeController, MockChatWebSocketService, RealtimeMockChatAPIService) {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let api = RealtimeMockChatAPIService()
        let list = ChatListController(api: api, cacheStore: GRDBChatSummaryCacheStore(database: db))
        let socket = MockChatWebSocketService()
        let realtime = ChatRealtimeController(
            webSocket: socket,
            listController: list,
            messageCacheStore: GRDBMessageCacheStore(database: db),
            networkMonitor: monitor
        )
        return (realtime, socket, api)
    }
}

private final class FakeRealtimeNetworkMonitor: RealtimeNetworkMonitoring, @unchecked Sendable {
    private let lock = NSLock()
    private var handler: (@Sendable () -> Void)?
    private var starts = 0
    private var stops = 0

    var startCount: Int { lock.withLock { starts } }
    var stopCount: Int { lock.withLock { stops } }

    func start(onRestored: @escaping @Sendable () -> Void) {
        lock.withLock {
            starts += 1
            handler = onRestored
        }
    }

    func stop() {
        lock.withLock {
            stops += 1
            handler = nil
        }
    }

    func fireRestored() {
        let handler = lock.withLock { self.handler }
        handler?()
    }
}

private enum RealtimeGroupEventError: LocalizedError {
    case blocked
    var errorDescription: String? { "E2EE blocked" }
}

@MainActor
private final class RealtimeRoomEventHandler: E2eeRoomEventHandling {
    private(set) var roomIDs: [String] = []
    private let error: Error?

    init(error: Error? = nil) { self.error = error }

    func reconcile(roomID: String) async throws {
        roomIDs.append(roomID)
        if let error { throw error }
    }
}

@MainActor
private final class RealtimeGroupMemberRefresher: GroupMemberRefreshing {
    private(set) var calls: [String] = []

    func refreshMembers(roomID: String, token: String, currentUserID: String?) async throws {
        calls.append("\(roomID):\(token):\(currentUserID ?? "")")
    }
}

@MainActor
private final class RealtimeIncomingResolverStub: IncomingChatMessageResolving {
    let result: ChatMessage
    private(set) var sources: [E2eeMessageSource] = []

    init(result: ChatMessage) {
        self.result = result
    }

    func resolve(
        _ message: ChatMessage,
        source: E2eeMessageSource,
        accountID: String,
        token: String,
        cachedMessage: ChatMessage?
    ) async throws -> ChatMessage {
        sources.append(source)
        return result
    }

    func rememberResolved(_ message: ChatMessage, accountID: String) {}
}

private enum RealtimeWebSocketCall: Equatable, Sendable {
    case connect(token: String?)
    case disconnect
    case ensureRooms(roomIDs: [String], pruneMissing: Bool)
    case reconnectNow(WebSocketReconnectTrigger)
    case typing(roomID: String, isTyping: Bool)
}

private actor MockChatWebSocketService: ChatWebSocketService {
    private var calls: [RealtimeWebSocketCall] = []
    private var status: WebSocketConnectionStatus = .disconnected
    private var tokenRefresher: WebSocketClient.TokenRefresher?

    func reconnectNow(reason: WebSocketReconnectTrigger) async {
        calls.append(.reconnectNow(reason))
    }

    func setTokenRefresher(_ refresher: WebSocketClient.TokenRefresher?) async {
        tokenRefresher = refresher
    }

    func setTyping(roomID: String, isTyping: Bool) async {
        calls.append(.typing(roomID: roomID, isTyping: isTyping))
    }

    func hasTokenRefresher() -> Bool {
        tokenRefresher != nil
    }

    /// 模拟客户端在鉴权被拒时调用注入的刷新闭包。
    func invokeTokenRefresher() async -> AccessTokenRefreshResult? {
        await tokenRefresher?()
    }
    private let stream: AsyncStream<WebSocketServerEvent>
    private let continuation: AsyncStream<WebSocketServerEvent>.Continuation

    init() {
        var continuation: AsyncStream<WebSocketServerEvent>.Continuation!
        self.stream = AsyncStream { continuation = $0 }
        self.continuation = continuation
    }

    func connect(accessToken: String?) async throws {
        calls.append(.connect(token: accessToken))
        status = .authenticated
    }

    func disconnect() async {
        calls.append(.disconnect)
        status = .disconnected
    }

    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {
        calls.append(.ensureRooms(roomIDs: roomIDs, pruneMissing: pruneMissing))
    }

    func eventStream() async -> AsyncStream<WebSocketServerEvent> {
        stream
    }

    func snapshot() async -> WebSocketClientSnapshot {
        WebSocketClientSnapshot(
            status: status,
            connectionID: nil,
            lastError: "",
            desiredRooms: [],
            subscribedRooms: [],
            pendingRooms: [],
            reconnectAttempts: 0
        )
    }

    func emit(_ event: WebSocketServerEvent) {
        continuation.yield(event)
    }

    func recordedCalls() -> [RealtimeWebSocketCall] {
        calls
    }
}

private enum RealtimeChatCall: Equatable, Sendable {
    case fetchChats(token: String)
    case markRead(roomID: String, messageID: String, token: String)
    case fetchReactions(roomID: String, messageID: String, token: String)
    case fetchPinned(roomID: String, token: String)
}

private actor RealtimeMockChatAPIService: ChatAPIService {
    private var calls: [RealtimeChatCall] = []
    private let fetchedReactionSummaries: [MessageReactionSummary]
    private let pinnedMessages: [ChatMessage]?

    init(fetchedReactionSummaries: [MessageReactionSummary] = [], pinnedMessages: [ChatMessage]? = nil) {
        self.fetchedReactionSummaries = fetchedReactionSummaries
        self.pinnedMessages = pinnedMessages
    }

    /// `pinnedMessages == nil` 模拟旧服务端（404），走本地扫描回退。
    func fetchPinnedMessages(roomID: String, token: String) async throws -> [ChatMessage] {
        calls.append(.fetchPinned(roomID: roomID, token: token))
        guard let pinnedMessages else {
            throw NetworkFailure(kind: .notFound, message: "404", statusCode: 404)
        }
        return pinnedMessages
    }

    func fetchChats(token: String) async throws -> [ChatSummary] {
        calls.append(.fetchChats(token: token))
        return []
    }

    func loadMessages(
        roomID: String,
        token: String,
        limit: Int,
        beforeID: String?,
        sinceID: String?
    ) async throws -> [ChatMessage] {
        []
    }

    func sendTextMessage(
        roomID: String,
        content: String,
        quotedMessageID: String?,
        token: String
    ) async throws -> ChatMessage {
        ChatMessage(
            id: "sent",
            roomID: roomID,
            senderID: "u1",
            senderName: "Me",
            content: content,
            timestamp: Date(timeIntervalSince1970: 1)
        )
    }

    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {
        calls.append(.markRead(roomID: roomID, messageID: messageID, token: token))
    }

    func deleteChat(roomID: String, token: String) async throws {}

    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage {
        ChatMessage(
            id: messageID,
            roomID: roomID,
            senderID: "u1",
            senderName: "Me",
            content: "",
            timestamp: Date(timeIntervalSince1970: 1),
            isDeleted: true
        )
    }

    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {}

    func addMessageReaction(
        roomID: String,
        messageID: String,
        reactionKey: String,
        token: String
    ) async throws -> [MessageReactionSummary] {
        []
    }

    func removeMessageReaction(
        roomID: String,
        messageID: String,
        reactionKey: String,
        token: String
    ) async throws -> [MessageReactionSummary] {
        []
    }

    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] {
        calls.append(.fetchReactions(roomID: roomID, messageID: messageID, token: token))
        return fetchedReactionSummaries
    }

    func recordedCalls() -> [RealtimeChatCall] {
        calls
    }
}

private func messageEvent(messageID: String, senderID: String, content: String) -> WebSocketServerEvent {
    WebSocketServerEvent(
        type: "message",
        fields: [
            "message_id": .string(messageID),
            "room_id": .string("r1"),
            "sender_id": .string(senderID),
            "sender_username": .string(senderID),
            "content": .string(content),
            "message_type": .string("text"),
            "timestamp": .string("2026-07-03T12:00:00Z"),
        ]
    )
}

private func encryptedMessageEvent() -> WebSocketServerEvent {
    WebSocketServerEvent(
        type: "message",
        fields: [
            "message_id": .string("m-encrypted"),
            "room_id": .string("r1"),
            "sender_id": .string("u2"),
            "sender_username": .string("u2"),
            "content": .string(""),
            "encrypted_content": .string("Y2lwaGVydGV4dA=="),
            "encryption_metadata": .object([
                "protocol": .string("mls"),
                "version": .number(1),
                "epoch": .number(7),
                "sender_device_id": .string("d2"),
                "content_type": .string("application"),
            ]),
            "message_type": .string("text"),
            "timestamp": .string("2026-07-03T12:00:00Z"),
        ]
    )
}

private func waitUntil(
    timeout: TimeInterval = 2,
    predicate: @MainActor () async throws -> Bool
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

private actor RealtimePollAPI: PollAPIService {
    var loads = 0
    func create(_ request: CreatePollRequest, token: String) async throws -> ChatPoll { try await get(id: "p", token: token) }
    func get(id: String, token: String) async throws -> ChatPoll {
        loads += 1
        return try JSONDecoder().decode(ChatPoll.self, from: Data(#"{"poll":{"id":"p","room_id":"r1","creator_id":"u1","question":"Q","multiple":false,"closed_at":null},"options":[],"my_option_ids":[]}"#.utf8))
    }
    func vote(id: String, optionIDs: [String], token: String) async throws {}
    func clear(id: String, token: String) async throws {}
    func close(id: String, token: String) async throws {}
    func runtime() async throws -> MessageRuntimeSettings { .defaults }
}

/// 测试用闸门：`wait()` 挂起直到 `open()`。
actor RealtimeTestGate {
    private var isOpen = false
    private var waiters: [CheckedContinuation<Void, Never>] = []

    func wait() async {
        if isOpen { return }
        await withCheckedContinuation { waiters.append($0) }
    }

    func open() {
        isOpen = true
        waiters.forEach { $0.resume() }
        waiters.removeAll()
    }
}

// MARK: - 015 FR-022/FR-024（iOS T060/T061）

@MainActor
private final class RecordingReadNotificationService: ChatLocalNotificationService {
    struct Retraction: Equatable {
        let roomID: String
        let readUntil: Date?
        let unreadCount: Int?
    }

    var retractions: [Retraction] = []

    func maybeShowChatMessage(_ message: ChatMessage, chat: ChatSummary?) async {}

    func retractReadNotifications(roomID: String, readUntil: Date?, unreadCount: Int?, messageTimes: [String: Date]) async {
        retractions.append(Retraction(roomID: roomID, readUntil: readUntil, unreadCount: unreadCount))
    }
}

@MainActor
final class ChatRealtimeOwnReadTests: XCTestCase {
    /// 列表末条：2026-01-01T00:00:00Z。
    private let latestAt = Date(timeIntervalSince1970: 1_767_225_600)

    private func makeFixture(unread: Int = 9, markedUnread: Bool = true) throws -> (
        ChatRealtimeController, MockChatWebSocketService, RealtimeMockChatAPIService, ChatListController, RecordingReadNotificationService
    ) {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let api = RealtimeMockChatAPIService()
        let list = ChatListController(api: api, cacheStore: GRDBChatSummaryCacheStore(database: db))
        try list.upsertChatSummary(ChatSummary(
            roomID: "r1", displayName: "Alice", unreadCount: unread,
            lastMessageID: "latest", lastMessageAt: latestAt, markedUnread: markedUnread
        ))
        let socket = MockChatWebSocketService()
        let notifications = RecordingReadNotificationService()
        let realtime = ChatRealtimeController(
            webSocket: socket, listController: list, messageCacheStore: GRDBMessageCacheStore(database: db),
            localNotificationService: notifications
        )
        return (realtime, socket, api, list, notifications)
    }

    private func ownRead(readUntil: String?, unread: JSONValue?) -> WebSocketServerEvent {
        var fields: [String: JSONValue] = [
            "room_id": .string("r1"), "message_id": .string("m-read"), "reader_id": .string("u1"),
        ]
        if let readUntil { fields["read_until_at"] = .string(readUntil) }
        if let unread { fields["unread_count"] = unread }
        return WebSocketServerEvent(type: "message_read", fields: fields)
    }

    func testOwnReadWithUnreadCountOverridesListAndRetractsReadNotifications() async throws {
        let (realtime, socket, api, list, notifications) = try makeFixture()
        var progress: [OwnReadProgress] = []
        let subscription = realtime.ownReadProgress.sink { progress.append($0) }
        await realtime.start(token: "t", currentUserID: "u1")

        // 他端读到列表末条之后（水位晚于末条），服务端算出剩余 2 条未读：直接覆盖，不按旧逻辑清零。
        await socket.emit(ownRead(readUntil: "2026-06-01T00:00:00Z", unread: .number(2)))

        try await waitUntil { list.chats.first?.unreadCount == 2 }
        XCTAssertEqual(list.chats.first?.markedUnread, false)
        let readUntil = ISO8601DateFormatter().date(from: "2026-06-01T00:00:00Z")
        try await waitUntil { notifications.retractions == [.init(roomID: "r1", readUntil: readUntil, unreadCount: 2)] }
        XCTAssertEqual(progress.map(\.roomID), ["r1"])
        XCTAssertEqual(progress.first?.watermark.date, readUntil)
        try await Task.sleep(nanoseconds: 100_000_000)
        let fetches = await api.recordedCalls().filter { $0 == .fetchChats(token: "t") }
        XCTAssertTrue(fetches.isEmpty, "水位不早于列表末条：不需要再拉列表")
        subscription.cancel()
        await realtime.stop()
    }

    func testOwnReadWatermarkOlderThanListLatestResyncsChatList() async throws {
        let (realtime, socket, api, _, notifications) = try makeFixture()
        await realtime.start(token: "t", currentUserID: "u1")

        // 水位早于列表末条：计数之后、事件到达之前又到的新消息可能已 +1 后被覆盖少计（R8），覆盖后以服务端列表为准。
        await socket.emit(ownRead(readUntil: "2025-12-01T00:00:00Z", unread: .number(1)))

        try await waitUntil { await api.recordedCalls().contains(.fetchChats(token: "t")) }
        XCTAssertEqual(notifications.retractions.first?.unreadCount, 1)
        await realtime.stop()
    }

    func testOwnReadWithoutUnreadCountKeepsLegacyClearAndRetractsAll() async throws {
        let (realtime, socket, api, list, notifications) = try makeFixture()
        await realtime.start(token: "t", currentUserID: "u1")

        await socket.emit(ownRead(readUntil: nil, unread: nil))

        try await waitUntil { list.chats.first?.unreadCount == 0 }
        XCTAssertEqual(notifications.retractions, [.init(roomID: "r1", readUntil: nil, unreadCount: 0)])
        try await Task.sleep(nanoseconds: 100_000_000)
        let fetches = await api.recordedCalls().filter { $0 == .fetchChats(token: "t") }
        XCTAssertTrue(fetches.isEmpty, "旧服务端没有 unread_count：沿用清零，不额外拉列表")
        await realtime.stop()
    }

    func testOtherReadersReceiptDoesNotTouchOwnUnreadOrNotifications() async throws {
        let (realtime, socket, _, list, notifications) = try makeFixture()
        await realtime.start(token: "t", currentUserID: "u1")

        await socket.emit(WebSocketServerEvent(type: "message_read", fields: [
            "room_id": .string("r1"), "message_id": .string("m-read"), "reader_id": .string("u2"),
            "read_until_at": .string("2026-06-01T00:00:00Z"),
        ]))
        await socket.emit(ownRead(readUntil: "2026-06-01T00:00:00Z", unread: .number(4)))

        try await waitUntil { list.chats.first?.unreadCount == 4 }
        XCTAssertEqual(notifications.retractions.count, 1, "只有本人已读撤回通知")
        await realtime.stop()
    }

    func testGatedActiveRoomKeepsIncomingUnreadUntilViewportReports() async throws {
        let (realtime, socket, _, list, notifications) = try makeFixture(unread: 0, markedUnread: false)
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let detailAPI = RealtimeMockChatAPIService()
        let detail = ChatDetailController(api: detailAPI, messageCacheStore: GRDBMessageCacheStore(database: db))
        detail.readReportGate = { _, _ in false }
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        await realtime.start(token: "t", currentUserID: "u1")
        await realtime.attachDetailController(detail, roomID: "r1")

        // 停在历史位置 / 后台：会话打开着，新消息也不标已读，列表未读照常 +1。
        await socket.emit(messageEvent(messageID: "m1", senderID: "u2", content: "hello"))
        try await waitUntil { detail.messages.map(\.id) == ["m1"] }
        XCTAssertEqual(list.chats.first?.unreadCount, 1)
        let reads = await detailAPI.recordedCalls().filter { if case .markRead = $0 { return true } else { return false } }
        XCTAssertTrue(reads.isEmpty, "已读闸门关着：共享层不自动上报")

        // 视口上报成功：本地估计未读并撤回已读部分的通知。
        let message = try XCTUnwrap(detail.messages.first)
        await realtime.applyLocalReadReport(roomID: "r1", readMessage: message, remaining: 0)
        XCTAssertEqual(list.chats.first?.unreadCount, 0)
        XCTAssertEqual(
            notifications.retractions.last, .init(roomID: "r1", readUntil: message.timestamp, unreadCount: nil),
            "本机估计未读为 0 也只按水位撤回（独立复核 #5）"
        )
        await realtime.stop()
    }

    /// 独立复核 #4：本人 `message_read` 乱序到达，更旧水位的 `unread_count` 不覆盖。
    func testOutOfOrderOwnReadEventsKeepNewerCount() async throws {
        let (realtime, socket, _, list, _) = try makeFixture()
        await realtime.start(token: "t", currentUserID: "u1")

        await socket.emit(ownRead(readUntil: "2026-06-01T00:00:08Z", unread: .number(1)))
        try await waitUntil { list.chats.first?.unreadCount == 1 }
        await socket.emit(ownRead(readUntil: "2026-06-01T00:00:05Z", unread: .number(3)))
        await socket.emit(ownRead(readUntil: "2026-06-01T00:00:09Z", unread: .number(0)))
        try await waitUntil { list.chats.first?.unreadCount == 0 }
        await socket.emit(ownRead(readUntil: "2026-06-01T00:00:07Z", unread: .number(2)))
        try await Task.sleep(nanoseconds: 100_000_000)
        XCTAssertEqual(list.chats.first?.unreadCount, 0, "晚到的旧水位事件不覆盖")
        await realtime.stop()
    }
}
