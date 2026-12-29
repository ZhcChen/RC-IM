package com.redcode.im.androidapp.data.rooms

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AddMembersResult
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.GroupAdmin
import com.redcode.im.androidapp.core.model.GroupAnnouncement
import com.redcode.im.androidapp.core.model.GroupInvitation
import com.redcode.im.androidapp.core.model.GroupInvitationSubmitResult
import com.redcode.im.androidapp.core.model.GroupInviteApproval
import com.redcode.im.androidapp.core.model.GroupJoinRequest
import com.redcode.im.androidapp.core.model.GroupMute
import com.redcode.im.androidapp.core.model.GroupBanPage
import com.redcode.im.androidapp.core.model.GroupOperationLog
import com.redcode.im.androidapp.core.model.GroupRule
import com.redcode.im.androidapp.core.model.GroupSettingsSnapshot
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.map

class RemoteRoomRepository(
    private val remoteDataSource: RoomRemoteDataSource,
    private val session: StateFlow<AuthSession?>,
) : RoomRepository {
    private val roomState = MutableStateFlow<List<RoomInfo>>(emptyList())
    private val memberState = MutableStateFlow<Map<String, List<RoomMember>>>(emptyMap())
    private val settingsState = MutableStateFlow<Map<String, GroupSettingsSnapshot>>(emptyMap())

    override val rooms: Flow<List<RoomInfo>> = roomState.asStateFlow()

    override fun members(roomId: String): Flow<List<RoomMember>> =
        memberState.map { it[roomId].orEmpty() }

    override fun settings(roomId: String): Flow<GroupSettingsSnapshot?> =
        settingsState.map { it[roomId] }

    override suspend fun refreshRooms() {
        roomState.value =
            remoteDataSource
                .listRooms(requireToken())
                .map { it.toDomain() }
                .sortedBy { it.name.lowercase() }
    }

    override suspend fun createGroup(name: String, description: String?, memberIds: List<String>): RoomInfo {
        val normalizedName = name.trim()
        require(normalizedName.isNotBlank()) { AppText.string(R.string.g3_group_name_empty) }
        require(memberIds.isNotEmpty()) { AppText.string(R.string.g3_group_min_member) }
        val room =
            remoteDataSource
                .createGroup(
                    name = normalizedName,
                    description = description?.trim()?.takeIf { it.isNotBlank() },
                    memberIds = memberIds.distinct(),
                    token = requireToken(),
                )
                .toDomain()
        upsertRoom(room)
        return room
    }

    override suspend fun getRoom(roomId: String): RoomInfo {
        val room = remoteDataSource.getRoom(roomId = roomId, token = requireToken()).toDomain()
        upsertRoom(room)
        return room
    }

    override suspend fun updateRoom(roomId: String, name: String?, description: String?): RoomInfo {
        val room =
            remoteDataSource
                .updateRoom(
                    roomId = roomId,
                    name = name,
                    description = description,
                    token = requireToken(),
                )
                .toDomain()
        upsertRoom(room)
        return room
    }

    override suspend fun dissolveRoom(roomId: String) {
        remoteDataSource.dissolveRoom(roomId = roomId, token = requireToken())
        removeRoom(roomId)
    }

    override suspend fun leaveRoom(roomId: String) {
        remoteDataSource.leaveRoom(roomId = roomId, token = requireToken())
        removeRoom(roomId)
    }

    override suspend fun refreshMembers(roomId: String): List<RoomMember> {
        val members =
            remoteDataSource
                .listMembers(roomId = roomId, token = requireToken())
                .map { it.toDomain() }
                .sortedWith(compareBy<RoomMember> { it.role.rank() }.thenBy { it.displayName.lowercase() })
        memberState.value = memberState.value + (roomId to members)
        return members
    }

    override suspend fun addMembers(roomId: String, userIds: List<String>): AddMembersResult {
        val result =
            remoteDataSource
                .addMembers(roomId = roomId, userIds = userIds.distinct(), token = requireToken())
                .toDomain()
        refreshMembers(roomId)
        return result
    }

    override suspend fun removeMember(roomId: String, userId: String) {
        remoteDataSource.removeMember(roomId = roomId, userId = userId, token = requireToken())
        memberState.value =
            memberState.value + (roomId to memberState.value[roomId].orEmpty().filterNot { it.userId == userId })
    }

    override suspend fun banMember(roomId: String, userId: String, reason: String?, durationDays: Int?) {
        remoteDataSource.banUser(roomId = roomId, userId = userId, reason = reason, durationDays = durationDays, token = requireToken())
        memberState.value =
            memberState.value + (roomId to memberState.value[roomId].orEmpty().filterNot { it.userId == userId })
    }

    override suspend fun unbanMember(roomId: String, userId: String) {
        remoteDataSource.unbanUser(roomId = roomId, userId = userId, token = requireToken())
    }

    override suspend fun listBans(roomId: String, limit: Int, cursor: String?): GroupBanPage =
        remoteDataSource.listBans(roomId, limit, cursor, requireToken()).toDomainPage()

    override suspend fun fetchGroupSettings(roomId: String): GroupSettingsSnapshot {
        val snapshot =
            remoteDataSource
                .fetchGroupSettings(roomId = roomId, token = requireToken())
                .toDomain()
        settingsState.value = settingsState.value + (roomId to snapshot)
        return snapshot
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
        val snapshot =
            remoteDataSource
                .updateGroupSettings(
                    roomId = roomId,
                    request =
                        UpdateGroupSettingsRequest(
                            joinApprovalRequired = joinApprovalRequired,
                            memberCanInvite = memberCanInvite,
                            memberCanAddFriends = memberCanAddFriends,
                            memberCanPinMessages = memberCanPinMessages,
                            inviteRequiresApproval = inviteRequiresApproval,
                            memberCanCreatePolls = memberCanCreatePolls,
                            requireAdminToAddFriends = requireAdminToAddFriends,
                            memberCanContactAdmins = memberCanContactAdmins,
                            maxMembers = maxMembers,
                        ),
                    token = requireToken(),
                )
                .toDomain()
        settingsState.value = settingsState.value + (roomId to snapshot)
        return snapshot
    }

    override suspend fun updateGlobalMute(roomId: String, enabled: Boolean, reason: String?, durationMinutes: Int?): GroupSettingsSnapshot {
        val snapshot =
            remoteDataSource
                .updateGlobalMute(roomId = roomId, enabled = enabled, reason = reason, durationMinutes = durationMinutes, token = requireToken())
                .toDomain()
        settingsState.value = settingsState.value + (roomId to snapshot)
        return snapshot
    }

    override suspend fun updateNotificationSettings(roomId: String, notificationSettings: Int) {
        remoteDataSource.updateNotificationSettings(roomId = roomId, notificationSettings = notificationSettings, token = requireToken())
    }

    override suspend fun setRoomPinned(roomId: String, pinned: Boolean) {
        remoteDataSource.setRoomPinned(roomId = roomId, pinned = pinned, token = requireToken())
    }

    override suspend fun listAdmins(roomId: String): List<GroupAdmin> =
        remoteDataSource.listAdmins(roomId = roomId, token = requireToken()).map { it.toDomain() }

    override suspend fun appointAdmin(roomId: String, userId: String): GroupAdmin =
        remoteDataSource.appointAdmin(roomId = roomId, userId = userId, token = requireToken()).toDomain()

    override suspend fun removeAdmin(roomId: String, adminId: String) {
        remoteDataSource.removeAdmin(roomId = roomId, adminId = adminId, token = requireToken())
    }

    override suspend fun listMutes(roomId: String): List<GroupMute> =
        remoteDataSource.listMutes(roomId = roomId, token = requireToken()).map { it.toDomain() }

    override suspend fun muteUser(roomId: String, userId: String, reason: String?, muteDurationHours: Int?): GroupMute =
        remoteDataSource.muteUser(
            roomId = roomId,
            userId = userId,
            reason = reason,
            muteDurationHours = muteDurationHours,
            token = requireToken(),
        ).toDomain()

    override suspend fun unmuteUser(roomId: String, userId: String) {
        remoteDataSource.unmuteUser(roomId = roomId, userId = userId, token = requireToken())
    }

    override suspend fun listRules(roomId: String): List<GroupRule> =
        remoteDataSource.listRules(roomId = roomId, token = requireToken()).map { it.toDomain() }

    override suspend fun createRule(roomId: String, title: String, content: String): GroupRule {
        require(title.trim().isNotBlank()) { AppText.string(R.string.g3_group_rule_title_empty) }
        require(content.trim().isNotBlank()) { AppText.string(R.string.g3_group_rule_content_empty) }
        return remoteDataSource.createRule(roomId = roomId, title = title, content = content, token = requireToken()).toDomain()
    }

    override suspend fun updateRule(roomId: String, ruleId: String, title: String?, content: String?, isActive: Boolean?, orderIndex: Int?): GroupRule =
        remoteDataSource
            .updateRule(roomId = roomId, ruleId = ruleId, title = title, content = content, isActive = isActive, token = requireToken(), orderIndex = orderIndex)
            .toDomain()

    override suspend fun deleteRule(roomId: String, ruleId: String) {
        remoteDataSource.deleteRule(roomId = roomId, ruleId = ruleId, token = requireToken())
    }

    override suspend fun listJoinRequests(roomId: String): List<GroupJoinRequest> =
        remoteDataSource.listJoinRequests(roomId = roomId, token = requireToken()).map { it.toDomain() }

    override suspend fun fetchJoinStatus(roomId: String) = remoteDataSource.fetchJoinStatus(roomId, requireToken()).toDomain()

    override suspend fun joinGroup(roomId: String) = remoteDataSource.joinGroup(roomId, requireToken())

    override suspend fun createJoinRequest(roomId: String, message: String?): GroupJoinRequest =
        remoteDataSource.createJoinRequest(roomId = roomId, message = message, token = requireToken()).toDomain()

    override suspend fun reviewJoinRequest(roomId: String, requestId: String, status: String, reviewMessage: String?): GroupJoinRequest =
        remoteDataSource
            .reviewJoinRequest(roomId = roomId, requestId = requestId, status = status, reviewMessage = reviewMessage, token = requireToken())
            .toDomain()

    override suspend fun listOperationLogs(roomId: String, limit: Int, offset: Int): List<GroupOperationLog> =
        remoteDataSource.listOperationLogs(roomId = roomId, limit = limit, offset = offset, token = requireToken()).map { it.toDomain() }

    override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?): com.redcode.im.androidapp.core.model.GroupOperationLogPage =
        remoteDataSource.listOperationLogsPage(roomId, limit, cursor, requireToken()).toDomainPage()

    override suspend fun refreshGroupDirectory(): List<RoomInfo> {
        val entries = remoteDataSource.listGroupDirectory(requireToken()).map { it.toDomain() }
        roomState.value = mergeDirectoryEntries(roomState.value, entries)
        return entries
    }

    override suspend fun listReceivedInvitations(status: String?): List<GroupInvitation> =
        remoteDataSource.listReceivedInvitations(status = status, token = requireToken()).map { it.toDomain() }

    override suspend fun createInvitations(roomId: String, userIds: List<String>, message: String?): List<GroupInvitation> {
        require(userIds.isNotEmpty()) { AppText.string(R.string.g3_invite_min_one) }
        return remoteDataSource.createInvitations(
            roomId = roomId,
            userIds = userIds.distinct(),
            message = message,
            token = requireToken(),
        ).map { it.toDomain() }
    }

    override suspend fun submitInvitations(roomId: String, userIds: List<String>, message: String?): GroupInvitationSubmitResult {
        require(userIds.isNotEmpty()) { AppText.string(R.string.g3_invite_min_one) }
        return remoteDataSource.createInvitationsDetailed(
            roomId = roomId,
            userIds = userIds.distinct(),
            message = message,
            token = requireToken(),
        ).toDomain()
    }

    override suspend fun listInviteApprovals(roomId: String, status: String): List<GroupInviteApproval> =
        remoteDataSource.listInviteApprovals(roomId = roomId, status = status, token = requireToken()).map { it.toDomain() }

    override suspend fun approveInviteApproval(roomId: String, approvalId: String) {
        remoteDataSource.approveInviteApproval(roomId = roomId, approvalId = approvalId, token = requireToken())
    }

    override suspend fun rejectInviteApproval(roomId: String, approvalId: String, reason: String?) {
        remoteDataSource.rejectInviteApproval(roomId = roomId, approvalId = approvalId, reason = reason, token = requireToken())
    }

    override suspend fun respondToInvitation(roomId: String, invitationId: String, accepted: Boolean) {
        remoteDataSource.respondToInvitation(
            roomId = roomId,
            invitationId = invitationId,
            accepted = accepted,
            token = requireToken(),
        )
        refreshRooms()
    }

    override suspend fun fetchAnnouncement(roomId: String): GroupAnnouncement? =
        remoteDataSource.getAnnouncement(roomId = roomId, token = requireToken())?.toDomain()

    override suspend fun updateAnnouncement(roomId: String, content: String): GroupAnnouncement {
        require(content.trim().isNotBlank()) { AppText.string(R.string.g3_announcement_empty) }
        return remoteDataSource.updateAnnouncement(roomId = roomId, content = content, token = requireToken()).toDomain()
    }

    override suspend fun deleteAnnouncement(roomId: String) {
        remoteDataSource.deleteAnnouncement(roomId = roomId, token = requireToken())
    }

    override suspend fun uploadRoomAvatar(roomId: String, file: AttachmentUploadPayload): RoomInfo {
        require(file.bytes.isNotEmpty()) { AppText.string(R.string.g3_group_avatar_empty) }
        val token = requireToken()
        val signature = remoteDataSource.requestRoomAvatarSignature(roomId = roomId, file = file, token = token)
        require(signature.success) { signature.message.ifBlank { AppText.string(R.string.g3_group_avatar_sign_failed) } }
        val key =
            signature.key
                ?.takeIf { it.isNotBlank() }
                ?: signature.signature?.key?.takeIf { it.isNotBlank() }
                ?: error("群头像上传签名响应缺少 key")
        val descriptor = signature.signature ?: error("群头像上传签名响应缺少上传地址")
        remoteDataSource.uploadRoomAvatar(
            signature = descriptor,
            bytes = file.bytes,
            contentType = file.mime,
        )
        val commit = remoteDataSource.commitRoomAvatar(roomId = roomId, key = key, token = token)
        require(commit.success) { commit.message.ifBlank { AppText.string(R.string.g3_group_avatar_commit_failed) } }
        val room = getRoom(roomId)
        val updated =
            room.copy(
                avatarUrl = commit.avatarUrl ?: room.avatarUrl,
                avatarObjectKey = key,
            )
        upsertRoom(updated)
        return updated
    }

    override suspend fun setDirectoryFavorite(roomId: String, favorited: Boolean): Boolean {
        val response = remoteDataSource.setDirectoryFavorite(roomId = roomId, favorited = favorited, token = requireToken())
        roomState.value =
            roomState.value.map {
                if (it.id == roomId) it.copy(isFavorited = response.isFavorited) else it
            }
        return response.isFavorited
    }

    override suspend fun transferOwner(roomId: String, newOwnerId: String): RoomInfo {
        val token = requireToken()
        val room = roomState.value.firstOrNull { it.id == roomId }
            ?: remoteDataSource.getRoom(roomId = roomId, token = token).toDomain()
        val response = remoteDataSource.transferOwner(roomId = roomId, newOwnerId = newOwnerId, token = token)
        val updated = room.copy(ownerId = response.ownerId)
        upsertRoom(updated)
        return updated
    }

    override suspend fun clearLocalState() {
        roomState.value = emptyList()
        memberState.value = emptyMap()
        settingsState.value = emptyMap()
    }

    private fun upsertRoom(room: RoomInfo) {
        roomState.value = (roomState.value.filterNot { it.id == room.id } + room).sortedBy { it.name.lowercase() }
    }

    private fun removeRoom(roomId: String) {
        roomState.value = roomState.value.filterNot { it.id == roomId }
        memberState.value = memberState.value - roomId
        settingsState.value = settingsState.value - roomId
    }

    private fun mergeDirectoryEntries(current: List<RoomInfo>, entries: List<RoomInfo>): List<RoomInfo> {
        val merged = current.toMutableList()
        entries.forEach { entry ->
            val index = merged.indexOfFirst { it.id == entry.id }
            if (index >= 0) {
                val existing = merged[index]
                merged[index] =
                    existing.copy(
                        name = entry.name,
                        description = entry.description ?: existing.description,
                        avatarUrl = entry.avatarUrl ?: existing.avatarUrl,
                        avatarObjectKey = entry.avatarObjectKey ?: existing.avatarObjectKey,
                        memberCount = entry.memberCount,
                        isFavorited = entry.isFavorited,
                    )
            } else {
                merged += entry
            }
        }
        return merged.sortedBy { it.name.lowercase() }
    }

    private fun requireToken(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw IllegalStateException(AppText.string(R.string.g3_login_first))

    private fun String.rank(): Int =
        when (lowercase()) {
            "owner" -> 0
            "admin" -> 1
            else -> 2
        }
}
