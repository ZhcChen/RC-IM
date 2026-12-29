import SwiftUI
import RedCodeNetworking

// v4 群管理子页容器（011 T031 第 7 项）：从 `GroupManagementController` 取数、调用现有接口方法，
// 把结果装配成 `V4GroupManagePages.swift` 的显示模型。请求、权限（`GroupPolicy`）、错误映射与 v3 页面一致。

/// 进入子页时清掉上一页遗留的错误与提示（与 v3 `GroupPage` 一致）。
private struct V4GroupFeedbackReset: ViewModifier {
    let controller: GroupManagementController

    func body(content: Content) -> some View {
        content
            .v4Toast(Binding(get: { controller.infoMessage }, set: { controller.infoMessage = $0 }))
            .onAppear {
                controller.clearError()
                controller.clearInfoMessage()
            }
    }
}

private extension View {
    func v4GroupFeedback(_ controller: GroupManagementController) -> some View {
        modifier(V4GroupFeedbackReset(controller: controller))
    }
}

// MARK: - 群公告

struct V4GroupAnnouncementView: View {
    let host: V4GroupHost
    @ObservedObject private var controller: GroupManagementController
    @State private var editing = false
    @State private var draft = ""
    @State private var confirmDelete = false
    @Environment(\.dismiss) private var dismiss

    init(host: V4GroupHost) {
        self.host = host
        _controller = ObservedObject(wrappedValue: host.controller)
    }

    private var policy: GroupPolicy { host.policy }

    private var model: V4GroupAnnouncementModel {
        let announcement = controller.announcement
        let text = announcement?.content.groupTrimmedNonEmpty
        let authorID = announcement.map { $0.updatedBy.isEmpty ? $0.createdBy : $0.updatedBy }?.groupTrimmedNonEmpty
        let authorName = authorID.map { controller.memberName($0) }
        let time = groupTimeText(announcement?.updatedAt ?? announcement?.createdAt)
        let meta = [authorName, time.isEmpty ? nil : time].compactMap { $0 }.joined(separator: " · ")
        return V4GroupAnnouncementModel(
            text: text, meta: meta.isEmpty ? nil : meta, authorID: authorID, authorName: authorName,
            canEdit: policy.canEditAnnouncement
        )
    }

    var body: some View {
        var actions = V4GroupAnnouncementContent.Actions()
        actions.back = {
            if editing { editing = false } else { dismiss() }
        }
        actions.edit = {
            draft = controller.announcement?.content ?? ""
            editing = true
        }
        actions.publish = { Task { await save() } }
        actions.delete = { confirmDelete = true }
        return V4GroupAnnouncementContent(
            model: model, editing: editing && policy.canEditAnnouncement, draft: $draft,
            isSaving: controller.isSaving, errorMessage: controller.errorMessage,
            actions: actions, avatars: host.avatars
        )
        .v4GroupFeedback(controller)
        .onChange(of: draft) { value in
            if value.count > GroupPresentation.announcementMaxLength {
                draft = String(value.prefix(GroupPresentation.announcementMaxLength))
            }
        }
        .alert(RedCodeL10n.string("group_delete_announcement"), isPresented: $confirmDelete) {
            Button(RedCodeL10n.string("delete"), role: .destructive) { Task { await delete() } }
            Button(RedCodeL10n.string("cancel"), role: .cancel) {}
        }
        .task {
            guard let token = host.authController.groupToken else { return }
            if controller.members.isEmpty {
                await groupReload(controller: controller, authController: host.authController, roomID: host.roomID)
            } else {
                await controller.loadAnnouncement(roomID: host.roomID, token: token)
            }
        }
    }

    private func save() async {
        guard policy.canEditAnnouncement, let token = host.authController.groupToken else { return }
        if (try? await controller.saveAnnouncement(roomID: host.roomID, content: draft, token: token)) != nil {
            editing = false
        }
    }

    private func delete() async {
        guard policy.canEditAnnouncement, let token = host.authController.groupToken else { return }
        if (try? await controller.deleteAnnouncement(roomID: host.roomID, token: token)) != nil {
            draft = ""
            editing = false
        }
    }
}

// MARK: - 群规则

struct V4GroupRulesView: View {
    let host: V4GroupHost
    @ObservedObject private var controller: GroupManagementController
    @State private var editing = false
    @State private var form: V4GroupRuleFormMode?
    @State private var title = ""
    @State private var content = ""
    @State private var deleteTarget: V4GroupRuleItem?
    @Environment(\.dismiss) private var dismiss

    init(host: V4GroupHost) {
        self.host = host
        _controller = ObservedObject(wrappedValue: host.controller)
    }

    private var policy: GroupPolicy { host.policy }

    var body: some View {
        var actions = V4GroupRulesContent.Actions()
        actions.back = {
            if editing { editing = false; resetForm() } else { dismiss() }
        }
        actions.startEditing = { editing = true }
        actions.add = {
            editing = true
            resetForm()
            form = .new
        }
        actions.editRule = { rule in
            form = .edit(rule.id)
            title = rule.title
            content = rule.content
        }
        actions.toggle = { rule in Task { await setActive(rule, !rule.isActive) } }
        actions.delete = { rule in deleteTarget = rule }
        actions.move = { rule, direction in Task { await move(rule, direction) } }
        actions.submit = { Task { await submit() } }
        actions.cancelForm = { resetForm() }
        return V4GroupRulesContent(
            rules: controller.rules.map(V4GroupRuleItem.init),
            canManage: policy.canManageRules,
            editing: editing,
            form: form,
            formTitle: $title,
            formContent: $content,
            isSaving: controller.isSaving,
            errorMessage: controller.errorMessage,
            actions: actions
        )
        .v4GroupFeedback(controller)
        .alert(
            RedCodeL10n.string("delete"),
            isPresented: Binding(get: { deleteTarget != nil }, set: { if !$0 { deleteTarget = nil } })
        ) {
            Button(RedCodeL10n.string("delete"), role: .destructive) {
                if let rule = deleteTarget { Task { await delete(rule) } }
                deleteTarget = nil
            }
            Button(RedCodeL10n.string("cancel"), role: .cancel) { deleteTarget = nil }
        } message: {
            Text(verbatim: deleteTarget?.title ?? "")
        }
        .task {
            if controller.rules.isEmpty, let token = host.authController.groupToken {
                try? await controller.refreshManagementLists(roomID: host.roomID, token: token)
            }
        }
    }

    private func resetForm() {
        form = nil
        title = ""
        content = ""
    }

    private func submit() async {
        guard policy.canManageRules, let token = host.authController.groupToken, let form else { return }
        do {
            switch form {
            case let .edit(ruleID):
                try await controller.updateRule(roomID: host.roomID, ruleID: ruleID, title: title, content: content, isActive: nil, token: token)
            case .new:
                try await controller.createRule(roomID: host.roomID, title: title, content: content, token: token)
            }
            resetForm()
        } catch {
            // 控制器已记录错误。
        }
    }

    private func setActive(_ rule: V4GroupRuleItem, _ active: Bool) async {
        guard policy.canManageRules, let token = host.authController.groupToken else { return }
        try? await controller.updateRule(roomID: host.roomID, ruleID: rule.id, title: nil, content: nil, isActive: active, token: token)
    }

    private func delete(_ rule: V4GroupRuleItem) async {
        guard policy.canManageRules, let token = host.authController.groupToken else { return }
        try? await controller.deleteRule(roomID: host.roomID, ruleID: rule.id, token: token)
        if form == .edit(rule.id) { resetForm() }
    }

    private func move(_ rule: V4GroupRuleItem, _ direction: Int) async {
        guard policy.canManageRules, let token = host.authController.groupToken else { return }
        try? await controller.moveRule(roomID: host.roomID, ruleID: rule.id, direction: direction, token: token)
    }
}

// MARK: - 管理员

struct V4GroupAdminsView: View {
    let host: V4GroupHost
    @ObservedObject private var controller: GroupManagementController
    @State private var picking = false
    @State private var menuTarget: V4GroupMemberRowModel?
    @State private var transferTarget: V4GroupMemberRowModel?
    @State private var toast: String?
    @Environment(\.dismiss) private var dismiss

    init(host: V4GroupHost) {
        self.host = host
        _controller = ObservedObject(wrappedValue: host.controller)
    }

    private func row(for member: RoomMember, rows: [String: V4GroupMemberRowModel]) -> V4GroupMemberRowModel {
        rows[member.userID] ?? V4GroupMemberRowModel.make(
            member, role: V4GroupRole(member.role), remark: controller.memberRemarks[member.userID],
            isMuted: false, currentUserID: host.authController.groupUserID
        )
    }

    var body: some View {
        let policy = host.policy
        let rows = Dictionary(host.memberRows.map { ($0.userID, $0) }, uniquingKeysWith: { first, _ in first })
        let owner = controller.members.first { $0.role == "owner" }.map { row(for: $0, rows: rows) }
        let admins = policy.visibleAdmins(controller.admins).compactMap { admin in
            controller.members.first { $0.userID == admin.adminID }.map { member -> V4GroupMemberRowModel in
                let base = row(for: member, rows: rows)
                return V4GroupMemberRowModel(
                    userID: base.userID, title: base.title, originalName: base.originalName, handle: base.handle,
                    role: .admin, isMuted: base.isMuted, isSelf: base.isSelf
                )
            }
        }
        let candidates = policy.adminCandidates(members: controller.members, admins: controller.admins).map { row(for: $0, rows: rows) }
        var actions = V4GroupAdminsContent.Actions()
        actions.back = { if picking { picking = false } else { dismiss() } }
        actions.add = { picking = true }
        actions.open = { menuTarget = $0 }
        actions.appoint = { member in Task { await appoint(member) } }
        return V4GroupAdminsContent(
            owner: owner, admins: admins, candidates: candidates, picking: picking && policy.canAppointAdmins,
            canAppoint: policy.canAppointAdmins, isSaving: controller.isSaving, errorMessage: controller.errorMessage,
            actions: actions, avatars: host.avatars
        )
        .v4GroupFeedback(controller)
        .v4Toast($toast)
        .v4ActionSheet(
            isPresented: Binding(get: { menuTarget != nil }, set: { if !$0 { menuTarget = nil } }),
            title: menuTarget.map { [$0.title, $0.handle].compactMap { $0 }.joined(separator: " · ") },
            actions: menuTarget.map(menuActions(for:)) ?? []
        )
        .alert(
            RedCodeL10n.string("group_transfer_ownership"),
            isPresented: Binding(get: { transferTarget != nil }, set: { if !$0 { transferTarget = nil } })
        ) {
            Button(RedCodeL10n.string("group_confirm"), role: .destructive) {
                if let target = transferTarget { Task { await transfer(to: target) } }
                transferTarget = nil
            }
            Button(RedCodeL10n.string("cancel"), role: .cancel) { transferTarget = nil }
        } message: {
            Text(verbatim: RedCodeL10n.format("group_transfer_warning", transferTarget?.title ?? ""))
        }
    }

    private func menuActions(for member: V4GroupMemberRowModel) -> [V4SheetAction] {
        [
            V4SheetAction(RedCodeL10n.string("group_transfer_ownership"), icon: "crown") { transferTarget = member },
            V4SheetAction(RedCodeL10n.string("v4_groups_unset_admin"), icon: "user_minus", danger: true) {
                Task { await remove(member) }
            },
        ]
    }

    private func appoint(_ member: V4GroupMemberRowModel) async {
        guard host.policy.canAppointAdmins, let token = host.authController.groupToken else { return }
        if (try? await controller.appointAdmin(roomID: host.roomID, userID: member.userID, token: token)) != nil {
            picking = false
            toast = RedCodeL10n.string("v4_groups_admin_set_done")
        }
    }

    private func remove(_ member: V4GroupMemberRowModel) async {
        guard host.policy.canAppointAdmins, let token = host.authController.groupToken else { return }
        if (try? await controller.removeAdmin(roomID: host.roomID, adminID: member.userID, token: token)) != nil {
            toast = RedCodeL10n.string("v4_groups_admin_unset_done")
        }
    }

    private func transfer(to member: V4GroupMemberRowModel) async {
        guard host.policy.canTransferOwner, let session = host.authController.session else { return }
        try? await controller.transferOwner(
            roomID: host.roomID, newOwnerID: member.userID, token: session.token, currentUserID: session.user.id
        )
    }
}

// MARK: - 禁言

struct V4GroupMutesView: View {
    let host: V4GroupHost
    @ObservedObject private var controller: GroupManagementController
    @State private var picking = false
    @State private var muteTarget: V4GroupMemberRowModel?
    @State private var toast: String?
    @Environment(\.dismiss) private var dismiss

    init(host: V4GroupHost) {
        self.host = host
        _controller = ObservedObject(wrappedValue: host.controller)
    }

    var body: some View {
        let policy = host.policy
        let rows = Dictionary(host.memberRows.map { ($0.userID, $0) }, uniquingKeysWith: { first, _ in first })
        let activeMutes = controller.mutes.filter(\.isActive)
        let muted = activeMutes.map { mute -> V4GroupMuteItem in
            let row = rows[mute.userID] ?? V4GroupMemberRowModel(
                userID: mute.userID, title: controller.memberName(mute.userID), originalName: nil, handle: nil,
                role: .member, isMuted: true, isSelf: mute.userID == host.authController.groupUserID
            )
            return V4GroupMuteItem(row: row, detail: V4GroupMutePresentation.detail(mute))
        }
        let candidates = policy.muteCandidates(members: controller.members, activeMutedUserIDs: Set(activeMutes.map(\.userID)))
            .compactMap { rows[$0.userID] }
        var actions = V4GroupMutesContent.Actions()
        actions.back = { if picking { picking = false } else { dismiss() } }
        actions.toggleMuteAll = { Task { await toggleGlobalMute() } }
        actions.add = { picking = true }
        actions.unmute = { item in Task { await unmute(item.row) } }
        actions.pick = { muteTarget = $0 }
        return V4GroupMutesContent(
            muteAll: controller.settingsSnapshot?.settings.globalMuteEnabled == true,
            canMute: policy.canMute, muted: muted, candidates: candidates, picking: picking && policy.canMute,
            isSaving: controller.isSaving, errorMessage: controller.errorMessage, actions: actions, avatars: host.avatars
        )
        .v4GroupFeedback(controller)
        .v4Toast($toast)
        .v4ActionSheet(
            isPresented: Binding(get: { muteTarget != nil }, set: { if !$0 { muteTarget = nil } }),
            title: muteTarget.map { RedCodeL10n.format("v4_groups_mute_title", $0.title) },
            actions: V4GroupMemberMenu.muteHours.map { hours in
                V4SheetAction(
                    hours == 0 ? RedCodeL10n.string("v4_groups_mute_forever") : RedCodeL10n.format("group_mute_hours", hours),
                    icon: hours == 0 ? "dp_ban" : "clock", danger: hours == 0
                ) {
                    if let member = muteTarget { Task { await mute(member, hours: hours) } }
                }
            }
        )
    }

    private func mute(_ member: V4GroupMemberRowModel, hours: Int) async {
        guard host.policy.canMute, let token = host.authController.groupToken else { return }
        if (try? await controller.muteUser(roomID: host.roomID, userID: member.userID, reason: nil, hours: hours, token: token)) != nil {
            picking = false
            toast = RedCodeL10n.string("v4_groups_muted_done")
        }
    }

    private func unmute(_ member: V4GroupMemberRowModel) async {
        guard host.policy.canMute, let token = host.authController.groupToken else { return }
        if (try? await controller.unmuteUser(roomID: host.roomID, userID: member.userID, token: token)) != nil {
            toast = RedCodeL10n.string("v4_groups_unmuted_done")
        }
    }

    private func toggleGlobalMute() async {
        guard host.policy.canMute, let token = host.authController.groupToken,
              let current = controller.settingsSnapshot?.settings.globalMuteEnabled else { return }
        try? await controller.updateGlobalMute(roomID: host.roomID, enabled: !current, reason: nil, token: token)
    }
}

// MARK: - 操作日志

struct V4GroupLogsView: View {
    let host: V4GroupHost
    @ObservedObject private var controller: GroupManagementController
    @State private var filter: V4GroupLogFilter = .all
    @State private var didLoad = false
    @Environment(\.dismiss) private var dismiss

    init(host: V4GroupHost) {
        self.host = host
        _controller = ObservedObject(wrappedValue: host.controller)
    }

    var body: some View {
        let items = controller.operationLogs.map { log in
            V4GroupLogPresentation.item(log, actorName: controller.memberName(log.operatorID), targetName: { controller.memberName($0) })
        }
        let phase = V4GroupLogsPhase.resolve(
            isLoading: controller.isLoadingLogs || !didLoad, error: controller.logsError, isEmpty: items.isEmpty
        )
        var actions = V4GroupLogsContent.Actions()
        actions.back = { dismiss() }
        actions.retry = { Task { await reload() } }
        actions.loadMore = { Task { await loadMore() } }
        return V4GroupLogsContent(
            items: items, filter: $filter, phase: phase, hasMore: controller.logsHasMore,
            isLoadingMore: controller.isLoadingLogs, errorMessage: items.isEmpty ? nil : controller.logsError, actions: actions
        )
        .v4GroupFeedback(controller)
        .task {
            if controller.operationLogs.isEmpty { await reload() }
            didLoad = true
        }
    }

    private func reload() async {
        guard let token = host.authController.groupToken else { return }
        try? await controller.refreshManagementLists(roomID: host.roomID, token: token)
    }

    private func loadMore() async {
        guard let token = host.authController.groupToken else { return }
        await controller.loadMoreOperationLogs(roomID: host.roomID, token: token)
    }
}

// MARK: - 邀请审批

struct V4GroupApprovalsView: View {
    let host: V4GroupHost
    @ObservedObject private var controller: GroupManagementController
    @State private var filter: V4GroupApprovalFilter = .pending
    @State private var rejecting: V4GroupApprovalItem?
    @Environment(\.dismiss) private var dismiss

    init(host: V4GroupHost) {
        self.host = host
        _controller = ObservedObject(wrappedValue: host.controller)
    }

    var body: some View {
        let policy = host.policy
        var actions = V4GroupApprovalsContent.Actions()
        actions.back = { dismiss() }
        actions.approve = { item in Task { await review(item, approve: true, reason: nil) } }
        actions.reject = { rejecting = $0 }
        return V4GroupApprovalsContent(
            items: controller.inviteApprovals.map { V4GroupApprovalItem($0, currentUserID: host.authController.groupUserID) },
            filter: $filter,
            canReview: policy.canReviewInviteApprovals,
            isLoading: controller.isLoadingInviteApprovals,
            isSaving: controller.isSaving,
            errorMessage: controller.inviteApprovalsError ?? controller.errorMessage,
            actions: actions,
            avatars: host.avatars
        )
        .v4GroupFeedback(controller)
        .task(id: filter) { await reload() }
        .sheet(item: $rejecting) { item in
            V4GroupRejectApprovalSheet(inviter: item.inviterName, invitee: item.invitee.title) { reason in
                rejecting = nil
                Task { await review(item, approve: false, reason: reason) }
            } onCancel: {
                rejecting = nil
            }
        }
    }

    private func reload() async {
        guard let token = host.authController.groupToken else { return }
        await controller.refreshInviteApprovals(roomID: host.roomID, status: filter.rawValue, token: token)
    }

    private func review(_ item: V4GroupApprovalItem, approve: Bool, reason: String?) async {
        guard host.policy.canReviewInviteApprovals, let token = host.authController.groupToken else { return }
        // 失败（403/404 等）控制器已写入本地化错误；404 说明记录已被处理，刷新列表即可。
        _ = try? await controller.reviewInviteApproval(
            roomID: host.roomID, approvalID: item.id, approve: approve, reason: reason,
            refreshStatus: filter.rawValue, token: token
        )
        if controller.errorMessage != nil { await reload() }
    }
}

// MARK: - 群邀请收件箱

struct V4GroupInvitationsView: View {
    @ObservedObject var controller: GroupManagementController
    @ObservedObject var authController: AuthController
    @State private var openID: V4GroupInvitationRoute?
    @Environment(\.dismiss) private var dismiss

    private var avatars: V4GroupAvatars {
        V4GroupAvatars(context: ChatAvatarContext(token: authController.session?.token, mediaAPI: controller.mediaAPI, avatarCache: controller.avatarCache))
    }

    var body: some View {
        let items = controller.receivedInvitations.map(V4GroupInvitationItem.init)
        var actions = V4GroupInvitationsContent.Actions()
        actions.back = { dismiss() }
        actions.open = { openID = V4GroupInvitationRoute(id: $0.id) }
        actions.accept = { item in Task { await respond(item.id, accepted: true) } }
        actions.decline = { item in Task { await respond(item.id, accepted: false) } }
        actions.retry = { Task { await reload() } }
        return V4GroupInvitationsContent(
            phase: V4GroupInvitationsPhase.resolve(
                isLoading: controller.isLoadingInvitations, error: controller.invitationsError, isEmpty: items.isEmpty
            ),
            items: items,
            isSaving: controller.isSaving,
            errorMessage: controller.errorMessage ?? (items.isEmpty ? nil : controller.invitationsError),
            actions: actions,
            avatars: avatars
        )
        .v4GroupFeedback(controller)
        .redcodeNavigationDestination(item: $openID) { route in
            V4GroupInvitationDetailView(controller: controller, authController: authController, invitationID: route.id)
        }
        .task { await reload() }
        .onReceive(NotificationCenter.default.publisher(for: GroupInvitationNotifier.didReceiveInvitation)) { _ in
            Task { await reload() }
        }
    }

    private func reload() async {
        guard let token = authController.groupToken else { return }
        await controller.refreshInvitations(token: token)
    }

    private func respond(_ id: String, accepted: Bool) async {
        guard let token = authController.groupToken,
              let invitation = controller.receivedInvitations.first(where: { $0.id == id }) else { return }
        _ = try? await controller.respondToInvitation(invitation, accepted: accepted, token: token)
    }
}

struct V4GroupInvitationRoute: Identifiable, Hashable {
    let id: String
}

struct V4GroupInvitationDetailView: View {
    @ObservedObject var controller: GroupManagementController
    @ObservedObject var authController: AuthController
    let invitationID: String
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        let invitation = controller.receivedInvitations.first { $0.id == invitationID }
        var actions = V4GroupInvitationDetailContent.Actions()
        actions.back = { dismiss() }
        actions.accept = { Task { await respond(accepted: true) } }
        actions.decline = { Task { await respond(accepted: false) } }
        return V4GroupInvitationDetailContent(
            item: invitation.map(V4GroupInvitationItem.init),
            isSaving: controller.isSaving,
            errorMessage: controller.errorMessage,
            actions: actions,
            avatars: V4GroupAvatars(context: ChatAvatarContext(token: authController.session?.token, mediaAPI: controller.mediaAPI, avatarCache: controller.avatarCache))
        )
        .v4Toast(Binding(get: { controller.infoMessage }, set: { controller.infoMessage = $0 }))
    }

    private func respond(accepted: Bool) async {
        guard let token = authController.groupToken,
              let invitation = controller.receivedInvitations.first(where: { $0.id == invitationID }) else { return }
        _ = try? await controller.respondToInvitation(invitation, accepted: accepted, token: token)
    }
}
