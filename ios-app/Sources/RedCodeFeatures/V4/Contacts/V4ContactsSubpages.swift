import SwiftUI
import RedCodeCore
import RedCodeNetworking

// v4 联系人子页的显示部分（011 T028）：好友申请、添加好友、黑名单、备注编辑。
// 只负责显示，数据与动作由各容器（`FriendRequestsView` / `AddFriendView` / `V4BlockedUsersView` / `V4RemarkEditView`）传入。

// MARK: - 好友申请

/// 好友申请（原型 `requestsView`）：收到的 / 发出的分段（收到的带待处理数角标）、“待处理”分组标题、
/// 申请行（头像 46、名字 + 时间、留言一行、右侧操作或状态）；空态分别提示。
struct V4FriendRequestsContent<Avatar: View>: View {
    struct Actions {
        var back: () -> Void = {}
        var addFriend: () -> Void = {}
        var open: (FriendRequestInfo) -> Void = { _ in }
        var accept: (FriendRequestInfo) -> Void = { _ in }
        var reject: (FriendRequestInfo) -> Void = { _ in }
        var withdraw: (FriendRequestInfo) -> Void = { _ in }
        var retry: () -> Void = {}
    }

    @Binding var tab: FriendRequestTab
    let incoming: [FriendRequestInfo]
    let outgoing: [FriendRequestInfo]
    let canWithdraw: Bool
    let submittingIDs: Set<String>
    let isLoading: Bool
    let errorMessage: String?
    let actions: Actions
    /// 由容器按分钟刷新传入（跨午夜时“今天 / 昨天”与分组随之更新，011 T038 审查第 2 条）。
    var now = Date()
    /// 公历 + 本机时区（T038 审查第 1 条）。
    var calendar = FriendRequestDates.calendar()
    @ViewBuilder let avatar: (AuthUser) -> Avatar

    @Environment(\.v4Theme) private var theme

    private var pendingIncoming: Int { incoming.filter { $0.status == .pending }.count }

    var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("v4_contacts_requests"), onBack: actions.back) {
            V4BarButton(.icon("user_plus"), accessibilityLabel: RedCodeL10n.string("contacts_add_friend"), action: actions.addFriend)
        } content: {
            V4SegmentedControl(
                [
                    V4SegmentItem(id: FriendRequestTab.incoming, title: RedCodeL10n.string("v4_contacts_requests_incoming"), badge: pendingIncoming),
                    V4SegmentItem(id: FriendRequestTab.outgoing, title: RedCodeL10n.string("v4_contacts_requests_outgoing")),
                ],
                selection: $tab
            )
            .padding(.horizontal, 16)
            .padding(.top, 6)
            .padding(.bottom, 10)
            .accessibilityIdentifier("friend-request-tabs")
            if let errorMessage {
                V4ErrorState(title: errorMessage, retry: actions.retry)
            } else {
                list
            }
        }
    }

    @ViewBuilder
    private var list: some View {
        let items = tab == .incoming ? incoming : outgoing
        if items.isEmpty {
            if isLoading {
                V4Loading()
            } else if tab == .incoming {
                V4EmptyState(
                    icon: "ct_user_check",
                    title: RedCodeL10n.string("contacts_request_empty_incoming"),
                    message: RedCodeL10n.string("contacts_request_empty_incoming_hint")
                )
                .padding(.top, 24)
                .accessibilityIdentifier("friend-requests-empty")
            } else {
                V4EmptyState(
                    icon: "send",
                    title: RedCodeL10n.string("contacts_request_empty_outgoing"),
                    message: RedCodeL10n.string("contacts_request_empty_outgoing_hint"),
                    actionTitle: RedCodeL10n.string("contacts_add_friend"),
                    action: actions.addFriend
                )
                .padding(.top, 24)
                .accessibilityIdentifier("friend-requests-empty")
            }
        } else {
            // 011 T038：待处理置顶；已处理按处理日期分组，组标题右侧是当日通过人数（0 时只显示日期）。
            let sections = FriendRequestDates.sections(items, calendar: calendar)
            if !sections.pending.isEmpty {
                let title = tab == .incoming ? RedCodeL10n.string("v4_contacts_requests_pending") : nil
                V4Section(title) {
                    ForEach(Array(sections.pending.enumerated()), id: \.element.id) { index, request in
                        row(request, separator: index > 0)
                    }
                }
            }
            ForEach(sections.days) { group in
                dayHeader(group)
                V4Section {
                    ForEach(Array(group.requests.enumerated()), id: \.element.id) { index, request in
                        row(request, separator: index > 0)
                    }
                }
            }
        }
    }

    /// 日期组标题：左侧“今天 / 昨天 / 11月20日”，右侧“已通过 N 人”。
    @ViewBuilder
    private func dayHeader(_ group: FriendRequestDates.DayGroup) -> some View {
        if let day = group.day {
            let label = FriendRequestDates.dayText(day, now: now, calendar: calendar)
            let accepted = FriendRequestDates.acceptedText(group.acceptedIncoming)
            HStack(spacing: 8) {
                Text(verbatim: label)
                    .font(theme.font(.sm, weight: .semibold))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
                    .accessibilityIdentifier("friend-request-day-label-\(group.id)")
                Spacer(minLength: 0)
                if let accepted {
                    Text(verbatim: accepted)
                        .font(theme.font(.sm, weight: .medium))
                        .foregroundColor(theme.accent.accent)
                        .lineLimit(1)
                        .fixedSize()
                        .accessibilityIdentifier("friend-request-day-count-\(group.id)")
                }
            }
            .padding(EdgeInsets(top: 14, leading: 32, bottom: 6, trailing: 32))
            .accessibilityElement(children: .combine)
            .accessibilityAddTraits(.isHeader)
            .accessibilityIdentifier("friend-request-day-\(group.id)")
        }
    }

    /// 收到的待处理申请：拒绝 / 同意放在文字下方（西语等长文案时名字与留言不被挤没；原型中文放在行尾）。
    private func row(_ request: FriendRequestInfo, separator: Bool) -> some View {
        let user = request.counterparty
        let tail = V4FriendRequestTail.resolve(request, canWithdraw: canWithdraw)
        let busy = submittingIDs.contains(request.id)
        return HStack(alignment: .top, spacing: 12) {
            Button { actions.open(request) } label: {
                avatar(user).padding(.top, 10)
            }
            .buttonStyle(.plain)
            VStack(alignment: .leading, spacing: 0) {
                HStack(spacing: 12) {
                    Button { actions.open(request) } label: {
                        VStack(alignment: .leading, spacing: 2) {
                            HStack(alignment: .firstTextBaseline, spacing: 8) {
                                Text(verbatim: user.displayName)
                                    .font(theme.font(.lg, weight: .semibold))
                                    .foregroundColor(theme.colors.text)
                                    .lineLimit(1)
                                Spacer(minLength: 0)
                                // 待处理显示收到时间，已处理显示处理时间（011 T038）。
                                if let date = FriendRequestDates.eventTime(request) {
                                    Text(verbatim: FriendRequestDates.timeText(date, now: now, calendar: calendar))
                                        .font(theme.font(.xs))
                                        .foregroundColor(theme.colors.textTertiary)
                                        .fixedSize()
                                        .accessibilityIdentifier("friend-request-time-\(request.id)")
                                }
                            }
                            Text(verbatim: messageText(request))
                                .font(theme.font(.md))
                                .foregroundColor(theme.colors.textSecondary)
                                .lineLimit(1)
                                .frame(maxWidth: .infinity, alignment: .leading)
                        }
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    if tail != .respond {
                        tailView(tail, request: request, busy: busy)
                    }
                }
                if tail == .respond {
                    tailView(tail, request: request, busy: busy).padding(.top, 8)
                }
            }
            .padding(.vertical, 10)
        }
        .padding(.horizontal, 14)
        .overlay(alignment: .top) {
            if separator {
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 72)
            }
        }
        .accessibilityIdentifier("friend-request-\(request.id)")
    }

    private func messageText(_ request: FriendRequestInfo) -> String {
        let message = request.message?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        return message.isEmpty ? "@\(request.counterparty.username)" : message
    }

    @ViewBuilder
    private func tailView(_ tail: V4FriendRequestTail, request: FriendRequestInfo, busy: Bool) -> some View {
        switch tail {
        case .respond:
            HStack(spacing: 6) {
                V4Pill(title: RedCodeL10n.string("contacts_decline"), busy: busy) { actions.reject(request) }
                    .accessibilityIdentifier("ignore-request-\(request.id)")
                V4Pill(title: RedCodeL10n.string("contacts_accept"), primary: true, busy: busy) { actions.accept(request) }
                    .accessibilityIdentifier("accept-request-\(request.id)")
            }
        case let .waiting(canWithdraw):
            if canWithdraw {
                V4Pill(title: RedCodeL10n.string("contacts_withdraw_request"), busy: busy) { actions.withdraw(request) }
                    .accessibilityIdentifier("withdraw-request-\(request.id)")
            } else {
                Text(verbatim: RedCodeL10n.string("v4_contacts_request_waiting"))
                    .font(theme.font(.sm, weight: .medium))
                    .foregroundColor(theme.accent.accent)
                    .fixedSize()
            }
        case let .status(key, positive):
            Text(verbatim: RedCodeL10n.string(key))
                .font(theme.font(.sm, weight: .medium))
                .foregroundColor(positive ? theme.colors.textSecondary : theme.colors.textTertiary)
                .fixedSize()
        }
    }
}

// MARK: - 添加好友

/// 添加好友（原型 `addView`）：手机号 / 用户名分段、输入框（手机号带国旗区号前缀）、搜索按钮、结果卡片；
/// 未搜索时显示扫一扫 / 我的二维码入口。
struct V4AddFriendContent<Avatar: View>: View {
    enum Phase: Equatable {
        case idle
        case loading
        case results
        case notFound
        case failed(String)
    }

    struct Actions {
        var back: () -> Void = {}
        var search: () -> Void = {}
        var open: (AuthUser) -> Void = { _ in }
        var add: (AuthUser) -> Void = { _ in }
        var chat: (AuthUser) -> Void = { _ in }
        var accept: (AuthUser) -> Void = { _ in }
        var scan: (() -> Void)?
        var myQRCode: (() -> Void)?
    }

    @Binding var mode: V4AddFriendMode
    @Binding var input: String
    let phonePrefix: String
    let inputError: String?
    let phase: Phase
    let results: [AuthUser]
    let cardState: (AuthUser) -> V4AddFriendCardState
    let actions: Actions
    @ViewBuilder let avatar: (AuthUser) -> Avatar

    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("contacts_add_friend"), onBack: actions.back) {
            EmptyView()
        } content: {
            V4SegmentedControl(
                [
                    V4SegmentItem(id: V4AddFriendMode.phone, title: RedCodeL10n.string("v4_contacts_add_mode_phone")),
                    V4SegmentItem(id: V4AddFriendMode.username, title: RedCodeL10n.string("v4_contacts_add_mode_username")),
                ],
                selection: $mode
            )
            .padding(EdgeInsets(top: 6, leading: 16, bottom: 14, trailing: 16))
            .accessibilityIdentifier("add-friend-mode")
            field
            V4Button(RedCodeL10n.string("v4_contacts_add_search"), icon: "search", kind: .primary, size: .large, action: actions.search)
                .padding(EdgeInsets(top: 18, leading: 16, bottom: 0, trailing: 16))
                .disabled(phase == .loading)
                .accessibilityIdentifier("add-friend.search")
            result.padding(.top, 10)
        }
    }

    @ViewBuilder
    private var field: some View {
        switch mode {
        case .phone:
            V4FormField(
                label: RedCodeL10n.string("v4_contacts_add_mode_phone"),
                placeholder: RedCodeL10n.string("v4_contacts_add_phone_placeholder"),
                text: $input,
                prefix: phonePrefix,
                hint: RedCodeL10n.string("v4_contacts_add_phone_hint"),
                error: inputError,
                numeric: true,
                identifier: "add-friend-input",
                onSubmit: actions.search
            )
        case .username:
            V4FormField(
                label: RedCodeL10n.string("v4_contacts_add_mode_username"),
                placeholder: RedCodeL10n.string("v4_contacts_add_username_placeholder"),
                text: $input,
                prefix: "@",
                hint: RedCodeL10n.string("v4_contacts_add_username_hint"),
                error: inputError,
                identifier: "add-friend-input",
                onSubmit: actions.search
            )
        }
    }

    @ViewBuilder
    private var result: some View {
        switch phase {
        case .idle:
            if actions.scan != nil || actions.myQRCode != nil {
                V4Section {
                    if let scan = actions.scan {
                        V4SettingsRow(
                            RedCodeL10n.string("discover_scan"),
                            subtitle: RedCodeL10n.string("v4_contacts_add_scan_hint"),
                            leading: .tinted("ct_scan", .blue),
                            trailing: .chevron,
                            action: scan
                        )
                    }
                    if let qr = actions.myQRCode {
                        V4SettingsRow(
                            RedCodeL10n.string("v4_contacts_add_my_qr"),
                            leading: .tinted("qr", .teal),
                            trailing: .chevron,
                            separator: actions.scan != nil,
                            action: qr
                        )
                    }
                }
                .padding(.top, 12)
            }
        case .loading:
            HStack(spacing: 10) {
                V4Spinner(size: 18)
                Text(verbatim: RedCodeL10n.string("v4_contacts_add_searching"))
                    .font(theme.font(.md))
                    .foregroundColor(theme.colors.textSecondary)
            }
            .frame(maxWidth: .infinity)
            .padding(.vertical, 28)
            .accessibilityIdentifier("add-friend-loading")
        case .notFound:
            V4EmptyState(
                icon: "search",
                title: RedCodeL10n.string("v4_contacts_add_not_found"),
                message: RedCodeL10n.string("v4_contacts_add_not_found_message")
            )
            .accessibilityIdentifier("add-friend-not-found")
        case let .failed(message):
            V4EmptyState(
                icon: "alert",
                title: message,
                actionTitle: RedCodeL10n.string("retry"),
                tone: .error,
                action: actions.search
            )
            .accessibilityIdentifier("add-friend-error")
        case .results:
            VStack(alignment: .leading, spacing: 10) {
                Text(verbatim: RedCodeL10n.string("contacts_search_results"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .padding(.horizontal, 32)
                    .padding(.top, 14)
                ForEach(results, id: \.id) { user in
                    card(user)
                }
            }
            .accessibilityIdentifier("add-friend-results")
        }
    }

    /// 结果卡片（原型 `addCard` / `.ct-card`）：头像 64 + 名字 + @账号 + 箭头（进资料页）、按钮、说明。
    private func card(_ user: AuthUser) -> some View {
        let state = cardState(user)
        return VStack(spacing: 12) {
            Button { actions.open(user) } label: {
                HStack(spacing: 14) {
                    avatar(user)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(verbatim: user.displayName)
                            .font(theme.font(.lg, weight: .semibold))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                        Text(verbatim: "@\(user.username)")
                            .font(theme.font(.sm))
                            .foregroundColor(theme.colors.textSecondary)
                            .lineLimit(1)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    V4Icon("next", size: .xs).foregroundColor(theme.colors.textTertiary)
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            cardButton(state, user: user)
            if let note = note(state) {
                Text(verbatim: note)
                    .font(theme.font(.xs))
                    .foregroundColor(state == .privacyRejected ? theme.colors.danger : theme.colors.textSecondary)
                    .multilineTextAlignment(.center)
                    .frame(maxWidth: .infinity)
                    .accessibilityIdentifier("add-friend-note-\(user.id)")
            }
        }
        .padding(16)
        .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.lg, style: .continuous).fill(theme.surfaces.section))
        .padding(.horizontal, 16)
    }

    @ViewBuilder
    private func cardButton(_ state: V4AddFriendCardState, user: AuthUser) -> some View {
        switch state {
        case .friend:
            V4Button(RedCodeL10n.string("v4_contacts_send_message"), icon: "chats", size: .alert) { actions.chat(user) }
        case .add:
            V4Button(RedCodeL10n.string("contacts_add_friend"), icon: "user_plus", size: .alert) { actions.add(user) }
                .accessibilityIdentifier("add-friend-send-\(user.id)")
        case .sent:
            V4Button(RedCodeL10n.string("contacts_friend_request_sent"), icon: "check", kind: .ghost, size: .alert) {}
                .disabled(true)
        case .incoming:
            V4Button(RedCodeL10n.string("v4_contacts_accept_request"), icon: "ct_user_check", size: .alert) { actions.accept(user) }
        case .privacyRejected:
            V4Button(RedCodeL10n.string("v4_contacts_cannot_add"), icon: "ct_block", kind: .ghost, size: .alert) {}
                .disabled(true)
        }
    }

    private func note(_ state: V4AddFriendCardState) -> String? {
        switch state {
        case .friend: RedCodeL10n.string("v4_contacts_note_already_friend")
        case .sent: RedCodeL10n.string("v4_contacts_note_sent")
        case .incoming: RedCodeL10n.string("v4_contacts_note_incoming")
        case .privacyRejected: RedCodeL10n.string("v4_contacts_request_privacy_rejected")
        case .add: nil
        }
    }
}

// MARK: - 黑名单

/// 黑名单（原型 `blockedView`）：“N 位用户”、行（头像 42、名字、@账号 · 日期加入、解除胶囊）、说明；空态。
struct V4BlockedUsersContent<Avatar: View>: View {
    let users: [BlockedUserInfo]
    let operatingUserID: String?
    let isLoading: Bool
    let errorMessage: String?
    let onBack: () -> Void
    let onOpen: (BlockedUserInfo) -> Void
    let onUnblock: (BlockedUserInfo) -> Void
    let onRetry: () -> Void
    var now = Date()
    @ViewBuilder let avatar: (BlockedUserInfo) -> Avatar

    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("v4_contacts_blocked"), onBack: onBack) {
            EmptyView()
        } content: {
            if users.isEmpty {
                if isLoading {
                    V4Loading()
                } else if let errorMessage {
                    V4ErrorState(title: errorMessage, retry: onRetry)
                } else {
                    V4EmptyState(
                        icon: "ct_block",
                        title: RedCodeL10n.string("mine_blocked_empty_title"),
                        message: RedCodeL10n.string("v4_contacts_blocked_footer")
                    )
                    .padding(.top, 24)
                    .accessibilityIdentifier("blocked-empty")
                }
            } else {
                V4Section(RedCodeL10n.format("v4_contacts_blocked_count", users.count), footer: RedCodeL10n.string("v4_contacts_blocked_footer")) {
                    ForEach(Array(users.enumerated()), id: \.element.id) { index, user in
                        row(user, separator: index > 0)
                    }
                }
                .padding(.top, 8)
                if let errorMessage {
                    Text(verbatim: errorMessage)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.danger)
                        .padding(.horizontal, 32)
                }
            }
        }
    }

    private func row(_ user: BlockedUserInfo, separator: Bool) -> some View {
        let date = V4BlockedDate.display(user.blockedAt, now: now)
        let detail = date.map { "@\(user.username) · " + RedCodeL10n.format("v4_contacts_blocked_at", $0) } ?? "@\(user.username)"
        return HStack(spacing: 12) {
            Button { onOpen(user) } label: {
                HStack(spacing: 12) {
                    avatar(user)
                    VStack(alignment: .leading, spacing: 1) {
                        Text(verbatim: user.displayName)
                            .font(theme.font(.lg, weight: .semibold))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                        Text(verbatim: detail)
                            .font(theme.font(.sm))
                            .foregroundColor(theme.colors.textSecondary)
                            .lineLimit(1)
                    }
                    .padding(.vertical, 8)
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            V4Pill(title: RedCodeL10n.string("mine_blocked_unblock"), busy: operatingUserID == user.userID) { onUnblock(user) }
                .accessibilityIdentifier("blocked-unblock-\(user.userID)")
        }
        .padding(.horizontal, 14)
        .frame(minHeight: 58)
        .overlay(alignment: .top) {
            if separator {
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 68)
            }
        }
    }
}

// MARK: - 备注

/// 设置备注（原型 `remarkView`）：头像 64 + 原昵称 + @账号、备注名输入框（计数）、说明、清除备注。
struct V4RemarkEditContent<Avatar: View>: View {
    let nickname: String
    let username: String
    @Binding var draft: String
    let hasRemark: Bool
    let isSaving: Bool
    let errorMessage: String?
    let onBack: () -> Void
    let onSave: () -> Void
    let onClear: () -> Void
    @ViewBuilder let avatar: () -> Avatar

    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("v4_contacts_remark_title"), onBack: onBack) {
            V4BarButton(.text(RedCodeL10n.string(isSaving ? "contacts_saving" : "save")), action: onSave)
                .disabled(isSaving)
                .accessibilityIdentifier("contact-remark-save")
        } content: {
            VStack(spacing: 4) {
                avatar()
                Text(verbatim: nickname)
                    .font(theme.font(.lg, weight: .semibold))
                    .foregroundColor(theme.colors.text)
                    .padding(.top, 8)
                Text(verbatim: "@\(username)")
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
            }
            .frame(maxWidth: .infinity)
            .padding(.top, 8)
            .padding(.bottom, 22)
            V4FormField(
                label: RedCodeL10n.string("contacts_remark"),
                placeholder: RedCodeL10n.string("v4_contacts_remark_placeholder"),
                text: $draft,
                suffix: "\(draft.count)/\(ContactsController.remarkLimit)",
                hint: RedCodeL10n.string("v4_contacts_remark_hint"),
                error: errorMessage,
                identifier: "contact-remark-input",
                onSubmit: onSave
            )
            .onChange(of: draft) { value in
                if value.count > ContactsController.remarkLimit {
                    draft = String(value.prefix(ContactsController.remarkLimit))
                }
            }
            if hasRemark {
                V4Section {
                    V4SettingsRow(RedCodeL10n.string("v4_contacts_remark_clear"), tone: .danger, centered: true, action: onClear)
                        .accessibilityIdentifier("contact-remark-clear")
                }
                .padding(.top, 22)
            }
        }
    }
}
