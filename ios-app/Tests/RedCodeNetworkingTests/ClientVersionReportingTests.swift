import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

/// 011 FR-052：版本上报头与 426 / 42601 升级错误。
final class ClientVersionReportingTests: XCTestCase {
    private let info = ClientVersionInfo(version: "2.4.8", build: "122")

    func testClientVersionInfoReadsBundleKeys() {
        let parsed = ClientVersionInfo(infoDictionary: [
            "CFBundleShortVersionString": " 2.4.8 ",
            "CFBundleVersion": "122",
        ])
        XCTAssertEqual(parsed, ClientVersionInfo(platform: ClientPlatform.current.identifier, version: "2.4.8", build: "122"))
    }

    func testMissingBundleValuesSkipHeadersButKeepPlatform() {
        let parsed = ClientVersionInfo(infoDictionary: nil)
        XCTAssertEqual(parsed.headers.map(\.name), ["X-Client-Platform"])
        var request = URLRequest(url: URL(string: "http://127.0.0.1/x")!)
        parsed.apply(to: &request)
        XCTAssertEqual(request.value(forHTTPHeaderField: "X-Client-Platform"), ClientPlatform.current.identifier)
        XCTAssertNil(request.value(forHTTPHeaderField: "X-Client-Build"))
    }

    func testAPIRequestsCarryClientVersionHeaders() async throws {
        let transport = RecordingTransport(body: #"{"id":"u1","username":"bear"}"#, statusCode: 200)
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport, requestLog: nil, clientVersion: info)
        _ = try await client.get(AuthAPIEndpoint.me, bearerToken: "t", as: AuthUser.self)
        let recorded = await transport.lastRequest
        let request = try XCTUnwrap(recorded)
        XCTAssertEqual(request.value(forHTTPHeaderField: "X-Client-Platform"), ClientPlatform.current.identifier)
        XCTAssertEqual(request.value(forHTTPHeaderField: "X-Client-Version"), "2.4.8")
        XCTAssertEqual(request.value(forHTTPHeaderField: "X-Client-Build"), "122")
        // 既有头保持不变。
        XCTAssertEqual(request.value(forHTTPHeaderField: "X-App-Lang"), "es")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer t")
    }

    func testWebSocketHandshakeCarriesClientVersionHeaders() {
        let url = URL(string: "ws://127.0.0.1:8010/ws?format=proto2")!
        let request = URLSessionWebSocketTransport.handshakeRequest(url: url, clientVersion: info)
        XCTAssertEqual(request.url, url)
        XCTAssertEqual(request.value(forHTTPHeaderField: "X-Client-Platform"), ClientPlatform.current.identifier)
        XCTAssertEqual(request.value(forHTTPHeaderField: "X-Client-Version"), "2.4.8")
        XCTAssertEqual(request.value(forHTTPHeaderField: "X-Client-Build"), "122")
    }

    func testHTTP426MapsToUpgradeRequired() async {
        let body = #"{"code":42601,"message":"当前客户端版本过低，请升级后继续使用","details":null}"#
        let transport = RecordingTransport(body: body, statusCode: 426)
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport, requestLog: nil, clientVersion: info)
        do {
            _ = try await client.get(AuthAPIEndpoint.me, bearerToken: "t", as: AuthUser.self)
            XCTFail("应抛出升级错误")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .upgradeRequired)
            XCTAssertTrue(failure.isClientUpgradeRequired)
            XCTAssertEqual(failure.statusCode, 426)
            XCTAssertEqual(failure.message, "当前客户端版本过低，请升级后继续使用")
            XCTAssertFalse(failure.isUserRecoverable)
        } catch {
            XCTFail("错误类型不对：\(error)")
        }
    }

    /// T031：426 / 42601 经 `ClientUpgradeSignal` 通知强制更新页；其它错误不触发。
    func testUpgradeRequiredRaisesSignalOtherErrorsDoNot() async {
        let signal = ClientUpgradeSignal()
        let counter = SignalCounter()
        signal.observe { counter.increment() }
        let rejected = APIClient(
            environment: .simulatorDevelopment(),
            transport: RecordingTransport(body: #"{"code":42601,"message":"x"}"#, statusCode: 426),
            requestLog: nil, clientVersion: info, upgradeSignal: signal
        )
        let unauthorized = APIClient(
            environment: .simulatorDevelopment(),
            transport: RecordingTransport(body: #"{"code":40004,"message":"x"}"#, statusCode: 401),
            requestLog: nil, clientVersion: info, upgradeSignal: signal
        )
        _ = try? await unauthorized.get(AuthAPIEndpoint.me, bearerToken: "t", as: AuthUser.self)
        XCTAssertFalse(signal.isRaised)
        XCTAssertEqual(counter.value, 0)
        _ = try? await rejected.get(AuthAPIEndpoint.me, bearerToken: "t", as: AuthUser.self)
        XCTAssertTrue(signal.isRaised)
        XCTAssertEqual(counter.value, 1)
        signal.reset()
        XCTAssertFalse(signal.isRaised)
    }

    func testErrorCode42601MapsToUpgradeRequiredEvenWithoutStatus426() {
        XCTAssertEqual(NetworkFailure.http(statusCode: 400, message: "", serverCode: 42601).kind, .upgradeRequired)
        XCTAssertEqual(NetworkFailure.http(statusCode: 426, message: "").kind, .upgradeRequired)
        XCTAssertEqual(NetworkFailure.http(statusCode: 400, message: "", serverCode: 40001).kind, .unknown)
        XCTAssertEqual(NetworkFailure.http(statusCode: 401, message: "").kind, .unauthorized)
    }

    func testWebSocketHandshake426MapsToUpgradeRequired() throws {
        let url = URL(string: "ws://127.0.0.1:8010/ws")!
        let rejected = HTTPURLResponse(url: url, statusCode: 426, httpVersion: nil, headerFields: nil)
        let failure = try XCTUnwrap(URLSessionWebSocketTransport.upgradeRequiredFailure(response: rejected))
        XCTAssertEqual(failure.kind, .upgradeRequired)
        let other = HTTPURLResponse(url: url, statusCode: 101, httpVersion: nil, headerFields: nil)
        XCTAssertNil(URLSessionWebSocketTransport.upgradeRequiredFailure(response: other))
        XCTAssertNil(URLSessionWebSocketTransport.upgradeRequiredFailure(response: nil))
    }
}

private actor RecordingTransport: HTTPTransport {
    private let body: Data
    private let statusCode: Int
    private(set) var lastRequest: URLRequest?

    init(body: String, statusCode: Int) {
        self.body = Data(body.utf8)
        self.statusCode = statusCode
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        lastRequest = request
        let response = HTTPURLResponse(url: request.url!, statusCode: statusCode, httpVersion: nil, headerFields: nil)!
        return (body, response)
    }
}

private final class SignalCounter: @unchecked Sendable {
    private let lock = NSLock()
    private var count = 0
    var value: Int { lock.lock(); defer { lock.unlock() }; return count }
    func increment() { lock.lock(); count += 1; lock.unlock() }
}
