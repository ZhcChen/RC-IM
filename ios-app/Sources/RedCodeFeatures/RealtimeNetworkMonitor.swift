import Foundation
#if canImport(Network)
import Network
#endif
import RedCodeCore

/// 实时连接用的网络恢复监听：网络从不可用变为可用时回调（用于立即重连，016 FR-040）。
public protocol RealtimeNetworkMonitoring: AnyObject, Sendable {
    /// 开始监听；重复调用以最后一次的回调为准。
    func start(onRestored: @escaping @Sendable () -> Void)
    func stop()
}

/// 网络路径状态机：只在“不可用 → 可用”时触发，首次回调只记录初始状态，同一状态重复回调（信号强度、接口细节变化）不触发。
public struct NetworkRestoreDetector: Equatable, Sendable {
    private var lastSatisfied: Bool?

    public init() {}

    /// 输入新的路径状态，返回是否属于“网络恢复”。
    public mutating func update(satisfied: Bool) -> Bool {
        defer { lastSatisfied = satisfied }
        return lastSatisfied == false && satisfied
    }

    public mutating func reset() {
        lastSatisfied = nil
    }
}

#if canImport(Network)
/// 基于 `NWPathMonitor` 的实现；`NWPathMonitor` 取消后不能复用，每次 `start` 新建一个。
public final class NWPathRealtimeNetworkMonitor: RealtimeNetworkMonitoring, @unchecked Sendable {
    private let queue = DispatchQueue(label: "com.redcode.im.realtime-network", qos: .utility)
    private let lock = NSLock()
    private var monitor: NWPathMonitor?
    private var detector = NetworkRestoreDetector()

    public init() {}

    public func start(onRestored: @escaping @Sendable () -> Void) {
        let monitor = NWPathMonitor()
        lock.lock()
        self.monitor?.cancel()
        self.monitor = monitor
        detector.reset()
        lock.unlock()
        monitor.pathUpdateHandler = { [weak self] path in
            guard let self else { return }
            self.lock.lock()
            let restored = self.detector.update(satisfied: path.status == .satisfied)
            self.lock.unlock()
            if restored {
                AppLog.info("realtime", "network restored; reconnect now")
                onRestored()
            }
        }
        monitor.start(queue: queue)
    }

    public func stop() {
        lock.lock()
        monitor?.cancel()
        monitor = nil
        detector.reset()
        lock.unlock()
    }
}
#endif
