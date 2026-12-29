import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

// 批次 P1：会话置顶 / 免打扰 / 归档撤销 / 清空聊天记录 / 编辑事件同步 / 译文滚动策略。
// 网络层用真实的 API 客户端 + 记录型传输，同时校验请求构造（方法、路径、请求体）。

private final class FailureFlag: @unchecked Sendable {
    private let lock = NSLock()
    private var flag = false
    var value: Bool {
        get { lock.lock(); defer { lock.unlock() }; return flag }
        set { lock.lock(); defer { lock.unlock() }; flag = newValue }
    }
}

private actor P1Transport: HTTPTransport {
    typealias Handler = @Sendable (URLRequest) -> (Int, String)
    private let handler: Handler
    private(set) var requests: [URLRequest] = []

    init(_ handler: @escaping Handler = { _ in (200, "{}") }) {
        self.handler = handler
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        requests.append(request)
        let (status, body) = handler(request)
        let response = HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!
        return (Data(body.utf8), response)
    }

    func summary() -> [String] {
        requests.map { "\($0.httpMethod ?? "") \($0.url?.path ?? "")" }
    }

    func notificationSetting(at index: Int) -> Int? {
        guard requests.indices.contains(index), let data = requests[index].httpBody,
              let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else { return nil }
        return object["notification_settings"] as? Int
    }
}

private struct P1Fixture {
    let transport: P1Transport
    let chatAPI: ChatAPIClient
    let rooms: RoomAPIClient
    let conversation: ChatConversationAPIClient
    let database: RedCodeDatabase
    let list: ChatListController
    let messageCache: GRDBMessageCacheStore

    @MainActor
    static func make(_ handler: @escaping P1Transport.Handler = { _ in (200, "{}") }) throws -> P1Fixture {
        let transport = P1Transport(handler)
        let api = APIClient(environment: .simulatorDevelopment(), transport: transport)
        let database = try RedCodeDatabase.makeDatabase(inMemory: true)
        let chatAPI = ChatAPIClient(apiClient: api)
        let list = ChatListController(api: chatAPI, cacheStore: GRDBChatSummaryCacheStore(database: database))
        return P1Fixture(
            transport: transport,
            chatAPI: chatAPI,
            rooms: RoomAPIClient(apiClient: api),
            conversation: ChatConversationAPIClient(apiClient: api),
            database: database,
            list: list,
            messageCache: GRDBMessageCacheStore(database: database)
        )
    }
}

@MainActor
final class ChatListConversationActionsTests: XCTestCase {
    private func seed(_ list: ChatListController) throws {
        try list.upsertChatSummary(ChatSummary(
            roomID: "a", displayName: "Alice", lastMessageID: "ma", lastMessagePreview: "hi",
            lastMessageAt: Date(timeIntervalSince1970: 300)
        ))
        try list.upsertChatSummary(ChatSummary(
            roomID: "b", displayName: "Bob", lastMessageID: "mb", lastMessagePreview: "yo",
            lastMessageAt: Date(timeIntervalSince1970: 100)
        ))
    }

    func testPinSendsPostAndMovesChatToTopImmediately() async throws {
        let fx = try P1Fixture.make()
        try seed(fx.list)
        XCTAssertEqual(fx.list.chats.map(\.roomID), ["a", "b"])

        try await fx.list.setPinned(roomID: "b", pinned: true, using: fx.rooms, token: "tok")

        XCTAssertEqual(fx.list.chats.map(\.roomID), ["b", "a"])
        XCTAssertTrue(fx.list.chats[0].isPinned)
        let calls = await fx.transport.summary()
        XCTAssertEqual(calls, ["POST /rooms/b/pin"])
        // 缓存同步，重启后保持置顶。
        let cache = GRDBChatSummaryCacheStore(database: fx.database)
        XCTAssertEqual(try cache.loadChats().first { $0.roomID == "b" }?.isPinned, true)
    }

    func testUnpinSendsDeleteAndRestoresOrder() async throws {
        let fx = try P1Fixture.make()
        try seed(fx.list)
        try await fx.list.setPinned(roomID: "b", pinned: true, using: fx.rooms, token: "tok")
        try await fx.list.setPinned(roomID: "b", pinned: false, using: fx.rooms, token: "tok")

        XCTAssertEqual(fx.list.chats.map(\.roomID), ["a", "b"])
        let calls = await fx.transport.summary()
        XCTAssertEqual(calls, ["POST /rooms/b/pin", "DELETE /rooms/b/pin"])
    }

    func testPinFailureRollsBackAndSurfacesError() async throws {
        let fx = try P1Fixture.make { _ in (500, #"{"message":"置顶失败"}"#) }
        try seed(fx.list)
        do {
            try await fx.list.setPinned(roomID: "b", pinned: true, using: fx.rooms, token: "tok")
            XCTFail("应当抛出错误")
        } catch {}
        XCTAssertEqual(fx.list.chats.map(\.roomID), ["a", "b"])
        XCTAssertFalse(fx.list.chats[1].isPinned)
        XCTAssertNotNil(fx.list.errorMessage)
    }

    func testNotificationModeSendsWireValueAndUpdatesFlags() async throws {
        let fx = try P1Fixture.make()
        try seed(fx.list)

        try await fx.list.setNotificationMode(roomID: "a", mode: .muted, using: fx.rooms, token: "tok")
        XCTAssertTrue(fx.list.chats.first { $0.roomID == "a" }!.isMuted)
        try await fx.list.setNotificationMode(roomID: "a", mode: .mentionsOnly, using: fx.rooms, token: "tok")
        let chat = fx.list.chats.first { $0.roomID == "a" }!
        XCTAssertFalse(chat.isMuted)
        XCTAssertEqual(chat.notificationMode, .mentionsOnly)

        let calls = await fx.transport.summary()
        XCTAssertEqual(calls, ["POST /rooms/a/notification-settings", "POST /rooms/a/notification-settings"])
        let first = await fx.transport.notificationSetting(at: 0)
        let second = await fx.transport.notificationSetting(at: 1)
        XCTAssertEqual(first, 2)
        XCTAssertEqual(second, 1)
    }

    func testMuteFailureRollsBack() async throws {
        let fx = try P1Fixture.make { _ in (500, "{}") }
        try seed(fx.list)
        do {
            try await fx.list.setNotificationMode(roomID: "a", mode: .muted, using: fx.rooms, token: "tok")
            XCTFail("应当抛出错误")
        } catch {}
        XCTAssertFalse(fx.list.chats.first { $0.roomID == "a" }!.isMuted)
    }

    func testArchiveRemovesChatRecordsUndoAndRestoreBringsItBack() async throws {
        let fx = try P1Fixture.make()
        try seed(fx.list)

        try await fx.list.archiveChat(roomID: "a", token: "tok")
        XCTAssertEqual(fx.list.chats.map(\.roomID), ["b"])
        XCTAssertEqual(fx.list.archivedChat?.roomID, "a")

        try await fx.list.restoreArchivedChat(using: fx.conversation, token: "tok")
        XCTAssertEqual(fx.list.chats.map(\.roomID), ["a", "b"])
        XCTAssertNil(fx.list.archivedChat)
        let calls = await fx.transport.summary()
        XCTAssertEqual(calls, ["DELETE /chats/a", "POST /chats/a/restore"])
    }

    func testArchiveFailureKeepsChatAndNoUndoBar() async throws {
        let fx = try P1Fixture.make { _ in (500, "{}") }
        try seed(fx.list)
        do {
            try await fx.list.archiveChat(roomID: "a", token: "tok")
            XCTFail("应当抛出错误")
        } catch {}
        XCTAssertEqual(fx.list.chats.map(\.roomID), ["a", "b"])
        XCTAssertNil(fx.list.archivedChat)
    }

    func testRestoreFailureKeepsUndoBarForRetry() async throws {
        let fx = try P1Fixture.make { request in
            request.url?.path.hasSuffix("/restore") == true ? (500, "{}") : (200, "{}")
        }
        try seed(fx.list)
        try await fx.list.archiveChat(roomID: "a", token: "tok")
        do {
            try await fx.list.restoreArchivedChat(using: fx.conversation, token: "tok")
            XCTFail("应当抛出错误")
        } catch {}
        XCTAssertEqual(fx.list.archivedChat?.roomID, "a")
        XCTAssertEqual(fx.list.chats.map(\.roomID), ["b"])
    }

    func testDismissArchivedChatClearsUndoBar() async throws {
        let fx = try P1Fixture.make()
        try seed(fx.list)
        try await fx.list.archiveChat(roomID: "a", token: "tok")
        fx.list.dismissArchivedChat()
        XCTAssertNil(fx.list.archivedChat)
        XCTAssertEqual(fx.list.chats.map(\.roomID), ["b"])
    }

    func testEditedLastMessageUpdatesListPreviewButOlderEditDoesNot() throws {
        let fx = try P1Fixture.make()
        try seed(fx.list)
        try fx.list.applyMessageEdited(roomID: "a", messageID: "old", content: "ignored")
        XCTAssertEqual(fx.list.chats.first { $0.roomID == "a" }?.lastMessagePreview, "hi")
        try fx.list.applyMessageEdited(roomID: "a", messageID: "ma", content: "  edited  ")
        XCTAssertEqual(fx.list.chats.first { $0.roomID == "a" }?.lastMessagePreview, "edited")
    }

    func testHistoryClearedKeepsRoomButClearsPreviewAndUnread() throws {
        let fx = try P1Fixture.make()
        try fx.list.upsertChatSummary(ChatSummary(
            roomID: "a", displayName: "Alice", unreadCount: 3, lastMessageID: "ma", lastMessagePreview: "hi",
            lastMessageAt: Date(timeIntervalSince1970: 300)
        ))
        try fx.list.applyHistoryCleared(roomID: "a")
        let chat = try XCTUnwrap(fx.list.chats.first)
        XCTAssertEqual(chat.lastMessagePreview, "")
        XCTAssertNil(chat.lastMessageID)
        XCTAssertEqual(chat.unreadCount, 0)
    }
}

// MARK: - 编辑事件 / 已编辑持久化 / 清空

private actor IdleWebSocket: ChatWebSocketService {
    func connect(accessToken: String?) async throws {}
    func disconnect() async {}
    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {}
    func eventStream() async -> AsyncStream<WebSocketServerEvent> { AsyncStream { _ in } }
    func snapshot() async -> WebSocketClientSnapshot {
        WebSocketClientSnapshot(
            status: .disconnected, connectionID: nil, lastError: "", desiredRooms: [],
            subscribedRooms: [], pendingRooms: [], reconnectAttempts: 0
        )
    }
}

private func editedEvent(
    roomID: String = "r1",
    messageID: String = "m1",
    content: String? = "new body",
    editedAt: String? = "2026-11-06T10:05:00Z"
) -> WebSocketServerEvent {
    var fields: [String: JSONValue] = [
        "room_id": .string(roomID),
        "message_id": .string(messageID),
        "is_deleted": .bool(false),
        "update_type": .string("edited"),
    ]
    if let content { fields["content"] = .string(content) }
    if let editedAt { fields["edited_at"] = .string(editedAt) }
    return WebSocketServerEvent(type: "message_update", fields: fields)
}

@MainActor
final class ChatEditedSyncTests: XCTestCase {
    private func makeRealtime(_ fx: P1Fixture) -> ChatRealtimeController {
        ChatRealtimeController(webSocket: IdleWebSocket(), listController: fx.list, messageCacheStore: fx.messageCache)
    }

    private func seedMessages(_ fx: P1Fixture) throws {
        try fx.messageCache.saveMessages(roomID: "r1", messages: [
            RedCodeMessageDraft(id: "m1", roomID: "r1", senderID: "u2", senderName: "Alice", content: "old body",
                                timestamp: Date(timeIntervalSince1970: 100)),
            RedCodeMessageDraft(id: "m2", roomID: "r1", senderID: "u2", senderName: "Alice", content: "other",
                                timestamp: Date(timeIntervalSince1970: 200)),
        ])
    }

    func testEditedEventUpdatesActiveDetailCacheAndListPreview() async throws {
        let fx = try P1Fixture.make { request in
            request.httpMethod == "GET" ? (200, "[]") : (200, "{}")
        }
        try seedMessages(fx)
        try fx.list.upsertChatSummary(ChatSummary(
            roomID: "r1", displayName: "Alice", lastMessageID: "m2", lastMessagePreview: "other",
            lastMessageAt: Date(timeIntervalSince1970: 200)
        ))
        let detail = ChatDetailController(api: fx.chatAPI, messageCacheStore: fx.messageCache)
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        let realtime = makeRealtime(fx)
        await realtime.attachDetailController(detail, roomID: "r1")

        realtime.handleMessageUpdateEvent(editedEvent())

        let live = try XCTUnwrap(detail.messages.first { $0.id == "m1" })
        XCTAssertEqual(live.content, "new body")
        XCTAssertTrue(live.isEdited)
        XCTAssertEqual(try XCTUnwrap(live.editedAt).timeIntervalSince1970, 1_793_959_500, accuracy: 1)
        XCTAssertFalse(try XCTUnwrap(detail.messages.first { $0.id == "m2" }).isEdited)
        // 持久化：重新读取缓存仍带已编辑标记。
        let cached = try fx.messageCache.loadMessages(roomID: "r1").first { $0.id == "m1" }
        XCTAssertEqual(cached?.content, "new body")
        XCTAssertEqual(cached?.isEdited, true)
        XCTAssertNotNil(cached?.editedAt)
        // 编辑的不是最后一条，列表预览不变。
        XCTAssertEqual(fx.list.chats.first?.lastMessagePreview, "other")
    }

    func testEditedEventWithoutActiveDetailStillUpdatesCacheAndListPreview() async throws {
        let fx = try P1Fixture.make()
        try seedMessages(fx)
        try fx.list.upsertChatSummary(ChatSummary(
            roomID: "r1", displayName: "Alice", lastMessageID: "m2", lastMessagePreview: "other",
            lastMessageAt: Date(timeIntervalSince1970: 200)
        ))
        let realtime = makeRealtime(fx)

        realtime.handleMessageUpdateEvent(editedEvent(messageID: "m2", content: "other v2"))

        let cached = try fx.messageCache.loadMessages(roomID: "r1").first { $0.id == "m2" }
        XCTAssertEqual(cached?.content, "other v2")
        XCTAssertEqual(cached?.isEdited, true)
        XCTAssertEqual(fx.list.chats.first?.lastMessagePreview, "other v2")
    }

    func testEditedEventWithBlankContentOrMissingIDsIsIgnored() async throws {
        let fx = try P1Fixture.make()
        try seedMessages(fx)
        let realtime = makeRealtime(fx)

        realtime.handleMessageUpdateEvent(editedEvent(content: "   "))
        realtime.handleMessageUpdateEvent(editedEvent(content: nil))
        realtime.handleMessageUpdateEvent(editedEvent(messageID: ""))

        let cached = try fx.messageCache.loadMessages(roomID: "r1")
        XCTAssertEqual(cached.map(\.content), ["old body", "other"])
        XCTAssertEqual(cached.map(\.isEdited), [false, false])
    }

    func testEditedEventWithoutTimestampStillMarksEdited() async throws {
        let fx = try P1Fixture.make()
        try seedMessages(fx)
        let realtime = makeRealtime(fx)
        realtime.handleMessageUpdateEvent(editedEvent(editedAt: nil))
        let cached = try fx.messageCache.loadMessages(roomID: "r1").first { $0.id == "m1" }
        XCTAssertEqual(cached?.isEdited, true)
        XCTAssertNil(cached?.editedAt)
    }

    func testDeletedUpdateStillWorksWithAndWithoutUpdateType() async throws {
        let fx = try P1Fixture.make()
        try seedMessages(fx)
        let realtime = makeRealtime(fx)

        realtime.handleMessageUpdateEvent(WebSocketServerEvent(type: "message_update", fields: [
            "room_id": .string("r1"), "message_id": .string("m1"), "is_deleted": .bool(true),
        ]))
        realtime.handleMessageUpdateEvent(WebSocketServerEvent(type: "message_update", fields: [
            "room_id": .string("r1"), "message_id": .string("m2"), "is_deleted": .bool(true),
            "update_type": .string("deleted"),
        ]))

        let cached = try fx.messageCache.loadMessages(roomID: "r1")
        XCTAssertEqual(cached.map(\.isDeleted), [true, true])
    }

    func testAdminRecallEventMarksMessageAndSurvivesCacheReload() async throws {
        let fx = try P1Fixture.make { request in
            request.httpMethod == "GET" ? (200, "[]") : (200, "{}")
        }
        try seedMessages(fx)
        let realtime = makeRealtime(fx)

        realtime.handleMessageUpdateEvent(WebSocketServerEvent(type: "message_update", fields: [
            "room_id": .string("r1"), "message_id": .string("m1"), "is_deleted": .bool(true),
            "update_type": .string("deleted"), "recalled_by_admin": .bool(true), "recalled_by": .string("admin-1"),
        ]))
        // 自撤：recalled_by_admin=false；旧版事件缺字段：按 false。
        realtime.handleMessageUpdateEvent(WebSocketServerEvent(type: "message_update", fields: [
            "room_id": .string("r1"), "message_id": .string("m2"), "is_deleted": .bool(true),
            "update_type": .string("deleted"), "recalled_by_admin": .bool(false),
        ]))

        let detail = ChatDetailController(api: fx.chatAPI, messageCacheStore: fx.messageCache)
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        let recalled = try XCTUnwrap(detail.messages.first { $0.id == "m1" })
        XCTAssertTrue(recalled.isDeleted)
        XCTAssertTrue(recalled.recalledByAdmin, "管理员撤回标记随缓存持久化")
        let selfRecalled = try XCTUnwrap(detail.messages.first { $0.id == "m2" })
        XCTAssertTrue(selfRecalled.isDeleted)
        XCTAssertFalse(selfRecalled.recalledByAdmin)
    }

    func testDeletedEventWithoutRecalledFieldDefaultsToNotRecalledByAdmin() async throws {
        let fx = try P1Fixture.make { request in
            request.httpMethod == "GET" ? (200, "[]") : (200, "{}")
        }
        try seedMessages(fx)
        let realtime = makeRealtime(fx)
        realtime.handleMessageUpdateEvent(WebSocketServerEvent(type: "message_update", fields: [
            "room_id": .string("r1"), "message_id": .string("m1"), "update_type": .string("deleted"),
        ]))
        let detail = ChatDetailController(api: fx.chatAPI, messageCacheStore: fx.messageCache)
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        let message = try XCTUnwrap(detail.messages.first { $0.id == "m1" })
        XCTAssertTrue(message.isDeleted)
        XCTAssertFalse(message.recalledByAdmin)
    }

    func testAdminRecallKeepsFlagAfterServerResponseAndRollsBackOnForbidden() async throws {
        let failBox = FailureFlag()
        let fx = try P1Fixture.make { request in
            if request.httpMethod == "GET" { return (200, "[]") }
            if failBox.value { return (403, #"{"code":40301,"message":"管理员不能撤回群主的消息"}"#) }
            return (200, #"{"id":"m1","room_id":"r1","sender_id":"u2","content":"","is_deleted":true}"#)
        }
        try seedMessages(fx)
        let detail = ChatDetailController(api: fx.chatAPI, messageCacheStore: fx.messageCache)
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        failBox.value = true
        do {
            try await detail.deleteMessage(messageID: "m1", recalledByAdmin: true, token: "t")
            XCTFail("expected failure")
        } catch is NetworkFailure {}
        let rolledBack = try XCTUnwrap(detail.messages.first { $0.id == "m1" })
        XCTAssertFalse(rolledBack.isDeleted, "403 回滚乐观更新")
        XCTAssertFalse(rolledBack.recalledByAdmin)
        XCTAssertEqual(detail.errorMessage, RedCodeL10n.string("group_recall_owner_forbidden"))

        failBox.value = false
        try await detail.deleteMessage(messageID: "m1", recalledByAdmin: true, token: "t")
        let recalled = try XCTUnwrap(detail.messages.first { $0.id == "m1" })
        XCTAssertTrue(recalled.isDeleted)
        XCTAssertTrue(recalled.recalledByAdmin, "服务端响应不带标记时保留本地的管理员撤回标记")
    }

    func testEditedFlagSurvivesDetailReloadFromCache() async throws {
        let fx = try P1Fixture.make { request in
            request.httpMethod == "GET" ? (200, "[]") : (200, "{}")
        }
        try seedMessages(fx)
        let first = ChatDetailController(api: fx.chatAPI, messageCacheStore: fx.messageCache)
        try await first.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        try first.applyMessageEdit(messageID: "m1", content: "persisted", editedAt: Date(timeIntervalSince1970: 500))

        let second = ChatDetailController(api: fx.chatAPI, messageCacheStore: fx.messageCache)
        try await second.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        let message = try XCTUnwrap(second.messages.first { $0.id == "m1" })
        XCTAssertEqual(message.content, "persisted")
        XCTAssertTrue(message.isEdited)
        XCTAssertEqual(message.editedAt, Date(timeIntervalSince1970: 500))
    }

    func testEditReplacesTextPartAndLeavesAttachmentPartsAlone() {
        let attachment = ChatMessageAttachment(key: "k", name: "a.png")
        let message = ChatMessage(
            id: "m", roomID: "r", senderID: "u", senderName: "U", content: "caption",
            timestamp: Date(timeIntervalSince1970: 1),
            parts: [
                ChatMessagePart(position: 0, partType: .text, text: "caption"),
                ChatMessagePart(position: 1, partType: .image, attachment: attachment),
            ]
        )
        let edited = message.replacingEdited(content: "caption v2", editedAt: nil)
        XCTAssertEqual(edited.parts[0].text, "caption v2")
        XCTAssertEqual(edited.parts[1].attachment, attachment)
        XCTAssertTrue(edited.isEdited)
    }

    func testHistoryClearedEventKeepsRoomAndEmptiesCacheAndActiveDetail() async throws {
        let fx = try P1Fixture.make { request in
            request.httpMethod == "GET" ? (200, "[]") : (200, "{}")
        }
        try seedMessages(fx)
        try fx.list.upsertChatSummary(ChatSummary(
            roomID: "r1", displayName: "Alice", unreadCount: 2, lastMessageID: "m2", lastMessagePreview: "other",
            lastMessageAt: Date(timeIntervalSince1970: 200)
        ))
        let detail = ChatDetailController(api: fx.chatAPI, messageCacheStore: fx.messageCache)
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        XCTAssertEqual(detail.messages.count, 2)
        let realtime = makeRealtime(fx)
        await realtime.attachDetailController(detail, roomID: "r1")

        realtime.handleHistoryClearedEvent(WebSocketServerEvent(type: "room_history_cleared", fields: [
            "room_id": .string("r1"),
        ]))

        XCTAssertTrue(detail.messages.isEmpty)
        XCTAssertTrue(try fx.messageCache.loadMessages(roomID: "r1").isEmpty)
        let chat = try XCTUnwrap(fx.list.chats.first { $0.roomID == "r1" })
        XCTAssertEqual(chat.lastMessagePreview, "")
        XCTAssertEqual(chat.unreadCount, 0)
    }

    func testDetailHistoryClearedClearsCacheEvenAfterLeavingRoom() async throws {
        let fx = try P1Fixture.make { request in
            request.httpMethod == "GET" ? (200, "[]") : (200, "{}")
        }
        try seedMessages(fx)
        let detail = ChatDetailController(api: fx.chatAPI, messageCacheStore: fx.messageCache)
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        detail.leaveRoom()  // 进入聊天信息页时详情页会 disappear

        try detail.applyHistoryCleared(roomID: "r1")

        XCTAssertTrue(try fx.messageCache.loadMessages(roomID: "r1").isEmpty)
        XCTAssertTrue(detail.messages.isEmpty)
    }
}

// MARK: - 清空聊天记录

@MainActor
final class ChatConversationControllerTests: XCTestCase {
    private func runtime(_ mode: String = "persist") -> MessageRuntimeSettings {
        MessageRuntimeSettings(serverStorageMode: mode)
    }

    func testPolicyMatchesAndroidRules() {
        let persist = runtime()
        XCTAssertTrue(ChatClearHistoryPolicy.isAllowed(roomType: .privateChat, runtime: persist, currentUserID: "u1", ownerID: nil))
        XCTAssertFalse(ChatClearHistoryPolicy.isAllowed(roomType: .privateChat, runtime: runtime("relay_only"), currentUserID: "u1", ownerID: nil))
        XCTAssertFalse(ChatClearHistoryPolicy.isAllowed(roomType: .privateChat, runtime: nil, currentUserID: "u1", ownerID: nil))
        XCTAssertTrue(ChatClearHistoryPolicy.isAllowed(roomType: .group, runtime: persist, currentUserID: "u1", ownerID: "u1"))
        XCTAssertFalse(ChatClearHistoryPolicy.isAllowed(roomType: .group, runtime: persist, currentUserID: "u1", ownerID: "u2"))
        XCTAssertFalse(ChatClearHistoryPolicy.isAllowed(roomType: .group, runtime: persist, currentUserID: "", ownerID: ""))
        XCTAssertFalse(ChatClearHistoryPolicy.isAllowed(roomType: .favorite, runtime: persist, currentUserID: "u1", ownerID: "u1"))
    }

    private func makeController(
        fixture fx: P1Fixture,
        runtime: MessageRuntimeSettings?,
        onCleared: @escaping @MainActor () throws -> Void = {}
    ) -> ChatConversationController {
        ChatConversationController(
            roomID: "r1", roomType: .privateChat, currentUserID: "u1",
            api: fx.conversation,
            loadRuntime: { runtime },
            onHistoryCleared: onCleared
        )
    }

    func testRefreshPermissionEnablesClearOnlyWhenServerPersists() async throws {
        let fx = try P1Fixture.make()
        let allowed = makeController(fixture: fx, runtime: runtime())
        await allowed.refreshPermission()
        XCTAssertTrue(allowed.canClearHistory)

        let relay = makeController(fixture: fx, runtime: runtime("relay_only"))
        await relay.refreshPermission()
        XCTAssertFalse(relay.canClearHistory)
    }

    func testClearHistorySendsDeleteThenRunsLocalCleanup() async throws {
        let fx = try P1Fixture.make { _ in (200, #"{"room_id":"r1","deleted_count":3}"#) }
        var cleaned = false
        let controller = makeController(fixture: fx, runtime: runtime()) { cleaned = true }

        let ok = await controller.clearHistory(token: "tok")

        XCTAssertTrue(ok)
        XCTAssertTrue(cleaned)
        XCTAssertTrue(controller.didClearHistory)
        XCTAssertNil(controller.errorMessage)
        XCTAssertFalse(controller.isClearing)
        let calls = await fx.transport.summary()
        XCTAssertEqual(calls, ["DELETE /rooms/r1/messages"])
    }

    func testClearHistoryRefusedWhenRelayOnlyAndSendsNothing() async throws {
        let fx = try P1Fixture.make()
        var cleaned = false
        let controller = makeController(fixture: fx, runtime: runtime("relay_only")) { cleaned = true }

        let ok = await controller.clearHistory(token: "tok")

        XCTAssertFalse(ok)
        XCTAssertFalse(cleaned)
        XCTAssertNotNil(controller.errorMessage)
        let calls = await fx.transport.summary()
        XCTAssertTrue(calls.isEmpty)
    }

    func testClearHistoryServerFailureKeepsLocalDataAndShowsServerMessage() async throws {
        let fx = try P1Fixture.make { _ in (403, #"{"message":"没有权限"}"#) }
        var cleaned = false
        let controller = makeController(fixture: fx, runtime: runtime()) { cleaned = true }

        let ok = await controller.clearHistory(token: "tok")

        XCTAssertFalse(ok)
        XCTAssertFalse(cleaned)
        XCTAssertFalse(controller.didClearHistory)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_forbidden"))
        XCTAssertFalse(controller.canClearHistory)
    }

    func testClearHistoryWithoutAPIFailsSafely() async throws {
        let controller = ChatConversationController(
            roomID: "r1", roomType: .privateChat, currentUserID: "u1", api: nil,
            loadRuntime: { MessageRuntimeSettings() }, onHistoryCleared: {}
        )
        let ok = await controller.clearHistory(token: "tok")
        XCTAssertFalse(ok)
        XCTAssertNotNil(controller.errorMessage)
    }
}

// MARK: - E2EE 隐藏

@MainActor
final class ChatE2eeHiddenActionsTests: XCTestCase {
    func testEditAndForwardHiddenInEndToEndEncryptedChats() {
        let message = ChatMessage(
            id: "m1", roomID: "r1", senderID: "u1", senderName: "Me", content: "secret",
            timestamp: Date(timeIntervalSince1970: 1)
        )
        let plain = MessageActionsController(api: UnavailableChatActionsAPI(), isEndToEndEncrypted: { false })
        let e2ee = MessageActionsController(api: UnavailableChatActionsAPI(), isEndToEndEncrypted: { true })

        XCTAssertTrue(plain.canEdit(message, currentUserID: "u1"))
        XCTAssertFalse(e2ee.canEdit(message, currentUserID: "u1"))
        XCTAssertFalse(e2ee.canForward(message))

        let ids = MessageSheetActionBuilder.actionIDs(.init(
            message: message, currentUserID: "u1", isGroup: false, isFavorited: false,
            canEdit: e2ee.canEdit(message, currentUserID: "u1"), canForward: e2ee.canForward(message),
            canFavorite: false, canTranslate: false, canCopy: true
        ))
        XCTAssertFalse(ids.contains("edit"))
        XCTAssertFalse(ids.contains("forward"))
    }
}
