import Foundation
import Combine

#if canImport(UserNotifications)
import UserNotifications
#endif
#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

// 通知权限：设置页的“系统通知权限”行 + 登录后首次进入主界面的主动请求/引导。
// 对照 Android `NotificationPromptPolicy.kt` / `NotificationPermissionPrompt.kt` / `NotificationPermissionAccess.kt`。

public enum NotificationAuthorizationStatus: Equatable, Sendable {
    /// 还没向系统请求过（可直接弹系统对话框）。
    case notDetermined
    /// 用户拒绝（只能引导去系统设置）。
    case denied
    case authorized

    public var isAllowed: Bool { self == .authorized }
}

@MainActor
public protocol NotificationPermissionAccessing: AnyObject {
    func currentStatus() async -> NotificationAuthorizationStatus
    /// 触发系统授权对话框；返回是否已授权。
    func requestAuthorization() async -> Bool
    func openSystemSettings()
}

public final class SystemNotificationPermissionAccess: NotificationPermissionAccessing {
    public init() {}

    public func currentStatus() async -> NotificationAuthorizationStatus {
        #if canImport(UserNotifications)
        let settings = await UNUserNotificationCenter.current().notificationSettings()
        switch settings.authorizationStatus {
        case .notDetermined:
            return .notDetermined
        case .denied:
            return .denied
        default:
            return .authorized
        }
        #else
        return .denied
        #endif
    }

    public func requestAuthorization() async -> Bool {
        #if canImport(UserNotifications)
        return (try? await UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .badge, .sound])) ?? false
        #else
        return false
        #endif
    }

    public func openSystemSettings() {
        #if canImport(UIKit)
        if let url = URL(string: UIApplication.openSettingsURLString) {
            UIApplication.shared.open(url)
        }
        #elseif canImport(AppKit)
        // macOS：先打开“通知”面板并定位到本 App，失败再回退到系统设置首页。
        for url in Self.macSystemSettingsURLs(bundleIdentifier: Bundle.main.bundleIdentifier) {
            if NSWorkspace.shared.open(url) { return }
        }
        if let app = NSWorkspace.shared.urlForApplication(withBundleIdentifier: "com.apple.systempreferences") {
            NSWorkspace.shared.openApplication(at: app, configuration: NSWorkspace.OpenConfiguration())
        }
        #endif
    }

    /// macOS 打开系统设置的候选 URL（按顺序尝试）：带 bundle id 的通知面板 → 通知面板 → 系统设置首页。
    nonisolated public static func macSystemSettingsURLs(bundleIdentifier: String?) -> [URL] {
        let pane = "x-apple.systempreferences:com.apple.Notifications-Settings.extension"
        var candidates: [String] = []
        if let id = bundleIdentifier?.trimmingCharacters(in: .whitespacesAndNewlines), !id.isEmpty,
           let encoded = id.addingPercentEncoding(withAllowedCharacters: .urlQueryAllowed) {
            candidates.append("\(pane)?id=\(encoded)")
        }
        candidates.append(pane)
        candidates.append("x-apple.systempreferences:")
        return candidates.compactMap(URL.init(string:))
    }
}

// MARK: - 提示策略（纯函数）

public enum NotificationPromptDecision: Equatable, Sendable {
    /// 不打扰：已授权、App 内已关闭通知、或仍在冷却期。
    case none
    /// 首次进入主界面：直接拉起系统授权对话框。
    case requestSystemPermission
    /// 已被拒绝：显示引导，去系统设置开启。
    case showSettingsGuide
}

public struct NotificationPromptRecord: Equatable, Sendable {
    public var lastPromptAt: Date?
    public var lastPromptVersion: Int

    public init(lastPromptAt: Date? = nil, lastPromptVersion: Int = 0) {
        self.lastPromptAt = lastPromptAt
        self.lastPromptVersion = lastPromptVersion
    }
}

public enum NotificationPromptPolicy {
    /// 7 天冷却：用户忽略后，同一版本内最多每 7 天提示一次。
    public static let cooldown: TimeInterval = 7 * 24 * 60 * 60

    /// - 已授权、或用户在 App 内关闭了消息通知：不提示。
    /// - 从未提示过：未请求过 -> 直接请求；已被拒绝 -> 引导去系统设置。
    /// - 之后：只有“版本变了”或“距上次提示满 7 天”才再提示（引导，不会再弹系统对话框）。
    ///   系统时钟回拨（now < last）视为仍在冷却，避免被改时间后反复弹。
    public static func decide(
        status: NotificationAuthorizationStatus,
        appNotificationsEnabled: Bool,
        record: NotificationPromptRecord,
        now: Date,
        version: Int,
        cooldown: TimeInterval = NotificationPromptPolicy.cooldown
    ) -> NotificationPromptDecision {
        if status.isAllowed || !appNotificationsEnabled { return .none }
        guard let last = record.lastPromptAt else {
            return status == .notDetermined ? .requestSystemPermission : .showSettingsGuide
        }
        let newVersion = version > record.lastPromptVersion
        let cooledDown = now.timeIntervalSince(last) >= cooldown
        guard newVersion || cooledDown else { return .none }
        // 系统对话框只会弹一次；之后不管是否曾请求过，都走设置引导。
        return status == .notDetermined ? .requestSystemPermission : .showSettingsGuide
    }
}

public protocol NotificationPromptStore: AnyObject, Sendable {
    func read() -> NotificationPromptRecord
    func write(_ record: NotificationPromptRecord)
}

public final class UserDefaultsNotificationPromptStore: NotificationPromptStore, @unchecked Sendable {
    private let defaults: UserDefaults
    private let atKey = "redcode.mine.notification_prompt.last_at"
    private let versionKey = "redcode.mine.notification_prompt.last_version"

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
    }

    public func read() -> NotificationPromptRecord {
        let interval = defaults.double(forKey: atKey)
        return NotificationPromptRecord(
            lastPromptAt: interval > 0 ? Date(timeIntervalSince1970: interval) : nil,
            lastPromptVersion: defaults.integer(forKey: versionKey)
        )
    }

    public func write(_ record: NotificationPromptRecord) {
        defaults.set(record.lastPromptAt?.timeIntervalSince1970 ?? 0, forKey: atKey)
        defaults.set(record.lastPromptVersion, forKey: versionKey)
    }
}

/// 登录后首次进入主界面的通知权限提示；每个控制器实例最多判定一次。
@MainActor
public final class NotificationPromptController: ObservableObject {
    @Published public private(set) var guideVisible = false

    private let access: any NotificationPermissionAccessing
    private let preferences: any MinePreferencesStore
    private let store: any NotificationPromptStore
    private let version: Int
    private let clock: @Sendable () -> Date
    private var evaluated = false

    public init(
        access: any NotificationPermissionAccessing,
        preferences: any MinePreferencesStore = UserDefaultsMinePreferencesStore(),
        store: any NotificationPromptStore = UserDefaultsNotificationPromptStore(),
        version: Int,
        clock: @escaping @Sendable () -> Date = { Date() }
    ) {
        self.access = access
        self.preferences = preferences
        self.store = store
        self.version = version
        self.clock = clock
    }

    /// 返回本次的判定结果（便于测试与调用方记录）。
    @discardableResult
    public func evaluateOnce() async -> NotificationPromptDecision {
        guard !evaluated else { return .none }
        evaluated = true
        let status = await access.currentStatus()
        let now = clock()
        let decision = NotificationPromptPolicy.decide(
            status: status,
            appNotificationsEnabled: preferences.loadNotifications().enabled,
            record: store.read(),
            now: now,
            version: version
        )
        switch decision {
        case .none:
            break
        case .requestSystemPermission:
            store.write(NotificationPromptRecord(lastPromptAt: now, lastPromptVersion: version))
            _ = await access.requestAuthorization()
        case .showSettingsGuide:
            store.write(NotificationPromptRecord(lastPromptAt: now, lastPromptVersion: version))
            guideVisible = true
        }
        return decision
    }

    public func confirmGuide() {
        guideVisible = false
        access.openSystemSettings()
    }

    public func dismissGuide() {
        guideVisible = false
    }
}

/// 设置页通知区块的状态：系统权限 + 开关联动（对照 Android `SettingsRootScreen` 的通知逻辑）。
@MainActor
public final class NotificationSettingsController: ObservableObject {
    @Published public private(set) var status: NotificationAuthorizationStatus = .notDetermined
    @Published public private(set) var isRequesting = false

    private let access: any NotificationPermissionAccessing
    private let preferences: MinePreferencesController

    public init(access: any NotificationPermissionAccessing, preferences: MinePreferencesController) {
        self.access = access
        self.preferences = preferences
    }

    public func refreshStatus() async {
        status = await access.currentStatus()
    }

    /// 总开关：关闭直接生效；开启时若系统未授权则先请求/引导，授权后才真正打开。
    public func toggleNotifications() async {
        if preferences.notifications.enabled {
            preferences.updateNotifications { $0.enabled = false }
            return
        }
        if status.isAllowed {
            preferences.updateNotifications { $0.enabled = true }
            return
        }
        guard !isRequesting else { return }
        await requestOrOpenSettings()
        if status.isAllowed {
            preferences.updateNotifications { $0.enabled = true }
        }
    }

    /// “系统通知权限”行：未决定 -> 弹系统对话框；已拒绝/已授权 -> 打开系统设置管理。
    public func requestOrOpenSettings() async {
        switch status {
        case .notDetermined:
            isRequesting = true
            _ = await access.requestAuthorization()
            isRequesting = false
            await refreshStatus()
        case .denied, .authorized:
            access.openSystemSettings()
        }
    }
}
