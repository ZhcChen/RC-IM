import Foundation

/// 目录里的一个日志文件及其日期/分段。
public struct LogFileEntry: Equatable, Sendable {
    public let url: URL
    /// 文件名里的本地日期 `YYYY-MM-DD`。
    public let day: String
    /// 0 是当天主文件，1 是轮转出的旧段。
    public let part: Int
    public let size: Int

    public var name: String { url.lastPathComponent }
}

/// 日志文件命名与目录遍历（与桌面端一致）：`chatly-YYYY-MM-DD.log`，单日超限轮转出的旧段为 `chatly-YYYY-MM-DD.1.log`。
public enum LogFiles {
    private static let namePattern = try! NSRegularExpression(
        pattern: #"^chatly-(\d{4}-\d{2}-\d{2})(?:\.(\d+))?\.log$"#
    )

    /// 当天主日志文件名。
    public static func fileName(for date: Date, timeZone: TimeZone = .current) -> String {
        "chatly-\(LogFormat.dayStamp(date, timeZone: timeZone)).log"
    }

    /// 解析文件名：不符合命名规则返回 nil。
    public static func parse(_ name: String) -> (day: String, part: Int)? {
        let range = NSRange(name.startIndex..., in: name)
        guard let match = namePattern.firstMatch(in: name, range: range),
              let dayRange = Range(match.range(at: 1), in: name) else { return nil }
        let part = Range(match.range(at: 2), in: name).flatMap { Int(name[$0]) } ?? 0
        return (String(name[dayRange]), part)
    }

    /// 列出目录里所有符合命名规则的日志文件，按日期、分段（旧段在前）排序。
    public static func list(in directory: URL, fileManager: FileManager = .default) -> [LogFileEntry] {
        guard let urls = try? fileManager.contentsOfDirectory(
            at: directory, includingPropertiesForKeys: [.fileSizeKey, .isRegularFileKey], options: [.skipsHiddenFiles]
        ) else { return [] }
        let entries: [LogFileEntry] = urls.compactMap { url in
            guard let parsed = parse(url.lastPathComponent) else { return nil }
            let values = try? url.resourceValues(forKeys: [.fileSizeKey, .isRegularFileKey])
            guard values?.isRegularFile ?? true else { return nil }
            return LogFileEntry(url: url, day: parsed.day, part: parsed.part, size: values?.fileSize ?? 0)
        }
        // 同一天：旧段（.1）在前，主文件（part 0）在后，导出时按时间顺序排列。
        return entries.sorted { lhs, rhs in
            lhs.day != rhs.day ? lhs.day < rhs.day : lhs.part > rhs.part
        }
    }

    /// 与 `day` 相差 `offset` 天的本地日期串（`offset` 为负表示更早）。
    public static func day(_ date: Date, offset: Int, timeZone: TimeZone = .current) -> String {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = timeZone
        let start = calendar.startOfDay(for: date)
        // 正午换算，避免夏令时切换日出现 23/25 小时。
        let noon = calendar.date(byAdding: .hour, value: 12, to: start) ?? start
        let shifted = calendar.date(byAdding: .day, value: offset, to: noon) ?? noon
        return LogFormat.dayStamp(shifted, timeZone: timeZone)
    }
}

/// 按天滚动、异步串行写入的本地日志文件（与桌面端 `FileLogSink` 同一套规则）。
///
/// - `write` 只进内存缓冲（串行队列），`flushInterval` 或缓冲行数到达 `flushThreshold` 时批量追加，不阻塞调用方；
/// - 单日主文件超过 `maxFileBytes` 时轮转为 `.1`（覆盖旧的 `.1`），所以单日最多约 2 倍上限；
/// - 打开时清理：超过 `retentionDays` 天的文件删除；总量超过 `maxTotalBytes` 从最旧的删起（当天主文件不删）；
/// - 磁盘写失败只丢日志、不抛出；缓冲超过 `maxBufferedLines` 丢最旧的并记一条丢弃数。
public final class FileLogSink: LogSink, @unchecked Sendable {
    public let directory: URL
    public let maxFileBytes: Int
    public let retentionDays: Int
    public let maxTotalBytes: Int
    public let flushInterval: TimeInterval
    public let flushThreshold: Int
    public let maxBufferedLines: Int

    private let clock: @Sendable () -> Date
    private let timeZone: TimeZone
    private let fileManager = FileManager.default
    private let queue = DispatchQueue(label: "com.redcode.im.log-sink", qos: .utility)
    /// 以下状态只在 `queue` 上读写。
    private var buffer: [LogRecord] = []
    private var dropped = 0
    private var flushScheduled = false
    private var closed = false

    public init(
        directory: URL,
        clock: @escaping @Sendable () -> Date = { Date() },
        timeZone: TimeZone = .current,
        maxFileBytes: Int = 10 * 1024 * 1024,
        retentionDays: Int = 30,
        maxTotalBytes: Int = 200 * 1024 * 1024,
        flushInterval: TimeInterval = 1,
        flushThreshold: Int = 200,
        maxBufferedLines: Int = 20_000
    ) {
        self.directory = directory
        self.clock = clock
        self.timeZone = timeZone
        self.maxFileBytes = maxFileBytes
        self.retentionDays = retentionDays
        self.maxTotalBytes = maxTotalBytes
        self.flushInterval = flushInterval
        self.flushThreshold = flushThreshold
        self.maxBufferedLines = maxBufferedLines
    }

    /// 创建目录（排除出 iCloud/iTunes 备份）并做一次过期清理。
    public static func open(
        directory: URL,
        clock: @escaping @Sendable () -> Date = { Date() },
        timeZone: TimeZone = .current,
        maxFileBytes: Int = 10 * 1024 * 1024,
        retentionDays: Int = 30,
        maxTotalBytes: Int = 200 * 1024 * 1024
    ) throws -> FileLogSink {
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        var url = directory
        var values = URLResourceValues()
        values.isExcludedFromBackup = true
        try? url.setResourceValues(values)
        let sink = FileLogSink(
            directory: directory,
            clock: clock,
            timeZone: timeZone,
            maxFileBytes: maxFileBytes,
            retentionDays: retentionDays,
            maxTotalBytes: maxTotalBytes
        )
        sink.queue.sync { sink.cleanupOnQueue() }
        return sink
    }

    public func write(_ record: LogRecord) {
        queue.async { [self] in
            guard !closed else { return }
            buffer.append(record)
            if buffer.count > maxBufferedLines {
                let overflow = buffer.count - maxBufferedLines
                buffer.removeFirst(overflow)
                dropped += overflow
            }
            if buffer.count >= flushThreshold {
                drainOnQueue()
            } else if !flushScheduled {
                flushScheduled = true
                queue.asyncAfter(deadline: .now() + flushInterval) { [self] in
                    flushScheduled = false
                    drainOnQueue()
                }
            }
        }
    }

    public func flush() async {
        await withCheckedContinuation { (continuation: CheckedContinuation<Void, Never>) in
            queue.async { [self] in
                drainOnQueue()
                continuation.resume()
            }
        }
    }

    public func flushSync() {
        queue.sync { drainOnQueue() }
    }

    /// 写完缓冲并停止接收。
    public func close() {
        queue.sync {
            drainOnQueue()
            closed = true
        }
    }

    /// 删除过期文件并把总量压到上限以内（测试与启动时调用）。
    public func cleanup() {
        queue.sync { cleanupOnQueue() }
    }

    // MARK: - 队列内

    private func drainOnQueue() {
        guard !buffer.isEmpty || dropped > 0 else { return }
        var batch = buffer
        buffer.removeAll(keepingCapacity: true)
        if dropped > 0 {
            batch.append(LogRecord(
                time: clock(),
                level: .warn,
                tag: "log",
                message: "dropped \(dropped) log lines (buffer overflow or write error)"
            ))
            dropped = 0
        }
        // 按目标文件分组，保持组内顺序。
        var order: [String] = []
        var grouped: [String: String] = [:]
        for record in batch {
            let name = LogFiles.fileName(for: record.time, timeZone: timeZone)
            if grouped[name] == nil { order.append(name) }
            grouped[name, default: ""] += LogFormat.line(record, timeZone: timeZone) + "\n"
        }
        for name in order {
            guard let text = grouped[name] else { continue }
            do {
                try append(text, to: name)
            } catch {
                dropped += text.reduce(0) { $1 == "\n" ? $0 + 1 : $0 }
            }
        }
    }

    private func append(_ text: String, to fileName: String) throws {
        let data = Data(text.utf8)
        if !fileManager.fileExists(atPath: directory.path) {
            try fileManager.createDirectory(at: directory, withIntermediateDirectories: true)
        }
        let url = directory.appendingPathComponent(fileName)
        let size = (try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0
        if size > 0, size + data.count > maxFileBytes {
            try rotate(url)
            // 轮转后检查总量，避免一天内反复轮转把总量撑爆。
            enforceTotal()
        }
        if !fileManager.fileExists(atPath: url.path) {
            guard fileManager.createFile(atPath: url.path, contents: nil) else {
                throw CocoaError(.fileWriteUnknown)
            }
        }
        let handle = try FileHandle(forWritingTo: url)
        defer { try? handle.close() }
        try handle.seekToEnd()
        try handle.write(contentsOf: data)
    }

    private func rotate(_ url: URL) throws {
        let rotated = url.deletingPathExtension().appendingPathExtension("1").appendingPathExtension("log")
        if fileManager.fileExists(atPath: rotated.path) {
            try fileManager.removeItem(at: rotated)
        }
        try fileManager.moveItem(at: url, to: rotated)
    }

    private func cleanupOnQueue() {
        let oldest = LogFiles.day(clock(), offset: -(retentionDays - 1), timeZone: timeZone)
        for entry in LogFiles.list(in: directory) where entry.day < oldest {
            try? fileManager.removeItem(at: entry.url)
        }
        enforceTotal()
    }

    private func enforceTotal() {
        let entries = LogFiles.list(in: directory)
        var total = entries.reduce(0) { $0 + $1.size }
        guard total > maxTotalBytes else { return }
        let todayMain = LogFiles.fileName(for: clock(), timeZone: timeZone)
        for entry in entries {
            if total <= maxTotalBytes { break }
            if entry.name == todayMain { continue }
            if (try? fileManager.removeItem(at: entry.url)) != nil {
                total -= entry.size
            }
        }
    }
}
