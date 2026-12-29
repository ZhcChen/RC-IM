import Combine
import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

// 011 T045：群主转让、角色变化、群设置 / 资料 / 公告变更后，打开中的群资料与会话页权限实时更新。

private struct GroupEventSilentSocket: ChatWebSocketService {
    func connect(accessToken: String?) async throws {}
    func disconnect() async {}
    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {}
    func eventStream() async -> AsyncStream<WebSocketServerEvent> { AsyncStream { $0.finish() } }
    func snapshot() async -> WebSocketClientSnapshot { WebSocketClientSnapshot(status: .authenticated) }
}

private struct EmptyChatAPI: ChatAPIService {
    func fetchChats(token: String) async throws -> [ChatSummary] { [] }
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

@MainActor
private final class RecordingInfoRefresher: GroupMemberRefreshing {
    private(set) var memberRefreshes: [String] = []
    private(set) var infoRefreshes: [(roomID: String, announcement: Bool)] = []

    func refreshMembers(roomID: String, token: String, currentUserID: String?) async throws {
        memberRefreshes.append(roomID)
    }

    func refreshGroupInfo(roomID: String, token: String, includesAnnouncement: Bool) async throws {
        infoRefreshes.append((roomID, includesAnnouncement))
    }
}

@MainActor
private final class GatedInfoRefresher: GroupMemberRefreshing {
    let gate = RealtimeTestGate()
    private(set) var infoRefreshes: [(roomID: String, announcement: Bool)] = []

    func refreshMembers(roomID: String, token: String, currentUserID: String?) async throws {}

    func refreshGroupInfo(roomID: String, token: String, includesAnnouncement: Bool) async throws {
        infoRefreshes.append((roomID, includesAnnouncement))
        await gate.wait()
    }
}

@MainActor
private func waitUntilTrue(timeout: TimeInterval = 2, _ predicate: () -> Bool) async throws {
    let deadline = Date().addingTimeInterval(timeout)
    while Date() < deadline {
        if predicate() { return }
        try await Task.sleep(nanoseconds: 20_000_000)
    }
    XCTFail("Condition was not met before timeout")
}

private func groupEvent(_ type: String, _ fields: [String: String]) -> WebSocketServerEvent {
    WebSocketServerEvent(type: type, fields: fields.mapValues { .string($0) })
}

@MainActor
final class GroupRealtimeRefreshTests: XCTestCase {
    // MARK: 共享层：成员重读同步群主与管理员（审计 W1）

    private func makeController(_ behavior: GroupRoomBehavior) throws -> (GroupManagementController, GroupRoomStub) {
        let stub = GroupRoomStub(behavior)
        let cache = GRDBGroupCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        return (GroupManagementController(api: stub, cacheStore: cache, extras: GroupExtrasStub()), stub)
    }

    private var ownedByMe: GroupRoomBehavior {
        var behavior = GroupRoomBehavior()
        behavior.room = RoomInfo(id: "room-1", name: "Team", roomType: "group", ownerID: "me")
        behavior.members = [
            RoomMember(userID: "me", username: "me", role: "owner"),
            RoomMember(userID: "u2", username: "u2", role: "admin"),
            RoomMember(userID: "u3", username: "u3", role: "member"),
        ]
        behavior.admins = [GroupAdmin(id: "a-u2", roomID: "room-1", adminID: "u2", appointedBy: "me")]
        return behavior
    }

    func testRefreshMembersAfterOwnerTransferredAwayDropsOwnerPermissions() async throws {
        let (controller, stub) = try makeController(ownedByMe)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "me")
        try await controller.refreshManagementLists(roomID: "room-1", token: "t")
        XCTAssertTrue(controller.policy(currentUserID: "me").isOwner)

        // 我在另一台设备把群主转给 u3：服务端角色交换（u3 → owner，我 → member）。
        await stub.setOwner("u3")
        try await controller.refreshMembers(roomID: "room-1", token: "t", currentUserID: "me")

        let policy = controller.policy(currentUserID: "me")
        XCTAssertEqual(controller.currentGroup?.ownerID, "u3", "ownerID 按成员角色同步")
        XCTAssertEqual(controller.currentGroup?.currentUserRole, "member")
        XCTAssertFalse(policy.isOwner, "转出后不再按群主显示解散 / 转让入口")
        XCTAssertFalse(policy.canManage)
        XCTAssertFalse(controller.isOwner(currentUserID: "me"))
        XCTAssertEqual(controller.members.first?.userID, "u3", "新群主排在成员首位")
    }

    func testRefreshMembersDropsRevokedAdminAndReloadsNewAdmin() async throws {
        var behavior = ownedByMe
        let (controller, stub) = try makeController(behavior)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "me")
        try await controller.refreshManagementLists(roomID: "room-1", token: "t")
        XCTAssertEqual(controller.admins.map(\.adminID), ["u2"])

        // 撤销 u2、任命 u3（服务端成员角色与管理员表同时变化）。
        behavior.members = [
            RoomMember(userID: "me", username: "me", role: "owner"),
            RoomMember(userID: "u2", username: "u2", role: "member"),
            RoomMember(userID: "u3", username: "u3", role: "admin"),
        ]
        behavior.admins = [GroupAdmin(id: "a-u3", roomID: "room-1", adminID: "u3", appointedBy: "me")]
        await stub.replaceBehavior(behavior)
        try await controller.refreshMembers(roomID: "room-1", token: "t", currentUserID: "me")

        XCTAssertEqual(controller.admins.map(\.adminID), ["u3"], "被撤销的去掉、新任的重读补上")
        let policy = GroupPolicy(currentUserID: "u2", ownerID: controller.currentGroup?.ownerID,
                                 adminIDs: Set(controller.admins.map(\.adminID)), memberRole: "member")
        XCTAssertFalse(policy.isAdmin)
    }

    func testRefreshMembersKeepsFilteredAdminsWhenAdminListForbidden() async throws {
        var behavior = ownedByMe
        let (controller, stub) = try makeController(behavior)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "me")
        try await controller.refreshManagementLists(roomID: "room-1", token: "t")

        behavior.members[2] = RoomMember(userID: "u3", username: "u3", role: "admin")
        behavior.adminsError = GroupStubError.boom
        await stub.replaceBehavior(behavior)
        try await controller.refreshMembers(roomID: "room-1", token: "t", currentUserID: "me")

        XCTAssertEqual(controller.admins.map(\.adminID), ["u2"], "管理员列表无权限时不报错，保留与成员角色一致的部分")
        XCTAssertNil(controller.errorMessage)
    }

    func testRefreshGroupInfoUpdatesNameSettingsAndAnnouncementQuietly() async throws {
        var behavior = ownedByMe
        let (controller, stub) = try makeController(behavior)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "me")
        XCTAssertFalse(controller.settingsSnapshot?.settings.memberCanPinMessages ?? true)

        behavior.room = RoomInfo(id: "room-1", name: "Renamed", roomType: "group", description: "new desc", ownerID: "me")
        behavior.settings = GroupSettingsSnapshot(settings: GroupSettingsInfo(roomID: "room-1", memberCanPinMessages: true))
        await stub.replaceBehavior(behavior)
        var loadingStates: [Bool] = []
        let watcher = controller.$isLoading.sink { loadingStates.append($0) }
        try await controller.refreshGroupInfo(roomID: "room-1", token: "t", includesAnnouncement: true)
        watcher.cancel()

        XCTAssertEqual(controller.currentGroup?.name, "Renamed")
        XCTAssertEqual(controller.roomDescription, "new desc")
        XCTAssertEqual(controller.currentGroup?.currentUserRole, "owner", "本人角色沿用")
        XCTAssertEqual(controller.currentGroup?.memberCount, 3)
        XCTAssertTrue(controller.settingsSnapshot?.settings.memberCanPinMessages ?? false)
        XCTAssertFalse(loadingStates.contains(true), "静默重读，不切换加载态")
    }

    // MARK: 实时层：事件分发到打开中的群资料与会话页（审计 W2 / W4）

    private func makeRealtime() async throws -> ChatRealtimeController {
        let list = ChatListController(
            api: EmptyChatAPI(),
            cacheStore: GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        )
        let cache = GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let realtime = ChatRealtimeController(webSocket: GroupEventSilentSocket(), listController: list, messageCacheStore: cache)
        await realtime.start(token: "t", currentUserID: "me")
        return realtime
    }

    func testSettingsRoomAndAnnouncementEventsRefreshOpenGroupInfo() async throws {
        let realtime = try await makeRealtime()
        let refresher = RecordingInfoRefresher()
        realtime.attachGroupController(refresher, roomID: "g1")

        await realtime.handle(groupEvent("group_settings_updated", ["room_id": "g1"]))
        await realtime.handle(groupEvent("group_announcement_updated", ["room_id": "g1", "content": "hola"]))
        await realtime.handle(groupEvent("room_updated", ["room_id": "g1", "room_name": "x", "room_type": "group"]))
        await realtime.handle(groupEvent("group_settings_updated", ["room_id": "g2"]))
        await realtime.backgroundRefreshes.waitUntilIdle()

        // 重读在事件循环外进行，进行中再来的事件会合并（M5），所以次数是 2～3 次。
        XCTAssertTrue((2...3).contains(refresher.infoRefreshes.count), "\(refresher.infoRefreshes)")
        XCTAssertEqual(Set(refresher.infoRefreshes.map(\.roomID)), ["g1"], "只刷新打开中的这个群")
        XCTAssertEqual(refresher.infoRefreshes.first?.announcement, false)
        XCTAssertTrue(refresher.infoRefreshes.contains { $0.announcement }, "公告事件额外重读公告")
        XCTAssertTrue(refresher.memberRefreshes.isEmpty)
        await realtime.stop()
    }

    /// 审查 M5：群资料重读卡在网络上时不阻塞事件循环；进行中再来的同群事件合并成一次补读，公告标记按 OR 合并。
    func testGroupInfoRefreshRunsOffEventLoopAndCoalescesPerRoom() async throws {
        let realtime = try await makeRealtime()
        let refresher = GatedInfoRefresher()
        realtime.attachGroupController(refresher, roomID: "g1")

        var handled = false
        let handling = Task { @MainActor in
            await realtime.handle(groupEvent("group_settings_updated", ["room_id": "g1"]))
            await realtime.handle(groupEvent("group_announcement_updated", ["room_id": "g1", "content": "hola"]))
            await realtime.handle(groupEvent("room_updated", ["room_id": "g1", "room_name": "x", "room_type": "group"]))
            handled = true
        }
        // 第一次重读还卡在网络上：三条事件都必须已经处理完（事件循环没被阻塞）。
        try await waitUntilTrue { handled }
        XCTAssertEqual(refresher.infoRefreshes.count, 1)

        await refresher.gate.open()
        await handling.value
        await realtime.backgroundRefreshes.waitUntilIdle()
        XCTAssertEqual(refresher.infoRefreshes.map(\.announcement), [false, true], "两条事件合并为一次补读，且带上公告")
        await realtime.stop()
    }

    func testGroupInfoRefreshSkippedWhenGroupClosedBeforeItRuns() async throws {
        let realtime = try await makeRealtime()
        let refresher = RecordingInfoRefresher()
        realtime.attachGroupController(refresher, roomID: "g1")
        await realtime.handle(groupEvent("group_settings_updated", ["room_id": "g1"]))
        realtime.detachGroupController(refresher)
        await realtime.backgroundRefreshes.waitUntilIdle()
        XCTAssertTrue(refresher.infoRefreshes.isEmpty, "执行前已离开群资料页则不再重读")
        await realtime.stop()
    }

    func testGroupEventsAreBroadcastForOpenConversation() async throws {
        let realtime = try await makeRealtime()
        var received: [GroupRoomChange] = []
        let subscription = realtime.groupRoomChanges.sink { received.append($0) }

        for type in ["group_owner_transferred", "group_member_changed", "group_settings_updated",
                     "group_announcement_updated", "room_updated"] {
            await realtime.handle(groupEvent(type, ["room_id": "g1"]))
        }
        await realtime.handle(groupEvent("typing", ["room_id": "g1"]))
        await realtime.handle(groupEvent("group_settings_updated", [:]))
        subscription.cancel()

        XCTAssertEqual(received.map(\.type), ["group_owner_transferred", "group_member_changed", "group_settings_updated",
                                              "group_announcement_updated", "room_updated"])
        XCTAssertEqual(Set(received.map(\.roomID)), ["g1"])
        XCTAssertEqual(received.map(\.affectsOwnership), [true, true, false, false, false])
        await realtime.stop()
    }
}
