import Foundation

/// 直传（对象存储）超时策略，对应 Android `UploadTimeouts`：
/// 不设 30s 整体限制；连接 15s、“无进展” 75s（字节有进展即重置）、总时长兜底 10 分钟。
public struct UploadTimeouts: Equatable, Sendable {
    public var connect: TimeInterval
    public var noProgress: TimeInterval
    public var total: TimeInterval

    public init(connect: TimeInterval = 15, noProgress: TimeInterval = 75, total: TimeInterval = 600) {
        self.connect = connect
        self.noProgress = noProgress
        self.total = total
    }

    public static let `default` = UploadTimeouts()
}

/// 上传字节进度。
public struct UploadProgress: Equatable, Sendable {
    public let sent: Int64
    public let total: Int64

    public init(sent: Int64, total: Int64) {
        self.sent = max(0, sent)
        self.total = max(0, total)
    }

    /// 0...1；总量未知时为 0。
    public var fraction: Double {
        guard total > 0 else { return 0 }
        return min(1, Double(sent) / Double(total))
    }
}

/// 无进展/总时长判定结果。
public enum UploadDeadlineVerdict: Equatable, Sendable {
    case running
    case stalled
    case totalExceeded
}

/// 无进展/总时长判定（纯函数，便于单测）。
public struct UploadDeadlinePolicy: Equatable, Sendable {
    public let timeouts: UploadTimeouts

    public init(timeouts: UploadTimeouts = .default) {
        self.timeouts = timeouts
    }

    /// 时间点均为同一单调时钟的秒数。总时长优先于无进展判定。
    public func evaluate(now: TimeInterval, startedAt: TimeInterval, lastProgressAt: TimeInterval) -> UploadDeadlineVerdict {
        if now - startedAt >= timeouts.total { return .totalExceeded }
        if now - lastProgressAt >= timeouts.noProgress { return .stalled }
        return .running
    }
}

/// 可报告上传进度的直传传输层。
public protocol ProgressUploadTransport: HTTPTransport {
    func upload(
        for request: URLRequest,
        body: Data,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws -> (Data, HTTPURLResponse)
}

/// 可从本地文件流式上传的直传传输层（URLSession 从磁盘读取，内存占用与文件大小无关）。
public protocol FileUploadTransport: HTTPTransport {
    func upload(
        for request: URLRequest,
        fromFile fileURL: URL,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws -> (Data, HTTPURLResponse)
}

/// 直传专用传输：用“无进展超时 + 总时长兜底”替代固定整体超时；
/// 外层 Task 取消会立即中止上传（URLSession 抛 `.cancelled`，映射为 `NetworkFailure.cancelled`）。
/// 超时统一抛 `NetworkFailure(kind: .timeout)`，原文不直接展示给用户，由 UI 层本地化。
public struct StallAwareUploadTransport: ProgressUploadTransport, FileUploadTransport {
    private let timeouts: UploadTimeouts
    private let sharedSession: SharedUploadSession
    private let clock: @Sendable () -> TimeInterval
    private let pollInterval: TimeInterval

    public init(
        timeouts: UploadTimeouts = .default,
        configuration: URLSessionConfiguration? = nil,
        pollInterval: TimeInterval? = nil,
        clock: @escaping @Sendable () -> TimeInterval = { ProcessInfo.processInfo.systemUptime }
    ) {
        self.timeouts = timeouts
        let base = configuration ?? URLSessionConfiguration.ephemeral
        // URLSession 自身的超时只作兜底；真正的判定由 watchdog 完成。
        base.timeoutIntervalForRequest = timeouts.noProgress
        base.timeoutIntervalForResource = timeouts.total
        // 分片上传会连续发起很多请求：复用同一个 URLSession（连接/TLS 会话复用，避免每片冷启动握手与慢启动）。
        base.httpMaximumConnectionsPerHost = max(base.httpMaximumConnectionsPerHost, 6)
        self.sharedSession = SharedUploadSession(configuration: base)
        self.pollInterval = pollInterval ?? min(1, max(0.02, timeouts.noProgress / 4))
        self.clock = clock
    }

    public func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        try await run(request: request, body: nil, progress: nil)
    }

    public func upload(
        for request: URLRequest,
        body: Data,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws -> (Data, HTTPURLResponse) {
        try await run(request: request, body: body, progress: progress)
    }

    public func upload(
        for request: URLRequest,
        fromFile fileURL: URL,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws -> (Data, HTTPURLResponse) {
        try await run(request: request, body: nil, fileURL: fileURL, progress: progress)
    }

    private func run(
        request: URLRequest,
        body: Data?,
        fileURL: URL? = nil,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws -> (Data, HTTPURLResponse) {
        let session = sharedSession.session
        let policy = UploadDeadlinePolicy(timeouts: timeouts)
        let clock = self.clock
        let tracker = ProgressClock(now: clock())
        let verdict = VerdictBox()
        let delegate = ProgressDelegate { value in
            tracker.touch(now: clock())
            progress?(value)
        }
        let pollNanos = UInt64(pollInterval * 1_000_000_000)
        let work = Task<(Data, URLResponse), Error> {
            if let fileURL {
                return try await session.upload(for: request, fromFile: fileURL, delegate: delegate)
            }
            if let body {
                return try await session.upload(for: request, from: body, delegate: delegate)
            }
            return try await session.data(for: request, delegate: delegate)
        }
        let watchdog = Task {
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: pollNanos)
                if Task.isCancelled { return }
                let result = policy.evaluate(now: clock(), startedAt: tracker.startedAt, lastProgressAt: tracker.lastProgressAt)
                if result != .running {
                    verdict.set(result)
                    work.cancel()
                    return
                }
            }
        }
        defer { watchdog.cancel() }
        do {
            let (data, response) = try await withTaskCancellationHandler {
                try await work.value
            } onCancel: {
                work.cancel()
            }
            guard let http = response as? HTTPURLResponse else {
                throw NetworkFailure(kind: .invalidResponse, message: "响应不是 HTTPURLResponse")
            }
            return (data, http)
        } catch {
            if let reason = verdict.value {
                throw NetworkFailure(
                    kind: .timeout,
                    message: reason == .stalled ? "upload stalled without progress" : "upload exceeded total time limit"
                )
            }
            if Task.isCancelled {
                throw NetworkFailure(kind: .cancelled, message: "upload cancelled")
            }
            throw NetworkFailure.transport(error)
        }
    }
}

/// 传输层持有的共享 URLSession；传输层释放时让进行中的任务完成后失效。
private final class SharedUploadSession: @unchecked Sendable {
    let session: URLSession

    init(configuration: URLSessionConfiguration) {
        session = URLSession(configuration: configuration)
    }

    deinit { session.finishTasksAndInvalidate() }
}

private final class ProgressClock: @unchecked Sendable {
    private let lock = NSLock()
    let startedAt: TimeInterval
    private var last: TimeInterval

    init(now: TimeInterval) {
        startedAt = now
        last = now
    }

    var lastProgressAt: TimeInterval {
        lock.lock(); defer { lock.unlock() }
        return last
    }

    func touch(now: TimeInterval) {
        lock.lock(); defer { lock.unlock() }
        last = now
    }
}

private final class VerdictBox: @unchecked Sendable {
    private let lock = NSLock()
    private var stored: UploadDeadlineVerdict?

    var value: UploadDeadlineVerdict? {
        lock.lock(); defer { lock.unlock() }
        return stored
    }

    func set(_ verdict: UploadDeadlineVerdict) {
        lock.lock(); defer { lock.unlock() }
        stored = verdict
    }
}

private final class ProgressDelegate: NSObject, URLSessionTaskDelegate, @unchecked Sendable {
    private let onProgress: @Sendable (UploadProgress) -> Void

    init(onProgress: @escaping @Sendable (UploadProgress) -> Void) {
        self.onProgress = onProgress
    }

    func urlSession(
        _ session: URLSession,
        task: URLSessionTask,
        didSendBodyData bytesSent: Int64,
        totalBytesSent: Int64,
        totalBytesExpectedToSend: Int64
    ) {
        onProgress(UploadProgress(sent: totalBytesSent, total: totalBytesExpectedToSend))
    }
}
