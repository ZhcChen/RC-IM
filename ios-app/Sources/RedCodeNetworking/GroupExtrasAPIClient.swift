import Foundation
import RedCodeCore

public enum GroupExtrasAPIEndpoint: Sendable {
    public static let directory = APIEndpoint(method: .get, path: "/groups/directory")

    public static func receivedInvitations(status: String? = nil) -> APIEndpoint {
        var items: [URLQueryItem] = []
        if let status, !status.isEmpty {
            items.append(URLQueryItem(name: "status", value: status))
        }
        return APIEndpoint(method: .get, path: "/group-invitations", queryItems: items)
    }

    public static func directoryFavorite(roomID: String, favorited: Bool) -> APIEndpoint {
        APIEndpoint(method: favorited ? .post : .delete, path: "/rooms/\(roomID)/directory-favorite")
    }

    public static func respondInvitation(roomID: String, invitationID: String) -> APIEndpoint {
        APIEndpoint(method: .patch, path: "/rooms/\(roomID)/invitations/\(invitationID)/respond")
    }

    public static func inviteApprovals(roomID: String, status: String) -> APIEndpoint {
        APIEndpoint(
            method: .get,
            path: "/rooms/\(roomID)/invite-approvals",
            queryItems: [URLQueryItem(name: "status", value: status)]
        )
    }

    public static func reviewInviteApproval(roomID: String, approvalID: String, approve: Bool) -> APIEndpoint {
        APIEndpoint(
            method: .post,
            path: "/rooms/\(roomID)/invite-approvals/\(approvalID)/\(approve ? "approve" : "reject")"
        )
    }

    public static func announcement(roomID: String, method: HTTPMethod = .get) -> APIEndpoint {
        APIEndpoint(method: method, path: "/rooms/\(roomID)/announcement")
    }

    public static func joinStatus(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/rooms/\(roomID)/join-status")
    }

    public static func join(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/join")
    }

    public static func transfer(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/transfer")
    }

    public static func bans(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/bans")
    }

    /// `GET /rooms/{id}/bans`：`limit` 1–100（服务端默认 50），`cursor` 为上一页的 `next_cursor`。
    public static func banList(roomID: String, limit: Int?, cursor: String?) -> APIEndpoint {
        var items: [URLQueryItem] = []
        if let limit { items.append(URLQueryItem(name: "limit", value: String(min(max(limit, 1), 100)))) }
        if let cursor, !cursor.isEmpty { items.append(URLQueryItem(name: "cursor", value: cursor)) }
        return APIEndpoint(method: .get, path: "/rooms/\(roomID)/bans", queryItems: items)
    }

    public static func ban(roomID: String, bannedUserID: String) -> APIEndpoint {
        APIEndpoint(method: .delete, path: "/rooms/\(roomID)/bans/\(bannedUserID)")
    }
}

/// 群组扩展接口（对齐 Android RoomRemoteDataSource 中公告/目录/邀请/加群/转让部分）。
/// 单独成协议，避免已有 `RoomAPIService` 的实现与测试替身被迫同步修改。
public protocol GroupExtrasAPIService: Sendable {
    func listGroupDirectory(token: String) async throws -> [GroupDirectoryEntry]
    func setDirectoryFavorite(roomID: String, favorited: Bool, token: String) async throws -> GroupDirectoryFavoriteResult
    func listReceivedInvitations(status: String?, token: String) async throws -> [GroupInvitation]
    func createInvitations(roomID: String, userIDs: [String], message: String?, token: String) async throws -> GroupInvitationsResult
    /// `status`：pending | approved | rejected | all。
    func listInviteApprovals(roomID: String, status: String, token: String) async throws -> [GroupInviteApproval]
    func approveInviteApproval(roomID: String, approvalID: String, token: String) async throws -> GroupInviteApprovalReviewResult
    func rejectInviteApproval(roomID: String, approvalID: String, reason: String?, token: String) async throws -> GroupInviteApprovalReviewResult
    func respondToInvitation(roomID: String, invitationID: String, accepted: Bool, token: String) async throws
    /// 无公告时返回 nil（服务端为 404「群公告不存在」）；其它错误原样抛出。
    func fetchAnnouncement(roomID: String, token: String) async throws -> GroupAnnouncement?
    func updateAnnouncement(roomID: String, content: String, token: String) async throws -> GroupAnnouncement
    func deleteAnnouncement(roomID: String, token: String) async throws
    func fetchJoinStatus(roomID: String, token: String) async throws -> GroupJoinStatus
    func joinGroup(roomID: String, token: String) async throws
    func transferOwner(roomID: String, newOwnerID: String, token: String) async throws -> TransferRoomOwnerResult
    func updateRuleOrder(roomID: String, ruleID: String, orderIndex: Int, token: String) async throws -> GroupRule
    /// 封禁成员：服务端把对方移出群并禁止再加入（仅群主/管理员，只能封禁普通成员）；成功返回 204。
    /// `durationDays` 为空或 ≤ 0 表示永久。
    func banUser(roomID: String, userID: String, reason: String?, durationDays: Int?, token: String) async throws
    /// 解除封禁（204）；目标未被封禁时服务端返回 404。
    func unbanUser(roomID: String, userID: String, token: String) async throws
    /// 封禁名单分页（仅群主/管理员，普通成员 403）；只含仍生效的封禁。
    func listBans(roomID: String, limit: Int?, cursor: String?, token: String) async throws -> GroupBanPage
}

public enum GroupAnnouncementFailure {
    /// 服务端对「该群尚无公告」返回 404「群公告不存在」；房间不存在等其它 404 不算。
    public static func isMissing(_ failure: NetworkFailure) -> Bool {
        failure.statusCode == 404 && failure.message.contains("群公告不存在")
    }
}

extension RoomAPIClient: GroupExtrasAPIService {
    public func listGroupDirectory(token: String) async throws -> [GroupDirectoryEntry] {
        try await apiClient.get(GroupExtrasAPIEndpoint.directory, bearerToken: token, as: [GroupDirectoryEntry].self)
    }

    public func setDirectoryFavorite(
        roomID: String,
        favorited: Bool,
        token: String
    ) async throws -> GroupDirectoryFavoriteResult {
        let endpoint = GroupExtrasAPIEndpoint.directoryFavorite(roomID: roomID, favorited: favorited)
        if favorited {
            return try await apiClient.post(endpoint, bearerToken: token, as: GroupDirectoryFavoriteResult.self)
        }
        return try await apiClient.delete(endpoint, bearerToken: token, as: GroupDirectoryFavoriteResult.self)
    }

    public func listReceivedInvitations(status: String?, token: String) async throws -> [GroupInvitation] {
        try await apiClient.get(
            GroupExtrasAPIEndpoint.receivedInvitations(status: status),
            bearerToken: token,
            as: GroupInvitationListResponse.self
        ).invitations
    }

    public func createInvitations(
        roomID: String,
        userIDs: [String],
        message: String?,
        token: String
    ) async throws -> GroupInvitationsResult {
        try await apiClient.post(
            RoomAPIEndpoint.invitations(roomID: roomID),
            body: CreateInvitationsRequest(userIDs: userIDs, message: message),
            bearerToken: token,
            as: GroupInvitationsResult.self
        )
    }

    public func listInviteApprovals(roomID: String, status: String, token: String) async throws -> [GroupInviteApproval] {
        try await apiClient.get(
            GroupExtrasAPIEndpoint.inviteApprovals(roomID: roomID, status: status),
            bearerToken: token,
            as: GroupInviteApprovalListResponse.self
        ).approvals
    }

    public func approveInviteApproval(
        roomID: String,
        approvalID: String,
        token: String
    ) async throws -> GroupInviteApprovalReviewResult {
        try await apiClient.post(
            GroupExtrasAPIEndpoint.reviewInviteApproval(roomID: roomID, approvalID: approvalID, approve: true),
            bearerToken: token,
            as: GroupInviteApprovalReviewResult.self
        )
    }

    public func rejectInviteApproval(
        roomID: String,
        approvalID: String,
        reason: String?,
        token: String
    ) async throws -> GroupInviteApprovalReviewResult {
        let trimmed = reason?.trimmingCharacters(in: .whitespacesAndNewlines)
        return try await apiClient.post(
            GroupExtrasAPIEndpoint.reviewInviteApproval(roomID: roomID, approvalID: approvalID, approve: false),
            body: RejectInviteApprovalRequest(reason: (trimmed?.isEmpty ?? true) ? nil : trimmed),
            bearerToken: token,
            as: GroupInviteApprovalReviewResult.self
        )
    }

    public func respondToInvitation(roomID: String, invitationID: String, accepted: Bool, token: String) async throws {
        try await apiClient.patchNoResponse(
            GroupExtrasAPIEndpoint.respondInvitation(roomID: roomID, invitationID: invitationID),
            body: RespondGroupInvitationRequest(status: accepted ? "accepted" : "declined"),
            bearerToken: token
        )
    }

    public func fetchAnnouncement(roomID: String, token: String) async throws -> GroupAnnouncement? {
        do {
            return try await apiClient.get(
                GroupExtrasAPIEndpoint.announcement(roomID: roomID),
                bearerToken: token,
                as: GroupAnnouncement.self
            )
        } catch let failure as NetworkFailure where GroupAnnouncementFailure.isMissing(failure) {
            return nil
        }
    }

    public func updateAnnouncement(roomID: String, content: String, token: String) async throws -> GroupAnnouncement {
        try await apiClient.patch(
            GroupExtrasAPIEndpoint.announcement(roomID: roomID, method: .put),
            body: UpdateGroupAnnouncementRequest(content: content.trimmingCharacters(in: .whitespacesAndNewlines)),
            bearerToken: token,
            as: GroupAnnouncement.self
        )
    }

    public func deleteAnnouncement(roomID: String, token: String) async throws {
        try await apiClient.deleteNoResponse(
            GroupExtrasAPIEndpoint.announcement(roomID: roomID, method: .delete),
            bearerToken: token
        )
    }

    public func fetchJoinStatus(roomID: String, token: String) async throws -> GroupJoinStatus {
        try await apiClient.get(GroupExtrasAPIEndpoint.joinStatus(roomID: roomID), bearerToken: token, as: GroupJoinStatus.self)
    }

    public func joinGroup(roomID: String, token: String) async throws {
        try await apiClient.postNoResponse(GroupExtrasAPIEndpoint.join(roomID: roomID), bearerToken: token)
    }

    public func transferOwner(roomID: String, newOwnerID: String, token: String) async throws -> TransferRoomOwnerResult {
        try await apiClient.post(
            GroupExtrasAPIEndpoint.transfer(roomID: roomID),
            body: TransferRoomOwnerRequest(newOwnerID: newOwnerID.trimmingCharacters(in: .whitespacesAndNewlines)),
            bearerToken: token,
            as: TransferRoomOwnerResult.self
        )
    }

    public func updateRuleOrder(roomID: String, ruleID: String, orderIndex: Int, token: String) async throws -> GroupRule {
        try await apiClient.post(
            RoomAPIEndpoint.rule(roomID: roomID, ruleID: ruleID, method: .patch),
            body: UpdateRuleRequest(orderIndex: orderIndex),
            bearerToken: token,
            as: CreateRuleResponse.self
        ).rule
    }

    public func banUser(roomID: String, userID: String, reason: String?, durationDays: Int?, token: String) async throws {
        let trimmed = reason?.trimmingCharacters(in: .whitespacesAndNewlines)
        try await apiClient.postNoResponse(
            GroupExtrasAPIEndpoint.bans(roomID: roomID),
            body: BanGroupUserRequest(
                userID: userID.trimmingCharacters(in: .whitespacesAndNewlines),
                reason: (trimmed?.isEmpty ?? true) ? nil : trimmed,
                durationDays: durationDays.flatMap { $0 > 0 ? $0 : nil }
            ),
            bearerToken: token
        )
    }

    public func unbanUser(roomID: String, userID: String, token: String) async throws {
        try await apiClient.deleteNoResponse(
            GroupExtrasAPIEndpoint.ban(roomID: roomID, bannedUserID: userID),
            bearerToken: token
        )
    }

    public func listBans(roomID: String, limit: Int?, cursor: String?, token: String) async throws -> GroupBanPage {
        try await apiClient.get(
            GroupExtrasAPIEndpoint.banList(roomID: roomID, limit: limit, cursor: cursor),
            bearerToken: token,
            as: GroupBanPage.self
        )
    }
}
