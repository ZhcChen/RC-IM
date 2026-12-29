import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

// 018 T093（FR-024）：群资料、成员、群主、好友资料与好友关系事件按 Flutter `_refreshEventTypes` 刷新会话列表与标题。

/// 聊天接口替身：`fetchChats` 返回当前 `chats` 并计数；`gate` 非空时挂起，模拟在途请求。
private actor RefreshChatAPI: ChatAPIService {
    var chats: [ChatSummary] = []
    private(set) var fetchCount = 0
    private var gate: CheckedContinuation<Void, Never>?
    private var holdNext = false

    func setChats(_ list: [ChatSummary]) { chats = list }
    func holdNextFetch() { holdNext = true }
    func release() {
        gate?.resume()
        gate = nil
    }

    func fetchChats(token: String) async throws -> [ChatSummary] {
        fetchCount += 1
        if holdNext {
            holdNext = false
            await withCheckedContinuation { gate = $0 }
        }
        return chats
    }
    func loadMessages(roomID: String, token: String, limit: Int, beforeID: String?, sinceID: String?) async throws -> [ChatMessage] { [] }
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

private struct RefreshSilentSocket: ChatWebSocketService {
    func connect(accessToken: String?) async throws {}
    func disconnect() async {}
    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {}
    func eventStream() async -> AsyncStream<WebSocketServerEvent> { AsyncStream { $0.finish() } }
    func snapshot() async -> WebSocketClientSnapshot { WebSocketClientSnapshot(status: .disconnected) }
}

@MainActor
private final class RecordingGroupRefresher: GroupMemberRefreshing {
    private(set) var refreshedRoomIDs: [String] = []
    func refreshMembers(roomID: String, token: String, currentUserID: String?) async throws {
        refreshedRoomIDs.append(roomID)
    }
}

@MainActor
private final class Counter {
    var value = 0
}

private func event(_ type: String, _ fields: [String: String]) -> WebSocketServerEvent {
    WebSocketServerEvent(type: type, fields: fields.mapValues { .string($0) })
}

@MainActor
final class ChatListRealtimeRefreshTests: XCTestCase {
    private var api: RefreshChatAPI!
    private var list: ChatListController!
    private var realtime: ChatRealtimeController!

    private let group = ChatSummary(roomID: "g1", displayName: "Old group", roomType: .group, avatarObjectKey: "old.png",
                                    lastMessagePreview: "hi", lastMessageAt: Date(timeIntervalSince1970: 200))
    private let direct = ChatSummary(roomID: "p1", displayName: "Bob", roomType: .privateChat,
                                     lastMessagePreview: "yo", lastMessageAt: Date(timeIntervalSince1970: 100), friendUserID: "u2")

    override func setUp() async throws {
        api = RefreshChatAPI()
        let summaryCache = GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        list = ChatListController(api: api, cacheStore: summaryCache)
        try list.upsertChatSummary(group)
        try list.upsertChatSummary(direct)
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        realtime = ChatRealtimeController(webSocket: RefreshSilentSocket(), listController: list, messageCacheStore: cache)
        await realtime.start(token: "t", currentUserID: "me")
    }

    override func tearDown() async throws {
        await realtime.stop()
    }

    private func chat(_ roomID: String) -> ChatSummary? { list.chats.first { $0.roomID == roomID } }

    private func waitUntil(_ condition: () async -> Bool, _ message: String, file: StaticString = #filePath, line: UInt = #line) async {
        for _ in 0..<200 {
            if await condition() { return }
            try? await Task.sleep(nanoseconds: 5_000_000)
        }
        XCTFail(message, file: file, line: line)
    }

    private func settle() async { try? await Task.sleep(nanoseconds: 50_000_000) }

    // MARK: room_updated

    func testRoomUpdatedRenamesGroupImmediatelyThenRefetchesAvatar() async throws {
        let renamed = ChatSummary(roomID: "g1", displayName: "New group", roomType: .group, avatarObjectKey: "new.png",
                                  lastMessagePreview: "hi", lastMessageAt: Date(timeIntervalSince1970: 200))
        await api.setChats([renamed, direct])

        await realtime.handle(event("room_updated", ["room_id": "g1", "room_name": "New group", "room_type": "group"]))

        XCTAssertEqual(chat("g1")?.displayName, "New group", "群名立即更新（会话标题读列表）")
        await waitUntil({ await self.api.fetchCount >= 1 }, "应重读 /chats")
        await waitUntil({ self.chat("g1")?.avatarObjectKey == "new.png" }, "头像以服务端列表为准")
    }

    func testRoomUpdatedDoesNotRenamePrivateChat() async throws {
        await api.setChats([group, direct])
        await realtime.handle(event("room_updated", ["room_id": "p1", "room_name": "x", "room_type": "private"]))
        XCTAssertEqual(chat("p1")?.displayName, "Bob")
    }

    // MARK: group_member_changed

    func testSelfKickedRemovesGroupFromListAndRefetches() async throws {
        await api.setChats([direct])

        await realtime.handle(event("group_member_changed", ["room_id": "g1", "member_id": "me", "change_type": "kicked"]))

        XCTAssertNil(chat("g1"), "本人被移出：会话立即出列表")
        await waitUntil({ await self.api.fetchCount >= 1 }, "应重读 /chats")
        await settle()
        XCTAssertNil(chat("g1"))
        XCTAssertNotNil(chat("p1"))
    }

    func testOtherMemberKickedKeepsGroupAndRefetches() async throws {
        await api.setChats([group, direct])

        await realtime.handle(event("group_member_changed", ["room_id": "g1", "member_id": "u9", "change_type": "kicked"]))

        XCTAssertNotNil(chat("g1"), "别人被移出不影响本人的会话")
        await waitUntil({ await self.api.fetchCount >= 1 }, "成员变化同样重读 /chats（Flutter 同口径）")
        await settle()
        XCTAssertNotNil(chat("g1"))
    }

    func testSelfRemovalDetection() {
        XCTAssertTrue(ChatRealtimeController.isSelfRemoval(
            event("group_member_changed", ["member_id": "me", "change_type": "left"]), currentUserID: "me"))
        XCTAssertFalse(ChatRealtimeController.isSelfRemoval(
            event("group_member_changed", ["member_id": "me", "change_type": "role_changed"]), currentUserID: "me"))
        XCTAssertFalse(ChatRealtimeController.isSelfRemoval(
            event("group_member_changed", ["member_id": "me", "change_type": "kicked"]), currentUserID: nil))
    }

    func testEventBurstCoalescesIntoFewFetches() async throws {
        await api.setChats([group, direct])
        await api.holdNextFetch()

        for index in 0..<10 {
            await realtime.handle(event("group_member_changed", ["room_id": "g1", "member_id": "u\(index)", "change_type": "muted"]))
        }
        await waitUntil({ await self.api.fetchCount >= 1 }, "第一条事件发起请求")
        await settle()
        await api.release()
        await settle()
        await waitUntil({ await self.api.fetchCount >= 2 }, "在途期间的事件合并成一次补拉")
        await settle()
        let fetched = await api.fetchCount
        XCTAssertEqual(fetched, 2, "10 条事件只发 2 次请求（在途 1 次 + 合并 1 次）")
    }

    // MARK: group_owner_transferred

    func testOwnerTransferredRefreshesOpenGroupMembersWithoutListFetch() async throws {
        let refresher = RecordingGroupRefresher()
        realtime.attachGroupController(refresher, roomID: "g1")

        await realtime.handle(event("group_owner_transferred", ["room_id": "g1", "old_owner_id": "u2", "new_owner_id": "me"]))
        await realtime.handle(event("group_owner_transferred", ["room_id": "g2", "old_owner_id": "u2", "new_owner_id": "me"]))

        XCTAssertEqual(refresher.refreshedRoomIDs, ["g1"], "只重读打开中的这个群的成员与角色")
        await settle()
        let fetched = await api.fetchCount
        XCTAssertEqual(fetched, 0, "列表不带角色，不重读 /chats")
    }

    // MARK: friend_profile_updated / friendship_deleted

    func testFriendProfileUpdatedRefetchesPrivateChatName() async throws {
        let renamed = ChatSummary(roomID: "p1", displayName: "Bobby", roomType: .privateChat, avatarObjectKey: "bob2.png",
                                  lastMessagePreview: "yo", lastMessageAt: Date(timeIntervalSince1970: 100), friendUserID: "u2")
        await api.setChats([group, renamed])

        await realtime.handle(event("friend_profile_updated", ["user_id": "u2", "username": "bob", "nickname": "Bobby"]))

        await waitUntil({ self.chat("p1")?.displayName == "Bobby" }, "私聊名称随服务端列表更新")
        XCTAssertEqual(chat("p1")?.avatarObjectKey, "bob2.png")
        XCTAssertEqual(chat("p1")?.peerDeleted, false)
    }

    func testFriendAccountDeletedMarksPeerDeletedImmediately() async throws {
        await api.holdNextFetch()
        await realtime.handle(event("friend_profile_updated", ["user_id": "u2", "username": "deleted_u2"]))
        XCTAssertEqual(chat("p1")?.peerDeleted, true, "删号占位立即切到已注销态，不等网络")
        await waitUntil({ await self.api.fetchCount >= 1 }, "随后重读 /chats")
        await api.release()
    }

    func testFriendshipDeletedCallsHandlerAndRefetches() async throws {
        let handled = Counter()
        realtime.friendshipDeletedHandler = { handled.value += 1 }
        await api.setChats([group, direct])

        await realtime.handle(event("friendship_deleted", ["user_id": "u2"]))

        XCTAssertEqual(handled.value, 1, "联系人刷新照旧")
        await waitUntil({ await self.api.fetchCount >= 1 }, "删好友后重读 /chats")
    }

    func testNoTokenSkipsRefetch() async throws {
        await realtime.stop()
        await realtime.handle(event("room_updated", ["room_id": "g1", "room_name": "Offline", "room_type": "group"]))
        await settle()
        let fetched = await api.fetchCount
        XCTAssertEqual(fetched, 0, "未登录不发请求")
        XCTAssertEqual(chat("g1")?.displayName, "Offline", "本地群名仍可更新")
    }
}
