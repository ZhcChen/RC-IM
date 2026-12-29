import CoreGraphics

// v4 全面使用系统字体（`V4Theme.font`），不再随包第三方字体；这里只保留与 Android 对齐的字号 / 行高 / 字重表。

/// 文本样式：字号 / 行高 / 字重，对应 Android `RedCodeTypography`（常规）与 `RedCodeCompactTypography`（窄屏）。
public struct RedCodeTextStyle: Sendable, Equatable {
    public let size: CGFloat
    public let lineHeight: CGFloat
    public let weight: Int

    public init(size: CGFloat, lineHeight: CGFloat, weight: Int = 400) {
        self.size = size
        self.lineHeight = lineHeight
        self.weight = weight
    }

    /// 额外行距：目标行高减去字体自然行高（近似 1.2 倍字号）。
    public var lineSpacing: CGFloat { max(0, lineHeight - size * 1.2) }
}

/// 字重常量，与 Compose `FontWeight` 数值一致。
public enum RedCodeWeight {
    public static let regular = 400
    public static let medium = 500
    public static let semiBold = 600
    public static let bold = 700
}

public enum RedCodeTypography {
    public enum Role: Sendable, CaseIterable {
        case headlineLarge, headlineMedium, headlineSmall
        case titleLarge, titleMedium, titleSmall
        case bodyLarge, bodyMedium, bodySmall
        case labelLarge, labelMedium, labelSmall
    }

    public static func style(_ role: Role, narrow: Bool = false) -> RedCodeTextStyle {
        narrow ? compact(role) : regular(role)
    }

    static func regular(_ role: Role) -> RedCodeTextStyle {
        switch role {
        case .headlineLarge: return .init(size: 28, lineHeight: 36, weight: RedCodeWeight.bold)
        case .headlineMedium: return .init(size: 22, lineHeight: 30, weight: RedCodeWeight.bold)
        case .headlineSmall: return .init(size: 18, lineHeight: 26, weight: RedCodeWeight.semiBold)
        case .titleLarge: return .init(size: 18, lineHeight: 26, weight: RedCodeWeight.semiBold)
        case .titleMedium: return .init(size: 16, lineHeight: 24, weight: RedCodeWeight.semiBold)
        case .titleSmall: return .init(size: 14, lineHeight: 20, weight: RedCodeWeight.semiBold)
        case .bodyLarge: return .init(size: 16, lineHeight: 24)
        case .bodyMedium: return .init(size: 14, lineHeight: 22)
        case .bodySmall: return .init(size: 12, lineHeight: 18)
        case .labelLarge: return .init(size: 16, lineHeight: 22, weight: RedCodeWeight.semiBold)
        case .labelMedium: return .init(size: 14, lineHeight: 20, weight: RedCodeWeight.medium)
        case .labelSmall: return .init(size: 12, lineHeight: 18, weight: RedCodeWeight.medium)
        }
    }

    static func compact(_ role: Role) -> RedCodeTextStyle {
        let base = regular(role)
        switch role {
        case .headlineLarge: return .init(size: 24, lineHeight: 32, weight: base.weight)
        case .headlineMedium: return .init(size: 19, lineHeight: 26, weight: base.weight)
        case .headlineSmall: return .init(size: 16, lineHeight: 22, weight: base.weight)
        case .titleLarge: return .init(size: 16, lineHeight: 22, weight: base.weight)
        case .titleMedium: return .init(size: 14, lineHeight: 20, weight: base.weight)
        case .titleSmall: return .init(size: 13, lineHeight: 18, weight: base.weight)
        case .bodyLarge: return .init(size: 14, lineHeight: 20, weight: base.weight)
        case .bodyMedium: return .init(size: 13, lineHeight: 20, weight: base.weight)
        case .labelLarge: return .init(size: 14, lineHeight: 20, weight: base.weight)
        case .labelMedium: return .init(size: 13, lineHeight: 18, weight: base.weight)
        case .labelSmall: return .init(size: 11, lineHeight: 16, weight: base.weight)
        case .bodySmall: return base
        }
    }
}
