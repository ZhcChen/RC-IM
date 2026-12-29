import Foundation

/// 会话类型。服务端新增、当前版本不认识的取值落在 `.unknown(原始值)`，不再冒充私聊（FR-050）。
public enum ChatType: Codable, Hashable, Sendable {
    case privateChat
    case group
    case favorite
    /// 当前版本不认识的会话类型，保留服务端原始取值；不走私聊（E2EE/好友）与群管理逻辑。
    case unknown(String)

    /// 服务端字符串 -> 会话类型；`public` 视为群聊（与旧行为一致），其余未知值保留为 `.unknown`。
    public init(rawValue: String) {
        switch rawValue.trimmingCharacters(in: .whitespacesAndNewlines).lowercased() {
        case "private":
            self = .privateChat
        case "group", "public":
            self = .group
        case "favorite":
            self = .favorite
        default:
            self = .unknown(rawValue)
        }
    }

    public var rawValue: String {
        switch self {
        case .privateChat: "private"
        case .group: "group"
        case .favorite: "favorite"
        case .unknown(let raw): raw
        }
    }

    public var isKnown: Bool {
        if case .unknown = self { return false }
        return true
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.singleValueContainer()
        if let value = try? container.decode(String.self) {
            self.init(rawValue: value)
        } else {
            self = .unknown("")
        }
    }

    public func encode(to encoder: Encoder) throws {
        var container = encoder.singleValueContainer()
        try container.encode(rawValue)
    }
}

/// 消息/分片类型。服务端新增、当前版本不认识的取值落在 `.unknown(原始值)`，
/// 展示层按“当前版本不支持此消息”处理（FR-050），原始值原样保存（FR-051）。
public enum ChatMessageType: Codable, Hashable, Sendable {
    case text
    case image
    case audio
    case video
    case file
    case system
    case mixed
    /// 当前版本不认识的类型，保留服务端原始取值（缺失 `part_type` 时为空串）。
    case unknown(String)

    /// 当前版本认识的全部类型。
    public static let knownCases: [ChatMessageType] = [.text, .image, .audio, .video, .file, .system, .mixed]

    /// 服务端字符串 -> 类型（大小写不敏感）；不认识的取值保留为 `.unknown(原始值)`。
    public init(rawValue: String) {
        let normalized = rawValue.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        self = Self.knownCases.first { $0.rawValue == normalized } ?? .unknown(rawValue)
    }

    /// 只接受当前版本认识的取值（如搜索筛选参数），否则返回 nil。
    public init?(knownRawValue: String) {
        let value = ChatMessageType(rawValue: knownRawValue)
        guard value.isKnown else { return nil }
        self = value
    }

    public var rawValue: String {
        switch self {
        case .text: "text"
        case .image: "image"
        case .audio: "audio"
        case .video: "video"
        case .file: "file"
        case .system: "system"
        case .mixed: "mixed"
        case .unknown(let raw): raw
        }
    }

    public var isKnown: Bool {
        if case .unknown = self { return false }
        return true
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.singleValueContainer()
        if let value = try? container.decode(String.self) {
            self.init(rawValue: value)
        } else {
            self = .unknown("")
        }
    }

    public func encode(to encoder: Encoder) throws {
        var container = encoder.singleValueContainer()
        try container.encode(rawValue)
    }
}

public enum ChatMessageStatus: String, Codable, Equatable, Sendable {
    case sending
    case sent
    case failed
    case deleted
    case read

    public init(from decoder: Decoder) throws {
        let container = try decoder.singleValueContainer()
        let rawValue = (try? container.decode(String.self))?.lowercased()
        self = ChatMessageStatus(rawValue: rawValue ?? "") ?? .sent
    }
}

public struct ChatMessageAttachment: Codable, Equatable, Sendable {
    public let key: String
    public let name: String?
    public let mimeType: String?
    public let size: Int64?
    public let width: Int?
    public let height: Int?
    public let durationMilliseconds: Int?
    public let thumbnailKey: String?

    public init(
        key: String,
        name: String? = nil,
        mimeType: String? = nil,
        size: Int64? = nil,
        width: Int? = nil,
        height: Int? = nil,
        durationMilliseconds: Int? = nil,
        thumbnailKey: String? = nil
    ) {
        self.key = key
        self.name = name
        self.mimeType = mimeType
        self.size = size
        self.width = width
        self.height = height
        self.durationMilliseconds = durationMilliseconds
        self.thumbnailKey = thumbnailKey
    }

    private enum CodingKeys: String, CodingKey {
        case key
        case name
        case mimeType = "mime"
        case size
        case width
        case height
        case durationMilliseconds = "duration_ms"
        case thumbnailKey = "thumbnail_key"
    }
}

public struct ChatMessagePart: Codable, Equatable, Sendable {
    public struct Extra: Codable, Equatable, Sendable {
        public let pollID: String?
        /// 贴纸消息的 image 部件（011 FR-020）。
        public let sticker: ChatStickerRef?
        /// 服务端按发送时的 `link_preview_token` 写入的链接预览快照（011 FR-022，只在 text 部件）。
        public let linkPreview: ChatLinkPreviewSnapshot?
        /// 服务端系统事件标记（如群公告 `group_announcement`），与 `action` / `actorID` 一起出现。
        public let systemEvent: String?
        public let action: String?
        public let actorID: String?

        public init(
            pollID: String?,
            sticker: ChatStickerRef? = nil,
            linkPreview: ChatLinkPreviewSnapshot? = nil,
            systemEvent: String? = nil,
            action: String? = nil,
            actorID: String? = nil
        ) {
            self.pollID = pollID
            self.sticker = sticker
            self.linkPreview = linkPreview
            self.systemEvent = systemEvent
            self.action = action
            self.actorID = actorID
        }

        enum CodingKeys: String, CodingKey {
            case pollID = "poll_id"
            case sticker
            case linkPreview = "link_preview"
            case systemEvent = "system_event"
            case action
            case actorID = "actor_id"
        }

        /// 逐字段宽松解码：extra 是开放对象，单个字段类型不符时不能让整条消息解码失败。
        public init(from decoder: Decoder) throws {
            let container = try decoder.container(keyedBy: CodingKeys.self)
            pollID = try? container.decodeIfPresent(String.self, forKey: .pollID)
            let sticker = try? container.decodeIfPresent(ChatStickerRef.self, forKey: .sticker)
            self.sticker = (sticker?.isValid ?? false) ? sticker : nil
            linkPreview = try? container.decodeIfPresent(ChatLinkPreviewSnapshot.self, forKey: .linkPreview)
            systemEvent = try? container.decodeIfPresent(String.self, forKey: .systemEvent)
            action = try? container.decodeIfPresent(String.self, forKey: .action)
            actorID = try? container.decodeIfPresent(String.self, forKey: .actorID)
        }

        public func encode(to encoder: Encoder) throws {
            var container = encoder.container(keyedBy: CodingKeys.self)
            try container.encodeIfPresent(pollID, forKey: .pollID)
            try container.encodeIfPresent(sticker, forKey: .sticker)
            try container.encodeIfPresent(linkPreview, forKey: .linkPreview)
            try container.encodeIfPresent(systemEvent, forKey: .systemEvent)
            try container.encodeIfPresent(action, forKey: .action)
            try container.encodeIfPresent(actorID, forKey: .actorID)
        }
    }
    public let extra: Extra?
    public let position: Int
    public let partType: ChatMessageType
    public let text: String?
    public let attachment: ChatMessageAttachment?

    /// 当前版本认识该分片类型（未知或缺失 `part_type` 的分片不渲染，按“不支持”占位）。
    public var isSupported: Bool { partType.isKnown }

    public init(
        position: Int,
        partType: ChatMessageType,
        text: String? = nil,
        attachment: ChatMessageAttachment? = nil,
        extra: Extra? = nil
    ) {
        self.extra = extra
        self.position = position
        self.partType = partType
        self.text = text
        self.attachment = attachment
    }

    /// 宽松解码：缺 `part_type` 视为不支持的分片；缺 `position` 用数组下标兜底；
    /// `attachment`/`extra`/`text` 结构不对时置空，不让整条消息失败。
    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        partType = (try? container.decodeIfPresent(ChatMessageType.self, forKey: .partType)) ?? .unknown("")
        if let decoded = try? container.decodeIfPresent(Int.self, forKey: .position) {
            position = decoded
        } else {
            position = decoder.codingPath.last?.intValue ?? 0
        }
        text = try? container.decodeIfPresent(String.self, forKey: .text)
        attachment = try? container.decodeIfPresent(ChatMessageAttachment.self, forKey: .attachment)
        extra = try? container.decodeIfPresent(Extra.self, forKey: .extra)
    }

    private enum CodingKeys: String, CodingKey {
        case extra
        case position
        case partType = "part_type"
        case text
        case attachment
    }
}

public struct ChatEncryptionMetadata: Decodable, Equatable, Sendable {
    public let protocolName: String
    public let version: Int
    public let epoch: UInt64
    public let senderDeviceID: String
    public let contentType: String
    public let controlMessageID: String?

    public init(
        protocolName: String,
        version: Int,
        epoch: UInt64,
        senderDeviceID: String,
        contentType: String,
        controlMessageID: String? = nil
    ) {
        self.protocolName = protocolName
        self.version = version
        self.epoch = epoch
        self.senderDeviceID = senderDeviceID
        self.contentType = contentType
        self.controlMessageID = controlMessageID
    }

    private enum CodingKeys: String, CodingKey {
        case protocolName = "protocol"
        case version
        case epoch
        case senderDeviceID = "sender_device_id"
        case contentType = "content_type"
        case controlMessageID = "control_message_id"
    }
}

public struct OutgoingMessagePart: Encodable, Equatable, Sendable {
    public let type: ChatMessageType
    public let text: String?
    public let key: String?
    public let name: String?
    public let mime: String?
    public let size: Int64?
    public let width: Int?
    public let height: Int?
    public let durationMilliseconds: Int?
    public let thumbnailKey: String?
    /// image 部件的贴纸标识（`extra.sticker`，011 FR-020）；旧服务端忽略该键、按普通图片保存。
    public var sticker: ChatStickerRef? = nil
    /// text 部件的链接预览 token（011 FR-022）；无效时服务端静默不带预览。
    public var linkPreviewToken: String? = nil

    public static func text(_ text: String, linkPreviewToken: String? = nil) -> OutgoingMessagePart {
        var part = OutgoingMessagePart(type: .text, text: text)
        part.linkPreviewToken = linkPreviewToken?.isEmpty == false ? linkPreviewToken : nil
        return part
    }

    /// 同一部件去掉贴纸标识（服务端拒绝贴纸校验时按普通图片重发）。
    public var withoutSticker: OutgoingMessagePart {
        var copy = self
        copy.sticker = nil
        return copy
    }

    public static func attachment(
        type: ChatMessageType,
        key: String,
        name: String? = nil,
        mime: String? = nil,
        size: Int64? = nil,
        width: Int? = nil,
        height: Int? = nil,
        durationMilliseconds: Int? = nil,
        thumbnailKey: String? = nil
    ) -> OutgoingMessagePart {
        OutgoingMessagePart(
            type: type,
            text: nil,
            key: key,
            name: name,
            mime: mime,
            size: size,
            width: width,
            height: height,
            durationMilliseconds: durationMilliseconds,
            thumbnailKey: thumbnailKey
        )
    }

    public init(
        type: ChatMessageType,
        text: String? = nil,
        key: String? = nil,
        name: String? = nil,
        mime: String? = nil,
        size: Int64? = nil,
        width: Int? = nil,
        height: Int? = nil,
        durationMilliseconds: Int? = nil,
        thumbnailKey: String? = nil
    ) {
        self.type = type
        self.text = text
        self.key = key
        self.name = name
        self.mime = mime
        self.size = size
        self.width = width
        self.height = height
        self.durationMilliseconds = durationMilliseconds
        self.thumbnailKey = thumbnailKey
    }

    public func encode(to encoder: Encoder) throws {
        var container = encoder.container(keyedBy: CodingKeys.self)
        try container.encode(type.rawValue, forKey: .type)
        if type == .text {
            try container.encodeIfPresent(text, forKey: .text)
            try container.encodeIfPresent(linkPreviewToken, forKey: .linkPreviewToken)
        } else {
            try container.encodeIfPresent(key, forKey: .key)
            try container.encodeIfPresent(name, forKey: .name)
            try container.encodeIfPresent(mime, forKey: .mime)
            try container.encodeIfPresent(size, forKey: .size)
            try container.encodeIfPresent(width, forKey: .width)
            try container.encodeIfPresent(height, forKey: .height)
            try container.encodeIfPresent(durationMilliseconds, forKey: .durationMilliseconds)
            try container.encodeIfPresent(thumbnailKey, forKey: .thumbnailKey)
            if type == .image, let sticker, sticker.isValid {
                try container.encode(["sticker": sticker], forKey: .extra)
            }
        }
    }

    private enum CodingKeys: String, CodingKey {
        case type
        case text
        case linkPreviewToken = "link_preview_token"
        case extra
        case key
        case name
        case mime
        case size
        case width
        case height
        case durationMilliseconds = "duration_ms"
        case thumbnailKey = "thumbnail_key"
    }
}

public struct MessageReactionSummary: Codable, Equatable, Identifiable, Sendable {
    public var id: String { reactionKey }

    public let reactionKey: String
    public let count: Int
    public let hasSelf: Bool

    public init(reactionKey: String, count: Int, hasSelf: Bool) {
        self.reactionKey = reactionKey
        self.count = count
        self.hasSelf = hasSelf
    }

    private enum CodingKeys: String, CodingKey {
        case reactionKey = "reaction_key"
        case count
        case hasSelf = "has_self"
    }
}

public struct ChatMessageQuote: Decodable, Equatable, Sendable {
    public let id: String
    public let roomID: String
    public let senderID: String
    public let senderName: String
    public let content: String
    public let messageType: ChatMessageType
    public let timestamp: Date?
    public let isDeleted: Bool
    public let parts: [ChatMessagePart]

    public init(
        id: String,
        roomID: String,
        senderID: String,
        senderName: String,
        content: String,
        messageType: ChatMessageType = .text,
        timestamp: Date? = nil,
        isDeleted: Bool = false,
        parts: [ChatMessagePart] = []
    ) {
        self.id = id
        self.roomID = roomID
        self.senderID = senderID
        self.senderName = senderName
        self.content = content
        self.messageType = messageType
        self.timestamp = timestamp
        self.isDeleted = isDeleted
        self.parts = parts
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decodeString(forKey: .id, fallbackKey: .messageID)
        roomID = try container.decodeString(forKey: .roomID)
        senderID = try container.decodeString(forKey: .senderID)
        let username = try container.decodeIfPresent(String.self, forKey: .senderUsername)
        let nickname = try container.decodeIfPresent(String.self, forKey: .senderNickname)
        senderName = (nickname ?? username ?? senderID)
        content = try container.decodeIfPresent(String.self, forKey: .content) ?? ""
        messageType = try container.decodeIfPresent(ChatMessageType.self, forKey: .messageType) ?? .text
        timestamp = container.decodeFlexibleDate(forKey: .createdAt, fallbackKey: .timestamp)
        isDeleted = try container.decodeIfPresent(Bool.self, forKey: .isDeleted) ?? false
        parts = container.decodeLossyArrayIfPresent(ChatMessagePart.self, forKey: .parts) ?? []
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case messageID = "message_id"
        case roomID = "room_id"
        case senderID = "sender_id"
        case senderUsername = "sender_username"
        case senderNickname = "sender_nickname"
        case content
        case messageType = "message_type"
        case createdAt = "created_at"
        case timestamp
        case isDeleted = "is_deleted"
        case parts
    }
}

public extension ChatMessageQuote {
    /// 被引用消息已删除时的引用快照：正文与分片清空、标为已删除（019 T044，与服务端口径一致）。
    var deletedPlaceholder: ChatMessageQuote {
        ChatMessageQuote(
            id: id, roomID: roomID, senderID: senderID, senderName: senderName, content: "",
            messageType: messageType, timestamp: timestamp, isDeleted: true, parts: []
        )
    }
}

/// 服务端返回的原始消息 JSON（FR-051），原样落本地库，以后升级可重新渲染。
public struct ChatMessageRawPayload: Equatable, Sendable {
    public let json: JSONValue

    public init(json: JSONValue) {
        self.json = json
    }

    /// 从 JSON 文本还原；文本不是合法 JSON 时返回 nil。
    public init?(jsonString: String) {
        guard let data = jsonString.data(using: .utf8),
              let json = try? JSONDecoder().decode(JSONValue.self, from: data) else {
            return nil
        }
        self.json = json
    }

    /// 稳定（键排序）的 JSON 文本。
    public var jsonString: String? {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.sortedKeys, .withoutEscapingSlashes]
        guard let data = try? encoder.encode(json) else { return nil }
        return String(data: data, encoding: .utf8)
    }
}

/// 原始 JSON 的存档盒：不参与 `ChatMessage` 的相等比较
/// （同一条消息经接口/WS/本地构造得到的副本应视为相等，原始 JSON 有无不影响界面状态）。
private struct ArchivedRawPayload: Equatable, Sendable {
    let value: ChatMessageRawPayload?

    static func == (lhs: ArchivedRawPayload, rhs: ArchivedRawPayload) -> Bool { true }
}

public struct ChatMessage: Decodable, Equatable, Identifiable, Sendable {
    public let id: String
    public let roomID: String
    public let senderID: String
    public let senderName: String
    public let content: String
    public let encryptedContent: String?
    public let encryptionMetadata: ChatEncryptionMetadata?
    /// 投票沿用 text 分片，兼容历史与 WebSocket JSON。
    public var pollID: String? { parts.compactMap { $0.extra?.pollID }.first }
    public let messageType: ChatMessageType
    public let status: ChatMessageStatus?
    public let timestamp: Date
    public let isDeleted: Bool
    /// 群主/管理员撤回他人消息（WebSocket `recalled_by_admin`，缺省 false）；仅在 isDeleted 时有意义。
    public let recalledByAdmin: Bool
    public let isPinned: Bool
    public let pinnedAt: Date?
    public let pinnedBy: String?
    public let quotedMessage: ChatMessageQuote?
    public let parts: [ChatMessagePart]
    public let attachments: [ChatMessageAttachment]
    public let reactions: [MessageReactionSummary]
    /// 服务端 `is_edited` / `edited_at`；编辑后由 `PATCH /rooms/{id}/messages/{mid}` 返回。
    public let isEdited: Bool
    public let editedAt: Date?
    /// 017：房间内单调序号（`room_seq`，从 1 开始）；旧服务端、本地待发消息与 017 之前缓存的消息为 nil。
    public let roomSeq: Int64?
    /// 019：删除原因、执行者与发送者是否已注销（服务端可选字段，旧服务端缺省）。
    public var meta: ChatMessageMeta
    /// 删除原因（`deleted_reason`，仅已删除消息有值）。
    public var deletedReason: ChatMessageDeletedReason? { meta.deletedReason }
    /// 发送前翻译时发送人自己的原文（`original_text`）：服务端只对发送人本人返回，WS 帧不带；对方的消息恒为 nil。
    public var originalText: String?
    /// 024：被 @ 的成员 ID（`mentioned_user_ids`，旧服务端缺省 []）。
    public var mentionedUserIDs: [String] { meta.mentionedUserIDs }
    /// 024：是否 @所有人（`mention_all`，旧服务端缺省 false）。
    public var mentionAll: Bool { meta.mentionAll }
    /// 024：这条消息是否 @ 了 `userID`：@所有人或点名，且发送者不是本人；已删除与系统消息不算。
    public func mentions(userID: String?) -> Bool {
        guard let userID, !userID.isEmpty, senderID != userID, !isDeleted, messageType != .system else { return false }
        return mentionAll || mentionedUserIDs.contains(userID)
    }
    /// 发送者已注销账号（`sender_account_deleted`）。
    public var senderAccountDeleted: Bool { meta.senderAccountDeleted }
    /// 解码时保留的服务端原始 JSON；本地构造的消息为 nil。
    public var rawPayload: ChatMessageRawPayload? { archivedRawPayload.value }
    private let archivedRawPayload: ArchivedRawPayload

    /// 用当前版本重新解码保存的服务端原始 JSON（升级后重新渲染旧版本不认识的内容）。
    public static func redecoded(from rawPayload: ChatMessageRawPayload) -> ChatMessage? {
        guard let data = try? JSONEncoder().encode(rawPayload.json) else { return nil }
        return try? JSONDecoder().decode(ChatMessage.self, from: data)
    }

    /// 含当前版本不认识的内容：消息类型未知，或存在未知/缺失类型的分片。
    public var hasUnsupportedContent: Bool {
        !messageType.isKnown || parts.contains { !$0.isSupported }
    }

    public init(
        id: String,
        roomID: String,
        senderID: String,
        senderName: String,
        content: String,
        encryptedContent: String? = nil,
        encryptionMetadata: ChatEncryptionMetadata? = nil,
        messageType: ChatMessageType = .text,
        status: ChatMessageStatus? = .sent,
        timestamp: Date,
        isDeleted: Bool = false,
        recalledByAdmin: Bool = false,
        isPinned: Bool = false,
        pinnedAt: Date? = nil,
        pinnedBy: String? = nil,
        quotedMessage: ChatMessageQuote? = nil,
        parts: [ChatMessagePart] = [],
        attachments: [ChatMessageAttachment] = [],
        reactions: [MessageReactionSummary] = [],
        isEdited: Bool = false,
        editedAt: Date? = nil,
        meta: ChatMessageMeta = ChatMessageMeta(),
        rawPayload: ChatMessageRawPayload? = nil,
        roomSeq: Int64? = nil,
        originalText: String? = nil
    ) {
        self.roomSeq = roomSeq
        self.originalText = originalText?.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty == false ? originalText : nil
        self.id = id
        self.roomID = roomID
        self.senderID = senderID
        self.senderName = senderName
        self.content = content
        self.encryptedContent = encryptedContent
        self.encryptionMetadata = encryptionMetadata
        self.messageType = messageType
        self.status = status
        self.timestamp = timestamp
        self.isDeleted = isDeleted
        self.recalledByAdmin = recalledByAdmin
        self.isPinned = isPinned
        self.pinnedAt = pinnedAt
        self.pinnedBy = pinnedBy
        self.quotedMessage = quotedMessage
        self.parts = parts
        self.attachments = attachments.isEmpty ? parts.supportedAttachments : attachments
        self.reactions = reactions
        self.isEdited = isEdited
        self.editedAt = editedAt
        self.meta = meta
        self.archivedRawPayload = ArchivedRawPayload(value: rawPayload)
    }

    public init(from decoder: Decoder) throws {
        archivedRawPayload = ArchivedRawPayload(value: (try? JSONValue(from: decoder)).map(ChatMessageRawPayload.init(json:)))
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decodeString(forKey: .id, fallbackKey: .messageID)
        roomID = try container.decodeString(forKey: .roomID)
        senderID = try container.decodeString(forKey: .senderID)
        let username = try container.decodeIfPresent(String.self, forKey: .senderUsername)
        let nickname = try container.decodeIfPresent(String.self, forKey: .senderNickname)
        senderName = (nickname ?? username ?? senderID)
        content = try container.decodeIfPresent(String.self, forKey: .content) ?? ""
        encryptedContent = try container.decodeIfPresent(String.self, forKey: .encryptedContent)
        encryptionMetadata = try container.decodeIfPresent(ChatEncryptionMetadata.self, forKey: .encryptionMetadata)
        messageType = try container.decodeIfPresent(ChatMessageType.self, forKey: .messageType) ?? .text
        status = try container.decodeIfPresent(ChatMessageStatus.self, forKey: .status)
        timestamp = container.decodeFlexibleDate(forKey: .createdAt, fallbackKey: .timestamp)
            ?? Date(timeIntervalSince1970: 0)
        isDeleted = try container.decodeIfPresent(Bool.self, forKey: .isDeleted) ?? false
        recalledByAdmin = try container.decodeIfPresent(Bool.self, forKey: .recalledByAdmin) ?? false
        isPinned = try container.decodeIfPresent(Bool.self, forKey: .isPinned) ?? false
        pinnedAt = container.decodeFlexibleDate(forKey: .pinnedAt)
        pinnedBy = try container.decodeIfPresent(String.self, forKey: .pinnedBy)
        // 引用、分片、表态是附属信息：结构不对时降级为空，不让整条消息解析失败。
        quotedMessage = try? container.decodeIfPresent(ChatMessageQuote.self, forKey: .quotedMessage)
        parts = container.decodeLossyArrayIfPresent(ChatMessagePart.self, forKey: .parts) ?? []
        attachments = parts.supportedAttachments
        reactions = container.decodeLossyArrayIfPresent(MessageReactionSummary.self, forKey: .reactions) ?? []
        isEdited = try container.decodeIfPresent(Bool.self, forKey: .isEdited) ?? false
        editedAt = container.decodeFlexibleDate(forKey: .editedAt)
        // 017 可选字段：缺失（旧服务端 / relay_only）、类型不对或非正数（protobuf 的 0 = 无序号）都按无序号处理。
        roomSeq = ((try? container.decodeFlexibleInt(forKey: .roomSeq)) ?? nil).flatMap { $0 > 0 ? Int64($0) : nil }
        let original = ((try? container.decodeIfPresent(String.self, forKey: .originalText)) ?? nil)
        originalText = original?.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty == false ? original : nil
        // 019 可选字段：类型不对或缺失都按未携带处理，不让整条消息解析失败。
        let reason = (try? container.decodeFlexibleInt(forKey: .deletedReason)) ?? nil
        let deletedBy = ((try? container.decodeIfPresent(String.self, forKey: .deletedBy)) ?? nil)?
            .trimmingCharacters(in: .whitespacesAndNewlines)
        meta = ChatMessageMeta(
            deletedReason: isDeleted ? reason.flatMap(ChatMessageDeletedReason.init(rawValue:)) : nil,
            deletedBy: (deletedBy?.isEmpty ?? true) ? nil : deletedBy,
            senderAccountDeleted: ((try? container.decodeIfPresent(Bool.self, forKey: .senderAccountDeleted)) ?? nil) ?? false,
            mentionedUserIDs: ((try? container.decodeIfPresent(ChatMessageMeta.MentionIDs.self, forKey: .mentionedUserIDs)) ?? nil)?.ids ?? [],
            mentionAll: ((try? container.decodeIfPresent(Bool.self, forKey: .mentionAll)) ?? nil) ?? false
        )
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case messageID = "message_id"
        case roomID = "room_id"
        case senderID = "sender_id"
        case senderUsername = "sender_username"
        case senderNickname = "sender_nickname"
        case content
        case encryptedContent = "encrypted_content"
        case encryptionMetadata = "encryption_metadata"
        case messageType = "message_type"
        case status
        case createdAt = "created_at"
        case timestamp
        case isDeleted = "is_deleted"
        case recalledByAdmin = "recalled_by_admin"
        case isPinned = "is_pinned"
        case pinnedAt = "pinned_at"
        case pinnedBy = "pinned_by"
        case quotedMessage = "quoted_message"
        case parts
        case reactions
        case isEdited = "is_edited"
        case editedAt = "edited_at"
        case roomSeq = "room_seq"
        case deletedReason = "deleted_reason"
        case deletedBy = "deleted_by"
        case senderAccountDeleted = "sender_account_deleted"
        case originalText = "original_text"
        case mentionedUserIDs = "mentioned_user_ids"
        case mentionAll = "mention_all"
    }
}

/// 019 FR-004：消息删除原因（`deleted_reason`，smallint）。
public enum ChatMessageDeletedReason: Int, Codable, Equatable, Sendable {
    /// 发送者撤回。
    case recalled = 1
    /// 群主 / 管理员撤回他人消息（任何权益都不保留原文）。
    case recalledByAdmin = 2
    /// 清空聊天记录。
    case historyCleared = 3
    /// 私聊“删除聊天并同时为对方删除”。
    case deletedForBoth = 4
    /// 删号清除（保留值）。
    case accountPurged = 5
    /// 其他。
    case other = 6
}

/// 019：消息上的附加元数据（服务端可选字段，旧服务端缺省）。
public struct ChatMessageMeta: Codable, Equatable, Sendable {
    public var deletedReason: ChatMessageDeletedReason?
    public var deletedBy: String?
    public var senderAccountDeleted: Bool
    /// 024：被 @ 的成员 ID（`mentioned_user_ids`，缺省 []）。放在 meta 里是因为各处重建消息都会带上 meta，缓存也随它持久化。
    public var mentionedUserIDs: [String]
    /// 024：是否 @所有人（`mention_all`，缺省 false）。
    public var mentionAll: Bool

    public init(
        deletedReason: ChatMessageDeletedReason? = nil,
        deletedBy: String? = nil,
        senderAccountDeleted: Bool = false,
        mentionedUserIDs: [String] = [],
        mentionAll: Bool = false
    ) {
        self.deletedReason = deletedReason
        self.deletedBy = deletedBy
        self.senderAccountDeleted = senderAccountDeleted
        self.mentionedUserIDs = mentionedUserIDs
        self.mentionAll = mentionAll
    }

    private enum CodingKeys: String, CodingKey {
        case deletedReason = "deleted_reason"
        case deletedBy = "deleted_by"
        case senderAccountDeleted = "sender_account_deleted"
        case mentionedUserIDs = "mentioned_user_ids"
        case mentionAll = "mention_all"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        deletedReason = ((try? c.decodeIfPresent(Int.self, forKey: .deletedReason)) ?? nil)
            .flatMap(ChatMessageDeletedReason.init(rawValue:))
        deletedBy = (try? c.decodeIfPresent(String.self, forKey: .deletedBy)) ?? nil
        senderAccountDeleted = ((try? c.decodeIfPresent(Bool.self, forKey: .senderAccountDeleted)) ?? nil) ?? false
        mentionedUserIDs = ((try? c.decodeIfPresent(MentionIDs.self, forKey: .mentionedUserIDs)) ?? nil)?.ids ?? []
        mentionAll = ((try? c.decodeIfPresent(Bool.self, forKey: .mentionAll)) ?? nil) ?? false
    }

    /// `mentioned_user_ids` 的宽松解码：缺失 / null / 类型不对按空处理；非字符串元素与空串丢弃。
    struct MentionIDs: Decodable {
        let ids: [String]
        init(from decoder: Decoder) throws {
            ids = ((try? [LossyString](from: decoder)) ?? []).compactMap(\.value).filter { !$0.isEmpty }
        }
    }

    private struct LossyString: Decodable {
        let value: String?
        init(from decoder: Decoder) throws { value = try? decoder.singleValueContainer().decode(String.self) }
    }

    public func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encodeIfPresent(deletedReason?.rawValue, forKey: .deletedReason)
        try c.encodeIfPresent(deletedBy, forKey: .deletedBy)
        if senderAccountDeleted { try c.encode(true, forKey: .senderAccountDeleted) }
        if !mentionedUserIDs.isEmpty { try c.encode(mentionedUserIDs, forKey: .mentionedUserIDs) }
        if mentionAll { try c.encode(true, forKey: .mentionAll) }
    }
}

/// 017：`GET /rooms/{id}/messages/sync` 的一页。
/// `throughSeq` 是本页已覆盖到的序号（含本人不可见的合法空号）；`hasMore` 为 true 时以 `after_seq = throughSeq` 继续。
public struct ChatMessageSyncPage: Decodable, Equatable, Sendable {
    public let messages: [ChatMessage]
    public let throughSeq: Int64
    public let latestSeq: Int64
    public let hasMore: Bool
    /// 解码失败被丢弃的消息条数，以及其中最小的序号（读不出序号时为 nil）。调用方据此不把 `through_seq`
    /// 推进到没拿到的消息之后。
    public let droppedCount: Int
    public let droppedMinSeq: Int64?

    public init(messages: [ChatMessage], throughSeq: Int64, latestSeq: Int64, hasMore: Bool, droppedCount: Int = 0, droppedMinSeq: Int64? = nil) {
        self.droppedCount = droppedCount
        self.droppedMinSeq = droppedMinSeq
        self.messages = messages
        self.throughSeq = throughSeq
        self.latestSeq = latestSeq
        self.hasMore = hasMore
    }

    /// 单个元素解码不抛错：失败的留下序号（读得出时）供调用方判断。
    private struct SyncElement: Decodable {
        let message: ChatMessage?
        let seq: Int64?
        private enum Keys: String, CodingKey { case roomSeq = "room_seq" }
        init(from decoder: Decoder) throws {
            message = try? ChatMessage(from: decoder)
            if message == nil, let c = try? decoder.container(keyedBy: Keys.self),
               let n = (try? c.decodeFlexibleInt(forKey: .roomSeq)) ?? nil, n > 0 {
                seq = Int64(n)
            } else {
                seq = nil
            }
        }
    }

    private enum CodingKeys: String, CodingKey {
        case messages
        case throughSeq = "through_seq"
        case latestSeq = "latest_seq"
        case hasMore = "has_more"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        // 单条坏消息跳过（与消息列表同口径），序号字段缺失视为响应不合法（调用方回退旧逻辑）。
        let elements = (try? container.decodeIfPresent([SyncElement].self, forKey: .messages)) ?? []
        let decoded = elements.compactMap(\.message)
        let droppedElements = elements.filter { $0.message == nil }
        let dropped = droppedElements.count
        // 任何一条读不出序号，就无法证明最小序号：整体置 nil，调用方按“一步也不能越过”处理。
        let droppedMin: Int64? = droppedElements.contains { $0.seq == nil } ? nil : droppedElements.compactMap(\.seq).min()
        messages = decoded
        droppedCount = dropped
        droppedMinSeq = droppedMin
        guard let through = try container.decodeFlexibleInt(forKey: .throughSeq) else {
            throw DecodingError.keyNotFound(
                CodingKeys.throughSeq,
                DecodingError.Context(codingPath: decoder.codingPath, debugDescription: "through_seq missing")
            )
        }
        throughSeq = Int64(through)
        let latest = try container.decodeFlexibleInt(forKey: .latestSeq).map(Int64.init) ?? throughSeq
        latestSeq = max(latest, throughSeq)
        hasMore = try container.decodeIfPresent(Bool.self, forKey: .hasMore) ?? (throughSeq < latestSeq)
    }
}

public struct ChatMessagePreview: Decodable, Equatable, Sendable {
    public let id: String
    public let content: String
    public let messageType: ChatMessageType
    public let createdAt: Date?
    public let senderID: String
    public let senderUsername: String
    public let senderNickname: String?
    /// 贴纸消息（011 FR-020）：v4 服务端只在最后一条是贴纸时返回 `is_sticker: true`（正文与普通图片同为 `[图片]`）；
    /// v3 服务端没有该字段。早期正文写成 `[Sticker]` 的贴纸不回填，同样视为贴纸。
    public let isSticker: Bool

    public init(
        id: String,
        content: String,
        messageType: ChatMessageType = .text,
        createdAt: Date? = nil,
        senderID: String,
        senderUsername: String,
        senderNickname: String? = nil,
        isSticker: Bool = false
    ) {
        self.id = id
        self.content = content
        self.messageType = messageType
        self.createdAt = createdAt
        self.senderID = senderID
        self.senderUsername = senderUsername
        self.senderNickname = senderNickname
        self.isSticker = isSticker || Self.isLegacyStickerContent(content, messageType: messageType)
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decodeString(forKey: .id)
        content = try container.decodeIfPresent(String.self, forKey: .content) ?? ""
        messageType = try container.decodeIfPresent(ChatMessageType.self, forKey: .messageType) ?? .text
        createdAt = container.decodeFlexibleDate(forKey: .createdAt)
        senderID = try container.decodeIfPresent(String.self, forKey: .senderID) ?? ""
        senderUsername = try container.decodeIfPresent(String.self, forKey: .senderUsername) ?? ""
        senderNickname = try container.decodeIfPresent(String.self, forKey: .senderNickname)
        // 新增可选字段：缺失（v3 服务端）或类型不对都按非贴纸处理，再兼容早期正文 `[Sticker]`。
        let flagged = ((try? container.decodeIfPresent(Bool.self, forKey: .isSticker)) ?? nil) ?? false
        isSticker = flagged || Self.isLegacyStickerContent(content, messageType: messageType)
    }

    /// 早期服务端把贴纸消息正文写成 `[Sticker]`（011 T032 前），这些数据不回填。
    static func isLegacyStickerContent(_ content: String, messageType: ChatMessageType) -> Bool {
        messageType == .image
            && content.trimmingCharacters(in: .whitespacesAndNewlines) == ChatSummary.stickerMessageToken
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case content
        case messageType = "message_type"
        case createdAt = "created_at"
        case senderID = "sender_id"
        case senderUsername = "sender_username"
        case senderNickname = "sender_nickname"
        case isSticker = "is_sticker"
    }
}

public struct ChatSummary: Decodable, Equatable, Identifiable, Sendable {
    public var id: String { roomID }

    public let roomID: String
    public let displayName: String
    public let roomType: ChatType
    public let avatarURL: String?
    public let avatarObjectKey: String?
    public let unreadCount: Int
    public let lastReadMessageID: String?
    public let lastReadAt: Date?
    public let notificationSettings: Int
    public let isMuted: Bool
    public let isPinned: Bool
    public let lastMessageID: String?
    public let lastMessage: ChatMessagePreview?
    public let lastMessagePreview: String
    public let lastMessageAt: Date?
    public let friendUserID: String?
    /// 手动「标为未读」（011 FR-028，`/chats` 的 `marked_unread`）；v3 服务端没有该字段，恒为 false。
    public let markedUnread: Bool
    /// 019：私聊对方已注销账号（`peer_deleted`）。
    public var peerDeleted: Bool = false
    /// 019 FR-020：定时静音的到期时间（`muted_until`，仅定时静音且未到期时出现）。
    public var mutedUntil: Date?
    /// 019 FR-030：按会话自动翻译（`translate_mode`：0 跟随账号、1 开启、2 关闭）。
    public var translateMode: Int = 0
    /// 019 FR-030：对方语言（`translate_peer_lang`，nil 自动识别）。
    public var translatePeerLang: String?
    /// 019 T043/T044：本人可见起点（`history_cleared_at`，本人清空或删除聊天时写入）；客户端据此截断本地历史（离线对账）。
    public var historyClearedAt: Date?
    /// 019 T043/T044：本人删除聊天的时间（`chat_deleted_at`）；晚于本地最新一条时清空本地会话缓存。
    public var chatDeletedAt: Date?
    /// 017：房间当前最大序号（`latest_seq`，含本人不可见的行）；只用于判断本地是否落后，旧服务端为 nil。
    public var latestSeq: Int64?
    /// 024：未读 @ 我的消息数（`unread_mention_count`，旧服务端缺省 0；私聊恒 0）。
    public var unreadMentionCount: Int = 0
    /// 024：最早一条未读 @ 我的消息 ID（`first_unread_mention_message_id`，可空）。
    public var firstUnreadMentionMessageID: String?

    public init(
        roomID: String,
        displayName: String,
        roomType: ChatType = .privateChat,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil,
        unreadCount: Int = 0,
        lastReadMessageID: String? = nil,
        lastReadAt: Date? = nil,
        notificationSettings: Int = 0,
        isMuted: Bool = false,
        isPinned: Bool = false,
        lastMessageID: String? = nil,
        lastMessage: ChatMessagePreview? = nil,
        lastMessagePreview: String = "",
        lastMessageAt: Date? = nil,
        friendUserID: String? = nil,
        markedUnread: Bool = false
    ) {
        self.roomID = roomID
        self.displayName = displayName
        self.roomType = roomType
        self.avatarURL = avatarURL
        self.avatarObjectKey = avatarObjectKey
        self.unreadCount = unreadCount
        self.lastReadMessageID = lastReadMessageID
        self.lastReadAt = lastReadAt
        self.notificationSettings = notificationSettings
        self.isMuted = isMuted
        self.isPinned = isPinned
        self.lastMessageID = lastMessageID
        self.lastMessage = lastMessage
        self.lastMessagePreview = lastMessagePreview
        self.lastMessageAt = lastMessageAt
        self.friendUserID = friendUserID
        self.markedUnread = markedUnread
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        let roomID = try container.decodeString(forKey: .roomID, fallbackKey: .id)
        // 字段缺失按旧服务端行为视为私聊；有值但不认识时保留为 `.unknown`。
        let roomType = try container.decodeIfPresent(ChatType.self, forKey: .roomType) ?? .privateChat
        let decodedName = try container.decodeIfPresent(String.self, forKey: .name)
        let decodedRoomName = try container.decodeIfPresent(String.self, forKey: .roomName)
        let roomName = decodedName ?? decodedRoomName
        let friendRemark = try container.decodeIfPresent(String.self, forKey: .friendRemark)
        let friendNickname = try container.decodeIfPresent(String.self, forKey: .friendNickname)
        let friendUsername = try container.decodeIfPresent(String.self, forKey: .friendUsername)
        let lastMessage = try? container.decodeIfPresent(ChatMessagePreview.self, forKey: .lastMessage)

        self.roomID = roomID
        self.roomType = roomType
        switch roomType {
        case .privateChat:
            displayName = friendRemark ?? friendNickname ?? friendUsername ?? roomName ?? "私聊"
        case .group:
            displayName = roomName ?? "群聊"
        case .favorite:
            displayName = roomName ?? "收藏"
        case .unknown:
            displayName = roomName ?? friendRemark ?? friendNickname ?? friendUsername ?? Self.unsupportedConversationName
        }
        avatarURL = try container.decodeIfPresent(String.self, forKey: .avatarURL)
        let decodedAvatarObjectKey = try container.decodeIfPresent(String.self, forKey: .avatarObjectKey)
        let decodedRoomAvatarObjectKey = try container.decodeIfPresent(String.self, forKey: .roomAvatarObjectKey)
        let decodedFriendAvatarObjectKey = try container.decodeIfPresent(String.self, forKey: .friendAvatarObjectKey)
        avatarObjectKey = decodedAvatarObjectKey ?? decodedRoomAvatarObjectKey ?? decodedFriendAvatarObjectKey
        unreadCount = try container.decodeFlexibleInt(forKey: .unreadCount) ?? 0
        lastReadMessageID = try container.decodeIfPresent(String.self, forKey: .lastReadMessageID)
        lastReadAt = container.decodeFlexibleDate(forKey: .lastReadAt)
        notificationSettings = try container.decodeFlexibleInt(forKey: .notificationSettings) ?? 0
        isMuted = try container.decodeIfPresent(Bool.self, forKey: .isMuted) ?? false
        isPinned = try container.decodeIfPresent(Bool.self, forKey: .isPinned) ?? false
        lastMessageID = lastMessage?.id
        self.lastMessage = lastMessage
        lastMessagePreview = ChatSummary.previewText(for: lastMessage)
        lastMessageAt = lastMessage?.createdAt ?? container.decodeFlexibleDate(forKey: .lastActivityAt)
        friendUserID = try container.decodeIfPresent(String.self, forKey: .friendUserID)
        // 新增可选字段：缺失（v3 服务端）或类型不对都按未标记处理。
        markedUnread = ((try? container.decodeIfPresent(Bool.self, forKey: .markedUnread)) ?? nil) ?? false
        // 019 可选字段。
        peerDeleted = ((try? container.decodeIfPresent(Bool.self, forKey: .peerDeleted)) ?? nil) ?? false
        mutedUntil = container.decodeFlexibleDate(forKey: .mutedUntil)
        translateMode = ((try? container.decodeFlexibleInt(forKey: .translateMode)) ?? nil) ?? 0
        translatePeerLang = ((try? container.decodeIfPresent(String.self, forKey: .translatePeerLang)) ?? nil)
        historyClearedAt = container.decodeFlexibleDate(forKey: .historyClearedAt)
        chatDeletedAt = container.decodeFlexibleDate(forKey: .chatDeletedAt)
        latestSeq = ((try? container.decodeFlexibleInt(forKey: .latestSeq)) ?? nil).flatMap { $0 > 0 ? Int64($0) : nil }
        // 024 可选字段：缺失、null、类型不对都按无 @ 处理。
        unreadMentionCount = max(((try? container.decodeFlexibleInt(forKey: .unreadMentionCount)) ?? nil) ?? 0, 0)
        let firstMention = ((try? container.decodeIfPresent(String.self, forKey: .firstUnreadMentionMessageID)) ?? nil)?
            .trimmingCharacters(in: .whitespacesAndNewlines)
        firstUnreadMentionMessageID = (firstMention?.isEmpty ?? true) ? nil : firstMention
    }

    /// 不认识的会话类型且没有名称时的缺省名（客户端按 `RedCodeUserText.localizedConversationName` 本地化）。
    public static let unsupportedConversationName = "不支持的会话"
    /// 不认识的消息类型且没有文字时的摘要 token（客户端按 `RedCodeUserText.localizedSummary` 本地化）。
    public static let unsupportedMessageToken = "[不支持的消息]"
    /// 贴纸消息的摘要 token（客户端按 `RedCodeUserText.localizedSummary` 本地化为“贴纸”）。
    /// 011 T032 起服务端贴纸正文与普通图片同为 `[图片]`，由 `last_message.is_sticker` 标明，这里统一映射成该 token。
    public static let stickerMessageToken = "[Sticker]"

    private static func previewText(for message: ChatMessagePreview?) -> String {
        guard let message else { return "" }
        if message.isSticker { return stickerMessageToken }
        let trimmed = message.content.trimmingCharacters(in: .whitespacesAndNewlines)
        if !trimmed.isEmpty {
            return trimmed
        }
        switch message.messageType {
        case .image:
            return "[图片]"
        case .audio:
            return "[语音]"
        case .video:
            return "[视频]"
        case .file:
            return "[文件]"
        case .mixed:
            return "[多媒体消息]"
        case .system:
            return "[系统消息]"
        case .text:
            return ""
        case .unknown:
            return unsupportedMessageToken
        }
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case roomID = "room_id"
        case name
        case roomName = "room_name"
        case roomType = "room_type"
        case avatarURL = "avatar_url"
        case avatarObjectKey = "avatar_object_key"
        case roomAvatarObjectKey = "room_avatar_object_key"
        case friendAvatarObjectKey = "friend_avatar_object_key"
        case unreadCount = "unread_count"
        case lastReadMessageID = "last_read_message_id"
        case lastReadAt = "last_read_at"
        case notificationSettings = "notification_settings"
        case isMuted = "is_muted"
        case isPinned = "is_pinned"
        case lastMessage = "last_message"
        case friendUserID = "friend_user_id"
        case friendNickname = "friend_nickname"
        case friendUsername = "friend_username"
        case friendRemark = "friend_remark"
        case markedUnread = "marked_unread"
        case peerDeleted = "peer_deleted"
        case mutedUntil = "muted_until"
        case translateMode = "translate_mode"
        case translatePeerLang = "translate_peer_lang"
        case historyClearedAt = "history_cleared_at"
        case chatDeletedAt = "chat_deleted_at"
        case lastActivityAt = "last_activity_at"
        case latestSeq = "latest_seq"
        case unreadMentionCount = "unread_mention_count"
        case firstUnreadMentionMessageID = "first_unread_mention_message_id"
    }
}

public extension ChatSummary {
    /// 列表里按“未读”处理：有未读消息，或被手动标为未读。
    var isUnreadForList: Bool { unreadCount > 0 || markedUnread }

    /// 只替换部分字段的副本（其余字段原样保留，新增字段不会在某个改写点被漏掉）。
    func updating(
        displayName: String? = nil,
        unreadCount: Int? = nil,
        lastReadMessageID: String?? = nil,
        lastReadAt: Date?? = nil,
        notificationSettings: Int? = nil,
        isMuted: Bool? = nil,
        isPinned: Bool? = nil,
        lastMessageID: String?? = nil,
        lastMessage: ChatMessagePreview?? = nil,
        lastMessagePreview: String? = nil,
        lastMessageAt: Date?? = nil,
        markedUnread: Bool? = nil,
        unreadMentionCount: Int? = nil,
        firstUnreadMentionMessageID: String?? = nil
    ) -> ChatSummary {
        var copy = ChatSummary(
            roomID: roomID,
            displayName: displayName ?? self.displayName,
            roomType: roomType,
            avatarURL: avatarURL,
            avatarObjectKey: avatarObjectKey,
            unreadCount: unreadCount ?? self.unreadCount,
            lastReadMessageID: lastReadMessageID ?? self.lastReadMessageID,
            lastReadAt: lastReadAt ?? self.lastReadAt,
            notificationSettings: notificationSettings ?? self.notificationSettings,
            isMuted: isMuted ?? self.isMuted,
            isPinned: isPinned ?? self.isPinned,
            lastMessageID: lastMessageID ?? self.lastMessageID,
            lastMessage: lastMessage ?? self.lastMessage,
            lastMessagePreview: lastMessagePreview ?? self.lastMessagePreview,
            lastMessageAt: lastMessageAt ?? self.lastMessageAt,
            friendUserID: friendUserID,
            markedUnread: markedUnread ?? self.markedUnread
        )
        copy.carryV4Extras(from: self)
        // 024：@ 数不会超过未读数（已读清零时一并清掉）；显式传入的值优先。
        var mentions = unreadMentionCount ?? copy.unreadMentionCount
        if let unreadCount { mentions = min(mentions, max(unreadCount, 0)) }
        copy.unreadMentionCount = max(mentions, 0)
        if let firstUnreadMentionMessageID {
            copy.firstUnreadMentionMessageID = firstUnreadMentionMessageID
        }
        if copy.unreadMentionCount == 0 { copy.firstUnreadMentionMessageID = nil }
        return copy
    }

    /// 合并两份已读位置（如入口快照与实时列表）：取较晚的 `lastReadAt` 及其对应的 `lastReadMessageID`，
    /// 避免把旧快照的 `lastReadMessageID` 配上新 `lastReadAt`。
    static func latestReadPosition(
        _ a: (id: String?, at: Date?),
        _ b: (id: String?, at: Date?)
    ) -> (id: String?, at: Date?) {
        switch (a.at, b.at) {
        case let (atA?, atB?):
            if atA > atB { return a }
            if atB > atA { return b }
            return (id: b.id ?? a.id, at: atA)
        case (_?, nil):
            return a
        case (nil, _?):
            return b
        case (nil, nil):
            return (id: b.id ?? a.id, at: nil)
        }
    }

    /// 复制 019 新增的可选字段（构造新快照的改写点调用，避免这些字段被漏掉）。
    mutating func carryV4Extras(from other: ChatSummary) {
        peerDeleted = other.peerDeleted
        mutedUntil = other.mutedUntil
        translateMode = other.translateMode
        translatePeerLang = other.translatePeerLang
        historyClearedAt = other.historyClearedAt
        chatDeletedAt = other.chatDeletedAt
        latestSeq = other.latestSeq
        unreadMentionCount = other.unreadMentionCount
        firstUnreadMentionMessageID = other.firstUnreadMentionMessageID
    }

    /// 019：可作为转发目标（排除对方已注销的私聊：服务端会以 40306 拒绝）。
    var isForwardTarget: Bool {
        !(roomType == .privateChat && peerDeleted)
    }

    /// 定时静音已到期（服务端读时判断，客户端到期前本地也按该时间切换显示）。
    func isMuteExpired(now: Date = Date()) -> Bool {
        guard let mutedUntil else { return false }
        return mutedUntil <= now
    }
}

/// 转发来源（服务端消息 JSON 的 `forward_message`）。
public struct ChatMessageForwardSource: Equatable, Sendable {
    public let messageID: String
    public let roomID: String
    public let senderID: String
    /// 原发送者昵称 / 账号分开保留：显示时按备注 > 昵称 > 账号取，并遵守“昵称为空不回落账号”的隐私开关。
    public let senderNickname: String?
    public let senderUsername: String?

    public init(
        messageID: String,
        roomID: String = "",
        senderID: String = "",
        senderNickname: String? = nil,
        senderUsername: String? = nil
    ) {
        self.messageID = messageID
        self.roomID = roomID
        self.senderID = senderID
        self.senderNickname = senderNickname
        self.senderUsername = senderUsername
    }
}

public extension ChatMessage {
    /// 转发来源。从保留的服务端原始 JSON 读取（接口、WebSocket 与本地缓存还原的消息都带原始 JSON）；
    /// 本地构造的消息或非转发消息为 nil。
    var forwardSource: ChatMessageForwardSource? {
        guard case .object(let root)? = rawPayload?.json,
              case .object(let forward)? = root["forward_message"],
              let messageID = forward["message_id"]?.stringValue, !messageID.isEmpty else {
            return nil
        }
        func text(_ key: String) -> String? {
            guard let value = forward[key]?.stringValue?.trimmingCharacters(in: .whitespacesAndNewlines), !value.isEmpty else {
                return nil
            }
            return value
        }
        return ChatMessageForwardSource(
            messageID: messageID,
            roomID: forward["room_id"]?.stringValue ?? "",
            senderID: forward["sender_id"]?.stringValue ?? "",
            senderNickname: text("sender_nickname"),
            senderUsername: text("sender_username")
        )
    }

    /// 服务端原始 JSON 里分开给出的发送者昵称与账号（`senderName` 是两者合并后的结果，分不出来源）。
    /// 没有原始 JSON（本地构造的消息）时为 nil。
    var rawSenderNames: (nickname: String?, username: String?)? {
        guard case .object(let root)? = rawPayload?.json else { return nil }
        func text(_ key: String) -> String? {
            guard let value = root[key]?.stringValue?.trimmingCharacters(in: .whitespacesAndNewlines), !value.isEmpty else {
                return nil
            }
            return value
        }
        return (text("sender_nickname"), text("sender_username"))
    }

    /// 贴纸消息（image 分片带 `extra.sticker`，011 FR-020）的贴纸标识：解码后的分片优先，其次服务端原始 JSON。
    var stickerRef: ChatStickerRef? {
        if let sticker = parts.lazy.compactMap({ $0.partType == .image ? $0.extra?.sticker : nil }).first { return sticker }
        guard case .object(let root)? = rawPayload?.json, case .array(let raw)? = root["parts"] else { return nil }
        for part in raw {
            guard case .object(let fields) = part, case .object(let extra)? = fields["extra"],
                  case .object(let sticker)? = extra["sticker"],
                  let pack = sticker["pack_id"]?.stringValue, let item = sticker["item_id"]?.stringValue else { continue }
            let ref = ChatStickerRef(packID: pack, itemID: item)
            if ref.isValid { return ref }
        }
        return nil
    }

    /// 第一个 text 分片上的链接预览快照（一条消息最多一个）。
    var linkPreview: ChatLinkPreviewSnapshot? {
        parts.lazy.compactMap { $0.partType == .text ? $0.extra?.linkPreview : nil }.first
    }

    /// 贴纸消息：带贴纸标识。
    var isSticker: Bool {
        if stickerRef != nil { return true }
        guard case .object(let root)? = rawPayload?.json, case .array(let parts)? = root["parts"] else { return false }
        return parts.contains { part in
            guard case .object(let fields) = part, case .object(let extra)? = fields["extra"] else { return false }
            if case .object = extra["sticker"] { return true }
            return false
        }
    }
}

public struct ChatMessageSearchResult: Decodable, Equatable, Identifiable, Sendable {
    public let id: String
    public let roomID: String
    public let roomName: String
    public let senderID: String
    public let senderName: String
    public let content: String
    public let messageType: ChatMessageType
    public let timestamp: Date
    public let matchedText: String?
    public let relevanceScore: Double

    public init(
        id: String,
        roomID: String,
        roomName: String,
        senderID: String,
        senderName: String,
        content: String,
        messageType: ChatMessageType = .text,
        timestamp: Date,
        matchedText: String? = nil,
        relevanceScore: Double = 0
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
        self.relevanceScore = relevanceScore
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decodeString(forKey: .id)
        roomID = try container.decodeString(forKey: .roomID)
        roomName = try container.decodeIfPresent(String.self, forKey: .roomName) ?? roomID
        senderID = try container.decodeIfPresent(String.self, forKey: .senderID) ?? ""
        senderName = try container.decodeIfPresent(String.self, forKey: .senderName) ?? senderID
        content = try container.decodeIfPresent(String.self, forKey: .content) ?? ""
        messageType = try container.decodeIfPresent(ChatMessageType.self, forKey: .messageType) ?? .text
        timestamp = container.decodeFlexibleDate(forKey: .timestamp) ?? Date(timeIntervalSince1970: 0)
        matchedText = try container.decodeIfPresent(String.self, forKey: .matchedText)
        relevanceScore = try container.decodeIfPresent(Double.self, forKey: .relevanceScore) ?? 0
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case roomID = "room_id"
        case roomName = "room_name"
        case senderID = "sender_id"
        case senderName = "sender_name"
        case content
        case messageType = "message_type"
        case timestamp
        case matchedText = "matched_text"
        case relevanceScore = "relevance_score"
    }
}

public struct ChatMessageSearchStats: Decodable, Equatable, Sendable {
    public let totalResults: Int
    public let searchTimeMilliseconds: Int
    public let query: String

    public init(totalResults: Int, searchTimeMilliseconds: Int, query: String) {
        self.totalResults = totalResults
        self.searchTimeMilliseconds = searchTimeMilliseconds
        self.query = query
    }

    private enum CodingKeys: String, CodingKey {
        case totalResults = "total_results"
        case searchTimeMilliseconds = "search_time_ms"
        case query
    }
}

public struct ChatMessageSearchResponse: Decodable, Equatable, Sendable {
    public let results: [ChatMessageSearchResult]
    public let stats: ChatMessageSearchStats
    public let hasMore: Bool

    public init(results: [ChatMessageSearchResult], stats: ChatMessageSearchStats, hasMore: Bool) {
        self.results = results
        self.stats = stats
        self.hasMore = hasMore
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        // 单条结果坏数据只跳过该条（FR-050）。
        results = try container.decode(LossyDecodableArray<ChatMessageSearchResult>.self, forKey: .results).elements
        stats = try container.decode(ChatMessageSearchStats.self, forKey: .stats)
        hasMore = try container.decode(Bool.self, forKey: .hasMore)
    }

    private enum CodingKeys: String, CodingKey {
        case results
        case stats
        case hasMore = "has_more"
    }
}

private extension Array where Element == ChatMessagePart {
    /// 只有认识的分片附件才交给附件区渲染；未知分片由“不支持”占位兜底。
    var supportedAttachments: [ChatMessageAttachment] {
        filter(\.isSupported).compactMap(\.attachment)
    }
}

private extension KeyedDecodingContainer {
    func decodeString(forKey key: Key, fallbackKey: Key? = nil) throws -> String {
        if let value = try decodeIfPresent(String.self, forKey: key), !value.isEmpty {
            return value
        }
        if let fallbackKey,
           let value = try decodeIfPresent(String.self, forKey: fallbackKey),
           !value.isEmpty {
            return value
        }
        throw DecodingError.keyNotFound(
            key,
            DecodingError.Context(codingPath: codingPath, debugDescription: "Missing string for \(key.stringValue)")
        )
    }

    func decodeFlexibleDate(forKey key: Key, fallbackKey: Key? = nil) -> Date? {
        if let date = decodeFlexibleDate(forKey: key) {
            return date
        }
        guard let fallbackKey else {
            return nil
        }
        return decodeFlexibleDate(forKey: fallbackKey)
    }

    func decodeFlexibleDate(forKey key: Key) -> Date? {
        if let string = try? decodeIfPresent(String.self, forKey: key) {
            return DateParser.parse(string)
        }
        if let double = try? decodeIfPresent(Double.self, forKey: key) {
            let seconds = double > 1_000_000_000_000 ? double / 1000 : double
            return Date(timeIntervalSince1970: seconds)
        }
        return nil
    }

    func decodeFlexibleInt(forKey key: Key) throws -> Int? {
        if let int = try decodeIfPresent(Int.self, forKey: key) {
            return int
        }
        if let double = try decodeIfPresent(Double.self, forKey: key) {
            return Int(double)
        }
        if let string = try decodeIfPresent(String.self, forKey: key) {
            return Int(string)
        }
        return nil
    }
}

private enum DateParser {
    static func parse(_ value: String?) -> Date? {
        guard let value, !value.isEmpty else {
            return nil
        }

        let fractionalFormatter = ISO8601DateFormatter()
        fractionalFormatter.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        if let date = fractionalFormatter.date(from: value) {
            return date
        }

        let formatter = ISO8601DateFormatter()
        formatter.formatOptions = [.withInternetDateTime]
        return formatter.date(from: value)
    }
}
