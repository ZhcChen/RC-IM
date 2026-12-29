import Foundation
import Combine
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

@MainActor
public final class SettingsController: ObservableObject {
    @Published public private(set) var generalSettings: GeneralSettings?
    @Published public private(set) var privacyPolicy: DocumentContent?
    @Published public private(set) var userAgreement: DocumentContent?
    @Published public private(set) var versionCheck: VersionCheckResult?
    @Published public private(set) var updateURL: URL?
    @Published public private(set) var isLoading = false
    @Published public private(set) var isSubmitting = false
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var noticeMessage: String?
    /// 最近一次成功从服务端拉取 `GET /settings/general` 的时间；本地缓存加载与本地修正不更新它。
    public private(set) var lastRefreshedAt: Date?

    private let authController: AuthController
    private let api: any SettingsAPIService
    private let configStore: any AppConfigStore
    private let encoder: JSONEncoder
    private let decoder: JSONDecoder
    private let now: () -> Date
    public let distribution: AppDistribution
    /// 进行中的通用设置请求；并发调用共享同一次网络请求。
    private var generalSettingsRefreshTask: Task<GeneralSettings, Error>?

    public init(
        authController: AuthController,
        api: any SettingsAPIService,
        configStore: any AppConfigStore,
        encoder: JSONEncoder = JSONEncoder(),
        decoder: JSONDecoder = JSONDecoder(),
        now: @escaping () -> Date = Date.init,
        distribution: AppDistribution = .direct
    ) {
        self.distribution = distribution
        self.authController = authController
        self.api = api
        self.configStore = configStore
        self.encoder = encoder
        self.decoder = decoder
        self.now = now
        // 先用上次缓存的全局设置，进入页面即可读到；远端刷新由各触发点负责。
        try? loadCachedGeneralSettings()
    }

    public var user: AuthUser? {
        authController.session?.user
    }

    public var displayName: String {
        user?.displayName ?? RedCodeL10n.string("settings_default_user_name")
    }

    public var appName: String {
        let configured = generalSettings?.appName.trimmingCharacters(in: .whitespacesAndNewlines)
        return configured?.isEmpty == false ? configured! : "Chatly"
    }

    public var messageRuntime: MessageRuntimeSettings {
        generalSettings?.messageRuntime ?? .defaults
    }

    /// 设置页「我的订阅 / 兑换码」入口是否对当前分发渠道启用。
    ///
    /// 客户端未收到服务端接口数据时默认隐藏（`false`），收到 `GET /settings/general` 后按当前渠道开关决定显隐；
    /// 仅控制入口展示，不影响账号既有权益的同步与生效。
    public var isSubscriptionEntryEnabled: Bool {
        Self.resolveSubscriptionEntryEnabled(
            channels: generalSettings?.subscriptionEntryChannels,
            distribution: distribution
        )
    }

    public static func resolveSubscriptionEntryEnabled(
        channels: [String: Bool]?,
        distribution: AppDistribution
    ) -> Bool {
        guard let channels else { return false }
        return channels[distribution.subscriptionEntryChannelKey] ?? false
    }

    public func initialize(currentVersion: String? = nil) async {
        await runLoadingOperation {
            try loadCachedGeneralSettings()
            _ = try? await authController.refreshCurrentUser()
            try await refreshGeneralSettings()
            if let currentVersion, !currentVersion.isEmpty {
                try await checkLatestVersion(currentVersion: currentVersion, setLoading: false)
            }
        }
    }

    /// 强制从服务端拉取通用设置；成功后写入内存与本地缓存，失败时保留上次已知值并抛出错误。
    /// 已有请求在途时复用该请求，不重复发起。
    @discardableResult
    public func refreshGeneralSettings() async throws -> GeneralSettings {
        let task: Task<GeneralSettings, Error>
        if let inFlight = generalSettingsRefreshTask {
            task = inFlight
        } else {
            task = Task { [weak self] in
                guard let self else { throw CancellationError() }
                let settings = try await self.loadGeneralSettingsFromRemote()
                self.generalSettings = settings
                self.lastRefreshedAt = self.now()
                try? self.saveCached(settings, key: CacheKey.generalSettings)
                return settings
            }
            generalSettingsRefreshTask = task
        }
        defer {
            if generalSettingsRefreshTask == task {
                generalSettingsRefreshTask = nil
            }
        }
        return try await task.value
    }

    /// 前台、WebSocket 鉴权成功、进入页面等触发点使用：距上次成功刷新不足 `maxAge` 秒时不发请求；
    /// 并发调用合并为一次请求；失败时静默保留上次已知值（含缓存），等待下一个触发点重试。
    public func refreshGeneralSettingsIfStale(maxAge: TimeInterval = 60) async {
        if let lastRefreshedAt, now().timeIntervalSince(lastRefreshedAt) < maxAge {
            return
        }
        _ = try? await refreshGeneralSettings()
    }

    /// 服务端以“当前不允许撤回好友申请”拒绝撤回时立即把共享缓存修正为关闭，并持久化，避免等下一次刷新。
    public func markFriendRequestWithdrawDisabled() {
        let current = generalSettings ?? GeneralSettings()
        guard current.friendRequestWithdrawEnabled else { return }
        let updated = current.replacingFriendRequestWithdrawEnabled(false)
        generalSettings = updated
        try? saveCached(updated, key: CacheKey.generalSettings)
    }

    @discardableResult
    public func updateNickname(_ nickname: String) async throws -> AuthUser {
        let trimmed = nickname.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else {
            throw RedCodeError.validation(RedCodeL10n.string("mine_profile_nickname_empty"))
        }
        return try await runSubmittingOperation(successNotice: RedCodeL10n.string("settings_nickname_updated")) {
            try await authController.updateProfile(nickname: trimmed)
        }
    }

    public func changePassword(oldPassword: String, newPassword: String) async throws {
        guard !oldPassword.isEmpty, !newPassword.isEmpty else {
            throw RedCodeError.validation(RedCodeL10n.string("enter_password"))
        }
        guard newPassword.count >= 6 else {
            throw RedCodeError.validation(RedCodeL10n.string("mine_auth_password_too_short"))
        }
        try await runSubmittingOperation(successNotice: RedCodeL10n.string("mine_password_changed")) {
            try await authController.changePassword(
                oldPassword: oldPassword,
                newPassword: newPassword
            )
        }
    }

    public func resetPasswordWithSMS(phone: String, code: String, newPassword: String) async throws {
        guard !phone.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            throw RedCodeError.validation(RedCodeL10n.string("settings_account_required"))
        }
        guard !code.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            throw RedCodeError.validation(RedCodeL10n.string("settings_code_required"))
        }
        guard newPassword.trimmingCharacters(in: .whitespacesAndNewlines).count >= 6 else {
            throw RedCodeError.validation(RedCodeL10n.string("mine_auth_password_too_short"))
        }
        let message = try await runSubmittingOperation(successNotice: nil) {
            try await authController.resetPasswordWithSMS(
                phone: phone,
                code: code,
                newPassword: newPassword
            )
        }
        noticeMessage = RedCodeUserText.sanitize(message, fallbackKey: "settings_password_reset_done")
    }

    @discardableResult
    public func loadDocument(_ kind: SettingsDocumentKind) async throws -> DocumentContent {
        if let cached = try? cachedDocument(kind) {
            apply(document: cached, kind: kind)
        }

        return try await runLoadingOperation {
            let document = try await api.fetchDocument(kind)
            apply(document: document, kind: kind)
            try saveCached(document, key: cacheKey(for: kind))
            return document
        }
    }

    @discardableResult
    public func submitFeedback(content: String, contact: String? = nil) async throws -> String {
        guard let token = authController.session?.token else {
            throw RedCodeError.authentication(RedCodeL10n.string("contacts_login_required"))
        }
        let response: SubmitFeedbackResponse = try await runSubmittingOperation(successNotice: nil) {
            try await api.submitFeedback(token: token, content: content, contact: contact)
        }
        let message = RedCodeUserText.sanitize(response.message, fallbackKey: "feedback_submitted")
        noticeMessage = message
        return message
    }

    @discardableResult
    public func checkLatestVersion(
        currentVersion: String,
        channel: String? = nil,
        setLoading: Bool = true
    ) async throws -> VersionCheckResult {
        // 未指定渠道时按分发方式选择（direct → stable，App Store → app-store）。
        let channel = channel ?? distribution.versionChannel
        let operation = {
            let result = try await self.api.checkLatestVersion(
                currentVersion: currentVersion,
                channel: channel
            )
            self.versionCheck = result
            self.updateURL = try await self.resolveUpdateURL(from: result)
            return result
        }

        if setLoading {
            return try await runLoadingOperation(operation)
        }
        return try await operation()
    }

    public func clearNotice() {
        noticeMessage = nil
    }

    private func loadGeneralSettingsFromRemote() async throws -> GeneralSettings {
        var settings = try await api.fetchGeneralSettings()
        if settings.appName.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            let fallbackName = try? await api.fetchAppName()
            if let fallbackName, !fallbackName.isEmpty {
                settings = settings.replacingAppName(fallbackName)
            }
        }
        return settings
    }

    private func loadCachedGeneralSettings() throws {
        guard let json = try configStore.loadValue(forKey: CacheKey.generalSettings.rawValue),
              let data = json.data(using: .utf8) else {
            return
        }
        generalSettings = try decoder.decode(GeneralSettings.self, from: data)
    }

    private func cachedDocument(_ kind: SettingsDocumentKind) throws -> DocumentContent? {
        guard let json = try configStore.loadValue(forKey: cacheKey(for: kind).rawValue),
              let data = json.data(using: .utf8) else {
            return nil
        }
        return try decoder.decode(DocumentContent.self, from: data)
    }

    private func apply(document: DocumentContent, kind: SettingsDocumentKind) {
        switch kind {
        case .privacyPolicy:
            privacyPolicy = document
        case .userAgreement:
            userAgreement = document
        }
    }

    private func saveCached<T: Encodable>(_ value: T, key: CacheKey) throws {
        let data = try encoder.encode(value)
        guard let json = String(data: data, encoding: .utf8) else {
            return
        }
        try configStore.saveValue(json, forKey: key.rawValue)
    }

    private func resolveUpdateURL(from result: VersionCheckResult) async throws -> URL? {
        try await AppUpdateLinkResolver.resolve(from: result, api: api, distribution: distribution)
    }

    private func runLoadingOperation<T: Sendable>(_ operation: () async throws -> T) async throws -> T {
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

    private func runLoadingOperation(_ operation: () async throws -> Void) async {
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }
        do {
            try await operation()
        } catch {
            if generalSettings == nil {
                generalSettings = GeneralSettings()
            }
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    private func runSubmittingOperation<T: Sendable>(
        successNotice: String?,
        _ operation: () async throws -> T
    ) async throws -> T {
        isSubmitting = true
        errorMessage = nil
        noticeMessage = nil
        defer { isSubmitting = false }
        do {
            let result = try await operation()
            noticeMessage = successNotice
            return result
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    private func cacheKey(for kind: SettingsDocumentKind) -> CacheKey {
        switch kind {
        case .privacyPolicy:
            .privacyPolicy
        case .userAgreement:
            .userAgreement
        }
    }
}

private enum CacheKey: String {
    case generalSettings = "settings.general"
    case privacyPolicy = "settings.privacy_policy"
    case userAgreement = "settings.user_agreement"
}
