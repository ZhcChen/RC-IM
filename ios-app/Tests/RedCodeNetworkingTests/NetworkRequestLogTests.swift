import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

final class NetworkRequestLogTests: XCTestCase {
    // MARK: 脱敏

    func testSanitizerDropsQueryValuesAndKeepsNames() throws {
        let url = try XCTUnwrap(URL(string: "https://api.example.com:8443/files/list?token=SECRET123&signature=abcdef&page=2"))
        let (host, path) = NetworkRequestSanitizer.hostAndPath(of: url)
        XCTAssertEqual(host, "api.example.com:8443")
        XCTAssertEqual(path, "/files/list?token&signature&page")
        XCTAssertFalse(path.contains("SECRET123"))
        XCTAssertFalse(path.contains("abcdef"))
    }

    func testSanitizerMasksOpaquePathSegmentsButKeepsReadableOnes() throws {
        let token = "eyJhbGciOiJIUzI1NiJ9abcdef1234567890"
        let url = try XCTUnwrap(URL(string: "https://h.example.com/qr/login/\(token)/confirm"))
        let (_, path) = NetworkRequestSanitizer.hostAndPath(of: url)
        XCTAssertEqual(path, "/qr/login/[id]/confirm")
    }

    func testSanitizerDropsUserInfoAndFragment() throws {
        let url = try XCTUnwrap(URL(string: "https://user:pass@h.example.com/a#frag"))
        let (host, path) = NetworkRequestSanitizer.hostAndPath(of: url)
        XCTAssertEqual(host, "h.example.com")
        XCTAssertEqual(path, "/a")
    }

    // MARK: 环形缓冲

    func testRingBufferKeepsNewestRecordsOnly() throws {
        let log = NetworkRequestLog(capacity: 3, now: { Date(timeIntervalSince1970: 100) })
        let base = try XCTUnwrap(URL(string: "https://h.example.com"))
        for index in 1...5 {
            log.record(
                method: "get",
                url: base.appendingPathComponent("r\(index)"),
                statusCode: 200,
                failureCategory: nil,
                durationMs: index
            )
        }
        let records = log.snapshot()
        XCTAssertEqual(records.map(\.path), ["/r3", "/r4", "/r5"])
        XCTAssertEqual(records.first?.method, "GET")
        XCTAssertEqual(records.last?.durationMs, 5)
        XCTAssertTrue(records.allSatisfy(\.succeeded))
        log.clear()
        XCTAssertTrue(log.snapshot().isEmpty)
    }

    func testRecordsFailureCategory() throws {
        let log = NetworkRequestLog(capacity: 2)
        log.record(
            method: "POST",
            url: try XCTUnwrap(URL(string: "https://h.example.com/x")),
            statusCode: nil,
            failureCategory: "offline",
            durationMs: -5
        )
        let record = try XCTUnwrap(log.snapshot().first)
        XCTAssertFalse(record.succeeded)
        XCTAssertEqual(record.failureCategory, "offline")
        XCTAssertEqual(record.durationMs, 0)
    }

    // MARK: APIClient 埋点

    func testAPIClientRecordsSuccessWithoutSecrets() async throws {
        let log = NetworkRequestLog(capacity: 10)
        let transport = StubTransport(.respond(status: 200, body: #"{"ok":true}"#))
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport, requestLog: log)

        let _: [String: Bool] = try await client.get(
            APIEndpoint(path: "/chats", queryItems: [URLQueryItem(name: "cursor", value: "SECRET")]),
            bearerToken: "super-secret-token"
        )

        let record = try XCTUnwrap(log.snapshot().first)
        XCTAssertEqual(record.method, "GET")
        XCTAssertEqual(record.host, "127.0.0.1:8010")
        XCTAssertEqual(record.path, "/chats?cursor")
        XCTAssertEqual(record.statusCode, 200)
        XCTAssertNil(record.failureCategory)
        let dump = String(describing: record)
        XCTAssertFalse(dump.contains("super-secret-token"))
        XCTAssertFalse(dump.contains("SECRET"))
    }

    func testAPIClientRecordsHTTPFailureAndStillThrows() async throws {
        let log = NetworkRequestLog(capacity: 10)
        let transport = StubTransport(.respond(status: 503, body: #"{"message":"down"}"#))
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport, requestLog: log)

        do {
            let _: [String: Bool] = try await client.get(APIEndpoint(path: "/chats"))
            XCTFail("应当抛出")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .server)
        }
        let record = try XCTUnwrap(log.snapshot().first)
        XCTAssertEqual(record.statusCode, 503)
        XCTAssertEqual(record.failureCategory, "server")
    }

    func testAPIClientRecordsTransportFailureCategory() async throws {
        let log = NetworkRequestLog(capacity: 10)
        let transport = StubTransport(.fail(URLError(.notConnectedToInternet)))
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport, requestLog: log)

        do {
            let _: [String: Bool] = try await client.get(APIEndpoint(path: "/chats"))
            XCTFail("应当抛出")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .offline)
        }
        let record = try XCTUnwrap(log.snapshot().first)
        XCTAssertNil(record.statusCode)
        XCTAssertEqual(record.failureCategory, "offline")
    }

    // MARK: 连通性探测

    func testProbeReachableRecordsHealthzRequest() async throws {
        let log = NetworkRequestLog(capacity: 10)
        let transport = StubTransport(.respond(status: 200, body: "ok"))
        let probe = NetworkConnectivityProbe(environment: .simulatorDevelopment(), transport: transport, log: log)

        let result = await probe.run()

        XCTAssertTrue(result.reachable)
        XCTAssertEqual(result.statusCode, 200)
        let lastRequest = await transport.lastRequest()
        let request = try XCTUnwrap(lastRequest)
        XCTAssertEqual(request.url?.path, "/healthz")
        XCTAssertEqual(request.httpMethod, "GET")
        XCTAssertNil(request.value(forHTTPHeaderField: "Authorization"))
        XCTAssertEqual(log.snapshot().first?.path, "/healthz")
    }

    func testProbeReportsServerErrorAndTransportFailure() async throws {
        let log = NetworkRequestLog(capacity: 10)
        let serverError = NetworkConnectivityProbe(
            environment: .simulatorDevelopment(),
            transport: StubTransport(.respond(status: 502, body: "")),
            log: log
        )
        let first = await serverError.run()
        XCTAssertFalse(first.reachable)
        XCTAssertEqual(first.statusCode, 502)
        XCTAssertEqual(first.failureCategory, "server")

        let timeout = NetworkConnectivityProbe(
            environment: .simulatorDevelopment(),
            transport: StubTransport(.fail(URLError(.timedOut))),
            log: log
        )
        let second = await timeout.run()
        XCTAssertFalse(second.reachable)
        XCTAssertNil(second.statusCode)
        XCTAssertEqual(second.failureCategory, "timeout")
        XCTAssertEqual(log.snapshot().count, 2)
    }
}

private actor StubTransport: HTTPTransport {
    enum Behavior: Sendable {
        case respond(status: Int, body: String)
        case fail(URLError)
    }

    private let behavior: Behavior
    private var last: URLRequest?

    init(_ behavior: Behavior) {
        self.behavior = behavior
    }

    func lastRequest() -> URLRequest? { last }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        last = request
        switch behavior {
        case .respond(let status, let body):
            let response = HTTPURLResponse(
                url: try XCTUnwrap(request.url), statusCode: status, httpVersion: nil, headerFields: nil
            )!
            return (Data(body.utf8), response)
        case .fail(let error):
            throw error
        }
    }
}
