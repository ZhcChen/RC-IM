import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 018 T026：共享 `ChatDetailController` / `ChatRealtimeController` 的已读上报闸门、更早历史分页（`before_id`）
/// 与缺口补拉（`since_id` 多页）。默认（iOS 不设闸门、不开补拉）行为与之前一致也在这里锁住。
@MainActor
final class ChatHistorySyncTests: XCTestCase {
    private let room = "r1"
    private let base = Date(timeIntervalSince1970: 1_800_000_000)

    private func peer(_ index: Int) -> ChatMessage {
        ChatMessage(id: String(format: "m%03d", index), roomID: room, senderID: "peer", senderName: "peer",
                    content: "msg \(index)", status: .sent, timestamp: base.addingTimeInterval(Double(index)))
    }

    private func makeCache() throws -> (GRDBMessageCacheStore, RedCodeDatabase) {
        let database = try RedCodeDatabase.makeDatabase(inMemory: true)
        return (GRDBMessageCacheStore(database: database), database)
    }

    // MARK: 纯规则

    func testCursorAndPagingRules() {
        let messages = [peer(1), peer(2), ChatMessage(id: "local-x", roomID: room, senderID: "me", senderName: "me", content: "p", timestamp: base.addingTimeInterval(9))]
        XCTAssertEqual(ChatHistorySync.cursor(in: messages)?.id, "m002", "游标跳过本地 pending")
        XCTAssertEqual(ChatHistorySync.beforeID(in: [ChatMessage(id: "local-y", roomID: room, senderID: "me", senderName: "me", content: "p", timestamp: base)] + messages), "m001")
        let full = (1 ... 50).reversed().map { peer($0) }
        XCTAssertEqual(ChatHistorySync.nextCursor(after: full)?.id, "m050", "按时间取最新，不依赖返回顺序")
        XCTAssertTrue(ChatHistorySync.shouldContinueCatchUp(page: full, previousCursorID: "m000"))
        XCTAssertFalse(ChatHistorySync.shouldContinueCatchUp(page: full, previousCursorID: "m050"), "游标不前进即停")
        XCTAssertFalse(ChatHistorySync.shouldContinueCatchUp(page: Array(full.prefix(10)), previousCursorID: "m000"), "不满页即追平")
        XCTAssertNil(ChatHistorySync.nextCursor(after: []))
        XCTAssertTrue(ChatHistorySync.hasMoreOlder(pageCount: 50, added: 50))
        XCTAssertFalse(ChatHistorySync.hasMoreOlder(pageCount: 30, added: 30), "不满页即到头")
        XCTAssertFalse(ChatHistorySync.hasMoreOlder(pageCount: 50, added: 0), "服务端不认识 before_id 时回退最新页")
        XCTAssertEqual(ChatHistorySync.pageSize, 50)
        XCTAssertEqual(ChatHistorySync.maxCatchUpPages, 10)
    }

    // MARK: 已读闸门

    func testDefaultWithoutGateReportsOnEnterAndNeverCallsSinceOrBefore() async throws {
        let server = HistoryFakeServer(messages: (1 ... 60).map { peer($0) })
        let (cache, _) = try makeCache()
        try cache.saveMessages(roomID: room, messages: (1 ... 5).map { peer($0).cacheDraft })
        let controller = ChatDetailController(api: server, messageCacheStore: cache)
        XCTAssertNil(controller.readReportGate)
        XCTAssertFalse(controller.fillsHistoryGaps)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertEqual(server.readReports, ["m060"], "未设闸门：进入即上报最新一条他人消息（iOS 行为不变）")
        XCTAssertTrue(server.loads.allSatisfy { $0.before == nil && $0.since == nil }, "未开补拉：不发 since_id / before_id")
        XCTAssertEqual(controller.olderMessages, [])
        XCTAssertEqual(controller.displayedMessages.map(\.id), controller.messages.map(\.id))
    }

    func testGateBlocksSharedReportOnEnterAndRealtimeKeepsListUnread() async throws {
        let server = HistoryFakeServer(messages: (1 ... 3).map { peer($0) })
        let (cache, database) = try makeCache()
        let list = ChatListController(api: server, cacheStore: GRDBChatSummaryCacheStore(database: database))
        try list.upsertChatSummary(ChatSummary(roomID: room, displayName: "Peer", roomType: .privateChat, unreadCount: 0))
        let controller = ChatDetailController(api: server, messageCacheStore: cache)
        var asked: [String?] = []
        var allow = false
        controller.readReportGate = { roomID, messageID in
            XCTAssertEqual(roomID, "r1")
            asked.append(messageID)
            return allow
        }
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertEqual(server.readReports, [], "闸门拦下：进入房间不上报")
        XCTAssertEqual(asked, ["m003"])

        let socket = HistoryFakeSocket()
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: cache)
        await realtime.start(token: "t", currentUserID: "me")
        await realtime.attachDetailController(controller, roomID: room)
        await socket.emit(messageEvent(peer(4)))
        try await waitUntil { controller.messages.last?.id == "m004" && list.chats.first?.unreadCount == 1 }
        // 让实时处理跑完（上报判定在合并之后）。
        try await Task.sleep(nanoseconds: 100_000_000)
        XCTAssertEqual(server.readReports, [], "闸门拦下：当前房间新消息不上报")
        XCTAssertEqual(list.chats.first?.unreadCount, 1, "闸门拦下：列表未读不被清零")

        allow = true
        await socket.emit(messageEvent(peer(5)))
        try await waitUntil { server.readReports == ["m005"] && list.chats.first?.unreadCount == 0 }
        await realtime.stop()
    }

    // MARK: 更早历史

    func testLoadOlderPagesWithBeforeIDKeepsThemOutOfCache() async throws {
        let server = HistoryFakeServer(messages: (1 ... 130).map { peer($0) })
        let (cache, _) = try makeCache()
        let controller = ChatDetailController(api: server, messageCacheStore: cache)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertEqual(controller.olderHistoryState, .more)
        XCTAssertEqual(controller.messages.count, 50)

        let added = await controller.loadOlderMessages(token: "t")
        XCTAssertEqual(added, 50)
        XCTAssertEqual(server.loads.last?.before, "m081")
        XCTAssertEqual(controller.displayedMessages.count, 100)
        XCTAssertEqual(controller.displayedMessages.first?.id, "m031")
        XCTAssertEqual(controller.messages.count, 50, "更早历史不并入最新页")
        XCTAssertEqual(try cache.loadMessages(roomID: room).count, 50, "更早历史不写缓存")
        XCTAssertNotNil(controller.message(withID: "m031"))

        _ = await controller.loadOlderMessages(token: "t")
        XCTAssertEqual(controller.displayedMessages.count, 130)
        XCTAssertEqual(controller.olderHistoryState, .exhausted, "不满页即到头")
        let afterEnd = await controller.loadOlderMessages(token: "t")
        XCTAssertNil(afterEnd, "到头后不再请求")
        let ids = controller.displayedMessages.map(\.id)
        XCTAssertEqual(ids, (1 ... 130).map { String(format: "m%03d", $0) })

        // 更早页里的消息也随实时撤回 / 跳转更新。
        try controller.applyMessageUpdate(messageID: "m002", isDeleted: true)
        XCTAssertEqual(controller.olderMessages.first { $0.id == "m002" }?.isDeleted, true)
        let outcome = await controller.jumpToMessage(messageID: "m010", token: "t")
        XCTAssertEqual(outcome, .scrolled("m010"), "已在更早页里：直接滚动，不拉 around_id")

        controller.leaveRoom()
        XCTAssertEqual(controller.olderMessages, [])
    }

    func testLoadOlderFailureMarksFailedAndRetries() async throws {
        let server = HistoryFakeServer(messages: (1 ... 80).map { peer($0) })
        let (cache, _) = try makeCache()
        let controller = ChatDetailController(api: server, messageCacheStore: cache)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.failBefore = true
        let failed = await controller.loadOlderMessages(token: "t")
        XCTAssertNil(failed)
        XCTAssertEqual(controller.olderHistoryState, .failed)
        server.failBefore = false
        let retried = await controller.loadOlderMessages(token: "t")
        XCTAssertEqual(retried, 30)
        XCTAssertEqual(controller.olderHistoryState, .exhausted)
    }

    // MARK: 缺口补拉

    func testCatchUpFillsGapAcrossPagesWithoutDuplicates() async throws {
        let server = HistoryFakeServer(messages: (1 ... 20).map { peer($0) })
        let (cache, _) = try makeCache()
        let controller = ChatDetailController(api: server, messageCacheStore: cache)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.append((21 ... 140).map { peer($0) })
        let outcome = await controller.catchUpMissedMessages(token: "t")
        XCTAssertEqual(outcome?.pages, 3)
        XCTAssertEqual(outcome?.applied, 120)
        XCTAssertEqual(outcome?.overflowed, false)
        XCTAssertEqual(server.loads.compactMap(\.since), ["m020", "m070", "m120"])
        XCTAssertEqual(controller.messages.map(\.id), (1 ... 140).map { String(format: "m%03d", $0) })
        XCTAssertEqual(controller.historySyncStats.catchUpRuns, 1)
        XCTAssertEqual(controller.historySyncStats.catchUpPages, 3)
    }

    func testCatchUpOverflowKeepsOnlyLatestWindow() async throws {
        let server = HistoryFakeServer(messages: (1 ... 10).map { peer($0) })
        let (cache, _) = try makeCache()
        let controller = ChatDetailController(api: server, messageCacheStore: cache)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.append((11 ... 200).map { peer($0) })
        let outcome = await controller.catchUpMissedMessages(token: "t", maxPages: 2)
        XCTAssertEqual(outcome?.overflowed, true)
        XCTAssertEqual(controller.messages.map(\.id), (151 ... 200).map { String(format: "m%03d", $0) }, "溢出：只保留最新一页，不带缺口展示")
        XCTAssertEqual(controller.olderHistoryState, .more, "更早的改由分页加载")
        XCTAssertEqual(controller.historySyncStats.catchUpOverflows, 1)
    }

    func testEnterRoomWithGapFillCatchesUpFromCachedCursor() async throws {
        let server = HistoryFakeServer(messages: (1 ... 120).map { peer($0) })
        let (cache, _) = try makeCache()
        try cache.saveMessages(roomID: room, messages: (1 ... 10).map { peer($0).cacheDraft })
        let controller = ChatDetailController(api: server, messageCacheStore: cache)
        controller.fillsHistoryGaps = true
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertEqual(server.loads.compactMap(\.since).first, "m010", "从缓存最新一条起补")
        XCTAssertEqual(controller.messages.map(\.id), (1 ... 120).map { String(format: "m%03d", $0) }, "缓存与最新页之间的缺口补齐")

        // 缓存游标已在最新页里：没有缺口，不补拉。
        let server2 = HistoryFakeServer(messages: (1 ... 60).map { peer($0) })
        let (cache2, _) = try makeCache()
        try cache2.saveMessages(roomID: room, messages: (1 ... 30).map { peer($0).cacheDraft })
        let controller2 = ChatDetailController(api: server2, messageCacheStore: cache2)
        controller2.fillsHistoryGaps = true
        try await controller2.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertTrue(server2.loads.allSatisfy { $0.since == nil })
    }

    func testRealtimeAuthedCatchesUpOnlyWhenGapFillEnabled() async throws {
        for enabled in [false, true] {
            let server = HistoryFakeServer(messages: (1 ... 20).map { peer($0) })
            let (cache, database) = try makeCache()
            let list = ChatListController(api: server, cacheStore: GRDBChatSummaryCacheStore(database: database))
            let controller = ChatDetailController(api: server, messageCacheStore: cache)
            controller.fillsHistoryGaps = enabled
            try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
            let socket = HistoryFakeSocket()
            let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: cache)
            await realtime.start(token: "t", currentUserID: "me")
            await realtime.attachDetailController(controller, roomID: room)
            // 断线期间对方发了 70 条（超过重连时重拉的 50 条）。
            server.append((21 ... 90).map { peer($0) })
            await socket.emit(WebSocketServerEvent(type: "authed"))
            if enabled {
                try await waitUntil { controller.messages.count == 90 }
                XCTAssertEqual(controller.messages.map(\.id), (1 ... 90).map { String(format: "m%03d", $0) })
                XCTAssertEqual(server.loads.compactMap(\.since).first, "m020", "从断线前最新一条起补")
            } else {
                try await waitUntil { controller.messages.contains { $0.id == "m090" } }
                XCTAssertTrue(server.loads.allSatisfy { $0.since == nil }, "未开补拉：只重拉最新一页（iOS 行为不变）")
                XCTAssertEqual(controller.messages.count, 70, "缺口保留（20 + 最新 50）")
            }
            await realtime.stop()
        }
    }

    // MARK: 工具

    private func messageEvent(_ message: ChatMessage) -> WebSocketServerEvent {
        WebSocketServerEvent(type: "message", fields: [
            "id": .string(message.id), "room_id": .string(room), "sender_id": .string(message.senderID),
            "sender_username": .string(message.senderName), "content": .string(message.content),
            "message_type": .string("text"), "created_at": .string(ISO8601DateFormatter().string(from: message.timestamp)),
        ])
    }

    private func waitUntil(timeout: TimeInterval = 3, _ condition: () async -> Bool) async throws {
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            if await condition() { return }
            try await Task.sleep(nanoseconds: 20_000_000)
        }
        XCTFail("条件未在 \(timeout)s 内满足")
    }
}

/// 服务端替身：按 before_id / since_id / 最新页返回消息，记录请求与已读上报。
private final class HistoryFakeServer: ChatAPIService, @unchecked Sendable {
    private let lock = NSLock()
    private var server: [ChatMessage]
    private var _loads: [(before: String?, since: String?)] = []
    private var _readReports: [String] = []
    private var _failBefore = false

    init(messages: [ChatMessage]) { server = messages }

    var loads: [(before: String?, since: String?)] { lock.withLock { _loads } }
    var readReports: [String] { lock.withLock { _readReports } }
    var failBefore: Bool {
        get { lock.withLock { _failBefore } }
        set { lock.withLock { _failBefore = newValue } }
    }

    func append(_ messages: [ChatMessage]) { lock.withLock { server.append(contentsOf: messages) } }

    func fetchChats(token: String) async throws -> [ChatSummary] { [] }

    func loadMessages(roomID: String, token: String, limit: Int, beforeID: String?, sinceID: String?) async throws -> [ChatMessage] {
        let (all, fail): ([ChatMessage], Bool) = lock.withLock {
            _loads.append((beforeID, sinceID))
            return (server.sorted { $0.timestamp < $1.timestamp }, _failBefore)
        }
        if let beforeID, let index = all.firstIndex(where: { $0.id == beforeID }) {
            if fail { throw NetworkFailure(kind: .offline, message: "offline") }
            return Array(all[max(0, index - limit) ..< index])
        }
        if let sinceID, let index = all.firstIndex(where: { $0.id == sinceID }) {
            return Array(all[(index + 1)...].prefix(limit))
        }
        return Array(all.suffix(limit))
    }

    func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .invalidResponse, message: "unused")
    }

    func sendRichMessage(roomID: String, content: String?, parts: [OutgoingMessagePart], quotedMessageID: String?, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .invalidResponse, message: "unused")
    }

    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {
        lock.withLock { _readReports.append(messageID) }
    }

    func deleteChat(roomID: String, token: String) async throws {}
    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage { throw NetworkFailure(kind: .notFound, message: "") }
    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {}
    func addMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func removeMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] { [] }
}

private actor HistoryFakeSocket: ChatWebSocketService {
    private let stream: AsyncStream<WebSocketServerEvent>
    private let continuation: AsyncStream<WebSocketServerEvent>.Continuation
    private var status: WebSocketConnectionStatus = .disconnected

    init() {
        var continuation: AsyncStream<WebSocketServerEvent>.Continuation!
        stream = AsyncStream { continuation = $0 }
        self.continuation = continuation
    }

    func connect(accessToken: String?) async throws { status = .authenticated }
    func disconnect() async { status = .disconnected }
    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {}
    func eventStream() async -> AsyncStream<WebSocketServerEvent> { stream }
    func snapshot() async -> WebSocketClientSnapshot { WebSocketClientSnapshot(status: status) }
    func emit(_ event: WebSocketServerEvent) { continuation.yield(event) }
}
