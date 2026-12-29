import Foundation
import RedCodeCore
import RedCodeNetworking

/// 网络诊断页所需的运行时依赖，由 App 层装配（登录页与设置页共用同一份）。
public struct NetworkDiagnosticsContext {
    public let apiBaseURL: URL
    public let webSocketURL: URL
    /// 实时连接状态；登录前没有连接，返回 nil。
    public let webSocketStatus: @MainActor () -> WebSocketConnectionStatus?
    public let probe: @Sendable () async -> ConnectivityProbeResult
    public let requestLog: NetworkRequestLog

    public init(
        apiBaseURL: URL,
        webSocketURL: URL,
        webSocketStatus: @escaping @MainActor () -> WebSocketConnectionStatus? = { nil },
        probe: @escaping @Sendable () async -> ConnectivityProbeResult,
        requestLog: NetworkRequestLog = .shared
    ) {
        self.apiBaseURL = apiBaseURL
        self.webSocketURL = webSocketURL
        self.webSocketStatus = webSocketStatus
        self.probe = probe
        self.requestLog = requestLog
    }

    /// 生产装配：探测走 `GET /healthz` 并写入共享请求记录。
    public static func live(
        environment: RedCodeEnvironment,
        webSocketStatus: @escaping @MainActor () -> WebSocketConnectionStatus? = { nil }
    ) -> NetworkDiagnosticsContext {
        let probe = NetworkConnectivityProbe(environment: environment)
        return NetworkDiagnosticsContext(
            apiBaseURL: environment.apiBaseURL,
            webSocketURL: environment.webSocketURL,
            webSocketStatus: webSocketStatus,
            probe: { await probe.run() }
        )
    }
}

public enum NetworkProbeState: Equatable, Sendable {
    case idle
    case running
    case finished(ConnectivityProbeResult)
}

/// 网络诊断页状态机：读取最近请求、重新检测连通性、生成/复制诊断文本。
@MainActor
public final class NetworkDiagnosticsController: ObservableObject {
    @Published public private(set) var records: [NetworkRequestRecord] = []
    @Published public private(set) var webSocketStatus: WebSocketConnectionStatus?
    @Published public private(set) var probeState: NetworkProbeState = .idle
    @Published public private(set) var copied = false

    private let context: NetworkDiagnosticsContext
    private let device: ClientDeviceInfo
    private let now: () -> Date
    private let copyToPasteboard: (String) -> Void

    public init(
        context: NetworkDiagnosticsContext,
        device: ClientDeviceInfo = .current(),
        now: @escaping () -> Date = { Date() },
        copyToPasteboard: @escaping (String) -> Void
    ) {
        self.context = context
        self.device = device
        self.now = now
        self.copyToPasteboard = copyToPasteboard
        refresh()
    }

    public var apiAddress: String { NetworkDiagnosticsReport.redactedEndpoint(context.apiBaseURL) }
    public var webSocketAddress: String { NetworkDiagnosticsReport.redactedEndpoint(context.webSocketURL) }

    /// 新 -> 旧，供列表展示。
    public var displayRecords: [NetworkRequestRecord] { records.reversed() }

    public func refresh() {
        records = context.requestLog.snapshot()
        webSocketStatus = context.webSocketStatus()
    }

    /// 重新检测连通性：同一时刻只允许一次检测。
    public func recheck() async {
        guard probeState != .running else { return }
        probeState = .running
        copied = false
        let result = await context.probe()
        probeState = .finished(result)
        refresh()
    }

    public var reportText: String {
        let probe: ConnectivityProbeResult?
        if case .finished(let result) = probeState { probe = result } else { probe = nil }
        return NetworkDiagnosticsReport.text(
            NetworkDiagnosticsSnapshot(
                device: device,
                apiBaseURL: context.apiBaseURL,
                webSocketURL: context.webSocketURL,
                webSocketStatus: webSocketStatus,
                now: now(),
                records: records,
                probe: probe
            )
        )
    }

    public func copyReport() {
        copyToPasteboard(reportText)
        copied = true
    }
}
