import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures

/// 011 FR-030：西语固定版（`RC_EDITION=es` → Info.plist `RCEdition`）。
final class AppEditionTests: XCTestCase {
    override func tearDown() {
        AppEdition.debugOverride(nil)
        RedCodeL10n.override = nil
        super.tearDown()
    }

    func testParseDefaultsToNormal() {
        XCTAssertEqual(AppEdition.parse("es"), .spanishFixed)
        XCTAssertEqual(AppEdition.parse(" ES "), .spanishFixed)
        XCTAssertEqual(AppEdition.parse("normal"), .normal)
        XCTAssertEqual(AppEdition.parse(nil), .normal)
        XCTAssertEqual(AppEdition.parse(""), .normal)
        XCTAssertEqual(AppEdition.parse("$(RC_EDITION)"), .normal)
        XCTAssertEqual(AppEdition.parse("zh"), .normal, "移动端没有中文特供版")
        XCTAssertEqual(AppEdition(infoDictionary: ["RCEdition": "es"]), .spanishFixed)
        XCTAssertEqual(AppEdition(infoDictionary: [:]), .normal)
    }

    /// 语言列表按版本：正常版 9 种（含简体 / 繁體中文），西语固定版无入口、无选项。
    func testSelectableLanguagesPerEdition() {
        XCTAssertEqual(AppFeatureFlags.selectableLanguages(for: .normal).count, 9)
        XCTAssertEqual(AppFeatureFlags.selectableLanguages(for: .normal), AppLanguage.selectable)
        XCTAssertTrue(AppFeatureFlags.selectableLanguages(for: .normal).contains(.traditionalChinese))
        XCTAssertTrue(AppFeatureFlags.selectableLanguages(for: .spanishFixed).isEmpty)
        AppEdition.debugOverride(.spanishFixed)
        XCTAssertTrue(AppFeatureFlags.selectableLanguages().isEmpty)
    }

    /// 西语固定版：旧的中文偏好同样不生效，恒为西语。
    @MainActor
    func testSpanishFixedEditionIgnoresChinesePreference() {
        AppEdition.debugOverride(.spanishFixed)
        let suite = UserDefaults.testSuiteName("redcode.test.")
        let defaults = UserDefaults(suiteName: suite)!
        defer { UserDefaults.removeTestSuite(suite) }
        for tag in ["zh-CN", "zh-TW"] {
            defaults.set(tag, forKey: AppLanguageStore.defaultsKey)
            let store = AppLanguageStore(defaults: defaults, systemLanguages: { ["zh-TW"] })
            XCTAssertEqual(store.effectiveLanguage, .spanish, tag)
            XCTAssertEqual(RedCodeL10n.effectiveLanguage, .spanish, tag)
            XCTAssertEqual(defaults.stringArray(forKey: "AppleLanguages"), ["es"], tag)
        }
    }

    func testSpanishFixedEditionHidesLanguageEntry() {
        XCTAssertFalse(AppFeatureFlags.languageSwitcherVisible(for: .spanishFixed))
        AppEdition.debugOverride(.spanishFixed)
        XCTAssertFalse(AppFeatureFlags.languageSwitcherVisible)
    }

    /// v4 起正常版显示语言入口。
    func testNormalEditionShowsLanguageEntry() {
        XCTAssertTrue(AppFeatureFlags.normalEditionLanguageSwitcherVisible)
        XCTAssertTrue(AppFeatureFlags.languageSwitcherVisible(for: .normal))
        AppEdition.debugOverride(.normal)
        XCTAssertTrue(AppFeatureFlags.languageSwitcherVisible)
    }

    /// 正常版：保存的可选语言生效，切换请求生效。
    @MainActor
    func testNormalEditionAppliesSavedAndSelectedLanguage() {
        AppEdition.debugOverride(.normal)
        let suite = UserDefaults.testSuiteName("redcode.test.")
        let defaults = UserDefaults(suiteName: suite)!
        defer { UserDefaults.removeTestSuite(suite) }
        defaults.set(AppLanguage.english.languageTag, forKey: AppLanguageStore.defaultsKey)

        let store = AppLanguageStore(defaults: defaults, systemLanguages: { ["zh-TW"] })
        XCTAssertEqual(store.effectiveLanguage, .english)
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .english)
        store.select(.japanese)
        XCTAssertEqual(store.effectiveLanguage, .japanese)
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .japanese)
    }

    /// 未显式传入规则时按移动端版本实时求值：正常版回落西语、西语固定版固定西语（与此前行为一致）。
    @MainActor
    func testDefaultPolicyFollowsMobileEdition() {
        XCTAssertEqual(AppLanguagePolicy(edition: .normal), .standard)
        XCTAssertEqual(AppLanguagePolicy(edition: .spanishFixed), .spanishFixed)
        let suite = UserDefaults.testSuiteName("redcode.test.")
        let defaults = UserDefaults(suiteName: suite)!
        defer { UserDefaults.removeTestSuite(suite) }
        AppEdition.debugOverride(.normal)
        let store = AppLanguageStore(defaults: defaults, systemLanguages: { ["pt-BR"] })
        XCTAssertEqual(store.policy, .standard)
        XCTAssertEqual(store.effectiveLanguage, .spanish)
        AppEdition.debugOverride(.spanishFixed)
        XCTAssertEqual(store.policy, .spanishFixed)
    }

    /// 显式回落语言（桌面中文特供版）：仅影响不支持的系统语言，已选语言照常生效。
    @MainActor
    func testExplicitFallbackPolicy() {
        AppEdition.debugOverride(.normal)
        let suite = UserDefaults.testSuiteName("redcode.test.")
        let defaults = UserDefaults(suiteName: suite)!
        defer { UserDefaults.removeTestSuite(suite) }
        let policy = AppLanguagePolicy(fallback: .simplifiedChinese)
        let store = AppLanguageStore(defaults: defaults, systemLanguages: { ["pt-BR"] }, policy: policy)
        XCTAssertEqual(store.effectiveLanguage, .simplifiedChinese)
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .simplifiedChinese)
        store.select(.french)
        XCTAssertEqual(store.effectiveLanguage, .french)
        XCTAssertEqual(policy.resolve(selection: nil, preferredLanguages: ["ja-JP"]), .japanese)
    }

    /// 西语固定版：已保存的偏好与显式切换都不能让界面离开西语（系统语言由 `match` 路径之外的 guard 屏蔽）。
    @MainActor
    func testSpanishFixedEditionForcesSpanishIgnoringSavedPreference() {
        AppEdition.debugOverride(.spanishFixed)
        let suite = UserDefaults.testSuiteName("redcode.test.")
        let defaults = UserDefaults(suiteName: suite)!
        defer { UserDefaults.removeTestSuite(suite) }
        defaults.set(AppLanguage.english.languageTag, forKey: AppLanguageStore.defaultsKey)

        let store = AppLanguageStore(defaults: defaults, systemLanguages: { ["zh-TW"] })
        XCTAssertEqual(store.selection, .english)
        XCTAssertEqual(store.effectiveLanguage, .spanish)
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .spanish)

        store.select(.german)
        XCTAssertEqual(store.effectiveLanguage, .spanish)
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .spanish)
        // 进程语言同样固定西语。
        XCTAssertEqual(defaults.stringArray(forKey: "AppleLanguages"), ["es"])
    }
}
