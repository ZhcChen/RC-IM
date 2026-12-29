import XCTest
@testable import RedCodeFeatures

final class V4AdaptiveLayoutTests: XCTestCase {
    func testPhoneAndNarrowWindowsStayCompact() {
        for width: CGFloat in [0, 320, 390, 440, 507, 694, 699.9] {
            XCTAssertEqual(V4AdaptiveLayout.resolve(width: width), .compact, "width \(width)")
        }
    }

    func testInvalidWidthIsCompact() {
        XCTAssertEqual(V4AdaptiveLayout.resolve(width: .nan), .compact)
        XCTAssertEqual(V4AdaptiveLayout.resolve(width: .infinity), .compact)
        XCTAssertEqual(V4AdaptiveLayout.resolve(width: -10), .compact)
    }

    func testThresholdEntersSplitWithMinimumSidebar() {
        // 700 * 0.38 = 266 → 夹到最小 320
        XCTAssertEqual(V4AdaptiveLayout.resolve(width: 700), .split(sidebarWidth: 320))
        // iPad mini 竖屏 744
        XCTAssertEqual(V4AdaptiveLayout.resolve(width: 744), .split(sidebarWidth: 320))
    }

    func testSidebarScalesBetweenBounds() {
        // 11 英寸竖屏 834 * 0.38 = 316.9 → 320；横屏 1194 * 0.38 = 453.7 → 400
        XCTAssertEqual(V4AdaptiveLayout.resolve(width: 834), .split(sidebarWidth: 320))
        XCTAssertEqual(V4AdaptiveLayout.resolve(width: 1000), .split(sidebarWidth: 380))
        XCTAssertEqual(V4AdaptiveLayout.resolve(width: 1194), .split(sidebarWidth: 400))
        XCTAssertEqual(V4AdaptiveLayout.resolve(width: 1376), .split(sidebarWidth: 400))
    }

    func testIsSplit() {
        XCTAssertFalse(V4AdaptiveLayout.compact.isSplit)
        XCTAssertTrue(V4AdaptiveLayout.split(sidebarWidth: 320).isSplit)
    }
}
