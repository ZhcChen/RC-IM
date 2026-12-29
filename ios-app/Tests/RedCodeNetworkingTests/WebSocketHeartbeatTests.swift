import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

/// 应用层心跳：已鉴权后定时发 `{"type":"ping"}`，超时无下行帧即拆除连接走断线重连（对齐 Android）。
final class WebSocketHeartbeatTests: XCTestCase {
    /// 间隔 60 ms、超时 150 ms：足够短以便测试，又留出调度余量。
    private let fastHeartbeat = WebSocketHeartbeatPolicy(interval: 0.06, timeout: 0.15)

    func testDefaultPolicyMatchesAndroidAndDisabledIsOff() {
        XCTAssertEqual(WebSocketHeartbeatPolicy.default.interval, 30)
        XCTAssertEqual(WebSocketHeartbeatPolicy.default.timeout, 10)
        XCTAssertTrue(WebSocketHeartbeatPolicy.default.isEnabled)
        XCTAssertFalse(WebSocketHeartbeatPolicy.disabled.isEnabled)
        XCTAssertEqual(WebSocketHeartbeatPolicy(interval: -1, timeout: -2), .disabled, "负值按 0 处理")
    }

    func testPingIsSentPeriodicallyOnlyAfterAuthenticated() async throws {
        let factory = HeartbeatTransportFactory(autoPong: true)
        let client = makeClient(factory: factory)
        try await client.connect()
        let first = try XCTUnwrap(factory.transport(at: 0))
        try await Task.sleep(nanoseconds: 200_000_000)
        let beforeAuthed = await first.pingCount()
        XCTAssertEqual(beforeAuthed, 0, "鉴权前不发 ping")
        let idle = await client.heartbeatStateForTests()
        XCTAssertFalse(idle.running)

        await first.deliverText(#"{"type":"authed","conn_id":"c1"}"#)
        try await waitUntil { await first.pingCount() >= 2 }
        let payload = await first.lastPingPayload()
        XCTAssertEqual(payload, ["type": "ping"], "与服务端 ClientEvent::Ping / Android 一致")
        // 持续有 pong 应答：不会触发超时。
        await client.disconnect()
    }

    func testPongResetsDeadlineAndConnectionStaysUp() async throws {
        let factory = HeartbeatTransportFactory(autoPong: true)
        let client = makeClient(factory: factory)
        try await authenticate(client, factory: factory)
        let first = try XCTUnwrap(factory.transport(at: 0))

        // 超过 3 个超时周期仍有 pong 应答：连接不拆、不重连。
        try await Task.sleep(nanoseconds: 600_000_000)
        let pings = await first.pingCount()
        XCTAssertGreaterThanOrEqual(pings, 3)
        let state = await client.heartbeatStateForTests()
        XCTAssertEqual(state.timeouts, 0)
        XCTAssertTrue(state.running)
        XCTAssertEqual(factory.createdCount(), 1)
        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .authenticated)
        await client.disconnect()
    }

    func testTimeoutWithoutInboundFrameTearsDownAndReconnects() async throws {
        let factory = HeartbeatTransportFactory()
        let delays = HeartbeatDelayRecorder()
        let client = makeClient(factory: factory, delays: delays)
        try await authenticate(client, factory: factory)
        let first = try XCTUnwrap(factory.transport(at: 0))

        try await waitUntil { factory.createdCount() == 2 }
        let closed = await first.isClosed()
        XCTAssertTrue(closed, "静默失效的旧连接被关闭")
        XCTAssertEqual(delays.attempts(), [1], "走普通断开的退避重连")
        let state = await client.heartbeatStateForTests()
        XCTAssertEqual(state.timeouts, 1)
        let second = try XCTUnwrap(factory.transport(at: 1))
        try await waitUntil { await second.sentTypes().first == "auth" }
        await client.disconnect()
    }

    func testHeartbeatRestartsAfterReconnect() async throws {
        let factory = HeartbeatTransportFactory()
        let client = makeClient(factory: factory)
        try await authenticate(client, factory: factory)
        try await waitUntil { factory.createdCount() == 2 }

        let second = try XCTUnwrap(factory.transport(at: 1))
        await second.setAutoPong(true)
        await second.deliverText(#"{"type":"authed","conn_id":"c2"}"#)
        try await waitUntil { await second.pingCount() >= 2 }
        let state = await client.heartbeatStateForTests()
        XCTAssertTrue(state.running, "新连接鉴权后重新开始心跳")
        try await waitUntil { await client.heartbeatStateForTests().activeLoops == 1 }
        await client.disconnect()
    }

    func testBackgroundStopsHeartbeatAndForegroundRestarts() async throws {
        let factory = HeartbeatTransportFactory()
        let client = makeClient(factory: factory)
        try await authenticate(client, factory: factory)
        let first = try XCTUnwrap(factory.transport(at: 0))

        await client.setPresenceState(.background)
        var state = await client.heartbeatStateForTests()
        XCTAssertFalse(state.running)
        XCTAssertFalse(state.awaitingPong)
        let pingsAtBackground = await first.pingCount()
        // 后台期间远超超时也不会判定失效、不会重连。
        try await Task.sleep(nanoseconds: 450_000_000)
        let pingsInBackground = await first.pingCount()
        XCTAssertEqual(pingsInBackground, pingsAtBackground, "后台不发 ping")
        XCTAssertEqual(factory.createdCount(), 1)
        state = await client.heartbeatStateForTests()
        XCTAssertEqual(state.timeouts, 0)
        try await waitUntil { await client.heartbeatStateForTests().activeLoops == 0 }

        await first.setAutoPong(true)
        await client.setPresenceState(.foreground)
        try await waitUntil { await first.pingCount() > pingsInBackground }
        state = await client.heartbeatStateForTests()
        XCTAssertTrue(state.running)
        await client.disconnect()
    }

    func testRepeatedStartsDoNotStackTimers() async throws {
        let factory = HeartbeatTransportFactory(autoPong: true)
        let client = makeClient(factory: factory)
        try await authenticate(client, factory: factory)
        let first = try XCTUnwrap(factory.transport(at: 0))
        // 重复 authed 与前后台切换都会重新 start：始终只剩一个循环。
        await first.deliverText(#"{"type":"authed","conn_id":"c1"}"#)
        await first.deliverText(#"{"type":"authed","conn_id":"c1"}"#)
        await client.setPresenceState(.background)
        await client.setPresenceState(.foreground)
        await client.setPresenceState(.foreground)
        try await waitUntil { await client.heartbeatStateForTests().activeLoops == 1 }
        try await Task.sleep(nanoseconds: 200_000_000)
        let state = await client.heartbeatStateForTests()
        XCTAssertEqual(state.activeLoops, 1)
        await client.disconnect()
    }

    func testManualDisconnectStopsHeartbeatWithoutReconnect() async throws {
        let factory = HeartbeatTransportFactory()
        let client = makeClient(factory: factory)
        try await authenticate(client, factory: factory)
        // 等第一个 ping 发出、超时已武装，再手动断开。
        let first = try XCTUnwrap(factory.transport(at: 0))
        try await waitUntil { await first.pingCount() >= 1 }
        await client.disconnect()
        let state = await client.heartbeatStateForTests()
        XCTAssertFalse(state.running)
        XCTAssertFalse(state.awaitingPong)
        try await Task.sleep(nanoseconds: 400_000_000)
        XCTAssertEqual(factory.createdCount(), 1, "手动断开后超时不再触发重连")
        let after = await client.heartbeatStateForTests()
        XCTAssertEqual(after.timeouts, 0)
        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .disconnected)
    }

    func testHaltedReconnectIsNotRestartedByHeartbeat() async throws {
        // 鉴权失败无刷新器 → 停止重连；之后不会有心跳把它拉起来。
        let factory = HeartbeatTransportFactory()
        let client = makeClient(factory: factory)
        try await authenticate(client, factory: factory)
        let first = try XCTUnwrap(factory.transport(at: 0))
        await first.deliverText(#"{"type":"error","message":"unauthorized"}"#)
        try await waitUntil { await client.snapshot().reconnectHalted }
        let state = await client.heartbeatStateForTests()
        XCTAssertFalse(state.running)
        try await Task.sleep(nanoseconds: 400_000_000)
        XCTAssertEqual(factory.createdCount(), 1)
        let snapshot = await client.snapshot()
        XCTAssertTrue(snapshot.reconnectHalted)
        await client.disconnect()
    }

    func testDisabledPolicyNeverPings() async throws {
        let factory = HeartbeatTransportFactory()
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(environment: .simulatorDevelopment(), accessToken: "t"),
            transportFactory: { factory.next() },
            reconnectDelayProvider: { _ in 0 }
        )
        try await authenticate(client, factory: factory)
        let first = try XCTUnwrap(factory.transport(at: 0))
        try await Task.sleep(nanoseconds: 300_000_000)
        let pings = await first.pingCount()
        XCTAssertEqual(pings, 0, "默认（macOS 装配）不启用心跳")
        await client.disconnect()
    }

    func testOrdinaryServerErrorKeepsHeartbeatAndStillTimesOut() async throws {
        // 普通 error 事件把 status 置为 .error，但连接仍在：心跳必须继续，静默失效时照样超时重连。
        let factory = HeartbeatTransportFactory()
        let client = makeClient(factory: factory)
        try await authenticate(client, factory: factory)
        let first = try XCTUnwrap(factory.transport(at: 0))
        await first.deliverText(#"{"type":"error","message":"x"}"#)
        try await waitUntil { await client.snapshot().status == .error }

        try await waitUntil { factory.createdCount() == 2 }
        let state = await client.heartbeatStateForTests()
        XCTAssertEqual(state.timeouts, 1)
        let closed = await first.isClosed()
        XCTAssertTrue(closed)
        await client.disconnect()
    }

    func testOrdinaryServerErrorDoesNotStopPings() async throws {
        let factory = HeartbeatTransportFactory(autoPong: true)
        let client = makeClient(factory: factory)
        try await authenticate(client, factory: factory)
        let first = try XCTUnwrap(factory.transport(at: 0))
        await first.deliverText(#"{"type":"error","message":"room not found"}"#)
        try await waitUntil { await client.snapshot().status == .error }
        let before = await first.pingCount()
        try await waitUntil { await first.pingCount() >= before + 2 }
        let state = await client.heartbeatStateForTests()
        XCTAssertTrue(state.running)
        XCTAssertEqual(state.timeouts, 0)
        await client.disconnect()
    }

    func testSilentDownlinkTimesOutWithinTimeoutOfFirstPingWithProductionRatio() async throws {
        // 生产比例 interval > timeout（30 s / 10 s）：首个 ping 后约 timeout 判超时。
        let factory = HeartbeatTransportFactory()
        let client = makeClient(factory: factory, heartbeat: WebSocketHeartbeatPolicy(interval: 0.2, timeout: 0.08))
        try await authenticate(client, factory: factory)
        let first = try XCTUnwrap(factory.transport(at: 0))
        try await waitUntil { await first.closedTime() != nil }
        let pingAt = try await XCTUnwrapAsync(await first.firstPingAt())
        let closedAt = try await XCTUnwrapAsync(await first.closedTime())
        let elapsed = closedAt.timeIntervalSince(pingAt)
        XCTAssertGreaterThanOrEqual(elapsed, 0.07)
        XCTAssertLessThan(elapsed, 0.2, "首个 ping 后 timeout 内判超时，不等下一个周期")
        let pings = await first.pingCount()
        XCTAssertEqual(pings, 1)
        await client.disconnect()
    }

    func testContinuousPingsDoNotPostponeDeadline() async throws {
        // interval < timeout：超时期间持续 ping，也不能把判定往后推。
        let factory = HeartbeatTransportFactory()
        let client = makeClient(factory: factory, heartbeat: WebSocketHeartbeatPolicy(interval: 0.03, timeout: 0.15))
        try await authenticate(client, factory: factory)
        let first = try XCTUnwrap(factory.transport(at: 0))
        try await waitUntil { await first.closedTime() != nil }
        let pingAt = try await XCTUnwrapAsync(await first.firstPingAt())
        let closedAt = try await XCTUnwrapAsync(await first.closedTime())
        XCTAssertLessThan(closedAt.timeIntervalSince(pingAt), 0.15 + 0.12)
        let pings = await first.pingCount()
        XCTAssertGreaterThanOrEqual(pings, 2, "超时窗口内确实持续在发 ping")
        await client.disconnect()
    }

    func testBlockedPingSendStillTimesOut() async throws {
        // 先武装超时再发送：ping 写阻塞也能判超时。
        let factory = HeartbeatTransportFactory()
        let client = makeClient(factory: factory)
        try await client.connect()
        let first = try XCTUnwrap(factory.transport(at: 0))
        await first.setBlockPings(true)
        await first.deliverText(#"{"type":"authed","conn_id":"c1"}"#)
        try await waitUntil { factory.createdCount() == 2 }
        let state = await client.heartbeatStateForTests()
        XCTAssertEqual(state.timeouts, 1)
        await client.disconnect()
    }

    func testForegroundProbesImmediatelyAndDetectsDeadConnection() async throws {
        // 周期 10 s：回前台若不立即探活，测试窗口内不会有 ping。
        let factory = HeartbeatTransportFactory()
        let client = makeClient(factory: factory, heartbeat: WebSocketHeartbeatPolicy(interval: 10, timeout: 0.1))
        try await authenticate(client, factory: factory)
        let first = try XCTUnwrap(factory.transport(at: 0))
        await client.setPresenceState(.background)
        await client.setPresenceState(.foreground)
        try await waitUntil(timeout: 1) { await first.pingCount() == 1 }
        try await waitUntil(timeout: 1) { factory.createdCount() == 2 }
        let state = await client.heartbeatStateForTests()
        XCTAssertEqual(state.timeouts, 1)
        await client.disconnect()
    }

    func testStaleDeadlineCallbackIsIgnored() async throws {
        let factory = HeartbeatTransportFactory()
        let client = makeClient(factory: factory, heartbeat: WebSocketHeartbeatPolicy(interval: 0.03, timeout: 10))
        try await authenticate(client, factory: factory)
        try await waitUntil { await client.heartbeatStateForTests().awaitingPong }
        await client.fireHeartbeatDeadlineForTests(stale: true)
        let state = await client.heartbeatStateForTests()
        XCTAssertEqual(state.timeouts, 0, "被取代的旧超时任务不得拆连接")
        XCTAssertTrue(state.awaitingPong, "也不得清掉当前超时")
        XCTAssertEqual(factory.createdCount(), 1)
        await client.fireHeartbeatDeadlineForTests(stale: false)
        let fired = await client.heartbeatStateForTests()
        XCTAssertEqual(fired.timeouts, 1, "当前超时任务照常生效")
        await client.disconnect()
    }

    func testDeadlineCallbackAfterBackgroundIsIgnored() async throws {
        let factory = HeartbeatTransportFactory()
        let client = makeClient(factory: factory, heartbeat: WebSocketHeartbeatPolicy(interval: 0.03, timeout: 10))
        try await authenticate(client, factory: factory)
        try await waitUntil { await client.heartbeatStateForTests().awaitingPong }
        await client.overridePresenceStateForTests(.background)
        await client.fireHeartbeatDeadlineForTests(stale: false)
        let state = await client.heartbeatStateForTests()
        XCTAssertEqual(state.timeouts, 0, "已进后台：超时回调放弃")
        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .authenticated)
        await client.disconnect()
    }

    // MARK: - Helpers

    private func makeClient(
        factory: HeartbeatTransportFactory,
        delays: HeartbeatDelayRecorder = HeartbeatDelayRecorder(),
        heartbeat: WebSocketHeartbeatPolicy? = nil
    ) -> WebSocketClient {
        WebSocketClient(
            configuration: WebSocketConfiguration(environment: .simulatorDevelopment(), accessToken: "access-token"),
            transportFactory: { factory.next() },
            reconnectDelayProvider: { attempt in delays.record(attempt) },
            heartbeat: heartbeat ?? fastHeartbeat
        )
    }

    private func authenticate(_ client: WebSocketClient, factory: HeartbeatTransportFactory) async throws {
        try await client.connect()
        let transport = try XCTUnwrap(factory.transport(at: factory.createdCount() - 1))
        await transport.deliverText(#"{"type":"authed","conn_id":"c1"}"#)
        try await waitUntil { await client.snapshot().status == .authenticated }
    }
}

// MARK: - Test doubles

private actor HeartbeatMockTransport: WebSocketTransport {
    private var sentTexts: [String] = []
    private var continuations: [CheckedContinuation<WebSocketFrame, Error>] = []
    private var queued: [WebSocketFrame] = []
    private var closed = false
    private var closedAt: Date?
    private var autoPong: Bool
    private var blockPings = false
    private var blockedSends: [CheckedContinuation<Void, Error>] = []
    private var pingTimes: [Date] = []

    init(autoPong: Bool) {
        self.autoPong = autoPong
    }

    func connect(url: URL) async throws {}

    func sendText(_ text: String) async throws {
        if text.contains(#""ping""#) {
            pingTimes.append(Date())
            if blockPings {
                // 模拟写阻塞：ping 一直发不出去，直到连接被关闭。
                sentTexts.append(text)
                try await withCheckedThrowingContinuation { blockedSends.append($0) }
                return
            }
        }
        sentTexts.append(text)
        if autoPong, text.contains(#""ping""#) {
            deliverText(#"{"type":"pong"}"#)
        }
    }

    func receiveText() async throws -> String {
        guard case .text(let text) = try await receiveFrame() else {
            throw RedCodeError.network("binary")
        }
        return text
    }

    func receiveFrame() async throws -> WebSocketFrame {
        if !queued.isEmpty {
            return queued.removeFirst()
        }
        if closed {
            throw CancellationError()
        }
        return try await withCheckedThrowingContinuation { continuations.append($0) }
    }

    func deliverText(_ text: String) {
        guard !closed else { return }
        if continuations.isEmpty {
            queued.append(.text(text))
        } else {
            continuations.removeFirst().resume(returning: .text(text))
        }
    }

    func setAutoPong(_ value: Bool) {
        autoPong = value
    }

    func setBlockPings(_ value: Bool) {
        blockPings = value
    }

    func firstPingAt() -> Date? { pingTimes.first }
    func closedTime() -> Date? { closedAt }

    func close() async {
        closed = true
        if closedAt == nil { closedAt = Date() }
        for blocked in blockedSends {
            blocked.resume(throwing: CancellationError())
        }
        blockedSends.removeAll()
        for continuation in continuations {
            continuation.resume(throwing: CancellationError())
        }
        continuations.removeAll()
    }

    func isClosed() -> Bool { closed }

    private func payloads() -> [[String: Any]] {
        sentTexts.compactMap { try? JSONSerialization.jsonObject(with: Data($0.utf8)) as? [String: Any] }
    }

    func sentTypes() -> [String] {
        payloads().compactMap { $0["type"] as? String }.filter { $0 != "presence" }
    }

    func pingCount() -> Int {
        sentTypes().filter { $0 == "ping" }.count
    }

    func lastPingPayload() -> [String: String]? {
        payloads().last { $0["type"] as? String == "ping" }?.compactMapValues { $0 as? String }
    }
}

private final class HeartbeatTransportFactory: @unchecked Sendable {
    private let lock = NSLock()
    private let autoPong: Bool
    private var transports: [HeartbeatMockTransport] = []

    init(autoPong: Bool = false) {
        self.autoPong = autoPong
    }

    func next() -> any WebSocketTransport {
        lock.withLock {
            let transport = HeartbeatMockTransport(autoPong: autoPong && transports.isEmpty)
            transports.append(transport)
            return transport
        }
    }

    func createdCount() -> Int {
        lock.withLock { transports.count }
    }

    func transport(at index: Int) -> HeartbeatMockTransport? {
        lock.withLock { index >= 0 && index < transports.count ? transports[index] : nil }
    }
}

private final class HeartbeatDelayRecorder: @unchecked Sendable {
    private let lock = NSLock()
    private var recorded: [Int] = []

    func record(_ attempt: Int) -> UInt64 {
        lock.withLock { recorded.append(attempt) }
        return 0
    }

    func attempts() -> [Int] {
        lock.withLock { recorded }
    }
}

private func waitUntil(
    timeout: TimeInterval = 3,
    predicate: () async throws -> Bool
) async throws {
    let deadline = Date().addingTimeInterval(timeout)
    while Date() < deadline {
        if try await predicate() {
            return
        }
        try await Task.sleep(nanoseconds: 10_000_000)
    }
    XCTFail("Condition was not met before timeout")
}

private func XCTUnwrapAsync<T>(_ value: T?, file: StaticString = #filePath, line: UInt = #line) throws -> T {
    try XCTUnwrap(value, file: file, line: line)
}
