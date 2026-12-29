import Foundation
import RedCodeCore

// 批次 B：消息编辑 / 转发 / 收藏 / 已读详情 / 全局搜索建议与热搜。
// 契约来自 api/src/routes.rs 与 Android `data/chat/ChatAPIEndpoint.kt`；不改动共享的 ChatAPIService 协议。

public enum ChatActionsEndpoint: Sendable {
    public static func editMessage(roomID: String, messageID: String) -> APIEndpoint {
        APIEndpoint(method: .patch, path: "/rooms/\(roomID)/messages/\(messageID)")
    }

    public static func forwardMessage(targetRoomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(targetRoomID)/messages/forward")
    }

    /// 015 FR-005：带 `meta=1` 时服务端返回 `{readers, restricted, …}` 对象（受限原因随响应体返回）；旧服务端忽略该参数仍回数组。
    public static func messageReads(roomID: String, messageID: String) -> APIEndpoint {
        APIEndpoint(
            method: .get,
            path: "/rooms/\(roomID)/messages/\(messageID)/reads",
            queryItems: [URLQueryItem(name: "meta", value: "1")]
        )
    }

    public static func favoriteMessage(roomID: String, messageID: String, favorite: Bool) -> APIEndpoint {
        APIEndpoint(
            method: favorite ? .post : .delete,
            path: "/rooms/\(roomID)/messages/\(messageID)/favorite"
        )
    }

    public static func favorites(limit: Int = 50, offset: Int = 0) -> APIEndpoint {
        APIEndpoint(
            method: .get,
            path: "/messages/favorites",
            queryItems: [
                URLQueryItem(name: "limit", value: String(min(max(limit, 1), 100))),
                URLQueryItem(name: "offset", value: String(max(offset, 0))),
            ]
        )
    }

    public static func searchSuggestions(prefix: String, limit: Int = 10) -> APIEndpoint {
        APIEndpoint(
            method: .get,
            path: "/messages/search/suggestions",
            queryItems: [
                URLQueryItem(name: "prefix", value: prefix.trimmingCharacters(in: .whitespacesAndNewlines)),
                URLQueryItem(name: "limit", value: String(min(max(limit, 1), 20))),
            ]
        )
    }

    public static let trendingKeywords = APIEndpoint(method: .get, path: "/messages/search/trending")
}

/// `GET /messages/favorites` 的条目（服务端 camelCase）。
public struct FavoriteMessage: Decodable, Equatable, Identifiable, Sendable {
    public var id: String { messageID }

    public let messageID: String
    public let roomID: String
    public let senderID: String
    public let content: String
    public let messageType: String
    public let messageCreatedAt: Date?
    public let favoritedAt: Date?

    public init(
        messageID: String,
        roomID: String,
        senderID: String = "",
        content: String = "",
        messageType: String = "text",
        messageCreatedAt: Date? = nil,
        favoritedAt: Date? = nil
    ) {
        self.messageID = messageID
        self.roomID = roomID
        self.senderID = senderID
        self.content = content
        self.messageType = messageType
        self.messageCreatedAt = messageCreatedAt
        self.favoritedAt = favoritedAt
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        messageID = try container.decode(String.self, forKey: .messageID)
        roomID = try container.decode(String.self, forKey: .roomID)
        senderID = try container.decodeIfPresent(String.self, forKey: .senderID) ?? ""
        content = try container.decodeIfPresent(String.self, forKey: .content) ?? ""
        messageType = try container.decodeIfPresent(String.self, forKey: .messageType) ?? "text"
        messageCreatedAt = FavoriteMessage.date(container, .messageCreatedAt)
        favoritedAt = FavoriteMessage.date(container, .favoritedAt)
    }

    private static func date(_ container: KeyedDecodingContainer<CodingKeys>, _ key: CodingKeys) -> Date? {
        guard let text = try? container.decodeIfPresent(String.self, forKey: key) else { return nil }
        return ChatActionsDateParser.parse(text)
    }

    private enum CodingKeys: String, CodingKey {
        case messageID = "messageId"
        case roomID = "roomId"
        case senderID = "senderId"
        case content
        case messageType
        case messageCreatedAt
        case favoritedAt
    }
}

struct FavoriteMessagesResponse: Decodable, Sendable {
    let items: [FavoriteMessage]
}

/// `GET /rooms/{id}/messages/{mid}/reads` 的条目。
public struct MessageReadInfo: Decodable, Equatable, Identifiable, Sendable {
    public var id: String { userID }

    public let userID: String
    public let username: String
    public let nickname: String?
    public let avatarURL: String?
    public let readAt: Date?
    /// 015 FR-005：`true` 表示该读者只由已读水位覆盖、`read_at` 是近似值（界面不显示具体时间）。
    public let readAtApproximate: Bool

    public init(
        userID: String,
        username: String,
        nickname: String? = nil,
        avatarURL: String? = nil,
        readAt: Date? = nil,
        readAtApproximate: Bool = false
    ) {
        self.userID = userID
        self.username = username
        self.nickname = nickname
        self.avatarURL = avatarURL
        self.readAt = readAt
        self.readAtApproximate = readAtApproximate
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        userID = try container.decode(String.self, forKey: .userID)
        username = try container.decodeIfPresent(String.self, forKey: .username) ?? ""
        nickname = try container.decodeIfPresent(String.self, forKey: .nickname)
        avatarURL = try container.decodeIfPresent(String.self, forKey: .avatarURL)
        readAt = (try? container.decodeIfPresent(String.self, forKey: .readAt)).flatMap(ChatActionsDateParser.parse)
        readAtApproximate = (try? container.decodeIfPresent(Bool.self, forKey: .readAtApproximate)) ?? false
    }

    /// 可显示的已读时间：近似值不显示具体时间（015 FR-013）。
    public var displayReadAt: Date? { readAtApproximate ? nil : readAt }

    public var displayName: String {
        if let nickname = nickname?.trimmingCharacters(in: .whitespacesAndNewlines), !nickname.isEmpty {
            return nickname
        }
        return username.isEmpty ? userID : username
    }

    private enum CodingKeys: String, CodingKey {
        case userID = "user_id"
        case username
        case nickname
        case avatarURL = "avatar_url"
        case readAt = "read_at"
        case readAtApproximate = "read_at_approximate"
    }
}

/// `GET /rooms/{id}/messages/{mid}/reads?meta=1` 的结果（015 FR-005）。兼容旧服务端的数组响应（视为不受限）。
/// 受限（`restricted == true`）时 `readers` 为空，原因可能是 `group_too_large`、`message_too_old`、`not_sender`
/// 或以后新增的值；界面一律按“不可查看”处理，不能把空名单当作“无人已读”。
public struct MessageReadList: Decodable, Equatable, Sendable {
    public static let reasonGroupTooLarge = "group_too_large"
    public static let reasonMessageTooOld = "message_too_old"
    public static let reasonNotSender = "not_sender"

    public let readers: [MessageReadInfo]
    public let restricted: Bool
    public let restrictedReason: String?
    public let memberLimit: Int?
    public let expireSeconds: Int?

    public init(
        readers: [MessageReadInfo],
        restricted: Bool = false,
        restrictedReason: String? = nil,
        memberLimit: Int? = nil,
        expireSeconds: Int? = nil
    ) {
        self.readers = readers
        self.restricted = restricted
        self.restrictedReason = restrictedReason
        self.memberLimit = memberLimit
        self.expireSeconds = expireSeconds
    }

    public static func restrictedList(_ reason: String?, memberLimit: Int? = nil, expireSeconds: Int? = nil) -> MessageReadList {
        MessageReadList(readers: [], restricted: true, restrictedReason: reason, memberLimit: memberLimit, expireSeconds: expireSeconds)
    }

    public init(from decoder: Decoder) throws {
        if let array = try? decoder.singleValueContainer().decode([MessageReadInfo].self) {
            self.init(readers: array)
            return
        }
        let container = try decoder.container(keyedBy: CodingKeys.self)
        let readers = try container.decodeIfPresent([MessageReadInfo].self, forKey: .readers) ?? []
        let reason = (try? container.decodeIfPresent(String.self, forKey: .restrictedReason)) ?? nil
        // `restricted` 缺失但带了原因时也按受限处理（保守：不把空名单显示成“无人已读”）。
        let restricted = (try? container.decodeIfPresent(Bool.self, forKey: .restricted)) ?? (reason != nil)
        self.init(
            readers: restricted ? [] : readers,
            restricted: restricted,
            restrictedReason: reason,
            memberLimit: (try? container.decodeIfPresent(Int.self, forKey: .memberLimit)) ?? nil,
            expireSeconds: (try? container.decodeIfPresent(Int.self, forKey: .expireSeconds)) ?? nil
        )
    }

    private enum CodingKeys: String, CodingKey {
        case readers
        case restricted
        case restrictedReason = "restricted_reason"
        case memberLimit = "member_limit"
        case expireSeconds = "expire_seconds"
    }
}

public struct TrendingKeyword: Decodable, Equatable, Identifiable, Sendable {
    public var id: String { keyword }

    public let keyword: String
    public let frequency: Int

    public init(keyword: String, frequency: Int = 0) {
        self.keyword = keyword
        self.frequency = frequency
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        keyword = try container.decode(String.self, forKey: .keyword)
        frequency = (try? container.decodeIfPresent(Int.self, forKey: .frequency)) ?? 0
    }

    private enum CodingKeys: String, CodingKey {
        case keyword
        case frequency
    }
}

enum ChatActionsDateParser {
    static func parse(_ text: String) -> Date? {
        let withFraction = ISO8601DateFormatter()
        withFraction.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        if let date = withFraction.date(from: text) { return date }
        let plain = ISO8601DateFormatter()
        plain.formatOptions = [.withInternetDateTime]
        return plain.date(from: text)
    }
}

public struct EditMessageRequest: Encodable, Equatable, Sendable {
    public let content: String
    /// 发送前翻译的新原文（`original_text`）。服务端“没带则清空”，所以编辑已翻译的消息必须每次重新带上；trim 后为空时不编码。
    public let originalText: String?

    public init(content: String, originalText: String? = nil) {
        self.content = content.trimmingCharacters(in: .whitespacesAndNewlines)
        let trimmed = originalText?.trimmingCharacters(in: .whitespacesAndNewlines)
        self.originalText = trimmed?.isEmpty == false ? trimmed : nil
    }

    private enum CodingKeys: String, CodingKey {
        case content
        case originalText = "original_text"
    }
}

public struct ForwardMessageRequest: Encodable, Equatable, Sendable {
    public let originalMessageID: String
    /// 幂等键（018 T036）：同一次转发重试时复用，服务端返回同一条转发消息；nil 时不发送该字段。
    public let idempotencyKey: String?

    public init(originalMessageID: String, idempotencyKey: String? = nil) {
        self.originalMessageID = originalMessageID
        self.idempotencyKey = idempotencyKey
    }

    private enum CodingKeys: String, CodingKey {
        case originalMessageID = "original_message_id"
        case idempotencyKey = "idempotency_key"
    }
}

private struct ForwardMessageResponse: Decodable, Sendable {
    let message: ChatMessage
}

public protocol ChatActionsAPIService: Sendable {
    func editMessage(roomID: String, messageID: String, content: String, token: String) async throws -> ChatMessage
    /// 发送前翻译的编辑：`content` 是译文，`originalText` 是新原文（没带则服务端清空原文）。
    func editMessage(roomID: String, messageID: String, content: String, originalText: String?, token: String) async throws -> ChatMessage
    func forwardMessage(targetRoomID: String, originalMessageID: String, token: String) async throws -> ChatMessage
    /// 带幂等键的转发（018 T036，Flutter `message_repository.dart`）：重试复用同一个键时服务端返回同一条转发消息。
    func forwardMessage(targetRoomID: String, originalMessageID: String, idempotencyKey: String?, token: String) async throws -> ChatMessage
    func fetchMessageReads(roomID: String, messageID: String, token: String) async throws -> [MessageReadInfo]
    /// 015 FR-005：带限制信息的已读名单。默认实现包装 [`fetchMessageReads`]（不受限），真实客户端请求 `?meta=1`。
    func fetchMessageReadList(roomID: String, messageID: String, token: String) async throws -> MessageReadList
    func setMessageFavorite(roomID: String, messageID: String, favorite: Bool, token: String) async throws
    func fetchFavorites(limit: Int, offset: Int, token: String) async throws -> [FavoriteMessage]
    func searchSuggestions(prefix: String, token: String) async throws -> [String]
    func fetchTrendingKeywords(token: String) async throws -> [TrendingKeyword]
}

public extension ChatActionsAPIService {
    /// 默认实现（测试替身 / 旧实现）：退回不带原文的编辑。
    func editMessage(roomID: String, messageID: String, content: String, originalText: String?, token: String) async throws -> ChatMessage {
        try await editMessage(roomID: roomID, messageID: messageID, content: content, token: token)
    }

    /// 默认实现（测试替身 / 旧实现）：退回不带幂等键的转发。
    func forwardMessage(targetRoomID: String, originalMessageID: String, idempotencyKey: String?, token: String) async throws -> ChatMessage {
        try await forwardMessage(targetRoomID: targetRoomID, originalMessageID: originalMessageID, token: token)
    }

    func fetchMessageReadList(roomID: String, messageID: String, token: String) async throws -> MessageReadList {
        MessageReadList(readers: try await fetchMessageReads(roomID: roomID, messageID: messageID, token: token))
    }
}

public struct ChatActionsAPIClient: ChatActionsAPIService {
    private let apiClient: APIClient

    public init(apiClient: APIClient) {
        self.apiClient = apiClient
    }

    public init(environment: RedCodeEnvironment) {
        self.apiClient = APIClient(environment: environment)
    }

    public func editMessage(roomID: String, messageID: String, content: String, token: String) async throws -> ChatMessage {
        try await editMessage(roomID: roomID, messageID: messageID, content: content, originalText: nil, token: token)
    }

    public func editMessage(
        roomID: String, messageID: String, content: String, originalText: String?, token: String
    ) async throws -> ChatMessage {
        try await apiClient.patch(
            ChatActionsEndpoint.editMessage(roomID: roomID, messageID: messageID),
            body: EditMessageRequest(content: content, originalText: originalText),
            bearerToken: token,
            as: ChatMessage.self
        )
    }

    public func forwardMessage(targetRoomID: String, originalMessageID: String, token: String) async throws -> ChatMessage {
        try await forwardMessage(targetRoomID: targetRoomID, originalMessageID: originalMessageID, idempotencyKey: nil, token: token)
    }

    public func forwardMessage(
        targetRoomID: String, originalMessageID: String, idempotencyKey: String?, token: String
    ) async throws -> ChatMessage {
        try await apiClient.post(
            ChatActionsEndpoint.forwardMessage(targetRoomID: targetRoomID),
            body: ForwardMessageRequest(originalMessageID: originalMessageID, idempotencyKey: idempotencyKey),
            bearerToken: token,
            as: ForwardMessageResponse.self
        ).message
    }

    public func fetchMessageReads(roomID: String, messageID: String, token: String) async throws -> [MessageReadInfo] {
        try await fetchMessageReadList(roomID: roomID, messageID: messageID, token: token).readers
    }

    public func fetchMessageReadList(roomID: String, messageID: String, token: String) async throws -> MessageReadList {
        try await apiClient.get(
            ChatActionsEndpoint.messageReads(roomID: roomID, messageID: messageID),
            bearerToken: token,
            as: MessageReadList.self
        )
    }

    public func setMessageFavorite(roomID: String, messageID: String, favorite: Bool, token: String) async throws {
        let endpoint = ChatActionsEndpoint.favoriteMessage(roomID: roomID, messageID: messageID, favorite: favorite)
        if favorite {
            try await apiClient.postNoResponse(endpoint, bearerToken: token)
        } else {
            try await apiClient.deleteNoResponse(endpoint, bearerToken: token)
        }
    }

    public func fetchFavorites(limit: Int = 50, offset: Int = 0, token: String) async throws -> [FavoriteMessage] {
        try await apiClient.get(
            ChatActionsEndpoint.favorites(limit: limit, offset: offset),
            bearerToken: token,
            as: FavoriteMessagesResponse.self
        ).items
    }

    public func searchSuggestions(prefix: String, token: String) async throws -> [String] {
        try await apiClient.get(
            ChatActionsEndpoint.searchSuggestions(prefix: prefix),
            bearerToken: token,
            as: [String].self
        )
    }

    public func fetchTrendingKeywords(token: String) async throws -> [TrendingKeyword] {
        try await apiClient.get(ChatActionsEndpoint.trendingKeywords, bearerToken: token, as: [TrendingKeyword].self)
    }
}
