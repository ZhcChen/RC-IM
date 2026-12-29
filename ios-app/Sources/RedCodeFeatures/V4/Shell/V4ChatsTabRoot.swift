import SwiftUI
import RedCodeNetworking
import RedCodeStorage

/// 聊天 Tab 根页用到的依赖：“+”菜单各项要打开的现有 v3 页面，以及打开会话所需的控制器。
@MainActor
public struct V4ChatsShellContext {
    public let authController: AuthController
    public let contactsController: ContactsController
    public let addFriendController: AddFriendController
    public let chatListController: ChatListController
    public let realtimeController: ChatRealtimeController
    public let makeGroupManagementController: (@MainActor () -> GroupManagementController)?
    public let discoverServices: DiscoverServices
    /// 聊天页装配（沿用聊天列表的同一套依赖，见 `ChatHomeView.chatDestination(for:)`）。
    public let makeChatDetail: @MainActor (ChatSummary) -> AnyView
    /// 头像加载（“新建聊天”选人页的联系人头像）；缺失时只显示首字母。
    public let mediaAPI: (any MediaAPIService)?
    public let avatarCache: AvatarFileCache?

    public init(
        authController: AuthController,
        contactsController: ContactsController,
        addFriendController: AddFriendController,
        chatListController: ChatListController,
        realtimeController: ChatRealtimeController,
        makeGroupManagementController: (@MainActor () -> GroupManagementController)?,
        discoverServices: DiscoverServices,
        makeChatDetail: @escaping @MainActor (ChatSummary) -> AnyView,
        mediaAPI: (any MediaAPIService)? = nil,
        avatarCache: AvatarFileCache? = nil
    ) {
        self.authController = authController
        self.contactsController = contactsController
        self.addFriendController = addFriendController
        self.chatListController = chatListController
        self.realtimeController = realtimeController
        self.makeGroupManagementController = makeGroupManagementController
        self.discoverServices = discoverServices
        self.makeChatDetail = makeChatDetail
        self.mediaAPI = mediaAPI
        self.avatarCache = avatarCache
    }

    /// “+”菜单显示哪些项。
    public var plusMenuEntries: [V4PlusMenuEntry] {
        V4PlusMenuEntry.available(groupsEnabled: makeGroupManagementController != nil)
    }
}

/// 聊天 Tab 根页：承载 v4 会话列表页（`ChatHomeView`，顶栏、搜索、分组与列表都由它自己画）。
///
/// “+”菜单浮层由外壳画（要盖住底栏），这里只负责打开菜单，以及把选中的项推入聊天 Tab 的导航栈：
/// 新建聊天 → `V4NewChatView`（v4 选人页），新建群组 → `CreateGroupView`，添加好友 → `AddFriendView`，
/// 扫一扫 → `ScanView`（后三项为现有 v3 页面，业务逻辑不变）。
/// 这些页面里需要“打开会话”的地方（选中联系人、建群成功、名片发消息、扫码加群成功）在本栈里接着推入聊天页，
/// 做法与联系人页相同。
public struct V4ChatsTabRoot<Chats: View>: View {
    private let context: V4ChatsShellContext
    @Binding private var route: V4PlusMenuEntry?
    /// 外部链接（URL scheme / 通用链接）要打开的加群确认页：群 ID 或邀请码（T048）。
    @Binding private var externalJoinCode: String?
    private let onOpenPlusMenu: @MainActor () -> Void
    private let chats: Chats

    @State private var activeChat: ChatSummary?
    /// 021：分栏时会话在右栏打开（非 nil），手机布局为 nil。
    @Environment(\.v4ChatPresenter) private var chatPresenter
    @State private var toast: String?

    public init(
        context: V4ChatsShellContext,
        route: Binding<V4PlusMenuEntry?>,
        externalJoinCode: Binding<String?> = .constant(nil),
        onOpenPlusMenu: @escaping @MainActor () -> Void,
        @ViewBuilder chats: () -> Chats
    ) {
        self.context = context
        _route = route
        _externalJoinCode = externalJoinCode
        self.onOpenPlusMenu = onOpenPlusMenu
        self.chats = chats()
    }

    private enum EntryRoute: Identifiable, Hashable {
        case plusMenu(V4PlusMenuEntry)
        case externalJoin(V4InviteJoinRoute)

        var id: String {
            switch self {
            case .plusMenu(let entry): "plus:\(entry.rawValue)"
            case .externalJoin(let route): "join:\(route.id)"
            }
        }
    }

    private var entryRoute: Binding<EntryRoute?> {
        Binding(
            get: {
                if let route { return .plusMenu(route) }
                if let externalJoinCode { return .externalJoin(V4InviteJoinRoute(code: externalJoinCode)) }
                return nil
            },
            set: { next in
                switch next {
                case .plusMenu(let entry):
                    route = entry
                    externalJoinCode = nil
                case .externalJoin(let join):
                    externalJoinCode = join.code
                    route = nil
                case nil:
                    route = nil
                    externalJoinCode = nil
                }
            }
        )
    }

    public var body: some View {
        chats
            .environment(\.v4ChatsShellActions, V4ChatsShellActions(
                openPlusMenu: onOpenPlusMenu,
                open: { entry in route = entry }
            ))
            .v4Toast($toast)
            // 一级入口（“+”菜单子页与外部邀请链接）合并为单一路由；activeChat 作为可叠加的二级推入单独保留。
            .redcodeNavigationDestination(item: entryRoute) { target in
                switch target {
                case .plusMenu(let entry):
                    destination(for: entry)
                case .externalJoin(let join):
                    joinGroupDestination.map { make in make(join.code) }
                }
            }
            .v4ForwardsChatRoute($activeChat, chat: { $0 })
            .redcodeNavigationDestination(isPresented: activeChatPresented) {
                if let activeChat {
                    context.makeChatDetail(activeChat)
                }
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

    /// 新建聊天、添加好友等入口页的头像加载上下文；漏传会让搜索结果 / 联系人只显示首字母占位。
    private var avatarContext: ChatAvatarContext {
        ChatAvatarContext(
            token: context.authController.session?.token,
            mediaAPI: context.mediaAPI,
            avatarCache: context.avatarCache
        )
    }

    // MARK: 目的地

    @ViewBuilder
    private func destination(for entry: V4PlusMenuEntry) -> some View {
        switch entry {
        case .newChat:
            V4NewChatView(
                contactsController: context.contactsController,
                avatarContext: avatarContext,
                shortcuts: context.plusMenuEntries.filter { $0 != .newChat },
                destination: { entry in AnyView(destination(for: entry)) },
                token: context.authController.session?.token,
                onPick: { contact in await openPrivateChat(contact) }
            )
        case .newGroup:
            if let makeGroupManagementController = context.makeGroupManagementController {
                CreateGroupView(
                    authController: context.authController,
                    contactsController: context.contactsController,
                    groupController: makeGroupManagementController(),
                    onCreated: { chat in await openGroupChat(chat) }
                )
            }
        case .addFriend:
            AddFriendView(
                authController: context.authController,
                addFriendController: context.addFriendController,
                contactsController: context.contactsController,
                actions: ContactProfileActions(
                    openChat: { contact in await openPrivateChat(contact) },
                    delete: { contact in await deleteContact(contact) }
                ),
                avatarContext: avatarContext
            )
        case .scan:
            ScanView(
                authController: context.authController,
                services: context.discoverServices,
                joinGroupDestination: joinGroupDestination
            )
        }
    }

    /// 扫到群二维码（群 ID）或群邀请链接（`/g/<code>`）后的加群页；加入成功（或已是成员）后回到聊天列表并打开该群。
    private var joinGroupDestination: ((String) -> AnyView)? {
        guard let makeGroupManagementController = context.makeGroupManagementController else { return nil }
        return { code in
            let groupController = makeGroupManagementController()
            return AnyView(
                groupController.joinDestination(code: code, authController: context.authController) { chat in
                    route = nil
                    externalJoinCode = nil
                    Task { await openGroupChat(chat) }
                }
            )
        }
    }

    // MARK: 打开会话（与联系人页同一做法）

    private func openPrivateChat(_ contact: ContactSummary) async {
        guard let token = context.authController.session?.token else { return }
        if let existing = context.chatListController.chats.first(where: {
            $0.roomType == .privateChat && $0.friendUserID == contact.userID
        }) {
            popPlusMenuPageIfSplit()
            activeChat = existing
            return
        }
        do {
            let chat = try await context.contactsController.ensurePrivateChat(contact: contact, token: token)
            try context.chatListController.upsertChatSummary(chat)
            await context.realtimeController.syncRooms(context.chatListController.chats.map(\.roomID), pruneMissing: false)
            popPlusMenuPageIfSplit()
            activeChat = chat
        } catch {
            toast = RedCodeUserText.message(for: error)
        }
    }

    private func openGroupChat(_ chat: ChatSummary) async {
        // 列表里已有这个群时用现成的会话摘要（保留未读数与预览），没有才写入新摘要。
        let existing = context.chatListController.chats.first { $0.roomID == chat.roomID }
        if existing == nil {
            do {
                try context.chatListController.upsertChatSummary(chat)
            } catch {
                // 会话缓存失败不影响群已创建 / 已加入；后续刷新会恢复。
            }
        }
        await context.realtimeController.syncRooms(context.chatListController.chats.map(\.roomID), pruneMissing: false)
        popPlusMenuPageIfSplit()
        activeChat = existing ?? chat
    }

    /// 021：分栏时会话在右栏打开，左栏收起“新建聊天 / 建群 / 扫码加群”等已推入的页面，回到会话列表。
    private func popPlusMenuPageIfSplit() {
        guard chatPresenter != nil else { return }
        route = nil
        externalJoinCode = nil
    }

    private func deleteContact(_ contact: ContactSummary) async -> Bool {
        guard let token = context.authController.session?.token else { return false }
        do {
            try await context.contactsController.deleteContact(userID: contact.userID, token: token)
            return true
        } catch {
            // 控制器已回滚并记录错误。
            return false
        }
    }
}
