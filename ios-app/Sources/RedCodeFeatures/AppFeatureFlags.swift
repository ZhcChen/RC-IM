import Foundation
import RedCodeCore

/// 产品层面的功能开关。
///
/// `languageSwitcherVisible` 决定登录页与设置页的“语言”入口是否显示；为 `false` 时界面语言固定为默认语言（西班牙语）。
///
/// 是否可见由编译版本（`AppEdition`，Build Setting `RC_EDITION` → Info.plist `RCEdition`）决定：
/// - 西语固定版（`es`）：恒不可见，语言恒为西语；
/// - 正常版（`normal`）：取 `normalEditionLanguageSwitcherVisible`（v4 起为 `true`：可选 `AppLanguage.selectable`
///   全部 9 种（含简体中文与繁體中文），列表首项另有「跟随系统」，从未手动选择时默认跟随系统、系统语言不支持时西语；
///   改回 `false` 即隐藏正常版入口，西语固定版不受影响）。
public enum AppFeatureFlags {
    /// 正常版是否提供语言切换入口（v4 起恢复）。
    public static let normalEditionLanguageSwitcherVisible = true

    /// 当前编译版本下是否显示语言切换入口。
    public static var languageSwitcherVisible: Bool {
        languageSwitcherVisible(for: AppEdition.current)
    }

    public static func languageSwitcherVisible(for edition: AppEdition) -> Bool {
        guard !edition.forcesSpanish else { return false }
        return normalEditionLanguageSwitcherVisible
    }

    /// 该编译版本语言入口里的选项：入口隐藏（西语固定版）时为空，否则为 `AppLanguage.selectable`。
    public static func selectableLanguages(for edition: AppEdition = AppEdition.current) -> [AppLanguage] {
        languageSwitcherVisible(for: edition) ? AppLanguage.selectable : []
    }
}

/// 界面语言解析规则（编译版本差异只落在这里）：
/// - `forcesSpanish`：恒为西语，忽略系统语言与已保存偏好（移动端与桌面端的西语固定版）；
/// - `fallback`：「跟随系统」且系统首选语言都不在 9 种之内时的回落语言（正常版西语；桌面中文特供版简体中文）。
///
/// 移动端 `AppLanguageStore` 不传规则时按 `current`（`AppEdition.current` 实时求值）解析，行为与此前一致；
/// 桌面端组合根按自己的编译版本显式传入。
public struct AppLanguagePolicy: Equatable, Sendable {
    public let forcesSpanish: Bool
    public let fallback: AppLanguage

    public init(forcesSpanish: Bool = false, fallback: AppLanguage = .default) {
        self.forcesSpanish = forcesSpanish
        self.fallback = fallback
    }

    /// 正常版：已选语言生效，跟随系统时不支持的系统语言回落西语。
    public static let standard = AppLanguagePolicy()
    /// 西语固定版。
    public static let spanishFixed = AppLanguagePolicy(forcesSpanish: true)

    /// 移动端编译版本对应的规则：语言入口隐藏即固定西语。
    public init(edition: AppEdition) {
        self.init(forcesSpanish: !AppFeatureFlags.languageSwitcherVisible(for: edition))
    }

    /// 当前移动端编译版本（含测试覆盖）的规则。
    public static var current: AppLanguagePolicy {
        AppLanguagePolicy(edition: AppEdition.current)
    }

    /// 「跟随系统」的结果：系统首选语言里第一个能识别的，否则 `fallback`。
    public func systemLanguage(preferredLanguages: [String]) -> AppLanguage {
        AppLanguage.match(preferredLanguages: preferredLanguages) ?? fallback
    }

    /// 生效语言：固定西语优先；否则已选语言（nil 为跟随系统）。
    public func resolve(selection: AppLanguage?, preferredLanguages: [String]) -> AppLanguage {
        if forcesSpanish { return .spanish }
        guard let selection else { return systemLanguage(preferredLanguages: preferredLanguages) }
        return AppLanguage.selectableOrDefault(selection)
    }
}
