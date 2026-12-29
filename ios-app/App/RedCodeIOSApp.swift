import SwiftUI
import RedCodeCore
import RedCodeFeatures
import RedCodeNetworking
import RedCodeStorage


#if canImport(UIKit)
import UIKit
import UserNotifications
#endif

@MainActor
final class AppDependencies {
    let authController: AuthController
    let chatListController: ChatListController
    let chatRealtimeController: ChatRealtimeController
    let groupInvitationNotifier: GroupInvitationNotifier
    let contactsController: ContactsController
    let addFriendController: AddFriendController
    let pushController: PushController
    let e2eeSessionLifecycle: E2eeSessionLifecycle
    /// 全应用唯一的全局设置缓存（`GET /settings/general`），各页面与触发点共享。
    let settingsController: SettingsController
    /// 在线状态缓存与轮询（私聊副标题、会话/联系人头像绿点共享）。
    let presenceController: PresenceController
    /// v4 用户级服务端设置（隐私、通知、已读回执、发送链接预览），WebSocket `user_settings_update` 合并到这里。
    let userSettingsController: V4UserSettingsController
    /// v4 设置页的会话分组管理（数据与会话列表共用 `chatListController.folders`）。
    let chatFolderManager: V4ChatFolderManager
    /// 014 / 019：账号权益（撤回原文可见、对方清空保留、自动翻译设置页）；WS `entitlements_update` 合并到这里。
    let entitlementsController: EntitlementsController
    /// 019：仅自己删除、批量撤回、删除聊天、已归档、二维码令牌、媒体分段、隐私例外、按会话翻译等新接口。
    let messagingGapsAPI: any MessagingGapsAPIService
    /// 023：兑换码（设置 → 我的订阅）；UI 测试夹具可替换为本地替身。
    var redeemCodeAPI: any RedeemCodeAPIService
    /// 011 T043：桌面图标未读角标（前台按会话未读设置，不计静音；服务端推送不带 badge）。
    let appIconBadge = AppIconBadgeController()
    /// 011 T052：会话输入草稿（按账号 + 会话存本机，列表显示“[草稿]”）。
    var chatDrafts = ChatDraftStore()
    /// 011 T054：手动退出时撤销本机服务端会话（与 macOS 共用；UI 测试夹具可替换）。
    var sessionRevoker: CurrentDeviceSessionRevoker
    /// 手动退出进行中（审查发现 11：重复点“退出登录”不再并发跑两条退出流程）。
    private var isLoggingOut = false
    private let feedbackAPI: any FeedbackAPIService
    let diagnosticLogRequestCoordinator: DiagnosticLogRequestCoordinator

    private let environment: RedCodeEnvironment
    private let database: RedCodeDatabase
    private let linkPreviewImageCache = FileResourceCache(namespace: "link_preview_cache")
    private lazy var linkPreviewImageStore = V4LinkPreviewImageStore(
        api: LinkPreviewAPIClient(environment: environment),
        diskCache: linkPreviewImageCache
    )
    private let chatAPIService: any ChatAPIService
    private let mediaAPIService: any MediaAPIService
    private let emojiAPIService: any EmojiAPIService
    private let settingsAPIService: any SettingsAPIService
    private let pushAPIService: any PushAPIService
    private let friendAPIService: any FriendAPIService
    private let roomAPIService: any RoomAPIService
    private let messageCacheStore: GRDBMessageCacheStore
    private let messageSearchStore: GRDBMessageSearchStore
    private let chatPreferencesStore: any ChatPreferencesStore
    private let appConfigStore: GRDBAppConfigStore
    private let incomingMessageResolver: any IncomingChatMessageResolving
    private let outgoingTextRouter: any OutgoingTextMessageRouting
    private let attachmentRouter: any AttachmentMessageRouting
    private let e2eeRoomEventHandler: any E2eeRoomEventHandling
    private let e2eeDeviceManager: E2eeDeviceManager
    private let attachmentCache = AttachmentFileCache()
    private let avatarCache = AvatarFileCache()
    private let emojiCache = EmojiFileCache()

    convenience init(
        environment: RedCodeEnvironment = .simulatorDevelopment(),
        database: RedCodeDatabase
    ) {
        // 018 T091：全部共享 API 客户端经同一个令牌恢复入口处理 401（刷新后重试一次，刷新被拒才退出并提示原因）。
        let environment = environment.withAccessTokenRecovery(AccessTokenRecovery())
        let authController = AuthController(
            api: AuthAPIClient(environment: environment),
            sessionStore: KeyValueAuthSessionStore(keyValueStore: KeychainKeyValueStore())
        )
        let chatAPIService = ChatAPIClient(environment: environment)
        let mediaAPIService = MediaAPIClient(environment: environment)
        self.init(
            environment: environment,
            database: database,
            authController: authController,
            chatAPIService: chatAPIService,
            chatV4APIService: ChatV4APIClient(environment: environment),
            mediaAPIService: mediaAPIService,
            emojiAPIService: EmojiAPIClient(environment: environment),
            settingsAPIService: SettingsAPIClient(environment: environment),
            pushAPIService: PushAPIClient(environment: environment),
            friendAPIService: FriendAPIClient(environment: environment),
            roomAPIService: RoomAPIClient(environment: environment),
            // 应用层心跳 30 s ping / 10 s 超时（与 Android 一致）；macOS 装配不传，保持原行为。
            webSocketService: WebSocketClient(
                configuration: WebSocketConfiguration(environment: environment),
                heartbeat: .default
            )
        )
    }

    init(
        environment: RedCodeEnvironment = .simulatorDevelopment(),
        database: RedCodeDatabase,
        authController: AuthController,
        chatAPIService: any ChatAPIService,
        chatV4APIService: (any ChatV4APIService)? = nil,
        mediaAPIService: (any MediaAPIService)? = nil,
        emojiAPIService: (any EmojiAPIService)? = nil,
        settingsAPIService: (any SettingsAPIService)? = nil,
        pushAPIService: (any PushAPIService)? = nil,
        friendAPIService: (any FriendAPIService)? = nil,
        roomAPIService: (any RoomAPIService)? = nil,
        chatPreferencesStore: (any ChatPreferencesStore)? = nil,
        presenceAPIService: (any PresenceAPIService)? = nil,
        entitlementsAPIService: (any EntitlementsAPIService)? = nil,
        webSocketService: any ChatWebSocketService
    ) {
        self.environment = environment
        self.database = database
        self.authController = authController
        self.sessionRevoker = CurrentDeviceSessionRevoker(api: AccountSecurityAPIClient(environment: environment))
        if let recovery = environment.accessTokenRecovery {
            authController.attach(to: recovery)
        }
        self.chatAPIService = chatAPIService
        self.mediaAPIService = mediaAPIService ?? MediaAPIClient(environment: environment)
        self.emojiAPIService = emojiAPIService ?? EmojiAPIClient(environment: environment)
        self.settingsAPIService = settingsAPIService ?? SettingsAPIClient(environment: environment)
        self.pushAPIService = pushAPIService ?? PushAPIClient(environment: environment)
        self.chatPreferencesStore = chatPreferencesStore ?? UserDefaultsChatPreferencesStore()
        self.appConfigStore = GRDBAppConfigStore(database: database)
        let resolvedFriendAPIService = friendAPIService ?? FriendAPIClient(environment: environment)
        self.friendAPIService = resolvedFriendAPIService
        self.roomAPIService = roomAPIService ?? RoomAPIClient(environment: environment)
        let e2eeSecureState = E2eeSecureStateStore(
            cipher: CryptoKitE2eeStateCipher(keyStore: KeychainKeyValueStore()),
            blobs: GRDBE2eeStateBlobStore(database: database)
        )
        let e2eeMLSAPI = E2eeMLSAPIClient(apiClient: APIClient(environment: environment))
        let e2eeDevices = E2eeDeviceLifecycle(
            storage: e2eeSecureState,
            mlsApi: e2eeMLSAPI
        )
        self.e2eeSessionLifecycle = E2eeSessionLifecycle(
            settings: SettingsE2eeRuntimeProvider(settings: self.settingsAPIService),
            devices: e2eeDevices,
            secureState: E2eeAccountSecureStateCleaner { accountID in
                try await e2eeSecureState.delete(accountID: accountID)
            },
            deviceLabel: "iPhone"
        )
        let directMessageCoordinator = E2eeDirectMessageCoordinator(
            storage: e2eeSecureState,
            lifecycle: e2eeDevices,
            api: e2eeMLSAPI
        )
        self.e2eeDeviceManager = E2eeDeviceManager(storage: e2eeSecureState, api: e2eeMLSAPI)
        let e2eeRoomEventHandler = E2eeRoomEventCoordinator(
            sessionStatus: self.e2eeSessionLifecycle,
            currentSession: { [weak authController] in authController?.session },
            coordinator: directMessageCoordinator
        )
        self.e2eeRoomEventHandler = e2eeRoomEventHandler
        let incomingMessageResolver = E2eeIncomingMessageResolver(
            sessionStatus: self.e2eeSessionLifecycle,
            decryptor: directMessageCoordinator,
            deviceLabel: "iPhone"
        )
        self.incomingMessageResolver = incomingMessageResolver
        self.outgoingTextRouter = E2eeOutgoingTextRouter(
            sessionStatus: self.e2eeSessionLifecycle,
            sender: directMessageCoordinator,
            deviceLabel: "iPhone"
        )
        self.attachmentRouter = E2eeAttachmentMessageRouter(
            sessionStatus: self.e2eeSessionLifecycle,
            coordinator: directMessageCoordinator,
            deviceLabel: "iPhone"
        )
        let chatListController = ChatListController(
            api: chatAPIService,
            cacheStore: GRDBChatSummaryCacheStore(database: database),
            // 011 FR-021 / FR-028：会话分组与标为未读（v3 服务端 404 时自动降级；未注入时按不支持处理）；
            // 归档记录存本机。
            v4API: chatV4APIService,
            archivedStore: V4ArchivedChatsStore()
        )
        let messageCacheStore = GRDBMessageCacheStore(database: database)
        let messagingGapsAPI = MessagingGapsAPIClient(environment: environment)
        self.messagingGapsAPI = messagingGapsAPI
        let feedbackAPI = FeedbackAPIClient(environment: environment)
        self.feedbackAPI = feedbackAPI
        chatListController.messagingGapsAPI = messagingGapsAPI
        self.redeemCodeAPI = RedeemCodeAPIClient(environment: environment)
        let entitlementsController = EntitlementsController(
            api: entitlementsAPIService ?? EntitlementsAPIClient(environment: environment),
            cache: EntitlementsCacheStore()
        )
        self.entitlementsController = entitlementsController
        self.chatListController = chatListController
        self.messageCacheStore = messageCacheStore
        self.messageSearchStore = GRDBMessageSearchStore(messageCacheStore: messageCacheStore)
        let settingsController = SettingsController(
            authController: authController,
            api: self.settingsAPIService,
            configStore: self.appConfigStore,
            distribution: AppDistribution.current()
        )
        self.settingsController = settingsController
        self.contactsController = ContactsController(
            api: resolvedFriendAPIService,
            cacheStore: GRDBContactCacheStore(database: database),
            groupInvitations: self.roomAPIService as? any GroupExtrasAPIService,
            settings: settingsController
        )
        self.addFriendController = AddFriendController(api: resolvedFriendAPIService)
        let pushController = PushController(
            authController: authController,
            api: self.pushAPIService,
            identityStore: UserDefaultsPushDeviceIdentityStore()
        )
        self.pushController = pushController
        self.chatRealtimeController = ChatRealtimeController(
            webSocket: webSocketService,
            listController: chatListController,
            messageCacheStore: messageCacheStore,
            localNotificationService: pushController,
            incomingResolver: incomingMessageResolver,
            roomEventHandler: e2eeRoomEventHandler,
            networkMonitor: NWPathRealtimeNetworkMonitor()
        )
        // 016 FR-040：实时连接鉴权被拒时用刷新令牌换新令牌；刷新被拒（令牌过期、设备已撤销）则退出登录回到登录页
        // （只清会话，不删本机 E2EE 状态与缓存，与手动退出不同）。
        // 018 T091：刷新被拒时由 AuthController 被动结束会话并记录原因（令牌失效 / 封禁 / 账号已删除），登录页提示。
        self.chatRealtimeController.tokenRefresher = { [weak authController] in
            guard let authController else { return .rejected }
            return await authController.recoverAccessToken(after: nil)
        }
        let groupInvitationNotifier = GroupInvitationNotifier(
            contactsController: self.contactsController,
            tokenProvider: { [weak authController] in authController?.session?.token }
        )
        self.groupInvitationNotifier = groupInvitationNotifier
        self.chatRealtimeController.groupInvitationHandler = { event in
            await groupInvitationNotifier.handle(event)
        }
        let contactsController = self.contactsController
        // 好友备注（V23-30）：本地通知发送者名用备注；对方删好友时重读好友列表，备注随之消失。
        pushController.friendRemarks = { [weak contactsController] in contactsController?.friendRemarks ?? [:] }
        pushController.pushWakeHandler = { [weak realtimeController = self.chatRealtimeController] roomID in
            Task { await realtimeController?.handlePushWake(roomID: roomID) }
        }
        self.chatRealtimeController.friendshipDeletedHandler = { [weak contactsController, weak authController] in
            guard let token = authController?.session?.token else { return }
            try? await contactsController?.refreshContacts(token: token)
        }
        // 011 T043：好友申请实时变化（新申请 / 对方接受 / 拒绝）刷新底栏角标、申请列表与好友列表。
        self.chatRealtimeController.friendRequestUpdateHandler = { [weak contactsController, weak authController] in
            guard let token = authController?.session?.token else { return }
            await contactsController?.handleFriendRequestUpdate(token: token)
        }
        self.presenceController = PresenceController(
            api: presenceAPIService ?? PresenceAPIClient(environment: environment),
            tokenProvider: { [weak authController] in authController?.session?.token },
            listTargets: { [weak chatListController, weak contactsController] in
                Self.presenceListTargets(
                    chats: chatListController?.chats ?? [],
                    contacts: contactsController?.contacts ?? []
                )
            }
        )
        // WebSocket 鉴权成功（含重连）后按需刷新全局设置；服务端不推送设置变更。
        // 014：同时重新读取权益（`entitlements_update` 只投递在线连接）。
        self.chatRealtimeController.authenticatedHandler = { [weak settingsController, weak entitlementsController] in
            Task { await settingsController?.refreshGeneralSettingsIfStale() }
            Task { await entitlementsController?.refresh() }
        }
        self.chatRealtimeController.retentionPolicyProvider = { [weak entitlementsController] in
            entitlementsController?.retentionPolicy ?? .hidden
        }
        self.chatRealtimeController.entitlementsHandler = { [weak entitlementsController] update in
            entitlementsController?.apply(update)
        }
        // 权益收窄（到期 / 撤销）或服务端确认未开通：擦除本机缓存、打开中的会话与会话列表末条预览里不应再显示的原文
        // （019 T044 S1，含“对方清空”保留的原文）。
        let realtimeForPurge = self.chatRealtimeController
        entitlementsController.onRetentionRevoked = { [weak realtimeForPurge] policy in
            realtimeForPurge?.handleRetentionRevoked(policy)
        }
        // 011 T030：用户级服务端设置与会话分组管理（v3 服务端 404/405 时设置页隐藏对应项）。
        let userSettingsController = V4UserSettingsController(
            api: UserSettingsAPIClient(environment: environment),
            token: { [weak authController] in authController?.session?.token }
        )
        userSettingsController.onLinkPreviewEnabledChange = { enabled in
            V4ChatPreferences.shared.setSendsLinkPreviews(enabled)
        }
        userSettingsController.onRoomNotificationsReset = { [weak chatListController, weak authController] in
            guard let token = authController?.session?.token else { return }
            Task { try? await chatListController?.refreshChats(token: token) }
        }
        self.userSettingsController = userSettingsController
        self.chatFolderManager = V4ChatFolderManager(
            listController: chatListController,
            api: chatV4APIService as? any ChatFolderManagementAPIService,
            token: { [weak authController] in authController?.session?.token }
        )
        self.chatRealtimeController.userSettingsHandler = { [weak userSettingsController] update in
            guard let userSettingsController else { return }
            if let update {
                userSettingsController.apply(event: update)
            } else {
                await userSettingsController.load()
            }
        }
        #if os(iOS)
        let diagPlatform = "ios"
        #else
        let diagPlatform = "macos"
        #endif
        let diagCoordinator = DiagnosticLogRequestCoordinator(
            api: DiagnosticLogRequestAPIClient(environment: environment),
            feedbackAPI: feedbackAPI,
            platform: diagPlatform,
            tokenProvider: { [weak authController] in authController?.session?.token },
            logBuilder: { days in await Self.buildDiagnosticLog(days: days) },
            clientInfoProvider: { Self.diagnosticClientInfo() }
        )
        self.diagnosticLogRequestCoordinator = diagCoordinator
        self.chatRealtimeController.diagnosticLogRequestHandler = { [weak diagCoordinator] in
            await diagCoordinator?.checkPending(force: true)
        }
    }

    /// 会话列表里的私聊对象 + 好友，去重保序（群聊不参与）。
    static func presenceListTargets(chats: [ChatSummary], contacts: [ContactSummary]) -> [String] {
        var seen = Set<String>()
        let ids = chats.filter { $0.roomType == .privateChat }.compactMap(\.friendUserID) + contacts.map(\.userID)
        return ids.filter { !$0.isEmpty && seen.insert($0).inserted }
    }

    /// 前后台切换：上报 WebSocket presence，并暂停/恢复在线状态轮询。
    /// 切后台时申请短暂后台执行时间，尽量把 background 帧发出去。
    func updateAppPresence(foreground: Bool) {
        presenceController.setAppForeground(foreground)
        let realtime = chatRealtimeController
        guard !foreground else {
            Task { await realtime.updatePresence(foreground: true) }
            return
        }
        let background = BackgroundExecutionDefaults.make()
        let token = background.begin(name: "presence-background", onExpire: {})
        Task {
            await realtime.updatePresence(foreground: false)
            background.end(token)
        }
    }

    /// 打开本机数据库并装配组合根；数据库打开或迁移失败返回 `.database`（011 T043：不再 `fatalError`）。
    static func simulatorDevelopment(
        environment: RedCodeEnvironment = .simulatorDevelopment()
    ) -> Result<AppDependencies, AppStartupError> {
        do {
            let database = try RedCodeDatabase.makeDatabase()
            return .success(AppDependencies(environment: environment, database: database))
        } catch {
            return .failure(.database(String(describing: error)))
        }
    }

    /// 先启动本地诊断日志与崩溃上报，再装配依赖；两者都与登录态无关。只执行一次（重试只重新装配）。
    static func installCrashReporting() {
        let environment = (try? RedCodeEnvironment.configuredDevelopment()) ?? .simulatorDevelopment()
        if CrashReporting.shouldStart() {
            // 011 T041：Application Support/logs（不进备份），UI 测试夹具不写文件日志。
            DiagnosticLogs.start(environment: environment)
            networkPathLogger.start()
        }
        CrashReporting.start(environment: environment)
    }

    /// 网络路径变化日志（进程级，常驻）。
    static let networkPathLogger = NetworkPathLogger()

    #if DEBUG
    /// UI 测试：`RED_CODE_UI_TESTING_STARTUP_FAILURES=N` 让前 N 次装配按数据库打开失败处理（验证错误页与重试）。
    private static var simulatedStartupFailures: Int = {
        Int(ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_STARTUP_FAILURES"] ?? "") ?? 0
    }()
    #endif

    /// 装配组合根：运行环境配置无效返回 `.configuration`，本机数据库打不开返回 `.database`，由启动错误页提示并可重试。
    static func bootstrap() -> Result<AppDependencies, AppStartupError> {
        #if DEBUG
        if simulatedStartupFailures > 0 {
            simulatedStartupFailures -= 1
            return .failure(.database("SQLite error 13: database or disk is full (ui-test simulated)"))
        }
        if ProcessInfo.processInfo.arguments.contains("--redcode-ui-testing-auth-fixture") {
            return .success(uiTestingAuthFixture())
        }
        if ProcessInfo.processInfo.arguments.contains("--redcode-ui-testing-chat-fixture") {
            return .success(uiTestingChatFixture())
        }
        #endif
        let environment: RedCodeEnvironment
        do {
            environment = try RedCodeEnvironment.configuredDevelopment()
        } catch {
            return .failure(.configuration(String(describing: error)))
        }
        return simulatorDevelopment(environment: environment)
    }

    func makeChatDetailController() -> ChatDetailController {
        let controller = ChatDetailController(
            api: chatAPIService,
            pollAPI: PollAPIClient(environment: environment),
            messageCacheStore: messageCacheStore,
            mediaAPI: mediaAPIService,
            attachmentCache: attachmentCache,
            incomingResolver: incomingMessageResolver,
            outgoingTextRouter: outgoingTextRouter,
            attachmentRouter: attachmentRouter,
            messageRuntime: { [settingsController] in
                await settingsController.refreshGeneralSettingsIfStale(maxAge: 60)
                return await MainActor.run {
                    settingsController.generalSettings?.messageRuntime ?? MessageRuntimeSettings()
                }
            }
        )
        // 019：仅自己删除、批量撤回、对方操作事件；原文可见规则随权益实时更新。
        controller.messagingGapsAPI = messagingGapsAPI
        entitlementsController.bind(controller)
        // 019 FR-015：发送返回 40306 时把会话列表里的私聊标为已注销（会话页、转发目标随之更新）。
        controller.onPeerAccountDeleted = { [weak list = self.chatListController] roomID in
            list?.markPeerAccountDeleted(roomID: roomID)
        }
        return controller
    }

    /// 019：资料页、聊天信息页等经环境读取的新能力依赖。
    var messagingGapsEnvironment: MessagingGapsEnvironment {
        MessagingGapsEnvironment(
            api: messagingGapsAPI,
            entitlements: entitlementsController,
            userSettings: userSettingsController,
            messageCache: messageCacheStore,
            mediaAPI: mediaAPIService,
            attachmentCache: attachmentCache,
            chatList: chatListController,
            rooms: roomAPIService
        )
    }

    /// 登录 / 恢复会话、回到前台时读取权益（按账号缓存，失败保留上次结果）。
    func refreshEntitlements() async {
        guard let session = authController.session else { return }
        await entitlementsController.activate(accountID: session.user.id) { [weak authController] in
            authController?.session?.token
        }
    }

    var mediaAPI: any MediaAPIService {
        mediaAPIService
    }

    /// “发现”Tab（扫一扫、我的二维码、扫码登录确认）所需服务。
    var discoverServices: DiscoverServices {
        var services = DiscoverServices(
            qrAPI: QRAPIClient(environment: environment),
            friendAPI: friendAPIService,
            mediaAPI: mediaAPIService,
            avatarCache: avatarCache
        )
        services.qrTokenAPI = messagingGapsAPI
        return services
    }

    var emojiAPI: any EmojiAPIService {
        emojiAPIService
    }

    var messageAttachmentCache: AttachmentFileCache {
        attachmentCache
    }

    var mediaAvatarCache: AvatarFileCache {
        avatarCache
    }

    var mediaEmojiCache: EmojiFileCache {
        emojiCache
    }

    /// 批次 B：聊天新增服务（消息操作 / 翻译 / 群成员），E2EE 状态取自当前会话生命周期。
    var chatServices: ChatServices {
        ChatServices.live(
            environment: environment,
            rooms: roomAPIService,
            isEndToEndEncrypted: { [weak e2eeSessionLifecycle] in
                guard let e2eeSessionLifecycle else { return false }
                switch e2eeSessionLifecycle.status {
                case .ready, .blocked: return true
                case .signedOut, .plaintext: return false
                }
            },
            linkPreviewImageStore: linkPreviewImageStore
        )
    }

    func makeGroupManagementController() -> GroupManagementController {
        GroupManagementController(
            api: roomAPIService,
            cacheStore: GRDBGroupCacheStore(database: database),
            roomEventHandler: e2eeRoomEventHandler,
            mediaAPI: mediaAPIService,
            avatarCache: avatarCache
        )
    }

    func makeMessageSearchController() -> MessageSearchController {
        MessageSearchController(
            localSearchStore: messageSearchStore,
            remoteAPI: chatAPIService,
            canUseRemoteSearch: { [weak e2eeSessionLifecycle] in
                guard let e2eeSessionLifecycle else { return false }
                if case .plaintext = e2eeSessionLifecycle.status { return true }
                return false
            }
        )
    }

    func makeEmojiStickerController() -> EmojiStickerController {
        EmojiStickerController(api: emojiAPIService, emojiCache: emojiCache)
    }

    func makeChatSettingsController() -> ChatSettingsController {
        ChatSettingsController(
            preferencesStore: chatPreferencesStore,
            messageCacheStore: messageCacheStore,
            attachmentCache: attachmentCache,
            avatarCache: avatarCache,
            emojiCache: emojiCache
        )
    }

    /// 返回共享实例，保证登录页、“我的”与好友申请页读到同一份全局设置缓存。
    func makeSettingsController() -> SettingsController {
        settingsController
    }

    func makeAppUpdateController() -> AppUpdateController {
        // 任一接口 / WebSocket 返回 426（客户端版本过低）时经共享信号切到强制更新阻断页。
        AppUpdateController(
            api: settingsAPIService,
            currentVersion: Self.bundleVersion,
            channel: AppDistribution.current().versionChannel,
            distribution: AppDistribution.current(),
            upgradeSignal: .shared
        )
    }

    func makeNotificationPromptController() -> NotificationPromptController {
        NotificationPromptController(
            access: SystemNotificationPermissionAccess(),
            version: Int(Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "") ?? 0
        )
    }

    private static var bundleVersion: String {
        Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.1.0"
    }

    /// “我的”Tab 的全部依赖（资料、账号安全、设置、语言、通知、更新）。
    /// 网络诊断页依赖：API/WS 地址、实时连接状态与 `/healthz` 探测。
    func makeNetworkDiagnosticsContext() -> NetworkDiagnosticsContext {
        NetworkDiagnosticsContext.live(
            environment: environment,
            webSocketStatus: { [weak chatRealtimeController] in chatRealtimeController?.connectionStatus }
        )
    }

    func makeMineEnvironment(languageStore: AppLanguageStore) -> MineEnvironment {
        let securityAPI = AccountSecurityAPIClient(environment: environment)
        let session: MineSessionProvider = { [weak authController] in authController?.session }
        let preferences = MinePreferencesController()
        var mine = MineEnvironment(
            authController: authController,
            languageStore: languageStore,
            preferences: preferences,
            notificationAccess: SystemNotificationPermissionAccess(),
            media: MineMediaContext(
                mediaAPI: mediaAPIService,
                avatarCache: avatarCache,
                token: { [weak authController] in authController?.session?.token }
            ),
            makeSettingsController: { [unowned self] in self.makeSettingsController() },
            makeProfileController: { [unowned self] in
                ProfileController(authController: self.authController, mediaAPI: self.mediaAPIService)
            },
            makeLoginDevicesController: { LoginDevicesController(api: securityAPI, currentSession: session) },
            makeLoginHistoryController: { LoginHistoryController(api: securityAPI, currentSession: session) },
            makeBlockedUsersController: { BlockedUsersController(api: securityAPI, currentSession: session) },
            makeDeactivateController: {
                DeactivateAccountController(api: securityAPI, currentSession: session)
            },
            makeChatSettingsController: { [unowned self] in self.makeChatSettingsController() },
            makeEmojiStickerController: { [unowned self] in self.makeEmojiStickerController() },
            makeE2eeDeviceManagementController: { [unowned self] in self.makeE2eeDeviceManagementController() },
            onLogout: { [unowned self] in await self.logoutAndClearLocalState() },
            networkDiagnostics: makeNetworkDiagnosticsContext()
        )
        let storageAttachments = attachmentCache
        let storageAvatars = avatarCache
        let storageEmoji = emojiCache
        mine.v4Settings = V4SettingsDependencies(
            userSettings: userSettingsController,
            folderManager: chatFolderManager,
            entitlements: entitlementsController,
            messagingGapsAPI: messagingGapsAPI,
            feedbackAPI: feedbackAPI,
            redeemCodeAPI: redeemCodeAPI,
            makeStorageController: {
                StorageUsageController(attachmentCache: storageAttachments, avatarCache: storageAvatars, emojiCache: storageEmoji)
            },
            diagnosticLog: Self.feedbackDiagnosticLog(),
            friends: { [weak contactsController] in Self.friendInfos(contactsController?.contacts ?? []) },
            token: { [weak authController] in authController?.session?.token }
        )
        return mine
    }

    /// 019 FR-032：反馈附带的脱敏诊断日志（文件日志未启用时为 nil，反馈页隐藏该开关）。
    static func feedbackDiagnosticLog() -> (@MainActor () async -> Data?)? {
        guard DiagnosticLogs.current != nil else { return nil }
        return { await buildDiagnosticLog(days: FeedbackDiagnosticLog.defaultDays) }
    }

    static func buildDiagnosticLog(days: Int) async -> Data? {
        guard let logs = DiagnosticLogs.current else { return nil }
        await AppLog.flush()
        var info = logs.info
        info.appLanguage = info.appLanguage ?? RedCodeL10n.effectiveLanguage.rawValue
        let exporter = logs.exporter
        let exportInfo = info
        let clampedDays = max(1, min(7, days))
        let task = Task.detached(priority: .userInitiated) { () -> Data in
            FeedbackDiagnosticLog.build(exporter: exporter, info: exportInfo, days: clampedDays)
        }
        return await task.value
    }

    static func diagnosticClientInfo() -> FeedbackClientInfo? {
        guard let logs = DiagnosticLogs.current else { return nil }
        let info = logs.info
        #if os(iOS)
        let platform = "ios"
        #else
        let platform = "macos"
        #endif
        return FeedbackClientInfo(
            appVersion: info.appVersion,
            build: info.buildNumber,
            platform: platform,
            os: "\(info.operatingSystem) \(info.operatingSystemVersion)",
            model: info.deviceModel,
            network: nil
        )
    }

    /// 019 FR-034：例外名单选人用的好友（来自通讯录缓存）。
    static func friendInfos(_ contacts: [ContactSummary]) -> [FriendInfo] {
        contacts.map { contact in
            let user = AuthUser(
                id: contact.userID,
                username: contact.username,
                nickname: contact.nickname,
                avatarURL: contact.avatarURL,
                avatarObjectKey: contact.avatarObjectKey,
                accountDeleted: contact.accountDeleted
            )
            return FriendInfo(id: contact.userID, user: user, remark: contact.remark)
        }
    }

    func makeE2eeDeviceManagementController() -> E2eeDeviceManagementController {
        E2eeDeviceManagementController(
            currentSession: { [weak authController] in authController?.session },
            deviceManager: e2eeDeviceManager,
            lifecycle: e2eeSessionLifecycle,
            roomIDs: { [weak chatListController] token in
                guard let chatListController else { return [] }
                try await chatListController.refreshChats(token: token)
                return chatListController.chats.map(\.roomID)
            },
            roomEventHandler: e2eeRoomEventHandler
        )
    }

    var chatBackgroundPreferences: any ChatPreferencesStore {
        chatPreferencesStore
    }

    func clearLocalStateAfterLogout() async {
        presenceController.reset()
        userSettingsController.reset()
        entitlementsController.reset()
        V4ChatPreferences.shared.setSendsLinkPreviews(true)
        await chatRealtimeController.stop()
        await pushController.clearNotificationState()
        try? GRDBChatSummaryCacheStore(database: database).clearAll()
        try? messageCacheStore.clearAll()
        try? GRDBContactCacheStore(database: database).clearAll()
        try? GRDBGroupCacheStore(database: database).clearAll()
        try? appConfigStore.clearAll()
        try? await attachmentCache.clearAll()
        try? await avatarCache.clearAll()
        try? await emojiCache.clearAll()
        try? await chatPreferencesStore.resetBackground()
    }

    func logoutAndClearLocalState() async {
        guard !isLoggingOut else {
            AppLog.info("auth", "logout already in progress, skip")
            return
        }
        isLoggingOut = true
        defer { isLoggingOut = false }
        if let userID = authController.session?.user.id { chatDrafts.clearAccount(userID: userID) }
        await pushController.unregisterCurrentDevice()
        try? await e2eeSessionLifecycle.onLogout()
        #if DEBUG
        // 验收钩子：撤销前让访问令牌失效，验证“访问令牌过期时退出仍能刷新并撤销”（审查发现 1）。
        if ProcessInfo.processInfo.environment["RED_CODE_DEBUG_EXPIRE_ACCESS_TOKEN_BEFORE_REVOKE"] == "1" {
            authController.debugInvalidateAccessToken()
        }
        #endif
        // 011 T054：撤销本机服务端会话（尽力而为，5 秒时限，失败不阻塞）；先停实时连接，避免撤销断线后重连触发被动退出。
        try? await authController.logoutRevokingCurrentDevice(with: sessionRevoker) { [chatRealtimeController] in
            await chatRealtimeController.stop()
        }
        await clearLocalStateAfterLogout()
    }

    func initializePushForAuthenticatedSession() async {
        pushController.restoreStoredIdentity()
        guard authController.state.isAuthenticated else {
            return
        }
        RedCodePushAppDelegate.install(pushController: pushController)
        let granted = await pushController.requestLocalNotificationPermission()
        guard granted else {
            AppLog.info("push", "apns registration skipped reason=permission-not-granted")
            return
        }
        #if canImport(UIKit)
        AppLog.info("push", "apns registration requested")
        UIApplication.shared.registerForRemoteNotifications()
        #endif
    }
}

@MainActor
@main
struct RedCodeIOSApp: App {
    // 崩溃上报在一切初始化之前安装（含数据库/依赖装配阶段的崩溃）；装配失败显示启动错误页并可重试（011 T043）。
    @StateObject private var startup: AppStartup<AppDependencies>
    #if canImport(UIKit)
    @UIApplicationDelegateAdaptor(RedCodePushAppDelegate.self) private var pushAppDelegate
    #endif

    init() {
        AppDependencies.installCrashReporting()
        _startup = StateObject(wrappedValue: AppStartup(bootstrap: { AppDependencies.bootstrap() }))
    }

    var body: some Scene {
        WindowGroup {
            switch startup.result {
            case .success(let dependencies):
                AppRootView(dependencies: dependencies)
                    .onAppear {
                        RedCodePushAppDelegate.install(pushController: dependencies.pushController)
                    }
            case .failure(let error):
                AppStartupErrorRoot(error: error) { startup.retry() }
            }
        }
    }
}

#if canImport(UIKit)
@MainActor
final class RedCodePushAppDelegate: NSObject, UIApplicationDelegate, UNUserNotificationCenterDelegate {
    private static weak var installedPushController: PushController?
    private static var pendingPayloads: [PushNotificationPayload] = []

    static func install(pushController: PushController) {
        installedPushController = pushController
        pendingPayloads.forEach { pushController.handleNotificationPayload($0) }
        pendingPayloads.removeAll()
    }

    private static func deliver(_ payload: PushNotificationPayload) {
        if let installedPushController {
            installedPushController.handleNotificationPayload(payload)
        } else {
            pendingPayloads.append(payload)
        }
    }

    nonisolated func application(
        _ application: UIApplication,
        didFinishLaunchingWithOptions launchOptions: [UIApplication.LaunchOptionsKey: Any]? = nil
    ) -> Bool {
        UNUserNotificationCenter.current().delegate = self
        return true
    }

    nonisolated func applicationWillTerminate(_ application: UIApplication) {
        AppLog.info("lifecycle", "will terminate")
        AppLog.flushSync()
    }

    nonisolated func applicationDidReceiveMemoryWarning(_ application: UIApplication) {
        AppLog.warn("lifecycle", "memory warning")
        Task { @MainActor in
            LocalMediaPreviewCache.handleMemoryWarning()
        }
    }

    nonisolated func application(
        _ application: UIApplication,
        didRegisterForRemoteNotificationsWithDeviceToken deviceToken: Data
    ) {
        let tokenData = Data(deviceToken)
        Task { @MainActor [tokenData] in
            try? await Self.installedPushController?.registerAPNsDeviceToken(tokenData)
        }
    }

    nonisolated func application(
        _ application: UIApplication,
        didFailToRegisterForRemoteNotificationsWithError error: Error
    ) {
        let message = error.localizedDescription
        Task { @MainActor [message] in
            Self.installedPushController?.recordRemoteRegistrationFailure(message)
        }
    }

    nonisolated func application(
        _ application: UIApplication,
        didReceiveRemoteNotification userInfo: [AnyHashable: Any],
        fetchCompletionHandler completionHandler: @escaping (UIBackgroundFetchResult) -> Void
    ) {
        let payload = PushNotificationPayload(userInfo: userInfo)
        AppLog.info("push", "remote received \(Self.payloadLogFields(payload))")
        Task { @MainActor [payload] in
            Self.deliver(payload)
        }
        completionHandler(.newData)
    }

    nonisolated func userNotificationCenter(
        _ center: UNUserNotificationCenter,
        didReceive response: UNNotificationResponse
    ) async {
        let payload = PushNotificationPayload(userInfo: response.notification.request.content.userInfo)
        AppLog.info("notify", "opened \(Self.payloadLogFields(payload)) action=\(response.actionIdentifier)")
        await MainActor.run {
            Self.deliver(payload)
        }
    }

    nonisolated func userNotificationCenter(
        _ center: UNUserNotificationCenter,
        willPresent notification: UNNotification
    ) async -> UNNotificationPresentationOptions {
        // App 在前台时不弹系统横幅（会话列表与未读数已提示）；记录被压下的通知，便于排查“前台没提示”。
        let payload = PushNotificationPayload(userInfo: notification.request.content.userInfo)
        AppLog.info("notify", "skip reason=app-foreground source=system-present \(Self.payloadLogFields(payload))")
        return []
    }

    /// 推送载荷里只记类型与 ID（不记标题、正文、发送者名）。
    nonisolated static func payloadLogFields(_ payload: PushNotificationPayload) -> String {
        "type=\(payload.type.rawValue) room=\(LogFormat.id(payload.roomID)) msg=\(LogFormat.id(payload.messageID))"
    }
}
#else
@MainActor
enum RedCodePushAppDelegate {
    static func install(pushController: PushController) {}
}
#endif
