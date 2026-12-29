import XCTest
@testable import RedCodeFeatures

final class RedCodeThemeTests: XCTestCase {
    func testHexParsingSupportsRGBAndARGBWithOptionalHash() {
        XCTAssertEqual(RedCodeColorToken(hex: "#00C2B3")?.argb, 0xFF00_C2B3)
        XCTAssertEqual(RedCodeColorToken(hex: "00c2b3")?.argb, 0xFF00_C2B3)
        XCTAssertEqual(RedCodeColorToken(hex: "#0D162339")?.argb, 0x0D16_2339)
        XCTAssertEqual(RedCodeColorToken(hex: " #FFFFFF ")?.argb, 0xFFFF_FFFF)
    }

    func testHexParsingRejectsInvalidInput() {
        XCTAssertNil(RedCodeColorToken(hex: ""))
        XCTAssertNil(RedCodeColorToken(hex: "#12345"))
        XCTAssertNil(RedCodeColorToken(hex: "#GGGGGG"))
        XCTAssertNil(RedCodeColorToken(hex: "#1234567890"))
    }

    func testChannelDecomposition() throws {
        let token = RedCodeColorToken(argb: 0x0D16_2339)
        XCTAssertEqual(token.alpha, 13.0 / 255, accuracy: 1e-9)
        XCTAssertEqual(token.red, 22.0 / 255, accuracy: 1e-9)
        XCTAssertEqual(token.green, 35.0 / 255, accuracy: 1e-9)
        XCTAssertEqual(token.blue, 57.0 / 255, accuracy: 1e-9)
    }

    func testKeyColorsMatchAndroidTheme() {
        XCTAssertEqual(RedCodeColors.primary.argb, 0xFF00_C2B3)
        XCTAssertEqual(RedCodeColors.primaryStrong.argb, 0xFF00_554E)
        // 角标统一使用 Android 当前颜色：品牌青 + 白字。
        XCTAssertEqual(RedCodeColors.badge.argb, 0xFF00_C2B3)
        XCTAssertEqual(RedCodeColors.onBadge.argb, 0xFFFF_FFFF)
        XCTAssertEqual(RedCodeColors.background.argb, 0xFFF3_F3F5)
        XCTAssertEqual(RedCodeColors.textPrimary.argb, 0xFF01_1627)
        XCTAssertEqual(RedCodeColors.textSecondary.argb, 0xFF70_7991)
        XCTAssertEqual(RedCodeColors.danger.argb, 0xFFF6_695E)
        XCTAssertEqual(RedCodeColors.v3Danger.argb, 0xFFD9_3A30)
        XCTAssertEqual(RedCodeColors.v3OutgoingQuote.argb, 0xFF00_796F)
        XCTAssertEqual(RedCodeColors.v3ChatCanvas.argb, 0xFFF8_FCFD)
        XCTAssertEqual(RedCodeColors.toastBackground.argb, 0xEB17_1E1E)
        XCTAssertEqual(RedCodeColors.searchSurface, RedCodeColors.fieldSurface)
    }

    func testSpacingSizingAndMotionMatchAndroid() {
        let regular = RedCodeSpacing.regular
        XCTAssertEqual([regular.xxs, regular.xs, regular.sm, regular.md, regular.lg, regular.xl], [4, 8, 12, 16, 20, 24])
        XCTAssertEqual(RedCodeSpacing.narrow.sm, 10)
        XCTAssertEqual(RedCodeSpacing.narrow.md, 14)
        XCTAssertEqual(RedCodeSpacing.narrow.lg, 18)
        XCTAssertEqual(RedCodeSpacing.narrow.xl, 20)
        XCTAssertEqual(RedCodeSpacing.narrow.xs, 8)

        XCTAssertEqual(RedCodeSizing.regular.conversationHeight, 76)
        XCTAssertEqual(RedCodeSizing.regular.navigationHeight, 70)
        XCTAssertEqual(RedCodeSizing.regular.navigationIcon, 26)
        XCTAssertEqual(RedCodeSizing.narrow.conversationHeight, 64)
        XCTAssertEqual(RedCodeSizing.narrow.navigationIcon, 23)
        XCTAssertEqual(RedCodeSizing.narrow.navigationSurfaceWidth, 40)
        // 窄屏未覆盖项沿用常规值。
        XCTAssertEqual(RedCodeSizing.narrow.composerHeight, 40)
        XCTAssertEqual(RedCodeSizing.narrow.fieldHeight, 48)

        XCTAssertEqual(RedCodeMotion.standard.feedbackMillis, 140)
        XCTAssertEqual(RedCodeMotion.standard.pageMillis, 220)
        XCTAssertEqual(RedCodeMotion.standard.messageMillis, 280)
        XCTAssertEqual(RedCodeMotion.standard.page, 0.22, accuracy: 1e-9)
    }

    func testNarrowThresholdMatchesAndroid() {
        XCTAssertFalse(RedCodeLayoutClass.isNarrow(width: 0))
        XCTAssertTrue(RedCodeLayoutClass.isNarrow(width: 359))
        XCTAssertFalse(RedCodeLayoutClass.isNarrow(width: 360))
        XCTAssertEqual(RedCodeMetrics.resolve(width: 320), .narrow)
        XCTAssertEqual(RedCodeMetrics.resolve(width: 390), .regular)
    }

    func testRadiusTokens() {
        XCTAssertEqual(RedCodeRadius.extraSmall, 8)
        XCTAssertEqual(RedCodeRadius.small, 14)
        XCTAssertEqual(RedCodeRadius.medium, 18)
        XCTAssertEqual(RedCodeRadius.large, 22)
        XCTAssertEqual(RedCodeRadius.card, 16)
    }

    func testTypographyTablesMatchAndroid() {
        XCTAssertEqual(RedCodeTypography.style(.headlineLarge), RedCodeTextStyle(size: 28, lineHeight: 36, weight: 700))
        XCTAssertEqual(RedCodeTypography.style(.titleLarge), RedCodeTextStyle(size: 18, lineHeight: 26, weight: 600))
        XCTAssertEqual(RedCodeTypography.style(.bodyMedium), RedCodeTextStyle(size: 14, lineHeight: 22, weight: 400))
        XCTAssertEqual(RedCodeTypography.style(.labelSmall), RedCodeTextStyle(size: 12, lineHeight: 18, weight: 500))
        XCTAssertEqual(RedCodeTypography.style(.headlineLarge, narrow: true), RedCodeTextStyle(size: 24, lineHeight: 32, weight: 700))
        XCTAssertEqual(RedCodeTypography.style(.bodyLarge, narrow: true), RedCodeTextStyle(size: 14, lineHeight: 20, weight: 400))
        XCTAssertEqual(RedCodeTypography.style(.labelSmall, narrow: true), RedCodeTextStyle(size: 11, lineHeight: 16, weight: 500))
        // bodySmall 窄屏不变。
        XCTAssertEqual(RedCodeTypography.style(.bodySmall, narrow: true), RedCodeTypography.style(.bodySmall))
    }
}
