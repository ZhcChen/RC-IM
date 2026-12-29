import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

// 2026-12-01 iOS 独立审查（docs/reviews/assets/2026-12-01-mobile-review/ios-review.md）中等问题与部分低问题的回归测试。

@MainActor
final class IOSReviewFixesTests: XCTestCase {
    // MARK: M1 / L3 群事件合并

    func testCoalescerMergesOwnershipFlagAcrossEventsInWindow() async {
        let coalescer = GroupEventRefreshCoalescer(delayNanoseconds: 30_000_000)
        var runs: [Bool] = []
        let perform: GroupEventRefreshCoalescer.Perform = { ownership, _ in runs.append(ownership) }

        // 先到群主转让（true），后到 room_updated（false）：合并后的那次仍要重读“清空聊天记录”权限。
        coalescer.schedule(ownership: true, perform: perform)
        coalescer.schedule(ownership: false, perform: perform)
        coalescer.schedule(ownership: false, perform: perform)
        await coalescer.waitForIdle()

        XCTAssertEqual(runs, [true], "0.4 秒窗口内只执行一次，且群主变化标记不被后来的事件覆盖")
        XCTAssertFalse(coalescer.pendingOwnership, "执行完后清零")

        coalescer.schedule(ownership: false, perform: perform)
        await coalescer.waitForIdle()
        XCTAssertEqual(runs, [true, false], "上一轮已消费，下一轮不再带群主变化")
    }

    func testCoalescerKeepsOwnershipWhenRunningRefreshIsSuperseded() async throws {
        let coalescer = GroupEventRefreshCoalescer(delayNanoseconds: 10_000_000)
        let gate = RealtimeTestGate()
        var runs: [Bool] = []
        var writes: [Bool] = []
        let perform: GroupEventRefreshCoalescer.Perform = { ownership, isCurrent in
            runs.append(ownership)
            if runs.count == 1 { await gate.wait() }
            // 模拟 refreshPinPolicy：请求返回后只有仍是最新一次才写回。
            if isCurrent() { writes.append(ownership) }
        }

        coalescer.schedule(ownership: true, perform: perform)
        let deadline = Date().addingTimeInterval(2)
        while runs.isEmpty, Date() < deadline { try await Task.sleep(nanoseconds: 5_000_000) }
        XCTAssertEqual(runs, [true])
        // 第一次重读还在网络上时来了新事件：第一次被取代，标记要留给下一次。
        coalescer.schedule(ownership: false, perform: perform)
        await gate.open()
        await coalescer.waitForIdle()

        XCTAssertEqual(runs, [true, true], "被打断的那次没完成，群主变化标记合并进下一次")
        XCTAssertEqual(writes, [true], "被取代的旧请求返回后不写回（L3），只有最新一次写回")
        XCTAssertFalse(coalescer.pendingOwnership)
    }

    func testCoalescerCancelDropsPendingRun() async throws {
        let coalescer = GroupEventRefreshCoalescer(delayNanoseconds: 50_000_000)
        var runs = 0
        coalescer.schedule(ownership: true) { _, _ in runs += 1 }
        coalescer.cancel()
        try await Task.sleep(nanoseconds: 120_000_000)
        XCTAssertEqual(runs, 0)
        XCTAssertFalse(coalescer.pendingOwnership)
    }

    // MARK: L1 / L2 回到底部计数

    func testIncomingStillCountedWhenOwnOptimisticMessageUsesFastClock() {
        let now = Date()
        func msg(_ id: String, _ sender: String, _ offset: TimeInterval) -> ChatMessage {
            ChatMessage(id: id, roomID: "r", senderID: sender, senderName: sender, content: id, timestamp: now.addingTimeInterval(offset))
        }
        var state = V4ScrollToLatest()
        // 本机时钟快 10 分钟：本人刚发的消息时间是 +600 秒。
        let base = [msg("1", "u2", -60), msg("2", "me", 600)]
        state.timelineAppeared(base, currentUserID: "me")
        state.bottomDisappeared()
        XCTAssertFalse(state.messagesChanged(base + [msg("3", "u2", 0)], currentUserID: "me"))
        XCTAssertEqual(state.unseenCount, 1, "别人发来的服务端时间早于本人本机时间，也要计入新消息")
    }

    func testReturningFromContextDoesNotFlashCount() {
        func msg(_ id: String) -> ChatMessage {
            ChatMessage(id: id, roomID: "r", senderID: "u2", senderName: "u2", content: id, timestamp: Date())
        }
        var state = V4ScrollToLatest()
        state.timelineAppeared([msg("1"), msg("2")], currentUserID: "me")
        state.bottomDisappeared()
        // 跳转上下文期间不调用 messagesChanged；期间又到了 3、4。点“回到最新”：先记下最新页再滚动。
        let latest = [msg("1"), msg("2"), msg("3"), msg("4")]
        state.timelineAppeared(latest, currentUserID: "me")
        state.jumpedToLatest()
        XCTAssertFalse(state.messagesChanged(latest, currentUserID: "me"))
        XCTAssertEqual(state.unseenCount, 0, "回到最新后不再把整页当新消息计数")
    }

    // MARK: L9 相机临时文件

    func testCameraCaptureDirectoryRemovedOnlyWhenUnreferenced() throws {
        let fm = FileManager.default
        let root = fm.temporaryDirectory.appendingPathComponent("ios-review-camera-\(UUID().uuidString)", isDirectory: true)
        let directory = root.appendingPathComponent("capture", isDirectory: true)
        try fm.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: root) }
        let photo = directory.appendingPathComponent("photo.jpg")
        try Data([1, 2, 3]).write(to: photo)

        XCTAssertFalse(CameraCaptureCleanup.removeIfUnreferenced(captureURL: photo, referencedURLs: [photo]),
                       "缓存复制失败、待发送区仍引用临时文件时保留")
        XCTAssertTrue(fm.fileExists(atPath: photo.path))

        let cached = root.appendingPathComponent("cache/photo.jpg")
        XCTAssertTrue(CameraCaptureCleanup.removeIfUnreferenced(captureURL: photo, referencedURLs: [cached]))
        XCTAssertFalse(fm.fileExists(atPath: directory.path), "已复制进附件缓存后删除相机临时目录")
    }

    // MARK: M4 / L4 直接拉人

    private func makeGroup(_ behavior: GroupRoomBehavior) throws -> (GroupManagementController, GroupRoomStub) {
        let stub = GroupRoomStub(behavior)
        let cache = GRDBGroupCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        return (GroupManagementController(api: stub, cacheStore: cache, extras: GroupExtrasStub()), stub)
    }

    private var ownedByMe: GroupRoomBehavior {
        var behavior = GroupRoomBehavior()
        behavior.room = RoomInfo(id: "room-1", name: "Team", roomType: "group", ownerID: "me")
        behavior.members = [
            RoomMember(userID: "me", username: "me", role: "owner"),
            RoomMember(userID: "u2", username: "u2", role: "member"),
        ]
        return behavior
    }

    func testAddMembersReturnsServerResultEvenWhenFollowUpRefreshFails() async throws {
        let (controller, stub) = try makeGroup(ownedByMe)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "me")
        var behavior = ownedByMe
        behavior.members.append(RoomMember(userID: "u3", username: "u3", role: "member"))
        behavior.listMembersFailures = 1
        await stub.replaceBehavior(behavior)
        controller.membershipFollowUpRetryDelayNanoseconds = 10_000_000

        let result = try await controller.addMembers(roomID: "room-1", userIDs: ["u3"], token: "t", currentUserID: "me")

        XCTAssertEqual(result.addedUserIDs, ["u3"], "服务端已成功：结果照常返回，页面可以提示“已加入”")
        XCTAssertNil(controller.errorMessage, "成员重读失败不显示成“添加失败”")
        XCTAssertFalse(controller.isSaving)

        await controller.membershipFollowUpRetryTask?.value
        XCTAssertEqual(controller.members.map(\.userID).sorted(), ["me", "u2", "u3"], "后台重试把新成员补上")
        let calls = await stub.calls
        XCTAssertEqual(calls.filter { $0 == "listMembers" }.count, 3, "首次加载 + 失败一次 + 后台重试一次")
    }

    func testAddMembersStillThrowsWhenServerRejects() async throws {
        var behavior = ownedByMe
        behavior.addMembersError = NetworkFailure(kind: .forbidden, message: "无权限", statusCode: 403)
        let (controller, stub) = try makeGroup(behavior)
        do {
            _ = try await controller.addMembers(roomID: "room-1", userIDs: ["u3"], token: "t", currentUserID: "me")
            XCTFail("服务端失败仍要抛出")
        } catch {
            XCTAssertNotNil(controller.errorMessage)
        }
        let calls = await stub.calls
        XCTAssertFalse(calls.contains("listMembers"), "服务端失败不做后续重读")
    }

    func testRefreshMembersClearsRoleWhenSelfNoLongerMember() async throws {
        let (controller, stub) = try makeGroup(ownedByMe)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "me")
        XCTAssertEqual(controller.currentGroup?.currentUserRole, "owner")

        var behavior = ownedByMe
        behavior.members = [RoomMember(userID: "u2", username: "u2", role: "owner")]
        await stub.replaceBehavior(behavior)
        try await controller.refreshMembers(roomID: "room-1", token: "t", currentUserID: "me")

        XCTAssertNil(controller.currentGroup?.currentUserRole, "本人已被移出：不再沿用旧的群主角色")
        XCTAssertFalse(controller.policy(currentUserID: "me").canManage)
    }

    // MARK: M2 私聊信息页拉黑状态

    func testUserCardLoadSyncsBlockedStateFromBlockedList() async {
        let api = BlockLookupFriendAPI(blockedIDs: ["u2"])
        let card = UserCardController(
            seed: ContactProfileSeed(userID: "u2", username: "bob"), friendAPI: api, relationAPI: StubRelationAPI()
        )
        XCTAssertFalse(card.isBlocked, "入口不知道拉黑状态")

        await card.load(token: "tok")

        XCTAssertTrue(card.isBlocked, "按黑名单接口校正后显示“移出黑名单”")
        let lookups = await api.lookups
        XCTAssertEqual(lookups, ["u2"])
    }

    func testUserCardLoadClearsStaleBlockedSeedAndKeepsStateOnLookupFailure() async {
        let notBlocked = UserCardController(
            seed: ContactProfileSeed(userID: "u2", username: "bob", knownBlocked: true),
            friendAPI: BlockLookupFriendAPI(blockedIDs: []), relationAPI: StubRelationAPI()
        )
        await notBlocked.load(token: "tok")
        XCTAssertFalse(notBlocked.isBlocked, "已在别处解除：以服务端为准")

        let failing = UserCardController(
            seed: ContactProfileSeed(userID: "u2", username: "bob", knownBlocked: true),
            friendAPI: BlockLookupFriendAPI(blockedIDs: [], fails: true), relationAPI: StubRelationAPI()
        )
        await failing.load(token: "tok")
        XCTAssertTrue(failing.isBlocked, "查询失败保留入口状态")
    }

    // MARK: M3 私聊信息页拉黑 / 解除失败提示

    func testChatInfoPeerActionFailureToast() async {
        let card = UserCardController(
            seed: ContactProfileSeed(userID: "u2", username: "bob"),
            friendAPI: StubFriendAPI(),
            relationAPI: StubRelationAPI(blockError: NetworkFailure(kind: .server, message: "服务器开小差", statusCode: 500))
        )
        let ok = await card.block(token: "tok")
        XCTAssertFalse(ok)
        let toast = ChatInfoView.peerActionFailureToast(succeeded: ok, errorMessage: card.errorMessage)
        XCTAssertNotNil(toast, "失败必须有提示")
        XCTAssertEqual(toast, card.errorMessage)
        XCTAssertNil(ChatInfoView.peerActionFailureToast(succeeded: true, errorMessage: "x"), "成功不提示错误")
        XCTAssertEqual(
            ChatInfoView.peerActionFailureToast(succeeded: false, errorMessage: nil),
            RedCodeL10n.string("contacts_action_unavailable"),
            "没有具体原因时用通用文案"
        )
    }
}

// MARK: - 测试替身

/// 只实现好友接口 + 黑名单查询（不实现 UserPrivacyAPIService：资料页不请求手机号）。
private actor BlockLookupFriendAPI: FriendAPIService, BlockedUserLookupService {
    let blockedIDs: Set<String>
    let fails: Bool
    private(set) var lookups: [String] = []

    init(blockedIDs: Set<String>, fails: Bool = false) {
        self.blockedIDs = blockedIDs
        self.fails = fails
    }

    func isUserBlocked(userID: String, token: String) async throws -> Bool {
        lookups.append(userID)
        if fails { throw NetworkFailure(kind: .server, message: "boom", statusCode: 500) }
        return blockedIDs.contains(userID)
    }

    func searchUsers(keyword: String, limit: Int, token: String) async throws -> [AuthUser] { [] }
    func fetchFriends(token: String) async throws -> [FriendInfo] { [] }
    func sendFriendRequest(targetUserID: String, message: String?, token: String) async throws -> FriendRequestInfo {
        throw NetworkFailure(kind: .server, message: "unused", statusCode: 500)
    }
    func fetchFriendRequests(direction: String?, status: String?, token: String) async throws -> [FriendRequestInfo] { [] }
    func respondFriendRequest(requestID: String, action: FriendRequestAction, token: String) async throws -> FriendRequestInfo {
        throw NetworkFailure(kind: .server, message: "unused", statusCode: 500)
    }
    func ensurePrivateChat(friendUserID: String, token: String) async throws -> EnsurePrivateChatResult {
        EnsurePrivateChatResult(roomID: "r", roomName: "n", friendID: friendUserID, friendName: "n")
    }
    func deleteFriend(friendUserID: String, token: String) async throws {}
}
