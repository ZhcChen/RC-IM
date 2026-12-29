import Foundation

public struct AuthUser: Codable, Equatable, Sendable {
    public let id: String
    public let username: String
    public let email: String?
    public let nickname: String?
    public let avatarURL: String?
    public let avatarObjectKey: String?
    public let localAvatarPath: String?
    public let status: String?
    /// 手机号（011 FR-024）：账号即手机号时，`/users/{id}`、`/users/search` 按对方 `phone_visibility` 返回；
    /// 不可见、旧服务端或非手机号账号时为 nil。
    public let phone: String?
    /// 019 FR-015：对方已注销账号（`account_deleted`，仅已注销时为 true；旧服务端缺省）。
    public let accountDeleted: Bool?

    /// 已注销账号（好友列表保留并显示“已注销”）。
    public var isAccountDeleted: Bool { accountDeleted ?? false }

    public init(
        id: String,
        username: String,
        email: String? = nil,
        nickname: String? = nil,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil,
        localAvatarPath: String? = nil,
        status: String? = nil,
        phone: String? = nil,
        accountDeleted: Bool? = nil
    ) {
        self.accountDeleted = accountDeleted
        self.id = id
        self.username = username
        self.email = email
        self.nickname = nickname
        self.avatarURL = avatarURL
        self.avatarObjectKey = avatarObjectKey
        self.localAvatarPath = localAvatarPath
        self.status = status
        self.phone = phone
    }

    public var displayName: String {
        if let nickname, !nickname.isEmpty {
            return nickname
        }
        if let email, !email.isEmpty {
            return email
        }
        return username
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case username
        case email
        case nickname
        case avatarURL = "avatar_url"
        case avatarObjectKey = "avatar_object_key"
        case localAvatarPath = "local_avatar_path"
        case status
        case phone
        case accountDeleted = "account_deleted"
    }
}
