import Foundation
import RedCodeNetworking

// 后台开关「群成员资料仅群主/管理员可见」（`GET /settings/general` 的 `group_member_profile_admin_only`）的客户端口径。
// 服务端判定见 api-reference「群成员资料可见性」：同群、非好友、双方都不是群主/管理员时资料卡/用户详情/好友申请返回 403 `40305`，
// 成员列表与已读详情里的 `username` 为空串；消息体 `sender_username` 仍下发，所以显示名回落由客户端收口。
// 客户端只按当前群的成员数据判断（服务端看所有共同群，仍以服务端 40305 兜底）。全部是纯函数，便于单测。

/// 群内点成员头像/名称（聊天气泡、群成员列表）的处理结果。
public enum GroupMemberTapAction: Equatable, Sendable {
    /// 弹简易资料卡（群内直接联系），成员角色已按群主/管理员数据校正。
    case contact(RoomMember)
    /// 开关开启且目标是同群普通成员：不打开资料，只轻提示「无权查看该成员资料」。
    case restricted
    /// 保持原有行为（无反应）。
    case none
}

extension GroupPolicy {
    /// 开关开启时普通成员查看同群成员资料是否受限（真值表）：
    /// - 开关关闭、点自己、目标是好友：不受限；
    /// - 查看者是群主/管理员：不受限；
    /// - 目标是群主/管理员：不受限；
    /// - 其余（查看者普通成员或角色未知 × 目标普通成员或角色未知）：受限。
    public static func isMemberProfileRestricted(
        enabled: Bool,
        viewerRole: String?,
        targetRole: String?,
        isSelf: Bool,
        isFriend: Bool
    ) -> Bool {
        guard enabled, !isSelf, !isFriend else { return false }
        return !isManagerRole(viewerRole) && !isManagerRole(targetRole)
    }

    /// 点群成员：先走群内直接联系（群主/管理员点任何人、普通成员按 `member_can_contact_admins` 点群主/管理员）；
    /// 不能直接联系时，若开关开启、当前账号确定是普通成员、目标是在本群成员列表里的普通成员且不是好友，返回 `.restricted`；
    /// 其余保持原样（`.none`）。查看者角色未知（策略/成员未加载）时不给受限提示，避免误报。
    public func memberTapAction(
        userID: String,
        members: [RoomMember],
        profileAdminOnly: Bool,
        friendIDs: Set<String>
    ) -> GroupMemberTapAction {
        if let member = directContactMember(userID: userID, members: members) {
            return .contact(member)
        }
        guard profileAdminOnly, viewerRole == "member", !userID.isEmpty,
              let member = members.first(where: { $0.userID == userID }) else { return .none }
        let restricted = Self.isMemberProfileRestricted(
            enabled: profileAdminOnly,
            viewerRole: viewerRole,
            targetRole: role(of: member),
            isSelf: userID == currentUserID,
            isFriend: friendIDs.contains(userID)
        )
        return restricted ? .restricted : .none
    }

    /// 群聊消息发送者显示名（气泡、引用、置顶列表共用）：
    /// - 开关关闭：原样使用消息里的发送者名（`sender_nickname ?? sender_username`，行为不变）；
    /// - 开关开启但不受限（自己、好友、查看者或发送者是群主/管理员）：原样；
    /// - 开关开启且受限或无法确认（成员未加载/已退群、查看者角色未知）：不回落 `sender_username`，
    ///   只用群成员数据里的昵称，没有昵称时用「成员（ID 后 8 位）」占位，避免把手机号账号展示出来。
    /// - 以上之前：当前账号给发送者设了好友备注则一律用备注（V23-30：备注 > 昵称 > 账号）。
    public func senderDisplayName(
        senderID: String,
        rawName: String,
        members: [RoomMember],
        profileAdminOnly: Bool,
        friendIDs: Set<String>,
        remarks: [String: String] = [:]
    ) -> String {
        if let remark = Self.friendRemark(remarks, senderID: senderID) { return remark }
        if let remark = members.first(where: { $0.userID == senderID }).flatMap({ Self.effectiveRemark(member: $0, remark: nil) }) { return remark }
        guard profileAdminOnly, !senderID.isEmpty, senderID != currentUserID, !friendIDs.contains(senderID) else {
            return rawName
        }
        let member = members.first { $0.userID == senderID }
        let restricted = Self.isMemberProfileRestricted(
            enabled: true,
            viewerRole: viewerRole,
            targetRole: member.map(role(of:)),
            isSelf: false,
            isFriend: false
        )
        guard restricted else { return rawName }
        if let nickname = member?.nickname?.trimmingCharacters(in: .whitespacesAndNewlines), !nickname.isEmpty {
            return nickname
        }
        return Self.memberPlaceholderName(userID: senderID)
    }

    /// 策略未加载（群资料/成员尚未返回）时的发送者显示名：开关开启则按“无法确认”处理，同样不回落账号。
    public static func senderDisplayName(
        policy: GroupPolicy?,
        senderID: String,
        rawName: String,
        currentUserID: String,
        members: [RoomMember],
        profileAdminOnly: Bool,
        friendIDs: Set<String>,
        remarks: [String: String] = [:]
    ) -> String {
        let effective = policy ?? GroupPolicy(currentUserID: currentUserID, ownerID: nil)
        return effective.senderDisplayName(
            senderID: senderID, rawName: rawName, members: members,
            profileAdminOnly: profileAdminOnly, friendIDs: friendIDs, remarks: remarks
        )
    }

    /// 发送者的好友备注（去首尾空白后非空）；不是好友或没设备注返回 nil。
    public static func friendRemark(_ remarks: [String: String], senderID: String?) -> String? {
        guard let senderID, !senderID.isEmpty, let remark = remarks[senderID] else { return nil }
        let trimmed = remark.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }

    /// 群聊以外的场景（搜索结果、媒体预览、通知）里的发送者名：好友备注 > 原始发送者名。
    public static func friendAwareSenderName(senderID: String?, rawName: String, remarks: [String: String]) -> String {
        friendRemark(remarks, senderID: senderID) ?? rawName
    }

    /// 已读/未读名单一行：主名 备注 > 昵称 > 账号 > 占位；第二行与群成员列表同一规则（区分同名，受限成员不含账号）。
    public static func readerNames(
        userID: String, nickname: String?, username: String, remark: String?
    ) -> (primary: String, secondary: String?) {
        let member = RoomMember(userID: userID, username: username, nickname: nickname)
        return (memberPrimaryName(member, remark: remark), memberSecondaryLine(member, remark: remark))
    }

    /// 没有昵称且账号不可见时的占位名：「成员（ID 后 8 位）」，与群管理里未知成员的占位一致。
    public static func memberPlaceholderName(userID: String) -> String {
        RedCodeL10n.format("group_member_unknown", String(userID.suffix(8)))
    }

    /// 成员类显示名：昵称 > 账号（非空）> 占位。服务端在开关开启时把受限成员的 `username` 置空，这里不会显示空名。
    public static func memberSafeName(nickname: String?, username: String, userID: String) -> String {
        if let nickname = nickname?.trimmingCharacters(in: .whitespacesAndNewlines), !nickname.isEmpty {
            return nickname
        }
        let account = username.trimmingCharacters(in: .whitespacesAndNewlines)
        return account.isEmpty ? memberPlaceholderName(userID: userID) : account
    }

    /// 账号行文本：`username` 为空串（受限成员）时返回 nil，不渲染账号行。
    public static func accountLine(username: String) -> String? {
        let account = username.trimmingCharacters(in: .whitespacesAndNewlines)
        return account.isEmpty ? nil : "@\(account)"
    }
}
