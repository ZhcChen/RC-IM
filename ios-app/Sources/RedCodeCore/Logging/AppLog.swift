import Foundation

/// 日志级别（与桌面端 `desktop-flutter/lib/core/logging/app_log.dart` 一致）。
public enum LogLevel: Int, Comparable, Sendable {
    case debug
    case info
    case warn
    case error

    public var label: String {
        switch self {
        case .debug: "DEBUG"
        case .info: "INFO"
        case .warn: "WARN"
        case .error: "ERROR"
        }
    }

    public static func < (lhs: LogLevel, rhs: LogLevel) -> Bool { lhs.rawValue < rhs.rawValue }
}

/// 一条日志：时间、级别、模块标签与已脱敏的消息。
public struct LogRecord: Equatable, Sendable {
    public let time: Date
    public let level: LogLevel
    public let tag: String
    public let message: String

    public init(time: Date, level: LogLevel, tag: String, message: String) {
        self.time = time
        self.level = level
        self.tag = tag
        self.message = message
    }
}

/// 日志去处；生产是 `FileLogSink`，测试用 `MemoryLogSink`。
public protocol LogSink: AnyObject, Sendable {
    /// 不阻塞调用方：实现只入缓冲，异步落盘。
    func write(_ record: LogRecord)
    /// 把缓冲写完（异步）。
    func flush() async
    /// 同步把缓冲写完：崩溃处理、进入后台前调用。
    func flushSync()
}

/// 测试与调试用：只记在内存里。
public final class MemoryLogSink: LogSink, @unchecked Sendable {
    private let lock = NSLock()
    private var stored: [LogRecord] = []

    public init() {}

    public var records: [LogRecord] {
        lock.lock(); defer { lock.unlock() }
        return stored
    }

    /// 已写入的日志行（与文件里的格式一致）。
    public var lines: [String] { records.map { LogFormat.line($0) } }

    public func write(_ record: LogRecord) {
        lock.lock(); defer { lock.unlock() }
        stored.append(record)
    }

    public func flush() async {}
    public func flushSync() {}

    public func clear() {
        lock.lock(); defer { lock.unlock() }
        stored.removeAll()
    }
}

/// 移动端本地诊断日志的统一入口（进程级，线程安全）。
///
/// 没有安装去处（`install`）时所有调用都是空操作：单测与未初始化的启动阶段不会写文件。
///
/// 约定（与桌面端相同）：
/// - `tag` 是模块名：`app`、`lifecycle`、`network`、`realtime`、`notify`、`push`、`http`、`log`、`crash`；
/// - 消息里只写 ID、状态、数字，不写消息正文、token、密码、验证码、手机号、邮箱、签名 URL；
///   即便误写，`LogRedactor` 也会兜底脱敏。
public enum AppLog {
    private static let state = AppLogState()

    /// 低于该级别的日志直接丢弃。
    public static var minLevel: LogLevel {
        get { state.read { $0.minLevel } }
        set { state.update { $0.minLevel = newValue } }
    }

    public static var sink: (any LogSink)? { state.read { $0.sink } }

    /// 安装日志去处；传 nil 卸载。`clock` 仅测试注入。
    public static func install(_ sink: (any LogSink)?, clock: (@Sendable () -> Date)? = nil) {
        state.update {
            $0.sink = sink
            $0.clock = clock ?? { Date() }
        }
    }

    public static func debug(_ tag: String, _ message: @autoclosure () -> String) {
        log(.debug, tag, message())
    }

    public static func info(_ tag: String, _ message: @autoclosure () -> String) {
        log(.info, tag, message())
    }

    public static func warn(_ tag: String, _ message: @autoclosure () -> String, error: Error? = nil) {
        log(.warn, tag, message(), error: error)
    }

    public static func error(_ tag: String, _ message: @autoclosure () -> String, error: Error? = nil) {
        log(.error, tag, message(), error: error)
    }

    public static func log(_ level: LogLevel, _ tag: String, _ message: @autoclosure () -> String, error: Error? = nil) {
        let (sink, clock, minLevel) = state.read { ($0.sink, $0.clock, $0.minLevel) }
        guard let sink, level >= minLevel else { return }
        var text = message()
        if let error {
            text += " error=\(String(reflecting: type(of: error))): \(error)"
        }
        sink.write(LogRecord(time: clock(), level: level, tag: tag, message: LogRedactor.redact(text)))
    }

    /// 把缓冲写完；没有去处时立即完成。
    public static func flush() async {
        await sink?.flush()
    }

    /// 同步写完缓冲（崩溃处理器、进入后台）。
    public static func flushSync() {
        sink?.flushSync()
    }
}

private struct AppLogConfig {
    var sink: (any LogSink)?
    var clock: @Sendable () -> Date = { Date() }
    var minLevel: LogLevel = .info
}

private final class AppLogState: @unchecked Sendable {
    private let lock = NSLock()
    private var config = AppLogConfig()

    func read<T>(_ body: (AppLogConfig) -> T) -> T {
        lock.lock(); defer { lock.unlock() }
        return body(config)
    }

    func update(_ body: (inout AppLogConfig) -> Void) {
        lock.lock(); defer { lock.unlock() }
        body(&config)
    }
}

/// 行格式与时间戳（与桌面端逐字一致）：
///
/// `2026-11-23T14:03:05.123+08:00 INFO  [realtime] state connecting -> ready`
///
/// 时间是本地时间并带时区偏移；多行消息后续行缩进两格，便于按行 grep。
public enum LogFormat {
    public static func line(_ record: LogRecord, timeZone: TimeZone = .current) -> String {
        let message = record.message.replacingOccurrences(of: "\r\n", with: "\n").replacingOccurrences(of: "\r", with: "")
        let indented = message.replacingOccurrences(of: "\n", with: "\n  ")
        let label = record.level.label.padding(toLength: 5, withPad: " ", startingAt: 0)
        return "\(timestamp(record.time, timeZone: timeZone)) \(label) [\(record.tag)] \(indented)"
    }

    /// `yyyy-MM-ddTHH:mm:ss.SSS±HH:MM`（本地时间）。
    public static func timestamp(_ date: Date, timeZone: TimeZone = .current) -> String {
        let parts = components(date, timeZone: timeZone)
        let millis = Int((date.timeIntervalSince1970 * 1000).rounded(.down)) % 1000
        let offset = timeZone.secondsFromGMT(for: date)
        let sign = offset < 0 ? "-" : "+"
        let absOffset = abs(offset)
        return String(
            format: "%04d-%02d-%02dT%02d:%02d:%02d.%03d%@%02d:%02d",
            parts.year ?? 0, parts.month ?? 0, parts.day ?? 0,
            parts.hour ?? 0, parts.minute ?? 0, parts.second ?? 0,
            (millis + 1000) % 1000, sign, absOffset / 3600, (absOffset % 3600) / 60
        )
    }

    /// 文件名里的日期 `YYYY-MM-DD`（本地日期）。
    public static func dayStamp(_ date: Date, timeZone: TimeZone = .current) -> String {
        let parts = components(date, timeZone: timeZone)
        return String(format: "%04d-%02d-%02d", parts.year ?? 0, parts.month ?? 0, parts.day ?? 0)
    }

    static func components(_ date: Date, timeZone: TimeZone) -> DateComponents {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = timeZone
        return calendar.dateComponents([.year, .month, .day, .hour, .minute, .second], from: date)
    }

    /// 日志里的短 ID：保留原值（ID 不是隐私数据），空值写 `-`。
    public static func id(_ value: String?) -> String {
        let text = value?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        return text.isEmpty ? "-" : text
    }
}
