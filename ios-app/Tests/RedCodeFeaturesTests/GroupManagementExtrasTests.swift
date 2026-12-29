import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

@MainActor
final class GroupManagementExtrasTests: XCTestCase {
    private func makeController(
        room: GroupRoomBehavior = GroupRoomBehavior(),
        extras: GroupExtrasBehavior = GroupExtrasBehavior(),
        media: GroupMediaStub? = nil,
        includeExtras: Bool = true
    ) throws -> (GroupManagementController, GroupRoomStub, GroupExtrasStub) {
        let roomStub = GroupRoomStub(room)
        let extrasStub = GroupExtrasStub(extras)
        let cache = GRDBGroupCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let controller = GroupManagementController(
            api: roomStub, cacheStore: cache,
            extras: includeExtras ? extrasStub : nil,
            mediaAPI: media
        )
        return (controller, roomStub, extrasStub)
    }

    private func members(_ specs: [(String, String)]) -> [RoomMember] {
        specs.map { RoomMember(userID: $0.0, username: $0.0, role: $0.1) }
    }

    private func invitation(_ id: String, status: GroupInvitationStatus = .pending) -> GroupInvitation {
        GroupInvitation(id: id, roomID: "room-\(id)", roomName: "Room \(id)", inviterID: "u1", inviteeID: "me", status: status)
    }

    // MARK: - 目录 / 收藏

    func testDirectoryGroupsSplitFavoritesAndFallBackToLocalGroups() async throws {
        let entries = [
            GroupDirectoryEntry(roomID: "a", name: "A", memberCount: 3, isFavorited: false),
            GroupDirectoryEntry(roomID: "b", name: "B", memberCount: 5, isFavorited: true),
        ]
        let (controller, _, _) = try makeController(extras: GroupExtrasBehavior(directory: entries))
        XCTAssertTrue(controller.directoryGroups().favorites.isEmpty)
        XCTAssertTrue(controller.directoryGroups().others.isEmpty)

        try await controller.refreshGroups(token: "t")
        // 目录尚未加载时回退到本地群列表。
        XCTAssertEqual(controller.directoryGroups().others.map(\.roomID), ["room-1"])

        await controller.refreshDirectory(token: "t")
        let split = controller.directoryGroups()
        XCTAssertEqual(split.favorites.map(\.roomID), ["b"])
        XCTAssertEqual(split.others.map(\.roomID), ["a"])
        XCTAssertTrue(controller.isFavorite(roomID: "b"))
        XCTAssertFalse(controller.isFavorite(roomID: "a"))
    }

    func testDirectoryFailureKeepsOldEntriesAndRecordsError() async throws {
        let (controller, _, _) = try makeController(
            extras: GroupExtrasBehavior(
                directory: [GroupDirectoryEntry(roomID: "a", name: "A")],
                directoryError: GroupStubError.boom
            )
        )
        await controller.refreshDirectory(token: "t")
        XCTAssertTrue(controller.directoryEntries.isEmpty)
        XCTAssertNotNil(controller.errorMessage)
        XCTAssertFalse(controller.isLoadingDirectory)
    }

    func testToggleFavoriteFlipsLocalEntryFromServerResult() async throws {
        let (controller, _, extras) = try makeController(
            extras: GroupExtrasBehavior(directory: [GroupDirectoryEntry(roomID: "a", name: "A", isFavorited: false)])
        )
        await controller.refreshDirectory(token: "t")

        try await controller.toggleFavorite(roomID: "a", token: "t")
        XCTAssertTrue(controller.isFavorite(roomID: "a"))
        try await controller.toggleFavorite(roomID: "a", token: "t")
        XCTAssertFalse(controller.isFavorite(roomID: "a"))

        let calls = await extras.calls.filter { $0.hasPrefix("favorite") }
        XCTAssertEqual(calls, ["favorite:a:true", "favorite:a:false"])
    }

    func testToggleFavoriteFailureLeavesStateUnchanged() async throws {
        let (controller, _, _) = try makeController(
            extras: GroupExtrasBehavior(
                directory: [GroupDirectoryEntry(roomID: "a", name: "A", isFavorited: false)],
                favoriteError: GroupStubError.boom
            )
        )
        await controller.refreshDirectory(token: "t")
        do {
            try await controller.toggleFavorite(roomID: "a", token: "t")
            XCTFail("expected failure")
        } catch GroupStubError.boom {}
        XCTAssertFalse(controller.isFavorite(roomID: "a"))
        XCTAssertNotNil(controller.errorMessage)
    }

    // MARK: - 邀请

    func testRespondToInvitationUpdatesStatusAndRefreshes() async throws {
        let (controller, _, extras) = try makeController(
            extras: GroupExtrasBehavior(invitations: [invitation("1"), invitation("2")])
        )
        await controller.refreshInvitations(token: "t")
        XCTAssertEqual(controller.pendingInvitationCount(), 2)

        let updated = try await controller.respondToInvitation(controller.receivedInvitations[0], accepted: true, token: "t")
        XCTAssertEqual(updated.status, .accepted)
        XCTAssertEqual(controller.receivedInvitations.first { $0.id == "1" }?.status, .accepted)
        XCTAssertEqual(controller.pendingInvitationCount(), 1)

        _ = try await controller.respondToInvitation(controller.receivedInvitations[1], accepted: false, token: "t")
        XCTAssertEqual(controller.receivedInvitations.first { $0.id == "2" }?.status, .declined)
        let calls = await extras.calls.filter { $0.hasPrefix("respond") }
        XCTAssertEqual(calls, ["respond:1:true", "respond:2:false"])
    }

    func testRespondToNonPendingInvitationIsIgnored() async throws {
        let (controller, _, extras) = try makeController(
            extras: GroupExtrasBehavior(invitations: [invitation("1", status: .expired)])
        )
        await controller.refreshInvitations(token: "t")
        let result = try await controller.respondToInvitation(controller.receivedInvitations[0], accepted: true, token: "t")
        XCTAssertEqual(result.status, .expired)
        let responded = await extras.calls.filter { $0.hasPrefix("respond") }
        XCTAssertTrue(responded.isEmpty)
    }

    func testRespondFailureKeepsInvitationPendingAndShowsError() async throws {
        let (controller, _, _) = try makeController(
            extras: GroupExtrasBehavior(invitations: [invitation("1")], respondError: NetworkFailure(kind: .notFound, message: "Invitation not found or already responded", statusCode: 404))
        )
        await controller.refreshInvitations(token: "t")
        do {
            _ = try await controller.respondToInvitation(controller.receivedInvitations[0], accepted: true, token: "t")
            XCTFail("expected failure")
        } catch is NetworkFailure {}
        XCTAssertEqual(controller.receivedInvitations.first?.status, .pending)
        // T051 审查 F1：西语界面不直出英文原文，按 404 给分类提示。
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_not_found"))
    }

    func testInvitationsLoadFailureIsReportedSeparately() async throws {
        let (controller, _, _) = try makeController(extras: GroupExtrasBehavior(invitationsError: GroupStubError.boom))
        await controller.refreshInvitations(token: "t")
        XCTAssertNotNil(controller.invitationsError)
        XCTAssertTrue(controller.receivedInvitations.isEmpty)
        XCTAssertFalse(controller.isLoadingInvitations)
    }

    func testCreateInvitationsDeduplicatesTrimsMessageAndRejectsEmptySelection() async throws {
        let (controller, _, extras) = try makeController()
        let created = try await controller.createInvitations(
            roomID: "room-1", userIDs: ["u2", "", "u2", "u3"], message: "  欢迎加入 ", token: "t"
        )
        XCTAssertEqual(created.invitations.count, 2)
        let request = await extras.createdInvitationRequests
        XCTAssertEqual(request.first?.userIDs, ["u2", "u3"])
        XCTAssertEqual(request.first?.message, "欢迎加入")
        XCTAssertNotNil(controller.infoMessage)

        do {
            _ = try await controller.createInvitations(roomID: "room-1", userIDs: ["", ""], message: nil, token: "t")
            XCTFail("expected failure")
        } catch GroupFeatureError.noSelection {}
        let callCount = await extras.calls.filter { $0 == "createInvitations" }.count
        XCTAssertEqual(callCount, 1, "空选择不应请求接口")
    }

    func testCreateInvitationsFailureSurfacesServerMessage() async throws {
        let (controller, _, _) = try makeController(
            extras: GroupExtrasBehavior(createInvitationsError: NetworkFailure(kind: .forbidden, message: "无权限邀请", statusCode: 403))
        )
        do {
            _ = try await controller.createInvitations(roomID: "room-1", userIDs: ["u2"], message: nil, token: "t")
            XCTFail("expected failure")
        } catch is NetworkFailure {}
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_forbidden"))
        XCTAssertFalse(controller.isSaving)
    }

    // MARK: - 公告

    func testSaveAnnouncementRejectsBlankWithoutCallingAPI() async throws {
        let (controller, _, extras) = try makeController()
        do {
            _ = try await controller.saveAnnouncement(roomID: "room-1", content: "  \n ", token: "t")
            XCTFail("expected failure")
        } catch GroupFeatureError.emptyAnnouncement {}
        XCTAssertNotNil(controller.errorMessage)
        let saved = await extras.savedAnnouncements
        XCTAssertTrue(saved.isEmpty)
    }

    func testSaveAnnouncementCapsLengthAndPublishes() async throws {
        let (controller, _, extras) = try makeController()
        let long = String(repeating: "公", count: 700)
        let saved = try await controller.saveAnnouncement(roomID: "room-1", content: long, token: "t")
        XCTAssertEqual(saved.content.count, GroupPresentation.announcementMaxLength)
        XCTAssertEqual(controller.announcement?.content.count, 500)
        XCTAssertNotNil(controller.infoMessage)
        let sent = await extras.savedAnnouncements
        XCTAssertEqual(sent.first?.count, 500)
    }

    func testSaveAnnouncementFailureKeepsPreviousAnnouncement() async throws {
        let existing = GroupAnnouncement(roomID: "room-1", content: "旧公告")
        let (controller, _, _) = try makeController(
            extras: GroupExtrasBehavior(announcement: existing, updateAnnouncementError: GroupStubError.boom)
        )
        await controller.loadAnnouncement(roomID: "room-1", token: "t")
        do {
            _ = try await controller.saveAnnouncement(roomID: "room-1", content: "新公告", token: "t")
            XCTFail("expected failure")
        } catch GroupStubError.boom {}
        XCTAssertEqual(controller.announcement?.content, "旧公告")
        XCTAssertNotNil(controller.errorMessage)
    }

    func testLoadAndDeleteAnnouncement() async throws {
        let (controller, _, _) = try makeController(
            extras: GroupExtrasBehavior(announcement: GroupAnnouncement(roomID: "room-1", content: "hi"))
        )
        await controller.loadAnnouncement(roomID: "room-1", token: "t")
        XCTAssertEqual(controller.announcement?.content, "hi")
        try await controller.deleteAnnouncement(roomID: "room-1", token: "t")
        XCTAssertNil(controller.announcement)

        let (failing, _, _) = try makeController(extras: GroupExtrasBehavior(announcementError: GroupStubError.boom))
        await failing.loadAnnouncement(roomID: "room-1", token: "t")
        XCTAssertNil(failing.announcement)
        XCTAssertNotNil(failing.sectionErrors["announcement"])
    }

    // MARK: - 群资料 / 设置

    func testUpdateRoomInfoSendsBothFieldsAndAllowsClearingDescription() async throws {
        let (controller, room, _) = try makeController()
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")
        XCTAssertEqual(controller.roomDescription, "desc")

        let chat = try await controller.updateRoomInfo(roomID: "room-1", name: "New", description: "", token: "t")
        XCTAssertEqual(chat.displayName, "New")
        XCTAssertEqual(controller.currentGroup?.name, "New")
        XCTAssertEqual(controller.roomDescription, "")
        let arguments = await room.updateRoomArguments
        XCTAssertEqual(arguments.first?.name, "New")
        XCTAssertEqual(arguments.first?.description, "")
    }

    func testUpdateRoomInfoFailureRollsBackAndReportsError() async throws {
        let (controller, _, _) = try makeController(room: GroupRoomBehavior(updateRoomError: GroupStubError.boom))
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")
        do {
            _ = try await controller.updateRoomInfo(roomID: "room-1", name: "New", description: "x", token: "t")
            XCTFail("expected failure")
        } catch GroupStubError.boom {}
        XCTAssertEqual(controller.currentGroup?.name, "Team")
        XCTAssertNotNil(controller.errorMessage)
    }

    func testUpdateSettingsValidatesMaxMembersAgainstLoadedMembers() async throws {
        let behavior = GroupRoomBehavior(members: members([("owner", "owner"), ("a", "member"), ("b", "member")]))
        let (controller, room, _) = try makeController(room: behavior)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")

        for invalid in [0, -5, 2] {
            do {
                try await controller.updateSettings(roomID: "room-1", maxMembers: invalid, token: "t")
                XCTFail("expected failure for \(invalid)")
            } catch GroupFeatureError.invalidMaxMembers {}
        }
        var requests = await room.settingsRequests
        XCTAssertTrue(requests.isEmpty)

        try await controller.updateSettings(roomID: "room-1", joinApprovalRequired: true, maxMembers: 3, token: "t")
        requests = await room.settingsRequests
        XCTAssertEqual(requests.first?.maxMembers, 3)
        XCTAssertEqual(requests.first?.joinApprovalRequired, true)
        XCTAssertNil(requests.first?.memberCanInvite)
        XCTAssertNil(requests.first?.memberCanPinMessages)

        try await controller.updateSettings(roomID: "room-1", memberCanPinMessages: true, token: "t")
        requests = await room.settingsRequests
        XCTAssertEqual(requests.last?.memberCanPinMessages, true)
    }

    // MARK: - 封禁成员（D15）

    func testBanMemberCallsAPIAndDropsMemberFromList() async throws {
        let behavior = GroupRoomBehavior(members: members([("owner", "owner"), ("bob", "member"), ("cy", "member")]))
        let (controller, room, extras) = try makeController(room: behavior)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")
        XCTAssertEqual(controller.members.count, 3)

        // 服务端封禁后成员不再出现在列表里。
        await room.replaceBehavior(GroupRoomBehavior(members: members([("owner", "owner"), ("cy", "member")])))
        try await controller.banMember(roomID: "room-1", userID: "bob", token: "t", currentUserID: "owner")

        let calls = await extras.calls
        XCTAssertEqual(calls.filter { $0.hasPrefix("ban:") }, ["ban:bob"])
        XCTAssertEqual(controller.members.map(\.userID).sorted(), ["cy", "owner"])
        XCTAssertNil(controller.errorMessage)
    }

    func testBanMemberFailureKeepsMembersAndExposesReason() async throws {
        let behavior = GroupRoomBehavior(members: members([("owner", "owner"), ("bob", "member")]))
        let failure = NetworkFailure(kind: .forbidden, message: "不能封禁群主或管理员", statusCode: 403)
        let (controller, _, _) = try makeController(room: behavior, extras: GroupExtrasBehavior(banError: failure))
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")

        do {
            try await controller.banMember(roomID: "room-1", userID: "bob", token: "t", currentUserID: "owner")
            XCTFail("expected failure")
        } catch {}
        XCTAssertEqual(controller.members.map(\.userID).sorted(), ["bob", "owner"])
        XCTAssertNotNil(controller.errorMessage)
        XCTAssertFalse(controller.isSaving)
    }

    func testBanMemberRefreshFailureKeepsSuccessStateWithoutStaleError() async throws {
        let behavior = GroupRoomBehavior(members: members([("owner", "owner"), ("bob", "member"), ("cy", "member")]))
        let (controller, room, _) = try makeController(room: behavior)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")
        XCTAssertEqual(controller.currentGroup?.memberCount, 3)

        // 封禁成功后重读成员失败：成功状态保留，不留错误文案，成员数同步减一。
        var failing = behavior
        failing.listMembersFailures = 5
        await room.replaceBehavior(failing)
        try await controller.banMember(roomID: "room-1", userID: "bob", token: "t", currentUserID: "owner")

        XCTAssertNil(controller.errorMessage)
        XCTAssertEqual(controller.members.map(\.userID).sorted(), ["cy", "owner"])
        XCTAssertEqual(controller.currentGroup?.memberCount, 2)
    }

    func testBanMemberRejectsSelfWithoutCallingAPI() async throws {
        let behavior = GroupRoomBehavior(members: members([("owner", "owner")]))
        let (controller, _, extras) = try makeController(room: behavior)
        do {
            try await controller.banMember(roomID: "room-1", userID: "owner", token: "t", currentUserID: "owner")
            XCTFail("expected failure")
        } catch {}
        let calls = await extras.calls
        XCTAssertTrue(calls.isEmpty)
    }

    func testBanMemberWithoutExtrasReportsUnavailable() async throws {
        let (controller, _, _) = try makeController(includeExtras: false)
        do {
            try await controller.banMember(roomID: "room-1", userID: "bob", token: "t", currentUserID: "owner")
            XCTFail("expected failure")
        } catch let error as GroupFeatureError {
            XCTAssertEqual(error, .extrasUnavailable)
        }
        XCTAssertNotNil(controller.errorMessage)
    }

    func testUnbanMemberCallsAPI() async throws {
        let (controller, _, extras) = try makeController()
        try await controller.unbanMember(roomID: "room-1", userID: "bob", token: "t")
        let calls = await extras.calls
        XCTAssertEqual(calls, ["unban:bob"])
    }

    // MARK: - 转让群主 / 批量移除

    func testTransferOwnerCallsAPIThenReloadsGroup() async throws {
        let behavior = GroupRoomBehavior(members: members([("owner", "owner"), ("bob", "member")]))
        let (controller, room, extras) = try makeController(room: behavior)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")
        XCTAssertTrue(controller.policy(currentUserID: "owner").canTransferOwner)

        await room.setOwner("bob")
        try await controller.transferOwner(roomID: "room-1", newOwnerID: "bob", token: "t", currentUserID: "owner")

        let calls = await extras.calls
        XCTAssertTrue(calls.contains("transfer:bob"))
        XCTAssertEqual(controller.currentGroup?.ownerID, "bob")
        XCTAssertFalse(controller.policy(currentUserID: "owner").canTransferOwner)
        XCTAssertTrue(controller.policy(currentUserID: "bob").isOwner)
    }

    func testTransferOwnerFailureDoesNotReloadOrChangeOwner() async throws {
        let behavior = GroupRoomBehavior(members: members([("owner", "owner"), ("bob", "member")]))
        let (controller, _, _) = try makeController(
            room: behavior,
            extras: GroupExtrasBehavior(transferError: NetworkFailure(kind: .forbidden, message: "只有群主可以转让", statusCode: 403))
        )
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")
        do {
            try await controller.transferOwner(roomID: "room-1", newOwnerID: "bob", token: "t", currentUserID: "owner")
            XCTFail("expected failure")
        } catch is NetworkFailure {}
        XCTAssertEqual(controller.currentGroup?.ownerID, "owner")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_forbidden"))
        XCTAssertNil(controller.infoMessage)
    }

    func testBatchRemoveSkipsOwnerSelfAndDuplicates() async throws {
        let behavior = GroupRoomBehavior(
            members: members([("owner", "owner"), ("me", "admin"), ("a", "member"), ("b", "member")])
        )
        let (controller, room, _) = try makeController(room: behavior)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "me")

        let result = try await controller.removeMembers(
            roomID: "room-1", userIDs: ["a", "owner", "me", "a", "", "b"], token: "t", currentUserID: "me"
        )
        XCTAssertEqual(result.removedUserIDs, ["a", "b"])
        XCTAssertTrue(result.failedUserIDs.isEmpty)
        let removed = await room.removed
        XCTAssertEqual(removed, ["a", "b"])
        XCTAssertEqual(Set(controller.members.map(\.userID)), ["owner", "me"])

        do {
            _ = try await controller.removeMembers(roomID: "room-1", userIDs: ["owner", "me"], token: "t", currentUserID: "me")
            XCTFail("expected failure")
        } catch GroupFeatureError.noSelection {}
    }

    func testBatchRemovePartialFailureKeepsSuccessesAndReportsFailures() async throws {
        var behavior = GroupRoomBehavior(
            members: members([("owner", "owner"), ("a", "member"), ("b", "member"), ("c", "member")])
        )
        behavior.removeMemberFailures = ["b"]
        let (controller, _, _) = try makeController(room: behavior)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")

        let result = try await controller.removeMembers(
            roomID: "room-1", userIDs: ["a", "b", "c"], token: "t", currentUserID: "owner"
        )
        XCTAssertEqual(result.removedUserIDs, ["a", "c"])
        XCTAssertEqual(result.failedUserIDs, ["b"])
        XCTAssertNotNil(controller.errorMessage)
        XCTAssertEqual(Set(controller.members.map(\.userID)), ["owner", "b"])
    }

    func testBatchRemoveAllFailingThrows() async throws {
        var behavior = GroupRoomBehavior(members: members([("owner", "owner"), ("a", "member")]))
        behavior.removeMemberFailures = ["a"]
        let (controller, _, _) = try makeController(room: behavior)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")
        do {
            _ = try await controller.removeMembers(roomID: "room-1", userIDs: ["a"], token: "t", currentUserID: "owner")
            XCTFail("expected failure")
        } catch GroupStubError.boom {}
        XCTAssertTrue(controller.members.contains { $0.userID == "a" })
    }

    func testBatchRemoveWithBanBansMembersAndRemovesAdmins() async throws {
        let behavior = GroupRoomBehavior(
            members: members([("owner", "owner"), ("adm", "admin"), ("mem", "member")])
        )
        let (controller, room, extras) = try makeController(room: behavior)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")

        let result = try await controller.removeMembers(
            roomID: "room-1", userIDs: ["adm", "mem", "owner"], token: "t", currentUserID: "owner", ban: true
        )
        XCTAssertEqual(result.removedUserIDs, ["adm", "mem"])
        XCTAssertTrue(result.failedUserIDs.isEmpty)
        let removed = await room.removed
        let calls = await extras.calls
        XCTAssertEqual(removed, ["adm"])
        XCTAssertEqual(calls.filter { $0.hasPrefix("ban:") }, ["ban:mem"])
    }

    func testBatchRemoveWithBanWithoutExtrasThrows() async throws {
        let behavior = GroupRoomBehavior(members: members([("owner", "owner"), ("a", "member")]))
        let (controller, _, _) = try makeController(room: behavior, includeExtras: false)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")
        do {
            _ = try await controller.removeMembers(
                roomID: "room-1", userIDs: ["a"], token: "t", currentUserID: "owner", ban: true
            )
            XCTFail("expected extrasUnavailable")
        } catch GroupFeatureError.extrasUnavailable {}
    }

    // MARK: - 群规则排序 / 管理列表 / 日志

    func testMoveRuleWritesFullOrderAndReloads() async throws {
        let rules = (0..<3).map {
            GroupRule(id: "r\($0)", roomID: "room-1", title: "T\($0)", content: "c", creatorID: "owner", orderIndex: $0)
        }
        let (controller, room, extras) = try makeController(room: GroupRoomBehavior(rules: rules))
        try await controller.refreshManagementLists(roomID: "room-1", token: "t")
        XCTAssertEqual(controller.rules.map(\.id), ["r0", "r1", "r2"])

        try await controller.moveRule(roomID: "room-1", ruleID: "r2", direction: -1, token: "t")
        let writes = await extras.ruleOrderWrites
        XCTAssertEqual(writes.map(\.ruleID), ["r0", "r2", "r1"])
        XCTAssertEqual(writes.map(\.order), [0, 1, 2])
        let reloads = await room.calls.filter { $0 == "listRules" }.count
        XCTAssertEqual(reloads, 2, "移动后必须重新拉取群规则")

        // 越界方向不请求。
        try await controller.moveRule(roomID: "room-1", ruleID: "r0", direction: -1, token: "t")
        let count = await extras.ruleOrderWrites.count
        XCTAssertEqual(count, 3)
    }

    func testMoveRuleWriteFailureStillReloadsAndThrows() async throws {
        let rules = (0..<2).map {
            GroupRule(id: "r\($0)", roomID: "room-1", title: "T\($0)", content: "c", creatorID: "owner", orderIndex: $0)
        }
        let (controller, room, _) = try makeController(
            room: GroupRoomBehavior(rules: rules), extras: GroupExtrasBehavior(ruleOrderError: GroupStubError.boom)
        )
        try await controller.refreshManagementLists(roomID: "room-1", token: "t")
        do {
            try await controller.moveRule(roomID: "room-1", ruleID: "r1", direction: -1, token: "t")
            XCTFail("expected failure")
        } catch GroupStubError.boom {}
        let reloads = await room.calls.filter { $0 == "listRules" }.count
        XCTAssertEqual(reloads, 2)
        XCTAssertNotNil(controller.errorMessage)
    }

    func testManagementListsToleratePartialSectionFailure() async throws {
        let behavior = GroupRoomBehavior(
            rules: [GroupRule(id: "r", roomID: "room-1", title: "T", content: "c", creatorID: "owner")],
            adminsError: NetworkFailure(kind: .forbidden, message: "无权限", statusCode: 403),
            requestsError: NetworkFailure(kind: .forbidden, message: "无权限", statusCode: 403)
        )
        let (controller, _, _) = try makeController(room: behavior)
        try await controller.refreshManagementLists(roomID: "room-1", token: "t")
        XCTAssertEqual(controller.rules.map(\.id), ["r"])
        XCTAssertNotNil(controller.sectionErrors["admins"])
        XCTAssertNotNil(controller.sectionErrors["joinRequests"])
        XCTAssertNil(controller.sectionErrors["rules"])
    }

    func testManagementListsThrowWhenEverySectionFails() async throws {
        let failure = NetworkFailure(kind: .offline, message: "offline")
        let behavior = GroupRoomBehavior(
            adminsError: failure, mutesError: failure, rulesError: failure, requestsError: failure, logsError: failure
        )
        let (controller, _, _) = try makeController(room: behavior)
        do {
            try await controller.refreshManagementLists(roomID: "room-1", token: "t")
            XCTFail("expected failure")
        } catch is NetworkFailure {}
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("network_unstable"))
    }

    func testOperationLogPaginationAppendsAndDeduplicates() async throws {
        func logs(_ range: Range<Int>) -> [GroupOperationLog] {
            range.map { GroupOperationLog(id: "log-\($0)", roomID: "room-1", operatorID: "u", operationType: "add_members") }
        }
        let (controller, _, _) = try makeController(
            room: GroupRoomBehavior(logPages: [logs(0..<20), logs(15..<35)])
        )
        try await controller.refreshManagementLists(roomID: "room-1", token: "t")
        XCTAssertEqual(controller.operationLogs.count, 20)
        XCTAssertTrue(controller.logsHasMore)

        await controller.loadMoreOperationLogs(roomID: "room-1", token: "t")
        // 第二页与第一页有 5 条重叠，只追加新的。
        XCTAssertEqual(controller.operationLogs.count, 35)
        XCTAssertTrue(controller.logsHasMore)

        await controller.loadMoreOperationLogs(roomID: "room-1", token: "t")
        XCTAssertEqual(controller.operationLogs.count, 35, "重复返回的条目不会被再次追加")
        XCTAssertEqual(Set(controller.operationLogs.map(\.id)).count, controller.operationLogs.count)
    }

    func testOperationLogLoadMoreFailureKeepsLogsAndAllowsRetry() async throws {
        let page = (0..<20).map { GroupOperationLog(id: "log-\($0)", roomID: "room-1", operatorID: "u", operationType: "mute_user") }
        let (controller, room, _) = try makeController(room: GroupRoomBehavior(logPages: [page]))
        try await controller.refreshManagementLists(roomID: "room-1", token: "t")
        XCTAssertTrue(controller.logsHasMore)
        await room.setLogsError(GroupStubError.boom)
        await controller.loadMoreOperationLogs(roomID: "room-1", token: "t")
        XCTAssertEqual(controller.operationLogs.count, 20)
        XCTAssertNotNil(controller.logsError)
        XCTAssertTrue(controller.logsHasMore)
        XCTAssertFalse(controller.isLoadingLogs)
    }

    // MARK: - 头像上传

    func testUploadAvatarRunsSignUploadCommitAndRefreshesGroup() async throws {
        let media = GroupMediaStub()
        let (controller, _, _) = try makeController(media: media)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "owner")
        try await controller.uploadAvatar(
            roomID: "room-1", data: Data(repeating: 1, count: 2048), fileName: "a.jpg", contentType: "image/jpeg", token: "t"
        )
        let calls = await media.calls
        XCTAssertEqual(calls, ["request:image/jpeg:2048", "upload:2048", "commit:room_avatars/room-1/a.jpg"])
        XCTAssertFalse(controller.isUploadingAvatar)
        XCTAssertNotNil(controller.infoMessage)
    }

    func testUploadAvatarRejectedCommitReportsServerMessage() async throws {
        let media = GroupMediaStub()
        await media.setCommitSucceeds(false)
        let (controller, _, _) = try makeController(media: media)
        do {
            try await controller.uploadAvatar(
                roomID: "room-1", data: Data([1]), fileName: "a.jpg", contentType: "image/jpeg", token: "t"
            )
            XCTFail("expected failure")
        } catch GroupFeatureError.avatarUploadRejected(let message) {
            XCTAssertEqual(message, "rejected")
        }
        XCTAssertEqual(controller.errorMessage, "rejected")
        XCTAssertFalse(controller.isUploadingAvatar)
    }

    func testUploadAvatarWithoutMediaDependencyFailsCleanly() async throws {
        let (controller, _, _) = try makeController()
        do {
            try await controller.uploadAvatar(
                roomID: "room-1", data: Data([1]), fileName: "a.jpg", contentType: "image/jpeg", token: "t"
            )
            XCTFail("expected failure")
        } catch GroupFeatureError.avatarUploadUnavailable {}
    }

    // MARK: - 依赖缺失

    func testExtrasOperationsFailWithUnavailableWhenDependencyMissing() async throws {
        let (controller, _, _) = try makeController(includeExtras: false)
        do {
            try await controller.toggleFavorite(roomID: "a", token: "t")
            XCTFail("expected failure")
        } catch GroupFeatureError.extrasUnavailable {}
        do {
            _ = try await controller.createInvitations(roomID: "a", userIDs: ["u"], message: nil, token: "t")
            XCTFail("expected failure")
        } catch GroupFeatureError.extrasUnavailable {}
        XCTAssertNil(controller.makeJoinController())
        await controller.refreshDirectory(token: "t")
        XCTAssertTrue(controller.directoryEntries.isEmpty)
    }

    func testPolicyFromControllerUsesLoadedAdminsAndSettings() async throws {
        var behavior = GroupRoomBehavior(members: members([("owner", "owner"), ("me", "member")]))
        behavior.admins = [GroupAdmin(id: "x", roomID: "room-1", adminID: "me", appointedBy: "owner")]
        behavior.settings = GroupSettingsSnapshot(settings: GroupSettingsInfo(roomID: "room-1", memberCanInvite: true))
        let (controller, _, _) = try makeController(room: behavior)
        try await controller.loadGroupBundle(roomID: "room-1", token: "t", currentUserID: "me")
        XCTAssertFalse(controller.policy(currentUserID: "me").isAdmin)
        XCTAssertTrue(controller.policy(currentUserID: "me").canInvite, "成员可邀请开关打开")
        try await controller.refreshManagementLists(roomID: "room-1", token: "t")
        XCTAssertTrue(controller.policy(currentUserID: "me").isAdmin)
        XCTAssertTrue(controller.canManage(currentUserID: "me"))
    }
}
