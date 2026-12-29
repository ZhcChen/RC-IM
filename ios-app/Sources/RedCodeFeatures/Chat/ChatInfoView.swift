import SwiftUI
import RedCodeCore
import RedCodeNetworking

/// 聊天信息页（v4 外观，011 T031 收尾；私聊顶栏进入）：对方头像 + 名称、免打扰、置顶会话、搜索聊天记录、聊天设置、
/// 清空聊天记录（二次确认）。免打扰 / 置顶直接走会话列表控制器，列表即时重排并显示图标；行为与 v3 相同。
/// T048：私聊另显示用户名 / 手机号（按对方隐私），并提供删除聊天（可同时为对方删除）、删除好友、拉黑、举报。
struct ChatInfoView: View {
    @Environment(\.redCodeChatSettingsDestination) private var chatSettingsDestination
    @Environment(\.dismiss) private var dismiss
    let chat: ChatSummary
    let title: String
    let avatarContext: ChatAvatarContext
    let searchDestination: (() -> AnyView)?
    @ObservedObject var chatListController: ChatListController
    let rooms: (any RoomAPIService)?
    let token: String?
    @ObservedObject var conversation: ChatConversationController
    @ObservedObject var authController: AuthController
    @ObservedObject var contactsController: ContactsController
    /// 删除聊天成功后关闭聊天页（由聊天页传入）。
    let onChatDeleted: (() -> Void)?
    /// 对方资料（用户名 / 手机号 / 关系 / 拉黑），与联系人资料页同一套接口。
    @StateObject private var card: UserCardController

    @State private var isClearConfirmPresented = false
    @State private var showReport = false
    @State private var showBlockConfirm = false
    @State private var showUnblockConfirm = false
    @State private var showDeleteFriendConfirm = false
    @State private var pendingDeleteChat: [ChatSummary] = []
    @State private var deleteChatForPeer = false
    @State private var toastMessage: String?
    @State private var route: V4ChatInfoRoute?
    @Environment(\.redCodeMessagingGaps) private var gaps
    /// 019：静音时长选择、对方简介、资料页分段。
    @State private var isMuteDurationPresented = false
    @State private var peerSignature: String?
    @State private var media: RoomMediaController?

    init(
        chat: ChatSummary,
        title: String,
        avatarContext: ChatAvatarContext,
        searchDestination: (() -> AnyView)?,
        chatListController: ChatListController,
        rooms: (any RoomAPIService)?,
        token: String?,
        conversation: ChatConversationController,
        authController: AuthController,
        contactsController: ContactsController,
        onChatDeleted: (() -> Void)? = nil
    ) {
        self.chat = chat
        self.title = title
        self.avatarContext = avatarContext
        self.searchDestination = searchDestination
        self.chatListController = chatListController
        self.rooms = rooms
        self.token = token
        self.conversation = conversation
        self.authController = authController
        self.contactsController = contactsController
        self.onChatDeleted = onChatDeleted
        _card = StateObject(wrappedValue: contactsController.makeUserCardController(
            seed: Self.peerSeed(chat: chat, contacts: contactsController.contacts)
        ))
    }

    /// 对方资料种子：好友用通讯录条目（含备注、头像），否则用会话里的对方 ID 与名称。
    static func peerSeed(chat: ChatSummary, contacts: [ContactSummary]) -> ContactProfileSeed {
        let peerID = chat.friendUserID ?? ""
        if let contact = contacts.first(where: { $0.userID == peerID }) {
            return ContactProfileSeed(contact: contact)
        }
        return ContactProfileSeed(userID: peerID, username: "", nickname: chat.displayName, avatarObjectKey: chat.avatarObjectKey)
    }

    /// 有可操作的对方（私聊、有对方 ID、对方未注销）。
    private var hasPeer: Bool {
        chat.roomType == .privateChat && !(chat.friendUserID ?? "").isEmpty && !liveChat.peerDeleted
    }

    private var peerModel: V4ChatInfoPeerModel {
        V4ChatInfoPeerModel.make(
            hasPeer: hasPeer,
            relation: card.relation,
            showsAccount: card.showsAccount,
            accountName: card.accountName,
            phone: card.visiblePhone,
            isBlocked: card.isBlocked,
            isSubmitting: card.isSubmitting,
            canDeleteChat: chat.roomType == .privateChat && token != nil
        )
    }

    /// 会话列表里的最新状态（置顶 / 免打扰可能在别处被改）；缺失时退回进入页面时的快照。
    private var liveChat: ChatSummary {
        chatListController.chats.first { $0.roomID == chat.roomID }
            ?? chatListController.archivedSummaries.first { $0.roomID == chat.roomID }
            ?? chat
    }

    var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("chat_information"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4ChatInfoContent(
                avatar: V4ChatAvatarView(chat: chat, title: title, size: 96, context: avatarContext),
                title: title,
                muted: mutedBinding,
                pinned: pinnedBinding,
                togglesEnabled: rooms != nil && token != nil,
                showsSearch: searchDestination != nil,
                showsChatSettings: chatSettingsDestination != nil,
                canClear: conversation.canClearHistory && !conversation.isClearing && chat.roomType != .favorite,
                errorMessage: conversation.errorMessage ?? chatListController.errorMessage,
                onOpen: { route = $0 },
                onClear: { isClearConfirmPresented = true },
                mutedUntilText: V4MuteDurationOptions.untilText(liveChat),
                signature: peerSignature
            )
            if chat.roomType == .privateChat, let api = gaps.api,
               gaps.entitlements?.entitlements.showsAutoTranslationSettings == true {
                V4RoomTranslationSection(chat: liveChat, api: api, token: token) { saved in
                    chatListController.applyTranslationPreference(saved)
                }
            }
            if chat.roomType == .privateChat {
                V4ChatInfoPeerIdentity(model: peerModel, onCopy: copy)
            }
            if chat.roomType != .favorite, let media {
                V4ChatMediaSection(controller: media, token: token, mediaAPI: gaps.mediaAPI, attachmentCache: gaps.attachmentCache)
            }
            if chat.roomType == .privateChat {
                V4ChatInfoPeerActions(model: peerModel, actions: .init(
                    report: { showReport = true },
                    block: { showBlockConfirm = true },
                    unblock: { showUnblockConfirm = true },
                    deleteFriend: { showDeleteFriendConfirm = true },
                    deleteChat: { pendingDeleteChat = [liveChat] }
                ))
            }
        }
        .v4ActionSheet(
            isPresented: $isMuteDurationPresented,
            title: RedCodeL10n.string("v4_mute_for"),
            actions: ChatMuteDuration.allCases.map { duration in
                V4SheetAction(V4MuteDurationOptions.title(duration)) { setMute(duration) }
            }
        )
        .task {
            if media == nil, chat.roomType != .favorite {
                // 每次请求取当前令牌（审查 L7）。
                let auth = authController
                media = RoomMediaController(
                    roomID: chat.roomID, api: gaps.api, messageCacheStore: gaps.messageCache,
                    token: { [weak auth] in auth?.session?.token }
                )
            }
            if chat.roomType == .privateChat, let api = gaps.api, let peer = chat.friendUserID, let token {
                peerSignature = try? await api.fetchSignature(userID: peer, token: token)
            }
        }
        .redcodeNavigationDestination(item: $route) { route in
            switch route {
            case .search: searchDestination?()
            case .settings: chatSettingsDestination?()
            }
        }
        .modifier(peerModals)
        .task {
            if hasPeer, let token { await card.load(token: token) }
        }
        .onChange(of: card.noticeMessage) { notice in
            if let notice {
                toastMessage = notice
                card.consumeNotice()
            }
        }
        .accessibilityIdentifier("chat-conversation-detail")
        .v4Toast($toastMessage)
        .task { await conversation.refreshPermission() }
        .onChange(of: conversation.didClearHistory) { cleared in
            guard cleared else { return }
            conversation.acknowledgeCleared()
            toastMessage = RedCodeL10n.string("chat_clear_history_done")
        }
        .alert(
            RedCodeL10n.string("chat_clear_history"),
            isPresented: $isClearConfirmPresented
        ) {
            Button(RedCodeL10n.string("chat_cancel"), role: .cancel) {}
            Button(RedCodeL10n.string("chat_clear"), role: .destructive) {
                guard let token else { return }
                Task { await conversation.clearHistory(token: token) }
            }
        } message: {
            Text(RedCodeL10n.string("chat_clear_history_warning"))
        }
    }

    private var peerModals: ChatInfoPeerModals {
        ChatInfoPeerModals(
            peerName: title,
            showReport: $showReport,
            showBlockConfirm: $showBlockConfirm,
            showUnblockConfirm: $showUnblockConfirm,
            showDeleteFriendConfirm: $showDeleteFriendConfirm,
            pendingDeleteChat: $pendingDeleteChat,
            deleteChatForPeer: $deleteChatForPeer,
            report: {
                AnyView(ReportView(
                    target: .user(id: chat.friendUserID ?? "", name: title, accountName: card.accountName),
                    authController: authController,
                    contactsController: contactsController,
                    backLabel: RedCodeL10n.string("chat_information")
                ))
            },
            onBlock: { Task { await block() } },
            onUnblock: { Task { await unblock() } },
            onDeleteFriend: { Task { await deleteFriend() } },
            onDeleteChat: { forPeer in Task { await deleteChat(forPeer: forPeer) } }
        )
    }

    private func copy(_ value: String, label: String) {
        V4GroupPasteboard.copy(value)
        toastMessage = RedCodeL10n.format("v4_contacts_copied", label)
    }

    private func block() async {
        guard let token else { return }
        showFailure(succeeded: await card.block(token: token))
    }

    private func unblock() async {
        guard let token else { return }
        showFailure(succeeded: await card.unblock(token: token))
    }

    /// 拉黑 / 解除拉黑失败时以 toast 提示（本页没有展示 `card.errorMessage` 的错误条，审查 M3）。
    private func showFailure(succeeded: Bool) {
        guard let message = Self.peerActionFailureToast(succeeded: succeeded, errorMessage: card.errorMessage) else { return }
        toastMessage = message
        card.clearError()
    }

    /// 对方操作（拉黑 / 解除拉黑）的失败提示：成功为 nil；失败优先用控制器记录的原因，没有时用通用文案。
    static func peerActionFailureToast(succeeded: Bool, errorMessage: String?) -> String? {
        guard !succeeded else { return nil }
        if let errorMessage, !errorMessage.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { return errorMessage }
        return RedCodeL10n.string("contacts_action_unavailable")
    }

    private func deleteFriend() async {
        guard let token, let peer = chat.friendUserID else { return }
        do {
            try await contactsController.deleteContact(userID: peer, token: token)
            await card.load(token: token)
            toastMessage = RedCodeL10n.string("v4_contacts_friend_deleted_toast")
        } catch {
            toastMessage = contactsController.errorMessage ?? RedCodeUserText.message(for: error)
        }
    }

    /// 删除聊天（019 `POST /chats/{id}/delete`，可勾选同时为对方删除）；成功后关闭信息页与聊天页回到列表。
    private func deleteChat(forPeer: Bool) async {
        guard let token else { return }
        let options = ChatDeleteConfirmation(chat: liveChat).options(deleteForPeer: forPeer)
        do {
            try await chatListController.deleteChatForMe(
                roomID: chat.roomID, options: options, messageCacheStore: gaps.messageCache, token: token
            )
            AppLog.info("chat", "chat deleted from info room=\(chat.roomID.prefix(8)) forBoth=\(options.forBoth)")
            // 聊天页随之关闭（信息页在它之上，一并出栈）；单独打开信息页时只关闭自己。
            if let onChatDeleted { onChatDeleted() } else { dismiss() }
        } catch {
            toastMessage = chatListController.errorMessage ?? RedCodeUserText.message(for: error)
        }
    }

    /// 019 FR-020：静音带时长（1 小时 / 8 小时 / 1 天 / 7 天 / 永久），取消静音直接生效。
    private func setMute(_ duration: ChatMuteDuration?) {
        guard let rooms, let token else { return }
        Task {
            do {
                try await chatListController.setMute(roomID: chat.roomID, duration: duration, using: rooms, token: token)
            } catch {
                toastMessage = chatListController.errorMessage ?? RedCodeUserText.message(for: error)
            }
        }
    }

    private var mutedBinding: Binding<Bool> {
        Binding(
            get: { liveChat.notificationMode == .muted },
            set: { muted in
                guard let rooms, let token else { return }
                if chatListController.messagingGapsAPI != nil {
                    if muted { isMuteDurationPresented = true } else { setMute(nil) }
                    return
                }
                Task {
                    try? await chatListController.setNotificationMode(
                        roomID: chat.roomID,
                        mode: muted ? .muted : .all,
                        using: rooms,
                        token: token
                    )
                }
            }
        )
    }

    private var pinnedBinding: Binding<Bool> {
        Binding(
            get: { liveChat.isPinned },
            set: { pinned in
                guard let rooms, let token else { return }
                Task {
                    try? await chatListController.setPinned(
                        roomID: chat.roomID,
                        pinned: pinned,
                        using: rooms,
                        token: token
                    )
                }
            }
        )
    }
}

/// 聊天信息显示部件。
enum V4ChatInfoRoute: String, Identifiable, Hashable {
    case search
    case settings
    var id: String { rawValue }
}

struct V4ChatInfoContent<Avatar: View>: View {
    typealias Route = V4ChatInfoRoute

    let avatar: Avatar
    let title: String
    @Binding var muted: Bool
    @Binding var pinned: Bool
    let togglesEnabled: Bool
    let showsSearch: Bool
    let showsChatSettings: Bool
    let canClear: Bool
    let errorMessage: String?
    let onOpen: (Route) -> Void
    let onClear: () -> Void
    /// 019：定时静音的到期提示；对方个人简介。
    var mutedUntilText: String? = nil
    var signature: String? = nil

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            VStack(spacing: 10) {
                avatar
                Text(verbatim: title)
                    .font(theme.font(.xl, weight: .bold))
                    .foregroundColor(theme.colors.text)
                    .lineLimit(1)
            }
            .frame(maxWidth: .infinity)
            .padding(.top, 8)
            .padding(.bottom, 20)
            .accessibilityIdentifier("chat-info-profile")

            if let signature {
                V4Section {
                    VStack(alignment: .leading, spacing: 1) {
                        Text(verbatim: signature)
                            .font(theme.font(.lg))
                            .foregroundColor(theme.colors.text)
                            .fixedSize(horizontal: false, vertical: true)
                        Text(verbatim: RedCodeL10n.string("v4_bio"))
                            .font(theme.font(.sm))
                            .foregroundColor(theme.colors.textSecondary)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(EdgeInsets(top: 10, leading: 14, bottom: 10, trailing: 14))
                }
                .accessibilityIdentifier("chat-info-signature")
            }

            V4Section {
                V4SettingsRow(
                    RedCodeL10n.string("chat_do_not_disturb"),
                    subtitle: mutedUntilText ?? RedCodeL10n.string("chat_do_not_disturb_description"),
                    leading: .tinted("mute", .red),
                    trailing: .toggle($muted)
                )
                .disabled(!togglesEnabled)
                .accessibilityIdentifier("chat-info-muted-toggle")
                V4SettingsRow(
                    RedCodeL10n.string("chat_pin_conversation"),
                    subtitle: RedCodeL10n.string("chat_pin_conversation_description"),
                    leading: .tinted("pin", .orange),
                    trailing: .toggle($pinned),
                    separator: true
                )
                .disabled(!togglesEnabled)
                .accessibilityIdentifier("chat-info-pinned-toggle")
            }
            if showsSearch || showsChatSettings {
                V4Section {
                    if showsSearch {
                        V4SettingsRow(
                            RedCodeL10n.string("chat_search_history"),
                            leading: .tinted("search", .blue),
                            trailing: .chevron
                        ) { onOpen(.search) }
                        .accessibilityIdentifier("chat-search-open")
                    }
                    if showsChatSettings {
                        V4SettingsRow(
                            RedCodeL10n.string("chat_settings"),
                            leading: .tinted("settings", .gray),
                            trailing: .chevron,
                            separator: showsSearch
                        ) { onOpen(.settings) }
                        .accessibilityIdentifier("chat-settings-open")
                    }
                }
            }
            V4Section {
                V4SettingsRow(RedCodeL10n.string("chat_clear_history"), leading: .tinted("trash", .red), tone: .danger, action: onClear)
                    .disabled(!canClear)
                    .opacity(canClear ? 1 : 0.4)
                    .accessibilityIdentifier("clear-history-action")
            }
            if let errorMessage {
                V4InlineNotice(text: errorMessage, isError: true, identifier: "chat-info-error")
            }
        }
    }
}

/// 由 App 根注入“聊天设置”页面构造（需要 App 级依赖），聊天详情只负责导航。
public struct RedCodeChatSettingsDestinationKey: EnvironmentKey {
    public nonisolated(unsafe) static var defaultValue: (() -> AnyView)? = nil
}

public extension EnvironmentValues {
    var redCodeChatSettingsDestination: (() -> AnyView)? {
        get { self[RedCodeChatSettingsDestinationKey.self] }
        set { self[RedCodeChatSettingsDestinationKey.self] = newValue }
    }
}

/// 私聊信息页的确认弹层与举报页（v4 玻璃确认面板，不用系统 alert）。
struct ChatInfoPeerModals: ViewModifier {
    let peerName: String
    @Binding var showReport: Bool
    @Binding var showBlockConfirm: Bool
    @Binding var showUnblockConfirm: Bool
    @Binding var showDeleteFriendConfirm: Bool
    @Binding var pendingDeleteChat: [ChatSummary]
    @Binding var deleteChatForPeer: Bool
    let report: () -> AnyView
    let onBlock: () -> Void
    let onUnblock: () -> Void
    let onDeleteFriend: () -> Void
    let onDeleteChat: (Bool) -> Void

    func body(content: Content) -> some View {
        content
            .redcodeNavigationDestination(isPresented: $showReport) { report() }
            .v4Sheet(isPresented: $showBlockConfirm) {
                confirm(
                    title: RedCodeL10n.format("contacts_block_title", peerName),
                    message: RedCodeL10n.string("contacts_block_description"),
                    confirmTitle: RedCodeL10n.string("contacts_block_user"),
                    identifier: "chat-info-block-confirm",
                    isPresented: $showBlockConfirm,
                    action: onBlock
                )
            }
            .v4Sheet(isPresented: $showUnblockConfirm) {
                confirm(
                    title: RedCodeL10n.format("mine_blocked_confirm_title", peerName),
                    message: RedCodeL10n.string("mine_blocked_confirm_body"),
                    confirmTitle: RedCodeL10n.string("mine_blocked_confirm_action"),
                    danger: false,
                    identifier: "chat-info-unblock-confirm",
                    isPresented: $showUnblockConfirm,
                    action: onUnblock
                )
            }
            .v4Sheet(isPresented: $showDeleteFriendConfirm) {
                confirm(
                    title: RedCodeL10n.format("contacts_delete_friend_title", peerName),
                    message: RedCodeL10n.string("contacts_delete_friend_description"),
                    confirmTitle: RedCodeL10n.string("contacts_delete_friend"),
                    identifier: "chat-info-delete-friend-confirm",
                    isPresented: $showDeleteFriendConfirm,
                    action: onDeleteFriend
                )
            }
            .v4Sheet(isPresented: Binding(
                get: { !pendingDeleteChat.isEmpty },
                set: { if !$0 { pendingDeleteChat = [] } }
            )) {
                V4ChatDeleteSheet(
                    pending: $pendingDeleteChat,
                    forPeer: $deleteChatForPeer,
                    multiTitle: RedCodeL10n.string("v4_chat_delete_title"),
                    onConfirm: { _, forPeer in onDeleteChat(forPeer) }
                )
            }
    }

    private func confirm(
        title: String,
        message: String,
        confirmTitle: String,
        danger: Bool = true,
        identifier: String,
        isPresented: Binding<Bool>,
        action: @escaping () -> Void
    ) -> some View {
        V4ConfirmPanel(
            title: title,
            message: message,
            isChecked: .constant(false),
            confirmTitle: confirmTitle,
            danger: danger,
            onConfirm: {
                isPresented.wrappedValue = false
                action()
            },
            onCancel: { isPresented.wrappedValue = false }
        )
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier(identifier)
    }
}
