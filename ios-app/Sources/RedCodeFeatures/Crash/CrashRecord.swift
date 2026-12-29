import Foundation

/// 崩溃上报请求体，字段与 `api/src/handlers/client_telemetry.rs` 的 `CrashReportRequest` 一一对应
/// （Android `CrashRecord` 同名）。服务端没有 platform / os 字段，iOS 把它们放进 `device_model` 与 `log_lines`。
public struct CrashRecord: Codable, Equatable, Sendable {
    public var occurredAt: String?
    public var appVersion: String
    public var deviceModel: String?
    public var threadName: String?
    public var exceptionClass: String
    public var exceptionMessage: String?
    public var stack: String
    public var logLines: String?
    public var currentPage: String?

    public init(
        occurredAt: String? = nil,
        appVersion: String,
        deviceModel: String? = nil,
        threadName: String? = nil,
        exceptionClass: String,
        exceptionMessage: String? = nil,
        stack: String,
        logLines: String? = nil,
        currentPage: String? = nil
    ) {
        self.occurredAt = occurredAt
        self.appVersion = appVersion
        self.deviceModel = deviceModel
        self.threadName = threadName
        self.exceptionClass = exceptionClass
        self.exceptionMessage = exceptionMessage
        self.stack = stack
        self.logLines = logLines
        self.currentPage = currentPage
    }

    enum CodingKeys: String, CodingKey {
        case occurredAt = "occurred_at"
        case appVersion = "app_version"
        case deviceModel = "device_model"
        case threadName = "thread_name"
        case exceptionClass = "exception_class"
        case exceptionMessage = "exception_message"
        case stack
        case logLines = "log_lines"
        case currentPage = "current_page"
    }

    // nil 字段不上送（对应服务端 serde(default)）。
    public func encode(to encoder: Encoder) throws {
        var container = encoder.container(keyedBy: CodingKeys.self)
        try container.encodeIfPresent(occurredAt, forKey: .occurredAt)
        try container.encode(appVersion, forKey: .appVersion)
        try container.encodeIfPresent(deviceModel, forKey: .deviceModel)
        try container.encodeIfPresent(threadName, forKey: .threadName)
        try container.encode(exceptionClass, forKey: .exceptionClass)
        try container.encodeIfPresent(exceptionMessage, forKey: .exceptionMessage)
        try container.encode(stack, forKey: .stack)
        try container.encodeIfPresent(logLines, forKey: .logLines)
        try container.encodeIfPresent(currentPage, forKey: .currentPage)
    }
}

/// 服务端字节上限（`client_telemetry.rs`），客户端按 UTF-8 字节截断，避免整条被 400 拒收。
public enum CrashLimits {
    public static let stackBytes = 64 * 1024
    public static let logLinesBytes = 64 * 1024
    public static let exceptionMessageBytes = 16 * 1024
    public static let appVersionBytes = 128
    public static let exceptionClassBytes = 256
    public static let deviceModelBytes = 256
    public static let threadNameBytes = 256
    public static let currentPageBytes = 512
    /// 为避免异常原因里夹带业务数据，客户端额外把原因限制在更短长度。
    public static let reasonCharacters = 512
    public static let maxPendingFiles = 20

    /// 按 UTF-8 字节数截断（保留头部，且不切断字符）。
    public static func truncate(_ text: String, maxBytes: Int) -> String {
        guard text.utf8.count > maxBytes else { return text }
        var result = ""
        var used = 0
        for character in text {
            let size = String(character).utf8.count
            if used + size > maxBytes { break }
            result.append(character)
            used += size
        }
        return result
    }
}

extension CrashRecord {
    /// 整条记录按服务端上限截断。
    func clamped() -> CrashRecord {
        var copy = self
        copy.appVersion = CrashLimits.truncate(appVersion, maxBytes: CrashLimits.appVersionBytes)
        copy.deviceModel = deviceModel.map { CrashLimits.truncate($0, maxBytes: CrashLimits.deviceModelBytes) }
        copy.threadName = threadName.map { CrashLimits.truncate($0, maxBytes: CrashLimits.threadNameBytes) }
        copy.exceptionClass = CrashLimits.truncate(exceptionClass, maxBytes: CrashLimits.exceptionClassBytes)
        copy.exceptionMessage = exceptionMessage.map {
            CrashLimits.truncate($0, maxBytes: CrashLimits.exceptionMessageBytes)
        }
        copy.stack = CrashLimits.truncate(stack, maxBytes: CrashLimits.stackBytes)
        copy.logLines = logLines.map { CrashLimits.truncate($0, maxBytes: CrashLimits.logLinesBytes) }
        copy.currentPage = currentPage.map { CrashLimits.truncate($0, maxBytes: CrashLimits.currentPageBytes) }
        return copy
    }
}

/// 落盘条目：上报体 + 本地去重指纹与来源（指纹/来源不上送）。
public struct PendingCrash: Codable, Equatable, Sendable {
    public enum Source: String, Codable, Sendable {
        case exception
        case signal
        case metrickit
    }

    public var fingerprint: String
    public var source: Source
    public var record: CrashRecord

    public init(fingerprint: String, source: Source, record: CrashRecord) {
        self.fingerprint = fingerprint
        self.source = source
        self.record = record
    }
}
