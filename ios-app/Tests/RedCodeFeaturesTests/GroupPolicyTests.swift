import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

final class GroupPolicyTests: XCTestCase {
    private func member(_ id: String, role: String = "member") -> RoomMember {
        RoomMember(userID: id, username: id, nickname: id.uppercased(), role: role)
    }

    // MARK: - 角色 -> 可见操作集

    func testOwnerSeesEveryAction() {
        let policy = GroupPolicy(currentUserID: "owner", ownerID: "owner")
        XCTAssertTrue(policy.isOwner)
        XCTAssertTrue(policy.canManage)
        XCTAssertTrue(policy.canInvite)
        XCTAssertTrue(policy.canRemoveMembers)
        XCTAssertTrue(policy.canEditInfo)
        XCTAssertTrue(policy.canEditAnnouncement)
        XCTAssertTrue(policy.canEditSettings)
        XCTAssertTrue(policy.canReviewJoinRequests)
        XCTAssertTrue(policy.canManageRules)
        XCTAssertTrue(policy.canMute)
        XCTAssertTrue(policy.canAppointAdmins)
        XCTAssertTrue(policy.canTransferOwner)
        XCTAssertTrue(policy.canDissolve)
        // 群主不能退出群聊，只能转让或解散。
        XCTAssertFalse(policy.canLeave)
    }

    func testAdminManagesButCannotAppointTransferOrDissolve() {
        let byAdminList = GroupPolicy(currentUserID: "admin", ownerID: "owner", adminIDs: ["admin"])
        let byMemberRole = GroupPolicy(currentUserID: "admin", ownerID: "owner", memberRole: "admin")
        for policy in [byAdminList, byMemberRole] {
            XCTAssertTrue(policy.isAdmin)
            XCTAssertFalse(policy.isOwner)
            XCTAssertTrue(policy.canManage)
            XCTAssertTrue(policy.canInvite)
            XCTAssertTrue(policy.canRemoveMembers)
            XCTAssertTrue(policy.canEditAnnouncement)
            XCTAssertTrue(policy.canMute)
            XCTAssertFalse(policy.canAppointAdmins)
            XCTAssertFalse(policy.canTransferOwner)
            XCTAssertFalse(policy.canDissolve)
            XCTAssertTrue(policy.canLeave)
        }
    }

    func testPlainMemberOnlyInvitesWhenGroupAllowsIt() {
        let closed = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "member")
        XCTAssertFalse(closed.canManage)
        XCTAssertFalse(closed.canInvite)
        XCTAssertFalse(closed.canRemoveMembers)
        XCTAssertFalse(closed.canEditInfo)
        XCTAssertFalse(closed.canEditAnnouncement)
        XCTAssertFalse(closed.canEditSettings)
        XCTAssertFalse(closed.canReviewJoinRequests)
        XCTAssertFalse(closed.canManageRules)
        XCTAssertFalse(closed.canMute)
        XCTAssertFalse(closed.canAppointAdmins)
        XCTAssertFalse(closed.canDissolve)
        XCTAssertTrue(closed.canLeave)

        let open = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "member", memberCanInvite: true)
        XCTAssertTrue(open.canInvite)
        XCTAssertFalse(open.canManage)
    }

    func testPinPermissionMatrix() {
        let owner = GroupPolicy(currentUserID: "me", ownerID: "me")
        let admin = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "admin")
        let adminByList = GroupPolicy(currentUserID: "me", ownerID: "owner", adminIDs: ["me"])
        let member = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "member")
        let memberAllowed = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "member", memberCanPinMessages: true)
        let ownerSwitchOff = GroupPolicy(currentUserID: "me", ownerID: "me", memberCanPinMessages: false)
        let adminSwitchOff = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "admin", memberCanPinMessages: false)

        XCTAssertTrue(owner.canPinMessages)
        XCTAssertTrue(ownerSwitchOff.canPinMessages)
        XCTAssertTrue(admin.canPinMessages)
        XCTAssertTrue(adminByList.canPinMessages)
        XCTAssertTrue(adminSwitchOff.canPinMessages)
        XCTAssertFalse(member.canPinMessages)
        XCTAssertTrue(memberAllowed.canPinMessages)
        XCTAssertFalse(GroupPolicy(currentUserID: "", ownerID: "").canPinMessages)

        // 按房间类型：群聊走策略（未加载时保守为否），私聊/收藏夹恒可。
        XCTAssertTrue(GroupPolicy.canPinMessages(roomType: .group, policy: admin))
        XCTAssertFalse(GroupPolicy.canPinMessages(roomType: .group, policy: member))
        XCTAssertTrue(GroupPolicy.canPinMessages(roomType: .group, policy: memberAllowed))
        XCTAssertFalse(GroupPolicy.canPinMessages(roomType: .group, policy: nil))
        XCTAssertTrue(GroupPolicy.canPinMessages(roomType: .privateChat, policy: nil))
        XCTAssertTrue(GroupPolicy.canPinMessages(roomType: .privateChat, policy: member))
        XCTAssertTrue(GroupPolicy.canPinMessages(roomType: .favorite, policy: nil))
    }

    @MainActor
    func testSheetActionBuilderHidesPinWithoutPermission() {
        let message = ChatMessage(id: "m1", roomID: "r", senderID: "x", senderName: "X", content: "c", timestamp: Date())
        func ids(canPin: Bool) -> [String] {
            MessageSheetActionBuilder.actionIDs(.init(
                message: message, currentUserID: "me", isGroup: true, isFavorited: false, canEdit: false,
                canForward: false, canFavorite: false, canTranslate: false, canCopy: false, canPin: canPin
            ))
        }
        XCTAssertTrue(ids(canPin: true).contains("pin"))
        XCTAssertFalse(ids(canPin: false).contains("pin"))
    }

    func testUnknownUserHasNoPrivileges() {
        let policy = GroupPolicy(currentUserID: "", ownerID: "", adminIDs: [""], memberRole: nil)
        XCTAssertFalse(policy.isOwner)
        XCTAssertFalse(policy.isAdmin)
        XCTAssertFalse(policy.canManage)
    }

    // MARK: - 成员过滤

    func testRemovableMembersExcludeOwnerAndSelf() {
        let policy = GroupPolicy(currentUserID: "admin", ownerID: "owner", adminIDs: ["admin"])
        XCTAssertFalse(policy.isRemovable(member("owner", role: "owner")))
        XCTAssertFalse(policy.isRemovable(member("admin", role: "admin")))
        XCTAssertTrue(policy.isRemovable(member("bob")))
    }

    func testMuteCandidatesExcludeMutedAdminsOwnerAndSelf() {
        let policy = GroupPolicy(currentUserID: "admin", ownerID: "owner", adminIDs: ["admin", "admin2"])
        let members = [
            member("owner", role: "owner"), member("admin", role: "admin"), member("admin2", role: "admin"),
            member("muted"), member("bob"), member("carol"),
        ]
        let candidates = policy.muteCandidates(members: members, activeMutedUserIDs: ["muted"])
        XCTAssertEqual(candidates.map(\.userID), ["bob", "carol"])
    }

    func testAdminCandidatesExcludeOwnerAndExistingAdmins() {
        let policy = GroupPolicy(currentUserID: "owner", ownerID: "owner")
        let members = [member("owner", role: "owner"), member("a", role: "admin"), member("b")]
        let admins = [GroupAdmin(id: "x", roomID: "r", adminID: "a", appointedBy: "owner")]
        XCTAssertEqual(policy.adminCandidates(members: members, admins: admins).map(\.userID), ["b"])
        let listed = admins + [GroupAdmin(id: "y", roomID: "r", adminID: "owner", appointedBy: "owner")]
        XCTAssertEqual(policy.visibleAdmins(listed).map(\.adminID), ["a"])
    }

    func testInviteCandidatesFilterExistingMembersAndSearchNameOrAccount() {
        struct Contact { let id: String, name: String, account: String }
        let contacts = [
            Contact(id: "1", name: "Alice", account: "alice01"),
            Contact(id: "2", name: "Bob", account: "builder"),
            Contact(id: "3", name: "Carol", account: "carol"),
        ]
        func run(_ keyword: String) -> [String] {
            GroupPolicy.inviteCandidates(
                contacts: contacts, memberIDs: ["3"], keyword: keyword,
                userID: \.id, displayName: \.name, username: \.account
            ).map(\.id)
        }
        XCTAssertEqual(run(""), ["1", "2"])
        XCTAssertEqual(run("  ALI "), ["1"])
        XCTAssertEqual(run("build"), ["2"])
        XCTAssertEqual(run("carol"), [], "已在群里的联系人不能再被邀请")
    }

    func testFilterMembersByNicknameOrUsername() {
        let members = [member("user-1"), member("user-22"), RoomMember(userID: "x", username: "zed", nickname: nil)]
        XCTAssertEqual(GroupPolicy.filterMembers(members, keyword: " ").count, 3)
        XCTAssertEqual(GroupPolicy.filterMembers(members, keyword: "USER-2").map(\.userID), ["user-22"])
        XCTAssertEqual(GroupPolicy.filterMembers(members, keyword: "zed").map(\.userID), ["x"])
    }

    // MARK: - 群成员显示名（好友备注 > 昵称 > 账号）

    private var alvaroA: RoomMember { RoomMember(userID: "u-a", username: "alvaro_a", nickname: "Alvaro") }
    private var alvaroB: RoomMember { RoomMember(userID: "u-b", username: "alvaro_b", nickname: "alvaro") }

    func testMemberRemarksMapsTrimmedNonEmptyRemarksByUserID() {
        let contacts = [
            ContactSummary(userID: "u-a", username: "alvaro_a", remark: "  Alvaro 客户 VIP "),
            ContactSummary(userID: "u-b", username: "alvaro_b", remark: "   "),
            ContactSummary(userID: "u-c", username: "carol", remark: nil),
        ]
        XCTAssertEqual(GroupPolicy.memberRemarks(contacts: contacts), ["u-a": "Alvaro 客户 VIP"])
        XCTAssertEqual(GroupPolicy.memberRemarks(contacts: []), [:], "好友数据不可用时为空映射")
    }

    func testPrimaryNameWithRemarkShowsNicknameAndAccountBelow() {
        XCTAssertEqual(GroupPolicy.memberPrimaryName(alvaroA, remark: " 马德里客户 "), "马德里客户")
        XCTAssertEqual(GroupPolicy.memberSecondaryLine(alvaroA, remark: "马德里客户"), "Alvaro · @alvaro_a")
    }

    func testPrimaryNameWithoutRemarkFallsBackToNicknameThenAccount() {
        XCTAssertEqual(GroupPolicy.memberPrimaryName(alvaroA, remark: nil), "Alvaro")
        XCTAssertEqual(GroupPolicy.memberSecondaryLine(alvaroA, remark: nil), "@alvaro_a")
        XCTAssertEqual(GroupPolicy.memberPrimaryName(alvaroA, remark: "  "), "Alvaro", "空白备注视为无备注")
        XCTAssertEqual(GroupPolicy.memberSecondaryLine(alvaroA, remark: "  "), "@alvaro_a")
    }

    func testEmptyNicknameShowsAccountWithoutSecondLine() {
        let noNickname = RoomMember(userID: "u-z", username: "zed", nickname: "  ")
        XCTAssertEqual(GroupPolicy.memberPrimaryName(noNickname, remark: nil), "zed")
        XCTAssertNil(GroupPolicy.memberSecondaryLine(noNickname, remark: nil))
        let sameAsAccount = RoomMember(userID: "u-y", username: "yan", nickname: "yan")
        XCTAssertNil(GroupPolicy.memberSecondaryLine(sameAsAccount, remark: nil), "昵称与账号相同即主名就是账号")
        // 有备注但昵称为空：只显示 @账号。
        XCTAssertEqual(GroupPolicy.memberPrimaryName(noNickname, remark: "老张"), "老张")
        XCTAssertEqual(GroupPolicy.memberSecondaryLine(noNickname, remark: "老张"), "@zed")
    }

    func testNicknameEqualToRemarkShowsOnlyAccount() {
        XCTAssertEqual(GroupPolicy.memberSecondaryLine(alvaroA, remark: "Alvaro"), "@alvaro_a")
        // 大小写不同视为不同，仍展示昵称以便区分 Alvaro / alvaro。
        XCTAssertEqual(GroupPolicy.memberSecondaryLine(alvaroB, remark: "Alvaro"), "alvaro · @alvaro_b")
    }

    func testSameNicknameDifferentCaseIsDistinguishableByAccount() {
        XCTAssertNotEqual(
            GroupPolicy.memberSecondaryLine(alvaroA, remark: nil),
            GroupPolicy.memberSecondaryLine(alvaroB, remark: nil)
        )
    }

    func testFilterMembersMatchesRemarkNicknameAndAccountIgnoringCase() {
        let members = [alvaroA, alvaroB, RoomMember(userID: "u-c", username: "carol", nickname: nil)]
        let remarks = ["u-b": "马德里 VIP"]
        XCTAssertEqual(GroupPolicy.filterMembers(members, keyword: "  ALVARO ", remarks: remarks).map(\.userID), ["u-a", "u-b"])
        XCTAssertEqual(GroupPolicy.filterMembers(members, keyword: "vip", remarks: remarks).map(\.userID), ["u-b"], "按备注搜到")
        XCTAssertEqual(GroupPolicy.filterMembers(members, keyword: "ALVARO_B", remarks: remarks).map(\.userID), ["u-b"], "按账号搜到")
        XCTAssertEqual(GroupPolicy.filterMembers(members, keyword: "Carol", remarks: [:]).map(\.userID), ["u-c"])
        XCTAssertEqual(GroupPolicy.filterMembers(members, keyword: "vip").map(\.userID), [], "无好友数据时不按备注匹配")
        XCTAssertEqual(GroupPolicy.filterMembers(members, keyword: "u-", remarks: remarks).map(\.userID), [], "不按内部 userID 匹配")
    }

    // MARK: - 成员宫格（隐私）

    func testMemberGridForOwnerHasAddRemoveThenEightMembers() {
        let policy = GroupPolicy(currentUserID: "owner", ownerID: "owner")
        let members = (0..<20).map { member("m\($0)") }
        let cells = policy.memberGridCells(members: members)
        XCTAssertEqual(cells.count, GroupPolicy.memberGridSlots)
        XCTAssertEqual(Array(cells.prefix(2)), [.add, .remove])
        XCTAssertEqual(cells.dropFirst(2).count, 8)
    }

    func testMemberGridForPlainMemberShowsOnlyMembersAndNoActions() {
        let policy = GroupPolicy(currentUserID: "me", ownerID: "owner")
        let cells = policy.memberGridCells(members: (0..<12).map { member("m\($0)") })
        XCTAssertEqual(cells.count, 10)
        XCTAssertFalse(cells.contains(.add))
        XCTAssertFalse(cells.contains(.remove))
    }

    func testMemberGridHidesMembersWhenServerDoesNotReturnThem() {
        // 隐私规则：成员列表没返回时，普通账号看不到头像宫格；有邀请权限的只剩「添加」。
        let plain = GroupPolicy(currentUserID: "me", ownerID: "owner")
        XCTAssertTrue(plain.memberGridCells(members: []).isEmpty)
        let inviter = GroupPolicy(currentUserID: "me", ownerID: "owner", memberCanInvite: true)
        XCTAssertEqual(inviter.memberGridCells(members: []), [.add])
        let owner = GroupPolicy(currentUserID: "owner", ownerID: "owner")
        XCTAssertEqual(owner.memberGridCells(members: []), [.add, .remove])
    }

    // MARK: - 解散确认

    func testDissolveConfirmationRequiresExactTrimmedNameAndNonBlankRoom() {
        XCTAssertTrue(GroupPolicy.dissolveConfirmationMatches(typed: "  产品群 ", roomName: "产品群"))
        XCTAssertFalse(GroupPolicy.dissolveConfirmationMatches(typed: "产品", roomName: "产品群"))
        XCTAssertFalse(GroupPolicy.dissolveConfirmationMatches(typed: "", roomName: ""))
        XCTAssertFalse(GroupPolicy.dissolveConfirmationMatches(typed: "  ", roomName: "  "))
    }

    // MARK: - 加群页状态判定

    private func joinStatus(
        isMember: Bool = false, approval: Bool, request: JoinRequestStatus? = nil
    ) -> GroupJoinStatus {
        GroupJoinStatus(
            room: GroupJoinRoom(id: "r", name: "Room"),
            isMember: isMember,
            joinApprovalRequired: approval,
            request: request.map { GroupJoinRequest(id: "jr", roomID: "r", applicantID: "me", status: $0) }
        )
    }

    func testJoinPresentationMatrix() {
        let member = GroupJoinPresentation(status: joinStatus(isMember: true, approval: true))
        XCTAssertEqual(member.hint, .member)
        XCTAssertEqual(member.action, .openChat)
        XCTAssertFalse(member.canApply)

        let direct = GroupJoinPresentation(status: joinStatus(approval: false))
        XCTAssertEqual(direct.hint, .direct)
        XCTAssertEqual(direct.action, .join)
        XCTAssertFalse(direct.canApply)

        let fresh = GroupJoinPresentation(status: joinStatus(approval: true))
        XCTAssertNil(fresh.hint)
        XCTAssertEqual(fresh.action, .apply)
        XCTAssertTrue(fresh.canApply)

        let pending = GroupJoinPresentation(status: joinStatus(approval: true, request: .pending))
        XCTAssertEqual(pending.hint, .pending)
        XCTAssertNil(pending.action, "待审批时没有可点的主按钮")
        XCTAssertFalse(pending.canApply)

        let approved = GroupJoinPresentation(status: joinStatus(approval: true, request: .approved))
        XCTAssertEqual(approved.hint, .approved)
        XCTAssertEqual(approved.action, .join)
        XCTAssertTrue(approved.showsLater)

        let rejected = GroupJoinPresentation(status: joinStatus(approval: true, request: .rejected))
        XCTAssertEqual(rejected.hint, .rejected)
        XCTAssertEqual(rejected.action, .reapply)
        XCTAssertTrue(rejected.canApply)
        XCTAssertFalse(rejected.showsLater)
    }

    func testGroupJoinLinkExtractsUUIDFromScanContent() {
        let id = "0a1b2c3d-1111-4222-8333-444455556666"
        XCTAssertEqual(GroupJoinLink.groupID(from: " \(id) "), id)
        XCTAssertEqual(GroupJoinLink.groupID(from: "https://im.example.com/join?group_id=\(id)&from=qr"), id)
        XCTAssertEqual(GroupJoinLink.groupID(from: "redcode://rooms/\(id)/join"), id)
        XCTAssertNil(GroupJoinLink.groupID(from: "hello world"))
        XCTAssertNil(GroupJoinLink.groupID(from: "   "))
        XCTAssertTrue(GroupJoinLink.isValidGroupID(id))
        XCTAssertFalse(GroupJoinLink.isValidGroupID("room-1"))
    }

    // MARK: - 文案表

    func testEveryPresentationKeyResolvesInBothLanguages() {
        var keys = [
            "group_owner", "group_admins", "group_members",
            "group_invitation_pending", "group_invitation_accepted", "group_invitation_declined", "group_invitation_expired",
            "group_request_pending", "group_request_approved", "group_request_rejected",
            "group_join_title", "group_dissolve_title", "group_leave_title", "group_remove_members_body",
        ]
        let operations = [
            "update_group_settings", "create_rule", "update_rule", "delete_rule", "review_join_request",
            "create_invitations", "respond_to_invitation", "add_members", "remove_member", "appoint_admin",
            "remove_admin", "mute_user", "unmute_user", "enable_global_mute", "disable_global_mute", "transfer_group_owner",
        ]
        for operation in operations {
            let key = GroupPresentation.operationLabelKey(operation)
            XCTAssertNotNil(key, operation)
            keys.append(key ?? "")
        }
        XCTAssertNil(GroupPresentation.operationLabelKey("something_new"))
        for language in [AppLanguage.simplifiedChinese, AppLanguage.english] {
            for key in keys {
                XCTAssertNotEqual(RedCodeL10n.string(key, language: language), key, "\(key) 缺少 \(language) 文案")
            }
        }
        XCTAssertEqual(RedCodeL10n.string("group_back", language: .simplifiedChinese), "返回")
        XCTAssertEqual(RedCodeL10n.string("group_back", language: .english), "Back")
    }

    func testAvatarSizingScalesLongestSideAndKeepsSmallImages() {
        XCTAssertEqual(
            GroupAvatarSizing.scaledSize(CGSize(width: 4000, height: 2000), maxDimension: 1024),
            CGSize(width: 1024, height: 512)
        )
        XCTAssertEqual(
            GroupAvatarSizing.scaledSize(CGSize(width: 800, height: 600), maxDimension: 1024),
            CGSize(width: 800, height: 600)
        )
        XCTAssertEqual(GroupAvatarSizing.scaledSize(.zero, maxDimension: 1024), .zero)
    }
}
