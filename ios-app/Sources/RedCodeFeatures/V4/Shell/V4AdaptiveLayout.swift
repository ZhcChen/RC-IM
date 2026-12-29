import CoreGraphics

/// iPad / 宽窗口的外壳布局决策（021 FR-010）。只看窗口实际宽度，不看设备型号：
/// iPhone、iPad 竖屏分屏、台前调度小窗口都可能落在手机布局。
public enum V4AdaptiveLayout: Equatable, Sendable {
    /// 现有手机布局（底部 Tab 栏 + push 进入聊天）。
    case compact
    /// 分栏：左栏为完整手机界面（宽 `sidebarWidth`），右栏为聊天区。
    case split(sidebarWidth: CGFloat)

    /// 进入分栏的最小窗口宽度。iPad mini 竖屏（744）与 11 英寸竖屏（834）分栏；1/2 分屏（约 500–690）保持手机布局。
    public static let splitThreshold: CGFloat = 700
    public static let minSidebarWidth: CGFloat = 320
    public static let maxSidebarWidth: CGFloat = 400
    /// 左栏占窗口宽度的比例（再夹在最小、最大值之间）。
    public static let sidebarFraction: CGFloat = 0.38

    public static func resolve(width: CGFloat) -> V4AdaptiveLayout {
        guard width.isFinite, width >= splitThreshold else { return .compact }
        let sidebar = min(max((width * sidebarFraction).rounded(), minSidebarWidth), maxSidebarWidth)
        return .split(sidebarWidth: sidebar)
    }

    public var isSplit: Bool {
        if case .split = self { return true }
        return false
    }
}
