import RedCodeNetworking
import XCTest
@testable import RedCodeFeatures

final class V4SwipePagingTests: XCTestCase {
    /// 默认：聊天 Tab（下标 0）、4 个 Tab、5 个分组。
    private func decide(
        dx: CGFloat, dy: CGFloat = 0, vx: CGFloat = 0,
        folder: Int? = 2, folders: Int = 5, tab: Int = 0, enabled: Bool = true
    ) -> V4SwipePagingAction {
        V4SwipePaging.decide(
            dx: dx, dy: dy, velocityX: vx, folderIndex: folder, folderCount: folders,
            tabIndex: tab, tabCount: 4, isEnabled: enabled
        )
    }

    func testThresholdBoundaries() {
        XCTAssertEqual(decide(dx: -60), .folder(delta: 1), "恰好 60pt 触发")
        XCTAssertEqual(decide(dx: -59.9), .none)
        XCTAssertEqual(decide(dx: 60), .folder(delta: -1))
        XCTAssertEqual(decide(dx: 0), .none)
    }

    func testFastFlickRelaxesDistance() {
        XCTAssertEqual(decide(dx: -30, vx: -800), .folder(delta: 1))
        XCTAssertEqual(decide(dx: -30, vx: -799), .none)
        XCTAssertEqual(decide(dx: -29, vx: -2000), .none, "再快也要有最小位移")
    }

    func testDiagonalIgnored() {
        XCTAssertEqual(decide(dx: -90, dy: 60), .folder(delta: 1), "恰好 1.5 倍触发")
        XCTAssertEqual(decide(dx: -89, dy: 60), .none)
        XCTAssertEqual(decide(dx: -120, dy: 120), .none)
        XCTAssertEqual(decide(dx: -40, dy: 35, vx: -3000), .none, "速度快但斜向也忽略")
    }

    func testFolderMiddleSwitchesFolder() {
        XCTAssertEqual(decide(dx: -80, folder: 2), .folder(delta: 1))
        XCTAssertEqual(decide(dx: 80, folder: 2), .folder(delta: -1))
    }

    func testLastFolderLeftSwipeSwitchesToNextTab() {
        XCTAssertEqual(decide(dx: -80, folder: 4, tab: 0), .tab(delta: 1))
        XCTAssertEqual(decide(dx: -80, folder: 0, folders: 1, tab: 0), .tab(delta: 1), "只有一个分组时直接切 Tab")
    }

    func testFirstFolderRightSwipeHasNoPreviousTab() {
        XCTAssertEqual(decide(dx: 80, folder: 0, tab: 0), .none)
        XCTAssertEqual(decide(dx: 80, folder: 0, folders: 1, tab: 0), .none)
    }

    func testOtherTabsSwitchTabs() {
        XCTAssertEqual(decide(dx: -80, folder: nil, tab: 1), .tab(delta: 1))
        XCTAssertEqual(decide(dx: 80, folder: nil, tab: 1), .tab(delta: -1), "联系人向右 -> 聊天")
        XCTAssertEqual(decide(dx: -80, folder: nil, tab: 2), .tab(delta: 1))
        XCTAssertEqual(decide(dx: 80, folder: nil, tab: 3), .tab(delta: -1))
    }

    func testTabEdges() {
        XCTAssertEqual(decide(dx: -80, folder: nil, tab: 3), .none, "最右 Tab 再向左不动")
        XCTAssertEqual(decide(dx: 80, folder: nil, tab: 0), .none)
    }

    func testDisabledNeverTriggers() {
        XCTAssertEqual(decide(dx: -200, enabled: false), .none)
        XCTAssertEqual(decide(dx: -200, folder: nil, tab: 1, enabled: false), .none)
    }

    func testSelectionToggleTargets() {
        func chat(_ id: String, pinned: Bool = false, muted: Bool = false) -> ChatSummary {
            ChatSummary(roomID: id, displayName: id, roomType: .group, isMuted: muted, isPinned: pinned)
        }
        XCTAssertFalse(V4ChatSelectionToggle.pinTarget(for: []))
        XCTAssertTrue(V4ChatSelectionToggle.pinTarget(for: [chat("a"), chat("b")]))
        XCTAssertTrue(V4ChatSelectionToggle.pinTarget(for: [chat("a", pinned: true), chat("b")]), "部分已置顶 -> 全部置顶")
        XCTAssertFalse(V4ChatSelectionToggle.pinTarget(for: [chat("a", pinned: true), chat("b", pinned: true)]), "全部已置顶 -> 取消")
        XCTAssertTrue(V4ChatSelectionToggle.muteTarget(for: [chat("a", muted: true), chat("b")]))
        XCTAssertFalse(V4ChatSelectionToggle.muteTarget(for: [chat("a", muted: true), chat("b", muted: true)]))
    }
}
