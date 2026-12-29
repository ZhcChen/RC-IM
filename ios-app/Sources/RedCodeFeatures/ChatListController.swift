import Foundation
import Combine
import RedCodeNetworking
import RedCodeStorage

@MainActor
public final class ChatListController: ObservableObject {
    @Published public private(set) var chats: [ChatSummary] = []
    @Published public private(set) var isLoading = false
    @Published public private(set) var errorMessage: String?
    /// 群会话的成员（群头像九宫格用），按 roomID 缓存在内存。
    @Published public private(set) var groupMembers: [String: [RoomMember]] = [:]
    /// 刚被归档的会话：列表顶部显示“已归档，撤销”条，直到撤销、关闭或超时（对照 Android `archivedChat`）。
    @Published public private(set) var archivedChat: ChatSummary?

    /// 服务端自定义会话分组（011 FR-021），按 `position` 排序，不含已删除项；v3 服务端恒为空。
    @Published public private(set) var folders: [ChatFolder] = []
    /// 服务端是否有 v4 会话接口（分组、标为未读、全部已读）。未知或不支持时界面只显示内置分组、隐藏「标为未读」。
    @Published public private(set) var v4Support: V4ChatServerSupport = .unknown
    /// 每个用户最多可建的分组数（`GET /chat-folders` 的 `max_folders`，契约为 20）。
    @Published public private(set) var maxFolders = V4ChatFolderRules.defaultMaxFolders
    /// 本机归档的会话（服务端没有“已归档列表”接口，见 `V4ArchivedChatsStore`）。
    @Published public private(set) var archivedChats: [V4ArchivedChat] = []
    /// 019 FR-003：服务端已归档会话（`GET /chats/archived`）；nil 表示尚未读取或服务端不支持（回退本机记录）。
    @Published public private(set) var serverArchivedChats: [ChatSummary]?
    /// 019：删除聊天、已归档列表、静音时长等新接口（未注入时沿用旧行为）。
    public var messagingGapsAPI: (any MessagingGapsAPIService)?
    /// 019 T044 离线对账：本地消息缓存（按 `/chats` 的 `history_cleared_at` / `chat_deleted_at` 截断）；未注入时不截断。
    public var messageCacheStore: (any MessageCacheStore)?
    /// 截断某会话本地历史后的回调（打开中的会话页同步截断内存）。
    public var onHistoryCutoff: (@MainActor (_ roomID: String, _ cutoff: Date) -> Void)?
    /// 已按哪个可见起点截断过（同一起点不重复读写缓存）。
    private var appliedHistoryCutoffs: [String: Date] = [:]

    /// 总未读（Tab 角标）：不计静音会话（015 FR-025，口径同桌面图标角标 `AppIconBadge`）；会话行未读数照常显示。
    public var unreadTotal: Int {
        AppIconBadge.count(for: chats)
    }

    private let api: any ChatAPIService
    private let cacheStore: any ChatSummaryCacheStore
    private let v4API: (any ChatV4APIService)?
    private let archivedStore: V4ArchivedChatsStore?
    /// 分组增量同步游标（上次响应的 `server_time`）；nil 表示下次全量拉取。
    private var foldersCursor: String?
    private var archiveOwnerID: String?
    /// 每个会话自上次列表快照以来收到过的实时消息 ID（内存，按到达顺序，最多 `seenMessageIDLimit` 条）：
    /// 服务端故障恢复后的补发可能与重连补拉重叠，同一条消息会再到一次，见过的不再计未读。
    private var seenMessageIDs: [String: [String]] = [:]
    /// 每个会话“未读已核算”的位置：不晚于它的消息已计入服务端（或缓存）的未读数，或已被读过。
    /// 列表快照（缓存 / 服务端）与本人已读时推进；较早的补发消息不晚于它时不再计未读。
    private var unreadBaselines: [String: ChatMessageOrderKey] = [:]
    /// 每个会话已应用的本人已读水位（服务端 `message_read` 的 `read_until_at`，或本机视口上报成功的消息）。
    /// 本人已读事件可能乱序到达：更旧水位的 `unread_count` 不再覆盖计数（独立复核 #4）。
    private var ownReadWatermarks: [String: ChatMessageOrderKey] = [:]
    /// 024：每个会话自上次快照以来实时收到的“未读 @ 我”消息（按先后排序）。服务端快照只给数量与最早一条的 ID，
    /// 已读水位推进时靠它判断哪几条已被读到；快照整体替换时清空（以快照为准）。
    private var trackedMentions: [String: [TrackedMention]] = [:]
    private static let seenMessageIDLimit = 200

    struct TrackedMention: Equatable {
        let id: String
        let key: ChatMessageOrderKey
    }

    public init(
        api: any ChatAPIService,
        cacheStore: any ChatSummaryCacheStore,
        v4API: (any ChatV4APIService)? = nil,
        archivedStore: V4ArchivedChatsStore? = nil
    ) {
        self.api = api
        self.cacheStore = cacheStore
        self.v4API = v4API
        self.archivedStore = archivedStore
    }

    public func loadCachedChats() throws {
        let cached = try cacheStore.loadChats().map(ChatSummary.init(cacheDraft:))
        guard !cached.isEmpty else { return }
        // 按行降级展示缓存：不再因为某一条旧私聊缺 friendUserID 就整表弃用并白屏转圈，远端刷新后自动补齐。
        chats = cached.sortedForChatList()
        resetIncomingTracking()
    }

    /// 供后台预热顶部未缓存会话的首屏消息（只读拉取，不改变会话列表状态或已读位置）。
    public func loadMessagesForPrewarm(roomID: String, token: String, limit: Int = 30) async throws -> [ChatMessage] {
        try await api.loadMessages(roomID: roomID, token: token, limit: limit, beforeID: nil, sinceID: nil)
    }

    public func refreshChats(token: String) async throws {
        try await runThrowingLoadingOperation {
            // 只在内存里还没有列表时才用本机缓存垫底，避免返回列表时短暂退回旧摘要。
            var staleCache: [ChatSummary] = []
            if chats.isEmpty {
                let cached = try cacheStore.loadChats().map(ChatSummary.init(cacheDraft:))
                if !cached.isEmpty {
                    chats = cached.sortedForChatList()
                    resetIncomingTracking()
                    staleCache = cached
                }
            }

            let remote: [ChatSummary]
            do {
                remote = try await api.fetchChats(token: token)
            } catch {
                // 拉不到服务端列表（离线）时，旧缓存也比空列表好。
                if chats.isEmpty, !staleCache.isEmpty {
                    chats = staleCache.sortedForChatList()
                    resetIncomingTracking()
                }
                throw error
            }
            chats = remote.sortedForChatList()
            resetIncomingTracking()
            try cacheStore.saveChats(chats.map(\.cacheDraft))
            applyHistoryCutoffs(remote)
            // 已归档的会话重新出现在列表里（收到新消息或在别的设备恢复）：从本机归档记录移除。
            reconcileArchived(visibleRoomIDs: Set(chats.map(\.roomID)))
        }
    }

    /// 为还没有成员缓存的群会话拉取成员；单个失败不影响其它群，失败的群保持首字母占位。
    public func loadGroupMembers(using rooms: any RoomAPIService, token: String) async {
        let pending = chats
            .filter { $0.roomType == .group && groupMembers[$0.roomID] == nil }
            .map(\.roomID)
        for batch in stride(from: 0, to: pending.count, by: 4) {
            let ids = Array(pending[batch..<min(batch + 4, pending.count)])
            await withTaskGroup(of: (String, [RoomMember]?).self) { group in
                for id in ids {
                    group.addTask { (id, try? await rooms.listMembers(roomID: id, token: token)) }
                }
                for await (id, members) in group {
                    if let members { groupMembers[id] = members }
                }
            }
        }
    }

    public func upsertChatSummary(_ chat: ChatSummary) throws {
        chats = ([chat] + chats.filter { $0.roomID != chat.roomID }).sortedForChatList()
        unreadBaselines[chat.roomID] = chat.latestOrderKey
        seenMessageIDs[chat.roomID] = nil
        try cacheStore.upsert(chat.cacheDraft)
    }

    public func updateLocalChat(
        roomID: String,
        displayName: String? = nil,
        isPinned: Bool? = nil,
        isMuted: Bool? = nil
    ) throws {
        guard let existing = chats.first(where: { $0.roomID == roomID }) else {
            return
        }
        let updated = existing.replacingDisplayAndFlags(
            displayName: displayName,
            isPinned: isPinned,
            isMuted: isMuted
        )
        chats = ([updated] + chats.filter { $0.roomID != roomID }).sortedForChatList()
        try cacheStore.upsert(updated.cacheDraft)
    }

    public func deleteChat(roomID: String, token: String) async throws {
        let previous = chats
        chats = chats.filter { $0.roomID != roomID }
        try cacheStore.remove(roomID: roomID)

        do {
            try await api.deleteChat(roomID: roomID, token: token)
        } catch {
            chats = previous
            try cacheStore.saveChats(previous.map(\.cacheDraft))
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    // MARK: 置顶 / 免打扰 / 归档（对照 Android ChatListViewModel）

    /// 乐观更新置顶并同步服务端；失败回滚并抛出。置顶后立即按“置顶优先 + 最近消息”重排。
    public func setPinned(
        roomID: String,
        pinned: Bool,
        using rooms: any RoomAPIService,
        token: String
    ) async throws {
        guard let previous = chats.first(where: { $0.roomID == roomID }) else { return }
        guard previous.isPinned != pinned else { return }
        try applyLocalFlags(roomID: roomID) { $0.replacingDisplayAndFlags(displayName: nil, isPinned: pinned, isMuted: nil) }
        do {
            try await rooms.setRoomPinned(roomID: roomID, pinned: pinned, token: token)
            errorMessage = nil
        } catch {
            try? applyLocalFlags(roomID: roomID) { _ in previous }
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    /// 乐观更新通知模式（全部 / 仅提及 / 静音）并同步服务端；失败回滚并抛出。
    public func setNotificationMode(
        roomID: String,
        mode: ChatNotificationMode,
        using rooms: any RoomAPIService,
        token: String
    ) async throws {
        guard let previous = listedSummary(roomID: roomID) else { return }
        guard previous.notificationMode != mode else { return }
        try applyListedFlags(roomID: roomID) { $0.replacingNotificationMode(mode) }
        do {
            try await rooms.updateNotificationSettings(roomID: roomID, notificationSettings: mode.wireValue, token: token)
            errorMessage = nil
        } catch {
            try? applyListedFlags(roomID: roomID) { _ in previous }
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    /// 归档（服务端 `DELETE /chats/{id}`）：乐观移除并记录 `archivedChat` 供撤销；失败回滚。
    /// 同时记入本机归档列表（“已归档”页的数据来源）。
    public func archiveChat(roomID: String, token: String) async throws {
        guard let chat = chats.first(where: { $0.roomID == roomID }) else { return }
        try await deleteChat(roomID: roomID, token: token)
        archivedChat = chat
        rememberArchived(chat)
        rememberServerArchived(chat)
    }

    /// 撤销最近一次归档（服务端 `POST /chats/{id}/restore`），成功后把会话放回列表。
    public func restoreArchivedChat(using conversation: any ChatConversationAPIService, token: String) async throws {
        guard let chat = archivedChat else { return }
        do {
            try await conversation.restoreChat(roomID: chat.roomID, token: token)
            archivedChat = nil
            try upsertChatSummary(chat)
            forgetArchived(roomID: chat.roomID)
            errorMessage = nil
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    public func dismissArchivedChat() {
        archivedChat = nil
    }

    /// 编辑事件命中会话最后一条消息时，同步列表预览。
    public func applyMessageEdited(roomID: String, messageID: String, content: String) throws {
        guard let existing = chats.first(where: { $0.roomID == roomID }),
              existing.lastMessageID == messageID else { return }
        let trimmed = content.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return }
        try applyLocalFlags(roomID: roomID, resort: false) { $0.replacingPreview(trimmed) }
    }

    /// 撤回 / 管理员撤回 / 为对方删除命中会话末条（019 FR-010，018 T092）：末条预览立即换成占位并去掉旧末条
    /// （原文与发送者不再出现在列表、搜索与系统通知规则里），随后由调用方重读 `/chats`。
    ///
    /// 服务端会话末条口径（`message_visibility::shown_as_normal_sql`）把撤回、管理员撤回、为对方删除一律排除，
    /// 回退到上一条正常消息，开通 `msg.view_recalled` 也不例外；所以这里不按权益保留原文，保留的原文只在会话页显示。
    /// 不是末条时不改预览。返回是否命中末条。
    @discardableResult
    public func applyLastMessageDeleted(roomID: String, messageID: String, recalledByAdmin: Bool) throws -> Bool {
        guard !messageID.isEmpty,
              let chat = chats.first(where: { $0.roomID == roomID }),
              chat.lastMessageID == messageID else { return false }
        let placeholder = RedCodeL10n.string(recalledByAdmin ? "chat_message_recalled_by_admin" : "chat_deleted_placeholder")
        try applyLocalFlags(roomID: roomID, resort: false) {
            $0.updating(lastMessage: .some(nil), lastMessagePreview: placeholder)
        }
        return true
    }

    /// 离线对账（019 T044）：按服务端给出的本人可见起点截断本地消息缓存，并通知打开中的会话页。
    public func applyHistoryCutoffs(_ summaries: [ChatSummary]) {
        for chat in summaries {
            guard let cutoff = ChatHistoryReconciler.cutoff(historyClearedAt: chat.historyClearedAt, chatDeletedAt: chat.chatDeletedAt),
                  appliedHistoryCutoffs[chat.roomID] != cutoff else { continue }
            appliedHistoryCutoffs[chat.roomID] = cutoff
            if let messageCacheStore, let drafts = try? messageCacheStore.loadMessages(roomID: chat.roomID), !drafts.isEmpty {
                let messages = drafts.map(ChatMessage.init(cacheDraft:))
                let kept = ChatHistoryReconciler.truncated(messages, historyClearedAt: chat.historyClearedAt, chatDeletedAt: chat.chatDeletedAt)
                if kept.count != messages.count {
                    try? messageCacheStore.saveMessages(roomID: chat.roomID, messages: kept.map(\.cacheDraft))
                }
            }
            onHistoryCutoff?(chat.roomID, cutoff)
        }
    }

    /// 权益收窄擦除了保留原文（019 T044 S1）：末条预览正好是被擦除的消息时换成已删除占位（随后以服务端列表为准）。
    public func applyRetainedContentPurged(_ purged: [String: Set<String>]) throws {
        for (roomID, ids) in purged {
            guard let chat = chats.first(where: { $0.roomID == roomID }),
                  let last = chat.lastMessageID, ids.contains(last) else { continue }
            try applyLocalFlags(roomID: roomID, resort: false) {
                $0.updating(lastMessage: .some(nil), lastMessagePreview: RedCodeL10n.string("chat_deleted_placeholder"))
            }
        }
    }

    /// 私聊对方已注销（019 FR-015：发送返回 40306，或收到 `friend_profile_updated` 占位用户名）：会话标为已注销。
    public func markPeerAccountDeleted(roomID: String) {
        guard let chat = chats.first(where: { $0.roomID == roomID }), chat.roomType == .privateChat, !chat.peerDeleted else { return }
        try? applyLocalFlags(roomID: roomID, resort: false) { summary in
            var copy = summary
            copy.peerDeleted = true
            return copy
        }
    }

    /// 同上，按对方用户 ID。
    public func markPeerAccountDeleted(userID: String) {
        guard !userID.isEmpty else { return }
        for chat in chats where chat.roomType == .privateChat && chat.friendUserID == userID {
            markPeerAccountDeleted(roomID: chat.roomID)
        }
    }

    /// 聊天记录被清空：保留会话，清空预览与未读。
    public func applyHistoryCleared(roomID: String) throws {
        guard chats.contains(where: { $0.roomID == roomID }) else { return }
        advanceUnreadBaseline(roomID: roomID)
        try applyLocalFlags(roomID: roomID, resort: false) { $0.replacingClearedHistory() }
    }

    /// 会话列表或“已归档”里的会话：已归档会话的右键菜单（通知、已读 / 未读）与普通会话走同一组操作。
    /// “已归档”优先服务端列表（019 `GET /chats/archived`），旧服务端用本机归档记录（记录归档时的通知 / 未读状态）。
    private func listedSummary(roomID: String) -> ChatSummary? {
        chats.first { $0.roomID == roomID } ?? archivedSummaries.first { $0.roomID == roomID }
    }

    /// 更新会话列表里的会话；不在列表里时更新“已归档”里的同一会话（不写会话缓存，已归档会话不在缓存里）。
    private func applyListedFlags(
        roomID: String,
        resort: Bool = true,
        _ transform: (ChatSummary) -> ChatSummary
    ) throws {
        if chats.contains(where: { $0.roomID == roomID }) {
            try applyLocalFlags(roomID: roomID, resort: resort, transform)
            return
        }
        if var archived = serverArchivedChats {
            guard let index = archived.firstIndex(where: { $0.roomID == roomID }) else { return }
            archived[index] = transform(archived[index])
            serverArchivedChats = archived
            return
        }
        guard let index = archivedChats.firstIndex(where: { $0.roomID == roomID }) else { return }
        var records = archivedChats
        records[index] = V4ArchivedChat(chat: transform(records[index].summary), archivedAt: records[index].archivedAt)
        archivedChats = records
        persistArchived()
    }

    private func applyLocalFlags(
        roomID: String,
        resort: Bool = true,
        _ transform: (ChatSummary) -> ChatSummary
    ) throws {
        guard let index = chats.firstIndex(where: { $0.roomID == roomID }) else { return }
        let updated = transform(chats[index])
        var next = chats
        next[index] = updated
        chats = resort ? next.sortedForChatList() : next
        try cacheStore.upsert(updated.cacheDraft)
    }

    /// 实时消息更新会话列表。
    ///
    /// 服务端故障恢复后会按序补发房间消息，补发可能晚于重连补拉到达，也可能重复（同一 ID 再来一帧）。
    /// 口径与 Android 一致（桌面同样按 ID 去重、较早消息不覆盖预览，但较早消息一律不计未读）：
    /// - 同一 ID 只计一次未读：与当前预览同 ID 时只刷新预览内容（撤回等同 ID 更新）；
    /// - 只有比当前预览晚的消息（时间相同按 ID）才改写预览与排序；
    /// - 只有未见过、且晚于“未读已核算”位置的消息才计未读；较早到达的消息不改写预览
    ///   （不晚于该位置的已包含在服务端未读数里，或已被读过）。
    public func applyIncomingMessage(_ message: ChatMessage, currentUserID: String?) throws {
        guard !message.roomID.isEmpty, !message.id.isEmpty else {
            return
        }

        let isSelf = message.senderID == currentUserID
        // 系统消息（加好友后的「已成为好友」）不计未读，与服务端口径一致。
        let countsUnread = !isSelf && message.messageType != .system
        let key = ChatMessageOrderKey(at: message.timestamp, id: message.id)
        let alreadySeen = hasSeen(messageID: message.id, roomID: message.roomID)
        rememberSeen(messageID: message.id, roomID: message.roomID)

        let nextChats: [ChatSummary]
        if let existing = chats.first(where: { $0.roomID == message.roomID }) {
            var updated: ChatSummary
            if existing.lastMessageID == message.id {
                // 当前预览的重复帧：内容可能有更新（撤回等），未读不变。
                updated = existing.replacingLatestMessage(message, unreadCount: existing.unreadCount)
            } else {
                // 自上次快照以来处理过，或不晚于核算位置：未读里已经算过它。
                let accounted = alreadySeen || (unreadBaselines[message.roomID].map { key <= $0 } ?? false)
                let addsUnread = countsUnread && !accounted
                let unread = addsUnread ? existing.unreadCount + 1 : existing.unreadCount
                // 024：群聊里 @ 我（或 @所有人）的他人消息，随未读一起计入 @ 数。
                let addsMention = addsUnread && existing.roomType == .group && message.mentions(userID: currentUserID)
                if existing.latestOrderKey.map({ key > $0 }) ?? true {
                    updated = existing.replacingLatestMessage(message, unreadCount: unread)
                } else if addsUnread {
                    // 乱序到达、确实未计过的较早消息：只计未读，不覆盖预览、不改排序。
                    updated = existing.updating(unreadCount: unread)
                } else {
                    // 重复或已核算的较早消息：什么都不改。
                    return
                }
                if addsMention { updated = registerMention(message, key: key, in: updated) }
            }
            nextChats = [updated] + chats.filter { $0.roomID != message.roomID }
        } else {
            let created = ChatSummary(
                roomID: message.roomID,
                displayName: message.senderName.isEmpty ? RedCodeL10n.string("chat_new_conversation") : message.senderName,
                roomType: .privateChat,
                unreadCount: countsUnread ? 1 : 0,
                lastMessageID: message.id,
                lastMessagePreview: message.previewText,
                lastMessageAt: message.timestamp
            )
            nextChats = chats + [created]
        }

        chats = nextChats.sortedForChatList()
        try cacheStore.saveChats(chats.map(\.cacheDraft))
    }

    /// 列表整体换成新快照（缓存或服务端）：未读以快照为准，核算位置推进到各会话最新一条。
    private func resetIncomingTracking() {
        var baselines: [String: ChatMessageOrderKey] = [:]
        for chat in chats {
            if let key = chat.latestOrderKey { baselines[chat.roomID] = key }
        }
        unreadBaselines = baselines
        // 快照之前见过的消息要么已在快照未读里（不晚于核算位置），要么快照过时没包含它，需要重新计。
        seenMessageIDs = [:]
        trackedMentions = [:]
    }

    /// 024：登记一条新的未读 @ 我的消息：@ 数 +1；“最早一条未读 @”取时间最早的那条。
    private func registerMention(_ message: ChatMessage, key: ChatMessageOrderKey, in chat: ChatSummary) -> ChatSummary {
        var list = trackedMentions[chat.roomID] ?? []
        guard !list.contains(where: { $0.id == message.id }) else { return chat }
        list.append(TrackedMention(id: message.id, key: key))
        list.sort { $0.key < $1.key }
        trackedMentions[chat.roomID] = list
        let first: String
        if chat.unreadMentionCount > 0, let current = chat.firstUnreadMentionMessageID {
            // 当前最早一条是实时收到的（知道先后）时才可能被更早的乱序消息取代；快照给的那条视为更早。
            if let currentKey = list.first(where: { $0.id == current })?.key, key < currentKey {
                first = message.id
            } else {
                first = current
            }
        } else {
            first = message.id
        }
        return chat.updating(
            unreadMentionCount: chat.unreadMentionCount + 1,
            firstUnreadMentionMessageID: .some(first)
        )
    }

    /// 024：本人读到 `through`（含）后，@ 数与“最早一条未读 @”的新值。
    /// 实时收到的 @ 按先后位置精确扣除；快照里的（只知道数量与最早一条的 ID）靠 `unreadRemaining` 封顶，
    /// 其余以随后的服务端列表为准。`exact` 是会话页按已加载消息算出的精确剩余（只降不升）。
    private func mentionStateAfterRead(
        of chat: ChatSummary,
        through: ChatMessageOrderKey?,
        unreadRemaining: Int?,
        exact: (count: Int, firstID: String?)? = nil
    ) -> (count: Int, firstID: String?) {
        let remainingUnread = unreadRemaining.map { max($0, 0) } ?? chat.unreadCount
        if remainingUnread <= 0 {
            trackedMentions[chat.roomID] = nil
            return (0, nil)
        }
        var list = trackedMentions[chat.roomID] ?? []
        let firstWasTracked = chat.firstUnreadMentionMessageID.map { id in list.contains { $0.id == id } } ?? false
        var removed = 0
        if let through {
            let before = list.count
            list.removeAll { $0.key <= through }
            removed = before - list.count
            trackedMentions[chat.roomID] = list
        }
        var count = max(chat.unreadMentionCount - removed, list.count)
        if let unreadRemaining { count = min(count, max(unreadRemaining, 0)) }
        var firstID = chat.firstUnreadMentionMessageID
        if let exact {
            if exact.count < count {
                count = exact.count
                firstID = exact.firstID
            } else if exact.count == count {
                // `exact` 来自会话页最新时间线：数量一致时若旧 `firstID` 已读过 / 不在剩余追踪里，用 `exact.firstID` 更新。
                if firstWasTracked {
                    firstID = list.first?.id ?? exact.firstID
                } else if let exactFirst = exact.firstID {
                    firstID = exactFirst
                }
            } else if firstWasTracked {
                firstID = list.first?.id
            }
        } else if firstWasTracked || count == list.count {
            firstID = list.first?.id
        }
        if count <= 0 { return (0, nil) }
        return (count, firstID)
    }

    /// 单调推进会话的已读位置（`lastReadMessageID` / `lastReadAt`），绝不倒退。
    /// 当 `at` 严格晚于当前 `lastReadAt` 而 `messageID` 缺失或与旧 `lastReadMessageID` 相同时清空旧 ID，
    /// 避免 `unreadAnchorID` 优先命中旧 ID 而跳回几天前的消息。
    private static func advancingReadPosition(
        of chat: ChatSummary,
        messageID: String?,
        at: Date?,
        allowsReplacingIDOnEqualTime: Bool
    ) -> (id: String?, at: Date?) {
        let trimmed = messageID?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        let cleanID: String? = trimmed.isEmpty ? nil : trimmed
        guard let at else { return (chat.lastReadMessageID, chat.lastReadAt) }
        guard let currentAt = chat.lastReadAt else {
            let nextID: String?
            if let cleanID, !allowsReplacingIDOnEqualTime, cleanID == chat.lastReadMessageID {
                nextID = nil
            } else {
                nextID = cleanID
            }
            return (nextID, at)
        }
        if at > currentAt {
            if let cleanID, !allowsReplacingIDOnEqualTime, cleanID == chat.lastReadMessageID {
                return (nil, at)
            }
            return (cleanID, at)
        }
        if at == currentAt {
            if allowsReplacingIDOnEqualTime {
                if let cleanID, chat.lastReadMessageID.map({ cleanID > $0 }) ?? true {
                    return (cleanID, currentAt)
                }
                return (chat.lastReadMessageID, currentAt)
            }
            if chat.lastReadMessageID == nil {
                return (cleanID, currentAt)
            }
            return (chat.lastReadMessageID, currentAt)
        }
        return (chat.lastReadMessageID, currentAt)
    }

    /// 本人读过（或清空）该会话：此前的消息都不再计未读。
    private func advanceUnreadBaseline(roomID: String) {
        // 整个会话读过（或清空）：登记的未读 @ 也都读过了。
        trackedMentions[roomID] = nil
        guard let key = chats.first(where: { $0.roomID == roomID })?.latestOrderKey else { return }
        if let current = unreadBaselines[roomID], current >= key { return }
        unreadBaselines[roomID] = key
    }

    private func hasSeen(messageID: String, roomID: String) -> Bool {
        seenMessageIDs[roomID]?.contains(messageID) ?? false
    }

    private func rememberSeen(messageID: String, roomID: String) {
        var ids = seenMessageIDs[roomID] ?? []
        guard !ids.contains(messageID) else { return }
        ids.append(messageID)
        if ids.count > Self.seenMessageIDLimit {
            ids.removeFirst(ids.count - Self.seenMessageIDLimit)
        }
        seenMessageIDs[roomID] = ids
    }

    public func applyMessageRead(roomID: String, readerID: String, currentUserID: String?) throws {
        guard readerID == currentUserID else {
            return
        }
        // 自己读了该会话：未读清零；服务端同时清除「标为未读」（任何已读上报都会清除）。
        advanceUnreadBaseline(roomID: roomID)
        chats = chats.map { chat in
            guard chat.roomID == roomID else { return chat }
            let read = Self.advancingReadPosition(
                of: chat, messageID: chat.lastMessageID, at: chat.lastMessageAt, allowsReplacingIDOnEqualTime: true
            )
            return chat.updating(
                unreadCount: 0,
                lastReadMessageID: .some(read.id),
                lastReadAt: .some(read.at),
                markedUnread: false
            )
        }
        try cacheStore.saveChats(chats.map(\.cacheDraft))
    }

    /// 本人已读推进到 `readUntil`（015 FR-024）：服务端 `message_read` 带 `unread_count` 时直接覆盖本地未读，
    /// 并清除「标为未读」（服务端任何已读上报都会清除）。返回列表末条是否晚于水位：晚于时计数之后又到的新消息
    /// 可能已在本地 +1 后被覆盖而少计（二次复核 R8），调用方应再拉一次会话列表，以服务端为准。
    ///
    /// 乱序（独立复核 #4）：先报 m5 再报 m8，m5 的事件晚到时带的是更大的旧计数，不能覆盖 m8 之后的计数；
    /// 水位早于已应用的本人水位时忽略（返回 false）。没有水位（旧服务端）时无法定序，照常覆盖。
    @discardableResult
    public func applyOwnReadCount(
        roomID: String,
        unreadCount: Int,
        readUntil: Date?,
        messageID: String? = nil
    ) throws -> Bool {
        guard let chat = chats.first(where: { $0.roomID == roomID }) else { return false }
        let watermark = readUntil.map { ChatMessageOrderKey(at: $0, id: ChatViewportReadWatermark.maxID) }
        if let watermark {
            if let applied = ownReadWatermarks[roomID], watermark < applied { return false }
            if let lastReadAt = chat.lastReadAt, let readUntil, readUntil < lastReadAt { return false }
            ownReadWatermarks[roomID] = watermark
        }
        if let watermark {
            advanceUnreadBaseline(roomID: roomID, to: watermark)
        } else {
            advanceUnreadBaseline(roomID: roomID)
        }
        let remainingUnread = max(unreadCount, 0)
        let mention = mentionStateAfterRead(of: chat, through: watermark, unreadRemaining: remainingUnread)
        let read: (id: String?, at: Date?)
        if readUntil != nil {
            read = Self.advancingReadPosition(
                of: chat, messageID: messageID, at: readUntil, allowsReplacingIDOnEqualTime: false
            )
        } else if remainingUnread == 0 {
            read = Self.advancingReadPosition(
                of: chat, messageID: chat.lastMessageID, at: chat.lastMessageAt, allowsReplacingIDOnEqualTime: true
            )
        } else {
            read = (chat.lastReadMessageID, chat.lastReadAt)
        }
        chats = chats.map {
            $0.roomID == roomID
                ? $0.updating(
                    unreadCount: remainingUnread,
                    lastReadMessageID: .some(read.id),
                    lastReadAt: .some(read.at),
                    markedUnread: false,
                    unreadMentionCount: mention.count,
                    firstUnreadMentionMessageID: .some(mention.firstID)
                )
                : $0
        }
        try cacheStore.saveChats(chats.map(\.cacheDraft))
        guard let watermark, let latest = chat.latestOrderKey else { return false }
        return latest > watermark
    }

    /// 本机视口已读上报成功（015 FR-021）后的本地估计：未读只降不升（真实值随后由本人 `message_read` 覆盖）。
    /// `remaining` 为 nil 表示本机数不准（查看跳转上下文等），只清「标为未读」、不改未读数。
    /// `remainingMentions`：会话页按已加载消息算出的剩余未读 @（数量与最早一条的 ID）；nil 表示不知道。
    public func applyLocalReadEstimate(
        roomID: String,
        readMessage: ChatMessage,
        remaining: Int?,
        remainingMentions: (count: Int, firstID: String?)? = nil
    ) throws {
        guard let chat = chats.first(where: { $0.roomID == roomID }) else { return }
        let key = ChatMessageOrderKey(at: readMessage.timestamp, id: readMessage.id)
        let appliedAt = ownReadWatermarks[roomID]?.at
        advanceUnreadBaseline(roomID: roomID, to: key)
        // 服务端水位已到这里：之后晚到的、更早水位的本人已读事件不再覆盖计数（独立复核 #4）。
        if ownReadWatermarks[roomID].map({ key > $0 }) ?? true { ownReadWatermarks[roomID] = key }
        let next = remaining.map { min(chat.unreadCount, max($0, 0)) } ?? chat.unreadCount
        let mention = mentionStateAfterRead(
            of: chat, through: key, unreadRemaining: remaining == nil ? nil : next, exact: remainingMentions
        )
        let read: (id: String?, at: Date?)
        if appliedAt.map({ readMessage.timestamp >= $0 }) ?? true {
            read = Self.advancingReadPosition(
                of: chat, messageID: readMessage.id, at: readMessage.timestamp, allowsReplacingIDOnEqualTime: true
            )
        } else {
            read = (chat.lastReadMessageID, chat.lastReadAt)
        }
        guard next != chat.unreadCount || chat.markedUnread
            || mention.count != chat.unreadMentionCount || mention.firstID != chat.firstUnreadMentionMessageID
            || read.id != chat.lastReadMessageID || read.at != chat.lastReadAt else { return }
        chats = chats.map {
            $0.roomID == roomID
                ? $0.updating(
                    unreadCount: next,
                    lastReadMessageID: .some(read.id),
                    lastReadAt: .some(read.at),
                    markedUnread: false,
                    unreadMentionCount: mention.count,
                    firstUnreadMentionMessageID: .some(mention.firstID)
                )
                : $0
        }
        try cacheStore.saveChats(chats.map(\.cacheDraft))
    }

    /// 本人读到 `key`：不晚于它的消息都不再计未读（只前进）。
    private func advanceUnreadBaseline(roomID: String, to key: ChatMessageOrderKey) {
        if let current = unreadBaselines[roomID], current >= key { return }
        unreadBaselines[roomID] = key
    }

    public func removeRoom(_ roomID: String) throws {
        chats = chats.filter { $0.roomID != roomID }
        seenMessageIDs[roomID] = nil
        unreadBaselines[roomID] = nil
        ownReadWatermarks[roomID] = nil
        trackedMentions[roomID] = nil
        try cacheStore.remove(roomID: roomID)
    }

    // MARK: 会话分组（011 FR-021，只读取与筛选；分组管理属设置模块）

    /// 拉取会话分组：首次全量，之后按上次的 `server_time` 增量。
    /// v3 服务端没有该接口（404）时记为不支持，界面只显示内置分组；网络等其它错误不改变已知状态。
    public func refreshFolders(token: String) async {
        guard let v4API else {
            v4Support = .unsupported
            return
        }
        do {
            let page = try await v4API.fetchChatFolders(since: foldersCursor, token: token)
            folders = foldersCursor == nil
                ? V4ChatFolderFilter.sorted(page.folders)
                : V4ChatFolderFilter.merging(folders, changes: page.folders)
            // 响应没带 server_time 时保持全量拉取，避免用旧游标漏掉变化。
            foldersCursor = page.serverTime
            if let max = page.maxFolders, max > 0 { maxFolders = max }
            v4Support = .supported
        } catch let failure as NetworkFailure where failure.isMissingEndpoint {
            folders = []
            foldersCursor = nil
            v4Support = .unsupported
        } catch {
            // 探测失败（断网、超时、服务端错误）：保留上次结果，下次刷新再试。
        }
    }

    /// WebSocket `chat_folders_update`：只带本次变化的分组，按 id 合并。
    public func applyFoldersUpdate(_ changes: [ChatFolder]) {
        guard !changes.isEmpty else { return }
        folders = V4ChatFolderFilter.merging(folders, changes: changes)
        v4Support = .supported
    }

    /// 整体替换分组顺序（设置页排序的乐观更新、失败回滚，以及 `PUT /chat-folders/order` 的返回）。
    /// 只替换未删除的分组；位置以传入顺序为准。
    public func replaceFolders(_ ordered: [ChatFolder]) {
        folders = ordered.filter { !$0.isDeleted }
        v4Support = .supported
    }

    // MARK: 标为未读 / 已读（011 FR-028）

    /// 「标为未读」入口是否可用（只有 v4 服务端有该接口）。
    public var canMarkUnread: Bool { v4Support == .supported && v4API != nil }

    /// 标为未读 / 取消标记：乐观更新，失败回滚并抛出；接口不存在时同时降级为不支持。
    public func setMarkedUnread(roomID: String, marked: Bool, token: String) async throws {
        guard let v4API, let previous = listedSummary(roomID: roomID) else { return }
        guard previous.markedUnread != marked else { return }
        try applyListedFlags(roomID: roomID, resort: false) { $0.updating(markedUnread: marked) }
        do {
            try await v4API.setMarkedUnread(roomID: roomID, marked: marked, token: token)
            errorMessage = nil
        } catch {
            try? applyListedFlags(roomID: roomID, resort: false) { $0.updating(markedUnread: previous.markedUnread) }
            if let failure = error as? NetworkFailure, failure.isMissingEndpoint {
                v4Support = .unsupported
            }
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    /// 把一个会话标为已读：有未读消息时沿用现有已读上报（读到最后一条，服务端会顺带清除标记）；
    /// 只有手动标记时取消标记。失败回滚并抛出。
    public func markChatRead(roomID: String, token: String) async throws {
        guard let previous = listedSummary(roomID: roomID), previous.isUnreadForList else { return }
        advanceUnreadBaseline(roomID: roomID)
        try applyListedFlags(roomID: roomID, resort: false) { chat in
            let read = Self.advancingReadPosition(
                of: chat, messageID: chat.lastMessageID, at: chat.lastMessageAt, allowsReplacingIDOnEqualTime: true
            )
            return chat.updating(
                unreadCount: 0,
                lastReadMessageID: .some(read.id),
                lastReadAt: .some(read.at),
                markedUnread: false
            )
        }
        do {
            if previous.unreadCount > 0, let lastMessageID = previous.lastMessageID {
                try await api.markMessagesAsRead(roomID: roomID, messageID: lastMessageID, token: token)
            } else if previous.markedUnread, let v4API {
                try await v4API.setMarkedUnread(roomID: roomID, marked: false, token: token)
            }
            errorMessage = nil
        } catch {
            try? applyListedFlags(roomID: roomID, resort: false) {
                $0.updating(
                    unreadCount: previous.unreadCount,
                    lastReadMessageID: .some(previous.lastReadMessageID),
                    lastReadAt: .some(previous.lastReadAt),
                    markedUnread: previous.markedUnread,
                    unreadMentionCount: previous.unreadMentionCount,
                    firstUnreadMentionMessageID: .some(previous.firstUnreadMentionMessageID)
                )
            }
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    /// 打开「标为未读」且没有未读消息的会话（独立复核 #1）：视口已读不会有上报（没有比水位新的消息），
    /// 服务端不会顺带清除标记，所以单独取消标记。有未读消息时不处理（视口上报会顺带清除，且不能把未读一并清零）。
    /// 乐观更新，失败回滚并抛出。返回是否发了请求。
    @discardableResult
    public func clearMarkedUnreadOnOpen(roomID: String, token: String) async throws -> Bool {
        guard let v4API, let previous = listedSummary(roomID: roomID),
              previous.markedUnread, previous.unreadCount <= 0 else { return false }
        try applyListedFlags(roomID: roomID, resort: false) { $0.updating(markedUnread: false) }
        do {
            try await v4API.setMarkedUnread(roomID: roomID, marked: false, token: token)
            errorMessage = nil
            return true
        } catch {
            try? applyListedFlags(roomID: roomID, resort: false) { $0.updating(markedUnread: true) }
            if let failure = error as? NetworkFailure, failure.isMissingEndpoint {
                v4Support = .unsupported
            }
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    /// 全部已读：v4 服务端一次请求（`POST /rooms/read-all`，同时清除全部手动标记）；
    /// v3 服务端没有该接口时逐个会话沿用现有已读上报。返回处理的会话数。
    @discardableResult
    public func markAllRead(token: String) async throws -> Int {
        let targets = chats.filter(\.isUnreadForList)
        guard !targets.isEmpty else { return 0 }
        if let v4API, v4Support != .unsupported {
            do {
                _ = try await v4API.markAllRoomsRead(token: token)
                try applyAllRead()
                v4Support = .supported
                errorMessage = nil
                return targets.count
            } catch let failure as NetworkFailure where failure.isMissingEndpoint {
                v4Support = .unsupported
            } catch {
                errorMessage = RedCodeUserText.message(for: error)
                throw error
            }
        }
        var done = 0
        var firstError: Error?
        for chat in targets where chat.unreadCount > 0 {
            guard let lastMessageID = chat.lastMessageID else { continue }
            do {
                try await api.markMessagesAsRead(roomID: chat.roomID, messageID: lastMessageID, token: token)
                advanceUnreadBaseline(roomID: chat.roomID)
                try applyLocalFlags(roomID: chat.roomID, resort: false) { item in
                    let read = Self.advancingReadPosition(
                        of: item, messageID: item.lastMessageID, at: item.lastMessageAt, allowsReplacingIDOnEqualTime: true
                    )
                    return item.updating(
                        unreadCount: 0,
                        lastReadMessageID: .some(read.id),
                        lastReadAt: .some(read.at),
                        markedUnread: false
                    )
                }
                done += 1
            } catch {
                firstError = firstError ?? error
            }
        }
        if let firstError {
            errorMessage = RedCodeUserText.message(for: firstError)
            throw firstError
        }
        errorMessage = nil
        return done
    }

    /// WebSocket `room_marked_unread_update`：其它设备（或服务端因已读上报）改了标记；
    /// `readAll` 表示本人全部会话的未读已清零。
    public func applyMarkedUnreadUpdate(roomIDs: [String], marked: Bool, readAll: Bool) throws {
        if readAll {
            try applyAllRead()
            return
        }
        let ids = Set(roomIDs)
        guard chats.contains(where: { ids.contains($0.roomID) && $0.markedUnread != marked }) else { return }
        chats = chats.map { ids.contains($0.roomID) ? $0.updating(markedUnread: marked) : $0 }
        try cacheStore.saveChats(chats.map(\.cacheDraft))
    }

    private func applyAllRead() throws {
        guard chats.contains(where: \.isUnreadForList) else { return }
        for chat in chats where chat.isUnreadForList { advanceUnreadBaseline(roomID: chat.roomID) }
        chats = chats.map { chat in
            guard chat.isUnreadForList else { return chat }
            let read = Self.advancingReadPosition(
                of: chat, messageID: chat.lastMessageID, at: chat.lastMessageAt, allowsReplacingIDOnEqualTime: true
            )
            return chat.updating(
                unreadCount: 0,
                lastReadMessageID: .some(read.id),
                lastReadAt: .some(read.at),
                markedUnread: false
            )
        }
        try cacheStore.saveChats(chats.map(\.cacheDraft))
    }

    // MARK: 已归档（本机记录，见 `V4ArchivedChat`）

    /// 登录账号确定后调用：读出该账号在本机的归档记录。
    public func loadArchivedChats(ownerID: String?) {
        let owner = ownerID ?? ""
        guard owner != archiveOwnerID else { return }
        archiveOwnerID = owner
        archivedChats = archivedStore?.load(userID: owner) ?? []
        reconcileArchived(visibleRoomIDs: Set(chats.map(\.roomID)))
    }

    /// 从“已归档”页恢复会话（`POST /chats/{id}/restore`），成功后放回列表并移除记录。
    public func restoreArchivedChat(
        roomID: String,
        using conversation: any ChatConversationAPIService,
        token: String
    ) async throws {
        guard let archived = archivedChats.first(where: { $0.roomID == roomID }) else { return }
        do {
            try await conversation.restoreChat(roomID: roomID, token: token)
            forgetArchived(roomID: roomID)
            if archivedChat?.roomID == roomID { archivedChat = nil }
            if !chats.contains(where: { $0.roomID == roomID }) {
                try upsertChatSummary(archived.summary)
            }
            errorMessage = nil
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    /// 从“已归档”页删除：会话在服务端已是归档（隐藏）状态，这里只移除本机记录。
    public func removeArchivedRecord(roomID: String) {
        forgetArchived(roomID: roomID)
        if archivedChat?.roomID == roomID { archivedChat = nil }
    }

    private func rememberArchived(_ chat: ChatSummary) {
        guard archivedStore != nil, chat.roomType != .favorite else { return }
        archivedChats = [V4ArchivedChat(chat: chat)] + archivedChats.filter { $0.roomID != chat.roomID }
        persistArchived()
    }

    private func forgetArchived(roomID: String) {
        guard archivedChats.contains(where: { $0.roomID == roomID }) else { return }
        archivedChats = archivedChats.filter { $0.roomID != roomID }
        persistArchived()
    }

    private func reconcileArchived(visibleRoomIDs: Set<String>) {
        guard archivedChats.contains(where: { visibleRoomIDs.contains($0.roomID) }) else { return }
        archivedChats = archivedChats.filter { !visibleRoomIDs.contains($0.roomID) }
        persistArchived()
    }

    private func persistArchived() {
        guard let archiveOwnerID, !archiveOwnerID.isEmpty else { return }
        archivedStore?.save(archivedChats, userID: archiveOwnerID)
    }

    private func runThrowingLoadingOperation(_ operation: () async throws -> Void) async throws {
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }

        do {
            try await operation()
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }
}

// MARK: - 019 删除聊天 / 已归档 / 静音时长 / 按会话翻译

extension ChatListController {
    /// 删除聊天（`POST /chats/{id}/delete`）：从列表移除并清空本机消息缓存；私聊可同时为对方删除，群聊为退出并删除。
    /// 旧服务端没有新接口时：私聊回退为归档（旧版“删除聊天”语义），群聊带退出时抛出，由调用方改走退群。
    @discardableResult
    public func deleteChatForMe(
        roomID: String,
        options: ChatDeleteOptions,
        messageCacheStore: (any MessageCacheStore)?,
        token: String
    ) async throws -> ChatDeleteResult {
        let previous = chats
        let previousArchived = serverArchivedChats
        chats = chats.filter { $0.roomID != roomID }
        serverArchivedChats = serverArchivedChats?.filter { $0.roomID != roomID }
        try? cacheStore.remove(roomID: roomID)
        guard let messagingGapsAPI else {
            do {
                try await api.deleteChat(roomID: roomID, token: token)
                try? messageCacheStore?.clear(roomID: roomID)
                return ChatDeleteResult(roomID: roomID)
            } catch {
                chats = previous
                try? cacheStore.saveChats(previous.map(\.cacheDraft))
                errorMessage = RedCodeUserText.message(for: error)
                throw error
            }
        }
        do {
            let result = try await messagingGapsAPI.deleteChat(roomID: roomID, options: options, token: token)
            try? messageCacheStore?.clear(roomID: roomID)
            seenMessageIDs[roomID] = nil
            unreadBaselines[roomID] = nil
            forgetArchived(roomID: roomID)
            if archivedChat?.roomID == roomID { archivedChat = nil }
            errorMessage = nil
            return result
        } catch {
            chats = previous
            serverArchivedChats = previousArchived
            try? cacheStore.saveChats(previous.map(\.cacheDraft))
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    /// WebSocket `chat_deleted`（本人其他设备删除了聊天）。
    public func applyChatDeleted(roomID: String, messageCacheStore: (any MessageCacheStore)?) throws {
        serverArchivedChats = serverArchivedChats?.filter { $0.roomID != roomID }
        forgetArchived(roomID: roomID)
        try? messageCacheStore?.clear(roomID: roomID)
        guard chats.contains(where: { $0.roomID == roomID }) else { return }
        try removeRoom(roomID)
    }

    /// 已归档列表：优先读服务端（019），旧服务端回退本机记录（`archivedChats`）。
    public func refreshArchivedChats(token: String) async {
        guard let messagingGapsAPI else { return }
        do {
            let remote = try await messagingGapsAPI.fetchArchivedChats(token: token)
            serverArchivedChats = remote.sortedForChatList()
        } catch let failure as NetworkFailure where failure.isMissingEndpoint && failure.serverCode == nil {
            serverArchivedChats = nil
        } catch {
            // 断网等：保留上次结果。
        }
    }

    /// “已归档”页显示的会话：服务端列表优先，没有时用本机记录。
    public var archivedSummaries: [ChatSummary] {
        serverArchivedChats ?? archivedChats.map(\.summary)
    }

    /// 从“已归档”页恢复（服务端列表来源）。
    public func unarchive(roomID: String, using conversation: any ChatConversationAPIService, token: String) async throws {
        let summary = serverArchivedChats?.first { $0.roomID == roomID } ?? archivedChats.first { $0.roomID == roomID }?.summary
        try await conversation.restoreChat(roomID: roomID, token: token)
        serverArchivedChats = serverArchivedChats?.filter { $0.roomID != roomID }
        forgetArchived(roomID: roomID)
        if archivedChat?.roomID == roomID { archivedChat = nil }
        if let summary, !chats.contains(where: { $0.roomID == roomID }) {
            try upsertChatSummary(summary)
        }
    }

    /// 归档成功后同步服务端已归档列表（乐观加入）。
    func rememberServerArchived(_ chat: ChatSummary) {
        guard serverArchivedChats != nil else { return }
        serverArchivedChats = ([chat] + (serverArchivedChats ?? []).filter { $0.roomID != chat.roomID })
    }

    /// 静音带时长（FR-020）：乐观更新，失败回滚；未注入新接口时沿用旧接口（永久静音）。
    /// 会话在列表或“已归档”里时乐观更新本地；都不在（未拉到列表、已删除聊天等）时仍调用服务端接口，
    /// 只是跳过本地更新（审查发现 2：此前直接 return，群资料界面显示已静音但服务端没变）。
    public func setMute(
        roomID: String,
        duration: ChatMuteDuration?,
        using rooms: any RoomAPIService,
        token: String
    ) async throws {
        let previous = listedSummary(roomID: roomID)
        let muted = duration != nil
        if previous != nil {
            try applyListedFlags(roomID: roomID, resort: false) { chat in
                var next = chat.replacingNotificationMode(muted ? .muted : .all)
                next.mutedUntil = duration?.seconds.map { Date().addingTimeInterval(TimeInterval($0)) }
                return next
            }
        }
        do {
            if let messagingGapsAPI {
                let result = try await messagingGapsAPI.updateNotificationSettings(
                    roomID: roomID,
                    mode: muted ? .muted : .all,
                    muteDuration: duration,
                    token: token
                )
                try applyListedFlags(roomID: roomID, resort: false) { chat in
                    var next = chat
                    next.mutedUntil = result.mutedUntil
                    return next
                }
            } else {
                try await rooms.updateNotificationSettings(
                    roomID: roomID,
                    notificationSettings: (muted ? ChatNotificationMode.muted : .all).wireValue,
                    token: token
                )
            }
            errorMessage = nil
        } catch {
            if let previous {
                try? applyListedFlags(roomID: roomID, resort: false) { _ in previous }
            }
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    /// 定时静音到期：本地切回“全部通知”（服务端读时判断，不推事件）。返回是否有变化。
    @discardableResult
    public func expireMutes(now: Date = Date()) -> Bool {
        let expired = chats.filter { $0.isMuted && $0.isMuteExpired(now: now) }.map(\.roomID)
        for roomID in expired {
            try? applyLocalFlags(roomID: roomID, resort: false) { chat in
                var next = chat.replacingNotificationMode(.all)
                next.mutedUntil = nil
                return next
            }
        }
        return !expired.isEmpty
    }

    /// 按会话翻译偏好（FR-030）写回本地会话。
    public func applyTranslationPreference(_ preference: RoomTranslationPreference) {
        try? applyLocalFlags(roomID: preference.roomID, resort: false) { chat in
            var next = chat
            next.translateMode = preference.mode.rawValue
            next.translatePeerLang = preference.peerLang
            return next
        }
    }
}

/// 会话内消息的先后：先比时间，时间相同按 ID（服务端 ID 为 UUIDv7，字典序与生成顺序一致）。
struct ChatMessageOrderKey: Comparable, Sendable {
    let at: Date
    let id: String

    static func < (lhs: ChatMessageOrderKey, rhs: ChatMessageOrderKey) -> Bool {
        lhs.at != rhs.at ? lhs.at < rhs.at : lhs.id < rhs.id
    }
}

extension ChatSummary {
    /// 当前预览（最后一条消息）的先后位置；没有最后消息时间时为 nil。
    var latestOrderKey: ChatMessageOrderKey? {
        lastMessageAt.map { ChatMessageOrderKey(at: $0, id: lastMessageID ?? "") }
    }
}

private extension ChatSummary {
    init(cacheDraft draft: RedCodeChatSummaryDraft) {
        self.init(
            roomID: draft.roomID,
            displayName: draft.displayName,
            roomType: ChatType(rawValue: draft.roomType),
            avatarURL: draft.avatarURL,
            avatarObjectKey: draft.avatarObjectKey,
            unreadCount: draft.unreadCount,
            notificationSettings: draft.isMuted ? ChatNotificationMode.muted.wireValue : 0,
            isMuted: draft.isMuted,
            isPinned: draft.isPinned,
            lastMessageID: draft.lastMessageID,
            lastMessagePreview: draft.lastMessagePreview ?? "",
            lastMessageAt: draft.lastMessageAt,
            friendUserID: draft.friendUserID
        )
        unreadMentionCount = min(max(draft.unreadMentionCount, 0), max(draft.unreadCount, 0))
        firstUnreadMentionMessageID = unreadMentionCount > 0 ? draft.firstUnreadMentionMessageID : nil
    }

    var cacheDraft: RedCodeChatSummaryDraft {
        RedCodeChatSummaryDraft(
            roomID: roomID,
            roomType: roomType.rawValue,
            displayName: displayName,
            avatarURL: avatarURL,
            avatarObjectKey: avatarObjectKey,
            lastMessageID: lastMessageID,
            lastMessagePreview: lastMessagePreview,
            lastMessageAt: lastMessageAt,
            unreadCount: unreadCount,
            isPinned: isPinned,
            isMuted: isMuted,
            updatedAt: Date(),
            friendUserID: friendUserID,
            unreadMentionCount: unreadMentionCount,
            firstUnreadMentionMessageID: firstUnreadMentionMessageID
        )
    }

    func replacingLatestMessage(_ message: ChatMessage, unreadCount: Int) -> ChatSummary {
        // 预览对象一并换成这条消息（发送者、类型），会话行据此显示发送者前缀、类型图标与送达状态。
        // 发送者昵称 / 账号从原始 JSON 分开取；没有原始 JSON 时只当作账号，由显示规则决定是否展示。
        let names = message.rawSenderNames
        let preview = ChatMessagePreview(
            id: message.id,
            content: message.content,
            messageType: message.messageType,
            createdAt: message.timestamp,
            senderID: message.senderID,
            senderUsername: names?.username ?? (names == nil ? message.senderName : ""),
            senderNickname: names?.nickname,
            isSticker: message.isSticker
        )
        return updating(
            unreadCount: unreadCount,
            lastMessageID: .some(message.id),
            lastMessage: .some(preview),
            lastMessagePreview: message.previewText,
            lastMessageAt: .some(message.timestamp)
        )
    }

    func replacingUnreadCount(_ unreadCount: Int) -> ChatSummary {
        updating(unreadCount: unreadCount)
    }

    func replacingNotificationMode(_ mode: ChatNotificationMode) -> ChatSummary {
        updating(notificationSettings: mode.wireValue, isMuted: mode == .muted)
    }

    func replacingPreview(_ preview: String) -> ChatSummary {
        updating(lastMessagePreview: preview)
    }

    func replacingClearedHistory() -> ChatSummary {
        updating(unreadCount: 0, lastMessageID: .some(nil), lastMessage: .some(nil), lastMessagePreview: "")
    }

    func replacingDisplayAndFlags(
        displayName: String?,
        isPinned: Bool?,
        isMuted: Bool?
    ) -> ChatSummary {
        updating(
            displayName: displayName,
            notificationSettings: isMuted.map { $0 ? 2 : 0 },
            isMuted: isMuted,
            isPinned: isPinned
        )
    }
}

extension ChatMessage {
    var previewText: String {
        if isDeleted {
            return RedCodeL10n.string("chat_deleted_placeholder")
        }
        let trimmed = content.trimmingCharacters(in: .whitespacesAndNewlines)
        if messageType == .image, stickerRef != nil {
            return "[\(RedCodeL10n.string("chat_type_sticker"))]"
        }
        if !trimmed.isEmpty {
            // 服务端占位摘要是中文（“[图片]”“1111 [图片]”），输入框引用条等直接显示它，必须按界面语言本地化。
            return RedCodeUserText.localizedSummary(trimmed)
        }
        if unsupportedPlaceholderIfNeeded != nil {
            return UnsupportedMessageText.bracketedPlaceholder
        }
        switch messageType {
        case .image:
            return RedCodeL10n.string("chat_preview_image")
        case .audio:
            return RedCodeL10n.string("chat_preview_voice")
        case .video:
            return RedCodeL10n.string("chat_preview_video")
        case .file:
            return RedCodeL10n.string("chat_preview_file")
        case .mixed:
            return RedCodeL10n.string("chat_preview_media")
        case .system:
            return RedCodeL10n.string("chat_preview_system")
        case .text:
            return ""
        case .unknown:
            return UnsupportedMessageText.bracketedPlaceholder
        }
    }
}

private extension Array where Element == ChatSummary {
    func sortedForChatList() -> [ChatSummary] {
        sorted { lhs, rhs in
            if lhs.isPinned != rhs.isPinned {
                return lhs.isPinned && !rhs.isPinned
            }
            return (lhs.lastMessageAt ?? .distantPast) > (rhs.lastMessageAt ?? .distantPast)
        }
    }
}
