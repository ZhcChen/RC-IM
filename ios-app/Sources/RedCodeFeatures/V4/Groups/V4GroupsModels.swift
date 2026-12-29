import Foundation
import RedCodeNetworking

// v4 群组模块（011 T029）的纯逻辑：邀请链接码解析与状态推导、链接设置校验、加群页状态与错误码映射、
// 权限可见性矩阵、成员排序与显示名（备注优先）、我的群组分栏。全部可单测，视图只负责显示。

// MARK: - 邀请链接码

/// 链接形如 `https://<站点>/g/<code>`，`code` 为 22 位 URL 安全字符（服务端 CHECK `^[A-Za-z0-9_-]{22}$`）。
public enum V4InviteLinkCode {
    public static let length = 22

    public static func isValid(_ value: String) -> Bool {
        value.count == length && value.unicodeScalars.allSatisfy { scalar in
            CharacterSet.alphanumerics.contains(scalar) && scalar.isASCII || scalar == "_" || scalar == "-"
        }
    }

    /// 从粘贴文本 / 扫码内容 / 消息里的链接取出邀请码：纯邀请码，或路径里 `/g/<code>` 的链接（任意站点，可省略协议）。
    /// 不认识时返回 nil。
    public static func code(from raw: String) -> String? {
        let text = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return nil }
        if isValid(text) { return text }
        let candidate = text.contains("://") ? text : "https://\(text)"
        guard let components = URLComponents(string: candidate) else { return nil }
        let segments = components.path.split(separator: "/").map(String.init)
        guard segments.count >= 2, let index = segments.firstIndex(where: { $0.lowercased() == "g" }),
              index + 1 < segments.count, index + 2 == segments.count else { return nil }
        let code = segments[index + 1]
        return isValid(code) ? code : nil
    }

    /// 扫码内容与消息里的链接：只认官方站点（`GroupInviteLinkSite.recognizedHosts`：`www.imchatly.com`、
    /// `a.imchatly.com`）的 `https://<主机>/g/<code>`，可省略协议；其它站点的同形路径按普通网址处理，不进加群页。
    /// 用户在“通过链接加入”里主动粘贴的内容仍用宽松的 `code(from:)`。
    public static func code(fromRecognizedLink raw: String) -> String? {
        let text = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty, !isValid(text) else { return nil }
        let candidate = text.contains("://") ? text : "https://\(text)"
        guard let components = URLComponents(string: candidate),
              let scheme = components.scheme?.lowercased(), scheme == "https" || scheme == "http",
              GroupInviteLinkSite.isRecognized(host: components.host) else { return nil }
        return code(from: text)
    }

    /// 对外分享的链接；没有站点时只给邀请码（仍可在“通过链接加入”里粘贴）。
    public static func shareURL(code: String, site: URL?) -> String {
        guard let site else { return code }
        let base = site.absoluteString.hasSuffix("/") ? String(site.absoluteString.dropLast()) : site.absoluteString
        return "\(base)/g/\(code)"
    }

    /// 显示用：去掉协议（原型 `chatly.me/+67mall` 的短形式）。
    public static func displayURL(code: String, site: URL?) -> String {
        let url = shareURL(code: code, site: site)
        if let range = url.range(of: "://") { return String(url[range.upperBound...]) }
        return url
    }
}

// MARK: - 链接状态

public enum V4InviteLinkState: String, Equatable, Sendable, CaseIterable {
    case active, expired, full, revoked, dissolved

    /// 推导：群已解散 > 已撤销 > 已过期 > 满员 > 有效。字段能判断的按字段与当前时间重算（页面停留期间过期也能体现），
    /// 其余以服务端状态为准；未知状态保守按“已撤销”处理（不再提供复制分享）。
    public static func derive(_ link: GroupInviteLink, now: Date) -> V4InviteLinkState {
        if link.status == .dissolved { return .dissolved }
        if link.revokedAt != nil || link.status == .revoked { return .revoked }
        if let expiresAt = link.expiresAt, expiresAt <= now { return .expired }
        if link.status == .expired { return .expired }
        if let maxUses = link.maxUses, link.usedCount >= maxUses { return .full }
        switch link.status {
        case .full: return .full
        case .active: return .active
        case .unknown: return .revoked
        case .expired, .revoked, .dissolved: return .revoked
        }
    }

    public var titleKey: String { "v4_groups_link_state_\(rawValue)" }
    public var isUsable: Bool { self == .active }
}

public enum V4InviteLinkFormat {
    /// 有效期一行：永久 / 剩余 X 分钟·小时·天 / 已过期。
    public static func expiryText(_ link: GroupInviteLink, now: Date) -> String {
        guard let expiresAt = link.expiresAt else { return RedCodeL10n.string("v4_groups_link_never_expires") }
        let remaining = expiresAt.timeIntervalSince(now)
        guard remaining > 0 else { return RedCodeL10n.string("v4_groups_link_state_expired") }
        if remaining < 3600 {
            return RedCodeL10n.format("v4_groups_link_expires_minutes", max(1, Int((remaining / 60).rounded(.up))))
        }
        if remaining < 86_400 {
            return RedCodeL10n.format("v4_groups_link_expires_hours", Int((remaining / 3600).rounded(.up)))
        }
        return RedCodeL10n.format("v4_groups_link_expires_days", Int((remaining / 86_400).rounded(.up)))
    }

    /// 使用人数：`N/M 人已使用` 或 `N 人已使用`。
    public static func usageText(_ link: GroupInviteLink) -> String {
        if let maxUses = link.maxUses {
            return RedCodeL10n.format("v4_groups_link_used_of", link.usedCount, maxUses)
        }
        return RedCodeL10n.format("v4_groups_link_used", link.usedCount)
    }
}

// MARK: - 链接设置

public enum V4InviteExpiryOption: Int, CaseIterable, Sendable, Identifiable {
    case hour = 3600
    case day = 86_400
    case week = 604_800
    case month = 2_592_000
    case never = 0

    public var id: Int { rawValue }
    public var seconds: Int? { self == .never ? nil : rawValue }
    public var titleKey: String {
        switch self {
        case .hour: "v4_groups_expiry_hour"
        case .day: "v4_groups_expiry_day"
        case .week: "v4_groups_expiry_week"
        case .month: "v4_groups_expiry_month"
        case .never: "v4_groups_expiry_never"
        }
    }

    /// 从已有链接的时长（过期时间 - 创建时间）找最接近的选项；永久链接为 `.never`。
    public static func closest(to link: GroupInviteLink) -> V4InviteExpiryOption {
        guard let expiresAt = link.expiresAt, let createdAt = link.createdAt else { return .never }
        let duration = expiresAt.timeIntervalSince(createdAt)
        return allCases.filter { $0 != .never }.min { abs(Double($0.rawValue) - duration) < abs(Double($1.rawValue) - duration) } ?? .week
    }
}

public struct V4InviteLinkDraft: Equatable, Sendable {
    public static let expiryRange = 60...31_536_000
    public static let maxUsesRange = 1...100_000
    public static let maxUsesPresets: [Int?] = [1, 10, 50, 100, nil]

    public var expiresInSeconds: Int?
    public var maxUses: Int?
    public var requireReview: Bool

    public init(expiresInSeconds: Int? = V4InviteExpiryOption.week.seconds, maxUses: Int? = nil, requireReview: Bool = false) {
        self.expiresInSeconds = expiresInSeconds
        self.maxUses = maxUses
        self.requireReview = requireReview
    }

    /// 以现有链接的设置为初值（有效期取最接近的选项）。
    public init(link: GroupInviteLink) {
        self.init(
            expiresInSeconds: V4InviteExpiryOption.closest(to: link).seconds,
            maxUses: link.maxUses,
            requireReview: link.requireReview
        )
    }

    public enum Problem: Error, Equatable, Sendable {
        case expiryOutOfRange
        case maxUsesOutOfRange
        case maxUsesNotNumber

        public var messageKey: String {
            switch self {
            case .expiryOutOfRange: "v4_groups_link_error_expiry"
            case .maxUsesOutOfRange, .maxUsesNotNumber: "v4_groups_link_error_limit"
            }
        }
    }

    /// 与服务端同一范围：有效期 60 秒～365 天（nil 为永久），人数 1～100000（nil 为不限）。
    public func validate() -> Problem? {
        if let expiresInSeconds, !Self.expiryRange.contains(expiresInSeconds) { return .expiryOutOfRange }
        if let maxUses, !Self.maxUsesRange.contains(maxUses) { return .maxUsesOutOfRange }
        return nil
    }

    /// 自定义人数输入：空为不限；非数字或超出范围给出问题。
    public static func parseMaxUses(_ text: String) -> Result<Int?, Problem> {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return .success(nil) }
        guard trimmed.allSatisfy(\.isASCII), let value = Int(trimmed) else { return .failure(.maxUsesNotNumber) }
        guard maxUsesRange.contains(value) else { return .failure(.maxUsesOutOfRange) }
        return .success(value)
    }

    public var request: CreateGroupInviteLinkRequest {
        CreateGroupInviteLinkRequest(expiresInSeconds: expiresInSeconds, maxUses: maxUses, requireReview: requireReview)
    }

    public var expiryTitle: String {
        guard let expiresInSeconds else { return RedCodeL10n.string("v4_groups_expiry_never") }
        if let option = V4InviteExpiryOption(rawValue: expiresInSeconds) { return RedCodeL10n.string(option.titleKey) }
        return RedCodeL10n.format("v4_groups_link_expires_days", max(1, expiresInSeconds / 86_400))
    }

    public var limitTitle: String {
        maxUses.map { RedCodeL10n.format("v4_groups_limit_people", $0) } ?? RedCodeL10n.string("v4_groups_limit_unlimited")
    }
}

// MARK: - 加群页

/// 邀请链接加入的错误（`POST /invite-links/{code}/join` 与预览）。
public enum V4InviteJoinError: Equatable, Sendable {
    case alreadyMember
    case banned
    case expired
    case full
    case revoked
    case dissolved
    case groupFull
    case notFound
    case unsupported
    case offline
    case timeout
    case server
    case other(String)

    /// 错误码 → 本地化分类：40903 已在群内、40304 封禁、41001 过期、41002 满员、41003 已撤销、41004 已解散，
    /// 42201 群人数达到全局上限，其余 404 为链接不存在；没有业务码的 404 / 405 为旧服务端没有该接口。
    public static func classify(_ error: Error) -> V4InviteJoinError {
        guard let failure = error as? NetworkFailure else { return .other(RedCodeUserText.message(for: error)) }
        switch failure.serverCode {
        case 40903: return .alreadyMember
        case 40304: return .banned
        case 41001: return .expired
        case 41002: return .full
        case 41003: return .revoked
        case 41004: return .dissolved
        case 42201: return .groupFull
        default: break
        }
        if failure.isInviteLinkEndpointMissing { return .unsupported }
        switch failure.kind {
        case .notFound: return .notFound
        case .offline: return .offline
        case .timeout: return .timeout
        case .server: return .server
        default: return .other(RedCodeUserText.message(for: failure))
        }
    }

    /// 能直接变成页面状态的错误（链接 / 身份状态），其余作为可重试的提示。
    public var joinState: V4InviteJoinState? {
        switch self {
        case .alreadyMember: .member
        case .banned: .banned
        case .expired: .expired
        case .full: .full
        case .revoked: .revoked
        case .dissolved: .dissolved
        case .groupFull: .groupFull
        default: nil
        }
    }

    public var message: String {
        switch self {
        case .alreadyMember: RedCodeL10n.string("v4_groups_join_member_title")
        case .banned: RedCodeL10n.string("v4_groups_join_banned_title")
        case .expired: RedCodeL10n.string("v4_groups_join_expired_title")
        case .full: RedCodeL10n.string("v4_groups_join_full_title")
        case .revoked: RedCodeL10n.string("v4_groups_join_revoked_title")
        case .dissolved: RedCodeL10n.string("v4_groups_join_dissolved_title")
        case .groupFull: RedCodeL10n.string("group_full")
        case .notFound: RedCodeL10n.string("v4_groups_join_not_found_title")
        case .unsupported: RedCodeL10n.string("v4_groups_join_unsupported")
        case .offline: RedCodeL10n.string("network_unstable")
        case .timeout: RedCodeL10n.string("network_request_timeout")
        case .server: RedCodeL10n.string("group_service_unavailable")
        case .other(let text): text
        }
    }
}

/// 加群页状态（原型 `group-join/<code>`）。
public enum V4InviteJoinState: Equatable, Sendable {
    /// 无需审核，可直接加入。
    case canJoin
    /// 需要审核（链接要求或群开启入群审批），可提交申请。
    case needsReview
    /// 已提交申请，等待审核。
    case pendingReview
    /// 申请已通过：沿用 `POST /rooms/{id}/join` 入群（T016 语义说明）。
    case approved
    case member
    case banned
    case expired
    case full
    case revoked
    case dissolved
    /// 群人数达到全局上限（42201）。
    case groupFull

    /// 预览 → 状态：已在群内 > 封禁 > 链接状态 > 待审核 > 审核通过 > 需审核 / 直接加入。
    public static func from(preview: GroupInviteLinkPreview, approvedRequest: Bool = false) -> V4InviteJoinState {
        if preview.isMember { return .member }
        if preview.isBanned { return .banned }
        switch preview.status {
        case .dissolved: return .dissolved
        case .revoked, .unknown: return .revoked
        case .expired: return .expired
        case .full: return .full
        case .active: break
        }
        if preview.pendingReview { return .pendingReview }
        if approvedRequest { return .approved }
        return preview.requireReview ? .needsReview : .canJoin
    }

    public enum Tone: Equatable, Sendable { case ok, info, wait, warn, bad }

    public enum Action: Equatable, Sendable { case join, apply, joinApproved, openChat, none }

    public var tone: Tone {
        switch self {
        case .member, .approved: .ok
        case .canJoin, .needsReview: .info
        case .pendingReview: .wait
        case .full, .groupFull, .expired: .warn
        case .banned, .revoked, .dissolved: .bad
        }
    }

    public var icon: String {
        switch self {
        case .member, .approved: "check"
        case .canJoin: "globe"
        case .needsReview: "shield"
        case .pendingReview: "clock"
        case .full, .groupFull: "users"
        case .expired: "clock"
        case .banned: "dp_ban"
        case .revoked, .dissolved: "link"
        }
    }

    private var keyStem: String {
        switch self {
        case .canJoin: "direct"
        case .needsReview: "review"
        case .pendingReview: "pending"
        case .approved: "approved"
        case .member: "member"
        case .banned: "banned"
        case .expired: "expired"
        case .full: "full"
        case .revoked: "revoked"
        case .dissolved: "dissolved"
        case .groupFull: "group_full"
        }
    }

    public var titleKey: String { "v4_groups_join_\(keyStem)_title" }
    public var textKey: String { "v4_groups_join_\(keyStem)_text" }

    public var action: Action {
        switch self {
        case .canJoin: .join
        case .needsReview: .apply
        case .approved: .joinApproved
        case .member: .openChat
        default: .none
        }
    }

    /// 底部按钮文案（无动作时显示不可用的说明按钮）。
    public var buttonKey: String {
        switch self {
        case .canJoin, .approved: "v4_groups_join_button"
        case .needsReview: "group_join_apply"
        case .member: "group_join_open"
        case .pendingReview: "v4_groups_join_button_pending"
        case .full, .groupFull: "v4_groups_join_button_full"
        default: "v4_groups_join_button_unavailable"
        }
    }

    /// 失效链接不再展示群资料（服务端 `room` 为 null）。
    public var showsRoom: Bool {
        switch self {
        case .revoked, .expired, .dissolved: false
        default: true
        }
    }
}

// MARK: - 权限可见性矩阵

public enum V4GroupRole: String, Equatable, Sendable {
    case owner, admin, member, unknown

    public init(_ raw: String?) {
        switch raw {
        case "owner": self = .owner
        case "admin": self = .admin
        case "member": self = .member
        default: self = .unknown
        }
    }

    public var isManager: Bool { self == .owner || self == .admin }
}

public enum V4MemberAction: String, Equatable, Sendable, CaseIterable {
    case setAdmin, unsetAdmin, mute, unmute, remove, ban
}

/// 群资料 / 管理页入口与成员操作的可见性（与 v3 `GroupPolicy` 及服务端一致）：
/// - 群主：全部管理入口，任免管理员、转让、解散；不能退出；
/// - 管理员：管理入口（资料、申请、禁言、移出、邀请链接），只能操作普通成员；不能任免管理员、转让、解散；
/// - 成员：只读，`member_can_invite` 开启时可添加成员；邀请链接只有群主 / 管理员可管理。
public struct V4GroupPermissions: Equatable, Sendable {
    public let role: V4GroupRole
    public let memberCanInvite: Bool
    /// 服务端支持邀请链接接口（v3 服务端 404/405 时为 false）。
    public let inviteLinksSupported: Bool

    public init(role: V4GroupRole, memberCanInvite: Bool = false, inviteLinksSupported: Bool = true) {
        self.role = role
        self.memberCanInvite = memberCanInvite
        self.inviteLinksSupported = inviteLinksSupported
    }

    public init(policy: GroupPolicy, inviteLinksSupported: Bool) {
        self.init(role: V4GroupRole(policy.viewerRole), memberCanInvite: policy.memberCanInvite, inviteLinksSupported: inviteLinksSupported)
    }

    public var canManage: Bool { role.isManager }
    public var canAddMembers: Bool { canManage || (role == .member && memberCanInvite) }
    public var canManageInviteLinks: Bool { canManage && inviteLinksSupported }
    public var canReviewRequests: Bool { canManage }
    public var canEditInfo: Bool { canManage }
    public var canAppointAdmins: Bool { role == .owner }
    public var canTransfer: Bool { role == .owner }
    public var canDissolve: Bool { role == .owner }
    public var canLeave: Bool { role != .owner }

    /// 对某成员可做的管理操作（顺序即菜单顺序）。群主可操作除自己外的所有人；管理员只能操作普通成员；
    /// 禁言、封禁只对普通成员（服务端不允许对群主 / 管理员禁言、封禁）；任免管理员只有群主。
    public func memberActions(targetRole: V4GroupRole, isSelf: Bool, isMuted: Bool) -> [V4MemberAction] {
        guard !isSelf, targetRole != .owner else { return [] }
        let canAct: Bool = switch role {
        case .owner: true
        case .admin: targetRole == .member || targetRole == .unknown
        default: false
        }
        guard canAct else { return [] }
        var actions: [V4MemberAction] = []
        if canAppointAdmins { actions.append(targetRole == .admin ? .unsetAdmin : .setAdmin) }
        if targetRole != .admin { actions.append(isMuted ? .unmute : .mute) }
        actions.append(.remove)
        if targetRole == .member { actions.append(.ban) }
        return actions
    }
}

// MARK: - 成员行

public struct V4GroupMemberRowModel: Equatable, Identifiable, Sendable {
    public var id: String { userID }
    public let userID: String
    /// 备注 > 昵称 > 账号 > 「成员（ID 后 8 位）」。
    public let title: String
    /// 主名是备注时的原昵称。
    public let originalName: String?
    /// `@账号`；账号为空串（群成员资料开关命中，服务端置空）时为 nil。
    public let handle: String?
    public let role: V4GroupRole
    public let isMuted: Bool
    public let isSelf: Bool

    /// 排序名次：群主 0、管理员 1、自己 2、其他 3（原型 `rank`），同名次按显示名。
    var rank: Int {
        switch role {
        case .owner: 0
        case .admin: 1
        default: isSelf ? 2 : 3
        }
    }

    public static func make(
        _ member: RoomMember,
        role: V4GroupRole,
        remark: String?,
        isMuted: Bool,
        currentUserID: String
    ) -> V4GroupMemberRowModel {
        let title = GroupPolicy.memberPrimaryName(member, remark: remark)
        let nickname = member.nickname?.trimmingCharacters(in: .whitespacesAndNewlines)
        let trimmedRemark = GroupPolicy.effectiveRemark(member: member, remark: remark)
        let original: String? = if let trimmedRemark, !trimmedRemark.isEmpty, let nickname, !nickname.isEmpty, nickname != trimmedRemark {
            nickname
        } else {
            nil
        }
        return V4GroupMemberRowModel(
            userID: member.userID,
            title: title,
            originalName: original,
            handle: GroupPolicy.accountLine(username: member.username),
            role: role,
            isMuted: isMuted,
            isSelf: member.userID == currentUserID
        )
    }

    /// 成员列表：按群主 / 管理员数据校正角色，带禁言标记，排序后返回。
    public static func rows(
        members: [RoomMember],
        policy: GroupPolicy,
        remarks: [String: String],
        mutedUserIDs: Set<String>
    ) -> [V4GroupMemberRowModel] {
        members
            .map { member in
                make(
                    member,
                    role: V4GroupRole(policy.role(of: member)),
                    remark: remarks[member.userID],
                    isMuted: mutedUserIDs.contains(member.userID),
                    currentUserID: policy.currentUserID
                )
            }
            .sorted { lhs, rhs in
                if lhs.rank != rhs.rank { return lhs.rank < rhs.rank }
                return lhs.title.localizedStandardCompare(rhs.title) == .orderedAscending
            }
    }
}

// MARK: - 我的群组

public struct V4GroupListItem: Equatable, Identifiable, Sendable {
    public var id: String { roomID }
    public let roomID: String
    public let name: String
    public let memberCount: Int?
    public let avatarURL: String?
    public let avatarObjectKey: String?
    public let isOwner: Bool
    public let isMuted: Bool

    public init(
        roomID: String,
        name: String,
        memberCount: Int? = nil,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil,
        isOwner: Bool = false,
        isMuted: Bool = false
    ) {
        self.roomID = roomID
        self.name = name
        self.memberCount = memberCount
        self.avatarURL = avatarURL
        self.avatarObjectKey = avatarObjectKey
        self.isOwner = isOwner
        self.isMuted = isMuted
    }

    /// 合并群列表（含群主 ID）与目录（含人数），按名称排序；人数为 0（服务端未返回）时不显示。
    public static func items(
        groups: [GroupSummary],
        directory: [GroupDirectoryEntry],
        currentUserID: String,
        mutedRoomIDs: Set<String> = []
    ) -> [V4GroupListItem] {
        var byID: [String: V4GroupListItem] = [:]
        for entry in directory {
            byID[entry.roomID] = V4GroupListItem(
                roomID: entry.roomID, name: entry.name, memberCount: entry.memberCount > 0 ? entry.memberCount : nil,
                avatarURL: entry.avatarURL, avatarObjectKey: entry.avatarObjectKey,
                isOwner: false, isMuted: mutedRoomIDs.contains(entry.roomID)
            )
        }
        for group in groups {
            let existing = byID[group.roomID]
            let count = existing?.memberCount ?? (group.memberCount > 0 ? group.memberCount : nil)
            byID[group.roomID] = V4GroupListItem(
                roomID: group.roomID, name: group.name, memberCount: count,
                avatarURL: group.avatarURL ?? existing?.avatarURL, avatarObjectKey: group.avatarObjectKey ?? existing?.avatarObjectKey,
                isOwner: !currentUserID.isEmpty && (group.ownerID == currentUserID || group.currentUserRole == "owner"),
                isMuted: mutedRoomIDs.contains(group.roomID)
            )
        }
        return byID.values.sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
    }

    public static func filter(_ items: [V4GroupListItem], query: String) -> [V4GroupListItem] {
        let needle = query.trimmingCharacters(in: .whitespacesAndNewlines).folding(options: [.caseInsensitive, .diacriticInsensitive], locale: nil)
        guard !needle.isEmpty else { return items }
        return items.filter { $0.name.folding(options: [.caseInsensitive, .diacriticInsensitive], locale: nil).contains(needle) }
    }
}

public enum V4GroupListTab: String, Hashable, Sendable {
    case joined, created
}

// MARK: - 建群

public enum V4CreateGroupRules {
    public static let nameLimit = 64
    public static let descriptionLimit = 255
    public static let memberLimit = 200

    public enum Problem: Equatable, Sendable {
        case emptyName, nameTooLong, noMembers

        public var messageKey: String {
            switch self {
            case .emptyName: "v4_groups_new_error_name"
            case .nameTooLong: "v4_groups_new_error_name_long"
            case .noMembers: "group_select_at_least_one"
            }
        }
    }

    public static func validate(name: String, memberCount: Int) -> Problem? {
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty { return .emptyName }
        if trimmed.count > nameLimit { return .nameTooLong }
        if memberCount == 0 { return .noMembers }
        return nil
    }
}
