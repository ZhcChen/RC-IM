import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// V23-30：群聊发送者名 = 我的好友备注 > 昵称 > 账号（受「群成员资料仅群主/管理员可见」约束）。
@MainActor
final class FriendRemarkSenderNameTests: XCTestCase {
    override func setUp() {
        super.setUp()
        RedCodeL10n.override = .spanish
    }

    override func tearDown() {
        RedCodeL10n.override = nil
        super.tearDown()
    }

    private let remarks = ["u-friend": "5530574206/11.12"]
    private let members = [
        RoomMember(userID: "u-friend", username: "5530574206", nickname: "Alvaro"),
        RoomMember(userID: "u-plain", username: "bea01", nickname: "Bea"),
        // 开关开启时服务端已把受限普通成员的 username 置空。
        RoomMember(userID: "user-nonick-9876fedc", username: "", nickname: nil),
    ]

    private func policy() -> GroupPolicy {
        GroupPolicy(currentUserID: "me", ownerID: "owner", adminIDs: [], memberRole: "member")
    }

    func testRemarkWinsThenNicknameForFriendsAndStrangers() {
        let policy = policy()
        XCTAssertEqual(
            policy.senderDisplayName(senderID: "u-friend", rawName: "Alvaro", members: members,
                                     profileAdminOnly: false, friendIDs: ["u-friend"], remarks: remarks),
            "5530574206/11.12"
        )
        XCTAssertEqual(
            policy.senderDisplayName(senderID: "u-plain", rawName: "Bea", members: members,
                                     profileAdminOnly: false, friendIDs: ["u-plain"], remarks: remarks),
            "Bea", "好友但没设备注：昵称"
        )
        XCTAssertEqual(
            policy.senderDisplayName(senderID: "u-stranger", rawName: "Zed", members: members,
                                     profileAdminOnly: false, friendIDs: [], remarks: remarks),
            "Zed", "非好友：昵称"
        )
        XCTAssertEqual(
            GroupPolicy.senderDisplayName(policy: nil, senderID: "u-friend", rawName: "Alvaro", currentUserID: "me",
                                          members: [], profileAdminOnly: false, friendIDs: [], remarks: [" u-friend": "x", "u-friend": "  备注  "]),
            "备注", "备注去首尾空白"
        )
        XCTAssertEqual(GroupPolicy.friendRemark(["u": "   "], senderID: "u"), nil, "空白备注忽略")
    }

    func testSwitchOnEmptyNicknameDoesNotFallBackToAccountButRemarkStillWins() {
        let policy = policy()
        let restricted = policy.senderDisplayName(
            senderID: "user-nonick-9876fedc", rawName: "13800000005", members: members,
            profileAdminOnly: true, friendIDs: [], remarks: [:]
        )
        XCTAssertEqual(restricted, "Miembro (9876fedc)")
        XCTAssertFalse(restricted.contains("13800000005"))
        XCTAssertEqual(
            policy.senderDisplayName(senderID: "user-nonick-9876fedc", rawName: "13800000005", members: members,
                                     profileAdminOnly: true, friendIDs: ["user-nonick-9876fedc"],
                                     remarks: ["user-nonick-9876fedc": "客户A"]),
            "客户A"
        )
    }

    func testReaderNamesAndSearchSenderUseRemark() {
        let withRemark = GroupPolicy.readerNames(userID: "u-friend", nickname: "Alvaro", username: "5530574206", remark: "客户A")
        XCTAssertEqual(withRemark.primary, "客户A")
        XCTAssertEqual(withRemark.secondary, "Alvaro · @5530574206")
        let noRemark = GroupPolicy.readerNames(userID: "u-plain", nickname: "Bea", username: "bea01", remark: nil)
        XCTAssertEqual(noRemark.primary, "Bea")
        XCTAssertEqual(noRemark.secondary, "@bea01")
        let restricted = GroupPolicy.readerNames(userID: "user-nonick-9876fedc", nickname: nil, username: "", remark: nil)
        XCTAssertEqual(restricted.primary, "Miembro (9876fedc)")
        XCTAssertNil(restricted.secondary)

        XCTAssertEqual(GroupPolicy.friendAwareSenderName(senderID: "u-friend", rawName: "Alvaro", remarks: remarks), "5530574206/11.12")
        XCTAssertEqual(GroupPolicy.friendAwareSenderName(senderID: "", rawName: "Alvaro", remarks: remarks), "Alvaro")
    }

    func testMediaPreviewItemsResolveSenderNamesPerMessage() {
        let message = ChatMessage(
            id: "m1", roomID: "r", senderID: "u-friend", senderName: "Alvaro", content: "",
            messageType: .mixed, timestamp: Date(timeIntervalSince1970: 1),
            parts: [ChatMessagePart(position: 0, partType: .image, attachment: ChatMessageAttachment(key: "k1"))]
        )
        let request = MediaPreviewRequest.make(
            from: [message], selecting: "k1",
            senderName: { GroupPolicy.friendAwareSenderName(senderID: $0.senderID, rawName: $0.senderName, remarks: self.remarks) }
        )
        XCTAssertEqual(request?.items.first?.senderName, "5530574206/11.12")
        XCTAssertEqual(MediaPreviewRequest.make(from: [message], selecting: "k1")?.items.first?.senderName, "Alvaro")
    }

    func testControllerRemarksFollowRefreshRemarkUpdateAndDeletion() async throws {
        let cache = GRDBContactCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let relation = StubRelationAPI()
        let controller = ContactsController(
            api: StubFriendAPI(friends: [
                FriendInfo(id: "f1", user: AuthUser(id: "u-friend", username: "5530574206", nickname: "Alvaro"), remark: "旧备注"),
                FriendInfo(id: "f2", user: AuthUser(id: "u-plain", username: "bea01", nickname: "Bea")),
            ]),
            cacheStore: cache, relationAPI: relation
        )
        try await controller.refreshContacts(token: "tok")
        XCTAssertEqual(controller.friendRemarks, ["u-friend": "旧备注"])

        _ = try await controller.updateRemark(userID: "u-friend", remark: "新备注", token: "tok")
        XCTAssertEqual(controller.friendRemarks["u-friend"], "新备注")
        XCTAssertEqual(
            policy().senderDisplayName(senderID: "u-friend", rawName: "Alvaro", members: members,
                                       profileAdminOnly: false, friendIDs: controller.friendUserIDs,
                                       remarks: controller.friendRemarks),
            "新备注"
        )

        try await controller.deleteContact(userID: "u-friend", token: "tok")
        XCTAssertNil(controller.friendRemarks["u-friend"])
        XCTAssertEqual(
            policy().senderDisplayName(senderID: "u-friend", rawName: "Alvaro", members: members,
                                       profileAdminOnly: false, friendIDs: controller.friendUserIDs,
                                       remarks: controller.friendRemarks),
            "Alvaro", "删好友后回落昵称"
        )
    }
}
