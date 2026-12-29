package com.redcode.im.androidapp.persistence

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AddMembersResult
import com.redcode.im.androidapp.core.model.GroupSettingsInfo
import com.redcode.im.androidapp.core.model.GroupSettingsSnapshot
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import java.util.UUID
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map

class RoomGroupRepository(
    private val roomDao: RoomDao,
) : RoomRepository {
    override val rooms: Flow<List<RoomInfo>> =
        roomDao.observeRooms().map { rooms -> rooms.map { it.toDomain() } }

    override fun members(roomId: String): Flow<List<RoomMember>> =
        roomDao.observeMembers(roomId).map { members -> members.map { it.toDomain() } }

    override fun settings(roomId: String): Flow<GroupSettingsSnapshot?> =
        roomDao.observeSettings(roomId).map { it?.toDomain() }

    override suspend fun createGroup(name: String, description: String?, memberIds: List<String>): RoomInfo {
        val normalized = name.trim()
        require(normalized.isNotBlank()) { AppText.string(R.string.g3_group_name_empty) }
        require(memberIds.isNotEmpty()) { AppText.string(R.string.g3_group_min_member) }
        val now = Instant.now()
        val room =
            RoomInfo(
                id = "local-room-${UUID.randomUUID()}",
                name = normalized,
                description = description?.trim()?.takeIf { it.isNotBlank() },
                ownerId = "local-owner",
                createdAt = now,
                updatedAt = now,
            )
        upsertRoom(room)
        syncMembers(
            room.id,
            listOf(RoomMember(userId = "local-owner", username = "me", role = "owner")) +
                memberIds.distinct().map { RoomMember(userId = it, username = it) },
        )
        upsertSettings(GroupSettingsSnapshot(GroupSettingsInfo(roomId = room.id)))
        return room
    }

    override suspend fun getRoom(roomId: String): RoomInfo? =
        roomDao.findRoom(roomId)?.toDomain()

    override suspend fun updateRoom(roomId: String, name: String?, description: String?): RoomInfo {
        val current = getRoom(roomId) ?: error(AppText.string(R.string.g3_group_not_found))
        val updated =
            current.copy(
                name = name?.trim()?.takeIf { it.isNotBlank() } ?: current.name,
                description = description?.trim(),
                updatedAt = Instant.now(),
            )
        upsertRoom(updated)
        return updated
    }

    override suspend fun dissolveRoom(roomId: String) {
        roomDao.removeRoom(roomId)
    }

    override suspend fun leaveRoom(roomId: String) {
        roomDao.removeRoom(roomId)
    }

    override suspend fun refreshMembers(roomId: String): List<RoomMember> =
        emptyList()

    override suspend fun addMembers(roomId: String, userIds: List<String>): AddMembersResult {
        val members = userIds.distinct().map { RoomMember(userId = it, username = it) }
        roomDao.upsertMembers(members.map { RoomMemberEntity.fromDomain(roomId, it) })
        return AddMembersResult(addedUserIds = userIds.distinct())
    }

    override suspend fun removeMember(roomId: String, userId: String) {
        roomDao.removeMember(roomId, userId)
    }

    override suspend fun fetchGroupSettings(roomId: String): GroupSettingsSnapshot =
        GroupSettingsSnapshot(GroupSettingsInfo(roomId = roomId)).also { upsertSettings(it) }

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
        upsertSettings(next)
        return next
    }

    suspend fun upsertRoom(room: RoomInfo) {
        roomDao.upsertRoom(RoomInfoEntity.fromDomain(room))
    }

    suspend fun syncRooms(rooms: List<RoomInfo>) {
        roomDao.syncRooms(rooms.map(RoomInfoEntity::fromDomain))
    }

    suspend fun syncMembers(roomId: String, members: List<RoomMember>) {
        roomDao.syncMembers(roomId, members.map { RoomMemberEntity.fromDomain(roomId, it) })
    }

    suspend fun upsertSettings(snapshot: GroupSettingsSnapshot) {
        roomDao.upsertSettings(GroupSettingsEntity.fromDomain(snapshot))
    }

    suspend fun removeRoom(roomId: String) {
        roomDao.removeRoom(roomId)
    }

    suspend fun clear() {
        roomDao.clearAll()
    }

    override suspend fun clearLocalState() {
        clear()
    }
}
