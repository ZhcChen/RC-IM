import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 024 FR-005：实时消息本地增量更新会话的 @ 数与“最早一条未读 @”，已读水位推进时下降。
@MainActor
final class ChatMentionUnreadTests: XCTestCase {
    private let me = "u1"

    private func makeController(
        chat: ChatSummary = ChatSummary(
            roomID: "g1", displayName: "G", roomType: .group, unreadCount: 0,
            lastMessageID: "old", lastMessagePreview: "old", lastMessageAt: Date(timeIntervalSince1970: 100)
        )
    ) throws -> ChatListController {
        let cache = GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let controller = ChatListController(api: MockChatDetailAPIService(), cacheStore: cache)
        try controller.upsertChatSummary(chat)
        return controller
    }

    private func message(
        _ id: String, at seconds: TimeInterval, sender: String = "u2", room: String = "g1",
        mentions: [String] = [], all: Bool = false, type: ChatMessageType = .text, deleted: Bool = false
    ) -> ChatMessage {
        ChatMessage(
            id: id, roomID: room, senderID: sender, senderName: "Ana", content: "@x hi", messageType: type,
            timestamp: Date(timeIntervalSince1970: seconds), isDeleted: deleted,
            meta: ChatMessageMeta(mentionedUserIDs: mentions, mentionAll: all)
        )
    }

    func testIncomingMentionCountsAndTracksEarliest() throws {
        let controller = try makeController()
        try controller.applyIncomingMessage(message("m1", at: 200, mentions: [me]), currentUserID: me)
        try controller.applyIncomingMessage(message("m2", at: 210), currentUserID: me)
        try controller.applyIncomingMessage(message("m3", at: 220, all: true), currentUserID: me)

        let row = try XCTUnwrap(controller.chats.first)
        XCTAssertEqual(row.unreadCount, 3)
        XCTAssertEqual(row.unreadMentionCount, 2)
        XCTAssertEqual(row.firstUnreadMentionMessageID, "m1")
    }

    func testOutOfOrderEarlierMentionBecomesFirst() throws {
        let controller = try makeController()
        try controller.applyIncomingMessage(message("m5", at: 250, mentions: [me]), currentUserID: me)
        try controller.applyIncomingMessage(message("m3", at: 230, mentions: [me]), currentUserID: me)
        XCTAssertEqual(controller.chats.first?.unreadMentionCount, 2)
        XCTAssertEqual(controller.chats.first?.firstUnreadMentionMessageID, "m3")
    }

    func testMentionNotCountedForOwnMessagesOtherPeopleSystemDeletedDuplicatesAndPrivateChats() throws {
        let controller = try makeController()
        try controller.applyIncomingMessage(message("a", at: 200, sender: me, mentions: [me]), currentUserID: me)
        try controller.applyIncomingMessage(message("b", at: 210, mentions: ["u9"]), currentUserID: me)
        try controller.applyIncomingMessage(message("c", at: 220, mentions: [me], type: .system), currentUserID: me)
        try controller.applyIncomingMessage(message("d", at: 230, mentions: [me], deleted: true), currentUserID: me)
        XCTAssertEqual(controller.chats.first?.unreadMentionCount, 0)
        XCTAssertNil(controller.chats.first?.firstUnreadMentionMessageID)

        let dup = message("e", at: 240, mentions: [me])
        try controller.applyIncomingMessage(dup, currentUserID: me)
        try controller.applyIncomingMessage(dup, currentUserID: me)
        try controller.applyIncomingMessage(message("f", at: 250), currentUserID: me)
        try controller.applyIncomingMessage(dup, currentUserID: me)
        XCTAssertEqual(controller.chats.first?.unreadMentionCount, 1, "同一条消息重复到达只计一次")

        let privateController = try makeController(chat: ChatSummary(
            roomID: "p1", displayName: "P", roomType: .privateChat,
            lastMessageID: "old", lastMessageAt: Date(timeIntervalSince1970: 100)
        ))
        try privateController.applyIncomingMessage(message("pm", at: 200, room: "p1", mentions: [me]), currentUserID: me)
        XCTAssertEqual(privateController.chats.first?.unreadMentionCount, 0, "私聊没有 @ 语义")
    }

    func testOwnReadWatermarkLowersMentionCountAndMovesFirst() throws {
        let controller = try makeController()
        try controller.applyIncomingMessage(message("m1", at: 200, mentions: [me]), currentUserID: me)
        try controller.applyIncomingMessage(message("m2", at: 210), currentUserID: me)
        try controller.applyIncomingMessage(message("m3", at: 220, mentions: [me]), currentUserID: me)

        // 读到 m2：m1 读过，m3 仍未读。
        try controller.applyOwnReadCount(roomID: "g1", unreadCount: 1, readUntil: Date(timeIntervalSince1970: 215))
        var row = try XCTUnwrap(controller.chats.first)
        XCTAssertEqual(row.unreadMentionCount, 1)
        XCTAssertEqual(row.firstUnreadMentionMessageID, "m3")

        // 读完：全部清零。
        try controller.applyOwnReadCount(roomID: "g1", unreadCount: 0, readUntil: Date(timeIntervalSince1970: 225))
        row = try XCTUnwrap(controller.chats.first)
        XCTAssertEqual(row.unreadMentionCount, 0)
        XCTAssertNil(row.firstUnreadMentionMessageID)
    }

    func testReadingPastOnlyTheFirstMentionLeavesTheLaterOne() throws {
        let controller = try makeController()
        try controller.applyIncomingMessage(message("m1", at: 200, mentions: [me]), currentUserID: me)
        for (id, at) in [("m2", 210.0), ("m3", 220.0), ("m4", 230.0)] {
            try controller.applyIncomingMessage(message(id, at: at), currentUserID: me)
        }
        try controller.applyIncomingMessage(message("m5", at: 240, mentions: [me]), currentUserID: me)
        XCTAssertEqual(controller.chats.first?.unreadMentionCount, 2)

        // 未读 4 条（m2…m5）远多于 @ 数，扣减必须靠“m1 的位置已被读到”，而不只是被未读数封顶。
        try controller.applyOwnReadCount(roomID: "g1", unreadCount: 4, readUntil: Date(timeIntervalSince1970: 205))
        XCTAssertEqual(controller.chats.first?.unreadMentionCount, 1)
        XCTAssertEqual(controller.chats.first?.firstUnreadMentionMessageID, "m5")
    }

    func testOtherDeviceReadWithoutCountClearsMentions() throws {
        let controller = try makeController()
        try controller.applyIncomingMessage(message("m1", at: 200, mentions: [me]), currentUserID: me)
        try controller.applyMessageRead(roomID: "g1", readerID: me, currentUserID: me)
        XCTAssertEqual(controller.chats.first?.unreadMentionCount, 0)
        XCTAssertNil(controller.chats.first?.firstUnreadMentionMessageID)
        // 之后新的 @ 重新从 1 计。
        try controller.applyIncomingMessage(message("m2", at: 300, mentions: [me]), currentUserID: me)
        XCTAssertEqual(controller.chats.first?.unreadMentionCount, 1)
        XCTAssertEqual(controller.chats.first?.firstUnreadMentionMessageID, "m2")
    }

    func testSnapshotMentionIsCappedByRemainingUnreadAndKeepsServerFirst() throws {
        var snapshot = ChatSummary(
            roomID: "g1", displayName: "G", roomType: .group, unreadCount: 5,
            lastMessageID: "m9", lastMessagePreview: "x", lastMessageAt: Date(timeIntervalSince1970: 900)
        )
        snapshot.unreadMentionCount = 3
        snapshot.firstUnreadMentionMessageID = "m4"
        let controller = try makeController(chat: snapshot)

        // 服务端说还剩 2 条未读：@ 数不能超过未读数；最早一条仍沿用快照给的。
        try controller.applyOwnReadCount(roomID: "g1", unreadCount: 2, readUntil: Date(timeIntervalSince1970: 500))
        XCTAssertEqual(controller.chats.first?.unreadMentionCount, 2)
        XCTAssertEqual(controller.chats.first?.firstUnreadMentionMessageID, "m4")

        // 实时再来一条 @：在快照基础上 +1，最早一条仍是快照那条。
        try controller.applyIncomingMessage(message("m10", at: 1000, mentions: [me]), currentUserID: me)
        XCTAssertEqual(controller.chats.first?.unreadMentionCount, 3)
        XCTAssertEqual(controller.chats.first?.firstUnreadMentionMessageID, "m4")
    }

    func testLocalReadEstimateUsesExactRemainingMentionsFromDetail() throws {
        var snapshot = ChatSummary(
            roomID: "g1", displayName: "G", roomType: .group, unreadCount: 4,
            lastMessageID: "m9", lastMessagePreview: "x", lastMessageAt: Date(timeIntervalSince1970: 900)
        )
        snapshot.unreadMentionCount = 3
        snapshot.firstUnreadMentionMessageID = "m2"
        let controller = try makeController(chat: snapshot)

        try controller.applyLocalReadEstimate(
            roomID: "g1", readMessage: message("m3", at: 300), remaining: 2,
            remainingMentions: (count: 1, firstID: "m8")
        )
        let row = try XCTUnwrap(controller.chats.first)
        XCTAssertEqual(row.unreadCount, 2)
        XCTAssertEqual(row.unreadMentionCount, 1)
        XCTAssertEqual(row.firstUnreadMentionMessageID, "m8")

        // 精确值只降不升：会话页算出的比当前还多时不上调。
        try controller.applyLocalReadEstimate(
            roomID: "g1", readMessage: message("m4", at: 400), remaining: 2,
            remainingMentions: (count: 5, firstID: "m5")
        )
        XCTAssertEqual(controller.chats.first?.unreadMentionCount, 1)
    }

    func testMergeKeepsLocalMentionsWhenServerOmitsThemButFollowsServerOnEdit() {
        let local = message("m1", at: 200, mentions: ["u1"])
        // 旧服务端 / 漏带字段的入口：增量里没有 @ 信息，保留本地已有的。
        let omitted = message("m1", at: 200)
        XCTAssertEqual(local.merged(with: omitted).mentionedUserIDs, ["u1"])

        // 服务端带了新值：以服务端为准。
        let changed = message("m1", at: 200, mentions: ["u3"], all: true)
        XCTAssertEqual(local.merged(with: changed).mentionedUserIDs, ["u3"])
        XCTAssertTrue(local.merged(with: changed).mentionAll)

        // 编辑后去掉了 @：服务端重算为空，本地不能留着旧值。
        let edited = ChatMessage(
            id: "m1", roomID: "g1", senderID: "u2", senderName: "Ana", content: "plain",
            timestamp: Date(timeIntervalSince1970: 200), isEdited: true, editedAt: Date(timeIntervalSince1970: 300)
        )
        XCTAssertEqual(local.merged(with: edited).mentionedUserIDs, [])
    }

    func testMentionStateSurvivesChatSummaryCacheRoundTrip() throws {
        let cache = GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let first = ChatListController(api: MockChatDetailAPIService(), cacheStore: cache)
        try first.upsertChatSummary(ChatSummary(
            roomID: "g1", displayName: "G", roomType: .group,
            lastMessageID: "old", lastMessageAt: Date(timeIntervalSince1970: 100)
        ))
        try first.applyIncomingMessage(message("m1", at: 200, mentions: [me]), currentUserID: me)

        let second = ChatListController(api: MockChatDetailAPIService(), cacheStore: cache)
        try second.loadCachedChats()
        XCTAssertEqual(second.chats.first?.unreadMentionCount, 1)
        XCTAssertEqual(second.chats.first?.firstUnreadMentionMessageID, "m1")
    }

    func testMentionStateAfterReadReplacesStaleSnapshotFirstIDWhenExactCountMatches() throws {
        var snapshot = ChatSummary(
            roomID: "g1", displayName: "G", roomType: .group, unreadCount: 2,
            lastMessageID: "m9", lastMessagePreview: "x", lastMessageAt: Date(timeIntervalSince1970: 900)
        )
        snapshot.unreadMentionCount = 1
        snapshot.firstUnreadMentionMessageID = "m-old"
        let controller = try makeController(chat: snapshot)

        try controller.applyLocalReadEstimate(
            roomID: "g1", readMessage: message("m3", at: 300), remaining: 1,
            remainingMentions: (count: 1, firstID: "m-new")
        )
        let row = try XCTUnwrap(controller.chats.first)
        XCTAssertEqual(row.unreadMentionCount, 1)
        XCTAssertEqual(row.firstUnreadMentionMessageID, "m-new")
    }

    func testMentionStateAfterReadClearsMentionsWhenUnreadIsZero() throws {
        var snapshot = ChatSummary(
            roomID: "g1", displayName: "G", roomType: .group, unreadCount: 0,
            lastMessageID: "m9", lastMessagePreview: "x", lastMessageAt: Date(timeIntervalSince1970: 900)
        )
        snapshot.unreadMentionCount = 2
        snapshot.firstUnreadMentionMessageID = "m-old"
        let controller = try makeController(chat: snapshot)

        try controller.applyLocalReadEstimate(
            roomID: "g1", readMessage: message("m9", at: 900), remaining: nil,
            remainingMentions: (count: 1, firstID: "m-old")
        )
        let row = try XCTUnwrap(controller.chats.first)
        XCTAssertEqual(row.unreadMentionCount, 0)
        XCTAssertNil(row.firstUnreadMentionMessageID)
    }

    func testRegisterMentionIgnoresStaleFirstIDWhenUnreadMentionCountIsZero() throws {
        var snapshot = ChatSummary(
            roomID: "g1", displayName: "G", roomType: .group, unreadCount: 0,
            lastMessageID: "old", lastMessagePreview: "old", lastMessageAt: Date(timeIntervalSince1970: 100)
        )
        snapshot.unreadMentionCount = 0
        snapshot.firstUnreadMentionMessageID = "m-stale"
        let controller = try makeController(chat: snapshot)

        try controller.applyIncomingMessage(message("m-new", at: 200, mentions: [me]), currentUserID: me)
        let row = try XCTUnwrap(controller.chats.first)
        XCTAssertEqual(row.unreadMentionCount, 1)
        XCTAssertEqual(row.firstUnreadMentionMessageID, "m-new")
    }
}
