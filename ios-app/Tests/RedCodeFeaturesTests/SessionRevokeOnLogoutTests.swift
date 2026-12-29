import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 011 T054：手动退出时撤销本机服务端会话（iOS / macOS 共用 `CurrentDeviceSessionRevoker`）。
final class CurrentDeviceSessionRevokerTests: XCTestCase {
    func testRevokesOnlyTheActiveCurrentDevice() async {
        let api = RevokeSecurityAPI(devices: [
            AuthDeviceInfo(deviceID: "other", isCurrent: false),
            AuthDeviceInfo(deviceID: "old-current", revokedAt: "2026-11-01T00:00:00Z", isCurrent: true),
            AuthDeviceInfo(deviceID: "iphone", isCurrent: true),
        ])
        let outcome = await CurrentDeviceSessionRevoker(api: api).revokeCurrentDevice(token: "t-1")
        XCTAssertEqual(outcome, .revoked(deviceID: "iphone"))
        let revoked = await api.revoked
        XCTAssertEqual(revoked.map(\.deviceID), ["iphone"])
        XCTAssertEqual(revoked.map(\.token), ["t-1"])
    }

    func testNoCurrentDeviceRevokesNothing() async {
        let api = RevokeSecurityAPI(devices: [AuthDeviceInfo(deviceID: "mac", isCurrent: false)])
        let outcome = await CurrentDeviceSessionRevoker(api: api).revokeCurrentDevice(token: "t")
        XCTAssertEqual(outcome, .noCurrentDevice)
        let revoked = await api.revoked
        XCTAssertTrue(revoked.isEmpty)
    }

    func testFailuresAreSwallowed() async {
        let failure = NetworkFailure(kind: .offline, message: "offline")
        let listFails = await CurrentDeviceSessionRevoker(api: RevokeSecurityAPI(listError: failure)).revokeCurrentDevice(token: "t")
        XCTAssertEqual(listFails, .failed)
        let revokeFails = await CurrentDeviceSessionRevoker(
            api: RevokeSecurityAPI(devices: [AuthDeviceInfo(deviceID: "iphone", isCurrent: true)], revokeError: failure)
        ).revokeCurrentDevice(token: "t")
        XCTAssertEqual(revokeFails, .failed)
    }

    func testSlowServerTimesOut() async {
        let api = RevokeSecurityAPI(devices: [AuthDeviceInfo(deviceID: "iphone", isCurrent: true)], delayNanoseconds: 30_000_000_000)
        let started = Date()
        let outcome = await CurrentDeviceSessionRevoker(api: api, timeout: 0.15).revokeCurrentDevice(token: "t")
        XCTAssertEqual(outcome, .timedOut)
        XCTAssertLessThan(Date().timeIntervalSince(started), 5)
        let revoked = await api.revoked
        XCTAssertTrue(revoked.isEmpty)
    }
}

@MainActor
final class AuthControllerLogoutRevokeTests: XCTestCase {
    func testManualLogoutStopsRealtimeThenRevokesWithSessionTokenThenSignsOut() async throws {
        let api = RevokeSecurityAPI(devices: [
            AuthDeviceInfo(deviceID: "mac", isCurrent: false),
            AuthDeviceInfo(deviceID: "this-iphone", isCurrent: true),
        ])
        let (controller, store) = try await signedInController(auth: LogoutAuthAPI())
        var steps: [String] = []
        api.onRevoke = { steps.append("revoke") }

        try await controller.logoutRevokingCurrentDevice(with: CurrentDeviceSessionRevoker(api: api)) {
            steps.append("stop-realtime")
        }

        XCTAssertEqual(steps, ["stop-realtime", "revoke"])
        let revoked = await api.revoked
        XCTAssertEqual(revoked.map(\.deviceID), ["this-iphone"])
        XCTAssertEqual(revoked.map(\.token), ["access-token"])
        XCTAssertFalse(controller.state.isAuthenticated)
        XCTAssertNil(controller.sessionEndReason)
        let stored = try await store.read()
        XCTAssertNil(stored)
    }

    func testRevokeFailureStillSignsOut() async throws {
        let api = RevokeSecurityAPI(listError: NetworkFailure(kind: .offline, message: "x"))
        let (controller, store) = try await signedInController(auth: LogoutAuthAPI())

        try await controller.logoutRevokingCurrentDevice(with: CurrentDeviceSessionRevoker(api: api))

        XCTAssertFalse(controller.state.isAuthenticated)
        XCTAssertNil(controller.session)
        let stored = try await store.read()
        XCTAssertNil(stored)
    }

    /// 撤销后并发请求收到 401：照常尝试刷新，刷新被拒（设备已撤销）也不走被动退出（不在登录页显示“设备被移除”）。
    func testConcurrentRejectionDuringRevokeDoesNotShowPassiveReason() async throws {
        let auth = LogoutAuthAPI(refreshError: NetworkFailure.http(statusCode: 401, message: "刷新令牌已撤销", serverCode: 40002))
        let (controller, _) = try await signedInController(auth: auth)
        let api = RevokeSecurityAPI(devices: [AuthDeviceInfo(deviceID: "this-iphone", isCurrent: true)])
        var recovered: AccessTokenRefreshResult?
        var reasonDuringRevoke: SessionEndReason?
        api.onRevoke = {
            recovered = await controller.recoverAccessToken(after: AccessTokenRejection(rejectedToken: "access-token"))
            reasonDuringRevoke = controller.sessionEndReason
        }

        try await controller.logoutRevokingCurrentDevice(with: CurrentDeviceSessionRevoker(api: api))

        XCTAssertEqual(recovered, .rejected)
        let refreshCount = await auth.refreshCount
        XCTAssertEqual(refreshCount, 1, "手动退出期间仍允许刷新")
        XCTAssertNil(reasonDuringRevoke, "手动退出期间刷新被拒不走被动退出")
        XCTAssertNil(controller.sessionEndReason)
        XCTAssertFalse(controller.state.isAuthenticated)
    }

    /// 审查发现 1：访问令牌已过期时退出，撤销请求先 401 → 刷新令牌 → 用新令牌重试，设备仍被撤销。
    func testLogoutWithExpiredAccessTokenStillRefreshesAndRevokes() async throws {
        let auth = LogoutAuthAPI()
        let (controller, store) = try await signedInController(auth: auth)
        let recovery = AccessTokenRecovery()
        controller.attach(to: recovery)
        let transport = DevicesTransport(validToken: "refreshed-token")
        let client = APIClient(
            environment: RedCodeEnvironment.simulatorDevelopment().withAccessTokenRecovery(recovery),
            transport: transport,
            requestLog: nil
        )
        let revoker = CurrentDeviceSessionRevoker(api: AccountSecurityAPIClient(apiClient: client))

        try await controller.logoutRevokingCurrentDevice(with: revoker)

        let refreshCount = await auth.refreshCount
        XCTAssertEqual(refreshCount, 1, "过期的访问令牌要先刷新")
        let revoked = await transport.revokedPaths
        XCTAssertEqual(revoked, ["/auth/devices/this-iphone/revoke"])
        XCTAssertNil(controller.sessionEndReason)
        XCTAssertFalse(controller.state.isAuthenticated)
        let stored = try await store.read()
        XCTAssertNil(stored, "刷新得到的新会话不能在退出后残留")
    }

    func testNextLoginAfterManualLogoutCanRecoverAgain() async throws {
        let auth = LogoutAuthAPI()
        let (controller, _) = try await signedInController(auth: auth)
        try await controller.logoutRevokingCurrentDevice(with: CurrentDeviceSessionRevoker(api: RevokeSecurityAPI()))
        try await controller.login(username: "bear", password: "pw")

        let result = await controller.recoverAccessToken(after: AccessTokenRejection(rejectedToken: "access-token"))

        XCTAssertEqual(result, .refreshed("refreshed-token"))
    }

    func testNoSessionSkipsRevoke() async throws {
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        let controller = AuthController(api: LogoutAuthAPI(), sessionStore: store)
        let api = RevokeSecurityAPI(devices: [AuthDeviceInfo(deviceID: "x", isCurrent: true)])
        var stopped = false

        try await controller.logoutRevokingCurrentDevice(with: CurrentDeviceSessionRevoker(api: api)) { stopped = true }

        XCTAssertFalse(stopped)
        let listed = await api.listCount
        XCTAssertEqual(listed, 0)
    }

    private func signedInController(auth: LogoutAuthAPI) async throws -> (AuthController, KeyValueAuthSessionStore) {
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await store.save(AuthSession(token: "access-token", refreshToken: "refresh-token", user: AuthUser(id: "u1", username: "bear")))
        let controller = AuthController(api: auth, sessionStore: store)
        await controller.restoreSession()
        return (controller, store)
    }
}

private actor RevokeSecurityAPI: AccountSecurityAPIService {
    private let devices: [AuthDeviceInfo]
    private let listError: Error?
    private let revokeError: Error?
    private let delayNanoseconds: UInt64
    private(set) var revoked: [(token: String, deviceID: String)] = []
    private(set) var listCount = 0
    /// 在撤销请求“发出”时回调（模拟撤销后其他请求被拒、记录调用顺序）。
    nonisolated(unsafe) var onRevoke: (@MainActor () async -> Void)?

    init(devices: [AuthDeviceInfo] = [], listError: Error? = nil, revokeError: Error? = nil, delayNanoseconds: UInt64 = 0) {
        self.devices = devices
        self.listError = listError
        self.revokeError = revokeError
        self.delayNanoseconds = delayNanoseconds
    }

    func listAuthDevices(token: String) async throws -> [AuthDeviceInfo] {
        listCount += 1
        if delayNanoseconds > 0 { try await Task.sleep(nanoseconds: delayNanoseconds) }
        if let listError { throw listError }
        return devices
    }

    func revokeAuthDevice(token: String, deviceID: String) async throws {
        if let revokeError { throw revokeError }
        revoked.append((token, deviceID))
        if let onRevoke { await onRevoke() }
    }

    func loginHistory(token: String, userID: String, limit: Int) async throws -> [LoginHistoryRecord] { [] }
    func listBlockedUsers(token: String, limit: Int) async throws -> [BlockedUserInfo] { [] }
    func unblockUser(token: String, userID: String) async throws {}
    func deactivateAccount(token: String) async throws -> String { "" }
}

private actor LogoutAuthAPI: AuthAPIService {
    private(set) var refreshCount = 0
    private let refreshError: NetworkFailure?

    init(refreshError: NetworkFailure? = nil) {
        self.refreshError = refreshError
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
        if let refreshError { throw refreshError }
        return AuthSession(token: "refreshed-token", refreshToken: "refresh-2", user: AuthUser(id: "u1", username: "bear"))
    }

    func updateProfile(token: String, nickname: String?, avatarURL: String?, avatarObjectKey: String?) async throws -> AuthUser {
        AuthUser(id: "u1", username: "bear")
    }

    func changePassword(token: String, oldPassword: String, newPassword: String) async throws {}

    func resetPasswordWithSMS(token: String, phone: String, code: String, newPassword: String) async throws -> ResetPasswordWithSMSResponse {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
}

/// `/auth/devices` 传输替身：只接受 `validToken`，其它令牌返回 401 / 40003（访问令牌过期）。
private actor DevicesTransport: HTTPTransport {
    private let validToken: String
    private(set) var revokedPaths: [String] = []

    init(validToken: String) {
        self.validToken = validToken
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let url = request.url!
        guard request.value(forHTTPHeaderField: "Authorization") == "Bearer \(validToken)" else {
            let response = HTTPURLResponse(url: url, statusCode: 401, httpVersion: "HTTP/1.1", headerFields: [:])!
            return (Data(#"{"code":40003,"message":"令牌已过期"}"#.utf8), response)
        }
        let ok = HTTPURLResponse(url: url, statusCode: 200, httpVersion: "HTTP/1.1", headerFields: [:])!
        if url.path.hasSuffix("/revoke") {
            revokedPaths.append(String(url.path[url.path.range(of: "/auth/")!.lowerBound...]))
            return (Data(#"{"success":true,"message":""}"#.utf8), ok)
        }
        return (Data(#"[{"deviceId":"other","isCurrent":false},{"deviceId":"this-iphone","isCurrent":true}]"#.utf8), ok)
    }
}
