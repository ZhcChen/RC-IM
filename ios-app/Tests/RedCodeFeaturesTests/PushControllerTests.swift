import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

@MainActor
final class PushControllerTests: XCTestCase {
    func testRequestLocalNotificationPermissionUpdatesState() async throws {
        let localNotifications = MockLocalNotificationScheduler(permissionResult: true)
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: MockPushAPIService(),
            identityStore: MockPushDeviceIdentityStore(),
            localNotifications: localNotifications
        )

        let granted = await controller.requestLocalNotificationPermission()

        XCTAssertTrue(granted)
        XCTAssertTrue(controller.notificationPermissionGranted)
        XCTAssertEqual(localNotifications.authorizationRequests, 1)
    }

    func testRegisterFCMTokenUploadsDeviceAndPersistsIdentity() async throws {
        let api = MockPushAPIService()
        let identityStore = MockPushDeviceIdentityStore(deviceID: "device-1")
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: api,
            identityStore: identityStore,
            localNotifications: MockLocalNotificationScheduler()
        )

        try await controller.registerFCMDeviceToken("fcm-token")

        let calls = await api.recordedCalls()
        XCTAssertEqual(calls, [
            .register(
                token: "access-token",
                deviceID: "device-1",
                deviceToken: "fcm-token",
                platform: ClientPlatform.current.identifier,
                channel: "fcm"
            ),
        ])
        XCTAssertEqual(controller.registeredIdentity?.deviceID, "device-1")
        XCTAssertEqual(controller.registeredIdentity?.deviceToken, "fcm-token")
        XCTAssertEqual(controller.registeredIdentity?.channel, "fcm")
        XCTAssertNil(controller.lastErrorMessage)
    }

    /// 011 T052（审计 E8）：登记失败或 APNs 注册失败后标记需要重试，成功后清除。
    func testRegistrationFailureMarksRetryUntilSuccess() async throws {
        let api = MockPushAPIService()
        await api.failNextRegistrations(1)
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: api,
            identityStore: MockPushDeviceIdentityStore(deviceID: "device-r"),
            localNotifications: MockLocalNotificationScheduler()
        )
        XCTAssertFalse(controller.registrationNeedsRetry)

        do {
            try await controller.registerAPNsDeviceToken(Data([0x01]))
            XCTFail("expected failure")
        } catch {}
        XCTAssertTrue(controller.registrationNeedsRetry, "服务端登记失败后需要重试")

        try await controller.registerAPNsDeviceToken(Data([0x01]))
        XCTAssertFalse(controller.registrationNeedsRetry, "重试成功后清除")

        controller.recordRemoteRegistrationFailure("no network")
        XCTAssertTrue(controller.registrationNeedsRetry, "APNs 注册失败也需要重试")
    }

    /// 审查发现 10：4xx / success=false 不重试；5xx 重试；重试有最小间隔；登记进行中不并发；退出复位。
    func testRegistrationRetryBackoffInFlightAndPermanentFailures() async throws {
        let api = MockPushAPIService()
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: api,
            identityStore: MockPushDeviceIdentityStore(deviceID: "device-b"),
            localNotifications: MockLocalNotificationScheduler()
        )

        await api.failNextRegistrations(1, with: NetworkFailure.http(statusCode: 400, message: "bad token"))
        do { try await controller.registerAPNsDeviceToken(Data([0x01])); XCTFail("expected failure") } catch {}
        XCTAssertFalse(controller.registrationNeedsRetry, "4xx 属永久性失败，不重试")

        await api.rejectRegistrations(true)
        do { try await controller.registerAPNsDeviceToken(Data([0x01])); XCTFail("expected failure") } catch {}
        XCTAssertFalse(controller.registrationNeedsRetry, "success=false 不重试")
        await api.rejectRegistrations(false)

        await api.failNextRegistrations(1, with: NetworkFailure.http(statusCode: 503, message: "busy"))
        do { try await controller.registerAPNsDeviceToken(Data([0x01])); XCTFail("expected failure") } catch {}
        XCTAssertTrue(controller.registrationNeedsRetry, "5xx 重试")

        let start = Date()
        XCTAssertTrue(controller.beginRegistrationRetryIfNeeded(now: start))
        XCTAssertFalse(controller.beginRegistrationRetryIfNeeded(now: start.addingTimeInterval(5)), "间隔不足不重试")
        XCTAssertTrue(controller.beginRegistrationRetryIfNeeded(now: start.addingTimeInterval(61)))

        // 登记进行中：再次触发的登记跳过，回前台也不发起重试。
        await api.delayRegistrations(nanoseconds: 200_000_000)
        let first = Task { try await controller.registerAPNsDeviceToken(Data([0x02])) }
        try await Task.sleep(nanoseconds: 50_000_000)
        XCTAssertTrue(controller.isRegistrationInFlight)
        XCTAssertFalse(controller.beginRegistrationRetryIfNeeded(now: start.addingTimeInterval(500)), "进行中不重试")
        try await controller.registerAPNsDeviceToken(Data([0x02]))
        try await first.value
        let registers = await api.recordedCalls().filter { if case .register = $0 { return true } else { return false } }
        XCTAssertEqual(registers.count, 4, "并发的第二次登记被跳过（3 次失败 + 1 次成功）")
        XCTAssertFalse(controller.registrationNeedsRetry)

        controller.recordRemoteRegistrationFailure("no network")
        await controller.clearNotificationState()
        XCTAssertFalse(controller.registrationNeedsRetry, "退出登录复位")
    }

    func testRegisterAPNsTokenConvertsTokenDataToHex() async throws {
        let api = MockPushAPIService()
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: api,
            identityStore: MockPushDeviceIdentityStore(deviceID: "device-apns"),
            localNotifications: MockLocalNotificationScheduler()
        )

        try await controller.registerAPNsDeviceToken(Data([0x0a, 0xff, 0x10]))

        let calls = await api.recordedCalls()
        XCTAssertEqual(calls, [
            .register(
                token: "access-token",
                deviceID: "device-apns",
                deviceToken: "0aff10",
                platform: ClientPlatform.current.identifier,
                channel: "apns"
            ),
        ])
    }

    func testRegisterDeviceRequiresAuthenticatedSession() async throws {
        let controller = PushController(
            authController: try await makeAuthController(authenticated: false),
            api: MockPushAPIService(),
            identityStore: MockPushDeviceIdentityStore(),
            localNotifications: MockLocalNotificationScheduler()
        )

        do {
            try await controller.registerFCMDeviceToken("fcm-token")
            XCTFail("Expected unauthenticated push registration failure")
        } catch let error as RedCodeError {
            XCTAssertEqual(error, .authentication(RedCodeL10n.string("contacts_login_required")))
        }
    }

    func testUnregisterCurrentDeviceCallsBackendAndClearsRegisteredToken() async throws {
        let api = MockPushAPIService()
        let identityStore = MockPushDeviceIdentityStore(deviceID: "device-1")
        try identityStore.saveRegisteredToken("fcm-token", channel: "fcm")
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: api,
            identityStore: identityStore,
            localNotifications: MockLocalNotificationScheduler()
        )

        await controller.unregisterCurrentDevice()

        let calls = await api.recordedCalls()
        XCTAssertEqual(calls, [
            .unregister(token: "access-token", deviceID: "device-1"),
        ])
        let identity = try XCTUnwrap(try identityStore.loadIdentity())
        XCTAssertNil(identity.deviceToken)
        XCTAssertNil(identity.channel)
        XCTAssertEqual(controller.registeredIdentity?.deviceID, "device-1")
        XCTAssertNil(controller.registeredIdentity?.deviceToken)
    }

    func testLocalNotificationSkipsForegroundAndOwnMessagesThenSchedulesBackgroundIncomingMessage() async throws {
        let localNotifications = MockLocalNotificationScheduler()
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: MockPushAPIService(),
            identityStore: MockPushDeviceIdentityStore(),
            localNotifications: localNotifications
        )
        let chat = ChatSummary(roomID: "room-1", displayName: "Alice", roomType: .privateChat)

        await controller.maybeShowChatMessage(
            chatMessage(id: "foreground", senderID: "user-2", content: "hello"),
            chat: chat
        )
        controller.updateAppActiveState(false)
        await controller.maybeShowChatMessage(
            chatMessage(id: "own", senderID: "user-1", content: "mine"),
            chat: chat
        )
        await controller.maybeShowChatMessage(
            chatMessage(id: "incoming", senderID: "user-2", content: "hello"),
            chat: chat
        )

        XCTAssertEqual(localNotifications.scheduled.map(\.identifier), ["incoming"])
        XCTAssertEqual(localNotifications.scheduled.first?.title, "Alice")
        XCTAssertEqual(localNotifications.scheduled.first?.body, "hello")
        XCTAssertEqual(localNotifications.scheduled.first?.payload.roomID, "room-1")
        XCTAssertEqual(localNotifications.scheduled.first?.payload.messageID, "incoming")
    }

    func testLocalNotificationTitleLocalizesDefaultChatNameBeforeScheduling() async throws {
        RedCodeL10n.override = .spanish
        defer { RedCodeL10n.override = nil }
        let localNotifications = MockLocalNotificationScheduler()
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: MockPushAPIService(),
            identityStore: MockPushDeviceIdentityStore(),
            localNotifications: localNotifications
        )
        controller.updateAppActiveState(false)
        await controller.maybeShowChatMessage(
            chatMessage(id: "m1", senderID: "user-2", content: "hello"),
            chat: ChatSummary(roomID: "room-1", displayName: "群聊", roomType: .group)
        )
        XCTAssertEqual(localNotifications.scheduled.first?.title, RedCodeL10n.string("chat_default_group"))
        XCTAssertEqual(localNotifications.scheduled.first?.payload.chatName, "群聊", "payload 保留原始值")
    }

    func testEncryptedLocalNotificationUsesFixedPlaceholder() async throws {
        let localNotifications = MockLocalNotificationScheduler()
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: MockPushAPIService(),
            identityStore: MockPushDeviceIdentityStore(),
            localNotifications: localNotifications
        )
        controller.updateAppActiveState(false)
        let encrypted = ChatMessage(
            id: "encrypted",
            roomID: "room-1",
            senderID: "user-2",
            senderName: "Alice",
            content: "decrypted secret",
            encryptedContent: "Y2lwaGVydGV4dA==",
            encryptionMetadata: ChatEncryptionMetadata(
                protocolName: "mls",
                version: 1,
                epoch: 7,
                senderDeviceID: "device-2",
                contentType: "application"
            ),
            timestamp: Date(timeIntervalSince1970: 1_000)
        )

        await controller.maybeShowChatMessage(
            encrypted,
            chat: ChatSummary(roomID: "room-1", displayName: "Alice", roomType: .privateChat)
        )

        XCTAssertEqual(localNotifications.scheduled.first?.body, RedCodeL10n.string("push_encrypted_placeholder"))
        XCTAssertFalse(localNotifications.scheduled.first?.body.contains("secret") == true)
    }

    func testNotificationPayloadCreatesAndConsumesNavigationDestination() async throws {
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: MockPushAPIService(),
            identityStore: MockPushDeviceIdentityStore(),
            localNotifications: MockLocalNotificationScheduler()
        )

        controller.handleNotificationUserInfo([
            "type": "message",
            "room_id": "group-1",
            "message_id": "message-1",
            "room_type": "group",
            "chat_name": "Team",
        ])

        XCTAssertEqual(
            controller.navigationController.pendingDestination,
            .chat(roomID: "group-1", roomType: .group, chatName: "Team", messageID: "message-1")
        )
        XCTAssertEqual(
            controller.navigationController.consumePendingDestination(),
            .chat(roomID: "group-1", roomType: .group, chatName: "Team", messageID: "message-1")
        )
        XCTAssertNil(controller.navigationController.pendingDestination)

        controller.handleNotificationPayload(PushNotificationPayload(type: .friendRequest, requestID: "req-1"))
        XCTAssertEqual(controller.navigationController.pendingDestination, .friendRequests)
    }

    func testClearNotificationStateClearsDeliveredNotificationsAndToken() async throws {
        let localNotifications = MockLocalNotificationScheduler()
        let identityStore = MockPushDeviceIdentityStore(deviceID: "device-1")
        try identityStore.saveRegisteredToken("fcm-token", channel: "fcm")
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: MockPushAPIService(),
            identityStore: identityStore,
            localNotifications: localNotifications
        )
        controller.handleNotificationPayload(PushNotificationPayload(type: .friendRequest, requestID: "req-1"))

        await controller.clearNotificationState()

        XCTAssertNil(controller.navigationController.pendingDestination)
        XCTAssertEqual(localNotifications.clearDeliveredCount, 1)
        XCTAssertNil(try identityStore.loadIdentity()?.deviceToken)
        XCTAssertNil(controller.lastErrorMessage)
    }

    /// 015 FR-024：本人已读后只撤回该会话已读部分的系统通知（本地与 APNs 送达的都按 `room_id` / `message_id`）。
    func testRetractReadNotificationsRemovesOnlyReadPartOfRoom() async throws {
        let localNotifications = MockLocalNotificationScheduler()
        let base = Date(timeIntervalSince1970: 1_800_000_000)
        localNotifications.delivered = [
            DeliveredChatNotification(identifier: "read", roomID: "r1", messageID: "m1", deliveredAt: base.addingTimeInterval(60)),
            DeliveredChatNotification(identifier: "unread", roomID: "r1", messageID: "m3", deliveredAt: base.addingTimeInterval(60)),
            DeliveredChatNotification(identifier: "other-room", roomID: "r2", messageID: "m9", deliveredAt: base),
        ]
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: MockPushAPIService(),
            identityStore: MockPushDeviceIdentityStore(deviceID: "device-1"),
            localNotifications: localNotifications
        )

        await controller.retractReadNotifications(
            roomID: "r1", readUntil: base.addingTimeInterval(2), unreadCount: 1,
            messageTimes: ["m1": base.addingTimeInterval(1), "m3": base.addingTimeInterval(3)]
        )
        XCTAssertEqual(localNotifications.removedIdentifiers, ["read"])

        await controller.retractReadNotifications(roomID: "r1", readUntil: nil, unreadCount: 0, messageTimes: [:])
        XCTAssertEqual(localNotifications.removedIdentifiers, ["read", "unread"], "未读为 0：撤回该会话剩余通知，不动其它会话")
    }

    // MARK: - 011 T041 通知决策与诊断日志

    func testNotificationDecisionReasonsMatchDesktopNaming() {
        let incoming = chatMessage(id: "m1", senderID: "user-2", content: "hello")
        XCTAssertEqual(
            PushController.notificationDecision(message: incoming, isAppActive: true, notificationsEnabled: true, currentUserID: "user-1"),
            .skip(reason: "app-foreground")
        )
        XCTAssertEqual(
            PushController.notificationDecision(message: incoming, isAppActive: false, notificationsEnabled: false, currentUserID: "user-1"),
            .skip(reason: "notifications-disabled")
        )
        XCTAssertEqual(
            PushController.notificationDecision(
                message: chatMessage(id: "m2", senderID: "user-1", content: "mine"),
                isAppActive: false, notificationsEnabled: true, currentUserID: "user-1"
            ),
            .skip(reason: "own-message")
        )
        let malformed = ChatMessage(id: "m3", roomID: "  ", senderID: "user-2", senderName: "Alice", content: "x", timestamp: Date())
        XCTAssertEqual(
            PushController.notificationDecision(message: malformed, isAppActive: false, notificationsEnabled: true, currentUserID: "user-1"),
            .skip(reason: "malformed-event")
        )
        XCTAssertEqual(
            PushController.notificationDecision(message: incoming, isAppActive: false, notificationsEnabled: true, currentUserID: "user-1"),
            .show
        )
    }

    func testNotificationDecisionsAreLoggedWithoutMessageContent() async throws {
        let memory = MemoryLogSink()
        AppLog.install(memory)
        defer { AppLog.install(nil) }
        let preferences = InMemoryNotificationPreferencesStore(NotificationPreferences(enabled: true, summaries: true))
        let localNotifications = MockLocalNotificationScheduler()
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: MockPushAPIService(),
            identityStore: MockPushDeviceIdentityStore(),
            localNotifications: localNotifications,
            preferences: preferences
        )
        let chat = ChatSummary(roomID: "room-1", displayName: "Alice", roomType: .privateChat)
        await controller.maybeShowChatMessage(chatMessage(id: "fg", senderID: "user-2", content: "secret body"), chat: chat)
        controller.updateAppActiveState(false)
        await controller.maybeShowChatMessage(chatMessage(id: "bg", senderID: "user-2", content: "secret body"), chat: chat)
        preferences.value.enabled = false
        await controller.maybeShowChatMessage(chatMessage(id: "off", senderID: "user-2", content: "secret body"), chat: chat)

        let lines = memory.records.filter { $0.tag == "notify" }.map(\.message)
        XCTAssertEqual(lines, [
            "skip reason=app-foreground room=room-1 msg=fg type=text mode=all",
            "shown room=room-1 msg=bg type=text mode=all foreground=false preview=true",
            "skip reason=notifications-disabled room=room-1 msg=off type=text mode=all",
        ])
        XCTAssertFalse(memory.lines.joined().contains("secret"))
        XCTAssertFalse(memory.lines.joined().contains("Alice"))
        XCTAssertEqual(localNotifications.scheduled.map(\.identifier), ["bg"])
    }

    func testAPNsRegistrationLogsResultButNotToken() async throws {
        let memory = MemoryLogSink()
        AppLog.install(memory)
        defer { AppLog.install(nil) }
        let controller = PushController(
            authController: try await makeAuthController(authenticated: true),
            api: MockPushAPIService(),
            identityStore: MockPushDeviceIdentityStore(deviceID: "device-apns"),
            localNotifications: MockLocalNotificationScheduler()
        )
        try await controller.registerAPNsDeviceToken(Data([0x0a, 0xff, 0x10]))
        controller.recordRemoteRegistrationFailure("no valid aps-environment entitlement")
        let lines = memory.records.filter { $0.tag == "push" }.map(\.message)
        XCTAssertEqual(lines, [
            "apns token received bytes=3",
            "register ok channel=apns device=device-apns",
            "apns registration failed message=no valid aps-environment entitlement",
        ])
        XCTAssertFalse(memory.lines.joined().contains("0aff10"))
        XCTAssertFalse(memory.lines.joined().contains("access-token"))
    }

    private func makeAuthController(authenticated: Bool) async throws -> AuthController {
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        if authenticated {
            try await store.save(
                AuthSession(token: "access-token", user: AuthUser(id: "user-1", username: "bear"))
            )
        }
        let controller = AuthController(api: MockPushAuthAPIService(), sessionStore: store)
        await controller.restoreSession()
        return controller
    }

    private func chatMessage(id: String, senderID: String, content: String) -> ChatMessage {
        ChatMessage(
            id: id,
            roomID: "room-1",
            senderID: senderID,
            senderName: senderID == "user-1" ? "Me" : "Alice",
            content: content,
            timestamp: Date(timeIntervalSince1970: 1_000)
        )
    }
}

private enum PushAPICall: Equatable, Sendable {
    case register(token: String, deviceID: String, deviceToken: String, platform: String, channel: String)
    case unregister(token: String, deviceID: String)
}

private actor MockPushAPIService: PushAPIService {
    private var calls: [PushAPICall] = []
    private var failuresRemaining = 0
    private var failure: Error = NetworkFailure(kind: .offline, message: "offline")
    private var rejectsWithSuccessFalse = false
    private var delayNanoseconds: UInt64 = 0

    func failNextRegistrations(_ count: Int, with failure: Error = NetworkFailure(kind: .offline, message: "offline")) {
        failuresRemaining = count
        self.failure = failure
    }
    func rejectRegistrations(_ reject: Bool) { rejectsWithSuccessFalse = reject }
    func delayRegistrations(nanoseconds: UInt64) { delayNanoseconds = nanoseconds }

    func registerDevice(
        token: String,
        deviceID: String,
        deviceToken: String,
        platform: String,
        channel: String
    ) async throws -> RegisterPushDeviceResponse {
        calls.append(
            .register(
                token: token,
                deviceID: deviceID,
                deviceToken: deviceToken,
                platform: platform,
                channel: channel
            )
        )
        if delayNanoseconds > 0 { try await Task.sleep(nanoseconds: delayNanoseconds) }
        if failuresRemaining > 0 {
            failuresRemaining -= 1
            throw failure
        }
        if rejectsWithSuccessFalse { return RegisterPushDeviceResponse(success: false, message: "rejected", deviceID: deviceID) }
        return RegisterPushDeviceResponse(success: true, message: "ok", deviceID: deviceID)
    }

    func unregisterDevice(token: String, deviceID: String) async throws -> UnregisterPushDeviceResponse {
        calls.append(.unregister(token: token, deviceID: deviceID))
        return UnregisterPushDeviceResponse(success: true, message: "deleted")
    }

    func recordedCalls() -> [PushAPICall] {
        calls
    }
}

@MainActor
private final class MockPushDeviceIdentityStore: PushDeviceIdentityStore {
    private var deviceID: String?
    private var deviceToken: String?
    private var channel: String?
    private var updatedAt: Date?

    init(deviceID: String = "device-1") {
        self.deviceID = deviceID
    }

    func getOrCreateDeviceID() throws -> String {
        if let deviceID {
            return deviceID
        }
        let next = "generated-device"
        deviceID = next
        return next
    }

    func loadIdentity() throws -> StoredPushDeviceIdentity? {
        guard let deviceID else {
            return nil
        }
        return StoredPushDeviceIdentity(
            deviceID: deviceID,
            deviceToken: deviceToken,
            channel: channel,
            updatedAt: updatedAt
        )
    }

    func saveRegisteredToken(_ token: String, channel: String) throws {
        _ = try getOrCreateDeviceID()
        self.deviceToken = token.trimmingCharacters(in: .whitespacesAndNewlines)
        self.channel = channel.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        self.updatedAt = Date(timeIntervalSince1970: 1_000)
    }

    func clearRegisteredToken() throws {
        deviceToken = nil
        channel = nil
        updatedAt = nil
    }

    func clearAll() throws {
        deviceID = nil
        try clearRegisteredToken()
    }
}

private struct ScheduledNotification: Equatable, Sendable {
    let identifier: String
    let title: String
    let body: String
    let payload: PushNotificationPayload
}

@MainActor
private final class MockLocalNotificationScheduler: LocalNotificationScheduling {
    var authorizationRequests = 0
    var scheduled: [ScheduledNotification] = []
    var clearDeliveredCount = 0

    private let permissionResult: Bool

    init(permissionResult: Bool = true) {
        self.permissionResult = permissionResult
    }

    func requestAuthorization() async throws -> Bool {
        authorizationRequests += 1
        return permissionResult
    }

    func scheduleChatNotification(
        identifier: String,
        title: String,
        body: String,
        payload: PushNotificationPayload
    ) async throws {
        scheduled.append(
            ScheduledNotification(identifier: identifier, title: title, body: body, payload: payload)
        )
    }

    func clearDeliveredNotifications() async {
        clearDeliveredCount += 1
    }

    var delivered: [DeliveredChatNotification] = []
    var removedIdentifiers: [String] = []

    func removeDeliveredChatNotifications(select: @escaping @MainActor ([DeliveredChatNotification]) -> [String]) async {
        let ids = select(delivered)
        removedIdentifiers += ids
        delivered.removeAll { ids.contains($0.identifier) }
    }
}

private actor MockPushAuthAPIService: AuthAPIService {
    func register(username: String, password: String, nickname: String?) async throws -> AuthUser {
        AuthUser(id: "user-1", username: username, nickname: nickname)
    }

    func login(username: String, password: String) async throws -> AuthSession {
        AuthSession(token: "access-token", user: AuthUser(id: "user-1", username: username))
    }

    func currentUser(token: String) async throws -> AuthUser {
        AuthUser(id: "user-1", username: "bear")
    }

    func refresh(refreshToken: String) async throws -> AuthSession {
        AuthSession(token: "access-token", refreshToken: refreshToken, user: AuthUser(id: "user-1", username: "bear"))
    }

    func updateProfile(
        token: String,
        nickname: String?,
        avatarURL: String?,
        avatarObjectKey: String?
    ) async throws -> AuthUser {
        AuthUser(id: "user-1", username: "bear", nickname: nickname)
    }

    func changePassword(token: String, oldPassword: String, newPassword: String) async throws {}

    func resetPasswordWithSMS(
        token: String,
        phone: String,
        code: String,
        newPassword: String
    ) async throws -> ResetPasswordWithSMSResponse {
        ResetPasswordWithSMSResponse(success: true, message: "密码已重置，请使用新密码登录")
    }
}

private final class InMemoryNotificationPreferencesStore: MinePreferencesStore, @unchecked Sendable {
    var value: NotificationPreferences
    init(_ value: NotificationPreferences) { self.value = value }
    func loadNotifications() -> NotificationPreferences { value }
    func saveNotifications(_ value: NotificationPreferences) { self.value = value }
    func loadPrivacy() -> PrivacyPreferences { PrivacyPreferences() }
    func savePrivacy(_ value: PrivacyPreferences) {}
}
