import XCTest
@testable import RedCodeFeatures

final class V4FollowPagingTests: XCTestCase {
    private let slots = [
        V4PageSlot(x: 3, width: 40), V4PageSlot(x: 43, width: 60), V4PageSlot(x: 103, width: 100),
    ]

    func testInterpolatedFrameAtIntegerPositions() throws {
        let a = try XCTUnwrap(V4FollowPaging.interpolatedFrame(slots, position: 1))
        XCTAssertEqual(a.x, 43, accuracy: 0.001)
        XCTAssertEqual(a.width, 60, accuracy: 0.001)
    }

    func testInterpolatedFrameHalfwayBetweenDifferentWidths() throws {
        let a = try XCTUnwrap(V4FollowPaging.interpolatedFrame(slots, position: 0.5))
        XCTAssertEqual(a.x, 23, accuracy: 0.001)
        XCTAssertEqual(a.width, 50, accuracy: 0.001)
        let b = try XCTUnwrap(V4FollowPaging.interpolatedFrame(slots, position: 1.25))
        XCTAssertEqual(b.x, 43 + 60 * 0.25, accuracy: 0.001)
        XCTAssertEqual(b.width, 60 + 40 * 0.25, accuracy: 0.001)
    }

    func testInterpolatedFrameClampsAndHandlesEmpty() throws {
        XCTAssertNil(V4FollowPaging.interpolatedFrame([], position: 0))
        XCTAssertEqual(try XCTUnwrap(V4FollowPaging.interpolatedFrame(slots, position: -3)).x, 3)
        XCTAssertEqual(try XCTUnwrap(V4FollowPaging.interpolatedFrame(slots, position: 9)).width, 100)
        XCTAssertEqual(try XCTUnwrap(V4FollowPaging.interpolatedFrame([slots[1]], position: 0.7)).x, 43)
    }

    func testActivationCrossfade() {
        XCTAssertEqual(V4FollowPaging.activation(index: 1, position: 1), 1, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.activation(index: 1, position: 1.5), 0.5, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.activation(index: 2, position: 1.5), 0.5, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.activation(index: 0, position: 1.5), 0, accuracy: 0.001)
    }

    func testPositionFollowsFingerAndClamps() {
        XCTAssertEqual(V4FollowPaging.position(startIndex: 2, dx: -100, pageWidth: 400, count: 5), 2.25, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.position(startIndex: 2, dx: 200, pageWidth: 400, count: 5), 1.5, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.position(startIndex: 0, dx: 300, pageWidth: 400, count: 5), 0)
        XCTAssertEqual(V4FollowPaging.position(startIndex: 4, dx: -300, pageWidth: 400, count: 5), 4)
        XCTAssertEqual(V4FollowPaging.position(startIndex: 3, dx: -50, pageWidth: 0, count: 5), 3)
    }

    func testSettleByDistanceHalf() {
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: -200, velocityX: 0, pageWidth: 400), 1, "恰好一半")
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: -199, velocityX: 0, pageWidth: 400), 0)
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: 250, velocityX: 0, pageWidth: 400), -1)
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: 100, velocityX: 700, pageWidth: 400), 0, "速度不到甩的门槛")
    }

    func testSettleByFlickVelocity() {
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: -40, velocityX: -800, pageWidth: 400), 1)
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: 40, velocityX: 1500, pageWidth: 400), -1)
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: -40, velocityX: -799, pageWidth: 400), 0)
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: -5, velocityX: -3000, pageWidth: 400), 0, "位移太小不算甩")
    }

    func testFlickBackwardsReturnsToStart() {
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: -300, velocityX: 1200, pageWidth: 400), 0, "过半但反向甩回")
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: 120, velocityX: -1200, pageWidth: 400), 0)
    }

    func testOwnerHandoffAtEdges() {
        // 往左 = 下一页。
        XCTAssertEqual(V4FollowPaging.owner(startIndex: 4, count: 5, dx: -30), .outer, "最后一页继续往左 -> 外层")
        XCTAssertEqual(V4FollowPaging.owner(startIndex: 4, count: 5, dx: 30), .pager, "最后一页往回滑仍在分组内")
        XCTAssertEqual(V4FollowPaging.owner(startIndex: 0, count: 5, dx: 30), .outer, "第一页继续往右 -> 外层")
        XCTAssertEqual(V4FollowPaging.owner(startIndex: 0, count: 5, dx: -30), .pager)
        XCTAssertEqual(V4FollowPaging.owner(startIndex: 2, count: 5, dx: -30), .pager)
        XCTAssertEqual(V4FollowPaging.owner(startIndex: 2, count: 5, dx: 30), .pager)
        XCTAssertEqual(V4FollowPaging.owner(startIndex: 0, count: 1, dx: -30), .outer, "只有一个分组两边都交外层")
        XCTAssertEqual(V4FollowPaging.owner(startIndex: 0, count: 1, dx: 30), .outer)
    }

    func testColorMixEndpoints() {
        #if canImport(UIKit) || canImport(AppKit)
        let mixed = V4ColorMix.mix(.black, .white, 0.5)
        XCTAssertNotNil(mixed)
        #endif
    }

    // MARK: 主 tab 跟手（两级嵌套接手、页偏移、等宽胶囊）

    func testResolveTargetInnerWhenFolderHasRoom() {
        // 聊天页中间分组：左右都留给分组。
        XCTAssertEqual(V4FollowPaging.resolveTarget(innerIndex: 1, innerCount: 3, outerIndex: 0, outerCount: 4, dx: -50), .inner)
        XCTAssertEqual(V4FollowPaging.resolveTarget(innerIndex: 1, innerCount: 3, outerIndex: 0, outerCount: 4, dx: 50), .inner)
    }

    func testResolveTargetHandsOffToTabAtFolderEdge() {
        // 最后一个分组向左（向外）：交给主 tab；向右仍是分组。
        XCTAssertEqual(V4FollowPaging.resolveTarget(innerIndex: 2, innerCount: 3, outerIndex: 0, outerCount: 4, dx: -50), .outer)
        XCTAssertEqual(V4FollowPaging.resolveTarget(innerIndex: 2, innerCount: 3, outerIndex: 0, outerCount: 4, dx: 50), .inner)
        // 第一个分组向右（向外），聊天不是第一个 tab 时交给主 tab。
        XCTAssertEqual(V4FollowPaging.resolveTarget(innerIndex: 0, innerCount: 3, outerIndex: 1, outerCount: 4, dx: 50), .outer)
    }

    func testResolveTargetNoneWhenBothLevelsAtEdge() {
        // 第一个 tab 的第一个分组向右、最后一个 tab 向左：都到头，不跟手。
        XCTAssertEqual(V4FollowPaging.resolveTarget(innerIndex: 0, innerCount: 3, outerIndex: 0, outerCount: 4, dx: 50), .none)
        XCTAssertEqual(V4FollowPaging.resolveTarget(innerIndex: 0, innerCount: 0, outerIndex: 3, outerCount: 4, dx: -50), .none)
        XCTAssertEqual(V4FollowPaging.resolveTarget(innerIndex: 0, innerCount: 0, outerIndex: 0, outerCount: 4, dx: 0), .none)
    }

    func testResolveTargetWithoutInnerPagerUsesTab() {
        XCTAssertEqual(V4FollowPaging.resolveTarget(innerIndex: 0, innerCount: 0, outerIndex: 1, outerCount: 4, dx: -50), .outer)
        XCTAssertEqual(V4FollowPaging.resolveTarget(innerIndex: 0, innerCount: 0, outerIndex: 1, outerCount: 4, dx: 50), .outer)
    }

    func testTabPositionClampsAtEdges() {
        // 第一个 tab 继续往右拉、最后一个继续往左拉：位置夹紧，页不动。
        XCTAssertEqual(V4FollowPaging.position(startIndex: 0, dx: 200, pageWidth: 400, count: 4), 0, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.position(startIndex: 3, dx: -200, pageWidth: 400, count: 4), 3, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.position(startIndex: 1, dx: -200, pageWidth: 400, count: 4), 1.5, accuracy: 0.001)
    }

    func testPageOffsetShowsHalfAndHalf() {
        // 位置停在联系人(1)与设置(2)中间：联系人左移半页，设置在右半页，聊天与我的在屏外。
        XCTAssertEqual(V4FollowPaging.pageOffset(index: 1, position: 1.5, pageWidth: 400), -200, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.pageOffset(index: 2, position: 1.5, pageWidth: 400), 200, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.pageOffset(index: 0, position: 1.5, pageWidth: 400), -600, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.pageOffset(index: 1, position: 1, pageWidth: 400), 0, accuracy: 0.001)
    }

    func testBottomBarCapsuleHalfwayBetweenEqualSlots() throws {
        // 四项等分 85pt：位置 1.5 时胶囊从 127.5 起、宽度不变，正好跨在联系人与设置中间。
        let slots = (0 ..< 4).map { V4PageSlot(x: CGFloat($0) * 85, width: 85) }
        let frame = try XCTUnwrap(V4FollowPaging.interpolatedFrame(slots, position: 1.5))
        XCTAssertEqual(frame.x, 127.5, accuracy: 0.001)
        XCTAssertEqual(frame.width, 85, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.activation(index: 1, position: 1.5), 0.5, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.activation(index: 2, position: 1.5), 0.5, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.activation(index: 0, position: 1.5), 0, accuracy: 0.001)
    }

    func testTabSettleSameRuleAsFolders() {
        // 主 tab 吸附沿用同一个 settleDelta：过半、快甩翻页，否则弹回。
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: -210, velocityX: 0, pageWidth: 400), 1)
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: -150, velocityX: 0, pageWidth: 400), 0)
        XCTAssertEqual(V4FollowPaging.settleDelta(dx: 60, velocityX: 1200, pageWidth: 400), -1)
    }

    func testJumpMakeOnlyForNonAdjacent() {
        XCTAssertNil(V4TabJump.make(from: 0, to: 1))
        XCTAssertNil(V4TabJump.make(from: 2, to: 2))
        XCTAssertEqual(V4TabJump.make(from: 0, to: 3), V4TabJump(from: 0, to: 3))
        XCTAssertEqual(V4TabJump.make(from: 3, to: 1), V4TabJump(from: 3, to: 1))
    }

    func testJumpForwardOnlyFromAndToMoveOneScreen() {
        let jump = V4TabJump(from: 0, to: 3)
        let w: CGFloat = 400
        func off(_ i: Int, _ p: CGFloat) -> CGFloat { V4FollowPaging.pageOffset(index: i, position: p, pageWidth: w, jump: jump) }
        // 起点：出发页在 0，目标页在右侧一屏之外，中间页都在屏外。
        XCTAssertEqual(off(0, 0), 0, accuracy: 0.001)
        XCTAssertEqual(off(3, 0), 400, accuracy: 0.001)
        // 中点：各露一半。
        XCTAssertEqual(off(0, 1.5), -200, accuracy: 0.001)
        XCTAssertEqual(off(3, 1.5), 200, accuracy: 0.001)
        // 终点：目标页到 0，出发页在左侧一屏。
        XCTAssertEqual(off(0, 3), -400, accuracy: 0.001)
        XCTAssertEqual(off(3, 3), 0, accuracy: 0.001)
        // 全程中间页不进入可视区 [0, 400)：左右边缘都在屏外。
        for step in 0 ... 30 {
            let p = CGFloat(step) / 10
            for i in [1, 2] {
                let x = off(i, p)
                XCTAssertTrue(x <= -w || x >= w, "页 \(i) 位置 \(p) 偏移 \(x) 进入了可视区")
            }
        }
    }

    func testJumpBackwardDirectionMatches() {
        let jump = V4TabJump(from: 3, to: 0)
        let w: CGFloat = 400
        func off(_ i: Int, _ p: CGFloat) -> CGFloat { V4FollowPaging.pageOffset(index: i, position: p, pageWidth: w, jump: jump) }
        XCTAssertEqual(off(3, 3), 0, accuracy: 0.001)
        XCTAssertEqual(off(0, 3), -400, accuracy: 0.001)
        XCTAssertEqual(off(3, 1.5), 200, accuracy: 0.001)
        XCTAssertEqual(off(0, 1.5), -200, accuracy: 0.001)
        XCTAssertEqual(off(0, 0), 0, accuracy: 0.001)
        XCTAssertEqual(off(3, 0), 400, accuracy: 0.001)
        for step in 0 ... 30 {
            let p = CGFloat(step) / 10
            for i in [1, 2] {
                let x = off(i, p)
                XCTAssertTrue(x <= -w || x >= w, "页 \(i) 位置 \(p) 偏移 \(x) 进入了可视区")
            }
        }
    }

    func testNoJumpFallsBackToPlainOffset() {
        XCTAssertEqual(V4FollowPaging.pageOffset(index: 2, position: 1.5, pageWidth: 400, jump: nil), 200, accuracy: 0.001)
        XCTAssertEqual(V4FollowPaging.pageOffset(index: 1, position: 1.5, pageWidth: 400, jump: nil), -200, accuracy: 0.001)
    }
}
