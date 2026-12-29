import Foundation
import RedCodeCore

// v4 联系人（011 T028）用到的现有接口：用户资料（含按隐私返回的手机号）与解除拉黑。
// 契约：api/src/routes.rs `GET /users/{user_id}`（只能看自己或好友，否则 403）、`DELETE /users/blocked/{user_id}`。
// 手机号字段 `phone` 是 011 FR-024 新增的可选字段，旧服务端不返回时客户端不显示手机号行。

public enum UserPrivacyAPIEndpoint: Sendable {
    public static func userDetail(userID: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/users/\(userID)")
    }
}

public protocol UserPrivacyAPIService: Sendable {
    /// `GET /users/{id}`：好友或本人的资料；`phone` 按对方隐私设置出现或缺省。
    func fetchUserDetail(userID: String, token: String) async throws -> AuthUser
    /// `DELETE /users/blocked/{id}`（与“黑名单”页同一接口）。
    func unblockUser(userID: String, token: String) async throws
}

extension FriendAPIClient: UserPrivacyAPIService {
    public func fetchUserDetail(userID: String, token: String) async throws -> AuthUser {
        try await apiClient.get(
            UserPrivacyAPIEndpoint.userDetail(userID: userID),
            bearerToken: token,
            as: AuthUser.self
        )
    }

    public func unblockUser(userID: String, token: String) async throws {
        try await apiClient.deleteNoResponse(
            AccountSecurityAPIEndpoint.unblock(userID: userID),
            bearerToken: token
        )
    }
}

/// 查询对方是否在我的黑名单里（`GET /users/blocked` 分页查找）。名片接口不返回拉黑状态，
/// 私聊信息页 / 资料页据此显示“拉黑”或“移出黑名单”（iOS 独立审查 M2）。
public protocol BlockedUserLookupService: Sendable {
    func isUserBlocked(userID: String, token: String) async throws -> Bool
}

extension FriendAPIClient: BlockedUserLookupService {
    /// 每页 100 条，最多查 10 页（1000 人）；超出时按未拉黑处理。
    public func isUserBlocked(userID: String, token: String) async throws -> Bool {
        let pageSize = 100
        for page in 0..<10 {
            let response = try await apiClient.get(
                AccountSecurityAPIEndpoint.blockedUsers(limit: pageSize, offset: page * pageSize),
                bearerToken: token,
                as: ListBlockedUsersResponse.self
            )
            if response.items.contains(where: { $0.userID == userID }) { return true }
            let fetched = (page + 1) * pageSize
            if response.items.count < pageSize || (response.total.map { fetched >= $0 } ?? false) { return false }
        }
        return false
    }
}
