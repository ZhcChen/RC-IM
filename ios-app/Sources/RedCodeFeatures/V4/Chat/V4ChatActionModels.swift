import Foundation
import RedCodeNetworking

// v4 聊天页交互的纯逻辑（011 T027 第二部分 2a）：消息长按菜单、已读头像堆叠、多选、置顶条轮换、
// 会话内搜索、已读详情分组。视图只负责画，规则都在这里，便于宿主单测。

// MARK: - 消息长按菜单

/// 菜单条目。顺序与 v3 统一（`ui-v4/README.md`“正文片段与投票、消息菜单”）：
/// 回复、复制、转发、收藏、翻译/隐藏译文、已读（群聊 N 人已读 / 私聊已读时间）、置顶/取消置顶、编辑、多选、撤回、删除；
/// 发送失败的消息首位“重试”（与 v3 一致）。
enum V4MessageMenuItem: String, Equatable, CaseIterable, Sendable {
    case retry
    case reply
    case copy
    case forward
    case favorite
    case unfavorite
    case translate
    case hideTranslation
    case showTranslation
    case reads
    case readTime
    case pin
    case unpin
    case edit
    case select
    case recall
    case delete

    var icon: String {
        switch self {
        case .retry: "refresh"
        case .reply: "reply"
        case .copy: "copy"
        case .forward: "forward"
        case .favorite, .unfavorite: "bookmark"
        case .translate, .hideTranslation, .showTranslation: "translate"
        case .reads, .readTime: "eye"
        case .pin: "pin"
        case .unpin: "pin_off"
        case .edit: "edit"
        case .select: "select"
        case .recall: "recall"
        case .delete: "trash"
        }
    }

    var isDanger: Bool { self == .recall || self == .delete }

    var titleKey: String {
        switch self {
        case .retry: "chat_retry"
        case .reply: "v4_chat_menu_reply"
        case .copy: "chat_copy"
        case .forward: "chat_forward"
        case .favorite: "chat_favorite"
        case .unfavorite: "chat_unfavorite"
        case .translate: "chat_translation_action"
        case .hideTranslation: "v4_chat_menu_hide_translation"
        case .showTranslation: "v4_chat_menu_show_translation"
        case .reads: "chat_read_details"
        case .readTime: "v4_chat_read_time"
        case .pin: "chat_pin"
        case .unpin: "chat_unpin"
        case .edit: "chat_edit"
        case .select: "v4_chat_menu_select"
        case .recall: "v4_chat_menu_recall"
        case .delete: "v4_chat_menu_delete_for_me"
        }
    }
}

/// 译文在菜单里的状态：没有可见译文 → “翻译”；译文展开 → “隐藏译文”；译文被收起 → “显示译文”。
enum V4TranslationMenuState: Equatable, Sendable {
    case none
    case shown
    case hidden

    static func resolve(_ translation: MessageTranslation?) -> V4TranslationMenuState {
        guard let translation, translation.phase == .success else { return .none }
        return translation.collapsed ? .hidden : .shown
    }
}

/// 菜单可用条件。权限类判断（复制文本、能否编辑/转发/收藏/翻译、置顶权限、撤回他人权限）沿用现有
/// `MessageActionsController` / `MessageTranslationController` / `GroupPolicy`，由调用方算好传入。
struct V4MessageMenuContext: Equatable {
    var message: ChatMessage
    var currentUserID: String
    var roomType: ChatType
    var isFavorited = false
    var canCopy = false
    var canForward = false
    var canFavorite = false
    var canTranslate = false
    var translationState: V4TranslationMenuState = .none
    /// 群聊里按群主/管理员/成员置顶开关判定；私聊、收藏夹恒为 true。
    var canPin = true
    var canEdit = false
    /// 群主/管理员撤回他人消息（角色矩阵见 `GroupPolicy.canRecallOthersMessage`）。
    var canRecallOthers = false

    var isOwn: Bool { message.senderID == currentUserID }
    var isLocal: Bool { message.id.hasPrefix("local-") }
    /// 服务端已确认、未撤回、不在发送中/失败。
    var isDelivered: Bool {
        !isLocal && !message.isDeleted && message.status != .failed && message.status != .sending
    }
}

enum V4MessageMenuBuilder {
    static func items(_ context: V4MessageMenuContext) -> [V4MessageMenuItem] {
        let message = context.message
        // 未知类型：没有复制 / 编辑 / 翻译（FR-050 占位只用于显示）。
        let known = !message.hasUnsupportedContent
        var items: [V4MessageMenuItem] = []
        // 019 FR-012：按权益保留的原文只允许复制、翻译（以及仅自己删除）。
        if message.isRetainedReveal || message.isDeleted {
            if message.isRetainedReveal {
                if known, context.canCopy { items.append(.copy) }
                if known, context.canTranslate {
                    switch context.translationState {
                    case .none: items.append(.translate)
                    case .shown: items.append(.hideTranslation)
                    case .hidden: items.append(.showTranslation)
                    }
                }
            }
            if !context.isLocal { items.append(.delete) }
            return items
        }
        if message.status == .failed { items.append(.retry) }
        items.append(.reply)
        if known, context.canCopy { items.append(.copy) }
        if context.canForward { items.append(.forward) }
        if context.canFavorite { items.append(context.isFavorited ? .unfavorite : .favorite) }
        if known, context.canTranslate {
            switch context.translationState {
            case .none: items.append(.translate)
            case .shown: items.append(.hideTranslation)
            case .hidden: items.append(.showTranslation)
            }
        }
        if context.isOwn, context.isDelivered {
            switch context.roomType {
            case .group: items.append(.reads)
            case .privateChat: items.append(.readTime)
            case .favorite, .unknown: break
            }
        }
        if context.canPin, !context.isLocal, !message.isDeleted {
            items.append(message.isPinned ? .unpin : .pin)
        }
        if known, context.canEdit { items.append(.edit) }
        if !message.isDeleted { items.append(.select) }
        // 019 FR-005：撤回（双方不可见）——自己已发出的消息，或群主/管理员撤回群内他人消息（二次确认）。
        // 服务端撤回没有时间限制，客户端不另加时限。
        if context.isOwn, context.isDelivered, context.roomType != .favorite {
            items.append(.recall)
        } else if context.canRecallOthers, context.roomType == .group, !context.isOwn, !context.isLocal {
            items.append(.recall)
        }
        // 删除：仅自己（所有设备）不可见，任何已发出的消息都可删；未发出的本地失败消息丢弃。
        if !context.isLocal || message.status == .failed {
            items.append(.delete)
        }
        return items
    }
}

// MARK: - 已读头像堆叠

/// 群聊本人消息菜单里的“N 人已读”：最多叠 5 个已读成员头像；无人已读时文案“暂无人已读”、不叠头像。
struct V4ReadStackModel: Equatable {
    static let maxAvatars = 5

    let total: Int
    let avatars: [MessageReadInfo]

    init(readers: [MessageReadInfo], total: Int? = nil, max: Int = V4ReadStackModel.maxAvatars) {
        self.total = total ?? readers.count
        // 最近读的在前（readAt 缺失的排在最后，保持服务端顺序）。
        let sorted = readers.enumerated().sorted { lhs, rhs in
            switch (lhs.element.readAt, rhs.element.readAt) {
            case let (l?, r?) where l != r: return l > r
            case (.some, .none): return true
            case (.none, .some): return false
            default: return lhs.offset < rhs.offset
            }
        }.map(\.element)
        self.avatars = Array(sorted.prefix(max))
    }

    var label: String {
        total > 0 ? RedCodeL10n.format("v4_chat_read_by_count", total) : RedCodeL10n.string("v4_chat_read_none")
    }
}

// MARK: - 已读详情

/// 已读详情的一行成员。名字：好友备注 > 昵称 > 账号；有备注时第二个名字显示原名；
/// 账号行在“群成员资料仅群主/管理员可见”开启时为空（服务端把受限成员 username 置空），不回落。
struct V4ReadsRow: Equatable, Identifiable {
    let userID: String
    let name: String
    let originalName: String?
    let subtitle: String?
    let time: String?
    let avatarURL: String?
    let avatarObjectKey: String?

    var id: String { userID }
}

enum V4ReadsModel {
    static func name(userID: String, nickname: String?, username: String, remark: String?) -> (name: String, original: String?) {
        let primary = GroupPolicy.readerNames(userID: userID, nickname: nickname, username: username, remark: remark).primary
        let trimmedRemark = remark?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        guard !trimmedRemark.isEmpty else { return (primary, nil) }
        let original = GroupPolicy.memberSafeName(nickname: nickname, username: username, userID: userID)
        return (primary, original == primary ? nil : original)
    }

    /// 已读：按阅读时间先后（先读的在前，同原型）；时间缺失的排后。
    static func readRows(
        readers: [MessageReadInfo],
        members: [RoomMember],
        remarks: [String: String],
        now: Date = Date(),
        calendar: Calendar = .current
    ) -> [V4ReadsRow] {
        let sorted = readers.enumerated().sorted { lhs, rhs in
            switch (lhs.element.readAt, rhs.element.readAt) {
            case let (l?, r?) where l != r: return l < r
            case (.some, .none): return true
            case (.none, .some): return false
            default: return lhs.offset < rhs.offset
            }
        }.map(\.element)
        return sorted.map { reader in
            let member = members.first { $0.userID == reader.userID }
            let names = name(userID: reader.userID, nickname: reader.nickname, username: reader.username, remark: remarks[reader.userID])
            return V4ReadsRow(
                userID: reader.userID,
                name: names.name,
                originalName: names.original,
                subtitle: GroupPolicy.accountLine(username: reader.username),
                // 近似时间（只由水位覆盖）不显示具体时间（015 FR-013）。
                time: reader.displayReadAt.map { V4ReadTime.label($0, now: now, calendar: calendar) },
                avatarURL: reader.avatarURL ?? member?.avatarURL,
                avatarObjectKey: member?.avatarObjectKey
            )
        }
    }

    static func unreadRows(members: [RoomMember], remarks: [String: String]) -> [V4ReadsRow] {
        members.map { member in
            let names = name(userID: member.userID, nickname: member.nickname, username: member.username, remark: remarks[member.userID])
            return V4ReadsRow(
                userID: member.userID,
                name: names.name,
                originalName: names.original,
                subtitle: GroupPolicy.accountLine(username: member.username),
                time: nil,
                avatarURL: member.avatarURL,
                avatarObjectKey: member.avatarObjectKey
            )
        }
    }

    /// 私聊本人消息的已读状态：对方在已读列表里 → 已读（带时间）；消息状态为已读但列表缺时间 → 已读；否则已送达/发送中。
    enum PrivateStatus: Equatable {
        case read(Date?)
        case delivered
        case sending
    }

    static func privateStatus(message: ChatMessage, readers: [MessageReadInfo], peerID: String?) -> PrivateStatus {
        if let reader = readers.first(where: { peerID == nil || $0.userID == peerID }) {
            return .read(reader.displayReadAt)
        }
        if message.status == .read { return .read(nil) }
        if message.status == .sending || message.id.hasPrefix("local-") { return .sending }
        return .delivered
    }
}

extension V4ReadsModel {
    /// 名单受限时的说明文案（015 FR-013）：已知原因给具体说明，未知原因只给通用说明。
    static func restrictedText(_ list: MessageReadList) -> String {
        switch list.restrictedReason {
        case MessageReadList.reasonGroupTooLarge:
            return RedCodeL10n.format("v4_reads_restricted_group_too_large", list.memberLimit ?? 100)
        case MessageReadList.reasonMessageTooOld:
            let days = max(1, (list.expireSeconds ?? 7 * 24 * 3600) / 86_400)
            return RedCodeL10n.format("v4_reads_restricted_message_too_old", days)
        case MessageReadList.reasonNotSender:
            return RedCodeL10n.string("v4_reads_restricted_not_sender")
        default:
            return RedCodeL10n.string("v4_reads_restricted_text")
        }
    }
}

/// 已读时间：今天 HH:mm；昨天“昨天 HH:mm”；更早 MM-dd HH:mm（与桌面端 `formatReadTime` 一致）。
enum V4ReadTime {
    static func label(_ date: Date, now: Date = Date(), calendar: Calendar = .current) -> String {
        let clock = ChatPresentation.messageTime(date, calendar: calendar)
        if calendar.isDate(date, inSameDayAs: now) { return clock }
        if let yesterday = calendar.date(byAdding: .day, value: -1, to: now), calendar.isDate(date, inSameDayAs: yesterday) {
            return "\(RedCodeL10n.string("chat_yesterday")) \(clock)"
        }
        return ChatPresentation.listTime(date, now: now, calendar: calendar, yesterdayLabel: RedCodeL10n.string("chat_yesterday"))
    }
}

// MARK: - 多选

/// 多选状态：消息 ID 集合 + 底栏三项（转发、复制、删除）的可用性。系统提示与已撤回消息不可选。
struct V4MessageSelection: Equatable {
    private(set) var ids: Set<String>

    init(_ ids: Set<String> = []) { self.ids = ids }

    var count: Int { ids.count }
    func contains(_ id: String) -> Bool { ids.contains(id) }

    static func isSelectable(_ message: ChatMessage) -> Bool {
        !message.isDeleted && message.messageType != .system
    }

    mutating func toggle(_ message: ChatMessage) {
        guard Self.isSelectable(message) else { return }
        if ids.contains(message.id) { ids.remove(message.id) } else { ids.insert(message.id) }
    }

    /// 消息被撤回/删除后移出选择。
    mutating func prune(keeping messages: [ChatMessage]) {
        let alive = Set(messages.filter(Self.isSelectable).map(\.id))
        ids = ids.intersection(alive)
    }

    /// 按时间线顺序取出已选消息。
    func selected(in messages: [ChatMessage]) -> [ChatMessage] {
        messages.filter { ids.contains($0.id) }
    }

    struct Actions: Equatable {
        var forward: Bool
        var copy: Bool
        var delete: Bool
        /// 019：多选撤回（全部是自己已发出的消息；群主/管理员在群里还可撤回他人消息）。
        var recall: Bool = false
    }

    /// 转发：全部可转发；复制：至少一条有文字；删除（仅自己）：全部已发出或是本地失败消息；
    /// 撤回：全部可撤回（见 `canRecall`）。
    static func actions(
        for selected: [ChatMessage],
        currentUserID: String,
        canForward: (ChatMessage) -> Bool,
        copyText: (ChatMessage) -> String?,
        canRecallOthers: Bool = false
    ) -> Actions {
        guard !selected.isEmpty else { return Actions(forward: false, copy: false, delete: false) }
        return Actions(
            forward: selected.allSatisfy(canForward),
            copy: selected.contains { !$0.hasUnsupportedContent && copyText($0) != nil },
            delete: selected.allSatisfy { canDelete($0, currentUserID: currentUserID) },
            recall: selected.allSatisfy { canRecall($0, currentUserID: currentUserID, canRecallOthers: canRecallOthers) }
        )
    }

    /// 仅自己删除：任何已发出的消息；本地未发出的只有失败的可删除（丢弃）。
    static func canDelete(_ message: ChatMessage, currentUserID: String) -> Bool {
        !message.id.hasPrefix("local-") || message.status == .failed
    }

    /// 撤回：自己已送达的消息；`canRecallOthers`（群主/管理员）时他人消息也可。
    static func canRecall(_ message: ChatMessage, currentUserID: String, canRecallOthers: Bool) -> Bool {
        guard !message.isDeleted, !message.isRetainedReveal, !message.id.hasPrefix("local-"),
              message.status != .failed, message.status != .sending, message.messageType != .system else { return false }
        return message.senderID == currentUserID || canRecallOthers
    }

    /// 复制多条：按时间顺序、每条一段（空行分隔），跳过没有文字的消息。
    static func copyText(for selected: [ChatMessage], text: (ChatMessage) -> String?) -> String? {
        let pieces = selected.filter { !$0.hasUnsupportedContent }.compactMap(text).filter { !$0.isEmpty }
        return pieces.isEmpty ? nil : pieces.joined(separator: "\n\n")
    }
}

// MARK: - 置顶条

/// 置顶条轮换（原型 `pinBar`）：`pinned` 为控制器顺序（最近置顶在前）；先显示最新一条，
/// 点一下跳到当前这条并切到更早的一条，到最早后回到最新。多条时标题“置顶消息 i/n”（i 按时间先后编号），
/// 左侧最多 4 段指示条。
struct V4PinnedCarousel: Equatable {
    static let maxSegments = 4

    /// 0 = 最新一条。
    private(set) var position = 0

    func clamped(count: Int) -> Int {
        guard count > 0 else { return 0 }
        return min(max(position, 0), count - 1)
    }

    func current<T>(in pinned: [T]) -> T? {
        pinned.isEmpty ? nil : pinned[clamped(count: pinned.count)]
    }

    /// 点置顶条：返回要跳转的那条，并切到下一条（更早，循环）。
    mutating func advance<T>(in pinned: [T]) -> T? {
        guard !pinned.isEmpty else { position = 0; return nil }
        let index = clamped(count: pinned.count)
        position = (index + 1) % pinned.count
        return pinned[index]
    }

    mutating func reset() { position = 0 }

    /// 按时间先后的序号（1 起）。
    func ordinal(count: Int) -> Int { count - clamped(count: count) }

    func title(count: Int) -> String {
        count > 1
            ? RedCodeL10n.format("v4_chat_pinned_position", ordinal(count: count), count)
            : RedCodeL10n.string("chat_pinned_label")
    }

    func segmentCount(count: Int) -> Int { min(max(count, 1), Self.maxSegments) }

    /// 高亮第几段（0 起，自上而下）：同原型 `min(时间序下标, 3)`。
    func activeSegment(count: Int) -> Int { min(ordinal(count: count) - 1, Self.maxSegments - 1) }
}

// MARK: - 会话内搜索

/// 会话内搜索：结果按时间倒序（最新为第 1 条）；“上一条”去更早、“下一条”去更新。
struct V4ChatSearchState: Equatable {
    var query = ""
    private(set) var resultIDs: [String] = []
    private(set) var index = 0
    var isSearching = false
    private(set) var searchedQuery: String?

    var trimmedQuery: String { query.trimmingCharacters(in: .whitespacesAndNewlines) }
    var currentID: String? { resultIDs.indices.contains(index) ? resultIDs[index] : nil }
    var canGoOlder: Bool { index + 1 < resultIDs.count }
    var canGoNewer: Bool { index > 0 && !resultIDs.isEmpty }

    /// 新结果：去重，回到最新一条。
    mutating func apply(results: [String], for query: String) {
        var seen = Set<String>()
        resultIDs = results.filter { seen.insert($0).inserted }
        index = 0
        searchedQuery = query
        isSearching = false
    }

    mutating func clearResults() {
        resultIDs = []
        index = 0
        searchedQuery = nil
        isSearching = false
    }

    @discardableResult
    mutating func goOlder() -> String? {
        guard canGoOlder else { return nil }
        index += 1
        return currentID
    }

    @discardableResult
    mutating func goNewer() -> String? {
        guard canGoNewer else { return nil }
        index -= 1
        return currentID
    }

    enum Status: Equatable {
        case prompt
        case searching
        case none
        case position(Int, Int)
    }

    var status: Status {
        if trimmedQuery.isEmpty { return .prompt }
        if isSearching && resultIDs.isEmpty { return .searching }
        if searchedQuery == nil { return .searching }
        if resultIDs.isEmpty { return .none }
        return .position(index + 1, resultIDs.count)
    }

    var statusText: String {
        switch status {
        case .prompt: RedCodeL10n.string("v4_chat_search_prompt")
        case .searching: RedCodeL10n.string("v4_chat_search_searching")
        case .none: RedCodeL10n.string("v4_chat_search_none")
        case let .position(current, total): RedCodeL10n.format("v4_chat_search_position", current, total)
        }
    }
}

/// 正文里的搜索命中（忽略大小写与重音，同原型 `fold`）。
enum V4SearchHighlighter {
    static func ranges(of query: String, in text: String) -> [Range<String.Index>] {
        let needle = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !needle.isEmpty, !text.isEmpty else { return [] }
        var result: [Range<String.Index>] = []
        var searchStart = text.startIndex
        while searchStart < text.endIndex,
              let found = text.range(of: needle, options: [.caseInsensitive, .diacriticInsensitive], range: searchStart..<text.endIndex) {
            result.append(found)
            searchStart = found.upperBound
        }
        return result
    }
}
