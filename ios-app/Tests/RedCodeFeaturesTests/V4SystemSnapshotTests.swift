import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// v4 系统页快照（011 T031，不启动 Simulator）：启动、登录 / 注册 / 找回、可选 / 强制更新、权限引导、扫码、
/// 空 / 错 / 加载态，用 `ImageRenderer` 在 macOS 宿主渲染成 PNG。
///
/// - 默认输出到临时目录，只校验能渲染与几个关键像素；
/// - `V4_SYSTEM_SNAPSHOT_DIR=<目录>` 时输出 `ios-<场景>-<light|dark>.png`，与原型截图并排对照
///   （原型图由 docs/reviews/assets/2026-11-20-v4-system-ios/capture-prototype.mjs 生成）。
///
/// 登录 / 注册用真实的 `AuthEntryModel`（假接口驱动出错误状态），更新页用真实的 `redCodeUpdateHost` +
/// `AppUpdateController`（假版本接口 / 升级信号），离屏渲染画不了输入框与 ScrollView，改为静态文字堆叠。
@MainActor
final class V4SystemSnapshotTests: XCTestCase {
    static let size = CGSize(width: 390, height: 844)

    static var outputDirectory: URL {
        if let path = ProcessInfo.processInfo.environment["V4_SYSTEM_SNAPSHOT_DIR"], !path.isEmpty {
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        return FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-system", isDirectory: true)
    }

    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    func testRenderSystemSnapshots() async throws {
        let directory = Self.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let fixtures = try await V4SystemFixtures.make()
        var rendered = 0
        for variant in V4ChatSnapshotTests.variants {
            for scene in V4SystemScene.Scene.allCases {
                let image = try XCTUnwrap(Self.cgImage(scene, fixtures: fixtures, theme: variant.theme), "\(scene.rawValue) 渲染失败")
                XCTAssertEqual(CGFloat(image.width), Self.size.width * V4ChatSnapshotTests.scale)
                let name = "ios-\(scene.rawValue)-\(variant.name).png"
                let url = directory.appendingPathComponent(name)
                let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
                CGImageDestinationAddImage(destination, image, nil)
                XCTAssertTrue(CGImageDestinationFinalize(destination), "写入 \(name) 失败")
                rendered += 1
            }
        }
        XCTAssertEqual(rendered, V4ChatSnapshotTests.variants.count * V4SystemScene.Scene.allCases.count)
    }

    /// 登录页深浅色跟随主题；扫码页不论主题都是黑底。
    func testThemeAndScanBackground() async throws {
        let fixtures = try await V4SystemFixtures.make()
        let lightLogin = try V4TestPixels(XCTUnwrap(Self.cgImage(.login, fixtures: fixtures, theme: V4Theme(isDark: false), scale: 1)))
        let darkLogin = try V4TestPixels(XCTUnwrap(Self.cgImage(.login, fixtures: fixtures, theme: V4Theme(isDark: true), scale: 1)))
        XCTAssertGreaterThan(lightLogin.luminance(x: 10, y: 400), 0.9)
        XCTAssertLessThan(darkLogin.luminance(x: 10, y: 400), 0.2)
        let lightScan = try V4TestPixels(XCTUnwrap(Self.cgImage(.scanDenied, fixtures: fixtures, theme: V4Theme(isDark: false), scale: 1)))
        XCTAssertLessThan(lightScan.luminance(x: 10, y: 400), 0.1)
    }

    /// 出错时字段描边与提示文字变红：错误态与正常态在密码框区域明显不同。
    func testLoginErrorStatesDifferFromIdle() async throws {
        let fixtures = try await V4SystemFixtures.make()
        let theme = V4Theme(isDark: false)
        let idle = try V4TestPixels(XCTUnwrap(Self.cgImage(.login, fixtures: fixtures, theme: theme, scale: 1)))
        let error = try V4TestPixels(XCTUnwrap(Self.cgImage(.loginError, fixtures: fixtures, theme: theme, scale: 1)))
        XCTAssertGreaterThan(idle.differingPixels(from: error, in: CGRect(x: 0, y: 220, width: 390, height: 300)), 1_000)
    }

    /// 强制更新盖住底层：卡片区域与可选更新弹窗不同。
    func testForcedAndOptionalUpdateDiffer() async throws {
        let fixtures = try await V4SystemFixtures.make()
        let theme = V4Theme(isDark: false)
        let optional = try V4TestPixels(XCTUnwrap(Self.cgImage(.updateOptional, fixtures: fixtures, theme: theme, scale: 1)))
        let forced = try V4TestPixels(XCTUnwrap(Self.cgImage(.updateForced, fixtures: fixtures, theme: theme, scale: 1)))
        XCTAssertGreaterThan(optional.differingPixels(from: forced, in: CGRect(x: 0, y: 500, width: 390, height: 300)), 2_000)
    }

    /// 静态渲染模式下 `V4Spinner` 仍按指定尺寸画出圆弧，不启动动画时间线。
    func testSpinnerStaticRenderingDrawsRing() throws {
        let view = V4Spinner(size: 24)
            .v4Theme(V4Theme(isDark: false))
            .environment(\.v4StaticRendering, true)
        let renderer = ImageRenderer(content: view)
        renderer.scale = 1
        let image = try XCTUnwrap(renderer.cgImage)
        XCTAssertEqual(image.width, 24)
        XCTAssertEqual(image.height, 24)
    }

    static func cgImage(_ scene: V4SystemScene.Scene, fixtures: V4SystemFixtures, theme: V4Theme, scale: CGFloat = V4ChatSnapshotTests.scale) -> CGImage? {
        let view = V4SystemScene(scene: scene, fixtures: fixtures)
            .v4Theme(theme)
            .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
            .environment(\.v4StaticRendering, true)
            .environment(\.locale, Locale(identifier: "es"))
        let renderer = ImageRenderer(content: view)
        renderer.scale = scale
        renderer.isOpaque = true
        return renderer.cgImage
    }
}

// MARK: - 夹具

/// 各场景用到的真实控制器（假接口驱动到目标状态）。
@MainActor
struct V4SystemFixtures {
    let login: AuthEntryModel
    let loginOther: AuthEntryModel
    let loginError: AuthEntryModel
    let loginNetwork: AuthEntryModel
    let register: AuthEntryModel
    let registerError: AuthEntryModel
    let terms: AuthEntryModel
    let optionalUpdate: AppUpdateController
    let forcedUpdate: AppUpdateController
    let unsupportedUpdate: AppUpdateController

    static let rule = AccountPhoneRule(countryCode: "52", localLength: 10)

    static func make() async throws -> V4SystemFixtures {
        func model(_ api: SystemAuthAPI = SystemAuthAPI(), accepted: Bool = true) -> AuthEntryModel {
            let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
            let model = AuthEntryModel(authController: AuthController(api: api, sessionStore: store), termsStore: SnapshotTermsStore(accepted: accepted))
            model.applyAccountPhoneRule(rule)
            return model
        }
        let login = model(accepted: false)
        login.updatePhoneLocalNumber("551234")

        let other = model()
        other.toggleOtherAccountLogin()
        other.accountName = "525512340000"
        other.password = "chatly2026"

        let wrong = model(SystemAuthAPI(loginError: NetworkFailure.http(statusCode: 401, message: "", serverCode: 40004)))
        wrong.updatePhoneLocalNumber("5512340000")
        wrong.password = "chatly2026"
        await wrong.submit()

        let offline = model(SystemAuthAPI(loginError: NetworkFailure(kind: .offline, message: "")))
        offline.updatePhoneLocalNumber("5512340000")
        offline.password = "chatly2026"
        await offline.submit()

        let register = model(accepted: false)
        register.toggleMode()

        let registerError = model()
        registerError.toggleMode()
        registerError.updatePhoneLocalNumber("5512345678")
        registerError.nickname = "Chen"
        registerError.password = "chatly"
        registerError.passwordConfirmation = "chatlx"
        await registerError.submit()

        let terms = model(accepted: false)
        terms.updatePhoneLocalNumber("5512340000")
        terms.password = "chatly2026"
        await terms.submit()

        let notes = "Fondos de chat y temas nuevos\nVista previa de enlaces\nCorrecciones de estabilidad"
        func version(_ mandatory: Bool) -> VersionCheckResult {
            VersionCheckResult(hasUpdate: true, currentVersion: "4.0.0", latest: AppVersionInfo(
                id: "v41", platform: "ios", version: "4.1.0", buildNumber: 410, channel: "stable", downloadKey: "k",
                appStoreURL: "https://apps.apple.com/app/id1", releaseNotes: notes, mandatory: mandatory
            ))
        }
        let optional = AppUpdateController(api: SnapshotSettingsAPI(result: .success(version(false))), currentVersion: "4.0.0")
        await optional.check()
        let forced = AppUpdateController(api: SnapshotSettingsAPI(result: .success(version(true))), currentVersion: "4.0.0")
        await forced.check()
        // 426 之后版本检查也失败：没有版本信息与链接，只能“重新检查”。
        let signal = ClientUpgradeSignal()
        signal.raise()
        let unsupported = AppUpdateController(
            api: SnapshotSettingsAPI(result: .failure(NetworkFailure(kind: .offline, message: ""))),
            currentVersion: "4.0.0",
            upgradeSignal: signal
        )
        await unsupported.check()

        return V4SystemFixtures(
            login: login, loginOther: other, loginError: wrong, loginNetwork: offline,
            register: register, registerError: registerError, terms: terms,
            optionalUpdate: optional, forcedUpdate: forced, unsupportedUpdate: unsupported
        )
    }
}

// MARK: - 场景

struct V4SystemScene: View {
    enum Scene: String, CaseIterable {
        case boot
        case login
        case loginOther = "login-other"
        case loginError = "login-error"
        case loginNetwork = "login-network"
        case loginTerms = "login-terms"
        case register
        case registerError = "register-error"
        case reset
        case updateOptional = "update-optional"
        case updateForced = "update-forced"
        case updateUnsupported = "update-unsupported"
        case permNotify = "perm-notify"
        case permNotifyBlocked = "perm-notify-blocked"
        case permCamera = "perm-camera-blocked"
        case permPhotos = "perm-photos-blocked"
        case permMicrophone = "perm-mic-blocked"
        case scan
        case scanRecognizing = "scan-recognizing"
        case scanDenied = "scan-denied"
        case scanInvalid = "scan-invalid"
        case stateEmpty = "state-empty"
        case stateError = "state-error"
        case stateLoading = "state-loading"
    }

    let scene: Scene
    let fixtures: V4SystemFixtures
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            statusBar.frame(height: V4ContactsSnapshotTests.statusBarHeight)
            content.frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .frame(width: V4SystemSnapshotTests.size.width, height: V4SystemSnapshotTests.size.height)
        .background(background)
    }

    private var isScan: Bool { scene.rawValue.hasPrefix("scan") }

    private var background: Color {
        if isScan { return .black }
        if scene == .reset || scene.rawValue.hasPrefix("state") { return theme.surfaces.grouped }
        return theme.colors.bg
    }

    private var statusBar: Color { background }

    @ViewBuilder
    private var content: some View {
        switch scene {
        case .boot: V4BootView()
        case .login: V4SnapshotLogin(model: fixtures.login)
        case .loginOther: V4SnapshotLogin(model: fixtures.loginOther)
        case .loginError: V4SnapshotLogin(model: fixtures.loginError)
        case .loginNetwork: V4SnapshotLogin(model: fixtures.loginNetwork)
        case .loginTerms:
            ZStack {
                V4SnapshotLogin(model: fixtures.terms)
                V4CenteredOverlay {
                    V4TermsPromptPanel(onBack: {}, onAgree: {}, onTerms: {}, onPrivacy: {})
                }
            }
        case .register: V4SnapshotRegister(model: fixtures.register)
        case .registerError: V4SnapshotRegister(model: fixtures.registerError)
        case .reset: V4ResetPasswordContent(actions: V4AuthActions())
        case .updateOptional: V4SnapshotLogin(model: fixtures.loginOther).redCodeUpdateHost(fixtures.optionalUpdate)
        case .updateForced: V4SnapshotLogin(model: fixtures.loginOther).redCodeUpdateHost(fixtures.forcedUpdate)
        case .updateUnsupported: V4SnapshotLogin(model: fixtures.loginOther).redCodeUpdateHost(fixtures.unsupportedUpdate)
        case .permNotify: guide(.notification, .notDetermined)
        case .permNotifyBlocked: guide(.notification, .denied)
        case .permCamera: guide(.camera, .denied)
        case .permPhotos: guide(.photos, .denied)
        case .permMicrophone: guide(.microphone, .denied)
        case .scan: scan(.scanning)
        case .scanRecognizing: scan(.recognizing)
        case .scanDenied: scan(.cameraDenied(undetermined: false))
        case .scanInvalid: scan(.failed(titleKey: "qr_not_recognized", messageKey: "scan_error_invalid_qr"))
        case .stateEmpty, .stateError, .stateLoading:
            V4SubPage(style: .grouped) {
                V4TopBar(RedCodeL10n.string("v4_gm_logs_title"), style: .grouped, leading: {
                    V4BarButton(.back(count: nil)) {}
                }, trailing: { EmptyView() })
            } content: {
                V4ContentStateView(
                    phase: scene == .stateEmpty ? .empty : (scene == .stateError ? .error(RedCodeL10n.string("network_unstable")) : .loading),
                    loadingText: RedCodeL10n.string("loading"),
                    emptyIcon: "history",
                    emptyTitle: RedCodeL10n.string("group_no_operation_logs"),
                    emptyMessage: RedCodeL10n.string("v4_gm_logs_empty_text"),
                    errorTitle: RedCodeL10n.string("v4_gm_logs_error"),
                    retry: {}
                ) { EmptyView() }
                .frame(maxHeight: .infinity, alignment: .top)
            }
        }
    }

    private func guide(_ kind: V4PermissionKind, _ state: V4PermissionState) -> some View {
        V4PermissionGuidePage(guide: V4PermissionGuide.make(kind: kind, state: state)!, onPrimary: {}, onClose: {})
    }

    private func scan(_ stage: V4ScanStage) -> some View {
        V4ScanContent(stage: stage, torchOn: false, torchEnabled: true, onBack: {}, onAlbum: {}, onTorch: {}, onPrimary: {}) {
            V4ScanPlaceholderCamera()
        }
    }
}

/// 登录 / 注册内容需要 `FocusState` 绑定，用一层壳提供。
private struct V4SnapshotLogin: View {
    @ObservedObject var model: AuthEntryModel
    @FocusState private var focus: AuthFormField?

    var body: some View {
        V4LoginContent(model: model, actions: V4AuthActions(openLanguage: {}, openDiagnostics: {}), focus: $focus, languageName: "Español")
    }
}

private struct V4SnapshotRegister: View {
    @ObservedObject var model: AuthEntryModel
    @FocusState private var focus: AuthFormField?

    var body: some View {
        V4RegisterContent(model: model, actions: V4AuthActions(), focus: $focus)
    }
}

private final class SnapshotTermsStore: TermsAcceptanceStore, @unchecked Sendable {
    var hasAcceptedTerms: Bool
    init(accepted: Bool) { hasAcceptedTerms = accepted }
}

private actor SnapshotSettingsAPI: SettingsAPIService {
    let result: Result<VersionCheckResult, Error>
    init(result: Result<VersionCheckResult, Error>) { self.result = result }
    func checkLatestVersion(currentVersion: String, channel: String) async throws -> VersionCheckResult { try result.get() }
    func fetchVersionDownloadURL(id: String, expiresInSeconds: Int) async throws -> String { "https://example.test/x" }
    func fetchGeneralSettings() async throws -> GeneralSettings { GeneralSettings(appName: "Chatly") }
    func fetchAppName() async throws -> String { "Chatly" }
    func fetchDocument(_ kind: SettingsDocumentKind) async throws -> DocumentContent { DocumentContent(title: "", content: "") }
    func submitFeedback(token: String, content: String, contact: String?) async throws -> SubmitFeedbackResponse {
        SubmitFeedbackResponse(success: true, message: "")
    }
}
