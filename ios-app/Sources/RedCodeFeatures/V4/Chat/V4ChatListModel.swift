import Foundation
import RedCodeNetworking

// v4 会话列表的纯逻辑（011 T027）：分组筛选、会话行内容、列表时间、本机归档记录。
// 不依赖 SwiftUI，全部可单测（Tests/RedCodeFeaturesTests/V4ChatListTests.swift）。

/// 服务端是否提供 v4 会话接口（分组、标为未读、全部已读）。
public enum V4ChatServerSupport: Equatable, Sendable {
    /// 还没探测过（刚启动或探测请求因网络失败）。
    case unknown
    case supported
    /// v3 服务端（新接口 404）：只显示内置分组，隐藏「标为未读」，「全部已读」逐个会话上报。
    case unsupported
}

/// 会话列表顶部的分组：内置四项 + 服务端自定义分组。
public enum V4ChatFolderFilter: Identifiable, Equatable, Sendable {
    case all
    case unread
    case privateChats
    case groups
    case custom(ChatFolder)

    public var id: String {
        switch self {
        case .all: "all"
        case .unread: "unread"
        case .privateChats: "private"
        case .groups: "group"
        case .custom(let folder): "folder-\(folder.id)"
        }
    }

    public var title: String {
        switch self {
        case .all: RedCodeL10n.string("v4_folder_all")
        case .unread: RedCodeL10n.string("v4_folder_unread")
        case .privateChats: RedCodeL10n.string("v4_folder_private")
        case .groups: RedCodeL10n.string("v4_folder_groups")
        case .custom(let folder):
            folder.emoji.map { "\($0) \(folder.name)" } ?? folder.name
        }
    }

    /// 内置分组（顺序固定）。
    public static let builtIn: [V4ChatFolderFilter] = [.all, .unread, .privateChats, .groups]

    /// 胶囊列表：内置四项在前，自定义分组按 `position`、创建时间排在后面；
    /// 服务端不支持（或还没探测到）时只有内置四项。
    public static func list(folders: [ChatFolder], support: V4ChatServerSupport) -> [V4ChatFolderFilter] {
        guard support == .supported else { return builtIn }
        return builtIn + sorted(folders).map(V4ChatFolderFilter.custom)
    }

    /// 未删除的分组按 `position`、创建时间、id 排序（与服务端列表顺序一致）。
    public static func sorted(_ folders: [ChatFolder]) -> [ChatFolder] {
        folders.filter { !$0.isDeleted }.sorted { lhs, rhs in
            if lhs.position != rhs.position { return lhs.position < rhs.position }
            let l = lhs.createdAt ?? .distantPast
            let r = rhs.createdAt ?? .distantPast
            if l != r { return l < r }
            return lhs.id < rhs.id
        }
    }

    /// 按 id 合并一批变化的分组（增量接口与 WebSocket 推送共用）：`deleted_at` 非空即移除；
    /// 同一分组以 `updated_at` 较新的为准（最后写入为准）。
    public static func merging(_ current: [ChatFolder], changes: [ChatFolder]) -> [ChatFolder] {
        var byID = Dictionary(current.map { ($0.id, $0) }, uniquingKeysWith: { _, new in new })
        for change in changes {
            if let existing = byID[change.id],
               let old = existing.updatedAt, let new = change.updatedAt, new < old {
                continue
            }
            byID[change.id] = change.isDeleted ? nil : change
        }
        return sorted(Array(byID.values))
    }

    /// 这个分组本身就是“未读”（内置未读，或自定义分组排除了已读）：胶囊上不再重复显示未读角标。
    public var isUnreadKind: Bool {
        switch self {
        case .unread: true
        case .custom(let folder): folder.excludeFlags.contains(.read)
        case .all, .privateChats, .groups: false
        }
    }

    /// 会话是否属于该分组。`remarks`：好友备注（userID → 备注），用于“客户”类型。
    /// 规则同原型 `ChatlyPrefs.match`：先看排除条件，再看指定会话，最后按类型任一命中；
    /// 没有任何包含条件的分组视为“全部”（只受排除条件约束）。
    public func matches(_ chat: ChatSummary, remarks: [String: String] = [:]) -> Bool {
        switch self {
        case .all:
            return true
        case .unread:
            return chat.isUnreadForList
        case .privateChats:
            return chat.roomType == .privateChat
        case .groups:
            return chat.roomType == .group
        case .custom(let folder):
            if folder.excludeFlags.contains(.muted), chat.notificationMode == .muted { return false }
            if folder.excludeFlags.contains(.read), !chat.isUnreadForList { return false }
            if folder.excludeRoomIDs.contains(chat.roomID) { return false }
            if folder.includeRoomIDs.contains(chat.roomID) { return true }
            let types = folder.includeTypes
            if types.isEmpty { return folder.includeRoomIDs.isEmpty }
            if types.contains(.privateChats), chat.roomType == .privateChat { return true }
            if types.contains(.groups), chat.roomType == .group { return true }
            if types.contains(.unread), chat.isUnreadForList { return true }
            if types.contains(.muted), chat.notificationMode == .muted { return true }
            if types.contains(.customers), chat.roomType == .privateChat,
               let userID = chat.friendUserID,
               let remark = remarks[userID], !remark.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                return true
            }
            return false
        }
    }

    public func filter(_ chats: [ChatSummary], remarks: [String: String] = [:]) -> [ChatSummary] {
        chats.filter { matches($0, remarks: remarks) }
    }

    /// 胶囊角标：该分组内有未读（含手动标未读）的会话数；“未读”类分组不显示。
    public func unreadBadgeCount(in chats: [ChatSummary], remarks: [String: String] = [:]) -> Int {
        guard !isUnreadKind else { return 0 }
        return chats.reduce(0) { $0 + ($1.isUnreadForList && matches($1, remarks: remarks) ? 1 : 0) }
    }
}

/// 会话行右侧的未读角标。
public enum V4ChatRowBadge: Equatable, Sendable {
    /// 未读数（已格式化，超过 999 为 “999+”）。
    case count(String)
    /// 手动标为未读且没有未读消息：只显示一个圆点角标。
    case marked
}

/// 最后一条消息的类型图标（预览文字前）。
public enum V4ChatPreviewKind: String, Equatable, Sendable {
    case image
    case video
    case voice
    case file
    /// 贴纸（`last_message.is_sticker`，或早期服务端正文 `[Sticker]`）。
    case sticker

    public var iconName: String {
        switch self {
        case .sticker: "sticker"
        case .image: "image"
        case .video: "video"
        case .voice: "mic"
        case .file: "file"
        }
    }
}

/// 会话行要显示的全部内容（原型 `ChatlyRender.chatRow`）。
public struct V4ChatRowModel: Equatable, Sendable {
    /// 名称：收藏夹用固定文案；私聊好友备注优先。
    public var title: String
    public let time: String
    /// 最后一条是自己发出的：时间前显示送达状态。列表数据没有对方已读状态，只显示“已送达”单勾。
    public let showsOutgoingTick: Bool
    /// 群聊里他人消息的发送者前缀（不含冒号）。
    public let previewSender: String?
    public let previewKind: V4ChatPreviewKind?
    public let previewText: String
    /// 没有任何消息时的占位（次要色）。
    public let previewIsPlaceholder: Bool
    /// 024：有未读的 @ 我（含 @所有人）时显示圆形“@”标记（静音会话也保持强调色，与 TG 一致）。
    public let showsMention: Bool
    public let badge: V4ChatRowBadge?
    /// 静音会话的角标用灰底。
    public let badgeMuted: Bool
    /// 置顶图标：没有未读角标时才显示（同原型）。
    public let showsPinMark: Bool
    /// 名称后的静音图标。
    public let showsMutedIcon: Bool
    public let isPinned: Bool
    /// 未发送的草稿（011 T052）：有值时预览行显示“[草稿] 正文”，替代最后一条消息。
    public var draftText: String?

    public struct Context: Sendable {
        public var currentUserID: String
        /// 好友备注（userID → 备注）。
        public var remarks: [String: String]
        /// 后台开关「群成员资料仅群主/管理员可见」：开启时群消息的发送者前缀不回落账号。
        public var profileAdminOnly: Bool
        public var now: Date
        public var calendar: Calendar
        public var locale: Locale

        public init(
            currentUserID: String,
            remarks: [String: String] = [:],
            profileAdminOnly: Bool = false,
            now: Date = Date(),
            calendar: Calendar = .current,
            locale: Locale? = nil
        ) {
            self.currentUserID = currentUserID
            self.remarks = remarks
            self.profileAdminOnly = profileAdminOnly
            self.now = now
            self.calendar = calendar
            self.locale = locale ?? RedCodeL10n.effectiveLanguage.locale
        }
    }

    init(
        title: String,
        time: String = "",
        showsOutgoingTick: Bool = false,
        previewSender: String? = nil,
        previewKind: V4ChatPreviewKind? = nil,
        previewText: String = "",
        previewIsPlaceholder: Bool = false,
        showsMention: Bool = false,
        badge: V4ChatRowBadge? = nil,
        badgeMuted: Bool = false,
        showsPinMark: Bool = false,
        showsMutedIcon: Bool = false,
        isPinned: Bool = false
    ) {
        self.title = title
        self.time = time
        self.showsOutgoingTick = showsOutgoingTick
        self.previewSender = previewSender
        self.previewKind = previewKind
        self.previewText = previewText
        self.previewIsPlaceholder = previewIsPlaceholder
        self.showsMention = showsMention
        self.badge = badge
        self.badgeMuted = badgeMuted
        self.showsPinMark = showsPinMark
        self.showsMutedIcon = showsMutedIcon
        self.isPinned = isPinned
    }

    /// “已归档”页的行：只有名称与归档日期（本机记录不保存消息预览）。
    public static func archived(_ chat: V4ArchivedChat, context: Context) -> V4ChatRowModel {
        V4ChatRowModel(
            title: title(for: chat.summary, remarks: context.remarks),
            time: V4ChatListTime.label(
                chat.archivedAt,
                now: context.now,
                calendar: context.calendar,
                locale: context.locale,
                yesterdayLabel: RedCodeL10n.string("chat_yesterday")
            ),
            previewText: RedCodeL10n.string("v4_archive_title"),
            previewIsPlaceholder: true
        )
    }

    public init(chat: ChatSummary, context: Context) {
        title = Self.title(for: chat, remarks: context.remarks)
        time = V4ChatListTime.label(
            chat.lastMessageAt,
            now: context.now,
            calendar: context.calendar,
            locale: context.locale,
            yesterdayLabel: RedCodeL10n.string("chat_yesterday")
        )

        let last = chat.lastMessage
        let lastIsCurrent = last != nil && last?.id == chat.lastMessageID
        let isOutgoing = lastIsCurrent && !context.currentUserID.isEmpty && last?.senderID == context.currentUserID
        showsOutgoingTick = isOutgoing

        let rawPreview = chat.lastMessagePreview.trimmingCharacters(in: .whitespacesAndNewlines)
        if rawPreview.isEmpty {
            previewSender = nil
            previewKind = nil
            previewText = RedCodeL10n.string("chat_no_messages")
            previewIsPlaceholder = true
        } else {
            previewIsPlaceholder = false
            let kind = lastIsCurrent ? Self.kind(for: last, preview: rawPreview) : nil
            previewKind = kind
            let localized = RedCodeUserText.localizedSummary(rawPreview)
            // 有类型图标时去掉占位文字两侧的方括号（图标已表明类型）。
            previewText = kind != nil ? Self.strippingBrackets(localized) : localized
            if chat.roomType == .group, lastIsCurrent, let last, last.messageType != .system {
                // 群里自己发的显示“你:”（原型 `last.sender = "你"`），同时保留送达勾。
                previewSender = isOutgoing
                    ? RedCodeL10n.string("v4_chat_preview_you")
                    : Self.senderPrefix(for: last, context: context)
            } else {
                previewSender = nil
            }
        }

        showsMention = Self.showsMentionMark(chat)
        if chat.unreadCount > 0 {
            badge = .count(chat.unreadCount > 999 ? "999+" : "\(chat.unreadCount)")
        } else if chat.markedUnread {
            badge = .marked
        } else {
            badge = nil
        }
        badgeMuted = chat.notificationMode == .muted
        isPinned = chat.isPinned
        showsPinMark = chat.isPinned && badge == nil && !showsMention
        showsMutedIcon = chat.notificationMode == .muted
    }

    /// 024 FR-006：群聊且服务端 / 本地增量算出的未读 @ 数大于 0 时显示“@”标记（私聊恒不显示）。
    static func showsMentionMark(_ chat: ChatSummary) -> Bool {
        chat.roomType == .group && chat.unreadMentionCount > 0
    }

    /// 会话名称：收藏夹固定文案；私聊本机好友备注优先（服务端名称里已含备注，本机刚改的备注更新更快）。
    /// 不含“（已注销）”后缀（macOS 自行组合）；带后缀的会话名用 `PeerAccountPresentation.conversationTitle`。
    public static func title(for chat: ChatSummary, remarks: [String: String]) -> String {
        if chat.roomType == .favorite { return RedCodeL10n.string("chat_favorite_chat") }
        if chat.roomType == .privateChat, let userID = chat.friendUserID,
           let remark = remarks[userID]?.trimmingCharacters(in: .whitespacesAndNewlines), !remark.isEmpty {
            return remark
        }
        return RedCodeUserText.localizedConversationName(chat.displayName)
    }

    /// 群消息预览的发送者：好友备注 > 昵称 > 账号；开关开启时不回落账号（没有昵称就不显示前缀）。
    static func senderPrefix(for message: ChatMessagePreview, context: Context) -> String? {
        if let remark = context.remarks[message.senderID]?.trimmingCharacters(in: .whitespacesAndNewlines), !remark.isEmpty {
            return remark
        }
        if let nickname = message.senderNickname?.trimmingCharacters(in: .whitespacesAndNewlines), !nickname.isEmpty {
            return nickname
        }
        guard !context.profileAdminOnly else { return nil }
        let username = message.senderUsername.trimmingCharacters(in: .whitespacesAndNewlines)
        return username.isEmpty ? nil : username
    }

    /// 附件类消息且预览是服务端占位摘要（“[图片]”等）时给出类型图标；带说明文字的图片也算图片。
    static func kind(for message: ChatMessagePreview?, preview: String) -> V4ChatPreviewKind? {
        guard let message else { return nil }
        switch message.messageType {
        case .image: return message.isSticker || preview == RedCodeUserText.stickerPlaceholder ? .sticker : .image
        case .video: return .video
        case .audio: return .voice
        case .file: return .file
        case .text, .mixed, .system, .unknown: return nil
        }
    }

    static func strippingBrackets(_ text: String) -> String {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard trimmed.count > 2, trimmed.hasPrefix("["), trimmed.hasSuffix("]"),
              !trimmed.dropFirst().dropLast().contains(where: { $0 == "[" || $0 == "]" }) else { return text }
        return String(trimmed.dropFirst().dropLast())
    }
}

/// 会话行长按菜单的项（原型 `chatlist.js` 的 `openMenu`）。
public enum V4ChatMenuEntry: String, Equatable, Sendable {
    case pin
    case unpin
    case mute
    case unmute
    case markRead = "mark-read"
    case markUnread = "mark-unread"
    case archive
    case delete

    /// 菜单项（按原型顺序）：置顶、静音、标为已读 / 未读、归档、删除。
    ///
    /// - 收藏夹没有菜单（v3 规则）；
    /// - 没有房间接口时不显示置顶与静音；
    /// - 「标为未读」只在 v4 服务端显示；「标为已读」在有未读消息时始终可用（沿用现有已读上报），
    ///   只有手动标记时需要 v4 服务端才能取消。
    public static func entries(for chat: ChatSummary, canPinOrMute: Bool, canMarkUnread: Bool) -> [V4ChatMenuEntry] {
        guard chat.roomType != .favorite else { return [] }
        var entries: [V4ChatMenuEntry] = []
        if canPinOrMute {
            entries.append(chat.isPinned ? .unpin : .pin)
            entries.append(chat.notificationMode == .all ? .mute : .unmute)
        }
        if let readEntry = readEntry(for: chat, canMarkUnread: canMarkUnread) { entries.append(readEntry) }
        entries.append(.archive)
        entries.append(.delete)
        return entries
    }

    /// 标为已读 / 未读（会话列表与已归档页共用，011 T052 已归档页补齐）。
    public static func readEntry(for chat: ChatSummary, canMarkUnread: Bool) -> V4ChatMenuEntry? {
        guard chat.roomType != .favorite else { return nil }
        if chat.unreadCount > 0 || (chat.markedUnread && canMarkUnread) { return .markRead }
        if canMarkUnread, !chat.markedUnread { return .markUnread }
        return nil
    }

    public var titleKey: String {
        switch self {
        case .pin: "chat_pin"
        case .unpin: "chat_unpin"
        case .mute: "v4_chat_mute"
        case .unmute: "v4_chat_unmute"
        case .markRead: "v4_chat_mark_read"
        case .markUnread: "v4_chat_mark_unread"
        case .archive: "chat_archive"
        case .delete: "chat_delete"
        }
    }

    public var title: String { RedCodeL10n.string(titleKey) }

    public var iconName: String {
        switch self {
        case .pin: "pin"
        case .unpin: "pin_off"
        case .mute: "mute"
        case .unmute: "bell"
        case .markRead: "checks"
        case .markUnread: "mark_unread_mobile"
        case .archive: "archive"
        case .delete: "trash"
        }
    }
}

/// “新建聊天”选人页的联系人目录（原型 `ncList`）：按显示名（备注优先）首字母分组，支持搜索。
public enum V4NewChatDirectory {
    public struct Section: Equatable, Identifiable, Sendable {
        public let letter: String
        public let contacts: [ContactSummary]
        public var id: String { letter }
    }

    /// 去掉重音并转小写（“José” 与 “jose” 可互相匹配）。
    public static func fold(_ text: String) -> String {
        text.folding(options: [.diacriticInsensitive, .caseInsensitive, .widthInsensitive], locale: nil)
    }

    /// 关键词匹配备注、昵称或账号；空关键词匹配全部。
    public static func matches(_ contact: ContactSummary, query: String) -> Bool {
        let keyword = fold(query.trimmingCharacters(in: .whitespacesAndNewlines))
        guard !keyword.isEmpty else { return true }
        return [contact.remark, contact.nickname, contact.username]
            .compactMap { $0 }
            .contains { fold($0).contains(keyword) }
    }

    /// 分组字母：A–Z，其余（数字、符号、非拉丁文字）归到 “#” 并排在最后。
    public static func letter(for name: String) -> String {
        guard let first = fold(name.trimmingCharacters(in: .whitespacesAndNewlines)).uppercased().first,
              first.isASCII, first.isLetter else { return "#" }
        return String(first)
    }

    public static func sections(contacts: [ContactSummary], query: String = "") -> [Section] {
        let filtered = contacts.filter { matches($0, query: query) }
        let grouped = Dictionary(grouping: filtered) { letter(for: $0.displayName) }
        return grouped.keys
            .sorted { lhs, rhs in
                if lhs == "#" { return false }
                if rhs == "#" { return true }
                return lhs < rhs
            }
            .map { key in
                Section(
                    letter: key,
                    contacts: (grouped[key] ?? []).sorted {
                        let l = fold($0.displayName)
                        let r = fold($1.displayName)
                        return l == r ? $0.userID < $1.userID : l < r
                    }
                )
            }
    }
}

/// 会话列表时间（原型：当天 HH:mm，昨天，近一周星期几，更早为日期）。
public enum V4ChatListTime {
    public static func label(
        _ date: Date?,
        now: Date = Date(),
        calendar: Calendar = .current,
        locale: Locale,
        yesterdayLabel: String
    ) -> String {
        guard let date, date.timeIntervalSince1970 > 0 else { return "" }
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        formatter.locale = locale
        if calendar.isDate(date, inSameDayAs: now) {
            formatter.dateFormat = "HH:mm"
            return formatter.string(from: date)
        }
        let startOfToday = calendar.startOfDay(for: now)
        let startOfDate = calendar.startOfDay(for: date)
        let days = calendar.dateComponents([.day], from: startOfDate, to: startOfToday).day ?? 0
        if days == 1 { return yesterdayLabel }
        if days > 1, days < 7 {
            formatter.setLocalizedDateFormatFromTemplate("EEE")
            return formatter.string(from: date)
        }
        let sameYear = calendar.component(.year, from: date) == calendar.component(.year, from: now)
        formatter.setLocalizedDateFormatFromTemplate(sameYear ? "dMM" : "dMMyy")
        return formatter.string(from: date)
    }
}

// MARK: - 本机归档记录

/// 本机记下的已归档会话。
///
/// 服务端只有归档（`DELETE /chats/{id}`）与恢复（`POST /chats/{id}/restore`）两个动作，没有“已归档列表”接口，
/// 所以“已归档”页只能列出在本机归档的会话；换设备或重装后为空，会话收到新消息回到列表时自动移除记录。
/// 只保存定位与显示名称所需的字段，不保存消息预览。
public struct V4ArchivedChat: Codable, Equatable, Identifiable, Sendable {
    public var id: String { roomID }

    public let roomID: String
    public let displayName: String
    public let roomType: String
    public let avatarURL: String?
    public let avatarObjectKey: String?
    public let friendUserID: String?
    public let archivedAt: Date
    /// 归档时的通知 / 未读状态（macOS 已归档会话右键菜单：静音、标已读 / 未读）。
    /// 旧版本写入的记录没有这些字段（解码为 nil，按“全部通知、无未读”处理）。
    public let notificationSettings: Int?
    public let isMuted: Bool?
    public let unreadCount: Int?
    public let markedUnread: Bool?
    public let lastMessageID: String?

    public init(chat: ChatSummary, archivedAt: Date = Date()) {
        roomID = chat.roomID
        displayName = chat.displayName
        roomType = chat.roomType.rawValue
        avatarURL = chat.avatarURL
        avatarObjectKey = chat.avatarObjectKey
        friendUserID = chat.friendUserID
        self.archivedAt = archivedAt
        notificationSettings = chat.notificationSettings
        isMuted = chat.isMuted
        unreadCount = chat.unreadCount
        markedUnread = chat.markedUnread
        lastMessageID = chat.lastMessageID
    }

    /// 还原成会话摘要（没有预览；打开会话后由聊天页加载消息）。
    public var summary: ChatSummary {
        ChatSummary(
            roomID: roomID,
            displayName: displayName,
            roomType: ChatType(rawValue: roomType),
            avatarURL: avatarURL,
            avatarObjectKey: avatarObjectKey,
            unreadCount: unreadCount ?? 0,
            notificationSettings: notificationSettings ?? 0,
            isMuted: isMuted ?? false,
            lastMessageID: lastMessageID,
            friendUserID: friendUserID,
            markedUnread: markedUnread ?? false
        )
    }
}

/// 归档记录的本机存储：按账号分开存在 `UserDefaults`（JSON），最多保留最近 200 条。
@MainActor
public final class V4ArchivedChatsStore {
    public static let keyPrefix = "redcode.v4.archived_chats."
    public static let limit = 200

    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
    }

    public func load(userID: String) -> [V4ArchivedChat] {
        guard !userID.isEmpty, let data = defaults.data(forKey: Self.keyPrefix + userID) else { return [] }
        return (try? JSONDecoder().decode([V4ArchivedChat].self, from: data)) ?? []
    }

    public func save(_ chats: [V4ArchivedChat], userID: String) {
        guard !userID.isEmpty else { return }
        let key = Self.keyPrefix + userID
        if chats.isEmpty {
            defaults.removeObject(forKey: key)
            return
        }
        if let data = try? JSONEncoder().encode(Array(chats.prefix(Self.limit))) {
            defaults.set(data, forKey: key)
        }
    }
}
