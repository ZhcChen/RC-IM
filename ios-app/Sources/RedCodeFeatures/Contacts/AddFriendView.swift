import SwiftUI
import RedCodeCore
import RedCodeNetworking

/// 添加好友（011 T028 v4 版，原型 `contacts/add`）：界面由 `V4AddFriendContent` 画。
///
/// - 手机号模式按账号规则拼出完整账号（默认墨西哥 52 + 10 位）作关键字，服务端按纯数字关键字识别“按手机号搜索”，
///   对方关闭“通过手机号找到我”时搜不到（显示“未找到该用户”）；用户名模式按账号搜索。
/// - 发申请先填验证消息（v4 面板），服务端 403 / 40303（对方不接受好友申请）时卡片改为“无法添加”并提示。
/// - 搜索 / 申请沿用 `AddFriendController` 与现有接口。
struct AddFriendView: View {
    @ObservedObject private var authController: AuthController
    @ObservedObject private var addFriendController: AddFriendController
    @ObservedObject private var contactsController: ContactsController
    private let actions: ContactProfileActions
    private let discoverServices: DiscoverServices?
    private let avatarContext: ChatAvatarContext

    @Environment(\.dismiss) private var dismiss
    @State private var mode: V4AddFriendMode = .phone
    @State private var input = ""
    @State private var inputError: String?
    @State private var phase: V4AddFriendContent<V4ChatAvatarView>.Phase = .idle
    @State private var composeTarget: AuthUser?
    @State private var requestMessage = ""
    @State private var isSending = false
    @State private var profileSeed: ContactProfileSeed?
    @State private var showScan = false
    @State private var toast: String?

    init(
        authController: AuthController,
        addFriendController: AddFriendController,
        contactsController: ContactsController,
        actions: ContactProfileActions,
        discoverServices: DiscoverServices? = nil,
        avatarContext: ChatAvatarContext = .empty
    ) {
        _authController = ObservedObject(wrappedValue: authController)
        _addFriendController = ObservedObject(wrappedValue: addFriendController)
        _contactsController = ObservedObject(wrappedValue: contactsController)
        self.actions = actions
        self.discoverServices = discoverServices
        self.avatarContext = avatarContext
    }

    private var phoneRule: AccountPhoneRule {
        contactsController.accountPhoneRule.flatMap { $0.isUsable ? $0 : nil } ?? V4AddFriendQuery.defaultRule
    }

    var body: some View {
        V4AddFriendContent(
            mode: $mode,
            input: inputBinding,
            phonePrefix: "🇲🇽 " + AccountPhoneInput.displayPrefix(rule: phoneRule),
            inputError: inputError,
            phase: phase,
            results: addFriendController.searchResults,
            cardState: cardState,
            actions: .init(
                back: { dismiss() },
                search: { Task { await search() } },
                open: { user in profileSeed = seed(for: user) },
                add: { user in
                    requestMessage = ""
                    composeTarget = user
                },
                chat: { user in Task { await openChat(user) } },
                accept: { user in Task { await accept(user) } },
                scan: discoverServices == nil ? nil : { showScan = true },
                myQRCode: nil
            ),
            avatar: { user in
                V4ChatAvatarView(
                    subject: .user(id: user.id),
                    objectKey: user.avatarObjectKey,
                    avatarURL: user.avatarURL,
                    name: user.displayName,
                    colorSeed: user.id,
                    size: 64,
                    context: avatarContext
                )
            }
        )
        .v4Sheet(isPresented: composeBinding) {
            V4FriendRequestComposer(
                name: composeTarget?.displayName ?? "",
                message: $requestMessage,
                busy: isSending,
                onCancel: { composeTarget = nil },
                onSend: { Task { await sendRequest() } }
            )
        }
        .v4Toast($toast)
        .onChange(of: mode) { _ in
            input = ""
            inputError = nil
            phase = .idle
            addFriendController.clearSearch()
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
        .redcodeNavigationDestination(isPresented: $showScan) {
            if let discoverServices {
                ScanView(authController: authController, services: discoverServices, joinGroupDestination: nil)
            }
        }
        .task { await loadRequests() }
    }

    /// 手机号模式只保留数字并按 2-4-4 分组显示（原型 `fmtPhone`）。
    private var inputBinding: Binding<String> {
        Binding(
            get: { mode == .phone ? V4AddFriendQuery.formatLocal(input) : input },
            set: { value in
                input = mode == .phone ? AccountPhoneInput.filterLocalNumber(value, rule: phoneRule) : value
                inputError = nil
            }
        )
    }

    private var composeBinding: Binding<Bool> {
        Binding(get: { composeTarget != nil }, set: { if !$0 { composeTarget = nil } })
    }

    private func cardState(_ user: AuthUser) -> V4AddFriendCardState {
        V4AddFriendCardState.resolve(
            isFriend: contactsController.contacts.contains { $0.userID == user.id },
            sent: addFriendController.sentUserIDs.contains(user.id)
                || addFriendController.outgoingRequests.contains { $0.addressee.id == user.id && $0.status == .pending },
            rejected: addFriendController.privacyRejectedUserIDs.contains(user.id),
            incoming: addFriendController.incomingRequests.contains { $0.requester.id == user.id && $0.status == .pending }
        )
    }

    private func seed(for user: AuthUser) -> ContactProfileSeed {
        let isFriend = contactsController.contacts.contains { $0.userID == user.id }
        return ContactProfileSeed(
            userID: user.id,
            username: user.username,
            nickname: user.nickname,
            avatarURL: user.avatarURL,
            avatarObjectKey: user.avatarObjectKey,
            assumeFriend: isFriend,
            phone: user.phone
        )
    }

    // MARK: - 动作

    private func loadRequests() async {
        guard let token = authController.session?.token else { return }
        try? await addFriendController.loadRequests(token: token)
    }

    private func search() async {
        guard let token = authController.session?.token else { return }
        let selfAccount = authController.session?.user.username
        switch V4AddFriendQuery.keyword(mode: mode, input: input, rule: phoneRule, selfAccount: selfAccount) {
        case let .failure(error):
            inputError = error.message
            phase = .idle
            addFriendController.clearSearch()
        case let .success(keyword):
            inputError = nil
            phase = .loading
            do {
                try await addFriendController.searchUsers(keyword: keyword, token: token)
                phase = addFriendController.searchResults.isEmpty ? .notFound : .results
            } catch {
                phase = .failed(RedCodeUserText.message(for: error))
            }
        }
    }

    private func sendRequest() async {
        guard let token = authController.session?.token, let target = composeTarget else { return }
        isSending = true
        defer { isSending = false }
        do {
            _ = try await addFriendController.sendFriendRequest(
                targetUserID: target.id,
                message: String(requestMessage.trimmingCharacters(in: .whitespacesAndNewlines).prefix(UserCardController.requestMessageLimit)),
                token: token
            )
            composeTarget = nil
            toast = RedCodeL10n.string("v4_contacts_request_sent_toast")
        } catch {
            composeTarget = nil
            toast = addFriendController.errorMessage ?? RedCodeUserText.message(for: error)
        }
    }

    private func accept(_ user: AuthUser) async {
        guard let token = authController.session?.token,
              let request = addFriendController.incomingRequests.first(where: { $0.requester.id == user.id && $0.status == .pending })
        else { return }
        do {
            _ = try await addFriendController.respondRequest(requestID: request.id, action: .accept, token: token)
            try? await contactsController.refreshContacts(token: token)
            toast = RedCodeL10n.format("v4_contacts_accepted_toast", user.displayName)
        } catch {
            toast = addFriendController.errorMessage ?? RedCodeUserText.message(for: error)
        }
    }

    private func openChat(_ user: AuthUser) async {
        let contact = contactsController.contacts.first { $0.userID == user.id } ?? ContactSummary(
            userID: user.id,
            username: user.username,
            nickname: user.nickname,
            avatarURL: user.avatarURL,
            avatarObjectKey: user.avatarObjectKey
        )
        await actions.openChat(contact)
    }
}
