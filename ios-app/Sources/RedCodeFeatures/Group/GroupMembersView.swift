import SwiftUI
import RedCodeNetworking

extension GroupManagementController {
    /// 成员/申请人显示名：先查群成员（好友备注 > 昵称 > 账号），其次联系人，最后用 ID 尾 8 位占位（Android groupMemberName）。
    func memberName(_ userID: String, contacts: [ContactSummary] = []) -> String {
        members.first { $0.userID == userID }.map(memberPrimaryName)
            ?? contacts.first { $0.userID == userID }?.displayName
            ?? RedCodeL10n.format("group_member_unknown", String(userID.suffix(8)))
    }

    /// 群管理成员列表 / 选成员 / 确认弹窗统一用的主名。
    func memberPrimaryName(_ member: RoomMember) -> String {
        GroupPolicy.memberPrimaryName(member, remark: memberRemarks[member.userID])
    }

    /// 区分同名的第二行小字；nil 表示不显示。
    func memberSecondaryLine(_ member: RoomMember) -> String? {
        GroupPolicy.memberSecondaryLine(member, remark: memberRemarks[member.userID])
    }

    /// 从联系人数据同步好友备注；内容不变时不触发刷新。
    func updateMemberRemarks(contacts: [ContactSummary]) {
        let remarks = GroupPolicy.memberRemarks(contacts: contacts)
        if remarks != memberRemarks { memberRemarks = remarks }
    }
}

/// 群成员列表（011 T029 v4 重写视图层，原型 `groups.js` `viewMembers`）：搜索（备注 / 昵称 / 账号）、添加成员 / 通过链接邀请、
/// “群主与管理员”“成员”两组（备注优先、角色与禁言标签）、按权限显示的“···”操作（设为 / 撤销管理员、禁言、移出）。
/// 从“移出成员”进入时为多选移出模式。群成员资料开关（40305）命中时普通成员点同群普通成员只轻提示。
struct GroupMembersView: View {
    @ObservedObject var controller: GroupManagementController
    @ObservedObject var authController: AuthController
    let roomID: String
    var startInRemoval = false
    /// 群内直接联系：由聊天详情注入；为 nil 时点成员只在有管理操作时弹菜单。
    var directContact: GroupDirectContactActions? = nil
    /// 子页（添加成员 / 邀请链接）需要的聊天列表与联系人控制器；没有时成员页不提供这两个入口的跳转。
    var chatListController: ChatListController? = nil
    var contactsController: ContactsController? = nil

    @State private var search = ""
    @State private var removing: Bool
    @State private var selected: Set<String> = []
    @State private var banSelected = false
    @State private var showRemoveConfirmation = false
    @State private var memberTarget: V4GroupMemberRowModel?
    @State private var route: V4GroupRoute?
    @State private var toast: String?
    @Environment(\.dismiss) private var dismiss

    init(
        controller: GroupManagementController,
        authController: AuthController,
        roomID: String,
        startInRemoval: Bool = false,
        directContact: GroupDirectContactActions? = nil,
        chatListController: ChatListController? = nil,
        contactsController: ContactsController? = nil
    ) {
        self.chatListController = chatListController
        self.contactsController = contactsController
        _controller = ObservedObject(wrappedValue: controller)
        _authController = ObservedObject(wrappedValue: authController)
        self.roomID = roomID
        self.startInRemoval = startInRemoval
        self.directContact = directContact
        _removing = State(initialValue: startInRemoval)
    }

    private var policy: GroupPolicy { controller.policy(currentUserID: authController.groupUserID) }

    /// 成员页不依赖聊天列表与联系人控制器之外的数据；子页（添加 / 邀请链接）沿用同一组目的地。
    private var host: V4GroupHost? {
        guard let chatList = chatListController, let contacts = contactsController else { return nil }
        return V4GroupHost(
            controller: controller, authController: authController, chatListController: chatList,
            contactsController: contacts,
            chat: ChatSummary(roomID: roomID, displayName: controller.currentGroup?.name ?? "", roomType: .group),
            directContact: directContact
        )
    }

    private var rows: [V4GroupMemberRowModel] {
        V4GroupMemberRowModel.rows(
            members: controller.members, policy: policy, remarks: controller.memberRemarks,
            mutedUserIDs: Set(controller.mutes.filter(\.isActive).map(\.userID))
        )
    }

    /// 已被移除的成员自然从选择中消失，因此批量移除成功后无需额外清理。
    private var selectedMembers: [RoomMember] {
        controller.members.filter { selected.contains($0.userID) && policy.isRemovable($0) }
    }

    private var permissions: V4GroupPermissions {
        V4GroupPermissions(policy: policy, inviteLinksSupported: controller.inviteLinksAvailable)
    }

    private var avatars: V4GroupAvatars {
        V4GroupAvatars(
            context: ChatAvatarContext(token: authController.session?.token, mediaAPI: controller.mediaAPI, avatarCache: controller.avatarCache),
            members: controller.members
        )
    }

    var body: some View {
        Group {
            if removing && policy.canRemoveMembers {
                removal
            } else {
                list
            }
        }
        .v4Toast($toast)
        .onChange(of: controller.infoMessage) { message in
            if let message {
                toast = message
                controller.clearInfoMessage()
            }
        }
        .task {
            if !policy.canRemoveMembers { removing = false }
            if controller.members.isEmpty {
                await groupReload(controller: controller, authController: authController, roomID: roomID)
                if startInRemoval && policy.canRemoveMembers { removing = true }
            }
        }
    }

    @ViewBuilder
    private var list: some View {
        let content = V4GroupMembersContent(
            members: rows,
            memberCount: controller.members.isEmpty ? nil : controller.members.count,
            query: $search,
            permissions: permissions,
            isLoading: controller.isLoading,
            actions: actions,
            avatars: avatars
        )
        if let host {
            content
                .v4GroupMemberMenu(host: host, target: $memberTarget, toast: $toast)
                .redcodeNavigationDestination(item: $route) { host.destination($0) }
        } else {
            content
        }
    }

    private var removal: some View {
        let people = rows.map { row in
            V4GroupPickPerson(
                row: row,
                disabledNote: row.role == .owner || row.isSelf ? RedCodeL10n.string("v4_groups_cannot_remove") : nil
            )
        }
        return V4GroupPickContent(
            title: RedCodeL10n.string("group_remove_members_title"),
            subtitle: RedCodeL10n.format("group_selected_count", selectedMembers.count),
            placeholder: RedCodeL10n.string("v4_groups_pick_remove_placeholder"),
            people: people,
            selected: selected,
            query: $search,
            primaryTitle: RedCodeL10n.format(banSelected ? "v4_groups_remove_ban_action" : "group_remove_action", selectedMembers.count),
            footerAction: { showRemoveConfirmation = true },
            nextAction: nil,
            isBusy: controller.isSaving,
            errorMessage: controller.errorMessage,
            footerToggle: (
                title: RedCodeL10n.string("v4_groups_remove_also_ban"),
                subtitle: RedCodeL10n.string("v4_groups_remove_also_ban_hint"),
                isOn: $banSelected
            ),
            onBack: {
                if startInRemoval { dismiss() } else { removing = false }
            },
            onToggle: { id in
                if selected.contains(id) { selected.remove(id) } else { selected.insert(id) }
            },
            avatars: avatars
        )
        .alert(groupL10n("group_remove_members_title"), isPresented: $showRemoveConfirmation) {
            Button(RedCodeL10n.string(banSelected ? "v4_groups_ban_confirm" : "group_remove"), role: .destructive) { Task { await removeSelected() } }
            Button(groupL10n("cancel"), role: .cancel) {}
        } message: {
            Text(removeConfirmationMessage)
        }
    }

    private var actions: V4GroupMembersContent.Actions {
        var actions = V4GroupMembersContent.Actions()
        actions.back = { dismiss() }
        actions.add = { route = .addMembers }
        actions.invite = { route = .inviteLinks }
        actions.remove = { removing = true }
        actions.open = { member in open(member) }
        actions.more = { member in memberTarget = member }
        return actions
    }

    /// 点成员：有管理操作时弹菜单；否则按群内直接联系规则弹菜单（发消息）；后台开启「群成员资料仅群主/管理员可见」时，
    /// 普通成员点同群普通成员只轻提示「无权查看该成员资料」；其余保持无反应。
    private func open(_ member: V4GroupMemberRowModel) {
        if !permissions.memberActions(targetRole: member.role, isSelf: member.isSelf, isMuted: member.isMuted).isEmpty {
            memberTarget = member
            return
        }
        guard let directContact else { return }
        switch policy.memberTapAction(
            userID: member.userID,
            members: controller.members,
            profileAdminOnly: directContact.profileAdminOnly(),
            friendIDs: directContact.friendIDs()
        ) {
        case .contact:
            memberTarget = member
        case .restricted:
            toast = RedCodeUserText.memberProfileRestrictedMessage
        case .none:
            break
        }
    }

    /// 确认文案后附上所选成员的主名（好友备注优先），避免同名误删。
    private var removeConfirmationMessage: String {
        let body: String
        if banSelected {
            let base = RedCodeL10n.string("v4_groups_ban_body")
            body = selectedMembers.contains(where: { $0.role != "member" })
                ? "\(base)\n\(RedCodeL10n.string("v4_groups_remove_also_ban_hint"))"
                : base
        } else {
            body = RedCodeL10n.format("group_remove_members_body", selectedMembers.count)
        }
        let names = selectedMembers.map(controller.memberPrimaryName).joined(separator: ", ")
        return names.isEmpty ? body : "\(body)\n\n\(names)"
    }

    private func removeSelected() async {
        guard let session = authController.session else { return }
        let ids = selectedMembers.map(\.userID)
        guard !ids.isEmpty else { return }
        do {
            let result = try await controller.removeMembers(
                roomID: roomID, userIDs: ids, token: session.token, currentUserID: session.user.id, ban: banSelected
            )
            selected.subtract(result.removedUserIDs)
            if result.failedUserIDs.isEmpty {
                banSelected = false
                controller.infoMessage = RedCodeL10n.format("group_members_removed", result.removedUserIDs.count)
                if startInRemoval { dismiss() } else { removing = false }
            }
        } catch {
            // 控制器已记录错误。
        }
    }
}
