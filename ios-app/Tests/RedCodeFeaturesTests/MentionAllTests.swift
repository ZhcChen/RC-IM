import XCTest
@testable import RedCodeFeatures
import RedCodeNetworking

final class MentionAllTests: XCTestCase {
    func testRecognizesAllAliases() {
        for token in ["@所有人", "@All", "@EVERYONE", "@here", "@全体成员", "@全体", "@全员", "@全体人员"] {
            XCTAssertTrue(MentionAll.contains(in: token), token)
            XCTAssertTrue(MentionAll.contains(in: "大家注意 \(token) 开会"), token)
        }
    }

    func testChineseDirectlyBeforeAtStillCounts() {
        XCTAssertTrue(MentionAll.contains(in: "前面@所有人"))
        XCTAssertTrue(MentionAll.contains(in: "(@all)"))
    }

    func testRejectsEmailAndLookalikes() {
        XCTAssertFalse(MentionAll.contains(in: "mail me@all.com"))
        XCTAssertFalse(MentionAll.contains(in: "a_b@everyone"))
        XCTAssertFalse(MentionAll.contains(in: "x.@all"))
        XCTAssertFalse(MentionAll.contains(in: "x+@all"))
        XCTAssertFalse(MentionAll.contains(in: "x-@all"))
        XCTAssertFalse(MentionAll.contains(in: "@所有人们"))
        XCTAssertFalse(MentionAll.contains(in: "@allx"))
        XCTAssertFalse(MentionAll.contains(in: "@alice"))
        XCTAssertFalse(MentionAll.contains(in: "@"))
        XCTAssertFalse(MentionAll.contains(in: "所有人"))
        XCTAssertFalse(MentionAll.contains(in: ""))
    }

    func testMixedMentions() {
        XCTAssertTrue(MentionAll.contains(in: "@alice @bob @here"))
        XCTAssertTrue(MentionAll.contains(in: "me@x.com 和 @全体成员"))
        XCTAssertFalse(MentionAll.contains(in: "@alice @bob me@all.com"))
        let text = "@alice @所有人 and @All"
        let ranges = MentionAll.ranges(in: text)
        XCTAssertEqual(ranges.map { String(text[$0]) }, ["@所有人", "@All"])
    }

    func testPendingPrefixRange() {
        func pending(_ text: String) -> String? {
            MentionAll.pendingPrefixRange(in: text).map { String(text[$0]) }
        }
        XCTAssertEqual(pending("@"), "@")
        XCTAssertEqual(pending("hello @"), "@")
        XCTAssertEqual(pending("hello @al"), "@al")
        XCTAssertEqual(pending("hello @所"), "@所")
        XCTAssertEqual(pending("@EVE"), "@EVE")
        XCTAssertNil(pending("hello @ali"))
        XCTAssertNil(pending("hello @alice "))
        XCTAssertNil(pending("me@"))
        XCTAssertNil(pending("me@al"))
        XCTAssertNil(pending("no at here"))
    }

    func testCompletingReplacesPrefix() {
        XCTAssertEqual(MentionAll.completing("大家好 @所", languageCode: "zh-Hans"), "大家好 @所有人 ")
        XCTAssertEqual(MentionAll.completing("@", languageCode: "zh-Hans-CN"), "@所有人 ")
        XCTAssertEqual(MentionAll.completing("hi @al", languageCode: "en-US"), "hi @all ")
        XCTAssertEqual(MentionAll.completing("@", languageCode: "ja"), "@all ")
        XCTAssertEqual(MentionAll.completing("@", languageCode: "zh-Hant-TW"), "@所有人 ")
        XCTAssertEqual(MentionAll.completing("plain", languageCode: "en"), "plain")
        XCTAssertTrue(MentionAll.contains(in: MentionAll.completing("@", languageCode: "en")))
        XCTAssertTrue(MentionAll.contains(in: MentionAll.completing("@", languageCode: "zh-Hans")))
    }
}

final class MentionAllUITests: XCTestCase {
    func testSegmentsReassembleOriginalText() {
        let text = "hi @alice @所有人, and @All!"
        let segments = MentionAll.segments(in: text)
        XCTAssertEqual(segments.map(\.text).joined(), text)
        XCTAssertEqual(segments.filter(\.isMention).map(\.text), ["@所有人", "@All"])
        XCTAssertEqual(MentionAll.segments(in: "plain").map(\.isMention), [false])
        XCTAssertTrue(MentionAll.segments(in: "").isEmpty)
    }

    func testInsertionTextFollowsLanguage() {
        XCTAssertEqual(MentionAll.insertionText(languageCode: "zh-CN"), "@所有人 ")
        XCTAssertEqual(MentionAll.insertionText(languageCode: "zh-Hant"), "@所有人 ")
        XCTAssertEqual(MentionAll.insertionText(languageCode: "zh-TW"), "@所有人 ")
        XCTAssertEqual(MentionAll.insertionText(languageCode: "es"), "@all ")
        XCTAssertEqual(MentionAll.insertionText(languageCode: "ja"), "@all ")
    }

    func testListMarkOnlyForUnreadGroupWithMention() {
        XCTAssertTrue(MentionAll.shouldMarkInList(roomType: .group, unreadCount: 2, preview: "Bob: @所有人 开会"))
        XCTAssertFalse(MentionAll.shouldMarkInList(roomType: .group, unreadCount: 0, preview: "@所有人 开会"))
        XCTAssertFalse(MentionAll.shouldMarkInList(roomType: .privateChat, unreadCount: 2, preview: "@all"))
        XCTAssertFalse(MentionAll.shouldMarkInList(roomType: .group, unreadCount: 2, preview: "mail a@all.com"))
    }

    func testOnlyGroupManagersGetSuggestion() {
        let owner = GroupPolicy(currentUserID: "u1", ownerID: "u1")
        let admin = GroupPolicy(currentUserID: "u2", ownerID: "u1", adminIDs: ["u2"])
        let member = GroupPolicy(currentUserID: "u3", ownerID: "u1", memberRole: "member")
        XCTAssertTrue(GroupPolicy.canMentionAll(roomType: .group, policy: owner))
        XCTAssertTrue(GroupPolicy.canMentionAll(roomType: .group, policy: admin))
        XCTAssertFalse(GroupPolicy.canMentionAll(roomType: .group, policy: member))
        XCTAssertFalse(GroupPolicy.canMentionAll(roomType: .group, policy: nil))
        XCTAssertFalse(GroupPolicy.canMentionAll(roomType: .privateChat, policy: owner))
    }

    func testServerForbiddenMessageIsLocalizedForSendFailure() {
        let raw = "只有群主和管理员可以 @所有人"
        let expected = RedCodeL10n.string("chat_mention_all_forbidden")
        XCTAssertNotEqual(expected, "chat_mention_all_forbidden")
        let failure = NetworkFailure.http(statusCode: 403, message: raw)
        XCTAssertEqual(RedCodeUserText.message(for: failure), expected)
        XCTAssertNotEqual(RedCodeUserText.message(for: failure), RedCodeL10n.string("error_forbidden"))
        for language in AppLanguage.allCases {
            XCTAssertNotEqual(RedCodeL10n.string("chat_mention_all_forbidden", language: language), "chat_mention_all_forbidden")
        }
    }
}
