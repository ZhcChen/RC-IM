import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 011 T043：启动错误页与重试、桌面图标未读角标、`friend_request_update` 实时刷新。
@MainActor
final class T043AuthStartupTests: XCTestCase {
    override func tearDown() {
        RedCodeL10n.override = nil
        super.tearDown()
    }

    // MARK: - 启动失败与重试

    private final class Box {}

    func testStartupRetryRebootstrapsUntilSuccess() {
        var calls = 0
        let box = Box()
        let startup = AppStartup<Box> {
            calls += 1
            return calls < 3 ? .failure(.database("disk full #\(calls)")) : .success(box)
        }
        XCTAssertNil(startup.value)
        XCTAssertEqual(startup.result.failureValue, .database("disk full #1"))

        startup.retry()
        XCTAssertEqual(startup.attempts, 2)
        XCTAssertEqual(startup.result.failureValue, .database("disk full #2"))

        startup.retry()
        XCTAssertTrue(startup.value === box)
        XCTAssertEqual(calls, 3)

        // 已成功后重试不再装配。
        startup.retry()
        XCTAssertEqual(calls, 3)
        XCTAssertEqual(startup.attempts, 3)
    }

    func testStartupErrorTextsExistInAllNineLanguages() {
        let keys = ["startup_config_title", "startup_config_body", "startup_database_title", "startup_database_body", "startup_retry"]
        for language in AppLanguage.allCases {
            for key in keys {
                let value = RedCodeL10n.string(key, language: language)
                XCTAssertNotEqual(value, key, "\(language.rawValue) 缺 \(key)")
            }
        }
        RedCodeL10n.override = .simplifiedChinese
        XCTAssertEqual(AppStartupError.database("x").title, "无法打开本地数据")
        XCTAssertEqual(AppStartupError.configuration("bad").title, "配置无效")
        XCTAssertEqual(AppStartupError.database(" SQLite error 13 ").technicalDetail, "SQLite error 13")
        XCTAssertNil(AppStartupError.database("  ").technicalDetail)
        XCTAssertTrue(AppStartupError.database("x").description.hasPrefix("local database open failed"))
    }

    // MARK: - 桌面图标角标

    func testIconBadgeCountSkipsMutedAndNegative() {
        let chats = [
            ChatSummary(roomID: "a", displayName: "A", unreadCount: 3),
            ChatSummary(roomID: "b", displayName: "B", unreadCount: 5, isMuted: true),
            ChatSummary(roomID: "c", displayName: "C", unreadCount: 7, notificationSettings: 2),
            ChatSummary(roomID: "d", displayName: "D", unreadCount: 2, notificationSettings: 1),
            ChatSummary(roomID: "e", displayName: "E", unreadCount: -4),
        ]
        // 静音（is_muted 或 notification_settings=2）不计；“仅@”计入；负数按 0。
        XCTAssertEqual(AppIconBadge.count(for: chats), 5)
    }

    private final class RecordingBadgeSetter: AppIconBadgeSetting, @unchecked Sendable {
        var values: [Int] = []
        func setBadgeCount(_ count: Int) async { values.append(count) }
    }

    func testIconBadgeControllerWritesOnlyOnChange() async {
        let setter = RecordingBadgeSetter()
        let controller = AppIconBadgeController(setter: setter)
        await controller.update(chats: [])
        await controller.update(chats: [ChatSummary(roomID: "a", displayName: "A", unreadCount: 4)])
        await controller.update(chats: [ChatSummary(roomID: "a", displayName: "A", unreadCount: 4)])
        await controller.update(chats: [ChatSummary(roomID: "a", displayName: "A", unreadCount: 4, isMuted: true)])
        await controller.clear()
        XCTAssertEqual(setter.values, [0, 4, 0], "首次写入覆盖残留；相同值不重复写；静音后清零")
    }

    func testIconBadgeControllerCapsAt99() async {
        let setter = RecordingBadgeSetter()
        let controller = AppIconBadgeController(setter: setter)
        await controller.update(chats: [ChatSummary(roomID: "a", displayName: "A", unreadCount: 99)])
        await controller.update(chats: [
            ChatSummary(roomID: "a", displayName: "A", unreadCount: 120),
            ChatSummary(roomID: "b", displayName: "B", unreadCount: 30),
        ])
        await controller.apply(count: 5000)
        XCTAssertEqual(setter.values, [99], "超过 99 只显示 99；封顶后数值不变不重复写")
    }

    // MARK: - friend_request_update

    func testContactsHandleFriendRequestUpdateRefreshesBadgeContactsAndRevision() async throws {
        let cache = GRDBContactCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let api = MockFriendAPIService(
            friends: [FriendInfo(id: "f1", user: AuthUser(id: "user-2", username: "bob"), createdAt: Date(timeIntervalSince1970: 1))],
            incomingRequests: [
                FriendRequestInfo(
                    id: "r1",
                    requester: AuthUser(id: "user-3", username: "alice"),
                    addressee: AuthUser(id: "me", username: "me"),
                    status: .pending,
                    isIncoming: true
                ),
            ]
        )
        let controller = ContactsController(api: api, cacheStore: cache)
        XCTAssertEqual(controller.friendRequestRevision, 0)

        await controller.handleFriendRequestUpdate(token: "tok")

        XCTAssertEqual(controller.friendRequestRevision, 1)
        XCTAssertEqual(controller.pendingIncomingCount, 1)
        XCTAssertEqual(controller.contacts.map(\.userID), ["user-2"])
        let calls = await api.calls
        XCTAssertTrue(calls.contains(.fetchFriends(token: "tok")))
        XCTAssertTrue(calls.contains(.fetchFriendRequests(direction: "incoming", status: "pending", token: "tok")))
    }

    private func waitUntil(timeout: TimeInterval = 2, _ condition: @escaping @MainActor () -> Bool) async throws {
        let deadline = Date().addingTimeInterval(timeout)
        while !condition() {
            if Date() > deadline { XCTFail("等待超时"); return }
            try await Task.sleep(nanoseconds: 10_000_000)
        }
    }
}

private extension Result {
    var failureValue: Failure? {
        if case .failure(let error) = self { error } else { nil }
    }
}
