import SwiftUI
import RedCodeCore
import RedCodeNetworking

/// 命中片段使用主色加粗（对照 Android `buildHighlightedText`）。
struct HighlightedText: View {
    let text: String
    let query: String
    @Environment(\.v4Theme) private var theme

    var body: some View {
        ChatPresentation.highlightSegments(text: text, query: query)
            .reduce(Text("")) { partial, segment in
                partial + (
                    segment.isMatch
                        ? Text(verbatim: segment.text).foregroundColor(theme.accent.accent).bold()
                        : Text(verbatim: segment.text)
                )
            }
    }
}


/// 全局搜索页（011 T047，原型 `ui-v4/mobile/pages/chatlist.js` `search` / `gsBody`）：搜索框边输边搜，
/// 分段“聊天 / 联系人（好友 + 群成员）/ @用户名（`GET /users/search`）/ 消息”，段名带结果数。
/// 聊天与联系人本地即时筛选；消息与用户名停顿 300ms 后搜索，新关键词取消旧请求、旧结果不覆盖（共享 `GlobalSearchModel`，
/// 与 macOS T100 同一套）。点聊天 / 消息进入会话（消息定位到该条），点好友打开私聊，点群成员 / 用户名结果打开资料。
struct GlobalSearchView: View {
    @ObservedObject var authController: AuthController
    @ObservedObject var listController: ChatListController
    @ObservedObject var contactsController: ContactsController
    let realtimeController: ChatRealtimeController
    let chatServices: ChatServices
    let avatarContext: ChatAvatarContext
    let makeChatDetail: (ChatSummary, String?) -> AnyView

    @StateObject private var model: GlobalSearchModel
    @State private var input = ""
    @State private var segment: V4GlobalSearchSegment = .chats
    @State private var trending: [String] = []
    @State private var openedRoute: SearchOpenRoute?
    @State private var profileSeed: ContactProfileSeed?
    @State private var toast: String?
    @Environment(\.dismiss) private var dismiss
    /// 021：分栏时会话在右栏打开。
    @Environment(\.v4ChatPresenter) private var chatPresenter

    init(
        authController: AuthController,
        listController: ChatListController,
        contactsController: ContactsController,
        realtimeController: ChatRealtimeController,
        chatServices: ChatServices,
        messages: MessageSearchController,
        avatarContext: ChatAvatarContext,
        makeChatDetail: @escaping (ChatSummary, String?) -> AnyView
    ) {
        _authController = ObservedObject(wrappedValue: authController)
        _listController = ObservedObject(wrappedValue: listController)
        _contactsController = ObservedObject(wrappedValue: contactsController)
        self.realtimeController = realtimeController
        self.chatServices = chatServices
        self.avatarContext = avatarContext
        self.makeChatDetail = makeChatDetail
        let isE2EE = chatServices.isEndToEndEncrypted
        _model = StateObject(wrappedValue: GlobalSearchModel(
            messages: messages,
            searchMessages: { [weak messages, weak authController] query in
                // E2EE 时 `MessageSearchController` 自动只搜本机索引。
                await messages?.search(query: query, token: authController?.session?.token)
                AppLog.info("chat", "global search messages=\(messages?.results.count ?? 0) e2ee=\(isE2EE())")
            },
            searchUsers: { [weak authController, weak contactsController] keyword in
                guard let token = authController?.session?.token, let contactsController else { return [] }
                let users = try await contactsController.searchDirectory(keyword: keyword, token: token)
                AppLog.info("chat", "global search users=\(users.count)")
                return users
            }
        ))
    }

    private var token: String? { authController.session?.token }
    private var trimmed: String { input.trimmingCharacters(in: .whitespacesAndNewlines) }

    private var results: V4GlobalSearchResults {
        let query = trimmed
        let active = model.activeQuery == query
        return V4GlobalSearchResults.make(
            query: query,
            chats: listController.chats,
            contacts: contactsController.contacts,
            groupMembers: listController.groupMembers,
            directory: active ? model.directoryUsers : [],
            messages: active ? model.messages.results.map(row(for:)) : [],
            messagesHasMore: active && model.messages.hasMore,
            isPending: !active || model.messages.isSearching || model.isSearchingUsers,
            messageError: active ? model.messages.errorMessage : nil,
            currentUserID: authController.session?.user.id ?? "",
            remarks: contactsController.friendRemarks
        )
    }

    var body: some View {
        V4GlobalSearchPage(onBack: { dismiss() }) {
            V4GlobalSearchContent(
                input: Binding(
                    get: { input },
                    set: { value in
                        let changed = value.trimmingCharacters(in: .whitespacesAndNewlines) != trimmed
                        input = value
                        if changed { segment = .chats }
                        model.update(query: value)
                    }
                ),
                segment: $segment,
                results: results,
                keywords: trending,
                avatarContext: avatarContext,
                actions: .init(
                    submit: { model.submit(query: input) },
                    keyword: { value in
                        input = value
                        segment = .chats
                        model.submit(query: value)
                    },
                    open: open,
                    loadMore: {
                        let query = model.activeQuery
                        Task { await model.messages.loadMore(query: query, token: token) }
                    },
                    retry: { model.retry() }
                )
            )
        }
        .v4Toast($toast)
        .task {
            await loadTrending()
            // 群成员段用本机群成员缓存：没加载过的群补拉一次（每 4 个一批，失败的群跳过）。
            if let rooms = chatServices.rooms, let token { await listController.loadGroupMembers(using: rooms, token: token) }
        }
        .redcodeNavigationDestination(item: $openedRoute.v4CompactOnly(chatPresenter)) { route in
            makeChatDetail(route.chat, route.messageID)
        }
        .v4ForwardsChatRoute($openedRoute, chat: { $0.chat }, messageID: { $0.messageID })
        .redcodeNavigationDestination(item: $profileSeed) { seed in
            ContactProfileView(
                seed: seed,
                authController: authController,
                contactsController: contactsController,
                actions: ContactProfileActions(
                    openChat: { contact in await openPrivateChat(contact) },
                    delete: { contact in await deleteContact(contact) }
                ),
                avatarContext: avatarContext
            )
        }
    }

    private func loadTrending() async {
        guard let token, !chatServices.isEndToEndEncrypted() else { return }
        trending = ((try? await chatServices.actions.fetchTrendingKeywords(token: token)) ?? []).prefix(4).map(\.keyword)
    }

    private func roomTitle(_ result: MessageSearchDisplayResult) -> String {
        let chat = listController.chats.first { $0.roomID == result.roomID }
        let title = chat.map { V4ChatRowModel.title(for: $0, remarks: contactsController.friendRemarks) } ?? result.roomName
        return RedCodeUserText.localizedConversationName(title.trimmingCharacters(in: .whitespacesAndNewlines))
    }

    private func row(for result: MessageSearchDisplayResult) -> V4SearchResultRow {
        let title = roomTitle(result)
        return V4SearchResultRow(
            id: result.id,
            title: title.isEmpty ? result.roomID : title,
            colorSeed: result.roomID,
            time: Self.timeFormatter.string(from: result.timestamp),
            line: "\(GroupPolicy.friendAwareSenderName(senderID: result.senderID, rawName: result.senderName, remarks: contactsController.friendRemarks)): \(result.displayText)"
        )
    }

    private func open(_ hit: ChatSearchHit) {
        switch hit {
        case .chat(let roomID):
            if let chat = listController.chats.first(where: { $0.roomID == roomID }) {
                openedRoute = SearchOpenRoute(chat: chat, messageID: nil)
            }
        case .message(let id):
            openMessage(id)
        case .person(let userID):
            guard let person = results.person(userID: userID) else { return }
            if person.isFriend, let contact = contactsController.contacts.first(where: { $0.userID == userID }) {
                Task { await openPrivateChat(contact) }
            } else {
                profileSeed = ContactProfileSeed(
                    userID: person.userID,
                    username: person.handle ?? "",
                    nickname: person.title,
                    avatarURL: person.avatarURL,
                    avatarObjectKey: person.avatarObjectKey,
                    assumeFriend: person.isFriend
                )
            }
        }
    }

    private func openMessage(_ id: String) {
        guard let result = model.messages.results.first(where: { $0.id == id }) else { return }
        let chat = listController.chats.first { $0.roomID == result.roomID }
        let title = roomTitle(result)
        openedRoute = SearchOpenRoute(
            chat: chat ?? ChatSummary(
                roomID: result.roomID,
                displayName: title.isEmpty ? result.roomID : title,
                roomType: .group,
                lastMessagePreview: result.content,
                lastMessageAt: result.timestamp
            ),
            messageID: result.id
        )
    }

    /// 好友：列表里已有私聊直接打开，否则 `POST /friends/{id}/chat` 取会话（与联系人页同一做法）。
    private func openPrivateChat(_ contact: ContactSummary) async {
        if let existing = listController.chats.first(where: { $0.roomType == .privateChat && $0.friendUserID == contact.userID }) {
            profileSeed = nil
            openedRoute = SearchOpenRoute(chat: existing, messageID: nil)
            return
        }
        guard let token else { return }
        do {
            let chat = try await contactsController.ensurePrivateChat(contact: contact, token: token)
            try listController.upsertChatSummary(chat)
            await realtimeController.syncRooms(listController.chats.map(\.roomID), pruneMissing: false)
            profileSeed = nil
            openedRoute = SearchOpenRoute(chat: chat, messageID: nil)
        } catch {
            toast = RedCodeUserText.message(for: error)
        }
    }

    private func deleteContact(_ contact: ContactSummary) async -> Bool {
        guard let token else { return false }
        do {
            try await contactsController.deleteContact(userID: contact.userID, token: token)
            return true
        } catch {
            toast = RedCodeUserText.message(for: error)
            return false
        }
    }

    static let timeFormatter: DateFormatter = {
        let formatter = DateFormatter()
        formatter.dateFormat = "MM-dd HH:mm"
        return formatter
    }()
}

/// 页面外壳（原型 `search` 页：白底、顶栏“搜索”+ 返回，列表通栏）。
struct V4GlobalSearchPage<Content: View>: View {
    let onBack: () -> Void
    @ViewBuilder let content: () -> Content

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            V4TopBar(RedCodeL10n.string("v4_gs_title"), leading: {
                V4BarButton(.back(count: nil), action: onBack).accessibilityIdentifier("global-search-back")
            }, trailing: { EmptyView() })
            content()
        }
        .background(theme.colors.bg.ignoresSafeArea())
        .redCodeHidesBottomNavigation()
        .redcodeHidesNavigationBar()
    }
}

// MARK: - 结果模型（纯数据，便于单测与离屏快照）

enum V4GlobalSearchSegment: String, CaseIterable, Hashable {
    case chats
    case people
    case usernames
    case messages

    var title: String { RedCodeL10n.string("v4_gs_seg_\(rawValue)") }
    var emptyTitle: String { RedCodeL10n.string("v4_gs_empty_\(rawValue)") }
}

/// 一行聊天 / 人员结果。
struct V4GlobalSearchRowModel: Identifiable, Equatable {
    enum Avatar: Equatable {
        case room(id: String)
        case user(id: String)
    }

    let hit: ChatSearchHit
    let title: String
    /// 副标题：群成员数、`@用户名`、“群成员 · 群名”；私聊为 nil 时显示在线状态（`presenceUserID`）。
    let subtitle: String?
    /// 副标题是否参与关键词高亮（`@用户名`）。
    let highlightsSubtitle: Bool
    let avatar: Avatar
    let avatarURL: String?
    let avatarObjectKey: String?
    let presenceUserID: String?

    var id: ChatSearchHit { hit }
}

struct V4GlobalSearchResults: Equatable {
    var query: String
    var chats: [V4GlobalSearchRowModel] = []
    var people: [V4GlobalSearchRowModel] = []
    var usernames: [V4GlobalSearchRowModel] = []
    var messages: [V4SearchResultRow] = []
    var messagesHasMore = false
    /// 消息 / 用户名搜索未完成（防抖中或请求中）。
    var isPending = false
    var messageError: String?
    /// 人员结果原始数据（点击时取用户名、头像等）。
    var persons: [ChatSearchPerson] = []

    func rows(_ segment: V4GlobalSearchSegment) -> [V4GlobalSearchRowModel] {
        switch segment {
        case .chats: chats
        case .people: people
        case .usernames: usernames
        case .messages: []
        }
    }

    func count(_ segment: V4GlobalSearchSegment) -> Int {
        segment == .messages ? messages.count : rows(segment).count
    }

    var isEmpty: Bool { V4GlobalSearchSegment.allCases.allSatisfy { count($0) == 0 } }

    func person(userID: String) -> ChatSearchPerson? {
        persons.first { $0.userID == userID }
    }

    static func make(
        query: String,
        chats: [ChatSummary],
        contacts: [ContactSummary],
        groupMembers: [String: [RoomMember]],
        directory: [AuthUser],
        messages: [V4SearchResultRow],
        messagesHasMore: Bool,
        isPending: Bool,
        messageError: String?,
        currentUserID: String,
        remarks: [String: String]
    ) -> V4GlobalSearchResults {
        var results = V4GlobalSearchResults(query: query)
        guard !query.isEmpty else { return results }
        results.chats = ChatSearchSections.chats(query: query, chats: chats, remarks: remarks).map { chat in
            let title = RedCodeUserText.localizedConversationName(V4ChatRowModel.title(for: chat, remarks: remarks))
            var subtitle: String?
            if chat.roomType == .group, let members = groupMembers[chat.roomID], !members.isEmpty {
                subtitle = RedCodeL10n.format("contacts_group_member_count", members.count)
            } else if chat.roomType == .favorite {
                subtitle = RedCodeL10n.string("contacts_visible_only_to_you")
            }
            return V4GlobalSearchRowModel(
                hit: .chat(roomID: chat.roomID),
                title: title,
                subtitle: subtitle,
                highlightsSubtitle: false,
                avatar: chat.roomType == .group ? .room(id: chat.roomID) : .user(id: chat.friendUserID ?? chat.roomID),
                avatarURL: chat.avatarURL,
                avatarObjectKey: chat.avatarObjectKey,
                presenceUserID: chat.roomType == .privateChat ? chat.friendUserID : nil
            )
        }
        let people = ChatSearchSections.people(
            query: query,
            contacts: contacts,
            groups: chats,
            groupMembers: groupMembers,
            directory: [],
            excludedUserIDs: [],
            currentUserID: currentUserID,
            remarks: remarks
        )
        let usernames = ChatSearchSections.directoryPeople(
            directory, contacts: contacts, currentUserID: currentUserID, remarks: remarks
        )
        results.people = people.map(row(for:))
        results.usernames = usernames.map(row(for:))
        results.persons = people + usernames.filter { user in !people.contains { $0.userID == user.userID } }
        results.messages = messages
        results.messagesHasMore = messagesHasMore
        results.isPending = isPending
        results.messageError = messageError
        return results
    }

    private static func row(for person: ChatSearchPerson) -> V4GlobalSearchRowModel {
        let subtitle: String?
        var highlights = false
        switch person.source {
        case .groupMember(let groupName):
            subtitle = RedCodeL10n.format("v4_gs_member_of", RedCodeUserText.localizedConversationName(groupName))
        case .contact, .directory:
            subtitle = person.handle.map { "@\($0)" }
            highlights = true
        }
        return V4GlobalSearchRowModel(
            hit: .person(userID: person.userID),
            title: person.title,
            subtitle: subtitle,
            highlightsSubtitle: highlights,
            avatar: .user(id: person.userID),
            avatarURL: person.avatarURL,
            avatarObjectKey: person.avatarObjectKey,
            presenceUserID: nil
        )
    }
}

// MARK: - 界面

struct V4GlobalSearchContent: View {
    struct Actions {
        var submit: () -> Void = {}
        var keyword: (String) -> Void = { _ in }
        var open: (ChatSearchHit) -> Void = { _ in }
        var loadMore: () -> Void = {}
        var retry: () -> Void = {}
    }

    @Binding var input: String
    @Binding var segment: V4GlobalSearchSegment
    let results: V4GlobalSearchResults
    let keywords: [String]
    var avatarContext: ChatAvatarContext = .empty
    var actions = Actions()

    @Environment(\.v4Theme) private var theme

    private var blank: Bool { input.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }

    var body: some View {
        VStack(spacing: 0) {
            // 原型 `.list-head .search`：固定在顶栏下，结果区单独滚动（`.scroll.gs-body`）。
            V4SearchField(RedCodeL10n.string("v4_gs_placeholder"), text: $input)
                .onSubmit(actions.submit)
                .accessibilityIdentifier("global-search-input")
                .padding(.horizontal, 16)
                .padding(.top, 4)
                .padding(.bottom, 8)
            V4ContactsScroll {
                if blank {
                    blankState
                } else {
                    segments
                        .padding(.horizontal, 16)
                        .padding(.top, 4)
                        .padding(.bottom, 10)
                    segmentBody
                }
            }
        }
    }

    // 原型空关键词：常用关键词（服务端热词，E2EE 时没有）+ 提示空态。
    @ViewBuilder
    private var blankState: some View {
        if !keywords.isEmpty {
            V4Section(RedCodeL10n.string("chat_common_keywords")) {
                V4SearchChips(values: keywords, onSelect: actions.keyword).padding(14)
            }
            .accessibilityIdentifier("search-trending-section")
        }
        V4EmptyState(
            icon: "search",
            title: RedCodeL10n.string("v4_gs_blank_title"),
            message: RedCodeL10n.string("v4_gs_blank_text")
        )
        .padding(.top, keywords.isEmpty ? 40 : 8)
        .accessibilityIdentifier("global-search-blank")
    }

    private var segments: some View {
        V4SegmentedControl(
            V4GlobalSearchSegment.allCases.map { item in
                V4SegmentItem(id: item, title: item.title, badge: results.count(item))
            },
            selection: $segment,
            compact: true
        )
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("global-search-segments")
    }

    @ViewBuilder
    private var segmentBody: some View {
        if results.isEmpty, !results.isPending, let error = results.messageError {
            // 本地都没命中、消息搜索又失败：给出可重试的错误，而不是“没有相关聊天”。
            V4EmptyState(
                icon: "search",
                title: RedCodeL10n.string("chat_load_failed"),
                message: error,
                actionTitle: RedCodeL10n.string("chat_retry"),
                tone: .error,
                action: actions.retry
            )
            .padding(.top, 24)
            .accessibilityIdentifier("global-search-error")
        } else if results.isEmpty, !results.isPending {
            V4EmptyState(
                icon: "search",
                title: RedCodeL10n.string("v4_gs_none_title"),
                message: RedCodeL10n.format("v4_gs_none_text", results.query)
            )
            .padding(.top, 24)
            .accessibilityIdentifier("global-search-empty")
        } else if segment == .messages {
            messagesBody
        } else if !results.rows(segment).isEmpty {
            // 原型 `.section.gs-list`：通栏（margin 0、无圆角）。
            VStack(spacing: 0) {
                ForEach(Array(results.rows(segment).enumerated()), id: \.element.id) { index, row in
                    resultRow(row, separator: index > 0)
                }
            }
            .accessibilityElement(children: .contain)
            .accessibilityIdentifier("global-search-section-\(segment.rawValue)")
        } else if segment == .usernames, results.isPending {
            loading
        } else {
            segmentEmpty
        }
    }

    @ViewBuilder
    private var messagesBody: some View {
        if !results.messages.isEmpty {
            VStack(spacing: 0) {
                ForEach(Array(results.messages.enumerated()), id: \.element.id) { index, message in
                    messageRow(message, separator: index > 0)
                }
                if results.messagesHasMore {
                    V4SettingsRow(RedCodeL10n.string("chat_load_more"), tone: .accent, centered: true, separator: true, action: actions.loadMore)
                        .accessibilityIdentifier("search-load-more")
                }
            }
            .accessibilityElement(children: .contain)
            .accessibilityIdentifier("global-search-section-messages")
        } else if results.isPending {
            loading
        } else if let error = results.messageError {
            V4EmptyState(
                icon: "search",
                title: RedCodeL10n.string("chat_load_failed"),
                message: error,
                actionTitle: RedCodeL10n.string("chat_retry"),
                tone: .error,
                action: actions.retry
            )
            .padding(.top, 24)
            .accessibilityIdentifier("global-search-error")
        } else {
            segmentEmpty
        }
    }

    private var loading: some View {
        V4Loading(RedCodeL10n.string("chat_searching"))
            .padding(.top, 24)
            .accessibilityIdentifier("global-search-loading")
    }

    private var segmentEmpty: some View {
        V4EmptyState(
            icon: "search",
            title: segment.emptyTitle,
            message: RedCodeL10n.string("v4_gs_seg_empty_text")
        )
        .padding(.top, 24)
        .accessibilityIdentifier("global-search-segment-empty")
    }

    /// 原型 `.cell.member.gs-row`：42 头像、标题（命中高亮）、副标题；最小行高 60。
    private func resultRow(_ row: V4GlobalSearchRowModel, separator: Bool) -> some View {
        Button { actions.open(row.hit) } label: {
            HStack(spacing: 12) {
                V4ChatAvatarView(
                    subject: avatarSubject(row.avatar),
                    objectKey: row.avatarObjectKey,
                    avatarURL: row.avatarURL,
                    name: row.title,
                    colorSeed: avatarSeed(row.avatar),
                    size: 42,
                    context: avatarContext
                )
                VStack(alignment: .leading, spacing: 2) {
                    HighlightedText(text: row.title, query: results.query)
                        .font(theme.font(.md, weight: .semibold))
                        .foregroundColor(theme.colors.text)
                        .lineLimit(1)
                    if let subtitle = row.subtitle {
                        Group {
                            if row.highlightsSubtitle {
                                HighlightedText(text: subtitle, query: ChatSearchSections.directoryKeyword(results.query))
                            } else {
                                Text(verbatim: subtitle)
                            }
                        }
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineLimit(1)
                    } else if let presenceUserID = row.presenceUserID {
                        V4PresenceStatusText(userID: presenceUserID)
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .padding(.horizontal, 16)
            .frame(minHeight: 60)
            .contentShape(Rectangle())
        }
        .buttonStyle(V4RowPressStyle())
        .overlay(alignment: .top) {
            if separator { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 70) }
        }
        .accessibilityIdentifier(Self.identifier(for: row.hit))
    }

    /// 原型 `.gs-msg`：会话头像 42、会话名 + 右侧日期、“发送者: 片段”两行（命中高亮）。
    private func messageRow(_ result: V4SearchResultRow, separator: Bool) -> some View {
        Button { actions.open(.message(id: result.id)) } label: {
            HStack(alignment: .top, spacing: 12) {
                V4Avatar(name: result.title, colorIndex: V4Avatar.colorIndex(for: result.colorSeed), size: 42)
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 6) {
                        Text(verbatim: result.title)
                            .font(theme.font(.md, weight: .semibold))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                        Spacer(minLength: 4)
                        Text(verbatim: result.time)
                            .font(theme.font(.xs))
                            .foregroundColor(theme.colors.textSecondary)
                    }
                    HighlightedText(text: result.line, query: results.query)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineLimit(2)
                        .multilineTextAlignment(.leading)
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 9)
            .frame(minHeight: 60)
            .contentShape(Rectangle())
        }
        .buttonStyle(V4RowPressStyle())
        .overlay(alignment: .top) {
            if separator { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 70) }
        }
        .accessibilityIdentifier("search-result-\(result.id)")
    }

    static func identifier(for hit: ChatSearchHit) -> String {
        switch hit {
        case .chat(let roomID): "global-search-chat-\(roomID)"
        case .person(let userID): "global-search-person-\(userID)"
        case .message(let id): "search-result-\(id)"
        }
    }

    private func avatarSubject(_ avatar: V4GlobalSearchRowModel.Avatar) -> ChatAvatarView.Subject {
        switch avatar {
        case .room(let id): .room(id: id)
        case .user(let id): .user(id: id)
        }
    }

    private func avatarSeed(_ avatar: V4GlobalSearchRowModel.Avatar) -> String {
        switch avatar {
        case .room(let id), .user(let id): id
        }
    }
}

/// 搜索结果行模型（全局搜索与会话内搜索共用）。
struct V4SearchResultRow: Identifiable, Equatable {
    let id: String
    let title: String
    let colorSeed: String
    let time: String
    let line: String
    var detail: String?
}


/// 关键词胶囊（主色浅底）。
struct V4SearchChips: View {
    let values: [String]
    let onSelect: (String) -> Void
    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 8) {
            ForEach(values, id: \.self) { value in
                Button { onSelect(value) } label: {
                    Text(verbatim: value)
                        .font(theme.font(.sm, weight: .medium))
                        .foregroundColor(theme.accent.accent)
                        .lineLimit(1)
                        .padding(.horizontal, 12)
                        .frame(height: 30)
                        .background(Capsule().fill(theme.accent.accentSoft))
                }
                .buttonStyle(V4PressScaleStyle(scale: 0.96))
            }
            Spacer(minLength: 0)
        }
    }
}

/// 搜索结果分组：头像 + 会话名 / 时间 + 高亮的“发送者: 内容”，可加载更多。
struct V4SearchResultsSection: View {
    let title: String
    let results: [V4SearchResultRow]
    let query: String
    let hasMore: Bool
    let onOpen: (String) -> Void
    let onLoadMore: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4Section(title) {
            ForEach(Array(results.enumerated()), id: \.element.id) { index, result in
                Button { onOpen(result.id) } label: {
                    HStack(alignment: .top, spacing: 12) {
                        V4Avatar(name: result.title, colorIndex: V4Avatar.colorIndex(for: result.colorSeed), size: 40)
                        VStack(alignment: .leading, spacing: 2) {
                            HStack(spacing: 6) {
                                Text(verbatim: result.title)
                                    .font(theme.font(.md, weight: .semibold))
                                    .foregroundColor(theme.colors.text)
                                    .lineLimit(1)
                                Spacer(minLength: 4)
                                Text(verbatim: result.time)
                                    .font(theme.font(.xs))
                                    .foregroundColor(theme.colors.textSecondary)
                            }
                            HighlightedText(text: result.line, query: query)
                                .font(theme.font(.sm))
                                .foregroundColor(theme.colors.textSecondary)
                                .lineLimit(2)
                                .multilineTextAlignment(.leading)
                            if let detail = result.detail {
                                Text(verbatim: detail)
                                    .font(theme.font(.xs))
                                    .foregroundColor(theme.colors.textTertiary)
                                    .lineLimit(1)
                            }
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                    }
                    .padding(.horizontal, 14)
                    .padding(.vertical, 10)
                    .contentShape(Rectangle())
                }
                .buttonStyle(V4RowPressStyle())
                .overlay(alignment: .top) {
                    if index > 0 { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 66) }
                }
                .accessibilityIdentifier("search-result-\(result.id)")
            }
            if hasMore {
                V4SettingsRow(RedCodeL10n.string("chat_load_more"), tone: .accent, centered: true, separator: true, action: onLoadMore)
                    .accessibilityIdentifier("search-load-more")
            }
        }
    }
}

struct SearchOpenRoute: Identifiable, Hashable {
    let chat: ChatSummary
    let messageID: String?

    var id: String { chat.roomID + "|" + (messageID ?? "") }

    static func == (lhs: SearchOpenRoute, rhs: SearchOpenRoute) -> Bool { lhs.id == rhs.id }
    func hash(into hasher: inout Hasher) { hasher.combine(id) }
}
