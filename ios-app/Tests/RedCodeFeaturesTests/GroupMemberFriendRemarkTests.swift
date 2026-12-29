import XCTest
import RedCodeNetworking
@testable import RedCodeFeatures

/// 群成员 `friend_remark`（服务端 291307d15）解码与“备注优先于昵称”显示，以及群内私聊 403 文案。
final class GroupMemberFriendRemarkTests: XCTestCase {
    override func tearDown() {
        RedCodeL10n.override = nil
        super.tearDown()
    }

    private func decode(_ json: String) throws -> RoomMember {
        try JSONDecoder().decode(RoomMember.self, from: Data(json.utf8))
    }

    func testDecodesFriendRemarkAndOldServerWithoutField() throws {
        let withRemark = try decode(#"{"user_id":"u1","username":"a","nickname":"Nick","friend_remark":"  Jefe "}"#)
        XCTAssertEqual(withRemark.friendRemark, "  Jefe ")
        let old = try decode(#"{"user_id":"u2","username":"b"}"#)
        XCTAssertNil(old.friendRemark)
        let nullRemark = try decode(#"{"user_id":"u3","username":"c","friend_remark":null}"#)
        XCTAssertNil(nullRemark.friendRemark)
    }

    func testPrimaryNamePrefersServerRemarkThenLocalContactRemarkWins() {
        let member = RoomMember(userID: "u1", username: "user1", nickname: "Nick", friendRemark: " Jefe ")
        XCTAssertEqual(GroupPolicy.memberPrimaryName(member, remark: nil), "Jefe")
        XCTAssertEqual(GroupPolicy.memberPrimaryName(member, remark: "   "), "Jefe")
        XCTAssertEqual(GroupPolicy.memberPrimaryName(member, remark: "Local"), "Local")
        let blank = RoomMember(userID: "u1", username: "user1", nickname: "Nick", friendRemark: "  ")
        XCTAssertEqual(GroupPolicy.memberPrimaryName(blank, remark: nil), "Nick")
        XCTAssertEqual(GroupPolicy.memberSecondaryLine(member, remark: nil), "Nick · @user1")
    }

    func testFilterContactCardAndSenderNameUseServerRemark() {
        let member = RoomMember(userID: "u1", username: "user1", nickname: "Nick", friendRemark: "Jefe")
        XCTAssertEqual(GroupPolicy.filterMembers([member], keyword: "jefe").count, 1)
        XCTAssertEqual(GroupPolicy.contactCardName(member: member, contact: nil), "Jefe")
        let policy = GroupPolicy(currentUserID: "me", ownerID: "owner")
        XCTAssertEqual(
            policy.senderDisplayName(senderID: "u1", rawName: "Nick", members: [member], profileAdminOnly: false, friendIDs: []),
            "Jefe"
        )
        XCTAssertEqual(
            policy.senderDisplayName(senderID: "u9", rawName: "Otro", members: [member], profileAdminOnly: false, friendIDs: []),
            "Otro"
        )
    }

    func testDirectChat403MessageIsLocalizedInEveryLanguageNotGeneric() {
        let failure = NetworkFailure(
            kind: .forbidden, message: "该群不允许成员私聊群主或管理员", statusCode: 403, serverCode: 40301
        )
        let generic = RedCodeL10n.string("error_forbidden")
        for language in [AppLanguage.simplifiedChinese, .spanish, .english] {
            RedCodeL10n.override = language
            let text = RedCodeUserText.message(for: failure)
            XCTAssertEqual(text, RedCodeL10n.string("group_contact_admins_restricted", language: language))
            XCTAssertNotEqual(text, generic)
        }
        RedCodeL10n.override = .simplifiedChinese
        XCTAssertEqual(RedCodeUserText.message(for: failure), "该群不允许成员私聊群主或管理员")
        RedCodeL10n.override = .spanish
        let es = NetworkFailure(
            kind: .forbidden,
            message: "Este grupo no permite que los miembros escriban en privado al propietario o a los administradores",
            statusCode: 403, serverCode: 40301
        )
        XCTAssertTrue(RedCodeUserText.message(for: es).hasPrefix("Este grupo no permite"))
    }
}
