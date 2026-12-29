import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

@MainActor
final class PresenceControllerTests: XCTestCase {
    // MARK: 私聊轮询

    func testChatPollsImmediatelyThenEvery30SecondsAndStopsOnLeave() async throws {
        let api = FakePresenceAPI()
        await api.setResult([UserPresence(userID: "peer", online: true)])
        let ticker = ManualPresenceTicker()
        let controller = PresenceController(api: api, tokenProvider: { "tok" }, ticker: ticker)

        controller.enterChat(peerID: "peer")
        try await waitUntil { await api.calls.count == 1 }
        let awaited1 = await api.calls.first
        XCTAssertEqual(awaited1, ["peer"])
        try await waitUntil { ticker.pendingCount == 1 }
        XCTAssertEqual(ticker.requestedIntervals, [30])
        XCTAssertTrue(controller.isOnline("peer"))

        ticker.advance()
        try await waitUntil { await api.calls.count == 2 }

        controller.leaveChat(peerID: "peer")
        XCTAssertFalse(controller.isChatPolling)
        try await waitUntil { ticker.pendingCount == 0 }
        ticker.advance()
        try await Task.sleep(nanoseconds: 50_000_000)
        let awaited2 = await api.calls.count
        XCTAssertEqual(awaited2, 2)
    }

    func testLeavingDifferentChatDoesNotStopCurrentChat() async throws {
        let api = FakePresenceAPI()
        let ticker = ManualPresenceTicker()
        let controller = PresenceController(api: api, tokenProvider: { "tok" }, ticker: ticker)

        controller.enterChat(peerID: "a")
        controller.enterChat(peerID: "b")
        controller.leaveChat(peerID: "a")

        XCTAssertTrue(controller.isChatPolling)
        try await waitUntil { await api.calls.contains(["b"]) }
        controller.leaveChat(peerID: "b")
        XCTAssertFalse(controller.isChatPolling)
    }

    func testBackgroundPausesAllPollingAndForegroundResumesWithImmediateQuery() async throws {
        let api = FakePresenceAPI()
        let ticker = ManualPresenceTicker()
        let controller = PresenceController(api: api, tokenProvider: { "tok" }, listTargets: { ["f1"] }, ticker: ticker)

        controller.enterChat(peerID: "peer")
        controller.setListVisible(.chats, visible: true)
        try await waitUntil { await api.calls.count == 2 }

        controller.setAppForeground(false)
        XCTAssertFalse(controller.isChatPolling)
        XCTAssertFalse(controller.isListPolling)
        try await waitUntil { ticker.pendingCount == 0 }

        controller.setAppForeground(true)
        XCTAssertTrue(controller.isChatPolling)
        XCTAssertTrue(controller.isListPolling)
        try await waitUntil { await api.calls.count == 4 }
    }

    // MARK: 列表批量

    func testListPollingDedupesAndSplitsInto200PerBatchEvery60Seconds() async throws {
        let api = FakePresenceAPI()
        let ticker = ManualPresenceTicker()
        let ids = (0..<450).map { "u\($0)" }
        let controller = PresenceController(
            api: api,
            tokenProvider: { "tok" },
            listTargets: { ids + ids.prefix(30) + ["", "  "] },
            ticker: ticker
        )

        controller.setListVisible(.contacts, visible: true)
        try await waitUntil { await api.calls.count == 3 }
        let calls = await api.calls
        XCTAssertEqual(calls.map(\.count), [200, 200, 50])
        XCTAssertEqual(calls.flatMap { $0 }, ids)
        try await waitUntil { ticker.pendingCount == 1 }
        XCTAssertEqual(ticker.requestedIntervals, [60])

        // 两个列表来源共享一个轮询；全部不可见才停止。
        controller.setListVisible(.chats, visible: true)
        controller.setListVisible(.contacts, visible: false)
        XCTAssertTrue(controller.isListPolling)
        controller.setListVisible(.chats, visible: false)
        XCTAssertFalse(controller.isListPolling)
    }

    func testMissingIDsAreTreatedAsUnknownAndRemovedFromCache() async throws {
        let api = FakePresenceAPI()
        let controller = PresenceController(api: api, tokenProvider: { "tok" }, ticker: ManualPresenceTicker())

        await api.setResult([UserPresence(userID: "a", online: true), UserPresence(userID: "b", online: true)])
        await controller.refresh(userIDs: ["a", "b"])
        XCTAssertTrue(controller.isOnline("b"))

        await api.setResult([UserPresence(userID: "a", online: false)])
        await controller.refresh(userIDs: ["a", "b"])
        XCTAssertEqual(controller.presence(for: "a")?.online, false)
        XCTAssertNil(controller.presence(for: "b"))
        XCTAssertNotNil(controller.lastRefreshAt)
    }

    func testListTargetsDidChangeOnlyQueriesNewIDsWhileVisible() async throws {
        let api = FakePresenceAPI()
        var targets = ["a", "b"]
        let controller = PresenceController(
            api: api,
            tokenProvider: { "tok" },
            listTargets: { targets },
            ticker: ManualPresenceTicker()
        )

        await controller.listTargetsDidChange() // 不可见：不请求
        let awaited3 = await api.calls.count
        XCTAssertEqual(awaited3, 0)

        controller.setListVisible(.chats, visible: true)
        try await waitUntil { await api.calls.count == 1 }
        targets = ["a", "b", "c"]
        await controller.listTargetsDidChange()
        let awaited4 = await api.calls.last
        XCTAssertEqual(awaited4, ["c"])
        await controller.listTargetsDidChange()
        let awaited5 = await api.calls.count
        XCTAssertEqual(awaited5, 2)
    }

    func testNoTokenSkipsRequests() async throws {
        let api = FakePresenceAPI()
        let controller = PresenceController(api: api, tokenProvider: { nil }, ticker: ManualPresenceTicker())
        await controller.refresh(userIDs: ["a"])
        let awaited6 = await api.calls.count
        XCTAssertEqual(awaited6, 0)
    }

    // MARK: 旧服务端

    func testNotFoundDisablesPresenceForProcess() async throws {
        let api = FakePresenceAPI()
        await api.setResult([UserPresence(userID: "peer", online: true)])
        let ticker = ManualPresenceTicker()
        let controller = PresenceController(api: api, tokenProvider: { "tok" }, listTargets: { ["x"] }, ticker: ticker)
        await controller.refresh(userIDs: ["peer"])
        XCTAssertTrue(controller.isOnline("peer"))

        await api.setFailure(NetworkFailure.http(statusCode: 404, message: "Not Found"))
        controller.enterChat(peerID: "peer")
        try await waitUntil { !controller.isSupported }
        XCTAssertFalse(controller.isChatPolling)
        XCTAssertTrue(controller.entries.isEmpty)

        let callsAfterDisable = await api.calls.count
        controller.setListVisible(.chats, visible: true)
        controller.enterChat(peerID: "other")
        await controller.refresh(userIDs: ["peer"])
        XCTAssertFalse(controller.isListPolling)
        let awaited7 = await api.calls.count
        XCTAssertEqual(awaited7, callsAfterDisable)
    }

    func testTransientFailureKeepsPollingAndCache() async throws {
        let api = FakePresenceAPI()
        await api.setResult([UserPresence(userID: "peer", online: true)])
        let controller = PresenceController(api: api, tokenProvider: { "tok" }, ticker: ManualPresenceTicker())
        await controller.refresh(userIDs: ["peer"])

        await api.setFailure(NetworkFailure.http(statusCode: 500, message: "boom"))
        controller.enterChat(peerID: "peer")
        try await waitUntil { await api.calls.count == 2 }
        XCTAssertTrue(controller.isSupported)
        XCTAssertTrue(controller.isChatPolling)
        XCTAssertTrue(controller.isOnline("peer"))
    }

    func testResetClearsCacheAndStopsPolling() async throws {
        let api = FakePresenceAPI()
        await api.setResult([UserPresence(userID: "peer", online: true)])
        let controller = PresenceController(api: api, tokenProvider: { "tok" }, ticker: ManualPresenceTicker())
        controller.enterChat(peerID: "peer")
        try await waitUntil { controller.isOnline("peer") }

        controller.reset()
        XCTAssertFalse(controller.isChatPolling)
        XCTAssertTrue(controller.entries.isEmpty)
    }

    // MARK: 实时上报

    func testRealtimeControllerForwardsPresenceStateToWebSocket() async throws {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let socket = PresenceRecordingWebSocket()
        let realtime = ChatRealtimeController(
            webSocket: socket,
            listController: ChatListController(api: MockChatDetailAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db)),
            messageCacheStore: GRDBMessageCacheStore(database: db)
        )

        await realtime.updatePresence(foreground: false)
        await realtime.updatePresence(foreground: true)

        let awaited8 = await socket.states
        XCTAssertEqual(awaited8, [.background, .foreground])
    }

    // MARK: 副标题文案

    func testSubtitleCoversEveryTimeBucketInChinese() throws {
        let calendar = Self.shanghaiCalendar
        let now = try Self.date("2026-11-15 15:30", calendar)
        let zh = AppLanguage.simplifiedChinese
        func text(_ presence: UserPresence?) -> String? {
            PresenceText.subtitle(for: presence, now: now, calendar: calendar, language: zh)
        }
        func offline(_ value: String) throws -> UserPresence {
            UserPresence(userID: "u", online: false, lastSeenAt: try Self.date(value, calendar))
        }

        XCTAssertNil(text(nil))
        // 服务端返回了该用户但离线且无时间：兜底“很久以前在线”；未返回（nil）仍隐藏。
        XCTAssertEqual(text(UserPresence(userID: "u", online: false, lastSeenAt: nil)), "很久以前在线")
        XCTAssertEqual(text(UserPresence(userID: "u", online: true, lastSeenAt: nil)), "在线")
        XCTAssertEqual(text(UserPresence(userID: "u", online: false, lastSeenAt: now.addingTimeInterval(-30))), "刚刚在线")
        // 时钟偏差导致的未来时间也按“刚刚”。
        XCTAssertEqual(text(UserPresence(userID: "u", online: false, lastSeenAt: now.addingTimeInterval(120))), "刚刚在线")
        XCTAssertEqual(text(UserPresence(userID: "u", online: false, lastSeenAt: now.addingTimeInterval(-5 * 60 - 10))), "5 分钟前在线")
        XCTAssertEqual(text(UserPresence(userID: "u", online: false, lastSeenAt: now.addingTimeInterval(-59 * 60))), "59 分钟前在线")
        XCTAssertEqual(text(try offline("2026-11-15 12:10")), "3 小时前在线")
        XCTAssertEqual(text(try offline("2026-11-15 00:05")), "15 小时前在线")
        XCTAssertEqual(text(try offline("2026-11-14 23:50")), "昨天 23:50 在线")
        XCTAssertEqual(text(try offline("2026-11-14 08:05")), "昨天 08:05 在线")
        XCTAssertEqual(text(try offline("2026-11-13 22:00")), "11-13 在线")
        XCTAssertEqual(text(try offline("2026-01-02 10:00")), "01-02 在线")
        XCTAssertEqual(text(try offline("2025-12-31 10:00")), "2025-12-31 在线")
    }

    func testSubtitleMinutesBucketWinsAcrossMidnight() throws {
        let calendar = Self.shanghaiCalendar
        let now = try Self.date("2026-11-15 00:10", calendar)
        let lastSeen = try Self.date("2026-11-14 23:50", calendar)
        let text = PresenceText.subtitle(
            for: UserPresence(userID: "u", online: false, lastSeenAt: lastSeen),
            now: now,
            calendar: calendar,
            language: .simplifiedChinese
        )
        XCTAssertEqual(text, "20 分钟前在线")
    }

    func testSubtitleSpanishAndEveryLanguageHasKeys() throws {
        let calendar = Self.shanghaiCalendar
        let now = try Self.date("2026-11-15 15:30", calendar)
        let es = AppLanguage.spanish
        XCTAssertEqual(
            PresenceText.subtitle(for: UserPresence(userID: "u", online: true), now: now, calendar: calendar, language: es),
            "En línea"
        )
        XCTAssertEqual(
            PresenceText.subtitle(
                for: UserPresence(userID: "u", online: false, lastSeenAt: now.addingTimeInterval(-7 * 60)),
                now: now, calendar: calendar, language: es
            ),
            "Activo hace 7 min"
        )
        XCTAssertEqual(
            PresenceText.subtitle(
                for: UserPresence(userID: "u", online: false, lastSeenAt: try Self.date("2026-11-14 21:05", calendar)),
                now: now, calendar: calendar, language: es
            ),
            "Activo ayer a las 21:05"
        )
        XCTAssertEqual(
            PresenceText.subtitle(
                for: UserPresence(userID: "u", online: false, lastSeenAt: nil),
                now: now, calendar: calendar, language: es
            ),
            "Visto hace mucho tiempo"
        )
        XCTAssertEqual(
            PresenceText.subtitle(
                for: UserPresence(userID: "u", online: false, lastSeenAt: nil),
                now: now, calendar: calendar, language: .english
            ),
            "Last seen a long time ago"
        )

        let keys = [
            "presence_online", "presence_last_seen_just_now", "presence_last_seen_minutes",
            "presence_last_seen_hours", "presence_last_seen_yesterday", "presence_last_seen_date",
            "presence_last_seen_long_ago",
        ]
        for language in AppLanguage.allCases {
            let bundle = try XCTUnwrap(RedCodeL10n.bundle(for: language), "\(language)")
            for key in keys {
                let value = bundle.localizedString(forKey: key, value: "__missing__", table: "L10nChat")
                XCTAssertNotEqual(value, "__missing__", "\(language) 缺少 \(key)")
            }
        }
    }

    private static var shanghaiCalendar: Calendar {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "Asia/Shanghai")!
        return calendar
    }

    private static func date(_ value: String, _ calendar: Calendar) throws -> Date {
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.dateFormat = "yyyy-MM-dd HH:mm"
        return try XCTUnwrap(formatter.date(from: value))
    }
}

// MARK: 测试替身

private actor FakePresenceAPI: PresenceAPIService {
    private(set) var calls: [[String]] = []
    private var result: [UserPresence] = []
    private var failure: (any Error)?

    func setResult(_ result: [UserPresence]) {
        self.result = result
        failure = nil
    }

    func setFailure(_ error: any Error) {
        failure = error
    }

    func fetchPresence(userIDs: [String], token: String) async throws -> [UserPresence] {
        calls.append(userIDs)
        if let failure {
            throw failure
        }
        let wanted = Set(userIDs)
        return result.filter { wanted.contains($0.userID) }
    }
}

/// 手动推进的等待器：`advance()` 一次唤醒所有在等的轮询；任务被取消时立即抛出 CancellationError。
private final class ManualPresenceTicker: PresenceTicker, @unchecked Sendable {
    private let lock = NSLock()
    private var waiters: [UUID: CheckedContinuation<Void, Error>] = [:]
    private var intervals: [TimeInterval] = []

    var pendingCount: Int {
        lock.lock(); defer { lock.unlock() }
        return waiters.count
    }

    var requestedIntervals: [TimeInterval] {
        lock.lock(); defer { lock.unlock() }
        return intervals
    }

    func sleep(seconds: TimeInterval) async throws {
        let id = UUID()
        try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
                lock.lock()
                if Task.isCancelled {
                    lock.unlock()
                    continuation.resume(throwing: CancellationError())
                    return
                }
                waiters[id] = continuation
                intervals.append(seconds)
                lock.unlock()
            }
        } onCancel: {
            lock.lock()
            let continuation = waiters.removeValue(forKey: id)
            lock.unlock()
            continuation?.resume(throwing: CancellationError())
        }
    }

    func advance() {
        lock.lock()
        let pending = Array(waiters.values)
        waiters.removeAll()
        lock.unlock()
        pending.forEach { $0.resume() }
    }
}

private actor PresenceRecordingWebSocket: ChatWebSocketService {
    private(set) var states: [WebSocketPresenceState] = []

    func connect(accessToken: String?) async throws {}
    func disconnect() async {}
    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {}
    func eventStream() async -> AsyncStream<WebSocketServerEvent> { AsyncStream { _ in } }
    func snapshot() async -> WebSocketClientSnapshot { WebSocketClientSnapshot(status: .disconnected) }
    func setPresenceState(_ state: WebSocketPresenceState) async {
        states.append(state)
    }
}

private func waitUntil(
    timeout: TimeInterval = 2,
    predicate: @MainActor () async throws -> Bool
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
