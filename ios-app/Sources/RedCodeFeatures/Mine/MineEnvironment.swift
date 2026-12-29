import SwiftUI
import RedCodeNetworking

/// “我的”Tab 所需的全部依赖，由 App 层一次性装配（避免 `AppRootView` 持有十几个工厂闭包）。
@MainActor
public struct MineEnvironment {
    public let authController: AuthController
    public let languageStore: AppLanguageStore
    public let preferences: MinePreferencesController
    public let notificationAccess: any NotificationPermissionAccessing
    public let media: MineMediaContext
    public let makeSettingsController: () -> SettingsController
    public let makeProfileController: () -> ProfileController
    public let makeLoginDevicesController: () -> LoginDevicesController
    public let makeLoginHistoryController: () -> LoginHistoryController
    public let makeBlockedUsersController: () -> BlockedUsersController
    public let makeDeactivateController: () -> DeactivateAccountController
    public let makeChatSettingsController: () -> ChatSettingsController
    public let makeEmojiStickerController: () -> EmojiStickerController
    public let makeE2eeDeviceManagementController: () -> E2eeDeviceManagementController
    public let onLogout: () async -> Void
    /// 其它批次提供的入口：为 nil 时对应入口隐藏（收藏夹属于聊天批次，我的二维码属于发现批次）。
    public var favoritesDestination: (() -> AnyView)?
    public var myQRDestination: (() -> AnyView)?
    /// 网络诊断页依赖；为 nil 时设置里不显示“网络诊断”入口。
    public var networkDiagnostics: NetworkDiagnosticsContext?
    /// v4 设置（011 T030）：用户级服务端设置与会话分组管理；为 nil 时设置 Tab 沿用 v3 页面。
    public var v4Settings: V4SettingsDependencies?

    public init(
        authController: AuthController,
        languageStore: AppLanguageStore,
        preferences: MinePreferencesController,
        notificationAccess: any NotificationPermissionAccessing,
        media: MineMediaContext,
        makeSettingsController: @escaping () -> SettingsController,
        makeProfileController: @escaping () -> ProfileController,
        makeLoginDevicesController: @escaping () -> LoginDevicesController,
        makeLoginHistoryController: @escaping () -> LoginHistoryController,
        makeBlockedUsersController: @escaping () -> BlockedUsersController,
        makeDeactivateController: @escaping () -> DeactivateAccountController,
        makeChatSettingsController: @escaping () -> ChatSettingsController,
        makeEmojiStickerController: @escaping () -> EmojiStickerController,
        makeE2eeDeviceManagementController: @escaping () -> E2eeDeviceManagementController,
        onLogout: @escaping () async -> Void,
        favoritesDestination: (() -> AnyView)? = nil,
        myQRDestination: (() -> AnyView)? = nil,
        networkDiagnostics: NetworkDiagnosticsContext? = nil
    ) {
        self.authController = authController
        self.languageStore = languageStore
        self.preferences = preferences
        self.notificationAccess = notificationAccess
        self.media = media
        self.makeSettingsController = makeSettingsController
        self.makeProfileController = makeProfileController
        self.makeLoginDevicesController = makeLoginDevicesController
        self.makeLoginHistoryController = makeLoginHistoryController
        self.makeBlockedUsersController = makeBlockedUsersController
        self.makeDeactivateController = makeDeactivateController
        self.makeChatSettingsController = makeChatSettingsController
        self.makeEmojiStickerController = makeEmojiStickerController
        self.makeE2eeDeviceManagementController = makeE2eeDeviceManagementController
        self.onLogout = onLogout
        self.favoritesDestination = favoritesDestination
        self.myQRDestination = myQRDestination
        self.networkDiagnostics = networkDiagnostics
    }

    var currentAppVersion: String {
        Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.1.0"
    }
}
