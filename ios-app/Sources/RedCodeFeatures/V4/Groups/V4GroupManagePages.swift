import SwiftUI
import RedCodeNetworking

// v4 群管理子页显示部件（011 T031 第 7 项，原型 `ui-v4/mobile/pages/groups.js`）：
// 公告 `viewAnnouncement`、群规则 `viewRules`、管理员 `viewAdmins`、禁言 `viewMutes`、操作日志 `viewLogs`、
// 邀请审批 `viewRequests(apv)`、群邀请 `viewInvitations` / `viewInvitation`。
// 只负责画面；数据与动作由 `V4GroupManageContainers.swift` 的容器从现有控制器装配，便于 ImageRenderer 离屏快照。

// MARK: - 通用小部件

/// 多行输入框（原型 `K.field({ multiline })`）：圆角 12 卡片、右下角计数；离屏快照时画静态文字。
struct V4GroupTextArea: View {
    let placeholder: String
    @Binding var text: String
    var limit: Int?
    var minHeight: CGFloat = 132
    var identifier: String?

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        VStack(alignment: .trailing, spacing: 4) {
            ZStack(alignment: .topLeading) {
                if staticRendering {
                    Text(verbatim: text)
                        .font(theme.font(.lg))
                        .foregroundColor(theme.colors.text)
                        .lineSpacing(3)
                        .frame(maxWidth: .infinity, alignment: .topLeading)
                        .fixedSize(horizontal: false, vertical: true)
                } else {
                    TextEditor(text: $text)
                        .font(theme.font(.lg))
                        .foregroundColor(theme.colors.text)
                        .v4ClearTextEditorBackground()
                        .padding(.horizontal, -5)
                        .padding(.vertical, -8)
                        .accessibilityIdentifier(identifier ?? "v4-text-area")
                }
                if text.isEmpty {
                    Text(verbatim: placeholder)
                        .font(theme.font(.lg))
                        .foregroundColor(theme.colors.textTertiary)
                        .allowsHitTesting(false)
                }
            }
            .frame(maxWidth: .infinity, minHeight: minHeight, alignment: .topLeading)
            if let limit {
                Text(verbatim: "\(text.count)/\(limit)")
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textTertiary)
            }
        }
        .padding(EdgeInsets(top: 12, leading: 16, bottom: 10, trailing: 16))
        .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
        .padding(.horizontal, 16)
    }
}

private extension View {
    @ViewBuilder
    func v4ClearTextEditorBackground() -> some View {
        if #available(iOS 16.0, macOS 13.0, *) {
            scrollContentBackground(.hidden)
        } else {
            self
        }
    }
}

/// 卡片（原型 `.section`）：白底圆角 12、左右 16、下距 12。
struct V4GroupCard<Content: View>: View {
    @ViewBuilder let content: () -> Content
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: 0) { content() }
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(theme.surfaces.section)
            .clipShape(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous))
            .padding(.horizontal, 16)
            .padding(.bottom, 12)
    }
}

/// 分组标题 / 说明（原型 `.section-title` / `.section-foot`），用于不在 `V4Section` 里的卡片列表。
struct V4GroupSectionTitle: View {
    let text: String
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Text(verbatim: text.uppercased())
            .font(theme.font(.sm))
            .foregroundColor(theme.colors.textSecondary)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(EdgeInsets(top: 14, leading: 32, bottom: 6, trailing: 32))
    }
}

struct V4GroupFootnote: View {
    let text: String
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Text(verbatim: text)
            .font(theme.font(.xs))
            .foregroundColor(theme.colors.textSecondary)
            .lineSpacing(3)
            .fixedSize(horizontal: false, vertical: true)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(EdgeInsets(top: 0, leading: 32, bottom: 14, trailing: 32))
    }
}

/// 留言气泡（原型 `.gx-req-msg`）：左上小圆角，浅底。
struct V4GroupMessageBubble: View {
    let text: String
    var leading: CGFloat = 68
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Text(verbatim: text)
            .font(theme.font(.md))
            .foregroundColor(theme.colors.text)
            .fixedSize(horizontal: false, vertical: true)
            .padding(.horizontal, 12)
            .padding(.vertical, 8)
            .background(UnevenRoundedRectangleShape(topLeading: 4, rest: 14).fill(theme.colors.bgSecondary))
            .padding(.leading, leading)
            .padding(.trailing, 14)
            .padding(.bottom, 10)
    }
}

/// “X 邀请…”一行（原型 `.gx-req-by`）：20 头像 + 粗体名字 + 说明 + 右侧时间。
struct V4GroupByLine<Avatar: View>: View {
    let name: String
    let text: String
    var time: String?
    @ViewBuilder let avatar: () -> Avatar
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 8) {
            avatar()
            (Text(verbatim: name).fontWeight(.semibold).foregroundColor(theme.colors.text)
                + Text(verbatim: " \(text)").foregroundColor(theme.colors.textSecondary))
                .font(theme.font(.sm))
                .lineLimit(1)
            Spacer(minLength: 8)
            if let time, !time.isEmpty {
                Text(verbatim: time).font(theme.font(.xs)).foregroundColor(theme.colors.textSecondary)
            }
        }
        .padding(EdgeInsets(top: 10, leading: 14, bottom: 2, trailing: 14))
    }
}

/// 处理结果一行（原型 `.gx-req-st`）：勾 / 叉 + 状态文字。
struct V4GroupResultLine: View {
    let approved: Bool
    let text: String
    var leading: CGFloat = 68
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 4) {
            V4Icon(approved ? "check" : "close", size: .xs)
            Text(verbatim: text).lineLimit(2)
        }
        .font(theme.font(.sm, weight: .semibold))
        .foregroundColor(approved ? theme.colors.success : theme.colors.textSecondary)
        .padding(.leading, leading)
        .padding(.trailing, 14)
        .padding(.bottom, 12)
    }
}

/// 同意 / 拒绝按钮行（原型 `.gx-req-act`）。
struct V4GroupDecisionButtons: View {
    let rejectTitle: String
    let approveTitle: String
    var leading: CGFloat = 68
    let busy: Bool
    let onReject: () -> Void
    let onApprove: () -> Void
    var rejectIdentifier: String?
    var approveIdentifier: String?

    var body: some View {
        HStack(spacing: 8) {
            V4Button(rejectTitle, kind: .ghost, size: .alert, action: onReject)
                .accessibilityIdentifier(rejectIdentifier ?? "v4-group-reject")
            V4Button(approveTitle, size: .alert, action: onApprove)
                .accessibilityIdentifier(approveIdentifier ?? "v4-group-approve")
        }
        .disabled(busy)
        .padding(.leading, leading)
        .padding(.trailing, 14)
        .padding(.bottom, 12)
    }
}

// MARK: - 群公告

struct V4GroupAnnouncementModel: Equatable {
    /// 当前公告正文；nil 表示没有公告。
    var text: String?
    /// “发布人 · 时间”。
    var meta: String?
    var authorID: String?
    var authorName: String?
    var canEdit: Bool
}

struct V4GroupAnnouncementContent: View {
    struct Actions {
        var back: () -> Void = {}
        var edit: () -> Void = {}
        var publish: () -> Void = {}
        var delete: () -> Void = {}
    }

    let model: V4GroupAnnouncementModel
    let editing: Bool
    @Binding var draft: String
    let isSaving: Bool
    let errorMessage: String?
    let actions: Actions
    let avatars: V4GroupAvatars

    @Environment(\.v4Theme) private var theme

    private var canPublish: Bool { !isSaving && !draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }

    var body: some View {
        if editing {
            V4GroupPage(
                title: RedCodeL10n.string(model.text == nil ? "v4_gm_announcement_new_title" : "v4_gm_announcement_edit_title"),
                onBack: actions.back
            ) {
                V4BarButton(.text(RedCodeL10n.string("v4_gm_publish")), action: actions.publish)
                    .disabled(!canPublish)
                    .opacity(canPublish ? 1 : 0.4)
                    .accessibilityIdentifier("v4-group-announcement-publish")
            } content: {
                Color.clear.frame(height: 8)
                V4GroupTextArea(
                    placeholder: RedCodeL10n.string("group_announcement_placeholder"),
                    text: $draft, limit: GroupPresentation.announcementMaxLength, minHeight: 170,
                    identifier: "v4-group-announcement-input"
                )
                .padding(.bottom, 14)
                if let errorMessage { V4GroupErrorText(text: errorMessage) }
                if model.text != nil {
                    V4Section {
                        V4SettingsRow(RedCodeL10n.string("group_delete_announcement"), tone: .danger, centered: true, action: actions.delete)
                            .accessibilityIdentifier("v4-group-announcement-delete")
                    }
                    .disabled(isSaving)
                }
            }
        } else {
            V4GroupPage(title: RedCodeL10n.string("group_announcement"), onBack: actions.back) {
                if model.canEdit, model.text != nil {
                    V4BarButton(.text(RedCodeL10n.string("group_edit")), action: actions.edit)
                        .accessibilityIdentifier("v4-group-announcement-edit")
                }
            } content: {
                if let errorMessage { V4GroupErrorText(text: errorMessage) }
                if let text = model.text {
                    V4GroupCard {
                        HStack(spacing: 6) {
                            V4Icon("megaphone", size: .sm)
                            Text(verbatim: RedCodeL10n.string("v4_gm_announcement_current"))
                                .font(theme.font(.sm, weight: .semibold))
                        }
                        .foregroundColor(theme.accent.accent)
                        .padding(EdgeInsets(top: 14, leading: 16, bottom: 8, trailing: 16))
                        Text(verbatim: text)
                            .font(theme.font(.md))
                            .foregroundColor(theme.colors.text)
                            .lineSpacing(4)
                            .fixedSize(horizontal: false, vertical: true)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, 16)
                            .accessibilityIdentifier("v4-group-announcement-text")
                        if let meta = model.meta, !meta.isEmpty {
                            HStack(spacing: 8) {
                                if let authorID = model.authorID {
                                    avatars.user(authorID, model.authorName ?? meta, size: 24)
                                }
                                Text(verbatim: meta).font(theme.font(.xs)).foregroundColor(theme.colors.textSecondary)
                            }
                            .padding(EdgeInsets(top: 10, leading: 16, bottom: 14, trailing: 16))
                        } else {
                            Color.clear.frame(height: 14)
                        }
                    }
                    .padding(.top, 6)
                } else {
                    V4EmptyState(
                        icon: "megaphone",
                        title: RedCodeL10n.string("group_no_announcement"),
                        message: RedCodeL10n.string(model.canEdit ? "v4_gm_announcement_empty_admin" : "v4_gm_announcement_empty_member"),
                        actionTitle: model.canEdit ? RedCodeL10n.string("v4_groups_publish_announcement") : nil,
                        action: model.canEdit ? actions.edit : nil
                    )
                }
            }
        }
    }
}

// MARK: - 群规则

struct V4GroupRulesContent: View {
    struct Actions {
        var back: () -> Void = {}
        var startEditing: () -> Void = {}
        var add: () -> Void = {}
        var editRule: (V4GroupRuleItem) -> Void = { _ in }
        var toggle: (V4GroupRuleItem) -> Void = { _ in }
        var delete: (V4GroupRuleItem) -> Void = { _ in }
        var move: (V4GroupRuleItem, Int) -> Void = { _, _ in }
        var submit: () -> Void = {}
        var cancelForm: () -> Void = {}
    }

    let rules: [V4GroupRuleItem]
    let canManage: Bool
    let editing: Bool
    let form: V4GroupRuleFormMode?
    @Binding var formTitle: String
    @Binding var formContent: String
    let isSaving: Bool
    let errorMessage: String?
    let actions: Actions

    @Environment(\.v4Theme) private var theme

    var body: some View {
        if editing && canManage {
            V4GroupPage(title: RedCodeL10n.string("v4_gm_rules_edit_title"), onBack: actions.back) {
                EmptyView()
            } content: {
                if let errorMessage { V4GroupErrorText(text: errorMessage) }
                if let form { formSection(form) }
                ForEach(Array(rules.enumerated()), id: \.element.id) { index, rule in
                    editableRule(rule, index: index)
                }
                if form == nil {
                    V4Section(footer: RedCodeL10n.string("v4_gm_rules_edit_foot")) {
                        V4SettingsRow(RedCodeL10n.string("group_add_rule"), leading: .icon("plus"), tone: .accent, action: actions.add)
                            .accessibilityIdentifier("v4-group-rule-add")
                    }
                }
            }
        } else {
            V4GroupPage(
                title: RedCodeL10n.string("group_rules"),
                subtitle: rules.isEmpty ? nil : RedCodeL10n.format("group_rule_count", rules.count),
                onBack: actions.back
            ) {
                if canManage, !rules.isEmpty {
                    V4BarButton(.text(RedCodeL10n.string("group_edit")), action: actions.startEditing)
                        .accessibilityIdentifier("v4-group-rules-edit")
                }
            } content: {
                if let errorMessage { V4GroupErrorText(text: errorMessage) }
                if rules.isEmpty {
                    V4EmptyState(
                        icon: "rules",
                        title: RedCodeL10n.string("group_no_rules"),
                        message: RedCodeL10n.string(canManage ? "v4_gm_rules_empty_admin" : "v4_gm_rules_empty_member"),
                        actionTitle: canManage ? RedCodeL10n.string("group_add_rule") : nil,
                        action: canManage ? actions.add : nil
                    )
                } else {
                    V4Section(footer: RedCodeL10n.string("group_rules_footer")) {
                        ForEach(Array(rules.enumerated()), id: \.element.id) { index, rule in
                            ruleRow(rule, index: index)
                                .overlay(alignment: .top) {
                                    if index > 0 { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 52) }
                                }
                        }
                    }
                    .padding(.top, 6)
                }
            }
        }
    }

    private func ruleRow(_ rule: V4GroupRuleItem, index: Int) -> some View {
        HStack(alignment: .top, spacing: 12) {
            Text(verbatim: "\(index + 1)")
                .font(theme.font(.sm, weight: .bold))
                .foregroundColor(theme.accent.accent)
                .frame(width: 26, height: 26)
                .background(Circle().fill(theme.accent.accentSoft))
            VStack(alignment: .leading, spacing: 3) {
                HStack(spacing: 6) {
                    Text(verbatim: rule.title)
                        .font(theme.font(.md, weight: .semibold))
                        .foregroundColor(theme.colors.text)
                        .fixedSize(horizontal: false, vertical: true)
                    if canManage && !rule.isActive {
                        V4GroupTag(text: RedCodeL10n.string("group_disabled"), kind: .plain)
                    }
                }
                if !rule.content.isEmpty {
                    Text(verbatim: rule.content)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineSpacing(2)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .padding(EdgeInsets(top: 12, leading: 14, bottom: 12, trailing: 14))
        .opacity(rule.isActive ? 1 : 0.6)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("v4-group-rule-\(rule.id)")
    }

    private func editableRule(_ rule: V4GroupRuleItem, index: Int) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack {
                Text(verbatim: RedCodeL10n.format("v4_gm_rule_number", index + 1).uppercased())
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                Spacer()
                Button { actions.delete(rule) } label: {
                    Text(verbatim: RedCodeL10n.string("delete")).font(theme.font(.sm, weight: .semibold)).foregroundColor(theme.colors.danger)
                }
                .buttonStyle(.plain)
                .disabled(isSaving)
                .accessibilityIdentifier("v4-group-rule-delete-\(rule.id)")
            }
            .padding(EdgeInsets(top: 14, leading: 32, bottom: 6, trailing: 32))
            V4GroupCard {
                ruleRow(rule, index: index)
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 14)
                HStack(spacing: 8) {
                    V4Pill(title: RedCodeL10n.string("group_edit")) { actions.editRule(rule) }
                    V4Pill(title: RedCodeL10n.string(rule.isActive ? "group_disable" : "group_rule_enable")) { actions.toggle(rule) }
                    Spacer(minLength: 0)
                    V4GroupIconButton(icon: "arrow_up", label: RedCodeL10n.string("group_rule_move_up")) { actions.move(rule, -1) }
                        .disabled(!V4GroupRuleRules.canMoveUp(index: index))
                        .opacity(V4GroupRuleRules.canMoveUp(index: index) ? 1 : 0.35)
                    V4GroupIconButton(icon: "arrow_up", label: RedCodeL10n.string("group_rule_move_down")) { actions.move(rule, 1) }
                        .rotationEffect(.degrees(180))
                        .disabled(!V4GroupRuleRules.canMoveDown(index: index, count: rules.count))
                        .opacity(V4GroupRuleRules.canMoveDown(index: index, count: rules.count) ? 1 : 0.35)
                }
                .disabled(isSaving)
                .padding(.horizontal, 12)
                .padding(.vertical, 8)
            }
        }
    }

    private func formSection(_ mode: V4GroupRuleFormMode) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            V4GroupSectionTitle(text: RedCodeL10n.string(mode == .new ? "v4_gm_rule_new" : "v4_gm_rule_editing"))
            V4FormField(placeholder: RedCodeL10n.string("group_rule_title"), text: $formTitle, identifier: "v4-group-rule-title")
                .padding(.bottom, 10)
            V4GroupTextArea(placeholder: RedCodeL10n.string("group_rule_content"), text: $formContent, minHeight: 88, identifier: "v4-group-rule-content")
                .padding(.bottom, 12)
            HStack(spacing: 8) {
                V4Button(RedCodeL10n.string("cancel"), kind: .ghost, size: .alert, action: actions.cancelForm)
                    .accessibilityIdentifier("v4-group-rule-cancel")
                V4Button(RedCodeL10n.string(mode == .new ? "group_add_rule" : "save"), size: .alert, action: actions.submit)
                    .disabled(!V4GroupRuleRules.canSubmit(title: formTitle, content: formContent, isSaving: isSaving))
                    .accessibilityIdentifier("v4-group-rule-submit")
            }
            .padding(.horizontal, 16)
            .padding(.bottom, 6)
        }
    }
}

// MARK: - 管理员

struct V4GroupAdminsContent: View {
    struct Actions {
        var back: () -> Void = {}
        var add: () -> Void = {}
        var open: (V4GroupMemberRowModel) -> Void = { _ in }
        var appoint: (V4GroupMemberRowModel) -> Void = { _ in }
    }

    let owner: V4GroupMemberRowModel?
    let admins: [V4GroupMemberRowModel]
    let candidates: [V4GroupMemberRowModel]
    /// true 时显示“选择成员”页（原型 `admins/add`）。
    let picking: Bool
    let canAppoint: Bool
    let isSaving: Bool
    let errorMessage: String?
    let actions: Actions
    let avatars: V4GroupAvatars

    var body: some View {
        if picking {
            V4GroupPage(title: RedCodeL10n.string("v4_gm_admins_add"), onBack: actions.back) { EmptyView() } content: {
                if let errorMessage { V4GroupErrorText(text: errorMessage) }
                if candidates.isEmpty {
                    V4EmptyState(icon: "users", title: RedCodeL10n.string("v4_gm_admins_no_candidates"))
                } else {
                    V4Section(RedCodeL10n.string("v4_gm_pick_member"), footer: RedCodeL10n.string("v4_gm_admins_pick_foot")) {
                        ForEach(Array(candidates.enumerated()), id: \.element.id) { index, row in
                            V4GroupMemberRow(model: row, separator: index > 0, action: { actions.appoint(row) }) {
                                avatars.user(row.userID, row.title, size: 42)
                            } tail: {
                                V4Pill(title: RedCodeL10n.string("group_appoint"), primary: true, busy: false) { actions.appoint(row) }
                                    .disabled(isSaving)
                            }
                        }
                    }
                }
            }
        } else {
            let staff = (owner.map { [$0] } ?? []) + admins
            V4GroupPage(
                title: RedCodeL10n.string("v4_gm_admins_title"),
                subtitle: RedCodeL10n.format("v4_gm_people_count", staff.count),
                onBack: actions.back
            ) { EmptyView() } content: {
                if let errorMessage { V4GroupErrorText(text: errorMessage) }
                V4Section(footer: RedCodeL10n.string("group_admins_notice")) {
                    if canAppoint {
                        V4SettingsRow(RedCodeL10n.string("v4_gm_admins_add"), leading: .icon("user_plus"), tone: .accent, action: actions.add)
                            .accessibilityIdentifier("v4-group-admins-add")
                    }
                    ForEach(Array(staff.enumerated()), id: \.element.id) { index, row in
                        V4GroupMemberRow(
                            model: row,
                            separator: canAppoint || index > 0,
                            action: canAppoint && row.role == .admin ? { actions.open(row) } : nil
                        ) {
                            avatars.user(row.userID, row.title, size: 42)
                        } tail: {
                            if canAppoint && row.role == .admin {
                                V4Icon("next", size: .xs).foregroundColor(Color.secondary.opacity(0.6))
                            }
                        }
                    }
                    if admins.isEmpty {
                        V4SettingsRow(RedCodeL10n.string("group_no_admins"), separator: true)
                    }
                }
                .padding(.top, 6)
            }
        }
    }
}

// MARK: - 禁言

struct V4GroupMutesContent: View {
    struct Actions {
        var back: () -> Void = {}
        var toggleMuteAll: () -> Void = {}
        var add: () -> Void = {}
        var unmute: (V4GroupMuteItem) -> Void = { _ in }
        var pick: (V4GroupMemberRowModel) -> Void = { _ in }
    }

    let muteAll: Bool
    let canMute: Bool
    let muted: [V4GroupMuteItem]
    let candidates: [V4GroupMemberRowModel]
    let picking: Bool
    let isSaving: Bool
    let errorMessage: String?
    let actions: Actions
    let avatars: V4GroupAvatars

    @Environment(\.v4Theme) private var theme

    var body: some View {
        if picking {
            V4GroupPage(title: RedCodeL10n.string("group_mute_member"), onBack: actions.back) { EmptyView() } content: {
                if let errorMessage { V4GroupErrorText(text: errorMessage) }
                if candidates.isEmpty {
                    V4EmptyState(icon: "users", title: RedCodeL10n.string("v4_gm_mutes_no_candidates"))
                } else {
                    V4Section(RedCodeL10n.string("v4_gm_pick_member"), footer: RedCodeL10n.string("group_mute_notice")) {
                        ForEach(Array(candidates.enumerated()), id: \.element.id) { index, row in
                            V4GroupMemberRow(model: row, separator: index > 0, action: { actions.pick(row) }) {
                                avatars.user(row.userID, row.title, size: 42)
                            }
                        }
                    }
                }
            }
        } else {
            V4GroupPage(title: RedCodeL10n.string("v4_gm_mutes_title"), onBack: actions.back) { EmptyView() } content: {
                if let errorMessage { V4GroupErrorText(text: errorMessage) }
                V4Section(footer: RedCodeL10n.string("group_mute_all_members_description")) {
                    V4SettingsRow(
                        RedCodeL10n.string("group_mute_all_members"),
                        leading: .tinted("mic_off", .red),
                        trailing: .toggle(Binding(get: { muteAll }, set: { _ in actions.toggleMuteAll() }))
                    )
                    .disabled(!canMute || isSaving)
                    .accessibilityIdentifier("v4-group-mute-all")
                }
                .padding(.top, 6)
                V4Section(RedCodeL10n.format("group_muted_member_count", muted.count)) {
                    if canMute {
                        V4SettingsRow(RedCodeL10n.string("v4_gm_mutes_add"), leading: .icon("plus"), tone: .accent, action: actions.add)
                            .accessibilityIdentifier("v4-group-mute-add")
                    }
                    if muted.isEmpty {
                        HStack(spacing: 8) {
                            V4Icon("mic", size: .sm)
                            Text(verbatim: RedCodeL10n.string("group_no_muted_members")).font(theme.font(.md))
                        }
                        .foregroundColor(theme.colors.textTertiary)
                        .frame(maxWidth: .infinity, minHeight: 64)
                        .overlay(alignment: .top) {
                            if canMute { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 14) }
                        }
                    }
                    ForEach(Array(muted.enumerated()), id: \.element.id) { index, item in
                        V4GroupMemberRow(model: item.row, subtitle: item.detail, showsTags: false, separator: canMute || index > 0, action: nil) {
                            avatars.user(item.row.userID, item.row.title, size: 42)
                        } tail: {
                            if canMute {
                                V4Pill(title: RedCodeL10n.string("v4_gm_unmute_short")) { actions.unmute(item) }
                                    .disabled(isSaving)
                                    .accessibilityIdentifier("v4-group-unmute-\(item.row.userID)")
                            }
                        }
                    }
                }
            }
        }
    }
}

// MARK: - 操作日志

struct V4GroupLogsContent: View {
    struct Actions {
        var back: () -> Void = {}
        var retry: () -> Void = {}
        var loadMore: () -> Void = {}
    }

    let items: [V4GroupLogItem]
    @Binding var filter: V4GroupLogFilter
    let phase: V4GroupLogsPhase
    let hasMore: Bool
    let isLoadingMore: Bool
    /// 已有数据时的加载更多失败提示。
    let errorMessage: String?
    let actions: Actions

    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4GroupPage(title: RedCodeL10n.string("v4_gm_logs_title"), onBack: actions.back) { EmptyView() } content: {
            V4SegmentedControl(
                V4GroupLogFilter.allCases.map { V4SegmentItem(id: $0, title: RedCodeL10n.string($0.titleKey)) },
                selection: $filter
            )
            .padding(.horizontal, 16)
            .padding(.bottom, 6)
            .accessibilityIdentifier("v4-group-logs-filter")
            switch phase {
            case .loading:
                V4GroupSkeleton(rows: 6).padding(.top, 8)
            case let .failed(message):
                V4EmptyState(
                    icon: "alert", title: RedCodeL10n.string("v4_gm_logs_error"), message: message,
                    actionTitle: RedCodeL10n.string("group_retry"), tone: .error, action: actions.retry
                )
            case .loaded:
                loaded
            }
        }
    }

    @ViewBuilder
    private var loaded: some View {
        let days = V4GroupLogPresentation.days(items, filter: filter)
        if days.isEmpty {
            V4EmptyState(
                icon: "history",
                title: RedCodeL10n.string(items.isEmpty ? "group_no_operation_logs" : "v4_gm_logs_filter_empty"),
                message: RedCodeL10n.string(items.isEmpty ? "v4_gm_logs_empty_text" : "v4_gm_logs_filter_empty_text")
            )
        } else {
            ForEach(days) { day in
                V4Section(day.title) {
                    ForEach(Array(day.items.enumerated()), id: \.element.id) { index, item in
                        logRow(item)
                            .overlay(alignment: .top) {
                                if index > 0 { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 56) }
                            }
                    }
                }
            }
            if let errorMessage { V4GroupErrorText(text: errorMessage) }
            if hasMore {
                Button(action: actions.loadMore) {
                    Group {
                        if isLoadingMore {
                            V4Spinner(size: 18)
                        } else {
                            Text(verbatim: RedCodeL10n.string(errorMessage != nil ? "group_retry" : "group_load_more"))
                                .font(theme.font(.md, weight: .medium))
                                .foregroundColor(theme.accent.accent)
                        }
                    }
                    .frame(maxWidth: .infinity, minHeight: 44)
                }
                .buttonStyle(.plain)
                .disabled(isLoadingMore)
                .accessibilityIdentifier("v4-group-logs-more")
            }
            V4GroupFootnote(text: RedCodeL10n.string("group_logs_notice"))
        }
    }

    private func logRow(_ item: V4GroupLogItem) -> some View {
        HStack(alignment: .top, spacing: 12) {
            V4Icon(item.kind.icon, size: .sm)
                .foregroundColor(.white)
                .frame(width: 30, height: 30)
                .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(item.kind.tint.color))
            VStack(alignment: .leading, spacing: 2) {
                (Text(verbatim: item.actor).fontWeight(.semibold) + Text(verbatim: " \(item.text)"))
                    .font(theme.font(.md))
                    .foregroundColor(theme.colors.text)
                    .fixedSize(horizontal: false, vertical: true)
                if let note = item.note {
                    Text(verbatim: note).font(theme.font(.sm)).foregroundColor(theme.colors.textSecondary)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            Text(verbatim: item.time).font(theme.font(.xs)).foregroundColor(theme.colors.textSecondary)
        }
        .padding(EdgeInsets(top: 11, leading: 14, bottom: 11, trailing: 14))
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("v4-group-log-\(item.id)")
    }
}

// MARK: - 邀请审批

struct V4GroupApprovalsContent: View {
    struct Actions {
        var back: () -> Void = {}
        var approve: (V4GroupApprovalItem) -> Void = { _ in }
        var reject: (V4GroupApprovalItem) -> Void = { _ in }
    }

    let items: [V4GroupApprovalItem]
    @Binding var filter: V4GroupApprovalFilter
    let canReview: Bool
    let isLoading: Bool
    let isSaving: Bool
    let errorMessage: String?
    let actions: Actions
    let avatars: V4GroupAvatars

    @Environment(\.v4Theme) private var theme

    var body: some View {
        let pendingCount = items.filter { $0.status == .pending }.count
        V4GroupPage(
            title: RedCodeL10n.string("v4_gm_approvals_title"),
            subtitle: filter == .pending && pendingCount > 0 ? RedCodeL10n.format("group_invite_approval_pending_count", pendingCount) : nil,
            onBack: actions.back
        ) { EmptyView() } content: {
            V4SegmentedControl(
                V4GroupApprovalFilter.allCases.map { V4SegmentItem(id: $0, title: RedCodeL10n.string($0.titleKey)) },
                selection: $filter
            )
            .padding(.horizontal, 16)
            .padding(.bottom, 6)
            .accessibilityIdentifier("invite-approval-filter")
            Text(verbatim: RedCodeL10n.string("v4_gm_approvals_head"))
                .font(theme.font(.xs))
                .foregroundColor(theme.colors.textSecondary)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(EdgeInsets(top: 4, leading: 32, bottom: 10, trailing: 32))
            if let errorMessage { V4GroupErrorText(text: errorMessage) }
            if items.isEmpty {
                if isLoading {
                    V4GroupSkeleton(rows: 3)
                } else {
                    V4EmptyState(icon: "inbox", title: RedCodeL10n.string("group_no_invite_approvals"))
                }
            } else {
                ForEach(items) { item in card(item) }
            }
        }
    }

    private func card(_ item: V4GroupApprovalItem) -> some View {
        V4GroupCard {
            V4GroupByLine(name: item.inviterName, text: RedCodeL10n.string("v4_gm_invited_to_join"), time: item.time) {
                avatars.user(item.inviterID, item.inviterName, size: 20)
            }
            V4GroupMemberRow(model: item.invitee, showsTags: false, action: nil) {
                avatars.user(item.invitee.userID, item.invitee.title, size: 42)
            }
            if let message = item.message { V4GroupMessageBubble(text: message) }
            switch item.status {
            case .pending where canReview:
                V4GroupDecisionButtons(
                    rejectTitle: RedCodeL10n.string("group_decline"),
                    approveTitle: RedCodeL10n.string("v4_groups_approve"),
                    busy: isSaving,
                    onReject: { actions.reject(item) },
                    onApprove: { actions.approve(item) },
                    rejectIdentifier: "invite-approval-reject-\(item.id)",
                    approveIdentifier: "invite-approval-approve-\(item.id)"
                )
            case .pending:
                V4GroupResultLine(approved: false, text: RedCodeL10n.string("group_invite_approval_pending"))
            case .approved:
                V4GroupResultLine(approved: true, text: RedCodeL10n.string("group_invite_approval_approved"))
            case .rejected:
                V4GroupResultLine(
                    approved: false,
                    text: item.rejectReason.map { "\(RedCodeL10n.string("group_invite_approval_rejected")) · \(RedCodeL10n.format("group_invite_approval_reject_reason", $0))" }
                        ?? RedCodeL10n.string("group_invite_approval_rejected")
                )
            }
        }
        .accessibilityIdentifier("v4-group-approval-\(item.id)")
    }
}

/// 拒绝邀请确认（v4 底部面板）：可选原因（≤200 字），二次确认后提交。
struct V4GroupRejectApprovalSheet: View {
    let inviter: String
    let invitee: String
    let onConfirm: (String?) -> Void
    let onCancel: () -> Void

    @State private var reason = ""
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(verbatim: RedCodeL10n.string("group_invite_approval_reject_title"))
                .font(theme.font(.xl, weight: .bold))
                .foregroundColor(theme.colors.text)
                .padding(EdgeInsets(top: 24, leading: 20, bottom: 8, trailing: 20))
            Text(verbatim: RedCodeL10n.format("group_invite_approval_reject_body", inviter, invitee))
                .font(theme.font(.md))
                .foregroundColor(theme.colors.textSecondary)
                .fixedSize(horizontal: false, vertical: true)
                .padding(EdgeInsets(top: 0, leading: 20, bottom: 16, trailing: 20))
            V4FormField(
                placeholder: RedCodeL10n.string("group_invite_approval_reject_reason_hint"),
                text: $reason,
                suffix: "\(reason.count)/\(GroupPresentation.rejectReasonMaxLength)",
                error: reason.count > GroupPresentation.rejectReasonMaxLength ? RedCodeL10n.string("group_reject_reason_too_long") : nil,
                identifier: "v4-group-reject-reason"
            )
            .padding(.bottom, 20)
            VStack(spacing: 10) {
                V4Button(RedCodeL10n.string("group_invite_approval_reject_confirm"), kind: .danger, size: .large) {
                    onConfirm(reason.groupTrimmedNonEmpty)
                }
                .disabled(reason.count > GroupPresentation.rejectReasonMaxLength)
                V4Button(RedCodeL10n.string("cancel"), kind: .secondary, size: .large, action: onCancel)
            }
            .padding(.horizontal, 16)
            Spacer(minLength: 0)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .background(theme.surfaces.grouped.ignoresSafeArea())
    }
}

// MARK: - 群邀请收件箱

struct V4GroupInvitationsContent: View {
    struct Actions {
        var back: () -> Void = {}
        var open: (V4GroupInvitationItem) -> Void = { _ in }
        var accept: (V4GroupInvitationItem) -> Void = { _ in }
        var decline: (V4GroupInvitationItem) -> Void = { _ in }
        var retry: () -> Void = {}
    }

    let phase: V4GroupInvitationsPhase
    let items: [V4GroupInvitationItem]
    let isSaving: Bool
    let errorMessage: String?
    let actions: Actions
    let avatars: V4GroupAvatars

    var body: some View {
        V4GroupPage(title: RedCodeL10n.string("v4_gm_invitations_title"), onBack: actions.back) { EmptyView() } content: {
            switch phase {
            case .loading:
                V4GroupSkeleton(rows: 3).padding(.top, 8)
                V4GroupSkeleton(rows: 2)
            case let .failed(message):
                V4EmptyState(
                    icon: "alert", title: RedCodeL10n.string("group_invitations_load_failed"), message: message,
                    actionTitle: RedCodeL10n.string("group_reload"), tone: .error, action: actions.retry
                )
            case .loaded:
                if let errorMessage { V4GroupErrorText(text: errorMessage) }
                if items.isEmpty {
                    V4EmptyState(icon: "inbox", title: RedCodeL10n.string("group_no_invitations"), message: RedCodeL10n.string("v4_gm_invitations_empty_text"))
                } else {
                    let sections = V4GroupInvitationSections.split(items)
                    if !sections.pending.isEmpty {
                        V4GroupSectionTitle(text: RedCodeL10n.format("v4_gm_invitations_pending_section", sections.pending.count))
                        ForEach(sections.pending) { card($0) }
                    }
                    if !sections.done.isEmpty {
                        V4GroupSectionTitle(text: RedCodeL10n.string("v4_gm_invitations_done_section"))
                        ForEach(sections.done) { card($0) }
                    }
                    V4GroupFootnote(text: RedCodeL10n.string("group_invitation_detail_notice"))
                }
            }
        }
    }

    private func card(_ item: V4GroupInvitationItem) -> some View {
        V4GroupCard {
            Button { actions.open(item) } label: {
                VStack(alignment: .leading, spacing: 0) {
                    V4GroupByLine(name: item.inviterName, text: RedCodeL10n.string("v4_gm_invited_you"), time: item.time) {
                        avatars.user("inviter-\(item.id)", item.inviterName, size: 20)
                    }
                    V4GroupInvitationGroupLine(item: item, avatars: avatars)
                    if let message = item.message { V4GroupMessageBubble(text: message, leading: 14) }
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(V4RowPressStyle())
            if item.status == .pending {
                V4GroupDecisionButtons(
                    rejectTitle: RedCodeL10n.string("group_decline"),
                    approveTitle: RedCodeL10n.string("group_accept"),
                    leading: 14,
                    busy: isSaving,
                    onReject: { actions.decline(item) },
                    onApprove: { actions.accept(item) },
                    rejectIdentifier: "v4-group-invitation-decline-\(item.id)",
                    approveIdentifier: "v4-group-invitation-accept-\(item.id)"
                )
            }
        }
        .accessibilityIdentifier("v4-group-invitation-\(item.id)")
    }
}

/// 邀请卡片里的群行（原型 `.gx-inv-g`）：群头像 48 + 群名 + 状态标签。
struct V4GroupInvitationGroupLine: View {
    let item: V4GroupInvitationItem
    let avatars: V4GroupAvatars
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 12) {
            avatars.room(item.roomID, item.roomName, objectKey: nil, url: item.roomAvatarURL, size: 48)
            Text(verbatim: item.roomName)
                .font(theme.font(.lg, weight: .semibold))
                .foregroundColor(theme.colors.text)
                .lineLimit(1)
                .frame(maxWidth: .infinity, alignment: .leading)
            V4GroupTag(text: RedCodeL10n.string(item.statusKey), kind: item.tagKind)
        }
        .padding(EdgeInsets(top: 8, leading: 14, bottom: 10, trailing: 14))
    }
}

struct V4GroupInvitationDetailContent: View {
    struct Actions {
        var back: () -> Void = {}
        var accept: () -> Void = {}
        var decline: () -> Void = {}
    }

    let item: V4GroupInvitationItem?
    let isSaving: Bool
    let errorMessage: String?
    let actions: Actions
    let avatars: V4GroupAvatars

    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4GroupPage(title: RedCodeL10n.string("v4_gm_invitation_detail_title"), onBack: actions.back) { EmptyView() } content: {
            if let item {
                VStack(spacing: 8) {
                    V4GroupHero(title: item.roomName) {
                        avatars.room(item.roomID, item.roomName, objectKey: nil, url: item.roomAvatarURL, size: 84)
                    }
                    .padding(.bottom, -10)
                    V4GroupTag(text: RedCodeL10n.string(item.statusKey), kind: item.tagKind)
                }
                .padding(.bottom, 16)
                if let errorMessage { V4GroupErrorText(text: errorMessage) }
                V4Section(RedCodeL10n.string("v4_gm_invited_by_section")) {
                    HStack(spacing: 12) {
                        avatars.user("inviter-\(item.id)", item.inviterName, size: 42)
                        Text(verbatim: item.inviterName)
                            .font(theme.font(.lg, weight: .semibold))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                        Spacer(minLength: 0)
                    }
                    .padding(.horizontal, 14)
                    .frame(minHeight: 64)
                }
                V4Section(footer: item.status == .pending ? RedCodeL10n.string("group_invitation_detail_notice") : nil) {
                    if let message = item.message {
                        V4GroupInfoCell(text: message, caption: RedCodeL10n.string("group_invitation_message"), action: nil) { EmptyView() }
                    }
                    V4GroupInfoCell(text: item.time, caption: RedCodeL10n.string("v4_gm_invitation_date"), separator: item.message != nil, action: nil) { EmptyView() }
                    if let expires = item.expires {
                        V4GroupInfoCell(text: expires, caption: RedCodeL10n.string("v4_gm_invitation_expires"), separator: true, action: nil) { EmptyView() }
                    }
                }
            } else {
                V4EmptyState(icon: "inbox", title: RedCodeL10n.string("group_no_invitations"))
            }
        } footer: {
            if let item {
                V4GroupFooter {
                    if item.status == .pending {
                        V4Button(RedCodeL10n.string("group_decline"), kind: .ghost, size: .large, action: actions.decline)
                            .accessibilityIdentifier("v4-group-invitation-detail-decline")
                        V4Button(RedCodeL10n.string("v4_gm_accept_and_join"), size: .large, action: actions.accept)
                            .accessibilityIdentifier("v4-group-invitation-detail-accept")
                    } else {
                        V4Button(RedCodeL10n.string(item.statusKey), size: .large) {}
                            .disabled(true)
                    }
                }
                .disabled(isSaving)
            }
        }
    }
}
