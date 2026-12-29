import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 入群审核、群主/管理员撤回他人消息、仅群主/管理员可发起投票：权限矩阵、控制器流程与本地化提示。
@MainActor
final class GroupApprovalRecallTests: XCTestCase {
    private func makeController(
        room: GroupRoomBehavior = GroupRoomBehavior(),
        extras: GroupExtrasBehavior = GroupExtrasBehavior()
    ) throws -> (GroupManagementController, GroupRoomStub, GroupExtrasStub) {
        let roomStub = GroupRoomStub(room)
        let extrasStub = GroupExtrasStub(extras)
        let cache = GRDBGroupCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let controller = GroupManagementController(api: roomStub, cacheStore: cache, extras: extrasStub, mediaAPI: nil)
        return (controller, roomStub, extrasStub)
    }

    private func approval(_ id: String, status: GroupInviteApprovalStatus = .pending) -> GroupInviteApproval {
        GroupInviteApproval(id: id, roomID: "room-1", inviterID: "u1", inviterNickname: "Alice", inviteeID: "u2", status: status)
    }

    // MARK: - 权限矩阵

    func testRecallOthersMatrix() {
        let owner = GroupPolicy(currentUserID: "me", ownerID: "me")
        let admin = GroupPolicy(currentUserID: "me", ownerID: "owner", adminIDs: ["me", "admin2"], memberRole: "admin")
        let member = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "member")
        let adminUnknownOwner = GroupPolicy(currentUserID: "me", ownerID: nil, memberRole: "admin")

        XCTAssertTrue(owner.canRecallOthersMessage(senderID: "u1"), "群主可撤回普通成员")
        XCTAssertTrue(owner.canRecallOthersMessage(senderID: "admin2"), "群主可撤回管理员")
        XCTAssertFalse(owner.canRecallOthersMessage(senderID: "me"), "自己的消息走原有删除")
        XCTAssertTrue(admin.canRecallOthersMessage(senderID: "u1"))
        XCTAssertTrue(admin.canRecallOthersMessage(senderID: "admin2"), "管理员可撤回其他管理员")
        XCTAssertFalse(admin.canRecallOthersMessage(senderID: "owner"), "管理员不能撤回群主")
        XCTAssertFalse(admin.canRecallOthersMessage(senderID: "me"))
        XCTAssertFalse(admin.canRecallOthersMessage(senderID: ""))
        XCTAssertFalse(member.canRecallOthersMessage(senderID: "u1"), "普通成员不可")
        XCTAssertFalse(adminUnknownOwner.canRecallOthersMessage(senderID: "u1"), "群主未知时管理员保守为否")

        XCTAssertTrue(GroupPolicy.canRecallOthersMessage(roomType: .group, policy: owner, senderID: "u1"))
        XCTAssertFalse(GroupPolicy.canRecallOthersMessage(roomType: .group, policy: nil, senderID: "u1"), "策略未加载为否")
        XCTAssertFalse(GroupPolicy.canRecallOthersMessage(roomType: .privateChat, policy: owner, senderID: "u1"))
        XCTAssertFalse(GroupPolicy.canRecallOthersMessage(roomType: .favorite, policy: nil, senderID: "u1"))
    }

    func testCreatePollsMatrix() {
        let owner = GroupPolicy(currentUserID: "me", ownerID: "me")
        let admin = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "admin")
        let member = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "member")
        let memberAllowed = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "member", memberCanCreatePolls: true)
        let unknownRoleAllowed = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: nil, memberCanCreatePolls: true)

        XCTAssertTrue(owner.canCreatePolls)
        XCTAssertTrue(admin.canCreatePolls)
        XCTAssertFalse(member.canCreatePolls, "默认仅群主/管理员")
        XCTAssertTrue(memberAllowed.canCreatePolls)
        XCTAssertFalse(unknownRoleAllowed.canCreatePolls, "角色未知时隐藏")

        XCTAssertTrue(GroupPolicy.canCreatePolls(roomType: .group, policy: admin))
        XCTAssertFalse(GroupPolicy.canCreatePolls(roomType: .group, policy: member))
        XCTAssertFalse(GroupPolicy.canCreatePolls(roomType: .group, policy: nil))
        XCTAssertTrue(GroupPolicy.canCreatePolls(roomType: .privateChat, policy: nil))
    }

    func testSheetActionBuilderRecallRules() {
        func ids(
            senderID: String, messageID: String = "m1", deleted: Bool = false,
            isGroup: Bool = true, canRecallOthers: Bool
        ) -> [String] {
            let message = ChatMessage(
                id: messageID, roomID: "r", senderID: senderID, senderName: "X", content: "c",
                timestamp: Date(), isDeleted: deleted
            )
            return MessageSheetActionBuilder.actionIDs(.init(
                message: message, currentUserID: "me", isGroup: isGroup, isFavorited: false, canEdit: false,
                canForward: false, canFavorite: false, canTranslate: false, canCopy: false,
                canRecallOthers: canRecallOthers
            ))
        }
        XCTAssertTrue(ids(senderID: "u1", canRecallOthers: true).contains("recall"))
        XCTAssertFalse(ids(senderID: "u1", canRecallOthers: true).contains("delete"))
        XCTAssertFalse(ids(senderID: "u1", canRecallOthers: false).contains("recall"))
        XCTAssertFalse(ids(senderID: "u1", isGroup: false, canRecallOthers: true).contains("recall"), "仅群聊")
        XCTAssertFalse(ids(senderID: "u1", messageID: "local-1", canRecallOthers: true).contains("recall"))
        XCTAssertFalse(ids(senderID: "u1", deleted: true, canRecallOthers: true).contains("recall"))
        // 自己的消息仍是“删除”，不会出现“撤回该消息”。
        let own = ids(senderID: "me", canRecallOthers: true)
        XCTAssertTrue(own.contains("delete"))
        XCTAssertFalse(own.contains("recall"))
    }

    // MARK: - 设置与策略

    func testUpdateSettingsSendsNewSwitchesAndPolicyReflectsSnapshot() async throws {
        let settings = GroupSettingsInfo(roomID: "room-1", inviteRequiresApproval: true, memberCanCreatePolls: true)
        let (controller, room, _) = try makeController(
            room: GroupRoomBehavior(settings: GroupSettingsSnapshot(settings: settings))
        )
        try await controller.updateSettings(roomID: "room-1", inviteRequiresApproval: true, token: "t")
        try await controller.updateSettings(roomID: "room-1", memberCanCreatePolls: true, token: "t")
        let requests = await room.settingsRequests
        XCTAssertEqual(requests.first?.inviteRequiresApproval, true)
        XCTAssertNil(requests.first?.memberCanCreatePolls)
        XCTAssertEqual(requests.last?.memberCanCreatePolls, true)
        XCTAssertNil(requests.last?.inviteRequiresApproval)
        XCTAssertTrue(controller.policy(currentUserID: "me").memberCanCreatePolls)
    }

    // MARK: - 审核列表

    func testRefreshInviteApprovalsTracksPendingCount() async throws {
        let all = [approval("a1"), approval("a2"), approval("a3", status: .approved)]
        let (controller, _, extras) = try makeController(extras: GroupExtrasBehavior(inviteApprovals: all))

        await controller.refreshInviteApprovals(roomID: "room-1", status: "pending", token: "t")
        XCTAssertEqual(controller.inviteApprovals.map(\.id), ["a1", "a2"])
        XCTAssertEqual(controller.pendingInviteApprovalCount, 2)

        await controller.refreshInviteApprovals(roomID: "room-1", status: "all", token: "t")
        XCTAssertEqual(controller.inviteApprovals.count, 3)
        XCTAssertEqual(controller.pendingInviteApprovalCount, 2, "all 筛选按待审核项计数")

        await controller.refreshInviteApprovals(roomID: "room-1", status: "approved", token: "t")
        XCTAssertEqual(controller.inviteApprovals.map(\.id), ["a3"])
        XCTAssertEqual(controller.pendingInviteApprovalCount, 2, "其它筛选不改变徽标")
        let calls = await extras.calls
        XCTAssertEqual(calls, ["listInviteApprovals:pending", "listInviteApprovals:all", "listInviteApprovals:approved"])
    }

    func testRefreshInviteApprovalsFailureKeepsListAndReportsLocalizedError() async throws {
        let (controller, _, _) = try makeController(extras: GroupExtrasBehavior(
            inviteApprovals: [approval("a1")],
            inviteApprovalsError: NetworkFailure(kind: .forbidden, message: "只有群主和管理员可以审核入群邀请", statusCode: 403)
        ))
        await controller.refreshInviteApprovals(roomID: "room-1", token: "t")
        XCTAssertEqual(controller.inviteApprovalsError, RedCodeL10n.string("group_invite_review_forbidden"))
        XCTAssertFalse(RedCodeUserText.containsCJK(controller.inviteApprovalsError ?? ""))
        XCTAssertFalse(controller.isLoadingInviteApprovals)
    }

    func testApproveUpdatesListAndShowsDoneMessage() async throws {
        let (controller, _, extras) = try makeController(extras: GroupExtrasBehavior(
            inviteApprovals: [approval("a1"), approval("a2")]
        ))
        await controller.refreshInviteApprovals(roomID: "room-1", token: "t")
        XCTAssertEqual(controller.pendingInviteApprovalCount, 2)

        let result = try await controller.reviewInviteApproval(roomID: "room-1", approvalID: "a1", approve: true, token: "t")
        XCTAssertEqual(result.approval.status, .approved)
        XCTAssertEqual(controller.inviteApprovals.map(\.id), ["a2"], "成功后按当前筛选刷新")
        XCTAssertEqual(controller.pendingInviteApprovalCount, 1)
        XCTAssertEqual(controller.infoMessage, RedCodeL10n.string("group_invite_approval_approved_done"))
        XCTAssertNil(controller.errorMessage)
        let calls = await extras.calls
        XCTAssertTrue(calls.contains("approve:a1"))
    }

    func testRejectPassesTrimmedReasonAndRefreshes() async throws {
        let (controller, _, extras) = try makeController(extras: GroupExtrasBehavior(inviteApprovals: [approval("a1")]))
        await controller.refreshInviteApprovals(roomID: "room-1", token: "t")
        try await controller.reviewInviteApproval(roomID: "room-1", approvalID: "a1", approve: false, reason: "  广告 ", token: "t")
        let calls = await extras.calls
        XCTAssertTrue(calls.contains("reject:a1:广告"))
        XCTAssertTrue(controller.inviteApprovals.isEmpty)
        XCTAssertEqual(controller.pendingInviteApprovalCount, 0)
        XCTAssertEqual(controller.infoMessage, RedCodeL10n.string("group_invite_approval_rejected_done"))
    }

    func testRejectReasonOver200CharactersIsRejectedLocally() async throws {
        let (controller, _, extras) = try makeController(extras: GroupExtrasBehavior(inviteApprovals: [approval("a1")]))
        let tooLong = String(repeating: "a", count: GroupPresentation.rejectReasonMaxLength + 1)
        do {
            try await controller.reviewInviteApproval(roomID: "room-1", approvalID: "a1", approve: false, reason: tooLong, token: "t")
            XCTFail("expected failure")
        } catch GroupFeatureError.rejectReasonTooLong {}
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("group_reject_reason_too_long"))
        let calls = await extras.calls
        XCTAssertTrue(calls.isEmpty, "超长原因不应请求接口")
    }

    func testReviewForbiddenAndNotFoundShowLocalizedErrors() async throws {
        let cases: [(NetworkFailure, String)] = [
            (NetworkFailure(kind: .forbidden, message: "只有群主和管理员可以审核入群邀请", statusCode: 403),
             RedCodeL10n.string("group_invite_review_forbidden")),
            (NetworkFailure(kind: .notFound, message: "审核记录不存在或已处理", statusCode: 404),
             RedCodeL10n.string("error_not_found")),
        ]
        for (failure, expected) in cases {
            let (controller, _, _) = try makeController(extras: GroupExtrasBehavior(
                inviteApprovals: [approval("a1")], reviewApprovalError: failure
            ))
            await controller.refreshInviteApprovals(roomID: "room-1", token: "t")
            do {
                try await controller.reviewInviteApproval(roomID: "room-1", approvalID: "a1", approve: true, token: "t")
                XCTFail("expected failure")
            } catch is NetworkFailure {}
            XCTAssertEqual(controller.errorMessage, expected)
            XCTAssertFalse(RedCodeUserText.containsCJK(controller.errorMessage ?? ""))
            XCTAssertEqual(controller.inviteApprovals.map(\.id), ["a1"], "失败不改动列表")
            XCTAssertFalse(controller.isSaving)
        }
    }

    // MARK: - 邀请响应提示

    func testInviteResultMessagesCoverPendingAndSkippedReasons() {
        let pending = GroupInvitationsResult(pendingApprovals: [approval("a1")])
        XCTAssertEqual(GroupPresentation.inviteResultMessages(pending), [RedCodeL10n.string("group_invite_pending_approval")])

        let skipped = GroupInvitationsResult(skipped: [
            GroupInvitationSkip(userID: "1", reason: "self"),
            GroupInvitationSkip(userID: "2", reason: "user_not_found"),
            GroupInvitationSkip(userID: "3", reason: "already_member"),
            GroupInvitationSkip(userID: "4", reason: "already_member"),
            GroupInvitationSkip(userID: "5", reason: "already_pending"),
            GroupInvitationSkip(userID: "6", reason: "already_invited"),
            GroupInvitationSkip(userID: "7", reason: "brand_new_reason"),
        ])
        XCTAssertEqual(GroupPresentation.inviteResultMessages(skipped), [
            RedCodeL10n.string("group_invite_skip_self"),
            RedCodeL10n.string("group_invite_skip_user_not_found"),
            RedCodeL10n.string("group_invite_skip_already_member"),
            RedCodeL10n.string("group_invite_skip_already_pending"),
            RedCodeL10n.string("group_invite_skip_already_invited"),
            RedCodeL10n.string("group_invite_skip_other"),
        ])

        let direct = GroupInvitationsResult(invitations: [
            GroupInvitation(id: "i1", roomID: "r", inviterID: "me", inviteeID: "u2"),
        ], skipped: [GroupInvitationSkip(userID: "3", reason: "already_member")])
        XCTAssertEqual(GroupPresentation.inviteResultMessages(direct), [
            RedCodeL10n.format("group_invitations_created", 1),
            RedCodeL10n.string("group_invite_skip_already_member"),
        ])
        XCTAssertEqual(
            GroupPresentation.inviteResultMessages(GroupInvitationsResult()),
            [RedCodeL10n.format("group_invitations_created", 0)],
            "旧服务端空响应沿用原文案"
        )
    }

    func testCreateInvitationsSurfacesPendingApprovalNotice() async throws {
        let result = GroupInvitationsResult(
            pendingApprovals: [approval("a1")],
            skipped: [GroupInvitationSkip(userID: "u3", reason: "already_invited")]
        )
        let (controller, _, _) = try makeController(extras: GroupExtrasBehavior(createInvitationsResult: result))
        let created = try await controller.createInvitations(roomID: "room-1", userIDs: ["u2", "u3"], message: nil, token: "t")
        XCTAssertTrue(created.invitations.isEmpty)
        XCTAssertEqual(controller.infoMessage, [
            RedCodeL10n.string("group_invite_pending_approval"),
            RedCodeL10n.string("group_invite_skip_already_invited"),
        ].joined(separator: "\n"))
    }

    func testInviteApprovalStatusKeys() {
        XCTAssertEqual(GroupPresentation.inviteApprovalStatusKey(.pending), "group_invite_approval_pending")
        XCTAssertEqual(GroupPresentation.inviteApprovalStatusKey(.approved), "group_invite_approval_approved")
        XCTAssertEqual(GroupPresentation.inviteApprovalStatusKey(.rejected), "group_invite_approval_rejected")
        XCTAssertTrue(GroupPolicy(currentUserID: "me", ownerID: "me").canReviewInviteApprovals)
        XCTAssertFalse(GroupPolicy(currentUserID: "me", ownerID: "o", memberRole: "member").canReviewInviteApprovals)
    }

    // MARK: - 服务端 403 文案本地化

    func testServerForbiddenMessagesAreLocalizedNotChinese() {
        let cases: [(String, String)] = [
            ("只有群主和管理员可以发起投票", "group_poll_create_forbidden"),
            ("只有群主和管理员可以审核入群邀请", "group_invite_review_forbidden"),
            ("管理员不能撤回群主的消息", "group_recall_owner_forbidden"),
        ]
        for (raw, key) in cases {
            let text = RedCodeUserText.message(for: NetworkFailure(kind: .forbidden, message: raw, statusCode: 403))
            XCTAssertEqual(text, RedCodeL10n.string(key))
            XCTAssertFalse(RedCodeUserText.containsCJK(text), text)
        }
    }
}
