import Foundation
import Combine
import RedCodeNetworking

// 批次 B：消息菜单动作的状态机（编辑 / 收藏 / 复制），对照 Android ChatDetailViewModel。

@MainActor
public final class MessageActionsController: ObservableObject {
    @Published public private(set) var favoritedMessageIDs: Set<String> = []
    @Published public private(set) var editingMessage: ChatMessage?
    @Published public var editDraft = ""
    /// 进入编辑态时输入框的初始内容；用来判断“没改动”（发送前翻译开启时预填的是原文，不是译文正文）。
    private var editBaseline = ""
    @Published public private(set) var isSavingEdit = false
    @Published public private(set) var errorMessage: String?

    private let api: any ChatActionsAPIService
    private let isEndToEndEncrypted: @MainActor () -> Bool
    private var roomID = ""
    private let onEdited: @MainActor (ChatMessage) -> Void

    public init(
        api: any ChatActionsAPIService,
        isEndToEndEncrypted: @escaping @MainActor () -> Bool = { false },
        onEdited: @escaping @MainActor (ChatMessage) -> Void = { _ in }
    ) {
        self.api = api
        self.isEndToEndEncrypted = isEndToEndEncrypted
        self.onEdited = onEdited
    }

    public func setErrorMessage(_ message: String?) {
        errorMessage = message
    }

    // MARK: 菜单可用性

    /// 仅自己已发送成功的文本消息可编辑；服务端在 E2EE / relay-only 下拒绝，客户端提前隐藏。
    public func canEdit(_ message: ChatMessage, currentUserID: String) -> Bool {
        guard message.senderID == currentUserID,
              !message.isDeleted,
              !message.id.hasPrefix("local-"),
              message.pollID == nil,
              message.encryptionMetadata == nil,
              message.attachments.isEmpty,
              message.messageType == .text,
              !isEndToEndEncrypted() else { return false }
        switch message.status {
        case .none, .sent?, .read?: break
        case .sending?, .failed?, .deleted?: return false
        }
        return !message.content.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    /// 转发：服务端在 E2EE 模式下拒绝；投票卡片不转发。
    public func canForward(_ message: ChatMessage) -> Bool {
        !message.isDeleted && !message.id.hasPrefix("local-") && message.pollID == nil
            && message.encryptionMetadata == nil && !isEndToEndEncrypted()
    }

    public func canFavorite(_ message: ChatMessage) -> Bool {
        !message.isDeleted && !message.id.hasPrefix("local-") && message.encryptionMetadata == nil
            && !isEndToEndEncrypted()
    }

    public func isFavorited(_ message: ChatMessage) -> Bool {
        favoritedMessageIDs.contains(message.id)
    }

    /// 可复制的文本；附件消息只复制说明文字。
    public func copyText(_ message: ChatMessage) -> String? {
        let text = RedCodeUserText.localizedSummary(message.translatableText)
        return text.isEmpty ? nil : text
    }

    // MARK: 收藏

    public func loadFavorites(roomID: String, token: String) async {
        self.roomID = roomID
        guard !isEndToEndEncrypted() else { return }
        do {
            let items = try await api.fetchFavorites(limit: 100, offset: 0, token: token)
            favoritedMessageIDs = Set(items.filter { $0.roomID == roomID }.map(\.messageID))
        } catch {
            // 收藏状态只影响菜单文案，加载失败不打断聊天。
        }
    }

    public func toggleFavorite(_ message: ChatMessage, token: String) async {
        let favorite = !favoritedMessageIDs.contains(message.id)
        do {
            try await api.setMessageFavorite(
                roomID: message.roomID, messageID: message.id, favorite: favorite, token: token
            )
            if favorite {
                favoritedMessageIDs.insert(message.id)
            } else {
                favoritedMessageIDs.remove(message.id)
            }
            errorMessage = nil
        } catch {
            errorMessage = RedCodeUserText.message(for: error).isEmpty
                ? RedCodeL10n.string(favorite ? "chat_favorite_failed" : "chat_unfavorite_failed")
                : RedCodeUserText.message(for: error)
        }
    }

    // MARK: 编辑

    /// `prefillOriginal`：发送前翻译开启时，已翻译的消息预填发送人的原文（再次保存按当前输入重新翻译，不把译文当原文套娃）。
    public func startEdit(_ message: ChatMessage, currentUserID: String, prefillOriginal: Bool = false) {
        guard canEdit(message, currentUserID: currentUserID) else { return }
        editingMessage = message
        editDraft = prefillOriginal ? (message.originalText ?? message.content) : message.content
        editBaseline = editDraft
        errorMessage = nil
    }

    public func cancelEdit() {
        editingMessage = nil
        editBaseline = ""
        editDraft = ""
        errorMessage = nil
    }

    /// 保存编辑。成功时通过 `onEdited` 回写聊天控制器并退出编辑态；失败保留草稿并给出错误。
    /// `translate`：发送前翻译（译文进 content、原文进 `original_text`）；返回 nil 表示不保存（失败原因由调用方提示，草稿保留）。
    /// 没有 `translate` 时按输入原样保存，并且不带 `original_text`（服务端会清空旧原文）。
    @discardableResult
    public func saveEdit(
        token: String,
        translate: (@MainActor (_ text: String) async -> SendTranslationPayload?)? = nil
    ) async -> ChatMessage? {
        guard let message = editingMessage, !isSavingEdit else { return nil }
        let content = editDraft.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !content.isEmpty else {
            errorMessage = RedCodeL10n.string("chat_edit_empty")
            return nil
        }
        // 内容没变不发请求。
        if content == message.content.trimmingCharacters(in: .whitespacesAndNewlines)
            || content == editBaseline.trimmingCharacters(in: .whitespacesAndNewlines) {
            cancelEdit()
            return nil
        }
        isSavingEdit = true
        defer { isSavingEdit = false }
        do {
            var payload = SendTranslationPayload(content: content)
            if let translate {
                guard let translated = await translate(content) else { return nil }
                payload = translated
            }
            let updated = try await api.editMessage(
                roomID: message.roomID, messageID: message.id, content: payload.content,
                originalText: payload.originalText, token: token
            )
            onEdited(updated)
            editingMessage = nil
            editDraft = ""
            errorMessage = nil
            return updated
        } catch {
            errorMessage = RedCodeUserText.message(for: error).isEmpty
                ? RedCodeL10n.string("chat_edit_failed")
                : RedCodeUserText.message(for: error)
            return nil
        }
    }
}

// MARK: - 转发

/// 转发附言发送前翻译失败（含未确认首次使用说明）：文案已本地化，直接展示。
public struct ForwardNoteTranslationError: LocalizedError, Sendable {
    public let message: String
    public init(message: String) { self.message = message }
    public var errorDescription: String? { message }
}

@MainActor
public final class MessageForwardController: ObservableObject {
    @Published public private(set) var chats: [ChatSummary]
    @Published public var query = ""
    @Published public private(set) var selectedRoomIDs: Set<String> = []
    @Published public private(set) var isSubmitting = false
    @Published public private(set) var isLoading = false
    @Published public private(set) var loadError: String?
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var forwardedCount = 0

    /// v4 转发页的附言（可选）：转发完成后作为一条文字消息发到每个目标会话。
    @Published public var note = ""

    public let sourceRoomID: String
    public let messageID: String
    /// 要转发的消息（v4 多选转发可多条，按时间顺序）；单条转发时只有 `messageID`。
    public let messageIDs: [String]
    public let messagePreview: String
    private let api: any ChatActionsAPIService
    private let reloadChats: (@MainActor () async throws -> [ChatSummary])?
    /// 发送附言；为 nil 时转发页不显示附言输入。
    private let sendNote: (@MainActor (_ roomID: String, _ text: String, _ token: String) async throws -> ChatMessage?)?
    /// 附言发送前翻译：先于转发执行（失败时整个目标都不发，避免“转发已发出、附言被拦”后重试造成重复转发），
    /// 译文与原文随后由 `sendTranslatedNote` 发出。两者同时提供才生效。
    private let translateNote: (@MainActor (_ roomID: String, _ text: String, _ token: String) async throws -> SendTranslationPayload)?
    private let sendTranslatedNote: (@MainActor (_ roomID: String, _ payload: SendTranslationPayload, _ token: String) async throws -> ChatMessage?)?
    /// 每条转发 / 附言发送成功后回调（例如更新会话列表预览：服务端可能不给发送设备回推）。
    private let onSent: (@MainActor (ChatMessage) -> Void)?

    public convenience init(
        api: any ChatActionsAPIService,
        sourceRoomID: String,
        messageID: String,
        messagePreview: String,
        chats: [ChatSummary],
        reloadChats: (@MainActor () async throws -> [ChatSummary])? = nil
    ) {
        self.init(
            api: api,
            sourceRoomID: sourceRoomID,
            messageIDs: [messageID],
            messagePreview: messagePreview,
            chats: chats,
            reloadChats: reloadChats
        )
    }

    public init(
        api: any ChatActionsAPIService,
        sourceRoomID: String,
        messageIDs: [String],
        messagePreview: String,
        chats: [ChatSummary],
        reloadChats: (@MainActor () async throws -> [ChatSummary])? = nil,
        sendNote: (@MainActor (_ roomID: String, _ text: String, _ token: String) async throws -> ChatMessage?)? = nil,
        translateNote: (@MainActor (_ roomID: String, _ text: String, _ token: String) async throws -> SendTranslationPayload)? = nil,
        sendTranslatedNote: (@MainActor (_ roomID: String, _ payload: SendTranslationPayload, _ token: String) async throws -> ChatMessage?)? = nil,
        onSent: (@MainActor (ChatMessage) -> Void)? = nil
    ) {
        self.translateNote = translateNote
        self.sendTranslatedNote = sendTranslatedNote
        self.api = api
        self.sourceRoomID = sourceRoomID
        self.messageIDs = messageIDs
        self.messageID = messageIDs.first ?? ""
        self.messagePreview = messagePreview
        self.chats = chats
        self.reloadChats = reloadChats
        self.sendNote = sendNote
        self.onSent = onSent
    }

    public var supportsNote: Bool { sendNote != nil }

    /// 已选目标，按列表顺序。
    public var selectedChats: [ChatSummary] {
        chats.filter { selectedRoomIDs.contains($0.roomID) }
    }

    public var filteredChats: [ChatSummary] {
        let keyword = query.trimmingCharacters(in: .whitespacesAndNewlines)
        return chats
            .filter { $0.roomID != sourceRoomID && $0.isForwardTarget }
            .filter { keyword.isEmpty || $0.displayName.range(of: keyword, options: .caseInsensitive) != nil }
    }

    public func loadTargets() async {
        guard let reloadChats, !isLoading else { return }
        isLoading = true
        loadError = nil
        defer { isLoading = false }
        do {
            chats = try await reloadChats()
        } catch {
            loadError = RedCodeUserText.message(for: error).isEmpty
                ? RedCodeL10n.string("chat_forward_load_failed")
                : RedCodeUserText.message(for: error)
        }
    }

    public func toggleTarget(_ roomID: String) {
        if selectedRoomIDs.contains(roomID) {
            selectedRoomIDs.remove(roomID)
        } else {
            selectedRoomIDs.insert(roomID)
        }
        errorMessage = nil
    }

    /// 逐个目标转发；部分失败时保留失败原因，已成功数量单独计数（对照 Android）。
    public func submit(token: String) async {
        guard !isSubmitting, !selectedRoomIDs.isEmpty else { return }
        isSubmitting = true
        errorMessage = nil
        var failures: [String] = []
        var forwarded = 0
        // 按列表顺序提交，结果稳定。
        let ordered = chats.map(\.roomID).filter { selectedRoomIDs.contains($0) }
        let noteText = note.trimmingCharacters(in: .whitespacesAndNewlines)
        for target in ordered {
            do {
                // 附言先翻译再转发：翻译失败（含离线、未同意说明）整个目标都不发，不会出现“转发发出了、附言被拦”。
                var notePayload: SendTranslationPayload?
                if !noteText.isEmpty, let translateNote, sendTranslatedNote != nil {
                    notePayload = try await translateNote(target, noteText, token)
                }
                // 多条转发：逐条按时间顺序；一个目标里任一条失败即算该目标失败（已发出的保留）。
                for original in messageIDs {
                    // 每个（目标, 原消息）一个幂等键（018 T036）：请求重放时服务端返回同一条转发消息，不会重复。
                    let sent = try await api.forwardMessage(
                        targetRoomID: target, originalMessageID: original, idempotencyKey: UUID().uuidString, token: token
                    )
                    onSent?(sent)
                }
                if let notePayload, let sendTranslatedNote {
                    if let sent = try await sendTranslatedNote(target, notePayload, token) { onSent?(sent) }
                } else if !noteText.isEmpty, let sendNote, let sent = try await sendNote(target, noteText, token) {
                    onSent?(sent)
                }
                forwarded += 1
            } catch {
                let text = RedCodeUserText.message(for: error)
                failures.append(text.isEmpty ? RedCodeL10n.string("chat_forward_failed") : text)
            }
        }
        forwardedCount = forwarded
        errorMessage = failures.first
        isSubmitting = false
    }

    public func resetAfterSuccess() {
        selectedRoomIDs = []
        forwardedCount = 0
        errorMessage = nil
        isSubmitting = false
    }
}

// MARK: - 已读详情

public enum MessageReadsTab: Hashable, Sendable {
    case read
    case unread
}

@MainActor
public final class MessageReadsController: ObservableObject {
    @Published public private(set) var readUsers: [MessageReadInfo] = []
    @Published public private(set) var members: [RoomMember] = []
    /// 015 FR-005/FR-013：服务端说明名单不可查看（大群、超过 7 天、非发送者或未知原因）。
    /// 受限时名单为空，界面显示“不可查看”，未读成员也不展开（否则会误显示“全员未读”）。
    @Published public private(set) var restriction: MessageReadList?
    @Published public var tab: MessageReadsTab = .read
    @Published public private(set) var isLoading = false
    @Published public private(set) var errorMessage: String?

    public let roomID: String
    public let messageID: String
    public let senderID: String
    private let api: any ChatActionsAPIService
    private let loadMembers: @Sendable (_ roomID: String, _ token: String) async throws -> [RoomMember]

    public init(
        api: any ChatActionsAPIService,
        loadMembers: @escaping @Sendable (_ roomID: String, _ token: String) async throws -> [RoomMember],
        roomID: String,
        messageID: String,
        senderID: String
    ) {
        self.api = api
        self.loadMembers = loadMembers
        self.roomID = roomID
        self.messageID = messageID
        self.senderID = senderID
    }

    public var readUserIDs: Set<String> { Set(readUsers.map(\.userID)) }

    public var isRestricted: Bool { restriction != nil }

    /// 未读成员 = 群成员去掉发送者与已读者；名单受限时为空（不知道谁读过）。
    public var unreadMembers: [RoomMember] {
        guard restriction == nil else { return [] }
        let read = readUserIDs
        return members.filter { $0.userID != senderID && !read.contains($0.userID) }
    }

    public func refresh(token: String) async {
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }
        do {
            async let reads = api.fetchMessageReadList(roomID: roomID, messageID: messageID, token: token)
            async let roster = loadMembers(roomID, token)
            let (readList, memberList) = try await (reads, roster)
            // 服务端已读名单含发送者本人（Android 2a 实测，v3/v4 相同）：计数、头像堆叠与详情一律排除，与 Android 一致。
            readUsers = readList.restricted ? [] : Self.excludingSender(readList.readers, senderID: senderID)
            restriction = readList.restricted ? readList : nil
            members = memberList
        } catch {
            errorMessage = RedCodeUserText.message(for: error).isEmpty
                ? RedCodeL10n.string("chat_reads_load_failed")
                : RedCodeUserText.message(for: error)
        }
    }

    /// 已读名单去掉发送者本人（发送者为空时原样返回）。
    nonisolated static func excludingSender(_ readers: [MessageReadInfo], senderID: String) -> [MessageReadInfo] {
        guard !senderID.isEmpty else { return readers }
        return readers.filter { $0.userID != senderID }
    }

    /// 已读者的头像对象 key 取自成员表（已读接口只带 avatar_url）。
    public func member(for userID: String) -> RoomMember? {
        members.first { $0.userID == userID }
    }
}

// MARK: - 收藏夹

@MainActor
public final class FavoritesController: ObservableObject {
    @Published public private(set) var favorites: [FavoriteMessage] = []
    @Published public private(set) var isLoading = false
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var removingIDs: Set<String> = []
    @Published public private(set) var removalError: String?

    private let api: any ChatActionsAPIService

    public init(api: any ChatActionsAPIService) {
        self.api = api
    }

    public func refresh(token: String) async {
        guard !isLoading else { return }
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }
        do {
            favorites = try await api.fetchFavorites(limit: 50, offset: 0, token: token)
        } catch {
            errorMessage = RedCodeUserText.message(for: error).isEmpty
                ? RedCodeL10n.string("chat_favorites_load_failed")
                : RedCodeUserText.message(for: error)
        }
    }

    public func remove(_ favorite: FavoriteMessage, token: String) async {
        guard !removingIDs.contains(favorite.messageID) else { return }
        removingIDs.insert(favorite.messageID)
        removalError = nil
        defer { removingIDs.remove(favorite.messageID) }
        do {
            try await api.setMessageFavorite(
                roomID: favorite.roomID, messageID: favorite.messageID, favorite: false, token: token
            )
            favorites.removeAll { $0.messageID == favorite.messageID }
        } catch {
            removalError = RedCodeUserText.message(for: error).isEmpty
                ? RedCodeL10n.string("chat_favorite_remove_failed")
                : RedCodeUserText.message(for: error)
        }
    }

    public func dismissRemovalError() {
        removalError = nil
    }
}

// MARK: - 全局搜索

@MainActor
public final class GlobalSearchController: ObservableObject {
    public static let maxQueryLength = 200
    public static let minSuggestionLength = 2

    @Published public private(set) var query = ""
    @Published public private(set) var trendingKeywords: [TrendingKeyword] = []
    @Published public private(set) var suggestions: [String] = []
    @Published public private(set) var isLoadingSuggestions = false
    @Published public private(set) var hasSearched = false
    @Published public private(set) var errorMessage: String?

    /// 结果由「本地索引 + 服务端」合并的 MessageSearchController 提供，E2EE 下自动退化为仅本地。
    public let search: MessageSearchController
    private let api: any ChatActionsAPIService
    private let isEndToEndEncrypted: @MainActor () -> Bool
    private var suggestionTask: Task<Void, Never>?

    public init(
        api: any ChatActionsAPIService,
        search: MessageSearchController,
        isEndToEndEncrypted: @escaping @MainActor () -> Bool = { false }
    ) {
        self.api = api
        self.search = search
        self.isEndToEndEncrypted = isEndToEndEncrypted
    }

    public func loadTrending(token: String?) async {
        guard let token, !isEndToEndEncrypted() else { return }
        isLoadingSuggestions = true
        defer { isLoadingSuggestions = false }
        trendingKeywords = (try? await api.fetchTrendingKeywords(token: token)) ?? []
    }

    public func onQueryChange(_ value: String, token: String?) {
        let normalized = String(value.prefix(Self.maxQueryLength))
        query = normalized
        errorMessage = nil
        hasSearched = false
        suggestionTask?.cancel()
        guard !normalized.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            suggestions = []
            isLoadingSuggestions = false
            return
        }
        suggestionTask = Task { [weak self] in
            await self?.loadSuggestions(prefix: normalized, token: token)
        }
    }

    /// 暴露为 async 便于测试直接等待。
    public func loadSuggestions(prefix: String, token: String?) async {
        let trimmed = prefix.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let token, trimmed.count >= Self.minSuggestionLength, !isEndToEndEncrypted() else {
            suggestions = []
            isLoadingSuggestions = false
            return
        }
        isLoadingSuggestions = true
        do {
            let result = try await api.searchSuggestions(prefix: trimmed, token: token)
            if query == prefix { suggestions = result }
        } catch {
            // 建议失败不影响搜索本身。
        }
        if query == prefix { isLoadingSuggestions = false }
    }

    public func submit(token: String?) async {
        let keyword = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !keyword.isEmpty else { return }
        suggestionTask?.cancel()
        hasSearched = true
        errorMessage = nil
        await search.search(query: keyword, token: token)
        if let failure = search.errorMessage {
            errorMessage = failure
        }
    }

    public func useSuggestion(_ value: String, token: String?) async {
        query = String(value.prefix(Self.maxQueryLength))
        suggestions = []
        await submit(token: token)
    }

    public func clear(token: String?) async {
        suggestionTask?.cancel()
        query = ""
        suggestions = []
        hasSearched = false
        errorMessage = nil
        await search.search(query: "", token: token)
        await loadTrending(token: token)
    }
}
