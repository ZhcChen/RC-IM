import Combine
import Foundation

/// 聊天媒体本机偏好（“自动下载媒体”，仅本设备有效），对应 Android `UserPreferenceStore.privacy.autoDownloadMedia`。
/// 默认开启：保持 iOS 既有“进入会话即加载图片”的行为；Android 默认关闭，差异记录在 docs/reviews/2026-11-05-ios-batch-C.md。
public final class ChatMediaPreferences: ObservableObject, @unchecked Sendable {
    public static let autoDownloadKey = "redcode.chat.auto_download_media"
    public static let shared = ChatMediaPreferences()

    private let defaults: UserDefaults
    @Published public private(set) var autoDownloadMedia: Bool

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        autoDownloadMedia = defaults.object(forKey: Self.autoDownloadKey) as? Bool ?? true
    }

    public func setAutoDownloadMedia(_ enabled: Bool) {
        defaults.set(enabled, forKey: Self.autoDownloadKey)
        if Thread.isMainThread {
            autoDownloadMedia = enabled
        } else {
            DispatchQueue.main.async { self.autoDownloadMedia = enabled }
        }
    }
}

/// 缓存大小文案（对应 Android `formatBytes`）：`0 B` / `1.5 MB`。
public func formatCacheBytes(_ bytes: Int64) -> String {
    guard bytes > 0 else { return "0 B" }
    let units = ["B", "KB", "MB", "GB"]
    var value = Double(bytes)
    var index = 0
    while value >= 1024, index < units.count - 1 {
        value /= 1024
        index += 1
    }
    return String(format: "%.1f %@", locale: Locale(identifier: "en_US_POSIX"), value, units[index])
}
