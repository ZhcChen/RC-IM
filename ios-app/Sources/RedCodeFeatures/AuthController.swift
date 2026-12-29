import Foundation
import Combine
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

enum RedCodeLog {
    static func logoutCleanupFailed(_ error: Error) {
        #if DEBUG
        print("[RedCode] logout: local session cleanup failed: \(error)")
        #endif
    }
}

@MainActor
public final class AuthController: ObservableObject {
    @Published public private(set) var session: AuthSession?
    @Published public private(set) var state: AppSessionState = .unauthenticated
    @Published public private(set) var isLoading = false
    @Published public private(set) var errorMessage: String?
    /// 最近一次会话被动结束的原因（018 T091：刷新被拒后退出登录）；登录页据此提示。手动退出、重新登录时清空。
    @Published public private(set) var sessionEndReason: SessionEndReason?

    private let api: any AuthAPIService
    private let sessionStore: any AuthSessionStore
    private var refreshTask: Task<RefreshOutcome, Never>?
    /// 正在被动结束会话（多条请求同时被拒时只结束一次）。
    private var isEndingSession = false
    /// 手动退出进行中（011 T054）：期间仍允许刷新令牌（撤销请求本身可能要先刷新过期的访问令牌），
    /// 只是刷新被拒时不走被动退出、不在登录页显示被动退出原因。
    private var isManuallyLoggingOut = false

    /// 一次刷新的结果与被拒原因（`.rejected` 时非 nil 才需要退出；换号等情况为 nil）。
    struct RefreshOutcome: Sendable {
        let result: AccessTokenRefreshResult
        let rejection: SessionEndReason?
    }

    private let now: () -> Date
    /// 最近一次成功从服务端刷新本人资料的账号与时间（`refreshCurrentUserIfStale` 节流用）。
    private var lastUserRefresh: (userID: String, at: Date)?
    /// 在途的本人资料刷新（同一账号并发调用合并为一次请求）。
    private var userRefreshInFlight: (userID: String, id: UUID, task: Task<Void, Never>)?

    public init(
        api: any AuthAPIService,
        sessionStore: any AuthSessionStore,
        now: @escaping () -> Date = Date.init
    ) {
        self.api = api
        self.sessionStore = sessionStore
        self.now = now
    }

    public static func simulatorDevelopment() -> AuthController {
        AuthController(
            api: AuthAPIClient(environment: .simulatorDevelopment()),
            sessionStore: KeyValueAuthSessionStore(keyValueStore: KeychainKeyValueStore())
        )
    }

    public func restoreSession() async {
        await runLoadingOperation {
            let restored = try await sessionStore.read()
            apply(session: restored)
        }
    }

    @discardableResult
    public func registerAndLogin(
        username: String,
        password: String,
        nickname: String? = nil
    ) async throws -> AuthSession {
        try await runThrowingLoadingOperation {
            _ = try await api.register(username: username, password: password, nickname: nickname)
            let loggedIn = try await api.login(username: username, password: password)
            try await persist(session: loggedIn)
            return loggedIn
        }
    }

    @discardableResult
    public func login(username: String, password: String) async throws -> AuthSession {
        try await runThrowingLoadingOperation {
            let loggedIn = try await api.login(username: username, password: password)
            try await persist(session: loggedIn)
            return loggedIn
        }
    }

    /// 采用登录流程之外得到的会话（如 macOS 桌面端扫码登录兑换的令牌）：校验、写入会话存储并切换为已登录。
    /// 会话无效时抛错，不改动当前会话与存储。iOS 现有流程不调用。
    public func adopt(session: AuthSession) async throws {
        try await runThrowingLoadingOperation {
            try await persist(session: session)
        }
    }

    @discardableResult
    public func refreshCurrentUser() async throws -> AuthUser? {
        guard let session else {
            return nil
        }

        let refreshedUser = try await api.currentUser(token: session.token)
        try await applyUpdatedUser(refreshedUser, requestedFor: session)
        return refreshedUser
    }

    /// 登录 / 恢复会话后与回到前台时调用：从服务端刷新本人资料，使其它设备或后台改过的昵称、头像同步到本机。
    /// 同一账号 `maxAge` 内只刷新一次，并发调用合并为一次请求；换号不受上一账号的节流与在途请求影响。
    /// 失败静默保留缓存值、不计入节流（下次再试），不登出、不提示。
    public func refreshCurrentUserIfStale(maxAge: TimeInterval = 300) async {
        guard let userID = session?.user.id else { return }
        if let last = lastUserRefresh, last.userID == userID, now().timeIntervalSince(last.at) < maxAge {
            return
        }
        if let inFlight = userRefreshInFlight, inFlight.userID == userID {
            await inFlight.task.value
            return
        }
        let id = UUID()
        let task = Task { @MainActor [weak self] in
            guard let self else { return }
            guard let user = try? await self.refreshCurrentUser(), user.id == userID,
                  self.session?.user.id == userID else { return }
            self.lastUserRefresh = (userID, self.now())
        }
        userRefreshInFlight = (userID, id, task)
        await task.value
        if userRefreshInFlight?.id == id { userRefreshInFlight = nil }
    }

    /// 用刷新令牌换新的访问令牌（实时连接鉴权被拒、REST 401 时调用，016 FR-040 / 018 T091）。并发调用合并为一次请求。
    /// - 成功：保存新会话（刷新令牌未下发时沿用旧值），返回 `.refreshed`；
    /// - 刷新令牌缺失或被服务端拒绝（401/403/404，含设备已撤销、账号封禁、账号已删除）：返回 `.rejected`；
    ///   本方法不退出登录，退出由调用方或 `recoverAccessToken(after:)` 负责；
    /// - 离线、超时、5xx 等暂时失败：返回 `.failed`，会话保持不变。
    public func refreshAccessToken() async -> AccessTokenRefreshResult {
        await refreshAccessTokenOutcome().result
    }

    private func refreshAccessTokenOutcome() async -> RefreshOutcome {
        if let refreshTask {
            return await refreshTask.value
        }
        let task = Task { @MainActor [weak self] () -> RefreshOutcome in
            guard let self else { return RefreshOutcome(result: .rejected, rejection: nil) }
            return await self.performAccessTokenRefresh()
        }
        refreshTask = task
        let outcome = await task.value
        refreshTask = nil
        return outcome
    }

    /// 访问令牌被拒后的统一恢复（018 T091）：REST 401（`rejection` 为被拒请求的上下文）与实时连接鉴权被拒（nil）共用。
    /// - 被拒的令牌已不是当前令牌（别的请求已刷新过）：直接返回当前令牌，不再刷新；
    /// - 否则刷新（并发合并为一次）；刷新被拒时被动结束会话，原因写入 `sessionEndReason`，回到登录页；
    /// - 暂时失败返回 `.failed`，保持登录。
    /// - 手动退出期间照常刷新（撤销请求要靠它换掉过期的访问令牌），但刷新被拒不被动退出（011 T054 审查发现 1）。
    public func recoverAccessToken(after rejection: AccessTokenRejection?) async -> AccessTokenRefreshResult {
        guard let current = session else { return .rejected }
        if let rejection, !current.token.isEmpty, current.token != rejection.rejectedToken {
            return .refreshed(current.token)
        }
        let outcome = await refreshAccessTokenOutcome()
        if outcome.result == .rejected, let reason = outcome.rejection, !isManuallyLoggingOut,
           session?.user.id == current.user.id {
            let hint = rejection.flatMap(SessionEndReason.hint(from:))
            await endSession(reason: SessionEndReason.resolve(refresh: reason, hint: hint))
        }
        return outcome.result
    }

    /// 把本控制器接到共享 `APIClient` 的令牌恢复入口（组合根调用一次）：REST 401 → `recoverAccessToken(after:)`，
    /// 刷新成功返回新令牌供原请求重试一次，否则返回 nil（原请求抛出 401）。
    public func attach(to recovery: AccessTokenRecovery) {
        recovery.setHandler { [weak self] rejection in
            guard let self else { return nil }
            if case .refreshed(let token) = await self.recoverAccessToken(after: rejection) {
                return token
            }
            return nil
        }
    }

    /// 被动结束会话（刷新被拒）：清会话存储、记录原因并回到登录页。只清会话，不动本机 E2EE 状态与缓存（与手动退出不同）。
    public func endSession(reason: SessionEndReason) async {
        guard session != nil, !isEndingSession else { return }
        isEndingSession = true
        defer { isEndingSession = false }
        AppLog.warn("auth", "session ended reason=\(reason.rawValue); back to login")
        do {
            try await sessionStore.clear()
        } catch {
            RedCodeLog.logoutCleanupFailed(error)
        }
        errorMessage = nil
        sessionEndReason = reason
        apply(session: nil)
    }

    /// 用户关闭登录页上的被动退出提示。
    public func dismissSessionEndReason() {
        sessionEndReason = nil
    }

    private func performAccessTokenRefresh() async -> RefreshOutcome {
        guard let current = session else {
            return RefreshOutcome(result: .rejected, rejection: nil)
        }
        guard let refreshToken = current.refreshToken?.trimmingCharacters(in: .whitespacesAndNewlines),
              !refreshToken.isEmpty else {
            AppLog.warn("auth", "token refresh skipped: no refresh token")
            return RefreshOutcome(result: .rejected, rejection: .sessionExpired)
        }
        do {
            let refreshed = try await api.refresh(refreshToken: refreshToken)
            guard refreshed.isValid else {
                AppLog.warn("auth", "token refresh returned empty token")
                return RefreshOutcome(result: .rejected, rejection: .sessionExpired)
            }
            // 刷新期间已退出或切换账号：丢弃结果，也不结束新会话。
            guard session?.user.id == current.user.id else {
                return RefreshOutcome(result: .rejected, rejection: nil)
            }
            let next = AuthSession(
                token: refreshed.token,
                refreshToken: refreshed.refreshToken ?? current.refreshToken,
                user: current.user
            )
            try await sessionStore.save(next)
            apply(session: next)
            AppLog.info("auth", "token refreshed")
            return RefreshOutcome(result: .refreshed(next.token), rejection: nil)
        } catch let failure as NetworkFailure {
            if let reason = SessionEndReason.fromRefreshFailure(failure) {
                AppLog.warn(
                    "auth",
                    "token refresh rejected status=\(failure.statusCode.map(String.init) ?? "-") "
                        + "biz=\(failure.serverCode.map(String.init) ?? "-") reason=\(reason.rawValue)"
                )
                return RefreshOutcome(result: .rejected, rejection: reason)
            }
            AppLog.warn("auth", "token refresh failed", error: failure)
            return RefreshOutcome(result: .failed, rejection: nil)
        } catch {
            AppLog.warn("auth", "token refresh failed", error: error)
            return RefreshOutcome(result: .failed, rejection: nil)
        }
    }

    /// 退出登录：无论本地会话存储清理是否成功，状态一律回到干净的登录页（不展示任何错误）。
    /// 清理失败只记日志——凭据最终会随 token 失效，不能因此把用户留在已退出的主界面。
    public func logout() async throws {
        do {
            try await sessionStore.clear()
        } catch {
            RedCodeLog.logoutCleanupFailed(error)
        }
        errorMessage = nil
        sessionEndReason = nil
        apply(session: nil)
        isManuallyLoggingOut = false
    }

    /// 手动退出登录并尽力撤销本机服务端会话（011 T054，iOS / macOS 共用）：
    /// 先执行 `beforeRevoke`（组合根停实时连接，避免撤销断线后重连 → 刷新被拒 → 并发走被动退出），
    /// 再按 `revoker` 撤销 `is_current` 设备（5 秒总时限，失败只记日志），最后清本地会话。
    public func logoutRevokingCurrentDevice(
        with revoker: CurrentDeviceSessionRevoker,
        beforeRevoke: () async -> Void = {}
    ) async throws {
        if let token = session?.token, !token.isEmpty {
            isManuallyLoggingOut = true
            await beforeRevoke()
            await revoker.revokeCurrentDevice(token: token)
        }
        try await logout()
    }

    #if DEBUG
    /// 仅 Debug 验收用：把内存里的访问令牌换成无效值（刷新令牌不变），模拟“访问令牌已过期”。
    /// 不写会话存储；下一次带令牌的请求 401 后走正常刷新恢复（011 T054 审查发现 1 的真机 / 模拟器验收）。
    public func debugInvalidateAccessToken() {
        guard let current = session else { return }
        AppLog.warn("auth", "debug: access token invalidated for acceptance test")
        apply(session: AuthSession(token: "debug-expired-access-token", refreshToken: current.refreshToken, user: current.user))
    }
    #endif

    public func changePassword(oldPassword: String, newPassword: String) async throws {
        guard let session else {
            throw RedCodeError.authentication(RedCodeL10n.string("contacts_login_required"))
        }
        try await api.changePassword(
            token: session.token,
            oldPassword: oldPassword,
            newPassword: newPassword
        )
    }

    @discardableResult
    public func resetPasswordWithSMS(
        phone: String,
        code: String,
        newPassword: String
    ) async throws -> String {
        guard let session else {
            throw RedCodeError.authentication(RedCodeL10n.string("contacts_login_required"))
        }
        let response = try await api.resetPasswordWithSMS(
            token: session.token,
            phone: phone,
            code: code,
            newPassword: newPassword
        )
        return RedCodeUserText.sanitize(response.message, fallbackKey: "settings_password_reset_done")
    }

    @discardableResult
    public func updateProfile(
        nickname: String? = nil,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil
    ) async throws -> AuthUser {
        guard let session else {
            throw RedCodeError.authentication(RedCodeL10n.string("contacts_login_required"))
        }
        let updatedUser = try await api.updateProfile(
            token: session.token,
            nickname: nickname,
            avatarURL: avatarURL,
            avatarObjectKey: avatarObjectKey
        )
        try await applyUpdatedUser(updatedUser, requestedFor: session)
        return updatedUser
    }

    /// 写回请求返回的用户资料。请求期间令牌可能已被刷新（REST 401 重试，018 T091）或会话已结束：
    /// 以**当前**会话的令牌为准，只替换用户资料；会话已结束或换号时不写回（不能用旧令牌复活会话）。
    private func applyUpdatedUser(_ user: AuthUser, requestedFor original: AuthSession) async throws {
        // 返回的资料必须属于发起请求的账号（防止令牌恢复等异常情况下把别的账号资料写进本会话）。
        guard user.id == original.user.id else { return }
        guard let current = session, current.user.id == original.user.id else { return }
        try await sessionStore.updateUser(user)
        guard let latest = session, latest.user.id == original.user.id else { return }
        apply(session: AuthSession(token: latest.token, refreshToken: latest.refreshToken, user: user))
    }

    private func persist(session: AuthSession) async throws {
        guard session.isValid else {
            throw RedCodeError.authentication("登录响应缺少有效 token")
        }
        try await sessionStore.save(session)
        sessionEndReason = nil
        apply(session: session)
    }

    private func apply(session nextSession: AuthSession?) {
        session = nextSession
        state = AppSessionState.from(session: nextSession)
    }

    private func runLoadingOperation(_ operation: () async throws -> Void) async {
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }

        do {
            try await operation()
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            apply(session: nil)
        }
    }

    private func runThrowingLoadingOperation<T: Sendable>(
        _ operation: () async throws -> T
    ) async throws -> T {
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }

        do {
            return try await operation()
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }
}
