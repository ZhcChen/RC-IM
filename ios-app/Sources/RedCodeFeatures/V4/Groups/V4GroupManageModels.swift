import Foundation
import RedCodeNetworking

// v4 群管理子页的纯逻辑（011 T031 第 7 项）：公告、群规则、管理员、禁言、操作日志、邀请审批、群邀请收件箱。
// 只做展示层的分类 / 分组 / 文案拼接，请求与权限判断仍走 `GroupManagementController` 与 `GroupPolicy`。

// MARK: - 操作日志

/// 操作日志筛选（原型 `viewLogs` 的分段：全部 / 成员 / 管理 / 设置）。
enum V4GroupLogFilter: String, CaseIterable, Hashable, Sendable {
    case all, member, admin, settings

    var titleKey: String {
        switch self {
        case .all: "v4_gm_logs_all"
        case .member: "v4_gm_logs_member"
        case .admin: "v4_gm_logs_admin"
        case .settings: "v4_gm_logs_settings"
        }
    }
}

/// 日志类型 → 分类、图标与色块（原型 `LOG_TYPES`）。未知类型归“设置”、灰色。
struct V4GroupLogKind: Equatable, Sendable {
    let category: V4GroupLogFilter
    let icon: String
    let tint: V4IconTint

    static func of(_ operation: String) -> V4GroupLogKind {
        switch operation {
        case "review_join_request", "respond_to_invitation":
            V4GroupLogKind(category: .member, icon: "user_check", tint: .green)
        case "add_members":
            V4GroupLogKind(category: .member, icon: "user_plus", tint: .teal)
        case "create_invitations":
            V4GroupLogKind(category: .member, icon: "user_plus", tint: .blue)
        case "remove_member":
            V4GroupLogKind(category: .member, icon: "user_minus", tint: .red)
        case "appoint_admin", "remove_admin", "transfer_group_owner":
            V4GroupLogKind(category: .admin, icon: "crown", tint: .yellow)
        case "mute_user", "unmute_user", "enable_global_mute", "disable_global_mute":
            V4GroupLogKind(category: .admin, icon: "mic_off", tint: .orange)
        case "create_rule", "update_rule", "delete_rule":
            V4GroupLogKind(category: .settings, icon: "rules", tint: .indigo)
        case "update_group_settings":
            V4GroupLogKind(category: .settings, icon: "settings", tint: .gray)
        default:
            V4GroupLogKind(category: .settings, icon: "settings", tint: .gray)
        }
    }
}

struct V4GroupLogItem: Identifiable, Equatable {
    let id: String
    let kind: V4GroupLogKind
    /// 操作人显示名（粗体）。
    let actor: String
    /// 操作文案（`GroupPresentation.operationLabelKey` 的本地化，未知类型带原始类型）。
    let text: String
    /// 对象成员一行；没有对象时为 nil。
    let note: String?
    let time: String
    /// 所在日期（本地零点）；没有时间的记录为 nil，归到最后一组。
    let day: Date?
}

struct V4GroupLogDay: Identifiable, Equatable {
    var id: String { title }
    let title: String
    let items: [V4GroupLogItem]
}

enum V4GroupLogPresentation {
    static func item(
        _ log: GroupOperationLog,
        actorName: String,
        targetName: (String) -> String,
        calendar: Calendar = .current
    ) -> V4GroupLogItem {
        let text = GroupPresentation.operationLabelKey(log.operationType).map { RedCodeL10n.string($0) }
            ?? RedCodeL10n.format("group_operation_unknown", log.operationType)
        let note = log.targetUserID?.groupTrimmedNonEmpty.map { RedCodeL10n.format("group_log_target", targetName($0)) }
        return V4GroupLogItem(
            id: log.id,
            kind: V4GroupLogKind.of(log.operationType),
            actor: actorName,
            text: text,
            note: note,
            time: log.createdAt.map(timeText) ?? "",
            day: log.createdAt.map { calendar.startOfDay(for: $0) }
        )
    }

    /// 按筛选过滤后按日期分组（保持服务端顺序，组按首次出现顺序）。
    static func days(_ items: [V4GroupLogItem], filter: V4GroupLogFilter) -> [V4GroupLogDay] {
        let shown = items.filter { filter == .all || $0.kind.category == filter }
        var order: [String] = []
        var grouped: [String: [V4GroupLogItem]] = [:]
        for item in shown {
            let title = item.day.map(dayText) ?? RedCodeL10n.string("v4_gm_logs_undated")
            if grouped[title] == nil { order.append(title) }
            grouped[title, default: []].append(item)
        }
        return order.map { V4GroupLogDay(title: $0, items: grouped[$0] ?? []) }
    }

    static func dayText(_ date: Date) -> String {
        let formatter = DateFormatter()
        formatter.locale = RedCodeL10n.effectiveLanguage.locale
        formatter.dateStyle = .medium
        formatter.timeStyle = .none
        return formatter.string(from: date)
    }

    static func timeText(_ date: Date) -> String {
        let formatter = DateFormatter()
        formatter.locale = RedCodeL10n.effectiveLanguage.locale
        formatter.dateStyle = .none
        formatter.timeStyle = .short
        return formatter.string(from: date)
    }
}

// MARK: - 禁言

struct V4GroupMuteItem: Identifiable, Equatable {
    var id: String { row.userID }
    let row: V4GroupMemberRowModel
    let detail: String
}

enum V4GroupMutePresentation {
    /// 被禁言成员的说明（成员行副标题只有一行）：有原因时放在最前；限时禁言显示截止时间（缺开始时间时显示时长），0 小时为永久。
    static func detail(_ mute: GroupMute) -> String {
        var parts: [String] = []
        if let reason = mute.reason?.groupTrimmedNonEmpty { parts.append(reason) }
        if mute.muteDurationHours > 0 {
            if let start = mute.mutedAt {
                let until = start.addingTimeInterval(TimeInterval(mute.muteDurationHours) * 3600)
                parts.append(RedCodeL10n.format("group_mute_until", groupTimeText(until)))
            } else {
                parts.append(RedCodeL10n.format("group_mute_hours", mute.muteDurationHours))
            }
        } else {
            parts.append(RedCodeL10n.string("v4_gm_mute_forever_detail"))
        }
        return parts.joined(separator: " · ")
    }
}

// MARK: - 群规则

struct V4GroupRuleItem: Identifiable, Equatable {
    let id: String
    let title: String
    let content: String
    let isActive: Bool

    init(id: String, title: String, content: String, isActive: Bool) {
        self.id = id
        self.title = title
        self.content = content
        self.isActive = isActive
    }

    init(_ rule: GroupRule) {
        self.init(id: rule.id, title: rule.title, content: rule.content, isActive: rule.isActive)
    }
}

/// 规则编辑表单：新增或编辑某一条。
enum V4GroupRuleFormMode: Equatable {
    case new
    case edit(String)
}

enum V4GroupRuleRules {
    /// 标题与内容去空白后都非空才能提交（与 v3 一致）。
    static func canSubmit(title: String, content: String, isSaving: Bool) -> Bool {
        !isSaving
            && !title.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
            && !content.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    static func canMoveUp(index: Int) -> Bool { index > 0 }
    static func canMoveDown(index: Int, count: Int) -> Bool { index < count - 1 }
}

// MARK: - 邀请审批

/// 邀请审批筛选（与 v3 `GroupInviteApprovalsView.Filter` 同值，作为 `status` 查询参数）。
enum V4GroupApprovalFilter: String, CaseIterable, Hashable, Sendable {
    case pending, approved, rejected, all

    var titleKey: String {
        switch self {
        case .pending: "group_invite_approval_pending"
        case .approved: "group_invite_approval_approved"
        case .rejected: "group_invite_approval_rejected"
        case .all: "group_invite_approval_filter_all"
        }
    }
}

struct V4GroupApprovalItem: Identifiable, Equatable {
    let id: String
    let inviterID: String
    let inviterName: String
    let invitee: V4GroupMemberRowModel
    let message: String?
    let time: String
    let status: GroupInviteApprovalStatus
    let rejectReason: String?

    init(
        id: String, inviterID: String, inviterName: String, invitee: V4GroupMemberRowModel,
        message: String?, time: String, status: GroupInviteApprovalStatus, rejectReason: String?
    ) {
        self.id = id
        self.inviterID = inviterID
        self.inviterName = inviterName
        self.invitee = invitee
        self.message = message
        self.time = time
        self.status = status
        self.rejectReason = rejectReason
    }

    init(_ approval: GroupInviteApproval, currentUserID: String) {
        self.init(
            id: approval.id,
            inviterID: approval.inviterID,
            inviterName: approval.inviterDisplayName,
            invitee: V4GroupMemberRowModel.make(
                RoomMember(userID: approval.inviteeID, username: approval.inviteeUsername, nickname: approval.inviteeNickname),
                role: .member, remark: nil, isMuted: false, currentUserID: currentUserID
            ),
            message: approval.message?.groupTrimmedNonEmpty,
            time: groupTimeText(approval.createdAt),
            status: approval.status,
            rejectReason: approval.status == .rejected ? approval.rejectReason?.groupTrimmedNonEmpty : nil
        )
    }
}

// MARK: - 群邀请收件箱

struct V4GroupInvitationItem: Identifiable, Equatable {
    let id: String
    let roomID: String
    let roomName: String
    let roomAvatarURL: String?
    let inviterName: String
    let message: String?
    let status: GroupInvitationStatus
    let time: String
    let expires: String?

    init(
        id: String, roomID: String, roomName: String, roomAvatarURL: String? = nil, inviterName: String,
        message: String?, status: GroupInvitationStatus, time: String, expires: String?
    ) {
        self.id = id
        self.roomID = roomID
        self.roomName = roomName
        self.roomAvatarURL = roomAvatarURL
        self.inviterName = inviterName
        self.message = message
        self.status = status
        self.time = time
        self.expires = expires
    }

    init(_ invitation: GroupInvitation) {
        self.init(
            id: invitation.id,
            roomID: invitation.roomID,
            roomName: invitation.roomName?.groupTrimmedNonEmpty ?? invitation.roomID,
            roomAvatarURL: invitation.roomAvatarURL,
            inviterName: invitation.inviterName?.groupTrimmedNonEmpty ?? invitation.inviterID,
            message: invitation.message?.groupTrimmedNonEmpty,
            status: invitation.status,
            time: groupTimeText(invitation.invitedAt),
            expires: invitation.expiresAt.map(groupTimeText)
        )
    }

    var statusKey: String { GroupPresentation.invitationStatusKey(status) }

    /// 状态标签色：待处理主色、已加入绿色、其余灰（原型 `INV_ST`）。
    var tagKind: V4GroupTag.Kind {
        switch status {
        case .pending: .owner
        case .accepted: .admin
        default: .plain
        }
    }
}

/// 收件箱页态：首次加载、加载失败（无数据时整页错误）、已加载。
enum V4GroupInvitationsPhase: Equatable {
    case loading
    case failed(String)
    case loaded

    static func resolve(isLoading: Bool, error: String?, isEmpty: Bool) -> V4GroupInvitationsPhase {
        guard isEmpty else { return .loaded }
        if isLoading { return .loading }
        if let error { return .failed(error) }
        return .loaded
    }
}

enum V4GroupInvitationSections {
    /// 待处理在前、已处理在后（各自保持服务端顺序）。
    static func split(_ items: [V4GroupInvitationItem]) -> (pending: [V4GroupInvitationItem], done: [V4GroupInvitationItem]) {
        (items.filter { $0.status == .pending }, items.filter { $0.status != .pending })
    }
}

/// 操作日志页态（与收件箱同规则：已有数据时错误只在底部提示）。
enum V4GroupLogsPhase: Equatable {
    case loading
    case failed(String)
    case loaded

    static func resolve(isLoading: Bool, error: String?, isEmpty: Bool) -> V4GroupLogsPhase {
        guard isEmpty else { return .loaded }
        if isLoading { return .loading }
        if let error { return .failed(error) }
        return .loaded
    }
}
