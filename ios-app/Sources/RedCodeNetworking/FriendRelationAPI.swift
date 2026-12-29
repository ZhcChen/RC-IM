import Foundation

// 好友关系扩展接口：名片、备注、撤回申请、拉黑。
// 契约来自 api/src/routes.rs 与 handlers（user::get_user_card / friend::update_friend_remark /
// friend::withdraw_friend_request / user_block::block_user），Android 对照 data/contacts/FriendAPIEndpoint.kt。

public enum FriendRelationAPIEndpoint: Sendable {
    public static func userCard(userID: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/users/\(userID)/card")
    }

    public static func updateFriendRemark(friendUserID: String) -> APIEndpoint {
        APIEndpoint(method: .patch, path: "/friends/\(friendUserID)/remark")
    }

    public static func withdrawFriendRequest(requestID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/friends/requests/\(requestID)/withdraw")
    }

    public static let blockUser = APIEndpoint(method: .post, path: "/users/blocked")
}

/// 待处理好友申请相对当前用户的方向。
public enum PendingRequestDirection: String, Equatable, Sendable {
    case incoming
    case outgoing
}

/// `GET /users/{id}/card`：陌生人也可查询的最小公开名片。
public struct UserCard: Decodable, Equatable, Identifiable, Sendable {
    public let id: String
    public let nickname: String?
    public let username: String
    /// 稳定头像路径（`/users/{id}/avatar`），未设置头像时为 nil。
    public let avatarURL: String?
    public let isFriend: Bool
    public let isSelf: Bool
    public let hasPendingRequest: Bool
    public let pendingDirection: PendingRequestDirection?
    /// 019 FR-015：对方已注销（`account_deleted`，旧服务端缺省 false）。
    public var accountDeleted = false

    public init(
        id: String,
        nickname: String? = nil,
        username: String,
        avatarURL: String? = nil,
        isFriend: Bool = false,
        isSelf: Bool = false,
        hasPendingRequest: Bool = false,
        pendingDirection: PendingRequestDirection? = nil
    ) {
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
        if let nickname = nickname?.trimmingCharacters(in: .whitespacesAndNewlines), !nickname.isEmpty {
            return nickname
        }
        return username
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case nickname
        case username
        case avatarURL = "avatar_url"
        case isFriend = "is_friend"
        case isSelf = "is_self"
        case hasPendingRequest = "has_pending_request"
        case pendingDirection = "pending_direction"
        case accountDeleted = "account_deleted"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        accountDeleted = ((try? container.decodeIfPresent(Bool.self, forKey: .accountDeleted)) ?? nil) ?? false
        id = try container.decode(String.self, forKey: .id)
        nickname = try container.decodeIfPresent(String.self, forKey: .nickname)
        username = try container.decodeIfPresent(String.self, forKey: .username) ?? id
        avatarURL = try container.decodeIfPresent(String.self, forKey: .avatarURL)
        isFriend = try container.decodeIfPresent(Bool.self, forKey: .isFriend) ?? false
        isSelf = try container.decodeIfPresent(Bool.self, forKey: .isSelf) ?? false
        let pending = try container.decodeIfPresent(Bool.self, forKey: .hasPendingRequest) ?? false
        hasPendingRequest = pending
        let rawDirection = try container.decodeIfPresent(String.self, forKey: .pendingDirection)?.lowercased()
        if !pending {
            pendingDirection = nil
        } else {
            pendingDirection = rawDirection == "incoming" ? .incoming : .outgoing
        }
    }
}

public struct UpdateFriendRemarkPayload: Encodable, Equatable, Sendable {
    public let remark: String?

    /// 空白备注视为清除备注（服务端 `remark: null`）。
    public init(remark: String?) {
        let trimmed = remark?.trimmingCharacters(in: .whitespacesAndNewlines)
        self.remark = (trimmed?.isEmpty ?? true) ? nil : trimmed
    }

    private enum CodingKeys: String, CodingKey { case remark }

    public func encode(to encoder: Encoder) throws {
        var container = encoder.container(keyedBy: CodingKeys.self)
        try container.encode(remark, forKey: .remark)
    }
}

public struct UpdateFriendRemarkResult: Decodable, Equatable, Sendable {
    public let remark: String?

    public init(remark: String?) {
        self.remark = remark
    }
}

public struct BlockUserPayload: Encodable, Equatable, Sendable {
    public let userID: String

    public init(userID: String) {
        self.userID = userID.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    private enum CodingKeys: String, CodingKey { case userID = "user_id" }
}

private struct BlockUserResult: Decodable, Sendable {
    let success: Bool?
}

public protocol FriendRelationAPIService: Sendable {
    func fetchUserCard(userID: String, token: String) async throws -> UserCard
    func updateFriendRemark(friendUserID: String, remark: String?, token: String) async throws -> UpdateFriendRemarkResult
    func withdrawFriendRequest(requestID: String, token: String) async throws -> FriendRequestInfo
    func blockUser(userID: String, token: String) async throws
}

extension FriendAPIClient: FriendRelationAPIService {
    public func fetchUserCard(userID: String, token: String) async throws -> UserCard {
        try await apiClient.get(
            FriendRelationAPIEndpoint.userCard(userID: userID),
            bearerToken: token,
            as: UserCard.self
        )
    }

    public func updateFriendRemark(
        friendUserID: String,
        remark: String?,
        token: String
    ) async throws -> UpdateFriendRemarkResult {
        try await apiClient.patch(
            FriendRelationAPIEndpoint.updateFriendRemark(friendUserID: friendUserID),
            body: UpdateFriendRemarkPayload(remark: remark),
            bearerToken: token,
            as: UpdateFriendRemarkResult.self
        )
    }

    public func withdrawFriendRequest(requestID: String, token: String) async throws -> FriendRequestInfo {
        try await apiClient.post(
            FriendRelationAPIEndpoint.withdrawFriendRequest(requestID: requestID),
            bearerToken: token,
            as: FriendRequestInfo.self
        )
    }

    public func blockUser(userID: String, token: String) async throws {
        _ = try await apiClient.post(
            FriendRelationAPIEndpoint.blockUser,
            body: BlockUserPayload(userID: userID),
            bearerToken: token,
            as: BlockUserResult.self
        )
    }
}
