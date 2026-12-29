import SwiftUI

/// 顶栏背景（原型 `.topbar` / `.topbar.grouped` / `.topbar.bordered`）。
public enum V4TopBarStyle: Sendable {
    /// 实底 --bg。
    case plain
    /// 分组页底色（设置类页面）。
    case grouped
    /// 实底 + 底部 1pt 分隔线（不占内容高度）。
    case bordered
}

/// 统一顶栏：高 56、左右 12；标题居中于整条栏（不受两侧按钮宽度影响），两侧放 `V4BarButton`。
public struct V4TopBar<Leading: View, Center: View, Trailing: View>: View {
    let style: V4TopBarStyle
    let leading: Leading
    let center: Center
    let trailing: Trailing

    @Environment(\.v4Theme) private var theme

    public init(
        style: V4TopBarStyle = .plain,
        @ViewBuilder leading: () -> Leading,
        @ViewBuilder center: () -> Center,
        @ViewBuilder trailing: () -> Trailing
    ) {
        self.style = style
        self.leading = leading()
        self.center = center()
        self.trailing = trailing()
    }

    public var body: some View {
        ZStack {
            HStack(spacing: 8) {
                HStack(spacing: 8) { leading }
                    .frame(minWidth: 44, alignment: .leading)
                Spacer(minLength: 0)
                HStack(spacing: 8) { trailing }
                    .frame(minWidth: 44, alignment: .trailing)
            }
            center
                .frame(maxWidth: 230)
                .lineLimit(1)
        }
        .padding(.horizontal, V4Spacing.topBarPadding)
        .frame(height: V4Spacing.topBarHeight)
        .frame(maxWidth: .infinity)
        // 顶栏贴着屏幕顶部时，底色一直铺到状态栏下面（状态栏文字随主题深浅色，不能落在别的底色上）。
        .background(background.ignoresSafeArea(edges: .top))
        .overlay(alignment: .bottom) {
            if style == .bordered {
                Rectangle().fill(theme.colors.separator).frame(height: 1)
            }
        }
    }

    private var background: Color {
        style == .grouped ? theme.surfaces.grouped : theme.colors.bg
    }
}

public extension V4TopBar where Center == V4TopBarTitle {
    init(
        _ title: String,
        style: V4TopBarStyle = .plain,
        @ViewBuilder leading: () -> Leading,
        @ViewBuilder trailing: () -> Trailing
    ) {
        self.init(style: style, leading: leading, center: { V4TopBarTitle(title) }, trailing: trailing)
    }
}

/// 顶栏标题（--fs-lg 600）。
public struct V4TopBarTitle: View {
    let text: String
    @Environment(\.v4Theme) private var theme

    public init(_ text: String) { self.text = text }

    public var body: some View {
        Text(verbatim: text)
            .font(theme.font(.lg, weight: .semibold))
            .foregroundColor(theme.colors.text)
            .accessibilityAddTraits(.isHeader)
    }
}

/// 顶栏按钮（原型 `.gbtn`）：36pt 圆钮；文字或带数字时为胶囊。实底顶栏上用浅灰填充、无阴影；
/// `glass: true` 用于背后有内容滚过或压在图片上的场景（真正的毛玻璃）。
public struct V4BarButton: View {
    public enum Content {
        case icon(String)
        case text(String)
        /// 返回箭头 + 可选未读数（有数时为胶囊）。
        case back(count: Int?)
    }

    let content: Content
    let glass: Bool
    let accessibilityLabel: String?
    let action: () -> Void

    @Environment(\.v4Theme) private var theme

    public init(_ content: Content, glass: Bool = false, accessibilityLabel: String? = nil, action: @escaping () -> Void) {
        self.content = content
        self.glass = glass
        self.accessibilityLabel = accessibilityLabel
        self.action = action
    }

    public var body: some View {
        Button(action: action) {
            label
                .frame(height: 36)
                .frame(minWidth: 36)
                .foregroundColor(theme.colors.text)
                .background(background)
                .contentShape(Capsule())
                .v4HoverHighlight()
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.94))
        .accessibilityLabel(Text(verbatim: accessibilityLabel ?? defaultAccessibilityLabel))
    }

    private var defaultAccessibilityLabel: String {
        switch content {
        case let .icon(name): name
        case let .text(text): text
        case .back: RedCodeL10n.string("common_back")
        }
    }

    @ViewBuilder
    private var label: some View {
        switch content {
        case let .icon(name):
            V4Icon(name, points: 22)
        case let .text(text):
            Text(verbatim: text)
                .font(theme.font(.md, weight: .medium))
                .lineLimit(1)
                .fixedSize(horizontal: true, vertical: false)
                .padding(.horizontal, 14)
        case let .back(count):
            if let count, count > 0 {
                HStack(spacing: 2) {
                    V4Icon("back", points: 22)
                    Text(verbatim: "\(count)")
                        .font(theme.font(.md, weight: .semibold).monospacedDigit())
                }
                .padding(.leading, 6)
                .padding(.trailing, 12)
            } else {
                V4Icon("back", points: 22)
            }
        }
    }

    @ViewBuilder
    private var background: some View {
        if glass {
            V4GlassBackground(Capsule())
        } else {
            Capsule().fill(theme.surfaces.barButtonFill)
        }
    }
}

/// 顶栏圆钮的外观（不带点击），给 `Menu` 这类自带交互的容器当 label 用，样子与 `V4BarButton(.icon)` 相同。
public struct V4BarButtonLabel: View {
    let icon: String

    @Environment(\.v4Theme) private var theme

    public init(icon: String) { self.icon = icon }

    public var body: some View {
        V4Icon(icon, points: 22)
            .frame(width: 36, height: 36)
            .foregroundColor(theme.colors.text)
            .background(Capsule().fill(theme.surfaces.barButtonFill))
            .contentShape(Capsule())
    }
}

/// 按压缩放反馈（移动端无悬浮态，只有按压态）。
public struct V4PressScaleStyle: ButtonStyle {
    let scale: CGFloat

    public init(scale: CGFloat = 0.94) { self.scale = scale }

    public func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .scaleEffect(configuration.isPressed ? scale : 1)
            .animation(V4Motion.eased(0.16), value: configuration.isPressed)
    }
}
