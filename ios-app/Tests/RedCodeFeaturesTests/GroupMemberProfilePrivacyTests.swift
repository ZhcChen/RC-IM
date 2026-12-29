import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 后台开关「群成员资料仅群主/管理员可见」（`group_member_profile_admin_only`）的客户端口径：
/// 受限真值表、点成员拦截与放行、发送者显示名不回落账号、空账号不渲染、40305 统一提示与名片页加好友入口。
@MainActor
final class GroupMemberProfilePrivacyTests: XCTestCase {
    override func setUp() {
        super.setUp()
        RedCodeL10n.override = .spanish
    }

    override func tearDown() {
        RedCodeL10n.override = nil
        super.tearDown()
    }

    private let members = [
        RoomMember(userID: "owner", username: "13800000001", nickname: "Olivia", role: "owner"),
        RoomMember(userID: "admin", username: "13800000002", role: "admin"),
        RoomMember(userID: "me", username: "13800000003", nickname: "Me", role: "member"),
        // 开关开启时服务端已把受限普通成员的 username 置空。
        RoomMember(userID: "user-peer-1234abcd", username: "", nickname: "Pedro", role: "member"),
        RoomMember(userID: "user-nonick-9876fedc", username: "", nickname: "  ", role: "member"),
        RoomMember(userID: "friend", username: "13800000006", nickname: "Fran", role: "member"),
    ]

    private func memberPolicy(contactAdmins: Bool = false) -> GroupPolicy {
        GroupPolicy(currentUserID: "me", ownerID: "owner", adminIDs: ["admin"], memberRole: "member",
                    memberCanContactAdmins: contactAdmins)
    }

    private func adminPolicy() -> GroupPolicy {
        GroupPolicy(currentUserID: "admin", ownerID: "owner", adminIDs: ["admin"], memberRole: "admin")
    }

    // MARK: - 真值表

    func testRestrictionTruthTable() {
        let roles: [String?] = ["owner", "admin", "member", nil]
        for enabled in [true, false] {
            for viewer in roles {
                for target in roles {
                    for isSelf in [true, false] {
                        for isFriend in [true, false] {
                            let actual = GroupPolicy.isMemberProfileRestricted(
                                enabled: enabled, viewerRole: viewer, targetRole: target, isSelf: isSelf, isFriend: isFriend
                            )
                            let manager: (String?) -> Bool = { $0 == "owner" || $0 == "admin" }
                            let expected = enabled && !isSelf && !isFriend && !manager(viewer) && !manager(target)
                            XCTAssertEqual(actual, expected, "enabled=\(enabled) viewer=\(viewer ?? "nil") target=\(target ?? "nil") self=\(isSelf) friend=\(isFriend)")
                        }
                    }
                }
            }
        }
    }

    // MARK: - 点成员：拦截与放行

    func testSwitchOffKeepsExistingBehaviour() {
        let policy = memberPolicy()
        XCTAssertEqual(policy.memberTapAction(userID: "user-peer-1234abcd", members: members, profileAdminOnly: false, friendIDs: []), .none)
        XCTAssertEqual(policy.memberTapAction(userID: "owner", members: members, profileAdminOnly: false, friendIDs: []), .none)
        // 开关关闭 + 群设置允许联系管理员：照旧弹资料卡。
        let contactPolicy = memberPolicy(contactAdmins: true)
        XCTAssertEqual(
            contactPolicy.memberTapAction(userID: "owner", members: members, profileAdminOnly: false, friendIDs: []).contactUserID,
            "owner"
        )
    }

    func testSwitchOnBlocksOrdinaryMemberTappingOrdinaryMember() {
        let policy = memberPolicy()
        XCTAssertEqual(policy.memberTapAction(userID: "user-peer-1234abcd", members: members, profileAdminOnly: true, friendIDs: []), .restricted)
        XCTAssertEqual(policy.memberTapAction(userID: "user-nonick-9876fedc", members: members, profileAdminOnly: true, friendIDs: []), .restricted)
    }

    func testSwitchOnAllowsSelfFriendAndManagers() {
        let policy = memberPolicy()
        XCTAssertEqual(policy.memberTapAction(userID: "me", members: members, profileAdminOnly: true, friendIDs: []), .none, "点自己照常")
        XCTAssertEqual(policy.memberTapAction(userID: "friend", members: members, profileAdminOnly: true, friendIDs: ["friend"]), .none, "好友照常")
        XCTAssertEqual(policy.memberTapAction(userID: "owner", members: members, profileAdminOnly: true, friendIDs: []), .none, "群主照常")
        XCTAssertEqual(policy.memberTapAction(userID: "admin", members: members, profileAdminOnly: true, friendIDs: []), .none, "管理员照常")
        let contactPolicy = memberPolicy(contactAdmins: true)
        XCTAssertEqual(
            contactPolicy.memberTapAction(userID: "admin", members: members, profileAdminOnly: true, friendIDs: []).contactUserID,
            "admin", "允许联系管理员时仍弹资料卡"
        )
    }

    func testAdminViewerIsNotRestricted() {
        let policy = adminPolicy()
        XCTAssertEqual(
            policy.memberTapAction(userID: "user-peer-1234abcd", members: members, profileAdminOnly: true, friendIDs: []).contactUserID,
            "user-peer-1234abcd"
        )
        let owner = GroupPolicy(currentUserID: "owner", ownerID: "owner", memberRole: "owner")
        XCTAssertEqual(
            owner.memberTapAction(userID: "user-peer-1234abcd", members: members, profileAdminOnly: true, friendIDs: []).contactUserID,
            "user-peer-1234abcd"
        )
    }

    func testUnknownViewerRoleOrMissingMemberGivesNoRestrictedHint() {
        let unknown = GroupPolicy(currentUserID: "me", ownerID: "owner")
        XCTAssertEqual(unknown.memberTapAction(userID: "user-peer-1234abcd", members: members, profileAdminOnly: true, friendIDs: []), .none)
        XCTAssertEqual(memberPolicy().memberTapAction(userID: "left-user", members: members, profileAdminOnly: true, friendIDs: []), .none)
    }

    // MARK: - 发送者显示名不回落账号

    func testSenderNameUnchangedWhenSwitchOff() {
        let name = memberPolicy().senderDisplayName(
            senderID: "user-nonick-9876fedc", rawName: "13800000005", members: members, profileAdminOnly: false, friendIDs: []
        )
        XCTAssertEqual(name, "13800000005")
    }

    func testSenderNameDoesNotFallBackToUsernameWhenSwitchOn() {
        let policy = memberPolicy()
        XCTAssertEqual(
            policy.senderDisplayName(senderID: "user-peer-1234abcd", rawName: "Pedro", members: members, profileAdminOnly: true, friendIDs: []),
            "Pedro"
        )
        XCTAssertEqual(
            policy.senderDisplayName(senderID: "user-nonick-9876fedc", rawName: "13800000005", members: members, profileAdminOnly: true, friendIDs: []),
            "Miembro (9876fedc)", "昵称为空：用户 ID 后 8 位占位，不显示 sender_username"
        )
        XCTAssertEqual(
            policy.senderDisplayName(senderID: "left-user-00001111", rawName: "13800000009", members: members, profileAdminOnly: true, friendIDs: []),
            "Miembro (00001111)", "已退群/成员未加载：无法确认，同样不回落"
        )
        XCTAssertEqual(
            GroupPolicy.senderDisplayName(
                policy: nil, senderID: "user-nonick-9876fedc", rawName: "13800000005", currentUserID: "me",
                members: [], profileAdminOnly: true, friendIDs: []
            ),
            "Miembro (9876fedc)", "策略未加载时保守处理"
        )
    }

    func testSenderNameKeptForSelfFriendManagersAndAdminViewer() {
        let policy = memberPolicy()
        XCTAssertEqual(policy.senderDisplayName(senderID: "me", rawName: "13800000003", members: members, profileAdminOnly: true, friendIDs: []), "13800000003")
        XCTAssertEqual(policy.senderDisplayName(senderID: "friend", rawName: "Fran", members: members, profileAdminOnly: true, friendIDs: ["friend"]), "Fran")
        XCTAssertEqual(policy.senderDisplayName(senderID: "admin", rawName: "13800000002", members: members, profileAdminOnly: true, friendIDs: []), "13800000002")
        XCTAssertEqual(
            adminPolicy().senderDisplayName(senderID: "user-nonick-9876fedc", rawName: "13800000005", members: members, profileAdminOnly: true, friendIDs: []),
            "13800000005", "管理员视角不受限"
        )
    }

    // MARK: - 空账号不渲染 / 成员名占位

    func testEmptyUsernameRendersNoAccountLineAndPlaceholderName() {
        XCTAssertNil(GroupPolicy.accountLine(username: ""))
        XCTAssertNil(GroupPolicy.accountLine(username: "  "))
        XCTAssertEqual(GroupPolicy.accountLine(username: "bob"), "@bob")

        let restricted = members[4]
        XCTAssertEqual(GroupPolicy.memberPrimaryName(restricted, remark: nil), "Miembro (9876fedc)")
        XCTAssertNil(GroupPolicy.memberSecondaryLine(restricted, remark: nil))
        XCTAssertNil(GroupPolicy.memberSecondaryLine(members[3], remark: nil), "有昵称但账号为空：不显示 @ 行")
        XCTAssertEqual(GroupPolicy.memberPrimaryName(members[3], remark: nil), "Pedro")
        XCTAssertEqual(GroupPolicy.memberSafeName(nickname: nil, username: "", userID: "abcdef0123456789"), "Miembro (23456789)")
        XCTAssertEqual(GroupPolicy.memberSafeName(nickname: nil, username: "bob", userID: "u"), "bob", "账号可见时行为不变")
        XCTAssertEqual(GroupPolicy.contactCardName(member: restricted, contact: nil), "Miembro (9876fedc)")
    }

    // MARK: - 40305 统一提示

    func testMemberProfileRestrictedCodeMapsToSingleMessage() {
        let expected = "No tienes permiso para ver el perfil de este miembro"
        XCTAssertEqual(RedCodeUserText.memberProfileRestrictedMessage, expected)
        let card = NetworkFailure.http(statusCode: 403, message: "无权查看该成员资料", serverCode: 40305)
        let friend = NetworkFailure.http(statusCode: 403, message: "No tienes permiso para añadir a este miembro como amigo", serverCode: 40305)
        XCTAssertTrue(card.isMemberProfileRestricted)
        XCTAssertEqual(RedCodeUserText.message(for: card), expected)
        XCTAssertEqual(RedCodeUserText.message(for: friend), expected)
        // 错误码丢失时按服务端固定中文原文兜底。
        XCTAssertEqual(RedCodeUserText.message(for: NetworkFailure.http(statusCode: 403, message: "无权添加该成员为好友")), expected)
        // 其它 403 不受影响。
        let other = NetworkFailure.http(statusCode: 403, message: "只能查看自己或好友", serverCode: 40301)
        XCTAssertFalse(other.isMemberProfileRestricted)
        XCTAssertEqual(RedCodeUserText.message(for: other), RedCodeL10n.string("error_forbidden"))
    }

    func testRestrictedMessageLocalizedInAllLanguages() {
        for language in AppLanguage.allCases {
            let value = RedCodeL10n.string("group_member_profile_restricted", language: language)
            XCTAssertNotEqual(value, "group_member_profile_restricted", "\(language) 缺少文案")
            XCTAssertFalse(value.isEmpty)
        }
        XCTAssertEqual(RedCodeL10n.string("group_member_profile_restricted", language: .simplifiedChinese), "无权查看该成员资料")
    }

    // MARK: - 名片页：40305 时隐藏加好友与账号

    func testUserCardRestrictedHidesAddFriendAndAccount() async {
        let relation = StubRelationAPI(cardError: NetworkFailure.http(statusCode: 403, message: "无权查看该成员资料", serverCode: 40305))
        let controller = UserCardController(
            seed: ContactProfileSeed(userID: "u9", username: ""), friendAPI: StubFriendAPI(), relationAPI: relation
        )
        XCTAssertTrue(controller.canSendFriendRequest)

        await controller.load(token: "tok")

        XCTAssertTrue(controller.isProfileRestricted)
        XCTAssertFalse(controller.canSendFriendRequest)
        XCTAssertFalse(controller.showsAccount)
        XCTAssertEqual(controller.errorMessage, "No tienes permiso para ver el perfil de este miembro")
        let sent = await controller.sendFriendRequest(message: nil, token: "tok")
        XCTAssertFalse(sent, "受限后不再发起好友申请")
    }

    func testFriendRequest40305MarksRestricted() async {
        let friend = StubFriendAPI(sendError: NetworkFailure.http(statusCode: 403, message: "无权添加该成员为好友", serverCode: 40305))
        let controller = UserCardController(
            seed: ContactProfileSeed(userID: "u9", username: "bob"), friendAPI: friend, relationAPI: StubRelationAPI()
        )
        let ok = await controller.sendFriendRequest(message: nil, token: "tok")
        XCTAssertFalse(ok)
        XCTAssertTrue(controller.isProfileRestricted)
        XCTAssertFalse(controller.canSendFriendRequest)
        XCTAssertEqual(controller.errorMessage, "No tienes permiso para ver el perfil de este miembro")
    }

    func testUserCardOtherErrorsKeepAddFriend() async {
        let relation = StubRelationAPI(cardError: NetworkFailure(kind: .notFound, message: "用户不存在", statusCode: 404))
        let controller = UserCardController(
            seed: ContactProfileSeed(userID: "u2", username: "bob"), friendAPI: StubFriendAPI(), relationAPI: relation
        )
        await controller.load(token: "tok")
        XCTAssertFalse(controller.isProfileRestricted)
        XCTAssertTrue(controller.canSendFriendRequest)
        XCTAssertTrue(controller.showsAccount)
    }
}

private extension GroupMemberTapAction {
    var contactUserID: String? {
        if case .contact(let member) = self { return member.userID }
        return nil
    }
}
