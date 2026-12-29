import Foundation

/// 界面语言，取值与 Android `core/model/AppLanguage.kt` 一一对应（`languageTag` 即持久化值）。
/// v4（011 FR-030，2026-11-21）起正常版开放全部 9 种语言（含简体中文与繁體中文）并提供「跟随系统」：
/// 从未手动选择时默认跟随系统，系统语言不在 9 种之内时回落 `default`（西班牙语）；
/// 西语固定版不显示语言入口、恒为西语（见 `AppFeatureFlags`）。
public enum AppLanguage: String, CaseIterable, Identifiable, Equatable, Sendable {
    case english = "en"
    case simplifiedChinese = "zh-CN"
    case spanish = "es"
    case japanese = "ja"
    case german = "de"
    case french = "fr"
    case russian = "ru"
    case hindi = "hi"
    case traditionalChinese = "zh-TW"

    public static let `default`: AppLanguage = .spanish

    /// 语言选择页 / 登录页语言入口的选项与顺序（FR-030）：全部 9 种语言（「跟随系统」另作为列表首项，不在此列）。
    public static let selectable: [AppLanguage] = [
        .english, .spanish, .german, .french, .japanese, .russian, .hindi, .simplifiedChinese, .traditionalChinese,
    ]

    /// 正常版的生效语言：已选择的语言原样生效；未选择（nil）回到默认语言（西语）。
    public static func selectableOrDefault(_ language: AppLanguage?) -> AppLanguage {
        guard let language, selectable.contains(language) else { return .default }
        return language
    }

    public var id: String { rawValue }

    /// 与 Android 对齐的语言标签（用于持久化与跨端协议）。
    public var languageTag: String { rawValue }

    /// 该语言自己的写法；语言列表一律显示它，不随当前界面语言翻译。
    public var nativeName: String {
        switch self {
        case .english: "English"
        case .simplifiedChinese: "简体中文"
        case .spanish: "Español"
        case .japanese: "日本語"
        case .german: "Deutsch"
        case .french: "Français"
        case .russian: "Русский"
        case .hindi: "हिन्दी"
        case .traditionalChinese: "繁體中文"
        }
    }

    /// 是否为中文界面（简体或繁體）。
    public var isChinese: Bool { self == .simplifiedChinese || self == .traditionalChinese }

    /// iOS `.lproj` 目录名（Apple 体系按书写系统区分：zh-Hans / zh-Hant）。
    public var lprojName: String {
        switch self {
        case .simplifiedChinese: "zh-Hans"
        case .traditionalChinese: "zh-Hant"
        default: rawValue
        }
    }

    public var locale: Locale { Locale(identifier: rawValue) }

    /// 读取持久化值：已知语言原样恢复（含旧版保存的 `zh-CN`），未知值或缺失回落默认语言。
    public static func fromPersisted(_ value: String?) -> AppLanguage {
        persistedSelection(value) ?? .default
    }

    /// 持久化的“用户显式选择”：nil 表示未选择或选了「跟随系统」（由 `AppLanguageStore` 按系统语言解析）。
    /// 旧版本保存过的 `zh-CN`（当时被折算为西语）现在恢复为简体中文。
    public static func persistedSelection(_ value: String?) -> AppLanguage? {
        guard let value else { return nil }
        return allCases.first(where: { $0.languageTag == value })
    }

    /// 把单个系统 locale 标识（`de-DE`、`zh_Hant_TW`、`zh-HK` 等）解析为支持的语言；无匹配返回 nil。
    ///
    /// 中文按书写系统区分：显式 `Hant` → 繁體、显式 `Hans` → 简体；未写书写系统时地区为 TW/HK/MO → 繁體，
    /// 其余 `zh*` → 简体。纯函数，不读取系统设置。
    public static func resolve(localeIdentifier: String) -> AppLanguage? {
        let parts = localeIdentifier.lowercased()
            .split(whereSeparator: { $0 == "-" || $0 == "_" })
            .map(String.init)
        guard let primary = parts.first else { return nil }
        switch primary {
        case "en": return .english
        case "zh":
            let subtags = parts.dropFirst()
            if subtags.contains("hant") { return .traditionalChinese }
            if subtags.contains("hans") { return .simplifiedChinese }
            return subtags.contains(where: { ["tw", "hk", "mo"].contains($0) }) ? .traditionalChinese : .simplifiedChinese
        case "es": return .spanish
        case "ja": return .japanese
        case "de": return .german
        case "fr": return .french
        case "ru": return .russian
        case "hi": return .hindi
        default: return nil
        }
    }

    /// 把系统首选语言列表（如 `["de-DE", "en-US"]`）映射到支持的语言；取第一个能识别的，无匹配返回 nil。
    public static func match(preferredLanguages: [String]) -> AppLanguage? {
        preferredLanguages.lazy.compactMap(resolve(localeIdentifier:)).first
    }

    /// 「跟随系统」的结果：系统首选语言里第一个能识别的；都不在 9 种之内（如 `pt-BR`）时回落默认语言（西语）。
    public static func followingSystem(preferredLanguages: [String]) -> AppLanguage {
        match(preferredLanguages: preferredLanguages) ?? .default
    }

    /// 设备真实的系统首选语言。
    ///
    /// 不能用 `Locale.preferredLanguages`：应用会把 app 域的 `AppleLanguages` 覆盖成界面语言
    /// （`RedCodeL10n.syncSystemLanguagePreference`），它读到的是覆盖后的值。这里直接读全局域
    /// （`kCFPreferencesAnyApplication`），读不到时才退回 `Locale.preferredLanguages`。
    public static func systemPreferredLanguages() -> [String] {
        let global = CFPreferencesCopyValue(
            "AppleLanguages" as CFString,
            kCFPreferencesAnyApplication,
            kCFPreferencesCurrentUser,
            kCFPreferencesAnyHost
        ) as? [String]
        if let global, !global.isEmpty { return global }
        return Locale.preferredLanguages
    }
}
