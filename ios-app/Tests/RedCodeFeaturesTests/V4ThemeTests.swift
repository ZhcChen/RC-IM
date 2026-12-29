import SwiftUI
import XCTest
@testable import RedCodeFeatures

@MainActor
final class V4ThemeTests: XCTestCase {
    private var suiteName = ""
    private var defaults: UserDefaults!

    override func setUp() async throws {
        suiteName = UserDefaults.testSuiteName("V4ThemeTests.")
        defaults = UserDefaults(suiteName: suiteName)
    }

    override func tearDown() async throws {
        UserDefaults.removeTestSuite(suiteName)
        defaults = nil
    }

    // MARK: 主色

    func testDefaultAppearanceIsSkyBlueStandardFollowingSystem() {
        let store = V4AppearanceStore(defaults: defaults)
        XCTAssertEqual(store.accentID, "telegram")
        XCTAssertEqual(V4Tokens.accent(store.accentID).name, "天空蓝")
        XCTAssertEqual(store.themeMode, .system)
        XCTAssertEqual(store.fontScale, .standard)
    }

    /// 全部页面已有 v4 浅 / 深色配色（011 T031 收尾），没设置过偏好的用户跟随系统；手动选过的模式照常生效。
    func testUnsetThemeModeFollowsSystem() {
        XCTAssertEqual(V4AppearanceStore.defaultThemeMode, .system)
        let fresh = V4AppearanceStore(defaults: defaults)
        XCTAssertNil(defaults.object(forKey: V4AppearanceStore.Key.themeMode), "读取默认值不写入偏好")
        XCTAssertTrue(fresh.theme(systemScheme: .dark).isDark, "系统深色时为深色")
        XCTAssertFalse(fresh.theme(systemScheme: .light).isDark)
        XCTAssertNil(fresh.themeMode.preferredColorScheme, "跟随系统时不强制状态栏与键盘配色")
    }

    func testManuallyChosenThemeModesStillApply() {
        let store = V4AppearanceStore(defaults: defaults)
        store.selectThemeMode(.dark)
        XCTAssertTrue(store.theme(systemScheme: .light).isDark, "手动选深色仍生效")
        XCTAssertTrue(V4AppearanceStore(defaults: defaults).theme(systemScheme: .light).isDark, "重启后保持")

        store.selectThemeMode(.system)
        let reloaded = V4AppearanceStore(defaults: defaults)
        XCTAssertEqual(reloaded.themeMode, .system, "明确选过“跟随系统”的照常跟随")
        XCTAssertTrue(reloaded.theme(systemScheme: .dark).isDark)
        XCTAssertFalse(reloaded.theme(systemScheme: .light).isDark)

        defaults.set("sepia", forKey: V4AppearanceStore.Key.themeMode)
        XCTAssertEqual(V4AppearanceStore(defaults: defaults).themeMode, .system, "非法值回落默认（跟随系统）")
    }

    func testAccentSelectionPersistsAndReloads() {
        let store = V4AppearanceStore(defaults: defaults)
        store.selectAccent("violet")
        XCTAssertEqual(store.accentID, "violet")
        XCTAssertEqual(defaults.string(forKey: V4AppearanceStore.Key.accent), "violet")

        let reloaded = V4AppearanceStore(defaults: defaults)
        XCTAssertEqual(reloaded.accentID, "violet")
        XCTAssertEqual(reloaded.theme(systemScheme: .light).accent, V4Tokens.accent("violet").light)
        // 没设置过主题模式时跟随系统：系统深色取深色派生色；手动浅色时取浅色派生色。
        XCTAssertEqual(reloaded.theme(systemScheme: .dark).accent, V4Tokens.accent("violet").dark)
        reloaded.selectThemeMode(.light)
        XCTAssertEqual(reloaded.theme(systemScheme: .dark).accent, V4Tokens.accent("violet").light)
    }

    func testUnknownAccentFallsBackToDefault() {
        defaults.set("neon", forKey: V4AppearanceStore.Key.accent)
        XCTAssertEqual(V4AppearanceStore(defaults: defaults).accentID, "telegram")

        let store = V4AppearanceStore(defaults: defaults)
        store.selectAccent("orange")
        store.selectAccent("does-not-exist")
        XCTAssertEqual(store.accentID, "telegram")
        XCTAssertEqual(defaults.string(forKey: V4AppearanceStore.Key.accent), "telegram")
    }

    func testAllNineAccentsResolveToTheirTokens() {
        XCTAssertEqual(V4Tokens.accents.count, 9)
        for accent in V4Tokens.accents {
            let light = V4Theme(isDark: false, accentID: accent.id)
            let dark = V4Theme(isDark: true, accentID: accent.id)
            XCTAssertEqual(light.accentID, accent.id)
            XCTAssertEqual(light.accent, accent.light)
            XCTAssertEqual(dark.accent, accent.dark)
            XCTAssertEqual(light.colors, V4Tokens.light)
            XCTAssertEqual(dark.colors, V4Tokens.dark)
        }
    }

    func testAccentNamesLocalizedInEightLanguagesChineseOnlyInZhHans() {
        let languages: [AppLanguage] = [.english, .spanish, .japanese, .german, .french, .russian, .hindi]
        for accent in V4Tokens.accents {
            let key = V4AccentName.key(for: accent.id)
            XCTAssertEqual(V4AccentName.localized(accent.id, language: .simplifiedChinese), accent.name, "zh-Hans 与令牌中文名一致")
            for language in languages {
                let name = V4AccentName.localized(accent.id, language: language)
                XCTAssertNotEqual(name, key, "\(language) 缺少 \(key)")
                XCTAssertFalse(name.unicodeScalars.contains { (0x4E00 ... 0x9FFF).contains($0.value) }, "\(language) 的 \(key) 不应出现汉字：\(name)")
            }
        }
        XCTAssertEqual(V4AccentName.localized("telegram", language: .spanish), "Azul cielo")
        XCTAssertEqual(V4AccentName.localized("unknown", language: .english), "Sky Blue")
    }

    func testThemeModeAndFontScaleLabelsLocalized() {
        for mode in V4ThemeMode.allCases {
            XCTAssertNotEqual(RedCodeL10n.string(mode.titleKey, language: .spanish), mode.titleKey)
        }
        for scale in V4FontScale.allCases {
            XCTAssertNotEqual(RedCodeL10n.string(scale.titleKey, language: .german), scale.titleKey)
        }
    }

    // MARK: 明暗

    func testThemeModeResolutionAndPersistence() {
        XCTAssertFalse(V4ThemeMode.system.isDark(systemScheme: .light))
        XCTAssertTrue(V4ThemeMode.system.isDark(systemScheme: .dark))
        XCTAssertTrue(V4ThemeMode.dark.isDark(systemScheme: .light))
        XCTAssertFalse(V4ThemeMode.light.isDark(systemScheme: .dark))

        let store = V4AppearanceStore(defaults: defaults)
        store.selectThemeMode(.dark)
        let reloaded = V4AppearanceStore(defaults: defaults)
        XCTAssertEqual(reloaded.themeMode, .dark)
        let theme = reloaded.theme(systemScheme: .light)
        XCTAssertTrue(theme.isDark)
        XCTAssertEqual(theme.colorScheme, .dark)
        XCTAssertEqual(theme.colors.bg, V4Tokens.dark.bg)
    }

    func testDarkSurfacesFollowPrototype() {
        let dark = V4Theme(isDark: true)
        XCTAssertEqual(dark.surfaces.grouped, .black)
        XCTAssertEqual(V4Theme.light.surfaces.grouped, V4Tokens.light.bgSecondary)
        XCTAssertEqual(V4Theme.light.surfaces.section, V4Tokens.light.bg)
    }

    // MARK: 字号

    func testFontScaleFourStepsAndFactors() {
        XCTAssertEqual(V4FontScale.allCases.count, 4)
        XCTAssertEqual(V4FontScale.allCases.map(\.chatFontSize), [13, 15, 17, 19])
        XCTAssertEqual(V4FontScale.standard.factor, 1)
        XCTAssertEqual(V4FontScale.small.factor, 13.0 / 15, accuracy: 1e-9)
        XCTAssertEqual(V4FontScale.extraLarge.factor, 19.0 / 15, accuracy: 1e-9)
        // 标准档不改令牌字号；其它档按比例缩放并取整到 0.5pt。
        XCTAssertEqual(V4FontScale.standard.scaled(V4Tokens.FontSize.lg), 17)
        XCTAssertEqual(V4FontScale.large.scaled(15), 17)
        XCTAssertEqual(V4FontScale.large.scaled(13), 14.5)
        XCTAssertEqual(V4FontScale.small.scaled(17), 14.5)
        XCTAssertEqual(V4FontScale.extraLarge.scaled(10), 12.5)
        let sizes = V4FontScale.allCases.map { $0.scaled(V4Tokens.FontSize.md) }
        XCTAssertEqual(sizes, sizes.sorted(), "档位递增")
    }

    func testFontScalePersistsAndUnknownFallsBack() {
        let store = V4AppearanceStore(defaults: defaults)
        store.selectFontScale(.extraLarge)
        XCTAssertEqual(V4AppearanceStore(defaults: defaults).fontScale, .extraLarge)
        XCTAssertEqual(V4AppearanceStore(defaults: defaults).theme(systemScheme: .light).fontScale, .extraLarge)
        defaults.set("huge", forKey: V4AppearanceStore.Key.fontScale)
        XCTAssertEqual(V4AppearanceStore(defaults: defaults).fontScale, .standard)
    }

    // MARK: 分段控件

    func testSegmentSelectionReportsDirection() {
        var state = V4SegmentState(ids: ["all", "unread", "groups"], selection: "all")
        XCTAssertEqual(state.selectedIndex, 0)
        XCTAssertEqual(state.select("groups"), .forward)
        XCTAssertEqual(state.selection, "groups")
        XCTAssertEqual(state.lastDirection, .forward)
        XCTAssertEqual(state.select("unread"), .backward)
        XCTAssertNil(state.select("unread"), "重复选中不切换")
        XCTAssertNil(state.select("missing"), "不存在的标签忽略")
        XCTAssertEqual(state.selection, "unread")
    }

    func testSegmentInitialSelectionFallsBackToFirst() {
        let state = V4SegmentState(ids: [1, 2, 3], selection: 9)
        XCTAssertEqual(state.selection, 1)
    }

    func testSegmentSwipeTargets() {
        let state = V4SegmentState(ids: ["a", "b", "c"], selection: "b")
        XCTAssertEqual(state.swipeTarget(translation: CGSize(width: -80, height: 10)), "c", "左滑到下一个")
        XCTAssertEqual(state.swipeTarget(translation: CGSize(width: 80, height: -5)), "a", "右滑到上一个")
        XCTAssertNil(state.swipeTarget(translation: CGSize(width: -40, height: 0)), "未过阈值")
        XCTAssertNil(state.swipeTarget(translation: CGSize(width: -80, height: 120)), "垂直为主不切换")

        let first = V4SegmentState(ids: ["a", "b", "c"], selection: "a")
        XCTAssertNil(first.swipeTarget(translation: CGSize(width: 80, height: 0)), "到头不循环")
        let last = V4SegmentState(ids: ["a", "b", "c"], selection: "c")
        XCTAssertNil(last.swipeTarget(translation: CGSize(width: -80, height: 0)))
    }

    // MARK: 图标尺寸补偿

    func testIconStrokeCompensation() {
        XCTAssertEqual(V4IconMetrics.renderedStroke(size: 24), 1.7, accuracy: 1e-9)
        XCTAssertEqual(V4IconMetrics.requiredAssetStroke(size: 20), 2.04, accuracy: 1e-9, "T019：20pt 需要 2.04")
        XCTAssertEqual(V4IconMetrics.requiredAssetStroke(size: 16), 2.55, accuracy: 1e-9)
        XCTAssertEqual(V4IconMetrics.assetStrokeError(size: 24), 0, accuracy: 1e-9)
        XCTAssertEqual(V4IconMetrics.assetStrokeError(size: 16), -1.0 / 3, accuracy: 1e-9)
        XCTAssertEqual(V4IconMetrics.assetStrokeError(size: 40), 2.0 / 3, accuracy: 1e-9)
        // V4Icon 在任何尺寸都以屏幕 1.7pt 描边；关闭补偿时等同资产图。
        for size: CGFloat in [14, 16, 20, 22, 24, 28, 40] {
            XCTAssertEqual(V4IconMetrics.strokeWidth(size: size), 1.7, accuracy: 1e-9)
            XCTAssertEqual(V4IconMetrics.strokeWidth(size: size, compensated: false), 1.7 * size / 24, accuracy: 1e-9)
            // 等价于资产在 viewBox 内用 requiredAssetStroke 后缩放到 size。
            XCTAssertEqual(V4IconMetrics.requiredAssetStroke(size: size) * size / 24, 1.7, accuracy: 1e-9)
        }
        XCTAssertEqual(V4IconSize.sm.points, 20)
        XCTAssertEqual(V4IconSize.custom(40).points, 40)
    }

    func testIconPartShapeScalesGeometryNotStroke() throws {
        let parts = try XCTUnwrap(V4IconGeometryCache.shared.parts(for: "search"))
        let shape = V4IconPartShape(path: parts[0].path)
        let at24 = shape.path(in: CGRect(x: 0, y: 0, width: 24, height: 24)).boundingRect
        let at40 = shape.path(in: CGRect(x: 0, y: 0, width: 40, height: 40)).boundingRect
        XCTAssertEqual(at40.width, at24.width * 40 / 24, accuracy: 1e-6)
        XCTAssertEqual(at40.minX, at24.minX * 40 / 24, accuracy: 1e-6)
    }

    // MARK: SVG 路径解析

    func testSVGPathParsesArcsAsCircle() throws {
        // search 图标的圆：M4.5 11 A6.5 6.5 0 1 0 17.5 11 A6.5 6.5 0 1 0 4.5 11 Z → 圆心 (11,11) 半径 6.5。
        let path = try XCTUnwrap(V4SVGPath.parse("M4.5 11 A6.5 6.5 0 1 0 17.5 11 A6.5 6.5 0 1 0 4.5 11 Z"))
        let box = path.boundingBoxOfPath
        XCTAssertEqual(box.minX, 4.5, accuracy: 1e-6)
        XCTAssertEqual(box.maxX, 17.5, accuracy: 1e-6)
        XCTAssertEqual(box.minY, 4.5, accuracy: 1e-6)
        XCTAssertEqual(box.maxY, 17.5, accuracy: 1e-6)
    }

    func testSVGPathRelativeCommandsAndImplicitRepeats() throws {
        // 相对 l、h、v，隐式重复的 l，以及无分隔的数字（.5.5）。
        let path = try XCTUnwrap(V4SVGPath.parse("m2 2 l1 1 1 1h3v-4 L.5.5z"))
        let box = path.boundingBoxOfPath
        XCTAssertEqual(box.minX, 0.5, accuracy: 1e-9)
        XCTAssertEqual(box.maxX, 7, accuracy: 1e-9)
        XCTAssertEqual(box.minY, 0, accuracy: 1e-9)
        XCTAssertEqual(box.maxY, 4, accuracy: 1e-9)
        XCTAssertNil(V4SVGPath.parse("M1 2 X3 4"), "未知命令")
        XCTAssertNil(V4SVGPath.parse("L1"), "参数不足")
    }

    func testEveryIconPathParsesWithinViewBox() {
        XCTAssertGreaterThanOrEqual(V4IconPaths.all.count, 140)
        for (name, elements) in V4IconPaths.all {
            for element in elements {
                guard let path = V4SVGPath.parse(element.d) else {
                    XCTFail("\(name) 解析失败：\(element.d)")
                    continue
                }
                let box = path.boundingBoxOfPath
                XCTAssertTrue(box.minX >= -0.5 && box.minY >= -0.5 && box.maxX <= 24.5 && box.maxY <= 24.5, "\(name) 越界 \(box)")
            }
            XCTAssertNotNil(V4IconGeometryCache.shared.parts(for: name))
        }
        XCTAssertNil(V4IconGeometryCache.shared.parts(for: "no_such_icon"))
    }

    // MARK: 头像 / 角标

    func testAvatarInitialsAndColorIndex() {
        XCTAssertEqual(V4Avatar.initials("Ana López"), "AL")
        XCTAssertEqual(V4Avatar.initials("miguel"), "M")
        XCTAssertEqual(V4Avatar.initials("  "), "")
        XCTAssertEqual(V4Avatar.initials("张伟"), "张")
        XCTAssertEqual(V4Avatar.initials("Miguel (cliente frecuente)"), "MC")
        XCTAssertEqual(V4Avatar.initials("VIP · Ana"), "VA")
        XCTAssertEqual(V4Avatar.initials("(( ))"), "()")
        for name in ["Ana", "Grupo Ventas", "张伟", ""] {
            XCTAssertTrue((1 ... 7).contains(V4Avatar.colorIndex(for: name)))
            XCTAssertEqual(V4Avatar.colorIndex(for: name), V4Avatar.colorIndex(for: name), "稳定")
        }
        XCTAssertEqual(V4Avatar.gradient(8), V4Tokens.avatarGradients[0], "色号循环")
    }

    func testBadgeLabel() {
        XCTAssertEqual(V4Badge.label(for: 5), "5")
        XCTAssertEqual(V4Badge.label(for: 999), "999")
        XCTAssertEqual(V4Badge.label(for: 1000), "999+")
        XCTAssertEqual(V4Badge.label(for: -1), "0")
    }
}
