import XCTest
@testable import RedCodeFeatures

final class LocalizationTests: XCTestCase {
    override func tearDown() {
        RedCodeL10n.override = nil
        super.tearDown()
    }

    func testLegalTitlesAndRuntimeTextsFollowLanguage() {
        XCTAssertEqual(RedCodeL10n.string("legal_user_agreement_title", language: .spanish), "Acuerdo de usuario")
        XCTAssertEqual(RedCodeL10n.string("legal_privacy_policy_title", language: .spanish), "Política de privacidad")
        for language in AppLanguage.allCases {
            let keys = ["mine_about_storage_persist", "mine_about_storage_relay_only",
                        "mine_about_audit_plaintext", "mine_about_audit_e2ee", "mine_about_mode_unknown",
                        "mine_about_notice_persist_plaintext", "mine_about_notice_persist_e2ee",
                        "mine_about_notice_relay_plaintext", "mine_about_notice_relay_e2ee"]
            for key in keys {
                let value = RedCodeL10n.string(key, language: language)
                XCTAssertNotEqual(value, key, "\(language) 缺少 \(key)")
                XCTAssertFalse(value.isEmpty)
            }
        }
    }

    func testTranslationUnavailableToastExistsInAllLanguages() {
        for language in AppLanguage.allCases {
            let value = RedCodeL10n.string("chat_translation_service_unavailable", language: language)
            XCTAssertNotEqual(value, "chat_translation_service_unavailable", "\(language) 缺少翻译不可用提示")
            XCTAssertFalse(value.isEmpty)
        }
    }

    func testAppLanguageValuesAlignWithAndroid() {
        XCTAssertEqual(
            AppLanguage.allCases.map(\.languageTag),
            ["en", "zh-CN", "es", "ja", "de", "fr", "ru", "hi", "zh-TW"]
        )
        XCTAssertEqual(
            AppLanguage.allCases.map(\.nativeName),
            ["English", "简体中文", "Español", "日本語", "Deutsch", "Français", "Русский", "हिन्दी", "繁體中文"]
        )
        XCTAssertEqual(AppLanguage.default, .spanish)
        XCTAssertEqual(AppLanguage.fromPersisted("ja"), .japanese)
        XCTAssertEqual(AppLanguage.fromPersisted("xx"), .spanish)
        XCTAssertEqual(AppLanguage.fromPersisted(nil), .spanish)
        // 旧偏好保存过简体中文（此前被折算为西语）：FR-030 补充后恢复为简体中文。
        XCTAssertEqual(AppLanguage.fromPersisted("zh-CN"), .simplifiedChinese)
        XCTAssertEqual(AppLanguage.persistedSelection("zh-CN"), .simplifiedChinese)
        XCTAssertEqual(AppLanguage.persistedSelection("zh-TW"), .traditionalChinese)
        XCTAssertEqual(AppLanguage.persistedSelection("de"), .german)
        XCTAssertNil(AppLanguage.persistedSelection("xx"))
        XCTAssertNil(AppLanguage.persistedSelection(nil))
        XCTAssertEqual(AppLanguage.simplifiedChinese.lprojName, "zh-Hans")
        XCTAssertEqual(AppLanguage.traditionalChinese.lprojName, "zh-Hant")
    }

    func testSystemLanguagePreferenceAlignsProcessLanguage() throws {
        let suite = UserDefaults.testSuiteName("redcode.test.system-language.")
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { UserDefaults.removeTestSuite(suite) }
        // 中文系统上也要把进程语言对齐到应用语言（西班牙语），否则系统控件文案会是中文。
        RedCodeL10n.syncSystemLanguagePreference(language: .default, defaults: defaults)
        XCTAssertEqual(defaults.stringArray(forKey: "AppleLanguages"), ["es"])
        RedCodeL10n.syncSystemLanguagePreference(language: .german, defaults: defaults)
        XCTAssertEqual(defaults.stringArray(forKey: "AppleLanguages"), ["de"])
        // 跟随系统：移除覆盖。
        RedCodeL10n.syncSystemLanguagePreference(followsSystem: true, defaults: defaults)
        // UserDefaults 会回落到全局域，所以只检查本 suite 自己的域里已经没有覆盖值。
        XCTAssertNil(defaults.persistentDomain(forName: suite)?["AppleLanguages"])
    }

    func testSystemLanguageMatching() {
        XCTAssertEqual(AppLanguage.match(preferredLanguages: ["zh-Hans-CN", "en-US"]), .simplifiedChinese)
        XCTAssertEqual(AppLanguage.match(preferredLanguages: ["zh-Hant-TW", "en-US"]), .traditionalChinese)
        XCTAssertEqual(AppLanguage.match(preferredLanguages: ["pt-BR", "de-DE"]), .german)
        XCTAssertNil(AppLanguage.match(preferredLanguages: ["pt-BR"]))
    }

    func testLookupPerLanguage() {
        XCTAssertEqual(RedCodeL10n.string("cancel", language: .english), "Cancel")
        XCTAssertEqual(RedCodeL10n.string("cancel", language: .simplifiedChinese), "取消")
    }

    /// 全部语言在各张表各取 key：必须命中本语言资源，不回退 key 本身。
    func testSelectableLanguagesResolveAcrossTables() {
        let keys = ["cancel", "mine_load_failed", "chat_forward", "chat_translation_disclosure_body",
                    "group_enter_chat", "sticker_load_failed"]
        for language in AppLanguage.allCases {
            XCTAssertNotNil(RedCodeL10n.bundle(for: language), "\(language) 缺少 lproj")
            for key in keys {
                let value = RedCodeL10n.string(key, language: language)
                XCTAssertNotEqual(value, key, "\(language) 未命中 \(key)")
                XCTAssertFalse(value.isEmpty)
            }
            XCTAssertFalse(RedCodeL10n.string("chat_translation_disclosure_body", language: language).contains("DeepL"))
        }
        let english = RedCodeL10n.string("cancel", language: .english)
        for language in AppLanguage.allCases where ![.english, .simplifiedChinese, .traditionalChinese].contains(language) {
            XCTAssertNotEqual(RedCodeL10n.string("cancel", language: language), english, "\(language) 不应回退英文")
        }
        XCTAssertEqual(RedCodeL10n.string("cancel", language: .spanish), "Cancelar")
    }

    func testMissingKeyFallsBackToKey() {
        XCTAssertEqual(RedCodeL10n.string("no_such_key_xyz", language: .english), "no_such_key_xyz")
    }

    func testOverrideSwitchesRuntimeLanguage() {
        // 正常版（测试默认版本）入口可见：override 为可选语言时生效（含简体 / 繁體中文）。
        RedCodeL10n.override = .english
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .english)
        XCTAssertEqual(RedCodeL10n.string("cancel"), "Cancel")
        RedCodeL10n.override = .japanese
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .japanese)
        RedCodeL10n.override = .simplifiedChinese
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .simplifiedChinese)
        XCTAssertEqual(RedCodeL10n.string("cancel"), "取消")
        RedCodeL10n.override = .traditionalChinese
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .traditionalChinese)
        XCTAssertEqual(RedCodeL10n.string("account"), "帳號")
        RedCodeL10n.override = nil
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .spanish)
    }

    @MainActor
    func testStorePersistsAndRestoresSelection() {
        let suite = UserDefaults.testSuiteName("redcode.test.")
        let defaults = UserDefaults(suiteName: suite)!
        defer { UserDefaults.removeTestSuite(suite) }

        let store = AppLanguageStore(defaults: defaults, systemLanguages: { ["pt-BR"] })
        XCTAssertNil(store.selection)
        store.select(.german)
        XCTAssertEqual(defaults.string(forKey: AppLanguageStore.defaultsKey), "de")
        XCTAssertEqual(RedCodeL10n.override, .german)

        RedCodeL10n.override = nil
        let restored = AppLanguageStore(defaults: defaults, systemLanguages: { ["pt-BR"] })
        XCTAssertEqual(restored.selection, .german)
        // 正常版入口可见：保存的可选语言在重启后生效。
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .german)
        XCTAssertEqual(restored.effectiveLanguage, .german)
        XCTAssertEqual(defaults.stringArray(forKey: "AppleLanguages"), ["de"])

        // 手动选择「跟随系统」：持久化独立值；系统语言 pt-BR 不在 9 种之内，回落西语，进程语言同样对齐西语。
        restored.select(nil)
        XCTAssertEqual(defaults.string(forKey: AppLanguageStore.defaultsKey), AppLanguageStore.followSystemValue)
        XCTAssertTrue(restored.followsSystem)
        XCTAssertEqual(RedCodeL10n.override, .spanish)
        XCTAssertEqual(restored.effectiveLanguage, .spanish)
        XCTAssertEqual(defaults.stringArray(forKey: "AppleLanguages"), ["es"])
    }

    /// FR-030 补充：正常版 9 种语言（含简体 / 繁體中文），顺序与规格一致（「跟随系统」是列表首项，不在 selectable 内）。
    func testSelectableLanguagesIncludeBothChineseScripts() {
        XCTAssertEqual(
            AppLanguage.selectable.map(\.languageTag),
            ["en", "es", "de", "fr", "ja", "ru", "hi", "zh-CN", "zh-TW"]
        )
        XCTAssertEqual(Set(AppLanguage.selectable), Set(AppLanguage.allCases))
    }

    /// 语言选项一律显示该语言自己的写法：不论当前界面语言是什么，显示名都不变。
    func testLanguageOptionsUseNativeNamesRegardlessOfInterfaceLanguage() {
        let expected = ["English", "Español", "Deutsch", "Français", "日本語", "Русский", "हिन्दी", "简体中文", "繁體中文"]
        for interface in AppLanguage.allCases {
            RedCodeL10n.override = interface
            XCTAssertEqual(AppLanguage.selectable.map(\.nativeName), expected, "\(interface)")
        }
    }

    /// 系统 locale → 语言：zh-Hant / zh-TW / zh-HK / zh-MO → 繁體，其余 zh* → 简体；显式书写系统优先于地区。
    func testLocaleResolutionMapsChineseScripts() {
        for tag in ["zh-TW", "zh-HK", "zh-MO", "zh-Hant", "zh-Hant-HK", "zh_Hant_TW", "ZH-hant-cn", "zh-Hant-MO"] {
            XCTAssertEqual(AppLanguage.resolve(localeIdentifier: tag), .traditionalChinese, tag)
        }
        for tag in ["zh", "zh-CN", "zh-SG", "zh-Hans", "zh-Hans-CN", "zh_Hans_HK", "zh-MY"] {
            XCTAssertEqual(AppLanguage.resolve(localeIdentifier: tag), .simplifiedChinese, tag)
        }
        XCTAssertEqual(AppLanguage.resolve(localeIdentifier: "es-MX"), .spanish)
        XCTAssertEqual(AppLanguage.resolve(localeIdentifier: "en_GB"), .english)
        XCTAssertNil(AppLanguage.resolve(localeIdentifier: "pt-BR"))
        XCTAssertNil(AppLanguage.resolve(localeIdentifier: ""))
    }

    /// 旧偏好迁移：此前保存的 zh-CN 被折算为西语，现在恢复为简体中文；繁體中文可选并持久化为 zh-TW。
    @MainActor
    func testStoreRestoresLegacyChineseAndPersistsTraditional() {
        let suite = UserDefaults.testSuiteName("redcode.test.")
        let defaults = UserDefaults(suiteName: suite)!
        defer { UserDefaults.removeTestSuite(suite) }

        defaults.set("zh-CN", forKey: AppLanguageStore.defaultsKey)
        let migrated = AppLanguageStore(defaults: defaults, systemLanguages: { ["en-US"] })
        XCTAssertEqual(migrated.selection, .simplifiedChinese)
        XCTAssertEqual(migrated.effectiveLanguage, .simplifiedChinese)
        XCTAssertEqual(RedCodeL10n.override, .simplifiedChinese)
        XCTAssertEqual(defaults.stringArray(forKey: "AppleLanguages"), ["zh-Hans"])

        migrated.select(.traditionalChinese)
        XCTAssertEqual(migrated.selection, .traditionalChinese)
        XCTAssertEqual(defaults.string(forKey: AppLanguageStore.defaultsKey), "zh-TW")
        XCTAssertEqual(defaults.stringArray(forKey: "AppleLanguages"), ["zh-Hant"])

        RedCodeL10n.override = nil
        let restored = AppLanguageStore(defaults: defaults)
        XCTAssertEqual(restored.effectiveLanguage, .traditionalChinese)
        XCTAssertEqual(RedCodeL10n.string("account"), "帳號")
    }

    /// zh-Hant bundle 能取到繁體文案（不回退简体 / 英文），且关键术语为台湾用语。
    func testTraditionalChineseBundleResolvesTraditionalText() throws {
        let bundle = try XCTUnwrap(RedCodeL10n.bundle(for: .traditionalChinese))
        XCTAssertTrue(bundle.bundlePath.hasSuffix("zh-Hant.lproj"))
        let expected: [String: String] = [
            "account": "帳號",
            "v4_chat_menu_reply": "回覆",
            "chat_copy": "複製",
            "my_qr_code": "我的 QR 碼",
            "mine_document_updated_at": "更新於 %@",
        ]
        for (key, value) in expected {
            XCTAssertEqual(RedCodeL10n.string(key, language: .traditionalChinese), value, key)
        }
        for key in ["account", "group_no_announcement", "my_qr_code", "v4_language_footer"] {
            XCTAssertNotEqual(
                RedCodeL10n.string(key, language: .traditionalChinese),
                RedCodeL10n.string(key, language: .simplifiedChinese),
                "\(key) 应为繁體写法"
            )
        }
        XCTAssertEqual(RedCodeL10n.format("mine_document_updated_at", "2026", language: .traditionalChinese), "更新於 2026")
    }

    func testEveryKeyExistsInBothLanguages() throws {
        let en = try keys(of: .english)
        let zh = try keys(of: .simplifiedChinese)
        XCTAssertEqual(en, zh)
        XCTAssertEqual(try keys(of: .traditionalChinese), zh)
        XCTAssertFalse(en.isEmpty)
    }

    private func keys(of language: AppLanguage) throws -> Set<String> {
        let bundle = try XCTUnwrap(RedCodeL10n.bundle(for: language))
        let url = try XCTUnwrap(bundle.url(forResource: "Localizable", withExtension: "strings"))
        let dict = try XCTUnwrap(NSDictionary(contentsOf: url) as? [String: String])
        return Set(dict.keys)
    }
}

final class AppFeatureFlagsTests: XCTestCase {
    func testNormalEditionShowsLanguageSwitcherAndDefaultStaysSpanish() {
        XCTAssertTrue(AppFeatureFlags.normalEditionLanguageSwitcherVisible)
        XCTAssertTrue(AppFeatureFlags.languageSwitcherVisible)
        XCTAssertEqual(AppLanguage.default, .spanish)
        XCTAssertTrue(AppLanguage.selectable.contains(.simplifiedChinese))
        XCTAssertTrue(AppLanguage.selectable.contains(.traditionalChinese))
        XCTAssertEqual(AppLanguage.selectableOrDefault(nil), .spanish)
        XCTAssertEqual(AppLanguage.selectableOrDefault(.simplifiedChinese), .simplifiedChinese)
        XCTAssertEqual(AppLanguage.selectableOrDefault(.traditionalChinese), .traditionalChinese)
        XCTAssertEqual(AppLanguage.selectableOrDefault(.japanese), .japanese)
    }
}

/// 正常版「跟随系统」（011 FR-030 补充，2026-11-21）：从未手动选过语言时默认跟随系统；手动选择后以用户选择为准。
final class FollowSystemLanguageTests: XCTestCase {
    override func tearDown() {
        RedCodeL10n.override = nil
        super.tearDown()
    }

    @MainActor
    private func makeStore(stored: String?, system: [String]) -> (AppLanguageStore, UserDefaults) {
        let suite = UserDefaults.testSuiteName("redcode.test.")
        let defaults = UserDefaults(suiteName: suite)!
        addTeardownBlock { UserDefaults.removeTestSuite(suite) }
        if let stored { defaults.set(stored, forKey: AppLanguageStore.defaultsKey) }
        RedCodeL10n.override = nil
        return (AppLanguageStore(defaults: defaults, systemLanguages: { system }), defaults)
    }

    /// 未选过语言 × 系统语言：按 9 种语言匹配（简繁规则、es-* → 西语），不支持的回落西语。
    @MainActor
    func testNeverSelectedFollowsSystemLanguage() {
        XCTAssertTrue(AppFeatureFlags.languageSwitcherVisible)
        let cases: [(system: [String], expected: AppLanguage)] = [
            (["zh-Hans-CN"], .simplifiedChinese),
            (["zh-Hans"], .simplifiedChinese),
            (["zh-TW"], .traditionalChinese),
            (["zh-HK"], .traditionalChinese),
            (["zh-Hant-TW"], .traditionalChinese),
            (["es-MX"], .spanish),
            (["es-419"], .spanish),
            (["en-US"], .english),
            (["ja"], .japanese),
            (["ja-JP"], .japanese),
            (["pt-BR"], .spanish),
            (["pt-BR", "de-DE"], .german),
            ([], .spanish),
        ]
        for item in cases {
            let (store, defaults) = makeStore(stored: nil, system: item.system)
            let label = item.system.joined(separator: ",")
            XCTAssertNil(store.selection, label)
            XCTAssertTrue(store.followsSystem, label)
            XCTAssertEqual(store.effectiveLanguage, item.expected, label)
            XCTAssertEqual(RedCodeL10n.effectiveLanguage, item.expected, label)
            XCTAssertEqual(defaults.stringArray(forKey: "AppleLanguages"), [item.expected.lprojName], label)
            // 未选过时不写入偏好：以后系统语言变了仍然跟随。
            XCTAssertNil(defaults.string(forKey: AppLanguageStore.defaultsKey), label)
        }
    }

    /// 持久化的「跟随系统」或非法值都按跟随系统处理。
    @MainActor
    func testStoredSystemOrInvalidValueFollowsSystem() {
        for stored in [AppLanguageStore.followSystemValue, "xx", ""] {
            let (store, _) = makeStore(stored: stored, system: ["fr-FR"])
            XCTAssertTrue(store.followsSystem, stored)
            XCTAssertEqual(store.effectiveLanguage, .french, stored)
            XCTAssertEqual(RedCodeL10n.effectiveLanguage, .french, stored)
        }
    }

    /// 手动选择后不再跟随系统：系统语言变化不影响；重启后仍为手动选择；再选「跟随系统」又恢复跟随。
    @MainActor
    func testManualSelectionStopsFollowingSystemAndRoundTrips() {
        var system = ["zh-TW"]
        let suite = UserDefaults.testSuiteName("redcode.test.")
        let defaults = UserDefaults(suiteName: suite)!
        defer { UserDefaults.removeTestSuite(suite) }
        RedCodeL10n.override = nil
        let store = AppLanguageStore(defaults: defaults, systemLanguages: { system })
        XCTAssertEqual(store.effectiveLanguage, .traditionalChinese)

        store.select(.japanese)
        XCTAssertFalse(store.followsSystem)
        XCTAssertEqual(defaults.string(forKey: AppLanguageStore.defaultsKey), "ja")
        system = ["en-US"]
        XCTAssertEqual(store.effectiveLanguage, .japanese)
        RedCodeL10n.override = nil
        let restarted = AppLanguageStore(defaults: defaults, systemLanguages: { system })
        XCTAssertEqual(restarted.selection, .japanese)
        XCTAssertEqual(restarted.effectiveLanguage, .japanese)
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .japanese)
        XCTAssertNotEqual(RedCodeL10n.string("cancel"), "Cancelar")

        restarted.select(nil)
        XCTAssertEqual(defaults.string(forKey: AppLanguageStore.defaultsKey), "system")
        XCTAssertEqual(restarted.effectiveLanguage, .english)
        RedCodeL10n.override = nil
        let again = AppLanguageStore(defaults: defaults, systemLanguages: { ["es-AR"] })
        XCTAssertTrue(again.followsSystem)
        XCTAssertEqual(again.effectiveLanguage, .spanish)
        XCTAssertEqual(RedCodeL10n.string("cancel"), "Cancelar")
    }

    /// 正常版：旧中文偏好恢复为简体中文（不跟随系统）；切换到日语后生效并持久化。
    @MainActor
    func testLegacyChinesePreferenceIsAManualSelection() {
        let (store, defaults) = makeStore(stored: "zh-CN", system: ["en-US"])
        XCTAssertEqual(store.effectiveLanguage, .simplifiedChinese)
        XCTAssertEqual(RedCodeL10n.effectiveLanguage, .simplifiedChinese)
        store.select(.japanese)
        XCTAssertEqual(defaults.stringArray(forKey: "AppleLanguages"), ["ja"])
    }

    /// 真实系统首选语言读取全局域，不受 app 域 `AppleLanguages` 覆盖影响（宿主机上至少能读到一种语言）。
    func testSystemPreferredLanguagesIsNotEmpty() {
        XCTAssertFalse(AppLanguage.systemPreferredLanguages().isEmpty)
        XCTAssertEqual(AppLanguage.followingSystem(preferredLanguages: ["pt-PT"]), .spanish)
        XCTAssertEqual(AppLanguage.followingSystem(preferredLanguages: ["zh-MO"]), .traditionalChinese)
    }
}
