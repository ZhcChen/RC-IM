package com.redcode.im.androidapp.core.model

import java.time.Instant

data class RoomInfo(
    val id: String,
    val name: String,
    val roomType: String = "group",
    val description: String? = null,
    val avatarUrl: String? = null,
    val avatarObjectKey: String? = null,
    val ownerId: String? = null,
    val createdAt: Instant? = null,
    val updatedAt: Instant? = null,
    val memberCount: Int? = null,
    val isFavorited: Boolean = false,
)

data class RoomMember(
    val userId: String,
    val username: String,
    val nickname: String? = null,
    val avatarUrl: String? = null,
    val avatarObjectKey: String? = null,
    val role: String = "member",
    val joinedAt: Instant? = null,
    /** 服务端随成员列表返回的、查看者对该成员的好友备注（无则 null）；显示名优先级见 [groupMemberLabel]。 */
    val friendRemark: String? = null,
) {
    /** 昵称 > 账号 > userId；「群成员资料仅群主/管理员可见」开启时不回落到账号（见 [memberFallbackDisplayName]）。 */
    val displayName: String = memberFallbackDisplayName(nickname, username, userId)
}

data class GroupSettingsInfo(
    val roomId: String,
    val joinApprovalRequired: Boolean = false,
    val memberCanInvite: Boolean = true,
    val memberCanAddFriends: Boolean = true,
    val memberCanPinMessages: Boolean = false,
    val inviteRequiresApproval: Boolean = false,
    val memberCanCreatePolls: Boolean = false,
    val requireAdminToAddFriends: Boolean = false,
    /** 普通成员可点击群主/管理员头像直接私聊（旧服务端无此字段时视为关闭）。 */
    val memberCanContactAdmins: Boolean = false,
    val maxMembers: Int = 500,
    val globalMuteEnabled: Boolean = false,
    val globalMuteUntil: Instant? = null,
    val globalMuteReason: String? = null,
    val globalMuteSetBy: String? = null,
)

data class MyMuteInfo(
    val isMuted: Boolean,
    val reason: String? = null,
    val mutedAt: Instant? = null,
    val muteUntil: Instant? = null,
)

data class GroupSettingsSnapshot(
    val settings: GroupSettingsInfo,
    val myMute: MyMuteInfo? = null,
)

data class AddMembersResult(
    val addedUserIds: List<String>,
    val skippedUserIds: List<String> = emptyList(),
    /** 019 FR-034：因对方“谁可以拉我进群”设置改发群邀请的人。 */
    val invitedUserIds: List<String> = emptyList(),
    /** 019 FR-034：被拒绝（拉黑等）的人：user_id → reason。 */
    val rejectedUserIds: List<String> = emptyList(),
    /** 此次成功加入且曾被 remove_member 移出过的人（仅提示，不拦截）。 */
    val readdedUserIds: List<String> = emptyList(),
)

data class GroupAdmin(
    val id: String,
    val roomId: String,
    val adminId: String,
    val appointedBy: String,
    val role: String = "admin",
    val permissions: List<String> = emptyList(),
    val appointedAt: Instant? = null,
)

data class GroupMute(
    val id: String,
    val roomId: String,
    val userId: String,
    val mutedBy: String,
    val reason: String? = null,
    val muteDurationHours: Int = 24,
    val mutedAt: Instant? = null,
    val unmutedAt: Instant? = null,
    val isActive: Boolean = true,
)

data class GroupRule(
    val id: String,
    val roomId: String,
    val title: String,
    val content: String,
    val creatorId: String,
    val orderIndex: Int = 0,
    val isActive: Boolean = true,
    val createdAt: Instant? = null,
    val updatedAt: Instant? = null,
)

enum class JoinRequestStatus {
    Pending,
    Approved,
    Rejected,
}

data class GroupJoinStatus(
    val room: RoomInfo,
    val isMember: Boolean,
    val joinApprovalRequired: Boolean,
    val request: GroupJoinRequest? = null,
)

data class GroupJoinRequest(
    val id: String,
    val roomId: String,
    val applicantId: String,
    val message: String? = null,
    val status: JoinRequestStatus = JoinRequestStatus.Pending,
    val reviewerId: String? = null,
    val reviewMessage: String? = null,
    val createdAt: Instant? = null,
    val reviewedAt: Instant? = null,
)

data class GroupOperationLogPage(
    val logs: List<GroupOperationLog>,
    val nextCursor: String? = null,
    val hasMore: Boolean = false,
)

data class GroupOperationLog(
    val id: String,
    val roomId: String,
    val operatorId: String,
    val targetUserId: String? = null,
    val operationType: String,
    val createdAt: Instant? = null,
    val ruleId: String? = null,
    val ruleTitle: String? = null,
)

/** 群封禁名单中的一条仍生效的封禁；[expiresAt] 为 null 表示永久封禁。 */
data class GroupBan(
    val userId: String,
    val username: String = "",
    val nickname: String? = null,
    val avatarUrl: String? = null,
    val avatarObjectKey: String? = null,
    val bannedBy: String? = null,
    val bannedByUsername: String? = null,
    val bannedByNickname: String? = null,
    val reason: String? = null,
    val bannedAt: Instant? = null,
    val expiresAt: Instant? = null,
) {
    val displayName: String get() = nickname?.takeIf { it.isNotBlank() } ?: username.ifBlank { userId }
    val bannedByDisplayName: String? get() = bannedByNickname?.takeIf { it.isNotBlank() } ?: bannedByUsername?.takeIf { it.isNotBlank() }
    val isPermanent: Boolean get() = expiresAt == null
}

data class GroupBanPage(
    val bans: List<GroupBan>,
    val total: Long = 0,
    val nextCursor: String? = null,
    val hasMore: Boolean = false,
)

enum class GroupInvitationStatus {
    Pending,
    Accepted,
    Declined,
    Expired,
}

data class GroupInvitation(
    val id: String,
    val roomId: String,
    val roomName: String? = null,
    val roomAvatarUrl: String? = null,
    val inviterId: String,
    val inviterName: String? = null,
    val inviteeId: String,
    val message: String? = null,
    val status: GroupInvitationStatus = GroupInvitationStatus.Pending,
    val invitedAt: Instant? = null,
    val respondedAt: Instant? = null,
    val expiresAt: Instant? = null,
)

enum class InviteApprovalStatus {
    Pending,
    Approved,
    Rejected,
    ;

    companion object {
        /** 未知值按待审核处理，避免误显示为已通过。 */
        fun fromWire(value: String?): InviteApprovalStatus =
            when (value?.trim()?.lowercase()) {
                "approved" -> Approved
                "rejected" -> Rejected
                else -> Pending
            }
    }
}

data class GroupInviteApproval(
    val id: String,
    val roomId: String,
    val inviterId: String,
    val inviterName: String,
    val inviteeId: String,
    val inviteeName: String,
    val message: String? = null,
    val status: InviteApprovalStatus = InviteApprovalStatus.Pending,
    val reviewedBy: String? = null,
    val reviewedAt: Instant? = null,
    val rejectReason: String? = null,
    val createdAt: Instant? = null,
)

/** 邀请被跳过的原因；未知值走兜底提示。 */
enum class InviteSkipReason {
    Self,
    UserNotFound,
    AlreadyMember,
    AlreadyPending,
    AlreadyInvited,

    /** 019 T043/T045：邀请人与被邀请人任一方拉黑。 */
    Blocked,
    Unknown,
    ;

    companion object {
        fun fromWire(value: String?): InviteSkipReason =
            when (value?.trim()?.lowercase()) {
                "self" -> Self
                "user_not_found" -> UserNotFound
                "already_member" -> AlreadyMember
                "already_pending" -> AlreadyPending
                "already_invited" -> AlreadyInvited
                "blocked" -> Blocked
                else -> Unknown
            }
    }
}

data class SkippedInvitee(val userId: String, val reason: InviteSkipReason)

/** POST /rooms/{id}/invitations 的完整结果；旧响应缺字段时后两项为空。 */
data class GroupInvitationSubmitResult(
    val invitations: List<GroupInvitation> = emptyList(),
    val pendingApprovals: List<GroupInviteApproval> = emptyList(),
    val skipped: List<SkippedInvitee> = emptyList(),
)

data class GroupAnnouncement(
    val roomId: String,
    val content: String,
    val createdBy: String,
    val updatedBy: String,
    val createdAt: Instant? = null,
    val updatedAt: Instant? = null,
)
