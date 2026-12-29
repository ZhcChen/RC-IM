import XCTest
@testable import RedCodeFeatures

final class SettingsDocumentDateTests: XCTestCase {
    func testIsoTimestampWithFractionIsFormattedWithoutRawText() {
        let text = SettingsDocumentText.displayDate("2026-10-31T17:44:37.250386+00:00")
        XCTAssertFalse(text.contains("T17"))
        XCTAssertTrue(text.contains("2026"))
    }

    func testPlainIsoAndInvalidInput() {
        XCTAssertTrue(SettingsDocumentText.displayDate("2026-10-31T17:44:37Z").contains("2026"))
        XCTAssertEqual(SettingsDocumentText.displayDate("no-date"), "no-date")
    }
}
