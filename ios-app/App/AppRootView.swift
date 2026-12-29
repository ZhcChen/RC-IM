import SwiftUI
import RedCodeCore
import RedCodeFeatures
import RedCodeNetworking

struct AppRootView: View {
    let dependencies: AppDependencies
    @ObservedObject private var authController: AuthController
    @Environment(\.scenePhase) private var scenePhase
    @State private var didRestoreSession = false
    @StateObject private var languageStore = AppLanguageStore()
    /// v4 外观偏好（主题模式、主色、字号档，只存本机）：在应用根部注入，登录页与主界面共用。
    @StateObject private var appearanceStore = V4AppearanceStore()
    @StateObject private var updateController: AppUpdateController
    @StateObject private var authEntryModel: AuthEntryModel
    /// T048：外部打开的链接（URL scheme / 通用链接）；未登录时先保留，进入主界面后打开加群确认页。
    @StateObject private var externalLinks = ExternalLinkController()

    init(dependencies: AppDependencies) {
        self.dependencies = dependencies
        _authController = ObservedObject(wrappedValue: dependencies.authController)
        _updateController = StateObject(wrappedValue: dependencies.makeAppUpdateController())
        _authEntryModel = StateObject(wrappedValue: AuthEntryModel(authController: dependencies.authController))
    }

    var body: some View {
        Group {
            if !didRestoreSession && authController.isLoading {
                V4BootView()
            } else if authController.state.isAuthenticated {
                MainTabView(dependencies: dependencies, languageStore: languageStore, externalLinks: externalLinks)
                    .presenceController(dependencies.presenceController)
            } else {
                V4AuthEntryView(
                    authController: authController,
                    settingsController: dependencies.makeSettingsController(),
                    languageStore: languageStore,
                    model: authEntryModel,
                    diagnostics: dependencies.makeNetworkDiagnosticsContext()
                )
            }
        }
        .onOpenURL { url in externalLinks.receive(url) }
        .onContinueUserActivity(NSUserActivityTypeBrowsingWeb) { activity in
            if let url = activity.webpageURL { externalLinks.receive(url) }
        }
        // 普通账号收到管理后台日志上报请求时弹出确认（低于更新弹窗 zIndex 9/10）。
        .redCodeDiagnosticLogPrompt(dependencies.diagnosticLogRequestCoordinator)
        // 强制更新全屏拦截与更新横幅放在登录页和主界面之上，对两者都生效。
        .redCodeUpdateHost(updateController)
        // 语言切换后按语言重建视图树（无需重启）。
        .redCodeLanguage(languageStore)
        // v4 主题：`\.v4Theme` 注入整棵视图树；手动浅/深色时连同状态栏、键盘与系统弹窗一起切换。
        .v4AppAppearance(appearanceStore)
        .task {
            AppLog.info("lifecycle", "phase \(scenePhase.logName) (launch)")
            DiagnosticLogs.current?.updateAppLanguage(languageStore.effectiveLanguage.rawValue)
            Task { await DiagnosticLogs.logNotificationSettings(reason: "launch") }
            // onChange 不覆盖初始值：后台唤起启动时也按真实前后台状态上报。
            if scenePhase == .background {
                dependencies.updateAppPresence(foreground: false)
            }
            guard !didRestoreSession else {
                return
            }
            // 冷启动：先用缓存，过期再拉取全局设置（与恢复会话并行）。
            Task { await dependencies.settingsController.refreshGeneralSettingsIfStale() }
            await authController.restoreSession()
            didRestoreSession = true
            #if DEBUG
            await Self.applyDebugLoginFileIfRequested(authController)
            #endif
        }
        .onChange(of: authController.state.isAuthenticated) { isAuthenticated in
            AppLog.info("app", "session authenticated=\(isAuthenticated)")
            // 退出即清草稿：手动退出与被动退出（刷新被拒、设备被移除、封禁、删号）都删除上一个账号的草稿（审查发现 4）。
            if !isAuthenticated { dependencies.chatDrafts.clearActiveAccount() }
            dependencies.chatDrafts.activate(userID: isAuthenticated ? authController.session?.user.id : nil)
            if isAuthenticated, let session = authController.session {
                Task {
                    try? await dependencies.e2eeSessionLifecycle.onAuthenticated(session: session)
                }
                // 登录 / 恢复会话后刷新全局设置（与在途请求合并；失败保留上次已知值）。
                Task { _ = try? await dependencies.settingsController.refreshGeneralSettings() }
                // 014 / 019：读取账号权益（无缓存按未开通）。
                Task { await dependencies.refreshEntitlements() }
                // 从服务端刷新自己的资料：其它设备或后台改过昵称 / 头像时，这里同步（失败保留缓存值）。
                Task { await authController.refreshCurrentUserIfStale() }
                Task { await dependencies.diagnosticLogRequestCoordinator.checkPending(force: true) }
            } else {
                // 退出登录后回到干净的登录页：清空表单与提示，不显示任何残留错误。
                authEntryModel.reset()
                dependencies.presenceController.reset()
                dependencies.diagnosticLogRequestCoordinator.reset()
                Task { await dependencies.appIconBadge.clear() }
                Task {
                    await dependencies.chatRealtimeController.stop()
                }
            }
        }
        .onChange(of: languageStore.effectiveLanguage) { language in
            DiagnosticLogs.current?.updateAppLanguage(language.rawValue)
        }
        .onChange(of: scenePhase) { nextPhase in
            AppLog.info("lifecycle", "phase \(nextPhase.logName)")
            switch nextPhase {
            case .background:
                // 进入后台后可能被系统挂起或回收：先把缓冲写完（含防抖中的会话草稿）。
                AppLog.flushSync()
                dependencies.chatDrafts.flush()
            case .active:
                Task { await DiagnosticLogs.logNotificationSettings(reason: "foreground") }
            default:
                break
            }
            dependencies.pushController.updateAppActiveState(nextPhase == .active)
            // 在线定义：active / inactive 视为前台，background 为后台。
            dependencies.updateAppPresence(foreground: nextPhase != .background)
            if nextPhase == .active {
                Task { await dependencies.settingsController.refreshGeneralSettingsIfStale() }
            }
            if nextPhase == .active, authController.state.isAuthenticated {
                Task { await dependencies.refreshEntitlements() }
                Task { await authController.refreshCurrentUserIfStale() }
                // 011 T052（审计 E8）：本次进程内推送注册 / 登记失败过时，回到前台重试（成功后不再重复）；
                // 进行中不重复发起，两次重试至少间隔 60 秒，服务端 4xx 拒绝不重试（审查发现 10）。
                if dependencies.pushController.beginRegistrationRetryIfNeeded() {
                    AppLog.info("push", "retry registration on foreground")
                    Task { await dependencies.initializePushForAuthenticatedSession() }
                }
                Task { await dependencies.diagnosticLogRequestCoordinator.checkPending(force: false) }
            }
            if nextPhase == .active, authController.state.isAuthenticated {
                Task {
                    try? await dependencies.e2eeSessionLifecycle.onForeground()
                }
            }
        }
    }
}

/// 主界面：v4 导航外壳（悬浮玻璃底栏四个 Tab：聊天 / 联系人 / 设置 / 我的）。
/// 各 Tab 里仍是现有 v3 业务页面；v3“发现”Tab 的入口归属见 `V4ShellEntryMigration`。
private struct MainTabView: View {
    let dependencies: AppDependencies
    @ObservedObject private var authController: AuthController
    @ObservedObject private var notificationNavigation: NotificationNavigationController
    @ObservedObject private var chatListController: ChatListController
    @ObservedObject private var contactsController: ContactsController
    @ObservedObject private var groupInvitationNotifier: GroupInvitationNotifier
    @ObservedObject private var externalLinks: ExternalLinkController
    /// 外部链接要打开的加群确认页（群 ID 或邀请码），由聊天 Tab 根页推入。
    @State private var externalJoinCode: String?
    @State private var selectedTab: AppTab = .chats
    @State private var mineEnvironment: MineEnvironment
    @StateObject private var notificationPrompt: NotificationPromptController
    /// 自己的头像：底栏“我的”图标与“我的”页共用。
    @StateObject private var selfAvatar = V4SelfAvatarModel()
    /// 聊天页“+”菜单：浮层由外壳画（盖住底栏），选中的项推入聊天 Tab 的导航栈。
    @State private var plusMenuPresented = false
    /// 021：iPad / 宽窗口分栏。布局按窗口实际宽度决定，右栏会话状态常驻（切换布局时交接）。
    @State private var layout: V4AdaptiveLayout = .compact
    @StateObject private var splitSelection = V4SplitChatSelection()
    @State private var chatsRoute: V4PlusMenuEntry?
    /// 021 FR-020：⌘F 计数（会话列表页据此打开全局搜索）。
    @State private var searchRequest = 0
    /// 021 FR-020：Esc 关闭最上层浮层的登记处。
    /// 用 `@State` 只持有、不观察：登记变化只刷新根部那个隐藏 Esc 按钮，不让整个外壳重算（否则会冲掉刚弹出的菜单）。
    @State private var escapeCenter = V4EscapeCenter()

    init(dependencies: AppDependencies, languageStore: AppLanguageStore, externalLinks: ExternalLinkController) {
        self.dependencies = dependencies
        _externalLinks = ObservedObject(wrappedValue: externalLinks)
        _mineEnvironment = State(initialValue: dependencies.makeMineEnvironment(languageStore: languageStore))
        _notificationPrompt = StateObject(wrappedValue: dependencies.makeNotificationPromptController())
        _authController = ObservedObject(wrappedValue: dependencies.authController)
        _notificationNavigation = ObservedObject(wrappedValue: dependencies.pushController.navigationController)
        _chatListController = ObservedObject(wrappedValue: dependencies.chatListController)
        _contactsController = ObservedObject(wrappedValue: dependencies.contactsController)
        _groupInvitationNotifier = ObservedObject(wrappedValue: dependencies.groupInvitationNotifier)
    }

    private var presenceListTargets: [String] {
        AppDependencies.presenceListTargets(chats: chatListController.chats, contacts: contactsController.contacts)
    }

    private var badgeCounts: [AppTab: Int] {
        AppTab.badgeCounts(
            unreadMessages: chatListController.unreadTotal,
            pendingFriendRequests: contactsController.pendingIncomingCount,
            pendingGroupInvitations: contactsController.pendingGroupInvitationCount
        )
    }

    private var currentUser: AuthUser? { authController.session?.user }

    /// 收藏夹（聊天批次）与我的二维码（原“发现”批次）入口在这里注入，显示在“我的”页。
    private var mineEnvironmentWithDestinations: MineEnvironment {
        var environment = mineEnvironment
        environment.favoritesDestination = { AnyView(chatHome.favoritesDestination) }
        environment.myQRDestination = {
            if let user = authController.session?.user {
                return AnyView(UserQrCodeView(authController: authController, user: user, services: dependencies.discoverServices))
            }
            return AnyView(EmptyView())
        }
        return environment
    }

    private var chatHome: ChatHomeView {
        ChatHomeView(
                authController: authController,
                listController: dependencies.chatListController,
                realtimeController: dependencies.chatRealtimeController,
                makeDetailController: dependencies.makeChatDetailController,
                makeGroupManagementController: dependencies.makeGroupManagementController,
                contactsController: dependencies.contactsController,
                mediaAPI: dependencies.mediaAPI,
                emojiAPI: dependencies.emojiAPI,
                attachmentCache: dependencies.messageAttachmentCache,
                avatarCache: dependencies.mediaAvatarCache,
                emojiCache: dependencies.mediaEmojiCache,
                chatPreferencesStore: dependencies.chatBackgroundPreferences,
                makeMessageSearchController: dependencies.makeMessageSearchController,
                makeEmojiStickerController: dependencies.makeEmojiStickerController,
                chatServices: dependencies.chatServices,
                notificationNavigation: notificationNavigation
            )
    }

    /// 聊天页“+”菜单要打开的现有页面所需依赖（新建群组、添加好友、扫一扫）。
    private var chatsShellContext: V4ChatsShellContext {
        V4ChatsShellContext(
            authController: authController,
            contactsController: dependencies.contactsController,
            addFriendController: dependencies.addFriendController,
            chatListController: dependencies.chatListController,
            realtimeController: dependencies.chatRealtimeController,
            makeGroupManagementController: dependencies.makeGroupManagementController,
            discoverServices: dependencies.discoverServices,
            makeChatDetail: { chat in AnyView(chatHome.chatDestination(for: chat)) },
            mediaAPI: dependencies.mediaAPI,
            avatarCache: dependencies.mediaAvatarCache
        )
    }

    var body: some View {
        // 底栏悬浮在内容之上，只在 Tab 根页显示：由根页自己在导航栈内画出并留白（v4ShellRootClearance），
        // 推入子页时随根页一起左移、变暗（FR-012 补充）。留白不能加在导航栈外面：传不进 NavigationStack 里的页面，
        // 列表最后一项会被底栏盖住且滚不上来。
        adaptiveShell
        .task(id: V4SelfAvatarModel.loadKey(for: currentUser)) {
            await selfAvatar.load(user: currentUser, media: mineEnvironment.media)
        }
        .task {
            await dependencies.initializePushForAuthenticatedSession()
        }
        // 011 T043：桌面图标未读角标跟随会话列表（不计静音会话，与 macOS Dock 角标口径一致）。
        .task(id: AppIconBadge.count(for: chatListController.chats)) {
            await dependencies.appIconBadge.update(chats: chatListController.chats)
        }
        // 外部链接：登录前收到的在进入主界面时处理，之后收到的立即处理。
        .task { openExternalLink() }
        .onChange(of: externalLinks.pending?.id) { _ in openExternalLink() }
        // 会话/联系人数据变化时补查新出现的对象（列表可见时才会真正请求）。
        .onChange(of: presenceListTargets) { _ in
            Task { await dependencies.presenceController.listTargetsDidChange() }
        }
        .groupInvitationBanner(groupInvitationNotifier) {
            // 点击前台提醒：与点击系统推送一致，切到联系人 Tab 并打开群邀请页（由联系人页消费）。
            plusMenuPresented = false
            selectedTab = .contacts
            notificationNavigation.receive(payload: PushNotificationPayload(
                type: .groupEvent, event: "invited"
            ))
        }
        // 登录后首次进入主界面：请求系统通知权限；被拒绝后按 7 天冷却弹出引导。
        .redCodeNotificationPrompt(notificationPrompt)
        .onChange(of: notificationNavigation.pendingDestination?.id) { destinationID in
            guard destinationID != nil, let destination = notificationNavigation.pendingDestination else {
                return
            }
            // 好友申请：切到联系人即可；群邀请与会话不在此消费，由联系人页 / 聊天页读取后打开具体页面。
            let route = V4ShellNotificationRoute.route(for: destination)
            plusMenuPresented = false
            selectedTab = route.tab
            if route.consumedByShell {
                _ = notificationNavigation.consumePendingDestination()
            }
        }
    }

    /// 021 FR-010：手机布局只有左侧外壳（占满）；分栏时外壳收窄为左栏，右侧显示当前会话。
    /// 外壳始终是 HStack 的第一个子视图，布局切换不重建它（各 Tab 导航栈与滚动位置保留）。
    private var adaptiveShell: some View {
        GeometryReader { proxy in
            HStack(spacing: 0) {
                V4ShellFrame(
                    selection: $selectedTab,
                    badgeCounts: badgeCounts,
                    selfAvatar: selfAvatar.avatar(for: currentUser, size: 24),
                    barPlacement: .rootPages,
                    // 分栏时主 tab 页会溢出到右栏，不做整页跟手。
                    followsTabSwipe: !layout.isSplit,
                    plusMenuPresented: $plusMenuPresented,
                    plusMenuEntries: chatsShellContext.plusMenuEntries,
                    onPlusMenuEntry: openPlusMenuEntry
                ) {
                    tabStack
                        .environment(\.v4SearchRequest, searchRequest)
                }
                .frame(width: sidebarWidth(for: layout, total: proxy.size.width))

                if layout.isSplit {
                    V4SplitDivider()
                    V4SplitChatPane(
                        selection: splitSelection,
                        chatListController: dependencies.chatListController,
                        makeChat: { chat, messageID in
                            AnyView(chatHome.chatDestination(for: chat, focusMessageID: messageID))
                        }
                    )
                    .environment(\.redCodeMessagingGaps, dependencies.messagingGapsEnvironment)
                    .environment(\.chatDraftStore, dependencies.chatDrafts)
                    .environment(\.v4ChatPresenter, chatPresenter)
                    .environment(\.redCodeChatSettingsDestination, chatSettingsDestination)
                }
            }
            .onAppear { updateLayout(width: proxy.size.width) }
            .onChange(of: proxy.size.width) { updateLayout(width: $0) }
        }
        // T017：窗口未铺满时给左上角系统窗口控件让位（铺满 / iPhone 时为 0）。
        .v4AvoidsWindowControls()
        // 021 FR-020：Esc 关闭“+”菜单。须在 `v4ShellKeyboardCommands` 之内（先写），才能拿到它注入的登记处，
        // 与其它浮层共用根部同一个 Esc；写在外层会退回就地挂按钮，出现两个 Esc 快捷键。
        .v4EscapeCloses(plusMenuPresented) { plusMenuPresented = false }
        // 021 FR-020：外接键盘 ⌘F 搜索、⌘N 新建聊天。
        .v4ShellKeyboardCommands(
            escape: escapeCenter,
            search: {
                plusMenuPresented = false
                selectedTab = .chats
                searchRequest += 1
            },
            newChat: {
                plusMenuPresented = false
                selectedTab = .chats
                chatsRoute = .newChat
            }
        )
    }

    private func sidebarWidth(for layout: V4AdaptiveLayout, total: CGFloat) -> CGFloat {
        if case .split(let sidebar) = layout { return sidebar }
        return max(total, 0)
    }

    private var chatPresenter: V4ChatPresenter? {
        guard layout.isSplit else { return nil }
        let selection = splitSelection
        return V4ChatPresenter(
            selectedChatID: selection.chatID,
            open: { chat, messageID in
                plusMenuPresented = false
                selection.open(chat, focusMessageID: messageID)
            },
            close: { selection.close() },
            closeIfShowing: { roomID in
                if selection.chatID == roomID { selection.close() }
            }
        )
    }

    /// FR-014：分栏 → 手机布局时把右栏会话交给聊天 Tab 推入；手机 → 分栏时由各页的路由转交（`v4ForwardsChatRoute`）。
    private func updateLayout(width: CGFloat) {
        let next = V4AdaptiveLayout.resolve(width: width)
        guard next != layout else { return }
        let wasSplit = layout.isSplit
        layout = next
        if wasSplit, !next.isSplit, let opened = splitSelection.takeForCompact() {
            selectedTab = .chats
            // 用列表里的最新摘要（未读数、预览），打开时的快照可能已过时。
            let chat = dependencies.chatListController.chats.first { $0.roomID == opened.roomID } ?? opened
            // 等外壳按新布局重算（presenter 变为 nil）后再交接，避免被旧 presenter 转回右栏。
            DispatchQueue.main.async { splitSelection.compactHandoff = chat }
        }
    }

    /// 外部链接 → 切到聊天 Tab 并打开加群确认页（与扫码加群同一页面）。
    private func openExternalLink() {
        guard let target = externalLinks.consume() else { return }
        switch target {
        case .joinGroup(let code):
            AppLog.info("deeplink", "open join group page")
            plusMenuPresented = false
            selectedTab = .chats
            externalJoinCode = code
        }
    }

    private func openPlusMenuEntry(_ entry: V4PlusMenuEntry) {
        switch entry.target {
        case .tab(let tab):
            selectedTab = tab
        case .push:
            chatsRoute = entry
        }
    }

    // 四个 Tab 常驻内存（相邻页因此能在拖动中直接画出，首次滑出不卡顿、不重复加载），仅切换可见性与位置，保持各自导航栈与滚动状态（等同 TabView 行为）。
    private var tabStack: some View {
        ZStack {
            tabContent(.chats) {
                V4ChatsTabRoot(
                    context: chatsShellContext,
                    route: $chatsRoute,
                    externalJoinCode: $externalJoinCode,
                    onOpenPlusMenu: { plusMenuPresented = true }
                ) {
                    chatHome
                }
            }

            tabContent(.contacts) {
                ContactsHomeView(
                    authController: authController,
                    contactsController: dependencies.contactsController,
                    addFriendController: dependencies.addFriendController,
                    chatListController: dependencies.chatListController,
                    realtimeController: dependencies.chatRealtimeController,
                    makeDetailController: dependencies.makeChatDetailController,
                    makeGroupManagementController: dependencies.makeGroupManagementController,
                    mediaAPI: dependencies.mediaAPI,
                    attachmentCache: dependencies.messageAttachmentCache,
                    notificationNavigation: notificationNavigation,
                    discoverServices: dependencies.discoverServices,
                    avatarCache: dependencies.mediaAvatarCache,
                    makeBlockedUsersController: mineEnvironmentWithDestinations.makeBlockedUsersController
                )
            }

            tabContent(.settings) {
                V4SettingsTabView(environment: mineEnvironmentWithDestinations)
            }

            tabContent(.mine) {
                V4MineTabView(environment: mineEnvironmentWithDestinations, selfAvatar: selfAvatar)
            }
        }
        .environment(\.redCodeMessagingGaps, dependencies.messagingGapsEnvironment)
        .environment(\.chatDraftStore, dependencies.chatDrafts)
        .onAppear { dependencies.chatDrafts.activate(userID: authController.session?.user.id) }
        .environment(\.redCodeChatSettingsDestination, chatSettingsDestination)
        .environment(\.v4ChatPresenter, chatPresenter)
        .environment(\.v4SplitSelection, splitSelection)
    }

    private var chatSettingsDestination: () -> AnyView {
        {
            AnyView(ChatSettingsView(
                authController: authController,
                settingsController: dependencies.makeChatSettingsController(),
                stickerController: dependencies.makeEmojiStickerController()
            ))
        }
    }

    private func tabContent<Content: View>(_ tab: AppTab, @ViewBuilder content: () -> Content) -> some View {
        let isSelected = selectedTab == tab
        return AppNavigationContainer {
            // 子页面进出改为 v4 过渡（右滑入、下层页左移变暗）并支持全屏右滑返回；路由仍是原生 push。
            content()
                .v4PageTransitions()
        }
        .environment(\.presenceTabSelected, isSelected)
        // 主 tab 左右滑跟手：页按位置整页平移，相邻页拖动中露出（外壳不提供跟手状态时退回选中才显示）。
        .v4TabFollowPage(tab, isSelected: isSelected)
        .allowsHitTesting(isSelected)
        .accessibilityHidden(!isSelected)
        .zIndex(isSelected ? 1 : 0)
    }
}

private extension ScenePhase {
    /// 诊断日志里的前后台状态名。
    var logName: String {
        switch self {
        case .active: "active"
        case .inactive: "inactive"
        case .background: "background"
        @unknown default: "unknown"
        }
    }
}

/// 启动失败页的根（011 T043）：组合根尚未装配，单独注入语言与 v4 外观，显示本地化错误与“重试”。
struct AppStartupErrorRoot: View {
    let error: AppStartupError
    let onRetry: () -> Void
    @StateObject private var languageStore = AppLanguageStore()
    @StateObject private var appearanceStore = V4AppearanceStore()

    var body: some View {
        V4StartupErrorView(error: error, onRetry: onRetry)
            .redCodeLanguage(languageStore)
            .v4AppAppearance(appearanceStore)
    }
}

#if DEBUG
extension AppRootView {
    /// 仅 Debug：模拟器验收用的一次性登录（与 macOS `AuthDebugHooks` 相同约定）。`RC_DEBUG_LOGIN_FILE=1` 且未登录时，
    /// 读取沙盒 tmp 下的 `debug-login.json`（`{"username": "...", "password": "..."}`，由
    /// `scripts/ops/test-account.sh login-file <代号> <沙盒 tmp 路径>` 生成、权限 600；`--bundle-id` 只适用于 macOS），
    /// **读后立即删除**再登录（未设环境变量时不读也不删）。
    /// 凭据不经剪贴板、启动参数或日志（只记是否应用）；Release 不包含。
    @MainActor
    static func applyDebugLoginFileIfRequested(_ authController: AuthController) async {
        guard ProcessInfo.processInfo.environment["RC_DEBUG_LOGIN_FILE"] == "1" else { return }
        let url = URL(fileURLWithPath: NSTemporaryDirectory()).appendingPathComponent("debug-login.json")
        let data = try? Data(contentsOf: url)
        try? FileManager.default.removeItem(at: url)
        guard !authController.state.isAuthenticated else {
            AppLog.info("auth", "debug login file skipped: already authenticated")
            return
        }
        guard let data,
              let object = try? JSONSerialization.jsonObject(with: data) as? [String: String],
              let name = object["username"], let secret = object["password"] else {
            AppLog.info("auth", "debug login file missing or invalid")
            return
        }
        do {
            _ = try await authController.login(username: name, password: secret)
            AppLog.info("auth", "debug login file applied")
        } catch {
            AppLog.info("auth", "debug login file failed")
        }
    }
}
#endif
