import Foundation
import RedCodeNetworking

// 群权限与展示规则。判定逻辑逐条对照 Android：
// - GroupSubpageScreens.kt：`canManage = 群主 || 管理员`、`canInvite = canManage || memberCanInvite`
// - 仅群主可任免管理员 / 转让 / 解散；群主不可退出（走转让或解散）
// - 隐私：成员宫格、成员人数仅在接口返回时展示，普通账号拿不到就自然隐藏（沿用 Android 现状）
// 全部是纯函数，便于单测。

public struct GroupPolicy: Equatable, Sendable {
    public let currentUserID: String
    public let ownerID: String?
    public let adminIDs: Set<String>
    /// 当前账号在成员列表里的角色（owner / admin / member），成员列表不可见时为 nil。
    public let memberRole: String?
    public let memberCanInvite: Bool
    public let memberCanPinMessages: Bool
    public let memberCanCreatePolls: Bool
    /// 群设置 `member_can_contact_admins`：普通成员可点群主/管理员头像直接私聊。
    public let memberCanContactAdmins: Bool

    public init(
        currentUserID: String,
        ownerID: String?,
        adminIDs: Set<String> = [],
        memberRole: String? = nil,
        memberCanInvite: Bool = false,
        memberCanPinMessages: Bool = false,
        memberCanCreatePolls: Bool = false,
        memberCanContactAdmins: Bool = false
    ) {
        self.currentUserID = currentUserID
        self.ownerID = ownerID
        self.adminIDs = adminIDs
        self.memberRole = memberRole
        self.memberCanInvite = memberCanInvite
        self.memberCanPinMessages = memberCanPinMessages
        self.memberCanCreatePolls = memberCanCreatePolls
        self.memberCanContactAdmins = memberCanContactAdmins
    }

    public var isOwner: Bool {
        guard !currentUserID.isEmpty else { return false }
        return ownerID == currentUserID || memberRole == "owner"
    }

    public var isAdmin: Bool {
        guard !currentUserID.isEmpty else { return false }
        return adminIDs.contains(currentUserID) || memberRole == "admin"
    }

    /// 群主或管理员：改群资料/公告/设置、审批、规则、禁言、移除成员、查看治理页。
    public var canManage: Bool { isOwner || isAdmin }
    public var canInvite: Bool { canManage || memberCanInvite }
    /// 群内置顶/取消置顶消息：群主、管理员恒可；普通成员仅在群设置开启 `member_can_pin_messages` 时可。
    public var canPinMessages: Bool { canManage || memberCanPinMessages }

    /// 按房间类型判定：群聊走群权限（策略未加载时保守为否）；私聊、收藏夹不受群设置约束，恒可。
    public static func canPinMessages(roomType: ChatType, policy: GroupPolicy?) -> Bool {
        guard roomType == .group else { return true }
        return policy?.canPinMessages ?? false
    }

    /// 角色是否已知：群主/管理员/成员列表里的角色至少有一个来源（成员列表不可见且未被识别为群主/管理员时为未知）。
    public var isRoleKnown: Bool { isOwner || isAdmin || memberRole != nil }
    /// 发起投票：群主、管理员恒可；普通成员仅在群设置开启 `member_can_create_polls` 且角色已知时可。
    public var canCreatePolls: Bool { canManage || (isRoleKnown && memberCanCreatePolls) }

    /// 按房间类型判定入口可见性：群聊走群权限（策略未加载/角色未知时隐藏）；私聊等不涉及投票，沿用既有入口规则（恒可）。
    /// 群里 @所有人：仅群主/管理员（与服务端一致）；私聊、收藏夹不提供建议；策略未加载时保守为否。
    public static func canMentionAll(roomType: ChatType, policy: GroupPolicy?) -> Bool {
        guard roomType == .group else { return false }
        return policy?.canManage ?? false
    }

    public static func canCreatePolls(roomType: ChatType, policy: GroupPolicy?) -> Bool {
        guard roomType == .group else { return true }
        return policy?.canCreatePolls ?? false
    }

    /// 群主/管理员撤回「他人」消息：群主可撤回任何成员；管理员可撤回普通成员及其他管理员，不能撤回群主；
    /// 普通成员不可。自己的消息走原有“删除”，这里恒为 false。群主未知时管理员保守为否（服务端仍会兜底）。
    public func canRecallOthersMessage(senderID: String) -> Bool {
        guard !senderID.isEmpty, senderID != currentUserID else { return false }
        if isOwner { return true }
        guard isAdmin else { return false }
        guard let ownerID else { return false }
        return senderID != ownerID
    }

    public static func canRecallOthersMessage(roomType: ChatType, policy: GroupPolicy?, senderID: String) -> Bool {
        guard roomType == .group else { return false }
        return policy?.canRecallOthersMessage(senderID: senderID) ?? false
    }

    // MARK: - 群内直接联系（资料卡 +「发消息」）

    /// 群内点击成员头像/名称能否弹出资料卡并直接私聊（纯函数真值表）：
    /// - 点自己：否；
    /// - 查看者是群主/管理员：点任何其他成员都可；
    /// - 查看者是普通成员：仅在开关开启且目标是群主/管理员时可；
    /// - 查看者角色未知（成员列表不可见、策略未加载）：保守为否。
    public static func canDirectContact(
        viewerRole: String?,
        targetRole: String?,
        memberCanContactAdmins: Bool,
        isSelf: Bool
    ) -> Bool {
        guard !isSelf else { return false }
        if isManagerRole(viewerRole) { return true }
        guard viewerRole == "member" else { return false }
        return memberCanContactAdmins && isManagerRole(targetRole)
    }

    static func isManagerRole(_ role: String?) -> Bool {
        role == "owner" || role == "admin"
    }

    /// 当前账号在本群的有效角色：群主 > 管理员 > 成员列表角色；都未知时为 nil。
    public var viewerRole: String? {
        if isOwner { return "owner" }
        if isAdmin { return "admin" }
        guard let memberRole, !currentUserID.isEmpty else { return nil }
        return memberRole
    }

    /// 目标成员的角色：群主 ID / 管理员 ID 集合优先（与成员列表可能短暂不一致时以治理数据为准），否则取成员列表角色。
    public func role(of member: RoomMember) -> String {
        if !member.userID.isEmpty, member.userID == ownerID { return "owner" }
        if adminIDs.contains(member.userID) { return "admin" }
        return member.role
    }

    /// 在已加载的成员列表上判定能否直接联系 `userID`；不在当前成员列表里（已退群/未加载）一律否。
    public func canDirectContact(userID: String, members: [RoomMember]) -> Bool {
        directContactMember(userID: userID, members: members) != nil
    }

    /// 可直接联系时返回目标成员（角色已按群主/管理员数据校正），否则 nil。
    public func directContactMember(userID: String, members: [RoomMember]) -> RoomMember? {
        guard !userID.isEmpty, let member = members.first(where: { $0.userID == userID }) else { return nil }
        let targetRole = role(of: member)
        let allowed = Self.canDirectContact(
            viewerRole: viewerRole,
            targetRole: targetRole,
            memberCanContactAdmins: memberCanContactAdmins,
            isSelf: userID == currentUserID
        )
        guard allowed else { return nil }
        return targetRole == member.role ? member : RoomMember(
            userID: member.userID, username: member.username, nickname: member.nickname,
            avatarURL: member.avatarURL, avatarObjectKey: member.avatarObjectKey,
            role: targetRole, joinedAt: member.joinedAt
        )
    }

    /// 资料卡显示名：好友备注 > 昵称 > 用户名（联系人显示名已含备注优先级），不是好友时用群成员显示名。
    public static func contactCardName(member: RoomMember, contact: ContactSummary?) -> String {
        if let remark = Self.effectiveRemark(member: member, remark: contact?.remark) {
            return remark
        }
        return contact?.displayName ?? memberSafeName(nickname: member.nickname, username: member.username, userID: member.userID)
    }

    public var canRemoveMembers: Bool { canManage }
    public var canEditInfo: Bool { canManage }
    public var canEditAnnouncement: Bool { canManage }
    public var canEditSettings: Bool { canManage }
    public var canReviewJoinRequests: Bool { canManage }
    /// 入群邀请审核（invite_requires_approval）：仅群主/管理员。
    public var canReviewInviteApprovals: Bool { canManage }
    public var canManageRules: Bool { canManage }
    public var canMute: Bool { canManage }
    public var canViewGovernanceHint: Bool { canManage }
    /// 仅群主：任免管理员、转让群主、解散。
    public var canAppointAdmins: Bool { isOwner }
    public var canTransferOwner: Bool { isOwner }
    public var canDissolve: Bool { isOwner }
    /// 群主不显示「退出群聊」（走转让或解散）。
    public var canLeave: Bool { !isOwner }

    /// 批量移除时某成员能否被选中：群主与自己不可移除。
    public func isRemovable(_ member: RoomMember) -> Bool {
        member.role != "owner" && member.userID != currentUserID
    }

    /// 可被禁言的成员：排除已禁言、管理员、群主、自己。
    public func muteCandidates(members: [RoomMember], activeMutedUserIDs: Set<String>) -> [RoomMember] {
        members.filter { member in
            !activeMutedUserIDs.contains(member.userID)
                && !adminIDs.contains(member.userID)
                && member.userID != currentUserID
                && member.userID != ownerID
                && member.role != "owner"
                && member.role != "admin"
        }
    }

    /// 可被任命的管理员候选：排除群主与现有管理员。
    public func adminCandidates(members: [RoomMember], admins: [GroupAdmin]) -> [RoomMember] {
        let adminSet = Set(admins.map(\.adminID))
        let ownerMemberID = members.first { $0.role == "owner" }?.userID ?? ownerID
        return members.filter { $0.userID != ownerMemberID && !adminSet.contains($0.userID) }
    }

    /// 管理员列表不展示群主本人。
    public func visibleAdmins(_ admins: [GroupAdmin]) -> [GroupAdmin] {
        admins.filter { $0.adminID != ownerID }
    }

    /// 邀请候选：我的联系人中不在群里的人，按名称/账号搜索（忽略大小写）。
    public static func inviteCandidates<C>(
        contacts: [C],
        memberIDs: Set<String>,
        keyword: String,
        userID: (C) -> String,
        displayName: (C) -> String,
        username: (C) -> String
    ) -> [C] {
        let needle = keyword.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        return contacts.filter { contact in
            guard !memberIDs.contains(userID(contact)) else { return false }
            guard !needle.isEmpty else { return true }
            return displayName(contact).lowercased().contains(needle) || username(contact).lowercased().contains(needle)
        }
    }

    // MARK: - 群成员显示名（与桌面 / Android 统一）

    /// 好友备注映射：userID -> 去首尾空白后的非空备注。好友数据不可用（空列表）时为空映射，显示自然退化为昵称/账号。
    public static func memberRemarks(contacts: [ContactSummary]) -> [String: String] {
        var remarks: [String: String] = [:]
        for contact in contacts where !contact.userID.isEmpty {
            if let remark = trimmedNonEmpty(contact.remark) { remarks[contact.userID] = remark }
        }
        return remarks
    }

    /// 群管理成员列表的主名：当前账号给该成员的好友备注 > 昵称 > 账号(username)；
    /// 账号为空串（开关开启时服务端对受限成员置空）时用「成员（ID 后 8 位）」占位，不显示空名。
    public static func memberPrimaryName(_ member: RoomMember, remark: String?) -> String {
        effectiveRemark(member: member, remark: remark) ?? memberSafeName(nickname: member.nickname, username: member.username, userID: member.userID)
    }

    /// 第二行小字（区分同名）：
    /// - 主名是备注：「昵称 · @账号」，昵称为空或与备注相同则只显示「@账号」；
    /// - 主名是昵称：「@账号」（昵称与账号相同时视为主名就是账号）；
    /// - 主名就是账号：不显示（nil）。账号为空时也不拼「@」。
    public static func memberSecondaryLine(_ member: RoomMember, remark: String?) -> String? {
        let remark = effectiveRemark(member: member, remark: remark)
        let username = member.username.trimmingCharacters(in: .whitespacesAndNewlines)
        let account = username.isEmpty ? nil : "@\(username)"
        let nickname = trimmedNonEmpty(member.nickname)
        if let remark = trimmedNonEmpty(remark) {
            if let nickname, nickname != remark {
                return [nickname, account].compactMap { $0 }.joined(separator: " · ")
            }
            return remark == username ? nil : account
        }
        guard let nickname, nickname != username else { return nil }
        return account
    }

    /// 成员搜索：按好友备注、昵称、账号模糊匹配（忽略大小写、去首尾空白）；关键字为空时返回全部。
    public static func filterMembers(
        _ members: [RoomMember],
        keyword: String,
        remarks: [String: String] = [:]
    ) -> [RoomMember] {
        let needle = keyword.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        guard !needle.isEmpty else { return members }
        return members.filter { member in
            [effectiveRemark(member: member, remark: remarks[member.userID]), member.nickname, member.username].contains { field in
                trimmedNonEmpty(field)?.lowercased().contains(needle) == true
            }
        }
    }

    /// 成员的有效好友备注：本地联系人备注（更新鲜）优先，其次服务端随成员列表返回的 `friend_remark`；都为空白返回 nil。
    public static func effectiveRemark(member: RoomMember, remark: String?) -> String? {
        trimmedNonEmpty(remark) ?? trimmedNonEmpty(member.friendRemark)
    }

    private static func trimmedNonEmpty(_ value: String?) -> String? {
        guard let value = value?.trimmingCharacters(in: .whitespacesAndNewlines), !value.isEmpty else { return nil }
        return value
    }

    // MARK: - 成员宫格（群设置顶部）

    public static let memberGridColumns = 5
    public static let memberGridSlots = 10

    public enum MemberGridCell: Equatable, Sendable {
        case add
        case remove
        case member(RoomMember)
    }

    /// 宫格：先「添加」「移除」入口，再成员头像，总数不超过 10 格；成员列表为空（隐私/未返回）时只剩入口。
    public func memberGridCells(members: [RoomMember]) -> [MemberGridCell] {
        var cells: [MemberGridCell] = []
        if canInvite { cells.append(.add) }
        if canRemoveMembers { cells.append(.remove) }
        let remaining = max(0, Self.memberGridSlots - cells.count)
        cells.append(contentsOf: members.prefix(remaining).map { MemberGridCell.member($0) })
        return cells
    }

    // MARK: - 解散确认

    /// 解散前要求输入群名称确认：忽略首尾空白，名称为空的群不允许通过（Android dissolveConfirmationMatches）。
    public static func dissolveConfirmationMatches(typed: String, roomName: String) -> Bool {
        let name = roomName.trimmingCharacters(in: .whitespacesAndNewlines)
        return !name.isEmpty && typed.trimmingCharacters(in: .whitespacesAndNewlines) == name
    }
}

// MARK: - 加群页状态判定（Android GroupJoinScreen / GroupManagementViewModel）

public struct GroupJoinPresentation: Equatable, Sendable {
    public enum Hint: Equatable, Sendable {
        case member
        case direct
        case approved
        case pending
        case rejected
    }

    public enum Action: Equatable, Sendable {
        case openChat
        case apply
        case reapply
        case join
    }

    public let hint: Hint?
    public let canApply: Bool
    public let action: Action?
    public let showsLater: Bool

    public init(status: GroupJoinStatus) {
        let requestStatus = status.request?.status
        switch true {
        case status.isMember:
            hint = .member
        case !status.joinApprovalRequired:
            hint = .direct
        case requestStatus == .approved:
            hint = .approved
        case requestStatus == .pending:
            hint = .pending
        case requestStatus == .rejected:
            hint = .rejected
        default:
            hint = nil
        }
        let applicable = !status.isMember && status.joinApprovalRequired
            && requestStatus != .pending && requestStatus != .approved
        canApply = applicable
        if status.isMember {
            action = .openChat
        } else if applicable {
            action = requestStatus == .rejected ? .reapply : .apply
        } else if !status.joinApprovalRequired || requestStatus == .approved {
            action = .join
        } else {
            action = nil
        }
        showsLater = requestStatus == .approved && !status.isMember
    }
}

/// 从扫码内容/链接/粘贴文本里取出群 ID（UUID）。供扫码入口（批次 F）与加群页共用。
public enum GroupJoinLink {
    public static func isValidGroupID(_ value: String) -> Bool {
        UUID(uuidString: value.trimmingCharacters(in: .whitespacesAndNewlines)) != nil
    }

    public static func groupID(from raw: String) -> String? {
        let text = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return nil }
        if isValidGroupID(text) { return text }
        // 链接形态：.../rooms/<uuid>、?group_id=<uuid>、?room_id=<uuid> 等，取第一个 UUID。
        let pattern = "[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}"
        guard let range = text.range(of: pattern, options: .regularExpression) else { return nil }
        return String(text[range])
    }
}

// MARK: - 记录展示辅助

public enum GroupPresentation {
    /// 操作日志类型 -> 文案 key（Android groupOperationLabel）；未知类型返回 nil。
    public static func operationLabelKey(_ operation: String) -> String? {
        switch operation {
        case "update_group_settings": return "group_log_settings"
        case "create_rule": return "group_log_rule_create"
        case "update_rule": return "group_log_rule_update"
        case "delete_rule": return "group_log_rule_delete"
        case "review_join_request": return "group_log_review"
        case "create_invitations": return "group_log_invite"
        case "respond_to_invitation": return "group_log_invite_response"
        case "add_members": return "group_log_add"
        case "remove_member": return "group_log_remove"
        case "appoint_admin": return "group_log_admin_add"
        case "remove_admin": return "group_log_admin_remove"
        case "mute_user": return "group_log_mute"
        case "unmute_user": return "group_log_unmute"
        case "enable_global_mute": return "group_log_mute_all"
        case "disable_global_mute": return "group_log_unmute_all"
        case "transfer_group_owner": return "group_log_transfer"
        default: return nil
        }
    }

    public static func roleLabelKey(_ role: String) -> String? {
        switch role {
        case "owner": return "group_owner"
        case "admin": return "group_admins"
        case "member": return "group_members"
        default: return nil
        }
    }

    public static func invitationStatusKey(_ status: GroupInvitationStatus) -> String {
        switch status {
        case .pending: return "group_invitation_pending"
        case .accepted: return "group_invitation_accepted"
        case .declined: return "group_invitation_declined"
        case .expired: return "group_invitation_expired"
        }
    }

    public static func inviteApprovalStatusKey(_ status: GroupInviteApprovalStatus) -> String {
        switch status {
        case .pending: return "group_invite_approval_pending"
        case .approved: return "group_invite_approval_approved"
        case .rejected: return "group_invite_approval_rejected"
        }
    }

    /// 邀请被跳过的原因 -> 文案 key；未知原因返回 nil（调用方回退到通用提示）。
    public static func inviteSkipReasonKey(_ reason: String) -> String? {
        switch reason {
        case "self": return "group_invite_skip_self"
        case "user_not_found": return "group_invite_skip_user_not_found"
        case "already_member": return "group_invite_skip_already_member"
        case "already_pending": return "group_invite_skip_already_pending"
        case "already_invited": return "group_invite_skip_already_invited"
        default: return nil
        }
    }

    /// 创建邀请后的提示文案（按展示顺序）：直接邀请数量、等待审核、被跳过原因（去重）。
    /// 三者都为空（旧服务端空响应）时沿用“已发送 0 个邀请”的旧文案以保持兼容。
    public static func inviteResultMessages(_ result: GroupInvitationsResult) -> [String] {
        var messages: [String] = []
        if !result.invitations.isEmpty {
            messages.append(RedCodeL10n.format("group_invitations_created", result.invitations.count))
        }
        if !result.pendingApprovals.isEmpty {
            messages.append(RedCodeL10n.string("group_invite_pending_approval"))
        }
        var seen = Set<String>()
        for skip in result.skipped where seen.insert(skip.reason).inserted {
            if let key = inviteSkipReasonKey(skip.reason) {
                messages.append(RedCodeL10n.string(key))
            } else {
                messages.append(RedCodeL10n.string("group_invite_skip_other"))
            }
        }
        if messages.isEmpty {
            messages.append(RedCodeL10n.format("group_invitations_created", 0))
        }
        return messages
    }

    public static func joinRequestStatusKey(_ status: JoinRequestStatus) -> String {
        switch status {
        case .pending: return "group_request_pending"
        case .approved: return "group_request_approved"
        case .rejected: return "group_request_rejected"
        }
    }

    /// 禁言时长选项（小时），与 Android 一致。
    public static let muteDurationHours = [1, 2, 24]

    public static let announcementMaxLength = 500
    public static let joinMessageMaxLength = 200
    public static let rejectReasonMaxLength = 200
}
