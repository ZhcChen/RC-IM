import SwiftUI

/// 空态 / 错误态（原型 `K.empty` / `.kempty`）：84pt 圆形图标底（主色浅底，错误态红色 12%）、
/// 标题 --fs-lg 粗体、说明次要色 1.5 行高、可选操作按钮（空态 ghost、错误态主按钮）。
public struct V4EmptyState: View {
    public enum Tone: Sendable {
        case normal
        case error
    }

    let icon: String
    let title: String
    let message: String?
    let actionTitle: String?
    let tone: Tone
    let action: (() -> Void)?

    @Environment(\.v4Theme) private var theme

    public init(
        icon: String = "chats",
        title: String,
        message: String? = nil,
        actionTitle: String? = nil,
        tone: Tone = .normal,
        action: (() -> Void)? = nil
    ) {
        self.icon = icon
        self.title = title
        self.message = message
        self.actionTitle = actionTitle
        self.tone = tone
        self.action = action
    }

    public var body: some View {
        VStack(spacing: 8) {
            V4Icon(icon, points: 40)
                .foregroundColor(tone == .error ? theme.colors.danger : theme.accent.accent)
                .frame(width: 84, height: 84)
                .background(Circle().fill(tone == .error ? theme.colors.danger.opacity(0.12) : theme.accent.accentSoft))
                .padding(.bottom, 8)
            Text(verbatim: title)
                .font(theme.font(.lg, weight: .bold))
                .foregroundColor(theme.colors.text)
                .multilineTextAlignment(.center)
            if let message {
                // CSS line-height 1.5；系统字体自然行高约 1.2 倍，差值作行距。
                Text(verbatim: message)
                    .font(theme.font(.md))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineSpacing(theme.fontScale.scaled(V4TextSize.md.points) * 0.3)
                    .multilineTextAlignment(.center)
                    .frame(maxWidth: .infinity)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.bottom, 8)
            }
            if let actionTitle, let action {
                V4Button(actionTitle, kind: tone == .error ? .primary : .ghost, action: action)
            }
        }
        .padding(.vertical, 60)
        .padding(.horizontal, 40)
        .frame(maxWidth: .infinity)
    }
}

/// 错误态：`V4EmptyState` 的错误色调，默认图标 alert、默认按钮“重试”。
public struct V4ErrorState: View {
    let title: String
    let message: String?
    let retryTitle: String?
    let retry: (() -> Void)?

    public init(title: String, message: String? = nil, retryTitle: String? = nil, retry: (() -> Void)? = nil) {
        self.title = title
        self.message = message
        self.retryTitle = retryTitle
        self.retry = retry
    }

    public var body: some View {
        V4EmptyState(
            icon: "alert",
            title: title,
            message: message,
            actionTitle: retry == nil ? nil : (retryTitle ?? RedCodeL10n.string("retry")),
            tone: .error,
            action: retry
        )
    }
}

/// 加载态：主色转圈 + 可选说明（原型无独立加载组件，按主色 + 次要色说明自绘）。
public struct V4Loading: View {
    let message: String?
    @Environment(\.v4Theme) private var theme

    public init(_ message: String? = nil) {
        self.message = message
    }

    public var body: some View {
        VStack(spacing: 12) {
            V4Spinner()
            if let message {
                Text(verbatim: message)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
            }
        }
        .padding(.vertical, 60)
        .frame(maxWidth: .infinity)
        .accessibilityElement(children: .combine)
        .accessibilityLabel(Text(verbatim: message ?? RedCodeL10n.string("loading")))
    }
}

/// 主色转圈：3/4 圆弧匀速旋转（自绘，三端一致；不用系统 ProgressView）。
///
/// 用 `TimelineView(.animation)` 按时间直接计算角度，避免 `.animation(.repeatForever, value:)`
/// 在首帧布局未稳定时捕获 `position` / `frame` 位移，导致转圈从左上角循环飘入中心。
public struct V4Spinner: View {
    public static let cycleDuration: TimeInterval = 0.9

    let size: CGFloat
    let color: Color?
    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    /// `color` 为空时用主色（按钮内的白色转圈传 `.white`）。
    public init(size: CGFloat = 24, color: Color? = nil) {
        self.size = size
        self.color = color
    }

    /// 给定参考时间戳时的旋转角度（`[0, 360)`）。
    public static func rotationDegrees(at time: TimeInterval, period: TimeInterval = cycleDuration) -> Double {
        guard period > 0 else { return 0 }
        let remainder = time.truncatingRemainder(dividingBy: period)
        let normalized = remainder < 0 ? remainder + period : remainder
        return normalized / period * 360
    }

    public var body: some View {
        Group {
            if staticRendering {
                ring(degrees: 0)
            } else {
                TimelineView(.animation) { context in
                    ring(degrees: Self.rotationDegrees(at: context.date.timeIntervalSinceReferenceDate))
                }
            }
        }
        .accessibilityHidden(true)
    }

    private func ring(degrees: Double) -> some View {
        Circle()
            .trim(from: 0, to: 0.75)
            .stroke(color ?? theme.accent.accent, style: StrokeStyle(lineWidth: 2.5, lineCap: .round))
            .frame(width: size, height: size)
            .rotationEffect(.degrees(degrees))
    }
}

/// 列表类页面的统一状态容器（011 T031）：按 `V4ContentPhase` 在加载 / 错误 / 空态 / 内容之间切换，
/// 三种状态都用 v4 组件（`V4Loading`、`V4ErrorState`、`V4EmptyState`），v3 页面换皮时直接套用。
public struct V4ContentStateView<Content: View>: View {
    let phase: V4ContentPhase
    let loadingText: String?
    let emptyIcon: String
    let emptyTitle: String
    let emptyMessage: String?
    let errorTitle: String
    let retry: (() -> Void)?
    let content: () -> Content

    public init(
        phase: V4ContentPhase,
        loadingText: String? = nil,
        emptyIcon: String = "chats",
        emptyTitle: String,
        emptyMessage: String? = nil,
        errorTitle: String,
        retry: (() -> Void)? = nil,
        @ViewBuilder content: @escaping () -> Content
    ) {
        self.phase = phase
        self.loadingText = loadingText
        self.emptyIcon = emptyIcon
        self.emptyTitle = emptyTitle
        self.emptyMessage = emptyMessage
        self.errorTitle = errorTitle
        self.retry = retry
        self.content = content
    }

    public var body: some View {
        switch phase {
        case .loading:
            V4Loading(loadingText)
                .accessibilityIdentifier("v4-state-loading")
        case .error(let message):
            V4ErrorState(title: errorTitle, message: message, retry: retry)
                .accessibilityIdentifier("v4-state-error")
        case .empty:
            V4EmptyState(icon: emptyIcon, title: emptyTitle, message: emptyMessage)
                .accessibilityIdentifier("v4-state-empty")
        case .content:
            content()
        }
    }
}
