import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 设置子页快照（011 T031，不启动 Simulator）：账号与安全、登录设备、登录记录、加密设备、修改密码、注销账号、
/// 帮助与反馈、关于、协议正文、设置入口的黑名单。在 macOS 宿主上用 `ImageRenderer` 渲染真实的显示部件（`V4AccountPages.swift`）。
///
/// - 默认输出到临时目录，只校验能渲染、尺寸正确与几个关键像素；
/// - `V4_SYSTEM_SNAPSHOT_DIR=<目录>` 时输出 `ios-<场景>-<light|dark>.png`，与原型截图并排对照。
@MainActor
final class V4AccountPagesSnapshotTests: XCTestCase {
    static let size = CGSize(width: 390, height: 844)

    static var outputDirectory: URL {
        if let path = ProcessInfo.processInfo.environment["V4_SYSTEM_SNAPSHOT_DIR"], !path.isEmpty {
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        return FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-account-pages", isDirectory: true)
    }

    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    func testRenderAccountPageSnapshots() throws {
        let directory = Self.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        var rendered = 0
        for variant in V4ChatSnapshotTests.variants {
            for scene in V4AccountScene.Scene.allCases {
                let image = try XCTUnwrap(Self.cgImage(scene, theme: variant.theme), "\(scene.rawValue) 渲染失败")
                XCTAssertEqual(CGFloat(image.width), Self.size.width * V4ChatSnapshotTests.scale)
                XCTAssertEqual(CGFloat(image.height), Self.size.height * V4ChatSnapshotTests.scale)
                let name = "ios-\(scene.rawValue)-\(variant.name).png"
                let url = directory.appendingPathComponent(name)
                let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
                CGImageDestinationAddImage(destination, image, nil)
                XCTAssertTrue(CGImageDestinationFinalize(destination), "写入 \(name) 失败")
                rendered += 1
            }
        }
        XCTAssertEqual(rendered, V4ChatSnapshotTests.variants.count * V4AccountScene.Scene.allCases.count)
    }

    /// 加载 / 错误 / 列表三种状态画出来不同；深色整体变暗。
    func testDevicesStatesDiffer() throws {
        let theme = V4Theme(isDark: false)
        let list = try V4TestPixels(XCTUnwrap(Self.cgImage(.devices, theme: theme, scale: 1)))
        let loading = try V4TestPixels(XCTUnwrap(Self.cgImage(.devicesLoading, theme: theme, scale: 1)))
        let error = try V4TestPixels(XCTUnwrap(Self.cgImage(.devicesError, theme: theme, scale: 1)))
        let area = CGRect(x: 0, y: 100, width: 390, height: 400)
        XCTAssertGreaterThan(list.differingPixels(from: loading, in: area), 1_000)
        XCTAssertGreaterThan(loading.differingPixels(from: error, in: area), 1_000)
        let dark = try V4TestPixels(XCTUnwrap(Self.cgImage(.devices, theme: V4Theme(isDark: true), scale: 1)))
        XCTAssertGreaterThan(list.luminance(x: 4, y: 600), 0.85)
        XCTAssertLessThan(dark.luminance(x: 4, y: 600), 0.15)
    }

    /// 加密设备分组：只在 E2EE 模式显示“加密设备”行，账号与安全页的版式随之变化。
    func testAccountSecurityE2eeRowFollowsRuntime() throws {
        let theme = V4Theme(isDark: false)
        let withE2ee = try V4TestPixels(XCTUnwrap(Self.cgImage(.account, theme: theme, scale: 1)))
        let plain = try V4TestPixels(XCTUnwrap(Self.cgImage(.accountPlaintext, theme: theme, scale: 1)))
        XCTAssertGreaterThan(withE2ee.differingPixels(from: plain, in: CGRect(x: 0, y: 300, width: 390, height: 300)), 500)
        XCTAssertEqual(withE2ee.differingPixels(from: plain, in: CGRect(x: 0, y: 0, width: 390, height: 200)), 0, "账号信息一致")
    }

    static func cgImage(_ scene: V4AccountScene.Scene, theme: V4Theme, scale: CGFloat = V4ChatSnapshotTests.scale) -> CGImage? {
        let view = V4AccountScene(scene: scene)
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

// MARK: - 场景

struct V4AccountScene: View {
    enum Scene: String, CaseIterable {
        case account = "settings-account"
        case accountPlaintext = "settings-account-plain"
        case devices = "settings-devices"
        case devicesSingle = "settings-devices-single"
        case devicesLoading = "settings-devices-loading"
        case devicesError = "settings-devices-error"
        case history = "settings-history"
        case historyEmpty = "settings-history-empty"
        case e2ee = "settings-e2ee"
        case e2eeEmpty = "settings-e2ee-empty"
        case password = "settings-password"
        case passwordError = "settings-password-error"
        case passwordSuccess = "settings-password-success"
        case deactivate = "settings-deactivate"
        case feedback = "settings-feedback"
        case feedbackSuccess = "settings-feedback-success"
        case about = "settings-about"
        case aboutUpdate = "settings-about-new"
        case aboutError = "settings-about-error"
        case legal = "legal-terms"
        case blocked = "settings-blocked"
    }

    let scene: Scene
    @Environment(\.v4Theme) private var theme

    /// 固定“现在”：2026-11-20 12:00 UTC，相对时间与按天分组稳定。
    static let now = Date(timeIntervalSince1970: 1_795_176_000)
    static var calendar: Calendar {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "UTC")!
        return calendar
    }

    var body: some View {
        VStack(spacing: 0) {
            theme.surfaces.grouped.frame(height: V4ContactsSnapshotTests.statusBarHeight)
            content.frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .frame(width: V4AccountPagesSnapshotTests.size.width, height: V4AccountPagesSnapshotTests.size.height)
        .background(theme.surfaces.grouped)
    }

    private func subpage<Content: View>(_ titleKey: String, @ViewBuilder content: @escaping () -> Content) -> some View {
        V4ContactsSubpage(title: RedCodeL10n.string(titleKey), onBack: {}, trailing: { EmptyView() }, content: content)
    }

    static let devices: [AuthDeviceInfo] = [
        AuthDeviceInfo(deviceID: "d1", deviceName: "iPhone 15", platform: "ios", lastSeenAt: "2026-11-20T11:59:30Z", isCurrent: true),
        AuthDeviceInfo(deviceID: "d2", deviceName: "Windows 11", platform: "windows", lastSeenAt: "2026-11-20T09:05:00Z"),
        AuthDeviceInfo(deviceID: "d3", deviceName: "MacBook Pro", platform: "macos", lastSeenAt: "2026-11-19T21:40:00Z"),
        AuthDeviceInfo(deviceID: "d4", deviceName: "Pixel 8 Pro", platform: "android", lastSeenAt: "2026-11-17T18:26:00Z"),
    ]

    static func record(_ id: String, _ name: String, _ platform: String, _ city: String, _ at: String, success: Bool = true, reason: String? = nil) -> LoginHistoryRecord {
        LoginHistoryRecord(
            id: id,
            ipAddress: "189.203.44.12",
            loginMethod: "password",
            loginAt: at,
            success: success,
            failureReason: reason,
            deviceInfo: .object(["device_name": .string(name), "platform": .string(platform)]),
            locationInfo: .object(["city": .string(city)])
        )
    }

    static let history: [LoginHistoryRecord] = [
        record("h1", "iPhone 15", "ios", "Ciudad de México", "2026-11-20T09:41:00Z"),
        record("h2", "Windows 11", "windows", "Ciudad de México", "2026-11-20T09:05:00Z"),
        record("h3", "MacBook Pro", "macos", "Guadalajara", "2026-11-19T21:40:00Z"),
        record("h4", "Android", "android", "Puebla", "2026-11-19T03:12:00Z", success: false, reason: "Contraseña incorrecta"),
        record("h5", "iPhone 15", "ios", "Monterrey", "2026-11-14T18:26:00Z"),
    ]

    static let e2eeDevices: [E2eeDeviceInfo] = [
        E2eeDeviceInfo(id: "e4", deviceLabel: "iPad Air", credentialFingerprint: "5B20 E7C4 913A", status: "pending_approval"),
        E2eeDeviceInfo(id: "e2", deviceLabel: "Windows 11", credentialFingerprint: "C41D 8A07 F2B9", status: "active"),
        E2eeDeviceInfo(id: "e1", deviceLabel: "iPhone 15", credentialFingerprint: "7F3A 92C1 0B6E", status: "active"),
        E2eeDeviceInfo(id: "e3", deviceLabel: "Pixel 7", credentialFingerprint: "19E4 6D3C A85F", status: "revoked"),
    ]

    static let runtime = V4AboutContent.RuntimeInfo(
        storage: RedCodeL10n.string("mine_about_storage_persist"),
        audit: RedCodeL10n.string("mine_about_audit_plaintext"),
        notice: RedCodeL10n.string("mine_about_notice_persist_plaintext")
    )

    static let latest = AppVersionInfo(
        id: "v410", platform: "ios", version: "4.1.0", buildNumber: 41000, channel: "stable", downloadKey: "k",
        releaseNotes: "Nueva interfaz con tema oscuro y 9 colores.\nCarpetas de chats personalizables.\nCorrección de notificaciones.",
        mandatory: false, isActive: true
    )

    @ViewBuilder
    private var content: some View {
        switch scene {
        case .account, .accountPlaintext:
            subpage("account_security") {
                V4AccountSecurityContent(
                    username: "525512345678",
                    showsE2ee: scene == .account,
                    e2eeSummary: RedCodeL10n.format("pending_approvals", 1),
                    onOpen: { _ in }
                )
            }
        case .devices, .devicesSingle, .devicesLoading, .devicesError:
            subpage("login_devices") {
                V4LoginDevicesContent(
                    devices: scene == .devices ? Self.devices : (scene == .devicesSingle ? [Self.devices[0]] : []),
                    isLoading: scene == .devicesLoading,
                    errorMessage: scene == .devicesError ? RedCodeL10n.string("network_unstable") : nil,
                    operatingDeviceID: nil,
                    now: Self.now,
                    onRevoke: { _ in },
                    onRetry: {},
                    onHistory: {}
                )
            }
        case .history, .historyEmpty:
            subpage("login_history") {
                V4LoginHistoryContent(
                    records: scene == .history ? Self.history : [],
                    isLoading: false,
                    errorMessage: nil,
                    now: Self.now,
                    calendar: Self.calendar,
                    onRetry: {},
                    onChangePassword: {}
                )
            }
        case .e2ee, .e2eeEmpty:
            subpage("encryption_devices") {
                V4E2eeDevicesContent(
                    devices: scene == .e2ee ? Self.e2eeDevices : [],
                    currentDeviceID: "e1",
                    isLoading: false,
                    errorMessage: nil,
                    onApprove: { _ in },
                    onRevoke: { _ in },
                    onRetry: {}
                )
            }
        case .password, .passwordError, .passwordSuccess:
            subpage("change_password") {
                V4PasswordContent(
                    oldPassword: .constant(scene == .passwordError ? "chatly2026" : ""),
                    newPassword: .constant(scene == .passwordError ? "abc123" : ""),
                    confirmPassword: .constant(scene == .passwordError ? "abc124" : ""),
                    resetPhone: .constant("525512345678"),
                    resetCode: .constant(""),
                    resetNewPassword: .constant(""),
                    resetConfirmPassword: .constant(""),
                    isSubmitting: false,
                    errorMessage: scene == .passwordError ? RedCodeL10n.string("mine_password_mismatch") : nil,
                    noticeMessage: nil,
                    succeeded: scene == .passwordSuccess,
                    onSubmit: {},
                    onReset: {},
                    onDone: {}
                )
            }
        case .deactivate:
            subpage("deactivate_account") {
                V4DeactivateContent(
                    username: "525512345678",
                    confirmationPhrase: "525512345678",
                    confirmation: .constant(""),
                    agreed: false,
                    isSubmitting: false,
                    canSubmit: false,
                    errorMessage: nil,
                    isSuccess: false,
                    onToggleAgree: {},
                    onSubmit: {},
                    onComplete: {}
                )
            }
        case .feedback, .feedbackSuccess:
            subpage("feedback") {
                V4FeedbackContent(
                    categories: FeedbackForm.categories.map { .init(value: $0.value, title: RedCodeL10n.string($0.labelKey)) },
                    category: .constant(FeedbackForm.categories[0].value),
                    content: .constant(""),
                    contact: .constant(""),
                    maxContentLength: FeedbackForm.maxContentLength,
                    isSubmitting: false,
                    errorMessage: nil,
                    submitted: scene == .feedbackSuccess,
                    faqs: [.init(id: "network", title: RedCodeL10n.string("network_diagnostics")) {}],
                    onSubmit: {},
                    onContinue: {}
                )
            }
        case .about, .aboutUpdate, .aboutError:
            subpage("v4_settings_about") {
                V4AboutContent(
                    appName: "Chatly",
                    currentVersion: "4.0.0",
                    phase: scene == .about ? .upToDate
                        : scene == .aboutUpdate ? .available(Self.latest, forced: false, hasLink: true)
                        : .failed(RedCodeL10n.string("network_unstable")),
                    runtime: Self.runtime,
                    showsNetworkDiagnostics: true,
                    onCheck: {},
                    onUpdate: {},
                    onDocument: { _ in }
                )
            }
        case .legal:
            VStack(spacing: 0) {
                V4TopBar(RedCodeL10n.string("legal_user_agreement_title"), style: .bordered, leading: {
                    V4BarButton(.back(count: nil)) {}
                }, trailing: { EmptyView() })
                V4ContactsScroll {
                    V4SettingsDocumentContent(
                        title: RedCodeL10n.string("legal_user_agreement_title"),
                        updatedAt: "2026-10-01T00:00:00Z",
                        content: "<h2>1. Descripción del servicio</h2><p>Chatly es un servicio de mensajería instantánea para personas y organizaciones.</p><h2>2. Registro y seguridad</h2><p>Debes registrarte con tu propio número de teléfono.</p><ul><li>No compartas tu contraseña.</li><li>Cierra las sesiones desconocidas.</li></ul>",
                        isLoading: false,
                        errorMessage: nil,
                        onRetry: {}
                    )
                }
            }
            .background(theme.colors.bg)
        case .blocked:
            V4BlockedUsersContent(
                users: [
                    BlockedUserInfo(userID: "u1", username: "525544100022", nickname: "Beto", blockedAt: "2026-11-02T10:00:00Z"),
                    BlockedUserInfo(userID: "u2", username: "525511112222", nickname: "Spam MX", blockedAt: "2026-10-21T10:00:00Z"),
                ],
                operatingUserID: nil,
                isLoading: false,
                errorMessage: nil,
                onBack: {},
                onOpen: { _ in },
                onUnblock: { _ in },
                onRetry: {},
                now: Self.now,
                avatar: { user in V4Avatar(name: user.displayName, size: 42) }
            )
        }
    }
}
