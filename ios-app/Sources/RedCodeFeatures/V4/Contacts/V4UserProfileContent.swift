import SwiftUI
import RedCodeCore
import RedCodeNetworking

// v4 用户资料页（011 T028，原型 `contacts.js` `userView`）：头部（头像 96 + 在线点、备注优先的名字、
// “昵称：X”、在线状态）、好友的快捷操作（发消息 / 更多）或非好友的主按钮（添加好友 / 等待验证 / 通过申请 / 移出黑名单）、
// 说明条、资料卡（备注、用户名、手机号——按对方隐私由服务端决定是否返回）、危险操作（删除好友、黑名单、举报）。
// T048 起补齐 019 资料能力：好友有私聊会话时的静音（可选时长）快捷操作、个人简介、媒体 / 文件 / 链接 / 语音分段
// （复用私聊信息页的 `V4ChatMediaSection`）；共同群组、搜索、用户二维码仍未实现。

struct V4UserProfileModel: Equatable {
    var userID: String
    /// 头部大标题：好友为备注优先的显示名，其余为昵称。
    var title: String
    /// 好友设了备注时的原昵称。
    var originalName: String?
    var username: String
    var showsUsername: Bool
    var relation: ContactRelation
    var remark: String?
    /// 已格式化的手机号；服务端没给（不可见 / 旧服务端）时为 nil，不显示该行。
    var phone: String?
    var lastSeen: V4LastSeen?
    var isBlocked: Bool
    var privacyRejected: Bool
    var canSendFriendRequest: Bool
    var isSubmitting: Bool
    var errorMessage: String?
    /// 019 FR-022：个人简介（空或未取到时不显示）。
    var bio: String? = nil
    /// 019 FR-020：与对方私聊会话的静音状态；没有私聊会话（或不可操作）时为 nil，不显示静音快捷操作。
    var muted: Bool? = nil
    /// 定时静音的到期提示（“静音至 …”）；永久静音或未静音为 nil。
    var mutedUntilText: String? = nil
}

struct V4UserProfileContent<Avatar: View>: View {
    struct Actions {
        var back: () -> Void = {}
        var editRemark: () -> Void = {}
        var message: () -> Void = {}
        var more: () -> Void = {}
        var addFriend: () -> Void = {}
        var accept: () -> Void = {}
        var unblock: () -> Void = {}
        var block: () -> Void = {}
        var delete: () -> Void = {}
        var report: () -> Void = {}
        var toggleMute: () -> Void = {}
        var copy: (_ value: String, _ label: String) -> Void = { _, _ in }
    }

    let model: V4UserProfileModel
    let actions: Actions
    /// 媒体 / 文件 / 链接 / 语音分段（有私聊会话的好友才有），放在资料卡之后。
    var media: AnyView? = nil
    @ViewBuilder let avatar: () -> Avatar

    @Environment(\.v4Theme) private var theme

    private var isFriend: Bool { model.relation == .friend }
    private var isSelf: Bool { model.relation == .selfUser }

    var body: some View {
        V4ContactsSubpage(title: "", onBack: actions.back) {
            if isFriend {
                V4BarButton(.text(RedCodeL10n.string("v4_contacts_edit")), action: actions.editRemark)
                    .accessibilityIdentifier("contact-profile-edit")
            }
        } content: {
            hero
            if !isSelf {
                if isFriend { quickActions } else { cta }
                note
            }
            info
            if let media { media }
            if !isSelf { danger }
            if let message = model.errorMessage {
                Text(verbatim: message)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.danger)
                    .multilineTextAlignment(.center)
                    .padding(.horizontal, 32)
                    .accessibilityIdentifier("contact-profile-error")
            }
        }
    }

    // MARK: 头部

    private var hero: some View {
        VStack(spacing: 4) {
            avatar()
            Text(verbatim: model.title)
                .font(theme.font(V4Tokens.FontSize.xxl, weight: .semibold))
                .foregroundColor(theme.colors.text)
                .multilineTextAlignment(.center)
                .lineLimit(2)
                .padding(.top, 8)
                .accessibilityIdentifier("contact-profile-name")
            if let original = model.originalName {
                Text(verbatim: RedCodeL10n.format("v4_contacts_original_name", original))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
            }
            if model.isBlocked {
                Text(verbatim: RedCodeL10n.string("contacts_blocked_done"))
                    .font(theme.font(.md))
                    .foregroundColor(theme.colors.textSecondary)
            } else if let lastSeen = model.lastSeen {
                Text(verbatim: lastSeen.text)
                    .font(theme.font(.md))
                    .foregroundColor(lastSeen.online ? theme.accent.accent : theme.colors.textSecondary)
                    .accessibilityIdentifier("contact-profile-status")
            }
        }
        .frame(maxWidth: .infinity)
        .padding(EdgeInsets(top: 8, leading: 16, bottom: 18, trailing: 16))
    }

    // MARK: 操作

    /// 好友快捷操作（原型 `.quick-actions`）：58 高圆角 12 白底主色图标 + 文字。
    private var quickActions: some View {
        HStack(spacing: 8) {
            quickAction("chats", RedCodeL10n.string("v4_contacts_send_message"), id: "contact-profile-message", action: actions.message)
            if let muted = model.muted {
                quickAction(
                    muted ? "bell" : "mute",
                    RedCodeL10n.string(muted ? "v4_groups_unmute" : "v4_groups_mute"),
                    id: "contact-profile-mute",
                    action: actions.toggleMute
                )
            }
            quickAction("more_h", RedCodeL10n.string("v4_contacts_more"), id: "contact-profile-more", action: actions.more)
        }
        .padding(.horizontal, 16)
        .padding(.bottom, 16)
        .disabled(model.isSubmitting)
    }

    private func quickAction(_ icon: String, _ title: String, id: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(spacing: 4) {
                V4Icon(icon, size: .md)
                Text(verbatim: title).font(theme.font(.xs))
            }
            .foregroundColor(theme.accent.accent)
            .frame(maxWidth: .infinity, minHeight: 58)
            .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
            .contentShape(Rectangle())
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.97))
        .accessibilityIdentifier(id)
    }

    /// 非好友主按钮（原型 `.up-cta`）+ 右侧“更多”圆钮。
    private var cta: some View {
        HStack(spacing: 10) {
            ctaButton.frame(maxWidth: .infinity)
            Button(action: actions.more) {
                V4Icon("more_h", size: .md)
                    .foregroundColor(theme.accent.accent)
                    .frame(width: 50, height: 50)
                    .background(Circle().fill(theme.accent.accentSoft))
            }
            .buttonStyle(V4PressScaleStyle(scale: 0.94))
            .accessibilityLabel(Text(verbatim: RedCodeL10n.string("v4_contacts_more")))
            .accessibilityIdentifier("contact-profile-more")
        }
        .padding(.horizontal, 16)
        .padding(.bottom, 16)
    }

    @ViewBuilder
    private var ctaButton: some View {
        if model.isBlocked {
            V4Button(RedCodeL10n.string("v4_contacts_unblock"), icon: "ct_block", kind: .ghost, size: .large, action: actions.unblock)
                .disabled(model.isSubmitting)
                .accessibilityIdentifier("contact-profile-unblock")
        } else if model.relation == .outgoingPending {
            V4Button(RedCodeL10n.string("v4_contacts_request_waiting"), icon: "clock", kind: .ghost, size: .large) {}
                .disabled(true)
                .accessibilityIdentifier("contact-profile-request-sent")
        } else if model.relation == .incomingPending {
            V4Button(RedCodeL10n.string("v4_contacts_accept_request"), icon: "ct_user_check", size: .large, action: actions.accept)
                .disabled(model.isSubmitting)
                .accessibilityIdentifier("contact-profile-accept")
        } else if model.privacyRejected {
            V4Button(RedCodeL10n.string("v4_contacts_cannot_add"), icon: "ct_block", kind: .ghost, size: .large) {}
                .disabled(true)
                .accessibilityIdentifier("contact-profile-add-rejected")
        } else if model.canSendFriendRequest {
            V4Button(RedCodeL10n.string("contacts_add_friend"), icon: "user_plus", size: .large, action: actions.addFriend)
                .disabled(model.isSubmitting)
                .accessibilityIdentifier("contact-profile-add-friend")
        } else {
            Color.clear.frame(height: 50)
        }
    }

    /// 说明条（原型 `.up-note`）：非好友提示，或对方隐私不接受好友申请（红色）。
    @ViewBuilder
    private var note: some View {
        if model.privacyRejected && !isFriend {
            noteView(icon: "alert", text: RedCodeL10n.string("v4_contacts_request_privacy_rejected"), danger: true)
                .accessibilityIdentifier("contact-profile-privacy-rejected")
        } else if model.relation == .none && !model.isBlocked && model.canSendFriendRequest {
            noteView(icon: "info", text: RedCodeL10n.string("v4_contacts_not_friend_note"), danger: false)
        }
    }

    private func noteView(icon: String, text: String, danger: Bool) -> some View {
        let tint = danger ? theme.colors.danger : theme.accent.accent
        return HStack(alignment: .top, spacing: 10) {
            V4Icon(icon, size: .sm).foregroundColor(tint)
            Text(verbatim: text)
                .font(theme.font(.sm))
                .foregroundColor(danger ? theme.colors.danger : theme.colors.textSecondary)
                .lineSpacing(3)
                .frame(maxWidth: .infinity, alignment: .leading)
                .fixedSize(horizontal: false, vertical: true)
        }
        .padding(14)
        .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(tint.opacity(theme.isDark ? 0.18 : 0.1)))
        .padding(.horizontal, 16)
        .padding(.bottom, 14)
    }

    // MARK: 资料

    @ViewBuilder
    private var info: some View {
        let rows = infoRows
        if !rows.isEmpty {
            V4Section {
                ForEach(Array(rows.enumerated()), id: \.element.id) { index, row in
                    infoCell(row, separator: index > 0)
                }
            }
        }
    }

    private struct InfoRow: Identifiable {
        let id: String
        let value: String
        let label: String
        var unset = false
        var link = false
        var chevron = false
        var multiline = false
        let action: (() -> Void)?
    }

    private var infoRows: [InfoRow] {
        var rows: [InfoRow] = []
        if let bio = model.bio?.trimmingCharacters(in: .whitespacesAndNewlines), !bio.isEmpty {
            rows.append(InfoRow(id: "contact-profile-bio", value: bio, label: RedCodeL10n.string("v4_bio"), multiline: true, action: nil))
        }
        if model.muted == true, let until = model.mutedUntilText {
            rows.append(InfoRow(id: "contact-profile-muted-until", value: until, label: RedCodeL10n.string("v4_mute_for"), action: nil))
        }
        if isFriend {
            let remark = model.remark?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
            rows.append(InfoRow(
                id: "contact-profile-remark",
                value: remark.isEmpty ? RedCodeL10n.string("contacts_not_set") : remark,
                label: RedCodeL10n.string("v4_contacts_remark_label"),
                unset: remark.isEmpty,
                chevron: true,
                action: actions.editRemark
            ))
        }
        if model.showsUsername {
            let label = RedCodeL10n.string("v4_contacts_username")
            rows.append(InfoRow(
                id: "contact-profile-account-id",
                value: "@\(model.username)",
                label: label,
                link: true,
                action: { actions.copy(model.username, label) }
            ))
        }
        if let phone = model.phone {
            let label = RedCodeL10n.string("v4_contacts_phone")
            rows.append(InfoRow(
                id: "contact-profile-phone",
                value: phone,
                label: label,
                action: { actions.copy(phone, label) }
            ))
        }
        return rows
    }

    private func infoCell(_ row: InfoRow, separator: Bool) -> some View {
        Button { row.action?() } label: {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 1) {
                    Text(verbatim: row.value)
                        .font(theme.font(.lg))
                        .foregroundColor(row.unset ? theme.colors.textTertiary : (row.link ? theme.accent.link : theme.colors.text))
                        .lineLimit(row.multiline ? nil : 2)
                        .fixedSize(horizontal: false, vertical: row.multiline)
                    Text(verbatim: row.label)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                }
                .padding(.vertical, 10)
                .frame(maxWidth: .infinity, alignment: .leading)
                if row.chevron {
                    V4Icon("next", size: .xs).foregroundColor(theme.colors.textTertiary)
                }
            }
            .padding(.horizontal, 14)
            .contentShape(Rectangle())
        }
        .buttonStyle(V4RowPressStyle())
        .overlay(alignment: .top) {
            if separator {
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 14)
            }
        }
        .accessibilityIdentifier(row.id)
    }

    // MARK: 危险操作

    private var danger: some View {
        V4Section {
            if isFriend {
                V4SettingsRow(
                    RedCodeL10n.string("contacts_delete_friend"),
                    leading: .icon("trash"),
                    tone: .danger,
                    action: actions.delete
                )
                .accessibilityIdentifier("contact-profile-delete")
            }
            if model.isBlocked {
                V4SettingsRow(
                    RedCodeL10n.string("v4_contacts_unblock"),
                    leading: .icon("ct_block"),
                    tone: .accent,
                    separator: isFriend,
                    action: actions.unblock
                )
                .accessibilityIdentifier("contact-profile-unblock-row")
            } else {
                V4SettingsRow(
                    RedCodeL10n.string("contacts_block_user"),
                    leading: .icon("ct_block"),
                    tone: .danger,
                    separator: isFriend,
                    action: actions.block
                )
                .accessibilityIdentifier("contact-profile-block")
            }
            V4SettingsRow(
                RedCodeL10n.string("contacts_report"),
                leading: .icon("ct_flag"),
                tone: .danger,
                separator: true,
                action: actions.report
            )
            .accessibilityIdentifier("contact-profile-report")
        }
        .disabled(model.isSubmitting)
    }
}
