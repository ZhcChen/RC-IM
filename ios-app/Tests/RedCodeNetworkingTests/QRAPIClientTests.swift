import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

final class QRAPIClientTests: XCTestCase {
    func testFetchSessionBuildsAnonymousGetAndDecodesStatus() async throws {
        let transport = QRMockTransport(data: Data(#"{"status":"pending"}"#.utf8))
        let client = QRAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let info = try await client.fetchSession(qrID: "abc")

        let recorded = await transport.lastRequest
        let request = try XCTUnwrap(recorded)
        XCTAssertEqual(request.httpMethod, "GET")
        XCTAssertEqual(request.url?.absoluteString, "http://127.0.0.1:8010/auth/qr/sessions/abc")
        XCTAssertNil(request.value(forHTTPHeaderField: "Authorization"))
        XCTAssertEqual(info.status, .pending)
        XCTAssertNil(info.loginCode)
    }

    func testSessionStatusMapsKnownAndUnknownValues() throws {
        func decode(_ status: String) throws -> QRSessionStatus {
            try JSONDecoder().decode(QRSessionStatusInfo.self, from: Data(#"{"status":"\#(status)"}"#.utf8)).status
        }
        XCTAssertEqual(try decode("confirmed"), .confirmed)
        XCTAssertEqual(try decode("CANCELLED"), .cancelled)
        XCTAssertEqual(try decode("expired"), .expired)
        XCTAssertEqual(try decode("weird"), .unknown)
    }

    func testConfirmSendsBearerAndSnakeCaseBody() async throws {
        let transport = QRMockTransport(data: Data(#"{"success":true}"#.utf8))
        let client = QRAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        try await client.confirm(qrID: "abc", deviceName: " iPhone ", platform: "ios", token: "tok")

        let recorded = await transport.lastRequest
        let request = try XCTUnwrap(recorded)
        XCTAssertEqual(request.httpMethod, "POST")
        XCTAssertEqual(request.url?.path, "/auth/qr/sessions/abc/confirm")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer tok")
        let body = try XCTUnwrap(request.httpBody)
        let object = try XCTUnwrap(try JSONSerialization.jsonObject(with: body) as? [String: String])
        XCTAssertEqual(object, ["device_name": "iPhone", "platform": "ios"])
    }

    func testConfirmFailsWhenServerReportsUnsuccessful() async {
        let transport = QRMockTransport(data: Data(#"{"success":false}"#.utf8))
        let client = QRAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))
        do {
            try await client.confirm(qrID: "abc", deviceName: nil, platform: nil, token: "tok")
            XCTFail("expected failure")
        } catch {
            XCTAssertEqual(error as? RedCodeError, .validation("确认扫码登录失败"))
        }
    }

    func testCancelIsAnonymousPost() async throws {
        let transport = QRMockTransport(data: Data(#"{"success":true}"#.utf8))
        let client = QRAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        try await client.cancel(qrID: "abc")

        let recorded = await transport.lastRequest
        let request = try XCTUnwrap(recorded)
        XCTAssertEqual(request.httpMethod, "POST")
        XCTAssertEqual(request.url?.path, "/auth/qr/sessions/abc/cancel")
        XCTAssertNil(request.value(forHTTPHeaderField: "Authorization"))
    }

    func testBlankQrIDIsRejectedWithoutRequest() async {
        let transport = QRMockTransport(data: Data())
        let client = QRAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))
        do {
            _ = try await client.fetchSession(qrID: "  ")
            XCTFail("expected failure")
        } catch {
            XCTAssertEqual(error as? RedCodeError, .validation("二维码会话不存在"))
        }
        let last = await transport.lastRequest
        XCTAssertNil(last)
    }

    func testFetchUserCardDecodesSnakeCaseFields() async throws {
        let transport = QRMockTransport(
            data: Data(
                """
                {"id":"u1","nickname":"  ","username":"bob","avatar_url":"/users/u1/avatar",
                 "is_friend":false,"is_self":false,"has_pending_request":true,"pending_direction":"incoming"}
                """.utf8
            )
        )
        let client = QRAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let card = try await client.fetchUserCard(userID: "u1", token: "tok")

        let recorded = await transport.lastRequest
        let request = try XCTUnwrap(recorded)
        XCTAssertEqual(request.url?.path, "/users/u1/card")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer tok")
        XCTAssertEqual(card.displayName, "bob")
        XCTAssertEqual(card.avatarURL, "/users/u1/avatar")
        XCTAssertTrue(card.hasPendingRequest)
        XCTAssertEqual(card.pendingDirection, .incoming)
        XCTAssertFalse(card.isFriend)
    }

    func testFetchUserCardMapsHTTPStatusToFailureKind() async {
        for (status, kind) in [(403, NetworkFailureKind.forbidden), (404, .notFound), (500, .server)] {
            let transport = QRMockTransport(data: Data(#"{"message":"x"}"#.utf8), statusCode: status)
            let client = QRAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))
            do {
                _ = try await client.fetchUserCard(userID: "u1", token: "tok")
                XCTFail("expected failure")
            } catch {
                XCTAssertEqual((error as? NetworkFailure)?.kind, kind)
            }
        }
    }
}

private actor QRMockTransport: HTTPTransport {
    private let data: Data
    private let statusCode: Int
    private(set) var lastRequest: URLRequest?

    init(data: Data, statusCode: Int = 200) {
        self.data = data
        self.statusCode = statusCode
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        lastRequest = request
        let response = HTTPURLResponse(url: request.url!, statusCode: statusCode, httpVersion: "HTTP/1.1", headerFields: [:])!
        return (data, response)
    }
}
