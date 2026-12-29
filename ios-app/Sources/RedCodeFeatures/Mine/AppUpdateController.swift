import Foundation
import Combine
import RedCodeCore
import RedCodeNetworking

/// 更新链接解析：iOS 不能应用内下载安装，只跳转 App Store / 分发链接。
/// - `direct`：优先 `app_store_url`，其次 `download_url`，都没有时向后端换取 10 分钟有效的下载地址。
/// - `appStore`：只用 `app_store_url`；没有就返回 nil（界面提示去 App Store 更新），绝不回落到外部下载地址。
public enum AppUpdateLinkResolver {
    public static func resolve(
        from result: VersionCheckResult,
        api: any SettingsAPIService,
        distribution: AppDistribution = .direct
    ) async throws -> URL? {
        guard result.hasUpdate, let latest = result.latest else {
            return nil
        }
        guard distribution.allowsExternalDownload else {
            return appStoreURL(latest.appStoreURL)
        }
        for rawURL in [latest.appStoreURL, latest.downloadURL] {
            if let rawURL, !rawURL.isEmpty, let url = URL(string: rawURL) {
                return url
            }
        }
        let rawURL = try await api.fetchVersionDownloadURL(id: latest.id, expiresInSeconds: 600)
        return URL(string: rawURL)
    }

    /// App Store 包只接受 https 或 itms-apps 的商品页链接。
    static func appStoreURL(_ raw: String?) -> URL? {
        guard let raw = raw?.trimmingCharacters(in: .whitespacesAndNewlines), !raw.isEmpty,
              let url = URL(string: raw),
              let scheme = url.scheme?.lowercased(),
              ["https", "itms-apps"].contains(scheme) else {
            return nil
        }
        return url
    }
}

public enum AppUpdateState: Equatable, Sendable {
    case idle
    case checking
    case upToDate
    /// 有新版本；`url` 为空表示还没能解析出可打开的链接。
    case available(AppVersionInfo, url: URL?)
    case failed
}

/// 更新提示的判定结果（v4 T031）：不提示 / 可选更新弹窗 / 强制更新阻断页。
public enum AppUpdateGate: Equatable, Sendable {
    /// 强制更新的原因。
    public enum ForcedReason: Equatable, Sendable {
        /// `/versions/latest` 返回 `mandatory = true`：服务端按构建号累积判断（当前与最新之间任一版本强制，FR-061）。
        case mandatory
        /// 接口返回 426 / `42601`：当前构建号低于服务端 `min_supported_build`（FR-052）。
        case unsupportedBuild
    }

    case none
    case optional(AppVersionInfo)
    /// `info` 为空表示还没拿到可更新的版本信息（例如 426 之后版本检查仍在进行或失败）。
    case forced(AppVersionInfo?, ForcedReason)

    /// - 收到 426 / 42601：一律强制，即使版本检查说不是强制版本（服务端最低构建号优先）；
    /// - 版本检查有更新且 `mandatory`：强制；
    /// - 有更新、非强制、且本次运行没点过“稍后”（按构建号）：可选更新；
    /// - 其余不提示。
    public static func evaluate(state: AppUpdateState, serverRequiresUpgrade: Bool, dismissedBuild: Int?) -> AppUpdateGate {
        var info: AppVersionInfo?
        if case .available(let latest, _) = state { info = latest }
        if serverRequiresUpgrade { return .forced(info, .unsupportedBuild) }
        guard let info else { return .none }
        if info.mandatory { return .forced(info, .mandatory) }
        return dismissedBuild == info.buildNumber ? .none : .optional(info)
    }

    public var isForced: Bool {
        if case .forced = self { return true }
        return false
    }
}

/// 对照 Android `UpdateController`/`UpdateHost` 的“检查 + 横幅 + 强制拦截”部分：
/// - 非强制：顶部横幅，可“稍后”（按 build 号记住，同一版本不再打扰）。
/// - 强制（`mandatory == true`，或任一接口返回 426 / 42601）：全屏拦截，只能去更新。
@MainActor
public final class AppUpdateController: ObservableObject {
    @Published public private(set) var state: AppUpdateState = .idle
    @Published public private(set) var dismissedBuild: Int?
    /// 收到过服务端“客户端版本过低”（426 / 42601）。
    @Published public private(set) var serverRequiresUpgrade = false

    public static let defaultCheckInterval: TimeInterval = 6 * 60 * 60

    private let api: any SettingsAPIService
    private let currentVersion: String
    private let channel: String
    public let distribution: AppDistribution
    private let checkInterval: TimeInterval
    private let clock: @Sendable () -> Date
    private var lastSuccessfulCheck: Date?
    private var isChecking = false
    private let upgradeSignal: ClientUpgradeSignal?
    private var upgradeObservation: UUID?

    public init(
        api: any SettingsAPIService,
        currentVersion: String,
        channel: String = "stable",
        distribution: AppDistribution = .direct,
        checkInterval: TimeInterval = AppUpdateController.defaultCheckInterval,
        clock: @escaping @Sendable () -> Date = { Date() },
        upgradeSignal: ClientUpgradeSignal? = nil
    ) {
        self.api = api
        self.currentVersion = currentVersion
        self.channel = channel
        self.distribution = distribution
        self.checkInterval = checkInterval
        self.clock = clock
        self.upgradeSignal = upgradeSignal
        if let upgradeSignal {
            serverRequiresUpgrade = upgradeSignal.isRaised
            upgradeObservation = upgradeSignal.observe { [weak self] in
                Task { @MainActor [weak self] in self?.receiveUpgradeRequired() }
            }
        }
    }

    deinit {
        if let upgradeObservation { upgradeSignal?.removeObserver(upgradeObservation) }
    }

    /// 当前判定（视图据此显示可选更新弹窗或强制更新阻断页）。
    public var gate: AppUpdateGate {
        AppUpdateGate.evaluate(state: state, serverRequiresUpgrade: serverRequiresUpgrade, dismissedBuild: dismissedBuild)
    }

    /// 收到 426 / 42601：立即阻断，并检查版本以拿到更新链接（已拿到就不重复请求）。
    public func receiveUpgradeRequired() {
        let first = !serverRequiresUpgrade
        serverRequiresUpgrade = true
        if first, updateURL == nil { Task { await check() } }
    }

    public var info: AppVersionInfo? {
        if case .available(let info, _) = state { return info }
        return nil
    }

    /// 当前安装的版本号（强制更新页说明用）。
    public var currentVersionName: String { currentVersion }

    public var updateURL: URL? {
        if case .available(_, let url) = state { return url }
        return nil
    }

    /// App Store 包需要更新（有新版本或 426 阻断）但后台没配 `app_store_url`：只提示去 App Store 更新，不给外部链接。
    public var needsAppStoreHint: Bool {
        (info != nil || serverRequiresUpgrade) && updateURL == nil && !distribution.allowsExternalDownload
    }

    public var isForced: Bool {
        gate.isForced
    }

    /// 可选更新提示是否显示（v4 为弹窗，v3 为顶部横幅）。
    public var showsBanner: Bool {
        if case .optional = gate { return true }
        return false
    }

    /// 距上次成功检查不足间隔则跳过；强制更新状态下不节流（用户可能刚更新完）。
    @discardableResult
    public func checkIfDue() async -> Bool {
        if !isForced, let last = lastSuccessfulCheck {
            let elapsed = clock().timeIntervalSince(last)
            if elapsed >= 0 && elapsed < checkInterval { return true }
        }
        return await check()
    }

    /// 向服务端检查（platform 固定 ios）。失败时保留已有的强制更新状态，避免断网时放行。
    @discardableResult
    public func check() async -> Bool {
        guard !isChecking else { return false }
        isChecking = true
        defer { isChecking = false }
        let previous = state
        if case .available = previous {} else { state = .checking }
        do {
            let result = try await api.checkLatestVersion(currentVersion: currentVersion, channel: channel)
            lastSuccessfulCheck = clock()
            guard result.hasUpdate, let latest = result.latest else {
                state = .upToDate
                // 426 之后重新检查确认没有可更新的版本（服务端配置已撤销等）：解除阻断，下一次 426 会再次触发。
                if serverRequiresUpgrade {
                    serverRequiresUpgrade = false
                    upgradeSignal?.reset()
                }
                return true
            }
            let url = try? await AppUpdateLinkResolver.resolve(from: result, api: api, distribution: distribution)
            state = .available(latest, url: url)
            return true
        } catch {
            if case .available = previous {
                state = previous
            } else {
                state = .failed
            }
            return false
        }
    }

    /// 忽略可选更新；强制更新不能被忽略。
    public func dismiss() {
        guard case .optional(let info) = gate else { return }
        dismissedBuild = info.buildNumber
    }
}
