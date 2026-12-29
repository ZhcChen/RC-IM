import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

// 018 T092：撤回 / 管理员撤回 / 为对方删除 / 仅自己删除命中会话末条时，会话列表预览按 019 FR-010 更新。

/// 聊天接口替身：`fetchChats` 返回当前 `chats` 并计数（用来确认是否按服务端重取末条）。
private actor RecallChatAPI: ChatAPIService {
    var chats: [ChatSummary] = []
    private(set) var fetchCount = 0

    func setChats(_ list: [ChatSummary]) { chats = list }

    func fetchChats(token: String) async throws -> [ChatSummary] {
        fetchCount += 1
        return chats
    }
    func loadMessages(roomID: String, token: String, limit: Int, beforeID: String?, sinceID: String?) async throws -> [ChatMessage] { [] }
    func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, token: String) async throws -> ChatMessage {
        ChatMessage(id: "s", roomID: roomID, senderID: "u1", senderName: "me", content: content, timestamp: Date())
    }
    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {}
    func deleteChat(roomID: String, token: String) async throws {}
    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage {
        ChatMessage(id: messageID, roomID: roomID, senderID: "u1", senderName: "me", content: "", timestamp: Date(), isDeleted: true)
    }
    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {}
    func addMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func removeMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] { [] }
}

private struct RecallSilentSocket: ChatWebSocketService {
    func connect(accessToken: String?) async throws {}
    func disconnect() async {}
    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {}
    func eventStream() async -> AsyncStream<WebSocketServerEvent> { AsyncStream { $0.finish() } }
    func snapshot() async -> WebSocketClientSnapshot { WebSocketClientSnapshot(status: .disconnected) }
}

private func draft(_ id: String, content: String, at seconds: TimeInterval) -> RedCodeMessageDraft {
    RedCodeMessageDraft(id: id, roomID: "r1", senderID: "u2", senderName: "Bob", content: content,
                        timestamp: Date(timeIntervalSince1970: seconds))
}

private func recallEvent(_ messageID: String, reason: Int? = 1, admin: Bool = false) -> WebSocketServerEvent {
    var fields: [String: JSONValue] = [
        "room_id": .string("r1"), "message_id": .string(messageID), "is_deleted": .bool(true),
        "update_type": .string("deleted"),
    ]
    if let reason { fields["deleted_reason"] = .number(Double(reason)) }
    if admin { fields["recalled_by_admin"] = .bool(true) }
    return WebSocketServerEvent(type: "message_update", fields: fields)
}

@MainActor
final class ChatListRecallPreviewTests: XCTestCase {
    private var api: RecallChatAPI!
    private var list: ChatListController!
    private var summaryCache: GRDBChatSummaryCacheStore!
    private var cache: GRDBMessageCacheStore!
    private var realtime: ChatRealtimeController!

    private let lastAt = Date(timeIntervalSince1970: 200)
    /// 服务端重取后的会话（末条回退到上一条正常消息）。
    private var serverFallback: ChatSummary {
        ChatSummary(
            roomID: "r1", displayName: "Bob", lastMessageID: "m1",
            lastMessage: ChatMessagePreview(id: "m1", content: "previous", createdAt: Date(timeIntervalSince1970: 100),
                                            senderID: "u2", senderUsername: "bob"),
            lastMessagePreview: "previous", lastMessageAt: Date(timeIntervalSince1970: 100)
        )
    }

    override func setUp() async throws {
        api = RecallChatAPI()
        summaryCache = GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        list = ChatListController(api: api, cacheStore: summaryCache)
        cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        try cache.saveMessages(roomID: "r1", messages: [
            draft("m1", content: "previous", at: 100), draft("m2", content: "secreto", at: 200),
        ])
        try list.upsertChatSummary(ChatSummary(
            roomID: "r1", displayName: "Bob", lastMessageID: "m2",
            lastMessage: ChatMessagePreview(id: "m2", content: "secreto", createdAt: lastAt, senderID: "u2", senderUsername: "bob"),
            lastMessagePreview: "secreto", lastMessageAt: lastAt
        ))
        realtime = ChatRealtimeController(webSocket: RecallSilentSocket(), listController: list, messageCacheStore: cache)
    }

    private var chat: ChatSummary? { list.chats.first { $0.roomID == "r1" } }

    private func waitForFetches(_ count: Int, file: StaticString = #filePath, line: UInt = #line) async {
        for _ in 0..<200 {
            if await api.fetchCount >= count { break }
            try? await Task.sleep(nanoseconds: 5_000_000)
        }
        let fetched = await api.fetchCount
        XCTAssertGreaterThanOrEqual(fetched, count, "应按服务端重取会话列表", file: file, line: line)
    }

    // MARK: 撤回末条 / 非末条

    func testPeerRecallOfLastMessageReplacesPreviewThenRefetchesFallback() async throws {
        await api.setChats([serverFallback])
        await realtime.start(token: "t", currentUserID: "u1")

        realtime.handleMessageUpdateEvent(recallEvent("m2"))

        // 立即：原文与旧末条消失，换成占位（同步完成，不等网络）。
        XCTAssertEqual(chat?.lastMessagePreview, RedCodeL10n.string("chat_deleted_placeholder"))
        XCTAssertNil(chat?.lastMessage, "旧末条（原文、发送者）一并去掉，通知规则不再读到原文")
        XCTAssertEqual(chat?.lastMessageAt, lastAt, "排序位置不变")
        let persisted = try summaryCache.loadChats().first { $0.roomID == "r1" }
        XCTAssertNotEqual(persisted?.lastMessagePreview, "secreto", "列表缓存同步改写，重启不回显原文")

        // 随后：按服务端口径回退到上一条正常消息。
        await waitForFetches(1)
        for _ in 0..<200 where chat?.lastMessageID != "m1" { try? await Task.sleep(nanoseconds: 5_000_000) }
        XCTAssertEqual(chat?.lastMessageID, "m1")
        XCTAssertEqual(chat?.lastMessagePreview, "previous")
        await realtime.stop()
    }

    func testRecallOfNonLastMessageKeepsPreviewAndDoesNotRefetch() async throws {
        await realtime.start(token: "t", currentUserID: "u1")
        realtime.handleMessageUpdateEvent(recallEvent("m1"))
        try? await Task.sleep(nanoseconds: 50_000_000)

        XCTAssertEqual(chat?.lastMessagePreview, "secreto")
        XCTAssertEqual(chat?.lastMessage?.id, "m2")
        let fetched = await api.fetchCount
        XCTAssertEqual(fetched, 0, "不是末条不重取列表")
        XCTAssertEqual(try cache.loadMessages(roomID: "r1").first { $0.id == "m1" }?.isDeleted, true, "缓存照常标删除")
        await realtime.stop()
    }

    func testRecallInUnknownRoomOrWithoutTokenOnlyUpdatesLocally() throws {
        // 未 start（无令牌）：只改本地预览，不发请求。
        realtime.handleMessageUpdateEvent(recallEvent("m2", reason: nil))
        XCTAssertEqual(chat?.lastMessagePreview, RedCodeL10n.string("chat_deleted_placeholder"), "旧版事件缺 deleted_reason 同样处理")
        XCTAssertFalse(try list.applyLastMessageDeleted(roomID: "other", messageID: "m2", recalledByAdmin: false))
        XCTAssertFalse(try list.applyLastMessageDeleted(roomID: "r1", messageID: "", recalledByAdmin: false))
    }

    // MARK: 管理员撤回

    func testAdminRecallOfLastMessageShowsAdminPlaceholder() throws {
        realtime.retentionPolicyProvider = { MessageRetentionPolicy(viewRecalled: true, peerHistoryView: true) }
        realtime.handleMessageUpdateEvent(recallEvent("m2", reason: 2, admin: true))
        XCTAssertEqual(chat?.lastMessagePreview, RedCodeL10n.string("chat_message_recalled_by_admin"))
        XCTAssertNil(chat?.lastMessage)
        let cached = try cache.loadMessages(roomID: "r1").first { $0.id == "m2" }
        XCTAssertEqual(cached?.content, "", "管理员撤回任何权益都不保留原文")

        // 只带 deleted_reason=2、不带 recalled_by_admin 的事件同样按管理员撤回。
        try list.upsertChatSummary(ChatSummary(roomID: "r1", displayName: "Bob", lastMessageID: "m1",
                                               lastMessagePreview: "previous", lastMessageAt: lastAt))
        realtime.handleMessageUpdateEvent(recallEvent("m1", reason: 2))
        XCTAssertEqual(chat?.lastMessagePreview, RedCodeL10n.string("chat_message_recalled_by_admin"))
    }

    // MARK: 权益保留原文

    func testEntitledRecallKeepsOriginalInConversationButNotInListPreview() throws {
        realtime.retentionPolicyProvider = { MessageRetentionPolicy(viewRecalled: true, peerHistoryView: false) }
        realtime.handleMessageUpdateEvent(recallEvent("m2"))

        let cached = try cache.loadMessages(roomID: "r1").map(ChatMessage.init(cacheDraft:)).first { $0.id == "m2" }
        XCTAssertEqual(cached?.isDeleted, true)
        XCTAssertEqual(cached?.content, "secreto", "会话页按权益保留原文")
        // 服务端会话末条口径排除撤回（开通权益也一样），列表不显示保留的原文。
        XCTAssertEqual(chat?.lastMessagePreview, RedCodeL10n.string("chat_deleted_placeholder"))
        XCTAssertNil(chat?.lastMessage)
    }

    // MARK: 为对方删除（room_history_cleared，权益保留）

    func testRetainedDeleteForBothRefreshesPreviewButPeerClearKeepsIt() async throws {
        realtime.retentionPolicyProvider = { MessageRetentionPolicy(viewRecalled: true, peerHistoryView: true) }
        // 对方清空（3）且开通保留：服务端末条照常算，预览不变。
        realtime.handleHistoryClearedEvent(WebSocketServerEvent(type: "room_history_cleared", fields: [
            "room_id": .string("r1"), "cleared_at": .string("1970-01-01T00:05:00+00:00"), "cleared_by": .string("u2"),
            "deleted_reason": .number(3), "retained": .bool(true),
        ]))
        XCTAssertEqual(chat?.lastMessagePreview, "secreto")

        await api.setChats([ChatSummary(roomID: "r1", displayName: "Bob")])
        await realtime.start(token: "t", currentUserID: "u1")
        // 为对方删除（4）：服务端末条不算这类消息。
        realtime.handleHistoryClearedEvent(WebSocketServerEvent(type: "room_history_cleared", fields: [
            "room_id": .string("r1"), "cleared_at": .string("1970-01-01T00:05:00+00:00"), "cleared_by": .string("u2"),
            "deleted_reason": .number(4), "for_both": .bool(true), "retained": .bool(true),
        ]))
        XCTAssertEqual(chat?.lastMessagePreview, RedCodeL10n.string("chat_deleted_placeholder"))
        await waitForFetches(1)
        for _ in 0..<200 where chat?.lastMessagePreview != "" { try? await Task.sleep(nanoseconds: 5_000_000) }
        XCTAssertEqual(chat?.lastMessagePreview, "", "以服务端列表为准")
        await realtime.stop()
    }

    // MARK: 仅自己删除（messages_hidden）与删除聊天（chat_deleted）

    func testMessagesHiddenLastMessageRefetchesFallbackAndNonLastDoesNot() async throws {
        await api.setChats([serverFallback])
        await realtime.start(token: "t", currentUserID: "u1")

        await realtime.handleMessagingGapsEvent(WebSocketServerEvent(type: "messages_hidden", fields: [
            "room_id": .string("r1"), "message_ids": .array([.string("m1")]),
        ]))
        var fetched = await api.fetchCount
        XCTAssertEqual(fetched, 0, "隐藏的不是末条：不重取")
        XCTAssertEqual(chat?.lastMessagePreview, "secreto")

        await realtime.handleMessagingGapsEvent(WebSocketServerEvent(type: "messages_hidden", fields: [
            "room_id": .string("r1"), "message_ids": .array([.string("m2")]),
        ]))
        fetched = await api.fetchCount
        XCTAssertEqual(fetched, 1)
        XCTAssertEqual(chat?.lastMessageID, "m1", "末条被隐藏：回退到上一条可见消息")
        XCTAssertTrue(try cache.loadMessages(roomID: "r1").isEmpty)

        await realtime.handleMessagingGapsEvent(WebSocketServerEvent(type: "chat_deleted", fields: [
            "room_id": .string("r1"), "deleted_at": .string("2026-11-30T12:00:00+00:00"),
            "for_both": .bool(false), "left_group": .bool(false),
        ]))
        XCTAssertNil(chat, "删除聊天：会话移出列表")
        await realtime.stop()
    }
}
