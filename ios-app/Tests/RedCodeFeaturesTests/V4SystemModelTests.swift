import Foundation
import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 011 T031 系统页纯逻辑：登录 / 注册表单校验与错误归类、强制更新判定（与 T009 一致）、权限状态映射、
/// 空 / 错 / 加载态选择、扫码页状态、手机号提示。
@MainActor
final class V4SystemModelTests: XCTestCase {
    override func setUp() async throws {
        RedCodeL10n.override = .spanish
    }

    override func tearDown() async throws {
        RedCodeL10n.override = nil
    }

    // MARK: 登录 / 注册

    private func makeModel(api: SystemAuthAPI = SystemAuthAPI(), accepted: Bool = true) -> AuthEntryModel {
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        let auth = AuthController(api: api, sessionStore: store)
        return AuthEntryModel(authController: auth, termsStore: SystemTermsStore(accepted: accepted))
    }

    func testPhoneValidationErrorBelongsToAccountField() async {
        let model = makeModel()
        model.applyAccountPhoneRule(AccountPhoneRule(countryCode: "52", localLength: 10))
        model.updatePhoneLocalNumber("55 1234")
        model.password = "secret1"
        await model.submit()
        XCTAssertEqual(model.errorKind, .validation(.account))
        XCTAssertEqual(model.errorField, .account)
        XCTAssertEqual(model.errorMessage, RedCodeL10n.format("auth_phone_length_hint", 10))
    }

    func testRegisterValidationErrorsMapToTheirFields() async {
        let model = makeModel()
        model.toggleMode()
        model.accountName = "bear"
        model.nickname = String(repeating: "n", count: AuthEntryModel.maxNicknameLength + 1)
        model.password = "secret1"
        model.passwordConfirmation = "secret1"
        await model.submit()
        XCTAssertEqual(model.errorField, .nickname)

        model.nickname = "Bear"
        model.password = "123"
        model.passwordConfirmation = "123"
        await model.submit()
        XCTAssertEqual(model.errorField, .password)
        XCTAssertEqual(model.errorMessage, RedCodeL10n.string("mine_auth_password_too_short"))

        model.password = "secret1"
        model.passwordConfirmation = "secret2"
        await model.submit()
        XCTAssertEqual(model.errorField, .confirmation)
        XCTAssertEqual(model.errorMessage, RedCodeL10n.string("mine_auth_password_mismatch"))

        // 改输入清错：类别与文案一起清空。
        model.clearError()
        XCTAssertNil(model.errorKind)
        XCTAssertNil(model.errorField)
    }

    func testRequestFailuresShowBannerNotField() async {
        let wrong = makeModel(api: SystemAuthAPI(loginError: NetworkFailure.http(statusCode: 401, message: "用户名或密码错误", serverCode: 40004)))
        wrong.accountName = "bear"
        wrong.password = "secret1"
        await wrong.submit()
        XCTAssertEqual(wrong.errorKind, .credentials)
        XCTAssertNil(wrong.errorField, "请求失败显示在顶部提示条，不落到字段")
        XCTAssertEqual(wrong.errorMessage, RedCodeL10n.string("v4_auth_wrong_credentials"), "登录 401 是账号或密码错误，不是会话过期")

        let offline = makeModel(api: SystemAuthAPI(loginError: NetworkFailure(kind: .offline, message: "offline")))
        offline.accountName = "bear"
        offline.password = "secret1"
        await offline.submit()
        XCTAssertEqual(offline.errorKind, .network)
        XCTAssertEqual(offline.errorMessage, RedCodeL10n.string("network_unstable"))
    }

    func testTermsPromptDoesNotSetErrorOrCallAPI() async {
        let api = SystemAuthAPI()
        let model = makeModel(api: api, accepted: false)
        model.accountName = "bear"
        model.password = "secret1"
        await model.submit()
        XCTAssertTrue(model.showTermsPrompt)
        XCTAssertNil(model.errorKind)
        let count = await api.loginCount
        XCTAssertEqual(count, 0)
        // “同意并继续”：勾选后再提交会发请求。
        model.setAcceptedTerms(true)
        await model.submit()
        let after = await api.loginCount
        XCTAssertEqual(after, 1)
    }

    func testAuthErrorClassification() {
        XCTAssertEqual(AuthErrorKind.classify(NetworkFailure(kind: .offline, message: "")), .network)
        XCTAssertEqual(AuthErrorKind.classify(NetworkFailure(kind: .timeout, message: "")), .network)
        XCTAssertEqual(AuthErrorKind.classify(URLError(.notConnectedToInternet)), .network)
        XCTAssertEqual(AuthErrorKind.classify(NetworkFailure.http(statusCode: 401, message: "")), .credentials)
        XCTAssertEqual(AuthErrorKind.classify(NetworkFailure.http(statusCode: 426, message: "")), .upgradeRequired)
        XCTAssertEqual(AuthErrorKind.classify(NetworkFailure.http(statusCode: 400, message: "", serverCode: 42601)), .upgradeRequired)
        XCTAssertEqual(AuthErrorKind.classify(NetworkFailure.http(statusCode: 500, message: "")), .other)
        XCTAssertEqual(AuthErrorKind.classify(RedCodeError.validation("x")), .other)
    }

    func testAuthPageFollowsModelMode() {
        let model = makeModel()
        XCTAssertEqual(V4AuthPage(model: model), .login)
        model.toggleMode()
        XCTAssertEqual(V4AuthPage(model: model), .register)
        model.isResetting = true
        XCTAssertEqual(V4AuthPage(model: model), .reset)
    }

    func testPhoneHintAndCountryRow() {
        let rule = AccountPhoneRule(countryCode: "52", localLength: 10)
        XCTAssertEqual(V4PhoneInputHint.text(localNumber: "", rule: rule), RedCodeL10n.format("v4_auth_phone_local_hint", 10))
        XCTAssertEqual(V4PhoneInputHint.text(localNumber: "551234", rule: rule), RedCodeL10n.format("v4_auth_phone_remaining", 4))
        XCTAssertEqual(V4PhoneInputHint.text(localNumber: "5512345678", rule: rule), RedCodeL10n.format("v4_auth_phone_saved_as", "525512345678"))
        let mexico = V4AuthCountry.name(dialCode: "52", language: .spanish)
        XCTAssertEqual(mexico?.hasPrefix("🇲🇽"), true)
        XCTAssertEqual(mexico?.contains("México"), true)
        XCTAssertNil(V4AuthCountry.name(dialCode: "999"))
    }

    // MARK: 强制更新判定

    private func info(build: Int, mandatory: Bool) -> AppVersionInfo {
        AppVersionInfo(
            id: "v\(build)", platform: "ios", version: "4.1.\(build)", buildNumber: build, channel: "stable",
            downloadKey: "k", appStoreURL: "https://apps.apple.com/app/id1", mandatory: mandatory
        )
    }

    func testUpdateGateRules() {
        let optional = info(build: 20, mandatory: false)
        let mandatory = info(build: 21, mandatory: true)
        XCTAssertEqual(AppUpdateGate.evaluate(state: .upToDate, serverRequiresUpgrade: false, dismissedBuild: nil), .none)
        XCTAssertEqual(AppUpdateGate.evaluate(state: .available(optional, url: nil), serverRequiresUpgrade: false, dismissedBuild: nil), .optional(optional))
        XCTAssertEqual(AppUpdateGate.evaluate(state: .available(optional, url: nil), serverRequiresUpgrade: false, dismissedBuild: 20), .none)
        // 服务端按构建号累积判断，结果直接写在 `mandatory`（FR-061）：客户端照此强制，“稍后”记录无效。
        XCTAssertEqual(AppUpdateGate.evaluate(state: .available(mandatory, url: nil), serverRequiresUpgrade: false, dismissedBuild: 21), .forced(mandatory, .mandatory))
        // 426 / 42601（min_supported_build，FR-052）优先：即使版本检查说可选也强制；没有版本信息也强制。
        XCTAssertEqual(AppUpdateGate.evaluate(state: .available(optional, url: nil), serverRequiresUpgrade: true, dismissedBuild: 20), .forced(optional, .unsupportedBuild))
        XCTAssertEqual(AppUpdateGate.evaluate(state: .failed, serverRequiresUpgrade: true, dismissedBuild: nil), .forced(nil, .unsupportedBuild))
    }

    func testUpgradeSignalForcesUpdateUntilRecheckFindsNothing() async throws {
        let signal = ClientUpgradeSignal()
        let api = GateSettingsAPI(result: VersionCheckResult(hasUpdate: true, currentVersion: "4.0.0", latest: info(build: 30, mandatory: false)))
        let controller = AppUpdateController(api: api, currentVersion: "4.0.0", upgradeSignal: signal)
        XCTAssertEqual(controller.gate, .none)

        signal.raise()
        try await waitUntil { controller.serverRequiresUpgrade }
        XCTAssertTrue(controller.isForced)
        // 收到 426 后自动检查一次以拿到更新链接；可选版本也按强制显示，且不能“稍后”。
        try await waitUntil { controller.updateURL != nil }
        XCTAssertEqual(controller.gate, .forced(info(build: 30, mandatory: false), .unsupportedBuild))
        controller.dismiss()
        XCTAssertTrue(controller.isForced)
        XCTAssertFalse(controller.showsBanner)

        // 重新检查确认没有可更新的版本：解除阻断并清掉信号（下一次 426 会再次触发）。
        await api.setResult(VersionCheckResult(hasUpdate: false, currentVersion: "4.0.0", latest: nil))
        await controller.check()
        XCTAssertFalse(controller.isForced)
        XCTAssertFalse(signal.isRaised)
    }

    func testSignalRaisedBeforeControllerStartsForced() {
        let signal = ClientUpgradeSignal()
        signal.raise()
        let controller = AppUpdateController(
            api: GateSettingsAPI(result: VersionCheckResult(hasUpdate: false)),
            currentVersion: "4.0.0",
            upgradeSignal: signal
        )
        XCTAssertTrue(controller.isForced)
    }

    func testForcedBodyAndNotes() {
        XCTAssertEqual(V4UpdateCopy.forcedBody(currentVersion: "4.0.0", target: info(build: 3, mandatory: true)), RedCodeL10n.format("v4_update_forced_body", "4.0.0", "4.1.3"))
        XCTAssertEqual(V4UpdateCopy.forcedBody(currentVersion: "4.0.0", target: nil), RedCodeL10n.string("update_forced_body"))
        XCTAssertEqual(V4UpdateCopy.noteLines("- Uno\n\n• Dos\n  Tres  \n"), ["Uno", "Dos", "Tres"])
        XCTAssertEqual(V4UpdateCopy.noteLines(nil), [])
    }

    // MARK: 权限

    func testPermissionStateMapping() {
        XCTAssertEqual(V4PermissionState(NotificationAuthorizationStatus.notDetermined), .notDetermined)
        XCTAssertEqual(V4PermissionState(NotificationAuthorizationStatus.denied), .denied)
        XCTAssertEqual(V4PermissionState(NotificationAuthorizationStatus.authorized), .authorized)
        XCTAssertEqual(V4PermissionState(MicrophonePermissionStatus.undetermined), .notDetermined)
        XCTAssertEqual(V4PermissionState(MicrophonePermissionStatus.denied), .denied)
        XCTAssertEqual(V4PermissionState(MicrophonePermissionStatus.granted), .authorized)
        // AVAuthorizationStatus / PHAuthorizationStatus 原始值：0 未决定、1 受限、2 拒绝、3 允许、4 部分允许。
        XCTAssertEqual(V4PermissionState(systemAuthorizationRawValue: 0), .notDetermined)
        XCTAssertEqual(V4PermissionState(systemAuthorizationRawValue: 1), .denied)
        XCTAssertEqual(V4PermissionState(systemAuthorizationRawValue: 2), .denied)
        XCTAssertEqual(V4PermissionState(systemAuthorizationRawValue: 3), .authorized)
        XCTAssertEqual(V4PermissionState(systemAuthorizationRawValue: 4), .authorized)
    }

    func testPermissionGuideContentPerState() throws {
        for kind in V4PermissionKind.allCases {
            XCTAssertNil(V4PermissionGuide.make(kind: kind, state: .authorized), "已允许不显示引导")
            let request = try XCTUnwrap(V4PermissionGuide.make(kind: kind, state: .notDetermined))
            XCTAssertEqual(request.action, .request)
            XCTAssertFalse(request.blocked)
            let blocked = try XCTUnwrap(V4PermissionGuide.make(kind: kind, state: .denied))
            XCTAssertEqual(blocked.action, .openSettings)
            XCTAssertTrue(blocked.blocked)
            XCTAssertEqual(blocked.stepKeys.count, 3)
            for guide in [request, blocked] {
                for key in [guide.titleKey, guide.bodyKey, guide.actionKey] + guide.stepKeys {
                    XCTAssertNotEqual(RedCodeL10n.string(key), key, "\(kind) 缺文案 \(key)")
                }
            }
        }
    }

    // MARK: 空 / 错 / 加载态

    func testContentPhaseSelection() {
        XCTAssertEqual(V4ContentPhase.resolve(isLoading: false, hasLoaded: false, errorMessage: nil, isEmpty: true), .loading, "首次进入未发请求先显示加载，不闪空态")
        XCTAssertEqual(V4ContentPhase.resolve(isLoading: true, hasLoaded: true, errorMessage: "x", isEmpty: true), .loading)
        XCTAssertEqual(V4ContentPhase.resolve(isLoading: false, hasLoaded: true, errorMessage: "Sin red", isEmpty: true), .error("Sin red"))
        XCTAssertEqual(V4ContentPhase.resolve(isLoading: false, hasLoaded: true, errorMessage: "", isEmpty: true), .empty)
        XCTAssertEqual(V4ContentPhase.resolve(isLoading: false, hasLoaded: true, errorMessage: nil, isEmpty: true), .empty)
        XCTAssertEqual(V4ContentPhase.resolve(isLoading: true, hasLoaded: true, errorMessage: "x", isEmpty: false), .content, "已有内容时刷新失败不换成错误页")
    }

    // MARK: 扫码

    func testScanStageResolution() {
        XCTAssertEqual(V4ScanStage.resolve(phase: .scanning, isRecognizing: false, cameraAvailable: true, cameraUndetermined: false), .scanning)
        XCTAssertEqual(V4ScanStage.resolve(phase: .scanning, isRecognizing: true, cameraAvailable: true, cameraUndetermined: false), .recognizing)
        XCTAssertEqual(V4ScanStage.resolve(phase: .scanning, isRecognizing: false, cameraAvailable: false, cameraUndetermined: true), .cameraDenied(undetermined: true))
        XCTAssertEqual(V4ScanStage.resolve(phase: .scanning, isRecognizing: false, cameraAvailable: false, cameraUndetermined: false), .cameraDenied(undetermined: false))
        XCTAssertEqual(V4ScanStage.resolve(phase: .recognized(.group(code: "abc")), isRecognizing: false, cameraAvailable: true, cameraUndetermined: false), .recognized)
        XCTAssertEqual(
            V4ScanStage.resolve(phase: .notRecognized(.invalidQr), isRecognizing: false, cameraAvailable: true, cameraUndetermined: false),
            .failed(titleKey: "qr_not_recognized", messageKey: "scan_error_invalid_qr")
        )
        // 从相册识别时相机不可用也显示识别结果；相机权限失败走权限提示卡。
        XCTAssertEqual(
            V4ScanStage.resolve(phase: .notRecognized(.cameraPermissionRequired), isRecognizing: false, cameraAvailable: false, cameraUndetermined: false),
            .cameraDenied(undetermined: false)
        )
    }

    // MARK: 转圈角度

    func testSpinnerRotationDegrees() {
        XCTAssertEqual(V4Spinner.rotationDegrees(at: 0), 0, accuracy: 0.001)
        XCTAssertEqual(V4Spinner.rotationDegrees(at: 0.225), 90, accuracy: 0.001)
        XCTAssertEqual(V4Spinner.rotationDegrees(at: 0.45), 180, accuracy: 0.001)
        XCTAssertEqual(V4Spinner.rotationDegrees(at: 0.9), 0, accuracy: 0.001)
        XCTAssertEqual(V4Spinner.rotationDegrees(at: 1.125), 90, accuracy: 0.001)
        XCTAssertEqual(V4Spinner.rotationDegrees(at: -0.225), 270, accuracy: 0.001)
        XCTAssertEqual(V4Spinner.rotationDegrees(at: 0.3, period: 0), 0, accuracy: 0.001)
    }

    private func waitUntil(timeout: TimeInterval = 2, _ condition: @MainActor () -> Bool) async throws {
        let deadline = Date().addingTimeInterval(timeout)
        while !condition() {
            if Date() > deadline { XCTFail("等待超时"); return }
            try await Task.sleep(nanoseconds: 10_000_000)
        }
    }
}

// MARK: - 测试替身

private final class SystemTermsStore: TermsAcceptanceStore, @unchecked Sendable {
    var hasAcceptedTerms: Bool
    init(accepted: Bool) { hasAcceptedTerms = accepted }
}

actor SystemAuthAPI: AuthAPIService {
    let loginError: Error?
    private(set) var loginCount = 0

    init(loginError: Error? = nil) { self.loginError = loginError }

    func register(username: String, password: String, nickname: String?) async throws -> AuthUser {
        AuthUser(id: "u1", username: username, nickname: nickname)
    }

    func login(username: String, password: String) async throws -> AuthSession {
        loginCount += 1
        if let loginError { throw loginError }
        return AuthSession(token: "tok", user: AuthUser(id: "u1", username: username))
    }

    func currentUser(token: String) async throws -> AuthUser { AuthUser(id: "u1", username: "bear") }
    func refresh(refreshToken: String) async throws -> AuthSession { AuthSession(token: "tok", user: AuthUser(id: "u1", username: "bear")) }
    func updateProfile(token: String, nickname: String?, avatarURL: String?, avatarObjectKey: String?) async throws -> AuthUser {
        AuthUser(id: "u1", username: "bear")
    }
    func changePassword(token: String, oldPassword: String, newPassword: String) async throws {}
    func resetPasswordWithSMS(token: String, phone: String, code: String, newPassword: String) async throws -> ResetPasswordWithSMSResponse {
        throw RedCodeError.validation("unsupported")
    }
}

private actor GateSettingsAPI: SettingsAPIService {
    private var result: VersionCheckResult

    init(result: VersionCheckResult) { self.result = result }

    func setResult(_ result: VersionCheckResult) { self.result = result }

    func checkLatestVersion(currentVersion: String, channel: String) async throws -> VersionCheckResult { result }
    func fetchVersionDownloadURL(id: String, expiresInSeconds: Int) async throws -> String { "https://example.test/x" }
    func fetchGeneralSettings() async throws -> GeneralSettings { GeneralSettings(appName: "Chatly") }
    func fetchAppName() async throws -> String { "Chatly" }
    func fetchDocument(_ kind: SettingsDocumentKind) async throws -> DocumentContent { DocumentContent(title: "", content: "") }
    func submitFeedback(token: String, content: String, contact: String?) async throws -> SubmitFeedbackResponse {
        SubmitFeedbackResponse(success: true, message: "")
    }
}
