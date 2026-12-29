import SwiftUI
import RedCodeCore
import RedCodeNetworking
#if canImport(PhotosUI) && canImport(UIKit)
import PhotosUI
import UIKit
#endif

/// 举报页（v4 外观，原型 `group/<id>/report`，011 T031 收尾；用户举报与群举报共用）：
/// 举报对象 + 原因单选 + 情况说明（≤ 500）+ 附带最近 20 条聊天记录（019 FR-033，默认勾选）+ 截图（直传，最多 4 张；
/// 勾选附带记录时可不传）+ 底部红色“提交举报”，成功后显示结果页。
/// 校验、上传、提交与错误文案沿用 `ReportController`。
public struct ReportView: View {
    @ObservedObject private var authController: AuthController
    @StateObject private var holder: ReportControllerHolder
    private let backLabel: String

    @Environment(\.dismiss) private var dismiss
    @State private var showPicker = false

    public init(
        target: ReportTarget,
        authController: AuthController,
        contactsController: ContactsController,
        backLabel: String = RedCodeL10n.string("contacts_back_to_contacts")
    ) {
        _authController = ObservedObject(wrappedValue: authController)
        _holder = StateObject(
            wrappedValue: ReportControllerHolder(controller: contactsController.makeReportController(target: target))
        )
        self.backLabel = backLabel
    }

    public var body: some View {
        Group {
            if let controller = holder.controller {
                ReportForm(
                    controller: controller,
                    title: RedCodeL10n.string(titleKey),
                    backLabel: backLabel,
                    onBack: { dismiss() },
                    onPickImages: { showPicker = true },
                    onSubmit: { await submit(controller) }
                )
            } else {
                V4ContactsSubpage(title: RedCodeL10n.string(titleKey), onBack: { dismiss() }, trailing: { EmptyView() }) {
                    V4EmptyState(icon: "alert", title: RedCodeL10n.string("contacts_report_unavailable"), tone: .error)
                }
            }
        }
        #if canImport(PhotosUI) && canImport(UIKit)
        .sheet(isPresented: $showPicker) {
            if let controller = holder.controller {
                ReportImagePicker(limit: max(controller.remainingScreenshotSlots, 1)) { payloads, failed in
                    Task { await handlePicked(payloads, failed: failed, controller: controller) }
                }
            }
        }
        #endif
    }

    private var titleKey: String {
        holder.controller?.target.type == .room ? "report_group" : "report_user"
    }

    private func submit(_ controller: ReportController) async {
        guard let token = authController.session?.token else {
            controller.showError(RedCodeL10n.string("contacts_login_required"))
            return
        }
        await controller.submit(token: token)
    }

    private func handlePicked(_ payloads: [ReportAttachmentPayload], failed: Bool, controller: ReportController) async {
        if failed && payloads.isEmpty {
            controller.showError(RedCodeL10n.string("report_screenshot_read_failed"))
            return
        }
        guard let token = authController.session?.token else {
            controller.showError(RedCodeL10n.string("contacts_login_required"))
            return
        }
        await controller.uploadScreenshots(payloads, token: token)
    }
}

/// 把可选的控制器包进 `@StateObject`：没有举报客户端时 `controller` 为 nil。
@MainActor
final class ReportControllerHolder: ObservableObject {
    let controller: ReportController?
    init(controller: ReportController?) { self.controller = controller }
}

/// 观察控制器并装配显示模型。
private struct ReportForm: View {
    @ObservedObject var controller: ReportController
    let title: String
    let backLabel: String
    let onBack: () -> Void
    let onPickImages: () -> Void
    let onSubmit: () async -> Void

    var body: some View {
        V4ReportContent(
            title: title,
            model: V4ReportModel(controller: controller),
            detail: Binding(get: { controller.detail }, set: { controller.updateDetail($0) }),
            backLabel: backLabel,
            actions: V4ReportContent.Actions(
                back: onBack,
                selectReason: { controller.selectReason($0) },
                pickImages: onPickImages,
                removeScreenshot: { controller.removeScreenshot(at: $0) },
                setIncludeRecent: { controller.setIncludeRecentMessages($0) },
                submit: { Task { await onSubmit() } }
            )
        )
    }
}

/// 举报页显示模型（无控制器，快照测试直接构造）。
struct V4ReportModel {
    var targetType: ReportTargetType
    var targetTitle: String
    var targetSubtitle: String?
    var reasons: [ReportReason]
    var selectedReason: ReportReason?
    var screenshots: [String]
    var remainingSlots: Int
    var isUploading = false
    var isSubmitting = false
    var canSubmit = false
    var errorMessage: String?
    var isSuccess = false
    /// 显示“附带最近 20 条聊天记录”勾选项（举报客户端支持带上下文的接口）。
    var showsIncludeRecent = false
    var includeRecent = false
    /// 截图可选（勾选附带记录时）：分组标题改为“截图（可选）”。
    var screenshotsOptional = false
}

extension V4ReportModel {
    @MainActor
    init(controller: ReportController) {
        self.init(
            targetType: controller.target.type,
            targetTitle: controller.target.title,
            targetSubtitle: controller.target.subtitle,
            reasons: controller.availableReasons,
            selectedReason: controller.reason,
            screenshots: controller.screenshots.map(\.name),
            remainingSlots: controller.remainingScreenshotSlots,
            isUploading: controller.isUploading,
            isSubmitting: controller.isSubmitting,
            canSubmit: controller.canSubmit,
            errorMessage: controller.errorMessage,
            isSuccess: controller.isSuccess,
            showsIncludeRecent: controller.supportsRecentMessages,
            includeRecent: controller.includeRecentMessages,
            screenshotsOptional: controller.screenshotsOptional
        )
    }
}

struct V4ReportContent: View {
    struct Actions {
        var back: () -> Void = {}
        var selectReason: (ReportReason) -> Void = { _ in }
        var pickImages: () -> Void = {}
        var removeScreenshot: (Int) -> Void = { _ in }
        var setIncludeRecent: (Bool) -> Void = { _ in }
        var submit: () -> Void = {}
    }

    let title: String
    let model: V4ReportModel
    @Binding var detail: String
    let backLabel: String
    let actions: Actions

    @Environment(\.v4Theme) private var theme

    var body: some View {
        if model.isSuccess {
            V4GroupPage(title: title, onBack: actions.back, trailing: { EmptyView() }) {
                success
            }
        } else {
            V4GroupPage(title: title, onBack: actions.back, trailing: { EmptyView() }) {
                form
            } footer: {
                V4GroupFooter {
                    V4WideButton(
                        title: RedCodeL10n.string(model.isSubmitting ? "contacts_submitting" : "submit_report"),
                        kind: .danger,
                        busy: model.isSubmitting,
                        identifier: "report-submit",
                        action: actions.submit
                    )
                    .disabled(!model.canSubmit)
                }
            }
            .accessibilityIdentifier("report-form")
        }
    }

    private var success: some View {
        V4EmptyState(
            icon: "check",
            title: RedCodeL10n.string("report_submitted"),
            message: RedCodeL10n.string("report_success_description"),
            actionTitle: backLabel,
            action: actions.back
        )
        .accessibilityIdentifier("report-success")
    }

    private var form: some View {
        VStack(spacing: 0) {
            targetHead
            V4Section(RedCodeL10n.string("report_reason")) {
                ForEach(Array(model.reasons.enumerated()), id: \.element) { index, reason in
                    V4SettingsRow(
                        RedCodeL10n.string(reason.localizationKey),
                        trailing: .check(model.selectedReason == reason),
                        separator: index > 0
                    ) { actions.selectReason(reason) }
                    .accessibilityAddTraits(model.selectedReason == reason ? .isSelected : [])
                    .accessibilityIdentifier("report-reason-\(reason.rawValue)")
                }
            }
            sectionTitle(RedCodeL10n.string("report_detail"))
            V4GroupTextArea(
                placeholder: RedCodeL10n.string("report_detail_hint"),
                text: $detail,
                limit: ReportController.detailLimit,
                minHeight: 110,
                identifier: "report-detail"
            )
            .padding(.bottom, 14)
            if model.showsIncludeRecent {
                V4Section(footer: RedCodeL10n.string("v4_report_include_recent_footer")) {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_report_include_recent"),
                        leading: .tinted("chats", .blue),
                        trailing: .check(model.includeRecent)
                    ) { actions.setIncludeRecent(!model.includeRecent) }
                    .accessibilityAddTraits(model.includeRecent ? .isSelected : [])
                    .accessibilityIdentifier("report-include-recent")
                }
            }
            V4Section(
                RedCodeL10n.string(model.screenshotsOptional ? "v4_report_screenshots_optional" : "report_screenshots"),
                // “至少 1 张”只在截图必填时显示。
                footer: model.screenshotsOptional ? nil : RedCodeL10n.string("report_screenshot_limit")
            ) {
                ForEach(Array(model.screenshots.enumerated()), id: \.offset) { index, name in
                    HStack(spacing: 12) {
                        V4Icon("image", size: .sm)
                            .foregroundColor(.white)
                            .frame(width: 30, height: 30)
                            .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(V4IconTint.blue.color))
                        Text(verbatim: name)
                            .font(theme.font(.md))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                            .truncationMode(.middle)
                            .frame(maxWidth: .infinity, alignment: .leading)
                        Button { actions.removeScreenshot(index) } label: {
                            V4Icon("close", size: .sm)
                                .foregroundColor(theme.colors.textSecondary)
                                .frame(width: 32, height: 32)
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .disabled(model.isUploading)
                        .accessibilityLabel(Text(verbatim: RedCodeL10n.string("contacts_remove")))
                        .accessibilityIdentifier("report-remove-file-\(index)")
                    }
                    .padding(.horizontal, 14)
                    .frame(minHeight: 46)
                    .overlay(alignment: .top) {
                        if index > 0 { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 56) }
                    }
                    .accessibilityIdentifier("report-file-\(index)")
                }
                addScreenshotRow
            }
            if let message = model.errorMessage {
                V4InlineNotice(text: message, isError: true, identifier: "report-error")
            }
        }
    }

    private var addScreenshotRow: some View {
        let canAdd = !model.isUploading && model.remainingSlots > 0
        return Button(action: actions.pickImages) {
            HStack(spacing: 12) {
                Group {
                    if model.isUploading {
                        V4Spinner(size: 18)
                    } else {
                        V4Icon("plus", size: .md)
                    }
                }
                .frame(width: 30, height: 30)
                Text(verbatim: RedCodeL10n.string(model.isUploading ? "contacts_uploading" : "contacts_add_screenshots"))
                    .font(theme.font(.md))
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
            .foregroundColor(theme.accent.accent)
            .padding(.horizontal, 14)
            .frame(minHeight: 46)
            .contentShape(Rectangle())
            .overlay(alignment: .top) {
                if !model.screenshots.isEmpty {
                    Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 56)
                }
            }
        }
        .buttonStyle(V4RowPressStyle())
        .disabled(!canAdd)
        .opacity(canAdd || model.isUploading ? 1 : 0.4)
        .accessibilityIdentifier("report-add-screenshots")
    }

    /// 举报对象（原型 `.gx-mhead`）：头像 48 + 名称 + 说明。
    private var targetHead: some View {
        HStack(spacing: 12) {
            V4Avatar(name: model.targetTitle, size: 48)
            VStack(alignment: .leading, spacing: 2) {
                Text(verbatim: RedCodeL10n.string("report_target"))
                    .font(theme.font(.xs))
                    .foregroundColor(theme.colors.textSecondary)
                Text(verbatim: model.targetTitle)
                    .font(theme.font(.md, weight: .semibold))
                    .foregroundColor(theme.colors.text)
                    .lineLimit(1)
                if let subtitle = model.targetSubtitle {
                    Text(verbatim: subtitle)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineLimit(1)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .padding(14)
        .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
        .padding(.horizontal, 16)
        .padding(.top, 8)
        .padding(.bottom, 2)
    }

    private func sectionTitle(_ text: String) -> some View {
        Text(verbatim: text.uppercased())
            .font(theme.font(.sm))
            .foregroundColor(theme.colors.textSecondary)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(EdgeInsets(top: 0, leading: 32, bottom: 6, trailing: 32))
    }
}

// MARK: - 截图格式策略（纯逻辑，可单测）

/// 服务端 `REPORT_ATTACHMENT_ALLOWED_TYPES` 的图片类型与 10MB 上限。
public enum ReportAttachmentPolicy {
    public static let maxBytes = 10 * 1024 * 1024
    private static let allowed: [String: (mime: String, ext: String)] = [
        "public.png": ("image/png", "png"),
        "public.jpeg": ("image/jpeg", "jpg"),
        "org.webmproject.webp": ("image/webp", "webp"),
        "com.compuserve.gif": ("image/gif", "gif"),
        "public.heic": ("image/heic", "heic"),
        "public.heif": ("image/heif", "heif"),
    ]

    /// 类型标识符对应的允许 MIME 与扩展名；不在白名单（如 TIFF、RAW）返回 nil，需转成 JPEG。
    public static func format(forTypeIdentifier identifier: String) -> (mime: String, ext: String)? {
        allowed[identifier]
    }

    public static func fileName(index: Int, ext: String) -> String {
        "screenshot-\(index + 1).\(ext)"
    }

    /// 原始数据可直接上传：格式在白名单内且不超过上限。
    public static func canUploadOriginal(typeIdentifier: String, byteCount: Int) -> Bool {
        format(forTypeIdentifier: typeIdentifier) != nil && byteCount > 0 && byteCount <= maxBytes
    }
}

#if canImport(PhotosUI) && canImport(UIKit)
/// iOS 15 兼容的相册图片选择器（PHPicker，仅图片）。回调在主线程，参数为转换后的载荷与是否有读取失败。
struct ReportImagePicker: UIViewControllerRepresentable {
    let limit: Int
    let onFinish: ([ReportAttachmentPayload], Bool) -> Void

    @Environment(\.dismiss) private var dismiss

    func makeUIViewController(context: Context) -> PHPickerViewController {
        var configuration = PHPickerConfiguration()
        configuration.selectionLimit = limit
        configuration.filter = .images
        let controller = PHPickerViewController(configuration: configuration)
        controller.delegate = context.coordinator
        return controller
    }

    func updateUIViewController(_ uiViewController: PHPickerViewController, context: Context) {
        context.coordinator.parent = self
    }

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    final class Coordinator: NSObject, PHPickerViewControllerDelegate {
        var parent: ReportImagePicker
        init(_ parent: ReportImagePicker) { self.parent = parent }

        func picker(_ picker: PHPickerViewController, didFinishPicking results: [PHPickerResult]) {
            let parent = parent
            parent.dismiss()
            guard !results.isEmpty else { return }
            Task {
                var payloads: [ReportAttachmentPayload] = []
                var failed = false
                for (index, result) in results.enumerated() {
                    if let payload = await Self.payload(from: result.itemProvider, index: index) {
                        payloads.append(payload)
                    } else {
                        failed = true
                    }
                }
                await MainActor.run { parent.onFinish(payloads, failed) }
            }
        }

        private static func payload(from provider: NSItemProvider, index: Int) async -> ReportAttachmentPayload? {
            guard let identifier = provider.registeredTypeIdentifiers.first(where: {
                UTType($0)?.conforms(to: .image) == true
            }) else { return nil }
            let data: Data? = await withCheckedContinuation { continuation in
                provider.loadDataRepresentation(forTypeIdentifier: identifier) { data, _ in
                    continuation.resume(returning: data)
                }
            }
            guard let data, !data.isEmpty else { return nil }
            if ReportAttachmentPolicy.canUploadOriginal(typeIdentifier: identifier, byteCount: data.count),
               let format = ReportAttachmentPolicy.format(forTypeIdentifier: identifier) {
                return ReportAttachmentPayload(
                    fileName: ReportAttachmentPolicy.fileName(index: index, ext: format.ext),
                    contentType: format.mime,
                    data: data
                )
            }
            // 白名单外格式或超限：转成 JPEG，必要时逐级降质量。
            guard let image = UIImage(data: data) else { return nil }
            for quality in [0.85, 0.6, 0.4] as [CGFloat] {
                if let jpeg = image.jpegData(compressionQuality: quality), jpeg.count <= ReportAttachmentPolicy.maxBytes {
                    return ReportAttachmentPayload(
                        fileName: ReportAttachmentPolicy.fileName(index: index, ext: "jpg"),
                        contentType: "image/jpeg",
                        data: jpeg
                    )
                }
            }
            return nil
        }
    }
}
#endif
