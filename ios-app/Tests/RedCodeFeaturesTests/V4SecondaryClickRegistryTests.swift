import XCTest
@testable import RedCodeFeatures

/// 021 FR-021：消息右键打开指针所在消息的菜单。
@MainActor
final class V4SecondaryClickRegistryTests: XCTestCase {
    func testFiresHoveredTarget() {
        let registry = V4SecondaryClickRegistry()
        var fired: [String] = []
        XCTAssertFalse(registry.fire(), "没有悬停目标")
        registry.hover("a", inside: true) { fired.append("a") }
        registry.hover("b", inside: true) { fired.append("b") }
        registry.hover("a", inside: false) { fired.append("a") }
        XCTAssertEqual(registry.hoveredID, "b", "离开旧目标不清掉新目标")
        XCTAssertTrue(registry.fire())
        registry.hover("b", inside: false) { fired.append("b") }
        XCTAssertFalse(registry.fire())
        XCTAssertEqual(fired, ["b"])
    }

    func testDisabledDoesNotFire() {
        let registry = V4SecondaryClickRegistry()
        var count = 0
        registry.hover("m", inside: true) { count += 1 }
        registry.isEnabled = false
        XCTAssertFalse(registry.fire(), "菜单已打开时不响应")
        XCTAssertEqual(count, 0)
    }

    func testResetClearsHoveredTarget() {
        let registry = V4SecondaryClickRegistry()
        var count = 0
        registry.hover("m", inside: true) { count += 1 }
        registry.reset()
        XCTAssertNil(registry.hoveredID)
        XCTAssertFalse(registry.fire(), "聊天页离开后不留过期悬停目标")
        XCTAssertEqual(count, 0)
    }
}
