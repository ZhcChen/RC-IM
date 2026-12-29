import SwiftUI
import RedCodeNetworking
import RedCodeStorage

// v4 会话列表的子页（011 T027）：已归档、新建聊天选人。原型 `chatlist.js` 的 `archive`、`new-chat`。

// MARK: - 外壳动作

/// 聊天 Tab 根页向外壳发出的动作：打开“+”菜单、直接打开菜单里的某一项（空态的“发起聊天”）。
public struct V4ChatsShellActions: Sendable {
    public var openPlusMenu: @MainActor () -> Void
    public var open: @MainActor (V4PlusMenuEntry) -> Void

    public init(
        openPlusMenu: @escaping @MainActor () -> Void = {},
        open: @escaping @MainActor (V4PlusMenuEntry) -> Void = { _ in }
    ) {
        self.openPlusMenu = openPlusMenu
        self.open = open
    }
}

private struct V4ChatsShellActionsKey: EnvironmentKey {
    static let defaultValue = V4ChatsShellActions()
}

public extension EnvironmentValues {
    var v4ChatsShellActions: V4ChatsShellActions {
        get { self[V4ChatsShellActionsKey.self] }
        set { self[V4ChatsShellActionsKey.self] = newValue }
    }
}

// MARK: - 子页骨架

/// v4 子页骨架：顶栏 + 内容，隐藏系统导航栏与外壳底栏。
struct V4SubPage<TopBar: View, Content: View>: View {
    var style: V4TopBarStyle = .plain
    @ViewBuilder let topBar: () -> TopBar
    @ViewBuilder let content: () -> Content

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            topBar()
            content()
                .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .background((style == .grouped ? theme.surfaces.grouped : theme.colors.bg).ignoresSafeArea())
        .redcodeHidesNavigationBar()
        .redCodeHidesBottomNavigation()
    }
}

// MARK: - 已归档

/// “已归档”页：列出本机记下的归档会话（见 `V4ArchivedChat`），点开进入会话，长按取消归档或删除记录。
struct V4ArchiveView: View {
    @ObservedObject var listController: ChatListController
    let remarks: [String: String]
    let avatarContext: ChatAvatarContext
    let onOpen: (ChatSummary) -> AnyView
    /// 恢复会话；返回是否成功。
    let onRestore: (String) async -> Bool
    /// 019：从服务端刷新已归档列表；删除聊天（返回是否成功）。nil 时沿用本机记录。
    var onRefresh: (() async -> Void)? = nil
    var onDeleteChat: ((ChatSummary) async -> Bool)? = nil
    /// 标为已读 / 未读（011 T052，原型 `chatlist.js` 已归档菜单）；nil 时不显示。
    var onMarkRead: ((ChatSummary) async -> Bool)? = nil
    var onMarkUnread: ((ChatSummary) async -> Bool)? = nil

    /// 服务端已归档列表优先（019 `GET /chats/archived`），旧服务端回退本机记录。
    private var archived: [V4ArchivedChat] {
        listController.serverArchivedChats.map { $0.map { V4ArchivedChat(chat: $0) } } ?? listController.archivedChats
    }

    @Environment(\.dismiss) private var dismiss
    @Environment(\.v4Theme) private var theme
    @State private var openChat: V4ArchivedChat?
    /// 021：分栏时归档会话也在右栏打开。
    @Environment(\.v4ChatPresenter) private var chatPresenter
    @State private var menuChat: V4ArchivedChat?
    @State private var toast: String?

    var body: some View {
        V4SubPage {
            V4TopBar(RedCodeL10n.string("v4_archive_title"), leading: {
                V4BarButton(.back(count: nil)) { dismiss() }
                    .accessibilityIdentifier("archive-back")
            }, trailing: { EmptyView() })
        } content: {
            if archived.isEmpty {
                V4EmptyState(
                    icon: "archive",
                    title: RedCodeL10n.string("v4_archive_empty_title"),
                    message: RedCodeL10n.string("v4_archive_empty_text"),
                    actionTitle: RedCodeL10n.string("v4_archive_back")
                ) {
                    dismiss()
                }
                .frame(maxHeight: .infinity)
            } else {
                list
            }
        }
        .v4ActionSheet(
            isPresented: Binding(get: { menuChat != nil }, set: { if !$0 { menuChat = nil } }),
            title: menuChat.map { V4ChatRowModel.title(for: $0.summary, remarks: remarks) },
            actions: menuActions
        )
        .v4Toast($toast)
        .redcodeNavigationDestination(item: $openChat.v4CompactOnly(chatPresenter)) { chat in
            onOpen(chat.summary)
        }
        .v4ForwardsChatRoute($openChat, chat: { $0.summary })
        .task { await onRefresh?() }
    }

    private var list: some View {
        let chats = archived
        let context = V4ChatRowModel.Context(currentUserID: "", remarks: remarks)
        return ScrollView {
            LazyVStack(spacing: 0) {
                tip
                ForEach(chats) { chat in
                    let model = V4ChatRowModel.archived(chat, context: context)
                    V4ChatRow(model: model, showsSeparator: chat.roomID != chats.last?.roomID) {
                        V4ChatAvatarView(
                            chat: chat.summary, title: model.title, context: avatarContext, showsPresence: false
                        )
                    }
                    .onTapGesture {
                        // 021：分栏时再点右栏已打开的会话保持原样（与会话列表一致）。
                        guard chatPresenter?.selectedChatID != chat.roomID else { return }
                        openChat = chat
                    }
                    .onLongPressGesture(minimumDuration: 0.45) { menuChat = chat }
                    .accessibilityAddTraits(.isButton)
                    .accessibilityIdentifier("archive.row.\(chat.roomID)")
                }
            }
        }
        .accessibilityIdentifier("archive.list")
    }

    /// 说明条（原型 `.arch-tip`）。
    private var tip: some View {
        HStack(alignment: .top, spacing: 8) {
            V4Icon("info", size: .sm).foregroundColor(theme.colors.textTertiary)
            Text(verbatim: RedCodeL10n.string("v4_archive_tip"))
                .font(theme.font(.xs))
                .foregroundColor(theme.colors.textSecondary)
                .lineSpacing(theme.fontScale.scaled(V4TextSize.xs.points) * 0.3)
                .fixedSize(horizontal: false, vertical: true)
                .frame(maxWidth: .infinity, alignment: .leading)
        }
        .padding(EdgeInsets(top: 8, leading: 16, bottom: 10, trailing: 16))
        .background(theme.colors.bgSecondary)
    }

    private var menuActions: [V4SheetAction] {
        guard let chat = menuChat else { return [] }
        var readActions: [V4SheetAction] = []
        let summary = archived.first { $0.roomID == chat.roomID }?.summary ?? chat.summary
        switch V4ChatMenuEntry.readEntry(for: summary, canMarkUnread: listController.canMarkUnread) {
        case .markRead?:
            if let onMarkRead {
                readActions.append(V4SheetAction(RedCodeL10n.string(V4ChatMenuEntry.markRead.titleKey), icon: V4ChatMenuEntry.markRead.iconName) {
                    Task {
                        if await onMarkRead(summary) {
                            toast = RedCodeL10n.string("v4_toast_marked_read")
                        } else if let message = listController.errorMessage {
                            toast = message
                        }
                    }
                })
            }
        case .markUnread?:
            if let onMarkUnread {
                readActions.append(V4SheetAction(RedCodeL10n.string(V4ChatMenuEntry.markUnread.titleKey), icon: V4ChatMenuEntry.markUnread.iconName) {
                    Task {
                        if await onMarkUnread(summary) {
                            toast = RedCodeL10n.string("v4_toast_marked_unread")
                        } else if let message = listController.errorMessage {
                            toast = message
                        }
                    }
                })
            }
        default:
            break
        }
        return readActions + [
            V4SheetAction(RedCodeL10n.string("v4_chat_unarchive"), icon: "unarchive") {
                Task {
                    if await onRestore(chat.roomID) {
                        toast = RedCodeL10n.string("v4_toast_unarchived")
                    } else if let message = listController.errorMessage {
                        toast = message
                    }
                }
            },
            V4SheetAction(RedCodeL10n.string("chat_delete"), icon: "trash", danger: true) {
                guard let onDeleteChat else {
                    listController.removeArchivedRecord(roomID: chat.roomID)
                    closePaneIfShowing(chat.roomID)
                    toast = RedCodeL10n.string("v4_toast_deleted")
                    return
                }
                Task {
                    if await onDeleteChat(chat.summary) {
                        closePaneIfShowing(chat.roomID)
                        toast = RedCodeL10n.string("v4_chat_deleted_toast")
                    } else if let message = listController.errorMessage {
                        toast = message
                    }
                }
            },
        ]
    }

    /// 021：归档会话不在会话列表里，右栏不会因列表变化自动关闭；删除的正是右栏当前会话时在这里关掉。
    private func closePaneIfShowing(_ roomID: String) {
        chatPresenter?.closeIfShowing(roomID)
    }
}

extension V4ArchivedChat: Hashable {
    public func hash(into hasher: inout Hasher) {
        hasher.combine(roomID)
    }
}

// MARK: - 新建聊天

/// “新建聊天”选人页（原型 `new-chat`）：搜索备注 / 昵称 / 账号，快捷入口（新建群组、添加好友、扫一扫），
/// 联系人按首字母分组；点联系人打开（必要时创建）私聊。
struct V4NewChatView: View {
    @ObservedObject var contactsController: ContactsController
    let avatarContext: ChatAvatarContext
    /// 快捷入口（不含“新建聊天”自己）。
    let shortcuts: [V4PlusMenuEntry]
    let destination: (V4PlusMenuEntry) -> AnyView
    let token: String?
    let onPick: (ContactSummary) async -> Void

    @Environment(\.dismiss) private var dismiss
    @Environment(\.v4Theme) private var theme
    @State private var query = ""
    @State private var route: V4PlusMenuEntry?
    @State private var openingUserID: String?

    var body: some View {
        V4SubPage {
            V4TopBar(RedCodeL10n.string("v4_menu_new_chat"), leading: {
                V4BarButton(.text(RedCodeL10n.string("cancel"))) { dismiss() }
                    .accessibilityIdentifier("new-chat-cancel")
            }, trailing: { EmptyView() })
        } content: {
            VStack(spacing: 0) {
                V4SearchField(RedCodeL10n.string("v4_new_chat_search"), text: $query)
                    .padding(.horizontal, 16)
                    .padding(.bottom, 6)
                    .accessibilityIdentifier("new-chat-search")
                ScrollView {
                    LazyVStack(spacing: 0) {
                        if query.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                            shortcutRows
                        }
                        contactList
                        Color.clear.frame(height: 40)
                    }
                }
            }
        }
        .redcodeNavigationDestination(item: $route) { entry in
            destination(entry)
        }
        .task {
            // 联系人页还没打开过时这里先读缓存再刷新，保证列表不为空。
            if contactsController.contacts.isEmpty {
                try? contactsController.loadCachedContacts()
                if let token { try? await contactsController.refreshContacts(token: token) }
            }
        }
    }

    /// 快捷入口（原型 `.nc-actions`）：主色图标 + 主色文字。
    private var shortcutRows: some View {
        VStack(spacing: 0) {
            ForEach(Array(shortcuts.enumerated()), id: \.element) { index, entry in
                Button { route = entry } label: {
                    HStack(spacing: 12) {
                        V4Icon(entry.iconName, size: .md)
                            .frame(width: 30)
                        Text(verbatim: entry.title)
                            .font(theme.font(.md))
                            .lineLimit(1)
                        Spacer(minLength: 0)
                    }
                    .foregroundColor(theme.accent.accent)
                    .padding(.horizontal, 14)
                    .frame(minHeight: 46)
                    .contentShape(Rectangle())
                }
                .buttonStyle(V4RowPressStyle())
                .overlay(alignment: .top) {
                    if index > 0 {
                        Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 56)
                    }
                }
                .accessibilityIdentifier("new-chat-\(entry.rawValue)")
            }
        }
        .padding(.bottom, 6)
    }

    @ViewBuilder
    private var contactList: some View {
        let sections = V4NewChatDirectory.sections(contacts: contactsController.contacts, query: query)
        if contactsController.contacts.isEmpty {
            if contactsController.isLoading {
                V4Loading()
            } else {
                V4EmptyState(
                    icon: "user",
                    title: RedCodeL10n.string("v4_new_chat_empty_title"),
                    message: RedCodeL10n.string("v4_new_chat_empty_text"),
                    actionTitle: shortcuts.contains(.addFriend) ? RedCodeL10n.string("contacts_add_friend") : nil
                ) {
                    route = .addFriend
                }
            }
        } else if sections.isEmpty {
            V4EmptyState(
                icon: "search",
                title: RedCodeL10n.string("v4_new_chat_no_match_title"),
                message: RedCodeL10n.format("v4_new_chat_no_match_text", query.trimmingCharacters(in: .whitespacesAndNewlines))
            )
        } else {
            ForEach(sections) { section in
                Text(verbatim: section.letter)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 16)
                    .padding(.vertical, 4)
                    .background(theme.colors.bgSecondary)
                    .accessibilityAddTraits(.isHeader)
                ForEach(Array(section.contacts.enumerated()), id: \.element.id) { index, contact in
                    V4NewChatContactRow(
                        contact: contact,
                        avatarContext: avatarContext,
                        showsSeparator: index > 0,
                        isOpening: openingUserID == contact.userID
                    ) {
                        guard openingUserID == nil else { return }
                        openingUserID = contact.userID
                        Task {
                            await onPick(contact)
                            openingUserID = nil
                        }
                    }
                }
            }
        }
    }
}

/// 联系人行（原型 `.cell.member`）：头像 42，名称（备注优先）+ 有备注时灰色原昵称，下一行在线状态。
struct V4NewChatContactRow: View {
    let contact: ContactSummary
    let avatarContext: ChatAvatarContext
    let showsSeparator: Bool
    let isOpening: Bool
    let action: () -> Void

    @Environment(\.v4Theme) private var theme

    /// 有备注时名称后跟原昵称（没有昵称用账号）。
    private var originalName: String? {
        guard let remark = contact.remark?.trimmingCharacters(in: .whitespacesAndNewlines), !remark.isEmpty else { return nil }
        let nickname = contact.nickname?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        let name = nickname.isEmpty ? contact.username : nickname
        return name == remark ? nil : name
    }

    var body: some View {
        Button(action: action) {
            HStack(spacing: 12) {
                V4ChatAvatarView(
                    subject: .user(id: contact.userID),
                    objectKey: contact.avatarObjectKey,
                    avatarURL: contact.avatarURL,
                    name: contact.displayName,
                    colorSeed: contact.userID,
                    size: 42,
                    context: avatarContext,
                    presenceUserID: contact.userID
                )
                VStack(alignment: .leading, spacing: 1) {
                    HStack(spacing: 6) {
                        Text(verbatim: contact.displayName)
                            .font(theme.font(.md, weight: .semibold))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                        if let originalName {
                            Text(verbatim: originalName)
                                .font(theme.font(.sm))
                                .foregroundColor(theme.colors.textSecondary)
                                .lineLimit(1)
                        }
                    }
                    V4PresenceStatusText(userID: contact.userID)
                }
                Spacer(minLength: 0)
                if isOpening {
                    V4Spinner(size: 18)
                }
            }
            .padding(.horizontal, 14)
            .frame(minHeight: 54)
            .contentShape(Rectangle())
        }
        .buttonStyle(V4RowPressStyle())
        .overlay(alignment: .top) {
            if showsSeparator {
                Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 68)
            }
        }
        .accessibilityIdentifier("new-chat-contact-\(contact.userID)")
    }
}

/// 在线状态文字（在线为主色，其余次要色）；没有数据时不占位。
struct V4PresenceStatusText: View {
    let userID: String?
    var size: V4TextSize = .sm

    @Environment(\.presenceController) private var controller

    var body: some View {
        if let controller {
            V4PresenceStatusTextContent(controller: controller, userID: userID, size: size)
        }
    }
}

private struct V4PresenceStatusTextContent: View {
    @ObservedObject var controller: PresenceController
    let userID: String?
    let size: V4TextSize

    @Environment(\.v4Theme) private var theme

    var body: some View {
        let presence = controller.presence(for: userID)
        if let text = PresenceText.subtitle(for: presence, now: Date()) {
            Text(verbatim: text)
                .font(theme.font(size))
                .foregroundColor(presence?.online == true ? theme.accent.accent : theme.colors.textSecondary)
                .lineLimit(1)
                .accessibilityIdentifier("chat-header-presence")
        }
    }
}
