import Combine
import Foundation
import RedCodeCore
import RedCodeNetworking

// 全局搜索（macOS 018 T100，原型 `ui-v4/desktop/chat.js` `searchHtml`；iOS 011 T047，原型 `ui-v4/mobile/pages/chatlist.js`
// `gsBody`）：分段“聊天 → 联系人与群成员（→ @用户名）→ 消息”；输入即本地筛选聊天与联系人，停顿 300ms 后搜消息并按
// 用户名查用户（`GET /users/search`，新关键词取消上一次请求）。macOS 键盘上下在全部结果间移动，回车打开选中项。
// 2026-12-01 由 desktop-macos 移入共享包，两端共用。

/// “联系人与群成员”段的一行。
public struct ChatSearchPerson: Equatable, Identifiable, Sendable {
    public enum Source: Equatable, Sendable {
        /// 好友（点击打开私聊）。
        case contact
        /// 群成员（点击打开资料）；`groupName` 为所在群显示名。
        case groupMember(groupName: String)
        /// 服务端按用户名 / 手机号查到的用户（点击打开资料）。
        case directory
    }

    public let userID: String
    public let title: String
    /// `@用户名`（好友与用户名命中显示；群成员不显示账号，避免暴露同群成员的手机号账号）。
    public let handle: String?
    public let source: Source
    public let avatarURL: String?
    public let avatarObjectKey: String?

    public var id: String { userID }
    public var isFriend: Bool { source == .contact }

    public init(
        userID: String, title: String, handle: String?, source: Source,
        avatarURL: String? = nil, avatarObjectKey: String? = nil
    ) {
        self.userID = userID
        self.title = title
        self.handle = handle
        self.source = source
        self.avatarURL = avatarURL
        self.avatarObjectKey = avatarObjectKey
    }

    /// 头像用的会话摘要（按用户头像加载）。
    public var avatarChat: ChatSummary {
        ChatSummary(
            roomID: "user-\(userID)", displayName: title, roomType: .privateChat,
            avatarURL: avatarURL, avatarObjectKey: avatarObjectKey, friendUserID: userID
        )
    }
}

/// 全局搜索结果中可用键盘选择的一项。
public enum ChatSearchHit: Hashable, Sendable {
    case chat(roomID: String)
    case person(userID: String)
    case message(id: String)
}

public enum ChatSearchSections {
    /// 群成员最多列出的人数（成员来自本机已加载的群成员缓存）。
    public static let memberLimit = 20

    /// “聊天”段（移动端，原型 `searchData` 的 `chats`）：会话标题（含好友备注）或原名命中，忽略大小写与重音；
    /// 不按最后一条消息摘要匹配（消息在“消息”段）。
    public static func chats(query: String, chats: [ChatSummary], remarks: [String: String]) -> [ChatSummary] {
        let keyword = fold(query.trimmingCharacters(in: .whitespacesAndNewlines))
        guard !keyword.isEmpty else { return [] }
        return chats.filter { chat in
            [V4ChatRowModel.title(for: chat, remarks: remarks), chat.displayName].contains { fold($0).contains(keyword) }
        }
    }

    /// “@用户名”段（移动端）：`GET /users/search` 的结果，排除自己与已注销账号；好友按好友展示（点击打开私聊）。
    public static func directoryPeople(
        _ directory: [AuthUser],
        contacts: [ContactSummary],
        currentUserID: String,
        remarks: [String: String]
    ) -> [ChatSearchPerson] {
        let friendIDs = Set(contacts.map(\.userID))
        var seen: Set<String> = [currentUserID]
        return directory.compactMap { user in
            guard !user.isAccountDeleted, seen.insert(user.id).inserted else { return nil }
            let isFriend = friendIDs.contains(user.id)
            return ChatSearchPerson(
                userID: user.id,
                title: nonEmpty(isFriend ? remarks[user.id] : nil) ?? nonEmpty(user.nickname) ?? user.username,
                handle: nonEmpty(user.username),
                source: isFriend ? .contact : .directory,
                avatarURL: user.avatarURL,
                avatarObjectKey: user.avatarObjectKey
            )
        }
    }

    /// 用户名搜索的关键词：去掉前导 @ 与首尾空白（`@ana` 与 `ana` 等价）。
    public static func directoryKeyword(_ query: String) -> String {
        var value = query.trimmingCharacters(in: .whitespacesAndNewlines)
        while value.hasPrefix("@") { value.removeFirst() }
        return value.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    /// “联系人与群成员”段：好友（备注 / 昵称 / 用户名命中）→ 群成员（昵称命中，按会话列表顺序）→ 用户名搜索结果。
    /// 按用户去重，排除自己、已注销账号与“聊天”段已列出的私聊对象（`excludedUserIDs`）；
    /// 用户名搜索结果里的好友按好友展示（点击打开私聊）。
    public static func people(
        query: String,
        contacts: [ContactSummary],
        groups: [ChatSummary],
        groupMembers: [String: [RoomMember]],
        directory: [AuthUser],
        excludedUserIDs: Set<String>,
        currentUserID: String,
        remarks: [String: String]
    ) -> [ChatSearchPerson] {
        let keyword = directoryKeyword(query)
        guard !keyword.isEmpty else { return [] }
        var seen = excludedUserIDs.union([currentUserID])
        var people: [ChatSearchPerson] = []
        let friendIDs = Set(contacts.map(\.userID))

        for contact in V4ContactSearch.filter(contacts, query: keyword) where !contact.accountDeleted && !seen.contains(contact.userID) {
            seen.insert(contact.userID)
            people.append(ChatSearchPerson(
                userID: contact.userID,
                title: nonEmpty(contact.remark) ?? nonEmpty(contact.nickname) ?? contact.username,
                handle: nonEmpty(contact.username),
                source: .contact,
                avatarURL: contact.avatarURL,
                avatarObjectKey: contact.avatarObjectKey
            ))
        }

        var members = 0
        outer: for group in groups where group.roomType == .group {
            for member in groupMembers[group.roomID] ?? [] where !seen.contains(member.userID) && !friendIDs.contains(member.userID) {
                let name = nonEmpty(remarks[member.userID]) ?? nonEmpty(member.nickname) ?? ""
                guard !name.isEmpty, fold(name).contains(fold(keyword)) else { continue }
                seen.insert(member.userID)
                people.append(ChatSearchPerson(
                    userID: member.userID, title: name, handle: nil,
                    source: .groupMember(groupName: V4ChatRowModel.title(for: group, remarks: remarks)),
                    avatarURL: member.avatarURL, avatarObjectKey: member.avatarObjectKey
                ))
                members += 1
                if members >= memberLimit { break outer }
            }
        }

        for user in directory where !user.isAccountDeleted && !seen.contains(user.id) {
            seen.insert(user.id)
            let isFriend = friendIDs.contains(user.id)
            people.append(ChatSearchPerson(
                userID: user.id,
                title: nonEmpty(isFriend ? remarks[user.id] : nil) ?? nonEmpty(user.nickname) ?? user.username,
                handle: nonEmpty(user.username),
                source: isFriend ? .contact : .directory,
                avatarURL: user.avatarURL,
                avatarObjectKey: user.avatarObjectKey
            ))
        }
        return people
    }

    /// 键盘选择顺序：聊天 → 联系人与群成员 → 消息（与界面分段顺序一致）。
    public static func hits(chats: [ChatSummary], people: [ChatSearchPerson], messages: [MessageSearchDisplayResult]) -> [ChatSearchHit] {
        chats.map { .chat(roomID: $0.roomID) } + people.map { .person(userID: $0.userID) } + messages.map { .message(id: $0.id) }
    }

    /// 上下键移动：没有选中时下键选第一项、上键选最后一项；到头停住；选中项已不在结果里时从头开始。
    public static func move(_ current: ChatSearchHit?, in hits: [ChatSearchHit], by delta: Int) -> ChatSearchHit? {
        guard !hits.isEmpty else { return nil }
        guard let current, let index = hits.firstIndex(of: current) else {
            return delta >= 0 ? hits.first : hits.last
        }
        return hits[min(max(index + delta, 0), hits.count - 1)]
    }

    private static func nonEmpty(_ text: String?) -> String? {
        guard let value = text?.trimmingCharacters(in: .whitespacesAndNewlines), !value.isEmpty else { return nil }
        return value
    }

    private static func fold(_ text: String) -> String {
        text.folding(options: [.caseInsensitive, .diacriticInsensitive, .widthInsensitive], locale: nil)
    }
}

/// 全局搜索的防抖与请求管理：关键词停顿 `debounceNanoseconds` 后执行一次消息搜索与用户名搜索；
/// 新关键词（或清空）取消上一次未完成的请求，旧结果晚到也不覆盖。回车（`submit`）跳过防抖立即搜索。
@MainActor
public final class GlobalSearchModel: ObservableObject {
    public static let debounceNanoseconds: UInt64 = 300_000_000

    /// 已发起搜索的关键词（防抖结束后）；与输入框当前关键词不同时消息段显示“搜索中”。
    @Published public private(set) var activeQuery = ""
    /// 用户名搜索结果（对应 `activeQuery`）。
    @Published public private(set) var directoryUsers: [AuthUser] = []
    @Published public private(set) var isSearchingUsers = false
    /// 键盘选中的结果。
    @Published public var highlighted: ChatSearchHit?

    /// 消息搜索（共享 `MessageSearchController`，结果变化时转发给本模型的观察者）。
    public let messages: MessageSearchController

    private let debounce: UInt64
    private let prepare: @MainActor () -> Void
    private let searchMessages: @MainActor (String) async -> Void
    private let searchUsers: @MainActor (String) async throws -> [AuthUser]
    private var pending: Task<Void, Never>?
    private var prepared = false
    private var scheduledQuery = ""
    private var forwarding: AnyCancellable?

    /// - Parameters:
    ///   - prepare: 每个搜索会话第一次搜索前调用（重建本地消息索引）。
    ///   - searchMessages: 搜索消息；缺省为 `messages.search(query:)`（不带令牌，只搜本机）。
    ///   - searchUsers: 按用户名搜索用户（`GET /users/search`）。
    public init(
        messages: MessageSearchController,
        debounce: UInt64 = GlobalSearchModel.debounceNanoseconds,
        prepare: @escaping @MainActor () -> Void = {},
        searchMessages: (@MainActor (String) async -> Void)? = nil,
        searchUsers: @escaping @MainActor (String) async throws -> [AuthUser]
    ) {
        self.messages = messages
        self.debounce = debounce
        self.prepare = prepare
        self.searchMessages = searchMessages ?? { [weak messages] query in await messages?.search(query: query) }
        self.searchUsers = searchUsers
        forwarding = messages.objectWillChange.sink { [weak self] _ in self?.objectWillChange.send() }
    }

    /// 输入变化：空关键词立即清空；否则防抖后搜索（同一关键词已在搜或已搜过时不重复）。
    public func update(query: String) {
        let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else {
            clear()
            return
        }
        guard trimmed != scheduledQuery else { return }
        highlighted = nil
        schedule(trimmed, delay: debounce)
    }

    /// 回车：立即搜索当前关键词（已搜过同一关键词时不重复）。
    public func submit(query: String) {
        let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return }
        if trimmed == activeQuery, pending == nil { return }
        schedule(trimmed, delay: 0)
    }

    /// 重试：同一关键词再搜一次。
    public func retry() {
        guard !activeQuery.isEmpty else { return }
        schedule(activeQuery, delay: 0)
    }

    public func clear() {
        pending?.cancel()
        pending = nil
        scheduledQuery = ""
        activeQuery = ""
        directoryUsers = []
        isSearchingUsers = false
        highlighted = nil
        prepared = false
        messages.reset()
    }

    /// 等待进行中的搜索结束（测试用）。
    public func waitForPending() async {
        await pending?.value
    }

    private func schedule(_ query: String, delay: UInt64) {
        pending?.cancel()
        scheduledQuery = query
        pending = Task { [weak self] in
            if delay > 0 {
                do { try await Task.sleep(nanoseconds: delay) } catch { return }
            }
            guard let self, !Task.isCancelled else { return }
            await self.run(query)
        }
    }

    private func run(_ query: String) async {
        if !prepared {
            // 本地消息索引每次搜索会话只重建一次（不随每次停顿重建）。
            prepare()
            prepared = true
        }
        activeQuery = query
        directoryUsers = []
        let keyword = ChatSearchSections.directoryKeyword(query)
        isSearchingUsers = !keyword.isEmpty
        // 用户名搜索与消息搜索并行；本次搜索被取消时一并取消用户名请求。
        let usersTask: Task<[AuthUser]?, Never> = Task { [weak self] in
            guard let self, !keyword.isEmpty else { return [] }
            return try? await self.searchUsers(keyword)
        }
        let found = await withTaskCancellationHandler {
            await searchMessages(query)
            return await usersTask.value
        } onCancel: {
            usersTask.cancel()
        }
        guard !Task.isCancelled, activeQuery == query, scheduledQuery == query else { return }
        directoryUsers = found ?? []
        isSearchingUsers = false
        pending = nil
    }
}
