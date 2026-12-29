import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

// 019 T044：T040 复核的 iOS 共享层修复（S1 对方清空保留原文擦除、离线对账、merged、权益 fail closed、
// 保留原文禁止表态、对方注销即时禁用、转发目标、举报截断、引用占位、译文不画在已删除消息上）。

/// 可变的聊天接口替身：每次 `loadMessages` 返回当前 `remote`，`fetchChats` 返回 `chats`；发送按 `sendError` 失败。
private actor FlexChatAPI: ChatAPIService {
    var remote: [ChatMessage]
    var chats: [ChatSummary] = []
    var sendError: Error?
    private(set) var reactionCalls = 0

    init(remote: [ChatMessage] = []) { self.remote = remote }

    func setRemote(_ messages: [ChatMessage]) { remote = messages }
    func setChats(_ list: [ChatSummary]) { chats = list }
    func setSendError(_ error: Error?) { sendError = error }

    func fetchChats(token: String) async throws -> [ChatSummary] { chats }
    func loadMessages(roomID: String, token: String, limit: Int, beforeID: String?, sinceID: String?) async throws -> [ChatMessage] {
        Array(remote.sorted { $0.timestamp < $1.timestamp }.suffix(limit))
    }
    func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, token: String) async throws -> ChatMessage {
        if let sendError { throw sendError }
        return ChatMessage(id: "s-\(UUID().uuidString)", roomID: roomID, senderID: "u1", senderName: "me", content: content, timestamp: Date())
    }
    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {}
    func deleteChat(roomID: String, token: String) async throws {}
    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage {
        ChatMessage(id: messageID, roomID: roomID, senderID: "u1", senderName: "me", content: "", timestamp: Date(), isDeleted: true)
    }
    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {}
    func addMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] {
        reactionCalls += 1
        return []
    }
    func removeMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] {
        reactionCalls += 1
        return []
    }
    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] { [] }
}

private final class ScriptedEntitlementsAPI: EntitlementsAPIService, @unchecked Sendable {
    var next: Result<AccountEntitlements, Error>
    init(_ next: Result<AccountEntitlements, Error>) { self.next = next }
    func fetchEntitlements(token: String) async throws -> AccountEntitlements { try next.get() }
}

private final class Clock: @unchecked Sendable {
    var now = Date(timeIntervalSince1970: 1_000)
}

private struct SilentSocket: ChatWebSocketService {
    func connect(accessToken: String?) async throws {}
    func disconnect() async {}
    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {}
    func eventStream() async -> AsyncStream<WebSocketServerEvent> { AsyncStream { $0.finish() } }
    func snapshot() async -> WebSocketClientSnapshot { WebSocketClientSnapshot(status: .disconnected) }
}

private func msg(
    _ id: String,
    sender: String = "u2",
    content: String = "hola",
    deleted: Bool = false,
    reason: ChatMessageDeletedReason? = nil,
    at seconds: TimeInterval = 100,
    status: ChatMessageStatus? = .sent,
    quote: ChatMessageQuote? = nil,
    attachments: [ChatMessageAttachment] = []
) -> ChatMessage {
    ChatMessage(
        id: id, roomID: "r1", senderID: sender, senderName: sender, content: content, status: status,
        timestamp: Date(timeIntervalSince1970: seconds), isDeleted: deleted, quotedMessage: quote,
        parts: content.isEmpty ? [] : [ChatMessagePart(position: 0, partType: .text, text: content, attachment: nil)],
        attachments: attachments,
        meta: ChatMessageMeta(deletedReason: reason)
    )
}

private let both = AccountEntitlements(values: ["msg.view_recalled": .bool(true), "chat.peer_history_view": .bool(true)])

@MainActor
final class MessagingGapsT044Tests: XCTestCase {
    private func makeCache() throws -> GRDBMessageCacheStore {
        GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
    }

    private func makeList(api: any ChatAPIService = FlexChatAPI()) throws -> ChatListController {
        ChatListController(api: api, cacheStore: GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)))
    }

    // MARK: 4 权益 fail closed

    func testEntitlementsDoNotTrustLocalCacheAndFailClosed() async throws {
        let suite = UserDefaults.testSuiteName("redcode.test.t044.")
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { UserDefaults.removeTestSuite(suite) }
        let cache = EntitlementsCacheStore(defaults: defaults)
        // 模拟 macOS 上手工改本地缓存为“已开通”。
        cache.save(both, accountID: "u1")
        let api = ScriptedEntitlementsAPI(.failure(NetworkFailure(kind: .offline, message: "offline")))
        let controller = EntitlementsController(api: api, cache: cache)
        await controller.activate(accountID: "u1", token: { "t" })
        XCTAssertEqual(controller.retentionPolicy, .hidden, "读取失败不沿用本地缓存的已开通")
        XCTAssertNil(cache.load(accountID: "u1"), "旧缓存在激活时清除")

        // 本进程内读到过：之后读取失败保留上次有效结果。
        api.next = .success(both)
        await controller.refresh()
        XCTAssertTrue(controller.retentionPolicy.peerHistoryView)
        api.next = .failure(NetworkFailure(kind: .offline, message: "offline"))
        await controller.refresh()
        XCTAssertTrue(controller.retentionPolicy.peerHistoryView)
    }

    func testEntitlementsExpireAtNextChangeAndPurge() async throws {
        let clock = Clock()
        let api = ScriptedEntitlementsAPI(.success(AccountEntitlements(
            values: both.values, nextChangeAt: Date(timeIntervalSince1970: 2_000)
        )))
        let controller = EntitlementsController(api: api, now: { clock.now })
        var revoked: [MessageRetentionPolicy] = []
        controller.onRetentionRevoked = { revoked.append($0) }
        await controller.activate(accountID: "u1", token: { "t" })
        XCTAssertTrue(controller.retentionPolicy.viewRecalled)
        XCTAssertTrue(revoked.isEmpty)

        // 越过 next_change_at：读取规则立刻按未开通；重新读取失败时失效并擦除。
        clock.now = Date(timeIntervalSince1970: 2_001)
        XCTAssertEqual(controller.retentionPolicy, .hidden, "到期后即使未重新读取也不再显示原文")
        api.next = .failure(NetworkFailure(kind: .offline, message: "offline"))
        await controller.refresh()
        XCTAssertEqual(controller.entitlements, .none)
        XCTAssertEqual(revoked, [.hidden])
    }

    func testConfirmedNoneTriggersIdempotentPurgeOnce() async throws {
        let api = ScriptedEntitlementsAPI(.success(.none))
        let controller = EntitlementsController(api: api)
        var revoked = 0
        controller.onRetentionRevoked = { _ in revoked += 1 }
        await controller.activate(accountID: "u1", token: { "t" })
        XCTAssertEqual(revoked, 1, "冷启动服务端确认未开通：擦一次（清掉旧版本或中途被杀留下的原文）")
        await controller.refresh()
        XCTAssertEqual(revoked, 1, "同一规则不重复扫缓存")
    }

    // MARK: 1 S1：对方清空（原因 3）保留原文与擦除

    func testPeerClearedHistoryRetainedMarksReasonThreeAndPurgesOnNarrowing() async throws {
        let cache = try makeCache()
        let detail = ChatDetailController(api: FlexChatAPI(remote: [msg("a", at: 100), msg("b", at: 200), msg("later", at: 900)]), messageCacheStore: cache)
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        detail.setRetentionPolicy(MessageRetentionPolicy(viewRecalled: false, peerHistoryView: true))
        try detail.applyHistoryCleared(RoomHistoryClearedInfo(
            roomID: "r1", clearedBy: "u2", clearedAt: Date(timeIntervalSince1970: 500), deletedReason: .historyCleared, retained: true
        ))
        let a = try XCTUnwrap(detail.message(withID: "a"))
        XCTAssertTrue(a.isDeleted)
        XCTAssertEqual(a.deletedReason, .historyCleared)
        XCTAssertEqual(a.content, "hola", "开通 chat.peer_history_view 保留原文")
        XCTAssertEqual(detail.retentionPolicy.label(for: a), .peerClearedHistory, "逐条标签：对方已清空聊天记录")
        XCTAssertEqual(a.revealedForRetention().retainedLabel, .peerClearedHistory)
        XCTAssertFalse(detail.message(withID: "later")?.isDeleted ?? true)
        XCTAssertEqual(detail.peerEvents.events.map(\.kind), [.historyCleared])

        // 权益收窄：与撤回一样擦除内存与缓存。
        detail.setRetentionPolicy(.hidden)
        XCTAssertEqual(detail.message(withID: "a")?.content, "")
        let stored = try cache.loadMessages(roomID: "r1").map(ChatMessage.init(cacheDraft:))
        XCTAssertEqual(stored.first { $0.id == "a" }?.content, "")
        XCTAssertEqual(stored.first { $0.id == "later" }?.content, "hola")
    }

    func testRealtimeRetainedReasonThreeAndRevocationErasesCacheAndListPreview() async throws {
        let cache = try makeCache()
        try cache.saveMessages(roomID: "r1", messages: [msg("a", at: 100).cacheDraft, msg("b", at: 200).cacheDraft])
        let list = try makeList()
        try list.upsertChatSummary(ChatSummary(roomID: "r1", displayName: "Bob", lastMessageID: "b", lastMessagePreview: "hola", lastMessageAt: Date(timeIntervalSince1970: 200)))
        let realtime = ChatRealtimeController(webSocket: SilentSocket(), listController: list, messageCacheStore: cache)
        var policy = MessageRetentionPolicy(viewRecalled: false, peerHistoryView: true)
        realtime.retentionPolicyProvider = { policy }
        realtime.handleHistoryClearedEvent(WebSocketServerEvent(type: "room_history_cleared", fields: [
            "room_id": .string("r1"), "cleared_at": .string("1970-01-01T00:08:20+00:00"), "cleared_by": .string("u2"),
            "deleted_reason": .number(3), "retained": .bool(true),
        ]))
        var stored = try cache.loadMessages(roomID: "r1").map(ChatMessage.init(cacheDraft:))
        XCTAssertEqual(stored.map(\.deletedReason), [.historyCleared, .historyCleared], "retained 原因 3 标记为已删除")
        XCTAssertEqual(stored.map(\.content), ["hola", "hola"])

        policy = .hidden
        let purged = realtime.handleRetentionRevoked(.hidden)
        XCTAssertEqual(purged, 2)
        stored = try cache.loadMessages(roomID: "r1").map(ChatMessage.init(cacheDraft:))
        XCTAssertEqual(stored.map(\.content), ["", ""])
        XCTAssertTrue(stored.allSatisfy { $0.parts.isEmpty && $0.rawPayload == nil })
        let chat = try XCTUnwrap(list.chats.first)
        XCTAssertEqual(chat.lastMessagePreview, RedCodeL10n.string("chat_deleted_placeholder"), "末条预览不再显示原文")
        XCTAssertNil(chat.lastMessage)
    }

    // MARK: 2 离线对账

    func testReconcilerWindowRules() {
        let remote = [msg("r1", at: 300), msg("r2", at: 400), msg("kept-deleted", deleted: true, reason: .historyCleared, at: 350)]
        let local = [
            msg("old", at: 100),                       // 不满页 → 下界放开 → 删
            msg("gone", at: 320),                      // 窗口内且不在返回里 → 删
            msg("kept-deleted", deleted: true, reason: .historyCleared, at: 350), // 保留原文以 is_deleted 返回 → 不删
            msg("newer", at: 500),                     // 晚于窗口最新一条 → 保留（可能是在途的新消息）
            msg("local-1", at: 330, status: .sending), // 本地待发 → 保留
            msg("failed", at: 340, status: .failed),   // 发送失败 → 保留
        ]
        XCTAssertEqual(ChatHistoryReconciler.staleIDs(local: local, remote: remote, pageLimit: 50), ["old", "gone"])
        // 满页：早于窗口最早一条的本地行不在对账范围内。
        XCTAssertEqual(ChatHistoryReconciler.staleIDs(local: local, remote: remote, pageLimit: 3), ["gone"])
        // 服务端空页：保守不对账。
        XCTAssertTrue(ChatHistoryReconciler.staleIDs(local: local, remote: [], pageLimit: 50).isEmpty)
    }

    func testReconcilerTruncatesByHistoryClearedAndChatDeleted() {
        let local = [msg("a", at: 100), msg("b", at: 200), msg("local-x", at: 150, status: .sending)]
        XCTAssertEqual(
            ChatHistoryReconciler.truncated(local, historyClearedAt: Date(timeIntervalSince1970: 150), chatDeletedAt: nil).map(\.id),
            ["b", "local-x"]
        )
        XCTAssertEqual(
            ChatHistoryReconciler.truncated(local, historyClearedAt: Date(timeIntervalSince1970: 50), chatDeletedAt: Date(timeIntervalSince1970: 300)).map(\.id),
            ["local-x"], "删除聊天晚于本地最新一条：整段清空"
        )
        XCTAssertEqual(ChatHistoryReconciler.truncated(local, historyClearedAt: nil, chatDeletedAt: nil).count, 3)
    }

    func testEnterRoomReconcilesOfflineDeletionsButKeepsRetainedRows() async throws {
        let cache = try makeCache()
        try cache.saveMessages(roomID: "r1", messages: [
            msg("recalled-offline", at: 100).cacheDraft,
            msg("retained", at: 200).cacheDraft,
            msg("visible", at: 300).cacheDraft,
        ])
        let api = FlexChatAPI(remote: [msg("retained", deleted: true, reason: .recalled, at: 200), msg("visible", at: 300)])
        let detail = ChatDetailController(api: api, messageCacheStore: cache, messageRuntime: { MessageRuntimeSettings() })
        detail.setRetentionPolicy(MessageRetentionPolicy(viewRecalled: true, peerHistoryView: false))
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        XCTAssertEqual(detail.messages.map(\.id), ["retained", "visible"])
        XCTAssertEqual(try cache.loadMessages(roomID: "r1").map(\.id), ["retained", "visible"])
        XCTAssertTrue(detail.message(withID: "retained")?.isDeleted ?? false)
        XCTAssertEqual(detail.historySyncStats.reconciledRemovals, 1)

        // 重连（authed → refreshPollHistory）同样对账。
        await api.setRemote([msg("visible", at: 300)])
        await detail.refreshPollHistory(token: "t")
        XCTAssertEqual(detail.messages.map(\.id), ["visible"])
    }

    func testReconcileSkippedForRelayOnlyOrUnknownRuntime() async throws {
        let runtimes: [@Sendable () async throws -> MessageRuntimeSettings] = [
            { MessageRuntimeSettings(serverStorageMode: "relay_only") },
            { throw NetworkFailure(kind: .offline, message: "x") },
        ]
        for runtime in runtimes {
            let cache = try makeCache()
            try cache.saveMessages(roomID: "r1", messages: [msg("cached-only", content: "otro", at: 100).cacheDraft, msg("visible", at: 300).cacheDraft])
            let detail = ChatDetailController(api: FlexChatAPI(remote: [msg("visible", at: 300)]), messageCacheStore: cache, messageRuntime: runtime)
            try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
            XCTAssertEqual(detail.messages.map(\.id), ["cached-only", "visible"], "relay_only / 模式未知：不拿服务端结果对账")
        }
    }

    func testChatSummaryDecodesCutoffsAndListTruncatesCacheAndActiveDetail() async throws {
        let json = #"[{"room_id":"r1","room_type":"private","name":"Bob","history_cleared_at":"1970-01-01T00:02:30+00:00","chat_deleted_at":"1970-01-01T00:02:00+00:00"}]"#
        let summaries = try JSONDecoder().decode([ChatSummary].self, from: Data(json.utf8))
        XCTAssertEqual(summaries.first?.historyClearedAt, Date(timeIntervalSince1970: 150))
        XCTAssertEqual(summaries.first?.chatDeletedAt, Date(timeIntervalSince1970: 120))
        XCTAssertEqual(summaries.first?.updating(unreadCount: 1).historyClearedAt, Date(timeIntervalSince1970: 150), "改写快照不丢字段")

        let cache = try makeCache()
        try cache.saveMessages(roomID: "r1", messages: [msg("a", at: 100).cacheDraft, msg("b", at: 200).cacheDraft])
        let api = FlexChatAPI(remote: [msg("b", at: 200)])
        await api.setChats(summaries)
        let list = try makeList(api: api)
        let realtime = ChatRealtimeController(webSocket: SilentSocket(), listController: list, messageCacheStore: cache)
        let detail = ChatDetailController(api: FlexChatAPI(remote: []), messageCacheStore: cache)
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        XCTAssertEqual(detail.messages.map(\.id), ["a", "b"])
        await realtime.attachDetailController(detail, roomID: "r1")
        try await list.refreshChats(token: "t")
        XCTAssertEqual(try cache.loadMessages(roomID: "r1").map(\.id), ["b"], "按 history_cleared_at 截断本地缓存")
        XCTAssertEqual(detail.messages.map(\.id), ["b"], "打开中的会话同步截断")
    }

    // MARK: 3 merged(with:)

    func testMergedTakesServerDeletedStateAndDropsLocalContent() throws {
        let attachment = ChatMessageAttachment(key: "k", name: "a.png", mimeType: "image/png")
        let rawLocal = try JSONDecoder().decode(ChatMessage.self, from: Data(#"{"id":"m","room_id":"r1","sender_id":"u2","content":"secret","created_at":"2026-01-01T00:00:00Z"}"#.utf8))
        let local = ChatMessage(
            id: "m", roomID: "r1", senderID: "u2", senderName: "u2", content: "secret", timestamp: rawLocal.timestamp,
            parts: [ChatMessagePart(position: 0, partType: .text, text: "secret", attachment: nil)],
            attachments: [attachment], rawPayload: rawLocal.rawPayload
        )
        let incoming = msg("m", content: "", deleted: true, reason: .recalledByAdmin, at: rawLocal.timestamp.timeIntervalSince1970)
        let merged = local.merged(with: incoming)
        XCTAssertTrue(merged.isDeleted)
        XCTAssertEqual(merged.content, "")
        XCTAssertTrue(merged.parts.isEmpty, "本地旧分片丢弃")
        XCTAssertTrue(merged.attachments.isEmpty, "本地附件丢弃")
        XCTAssertNil(merged.rawPayload, "本地原始 JSON 丢弃")

        // 未删除时仍按原规则补齐本地字段。
        let live = local.merged(with: msg("m", content: "secret", at: rawLocal.timestamp.timeIntervalSince1970))
        XCTAssertEqual(live.attachments, [attachment])
    }

    // MARK: 5 保留原文禁止表态、对方注销、转发目标

    func testReactionOnDeletedOrRetainedMessageIsRefused() async throws {
        let api = FlexChatAPI(remote: [msg("d", deleted: true, reason: .recalled, at: 100), msg("live", at: 200)])
        let detail = ChatDetailController(api: api, messageCacheStore: try makeCache())
        detail.setRetentionPolicy(MessageRetentionPolicy(viewRecalled: true, peerHistoryView: true))
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        try await detail.toggleReaction(messageID: "d", reactionKey: "👍", token: "t")
        var calls = await api.reactionCalls
        XCTAssertEqual(calls, 0, "保留原文 / 已删除不能表态")
        try await detail.toggleReaction(messageID: "live", reactionKey: "👍", token: "t")
        calls = await api.reactionCalls
        XCTAssertEqual(calls, 1)
    }

    func testPeerAccountDeletedSwitchesOnSendFailureAndProfileEvent() async throws {
        let api = FlexChatAPI(remote: [msg("a", at: 100)])
        await api.setSendError(NetworkFailure(kind: .forbidden, message: "", statusCode: 403, serverCode: 40306))
        let detail = ChatDetailController(api: api, messageCacheStore: try makeCache(), sendRetryPolicy: .none)
        var notified: [String] = []
        detail.onPeerAccountDeleted = { notified.append($0) }
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        XCTAssertFalse(detail.peerAccountDeletedBySend)
        _ = try? await detail.sendText("hola", token: "t", currentUserID: "u1")
        XCTAssertTrue(detail.peerAccountDeletedBySend, "发送返回 40306 立即切禁用态")
        XCTAssertEqual(notified, ["r1"])

        let list = try makeList()
        var chat = ChatSummary(roomID: "r1", displayName: "Bob", friendUserID: "u2")
        try list.upsertChatSummary(chat)
        try list.upsertChatSummary(ChatSummary(roomID: "g1", displayName: "G", roomType: .group))
        let realtime = ChatRealtimeController(webSocket: SilentSocket(), listController: list, messageCacheStore: try makeCache())
        realtime.handleFriendProfileUpdatedEvent(WebSocketServerEvent(type: "friend_profile_updated", fields: [
            "user_id": .string("u2"), "username": .string("alice"), "nickname": .string("Alice"),
        ]))
        XCTAssertFalse(list.chats.first { $0.roomID == "r1" }?.peerDeleted ?? true, "普通资料更新不算注销")
        realtime.handleFriendProfileUpdatedEvent(WebSocketServerEvent(type: "friend_profile_updated", fields: [
            "user_id": .string("u2"), "username": .string("deleted_u2"), "nickname": .string("Alice"),
        ]))
        XCTAssertTrue(list.chats.first { $0.roomID == "r1" }?.peerDeleted ?? false, "删号占位用户名：会话打开期间即切禁用态")

        chat = try XCTUnwrap(list.chats.first { $0.roomID == "r1" })
        XCTAssertFalse(chat.isForwardTarget)
        let forward = MessageForwardController(api: ChatActionsAPIStub(), sourceRoomID: "src", messageID: "m", messagePreview: "", chats: list.chats)
        XCTAssertEqual(forward.filteredChats.map(\.roomID), ["g1"], "转发目标排除已注销对方")
    }

    // MARK: 6 举报上下文截断

    func testReportContextTextTruncatedByUnicodeScalars() {
        let family = "👨‍👩‍👧"   // 1 个字素簇、5 个 Unicode 标量
        let text = String(repeating: family, count: 1_000)
        let message = ReportContextMessage(messageID: "m", senderID: "u", senderName: "n", messageType: "text", text: text, createdAt: Date())
        XCTAssertLessThanOrEqual(message.text.unicodeScalars.count, ReportContextMessage.maxTextLength, "与服务端按标量计数一致")
        XCTAssertEqual(ReportContextMessage(messageID: "m", senderID: "u", senderName: "n", messageType: "text", text: String(repeating: "a", count: 2_500), createdAt: Date()).text.count, 2_000)
    }

    // MARK: 8 引用占位、译文

    func testRecallTurnsQuoteIntoPlaceholderInMemoryCacheAndRawPayload() async throws {
        let quoted = ChatMessageQuote(id: "q", roomID: "r1", senderID: "u2", senderName: "Bob", content: "secreto", parts: [ChatMessagePart(position: 0, partType: .text, text: "secreto", attachment: nil)])
        let replyJSON = #"{"id":"reply","room_id":"r1","sender_id":"u1","content":"ok","created_at":"1970-01-01T00:03:20Z","quoted_message":{"id":"q","room_id":"r1","sender_id":"u2","content":"secreto"}}"#
        let decodedReply = try JSONDecoder().decode(ChatMessage.self, from: Data(replyJSON.utf8))
        XCTAssertEqual(decodedReply.quotedMessage?.content, "secreto")
        let cache = try makeCache()
        let detail = ChatDetailController(api: FlexChatAPI(remote: [msg("q", content: "secreto", at: 100), decodedReply]), messageCacheStore: cache)
        try await detail.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        try detail.applyRecall(MessageRecallInfo(roomID: "r1", messageID: "q", deletedReason: .recalled, deletedBy: "u2", recalledByAdmin: false))
        let reply = try XCTUnwrap(detail.message(withID: "reply"))
        XCTAssertEqual(reply.quotedMessage?.isDeleted, true)
        XCTAssertEqual(reply.quotedMessage?.content, "")
        XCTAssertEqual(reply.quotedMessage?.previewText, RedCodeL10n.string("chat_message_deleted"), "引用块显示占位")
        let rawQuote = reply.rawPayload.flatMap { ChatMessage.redecoded(from: $0) }?.quotedMessage
        XCTAssertEqual(rawQuote?.content, "", "原始 JSON 里的引用原文也擦掉")
        // 缓存只存引用 ID，原文只可能留在原始 JSON 里：确认已擦掉。
        let stored = try cache.loadMessages(roomID: "r1").map(ChatMessage.init(cacheDraft:)).first { $0.id == "reply" }
        XCTAssertEqual(stored?.rawPayload.flatMap { ChatMessage.redecoded(from: $0) }?.quotedMessage?.content, "")
        XCTAssertEqual(quoted.deletedPlaceholder.parts, [])

        // 实时事件更新缓存（会话未打开）同样处理引用。
        let cache2 = try makeCache()
        try cache2.saveMessages(roomID: "r1", messages: [msg("q", content: "secreto", at: 100).cacheDraft, decodedReply.cacheDraft])
        let realtime = ChatRealtimeController(webSocket: SilentSocket(), listController: try makeList(), messageCacheStore: cache2)
        realtime.handleMessageUpdateEvent(WebSocketServerEvent(type: "message_update", fields: [
            "room_id": .string("r1"), "message_id": .string("q"), "is_deleted": .bool(true), "update_type": .string("deleted"), "deleted_reason": .number(1),
        ]))
        let storedReply = try cache2.loadMessages(roomID: "r1").map(ChatMessage.init(cacheDraft:)).first { $0.id == "reply" }
        XCTAssertNotNil(storedReply?.rawPayload)
        XCTAssertEqual(storedReply?.rawPayload.flatMap { ChatMessage.redecoded(from: $0) }?.quotedMessage?.content, "")
        XCTAssertEqual(storedReply?.rawPayload.flatMap { ChatMessage.redecoded(from: $0) }?.quotedMessage?.isDeleted, true)
    }

    func testTranslationNotDrawnOnDeletedMessage() {
        let controller = MessageTranslationController(api: nil, consent: nil)
        let live = msg("m", content: "hola")
        XCTAssertNil(controller.translation(for: msg("m", content: "hola", deleted: true, reason: .recalled)))
        XCTAssertNil(controller.translation(for: live))
        // 已删除消息（权益收窄后只剩占位）一律不画译文；保留原文的展示副本 isDeleted 为 false，不受影响。
        let revealed = msg("m", content: "hola", deleted: true, reason: .recalled).revealedForRetention()
        XCTAssertFalse(revealed.isDeleted)
    }
}

/// 真实后端抽样（默认跳过）：`RED_CODE_IOS_LIVE_T044_SMOKE=1`，本机 API `127.0.0.1:8010`。
/// 模拟 B 离线期间 A 撤回、B 在另一台设备“仅自己删除”，B 重新打开会话时以服务端最新窗口对账。
@MainActor
final class MessagingGapsT044LiveTests: XCTestCase {
    func testOfflineRecallAndHideReconcileAgainstLocalAPI() async throws {
        guard ProcessInfo.processInfo.environment["RED_CODE_IOS_LIVE_T044_SMOKE"] == "1" else {
            throw XCTSkip("Set RED_CODE_IOS_LIVE_T044_SMOKE=1 when the local API is running")
        }
        let environment = RedCodeEnvironment.simulatorDevelopment()
        let auth = AuthAPIClient(environment: environment)
        let rooms = RoomAPIClient(environment: environment)
        let chat = ChatAPIClient(environment: environment)
        let gaps = MessagingGapsAPIClient(environment: environment)
        let suffix = UUID().uuidString.lowercased().prefix(8)
        _ = try await auth.register(username: "t044a\(suffix)", password: "secret123", nickname: "t044a")
        let a = try await auth.login(username: "t044a\(suffix)", password: "secret123")
        _ = try await auth.register(username: "t044b\(suffix)", password: "secret123", nickname: "t044b")
        let b = try await auth.login(username: "t044b\(suffix)", password: "secret123")
        let room = try await rooms.createGroup(name: "t044 \(suffix)", description: "live", memberIDs: [b.user.id], token: a.token)
        let m1 = try await chat.sendTextMessage(roomID: room.id, content: "uno \(suffix)", token: a.token)
        let m2 = try await chat.sendTextMessage(roomID: room.id, content: "dos \(suffix)", token: a.token)
        let m3 = try await chat.sendTextMessage(roomID: room.id, content: "tres \(suffix)", token: a.token)

        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let first = ChatDetailController(api: chat, messageCacheStore: cache, messageRuntime: { MessageRuntimeSettings() })
        try await first.enterRoom(roomID: room.id, token: b.token, currentUserID: b.user.id)
        XCTAssertTrue(Set([m1.id, m2.id, m3.id]).isSubset(of: Set(first.messages.map(\.id))))
        first.leaveRoom()

        // B 离线：A 撤回 m1；B 在另一台设备仅自己删除 m2。
        _ = try await chat.deleteMessage(roomID: room.id, messageID: m1.id, token: a.token)
        _ = try await gaps.hideMessages(roomID: room.id, messageIDs: [m2.id], token: b.token)

        let reopened = ChatDetailController(api: chat, messageCacheStore: cache, messageRuntime: { MessageRuntimeSettings() })
        try await reopened.enterRoom(roomID: room.id, token: b.token, currentUserID: b.user.id)
        let ids = Set(reopened.messages.map(\.id))
        XCTAssertFalse(ids.contains(m2.id), "他端仅自己删除：离线对账删除本地行")
        XCTAssertTrue(ids.contains(m3.id))
        if let recalled = reopened.message(withID: m1.id) {
            XCTAssertTrue(recalled.isDeleted, "撤回以服务端为准")
            XCTAssertEqual(recalled.content, "", "无权益不在本地留原文")
            XCTAssertTrue(recalled.parts.isEmpty)
        }
        let stored = try cache.loadMessages(roomID: room.id).map(ChatMessage.init(cacheDraft:))
        XCTAssertFalse(stored.contains { $0.id == m2.id })
        XCTAssertFalse(stored.contains { $0.id == m1.id && !$0.content.isEmpty }, "缓存里不留撤回原文")
        print("[t044-live] room=\(room.id) kept=\(reopened.messages.count) reconciled=\(reopened.historySyncStats.reconciledRemovals) m1Present=\(reopened.message(withID: m1.id) != nil)")
    }
}

private struct ChatActionsAPIStub: ChatActionsAPIService {
    func forwardMessage(targetRoomID: String, originalMessageID: String, token: String) async throws -> ChatMessage {
        ChatMessage(id: "f", roomID: targetRoomID, senderID: "u1", senderName: "me", content: "", timestamp: Date())
    }
    func fetchMessageReads(roomID: String, messageID: String, token: String) async throws -> [MessageReadInfo] { [] }
    func editMessage(roomID: String, messageID: String, content: String, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func setMessageFavorite(roomID: String, messageID: String, favorite: Bool, token: String) async throws {}
    func fetchFavorites(limit: Int, offset: Int, token: String) async throws -> [FavoriteMessage] { [] }
    func searchSuggestions(prefix: String, token: String) async throws -> [String] { [] }
    func fetchTrendingKeywords(token: String) async throws -> [TrendingKeyword] { [] }
}
