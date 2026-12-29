import Foundation

/// 崩溃待上报目录（`pending/*.json`）与上报状态（`state.json`）的落盘存储。
/// 写入用「临时文件 + 原子 rename」，进程中途被杀不留半截文件；所有失败静默降级，绝不抛给崩溃流程。
public final class CrashFileStore: @unchecked Sendable {
    /// 上报状态：近期已上报指纹的时间 + 近期上报时间序列（限流用）。
    struct State: Codable, Equatable {
        var reportedFingerprints: [String: Date] = [:]
        var uploadTimes: [Date] = []
        /// 本进程内 NSException/信号捕获的崩溃时间，用于抑制随后到达的同一次崩溃的 MetricKit 诊断。
        var localCrashTimes: [Date] = []
    }

    public let rootDirectory: URL
    private let fileManager: FileManager
    private let lock = NSLock()

    public init(rootDirectory: URL, fileManager: FileManager = .default) {
        self.rootDirectory = rootDirectory
        self.fileManager = fileManager
    }

    public static func defaultRoot(fileManager: FileManager = .default) -> URL {
        let base = (try? fileManager.url(
            for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true
        )) ?? fileManager.temporaryDirectory
        return base.appendingPathComponent("RedCodeCrash", isDirectory: true)
    }

    var pendingDirectory: URL { rootDirectory.appendingPathComponent("pending", isDirectory: true) }
    /// 信号处理器直接写入的原始转储文件（下次启动转换为待上报 JSON）。
    public var signalDumpURL: URL { rootDirectory.appendingPathComponent("signal.dump") }
    private var stateURL: URL { rootDirectory.appendingPathComponent("state.json") }

    // MARK: 待上报条目

    @discardableResult
    public func enqueue(_ crash: PendingCrash, now: Date = Date()) -> Bool {
        lock.lock()
        defer { lock.unlock() }
        do {
            try fileManager.createDirectory(at: pendingDirectory, withIntermediateDirectories: true)
        } catch {
            return false
        }
        // 同指纹已在队列中：不重复落盘。
        if loadEntriesLocked().contains(where: { $0.crash.fingerprint == crash.fingerprint }) {
            return false
        }
        let stamp = String(format: "%013ld", Int(now.timeIntervalSince1970 * 1000))
        let name = "\(stamp)-\(UUID().uuidString.prefix(8)).json"
        let target = pendingDirectory.appendingPathComponent(name)
        let temp = pendingDirectory.appendingPathComponent(name + ".tmp")
        do {
            let data = try JSONEncoder().encode(crash)
            try data.write(to: temp, options: .atomic)
            if fileManager.fileExists(atPath: target.path) { try fileManager.removeItem(at: target) }
            try fileManager.moveItem(at: temp, to: target)
        } catch {
            try? fileManager.removeItem(at: temp)
            return false
        }
        evictOldestLocked()
        return true
    }

    /// 旧 -> 新（按文件名里的毫秒时间戳）。无法解析的文件会被删除（服务端永远无法接受，保留只会永久重试）。
    public func pendingEntries() -> [(url: URL, crash: PendingCrash)] {
        lock.lock()
        defer { lock.unlock() }
        return loadEntriesLocked()
    }

    public func remove(_ url: URL) {
        lock.lock()
        defer { lock.unlock() }
        try? fileManager.removeItem(at: url)
    }

    private func loadEntriesLocked() -> [(url: URL, crash: PendingCrash)] {
        guard let urls = try? fileManager.contentsOfDirectory(at: pendingDirectory, includingPropertiesForKeys: nil) else {
            return []
        }
        return urls
            .filter { $0.pathExtension == "json" }
            .sorted { $0.lastPathComponent < $1.lastPathComponent }
            .compactMap { url in
                guard let data = try? Data(contentsOf: url) else { return nil }
                guard let crash = try? JSONDecoder().decode(PendingCrash.self, from: data) else {
                    try? fileManager.removeItem(at: url)
                    return nil
                }
                return (url, crash)
            }
    }

    private func evictOldestLocked() {
        let urls = ((try? fileManager.contentsOfDirectory(at: pendingDirectory, includingPropertiesForKeys: nil)) ?? [])
            .filter { $0.pathExtension == "json" }
            .sorted { $0.lastPathComponent < $1.lastPathComponent }
        guard urls.count > CrashLimits.maxPendingFiles else { return }
        urls.prefix(urls.count - CrashLimits.maxPendingFiles).forEach { try? fileManager.removeItem(at: $0) }
    }

    // MARK: 上报状态

    func loadState() -> State {
        lock.lock()
        defer { lock.unlock() }
        return loadStateLocked()
    }

    func saveState(_ state: State) {
        lock.lock()
        defer { lock.unlock() }
        try? fileManager.createDirectory(at: rootDirectory, withIntermediateDirectories: true)
        if let data = try? JSONEncoder().encode(state) {
            try? data.write(to: stateURL, options: .atomic)
        }
    }

    private func loadStateLocked() -> State {
        guard let data = try? Data(contentsOf: stateURL), let state = try? JSONDecoder().decode(State.self, from: data) else {
            return State()
        }
        return state
    }
}
