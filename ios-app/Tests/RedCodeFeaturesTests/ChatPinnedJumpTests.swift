import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 置顶栏状态 + 点置顶跳转（已加载 / 未加载 around_id / 404）。
@MainActor
final class ChatPinnedJumpTests: XCTestCase {
    private func makeController(_ api: PinnedMockChatAPIService) throws -> (ChatDetailController, GRDBMessageCacheStore) {
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        return (ChatDetailController(api: api, messageCacheStore: cache), cache)
    }

    // MARK: 置顶状态

    func testEnterRoomLoadsPinnedListLatestFirstWithCount() async throws {
        let api = PinnedMockChatAPIService(
            latest: [msg("m90", 90), msg("m91", 91)],
            pinned: [msg("m5", 5, pinned: true, pinnedAt: 200), msg("m90", 90, pinned: true, pinnedAt: 100)]
        )
        let (controller, _) = try makeController(api)

        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        XCTAssertEqual(controller.pinnedMessages.map(\.id), ["m5", "m90"])
        XCTAssertEqual(controller.latestPinnedMessage?.id, "m5")
        XCTAssertEqual(controller.latestPinnedMessage?.content, "content m5")
        let calls = await api.recordedCalls()
        XCTAssertTrue(calls.contains(.fetchPinned(roomID: "r1")))
    }

    /// 进房：消息就绪即结束 loading（页面据此定位未读分隔线 / 未读 @），不等置顶栏请求返回。
    func testEnterRoomEndsLoadingBeforePinnedListArrives() async throws {
        let gate = PinnedRequestGate()
        let api = PinnedMockChatAPIService(
            latest: [msg("m90", 90), msg("m91", 91)],
            pinned: [msg("m90", 90, pinned: true, pinnedAt: 100)],
            pinnedGate: gate
        )
        let (controller, _) = try makeController(api)

        let entering = Task { try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1") }
        await gate.waitUntilReached()
        XCTAssertFalse(controller.isLoading, "置顶请求在途时已不在 loading")
        XCTAssertEqual(controller.messages.map(\.id), ["m90", "m91"])
        XCTAssertTrue(controller.pinnedMessages.isEmpty)

        await gate.open()
        try await entering.value
        XCTAssertEqual(controller.pinnedMessages.map(\.id), ["m90"])
        XCTAssertFalse(controller.isLoading)
    }

    func testPinnedListFallsBackToLoadedMessagesWhenEndpointMissing() async throws {
        let api = PinnedMockChatAPIService(
            latest: [msg("m1", 1, pinned: true, pinnedAt: 10), msg("m2", 2, pinned: true, pinnedAt: 20), msg("m3", 3)],
            pinnedFailure: NetworkFailure(kind: .notFound, message: "404", statusCode: 404)
        )
        let (controller, _) = try makeController(api)

        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        XCTAssertEqual(controller.pinnedMessages.map(\.id), ["m2", "m1"])

        // 回退模式下 pin_update 直接按本地消息重算，不再请求接口。
        try controller.applyPinUpdate(messageID: "m3", isPinned: true, pinnedAt: Date(timeIntervalSince1970: 30), pinnedBy: "u2")
        XCTAssertEqual(controller.pinnedMessages.map(\.id), ["m3", "m2", "m1"])
        await controller.refreshPinnedMessages(token: "t")
        let fetches = await api.recordedCalls().filter { $0 == .fetchPinned(roomID: "r1") }
        XCTAssertEqual(fetches.count, 1)
    }

    func testPinUpdateAndOwnActionsRefreshPinnedList() async throws {
        let api = PinnedMockChatAPIService(latest: [msg("m1", 1), msg("m2", 2)], pinned: [])
        let (controller, _) = try makeController(api)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        XCTAssertTrue(controller.pinnedMessages.isEmpty)

        // 实时 pin_update：本地先更新，再按服务端刷新。
        try controller.applyPinUpdate(messageID: "m1", isPinned: true, pinnedAt: Date(timeIntervalSince1970: 50), pinnedBy: "u2")
        XCTAssertEqual(controller.pinnedMessages.map(\.id), ["m1"])
        await api.setPinned([msg("m1", 1, pinned: true, pinnedAt: 50), msg("m-old", 0, pinned: true, pinnedAt: 40)])
        await controller.refreshPinnedMessages(token: "t")
        XCTAssertEqual(controller.pinnedMessages.map(\.id), ["m1", "m-old"])

        // 自己取消置顶：乐观移除，成功后刷新。
        await api.setPinned([msg("m-old", 0, pinned: true, pinnedAt: 40)])
        try await controller.setMessagePinned(messageID: "m1", pinned: false, token: "t")
        XCTAssertEqual(controller.pinnedMessages.map(\.id), ["m-old"])
        let calls = await api.recordedCalls()
        XCTAssertTrue(calls.contains(.setPinned(messageID: "m1", pinned: false)))
        XCTAssertEqual(calls.last, .fetchPinned(roomID: "r1"))

        // 自己置顶：成功后刷新为服务端顺序。
        await api.setPinned([msg("m2", 2, pinned: true, pinnedAt: 60), msg("m-old", 0, pinned: true, pinnedAt: 40)])
        try await controller.setMessagePinned(messageID: "m2", pinned: true, token: "t")
        XCTAssertEqual(controller.pinnedMessages.map(\.id), ["m2", "m-old"])
    }

    func testFailedUnpinRestoresPinnedList() async throws {
        let api = PinnedMockChatAPIService(
            latest: [msg("m1", 1, pinned: true, pinnedAt: 10)],
            pinned: [msg("m1", 1, pinned: true, pinnedAt: 10)],
            setPinnedFailure: NetworkFailure(kind: .forbidden, message: "403", statusCode: 403)
        )
        let (controller, _) = try makeController(api)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        do {
            try await controller.setMessagePinned(messageID: "m1", pinned: false, token: "t")
            XCTFail("403 must throw")
        } catch {}
        XCTAssertEqual(controller.pinnedMessages.map(\.id), ["m1"])
        XCTAssertEqual(controller.messages.first?.isPinned, true)
    }

    func testDeletedPinnedMessageLeavesPinnedBar() async throws {
        let api = PinnedMockChatAPIService(latest: [msg("m1", 1, pinned: true)], pinned: [msg("m1", 1, pinned: true)])
        let (controller, _) = try makeController(api)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        try controller.applyMessageUpdate(messageID: "m1", isDeleted: true)
        XCTAssertTrue(controller.pinnedMessages.isEmpty)
    }

    // MARK: 跳转

    func testJumpToLoadedMessageEmitsNewRequestOnEveryTap() async throws {
        let api = PinnedMockChatAPIService(latest: [msg("m1", 1), msg("m2", 2)], pinned: [msg("m1", 1, pinned: true)])
        let (controller, _) = try makeController(api)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        let first = await controller.jumpToMessage(messageID: "m1", token: "t")
        let firstRequest = try XCTUnwrap(controller.jumpRequest)
        let second = await controller.jumpToMessage(messageID: "m1", token: "t")
        let secondRequest = try XCTUnwrap(controller.jumpRequest)

        XCTAssertEqual(first, .scrolled("m1"))
        XCTAssertEqual(second, .scrolled("m1"))
        XCTAssertEqual(firstRequest.messageID, "m1")
        XCTAssertEqual(secondRequest.messageID, "m1")
        XCTAssertNotEqual(firstRequest, secondRequest)
        let aroundCalls = await api.recordedCalls().filter { if case .around = $0 { return true }; return false }
        XCTAssertTrue(aroundCalls.isEmpty)
    }

    func testJumpToUnloadedMessageShowsContextWithoutTouchingCache() async throws {
        let latest = (90...99).map { msg("m\($0)", TimeInterval($0)) }
        let api = PinnedMockChatAPIService(
            latest: latest,
            pinned: [msg("m10", 10, pinned: true)],
            around: ["m10": (5...15).map { msg("m\($0)", TimeInterval($0)) }]
        )
        let (controller, cache) = try makeController(api)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        let cachedBefore = try cache.loadMessages(roomID: "r1").map(\.id)

        let outcome = await controller.jumpToMessage(messageID: "m10", token: "t")

        XCTAssertEqual(outcome, .loadedContext("m10"))
        XCTAssertEqual(controller.jumpRequest?.messageID, "m10")
        XCTAssertTrue(controller.isViewingContext)
        XCTAssertEqual(controller.displayedMessages.map(\.id), (5...15).map { "m\($0)" })
        XCTAssertEqual(controller.message(withID: "m10")?.content, "content m10")
        // 最新消息页与本地缓存都不被上下文窗口污染。
        XCTAssertEqual(controller.messages.map(\.id), latest.map(\.id))
        XCTAssertEqual(try cache.loadMessages(roomID: "r1").map(\.id), cachedBefore)
        let calls = await api.recordedCalls()
        XCTAssertTrue(calls.contains(.around(messageID: "m10", limit: ChatDetailController.jumpContextLimit)))

        // 新消息照常进入最新消息页；回到最新后列表恢复。
        try controller.applyIncomingMessage(msg("m100", 100))
        XCTAssertEqual(controller.displayedMessages.count, 11)
        controller.returnToLatestMessages()
        XCTAssertFalse(controller.isViewingContext)
        XCTAssertEqual(controller.displayedMessages.last?.id, "m100")

        // 再次点同一条（已不在列表）会重新拉上下文并再次定位。
        let again = await controller.jumpToMessage(messageID: "m10", token: "t")
        XCTAssertEqual(again, .loadedContext("m10"))
        XCTAssertTrue(controller.isViewingContext)
        // 已在上下文窗口里的消息直接滚动，不再请求。
        let inside = await controller.jumpToMessage(messageID: "m12", token: "t")
        XCTAssertEqual(inside, .scrolled("m12"))
        let aroundCalls = await api.recordedCalls().filter { if case .around = $0 { return true }; return false }
        XCTAssertEqual(aroundCalls.count, 2)

        // 跳到已加载的最新消息时自动退出上下文窗口。
        let back = await controller.jumpToMessage(messageID: "m95", token: "t")
        XCTAssertEqual(back, .scrolled("m95"))
        XCTAssertFalse(controller.isViewingContext)
    }

    func testJumpContextOverlappingLoadedMessagesMergesIntoLatestPage() async throws {
        let api = PinnedMockChatAPIService(
            latest: (90...99).map { msg("m\($0)", TimeInterval($0)) },
            pinned: [],
            around: ["m85": (80...92).map { msg("m\($0)", TimeInterval($0)) }]
        )
        let (controller, cache) = try makeController(api)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        let outcome = await controller.jumpToMessage(messageID: "m85", token: "t")

        XCTAssertEqual(outcome, .loadedContext("m85"))
        XCTAssertFalse(controller.isViewingContext)
        XCTAssertEqual(controller.messages.map(\.id), (80...99).map { "m\($0)" })
        XCTAssertEqual(try cache.loadMessages(roomID: "r1").count, 20)
        XCTAssertEqual(controller.jumpRequest?.messageID, "m85")
    }

    func testJumpToRemovedMessageShowsNoticeAndDropsItFromPinnedBar() async throws {
        let api = PinnedMockChatAPIService(
            latest: [msg("m90", 90)],
            pinned: [msg("gone", 1, pinned: true), msg("m90", 90, pinned: true)],
            aroundFailure: NetworkFailure(kind: .notFound, message: "404", statusCode: 404)
        )
        let (controller, _) = try makeController(api)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        let outcome = await controller.jumpToMessage(messageID: "gone", token: "t")

        XCTAssertEqual(outcome, .unavailable)
        XCTAssertEqual(controller.jumpNotice, RedCodeL10n.string("chat_pinned_message_unavailable"))
        XCTAssertNotEqual(controller.jumpNotice, "chat_pinned_message_unavailable")
        XCTAssertNil(controller.jumpRequest)
        XCTAssertFalse(controller.isViewingContext)
        XCTAssertEqual(controller.pinnedMessages.map(\.id), ["m90"])
        XCTAssertNil(controller.errorMessage)
        controller.clearJumpNotice()
        XCTAssertNil(controller.jumpNotice)
    }

    func testOldServerIgnoringAroundIDIsTreatedAsUnavailable() async throws {
        // 旧服务端忽略 around_id，只返回最新一页（不含目标）。
        let api = PinnedMockChatAPIService(
            latest: [msg("m90", 90)],
            pinned: [],
            around: ["m10": [msg("m90", 90), msg("m91", 91)]]
        )
        let (controller, _) = try makeController(api)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        let outcome = await controller.jumpToMessage(messageID: "m10", token: "t")

        XCTAssertEqual(outcome, .unavailable)
        XCTAssertNotNil(controller.jumpNotice)
        XCTAssertEqual(controller.messages.map(\.id), ["m90"])
    }

    func testJumpNetworkFailureShowsErrorWithoutNotice() async throws {
        let api = PinnedMockChatAPIService(
            latest: [msg("m90", 90)],
            pinned: [],
            aroundFailure: NetworkFailure(kind: .offline, message: "offline")
        )
        let (controller, _) = try makeController(api)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")

        let outcome = await controller.jumpToMessage(messageID: "m10", token: "t")

        XCTAssertEqual(outcome, .failed)
        XCTAssertNil(controller.jumpNotice)
        XCTAssertNotNil(controller.errorMessage)
        XCTAssertFalse(controller.isJumping)
    }

    func testLeaveRoomClearsPinnedAndContextState() async throws {
        let api = PinnedMockChatAPIService(
            latest: [msg("m90", 90)],
            pinned: [msg("m10", 10, pinned: true)],
            around: ["m10": [msg("m10", 10)]]
        )
        let (controller, _) = try makeController(api)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "u1")
        await controller.jumpToMessage(messageID: "m10", token: "t")
        XCTAssertTrue(controller.isViewingContext)

        controller.leaveRoom()

        XCTAssertTrue(controller.pinnedMessages.isEmpty)
        XCTAssertNil(controller.contextMessages)
        XCTAssertNil(controller.jumpRequest)
    }

    // MARK: 展示文案

    func testPinnedPresentationShowsFullTextAndMediaLabels() {
        let long = String(repeating: "texto largo ", count: 40) + "\nsegunda línea"
        let text = msg("t", 1, content: long)
        XCTAssertEqual(ChatPinnedPresentation.fullText(text), long.trimmingCharacters(in: .whitespacesAndNewlines))
        XCTAssertFalse(ChatPinnedPresentation.previewLine(text).contains("\n"))

        let file = ChatMessage(
            id: "f", roomID: "r1", senderID: "u2", senderName: "Alice", content: "",
            messageType: .file, timestamp: Date(timeIntervalSince1970: 1),
            parts: [ChatMessagePart(position: 0, partType: .file, attachment: ChatMessageAttachment(key: "k", name: "informe.pdf"))]
        )
        XCTAssertEqual(
            ChatPinnedPresentation.fullText(file),
            "\(RedCodeL10n.string("chat_preview_file")) informe.pdf"
        )
        let image = ChatMessage(
            id: "i", roomID: "r1", senderID: "u2", senderName: "Alice", content: "pie de foto",
            messageType: .image, timestamp: Date(timeIntervalSince1970: 1)
        )
        XCTAssertEqual(ChatPinnedPresentation.fullText(image), "\(RedCodeL10n.string("chat_preview_image")) pie de foto")
        XCTAssertEqual(ChatPinnedPresentation.title(count: 1), RedCodeL10n.string("chat_pinned_label"))
        XCTAssertNotEqual(ChatPinnedPresentation.title(count: 3), ChatPinnedPresentation.title(count: 1))
        XCTAssertTrue(ChatPinnedPresentation.title(count: 3).contains("3"))
    }

    func testPinnedStringsAreLocalizedWithoutChineseOutsideZh() throws {
        let keys = [
            "chat_pinned_label", "chat_pinned_count", "chat_pinned_list_title",
            "chat_pinned_message_unavailable", "chat_back_to_latest", "chat_pinned_open_hint",
        ]
        let han = try NSRegularExpression(pattern: "\\p{Han}")
        for language in AppLanguage.allCases {
            for key in keys {
                let value = RedCodeL10n.string(key, language: language)
                XCTAssertNotEqual(value, key, "\(language) missing \(key)")
                let range = NSRange(value.startIndex..., in: value)
                let hasHan = han.firstMatch(in: value, range: range) != nil
                if language.languageTag.hasPrefix("zh") || language.languageTag.hasPrefix("ja") {
                    continue
                }
                XCTAssertFalse(hasHan, "\(language) leaks Chinese in \(key): \(value)")
            }
        }
    }
}

// MARK: - 测试替身

private func msg(
    _ id: String,
    _ seconds: TimeInterval,
    content: String? = nil,
    pinned: Bool = false,
    pinnedAt: TimeInterval? = nil
) -> ChatMessage {
    ChatMessage(
        id: id,
        roomID: "r1",
        senderID: "u2",
        senderName: "Alice",
        content: content ?? "content \(id)",
        timestamp: Date(timeIntervalSince1970: seconds),
        isPinned: pinned,
        pinnedAt: pinnedAt.map { Date(timeIntervalSince1970: $0) }
    )
}

enum PinnedMockCall: Equatable, Sendable {
    case loadLatest
    case fetchPinned(roomID: String)
    case around(messageID: String, limit: Int)
    case setPinned(messageID: String, pinned: Bool)
}

/// 让置顶列表请求停在半途，测试据此观察“请求在途时”的控制器状态。
actor PinnedRequestGate {
    private var reached = false
    private var opened = false
    private var reachWaiters: [CheckedContinuation<Void, Never>] = []
    private var openWaiters: [CheckedContinuation<Void, Never>] = []

    func pass() async {
        reached = true
        reachWaiters.forEach { $0.resume() }
        reachWaiters = []
        if !opened { await withCheckedContinuation { openWaiters.append($0) } }
    }

    func waitUntilReached() async {
        if !reached { await withCheckedContinuation { reachWaiters.append($0) } }
    }

    func open() {
        opened = true
        openWaiters.forEach { $0.resume() }
        openWaiters = []
    }
}

actor PinnedMockChatAPIService: ChatAPIService {
    private var calls: [PinnedMockCall] = []
    private let latest: [ChatMessage]
    private var pinned: [ChatMessage]
    private let pinnedFailure: NetworkFailure?
    private let around: [String: [ChatMessage]]
    private let aroundFailure: NetworkFailure?
    private let setPinnedFailure: NetworkFailure?
    private let pinnedGate: PinnedRequestGate?

    init(
        latest: [ChatMessage],
        pinned: [ChatMessage] = [],
        pinnedFailure: NetworkFailure? = nil,
        around: [String: [ChatMessage]] = [:],
        aroundFailure: NetworkFailure? = nil,
        setPinnedFailure: NetworkFailure? = nil,
        pinnedGate: PinnedRequestGate? = nil
    ) {
        self.latest = latest
        self.pinned = pinned
        self.pinnedFailure = pinnedFailure
        self.around = around
        self.aroundFailure = aroundFailure
        self.setPinnedFailure = setPinnedFailure
        self.pinnedGate = pinnedGate
    }

    func setPinned(_ messages: [ChatMessage]) { pinned = messages }
    func recordedCalls() -> [PinnedMockCall] { calls }

    func fetchPinnedMessages(roomID: String, token: String) async throws -> [ChatMessage] {
        calls.append(.fetchPinned(roomID: roomID))
        await pinnedGate?.pass()
        if let pinnedFailure { throw pinnedFailure }
        return pinned
    }

    func loadMessagesAround(roomID: String, messageID: String, limit: Int, token: String) async throws -> [ChatMessage] {
        calls.append(.around(messageID: messageID, limit: limit))
        if let aroundFailure { throw aroundFailure }
        guard let window = around[messageID] else {
            throw NetworkFailure(kind: .notFound, message: "404", statusCode: 404)
        }
        return window
    }

    func fetchChats(token: String) async throws -> [ChatSummary] { [] }

    func loadMessages(roomID: String, token: String, limit: Int, beforeID: String?, sinceID: String?) async throws -> [ChatMessage] {
        calls.append(.loadLatest)
        return latest
    }

    func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, token: String) async throws -> ChatMessage {
        ChatMessage(id: "sent", roomID: roomID, senderID: "u1", senderName: "Me", content: content, timestamp: Date())
    }

    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {}
    func deleteChat(roomID: String, token: String) async throws {}

    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage {
        ChatMessage(id: messageID, roomID: roomID, senderID: "u1", senderName: "Me", content: "",
            timestamp: Date(timeIntervalSince1970: 1), isDeleted: true)
    }

    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {
        calls.append(.setPinned(messageID: messageID, pinned: pinned))
        if let setPinnedFailure { throw setPinnedFailure }
    }

    func addMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func removeMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] { [] }
}
