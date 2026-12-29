import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// 024 FR-009：气泡里的 `@名字` 对应到群成员（名字匹配）与切片 / 链接。
final class MentionMemberTapTests: XCTestCase {
    private let ana = RoomMember(userID: "u-ana", username: "Ana_L", nickname: "Ana López")
    private let bob = RoomMember(userID: "u-bob", username: "bob", nickname: "Bobby")
    /// 群成员资料受限：账号为空串，只剩昵称。
    private let restricted = RoomMember(userID: "u-res", username: "", nickname: "Carla")
    private let dupA = RoomMember(userID: "u-d1", username: "d1", nickname: "Twin")
    private let dupB = RoomMember(userID: "u-d2", username: "d2", nickname: "Twin")

    private func resolve(_ token: String, mentioned: [String], members: [RoomMember]? = nil) -> String? {
        GroupMention.memberUserID(
            forToken: token, mentionedUserIDs: mentioned, members: members ?? [ana, bob, restricted, dupA, dupB]
        )
    }

    func testMatchesAccountCaseInsensitively() {
        XCTAssertEqual(resolve("ana_l", mentioned: ["u-ana"]), "u-ana")
        XCTAssertEqual(resolve("ANA_L", mentioned: ["u-ana"]), "u-ana")
        XCTAssertEqual(resolve("bob", mentioned: ["u-ana", "u-bob"]), "u-bob")
    }

    func testRestrictedMemberWithoutAccountMatchesByNicknameOnly() {
        XCTAssertEqual(resolve("carla", mentioned: ["u-res"]), "u-res", "受限成员账号为空，按昵称（不区分大小写）")
        XCTAssertNil(resolve("", mentioned: ["u-res"]), "空账号不能当作匹配所有空 token")
    }

    func testOnlyMembersListedInMentionedUserIDsCanMatch() {
        XCTAssertNil(resolve("bob", mentioned: ["u-ana"]), "名单里没有这个成员：不对应")
        XCTAssertNil(resolve("bob", mentioned: []), "没有点名 ID（旧服务端 / 只 @所有人）：不对应")
        XCTAssertNil(resolve("zed", mentioned: ["u-ana", "u-bob"]), "找不到成员 / 已退群：无动作")
        XCTAssertNil(resolve("bob", mentioned: ["u-bob"], members: []), "成员名单没加载")
    }

    func testMentionAllTokensNeverResolveToAMember() {
        let all = RoomMember(userID: "u-all", username: "all", nickname: nil)
        for token in ["all", "everyone", "所有人", "全体成员"] {
            XCTAssertNil(resolve(token, mentioned: ["u-all"], members: [all]), token)
        }
    }

    func testAccountBeatsNicknameAndAmbiguousNicknameDoesNotResolve() {
        // 账号命中优先于别人的昵称同名。
        let decoy = RoomMember(userID: "u-x", username: "x", nickname: "bob")
        XCTAssertEqual(resolve("bob", mentioned: ["u-x", "u-bob"], members: [decoy, bob]), "u-bob")
        // 昵称重名且都被点名：无法确定指谁。
        XCTAssertNil(resolve("twin", mentioned: ["u-d1", "u-d2"]))
        // 只点名了其中一位时可以对应。
        XCTAssertEqual(resolve("twin", mentioned: ["u-d2"]), "u-d2")
    }

    func testScannedMentionsFeedTheResolverAndSegmenterProducesTappableSegments() {
        let text = "hi @Ana_L, @all 和 @zed 看下 https://x.com/@bob"
        let scanned = MentionAll.scannedMentions(in: text)
        XCTAssertEqual(scanned.map(\.token), ["ana_l", "all", "zed", "bob"])

        let members = scanned.compactMap { item in
            resolve(item.token, mentioned: ["u-ana", "u-bob"]).map { (range: item.range, userID: $0) }
        }
        XCTAssertEqual(members.map(\.userID), ["u-ana", "u-bob"])

        let entities = TextEntities.find(in: text)
        let segments = MessageBodySegmenter.segments(
            text: text, entities: entities, mentionRanges: MentionAll.ranges(in: text), memberMentions: members
        )
        XCTAssertEqual(segments.map(\.text).joined(), text, "切片拼接后与原文逐字相同")
        XCTAssertEqual(segments.filter { $0.mentionUserID != nil }.map(\.text), ["@Ana_L"])
        XCTAssertEqual(segments.first { $0.mentionUserID == "u-ana" }?.isMention, false)
        XCTAssertEqual(segments.first { $0.text == "@all" }?.mentionUserID, nil, "@所有人只高亮，不可点")
        XCTAssertNil(segments.first { $0.text == "@zed" }?.mentionUserID, "对应不到成员：不可点")
        XCTAssertNotNil(segments.first { $0.link != nil }, "网址仍是链接")
        XCTAssertNil(segments.first { $0.link != nil }?.mentionUserID, "网址里的 @bob 不当成员 @")
    }

    func testMentionLinkRoundTripsAndRejectsOtherURLs() throws {
        let url = try XCTUnwrap(MentionLink.url(userID: "u-ana"))
        XCTAssertEqual(MentionLink.parse(url), "u-ana")
        XCTAssertNil(MentionLink.parse(try XCTUnwrap(URL(string: "https://example.com/?id=u-ana"))))
        XCTAssertNil(MentionLink.parse(try XCTUnwrap(URL(string: "redcode-entity://email?v=a@b.com"))))
    }
}
