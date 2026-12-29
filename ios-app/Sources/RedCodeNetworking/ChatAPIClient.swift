import Foundation
import RedCodeCore

public protocol ChatAPIService: Sendable {
    func fetchChats(token: String) async throws -> [ChatSummary]
    func loadMessages(
        roomID: String,
        token: String,
        limit: Int,
        beforeID: String?,
        sinceID: String?
    ) async throws -> [ChatMessage]
    func sendTextMessage(
        roomID: String,
        content: String,
        quotedMessageID: String?,
        token: String
    ) async throws -> ChatMessage
    func sendRichMessage(
        roomID: String,
        content: String?,
        parts: [OutgoingMessagePart],
        quotedMessageID: String?,
        token: String
    ) async throws -> ChatMessage
    /// 带 `idempotency_key` 的明文发送（016 P4）：同一条待发消息的所有重试传同一个键，
    /// 服务端对重复请求返回首次落库的消息（同一 `id`）。
    func sendTextMessage(
        roomID: String,
        content: String,
        quotedMessageID: String?,
        idempotencyKey: String?,
        token: String
    ) async throws -> ChatMessage
    func sendRichMessage(
        roomID: String,
        content: String?,
        parts: [OutgoingMessagePart],
        quotedMessageID: String?,
        idempotencyKey: String?,
        token: String
    ) async throws -> ChatMessage
    /// 发送前翻译（`original_text`）：`content` 是译文，`originalText` 是发送人输入的原文，服务端只回给发送人本人。
    func sendTextMessage(
        roomID: String,
        content: String,
        quotedMessageID: String?,
        idempotencyKey: String?,
        originalText: String?,
        token: String
    ) async throws -> ChatMessage
    func sendRichMessage(
        roomID: String,
        content: String?,
        parts: [OutgoingMessagePart],
        quotedMessageID: String?,
        idempotencyKey: String?,
        originalText: String?,
        token: String
    ) async throws -> ChatMessage
    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws
    func deleteChat(roomID: String, token: String) async throws
    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage
    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws
    /// `GET /rooms/{id}/pinned-messages`：最近置顶在前；旧服务端没有该路由时返回 404（`.notFound`）。
    func fetchPinnedMessages(roomID: String, token: String) async throws -> [ChatMessage]
    /// `GET /rooms/{id}/messages?around_id=`：目标消息及前后上下文，按时间升序返回；目标不可见/已删除为 404。
    func loadMessagesAround(roomID: String, messageID: String, limit: Int, token: String) async throws -> [ChatMessage]
    func addMessageReaction(
        roomID: String,
        messageID: String,
        reactionKey: String,
        token: String
    ) async throws -> [MessageReactionSummary]
    func removeMessageReaction(
        roomID: String,
        messageID: String,
        reactionKey: String,
        token: String
    ) async throws -> [MessageReactionSummary]
    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary]
    /// 017：`GET /rooms/{id}/messages/sync?after_seq=&limit=`，按序号增量同步；旧服务端没有该接口（404、无业务错误码）。
    func syncMessages(roomID: String, afterSeq: Int64, limit: Int, token: String) async throws -> ChatMessageSyncPage
    func searchMessages(
        query: String,
        roomID: String?,
        messageType: ChatMessageType?,
        limit: Int,
        offset: Int,
        token: String
    ) async throws -> ChatMessageSearchResponse
}

public extension ChatAPIService {
    /// 未实现 `original_text` 的实现（测试替身等）退回不带原文的版本。
    func sendTextMessage(
        roomID: String,
        content: String,
        quotedMessageID: String?,
        idempotencyKey: String?,
        originalText: String?,
        token: String
    ) async throws -> ChatMessage {
        try await sendTextMessage(
            roomID: roomID, content: content, quotedMessageID: quotedMessageID, idempotencyKey: idempotencyKey, token: token
        )
    }

    func sendRichMessage(
        roomID: String,
        content: String?,
        parts: [OutgoingMessagePart],
        quotedMessageID: String?,
        idempotencyKey: String?,
        originalText: String?,
        token: String
    ) async throws -> ChatMessage {
        try await sendRichMessage(
            roomID: roomID, content: content, parts: parts, quotedMessageID: quotedMessageID,
            idempotencyKey: idempotencyKey, token: token
        )
    }

    /// 未实现幂等版本的实现（测试替身等）退回旧接口，不带键。
    func sendTextMessage(
        roomID: String,
        content: String,
        quotedMessageID: String?,
        idempotencyKey: String?,
        token: String
    ) async throws -> ChatMessage {
        try await sendTextMessage(roomID: roomID, content: content, quotedMessageID: quotedMessageID, token: token)
    }

    func sendRichMessage(
        roomID: String,
        content: String?,
        parts: [OutgoingMessagePart],
        quotedMessageID: String?,
        idempotencyKey: String?,
        token: String
    ) async throws -> ChatMessage {
        try await sendRichMessage(roomID: roomID, content: content, parts: parts, quotedMessageID: quotedMessageID, token: token)
    }

    func sendRichMessage(
        roomID: String,
        content: String?,
        parts: [OutgoingMessagePart],
        quotedMessageID: String?,
        token: String
    ) async throws -> ChatMessage {
        if parts.isEmpty, let content {
            return try await sendTextMessage(
                roomID: roomID,
                content: content,
                quotedMessageID: quotedMessageID,
                token: token
            )
        }
        throw NetworkFailure(kind: .invalidResponse, message: "当前 ChatAPIService 未实现富媒体消息发送")
    }

    func fetchPinnedMessages(roomID: String, token: String) async throws -> [ChatMessage] {
        throw NetworkFailure(kind: .notFound, message: "当前 ChatAPIService 未实现置顶消息列表", statusCode: 404)
    }

    func loadMessagesAround(roomID: String, messageID: String, limit: Int, token: String) async throws -> [ChatMessage] {
        throw NetworkFailure(kind: .invalidResponse, message: "当前 ChatAPIService 未实现按消息取上下文")
    }

    /// 未实现序号同步的实现（测试替身等）视同旧服务端：404、无业务错误码，调用方回退旧逻辑。
    func syncMessages(roomID: String, afterSeq: Int64, limit: Int, token: String) async throws -> ChatMessageSyncPage {
        throw NetworkFailure(kind: .notFound, message: "当前 ChatAPIService 未实现按序号同步", statusCode: 404)
    }

    func searchMessages(
        query: String,
        roomID: String? = nil,
        messageType: ChatMessageType? = nil,
        limit: Int = 50,
        offset: Int = 0,
        token: String
    ) async throws -> ChatMessageSearchResponse {
        throw NetworkFailure(kind: .invalidResponse, message: "当前 ChatAPIService 未实现消息搜索")
    }
}

public struct ChatAPIClient: ChatAPIService {
    private let apiClient: APIClient

    public init(apiClient: APIClient) {
        self.apiClient = apiClient
    }

    public init(environment: RedCodeEnvironment) {
        self.apiClient = APIClient(environment: environment)
    }

    public func fetchChats(token: String) async throws -> [ChatSummary] {
        try await apiClient.get(ChatAPIEndpoint.chats, bearerToken: token, as: LossyDecodableArray<ChatSummary>.self)
            .elements
            .sortedForChatList()
    }

    public func loadMessages(
        roomID: String,
        token: String,
        limit: Int = 50,
        beforeID: String? = nil,
        sinceID: String? = nil
    ) async throws -> [ChatMessage] {
        try await apiClient.get(
            ChatAPIEndpoint.messages(
                roomID: roomID,
                limit: limit,
                beforeID: beforeID,
                sinceID: sinceID
            ),
            bearerToken: token,
            as: LossyDecodableArray<ChatMessage>.self
        )
        .elements
        .roomOrdered()
    }

    public func syncMessages(roomID: String, afterSeq: Int64, limit: Int, token: String) async throws -> ChatMessageSyncPage {
        try await apiClient.get(
            ChatAPIEndpoint.syncMessages(roomID: roomID, afterSeq: afterSeq, limit: limit),
            bearerToken: token,
            as: ChatMessageSyncPage.self
        )
    }

    public func sendTextMessage(
        roomID: String,
        content: String,
        quotedMessageID: String? = nil,
        token: String
    ) async throws -> ChatMessage {
        try await sendTextMessage(roomID: roomID, content: content, quotedMessageID: quotedMessageID, idempotencyKey: nil, token: token)
    }

    public func sendTextMessage(
        roomID: String,
        content: String,
        quotedMessageID: String?,
        idempotencyKey: String?,
        token: String
    ) async throws -> ChatMessage {
        try await sendTextMessage(
            roomID: roomID, content: content, quotedMessageID: quotedMessageID,
            idempotencyKey: idempotencyKey, originalText: nil, token: token
        )
    }

    public func sendTextMessage(
        roomID: String,
        content: String,
        quotedMessageID: String?,
        idempotencyKey: String?,
        originalText: String?,
        token: String
    ) async throws -> ChatMessage {
        let request = SendTextMessageRequest(
            content: content, quotedMessageID: quotedMessageID, idempotencyKey: idempotencyKey, originalText: originalText
        )
        let response = try await apiClient.post(
            ChatAPIEndpoint.sendMessage(roomID: roomID),
            body: request,
            bearerToken: token,
            as: SendMessageResponse.self
        )
        return response.message
    }

    public func sendRichMessage(
        roomID: String,
        content: String? = nil,
        parts: [OutgoingMessagePart],
        quotedMessageID: String? = nil,
        token: String
    ) async throws -> ChatMessage {
        try await sendRichMessage(
            roomID: roomID, content: content, parts: parts, quotedMessageID: quotedMessageID, idempotencyKey: nil, token: token
        )
    }

    public func sendRichMessage(
        roomID: String,
        content: String?,
        parts: [OutgoingMessagePart],
        quotedMessageID: String?,
        idempotencyKey: String?,
        token: String
    ) async throws -> ChatMessage {
        try await sendRichMessage(
            roomID: roomID, content: content, parts: parts, quotedMessageID: quotedMessageID,
            idempotencyKey: idempotencyKey, originalText: nil, token: token
        )
    }

    public func sendRichMessage(
        roomID: String,
        content: String?,
        parts: [OutgoingMessagePart],
        quotedMessageID: String?,
        idempotencyKey: String?,
        originalText: String?,
        token: String
    ) async throws -> ChatMessage {
        let request = SendRichMessageRequest(
            content: content,
            parts: parts,
            quotedMessageID: quotedMessageID,
            idempotencyKey: idempotencyKey,
            originalText: originalText
        )
        let response = try await apiClient.post(
            ChatAPIEndpoint.sendMessage(roomID: roomID),
            body: request,
            bearerToken: token,
            as: SendMessageResponse.self
        )
        return response.message
    }

    public func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {
        try await apiClient.postNoResponse(
            ChatAPIEndpoint.markMessagesRead(roomID: roomID),
            body: MarkMessageReadRequest(messageID: messageID),
            bearerToken: token
        )
    }

    public func deleteChat(roomID: String, token: String) async throws {
        try await apiClient.deleteNoResponse(
            ChatAPIEndpoint.deleteChat(roomID: roomID),
            bearerToken: token
        )
    }

    public func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage {
        try await apiClient.delete(
            ChatAPIEndpoint.deleteMessage(roomID: roomID, messageID: messageID),
            bearerToken: token,
            as: ChatMessage.self
        )
    }

    public func setMessagePinned(
        roomID: String,
        messageID: String,
        pinned: Bool,
        token: String
    ) async throws {
        if pinned {
            try await apiClient.postNoResponse(
                ChatAPIEndpoint.pinMessage(roomID: roomID, messageID: messageID),
                bearerToken: token
            )
        } else {
            try await apiClient.deleteNoResponse(
                ChatAPIEndpoint.unpinMessage(roomID: roomID, messageID: messageID),
                bearerToken: token
            )
        }
    }

    public func fetchPinnedMessages(roomID: String, token: String) async throws -> [ChatMessage] {
        try await apiClient.get(
            ChatAPIEndpoint.pinnedMessages(roomID: roomID),
            bearerToken: token,
            as: LossyDecodableArray<ChatMessage>.self
        )
        .elements
    }

    public func loadMessagesAround(
        roomID: String,
        messageID: String,
        limit: Int = 50,
        token: String
    ) async throws -> [ChatMessage] {
        try await apiClient.get(
            ChatAPIEndpoint.messages(roomID: roomID, limit: limit, aroundID: messageID),
            bearerToken: token,
            as: LossyDecodableArray<ChatMessage>.self
        )
        .elements
        .roomOrdered()
    }

    public func addMessageReaction(
        roomID: String,
        messageID: String,
        reactionKey: String,
        token: String
    ) async throws -> [MessageReactionSummary] {
        let response = try await apiClient.post(
            ChatAPIEndpoint.addMessageReaction(roomID: roomID, messageID: messageID),
            body: MessageReactionRequest(reactionKey: reactionKey),
            bearerToken: token,
            as: MessageReactionResponse.self
        )
        return response.summaries
    }

    public func removeMessageReaction(
        roomID: String,
        messageID: String,
        reactionKey: String,
        token: String
    ) async throws -> [MessageReactionSummary] {
        let response = try await apiClient.delete(
            ChatAPIEndpoint.removeMessageReaction(
                roomID: roomID,
                messageID: messageID,
                reactionKey: reactionKey
            ),
            bearerToken: token,
            as: MessageReactionResponse.self
        )
        return response.summaries
    }

    public func fetchMessageReactions(
        roomID: String,
        messageID: String,
        token: String
    ) async throws -> [MessageReactionSummary] {
        let response = try await apiClient.get(
            ChatAPIEndpoint.messageReactions(roomID: roomID, messageID: messageID),
            bearerToken: token,
            as: MessageReactionResponse.self
        )
        return response.summaries
    }

    public func searchMessages(
        query: String,
        roomID: String? = nil,
        messageType: ChatMessageType? = nil,
        limit: Int = 50,
        offset: Int = 0,
        token: String
    ) async throws -> ChatMessageSearchResponse {
        let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else {
            return ChatMessageSearchResponse(
                results: [],
                stats: ChatMessageSearchStats(totalResults: 0, searchTimeMilliseconds: 0, query: ""),
                hasMore: false
            )
        }
        return try await apiClient.get(
            ChatAPIEndpoint.searchMessages(
                query: trimmed,
                roomID: roomID,
                messageType: messageType,
                limit: limit,
                offset: offset
            ),
            bearerToken: token,
            as: ChatMessageSearchResponse.self
        )
    }
}

public struct SendTextMessageRequest: Encodable, Equatable, Sendable {
    public let content: String
    public let quotedMessageID: String?
    /// 016 P4：可选幂等键；nil 时不编码该字段（与旧请求体一致）。
    public let idempotencyKey: String?
    /// 发送前翻译时发送人的原文（`original_text`）；trim 后为空时不编码。
    public let originalText: String?

    public init(
        content: String, quotedMessageID: String? = nil, idempotencyKey: String? = nil, originalText: String? = nil
    ) {
        self.content = content.trimmingCharacters(in: .whitespacesAndNewlines)
        self.quotedMessageID = quotedMessageID?.trimmingCharacters(in: .whitespacesAndNewlines).nilIfEmpty
        self.idempotencyKey = idempotencyKey?.trimmingCharacters(in: .whitespacesAndNewlines).nilIfEmpty
        self.originalText = originalText?.trimmingCharacters(in: .whitespacesAndNewlines).nilIfEmpty
    }

    private enum CodingKeys: String, CodingKey {
        case content
        case quotedMessageID = "quoted_message_id"
        case idempotencyKey = "idempotency_key"
        case originalText = "original_text"
    }
}

public struct SendRichMessageRequest: Encodable, Equatable, Sendable {
    public let content: String?
    public let parts: [OutgoingMessagePart]
    public let quotedMessageID: String?

    /// 016 P4：可选幂等键；nil 时不编码该字段。
    public let idempotencyKey: String?
    /// 发送前翻译时发送人的原文（`original_text`）；trim 后为空时不编码。
    public let originalText: String?

    public init(
        content: String? = nil,
        parts: [OutgoingMessagePart],
        quotedMessageID: String? = nil,
        idempotencyKey: String? = nil,
        originalText: String? = nil
    ) {
        self.originalText = originalText?.trimmingCharacters(in: .whitespacesAndNewlines).nilIfEmpty
        self.content = content?.trimmingCharacters(in: .whitespacesAndNewlines).nilIfEmpty
        self.parts = parts
        self.quotedMessageID = quotedMessageID?.trimmingCharacters(in: .whitespacesAndNewlines).nilIfEmpty
        self.idempotencyKey = idempotencyKey?.trimmingCharacters(in: .whitespacesAndNewlines).nilIfEmpty
    }

    private enum CodingKeys: String, CodingKey {
        case content
        case parts
        case quotedMessageID = "quoted_message_id"
        case idempotencyKey = "idempotency_key"
        case originalText = "original_text"
    }
}

public struct MarkMessageReadRequest: Encodable, Equatable, Sendable {
    public let messageID: String

    public init(messageID: String) {
        self.messageID = messageID
    }

    private enum CodingKeys: String, CodingKey {
        case messageID = "message_id"
    }
}

public struct MessageReactionRequest: Encodable, Equatable, Sendable {
    public let reactionKey: String

    public init(reactionKey: String) {
        self.reactionKey = reactionKey
    }

    private enum CodingKeys: String, CodingKey {
        case reactionKey = "reaction_key"
    }
}

private struct SendMessageResponse: Decodable, Sendable {
    let message: ChatMessage
}

private struct MessageReactionResponse: Decodable, Sendable {
    let summaries: [MessageReactionSummary]

    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        summaries = try container.decode(LossyDecodableArray<MessageReactionSummary>.self, forKey: .summaries).elements
    }

    private enum CodingKeys: String, CodingKey {
        case summaries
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

private extension String {
    var nilIfEmpty: String? {
        isEmpty ? nil : self
    }
}

public extension Array where Element == ChatMessage {
    /// 房间内显示顺序（017 D6）：有 `room_seq` 的消息之间按序号，其余按时间。
    func roomOrdered() -> [ChatMessage] {
        RoomSeqOrdering.sorted(self, timestamp: \.timestamp, id: \.id, seq: \.roomSeq)
    }
}
