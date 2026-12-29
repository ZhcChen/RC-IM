import SwiftUI
import RedCodeNetworking

/// 加入群聊（按群 ID，v4 外观，对齐 Android `GroupJoinScreen` 的流程）：
/// 群 ID 输入 → 查询结果卡 → 主按钮（申请/加入/打开群聊）与次按钮（暂不加入）。
/// 供目录页、扫码入口（批次 F）与链接加群复用：传入 `initialGroupID` 会自动查询一次。
public struct GroupJoinView: View {
    @StateObject private var controller: GroupJoinController
    @ObservedObject private var authController: AuthController
    @ObservedObject private var groupController: GroupManagementController
    private let onOpenChat: (ChatSummary) -> Void
    private let autoLookup: Bool

    @State private var idText: String
    @Environment(\.dismiss) private var dismiss

    /// - Parameters:
    ///   - controller: 用 `GroupManagementController.makeJoinController(initialGroupID:)` 创建。
    ///   - onOpenChat: 已是成员（或加入成功）后打开该群聊。
    public init(
        controller: GroupJoinController,
        authController: AuthController,
        groupController: GroupManagementController,
        onOpenChat: @escaping (ChatSummary) -> Void
    ) {
        let initial = controller.groupID
        _controller = StateObject(wrappedValue: controller)
        _authController = ObservedObject(wrappedValue: authController)
        _groupController = ObservedObject(wrappedValue: groupController)
        self.onOpenChat = onOpenChat
        _idText = State(initialValue: initial)
        autoLookup = GroupJoinLink.isValidGroupID(initial)
    }

    public var body: some View {
        V4GroupPage(title: groupL10n("group_join_title"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4GroupJoinByIDContent(
                idText: $idText,
                status: controller.status.map { status in
                    V4GroupJoinByIDStatus(
                        roomID: status.room.id,
                        name: RedCodeUserText.localizedConversationName(status.room.name),
                        description: status.room.description?.groupTrimmedNonEmpty,
                        presentation: GroupJoinPresentation(status: status),
                        reviewNote: status.request?.reviewMessage?.groupTrimmedNonEmpty
                    )
                },
                avatar: { status in
                    V4ChatAvatarView(
                        subject: .room(id: status.roomID), objectKey: nil, avatarURL: nil, name: status.name,
                        colorSeed: status.roomID, size: 56,
                        context: ChatAvatarContext(
                            token: authController.groupToken, mediaAPI: groupController.mediaAPI, avatarCache: groupController.avatarCache
                        )
                    )
                },
                message: Binding(get: { controller.message }, set: { controller.setMessage($0) }),
                errorKey: controller.error?.messageKey,
                isLoading: controller.isLoading,
                isBusy: controller.isBusy,
                isSubmitting: controller.isSubmitting,
                onLookup: { Task { await lookup() } },
                onPrimary: { action in
                    guard let status = controller.status else { return }
                    Task { await primary(action, status: status) }
                },
                onLater: { dismiss() }
            )
        }
        .onChange(of: idText) { value in
            let parsed = GroupJoinLink.groupID(from: value) ?? value.trimmingCharacters(in: .whitespacesAndNewlines)
            if parsed != controller.groupID {
                controller.setGroupID(parsed)
            }
            // 粘贴了链接/二维码内容时，输入框收敛为纯群 ID。
            if parsed != value, GroupJoinLink.isValidGroupID(parsed) {
                idText = parsed
            }
        }
        .task {
            if autoLookup, controller.status == nil, let token = authController.groupToken {
                await controller.refreshStatus(token: token)
            }
        }
    }

    private func lookup() async {
        guard let token = authController.groupToken else { return }
        await controller.refreshStatus(token: token)
    }

    private func primary(_ action: GroupJoinPresentation.Action, status: GroupJoinStatus) async {
        guard let token = authController.groupToken else { return }
        if action == .openChat {
            onOpenChat(chatSummary(for: status))
            return
        }
        await controller.performPrimaryAction(token: token)
        if controller.joinedRoomID != nil {
            // 加入成功：刷新我的群与目录，并直接进入群聊。
            try? await groupController.refreshGroups(token: token)
            await groupController.refreshDirectory(token: token)
            if let joined = controller.status {
                onOpenChat(chatSummary(for: joined))
            }
        }
    }

    private func chatSummary(for status: GroupJoinStatus) -> ChatSummary {
        ChatSummary(roomID: status.room.id, displayName: status.room.name, roomType: .group)
    }
}

/// 按群 ID 加群显示部件（v4 外观，011 T031 收尾）：群 ID 输入 + 查询，结果卡（头像、名称、简介）、状态说明、
/// 申请留言、主按钮（申请 / 加入 / 打开群聊）与“暂不加入”。邀请链接加群另见 `V4GroupJoinContent`。
struct V4GroupJoinByIDStatus {
    let roomID: String
    let name: String
    let description: String?
    let presentation: GroupJoinPresentation
    let reviewNote: String?
}

struct V4GroupJoinByIDContent<Avatar: View>: View {
    typealias Status = V4GroupJoinByIDStatus

    @Binding var idText: String
    let status: Status?
    @ViewBuilder let avatar: (Status) -> Avatar
    @Binding var message: String
    let errorKey: String?
    let isLoading: Bool
    let isBusy: Bool
    let isSubmitting: Bool
    let onLookup: () -> Void
    let onPrimary: (GroupJoinPresentation.Action) -> Void
    let onLater: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            V4FormField(
                label: groupL10n("group_id"),
                placeholder: groupL10n("group_id"),
                text: $idText,
                identifier: "group-join-id",
                onSubmit: onLookup
            )
            .disabled(isBusy)
            V4ButtonStack {
                V4WideButton(
                    title: groupL10n(isLoading ? "group_loading" : (status == nil ? "group_join_lookup" : "group_join_refresh")),
                    kind: .ghost,
                    busy: isLoading,
                    identifier: "group-join-lookup",
                    action: onLookup
                )
                .disabled(isBusy)
            }
            if let errorKey {
                V4InlineNotice(text: groupL10n(errorKey), isError: true, identifier: "group-join-error")
            }
            if let status {
                statusSection(status)
            }
        }
    }

    @ViewBuilder
    private func statusSection(_ status: Status) -> some View {
        HStack(alignment: .top, spacing: 12) {
            avatar(status)
            VStack(alignment: .leading, spacing: 3) {
                Text(verbatim: status.name)
                    .font(theme.font(.lg, weight: .semibold))
                    .foregroundColor(theme.colors.text)
                    .lineLimit(2)
                if let description = status.description {
                    Text(verbatim: description)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineLimit(4)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .padding(14)
        .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
        .padding(.horizontal, 16)
        .padding(.bottom, 14)
        .accessibilityIdentifier("group-join-card")
        if let hint = status.presentation.hint {
            V4NoteBar(icon: hint == .rejected ? "alert" : "info", text: groupL10n(hintKey(hint)), warn: hint == .rejected)
        }
        if let note = status.reviewNote {
            V4NoteBar(icon: "chats", text: note)
        }
        if status.presentation.canApply {
            V4GroupTextArea(
                placeholder: groupL10n("group_request_message_label"),
                text: $message,
                limit: GroupPresentation.joinMessageMaxLength,
                minHeight: 80,
                identifier: "group-join-message"
            )
            .padding(.bottom, 4)
        }
        V4ButtonStack {
            if let action = status.presentation.action {
                V4WideButton(
                    title: groupL10n(actionKey(action)),
                    busy: isSubmitting,
                    identifier: "group-join-primary",
                    action: { onPrimary(action) }
                )
                .disabled(isBusy)
            }
            if status.presentation.showsLater {
                V4LinkButton(title: groupL10n("group_join_later"), size: .md, secondary: true, identifier: "group-join-later", action: onLater)
            }
        }
    }

    private func hintKey(_ hint: GroupJoinPresentation.Hint) -> String {
        switch hint {
        case .member: return "group_join_member_hint"
        case .direct: return "group_join_direct_hint"
        case .approved: return "group_join_approved_hint"
        case .pending: return "group_join_pending_hint"
        case .rejected: return "group_request_rejected"
        }
    }

    private func actionKey(_ action: GroupJoinPresentation.Action) -> String {
        if isSubmitting { return "group_submitting" }
        switch action {
        case .openChat: return "group_join_open"
        case .reapply: return "group_join_reapply"
        case .apply: return "group_join_apply"
        case .join: return "group_join_title"
        }
    }
}
