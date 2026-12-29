import Foundation
import RedCodeCore

// 019 消息与隐私补齐（specs/019-messaging-gaps/contracts/deletion-and-privacy.md、profile-qr-settings.md）：
// 仅自己删除、批量撤回、删除聊天、已归档列表、对方操作事件、静音时长、资料页媒体分段、个人简介、
// 二维码令牌、按会话翻译、隐私例外名单。iOS 与 macOS 共用。
//
// 新接口放在独立协议里，不给已有协议（`ChatAPIService` 等）加必选方法，旧实现与测试替身不受影响。
// 新接口只在 019 服务端存在：旧服务端返回 404（`NetworkFailure.isMissingEndpoint`），由调用方降级。

// MARK: - 模型

/// `POST /rooms/{id}/messages/hide` 的响应。
public struct MessageHideResult: Decodable, Equatable, Sendable {
    public let roomID: String
    public let hiddenIDs: [String]
    public let skippedIDs: [String]

    public init(roomID: String, hiddenIDs: [String], skippedIDs: [String] = []) {
        self.roomID = roomID
        self.hiddenIDs = hiddenIDs
        self.skippedIDs = skippedIDs
    }

    private enum CodingKeys: String, CodingKey {
        case roomID = "room_id"
        case hiddenIDs = "hidden_ids"
        case skippedIDs = "skipped_ids"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        roomID = ((try? c.decodeIfPresent(String.self, forKey: .roomID)) ?? nil) ?? ""
        hiddenIDs = ((try? c.decodeIfPresent([String].self, forKey: .hiddenIDs)) ?? nil) ?? []
        skippedIDs = ((try? c.decodeIfPresent([String].self, forKey: .skippedIDs)) ?? nil) ?? []
    }
}

/// 批量撤回逐条跳过的原因。
public enum MessageRecallSkipReason: Equatable, Sendable {
    case notFound
    case alreadyDeleted
    case forbidden
    /// 管理员撤回群主的消息。
    case ownerMessage
    case other(String)

    public init(rawValue: String) {
        switch rawValue {
        case "not_found": self = .notFound
        case "already_deleted": self = .alreadyDeleted
        case "forbidden": self = .forbidden
        case "owner_message": self = .ownerMessage
        default: self = .other(rawValue)
        }
    }
}

/// `POST /rooms/{id}/messages/recall-batch` 的响应。
public struct MessageRecallBatchResult: Decodable, Equatable, Sendable {
    public struct Skipped: Equatable, Sendable {
        public let id: String
        public let reason: MessageRecallSkipReason

        public init(id: String, reason: MessageRecallSkipReason) {
            self.id = id
            self.reason = reason
        }
    }

    public let roomID: String
    public let recalledIDs: [String]
    public let skipped: [Skipped]

    public init(roomID: String, recalledIDs: [String], skipped: [Skipped] = []) {
        self.roomID = roomID
        self.recalledIDs = recalledIDs
        self.skipped = skipped
    }

    private enum CodingKeys: String, CodingKey {
        case roomID = "room_id"
        case recalledIDs = "recalled_ids"
        case skipped
    }

    private struct RawSkipped: Decodable {
        let id: String
        let reason: String?
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        roomID = ((try? c.decodeIfPresent(String.self, forKey: .roomID)) ?? nil) ?? ""
        recalledIDs = ((try? c.decodeIfPresent([String].self, forKey: .recalledIDs)) ?? nil) ?? []
        let raw = ((try? c.decodeIfPresent([RawSkipped].self, forKey: .skipped)) ?? nil) ?? []
        skipped = raw.map { Skipped(id: $0.id, reason: MessageRecallSkipReason(rawValue: $0.reason ?? "")) }
    }
}

/// `POST /chats/{id}/delete` 的请求。
public struct ChatDeleteOptions: Encodable, Equatable, Sendable {
    /// 仅私聊：同时为对方删除。
    public var forBoth: Bool
    /// 仅群聊：退出并删除。
    public var leaveGroup: Bool

    public init(forBoth: Bool = false, leaveGroup: Bool = false) {
        self.forBoth = forBoth
        self.leaveGroup = leaveGroup
    }

    private enum CodingKeys: String, CodingKey {
        case forBoth = "for_both"
        case leaveGroup = "leave_group"
    }
}

/// `POST /chats/{id}/delete` 的响应。
public struct ChatDeleteResult: Decodable, Equatable, Sendable {
    public let roomID: String
    public let deletedAt: Date?
    public let forBoth: Bool
    public let leftGroup: Bool
    public let deletedCount: Int

    public init(roomID: String, deletedAt: Date? = nil, forBoth: Bool = false, leftGroup: Bool = false, deletedCount: Int = 0) {
        self.roomID = roomID
        self.deletedAt = deletedAt
        self.forBoth = forBoth
        self.leftGroup = leftGroup
        self.deletedCount = deletedCount
    }

    private enum CodingKeys: String, CodingKey {
        case roomID = "room_id"
        case deletedAt = "deleted_at"
        case forBoth = "for_both"
        case leftGroup = "left_group"
        case deletedCount = "deleted_count"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        roomID = ((try? c.decodeIfPresent(String.self, forKey: .roomID)) ?? nil) ?? ""
        deletedAt = ((try? c.decodeIfPresent(String.self, forKey: .deletedAt)) ?? nil).flatMap(UserSettingsDate.date(from:))
        forBoth = ((try? c.decodeIfPresent(Bool.self, forKey: .forBoth)) ?? nil) ?? false
        leftGroup = ((try? c.decodeIfPresent(Bool.self, forKey: .leftGroup)) ?? nil) ?? false
        deletedCount = ((try? c.decodeIfPresent(Int.self, forKey: .deletedCount)) ?? nil) ?? 0
    }
}

/// `GET /rooms/{id}/peer-events`（需 `chat.peer_history_view`）：对方在私聊里的操作。
public struct RoomPeerEvents: Decodable, Equatable, Sendable {
    public enum Kind: Equatable, Sendable {
        /// 对方清空了聊天记录。
        case historyCleared
        /// 对方删除了聊天并同时为你删除。
        case chatDeleted
        /// 对方删除了你（好友）。
        case friendRemoved
        case other(String)

        public init(rawValue: String) {
            switch rawValue {
            case "history_cleared": self = .historyCleared
            case "chat_deleted": self = .chatDeleted
            case "friend_removed": self = .friendRemoved
            default: self = .other(rawValue)
            }
        }
    }

    public struct Event: Equatable, Sendable {
        public let kind: Kind
        public let at: Date?

        public init(kind: Kind, at: Date?) {
            self.kind = kind
            self.at = at
        }
    }

    public let roomID: String
    public let events: [Event]
    /// 当前已不是好友，且对方删除过我。
    public let removedByPeer: Bool

    public static let empty = RoomPeerEvents(roomID: "", events: [], removedByPeer: false)

    public init(roomID: String, events: [Event], removedByPeer: Bool) {
        self.roomID = roomID
        self.events = events
        self.removedByPeer = removedByPeer
    }

    private enum CodingKeys: String, CodingKey {
        case roomID = "room_id"
        case events
        case removedByPeer = "removed_by_peer"
    }

    private struct RawEvent: Decodable {
        let type: String?
        let at: String?
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        roomID = ((try? c.decodeIfPresent(String.self, forKey: .roomID)) ?? nil) ?? ""
        let raw = ((try? c.decodeIfPresent([RawEvent].self, forKey: .events)) ?? nil) ?? []
        events = raw.map { Event(kind: Kind(rawValue: $0.type ?? ""), at: $0.at.flatMap(UserSettingsDate.date(from:))) }
        removedByPeer = ((try? c.decodeIfPresent(Bool.self, forKey: .removedByPeer)) ?? nil) ?? false
    }
}

/// 会话静音时长档位（FR-020）。
public enum ChatMuteDuration: Equatable, CaseIterable, Sendable {
    case oneHour
    case eightHours
    case oneDay
    case sevenDays
    case forever

    /// `mute_duration_seconds`；永久为 nil（不带时长）。
    public var seconds: Int? {
        switch self {
        case .oneHour: 3_600
        case .eightHours: 28_800
        case .oneDay: 86_400
        case .sevenDays: 604_800
        case .forever: nil
        }
    }
}

/// `POST /rooms/{id}/notification-settings` 的请求（019 增加可选时长）。
public struct ChatNotificationSettingsRequest: Encodable, Equatable, Sendable {
    public let notificationSettings: Int
    public let muteDurationSeconds: Int?

    public init(mode: ChatNotificationMode, muteDuration: ChatMuteDuration? = nil) {
        notificationSettings = mode.wireValue
        muteDurationSeconds = mode == .muted ? muteDuration?.seconds : nil
    }

    private enum CodingKeys: String, CodingKey {
        case notificationSettings = "notification_settings"
        case muteDurationSeconds = "mute_duration_seconds"
    }
}

/// `POST /rooms/{id}/notification-settings` 的响应。
public struct ChatNotificationSettingsResult: Decodable, Equatable, Sendable {
    public let notificationSettings: Int
    public let mutedUntil: Date?

    public init(notificationSettings: Int, mutedUntil: Date? = nil) {
        self.notificationSettings = notificationSettings
        self.mutedUntil = mutedUntil
    }

    private enum CodingKeys: String, CodingKey {
        case notificationSettings = "notification_settings"
        case mutedUntil = "muted_until"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        notificationSettings = ((try? c.decodeIfPresent(Int.self, forKey: .notificationSettings)) ?? nil) ?? 0
        mutedUntil = ((try? c.decodeIfPresent(String.self, forKey: .mutedUntil)) ?? nil).flatMap(UserSettingsDate.date(from:))
    }
}

/// 资料页分段（FR-021）。
public enum RoomMediaKind: String, CaseIterable, Equatable, Sendable {
    /// 图片 + 视频（不含贴纸）。
    case media
    case file
    case link
    case voice
}

/// 资料页分段的一项（附件或链接）。
public struct RoomMediaItem: Decodable, Equatable, Identifiable, Sendable {
    public enum ItemType: Equatable, Sendable {
        case image, video, file, audio, link
        case other(String)

        init(rawValue: String) {
            switch rawValue {
            case "image": self = .image
            case "video": self = .video
            case "file": self = .file
            case "audio": self = .audio
            case "link": self = .link
            default: self = .other(rawValue)
            }
        }
    }

    public var id: String { "\(messageID)#\(position)#\(url ?? attachmentKey ?? "")" }
    public let messageID: String
    public let senderID: String
    public let createdAt: Date?
    public let itemType: ItemType
    public let position: Int
    public let attachmentKey: String?
    public let attachmentName: String?
    public let attachmentMime: String?
    public let attachmentSize: Int64?
    public let width: Int?
    public let height: Int?
    public let durationMilliseconds: Int?
    public let thumbnailKey: String?
    /// `link` 项的网址。
    public let url: String?
    /// `link` 项发送时的链接预览快照（同消息部件 `extra.link_preview`）。
    public let linkPreview: ChatLinkPreviewSnapshot?

    public init(
        messageID: String,
        senderID: String = "",
        createdAt: Date? = nil,
        itemType: ItemType,
        position: Int = 0,
        attachmentKey: String? = nil,
        attachmentName: String? = nil,
        attachmentMime: String? = nil,
        attachmentSize: Int64? = nil,
        width: Int? = nil,
        height: Int? = nil,
        durationMilliseconds: Int? = nil,
        thumbnailKey: String? = nil,
        url: String? = nil,
        linkPreview: ChatLinkPreviewSnapshot? = nil
    ) {
        self.messageID = messageID
        self.senderID = senderID
        self.createdAt = createdAt
        self.itemType = itemType
        self.position = position
        self.attachmentKey = attachmentKey
        self.attachmentName = attachmentName
        self.attachmentMime = attachmentMime
        self.attachmentSize = attachmentSize
        self.width = width
        self.height = height
        self.durationMilliseconds = durationMilliseconds
        self.thumbnailKey = thumbnailKey
        self.url = url
        self.linkPreview = linkPreview
    }

    /// 转成消息附件（复用聊天里的预览、下载与播放组件）；链接项返回 nil。
    public var attachment: ChatMessageAttachment? {
        guard let attachmentKey, !attachmentKey.isEmpty else { return nil }
        return ChatMessageAttachment(
            key: attachmentKey,
            name: attachmentName,
            mimeType: attachmentMime,
            size: attachmentSize,
            width: width,
            height: height,
            durationMilliseconds: durationMilliseconds,
            thumbnailKey: thumbnailKey
        )
    }

    private enum CodingKeys: String, CodingKey {
        case messageID = "message_id"
        case senderID = "sender_id"
        case createdAt = "created_at"
        case itemType = "item_type"
        case position
        case attachmentKey = "attachment_key"
        case attachmentName = "attachment_name"
        case attachmentMime = "attachment_mime"
        case attachmentSize = "attachment_size"
        case width, height
        case durationMilliseconds = "duration_ms"
        case thumbnailKey = "thumbnail_key"
        case url
        case linkPreview = "link_preview"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        messageID = try c.decode(String.self, forKey: .messageID)
        senderID = ((try? c.decodeIfPresent(String.self, forKey: .senderID)) ?? nil) ?? ""
        createdAt = ((try? c.decodeIfPresent(String.self, forKey: .createdAt)) ?? nil).flatMap(UserSettingsDate.date(from:))
        itemType = ItemType(rawValue: ((try? c.decodeIfPresent(String.self, forKey: .itemType)) ?? nil) ?? "")
        position = ((try? c.decodeIfPresent(Int.self, forKey: .position)) ?? nil) ?? 0
        attachmentKey = (try? c.decodeIfPresent(String.self, forKey: .attachmentKey)) ?? nil
        attachmentName = (try? c.decodeIfPresent(String.self, forKey: .attachmentName)) ?? nil
        attachmentMime = (try? c.decodeIfPresent(String.self, forKey: .attachmentMime)) ?? nil
        attachmentSize = (try? c.decodeIfPresent(Int64.self, forKey: .attachmentSize)) ?? nil
        width = (try? c.decodeIfPresent(Int.self, forKey: .width)) ?? nil
        height = (try? c.decodeIfPresent(Int.self, forKey: .height)) ?? nil
        durationMilliseconds = (try? c.decodeIfPresent(Int.self, forKey: .durationMilliseconds)) ?? nil
        thumbnailKey = (try? c.decodeIfPresent(String.self, forKey: .thumbnailKey)) ?? nil
        url = (try? c.decodeIfPresent(String.self, forKey: .url)) ?? nil
        linkPreview = (try? c.decodeIfPresent(ChatLinkPreviewSnapshot.self, forKey: .linkPreview)) ?? nil
    }
}

/// `GET /rooms/{id}/media` 的一页。
public struct RoomMediaPage: Decodable, Equatable, Sendable {
    public enum UnavailableReason: Equatable, Sendable {
        case e2ee
        case relayOnly
        case other(String)
    }

    public let kind: RoomMediaKind
    /// E2EE / relay_only 运行时为 false：客户端改用本地已有数据并提示。
    public let available: Bool
    public let unavailableReason: UnavailableReason?
    public let items: [RoomMediaItem]
    public let hasMore: Bool
    public let nextCursor: String?

    public init(
        kind: RoomMediaKind,
        available: Bool = true,
        unavailableReason: UnavailableReason? = nil,
        items: [RoomMediaItem] = [],
        hasMore: Bool = false,
        nextCursor: String? = nil
    ) {
        self.kind = kind
        self.available = available
        self.unavailableReason = unavailableReason
        self.items = items
        self.hasMore = hasMore
        self.nextCursor = nextCursor
    }

    private enum CodingKeys: String, CodingKey {
        case kind, available, items
        case unavailableReason = "unavailable_reason"
        case hasMore = "has_more"
        case nextCursor = "next_cursor"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        kind = ((try? c.decodeIfPresent(String.self, forKey: .kind)) ?? nil).flatMap(RoomMediaKind.init(rawValue:)) ?? .media
        available = ((try? c.decodeIfPresent(Bool.self, forKey: .available)) ?? nil) ?? true
        switch (try? c.decodeIfPresent(String.self, forKey: .unavailableReason)) ?? nil {
        case nil, "": unavailableReason = nil
        case "e2ee": unavailableReason = .e2ee
        case "relay_only": unavailableReason = .relayOnly
        case let other?: unavailableReason = .other(other)
        }
        items = c.decodeLossyArrayIfPresentGaps(RoomMediaItem.self, forKey: .items) ?? []
        hasMore = ((try? c.decodeIfPresent(Bool.self, forKey: .hasMore)) ?? nil) ?? false
        nextCursor = ((try? c.decodeIfPresent(String.self, forKey: .nextCursor)) ?? nil).flatMap { $0.isEmpty ? nil : $0 }
    }
}

/// 个人二维码令牌（FR-023，`GET /users/me/qr-token`、`POST /users/me/qr-token/reset`、WS `user_qr_token_update`）。
public struct UserQRToken: Decodable, Equatable, Sendable {
    public let token: String
    public let createdAt: Date?
    /// 网页落地地址 `https://www.imchatly.com/u/{token}`。
    public let url: String
    /// 二维码内容 `redcode-im://u/{token}`。
    public let qrContent: String

    public init(token: String, createdAt: Date? = nil, url: String = "", qrContent: String = "") {
        self.token = token
        self.createdAt = createdAt
        self.url = url.isEmpty ? "https://www.imchatly.com/u/\(token)" : url
        self.qrContent = qrContent.isEmpty ? "redcode-im://u/\(token)" : qrContent
    }

    private enum CodingKeys: String, CodingKey {
        case token, url
        case createdAt = "created_at"
        case qrContent = "qr_content"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let token = try c.decode(String.self, forKey: .token)
        self.init(
            token: token,
            createdAt: ((try? c.decodeIfPresent(String.self, forKey: .createdAt)) ?? nil).flatMap(UserSettingsDate.date(from:)),
            url: ((try? c.decodeIfPresent(String.self, forKey: .url)) ?? nil) ?? "",
            qrContent: ((try? c.decodeIfPresent(String.self, forKey: .qrContent)) ?? nil) ?? ""
        )
    }

    /// 从 WebSocket `user_qr_token_update` 解码；不是该事件或缺令牌时返回 nil。
    public init?(event: WebSocketServerEvent) {
        guard event.type == "user_qr_token_update",
              let data = try? JSONEncoder().encode(event.fields),
              let decoded = try? JSONDecoder().decode(UserQRToken.self, from: data),
              !decoded.token.isEmpty else { return nil }
        self = decoded
    }
}

/// 隐私例外名单规则（FR-034）。
public enum PrivacyExceptionRule: Int, CaseIterable, Equatable, Sendable {
    /// 手机号可见（覆盖 `phone_visibility`）。
    case phoneVisibility = 1
    /// 按手机号找到我（覆盖 `discoverable_by_phone`）。
    case phoneDiscovery = 2
    /// 拉我进群（覆盖 `group_invite_policy`）。
    case groupInvite = 3
}

/// 一条规则的例外名单：总是允许 / 从不允许（互斥，各最多 200 人）。
public struct PrivacyExceptionList: Codable, Equatable, Sendable {
    public static let maxUsersPerList = 200

    public let rule: PrivacyExceptionRule
    public var alwaysAllow: [String]
    public var neverAllow: [String]

    public init(rule: PrivacyExceptionRule, alwaysAllow: [String] = [], neverAllow: [String] = []) {
        self.rule = rule
        self.alwaysAllow = alwaysAllow
        self.neverAllow = neverAllow
    }

    private enum CodingKeys: String, CodingKey {
        case rule
        case alwaysAllow = "always_allow"
        case neverAllow = "never_allow"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let raw = ((try? c.decodeIfPresent(Int.self, forKey: .rule)) ?? nil) ?? 0
        guard let rule = PrivacyExceptionRule(rawValue: raw) else {
            throw DecodingError.dataCorruptedError(forKey: .rule, in: c, debugDescription: "unknown rule \(raw)")
        }
        self.rule = rule
        alwaysAllow = ((try? c.decodeIfPresent([String].self, forKey: .alwaysAllow)) ?? nil) ?? []
        neverAllow = ((try? c.decodeIfPresent([String].self, forKey: .neverAllow)) ?? nil) ?? []
    }

    public func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(alwaysAllow, forKey: .alwaysAllow)
        try c.encode(neverAllow, forKey: .neverAllow)
    }

    /// 把用户放进某个名单（自动从另一个名单移除，保持互斥）；nil 表示从两个名单都移除。
    public func setting(_ userID: String, allow: Bool?) -> PrivacyExceptionList {
        var next = self
        next.alwaysAllow.removeAll { $0 == userID }
        next.neverAllow.removeAll { $0 == userID }
        switch allow {
        case true?: next.alwaysAllow.append(userID)
        case false?: next.neverAllow.append(userID)
        case nil: break
        }
        return next
    }
}

private struct PrivacyExceptionsEnvelope: Decodable {
    let rules: [PrivacyExceptionList]

    private enum CodingKeys: String, CodingKey { case rules }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        rules = c.decodeLossyArrayIfPresentGaps(PrivacyExceptionList.self, forKey: .rules) ?? []
    }
}

/// 按会话自动翻译（FR-030）：0 跟随账号设置、1 开启、2 关闭。
public enum RoomTranslationMode: Int, CaseIterable, Equatable, Sendable {
    case followAccount = 0
    case on = 1
    case off = 2
}

/// `PUT /rooms/{id}/translation-preference` 的请求 / 响应。
public struct RoomTranslationPreference: Equatable, Sendable {
    public let roomID: String
    public let mode: RoomTranslationMode
    /// 对方语言（`zh` / `en` / `es`）；nil 表示自动识别。
    public let peerLang: String?

    public init(roomID: String, mode: RoomTranslationMode, peerLang: String? = nil) {
        self.roomID = roomID
        self.mode = mode
        self.peerLang = peerLang
    }
}

private struct RoomTranslationPreferenceBody: Encodable {
    let mode: Int
    let peerLang: String?

    private enum CodingKeys: String, CodingKey {
        case mode
        case peerLang = "peer_lang"
    }

    func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(mode, forKey: .mode)
        // 显式写 null：表示自动识别。
        try c.encode(peerLang, forKey: .peerLang)
    }
}

private struct RoomTranslationPreferenceResponse: Decodable {
    let roomID: String?
    let translateMode: Int?
    let translatePeerLang: String?

    private enum CodingKeys: String, CodingKey {
        case roomID = "room_id"
        case translateMode = "translate_mode"
        case translatePeerLang = "translate_peer_lang"
    }
}

/// `GET /users/qr/{token}/card` 与 `GET /users/{id}/card` 的扫码场景。
public enum UserQRCardSource: Equatable, Sendable {
    /// 新版令牌码 `redcode-im://u/{token}`。
    case token(String)
    /// 旧版固定内容码 `redcode-im://user/{uuid}`（请求带 `?source=qr`，后台关闭兼容开关后返回 40411）。
    case legacyUserID(String)
}

private struct SignaturePatch: Encodable {
    let signature: String
}

private struct UserSignatureEnvelope: Decodable {
    let signature: String?
}

// MARK: - 接口

public enum MessagingGapsEndpoint: Sendable {
    public static func hideMessages(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/messages/hide")
    }

    public static func recallBatch(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/messages/recall-batch")
    }

    public static func deleteChat(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/chats/\(roomID)/delete")
    }

    public static let archivedChats = APIEndpoint(method: .get, path: "/chats/archived")

    public static func peerEvents(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/rooms/\(roomID)/peer-events")
    }

    public static func notificationSettings(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/notification-settings")
    }

    public static func roomMedia(roomID: String, kind: RoomMediaKind, before: String?, limit: Int) -> APIEndpoint {
        var items = [URLQueryItem(name: "kind", value: kind.rawValue), URLQueryItem(name: "limit", value: String(limit))]
        if let before, !before.isEmpty { items.append(URLQueryItem(name: "before", value: before)) }
        return APIEndpoint(method: .get, path: "/rooms/\(roomID)/media", queryItems: items)
    }

    public static let qrToken = APIEndpoint(method: .get, path: "/users/me/qr-token")
    public static let resetQRToken = APIEndpoint(method: .post, path: "/users/me/qr-token/reset")

    public static func qrCard(token: String) -> APIEndpoint {
        let encoded = token.addingPercentEncoding(withAllowedCharacters: .urlPathAllowed) ?? token
        return APIEndpoint(method: .get, path: "/users/qr/\(encoded)/card")
    }

    public static func legacyQRCard(userID: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/users/\(userID)/card", queryItems: [URLQueryItem(name: "source", value: "qr")])
    }

    public static func privacyExceptions(rule: PrivacyExceptionRule?) -> APIEndpoint {
        APIEndpoint(
            method: .get,
            path: "/users/me/privacy-exceptions",
            queryItems: rule.map { [URLQueryItem(name: "rule", value: String($0.rawValue))] } ?? []
        )
    }

    public static func replacePrivacyExceptions(rule: PrivacyExceptionRule) -> APIEndpoint {
        APIEndpoint(method: .put, path: "/users/me/privacy-exceptions/\(rule.rawValue)")
    }

    public static func translationPreference(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .put, path: "/rooms/\(roomID)/translation-preference")
    }

    public static let updateProfile = APIEndpoint(method: .patch, path: "/users/me")

    public static func userDetail(userID: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/users/\(userID)")
    }
}

public protocol MessagingGapsAPIService: Sendable {
    /// 仅自己删除（1～100 条）。
    func hideMessages(roomID: String, messageIDs: [String], token: String) async throws -> MessageHideResult
    /// 批量撤回（1～100 条，逐条按撤回规则）。
    func recallMessages(roomID: String, messageIDs: [String], token: String) async throws -> MessageRecallBatchResult
    /// 删除聊天（私聊可同时为对方删除；群聊可退出并删除）。
    func deleteChat(roomID: String, options: ChatDeleteOptions, token: String) async throws -> ChatDeleteResult
    /// 已归档会话（结构同 `GET /chats`）。
    func fetchArchivedChats(token: String) async throws -> [ChatSummary]
    /// 对方操作事件（需 `chat.peer_history_view`，未开通 403）。
    func fetchPeerEvents(roomID: String, token: String) async throws -> RoomPeerEvents
    /// 通知设置（静音可带时长）。
    func updateNotificationSettings(
        roomID: String,
        mode: ChatNotificationMode,
        muteDuration: ChatMuteDuration?,
        token: String
    ) async throws -> ChatNotificationSettingsResult
    /// 资料页分段（倒序分页）。
    func fetchRoomMedia(roomID: String, kind: RoomMediaKind, before: String?, limit: Int, token: String) async throws -> RoomMediaPage
    func fetchQRToken(token: String) async throws -> UserQRToken
    func resetQRToken(token: String) async throws -> UserQRToken
    /// 扫码取名片（新令牌 / 旧固定内容码）；失效时抛 404 / 40411。
    func fetchQRUserCard(source: UserQRCardSource, token: String) async throws -> QRUserCard
    func fetchPrivacyExceptions(rule: PrivacyExceptionRule?, token: String) async throws -> [PrivacyExceptionList]
    func replacePrivacyExceptions(_ list: PrivacyExceptionList, token: String) async throws -> PrivacyExceptionList
    func updateTranslationPreference(_ preference: RoomTranslationPreference, token: String) async throws -> RoomTranslationPreference
    /// 个人简介（≤70 字，空串清空）。
    func updateSignature(_ signature: String, token: String) async throws
    /// 读取用户简介（`GET /users/{id}`；本人或好友可见，没有时为 nil）。
    func fetchSignature(userID: String, token: String) async throws -> String?
}

public struct MessagingGapsAPIClient: MessagingGapsAPIService {
    /// 资料页简介上限（按 Unicode 字符计）。
    public static let signatureMaxLength = 70
    public static let batchLimit = 100

    /// 简介长度：按 Unicode 标量计（与服务端 Rust `chars().count()` 一致；组合表情按多个计）。
    public static func signatureLength(_ text: String) -> Int {
        text.trimmingCharacters(in: .whitespacesAndNewlines).unicodeScalars.count
    }

    private let apiClient: APIClient

    public init(apiClient: APIClient) {
        self.apiClient = apiClient
    }

    public init(environment: RedCodeEnvironment) {
        self.apiClient = APIClient(environment: environment)
    }

    private struct MessageIDsBody: Encodable {
        let messageIDs: [String]
        private enum CodingKeys: String, CodingKey { case messageIDs = "message_ids" }
    }

    static func normalizedIDs(_ ids: [String]) throws -> [String] {
        var seen = Set<String>()
        let cleaned = ids.map { $0.trimmingCharacters(in: .whitespacesAndNewlines) }
            .filter { !$0.isEmpty && !$0.hasPrefix("local-") && seen.insert($0).inserted }
        guard !cleaned.isEmpty, cleaned.count <= batchLimit else {
            throw NetworkFailure(kind: .invalidResponse, message: "消息数量需为 1～\(batchLimit) 条")
        }
        return cleaned
    }

    public func hideMessages(roomID: String, messageIDs: [String], token: String) async throws -> MessageHideResult {
        try await apiClient.post(
            MessagingGapsEndpoint.hideMessages(roomID: roomID),
            body: MessageIDsBody(messageIDs: Self.normalizedIDs(messageIDs)),
            bearerToken: token,
            as: MessageHideResult.self
        )
    }

    public func recallMessages(roomID: String, messageIDs: [String], token: String) async throws -> MessageRecallBatchResult {
        try await apiClient.post(
            MessagingGapsEndpoint.recallBatch(roomID: roomID),
            body: MessageIDsBody(messageIDs: Self.normalizedIDs(messageIDs)),
            bearerToken: token,
            as: MessageRecallBatchResult.self
        )
    }

    public func deleteChat(roomID: String, options: ChatDeleteOptions, token: String) async throws -> ChatDeleteResult {
        try await apiClient.post(
            MessagingGapsEndpoint.deleteChat(roomID: roomID),
            body: options,
            bearerToken: token,
            as: ChatDeleteResult.self
        )
    }

    public func fetchArchivedChats(token: String) async throws -> [ChatSummary] {
        try await apiClient.get(
            MessagingGapsEndpoint.archivedChats,
            bearerToken: token,
            as: LossyDecodableArray<ChatSummary>.self
        ).elements
    }

    public func fetchPeerEvents(roomID: String, token: String) async throws -> RoomPeerEvents {
        try await apiClient.get(MessagingGapsEndpoint.peerEvents(roomID: roomID), bearerToken: token, as: RoomPeerEvents.self)
    }

    public func updateNotificationSettings(
        roomID: String,
        mode: ChatNotificationMode,
        muteDuration: ChatMuteDuration?,
        token: String
    ) async throws -> ChatNotificationSettingsResult {
        try await apiClient.post(
            MessagingGapsEndpoint.notificationSettings(roomID: roomID),
            body: ChatNotificationSettingsRequest(mode: mode, muteDuration: muteDuration),
            bearerToken: token,
            as: ChatNotificationSettingsResult.self
        )
    }

    public func fetchRoomMedia(roomID: String, kind: RoomMediaKind, before: String?, limit: Int, token: String) async throws -> RoomMediaPage {
        try await apiClient.get(
            MessagingGapsEndpoint.roomMedia(roomID: roomID, kind: kind, before: before, limit: min(max(limit, 1), 100)),
            bearerToken: token,
            as: RoomMediaPage.self
        )
    }

    public func fetchQRToken(token: String) async throws -> UserQRToken {
        try await apiClient.get(MessagingGapsEndpoint.qrToken, bearerToken: token, as: UserQRToken.self)
    }

    public func resetQRToken(token: String) async throws -> UserQRToken {
        try await apiClient.post(MessagingGapsEndpoint.resetQRToken, bearerToken: token, as: UserQRToken.self)
    }

    public func fetchQRUserCard(source: UserQRCardSource, token: String) async throws -> QRUserCard {
        switch source {
        case .token(let qrToken):
            return try await apiClient.get(MessagingGapsEndpoint.qrCard(token: qrToken), bearerToken: token, as: QRUserCard.self)
        case .legacyUserID(let userID):
            return try await apiClient.get(MessagingGapsEndpoint.legacyQRCard(userID: userID), bearerToken: token, as: QRUserCard.self)
        }
    }

    public func fetchPrivacyExceptions(rule: PrivacyExceptionRule?, token: String) async throws -> [PrivacyExceptionList] {
        let envelope = try await apiClient.get(
            MessagingGapsEndpoint.privacyExceptions(rule: rule),
            bearerToken: token,
            as: PrivacyExceptionsEnvelope.self
        )
        guard let rule else { return envelope.rules }
        let matched = envelope.rules.filter { $0.rule == rule }
        return matched.isEmpty ? [PrivacyExceptionList(rule: rule)] : matched
    }

    public func replacePrivacyExceptions(_ list: PrivacyExceptionList, token: String) async throws -> PrivacyExceptionList {
        try await apiClient.put(
            MessagingGapsEndpoint.replacePrivacyExceptions(rule: list.rule),
            body: list,
            bearerToken: token,
            as: PrivacyExceptionList.self
        )
    }

    public func updateTranslationPreference(_ preference: RoomTranslationPreference, token: String) async throws -> RoomTranslationPreference {
        let response = try await apiClient.put(
            MessagingGapsEndpoint.translationPreference(roomID: preference.roomID),
            body: RoomTranslationPreferenceBody(mode: preference.mode.rawValue, peerLang: preference.peerLang),
            bearerToken: token,
            as: RoomTranslationPreferenceResponse.self
        )
        return RoomTranslationPreference(
            roomID: response.roomID ?? preference.roomID,
            mode: response.translateMode.flatMap(RoomTranslationMode.init(rawValue:)) ?? preference.mode,
            peerLang: response.translatePeerLang
        )
    }

    public func updateSignature(_ signature: String, token: String) async throws {
        let trimmed = signature.trimmingCharacters(in: .whitespacesAndNewlines)
        guard Self.signatureLength(trimmed) <= Self.signatureMaxLength else {
            throw NetworkFailure(kind: .invalidResponse, message: "个人简介最多 \(Self.signatureMaxLength) 个字")
        }
        try await apiClient.patchNoResponse(MessagingGapsEndpoint.updateProfile, body: SignaturePatch(signature: trimmed), bearerToken: token)
    }

    public func fetchSignature(userID: String, token: String) async throws -> String? {
        let envelope = try await apiClient.get(MessagingGapsEndpoint.userDetail(userID: userID), bearerToken: token, as: UserSignatureEnvelope.self)
        let trimmed = envelope.signature?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        return trimmed.isEmpty ? nil : trimmed
    }
}

// MARK: - 错误码

public extension NetworkFailure {
    /// 对方已注销账号，不能再发送（HTTP 403 / 40306，019 FR-015）。
    static let peerAccountDeletedCode = 40306
    /// 二维码已失效（HTTP 404 / 40411，019 FR-023）。
    static let qrCodeInvalidCode = 40411
    /// 消息运行模式冲突（relay_only 下服务端不能删除，HTTP 409 / 40902）。
    static let messageRuntimeConflictCode = 40902

    var isPeerAccountDeleted: Bool { serverCode == Self.peerAccountDeletedCode }
    var isQRCodeInvalid: Bool { serverCode == Self.qrCodeInvalidCode }
    var isMessageRuntimeConflict: Bool { serverCode == Self.messageRuntimeConflictCode || statusCode == 409 }
}

// MARK: - 实时事件

/// 019 新增的本人设备事件（`messages_hidden`、`chat_deleted`）与扩展字段（`message_update`、`room_history_cleared`）的解析。
public enum MessagingGapsEvent: Equatable, Sendable {
    /// 本人“仅自己删除”了消息。
    case messagesHidden(roomID: String, messageIDs: [String])
    /// 本人删除了聊天。
    case chatDeleted(roomID: String, deletedAt: Date?, forBoth: Bool, leftGroup: Bool)

    public init?(event: WebSocketServerEvent) {
        switch event.type {
        case "messages_hidden":
            guard let roomID = event.stringValue(for: "room_id"), !roomID.isEmpty else { return nil }
            var ids: [String] = []
            if case .array(let items)? = event["message_ids"] { ids = items.compactMap(\.stringValue) }
            self = .messagesHidden(roomID: roomID, messageIDs: ids)
        case "chat_deleted":
            guard let roomID = event.stringValue(for: "room_id"), !roomID.isEmpty else { return nil }
            self = .chatDeleted(
                roomID: roomID,
                deletedAt: event.stringValue(for: "deleted_at").flatMap(UserSettingsDate.date(from:)),
                forBoth: event.boolValue(for: "for_both") ?? false,
                leftGroup: event.boolValue(for: "left_group") ?? false
            )
        default:
            return nil
        }
    }
}

/// `room_history_cleared` 的 019 字段（未带新字段时与旧版一致：`deletedReason` 为 nil、其余 false）。
public struct RoomHistoryClearedInfo: Equatable, Sendable {
    public let roomID: String
    public let clearedBy: String?
    public let clearedAt: Date?
    /// 3 清空、4 删除聊天并同时为对方删除。
    public let deletedReason: ChatMessageDeletedReason?
    public let forBoth: Bool
    /// 本接收方按权益保留原文：不清空本地历史，只插入提示。
    public let retained: Bool

    public init(
        roomID: String,
        clearedBy: String? = nil,
        clearedAt: Date? = nil,
        deletedReason: ChatMessageDeletedReason? = nil,
        forBoth: Bool = false,
        retained: Bool = false
    ) {
        self.roomID = roomID
        self.clearedBy = clearedBy
        self.clearedAt = clearedAt
        self.deletedReason = deletedReason
        self.forBoth = forBoth
        self.retained = retained
    }

    public init?(event: WebSocketServerEvent) {
        guard event.type == "room_history_cleared",
              let roomID = event.stringValue(for: "room_id")?.trimmingCharacters(in: .whitespacesAndNewlines),
              !roomID.isEmpty else { return nil }
        self.init(
            roomID: roomID,
            clearedBy: event.stringValue(for: "cleared_by").flatMap { $0.isEmpty ? nil : $0 },
            clearedAt: event.stringValue(for: "cleared_at").flatMap(UserSettingsDate.date(from:)),
            deletedReason: event["deleted_reason"]?.intValueForGaps.flatMap(ChatMessageDeletedReason.init(rawValue:)),
            forBoth: event.boolValue(for: "for_both") ?? false,
            retained: event.boolValue(for: "retained") ?? false
        )
    }
}

/// `message_update` 的撤回字段（019 带 `deleted_reason`、`deleted_by`；旧服务端只有 `recalled_by_admin`）。
public struct MessageRecallInfo: Equatable, Sendable {
    public let roomID: String
    public let messageID: String
    public let deletedReason: ChatMessageDeletedReason?
    public let deletedBy: String?
    public let recalledByAdmin: Bool

    public init(roomID: String, messageID: String, deletedReason: ChatMessageDeletedReason?, deletedBy: String?, recalledByAdmin: Bool) {
        self.roomID = roomID
        self.messageID = messageID
        self.deletedReason = deletedReason
        self.deletedBy = deletedBy
        self.recalledByAdmin = recalledByAdmin
    }

    /// 管理员撤回（任何权益都不保留原文）。
    public var isAdminRecall: Bool { recalledByAdmin || deletedReason == .recalledByAdmin }

    /// 撤回事件；编辑事件或缺 ID 时返回 nil。
    public init?(event: WebSocketServerEvent) {
        guard event.type == "message_update" else { return nil }
        let isDeleted = event.boolValue(for: "is_deleted") ?? false
        let updateType = event.stringValue(for: "update_type") ?? (isDeleted ? "deleted" : "")
        guard updateType == "deleted",
              let roomID = event.stringValue(for: "room_id"), !roomID.isEmpty,
              let messageID = event.stringValue(for: "message_id"), !messageID.isEmpty else { return nil }
        let reason = event["deleted_reason"]?.intValueForGaps.flatMap(ChatMessageDeletedReason.init(rawValue:))
        let recalledByAdmin = event.boolValue(for: "recalled_by_admin") ?? false
        self.init(
            roomID: roomID,
            messageID: messageID,
            deletedReason: reason ?? (recalledByAdmin ? .recalledByAdmin : nil),
            deletedBy: (event.stringValue(for: "deleted_by") ?? event.stringValue(for: "recalled_by")).flatMap { $0.isEmpty ? nil : $0 },
            recalledByAdmin: recalledByAdmin
        )
    }
}

extension JSONValue {
    var intValueForGaps: Int? {
        switch self {
        case .number(let value): return Int(exactly: value.rounded()) ?? Int(value)
        case .string(let value): return Int(value)
        default: return nil
        }
    }
}

extension KeyedDecodingContainer {
    func decodeLossyArrayIfPresentGaps<T: Decodable>(_ type: T.Type, forKey key: Key) -> [T]? {
        guard contains(key), (try? decodeNil(forKey: key)) == false else { return nil }
        return (try? decode(LossyDecodableArray<T>.self, forKey: key))?.elements
    }
}
