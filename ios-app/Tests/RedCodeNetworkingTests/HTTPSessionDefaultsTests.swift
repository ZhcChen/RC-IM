import XCTest
import RedCodeCore
@testable import RedCodeNetworking

/// 018 T027：REST 默认会话可注入；未注入时恒为 `URLSession.shared`（iOS 行为不变）。
final class HTTPSessionDefaultsTests: XCTestCase {
    override func tearDown() {
        HTTPSessionDefaults.setProvider(nil)
        super.tearDown()
    }

    func testDefaultIsSharedSession() {
        XCTAssertTrue(HTTPSessionDefaults.current() === URLSession.shared)
        XCTAssertTrue(URLSessionHTTPTransport().resolvedSession === URLSession.shared)
    }

    func testExplicitSessionIsNotAffectedByProvider() {
        let fixed = URLSession(configuration: .ephemeral)
        let injected = URLSession(configuration: .ephemeral)
        HTTPSessionDefaults.setProvider { injected }
        XCTAssertTrue(URLSessionHTTPTransport(session: fixed).resolvedSession === fixed)
        XCTAssertTrue(URLSessionHTTPTransport(session: .shared).resolvedSession === URLSession.shared)
    }

    func testProviderIsEvaluatedPerRequestAndResettable() {
        let first = URLSession(configuration: .ephemeral)
        let second = URLSession(configuration: .ephemeral)
        let transport = URLSessionHTTPTransport()
        HTTPSessionDefaults.setProvider { first }
        XCTAssertTrue(transport.resolvedSession === first)
        HTTPSessionDefaults.setProvider { second }
        XCTAssertTrue(transport.resolvedSession === second, "已创建的传输在下一次请求取新会话（代理改动即时生效）")
        HTTPSessionDefaults.setProvider(nil)
        XCTAssertTrue(transport.resolvedSession === URLSession.shared)
    }

    func testAPIClientDefaultTransportUsesInjectedSession() async throws {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.protocolClasses = [SessionMarkerProtocol.self]
        let injected = URLSession(configuration: configuration)
        HTTPSessionDefaults.setProvider { injected }

        let environment = try RedCodeEnvironment(
            kind: .development,
            apiBaseURL: URL(string: "https://session-defaults.invalid")!,
            webSocketURL: URL(string: "wss://session-defaults.invalid/ws")!
        )
        let client = APIClient(environment: environment, requestLog: nil, upgradeSignal: nil)
        let response: MarkerResponse = try await client.get(APIEndpoint(path: "marker"))
        XCTAssertEqual(response.via, "injected")
    }
}

private struct MarkerResponse: Decodable, Sendable {
    let via: String
}

/// 只挂在注入会话上的 URLProtocol：命中即说明请求走了注入的会话。
private final class SessionMarkerProtocol: URLProtocol {
    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }

    override func startLoading() {
        let body = Data(#"{"via":"injected"}"#.utf8)
        let response = HTTPURLResponse(
            url: request.url!, statusCode: 200, httpVersion: "HTTP/1.1",
            headerFields: ["Content-Type": "application/json"]
        )!
        client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
        client?.urlProtocol(self, didLoad: body)
        client?.urlProtocolDidFinishLoading(self)
    }

    override func stopLoading() {}
}
