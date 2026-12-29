import SwiftUI

// v4 系统页共用部件（原型 `ui-v4/mobile/app.css` 登录区 + `pages/settings.css` 的 st-* 系统页样式）：
// 描边输入框、错误提示条、提示弹窗、带序号的步骤、顶部说明与说明条。应用 Logo 统一用 `BrandLogo`（Brand/BrandLogo.swift）。

/// 认证页描边输入框（原型 `.field.st-afield`）：1.5pt 分隔线描边、圆角 --r-md、上方小标签（聚焦时主色、出错时红色），
/// 可选区号前缀（右侧分隔竖线）、尾部按钮（显示 / 隐藏密码）、下方提示或错误。
struct V4AuthField<Trailing: View>: View {
    let label: String
    var prefix: String?
    let placeholder: String
    @Binding var text: String
    var secure = false
    var revealed = false
    var hint: String?
    var error: String?
    var numeric = false
    var focused = false
    var identifier: String
    @ViewBuilder var trailing: () -> Trailing

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            VStack(alignment: .leading, spacing: 2) {
                Text(verbatim: label)
                    .font(theme.font(.xs))
                    .foregroundColor(error != nil ? theme.colors.danger : (focused ? theme.accent.accent : theme.colors.textSecondary))
                HStack(spacing: 10) {
                    if let prefix {
                        Text(verbatim: prefix)
                            .font(theme.font(.lg, weight: .medium))
                            .foregroundColor(theme.colors.text)
                            .padding(.trailing, 10)
                            .overlay(alignment: .trailing) { Rectangle().fill(theme.colors.separator).frame(width: 1) }
                            .fixedSize()
                            .accessibilityIdentifier("\(identifier).prefix")
                    }
                    input.frame(maxWidth: .infinity, alignment: .leading)
                    trailing()
                }
                .frame(minHeight: 24)
            }
            .padding(EdgeInsets(top: 8, leading: 14, bottom: 10, trailing: 14))
            .frame(maxWidth: .infinity, alignment: .leading)
            .overlay(
                RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
                    .strokeBorder(borderColor, lineWidth: 1.5)
            )
            if let message = error ?? hint {
                Text(verbatim: message)
                    .font(theme.font(.xs))
                    .foregroundColor(error != nil ? theme.colors.danger : theme.colors.textSecondary)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.top, 4)
                    .padding(.horizontal, 2)
                    .accessibilityIdentifier(error != nil ? "\(identifier).error" : "\(identifier).hint")
            }
        }
        .padding(.bottom, 14)
    }

    private var borderColor: Color {
        if error != nil { return theme.colors.danger }
        return focused ? theme.accent.accent : theme.colors.separator
    }

    @ViewBuilder
    private var input: some View {
        if staticRendering {
            Text(verbatim: displayedStaticText)
                .font(theme.font(.lg))
                .foregroundColor(text.isEmpty ? theme.colors.textTertiary : theme.colors.text)
                .lineLimit(1)
        } else {
            Group {
                if secure && !revealed {
                    SecureField("", text: $text)
                } else {
                    TextField("", text: $text)
                        .mineNoAutocorrect()
                }
            }
            .textFieldStyle(.plain)
            .font(theme.font(.lg))
            .foregroundColor(theme.colors.text)
            .overlay(alignment: .leading) {
                if text.isEmpty {
                    Text(verbatim: placeholder)
                        .font(theme.font(.lg))
                        .foregroundColor(theme.colors.textTertiary)
                        .lineLimit(1)
                        .allowsHitTesting(false)
                }
            }
            .v4NumericKeyboard(numeric)
            .accessibilityIdentifier(identifier)
        }
    }

    private var displayedStaticText: String {
        if text.isEmpty { return placeholder }
        return secure && !revealed ? String(repeating: "•", count: text.count) : text
    }
}

extension V4AuthField where Trailing == EmptyView {
    init(
        label: String,
        prefix: String? = nil,
        placeholder: String,
        text: Binding<String>,
        hint: String? = nil,
        error: String? = nil,
        numeric: Bool = false,
        focused: Bool = false,
        identifier: String
    ) {
        self.init(
            label: label, prefix: prefix, placeholder: placeholder, text: text,
            hint: hint, error: error, numeric: numeric, focused: focused,
            identifier: identifier, trailing: { EmptyView() }
        )
    }
}

/// 只读的“国家 / 地区”行（原型 `.st-country`）：左边国旗 + 名称，右边区号。
struct V4AuthCountryRow: View {
    let countryName: String
    let dialCode: String
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(verbatim: RedCodeL10n.string("v4_auth_country"))
                .font(theme.font(.xs))
                .foregroundColor(theme.colors.textSecondary)
            HStack {
                Text(verbatim: countryName).font(theme.font(.lg)).foregroundColor(theme.colors.text)
                Spacer(minLength: 8)
                Text(verbatim: dialCode).font(theme.font(.lg)).foregroundColor(theme.colors.textSecondary)
            }
            .frame(minHeight: 24)
        }
        .padding(EdgeInsets(top: 8, leading: 14, bottom: 10, trailing: 14))
        .overlay(
            RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
                .strokeBorder(theme.colors.separator, lineWidth: 1.5)
        )
        .padding(.bottom, 14)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("auth.country")
    }
}

/// 错误提示条（原型 `.st-auth-err`）：红色 10% 底、红字、左侧图标，可带一个链接。
struct V4AuthBanner: View {
    let icon: String
    let message: String
    var linkTitle: String?
    var onLink: (() -> Void)?
    var identifier = "auth.error"
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(alignment: .top, spacing: 8) {
            V4Icon(icon, size: .sm)
            VStack(alignment: .leading, spacing: 2) {
                Text(verbatim: message)
                    .fixedSize(horizontal: false, vertical: true)
                if let linkTitle, let onLink {
                    Button(action: onLink) {
                        Text(verbatim: linkTitle).font(theme.font(.sm, weight: .medium)).foregroundColor(theme.accent.link)
                    }
                    .buttonStyle(.plain)
                    .accessibilityIdentifier("\(identifier).link")
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .font(theme.font(.sm))
        .lineSpacing(3)
        .foregroundColor(theme.colors.danger)
        .padding(.horizontal, 12)
        .padding(.vertical, 10)
        .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.colors.danger.opacity(0.1)))
        .padding(.bottom, 14)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier(identifier)
    }
}

/// 居中提示弹窗（原型 `K.alert` / `.kalert`）：290 宽玻璃面板、标题、说明、可选附加内容、并排按钮。
struct V4AlertAction: Identifiable {
    enum Role { case normal, primary, danger }
    let id = UUID()
    let title: String
    var role: Role = .normal
    var identifier: String?
    let action: () -> Void
}

struct V4AlertPanel<Extra: View>: View {
    let title: String
    var message: String?
    var width: CGFloat = 290
    let actions: [V4AlertAction]
    var stacked = false
    /// 标题上方的主色图标（原型 `.st-upd-ic`，可选更新弹窗用）。
    var headerIcon: String?
    @ViewBuilder var extra: () -> Extra

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            if let headerIcon {
                V4UpdateIcon(icon: headerIcon, size: 56).padding(.bottom, 10)
            }
            Text(verbatim: title)
                .font(theme.font(.lg, weight: .bold))
                .foregroundColor(theme.colors.text)
                .multilineTextAlignment(.center)
                .padding(.bottom, 6)
            if let message {
                Text(verbatim: message)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineSpacing(4)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.bottom, 14)
            }
            extra()
            let layout = stacked ? AnyLayoutBox.vertical : AnyLayoutBox.horizontal
            layout.stack {
                ForEach(actions) { item in
                    Button(action: item.action) {
                        Text(verbatim: item.title)
                            .font(theme.font(.md, weight: .semibold))
                            .lineLimit(1)
                            .minimumScaleFactor(0.8)
                            .foregroundColor(item.role == .normal ? theme.colors.text : .white)
                            .frame(maxWidth: .infinity, minHeight: 44)
                            .background(Capsule().fill(fill(item.role)))
                            .contentShape(Capsule())
                    }
                    .buttonStyle(V4PressScaleStyle(scale: 0.97))
                    .accessibilityIdentifier(item.identifier ?? "v4-alert-action")
                }
            }
        }
        .padding(EdgeInsets(top: 20, leading: 18, bottom: 12, trailing: 18))
        .frame(width: width)
        .background(V4GlassBackground(RoundedRectangle(cornerRadius: 22, style: .continuous), style: .panel))
        .accessibilityAddTraits(.isModal)
    }

    private func fill(_ role: V4AlertAction.Role) -> Color {
        switch role {
        case .normal: theme.colors.text.opacity(0.07)
        case .primary: theme.accent.accent
        case .danger: theme.colors.danger
        }
    }
}

extension V4AlertPanel where Extra == EmptyView {
    init(title: String, message: String? = nil, width: CGFloat = 290, actions: [V4AlertAction], stacked: Bool = false) {
        self.init(title: title, message: message, width: width, actions: actions, stacked: stacked, extra: { EmptyView() })
    }
}

/// 横排 / 竖排按钮容器（iOS 15 没有 AnyLayout）。
enum AnyLayoutBox {
    case horizontal, vertical

    @ViewBuilder
    func stack<Content: View>(@ViewBuilder _ content: () -> Content) -> some View {
        switch self {
        case .horizontal: HStack(spacing: 8) { content() }
        case .vertical: VStack(spacing: 8) { content() }
        }
    }
}

/// 遮罩 + 居中弹窗。
struct V4CenteredOverlay<Panel: View>: View {
    var dimTap: (() -> Void)?
    @ViewBuilder let panel: () -> Panel
    @Environment(\.v4Theme) private var theme

    var body: some View {
        ZStack {
            theme.colors.overlay
                .ignoresSafeArea()
                .onTapGesture { dimTap?() }
            panel()
        }
        .transition(.opacity)
    }
}

/// 顶部说明（原型 `.st-hero`）：64 圆形主色浅底图标、标题、说明。
struct V4HeroHeader: View {
    let icon: String
    let title: String
    var message: String?
    var danger = false
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 6) {
            V4Icon(icon, points: 32)
                .foregroundColor(danger ? theme.colors.danger : theme.accent.accent)
                .frame(width: 64, height: 64)
                .background(Circle().fill(danger ? theme.colors.danger.opacity(0.12) : theme.accent.accentSoft))
                .padding(.bottom, 6)
            Text(verbatim: title)
                .font(theme.font(.lg, weight: .bold))
                .foregroundColor(theme.colors.text)
                .multilineTextAlignment(.center)
            if let message {
                Text(verbatim: message)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineSpacing(4)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .frame(maxWidth: .infinity)
        .padding(EdgeInsets(top: 10, leading: 32, bottom: 18, trailing: 32))
    }
}

/// 说明条（原型 `.st-note` / `.st-note.warn`）。
struct V4NoteBar: View {
    let icon: String
    let text: String
    var warn = false
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(alignment: .top, spacing: 8) {
            V4Icon(icon, size: .sm).foregroundColor(warn ? theme.colors.danger : theme.accent.accent)
            Text(verbatim: text)
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
                .lineSpacing(4)
                .fixedSize(horizontal: false, vertical: true)
                .frame(maxWidth: .infinity, alignment: .leading)
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 10)
        .background(
            RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
                .fill(warn ? theme.colors.danger.opacity(0.1) : theme.accent.accentSoft)
        )
        .padding(.horizontal, 16)
        .padding(.bottom, 14)
    }
}

/// 带序号的步骤（原型 `.st-step`：26 圆主色序号 + 标题 / 小字；`.st-perm-steps`：22 圆序号 + 一行字）。
struct V4NumberedStep: View {
    let index: Int
    let title: String
    var detail: String?
    var compact = false
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(alignment: detail == nil ? .center : .top, spacing: compact ? 10 : 12) {
            Text(verbatim: "\(index)")
                .font(compact ? theme.font(.xs, weight: .bold) : theme.font(.sm, weight: .bold))
                .foregroundColor(.white)
                .frame(width: compact ? 22 : 26, height: compact ? 22 : 26)
                .background(Circle().fill(theme.accent.accent))
            VStack(alignment: .leading, spacing: 2) {
                Text(verbatim: title)
                    .font(compact ? theme.font(.sm) : theme.font(.md, weight: .semibold))
                    .foregroundColor(theme.colors.text)
                    .fixedSize(horizontal: false, vertical: true)
                if let detail {
                    Text(verbatim: detail)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineSpacing(3)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            .padding(.top, detail == nil ? 0 : 3)
            .frame(maxWidth: .infinity, alignment: .leading)
        }
    }
}

/// 页面主按钮（原型 `.st-auth .btn` / `.btn.st-wide`）：50 高、圆角 25、可显示转圈。
struct V4WideButton: View {
    let title: String
    var icon: String?
    var kind: V4Button.Kind = .primary
    var busy = false
    var identifier: String
    let action: () -> Void
    @Environment(\.v4Theme) private var theme
    @Environment(\.isEnabled) private var isEnabled

    var body: some View {
        Button(action: action) {
            HStack(spacing: 8) {
                if busy {
                    V4Spinner(size: 18, color: kind == .primary || kind == .danger ? .white : theme.accent.accent)
                } else if let icon {
                    V4Icon(icon, size: .sm)
                }
                Text(verbatim: title).lineLimit(1).minimumScaleFactor(0.8)
            }
            .font(theme.font(.lg, weight: .semibold))
            .foregroundColor(foreground)
            .frame(maxWidth: .infinity, minHeight: 50)
            .background(RoundedRectangle(cornerRadius: 25, style: .continuous).fill(background))
            .contentShape(RoundedRectangle(cornerRadius: 25, style: .continuous))
            .compositingGroup()
            .opacity(isEnabled ? 1 : 0.5)
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.97))
        .accessibilityIdentifier(identifier)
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

/// 文字链接按钮（原型 `.st-link` / `.alt`）。
struct V4LinkButton: View {
    let title: String
    var size: V4TextSize = .sm
    var weight: Font.Weight = .medium
    var secondary = false
    var identifier: String
    let action: () -> Void
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Button(action: action) {
            Text(verbatim: title)
                .font(theme.font(size, weight: weight))
                .foregroundColor(secondary ? theme.colors.textSecondary : theme.accent.link)
                .multilineTextAlignment(.center)
                .lineLimit(1)
                .minimumScaleFactor(0.75)
                .frame(minHeight: 36)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier(identifier)
    }
}

extension View {
    /// 数字键盘（macOS 宿主测试编译时不处理）。
    @ViewBuilder
    func v4NumericKeyboard(_ numeric: Bool) -> some View {
        #if os(iOS)
        if numeric {
            keyboardType(.numberPad).textContentType(.telephoneNumber)
        } else {
            self
        }
        #else
        self
        #endif
    }
}
