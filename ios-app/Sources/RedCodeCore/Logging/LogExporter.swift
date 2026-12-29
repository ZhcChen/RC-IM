import Foundation

/// 导出包里 `summary.txt` 的内容来源。
public struct LogExportInfo: Equatable, Sendable {
    public var appVersion: String
    public var buildNumber: String
    public var edition: String
    public var distribution: String
    public var operatingSystem: String
    public var operatingSystemVersion: String
    public var deviceModel: String
    public var locale: String
    public var appLanguage: String?
    public var apiHost: String?
    /// 通知授权状态一行摘要（`NotificationSettingsSnapshot.logDescription`），导出时现取。
    public var notificationSettings: String?

    public init(
        appVersion: String,
        buildNumber: String,
        edition: String,
        distribution: String,
        operatingSystem: String,
        operatingSystemVersion: String,
        deviceModel: String,
        locale: String,
        appLanguage: String? = nil,
        apiHost: String? = nil,
        notificationSettings: String? = nil
    ) {
        self.appVersion = appVersion
        self.buildNumber = buildNumber
        self.edition = edition
        self.distribution = distribution
        self.operatingSystem = operatingSystem
        self.operatingSystemVersion = operatingSystemVersion
        self.deviceModel = deviceModel
        self.locale = locale
        self.appLanguage = appLanguage
        self.apiHost = apiHost
        self.notificationSettings = notificationSettings
    }
}

/// 一次导出选中的内容。
public struct LogExportSelection: Equatable, Sendable {
    /// 按时间顺序排列。
    public let files: [LogFileEntry]
    /// 所选范围（含首尾，本地日期 `YYYY-MM-DD`）。
    public let firstDay: String
    public let lastDay: String

    public var totalBytes: Int { files.reduce(0) { $0 + $1.size } }
}

/// 导出近 N 天日志为 zip（内含 `summary.txt` 与 `logs/` 下的日志文件），与桌面端结构一致。
public struct LogExporter: Sendable {
    public static let minDays = 1
    public static let maxDays = 30
    public static let defaultDays = 7

    public let directory: URL
    private let clock: @Sendable () -> Date
    private let timeZone: TimeZone
    private let platform: ClientPlatform

    public init(
        directory: URL,
        clock: @escaping @Sendable () -> Date = { Date() },
        timeZone: TimeZone = .current,
        platform: ClientPlatform = .current
    ) {
        self.directory = directory
        self.clock = clock
        self.timeZone = timeZone
        self.platform = platform
    }

    /// 天数夹到允许范围。
    public static func clampDays(_ days: Int) -> Int {
        min(max(days, minDays), maxDays)
    }

    /// 建议的文件名：`Chatly-logs-<version>-<build>-<yyyyMMdd-HHmm>.zip`。
    public static func suggestedFileName(version: String, buildNumber: String, now: Date, timeZone: TimeZone = .current) -> String {
        let c = LogFormat.components(now, timeZone: timeZone)
        let stamp = String(format: "%04d%02d%02d-%02d%02d", c.year ?? 0, c.month ?? 0, c.day ?? 0, c.hour ?? 0, c.minute ?? 0)
        func safe(_ text: String) -> String {
            String(text.unicodeScalars.map { scalar -> Character in
                let allowed = CharacterSet.alphanumerics.contains(scalar) && scalar.isASCII || "._-".unicodeScalars.contains(scalar)
                return allowed ? Character(scalar) : "_"
            })
        }
        return "Chatly-logs-\(safe(version))-\(safe(buildNumber))-\(stamp).zip"
    }

    /// 选出最近 `days` 天（含今天）的日志文件。
    public func select(days: Int) -> LogExportSelection {
        let count = Self.clampDays(days)
        let now = clock()
        let lastDay = LogFormat.dayStamp(now, timeZone: timeZone)
        let firstDay = LogFiles.day(now, offset: -(count - 1), timeZone: timeZone)
        let files = LogFiles.list(in: directory).filter { $0.day >= firstDay && $0.day <= lastDay }
        return LogExportSelection(files: files, firstDay: firstDay, lastDay: lastDay)
    }

    /// `summary.txt` 正文（英文键名，便于不同语言的同事阅读与检索）。
    public func summary(info: LogExportInfo, selection: LogExportSelection, days: Int) -> String {
        var lines = [
            platform.diagnosticLogTitle,
            "app_version: \(info.appVersion)",
            "build_number: \(info.buildNumber)",
            "edition: \(info.edition)",
            "distribution: \(info.distribution)",
            "os: \(info.operatingSystem)",
            "os_version: \(info.operatingSystemVersion)",
            "device_model: \(info.deviceModel)",
            "locale: \(info.locale)",
        ]
        if let language = info.appLanguage { lines.append("app_language: \(language)") }
        lines.append("exported_at: \(LogFormat.timestamp(clock(), timeZone: timeZone))")
        lines.append("requested_days: \(Self.clampDays(days))")
        lines.append("date_range: \(selection.firstDay) ~ \(selection.lastDay)")
        if let host = info.apiHost { lines.append("api_host: \(host)") }
        if let notifications = info.notificationSettings { lines.append("notification_settings: \(notifications)") }
        lines.append("files: \(selection.files.count)")
        for file in selection.files {
            lines.append("  \(file.name) \(file.size) bytes")
        }
        if selection.files.isEmpty {
            lines.append("  (no log files in the selected range)")
        }
        lines.append(
            "privacy: message content, tokens, passwords, verification codes, "
                + "phone numbers, emails and signed URLs are not recorded."
        )
        return lines.joined(separator: "\n") + "\n"
    }

    /// 写出 zip 到 `target`（覆盖）。调用方应先 `AppLog.flush()` 并在后台线程调用。
    @discardableResult
    public func exportZip(days: Int, info: LogExportInfo, to target: URL) throws -> LogExportSelection {
        let selection = select(days: days)
        let writer = try ZipArchiveWriter(url: target, modified: clock())
        try writer.add(name: "summary.txt", data: Data(summary(info: info, selection: selection, days: days).utf8))
        for file in selection.files {
            guard let data = try? Data(contentsOf: file.url) else { continue }
            try writer.add(name: "logs/\(file.name)", data: data)
        }
        try writer.finish()
        return selection
    }
}
