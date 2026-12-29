import Foundation

// 群组扩展接口模型：公告 / 目录 / 邀请 / 加群状态 / 转让群主。
// 字段以 api/src/handlers/{group_announcement,group_management,room}.rs 的序列化结构为准，对齐 Android RoomDTOs.kt。

enum GroupExtrasDate {
    static func parse(_ value: String?) -> Date? {
        guard let value, !value.isEmpty else { return nil }
        let fractional = ISO8601DateFormatter()
        fractional.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        if let date = fractional.date(from: value) { return date }
        let plain = ISO8601DateFormatter()
        plain.formatOptions = [.withInternetDateTime]
        return plain.date(from: value)
    }
}

/// 群公告（`/rooms/{id}/announcement`，服务端使用 camelCase 字段）。
public struct GroupAnnouncement: Decodable, Equatable, Sendable {
    public let roomID: String
    public let content: String
    public let createdBy: String
    public let updatedBy: String
    public let createdAt: Date?
    public let updatedAt: Date?

    public init(
        roomID: String,
        content: String,
        createdBy: String = "",
        updatedBy: String = "",
        createdAt: Date? = nil,
        updatedAt: Date? = nil
    ) {
        self.roomID = roomID
        self.content = content
        self.createdBy = createdBy
        self.updatedBy = updatedBy
        self.createdAt = createdAt
        self.updatedAt = updatedAt
    }

    private enum CodingKeys: String, CodingKey {
        case roomID = "roomId"
        case content
        case createdBy
        case updatedBy
        case createdAt
        case updatedAt
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        roomID = try container.decode(String.self, forKey: .roomID)
        content = try container.decode(String.self, forKey: .content)
        createdBy = try container.decodeIfPresent(String.self, forKey: .createdBy) ?? ""
        updatedBy = try container.decodeIfPresent(String.self, forKey: .updatedBy) ?? ""
        createdAt = GroupExtrasDate.parse(try container.decodeIfPresent(String.self, forKey: .createdAt))
        updatedAt = GroupExtrasDate.parse(try container.decodeIfPresent(String.self, forKey: .updatedAt))
    }
}

struct UpdateGroupAnnouncementRequest: Encodable, Equatable, Sendable {
    let content: String
}

/// `/groups/directory` 条目：当前账号所在的群及收藏状态。
public struct GroupDirectoryEntry: Decodable, Equatable, Identifiable, Sendable {
    public var id: String { roomID }

    public let roomID: String
    public let name: String
    public let description: String?
    public let avatarURL: String?
    public let avatarObjectKey: String?
    public let memberCount: Int
    public let isFavorited: Bool
    public let favoritedAt: Date?

    public init(
        roomID: String,
        name: String,
        description: String? = nil,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil,
        memberCount: Int = 0,
        isFavorited: Bool = false,
        favoritedAt: Date? = nil
    ) {
        self.roomID = roomID
        self.name = name
        self.description = description
        self.avatarURL = avatarURL
        self.avatarObjectKey = avatarObjectKey
        self.memberCount = memberCount
        self.isFavorited = isFavorited
        self.favoritedAt = favoritedAt
    }

    private enum CodingKeys: String, CodingKey {
        case roomID = "room_id"
        case name
        case description
        case avatarURL = "avatar_url"
        case avatarObjectKey = "avatar_object_key"
        case memberCount = "member_count"
        case isFavorited = "is_favorited"
        case favoritedAt = "favorited_at"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        roomID = try container.decode(String.self, forKey: .roomID)
        name = try container.decodeIfPresent(String.self, forKey: .name) ?? ""
        description = try container.decodeIfPresent(String.self, forKey: .description)
        avatarURL = try container.decodeIfPresent(String.self, forKey: .avatarURL)
        avatarObjectKey = try container.decodeIfPresent(String.self, forKey: .avatarObjectKey)
        memberCount = try container.decodeIfPresent(Int.self, forKey: .memberCount) ?? 0
        isFavorited = try container.decodeIfPresent(Bool.self, forKey: .isFavorited) ?? false
        favoritedAt = GroupExtrasDate.parse(try container.decodeIfPresent(String.self, forKey: .favoritedAt))
    }

    public func replacing(isFavorited: Bool) -> GroupDirectoryEntry {
        GroupDirectoryEntry(
            roomID: roomID, name: name, description: description, avatarURL: avatarURL,
            avatarObjectKey: avatarObjectKey, memberCount: memberCount, isFavorited: isFavorited,
            favoritedAt: isFavorited ? favoritedAt : nil
        )
    }
}

public struct GroupDirectoryFavoriteResult: Decodable, Equatable, Sendable {
    public let roomID: String
    public let isFavorited: Bool
    public let favoritedAt: Date?

    public init(roomID: String, isFavorited: Bool, favoritedAt: Date? = nil) {
        self.roomID = roomID
        self.isFavorited = isFavorited
        self.favoritedAt = favoritedAt
    }

    private enum CodingKeys: String, CodingKey {
        case roomID = "room_id"
        case isFavorited = "is_favorited"
        case favoritedAt = "favorited_at"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        roomID = try container.decode(String.self, forKey: .roomID)
        isFavorited = try container.decodeIfPresent(Bool.self, forKey: .isFavorited) ?? false
        favoritedAt = GroupExtrasDate.parse(try container.decodeIfPresent(String.self, forKey: .favoritedAt))
    }
}

public enum GroupInvitationStatus: String, Equatable, Sendable {
    case pending
    case accepted
    case declined
    case expired

    /// 兼容服务端数字（0..3）与字符串（大小写不敏感）两种表示。
    static func decode(from container: SingleValueDecodingContainer) -> GroupInvitationStatus {
        if let intValue = try? container.decode(Int.self) {
            switch intValue {
            case 1: return .accepted
            case 2: return .declined
            case 3: return .expired
            default: return .pending
            }
        }
        let raw = (try? container.decode(String.self))?.lowercased() ?? "pending"
        switch raw {
        case "1", "accepted": return .accepted
        case "2", "declined": return .declined
        case "3", "expired": return .expired
        default: return .pending
        }
    }
}

private struct FlexibleInvitationStatus: Decodable {
    let value: GroupInvitationStatus

    init(from decoder: Decoder) throws {
        value = GroupInvitationStatus.decode(from: try decoder.singleValueContainer())
    }
}

/// 群邀请。同时兼容「我收到的邀请」（带群名/邀请人名）与「创建邀请」的返回。
public struct GroupInvitation: Decodable, Equatable, Identifiable, Sendable {
    public let id: String
    public let roomID: String
    public let roomName: String?
    public let roomAvatarURL: String?
    public let inviterID: String
    public let inviterName: String?
    public let inviteeID: String
    public let message: String?
    public let status: GroupInvitationStatus
    public let invitedAt: Date?
    public let respondedAt: Date?
    public let expiresAt: Date?

    public init(
        id: String,
        roomID: String,
        roomName: String? = nil,
        roomAvatarURL: String? = nil,
        inviterID: String,
        inviterName: String? = nil,
        inviteeID: String,
        message: String? = nil,
        status: GroupInvitationStatus = .pending,
        invitedAt: Date? = nil,
        respondedAt: Date? = nil,
        expiresAt: Date? = nil
    ) {
        self.id = id
        self.roomID = roomID
        self.roomName = roomName
        self.roomAvatarURL = roomAvatarURL
        self.inviterID = inviterID
        self.inviterName = inviterName
        self.inviteeID = inviteeID
        self.message = message
        self.status = status
        self.invitedAt = invitedAt
        self.respondedAt = respondedAt
        self.expiresAt = expiresAt
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case roomID = "room_id"
        case roomName = "room_name"
        case roomAvatarURL = "room_avatar_url"
        case inviterID = "inviter_id"
        case inviterName = "inviter_name"
        case inviteeID = "invitee_id"
        case message
        case status
        case invitedAt = "invited_at"
        case respondedAt = "responded_at"
        case expiresAt = "expires_at"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decode(String.self, forKey: .id)
        roomID = try container.decode(String.self, forKey: .roomID)
        roomName = try container.decodeIfPresent(String.self, forKey: .roomName)
        roomAvatarURL = try container.decodeIfPresent(String.self, forKey: .roomAvatarURL)
        inviterID = try container.decode(String.self, forKey: .inviterID)
        inviterName = try container.decodeIfPresent(String.self, forKey: .inviterName)
        inviteeID = try container.decode(String.self, forKey: .inviteeID)
        message = try container.decodeIfPresent(String.self, forKey: .message)
        status = (try container.decodeIfPresent(FlexibleInvitationStatus.self, forKey: .status))?.value ?? .pending
        invitedAt = GroupExtrasDate.parse(try container.decodeIfPresent(String.self, forKey: .invitedAt))
        respondedAt = GroupExtrasDate.parse(try container.decodeIfPresent(String.self, forKey: .respondedAt))
        expiresAt = GroupExtrasDate.parse(try container.decodeIfPresent(String.self, forKey: .expiresAt))
    }

    public func replacing(status: GroupInvitationStatus) -> GroupInvitation {
        GroupInvitation(
            id: id, roomID: roomID, roomName: roomName, roomAvatarURL: roomAvatarURL,
            inviterID: inviterID, inviterName: inviterName, inviteeID: inviteeID, message: message,
            status: status, invitedAt: invitedAt, respondedAt: respondedAt, expiresAt: expiresAt
        )
    }
}

struct GroupInvitationListResponse: Decodable, Sendable {
    let invitations: [GroupInvitation]
}

struct RespondGroupInvitationRequest: Encodable, Equatable, Sendable {
    let status: String
}

/// 加群页使用的群简要信息（`/rooms/{id}/join-status` 的 room）。
public struct GroupJoinRoom: Decodable, Equatable, Sendable {
    public let id: String
    public let name: String
    public let description: String?
    public let roomType: String

    public init(id: String, name: String, description: String? = nil, roomType: String = "group") {
        self.id = id
        self.name = name
        self.description = description
        self.roomType = roomType
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case name
        case description
        case roomType = "room_type"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decode(String.self, forKey: .id)
        name = try container.decodeIfPresent(String.self, forKey: .name) ?? ""
        description = try container.decodeIfPresent(String.self, forKey: .description)
        roomType = try container.decodeIfPresent(String.self, forKey: .roomType) ?? "group"
    }
}

public struct GroupJoinStatus: Decodable, Equatable, Sendable {
    public let room: GroupJoinRoom
    public let isMember: Bool
    public let joinApprovalRequired: Bool
    public let request: GroupJoinRequest?

    public init(room: GroupJoinRoom, isMember: Bool, joinApprovalRequired: Bool, request: GroupJoinRequest? = nil) {
        self.room = room
        self.isMember = isMember
        self.joinApprovalRequired = joinApprovalRequired
        self.request = request
    }

    private enum CodingKeys: String, CodingKey {
        case room
        case isMember = "is_member"
        case joinApprovalRequired = "join_approval_required"
        case request
    }

    public func replacing(isMember: Bool) -> GroupJoinStatus {
        GroupJoinStatus(room: room, isMember: isMember, joinApprovalRequired: joinApprovalRequired, request: request)
    }

    public func replacing(request: GroupJoinRequest?) -> GroupJoinStatus {
        GroupJoinStatus(room: room, isMember: isMember, joinApprovalRequired: joinApprovalRequired, request: request)
    }
}

public struct TransferRoomOwnerResult: Decodable, Equatable, Sendable {
    public let roomID: String
    public let ownerID: String

    public init(roomID: String, ownerID: String) {
        self.roomID = roomID
        self.ownerID = ownerID
    }

    private enum CodingKeys: String, CodingKey {
        case roomID = "room_id"
        case ownerID = "owner_id"
    }
}

struct TransferRoomOwnerRequest: Encodable, Equatable, Sendable {
    let newOwnerID: String

    private enum CodingKeys: String, CodingKey {
        case newOwnerID = "new_owner_id"
    }
}

/// `POST /rooms/{room_id}/bans` 请求体；空的 `reason` / `duration_days` 不编码（服务端按永久封禁处理）。
struct BanGroupUserRequest: Encodable, Equatable, Sendable {
    let userID: String
    let reason: String?
    let durationDays: Int?

    private enum CodingKeys: String, CodingKey {
        case userID = "user_id"
        case reason
        case durationDays = "duration_days"
    }
}

/// 封禁名单中的一项（`GET /rooms/{room_id}/bans`，snake_case）。`expiresAt == nil` 表示永久封禁。
public struct GroupBan: Decodable, Equatable, Identifiable, Sendable {
    public let userID: String
    public let username: String
    public let nickname: String?
    public let avatarURL: String?
    public let avatarObjectKey: String?
    public let bannedBy: String
    public let bannedByUsername: String?
    public let bannedByNickname: String?
    public let reason: String?
    public let bannedAt: Date?
    public let expiresAt: Date?

    public var id: String { userID }

    /// 昵称优先，其次用户名；服务端已按查看者对手机号账号脱敏。
    public var displayName: String {
        Self.firstNonBlank(nickname, username) ?? userID
    }

    /// 封禁操作者的显示名；服务端没给出名字时为 nil。
    public var operatorName: String? {
        Self.firstNonBlank(bannedByNickname, bannedByUsername)
    }

    public var isPermanent: Bool { expiresAt == nil }

    public init(
        userID: String,
        username: String = "",
        nickname: String? = nil,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil,
        bannedBy: String = "",
        bannedByUsername: String? = nil,
        bannedByNickname: String? = nil,
        reason: String? = nil,
        bannedAt: Date? = nil,
        expiresAt: Date? = nil
    ) {
        self.userID = userID
        self.username = username
        self.nickname = nickname
        self.avatarURL = avatarURL
        self.avatarObjectKey = avatarObjectKey
        self.bannedBy = bannedBy
        self.bannedByUsername = bannedByUsername
        self.bannedByNickname = bannedByNickname
        self.reason = reason
        self.bannedAt = bannedAt
        self.expiresAt = expiresAt
    }

    private enum CodingKeys: String, CodingKey {
        case userID = "user_id"
        case username
        case nickname
        case avatarURL = "avatar_url"
        case avatarObjectKey = "avatar_object_key"
        case bannedBy = "banned_by"
        case bannedByUsername = "banned_by_username"
        case bannedByNickname = "banned_by_nickname"
        case reason
        case bannedAt = "banned_at"
        case expiresAt = "expires_at"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        userID = try container.decode(String.self, forKey: .userID)
        username = try container.decodeIfPresent(String.self, forKey: .username) ?? ""
        nickname = try container.decodeIfPresent(String.self, forKey: .nickname)
        avatarURL = try container.decodeIfPresent(String.self, forKey: .avatarURL)
        avatarObjectKey = try container.decodeIfPresent(String.self, forKey: .avatarObjectKey)
        bannedBy = try container.decodeIfPresent(String.self, forKey: .bannedBy) ?? ""
        bannedByUsername = try container.decodeIfPresent(String.self, forKey: .bannedByUsername)
        bannedByNickname = try container.decodeIfPresent(String.self, forKey: .bannedByNickname)
        reason = try container.decodeIfPresent(String.self, forKey: .reason)
        bannedAt = GroupExtrasDate.parse(try container.decodeIfPresent(String.self, forKey: .bannedAt))
        expiresAt = GroupExtrasDate.parse(try container.decodeIfPresent(String.self, forKey: .expiresAt))
    }

    private static func firstNonBlank(_ values: String?...) -> String? {
        for value in values {
            if let trimmed = value?.trimmingCharacters(in: .whitespacesAndNewlines), !trimmed.isEmpty {
                return trimmed
            }
        }
        return nil
    }
}

/// 封禁名单的一页：`next_cursor` 为不透明字符串，原样回传即可。
public struct GroupBanPage: Decodable, Equatable, Sendable {
    public let bans: [GroupBan]
    public let total: Int
    public let nextCursor: String?
    public let hasMore: Bool

    public init(bans: [GroupBan], total: Int? = nil, nextCursor: String? = nil, hasMore: Bool = false) {
        self.bans = bans
        self.total = total ?? bans.count
        self.nextCursor = nextCursor
        self.hasMore = hasMore
    }

    private enum CodingKeys: String, CodingKey {
        case bans
        case total
        case nextCursor = "next_cursor"
        case hasMore = "has_more"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        bans = try container.decodeIfPresent([GroupBan].self, forKey: .bans) ?? []
        total = try container.decodeIfPresent(Int.self, forKey: .total) ?? bans.count
        let cursor = try container.decodeIfPresent(String.self, forKey: .nextCursor)
        nextCursor = (cursor?.isEmpty ?? true) ? nil : cursor
        hasMore = try container.decodeIfPresent(Bool.self, forKey: .hasMore) ?? (nextCursor != nil)
    }
}
