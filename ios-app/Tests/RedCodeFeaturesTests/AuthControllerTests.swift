import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

@MainActor
final class AuthControllerTests: XCTestCase {
    func testRestoreSessionLoadsPersistedSession() async throws {
        let user = AuthUser(id: "u1", username: "bear")
        let session = AuthSession(token: "access-token", refreshToken: "refresh-token", user: user)
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await store.save(session)
        let controller = AuthController(api: MockAuthAPIService(), sessionStore: store)

        await controller.restoreSession()

        XCTAssertEqual(controller.session, session)
        XCTAssertEqual(controller.state, .authenticated(userID: "u1"))
        XCTAssertFalse(controller.isLoading)
        XCTAssertNil(controller.errorMessage)
    }

    func testAdoptSessionPersistsAndAuthenticatesWithoutCallingAPI() async throws {
        let api = MockAuthAPIService()
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        let controller = AuthController(api: api, sessionStore: store)
        let session = AuthSession(token: "qr-access", refreshToken: "qr-refresh", user: AuthUser(id: "u9", username: "qr"))

        try await controller.adopt(session: session)

        let calls = await api.calls
        let stored = try await store.read()
        XCTAssertTrue(calls.isEmpty)
        XCTAssertEqual(stored, session)
        XCTAssertEqual(controller.session, session)
        XCTAssertEqual(controller.state, .authenticated(userID: "u9"))
        XCTAssertFalse(controller.isLoading)
        XCTAssertNil(controller.errorMessage)
    }

    func testAdoptInvalidSessionThrowsAndKeepsStoreEmpty() async throws {
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        let controller = AuthController(api: MockAuthAPIService(), sessionStore: store)
        let invalid = AuthSession(token: "", refreshToken: "", user: AuthUser(id: "u9", username: "qr"))

        do {
            try await controller.adopt(session: invalid)
            XCTFail("Expected invalid session failure")
        } catch {}

        let stored = try await store.read()
        XCTAssertNil(stored)
        XCTAssertNil(controller.session)
        XCTAssertEqual(controller.state, .unauthenticated)
    }

    func testRegisterAndLoginPersistsLoggedInSession() async throws {
        let api = MockAuthAPIService()
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        let controller = AuthController(api: api, sessionStore: store)

        let session = try await controller.registerAndLogin(
            username: " Bear ",
            password: "secret123",
            nickname: "Bear"
        )

        let calls = await api.calls
        let restored = try await store.read()

        XCTAssertEqual(calls, [
            .register(username: " Bear ", password: "secret123", nickname: "Bear"),
            .login(username: " Bear ", password: "secret123"),
        ])
        XCTAssertEqual(session.token, "access-token")
        XCTAssertEqual(restored, session)
        XCTAssertEqual(controller.state, .authenticated(userID: "u1"))
        XCTAssertFalse(controller.isLoading)
    }

    func testLoginFailureDoesNotPersistSessionAndSetsError() async throws {
        let api = MockAuthAPIService(loginError: RedCodeError.authentication("账号或密码错误"))
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        let controller = AuthController(api: api, sessionStore: store)

        do {
            _ = try await controller.login(username: "bear", password: "wrong-password")
            XCTFail("Expected login failure")
        } catch let error as RedCodeError {
            XCTAssertEqual(error, .authentication("账号或密码错误"))
        }

        let restored = try await store.read()
        XCTAssertNil(restored)
        XCTAssertNil(controller.session)
        XCTAssertEqual(controller.state, .unauthenticated)
        XCTAssertNotNil(controller.errorMessage)
        XCTAssertFalse(controller.isLoading)
    }

    func testRefreshCurrentUserUpdatesStoredUser() async throws {
        let api = MockAuthAPIService(
            currentUser: AuthUser(id: "u1", username: "bear", nickname: "New Bear")
        )
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await store.save(
            AuthSession(
                token: "access-token",
                refreshToken: "refresh-token",
                user: AuthUser(id: "u1", username: "bear", nickname: "Old Bear")
            )
        )
        let controller = AuthController(api: api, sessionStore: store)
        await controller.restoreSession()

        let refreshedUser = try await controller.refreshCurrentUser()
        let restored = try await store.read()

        XCTAssertEqual(refreshedUser?.nickname, "New Bear")
        XCTAssertEqual(controller.session?.user.nickname, "New Bear")
        XCTAssertEqual(restored?.user.nickname, "New Bear")
    }

    /// 回到前台的资料刷新：同一账号 maxAge 内只请求一次，过期后再请求。
    func testRefreshCurrentUserIfStaleThrottlesPerAccount() async throws {
        let api = MockAuthAPIService(currentUser: AuthUser(id: "u1", username: "bear", nickname: "New Bear"))
        let clock = TestClock()
        let controller = try await restoredController(api: api, now: { clock.now })

        await controller.refreshCurrentUserIfStale(maxAge: 300)
        await controller.refreshCurrentUserIfStale(maxAge: 300)
        var count = await api.currentUserCallCount
        XCTAssertEqual(count, 1)
        XCTAssertEqual(controller.session?.user.nickname, "New Bear")

        clock.now = clock.now.addingTimeInterval(301)
        await controller.refreshCurrentUserIfStale(maxAge: 300)
        count = await api.currentUserCallCount
        XCTAssertEqual(count, 2)
    }

    /// 并发调用（登录后与回到前台同时触发）合并为一次请求。
    func testRefreshCurrentUserIfStaleMergesConcurrentCalls() async throws {
        let api = MockAuthAPIService(currentUser: AuthUser(id: "u1", username: "bear", nickname: "New Bear"))
        await api.configureCurrentUser(delayNanoseconds: 50_000_000)
        let controller = try await restoredController(api: api)

        // maxAge 0：排除节流，第二次只可能因合并而不发请求。
        async let first: Void = controller.refreshCurrentUserIfStale(maxAge: 0)
        async let second: Void = controller.refreshCurrentUserIfStale(maxAge: 0)
        _ = await (first, second)
        let count = await api.currentUserCallCount
        XCTAssertEqual(count, 1)
        XCTAssertEqual(controller.session?.user.nickname, "New Bear")
    }

    /// 失败静默保留缓存、不登出，也不计入节流（下次立即重试）。
    func testRefreshCurrentUserIfStaleFailureKeepsSessionAndRetries() async throws {
        let api = MockAuthAPIService(currentUser: AuthUser(id: "u1", username: "bear", nickname: "New Bear"))
        await api.configureCurrentUser(error: URLError(.notConnectedToInternet))
        let controller = try await restoredController(api: api)

        await controller.refreshCurrentUserIfStale()
        XCTAssertEqual(controller.session?.user.nickname, "Old Bear")
        XCTAssertEqual(controller.state.isAuthenticated, true)

        await api.configureCurrentUser()
        await controller.refreshCurrentUserIfStale()
        let count = await api.currentUserCallCount
        XCTAssertEqual(count, 2)
        XCTAssertEqual(controller.session?.user.nickname, "New Bear")
    }

    /// 换号后不受上一账号的节流影响。
    func testRefreshCurrentUserIfStaleNotThrottledAcrossAccounts() async throws {
        let api = MockAuthAPIService(
            currentUser: AuthUser(id: "u1", username: "bear", nickname: "New Bear"),
            session: AuthSession(token: "token-2", refreshToken: "refresh-2", user: AuthUser(id: "u2", username: "fox", nickname: "Fox"))
        )
        let controller = try await restoredController(api: api)
        await controller.refreshCurrentUserIfStale()
        _ = try await controller.login(username: "fox", password: "secret")
        await controller.refreshCurrentUserIfStale()
        let count = await api.currentUserCallCount
        XCTAssertEqual(count, 2)
        // 服务端返回的是另一账号的资料：不写进 u2 的会话。
        XCTAssertEqual(controller.session?.user.id, "u2")
        XCTAssertEqual(controller.session?.user.nickname, "Fox")
    }

    /// u1 的刷新在途时换成 u2：u2 另发请求，不等待 u1 的在途任务。
    func testRefreshCurrentUserIfStaleDoesNotMergeAcrossAccounts() async throws {
        let api = MockAuthAPIService(
            currentUser: AuthUser(id: "u1", username: "bear", nickname: "New Bear"),
            session: AuthSession(token: "token-2", refreshToken: "refresh-2", user: AuthUser(id: "u2", username: "fox", nickname: "Fox"))
        )
        await api.configureCurrentUser(delayNanoseconds: 300_000_000)
        let controller = try await restoredController(api: api)

        let first = Task { await controller.refreshCurrentUserIfStale(maxAge: 0) }
        for _ in 0..<100 where await api.currentUserCallCount == 0 {
            try await Task.sleep(nanoseconds: 2_000_000)
        }
        _ = try await controller.login(username: "fox", password: "secret")
        await api.configureCurrentUser()
        await controller.refreshCurrentUserIfStale(maxAge: 0)
        // u1 的请求仍在途（300ms）时，u2 已经单独发出并完成了自己的请求。
        let count = await api.currentUserCallCount
        XCTAssertEqual(count, 2)
        await first.value
        XCTAssertEqual(controller.session?.user.id, "u2")
        XCTAssertEqual(controller.session?.user.nickname, "Fox")
    }

    private func restoredController(
        api: MockAuthAPIService,
        now: @escaping () -> Date = Date.init
    ) async throws -> AuthController {
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await store.save(
            AuthSession(token: "access-token", refreshToken: "refresh-token",
                        user: AuthUser(id: "u1", username: "bear", nickname: "Old Bear"))
        )
        let controller = AuthController(api: api, sessionStore: store, now: now)
        await controller.restoreSession()
        return controller
    }

    func testLogoutClearsSessionStoreAndState() async throws {
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await store.save(
            AuthSession(token: "access-token", user: AuthUser(id: "u1", username: "bear"))
        )
        let controller = AuthController(api: MockAuthAPIService(), sessionStore: store)
        await controller.restoreSession()

        try await controller.logout()

        let restored = try await store.read()
        XCTAssertNil(restored)
        XCTAssertNil(controller.session)
        XCTAssertEqual(controller.state, .unauthenticated)
    }

    func testChangePasswordRequiresSession() async throws {
        let controller = AuthController(
            api: MockAuthAPIService(),
            sessionStore: KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        )

        do {
            try await controller.changePassword(oldPassword: "old", newPassword: "new")
            XCTFail("Expected unauthenticated change-password failure")
        } catch let error as RedCodeError {
            XCTAssertEqual(error, .authentication(RedCodeL10n.string("contacts_login_required")))
        }
    }

    func testChangePasswordDelegatesWhenSessionExists() async throws {
        let api = MockAuthAPIService()
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await store.save(
            AuthSession(token: "access-token", user: AuthUser(id: "u1", username: "bear"))
        )
        let controller = AuthController(api: api, sessionStore: store)
        await controller.restoreSession()

        try await controller.changePassword(oldPassword: "old-password", newPassword: "new-password")

        let calls = await api.calls
        XCTAssertEqual(calls, [
            .changePassword(
                token: "access-token",
                oldPassword: "old-password",
                newPassword: "new-password"
            ),
        ])
    }

    func testResetPasswordWithSMSDelegatesWhenSessionExists() async throws {
        let api = MockAuthAPIService()
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await store.save(
            AuthSession(token: "access-token", user: AuthUser(id: "u1", username: "bear"))
        )
        let controller = AuthController(api: api, sessionStore: store)
        await controller.restoreSession()

        let message = try await controller.resetPasswordWithSMS(
            phone: "bear",
            code: "123456",
            newPassword: "new-password"
        )

        let calls = await api.calls
        XCTAssertEqual(message, RedCodeL10n.string("settings_password_reset_done"))
        XCTAssertEqual(calls, [
            .resetPassword(
                token: "access-token",
                phone: "bear",
                code: "123456",
                newPassword: "new-password"
            ),
        ])
    }

    func testUpdateProfileDelegatesAndPersistsUpdatedUser() async throws {
        let api = MockAuthAPIService(
            currentUser: AuthUser(id: "u1", username: "bear", nickname: "New Bear")
        )
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await store.save(
            AuthSession(token: "access-token", user: AuthUser(id: "u1", username: "bear", nickname: "Old Bear"))
        )
        let controller = AuthController(api: api, sessionStore: store)
        await controller.restoreSession()

        let updated = try await controller.updateProfile(nickname: "New Bear")
        let restored = try await store.read()

        let calls = await api.calls
        XCTAssertEqual(calls, [
            .updateProfile(
                token: "access-token",
                nickname: "New Bear",
                avatarURL: nil,
                avatarObjectKey: nil
            ),
        ])
        XCTAssertEqual(updated.nickname, "New Bear")
        XCTAssertEqual(restored?.user.nickname, "New Bear")
        XCTAssertEqual(controller.session?.user.nickname, "New Bear")
    }

    // MARK: - 016 FR-040 实时连接鉴权失败后的令牌刷新

    func testRefreshAccessTokenPersistsNewTokensAndKeepsUser() async throws {
        let user = AuthUser(id: "u1", username: "bear", nickname: "Bear")
        let api = MockAuthAPIService(
            refreshResponse: AuthSession(token: "new-access", refreshToken: "new-refresh", user: AuthUser(id: "u1", username: "bear"))
        )
        let (controller, store) = try await restoredController(api: api, user: user)

        let result = await controller.refreshAccessToken()

        XCTAssertEqual(result, .refreshed("new-access"))
        XCTAssertEqual(controller.session?.token, "new-access")
        XCTAssertEqual(controller.session?.refreshToken, "new-refresh")
        XCTAssertEqual(controller.session?.user, user)
        let restored = try await store.read()
        XCTAssertEqual(restored?.token, "new-access")
        let refreshTokens = await api.refreshTokens
        XCTAssertEqual(refreshTokens, ["refresh-token"])
    }

    func testRefreshAccessTokenKeepsOldRefreshTokenWhenServerOmitsIt() async throws {
        let api = MockAuthAPIService(
            refreshResponse: AuthSession(token: "new-access", refreshToken: nil, user: AuthUser(id: "u1", username: "bear"))
        )
        let (controller, _) = try await restoredController(api: api)

        let result = await controller.refreshAccessToken()

        XCTAssertEqual(result, .refreshed("new-access"))
        XCTAssertEqual(controller.session?.refreshToken, "refresh-token")
    }

    func testRefreshAccessTokenRejectedOnUnauthorizedAndKeepsSessionForCallerToLogout() async throws {
        let api = MockAuthAPIService(
            refreshError: NetworkFailure(kind: .unauthorized, message: "刷新令牌已过期", statusCode: 401, serverCode: 40002)
        )
        let (controller, _) = try await restoredController(api: api)

        let result = await controller.refreshAccessToken()

        XCTAssertEqual(result, .rejected)
        XCTAssertEqual(controller.session?.token, "access-token")
    }

    func testRefreshAccessTokenTransientFailureReturnsFailed() async throws {
        let api = MockAuthAPIService(refreshError: NetworkFailure(kind: .offline, message: "offline"))
        let (controller, _) = try await restoredController(api: api)

        let result = await controller.refreshAccessToken()

        XCTAssertEqual(result, .failed)
        XCTAssertEqual(controller.session?.token, "access-token")
    }

    func testRefreshAccessTokenWithoutRefreshTokenOrSessionIsRejected() async throws {
        let api = MockAuthAPIService()
        let (controller, _) = try await restoredController(api: api, refreshToken: nil)
        let noRefreshToken = await controller.refreshAccessToken()
        XCTAssertEqual(noRefreshToken, .rejected)

        let signedOut = AuthController(api: api, sessionStore: KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore()))
        let noSession = await signedOut.refreshAccessToken()
        XCTAssertEqual(noSession, .rejected)
        let refreshTokens = await api.refreshTokens
        XCTAssertTrue(refreshTokens.isEmpty)
    }

    func testConcurrentRefreshAccessTokenCallsShareOneRequest() async throws {
        let api = MockAuthAPIService(
            refreshResponse: AuthSession(token: "new-access", refreshToken: "new-refresh", user: AuthUser(id: "u1", username: "bear")),
            refreshDelayNanoseconds: 100_000_000
        )
        let (controller, _) = try await restoredController(api: api)

        async let first = controller.refreshAccessToken()
        async let second = controller.refreshAccessToken()
        let results = await [first, second]

        XCTAssertEqual(results, [.refreshed("new-access"), .refreshed("new-access")])
        let refreshTokens = await api.refreshTokens
        XCTAssertEqual(refreshTokens.count, 1)
    }

    private func restoredController(
        api: MockAuthAPIService,
        user: AuthUser = AuthUser(id: "u1", username: "bear", nickname: "Bear"),
        refreshToken: String? = "refresh-token"
    ) async throws -> (AuthController, KeyValueAuthSessionStore) {
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await store.save(AuthSession(token: "access-token", refreshToken: refreshToken, user: user))
        let controller = AuthController(api: api, sessionStore: store)
        await controller.restoreSession()
        return (controller, store)
    }
}

private final class TestClock: @unchecked Sendable {
    var now = Date(timeIntervalSince1970: 1_800_000_000)
}

private enum AuthCall: Equatable, Sendable {
    case register(username: String, password: String, nickname: String?)
    case login(username: String, password: String)
    case currentUser(token: String)
    case updateProfile(token: String, nickname: String?, avatarURL: String?, avatarObjectKey: String?)
    case changePassword(token: String, oldPassword: String, newPassword: String)
    case resetPassword(token: String, phone: String, code: String, newPassword: String)
}

private actor MockAuthAPIService: AuthAPIService {
    private(set) var calls: [AuthCall] = []

    private let loginError: Error?
    private let currentUserResponse: AuthUser
    private let sessionResponse: AuthSession
    private let refreshResponse: AuthSession?
    private let refreshError: Error?
    private let refreshDelayNanoseconds: UInt64
    private(set) var refreshTokens: [String] = []
    private var currentUserDelayNanoseconds: UInt64 = 0
    private var currentUserError: Error?

    func configureCurrentUser(delayNanoseconds: UInt64 = 0, error: Error? = nil) {
        currentUserDelayNanoseconds = delayNanoseconds
        currentUserError = error
    }

    var currentUserCallCount: Int {
        calls.filter { if case .currentUser = $0 { return true } else { return false } }.count
    }

    init(
        loginError: Error? = nil,
        currentUser: AuthUser = AuthUser(id: "u1", username: "bear", nickname: "Bear"),
        session: AuthSession = AuthSession(
            token: "access-token",
            refreshToken: "refresh-token",
            user: AuthUser(id: "u1", username: "bear", nickname: "Bear")
        ),
        refreshResponse: AuthSession? = nil,
        refreshError: Error? = nil,
        refreshDelayNanoseconds: UInt64 = 0
    ) {
        self.loginError = loginError
        self.currentUserResponse = currentUser
        self.sessionResponse = session
        self.refreshResponse = refreshResponse
        self.refreshError = refreshError
        self.refreshDelayNanoseconds = refreshDelayNanoseconds
    }

    func register(username: String, password: String, nickname: String?) async throws -> AuthUser {
        calls.append(.register(username: username, password: password, nickname: nickname))
        return currentUserResponse
    }

    func login(username: String, password: String) async throws -> AuthSession {
        calls.append(.login(username: username, password: password))
        if let loginError {
            throw loginError
        }
        return sessionResponse
    }

    func currentUser(token: String) async throws -> AuthUser {
        calls.append(.currentUser(token: token))
        if currentUserDelayNanoseconds > 0 {
            try await Task.sleep(nanoseconds: currentUserDelayNanoseconds)
        }
        if let currentUserError {
            throw currentUserError
        }
        return currentUserResponse
    }

    func refresh(refreshToken: String) async throws -> AuthSession {
        refreshTokens.append(refreshToken)
        if refreshDelayNanoseconds > 0 {
            try await Task.sleep(nanoseconds: refreshDelayNanoseconds)
        }
        if let refreshError {
            throw refreshError
        }
        return refreshResponse ?? sessionResponse
    }

    func updateProfile(
        token: String,
        nickname: String?,
        avatarURL: String?,
        avatarObjectKey: String?
    ) async throws -> AuthUser {
        calls.append(
            .updateProfile(
                token: token,
                nickname: nickname,
                avatarURL: avatarURL,
                avatarObjectKey: avatarObjectKey
            )
        )
        return currentUserResponse
    }

    func changePassword(
        token: String,
        oldPassword: String,
        newPassword: String
    ) async throws {
        calls.append(
            .changePassword(
                token: token,
                oldPassword: oldPassword,
                newPassword: newPassword
            )
        )
    }

    func resetPasswordWithSMS(
        token: String,
        phone: String,
        code: String,
        newPassword: String
    ) async throws -> ResetPasswordWithSMSResponse {
        calls.append(.resetPassword(token: token, phone: phone, code: code, newPassword: newPassword))
        return ResetPasswordWithSMSResponse(success: true, message: "密码已重置，请使用新密码登录")
    }
}
