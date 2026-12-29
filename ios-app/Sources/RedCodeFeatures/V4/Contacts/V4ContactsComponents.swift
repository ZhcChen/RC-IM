import SwiftUI
import RedCodeCore
import RedCodeNetworking

// v4 联系人模块共用的小部件（原型 `ui-v4/mobile/pages/contacts.css`）：页面滚动容器、表单输入框、
// 联系人行、字母分组头、字母索引条、胶囊按钮、好友申请留言面板。

/// 子页骨架：分组底色顶栏 + 内容，隐藏系统导航栏与底栏。离屏快照（`v4StaticRendering`）里画不了 ScrollView，
/// 改为顶对齐裁切。
struct V4ContactsSubpage<Trailing: View, Content: View>: View {
    let title: String
    let onBack: () -> Void
    @ViewBuilder let trailing: () -> Trailing
    @ViewBuilder let content: () -> Content

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            V4TopBar(
                title,
                style: .grouped,
                leading: {
                    V4BarButton(.back(count: nil), action: onBack).accessibilityIdentifier("v4-contacts-back")
                },
                trailing: trailing
            )
            V4ContactsScroll { content() }
        }
        .background(theme.surfaces.grouped.ignoresSafeArea())
        .redCodeHidesBottomNavigation()
        .redcodeHidesNavigationBar()
    }
}

/// 可滚动内容；离屏渲染时退化为顶对齐的普通堆叠。
struct V4ContactsScroll<Content: View>: View {
    @ViewBuilder let content: () -> Content
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        if staticRendering {
            VStack(spacing: 0) { content() }
                .frame(maxWidth: .infinity, minHeight: 0, maxHeight: .infinity, alignment: .top)
                .clipped()
        } else {
            ScrollView {
                VStack(spacing: 0) { content() }
                    .padding(.bottom, 40)
            }
        }
    }
}

/// 表单输入框（原型 `K.field`）：标签、圆角 12 底、可选前缀（分隔竖线）与后缀、提示 / 错误文字。
struct V4FormField: View {
    var label: String?
    let placeholder: String
    @Binding var text: String
    var prefix: String?
    var suffix: String?
    var hint: String?
    var error: String?
    var numeric = false
    var identifier: String?
    var submitLabel: SubmitLabel = .search
    var onSubmit: (() -> Void)?

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            if let label {
                Text(verbatim: label)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .padding(.horizontal, 20)
                    .padding(.bottom, 6)
            }
            HStack(spacing: 12) {
                if let prefix {
                    Text(verbatim: prefix)
                        .font(theme.font(.lg))
                        .foregroundColor(theme.colors.text)
                        .fixedSize()
                    Rectangle().fill(theme.colors.separator).frame(width: 1, height: 26)
                }
                input
                if let suffix {
                    Text(verbatim: suffix)
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.textTertiary)
                        .fixedSize()
                }
            }
            .padding(.horizontal, 16)
            .frame(minHeight: 48)
            .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
            .padding(.horizontal, 16)
            if let message = error ?? hint {
                Text(verbatim: message)
                    .font(theme.font(.sm))
                    .foregroundColor(error != nil ? theme.colors.danger : theme.colors.textSecondary)
                    .lineSpacing(3)
                    .padding(.horizontal, 20)
                    .padding(.top, 8)
                    .fixedSize(horizontal: false, vertical: true)
                    .accessibilityIdentifier(error != nil ? "\(identifier ?? "field")-error" : "\(identifier ?? "field")-hint")
            }
        }
    }

    @ViewBuilder
    private var input: some View {
        if staticRendering {
            Text(verbatim: text.isEmpty ? placeholder : text)
                .font(theme.font(.lg))
                .foregroundColor(text.isEmpty ? theme.colors.textTertiary : theme.colors.text)
                .lineLimit(1)
                .frame(maxWidth: .infinity, alignment: .leading)
        } else {
            TextField("", text: $text)
                .textFieldStyle(.plain)
                .font(theme.font(.lg))
                .foregroundColor(theme.colors.text)
                .placeholderText(placeholder, show: text.isEmpty, color: theme.colors.textTertiary, font: theme.font(.lg))
                .submitLabel(submitLabel)
                .onSubmit { onSubmit?() }
                #if os(iOS)
                .keyboardType(numeric ? .numberPad : .default)
                .textInputAutocapitalization(.never)
                #endif
                .autocorrectionDisabled()
                .accessibilityLabel(Text(verbatim: label ?? placeholder))
                .accessibilityIdentifier(identifier ?? "v4-field")
        }
    }
}

private extension View {
    func placeholderText(_ text: String, show: Bool, color: Color, font: Font) -> some View {
        overlay(alignment: .leading) {
            if show {
                Text(verbatim: text).font(font).foregroundColor(color).allowsHitTesting(false).lineLimit(1)
            }
        }
    }
}

/// 胶囊小按钮（原型 `.ct-pill`）：32 高，主色浅底主色字；`primary` 为主色底白字。
struct V4Pill: View {
    let title: String
    var primary = false
    var busy = false
    let action: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        Button(action: action) {
            Group {
                if busy {
                    V4Spinner(size: 14)
                } else {
                    Text(verbatim: title).lineLimit(1)
                }
            }
            .font(theme.font(.sm, weight: .semibold))
            .foregroundColor(primary ? .white : theme.accent.accent)
            .padding(.horizontal, 14)
            .frame(height: 32)
            .background(Capsule().fill(primary ? theme.accent.accent : theme.accent.accentSoft))
            .contentShape(Capsule())
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.96))
        .disabled(busy)
        .fixedSize()
    }
}

/// 字母分组头（原型 `.ct-letter`）：分组底色上的次要色字母，深色底 #181818。
struct V4ContactLetterHeader: View {
    let letter: String
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Text(verbatim: letter)
            .font(theme.font(.sm, weight: .semibold))
            .foregroundColor(theme.colors.textSecondary)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(EdgeInsets(top: 6, leading: 16, bottom: 4, trailing: 16))
            .background(theme.isDark ? Color(.sRGB, red: 0x18 / 255, green: 0x18 / 255, blue: 0x18 / 255, opacity: 1) : theme.colors.bgSecondary)
    }
}

/// 联系人行（原型 `contactRow` / `.cell.member`）：头像 42、间距 12、左右 14；标题 600 + 原昵称（备注时），
/// 副标题在线状态（在线为主色）；同组行间分隔线从 66 开始。
struct V4ContactRow<Avatar: View>: View {
    let model: V4ContactRowModel
    var separator = false
    let action: () -> Void
    @ViewBuilder let avatar: () -> Avatar

    @Environment(\.v4Theme) private var theme

    var body: some View {
        Button(action: action) {
            HStack(spacing: 12) {
                avatar()
                VStack(alignment: .leading, spacing: 1) {
                    HStack(alignment: .firstTextBaseline, spacing: 6) {
                        Text(verbatim: model.title)
                            .font(theme.font(.lg, weight: .semibold))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                            .layoutPriority(1)
                        if let original = model.originalName {
                            Text(verbatim: original)
                                .font(theme.font(.sm))
                                .foregroundColor(theme.colors.textSecondary)
                                .lineLimit(1)
                        }
                    }
                    if let status = model.status {
                        Text(verbatim: status)
                            .font(theme.font(.sm))
                            .foregroundColor(model.online ? theme.accent.accent : theme.colors.textSecondary)
                            .lineLimit(1)
                    }
                }
                .padding(.vertical, 8)
                .padding(.trailing, 22)
                .frame(maxWidth: .infinity, minHeight: 52, alignment: .leading)
            }
            .padding(.horizontal, 14)
            .background(theme.surfaces.section)
            .contentShape(Rectangle())
        }
        .buttonStyle(V4RowPressStyle())
        .overlay(alignment: .top) {
            if separator {
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 66)
            }
        }
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("contact-row-\(model.userID)")
    }
}

/// 字母索引条（原型 `.ct-index`）：16 宽、每字母 13 高、10pt 600 主色；没有联系人的字母为三级色。
/// 点按 / 拖动时跳到该字母（没有时跳到其后第一个有联系人的分组），旁边显示 64pt 主色圆形气泡。
struct V4ContactIndexBar: View {
    let available: Set<String>
    let onSelect: (String) -> Void

    @Environment(\.v4Theme) private var theme
    @State private var dragging: String?
    @GestureState private var isDragging = false

    static let letterHeight: CGFloat = 13

    var body: some View {
        let letters = ContactDirectory.indexLetters
        VStack(spacing: 0) {
            ForEach(letters, id: \.self) { letter in
                Text(verbatim: letter)
                    .font(.system(size: 10, weight: .semibold))
                    .foregroundColor(letter == dragging ? .white : (available.contains(letter) ? theme.accent.accent : theme.colors.textTertiary))
                    .frame(width: 16, height: Self.letterHeight)
                    .background(Circle().fill(letter == dragging ? theme.accent.accent : .clear))
            }
        }
        .padding(.vertical, 4)
        .padding(.horizontal, 2)
        .contentShape(Rectangle())
        .gesture(
            DragGesture(minimumDistance: 0)
                .updating($isDragging) { _, state, _ in state = true }
                .onChanged { value in
                    let letter = ContactDirectory.letter(
                        atOffset: value.location.y - 4,
                        totalHeight: Self.letterHeight * CGFloat(letters.count)
                    )
                    if letter != dragging {
                        dragging = letter
                        onSelect(letter)
                    }
                }
                .onEnded { _ in dragging = nil }
        )
        .onChange(of: isDragging) { active in
            // 手势被来电/弹窗打断未走 onEnded 时兜底收起放大字母气泡。
            if !active { dragging = nil }
        }
        // 字母索引条上的拖动归索引，不触发全屏右滑返回。
        .v4ClaimsHorizontalSwipe()
        .overlay(alignment: .trailing) {
            if let dragging {
                Text(verbatim: dragging)
                    .font(.system(size: 30, weight: .semibold))
                    .foregroundColor(.white)
                    .frame(width: 64, height: 64)
                    .background(Circle().fill(theme.accent.accent))
                    .offset(x: -56)
                    .transition(.scale(scale: 0.7).combined(with: .opacity))
                    .allowsHitTesting(false)
            }
        }
        .animation(V4Motion.eased(0.16), value: dragging)
        .accessibilityHidden(true)
        .accessibilityIdentifier("contacts-index-bar")
    }
}

/// 发送好友申请的面板（原型 `addFriendLayer`）：验证消息（最多 80 字，与 v3 一致）+ 取消 / 发送。
struct V4FriendRequestComposer: View {
    let name: String
    @Binding var message: String
    let busy: Bool
    let onCancel: () -> Void
    let onSend: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 14) {
            VStack(spacing: 6) {
                Text(verbatim: RedCodeL10n.string("contacts_add_friend"))
                    .font(theme.font(.lg, weight: .semibold))
                    .foregroundColor(theme.colors.text)
                Text(verbatim: RedCodeL10n.format("v4_contacts_request_to", name))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .multilineTextAlignment(.center)
            }
            V4FormField(
                label: RedCodeL10n.string("contacts_friend_request_message"),
                placeholder: RedCodeL10n.string("contacts_friend_request_message_hint"),
                text: $message,
                suffix: "\(message.count)/\(UserCardController.requestMessageLimit)",
                identifier: "contact-request-input"
            )
            .padding(.horizontal, -16)
            .onChange(of: message) { value in
                if value.count > UserCardController.requestMessageLimit {
                    message = String(value.prefix(UserCardController.requestMessageLimit))
                }
            }
            HStack(spacing: 10) {
                V4Button(RedCodeL10n.string("cancel"), kind: .secondary, size: .alert, action: onCancel)
                V4Button(RedCodeL10n.string("contacts_add_friend_send"), kind: .primary, size: .alert, action: onSend)
                    .disabled(busy)
                    .accessibilityIdentifier("contact-request-send")
            }
        }
        .padding(20)
        .background(V4GlassBackground(RoundedRectangle(cornerRadius: 20, style: .continuous), style: .panel))
        .padding(.horizontal, 10)
        .padding(.bottom, 28)
    }
}
