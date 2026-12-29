import SwiftUI
import RedCodeCore
import RedCodeNetworking
#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

/// 用户资料页（011 T028 v4 版，原型 `user/<id>`）：界面由 `V4UserProfileContent` 画；
/// 数据来自 `GET /users/{id}/card`（关系）、好友另取 `GET /users/{id}`（按隐私返回的手机号）、在线状态缓存（按隐私的最后在线）。
/// 操作沿用 v3：发消息 / 添加好友（验证消息）/ 通过申请 / 拒绝申请 / 备注 / 举报 / 加入黑名单 / 删除好友，另加移出黑名单
/// （与“黑名单”页同一接口）。
struct ContactProfileView: View {
    @ObservedObject private var authController: AuthController
    @ObservedObject private var contactsController: ContactsController
    @StateObject private var card: UserCardController
    private let actions: ContactProfileActions
    private let avatarContext: ChatAvatarContext

    @Environment(\.dismiss) private var dismiss
    @State private var showReport = false
    @State private var showRemark = false
    @State private var showMore = false
    @State private var showDeleteConfirmation = false
    @State private var showBlockConfirmation = false
    @State private var showUnblockConfirmation = false
    @State private var showRequestComposer = false
    @State private var requestDraft = ""
    @State private var toast: String?
    /// 019（T048）：个人简介、静音时长、媒体分段（有私聊会话的好友）。
    @Environment(\.redCodeMessagingGaps) private var gaps
    @State private var signature: String?
    @State private var showMuteDuration = false
    @State private var media: RoomMediaController?

    init(
        seed: ContactProfileSeed,
        authController: AuthController,
        contactsController: ContactsController,
        actions: ContactProfileActions,
        avatarContext: ChatAvatarContext = .empty
    ) {
        _authController = ObservedObject(wrappedValue: authController)
        _contactsController = ObservedObject(wrappedValue: contactsController)
        _card = StateObject(wrappedValue: contactsController.makeUserCardController(seed: seed))
        self.actions = actions
        self.avatarContext = avatarContext
    }

    /// 通讯录里的这位好友（含备注）；非好友为 nil。
    private var friend: ContactSummary? {
        contactsController.contacts.first { $0.userID == card.seed.userID }
    }

    private var isFriend: Bool { card.relation == .friend }

    /// 头部标题：好友备注优先，其余用名片昵称。
    private var displayName: String {
        isFriend ? (friend?.displayName ?? card.displayName) : card.displayName
    }

    var body: some View {
        V4ChatListReader(controller: gaps.chatList) { chats in
            profile(chat: isFriend ? MessagingGapsEnvironment.privateChat(with: card.seed.userID, in: chats) : nil)
        }
        .task {
            if let api = gaps.api, let token = authController.session?.token, card.relation != .selfUser {
                signature = try? await api.fetchSignature(userID: card.seed.userID, token: token)
            }
        }
    }

    /// 页面本体；`chat` 为与该好友的私聊会话（列表里有时），决定静音与媒体分段是否显示。
    private func profile(chat: ChatSummary?) -> some View {
        V4PresenceLookup { lookup in
            V4UserProfileContent(
                model: model(presence: lookup(card.seed.userID), chat: chat),
                actions: contentActions(chat: chat),
                media: mediaSection(chat: chat),
                avatar: {
                    V4ChatAvatarView(
                        subject: .user(id: card.seed.userID),
                        objectKey: card.seed.avatarObjectKey,
                        avatarURL: card.avatarURL,
                        name: card.displayName,
                        colorSeed: card.seed.userID,
                        size: 96,
                        context: avatarContext,
                        presenceUserID: card.isBlocked ? nil : card.seed.userID
                    )
                }
            )
        }
        .presenceChatTracking(peerID: card.relation == .selfUser ? nil : card.seed.userID)
        .v4ActionSheet(isPresented: $showMore, title: displayName, actions: moreActions)
        .v4ActionSheet(
            isPresented: $showMuteDuration,
            title: RedCodeL10n.string("v4_mute_for"),
            actions: ChatMuteDuration.allCases.map { duration in
                V4SheetAction(V4MuteDurationOptions.title(duration)) { setMute(duration, chat: chat) }
            }
        )
        .task(id: chat?.roomID) {
            guard let chat, media?.roomID != chat.roomID else { return }
            // 每次请求取当前令牌（审查 L7）。
            let auth = authController
            media = RoomMediaController(
                roomID: chat.roomID, api: gaps.api, messageCacheStore: gaps.messageCache,
                token: { [weak auth] in auth?.session?.token }
            )
        }
        .v4Sheet(isPresented: $showRequestComposer) {
            V4FriendRequestComposer(
                name: card.displayName,
                message: $requestDraft,
                busy: card.isSubmitting,
                onCancel: { showRequestComposer = false },
                onSend: { Task { await sendRequest() } }
            )
        }
        .v4Toast($toast)
        .redcodeNavigationDestination(isPresented: $showReport) {
            ReportView(
                target: .user(id: card.seed.userID, name: displayName, accountName: card.accountName),
                authController: authController,
                contactsController: contactsController,
                backLabel: RedCodeL10n.string("contacts_back_to_contact_profile")
            )
        }
        .redcodeNavigationDestination(isPresented: $showRemark) {
            V4RemarkEditView(
                userID: card.seed.userID,
                nickname: card.displayName,
                username: card.accountName,
                remark: friend?.remark,
                authController: authController,
                contactsController: contactsController,
                avatar: AnyView(V4ChatAvatarView(
                    subject: .user(id: card.seed.userID),
                    objectKey: card.seed.avatarObjectKey,
                    avatarURL: card.avatarURL,
                    name: card.displayName,
                    colorSeed: card.seed.userID,
                    size: 64,
                    context: avatarContext
                )),
                onSaved: { toast = $0 }
            )
        }
        // 确认框用 v4 玻璃面板（与私聊信息页一致），不用系统 .alert（011 T052）。
        .v4Sheet(isPresented: $showDeleteConfirmation) {
            profileConfirm(
                title: RedCodeL10n.format("contacts_delete_friend_title", displayName),
                message: RedCodeL10n.string("contacts_delete_friend_description"),
                confirmTitle: RedCodeL10n.string("contacts_delete_friend"),
                identifier: "contact-profile-delete-friend-confirm",
                isPresented: $showDeleteConfirmation
            ) { Task { await deleteFriend() } }
        }
        .v4Sheet(isPresented: $showBlockConfirmation) {
            profileConfirm(
                title: RedCodeL10n.format("contacts_block_title", displayName),
                message: RedCodeL10n.string("contacts_block_description"),
                confirmTitle: RedCodeL10n.string("contacts_block_user"),
                identifier: "contact-profile-block-confirm",
                isPresented: $showBlockConfirmation
            ) { Task { await block() } }
        }
        .v4Sheet(isPresented: $showUnblockConfirmation) {
            profileConfirm(
                title: RedCodeL10n.format("mine_blocked_confirm_title", displayName),
                message: RedCodeL10n.string("mine_blocked_confirm_body"),
                confirmTitle: RedCodeL10n.string("mine_blocked_confirm_action"),
                danger: false,
                identifier: "contact-profile-unblock-confirm",
                isPresented: $showUnblockConfirmation
            ) { Task { await unblock() } }
        }
        .task {
            if let token = authController.session?.token { await card.load(token: token) }
        }
        .onChange(of: card.noticeMessage) { notice in
            if let notice {
                toast = notice
                card.consumeNotice()
            }
        }
    }

    private func profileConfirm(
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

    private func model(presence: UserPresence?, chat: ChatSummary?) -> V4UserProfileModel {
        let remark = friend?.remark?.trimmingCharacters(in: .whitespacesAndNewlines)
        let hasRemark = isFriend && remark?.isEmpty == false
        return V4UserProfileModel(
            userID: card.seed.userID,
            title: displayName,
            originalName: hasRemark ? card.displayName : nil,
            username: card.accountName,
            showsUsername: card.showsAccount,
            relation: card.relation,
            remark: friend?.remark,
            phone: card.visiblePhone,
            lastSeen: V4LastSeen(presence: presence, now: Date()),
            isBlocked: card.isBlocked,
            privacyRejected: card.isFriendRequestRejectedByPrivacy,
            canSendFriendRequest: card.canSendFriendRequest,
            isSubmitting: card.isSubmitting,
            errorMessage: card.errorMessage,
            bio: card.isBlocked ? nil : signature,
            muted: canMute(chat) ? chat?.notificationMode == .muted : nil,
            mutedUntilText: chat.flatMap { V4MuteDurationOptions.untilText($0) }
        )
    }

    private func canMute(_ chat: ChatSummary?) -> Bool {
        chat != nil && gaps.rooms != nil && authController.session?.token != nil
    }

    private func mediaSection(chat: ChatSummary?) -> AnyView? {
        guard let chat, let media, media.roomID == chat.roomID else { return nil }
        return AnyView(V4ChatMediaSection(
            controller: media,
            token: authController.session?.token,
            mediaAPI: gaps.mediaAPI,
            attachmentCache: gaps.attachmentCache
        ))
    }

    /// 019 FR-020：静音时取时长（1 小时 / 8 小时 / 1 天 / 7 天 / 永久），取消静音直接生效；旧服务端无时长时只切开关。
    private func toggleMute(chat: ChatSummary?) {
        guard let chat, let rooms = gaps.rooms, let token = authController.session?.token,
              let chatList = gaps.chatList else { return }
        let muted = chat.notificationMode == .muted
        if chatList.messagingGapsAPI != nil {
            if muted { setMute(nil, chat: chat) } else { showMuteDuration = true }
            return
        }
        Task {
            do {
                try await chatList.setNotificationMode(roomID: chat.roomID, mode: muted ? .all : .muted, using: rooms, token: token)
            } catch {
                toast = chatList.errorMessage ?? RedCodeUserText.message(for: error)
            }
        }
    }

    /// 静音 / 取消静音；失败时 toast 提示（审查 L8，原先 `try?` 吞掉错误）。
    private func setMute(_ duration: ChatMuteDuration?, chat: ChatSummary?) {
        guard let chat, let rooms = gaps.rooms, let token = authController.session?.token,
              let chatList = gaps.chatList else { return }
        Task {
            do {
                try await chatList.setMute(roomID: chat.roomID, duration: duration, using: rooms, token: token)
            } catch {
                toast = chatList.errorMessage ?? RedCodeUserText.message(for: error)
            }
        }
    }

    private func contentActions(chat: ChatSummary?) -> V4UserProfileContent<V4ChatAvatarView>.Actions {
        .init(
            back: { dismiss() },
            editRemark: { showRemark = true },
            message: { Task { await openChat() } },
            more: { showMore = true },
            addFriend: {
                requestDraft = ""
                showRequestComposer = true
            },
            accept: { Task { await respond(.accept) } },
            unblock: { showUnblockConfirmation = true },
            block: { showBlockConfirmation = true },
            delete: { showDeleteConfirmation = true },
            report: { showReport = true },
            toggleMute: { toggleMute(chat: chat) },
            copy: { value, label in copy(value, label: label) }
        )
    }

    /// 更多菜单（原型 `ct-more`）：设置备注（好友）、拒绝申请（对方申请中）、黑名单、删除好友（好友）、举报。
    private var moreActions: [V4SheetAction] {
        var items: [V4SheetAction] = []
        if isFriend {
            items.append(V4SheetAction(RedCodeL10n.string("v4_contacts_set_remark"), icon: "pencil") { showRemark = true })
        }
        if card.relation == .incomingPending, card.incomingRequestID != nil {
            items.append(V4SheetAction(RedCodeL10n.string("v4_contacts_reject_request"), icon: "close") {
                Task { await respond(.decline) }
            })
        }
        if card.isBlocked {
            items.append(V4SheetAction(RedCodeL10n.string("v4_contacts_unblock"), icon: "ct_block") { showUnblockConfirmation = true })
        } else if card.relation != .selfUser {
            items.append(V4SheetAction(RedCodeL10n.string("contacts_block_user"), icon: "ct_block", danger: true) { showBlockConfirmation = true })
        }
        if isFriend {
            items.append(V4SheetAction(RedCodeL10n.string("contacts_delete_friend"), icon: "trash", danger: true) { showDeleteConfirmation = true })
        }
        if card.relation != .selfUser {
            items.append(V4SheetAction(RedCodeL10n.string("contacts_report"), icon: "ct_flag", danger: true) { showReport = true })
        }
        return items
    }

    // MARK: - 动作实现

    private func copy(_ value: String, label: String) {
        #if canImport(UIKit)
        UIPasteboard.general.string = value
        #elseif canImport(AppKit)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(value, forType: .string)
        #endif
        toast = RedCodeL10n.format("v4_contacts_copied", label)
    }

    private func sendRequest() async {
        guard let token = authController.session?.token else { return }
        let sent = await card.sendFriendRequest(message: requestDraft, token: token)
        showRequestComposer = false
        if sent {
            toast = RedCodeL10n.string("v4_contacts_request_sent_toast")
        } else if let message = card.errorMessage {
            toast = message
        }
    }

    private func respond(_ action: FriendRequestAction) async {
        guard let token = authController.session?.token else { return }
        if await card.respond(action: action, token: token) {
            try? await contactsController.refreshContacts(token: token)
            if action == .accept {
                toast = RedCodeL10n.format("v4_contacts_accepted_toast", card.displayName)
            }
        }
    }

    private func block() async {
        guard let token = authController.session?.token else { return }
        _ = await card.block(token: token)
    }

    private func unblock() async {
        guard let token = authController.session?.token else { return }
        _ = await card.unblock(token: token)
    }

    private func contactSummary() -> ContactSummary {
        friend ?? ContactSummary(
            userID: card.seed.userID,
            username: card.accountName,
            nickname: card.seed.nickname,
            avatarURL: card.avatarURL,
            avatarObjectKey: card.seed.avatarObjectKey
        )
    }

    private func openChat() async {
        await actions.openChat(contactSummary())
    }

    private func deleteFriend() async {
        if await actions.delete(contactSummary()) {
            dismiss()
        }
    }
}

/// 设置备注（011 T028 v4 版，原型 `user/<id>/remark`）：保存走 `PATCH /friends/{id}/remark`（空白即清除），
/// 成功后返回资料页并提示。
struct V4RemarkEditView: View {
    let userID: String
    let nickname: String
    let username: String
    let remark: String?
    @ObservedObject var authController: AuthController
    @ObservedObject var contactsController: ContactsController
    let avatar: AnyView
    let onSaved: (String) -> Void

    @Environment(\.dismiss) private var dismiss
    @State private var draft: String
    @State private var isSaving = false
    @State private var errorMessage: String?

    init(
        userID: String,
        nickname: String,
        username: String,
        remark: String?,
        authController: AuthController,
        contactsController: ContactsController,
        avatar: AnyView,
        onSaved: @escaping (String) -> Void
    ) {
        self.userID = userID
        self.nickname = nickname
        self.username = username
        self.remark = remark
        self.authController = authController
        self.contactsController = contactsController
        self.avatar = avatar
        self.onSaved = onSaved
        _draft = State(initialValue: remark ?? "")
    }

    var body: some View {
        V4RemarkEditContent(
            nickname: nickname,
            username: username,
            draft: $draft,
            hasRemark: !(remark ?? "").trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
            isSaving: isSaving,
            errorMessage: errorMessage,
            onBack: { dismiss() },
            onSave: { Task { await save(draft) } },
            onClear: { Task { await save("") } },
            avatar: { avatar }
        )
    }

    private func save(_ value: String) async {
        guard let token = authController.session?.token, !isSaving else { return }
        isSaving = true
        errorMessage = nil
        defer { isSaving = false }
        do {
            let saved = try await contactsController.updateRemark(userID: userID, remark: value, token: token)
            onSaved(RedCodeL10n.string(saved == nil ? "v4_contacts_remark_cleared" : "contacts_remark_updated"))
            dismiss()
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }
}

/// 黑名单（011 T028 v4 版，原型 `blocked`）：沿用 `BlockedUsersController`（`GET /users/blocked`、`DELETE /users/blocked/{id}`），
/// 解除前确认；点行进入资料页（带“已在黑名单”状态，可在资料页移出）。
struct V4BlockedUsersView: View {
    @StateObject private var controller: BlockedUsersController
    @ObservedObject private var authController: AuthController
    @ObservedObject private var contactsController: ContactsController
    private let actions: ContactProfileActions
    private let avatarContext: ChatAvatarContext
    private let onCountChange: (Int) -> Void

    @Environment(\.dismiss) private var dismiss
    @State private var pendingUnblock: BlockedUserInfo?
    @State private var profileSeed: ContactProfileSeed?
    @State private var toast: String?

    init(
        controller: BlockedUsersController,
        authController: AuthController,
        contactsController: ContactsController,
        actions: ContactProfileActions,
        avatarContext: ChatAvatarContext,
        onCountChange: @escaping (Int) -> Void
    ) {
        _controller = StateObject(wrappedValue: controller)
        _authController = ObservedObject(wrappedValue: authController)
        _contactsController = ObservedObject(wrappedValue: contactsController)
        self.actions = actions
        self.avatarContext = avatarContext
        self.onCountChange = onCountChange
    }

    var body: some View {
        V4BlockedUsersContent(
            users: controller.users,
            operatingUserID: controller.operatingUserID,
            isLoading: controller.isLoading,
            errorMessage: controller.errorMessage,
            onBack: { dismiss() },
            onOpen: { user in
                profileSeed = ContactProfileSeed(
                    userID: user.userID,
                    username: user.username,
                    nickname: user.nickname,
                    avatarURL: user.avatarURL,
                    knownBlocked: true
                )
            },
            onUnblock: { pendingUnblock = $0 },
            onRetry: { Task { await controller.refresh() } },
            avatar: { user in
                V4ChatAvatarView(
                    subject: .user(id: user.userID),
                    objectKey: nil,
                    avatarURL: user.avatarURL,
                    name: user.displayName,
                    colorSeed: user.userID,
                    size: 42,
                    context: avatarContext
                )
            }
        )
        .v4Toast($toast)
        .alert(
            RedCodeL10n.format("mine_blocked_confirm_title", pendingUnblock?.displayName ?? ""),
            isPresented: Binding(get: { pendingUnblock != nil }, set: { if !$0 { pendingUnblock = nil } }),
            presenting: pendingUnblock
        ) { user in
            Button(RedCodeL10n.string("mine_blocked_confirm_action")) {
                Task { await controller.unblock(userID: user.userID) }
            }
            Button(RedCodeL10n.string("cancel"), role: .cancel) {}
        } message: { _ in
            Text(verbatim: RedCodeL10n.string("mine_blocked_confirm_body"))
        }
        .redcodeNavigationDestination(item: $profileSeed) { seed in
            ContactProfileView(
                seed: seed,
                authController: authController,
                contactsController: contactsController,
                actions: actions,
                avatarContext: avatarContext
            )
        }
        .task { await controller.refresh() }
        .onChange(of: controller.users.count) { onCountChange($0) }
        .onChange(of: controller.successMessage) { message in
            if let message { toast = message }
        }
        .onChange(of: profileSeed) { seed in
            // 从资料页返回（可能已在资料页移出黑名单）时重新拉取。
            if seed == nil { Task { await controller.refresh() } }
        }
    }
}
