import SwiftUI
import Combine
import RedCodeCore
import RedCodeNetworking

#if canImport(UIKit)
import UIKit
#endif

// v4 设置 Tab 的容器（011 T030）：把现有控制器（偏好、通知权限、缓存、语言、外观、账号安全）与新的
// 服务端设置控制器 / 分组管理接到 `V4SettingsPages.swift` 的显示部件上，并负责页内导航与提示。

/// 设置模块的 v4 依赖，由 App 层装配后放进 `MineEnvironment.v4Settings`；为 nil 时设置 Tab 沿用 v3 页面。
@MainActor
public struct V4SettingsDependencies {
    public let userSettings: V4UserSettingsController
    public let folderManager: V4ChatFolderManager
    /// 019：账号权益（自动翻译设置页按权益显示）。
    public var entitlements: EntitlementsController?
    /// 019：隐私例外名单、按会话翻译等新接口。
    public var messagingGapsAPI: (any MessagingGapsAPIService)?
    /// 019 FR-032：反馈附件与扩展字段。
    public var feedbackAPI: (any FeedbackAPIService)?
    /// 023：兑换码接口（“我的订阅”页）；nil 时不显示该入口。
    public var redeemCodeAPI: (any RedeemCodeAPIService)?
    /// 019 FR-031：存储分类与自动下载（设备级）。
    public var makeStorageController: (@MainActor () -> StorageUsageController)?
    /// 019 FR-032：反馈附带的脱敏诊断日志；nil 表示文件日志未启用。
    public var diagnosticLog: (@MainActor () async -> Data?)?
    /// 019 FR-034：例外名单选人用的好友列表。
    public var friends: (@MainActor () -> [FriendInfo])?
    /// 当前访问令牌。
    public var token: @MainActor () -> String?

    public init(
        userSettings: V4UserSettingsController,
        folderManager: V4ChatFolderManager,
        entitlements: EntitlementsController? = nil,
        messagingGapsAPI: (any MessagingGapsAPIService)? = nil,
        feedbackAPI: (any FeedbackAPIService)? = nil,
        redeemCodeAPI: (any RedeemCodeAPIService)? = nil,
        makeStorageController: (@MainActor () -> StorageUsageController)? = nil,
        diagnosticLog: (@MainActor () async -> Data?)? = nil,
        friends: (@MainActor () -> [FriendInfo])? = nil,
        token: @escaping @MainActor () -> String? = { nil }
    ) {
        self.userSettings = userSettings
        self.folderManager = folderManager
        self.entitlements = entitlements
        self.messagingGapsAPI = messagingGapsAPI
        self.feedbackAPI = feedbackAPI
        self.redeemCodeAPI = redeemCodeAPI
        self.makeStorageController = makeStorageController
        self.diagnosticLog = diagnosticLog
        self.friends = friends
        self.token = token
    }
}

/// v4 子页外框：分组顶栏（返回 + 标题 + 可选右侧按钮）+ 滚动内容；隐藏底栏与系统导航栏。
struct V4SettingsSubpage<Trailing: View, Content: View>: View {
    let title: String
    @ViewBuilder let trailing: () -> Trailing
    @ViewBuilder let content: () -> Content
    @Environment(\.dismiss) private var dismiss

    init(_ title: String, @ViewBuilder trailing: @escaping () -> Trailing, @ViewBuilder content: @escaping () -> Content) {
        self.title = title
        self.trailing = trailing
        self.content = content
    }

    var body: some View {
        V4ContactsSubpage(title: title, onBack: { dismiss() }, trailing: trailing, content: content)
    }
}

extension V4SettingsSubpage where Trailing == EmptyView {
    init(_ title: String, @ViewBuilder content: @escaping () -> Content) {
        self.init(title, trailing: { EmptyView() }, content: content)
    }
}

// MARK: - 设置 Tab 根页

/// “设置”Tab 根页：v4 设置首页（没有 v4 依赖时只显示加载态，生产装配不会出现）。
public struct V4SettingsTabView: View {
    private let environment: MineEnvironment
    @StateObject private var settingsController: SettingsController

    public init(environment: MineEnvironment) {
        self.environment = environment
        _settingsController = StateObject(wrappedValue: environment.makeSettingsController())
    }

    public var body: some View {
        if let dependencies = environment.v4Settings {
            V4SettingsHomeView(
                environment: environment,
                settingsController: settingsController,
                userSettings: dependencies.userSettings,
                folderManager: dependencies.folderManager,
                listController: dependencies.folderManager.listController
            )
        } else {
            // 生产装配（`AppDependencies.makeMineEnvironment`）总会提供 v4 设置依赖；v3 设置页已删除（011 T031 收尾）。
            V4Loading()
        }
    }
}

struct V4SettingsHomeView: View {
    let environment: MineEnvironment
    @ObservedObject var settingsController: SettingsController
    @ObservedObject var userSettings: V4UserSettingsController
    @ObservedObject var folderManager: V4ChatFolderManager
    @ObservedObject var listController: ChatListController
    @ObservedObject private var languageStore: AppLanguageStore
    @EnvironmentObject private var appearance: V4AppearanceStore
    @State private var route: V4SettingsEntry?
    @State private var confirmLogout = false
    /// 退出进行中（撤销本机会话最长约 5 秒）：退出行显示进度并禁用，防重复点（审查发现 11）。
    @State private var isLoggingOut = false
    /// 019 FR-030：账号权益开通自动翻译设置时显示入口（随 `entitlements_update` 变化）。
    @State private var showsAutoTranslation = false
    /// 023：“我的订阅”行右侧的当前套餐名（多个时显示个数）。
    @State private var subscriptionSummary: String?

    init(
        environment: MineEnvironment,
        settingsController: SettingsController,
        userSettings: V4UserSettingsController,
        folderManager: V4ChatFolderManager,
        listController: ChatListController
    ) {
        self.environment = environment
        self.settingsController = settingsController
        self.userSettings = userSettings
        self.folderManager = folderManager
        self.listController = listController
        _languageStore = ObservedObject(wrappedValue: environment.languageStore)
    }

    private var sections: [[V4SettingsEntry]] {
        V4SettingsEntry.visibleSections(
            edition: AppEdition.current,
            foldersSupport: listController.v4Support,
            hasFavorites: environment.favoritesDestination != nil,
            hasNetworkDiagnostics: environment.networkDiagnostics != nil,
            hasAutoTranslation: showsAutoTranslation,
            hasSubscription: environment.v4Settings?.redeemCodeAPI != nil && settingsController.isSubscriptionEntryEnabled
        )
    }

    private var autoTranslationPublisher: AnyPublisher<Bool, Never> {
        guard let entitlements = environment.v4Settings?.entitlements else { return Just(false).eraseToAnyPublisher() }
        return entitlements.$entitlements.map(\.showsAutoTranslationSettings).removeDuplicates().eraseToAnyPublisher()
    }

    private var subscriptionSummaryPublisher: AnyPublisher<String?, Never> {
        guard let entitlements = environment.v4Settings?.entitlements else { return Just(nil).eraseToAnyPublisher() }
        return entitlements.$entitlements
            .map { entitlements -> String? in
                let active = entitlements.plans.filter { $0.expiresAt.map { $0 > Date() } ?? true }
                switch active.count {
                case 0: return nil
                case 1: return MySubscriptionText.planName(active[0])
                default: return "\(active.count)"
                }
            }
            .removeDuplicates()
            .eraseToAnyPublisher()
    }

    /// 019 依赖的访问令牌：App 层没注入时回落到当前会话。
    private var gapsToken: @MainActor () -> String? {
        let dependencies = environment.v4Settings
        let auth = environment.authController
        return { dependencies?.token() ?? auth.session?.token }
    }

    private var values: [V4SettingsEntry: String] {
        var values: [V4SettingsEntry: String] = [
            .appearance: RedCodeL10n.string(appearance.themeMode.titleKey),
            .language: languageStore.followsSystem
                ? RedCodeL10n.string("language_follow_system")
                : languageStore.effectiveLanguage.nativeName,
            .folders: "\(folderManager.folders.count)",
            .about: environment.currentAppVersion,
            .autoTranslate: RedCodeL10n.string(
                userSettings.settings?.translateReceiveAuto ?? true ? "v4_auto_translate_room_on" : "v4_auto_translate_room_off"
            ),
        ]
        values[.subscription] = subscriptionSummary
        return values
    }

    var body: some View {
        V4TabRootPage(style: .grouped) {
            V4TopBar(RedCodeL10n.string("settings"), style: .grouped, leading: { EmptyView() }, trailing: { EmptyView() })
        } content: {
            ScrollView {
                V4SettingsRootContent(
                    sections: sections,
                    values: values,
                    onSelect: { route = $0 },
                    onLogout: { confirmLogout = true },
                    isLoggingOut: isLoggingOut
                )
            }
        }
        .redcodeNavigationDestination(item: $route) { entry in destination(entry) }
        .mineConfirm(
            RedCodeL10n.string("logout_title"),
            isPresented: $confirmLogout,
            message: RedCodeL10n.string("logout_description"),
            confirmLabel: RedCodeL10n.string("log_out"),
            danger: true
        ) {
            guard !isLoggingOut else { return }
            isLoggingOut = true
            Task {
                await environment.onLogout()
                isLoggingOut = false
            }
        }
        .task {
            await settingsController.refreshGeneralSettingsIfStale()
            await userSettings.load()
            if listController.v4Support == .unknown { await folderManager.refresh() }
        }
        .onReceive(autoTranslationPublisher) { showsAutoTranslation = $0 }
        .onReceive(subscriptionSummaryPublisher) { subscriptionSummary = $0 }
        .accessibilityIdentifier("settings-screen")
    }

    @ViewBuilder
    private func destination(_ entry: V4SettingsEntry) -> some View {
        switch entry {
        case .favorites:
            if let favorites = environment.favoritesDestination { favorites() }
        case .devices:
            V4LoginDevicesPage(controller: environment.makeLoginDevicesController(), makeHistoryController: environment.makeLoginHistoryController)
        case .subscription:
            V4SubscriptionPage(controller: MySubscriptionController(
                api: environment.v4Settings?.redeemCodeAPI,
                entitlements: environment.v4Settings?.entitlements,
                token: gapsToken,
                onZhCustomerActivated: { [languageStore] in languageStore.activateSimplifiedChineseForZhCustomer() }
            ))
        case .notifications:
            V4NotificationSettingsPage(environment: environment, userSettings: userSettings)
        case .privacy:
            V4PrivacySettingsPage(
                environment: environment,
                settingsController: settingsController,
                userSettings: userSettings,
                messagingGapsAPI: environment.v4Settings?.messagingGapsAPI,
                friends: environment.v4Settings?.friends,
                token: gapsToken
            )
        case .data:
            V4DataStorageSettingsPage(environment: environment, makeStorageController: environment.v4Settings?.makeStorageController)
        case .appearance:
            V4AppearanceSettingsPage(environment: environment, userSettings: userSettings)
        case .folders:
            V4FolderSettingsPage(manager: folderManager, listController: listController)
        case .language:
            V4LanguageSettingsPage(store: languageStore)
        case .autoTranslate:
            V4AutoTranslateSettingsPage(userSettings: userSettings, api: environment.v4Settings?.messagingGapsAPI, token: gapsToken)
        case .stickers:
            MyStickersView(
                flow: StickerFlow(stickers: environment.makeEmojiStickerController()) {
                    environment.authController.session?.token
                }
            )
        case .accountSecurity:
            V4AccountSecurityPage(environment: environment, settingsController: settingsController)
        case .feedback:
            if let feedbackAPI = environment.v4Settings?.feedbackAPI {
                // 019 FR-032：分类、截图、诊断日志与设备信息。
                V4GapsFeedbackPage(
                    api: feedbackAPI,
                    token: gapsToken,
                    diagnosticLog: environment.v4Settings?.diagnosticLog,
                    diagnostics: environment.networkDiagnostics
                )
            } else {
                V4FeedbackPage(controller: settingsController, diagnostics: environment.networkDiagnostics)
            }
        case .networkDiagnostics:
            if let diagnostics = environment.networkDiagnostics {
                NetworkDiagnosticsView(context: diagnostics, backLabel: RedCodeL10n.string("back_to_settings"))
            }
        case .about:
            V4AboutPage(controller: settingsController, currentVersion: environment.currentAppVersion, diagnostics: environment.networkDiagnostics)
        }
    }
}

// MARK: - 提示

/// 把设置控制器的一次性提示转成 v4 轻提示。
private struct V4UserSettingsToast: ViewModifier {
    @ObservedObject var userSettings: V4UserSettingsController
    @Binding var toast: String?

    func body(content: Content) -> some View {
        content
            .onChange(of: userSettings.message) { message in
                guard let message else { return }
                toast = message
                userSettings.clearMessage()
            }
    }
}

// MARK: - 隐私与安全

struct V4PrivacySettingsPage: View {
    enum Destination: String, Identifiable, Hashable {
        case blocked, devices, password, accountSecurity
        /// 019 FR-034 例外名单。
        case phoneExceptions, discoveryExceptions, groupExceptions
        var id: String { rawValue }

        init(rule: PrivacyExceptionRule) {
            switch rule {
            case .phoneVisibility: self = .phoneExceptions
            case .phoneDiscovery: self = .discoveryExceptions
            case .groupInvite: self = .groupExceptions
            }
        }
    }

    let environment: MineEnvironment
    @ObservedObject var settingsController: SettingsController
    @ObservedObject var userSettings: V4UserSettingsController
    @ObservedObject private var preferences: MinePreferencesController
    @StateObject private var exceptions: PrivacyExceptionsController
    private let hasExceptionsAPI: Bool
    private let friends: (@MainActor () -> [FriendInfo])?
    @State private var picker: V4PrivacyContent.Picker?
    @State private var destination: Destination?
    @State private var toast: String?

    init(
        environment: MineEnvironment,
        settingsController: SettingsController,
        userSettings: V4UserSettingsController,
        messagingGapsAPI: (any MessagingGapsAPIService)? = nil,
        friends: (@MainActor () -> [FriendInfo])? = nil,
        token: @escaping @MainActor () -> String? = { nil }
    ) {
        self.environment = environment
        self.settingsController = settingsController
        self.userSettings = userSettings
        _preferences = ObservedObject(wrappedValue: environment.preferences)
        _exceptions = StateObject(wrappedValue: PrivacyExceptionsController(api: messagingGapsAPI, token: token))
        hasExceptionsAPI = messagingGapsAPI != nil
        self.friends = friends
    }

    /// 例外名单入口：有接口且服务端支持时显示（随服务端设置一起出现）。
    private var exceptionCounts: [PrivacyExceptionRule: Int]? {
        guard hasExceptionsAPI, exceptions.isSupported else { return nil }
        return Dictionary(uniqueKeysWithValues: PrivacyExceptionRule.allCases.map { rule in
            let list = exceptions.list(rule)
            return (rule, list.alwaysAllow.count + list.neverAllow.count)
        })
    }

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("v4_settings_privacy")) {
            V4PrivacyContent(
                settings: userSettings.showsServerSettings ? userSettings.settings : nil,
                isLoading: userSettings.isLoading && userSettings.settings == nil && userSettings.support != .unsupported,
                typingStatus: preferences.privacy.typingStatus,
                exceptionCounts: exceptionCounts,
                actions: V4PrivacyContent.Actions(
                    pick: { picker = $0 },
                    setDiscoverable: { value in Task { await userSettings.update(UserSettingsPatch(discoverableByPhone: value)) } },
                    setReadReceipts: { value in Task { await userSettings.update(UserSettingsPatch(readReceiptsEnabled: value)) } },
                    setTyping: { value in preferences.updatePrivacy { $0.typingStatus = value } },
                    open: { destination = Destination(rawValue: $0.rawValue) },
                    openExceptions: { destination = Destination(rule: $0) }
                )
            )
        }
        .v4ActionSheet(
            isPresented: Binding(get: { picker != nil }, set: { if !$0 { picker = nil } }),
            title: picker.map(pickerTitle),
            actions: picker.map(pickerActions) ?? []
        )
        .redcodeNavigationDestination(item: $destination) { destination in
            switch destination {
            case .blocked: V4AccountDestinationView(destination: .blocked, environment: environment, settingsController: settingsController)
            case .devices: V4AccountDestinationView(destination: .devices, environment: environment, settingsController: settingsController)
            case .password: V4AccountDestinationView(destination: .password, environment: environment, settingsController: settingsController)
            case .accountSecurity: V4AccountSecurityPage(environment: environment, settingsController: settingsController)
            case .phoneExceptions: V4PrivacyExceptionsPage(controller: exceptions, rule: .phoneVisibility, friends: friends)
            case .discoveryExceptions: V4PrivacyExceptionsPage(controller: exceptions, rule: .phoneDiscovery, friends: friends)
            case .groupExceptions: V4PrivacyExceptionsPage(controller: exceptions, rule: .groupInvite, friends: friends)
            }
        }
        .modifier(V4UserSettingsToast(userSettings: userSettings, toast: $toast))
        .v4Toast($toast)
        .task {
            await userSettings.load()
            if hasExceptionsAPI { await exceptions.load() }
        }
        .accessibilityIdentifier("privacy-screen")
    }

    private func pickerTitle(_ picker: V4PrivacyContent.Picker) -> String {
        switch picker {
        case .phone: RedCodeL10n.string("v4_privacy_phone_title")
        case .lastSeen: RedCodeL10n.string("v4_privacy_last_seen_title")
        case .friendRequests: RedCodeL10n.string("v4_privacy_friend_requests_title")
        case .groupInvite: RedCodeL10n.string("v4_privacy_group_invite")
        }
    }

    private func pickerActions(_ picker: V4PrivacyContent.Picker) -> [V4SheetAction] {
        guard let settings = userSettings.settings else { return [] }
        switch picker {
        case .phone:
            return UserSettings.Visibility.allCases.map { option in
                V4SheetAction(option.title, icon: option == settings.phoneVisibility ? "check" : nil) {
                    Task { await userSettings.update(UserSettingsPatch(phoneVisibility: option)) }
                }
            }
        case .lastSeen:
            return UserSettings.Visibility.allCases.map { option in
                V4SheetAction(option.title, icon: option == settings.lastSeenVisibility ? "check" : nil) {
                    Task { await userSettings.update(UserSettingsPatch(lastSeenVisibility: option)) }
                }
            }
        case .friendRequests:
            return UserSettings.FriendRequestPolicy.allCases.map { option in
                V4SheetAction(option.title, icon: option == settings.friendRequestPolicy ? "check" : nil) {
                    Task { await userSettings.update(UserSettingsPatch(friendRequestPolicy: option)) }
                }
            }
        case .groupInvite:
            return UserSettings.GroupInvitePolicy.allCases.map { option in
                V4SheetAction(option.title, icon: option == settings.groupInvitePolicy ? "check" : nil) {
                    var patch = UserSettingsPatch()
                    patch.groupInvitePolicy = option
                    Task { await userSettings.update(patch) }
                }
            }
        }
    }
}

// MARK: - 通知与声音

struct V4NotificationSettingsPage: View {
    let environment: MineEnvironment
    @ObservedObject var userSettings: V4UserSettingsController
    @ObservedObject private var preferences: MinePreferencesController
    @StateObject private var permission: NotificationSettingsController
    @State private var confirmReset = false
    @State private var toast: String?
    @Environment(\.scenePhase) private var scenePhase

    init(environment: MineEnvironment, userSettings: V4UserSettingsController) {
        self.environment = environment
        self.userSettings = userSettings
        _preferences = ObservedObject(wrappedValue: environment.preferences)
        _permission = StateObject(wrappedValue: NotificationSettingsController(
            access: environment.notificationAccess,
            preferences: environment.preferences
        ))
    }

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("v4_settings_notifications")) {
            V4NotificationsContent(
                settings: userSettings.showsServerSettings ? userSettings.settings : nil,
                isLoading: userSettings.isLoading && userSettings.settings == nil && userSettings.support != .unsupported,
                local: preferences.notifications,
                systemAllowed: permission.status.isAllowed,
                systemActionTitle: Self.permissionActionTitle(permission.status),
                isResetting: userSettings.isResetting,
                actions: V4NotificationsContent.Actions(
                    setPrivate: { value in Task { await userSettings.update(UserSettingsPatch(notifyPrivate: value)) } },
                    setGroup: { value in Task { await userSettings.update(UserSettingsPatch(notifyGroup: value)) } },
                    setPreview: { value in Task { await userSettings.update(UserSettingsPatch(notifyShowPreview: value)) } },
                    setMentions: { value in preferences.updateNotifications { $0.mentions = value } },
                    setEnabled: { _ in Task { await permission.toggleNotifications() } },
                    setSummaries: { value in preferences.updateNotifications { $0.summaries = value } },
                    setFileAlerts: { value in preferences.updateNotifications { $0.fileAlerts = value } },
                    systemPermission: { Task { await permission.requestOrOpenSettings() } },
                    reset: { confirmReset = true }
                )
            )
        }
        .mineConfirm(
            RedCodeL10n.string("v4_notifications_reset_title"),
            isPresented: $confirmReset,
            message: RedCodeL10n.string("v4_notifications_reset_footer"),
            confirmLabel: RedCodeL10n.string("v4_notifications_reset_confirm"),
            danger: true
        ) {
            Task { await userSettings.resetNotifications() }
        }
        .modifier(V4UserSettingsToast(userSettings: userSettings, toast: $toast))
        .v4Toast($toast)
        .task {
            await permission.refreshStatus()
            await userSettings.load()
        }
        .onChange(of: scenePhase) { phase in
            if phase == .active { Task { await permission.refreshStatus() } }
        }
        .accessibilityIdentifier("notifications-screen")
    }

    static func permissionActionTitle(_ status: NotificationAuthorizationStatus) -> String {
        switch status {
        case .authorized: RedCodeL10n.string("enabled")
        case .denied: RedCodeL10n.string("notification_go_to_settings")
        case .notDetermined: RedCodeL10n.string("enable_system_notifications")
        }
    }
}

// MARK: - 外观

struct V4AppearanceSettingsPage: View {
    let environment: MineEnvironment
    @ObservedObject var userSettings: V4UserSettingsController
    @EnvironmentObject private var appearance: V4AppearanceStore
    @ObservedObject private var chatPreferences = V4ChatPreferences.shared
    @StateObject private var chatSettings: ChatSettingsController
    @State private var toast: String?

    init(environment: MineEnvironment, userSettings: V4UserSettingsController) {
        self.environment = environment
        self.userSettings = userSettings
        _chatSettings = StateObject(wrappedValue: environment.makeChatSettingsController())
    }

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("v4_settings_appearance")) {
            V4AppearanceContent(
                themeMode: appearance.themeMode,
                accentID: appearance.accentID,
                fontScale: appearance.fontScale,
                wallpaper: V4ChatWallpaperOption.from(chatSettings.background),
                bigEmojiAnimation: chatPreferences.bigEmojiAnimation,
                linkPreviewDisplay: chatPreferences.linkPreviewDisplay,
                sendLinkPreview: userSettings.showsServerSettings ? userSettings.settings?.linkPreviewEnabled : nil,
                actions: V4AppearanceContent.Actions(
                    selectTheme: { appearance.selectThemeMode($0) },
                    selectAccent: { appearance.selectAccent($0) },
                    selectFontScale: { scale in
                        if scale != appearance.fontScale { appearance.selectFontScale(scale) }
                    },
                    selectWallpaper: { option in Task { await chatSettings.saveBackground(option.preference) } },
                    setBigEmoji: { chatPreferences.setBigEmojiAnimation($0) },
                    setLinkPreviewDisplay: { chatPreferences.setLinkPreviewDisplay($0) },
                    setSendLinkPreview: { value in Task { await userSettings.update(UserSettingsPatch(linkPreviewEnabled: value)) } }
                )
            )
        }
        .modifier(V4UserSettingsToast(userSettings: userSettings, toast: $toast))
        .v4Toast($toast)
        .task {
            await chatSettings.load()
            await userSettings.load()
        }
        .accessibilityIdentifier("appearance-screen")
    }
}

// MARK: - 数据与存储

/// 019 FR-031：注入了存储统计（`makeStorageController`）时显示分类占用 / 分类清理与自动下载矩阵，否则沿用旧版。
@MainActor
final class V4StorageControllerHolder: ObservableObject {
    let controller: StorageUsageController?
    init(controller: StorageUsageController?) { self.controller = controller }
}

struct V4DataStorageSettingsPage: View {
    let environment: MineEnvironment
    @StateObject private var chatSettings: ChatSettingsController
    @StateObject private var storageHolder: V4StorageControllerHolder
    @State private var confirmClearHistory = false
    @State private var showsDiagnostics = false
    @State private var confirmClearCategory: StorageCategory?
    @State private var autoDownloadRoute: V4AutoDownloadRoute?
    @State private var pickingSizeLimit = false
    @State private var toast: String?

    init(environment: MineEnvironment, makeStorageController: (@MainActor () -> StorageUsageController)? = nil) {
        self.environment = environment
        _chatSettings = StateObject(wrappedValue: environment.makeChatSettingsController())
        _storageHolder = StateObject(wrappedValue: V4StorageControllerHolder(controller: makeStorageController?()))
    }

    var body: some View {
        V4OptionalObserver(object: storageHolder.controller) { storage in
            page(storage)
        }
    }

    private func categoryTitle(_ category: StorageCategory?) -> String {
        category.map { RedCodeL10n.string($0.titleKey) } ?? ""
    }

    private func page(_ storage: StorageUsageController?) -> some View {
        V4SettingsSubpage(RedCodeL10n.string("v4_settings_data")) {
            V4DataStorageContent(
                cacheText: formatCacheBytes(chatSettings.cacheSizeBytes),
                isClearing: chatSettings.isWorking,
                autoDownload: chatSettings.autoDownloadMedia,
                message: chatSettings.errorMessage ?? chatSettings.cacheMessage,
                storage: storage.map {
                    V4DataStorageContent.Storage(usage: $0.usage, isComputing: $0.isComputing, clearing: $0.clearingCategory, policy: $0.policy)
                },
                actions: V4DataStorageContent.Actions(
                    clearCache: {
                        Task {
                            await chatSettings.clearAllCaches()
                            await storage?.refresh()
                        }
                    },
                    setAutoDownload: { chatSettings.setAutoDownloadMedia($0) },
                    clearHistory: { confirmClearHistory = true },
                    networkDiagnostics: environment.networkDiagnostics == nil ? nil : { showsDiagnostics = true },
                    clearCategory: { confirmClearCategory = $0 },
                    autoDownload: V4AutoDownloadSections.Actions(
                        open: { network, chat in autoDownloadRoute = V4AutoDownloadRoute(network: network, chat: chat) },
                        pickSizeLimit: { pickingSizeLimit = true },
                        reset: { storage?.resetAutoDownload() }
                    )
                )
            )
        }
        .mineConfirm(
            RedCodeL10n.format("v4_storage_clear_confirm_title", categoryTitle(confirmClearCategory)),
            isPresented: Binding(get: { confirmClearCategory != nil }, set: { if !$0 { confirmClearCategory = nil } }),
            message: RedCodeL10n.string("v4_storage_clear_confirm_message"),
            confirmLabel: RedCodeL10n.format("v4_storage_clear_category", categoryTitle(confirmClearCategory)),
            danger: true
        ) {
            guard let category = confirmClearCategory, let storage else { return }
            Task {
                await storage.clear(category)
                await chatSettings.load()
            }
        }
        .v4ActionSheet(
            isPresented: $pickingSizeLimit,
            title: RedCodeL10n.string("v4_auto_download_size_limit"),
            actions: AutoDownloadPolicy.sizeLimitOptions.map { option in
                V4SheetAction(AutoDownloadPolicy.sizeLimitTitle(option), icon: option == storage?.policy.maxFileBytes ? "check" : nil) {
                    storage?.setMaxFileBytes(option)
                }
            }
        )
        .redcodeNavigationDestination(item: $autoDownloadRoute) { route in
            if let storage { V4AutoDownloadDetailPage(storage: storage, route: route) }
        }
        .onChange(of: storage?.message) { message in
            guard let message else { return }
            toast = message
            storage?.clearMessage()
        }
        .v4Toast($toast)
        .task { await storage?.refresh() }
        .mineConfirm(
            RedCodeL10n.string("clear_local_chat_history"),
            isPresented: $confirmClearHistory,
            message: RedCodeL10n.string("clear_local_chat_history_warning"),
            confirmLabel: RedCodeL10n.string("delete"),
            danger: true
        ) {
            Task { await chatSettings.clearChatHistory() }
        }
        .redcodeNavigationDestination(isPresented: $showsDiagnostics) {
            if let diagnostics = environment.networkDiagnostics {
                NetworkDiagnosticsView(context: diagnostics, backLabel: RedCodeL10n.string("back_to_settings"))
            }
        }
        .task { await chatSettings.load() }
        .accessibilityIdentifier("data-screen")
    }
}

// MARK: - 语言

struct V4LanguageSettingsPage: View {
    @ObservedObject var store: AppLanguageStore

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("language")) {
            V4LanguageContent(languages: AppFeatureFlags.selectableLanguages(), selected: store.selection) { store.select($0) }
        }
        .accessibilityIdentifier("language-screen")
    }
}

// MARK: - 聊天分组

/// 编辑哪一个分组：新建，或已有分组的 id。
struct V4FolderEditRoute: Identifiable, Hashable {
    let folderID: String?
    var id: String { folderID ?? "new" }
}

struct V4FolderSettingsPage: View {
    @ObservedObject var manager: V4ChatFolderManager
    @ObservedObject var listController: ChatListController
    @State private var editing: V4FolderEditRoute?
    @State private var isReordering = false
    @State private var toast: String?

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("v4_settings_folders"), trailing: {
            if manager.folders.count > 1 {
                V4BarButton(.text(RedCodeL10n.string(isReordering ? "v4_folders_sort_done" : "v4_folders_sort"))) {
                    isReordering.toggle()
                }
                .accessibilityIdentifier("folders-sort")
            }
        }) {
            V4FoldersContent(
                folders: manager.folders,
                maxFolders: manager.maxFolders,
                isReordering: isReordering,
                actions: V4FoldersContent.Actions(
                    open: { editing = V4FolderEditRoute(folderID: $0.id) },
                    create: {
                        if manager.canCreate {
                            editing = V4FolderEditRoute(folderID: nil)
                        } else {
                            toast = V4ChatFolderRules.Issue.limitReached(manager.maxFolders).message
                        }
                    },
                    move: { source, destination in
                        Task {
                            if let failure = await manager.move(from: source, to: destination) { toast = failure.message }
                        }
                    }
                )
            )
        }
        .redcodeNavigationDestination(item: $editing) { route in
            V4FolderEditorPage(manager: manager, listController: listController, folder: route.folderID.flatMap { id in
                manager.folders.first { $0.id == id }
            })
        }
        .v4Toast($toast)
        .task { await manager.refresh() }
        .accessibilityIdentifier("folders-screen")
    }
}

struct V4FolderEditorPage: View {
    enum Picking: String, Identifiable {
        case included, excluded
        var id: String { rawValue }
    }

    @ObservedObject var manager: V4ChatFolderManager
    @ObservedObject var listController: ChatListController
    let folder: ChatFolder?
    @State private var name: String
    @State private var emoji: String
    @State private var draft: ChatFolderDraft
    @State private var error: String?
    @State private var picking: Picking?
    @State private var confirmDelete = false
    @State private var toast: String?
    @Environment(\.dismiss) private var dismiss

    init(manager: V4ChatFolderManager, listController: ChatListController, folder: ChatFolder?) {
        self.manager = manager
        self.listController = listController
        self.folder = folder
        let initial = folder.map(ChatFolderDraft.init(folder:))
            ?? ChatFolderDraft(name: "", excludeFlags: [.archived])
        _draft = State(initialValue: initial)
        _name = State(initialValue: initial.name)
        _emoji = State(initialValue: initial.emoji ?? "")
    }

    private var currentDraft: ChatFolderDraft {
        var next = draft
        next.name = name
        next.emoji = emoji.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? nil : emoji
        return next
    }

    private var chatItems: [String: V4FolderEditorContent.ChatItem] {
        Dictionary(listController.chats.map { ($0.roomID, Self.item(for: $0)) }, uniquingKeysWith: { first, _ in first })
    }

    static func item(for chat: ChatSummary) -> V4FolderEditorContent.ChatItem {
        V4FolderEditorContent.ChatItem(id: chat.roomID, title: chat.displayName, isGroup: chat.roomType == .group)
    }

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string(folder == nil ? "v4_folder_new_title" : "v4_folder_edit_title"), trailing: {
            V4BarButton(.text(RedCodeL10n.string("save"))) { save() }
                .disabled(manager.isSaving)
                .accessibilityIdentifier("folder-save")
        }) {
            V4FolderEditorContent(
                name: $name,
                emoji: $emoji,
                draft: currentDraft,
                chats: chatItems,
                error: error,
                actions: V4FolderEditorContent.Actions(
                    toggleType: { draft.includeTypes.formSymmetricDifference($0) },
                    toggleExclude: { draft.excludeFlags.formSymmetricDifference($0) },
                    pickIncluded: { picking = .included },
                    pickExcluded: { picking = .excluded },
                    removeIncluded: { id in draft.includeRoomIDs.removeAll { $0 == id } },
                    removeExcluded: { id in draft.excludeRoomIDs.removeAll { $0 == id } },
                    delete: folder == nil ? nil : { confirmDelete = true }
                )
            )
        }
        .onChange(of: name) { _ in error = nil }
        .redcodeNavigationDestination(item: $picking) { picking in
            V4FolderChatPickerPage(
                title: RedCodeL10n.string(picking == .included ? "v4_folder_included_chats" : "v4_folder_excluded_chats"),
                chats: listController.chats.map(Self.item(for:)),
                selection: picking == .included ? $draft.includeRoomIDs : $draft.excludeRoomIDs
            )
        }
        .mineConfirm(
            RedCodeL10n.string("v4_folder_delete_title"),
            isPresented: $confirmDelete,
            message: RedCodeL10n.string("v4_folder_delete_message"),
            confirmLabel: RedCodeL10n.string("delete"),
            danger: true
        ) {
            guard let folder else { return }
            Task {
                if let failure = await manager.delete(id: folder.id) {
                    toast = failure.message
                } else {
                    dismiss()
                }
            }
        }
        .v4Toast($toast)
        .accessibilityIdentifier("folder-editor-screen")
    }

    private func save() {
        let draft = currentDraft
        if let issue = V4ChatFolderRules.validate(draft) {
            error = issue.message
            return
        }
        Task {
            let failure: V4ChatFolderManager.Failure?
            if let folder {
                failure = await manager.update(id: folder.id, draft: draft)
            } else {
                failure = await manager.create(draft)
            }
            switch failure {
            case nil:
                dismiss()
            case .invalid(let issue) where issue == .nameEmpty || issue == .nameTooLong:
                error = issue.message
            case let failure?:
                toast = failure.message
            }
        }
    }
}

struct V4FolderChatPickerPage: View {
    let title: String
    let chats: [V4FolderEditorContent.ChatItem]
    @Binding var selection: [String]

    var body: some View {
        V4SettingsSubpage(title) {
            V4FolderChatPickerContent(chats: chats, selected: Set(selection)) { id in
                if let index = selection.firstIndex(of: id) {
                    selection.remove(at: index)
                } else if selection.count < V4ChatFolderRules.roomsMaxCount {
                    selection.append(id)
                }
            }
        }
        .accessibilityIdentifier("folder-picker-screen")
    }
}

// MARK: - 我的：复制

enum V4MineClipboard {
    static func copy(_ text: String) {
        #if canImport(UIKit)
        UIPasteboard.general.string = text
        #endif
    }
}
