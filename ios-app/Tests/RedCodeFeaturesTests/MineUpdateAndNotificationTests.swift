import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

// MARK: - 版本更新（强制拦截 / 横幅）

@MainActor
final class AppUpdateControllerTests: XCTestCase {
    private func version(
        build: Int = 20,
        mandatory: Bool = false,
        appStoreURL: String? = "https://apps.apple.com/app/id1",
        downloadURL: String? = nil
    ) -> VersionCheckResult {
        VersionCheckResult(
            hasUpdate: true,
            currentVersion: "1.0.0",
            latest: AppVersionInfo(
                id: "v-\(build)",
                platform: "ios",
                version: "1.0.\(build)",
                buildNumber: build,
                channel: "stable",
                downloadKey: "k",
                downloadURL: downloadURL,
                appStoreURL: appStoreURL,
                mandatory: mandatory
            )
        )
    }

    func testMandatoryUpdateIsForcedAndCannotBeDismissed() async {
        let api = UpdateSettingsAPI(result: .success(version(mandatory: true)))
        let controller = AppUpdateController(api: api, currentVersion: "1.0.0")

        let ok = await controller.check()

        XCTAssertTrue(ok)
        XCTAssertTrue(controller.isForced)
        XCTAssertFalse(controller.showsBanner)
        XCTAssertEqual(controller.updateURL?.absoluteString, "https://apps.apple.com/app/id1")
        controller.dismiss()
        XCTAssertNil(controller.dismissedBuild)
        XCTAssertTrue(controller.isForced)
        let checked = await api.checkedVersions
        XCTAssertEqual(checked, ["1.0.0"])
    }

    func testOptionalUpdateShowsBannerUntilDismissedForThatBuild() async {
        let api = UpdateSettingsAPI(result: .success(version(build: 21, mandatory: false)))
        let controller = AppUpdateController(api: api, currentVersion: "1.0.0")

        await controller.check()
        XCTAssertFalse(controller.isForced)
        XCTAssertTrue(controller.showsBanner)

        controller.dismiss()
        XCTAssertEqual(controller.dismissedBuild, 21)
        XCTAssertFalse(controller.showsBanner)
    }

    func testVersionResetTo100FollowsServerHasUpdateWithoutLocalSemverCompare() async {
        // 客户端不做本地 semver 比较：2.0.97 上报后端，后端判定 1.0.0(99) 不同即 has_update。
        let latest = AppVersionInfo(
            id: "v-99", platform: "ios", version: "1.0.0", buildNumber: 99, channel: "stable",
            downloadKey: "k", downloadURL: nil, appStoreURL: "https://apps.apple.com/app/id1", mandatory: false
        )
        let api = UpdateSettingsAPI(result: .success(VersionCheckResult(hasUpdate: true, currentVersion: "2.0.97", latest: latest)))
        let old = AppUpdateController(api: api, currentVersion: "2.0.97")
        await old.check()
        XCTAssertEqual(old.info?.version, "1.0.0")
        XCTAssertEqual(old.info?.buildNumber, 99)
        XCTAssertTrue(old.showsBanner)
        let checked = await api.checkedVersions
        XCTAssertEqual(checked, ["2.0.97"])

        // 同版本：服务端 has_update=false，不提示。
        let same = UpdateSettingsAPI(result: .success(VersionCheckResult(hasUpdate: false, currentVersion: "1.0.0")))
        let current = AppUpdateController(api: same, currentVersion: "1.0.0")
        await current.check()
        XCTAssertEqual(current.state, .upToDate)
        XCTAssertFalse(current.showsBanner)
    }

    func testNoUpdateIsUpToDate() async {
        let api = UpdateSettingsAPI(result: .success(VersionCheckResult(hasUpdate: false)))
        let controller = AppUpdateController(api: api, currentVersion: "1.0.0")

        await controller.check()

        XCTAssertEqual(controller.state, .upToDate)
        XCTAssertFalse(controller.isForced)
        XCTAssertNil(controller.info)
    }

    func testCheckFailureDoesNotBlockButKeepsExistingForcedState() async {
        let api = UpdateSettingsAPI(result: .success(version(mandatory: true)))
        let controller = AppUpdateController(api: api, currentVersion: "1.0.0")
        await controller.check()
        XCTAssertTrue(controller.isForced)

        await api.setResult(.failure(NetworkFailure(kind: .offline, message: "离线")))
        let ok = await controller.check()

        XCTAssertFalse(ok)
        // 断网时不能把强制更新放行。
        XCTAssertTrue(controller.isForced)

        let fresh = AppUpdateController(
            api: UpdateSettingsAPI(result: .failure(NetworkFailure(kind: .offline, message: "离线"))),
            currentVersion: "1.0.0"
        )
        await fresh.check()
        XCTAssertEqual(fresh.state, .failed)
        XCTAssertFalse(fresh.isForced)
    }

    func testLinkFallsBackToDownloadURLThenBackendSignedURL() async {
        let direct = UpdateSettingsAPI(
            result: .success(version(appStoreURL: nil, downloadURL: "https://cdn.example.test/app.ipa"))
        )
        let a = AppUpdateController(api: direct, currentVersion: "1.0.0")
        await a.check()
        XCTAssertEqual(a.updateURL?.absoluteString, "https://cdn.example.test/app.ipa")

        let signed = UpdateSettingsAPI(
            result: .success(version(appStoreURL: nil, downloadURL: nil)),
            signedURL: "https://cos.example.test/signed"
        )
        let b = AppUpdateController(api: signed, currentVersion: "1.0.0")
        await b.check()
        XCTAssertEqual(b.updateURL?.absoluteString, "https://cos.example.test/signed")
        let ids = await signed.signedRequests
        XCTAssertEqual(ids, ["v-20"])
    }

    func testUnresolvableLinkStillForcesUpdateWithoutURL() async {
        let api = UpdateSettingsAPI(
            result: .success(version(mandatory: true, appStoreURL: nil, downloadURL: nil)),
            signedError: NetworkFailure(kind: .server, message: "no link")
        )
        let controller = AppUpdateController(api: api, currentVersion: "1.0.0")

        await controller.check()

        XCTAssertTrue(controller.isForced)
        XCTAssertNil(controller.updateURL)
    }

    func testAppStoreDistributionOnlyOpensAppStoreURL() async {
        let api = UpdateSettingsAPI(
            result: .success(version(appStoreURL: "https://apps.apple.com/app/id1", downloadURL: "https://cdn.example.test/app.ipa"))
        )
        let controller = AppUpdateController(api: api, currentVersion: "1.0.0", distribution: .appStore)

        await controller.check()

        XCTAssertEqual(controller.updateURL?.absoluteString, "https://apps.apple.com/app/id1")
        XCTAssertFalse(controller.needsAppStoreHint)
        let signed = await api.signedRequests
        XCTAssertEqual(signed, [])
    }

    func testAppStoreDistributionNeverFallsBackToExternalDownload() async {
        // 没有 app_store_url：既不用 download_url，也不向后端换签名下载地址，只提示去 App Store。
        let api = UpdateSettingsAPI(
            result: .success(version(mandatory: true, appStoreURL: nil, downloadURL: "https://cdn.example.test/app.ipa")),
            signedURL: "https://cos.example.test/signed"
        )
        let controller = AppUpdateController(api: api, currentVersion: "1.0.0", distribution: .appStore)

        await controller.check()

        XCTAssertNil(controller.updateURL)
        XCTAssertTrue(controller.needsAppStoreHint)
        // 强制更新仍然拦截，提示去 App Store。
        XCTAssertTrue(controller.isForced)
        let signed = await api.signedRequests
        XCTAssertEqual(signed, [])
    }

    func testAppStoreDistributionRejectsNonStoreSchemes() async {
        let api = UpdateSettingsAPI(result: .success(version(appStoreURL: "http://example.test/app.ipa")))
        let controller = AppUpdateController(api: api, currentVersion: "1.0.0", distribution: .appStore)
        await controller.check()
        XCTAssertNil(controller.updateURL)
        XCTAssertTrue(controller.needsAppStoreHint)

        let itms = UpdateSettingsAPI(result: .success(version(appStoreURL: "itms-apps://apps.apple.com/app/id1")))
        let other = AppUpdateController(api: itms, currentVersion: "1.0.0", distribution: .appStore)
        await other.check()
        XCTAssertEqual(other.updateURL?.scheme, "itms-apps")
    }

    func testDirectDistributionDoesNotShowAppStoreHint() async {
        let api = UpdateSettingsAPI(
            result: .success(version(appStoreURL: nil, downloadURL: nil)),
            signedError: NetworkFailure(kind: .server, message: "no link")
        )
        let controller = AppUpdateController(api: api, currentVersion: "1.0.0")
        await controller.check()
        XCTAssertNil(controller.updateURL)
        XCTAssertFalse(controller.needsAppStoreHint)
        XCTAssertEqual(controller.distribution, .direct)
    }

    func testCheckIfDueThrottlesUnlessForced() async {
        let clock = MutableClock()
        let api = UpdateSettingsAPI(result: .success(VersionCheckResult(hasUpdate: false)))
        let controller = AppUpdateController(
            api: api, currentVersion: "1.0.0", checkInterval: 100, clock: { clock.now }
        )

        await controller.checkIfDue()
        await controller.checkIfDue()
        var count = await api.checkedVersions.count
        XCTAssertEqual(count, 1)

        clock.advance(101)
        await controller.checkIfDue()
        count = await api.checkedVersions.count
        XCTAssertEqual(count, 2)

        // 强制更新状态下每次回前台都重新检查（用户可能刚更新完）。
        await api.setResult(.success(version(mandatory: true)))
        clock.advance(101)
        await controller.checkIfDue()
        XCTAssertTrue(controller.isForced)
        await controller.checkIfDue()
        count = await api.checkedVersions.count
        XCTAssertEqual(count, 4)
    }
}

private final class MutableClock: @unchecked Sendable {
    private let lock = NSLock()
    private var value = Date(timeIntervalSince1970: 1_800_000_000)
    var now: Date { lock.lock(); defer { lock.unlock() }; return value }
    func advance(_ seconds: TimeInterval) { lock.lock(); value = value.addingTimeInterval(seconds); lock.unlock() }
}

private actor UpdateSettingsAPI: SettingsAPIService {
    private var result: Result<VersionCheckResult, Error>
    private let signedURL: String
    private let signedError: Error?
    private(set) var checkedVersions: [String] = []
    private(set) var signedRequests: [String] = []

    init(result: Result<VersionCheckResult, Error>, signedURL: String = "https://example.test/x", signedError: Error? = nil) {
        self.result = result
        self.signedURL = signedURL
        self.signedError = signedError
    }

    func setResult(_ result: Result<VersionCheckResult, Error>) { self.result = result }

    func checkLatestVersion(currentVersion: String, channel: String) async throws -> VersionCheckResult {
        checkedVersions.append(currentVersion)
        return try result.get()
    }

    func fetchVersionDownloadURL(id: String, expiresInSeconds: Int) async throws -> String {
        signedRequests.append(id)
        if let signedError { throw signedError }
        return signedURL
    }

    func fetchGeneralSettings() async throws -> GeneralSettings { GeneralSettings(appName: "Chatly") }
    func fetchAppName() async throws -> String { "Chatly" }
    func fetchDocument(_ kind: SettingsDocumentKind) async throws -> DocumentContent { DocumentContent(title: "", content: "") }
    func submitFeedback(token: String, content: String, contact: String?) async throws -> SubmitFeedbackResponse {
        SubmitFeedbackResponse(success: true, message: "")
    }
}

// MARK: - 通知权限 / 偏好

@MainActor
final class MineNotificationTests: XCTestCase {
    private let now = Date(timeIntervalSince1970: 1_800_000_000)
    private let day: TimeInterval = 24 * 60 * 60

    func testPolicyNeverPromptedRequestsWhenUndeterminedAndGuidesWhenDenied() {
        XCTAssertEqual(
            NotificationPromptPolicy.decide(
                status: .notDetermined, appNotificationsEnabled: true,
                record: NotificationPromptRecord(), now: now, version: 5
            ),
            .requestSystemPermission
        )
        XCTAssertEqual(
            NotificationPromptPolicy.decide(
                status: .denied, appNotificationsEnabled: true,
                record: NotificationPromptRecord(), now: now, version: 5
            ),
            .showSettingsGuide
        )
    }

    func testPolicyStaysQuietWhenAuthorizedOrDisabledInApp() {
        for status in [NotificationAuthorizationStatus.authorized] {
            XCTAssertEqual(
                NotificationPromptPolicy.decide(
                    status: status, appNotificationsEnabled: true,
                    record: NotificationPromptRecord(), now: now, version: 1
                ),
                .none
            )
        }
        XCTAssertEqual(
            NotificationPromptPolicy.decide(
                status: .denied, appNotificationsEnabled: false,
                record: NotificationPromptRecord(), now: now, version: 1
            ),
            .none
        )
    }

    func testPolicyCooldownVersionBumpAndClockRollback() {
        let record = NotificationPromptRecord(lastPromptAt: now.addingTimeInterval(-3 * day), lastPromptVersion: 5)
        // 冷却内、同版本：不打扰。
        XCTAssertEqual(
            NotificationPromptPolicy.decide(status: .denied, appNotificationsEnabled: true, record: record, now: now, version: 5),
            .none
        )
        // 版本升级：再次引导。
        XCTAssertEqual(
            NotificationPromptPolicy.decide(status: .denied, appNotificationsEnabled: true, record: record, now: now, version: 6),
            .showSettingsGuide
        )
        // 满 7 天：再次引导。
        let old = NotificationPromptRecord(lastPromptAt: now.addingTimeInterval(-7 * day), lastPromptVersion: 5)
        XCTAssertEqual(
            NotificationPromptPolicy.decide(status: .denied, appNotificationsEnabled: true, record: old, now: now, version: 5),
            .showSettingsGuide
        )
        // 系统时钟回拨（now < last）视为仍在冷却。
        let future = NotificationPromptRecord(lastPromptAt: now.addingTimeInterval(day), lastPromptVersion: 5)
        XCTAssertEqual(
            NotificationPromptPolicy.decide(status: .denied, appNotificationsEnabled: true, record: future, now: now, version: 5),
            .none
        )
    }

    func testPromptControllerRequestsOnFirstRunAndRecordsIt() async {
        let fixedNow = now
        let access = FakeNotificationAccess(status: .notDetermined)
        let store = MemoryPromptStore()
        let controller = NotificationPromptController(
            access: access, preferences: MemoryPrefs(), store: store, version: 3, clock: { fixedNow }
        )

        let decision = await controller.evaluateOnce()

        XCTAssertEqual(decision, .requestSystemPermission)
        XCTAssertEqual(access.requestCount, 1)
        XCTAssertFalse(controller.guideVisible)
        XCTAssertEqual(store.record, NotificationPromptRecord(lastPromptAt: fixedNow, lastPromptVersion: 3))
        // 每个控制器实例最多判定一次。
        let again = await controller.evaluateOnce()
        XCTAssertEqual(again, .none)
        XCTAssertEqual(access.requestCount, 1)
    }

    func testPromptControllerShowsGuideWhenDeniedAndOpensSettingsOnConfirm() async {
        let fixedNow = now
        let access = FakeNotificationAccess(status: .denied)
        let controller = NotificationPromptController(
            access: access, preferences: MemoryPrefs(), store: MemoryPromptStore(), version: 3, clock: { fixedNow }
        )

        await controller.evaluateOnce()
        XCTAssertTrue(controller.guideVisible)
        XCTAssertEqual(access.requestCount, 0)

        controller.confirmGuide()
        XCTAssertFalse(controller.guideVisible)
        XCTAssertEqual(access.openSettingsCount, 1)
    }

    func testPromptControllerSkipsWhenAppNotificationsDisabled() async {
        let fixedNow = now
        let access = FakeNotificationAccess(status: .denied)
        let prefs = MemoryPrefs(notifications: NotificationPreferences(enabled: false))
        let store = MemoryPromptStore()
        let controller = NotificationPromptController(
            access: access, preferences: prefs, store: store, version: 3, clock: { fixedNow }
        )

        let decision = await controller.evaluateOnce()

        XCTAssertEqual(decision, .none)
        XCTAssertFalse(controller.guideVisible)
        XCTAssertNil(store.record.lastPromptAt)
    }

    func testSettingsToggleOnRequiresSystemPermission() async {
        let access = FakeNotificationAccess(status: .notDetermined, grantOnRequest: true)
        let prefs = MinePreferencesController(store: MemoryPrefs(notifications: NotificationPreferences(enabled: false)))
        let controller = NotificationSettingsController(access: access, preferences: prefs)
        await controller.refreshStatus()

        await controller.toggleNotifications()

        XCTAssertEqual(access.requestCount, 1)
        XCTAssertTrue(prefs.notifications.enabled)
        XCTAssertEqual(controller.status, .authorized)
    }

    func testSettingsToggleOnStaysOffWhenPermissionDenied() async {
        let access = FakeNotificationAccess(status: .notDetermined, grantOnRequest: false)
        let prefs = MinePreferencesController(store: MemoryPrefs(notifications: NotificationPreferences(enabled: false)))
        let controller = NotificationSettingsController(access: access, preferences: prefs)
        await controller.refreshStatus()

        await controller.toggleNotifications()

        XCTAssertFalse(prefs.notifications.enabled)
        XCTAssertEqual(controller.status, .denied)
    }

    func testSettingsDeniedStatusOpensSystemSettings() async {
        let access = FakeNotificationAccess(status: .denied)
        let prefs = MinePreferencesController(store: MemoryPrefs(notifications: NotificationPreferences(enabled: false)))
        let controller = NotificationSettingsController(access: access, preferences: prefs)
        await controller.refreshStatus()

        await controller.toggleNotifications()
        XCTAssertEqual(access.openSettingsCount, 1)
        XCTAssertFalse(prefs.notifications.enabled)

        await controller.requestOrOpenSettings()
        XCTAssertEqual(access.openSettingsCount, 2)
    }

    func testSettingsToggleOffIsImmediate() async {
        let access = FakeNotificationAccess(status: .authorized)
        let prefs = MinePreferencesController(store: MemoryPrefs())
        let controller = NotificationSettingsController(access: access, preferences: prefs)
        await controller.refreshStatus()

        await controller.toggleNotifications()

        XCTAssertFalse(prefs.notifications.enabled)
        XCTAssertEqual(access.requestCount, 0)
    }

    func testUserDefaultsPreferencesDefaultsAndRoundTrip() {
        let suite = UserDefaults.testSuiteName("redcode.test.")
        let defaults = UserDefaults(suiteName: suite)!
        defer { UserDefaults.removeTestSuite(suite) }
        let store = UserDefaultsMinePreferencesStore(defaults: defaults)

        // 默认值与 Android 一致：通知全开、已读回执/输入状态开、自动下载关。
        XCTAssertEqual(store.loadNotifications(), NotificationPreferences())
        XCTAssertEqual(store.loadPrivacy(), PrivacyPreferences(readReceipt: true, typingStatus: true, autoDownloadMedia: false))

        store.saveNotifications(NotificationPreferences(enabled: false, mentions: false, summaries: true, fileAlerts: false))
        store.savePrivacy(PrivacyPreferences(readReceipt: false, typingStatus: false, autoDownloadMedia: true))

        XCTAssertEqual(store.loadNotifications(), NotificationPreferences(enabled: false, mentions: false, summaries: true, fileAlerts: false))
        XCTAssertEqual(store.loadPrivacy(), PrivacyPreferences(readReceipt: false, typingStatus: false, autoDownloadMedia: true))
    }

    func testPreferencesControllerPersistsEveryChange() {
        let backing = MemoryPrefs()
        let controller = MinePreferencesController(store: backing)
        controller.updateNotifications { $0.mentions = false }
        controller.updatePrivacy { $0.autoDownloadMedia = true }
        XCTAssertFalse(backing.notifications.mentions)
        XCTAssertTrue(backing.privacy.autoDownloadMedia)
        XCTAssertFalse(controller.notifications.mentions)
    }

    func testPushControllerHonoursAppNotificationSwitchAndSummaries() async throws {
        let scheduler = RecordingScheduler()
        let authStore = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        let auth = AuthController(api: NoopAuthAPI(), sessionStore: authStore)
        let identitySuite = UserDefaults.testSuiteName("redcode.test.")
        let identityDefaults = try XCTUnwrap(UserDefaults(suiteName: identitySuite))
        defer { UserDefaults.removeTestSuite(identitySuite) }
        let prefs = MemoryPrefs(notifications: NotificationPreferences(enabled: false))
        let controller = PushController(
            authController: auth,
            api: NoopPushAPI(),
            identityStore: UserDefaultsPushDeviceIdentityStore(defaults: identityDefaults),
            localNotifications: scheduler,
            preferences: prefs
        )
        controller.updateAppActiveState(false)
        let message = ChatMessage(
            id: "m1", roomID: "r1", senderID: "other", senderName: "Alice", content: "secret body",
            timestamp: Date(timeIntervalSince1970: 1_000)
        )

        await controller.maybeShowChatMessage(message, chat: nil)
        XCTAssertTrue(scheduler.bodies.isEmpty)

        prefs.notifications = NotificationPreferences(enabled: true, summaries: false)
        await controller.maybeShowChatMessage(message, chat: nil)
        XCTAssertEqual(scheduler.bodies, [PushController.hiddenPreviewText])

        prefs.notifications = NotificationPreferences(enabled: true, summaries: true)
        await controller.maybeShowChatMessage(message, chat: nil)
        XCTAssertEqual(scheduler.bodies.last, "secret body")
    }
}

// MARK: - Fakes

@MainActor
private final class FakeNotificationAccess: NotificationPermissionAccessing {
    var status: NotificationAuthorizationStatus
    let grantOnRequest: Bool
    private(set) var requestCount = 0
    private(set) var openSettingsCount = 0

    init(status: NotificationAuthorizationStatus, grantOnRequest: Bool = true) {
        self.status = status
        self.grantOnRequest = grantOnRequest
    }

    func currentStatus() async -> NotificationAuthorizationStatus { status }

    func requestAuthorization() async -> Bool {
        requestCount += 1
        status = grantOnRequest ? .authorized : .denied
        return grantOnRequest
    }

    func openSystemSettings() { openSettingsCount += 1 }
}

private final class MemoryPromptStore: NotificationPromptStore, @unchecked Sendable {
    var record = NotificationPromptRecord()
    func read() -> NotificationPromptRecord { record }
    func write(_ record: NotificationPromptRecord) { self.record = record }
}

private final class MemoryPrefs: MinePreferencesStore, @unchecked Sendable {
    var notifications: NotificationPreferences
    var privacy: PrivacyPreferences

    init(notifications: NotificationPreferences = NotificationPreferences(), privacy: PrivacyPreferences = PrivacyPreferences()) {
        self.notifications = notifications
        self.privacy = privacy
    }

    func loadNotifications() -> NotificationPreferences { notifications }
    func saveNotifications(_ value: NotificationPreferences) { notifications = value }
    func loadPrivacy() -> PrivacyPreferences { privacy }
    func savePrivacy(_ value: PrivacyPreferences) { privacy = value }
}

@MainActor
private final class RecordingScheduler: LocalNotificationScheduling {
    private(set) var bodies: [String] = []
    func requestAuthorization() async throws -> Bool { true }
    func scheduleChatNotification(identifier: String, title: String, body: String, payload: PushNotificationPayload) async throws {
        bodies.append(body)
    }
    func clearDeliveredNotifications() async {}
}

private actor NoopAuthAPI: AuthAPIService {
    func register(username: String, password: String, nickname: String?) async throws -> AuthUser { AuthUser(id: "u", username: username) }
    func login(username: String, password: String) async throws -> AuthSession { AuthSession(token: "t", user: AuthUser(id: "me", username: username)) }
    func currentUser(token: String) async throws -> AuthUser { AuthUser(id: "me", username: "me") }
    func refresh(refreshToken: String) async throws -> AuthSession { AuthSession(token: "t", user: AuthUser(id: "me", username: "me")) }
    func updateProfile(token: String, nickname: String?, avatarURL: String?, avatarObjectKey: String?) async throws -> AuthUser { AuthUser(id: "me", username: "me") }
    func changePassword(token: String, oldPassword: String, newPassword: String) async throws {}
    func resetPasswordWithSMS(token: String, phone: String, code: String, newPassword: String) async throws -> ResetPasswordWithSMSResponse {
        ResetPasswordWithSMSResponse(success: true, message: "")
    }
}

private struct NoopPushAPI: PushAPIService {
    func registerDevice(token: String, deviceID: String, deviceToken: String, platform: String, channel: String) async throws -> RegisterPushDeviceResponse {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func unregisterDevice(token: String, deviceID: String) async throws -> UnregisterPushDeviceResponse {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
}

// MARK: - 文案表

final class MineLocalizationTests: XCTestCase {
    private func keys(_ language: AppLanguage, table: String) throws -> [String: String] {
        let bundle = try XCTUnwrap(RedCodeL10n.bundle(for: language))
        let url = try XCTUnwrap(bundle.url(forResource: table, withExtension: "strings"))
        return try XCTUnwrap(NSDictionary(contentsOf: url) as? [String: String])
    }

    func testMineTableHasSameKeysInZhEnAndEs() throws {
        let zh = try keys(.simplifiedChinese, table: "L10nMine")
        let en = try keys(.english, table: "L10nMine")
        let es = try keys(.spanish, table: "L10nMine")
        XCTAssertFalse(zh.isEmpty)
        XCTAssertEqual(Set(zh.keys), Set(en.keys))
        XCTAssertEqual(Set(zh.keys), Set(es.keys))
        // 占位符个数一致，避免 format 崩溃。
        for key in zh.keys {
            let counts = [zh[key]!, en[key]!, es[key]!].map { $0.components(separatedBy: "%").count - 1 }
            XCTAssertEqual(Set(counts).count, 1, "placeholder mismatch: \(key)")
        }
    }

    func testSpanishHasLocalizableKeysToo() throws {
        let en = try keys(.english, table: "Localizable")
        let es = try keys(.spanish, table: "Localizable")
        XCTAssertEqual(Set(en.keys), Set(es.keys))
    }

    func testDefaultLanguageResolvesSpanishAndNeverChinese() {
        RedCodeL10n.override = nil
        defer { RedCodeL10n.override = nil }
        XCTAssertEqual(RedCodeL10n.string("mine_done", language: .spanish), "Listo")
        XCTAssertEqual(RedCodeL10n.string("mine_done", language: .english), "Done")
        XCTAssertEqual(RedCodeL10n.string("mine_done", language: .simplifiedChinese), "完成")
        // 日语资源已提供：命中本语言，不回落英语。
        XCTAssertNotEqual(RedCodeL10n.string("mine_done", language: .japanese), "Done")
        XCTAssertNotEqual(AppLanguage.default, .simplifiedChinese)
    }
}
