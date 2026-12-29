import XCTest
@testable import RedCodeNetworking

private final class RedeemRecordingTransport: HTTPTransport, @unchecked Sendable {
    struct Response {
        let status: Int
        let body: String
        var headers: [String: String] = [:]
    }

    private let lock = NSLock()
    private var responses: [Response]
    private var requests: [URLRequest] = []
    private let error: Error?

    init(_ responses: [Response], error: Error? = nil) {
        self.responses = responses
        self.error = error
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let response: Response = lock.withLock {
            requests.append(request)
            return responses.isEmpty ? Response(status: 200, body: "{}") : responses.removeFirst()
        }
        if let error { throw error }
        let http = HTTPURLResponse(url: request.url!, statusCode: response.status, httpVersion: nil, headerFields: response.headers)!
        return (Data(response.body.utf8), http)
    }

    func recorded() -> [URLRequest] { lock.withLock { requests } }
}

/// 023 兑换码：接口编码 / 解码、规范化与错误码映射（合同见 specs/023-redeem-codes/plan.md）。
final class RedeemCodeAPITests: XCTestCase {
    private func client(_ responses: [RedeemRecordingTransport.Response], error: Error? = nil) -> (RedeemCodeAPIClient, RedeemRecordingTransport) {
        let transport = RedeemRecordingTransport(responses, error: error)
        return (RedeemCodeAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport, requestLog: nil, upgradeSignal: nil)), transport)
    }

    private static let success = #"{"reward_type":"subscription_plan","plan":{"code":"zh_customer","name":"中文客户套餐"},"duration_days":30,"expires_at":"2027-01-06T08:00:00Z","permanent":false,"extended":true}"#

    // MARK: 规范化

    func testNormalizeStripsSpacesDashesAndUppercases() {
        XCTAssertEqual(RedeemCode.normalize("  abcd-efgh jkmn\t-pqrs \n"), "ABCDEFGHJKMNPQRS")
        XCTAssertEqual(RedeemCode.normalize("ab–cd—ef－gh"), "ABCDEFGH", "全角与长短破折号也当分隔符")
        XCTAssertEqual(RedeemCode.normalize(" - - "), "")
        XCTAssertEqual(RedeemCode.normalize("summer2026"), "SUMMER2026")
    }

    func testGroupedEveryFourCharacters() {
        XCTAssertEqual(RedeemCode.grouped("abcdefghjkmnpqrs"), "ABCD-EFGH-JKMN-PQRS")
        XCTAssertEqual(RedeemCode.grouped("ABCD-EFGH-JK"), "ABCD-EFGH-JK")
        XCTAssertEqual(RedeemCode.grouped("abcd"), "ABCD", "不足 5 位不加分隔符")
        XCTAssertEqual(RedeemCode.grouped("abcde"), "ABCD-E")
        XCTAssertEqual(RedeemCode.grouped(""), "")
        // 分组结果再规范化等于原码（显示与提交一致）。
        XCTAssertEqual(RedeemCode.normalize(RedeemCode.grouped("abcdefghjkmnpqrs")), "ABCDEFGHJKMNPQRS")
    }

    // MARK: 请求与成功解码

    func testRedeemPostsNormalizedCodeWithClientHeaders() async throws {
        let (api, transport) = client([.init(status: 200, body: Self.success)])
        let result = try await api.redeem(code: " abcd-efgh-jkmn-pqrs ", token: "t1")
        let request = try XCTUnwrap(transport.recorded().first)
        XCTAssertEqual(request.httpMethod, "POST")
        XCTAssertEqual(request.url?.path, "/api/redeem-codes/redeem")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer t1")
        XCTAssertNotNil(request.value(forHTTPHeaderField: "X-Client-Platform"))
        XCTAssertNotNil(request.value(forHTTPHeaderField: "X-Client-Version"))
        let body = try XCTUnwrap(JSONSerialization.jsonObject(with: XCTUnwrap(request.httpBody)) as? [String: Any])
        XCTAssertEqual(body as? [String: String], ["code": "ABCDEFGHJKMNPQRS"])

        XCTAssertEqual(result.rewardType, "subscription_plan")
        XCTAssertEqual(result.plan, RedeemedPlan(code: "zh_customer", name: "中文客户套餐"))
        XCTAssertEqual(result.durationDays, 30)
        XCTAssertEqual(result.expiresAt, ISO8601DateFormatter().date(from: "2027-01-06T08:00:00Z"))
        XCTAssertFalse(result.permanent)
        XCTAssertTrue(result.extended)
    }

    func testDecodesEnvelopeAndPermanentCode() throws {
        let enveloped = #"{"code":0,"message":"ok","data":{"reward_type":"subscription_plan","plan":{"code":"zh_customer","name":""},"duration_days":null,"expires_at":null,"permanent":true,"extended":false}}"#
        let result = try JSONDecoder().decode(RedeemCodeResult.self, from: Data(enveloped.utf8))
        XCTAssertNil(result.durationDays)
        XCTAssertNil(result.expiresAt)
        XCTAssertTrue(result.permanent)
        XCTAssertFalse(result.extended)
        XCTAssertEqual(result.plan.displayName, "zh_customer", "无名称时显示代码")

        // 缺 permanent / extended 时：无到期即长期，未顺延。
        let minimal = #"{"plan":{"code":"p","name":"P"},"expires_at":"2027-01-06T08:00:00.123Z"}"#
        let decoded = try JSONDecoder().decode(RedeemCodeResult.self, from: Data(minimal.utf8))
        XCTAssertEqual(decoded.rewardType, "subscription_plan")
        XCTAssertFalse(decoded.permanent)
        XCTAssertFalse(decoded.extended)
        XCTAssertNotNil(decoded.expiresAt)
    }

    func testMissingPlanFailsDecoding() async {
        let (api, _) = client([.init(status: 200, body: #"{"reward_type":"subscription_plan"}"#)])
        do {
            _ = try await api.redeem(code: "X", token: "t")
            XCTFail("应解码失败")
        } catch {
            XCTAssertEqual((error as? NetworkFailure)?.kind, .decoding)
            XCTAssertEqual(RedeemCodeFailure(error), .unknown(serverCode: nil))
        }
    }

    // MARK: 错误码映射

    private func failure(status: Int, body: String, headers: [String: String] = [:]) async -> RedeemCodeFailure? {
        let (api, _) = client([.init(status: status, body: body, headers: headers)])
        do {
            _ = try await api.redeem(code: "ABCD", token: "t")
            return nil
        } catch {
            return RedeemCodeFailure(error)
        }
    }

    func testBusinessErrorCodesMapToFailures() async {
        let cases: [(Int, Int, RedeemCodeFailure)] = [
            (404, 40430, .notFound),
            (409, 40930, .notStarted(startsAt: nil)),
            (410, 41031, .expired),
            (410, 41032, .exhausted),
            (410, 41033, .voided),
            (409, 40931, .alreadyRedeemed),
            (409, 40932, .alreadyPermanent),
            (409, 40933, .planUnavailable),
            (429, 42901, .rateLimited(retryAfter: nil)),
            (422, 42201, .invalidFormat),
            (400, 40000, .unknown(serverCode: 40000)),
        ]
        for (status, code, expected) in cases {
            let mapped = await failure(status: status, body: #"{"code":\#(code),"message":"x","details":"x"}"#)
            XCTAssertEqual(mapped, expected, "\(code)")
        }
    }

    func testNotStartedCarriesStartsAt() async {
        let top = await failure(status: 409, body: #"{"code":40930,"message":"x","starts_at":"2027-01-01T08:00:00Z"}"#)
        XCTAssertEqual(top, .notStarted(startsAt: ISO8601DateFormatter().date(from: "2027-01-01T08:00:00Z")))
        let nested = await failure(status: 409, body: #"{"code":40930,"message":"x","details":{"starts_at":"2027-01-01T08:00:00.500Z"}}"#)
        guard case .notStarted(let date?) = nested else { return XCTFail("应带开始时间") }
        XCTAssertEqual(date.timeIntervalSince1970, ISO8601DateFormatter().date(from: "2027-01-01T08:00:00Z")!.timeIntervalSince1970 + 0.5, accuracy: 0.01)
    }

    func testRateLimitReadsRetryAfterHeader() async {
        let seconds = await failure(status: 429, body: #"{"code":42901,"message":"x"}"#, headers: ["Retry-After": "120"])
        XCTAssertEqual(seconds, .rateLimited(retryAfter: 120))
        // 网关裸 429（无业务码）也按限流处理。
        let bare = await failure(status: 429, body: "", headers: ["Retry-After": "30"])
        XCTAssertEqual(bare, .rateLimited(retryAfter: 30))
        let garbage = await failure(status: 429, body: #"{"code":42901}"#, headers: ["Retry-After": "soon"])
        XCTAssertEqual(garbage, .rateLimited(retryAfter: nil))
    }

    func testRetryAfterHTTPDate() {
        let now = ISO8601DateFormatter().date(from: "2026-12-07T08:00:00Z")!
        XCTAssertEqual(NetworkFailure.retryAfterSeconds(header: "Mon, 07 Dec 2026 08:01:30 GMT", now: now), 90)
        XCTAssertEqual(NetworkFailure.retryAfterSeconds(header: "Mon, 07 Dec 2026 07:00:00 GMT", now: now), 0)
        XCTAssertNil(NetworkFailure.retryAfterSeconds(header: "-5", now: now))
        XCTAssertNil(NetworkFailure.retryAfterSeconds(header: nil, now: now))
    }

    func testMissingEndpointMeansServerNotUpgraded() async {
        let notFound = await failure(status: 404, body: "")
        XCTAssertEqual(notFound, .unsupported, "旧服务端没有路由：404 无业务码")
        let html = await failure(status: 404, body: "<html>not found</html>")
        XCTAssertEqual(html, .unsupported)
        let method = await failure(status: 405, body: "")
        XCTAssertEqual(method, .unsupported)
        let server = await failure(status: 502, body: "")
        XCTAssertEqual(server, .unknown(serverCode: nil))
    }

    func testTransportErrorsMapToNetwork() async {
        for urlError in [URLError(.notConnectedToInternet), URLError(.timedOut), URLError(.cannotConnectToHost)] {
            let (api, _) = client([], error: urlError)
            do {
                _ = try await api.redeem(code: "ABCD", token: "t")
                XCTFail("应失败")
            } catch {
                XCTAssertEqual(RedeemCodeFailure(error), .network, "\(urlError.code)")
            }
        }
        XCTAssertEqual(RedeemCodeFailure(CancellationError()), .unknown(serverCode: nil))
    }

    /// 新增的 `retryAfterSeconds` / `errorPayload` 不改变 `NetworkFailure` 的既有相等语义。
    func testNetworkFailureEqualityIgnoresExtras() {
        let plain = NetworkFailure.http(statusCode: 429, message: "x", serverCode: 42901)
        let rich = NetworkFailure.http(statusCode: 429, message: "x", serverCode: 42901, retryAfterSeconds: 10, errorPayload: .object([:]))
        XCTAssertEqual(plain, rich)
        XCTAssertEqual(rich.retryAfterSeconds, 10)
    }
}
