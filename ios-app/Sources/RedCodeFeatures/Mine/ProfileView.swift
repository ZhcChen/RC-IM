import SwiftUI
import RedCodeNetworking

#if canImport(UIKit)
import UIKit
import PhotosUI
import UniformTypeIdentifiers

/// 头像选择器（PHPicker，只选一张图片，iOS 14+；系统选择器进程外运行，无需相册权限）。
struct AvatarPhotoPicker: UIViewControllerRepresentable {
    let onPicked: (Data?) -> Void
    let onFailed: () -> Void

    func makeUIViewController(context: Context) -> PHPickerViewController {
        var configuration = PHPickerConfiguration()
        configuration.filter = .images
        configuration.selectionLimit = 1
        let controller = PHPickerViewController(configuration: configuration)
        controller.delegate = context.coordinator
        return controller
    }

    func updateUIViewController(_ uiViewController: PHPickerViewController, context: Context) {
        context.coordinator.onPicked = onPicked
        context.coordinator.onFailed = onFailed
    }

    func makeCoordinator() -> Coordinator {
        Coordinator(onPicked: onPicked, onFailed: onFailed)
    }

    final class Coordinator: NSObject, PHPickerViewControllerDelegate {
        var onPicked: (Data?) -> Void
        var onFailed: () -> Void

        init(onPicked: @escaping (Data?) -> Void, onFailed: @escaping () -> Void) {
            self.onPicked = onPicked
            self.onFailed = onFailed
        }

        func picker(_ picker: PHPickerViewController, didFinishPicking results: [PHPickerResult]) {
            guard let provider = results.first?.itemProvider else {
                onPicked(nil)
                return
            }
            // 回调只在主队列调用；闭包本身捕获的是 SwiftUI 的主线程状态。
            nonisolated(unsafe) let onPicked = onPicked
            nonisolated(unsafe) let onFailed = onFailed
            provider.loadDataRepresentation(forTypeIdentifier: UTType.image.identifier) { data, error in
                DispatchQueue.main.async {
                    if let data, error == nil {
                        onPicked(data)
                    } else {
                        onFailed()
                    }
                }
            }
        }
    }
}
#endif

/// 编辑资料页（v4 外观，原型 `profile/edit`，011 T031 收尾）：头像（更换 → 确认弹窗 → 上传）、昵称（≤ 50）、账号只读、
/// 顶栏右侧“保存”。保存、头像压缩与上传、错误文案全部沿用 `ProfileController`。
struct ProfileView: View {
    @StateObject private var controller: ProfileController
    let media: MineMediaContext
    @State private var pickerVisible = false
    @Environment(\.dismiss) private var dismiss
    @Environment(\.redCodeMessagingGaps) private var gaps

    init(controller: @autoclosure @escaping () -> ProfileController, media: MineMediaContext) {
        _controller = StateObject(wrappedValue: controller())
        self.media = media
    }

    var body: some View {
        ZStack {
            V4ContactsSubpage(
                title: RedCodeL10n.string("mine_profile_title"),
                onBack: { dismiss() },
                trailing: {
                    V4BarButton(.text(RedCodeL10n.string(controller.isSaving ? "mine_profile_saving" : "save"))) {
                        Task { await controller.save() }
                    }
                    .disabled(!controller.canSave)
                    .opacity(controller.canSave ? 1 : 0.4)
                    .accessibilityIdentifier("profile-save")
                }
            ) {
                V4ProfileEditContent(
                    avatar: avatar,
                    nickname: Binding(get: { controller.nickname }, set: { controller.setNickname($0) }),
                    account: controller.user?.username ?? "-",
                    isBusy: controller.isBusy,
                    errorMessage: controller.pendingAvatar == nil ? controller.errorMessage : nil,
                    savedMessage: controller.savedMessage,
                    onChangeAvatar: { pickerVisible = true }
                )
                if let api = gaps.api, let user = controller.user {
                    V4BioEditor(api: api, userID: user.id, token: controller.accessToken)
                }
            }
            if let data = controller.pendingAvatar {
                V4CenteredOverlay {
                    V4AvatarConfirmPanel(
                        image: V4PlatformImage.from(data: data),
                        errorMessage: controller.errorMessage,
                        isUploading: controller.isUploadingAvatar,
                        onCancel: { controller.cancelAvatar() },
                        onConfirm: { Task { await controller.confirmAvatar() } }
                    )
                }
                .zIndex(2)
            }
        }
        .animation(V4Motion.standard, value: controller.pendingAvatar != nil)
        #if canImport(UIKit)
        .sheet(isPresented: $pickerVisible) {
            AvatarPhotoPicker(
                onPicked: { data in
                    pickerVisible = false
                    if let data { controller.prepareAvatar(from: data) }
                },
                onFailed: {
                    pickerVisible = false
                    controller.showAvatarError(RedCodeL10n.string("avatar_read_failed"))
                }
            )
        }
        #endif
        .accessibilityIdentifier("profile-screen")
    }

    private var avatar: V4RemoteUserAvatar {
        V4RemoteUserAvatar(
            userID: controller.user?.id ?? "",
            name: controller.nickname.isEmpty ? (controller.user?.displayName ?? "") : controller.nickname,
            objectKey: controller.user?.avatarObjectKey,
            avatarURL: controller.user?.avatarURL,
            size: 96,
            source: V4RemoteUserAvatar.Source(media: media)
        )
    }
}

/// 编辑资料显示部件（原型 `profileEdit`）：96 头像 + 相机角标 + “更换头像”、昵称输入（计数 n/50）、账号分组。
struct V4ProfileEditContent<Avatar: View>: View {
    let avatar: Avatar
    @Binding var nickname: String
    let account: String
    let isBusy: Bool
    let errorMessage: String?
    let savedMessage: String?
    let onChangeAvatar: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            VStack(spacing: 10) {
                Button(action: onChangeAvatar) {
                    avatar
                        .overlay(alignment: .bottomTrailing) {
                            V4Icon("camera", size: .sm)
                                .foregroundColor(.white)
                                .frame(width: 30, height: 30)
                                .background(Circle().fill(theme.accent.accent))
                                .overlay(Circle().stroke(theme.surfaces.grouped, lineWidth: 2))
                        }
                }
                .buttonStyle(V4PressScaleStyle(scale: 0.97))
                .disabled(isBusy)
                .accessibilityLabel(Text(verbatim: RedCodeL10n.string("mine_profile_change_avatar")))
                Group {
                    if isBusy {
                        V4Spinner(size: 18)
                    } else {
                        V4LinkButton(title: RedCodeL10n.string("mine_profile_change_avatar"), identifier: "profile-avatar-picker", action: onChangeAvatar)
                    }
                }
                .frame(minHeight: 30)
            }
            .frame(maxWidth: .infinity)
            .padding(.top, 12)
            .padding(.bottom, 18)

            V4FormField(
                label: RedCodeL10n.string("mine_profile_nickname"),
                placeholder: RedCodeL10n.string("mine_profile_nickname"),
                text: $nickname,
                suffix: "\(nickname.count)/\(ProfileController.maxNicknameLength)",
                identifier: "profile-nickname",
                submitLabel: .done
            )
            .padding(.bottom, 14)

            if let errorMessage {
                V4InlineNotice(text: errorMessage, isError: true, identifier: "profile-error")
            }
            if let savedMessage {
                V4InlineNotice(text: savedMessage, identifier: "profile-saved")
            }

            V4Section(RedCodeL10n.string("mine_profile_account")) {
                V4ValueRow(label: RedCodeL10n.string("v4_mine_username"), value: account, identifier: "profile-account")
            }
        }
    }
}

/// 头像确认弹窗（原 v3 底部确认层）：正方形裁剪预览、说明、取消 / 上传。
struct V4AvatarConfirmPanel: View {
    let image: Image?
    let errorMessage: String?
    let isUploading: Bool
    let onCancel: () -> Void
    let onConfirm: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4AlertPanel(
            title: RedCodeL10n.string("avatar_preview_title"),
            message: RedCodeL10n.string("avatar_preview_description"),
            width: 300,
            actions: [
                V4AlertAction(title: RedCodeL10n.string("cancel"), identifier: "profile-avatar-cancel") {
                    if !isUploading { onCancel() }
                },
                V4AlertAction(
                    title: RedCodeL10n.string(isUploading ? "uploading" : "avatar_confirm_upload"),
                    role: .primary,
                    identifier: "profile-avatar-confirm"
                ) {
                    if !isUploading { onConfirm() }
                },
            ]
        ) {
            VStack(spacing: 10) {
                Group {
                    if let image {
                        image.resizable().scaledToFill()
                    } else {
                        theme.surfaces.field
                    }
                }
                .frame(width: 200, height: 200)
                .clipShape(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous))
                .accessibilityIdentifier("profile-avatar-preview")
                if let errorMessage {
                    Text(verbatim: errorMessage)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.danger)
                        .multilineTextAlignment(.center)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            .padding(.bottom, 14)
        }
    }
}

/// 019 FR-022：个人简介（≤70 字，好友可见，跨端同步）。进入页面读取，单独保存；逻辑见共享 `UserBioController`。
struct V4BioEditor: View {
    @StateObject private var bio: UserBioController
    @Environment(\.v4Theme) private var theme

    init(api: any MessagingGapsAPIService, userID: String, token: String?) {
        _bio = StateObject(wrappedValue: UserBioController(api: api, userID: userID, token: { token }))
    }

    var body: some View {
        VStack(spacing: 0) {
            V4FormField(
                label: RedCodeL10n.string("v4_bio"),
                placeholder: RedCodeL10n.string("v4_bio_placeholder"),
                text: $bio.text,
                suffix: "\(bio.length)/\(UserBioController.maxLength)",
                identifier: "profile-bio",
                submitLabel: .done
            )
            HStack {
                Text(verbatim: RedCodeL10n.format("v4_bio_footer", UserBioController.maxLength))
                    .font(theme.font(.xs))
                    .foregroundColor(bio.isTooLong ? theme.colors.danger : theme.colors.textSecondary)
                Spacer(minLength: 8)
                V4LinkButton(title: RedCodeL10n.string("save"), identifier: "profile-bio-save") { Task { await bio.save() } }
                    .disabled(!bio.canSave)
                    .opacity(bio.canSave ? 1 : 0.4)
            }
            .padding(.horizontal, 20)
            .padding(.top, 4)
            if let notice = bio.notice {
                V4InlineNotice(text: notice, isError: bio.isError, identifier: "profile-bio-notice")
            }
        }
        .padding(.bottom, 14)
        .task { await bio.load() }
    }
}
