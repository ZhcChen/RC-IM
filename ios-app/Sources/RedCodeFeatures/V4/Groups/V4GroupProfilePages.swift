import SwiftUI
import RedCodeNetworking

// v4 群组模块页面（二）：群资料、群管理中心、成员列表、加群申请、邀请链接。只负责显示。

// MARK: - 群资料

struct V4GroupProfileModel {
    var roomID: String
    var name: String
    var memberCount: Int?
    var avatarObjectKey: String?
    var avatarURL: String?
    var description: String?
    var announcement: String?
    var announcementMeta: String?
    /// 当前邀请链接（显示用，群主 / 管理员且服务端支持时才有）。
    var inviteLink: String?
    var rulesCount: Int
    var isMuted: Bool
    var permissions: V4GroupPermissions
    /// 待处理的加群申请 + 邀请审批。
    var pendingCount: Int
    var members: [V4GroupMemberRowModel]
    var errorMessage: String?
    var isLoading = false
}

struct V4GroupProfileContent: View {
    struct Actions {
        var back: () -> Void = {}
        var toggleMute: () -> Void = {}
        var add: () -> Void = {}
        var more: () -> Void = {}
        var announcement: () -> Void = {}
        var copyLink: () -> Void = {}
        var invite: () -> Void = {}
        var rules: () -> Void = {}
        var manage: () -> Void = {}
        var member: (V4GroupMemberRowModel) -> Void = { _ in }
        var allMembers: () -> Void = {}
        var leave: () -> Void = {}
        var dissolve: () -> Void = {}
        var retry: () -> Void = {}
    }

    static let previewCount = 10

    let model: V4GroupProfileModel
    @Binding var memberQuery: String
    let actions: Actions
    let avatars: V4GroupAvatars
    /// 019 FR-021（T048）：媒体 / 文件 / 链接 / 语音分段（复用私聊信息页的 `V4ChatMediaSection`），放在成员预览之后。
    var media: AnyView? = nil

    @Environment(\.v4Theme) private var theme

    private var permissions: V4GroupPermissions { model.permissions }

    var body: some View {
        V4GroupPage(title: "", onBack: actions.back) {
            if permissions.canManage {
                V4BarButton(.text(RedCodeL10n.string("v4_contacts_edit")), action: actions.manage)
                    .accessibilityIdentifier("v4-group-profile-edit")
            }
        } content: {
            V4GroupHero(title: model.name, subtitle: model.memberCount.map { RedCodeL10n.format("group_member_count", $0) }) {
                avatars.room(model.roomID, model.name, objectKey: model.avatarObjectKey, url: model.avatarURL, size: 96)
            }
            quickActions
            if let errorMessage = model.errorMessage {
                V4GroupErrorText(text: errorMessage)
            }
            announcementSection
            info
            misc
            members
            if let media { media }
            V4Section {
                if permissions.canDissolve {
                    V4SettingsRow(RedCodeL10n.string("group_dissolve"), tone: .danger, centered: true, action: actions.dissolve)
                        .accessibilityIdentifier("v4-group-dissolve")
                } else {
                    V4SettingsRow(RedCodeL10n.string("v4_groups_leave"), tone: .danger, centered: true, action: actions.leave)
                        .accessibilityIdentifier("v4-group-leave")
                }
            }
        }
    }

    private var quickActions: some View {
        HStack(spacing: 8) {
            V4GroupQuickAction(
                icon: model.isMuted ? "bell" : "mute",
                title: RedCodeL10n.string(model.isMuted ? "v4_groups_unmute" : "v4_groups_mute"),
                identifier: "v4-group-quick-mute", action: actions.toggleMute
            )
            if permissions.canAddMembers {
                V4GroupQuickAction(icon: "user_plus", title: RedCodeL10n.string("group_add"), identifier: "v4-group-quick-add", action: actions.add)
            }
            if permissions.canManageInviteLinks {
                V4GroupQuickAction(icon: "link", title: RedCodeL10n.string("v4_groups_invite_link"), identifier: "v4-group-quick-invite", action: actions.invite)
            }
            V4GroupQuickAction(icon: "more_h", title: RedCodeL10n.string("v4_contacts_more"), identifier: "v4-group-quick-more", action: actions.more)
        }
        .padding(.horizontal, 16)
        .padding(.bottom, 16)
    }

    @ViewBuilder
    private var announcementSection: some View {
        if let text = model.announcement {
            V4Section {
                Button(action: actions.announcement) {
                    VStack(alignment: .leading, spacing: 8) {
                        HStack(spacing: 6) {
                            V4Icon("megaphone", size: .sm)
                            Text(verbatim: RedCodeL10n.string("group_announcement")).font(theme.font(.md, weight: .semibold))
                            Spacer()
                            V4Icon("next", size: .xs).foregroundColor(theme.colors.textTertiary)
                        }
                        .foregroundColor(theme.accent.accent)
                        Text(verbatim: text)
                            .font(theme.font(.md))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(3)
                            .lineSpacing(3)
                            .fixedSize(horizontal: false, vertical: true)
                            .frame(maxWidth: .infinity, alignment: .leading)
                        if let meta = model.announcementMeta {
                            Text(verbatim: meta).font(theme.font(.sm)).foregroundColor(theme.colors.textSecondary)
                        }
                    }
                    .padding(EdgeInsets(top: 12, leading: 14, bottom: 12, trailing: 14))
                    .contentShape(Rectangle())
                }
                .buttonStyle(V4RowPressStyle())
                .accessibilityIdentifier("v4-group-announcement")
            }
        } else if permissions.canManage {
            V4Section {
                V4SettingsRow(RedCodeL10n.string("v4_groups_publish_announcement"), leading: .icon("megaphone"), tone: .accent, action: actions.announcement)
            }
        }
    }

    private var info: some View {
        V4Section {
            let description = model.description?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
            V4GroupInfoCell(
                text: description.isEmpty ? RedCodeL10n.string("group_description_empty") : description,
                caption: RedCodeL10n.string("v4_groups_description_caption"),
                placeholder: description.isEmpty, action: nil
            ) { EmptyView() }
            if let link = model.inviteLink {
                V4GroupInfoCell(
                    text: link, caption: RedCodeL10n.string("v4_groups_link_tap_copy"), lineLimit: 1,
                    separator: true, accent: true, action: actions.copyLink
                ) {
                    V4GroupIconButton(icon: "qr", label: RedCodeL10n.string("v4_groups_invite_link"), action: actions.invite)
                }
                .accessibilityIdentifier("v4-group-invite-link")
            }
        }
    }

    private var misc: some View {
        V4Section {
            V4SettingsRow(
                RedCodeL10n.string("group_rules"), leading: .tinted("rules", .indigo),
                trailing: .value(model.rulesCount > 0 ? RedCodeL10n.format("group_rule_count", model.rulesCount) : RedCodeL10n.string("v4_groups_not_set"), chevron: true),
                action: actions.rules
            )
            V4SettingsRow(
                RedCodeL10n.string("v4_groups_notifications"), leading: .tinted("bell", .red),
                trailing: .toggle(Binding(get: { !model.isMuted }, set: { _ in actions.toggleMute() })), separator: true
            )
            if permissions.canManage {
                V4SettingsRow(
                    RedCodeL10n.string("group_management"), leading: .tinted("shield", .blue),
                    trailing: .badgeChevron(model.pendingCount), separator: true, action: actions.manage
                )
                .accessibilityIdentifier("v4-group-manage")
            }
        }
    }

    @ViewBuilder
    private var members: some View {
        let filtered = filteredMembers
        if !model.members.isEmpty {
            Text(verbatim: RedCodeL10n.format("v4_groups_members_section", model.memberCount ?? model.members.count).uppercased())
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(EdgeInsets(top: 4, leading: 32, bottom: 6, trailing: 32))
            V4Section {
                V4SearchField(RedCodeL10n.string("v4_groups_search_members"), text: $memberQuery)
                    .padding(.horizontal, 10)
                    .padding(.vertical, 8)
                if permissions.canAddMembers {
                    V4SettingsRow(RedCodeL10n.string("v4_groups_add_members"), leading: .icon("user_plus"), tone: .accent, separator: true, action: actions.add)
                }
                ForEach(filtered.prefix(Self.previewCount)) { member in
                    V4GroupMemberRow(model: member, separator: true, action: { actions.member(member) }) {
                        avatars.user(member.userID, member.title, size: 42, presence: true)
                    }
                }
                if filtered.isEmpty {
                    Text(verbatim: RedCodeL10n.string("group_no_matching_members"))
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 16)
                }
                V4SettingsRow(
                    RedCodeL10n.format("v4_groups_view_all_members", model.memberCount ?? model.members.count),
                    trailing: .chevron, tone: .accent, separator: true, action: actions.allMembers
                )
                .accessibilityIdentifier("v4-group-all-members")
            }
        }
    }

    private var filteredMembers: [V4GroupMemberRowModel] {
        V4GroupProfileContent.filter(model.members, query: memberQuery)
    }

    static func filter(_ members: [V4GroupMemberRowModel], query: String) -> [V4GroupMemberRowModel] {
        func fold(_ text: String) -> String { text.folding(options: [.caseInsensitive, .diacriticInsensitive], locale: nil) }
        var needle = fold(query.trimmingCharacters(in: .whitespacesAndNewlines))
        if needle.hasPrefix("@") { needle.removeFirst() }
        guard !needle.isEmpty else { return members }
        return members.filter { member in
            [member.title, member.originalName, member.handle.map { String($0.dropFirst()) }].contains { field in
                field.map { fold($0).contains(needle) } ?? false
            }
        }
    }
}

// MARK: - 群管理中心

struct V4GroupManageModel {
    var roomID: String
    var name: String
    var memberCount: Int?
    var avatarObjectKey: String?
    var avatarURL: String?
    var role: V4GroupRole
    var hasDescription: Bool
    var hasAnnouncement: Bool
    var rulesCount: Int
    var settings: GroupSettingsInfo?
    var inviteLinksSupported: Bool
    /// 当前链接有效期摘要（如“7 天后到期”）；没有链接时为 nil。
    var inviteLinkSummary: String?
    var pendingRequests: Int
    var pendingApprovals: Int
    var adminCount: Int
    var mutedCount: Int
    /// 群主/管理员且有扩展接口时显示“封禁名单”入口（D15）。
    var bansSupported = false
    var isBusy: Bool
    var errorMessage: String?
}

struct V4GroupManageContent: View {
    struct Actions {
        var back: () -> Void = {}
        var name: () -> Void = {}
        var avatar: (() -> Void)? = nil
        var description: () -> Void = {}
        var announcement: () -> Void = {}
        var rules: () -> Void = {}
        var setting: (V4GroupSettingKey, Bool) -> Void = { _, _ in }
        var inviteLinks: () -> Void = {}
        var requests: () -> Void = {}
        var approvals: () -> Void = {}
        var members: () -> Void = {}
        var admins: () -> Void = {}
        var mutes: () -> Void = {}
        var bans: () -> Void = {}
        var remove: () -> Void = {}
        var logs: () -> Void = {}
        var report: () -> Void = {}
        var transfer: () -> Void = {}
        var dissolve: () -> Void = {}
    }

    let model: V4GroupManageModel
    let actions: Actions
    let avatars: V4GroupAvatars

    private var isOwner: Bool { model.role == .owner }

    var body: some View {
        V4GroupPage(title: RedCodeL10n.string("group_management"), onBack: actions.back) {
            EmptyView()
        } content: {
            V4GroupManageHead(
                title: model.name,
                subtitle: [
                    model.memberCount.map { RedCodeL10n.format("group_member_count", $0) },
                    RedCodeL10n.string(isOwner ? "v4_groups_you_are_owner" : "v4_groups_you_are_admin"),
                ].compactMap { $0 }.joined(separator: " · ")
            ) {
                avatars.room(model.roomID, model.name, objectKey: model.avatarObjectKey, url: model.avatarURL, size: 56)
            }
            if let errorMessage = model.errorMessage { V4GroupErrorText(text: errorMessage) }
            V4Section(RedCodeL10n.string("v4_groups_section_info")) {
                V4SettingsRow(RedCodeL10n.string("group_name"), leading: .tinted("pencil", .blue), trailing: .value(model.name, chevron: true), action: actions.name)
                if let avatar = actions.avatar {
                    V4SettingsRow(RedCodeL10n.string("group_update_avatar"), leading: .tinted("camera", .purple), trailing: .chevron, separator: true, action: avatar)
                }
                V4SettingsRow(
                    RedCodeL10n.string("group_description"), leading: .tinted("info", .teal),
                    trailing: .value(RedCodeL10n.string(model.hasDescription ? "v4_groups_set" : "v4_groups_not_set"), chevron: true),
                    separator: true, action: actions.description
                )
                V4SettingsRow(
                    RedCodeL10n.string("group_announcement"), leading: .tinted("megaphone", .orange),
                    trailing: .value(RedCodeL10n.string(model.hasAnnouncement ? "v4_groups_published" : "v4_groups_not_published"), chevron: true),
                    separator: true, action: actions.announcement
                )
                V4SettingsRow(
                    RedCodeL10n.string("group_rules"), leading: .tinted("rules", .indigo),
                    trailing: .value(model.rulesCount > 0 ? RedCodeL10n.format("group_rule_count", model.rulesCount) : RedCodeL10n.string("v4_groups_not_set"), chevron: true),
                    separator: true, action: actions.rules
                )
            }
            if let settings = model.settings {
                V4Section(RedCodeL10n.string("v4_groups_section_join"), footer: RedCodeL10n.string(settings.joinApprovalRequired ? "v4_groups_join_mode_review_foot" : "v4_groups_join_mode_open_foot")) {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_groups_join_mode_open"), subtitle: RedCodeL10n.string("v4_groups_join_mode_open_sub"),
                        leading: .tinted("globe", .green), trailing: .check(!settings.joinApprovalRequired),
                        action: { actions.setting(.joinApproval, false) }
                    )
                    V4SettingsRow(
                        RedCodeL10n.string("v4_groups_join_mode_review"), subtitle: RedCodeL10n.string("v4_groups_join_mode_review_sub"),
                        leading: .tinted("shield", .orange), trailing: .check(settings.joinApprovalRequired), separator: true,
                        action: { actions.setting(.joinApproval, true) }
                    )
                }
            }
            V4Section(RedCodeL10n.string("v4_groups_section_members")) {
                if model.inviteLinksSupported {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_groups_invite_link"), leading: .tinted("link", .teal),
                        trailing: .value(model.inviteLinkSummary ?? RedCodeL10n.string("v4_groups_not_created"), chevron: true),
                        action: actions.inviteLinks
                    )
                    .accessibilityIdentifier("v4-group-manage-invite-links")
                }
                V4SettingsRow(
                    RedCodeL10n.string("group_join_requests"), leading: .tinted("user_check", .green),
                    trailing: model.pendingRequests > 0 ? .badgeChevron(model.pendingRequests) : .value(RedCodeL10n.string("v4_groups_none"), chevron: true),
                    separator: model.inviteLinksSupported, action: actions.requests
                )
                V4SettingsRow(
                    RedCodeL10n.string("group_invite_approvals"), leading: .tinted("inbox", .purple),
                    trailing: model.pendingApprovals > 0 ? .badgeChevron(model.pendingApprovals) : .value(RedCodeL10n.string("v4_groups_none"), chevron: true),
                    separator: true, action: actions.approvals
                )
                V4SettingsRow(
                    RedCodeL10n.string("v4_groups_member_management"), leading: .tinted("users", .blue),
                    trailing: .value(model.memberCount.map(String.init) ?? "", chevron: true), separator: true, action: actions.members
                )
                V4SettingsRow(
                    RedCodeL10n.string("group_admins"), leading: .tinted("crown", .yellow),
                    trailing: .value(String(model.adminCount), chevron: true), separator: true, action: actions.admins
                )
                V4SettingsRow(
                    RedCodeL10n.string("group_mute_management"), leading: .tinted("mic_off", .red),
                    trailing: .value(
                        model.settings?.globalMuteEnabled == true ? RedCodeL10n.string("v4_groups_mute_all_on")
                            : (model.mutedCount > 0 ? RedCodeL10n.format("v4_groups_people", model.mutedCount) : RedCodeL10n.string("v4_groups_none")),
                        chevron: true
                    ),
                    separator: true, action: actions.mutes
                )
                if model.bansSupported {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_gm_bans_title"), leading: .tinted("dp_ban", .orange),
                        trailing: .chevron, separator: true, action: actions.bans
                    )
                    .accessibilityIdentifier("v4-group-manage-bans")
                }
                V4SettingsRow(RedCodeL10n.string("group_remove_members_title"), leading: .tinted("user_minus", .gray), trailing: .chevron, separator: true, action: actions.remove)
            }
            if let settings = model.settings {
                V4Section(RedCodeL10n.string("v4_groups_section_permissions"), footer: RedCodeL10n.string("group_member_contact_admins_hint")) {
                    toggle(.memberInvite, "group_member_invite", settings.memberCanInvite, first: true)
                    toggle(.inviteApproval, "group_invite_requires_approval", settings.inviteRequiresApproval)
                    toggle(.addFriends, "group_member_add_friends", settings.memberCanAddFriends)
                    toggle(.contactAdmins, "group_member_contact_admins", settings.memberCanContactAdmins)
                    toggle(.pinMessages, "group_member_pin_messages", settings.memberCanPinMessages)
                    toggle(.createPolls, "group_member_create_polls", settings.memberCanCreatePolls)
                }
            }
            V4Section {
                V4SettingsRow(RedCodeL10n.string("group_operation_logs"), leading: .tinted("history", .gray), trailing: .chevron, action: actions.logs)
                V4SettingsRow(RedCodeL10n.string("contacts_report_group_entry"), leading: .tinted("flag_mobile", .red), trailing: .chevron, separator: true, action: actions.report)
            }
            V4Section(footer: RedCodeL10n.string(isOwner ? "v4_groups_dissolve_foot" : "v4_groups_owner_only_foot")) {
                if isOwner {
                    V4SettingsRow(RedCodeL10n.string("group_transfer_ownership"), leading: .icon("crown"), tone: .accent, action: actions.transfer)
                        .accessibilityIdentifier("v4-group-transfer")
                    V4SettingsRow(RedCodeL10n.string("group_dissolve"), leading: .icon("trash"), tone: .danger, separator: true, action: actions.dissolve)
                        .accessibilityIdentifier("v4-group-manage-dissolve")
                } else {
                    V4SettingsRow(RedCodeL10n.string("group_dissolve"), leading: .icon("trash"), tone: .danger, action: actions.dissolve)
                        .opacity(0.45)
                        .disabled(true)
                }
            }
        }
        .disabled(model.isBusy)
    }

    private func toggle(_ key: V4GroupSettingKey, _ title: String, _ value: Bool, first: Bool = false) -> some View {
        V4SettingsRow(
            RedCodeL10n.string(title),
            trailing: .toggle(Binding(get: { value }, set: { actions.setting(key, $0) })),
            separator: !first
        )
    }
}

public enum V4GroupSettingKey: String, Sendable {
    case joinApproval, memberInvite, inviteApproval, addFriends, contactAdmins, pinMessages, createPolls
}

// MARK: - 成员列表

struct V4GroupMembersContent: View {
    struct Actions {
        var back: () -> Void = {}
        var add: () -> Void = {}
        var invite: () -> Void = {}
        var remove: () -> Void = {}
        var open: (V4GroupMemberRowModel) -> Void = { _ in }
        var more: (V4GroupMemberRowModel) -> Void = { _ in }
    }

    let members: [V4GroupMemberRowModel]
    let memberCount: Int?
    @Binding var query: String
    let permissions: V4GroupPermissions
    let isLoading: Bool
    let actions: Actions
    let avatars: V4GroupAvatars

    @Environment(\.v4Theme) private var theme

    var body: some View {
        let shown = V4GroupProfileContent.filter(members, query: query)
        let staff = shown.filter { $0.role.isManager }
        let rest = shown.filter { !$0.role.isManager }
        let total = memberCount ?? members.count
        V4GroupPage(
            title: RedCodeL10n.string("v4_groups_members_title"),
            subtitle: RedCodeL10n.format("v4_groups_people", total),
            onBack: actions.back
        ) {
            if permissions.canManage {
                V4BarButton(.icon("user_minus"), accessibilityLabel: RedCodeL10n.string("group_remove_members_title"), action: actions.remove)
                    .accessibilityIdentifier("v4-group-members-remove")
            }
        } content: {
            V4SearchField(RedCodeL10n.string("v4_groups_search_members"), text: $query)
                .padding(.horizontal, 16)
                .padding(.bottom, 12)
            if isLoading && members.isEmpty {
                V4GroupSkeleton(rows: 8)
            } else {
                if permissions.canAddMembers || permissions.canManageInviteLinks {
                    V4Section {
                        if permissions.canAddMembers {
                            V4SettingsRow(RedCodeL10n.string("v4_groups_add_members"), leading: .icon("user_plus"), tone: .accent, action: actions.add)
                        }
                        if permissions.canManageInviteLinks {
                            V4SettingsRow(
                                RedCodeL10n.string("v4_groups_invite_via_link"), leading: .icon("link"), tone: .accent,
                                separator: permissions.canAddMembers, action: actions.invite
                            )
                        }
                    }
                }
                if shown.isEmpty {
                    V4EmptyState(icon: "search", title: RedCodeL10n.string("group_no_matching_members"))
                } else {
                    if !staff.isEmpty {
                        V4Section(RedCodeL10n.format("v4_groups_staff_section", staff.count)) {
                            ForEach(Array(staff.enumerated()), id: \.element.id) { index, member in row(member, separator: index > 0) }
                        }
                    }
                    if !rest.isEmpty {
                        V4Section(
                            RedCodeL10n.format("v4_groups_members_section", max(rest.count, total - staff.count)),
                            footer: permissions.canManage ? RedCodeL10n.string("v4_groups_members_manage_foot") : nil
                        ) {
                            ForEach(Array(rest.enumerated()), id: \.element.id) { index, member in row(member, separator: index > 0) }
                        }
                    }
                }
            }
        }
    }

    private func row(_ member: V4GroupMemberRowModel, separator: Bool) -> some View {
        let actionable = !permissions.memberActions(targetRole: member.role, isSelf: member.isSelf, isMuted: member.isMuted).isEmpty
        return V4GroupMemberRow(model: member, separator: separator, action: { actions.open(member) }) {
            avatars.user(member.userID, member.title, size: 42, presence: true)
        } tail: {
            if actionable {
                V4GroupIconButton(icon: "more_h", label: RedCodeL10n.string("v4_contacts_more")) { actions.more(member) }
                    .accessibilityIdentifier("v4-group-member-more-\(member.userID)")
            }
        }
    }
}

// MARK: - 加群申请

struct V4GroupRequestItem: Identifiable, Equatable {
    let id: String
    let applicant: V4GroupMemberRowModel
    let message: String?
    let time: String
    let status: JoinRequestStatus
}

enum V4GroupRequestsTab: Hashable { case pending, done }

struct V4GroupRequestsContent: View {
    struct Actions {
        var back: () -> Void = {}
        var approve: (V4GroupRequestItem) -> Void = { _ in }
        var reject: (V4GroupRequestItem) -> Void = { _ in }
        var approveAll: () -> Void = {}
    }

    let items: [V4GroupRequestItem]
    @Binding var tab: V4GroupRequestsTab
    let joinApprovalRequired: Bool
    let busyIDs: Set<String>
    let errorMessage: String?
    let actions: Actions
    let avatars: V4GroupAvatars

    @Environment(\.v4Theme) private var theme

    var body: some View {
        let pending = items.filter { $0.status == .pending }
        let done = items.filter { $0.status != .pending }
        let shown = tab == .pending ? pending : done
        V4GroupPage(
            title: RedCodeL10n.string("group_join_requests"),
            subtitle: pending.isEmpty ? nil : RedCodeL10n.format("v4_groups_pending_count", pending.count),
            onBack: actions.back
        ) {
            if tab == .pending && pending.count > 1 {
                V4BarButton(.text(RedCodeL10n.string("v4_groups_approve_all")), action: actions.approveAll)
                    .accessibilityIdentifier("v4-group-requests-approve-all")
            }
        } content: {
            V4SegmentedControl(
                [
                    V4SegmentItem(id: V4GroupRequestsTab.pending, title: RedCodeL10n.string("group_request_pending"), badge: pending.isEmpty ? nil : pending.count),
                    V4SegmentItem(id: V4GroupRequestsTab.done, title: RedCodeL10n.string("v4_groups_handled")),
                ],
                selection: $tab
            )
            .padding(.horizontal, 16)
            .padding(.bottom, 6)
            Text(verbatim: RedCodeL10n.string(joinApprovalRequired ? "v4_groups_requests_mode_review" : "v4_groups_requests_mode_open"))
                .font(theme.font(.xs))
                .foregroundColor(theme.colors.textSecondary)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(EdgeInsets(top: 4, leading: 32, bottom: 10, trailing: 32))
            if let errorMessage { V4GroupErrorText(text: errorMessage) }
            if shown.isEmpty {
                V4EmptyState(
                    icon: tab == .pending ? "user_check" : "history",
                    title: RedCodeL10n.string(tab == .pending ? "v4_groups_requests_empty" : "v4_groups_requests_empty_done"),
                    message: tab == .pending ? RedCodeL10n.string("v4_groups_requests_empty_text") : nil
                )
            } else {
                ForEach(shown) { item in card(item) }
            }
        }
    }

    private func card(_ item: V4GroupRequestItem) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 8) {
                V4GroupMemberRow(model: item.applicant, showsTags: false, action: nil) {
                    avatars.user(item.applicant.userID, item.applicant.title, size: 42)
                }
                Text(verbatim: item.time).font(theme.font(.xs)).foregroundColor(theme.colors.textSecondary).padding(.trailing, 14)
            }
            if let message = item.message, !message.isEmpty {
                Text(verbatim: message)
                    .font(theme.font(.md))
                    .foregroundColor(theme.colors.text)
                    .padding(.horizontal, 12)
                    .padding(.vertical, 8)
                    .background(
                        UnevenRoundedRectangleShape(topLeading: 4, rest: 14).fill(theme.colors.bgSecondary)
                    )
                    .padding(.leading, 68)
                    .padding(.trailing, 14)
                    .padding(.bottom, 10)
            }
            if item.status == .pending {
                HStack(spacing: 8) {
                    V4Button(RedCodeL10n.string("group_decline"), kind: .ghost, size: .alert) { actions.reject(item) }
                    V4Button(RedCodeL10n.string("v4_groups_approve")) { actions.approve(item) }
                        .frame(maxWidth: .infinity)
                }
                .disabled(busyIDs.contains(item.id))
                .padding(.leading, 68)
                .padding(.trailing, 14)
                .padding(.bottom, 12)
            } else {
                HStack(spacing: 4) {
                    V4Icon(item.status == .approved ? "check" : "close", size: .xs)
                    Text(verbatim: RedCodeL10n.string(item.status == .approved ? "v4_groups_approved" : "group_request_rejected"))
                }
                .font(theme.font(.sm, weight: .semibold))
                .foregroundColor(item.status == .approved ? theme.colors.success : theme.colors.textSecondary)
                .padding(.leading, 68)
                .padding(.bottom, 12)
            }
        }
        .background(theme.surfaces.section)
        .clipShape(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous))
        .padding(.horizontal, 16)
        .padding(.bottom, 12)
        .accessibilityIdentifier("v4-group-request-\(item.id)")
    }
}

/// 左上角小圆角、其余大圆角（原型 `.gx-req-msg` 4px 14px 14px 14px）。
struct UnevenRoundedRectangleShape: Shape {
    let topLeading: CGFloat
    let rest: CGFloat

    func path(in rect: CGRect) -> Path {
        var path = Path()
        let tl = min(topLeading, rect.height / 2)
        let r = min(rest, rect.height / 2)
        path.move(to: CGPoint(x: rect.minX + tl, y: rect.minY))
        path.addLine(to: CGPoint(x: rect.maxX - r, y: rect.minY))
        path.addArc(center: CGPoint(x: rect.maxX - r, y: rect.minY + r), radius: r, startAngle: .degrees(-90), endAngle: .degrees(0), clockwise: false)
        path.addLine(to: CGPoint(x: rect.maxX, y: rect.maxY - r))
        path.addArc(center: CGPoint(x: rect.maxX - r, y: rect.maxY - r), radius: r, startAngle: .degrees(0), endAngle: .degrees(90), clockwise: false)
        path.addLine(to: CGPoint(x: rect.minX + r, y: rect.maxY))
        path.addArc(center: CGPoint(x: rect.minX + r, y: rect.maxY - r), radius: r, startAngle: .degrees(90), endAngle: .degrees(180), clockwise: false)
        path.addLine(to: CGPoint(x: rect.minX, y: rect.minY + tl))
        path.addArc(center: CGPoint(x: rect.minX + tl, y: rect.minY + tl), radius: tl, startAngle: .degrees(180), endAngle: .degrees(270), clockwise: false)
        path.closeSubpath()
        return path
    }
}

// MARK: - 邀请链接

struct V4InviteLinkRowModel: Identifiable, Equatable {
    let id: String
    let display: String
    let shareURL: String
    let state: V4InviteLinkState
    let expiry: String
    let usage: String
    let requireReview: Bool
}

struct V4InviteLinksContent: View {
    struct Actions {
        var back: () -> Void = {}
        var copy: (String) -> Void = { _ in }
        var share: (String) -> Void = { _ in }
        var editExpiry: () -> Void = {}
        var editLimit: () -> Void = {}
        var toggleReview: (Bool) -> Void = { _ in }
        var create: () -> Void = {}
        var reset: (String) -> Void = { _ in }
        var delete: (String) -> Void = { _ in }
        var retry: () -> Void = {}
    }

    let groupName: String
    let roomID: String
    let phase: V4InviteLinksController.Phase
    let current: V4InviteLinkRowModel?
    let currentShareURL: String?
    let others: [V4InviteLinkRowModel]
    let draft: V4InviteLinkDraft
    let joinApprovalRequired: Bool
    let canCreateMore: Bool
    let isCreating: Bool
    let busyLinkID: String?
    let errorMessage: String?
    let qrImage: CGImage?
    /// 二维码卡片（快照“其他链接”场景关掉以露出状态列表）。
    var showsQR = true
    let actions: Actions
    let avatars: V4GroupAvatars

    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4GroupPage(title: RedCodeL10n.string("v4_groups_invite_link"), onBack: actions.back) {
            EmptyView()
        } content: {
            switch phase {
            case .idle, .loading:
                V4GroupSkeleton(rows: 3)
            case .unsupported:
                V4EmptyState(icon: "link", title: RedCodeL10n.string("v4_groups_link_unsupported"), tone: .error)
            case .failed(let message):
                V4EmptyState(
                    icon: "alert", title: RedCodeL10n.string("v4_groups_link_load_failed"), message: message,
                    actionTitle: RedCodeL10n.string("group_retry"), tone: .error, action: actions.retry
                )
            case .loaded:
                loaded
            }
        }
    }

    @ViewBuilder
    private var loaded: some View {
        if let current, let url = currentShareURL {
            linkCard(current, url: url)
            if showsQR { qrCard }
        } else {
            V4EmptyState(
                icon: "link", title: RedCodeL10n.string("v4_groups_link_none_title"),
                message: RedCodeL10n.string("v4_groups_link_none_text")
            )
            .padding(.vertical, -24)
        }
        if let errorMessage { V4GroupErrorText(text: errorMessage) }
        V4Section(
            RedCodeL10n.string("v4_groups_link_settings"),
            footer: joinApprovalRequired ? RedCodeL10n.string("v4_groups_link_review_forced") : RedCodeL10n.string("v4_groups_link_settings_foot")
        ) {
            V4SettingsRow(RedCodeL10n.string("v4_groups_link_expiry"), leading: .tinted("clock", .blue), trailing: .value(draft.expiryTitle, chevron: true), action: actions.editExpiry)
                .accessibilityIdentifier("v4-invite-expiry")
            V4SettingsRow(RedCodeL10n.string("v4_groups_link_limit"), leading: .tinted("users", .green), trailing: .value(draft.limitTitle, chevron: true), separator: true, action: actions.editLimit)
                .accessibilityIdentifier("v4-invite-limit")
            V4SettingsRow(
                RedCodeL10n.string("v4_groups_link_review"), leading: .tinted("shield", .orange),
                trailing: .toggle(Binding(get: { draft.requireReview || joinApprovalRequired }, set: { actions.toggleReview($0) })),
                separator: true
            )
            .disabled(joinApprovalRequired)
            .accessibilityIdentifier("v4-invite-review")
        }
        V4Section(footer: canCreateMore ? RedCodeL10n.string("v4_groups_link_create_foot") : RedCodeL10n.string("v4_groups_link_error_max")) {
            V4SettingsRow(
                RedCodeL10n.string(current == nil ? "v4_groups_link_create" : "v4_groups_link_create_new"),
                leading: .icon("plus"), tone: .accent, action: actions.create
            )
            .disabled(isCreating || !canCreateMore)
            .accessibilityIdentifier("v4-invite-create")
        }
        if !others.isEmpty {
            V4Section(RedCodeL10n.string("v4_groups_link_others"), footer: RedCodeL10n.string("v4_groups_link_others_foot")) {
                ForEach(Array(others.enumerated()), id: \.element.id) { index, link in
                    otherRow(link, separator: index > 0)
                }
            }
        }
    }

    private func linkCard(_ link: V4InviteLinkRowModel, url: String) -> some View {
        VStack(spacing: 12) {
            HStack(spacing: 8) {
                Text(verbatim: link.display)
                    .font(theme.font(.lg, weight: .medium))
                    .foregroundColor(theme.colors.text)
                    .lineLimit(1)
                    .truncationMode(.middle)
                    .frame(maxWidth: .infinity, alignment: .leading)
                V4GroupIconButton(icon: "copy", label: RedCodeL10n.string("v4_groups_link_copy")) { actions.copy(url) }
            }
            .padding(.leading, 14)
            .padding(.trailing, 6)
            .frame(height: 48)
            .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.colors.bgSecondary))
            HStack(spacing: 6) {
                V4GroupTag(text: RedCodeL10n.string(link.state.titleKey), kind: .admin)
                Text(verbatim: [link.expiry, link.usage].joined(separator: " · "))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
                Spacer(minLength: 0)
            }
            HStack(spacing: 10) {
                V4Button(RedCodeL10n.string("v4_groups_link_copy"), size: .alert) { actions.copy(url) }
                    .accessibilityIdentifier("v4-invite-copy")
                V4Button(RedCodeL10n.string("v4_groups_link_share"), kind: .ghost, size: .alert) { actions.share(url) }
                    .accessibilityIdentifier("v4-invite-share")
            }
            HStack(spacing: 10) {
                V4Button(RedCodeL10n.string("v4_groups_link_reset"), icon: "refresh", kind: .secondary, size: .alert) { actions.reset(link.id) }
                    .accessibilityIdentifier("v4-invite-reset")
                V4Button(RedCodeL10n.string("v4_groups_link_delete"), icon: "trash", kind: .secondary, size: .alert) { actions.delete(link.id) }
                    .accessibilityIdentifier("v4-invite-delete")
            }
            .disabled(busyLinkID != nil)
        }
        .padding(14)
        .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
        .padding(.horizontal, 16)
        .padding(.top, 6)
        .padding(.bottom, 14)
        .accessibilityIdentifier("v4-invite-current")
    }

    @ViewBuilder
    private var qrCard: some View {
        VStack(spacing: 8) {
            Group {
                if let qrImage {
                    Image(decorative: qrImage, scale: 1).interpolation(.none).resizable()
                } else {
                    RoundedRectangle(cornerRadius: 8).fill(Color.black.opacity(0.06))
                }
            }
            .frame(width: 180, height: 180)
            .padding(12)
            .background(RoundedRectangle(cornerRadius: 16, style: .continuous).fill(Color.white))
            HStack(spacing: 8) {
                avatars.room(roomID, groupName, objectKey: nil, url: nil, size: 28)
                Text(verbatim: groupName).font(theme.font(.md, weight: .semibold)).foregroundColor(theme.colors.text).lineLimit(1)
            }
            Text(verbatim: RedCodeL10n.string("v4_groups_link_qr_hint"))
                .font(theme.font(.xs))
                .foregroundColor(theme.colors.textSecondary)
        }
        .frame(maxWidth: .infinity)
        .padding(.bottom, 18)
    }

    private func otherRow(_ link: V4InviteLinkRowModel, separator: Bool) -> some View {
        HStack(spacing: 10) {
            VStack(alignment: .leading, spacing: 3) {
                Text(verbatim: link.display)
                    .strikethrough(link.state == .revoked || link.state == .dissolved, color: theme.colors.textTertiary)
                    .font(theme.font(.md))
                    .foregroundColor(link.state.isUsable ? theme.colors.text : theme.colors.textSecondary)
                    .lineLimit(1)
                    .truncationMode(.middle)
                HStack(spacing: 6) {
                    V4GroupTag(text: RedCodeL10n.string(link.state.titleKey), kind: tagKind(link.state))
                    Text(verbatim: link.state == .expired ? link.usage : [link.expiry, link.usage].joined(separator: " · "))
                        .font(theme.font(.xs))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineLimit(1)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            if link.state.isUsable {
                V4GroupIconButton(icon: "copy", label: RedCodeL10n.string("v4_groups_link_copy")) { actions.copy(link.shareURL) }
            }
            if link.state != .dissolved {
                V4GroupIconButton(icon: "trash", label: RedCodeL10n.string("v4_groups_link_delete")) { actions.delete(link.id) }
                    .disabled(busyLinkID != nil)
            }
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
        .overlay(alignment: .top) {
            if separator { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 14) }
        }
        .accessibilityIdentifier("v4-invite-link-\(link.id)")
    }

    private func tagKind(_ state: V4InviteLinkState) -> V4GroupTag.Kind {
        switch state {
        case .active: .admin
        case .full, .expired: .plain
        case .revoked, .dissolved: .muted
        }
    }
}
