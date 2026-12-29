import Foundation

/// 一次网络请求的结果记录（网络诊断页的数据来源）。
/// 只含时间、方法、主机、脱敏路径、状态码/错误类别与耗时；绝不含请求/响应体、Authorization 或 query 值。
public struct NetworkRequestRecord: Equatable, Sendable {
    public let time: Date
    public let method: String
    public let host: String
    /// 已脱敏：query 只保留参数名，疑似令牌的路径段替换为 `[id]`。
    public let path: String
    public let statusCode: Int?
    /// 失败类别（`NetworkFailureKind.rawValue`），成功时为 nil。
    public let failureCategory: String?
    public let durationMs: Int

    public init(
        time: Date,
        method: String,
        host: String,
        path: String,
        statusCode: Int?,
        failureCategory: String?,
        durationMs: Int
    ) {
        self.time = time
        self.method = method
        self.host = host
        self.path = path
        self.statusCode = statusCode
        self.failureCategory = failureCategory
        self.durationMs = durationMs
    }

    public var succeeded: Bool { failureCategory == nil }
}

/// 请求 URL 脱敏：丢弃 query 值（保留参数名）与 userinfo，掩盖疑似令牌/签名的长路径段。
public enum NetworkRequestSanitizer {
    /// 路径段长度达到该值且只含 token 字符时视为敏感标识（令牌、签名、UUID）。
    static let opaqueSegmentLength = 20

    public static func hostAndPath(of url: URL) -> (host: String, path: String) {
        let components = URLComponents(url: url, resolvingAgainstBaseURL: false)
        var host = components?.host ?? "?"
        if let port = components?.port { host += ":\(port)" }
        let segments = (components?.percentEncodedPath ?? "")
            .split(separator: "/", omittingEmptySubsequences: true)
            .map { sanitizeSegment(String($0)) }
        var path = "/" + segments.joined(separator: "/")
        if let items = components?.queryItems, !items.isEmpty {
            path += "?" + items.map(\.name).joined(separator: "&")
        }
        return (host, path)
    }

    static func sanitizeSegment(_ segment: String) -> String {
        guard segment.count >= opaqueSegmentLength else { return segment }
        let allowed = CharacterSet(charactersIn: "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.~%=")
        let isTokenLike = segment.unicodeScalars.allSatisfy { allowed.contains($0) }
        return isTokenLike ? "[id]" : segment
    }
}

/// 最近请求的进程内环形缓冲（线程安全）。生产使用 `shared`，测试各自构造。
public final class NetworkRequestLog: @unchecked Sendable {
    public static let defaultCapacity = 40
    public static let shared = NetworkRequestLog()

    public let capacity: Int
    private let lock = NSLock()
    private let now: @Sendable () -> Date
    private var records: [NetworkRequestRecord] = []

    public init(capacity: Int = NetworkRequestLog.defaultCapacity, now: @escaping @Sendable () -> Date = { Date() }) {
        self.capacity = max(1, capacity)
        self.now = now
    }

    public func record(
        method: String,
        url: URL,
        statusCode: Int?,
        failureCategory: String?,
        durationMs: Int
    ) {
        let (host, path) = NetworkRequestSanitizer.hostAndPath(of: url)
        append(
            NetworkRequestRecord(
                time: now(),
                method: method.uppercased(),
                host: host,
                path: path,
                statusCode: statusCode,
                failureCategory: failureCategory,
                durationMs: max(0, durationMs)
            )
        )
    }

    public func append(_ record: NetworkRequestRecord) {
        lock.lock()
        defer { lock.unlock() }
        records.append(record)
        if records.count > capacity {
            records.removeFirst(records.count - capacity)
        }
    }

    /// 旧 -> 新。
    public func snapshot() -> [NetworkRequestRecord] {
        lock.lock()
        defer { lock.unlock() }
        return records
    }

    public func clear() {
        lock.lock()
        defer { lock.unlock() }
        records.removeAll()
    }
}
