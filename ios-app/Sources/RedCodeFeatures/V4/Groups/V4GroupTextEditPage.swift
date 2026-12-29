import SwiftUI
import RedCodeNetworking

// 群名称 / 群简介编辑（v4 外观，原型 `group/<id>/name`、`group/<id>/desc`，011 T031 收尾），替换 v3 `GroupTextEditView`。
// 提交规则沿用 v3：名称与简介一并提交（只改一项时另一项取当前值），名称不能为空、简介可留空，成功后更新会话列表名称并返回。

enum V4GroupTextField: Equatable {
    case name
    case description

    var titleKey: String { self == .name ? "group_name" : "group_description" }
    var placeholderKey: String { self == .name ? "group_edit_name_placeholder" : "group_edit_description_placeholder" }
    var allowsBlank: Bool { self == .description }
}

struct V4GroupTextEditView: View {
    let host: V4GroupHost
    let field: V4GroupTextField
    @ObservedObject private var controller: GroupManagementController
    @State private var text = ""
    @State private var seeded = false
    @Environment(\.dismiss) private var dismiss

    init(host: V4GroupHost, field: V4GroupTextField) {
        self.host = host
        self.field = field
        _controller = ObservedObject(wrappedValue: host.controller)
    }

    private var canSave: Bool {
        host.policy.canEditInfo && !controller.isSaving
            && (field.allowsBlank || !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
    }

    var body: some View {
        V4GroupTextEditContent(
            field: field,
            text: $text,
            avatar: host.avatars.room(
                host.roomID, controller.currentGroup?.name ?? host.chat.displayName,
                objectKey: host.chat.avatarObjectKey, url: host.chat.avatarURL, size: 72
            ),
            canSave: canSave,
            isSaving: controller.isSaving,
            errorMessage: controller.errorMessage,
            onBack: { dismiss() },
            onSave: { Task { await save() } }
        )
        .onAppear { controller.clearError() }
        .task {
            guard !seeded else { return }
            seeded = true
            switch field {
            case .name: text = controller.currentGroup?.name ?? ""
            case .description: text = controller.roomDescription ?? ""
            }
        }
    }

    private func save() async {
        guard host.policy.canEditInfo, let token = host.authController.groupToken else { return }
        let name = field == .name ? text : (controller.currentGroup?.name ?? "")
        let description = field == .description ? text : (controller.roomDescription ?? "")
        do {
            let updated = try await controller.updateRoomInfo(
                roomID: host.roomID, name: name, description: description, token: token
            )
            try? host.chatListController.updateLocalChat(roomID: host.roomID, displayName: updated.displayName)
            dismiss()
        } catch {
            // 控制器已记录错误，页面显示提示条。
        }
    }
}

/// 显示部件：名称页顶部群头像 + 单行输入，简介页多行输入；顶栏右侧“保存”。
struct V4GroupTextEditContent<Avatar: View>: View {
    let field: V4GroupTextField
    @Binding var text: String
    let avatar: Avatar
    let canSave: Bool
    let isSaving: Bool
    let errorMessage: String?
    let onBack: () -> Void
    let onSave: () -> Void

    var body: some View {
        V4GroupPage(
            title: RedCodeL10n.string(field.titleKey),
            onBack: onBack,
            trailing: {
                V4BarButton(.text(RedCodeL10n.string("save")), action: onSave)
                    .disabled(!canSave)
                    .opacity(canSave ? 1 : 0.4)
                    .accessibilityIdentifier("group-text-save")
            }
        ) {
            VStack(spacing: 0) {
                if field == .name {
                    avatar
                        .frame(maxWidth: .infinity)
                        .padding(.top, 12)
                        .padding(.bottom, 18)
                    V4FormField(
                        label: RedCodeL10n.string(field.titleKey),
                        placeholder: RedCodeL10n.string(field.placeholderKey),
                        text: $text,
                        identifier: "group-text-field",
                        submitLabel: .done,
                        onSubmit: { if canSave { onSave() } }
                    )
                } else {
                    Color.clear.frame(height: 12)
                    V4GroupTextArea(
                        placeholder: RedCodeL10n.string(field.placeholderKey),
                        text: $text,
                        minHeight: 150,
                        identifier: "group-text-field"
                    )
                }
                if isSaving {
                    V4Spinner(size: 18).padding(.top, 14)
                }
                if let errorMessage {
                    V4InlineNotice(text: errorMessage, isError: true, identifier: "group-text-error")
                        .padding(.top, 14)
                }
            }
        }
        .accessibilityIdentifier("group-text-edit-\(field == .name ? "name" : "description")")
    }
}
