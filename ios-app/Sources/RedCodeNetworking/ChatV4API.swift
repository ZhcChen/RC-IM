import Foundation
import RedCodeCore

// 011 客户端 v4：会话分组（FR-021）与「标为未读 / 全部已读」（FR-028）。
// 契约见 specs/011-client-v4/contracts/api-v4.md；路由不带 `/api` 前缀。
// 这些接口只在 v4 服务端存在：v3 服务端返回 404（`NetworkFailureKind.notFound`），由调用方降级。

/// 服务端保存的会话分组。
public struct ChatFolder: Decodable, Equatable, Identifiable, Sendable {
    /// `include_types` 位标记。
    public struct IncludeTypes: OptionSet, Sendable, Equatable {
        public let rawValue: Int
        public init(rawValue: Int) { self.rawValue = rawValue }

        public static let privateChats = IncludeTypes(rawValue: 1)
        public static let groups = IncludeTypes(rawValue: 2)
        public static let unread = IncludeTypes(rawValue: 4)
        /// 客户（设了好友备注的私聊）。
        public static let customers = IncludeTypes(rawValue: 8)
        public static let muted = IncludeTypes(rawValue: 16)
    }

    /// `exclude_flags` 位标记。
    public struct ExcludeFlags: OptionSet, Sendable, Equatable {
        public let rawValue: Int
        public init(rawValue: Int) { self.rawValue = rawValue }

        public static let muted = ExcludeFlags(rawValue: 1)
        public static let read = ExcludeFlags(rawValue: 2)
        public static let archived = ExcludeFlags(rawValue: 4)
    }

    public let id: String
    public let name: String
    public let emoji: String?
    public let includeTypes: IncludeTypes
    public let includeRoomIDs: [String]
    public let excludeFlags: ExcludeFlags
    public let excludeRoomIDs: [String]
    public let position: Int
    public let createdAt: Date?
    public let updatedAt: Date?
    public let deletedAt: Date?

    public var isDeleted: Bool { deletedAt != nil }

    public init(
        id: String,
        name: String,
        emoji: String? = nil,
        includeTypes: IncludeTypes = [],
        includeRoomIDs: [String] = [],
        excludeFlags: ExcludeFlags = [],
        excludeRoomIDs: [String] = [],
        position: Int = 0,
        createdAt: Date? = nil,
        updatedAt: Date? = nil,
        deletedAt: Date? = nil
    ) {
        self.id = id
        self.name = name
        self.emoji = emoji
        self.includeTypes = includeTypes
        self.includeRoomIDs = includeRoomIDs
        self.excludeFlags = excludeFlags
        self.excludeRoomIDs = excludeRoomIDs
        self.position = position
        self.createdAt = createdAt
        self.updatedAt = updatedAt
        self.deletedAt = deletedAt
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case name
        case emoji
        case includeTypes = "include_types"
        case includeRoomIDs = "include_room_ids"
        case excludeFlags = "exclude_flags"
        case excludeRoomIDs = "exclude_room_ids"
        case position
        case createdAt = "created_at"
        case updatedAt = "updated_at"
        case deletedAt = "deleted_at"
    }

    /// `id`、`name` 必填；其余字段缺失或类型不对时取默认值（以后服务端加字段、改取值范围不影响读取）。
    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decode(String.self, forKey: .id)
        name = try container.decode(String.self, forKey: .name)
        let rawEmoji = (try? container.decodeIfPresent(String.self, forKey: .emoji)) ?? nil
        emoji = rawEmoji.flatMap { $0.isEmpty ? nil : $0 }
        includeTypes = IncludeTypes(rawValue: container.v4Int(forKey: .includeTypes) ?? 0)
        includeRoomIDs = container.decodeLossyArrayIfPresent(String.self, forKey: .includeRoomIDs) ?? []
        excludeFlags = ExcludeFlags(rawValue: container.v4Int(forKey: .excludeFlags) ?? 0)
        excludeRoomIDs = container.decodeLossyArrayIfPresent(String.self, forKey: .excludeRoomIDs) ?? []
        position = container.v4Int(forKey: .position) ?? 0
        createdAt = container.v4Date(forKey: .createdAt)
        updatedAt = container.v4Date(forKey: .updatedAt)
        deletedAt = container.v4Date(forKey: .deletedAt)
    }
}

/// `GET /chat-folders[?since=]` 的响应。`serverTime` 原样保存，作为下次增量请求的 `since`。
public struct ChatFoldersPage: Decodable, Equatable, Sendable {
    public let folders: [ChatFolder]
    public let serverTime: String?
    public let maxFolders: Int?

    public init(folders: [ChatFolder], serverTime: String? = nil, maxFolders: Int? = nil) {
        self.folders = folders
        self.serverTime = serverTime
        self.maxFolders = maxFolders
    }

    private enum CodingKeys: String, CodingKey {
        case folders
        case serverTime = "server_time"
        case maxFolders = "max_folders"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        folders = container.decodeLossyArrayIfPresent(ChatFolder.self, forKey: .folders) ?? []
        let time = (try? container.decodeIfPresent(String.self, forKey: .serverTime)) ?? nil
        serverTime = time.flatMap { $0.isEmpty ? nil : $0 }
        maxFolders = container.v4Int(forKey: .maxFolders)
    }
}

/// `POST /rooms/read-all` 的响应。
public struct ReadAllRoomsResult: Decodable, Equatable, Sendable {
    public let roomsRead: Int
    public let markedUnreadCleared: Int

    public init(roomsRead: Int = 0, markedUnreadCleared: Int = 0) {
        self.roomsRead = roomsRead
        self.markedUnreadCleared = markedUnreadCleared
    }

    private enum CodingKeys: String, CodingKey {
        case roomsRead = "rooms_read"
        case markedUnreadCleared = "marked_unread_cleared"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        roomsRead = container.v4Int(forKey: .roomsRead) ?? 0
        markedUnreadCleared = container.v4Int(forKey: .markedUnreadCleared) ?? 0
    }
}

public enum ChatV4Endpoint: Sendable {
    public static func chatFolders(since: String? = nil) -> APIEndpoint {
        let query = since.flatMap { $0.isEmpty ? nil : [URLQueryItem(name: "since", value: $0)] } ?? []
        return APIEndpoint(method: .get, path: "/chat-folders", queryItems: query)
    }

    public static func markedUnread(roomID: String, marked: Bool) -> APIEndpoint {
        APIEndpoint(method: marked ? .put : .delete, path: "/rooms/\(roomID)/marked-unread")
    }

    public static let readAll = APIEndpoint(method: .post, path: "/rooms/read-all")
}

public protocol ChatV4APIService: Sendable {
    /// `since` 为空取全部未删除分组，否则取该时间之后变化的分组（含软删除）。
    func fetchChatFolders(since: String?, token: String) async throws -> ChatFoldersPage
    /// `PUT`（标记）/ `DELETE`（取消）`/rooms/{id}/marked-unread`，均幂等。
    func setMarkedUnread(roomID: String, marked: Bool, token: String) async throws
    func markAllRoomsRead(token: String) async throws -> ReadAllRoomsResult
}

public struct ChatV4APIClient: ChatV4APIService {
    let apiClient: APIClient

    public init(apiClient: APIClient) {
        self.apiClient = apiClient
    }

    public init(environment: RedCodeEnvironment) {
        self.apiClient = APIClient(environment: environment)
    }

    public func fetchChatFolders(since: String?, token: String) async throws -> ChatFoldersPage {
        try await apiClient.get(ChatV4Endpoint.chatFolders(since: since), bearerToken: token, as: ChatFoldersPage.self)
    }

    public func setMarkedUnread(roomID: String, marked: Bool, token: String) async throws {
        let endpoint = ChatV4Endpoint.markedUnread(roomID: roomID, marked: marked)
        if marked {
            try await apiClient.putNoResponse(endpoint, bearerToken: token)
        } else {
            try await apiClient.deleteNoResponse(endpoint, bearerToken: token)
        }
    }

    public func markAllRoomsRead(token: String) async throws -> ReadAllRoomsResult {
        try await apiClient.post(ChatV4Endpoint.readAll, bearerToken: token, as: ReadAllRoomsResult.self)
    }
}

// MARK: - 会话分组管理（设置模块，011 T030）

/// 新建 / 编辑分组的请求体（`POST /chat-folders`、`PATCH /chat-folders/{id}`）。
/// 编辑时整体提交全部字段；`emoji` 为 nil 时编辑请求发送 `null` 清除图标，新建请求省略。
public struct ChatFolderDraft: Equatable, Sendable {
    public var name: String
    public var emoji: String?
    public var includeTypes: ChatFolder.IncludeTypes
    public var includeRoomIDs: [String]
    public var excludeFlags: ChatFolder.ExcludeFlags
    public var excludeRoomIDs: [String]

    public init(
        name: String,
        emoji: String? = nil,
        includeTypes: ChatFolder.IncludeTypes = [],
        includeRoomIDs: [String] = [],
        excludeFlags: ChatFolder.ExcludeFlags = [],
        excludeRoomIDs: [String] = []
    ) {
        self.name = name
        self.emoji = emoji
        self.includeTypes = includeTypes
        self.includeRoomIDs = includeRoomIDs
        self.excludeFlags = excludeFlags
        self.excludeRoomIDs = excludeRoomIDs
    }

    public init(folder: ChatFolder) {
        self.init(
            name: folder.name,
            emoji: folder.emoji,
            includeTypes: folder.includeTypes,
            includeRoomIDs: folder.includeRoomIDs,
            excludeFlags: folder.excludeFlags,
            excludeRoomIDs: folder.excludeRoomIDs
        )
    }
}

struct ChatFolderDraftBody: Encodable, Sendable {
    let draft: ChatFolderDraft
    /// 编辑请求：`emoji` 为空时显式发 `null`（清除图标）。
    let clearsMissingEmoji: Bool

    private enum CodingKeys: String, CodingKey {
        case name
        case emoji
        case includeTypes = "include_types"
        case includeRoomIDs = "include_room_ids"
        case excludeFlags = "exclude_flags"
        case excludeRoomIDs = "exclude_room_ids"
    }

    func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(draft.name.trimmingCharacters(in: .whitespacesAndNewlines), forKey: .name)
        let emoji = draft.emoji?.trimmingCharacters(in: .whitespacesAndNewlines)
        if let emoji, !emoji.isEmpty {
            try c.encode(emoji, forKey: .emoji)
        } else if clearsMissingEmoji {
            try c.encodeNil(forKey: .emoji)
        }
        try c.encode(draft.includeTypes.rawValue, forKey: .includeTypes)
        try c.encode(draft.includeRoomIDs, forKey: .includeRoomIDs)
        try c.encode(draft.excludeFlags.rawValue, forKey: .excludeFlags)
        try c.encode(draft.excludeRoomIDs, forKey: .excludeRoomIDs)
    }
}

private struct ChatFolderOrderBody: Encodable, Sendable {
    let folderIDs: [String]
    private enum CodingKeys: String, CodingKey { case folderIDs = "folder_ids" }
}

/// `PUT /chat-folders/order` 的响应：全部未删除分组的新顺序。
public struct ChatFolderOrderResult: Decodable, Equatable, Sendable {
    public let folders: [ChatFolder]

    private enum CodingKeys: String, CodingKey { case folders }

    public init(folders: [ChatFolder]) { self.folders = folders }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        folders = container.decodeLossyArrayIfPresent(ChatFolder.self, forKey: .folders) ?? []
    }
}

public extension ChatV4Endpoint {
    static let createChatFolder = APIEndpoint(method: .post, path: "/chat-folders")

    static func updateChatFolder(id: String) -> APIEndpoint {
        APIEndpoint(method: .patch, path: "/chat-folders/\(id)")
    }

    static func deleteChatFolder(id: String) -> APIEndpoint {
        APIEndpoint(method: .delete, path: "/chat-folders/\(id)")
    }

    static let reorderChatFolders = APIEndpoint(method: .put, path: "/chat-folders/order")
}

/// 会话分组的增删改与排序（设置页“聊天分组”）。与 `ChatV4APIService` 分开，避免会话列表的测试替身都要实现。
public protocol ChatFolderManagementAPIService: Sendable {
    func createChatFolder(_ draft: ChatFolderDraft, token: String) async throws -> ChatFolder
    func updateChatFolder(id: String, draft: ChatFolderDraft, token: String) async throws -> ChatFolder
    /// 软删除，返回带 `deleted_at` 的分组（已删除的幂等返回原记录）。
    func deleteChatFolder(id: String, token: String) async throws -> ChatFolder
    func reorderChatFolders(ids: [String], token: String) async throws -> [ChatFolder]
}

extension ChatV4APIClient: ChatFolderManagementAPIService {
    public func createChatFolder(_ draft: ChatFolderDraft, token: String) async throws -> ChatFolder {
        try await apiClient.post(
            ChatV4Endpoint.createChatFolder,
            body: ChatFolderDraftBody(draft: draft, clearsMissingEmoji: false),
            bearerToken: token,
            as: ChatFolder.self
        )
    }

    public func updateChatFolder(id: String, draft: ChatFolderDraft, token: String) async throws -> ChatFolder {
        try await apiClient.patch(
            ChatV4Endpoint.updateChatFolder(id: id),
            body: ChatFolderDraftBody(draft: draft, clearsMissingEmoji: true),
            bearerToken: token,
            as: ChatFolder.self
        )
    }

    public func deleteChatFolder(id: String, token: String) async throws -> ChatFolder {
        try await apiClient.delete(ChatV4Endpoint.deleteChatFolder(id: id), bearerToken: token, as: ChatFolder.self)
    }

    public func reorderChatFolders(ids: [String], token: String) async throws -> [ChatFolder] {
        try await apiClient.put(
            ChatV4Endpoint.reorderChatFolders,
            body: ChatFolderOrderBody(folderIDs: ids),
            bearerToken: token,
            as: ChatFolderOrderResult.self
        ).folders
    }
}

public extension NetworkFailure {
    /// 分组数量已达上限（422，`code = 50001`）。
    static let chatFolderLimitCode = 50001

    var isChatFolderLimitReached: Bool { serverCode == Self.chatFolderLimitCode }

    /// 接口在当前服务端不存在（v3 服务端没有 v4 新路由）：404，或路径被旧路由的其它方法占用时的 405
    /// （如 v3 的 `/rooms/{room_id}` 没有 POST，`POST /rooms/read-all` 会得到 405）。
    var isMissingEndpoint: Bool { kind == .notFound || statusCode == 405 }
}

private extension KeyedDecodingContainer {
    /// 整数字段：接受数字或数字字符串，缺失或类型不对返回 nil。
    func v4Int(forKey key: Key) -> Int? {
        if let value = try? decodeIfPresent(Int.self, forKey: key) { return value }
        if let value = try? decodeIfPresent(Double.self, forKey: key) { return Int(value) }
        if let value = try? decodeIfPresent(String.self, forKey: key) { return Int(value) }
        return nil
    }

    /// RFC 3339 时间（带或不带小数秒）；缺失、空串或无法解析返回 nil。
    func v4Date(forKey key: Key) -> Date? {
        guard let text = (try? decodeIfPresent(String.self, forKey: key)) ?? nil, !text.isEmpty else { return nil }
        let fractional = ISO8601DateFormatter()
        fractional.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        if let date = fractional.date(from: text) { return date }
        let plain = ISO8601DateFormatter()
        plain.formatOptions = [.withInternetDateTime]
        return plain.date(from: text)
    }
}
