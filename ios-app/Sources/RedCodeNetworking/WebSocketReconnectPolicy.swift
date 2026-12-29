import Foundation

/// 实时连接重连退避：指数增长 + 抖动 + 上限，不设最大次数（多节点滚动发布/节点宕机时持续重连，016 FR-040）。
///
/// 第 n 次（从 1 开始）的基准延迟为 `min(initial × multiplier^(n-1), max)`，
/// 再乘以 `[1 - jitter, 1 + jitter]` 区间内的随机系数，结果不超过 `max`。
/// 默认 1 s 起、×2、上限 30 s、±20%：1, 2, 4, 8, 16, 30, 30… 秒。
public struct WebSocketReconnectPolicy: Equatable, Sendable {
    public let initialDelay: TimeInterval
    public let multiplier: Double
    public let maxDelay: TimeInterval
    /// 抖动比例（0～1），避免同一节点下线时大量客户端同时重连。
    public let jitter: Double

    public static let `default` = WebSocketReconnectPolicy()

    public init(
        initialDelay: TimeInterval = 1,
        multiplier: Double = 2,
        maxDelay: TimeInterval = 30,
        jitter: Double = 0.2
    ) {
        self.initialDelay = max(0, initialDelay)
        self.multiplier = max(1, multiplier)
        self.maxDelay = max(self.initialDelay, maxDelay)
        self.jitter = min(max(0, jitter), 1)
    }

    /// 第 `attempt` 次重连的基准延迟（秒，不含抖动）。
    public func baseDelay(attempt: Int) -> TimeInterval {
        let exponent = Double(max(1, attempt) - 1)
        // 指数很大时 pow 会溢出为 inf，min 仍取到上限。
        return min(initialDelay * pow(multiplier, exponent), maxDelay)
    }

    /// 第 `attempt` 次重连的延迟（纳秒）。`random` 取 `[0, 1)`，0.5 表示不抖动。
    public func delayNanoseconds(attempt: Int, random: Double) -> UInt64 {
        let unit = min(max(random, 0), 1)
        let factor = 1 + jitter * (unit * 2 - 1)
        let seconds = min(baseDelay(attempt: attempt) * factor, maxDelay)
        return UInt64((max(0, seconds) * 1_000_000_000).rounded())
    }
}

/// 应用层心跳（对齐 Android `RedCodeWebSocketClient`：每 30 s 发 `{"type":"ping"}`，
/// ping 后 10 s 内没有任何下行帧即判定连接静默失效，拆除并走断线重连）。
///
/// 只在已鉴权且前台时运行；`timeout` 为 0 表示只发 ping 不判超时，`interval` 为 0 表示关闭心跳。
public struct WebSocketHeartbeatPolicy: Equatable, Sendable {
    public let interval: TimeInterval
    public let timeout: TimeInterval

    public static let `default` = WebSocketHeartbeatPolicy(interval: 30, timeout: 10)
    public static let disabled = WebSocketHeartbeatPolicy(interval: 0, timeout: 0)

    public init(interval: TimeInterval, timeout: TimeInterval) {
        self.interval = max(0, interval)
        self.timeout = max(0, timeout)
    }

    public var isEnabled: Bool { interval > 0 }

    var intervalNanoseconds: UInt64 { UInt64((interval * 1_000_000_000).rounded()) }
    var timeoutNanoseconds: UInt64 { UInt64((timeout * 1_000_000_000).rounded()) }
}

/// 立即重连的触发源（诊断日志记录 `reason`）。
public enum WebSocketReconnectTrigger: String, Equatable, Sendable {
    /// 网络从不可用恢复为可用（`NWPathMonitor`）。
    case networkRestored = "network-restored"
    /// App 从后台回到前台。
    case foreground
}

/// 刷新访问令牌的结果：WebSocket 鉴权失败后由上层（AuthController）执行刷新。
public enum AccessTokenRefreshResult: Equatable, Sendable {
    /// 刷新成功，携带新的访问令牌。
    case refreshed(String)
    /// 刷新令牌无效/已撤销（HTTP 401/403）或本地没有刷新令牌：停止重连并回到登录。
    case rejected
    /// 暂时失败（离线、超时、5xx）：按退避稍后重试，不登出。
    case failed
}

/// 连接断开的分类，决定重连方式。
public enum WebSocketDisconnectKind: Equatable, Sendable {
    /// 服务端优雅停机/重启（1001 Going Away、1012 Service Restart、1013 Try Again Later）：立即重连。
    case serverRestart(code: Int)
    /// 握手被拒（HTTP 401/403）：走刷新令牌流程。
    case authenticationRejected
    /// 握手被拒（HTTP 426）：客户端版本过低，停止重连等待升级。
    case upgradeRequired
    /// 其它网络错误或关闭：按退避重连。
    case other
}

/// 传输层断开时携带关闭码与握手 HTTP 状态（取不到时为 nil）。
public struct WebSocketClosedError: Error, Equatable, LocalizedError, Sendable {
    public let closeCode: Int?
    public let httpStatus: Int?
    public let message: String

    public init(closeCode: Int?, httpStatus: Int?, message: String) {
        self.closeCode = closeCode
        self.httpStatus = httpStatus
        self.message = message
    }

    public var errorDescription: String? { message }
}

public enum WebSocketDisconnectClassifier {
    /// 可立即重连的服务端关闭码。
    public static let serverRestartCloseCodes: Set<Int> = [1001, 1012, 1013]

    public static func classify(_ error: Error) -> WebSocketDisconnectKind {
        if let failure = error as? NetworkFailure {
            switch failure.kind {
            case .upgradeRequired: return .upgradeRequired
            case .unauthorized, .forbidden: return .authenticationRejected
            default: return .other
            }
        }
        guard let closed = error as? WebSocketClosedError else {
            return .other
        }
        if let status = closed.httpStatus {
            if status == NetworkFailure.upgradeRequiredStatusCode { return .upgradeRequired }
            if status == 401 || status == 403 { return .authenticationRejected }
        }
        if let code = closed.closeCode, serverRestartCloseCodes.contains(code) {
            return .serverRestart(code: code)
        }
        return .other
    }

    /// 服务端 `error` 事件是否表示鉴权失败：`auth` 被拒（`unauthorized`）或设备被撤销。
    public static func isAuthenticationError(message: String?) -> Bool {
        guard let message = message?.trimmingCharacters(in: .whitespacesAndNewlines), !message.isEmpty else {
            return false
        }
        if message.lowercased() == "unauthorized" { return true }
        return message.contains("设备已被撤销")
    }
}
