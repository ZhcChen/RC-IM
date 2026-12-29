package com.redcode.im.androidapp.data.rooms

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AddMembersResult
import com.redcode.im.androidapp.core.model.GroupAdmin
import com.redcode.im.androidapp.core.model.GroupAnnouncement
import com.redcode.im.androidapp.core.model.GroupInvitation
import com.redcode.im.androidapp.core.model.GroupInvitationStatus
import com.redcode.im.androidapp.core.model.GroupInvitationSubmitResult
import com.redcode.im.androidapp.core.model.GroupInviteApproval
import com.redcode.im.androidapp.core.model.InviteApprovalStatus
import com.redcode.im.androidapp.core.model.InviteSkipReason
import com.redcode.im.androidapp.core.model.SkippedInvitee
import com.redcode.im.androidapp.core.model.GroupJoinRequest
import com.redcode.im.androidapp.core.model.GroupMute
import com.redcode.im.androidapp.core.model.GroupBan
import com.redcode.im.androidapp.core.model.GroupBanPage
import com.redcode.im.androidapp.core.model.GroupOperationLog
import com.redcode.im.androidapp.core.model.GroupRule
import com.redcode.im.androidapp.core.model.GroupSettingsInfo
import com.redcode.im.androidapp.core.model.GroupSettingsSnapshot
import com.redcode.im.androidapp.core.model.JoinRequestStatus
import com.redcode.im.androidapp.core.model.MyMuteInfo
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import kotlinx.serialization.EncodeDefault
import kotlinx.serialization.ExperimentalSerializationApi
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.intOrNull
import kotlinx.serialization.json.jsonPrimitive

@Serializable
data class BackendRoomInfo(
    val id: String,
    val name: String,
    @SerialName("room_type")
    val roomType: String = "group",
    val description: String? = null,
    @SerialName("avatar_url")
    val avatarUrl: String? = null,
    @SerialName("avatar_object_key")
    val avatarObjectKey: String? = null,
    @SerialName("owner_id")
    val ownerId: String? = null,
    @SerialName("created_at")
    val createdAt: String? = null,
    @SerialName("updated_at")
    val updatedAt: String? = null,
) {
    fun toDomain(): RoomInfo =
        RoomInfo(
            id = id,
            name = name,
            roomType = roomType,
            description = description,
            avatarUrl = avatarUrl,
            avatarObjectKey = avatarObjectKey,
            ownerId = ownerId,
            createdAt = parseInstant(createdAt),
            updatedAt = parseInstant(updatedAt),
        )
}

@Serializable
data class BackendRoomMember(
    @SerialName("user_id")
    val userId: String,
    val username: String? = null,
    val nickname: String? = null,
    @SerialName("avatar_url")
    val avatarUrl: String? = null,
    @SerialName("avatar_object_key")
    val avatarObjectKey: String? = null,
    val role: String = "member",
    @SerialName("joined_at")
    val joinedAt: String? = null,
    @SerialName("friend_remark")
    val friendRemark: String? = null,
) {
    fun toDomain(): RoomMember =
        RoomMember(
            userId = userId,
            username = username ?: userId,
            nickname = nickname,
            avatarUrl = avatarUrl,
            avatarObjectKey = avatarObjectKey,
            role = role,
            joinedAt = parseInstant(joinedAt),
            friendRemark = friendRemark?.trim()?.takeIf { it.isNotEmpty() },
        )
}

@Serializable
data class BackendGroupSettings(
    @SerialName("room_id")
    val roomId: String,
    @SerialName("join_approval_required")
    val joinApprovalRequired: Boolean = false,
    @SerialName("member_can_invite")
    val memberCanInvite: Boolean = true,
    @SerialName("member_can_add_friends")
    val memberCanAddFriends: Boolean = true,
    @SerialName("member_can_pin_messages")
    val memberCanPinMessages: Boolean = false,
    @SerialName("invite_requires_approval")
    val inviteRequiresApproval: Boolean = false,
    @SerialName("member_can_create_polls")
    val memberCanCreatePolls: Boolean = false,
    @SerialName("require_admin_to_add_friends")
    val requireAdminToAddFriends: Boolean = false,
    @SerialName("member_can_contact_admins")
    val memberCanContactAdmins: Boolean = false,
    @SerialName("max_members")
    val maxMembers: Int = 500,
    @SerialName("global_mute_enabled")
    val globalMuteEnabled: Boolean = false,
    @SerialName("global_mute_until")
    val globalMuteUntil: String? = null,
    @SerialName("global_mute_reason")
    val globalMuteReason: String? = null,
    @SerialName("global_mute_set_by")
    val globalMuteSetBy: String? = null,
) {
    fun toDomain(): GroupSettingsInfo =
        GroupSettingsInfo(
            roomId = roomId,
            joinApprovalRequired = joinApprovalRequired,
            memberCanInvite = memberCanInvite,
            memberCanAddFriends = memberCanAddFriends,
            memberCanPinMessages = memberCanPinMessages,
            inviteRequiresApproval = inviteRequiresApproval,
            memberCanCreatePolls = memberCanCreatePolls,
            requireAdminToAddFriends = requireAdminToAddFriends,
            memberCanContactAdmins = memberCanContactAdmins,
            maxMembers = maxMembers,
            globalMuteEnabled = globalMuteEnabled,
            globalMuteUntil = parseInstant(globalMuteUntil),
            globalMuteReason = globalMuteReason,
            globalMuteSetBy = globalMuteSetBy,
        )
}

@Serializable
data class BackendMyMuteInfo(
    @SerialName("is_muted")
    val isMuted: Boolean = false,
    val reason: String? = null,
    @SerialName("muted_at")
    val mutedAt: String? = null,
    @SerialName("mute_until")
    val muteUntil: String? = null,
) {
    fun toDomain(): MyMuteInfo =
        MyMuteInfo(
            isMuted = isMuted,
            reason = reason,
            mutedAt = parseInstant(mutedAt),
            muteUntil = parseInstant(muteUntil),
        )
}

@Serializable
data class GroupSettingsResponse(
    val settings: BackendGroupSettings,
    @SerialName("my_mute")
    val myMute: BackendMyMuteInfo? = null,
) {
    fun toDomain(): GroupSettingsSnapshot =
        GroupSettingsSnapshot(settings = settings.toDomain(), myMute = myMute?.toDomain())
}

@Serializable
data class BackendGroupAdmin(
    val id: String,
    @SerialName("room_id")
    val roomId: String,
    @SerialName("admin_id")
    val adminId: String,
    @SerialName("appointed_by")
    val appointedBy: String,
    val role: String = "admin",
    val permissions: List<String>? = null,
    @SerialName("appointed_at")
    val appointedAt: String? = null,
) {
    fun toDomain(): GroupAdmin =
        GroupAdmin(
            id = id,
            roomId = roomId,
            adminId = adminId,
            appointedBy = appointedBy,
            role = role,
            permissions = permissions.orEmpty(),
            appointedAt = parseInstant(appointedAt),
        )
}

@Serializable
data class BackendGroupMute(
    val id: String,
    @SerialName("room_id")
    val roomId: String,
    @SerialName("user_id")
    val userId: String,
    @SerialName("muted_by")
    val mutedBy: String,
    val reason: String? = null,
    @SerialName("mute_duration_hours")
    val muteDurationHours: Int = 24,
    @SerialName("muted_at")
    val mutedAt: String? = null,
    @SerialName("unmuted_at")
    val unmutedAt: String? = null,
    @SerialName("is_active")
    val isActive: Boolean = true,
) {
    fun toDomain(): GroupMute =
        GroupMute(
            id = id,
            roomId = roomId,
            userId = userId,
            mutedBy = mutedBy,
            reason = reason,
            muteDurationHours = muteDurationHours,
            mutedAt = parseInstant(mutedAt),
            unmutedAt = parseInstant(unmutedAt),
            isActive = isActive,
        )
}

@Serializable
data class BackendGroupRule(
    val id: String,
    @SerialName("room_id")
    val roomId: String,
    val title: String,
    val content: String,
    @SerialName("creator_id")
    val creatorId: String,
    @SerialName("order_index")
    val orderIndex: Int = 0,
    @SerialName("is_active")
    val isActive: Boolean = true,
    @SerialName("created_at")
    val createdAt: String? = null,
    @SerialName("updated_at")
    val updatedAt: String? = null,
) {
    fun toDomain(): GroupRule =
        GroupRule(
            id = id,
            roomId = roomId,
            title = title,
            content = content,
            creatorId = creatorId,
            orderIndex = orderIndex,
            isActive = isActive,
            createdAt = parseInstant(createdAt),
            updatedAt = parseInstant(updatedAt),
        )
}

@Serializable
data class BackendGroupJoinRequest(
    val id: String,
    @SerialName("room_id")
    val roomId: String,
    @SerialName("applicant_id")
    val applicantId: String,
    val message: String? = null,
    val status: JsonElement? = null,
    @SerialName("reviewer_id")
    val reviewerId: String? = null,
    @SerialName("review_message")
    val reviewMessage: String? = null,
    @SerialName("created_at")
    val createdAt: String? = null,
    @SerialName("reviewed_at")
    val reviewedAt: String? = null,
) {
    fun toDomain(): GroupJoinRequest =
        GroupJoinRequest(
            id = id,
            roomId = roomId,
            applicantId = applicantId,
            message = message,
            status = status.toJoinRequestStatus(),
            reviewerId = reviewerId,
            reviewMessage = reviewMessage,
            createdAt = parseInstant(createdAt),
            reviewedAt = parseInstant(reviewedAt),
        )
}

@Serializable
data class GroupJoinStatusResponse(
    val room: BackendRoomInfo,
    @SerialName("is_member") val isMember: Boolean,
    @SerialName("join_approval_required") val joinApprovalRequired: Boolean,
    val request: BackendGroupJoinRequest? = null,
) {
    fun toDomain() = com.redcode.im.androidapp.core.model.GroupJoinStatus(
        room.toDomain(), isMember, joinApprovalRequired, request?.toDomain(),
    )
}

@Serializable
data class BackendGroupOperationLog(
    val id: String,
    @SerialName("room_id")
    val roomId: String,
    @SerialName("operator_id")
    val operatorId: String,
    @SerialName("target_user_id")
    val targetUserId: String? = null,
    @SerialName("operation_type")
    val operationType: String,
    @SerialName("operation_data")
    val operationData: JsonElement? = null,
    @SerialName("created_at")
    val createdAt: String? = null,
) {
    private fun ruleField(key: String): String? {
        if (operationType !in setOf("create_rule", "update_rule", "delete_rule")) return null
        val value = (operationData as? kotlinx.serialization.json.JsonObject)?.get(key)
            as? kotlinx.serialization.json.JsonPrimitive ?: return null
        return value.contentOrNull?.trim()?.takeIf { value.isString && it.isNotBlank() }
    }

    fun toDomain(): GroupOperationLog =
        GroupOperationLog(
            id = id,
            roomId = roomId,
            operatorId = operatorId,
            targetUserId = targetUserId,
            operationType = operationType,
            createdAt = parseInstant(createdAt),
            ruleId = ruleField("rule_id"),
            ruleTitle = ruleField("title"),
        )
}

@Serializable
data class BackendGroupBan(
    @SerialName("user_id")
    val userId: String,
    val username: String = "",
    val nickname: String? = null,
    @SerialName("avatar_url")
    val avatarUrl: String? = null,
    @SerialName("avatar_object_key")
    val avatarObjectKey: String? = null,
    @SerialName("banned_by")
    val bannedBy: String? = null,
    @SerialName("banned_by_username")
    val bannedByUsername: String? = null,
    @SerialName("banned_by_nickname")
    val bannedByNickname: String? = null,
    val reason: String? = null,
    @SerialName("banned_at")
    val bannedAt: String? = null,
    @SerialName("expires_at")
    val expiresAt: String? = null,
) {
    fun toDomain(): GroupBan =
        GroupBan(
            userId = userId,
            username = username,
            nickname = nickname,
            avatarUrl = avatarUrl,
            avatarObjectKey = avatarObjectKey,
            bannedBy = bannedBy,
            bannedByUsername = bannedByUsername,
            bannedByNickname = bannedByNickname,
            reason = reason?.trim()?.takeIf { it.isNotEmpty() },
            bannedAt = parseInstant(bannedAt),
            expiresAt = parseInstant(expiresAt),
        )
}

/** `GET /rooms/:room_id/bans`；`has_more` 缺失或 `has_more=true` 却没有 `next_cursor` 视为响应不合法。 */
@Serializable
data class ListBansResponse(
    val bans: List<BackendGroupBan> = emptyList(),
    val total: Long = 0,
    @SerialName("next_cursor") val nextCursor: String? = null,
    @SerialName("has_more") val hasMore: Boolean? = null,
) {
    fun toDomainPage(): GroupBanPage {
        val more = requireNotNull(hasMore) { AppText.string(R.string.v4_groups_bans_load_failed) }
        require(!more || !nextCursor.isNullOrBlank()) { AppText.string(R.string.v4_groups_bans_load_failed) }
        return GroupBanPage(bans.map { it.toDomain() }, total, nextCursor, more)
    }
}

@Serializable
data class CreateGroupRoomRequest(
    val name: String,
    val description: String? = null,
    @OptIn(ExperimentalSerializationApi::class)
    @EncodeDefault
    @SerialName("room_type")
    val roomType: String = "group",
    @SerialName("member_ids")
    val memberIds: List<String>,
)

@Serializable
data class UpdateRoomRequest(
    val name: String? = null,
    val description: String? = null,
)

@Serializable
data class AddGroupMembersRequest(
    @SerialName("user_ids")
    val userIds: List<String>,
)

@Serializable
data class UpdateNotificationSettingsRequest(
    @SerialName("notification_settings")
    val notificationSettings: Int,
)

@Serializable
data class UpdateGroupSettingsRequest(
    @SerialName("join_approval_required")
    val joinApprovalRequired: Boolean? = null,
    @SerialName("member_can_invite")
    val memberCanInvite: Boolean? = null,
    @SerialName("member_can_add_friends")
    val memberCanAddFriends: Boolean? = null,
    @SerialName("member_can_pin_messages")
    val memberCanPinMessages: Boolean? = null,
    @SerialName("invite_requires_approval")
    val inviteRequiresApproval: Boolean? = null,
    @SerialName("member_can_create_polls")
    val memberCanCreatePolls: Boolean? = null,
    @SerialName("require_admin_to_add_friends")
    val requireAdminToAddFriends: Boolean? = null,
    @SerialName("member_can_contact_admins")
    val memberCanContactAdmins: Boolean? = null,
    @SerialName("max_members")
    val maxMembers: Int? = null,
)

@Serializable
data class UpdateGlobalMuteRequest(
    val enabled: Boolean,
    val reason: String? = null,
    @SerialName("duration_minutes")
    val durationMinutes: Int? = null,
)

@Serializable
data class AppointAdminRequest(
    @SerialName("user_id")
    val userId: String,
    @OptIn(ExperimentalSerializationApi::class)
    @EncodeDefault
    val role: String = "admin",
    val permissions: List<String>? = null,
)

@Serializable
data class BanUserRequest(
    @SerialName("user_id")
    val userId: String,
    val reason: String? = null,
    @SerialName("duration_days")
    val durationDays: Int? = null,
)

@Serializable
data class MuteUserRequest(
    @SerialName("user_id")
    val userId: String,
    val reason: String? = null,
    @SerialName("mute_duration_hours")
    val muteDurationHours: Int? = null,
)

@Serializable
data class CreateRuleRequest(
    val title: String,
    val content: String,
    @SerialName("order_index")
    val orderIndex: Int? = null,
)

@Serializable
data class UpdateRuleRequest(
    val title: String? = null,
    val content: String? = null,
    @SerialName("order_index")
    val orderIndex: Int? = null,
    @SerialName("is_active")
    val isActive: Boolean? = null,
)

@Serializable
data class CreateJoinRequestRequest(
    val message: String? = null,
)

@Serializable
data class ReviewJoinRequestRequest(
    val status: String,
    @SerialName("review_message")
    val reviewMessage: String? = null,
)

@Serializable
data class CreateRoomResponse(
    val room: BackendRoomInfo,
    // 019 FR-034：建群时按对方拉群隐私的处理结果（旧服务端没有这些字段）。
    @SerialName("added_user_ids")
    val addedUserIds: List<String> = emptyList(),
    @SerialName("invited_user_ids")
    val invitedUserIds: List<String> = emptyList(),
    @SerialName("rejected_user_ids")
    val rejectedUserIds: List<String> = emptyList(),
    val rejected: List<BackendRejectedMember> = emptyList(),
) {
    fun outcome(): GroupAddOutcome = GroupAddOutcome.of(addedUserIds, emptyList(), invitedUserIds, rejectedUserIds, rejected)
}

/** 019 FR-034：`rejected[{user_id, reason}]`（reason 目前只有 `blocked`）。 */
@Serializable
data class BackendRejectedMember(
    @SerialName("user_id")
    val userId: String = "",
    val reason: String? = null,
)

@Serializable
data class RoomDetailResponse(val room: BackendRoomInfo)

@Serializable
data class UpdateRoomResponse(val room: BackendRoomInfo? = null)

@Serializable
data class AddGroupMembersResponse(
    @SerialName("added_user_ids")
    val addedUserIds: List<String> = emptyList(),
    @SerialName("skipped_user_ids")
    val skippedUserIds: List<String> = emptyList(),
    @SerialName("invited_user_ids")
    val invitedUserIds: List<String> = emptyList(),
    @SerialName("rejected_user_ids")
    val rejectedUserIds: List<String> = emptyList(),
    val rejected: List<BackendRejectedMember> = emptyList(),
    @SerialName("readded_user_ids")
    val readdedUserIds: List<String> = emptyList(),
) {
    fun toDomain(): AddMembersResult {
        val outcome = GroupAddOutcome.of(addedUserIds, skippedUserIds, invitedUserIds, rejectedUserIds, rejected, readdedUserIds)
        return AddMembersResult(
            addedUserIds = outcome.addedUserIds,
            skippedUserIds = outcome.skippedUserIds,
            invitedUserIds = outcome.invitedUserIds,
            rejectedUserIds = outcome.rejectedUserIds,
            readdedUserIds = outcome.readdedUserIds,
        )
    }
}

@Serializable
data class ListAdminsResponse(val admins: List<BackendGroupAdmin> = emptyList())

@Serializable
data class AppointAdminResponse(val admin: BackendGroupAdmin)

@Serializable
data class ListMutedUsersResponse(val mutes: List<BackendGroupMute> = emptyList())

@Serializable
data class MuteUserResponse(val mute: BackendGroupMute)

@Serializable
data class ListRulesResponse(val rules: List<BackendGroupRule> = emptyList())

@Serializable
data class CreateRuleResponse(val rule: BackendGroupRule)

@Serializable
data class ListJoinRequestsResponse(val requests: List<BackendGroupJoinRequest> = emptyList())

@Serializable
data class CreateJoinRequestResponse(val request: BackendGroupJoinRequest)

@Serializable
data class ListOperationLogsResponse(
    val logs: List<BackendGroupOperationLog> = emptyList(),
    val total: Long = 0,
    @SerialName("next_cursor") val nextCursor: String? = null,
    @SerialName("has_more") val hasMore: Boolean? = null,
) {
    fun toDomainPage(): com.redcode.im.androidapp.core.model.GroupOperationLogPage {
        val more = requireNotNull(hasMore) { AppText.string(R.string.g3_logs_load_failed) }
        require(!more || !nextCursor.isNullOrBlank()) { AppText.string(R.string.g3_logs_load_failed) }
        return com.redcode.im.androidapp.core.model.GroupOperationLogPage(logs.map { it.toDomain() }, nextCursor, more)
    }
}

@Serializable
data class BackendGroupDirectoryEntry(
    @SerialName("room_id")
    val roomId: String,
    val name: String,
    val description: String? = null,
    @SerialName("avatar_url")
    val avatarUrl: String? = null,
    @SerialName("avatar_object_key")
    val avatarObjectKey: String? = null,
    @SerialName("member_count")
    val memberCount: Int = 0,
    @SerialName("is_favorited")
    val isFavorited: Boolean = false,
    @SerialName("favorited_at")
    val favoritedAt: String? = null,
) {
    fun toDomain(): RoomInfo =
        RoomInfo(
            id = roomId,
            name = name,
            description = description,
            avatarUrl = avatarUrl,
            avatarObjectKey = avatarObjectKey,
            memberCount = memberCount,
            isFavorited = isFavorited,
        )
}

@Serializable
data class GroupDirectoryFavoriteResponse(
    @SerialName("room_id")
    val roomId: String,
    @SerialName("is_favorited")
    val isFavorited: Boolean = false,
    @SerialName("favorited_at")
    val favoritedAt: String? = null,
)

@Serializable
data class BackendGroupInvitation(
    val id: String,
    @SerialName("room_id")
    val roomId: String,
    @SerialName("inviter_id")
    val inviterId: String,
    @SerialName("invitee_id")
    val inviteeId: String,
    val message: String? = null,
    val status: JsonElement? = null,
    @SerialName("invited_at")
    val invitedAt: String? = null,
    @SerialName("responded_at")
    val respondedAt: String? = null,
    @SerialName("expires_at")
    val expiresAt: String? = null,
) {
    fun toDomain(): GroupInvitation =
        GroupInvitation(
            id = id,
            roomId = roomId,
            inviterId = inviterId,
            inviteeId = inviteeId,
            message = message,
            status = status.toInvitationStatus(),
            invitedAt = parseInstant(invitedAt),
            respondedAt = parseInstant(respondedAt),
            expiresAt = parseInstant(expiresAt),
        )
}

@Serializable
data class BackendReceivedGroupInvitation(
    val id: String,
    @SerialName("room_id")
    val roomId: String,
    @SerialName("room_name")
    val roomName: String,
    @SerialName("room_avatar_url")
    val roomAvatarUrl: String? = null,
    @SerialName("inviter_id")
    val inviterId: String,
    @SerialName("inviter_name")
    val inviterName: String,
    @SerialName("invitee_id")
    val inviteeId: String,
    val message: String? = null,
    val status: JsonElement? = null,
    @SerialName("invited_at")
    val invitedAt: String? = null,
    @SerialName("responded_at")
    val respondedAt: String? = null,
    @SerialName("expires_at")
    val expiresAt: String? = null,
) {
    fun toDomain(): GroupInvitation =
        GroupInvitation(
            id = id,
            roomId = roomId,
            roomName = roomName,
            roomAvatarUrl = roomAvatarUrl,
            inviterId = inviterId,
            inviterName = inviterName,
            inviteeId = inviteeId,
            message = message,
            status = status.toInvitationStatus(),
            invitedAt = parseInstant(invitedAt),
            respondedAt = parseInstant(respondedAt),
            expiresAt = parseInstant(expiresAt),
        )
}

@Serializable
data class CreateGroupInvitationsRequest(
    @SerialName("user_ids")
    val userIds: List<String>,
    val message: String? = null,
)

@Serializable
data class CreateGroupInvitationsResponse(
    val invitations: List<BackendGroupInvitation> = emptyList(),
    @SerialName("pending_approvals")
    val pendingApprovals: List<BackendGroupInviteApproval> = emptyList(),
    val skipped: List<BackendSkippedInvitee> = emptyList(),
) {
    fun toDomain(): GroupInvitationSubmitResult =
        GroupInvitationSubmitResult(
            invitations = invitations.map { it.toDomain() },
            pendingApprovals = pendingApprovals.map { it.toDomain() },
            skipped = skipped.map { SkippedInvitee(it.userId, InviteSkipReason.fromWire(it.reason)) },
        )
}

@Serializable
data class BackendSkippedInvitee(
    @SerialName("user_id")
    val userId: String = "",
    val reason: String? = null,
)

@Serializable
data class BackendGroupInviteApproval(
    val id: String,
    @SerialName("room_id")
    val roomId: String = "",
    @SerialName("inviter_id")
    val inviterId: String = "",
    @SerialName("inviter_username")
    val inviterUsername: String? = null,
    @SerialName("inviter_nickname")
    val inviterNickname: String? = null,
    @SerialName("invitee_id")
    val inviteeId: String = "",
    @SerialName("invitee_username")
    val inviteeUsername: String? = null,
    @SerialName("invitee_nickname")
    val inviteeNickname: String? = null,
    val message: String? = null,
    val status: String? = null,
    @SerialName("reviewed_by")
    val reviewedBy: String? = null,
    @SerialName("reviewed_at")
    val reviewedAt: String? = null,
    @SerialName("reject_reason")
    val rejectReason: String? = null,
    @SerialName("created_at")
    val createdAt: String? = null,
) {
    fun toDomain(): GroupInviteApproval =
        GroupInviteApproval(
            id = id,
            roomId = roomId,
            inviterId = inviterId,
            inviterName = inviterNickname?.takeIf { it.isNotBlank() } ?: inviterUsername?.takeIf { it.isNotBlank() } ?: inviterId,
            inviteeId = inviteeId,
            inviteeName = inviteeNickname?.takeIf { it.isNotBlank() } ?: inviteeUsername?.takeIf { it.isNotBlank() } ?: inviteeId,
            message = message?.takeIf { it.isNotBlank() },
            status = InviteApprovalStatus.fromWire(status),
            reviewedBy = reviewedBy,
            reviewedAt = parseInstant(reviewedAt),
            rejectReason = rejectReason?.takeIf { it.isNotBlank() },
            createdAt = parseInstant(createdAt),
        )
}

@Serializable
data class ListInviteApprovalsResponse(
    val approvals: List<BackendGroupInviteApproval> = emptyList(),
)

@Serializable
data class RejectInviteApprovalRequest(
    val reason: String? = null,
)

@Serializable
data class ListReceivedInvitationsResponse(
    val invitations: List<BackendReceivedGroupInvitation> = emptyList(),
)

@Serializable
data class RespondGroupInvitationRequest(
    val status: String,
)

@Serializable
data class BackendGroupAnnouncement(
    val roomId: String,
    val content: String,
    val createdBy: String,
    val updatedBy: String,
    val createdAt: String? = null,
    val updatedAt: String? = null,
) {
    fun toDomain(): GroupAnnouncement =
        GroupAnnouncement(
            roomId = roomId,
            content = content,
            createdBy = createdBy,
            updatedBy = updatedBy,
            createdAt = parseInstant(createdAt),
            updatedAt = parseInstant(updatedAt),
        )
}

@Serializable
data class UpdateGroupAnnouncementRequest(
    val content: String,
)

@Serializable
data class RoomAvatarDirectUploadRequest(
    val filename: String,
    @SerialName("content_type")
    val contentType: String,
    @SerialName("file_size")
    val fileSize: Long,
)

@Serializable
data class RoomAvatarDirectUploadSignature(
    val url: String,
    val method: String = "PUT",
    val headers: Map<String, String> = emptyMap(),
    val key: String? = null,
)

@Serializable
data class RoomAvatarDirectUploadResponse(
    val success: Boolean,
    val message: String = "",
    val key: String? = null,
    val signature: RoomAvatarDirectUploadSignature? = null,
)

@Serializable
data class CommitRoomAvatarUploadRequest(
    val key: String,
)

@Serializable
data class CommitRoomAvatarUploadResponse(
    val success: Boolean,
    val message: String = "",
    @SerialName("avatar_url")
    val avatarUrl: String? = null,
)

@Serializable
data class TransferRoomOwnerRequest(
    @SerialName("new_owner_id")
    val newOwnerId: String,
)

@Serializable
data class TransferRoomOwnerResponse(
    @SerialName("room_id")
    val roomId: String,
    @SerialName("owner_id")
    val ownerId: String,
)

private fun parseInstant(value: String?): Instant? =
    value
        ?.takeIf { it.isNotBlank() }
        ?.let { runCatching { Instant.parse(it) }.getOrNull() }

private fun JsonElement?.toJoinRequestStatus(): JoinRequestStatus {
    val primitive = this?.jsonPrimitive ?: return JoinRequestStatus.Pending
    return when (primitive.intOrNull ?: primitive.contentOrNull?.lowercase()) {
        1, "1", "approved" -> JoinRequestStatus.Approved
        2, "2", "rejected" -> JoinRequestStatus.Rejected
        else -> JoinRequestStatus.Pending
    }
}

private fun JsonElement?.toInvitationStatus(): GroupInvitationStatus {
    val primitive = this?.jsonPrimitive ?: return GroupInvitationStatus.Pending
    return when (primitive.intOrNull ?: primitive.contentOrNull?.lowercase()) {
        1, "1", "accepted" -> GroupInvitationStatus.Accepted
        2, "2", "declined" -> GroupInvitationStatus.Declined
        3, "3", "expired" -> GroupInvitationStatus.Expired
        else -> GroupInvitationStatus.Pending
    }
}
