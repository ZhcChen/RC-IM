import XCTest
@testable import RedCodeFeatures
import RedCodeNetworking

/// 011 T048：添加成员提交方式与结果提示、私聊信息页对方资料、联系人资料页找私聊会话、拍照入口判定、外部链接路由。
@MainActor
final class T048ProfileGroupLinkTests: XCTestCase {
    // MARK: 添加成员（019 FR-034）

    func testAddMembersModeManagersAddMembersInvite() {
        XCTAssertEqual(AddGroupMembersMode(canManage: true, inviteRequiresApproval: true), .add)
        XCTAssertEqual(AddGroupMembersMode(canManage: true, inviteRequiresApproval: false), .add)
        XCTAssertEqual(AddGroupMembersMode(canManage: false, inviteRequiresApproval: true), .invite(needsApproval: true))
        XCTAssertEqual(AddGroupMembersMode(canManage: false, inviteRequiresApproval: false), .invite(needsApproval: false))
        XCTAssertEqual(AddGroupMembersMode.add.primaryTitleKey, "v4_groups_submit_add_count")
        XCTAssertEqual(AddGroupMembersMode.invite(needsApproval: false).primaryTitleKey, "v4_groups_submit_invite_count")
    }

    func testAddMembersOutcomeNamesEachCategoryWithRemarkFirst() {
        let contacts = [
            ContactSummary(userID: "a", username: "ana01", nickname: "Ana", remark: "Anita"),
            ContactSummary(userID: "b", username: "bo02", nickname: "Bo"),
            ContactSummary(userID: "c", username: "cy03"),
        ]
        let message = AddGroupMembersMode.outcomeMessage(
            for: AddMembersResult(addedUserIDs: ["a"], invitedUserIDs: ["b"], rejectedUserIDs: ["c", "zz"]),
            contacts: contacts
        )
        XCTAssertEqual(message, [
            RedCodeL10n.format("v4_group_add_joined", "Anita"),
            RedCodeL10n.format("v4_group_invite_sent", "Bo"),
            RedCodeL10n.format("v4_group_add_rejected", ["cy03", "zz"].joined(separator: RedCodeL10n.string("v4_list_separator"))),
        ].joined(separator: "\n"))
        XCTAssertEqual(
            AddGroupMembersMode.outcomeMessage(for: AddMembersResult(addedUserIDs: [], skippedUserIDs: ["a"]), contacts: contacts),
            RedCodeL10n.string("group_invite_skip_already_member"),
            "全部跳过（已在群中）时也要有反馈"
        )
        XCTAssertNil(AddGroupMembersMode.outcomeMessage(for: AddMembersResult(addedUserIDs: []), contacts: contacts))
    }

    // MARK: 私聊信息页对方资料

    func testPeerModelHidesEverythingWithoutPeer() {
        let model = V4ChatInfoPeerModel.make(
            hasPeer: false, relation: .friend, showsAccount: true, accountName: "bob", phone: "+52 55 1234",
            isBlocked: true, isSubmitting: false, canDeleteChat: true
        )
        XCTAssertNil(model.username)
        XCTAssertNil(model.phone)
        XCTAssertFalse(model.isFriend)
        XCTAssertFalse(model.isBlocked)
        XCTAssertFalse(model.hasPeer)
        XCTAssertTrue(model.canDeleteChat, "对方注销后仍可删除聊天")
    }

    func testPeerModelFollowsPrivacyAndRelation() {
        let friend = V4ChatInfoPeerModel.make(
            hasPeer: true, relation: .friend, showsAccount: true, accountName: " bob ", phone: "+52 55 1234",
            isBlocked: false, isSubmitting: false, canDeleteChat: true
        )
        XCTAssertEqual(friend.username, "bob")
        XCTAssertEqual(friend.phone, "+52 55 1234")
        XCTAssertTrue(friend.isFriend)

        let restricted = V4ChatInfoPeerModel.make(
            hasPeer: true, relation: .none, showsAccount: false, accountName: "bob", phone: nil,
            isBlocked: true, isSubmitting: false, canDeleteChat: true
        )
        XCTAssertNil(restricted.username, "资料受限时不显示用户名")
        XCTAssertNil(restricted.phone, "服务端没返回手机号时不显示")
        XCTAssertFalse(restricted.isFriend)
        XCTAssertTrue(restricted.isBlocked)
    }

    func testPeerSeedPrefersContactThenChat() {
        let chat = ChatSummary(roomID: "p1", displayName: "Bobby", roomType: .privateChat, avatarObjectKey: "a.png",
                               lastMessagePreview: "", lastMessageAt: nil, friendUserID: "u2")
        let friend = ChatInfoView.peerSeed(chat: chat, contacts: [ContactSummary(userID: "u2", username: "bob", nickname: "Bob")])
        XCTAssertEqual(friend.userID, "u2")
        XCTAssertEqual(friend.username, "bob")
        let stranger = ChatInfoView.peerSeed(chat: chat, contacts: [])
        XCTAssertEqual(stranger.userID, "u2")
        XCTAssertEqual(stranger.username, "")
        XCTAssertEqual(stranger.nickname, "Bobby")
        XCTAssertEqual(stranger.avatarObjectKey, "a.png")
    }

    // MARK: 联系人资料页的私聊会话（静音 / 媒体分段）

    func testPrivateChatLookupIgnoresGroups() {
        let group = ChatSummary(roomID: "g1", displayName: "G", roomType: .group, lastMessagePreview: "", lastMessageAt: nil, friendUserID: "u2")
        let direct = ChatSummary(roomID: "p1", displayName: "Bob", roomType: .privateChat, lastMessagePreview: "", lastMessageAt: nil, friendUserID: "u2")
        XCTAssertEqual(MessagingGapsEnvironment.privateChat(with: "u2", in: [group, direct])?.roomID, "p1")
        XCTAssertNil(MessagingGapsEnvironment.privateChat(with: "u3", in: [group, direct]))
        XCTAssertNil(MessagingGapsEnvironment.privateChat(with: "u2", in: [group]))
    }

    // MARK: 拍照或录像

    func testCameraEntryDecision() {
        XCTAssertEqual(ChatCameraEntry.decide(cameraAvailable: false, authorization: .authorized), .unavailable)
        XCTAssertEqual(ChatCameraEntry.decide(cameraAvailable: true, authorization: .authorized), .present)
        XCTAssertEqual(ChatCameraEntry.decide(cameraAvailable: true, authorization: .notDetermined), .requestAccess)
        XCTAssertEqual(ChatCameraEntry.decide(cameraAvailable: true, authorization: .denied), .showSettingsGuide)
    }

    func testCameraStringsLocalizedInNineLanguages() {
        defer { RedCodeL10n.override = nil }
        let keys = ["v4_attach_camera", "v4_attach_camera_unavailable", "v4_chat_info_delete_chat", "v4_contacts_friend_deleted_toast"]
        RedCodeL10n.override = .english
        let english = keys.map { RedCodeL10n.string($0) }
        XCTAssertEqual(AppLanguage.allCases.count, 9)
        for language in AppLanguage.allCases {
            RedCodeL10n.override = language
            for (key, base) in zip(keys, english) {
                let value = RedCodeL10n.string(key)
                XCTAssertNotEqual(value, key, "\(language) 缺 \(key)")
                if language != .english { XCTAssertNotEqual(value, base, "\(language) 的 \(key) 回落成英文") }
            }
        }
    }

    // MARK: 外部链接

    func testExternalLinkParserRoutesGroupLinksOnly() throws {
        let groupID = "0f8fad5b-d9cb-469f-a165-70867728950e"
        let code = "AbCdEfGhIjKlMnOpQrStUv"
        XCTAssertEqual(ExternalLinkParser.target(for: try XCTUnwrap(URL(string: "redcode-im://group/\(groupID)"))), .joinGroup(code: groupID))
        XCTAssertEqual(ExternalLinkParser.target(for: try XCTUnwrap(URL(string: "https://www.imchatly.com/g/\(code)"))), .joinGroup(code: code))
        XCTAssertEqual(ExternalLinkParser.target(for: try XCTUnwrap(URL(string: "https://a.imchatly.com/g/\(code)"))), .joinGroup(code: code))
        XCTAssertNil(ExternalLinkParser.target(for: try XCTUnwrap(URL(string: "https://evil.example.com/g/\(code)"))), "只认官方站点")
        XCTAssertNil(ExternalLinkParser.target(for: try XCTUnwrap(URL(string: "redcode-im://u/abcdEFGH1234"))), "个人二维码不走加群")
        XCTAssertNil(ExternalLinkParser.target(for: try XCTUnwrap(URL(string: "https://www.imchatly.com/qr/\(groupID)"))), "扫码登录内容不处理")
        XCTAssertNil(ExternalLinkParser.target(for: try XCTUnwrap(URL(string: "otherapp://group/\(groupID)"))))
    }

    func testExternalLinkControllerKeepsPendingUntilConsumed() throws {
        let links = ExternalLinkController()
        XCTAssertFalse(links.receive(try XCTUnwrap(URL(string: "redcode-im://u/abcdEFGH1234"))))
        XCTAssertNil(links.pending)
        XCTAssertTrue(links.receive(try XCTUnwrap(URL(string: "https://www.imchatly.com/g/AbCdEfGhIjKlMnOpQrStUv"))))
        let first = links.pending?.id
        XCTAssertTrue(links.receive(try XCTUnwrap(URL(string: "https://www.imchatly.com/g/AbCdEfGhIjKlMnOpQrStUv"))))
        XCTAssertNotEqual(links.pending?.id, first, "同一链接再次打开也要重新路由")
        XCTAssertEqual(links.consume(), .joinGroup(code: "AbCdEfGhIjKlMnOpQrStUv"))
        XCTAssertNil(links.pending)
        XCTAssertNil(links.consume())
    }
}
