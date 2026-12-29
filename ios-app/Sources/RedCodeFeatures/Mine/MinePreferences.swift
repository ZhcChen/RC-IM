import Foundation
import Combine

/// 对应 Android `NotificationPreferences` + `AppSettings.notificationEnabled`。
public struct NotificationPreferences: Equatable, Sendable {
    /// App 内“接收新消息通知”总开关（系统权限另算）。
    public var enabled: Bool
    public var mentions: Bool
    public var summaries: Bool
    public var fileAlerts: Bool

    public init(enabled: Bool = true, mentions: Bool = true, summaries: Bool = true, fileAlerts: Bool = true) {
        self.enabled = enabled
        self.mentions = mentions
        self.summaries = summaries
        self.fileAlerts = fileAlerts
    }
}

/// 对应 Android `PrivacyPreferences`（默认值同 Android：自动下载媒体默认关闭）。
public struct PrivacyPreferences: Equatable, Sendable {
    public var readReceipt: Bool
    public var typingStatus: Bool
    public var autoDownloadMedia: Bool

    public init(readReceipt: Bool = true, typingStatus: Bool = true, autoDownloadMedia: Bool = false) {
        self.readReceipt = readReceipt
        self.typingStatus = typingStatus
        self.autoDownloadMedia = autoDownloadMedia
    }
}

public protocol MinePreferencesStore: AnyObject, Sendable {
    func loadNotifications() -> NotificationPreferences
    func saveNotifications(_ value: NotificationPreferences)
    func loadPrivacy() -> PrivacyPreferences
    func savePrivacy(_ value: PrivacyPreferences)
}

/// UserDefaults 持久化；键名带 `redcode.mine.` 前缀，聊天等模块读取同一份偏好。
public final class UserDefaultsMinePreferencesStore: MinePreferencesStore, @unchecked Sendable {
    enum Key {
        static let enabled = "redcode.mine.notification.enabled"
        static let mentions = "redcode.mine.notification.mentions"
        static let summaries = "redcode.mine.notification.summaries"
        static let fileAlerts = "redcode.mine.notification.file_alerts"
        static let readReceipt = "redcode.mine.privacy.read_receipt"
        static let typingStatus = "redcode.mine.privacy.typing_status"
        static let autoDownload = "redcode.mine.privacy.auto_download_media"
    }

    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
    }

    public func loadNotifications() -> NotificationPreferences {
        NotificationPreferences(
            enabled: bool(Key.enabled, default: true),
            mentions: bool(Key.mentions, default: true),
            summaries: bool(Key.summaries, default: true),
            fileAlerts: bool(Key.fileAlerts, default: true)
        )
    }

    public func saveNotifications(_ value: NotificationPreferences) {
        defaults.set(value.enabled, forKey: Key.enabled)
        defaults.set(value.mentions, forKey: Key.mentions)
        defaults.set(value.summaries, forKey: Key.summaries)
        defaults.set(value.fileAlerts, forKey: Key.fileAlerts)
    }

    public func loadPrivacy() -> PrivacyPreferences {
        PrivacyPreferences(
            readReceipt: bool(Key.readReceipt, default: true),
            typingStatus: bool(Key.typingStatus, default: true),
            autoDownloadMedia: bool(Key.autoDownload, default: false)
        )
    }

    public func savePrivacy(_ value: PrivacyPreferences) {
        defaults.set(value.readReceipt, forKey: Key.readReceipt)
        defaults.set(value.typingStatus, forKey: Key.typingStatus)
        defaults.set(value.autoDownloadMedia, forKey: Key.autoDownload)
    }

    private func bool(_ key: String, default fallback: Bool) -> Bool {
        defaults.object(forKey: key) == nil ? fallback : defaults.bool(forKey: key)
    }
}

/// 设置根页的偏好状态（通知开关、隐私开关），读写走 `MinePreferencesStore`。
@MainActor
public final class MinePreferencesController: ObservableObject {
    @Published public private(set) var notifications: NotificationPreferences
    @Published public private(set) var privacy: PrivacyPreferences
    private let store: any MinePreferencesStore

    public init(store: any MinePreferencesStore = UserDefaultsMinePreferencesStore()) {
        self.store = store
        self.notifications = store.loadNotifications()
        self.privacy = store.loadPrivacy()
    }

    public func updateNotifications(_ transform: (inout NotificationPreferences) -> Void) {
        var next = notifications
        transform(&next)
        notifications = next
        store.saveNotifications(next)
    }

    public func updatePrivacy(_ transform: (inout PrivacyPreferences) -> Void) {
        var next = privacy
        transform(&next)
        privacy = next
        store.savePrivacy(next)
    }
}
