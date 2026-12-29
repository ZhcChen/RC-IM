import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

/// 018 T091：共享 `APIClient` 收到 401 时经 `AccessTokenRecovery` 刷新令牌并只重试一次。
final class APIClientTokenRecoveryTests: XCTestCase {
    private struct Me: Decodable, Equatable, Sendable { let id: String }

    func testUnauthorizedRequestRetriesOnceWithRecoveredToken() async throws {
        let transport = TokenAwareTransport(validToken: "new-access")
        let recovery = AccessTokenRecovery()
        let recorder = RejectionRecorder(answer: "new-access")
        recovery.setHandler { await recorder.recover($0) }
        let client = APIClient(environment: environment(recovery), transport: transport, requestLog: nil)

        let me: Me = try await client.get(APIEndpoint(path: "/users/me"), bearerToken: "old-access")

        XCTAssertEqual(me, Me(id: "u1"))
        let tokens = await transport.authorizations
        XCTAssertEqual(tokens, ["Bearer old-access", "Bearer new-access"])
        let rejections = await recorder.rejections
        XCTAssertEqual(rejections, [AccessTokenRejection(rejectedToken: "old-access", serverCode: 40003, message: "令牌已过期，请重新登录")])
    }

    func testRetryRejectedAgainThrowsWithoutSecondRecovery() async throws {
        // 换来的令牌仍被拒：只重试一次就抛出，不再进入恢复（不死循环）。
        let transport = TokenAwareTransport(validToken: "never")
        let recovery = AccessTokenRecovery()
        let recorder = RejectionRecorder(answer: "new-access")
        recovery.setHandler { await recorder.recover($0) }
        let client = APIClient(environment: environment(recovery), transport: transport, requestLog: nil)

        do {
            let _: Me = try await client.get(APIEndpoint(path: "/users/me"), bearerToken: "old-access")
            XCTFail("expected 401")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.statusCode, 401)
        }
        let requestCount = await transport.authorizations.count
        let recoveryCount = await recorder.rejections.count
        XCTAssertEqual(requestCount, 2)
        XCTAssertEqual(recoveryCount, 1)
    }

    func testUnrecoverableRejectionThrowsOriginalFailure() async throws {
        let transport = TokenAwareTransport(validToken: "new-access")
        let recovery = AccessTokenRecovery()
        let recorder = RejectionRecorder(answer: nil)
        recovery.setHandler { await recorder.recover($0) }
        let client = APIClient(environment: environment(recovery), transport: transport, requestLog: nil)

        do {
            try await client.postNoResponse(APIEndpoint(method: .post, path: "/rooms/r1/read"), bearerToken: "old-access")
            XCTFail("expected 401")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .unauthorized)
            XCTAssertEqual(failure.serverCode, 40003)
        }
        let requestCount = await transport.authorizations.count
        XCTAssertEqual(requestCount, 1)
    }

    func testBareMiddleware401IsRecovered() async throws {
        // 中间件裸 401 没有响应体也没有业务码。
        let transport = TokenAwareTransport(validToken: "new-access", rejectionBody: Data())
        let recovery = AccessTokenRecovery()
        let recorder = RejectionRecorder(answer: "new-access")
        recovery.setHandler { await recorder.recover($0) }
        let client = APIClient(environment: environment(recovery), transport: transport, requestLog: nil)

        let me: Me = try await client.get(APIEndpoint(path: "/users/me"), bearerToken: "old-access")

        XCTAssertEqual(me.id, "u1")
        let rejections = await recorder.rejections
        XCTAssertEqual(rejections.first?.serverCode, nil)
    }

    func testNonTokenRejectionsAreNotRecovered() async throws {
        let recovery = AccessTokenRecovery()
        let recorder = RejectionRecorder(answer: "new-access")
        recovery.setHandler { await recorder.recover($0) }

        // 40004 账号或密码错误（如修改密码时旧密码错误）不是令牌失效。
        let credentials = TokenAwareTransport(
            validToken: "x",
            rejectionBody: Data(#"{"code":40004,"message":"用户名或密码错误"}"#.utf8)
        )
        await assertThrows(APIClient(environment: environment(recovery), transport: credentials, requestLog: nil), bearer: "old-access")
        // 没有携带令牌的请求（登录、刷新本身）不触发恢复。
        let anonymous = TokenAwareTransport(validToken: "x")
        await assertThrows(APIClient(environment: environment(recovery), transport: anonymous, requestLog: nil), bearer: nil)
        // 403 不是令牌失效。
        let forbidden = TokenAwareTransport(validToken: "x", rejectionStatus: 403, rejectionBody: Data(#"{"code":40301,"message":"x"}"#.utf8))
        await assertThrows(APIClient(environment: environment(recovery), transport: forbidden, requestLog: nil), bearer: "old-access")

        let recoveryCount = await recorder.rejections.count
        XCTAssertEqual(recoveryCount, 0)
    }

    func testEnvironmentWithoutRecoveryKeepsPreviousBehavior() async throws {
        let transport = TokenAwareTransport(validToken: "new-access")
        let client = APIClient(environment: environment(nil), transport: transport, requestLog: nil)

        await assertThrows(client, bearer: "old-access")
        let requestCount = await transport.authorizations.count
        XCTAssertEqual(requestCount, 1)
    }

    func testEnvironmentEqualityComparesRecoveryIdentity() {
        let recovery = AccessTokenRecovery()
        XCTAssertEqual(environment(recovery), environment(recovery))
        XCTAssertEqual(environment(nil), environment(nil))
        XCTAssertNotEqual(environment(recovery), environment(AccessTokenRecovery()))
    }

    // MARK: - helpers

    private func environment(_ recovery: AccessTokenRecovery?) -> RedCodeEnvironment {
        RedCodeEnvironment.simulatorDevelopment().withAccessTokenRecovery(recovery)
    }

    private func assertThrows(_ client: APIClient, bearer: String?, file: StaticString = #filePath, line: UInt = #line) async {
        do {
            let _: Me = try await client.get(APIEndpoint(path: "/users/me"), bearerToken: bearer)
            XCTFail("expected failure", file: file, line: line)
        } catch {}
    }
}

/// 只接受 `validToken` 的传输替身：其它令牌返回 401（默认 40003 令牌过期）。
private actor TokenAwareTransport: HTTPTransport {
    private let validToken: String
    private let rejectionStatus: Int
    private let rejectionBody: Data
    private(set) var authorizations: [String] = []

    init(
        validToken: String,
        rejectionStatus: Int = 401,
        rejectionBody: Data = Data(#"{"code":40003,"message":"令牌已过期，请重新登录"}"#.utf8)
    ) {
        self.validToken = validToken
        self.rejectionStatus = rejectionStatus
        self.rejectionBody = rejectionBody
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let authorization = request.value(forHTTPHeaderField: "Authorization") ?? ""
        authorizations.append(authorization)
        let ok = authorization == "Bearer \(validToken)"
        let response = HTTPURLResponse(
            url: request.url!,
            statusCode: ok ? 200 : rejectionStatus,
            httpVersion: "HTTP/1.1",
            headerFields: [:]
        )!
        return (ok ? Data(#"{"id":"u1"}"#.utf8) : rejectionBody, response)
    }
}

private actor RejectionRecorder {
    private let answer: String?
    private(set) var rejections: [AccessTokenRejection] = []

    init(answer: String?) {
        self.answer = answer
    }

    func recover(_ rejection: AccessTokenRejection) -> String? {
        rejections.append(rejection)
        return answer
    }
}
