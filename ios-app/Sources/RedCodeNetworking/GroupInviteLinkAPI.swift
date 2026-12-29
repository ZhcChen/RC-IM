import Foundation
import RedCodeCore

// 011 客户端 v4：群邀请链接（FR-027）。契约见 docs/reference/api/group-invite-links.md 与
// specs/011-client-v4/contracts/api-v4.md；路由不带 `/api` 前缀。实现核对 api/src/handlers/group_invite_links.rs。
// 这些接口只在 v4 服务端存在：v3 服务端没有路由（404 且无业务码，或 405），由调用方隐藏入口。

/// 服务端推导的链接状态（优先级：群已解散 > 已撤销 > 已过期 > 满员 > 有效）。未知取值保留原文。
public enum GroupInviteLinkStatus: Equatable, Sendable {
    case active
    case expired
    case full
    case revoked
    case dissolved
    case unknown(String)

    public init(rawValue: String) {
        switch rawValue.lowercased() {
        case "active": self = .active
        case "expired": self = .expired
        case "full": self = .full
        case "revoked": self = .revoked
        case "dissolved": self = .dissolved
        default: self = .unknown(rawValue)
        }
    }
}

/// 链接对象（管理接口返回）。
public struct GroupInviteLink: Decodable, Equatable, Identifiable, Sendable {
    public let id: String
    public let roomID: String
    public let code: String
    public let createdBy: String?
    public let expiresAt: Date?
    public let maxUses: Int?
    public let usedCount: Int
    public let requireReview: Bool
    public let revokedAt: Date?
    public let createdAt: Date?
    public let status: GroupInviteLinkStatus

    public init(
        id: String,
        roomID: String,
        code: String,
        createdBy: String? = nil,
        expiresAt: Date? = nil,
        maxUses: Int? = nil,
        usedCount: Int = 0,
        requireReview: Bool = false,
        revokedAt: Date? = nil,
        createdAt: Date? = nil,
        status: GroupInviteLinkStatus = .active
    ) {
        self.id = id
        self.roomID = roomID
        self.code = code
        self.createdBy = createdBy
        self.expiresAt = expiresAt
        self.maxUses = maxUses
        self.usedCount = usedCount
        self.requireReview = requireReview
        self.revokedAt = revokedAt
        self.createdAt = createdAt
        self.status = status
    }

    private enum CodingKeys: String, CodingKey {
        case id
        case roomID = "room_id"
        case code
        case createdBy = "created_by"
        case expiresAt = "expires_at"
        case maxUses = "max_uses"
        case usedCount = "used_count"
        case requireReview = "require_review"
        case revokedAt = "revoked_at"
        case createdAt = "created_at"
        case status
    }

    /// `id`、`code` 必填；其余缺失或类型不对时取默认值。
    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decode(String.self, forKey: .id)
        code = try container.decode(String.self, forKey: .code)
        roomID = (try? container.decodeIfPresent(String.self, forKey: .roomID)) ?? ""
        createdBy = (try? container.decodeIfPresent(String.self, forKey: .createdBy)) ?? nil
        expiresAt = container.inviteDate(forKey: .expiresAt)
        maxUses = container.inviteInt(forKey: .maxUses)
        usedCount = container.inviteInt(forKey: .usedCount) ?? 0
        requireReview = (try? container.decodeIfPresent(Bool.self, forKey: .requireReview)) ?? false
        revokedAt = container.inviteDate(forKey: .revokedAt)
        createdAt = container.inviteDate(forKey: .createdAt)
        let raw = (try? container.decodeIfPresent(String.self, forKey: .status)) ?? nil
        status = GroupInviteLinkStatus(rawValue: raw ?? "active")
    }
}

/// `GET /rooms/{room_id}/invite-links`。
public struct GroupInviteLinkList: Decodable, Equatable, Sendable {
    public let links: [GroupInviteLink]
    public let maxActiveLinks: Int?

    public init(links: [GroupInviteLink], maxActiveLinks: Int? = 20) {
        self.links = links
        self.maxActiveLinks = maxActiveLinks
    }

    private enum CodingKeys: String, CodingKey {
        case links
        case maxActiveLinks = "max_active_links"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        links = container.decodeLossyArrayIfPresent(GroupInviteLink.self, forKey: .links) ?? []
        maxActiveLinks = container.inviteInt(forKey: .maxActiveLinks)
    }
}

/// `POST .../{link_id}/reset`：被撤销的旧链接 + 以相同设置生成的新链接。
public struct GroupInviteLinkResetResult: Decodable, Equatable, Sendable {
    public let revoked: GroupInviteLink
    public let link: GroupInviteLink

    public init(revoked: GroupInviteLink, link: GroupInviteLink) {
        self.revoked = revoked
        self.link = link
    }
}

/// 创建请求体：`null`/省略为永久、不限；范围 60..31536000 秒、1..100000 人（服务端校验，客户端先行校验）。
public struct CreateGroupInviteLinkRequest: Encodable, Equatable, Sendable {
    public let expiresInSeconds: Int?
    public let maxUses: Int?
    public let requireReview: Bool

    public init(expiresInSeconds: Int?, maxUses: Int?, requireReview: Bool) {
        self.expiresInSeconds = expiresInSeconds
        self.maxUses = maxUses
        self.requireReview = requireReview
    }

    private enum CodingKeys: String, CodingKey {
        case expiresInSeconds = "expires_in_seconds"
        case maxUses = "max_uses"
        case requireReview = "require_review"
    }

    public func encode(to encoder: Encoder) throws {
        var container = encoder.container(keyedBy: CodingKeys.self)
        try container.encodeIfPresent(expiresInSeconds, forKey: .expiresInSeconds)
        try container.encodeIfPresent(maxUses, forKey: .maxUses)
        try container.encode(requireReview, forKey: .requireReview)
    }
}

/// `GET /invite-links/{code}`：群预览（`room` 仅 active / full 时返回）与当前用户状态。
public struct GroupInviteLinkPreview: Decodable, Equatable, Sendable {
    public struct Room: Decodable, Equatable, Sendable {
        public let id: String?
        public let name: String
        public let avatarURL: String?
        public let memberCount: Int

        public init(id: String?, name: String, avatarURL: String? = nil, memberCount: Int = 0) {
            self.id = id
            self.name = name
            self.avatarURL = avatarURL
            self.memberCount = memberCount
        }

        private enum CodingKeys: String, CodingKey {
            case id
            case name
            case avatarURL = "avatar_url"
            case memberCount = "member_count"
        }

        public init(from decoder: Decoder) throws {
            let container = try decoder.container(keyedBy: CodingKeys.self)
            id = (try? container.decodeIfPresent(String.self, forKey: .id)) ?? nil
            name = (try? container.decodeIfPresent(String.self, forKey: .name)) ?? ""
            let avatar = (try? container.decodeIfPresent(String.self, forKey: .avatarURL)) ?? nil
            avatarURL = avatar.flatMap { $0.isEmpty ? nil : $0 }
            memberCount = container.inviteInt(forKey: .memberCount) ?? 0
        }
    }

    public let code: String
    public let status: GroupInviteLinkStatus
    public let requireReview: Bool
    public let room: Room?
    public let isMember: Bool
    public let isBanned: Bool
    public let pendingReview: Bool

    public init(
        code: String,
        status: GroupInviteLinkStatus,
        requireReview: Bool = false,
        room: Room? = nil,
        isMember: Bool = false,
        isBanned: Bool = false,
        pendingReview: Bool = false
    ) {
        self.code = code
        self.status = status
        self.requireReview = requireReview
        self.room = room
        self.isMember = isMember
        self.isBanned = isBanned
        self.pendingReview = pendingReview
    }

    private enum CodingKeys: String, CodingKey {
        case code
        case status
        case requireReview = "require_review"
        case room
        case isMember = "is_member"
        case isBanned = "is_banned"
        case pendingReview = "pending_review"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        code = (try? container.decodeIfPresent(String.self, forKey: .code)) ?? ""
        let raw = (try? container.decodeIfPresent(String.self, forKey: .status)) ?? nil
        status = GroupInviteLinkStatus(rawValue: raw ?? "")
        requireReview = (try? container.decodeIfPresent(Bool.self, forKey: .requireReview)) ?? false
        room = (try? container.decodeIfPresent(Room.self, forKey: .room)) ?? nil
        isMember = (try? container.decodeIfPresent(Bool.self, forKey: .isMember)) ?? false
        isBanned = (try? container.decodeIfPresent(Bool.self, forKey: .isBanned)) ?? false
        pendingReview = (try? container.decodeIfPresent(Bool.self, forKey: .pendingReview)) ?? false
    }
}

/// `POST /invite-links/{code}/join`。
public struct GroupInviteLinkJoinResult: Decodable, Equatable, Sendable {
    public enum Outcome: Equatable, Sendable {
        case joined
        case pendingReview
        case unknown(String)
    }

    public let result: Outcome
    public let roomID: String
    public let joinRequest: GroupJoinRequest?

    public init(result: Outcome, roomID: String, joinRequest: GroupJoinRequest? = nil) {
        self.result = result
        self.roomID = roomID
        self.joinRequest = joinRequest
    }

    private enum CodingKeys: String, CodingKey {
        case result
        case roomID = "room_id"
        case joinRequest = "join_request"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        let raw = (try? container.decodeIfPresent(String.self, forKey: .result)) ?? nil
        switch raw {
        case "joined": result = .joined
        case "pending_review": result = .pendingReview
        default: result = .unknown(raw ?? "")
        }
        roomID = (try? container.decodeIfPresent(String.self, forKey: .roomID)) ?? ""
        joinRequest = (try? container.decodeIfPresent(GroupJoinRequest.self, forKey: .joinRequest)) ?? nil
    }
}

public enum GroupInviteLinkEndpoint: Sendable {
    public static func list(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/rooms/\(roomID)/invite-links")
    }

    public static func create(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/invite-links")
    }

    public static func reset(roomID: String, linkID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/invite-links/\(linkID)/reset")
    }

    public static func delete(roomID: String, linkID: String) -> APIEndpoint {
        APIEndpoint(method: .delete, path: "/rooms/\(roomID)/invite-links/\(linkID)")
    }

    public static func preview(code: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/invite-links/\(code)")
    }

    public static func join(code: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/invite-links/\(code)/join")
    }
}

public protocol GroupInviteLinkAPIService: Sendable {
    func listInviteLinks(roomID: String, token: String) async throws -> GroupInviteLinkList
    func createInviteLink(roomID: String, request: CreateGroupInviteLinkRequest, token: String) async throws -> GroupInviteLink
    func resetInviteLink(roomID: String, linkID: String, token: String) async throws -> GroupInviteLinkResetResult
    func deleteInviteLink(roomID: String, linkID: String, token: String) async throws -> GroupInviteLink
    func fetchInviteLinkPreview(code: String, token: String) async throws -> GroupInviteLinkPreview
    func joinViaInviteLink(code: String, token: String) async throws -> GroupInviteLinkJoinResult
    /// 对外分享链接的站点（`https://<站点>/g/<code>`）；未配置时为 nil，客户端只分享邀请码。
    var inviteLinkSiteURL: URL? { get }
}

extension RoomAPIClient: GroupInviteLinkAPIService {
    public func listInviteLinks(roomID: String, token: String) async throws -> GroupInviteLinkList {
        try await apiClient.get(GroupInviteLinkEndpoint.list(roomID: roomID), bearerToken: token, as: GroupInviteLinkList.self)
    }

    public func createInviteLink(roomID: String, request: CreateGroupInviteLinkRequest, token: String) async throws -> GroupInviteLink {
        try await apiClient.post(GroupInviteLinkEndpoint.create(roomID: roomID), body: request, bearerToken: token, as: GroupInviteLink.self)
    }

    public func resetInviteLink(roomID: String, linkID: String, token: String) async throws -> GroupInviteLinkResetResult {
        try await apiClient.post(
            GroupInviteLinkEndpoint.reset(roomID: roomID, linkID: linkID),
            bearerToken: token,
            as: GroupInviteLinkResetResult.self
        )
    }

    public func deleteInviteLink(roomID: String, linkID: String, token: String) async throws -> GroupInviteLink {
        try await apiClient.delete(GroupInviteLinkEndpoint.delete(roomID: roomID, linkID: linkID), bearerToken: token, as: GroupInviteLink.self)
    }

    public func fetchInviteLinkPreview(code: String, token: String) async throws -> GroupInviteLinkPreview {
        try await apiClient.get(GroupInviteLinkEndpoint.preview(code: code), bearerToken: token, as: GroupInviteLinkPreview.self)
    }

    public func joinViaInviteLink(code: String, token: String) async throws -> GroupInviteLinkJoinResult {
        try await apiClient.post(GroupInviteLinkEndpoint.join(code: code), bearerToken: token, as: GroupInviteLinkJoinResult.self)
    }

    /// 分享站点固定为官网（契约 2026-11-20：`https://www.imchatly.com/g/<code>`），不用 API 主机拼接。
    public var inviteLinkSiteURL: URL? { GroupInviteLinkSite.shareSiteURL }
}

/// 群邀请链接的对外站点（契约 `contracts/api-v4.md`「群邀请链接」）：分享时用 `www.imchatly.com`；
/// 扫码与消息里的链接只认 `www.imchatly.com`、`a.imchatly.com` 两个主机的 `/g/<code>`（同一服务）。
public enum GroupInviteLinkSite {
    public static let shareHost = "www.imchatly.com"
    public static let recognizedHosts: Set<String> = ["www.imchatly.com", "a.imchatly.com"]
    public static let shareSiteURL = URL(string: "https://\(shareHost)")

    /// 主机是否为官方邀请链接站点（不区分大小写，忽略末尾的点）。
    public static func isRecognized(host: String?) -> Bool {
        guard var host = host?.lowercased(), !host.isEmpty else { return false }
        if host.hasSuffix(".") { host.removeLast() }
        return recognizedHosts.contains(host)
    }
}

public extension NetworkFailure {
    /// 邀请链接接口在当前服务端不存在：405，或 404 且没有业务码（v3 没有该路由；v4 的“群不存在/链接不存在”带 `40401`）。
    var isInviteLinkEndpointMissing: Bool {
        statusCode == 405 || (kind == .notFound && serverCode == nil)
    }
}

private extension KeyedDecodingContainer {
    func inviteInt(forKey key: Key) -> Int? {
        if let value = try? decodeIfPresent(Int.self, forKey: key) { return value }
        if let value = try? decodeIfPresent(Double.self, forKey: key) { return Int(value) }
        if let value = try? decodeIfPresent(String.self, forKey: key) { return Int(value) }
        return nil
    }

    func inviteDate(forKey key: Key) -> Date? {
        guard let text = (try? decodeIfPresent(String.self, forKey: key)) ?? nil, !text.isEmpty else { return nil }
        let fractional = ISO8601DateFormatter()
        fractional.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        if let date = fractional.date(from: text) { return date }
        let plain = ISO8601DateFormatter()
        plain.formatOptions = [.withInternetDateTime]
        return plain.date(from: text)
    }
}
