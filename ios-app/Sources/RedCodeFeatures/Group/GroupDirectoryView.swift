import SwiftUI
import RedCodeNetworking

/// 我的群组（011 T029 v4 重写视图层，原型 `groups.js` `viewGroups`）：入口区（创建群组、通过链接加入、群邀请 + 角标）、
/// “我加入的 / 我创建的”分段、群行（头像 46、群名、人数、群主标签），空 / 加载 / 错误态。点行进群聊。
/// 入口（联系人页的「我的群组」）由宿主页面提供 `onOpenChat`；`onOpenSettings` 保留签名（v4 不再在行尾放设置按钮）。
public struct GroupDirectoryView: View {
    @ObservedObject private var controller: GroupManagementController
    @ObservedObject private var authController: AuthController
    @ObservedObject private var contactsController: ContactsController
    private let opensInvitationsOnAppear: Bool
    private let onOpenChat: (ChatSummary) -> Void
    private let onOpenSettings: (ChatSummary) -> Void

    private enum DirectoryRoute: String, Identifiable, Hashable {
        case invitations
        case join
        case create

        var id: String { rawValue }
    }

    @State private var query = ""
    @State private var tab: V4GroupListTab = .joined
    @State private var route: DirectoryRoute?
    @State private var didAutoOpenInvitations = false
    @Environment(\.dismiss) private var dismiss

    public init(
        controller: GroupManagementController,
        authController: AuthController,
        contactsController: ContactsController,
        opensInvitationsOnAppear: Bool = false,
        onOpenChat: @escaping (ChatSummary) -> Void,
        onOpenSettings: @escaping (ChatSummary) -> Void
    ) {
        _controller = ObservedObject(wrappedValue: controller)
        _authController = ObservedObject(wrappedValue: authController)
        _contactsController = ObservedObject(wrappedValue: contactsController)
        self.opensInvitationsOnAppear = opensInvitationsOnAppear
        self.onOpenChat = onOpenChat
        self.onOpenSettings = onOpenSettings
    }

    private var items: [V4GroupListItem] {
        V4GroupListItem.items(
            groups: controller.groups,
            directory: controller.directoryEntries,
            currentUserID: authController.groupUserID
        )
    }

    public var body: some View {
        var actions = V4GroupListContent.Actions()
        actions.back = { dismiss() }
        actions.create = { route = .create }
        actions.joinByLink = controller.extras == nil && controller.inviteLinkAPI == nil ? nil : { route = .join }
        actions.invitations = { route = .invitations }
        actions.open = { item in
            onOpenChat(ChatSummary(
                roomID: item.roomID, displayName: item.name, roomType: .group,
                avatarURL: item.avatarURL, avatarObjectKey: item.avatarObjectKey
            ))
        }
        actions.retry = { Task { await refresh() } }
        return V4GroupListContent(
            items: items,
            tab: $tab,
            query: $query,
            pendingInvitations: controller.pendingInvitationCount(),
            isLoading: controller.isLoading || controller.isLoadingDirectory,
            errorMessage: controller.errorMessage,
            actions: actions,
            avatars: V4GroupAvatars(context: ChatAvatarContext(
                token: authController.session?.token, mediaAPI: controller.mediaAPI, avatarCache: controller.avatarCache
            ))
        )
        .redcodeNavigationDestination(item: $route) { target in
            switch target {
            case .invitations:
                V4GroupInvitationsView(controller: controller, authController: authController)
            case .join:
                controller.joinDestination(code: nil, authController: authController, onOpenChat: onOpenChat)
            case .create:
                CreateGroupView(
                    authController: authController, contactsController: contactsController,
                    groupController: controller, onCreated: { chat in onOpenChat(chat) }
                )
            }
        }
        .task {
            if opensInvitationsOnAppear && !didAutoOpenInvitations {
                didAutoOpenInvitations = true
                // 延后一轮主循环再自动 push，避免 iOS 15 上父页面推入过渡尚未结束时丢弃或立即回弹。
                DispatchQueue.main.async {
                    route = .invitations
                }
            }
            await refresh()
        }
        .onReceive(NotificationCenter.default.publisher(for: GroupInvitationNotifier.didReceiveInvitation)) { _ in
            Task { await refreshInvitationsOnly() }
        }
    }

    private func refreshInvitationsOnly() async {
        // 邀请页已打开时由它自己重新加载，避免重复请求。
        guard route != .invitations, let token = authController.groupToken else { return }
        await controller.refreshInvitations(token: token)
    }

    private func refresh() async {
        guard let token = authController.groupToken else { return }
        try? controller.loadCachedGroups()
        try? await controller.refreshGroups(token: token)
        await controller.refreshDirectory(token: token)
        await controller.refreshInvitations(token: token)
    }
}
