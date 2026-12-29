package com.redcode.im.androidapp.data.rooms

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AddMembersResult
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.GroupAnnouncement
import com.redcode.im.androidapp.core.model.GroupInvitation
import com.redcode.im.androidapp.core.model.GroupInvitationStatus
import com.redcode.im.androidapp.core.model.GroupOperationLog
import com.redcode.im.androidapp.core.model.GroupRule
import com.redcode.im.androidapp.core.model.GroupSettingsInfo
import com.redcode.im.androidapp.core.model.GroupSettingsSnapshot
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import java.util.UUID
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.map

class InMemoryRoomRepository : RoomRepository {
    private val roomsState = MutableStateFlow<List<RoomInfo>>(emptyList())
    private val membersState = MutableStateFlow<Map<String, List<RoomMember>>>(emptyMap())
    private val settingsState = MutableStateFlow<Map<String, GroupSettingsSnapshot>>(emptyMap())
    private val rulesState = MutableStateFlow<Map<String, List<GroupRule>>>(emptyMap())
    private val logsState = MutableStateFlow<Map<String, List<GroupOperationLog>>>(emptyMap())
    private val announcementState = MutableStateFlow<Map<String, GroupAnnouncement>>(emptyMap())
    private val invitationsState = MutableStateFlow<List<GroupInvitation>>(emptyList())
    private val favoriteState = MutableStateFlow<Set<String>>(emptySet())

    override val rooms: Flow<List<RoomInfo>> = roomsState

    override fun members(roomId: String): Flow<List<RoomMember>> =
        membersState.map { it[roomId].orEmpty() }

    override fun settings(roomId: String): Flow<GroupSettingsSnapshot?> =
        settingsState.map { it[roomId] }

    override suspend fun createGroup(name: String, description: String?, memberIds: List<String>): RoomInfo {
        val normalized = name.trim()
        require(normalized.isNotBlank()) { AppText.string(R.string.g3_group_name_empty) }
        require(memberIds.isNotEmpty()) { AppText.string(R.string.g3_group_min_member) }
        val room =
            RoomInfo(
                id = "local-room-${UUID.randomUUID()}",
                name = normalized,
                description = description?.trim()?.takeIf { it.isNotBlank() },
                ownerId = "local-owner",
                createdAt = Instant.now(),
                updatedAt = Instant.now(),
            )
        roomsState.value = roomsState.value + room
        membersState.value =
            membersState.value +
            (
                room.id to
                    listOf(RoomMember(userId = "local-owner", username = "me", role = "owner")) +
                    memberIds.distinct().map { RoomMember(userId = it, username = it, role = "member") }
            )
        settingsState.value = settingsState.value + (room.id to GroupSettingsSnapshot(GroupSettingsInfo(roomId = room.id)))
        appendLog(room.id, "create_group")
        return room
    }

    override suspend fun getRoom(roomId: String): RoomInfo? =
        roomsState.value.firstOrNull { it.id == roomId }

    override suspend fun updateRoom(roomId: String, name: String?, description: String?): RoomInfo {
        val current = getRoom(roomId) ?: error(AppText.string(R.string.g3_group_not_found))
        val updated =
            current.copy(
                name = name?.trim()?.takeIf { it.isNotBlank() } ?: current.name,
                description = description?.trim(),
                updatedAt = Instant.now(),
            )
        roomsState.value = roomsState.value.map { if (it.id == roomId) updated else it }
        appendLog(roomId, "update_group")
        return updated
    }

    override suspend fun dissolveRoom(roomId: String) {
        removeRoom(roomId)
    }

    override suspend fun leaveRoom(roomId: String) {
        removeRoom(roomId)
    }

    override suspend fun refreshMembers(roomId: String): List<RoomMember> =
        membersState.value[roomId].orEmpty()

    override suspend fun addMembers(roomId: String, userIds: List<String>): AddMembersResult {
        val current = membersState.value[roomId].orEmpty()
        val existing = current.map { it.userId }.toSet()
        val added =
            userIds
                .distinct()
                .filterNot { it in existing }
        membersState.value =
            membersState.value + (roomId to current + added.map { RoomMember(userId = it, username = it) })
        appendLog(roomId, "add_members")
        return AddMembersResult(addedUserIds = added, skippedUserIds = userIds.distinct().filter { it in existing })
    }

    override suspend fun removeMember(roomId: String, userId: String) {
        membersState.value =
            membersState.value + (roomId to membersState.value[roomId].orEmpty().filterNot { it.userId == userId })
        appendLog(roomId, "remove_member")
    }

    override suspend fun banMember(roomId: String, userId: String, reason: String?, durationDays: Int?) {
        membersState.value =
            membersState.value + (roomId to membersState.value[roomId].orEmpty().filterNot { it.userId == userId })
        appendLog(roomId, "ban_user")
    }

    override suspend fun fetchGroupSettings(roomId: String): GroupSettingsSnapshot =
        settingsState.value[roomId] ?: GroupSettingsSnapshot(GroupSettingsInfo(roomId = roomId)).also {
            settingsState.value = settingsState.value + (roomId to it)
        }

    override suspend fun updateGroupSettings(
        roomId: String,
        joinApprovalRequired: Boolean?,
        memberCanInvite: Boolean?,
        memberCanAddFriends: Boolean?,
        memberCanPinMessages: Boolean?,
        inviteRequiresApproval: Boolean?,
        memberCanCreatePolls: Boolean?,
        requireAdminToAddFriends: Boolean?,
        maxMembers: Int?,
        memberCanContactAdmins: Boolean?,
    ): GroupSettingsSnapshot {
        val current = fetchGroupSettings(roomId).settings
        val next =
            GroupSettingsSnapshot(
                current.copy(
                    joinApprovalRequired = joinApprovalRequired ?: current.joinApprovalRequired,
                    memberCanInvite = memberCanInvite ?: current.memberCanInvite,
                    memberCanAddFriends = memberCanAddFriends ?: current.memberCanAddFriends,
                    memberCanPinMessages = memberCanPinMessages ?: current.memberCanPinMessages,
                    inviteRequiresApproval = inviteRequiresApproval ?: current.inviteRequiresApproval,
                    memberCanCreatePolls = memberCanCreatePolls ?: current.memberCanCreatePolls,
                    requireAdminToAddFriends = requireAdminToAddFriends ?: current.requireAdminToAddFriends,
                    memberCanContactAdmins = memberCanContactAdmins ?: current.memberCanContactAdmins,
                    maxMembers = maxMembers ?: current.maxMembers,
                ),
            )
        settingsState.value = settingsState.value + (roomId to next)
        appendLog(roomId, "update_group_settings")
        return next
    }

    override suspend fun updateGlobalMute(roomId: String, enabled: Boolean, reason: String?, durationMinutes: Int?): GroupSettingsSnapshot {
        val current = fetchGroupSettings(roomId).settings
        val next =
            GroupSettingsSnapshot(
                current.copy(
                    globalMuteEnabled = enabled,
                    globalMuteReason = if (enabled) reason else null,
                    globalMuteUntil = if (enabled && durationMinutes != null) Instant.now().plusSeconds(durationMinutes * 60L) else null,
                    globalMuteSetBy = if (enabled) "local-owner" else null,
                ),
            )
        settingsState.value = settingsState.value + (roomId to next)
        appendLog(roomId, if (enabled) "enable_global_mute" else "disable_global_mute")
        return next
    }

    override suspend fun listRules(roomId: String): List<GroupRule> =
        rulesState.value[roomId].orEmpty().sortedWith(compareBy<GroupRule> { it.orderIndex }.thenBy { it.createdAt })

    override suspend fun createRule(roomId: String, title: String, content: String): GroupRule {
        val rule =
            GroupRule(
                id = "local-rule-${UUID.randomUUID()}",
                roomId = roomId,
                title = title.trim(),
                content = content.trim(),
                creatorId = "local-owner",
                createdAt = Instant.now(),
                updatedAt = Instant.now(),
            )
        rulesState.value = rulesState.value + (roomId to (rulesState.value[roomId].orEmpty() + rule))
        appendLog(roomId, "create_rule")
        return rule
    }

    override suspend fun updateRule(roomId: String, ruleId: String, title: String?, content: String?, isActive: Boolean?, orderIndex: Int?): GroupRule? {
        var updated: GroupRule? = null
        rulesState.value =
            rulesState.value +
            (
                roomId to
                    rulesState.value[roomId].orEmpty().map { rule ->
                        if (rule.id == ruleId) {
                            rule.copy(
                                title = title?.trim()?.takeIf { it.isNotBlank() } ?: rule.title,
                                content = content?.trim()?.takeIf { it.isNotBlank() } ?: rule.content,
                                isActive = isActive ?: rule.isActive,
                                orderIndex = orderIndex ?: rule.orderIndex,
                                updatedAt = Instant.now(),
                            ).also { updated = it }
                        } else {
                            rule
                        }
                    }
            )
        appendLog(roomId, "update_rule")
        return updated
    }

    override suspend fun deleteRule(roomId: String, ruleId: String) {
        rulesState.value = rulesState.value + (roomId to rulesState.value[roomId].orEmpty().filterNot { it.id == ruleId })
        appendLog(roomId, "delete_rule")
    }

    override suspend fun listBans(roomId: String, limit: Int, cursor: String?): com.redcode.im.androidapp.core.model.GroupBanPage =
        com.redcode.im.androidapp.core.model.GroupBanPage(emptyList())

    override suspend fun listOperationLogs(roomId: String, limit: Int, offset: Int): List<GroupOperationLog> =
        logsState.value[roomId].orEmpty().drop(offset.coerceAtLeast(0)).take(limit.coerceIn(1, 100))

    override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?): com.redcode.im.androidapp.core.model.GroupOperationLogPage {
        val ordered = logsState.value[roomId].orEmpty().sortedWith(compareByDescending<GroupOperationLog> { it.createdAt }.thenByDescending { it.id })
        val boundary = cursor?.let {
            val parts = it.split('|', limit = 2)
            require(parts.size == 2) { "Invalid operation log cursor" }
            java.time.Instant.parse(parts[0]) to parts[1]
        }
        val eligible = if (boundary == null) ordered else ordered.filter {
            val time = it.createdAt ?: java.time.Instant.EPOCH
            time < boundary.first || (time == boundary.first && it.id < boundary.second)
        }
        val page = eligible.take(limit.coerceIn(1, 100))
        val hasMore = eligible.size > page.size
        val nextCursor = if (hasMore) page.last().let { "${it.createdAt ?: java.time.Instant.EPOCH}|${it.id}" } else null
        return com.redcode.im.androidapp.core.model.GroupOperationLogPage(page, nextCursor, hasMore)
    }

    override suspend fun refreshGroupDirectory(): List<RoomInfo> =
        roomsState.value.map { room ->
            room.copy(
                memberCount = membersState.value[room.id].orEmpty().size,
                isFavorited = room.id in favoriteState.value,
            )
        }

    override suspend fun listReceivedInvitations(status: String?): List<GroupInvitation> =
        invitationsState.value.filter {
            status.isNullOrBlank() || status == "all" || it.status.name.lowercase() == status.lowercase()
        }

    override suspend fun createInvitations(roomId: String, userIds: List<String>, message: String?): List<GroupInvitation> {
        require(userIds.isNotEmpty()) { AppText.string(R.string.g3_invite_min_one) }
        val now = Instant.now()
        val created =
            userIds.distinct().map { userId ->
                GroupInvitation(
                    id = "local-invitation-${UUID.randomUUID()}",
                    roomId = roomId,
                    roomName = getRoom(roomId)?.name,
                    inviterId = "local-owner",
                    inviterName = "我",
                    inviteeId = userId,
                    message = message,
                    status = GroupInvitationStatus.Pending,
                    invitedAt = now,
                    expiresAt = now.plusSeconds(7 * 24 * 60 * 60),
                )
            }
        invitationsState.value = invitationsState.value + created
        appendLog(roomId, "create_invitations")
        return created
    }

    override suspend fun respondToInvitation(roomId: String, invitationId: String, accepted: Boolean) {
        invitationsState.value =
            invitationsState.value.map { invitation ->
                if (invitation.id == invitationId) {
                    invitation.copy(
                        status = if (accepted) GroupInvitationStatus.Accepted else GroupInvitationStatus.Declined,
                        respondedAt = Instant.now(),
                    ).also {
                        if (accepted) {
                            val members = membersState.value[roomId].orEmpty()
                            if (members.none { member -> member.userId == invitation.inviteeId }) {
                                membersState.value =
                                    membersState.value + (roomId to members + RoomMember(userId = invitation.inviteeId, username = invitation.inviteeId))
                            }
                        }
                    }
                } else {
                    invitation
                }
            }
        appendLog(roomId, "respond_to_invitation")
    }

    override suspend fun fetchAnnouncement(roomId: String): GroupAnnouncement? =
        announcementState.value[roomId]

    override suspend fun updateAnnouncement(roomId: String, content: String): GroupAnnouncement {
        require(content.trim().isNotBlank()) { AppText.string(R.string.g3_announcement_empty) }
        val announcement =
            GroupAnnouncement(
                roomId = roomId,
                content = content.trim(),
                createdBy = "local-owner",
                updatedBy = "local-owner",
                createdAt = announcementState.value[roomId]?.createdAt ?: Instant.now(),
                updatedAt = Instant.now(),
            )
        announcementState.value = announcementState.value + (roomId to announcement)
        appendLog(roomId, "update_announcement")
        return announcement
    }

    override suspend fun deleteAnnouncement(roomId: String) {
        announcementState.value = announcementState.value - roomId
        appendLog(roomId, "delete_announcement")
    }

    override suspend fun uploadRoomAvatar(roomId: String, file: AttachmentUploadPayload): RoomInfo {
        require(file.bytes.isNotEmpty()) { AppText.string(R.string.g3_group_avatar_empty) }
        val current = getRoom(roomId) ?: error(AppText.string(R.string.g3_group_not_found))
        val updated =
            current.copy(
                avatarUrl = "mock://room-avatar/$roomId",
                avatarObjectKey = "room_avatars/$roomId/${file.fileName}",
                updatedAt = Instant.now(),
            )
        roomsState.value = roomsState.value.map { if (it.id == roomId) updated else it }
        appendLog(roomId, "update_room_avatar")
        return updated
    }

    override suspend fun setDirectoryFavorite(roomId: String, favorited: Boolean): Boolean {
        favoriteState.value =
            if (favorited) favoriteState.value + roomId else favoriteState.value - roomId
        return favorited
    }

    override suspend fun transferOwner(roomId: String, newOwnerId: String): RoomInfo {
        val current = getRoom(roomId) ?: error(AppText.string(R.string.g3_group_not_found))
        val updated = current.copy(ownerId = newOwnerId, updatedAt = Instant.now())
        roomsState.value = roomsState.value.map { if (it.id == roomId) updated else it }
        appendLog(roomId, "transfer_group_owner")
        return updated
    }

    override suspend fun clearLocalState() {
        roomsState.value = emptyList()
        membersState.value = emptyMap()
        settingsState.value = emptyMap()
        rulesState.value = emptyMap()
        logsState.value = emptyMap()
        announcementState.value = emptyMap()
        invitationsState.value = emptyList()
        favoriteState.value = emptySet()
    }

    private fun removeRoom(roomId: String) {
        roomsState.value = roomsState.value.filterNot { it.id == roomId }
        membersState.value = membersState.value - roomId
        settingsState.value = settingsState.value - roomId
        rulesState.value = rulesState.value - roomId
        logsState.value = logsState.value - roomId
        announcementState.value = announcementState.value - roomId
        favoriteState.value = favoriteState.value - roomId
    }

    private fun appendLog(roomId: String, operationType: String) {
        val log =
            GroupOperationLog(
                id = "local-log-${UUID.randomUUID()}",
                roomId = roomId,
                operatorId = "local-owner",
                operationType = operationType,
                createdAt = Instant.now(),
            )
        logsState.value = logsState.value + (roomId to (listOf(log) + logsState.value[roomId].orEmpty()))
    }
}
