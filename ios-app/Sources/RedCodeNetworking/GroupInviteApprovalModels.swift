import Foundation

// 入群邀请审核（群设置 invite_requires_approval）：待审核记录、审核响应、邀请响应（含跳过原因）。

public enum GroupInviteApprovalStatus: String, Equatable, Sendable {
    case pending
    case approved
    case rejected
}

/// 待审核的入群邀请（`GroupInviteApproval`）。时间字段为 RFC3339；缺失/未知状态按 pending 处理。
public struct GroupInviteApproval: Decodable, Equatable, Identifiable, Sendable {
    public let id: String
    public let roomID: String
    public let inviterID: String
    public let inviterUsername: String
    public let inviterNickname: String?
    public let inviteeID: String
    public let inviteeUsername: String
    public let inviteeNickname: String?
    public let message: String?
    public let status: GroupInviteApprovalStatus
    public let reviewedBy: String?
    public let reviewedAt: Date?
    public let rejectReason: String?
    public let createdAt: Date?

    public init(
        id: String,
        roomID: String,
        inviterID: String,
        inviterUsername: String = "",
        inviterNickname: String? = nil,
        inviteeID: String,
        inviteeUsername: String = "",
        inviteeNickname: String? = nil,
        message: String? = nil,
        status: GroupInviteApprovalStatus = .pending,
        reviewedBy: String? = nil,
        reviewedAt: Date? = nil,
        rejectReason: String? = nil,
        createdAt: Date? = nil
    ) {
        self.id = id
        self.roomID = roomID
        self.inviterID = inviterID
        self.inviterUsername = inviterUsername
        self.inviterNickname = inviterNickname
        self.inviteeID = inviteeID
        self.inviteeUsername = inviteeUsername
        self.inviteeNickname = inviteeNickname
        self.message = message
        self.status = status
        self.reviewedBy = reviewedBy
        self.reviewedAt = reviewedAt
        self.rejectReason = rejectReason
        self.createdAt = createdAt
    }

    /// 邀请人展示名：昵称优先，其次用户名，最后 ID。
    public var inviterDisplayName: String {
        Self.displayName(nickname: inviterNickname, username: inviterUsername, fallback: inviterID)
    }

    public var inviteeDisplayName: String {
        Self.displayName(nickname: inviteeNickname, username: inviteeUsername, fallback: inviteeID)
    }

    private static func displayName(nickname: String?, username: String, fallback: String) -> String {
        if let nickname = nickname?.trimmingCharacters(in: .whitespacesAndNewlines), !nickname.isEmpty { return nickname }
        let name = username.trimmingCharacters(in: .whitespacesAndNewlines)
        return name.isEmpty ? fallback : name
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case roomID = "room_id"
        case inviterID = "inviter_id"
        case inviterUsername = "inviter_username"
        case inviterNickname = "inviter_nickname"
        case inviteeID = "invitee_id"
        case inviteeUsername = "invitee_username"
        case inviteeNickname = "invitee_nickname"
        case message
        case status
        case reviewedBy = "reviewed_by"
        case reviewedAt = "reviewed_at"
        case rejectReason = "reject_reason"
        case createdAt = "created_at"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decode(String.self, forKey: .id)
        roomID = try container.decodeIfPresent(String.self, forKey: .roomID) ?? ""
        inviterID = try container.decodeIfPresent(String.self, forKey: .inviterID) ?? ""
        inviterUsername = try container.decodeIfPresent(String.self, forKey: .inviterUsername) ?? ""
        inviterNickname = try container.decodeIfPresent(String.self, forKey: .inviterNickname)
        inviteeID = try container.decodeIfPresent(String.self, forKey: .inviteeID) ?? ""
        inviteeUsername = try container.decodeIfPresent(String.self, forKey: .inviteeUsername) ?? ""
        inviteeNickname = try container.decodeIfPresent(String.self, forKey: .inviteeNickname)
        message = try container.decodeIfPresent(String.self, forKey: .message)
        let rawStatus = (try container.decodeIfPresent(String.self, forKey: .status))?.lowercased() ?? "pending"
        status = GroupInviteApprovalStatus(rawValue: rawStatus) ?? .pending
        reviewedBy = try container.decodeIfPresent(String.self, forKey: .reviewedBy)
        reviewedAt = GroupExtrasDate.parse(try container.decodeIfPresent(String.self, forKey: .reviewedAt))
        rejectReason = try container.decodeIfPresent(String.self, forKey: .rejectReason)
        createdAt = GroupExtrasDate.parse(try container.decodeIfPresent(String.self, forKey: .createdAt))
    }
}

struct GroupInviteApprovalListResponse: Decodable, Sendable {
    let approvals: [GroupInviteApproval]

    private enum CodingKeys: String, CodingKey { case approvals }

    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        approvals = try container.decodeIfPresent([GroupInviteApproval].self, forKey: .approvals) ?? []
    }
}

/// 审核响应：`invitation` 在审核时被邀请者已在群内、或拒绝时为 null。
public struct GroupInviteApprovalReviewResult: Decodable, Equatable, Sendable {
    public let approval: GroupInviteApproval
    public let invitation: GroupInvitation?

    public init(approval: GroupInviteApproval, invitation: GroupInvitation? = nil) {
        self.approval = approval
        self.invitation = invitation
    }
}

struct RejectInviteApprovalRequest: Encodable, Equatable, Sendable {
    let reason: String?
}

/// 邀请被服务端跳过的条目（`skipped[]`）。reason：self | user_not_found | already_member | already_pending | already_invited。
public struct GroupInvitationSkip: Decodable, Equatable, Sendable {
    public let userID: String
    public let reason: String

    public init(userID: String, reason: String) {
        self.userID = userID
        self.reason = reason
    }

    private enum CodingKeys: String, CodingKey {
        case userID = "user_id"
        case reason
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        userID = try container.decodeIfPresent(String.self, forKey: .userID) ?? ""
        reason = try container.decodeIfPresent(String.self, forKey: .reason) ?? ""
    }
}

/// `POST /rooms/{id}/invitations` 响应：兼容旧版只返回 `invitations`，缺失字段按空数组。
public struct GroupInvitationsResult: Decodable, Equatable, Sendable {
    public let invitations: [GroupInvitation]
    public let pendingApprovals: [GroupInviteApproval]
    public let skipped: [GroupInvitationSkip]

    public init(
        invitations: [GroupInvitation] = [],
        pendingApprovals: [GroupInviteApproval] = [],
        skipped: [GroupInvitationSkip] = []
    ) {
        self.invitations = invitations
        self.pendingApprovals = pendingApprovals
        self.skipped = skipped
    }

    private enum CodingKeys: String, CodingKey {
        case invitations
        case pendingApprovals = "pending_approvals"
        case skipped
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        invitations = try container.decodeIfPresent([GroupInvitation].self, forKey: .invitations) ?? []
        pendingApprovals = try container.decodeIfPresent([GroupInviteApproval].self, forKey: .pendingApprovals) ?? []
        skipped = try container.decodeIfPresent([GroupInvitationSkip].self, forKey: .skipped) ?? []
    }
}
