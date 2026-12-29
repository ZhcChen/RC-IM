import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 群内直接联系管理员：可点击判定真值表、成员解析、资料卡显示名与开关保存。
@MainActor
final class GroupDirectContactTests: XCTestCase {
    // MARK: - 纯函数真值表

    func testCanDirectContactTruthTable() {
        let roles: [String?] = ["owner", "admin", "member", nil]
        for viewer in roles {
            for target in roles {
                for enabled in [true, false] {
                    for isSelf in [true, false] {
                        let actual = GroupPolicy.canDirectContact(
                            viewerRole: viewer, targetRole: target,
                            memberCanContactAdmins: enabled, isSelf: isSelf
                        )
                        let expected: Bool
                        if isSelf {
                            expected = false
                        } else if viewer == "owner" || viewer == "admin" {
                            expected = true
                        } else if viewer == "member" {
                            expected = enabled && (target == "owner" || target == "admin")
                        } else {
                            expected = false
                        }
                        XCTAssertEqual(
                            actual, expected,
                            "viewer=\(viewer ?? "nil") target=\(target ?? "nil") enabled=\(enabled) self=\(isSelf)"
                        )
                    }
                }
            }
        }
    }

    func testKeyCasesFromRequirement() {
        // 普通成员：开关开 → 可联系群主/管理员；普通成员之间不行。
        XCTAssertTrue(GroupPolicy.canDirectContact(viewerRole: "member", targetRole: "owner", memberCanContactAdmins: true, isSelf: false))
        XCTAssertTrue(GroupPolicy.canDirectContact(viewerRole: "member", targetRole: "admin", memberCanContactAdmins: true, isSelf: false))
        XCTAssertFalse(GroupPolicy.canDirectContact(viewerRole: "member", targetRole: "member", memberCanContactAdmins: true, isSelf: false))
        // 开关关：普通成员点谁都无反应。
        XCTAssertFalse(GroupPolicy.canDirectContact(viewerRole: "member", targetRole: "owner", memberCanContactAdmins: false, isSelf: false))
        // 群主/管理员不受开关限制。
        XCTAssertTrue(GroupPolicy.canDirectContact(viewerRole: "admin", targetRole: "member", memberCanContactAdmins: false, isSelf: false))
        XCTAssertTrue(GroupPolicy.canDirectContact(viewerRole: "owner", targetRole: "member", memberCanContactAdmins: false, isSelf: false))
        // 点自己：无反应。
        XCTAssertFalse(GroupPolicy.canDirectContact(viewerRole: "owner", targetRole: "owner", memberCanContactAdmins: true, isSelf: true))
    }

    // MARK: - 基于已加载成员的判定

    private let members = [
        RoomMember(userID: "owner", username: "olivia", role: "owner"),
        RoomMember(userID: "admin", username: "adam", role: "admin"),
        RoomMember(userID: "me", username: "me", role: "member"),
        RoomMember(userID: "peer", username: "pete", role: "member"),
    ]

    func testMemberViewerFollowsSwitch() {
        let on = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "member", memberCanContactAdmins: true)
        XCTAssertTrue(on.canDirectContact(userID: "owner", members: members))
        XCTAssertTrue(on.canDirectContact(userID: "admin", members: members))
        XCTAssertFalse(on.canDirectContact(userID: "peer", members: members))
        XCTAssertFalse(on.canDirectContact(userID: "me", members: members))
        XCTAssertFalse(on.canDirectContact(userID: "gone", members: members), "不在成员列表（已退群）不可点")
        XCTAssertFalse(on.canDirectContact(userID: "", members: members))

        let off = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "member", memberCanContactAdmins: false)
        for id in ["owner", "admin", "peer", "me"] {
            XCTAssertFalse(off.canDirectContact(userID: id, members: members), id)
        }
    }

    func testManagerViewerIgnoresSwitch() {
        let admin = GroupPolicy(currentUserID: "admin", ownerID: "owner", memberRole: "admin", memberCanContactAdmins: false)
        XCTAssertTrue(admin.canDirectContact(userID: "peer", members: members))
        XCTAssertTrue(admin.canDirectContact(userID: "owner", members: members))
        XCTAssertFalse(admin.canDirectContact(userID: "admin", members: members))

        let owner = GroupPolicy(currentUserID: "owner", ownerID: "owner", memberCanContactAdmins: false)
        XCTAssertTrue(owner.canDirectContact(userID: "me", members: members))
        XCTAssertFalse(owner.canDirectContact(userID: "owner", members: members))
    }

    func testUnknownViewerRoleIsConservative() {
        let unknown = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: nil, memberCanContactAdmins: true)
        XCTAssertNil(unknown.viewerRole)
        XCTAssertFalse(unknown.canDirectContact(userID: "owner", members: members))
    }

    func testTargetRoleUsesOwnerAndAdminData() {
        // 成员列表角色滞后（仍是 member），但管理员集合/群主 ID 已更新：按群主/管理员处理并校正资料卡角色。
        let stale = [RoomMember(userID: "boss", username: "boss", role: "member"),
                     RoomMember(userID: "me", username: "me", role: "member")]
        let policy = GroupPolicy(
            currentUserID: "me", ownerID: "owner", adminIDs: ["boss"], memberRole: "member", memberCanContactAdmins: true
        )
        let resolved = policy.directContactMember(userID: "boss", members: stale)
        XCTAssertEqual(resolved?.role, "admin")
    }

    // MARK: - 资料卡显示名

    func testContactCardNamePrefersFriendRemark() {
        let member = RoomMember(userID: "u1", username: "user1", nickname: "Nick", role: "admin")
        XCTAssertEqual(GroupPolicy.contactCardName(member: member, contact: nil), "Nick")
        XCTAssertEqual(
            GroupPolicy.contactCardName(member: member, contact: ContactSummary(userID: "u1", username: "user1", nickname: "Nick", remark: "Jefe")),
            "Jefe"
        )
        XCTAssertEqual(
            GroupPolicy.contactCardName(member: RoomMember(userID: "u2", username: "user2", nickname: "  "), contact: nil),
            "user2"
        )
    }

    // MARK: - 开关保存

    func testUpdateSettingsSendsContactAdminsAndPolicyReflectsSnapshot() async throws {
        let settings = GroupSettingsInfo(roomID: "room-1", memberCanContactAdmins: true)
        let roomStub = GroupRoomStub(GroupRoomBehavior(settings: GroupSettingsSnapshot(settings: settings)))
        let cache = GRDBGroupCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let controller = GroupManagementController(api: roomStub, cacheStore: cache, extras: nil, mediaAPI: nil)

        XCTAssertFalse(controller.policy(currentUserID: "me").memberCanContactAdmins, "设置未加载时默认关闭")
        try await controller.updateSettings(roomID: "room-1", memberCanContactAdmins: true, token: "t")
        try await controller.updateSettings(roomID: "room-1", memberCanAddFriends: false, token: "t")

        let requests = await roomStub.settingsRequests
        XCTAssertEqual(requests.first?.memberCanContactAdmins, true)
        XCTAssertNil(requests.first?.memberCanAddFriends)
        XCTAssertNil(requests.last?.memberCanContactAdmins, "改其它开关不带该字段")
        XCTAssertTrue(controller.policy(currentUserID: "me").memberCanContactAdmins)
    }

    // MARK: - 本地化

    func testStringsExistInAllLanguages() {
        for language in AppLanguage.allCases {
            for key in ["group_member_contact_admins", "group_member_contact_admins_hint", "group_contact_send_message"] {
                let value = RedCodeL10n.string(key, language: language)
                XCTAssertNotEqual(value, key, "\(language) 缺少 \(key)")
            }
        }
        XCTAssertEqual(RedCodeL10n.string("group_contact_send_message", language: .spanish), "Enviar mensaje")
        XCTAssertEqual(
            RedCodeL10n.string("group_member_contact_admins", language: .spanish),
            "Los miembros pueden contactar a los administradores"
        )
    }
}
