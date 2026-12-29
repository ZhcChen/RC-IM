import SwiftUI
import RedCodeNetworking
#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

// v4 群组模块容器：把 `GroupManagementController` 等现有控制器的数据装配成页面模型，处理导航、弹层与动作。
// 群资料（`GroupSettingsView`）与管理中心共用同一组子页目的地（`V4GroupHost`）。

// MARK: - 子页目的地

enum V4GroupRoute: Hashable, Identifiable {
    case manage, members, removeMembers, addMembers, announcement, rules, inviteLinks, requests, approvals
    case admins, mutes, bans, logs, report, editName, editDescription, transfer

    var id: Self { self }
}

/// 群资料与管理中心共用的依赖与目的地构造。
struct V4GroupHost {
    let controller: GroupManagementController
    let authController: AuthController
    let chatListController: ChatListController
    let contactsController: ContactsController
    let chat: ChatSummary
    var directContact: GroupDirectContactActions?
    var onLeft: () -> Void = {}

    var roomID: String { chat.roomID }

    @MainActor
    var avatarContext: ChatAvatarContext {
        ChatAvatarContext(token: authController.session?.token, mediaAPI: controller.mediaAPI, avatarCache: controller.avatarCache)
    }

    @MainActor
    var avatars: V4GroupAvatars {
        V4GroupAvatars(context: avatarContext, members: controller.members, contacts: contactsController.contacts)
    }

    @MainActor
    var policy: GroupPolicy { controller.policy(currentUserID: authController.groupUserID) }

    @MainActor
    var permissions: V4GroupPermissions {
        V4GroupPermissions(policy: policy, inviteLinksSupported: controller.inviteLinksAvailable)
    }

    @MainActor
    var memberRows: [V4GroupMemberRowModel] {
        V4GroupMemberRowModel.rows(
            members: controller.members,
            policy: policy,
            remarks: controller.memberRemarks,
            mutedUserIDs: Set(controller.mutes.filter(\.isActive).map(\.userID))
        )
    }

    @MainActor @ViewBuilder
    func destination(_ route: V4GroupRoute) -> some View {
        switch route {
        case .manage:
            V4GroupManageView(host: self)
        case .members:
            GroupMembersView(
                controller: controller, authController: authController, roomID: roomID, directContact: directContact,
                chatListController: chatListController, contactsController: contactsController
            )
        case .removeMembers:
            GroupMembersView(controller: controller, authController: authController, roomID: roomID, startInRemoval: true)
        case .addMembers:
            AddGroupMembersView(controller: controller, authController: authController, contactsController: contactsController, roomID: roomID)
        case .announcement:
            V4GroupAnnouncementView(host: self)
        case .rules:
            V4GroupRulesView(host: self)
        case .inviteLinks:
            if let links = controller.makeInviteLinksController(roomID: roomID) {
                V4InviteLinksView(host: self, linksController: links)
            }
        case .requests:
            GroupJoinRequestsView(controller: controller, authController: authController, roomID: roomID)
        case .approvals:
            V4GroupApprovalsView(host: self)
        case .admins:
            V4GroupAdminsView(host: self)
        case .mutes:
            V4GroupMutesView(host: self)
        case .bans:
            if let bans = controller.makeBanListController(roomID: roomID) {
                V4GroupBansView(host: self, bansController: bans)
            }
        case .logs:
            V4GroupLogsView(host: self)
        case .report:
            ReportView(
                target: .group(id: roomID, name: chat.displayName),
                authController: authController,
                contactsController: contactsController,
                backLabel: RedCodeL10n.string("contacts_report_back_to_group")
            )
        case .editName:
            V4GroupTextEditView(host: self, field: .name)
        case .editDescription:
            V4GroupTextEditView(host: self, field: .description)
        case .transfer:
            V4TransferOwnerView(host: self)
        }
    }
}

// MARK: - 剪贴板与分享

@MainActor
enum V4GroupPasteboard {
    static func copy(_ text: String) {
        #if canImport(UIKit)
        UIPasteboard.general.string = text
        #elseif canImport(AppKit)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
        #endif
    }

    static func read() -> String? {
        #if canImport(UIKit)
        return UIPasteboard.general.string
        #elseif canImport(AppKit)
        return NSPasteboard.general.string(forType: .string)
        #else
        return nil
        #endif
    }
}

struct V4ShareItem: Identifiable {
    let id = UUID()
    let text: String
}

extension View {
    /// 系统分享面板（iOS 15 兼容，不用 ShareLink）；macOS 宿主上为空操作。
    @ViewBuilder
    func v4ShareSheet(_ item: Binding<V4ShareItem?>) -> some View {
        #if canImport(UIKit)
        sheet(item: item) { share in ActivityShareSheet(items: [share.text]) }
        #else
        self
        #endif
    }
}

// MARK: - 成员操作菜单（群资料 / 成员列表共用）

struct V4GroupMemberMenu: ViewModifier {
    let host: V4GroupHost
    @Binding var target: V4GroupMemberRowModel?
    @Binding var toast: String?

    @State private var contactTarget: GroupContactTarget?
    @State private var muteTarget: V4GroupMemberRowModel?
    @State private var removeTarget: V4GroupMemberRowModel?
    @State private var banTarget: V4GroupMemberRowModel?

    static let muteHours: [Int] = [1, 24, 168, 720, 0]

    func body(content: Content) -> some View {
        content
            .v4ActionSheet(
                isPresented: Binding(get: { target != nil }, set: { if !$0 { target = nil } }),
                title: target.map { [$0.title, $0.handle].compactMap { $0 }.joined(separator: " · ") },
                actions: target.map(actions(for:)) ?? []
            )
            .v4ActionSheet(
                isPresented: Binding(get: { muteTarget != nil }, set: { if !$0 { muteTarget = nil } }),
                title: muteTarget.map { RedCodeL10n.format("v4_groups_mute_title", $0.title) },
                actions: muteActions()
            )
            .alert(
                RedCodeL10n.string("group_remove_members_title"),
                isPresented: Binding(get: { removeTarget != nil }, set: { if !$0 { removeTarget = nil } })
            ) {
                Button(RedCodeL10n.string("group_remove"), role: .destructive) {
                    if let member = removeTarget { Task { await remove(member) } }
                    removeTarget = nil
                }
                Button(RedCodeL10n.string("cancel"), role: .cancel) { removeTarget = nil }
            } message: {
                Text(verbatim: "\(RedCodeL10n.format("v4_groups_remove_confirm", removeTarget?.title ?? ""))\n\n\(RedCodeL10n.string("v4_groups_remove_body"))")
            }
            .alert(
                banTarget.map { RedCodeL10n.format("v4_groups_ban_title", $0.title) } ?? "",
                isPresented: Binding(get: { banTarget != nil }, set: { if !$0 { banTarget = nil } })
            ) {
                Button(RedCodeL10n.string("v4_groups_ban_confirm"), role: .destructive) {
                    if let member = banTarget { Task { await ban(member) } }
                    banTarget = nil
                }
                Button(RedCodeL10n.string("cancel"), role: .cancel) { banTarget = nil }
            } message: {
                Text(verbatim: RedCodeL10n.string("v4_groups_ban_body"))
            }
            .groupDirectContact(target: $contactTarget, actions: host.directContact)
    }

    @MainActor
    private func actions(for member: V4GroupMemberRowModel) -> [V4SheetAction] {
        var items: [V4SheetAction] = []
        if let directContact = host.directContact,
           case let .contact(roomMember) = host.policy.memberTapAction(
               userID: member.userID, members: host.controller.members,
               profileAdminOnly: directContact.profileAdminOnly(), friendIDs: directContact.friendIDs()
           ) {
            items.append(V4SheetAction(RedCodeL10n.string("group_contact_send_message"), icon: "chats") {
                contactTarget = directContact.target(for: roomMember)
            })
        }
        let permitted = host.permissions.memberActions(targetRole: member.role, isSelf: member.isSelf, isMuted: member.isMuted)
        for action in permitted {
            switch action {
            case .setAdmin:
                items.append(V4SheetAction(RedCodeL10n.string("group_appoint_admin"), icon: "crown") { Task { await setAdmin(member, on: true) } })
            case .unsetAdmin:
                items.append(V4SheetAction(RedCodeL10n.string("v4_groups_unset_admin"), icon: "crown") { Task { await setAdmin(member, on: false) } })
            case .mute:
                items.append(V4SheetAction(RedCodeL10n.string("group_mute_member"), icon: "mic_off") { muteTarget = member })
            case .unmute:
                items.append(V4SheetAction(RedCodeL10n.string("group_unmute"), icon: "mic") { Task { await unmute(member) } })
            case .remove:
                items.append(V4SheetAction(RedCodeL10n.string("v4_groups_remove_from_group"), icon: "user_minus", danger: true) { removeTarget = member })
            case .ban:
                items.append(V4SheetAction(RedCodeL10n.string("v4_groups_ban_member"), icon: "dp_ban", danger: true) { banTarget = member })
            }
        }
        return items
    }

    private func muteActions() -> [V4SheetAction] {
        Self.muteHours.map { hours in
            let title = hours == 0 ? RedCodeL10n.string("v4_groups_mute_forever") : RedCodeL10n.format("group_mute_hours", hours)
            return V4SheetAction(title, icon: hours == 0 ? "dp_ban" : "clock", danger: hours == 0) {
                if let member = muteTarget { Task { await mute(member, hours: hours) } }
            }
        }
    }

    @MainActor
    private func setAdmin(_ member: V4GroupMemberRowModel, on: Bool) async {
        guard let token = host.authController.groupToken else { return }
        do {
            if on {
                try await host.controller.appointAdmin(roomID: host.roomID, userID: member.userID, token: token)
            } else {
                try await host.controller.removeAdmin(roomID: host.roomID, adminID: member.userID, token: token)
            }
            toast = RedCodeL10n.string(on ? "v4_groups_admin_set_done" : "v4_groups_admin_unset_done")
        } catch {
            toast = host.controller.errorMessage
        }
    }

    @MainActor
    private func mute(_ member: V4GroupMemberRowModel, hours: Int) async {
        guard let token = host.authController.groupToken else { return }
        do {
            try await host.controller.muteUser(roomID: host.roomID, userID: member.userID, reason: nil, hours: hours, token: token)
            toast = RedCodeL10n.string("v4_groups_muted_done")
        } catch {
            toast = host.controller.errorMessage
        }
    }

    @MainActor
    private func unmute(_ member: V4GroupMemberRowModel) async {
        guard let token = host.authController.groupToken else { return }
        do {
            try await host.controller.unmuteUser(roomID: host.roomID, userID: member.userID, token: token)
            toast = RedCodeL10n.string("v4_groups_unmuted_done")
        } catch {
            toast = host.controller.errorMessage
        }
    }

    @MainActor
    private func remove(_ member: V4GroupMemberRowModel) async {
        guard let session = host.authController.session else { return }
        do {
            try await host.controller.removeMember(roomID: host.roomID, userID: member.userID, token: session.token, currentUserID: session.user.id)
            toast = RedCodeL10n.format("group_members_removed", 1)
        } catch {
            toast = host.controller.errorMessage
        }
    }
}

extension V4GroupMemberMenu {
    /// 封禁成功提示 / 失败原因：失败时优先显示控制器记录的服务端原因，缺省用通用文案。
    @MainActor
    private func ban(_ member: V4GroupMemberRowModel) async {
        guard let session = host.authController.session else { return }
        do {
            try await host.controller.banMember(
                roomID: host.roomID, userID: member.userID, token: session.token, currentUserID: session.user.id
            )
            toast = RedCodeL10n.format("v4_groups_ban_done", member.title)
        } catch {
            toast = host.controller.errorMessage ?? RedCodeUserText.message(for: error)
        }
    }
}

extension View {
    func v4GroupMemberMenu(host: V4GroupHost, target: Binding<V4GroupMemberRowModel?>, toast: Binding<String?>) -> some View {
        modifier(V4GroupMemberMenu(host: host, target: target, toast: toast))
    }
}

// MARK: - 群管理中心

struct V4GroupManageView: View {
    let host: V4GroupHost

    @ObservedObject private var controller: GroupManagementController
    @State private var route: V4GroupRoute?
    @State private var showDissolve = false
    @Environment(\.v4Theme) private var theme
    @State private var showAvatarPicker = false
    @State private var inviteSummary: String?
    @State private var inviteSupported: Bool
    @Environment(\.dismiss) private var dismiss

    init(host: V4GroupHost) {
        self.host = host
        _controller = ObservedObject(wrappedValue: host.controller)
        _inviteSupported = State(initialValue: host.controller.inviteLinksAvailable)
    }

    var body: some View {
        let policy = host.policy
        let group = controller.currentGroup
        let name = RedCodeUserText.localizedConversationName(group?.name ?? host.chat.displayName)
        V4GroupManageContent(
            model: V4GroupManageModel(
                roomID: host.roomID,
                name: name,
                memberCount: controller.members.isEmpty ? nil : controller.members.count,
                avatarObjectKey: group?.avatarObjectKey ?? host.chat.avatarObjectKey,
                avatarURL: group?.avatarURL ?? host.chat.avatarURL,
                role: V4GroupRole(policy.viewerRole),
                hasDescription: controller.roomDescription?.groupTrimmedNonEmpty != nil,
                hasAnnouncement: controller.announcement?.content.groupTrimmedNonEmpty != nil,
                rulesCount: controller.rules.count,
                settings: controller.settingsSnapshot?.settings,
                inviteLinksSupported: inviteSupported && policy.canManage,
                inviteLinkSummary: inviteSummary,
                pendingRequests: controller.joinRequests.filter { $0.status == .pending }.count,
                pendingApprovals: controller.pendingInviteApprovalCount,
                adminCount: policy.visibleAdmins(controller.admins).count + 1,
                mutedCount: controller.mutes.filter(\.isActive).count,
                bansSupported: policy.canManage && controller.extras != nil,
                isBusy: controller.isSaving,
                errorMessage: controller.errorMessage
            ),
            actions: actions,
            avatars: host.avatars
        )
        .redcodeNavigationDestination(item: $route) { host.destination($0) }
        .v4Toast(Binding(get: { controller.infoMessage }, set: { controller.infoMessage = $0 }))
        .sheet(isPresented: $showDissolve) {
            GroupDissolveSheet(roomName: name) {
                showDissolve = false
                Task { await dissolve() }
            } onCancel: { showDissolve = false }
            .v4Theme(theme)
        }
        #if canImport(UIKit)
        .sheet(isPresented: $showAvatarPicker) {
            GroupAvatarPicker { data in
                showAvatarPicker = false
                if let data, let token = host.authController.groupToken {
                    Task {
                        try? await controller.uploadAvatar(
                            roomID: host.roomID, data: data, fileName: "group-avatar.jpg", contentType: "image/jpeg", token: token
                        )
                    }
                }
            }
        }
        #endif
        .task { await refreshInviteSummary() }
        .onChange(of: route) { value in
            if value == nil { Task { await refreshInviteSummary() } }
        }
    }

    private var actions: V4GroupManageContent.Actions {
        var actions = V4GroupManageContent.Actions()
        actions.back = { dismiss() }
        actions.name = { route = .editName }
        #if canImport(UIKit)
        actions.avatar = { if !controller.isUploadingAvatar { showAvatarPicker = true } }
        #endif
        actions.description = { route = .editDescription }
        actions.announcement = { route = .announcement }
        actions.rules = { route = .rules }
        actions.setting = { key, value in Task { await update(key, value) } }
        actions.inviteLinks = { route = .inviteLinks }
        actions.requests = { route = .requests }
        actions.approvals = { route = .approvals }
        actions.members = { route = .members }
        actions.admins = { route = .admins }
        actions.mutes = { route = .mutes }
        actions.bans = { route = .bans }
        actions.remove = { route = .removeMembers }
        actions.logs = { route = .logs }
        actions.report = { route = .report }
        actions.transfer = { route = .transfer }
        actions.dissolve = { if host.permissions.canDissolve { showDissolve = true } }
        return actions
    }

    private func refreshInviteSummary() async {
        guard host.policy.canManage, let token = host.authController.groupToken,
              let links = controller.makeInviteLinksController(roomID: host.roomID) else { return }
        await links.load(token: token)
        inviteSupported = links.phase != .unsupported
        inviteSummary = links.currentLink.map { V4InviteLinkFormat.expiryText($0, now: links.nowDate) }
    }

    private func update(_ key: V4GroupSettingKey, _ value: Bool) async {
        guard host.policy.canEditSettings, let token = host.authController.groupToken else { return }
        try? await controller.updateSettings(
            roomID: host.roomID,
            joinApprovalRequired: key == .joinApproval ? value : nil,
            memberCanInvite: key == .memberInvite ? value : nil,
            memberCanAddFriends: key == .addFriends ? value : nil,
            memberCanPinMessages: key == .pinMessages ? value : nil,
            inviteRequiresApproval: key == .inviteApproval ? value : nil,
            memberCanCreatePolls: key == .createPolls ? value : nil,
            memberCanContactAdmins: key == .contactAdmins ? value : nil,
            token: token
        )
    }

    private func dissolve() async {
        guard let token = host.authController.groupToken else { return }
        do {
            try await controller.dissolveGroup(roomID: host.roomID, token: token)
            try host.chatListController.removeRoom(host.roomID)
            host.onLeft()
            dismiss()
        } catch {
            // 控制器已记录错误。
        }
    }
}

// MARK: - 邀请链接

struct V4InviteLinksView: View {
    let host: V4GroupHost
    @StateObject private var links: V4InviteLinksController
    @ObservedObject private var controller: GroupManagementController

    @State private var draft = V4InviteLinkDraft()
    @State private var seededDraft = false
    @State private var showExpiry = false
    @State private var showLimit = false
    @State private var showCustomLimit = false
    @State private var customLimit = ""
    @State private var resetTarget: GroupInviteLink?
    @State private var deleteTarget: GroupInviteLink?
    @State private var share: V4ShareItem?
    @Environment(\.dismiss) private var dismiss

    init(host: V4GroupHost, linksController: V4InviteLinksController) {
        self.host = host
        _links = StateObject(wrappedValue: linksController)
        _controller = ObservedObject(wrappedValue: host.controller)
    }

    var body: some View {
        let current = links.currentLink
        let now = links.nowDate
        V4InviteLinksContent(
            groupName: RedCodeUserText.localizedConversationName(controller.currentGroup?.name ?? host.chat.displayName),
            roomID: host.roomID,
            phase: links.phase,
            current: current.map { row($0, now: now) },
            currentShareURL: current.map(links.shareURL(for:)),
            others: links.otherLinks.map { row($0, now: now) },
            draft: draft,
            joinApprovalRequired: controller.settingsSnapshot?.settings.joinApprovalRequired ?? false,
            canCreateMore: links.canCreateMore,
            isCreating: links.isCreating,
            busyLinkID: links.busyLinkID,
            errorMessage: links.errorMessage,
            qrImage: current.flatMap { QrImageCodec.makeQRCode(payload: links.shareURL(for: $0), sizePx: 540) },
            actions: actions,
            avatars: host.avatars
        )
        .v4Toast($links.toast)
        .v4ActionSheet(
            isPresented: $showExpiry,
            title: RedCodeL10n.string("v4_groups_link_expiry"),
            actions: V4InviteExpiryOption.allCases.map { option in
                V4SheetAction(RedCodeL10n.string(option.titleKey), icon: "clock") { draft.expiresInSeconds = option.seconds }
            }
        )
        .v4ActionSheet(
            isPresented: $showLimit,
            title: RedCodeL10n.string("v4_groups_link_limit"),
            actions: V4InviteLinkDraft.maxUsesPresets.map { value in
                V4SheetAction(
                    value.map { RedCodeL10n.format("v4_groups_limit_people", $0) } ?? RedCodeL10n.string("v4_groups_limit_unlimited"),
                    icon: "users"
                ) { draft.maxUses = value }
            } + [V4SheetAction(RedCodeL10n.string("v4_groups_limit_custom"), icon: "pencil") {
                customLimit = draft.maxUses.map(String.init) ?? ""
                showCustomLimit = true
            }]
        )
        .alert(RedCodeL10n.string("v4_groups_limit_custom"), isPresented: $showCustomLimit) {
            TextField(RedCodeL10n.string("v4_groups_limit_custom_hint"), text: $customLimit)
            Button(RedCodeL10n.string("group_confirm")) { applyCustomLimit() }
            Button(RedCodeL10n.string("cancel"), role: .cancel) {}
        } message: {
            Text(verbatim: RedCodeL10n.string("v4_groups_limit_custom_hint"))
        }
        .alert(
            RedCodeL10n.string("v4_groups_link_reset_title"),
            isPresented: Binding(get: { resetTarget != nil }, set: { if !$0 { resetTarget = nil } })
        ) {
            Button(RedCodeL10n.string("v4_groups_link_reset"), role: .destructive) {
                if let link = resetTarget, let token = host.authController.groupToken { Task { await links.reset(link, token: token) } }
                resetTarget = nil
            }
            Button(RedCodeL10n.string("cancel"), role: .cancel) { resetTarget = nil }
        } message: {
            Text(verbatim: RedCodeL10n.string("v4_groups_link_reset_text"))
        }
        .alert(
            RedCodeL10n.string("v4_groups_link_delete_title"),
            isPresented: Binding(get: { deleteTarget != nil }, set: { if !$0 { deleteTarget = nil } })
        ) {
            Button(RedCodeL10n.string("v4_groups_link_delete"), role: .destructive) {
                if let link = deleteTarget, let token = host.authController.groupToken { Task { await links.delete(link, token: token) } }
                deleteTarget = nil
            }
            Button(RedCodeL10n.string("cancel"), role: .cancel) { deleteTarget = nil }
        } message: {
            Text(verbatim: RedCodeL10n.string("v4_groups_link_delete_text"))
        }
        .v4ShareSheet($share)
        .task { await load() }
    }

    private func row(_ link: GroupInviteLink, now: Date) -> V4InviteLinkRowModel {
        V4InviteLinkRowModel(
            id: link.id,
            display: links.displayURL(for: link),
            shareURL: links.shareURL(for: link),
            state: V4InviteLinkState.derive(link, now: now),
            expiry: V4InviteLinkFormat.expiryText(link, now: now),
            usage: V4InviteLinkFormat.usageText(link),
            requireReview: link.requireReview
        )
    }

    private var actions: V4InviteLinksContent.Actions {
        var actions = V4InviteLinksContent.Actions()
        actions.back = { dismiss() }
        actions.copy = { url in
            V4GroupPasteboard.copy(url)
            links.toast = RedCodeL10n.string("v4_groups_link_copied")
        }
        actions.share = { url in share = V4ShareItem(text: url) }
        actions.editExpiry = { showExpiry = true }
        actions.editLimit = { showLimit = true }
        actions.toggleReview = { draft.requireReview = $0 }
        actions.create = {
            guard let token = host.authController.groupToken else { return }
            Task { await links.create(draft: draft, token: token) }
        }
        actions.reset = { id in resetTarget = links.links.first { $0.id == id } }
        actions.delete = { id in deleteTarget = links.links.first { $0.id == id } }
        actions.retry = { Task { await load() } }
        return actions
    }

    private func applyCustomLimit() {
        switch V4InviteLinkDraft.parseMaxUses(customLimit) {
        case .success(let value):
            draft.maxUses = value
            links.errorMessage = nil
        case .failure(let problem):
            links.errorMessage = RedCodeL10n.string(problem.messageKey)
        }
    }

    private func load() async {
        guard let token = host.authController.groupToken else { return }
        await links.load(token: token)
        if !seededDraft, let current = links.currentLink {
            draft = V4InviteLinkDraft(link: current)
            seededDraft = true
        }
    }
}

// MARK: - 转让群主

struct V4TransferOwnerView: View {
    let host: V4GroupHost
    @ObservedObject private var controller: GroupManagementController
    @State private var query = ""
    @State private var target: V4GroupMemberRowModel?
    @Environment(\.dismiss) private var dismiss

    init(host: V4GroupHost) {
        self.host = host
        _controller = ObservedObject(wrappedValue: host.controller)
    }

    var body: some View {
        let candidates = host.memberRows.filter { !$0.isSelf && $0.role != .owner }
        let shown = V4GroupProfileContent.filter(candidates, query: query)
        let avatars = host.avatars
        V4GroupPage(title: RedCodeL10n.string("v4_groups_transfer_title"), onBack: { dismiss() }) {
            EmptyView()
        } content: {
            V4SearchField(RedCodeL10n.string("v4_groups_search_members"), text: $query)
                .padding(.horizontal, 16)
                .padding(.bottom, 12)
            if let message = controller.errorMessage { V4GroupErrorText(text: message) }
            if shown.isEmpty {
                V4EmptyState(icon: "users", title: RedCodeL10n.string("group_no_matching_members"))
            } else {
                V4Section(RedCodeL10n.string("v4_groups_transfer_pick"), footer: RedCodeL10n.string("v4_groups_transfer_foot")) {
                    ForEach(Array(shown.enumerated()), id: \.element.id) { index, member in
                        V4GroupMemberRow(model: member, separator: index > 0, action: { target = member }) {
                            avatars.user(member.userID, member.title, size: 42)
                        }
                    }
                }
            }
        }
        .alert(
            RedCodeL10n.string("group_transfer_ownership"),
            isPresented: Binding(get: { target != nil }, set: { if !$0 { target = nil } })
        ) {
            Button(RedCodeL10n.string("group_confirm"), role: .destructive) {
                if let member = target { Task { await transfer(to: member) } }
                target = nil
            }
            Button(RedCodeL10n.string("cancel"), role: .cancel) { target = nil }
        } message: {
            Text(verbatim: RedCodeL10n.format("group_transfer_warning", target?.title ?? ""))
        }
        .disabled(controller.isSaving)
    }

    private func transfer(to member: V4GroupMemberRowModel) async {
        guard host.policy.canTransferOwner, let session = host.authController.session else { return }
        do {
            try await controller.transferOwner(roomID: host.roomID, newOwnerID: member.userID, token: session.token, currentUserID: session.user.id)
            dismiss()
        } catch {
            // 控制器已记录错误。
        }
    }
}

// MARK: - 通过链接加群

/// 加群页：从链接 / 扫码 / 粘贴进入。`code` 为空时显示输入框（“通过链接加入”）；
/// 粘贴的是群 ID（v3 群二维码）时转到原有按群 ID 加群页。
public struct V4GroupJoinByLinkView: View {
    @StateObject private var controller: V4GroupJoinByLinkController
    @ObservedObject private var authController: AuthController
    @ObservedObject private var groupController: GroupManagementController
    private let showsInput: Bool
    private let onOpenChat: (ChatSummary) -> Void

    @State private var input = ""
    @State private var legacyGroupID: String?
    @Environment(\.dismiss) private var dismiss

    public init(
        controller: V4GroupJoinByLinkController,
        authController: AuthController,
        groupController: GroupManagementController,
        onOpenChat: @escaping (ChatSummary) -> Void
    ) {
        showsInput = controller.code == nil
        _controller = StateObject(wrappedValue: controller)
        _authController = ObservedObject(wrappedValue: authController)
        _groupController = ObservedObject(wrappedValue: groupController)
        self.onOpenChat = onOpenChat
    }

    public var body: some View {
        V4GroupJoinContent(
            input: showsInput ? $input : nil,
            inputInvalid: controller.inputInvalid,
            phase: controller.phase,
            isSubmitting: controller.isSubmitting,
            notice: controller.notice,
            actions: actions,
            avatars: V4GroupAvatars(context: ChatAvatarContext(
                token: authController.session?.token, mediaAPI: groupController.mediaAPI, avatarCache: groupController.avatarCache
            ))
        )
        .redcodeNavigationDestination(isPresented: Binding(get: { legacyGroupID != nil }, set: { if !$0 { legacyGroupID = nil } })) {
            if let id = legacyGroupID, let join = groupController.makeJoinController(initialGroupID: id) {
                GroupJoinView(controller: join, authController: authController, groupController: groupController, onOpenChat: onOpenChat)
            }
        }
        .task {
            if showsInput, input.isEmpty, let pasted = V4GroupPasteboard.read(), V4InviteLinkCode.code(from: pasted) != nil {
                input = pasted.trimmingCharacters(in: .whitespacesAndNewlines)
            }
            if controller.code != nil, controller.phase == .idle, let token = authController.groupToken {
                await controller.load(token: token)
            }
        }
    }

    private var actions: V4GroupJoinContent.Actions {
        var actions = V4GroupJoinContent.Actions()
        actions.back = { dismiss() }
        actions.submitInput = {
            if V4InviteLinkCode.code(from: input) == nil, let groupID = GroupJoinLink.groupID(from: input) {
                legacyGroupID = groupID
                return
            }
            guard controller.submitInput(input), let token = authController.groupToken else { return }
            Task { await controller.load(token: token) }
        }
        actions.primary = { Task { await primary() } }
        actions.retry = {
            guard let token = authController.groupToken else { return }
            Task { await controller.load(token: token) }
        }
        return actions
    }

    private func primary() async {
        guard let token = authController.groupToken else { return }
        if controller.state == .member {
            openJoined()
            return
        }
        await controller.performPrimary(token: token)
        if controller.state == .member {
            try? await groupController.refreshGroups(token: token)
            await groupController.refreshDirectory(token: token)
            openJoined()
        }
    }

    private func openJoined() {
        guard let roomID = controller.roomID else { return }
        onOpenChat(ChatSummary(roomID: roomID, displayName: controller.preview?.room?.name ?? "", roomType: .group, avatarURL: controller.preview?.room?.avatarURL))
    }
}

public extension GroupManagementController {
    /// 加群页入口：邀请码走 v4 链接加群页；群 ID（UUID）或服务端没有邀请链接接口时走原有按群 ID 加群页。
    @ViewBuilder
    func joinDestination(
        code: String?,
        authController: AuthController,
        onOpenChat: @escaping (ChatSummary) -> Void
    ) -> some View {
        let inviteCode = code.flatMap(V4InviteLinkCode.code(from:))
        if (inviteCode != nil || code == nil) && inviteLinksAvailable, let controller = makeJoinByLinkController(code: inviteCode) {
            V4GroupJoinByLinkView(controller: controller, authController: authController, groupController: self, onOpenChat: onOpenChat)
        } else if let join = makeJoinController(initialGroupID: code.flatMap(GroupJoinLink.groupID(from:)) ?? "") {
            GroupJoinView(controller: join, authController: authController, groupController: self, onOpenChat: onOpenChat)
        }
    }
}

// MARK: - 消息里的邀请链接

/// 聊天页打开加群页的路由（邀请码）。
struct V4InviteJoinRoute: Identifiable, Hashable {
    let code: String
    var id: String { code }
}

private struct V4InviteLinkOpenerKey: EnvironmentKey {
    static let defaultValue: (@MainActor @Sendable (String) -> Void)? = nil
}

extension EnvironmentValues {
    /// 点消息正文里的群邀请链接时调用（参数为邀请码）；为 nil 时按普通网址应用内打开。
    var v4InviteLinkOpener: (@MainActor @Sendable (String) -> Void)? {
        get { self[V4InviteLinkOpenerKey.self] }
        set { self[V4InviteLinkOpenerKey.self] = newValue }
    }
}
