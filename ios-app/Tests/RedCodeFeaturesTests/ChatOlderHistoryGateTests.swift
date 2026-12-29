import XCTest
@testable import RedCodeFeatures

final class ChatOlderHistoryGateTests: XCTestCase {
    private func input(_ edit: (inout ChatOlderHistoryGate.Input) -> Void = { _ in }) -> ChatOlderHistoryGate.Input {
        var value = ChatOlderHistoryGate.Input()
        value.olderState = .more
        edit(&value)
        return value
    }

    func testAllowsWhenUserScrolledToTopAndEverythingSettled() {
        XCTAssertTrue(ChatOlderHistoryGate.mayLoad(input()))
        XCTAssertTrue(ChatOlderHistoryGate.mayLoad(input { $0.olderState = .failed }), "失败后可再次触发")
    }

    func testBlocksBeforeUnreadAnchorResolvedOrWhileControllerLoading() {
        XCTAssertFalse(ChatOlderHistoryGate.mayLoad(input { $0.anchorResolved = false }))
        XCTAssertFalse(ChatOlderHistoryGate.mayLoad(input { $0.controllerIsLoading = true }))
    }

    func testBlocksDuringJumpOrHighlightOrContext() {
        XCTAssertFalse(ChatOlderHistoryGate.mayLoad(input { $0.jumpInProgress = true }))
        XCTAssertFalse(ChatOlderHistoryGate.mayLoad(input { $0.highlightInProgress = true }))
        XCTAssertFalse(ChatOlderHistoryGate.mayLoad(input { $0.isViewingContext = true }))
    }

    func testBlocksWhileLoadingOrWhenNoMoreOrMissingPrerequisites() {
        XCTAssertFalse(ChatOlderHistoryGate.mayLoad(input { $0.isLoadingOlder = true }), "加载中不重复触发")
        XCTAssertFalse(ChatOlderHistoryGate.mayLoad(input { $0.olderState = .loading }))
        XCTAssertFalse(ChatOlderHistoryGate.mayLoad(input { $0.olderState = .exhausted }), "没有更多时停止")
        XCTAssertFalse(ChatOlderHistoryGate.mayLoad(input { $0.hasToken = false }))
        XCTAssertFalse(ChatOlderHistoryGate.mayLoad(input { $0.hasAnchorMessage = false }))
    }
}
