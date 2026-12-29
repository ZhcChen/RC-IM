import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 018 T091：REST 401 → 刷新（单飞）→ 重试一次；刷新被拒才被动退出并记录原因。
@MainActor
final class AuthSessionRecoveryTests: XCTestCase {
    override func tearDown() {
        RedCodeL10n.override = nil
        super.tearDown()
    }

    // MARK: - REST 刷新重试与并发单飞

    func testConcurrentRestRejectionsShareOneRefreshAndAllRetrySucceed() async throws {
        let auth = RecoveryAuthAPI(refresh: .success(token: "new-access"), delayNanoseconds: 80_000_000)
        let (controller, _) = try await signedInController(api: auth)
        let recovery = AccessTokenRecovery()
        controller.attach(to: recovery)
        let transport = AcceptingTransport(validToken: "new-access")
        let client = APIClient(
            environment: RedCodeEnvironment.simulatorDevelopment().withAccessTokenRecovery(recovery),
            transport: transport,
            requestLog: nil
        )

        let results = try await withThrowingTaskGroup(of: String.self) { group in
            for index in 0..<5 {
                group.addTask {
                    let me: Me = try await client.get(APIEndpoint(path: "/users/me/\(index)"), bearerToken: "access-token")
                    return me.id
                }
            }
            var ids: [String] = []
            for try await id in group { ids.append(id) }
            return ids
        }

        XCTAssertEqual(results.count, 5)
        let refreshCount = await auth.refreshCount
        XCTAssertEqual(refreshCount, 1, "并发 401 只刷新一次")
        XCTAssertEqual(controller.session?.token, "new-access")
        XCTAssertTrue(controller.state.isAuthenticated)
        XCTAssertNil(controller.sessionEndReason)
        let authorizations = await transport.authorizations
        XCTAssertEqual(authorizations.filter { $0 == "Bearer access-token" }.count, 5)
        XCTAssertEqual(authorizations.filter { $0 == "Bearer new-access" }.count, 5)
    }

    func testLateRejectionOfOldTokenReusesCurrentTokenWithoutRefreshing() async throws {
        let auth = RecoveryAuthAPI(refresh: .success(token: "new-access"))
        let (controller, _) = try await signedInController(api: auth)

        let first = await controller.recoverAccessToken(after: AccessTokenRejection(rejectedToken: "access-token"))
        let late = await controller.recoverAccessToken(after: AccessTokenRejection(rejectedToken: "access-token"))

        XCTAssertEqual(first, .refreshed("new-access"))
        XCTAssertEqual(late, .refreshed("new-access"))
        let refreshCount = await auth.refreshCount
        XCTAssertEqual(refreshCount, 1)
    }

    // MARK: - 刷新被拒的各原因

    func testRefreshRejectionReasonsEndSession() async throws {
        let cases: [(RecoveryAuthAPI.Refresh, AccessTokenRejection?, SessionEndReason)] = [
            (.failure(NetworkFailure.http(statusCode: 401, message: "刷新令牌已过期，请重新登录", serverCode: 40002)), nil, .sessionRevoked),
            (.failure(NetworkFailure.http(statusCode: 403, message: "账户已被封禁，无法登录", serverCode: 40301)), nil, .banned),
            (.failure(NetworkFailure.http(statusCode: 404, message: "用户不存在或已被删除", serverCode: 40401)), nil, .accountDeleted),
            (.failure(NetworkFailure.http(statusCode: 404, message: "账号不存在或已被删除", serverCode: 40410)), nil, .accountDeleted),
            // 已删除账号的旧令牌：原请求 401 带“用户不存在或已被删除”，刷新令牌也已撤销（401）。
            (
                .failure(NetworkFailure.http(statusCode: 401, message: "El token de actualización ha caducado", serverCode: 40002)),
                AccessTokenRejection(rejectedToken: "access-token", serverCode: 40001, message: "El usuario no existe o ha sido eliminado"),
                .accountDeleted
            ),
            // 刷新说封禁时以刷新结果为准。
            (
                .failure(NetworkFailure.http(statusCode: 403, message: "La cuenta ha sido bloqueada y no se puede iniciar sesión", serverCode: 40301)),
                AccessTokenRejection(rejectedToken: "access-token", serverCode: 40001, message: "用户不存在或已被删除"),
                .banned
            ),
        ]
        for (refresh, rejection, expected) in cases {
            let auth = RecoveryAuthAPI(refresh: refresh)
            let (controller, store) = try await signedInController(api: auth)

            let result = await controller.recoverAccessToken(after: rejection ?? AccessTokenRejection(rejectedToken: "access-token"))

            XCTAssertEqual(result, .rejected, "\(expected)")
            XCTAssertEqual(controller.sessionEndReason, expected)
            XCTAssertEqual(controller.state, .unauthenticated)
            XCTAssertNil(controller.session)
            let stored = try await store.read()
            XCTAssertNil(stored)
        }
    }

    func testMissingRefreshTokenEndsSessionAsExpired() async throws {
        let auth = RecoveryAuthAPI(refresh: .success(token: "unused"))
        let (controller, _) = try await signedInController(api: auth, refreshToken: nil)

        let result = await controller.recoverAccessToken(after: nil)

        XCTAssertEqual(result, .rejected)
        XCTAssertEqual(controller.sessionEndReason, .sessionExpired)
        let refreshCount = await auth.refreshCount
        XCTAssertEqual(refreshCount, 0)
    }

    func testTransientRefreshFailureKeepsSession() async throws {
        for failure in [
            NetworkFailure(kind: .offline, message: "offline"),
            NetworkFailure.http(statusCode: 503, message: "busy"),
            NetworkFailure.http(statusCode: 429, message: "too many", serverCode: 42901),
        ] {
            let auth = RecoveryAuthAPI(refresh: .failure(failure))
            let (controller, _) = try await signedInController(api: auth)

            let result = await controller.recoverAccessToken(after: AccessTokenRejection(rejectedToken: "access-token"))

            XCTAssertEqual(result, .failed)
            XCTAssertTrue(controller.state.isAuthenticated)
            XCTAssertNil(controller.sessionEndReason)
        }
    }

    func testRealtimeRefresh404NowEndsSessionInsteadOfRetryingForever() async throws {
        // 审计 M3：刷新返回 404（账号被后台删除）此前被当暂时失败，WS 无限重连。
        let auth = RecoveryAuthAPI(refresh: .failure(NetworkFailure.http(statusCode: 404, message: "用户不存在或已被删除", serverCode: 40401)))
        let (controller, _) = try await signedInController(api: auth)

        let result = await controller.recoverAccessToken(after: nil)

        XCTAssertEqual(result, .rejected)
        XCTAssertEqual(controller.sessionEndReason, .accountDeleted)
    }

    func testConcurrentRejectedRecoveriesEndSessionOnce() async throws {
        let auth = RecoveryAuthAPI(
            refresh: .failure(NetworkFailure.http(statusCode: 403, message: "账户已被封禁，无法登录", serverCode: 40301)),
            delayNanoseconds: 50_000_000
        )
        let store = CountingSessionStore()
        try await store.save(AuthSession(token: "access-token", refreshToken: "refresh-token", user: AuthUser(id: "u1", username: "bear")))
        let controller = AuthController(api: auth, sessionStore: store)
        await controller.restoreSession()

        async let first = controller.recoverAccessToken(after: AccessTokenRejection(rejectedToken: "access-token"))
        async let second = controller.recoverAccessToken(after: AccessTokenRejection(rejectedToken: "access-token"))
        async let third = controller.recoverAccessToken(after: nil)
        let results = await [first, second, third]

        XCTAssertEqual(results, [.rejected, .rejected, .rejected])
        let refreshCount = await auth.refreshCount
        let clearCount = await store.clearCount
        XCTAssertEqual(refreshCount, 1)
        XCTAssertEqual(clearCount, 1)
        XCTAssertEqual(controller.sessionEndReason, .banned)
    }

    func testRestRejectedRefreshThrowsOriginal401AndSignsOut() async throws {
        let auth = RecoveryAuthAPI(refresh: .failure(NetworkFailure.http(statusCode: 401, message: "x", serverCode: 40002)))
        let (controller, _) = try await signedInController(api: auth)
        let recovery = AccessTokenRecovery()
        controller.attach(to: recovery)
        let transport = AcceptingTransport(validToken: "never")
        let client = APIClient(
            environment: RedCodeEnvironment.simulatorDevelopment().withAccessTokenRecovery(recovery),
            transport: transport,
            requestLog: nil
        )

        do {
            let _: Me = try await client.get(APIEndpoint(path: "/users/me"), bearerToken: "access-token")
            XCTFail("expected 401")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.statusCode, 401)
        }
        let requestCount = await transport.authorizations.count
        XCTAssertEqual(requestCount, 1, "刷新被拒不重试")
        XCTAssertEqual(controller.sessionEndReason, .sessionRevoked)
        XCTAssertEqual(controller.state, .unauthenticated)
    }

    // MARK: - 原因的清除

    func testManualLogoutAndNextLoginClearReason() async throws {
        let auth = RecoveryAuthAPI(refresh: .failure(NetworkFailure.http(statusCode: 401, message: "x", serverCode: 40002)))
        let (controller, _) = try await signedInController(api: auth)
        _ = await controller.recoverAccessToken(after: nil)
        XCTAssertEqual(controller.sessionEndReason, .sessionRevoked)

        try await controller.login(username: "bear", password: "secret")
        XCTAssertNil(controller.sessionEndReason)

        _ = await controller.recoverAccessToken(after: nil)
        XCTAssertNotNil(controller.sessionEndReason)
        controller.dismissSessionEndReason()
        XCTAssertNil(controller.sessionEndReason)

        try await controller.login(username: "bear", password: "secret")
        _ = await controller.recoverAccessToken(after: nil)
        try await controller.logout()
        XCTAssertNil(controller.sessionEndReason)
    }

    // MARK: - 文案

    func testReasonTextsAreLocalizedInAllLanguages() {
        for language in AppLanguage.selectable {
            for reason in SessionEndReason.allCases {
                let title = RedCodeL10n.string(titleKey(reason), language: language)
                XCTAssertFalse(title.hasPrefix("auth_"), "\(language) \(reason) title")
            }
            for key in ["auth_account_banned_login_body", "auth_notice_format", "auth_session_expired_body",
                        "auth_session_revoked_body", "auth_account_banned_session_body", "auth_account_deleted_session_body"] {
                XCTAssertNotEqual(RedCodeL10n.string(key, language: language), key, "\(language) \(key)")
            }
        }
        RedCodeL10n.override = .simplifiedChinese
        XCTAssertEqual(SessionEndReason.banned.message, "账号已被封禁：已退出登录。如有疑问请联系管理员。")
    }

    /// 018 T104：429 限流不再回显服务端原文（西语 / 中文），统一本地化提示。
    func testRateLimitedShowsLocalizedMessage() {
        RedCodeL10n.override = .english
        let limited = NetworkFailure.http(statusCode: 429, message: "Demasiadas solicitudes", serverCode: 42901)
        XCTAssertEqual(RedCodeUserText.message(for: limited), "Too many requests. Please try again later.")
        RedCodeL10n.override = .simplifiedChinese
        XCTAssertEqual(RedCodeUserText.message(for: limited), "操作过于频繁，请稍后再试。")
    }

    func testBannedLoginShowsSpecificMessageInsteadOfGenericForbidden() {
        RedCodeL10n.override = .english
        let zh = NetworkFailure.http(statusCode: 403, message: "账户已被封禁，无法登录", serverCode: 40301)
        let es = NetworkFailure.http(statusCode: 403, message: "La cuenta ha sido bloqueada y no se puede iniciar sesión", serverCode: 40301)
        let other = NetworkFailure.http(statusCode: 403, message: "无权操作", serverCode: 40301)

        XCTAssertEqual(RedCodeUserText.message(for: zh), "Account banned. You can't sign in. Contact the administrator if you have questions.")
        XCTAssertEqual(RedCodeUserText.message(for: es), RedCodeUserText.message(for: zh))
        XCTAssertTrue(SessionEndReason.isAccountBanned(zh))
        XCTAssertFalse(SessionEndReason.isAccountBanned(other))
        XCTAssertEqual(RedCodeUserText.message(for: other), RedCodeL10n.string("error_forbidden"))
    }

    func testIOSAuthEntryModelShowsSessionEndReason() async throws {
        RedCodeL10n.override = .english
        let auth = RecoveryAuthAPI(refresh: .failure(NetworkFailure.http(statusCode: 404, message: "x", serverCode: 40401)))
        let (controller, _) = try await signedInController(api: auth)
        let model = AuthEntryModel(authController: controller, termsStore: InMemoryTerms())
        XCTAssertNil(model.errorMessage)

        _ = await controller.recoverAccessToken(after: nil)

        XCTAssertEqual(model.errorMessage, SessionEndReason.accountDeleted.message)
        XCTAssertEqual(model.errorKind, .other)
    }

    /// 011 T043：`AppRootView` 在会话结束后调用 `reset()` 清表单，被动退出的原因不能被一起清掉。
    func testIOSAuthEntryResetAfterPassiveEndKeepsReason() async throws {
        RedCodeL10n.override = .english
        for (status, expected) in [(403, SessionEndReason.banned), (404, .accountDeleted), (401, .sessionRevoked)] {
            let auth = RecoveryAuthAPI(refresh: .failure(NetworkFailure.http(statusCode: status, message: "x")))
            let (controller, _) = try await signedInController(api: auth)
            let model = AuthEntryModel(authController: controller, termsStore: InMemoryTerms())
            model.accountName = "bear"
            model.password = "secret"

            _ = await controller.recoverAccessToken(after: nil)
            XCTAssertFalse(controller.state.isAuthenticated)
            model.reset()

            XCTAssertEqual(model.errorMessage, expected.message, "status \(status)")
            XCTAssertEqual(model.errorKind, .other)
            XCTAssertEqual(model.accountName, "")
            XCTAssertEqual(model.password, "")
        }
    }

    /// 011 T043：手动退出后 `reset()` 不显示任何提示（也清掉之前被动退出留下的原因）。
    func testIOSAuthEntryResetAfterManualLogoutShowsNothing() async throws {
        RedCodeL10n.override = .english
        let auth = RecoveryAuthAPI(refresh: .failure(NetworkFailure.http(statusCode: 403, message: "x")))
        let (controller, store) = try await signedInController(api: auth)
        let model = AuthEntryModel(authController: controller, termsStore: InMemoryTerms())
        _ = await controller.recoverAccessToken(after: nil)
        model.reset()
        XCTAssertNotNil(model.errorMessage)

        try await store.save(AuthSession(token: "t2", refreshToken: "r2", user: AuthUser(id: "u1", username: "bear")))
        await controller.restoreSession()
        XCTAssertTrue(controller.state.isAuthenticated)
        try await controller.logout()
        model.reset()

        XCTAssertNil(model.errorMessage)
        XCTAssertNil(model.errorKind)
    }

    // MARK: - helpers

    private struct Me: Decodable, Sendable { let id: String }

    private func titleKey(_ reason: SessionEndReason) -> String {
        switch reason {
        case .sessionExpired: "auth_session_expired_title"
        case .sessionRevoked: "auth_session_revoked_title"
        case .banned: "auth_account_banned_title"
        case .accountDeleted: "auth_account_deleted_title"
        }
    }

    private func signedInController(
        api: RecoveryAuthAPI,
        refreshToken: String? = "refresh-token"
    ) async throws -> (AuthController, KeyValueAuthSessionStore) {
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await store.save(AuthSession(token: "access-token", refreshToken: refreshToken, user: AuthUser(id: "u1", username: "bear")))
        let controller = AuthController(api: api, sessionStore: store)
        await controller.restoreSession()
        return (controller, store)
    }
}

private final class InMemoryTerms: TermsAcceptanceStore, @unchecked Sendable {
    var hasAcceptedTerms = true
}

private actor RecoveryAuthAPI: AuthAPIService {
    enum Refresh: Sendable {
        case success(token: String)
        case failure(NetworkFailure)
    }

    private let refresh: Refresh
    private let delayNanoseconds: UInt64
    private(set) var refreshCount = 0

    init(refresh: Refresh, delayNanoseconds: UInt64 = 0) {
        self.refresh = refresh
        self.delayNanoseconds = delayNanoseconds
    }

    func register(username: String, password: String, nickname: String?) async throws -> AuthUser {
        AuthUser(id: "u1", username: username)
    }

    func login(username: String, password: String) async throws -> AuthSession {
        AuthSession(token: "access-token", refreshToken: "refresh-token", user: AuthUser(id: "u1", username: username))
    }

    func currentUser(token: String) async throws -> AuthUser {
        AuthUser(id: "u1", username: "bear")
    }

    func refresh(refreshToken: String) async throws -> AuthSession {
        refreshCount += 1
        if delayNanoseconds > 0 { try await Task.sleep(nanoseconds: delayNanoseconds) }
        switch refresh {
        case .success(let token):
            return AuthSession(token: token, refreshToken: "refresh-2", user: AuthUser(id: "u1", username: "bear"))
        case .failure(let failure):
            throw failure
        }
    }

    func updateProfile(token: String, nickname: String?, avatarURL: String?, avatarObjectKey: String?) async throws -> AuthUser {
        AuthUser(id: "u1", username: "bear")
    }

    func changePassword(token: String, oldPassword: String, newPassword: String) async throws {}

    func resetPasswordWithSMS(token: String, phone: String, code: String, newPassword: String) async throws -> ResetPasswordWithSMSResponse {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
}

/// 会话存储替身：统计清理次数（多条请求同时被拒只结束一次会话）。
private actor CountingSessionStore: AuthSessionStore {
    private var session: AuthSession?
    private(set) var clearCount = 0

    func read() async throws -> AuthSession? { session }
    func save(_ session: AuthSession) async throws { self.session = session }
    func updateUser(_ user: AuthUser) async throws {}
    func clear() async throws {
        clearCount += 1
        session = nil
    }
}

/// 只接受 `validToken` 的传输替身，其它令牌返回 401 / 40003。
private actor AcceptingTransport: HTTPTransport {
    private let validToken: String
    private(set) var authorizations: [String] = []

    init(validToken: String) {
        self.validToken = validToken
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let authorization = request.value(forHTTPHeaderField: "Authorization") ?? ""
        authorizations.append(authorization)
        let ok = authorization == "Bearer \(validToken)"
        let response = HTTPURLResponse(url: request.url!, statusCode: ok ? 200 : 401, httpVersion: "HTTP/1.1", headerFields: [:])!
        return (ok ? Data(#"{"id":"u1"}"#.utf8) : Data(#"{"code":40003,"message":"令牌已过期"}"#.utf8), response)
    }
}
