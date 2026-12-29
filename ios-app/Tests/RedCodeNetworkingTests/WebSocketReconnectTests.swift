import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

/// 016 FR-040：iOS 实时连接无限重连 + 指数退避、立即重连触发源、鉴权失败分支与关闭码处理。
final class WebSocketReconnectPolicyTests: XCTestCase {
    func testDefaultPolicyBackoffSequenceDoublesAndCapsAtThirtySeconds() {
        let policy = WebSocketReconnectPolicy.default
        let sequence = (1...8).map { policy.baseDelay(attempt: $0) }
        XCTAssertEqual(sequence, [1, 2, 4, 8, 16, 30, 30, 30])
        XCTAssertEqual(policy.baseDelay(attempt: 10_000), 30, "指数溢出时仍取上限")
        XCTAssertEqual(policy.baseDelay(attempt: 0), 1, "非法序号按第 1 次处理")
    }

    func testJitterStaysWithinTwentyPercentAndNeverExceedsMax() {
        let policy = WebSocketReconnectPolicy.default
        XCTAssertEqual(policy.delayNanoseconds(attempt: 3, random: 0.5), 4_000_000_000)
        XCTAssertEqual(policy.delayNanoseconds(attempt: 3, random: 0), 3_200_000_000)
        XCTAssertEqual(policy.delayNanoseconds(attempt: 3, random: 1), 4_800_000_000)
        XCTAssertEqual(policy.delayNanoseconds(attempt: 20, random: 1), 30_000_000_000, "抖动后仍不超过上限")
        XCTAssertEqual(policy.delayNanoseconds(attempt: 20, random: 0), 24_000_000_000)
        for attempt in 1...12 {
            for random in stride(from: 0.0, through: 1.0, by: 0.1) {
                let delay = policy.delayNanoseconds(attempt: attempt, random: random)
                let base = policy.baseDelay(attempt: attempt) * 1_000_000_000
                XCTAssertGreaterThanOrEqual(Double(delay), base * 0.8 - 1)
                XCTAssertLessThanOrEqual(Double(delay), min(base * 1.2, 30_000_000_000) + 1)
            }
        }
    }

    func testCustomPolicyClampsInvalidParameters() {
        let policy = WebSocketReconnectPolicy(initialDelay: 2, multiplier: 0.5, maxDelay: 1, jitter: 3)
        XCTAssertEqual(policy.multiplier, 1)
        XCTAssertEqual(policy.maxDelay, 2)
        XCTAssertEqual(policy.jitter, 1)
        XCTAssertEqual(policy.baseDelay(attempt: 5), 2)
    }

    func testDisconnectClassifierMapsCloseCodesAndHandshakeStatus() {
        for code in [1001, 1012, 1013] {
            XCTAssertEqual(
                WebSocketDisconnectClassifier.classify(WebSocketClosedError(closeCode: code, httpStatus: nil, message: "")),
                .serverRestart(code: code)
            )
        }
        XCTAssertEqual(
            WebSocketDisconnectClassifier.classify(WebSocketClosedError(closeCode: 1000, httpStatus: nil, message: "")),
            .other
        )
        XCTAssertEqual(
            WebSocketDisconnectClassifier.classify(WebSocketClosedError(closeCode: 1006, httpStatus: nil, message: "")),
            .other
        )
        XCTAssertEqual(
            WebSocketDisconnectClassifier.classify(WebSocketClosedError(closeCode: nil, httpStatus: 401, message: "")),
            .authenticationRejected
        )
        XCTAssertEqual(
            WebSocketDisconnectClassifier.classify(WebSocketClosedError(closeCode: nil, httpStatus: 403, message: "")),
            .authenticationRejected
        )
        XCTAssertEqual(
            WebSocketDisconnectClassifier.classify(WebSocketClosedError(closeCode: nil, httpStatus: 502, message: "")),
            .other
        )
        XCTAssertEqual(
            WebSocketDisconnectClassifier.classify(NetworkFailure.http(statusCode: 426, message: "HTTP 426")),
            .upgradeRequired
        )
        XCTAssertEqual(WebSocketDisconnectClassifier.classify(URLError(.networkConnectionLost)), .other)
    }

    func testAuthenticationErrorMessages() {
        XCTAssertTrue(WebSocketDisconnectClassifier.isAuthenticationError(message: "unauthorized"))
        XCTAssertTrue(WebSocketDisconnectClassifier.isAuthenticationError(message: " Unauthorized "))
        XCTAssertTrue(WebSocketDisconnectClassifier.isAuthenticationError(message: "设备已被撤销，连接即将关闭"))
        XCTAssertFalse(WebSocketDisconnectClassifier.isAuthenticationError(message: "Parse error: unknown variant"))
        XCTAssertFalse(WebSocketDisconnectClassifier.isAuthenticationError(message: nil))
        XCTAssertFalse(WebSocketDisconnectClassifier.isAuthenticationError(message: ""))
    }

    func testTransportClosedErrorKeepsCloseCodeAndIgnoresUpgradeStatus() {
        let underlying = URLError(.networkConnectionLost)
        XCTAssertNil(URLSessionWebSocketTransport.closedError(closeCode: 0, httpStatus: 101, underlying: underlying))
        XCTAssertNil(URLSessionWebSocketTransport.closedError(closeCode: 0, httpStatus: nil, underlying: underlying))
        XCTAssertEqual(
            URLSessionWebSocketTransport.closedError(closeCode: 1012, httpStatus: 101, underlying: underlying)?.closeCode,
            1012
        )
        let rejected = URLSessionWebSocketTransport.closedError(closeCode: 0, httpStatus: 401, underlying: underlying)
        XCTAssertNil(rejected?.closeCode)
        XCTAssertEqual(rejected?.httpStatus, 401)
        XCTAssertEqual(WebSocketClient.closeReason(WebSocketClosedError(closeCode: 1001, httpStatus: nil, message: "")), "close-1001")
        XCTAssertEqual(WebSocketClient.closeReason(WebSocketClosedError(closeCode: nil, httpStatus: 401, message: "")), "http-401")
    }
}

final class WebSocketReconnectTests: XCTestCase {
    private let roomID = "11111111-1111-1111-1111-111111111111"

    func testReconnectKeepsRetryingPastFiveFailuresWithIncreasingAttempts() async throws {
        // 前 7 次连接在发送 auth 时失败（旧实现 5 次后放弃），第 8 次成功。
        let factory = ReconnectTransportFactory(failingSendCount: 7)
        let delays = DelayRecorder()
        let client = makeClient(factory: factory, delays: delays)

        do {
            try await client.connect()
            XCTFail("首次连接应失败")
        } catch {}

        try await waitUntil { factory.createdCount() == 8 }
        let last = try XCTUnwrap(factory.transport(at: 7))
        try await waitUntil { await last.sentTypes() == ["auth"] }
        XCTAssertEqual(delays.attempts(), [1, 2, 3, 4, 5, 6, 7])
        let beforeAuthed = await client.snapshot()
        XCTAssertEqual(beforeAuthed.reconnectAttempts, 7)
        XCTAssertFalse(beforeAuthed.reconnectHalted)

        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-8"}"#)
        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .authenticated)
        XCTAssertEqual(snapshot.reconnectAttempts, 0, "鉴权成功后退避从头计数")
        await client.disconnect()
    }

    func testDefaultDelayProviderUsesExponentialBackoff() async throws {
        // 不注入延迟：首次失败后按默认策略等待约 1 s（0.8～1.2 s），期间不会新建连接。
        let factory = ReconnectTransportFactory(failingSendCount: 1)
        let client = WebSocketClient(
            configuration: WebSocketConfiguration(environment: .simulatorDevelopment(), accessToken: "access-token"),
            transportFactory: { factory.next() }
        )
        try? await client.connect()
        try await Task.sleep(nanoseconds: 500_000_000)
        XCTAssertEqual(factory.createdCount(), 1)
        let pending = await client.hasPendingReconnectForTests()
        XCTAssertTrue(pending)
        try await waitUntil(timeout: 3) { factory.createdCount() == 2 }
        await client.disconnect()
    }

    func testServerRestartCloseCodesReconnectImmediatelyWithoutBackoff() async throws {
        for code in [1001, 1012, 1013] {
            let factory = ReconnectTransportFactory()
            // 退避设为 60 s：若走退避，测试会超时。
            let client = makeClient(factory: factory, delays: DelayRecorder(nanoseconds: 60_000_000_000))
            try await authenticate(client, factory: factory)

            let first = try XCTUnwrap(factory.transport(at: 0))
            await first.failReceive(WebSocketClosedError(closeCode: code, httpStatus: nil, message: "going away"))

            try await waitUntil { factory.createdCount() == 2 }
            let second = try XCTUnwrap(factory.transport(at: 1))
            try await waitUntil { await second.sentTypes() == ["auth"] }
            await client.disconnect()
        }
    }

    func testOrdinaryCloseWaitsForBackoffUntilNetworkRestoredTriggersImmediateReconnect() async throws {
        let factory = ReconnectTransportFactory()
        let delays = DelayRecorder(nanoseconds: 60_000_000_000)
        let client = makeClient(factory: factory, delays: delays)
        try await authenticate(client, factory: factory)

        let first = try XCTUnwrap(factory.transport(at: 0))
        await first.failReceive(URLError(.networkConnectionLost))
        try await waitUntil { delays.attempts() == [1] }
        try await Task.sleep(nanoseconds: 150_000_000)
        XCTAssertEqual(factory.createdCount(), 1, "普通断开按退避等待")

        await client.reconnectNow(reason: .networkRestored)
        XCTAssertEqual(factory.createdCount(), 2)
        let second = try XCTUnwrap(factory.transport(at: 1))
        let types = await second.sentTypes()
        XCTAssertEqual(types, ["auth"])
        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.reconnectAttempts, 0, "立即重连从头计数")
        let pending = await client.hasPendingReconnectForTests()
        XCTAssertFalse(pending, "立即重连取消了原退避排期")

        // 原退避任务已取消，不会再多建连接。
        try await Task.sleep(nanoseconds: 150_000_000)
        XCTAssertEqual(factory.createdCount(), 2)
        await client.disconnect()
    }

    func testForegroundTriggerReconnectsImmediatelyAfterFailure() async throws {
        let factory = ReconnectTransportFactory(failingSendCount: 1)
        let client = makeClient(factory: factory, delays: DelayRecorder(nanoseconds: 60_000_000_000))
        try? await client.connect()
        XCTAssertEqual(factory.createdCount(), 1)

        await client.reconnectNow(reason: .foreground)

        XCTAssertEqual(factory.createdCount(), 2)
        let second = try XCTUnwrap(factory.transport(at: 1))
        let types = await second.sentTypes()
        XCTAssertEqual(types, ["auth"])
        await client.disconnect()
    }

    func testReconnectNowIsNoOpWhileConnectedAndRepeatedTriggersCreateSingleConnection() async throws {
        let factory = ReconnectTransportFactory()
        let client = makeClient(factory: factory, delays: DelayRecorder(nanoseconds: 60_000_000_000))
        try await authenticate(client, factory: factory)

        await client.reconnectNow(reason: .foreground)
        await client.reconnectNow(reason: .networkRestored)
        XCTAssertEqual(factory.createdCount(), 1, "已连接时立即重连不做任何事")

        let first = try XCTUnwrap(factory.transport(at: 0))
        await first.failReceive(URLError(.networkConnectionLost))
        try await waitUntil { await client.snapshot().status == .disconnected }

        async let a: Void = client.reconnectNow(reason: .foreground)
        async let b: Void = client.reconnectNow(reason: .networkRestored)
        async let c: Void = client.reconnectNow(reason: .foreground)
        _ = await (a, b, c)
        try await Task.sleep(nanoseconds: 100_000_000)
        XCTAssertEqual(factory.createdCount(), 2, "并发触发只建一条新连接")
        await client.disconnect()
    }

    func testReconnectNowDropsStalledHandshakeButKeepsFreshOne() async throws {
        let factory = ReconnectTransportFactory()
        let client = makeClient(factory: factory, delays: DelayRecorder(nanoseconds: 60_000_000_000))
        // 已连接但迟迟没有 authed：模拟握手后鉴权回包丢失。
        try await client.connect()
        XCTAssertEqual(factory.createdCount(), 1)
        await client.setStalledConnectThresholdForTests(0.3)

        // 刚建立的连接不算卡死：触发源不应拆掉它。
        await client.reconnectNow(reason: .foreground)
        XCTAssertEqual(factory.createdCount(), 1, "未超过阈值不重连")

        try await Task.sleep(nanoseconds: 400_000_000)
        await client.reconnectNow(reason: .networkRestored)
        XCTAssertEqual(factory.createdCount(), 2, "鉴权卡住超过阈值后，网络恢复触发重连")
        await client.disconnect()
    }

    func testRepeatedServerRestartClosesBackOffInsteadOfReconnectingInstantly() async throws {
        let factory = ReconnectTransportFactory()
        let delays = DelayRecorder(nanoseconds: 60_000_000_000)
        let client = makeClient(factory: factory, delays: delays)
        try await authenticate(client, factory: factory)

        // 第一次 1013：立即重连（不走退避）。
        let first = try XCTUnwrap(factory.transport(at: 0))
        await first.failReceive(WebSocketClosedError(closeCode: 1013, httpStatus: nil, message: "try again later"))
        try await waitUntil { factory.createdCount() == 2 }
        XCTAssertEqual(delays.attempts(), [], "第一次不走退避")

        // 第二条连接没等到 authed 又被 1013 关：这次必须走退避。
        let second = try XCTUnwrap(factory.transport(at: 1))
        await second.failReceive(WebSocketClosedError(closeCode: 1013, httpStatus: nil, message: "try again later"))
        try await waitUntil { delays.attempts() == [2] }
        try await Task.sleep(nanoseconds: 150_000_000)
        XCTAssertEqual(factory.createdCount(), 2, "连续失败按退避等待，不再零延迟重连")
        await client.disconnect()
    }

    func testDisconnectCancelsPendingBackoffAndIgnoresTriggers() async throws {
        let factory = ReconnectTransportFactory()
        let client = makeClient(factory: factory, delays: DelayRecorder(nanoseconds: 200_000_000))
        try await authenticate(client, factory: factory)
        let first = try XCTUnwrap(factory.transport(at: 0))
        await first.failReceive(URLError(.networkConnectionLost))
        try await waitUntil { await client.hasPendingReconnectForTests() }

        await client.disconnect()
        await client.reconnectNow(reason: .networkRestored)
        try await Task.sleep(nanoseconds: 400_000_000)
        XCTAssertEqual(factory.createdCount(), 1)
        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .disconnected)
    }

    func testReconnectRestoresSubscriptionsOnceAndDeduplicatesReplayedEvents() async throws {
        let factory = ReconnectTransportFactory()
        let client = makeClient(factory: factory, delays: DelayRecorder())
        let stream = await client.events()
        let collector = EventCollector(stream: stream)
        try await client.connect()
        await client.ensureRoomsSubscribed([roomID])
        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-1"}"#)
        let first = try XCTUnwrap(factory.transport(at: 0))
        await first.deliver(.text(Self.messageFrame(id: "m1")))
        try await waitUntil { await collector.types().contains("message") }

        // 服务端重启关闭：立即重连，只产生一条新连接。
        await first.failReceive(WebSocketClosedError(closeCode: 1012, httpStatus: nil, message: "restart"))
        try await waitUntil { factory.createdCount() == 2 }
        let second = try XCTUnwrap(factory.transport(at: 1))
        try await waitUntil { await second.sentTypes() == ["auth"] }
        // 旧连接的迟到帧不再处理。
        await first.deliver(.text(Self.messageFrame(id: "late-on-old")))

        await second.deliver(.text(#"{"type":"authed","conn_id":"conn-2"}"#))
        try await waitUntil { await second.sentTypes().filter { $0 == "join" }.count == 1 }
        await second.deliver(.text(#"{"type":"joined","room_id":"\#(roomID)"}"#))
        // 服务端/补拉重放同一条消息：去重器不再分发。
        await second.deliver(.text(Self.messageFrame(id: "m1")))
        await second.deliver(.text(Self.messageFrame(id: "m2")))
        try await waitUntil { await collector.messageIDs().contains("m2") }

        let messageIDs = await collector.messageIDs()
        XCTAssertEqual(messageIDs, ["m1", "m2"])
        await client.ensureRoomsSubscribed([roomID])
        let joins = await second.sentTypes().filter { $0 == "join" }.count
        XCTAssertEqual(joins, 1, "已订阅房间不重复 join")
        XCTAssertEqual(factory.createdCount(), 2)
        await client.disconnect()
        await collector.cancel()
    }

    // MARK: 鉴权失败

    func testUnauthorizedRefreshesTokenAndReconnectsWithNewToken() async throws {
        let factory = ReconnectTransportFactory()
        let refresher = RefresherStub([.refreshed("fresh-token")])
        let client = makeClient(factory: factory, delays: DelayRecorder(nanoseconds: 60_000_000_000), refresher: refresher)
        let stream = await client.events()
        let collector = EventCollector(stream: stream)
        try await client.connect()

        try await client.processFrameForTests(#"{"type":"error","message":"unauthorized"}"#)

        try await waitUntil { factory.createdCount() == 2 }
        let second = try XCTUnwrap(factory.transport(at: 1))
        try await waitUntil { await second.sentTokens() == ["fresh-token"] }
        XCTAssertEqual(refresher.callCount(), 1)
        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-2"}"#)
        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .authenticated)
        let types = await collector.types()
        XCTAssertFalse(types.contains("error"), "鉴权错误不分发给上层")
        await client.disconnect()
        await collector.cancel()
    }

    func testRefreshRejectedStopsReconnectAndIgnoresTriggersUntilConnectAgain() async throws {
        let factory = ReconnectTransportFactory()
        let refresher = RefresherStub([.rejected])
        let client = makeClient(factory: factory, delays: DelayRecorder(), refresher: refresher)
        try await client.connect()

        try await client.processFrameForTests(#"{"type":"error","message":"unauthorized"}"#)
        try await waitUntil { await client.snapshot().reconnectHalted }

        let snapshot = await client.snapshot()
        XCTAssertEqual(snapshot.status, .error)
        XCTAssertEqual(refresher.callCount(), 1)
        await client.reconnectNow(reason: .foreground)
        await client.reconnectNow(reason: .networkRestored)
        try await Task.sleep(nanoseconds: 150_000_000)
        XCTAssertEqual(factory.createdCount(), 1, "停止后不再重连")

        // 重新登录后上层再次 connect：恢复正常。
        try await client.connect(accessToken: "after-login")
        XCTAssertEqual(factory.createdCount(), 2)
        let resumed = await client.snapshot()
        XCTAssertFalse(resumed.reconnectHalted)
        await client.disconnect()
    }

    func testStillUnauthorizedAfterRefreshStopsWithoutLoop() async throws {
        let factory = ReconnectTransportFactory()
        let refresher = RefresherStub([.refreshed("fresh-token"), .refreshed("another")])
        let client = makeClient(factory: factory, delays: DelayRecorder(), refresher: refresher)
        try await client.connect()

        try await client.processFrameForTests(#"{"type":"error","message":"unauthorized"}"#)
        try await waitUntil { factory.createdCount() == 2 }
        let second = try XCTUnwrap(factory.transport(at: 1))
        try await waitUntil { await second.sentTypes() == ["auth"] }
        await second.deliver(.text(#"{"type":"error","message":"unauthorized"}"#))

        try await waitUntil { await client.snapshot().reconnectHalted }
        try await Task.sleep(nanoseconds: 150_000_000)
        XCTAssertEqual(refresher.callCount(), 1, "刷新后仍被拒不再刷新")
        XCTAssertEqual(factory.createdCount(), 2)
    }

    func testTransientRefreshFailureBacksOffAndRefreshesAgainOnNextRejection() async throws {
        let factory = ReconnectTransportFactory()
        let delays = DelayRecorder()
        let refresher = RefresherStub([.failed, .refreshed("fresh-token")])
        let client = makeClient(factory: factory, delays: delays, refresher: refresher)
        try await client.connect()

        try await client.processFrameForTests(#"{"type":"error","message":"unauthorized"}"#)
        // 刷新暂时失败：按退避（不是立即）用旧令牌重连。
        try await waitUntil { factory.createdCount() == 2 }
        XCTAssertEqual(delays.attempts(), [1])
        let second = try XCTUnwrap(factory.transport(at: 1))
        try await waitUntil { await second.sentTokens() == ["access-token"] }

        await second.deliver(.text(#"{"type":"error","message":"unauthorized"}"#))
        try await waitUntil { factory.createdCount() == 3 }
        let third = try XCTUnwrap(factory.transport(at: 2))
        try await waitUntil { await third.sentTokens() == ["fresh-token"] }
        XCTAssertEqual(refresher.callCount(), 2)
        let snapshot = await client.snapshot()
        XCTAssertFalse(snapshot.reconnectHalted)
        await client.disconnect()
    }

    func testHandshakeUnauthorizedAndDeviceRevokedUseRefreshFlow() async throws {
        // 握手 401
        let factory = ReconnectTransportFactory()
        let refresher = RefresherStub([.refreshed("fresh-token")])
        let client = makeClient(factory: factory, delays: DelayRecorder(nanoseconds: 60_000_000_000), refresher: refresher)
        try await client.connect()
        let first = try XCTUnwrap(factory.transport(at: 0))
        await first.failReceive(WebSocketClosedError(closeCode: nil, httpStatus: 401, message: "HTTP 401"))
        try await waitUntil { factory.createdCount() == 2 }
        let second = try XCTUnwrap(factory.transport(at: 1))
        try await waitUntil { await second.sentTokens() == ["fresh-token"] }
        await client.disconnect()

        // 设备被撤销：刷新被拒 → 停止。
        let revokedFactory = ReconnectTransportFactory()
        let revokedRefresher = RefresherStub([.rejected])
        let revokedClient = makeClient(factory: revokedFactory, delays: DelayRecorder(), refresher: revokedRefresher)
        try await authenticate(revokedClient, factory: revokedFactory)
        let revoked = try XCTUnwrap(revokedFactory.transport(at: 0))
        await revoked.deliver(.text(#"{"type":"error","message":"设备已被撤销，连接即将关闭"}"#))
        await revoked.failReceive(WebSocketClosedError(closeCode: 1000, httpStatus: nil, message: "closed"))
        try await waitUntil { await revokedClient.snapshot().reconnectHalted }
        try await Task.sleep(nanoseconds: 100_000_000)
        XCTAssertEqual(revokedRefresher.callCount(), 1)
        XCTAssertEqual(revokedFactory.createdCount(), 1)
    }

    func testUnauthorizedWithoutRefresherStopsImmediately() async throws {
        let factory = ReconnectTransportFactory()
        let client = makeClient(factory: factory, delays: DelayRecorder())
        try await client.connect()
        try await client.processFrameForTests(#"{"type":"error","message":"unauthorized"}"#)
        let snapshot = await client.snapshot()
        XCTAssertTrue(snapshot.reconnectHalted)
        XCTAssertEqual(snapshot.status, .error)
        try await Task.sleep(nanoseconds: 100_000_000)
        XCTAssertEqual(factory.createdCount(), 1)
    }

    func testUpgradeRequiredStopsReconnect() async throws {
        let factory = ReconnectTransportFactory()
        let delays = DelayRecorder()
        let client = makeClient(factory: factory, delays: delays)
        try await client.connect()
        let first = try XCTUnwrap(factory.transport(at: 0))
        await first.failReceive(NetworkFailure.http(statusCode: 426, message: "HTTP 426"))
        try await waitUntil { await client.snapshot().reconnectHalted }
        try await Task.sleep(nanoseconds: 100_000_000)
        XCTAssertEqual(factory.createdCount(), 1)
        XCTAssertTrue(delays.attempts().isEmpty)
    }

    func testDisconnectDuringTokenRefreshDoesNotReconnect() async throws {
        let factory = ReconnectTransportFactory()
        let refresher = RefresherStub([.refreshed("fresh-token")], delayNanoseconds: 200_000_000)
        let client = makeClient(factory: factory, delays: DelayRecorder(), refresher: refresher)
        try await client.connect()
        try await client.processFrameForTests(#"{"type":"error","message":"unauthorized"}"#)
        // 刷新进行中：立即重连触发被忽略。
        await client.reconnectNow(reason: .foreground)
        XCTAssertEqual(factory.createdCount(), 1)

        await client.disconnect()
        try await Task.sleep(nanoseconds: 400_000_000)
        XCTAssertEqual(factory.createdCount(), 1)
    }

    // MARK: helpers

    private func makeClient(
        factory: ReconnectTransportFactory,
        delays: DelayRecorder,
        refresher: RefresherStub? = nil
    ) -> WebSocketClient {
        WebSocketClient(
            configuration: WebSocketConfiguration(environment: .simulatorDevelopment(), accessToken: "access-token"),
            transportFactory: { factory.next() },
            reconnectDelayProvider: { attempt in delays.record(attempt) },
            tokenRefresher: refresher.map { stub -> WebSocketClient.TokenRefresher in { await stub.next() } }
        )
    }

    private func authenticate(_ client: WebSocketClient, factory: ReconnectTransportFactory) async throws {
        try await client.connect()
        await client.ensureRoomsSubscribed([roomID])
        try await client.processFrameForTests(#"{"type":"authed","conn_id":"conn-1"}"#)
    }

    private static func messageFrame(id: String) -> String {
        #"{"type":"message","message_id":"\#(id)","room_id":"r1","sender_id":"u2","content":"hi","message_type":"text","timestamp":"2026-11-24T00:00:00Z"}"#
    }
}

// MARK: - Test doubles

private actor ReconnectMockTransport: WebSocketTransport {
    private let failSend: Bool
    private var sentTexts: [String] = []
    private var continuations: [CheckedContinuation<WebSocketFrame, Error>] = []
    private var queued: [Result<WebSocketFrame, Error>] = []
    private var closed = false

    init(failSend: Bool) {
        self.failSend = failSend
    }

    func connect(url: URL) async throws {}

    func sendText(_ text: String) async throws {
        if failSend {
            throw URLError(.cannotConnectToHost)
        }
        sentTexts.append(text)
    }

    func receiveText() async throws -> String {
        guard case .text(let text) = try await receiveFrame() else {
            throw RedCodeError.network("binary")
        }
        return text
    }

    func receiveFrame() async throws -> WebSocketFrame {
        if !queued.isEmpty {
            return try queued.removeFirst().get()
        }
        if closed {
            throw CancellationError()
        }
        return try await withCheckedThrowingContinuation { continuations.append($0) }
    }

    func deliver(_ frame: WebSocketFrame) {
        if continuations.isEmpty {
            queued.append(.success(frame))
        } else {
            continuations.removeFirst().resume(returning: frame)
        }
    }

    func failReceive(_ error: Error) {
        if continuations.isEmpty {
            queued.append(.failure(error))
        } else {
            continuations.removeFirst().resume(throwing: error)
        }
    }

    func close() async {
        closed = true
        for continuation in continuations {
            continuation.resume(throwing: CancellationError())
        }
        continuations.removeAll()
    }

    func sentPayloads() -> [[String: Any]] {
        sentTexts.compactMap { try? JSONSerialization.jsonObject(with: Data($0.utf8)) as? [String: Any] }
    }

    func sentTypes() -> [String] {
        sentPayloads().compactMap { $0["type"] as? String }.filter { $0 != "presence" }
    }

    func sentTokens() -> [String] {
        sentPayloads().filter { $0["type"] as? String == "auth" }.compactMap { $0["token"] as? String }
    }
}

private final class ReconnectTransportFactory: @unchecked Sendable {
    private let lock = NSLock()
    private var failingSendCount: Int
    private var transports: [ReconnectMockTransport] = []

    init(failingSendCount: Int = 0) {
        self.failingSendCount = failingSendCount
    }

    func next() -> any WebSocketTransport {
        lock.withLock {
            let fail = failingSendCount > 0
            if fail { failingSendCount -= 1 }
            let transport = ReconnectMockTransport(failSend: fail)
            transports.append(transport)
            return transport
        }
    }

    func createdCount() -> Int {
        lock.withLock { transports.count }
    }

    func transport(at index: Int) -> ReconnectMockTransport? {
        lock.withLock { index < transports.count ? transports[index] : nil }
    }
}

private final class DelayRecorder: @unchecked Sendable {
    private let lock = NSLock()
    private let nanoseconds: UInt64
    private var recorded: [Int] = []

    init(nanoseconds: UInt64 = 0) {
        self.nanoseconds = nanoseconds
    }

    func record(_ attempt: Int) -> UInt64 {
        lock.withLock { recorded.append(attempt) }
        return nanoseconds
    }

    func attempts() -> [Int] {
        lock.withLock { recorded }
    }
}

private final class RefresherStub: @unchecked Sendable {
    private let lock = NSLock()
    private var results: [AccessTokenRefreshResult]
    private var calls = 0
    private let delayNanoseconds: UInt64

    init(_ results: [AccessTokenRefreshResult], delayNanoseconds: UInt64 = 0) {
        self.results = results
        self.delayNanoseconds = delayNanoseconds
    }

    func next() async -> AccessTokenRefreshResult {
        let result: AccessTokenRefreshResult = lock.withLock {
            calls += 1
            return results.isEmpty ? .rejected : results.removeFirst()
        }
        if delayNanoseconds > 0 {
            try? await Task.sleep(nanoseconds: delayNanoseconds)
        }
        return result
    }

    func callCount() -> Int {
        lock.withLock { calls }
    }
}

private actor EventCollector {
    private var events: [WebSocketServerEvent] = []
    private var task: Task<Void, Never>?

    init(stream: AsyncStream<WebSocketServerEvent>) {
        task = nil
        Task { await self.start(stream) }
    }

    private func start(_ stream: AsyncStream<WebSocketServerEvent>) {
        task = Task {
            for await event in stream {
                self.append(event)
            }
        }
    }

    private func append(_ event: WebSocketServerEvent) {
        events.append(event)
    }

    func types() -> [String] {
        events.map(\.type)
    }

    func messageIDs() -> [String] {
        events.filter { $0.type == "message" }.compactMap { $0.stringValue(for: "message_id") }
    }

    func cancel() {
        task?.cancel()
    }
}

private func waitUntil(
    timeout: TimeInterval = 2,
    predicate: () async throws -> Bool
) async throws {
    let deadline = Date().addingTimeInterval(timeout)
    while Date() < deadline {
        if try await predicate() {
            return
        }
        try await Task.sleep(nanoseconds: 20_000_000)
    }
    XCTFail("Condition was not met before timeout")
}
