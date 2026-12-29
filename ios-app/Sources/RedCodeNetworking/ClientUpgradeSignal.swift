import Foundation

/// “服务端要求升级客户端”的进程内信号（011 FR-052 / T031）。
///
/// 服务端启用 `min_supported_build.<platform>` 后，构建号过低的请求返回 HTTP 426 / `code = 42601`
/// （WebSocket 握手同样 426）。各业务接口各自持有 `APIClient`，没有统一的错误出口，因此由 `APIClient`
/// 与 WebSocket 传输层在识别到升级错误时 `raise()`，更新控制器订阅后显示强制更新阻断页。
/// 线程安全；回调在触发线程同步调用，订阅方自行切回主线程。
public final class ClientUpgradeSignal: @unchecked Sendable {
    public static let shared = ClientUpgradeSignal()

    private let lock = NSLock()
    private var raised = false
    private var observers: [UUID: @Sendable () -> Void] = [:]

    public init() {}

    /// 是否已收到过升级要求（`reset()` 之前一直为 true）。
    public var isRaised: Bool {
        lock.lock()
        defer { lock.unlock() }
        return raised
    }

    /// 记录升级要求并通知所有订阅方（每次都会通知，订阅方自行去重）。
    public func raise() {
        lock.lock()
        raised = true
        let handlers = Array(observers.values)
        lock.unlock()
        handlers.forEach { $0() }
    }

    /// 清除已记录的升级要求（重新检查确认没有可更新版本时调用；下一次 426 会再次触发）。
    public func reset() {
        lock.lock()
        raised = false
        lock.unlock()
    }

    /// 订阅；返回的标识用于 `removeObserver`。
    @discardableResult
    public func observe(_ handler: @escaping @Sendable () -> Void) -> UUID {
        let id = UUID()
        lock.lock()
        observers[id] = handler
        lock.unlock()
        return id
    }

    public func removeObserver(_ id: UUID) {
        lock.lock()
        observers[id] = nil
        lock.unlock()
    }
}
