package com.redcode.im.androidapp.data.rooms

import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.Json

class HttpRoomRemoteDataSource(
    private val apiClient: APIClient,
) : RoomRemoteDataSource {
    override suspend fun createGroup(name: String, description: String?, memberIds: List<String>, token: String): BackendRoomInfo {
        val response =
            apiClient.post<CreateGroupRoomRequest, CreateRoomResponse>(
                RoomAPIEndpoint.createRoom,
                CreateGroupRoomRequest(
                    name = name.trim(),
                    description = description?.trim()?.takeIf { it.isNotBlank() },
                    memberIds = memberIds,
                ),
                bearerToken = token,
            )
        // 019 FR-034：仓库接口只返回 RoomInfo（含本地缓存实现），处理结果按 room_id 暂存，由建群界面取走后提示。
        GroupCreateOutcomes.record(response.room.id, response.outcome())
        return response.room
    }

    override suspend fun listRooms(token: String): List<BackendRoomInfo> =
        apiClient.get(RoomAPIEndpoint.listRooms, bearerToken = token)

    override suspend fun getRoom(roomId: String, token: String): BackendRoomInfo =
        apiClient.get<RoomDetailResponse>(RoomAPIEndpoint.room(roomId), bearerToken = token).room

    override suspend fun updateRoom(roomId: String, name: String?, description: String?, token: String): BackendRoomInfo =
        apiClient
            .patch<UpdateRoomRequest, UpdateRoomResponse>(
                RoomAPIEndpoint.room(roomId, HTTPMethod.PATCH),
                UpdateRoomRequest(
                    name = name?.trim()?.takeIf { it.isNotBlank() },
                    description = description?.trim(),
                ),
                bearerToken = token,
            )
            .room
            ?: getRoom(roomId, token)

    override suspend fun dissolveRoom(roomId: String, token: String) {
        apiClient.send<JsonObject>(RoomAPIEndpoint.room(roomId, HTTPMethod.DELETE), bearerToken = token)
    }

    override suspend fun leaveRoom(roomId: String, token: String) {
        apiClient.send<JsonObject>(RoomAPIEndpoint.leave(roomId), bearerToken = token)
    }

    override suspend fun listMembers(roomId: String, token: String): List<BackendRoomMember> =
        apiClient.get(RoomAPIEndpoint.members(roomId), bearerToken = token)

    override suspend fun addMembers(roomId: String, userIds: List<String>, token: String): AddGroupMembersResponse =
        apiClient.post(
            RoomAPIEndpoint.addMembers(roomId),
            AddGroupMembersRequest(userIds = userIds),
            bearerToken = token,
        )

    override suspend fun removeMember(roomId: String, userId: String, token: String) {
        apiClient.send<JsonObject>(RoomAPIEndpoint.member(roomId, userId), bearerToken = token)
    }

    override suspend fun fetchGroupSettings(roomId: String, token: String): GroupSettingsResponse =
        apiClient.get(RoomAPIEndpoint.settings(roomId), bearerToken = token)

    override suspend fun updateGroupSettings(roomId: String, request: UpdateGroupSettingsRequest, token: String): GroupSettingsResponse =
        apiClient.patch(RoomAPIEndpoint.settings(roomId, HTTPMethod.PATCH), request, bearerToken = token)

    override suspend fun updateGlobalMute(roomId: String, enabled: Boolean, reason: String?, durationMinutes: Int?, token: String): GroupSettingsResponse =
        apiClient.post(
            RoomAPIEndpoint.globalMute(roomId),
            UpdateGlobalMuteRequest(enabled = enabled, reason = reason, durationMinutes = durationMinutes),
            bearerToken = token,
        )

    override suspend fun updateNotificationSettings(roomId: String, notificationSettings: Int, token: String) {
        apiClient.post<UpdateNotificationSettingsRequest, JsonObject>(
            RoomAPIEndpoint.notificationSettings(roomId),
            UpdateNotificationSettingsRequest(notificationSettings),
            bearerToken = token,
        )
    }

    override suspend fun setRoomPinned(roomId: String, pinned: Boolean, token: String) {
        apiClient.send<JsonObject>(RoomAPIEndpoint.pin(roomId, pinned), bearerToken = token)
    }

    override suspend fun listAdmins(roomId: String, token: String): List<BackendGroupAdmin> =
        apiClient.get<ListAdminsResponse>(RoomAPIEndpoint.admins(roomId), bearerToken = token).admins

    override suspend fun appointAdmin(roomId: String, userId: String, token: String): BackendGroupAdmin =
        apiClient
            .post<AppointAdminRequest, AppointAdminResponse>(
                RoomAPIEndpoint.admins(roomId, HTTPMethod.POST),
                AppointAdminRequest(userId = userId),
                bearerToken = token,
            )
            .admin

    override suspend fun removeAdmin(roomId: String, adminId: String, token: String) {
        apiClient.sendNoResponse(RoomAPIEndpoint.admin(roomId, adminId), bearerToken = token)
    }

    override suspend fun listMutes(roomId: String, token: String): List<BackendGroupMute> =
        apiClient.get<ListMutedUsersResponse>(RoomAPIEndpoint.mutes(roomId), bearerToken = token).mutes

    override suspend fun muteUser(roomId: String, userId: String, reason: String?, muteDurationHours: Int?, token: String): BackendGroupMute =
        apiClient
            .post<MuteUserRequest, MuteUserResponse>(
                RoomAPIEndpoint.mutes(roomId, HTTPMethod.POST),
                MuteUserRequest(userId = userId, reason = reason, muteDurationHours = muteDurationHours),
                bearerToken = token,
            )
            .mute

    override suspend fun unmuteUser(roomId: String, userId: String, token: String) {
        apiClient.sendNoResponse(RoomAPIEndpoint.mute(roomId, userId), bearerToken = token)
    }

    override suspend fun banUser(roomId: String, userId: String, reason: String?, durationDays: Int?, token: String) {
        apiClient.postNoResponse(
            RoomAPIEndpoint.bans(roomId),
            BanUserRequest(userId = userId, reason = reason, durationDays = durationDays),
            bearerToken = token,
        )
    }

    override suspend fun unbanUser(roomId: String, userId: String, token: String) {
        apiClient.sendNoResponse(RoomAPIEndpoint.ban(roomId, userId), bearerToken = token)
    }

    override suspend fun listBans(roomId: String, limit: Int, cursor: String?, token: String): ListBansResponse =
        apiClient.get(RoomAPIEndpoint.banList(roomId, limit, cursor), bearerToken = token)

    override suspend fun listRules(roomId: String, token: String): List<BackendGroupRule> =
        apiClient.get<ListRulesResponse>(RoomAPIEndpoint.rules(roomId), bearerToken = token).rules

    override suspend fun createRule(roomId: String, title: String, content: String, token: String): BackendGroupRule =
        apiClient
            .post<CreateRuleRequest, CreateRuleResponse>(
                RoomAPIEndpoint.rules(roomId, HTTPMethod.POST),
                CreateRuleRequest(title = title.trim(), content = content.trim()),
                bearerToken = token,
            )
            .rule

    override suspend fun updateRule(
        roomId: String,
        ruleId: String,
        title: String?,
        content: String?,
        isActive: Boolean?,
        token: String,
        orderIndex: Int?,
    ): BackendGroupRule =
        apiClient
            .patch<UpdateRuleRequest, CreateRuleResponse>(
                RoomAPIEndpoint.rule(roomId, ruleId, HTTPMethod.PATCH),
                UpdateRuleRequest(
                    title = title?.trim()?.takeIf { it.isNotBlank() },
                    content = content?.trim()?.takeIf { it.isNotBlank() },
                    isActive = isActive,
                    orderIndex = orderIndex,
                ),
                bearerToken = token,
            )
            .rule

    override suspend fun deleteRule(roomId: String, ruleId: String, token: String) {
        apiClient.sendNoResponse(RoomAPIEndpoint.rule(roomId, ruleId, HTTPMethod.DELETE), bearerToken = token)
    }

    override suspend fun listJoinRequests(roomId: String, token: String): List<BackendGroupJoinRequest> =
        apiClient.get<ListJoinRequestsResponse>(RoomAPIEndpoint.joinRequests(roomId), bearerToken = token).requests

    override suspend fun fetchJoinStatus(roomId: String, token: String): GroupJoinStatusResponse =
        apiClient.get(RoomAPIEndpoint.joinStatus(roomId), bearerToken = token)

    override suspend fun joinGroup(roomId: String, token: String) {
        apiClient.sendNoResponse(RoomAPIEndpoint.join(roomId), bearerToken = token)
    }

    override suspend fun createJoinRequest(roomId: String, message: String?, token: String): BackendGroupJoinRequest =
        apiClient
            .post<CreateJoinRequestRequest, CreateJoinRequestResponse>(
                RoomAPIEndpoint.joinRequests(roomId, HTTPMethod.POST),
                CreateJoinRequestRequest(message = message),
                bearerToken = token,
            )
            .request

    override suspend fun reviewJoinRequest(roomId: String, requestId: String, status: String, reviewMessage: String?, token: String): BackendGroupJoinRequest =
        apiClient
            .patch<ReviewJoinRequestRequest, CreateJoinRequestResponse>(
                RoomAPIEndpoint.reviewJoinRequest(roomId, requestId),
                ReviewJoinRequestRequest(status = status, reviewMessage = reviewMessage),
                bearerToken = token,
            )
            .request

    override suspend fun listOperationLogs(roomId: String, limit: Int, offset: Int, token: String): List<BackendGroupOperationLog> =
        apiClient.get<ListOperationLogsResponse>(
            RoomAPIEndpoint.operationLogs(roomId, limit = limit, offset = offset),
            bearerToken = token,
        ).logs

    override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?, token: String): ListOperationLogsResponse =
        apiClient.get(RoomAPIEndpoint.operationLogsPage(roomId, limit, cursor), bearerToken = token)

    override suspend fun listGroupDirectory(token: String): List<BackendGroupDirectoryEntry> =
        apiClient.get(RoomAPIEndpoint.groupDirectory, bearerToken = token)

    override suspend fun setDirectoryFavorite(roomId: String, favorited: Boolean, token: String): GroupDirectoryFavoriteResponse =
        apiClient.send(
            RoomAPIEndpoint.directoryFavorite(roomId, favorited),
            bearerToken = token,
        )

    override suspend fun listReceivedInvitations(status: String?, token: String): List<BackendReceivedGroupInvitation> =
        apiClient.get<ListReceivedInvitationsResponse>(
            RoomAPIEndpoint.receivedInvitations.withQuery("status", status),
            bearerToken = token,
        ).invitations

    override suspend fun createInvitations(
        roomId: String,
        userIds: List<String>,
        message: String?,
        token: String,
    ): List<BackendGroupInvitation> = createInvitationsDetailed(roomId, userIds, message, token).invitations

    override suspend fun createInvitationsDetailed(
        roomId: String,
        userIds: List<String>,
        message: String?,
        token: String,
    ): CreateGroupInvitationsResponse =
        apiClient.post<CreateGroupInvitationsRequest, CreateGroupInvitationsResponse>(
            RoomAPIEndpoint.createInvitations(roomId),
            CreateGroupInvitationsRequest(
                userIds = userIds.distinct(),
                message = message?.trim()?.takeIf { it.isNotBlank() },
            ),
            bearerToken = token,
        )

    override suspend fun listInviteApprovals(roomId: String, status: String, token: String): List<BackendGroupInviteApproval> =
        apiClient.get<ListInviteApprovalsResponse>(RoomAPIEndpoint.inviteApprovals(roomId, status), bearerToken = token).approvals

    override suspend fun approveInviteApproval(roomId: String, approvalId: String, token: String) {
        apiClient.sendNoResponse(RoomAPIEndpoint.reviewInviteApproval(roomId, approvalId, approve = true), bearerToken = token)
    }

    override suspend fun rejectInviteApproval(roomId: String, approvalId: String, reason: String?, token: String) {
        val trimmed = reason?.trim()?.takeIf { it.isNotEmpty() }?.take(200)
        apiClient.sendNoResponse(
            RoomAPIEndpoint.reviewInviteApproval(roomId, approvalId, approve = false),
            bearerToken = token,
            body = trimmed?.let { Json.encodeToString(RejectInviteApprovalRequest(reason = it)) },
        )
    }

    override suspend fun respondToInvitation(roomId: String, invitationId: String, accepted: Boolean, token: String) {
        apiClient.sendNoResponse(
            RoomAPIEndpoint.respondInvitation(roomId, invitationId),
            body = Json.encodeToString(RespondGroupInvitationRequest(status = if (accepted) "accepted" else "declined")),
            bearerToken = token,
        )
    }

    override suspend fun getAnnouncement(roomId: String, token: String): BackendGroupAnnouncement? =
        try {
            apiClient.get<BackendGroupAnnouncement>(RoomAPIEndpoint.announcement(roomId), bearerToken = token)
        } catch (error: NetworkFailure) {
            // This endpoint distinguishes an absent announcement from an inaccessible room.
            if (error.statusCode == 404 && error.message == "群公告不存在") null else throw error
        }

    override suspend fun updateAnnouncement(roomId: String, content: String, token: String): BackendGroupAnnouncement =
        apiClient.send(
            RoomAPIEndpoint.announcement(roomId, HTTPMethod.PUT),
            body = Json.encodeToString(UpdateGroupAnnouncementRequest(content = content.trim())),
            bearerToken = token,
        )

    override suspend fun deleteAnnouncement(roomId: String, token: String) {
        apiClient.sendNoResponse(RoomAPIEndpoint.announcement(roomId, HTTPMethod.DELETE), bearerToken = token)
    }

    override suspend fun requestRoomAvatarSignature(
        roomId: String,
        file: com.redcode.im.androidapp.core.model.AttachmentUploadPayload,
        token: String,
    ): RoomAvatarDirectUploadResponse =
        apiClient.post(
            RoomAPIEndpoint.roomAvatar(roomId, "direct-upload"),
            RoomAvatarDirectUploadRequest(
                filename = file.fileName,
                contentType = file.mime ?: "image/png",
                fileSize = file.size,
            ),
            bearerToken = token,
        )

    override suspend fun uploadRoomAvatar(
        signature: RoomAvatarDirectUploadSignature,
        bytes: ByteArray,
        contentType: String?,
    ) {
        apiClient.uploadBytes(
            url = signature.url,
            method = signature.method.toHttpMethod(),
            headers = signature.headers,
            bytes = bytes,
            contentType = contentType,
        )
    }

    override suspend fun commitRoomAvatar(roomId: String, key: String, token: String): CommitRoomAvatarUploadResponse =
        apiClient.post(
            RoomAPIEndpoint.roomAvatar(roomId, "commit"),
            CommitRoomAvatarUploadRequest(key = key),
            bearerToken = token,
        )

    override suspend fun transferOwner(roomId: String, newOwnerId: String, token: String): TransferRoomOwnerResponse =
        apiClient.post(
            RoomAPIEndpoint.transferOwner(roomId),
            TransferRoomOwnerRequest(newOwnerId = newOwnerId.trim()),
            bearerToken = token,
        )
}

private fun APIEndpoint.withQuery(name: String, value: String?): APIEndpoint {
    val query = value?.takeIf { it.isNotBlank() }?.let { "?$name=${java.net.URLEncoder.encode(it, Charsets.UTF_8.name())}" }.orEmpty()
    return APIEndpoint(method, "$path$query")
}

private fun String.toHttpMethod(): HTTPMethod =
    when (uppercase()) {
        "POST" -> HTTPMethod.POST
        "PATCH" -> HTTPMethod.PATCH
        "DELETE" -> HTTPMethod.DELETE
        else -> HTTPMethod.PUT
    }
