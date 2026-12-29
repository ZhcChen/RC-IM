import Foundation

/// 分发渠道（构建期由 Xcode 构建设置 `REDCODE_DISTRIBUTION` 经 Info.plist 写入）。
///
/// - `direct`：现有分发方式（默认）。版本检查走 `stable` 渠道；有新版本时按
///   `app_store_url` → `download_url` → 后端签名下载地址的顺序取链接。
/// - `appStore`：App Store 包。版本检查走独立的 `app-store` 渠道（后台未登记即视为无更新，
///   避免 `stable` 渠道里的直装版本/强制更新拦住 App Store 用户与审核）；只允许跳转 `app_store_url`，
///   没有时不引导下载/打开外部安装包，只提示去 App Store 更新（审核准则 2.5.2 / 3.1.1 相关：不得引导从商店外安装或更新）。
///
/// 对照 Android Play 渠道（`redcode.distribution=direct|play`）。
public enum AppDistribution: String, CaseIterable, Equatable, Sendable {
    case direct
    case appStore = "appstore"

    public static let infoPlistKey = "REDCODE_DISTRIBUTION"

    /// `/versions/latest` 的 channel 参数。
    public var versionChannel: String {
        switch self {
        case .direct: "stable"
        case .appStore: "app-store"
        }
    }

    /// `GET /settings/general` 中 `subscription_entry_channels` 对应的渠道键。
    public var subscriptionEntryChannelKey: String {
        switch self {
        case .direct: "ios_direct"
        case .appStore: "ios_appstore"
        }
    }

    /// 是否允许使用 App Store 以外的更新链接（`download_url` 或后端签名下载地址）。
    public var allowsExternalDownload: Bool { self == .direct }

    /// 解析构建值：空值或未替换的 `$(...)` 视为 `direct`（保持现状）；
    /// 其它无法识别的值按 `appStore` 处理——拼写错误时宁可不给外部下载链接，也不让 App Store 包带出安装包入口。
    public static func resolve(_ raw: String?) -> AppDistribution {
        let value = (raw ?? "").trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        if value.isEmpty || value.hasPrefix("$(") {
            return .direct
        }
        switch value {
        case "direct":
            return .direct
        case "appstore", "app-store", "app_store":
            return .appStore
        default:
            return .appStore
        }
    }

    public static func current(infoDictionary: [String: Any] = Bundle.main.infoDictionary ?? [:]) -> AppDistribution {
        resolve(infoDictionary[infoPlistKey] as? String)
    }
}
