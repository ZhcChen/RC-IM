import XCTest
@testable import RedCodeFeatures

/// 021 FR-020：Esc 关闭最上层浮层。
@MainActor
final class V4EscapeCenterTests: XCTestCase {
    func testClosesTopmostFirst() {
        let center = V4EscapeCenter()
        var closed: [String] = []
        let sheet = UUID(), menu = UUID()
        center.register(sheet) { closed.append("sheet") }
        center.register(menu) { closed.append("menu") }
        XCTAssertTrue(center.isActive)
        XCTAssertTrue(center.closeTopmost())
        XCTAssertEqual(closed, ["menu"])
        XCTAssertTrue(center.closeTopmost())
        XCTAssertEqual(closed, ["menu", "sheet"])
        XCTAssertFalse(center.closeTopmost())
        XCTAssertFalse(center.isActive)
    }

    func testUnregisterAndReRegisterMovesToTop() {
        let center = V4EscapeCenter()
        var closed: [String] = []
        let a = UUID(), b = UUID()
        center.register(a) { closed.append("a") }
        center.register(b) { closed.append("b") }
        center.unregister(b)
        center.register(a) { closed.append("a2") }
        center.closeTopmost()
        XCTAssertEqual(closed, ["a2"])
        XCTAssertFalse(center.isActive, "重复登记不会留下重复项")
    }
}
