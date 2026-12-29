import Foundation
import RedCodeCore
import RedCodeNetworking

/// 崩溃落盘与上报的策略核心（无平台依赖，可单测）：
/// - 入队：脱敏 + 截断；同指纹 24 小时内已上报或已在队列中则丢弃；
/// - 上报：匿名 `POST /api/client/crash-report`，2xx 删除；网络错误/5xx/429/408 保留重试；
///   其余 4xx（服务端永远无法接受）删除；每 24 小时最多上报 `maxUploadsPerWindow` 条。
public final class CrashReportService: @unchecked Sendable {
    public static let endpointPath = "/api/client/crash-report"
    public static let dedupWindow: TimeInterval = 24 * 3600
    public static let rateWindow: TimeInterval = 24 * 3600
    public static let defaultMaxUploadsPerWindow = 10
    /// MetricKit 诊断最晚在崩溃后约一天内送达；窗口内已有本地捕获的崩溃时，视为同一次崩溃。
    public static let metricKitPairingWindow: TimeInterval = 36 * 3600

    public struct UploadSummary: Equatable, Sendable {
        public var uploaded = 0
        public var droppedDuplicate = 0
        public var droppedRejected = 0
        public var kept = 0
        public var rateLimited = false
    }

    private let store: CrashFileStore
    private let transport: any HTTPTransport
    private let endpoint: URL
    private let maxUploadsPerWindow: Int
    private let now: @Sendable () -> Date
    private let uploadGate = UploadGate()

    public init(
        store: CrashFileStore,
        environment: RedCodeEnvironment,
        transport: any HTTPTransport = URLSessionHTTPTransport(),
        maxUploadsPerWindow: Int = CrashReportService.defaultMaxUploadsPerWindow,
        now: @escaping @Sendable () -> Date = { Date() }
    ) throws {
        self.store = store
        self.transport = transport
        self.endpoint = try APIEndpoint(method: .post, path: Self.endpointPath).url(in: environment)
        self.maxUploadsPerWindow = max(1, maxUploadsPerWindow)
        self.now = now
    }

    /// 脱敏、截断并落盘；返回是否实际入队（重复/近期已上报返回 false）。
    @discardableResult
    public func record(_ crash: PendingCrash) -> Bool {
        let current = now()
        var state = prunedState(store.loadState(), at: current)
        if state.reportedFingerprints[crash.fingerprint] != nil { return false }
        switch crash.source {
        case .metrickit:
            // 同一次崩溃已由本地处理器捕获：消耗一条配对记录，不重复上报。
            if !state.localCrashTimes.isEmpty {
                state.localCrashTimes.removeFirst()
                // 记入已处理指纹：MetricKit 的 pastDiagnosticPayloads 会在后续启动重复送达。
                state.reportedFingerprints[crash.fingerprint] = current
                store.saveState(state)
                return false
            }
        case .exception, .signal:
            state.localCrashTimes.append(current)
            store.saveState(state)
        }
        var sanitized = crash
        sanitized.record = CrashRedactor.redact(crash.record).clamped()
        return store.enqueue(sanitized, now: current)
    }

    /// 遍历待上报目录逐条上报。同一时刻只允许一个上报流程。
    @discardableResult
    public func uploadPending() async -> UploadSummary {
        guard uploadGate.begin() else { return UploadSummary() }
        defer { uploadGate.end() }
        var summary = UploadSummary()
        var state = prunedState(store.loadState(), at: now())
        defer { store.saveState(state) }

        let entries = store.pendingEntries()
        for (index, entry) in entries.enumerated() {
            if state.reportedFingerprints[entry.crash.fingerprint] != nil {
                store.remove(entry.url)
                summary.droppedDuplicate += 1
                continue
            }
            if state.uploadTimes.count >= maxUploadsPerWindow {
                summary.rateLimited = true
                summary.kept += 1
                continue
            }
            switch await send(entry.crash.record) {
            case .accepted:
                store.remove(entry.url)
                let timestamp = now()
                state.reportedFingerprints[entry.crash.fingerprint] = timestamp
                state.uploadTimes.append(timestamp)
                summary.uploaded += 1
            case .rejected:
                store.remove(entry.url)
                summary.droppedRejected += 1
            case .retryLater:
                // 网络/服务端暂时不可用：保留并结束本轮，避免连续打服务器。
                summary.kept += entries.count - index
                return summary
            }
        }
        return summary
    }

    private enum SendOutcome {
        case accepted, rejected, retryLater
    }

    private func send(_ record: CrashRecord) async -> SendOutcome {
        let sanitized = CrashRedactor.redact(record).clamped()
        guard let body = try? JSONEncoder().encode(sanitized) else { return .rejected }
        var request = URLRequest(url: endpoint, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 15)
        request.httpMethod = "POST"
        request.httpBody = body
        request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        request.setValue("application/json", forHTTPHeaderField: "Accept")
        ClientVersionInfo.current.apply(to: &request)
        do {
            let (_, response) = try await transport.data(for: request)
            switch response.statusCode {
            case 200...299: return .accepted
            case 408, 429: return .retryLater
            case 400...499: return .rejected
            default: return .retryLater
            }
        } catch {
            return .retryLater
        }
    }

    private func prunedState(_ state: CrashFileStore.State, at date: Date) -> CrashFileStore.State {
        var copy = state
        copy.reportedFingerprints = copy.reportedFingerprints.filter { date.timeIntervalSince($0.value) < Self.dedupWindow }
        copy.uploadTimes = copy.uploadTimes.filter { date.timeIntervalSince($0) < Self.rateWindow }
        copy.localCrashTimes = copy.localCrashTimes.filter { date.timeIntervalSince($0) < Self.metricKitPairingWindow }
        return copy
    }
}

private final class UploadGate: @unchecked Sendable {
    private let lock = NSLock()
    private var active = false

    func begin() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        if active { return false }
        active = true
        return true
    }

    func end() {
        lock.lock()
        defer { lock.unlock() }
        active = false
    }
}
