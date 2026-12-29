import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

final class WebSocketClientLiveTests: XCTestCase {
    func testLiveWebSocketAuthenticatesAgainstComposeAPI() async throws {
        guard ProcessInfo.processInfo.environment["RED_CODE_IOS_LIVE_WS_SMOKE"] == "1" else {
            throw XCTSkip("Set RED_CODE_IOS_LIVE_WS_SMOKE=1 when the local Compose API is running")
        }

        let environment = RedCodeEnvironment.simulatorDevelopment()
        let authClient = AuthAPIClient(environment: environment)
        let suffix = UUID().uuidString.lowercased().prefix(8)
        let username = "iosws\(suffix)"
        let password = "secret123"

        _ = try await authClient.register(
            username: username,
            password: password,
            nickname: username
        )
        let session = try await authClient.login(username: username, password: password)
        let webSocketClient = WebSocketClient(
            configuration: WebSocketConfiguration(
                environment: environment,
                accessToken: session.token
            )
        )

        try await webSocketClient.connect()
        try await waitUntilAuthenticated(webSocketClient)

        let snapshot = await webSocketClient.snapshot()
        XCTAssertEqual(snapshot.status, .authenticated)
        XCTAssertNotNil(snapshot.connectionID)

        await webSocketClient.disconnect()
    }

    /// 真实服务端心跳：1 s 发一次 ping、2 s 超时；空闲 6 s 内不应超时（服务端回 pong），连接保持鉴权。
    func testLiveHeartbeatKeepsIdleConnectionAuthenticated() async throws {
        guard ProcessInfo.processInfo.environment["RED_CODE_IOS_LIVE_WS_SMOKE"] == "1" else {
            throw XCTSkip("Set RED_CODE_IOS_LIVE_WS_SMOKE=1 when the local Compose API is running")
        }

        let environment = RedCodeEnvironment.simulatorDevelopment()
        let authClient = AuthAPIClient(environment: environment)
        let suffix = UUID().uuidString.lowercased().prefix(8)
        let username = "ioshb\(suffix)"
        let password = "secret-\(UUID().uuidString.prefix(8))"
        _ = try await authClient.register(username: username, password: password, nickname: username)
        let session = try await authClient.login(username: username, password: password)

        for format in [WebSocketConfiguration.jsonFormat, WebSocketConfiguration.protobuf2Format] {
            let configuration = WebSocketConfiguration(environment: environment, accessToken: session.token, format: format)
            let client = WebSocketClient(
                configuration: configuration,
                heartbeat: WebSocketHeartbeatPolicy(interval: 1, timeout: 2)
            )
            try await client.connect()
            try await waitUntilAuthenticated(client)
            try await Task.sleep(nanoseconds: 6_000_000_000)
            let state = await client.heartbeatStateForTests()
            XCTAssertEqual(state.timeouts, 0, "format=\(format) 服务端应回 pong")
            XCTAssertTrue(state.running)
            let snapshot = await client.snapshot()
            XCTAssertEqual(snapshot.status, .authenticated, "format=\(format)")
            await client.disconnect()
        }
    }

    private func waitUntilAuthenticated(_ client: WebSocketClient) async throws {
        let deadline = Date().addingTimeInterval(5)
        while Date() < deadline {
            let snapshot = await client.snapshot()
            if snapshot.status == .authenticated {
                return
            }
            if snapshot.status == .error {
                XCTFail(snapshot.lastError)
                return
            }
            try await Task.sleep(nanoseconds: 100_000_000)
        }
        XCTFail("WebSocket did not authenticate before timeout")
    }
}
