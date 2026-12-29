import SwiftUI

// MARK: - 角标

/// 未读角标（原型 `.badge`）：主色底白字，22 高、左右 7、--fs-sm 600、等宽数字；静音时灰底。
public struct V4Badge: View {
    public enum Size: Sendable {
        /// 22 高、13pt。
        case regular
        /// 18 高、11pt（分组胶囊、底栏、分段控件内）。
        case small
    }

    let text: String
    let muted: Bool
    let size: Size

    @Environment(\.v4Theme) private var theme

    public init(count: Int, muted: Bool = false, size: Size = .regular) {
        self.init(text: Self.label(for: count), muted: muted, size: size)
    }

    public init(text: String, muted: Bool = false, size: Size = .regular) {
        self.text = text
        self.muted = muted
        self.size = size
    }

    public var body: some View {
        let height: CGFloat = size == .regular ? V4Tokens.Badge.size : 18
        Text(verbatim: text)
            .font(theme.font(size == .regular ? V4TextSize.sm.points : 11, weight: .semibold).monospacedDigit())
            .foregroundColor(.white)
            .lineLimit(1)
            .padding(.horizontal, size == .regular ? V4Tokens.Badge.paddingHorizontal : 5)
            .frame(minWidth: height, minHeight: height, maxHeight: height)
            .background(Capsule().fill(muted ? theme.colors.badgeMuted : theme.accent.accent))
            .fixedSize()
    }

    /// 超过 999 显示 “999+”。
    public nonisolated static func label(for count: Int) -> String {
        count > 999 ? "999+" : "\(max(count, 0))"
    }
}

// MARK: - 按钮

/// 通用按钮（原型 `.btn` / `.btn.ghost` / `.kfoot .btn` / `.kalert-actions button`）。
public struct V4Button: View {
    public enum Kind: Sendable {
        /// 主色底白字。
        case primary
        /// 主色浅底主色字。
        case ghost
        /// 危险色底白字。
        case danger
        /// 文字色 7% 底（弹窗次要操作）。
        case secondary
    }

    public enum Size: Sendable {
        /// 44 高、圆角 12。
        case regular
        /// 页面底部主按钮：50 高、全宽胶囊、--fs-lg。
        case large
        /// 弹窗操作：44 高、胶囊、全宽。
        case alert
    }

    let title: String
    let icon: String?
    let kind: Kind
    let size: Size
    let action: () -> Void

    @Environment(\.v4Theme) private var theme
    @Environment(\.isEnabled) private var isEnabled

    public init(_ title: String, icon: String? = nil, kind: Kind = .primary, size: Size = .regular, action: @escaping () -> Void) {
        self.title = title
        self.icon = icon
        self.kind = kind
        self.size = size
        self.action = action
    }

    public var body: some View {
        Button(action: action) {
            HStack(spacing: 8) {
                if let icon { V4Icon(icon, size: .sm) }
                Text(verbatim: title).lineLimit(1)
            }
            .font(theme.font(size == .large ? .lg : .md, weight: .semibold))
            .foregroundColor(foreground)
            .padding(.horizontal, 20)
            .fixedSize(horizontal: size == .regular, vertical: false)
            .frame(height: size == .large ? 50 : 44)
            .frame(maxWidth: size == .regular ? nil : .infinity)
            .background(shape.fill(background))
            .contentShape(shape)
            // 原型 `.btn:disabled { opacity: .4 }` 作用于整个按钮（先合成再整体半透明）。
            .compositingGroup()
            .opacity(isEnabled ? 1 : 0.4)
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.97))
    }

    private var shape: RoundedRectangle {
        RoundedRectangle(cornerRadius: size == .regular ? V4Tokens.Radius.md : 25, style: .continuous)
    }

    private var foreground: Color {
        switch kind {
        case .primary, .danger: .white
        case .ghost: theme.accent.accent
        case .secondary: theme.colors.text
        }
    }

    private var background: Color {
        switch kind {
        case .primary: theme.accent.accent
        case .ghost: theme.accent.accentSoft
        case .danger: theme.colors.danger
        case .secondary: theme.colors.text.opacity(0.07)
        }
    }
}

// MARK: - 开关

/// 开关（原型 `.toggle`）：51×31，关时 --badge-muted、开时主色（Telegram 做法）；白色圆点 27、投影 0 2 4。
public struct V4ToggleStyle: ToggleStyle {
    public init() {}

    public func makeBody(configuration: Configuration) -> some View {
        V4ToggleBody(configuration: configuration)
    }
}

private struct V4ToggleBody: View {
    let configuration: ToggleStyleConfiguration
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 12) {
            configuration.label
            V4ToggleTrack(isOn: configuration.isOn, theme: theme)
                .onTapGesture { withAnimation(V4Motion.standard) { configuration.isOn.toggle() } }
                .accessibilityElement()
                .accessibilityAddTraits(.isButton)
                .accessibilityValue(Text(verbatim: configuration.isOn ? "1" : "0"))
        }
    }
}

struct V4ToggleTrack: View {
    let isOn: Bool
    let theme: V4Theme

    var body: some View {
        ZStack(alignment: isOn ? .trailing : .leading) {
            Capsule().fill(isOn ? theme.accent.accent : theme.colors.badgeMuted)
            Circle()
                .fill(Color.white)
                .shadow(color: theme.surfaces.knobShadow, radius: 2, x: 0, y: 2)
                .frame(width: 27, height: 27)
                .padding(2)
        }
        .frame(width: 51, height: 31)
        .animation(V4Motion.standard, value: isOn)
    }
}

/// 独立开关（无标签）。
public struct V4Toggle: View {
    @Binding var isOn: Bool

    public init(isOn: Binding<Bool>) { _isOn = isOn }

    public var body: some View {
        Toggle(isOn: $isOn) { EmptyView() }
            .toggleStyle(V4ToggleStyle())
            .labelsHidden()
            .fixedSize()
    }
}

// MARK: - 复选圈

/// 复选圈（原型 `.kcheck`）：24 圆、1.6 灰描边；选中主色底白勾。
public struct V4Check: View {
    let isOn: Bool
    @Environment(\.v4Theme) private var theme

    public init(isOn: Bool) { self.isOn = isOn }

    public var body: some View {
        ZStack {
            Circle().fill(isOn ? theme.accent.accent : Color.clear)
            Circle().strokeBorder(isOn ? theme.accent.accent : theme.colors.badgeMuted, lineWidth: 1.6)
            if isOn {
                V4Icon("check", points: 14).foregroundColor(.white)
            }
        }
        .frame(width: 24, height: 24)
        .animation(V4Motion.eased(0.16), value: isOn)
    }
}

// MARK: - 搜索框

/// 搜索框（原型 `.search`）：36 高、圆角 10、--bg-secondary（深色 #2c2c2e），左侧 20pt 搜索图标。
/// 放在列表头部时外加 `.padding(.horizontal, 16).padding(.bottom, 6)`（原型 `.list-head`）。
public struct V4SearchField: View {
    let placeholder: String
    @Binding var text: String

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    public init(_ placeholder: String, text: Binding<String>) {
        self.placeholder = placeholder
        _text = text
    }

    public var body: some View {
        HStack(spacing: 6) {
            V4Icon("search", size: .sm)
                .foregroundColor(theme.colors.textSecondary)
            ZStack(alignment: .leading) {
                if text.isEmpty {
                    Text(verbatim: placeholder)
                        .foregroundColor(theme.colors.textSecondary)
                        .lineLimit(1)
                }
                if staticRendering {
                    Text(verbatim: text).foregroundColor(theme.colors.text).lineLimit(1)
                } else {
                    TextField("", text: $text)
                        .textFieldStyle(.plain)
                        .foregroundColor(theme.colors.text)
                        .accessibilityLabel(Text(verbatim: placeholder))
                }
            }
            .font(theme.font(.md))
            .frame(maxWidth: .infinity, alignment: .leading)
            if !text.isEmpty {
                Button { text = "" } label: {
                    V4Icon("x_circle", size: .xs).foregroundColor(theme.colors.textTertiary)
                }
                .buttonStyle(.plain)
            }
        }
        .padding(.horizontal, 10)
        .frame(height: 36)
        .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(theme.surfaces.field))
    }
}

// MARK: - 快照渲染

private struct V4StaticRenderingKey: EnvironmentKey {
    static let defaultValue = false
}

extension EnvironmentValues {
    /// 离屏快照（`ImageRenderer`）不能渲染平台输入框：为 true 时输入类组件改画静态文字。仅测试使用。
    var v4StaticRendering: Bool {
        get { self[V4StaticRenderingKey.self] }
        set { self[V4StaticRenderingKey.self] = newValue }
    }
}
