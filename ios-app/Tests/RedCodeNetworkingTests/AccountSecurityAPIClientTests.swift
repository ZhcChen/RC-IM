import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

final class AccountSecurityAPIClientTests: XCTestCase {
    func testEndpointsMatchBackendRoutes() throws {
        let env = RedCodeEnvironment.simulatorDevelopment()
        XCTAssertEqual(try AccountSecurityAPIEndpoint.authDevices.url(in: env).absoluteString, "http://127.0.0.1:8010/auth/devices")
        XCTAssertEqual(
            try AccountSecurityAPIEndpoint.revokeAuthDevice(deviceID: "d-1").url(in: env).absoluteString,
            "http://127.0.0.1:8010/auth/devices/d-1/revoke"
        )
        XCTAssertEqual(AccountSecurityAPIEndpoint.revokeAuthDevice(deviceID: "d-1").method, .post)
        XCTAssertEqual(
            try AccountSecurityAPIEndpoint.loginHistory(userID: "u-1").url(in: env).absoluteString,
            "http://127.0.0.1:8010/users/u-1/activity/login-history?limit=50"
        )
        XCTAssertEqual(
            try AccountSecurityAPIEndpoint.blockedUsers(limit: 500).url(in: env).absoluteString,
            "http://127.0.0.1:8010/users/blocked?limit=100"
        )
        XCTAssertEqual(
            try AccountSecurityAPIEndpoint.blockedUsers(limit: 0).url(in: env).query,
            "limit=1"
        )
        XCTAssertEqual(AccountSecurityAPIEndpoint.unblock(userID: "u-2").method, .delete)
        XCTAssertEqual(AccountSecurityAPIEndpoint.unblock(userID: "u-2").path, "/users/blocked/u-2")
        // 注销账号：Android `AuthAPIEndpoint.deactivate` = DELETE /users/me。
        XCTAssertEqual(AccountSecurityAPIEndpoint.deactivate.method, .delete)
        XCTAssertEqual(AccountSecurityAPIEndpoint.deactivate.path, "/users/me")
    }

    func testListAuthDevicesDecodesCamelCaseArray() async throws {
        let transport = MineQueueTransport(responses: [
            .json(
                """
                [
                  {"deviceId":"d-1","deviceName":"iOS","platform":"ios","lastSeenAt":"2026-11-05T01:02:03.123456Z","createdAt":"2026-11-01T00:00:00Z","revokedAt":null,"isCurrent":true},
                  {"deviceId":"d-2","deviceName":"","platform":"android","lastSeenAt":"2026-11-04T00:00:00Z","createdAt":"2026-11-01T00:00:00Z","revokedAt":"2026-11-04T01:00:00Z"}
                ]
                """
            ),
        ])
        let client = AccountSecurityAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let devices = try await client.listAuthDevices(token: "tok")

        let recorded = await transport.recordedRequests()
        let request = try XCTUnwrap(recorded.first)
        XCTAssertEqual(request.url?.path, "/auth/devices")
        XCTAssertEqual(request.httpMethod, "GET")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer tok")
        XCTAssertEqual(devices.map(\.deviceID), ["d-1", "d-2"])
        XCTAssertTrue(devices[0].isCurrent)
        XCTAssertTrue(devices[0].isActive)
        XCTAssertFalse(devices[1].isCurrent)
        XCTAssertFalse(devices[1].isActive)
    }

    func testRevokeAuthDeviceSendsPostAndThrowsWhenNotSuccessful() async throws {
        let transport = MineQueueTransport(responses: [
            .json(#"{"success":true}"#),
            .json(#"{"success":false,"message":"设备不存在或已撤销"}"#),
        ])
        let client = AccountSecurityAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        try await client.revokeAuthDevice(token: "tok", deviceID: "d-9")
        do {
            try await client.revokeAuthDevice(token: "tok", deviceID: "d-9")
            XCTFail("success=false 应抛错")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.message, "设备不存在或已撤销")
        }

        let requests = await transport.recordedRequests()
        XCTAssertEqual(requests.first?.url?.path, "/auth/devices/d-9/revoke")
        XCTAssertEqual(requests.first?.httpMethod, "POST")
    }

    func testLoginHistoryDecodesSnakeCaseAndFlattensInfoObjects() async throws {
        let transport = MineQueueTransport(responses: [
            .json(
                """
                [
                  {"id":"h1","user_id":"u-1","ip_address":"10.0.0.8","user_agent":"RedCode","login_method":"password","login_at":"2026-11-05T01:02:03Z","logout_at":null,"session_duration":null,"success":true,"failure_reason":null,"device_info":{"device_name":"iPhone 15","platform":"ios"},"location_info":{"city":"上海"}},
                  {"id":"h2","user_id":"u-1","ip_address":"10.0.0.9","login_method":"refresh","login_at":"2026-11-05T01:05:03Z","success":false,"failure_reason":"密码错误","device_info":null,"location_info":{"region":"Shanghai"}}
                ]
                """
            ),
        ])
        let client = AccountSecurityAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let records = try await client.loginHistory(token: "tok", userID: "u-1", limit: 50)

        let recorded = await transport.recordedRequests()
        let request = try XCTUnwrap(recorded.first)
        XCTAssertEqual(request.url?.path, "/users/u-1/activity/login-history")
        XCTAssertEqual(request.url?.query, "limit=50")
        XCTAssertEqual(records.count, 2)
        XCTAssertEqual(records[0].deviceName, "iPhone 15")
        XCTAssertEqual(records[0].platform, "ios")
        XCTAssertEqual(records[0].locationCity, "上海")
        XCTAssertTrue(records[0].success)
        XCTAssertNil(records[1].deviceName)
        XCTAssertEqual(records[1].locationCity, "Shanghai")
        XCTAssertFalse(records[1].success)
        XCTAssertEqual(records[1].failureReason, "密码错误")
    }

    /// iOS 审查 M2：私聊信息页按黑名单接口判断对方是否已拉黑，分页查找（limit=100 + offset）。
    func testIsUserBlockedPagesThroughBlockedList() async throws {
        let page1 = (0..<100).map { #"{"userId":"x\#($0)","username":"x\#($0)"}"# }.joined(separator: ",")
        let transport = MineQueueTransport(responses: [
            .json(#"{"items":[\#(page1)],"total":101}"#),
            .json(#"{"items":[{"userId":"target","username":"t"}],"total":101}"#),
            .json(#"{"items":[{"userId":"b1","username":"bob"}],"total":1}"#),
        ])
        let client = FriendAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let blocked = try await client.isUserBlocked(userID: "target", token: "tok")
        let notBlocked = try await client.isUserBlocked(userID: "target", token: "tok")

        XCTAssertTrue(blocked, "第二页里找到")
        XCTAssertFalse(notBlocked, "最后一页不足 100 条即停止")
        let requests = await transport.recordedRequests()
        XCTAssertEqual(requests.map { $0.url?.query }, ["limit=100&offset=0", "limit=100&offset=100", "limit=100&offset=0"])
        XCTAssertEqual(requests.first?.url?.path, "/users/blocked")
    }

    func testBlockedUsersListAndUnblock() async throws {
        let transport = MineQueueTransport(responses: [
            .json(#"{"items":[{"userId":"b1","username":"bob","nickname":"Bobby","avatarUrl":null,"signature":null,"blockedAt":"2026-11-05T00:00:00Z"},{"userId":"b2","username":"carol","nickname":null,"blockedAt":"2026-11-05T00:00:00Z"}],"total":2}"#),
            .json(#"{"success":true}"#),
        ])
        let client = AccountSecurityAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let users = try await client.listBlockedUsers(token: "tok", limit: 50)
        try await client.unblockUser(token: "tok", userID: "b1")

        let requests = await transport.recordedRequests()
        XCTAssertEqual(requests[0].url?.path, "/users/blocked")
        XCTAssertEqual(requests[0].url?.query, "limit=50")
        XCTAssertEqual(requests[1].url?.path, "/users/blocked/b1")
        XCTAssertEqual(requests[1].httpMethod, "DELETE")
        XCTAssertEqual(users.map(\.displayName), ["Bobby", "carol"])
    }

    func testDeactivateUsesDeleteMeAndPropagatesFailures() async throws {
        let transport = MineQueueTransport(responses: [
            .json(#"{"success":true,"message":"Account deactivated"}"#),
            .json(#"{"success":false,"message":"拒绝"}"#),
            .status(500, #"{"message":"boom"}"#),
        ])
        let client = AccountSecurityAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let message = try await client.deactivateAccount(token: "tok")
        XCTAssertEqual(message, "Account deactivated")

        do {
            _ = try await client.deactivateAccount(token: "tok")
            XCTFail("success=false 应抛错")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.message, "拒绝")
        }
        do {
            _ = try await client.deactivateAccount(token: "tok")
            XCTFail("HTTP 500 应抛错")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.statusCode, 500)
        }

        let requests = await transport.recordedRequests()
        XCTAssertEqual(requests.first?.httpMethod, "DELETE")
        XCTAssertEqual(requests.first?.url?.path, "/users/me")
    }

    func testLoginRequestCarriesDeviceNameAndPlatform() throws {
        let login = try AccountLoginRequest(username: "Bear", password: "secret1", deviceName: " iOS ", platform: "ios")
        let body = try XCTUnwrap(JSONSerialization.jsonObject(with: JSONEncoder().encode(login)) as? [String: String])
        XCTAssertEqual(body["username"], "bear")
        XCTAssertEqual(body["device_name"], "iOS")
        XCTAssertEqual(body["platform"], "ios")

        let plain = try AccountLoginRequest(username: "bear", password: "secret1")
        let plainBody = try XCTUnwrap(JSONSerialization.jsonObject(with: JSONEncoder().encode(plain)) as? [String: String])
        XCTAssertNil(plainBody["device_name"])
        XCTAssertNil(plainBody["platform"])
    }

    func testAuthClientSendsIosPlatformOnLogin() async throws {
        let transport = MineQueueTransport(responses: [
            .json(#"{"token":"t","refresh_token":"r","user":{"id":"u1","username":"bear"}}"#),
        ])
        let client = AuthAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        _ = try await client.login(username: "bear", password: "secret1")

        let recorded = await transport.recordedRequests()
        let request = try XCTUnwrap(recorded.first)
        let body = try XCTUnwrap(JSONSerialization.jsonObject(with: try XCTUnwrap(request.httpBody)) as? [String: String])
        // 默认值随编译目标：iOS 构建为 ios / iOS（改造前原值），macOS 宿主为 macos / Mac。
        XCTAssertEqual(body["platform"], ClientPlatform.current.identifier)
        XCTAssertEqual(body["device_name"], ClientPlatform.current.defaultDeviceName)
        #if os(iOS)
        XCTAssertEqual(body["platform"], "ios")
        XCTAssertEqual(body["device_name"], "iOS")
        #else
        XCTAssertEqual(body["platform"], "macos")
        XCTAssertEqual(body["device_name"], "Mac")
        #endif
    }
}

private struct MineQueueResponse: Sendable {
    let statusCode: Int
    let body: Data

    static func json(_ text: String) -> MineQueueResponse {
        MineQueueResponse(statusCode: 200, body: Data(text.utf8))
    }

    static func status(_ code: Int, _ text: String) -> MineQueueResponse {
        MineQueueResponse(statusCode: code, body: Data(text.utf8))
    }
}

private actor MineQueueTransport: HTTPTransport {
    private var responses: [MineQueueResponse]
    private var requests: [URLRequest] = []

    init(responses: [MineQueueResponse]) {
        self.responses = responses
    }

    func recordedRequests() -> [URLRequest] { requests }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        requests.append(request)
        let next = responses.isEmpty ? MineQueueResponse.json("{}") : responses.removeFirst()
        let url = try XCTUnwrap(request.url)
        let response = try XCTUnwrap(
            HTTPURLResponse(url: url, statusCode: next.statusCode, httpVersion: nil, headerFields: nil)
        )
        return (next.body, response)
    }
}
