import SwiftUI
import RedCodeNetworking

/// 群资料（011 T029 v4 重写视图层，原型 `groups.js` `viewProfile`）：头部（头像 96、群名、人数）、快捷操作（静音 / 添加 /
/// 邀请链接 / 更多）、群公告、简介与当前邀请链接、群规则 / 消息通知 / 群管理入口、成员预览（搜索、前 10 位、查看全部）、退出或解散。
/// 数据与动作沿用 `GroupManagementController`（v3 接口不变）；管理子页见 `V4GroupManageView`。
public struct GroupSettingsView: View {
    @ObservedObject private var authController: AuthController
    private let chat: ChatSummary
    @ObservedObject private var chatListController: ChatListController
    private let realtimeController: ChatRealtimeController
    @ObservedObject private var contactsController: ContactsController
    /// 清空聊天记录（群主）；由聊天详情传入，没有时不显示该项。
    private let conversation: ChatConversationController?
    /// 群内直接联系（成员列表点群主/管理员发消息）；由聊天详情传入。
    private var directContact: GroupDirectContactActions?

    @StateObject private var controller: GroupManagementController
    @State private var isPinned: Bool
    @State private var isMuted: Bool
    @State private var route: V4GroupRoute?
    @State private var memberQuery = ""
    @State private var memberTarget: V4GroupMemberRowModel?
    @State private var showMore = false
    /// 019 FR-020：群静音时长（1 小时 / 8 小时 / 1 天 / 7 天 / 永久），与私聊资料一致（011 T052）。
    @State private var showMuteDuration = false
    @State private var showLeaveConfirmation = false
    @State private var showOwnerLeave = false
    @State private var showDissolveSheet = false
    @State private var clearHistoryConfirmVisible = false
    @State private var toast: String?
    @State private var currentInviteLink: String?
    @State private var currentInviteShareURL: String?
    @State private var share: V4ShareItem?
    /// 019 FR-021（T048）：群资料媒体分段。
    @Environment(\.redCodeMessagingGaps) private var gaps
    @State private var media: RoomMediaController?

    @Environment(\.dismiss) private var dismiss

    public init(
        authController: AuthController,
        chat: ChatSummary,
        chatListController: ChatListController,
        realtimeController: ChatRealtimeController,
        contactsController: ContactsController,
        controller: GroupManagementController,
        conversation: ChatConversationController? = nil
    ) {
        self.conversation = conversation
        _authController = ObservedObject(wrappedValue: authController)
        self.chat = chat
        _chatListController = ObservedObject(wrappedValue: chatListController)
        self.realtimeController = realtimeController
        _contactsController = ObservedObject(wrappedValue: contactsController)
        _controller = StateObject(wrappedValue: controller)
        _isPinned = State(initialValue: chat.isPinned)
        _isMuted = State(initialValue: chat.isMuted)
    }

    /// 注入群内直接联系能力（聊天详情内部使用；公开初始化器保持不变）。
    func withDirectContact(_ actions: GroupDirectContactActions?) -> GroupSettingsView {
        var copy = self
        copy.directContact = actions
        return copy
    }

    private var host: V4GroupHost {
        let realtime = realtimeController
        let chats = chatListController
        return V4GroupHost(
            controller: controller, authController: authController, chatListController: chatListController,
            contactsController: contactsController, chat: chat, directContact: directContact,
            onLeft: {
                Task { await realtime.syncRooms(chats.chats.map(\.roomID), pruneMissing: true) }
            }
        )
    }

    private var policy: GroupPolicy { controller.policy(currentUserID: authController.groupUserID) }
    private var roomName: String { RedCodeUserText.localizedConversationName(controller.currentGroup?.name ?? chat.displayName) }

    public var body: some View {
        let host = self.host
        V4GroupProfileContent(
            model: model(host: host),
            memberQuery: $memberQuery,
            actions: actions(host: host),
            avatars: host.avatars,
            media: media.map { media in
                AnyView(V4ChatMediaSection(
                    controller: media,
                    token: authController.groupToken,
                    mediaAPI: gaps.mediaAPI,
                    attachmentCache: gaps.attachmentCache
                ))
            }
        )
        .redcodeNavigationDestination(item: $route) { host.destination($0) }
        .v4GroupMemberMenu(host: host, target: $memberTarget, toast: $toast)
        .v4ActionSheet(isPresented: $showMore, title: roomName, actions: moreActions(host: host))
        .v4ActionSheet(
            isPresented: $showMuteDuration,
            title: RedCodeL10n.string("v4_mute_for"),
            actions: ChatMuteDuration.allCases.map { duration in
                V4SheetAction(V4MuteDurationOptions.title(duration)) { Task { await setMute(duration) } }
            }
        )
        .v4Toast($toast)
        .v4ShareSheet($share)
        .alert(RedCodeL10n.format("group_leave_title", roomName), isPresented: $showLeaveConfirmation) {
            Button(groupL10n("group_leave_chat"), role: .destructive) { Task { await leaveGroup() } }
            Button(groupL10n("cancel"), role: .cancel) {}
        } message: {
            Text(groupL10n("group_leave_body"))
        }
        .alert(RedCodeL10n.string("v4_groups_owner_leave_title"), isPresented: $showOwnerLeave) {
            Button(RedCodeL10n.string("v4_groups_go_manage")) { route = .manage }
            Button(groupL10n("cancel"), role: .cancel) {}
        } message: {
            Text(RedCodeL10n.string("v4_groups_owner_leave_text"))
        }
        .alert(RedCodeL10n.string("chat_clear_history"), isPresented: $clearHistoryConfirmVisible) {
            Button(RedCodeL10n.string("chat_cancel"), role: .cancel) {}
            Button(RedCodeL10n.string("chat_clear"), role: .destructive) {
                guard let token = authController.session?.token, let conversation else { return }
                Task { await conversation.clearHistory(token: token) }
            }
        } message: {
            Text(RedCodeL10n.string("chat_clear_history_warning"))
        }
        .sheet(isPresented: $showDissolveSheet) {
            GroupDissolveSheet(roomName: roomName) {
                showDissolveSheet = false
                Task { await dissolveGroup() }
            } onCancel: {
                showDissolveSheet = false
            }
        }
        .onChange(of: controller.infoMessage) { message in
            if let message {
                toast = message
                controller.clearInfoMessage()
            }
        }
        .task { await conversation?.refreshPermission() }
        .task {
            if media == nil {
                // 每次请求取当前令牌（刷新后不再先 401 再重试，审查 L7）。
                let auth = authController
                media = RoomMediaController(
                    roomID: chat.roomID, api: gaps.api, messageCacheStore: gaps.messageCache,
                    token: { [weak auth] in auth?.groupToken }
                )
            }
        }
        .task {
            realtimeController.attachGroupController(controller, roomID: chat.roomID)
            await load()
        }
        .onChange(of: route) { value in
            if value == nil { Task { await refreshInviteLink() } }
        }
        .onDisappear {
            realtimeController.detachGroupController(controller)
        }
        // 群成员名单按「好友备注 > 昵称 > 账号」显示：联系人变化（含备注修改）时同步到群管理控制器。
        .onReceive(contactsController.$contacts) { contacts in
            controller.updateMemberRemarks(contacts: contacts)
        }
    }

    private func model(host: V4GroupHost) -> V4GroupProfileModel {
        let announcement = controller.announcement
        let meta: String? = announcement.flatMap { item in
            let by = item.updatedBy.isEmpty ? item.createdBy : item.updatedBy
            let parts: [String?] = [
                by.isEmpty ? nil : controller.memberName(by, contacts: contactsController.contacts),
                groupTimeText(item.updatedAt ?? item.createdAt).groupTrimmedNonEmpty,
            ]
            return parts.compactMap { $0 }.joined(separator: " · ").groupTrimmedNonEmpty
        }
        let showsError = controller.currentGroup == nil || controller.errorMessage != nil
        return V4GroupProfileModel(
            roomID: chat.roomID,
            name: roomName,
            memberCount: controller.members.isEmpty ? nil : controller.members.count,
            avatarObjectKey: controller.currentGroup?.avatarObjectKey ?? chat.avatarObjectKey,
            avatarURL: controller.currentGroup?.avatarURL ?? chat.avatarURL,
            description: controller.roomDescription,
            announcement: announcement?.content.groupTrimmedNonEmpty,
            announcementMeta: meta,
            inviteLink: host.permissions.canManageInviteLinks ? currentInviteLink : nil,
            rulesCount: controller.rules.count,
            isMuted: isMuted,
            permissions: host.permissions,
            pendingCount: controller.joinRequests.filter { $0.status == .pending }.count + controller.pendingInviteApprovalCount,
            members: host.memberRows,
            errorMessage: showsError ? controller.errorMessage : nil,
            isLoading: controller.isLoading
        )
    }

    private func actions(host: V4GroupHost) -> V4GroupProfileContent.Actions {
        var actions = V4GroupProfileContent.Actions()
        actions.back = { dismiss() }
        actions.toggleMute = {
            // 支持静音时长的服务端：静音先选时长，取消静音直接生效；旧服务端只切开关。
            if !isMuted, supportsMuteDuration {
                showMuteDuration = true
            } else if isMuted, supportsMuteDuration {
                Task { await setMute(nil) }
            } else {
                Task { await updateMuted(!isMuted) }
            }
        }
        actions.add = { route = .addMembers }
        actions.more = { showMore = true }
        actions.announcement = { route = .announcement }
        actions.copyLink = {
            guard let url = currentInviteShareURL else { return }
            V4GroupPasteboard.copy(url)
            toast = RedCodeL10n.string("v4_groups_link_copied")
        }
        actions.invite = { route = .inviteLinks }
        actions.rules = { route = .rules }
        actions.manage = { route = .manage }
        actions.member = { member in open(member, host: host) }
        actions.allMembers = { route = .members }
        actions.leave = { if host.permissions.canLeave { showLeaveConfirmation = true } else { showOwnerLeave = true } }
        actions.dissolve = { if host.permissions.canDissolve { showDissolveSheet = true } }
        actions.retry = { Task { await load() } }
        return actions
    }

    /// 点成员：有管理操作时弹操作菜单（含发消息）；否则按群内直接联系 / 群成员资料开关（40305）处理。
    private func open(_ member: V4GroupMemberRowModel, host: V4GroupHost) {
        let permitted = host.permissions.memberActions(targetRole: member.role, isSelf: member.isSelf, isMuted: member.isMuted)
        if !permitted.isEmpty {
            memberTarget = member
            return
        }
        guard let directContact else { return }
        switch policy.memberTapAction(
            userID: member.userID, members: controller.members,
            profileAdminOnly: directContact.profileAdminOnly(), friendIDs: directContact.friendIDs()
        ) {
        case .contact:
            memberTarget = member
        case .restricted:
            toast = RedCodeUserText.memberProfileRestrictedMessage
        case .none:
            break
        }
    }

    private func moreActions(host: V4GroupHost) -> [V4SheetAction] {
        var items: [V4SheetAction] = []
        if let url = currentInviteShareURL, host.permissions.canManageInviteLinks {
            items.append(V4SheetAction(RedCodeL10n.string("v4_groups_share_group"), icon: "share") { share = V4ShareItem(text: url) })
        }
        items.append(V4SheetAction(RedCodeL10n.string(isPinned ? "v4_groups_unpin_chat" : "group_pin_chat"), icon: isPinned ? "unpin" : "pin") {
            Task { await updatePinned(!isPinned) }
        })
        items.append(V4SheetAction(
            RedCodeL10n.string(controller.isFavorite(roomID: chat.roomID) ? "v4_groups_unfavorite" : "group_favorite_chat"), icon: "star"
        ) { Task { await toggleFavorite() } })
        if let conversation, conversation.canClearHistory {
            items.append(V4SheetAction(RedCodeL10n.string("chat_clear_history"), icon: "trash") { clearHistoryConfirmVisible = true })
        }
        items.append(V4SheetAction(RedCodeL10n.string("contacts_report_group_entry"), icon: "flag_mobile") { route = .report })
        if host.permissions.canLeave {
            items.append(V4SheetAction(RedCodeL10n.string("v4_groups_leave"), icon: "logout", danger: true) { showLeaveConfirmation = true })
        }
        return items
    }

    // MARK: - 动作

    private func load() async {
        await groupReload(controller: controller, authController: authController, roomID: chat.roomID)
        // 本地缓存的联系人不含备注：拉一次远端好友列表补齐；失败时成员名退化为昵称/账号。
        if let token = authController.groupToken {
            try? await contactsController.refreshContacts(token: token)
        }
        // 待审核数量徽标：仅群主/管理员有权限拉取。
        if policy.canReviewInviteApprovals, let token = authController.groupToken {
            await controller.refreshInviteApprovals(roomID: chat.roomID, status: "pending", token: token)
        }
        await refreshInviteLink()
    }

    /// 群主 / 管理员：取当前邀请链接（服务端没有接口时记住并隐藏入口）。
    private func refreshInviteLink() async {
        guard policy.canManage, let token = authController.groupToken,
              let links = controller.makeInviteLinksController(roomID: chat.roomID) else { return }
        await links.load(token: token)
        currentInviteLink = links.currentLink.map(links.displayURL(for:))
        currentInviteShareURL = links.currentLink.map(links.shareURL(for:))
    }

    private func toggleFavorite() async {
        guard let token = authController.groupToken else { return }
        try? await controller.toggleFavorite(roomID: chat.roomID, token: token)
    }

    private func updatePinned(_ pinned: Bool) async {
        guard let token = authController.groupToken else { return }
        let previous = isPinned
        isPinned = pinned
        do {
            try await controller.setRoomPinned(roomID: chat.roomID, pinned: pinned, token: token)
            try chatListController.updateLocalChat(roomID: chat.roomID, isPinned: pinned)
        } catch {
            isPinned = previous
        }
    }

    private var supportsMuteDuration: Bool {
        gaps.rooms != nil && gaps.chatList?.messagingGapsAPI != nil
    }

    private func setMute(_ duration: ChatMuteDuration?) async {
        guard let token = authController.groupToken, let rooms = gaps.rooms, let chatList = gaps.chatList else { return }
        let previous = isMuted
        isMuted = duration != nil
        do {
            try await chatList.setMute(roomID: chat.roomID, duration: duration, using: rooms, token: token)
        } catch {
            isMuted = previous
            toast = chatList.errorMessage ?? RedCodeUserText.message(for: error)
        }
    }

    private func updateMuted(_ muted: Bool) async {
        guard let token = authController.groupToken else { return }
        let previous = isMuted
        isMuted = muted
        do {
            try await controller.updateNotificationSettings(roomID: chat.roomID, isMuted: muted, token: token)
            try chatListController.updateLocalChat(roomID: chat.roomID, isMuted: muted)
        } catch {
            isMuted = previous
        }
    }

    private func leaveGroup() async {
        guard let token = authController.groupToken else { return }
        do {
            try await controller.leaveGroup(roomID: chat.roomID, token: token)
            try chatListController.removeRoom(chat.roomID)
            await realtimeController.syncRooms(chatListController.chats.map(\.roomID), pruneMissing: true)
            dismiss()
        } catch {
            // 控制器已记录错误。
        }
    }

    private func dissolveGroup() async {
        guard let token = authController.groupToken else { return }
        do {
            try await controller.dissolveGroup(roomID: chat.roomID, token: token)
            try chatListController.removeRoom(chat.roomID)
            await realtimeController.syncRooms(chatListController.chats.map(\.roomID), pruneMissing: true)
            dismiss()
        } catch {
            // 控制器已记录错误。
        }
    }
}

/// 解散确认（v4 外观）：不可撤销，需输入群名称确认。
struct GroupDissolveSheet: View {
    let roomName: String
    let onConfirm: () -> Void
    let onCancel: () -> Void
    @State private var typed = ""
    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4SheetPage(title: groupL10n("group_dissolve_confirm"), onClose: onCancel, closeIdentifier: "group-dissolve-cancel") {
            V4HeroHeader(
                icon: "alert",
                title: RedCodeL10n.format("group_dissolve_title", roomName),
                message: groupL10n("group_dissolve_body"),
                danger: true
            )
            V4FormField(
                placeholder: groupL10n("group_dissolve_input"),
                text: $typed,
                identifier: "group-dissolve-input",
                submitLabel: .done
            )
            V4ButtonStack {
                V4WideButton(
                    title: groupL10n("group_dissolve_confirm"),
                    kind: .danger,
                    identifier: "group-dissolve-confirm",
                    action: onConfirm
                )
                .disabled(!GroupPolicy.dissolveConfirmationMatches(typed: typed, roomName: roomName))
                V4LinkButton(title: groupL10n("cancel"), size: .md, secondary: true, identifier: "group-dissolve-cancel-link", action: onCancel)
            }
            .padding(.top, 8)
        }
    }
}
