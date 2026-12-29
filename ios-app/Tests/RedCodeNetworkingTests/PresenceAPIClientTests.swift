import XCTest
@testable import RedCodeNetworking

final class PresenceAPIClientTests: XCTestCase {
    func testFetchPresencePostsUserIDsAndDecodesOnlineAndLastSeen() async throws {
        let transport = PresenceScriptedTransport(status: 200, body: """
        {"presence":[
          {"user_id":"u1","online":true,"last_seen_at":null},
          {"user_id":"u2","online":false,"last_seen_at":"2026-11-15T08:30:00.123Z"},
          {"user_id":"u3","online":false,"last_seen_at":"2026-11-15T08:00:00Z"}
        ]}
        """)
        let client = PresenceAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let result = try await client.fetchPresence(userIDs: ["u1", "u2", "u3", "u4"], token: "tok")

        let request = try XCTUnwrap(transport.requests.first)
        XCTAssertEqual(request.url?.absoluteString, "http://127.0.0.1:8010/users/presence")
        XCTAssertEqual(request.httpMethod, "POST")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer tok")
        let body = try XCTUnwrap(JSONSerialization.jsonObject(with: try XCTUnwrap(request.httpBody)) as? [String: Any])
        XCTAssertEqual(body["user_ids"] as? [String], ["u1", "u2", "u3", "u4"])

        XCTAssertEqual(result.map(\.userID), ["u1", "u2", "u3"])
        XCTAssertTrue(result[0].online)
        XCTAssertNil(result[0].lastSeenAt)
        XCTAssertEqual(try XCTUnwrap(result[1].lastSeenAt).timeIntervalSince1970, 1_794_731_400.123, accuracy: 0.001)
        XCTAssertEqual(try XCTUnwrap(result[2].lastSeenAt).timeIntervalSince1970, 1_794_729_600, accuracy: 0.001)
    }

    func testEmptyUserIDsSkipsRequest() async throws {
        let transport = PresenceScriptedTransport(status: 200, body: #"{"presence":[]}"#)
        let client = PresenceAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let result = try await client.fetchPresence(userIDs: [], token: "tok")

        XCTAssertTrue(result.isEmpty)
        XCTAssertTrue(transport.requests.isEmpty)
    }

    func testOldServerReturns404AsNotFoundFailure() async throws {
        let transport = PresenceScriptedTransport(status: 404, body: "Not Found")
        let client = PresenceAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        do {
            _ = try await client.fetchPresence(userIDs: ["u1"], token: "tok")
            XCTFail("expected 404")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.statusCode, 404)
            XCTAssertEqual(failure.kind, .notFound)
        }
    }

    func testResponseInsideDataEnvelopeAlsoDecodes() throws {
        let data = Data(#"{"success":true,"data":{"presence":[{"user_id":"u1","online":true}]}}"#.utf8)
        let response = try JSONDecoder().decode(PresenceQueryResponse.self, from: data)
        XCTAssertEqual(response.presence, [UserPresence(userID: "u1", online: true)])
    }
}

private final class PresenceScriptedTransport: HTTPTransport, @unchecked Sendable {
    private let lock = NSLock()
    private let status: Int
    private let body: String
    private var recorded: [URLRequest] = []

    init(status: Int, body: String) {
        self.status = status
        self.body = body
    }

    var requests: [URLRequest] {
        lock.lock(); defer { lock.unlock() }
        return recorded
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        lock.withLock { recorded.append(request) }
        let http = HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: "HTTP/1.1", headerFields: [:])!
        return (Data(body.utf8), http)
    }
}
