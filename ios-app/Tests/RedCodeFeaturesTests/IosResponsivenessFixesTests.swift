import Foundation
import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

private final class TouchToken {}

private actor ResponsivenessChatAPI: ChatAPIService {
    var chats: [ChatSummary] = []
    var messagesByRoom: [String: [ChatMessage]] = [:]
    var failNextFetch = false
    private(set) var fetchCount = 0
    private(set) var loadedRooms: [String] = []
    private var holdNextFetchChats = false
    private var fetchChatsGate: CheckedContinuation<Void, Never>?
    private var holdRooms: Set<String> = []
    private var roomGates: [String: CheckedContinuation<Void, Never>] = [:]

    func setChats(_ items: [ChatSummary]) { chats = items }
    func setMessages(_ items: [ChatMessage], for roomID: String) { messagesByRoom[roomID] = items }
    func setFailNextFetch(_ flag: Bool) { failNextFetch = flag }
    func holdFetchChats() { holdNextFetchChats = true }
    func isHoldingFetchChats() -> Bool { fetchChatsGate != nil }
    func releaseFetchChats() {
        fetchChatsGate?.resume()
        fetchChatsGate = nil
    }
    func holdLoad(for roomID: String) { holdRooms.insert(roomID) }
    func releaseLoad(for roomID: String) {
        roomGates.removeValue(forKey: roomID)?.resume()
    }

    func fetchChats(token: String) async throws -> [ChatSummary] {
        fetchCount += 1
        if holdNextFetchChats {
            holdNextFetchChats = false
            await withCheckedContinuation { fetchChatsGate = $0 }
        }
        if failNextFetch {
            failNextFetch = false
            throw RedCodeError.network("offline")
        }
        return chats
    }

    func loadMessages(roomID: String, token: String, limit: Int, beforeID: String?, sinceID: String?) async throws -> [ChatMessage] {
        loadedRooms.append(roomID)
        if holdRooms.remove(roomID) != nil {
            await withCheckedContinuation { roomGates[roomID] = $0 }
        }
        return Array((messagesByRoom[roomID] ?? []).suffix(limit))
    }

    func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, token: String) async throws -> ChatMessage {
        ChatMessage(id: "s", roomID: roomID, senderID: "me", senderName: "me", content: content, timestamp: Date())
    }
    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {}
    func deleteChat(roomID: String, token: String) async throws {}
    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage {
        ChatMessage(id: messageID, roomID: roomID, senderID: "me", senderName: "me", content: "", timestamp: Date(), isDeleted: true)
    }
    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {}
    func addMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func removeMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] { [] }
}

private actor CountingSocket: ChatWebSocketService {
    var statusValue: WebSocketConnectionStatus = .disconnected
    var connIDValue: String?
    private(set) var snapshotCalls = 0

    func setState(status: WebSocketConnectionStatus, connID: String?) {
        statusValue = status
        connIDValue = connID
    }
    func resetSnapshotCalls() { snapshotCalls = 0 }

    func connect(accessToken: String?) async throws {}
    func disconnect() async {}
    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {}
    func eventStream() async -> AsyncStream<WebSocketServerEvent> { AsyncStream { $0.finish() } }
    func snapshot() async -> WebSocketClientSnapshot {
        snapshotCalls += 1
        return WebSocketClientSnapshot(status: statusValue, connectionID: connIDValue)
    }
}

@MainActor
private func waitFor(
    _ condition: @MainActor () async -> Bool,
    timeoutMs: Int = 1500,
    file: StaticString = #filePath,
    line: UInt = #line
) async {
    let deadline = Date().addingTimeInterval(Double(timeoutMs) / 1000)
    while Date() < deadline {
        if await condition() { return }
        try? await Task.sleep(nanoseconds: 5_000_000)
    }
    XCTFail("condition timed out after \(timeoutMs)ms", file: file, line: line)
}

@MainActor
final class IosResponsivenessFixesTests: XCTestCase {
    // MARK: - V4TabFollowModel 浮层底栏按压防吞点击

    func testOverlayTouchDefersSettleEndUntilReleasedAndDrained() async {
        let model = V4TabFollowModel(position: 0)
        model.settleDrainDelay = 0.04
        let touch = TouchToken()
        let touchID = ObjectIdentifier(touch)

        model.beginMoving()
        model.beginOverlayTouch(touchID)
        model.endMovingAfterSettle(delay: 0.03)

        try? await Task.sleep(nanoseconds: 70_000_000)
        XCTAssertTrue(model.isMoving, "手指仍按在浮层底栏上时，不能拆掉浮层吞点击")

        model.endOverlayTouch(touchID)
        XCTAssertTrue(model.isMoving, "抬手后仍留短暂缓冲给 SwiftUI Button 派发")

        await waitFor { !model.isMoving }
        XCTAssertFalse(model.isMoving)
    }

    func testNewMoveCancelsDeferredDrainAfterTouchEnd() async {
        let model = V4TabFollowModel(position: 0)
        model.settleDrainDelay = 0.05
        let touch = TouchToken()
        let touchID = ObjectIdentifier(touch)

        model.beginMoving()
        model.beginOverlayTouch(touchID)
        model.endMovingAfterSettle(delay: 0.02)
        try? await Task.sleep(nanoseconds: 50_000_000)

        model.endOverlayTouch(touchID)
        model.beginMoving()
        try? await Task.sleep(nanoseconds: 90_000_000)
        XCTAssertTrue(model.isMoving, "新一次切换启动后，旧的收尾缓冲不得提前关闭浮层")
    }

    func testFinishMovingForPushClearsDeferredOverlayImmediately() async {
        let model = V4TabFollowModel(position: 1)
        let touch = TouchToken()
        model.beginMoving()
        model.beginOverlayTouch(ObjectIdentifier(touch))
        model.endMovingAfterSettle(delay: 0.02)
        try? await Task.sleep(nanoseconds: 50_000_000)

        V4TabFollowModel.finishAllForPush()
        XCTAssertFalse(model.isMoving)
        XCTAssertFalse(model.hasActiveOverlayTouch)
    }

    // MARK: - 重连风暴去重

    func testSameConnIDSkipsDuplicateForegroundAndReconnectResync() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let api = ResponsivenessChatAPI()
        let socket = CountingSocket()
        let list = ChatListController(api: api, cacheStore: GRDBChatSummaryCacheStore(database: db))
        let cache = GRDBMessageCacheStore(database: db)
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: cache)
        var socialRefreshes = 0
        realtime.friendRequestUpdateHandler = { socialRefreshes += 1 }
        await socket.setState(status: .authenticated, connID: "conn-1")
        await realtime.start(token: "t", currentUserID: "me")

        await realtime.handle(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("conn-1")]))
        await realtime.updatePresence(foreground: false)
        await realtime.updatePresence(foreground: true)
        await waitFor { await api.fetchCount == 1 }
        await waitFor { socialRefreshes == 1 }

        // 模拟事件循环里迟到的同一连接 authed 事件：不应再刷第二遍 /chats 与好友列表。
        await realtime.handle(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("conn-1")]))
        try? await Task.sleep(nanoseconds: 80_000_000)
        let fetchesAfterSameConn = await api.fetchCount
        XCTAssertEqual(fetchesAfterSameConn, 1)
        XCTAssertEqual(socialRefreshes, 1)

        // 真正的断线重连（新 conn_id）必须再次补拉。
        await socket.setState(status: .authenticated, connID: "conn-2")
        await realtime.handle(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("conn-2")]))
        await waitFor { await api.fetchCount == 2 }
        await waitFor { socialRefreshes == 2 }
        await realtime.stop()
    }

    func testOfflineForegroundFollowedByAuthedStillResyncs() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let api = ResponsivenessChatAPI()
        let socket = CountingSocket()
        let list = ChatListController(api: api, cacheStore: GRDBChatSummaryCacheStore(database: db))
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: GRDBMessageCacheStore(database: db))
        await realtime.start(token: "t", currentUserID: "me")
        await realtime.handle(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("conn-1")]))

        await socket.setState(status: .disconnected, connID: nil)
        await realtime.updatePresence(foreground: false)
        await realtime.updatePresence(foreground: true)
        await waitFor { await api.fetchCount == 1 }

        await socket.setState(status: .authenticated, connID: "conn-2")
        await realtime.handle(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("conn-2")]))
        await waitFor { await api.fetchCount == 2 }
        await realtime.stop()
    }

    func testFailedForegroundResyncAllowsReconnectRetryOnSameConn() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let api = ResponsivenessChatAPI()
        let socket = CountingSocket()
        let list = ChatListController(api: api, cacheStore: GRDBChatSummaryCacheStore(database: db))
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: GRDBMessageCacheStore(database: db))
        await socket.setState(status: .authenticated, connID: "conn-1")
        await realtime.start(token: "t", currentUserID: "me")
        await realtime.handle(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("conn-1")]))

        await api.setFailNextFetch(true)
        await realtime.updatePresence(foreground: false)
        await realtime.updatePresence(foreground: true)
        await waitFor { await api.fetchCount == 1 }

        await realtime.handle(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("conn-1")]))
        await waitFor { await api.fetchCount == 2 }
        await realtime.stop()
    }

    func testConcurrentForegroundAndAuthedCoalescesIntoSingleResync() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let api = ResponsivenessChatAPI()
        let socket = CountingSocket()
        let list = ChatListController(api: api, cacheStore: GRDBChatSummaryCacheStore(database: db))
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: GRDBMessageCacheStore(database: db))
        await realtime.start(token: "t", currentUserID: "me")
        await realtime.handle(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("conn-1")]))

        // 回前台瞬间 WS 尚在 connecting（connID == nil），foreground 刚发出 /chats 尚在途时 authed(conn-2) 到达：
        // 应合并为本次在途请求，不再紧跟着刷第二遍 /chats。
        await socket.setState(status: .connecting, connID: nil)
        await api.holdFetchChats()
        await realtime.updatePresence(foreground: false)
        await realtime.updatePresence(foreground: true)
        await waitFor { await api.isHoldingFetchChats() }

        await socket.setState(status: .authenticated, connID: "conn-2")
        await realtime.handle(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("conn-2")]))
        await api.releaseFetchChats()

        try? await Task.sleep(nanoseconds: 100_000_000)
        let fetches = await api.fetchCount
        XCTAssertEqual(fetches, 1)
        await realtime.stop()
    }

    func testConcurrentForegroundFailureStillRetriesAbsorbedAuthed() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let api = ResponsivenessChatAPI()
        let socket = CountingSocket()
        let list = ChatListController(api: api, cacheStore: GRDBChatSummaryCacheStore(database: db))
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: GRDBMessageCacheStore(database: db))
        await realtime.start(token: "t", currentUserID: "me")
        await realtime.handle(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("conn-1")]))

        await socket.setState(status: .connecting, connID: nil)
        await api.holdFetchChats()
        await api.setFailNextFetch(true)
        await realtime.updatePresence(foreground: false)
        await realtime.updatePresence(foreground: true)
        await waitFor { await api.isHoldingFetchChats() }

        await socket.setState(status: .authenticated, connID: "conn-2")
        await realtime.handle(WebSocketServerEvent(type: "authed", fields: ["conn_id": .string("conn-2")]))
        await api.releaseFetchChats()

        // 在途的 foreground 请求失败后，被吸收的 reconnect 必须立刻自动补拉。
        await waitFor { await api.fetchCount == 2 }
        await realtime.stop()
    }

    func testJoinedBurstSkipsSnapshotAndSummarizesLog() async throws {
        let memory = MemoryLogSink()
        AppLog.install(memory)
        defer { AppLog.install(nil) }
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let api = ResponsivenessChatAPI()
        let socket = CountingSocket()
        let list = ChatListController(api: api, cacheStore: GRDBChatSummaryCacheStore(database: db))
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: GRDBMessageCacheStore(database: db))
        await realtime.start(token: "t", currentUserID: "me")
        await socket.resetSnapshotCalls()

        for i in 0..<50 {
            await realtime.handle(WebSocketServerEvent(type: "joined", fields: ["room_id": .string("room-\(i)")]))
        }
        let snaps = await socket.snapshotCalls
        XCTAssertEqual(snaps, 0, "批量 joined 不应逐条跨 actor 拉取 snapshot")
        XCTAssertNil(ChatRealtimeController.eventLogLine(WebSocketServerEvent(type: "joined", fields: ["room_id": .string("r1")])))
        XCTAssertNil(ChatRealtimeController.eventLogLine(WebSocketServerEvent(type: "left", fields: ["room_id": .string("r1")])))

        await waitFor {
            memory.records.contains { $0.tag == "realtime" && $0.message == "event joined batch=50" }
        }
        let joinedLogs = memory.records.filter { $0.tag == "realtime" && $0.message.contains("event joined") }
        XCTAssertEqual(joinedLogs.count, 1)
        await realtime.stop()
    }

    // MARK: - 顶部会话消息预热与 listRoomIDs DISTINCT 查询

    func testPrewarmTopChatsSkipsCachedAndActiveAndMergesLiveMessages() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let cache = GRDBMessageCacheStore(database: db)
        let api = ResponsivenessChatAPI()
        let list = ChatListController(api: api, cacheStore: GRDBChatSummaryCacheStore(database: db))
        let realtime = ChatRealtimeController(webSocket: CountingSocket(), listController: list, messageCacheStore: cache)
        realtime.prewarmDelay = 0
        realtime.prewarmLimit = 2
        realtime.prewarmConcurrency = 2

        let base = Date(timeIntervalSince1970: 1_000)
        let rCached = ChatSummary(roomID: "r-cached", displayName: "Cached", roomType: .privateChat, lastMessageAt: base.addingTimeInterval(40))
        let rActive = ChatSummary(roomID: "r-active", displayName: "Active", roomType: .privateChat, lastMessageAt: base.addingTimeInterval(30))
        let r1 = ChatSummary(roomID: "r1", displayName: "One", roomType: .privateChat, lastMessageAt: base.addingTimeInterval(20))
        let r2 = ChatSummary(roomID: "r2", displayName: "Two", roomType: .privateChat, lastMessageAt: base.addingTimeInterval(10))
        let r3 = ChatSummary(roomID: "r3", displayName: "Three", roomType: .privateChat, lastMessageAt: base)

        try cache.saveMessages(roomID: "r-cached", messages: [
            ChatMessage(id: "c1", roomID: "r-cached", senderID: "u2", senderName: "u2", content: "cached", timestamp: base).cacheDraft
        ])
        await api.setChats([rCached, rActive, r1, r2, r3])
        await api.setMessages([ChatMessage(id: "m1", roomID: "r1", senderID: "u2", senderName: "u2", content: "hi 1", timestamp: base)], for: "r1")
        await api.setMessages([ChatMessage(id: "m2", roomID: "r2", senderID: "u2", senderName: "u2", content: "hi 2", timestamp: base)], for: "r2")
        await api.setMessages([ChatMessage(id: "m3", roomID: "r3", senderID: "u2", senderName: "u2", content: "hi 3", timestamp: base)], for: "r3")
        await api.holdLoad(for: "r1")

        let activeDetail = ChatDetailController(api: api, messageCacheStore: cache)
        await realtime.start(token: "t", currentUserID: "me")
        await realtime.attachDetailController(activeDetail, roomID: "r-active")
        try await list.refreshChats(token: "t")
        realtime.scheduleMessageCachePrewarm()

        await waitFor {
            let rooms = await api.loadedRooms
            return rooms.contains("r1") && rooms.contains("r2")
        }
        // 预热在途时收到一条实时消息写入 r1：合并时不能覆盖掉实时消息。
        try cache.saveMessages(roomID: "r1", messages: [
            ChatMessage(id: "live-1", roomID: "r1", senderID: "u2", senderName: "u2", content: "live", timestamp: base.addingTimeInterval(5)).cacheDraft
        ])
        await api.releaseLoad(for: "r1")

        await waitFor {
            let ids = (try? cache.loadMessages(roomID: "r1").map(\.id)) ?? []
            return ids.contains("m1") && ids.contains("live-1")
        }
        await waitFor {
            ((try? cache.loadMessages(roomID: "r2").map(\.id)) ?? []) == ["m2"]
        }
        let loaded = await api.loadedRooms
        XCTAssertFalse(loaded.contains("r-cached"))
        XCTAssertFalse(loaded.contains("r-active"))
        XCTAssertFalse(loaded.contains("r3"), "超过 prewarmLimit 的房间不预热")
        XCTAssertEqual(try cache.listRoomIDs(), ["r-cached", "r1", "r2"])
        await realtime.stop()
    }
}
