import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// 021 P2：右栏选中状态与关闭判定。
@MainActor
final class V4SplitChatSelectionTests: XCTestCase {
    private func chat(_ id: String) -> ChatSummary {
        ChatSummary(roomID: id, displayName: id, lastMessageID: "m", lastMessagePreview: "", lastMessageAt: Date(timeIntervalSince1970: 0))
    }

    func testReopeningSameChatRebuilds() {
        // 列表点击同一会话由列表页拦截；走到 open 的（通知等）要回到聊天页，所以重建。
        let selection = V4SplitChatSelection()
        selection.open(chat("a"))
        let token = selection.entry?.token
        selection.open(chat("a"))
        XCTAssertNotEqual(selection.entry?.token, token)
    }

    func testJumpToMessageOrOtherChatRebuilds() {
        let selection = V4SplitChatSelection()
        selection.open(chat("a"))
        let first = selection.entry?.token
        selection.open(chat("a"), focusMessageID: "m1")
        XCTAssertNotEqual(selection.entry?.token, first, "跳到具体消息要重建")
        XCTAssertEqual(selection.entry?.focusMessageID, "m1")
        let second = selection.entry?.token
        selection.open(chat("b"))
        XCTAssertNotEqual(selection.entry?.token, second)
        XCTAssertEqual(selection.chatID, "b")
    }

    func testTakeForCompactClearsPane() {
        let selection = V4SplitChatSelection()
        selection.open(chat("a"))
        XCTAssertEqual(selection.takeForCompact()?.roomID, "a")
        XCTAssertNil(selection.entry)
        XCTAssertNil(selection.takeForCompact())
    }

    func testShouldCloseOnlyWhenListedChatDisappears() {
        XCTAssertTrue(V4SplitChatPane.shouldClose(openedID: "a", wasListed: true, nowListed: ["b"]))
        XCTAssertFalse(V4SplitChatPane.shouldClose(openedID: "a", wasListed: true, nowListed: ["a", "b"]))
        XCTAssertFalse(V4SplitChatPane.shouldClose(openedID: "fav", wasListed: false, nowListed: ["b"]),
                       "打开时就不在列表（收藏夹）不关")
    }
}
