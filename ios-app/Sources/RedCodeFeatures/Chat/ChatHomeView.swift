import Combine
import SwiftUI
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

private struct NotificationChatRoute: Identifiable, Hashable {
    let roomID: String
    let displayName: String
    let roomType: ChatType
    let friendUserID: String?
    let avatarURL: String?
    let avatarObjectKey: String?
    let unreadCount: Int
    let lastReadMessageID: String?
    let lastReadAt: Date?
    /// 024：进入时的未读 @ 数与最早一条未读 @，聊天页据此落点。
    let unreadMentionCount: Int
    let firstUnreadMentionMessageID: String?

    var id: String { roomID }

    init(chat: ChatSummary) {
        roomID = chat.roomID
        displayName = chat.displayName
        roomType = chat.roomType
        friendUserID = chat.friendUserID
        avatarURL = chat.avatarURL
        avatarObjectKey = chat.avatarObjectKey
        unreadCount = chat.unreadCount
        lastReadMessageID = chat.lastReadMessageID
        lastReadAt = chat.lastReadAt
        unreadMentionCount = chat.unreadMentionCount
        firstUnreadMentionMessageID = chat.firstUnreadMentionMessageID
    }

    /// 打开会话时的快照：带上进入时的未读数与已读位置，聊天页据此画未读分隔线。
    var chatSummary: ChatSummary {
        var summary = ChatSummary(
            roomID: roomID,
            displayName: displayName,
            roomType: roomType,
            avatarURL: avatarURL,
            avatarObjectKey: avatarObjectKey,
            unreadCount: unreadCount,
            lastReadMessageID: lastReadMessageID,
            lastReadAt: lastReadAt,
            friendUserID: friendUserID
        )
        summary.unreadMentionCount = unreadMentionCount
        summary.firstUnreadMentionMessageID = firstUnreadMentionMessageID
        return summary
    }
}

/// 聊天 Tab 根页（v4 会话列表，原型 `ui-v4/mobile/pages/chatlist.js` 的 `viewChats`）。
///
/// 只重写了界面：数据、置顶 / 静音 / 归档 / 删除、实时同步仍由 `ChatListController` 等现有控制器负责。
/// 顶栏“编辑”进入多选（标为已读 / 全部已读 / 归档 / 删除），“+”打开外壳的新建菜单；
/// 分组胶囊悬浮在列表上方，列表从下面滚过。
public struct ChatHomeView: View {
    @ObservedObject private var authController: AuthController
    private let realtimeController: ChatRealtimeController
    private let makeDetailController: @MainActor () -> ChatDetailController
    private let makeGroupManagementController: (@MainActor () -> GroupManagementController)?
    @ObservedObject private var contactsController: ContactsController
    private let mediaAPI: (any MediaAPIService)?
    private let emojiAPI: (any EmojiAPIService)?
    private let attachmentCache: AttachmentFileCache?
    private let avatarCache: AvatarFileCache?
    private let emojiCache: EmojiFileCache?
    private let chatPreferencesStore: (any ChatPreferencesStore)?
    private let makeMessageSearchController: (@MainActor () -> MessageSearchController)?
    private let makeEmojiStickerController: (@MainActor () -> EmojiStickerController)?
    private let chatServices: ChatServices?
    @ObservedObject private var notificationNavigation: NotificationNavigationController

    @StateObject private var listController: ChatListController
    private enum ChatHomeRoute: Identifiable, Hashable {
        case chat(NotificationChatRoute)
        case favorites
        case search
        case archive

        var id: String {
            switch self {
            case .chat(let route): "chat:\(route.id)"
            case .favorites: "favorites"
            case .search: "search"
            case .archive: "archive"
            }
        }

        var chatRoute: NotificationChatRoute? {
            if case .chat(let route) = self { return route }
            return nil
        }
    }

    @State private var route: ChatHomeRoute?
    /// 出栈动画期间保留最近一次非空路由，配合 `navigationDestination(isPresented:)` 避免 iOS 17+ `item:` 弹出时重复挂载目标页或闪空。
    @State private var destinationSnapshot: ChatHomeRoute?
    @State private var clearDestinationWorkItem: DispatchWorkItem?
    @State private var selectedFolderID = V4ChatFolderFilter.all.id
    /// 分组跟手分页的分数位置（整数 = 停在该分组）；拖动中随手指，松手 / 点击时带动画落到整数。
    @State private var folderPosition: CGFloat = 0
    /// 吸附 / 点击切换动画期间需要继续画出的分组（离开的那一页），动画结束后清空。
    @State private var folderTransitionPages: Set<Int> = []
    @State private var pagerWidth: CGFloat = 0
    @State private var isEditing = false
    @State private var selection: Set<String> = []
    @State private var menuChat: ChatSummary?
    @State private var secondaryClicks = V4SecondaryClickRegistry()
    @State private var muteOptionsChat: ChatSummary?
    @State private var pendingDelete: [ChatSummary] = []
    /// 019：删除聊天确认框里的“同时为对方删除”。
    @State private var deleteChatForPeer = false
    @State private var toast: String?

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4ChatsShellActions) private var shellActions
    /// 021：分栏时会话在右栏打开（非 nil），手机布局为 nil。
    @Environment(\.v4ChatPresenter) private var chatPresenter
    /// 021 FR-020：外接键盘 ⌘F。
    @Environment(\.v4SearchRequest) private var searchRequest
    @Environment(\.v4SplitSelection) private var splitSelection
    /// 会话草稿（011 T052）：列表行显示“[草稿]”。
    @Environment(\.chatDraftStore) private var draftStore

    public init(
        authController: AuthController,
        listController: ChatListController,
        realtimeController: ChatRealtimeController,
        makeDetailController: @escaping @MainActor () -> ChatDetailController,
        makeGroupManagementController: (@MainActor () -> GroupManagementController)? = nil,
        contactsController: ContactsController,
        mediaAPI: (any MediaAPIService)? = nil,
        emojiAPI: (any EmojiAPIService)? = nil,
        attachmentCache: AttachmentFileCache? = nil,
        avatarCache: AvatarFileCache? = nil,
        emojiCache: EmojiFileCache? = nil,
        chatPreferencesStore: (any ChatPreferencesStore)? = nil,
        makeMessageSearchController: (@MainActor () -> MessageSearchController)? = nil,
        makeEmojiStickerController: (@MainActor () -> EmojiStickerController)? = nil,
        chatServices: ChatServices? = nil,
        notificationNavigation: NotificationNavigationController
    ) {
        _authController = ObservedObject(wrappedValue: authController)
        self.realtimeController = realtimeController
        self.makeDetailController = makeDetailController
        self.makeGroupManagementController = makeGroupManagementController
        _contactsController = ObservedObject(wrappedValue: contactsController)
        self.mediaAPI = mediaAPI
        self.emojiAPI = emojiAPI
        self.attachmentCache = attachmentCache
        self.avatarCache = avatarCache
        self.emojiCache = emojiCache
        self.chatPreferencesStore = chatPreferencesStore
        self.makeMessageSearchController = makeMessageSearchController
        self.makeEmojiStickerController = makeEmojiStickerController
        self.chatServices = chatServices
        _notificationNavigation = ObservedObject(wrappedValue: notificationNavigation)
        _listController = StateObject(wrappedValue: listController)
    }

    private var avatarContext: ChatAvatarContext {
        ChatAvatarContext(token: authController.session?.token, mediaAPI: mediaAPI, avatarCache: avatarCache)
    }

    private var currentUserID: String {
        authController.session?.user.id ?? ""
    }

    private var rowContext: V4ChatRowModel.Context {
        V4ChatRowModel.Context(
            currentUserID: currentUserID,
            remarks: contactsController.friendRemarks,
            profileAdminOnly: contactsController.groupMemberProfileAdminOnly
        )
    }

    // MARK: 分组

    private var folderFilters: [V4ChatFolderFilter] {
        V4ChatFolderFilter.list(folders: listController.folders, support: listController.v4Support)
    }

    /// 当前分组；选中的自定义分组被删除（或服务端降级）后回到“全部”。
    private var currentFolder: V4ChatFolderFilter {
        folderFilters.first { $0.id == selectedFolderID } ?? .all
    }

    private var folderItems: [V4FolderBarItem] {
        let remarks = contactsController.friendRemarks
        return folderFilters.map { filter in
            V4FolderBarItem(
                id: filter.id,
                title: filter.title,
                badge: filter.unreadBadgeCount(in: listController.chats, remarks: remarks)
            )
        }
    }

    private func visibleChats(in folder: V4ChatFolderFilter) -> [ChatSummary] {
        folder.filter(listController.chats, remarks: contactsController.friendRemarks)
    }

    private var currentFolderIndex: Int {
        folderFilters.firstIndex { $0.id == currentFolder.id } ?? 0
    }

    /// 要画出的分组页：当前页，加上手指所在位置压到的相邻页，以及切换动画中正在离开的页。
    private var renderedFolderPages: [Int] {
        let count = folderFilters.count
        var pages: Set<Int> = [currentFolderIndex]
        pages.insert(Int(folderPosition.rounded(.down)))
        pages.insert(Int(folderPosition.rounded(.up)))
        pages.formUnion(folderTransitionPages)
        return pages.filter { (0 ..< count).contains($0) }.sorted()
    }

    /// 带动画切到某个分组（点击 tab 与松手吸附共用）。
    private func settleFolder(to index: Int) {
        let filters = folderFilters
        guard filters.indices.contains(index) else { return }
        let from = Int(folderPosition.rounded(.down)), to = Int(folderPosition.rounded(.up))
        folderTransitionPages = [from, to, currentFolderIndex, index]
        withAnimation(V4Motion.eased(0.3)) {
            selectedFolderID = filters[index].id
            folderPosition = CGFloat(index)
        }
        // iOS 15 没有动画完成回调：略晚于动画时长清掉离场页。
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) {
            if folderPosition == CGFloat(index) { folderTransitionPages = [] }
        }
    }

    public var body: some View {
        VStack(spacing: 0) {
            topBar
            V4SearchEntry(placeholder: RedCodeL10n.string("chat_search")) { route = .search }
                .disabled(makeMessageSearchController == nil)
                .accessibilityIdentifier("chat-search")
            content
                .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        // 选择模式与底部菜单期间隐藏底栏（底栏画在根页里，随页面一起推走）。
        .v4ShellRootClearance(barHidden: isEditing || menuChat != nil || muteOptionsChat != nil, handlesSwipePaging: false)
        .background(theme.colors.bg.ignoresSafeArea())
        .redcodeHidesNavigationBar()
        .v4ActionSheet(isPresented: menuPresented, title: menuChat.map(title(for:)), actions: menuActions)
        .v4ActionSheet(
            isPresented: muteOptionsPresented,
            title: RedCodeL10n.string("chat_notifications"),
            actions: muteOptionActions
        )
        .v4Toast($toast)
        .presenceListVisibility(.chats)
        .v4TouchProbe()
        .v4SecondaryClickHost(secondaryClicks, isActive: menuChat == nil)
        .task {
            realtimeController.connectionIndicator.activate()
            await loadInitialChats()
        }
        .onChange(of: notificationNavigation.pendingDestination?.id) { _ in
            handlePendingNotificationDestination()
        }
        .onChange(of: listController.errorMessage) { message in
            // 列表里已有会话时错误用轻提示；列表为空时由错误态承载。
            if let message, !listController.chats.isEmpty { toast = message }
        }
        .redcodeNavigationDestination(isPresented: compactRouteIsPresented) {
            if let target = compactRouteValue ?? destinationSnapshot {
                routeDestination(for: target)
                    .id(target.id)
            }
        }
        .onAppear {
            if let value = compactRouteValue {
                clearDestinationWorkItem?.cancel()
                clearDestinationWorkItem = nil
                destinationSnapshot = value
            }
        }
        .onChange(of: compactRouteValue) { next in
            clearDestinationWorkItem?.cancel()
            clearDestinationWorkItem = nil
            if let next {
                destinationSnapshot = next
            } else {
                let work = DispatchWorkItem {
                    if compactRouteValue == nil {
                        destinationSnapshot = nil
                    }
                }
                clearDestinationWorkItem = work
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.45, execute: work)
            }
        }
        .onDisappear {
            clearDestinationWorkItem?.cancel()
            clearDestinationWorkItem = nil
        }
        .onChange(of: route?.chatRoute) { chatRoute in
            AppLog.info("nav", "chat route \(chatRoute == nil ? "cleared" : "set room=\(LogFormat.id(chatRoute?.chatSummary.roomID ?? ""))")")
        }
        .v4ForwardsChatRoute(chatRouteBinding, chat: { $0.chatSummary })
        // 021 FR-014：分栏切回手机布局时，把右栏正在看的会话推入本页。
        .onReceive(splitSelection?.$compactHandoff.eraseToAnyPublisher() ?? Empty().eraseToAnyPublisher()) { chat in
            guard let chat, chatPresenter == nil else { return }
            splitSelection?.compactHandoff = nil
            isEditing = false
            selection = []
            route = .chat(NotificationChatRoute(chat: chat))
        }
        .onChange(of: searchRequest) { _ in route = .search }
        .v4Sheet(isPresented: Binding(
            get: { !pendingDelete.isEmpty },
            set: { if !$0 { pendingDelete = [] } }
        )) {
            deleteChatPanel
        }
    }

    /// 019 FR-005：删除聊天确认（私聊可勾“同时为对方删除”，群聊为“退出并删除”）。
    private var deleteChatPanel: some View {
        V4ChatDeleteSheet(
            pending: $pendingDelete,
            forPeer: $deleteChatForPeer,
            multiTitle: RedCodeL10n.format("v4_delete_chats_title", pendingDelete.count),
            onConfirm: { targets, forPeer in delete(targets, forPeer: forPeer) }
        )
    }

    // MARK: 顶栏（原型 `viewChats` 的 `topbar`：编辑 / 完成 · 标题 · +）

    private var topBar: some View {
        V4TopBar(
            leading: {
                if !listController.chats.isEmpty {
                    V4BarButton(.text(RedCodeL10n.string(isEditing ? "v4_chats_done" : "v4_chats_edit"))) {
                        withAnimation(V4Motion.eased(0.24)) {
                            isEditing.toggle()
                            selection = []
                        }
                    }
                    .accessibilityIdentifier(isEditing ? "chats-edit-done" : "chats-edit")
                }
                if isEditing {
                    // 选择模式：“已选 N”紧跟在“完成”右侧，右侧留给操作按钮。
                    V4TopBarTitle(selection.isEmpty
                        ? AppTab.chats.title
                        : RedCodeL10n.format("v4_chats_selected_count", selection.count))
                        .lineLimit(1)
                        .minimumScaleFactor(0.7)
                        .accessibilityIdentifier("chats-selected-count")
                }
            },
            center: {
                if !isEditing {
                    // 011 T046：断网 / 连接慢时标题换成“等待网络… / 连接中…”。
                    V4ConnectionAwareTitle(indicator: realtimeController.connectionIndicator, title: AppTab.chats.title)
                }
            },
            trailing: {
                if isEditing {
                    selectionActionButtons
                } else {
                    V4BarButton(.icon("plus"), accessibilityLabel: RedCodeL10n.string("v4_menu_new")) {
                        shellActions.openPlusMenu()
                    }
                    .accessibilityIdentifier("chats-plus")
                }
            }
        )
    }

    /// 选择模式顶栏右侧操作：置顶 / 静音 / 标已读 / 归档 / 删除（沿用长按菜单的同一批动作，未选时除“全部已读”外禁用）。
    private var selectionActionButtons: some View {
        let chats = selectedChats
        let hasSelection = !chats.isEmpty
        let canPinOrMute = chatServices?.rooms != nil
        let allPinned = !V4ChatSelectionToggle.pinTarget(for: chats)
        let allMuted = !V4ChatSelectionToggle.muteTarget(for: chats)
        return HStack(spacing: 0) {
            if canPinOrMute {
                selectionButton(
                    icon: allPinned && hasSelection ? "pin_off" : "pin",
                    label: RedCodeL10n.string(allPinned && hasSelection ? "chat_unpin" : "chat_pin"),
                    id: "chat-edit-pin", enabled: hasSelection, action: pinSelection
                )
                selectionButton(
                    icon: allMuted && hasSelection ? "bell" : "mute",
                    label: RedCodeL10n.string(allMuted && hasSelection ? "v4_chat_unmute" : "v4_chat_mute"),
                    id: "chat-edit-mute", enabled: hasSelection, action: muteSelection
                )
            }
            selectionButton(
                icon: "checks",
                label: RedCodeL10n.string(hasSelection ? "v4_chat_mark_read" : "v4_chat_read_all"),
                id: "chat-edit-read", enabled: true, action: markSelectionRead
            )
            selectionButton(
                icon: "archive", label: RedCodeL10n.string("chat_archive"),
                id: "chat-edit-archive", enabled: hasSelection, action: archiveSelection
            )
            selectionButton(
                icon: "trash", label: RedCodeL10n.string("chat_delete"),
                id: "chat-edit-delete", enabled: hasSelection, action: { pendingDelete = selectedChats }
            )
        }
    }

    private func selectionButton(
        icon: String, label: String, id: String, enabled: Bool, action: @escaping () -> Void
    ) -> some View {
        V4BarButton(.icon(icon), accessibilityLabel: label, action: action)
            .disabled(!enabled)
            .opacity(enabled ? 1 : 0.35)
            .accessibilityIdentifier(id)
    }

    // MARK: 内容：加载 / 错误 / 空 / 列表

    private var content: some View {
        contentBody
    }

    /// 仅在分栏时隐藏 `.chat`（转交给右栏），收藏夹 / 搜索 / 归档仍正常在本栏 push。
    private var compactRouteValue: ChatHomeRoute? {
        guard let route else { return nil }
        if chatPresenter != nil, case .chat = route { return nil }
        return route
    }

    private var compactRouteIsPresented: Binding<Bool> {
        Binding(
            get: { compactRouteValue != nil },
            set: { isPresented in
                if !isPresented, chatPresenter == nil || route?.chatRoute == nil {
                    route = nil
                }
            }
        )
    }

    @ViewBuilder
    private func routeDestination(for target: ChatHomeRoute) -> some View {
        switch target {
        case .chat(let chatRoute):
            let roomID = chatRoute.roomID
            chatDetailView(for: chatRoute.chatSummary, focusMessageID: nil) {
                // 直接先清空路由再出栈，避免 `dismiss()` 先启动 pop 而 `route` 滞后约 26ms 才清零触发重复重建。
                if case .chat(let current) = route, current.roomID == roomID {
                    route = nil
                }
            }
        case .favorites:
            favoritesDestination
        case .search:
            searchDestination
        case .archive:
            archiveDestination
        }
    }

    private var chatRouteBinding: Binding<NotificationChatRoute?> {
        Binding(
            get: { route?.chatRoute },
            set: { next in
                if let next {
                    route = .chat(next)
                } else if route?.chatRoute != nil {
                    route = nil
                }
            }
        )
    }

    /// 只在聊天根页本身生效：子页、搜索、弹层、选择模式下不切页。
    private var swipePagingEnabled: Bool {
        !isEditing && menuChat == nil && muteOptionsChat == nil && pendingDelete.isEmpty && route == nil
    }

    private var swipePagingFolders: V4SwipePagingFolders? {
        let filters = folderFilters
        guard let index = filters.firstIndex(where: { $0.id == currentFolder.id }) else { return nil }
        return V4SwipePagingFolders(
            index: index, count: filters.count, excludedTopHeight: 0,
            onFollow: { folderPosition = $0 },
            onSettle: { settleFolder(to: $0) }
        )
    }

    @ViewBuilder
    private var contentBody: some View {
        if listController.chats.isEmpty && listController.isLoading {
            V4Loading(RedCodeL10n.string("chat_list_loading"))
                .frame(maxHeight: .infinity)
                .v4TabSwipePaging(isEnabled: swipePagingEnabled, folders: nil)
        } else if listController.chats.isEmpty, let message = listController.errorMessage {
            V4ErrorState(
                title: RedCodeL10n.string("chat_load_failed"),
                message: message,
                retryTitle: RedCodeL10n.string("chat_retry")
            ) {
                Task { await refresh() }
            }
            .frame(maxHeight: .infinity)
            .v4TabSwipePaging(isEnabled: swipePagingEnabled, folders: nil)
        } else if listController.chats.isEmpty && listController.archivedSummaries.isEmpty {
            V4EmptyState(
                icon: "chats",
                title: RedCodeL10n.string("v4_chats_empty_title"),
                message: RedCodeL10n.string("v4_chats_empty_text"),
                actionTitle: RedCodeL10n.string("v4_chats_empty_action")
            ) {
                shellActions.open(.newChat)
            }
            .frame(maxHeight: .infinity)
            .v4TabSwipePaging(isEnabled: swipePagingEnabled, folders: nil)
        } else {
            folderPager
        }
    }

    /// 分组页 + 悬浮分组胶囊：各分组的会话列表按分数位置横向平移，手指停在一半就各露一半。
    /// 分组胶囊挂在 `.v4TabSwipePaging` 外层，避免手势抢占或安全区变动导致点击失灵/误切相邻分组。
    private var folderPager: some View {
        let filters = folderFilters
        let current = currentFolderIndex
        return ZStack(alignment: .topLeading) {
            ForEach(renderedFolderPages, id: \.self) { index in
                chatList(for: filters[index], isCurrent: index == current)
                    .offset(x: (CGFloat(index) - folderPosition) * pagerWidth)
                    .allowsHitTesting(index == current && folderTransitionPages.isEmpty)
                    .accessibilityHidden(index != current)
            }
        }
        .background(
            GeometryReader { geometry in
                Color.clear.onAppear { pagerWidth = geometry.size.width }
                    .onChange(of: geometry.size.width) { pagerWidth = $0 }
            }
        )
        .onChange(of: current) { index in
            // 当前分组被外部改了（自定义分组被删回到“全部”等）：位置直接对齐，不走动画。
            if folderTransitionPages.isEmpty, folderPosition != CGFloat(index) { folderPosition = CGFloat(index) }
        }
        .v4TabSwipePaging(isEnabled: swipePagingEnabled, folders: swipePagingFolders)
        .overlay(alignment: .top) {
            // 与搜索框同宽；胶囊后面垫一条由底色渐隐到透明的蒙版，会话行上滚到搜索框与胶囊之间时被盖住。
            V4FolderBar(items: folderItems, selection: folderSelection, fillsWidth: true, position: folderPosition)
                .frame(maxWidth: .infinity)
                .padding(.horizontal, 16)
                .padding(.top, 4)
                .padding(.bottom, 8)
                .background(
                    LinearGradient(
                        stops: [
                            .init(color: theme.colors.bg, location: 0),
                            .init(color: theme.colors.bg.opacity(0.8), location: 0.2),
                            .init(color: theme.colors.bg.opacity(0.3), location: 0.6),
                            .init(color: theme.colors.bg.opacity(0), location: 1),
                        ],
                        startPoint: .top, endPoint: .bottom
                    )
                    .allowsHitTesting(false)
                )
        }
    }

    private var folderSelection: Binding<String> {
        Binding(
            get: { currentFolder.id },
            set: { id in
                if let index = folderFilters.firstIndex(where: { $0.id == id }) { settleFolder(to: index) }
            }
        )
    }

    private func chatList(for folder: V4ChatFolderFilter, isCurrent: Bool) -> some View {
        let chats = visibleChats(in: folder)
        let context = rowContext
        return List {
            // 悬浮分组胶囊占位（原型 `.mobile-list { padding-top: 50px }`）。
            Color.clear
                .frame(height: 50)
                .listRowInsets(EdgeInsets())
                .listRowSeparator(.hidden)
                .listRowBackground(theme.colors.bg)
                .accessibilityHidden(true)
            if folder == .all, !isEditing, !listController.archivedSummaries.isEmpty {
                V4ArchiveEntryRow(names: listController.archivedSummaries.map {
                    RedCodeUserText.localizedConversationName($0.displayName)
                })
                .onTapGesture { route = .archive }
                .listRowInsets(EdgeInsets())
                .listRowSeparator(.hidden)
                .listRowBackground(theme.colors.bgSecondary)
            }
            if chats.isEmpty {
                V4EmptyState(
                    icon: "folder",
                    title: RedCodeL10n.format("v4_folder_empty_title", folder.title),
                    message: RedCodeL10n.string("v4_folder_empty_text")
                )
                .listRowInsets(EdgeInsets())
                .listRowSeparator(.hidden)
                .listRowBackground(theme.colors.bg)
            }
            ForEach(chats) { chat in
                if let draftStore {
                    ChatDraftRowObserver(store: draftStore, roomID: chat.roomID) { draft in
                        row(for: chat, context: context, isLast: chat.roomID == chats.last?.roomID, draft: draft)
                    }
                } else {
                    row(for: chat, context: context, isLast: chat.roomID == chats.last?.roomID, draft: nil)
                }
            }
        }
        .listStyle(.plain)
        .redcodeScrollContentBackgroundHidden()
        .background(theme.colors.bg)
        .accessibilityIdentifier(isCurrent ? "chat.home.list" : "chat.home.list.neighbor")
    }

    @ViewBuilder
    private func row(for chat: ChatSummary, context: V4ChatRowModel.Context, isLast: Bool, draft: String?) -> some View {
        var model = V4ChatRowModel(chat: chat, context: context)
        let _ = (model.draftText = ChatDraftStore.preview(draft))
        // 019 FR-015：对方已注销的私聊显示“昵称（已注销）”。
        let _ = (model.title = PeerAccountPresentation.conversationTitle(for: chat, remarks: context.remarks))
        let canManage = chat.roomType != .favorite
        V4ChatRow(
            model: model,
            picked: isEditing ? selection.contains(chat.roomID) : nil,
            showsSeparator: !isLast,
            isCurrent: !isEditing && chatPresenter?.selectedChatID == chat.roomID
        ) {
            V4ChatAvatarView(chat: chat, title: model.title, context: avatarContext)
        }
        .onTapGesture { tap(chat) }
        .onLongPressGesture(minimumDuration: 0.45) {
            // 对齐 Telegram：长按直接进入选择模式并选中该行。
            guard !isEditing, canManage else { return }
            withAnimation(V4Motion.eased(0.24)) {
                isEditing = true
                selection = [chat.roomID]
            }
        }
        // 021 FR-021：指针悬停高亮。
        .v4HoverHighlight()
        .listRowInsets(EdgeInsets())
        .listRowSeparator(.hidden)
        .listRowBackground(theme.colors.bg)
        .accessibilityAddTraits(.isButton)
        .accessibilityIdentifier("chat.row.\(chat.roomID)")
        // 021 FR-021：右键弹出与长按相同的菜单。只用 onHover 登记目标，行上不叠任何 UIKit 视图：
        // 之前每行叠一层右键 UIView，iOS 15 上它的宿主视图会吞掉触摸，点会话行完全没反应（诊断日志 406 实证）。
        .v4SecondaryClickTarget(secondaryClicks, id: chat.roomID) {
            guard !isEditing, canManage else { return }
            menuChat = chat
        }
    }

    private func title(for chat: ChatSummary) -> String {
        V4ChatRowModel.title(for: chat, remarks: contactsController.friendRemarks)
    }

    private func tap(_ chat: ChatSummary) {
        // 诊断：点会话行没反应时靠它判断是手势没到、被拦截，还是导航状态脱节（route_set=true 说明上次的路由没清）。
        AppLog.info(
            "nav",
            "chat row tap room=\(LogFormat.id(chat.roomID)) type=\(chat.roomType.rawValue) editing=\(isEditing) "
                + "split=\(chatPresenter != nil) route_set=\(route?.chatRoute != nil)"
        )
        if isEditing {
            guard chat.roomType != .favorite else { return }
            if selection.contains(chat.roomID) {
                selection.remove(chat.roomID)
            } else {
                selection.insert(chat.roomID)
            }
            return
        }
        if chat.roomType == .favorite {
            route = .favorites
        } else if chatPresenter?.selectedChatID == chat.roomID {
            // 021：分栏时再点右栏已打开的会话保持原样，不重建聊天页（保留滚动、草稿与右栏子页）。
            // 只拦列表点击；点通知等其它入口仍重新打开（回到聊天页）。
            return
        } else {
            route = .chat(NotificationChatRoute(chat: chat))
        }
    }

    // MARK: 长按菜单（原型 `openMenu`：置顶 / 静音 / 标为已读·未读 / 归档 / 删除）

    private var menuPresented: Binding<Bool> {
        Binding(get: { menuChat != nil }, set: { if !$0 { menuChat = nil } })
    }

    private var muteOptionsPresented: Binding<Bool> {
        Binding(get: { muteOptionsChat != nil }, set: { if !$0 { muteOptionsChat = nil } })
    }

    private var menuActions: [V4SheetAction] {
        guard let chat = menuChat else { return [] }
        let entries = V4ChatMenuEntry.entries(
            for: chat,
            canPinOrMute: chatServices?.rooms != nil,
            canMarkUnread: listController.canMarkUnread
        )
        return entries.map { entry in
            V4SheetAction(entry.title, icon: entry.iconName, danger: entry == .delete) {
                perform(entry, on: chat)
            }
        }
    }

    private func perform(_ entry: V4ChatMenuEntry, on chat: ChatSummary) {
        switch entry {
        case .pin, .unpin: togglePin(chat)
        case .mute, .unmute: toggleMute(chat)
        case .markRead: markRead(chat)
        case .markUnread: markUnread(chat)
        case .archive: archive([chat])
        case .delete:
            // 菜单收起动画结束后再弹确认框，避免两个浮层同时切换。
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { pendingDelete = [chat] }
        }
    }

    /// 群聊静音时可选“静音 / 仅提及时通知”（v3 的三种通知模式），私聊直接静音。
    private var muteOptionActions: [V4SheetAction] {
        guard let chat = muteOptionsChat else { return [] }
        return [
            V4SheetAction(RedCodeL10n.string("chat_mute_notifications"), icon: "mute") {
                setNotificationMode(chat, .muted, toastKey: "v4_toast_muted")
            },
            V4SheetAction(RedCodeL10n.string("chat_notify_mentions_only"), icon: "at") {
                setNotificationMode(chat, .mentionsOnly, toastKey: nil)
            },
        ]
    }

    private var deleteAlertTitle: String {
        pendingDelete.count > 1
            ? RedCodeL10n.format("v4_delete_chats_title", pendingDelete.count)
            : RedCodeL10n.string("chat_delete_conversation_title")
    }

    // MARK: 目的地

    private func chatDetailView(
        for chat: ChatSummary,
        focusMessageID: String?,
        onBack: (() -> Void)? = nil
    ) -> ChatDetailRouteHost {
        ChatDetailRouteHost(
            authController: authController,
            chat: chat,
            realtimeController: realtimeController,
            chatListController: listController,
            makeGroupManagementController: makeGroupManagementController,
            contactsController: contactsController,
            mediaAPI: mediaAPI,
            emojiAPI: emojiAPI,
            attachmentCache: attachmentCache,
            chatPreferencesStore: chatPreferencesStore,
            makeMessageSearchController: makeMessageSearchController,
            makeEmojiStickerController: makeEmojiStickerController,
            avatarCache: avatarCache,
            chatServices: chatServices,
            focusMessageID: focusMessageID,
            makeDetailController: makeDetailController,
            onBack: onBack
        )
    }

    /// 外壳从聊天列表之外打开会话（“+”菜单建群、名片发消息、扫码加群、新建聊天选人）时，复用列表的同一套聊天页装配。
    public func chatDestination(for chat: ChatSummary) -> some View {
        chatDetailView(for: chat, focusMessageID: nil)
    }

    /// 021：iPad 分栏右栏的聊天页（可定位到某条消息）。
    public func chatDestination(for chat: ChatSummary, focusMessageID: String?) -> some View {
        chatDetailView(for: chat, focusMessageID: focusMessageID)
    }

    @ViewBuilder
    public var favoritesDestination: some View {
        if let chatServices {
            FavoritesView(
                authController: authController,
                controller: FavoritesController(api: chatServices.actions),
                chats: listController.chats,
                makeChatDetail: { chat, messageID in
                    AnyView(chatDetailView(for: chat, focusMessageID: messageID))
                }
            )
        } else {
            EmptyView()
        }
    }

    @ViewBuilder
    private var searchDestination: some View {
        if let makeMessageSearchController {
            if let chatServices {
                GlobalSearchView(
                    authController: authController,
                    listController: listController,
                    contactsController: contactsController,
                    realtimeController: realtimeController,
                    chatServices: chatServices,
                    messages: makeMessageSearchController(),
                    avatarContext: avatarContext,
                    makeChatDetail: { chat, messageID in
                        AnyView(chatDetailView(for: chat, focusMessageID: messageID))
                    }
                )
            } else {
                MessageSearchView(
                    authController: authController,
                    chats: listController.chats,
                    remarks: contactsController.friendRemarks,
                    controller: makeMessageSearchController()
                )
            }
        } else {
            EmptyView()
        }
    }

    private var archiveDestination: some View {
        V4ArchiveView(
            listController: listController,
            remarks: contactsController.friendRemarks,
            avatarContext: avatarContext,
            onOpen: { chat in AnyView(chatDetailView(for: chat, focusMessageID: nil)) },
            onRestore: { roomID in await restoreArchived(roomID: roomID) },
            onRefresh: listController.messagingGapsAPI == nil ? nil : { [weak listController, weak authController] in
                guard let token = authController?.session?.token else { return }
                await listController?.refreshArchivedChats(token: token)
            },
            onDeleteChat: listController.messagingGapsAPI == nil ? nil : { chat in await deleteChat(chat, forPeer: false) },
            onMarkRead: { [weak listController, weak authController] chat in
                guard let listController, let token = authController?.session?.token else { return false }
                return (try? await listController.markChatRead(roomID: chat.roomID, token: token)) != nil
            },
            onMarkUnread: { [weak listController, weak authController] chat in
                guard let listController, let token = authController?.session?.token else { return false }
                return (try? await listController.setMarkedUnread(roomID: chat.roomID, marked: true, token: token)) != nil
            }
        )
    }

    // MARK: 数据

    private func loadInitialChats() async {
        do {
            // 从聊天页返回时本任务会重跑：内存里已有列表就不再换回缓存（缓存不存对方用户 ID，头像会短暂变色）。
            if listController.chats.isEmpty { try listController.loadCachedChats() }
        } catch {
            // 缓存读取失败不阻塞远端刷新。
        }
        listController.loadArchivedChats(ownerID: authController.session?.user.id)
        // 冷启动补拉好友（备注）：不阻塞会话列表刷新，失败静默。
        if let token = authController.session?.token {
            Task { await contactsController.bootstrapIfNeeded(token: token) }
        }
        await refresh()
        if let token = authController.session?.token { await listController.refreshArchivedChats(token: token) }
        await startRealtime()
        handlePendingNotificationDestination()
    }

    private func handlePendingNotificationDestination() {
        guard let destination = notificationNavigation.pendingDestination else {
            return
        }
        guard case .chat(let roomID, let roomType, let chatName, _) = destination else {
            return
        }
        _ = notificationNavigation.consumePendingDestination()
        let chat = listController.chats.first { $0.roomID == roomID }
            ?? ChatSummary(roomID: roomID, displayName: chatName, roomType: roomType)
        isEditing = false
        selection = []
        route = .chat(NotificationChatRoute(chat: chat))
    }

    private func refresh() async {
        guard let token = authController.session?.token else {
            return
        }
        do {
            try await listController.refreshChats(token: token)
            await realtimeController.syncRooms(listController.chats.map(\.roomID), pruneMissing: true)
        } catch {
            // 控制器已记录 errorMessage，界面按错误态 / 轻提示展示。
        }
        await listController.refreshFolders(token: token)
    }

    private func startRealtime() async {
        guard let session = authController.session else {
            return
        }
        await realtimeController.start(token: session.token, currentUserID: session.user.id)
        await realtimeController.syncRooms(listController.chats.map(\.roomID), pruneMissing: true)
    }

    // MARK: 会话操作

    private func togglePin(_ chat: ChatSummary) {
        guard let token = authController.session?.token, let rooms = chatServices?.rooms else { return }
        let pinned = !chat.isPinned
        Task {
            do {
                try await listController.setPinned(roomID: chat.roomID, pinned: pinned, using: rooms, token: token)
                toast = RedCodeL10n.string(pinned ? "v4_toast_pinned" : "v4_toast_unpinned")
            } catch {
                // 控制器已回滚并记录错误。
            }
        }
    }

    private func toggleMute(_ chat: ChatSummary) {
        if chat.notificationMode != .all {
            setNotificationMode(chat, .all, toastKey: "v4_toast_unmuted")
        } else if chat.roomType == .group {
            // 等当前菜单收起后再弹出通知方式。
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { muteOptionsChat = chat }
        } else {
            setNotificationMode(chat, .muted, toastKey: "v4_toast_muted")
        }
    }

    private func setNotificationMode(_ chat: ChatSummary, _ mode: ChatNotificationMode, toastKey: String?) {
        guard let token = authController.session?.token, let rooms = chatServices?.rooms else { return }
        Task {
            do {
                try await listController.setNotificationMode(roomID: chat.roomID, mode: mode, using: rooms, token: token)
                if let toastKey { toast = RedCodeL10n.string(toastKey) }
            } catch {
                // 控制器已回滚并记录错误。
            }
        }
    }

    private func markRead(_ chat: ChatSummary) {
        guard let token = authController.session?.token else { return }
        Task {
            do {
                try await listController.markChatRead(roomID: chat.roomID, token: token)
                toast = RedCodeL10n.string("v4_toast_marked_read")
            } catch {
                // 控制器已回滚并记录错误。
            }
        }
    }

    private func markUnread(_ chat: ChatSummary) {
        guard let token = authController.session?.token else { return }
        Task {
            do {
                try await listController.setMarkedUnread(roomID: chat.roomID, marked: true, token: token)
                toast = RedCodeL10n.string("v4_toast_marked_unread")
            } catch {
                // 控制器已回滚并记录错误。
            }
        }
    }

    private var selectedChats: [ChatSummary] {
        listController.chats.filter { selection.contains($0.roomID) }
    }

    /// 选择模式“已读”按钮：有选中时把选中的会话标为已读，没有选中时全部已读。
    private func markSelectionRead() {
        guard let token = authController.session?.token else { return }
        let targets = selectedChats
        Task {
            do {
                let count: Int
                if targets.isEmpty {
                    count = try await listController.markAllRead(token: token)
                } else {
                    var done = 0
                    for chat in targets where chat.isUnreadForList {
                        try await listController.markChatRead(roomID: chat.roomID, token: token)
                        done += 1
                    }
                    count = done
                }
                selection = []
                toast = count > 1
                    ? RedCodeL10n.format("v4_toast_read_count", count)
                    : RedCodeL10n.string("v4_toast_marked_read")
            } catch {
                // 控制器已记录错误。
            }
        }
    }

    /// 批量置顶：选中里有未置顶的就全部置顶，否则全部取消置顶。
    private func pinSelection() {
        guard let token = authController.session?.token, let rooms = chatServices?.rooms else { return }
        let targets = selectedChats
        let pinned = V4ChatSelectionToggle.pinTarget(for: targets)
        Task {
            for chat in targets where chat.isPinned != pinned {
                try? await listController.setPinned(roomID: chat.roomID, pinned: pinned, using: rooms, token: token)
            }
            selection = []
            toast = RedCodeL10n.string(pinned ? "v4_toast_pinned" : "v4_toast_unpinned")
        }
    }

    /// 批量静音：选中里有未静音的就全部静音，否则全部取消静音（群聊批量时直接用“静音”，不再逐个选通知方式）。
    private func muteSelection() {
        guard let token = authController.session?.token, let rooms = chatServices?.rooms else { return }
        let targets = selectedChats
        let mute = V4ChatSelectionToggle.muteTarget(for: targets)
        let mode: ChatNotificationMode = mute ? .muted : .all
        Task {
            for chat in targets where (chat.notificationMode == .all) == mute {
                try? await listController.setNotificationMode(roomID: chat.roomID, mode: mode, using: rooms, token: token)
            }
            selection = []
            toast = RedCodeL10n.string(mute ? "v4_toast_muted" : "v4_toast_unmuted")
        }
    }

    private func archiveSelection() {
        archive(selectedChats)
    }

    private func archive(_ chats: [ChatSummary]) {
        guard let token = authController.session?.token, !chats.isEmpty else { return }
        Task {
            var done = 0
            for chat in chats {
                do {
                    try await listController.archiveChat(roomID: chat.roomID, token: token)
                    done += 1
                } catch {
                    // 控制器已回滚并记录错误。
                }
            }
            // 列表里的入口行就是撤销途径，不再显示 v3 的撤销条。
            listController.dismissArchivedChat()
            await realtimeController.syncRooms(listController.chats.map(\.roomID), pruneMissing: true)
            selection = []
            if listController.chats.isEmpty { isEditing = false }
            guard done > 0 else { return }
            toast = done > 1
                ? RedCodeL10n.format("v4_toast_archived_count", done)
                : RedCodeL10n.string("v4_toast_archived")
        }
    }

    private func restoreArchived(roomID: String) async -> Bool {
        guard let token = authController.session?.token, let conversation = chatServices?.conversation else {
            return false
        }
        do {
            if listController.serverArchivedChats != nil {
                try await listController.unarchive(roomID: roomID, using: conversation, token: token)
            } else {
                try await listController.restoreArchivedChat(roomID: roomID, using: conversation, token: token)
            }
            try? await listController.refreshChats(token: token)
            await realtimeController.syncRooms(listController.chats.map(\.roomID), pruneMissing: true)
            return true
        } catch {
            return false
        }
    }

    /// 删除聊天（019 `POST /chats/{id}/delete`）：私聊只删自己这边（可同时为对方删除），群聊退出并删除。
    private func deleteChat(_ chat: ChatSummary, forPeer: Bool) async -> Bool {
        guard let token = authController.session?.token else { return false }
        let options = ChatDeleteConfirmation(chat: chat).options(deleteForPeer: forPeer)
        do {
            try await listController.deleteChatForMe(
                roomID: chat.roomID,
                options: options,
                messageCacheStore: realtimeController.messageCache,
                token: token
            )
            return true
        } catch {
            if let message = listController.errorMessage { toast = message }
            return false
        }
    }

    private func delete(_ chats: [ChatSummary], forPeer: Bool = false) {
        guard !chats.isEmpty else {
            return
        }
        Task {
            var done = 0
            for chat in chats {
                if await deleteChat(chat, forPeer: chats.count == 1 && forPeer) { done += 1 }
            }
            await realtimeController.syncRooms(listController.chats.map(\.roomID), pruneMissing: true)
            selection = []
            if listController.chats.isEmpty { isEditing = false }
            guard done > 0 else { return }
            toast = done > 1
                ? RedCodeL10n.format("v4_toast_deleted_count", done)
                : (chats.first?.roomType == .group ? RedCodeL10n.string("v4_chat_left_deleted_toast") : RedCodeL10n.string("v4_chat_deleted_toast"))
        }
    }
}

/// 推入聊天详情页的宿主视图：以 `@StateObject` 惰性创建并持有 `ChatDetailController`，
/// 避免父视图 `body` 重算（含转场/出栈）时反复调用 `makeDetailController()` 与主线程同步 `primeFromCache`。
private struct ChatDetailRouteHost: View {
    @StateObject private var controller: ChatDetailController
    let authController: AuthController
    let chat: ChatSummary
    let realtimeController: ChatRealtimeController
    let chatListController: ChatListController
    let makeGroupManagementController: (@MainActor () -> GroupManagementController)?
    let contactsController: ContactsController
    let mediaAPI: (any MediaAPIService)?
    let emojiAPI: (any EmojiAPIService)?
    let attachmentCache: AttachmentFileCache?
    let chatPreferencesStore: (any ChatPreferencesStore)?
    let makeMessageSearchController: (@MainActor () -> MessageSearchController)?
    let makeEmojiStickerController: (@MainActor () -> EmojiStickerController)?
    let avatarCache: AvatarFileCache?
    let chatServices: ChatServices?
    let focusMessageID: String?
    let makeDetailController: @MainActor () -> ChatDetailController
    let onBack: (() -> Void)?

    init(
        authController: AuthController,
        chat: ChatSummary,
        realtimeController: ChatRealtimeController,
        chatListController: ChatListController,
        makeGroupManagementController: (@MainActor () -> GroupManagementController)?,
        contactsController: ContactsController,
        mediaAPI: (any MediaAPIService)?,
        emojiAPI: (any EmojiAPIService)?,
        attachmentCache: AttachmentFileCache?,
        chatPreferencesStore: (any ChatPreferencesStore)?,
        makeMessageSearchController: (@MainActor () -> MessageSearchController)?,
        makeEmojiStickerController: (@MainActor () -> EmojiStickerController)?,
        avatarCache: AvatarFileCache?,
        chatServices: ChatServices?,
        focusMessageID: String?,
        makeDetailController: @escaping @MainActor () -> ChatDetailController,
        onBack: (() -> Void)?
    ) {
        self.authController = authController
        self.chat = chat
        self.realtimeController = realtimeController
        self.chatListController = chatListController
        self.makeGroupManagementController = makeGroupManagementController
        self.contactsController = contactsController
        self.mediaAPI = mediaAPI
        self.emojiAPI = emojiAPI
        self.attachmentCache = attachmentCache
        self.chatPreferencesStore = chatPreferencesStore
        self.makeMessageSearchController = makeMessageSearchController
        self.makeEmojiStickerController = makeEmojiStickerController
        self.avatarCache = avatarCache
        self.chatServices = chatServices
        self.focusMessageID = focusMessageID
        self.makeDetailController = makeDetailController
        self.onBack = onBack
        _controller = StateObject(wrappedValue: {
            let created = makeDetailController()
            created.primeFromCache(roomID: chat.roomID)
            return created
        }())
    }

    var body: some View {
        ChatDetailView(
            authController: authController,
            chat: chat,
            realtimeController: realtimeController,
            controller: controller,
            chatListController: chatListController,
            makeGroupManagementController: makeGroupManagementController,
            contactsController: contactsController,
            mediaAPI: mediaAPI,
            emojiAPI: emojiAPI,
            attachmentCache: attachmentCache,
            chatPreferencesStore: chatPreferencesStore,
            makeMessageSearchController: makeMessageSearchController,
            makeEmojiStickerController: makeEmojiStickerController,
            avatarCache: avatarCache,
            chatServices: chatServices,
            focusMessageID: focusMessageID,
            makeDetailController: makeDetailController,
            onBack: onBack
        )
    }
}
