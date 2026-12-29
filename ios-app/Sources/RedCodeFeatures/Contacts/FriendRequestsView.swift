import SwiftUI
import RedCodeCore
import RedCodeNetworking

/// 名片页上的“发消息 / 删除好友”动作，由联系人 Tab 注入（会话路由在那里）。
struct ContactProfileActions {
    var openChat: (ContactSummary) async -> Void
    var delete: (ContactSummary) async -> Bool
}

/// 好友申请（011 T028 v4 版，原型 `contacts/requests`）：界面由 `V4FriendRequestsContent` 画，
/// 收到的待处理申请可同意或拒绝（v3 的“忽略”），发出的待处理申请可撤回（受后台开关控制）；控制器沿用 v3。
struct FriendRequestsView: View {
    @ObservedObject private var authController: AuthController
    @ObservedObject private var contactsController: ContactsController
    @StateObject private var controller: FriendRequestsController
    private let actions: ContactProfileActions
    private let addFriendController: AddFriendController?
    private let avatarContext: ChatAvatarContext

    @Environment(\.dismiss) private var dismiss
    @State private var profileSeed: ContactProfileSeed?
    @State private var showAddFriend = false
    @State private var toast: String?

    init(
        authController: AuthController,
        contactsController: ContactsController,
        actions: ContactProfileActions,
        addFriendController: AddFriendController? = nil,
        avatarContext: ChatAvatarContext = .empty
    ) {
        _authController = ObservedObject(wrappedValue: authController)
        _contactsController = ObservedObject(wrappedValue: contactsController)
        _controller = StateObject(wrappedValue: contactsController.makeFriendRequestsController())
        self.actions = actions
        self.addFriendController = addFriendController
        self.avatarContext = avatarContext
    }

    var body: some View {
        // 011 T038 审查第 2 条：每分钟刷新一次“现在”与时区，页面停留跨午夜时“今天 / 昨天”与日期分组随之更新
        // （与 Android `rememberTickingNow(60_000)` 一致）。
        TimelineView(.periodic(from: .now, by: 60)) { timeline in
            content(now: timeline.date)
        }
        .v4Toast($toast)
        .redcodeNavigationDestination(item: $profileSeed) { seed in
            ContactProfileView(
                seed: seed,
                authController: authController,
                contactsController: contactsController,
                actions: actions,
                avatarContext: avatarContext
            )
        }
        .redcodeNavigationDestination(isPresented: $showAddFriend) {
            if let addFriendController {
                AddFriendView(
                    authController: authController,
                    addFriendController: addFriendController,
                    contactsController: contactsController,
                    actions: actions,
                    avatarContext: avatarContext
                )
            }
        }
        .task { await refresh() }
        // 011 T043：收到新申请、对方接受 / 拒绝时实时重读列表。
        .onChange(of: contactsController.friendRequestRevision) { _ in
            Task { await refresh() }
        }
        .onChange(of: controller.noticeMessage) { notice in
            if let notice {
                toast = notice
                controller.consumeNotice()
            }
        }
        .onChange(of: controller.errorMessage) { message in
            // 列表已有内容时，操作失败只弹轻提示，不替换整页。
            if let message, !controller.activeRequests.isEmpty { toast = message }
        }
    }

    private func content(now: Date) -> some View {
        V4FriendRequestsContent(
            tab: $controller.tab,
            incoming: controller.incoming,
            outgoing: controller.outgoing,
            canWithdraw: controller.canWithdrawRequests,
            submittingIDs: controller.submittingIDs,
            isLoading: controller.isRefreshing,
            errorMessage: controller.activeRequests.isEmpty ? controller.errorMessage : nil,
            actions: .init(
                back: { dismiss() },
                addFriend: { if addFriendController != nil { showAddFriend = true } },
                open: { profileSeed = ContactProfileSeed(user: $0.counterparty) },
                accept: { request in Task { await respond(request, action: .accept) } },
                reject: { request in Task { await respond(request, action: .decline) } },
                withdraw: { request in Task { await withdraw(request) } },
                retry: { Task { await refresh() } }
            ),
            now: now,
            calendar: FriendRequestDates.calendar(),
            avatar: { user in
                V4ChatAvatarView(
                    subject: .user(id: user.id),
                    objectKey: user.avatarObjectKey,
                    avatarURL: user.avatarURL,
                    name: user.displayName,
                    colorSeed: user.id,
                    size: 46,
                    context: avatarContext
                )
            }
        )
    }

    /// 进入页面与好友申请实时变化时重读；撤回开关先用缓存值，过期才拉取。
    private func refresh() async {
        guard let token = authController.session?.token else { return }
        await controller.refresh(token: token)
        try? await contactsController.refreshIncomingRequestBadge(token: token)
    }

    private func respond(_ request: FriendRequestInfo, action: FriendRequestAction) async {
        guard let token = authController.session?.token else { return }
        if await controller.respond(requestID: request.id, action: action, token: token) != nil {
            try? await contactsController.refreshContacts(token: token)
        }
    }

    private func withdraw(_ request: FriendRequestInfo) async {
        guard let token = authController.session?.token else { return }
        if await controller.withdraw(requestID: request.id, token: token) != nil {
            try? await contactsController.refreshIncomingRequestBadge(token: token)
        }
    }
}

/// 状态展示规则（对应 Android `FriendRequestCard` 的 statusLabel / resultLabel），抽出便于单测。
enum FriendRequestPresentation {
    enum Badge: Equatable { case pending, sent, accepted, ignored, withdrawn }

    static func badge(for request: FriendRequestInfo) -> Badge {
        switch request.status {
        case .pending: return request.isIncoming ? .pending : .sent
        case .accepted: return .accepted
        case .declined: return .ignored
        case .withdrawn: return .withdrawn
        }
    }

    static func badgeKey(_ badge: Badge) -> String {
        switch badge {
        case .pending: return "contacts_request_status_pending"
        case .sent: return "contacts_request_status_sent"
        case .accepted: return "contacts_request_status_accepted"
        case .ignored: return "contacts_request_status_ignored"
        case .withdrawn: return "contacts_request_status_withdrawn"
        }
    }

    /// 底部结果文案：收到的已处理申请，或发出后被撤回的申请。
    static func resultKey(for request: FriendRequestInfo) -> String? {
        let show = (request.isIncoming && request.status != .pending)
            || (!request.isIncoming && request.status == .withdrawn)
        guard show else { return nil }
        switch request.status {
        case .accepted: return "contacts_request_result_friend"
        case .declined: return "contacts_request_result_ignored"
        case .withdrawn: return "contacts_request_result_withdrawn"
        case .pending: return nil
        }
    }

    enum Footer: Equatable { case acceptOrIgnore, withdraw, result(String), none }

    /// `canWithdraw` 为后台撤回开关；关闭时发出的待处理申请不显示操作。
    static func footer(for request: FriendRequestInfo, canWithdraw: Bool = true) -> Footer {
        if request.status == .pending {
            if request.isIncoming { return .acceptOrIgnore }
            return canWithdraw ? .withdraw : .none
        }
        if let key = resultKey(for: request) { return .result(key) }
        return .none
    }
}
