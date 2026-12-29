package com.redcode.im.androidapp.data.rooms

import com.redcode.im.androidapp.core.model.AttachmentUploadPayload

interface RoomRemoteDataSource {
    suspend fun createGroup(name: String, description: String?, memberIds: List<String>, token: String): BackendRoomInfo

    suspend fun listRooms(token: String): List<BackendRoomInfo>

    suspend fun getRoom(roomId: String, token: String): BackendRoomInfo

    suspend fun updateRoom(roomId: String, name: String?, description: String?, token: String): BackendRoomInfo

    suspend fun dissolveRoom(roomId: String, token: String)

    suspend fun leaveRoom(roomId: String, token: String)

    suspend fun listMembers(roomId: String, token: String): List<BackendRoomMember>

    suspend fun addMembers(roomId: String, userIds: List<String>, token: String): AddGroupMembersResponse

    suspend fun removeMember(roomId: String, userId: String, token: String)

    suspend fun fetchGroupSettings(roomId: String, token: String): GroupSettingsResponse

    suspend fun updateGroupSettings(roomId: String, request: UpdateGroupSettingsRequest, token: String): GroupSettingsResponse

    suspend fun updateGlobalMute(roomId: String, enabled: Boolean, reason: String?, durationMinutes: Int?, token: String): GroupSettingsResponse

    suspend fun updateNotificationSettings(roomId: String, notificationSettings: Int, token: String)

    suspend fun setRoomPinned(roomId: String, pinned: Boolean, token: String)

    suspend fun listAdmins(roomId: String, token: String): List<BackendGroupAdmin>

    suspend fun appointAdmin(roomId: String, userId: String, token: String): BackendGroupAdmin

    suspend fun removeAdmin(roomId: String, adminId: String, token: String)

    suspend fun listMutes(roomId: String, token: String): List<BackendGroupMute>

    suspend fun muteUser(roomId: String, userId: String, reason: String?, muteDurationHours: Int?, token: String): BackendGroupMute

    suspend fun unmuteUser(roomId: String, userId: String, token: String)

    suspend fun banUser(roomId: String, userId: String, reason: String?, durationDays: Int?, token: String)

    suspend fun unbanUser(roomId: String, userId: String, token: String)

    suspend fun listBans(roomId: String, limit: Int, cursor: String?, token: String): ListBansResponse =
        error("Ban list is not supported by this data source")

    suspend fun listRules(roomId: String, token: String): List<BackendGroupRule>

    suspend fun createRule(roomId: String, title: String, content: String, token: String): BackendGroupRule

    suspend fun updateRule(roomId: String, ruleId: String, title: String?, content: String?, isActive: Boolean?, token: String, orderIndex: Int? = null): BackendGroupRule

    suspend fun deleteRule(roomId: String, ruleId: String, token: String)

    suspend fun listJoinRequests(roomId: String, token: String): List<BackendGroupJoinRequest>

    suspend fun createJoinRequest(roomId: String, message: String?, token: String): BackendGroupJoinRequest

    suspend fun fetchJoinStatus(roomId: String, token: String): GroupJoinStatusResponse = error("Join status is unavailable")

    suspend fun joinGroup(roomId: String, token: String): Unit = error("Joining groups is unavailable")

    suspend fun reviewJoinRequest(roomId: String, requestId: String, status: String, reviewMessage: String?, token: String): BackendGroupJoinRequest

    suspend fun listOperationLogs(roomId: String, limit: Int, offset: Int, token: String): List<BackendGroupOperationLog>
    suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?, token: String): ListOperationLogsResponse =
        error("Cursor pagination is not supported by this data source")

    suspend fun listGroupDirectory(token: String): List<BackendGroupDirectoryEntry>

    suspend fun setDirectoryFavorite(roomId: String, favorited: Boolean, token: String): GroupDirectoryFavoriteResponse

    suspend fun listReceivedInvitations(status: String?, token: String): List<BackendReceivedGroupInvitation>

    suspend fun createInvitations(roomId: String, userIds: List<String>, message: String?, token: String): List<BackendGroupInvitation>

    suspend fun createInvitationsDetailed(roomId: String, userIds: List<String>, message: String?, token: String): CreateGroupInvitationsResponse =
        CreateGroupInvitationsResponse(invitations = createInvitations(roomId, userIds, message, token))

    suspend fun listInviteApprovals(roomId: String, status: String, token: String): List<BackendGroupInviteApproval> = emptyList()

    suspend fun approveInviteApproval(roomId: String, approvalId: String, token: String): Unit = error("Invite approvals are unavailable")

    suspend fun rejectInviteApproval(roomId: String, approvalId: String, reason: String?, token: String): Unit = error("Invite approvals are unavailable")

    suspend fun respondToInvitation(roomId: String, invitationId: String, accepted: Boolean, token: String)

    suspend fun getAnnouncement(roomId: String, token: String): BackendGroupAnnouncement?

    suspend fun updateAnnouncement(roomId: String, content: String, token: String): BackendGroupAnnouncement

    suspend fun deleteAnnouncement(roomId: String, token: String)

    suspend fun requestRoomAvatarSignature(roomId: String, file: AttachmentUploadPayload, token: String): RoomAvatarDirectUploadResponse

    suspend fun uploadRoomAvatar(signature: RoomAvatarDirectUploadSignature, bytes: ByteArray, contentType: String?)

    suspend fun commitRoomAvatar(roomId: String, key: String, token: String): CommitRoomAvatarUploadResponse

    suspend fun transferOwner(roomId: String, newOwnerId: String, token: String): TransferRoomOwnerResponse
}
