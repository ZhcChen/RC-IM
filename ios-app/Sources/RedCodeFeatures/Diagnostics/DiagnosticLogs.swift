import Foundation
import RedCodeCore
#if canImport(UserNotifications)
import UserNotifications
#endif
#if canImport(Network)
import Network
#endif

/// 本地诊断日志的进程级装配（011 T041，对照桌面端 `diagnostic_logs.dart`）：日志目录、文件去处、导出信息。
///
/// App 启动最早期调用 `start`；拿不到 Application Support 目录或建目录失败时不启用文件日志，
/// 其它功能不受影响（`current` 为 nil，「诊断日志」入口随之隐藏）。
public final class DiagnosticLogs: @unchecked Sendable {
    /// 当前进程的日志装配；未启用时为 nil。
    nonisolated(unsafe) public private(set) static var current: DiagnosticLogs?

    /// 日志目录名（位于 Application Support 下，已排除出备份）。
    public static let directoryName = "logs"

    public let directory: URL
    public let sink: FileLogSink
    public let exporter: LogExporter
    private let lock = NSLock()
    private var storedInfo: LogExportInfo

    init(directory: URL, sink: FileLogSink, info: LogExportInfo) {
        self.directory = directory
        self.sink = sink
        self.exporter = LogExporter(directory: directory)
        self.storedInfo = info
    }

    /// 导出包 `summary.txt` 用的基础信息；启动时写入，环境与语言解析后补齐。
    public var info: LogExportInfo {
        get { lock.lock(); defer { lock.unlock() }; return storedInfo }
        set { lock.lock(); defer { lock.unlock() }; storedInfo = newValue }
    }

    /// 默认日志目录：`Application Support/logs`。
    public static func defaultDirectory(fileManager: FileManager = .default) -> URL? {
        guard let support = try? fileManager.url(
            for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true
        ) else { return nil }
        return support.appendingPathComponent(directoryName, isDirectory: true)
    }

    /// 打开日志目录、清理过期文件、安装为 `AppLog` 的去处，并写一条启动记录。
    @discardableResult
    public static func start(
        environment: RedCodeEnvironment,
        directory: URL? = nil,
        deviceInfo: ClientDeviceInfo = .current(),
        distribution: AppDistribution = .current(),
        edition: AppEdition = .current
    ) -> DiagnosticLogs? {
        if let current { return current }
        guard let directory = directory ?? defaultDirectory(),
              let sink = try? FileLogSink.open(directory: directory) else { return nil }
        let info = LogExportInfo(
            appVersion: deviceInfo.appVersion,
            buildNumber: deviceInfo.buildNumber,
            edition: edition.rawValue,
            distribution: distribution.rawValue,
            operatingSystem: deviceInfo.platform,
            operatingSystemVersion: deviceInfo.osVersion,
            deviceModel: deviceInfo.hardwareModel,
            locale: Locale.preferredLanguages.first ?? Locale.current.identifier,
            apiHost: Self.hostLabel(environment.apiBaseURL)
        )
        let logs = DiagnosticLogs(directory: directory, sink: sink, info: info)
        AppLog.install(sink)
        current = logs
        AppLog.info("app", Self.startupLine(info: info, environment: environment))
        return logs
    }

    /// 启动记录：版本、构建号、版本形态、分发渠道、设备型号、系统版本、系统语言、API/WS 主机、环境类型。
    static func startupLine(info: LogExportInfo, environment: RedCodeEnvironment) -> String {
        "start version=\(info.appVersion) build=\(info.buildNumber) edition=\(info.edition) "
            + "distribution=\(info.distribution) device=\(info.deviceModel) "
            + "os=\(info.operatingSystem) \(info.operatingSystemVersion) locale=\(info.locale) "
            + "api=\(info.apiHost ?? "-") ws=\(hostLabel(environment.webSocketURL)) env=\(environment.kind.rawValue) "
            + "pid=\(ProcessInfo.processInfo.processIdentifier)"
    }

    /// `scheme://host[:port]`，不含路径与 query。
    public static func hostLabel(_ url: URL) -> String {
        let port = url.port.map { ":\($0)" } ?? ""
        return "\(url.scheme ?? "?")://\(url.host ?? "?")\(port)"
    }

    /// 界面语言变化（含启动时解析）后记录，并写入导出信息。
    public func updateAppLanguage(_ language: String) {
        guard info.appLanguage != language else { return }
        info.appLanguage = language
        AppLog.info("app", "language app=\(language)")
    }
}

// MARK: - 通知授权状态

/// `UNUserNotificationCenter.getNotificationSettings` 的可记录快照（不含任何用户内容）。
public struct NotificationSettingsSnapshot: Equatable, Sendable {
    public var authorization: String
    public var alert: String
    public var badge: String
    public var sound: String
    public var lockScreen: String
    public var notificationCenter: String
    public var alertStyle: String
    public var showPreviews: String
    /// 专注模式相关：时效性通知是否允许突破专注模式（iOS 15+）。
    public var timeSensitive: String
    /// 定时推送摘要（iOS 15+）：`enabled` 时非时效性通知会被收进摘要、不立刻弹出。
    public var scheduledDelivery: String
    /// 通讯类通知（iOS 15+，专注模式下“允许的联系人”判断依据）。
    public var directMessages: String

    public init(
        authorization: String,
        alert: String = "-",
        badge: String = "-",
        sound: String = "-",
        lockScreen: String = "-",
        notificationCenter: String = "-",
        alertStyle: String = "-",
        showPreviews: String = "-",
        timeSensitive: String = "-",
        scheduledDelivery: String = "-",
        directMessages: String = "-"
    ) {
        self.authorization = authorization
        self.alert = alert
        self.badge = badge
        self.sound = sound
        self.lockScreen = lockScreen
        self.notificationCenter = notificationCenter
        self.alertStyle = alertStyle
        self.showPreviews = showPreviews
        self.timeSensitive = timeSensitive
        self.scheduledDelivery = scheduledDelivery
        self.directMessages = directMessages
    }

    public var logDescription: String {
        "auth=\(authorization) alert=\(alert) badge=\(badge) sound=\(sound) lock_screen=\(lockScreen) "
            + "center=\(notificationCenter) style=\(alertStyle) previews=\(showPreviews) "
            + "time_sensitive=\(timeSensitive) scheduled_summary=\(scheduledDelivery) direct_messages=\(directMessages)"
    }

    #if canImport(UserNotifications)
    public init(settings: UNNotificationSettings) {
        self.init(
            authorization: Self.name(settings.authorizationStatus),
            alert: Self.name(settings.alertSetting),
            badge: Self.name(settings.badgeSetting),
            sound: Self.name(settings.soundSetting),
            lockScreen: Self.name(settings.lockScreenSetting),
            notificationCenter: Self.name(settings.notificationCenterSetting),
            alertStyle: Self.name(settings.alertStyle),
            showPreviews: Self.name(settings.showPreviewsSetting)
        )
        if #available(iOS 15.0, macOS 12.0, *) {
            timeSensitive = Self.name(settings.timeSensitiveSetting)
            scheduledDelivery = Self.name(settings.scheduledDeliverySetting)
            directMessages = Self.name(settings.directMessagesSetting)
        }
    }

    /// 读取当前设置。
    public static func current() async -> NotificationSettingsSnapshot {
        NotificationSettingsSnapshot(settings: await UNUserNotificationCenter.current().notificationSettings())
    }

    static func name(_ status: UNAuthorizationStatus) -> String {
        switch status {
        case .notDetermined: "not_determined"
        case .denied: "denied"
        case .authorized: "authorized"
        case .provisional: "provisional"
        case .ephemeral: "ephemeral"
        @unknown default: "unknown(\(status.rawValue))"
        }
    }

    static func name(_ setting: UNNotificationSetting) -> String {
        switch setting {
        case .notSupported: "not_supported"
        case .disabled: "disabled"
        case .enabled: "enabled"
        @unknown default: "unknown(\(setting.rawValue))"
        }
    }

    static func name(_ style: UNAlertStyle) -> String {
        switch style {
        case .none: "none"
        case .banner: "banner"
        case .alert: "alert"
        @unknown default: "unknown(\(style.rawValue))"
        }
    }

    static func name(_ previews: UNShowPreviewsSetting) -> String {
        switch previews {
        case .always: "always"
        case .whenAuthenticated: "when_unlocked"
        case .never: "never"
        @unknown default: "unknown(\(previews.rawValue))"
        }
    }
    #endif
}

public extension DiagnosticLogs {
    /// 读取并记录通知授权状态（启动、回前台、请求授权后调用），同时写入导出信息。
    static func logNotificationSettings(reason: String) async {
        #if canImport(UserNotifications)
        // 宿主单测进程（xctest）没有 App bundle，`UNUserNotificationCenter.current()` 会直接抛异常。
        guard AppLog.sink != nil, Bundle.main.bundleURL.pathExtension == "app" else { return }
        let snapshot = await NotificationSettingsSnapshot.current()
        current?.info.notificationSettings = snapshot.logDescription
        AppLog.info("notify", "settings reason=\(reason) \(snapshot.logDescription)")
        #endif
    }
}

// MARK: - 网络变化

/// 网络路径变化（`NWPathMonitor`）：只记状态、接口类型与是否计费/受限，不记地址。
public final class NetworkPathLogger: @unchecked Sendable {
    #if canImport(Network)
    private let monitor = NWPathMonitor()
    private let queue = DispatchQueue(label: "com.redcode.im.network-path", qos: .utility)
    private var last: String?
    #endif

    public init() {}

    public func start() {
        #if canImport(Network)
        monitor.pathUpdateHandler = { [weak self] path in
            guard let self else { return }
            let line = Self.describe(path)
            // 同一状态重复回调（如信号强度变化）不重复记录。
            guard line != self.last else { return }
            self.last = line
            AppLog.info("network", line)
        }
        monitor.start(queue: queue)
        #endif
    }

    public func stop() {
        #if canImport(Network)
        monitor.cancel()
        #endif
    }

    #if canImport(Network)
    static func describe(_ path: NWPath) -> String {
        let status: String = switch path.status {
        case .satisfied: "satisfied"
        case .unsatisfied: "unsatisfied"
        case .requiresConnection: "requires_connection"
        @unknown default: "unknown"
        }
        let kinds: [(NWInterface.InterfaceType, String)] = [
            (.wifi, "wifi"), (.cellular, "cellular"), (.wiredEthernet, "wired"), (.loopback, "loopback"), (.other, "other"),
        ]
        let interfaces = kinds.filter { path.usesInterfaceType($0.0) }.map(\.1)
        return "path status=\(status) interfaces=\(interfaces.isEmpty ? "-" : interfaces.joined(separator: ",")) "
            + "expensive=\(path.isExpensive) constrained=\(path.isConstrained)"
    }
    #endif
}
