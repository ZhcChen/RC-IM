import CryptoKit
import Foundation

// MARK: - 后端抽象

/// 分片上传所需的服务端/对象存储操作；`MediaAPIClient` 提供真实实现，测试注入假实现。
public protocol MultipartUploadBackend: Sendable {
    func initiateMultipart(
        roomID: String,
        partType: MediaPartType,
        metadata: MediaUploadMetadata,
        token: String
    ) async throws -> MultipartInitiateResult
    func multipartSession(sessionID: String, token: String) async throws -> MultipartSessionSnapshot
    func multipartPartSignature(sessionID: String, partNumber: Int, token: String) async throws -> DirectUploadSignature
    /// 向对象存储 PUT 单个分片，返回响应头里的 ETag。
    func uploadMultipartPart(
        data: Data,
        using signature: DirectUploadSignature,
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws -> String
    func commitMultipartPart(sessionID: String, partNumber: Int, etag: String, token: String) async throws
    func completeMultipart(sessionID: String, parts: [MultipartCompletedPart], token: String) async throws
    func abortMultipart(sessionID: String, token: String) async throws
}

// MARK: - 续传记录

/// 本地持久化的续传记录：进程被杀后凭它去服务端取回会话与已确认分片。
public struct MultipartResumeRecord: Codable, Equatable, Sendable {
    public var sessionID: String
    public var key: String
    public var fileSize: Int64
    public var partSize: Int64
    public var totalParts: Int

    public init(sessionID: String, key: String, fileSize: Int64, partSize: Int64, totalParts: Int) {
        self.sessionID = sessionID
        self.key = key
        self.fileSize = fileSize
        self.partSize = partSize
        self.totalParts = totalParts
    }
}

public protocol MultipartResumeStoring: Sendable {
    func load(id: String) -> MultipartResumeRecord?
    func save(_ record: MultipartResumeRecord, id: String)
    func remove(id: String)
}

/// 续传记录标识：账号 + 会话 + 内容指纹（优先 SHA-256）+ 大小，换文件/换房间不会误用旧会话。
public enum MultipartResumeID {
    public static func make(accountID: String, roomID: String, metadata: MediaUploadMetadata) -> String {
        let fingerprint = metadata.hashValue ?? metadata.fileName
        let raw = "\(accountID)|\(roomID)|\(fingerprint)|\(metadata.fileSize)"
        return SHA256.hash(data: Data(raw.utf8)).prefix(16).map { String(format: "%02x", $0) }.joined()
    }
}

/// 磁盘续传存储（每条记录一个小 JSON，放 Caches）。
public struct FileMultipartResumeStore: MultipartResumeStoring {
    public let directory: URL

    public init(directory: URL? = nil) {
        self.directory = directory ?? FileManager.default
            .urls(for: .cachesDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("redcode-multipart-resume", isDirectory: true)
    }

    public func load(id: String) -> MultipartResumeRecord? {
        guard let data = try? Data(contentsOf: url(id)) else { return nil }
        return try? JSONDecoder().decode(MultipartResumeRecord.self, from: data)
    }

    public func save(_ record: MultipartResumeRecord, id: String) {
        try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        if let data = try? JSONEncoder().encode(record) {
            try? data.write(to: url(id), options: .atomic)
        }
    }

    public func remove(id: String) {
        try? FileManager.default.removeItem(at: url(id))
    }

    private func url(_ id: String) -> URL {
        directory.appendingPathComponent("\(id).json")
    }
}

/// 内存续传存储（测试、不需要跨进程续传的场景）。
public final class InMemoryMultipartResumeStore: MultipartResumeStoring, @unchecked Sendable {
    private let lock = NSLock()
    private var records: [String: MultipartResumeRecord] = [:]

    public init() {}

    public func load(id: String) -> MultipartResumeRecord? {
        lock.lock(); defer { lock.unlock() }
        return records[id]
    }

    public func save(_ record: MultipartResumeRecord, id: String) {
        lock.lock(); defer { lock.unlock() }
        records[id] = record
    }

    public func remove(id: String) {
        lock.lock(); defer { lock.unlock() }
        records[id] = nil
    }
}

// MARK: - 配置、结果、错误

public struct MultipartUploadConfiguration: Equatable, Sendable {
    /// 大于该字节数才走分片（单次 PUT 对更小的文件更省往返）。
    public var thresholdBytes: Int64
    /// 同时在传的分片数。
    public var concurrency: Int
    /// 每个分片失败后的最大重试次数（不含首次）。
    public var maxRetries: Int
    public var baseBackoff: TimeInterval
    public var maxBackoff: TimeInterval
    /// 单个分片读入内存的硬上限；服务端 part_size 超过它直接拒绝，保证内存可控。
    public var maxPartBytes: Int64
    /// 进度回调最小间隔（秒），约 12 次/秒。
    public var progressInterval: TimeInterval

    public init(
        thresholdBytes: Int64 = 8 * 1_048_576,
        concurrency: Int = 3,
        maxRetries: Int = 3,
        baseBackoff: TimeInterval = 0.6,
        maxBackoff: TimeInterval = 8,
        maxPartBytes: Int64 = 32 * 1_048_576,
        progressInterval: TimeInterval = 0.08
    ) {
        self.thresholdBytes = thresholdBytes
        self.concurrency = max(1, concurrency)
        self.maxRetries = max(0, maxRetries)
        self.baseBackoff = baseBackoff
        self.maxBackoff = maxBackoff
        self.maxPartBytes = maxPartBytes
        self.progressInterval = progressInterval
    }

    public static let `default` = MultipartUploadConfiguration()
}

public enum MultipartUploadOutcome: Equatable, Sendable {
    /// 分片已合并完成，调用方继续 attachments/commit。
    case uploaded(key: String)
    /// 服务端 hash 去重命中：直接复用对象，无需上传。
    case deduplicated(key: String)

    public var key: String {
        switch self {
        case .uploaded(let key), .deduplicated(let key): key
        }
    }
}

public enum MultipartUploadError: Error, Equatable, Sendable {
    /// 服务端不支持分片（接口缺失）：调用方回退到单次 PUT。
    case unsupported
    /// 服务端给出的 part_size 超出客户端内存上限或与文件不匹配。
    case invalidPlan(String)
    /// 本地文件读取失败/被截断。
    case fileUnreadable(String)
    case missingETag
}

// MARK: - 进度：单调 + 节流

/// 把“已确认分片 + 在途分片已发送字节”汇总为单调不减的总进度。
final class MultipartProgressLedger: @unchecked Sendable {
    private let lock = NSLock()
    private let total: Int64
    private var confirmed: [Int: Int64] = [:]
    private var inFlight: [Int: Int64] = [:]
    private var highWater: Int64 = 0

    init(total: Int64) { self.total = total }

    /// 返回新的单调总字节；总量未变时返回 nil。
    func confirm(part: Int, bytes: Int64) -> Int64? {
        lock.lock(); defer { lock.unlock() }
        confirmed[part] = bytes
        inFlight[part] = nil
        return advance()
    }

    func update(part: Int, sent: Int64) -> Int64? {
        lock.lock(); defer { lock.unlock() }
        guard confirmed[part] == nil else { return nil }
        inFlight[part] = max(inFlight[part] ?? 0, sent)
        return advance()
    }

    /// 分片失败重试：在途字节归零，但已展示的进度不回退。
    func reset(part: Int) {
        lock.lock(); defer { lock.unlock() }
        inFlight[part] = nil
    }

    private func advance() -> Int64? {
        let sum = min(total, confirmed.values.reduce(0, +) + inFlight.values.reduce(0, +))
        guard sum > highWater else { return nil }
        highWater = sum
        return sum
    }
}

/// 进度节流：两次回调至少间隔 `interval`；到达 100% 或 `flush` 时必定放行。线程安全。
///
/// 并发分片的进度来自多个线程：值在账本锁内按单调顺序算出，但离开锁后到达这里的先后不确定
/// （例如 41943163 先于 37748859 到达）。因此判定与投递在同一把锁内串行完成，
/// 落后于已投递值的报告直接丢弃，保证 `sink` 看到的 `sent` 单调不减。
public final class UploadProgressThrottle: @unchecked Sendable {
    private let interval: TimeInterval
    private let clock: @Sendable () -> TimeInterval
    private let sink: @Sendable (UploadProgress) -> Void
    /// 递归锁：`sink` 在锁内调用以保证投递顺序；同线程内 `sink` 再次 report 不会死锁。
    private let lock = NSRecursiveLock()
    private var lastEmit: TimeInterval?
    private var pending: UploadProgress?
    private var delivered: UploadProgress?

    public init(
        interval: TimeInterval = 0.08,
        clock: @escaping @Sendable () -> TimeInterval = { ProcessInfo.processInfo.systemUptime },
        sink: @escaping @Sendable (UploadProgress) -> Void
    ) {
        self.interval = interval
        self.clock = clock
        self.sink = sink
    }

    public func report(_ progress: UploadProgress) {
        lock.lock(); defer { lock.unlock() }
        if Self.isBehind(progress, delivered) { return }
        let now = clock()
        let isFinal = progress.total > 0 && progress.sent >= progress.total
        if !isFinal, let lastEmit, now - lastEmit < interval {
            if !Self.isBehind(progress, pending) { pending = progress }
            return
        }
        lastEmit = now
        pending = nil
        delivered = progress
        sink(progress)
    }

    /// 放行被节流压住的最后一次进度。
    public func flush() {
        lock.lock(); defer { lock.unlock() }
        guard let value = pending else { return }
        pending = nil
        if Self.isBehind(value, delivered) { return }
        lastEmit = clock()
        delivered = value
        sink(value)
    }

    /// 同一传输（总量相同）内比参照值小即为落后；总量变化视为新的传输，不比较。
    private static func isBehind(_ progress: UploadProgress, _ reference: UploadProgress?) -> Bool {
        guard let reference, reference.total == progress.total else { return false }
        return progress.sent < reference.sent
    }
}

// MARK: - 读片

/// 按偏移从文件读取一片（≤ length），不把整个文件读入内存。
public enum MultipartFilePartReader {
    public static func read(fileURL: URL, offset: Int64, length: Int) throws -> Data {
        let handle = try FileHandle(forReadingFrom: fileURL)
        defer { try? handle.close() }
        try handle.seek(toOffset: UInt64(offset))
        var data = Data()
        data.reserveCapacity(length)
        // 分块拼接，避免一次 read 返回超大临时缓冲。
        while data.count < length {
            let want = min(1_048_576, length - data.count)
            guard let chunk = try handle.read(upToCount: want), !chunk.isEmpty else { break }
            data.append(chunk)
        }
        guard data.count == length else {
            throw MultipartUploadError.fileUnreadable("expected \(length) bytes at \(offset), got \(data.count)")
        }
        return data
    }
}

// MARK: - 上传器

public struct MultipartUploadRequest: Sendable {
    public let accountID: String
    public let roomID: String
    public let partType: MediaPartType
    public let fileURL: URL
    public let metadata: MediaUploadMetadata
    public let token: String

    public init(
        accountID: String,
        roomID: String,
        partType: MediaPartType,
        fileURL: URL,
        metadata: MediaUploadMetadata,
        token: String
    ) {
        self.accountID = accountID
        self.roomID = roomID
        self.partType = partType
        self.fileURL = fileURL
        self.metadata = metadata
        self.token = token
    }
}

/// 分片上传状态机：initiate（或取回续传会话）→ 并发上传缺失分片（每片：签名→PUT→commit，失败指数退避重试，
/// 每次重试重新取签名以应对过期）→ complete。取消时 abort 并清除续传记录；其余失败保留会话供重试续传。
public struct MultipartUploader: Sendable {
    public typealias Sleeper = @Sendable (TimeInterval) async throws -> Void

    private let backend: any MultipartUploadBackend
    private let store: any MultipartResumeStoring
    private let configuration: MultipartUploadConfiguration
    private let sleeper: Sleeper
    private let readPart: @Sendable (URL, Int64, Int) throws -> Data
    private let clock: @Sendable () -> TimeInterval

    public init(
        backend: any MultipartUploadBackend,
        store: any MultipartResumeStoring = InMemoryMultipartResumeStore(),
        configuration: MultipartUploadConfiguration = .default,
        sleeper: @escaping Sleeper = { seconds in try await Task.sleep(nanoseconds: UInt64(max(0, seconds) * 1_000_000_000)) },
        readPart: @escaping @Sendable (URL, Int64, Int) throws -> Data = { try MultipartFilePartReader.read(fileURL: $0, offset: $1, length: $2) },
        clock: @escaping @Sendable () -> TimeInterval = { ProcessInfo.processInfo.systemUptime }
    ) {
        self.backend = backend
        self.store = store
        self.configuration = configuration
        self.sleeper = sleeper
        self.readPart = readPart
        self.clock = clock
    }

    public func shouldUseMultipart(fileSize: Int64) -> Bool {
        fileSize > configuration.thresholdBytes
    }

    /// - Parameter abortOnCancel: 被取消时是否 abort 服务端会话（用户主动取消=true；离开会话/后台回收=false，保留续传）。
    public func upload(
        _ request: MultipartUploadRequest,
        abortOnCancel: @escaping @Sendable () -> Bool = { true },
        progress: (@Sendable (UploadProgress) -> Void)?
    ) async throws -> MultipartUploadOutcome {
        let total = request.metadata.fileSize
        let throttle = progress.map { sink in
            UploadProgressThrottle(interval: configuration.progressInterval, clock: clock, sink: sink)
        }
        throttle?.report(UploadProgress(sent: 0, total: total))
        let resumeID = MultipartResumeID.make(accountID: request.accountID, roomID: request.roomID, metadata: request.metadata)

        let plan: Plan
        switch try await preparePlan(request: request, resumeID: resumeID) {
        case .deduplicated(let key):
            throttle?.report(UploadProgress(sent: total, total: total))
            throttle?.flush()
            return .deduplicated(key: key)
        case .plan(let prepared):
            plan = prepared
        }
        let ledger = MultipartProgressLedger(total: total)
        @Sendable func emit(_ sent: Int64?) {
            if let sent { throttle?.report(UploadProgress(sent: sent, total: total)) }
        }
        var etags = plan.knownETags
        // 续传：已确认分片一次性计入起点，进度直接跳到断点而不是逐片爬升。
        var resumed: Int64?
        for (number, _) in etags {
            resumed = ledger.confirm(part: number, bytes: plan.size(ofPart: number)) ?? resumed
        }
        emit(resumed)

        let missing = (1...plan.totalParts).filter { etags[$0] == nil }
        do {
            try await withThrowingTaskGroup(of: (Int, String).self) { group in
                var queue = missing[...]
                for _ in 0..<configuration.concurrency {
                    guard let number = queue.popFirst() else { break }
                    group.addTask {
                        (number, try await uploadPart(number, plan: plan, request: request, ledger: ledger, emit: { emit($0) }))
                    }
                }
                while let (number, etag) = try await group.next() {
                    etags[number] = etag
                    emit(ledger.confirm(part: number, bytes: plan.size(ofPart: number)))
                    if let next = queue.popFirst() {
                        group.addTask {
                            (next, try await uploadPart(next, plan: plan, request: request, ledger: ledger, emit: { emit($0) }))
                        }
                    }
                }
            }
            try Task.checkCancellation()
            try await complete(plan: plan, etags: etags, token: request.token)
        } catch {
            if isCancellation(error), abortOnCancel() {
                // 用户取消：中止服务端会话并丢弃续传记录（取消不可续传）。
                store.remove(id: resumeID)
                let backend = self.backend
                let sessionID = plan.sessionID
                let token = request.token
                Task.detached { try? await backend.abortMultipart(sessionID: sessionID, token: token) }
            }
            throw error
        }
        store.remove(id: resumeID)
        throttle?.report(UploadProgress(sent: total, total: total))
        throttle?.flush()
        return .uploaded(key: plan.key)
    }

    // MARK: 规划（initiate / 续传）

    private struct Plan {
        let sessionID: String
        let key: String
        let fileSize: Int64
        let partSize: Int64
        let totalParts: Int
        let knownETags: [Int: String]

        func range(ofPart number: Int) -> (offset: Int64, length: Int) {
            let offset = Int64(number - 1) * partSize
            return (offset, Int(min(partSize, fileSize - offset)))
        }

        func size(ofPart number: Int) -> Int64 { Int64(range(ofPart: number).length) }
    }

    private enum PlanResult {
        case plan(Plan)
        case deduplicated(String)
    }

    private func preparePlan(request: MultipartUploadRequest, resumeID: String) async throws -> PlanResult {
        let size = request.metadata.fileSize
        // 1) 续传：本地有记录且服务端会话仍在进行、规格一致 -> 取回已确认分片。
        if let record = store.load(id: resumeID), record.fileSize == size {
            if let snapshot = try? await backend.multipartSession(sessionID: record.sessionID, token: request.token),
               snapshot.isActive,
               snapshot.partSize == record.partSize,
               snapshot.totalParts == record.totalParts,
               snapshot.uploadedParts.keys.allSatisfy({ $0 >= 1 && $0 <= record.totalParts }) {
                return .plan(Plan(
                    sessionID: record.sessionID, key: record.key, fileSize: size,
                    partSize: record.partSize, totalParts: record.totalParts,
                    knownETags: snapshot.uploadedParts
                ))
            }
            store.remove(id: resumeID)
        }
        // 2) 新会话
        let initiated: MultipartInitiateResult
        do {
            initiated = try await backend.initiateMultipart(
                roomID: request.roomID, partType: request.partType, metadata: request.metadata, token: request.token
            )
        } catch let failure as NetworkFailure where [404, 405, 501].contains(failure.statusCode ?? 0) {
            throw MultipartUploadError.unsupported
        }
        guard let session = initiated.session else {
            return .deduplicated(initiated.key)
        }
        guard session.partSize > 0, session.partSize <= configuration.maxPartBytes else {
            throw MultipartUploadError.invalidPlan("part_size \(session.partSize) exceeds client limit \(configuration.maxPartBytes)")
        }
        let expectedParts = Int((size + session.partSize - 1) / session.partSize)
        guard session.totalParts == expectedParts else {
            throw MultipartUploadError.invalidPlan("total_parts \(session.totalParts) != \(expectedParts)")
        }
        store.save(
            MultipartResumeRecord(
                sessionID: session.sessionID, key: initiated.key, fileSize: size,
                partSize: session.partSize, totalParts: session.totalParts
            ),
            id: resumeID
        )
        return .plan(Plan(
            sessionID: session.sessionID, key: initiated.key, fileSize: size,
            partSize: session.partSize, totalParts: session.totalParts, knownETags: [:]
        ))
    }

    // MARK: 单片

    private func uploadPart(
        _ number: Int,
        plan: Plan,
        request: MultipartUploadRequest,
        ledger: MultipartProgressLedger,
        emit: @escaping @Sendable (Int64?) -> Void
    ) async throws -> String {
        let (offset, length) = plan.range(ofPart: number)
        var attempt = 0
        var signatureExpiredRetried = false
        while true {
            try Task.checkCancellation()
            do {
                // 每次尝试重新读片、重新取签名：既释放上一轮内存，也规避签名过期。
                let data = try readPart(request.fileURL, offset, length)
                let signature = try await backend.multipartPartSignature(
                    sessionID: plan.sessionID, partNumber: number, token: request.token
                )
                let etag = try await backend.uploadMultipartPart(data: data, using: signature) { sent in
                    emit(ledger.update(part: number, sent: min(sent.sent, Int64(length))))
                }
                guard !etag.isEmpty else { throw MultipartUploadError.missingETag }
                // commit 只为服务端记录进度以便续传；失败不影响本次 complete（本地持有 etag）。
                try? await commitWithRetry(plan: plan, number: number, etag: etag, token: request.token)
                return etag
            } catch {
                if isCancellation(error) { throw error }
                ledger.reset(part: number)
                // 签名过期（PUT 403）：立即重取签名重试一次，不计入退避次数。
                if let failure = error as? NetworkFailure, failure.statusCode == 403, !signatureExpiredRetried {
                    signatureExpiredRetried = true
                    continue
                }
                guard Self.isRetryable(error), attempt < configuration.maxRetries else { throw error }
                attempt += 1
                try await sleeper(backoff(attempt))
            }
        }
    }

    private func commitWithRetry(plan: Plan, number: Int, etag: String, token: String) async throws {
        var attempt = 0
        while true {
            do {
                try await backend.commitMultipartPart(sessionID: plan.sessionID, partNumber: number, etag: etag, token: token)
                return
            } catch {
                if isCancellation(error) { throw error }
                guard Self.isRetryable(error), attempt < configuration.maxRetries else { throw error }
                attempt += 1
                try await sleeper(backoff(attempt))
            }
        }
    }

    private func complete(plan: Plan, etags: [Int: String], token: String) async throws {
        let parts = (1...plan.totalParts).compactMap { number in
            etags[number].map { MultipartCompletedPart(partNumber: number, etag: $0) }
        }
        guard parts.count == plan.totalParts else {
            throw MultipartUploadError.invalidPlan("missing parts before complete")
        }
        var attempt = 0
        while true {
            try Task.checkCancellation()
            do {
                try await backend.completeMultipart(sessionID: plan.sessionID, parts: parts, token: token)
                return
            } catch {
                if isCancellation(error) { throw error }
                // 响应丢失后重试 complete 会因会话已结束报 400：以服务端会话状态为准（1=已完成）。
                if let snapshot = try? await backend.multipartSession(sessionID: plan.sessionID, token: token),
                   snapshot.status == 1 {
                    return
                }
                guard Self.isRetryable(error), attempt < configuration.maxRetries else { throw error }
                attempt += 1
                try await sleeper(backoff(attempt))
            }
        }
    }

    // MARK: 策略

    func backoff(_ attempt: Int) -> TimeInterval {
        min(configuration.maxBackoff, configuration.baseBackoff * pow(2, Double(attempt - 1)))
    }

    private func isCancellation(_ error: Error) -> Bool {
        if error is CancellationError || Task.isCancelled { return true }
        if let failure = error as? NetworkFailure { return failure.kind == .cancelled }
        if let urlError = error as? URLError { return urlError.code == .cancelled }
        return false
    }

    /// 网络类、超时、5xx、408/425/429 可重试；其余 4xx/解析错误/本地文件错误不重试。
    static func isRetryable(_ error: Error) -> Bool {
        if let failure = error as? NetworkFailure {
            switch failure.kind {
            case .offline, .timeout, .server: return true
            case .unknown: return failure.statusCode == nil || [408, 425, 429].contains(failure.statusCode ?? 0)
            case .cancelled, .unauthorized, .forbidden, .notFound, .decoding, .invalidResponse, .upgradeRequired: return false
            }
        }
        if let urlError = error as? URLError {
            return urlError.code != .cancelled
        }
        if let multipart = error as? MultipartUploadError {
            return multipart == .missingETag
        }
        return false
    }
}
