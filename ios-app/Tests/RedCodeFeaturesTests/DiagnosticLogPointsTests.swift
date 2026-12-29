import Foundation
import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// 011 T041：各记录点的日志行（只记 ID、状态、数字，不记正文与令牌）。
final class DiagnosticLogPointsTests: XCTestCase {
    func testMessageEventLineHasIDsAndTypeOnly() {
        let message = ChatMessage(id: "msg-1", roomID: "room-1", senderID: "user-2", senderName: "Alice", content: "top secret text", messageType: .image, timestamp: Date())
        let line = ChatRealtimeController.messageLogLine(message)
        XCTAssertEqual(line, "event message room=room-1 msg=msg-1 type=image sender=user-2 encrypted=false")
        XCTAssertFalse(line.contains("secret"))
        XCTAssertFalse(line.contains("Alice"))
    }

    func testOtherEventsLogTypeAndIDsAndSkipNoisyOnes() throws {
        let read = try decodeEvent(#"{"type":"message_read","room_id":"r1","message_id":"m1","reader_id":"u9"}"#)
        XCTAssertEqual(ChatRealtimeController.eventLogLine(read), "event message_read room=r1 message=m1")
        let edited = try decodeEvent(#"{"type":"message_update","room_id":"r1","message_id":"m1","content":"edited secret"}"#)
        XCTAssertEqual(ChatRealtimeController.eventLogLine(edited), "event message_update room=r1 message=m1")
        XCTAssertNil(ChatRealtimeController.eventLogLine(try decodeEvent(#"{"type":"typing_update","room_id":"r1"}"#)))
        XCTAssertNil(ChatRealtimeController.eventLogLine(try decodeEvent(#"{"type":"message","room_id":"r1"}"#)), "message 单独记录")
    }

    func testHTTPFailureLineUsesPathTemplate() {
        let line = APIClient.failureLogLine(
            method: "get",
            path: "rooms/1f0e8a12-1234-4abc-9def-0123456789ab/messages",
            status: 500,
            category: "server",
            serverCode: 50001,
            durationMs: 123
        )
        XCTAssertEqual(line, "fail GET /rooms/:id/messages status=500 kind=server biz=50001 elapsed_ms=123")
        XCTAssertEqual(
            APIClient.failureLogLine(method: "POST", path: "/auth/login", status: nil, category: "offline", serverCode: nil, durationMs: -5),
            "fail POST /auth/login status=- kind=offline biz=- elapsed_ms=0"
        )
    }

    func testAPIClientLogsFailuresButNotSuccessOrCancellation() async throws {
        let memory = MemoryLogSink()
        AppLog.install(memory)
        defer { AppLog.install(nil) }
        let environment = try RedCodeEnvironment(
            kind: .test,
            apiBaseURL: URL(string: "https://api.example.com")!,
            webSocketURL: URL(string: "wss://api.example.com/ws")!
        )
        let failing = APIClient(environment: environment, transport: StubTransport(status: 404), requestLog: nil)
        _ = try? await failing.get(APIEndpoint(path: "/users/12345/profile", queryItems: [URLQueryItem(name: "token", value: "abc")]), as: JSONValue.self)
        let ok = APIClient(environment: environment, transport: StubTransport(status: 200), requestLog: nil)
        _ = try? await ok.get(APIEndpoint(path: "/healthz"), as: JSONValue.self)
        let cancelled = APIClient(environment: environment, transport: StubTransport(error: NetworkFailure(kind: .cancelled, message: "x")), requestLog: nil)
        _ = try? await cancelled.get(APIEndpoint(path: "/healthz"), as: JSONValue.self)

        let lines = memory.records.filter { $0.tag == "http" }.map(\.message)
        XCTAssertEqual(lines.count, 1, "\(lines)")
        XCTAssertTrue(lines[0].hasPrefix("fail GET /users/:id/profile status=404 kind=notFound biz=- elapsed_ms="), lines[0])
        XCTAssertFalse(lines[0].contains("abc"))
        XCTAssertEqual(memory.records.first?.level, .warn)
    }

    func testNotificationSettingsSnapshotDescription() {
        let snapshot = NotificationSettingsSnapshot(
            authorization: "denied", alert: "disabled", badge: "enabled", sound: "enabled",
            lockScreen: "enabled", notificationCenter: "enabled", alertStyle: "banner", showPreviews: "always",
            timeSensitive: "disabled", scheduledDelivery: "enabled", directMessages: "not_supported"
        )
        XCTAssertEqual(
            snapshot.logDescription,
            "auth=denied alert=disabled badge=enabled sound=enabled lock_screen=enabled center=enabled style=banner "
                + "previews=always time_sensitive=disabled scheduled_summary=enabled direct_messages=not_supported"
        )
    }

    func testStartupLineContainsRequiredFields() throws {
        let environment = try RedCodeEnvironment(
            kind: .release,
            apiBaseURL: URL(string: "https://redcode-im-api.imchatly.com/api")!,
            webSocketURL: URL(string: "wss://redcode-im-api.imchatly.com/ws?token=abc")!
        )
        let info = LogExportInfo(
            appVersion: "4.0.0", buildNumber: "402", edition: "normal", distribution: "appstore",
            operatingSystem: "ios", operatingSystemVersion: "27.2", deviceModel: "iPhone18,1", locale: "zh-Hans-CN",
            apiHost: DiagnosticLogs.hostLabel(environment.apiBaseURL)
        )
        let line = DiagnosticLogs.startupLine(info: info, environment: environment)
        for field in [
            "version=4.0.0", "build=402", "edition=normal", "distribution=appstore", "device=iPhone18,1",
            "os=ios 27.2", "locale=zh-Hans-CN", "api=https://redcode-im-api.imchatly.com",
            "ws=wss://redcode-im-api.imchatly.com", "env=release",
        ] {
            XCTAssertTrue(line.contains(field), "\(field) in \(line)")
        }
        XCTAssertFalse(line.contains("token"))
    }

    @MainActor
    func testExportServiceWritesZipToOutputDirectory() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("redcode-export-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: root) }
        let logsDirectory = root.appendingPathComponent("logs")
        let sink = try FileLogSink.open(directory: logsDirectory)
        sink.write(LogRecord(time: Date(), level: .info, tag: "app", message: "start"))
        let logs = DiagnosticLogs(
            directory: logsDirectory,
            sink: sink,
            info: LogExportInfo(
                appVersion: "4.0.0", buildNumber: "402", edition: "normal", distribution: "direct",
                operatingSystem: "ios", operatingSystemVersion: "27.2", deviceModel: "iPhone18,1", locale: "es"
            )
        )
        AppLog.install(sink)
        defer { AppLog.install(nil) }
        let service = DiagnosticLogExportService(logs: logs, outputDirectory: root.appendingPathComponent("out"))
        let result = try await service.export(days: 99)
        XCTAssertTrue(result.url.lastPathComponent.hasPrefix("Chatly-logs-4.0.0-402-"))
        XCTAssertEqual(result.url.pathExtension, "zip")
        XCTAssertEqual(result.fileCount, 1)
        let entries = try ZipEntryNames.read(result.url)
        XCTAssertEqual(entries, ["summary.txt", "logs/\(LogFiles.fileName(for: Date()))"])
        let text = try String(contentsOf: logsDirectory.appendingPathComponent(LogFiles.fileName(for: Date())), encoding: .utf8)
        XCTAssertTrue(text.contains("[log] export start days=30"))
    }

    private func decodeEvent(_ json: String) throws -> WebSocketServerEvent {
        try JSONDecoder().decode(WebSocketServerEvent.self, from: Data(json.utf8))
    }
}

/// 只读中央目录里的文件名。
private enum ZipEntryNames {
    static func read(_ url: URL) throws -> [String] {
        let bytes = [UInt8](try Data(contentsOf: url))
        func u16(_ o: Int) -> Int { Int(bytes[o]) | Int(bytes[o + 1]) << 8 }
        func u32(_ o: Int) -> Int { u16(o) | u16(o + 2) << 16 }
        guard let end = (0...(bytes.count - 22)).reversed().first(where: { u32($0) == 0x0605_4b50 }) else { return [] }
        var cursor = u32(end + 16)
        var names: [String] = []
        for _ in 0..<u16(end + 10) {
            let nameLength = u16(cursor + 28)
            names.append(String(decoding: bytes[(cursor + 46)..<(cursor + 46 + nameLength)], as: UTF8.self))
            cursor += 46 + nameLength + u16(cursor + 30) + u16(cursor + 32)
        }
        return names
    }
}

private struct StubTransport: HTTPTransport {
    var status: Int = 200
    var error: Error?

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        if let error { throw error }
        let response = HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!
        return (Data("{}".utf8), response)
    }
}
