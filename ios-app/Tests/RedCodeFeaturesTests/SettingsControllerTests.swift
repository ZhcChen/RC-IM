import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

@MainActor
final class SettingsControllerTests: XCTestCase {
    func testInitializeLoadsCachedSettingsThenRefreshesRemoteAndCaches() async throws {
        let authStore = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await authStore.save(AuthSession(token: "access-token", user: AuthUser(id: "u1", username: "bear")))
        let authController = AuthController(api: MockSettingsAuthAPI(), sessionStore: authStore)
        await authController.restoreSession()
        let configStore = MockAppConfigStore(values: [
            "settings.general": #"{"app_name":"Cached","message_runtime":{"server_storage_mode":"persist","content_audit_mode":"plaintext"}}"#,
        ])
        let api = MockSettingsAPI(
            generalSettings: GeneralSettings(
                appName: "Fresh",
                messageRuntime: MessageRuntimeSettings(serverStorageMode: "relay_only", contentAuditMode: "e2ee")
            )
        )
        let controller = SettingsController(
            authController: authController,
            api: api,
            configStore: configStore
        )

        await controller.initialize()

        XCTAssertEqual(controller.generalSettings?.appName, "Fresh")
        XCTAssertEqual(controller.messageRuntime.serverStorageMode, "relay_only")
        let cached = try XCTUnwrap(configStore.values["settings.general"])
        XCTAssertTrue(cached.contains(#""app_name":"Fresh""#))
    }

    // MARK: - 全局设置缓存策略（refreshGeneralSettingsIfStale / 缓存回读 / 403 修正）

    private func makeController(
        api: any SettingsAPIService,
        configStore: MockAppConfigStore = MockAppConfigStore(),
        now: @escaping () -> Date = Date.init
    ) -> SettingsController {
        SettingsController(
            authController: AuthController(
                api: MockSettingsAuthAPI(),
                sessionStore: KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
            ),
            api: api,
            configStore: configStore,
            now: now
        )
    }

    func testRefreshIfStaleSkipsWhenFreshAndFetchesWhenStale() async throws {
        let api = CountingGeneralSettingsAPI(result: .success(GeneralSettings(appName: "A")))
        var clock = Date(timeIntervalSince1970: 1_000)
        let controller = makeController(api: api, now: { clock })

        XCTAssertNil(controller.lastRefreshedAt)
        await controller.refreshGeneralSettingsIfStale()
        XCTAssertEqual(controller.lastRefreshedAt, clock)
        clock = clock.addingTimeInterval(59)
        await controller.refreshGeneralSettingsIfStale()
        var calls = await api.calls
        XCTAssertEqual(calls, 1, "60 秒内不重复请求")

        clock = clock.addingTimeInterval(2)
        await controller.refreshGeneralSettingsIfStale()
        calls = await api.calls
        XCTAssertEqual(calls, 2, "超过 maxAge 后重新请求")

        await controller.refreshGeneralSettingsIfStale(maxAge: 0)
        calls = await api.calls
        XCTAssertEqual(calls, 3)
        try await controller.refreshGeneralSettings()
        calls = await api.calls
        XCTAssertEqual(calls, 4, "强制刷新不看 lastRefreshedAt")
    }

    func testConcurrentRefreshIfStaleCoalescesIntoOneRequest() async throws {
        let api = CountingGeneralSettingsAPI(
            result: .success(GeneralSettings(appName: "A", friendRequestWithdrawEnabled: false)),
            delayNanoseconds: 100_000_000
        )
        let controller = makeController(api: api)

        async let first: Void = controller.refreshGeneralSettingsIfStale()
        async let second: Void = controller.refreshGeneralSettingsIfStale()
        async let forced = try controller.refreshGeneralSettings()
        _ = await (first, second)
        let forcedResult = try await forced

        let calls = await api.calls
        XCTAssertEqual(calls, 1)
        XCTAssertFalse(forcedResult.friendRequestWithdrawEnabled)
        XCTAssertEqual(controller.generalSettings?.friendRequestWithdrawEnabled, false)
    }

    func testRefreshIfStaleFailureKeepsLastKnownCachedValues() async throws {
        let configStore = MockAppConfigStore(values: [
            "settings.general": #"{"app_name":"Cached","message_runtime":{"server_storage_mode":"persist","content_audit_mode":"plaintext"},"friend_request_withdraw_enabled":false}"#,
        ])
        let api = CountingGeneralSettingsAPI(result: .failure(NetworkFailure(kind: .offline, message: "offline")))
        let controller = makeController(api: api, configStore: configStore)
        XCTAssertEqual(controller.generalSettings?.friendRequestWithdrawEnabled, false, "构造时即加载缓存")

        await controller.refreshGeneralSettingsIfStale()

        XCTAssertEqual(controller.generalSettings?.appName, "Cached")
        XCTAssertEqual(controller.generalSettings?.friendRequestWithdrawEnabled, false)
        XCTAssertNil(controller.lastRefreshedAt, "失败不算刷新成功，下个触发点重试")
        XCTAssertNil(controller.errorMessage)
        do {
            try await controller.refreshGeneralSettings()
            XCTFail("强制刷新失败应抛出")
        } catch {}
        XCTAssertEqual(controller.generalSettings?.friendRequestWithdrawEnabled, false)
        let calls = await api.calls
        XCTAssertEqual(calls, 2)
    }

    func testRefreshFailureAfterSuccessKeepsLastFetchedValue() async throws {
        let api = CountingGeneralSettingsAPI(result: .success(GeneralSettings(appName: "A", friendRequestWithdrawEnabled: false)))
        let controller = makeController(api: api)
        await controller.refreshGeneralSettingsIfStale()
        await api.setResult(.failure(NetworkFailure(kind: .timeout, message: "timeout")))

        await controller.refreshGeneralSettingsIfStale(maxAge: 0)

        XCTAssertEqual(controller.generalSettings?.friendRequestWithdrawEnabled, false)
        XCTAssertEqual(controller.generalSettings?.appName, "A")
    }

    func testWithdrawFlagRoundTripsThroughCacheAndOldCacheDefaultsToAllowed() async throws {
        let configStore = MockAppConfigStore()
        let api = CountingGeneralSettingsAPI(result: .success(GeneralSettings(appName: "A", friendRequestWithdrawEnabled: false)))
        let writer = makeController(api: api, configStore: configStore)
        try await writer.refreshGeneralSettings()
        let cached = try XCTUnwrap(configStore.values["settings.general"])
        XCTAssertTrue(cached.contains(#""friend_request_withdraw_enabled":false"#))

        let reader = makeController(api: api, configStore: configStore)
        XCTAssertEqual(reader.generalSettings?.friendRequestWithdrawEnabled, false)
        XCTAssertEqual(reader.generalSettings?.appName, "A")

        let legacyStore = MockAppConfigStore(values: [
            "settings.general": #"{"app_name":"Old","message_runtime":{"server_storage_mode":"persist","content_audit_mode":"plaintext"}}"#,
        ])
        let legacy = makeController(api: api, configStore: legacyStore)
        XCTAssertEqual(legacy.generalSettings?.appName, "Old")
        XCTAssertEqual(legacy.generalSettings?.friendRequestWithdrawEnabled, true)
    }

    func testSubscriptionEntryDefaultsHiddenUntilServerEnablesChannel() async throws {
        // 尚未收到接口数据时，无论 direct 还是 appStore 均默认隐藏。
        let api = CountingGeneralSettingsAPI(
            result: .success(
                GeneralSettings(
                    appName: "Chatly",
                    subscriptionEntryChannels: [
                        "ios_appstore": false,
                        "ios_direct": true,
                    ]
                )
            )
        )
        let appStoreController = SettingsController(
            authController: AuthController(
                api: MockSettingsAuthAPI(),
                sessionStore: KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
            ),
            api: api,
            configStore: MockAppConfigStore(),
            distribution: .appStore
        )
        let directController = SettingsController(
            authController: AuthController(
                api: MockSettingsAuthAPI(),
                sessionStore: KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
            ),
            api: api,
            configStore: MockAppConfigStore(),
            distribution: .direct
        )

        XCTAssertFalse(appStoreController.isSubscriptionEntryEnabled)
        XCTAssertFalse(directController.isSubscriptionEntryEnabled)

        // 拉到接口后：appStore 仍隐藏，direct 启用。
        try await appStoreController.refreshGeneralSettings()
        try await directController.refreshGeneralSettings()
        XCTAssertFalse(appStoreController.isSubscriptionEntryEnabled)
        XCTAssertTrue(directController.isSubscriptionEntryEnabled)

        // 后台放开 appStore、关闭 direct 后再次刷新：按渠道实时切换。
        await api.setResult(
            .success(
                GeneralSettings(
                    appName: "Chatly",
                    subscriptionEntryChannels: [
                        "ios_appstore": true,
                        "ios_direct": false,
                    ]
                )
            )
        )
        try await appStoreController.refreshGeneralSettings()
        try await directController.refreshGeneralSettings()
        XCTAssertTrue(appStoreController.isSubscriptionEntryEnabled)
        XCTAssertFalse(directController.isSubscriptionEntryEnabled)

        // 旧服务端未返回 subscription_entry_channels 字段或字段格式异常：安全回落为隐藏。
        let legacyDecoded = try JSONDecoder().decode(
            GeneralSettings.self,
            from: Data(#"{"app_name":"Legacy","message_runtime":{"server_storage_mode":"persist","content_audit_mode":"plaintext"},"subscription_entry_channels":"bad"}"#.utf8)
        )
        XCTAssertNil(legacyDecoded.subscriptionEntryChannels)
        XCTAssertFalse(
            SettingsController.resolveSubscriptionEntryEnabled(
                channels: legacyDecoded.subscriptionEntryChannels,
                distribution: .appStore
            )
        )
        XCTAssertFalse(
            SettingsController.resolveSubscriptionEntryEnabled(
                channels: legacyDecoded.subscriptionEntryChannels,
                distribution: .direct
            )
        )
    }

    func testMarkFriendRequestWithdrawDisabledUpdatesAndPersistsSharedCache() async throws {
        let configStore = MockAppConfigStore()
        let api = CountingGeneralSettingsAPI(
            result: .success(
                GeneralSettings(
                    appName: "A",
                    messageRuntime: MessageRuntimeSettings(serverStorageMode: "relay_only", contentAuditMode: "e2ee")
                )
            )
        )
        let controller = makeController(api: api, configStore: configStore)
        try await controller.refreshGeneralSettings()
        let refreshedAt = controller.lastRefreshedAt

        controller.markFriendRequestWithdrawDisabled()

        XCTAssertEqual(controller.generalSettings?.friendRequestWithdrawEnabled, false)
        XCTAssertEqual(controller.generalSettings?.appName, "A")
        XCTAssertEqual(controller.messageRuntime.serverStorageMode, "relay_only")
        XCTAssertEqual(controller.lastRefreshedAt, refreshedAt)
        let reloaded = makeController(api: api, configStore: configStore)
        XCTAssertEqual(reloaded.generalSettings?.friendRequestWithdrawEnabled, false)
        let calls = await api.calls
        XCTAssertEqual(calls, 1)

        let empty = makeController(api: api)
        empty.markFriendRequestWithdrawDisabled()
        XCTAssertEqual(empty.generalSettings?.friendRequestWithdrawEnabled, false)
    }

    func testAppNameFallbackKeepsWithdrawFlag() async throws {
        let api = MockSettingsAPI(
            generalSettings: GeneralSettings(appName: " ", friendRequestWithdrawEnabled: false),
            appName: "Fallback"
        )
        let controller = makeController(api: api)

        let settings = try await controller.refreshGeneralSettings()

        XCTAssertEqual(settings.appName, "Fallback")
        XCTAssertFalse(settings.friendRequestWithdrawEnabled)
    }

    func testUpdateNicknameUpdatesAuthSession() async throws {
        let authStore = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await authStore.save(
            AuthSession(token: "access-token", user: AuthUser(id: "u1", username: "bear", nickname: "Old"))
        )
        let authAPI = MockSettingsAuthAPI(
            updatedUser: AuthUser(id: "u1", username: "bear", nickname: "New Bear")
        )
        let authController = AuthController(api: authAPI, sessionStore: authStore)
        await authController.restoreSession()
        let controller = SettingsController(
            authController: authController,
            api: MockSettingsAPI(),
            configStore: MockAppConfigStore()
        )

        let updated = try await controller.updateNickname(" New Bear ")
        let restored = try await authStore.read()

        XCTAssertEqual(updated.nickname, "New Bear")
        XCTAssertEqual(restored?.user.nickname, "New Bear")
        XCTAssertEqual(controller.noticeMessage, RedCodeL10n.string("settings_nickname_updated"))
        let profileCalls = await authAPI.recordedProfileCalls()
        XCTAssertEqual(profileCalls, ["New Bear"])
    }

    func testResetPasswordWithSMSDelegatesAndSetsNotice() async throws {
        let authStore = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await authStore.save(AuthSession(token: "access-token", user: AuthUser(id: "u1", username: "bear")))
        let authAPI = MockSettingsAuthAPI()
        let authController = AuthController(api: authAPI, sessionStore: authStore)
        await authController.restoreSession()
        let controller = SettingsController(
            authController: authController,
            api: MockSettingsAPI(),
            configStore: MockAppConfigStore()
        )

        try await controller.resetPasswordWithSMS(phone: " bear ", code: " 123456 ", newPassword: " new-password ")

        XCTAssertEqual(controller.noticeMessage, RedCodeL10n.string("settings_password_reset_done"))
        let resetCalls = await authAPI.recordedResetCalls()
        XCTAssertEqual(resetCalls, [
            ResetPasswordCall(
                token: "access-token",
                phone: " bear ",
                code: " 123456 ",
                newPassword: " new-password "
            ),
        ])
    }

    func testLoadDocumentUsesCacheThenRefreshesRemote() async throws {
        let configStore = MockAppConfigStore(values: [
            "settings.privacy_policy": #"{"title":"缓存隐私","content":"cache","updated_at":null}"#,
        ])
        let api = MockSettingsAPI(
            privacyPolicy: DocumentContent(title: "远端隐私", content: "<p>remote</p>", updatedAt: "2026-07-04T10:00:00Z")
        )
        let controller = SettingsController(
            authController: AuthController(
                api: MockSettingsAuthAPI(),
                sessionStore: KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
            ),
            api: api,
            configStore: configStore
        )

        let document = try await controller.loadDocument(.privacyPolicy)

        XCTAssertEqual(document.title, "远端隐私")
        XCTAssertEqual(controller.privacyPolicy?.title, "远端隐私")
        let cached = try XCTUnwrap(configStore.values["settings.privacy_policy"])
        XCTAssertTrue(cached.contains("远端隐私"))
    }

    func testSubmitFeedbackSendsAuthenticatedRequest() async throws {
        let authStore = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await authStore.save(AuthSession(token: "access-token", user: AuthUser(id: "u1", username: "bear")))
        let authController = AuthController(api: MockSettingsAuthAPI(), sessionStore: authStore)
        await authController.restoreSession()
        let api = MockSettingsAPI()
        let controller = SettingsController(
            authController: authController,
            api: api,
            configStore: MockAppConfigStore()
        )

        let message = try await controller.submitFeedback(content: " hello ", contact: " user@example.test ")

        XCTAssertEqual(message, RedCodeL10n.string("feedback_submitted"))
        XCTAssertEqual(controller.noticeMessage, RedCodeL10n.string("feedback_submitted"))
        let feedbackCalls = await api.recordedFeedbackCalls()
        XCTAssertEqual(feedbackCalls, [
            FeedbackCall(token: "access-token", content: " hello ", contact: " user@example.test "),
        ])
    }

    func testCheckLatestVersionResolvesUpdateURL() async throws {
        let latest = AppVersionInfo(
            id: "v1",
            platform: "ios",
            version: "0.2.0",
            buildNumber: 2,
            channel: "stable",
            downloadKey: "releases/ios/app.ipa",
            appStoreURL: "https://apps.example.test/redcode",
            mandatory: true,
            isActive: true
        )
        let api = MockSettingsAPI(
            versionCheck: VersionCheckResult(hasUpdate: true, currentVersion: "0.1.0", latest: latest)
        )
        let controller = SettingsController(
            authController: AuthController(
                api: MockSettingsAuthAPI(),
                sessionStore: KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
            ),
            api: api,
            configStore: MockAppConfigStore()
        )

        let result = try await controller.checkLatestVersion(currentVersion: "0.1.0")

        XCTAssertTrue(result.hasUpdate)
        XCTAssertEqual(controller.updateURL?.absoluteString, "https://apps.example.test/redcode")
        let channels = await api.checkedChannels
        XCTAssertEqual(channels, ["stable"])
    }

    func testAppStoreDistributionIgnoresDownloadURLWithoutStoreLink() async throws {
        let latest = AppVersionInfo(
            id: "v1",
            platform: "ios",
            version: "0.2.0",
            buildNumber: 2,
            channel: "stable",
            downloadKey: "releases/ios/app.ipa",
            downloadURL: "https://cdn.example.test/app.ipa",
            appStoreURL: nil,
            mandatory: false,
            isActive: true
        )
        let api = MockSettingsAPI(
            versionCheck: VersionCheckResult(hasUpdate: true, currentVersion: "0.1.0", latest: latest)
        )
        let controller = SettingsController(
            authController: AuthController(
                api: MockSettingsAuthAPI(),
                sessionStore: KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
            ),
            api: api,
            configStore: MockAppConfigStore(),
            distribution: .appStore
        )

        let result = try await controller.checkLatestVersion(currentVersion: "0.1.0")

        XCTAssertTrue(result.hasUpdate)
        XCTAssertNil(controller.updateURL)
        XCTAssertEqual(controller.distribution, .appStore)
        let channels = await api.checkedChannels
        XCTAssertEqual(channels, ["app-store"])
    }
}

private struct FeedbackCall: Equatable, Sendable {
    let token: String
    let content: String
    let contact: String?
}

private struct ResetPasswordCall: Equatable, Sendable {
    let token: String
    let phone: String
    let code: String
    let newPassword: String
}

@MainActor
private final class MockAppConfigStore: AppConfigStore {
    var values: [String: String]

    init(values: [String: String] = [:]) {
        self.values = values
    }

    func loadValue(forKey key: String) throws -> String? {
        values[key.trimmingCharacters(in: .whitespacesAndNewlines)]
    }

    func saveValue(_ valueJSON: String, forKey key: String) throws {
        values[key.trimmingCharacters(in: .whitespacesAndNewlines)] = valueJSON
    }

    func removeValue(forKey key: String) throws {
        values.removeValue(forKey: key.trimmingCharacters(in: .whitespacesAndNewlines))
    }

    func clearAll() throws {
        values.removeAll()
    }
}

private actor MockSettingsAPI: SettingsAPIService {
    private let generalSettingsResponse: GeneralSettings
    private let appNameResponse: String
    private let privacyPolicyResponse: DocumentContent
    private let userAgreementResponse: DocumentContent
    private let versionCheckResponse: VersionCheckResult
    private let downloadURLResponse: String
    private(set) var feedbackCalls: [FeedbackCall] = []

    init(
        generalSettings: GeneralSettings = GeneralSettings(appName: "Chatly"),
        appName: String = "Chatly",
        privacyPolicy: DocumentContent = DocumentContent(title: "隐私协议", content: "privacy"),
        userAgreement: DocumentContent = DocumentContent(title: "用户协议", content: "terms"),
        versionCheck: VersionCheckResult = VersionCheckResult(hasUpdate: false),
        downloadURL: String = "https://cdn.example.test/app.ipa"
    ) {
        self.generalSettingsResponse = generalSettings
        self.appNameResponse = appName
        self.privacyPolicyResponse = privacyPolicy
        self.userAgreementResponse = userAgreement
        self.versionCheckResponse = versionCheck
        self.downloadURLResponse = downloadURL
    }

    func fetchGeneralSettings() async throws -> GeneralSettings {
        generalSettingsResponse
    }

    func fetchAppName() async throws -> String {
        appNameResponse
    }

    func fetchDocument(_ kind: SettingsDocumentKind) async throws -> DocumentContent {
        switch kind {
        case .privacyPolicy:
            privacyPolicyResponse
        case .userAgreement:
            userAgreementResponse
        }
    }

    func submitFeedback(token: String, content: String, contact: String?) async throws -> SubmitFeedbackResponse {
        feedbackCalls.append(FeedbackCall(token: token, content: content, contact: contact))
        return SubmitFeedbackResponse(success: true, message: "反馈提交成功")
    }

    private(set) var checkedChannels: [String] = []

    func checkLatestVersion(currentVersion: String, channel: String) async throws -> VersionCheckResult {
        checkedChannels.append(channel)
        return versionCheckResponse
    }

    func fetchVersionDownloadURL(id: String, expiresInSeconds: Int) async throws -> String {
        downloadURLResponse
    }

    func recordedFeedbackCalls() -> [FeedbackCall] {
        feedbackCalls
    }
}

/// 只关心 `fetchGeneralSettings` 的计数桩，可选延迟用于并发合并测试。
private actor CountingGeneralSettingsAPI: SettingsAPIService {
    private var result: Result<GeneralSettings, Error>
    private let delayNanoseconds: UInt64
    private(set) var calls = 0

    init(result: Result<GeneralSettings, Error>, delayNanoseconds: UInt64 = 0) {
        self.result = result
        self.delayNanoseconds = delayNanoseconds
    }

    func setResult(_ result: Result<GeneralSettings, Error>) { self.result = result }

    func fetchGeneralSettings() async throws -> GeneralSettings {
        calls += 1
        if delayNanoseconds > 0 { try await Task.sleep(nanoseconds: delayNanoseconds) }
        return try result.get()
    }

    func fetchAppName() async throws -> String { "Chatly" }
    func fetchDocument(_ kind: SettingsDocumentKind) async throws -> DocumentContent {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func submitFeedback(token: String, content: String, contact: String?) async throws -> SubmitFeedbackResponse {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func checkLatestVersion(currentVersion: String, channel: String) async throws -> VersionCheckResult {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func fetchVersionDownloadURL(id: String, expiresInSeconds: Int) async throws -> String {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
}

private enum SettingsAuthCall: Equatable, Sendable {
    case updateProfile(nickname: String?)
}

private actor MockSettingsAuthAPI: AuthAPIService {
    private let currentUserResponse: AuthUser
    private let updatedUserResponse: AuthUser
    private(set) var profileCalls: [String?] = []
    private(set) var resetCalls: [ResetPasswordCall] = []

    init(
        currentUser: AuthUser = AuthUser(id: "u1", username: "bear", nickname: "Bear"),
        updatedUser: AuthUser = AuthUser(id: "u1", username: "bear", nickname: "Bear")
    ) {
        self.currentUserResponse = currentUser
        self.updatedUserResponse = updatedUser
    }

    func register(username: String, password: String, nickname: String?) async throws -> AuthUser {
        currentUserResponse
    }

    func login(username: String, password: String) async throws -> AuthSession {
        AuthSession(token: "access-token", user: currentUserResponse)
    }

    func currentUser(token: String) async throws -> AuthUser {
        currentUserResponse
    }

    func refresh(refreshToken: String) async throws -> AuthSession {
        AuthSession(token: "access-token", refreshToken: refreshToken, user: currentUserResponse)
    }

    func updateProfile(
        token: String,
        nickname: String?,
        avatarURL: String?,
        avatarObjectKey: String?
    ) async throws -> AuthUser {
        profileCalls.append(nickname)
        return updatedUserResponse
    }

    func changePassword(
        token: String,
        oldPassword: String,
        newPassword: String
    ) async throws {}

    func resetPasswordWithSMS(
        token: String,
        phone: String,
        code: String,
        newPassword: String
    ) async throws -> ResetPasswordWithSMSResponse {
        resetCalls.append(
            ResetPasswordCall(
                token: token,
                phone: phone,
                code: code,
                newPassword: newPassword
            )
        )
        return ResetPasswordWithSMSResponse(success: true, message: "密码已重置，请使用新密码登录")
    }

    func recordedProfileCalls() -> [String?] {
        profileCalls
    }

    func recordedResetCalls() -> [ResetPasswordCall] {
        resetCalls
    }
}
