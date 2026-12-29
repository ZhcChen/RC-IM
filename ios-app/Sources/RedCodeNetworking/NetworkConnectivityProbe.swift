import Foundation
import RedCodeCore

/// 连通性探测结果（只含是否可达、状态码、耗时与失败类别）。
public struct ConnectivityProbeResult: Equatable, Sendable {
    public let reachable: Bool
    public let statusCode: Int?
    public let failureCategory: String?
    public let durationMs: Int

    public init(reachable: Bool, statusCode: Int?, failureCategory: String?, durationMs: Int) {
        self.reachable = reachable
        self.statusCode = statusCode
        self.failureCategory = failureCategory
        self.durationMs = durationMs
    }
}

/// 对 API 服务的 `GET /healthz`（匿名、无请求体）探测，结果同时写入请求记录。
public struct NetworkConnectivityProbe: Sendable {
    public static let healthPath = "/healthz"

    private let environment: RedCodeEnvironment
    private let transport: any HTTPTransport
    private let log: NetworkRequestLog
    private let timeout: TimeInterval

    public init(
        environment: RedCodeEnvironment,
        transport: any HTTPTransport = URLSessionHTTPTransport(),
        log: NetworkRequestLog = .shared,
        timeout: TimeInterval = 8
    ) {
        self.environment = environment
        self.transport = transport
        self.log = log
        self.timeout = timeout
    }

    public func run() async -> ConnectivityProbeResult {
        guard let url = try? APIEndpoint(path: Self.healthPath).url(in: environment) else {
            return ConnectivityProbeResult(
                reachable: false, statusCode: nil, failureCategory: NetworkFailureKind.unknown.rawValue, durationMs: 0
            )
        }
        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: timeout)
        request.httpMethod = "GET"
        ClientVersionInfo.current.apply(to: &request)
        let started = DispatchTime.now().uptimeNanoseconds
        func elapsed() -> Int { Int((DispatchTime.now().uptimeNanoseconds - started) / 1_000_000) }
        do {
            let (_, response) = try await transport.data(for: request)
            let ok = (200...299).contains(response.statusCode)
            let category = ok ? nil : NetworkFailure.http(statusCode: response.statusCode, message: "").kind.rawValue
            let duration = elapsed()
            log.record(method: "GET", url: url, statusCode: response.statusCode, failureCategory: category, durationMs: duration)
            return ConnectivityProbeResult(
                reachable: ok, statusCode: response.statusCode, failureCategory: category, durationMs: duration
            )
        } catch {
            let category = NetworkFailure.transport(error).kind.rawValue
            let duration = elapsed()
            log.record(method: "GET", url: url, statusCode: nil, failureCategory: category, durationMs: duration)
            return ConnectivityProbeResult(
                reachable: false, statusCode: nil, failureCategory: category, durationMs: duration
            )
        }
    }
}
