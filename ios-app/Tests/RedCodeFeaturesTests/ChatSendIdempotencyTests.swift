import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 016 演练 P4：明文发送带 `idempotency_key`，自动重试 / 手动重发 / 重启恢复复用同一键，重复响应合并不重复。
@MainActor
final class ChatSendIdempotencyTests: XCTestCase {
    private let noWait = MessageSendRetryPolicy(maxAttempts: 3, initialDelayNanoseconds: 1, maxDelayNanoseconds: 1) { _ in }

    private func serverMessage(_ id: String, content: String, at seconds: TimeInterval = 500) -> ChatMessage {
        ChatMessage(id: id, roomID: "r1", senderID: "u1", senderName: "Me", content: content, timestamp: Date(timeIntervalSince1970: seconds))
    }

    private func makeCache() throws -> GRDBMessageCacheStore {
        GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
    }

    func testSendTextCarriesKeyDerivedFromLocalID() async throws {
        let api = IdempotentSendAPIService(outcomes: [.success(serverMessage("s1", content: "hello"))])
        let controller = ChatDetailController(api: api, messageCacheStore: try makeCache(), sendRetryPolicy: noWait)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        let sent = try await controller.sendText("hello", token: "t", currentUserID: "u1", currentUserName: "Me")

        XCTAssertEqual(sent?.id, "s1")
        let keys = await api.keys
        XCTAssertEqual(keys.count, 1)
        let key = try XCTUnwrap(keys.first ?? nil)
        XCTAssertNotNil(UUID(uuidString: key))
        XCTAssertEqual(controller.messages.map(\.id), ["s1"])
    }

    func testTransientFailuresRetryAutomaticallyWithSameKey() async throws {
        let api = IdempotentSendAPIService(outcomes: [
            .failure(NetworkFailure.http(statusCode: 502, message: "bad gateway")),
            .failure(NetworkFailure(kind: .timeout, message: "timeout")),
            .success(serverMessage("s1", content: "hello")),
        ])
        let controller = ChatDetailController(api: api, messageCacheStore: try makeCache(), sendRetryPolicy: noWait)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        let sent = try await controller.sendText("hello", token: "t", currentUserID: "u1", currentUserName: "Me")

        XCTAssertEqual(sent?.id, "s1")
        let keys = await api.keys
        XCTAssertEqual(keys.count, 3)
        XCTAssertEqual(Set(keys.compactMap { $0 }).count, 1)
        XCTAssertFalse(keys.contains(nil))
        XCTAssertEqual(controller.messages.map(\.id), ["s1"])
        XCTAssertEqual(controller.messages.first?.status, .sent)
    }

    func testClientErrorIsNotRetried() async throws {
        let api = IdempotentSendAPIService(outcomes: [
            .failure(NetworkFailure.http(statusCode: 400, message: "bad request")),
            .success(serverMessage("s1", content: "hello")),
        ])
        let controller = ChatDetailController(api: api, messageCacheStore: try makeCache(), sendRetryPolicy: noWait)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        do {
            _ = try await controller.sendText("hello", token: "t", currentUserID: "u1", currentUserName: "Me")
            XCTFail("expected failure")
        } catch {}

        let keys = await api.keys
        XCTAssertEqual(keys.count, 1)
        XCTAssertEqual(controller.messages.first?.status, .failed)
    }

    /// 自动重试耗尽后手动重发、以及“App 重启”后从缓存恢复的待发记录重发，都复用首次的键。
    func testManualResendAndRestoredPendingReuseOriginalKey() async throws {
        let cache = try makeCache()
        let api = IdempotentSendAPIService(outcomes: [
            .failure(NetworkFailure.http(statusCode: 503, message: "unavailable")),
            .failure(NetworkFailure.http(statusCode: 503, message: "unavailable")),
            .failure(NetworkFailure.http(statusCode: 503, message: "unavailable")),
            .failure(NetworkFailure(kind: .offline, message: "offline")),
            .failure(NetworkFailure(kind: .offline, message: "offline")),
            .failure(NetworkFailure(kind: .offline, message: "offline")),
            .success(serverMessage("s1", content: "hello")),
        ])
        let controller = ChatDetailController(api: api, messageCacheStore: cache, sendRetryPolicy: noWait)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        do {
            _ = try await controller.sendText("hello", token: "t", currentUserID: "u1", currentUserName: "Me")
            XCTFail("expected failure")
        } catch {}
        let failed = try XCTUnwrap(controller.messages.first)
        XCTAssertEqual(failed.status, .failed)
        do {
            _ = try await controller.resendMessage(messageID: failed.id, token: "t")
            XCTFail("expected failure")
        } catch {}

        // 模拟重启：新 controller 从同一缓存恢复待发记录后重发。
        let restarted = ChatDetailController(api: api, messageCacheStore: cache, sendRetryPolicy: noWait)
        try await restarted.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        let restored = try XCTUnwrap(restarted.messages.first { $0.id == failed.id })
        if restored.status != .failed {
            XCTFail("恢复的待发记录状态应为 failed，实际 \(String(describing: restored.status))")
        }
        let resent = try await restarted.resendMessage(messageID: failed.id, token: "t")

        XCTAssertEqual(resent?.id, "s1")
        let keys = await api.keys
        XCTAssertEqual(keys.count, 7)
        XCTAssertEqual(Set(keys.compactMap { $0 }), [MessageSendIdempotency.key(forLocalID: failed.id)])
        XCTAssertEqual(restarted.messages.map(\.id), ["s1"])
    }

    /// WebSocket 先推送了同一条服务端消息，HTTP 重试又返回同 id（服务端幂等重放）：只保留一条。
    func testWebSocketEchoBeforeIdempotentReplayDoesNotDuplicate() async throws {
        let gate = AsyncGate()
        let api = IdempotentSendAPIService(
            outcomes: [
                .failure(NetworkFailure.http(statusCode: 502, message: "bad gateway")),
                .success(serverMessage("s1", content: "hello")),
            ],
            gateBeforeAttempt: 2,
            gate: gate
        )
        let controller = ChatDetailController(api: api, messageCacheStore: try makeCache(), sendRetryPolicy: noWait)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        let sending = Task { try await controller.sendText("hello", token: "t", currentUserID: "u1", currentUserName: "Me") }
        await api.waitUntilGated()
        try controller.applyIncomingMessage(serverMessage("s1", content: "hello"))
        await gate.open()
        let sent = try await sending.value

        XCTAssertEqual(sent?.id, "s1")
        XCTAssertEqual(controller.messages.map(\.id), ["s1"])
        XCTAssertEqual(controller.messages.first?.status, .sent)
    }

    /// 两条同内容待发消息：服务端返回第二条时只替换第二条的本地气泡，不误吞第一条。
    func testReplayReplacesExactPendingWhenContentsCollide() async throws {
        let cache = try makeCache()
        let api = IdempotentSendAPIService(outcomes: [
            .failure(NetworkFailure.http(statusCode: 400, message: "bad request")),
            .success(serverMessage("s2", content: "same", at: 600)),
        ])
        let controller = ChatDetailController(api: api, messageCacheStore: cache, sendRetryPolicy: noWait)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        _ = try? await controller.sendText("same", token: "t", currentUserID: "u1", currentUserName: "Me")
        let firstLocal = try XCTUnwrap(controller.messages.first).id

        _ = try await controller.sendText("same", token: "t", currentUserID: "u1", currentUserName: "Me")

        XCTAssertEqual(Set(controller.messages.map(\.id)), [firstLocal, "s2"])
        let keys = await api.keys
        XCTAssertEqual(keys.count, 2)
        XCTAssertNotEqual(keys[0], keys[1])
    }

    func testLinkPreviewSendCarriesKeyAndRetries() async throws {
        let api = IdempotentSendAPIService(outcomes: [
            .failure(NetworkFailure.http(statusCode: 504, message: "timeout")),
            .success(serverMessage("s1", content: "https://a.com")),
        ])
        let controller = ChatDetailController(api: api, messageCacheStore: try makeCache(), sendRetryPolicy: noWait)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        _ = try await controller.sendText("https://a.com", token: "t", currentUserID: "u1", currentUserName: "Me", linkPreviewToken: "tok")

        let calls = await api.calls
        XCTAssertEqual(calls, [.rich, .rich])
        let keys = await api.keys
        XCTAssertEqual(Set(keys.compactMap { $0 }).count, 1)
        XCTAssertFalse(keys.contains(nil))
    }

    func testMediaSendCarriesKeyDerivedFromLocalID() async throws {
        let tempURL = FileManager.default.temporaryDirectory.appendingPathComponent("ios-idem-\(UUID().uuidString).png")
        try Data("image-bytes".utf8).write(to: tempURL)
        defer { try? FileManager.default.removeItem(at: tempURL) }
        let prepared = try MediaUploadPreparer.prepareFile(at: tempURL, kind: .image, fileName: "image.png", contentType: "image/png")
        let api = IdempotentSendAPIService(outcomes: [
            .failure(NetworkFailure(kind: .offline, message: "offline")),
            .success(ChatMessage(
                id: "s-media", roomID: "r1", senderID: "u1", senderName: "Me", content: "[图片]",
                messageType: .image, timestamp: Date(timeIntervalSince1970: 300)
            )),
        ])
        let controller = ChatDetailController(
            api: api,
            messageCacheStore: try makeCache(),
            mediaAPI: MockMediaAPIService(),
            attachmentCache: AttachmentFileCache(rootURL: FileManager.default.temporaryDirectory),
            sendRetryPolicy: noWait
        )
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        let sent = try await controller.sendPreparedMedia(files: [prepared], token: "t", currentUserID: "u1", currentUserName: "Me")

        XCTAssertEqual(sent?.id, "s-media")
        let keys = await api.keys
        XCTAssertEqual(keys.count, 2)
        XCTAssertEqual(Set(keys.compactMap { $0 }).count, 1)
        XCTAssertFalse(keys.contains(nil))
        XCTAssertEqual(controller.messages.map(\.id), ["s-media"])
    }
}

private enum IdempotentSendCall: Equatable, Sendable {
    case text
    case rich
}

private actor IdempotentSendAPIService: ChatAPIService {
    private(set) var calls: [IdempotentSendCall] = []
    private(set) var keys: [String?] = []
    private var outcomes: [Result<ChatMessage, Error>]
    private let gateBeforeAttempt: Int?
    private let gate: AsyncGate?
    private var gated = false
    private var gatedWaiters: [CheckedContinuation<Void, Never>] = []

    init(outcomes: [Result<ChatMessage, Error>], gateBeforeAttempt: Int? = nil, gate: AsyncGate? = nil) {
        self.outcomes = outcomes
        self.gateBeforeAttempt = gateBeforeAttempt
        self.gate = gate
    }

    func waitUntilGated() async {
        if gated { return }
        await withCheckedContinuation { gatedWaiters.append($0) }
    }

    private func next(_ call: IdempotentSendCall, key: String?) async throws -> ChatMessage {
        calls.append(call)
        keys.append(key)
        if calls.count == gateBeforeAttempt, let gate {
            gated = true
            gatedWaiters.forEach { $0.resume() }
            gatedWaiters.removeAll()
            await gate.wait()
        }
        guard !outcomes.isEmpty else { throw NetworkFailure.http(statusCode: 400, message: "no outcome") }
        return try outcomes.removeFirst().get()
    }

    func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, idempotencyKey: String?, token: String) async throws -> ChatMessage {
        try await next(.text, key: idempotencyKey)
    }

    func sendRichMessage(
        roomID: String, content: String?, parts: [OutgoingMessagePart], quotedMessageID: String?, idempotencyKey: String?, token: String
    ) async throws -> ChatMessage {
        try await next(.rich, key: idempotencyKey)
    }

    func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, token: String) async throws -> ChatMessage {
        try await next(.text, key: nil)
    }

    func sendRichMessage(roomID: String, content: String?, parts: [OutgoingMessagePart], quotedMessageID: String?, token: String) async throws -> ChatMessage {
        try await next(.rich, key: nil)
    }

    func fetchChats(token: String) async throws -> [ChatSummary] { [] }
    func loadMessages(roomID: String, token: String, limit: Int, beforeID: String?, sinceID: String?) async throws -> [ChatMessage] { [] }
    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {}
    func deleteChat(roomID: String, token: String) async throws {}
    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .invalidResponse, message: "unused")
    }
    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {}
    func addMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func removeMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] { [] }
}
