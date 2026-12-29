import Foundation
import Combine
import RedCodeNetworking
import RedCodeStorage

/// 基础表情面板，三端统一清单见 `config/client/basic-emoji.json`（单测比对）。
public let redCodeBuiltInEmoji: [String] = [
    "😀", "😃", "😄", "😁", "😆", "😅", "😂", "🤣",
    "😊", "🙂", "😉", "😍", "🥰", "😘", "😋", "😎",
    "🤩", "🥳", "🤗", "🤔", "🤨", "😐", "😏", "🙄",
    "😴", "😔", "😢", "😭", "😤", "😡", "😱", "😳",
    "👍", "👎", "👏", "🙌", "🙏", "🤝", "👋", "👌",
    "✌️", "🤞", "💪", "👊", "👉", "👀", "🤦", "🤷",
    "❤️", "💔", "💕", "💯", "🔥", "✨", "⭐", "🌹",
    "🎉", "🎂", "🎁", "🍻", "☕", "☀️", "🌙", "💤",
    "✅", "❌", "❓", "❗", "⚠️", "💰", "📞", "🙈",
]

@MainActor
public final class EmojiStickerController: ObservableObject {
    @Published public private(set) var myPacks: [EmojiPack] = []
    @Published public private(set) var availablePacks: [EmojiPack] = []
    @Published public private(set) var searchResults: [EmojiPack] = []
    @Published public private(set) var isLoading = false
    @Published public private(set) var errorMessage: String?

    let api: any EmojiAPIService
    let emojiCache: EmojiFileCache

    public init(api: any EmojiAPIService, emojiCache: EmojiFileCache = EmojiFileCache()) {
        self.api = api
        self.emojiCache = emojiCache
    }

    public func load(token: String) async {
        isLoading = true
        errorMessage = nil
        defer { isLoading = false }
        do {
            async let my = api.fetchMyPacks(token: token)
            async let available = api.fetchAvailablePacks(token: token)
            myPacks = try await my
            availablePacks = try await available
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    public func search(keyword: String, token: String) async {
        let keyword = keyword.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !keyword.isEmpty else {
            searchResults = []
            return
        }
        do {
            searchResults = try await api.searchPacks(keyword: keyword, token: token)
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    public func add(pack: EmojiPack, token: String) async {
        do {
            if pack.packType == .suite {
                _ = try await api.addSuite(suiteID: pack.id, token: token)
            } else {
                try await api.addPack(packID: pack.id, token: token)
            }
            await load(token: token)
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    public func remove(pack: EmojiPack, token: String) async {
        do {
            try await api.removePack(packID: pack.id, token: token)
            myPacks.removeAll { $0.id == pack.id }
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    public func resolveEmojiImage(item: EmojiItem, token: String) async -> URL? {
        // 私有读桶：只通过 /emoji-packs/download-url 换签名；推不出 key 时返回 nil（占位），不请求裸地址。
        guard let objectKey = EmojiObjectKeyResolver.objectKey(
            imageObjectKey: item.imageObjectKey,
            imageURL: item.imageURL
        ) else {
            return nil
        }
        do {
            if let cached = try await emojiCache.resolve(objectKey: objectKey) {
                return cached.fileURL
            }
            let api = self.api
            guard let result = try await SignedMediaFetcher.fetch(
                sign: { try await api.emojiDownloadURL(objectKey: objectKey, token: token, expiresInSeconds: 3_600) },
                download: { url in
                    let (data, response) = try await URLSession.shared.data(from: url)
                    guard let http = response as? HTTPURLResponse else {
                        throw NetworkFailure(kind: .invalidResponse, message: RedCodeL10n.string("chat_invalid_response"))
                    }
                    guard (200...299).contains(http.statusCode) else {
                        throw NetworkFailure.http(statusCode: http.statusCode, message: RedCodeL10n.string("chat_sticker_download_failed"))
                    }
                    return (data, http.value(forHTTPHeaderField: "Content-Type"))
                }
            ) else {
                return nil
            }
            let cached = try await emojiCache.save(
                objectKey: objectKey,
                data: result.data,
                suggestedExtension: URL(fileURLWithPath: objectKey).pathExtension,
                mimeType: result.mimeType
            )
            return cached.fileURL
        } catch {
            return nil
        }
    }
}

public struct MessageSearchDisplayResult: Equatable, Identifiable, Sendable {
    public let id: String
    public let roomID: String
    public let roomName: String
    /// 发送者 ID，用来叠加好友备注（V23-30）；旧调用方可能不提供（空串）。
    public let senderID: String
    public let senderName: String
    public let content: String
    public let messageType: String
    public let timestamp: Date
    public let matchedText: String?
    public let source: String

    public init(
        id: String,
        roomID: String,
        roomName: String,
        senderID: String = "",
        senderName: String,
        content: String,
        messageType: String,
        timestamp: Date,
        matchedText: String? = nil,
        source: String
    ) {
        self.id = id
        self.roomID = roomID
        self.roomName = roomName
        self.senderID = senderID
        self.senderName = senderName
        self.content = content
        self.messageType = messageType
        self.timestamp = timestamp
        self.matchedText = matchedText
        self.source = source
    }

    /// 搜索结果展示文字：命中片段/正文本地化；不认识的类型且没有文字时显示不支持占位（FR-050）。
    public var displayText: String {
        let text = matchedText?.nilIfBlank ?? content.nilIfBlank
        if let text { return RedCodeUserText.localizedSummary(text) }
        if !ChatMessageType(rawValue: messageType).isKnown { return UnsupportedMessageText.placeholder }
        return RedCodeUserText.localizedSummary(matchedText ?? content)
    }
}

private extension String {
    var nilIfBlank: String? {
        trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? nil : self
    }
}

@MainActor
public final class MessageSearchController: ObservableObject {
    @Published public private(set) var results: [MessageSearchDisplayResult] = []
    @Published public private(set) var isSearching = false
    @Published public private(set) var isIndexing = false
    @Published public private(set) var hasMore = false
    @Published public private(set) var totalResults = 0
    @Published public private(set) var errorMessage: String?

    private let localSearchStore: any MessageSearchStore
    private let remoteAPI: (any ChatAPIService)?
    private let canUseRemoteSearch: @MainActor () -> Bool
    private var localOffset = 0
    private var remoteOffset = 0
    private var hasMoreLocal = false
    private var hasMoreRemote = false
    /// 每次 `search` 递增：边输边搜时旧请求晚到不覆盖新关键词的结果（调用方同时取消旧任务）。
    private var generation = 0

    public init(
        localSearchStore: any MessageSearchStore,
        remoteAPI: (any ChatAPIService)? = nil,
        canUseRemoteSearch: @escaping @MainActor () -> Bool = { true }
    ) {
        self.localSearchStore = localSearchStore
        self.remoteAPI = remoteAPI
        self.canUseRemoteSearch = canUseRemoteSearch
    }

    public func rebuildIndex(chats: [ChatSummary]) {
        isIndexing = true
        defer { isIndexing = false }
        do {
            let roomNames = Dictionary(uniqueKeysWithValues: chats.map { ($0.roomID, $0.displayName) })
            try localSearchStore.rebuildIndex(roomNamesByID: roomNames)
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    public func search(
        query: String,
        roomID: String? = nil,
        messageType: ChatMessageType? = nil,
        token: String? = nil
    ) async {
        let query = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !query.isEmpty else {
            results = []
            totalResults = 0
            hasMore = false
            return
        }

        generation &+= 1
        let current = generation
        isSearching = true
        errorMessage = nil
        localOffset = 0
        remoteOffset = 0
        defer { if current == generation { isSearching = false } }

        do {
            let local = try localSearchStore.searchMessages(
                query: query,
                roomID: roomID,
                messageType: messageType?.rawValue,
                limit: 50,
                offset: 0
            )
            results = local.results.map(MessageSearchDisplayResult.local)
            totalResults = local.stats.totalResults
            localOffset = local.results.count
            hasMoreLocal = local.hasMore
            hasMoreRemote = false

            if let token, remoteAPI != nil, canUseRemoteSearch() {
                try await appendRemote(
                    query: query, roomID: roomID, messageType: messageType, token: token, offset: 0, generation: current
                )
            }
            guard current == generation else { return }
            hasMore = hasMoreLocal || hasMoreRemote
        } catch {
            // 已被新一次搜索取代（或任务取消）：不显示错误。
            guard current == generation, !(error is CancellationError), !Task.isCancelled else { return }
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    /// 清空结果并作废进行中的搜索（关键词清空时）。
    public func reset() {
        generation &+= 1
        results = []
        totalResults = 0
        hasMore = false
        hasMoreLocal = false
        hasMoreRemote = false
        isSearching = false
        errorMessage = nil
    }

    public func loadMore(
        query: String,
        roomID: String? = nil,
        messageType: ChatMessageType? = nil,
        token: String? = nil
    ) async {
        guard hasMore, !isSearching else {
            return
        }
        let current = generation
        isSearching = true
        defer { if current == generation { isSearching = false } }
        do {
            if hasMoreLocal {
                let local = try localSearchStore.searchMessages(
                    query: query,
                    roomID: roomID,
                    messageType: messageType?.rawValue,
                    limit: 50,
                    offset: localOffset
                )
                merge(local.results.map(MessageSearchDisplayResult.local))
                localOffset += local.results.count
                hasMoreLocal = local.hasMore
            } else if let token, let remoteAPI, hasMoreRemote, canUseRemoteSearch() {
                _ = remoteAPI
                try await appendRemote(
                    query: query, roomID: roomID, messageType: messageType, token: token, offset: remoteOffset, generation: current
                )
            }
            guard current == generation else { return }
            hasMore = hasMoreLocal || hasMoreRemote
        } catch {
            guard current == generation, !(error is CancellationError), !Task.isCancelled else { return }
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    private func appendRemote(
        query: String,
        roomID: String?,
        messageType: ChatMessageType?,
        token: String,
        offset: Int,
        generation expected: Int
    ) async throws {
        guard let remoteAPI else {
            return
        }
        let response = try await remoteAPI.searchMessages(
            query: query,
            roomID: roomID,
            messageType: messageType,
            limit: 50,
            offset: offset,
            token: token
        )
        guard expected == generation else { return }
        merge(response.results.map(MessageSearchDisplayResult.remote))
        remoteOffset = offset + response.results.count
        totalResults = max(totalResults, response.stats.totalResults)
        hasMoreRemote = response.hasMore
    }

    private func merge(_ incoming: [MessageSearchDisplayResult]) {
        var seen = Set(results.map(\.id))
        var merged = results
        for item in incoming where !seen.contains(item.id) {
            seen.insert(item.id)
            merged.append(item)
        }
        results = merged.sorted { $0.timestamp > $1.timestamp }
    }
}

@MainActor
public final class ChatSettingsController: ObservableObject {
    @Published public private(set) var background: ChatBackgroundPreference = .default
    @Published public private(set) var isWorking = false
    @Published public private(set) var errorMessage: String?
    /// 自动下载媒体（仅本设备）。
    @Published public private(set) var autoDownloadMedia: Bool
    /// 媒体/头像/表情缓存占用字节数。
    @Published public private(set) var cacheSizeBytes: Int64 = 0
    @Published public private(set) var cacheMessage: String?

    private let preferencesStore: any ChatPreferencesStore
    private let messageCacheStore: any MessageCacheStore
    private let attachmentCache: AttachmentFileCache
    private let avatarCache: AvatarFileCache
    private let emojiCache: EmojiFileCache
    private let mediaPreferences: ChatMediaPreferences

    public init(
        preferencesStore: any ChatPreferencesStore,
        messageCacheStore: any MessageCacheStore,
        attachmentCache: AttachmentFileCache,
        avatarCache: AvatarFileCache,
        emojiCache: EmojiFileCache,
        mediaPreferences: ChatMediaPreferences = .shared
    ) {
        self.preferencesStore = preferencesStore
        self.messageCacheStore = messageCacheStore
        self.attachmentCache = attachmentCache
        self.avatarCache = avatarCache
        self.emojiCache = emojiCache
        self.mediaPreferences = mediaPreferences
        self.autoDownloadMedia = mediaPreferences.autoDownloadMedia
    }

    public func load() async {
        do {
            background = try await preferencesStore.loadBackground()
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
        autoDownloadMedia = mediaPreferences.autoDownloadMedia
        await refreshCacheSize()
    }

    public func setAutoDownloadMedia(_ enabled: Bool) {
        mediaPreferences.setAutoDownloadMedia(enabled)
        autoDownloadMedia = enabled
    }

    public func refreshCacheSize() async {
        let attachments = await attachmentCache.totalSize()
        let avatars = await avatarCache.totalSize()
        let emoji = await emojiCache.totalSize()
        cacheSizeBytes = attachments + avatars + emoji
    }

    public func saveBackground(_ preference: ChatBackgroundPreference) async {
        do {
            try await preferencesStore.saveBackground(preference)
            background = preference
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    public func clearAllCaches() async {
        guard !isWorking else { return }
        isWorking = true
        errorMessage = nil
        cacheMessage = nil
        defer { isWorking = false }
        do {
            try await attachmentCache.clearAll()
            try await avatarCache.clearAll()
            try await emojiCache.clearAll()
            await refreshCacheSize()
            cacheMessage = RedCodeL10n.string("chat_cache_cleared")
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    public func clearChatHistory() async {
        isWorking = true
        defer { isWorking = false }
        do {
            try messageCacheStore.clearAll()
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    public func dismissMessages() {
        cacheMessage = nil
        errorMessage = nil
    }
}

private extension MessageSearchDisplayResult {
    static func local(_ result: LocalMessageSearchResult) -> MessageSearchDisplayResult {
        MessageSearchDisplayResult(
            id: result.id,
            roomID: result.roomID,
            roomName: result.roomName,
            senderID: result.senderID,
            senderName: result.senderName,
            content: result.content,
            messageType: result.messageType,
            timestamp: result.timestamp,
            matchedText: result.matchedText,
            source: RedCodeL10n.string("chat_search_source_local")
        )
    }

    static func remote(_ result: ChatMessageSearchResult) -> MessageSearchDisplayResult {
        MessageSearchDisplayResult(
            id: result.id,
            roomID: result.roomID,
            roomName: result.roomName,
            senderID: result.senderID,
            senderName: result.senderName,
            content: result.content,
            messageType: result.messageType.rawValue,
            timestamp: result.timestamp,
            matchedText: result.matchedText,
            source: RedCodeL10n.string("chat_search_source_remote")
        )
    }
}
