import SwiftUI

/// 设置行彩色图标方块底色（原型 `.ic.*`，iOS 系统色，固定不随主题）。
public enum V4IconTint: String, CaseIterable, Sendable {
    case red, orange, yellow, green, teal, blue, indigo, purple, gray

    public var color: Color {
        let hex: UInt32 = switch self {
        case .red: 0xFF3B30
        case .orange: 0xFF9500
        case .yellow: 0xFFCC00
        case .green: 0x34C759
        case .teal: 0x30B0C7
        case .blue: 0x007AFF
        case .indigo: 0x5856D6
        case .purple: 0xAF52DE
        case .gray: 0x8E8E93
        }
        return Color(
            .sRGB,
            red: Double((hex >> 16) & 0xFF) / 255,
            green: Double((hex >> 8) & 0xFF) / 255,
            blue: Double(hex & 0xFF) / 255,
            opacity: 1
        )
    }
}

/// 分组卡片（原型 `.section-title` + `.section` + `.section-foot`）：左右 16、圆角 12；
/// 标题大写 --fs-sm 次要色（左 32）；行间分隔线由 `V4SettingsRow` 自己画（左缩进 56 / 14）。
public struct V4Section<Content: View>: View {
    let title: String?
    let footer: String?
    let content: Content

    @Environment(\.v4Theme) private var theme

    public init(_ title: String? = nil, footer: String? = nil, @ViewBuilder content: () -> Content) {
        self.title = title
        self.footer = footer
        self.content = content()
    }

    public var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if let title, !title.isEmpty {
                Text(verbatim: title.uppercased())
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .padding(EdgeInsets(top: 14, leading: 32, bottom: 6, trailing: 32))
            }
            VStack(spacing: 0) { content }
                .background(theme.surfaces.section)
                .clipShape(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous))
                .padding(.horizontal, V4Spacing.sectionInset)
                .padding(.bottom, footer == nil ? 14 : 0)
            if let footer, !footer.isEmpty {
                Text(verbatim: footer)
                    .font(theme.font(.xs))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineSpacing(3)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(EdgeInsets(top: 12, leading: 32, bottom: 14, trailing: 32))
            }
        }
    }
}

/// 设置行（原型 `K.cell` / `.cell`）：左侧彩色方块图标或普通图标，标签 + 副标题，右侧值 / 箭头 / 开关 / 复选。
public struct V4SettingsRow: View {
    public enum Leading {
        case none
        /// 30pt 彩色圆角方块 + 白色 20pt 图标。
        case tinted(String, V4IconTint)
        /// 普通 24pt 图标（随行文字色）。
        case icon(String)
        case avatar(V4Avatar)
    }

    public enum Trailing {
        case none
        case chevron
        case value(String, chevron: Bool)
        case toggle(Binding<Bool>)
        case check(Bool)
        case badge(Int)
        /// 角标 + 箭头（原型联系人页“好友申请”入口）；数为 0 时只有箭头。
        case badgeChevron(Int)
    }

    public enum Tone: Sendable {
        case normal, accent, danger
    }

    let label: String
    let subtitle: String?
    let leading: Leading
    let trailing: Trailing
    let tone: Tone
    let centered: Bool
    /// 是否在顶部画分隔线（同组非首行）。
    let separator: Bool
    let action: (() -> Void)?

    @Environment(\.v4Theme) private var theme

    public init(
        _ label: String,
        subtitle: String? = nil,
        leading: Leading = .none,
        trailing: Trailing = .none,
        tone: Tone = .normal,
        centered: Bool = false,
        separator: Bool = false,
        action: (() -> Void)? = nil
    ) {
        self.label = label
        self.subtitle = subtitle
        self.leading = leading
        self.trailing = trailing
        self.tone = tone
        self.centered = centered
        self.separator = separator
        self.action = action
    }

    public var body: some View {
        Group {
            if let action {
                Button(action: action) { row }.buttonStyle(V4RowPressStyle())
            } else {
                row
            }
        }
        .overlay(alignment: .top) {
            if separator {
                Rectangle()
                    .fill(theme.colors.separator)
                    .frame(height: 1)
                    .padding(.leading, separatorInset)
            }
        }
    }

    private var separatorInset: CGFloat {
        switch leading {
        case .none: 14
        case .avatar: 66
        default: 56
        }
    }

    private var row: some View {
        HStack(spacing: 12) {
            leadingView
            if centered { Spacer(minLength: 0) }
            VStack(alignment: centered ? .center : .leading, spacing: 0) {
                Text(verbatim: label)
                    .font(theme.font(.md))
                    .foregroundColor(labelColor)
                if let subtitle {
                    Text(verbatim: subtitle)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            .padding(.vertical, 10)
            .frame(maxWidth: centered ? nil : .infinity, alignment: .leading)
            if centered { Spacer(minLength: 0) }
            trailingView
        }
        .padding(.horizontal, 14)
        .frame(minHeight: 46)
        .contentShape(Rectangle())
    }

    private var labelColor: Color {
        switch tone {
        case .normal: theme.colors.text
        case .accent: theme.accent.accent
        case .danger: theme.colors.danger
        }
    }

    @ViewBuilder
    private var leadingView: some View {
        switch leading {
        case .none:
            EmptyView()
        case let .tinted(name, tint):
            V4Icon(name, size: .sm)
                .foregroundColor(.white)
                .frame(width: 30, height: 30)
                .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(tint.color))
        case let .icon(name):
            V4Icon(name, size: .md).foregroundColor(labelColor)
        case let .avatar(avatar):
            avatar
        }
    }

    @ViewBuilder
    private var trailingView: some View {
        switch trailing {
        case .none:
            EmptyView()
        case .chevron:
            chevron
        case let .value(value, showChevron):
            Text(verbatim: value)
                .font(theme.font(.md))
                .foregroundColor(theme.colors.textSecondary)
                .lineLimit(1)
            if showChevron { chevron }
        case let .toggle(binding):
            V4Toggle(isOn: binding)
        case let .check(on):
            V4Check(isOn: on)
        case let .badge(count):
            V4Badge(count: count)
        case let .badgeChevron(count):
            if count > 0 { V4Badge(count: count) }
            chevron
        }
    }

    private var chevron: some View {
        V4Icon("next", size: .xs).foregroundColor(theme.colors.textTertiary)
    }
}

/// 列表行（会话行 / 联系人行，原型 `.chat-row` 移动端版式）：头像 + 名称 / 时间 + 预览 / 角标；
/// 文字区底部分隔线（最后一行可关）。
public struct V4ListRow: View {
    let avatar: V4Avatar
    let title: String
    let subtitle: String?
    let meta: String?
    let badge: Int?
    let badgeMuted: Bool
    let separator: Bool
    let action: (() -> Void)?

    @Environment(\.v4Theme) private var theme

    public init(
        avatar: V4Avatar,
        title: String,
        subtitle: String? = nil,
        meta: String? = nil,
        badge: Int? = nil,
        badgeMuted: Bool = false,
        separator: Bool = true,
        action: (() -> Void)? = nil
    ) {
        self.avatar = avatar
        self.title = title
        self.subtitle = subtitle
        self.meta = meta
        self.badge = badge
        self.badgeMuted = badgeMuted
        self.separator = separator
        self.action = action
    }

    public var body: some View {
        if let action {
            Button(action: action) { row }.buttonStyle(V4RowPressStyle())
        } else {
            row
        }
    }

    private var row: some View {
        HStack(spacing: 10) {
            avatar
            VStack(alignment: .leading, spacing: 3) {
                HStack(spacing: 8) {
                    Text(verbatim: title)
                        .font(theme.font(.md, weight: .semibold))
                        .foregroundColor(theme.colors.text)
                        .lineLimit(1)
                        .frame(maxWidth: .infinity, alignment: .leading)
                    if let meta {
                        Text(verbatim: meta)
                            .font(theme.font(.xs))
                            .foregroundColor(theme.colors.textSecondary)
                            .offset(y: -1)
                    }
                }
                HStack(spacing: 8) {
                    if let subtitle {
                        Text(verbatim: subtitle)
                            .font(theme.font(.md))
                            .foregroundColor(theme.colors.textSecondary)
                            .lineLimit(1)
                            .frame(maxWidth: .infinity, alignment: .leading)
                    } else {
                        Spacer(minLength: 0)
                    }
                    if let badge, badge > 0 {
                        V4Badge(count: badge, muted: badgeMuted)
                    }
                }
            }
            .padding(.top, 4)
            .padding(.bottom, 8)
            .frame(maxHeight: .infinity)
            .overlay(alignment: .bottom) {
                if separator {
                    Rectangle().fill(theme.colors.separator).frame(height: 1)
                }
            }
        }
        .padding(.leading, 10)
        .padding(.trailing, 14)
        .padding(.vertical, 6)
        .fixedSize(horizontal: false, vertical: true)
        .contentShape(Rectangle())
    }
}

/// 行按压态：--bg-hover 底（移动端无悬浮态）。
public struct V4RowPressStyle: ButtonStyle {
    @Environment(\.v4Theme) private var theme

    public init() {}

    public func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .background(configuration.isPressed ? theme.colors.bgHover : Color.clear)
    }
}
