import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

final class APIClientTests: XCTestCase {
    func testPostEncodesJSONBodyAndHeaders() async throws {
        let transport = MockHTTPTransport(
            data: Data(
                """
                {"token":"access-token","refresh_token":"refresh-token","user":{"id":"u1","username":"bear"}}
                """.utf8
            ),
            statusCode: 200
        )
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport)

        let session = try await client.post(
            AuthAPIEndpoint.login,
            body: try AccountLoginRequest(username: " Bear ", password: "secret123"),
            as: AuthSession.self
        )

        let recordedRequest = await transport.recordedLastRequest()
        let request = try XCTUnwrap(recordedRequest)
        let body = try XCTUnwrap(request.httpBody)
        let json = try XCTUnwrap(JSONSerialization.jsonObject(with: body) as? [String: String])

        XCTAssertEqual(request.url?.absoluteString, "http://127.0.0.1:8010/auth/login")
        XCTAssertEqual(request.httpMethod, "POST")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Accept"), "application/json")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Content-Type"), "application/json")
        XCTAssertEqual(json["username"], "bear")
        XCTAssertEqual(json["password"], "secret123")
        XCTAssertEqual(session.token, "access-token")
        XCTAssertEqual(session.refreshToken, "refresh-token")
        XCTAssertEqual(session.user.username, "bear")
    }

    func testRequestsCarryAppLanguageHeader() async throws {
        let transport = MockHTTPTransport(data: Data(#"{"id":"u1","username":"bear"}"#.utf8), statusCode: 200)
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport)
        _ = try await client.get(AuthAPIEndpoint.me, bearerToken: "t", as: AuthUser.self)
        let recorded = await transport.recordedLastRequest()
        let request = try XCTUnwrap(recorded)
        XCTAssertEqual(request.value(forHTTPHeaderField: "X-App-Lang"), "es")
        XCTAssertNil(request.value(forHTTPHeaderField: "X-App-Edition"), "默认环境不带额外头（iOS 不变）")
        XCTAssertTrue(RedCodeEnvironment.simulatorDevelopment().additionalHTTPHeaders.isEmpty)
    }

    /// T051：`X-App-Lang` 每次请求按当前 `ServerMessageLanguage` 取值（界面语言切换后立即生效）。
    func testAppLanguageHeaderFollowsServerMessageLanguage() async throws {
        defer { ServerMessageLanguage.update(uiLanguageTag: "es") }
        let transport = MockHTTPTransport(data: Data(#"{"id":"u1","username":"bear"}"#.utf8), statusCode: 200)
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport)

        XCTAssertEqual(ServerMessageLanguage.update(uiLanguageTag: "zh-CN"), "zh")
        _ = try await client.get(AuthAPIEndpoint.me, bearerToken: "t", as: AuthUser.self)
        var recorded = await transport.recordedLastRequest()
        XCTAssertEqual(try XCTUnwrap(recorded).value(forHTTPHeaderField: "X-App-Lang"), "zh")

        XCTAssertEqual(ServerMessageLanguage.update(uiLanguageTag: "fr"), "es", "服务端不支持的语言回落 es")
        _ = try await client.get(AuthAPIEndpoint.me, bearerToken: "t", as: AuthUser.self)
        recorded = await transport.recordedLastRequest()
        XCTAssertEqual(try XCTUnwrap(recorded).value(forHTTPHeaderField: "X-App-Lang"), "es")
    }

    /// 018 T036：组合根在环境上注入的额外头写到每个请求上，同名覆盖默认值（桌面中文特供版 `X-App-Lang: zh`）。
    func testEnvironmentAdditionalHeadersOverrideDefaults() async throws {
        let transport = MockHTTPTransport(data: Data(#"{"id":"u1","username":"bear"}"#.utf8), statusCode: 200)
        let environment = RedCodeEnvironment.simulatorDevelopment()
            .addingHTTPHeaders(["X-App-Edition": "normal", "X-App-Lang": "es"])
            .addingHTTPHeaders(["X-App-Edition": "zh", "X-App-Lang": "zh"])
        let client = APIClient(environment: environment, transport: transport)
        _ = try await client.post(
            AuthAPIEndpoint.login, body: try AccountLoginRequest(username: "bear", password: "secret123"), as: AuthUser.self
        )
        let last = await transport.recordedLastRequest()
        let request = try XCTUnwrap(last)
        XCTAssertEqual(request.value(forHTTPHeaderField: "X-App-Lang"), "zh")
        XCTAssertEqual(request.value(forHTTPHeaderField: "X-App-Edition"), "zh")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Accept"), "application/json")
        XCTAssertNotEqual(environment, RedCodeEnvironment.simulatorDevelopment())
    }

    func testGetInjectsBearerToken() async throws {
        let transport = MockHTTPTransport(
            data: Data(#"{"id":"u1","username":"bear"}"#.utf8),
            statusCode: 200
        )
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport)

        let user = try await client.get(
            AuthAPIEndpoint.me,
            bearerToken: "access-token",
            as: AuthUser.self
        )

        let recordedRequest = await transport.recordedLastRequest()
        let request = try XCTUnwrap(recordedRequest)
        XCTAssertEqual(request.httpMethod, "GET")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer access-token")
        XCTAssertNil(request.httpBody)
        XCTAssertEqual(user.id, "u1")
    }

    func testHTTPErrorUsesBackendMessage() async throws {
        let transport = MockHTTPTransport(
            data: Data(#"{"message":"账号或密码错误"}"#.utf8),
            statusCode: 401
        )
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport)

        do {
            _ = try await client.get(AuthAPIEndpoint.me, as: AuthUser.self)
            XCTFail("Expected request to throw")
        } catch let error as NetworkFailure {
            XCTAssertEqual(error.kind, .unauthorized)
            XCTAssertEqual(error.statusCode, 401)
            XCTAssertEqual(error.message, "账号或密码错误")
            XCTAssertFalse(error.isUserRecoverable)
        } catch {
            XCTFail("Unexpected error: \(error)")
        }
    }

    func testHTTPErrorCarriesServerErrorCode() async throws {
        let transport = MockHTTPTransport(
            data: Data(#"{"code":40305,"message":"无权查看该成员资料","details":null}"#.utf8),
            statusCode: 403
        )
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport)

        do {
            _ = try await client.get(AuthAPIEndpoint.me, as: AuthUser.self)
            XCTFail("Expected request to throw")
        } catch let error as NetworkFailure {
            XCTAssertEqual(error.kind, .forbidden)
            XCTAssertEqual(error.statusCode, 403)
            XCTAssertEqual(error.serverCode, 40305)
            XCTAssertTrue(error.isMemberProfileRestricted)
            XCTAssertEqual(error.message, "无权查看该成员资料")
        }
    }

    func testErrorCodeParsingToleratesMissingStringAndBool() {
        XCTAssertNil(APIClient.errorCode(from: Data()))
        XCTAssertNil(APIClient.errorCode(from: Data(#"{"message":"x"}"#.utf8)))
        XCTAssertNil(APIClient.errorCode(from: Data(#"{"code":true}"#.utf8)))
        XCTAssertNil(APIClient.errorCode(from: Data("not json".utf8)))
        XCTAssertEqual(APIClient.errorCode(from: Data(#"{"code":"40305"}"#.utf8)), 40305)
        XCTAssertEqual(APIClient.errorCode(from: Data(#"{"code":40301}"#.utf8)), 40301)
        XCTAssertFalse(NetworkFailure.http(statusCode: 403, message: "x", serverCode: 40301).isMemberProfileRestricted)
        XCTAssertFalse(NetworkFailure.http(statusCode: 403, message: "x").isMemberProfileRestricted)
    }

    func testInvalidJSONResponseIsNetworkDecodeError() async throws {
        let transport = MockHTTPTransport(data: Data("{".utf8), statusCode: 200)
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport)

        do {
            _ = try await client.get(AuthAPIEndpoint.me, as: AuthUser.self)
            XCTFail("Expected decode failure")
        } catch let error as NetworkFailure {
            XCTAssertEqual(error, NetworkFailure(kind: .decoding, message: "响应解析失败"))
            XCTAssertFalse(error.isUserRecoverable)
        } catch {
            XCTFail("Unexpected error: \(error)")
        }
    }

    func testTransportFailureIsWrappedAsNetworkError() async throws {
        let transport = ThrowingHTTPTransport(error: URLError(.notConnectedToInternet))
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport)

        do {
            _ = try await client.get(AuthAPIEndpoint.me, as: AuthUser.self)
            XCTFail("Expected transport failure")
        } catch let error as NetworkFailure {
            XCTAssertEqual(error.kind, .offline)
            XCTAssertTrue(error.isUserRecoverable)
            XCTAssertEqual(error.recoverySuggestion, "检查网络连接后重试")
        } catch {
            XCTFail("Unexpected error: \(error)")
        }
    }

    /// T051 审查 F2：非 JSON 错误体（网关 HTML）不当服务端原文，message 回落为 `HTTP n`。
    func testNonJSONErrorBodyIsNotUsedAsMessage() async throws {
        let transport = MockHTTPTransport(
            data: Data("<html><head><title>413 Request Entity Too Large</title></head><body>nginx</body></html>".utf8),
            statusCode: 413
        )
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport)
        do {
            _ = try await client.get(AuthAPIEndpoint.me, as: AuthUser.self)
            XCTFail("Expected failure")
        } catch let error as NetworkFailure {
            XCTAssertEqual(error.statusCode, 413)
            XCTAssertEqual(error.message, "HTTP 413")
        }
    }

    func testServerErrorsAreUserRecoverable() async throws {
        let transport = MockHTTPTransport(
            data: Data(#"{"detail":"服务繁忙"}"#.utf8),
            statusCode: 503
        )
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport)

        do {
            _ = try await client.get(AuthAPIEndpoint.me, as: AuthUser.self)
            XCTFail("Expected server failure")
        } catch let error as NetworkFailure {
            XCTAssertEqual(error.kind, .server)
            XCTAssertEqual(error.statusCode, 503)
            XCTAssertEqual(error.message, "服务繁忙")
            XCTAssertTrue(error.isUserRecoverable)
            XCTAssertEqual(error.recoverySuggestion, "服务暂时不可用，请稍后重试")
        } catch {
            XCTFail("Unexpected error: \(error)")
        }
    }

    func testNoResponseAcceptsSuccessStatus() async throws {
        let transport = MockHTTPTransport(data: Data(), statusCode: 204)
        let client = APIClient(environment: .simulatorDevelopment(), transport: transport)

        try await client.postNoResponse(
            AuthAPIEndpoint.changePassword,
            body: ChangePasswordRequest(oldPassword: "old-password", newPassword: "new-password"),
            bearerToken: "access-token"
        )

        let recordedRequest = await transport.recordedLastRequest()
        let request = try XCTUnwrap(recordedRequest)
        XCTAssertEqual(request.url?.absoluteString, "http://127.0.0.1:8010/users/me/password")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer access-token")
    }
}

private actor MockHTTPTransport: HTTPTransport {
    private let data: Data
    private let statusCode: Int
    private(set) var lastRequest: URLRequest?

    init(data: Data, statusCode: Int) {
        self.data = data
        self.statusCode = statusCode
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        lastRequest = request
        let response = HTTPURLResponse(
            url: request.url!,
            statusCode: statusCode,
            httpVersion: "HTTP/1.1",
            headerFields: [:]
        )!
        return (data, response)
    }

    func recordedLastRequest() -> URLRequest? {
        lastRequest
    }
}

private struct ThrowingHTTPTransport: HTTPTransport {
    let error: Error

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        throw error
    }
}
