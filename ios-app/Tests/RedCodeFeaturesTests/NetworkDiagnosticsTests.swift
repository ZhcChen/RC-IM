import XCTest
import RedCodeCore
import RedCodeNetworking
@testable import RedCodeFeatures

@MainActor
final class NetworkDiagnosticsTests: XCTestCase {
    private let device = ClientDeviceInfo(
        platform: "ios", appVersion: "1.2.0", buildNumber: "34", osVersion: "17.4.1", hardwareModel: "iPhone15,2"
    )
    private let now = Date(timeIntervalSince1970: 1_730_000_000)

    private func record(
        _ path: String,
        status: Int? = 200,
        failure: String? = nil,
        ms: Int = 12,
        at offset: TimeInterval = 0
    ) -> NetworkRequestRecord {
        NetworkRequestRecord(
            time: now.addingTimeInterval(offset),
            method: "GET",
            host: "api.example.com",
            path: path,
            statusCode: status,
            failureCategory: failure,
            durationMs: ms
        )
    }

    private func makeContext(
        log: NetworkRequestLog,
        status: WebSocketConnectionStatus? = nil,
        probe: ConnectivityProbeResult = ConnectivityProbeResult(reachable: true, statusCode: 200, failureCategory: nil, durationMs: 20)
    ) throws -> NetworkDiagnosticsContext {
        NetworkDiagnosticsContext(
            apiBaseURL: try XCTUnwrap(URL(string: "https://user:pw@api.example.com:8443/base?token=SECRET")),
            webSocketURL: try XCTUnwrap(URL(string: "wss://api.example.com/ws?token=SECRET")),
            webSocketStatus: { status },
            probe: { probe },
            requestLog: log
        )
    }

    // MARK: 文本

    func testReportContainsEnvironmentAndRecentRequestsNewestFirst() throws {
        let snapshot = NetworkDiagnosticsSnapshot(
            device: device,
            apiBaseURL: try XCTUnwrap(URL(string: "https://api.example.com:8443/base")),
            webSocketURL: try XCTUnwrap(URL(string: "wss://api.example.com/ws")),
            webSocketStatus: .authenticated,
            timeZoneIdentifier: "Asia/Shanghai",
            now: now,
            records: [
                record("/old", at: 0),
                record("/new", status: nil, failure: "offline", ms: 5, at: 10),
            ],
            probe: ConnectivityProbeResult(reachable: false, statusCode: nil, failureCategory: "timeout", durationMs: 8000)
        )
        let text = NetworkDiagnosticsReport.text(snapshot)

        XCTAssertTrue(text.contains(RedCodeL10n.format("diag_report_app_version", "1.2.0 (34)")))
        XCTAssertTrue(text.contains(RedCodeL10n.format("diag_report_system", "ios", "17.4.1", "iPhone15,2")))
        XCTAssertTrue(text.contains(RedCodeL10n.format("diag_report_timezone", "Asia/Shanghai")))
        XCTAssertTrue(text.contains(RedCodeL10n.format("diag_report_api", "https://api.example.com:8443")))
        XCTAssertTrue(text.contains(RedCodeL10n.format("diag_report_ws_status", "authenticated")))
        XCTAssertTrue(text.contains(RedCodeL10n.format("diag_report_probe_fail", "timeout", 8000)))
        XCTAssertTrue(text.contains(RedCodeL10n.format("diag_report_recent", 2)))
        XCTAssertTrue(text.contains("GET api.example.com/new → \(RedCodeL10n.string("diag_report_failed")) offline 5ms"))
        let newIndex = try XCTUnwrap(text.range(of: "/new")).lowerBound
        let oldIndex = try XCTUnwrap(text.range(of: "/old")).lowerBound
        XCTAssertLessThan(newIndex, oldIndex)
    }

    func testReportNeverContainsSensitiveEndpointParts() throws {
        let snapshot = NetworkDiagnosticsSnapshot(
            device: device,
            apiBaseURL: try XCTUnwrap(URL(string: "https://user:pw@api.example.com:8443/secret/path?token=SECRET")),
            webSocketURL: try XCTUnwrap(URL(string: "wss://api.example.com/ws?token=SECRET")),
            webSocketStatus: nil,
            now: now,
            records: []
        )
        let text = NetworkDiagnosticsReport.text(snapshot)
        for secret in ["user", "pw@", "SECRET", "secret/path", "token"] {
            XCTAssertFalse(text.contains(secret), "诊断文本泄露 \(secret)")
        }
        XCTAssertTrue(text.contains(RedCodeL10n.format("diag_report_ws_status", RedCodeL10n.string("diag_report_disconnected"))))
        XCTAssertTrue(text.contains(RedCodeL10n.string("diag_report_no_records")))
    }

    func testDescribeFormatsSuccessHTTPErrorAndTransportFailure() {
        XCTAssertEqual(
            NetworkDiagnosticsReport.describe(record("/a")),
            "GET api.example.com/a → HTTP 200 12ms"
        )
        XCTAssertEqual(
            NetworkDiagnosticsReport.describe(record("/a", status: 503, failure: "server")),
            "GET api.example.com/a → HTTP 503 server 12ms"
        )
        XCTAssertEqual(
            NetworkDiagnosticsReport.describe(record("/a", status: nil, failure: "timeout")),
            "GET api.example.com/a → \(RedCodeL10n.string("diag_report_failed")) timeout 12ms"
        )
    }

    // MARK: 控制器

    func testControllerLoadsRecordsAndWebSocketStatus() throws {
        let log = NetworkRequestLog(capacity: 5)
        log.append(record("/one"))
        log.append(record("/two"))
        let controller = NetworkDiagnosticsController(
            context: try makeContext(log: log, status: .connected),
            device: device,
            now: { self.now },
            copyToPasteboard: { _ in }
        )
        XCTAssertEqual(controller.displayRecords.map(\.path), ["/two", "/one"])
        XCTAssertEqual(controller.webSocketStatus, .connected)
        XCTAssertEqual(controller.apiAddress, "https://api.example.com:8443")
        XCTAssertEqual(controller.webSocketAddress, "wss://api.example.com")
    }

    func testRecheckRunsProbeRefreshesRecordsAndFeedsReport() async throws {
        let log = NetworkRequestLog(capacity: 5)
        let probe = ConnectivityProbeResult(reachable: true, statusCode: 200, failureCategory: nil, durationMs: 33)
        let context = NetworkDiagnosticsContext(
            apiBaseURL: try XCTUnwrap(URL(string: "https://api.example.com")),
            webSocketURL: try XCTUnwrap(URL(string: "wss://api.example.com/ws")),
            probe: {
                log.append(NetworkRequestRecord(
                    time: Date(), method: "GET", host: "api.example.com", path: "/healthz",
                    statusCode: 200, failureCategory: nil, durationMs: 33
                ))
                return probe
            },
            requestLog: log
        )
        let controller = NetworkDiagnosticsController(context: context, device: device, now: { self.now }, copyToPasteboard: { _ in })
        XCTAssertEqual(controller.probeState, .idle)
        XCTAssertTrue(controller.records.isEmpty)

        await controller.recheck()

        XCTAssertEqual(controller.probeState, .finished(probe))
        XCTAssertEqual(controller.records.map(\.path), ["/healthz"])
        XCTAssertTrue(controller.reportText.contains(RedCodeL10n.format("diag_report_probe_line", "/healthz", RedCodeL10n.format("diag_report_probe_ok", 200, 33))))
    }

    func testCopyReportSendsTextToPasteboardAndMarksCopied() throws {
        let log = NetworkRequestLog(capacity: 5)
        log.append(record("/chats"))
        var copiedText: String?
        let controller = NetworkDiagnosticsController(
            context: try makeContext(log: log),
            device: device,
            now: { self.now },
            copyToPasteboard: { copiedText = $0 }
        )
        XCTAssertFalse(controller.copied)
        controller.copyReport()
        XCTAssertTrue(controller.copied)
        XCTAssertEqual(copiedText, controller.reportText)
        XCTAssertTrue(copiedText?.contains("GET api.example.com/chats") == true)
    }

    func testRecheckFailureIsReflectedInState() async throws {
        let failed = ConnectivityProbeResult(reachable: false, statusCode: nil, failureCategory: "offline", durationMs: 4)
        let controller = NetworkDiagnosticsController(
            context: try makeContext(log: NetworkRequestLog(capacity: 2), probe: failed),
            device: device,
            now: { self.now },
            copyToPasteboard: { _ in }
        )
        await controller.recheck()
        XCTAssertEqual(controller.probeState, .finished(failed))
        XCTAssertTrue(controller.reportText.contains(RedCodeL10n.format("diag_report_probe_fail", "offline", 4)))
    }

    // MARK: 文案

    func testDiagnosticsStringsExistInAllLanguages() {
        let keys = ["network_diagnostics", "network_diagnostics_intro", "network_diagnostics_copy", "mine_netdiag_recheck"]
        for language in AppLanguage.allCases {
            for key in keys {
                let value = RedCodeL10n.string(key, language: language)
                XCTAssertNotEqual(value, key, "\(language) 缺少 \(key)")
            }
        }
        XCTAssertEqual(RedCodeL10n.string("network_diagnostics", language: .spanish), "Diagnóstico de red")
    }
}
