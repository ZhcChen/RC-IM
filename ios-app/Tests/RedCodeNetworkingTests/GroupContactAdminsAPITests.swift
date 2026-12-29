import XCTest
@testable import RedCodeNetworking

/// 群设置 `member_can_contact_admins`：GET 解码（含旧服务端缺字段）与 PATCH 编码。
final class GroupContactAdminsAPITests: XCTestCase {
    func testSettingsSnapshotDecodesContactAdminsSwitch() throws {
        let enabled = try JSONDecoder().decode(
            GroupSettingsSnapshot.self,
            from: Data(#"{"settings":{"room_id":"r","member_can_contact_admins":true}}"#.utf8)
        )
        XCTAssertTrue(enabled.settings.memberCanContactAdmins)

        let disabled = try JSONDecoder().decode(
            GroupSettingsSnapshot.self,
            from: Data(#"{"settings":{"room_id":"r","member_can_contact_admins":false}}"#.utf8)
        )
        XCTAssertFalse(disabled.settings.memberCanContactAdmins)
    }

    func testLegacySettingsWithoutFieldDefaultToFalse() throws {
        let legacy = try JSONDecoder().decode(
            GroupSettingsSnapshot.self,
            from: Data(#"{"settings":{"room_id":"r","member_can_add_friends":true}}"#.utf8)
        )
        XCTAssertFalse(legacy.settings.memberCanContactAdmins, "旧服务端缺字段按 false")
        XCTAssertTrue(legacy.settings.memberCanAddFriends, "既有「成员可互加好友」不受影响")
        XCTAssertFalse(GroupSettingsInfo(roomID: "r").memberCanContactAdmins, "本地构造默认 false")
    }

    func testUpdateRequestEncodesOnlyContactAdminsWhenSet() throws {
        for value in [true, false] {
            let body = try JSONSerialization.jsonObject(
                with: JSONEncoder().encode(UpdateGroupSettingsRequest(memberCanContactAdmins: value))
            ) as? [String: Any]
            XCTAssertEqual(body?["member_can_contact_admins"] as? Bool, value)
            XCTAssertEqual(body?.count, 1, "未设置的字段不应出现在请求体里")
        }
        let other = try JSONSerialization.jsonObject(
            with: JSONEncoder().encode(UpdateGroupSettingsRequest(memberCanAddFriends: true))
        ) as? [String: Any]
        XCTAssertNil(other?["member_can_contact_admins"], "改其它开关时不携带该字段")
    }
}
