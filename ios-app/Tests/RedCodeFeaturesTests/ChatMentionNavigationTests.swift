import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// 024 FR-007 / FR-008：打开会话的落点选择与回落、会话内“@”按钮的逐条跳转。
final class ChatMentionNavigationTests: XCTestCase {
    private let me = "u1"

    private func message(
        _ id: String, at seconds: TimeInterval, sender: String = "u2",
        mentions: [String] = [], all: Bool = false, deleted: Bool = false, type: ChatMessageType = .text
    ) -> ChatMessage {
        ChatMessage(
            id: id, roomID: "g1", senderID: sender, senderName: "Ana", content: "x", messageType: type,
            timestamp: Date(timeIntervalSince1970: seconds), isDeleted: deleted,
            meta: ChatMessageMeta(mentionedUserIDs: mentions, mentionAll: all)
        )
    }

    // MARK: 落点

    func testLandingTargetsFirstUnreadMentionOnlyInGroupsWithoutExplicitFocus() {
        XCTAssertEqual(
            ChatMentionLanding.initialTarget(firstUnreadMentionMessageID: "m7", roomType: .group, focusMessageID: nil), "m7"
        )
        XCTAssertNil(
            ChatMentionLanding.initialTarget(firstUnreadMentionMessageID: "m7", roomType: .privateChat, focusMessageID: nil)
        )
        XCTAssertNil(
            ChatMentionLanding.initialTarget(firstUnreadMentionMessageID: "m7", roomType: .group, focusMessageID: "search-hit"),
            "从搜索 / 收藏跳进来时以显式目标为准"
        )
        XCTAssertNil(ChatMentionLanding.initialTarget(firstUnreadMentionMessageID: nil, roomType: .group, focusMessageID: nil))
        XCTAssertNil(ChatMentionLanding.initialTarget(firstUnreadMentionMessageID: "  ", roomType: .group, focusMessageID: nil))
    }

    func testLandingFallsBackToFirstUnreadWhenJumpFails() {
        XCTAssertFalse(ChatMentionLanding.shouldFallbackToUnread(after: .scrolled("m7")))
        XCTAssertFalse(ChatMentionLanding.shouldFallbackToUnread(after: .loadedContext("m7")))
        XCTAssertTrue(ChatMentionLanding.shouldFallbackToUnread(after: .unavailable), "目标已删除 / 被隐藏 / 超出可见范围")
        XCTAssertTrue(ChatMentionLanding.shouldFallbackToUnread(after: .failed))
    }

    // MARK: 逐条跳转

    func testUnreadMentionIDsFollowWatermarkAndExcludeIrrelevantMessages() {
        let messages = [
            message("m1", at: 100, mentions: [me]),
            message("m2", at: 110),
            message("m3", at: 120, all: true),
            message("m4", at: 130, mentions: [me], deleted: true),
            message("m5", at: 140, sender: me, mentions: [me]),
            message("m6", at: 150, mentions: ["u9"]),
            message("m7", at: 160, mentions: [me], type: .system),
            message("m8", at: 170, mentions: [me]),
        ]
        XCTAssertEqual(
            ChatMentionNavigator.unreadMentionIDs(in: messages, currentUserID: me, readUntil: nil, readUntilID: nil),
            ["m1", "m3", "m8"]
        )
        XCTAssertEqual(
            ChatMentionNavigator.unreadMentionIDs(
                in: messages, currentUserID: me, readUntil: Date(timeIntervalSince1970: 120), readUntilID: "m3"
            ),
            ["m8"],
            "水位推进到 m3：m1、m3 已读"
        )
        XCTAssertEqual(
            ChatMentionNavigator.unreadMentionIDs(
                in: messages, currentUserID: me, readUntil: Date(timeIntervalSince1970: 200), readUntilID: "m9"
            ),
            []
        )
    }

    func testNextTargetWalksForwardInTimeOrderAndWraps() {
        let unread = ["m1", "m3", "m8"]
        func next(_ last: String?) -> String? {
            ChatMentionNavigator.nextTarget(unreadIDs: unread, totalUnread: 3, lastJumpedID: last, serverFirstID: "m1")
        }
        XCTAssertEqual(next(nil), "m1")
        XCTAssertEqual(next("m1"), "m3")
        XCTAssertEqual(next("m3"), "m8")
        XCTAssertEqual(next("m8"), "m1", "走到头回到最早一条")
        XCTAssertEqual(next("gone"), "m1", "上次跳到的已读掉了：从最早一条重新开始")
    }

    func testNextTargetPrefersServerFirstWhenOlderMentionsAreNotLoaded() {
        // 未读 @ 共 3 条，只加载了 2 条：缺的那条比已加载的更早，先去服务端给的最早一条。
        XCTAssertEqual(
            ChatMentionNavigator.nextTarget(
                unreadIDs: ["m8", "m9"], totalUnread: 3, lastJumpedID: nil, serverFirstID: "m2"
            ),
            "m2"
        )
        // 刚跳过去之后，下一次点击从已加载的最早一条开始往后走。
        XCTAssertEqual(
            ChatMentionNavigator.nextTarget(
                unreadIDs: ["m8", "m9"], totalUnread: 3, lastJumpedID: "m2", serverFirstID: "m2"
            ),
            "m8"
        )
        // 一条都没加载：只能去服务端给的那条；什么都没有则无动作。
        XCTAssertEqual(
            ChatMentionNavigator.nextTarget(unreadIDs: [], totalUnread: 2, lastJumpedID: nil, serverFirstID: "m2"), "m2"
        )
        XCTAssertNil(ChatMentionNavigator.nextTarget(unreadIDs: [], totalUnread: 0, lastJumpedID: nil, serverFirstID: nil))
    }

    // MARK: 落点重试（目标存在时瞬时失败不应回落到分隔线）

    private final class Script: @unchecked Sendable {
        var outcomes: [ChatJumpOutcome]
        var calls = 0
        var sleeps = 0
        init(_ outcomes: [ChatJumpOutcome]) { self.outcomes = outcomes }
        func next() -> ChatJumpOutcome {
            calls += 1
            return outcomes.isEmpty ? .failed : outcomes.removeFirst()
        }
    }

    @MainActor func testJumpRetriesTransientFailureAndLandsOnTarget() async {
        let script = Script([.failed, .loadedContext("m7")])
        let outcome = await ChatMentionLanding.jumpWithRetry(sleep: { _ in script.sleeps += 1 }, jump: { script.next() })
        XCTAssertEqual(outcome, .loadedContext("m7"))
        XCTAssertFalse(ChatMentionLanding.shouldFallbackToUnread(after: outcome))
        XCTAssertEqual(script.calls, 2)
        XCTAssertEqual(script.sleeps, 1)
    }

    @MainActor func testJumpDoesNotRetryUnavailableTarget() async {
        let script = Script([.unavailable, .scrolled("m7")])
        let outcome = await ChatMentionLanding.jumpWithRetry(sleep: { _ in script.sleeps += 1 }, jump: { script.next() })
        XCTAssertEqual(outcome, .unavailable)
        XCTAssertTrue(ChatMentionLanding.shouldFallbackToUnread(after: outcome))
        XCTAssertEqual(script.calls, 1)
    }

    @MainActor func testJumpFallsBackOnlyAfterAllAttemptsFail() async {
        let script = Script([.failed, .failed, .failed, .scrolled("m7")])
        let outcome = await ChatMentionLanding.jumpWithRetry(maxAttempts: 3, sleep: { _ in }, jump: { script.next() })
        XCTAssertEqual(outcome, .failed)
        XCTAssertTrue(ChatMentionLanding.shouldFallbackToUnread(after: outcome))
        XCTAssertEqual(script.calls, 3)
    }

    @MainActor func testJumpSucceedsFirstTimeWithoutSleeping() async {
        let script = Script([.scrolled("m7")])
        let outcome = await ChatMentionLanding.jumpWithRetry(sleep: { _ in script.sleeps += 1 }, jump: { script.next() })
        XCTAssertEqual(outcome, .scrolled("m7"))
        XCTAssertEqual(script.sleeps, 0)
    }

    func testLandingIgnoresStaleMentionWhenUnreadOrMentionCountIsZero() {
        XCTAssertNil(
            ChatMentionLanding.initialTarget(
                firstUnreadMentionMessageID: "m-old", roomType: .group, focusMessageID: nil,
                unreadCount: 0, unreadMentionCount: 2
            )
        )
        XCTAssertNil(
            ChatMentionLanding.initialTarget(
                firstUnreadMentionMessageID: "m-old", roomType: .group, focusMessageID: nil,
                unreadCount: 2, unreadMentionCount: 0
            )
        )
        XCTAssertEqual(
            ChatMentionLanding.initialTarget(
                firstUnreadMentionMessageID: "m7", roomType: .group, focusMessageID: nil,
                unreadCount: 2, unreadMentionCount: 1
            ),
            "m7"
        )
    }
}
