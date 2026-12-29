import SwiftUI
import RedCodeCore
import RedCodeNetworking

#if canImport(UIKit)
import PhotosUI
import UIKit
#endif

/// 扫一扫页，对照 Android `ScanScreen`（v3）：取景框 + 状态条 + 相册/开启相机/手电筒 + 结果卡。
/// 识别到用户码直接进入名片确认页；登录码进入扫码登录确认页；群码进入加群页（v4 外壳里由聊天页“+”菜单进入，见 `V4ChatsTabRoot`）。
struct ScanView: View {
    @ObservedObject private var authController: AuthController
    @StateObject private var controller: ScanController
    private let services: DiscoverServices
    private let joinGroupDestination: ((String) -> AnyView)?
    #if canImport(UIKit)
    @StateObject private var camera = CameraScannerModel()
    @State private var showPicker = false
    #endif
    @Environment(\.presentationMode) private var presentationMode
    @Environment(\.scenePhase) private var scenePhase
    private enum ScanRoute: Identifiable, Hashable {
        case user(ScannedUser)
        case loginSession(String)
        case group(String)

        var id: String {
            switch self {
            case .user(let user): "user:\(user.card.id)"
            case .loginSession(let qrID): "login:\(qrID)"
            case .group(let code): "group:\(code)"
            }
        }

        func hash(into hasher: inout Hasher) {
            hasher.combine(id)
        }
    }

    @State private var route: ScanRoute?

    /// 019：扫码令牌码 / 旧码改走 `MessagingGapsAPIService`（失效码 40411 提示“二维码已失效”）。
    private func configureQRCardAPI() {
        if controller.qrCardAPI == nil, let api = services.qrTokenAPI { controller.qrCardAPI = api }
    }

    init(
        authController: AuthController,
        services: DiscoverServices,
        joinGroupDestination: ((String) -> AnyView)?
    ) {
        self.authController = authController
        self.services = services
        self.joinGroupDestination = joinGroupDestination
        _controller = StateObject(
            wrappedValue: ScanController(
                api: services.qrAPI,
                currentUserID: authController.session?.user.id ?? "",
                tokenProvider: { [weak authController] in authController?.session?.token }
            )
        )
    }

    var body: some View {
        let _ = configureQRCardAPI()
        // v4 外框（011 T031，`V4ScanContent`）：全屏暗色取景 + 取景框 + 底部玻璃圆钮；相机 / 识别 / 跳转逻辑不变。
        V4ScanContent(
            stage: stage,
            torchOn: controller.torchOn,
            torchEnabled: torchEnabled,
            onBack: { presentationMode.wrappedValue.dismiss() },
            onAlbum: openAlbum,
            onTorch: toggleTorch,
            onPrimary: primaryAction
        ) {
            cameraView
        }
        .redcodeNavigationDestination(item: $route) { target in
            routeDestination(target)
        }
        .discoverHidesNavigationBar()
        .redCodeHidesBottomNavigation()
        .onChange(of: controller.phase) { phase in
            if case .recognized(let result) = phase { navigate(to: result) }
        }
        .onChange(of: route) { next in
            // 仅从子页真实返回（非空 → 空）时重启扫描，避免 SwiftUI 重绘误触发死循环。
            if next == nil { restartScanAfterPop() }
        }
        .onChange(of: controller.torchOn) { on in
            #if canImport(UIKit)
            camera.setTorch(on)
            #endif
        }
        .onChange(of: scenePhase) { phase in
            #if canImport(UIKit)
            if phase == .active {
                Task { await camera.refresh() }
            } else {
                camera.stop()
            }
            #endif
        }
        #if canImport(UIKit)
        .task {
            camera.bind { [controller] value in controller.onDecodedText(value) }
            await camera.refresh()
        }
        .onDisappear { camera.stop() }
        .sheet(isPresented: $showPicker) {
            PhotoQrPicker { image in
                showPicker = false
                recognize(image: image)
            }
        }
        #endif
    }

    // MARK: 路由

    private func navigate(to result: ScanResult) {
        switch result {
        case .user(let user): route = .user(user)
        case .loginSession(let qrID): route = .loginSession(qrID)
        case .group(let code): route = .group(code)
        }
    }

    private func restartScanAfterPop() {
        controller.reset()
        #if canImport(UIKit)
        Task { await camera.refresh() }
        #endif
    }

    private func restart() {
        if route != nil {
            route = nil
            return
        }
        restartScanAfterPop()
    }

    @ViewBuilder
    private func routeDestination(_ target: ScanRoute) -> some View {
        switch target {
        case .user(let user):
            ScannedUserCardView(
                controller: ScannedUserCardController(
                    user: user,
                    friendAPI: services.friendAPI,
                    tokenProvider: { [weak authController] in authController?.session?.token }
                ),
                services: services,
                token: authController.session?.token
            )
        case .loginSession(let qrID):
            QrLoginConfirmView(
                controller: QrLoginConfirmController(
                    api: services.qrAPI,
                    qrID: qrID,
                    tokenProvider: { [weak authController] in authController?.session?.token }
                )
            )
        case .group(let code):
            if let joinGroupDestination {
                joinGroupDestination(code)
            } else {
                ScanGroupPlaceholderView()
            }
        }
    }

    // MARK: v4 外框状态

    private var stage: V4ScanStage {
        #if canImport(UIKit)
        V4ScanStage.resolve(
            phase: controller.phase,
            isRecognizing: controller.isRecognizing,
            cameraAvailable: camera.access == .authorized && !camera.cameraFailed,
            cameraUndetermined: camera.access == .undetermined
        )
        #else
        V4ScanStage.resolve(phase: controller.phase, isRecognizing: controller.isRecognizing, cameraAvailable: false, cameraUndetermined: false)
        #endif
    }

    private var torchEnabled: Bool {
        #if canImport(UIKit)
        camera.hasTorch && camera.access == .authorized
        #else
        false
        #endif
    }

    @ViewBuilder private var cameraView: some View {
        #if canImport(UIKit)
        if camera.access == .authorized, !camera.cameraFailed {
            CameraPreviewView(session: camera.box.session)
        } else {
            V4ScanPlaceholderCamera()
        }
        #else
        V4ScanPlaceholderCamera()
        #endif
    }

    private func openAlbum() {
        #if canImport(UIKit)
        controller.reset()
        showPicker = true
        #endif
    }

    private func toggleTorch() {
        #if canImport(UIKit)
        if camera.hasTorch {
            controller.setTorchOn(!controller.torchOn)
        } else {
            controller.onFailure(.torchUnavailable)
        }
        #endif
    }

    /// 提示卡主按钮：相机未授权 → 请求或去系统设置；已识别 → 再次跳转；识别失败 → 重新扫描。
    private func primaryAction() {
        switch stage {
        case .cameraDenied(let undetermined):
            #if canImport(UIKit)
            if undetermined {
                Task { await camera.refresh() }
            } else {
                camera.openSettings()
            }
            #endif
        case .recognized, .recognizing:
            if case .recognized(let result) = controller.phase { navigate(to: result) }
        case .failed:
            if case .notRecognized(let failure) = controller.phase { retry(failure) } else { restart() }
        case .scanning:
            break
        }
    }

    private func retry(_ failure: ScanFailure) {
        #if canImport(UIKit)
        if failure == .cameraPermissionRequired, camera.access == .denied {
            camera.openSettings()
            return
        }
        #endif
        restart()
    }

    // MARK: 相册识别

    #if canImport(UIKit)
    private func recognize(image: CGImage?) {
        guard let image else {
            controller.onFailure(.imageReadFailed)
            return
        }
        let text = QrImageCodec.decode(image)
        controller.onDecodedText(text)
    }
    #endif
}

private extension ScanResult {
    var titleKey: String {
        switch self {
        case .loginSession: "login_request_recognized"
        case .group: "discover_scan_group_recognized"
        case .user: "scan_completed"
        }
    }

    var detailKey: String {
        switch self {
        case .loginSession: "review_login_request"
        case .group: "discover_scan_group_hint"
        case .user: "scan_completed"
        }
    }
}

/// 群二维码占位页（没有加群页依赖时使用，v4 外观）：识别到群码但当前不能加群。
struct ScanGroupPlaceholderView: View {
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("discover_scan_group_recognized"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4ScanGroupPlaceholderContent()
        }
        .accessibilityIdentifier("scan-group-placeholder")
    }
}

struct V4ScanGroupPlaceholderContent: View {
    var body: some View {
        V4EmptyState(
            icon: "users",
            title: RedCodeL10n.string("discover_scan_group_recognized"),
            message: RedCodeL10n.string("discover_scan_group_unavailable")
        )
    }
}

// MARK: - 扫码名片确认页

/// 扫码识别到用户（v4 外观，原型 `scan/user` 的名片卡做成整页）：头像、昵称、账号，按关系显示“添加好友”或状态说明。
/// 发送好友申请与关系推导沿用 `ScannedUserCardController`。
struct ScannedUserCardView: View {
    @StateObject private var controller: ScannedUserCardController
    let services: DiscoverServices
    let token: String?
    @Environment(\.dismiss) private var dismiss

    init(controller: ScannedUserCardController, services: DiscoverServices, token: String?) {
        _controller = StateObject(wrappedValue: controller)
        self.services = services
        self.token = token
    }

    var body: some View {
        let card = controller.user.card
        V4ContactsSubpage(title: RedCodeL10n.string("discover_card_title"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4ScannedUserCardContent(
                avatar: V4RemoteUserAvatar(
                    userID: card.id,
                    name: card.displayName,
                    objectKey: nil,
                    avatarURL: card.avatarURL,
                    size: 88,
                    source: V4RemoteUserAvatar.Source(services: services, token: token)
                ),
                name: card.displayName,
                username: card.username,
                relation: controller.user.relation,
                isSending: controller.isSending,
                canSend: controller.canSendRequest,
                errorMessage: controller.errorMessage,
                onAdd: { Task { await controller.sendFriendRequest() } },
                onRescan: { dismiss() }
            )
        }
        .accessibilityIdentifier("scan-user-card")
    }
}

struct V4ScannedUserCardContent<Avatar: View>: View {
    let avatar: Avatar
    let name: String
    let username: String
    let relation: ScanUserRelation
    let isSending: Bool
    let canSend: Bool
    let errorMessage: String?
    let onAdd: () -> Void
    let onRescan: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            VStack(spacing: 0) {
                avatar
                Text(verbatim: name)
                    .font(theme.font(.xl, weight: .bold))
                    .foregroundColor(theme.colors.text)
                    .lineLimit(2)
                    .multilineTextAlignment(.center)
                    .padding(.top, 12)
                Text(verbatim: RedCodeL10n.format("discover_card_account_format", username))
                    .font(theme.font(.md))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
                    .padding(.top, 4)
            }
            .frame(maxWidth: .infinity)
            .padding(.vertical, 24)
            .padding(.horizontal, 20)
            .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.lg, style: .continuous).fill(theme.surfaces.section))
            .padding(.horizontal, 16)
            .padding(.top, 8)
            .padding(.bottom, 14)

            if let errorMessage {
                V4InlineNotice(text: errorMessage, isError: true, identifier: "scan-card-error")
            }
            if relation == .none {
                V4ButtonStack {
                    V4WideButton(
                        title: RedCodeL10n.string(isSending ? "discover_card_sending" : "discover_card_add_friend"),
                        icon: "user",
                        busy: isSending,
                        identifier: "scan-card-add-friend",
                        action: onAdd
                    )
                    .disabled(!canSend)
                }
            } else {
                V4NoteBar(icon: noteIcon, text: RedCodeL10n.string(noteKey))
                    .accessibilityIdentifier("scan-card-note")
            }
            V4LinkButton(title: RedCodeL10n.string("back_to_scan"), size: .md, identifier: "scan-card-rescan", action: onRescan)
                .frame(maxWidth: .infinity)
        }
    }

    private var noteIcon: String {
        switch relation {
        case .outgoingPending: "clock"
        case .friend: "check"
        case .isSelf: "qr"
        case .incomingPending, .none: "user"
        }
    }

    private var noteKey: String {
        switch relation {
        case .outgoingPending: "discover_card_request_sent"
        case .friend: "discover_card_is_friend"
        case .incomingPending: "discover_card_incoming_pending"
        case .isSelf: "discover_card_is_self"
        case .none: "discover_card_add_friend"
        }
    }
}

// MARK: - 扫码登录确认页

/// 扫码登录电脑端（v4 外观，原型 `qr-login`）：电脑图标 + 说明、安全提醒、“确认登录 / 拒绝”；
/// 结果态（已确认 / 已拒绝 / 已过期 / 加载失败）用 v4 空态。状态机与请求沿用 `QrLoginConfirmController`（不轮询）。
struct QrLoginConfirmView: View {
    @StateObject private var controller: QrLoginConfirmController
    @Environment(\.dismiss) private var dismiss

    init(controller: QrLoginConfirmController) {
        _controller = StateObject(wrappedValue: controller)
    }

    var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("confirm_login"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4QrLoginConfirmContent(
                phase: controller.phase,
                errorMessage: controller.errorMessage,
                isSubmitting: controller.isSubmitting,
                onConfirm: { Task { await controller.confirm(deviceName: Self.deviceName) } },
                onReject: { Task { await controller.reject() } },
                onRetry: { Task { await controller.refresh() } }
            )
        }
        .task { await controller.refresh() }
        .accessibilityIdentifier("qr-confirm-screen")
    }

    private static var deviceName: String? {
        #if canImport(UIKit)
        UIDevice.current.model
        #else
        ClientPlatform.current.defaultDeviceName
        #endif
    }
}

struct V4QrLoginConfirmContent: View {
    let phase: QrConfirmPhase
    let errorMessage: String?
    let isSubmitting: Bool
    let onConfirm: () -> Void
    let onReject: () -> Void
    let onRetry: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        switch phase {
        case .loading:
            V4Loading()
        case .pending:
            pending
        case .confirmed:
            result(icon: "check", title: "login_confirmed", message: "desktop_now_signed_in", tone: .normal)
        case .rejected:
            result(icon: "close", title: "login_rejected", message: "login_request_invalid", tone: .error)
        case .expired:
            result(icon: "clock", title: "login_request_expired", message: "qr_expired_rescan", tone: .normal)
        case .error:
            V4EmptyState(
                icon: "alert",
                title: RedCodeL10n.string("login_request_load_failed"),
                message: errorMessage,
                actionTitle: RedCodeL10n.string("retry"),
                tone: .error,
                action: onRetry
            )
            .accessibilityIdentifier("qr-confirm-error-state")
        }
    }

    private func result(icon: String, title: String, message: String, tone: V4EmptyState.Tone) -> some View {
        V4EmptyState(icon: icon, title: RedCodeL10n.string(title), message: RedCodeL10n.string(message), tone: tone)
            .accessibilityIdentifier("qr-confirm-result")
    }

    private var pending: some View {
        VStack(spacing: 0) {
            VStack(spacing: 8) {
                V4Icon("laptop", points: 40)
                    .foregroundColor(theme.accent.accent)
                    .frame(width: 84, height: 84)
                    .background(Circle().fill(theme.accent.accentSoft))
                    .padding(.bottom, 6)
                Text(verbatim: RedCodeL10n.string("desktop_login_request"))
                    .font(theme.font(.xl, weight: .bold))
                    .foregroundColor(theme.colors.text)
                    .multilineTextAlignment(.center)
                Text(verbatim: RedCodeL10n.string("desktop_login_summary"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .frame(maxWidth: .infinity)
            .padding(EdgeInsets(top: 18, leading: 32, bottom: 20, trailing: 32))

            V4NoteBar(
                icon: "shield",
                text: RedCodeL10n.string("confirm_your_request") + "\n" + RedCodeL10n.string("do_not_confirm_unknown"),
                warn: true
            )

            if let errorMessage {
                V4InlineNotice(text: errorMessage, isError: true, identifier: "qr-confirm-error")
            }
            V4ButtonStack {
                V4WideButton(
                    title: RedCodeL10n.string("confirm_login"),
                    busy: isSubmitting,
                    identifier: "qr-confirm-confirm",
                    action: onConfirm
                )
                .disabled(isSubmitting)
                V4WideButton(
                    title: RedCodeL10n.string(isSubmitting ? "discover_processing" : "discover_reject"),
                    kind: .ghost,
                    identifier: "qr-confirm-reject",
                    action: onReject
                )
                .disabled(isSubmitting)
            }
            Text(verbatim: RedCodeL10n.string("qr_confirm_reject_caption"))
                .font(theme.font(.xs))
                .foregroundColor(theme.colors.textSecondary)
                .multilineTextAlignment(.center)
                .lineSpacing(3)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.horizontal, 32)
        }
        .accessibilityIdentifier("qr-confirm-pending")
    }
}

// MARK: - 相册选图

#if canImport(UIKit)
private struct UncheckedImageBox: @unchecked Sendable {
    let image: CGImage?
}

/// 系统相册选择器（PHPicker，无需相册读权限）；回调 nil 表示读取失败，用户取消不回调。
struct PhotoQrPicker: UIViewControllerRepresentable {
    let onResult: @MainActor (CGImage?) -> Void
    @Environment(\.dismiss) private var dismiss

    func makeCoordinator() -> Coordinator { Coordinator(parent: self) }

    func makeUIViewController(context: Context) -> PHPickerViewController {
        var configuration = PHPickerConfiguration()
        configuration.filter = .images
        configuration.selectionLimit = 1
        let picker = PHPickerViewController(configuration: configuration)
        picker.delegate = context.coordinator
        return picker
    }

    func updateUIViewController(_ controller: PHPickerViewController, context: Context) {
        context.coordinator.parent = self
    }

    @MainActor
    final class Coordinator: NSObject, PHPickerViewControllerDelegate {
        var parent: PhotoQrPicker
        init(parent: PhotoQrPicker) { self.parent = parent }

        func picker(_ picker: PHPickerViewController, didFinishPicking results: [PHPickerResult]) {
            let dismiss = parent.dismiss
            let onResult = parent.onResult
            guard let provider = results.first?.itemProvider else {
                dismiss()
                return
            }
            guard provider.canLoadObject(ofClass: UIImage.self) else {
                dismiss()
                Task { @MainActor in onResult(nil) }
                return
            }
            provider.loadObject(ofClass: UIImage.self) { [weak self] object, _ in
                let box = UncheckedImageBox(image: (object as? UIImage)?.cgImage)
                Task { @MainActor in
                    let latestCallback = self?.parent.onResult ?? onResult
                    (self?.parent.dismiss ?? dismiss)()
                    latestCallback(box.image)
                }
            }
        }
    }
}
#endif
