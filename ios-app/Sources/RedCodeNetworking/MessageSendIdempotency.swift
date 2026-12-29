import CryptoKit
import Foundation

/// 明文发消息 `POST /rooms/:room_id/messages` 的 `idempotency_key`（016 演练 P4）。
///
/// 每条待发消息只有一个键，直接由本地临时消息 ID 派生：本地 ID 随消息缓存持久化，
/// 所以手动重发、重连后补发、App 重启后从缓存恢复的待发记录都会得到同一个键。
public enum MessageSendIdempotency {
    /// 本地 ID 形如 `local-<时间戳>-<UUID>`：取末尾 UUID（小写）。
    /// 末尾不是 UUID（旧格式或其它来源）时按本地 ID 做确定性派生，同一 ID 永远得到同一键。
    public static func key(forLocalID localID: String) -> String {
        let trimmed = localID.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.count >= 36, let uuid = UUID(uuidString: String(trimmed.suffix(36))), uuid != nilUUID {
            return uuid.uuidString.lowercased()
        }
        return derivedUUID(from: trimmed).uuidString.lowercased()
    }

    private static let nilUUID = UUID(uuid: (0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0))

    /// SHA-256 取前 16 字节并按 RFC 9562 设置版本 8 / variant 位；结果不可能是 nil UUID。
    private static func derivedUUID(from localID: String) -> UUID {
        var bytes = Array(SHA256.hash(data: Data("redcode.send-idempotency:\(localID)".utf8)).prefix(16))
        bytes[6] = (bytes[6] & 0x0F) | 0x80
        bytes[8] = (bytes[8] & 0x3F) | 0x80
        return UUID(uuid: (
            bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7],
            bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]
        ))
    }
}

/// 单次发送内的自动重试：只针对“不知道服务端是否已落库”或明确可重试的失败，
/// 调用方须带同一个 `idempotency_key`，服务端重复请求返回首次那条消息。
public struct MessageSendRetryPolicy: Sendable {
    public typealias Sleeper = @Sendable (_ nanoseconds: UInt64) async throws -> Void

    /// 总尝试次数（含首次）。
    public let maxAttempts: Int
    /// 第一次重试前的等待；之后每次翻倍。
    public let initialDelayNanoseconds: UInt64
    /// 单次等待上限。
    public let maxDelayNanoseconds: UInt64
    private let sleeper: Sleeper

    public init(
        maxAttempts: Int = 3,
        initialDelayNanoseconds: UInt64 = 500_000_000,
        maxDelayNanoseconds: UInt64 = 4_000_000_000,
        sleeper: @escaping Sleeper = { try await Task.sleep(nanoseconds: $0) }
    ) {
        self.maxAttempts = max(1, maxAttempts)
        self.initialDelayNanoseconds = initialDelayNanoseconds
        self.maxDelayNanoseconds = max(initialDelayNanoseconds, maxDelayNanoseconds)
        self.sleeper = sleeper
    }

    public static let `default` = MessageSendRetryPolicy()
    /// 不重试（单测或调用方自己控制重试时使用）。
    public static let none = MessageSendRetryPolicy(maxAttempts: 1)

    /// 网络错误、超时、408/429/502/503/504 可重试；其余 4xx、500、解码失败、取消不重试。
    public static func isRetryable(_ error: Error) -> Bool {
        if error is CancellationError { return false }
        if let failure = error as? NetworkFailure {
            if let status = failure.statusCode {
                return [408, 429, 502, 503, 504].contains(status)
            }
            switch failure.kind {
            case .offline, .timeout, .unknown:
                return true
            case .cancelled, .unauthorized, .forbidden, .notFound, .server, .decoding, .invalidResponse, .upgradeRequired:
                return false
            }
        }
        if let urlError = error as? URLError {
            return urlError.code != .cancelled && urlError.code != .userCancelledAuthentication
        }
        return false
    }

    func delay(beforeRetry retry: Int) -> UInt64 {
        var delay = initialDelayNanoseconds
        for _ in 1..<max(1, retry) {
            let (doubled, overflow) = delay.multipliedReportingOverflow(by: 2)
            delay = overflow ? maxDelayNanoseconds : doubled
            if delay >= maxDelayNanoseconds { break }
        }
        return min(delay, maxDelayNanoseconds)
    }

    public func run<T>(
        isolation: isolated (any Actor)? = #isolation,
        _ operation: () async throws -> T
    ) async throws -> T {
        var attempt = 1
        while true {
            do {
                return try await operation()
            } catch {
                guard attempt < maxAttempts, Self.isRetryable(error) else { throw error }
                try Task.checkCancellation()
                try await sleeper(delay(beforeRetry: attempt))
                try Task.checkCancellation()
                attempt += 1
            }
        }
    }
}
