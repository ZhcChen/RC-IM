import Combine
import Foundation
import SwiftUI

/// v4 外观偏好（只存本机，FR-029）：主题模式、主色、字号档。
/// 与其它本机偏好一样存 `UserDefaults`，键名带 `redcode.v4.appearance.` 前缀；非法或未知值回落默认。
@MainActor
public final class V4AppearanceStore: ObservableObject {
    public enum Key {
        public static let themeMode = "redcode.v4.appearance.theme_mode"
        public static let accent = "redcode.v4.appearance.accent"
        public static let fontScale = "redcode.v4.appearance.font_scale"
    }

    /// 没有保存过偏好时的主题模式：跟随系统。spec 未规定默认主题，原型默认浅色只是演示；
    /// T027～T031 移植期间因仍有只有浅色配色的 v3 页面而暂定浅色，011 T031 收尾（2026-11-20）全部页面换成 v4 浅 / 深色后改为 `.system`。
    /// 用户手动选过的模式（浅色、深色、跟随系统）照常生效。
    public nonisolated static let defaultThemeMode: V4ThemeMode = .system

    @Published public private(set) var themeMode: V4ThemeMode
    @Published public private(set) var accentID: String
    @Published public private(set) var fontScale: V4FontScale

    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        themeMode = defaults.string(forKey: Key.themeMode).flatMap(V4ThemeMode.init(rawValue:)) ?? Self.defaultThemeMode
        accentID = Self.validAccentID(defaults.string(forKey: Key.accent))
        fontScale = defaults.string(forKey: Key.fontScale).flatMap(V4FontScale.init(rawValue:)) ?? .standard
    }

    public func selectThemeMode(_ mode: V4ThemeMode) {
        themeMode = mode
        defaults.set(mode.rawValue, forKey: Key.themeMode)
    }

    /// 未知主色 id 回落默认（天空蓝）。
    public func selectAccent(_ id: String) {
        let valid = Self.validAccentID(id)
        accentID = valid
        defaults.set(valid, forKey: Key.accent)
    }

    public func selectFontScale(_ scale: V4FontScale) {
        fontScale = scale
        defaults.set(scale.rawValue, forKey: Key.fontScale)
    }

    public func theme(systemScheme: ColorScheme) -> V4Theme {
        V4Theme(isDark: themeMode.isDark(systemScheme: systemScheme), accentID: accentID, fontScale: fontScale)
    }

    nonisolated static func validAccentID(_ id: String?) -> String {
        guard let id, V4Tokens.accents.contains(where: { $0.id == id }) else { return V4Theme.defaultAccentID }
        return id
    }
}

/// 主色显示名：令牌里的中文名只作设计参考，界面一律走本地化（中文只在 zh-Hans）。
public enum V4AccentName {
    public static func key(for accentID: String) -> String { "v4_accent_\(accentID)" }

    public static func localized(_ accentID: String, language: AppLanguage? = nil) -> String {
        RedCodeL10n.string(key(for: V4AppearanceStore.validAccentID(accentID)), language: language)
    }
}
