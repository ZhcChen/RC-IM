package com.redcode.im.androidapp.data.rooms

import com.redcode.im.androidapp.core.model.AddMembersResult
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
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
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flowOf

interface RoomRepository {
    val rooms: Flow<List<RoomInfo>>

    fun members(roomId: String): Flow<List<RoomMember>> = flowOf(emptyList())

    fun settings(roomId: String): Flow<GroupSettingsSnapshot?> = flowOf(null)

    suspend fun refreshRooms() = Unit

    suspend fun createGroup(name: String, description: String? = null, memberIds: List<String>): RoomInfo

    suspend fun getRoom(roomId: String): RoomInfo?

    suspend fun updateRoom(roomId: String, name: String? = null, description: String? = null): RoomInfo

    suspend fun dissolveRoom(roomId: String)

    suspend fun leaveRoom(roomId: String)

    suspend fun refreshMembers(roomId: String): List<RoomMember> = emptyList()

    suspend fun addMembers(roomId: String, userIds: List<String>): AddMembersResult =
        AddMembersResult(addedUserIds = emptyList(), skippedUserIds = userIds)

    suspend fun removeMember(roomId: String, userId: String) = Unit

    suspend fun fetchGroupSettings(roomId: String): GroupSettingsSnapshot? = null

    suspend fun updateGroupSettings(
        roomId: String,
        joinApprovalRequired: Boolean? = null,
        memberCanInvite: Boolean? = null,
        memberCanAddFriends: Boolean? = null,
        memberCanPinMessages: Boolean? = null,
        inviteRequiresApproval: Boolean? = null,
        memberCanCreatePolls: Boolean? = null,
        requireAdminToAddFriends: Boolean? = null,
        maxMembers: Int? = null,
        memberCanContactAdmins: Boolean? = null,
    ): GroupSettingsSnapshot? = fetchGroupSettings(roomId)

    suspend fun updateGlobalMute(roomId: String, enabled: Boolean, reason: String? = null, durationMinutes: Int? = null): GroupSettingsSnapshot? =
        fetchGroupSettings(roomId)

    suspend fun updateNotificationSettings(roomId: String, notificationSettings: Int) = Unit

    suspend fun setRoomPinned(roomId: String, pinned: Boolean) = Unit

    suspend fun listAdmins(roomId: String): List<GroupAdmin> = emptyList()

    suspend fun appointAdmin(roomId: String, userId: String): GroupAdmin? = null

    suspend fun removeAdmin(roomId: String, adminId: String) = Unit

    suspend fun listMutes(roomId: String): List<GroupMute> = emptyList()

    suspend fun muteUser(roomId: String, userId: String, reason: String? = null, muteDurationHours: Int? = null): GroupMute? = null

    suspend fun unmuteUser(roomId: String, userId: String) = Unit

    /** 封禁成员：服务端同时把对方移出群，解封前不能再加入。成功后本地成员列表去掉该成员。 */
    suspend fun banMember(roomId: String, userId: String, reason: String? = null, durationDays: Int? = null) = Unit

    suspend fun unbanMember(roomId: String, userId: String) = Unit

    /** 封禁名单（群主 / 管理员，封禁时间倒序，cursor 分页）。 */
    suspend fun listBans(roomId: String, limit: Int = 50, cursor: String? = null): GroupBanPage =
        error("Ban list is not supported by this repository")

    suspend fun listRules(roomId: String): List<GroupRule> = emptyList()

    suspend fun createRule(roomId: String, title: String, content: String): GroupRule? = null

    suspend fun updateRule(roomId: String, ruleId: String, title: String? = null, content: String? = null, isActive: Boolean? = null, orderIndex: Int? = null): GroupRule? =
        null

    suspend fun deleteRule(roomId: String, ruleId: String) = Unit

    suspend fun listJoinRequests(roomId: String): List<GroupJoinRequest> = emptyList()

    suspend fun createJoinRequest(roomId: String, message: String? = null): GroupJoinRequest? = null

    suspend fun fetchJoinStatus(roomId: String): com.redcode.im.androidapp.core.model.GroupJoinStatus = error("Join status is unavailable")

    suspend fun joinGroup(roomId: String): Unit = error("Joining groups is unavailable")

    suspend fun reviewJoinRequest(roomId: String, requestId: String, status: String, reviewMessage: String? = null): GroupJoinRequest? = null

    suspend fun listOperationLogs(roomId: String, limit: Int = 20, offset: Int = 0): List<GroupOperationLog> = emptyList()
    suspend fun listOperationLogsPage(roomId: String, limit: Int = 20, cursor: String? = null): com.redcode.im.androidapp.core.model.GroupOperationLogPage =
        error("Cursor pagination is not supported by this repository")

    suspend fun refreshGroupDirectory(): List<RoomInfo> = emptyList()

    suspend fun listReceivedInvitations(status: String? = null): List<GroupInvitation> = emptyList()

    suspend fun createInvitations(roomId: String, userIds: List<String>, message: String? = null): List<GroupInvitation> = emptyList()

    /** 完整提交结果（含待审核与跳过）；默认退化为仅直接邀请。 */
    suspend fun submitInvitations(roomId: String, userIds: List<String>, message: String? = null): GroupInvitationSubmitResult =
        GroupInvitationSubmitResult(invitations = createInvitations(roomId, userIds, message))

    suspend fun listInviteApprovals(roomId: String, status: String = "pending"): List<GroupInviteApproval> = emptyList()

    suspend fun approveInviteApproval(roomId: String, approvalId: String) = Unit

    suspend fun rejectInviteApproval(roomId: String, approvalId: String, reason: String? = null) = Unit

    suspend fun respondToInvitation(roomId: String, invitationId: String, accepted: Boolean) = Unit

    suspend fun fetchAnnouncement(roomId: String): GroupAnnouncement? = null

    suspend fun updateAnnouncement(roomId: String, content: String): GroupAnnouncement = error("未实现 updateAnnouncement")

    suspend fun deleteAnnouncement(roomId: String) = Unit

    suspend fun uploadRoomAvatar(roomId: String, file: AttachmentUploadPayload): RoomInfo = error("未实现 uploadRoomAvatar")

    suspend fun setDirectoryFavorite(roomId: String, favorited: Boolean): Boolean = false

    suspend fun transferOwner(roomId: String, newOwnerId: String): RoomInfo = error("未实现 transferOwner")

    suspend fun clearLocalState() = Unit
}
