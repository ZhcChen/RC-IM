import SwiftUI

// v4 主题：颜色、字体、圆角、间距、动效全部取自生成的 `V4Tokens`（ui-v4/shared/tokens.css）。
// 原型组件里少量未进令牌的固定色（深色分组底、分段/搜索框底等）集中在 `V4Surfaces`，注明出处。

/// 主题模式：跟随系统或手动浅/深色。持久化值即 rawValue。
public enum V4ThemeMode: String, CaseIterable, Identifiable, Sendable {
    case system
    case light
    case dark

    public var id: String { rawValue }

    /// 系统当前配色 + 用户选择 → 是否深色。
    public func isDark(systemScheme: ColorScheme) -> Bool {
        switch self {
        case .system: systemScheme == .dark
        case .light: false
        case .dark: true
        }
    }

    public var titleKey: String { "v4_theme_mode_\(rawValue)" }
}

/// 字号缩放 4 档。基准为原型聊天字号 15（`ChatlyPrefs.fontSize` 默认值，滑杆 12–22），
/// 4 档对应聊天字号 13 / 15 / 17 / 19，界面其余文字按同一比例缩放。
public enum V4FontScale: String, CaseIterable, Identifiable, Sendable {
    case small
    case standard
    case large
    case extraLarge

    public var id: String { rawValue }

    /// 聊天正文字号（pt）。
    public var chatFontSize: CGFloat {
        switch self {
        case .small: 13
        case .standard: 15
        case .large: 17
        case .extraLarge: 19
        }
    }

    /// 相对标准档的缩放系数（标准档 = 1）。
    public var factor: CGFloat { chatFontSize / V4FontScale.standard.chatFontSize }

    public var titleKey: String {
        switch self {
        case .small: "v4_font_scale_small"
        case .standard: "v4_font_scale_standard"
        case .large: "v4_font_scale_large"
        case .extraLarge: "v4_font_scale_extra_large"
        }
    }

    /// 按缩放系数取整到 0.5pt，避免字形半像素抖动。
    public func scaled(_ size: CGFloat) -> CGFloat {
        (size * factor * 2).rounded() / 2
    }
}

/// 原型组件里写死、未进令牌的表面色（来源 `ui-v4/mobile/app.css`、`kit.css`）。
public struct V4Surfaces: Sendable, Equatable {
    /// 分组页背景（`.topbar.grouped` / 设置页）：浅色 = --bg-secondary，深色 #000。
    public let grouped: Color
    /// 分组卡片（`.section`）：浅色 = --bg，深色 #1c1c1e。
    public let section: Color
    /// 分段控件槽与搜索框底（`.kseg` / `.search`）：浅色 = --bg-secondary，深色 #2c2c2e。
    public let field: Color
    /// 分段控件选中块（`.kseg button.on`）：浅色 = --bg，深色 #3a3a3c。
    public let segmentThumb: Color
    /// 顶栏实底按钮填充（`.gbtn.glass`）：--text 6%（深色 10%）。
    public let barButtonFill: Color
    /// 毛玻璃底色（`.glass`）：--bg 80%（深色 #2a2a2a 78%）。
    public let glassFill: Color
    /// 毛玻璃描边（1px）。
    public let glassBorder: Color
    /// 毛玻璃顶部内高光（inset 0 1px 0）。
    public let glassHighlight: Color
    /// 毛玻璃投影（0 10px 30px）。
    public let glassShadow: Color
    /// 开关圆点投影。
    public let knobShadow: Color

    static func make(isDark: Bool, tokens: V4Tokens.ThemeTokens) -> V4Surfaces {
        if isDark {
            return V4Surfaces(
                grouped: .black,
                section: Color(.sRGB, red: 0x1C / 255, green: 0x1C / 255, blue: 0x1E / 255, opacity: 1),
                field: Color(.sRGB, red: 0x2C / 255, green: 0x2C / 255, blue: 0x2E / 255, opacity: 1),
                segmentThumb: Color(.sRGB, red: 0x3A / 255, green: 0x3A / 255, blue: 0x3C / 255, opacity: 1),
                barButtonFill: Color.white.opacity(0.10),
                glassFill: Color(.sRGB, red: 0x2A / 255, green: 0x2A / 255, blue: 0x2A / 255, opacity: 0.78),
                glassBorder: Color.white.opacity(0.10),
                glassHighlight: Color.white.opacity(0.08),
                glassShadow: Color.black.opacity(0.5),
                knobShadow: Color.black.opacity(0.2)
            )
        }
        return V4Surfaces(
            grouped: tokens.bgSecondary,
            section: tokens.bg,
            field: tokens.bgSecondary,
            segmentThumb: tokens.bg,
            barButtonFill: Color.black.opacity(0.06),
            glassFill: tokens.bg.opacity(0.8),
            glassBorder: Color.white.opacity(0.55),
            glassHighlight: Color.white.opacity(0.7),
            glassShadow: Color.black.opacity(0.12),
            knobShadow: Color.black.opacity(0.2)
        )
    }
}

/// 间距（原型常用值，pt）。
public enum V4Spacing {
    public static let xxs: CGFloat = 4
    public static let xs: CGFloat = 8
    public static let sm: CGFloat = 12
    public static let md: CGFloat = 16
    public static let lg: CGFloat = 20
    public static let xl: CGFloat = 24
    /// 顶栏高度 / 左右内边距（`.topbar`）。
    public static let topBarHeight: CGFloat = 56
    public static let topBarPadding: CGFloat = 12
    /// 分组卡片左右外边距（`.section`）。
    public static let sectionInset: CGFloat = 16
}

/// 动效：`--dur` + `--ease`，以及滑块的回弹曲线（`seg-slider.css`）。
public enum V4Motion {
    /// --ease + --dur（0.18s）。
    public static var standard: Animation {
        let c = V4Tokens.Motion.easing
        return .timingCurve(c[0], c[1], c[2], c[3], duration: V4Tokens.Motion.duration)
    }

    /// 同 --ease，自定义时长。
    public static func eased(_ duration: Double) -> Animation {
        let c = V4Tokens.Motion.easing
        return .timingCurve(c[0], c[1], c[2], c[3], duration: duration)
    }

    /// 分段/标签滑块：cubic-bezier(0.34, 1.32, 0.64, 1) 340ms（带回弹）。
    public static var slider: Animation { .timingCurve(0.34, 1.32, 0.64, 1, duration: 0.34) }
    /// 底栏选中底色放大：cubic-bezier(0.34, 1.4, 0.64, 1) 260ms。
    public static var pop: Animation { .timingCurve(0.34, 1.4, 0.64, 1, duration: 0.26) }
    /// 底部菜单进场：cubic-bezier(0.2, 0.9, 0.3, 1) 260ms。
    public static var sheetIn: Animation { .timingCurve(0.2, 0.9, 0.3, 1, duration: 0.26) }
    /// 底部菜单退场：cubic-bezier(0.4, 0, 0.6, 1) 260ms。
    public static var sheetOut: Animation { .timingCurve(0.4, 0, 0.6, 1, duration: 0.26) }
}

/// v4 主题：浅/深色 + 主色 + 字号档。通过 `\.v4Theme` 注入。
public struct V4Theme: Sendable, Equatable {
    public let isDark: Bool
    public let accentID: String
    public let fontScale: V4FontScale
    /// 浅/深色语义色（--bg、--text …）。
    public let colors: V4Tokens.ThemeTokens
    /// 当前主色在当前明暗下的派生色（--accent、--accent-soft、--bubble-out …）。
    public let accent: V4Tokens.AccentColors
    public let surfaces: V4Surfaces

    public static let defaultAccentID = "telegram"

    public init(isDark: Bool = false, accentID: String = V4Theme.defaultAccentID, fontScale: V4FontScale = .standard) {
        let resolved = V4Tokens.accent(accentID)
        let tokens = isDark ? V4Tokens.dark : V4Tokens.light
        self.isDark = isDark
        self.accentID = resolved.id
        self.fontScale = fontScale
        self.colors = tokens
        self.accent = isDark ? resolved.dark : resolved.light
        self.surfaces = V4Surfaces.make(isDark: isDark, tokens: tokens)
    }

    public static let light = V4Theme(isDark: false)
    public static let dark = V4Theme(isDark: true)

    public var colorScheme: ColorScheme { isDark ? .dark : .light }

    /// 字号（令牌 pt）按当前档缩放后的系统字体（原型字体栈首选 -apple-system）。
    public func font(_ size: CGFloat, weight: Font.Weight = .regular) -> Font {
        .system(size: fontScale.scaled(size), weight: weight)
    }

    public func font(_ size: V4TextSize, weight: Font.Weight = .regular) -> Font {
        font(size.points, weight: weight)
    }

    /// 聊天正文字体。
    public var chatFont: Font { .system(size: fontScale.chatFontSize) }

    /// 群成员名字色 / 头像色序号（1...7）取色。
    public func nameColor(_ index: Int) -> Color {
        let names = colors.nameColors
        return names[(max(index, 1) - 1) % names.count]
    }
}

/// 令牌字号档（--fs-*）。
public enum V4TextSize: Sendable {
    case xs, sm, md, lg, xl, xxl

    public var points: CGFloat {
        switch self {
        case .xs: V4Tokens.FontSize.xs
        case .sm: V4Tokens.FontSize.sm
        case .md: V4Tokens.FontSize.md
        case .lg: V4Tokens.FontSize.lg
        case .xl: V4Tokens.FontSize.xl
        case .xxl: V4Tokens.FontSize.xxl
        }
    }
}

private struct V4ThemeKey: EnvironmentKey {
    static let defaultValue = V4Theme.light
}

public extension EnvironmentValues {
    var v4Theme: V4Theme {
        get { self[V4ThemeKey.self] }
        set { self[V4ThemeKey.self] = newValue }
    }
}

public extension View {
    /// 注入固定主题（预览、快照、局部强制明暗）。同时设置 `colorScheme`，让材质与系统控件一致。
    func v4Theme(_ theme: V4Theme) -> some View {
        environment(\.v4Theme, theme)
            .environment(\.colorScheme, theme.colorScheme)
    }

    /// 由外观偏好驱动主题：跟随系统时读取系统配色，手动时强制明暗。放在 v4 界面根部。
    func v4Themed(_ store: V4AppearanceStore) -> some View {
        modifier(V4ThemedModifier(store: store))
    }
}

private struct V4ThemedModifier: ViewModifier {
    @ObservedObject var store: V4AppearanceStore
    @Environment(\.colorScheme) private var systemScheme

    func body(content: Content) -> some View {
        let theme = store.theme(systemScheme: systemScheme)
        content
            .environment(\.v4Theme, theme)
            .environment(\.colorScheme, theme.colorScheme)
    }
}
