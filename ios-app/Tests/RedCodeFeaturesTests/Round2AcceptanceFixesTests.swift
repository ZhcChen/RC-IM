import XCTest
@testable import RedCodeFeatures

/// 2026-11-06 第二轮模拟器验收中修复项的纯逻辑回归。
final class Round2AcceptanceFixesTests: XCTestCase {
    func testPlaceholderSummaryIsRecognizedOnlyWhenAllTokensArePlaceholders() {
        XCTAssertTrue(MessageBubble.isPlaceholderSummary("[图片]"))
        XCTAssertTrue(MessageBubble.isPlaceholderSummary("[图片] [文件]"))
        XCTAssertTrue(MessageBubble.isPlaceholderSummary("  [语音]\n"))
        XCTAssertFalse(MessageBubble.isPlaceholderSummary("[图片] 你好"))
        XCTAssertFalse(MessageBubble.isPlaceholderSummary("hola [文件]"))
        XCTAssertFalse(MessageBubble.isPlaceholderSummary("[ok]"))
        XCTAssertFalse(MessageBubble.isPlaceholderSummary(""))
    }

    func testByteCountUsesLanguageNeutralUnits() {
        XCTAssertEqual(Int64(0).formattedByteCount, "0 B")
        XCTAssertEqual(Int64(193).formattedByteCount, "193 B")
        XCTAssertEqual(Int64(1_500).formattedByteCount, "1.5 KB")
        XCTAssertEqual(Int64(25_545).formattedByteCount, "25.5 KB")
        XCTAssertEqual(Int64(102_914).formattedByteCount, "103 KB")
        XCTAssertEqual(Int64(5_000_000).formattedByteCount, "5.0 MB")
        XCTAssertEqual(Int64(-5).formattedByteCount, "0 B")
    }
}
