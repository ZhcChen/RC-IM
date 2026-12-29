import Combine
import Foundation
#if canImport(Network)
import Network
#endif
import RedCodeNetworking

/// 实时连接状态提示（设计稿 `ui-v4/mobile/pages/chatlist.js` 标题“等待网络… / 连接中…”、`chat.js` 会话头“连接中…”；
/// macOS `ConnectionBanner` 同一规则，011 T046）。
public enum RealtimeConnectionState: Equatable, Sendable {
    case hidden
    case connecting
    case waitingForNetwork

    /// 未鉴权持续多久才显示“连接中”：登录 / 启动后实时连接正常要 1～2 秒（TLS + WebSocket 握手 + 鉴权往返），
    /// 短暂的未连接不提示，避免每次进入都闪一下“连接中”（同 Telegram：连接慢才显示）。断网立即显示“等待网络”。
    public static let connectingGrace: TimeInterval = 3

    public static func make(
        networkAvailable: Bool,
        isAuthenticated: Bool,
        unauthenticatedFor: TimeInterval = .infinity
    ) -> RealtimeConnectionState {
        if !networkAvailable { return .waitingForNetwork }
        if isAuthenticated { return .hidden }
        return unauthenticatedFor >= connectingGrace ? .connecting : .hidden
    }
}

/// 观察网络路径与实时连接状态，给会话列表标题与会话页副标题用。
///
/// `ChatRealtimeController` 不是 `ObservableObject`，这里每 0.5 秒读一次 WebSocket 快照（与 macOS 外壳同频），
/// 网络路径用 `NWPathMonitor`。`activate()` 幂等，`ChatRealtimeController.stop()`（退出登录）时停止。
@MainActor
public final class RealtimeConnectionIndicator: ObservableObject {
    @Published public private(set) var state: RealtimeConnectionState = .hidden

    private let readStatus: @MainActor () async -> WebSocketConnectionStatus
    private let now: () -> Date
    private var networkAvailable = true
    /// 第一次读到状态前按已连接处理（不提示）。
    private var isAuthenticated = true
    private var unauthenticatedSince: Date?
    private var pollTask: Task<Void, Never>?
    #if canImport(Network)
    private var pathMonitor: NWPathMonitor?
    #endif

    public init(
        readStatus: @escaping @MainActor () async -> WebSocketConnectionStatus,
        now: @escaping () -> Date = Date.init
    ) {
        self.readStatus = readStatus
        self.now = now
    }

    deinit {
        pollTask?.cancel()
        #if canImport(Network)
        pathMonitor?.cancel()
        #endif
    }

    public var isActive: Bool { pollTask != nil }

    /// 开始观察（重复调用无副作用）。
    public func activate() {
        guard pollTask == nil else { return }
        #if canImport(Network)
        let monitor = NWPathMonitor()
        monitor.pathUpdateHandler = { [weak self] path in
            let available = path.status == .satisfied
            Task { @MainActor in self?.updateNetwork(available: available) }
        }
        monitor.start(queue: DispatchQueue(label: "com.redcode.im.connection-indicator", qos: .utility))
        pathMonitor = monitor
        #endif
        pollTask = Task { [weak self] in
            while !Task.isCancelled {
                guard let self else { return }
                await self.poll()
                try? await Task.sleep(nanoseconds: 500_000_000)
            }
        }
    }

    public func deactivate() {
        pollTask?.cancel()
        pollTask = nil
        #if canImport(Network)
        pathMonitor?.cancel()
        pathMonitor = nil
        #endif
        networkAvailable = true
        isAuthenticated = true
        unauthenticatedSince = nil
        state = .hidden
    }

    /// 读一次实时连接状态并更新提示（定时器调用；测试可直接调用）。
    public func poll() async {
        update(status: await readStatus())
    }

    /// 网络路径变化（`NWPathMonitor` 回调；测试可直接调用）。
    public func updateNetwork(available: Bool) {
        networkAvailable = available
        publish()
    }

    func update(status: WebSocketConnectionStatus) {
        isAuthenticated = status == .authenticated
        if isAuthenticated {
            unauthenticatedSince = nil
        } else if unauthenticatedSince == nil {
            unauthenticatedSince = now()
        }
        publish()
    }

    private func publish() {
        let next = RealtimeConnectionState.make(
            networkAvailable: networkAvailable,
            isAuthenticated: isAuthenticated,
            unauthenticatedFor: unauthenticatedSince.map { now().timeIntervalSince($0) } ?? 0
        )
        if next != state { state = next }
    }
}
