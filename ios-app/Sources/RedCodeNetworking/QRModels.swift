import Foundation

public enum QRSessionStatus: String, Equatable, Sendable {
    case pending
    case confirmed
    case cancelled
    case expired
    case unknown

    public init(serverValue: String) {
        self = QRSessionStatus(rawValue: serverValue.lowercased()) ?? .unknown
    }
}

/// `GET /auth/qr/sessions/{qr_id}` 响应（camelCase）。
public struct QRSessionStatusInfo: Decodable, Equatable, Sendable {
    public let status: QRSessionStatus
    public let loginCode: String?

    public init(status: QRSessionStatus, loginCode: String? = nil) {
        self.status = status
        self.loginCode = loginCode
    }

    private enum CodingKeys: String, CodingKey {
        case status
        case loginCode
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        status = QRSessionStatus(serverValue: try container.decode(String.self, forKey: .status))
        loginCode = try container.decodeIfPresent(String.self, forKey: .loginCode)
    }
}

/// `POST /auth/qr/sessions/{qr_id}/confirm` 请求体（snake_case）。
public struct QRConfirmPayload: Encodable, Equatable, Sendable {
    public let deviceName: String?
    public let platform: String?

    public init(deviceName: String?, platform: String?) {
        self.deviceName = Self.normalized(deviceName)
        self.platform = Self.normalized(platform)
    }

    private static func normalized(_ value: String?) -> String? {
        guard let trimmed = value?.trimmingCharacters(in: .whitespacesAndNewlines), !trimmed.isEmpty else { return nil }
        return trimmed
    }

    private enum CodingKeys: String, CodingKey {
        case deviceName = "device_name"
        case platform
    }
}

struct QRActionResponse: Decodable, Equatable, Sendable {
    let success: Bool
}

public enum UserCardPendingDirection: String, Equatable, Sendable {
    case incoming
    case outgoing
}

/// `GET /users/{id}/card`：扫码加好友用的最小公开名片（snake_case）。
public struct QRUserCard: Decodable, Equatable, Sendable {
    public let id: String
    public let nickname: String
    public let username: String
    public let avatarURL: String?
    public let isFriend: Bool
    public let isSelf: Bool
    public let hasPendingRequest: Bool
    public let pendingDirection: UserCardPendingDirection?
    /// 019 FR-022：个人简介（本人或好友可见；陌生人、未设置时为 nil）。
    public var signature: String?
    /// 019 FR-015：对方已注销（`account_deleted`）。
    public var accountDeleted = false

    public init(
        id: String,
        nickname: String,
        username: String,
        avatarURL: String? = nil,
        isFriend: Bool = false,
        isSelf: Bool = false,
        hasPendingRequest: Bool = false,
        pendingDirection: UserCardPendingDirection? = nil,
        signature: String? = nil
    ) {
        self.signature = signature
        self.id = id
        self.nickname = nickname
        self.username = username
        self.avatarURL = avatarURL
        self.isFriend = isFriend
        self.isSelf = isSelf
        self.hasPendingRequest = hasPendingRequest
        self.pendingDirection = pendingDirection
    }

    public var displayName: String {
        let trimmed = nickname.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? username : trimmed
    }

    private enum CodingKeys: String, CodingKey {
        case id, nickname, username
        case avatarURL = "avatar_url"
        case isFriend = "is_friend"
        case isSelf = "is_self"
        case hasPendingRequest = "has_pending_request"
        case pendingDirection = "pending_direction"
        case signature
        case accountDeleted = "account_deleted"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = try c.decode(String.self, forKey: .id)
        username = try c.decode(String.self, forKey: .username)
        nickname = try c.decodeIfPresent(String.self, forKey: .nickname) ?? username
        avatarURL = try c.decodeIfPresent(String.self, forKey: .avatarURL)
        isFriend = try c.decodeIfPresent(Bool.self, forKey: .isFriend) ?? false
        isSelf = try c.decodeIfPresent(Bool.self, forKey: .isSelf) ?? false
        hasPendingRequest = try c.decodeIfPresent(Bool.self, forKey: .hasPendingRequest) ?? false
        let signature = ((try? c.decodeIfPresent(String.self, forKey: .signature)) ?? nil)?
            .trimmingCharacters(in: .whitespacesAndNewlines)
        self.signature = (signature?.isEmpty ?? true) ? nil : signature
        accountDeleted = ((try? c.decodeIfPresent(Bool.self, forKey: .accountDeleted)) ?? nil) ?? false
        pendingDirection = (try c.decodeIfPresent(String.self, forKey: .pendingDirection))
            .flatMap { UserCardPendingDirection(rawValue: $0.lowercased()) }
    }
}
