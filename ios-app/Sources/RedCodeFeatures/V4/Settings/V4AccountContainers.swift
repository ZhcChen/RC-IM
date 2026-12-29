import SwiftUI
import RedCodeCore
import RedCodeNetworking

// v4 设置子页容器（011 T031）：把现有控制器（登录设备、登录记录、加密设备、黑名单、注销、SettingsController 的
// 修改密码 / 反馈 / 版本检查 / 协议）接到 `V4AccountPages.swift` 的显示部件上。请求、确认文案与错误映射全部沿用 v3。

// MARK: - 账号与安全

struct V4AccountSecurityPage: View {
    let environment: MineEnvironment
    @ObservedObject var settingsController: SettingsController
    @StateObject private var e2eeController: E2eeDeviceManagementController
    @State private var destination: V4AccountSecurityContent.Destination?

    init(environment: MineEnvironment, settingsController: SettingsController) {
        self.environment = environment
        self.settingsController = settingsController
        _e2eeController = StateObject(wrappedValue: environment.makeE2eeDeviceManagementController())
    }

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("account_security")) {
            V4AccountSecurityContent(
                username: settingsController.user?.username ?? "-",
                email: settingsController.user?.email,
                showsE2ee: e2eeController.isE2eeRuntime,
                e2eeSummary: e2eeSummary,
                onOpen: { destination = $0 }
            )
        }
        .redcodeNavigationDestination(item: $destination) { destination in
            V4AccountDestinationView(
                destination: destination,
                environment: environment,
                settingsController: settingsController,
                e2eeController: e2eeController
            )
        }
        .task { await e2eeController.refresh() }
    }

    private var e2eeSummary: String {
        if e2eeController.isLoading { return RedCodeL10n.string("loading") }
        if e2eeController.errorMessage != nil { return RedCodeL10n.string("mine_load_failed") }
        let pending = e2eeController.devices.filter { $0.status == "pending_approval" }.count
        if pending > 0 { return RedCodeL10n.format("pending_approvals", pending) }
        if e2eeController.devices.isEmpty { return RedCodeL10n.string("encryption_devices_description") }
        let active = e2eeController.devices.filter { $0.status == "active" }.count
        return RedCodeL10n.format("active_devices", active)
    }
}

/// 账号安全各子页的目标视图（设置首页 / 隐私页也直接复用）。
struct V4AccountDestinationView: View {
    let destination: V4AccountSecurityContent.Destination
    let environment: MineEnvironment
    let settingsController: SettingsController
    var e2eeController: E2eeDeviceManagementController?

    var body: some View {
        switch destination {
        case .password:
            V4PasswordPage(controller: settingsController)
        case .devices:
            V4LoginDevicesPage(controller: environment.makeLoginDevicesController(), makeHistoryController: environment.makeLoginHistoryController)
        case .history:
            V4LoginHistoryPage(controller: environment.makeLoginHistoryController(), settingsController: settingsController)
        case .e2ee:
            V4E2eeDevicesPage(controller: e2eeController ?? environment.makeE2eeDeviceManagementController())
        case .blocked:
            V4SettingsBlockedUsersPage(controller: environment.makeBlockedUsersController())
        case .deactivate:
            V4DeactivatePage(controller: environment.makeDeactivateController(), onComplete: environment.onLogout)
        }
    }
}

// MARK: - 登录设备

struct V4LoginDevicesPage: View {
    @StateObject private var controller: LoginDevicesController
    private let makeHistoryController: (() -> LoginHistoryController)?
    @State private var pendingRevoke: AuthDeviceInfo?
    @State private var showsHistory = false
    @State private var toast: String?

    init(controller: @autoclosure @escaping () -> LoginDevicesController, makeHistoryController: (() -> LoginHistoryController)? = nil) {
        _controller = StateObject(wrappedValue: controller())
        self.makeHistoryController = makeHistoryController
    }

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("login_devices")) {
            V4LoginDevicesContent(
                devices: controller.activeDevices,
                isLoading: controller.isLoading,
                errorMessage: controller.errorMessage,
                operatingDeviceID: controller.operatingDeviceID,
                onRevoke: { pendingRevoke = $0 },
                onRetry: { Task { await controller.refresh() } },
                onHistory: makeHistoryController == nil ? nil : { showsHistory = true }
            )
        }
        .redcodeNavigationDestination(isPresented: $showsHistory) {
            if let makeHistoryController {
                V4LoginHistoryPage(controller: makeHistoryController())
            }
        }
        .task { await controller.refresh() }
        .onChange(of: controller.successMessage) { message in
            guard let message else { return }
            toast = message
            controller.dismissSuccess()
        }
        .v4Toast($toast)
        .mineConfirm(
            RedCodeL10n.string("mine_devices_revoke_title"),
            isPresented: Binding(get: { pendingRevoke != nil }, set: { if !$0 { pendingRevoke = nil } }),
            message: RedCodeL10n.string("mine_devices_revoke_body"),
            confirmLabel: RedCodeL10n.string("mine_devices_revoke_confirm"),
            danger: true
        ) {
            if let device = pendingRevoke {
                pendingRevoke = nil
                Task { await controller.revoke(deviceID: device.deviceID) }
            }
        }
    }
}

// MARK: - 登录记录

struct V4LoginHistoryPage: View {
    @StateObject private var controller: LoginHistoryController
    private let settingsController: SettingsController?
    @State private var showsPassword = false

    init(controller: @autoclosure @escaping () -> LoginHistoryController, settingsController: SettingsController? = nil) {
        _controller = StateObject(wrappedValue: controller())
        self.settingsController = settingsController
    }

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("login_history")) {
            V4LoginHistoryContent(
                records: controller.records,
                isLoading: controller.isLoading,
                errorMessage: controller.errorMessage,
                onRetry: { Task { await controller.refresh() } },
                onChangePassword: settingsController == nil ? nil : { showsPassword = true }
            )
        }
        .redcodeNavigationDestination(isPresented: $showsPassword) {
            if let settingsController { V4PasswordPage(controller: settingsController) }
        }
        .task { await controller.refresh() }
    }
}

// MARK: - 加密设备

struct V4E2eeDevicesPage: View {
    @ObservedObject var controller: E2eeDeviceManagementController
    @State private var pendingRevocation: E2eeDeviceInfo?

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("encryption_devices")) {
            V4E2eeDevicesContent(
                devices: controller.devices,
                currentDeviceID: controller.currentDeviceID,
                isLoading: controller.isLoading,
                errorMessage: controller.errorMessage,
                operatingDeviceID: controller.operatingDeviceID,
                onApprove: { device in Task { await controller.approve(device) } },
                onRevoke: { pendingRevocation = $0 },
                onRetry: { Task { await controller.refresh() } }
            )
        }
        .task { await controller.refresh() }
        .mineConfirm(
            RedCodeL10n.string("mine_e2ee_revoke_title"),
            isPresented: Binding(get: { pendingRevocation != nil }, set: { if !$0 { pendingRevocation = nil } }),
            message: RedCodeL10n.string("mine_e2ee_revoke_body"),
            confirmLabel: RedCodeL10n.string("mine_e2ee_revoke_confirm"),
            danger: true
        ) {
            if let device = pendingRevocation {
                pendingRevocation = nil
                Task { await controller.revoke(device) }
            }
        }
    }
}

// MARK: - 黑名单（设置入口）

/// 设置里的黑名单：用 T028 的 v4 黑名单部件，沿用 v3 设置入口的行为（解除前确认，不进入资料页）。
struct V4SettingsBlockedUsersPage: View {
    @StateObject private var controller: BlockedUsersController
    @Environment(\.dismiss) private var dismiss
    @State private var pendingUnblock: BlockedUserInfo?
    @State private var toast: String?

    init(controller: @autoclosure @escaping () -> BlockedUsersController) {
        _controller = StateObject(wrappedValue: controller())
    }

    var body: some View {
        V4BlockedUsersContent(
            users: controller.users,
            operatingUserID: controller.operatingUserID,
            isLoading: controller.isLoading,
            errorMessage: controller.errorMessage,
            onBack: { dismiss() },
            onOpen: { _ in },
            onUnblock: { pendingUnblock = $0 },
            onRetry: { Task { await controller.refresh() } },
            avatar: { user in V4Avatar(name: user.displayName, size: 42) }
        )
        .task { await controller.refresh() }
        .onChange(of: controller.successMessage) { message in
            if let message { toast = message }
        }
        .v4Toast($toast)
        .mineConfirm(
            pendingUnblock.map { RedCodeL10n.format("mine_blocked_confirm_title", $0.displayName) } ?? "",
            isPresented: Binding(get: { pendingUnblock != nil }, set: { if !$0 { pendingUnblock = nil } }),
            message: RedCodeL10n.string("mine_blocked_confirm_body"),
            confirmLabel: RedCodeL10n.string("mine_blocked_confirm_action"),
            danger: false
        ) {
            if let user = pendingUnblock {
                pendingUnblock = nil
                Task { await controller.unblock(userID: user.userID) }
            }
        }
        .accessibilityIdentifier("blocked-users-screen")
    }
}

// MARK: - 注销账号

struct V4DeactivatePage: View {
    @StateObject private var controller: DeactivateAccountController
    let onComplete: () async -> Void
    @State private var confirmVisible = false

    init(controller: @autoclosure @escaping () -> DeactivateAccountController, onComplete: @escaping () async -> Void) {
        _controller = StateObject(wrappedValue: controller())
        self.onComplete = onComplete
    }

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("deactivate_account")) {
            V4DeactivateContent(
                username: "",
                confirmationPhrase: controller.confirmationPhrase,
                confirmation: Binding(get: { controller.confirmation }, set: { controller.setConfirmation($0) }),
                agreed: controller.agreed,
                isSubmitting: controller.isSubmitting,
                canSubmit: controller.canSubmit,
                errorMessage: controller.errorMessage,
                isSuccess: controller.isSuccess,
                onToggleAgree: { controller.setAgreed(!controller.agreed) },
                onSubmit: { confirmVisible = true },
                onComplete: { Task { await onComplete() } }
            )
        }
        .mineConfirm(
            RedCodeL10n.string("mine_deactivate_confirm_title"),
            isPresented: $confirmVisible,
            message: RedCodeL10n.string("mine_deactivate_confirm_body"),
            confirmLabel: RedCodeL10n.string("mine_deactivate_confirm_action"),
            danger: true
        ) {
            Task { await controller.submit() }
        }
    }
}

// MARK: - 修改密码

struct V4PasswordPage: View {
    @ObservedObject var controller: SettingsController
    @Environment(\.dismiss) private var dismiss
    @State private var oldPassword = ""
    @State private var newPassword = ""
    @State private var confirmPassword = ""
    @State private var resetPhone = ""
    @State private var resetCode = ""
    @State private var resetNewPassword = ""
    @State private var resetConfirmPassword = ""
    @State private var localError: String?
    @State private var changeSucceeded = false

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("change_password")) {
            V4PasswordContent(
                oldPassword: $oldPassword,
                newPassword: $newPassword,
                confirmPassword: $confirmPassword,
                resetPhone: $resetPhone,
                resetCode: $resetCode,
                resetNewPassword: $resetNewPassword,
                resetConfirmPassword: $resetConfirmPassword,
                isSubmitting: controller.isSubmitting,
                errorMessage: localError ?? controller.errorMessage,
                noticeMessage: changeSucceeded ? nil : controller.noticeMessage,
                succeeded: changeSucceeded,
                onSubmit: submitPasswordChange,
                onReset: submitPasswordReset,
                onDone: { dismiss() }
            )
        }
        .onAppear {
            if resetPhone.isEmpty { resetPhone = controller.user?.username ?? "" }
        }
    }

    private func submitPasswordChange() {
        guard newPassword == confirmPassword else {
            localError = RedCodeL10n.string("mine_password_mismatch")
            return
        }
        let old = oldPassword
        let new = newPassword
        Task {
            localError = nil
            do {
                try await controller.changePassword(oldPassword: old, newPassword: new)
                oldPassword = ""
                newPassword = ""
                confirmPassword = ""
                changeSucceeded = true
            } catch {
                localError = RedCodeUserText.message(for: error)
            }
        }
    }

    private func submitPasswordReset() {
        guard resetNewPassword == resetConfirmPassword else {
            localError = RedCodeL10n.string("mine_password_mismatch")
            return
        }
        let phone = resetPhone
        let code = resetCode
        let new = resetNewPassword
        Task {
            localError = nil
            do {
                try await controller.resetPasswordWithSMS(phone: phone, code: code, newPassword: new)
                resetCode = ""
                resetNewPassword = ""
                resetConfirmPassword = ""
            } catch {
                localError = RedCodeUserText.message(for: error)
            }
        }
    }
}

// MARK: - 帮助与反馈

struct V4FeedbackPage: View {
    @ObservedObject var controller: SettingsController
    var diagnostics: NetworkDiagnosticsContext?
    @State private var category = FeedbackForm.categories[0].value
    @State private var content = ""
    @State private var contact = ""
    @State private var submitted = false
    @State private var showsDiagnostics = false

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("feedback")) {
            V4FeedbackContent(
                categories: FeedbackForm.categories.map { .init(value: $0.value, title: RedCodeL10n.string($0.labelKey)) },
                category: $category,
                content: $content,
                contact: Binding(get: { contact }, set: { if $0.count <= FeedbackForm.maxContactLength { contact = $0 } }),
                maxContentLength: FeedbackForm.maxContentLength,
                isSubmitting: controller.isSubmitting,
                errorMessage: controller.errorMessage,
                submitted: submitted,
                faqs: diagnostics == nil ? [] : [
                    .init(id: "network", title: RedCodeL10n.string("network_diagnostics")) { showsDiagnostics = true },
                ],
                onSubmit: submit,
                onContinue: { submitted = false }
            )
        }
        .redcodeNavigationDestination(isPresented: $showsDiagnostics) {
            if let diagnostics {
                NetworkDiagnosticsView(context: diagnostics, backLabel: RedCodeL10n.string("back_to_settings"))
            }
        }
    }

    private func submit() {
        // 与 v3 一致：分类作为内容前缀 `【分类】`（后端 `/feedbacks` 没有独立分类字段）。
        let merged = "【\(category)】\(content.trimmingCharacters(in: .whitespacesAndNewlines))"
        let contactValue = contact
        Task {
            do {
                _ = try await controller.submitFeedback(content: merged, contact: contactValue)
                content = ""
                contact = ""
                submitted = true
            } catch {
                // SettingsController 已保存错误消息，界面直接显示。
            }
        }
    }
}

// MARK: - 关于

struct V4AboutPage: View {
    @ObservedObject var controller: SettingsController
    let currentVersion: String
    var diagnostics: NetworkDiagnosticsContext?
    /// 本地诊断日志导出（文件日志未启用时为 nil，入口隐藏）。
    var diagnosticLogs: (any DiagnosticLogExporting)? = DiagnosticLogExportService.makeDefault()
    @Environment(\.openURL) private var openURL
    @Environment(\.v4Theme) private var theme
    private enum AboutRoute: Identifiable, Hashable {
        case diagnosticLogs
        case document(V4DocumentRoute)
        case diagnostics

        var id: String {
            switch self {
            case .diagnosticLogs: "diagnosticLogs"
            case .document(let route): "document:\(route.id)"
            case .diagnostics: "diagnostics"
            }
        }
    }

    @State private var route: AboutRoute?

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("v4_settings_about")) {
            V4AboutContent(
                appName: controller.appName,
                currentVersion: currentVersion,
                phase: V4AboutUpdatePhase.resolve(
                    versionCheck: controller.versionCheck,
                    isLoading: controller.isLoading,
                    errorMessage: controller.errorMessage,
                    hasLink: controller.updateURL != nil
                ),
                runtime: Self.runtimeInfo(controller.messageRuntime),
                showsNetworkDiagnostics: diagnostics != nil,
                showsAppStoreHint: controller.updateURL == nil && !controller.distribution.allowsExternalDownload,
                showsDiagnosticLogs: diagnosticLogs != nil,
                onCheck: { Task { await check() } },
                onUpdate: {
                    if let url = controller.updateURL { openURL(url) } else { Task { await check() } }
                },
                onDocument: { route = .document(V4DocumentRoute($0)) },
                onNetworkDiagnostics: { route = .diagnostics },
                onDiagnosticLogs: { route = .diagnosticLogs }
            )
        }
        .redcodeNavigationDestination(item: $route) { target in
            switch target {
            case .diagnosticLogs:
                if let diagnosticLogs {
                    V4DiagnosticLogsPage(exporter: diagnosticLogs)
                }
            case .document(let documentRoute):
                V4SettingsDocumentPage(controller: controller, kind: documentRoute.kind)
            case .diagnostics:
                if let diagnostics {
                    NetworkDiagnosticsView(context: diagnostics, backLabel: RedCodeL10n.string("back_to_settings"))
                }
            }
        }
        .task {
            if controller.versionCheck == nil { await check() }
        }
    }

    private func check() async {
        _ = try? await controller.checkLatestVersion(currentVersion: currentVersion)
    }

    static func runtimeInfo(_ runtime: MessageRuntimeSettings) -> V4AboutContent.RuntimeInfo {
        let storage: String = switch runtime.serverStorageMode {
        case "persist": RedCodeL10n.string("mine_about_storage_persist")
        case "relay_only": RedCodeL10n.string("mine_about_storage_relay_only")
        default: RedCodeL10n.string("mine_about_mode_unknown")
        }
        let audit: String = switch runtime.contentAuditMode {
        case "plaintext": RedCodeL10n.string("mine_about_audit_plaintext")
        case "e2ee": RedCodeL10n.string("mine_about_audit_e2ee")
        default: RedCodeL10n.string("mine_about_mode_unknown")
        }
        let notice = RedCodeL10n.string("mine_about_notice_\(runtime.isRelayOnly ? "relay" : "persist")_\(runtime.isE2EE ? "e2ee" : "plaintext")")
        return .init(storage: storage, audit: audit, notice: notice)
    }
}

/// 协议页路由（`SettingsDocumentKind` 不是 Hashable，导航用这个包装）。
enum V4DocumentRoute: String, Identifiable, Hashable {
    case userAgreement = "user-agreement"
    case privacyPolicy = "privacy-policy"

    init(_ kind: SettingsDocumentKind) { self = kind == .userAgreement ? .userAgreement : .privacyPolicy }

    var id: String { rawValue }
    var kind: SettingsDocumentKind { self == .userAgreement ? .userAgreement : .privacyPolicy }
}

// MARK: - 协议正文

/// 用户协议 / 隐私政策（v4 外观）：后端公开配置，HTML 转纯文本；登录页等其它入口也可直接使用。
struct V4SettingsDocumentPage: View {
    @ObservedObject var controller: SettingsController
    let kind: SettingsDocumentKind
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        V4SubPage(style: .plain) {
            V4TopBar(title, style: .bordered, leading: {
                V4BarButton(.back(count: nil)) { dismiss() }.accessibilityIdentifier("legal-back")
            }, trailing: { EmptyView() })
        } content: {
            V4ContactsScroll {
                V4SettingsDocumentContent(
                    title: title,
                    updatedAt: document?.updatedAt,
                    content: document?.content,
                    isLoading: controller.isLoading,
                    errorMessage: controller.errorMessage,
                    onRetry: { Task { _ = try? await controller.loadDocument(kind) } }
                )
            }
        }
        .task { _ = try? await controller.loadDocument(kind) }
    }

    private var document: DocumentContent? {
        kind == .userAgreement ? controller.userAgreement : controller.privacyPolicy
    }

    private var title: String {
        if let raw = document?.title.trimmingCharacters(in: .whitespacesAndNewlines), !raw.isEmpty,
           RedCodeUserText.sanitize(raw, fallback: "") == raw {
            return raw
        }
        return RedCodeL10n.string(kind == .userAgreement ? "legal_user_agreement_title" : "legal_privacy_policy_title")
    }
}
