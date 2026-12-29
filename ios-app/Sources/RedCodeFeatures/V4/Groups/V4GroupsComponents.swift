import SwiftUI
import RedCodeNetworking

// v4 群组模块共用部件（原型 `ui-v4/mobile/pages/groups.css`）：角色 / 禁言标签、成员行、状态条、
// 底部按钮栏、已选成员条、标题 + 副标题、居中头部。

/// 群组页标题（原型 `T(title, sub)`）：单行标题或“标题 + 小字”。
struct V4GroupTitle: View {
    let title: String
    var subtitle: String?
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 1) {
            Text(verbatim: title)
                .font(theme.font(.lg, weight: .semibold))
                .foregroundColor(theme.colors.text)
                .lineLimit(1)
            if let subtitle, !subtitle.isEmpty {
                Text(verbatim: subtitle)
                    .font(theme.font(.xs))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
            }
        }
    }
}

/// 群组子页骨架：分组底色顶栏（返回 + 自定义标题 + 右侧动作）+ 可滚动内容 + 可选底部按钮栏。
struct V4GroupPage<Trailing: View, Content: View, Footer: View>: View {
    let title: String
    var subtitle: String?
    let onBack: () -> Void
    @ViewBuilder let trailing: () -> Trailing
    @ViewBuilder let content: () -> Content
    @ViewBuilder let footer: () -> Footer

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            V4TopBar(
                "",
                style: .grouped,
                leading: {
                    V4BarButton(.back(count: nil), action: onBack).accessibilityIdentifier("v4-groups-back")
                },
                trailing: trailing
            )
            .overlay { V4GroupTitle(title: title, subtitle: subtitle).padding(.horizontal, 116).allowsHitTesting(false) }
            V4ContactsScroll { content() }
            footer()
        }
        .background(theme.surfaces.grouped.ignoresSafeArea())
        .redCodeHidesBottomNavigation()
        .redcodeHidesNavigationBar()
    }
}

extension V4GroupPage where Footer == EmptyView {
    init(
        title: String,
        subtitle: String? = nil,
        onBack: @escaping () -> Void,
        @ViewBuilder trailing: @escaping () -> Trailing,
        @ViewBuilder content: @escaping () -> Content
    ) {
        self.init(title: title, subtitle: subtitle, onBack: onBack, trailing: trailing, content: content, footer: { EmptyView() })
    }
}

/// 底部按钮栏（原型 `.gx-foot`）：上分隔线、10/16/30 内边距、50 高胶囊按钮。
struct V4GroupFooter<Content: View>: View {
    @ViewBuilder let content: () -> Content
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 10) { content() }
            .padding(EdgeInsets(top: 10, leading: 16, bottom: 30, trailing: 16))
            .frame(maxWidth: .infinity)
            .background(theme.isDark ? Color.black : theme.colors.bgSecondary)
            .overlay(alignment: .top) { Rectangle().fill(theme.colors.separator).frame(height: 1) }
    }
}

/// 角色 / 状态小标签（原型 `.gx-tag`）：20 高胶囊、11pt 600。
struct V4GroupTag: View {
    enum Kind { case owner, admin, muted, plain }
    let text: String
    let kind: Kind
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Text(verbatim: text)
            .font(.system(size: 11, weight: .semibold))
            .foregroundColor(foreground)
            .lineLimit(1)
            .padding(.horizontal, 7)
            .frame(height: 20)
            .background(Capsule().fill(background))
            .fixedSize()
    }

    private var foreground: Color {
        switch kind {
        case .owner: theme.accent.accent
        case .admin: theme.colors.success
        case .muted: theme.colors.danger
        case .plain: theme.colors.textSecondary
        }
    }

    private var background: Color {
        switch kind {
        case .owner: theme.accent.accentSoft
        case .admin: theme.colors.online.opacity(0.14)
        case .muted: theme.colors.danger.opacity(0.12)
        case .plain: theme.colors.text.opacity(0.07)
        }
    }

    static func role(_ role: V4GroupRole) -> V4GroupTag? {
        switch role {
        case .owner: V4GroupTag(text: RedCodeL10n.string("v4_groups_role_owner"), kind: .owner)
        case .admin: V4GroupTag(text: RedCodeL10n.string("v4_groups_role_admin"), kind: .admin)
        default: nil
        }
    }
}

/// 成员行（原型 `memberRow`）：前置（复选）+ 头像 42 + 标题（备注时跟原昵称）+ 副标题（@账号）+ 角色 / 禁言标签 + 尾部。
struct V4GroupMemberRow<Avatar: View, Lead: View, Tail: View>: View {
    let model: V4GroupMemberRowModel
    var subtitle: String?
    var showsTags = true
    var separator = false
    var disabledNote: String?
    let action: (() -> Void)?
    @ViewBuilder let avatar: () -> Avatar
    @ViewBuilder let lead: () -> Lead
    @ViewBuilder let tail: () -> Tail

    @Environment(\.v4Theme) private var theme

    var body: some View {
        Group {
            if let action {
                Button(action: action) { row }.buttonStyle(V4RowPressStyle())
            } else {
                row
            }
        }
        .overlay(alignment: .top) {
            if separator {
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 66)
            }
        }
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("group-member-\(model.userID)")
    }

    private var row: some View {
        HStack(spacing: 12) {
            lead()
            avatar()
            VStack(alignment: .leading, spacing: 1) {
                HStack(alignment: .firstTextBaseline, spacing: 6) {
                    Text(verbatim: model.isSelf ? RedCodeL10n.format("v4_groups_member_you", model.title) : model.title)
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
                if let disabledNote {
                    Text(verbatim: disabledNote)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textTertiary)
                        .lineLimit(1)
                } else if let line = subtitle ?? model.handle {
                    Text(verbatim: line)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineLimit(1)
                }
            }
            .frame(maxWidth: .infinity, minHeight: 52, alignment: .leading)
            .padding(.vertical, 6)
            if showsTags {
                if let tag = V4GroupTag.role(model.role) { tag }
                if model.isMuted { V4GroupTag(text: RedCodeL10n.string("v4_groups_tag_muted"), kind: .muted) }
            }
            tail()
        }
        .padding(.horizontal, 14)
        .background(theme.surfaces.section)
        .opacity(disabledNote == nil ? 1 : 0.55)
        .contentShape(Rectangle())
    }
}

extension V4GroupMemberRow where Lead == EmptyView {
    init(
        model: V4GroupMemberRowModel,
        subtitle: String? = nil,
        showsTags: Bool = true,
        separator: Bool = false,
        action: (() -> Void)?,
        @ViewBuilder avatar: @escaping () -> Avatar,
        @ViewBuilder tail: @escaping () -> Tail
    ) {
        self.init(
            model: model, subtitle: subtitle, showsTags: showsTags, separator: separator, disabledNote: nil,
            action: action, avatar: avatar, lead: { EmptyView() }, tail: tail
        )
    }
}

extension V4GroupMemberRow where Lead == EmptyView, Tail == EmptyView {
    init(
        model: V4GroupMemberRowModel,
        subtitle: String? = nil,
        showsTags: Bool = true,
        separator: Bool = false,
        action: (() -> Void)?,
        @ViewBuilder avatar: @escaping () -> Avatar
    ) {
        self.init(
            model: model, subtitle: subtitle, showsTags: showsTags, separator: separator, disabledNote: nil,
            action: action, avatar: avatar, lead: { EmptyView() }, tail: { EmptyView() }
        )
    }
}

/// 状态条（原型 `.gx-status`）：图标 + 粗体标题 + 次要说明，按语气着色。
struct V4GroupStatusBanner: View {
    let tone: V4InviteJoinState.Tone
    let icon: String
    let title: String
    var text: String?
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 12) {
            V4Icon(icon, size: .sm)
            VStack(alignment: .leading, spacing: 2) {
                Text(verbatim: title).font(theme.font(.md, weight: .semibold))
                if let text {
                    Text(verbatim: text)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineSpacing(2)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .foregroundColor(tint)
        .padding(.horizontal, 14)
        .padding(.vertical, 12)
        .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(fill))
        .padding(.horizontal, 16)
        .padding(.bottom, 14)
    }

    private var tint: Color {
        switch tone {
        case .ok: theme.colors.success
        case .info: theme.accent.accent
        case .wait, .warn: theme.nameColor(2)
        case .bad: theme.colors.danger
        }
    }

    private var fill: Color {
        switch tone {
        case .ok: theme.colors.online.opacity(0.13)
        case .info: theme.accent.accentSoft
        case .wait, .warn: theme.nameColor(2).opacity(0.13)
        case .bad: theme.colors.danger.opacity(0.11)
        }
    }
}

/// 居中头部（原型 `.profile-hero`）：大头像、标题、小字。
struct V4GroupHero<Avatar: View>: View {
    let title: String
    var subtitle: String?
    @ViewBuilder let avatar: () -> Avatar
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 4) {
            avatar()
            Text(verbatim: title)
                .font(theme.font(V4Tokens.FontSize.xxl, weight: .semibold))
                .foregroundColor(theme.colors.text)
                .multilineTextAlignment(.center)
                .lineLimit(2)
                .padding(.top, 8)
                .accessibilityIdentifier("group-hero-name")
            if let subtitle {
                Text(verbatim: subtitle)
                    .font(theme.font(.md))
                    .foregroundColor(theme.colors.textSecondary)
            }
        }
        .frame(maxWidth: .infinity)
        .padding(EdgeInsets(top: 8, leading: 16, bottom: 18, trailing: 16))
    }
}

/// 管理页头部（原型 `.gx-mhead`）：头像 56 + 名称 + 小字。
struct V4GroupManageHead<Avatar: View>: View {
    let title: String
    let subtitle: String
    @ViewBuilder let avatar: () -> Avatar
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 12) {
            avatar()
            VStack(alignment: .leading, spacing: 2) {
                Text(verbatim: title).font(theme.font(.lg, weight: .semibold)).foregroundColor(theme.colors.text).lineLimit(1)
                Text(verbatim: subtitle).font(theme.font(.sm)).foregroundColor(theme.colors.textSecondary).lineLimit(1)
            }
            Spacer(minLength: 0)
        }
        .padding(EdgeInsets(top: 6, leading: 32, bottom: 14, trailing: 32))
    }
}

/// 快捷操作格（原型 `.quick-actions button`）：58 高圆角 12 白底主色图标 + 文字。
struct V4GroupQuickAction: View {
    let icon: String
    let title: String
    let identifier: String
    let action: () -> Void
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Button(action: action) {
            VStack(spacing: 4) {
                V4Icon(icon, size: .md)
                Text(verbatim: title).font(theme.font(.xs)).lineLimit(1)
            }
            .foregroundColor(theme.accent.accent)
            .frame(maxWidth: .infinity, minHeight: 58)
            .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
            .contentShape(Rectangle())
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.97))
        .accessibilityIdentifier(identifier)
    }
}

/// 已选成员条（原型 `.gx-strip`）：横向头像 48 + 名字 + 右上角移除圆钮；为空时显示占位文字。
struct V4GroupPickChip: Identifiable, Equatable {
    let id: String
    let name: String
}

struct V4GroupPickStrip<Avatar: View>: View {
    let chips: [V4GroupPickChip]
    let placeholder: String
    let onRemove: (String) -> Void
    @ViewBuilder let avatar: (V4GroupPickChip) -> Avatar
    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        Group {
            if chips.isEmpty {
                Text(verbatim: placeholder)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textTertiary)
                    .frame(maxWidth: .infinity, minHeight: 44)
                    .padding(.horizontal, 12)
            } else if staticRendering {
                chipRow.frame(maxWidth: .infinity, alignment: .leading).frame(minHeight: 88)
            } else {
                ScrollView(.horizontal, showsIndicators: false) { chipRow }
                    .frame(minHeight: 88)
            }
        }
        .background(theme.colors.bg)
    }

    private var chipRow: some View {
                    HStack(spacing: 4) {
                        ForEach(chips) { chip in
                            Button { onRemove(chip.id) } label: {
                                VStack(spacing: 4) {
                                    avatar(chip)
                                    Text(verbatim: chip.name)
                                        .font(theme.font(.xs))
                                        .foregroundColor(theme.colors.textSecondary)
                                        .lineLimit(1)
                                }
                                .frame(width: 64)
                                .overlay(alignment: .topTrailing) {
                                    V4Icon("close", points: 11)
                                        .foregroundColor(.white)
                                        .frame(width: 20, height: 20)
                                        .background(Circle().fill(theme.colors.textTertiary))
                                        .overlay(Circle().stroke(theme.colors.bg, lineWidth: 2))
                                        .offset(x: -6)
                                }
                            }
                            .buttonStyle(.plain)
                            .accessibilityLabel(Text(verbatim: chip.name))
                        }
                    }
                    .padding(.horizontal, 12)
                    .padding(.vertical, 8)
    }
}

/// 链接 / 文字一行（原型 `.cell.plain` + `small` 标签在下）：正文 + 小字说明，可选尾部按钮。
struct V4GroupInfoCell<Trailing: View>: View {
    let text: String
    let caption: String
    var placeholder = false
    var lineLimit: Int? = nil
    var separator = false
    var accent = false
    let action: (() -> Void)?
    @ViewBuilder let trailing: () -> Trailing
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Group {
            if let action {
                Button(action: action) { row }.buttonStyle(V4RowPressStyle())
            } else {
                row
            }
        }
        .overlay(alignment: .top) {
            if separator { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 14) }
        }
    }

    private var row: some View {
        HStack(spacing: 10) {
            VStack(alignment: .leading, spacing: 2) {
                Text(verbatim: text)
                    .font(theme.font(.md, weight: accent ? .medium : .regular))
                    .foregroundColor(placeholder ? theme.colors.textTertiary : (accent ? theme.accent.link : theme.colors.text))
                    .lineLimit(lineLimit)
                    .fixedSize(horizontal: false, vertical: true)
                Text(verbatim: caption)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            trailing()
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
        .contentShape(Rectangle())
    }
}

/// 圆形小图标按钮（原型 `.gx-ibtn`）：36 圆、主色图标。
struct V4GroupIconButton: View {
    let icon: String
    let label: String
    let action: () -> Void
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Button(action: action) {
            V4Icon(icon, size: .sm)
                .foregroundColor(theme.accent.accent)
                .frame(width: 36, height: 36)
                .contentShape(Circle())
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.9))
        .accessibilityLabel(Text(verbatim: label))
    }
}

/// 页面内红字错误。
struct V4GroupErrorText: View {
    let text: String
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Text(verbatim: text)
            .font(theme.font(.sm))
            .foregroundColor(theme.colors.danger)
            .multilineTextAlignment(.center)
            .frame(maxWidth: .infinity)
            .padding(.horizontal, 32)
            .padding(.bottom, 12)
            .accessibilityIdentifier("v4-groups-error")
    }
}

/// 骨架行（原型 `skeleton`）：加载态占位。
struct V4GroupSkeleton: View {
    var rows = 6
    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4Section {
            ForEach(0..<rows, id: \.self) { _ in
                HStack(spacing: 12) {
                    Circle().fill(theme.colors.text.opacity(0.08)).frame(width: 42, height: 42)
                    VStack(alignment: .leading, spacing: 6) {
                        Capsule().fill(theme.colors.text.opacity(0.08)).frame(width: 140, height: 10)
                        Capsule().fill(theme.colors.text.opacity(0.06)).frame(width: 210, height: 10)
                    }
                    Spacer(minLength: 0)
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 8)
            }
        }
        .accessibilityIdentifier("v4-groups-loading")
    }
}
