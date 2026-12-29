// 由 ui-v4/scripts/gen-tokens.mjs 生成，勿手改。
// 来源：ui-v4/shared/tokens.css、ui-v4/shared/accents.js。
// 重新生成：node ui-v4/scripts/gen-tokens.mjs（校验：加 --check）。

import CoreGraphics
import SwiftUI

/// UI v4 设计令牌；颜色为 sRGB，尺寸为 CSS px 对应的 pt。
public enum V4Tokens {
    public enum FontSize {
        /// --fs-xs
        public static let xs: CGFloat = 12
        /// --fs-sm
        public static let sm: CGFloat = 13
        /// --fs-md
        public static let md: CGFloat = 15
        /// --fs-lg
        public static let lg: CGFloat = 17
        /// --fs-xl
        public static let xl: CGFloat = 20
        /// --fs-xxl
        public static let xxl: CGFloat = 24
    }

    public enum Radius {
        /// --r-sm
        public static let sm: CGFloat = 8
        /// --r-md
        public static let md: CGFloat = 12
        /// --r-lg
        public static let lg: CGFloat = 18
        /// --r-bubble
        public static let bubble: CGFloat = 18
        /// --r-full
        public static let full: CGFloat = 999
    }

    public enum Motion {
        /// --dur（秒）
        public static let duration: Double = 0.18
        /// --ease：cubic-bezier(x1, y1, x2, y2)
        public static let easing: [Double] = [0.2, 0.8, 0.2, 1]
    }

    public enum Icon {
        public static let xs: CGFloat = 16
        public static let sm: CGFloat = 20
        public static let md: CGFloat = 24
        /// 线宽固定为屏幕尺寸，不随图标缩放
        public static let strokeWidth: CGFloat = 1.7
    }

    public enum Badge {
        public static let size: CGFloat = 22
        public static let paddingHorizontal: CGFloat = 7
    }

    /// 聊天壁纸：渐变色取 ThemeTokens.wallpaperA/B/C，纹样色取 wallpaperPattern。
    public enum Wallpaper {
        public static let angleDegrees: Double = 135
        public static let stops: [CGFloat] = [0, 0.45, 1]
        public static let patternTile: CGFloat = 120
        public static let patternDots: [PatternDot] = [
            PatternDot(x: 0.12, y: 0.18, radius: 2, fadeRadius: 3),
            PatternDot(x: 0.62, y: 0.42, radius: 2.5, fadeRadius: 3.5),
            PatternDot(x: 0.38, y: 0.78, radius: 2, fadeRadius: 3),
            PatternDot(x: 0.86, y: 0.88, radius: 3, fadeRadius: 4),
        ]
    }

    /// --font（CSS 字体回退顺序，仅作参考；原生端字体以各端主题为准）
    public static let fontFamilyFallbacks: [String] = [
        "-apple-system",
        "BlinkMacSystemFont",
        "SF Pro Text",
        "Segoe UI",
        "Roboto",
        "PingFang SC",
        "Hiragino Sans GB",
        "Microsoft YaHei",
        "Helvetica Neue",
        "Arial",
        "sans-serif",
    ]

    /// --av-1 … --av-7
    public static let avatarGradients: [Gradient] = [
        Gradient(angleDegrees: 180, colors: [rgb(0xFF885E), rgb(0xFF516A)], stops: [0, 1]),
        Gradient(angleDegrees: 180, colors: [rgb(0xFFCD6A), rgb(0xFFA85C)], stops: [0, 1]),
        Gradient(angleDegrees: 180, colors: [rgb(0x82B1FF), rgb(0x665FFF)], stops: [0, 1]),
        Gradient(angleDegrees: 180, colors: [rgb(0xA0DE7E), rgb(0x54CB68)], stops: [0, 1]),
        Gradient(angleDegrees: 180, colors: [rgb(0x53EDD6), rgb(0x28C9B7)], stops: [0, 1]),
        Gradient(angleDegrees: 180, colors: [rgb(0x72D5FD), rgb(0x2A9EF1)], stops: [0, 1]),
        Gradient(angleDegrees: 180, colors: [rgb(0xE0A2F3), rgb(0xD669ED)], stops: [0, 1]),
    ]

    public struct Shadow: Sendable, Equatable {
        public let offsetX: CGFloat
        public let offsetY: CGFloat
        public let blur: CGFloat
        public let spread: CGFloat
        public let color: Color
    }

    /// CSS linear-gradient：angleDegrees 与 CSS 相同（180 = 自上而下），stops 为 0–1。
    public struct Gradient: Sendable, Equatable {
        public let angleDegrees: Double
        public let colors: [Color]
        public let stops: [CGFloat]
    }

    public struct PatternDot: Sendable, Equatable {
        public let x: CGFloat
        public let y: CGFloat
        public let radius: CGFloat
        public let fadeRadius: CGFloat
    }

    public struct ThemeTokens: Sendable, Equatable {
        /// --bg
        public let bg: Color
        /// --bg-secondary
        public let bgSecondary: Color
        /// --bg-elevated
        public let bgElevated: Color
        /// --bg-hover
        public let bgHover: Color
        /// --separator
        public let separator: Color
        /// --text
        public let text: Color
        /// --text-secondary
        public let textSecondary: Color
        /// --text-tertiary
        public let textTertiary: Color
        /// --icon
        public let icon: Color
        /// --bubble-in
        public let bubbleIn: Color
        /// --bubble-in-meta
        public let bubbleInMeta: Color
        /// --bubble-shadow
        public let bubbleShadow: Shadow
        /// --wallpaper-a
        public let wallpaperA: Color
        /// --wallpaper-b
        public let wallpaperB: Color
        /// --wallpaper-c
        public let wallpaperC: Color
        /// --wallpaper-pattern
        public let wallpaperPattern: Color
        /// --badge-muted
        public let badgeMuted: Color
        /// --danger
        public let danger: Color
        /// --online
        public let online: Color
        /// --success
        public let success: Color
        /// --shadow-pop
        public let shadowPop: Shadow
        /// --overlay
        public let overlay: Color
        /// --system-pill
        public let systemPill: Color
        /// 群成员名字色 --name-1 … --name-7
        public let nameColors: [Color]
    }

    public struct AccentColors: Sendable, Equatable {
        /// --accent
        public let accent: Color
        /// --accent-strong
        public let accentStrong: Color
        /// --accent-soft
        public let accentSoft: Color
        /// --accent-text
        public let accentText: Color
        /// --bubble-out
        public let bubbleOut: Color
        /// --bubble-out-meta
        public let bubbleOutMeta: Color
        /// --link
        public let link: Color
        /// --bg-active
        public let bgActive: Color
    }

    public struct Accent: Sendable, Equatable, Identifiable {
        public let id: String
        public let name: String
        public let light: AccentColors
        public let dark: AccentColors
    }

    public static let light = ThemeTokens(
        bg: rgb(0xFFFFFF),
        bgSecondary: rgb(0xF4F4F5),
        bgElevated: rgb(0xFFFFFF),
        bgHover: rgb(0xF4F4F5),
        separator: rgb(0xE7E7E9),
        text: rgb(0x000000),
        textSecondary: rgb(0x707579),
        textTertiary: rgb(0x8B959E),
        icon: rgb(0x707579),
        bubbleIn: rgb(0xFFFFFF),
        bubbleInMeta: rgb(0x8B959E),
        bubbleShadow: Shadow(offsetX: 0, offsetY: 1, blur: 2, spread: 0, color: rgb(0x10232F, opacity: 0.15)),
        wallpaperA: rgb(0xC5E1B2),
        wallpaperB: rgb(0xE0D9A7),
        wallpaperC: rgb(0x9ECBB7),
        wallpaperPattern: rgb(0x204828, opacity: 0.09),
        badgeMuted: rgb(0x939DA6),
        danger: rgb(0xE53935),
        online: rgb(0x2FC46B),
        success: rgb(0x1E9A52),
        shadowPop: Shadow(offsetX: 0, offsetY: 6, blur: 24, spread: 0, color: rgb(0x000000, opacity: 0.16)),
        overlay: rgb(0x000000, opacity: 0.35),
        systemPill: rgb(0x4C634F, opacity: 0.42),
        nameColors: [rgb(0xE5524B), rgb(0xE58A1F), rgb(0x6C5CE7), rgb(0x3BA64F), rgb(0x1FA69A), rgb(0x2A8EE0), rgb(0xC04FD6)]
    )

    public static let dark = ThemeTokens(
        bg: rgb(0x212121),
        bgSecondary: rgb(0x181818),
        bgElevated: rgb(0x2B2B2B),
        bgHover: rgb(0x2C2C2C),
        separator: rgb(0x0F0F0F),
        text: rgb(0xFFFFFF),
        textSecondary: rgb(0xAAAAAA),
        textTertiary: rgb(0x6D6D6D),
        icon: rgb(0xAAAAAA),
        bubbleIn: rgb(0x212121),
        bubbleInMeta: rgb(0x8A8A8A),
        bubbleShadow: Shadow(offsetX: 0, offsetY: 1, blur: 2, spread: 0, color: rgb(0x000000, opacity: 0.35)),
        wallpaperA: rgb(0x1F3A2B),
        wallpaperB: rgb(0x2D3A1F),
        wallpaperC: rgb(0x173436),
        wallpaperPattern: rgb(0xFFFFFF, opacity: 0.04),
        badgeMuted: rgb(0x5F5F5F),
        danger: rgb(0xFF595A),
        online: rgb(0x2FC46B),
        success: rgb(0x4ADE80),
        shadowPop: Shadow(offsetX: 0, offsetY: 8, blur: 28, spread: 0, color: rgb(0x000000, opacity: 0.55)),
        overlay: rgb(0x000000, opacity: 0.55),
        systemPill: rgb(0x000000, opacity: 0.42),
        nameColors: [rgb(0xFF8A80), rgb(0xFFB74D), rgb(0xB39DDB), rgb(0x8BD38F), rgb(0x64DCCF), rgb(0x7CC4FF), rgb(0xE3A0F0)]
    )

    public static let accents: [Accent] = [
        Accent(
            id: "telegram",
            name: "天空蓝",
            light: AccentColors(
                accent: rgb(0x3390EC),
                accentStrong: rgb(0x2481CC),
                accentSoft: rgb(0x3390EC, opacity: 0.12),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0xE3FDD5),
                bubbleOutMeta: rgb(0x459944),
                link: rgb(0x3390EC),
                bgActive: rgb(0x3390EC, opacity: 0.12)
            ),
            dark: AccentColors(
                accent: rgb(0x5AA7F2),
                accentStrong: rgb(0x3D8FE0),
                accentSoft: rgb(0x5AA7F2, opacity: 0.18),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0x2B5278),
                bubbleOutMeta: rgb(0xFFFFFF, opacity: 0.6),
                link: rgb(0x7DBCF7),
                bgActive: rgb(0x5AA7F2, opacity: 0.18)
            )
        ),
        Accent(
            id: "chatly",
            name: "湖水青",
            light: AccentColors(
                accent: rgb(0x14B8A6),
                accentStrong: rgb(0x0D9488),
                accentSoft: rgb(0x14B8A6, opacity: 0.13),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0xD9F7F1),
                bubbleOutMeta: rgb(0x0E9586),
                link: rgb(0x0D9488),
                bgActive: rgb(0x14B8A6, opacity: 0.13)
            ),
            dark: AccentColors(
                accent: rgb(0x2DD4BF),
                accentStrong: rgb(0x14B8A6),
                accentSoft: rgb(0x2DD4BF, opacity: 0.16),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0x0F766E),
                bubbleOutMeta: rgb(0xFFFFFF, opacity: 0.62),
                link: rgb(0x5EEAD4),
                bgActive: rgb(0x2DD4BF, opacity: 0.16)
            )
        ),
        Accent(
            id: "violet",
            name: "紫罗兰",
            light: AccentColors(
                accent: rgb(0x8B5CF6),
                accentStrong: rgb(0x7C3AED),
                accentSoft: rgb(0x8B5CF6, opacity: 0.12),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0xEFE7FF),
                bubbleOutMeta: rgb(0x7C4DDB),
                link: rgb(0x7C3AED),
                bgActive: rgb(0x8B5CF6, opacity: 0.12)
            ),
            dark: AccentColors(
                accent: rgb(0xA78BFA),
                accentStrong: rgb(0x8B5CF6),
                accentSoft: rgb(0xA78BFA, opacity: 0.18),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0x6D4BD1),
                bubbleOutMeta: rgb(0xFFFFFF, opacity: 0.62),
                link: rgb(0xC4B5FD),
                bgActive: rgb(0xA78BFA, opacity: 0.18)
            )
        ),
        Accent(
            id: "pink",
            name: "樱粉",
            light: AccentColors(
                accent: rgb(0xEC4899),
                accentStrong: rgb(0xDB2777),
                accentSoft: rgb(0xEC4899, opacity: 0.12),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0xFFE3F0),
                bubbleOutMeta: rgb(0xD0367F),
                link: rgb(0xDB2777),
                bgActive: rgb(0xEC4899, opacity: 0.12)
            ),
            dark: AccentColors(
                accent: rgb(0xF472B6),
                accentStrong: rgb(0xEC4899),
                accentSoft: rgb(0xF472B6, opacity: 0.18),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0xA3346F),
                bubbleOutMeta: rgb(0xFFFFFF, opacity: 0.62),
                link: rgb(0xF9A8D4),
                bgActive: rgb(0xF472B6, opacity: 0.18)
            )
        ),
        Accent(
            id: "orange",
            name: "暖橙",
            light: AccentColors(
                accent: rgb(0xF2700C),
                accentStrong: rgb(0xDC5F05),
                accentSoft: rgb(0xF2700C, opacity: 0.12),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0xFFEBD9),
                bubbleOutMeta: rgb(0xCB650E),
                link: rgb(0xDC5F05),
                bgActive: rgb(0xF2700C, opacity: 0.12)
            ),
            dark: AccentColors(
                accent: rgb(0xFB923C),
                accentStrong: rgb(0xF97316),
                accentSoft: rgb(0xFB923C, opacity: 0.18),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0x9A4A14),
                bubbleOutMeta: rgb(0xFFFFFF, opacity: 0.62),
                link: rgb(0xFDBA74),
                bgActive: rgb(0xFB923C, opacity: 0.18)
            )
        ),
        Accent(
            id: "green",
            name: "翠绿",
            light: AccentColors(
                accent: rgb(0x16A34A),
                accentStrong: rgb(0x15803D),
                accentSoft: rgb(0x16A34A, opacity: 0.12),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0xE0F7D8),
                bubbleOutMeta: rgb(0x3A9538),
                link: rgb(0x15803D),
                bgActive: rgb(0x16A34A, opacity: 0.12)
            ),
            dark: AccentColors(
                accent: rgb(0x4ADE80),
                accentStrong: rgb(0x22C55E),
                accentSoft: rgb(0x4ADE80, opacity: 0.18),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0x1F6B3A),
                bubbleOutMeta: rgb(0xFFFFFF, opacity: 0.62),
                link: rgb(0x86EFAC),
                bgActive: rgb(0x4ADE80, opacity: 0.18)
            )
        ),
        Accent(
            id: "indigo",
            name: "靛蓝",
            light: AccentColors(
                accent: rgb(0x4F46E5),
                accentStrong: rgb(0x4338CA),
                accentSoft: rgb(0x4F46E5, opacity: 0.12),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0xE5E6FF),
                bubbleOutMeta: rgb(0x5A55D6),
                link: rgb(0x4338CA),
                bgActive: rgb(0x4F46E5, opacity: 0.12)
            ),
            dark: AccentColors(
                accent: rgb(0x818CF8),
                accentStrong: rgb(0x6366F1),
                accentSoft: rgb(0x818CF8, opacity: 0.18),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0x4A46B8),
                bubbleOutMeta: rgb(0xFFFFFF, opacity: 0.62),
                link: rgb(0xA5B4FC),
                bgActive: rgb(0x818CF8, opacity: 0.18)
            )
        ),
        Accent(
            id: "rose",
            name: "胭红",
            light: AccentColors(
                accent: rgb(0xE11D48),
                accentStrong: rgb(0xBE123C),
                accentSoft: rgb(0xE11D48, opacity: 0.12),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0xFFE3E8),
                bubbleOutMeta: rgb(0xC43A55),
                link: rgb(0xBE123C),
                bgActive: rgb(0xE11D48, opacity: 0.12)
            ),
            dark: AccentColors(
                accent: rgb(0xFB7185),
                accentStrong: rgb(0xF43F5E),
                accentSoft: rgb(0xFB7185, opacity: 0.18),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0x9B2340),
                bubbleOutMeta: rgb(0xFFFFFF, opacity: 0.62),
                link: rgb(0xFDA4AF),
                bgActive: rgb(0xFB7185, opacity: 0.18)
            )
        ),
        Accent(
            id: "graphite",
            name: "石墨",
            light: AccentColors(
                accent: rgb(0x4B5563),
                accentStrong: rgb(0x374151),
                accentSoft: rgb(0x4B5563, opacity: 0.12),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0xE9EBEF),
                bubbleOutMeta: rgb(0x6B7280),
                link: rgb(0x374151),
                bgActive: rgb(0x4B5563, opacity: 0.12)
            ),
            dark: AccentColors(
                accent: rgb(0x9CA3AF),
                accentStrong: rgb(0x6B7280),
                accentSoft: rgb(0x9CA3AF, opacity: 0.18),
                accentText: rgb(0xFFFFFF),
                bubbleOut: rgb(0x4B5563),
                bubbleOutMeta: rgb(0xFFFFFF, opacity: 0.62),
                link: rgb(0xD1D5DB),
                bgActive: rgb(0x9CA3AF, opacity: 0.18)
            )
        ),
    ]

    public static func accent(_ id: String) -> Accent {
        accents.first { $0.id == id } ?? accents[0]
    }

    /// 0xRRGGBB → sRGB Color（iOS 13+ 可用的构造器）。
    private static func rgb(_ value: UInt32, opacity: Double = 1) -> Color {
        Color(
            .sRGB,
            red: Double((value >> 16) & 0xFF) / 255,
            green: Double((value >> 8) & 0xFF) / 255,
            blue: Double(value & 0xFF) / 255,
            opacity: opacity
        )
    }
}
