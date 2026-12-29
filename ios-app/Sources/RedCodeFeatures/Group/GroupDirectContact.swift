import SwiftUI
import RedCodeNetworking

// 群内直接联系（群设置 `member_can_contact_admins`）：
// 普通成员在开关开启时点群主/管理员、群主/管理员点任何其他成员 → 简易资料卡 →「发消息」直接进入私聊（无需先加好友）。
// 可点击判定见 `GroupPolicy.canDirectContact`；本文件只负责资料卡与打开私聊后的导航。

/// 资料卡展示对象：成员 + 显示名（好友备注优先）+ 群内角色。
struct GroupContactTarget: Identifiable, Equatable {
    let member: RoomMember
    let name: String
    let role: String?

    var id: String { member.userID }
}

/// 打开私聊所需的能力，由聊天详情注入（群设置 → 成员列表沿用同一份）。
struct GroupDirectContactActions {
    /// 好友备注 > 昵称 > 用户名。
    let displayName: @MainActor (RoomMember) -> String
    /// `POST /friends/{id}/chat` 拿到私聊会话并写入会话列表。
    let openChat: @MainActor (RoomMember) async throws -> ChatSummary
    /// 私聊页面（新的聊天详情）。
    let destination: @MainActor (ChatSummary) -> AnyView
    let avatarResolver: GroupAvatarResolver?
    let token: @MainActor () -> String?
    /// 后台开关「群成员资料仅群主/管理员可见」当前值（点普通成员时决定是否给受限提示）。
    var profileAdminOnly: @MainActor () -> Bool = { false }
    /// 当前账号的好友 userID（好友不受资料可见性限制）。
    var friendIDs: @MainActor () -> Set<String> = { [] }

    @MainActor
    func target(for member: RoomMember) -> GroupContactTarget {
        GroupContactTarget(member: member, name: displayName(member), role: member.role)
    }
}

/// 简易资料卡（v4 外观）：头像、显示名、角色标签、「发消息」。不提供加好友。
struct GroupMemberContactCard: View {
    let target: GroupContactTarget
    let token: String?
    let isOpening: Bool
    let errorText: String?
    let onSendMessage: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 12) {
            GroupAvatarView(
                kind: .user, id: target.member.userID, name: target.name,
                objectKey: target.member.avatarObjectKey, avatarURL: target.member.avatarURL,
                size: 80, token: token
            )
            .padding(.top, 28)
            Text(verbatim: target.name)
                .font(theme.font(.xl, weight: .bold))
                .foregroundColor(theme.colors.text)
                .lineLimit(2)
                .multilineTextAlignment(.center)
                .accessibilityIdentifier("group.contact-card.name")
            if GroupPolicy.isManagerRole(target.role), let role = target.role, let key = GroupPresentation.roleLabelKey(role) {
                V4GroupTag(text: groupL10n(key), kind: role == "owner" ? .owner : .admin)
                    .accessibilityIdentifier("group.contact-card.role")
            }
            if let errorText {
                V4InlineNotice(text: errorText, isError: true)
            }
            V4ButtonStack {
                V4WideButton(
                    title: groupL10n("group_contact_send_message"),
                    icon: "chats",
                    busy: isOpening,
                    identifier: "group.contact-card.send-message",
                    action: onSendMessage
                )
                .disabled(isOpening)
            }
            Spacer(minLength: 0)
        }
        .frame(maxWidth: .infinity)
        .background(theme.surfaces.grouped.ignoresSafeArea())
    }
}

/// 资料卡弹出 + 发消息后推入私聊：资料卡收起（onDismiss）后再导航，避免 sheet 收起动画吞掉 push。
struct GroupDirectContactPresenter: ViewModifier {
    @Binding var target: GroupContactTarget?
    let actions: GroupDirectContactActions?

    @State private var pendingChat: ChatSummary?
    @State private var openedChat: ChatSummary?
    @State private var isOpening = false
    @State private var errorText: String?
    @Environment(\.v4Theme) private var theme

    func body(content: Content) -> some View {
        content
            .sheet(item: $target, onDismiss: {
                errorText = nil
                if let pendingChat {
                    self.pendingChat = nil
                    openedChat = pendingChat
                }
            }) { target in
                GroupMemberContactCard(
                    target: target,
                    token: actions?.token(),
                    isOpening: isOpening,
                    errorText: errorText
                ) {
                    Task { await open(target) }
                }
                .environment(\.groupAvatarResolver, actions?.avatarResolver)
                .v4Theme(theme)
                .chatSheetDetentsFitContent()
            }
            .redcodeNavigationDestination(isPresented: Binding(
                get: { openedChat != nil },
                set: { if !$0 { openedChat = nil } }
            )) {
                if let openedChat, let actions {
                    actions.destination(openedChat)
                }
            }
    }

    private func open(_ contact: GroupContactTarget) async {
        guard let actions, !isOpening else { return }
        isOpening = true
        errorText = nil
        defer { isOpening = false }
        do {
            pendingChat = try await actions.openChat(contact.member)
            target = nil
        } catch {
            errorText = RedCodeUserText.message(for: error)
        }
    }
}

extension View {
    func groupDirectContact(target: Binding<GroupContactTarget?>, actions: GroupDirectContactActions?) -> some View {
        modifier(GroupDirectContactPresenter(target: target, actions: actions))
    }
}
