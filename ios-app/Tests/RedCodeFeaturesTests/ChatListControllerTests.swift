import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

@MainActor
final class ChatListControllerTests: XCTestCase {
    func testRefreshChatsUsesRemoteResultsAndPersistsCache() async throws {
        let cache = GRDBChatSummaryCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        try cache.saveChats([
            RedCodeChatSummaryDraft(roomID: "cached", roomType: "private", displayName: "Cached")
        ])
        let api = MockChatAPIService(chats: [
            ChatSummary(
                roomID: "remote",
                displayName: "Remote",
                roomType: .group,
                lastMessageID: "m1",
                lastMessagePreview: "hello",
                lastMessageAt: Date(timeIntervalSince1970: 200)
            ),
        ])
        let controller = ChatListController(api: api, cacheStore: cache)

        try await controller.refreshChats(token: "access-token")

        XCTAssertEqual(controller.chats.map(\.roomID), ["remote"])
        XCTAssertEqual(try cache.loadChats().map(\.roomID), ["remote"])
        XCTAssertFalse(controller.isLoading)
        XCTAssertNil(controller.errorMessage)
        let calls = await api.calls
        XCTAssertEqual(calls, [.fetchChats(token: "access-token")])
    }

    func testFriendSystemMessageDoesNotCountUnreadButRealMessagesDo() throws {
        let cache = GRDBChatSummaryCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        let controller = ChatListController(api: MockChatAPIService(), cacheStore: cache)
        let system = ChatMessage(
            id: "sys1",
            roomID: "r-new",
            senderID: "u2",
            senderName: "Ana",
            content: "你与 Ana 已成为好友，开始聊天吧！",
            messageType: .system,
            timestamp: Date(timeIntervalSince1970: 100)
        )
        try controller.applyIncomingMessage(system, currentUserID: "u1")
        XCTAssertEqual(controller.chats.first?.unreadCount, 0, "新会话的好友系统消息不计未读")

        let more = ChatMessage(
            id: "sys2",
            roomID: "r-new",
            senderID: "u2",
            senderName: "Ana",
            content: "你与 Ana 已成为好友，开始聊天吧！",
            messageType: .system,
            timestamp: Date(timeIntervalSince1970: 150)
        )
        try controller.applyIncomingMessage(more, currentUserID: "u1")
        XCTAssertEqual(controller.chats.first?.unreadCount, 0, "已有会话的系统消息也不计未读")

        let real = ChatMessage(
            id: "m1",
            roomID: "r-new",
            senderID: "u2",
            senderName: "Ana",
            content: "hola",
            timestamp: Date(timeIntervalSince1970: 200)
        )
        try controller.applyIncomingMessage(real, currentUserID: "u1")
        XCTAssertEqual(controller.chats.first?.unreadCount, 1)
    }

    func testIncomingMessageUpdatesChatPreviewAndUnreadWithoutDoubleCountingDuplicateLatest() throws {
        let cache = GRDBChatSummaryCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        let controller = ChatListController(api: MockChatAPIService(), cacheStore: cache)
        try controller.upsertChatSummary(
            ChatSummary(
                roomID: "r1",
                displayName: "Alice",
                roomType: .privateChat,
                unreadCount: 1,
                lastMessageID: "old",
                lastMessagePreview: "old",
                lastMessageAt: Date(timeIntervalSince1970: 100)
            )
        )

        let incoming = ChatMessage(
            id: "m1",
            roomID: "r1",
            senderID: "u2",
            senderName: "Alice",
            content: "new message",
            timestamp: Date(timeIntervalSince1970: 200)
        )
        try controller.applyIncomingMessage(incoming, currentUserID: "u1")
        try controller.applyIncomingMessage(incoming, currentUserID: "u1")

        let chat = try XCTUnwrap(controller.chats.first)
        XCTAssertEqual(chat.lastMessageID, "m1")
        XCTAssertEqual(chat.lastMessagePreview, "new message")
        XCTAssertEqual(chat.unreadCount, 2)
        XCTAssertEqual(try cache.loadChats().first?.lastMessageID, "m1")

        try controller.applyMessageRead(roomID: "r1", readerID: "u1", currentUserID: "u1")
        XCTAssertEqual(controller.chats.first?.unreadCount, 0)
    }

    // MARK: Y1 补发与重连补拉重叠：按 ID 去重、按时间决定预览

    private func makeReplayController(unread: Int = 0) throws -> (ChatListController, GRDBChatSummaryCacheStore) {
        let cache = GRDBChatSummaryCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        let controller = ChatListController(api: MockChatAPIService(), cacheStore: cache)
        try controller.upsertChatSummary(
            ChatSummary(
                roomID: "r1",
                displayName: "Alice",
                roomType: .privateChat,
                unreadCount: unread,
                lastMessageID: "m100",
                lastMessagePreview: "snapshot",
                lastMessageAt: Date(timeIntervalSince1970: 100)
            )
        )
        return (controller, cache)
    }

    private func incoming(_ id: String, at seconds: TimeInterval, content: String? = nil, sender: String = "u2") -> ChatMessage {
        ChatMessage(
            id: id,
            roomID: "r1",
            senderID: sender,
            senderName: "Alice",
            content: content ?? id,
            timestamp: Date(timeIntervalSince1970: seconds)
        )
    }

    func testReplayedDuplicateFramesDoNotAddUnread() throws {
        let (controller, cache) = try makeReplayController()
        try controller.applyIncomingMessage(incoming("m200", at: 200), currentUserID: "u1")
        try controller.applyIncomingMessage(incoming("m300", at: 300), currentUserID: "u1")
        XCTAssertEqual(controller.chats.first?.unreadCount, 2)

        // 补发：非最新一条与最新一条各再来一帧。
        try controller.applyIncomingMessage(incoming("m200", at: 200), currentUserID: "u1")
        try controller.applyIncomingMessage(incoming("m300", at: 300), currentUserID: "u1")
        try controller.applyIncomingMessage(incoming("m200", at: 200), currentUserID: "u1")

        let chat = try XCTUnwrap(controller.chats.first)
        XCTAssertEqual(chat.unreadCount, 2, "重复帧不计未读")
        XCTAssertEqual(chat.lastMessageID, "m300")
        XCTAssertEqual(chat.lastMessagePreview, "m300")
        XCTAssertEqual(try cache.loadChats().first?.unreadCount, 2)
    }

    func testOlderReplayAfterSnapshotDoesNotOverridePreviewOrAddUnread() async throws {
        let cache = GRDBChatSummaryCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        // 重连补拉：服务端快照已包含 m200（最新 m300，未读 2）。
        let api = MockChatAPIService(chats: [
            ChatSummary(
                roomID: "r1",
                displayName: "Alice",
                roomType: .privateChat,
                unreadCount: 2,
                lastMessageID: "m300",
                lastMessagePreview: "m300",
                lastMessageAt: Date(timeIntervalSince1970: 300)
            ),
            ChatSummary(
                roomID: "r2",
                displayName: "Bob",
                roomType: .privateChat,
                lastMessageID: "b250",
                lastMessagePreview: "b250",
                lastMessageAt: Date(timeIntervalSince1970: 250)
            ),
        ])
        let controller = ChatListController(api: api, cacheStore: cache)
        try await controller.refreshChats(token: "t")
        XCTAssertEqual(controller.chats.map(\.roomID), ["r1", "r2"])

        // 补发的较早消息晚到（快照前从未实时收到过）。
        try controller.applyIncomingMessage(incoming("m200", at: 200, content: "older"), currentUserID: "u1")

        let chat = try XCTUnwrap(controller.chats.first { $0.roomID == "r1" })
        XCTAssertEqual(chat.lastMessageID, "m300", "较早消息不覆盖预览")
        XCTAssertEqual(chat.lastMessagePreview, "m300")
        XCTAssertEqual(chat.unreadCount, 2, "快照未读已包含较早消息，不再 +1")
        XCTAssertEqual(controller.chats.map(\.roomID), ["r1", "r2"], "排序不变")
    }

    func testOlderMessageNeverCountedIsCountedWithoutOverridingPreview() throws {
        let (controller, _) = try makeReplayController()
        // 快照之后：较新的 m300 先到，较早的 m200 后到，两条都没计过。
        try controller.applyIncomingMessage(incoming("m300", at: 300), currentUserID: "u1")
        try controller.applyIncomingMessage(incoming("m200", at: 200), currentUserID: "u1")

        let chat = try XCTUnwrap(controller.chats.first)
        XCTAssertEqual(chat.lastMessageID, "m300")
        XCTAssertEqual(chat.unreadCount, 2, "未计过的较早消息计入未读")

        // 早于快照（已核算）的补发不计。
        try controller.applyIncomingMessage(incoming("m050", at: 50), currentUserID: "u1")
        XCTAssertEqual(controller.chats.first?.unreadCount, 2)
        XCTAssertEqual(controller.chats.first?.lastMessageID, "m300")
    }

    func testOlderMessageAfterReadDoesNotAddUnread() throws {
        let (controller, _) = try makeReplayController()
        try controller.applyIncomingMessage(incoming("m300", at: 300), currentUserID: "u1")
        try controller.applyMessageRead(roomID: "r1", readerID: "u1", currentUserID: "u1")
        XCTAssertEqual(controller.chats.first?.unreadCount, 0)

        // 已读是水位语义：读到 m300 之后到达的较早消息也已读。
        try controller.applyIncomingMessage(incoming("m200", at: 200), currentUserID: "u1")
        XCTAssertEqual(controller.chats.first?.unreadCount, 0)
        XCTAssertEqual(controller.chats.first?.lastMessageID, "m300")
    }

    func testOutOfOrderArrivalEndsWithNewestPreview() throws {
        let (controller, _) = try makeReplayController()
        let shuffled: [(String, TimeInterval)] = [("m400", 400), ("m200", 200), ("m500", 500), ("m300", 300), ("m400", 400), ("m200", 200)]
        for (id, at) in shuffled {
            try controller.applyIncomingMessage(incoming(id, at: at), currentUserID: "u1")
        }
        let chat = try XCTUnwrap(controller.chats.first)
        XCTAssertEqual(chat.lastMessageID, "m500")
        XCTAssertEqual(chat.lastMessagePreview, "m500")
        XCTAssertEqual(chat.lastMessageAt, Date(timeIntervalSince1970: 500))
        XCTAssertEqual(chat.unreadCount, 4, "4 条不同消息各计一次")
    }

    func testSameTimestampUsesMessageIDOrder() throws {
        let (controller, _) = try makeReplayController()
        let a = "019a0000-0000-7000-8000-00000000000a"
        let b = "019a0000-0000-7000-8000-00000000000b"
        try controller.applyIncomingMessage(incoming(b, at: 200), currentUserID: "u1")
        try controller.applyIncomingMessage(incoming(a, at: 200), currentUserID: "u1")
        XCTAssertEqual(controller.chats.first?.lastMessageID, b, "同一时间按 ID 取较大的为最新")
        XCTAssertEqual(controller.chats.first?.unreadCount, 2)
    }

    func testNormalNewMessagesStillUpdatePreviewSortAndUnread() throws {
        let (controller, _) = try makeReplayController(unread: 1)
        try controller.upsertChatSummary(
            ChatSummary(
                roomID: "r2",
                displayName: "Bob",
                roomType: .privateChat,
                lastMessageID: "b150",
                lastMessagePreview: "b150",
                lastMessageAt: Date(timeIntervalSince1970: 150)
            )
        )
        XCTAssertEqual(controller.chats.map(\.roomID), ["r2", "r1"])

        try controller.applyIncomingMessage(incoming("m200", at: 200, content: "hola"), currentUserID: "u1")
        XCTAssertEqual(controller.chats.map(\.roomID), ["r1", "r2"], "新消息把会话顶到最前")
        XCTAssertEqual(controller.chats.first?.lastMessagePreview, "hola")
        XCTAssertEqual(controller.chats.first?.unreadCount, 2)

        // 自己发的新消息改预览但不计未读。
        try controller.applyIncomingMessage(incoming("m210", at: 210, content: "mine", sender: "u1"), currentUserID: "u1")
        XCTAssertEqual(controller.chats.first?.lastMessagePreview, "mine")
        XCTAssertEqual(controller.chats.first?.unreadCount, 2)
    }

    func testDuplicateLatestStillRefreshesPreviewContent() throws {
        let (controller, _) = try makeReplayController()
        try controller.applyIncomingMessage(incoming("m200", at: 200, content: "before"), currentUserID: "u1")
        try controller.applyIncomingMessage(incoming("m200", at: 200, content: "after"), currentUserID: "u1")
        XCTAssertEqual(controller.chats.first?.lastMessagePreview, "after")
        XCTAssertEqual(controller.chats.first?.unreadCount, 1)
    }

    func testDeleteChatRollsBackLocalStateWhenAPIRequestFails() async throws {
        let cache = GRDBChatSummaryCacheStore(
            database: try RedCodeDatabase.makeDatabase(inMemory: true)
        )
        let api = MockChatAPIService(deleteError: TestFailure.deleteFailed)
        let controller = ChatListController(api: api, cacheStore: cache)
        try controller.upsertChatSummary(
            ChatSummary(roomID: "r1", displayName: "Alice", roomType: .privateChat)
        )

        do {
            try await controller.deleteChat(roomID: "r1", token: "access-token")
            XCTFail("Expected delete failure")
        } catch TestFailure.deleteFailed {
            // expected
        }

        XCTAssertEqual(controller.chats.map(\.roomID), ["r1"])
        XCTAssertEqual(try cache.loadChats().map(\.roomID), ["r1"])
        XCTAssertNotNil(controller.errorMessage)
    }
}

private enum ChatAPICall: Equatable, Sendable {
    case fetchChats(token: String)
    case deleteChat(roomID: String, token: String)
}

private enum TestFailure: Error {
    case deleteFailed
}

private actor MockChatAPIService: ChatAPIService {
    private(set) var calls: [ChatAPICall] = []

    private let chats: [ChatSummary]
    private let deleteError: Error?

    init(chats: [ChatSummary] = [], deleteError: Error? = nil) {
        self.chats = chats
        self.deleteError = deleteError
    }

    func fetchChats(token: String) async throws -> [ChatSummary] {
        calls.append(.fetchChats(token: token))
        return chats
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

    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {}

    func deleteChat(roomID: String, token: String) async throws {
        calls.append(.deleteChat(roomID: roomID, token: token))
        if let deleteError {
            throw deleteError
        }
    }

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
        []
    }
}
