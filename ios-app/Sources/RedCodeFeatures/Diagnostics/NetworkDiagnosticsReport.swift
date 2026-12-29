import Foundation
import RedCodeCore
import RedCodeNetworking

/// 生成诊断文本所需的全部输入。不含账号、令牌、请求/响应体或聊天内容。
public struct NetworkDiagnosticsSnapshot: Sendable {
    public var device: ClientDeviceInfo
    public var apiBaseURL: URL
    public var webSocketURL: URL
    /// 实时连接状态；登录前没有连接时为 nil。
    public var webSocketStatus: WebSocketConnectionStatus?
    public var timeZoneIdentifier: String
    public var now: Date
    /// 旧 -> 新。
    public var records: [NetworkRequestRecord]
    public var probe: ConnectivityProbeResult?

    public init(
        device: ClientDeviceInfo,
        apiBaseURL: URL,
        webSocketURL: URL,
        webSocketStatus: WebSocketConnectionStatus?,
        timeZoneIdentifier: String = TimeZone.current.identifier,
        now: Date = Date(),
        records: [NetworkRequestRecord],
        probe: ConnectivityProbeResult? = nil
    ) {
        self.device = device
        self.apiBaseURL = apiBaseURL
        self.webSocketURL = webSocketURL
        self.webSocketStatus = webSocketStatus
        self.timeZoneIdentifier = timeZoneIdentifier
        self.now = now
        self.records = records
        self.probe = probe
    }
}

/// 可复制的诊断文本（对应 Android `NetworkDiagnostics.buildReport`，标签随界面语言本地化）。
public enum NetworkDiagnosticsReport {
    /// 只保留 scheme://host[:port]，丢弃 userinfo、路径与 query。
    public static func redactedEndpoint(_ url: URL) -> String {
        guard let components = URLComponents(url: url, resolvingAgainstBaseURL: false), let host = components.host else {
            return "?"
        }
        let scheme = components.scheme ?? "?"
        let port = components.port.map { ":\($0)" } ?? ""
        return "\(scheme)://\(host)\(port)"
    }

    public static func text(_ snapshot: NetworkDiagnosticsSnapshot) -> String {
        let formatter = ISO8601DateFormatter()
        formatter.formatOptions = [.withInternetDateTime]
        formatter.timeZone = TimeZone(identifier: "UTC")
        let device = snapshot.device
        let l = RedCodeL10n.self
        var lines: [String] = [
            l.string("diag_report_title"),
            l.format("diag_report_time", formatter.string(from: snapshot.now)),
            l.format("diag_report_app_version", device.appVersionLabel),
            l.format("diag_report_system", device.platform, device.osVersion, device.hardwareModel),
            l.format("diag_report_timezone", snapshot.timeZoneIdentifier),
            l.format("diag_report_api", redactedEndpoint(snapshot.apiBaseURL)),
            l.format("diag_report_ws_address", redactedEndpoint(snapshot.webSocketURL)),
            l.format("diag_report_ws_status", snapshot.webSocketStatus?.rawValue ?? l.string("diag_report_disconnected")),
        ]
        if let probe = snapshot.probe {
            let outcome = probe.reachable
                ? l.format("diag_report_probe_ok", probe.statusCode ?? 0, probe.durationMs)
                : l.format(
                    "diag_report_probe_fail",
                    probe.statusCode.map { "HTTP \($0)" } ?? probe.failureCategory ?? "unknown",
                    probe.durationMs
                )
            lines.append(l.format("diag_report_probe_line", NetworkConnectivityProbe.healthPath, outcome))
        }
        lines.append(l.format("diag_report_recent", snapshot.records.count))
        if snapshot.records.isEmpty {
            lines.append("  " + l.string("diag_report_no_records"))
        }
        for record in snapshot.records.reversed() {
            lines.append("  \(formatter.string(from: record.time)) \(describe(record))")
        }
        return lines.joined(separator: "\n") + "\n"
    }

    /// 单条请求的一行描述：`GET host/path → HTTP 200 35ms` 或 `→ 失败 offline 12ms`。
    public static func describe(_ record: NetworkRequestRecord) -> String {
        let outcome: String
        if let category = record.failureCategory {
            outcome = record.statusCode.map { "HTTP \($0) \(category)" } ?? "\(RedCodeL10n.string("diag_report_failed")) \(category)"
        } else {
            outcome = "HTTP \(record.statusCode ?? 0)"
        }
        return "\(record.method) \(record.host)\(record.path) → \(outcome) \(record.durationMs)ms"
    }
}
