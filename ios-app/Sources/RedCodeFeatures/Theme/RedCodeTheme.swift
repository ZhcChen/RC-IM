import SwiftUI

// 数值逐项对应 Android `ui/theme/RedCodeTheme.kt`（dp -> pt，sp -> pt）。
// 修改任一数值前先改 Android 与 ui-v3 设计源，保持双端一致。

/// ARGB 颜色令牌：既能被 XCTest 逐项断言，也能转成 SwiftUI `Color`。
public struct RedCodeColorToken: Sendable, Equatable {
    /// 与 Android `Color(0xAARRGGBB)` 同一编码。
    public let argb: UInt32

    public init(argb: UInt32) { self.argb = argb }

    /// 解析 `#RRGGBB`、`#AARRGGBB`（`#` 可省略）；非法输入返回 nil。
    public init?(hex: String) {
        var text = hex.trimmingCharacters(in: .whitespacesAndNewlines)
        if text.hasPrefix("#") { text.removeFirst() }
        guard text.count == 6 || text.count == 8, let value = UInt32(text, radix: 16) else { return nil }
        self.argb = text.count == 6 ? (0xFF00_0000 | value) : value
    }

    public var alpha: Double { Double((argb >> 24) & 0xFF) / 255 }
    public var red: Double { Double((argb >> 16) & 0xFF) / 255 }
    public var green: Double { Double((argb >> 8) & 0xFF) / 255 }
    public var blue: Double { Double(argb & 0xFF) / 255 }

    public var color: Color { Color(.sRGB, red: red, green: green, blue: blue, opacity: alpha) }

    public func opacity(_ factor: Double) -> Color { color.opacity(factor) }
}

public extension Color {
    /// `Color(hex: 0xFF00C2B3)`，与 Android `Color(0xFF00C2B3)` 写法一致（0xAARRGGBB）。
    init(hex argb: UInt32) { self = RedCodeColorToken(argb: argb).color }
}

/// 颜色令牌，名称与 Android 同名常量一一对应（去掉 `RedCode` 前缀）。
public enum RedCodeColors {
    /// 品牌主色 #00C2B3；其上白字对比度约 2.2:1，是对原稿的有意遵循。
    public static let primary = RedCodeColorToken(argb: 0xFF00_C2B3)
    /// 纯文字动作（链接、文字按钮）深青 #00554E。
    public static let primaryStrong = RedCodeColorToken(argb: 0xFF00_554E)
    /// 数量角标 / 状态红点底色：与 Android `RedCodeBadge` 一致，统一品牌青 + 白字。
    public static let badge = RedCodeColorToken(argb: 0xFF00_C2B3)
    public static let onBadge = RedCodeColorToken(argb: 0xFFFF_FFFF)
    public static let primaryStrongLighter = RedCodeColorToken(argb: 0xFF2A_9482)
    public static let primarySoft = RedCodeColorToken(argb: 0xFFE5_F9F7)
    public static let background = RedCodeColorToken(argb: 0xFFF3_F3F5)
    public static let surface = RedCodeColorToken(argb: 0xFFFF_FFFF)
    public static let surfaceSoft = RedCodeColorToken(argb: 0xFFF2_F5F5)
    public static let surfaceMuted = RedCodeColorToken(argb: 0xFFE5_ECEB)
    public static let fieldSurface = RedCodeColorToken(argb: 0xFFE9_EAED)
    public static let fieldSurfaceFocused = RedCodeColorToken(argb: 0xFFE2_E7EF)
    public static let searchSurface = fieldSurface
    public static let textPrimary = RedCodeColorToken(argb: 0xFF01_1627)
    public static let textSecondary = RedCodeColorToken(argb: 0xFF70_7991)
    public static let textFaint = RedCodeColorToken(argb: 0xFF9B_9BB0)
    /// 分割线 #0D162339（alpha 0x0D）。
    public static let divider = RedCodeColorToken(argb: 0x0D16_2339)
    public static let danger = RedCodeColorToken(argb: 0xFFF6_695E)
    public static let errorContainer = RedCodeColorToken(argb: 0xFFFF_E8E6)
    public static let onErrorContainer = RedCodeColorToken(argb: 0xFF8E_201A)

    public static let v3AuthAction = primary
    public static let v3AuthField = RedCodeColorToken(argb: 0xFFF2_F5F5)
    public static let v3AuthFieldFocused = RedCodeColorToken(argb: 0xFFE5_F3EF)
    public static let v3NavigationSelected = primary
    public static let v3OutgoingBubble = primary
    /// 己方气泡内引用块底，白字对比度约 5.3:1。
    public static let v3OutgoingQuote = RedCodeColorToken(argb: 0xFF00_796F)
    public static let v3SearchSurface = RedCodeColorToken(argb: 0xFFF2_F2F3)
    public static let v3SearchContent = RedCodeColorToken(argb: 0xFF58_6675)
    public static let v3ComposerAction = primary
    public static let v3ComposerSelected = RedCodeColorToken(argb: 0xFFE2_F1ED)
    public static let v3ComposerField = RedCodeColorToken(argb: 0xFFF2_F5F5)
    public static let v3ComposerFieldFocused = RedCodeColorToken(argb: 0xFFE5_F3EF)
    public static let v3ComposerPlaceholder = RedCodeColorToken(argb: 0xFF58_6675)
    public static let v3ChatCanvas = RedCodeColorToken(argb: 0xFFF8_FCFD)

    // `RedCodeV3List` 与组件内联色（Android RedCodeV3ListComponents / StatePanels / Toast）。
    /// 危险色（白底文字 / 白字红底均 >= 4.5:1）。注意与 `danger`（#F6695E）是两个令牌。
    public static let v3Danger = RedCodeColorToken(argb: 0xFFD9_3A30)
    /// 圆形勾选未选中灰。
    public static let v3CheckIdle = RedCodeColorToken(argb: 0xFFC9_CDD3)
    /// 状态面板图标圆底。
    public static let statePanelIconBackground = RedCodeColorToken(argb: 0xFFE6_E9EE)
    /// Toast 背景 #EB171E1E。
    public static let toastBackground = RedCodeColorToken(argb: 0xEB17_1E1E)
    /// 在线状态点（Android RedCodeAppBar presenceDot）。
    public static let presence = RedCodeColorToken(argb: 0xFF22_C55E)
}

/// 圆角：Android `redCodeShapes()`（extraSmall/small/medium/large/extraLarge）及组件内常量。
public enum RedCodeRadius {
    public static let extraSmall: CGFloat = 8
    public static let small: CGFloat = 14
    public static let medium: CGFloat = 18
    public static let large: CGFloat = 22
    public static let extraLarge: CGFloat = 22
    /// `RedCodeV3List.CardShape`。
    public static let card: CGFloat = 16
    /// `RedCodePrimaryButton` 圆角。
    public static let primaryButton: CGFloat = 24
    /// Toast 圆角。
    public static let toast: CGFloat = 8
}

/// 间距，常规与窄屏（宽度 < 360pt）两套，对应 Android `RedCodeSpacing`。
public struct RedCodeSpacing: Sendable, Equatable {
    public var xxs: CGFloat = 4
    public var xs: CGFloat = 8
    public var sm: CGFloat = 12
    public var md: CGFloat = 16
    public var lg: CGFloat = 20
    public var xl: CGFloat = 24

    public static let regular = RedCodeSpacing()
    public static let narrow = RedCodeSpacing(sm: 10, md: 14, lg: 18, xl: 20)
}

/// 尺寸，对应 Android `RedCodeSizing`（窄屏覆盖项照抄）。
public struct RedCodeSizing: Sendable, Equatable {
    public var authHorizontalPadding: CGFloat = 32
    public var authLoginHeroHeight: CGFloat = 286
    public var authRegisterHeroHeight: CGFloat = 224
    public var authHeroBottomGap: CGFloat = 30
    public var authBrandIcon: CGFloat = 32
    public var authFieldVerticalPadding: CGFloat = 16
    public var authFieldMinHeight: CGFloat = 56
    public var composerHeight: CGFloat = 40
    public var toolbarSearchHeight: CGFloat = 48
    public var fieldHeight: CGFloat = 48
    public var iconTouchTarget: CGFloat = 48
    public var composerTouchTarget: CGFloat = 48
    public var navigationIcon: CGFloat = 26
    public var conversationHeight: CGFloat = 76
    public var conversationAvatar: CGFloat = 48
    public var conversationPadding: CGFloat = 12
    public var navigationHeight: CGFloat = 70
    public var composerVerticalPadding: CGFloat = 6
    public var toolbarIcon: CGFloat = 28
    public var composerIcon: CGFloat = 22
    public var navigationSurfaceWidth: CGFloat = 46
    public var navigationSurfaceHeight: CGFloat = 40

    public static let regular = RedCodeSizing()
    public static let narrow = RedCodeSizing(
        authHorizontalPadding: 24,
        authLoginHeroHeight: 248,
        authRegisterHeroHeight: 208,
        authHeroBottomGap: 24,
        authBrandIcon: 28,
        authFieldVerticalPadding: 8,
        authFieldMinHeight: 48,
        navigationIcon: 23,
        conversationHeight: 64,
        conversationAvatar: 40,
        conversationPadding: 8,
        navigationHeight: 60,
        composerVerticalPadding: 4,
        toolbarIcon: 24,
        composerIcon: 20,
        navigationSurfaceWidth: 40,
        navigationSurfaceHeight: 36
    )
}

/// 动效时长（毫秒），对应 Android `RedCodeMotion`。
public struct RedCodeMotion: Sendable, Equatable {
    public var feedbackMillis: Int = 140
    public var pageMillis: Int = 220
    public var messageMillis: Int = 280

    public static let standard = RedCodeMotion()

    public var feedback: Double { Double(feedbackMillis) / 1000 }
    public var page: Double { Double(pageMillis) / 1000 }
    public var message: Double { Double(messageMillis) / 1000 }
}

/// 窄屏判定：Android `screenWidthDp in 1 until 360`。
public enum RedCodeLayoutClass {
    public static let narrowWidthThreshold: CGFloat = 360
    public static func isNarrow(width: CGFloat) -> Bool { width > 0 && width < narrowWidthThreshold }
}

/// 一次解析好的主题度量，经 Environment 下发。
public struct RedCodeMetrics: Sendable, Equatable {
    public var narrow: Bool
    public var spacing: RedCodeSpacing
    public var sizing: RedCodeSizing
    public var motion: RedCodeMotion

    public static let regular = RedCodeMetrics(narrow: false, spacing: .regular, sizing: .regular, motion: .standard)
    public static let narrow = RedCodeMetrics(narrow: true, spacing: .narrow, sizing: .narrow, motion: .standard)

    public static func resolve(width: CGFloat) -> RedCodeMetrics {
        RedCodeLayoutClass.isNarrow(width: width) ? .narrow : .regular
    }
}

private struct RedCodeMetricsKey: EnvironmentKey {
    static let defaultValue = RedCodeMetrics.regular
}

public extension EnvironmentValues {
    var redCodeMetrics: RedCodeMetrics {
        get { self[RedCodeMetricsKey.self] }
        set { self[RedCodeMetricsKey.self] = newValue }
    }
}

public extension View {
    /// 按容器宽度解析窄屏度量并注入环境；放在页面根部使用。
    func redCodeTheme() -> some View {
        modifier(RedCodeThemeModifier())
    }
}

private struct RedCodeThemeModifier: ViewModifier {
    @State private var metrics = RedCodeMetrics.regular

    func body(content: Content) -> some View {
        content
            .environment(\.redCodeMetrics, metrics)
            .background(
                GeometryReader { proxy in
                    Color.clear
                        .onAppear { metrics = .resolve(width: proxy.size.width) }
                        .onChange(of: proxy.size.width) { metrics = .resolve(width: $0) }
                }
            )
    }
}
