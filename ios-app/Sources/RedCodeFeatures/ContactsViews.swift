import SwiftUI
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

/// 联系人 Tab（011 T028 v4 版）：界面由 `V4ContactsTabContent` 画（顶栏、搜索、入口、字母分组、索引条），
/// 本视图只负责数据与路由（好友申请、添加好友、群组、黑名单、扫一扫、资料页、打开会话），控制器与接口沿用 v3。
/// 底部给悬浮底栏留白（`v4ShellRootClearance`，不在外壳里时为 0）。
public struct ContactsHomeView: View {
    @ObservedObject private var authController: AuthController
    @ObservedObject private var chatListController: ChatListController
    private let realtimeController: ChatRealtimeController
    private let makeDetailController: @MainActor () -> ChatDetailController
    private let makeGroupManagementController: (@MainActor () -> GroupManagementController)?
    private let mediaAPI: (any MediaAPIService)?
    private let attachmentCache: AttachmentFileCache?
    /// 扫一扫所需服务；提供时顶栏左侧显示扫一扫（原型联系人页顶栏），为 nil 时不显示。
    private let discoverServices: DiscoverServices?
    /// 头像图片加载（缺失时只显示首字母）。
    private let avatarCache: AvatarFileCache?
    /// 黑名单（`GET /users/blocked`）；提供时显示“黑名单”入口与人数。
    private let makeBlockedUsersController: (() -> BlockedUsersController)?
    @ObservedObject private var notificationNavigation: NotificationNavigationController

    @StateObject private var contactsController: ContactsController
    @StateObject private var addFriendController: AddFriendController
    @State private var activeChat: ChatSummary?
    /// 021：分栏时会话在右栏打开（非 nil），手机布局为 nil。
    @Environment(\.v4ChatPresenter) private var chatPresenter
    private enum ContactsRoute: Identifiable, Hashable {
        case scan
        case requests
        case addFriend
        case createGroup
        case groupDirectory(openInvitations: Bool)
        case profile(ContactProfileSeed)
        case blocked

        var id: String {
            switch self {
            case .scan: "scan"
            case .requests: "requests"
            case .addFriend: "addFriend"
            case .createGroup: "createGroup"
            case .groupDirectory(let openInvitations): "groupDirectory:\(openInvitations)"
            case .profile(let seed): "profile:\(seed.id)"
            case .blocked: "blocked"
            }
        }
    }

    @State private var query = ""
    @State private var route: ContactsRoute?
    @State private var wasInGroupDirectory = false
    @State private var blockedCount: Int?
    @State private var toast: String?

    public init(
        authController: AuthController,
        contactsController: ContactsController,
        addFriendController: AddFriendController,
        chatListController: ChatListController,
        realtimeController: ChatRealtimeController,
        makeDetailController: @escaping @MainActor () -> ChatDetailController,
        makeGroupManagementController: (@MainActor () -> GroupManagementController)? = nil,
        mediaAPI: (any MediaAPIService)? = nil,
        attachmentCache: AttachmentFileCache? = nil,
        notificationNavigation: NotificationNavigationController? = nil,
        discoverServices: DiscoverServices? = nil,
        avatarCache: AvatarFileCache? = nil,
        makeBlockedUsersController: (() -> BlockedUsersController)? = nil
    ) {
        self.discoverServices = discoverServices
        self.avatarCache = avatarCache
        self.makeBlockedUsersController = makeBlockedUsersController
        _notificationNavigation = ObservedObject(wrappedValue: notificationNavigation ?? NotificationNavigationController())
        _authController = ObservedObject(wrappedValue: authController)
        _chatListController = ObservedObject(wrappedValue: chatListController)
        self.realtimeController = realtimeController
        self.makeDetailController = makeDetailController
        self.makeGroupManagementController = makeGroupManagementController
        self.mediaAPI = mediaAPI
        self.attachmentCache = attachmentCache
        _contactsController = StateObject(wrappedValue: contactsController)
        _addFriendController = StateObject(wrappedValue: addFriendController)
    }

    private var avatarContext: ChatAvatarContext {
        ChatAvatarContext(token: authController.session?.token, mediaAPI: mediaAPI, avatarCache: avatarCache)
    }

    public var body: some View {
        V4ContactsTabContent(
            contacts: contactsController.contacts,
            query: $query,
            entries: .init(
                pendingRequests: contactsController.pendingIncomingCount,
                blockedCount: makeBlockedUsersController == nil ? nil : (blockedCount ?? 0),
                groupsEnabled: makeGroupManagementController != nil,
                scanEnabled: discoverServices != nil
            ),
            isLoading: contactsController.isLoading,
            errorMessage: contactsController.errorMessage,
            actions: .init(
                scan: { route = .scan },
                addFriend: { route = .addFriend },
                requests: { route = .requests },
                groups: { route = .groupDirectory(openInvitations: false) },
                blocked: { route = .blocked },
                open: { route = .profile(ContactProfileSeed(contact: $0)) },
                retry: { Task { await refresh() } }
            ),
            avatar: { contact in
                V4ChatAvatarView(
                    subject: .user(id: contact.userID),
                    objectKey: contact.avatarObjectKey,
                    avatarURL: contact.avatarURL,
                    // 头像首字母按原昵称（原型 `av(id)` 取 `u.name`），备注只改标题。
                    name: contact.nickname?.isEmpty == false ? contact.nickname! : contact.username,
                    colorSeed: contact.userID,
                    size: 42,
                    context: avatarContext,
                    presenceUserID: contact.userID
                )
            }
        )
        .v4ShellRootClearance()
        .v4Toast($toast)
        .v4ForwardsChatRoute($activeChat, chat: { $0 })
        .redcodeNavigationDestination(isPresented: activeChatPresented) {
            if let activeChat {
                ChatDetailView(
                    authController: authController,
                    chat: activeChat,
                    realtimeController: realtimeController,
                    controller: makeDetailController(),
                    chatListController: chatListController,
                    makeGroupManagementController: makeGroupManagementController,
                    contactsController: contactsController,
                    mediaAPI: mediaAPI,
                    attachmentCache: attachmentCache,
                    makeDetailController: makeDetailController
                )
            }
        }
        // 一级子页合并为单一枚举路由，避免 iOS 15 NavigationView 多兄弟隐藏 NavigationLink 状态冲突；
        // activeChat 作为可叠加在任意一级子页之上的二级推入单独保留。
        .redcodeNavigationDestination(item: $route) { target in
            routeDestination(target)
        }
        .redcodeHidesNavigationBar()
        .presenceListVisibility(.contacts)
        .task {
            await loadInitialContacts()
            handleGroupInvitationDestination()
            await refreshBlockedCount()
        }
        .onChange(of: notificationNavigation.pendingDestination?.id) { _ in
            handleGroupInvitationDestination()
        }
        .onChange(of: route) { next in
            let isGroupDirectory: Bool
            if case .groupDirectory = next {
                isGroupDirectory = true
            } else {
                isGroupDirectory = false
            }
            if isGroupDirectory {
                wasInGroupDirectory = true
                return
            }
            // 从群目录/邀请页返回后，处理邀请可能已改变待处理数，重新同步联系人角标。
            guard wasInGroupDirectory else { return }
            wasInGroupDirectory = false
            if let token = authController.session?.token {
                Task { await contactsController.refreshGroupInvitationBadge(token: token) }
            }
        }
    }

    @ViewBuilder
    private func routeDestination(_ target: ContactsRoute) -> some View {
        switch target {
        case .scan:
            if let discoverServices {
                ScanView(
                    authController: authController,
                    services: discoverServices,
                    joinGroupDestination: scanJoinGroupDestination
                )
            }
        case .requests:
            FriendRequestsView(
                authController: authController,
                contactsController: contactsController,
                actions: profileActions,
                addFriendController: addFriendController,
                avatarContext: avatarContext
            )
        case .addFriend:
            AddFriendView(
                authController: authController,
                addFriendController: addFriendController,
                contactsController: contactsController,
                actions: profileActions,
                discoverServices: discoverServices,
                avatarContext: avatarContext
            )
        case .createGroup:
            if let makeGroupManagementController {
                CreateGroupView(
                    authController: authController,
                    contactsController: contactsController,
                    groupController: makeGroupManagementController(),
                    onCreated: { chat in
                        await openCreatedGroup(chat)
                    }
                )
            }
        case .groupDirectory(let openInvitations):
            if let makeGroupManagementController {
                GroupDirectoryView(
                    controller: makeGroupManagementController(),
                    authController: authController,
                    contactsController: contactsController,
                    opensInvitationsOnAppear: openInvitations,
                    onOpenChat: { chat in
                        route = nil
                        Task { await openCreatedGroup(chat) }
                    },
                    onOpenSettings: { _ in }
                )
            }
        case .profile(let seed):
            ContactProfileView(
                seed: seed,
                authController: authController,
                contactsController: contactsController,
                actions: profileActions,
                avatarContext: avatarContext
            )
        case .blocked:
            if let makeBlockedUsersController {
                V4BlockedUsersView(
                    controller: makeBlockedUsersController(),
                    authController: authController,
                    contactsController: contactsController,
                    actions: profileActions,
                    avatarContext: avatarContext,
                    onCountChange: { blockedCount = $0 }
                )
            }
        }
    }

    private var profileActions: ContactProfileActions {
        ContactProfileActions(
            openChat: { contact in await openChat(contact) },
            delete: { contact in await deleteContact(contact) }
        )
    }

    /// 扫到群二维码（群 ID）或群邀请链接（`/g/<code>`）后的加群页；加入成功（或已是成员）后回到联系人并打开该群。
    private var scanJoinGroupDestination: ((String) -> AnyView)? {
        guard let makeGroupManagementController else { return nil }
        return { code in
            let groupController = makeGroupManagementController()
            return AnyView(
                groupController.joinDestination(code: code, authController: authController) { chat in
                    route = nil
                    Task { await openJoinedGroup(chat) }
                }
            )
        }
    }

    private var activeChatPresented: Binding<Bool> {
        Binding(
            get: { activeChat != nil && chatPresenter == nil },
            set: { isPresented in
                if !isPresented {
                    activeChat = nil
                }
            }
        )
    }

    /// 点击群邀请推送/前台提醒后：打开群目录并直达群邀请页（目录已打开时重新进入也会落到邀请页）。
    private func handleGroupInvitationDestination() {
        guard makeGroupManagementController != nil,
              case .groupInvitations = notificationNavigation.pendingDestination else { return }
        _ = notificationNavigation.consumePendingDestination()
        route = .groupDirectory(openInvitations: true)
    }

    private func loadInitialContacts() async {
        do {
            try contactsController.loadCachedContacts()
        } catch {
            // 缓存读取失败不阻塞远端刷新。
        }
        await refresh()
    }

    /// 黑名单人数（入口右侧数字）；失败时不显示数字。
    private func refreshBlockedCount() async {
        guard let makeBlockedUsersController else { return }
        let controller = makeBlockedUsersController()
        await controller.refresh()
        if controller.errorMessage == nil { blockedCount = controller.users.count }
    }

    private func refresh() async {
        guard let token = authController.session?.token else {
            return
        }
        do {
            try await contactsController.refreshContacts(token: token)
        } catch {
            // 控制器已记录错误。
        }
    }

    private func openChat(_ contact: ContactSummary) async {
        guard let token = authController.session?.token else {
            return
        }
        // 会话列表里已有与对方的私聊：直接打开，不等网络（“发消息”点下去立即进入）。
        if let existing = chatListController.chats.first(where: { $0.roomType == .privateChat && $0.friendUserID == contact.userID }) {
            activeChat = existing
            return
        }
        do {
            let chat = try await contactsController.ensurePrivateChat(contact: contact, token: token)
            try chatListController.upsertChatSummary(chat)
            await realtimeController.syncRooms(chatListController.chats.map(\.roomID), pruneMissing: false)
            activeChat = chat
        } catch {
            toast = RedCodeUserText.message(for: error)
        }
    }

    private func openCreatedGroup(_ chat: ChatSummary) async {
        do {
            try chatListController.upsertChatSummary(chat)
            await realtimeController.syncRooms(chatListController.chats.map(\.roomID), pruneMissing: false)
            activeChat = chat
        } catch {
            // 会话缓存失败不影响群已创建；后续刷新会恢复。
        }
    }

    /// 扫码加群后打开群聊：列表里已有这个群时用现成的会话摘要（保留未读数与预览），没有才写入新摘要。
    private func openJoinedGroup(_ chat: ChatSummary) async {
        if let existing = chatListController.chats.first(where: { $0.roomID == chat.roomID }) {
            activeChat = existing
        } else {
            await openCreatedGroup(chat)
        }
    }

    private func deleteContact(_ contact: ContactSummary) async -> Bool {
        guard let token = authController.session?.token else {
            return false
        }
        do {
            try await contactsController.deleteContact(userID: contact.userID, token: token)
            return true
        } catch {
            // 控制器已回滚并记录错误。
            return false
        }
    }
}
