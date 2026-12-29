package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.GroupInvitationSubmitResult
import com.redcode.im.androidapp.core.model.GroupInviteApproval
import com.redcode.im.androidapp.core.model.InviteApprovalStatus
import com.redcode.im.androidapp.core.model.InviteSkipReason
import com.redcode.im.androidapp.core.model.SkippedInvitee
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.BackendGroupInviteApproval
import com.redcode.im.androidapp.data.rooms.BackendGroupSettings
import com.redcode.im.androidapp.data.rooms.CreateGroupInvitationsResponse
import com.redcode.im.androidapp.data.rooms.GroupSettingsResponse
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.ListInviteApprovalsResponse
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.data.rooms.UpdateGroupSettingsRequest
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.chat.canCreatePolls
import com.redcode.im.androidapp.feature.chat.canRecallOthersMessage
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.feature.rooms.inviteApprovalErrorMessage
import com.redcode.im.androidapp.feature.rooms.inviteFeedbackResIds
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class InviteApprovalRecallTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val json = Json { ignoreUnknownKeys = true; encodeDefaults = false }

    // ── 权限矩阵 ──

    @Test
    fun canRecallOthers_matrix() {
        val me = "me"
        val owner = "owner"
        // 群主可撤回任何成员（含管理员）。
        assertTrue(canRecallOthersMessage(GroupMemberRole.Owner, ChatRoomType.Group, "u1", me, owner))
        // 管理员可撤回普通成员/其他管理员，不能撤回群主。
        assertTrue(canRecallOthersMessage(GroupMemberRole.Admin, ChatRoomType.Group, "u1", me, owner))
        assertFalse(canRecallOthersMessage(GroupMemberRole.Admin, ChatRoomType.Group, owner, me, owner))
        // 群主未知时管理员保守隐藏。
        assertFalse(canRecallOthersMessage(GroupMemberRole.Admin, ChatRoomType.Group, "u1", me, null))
        // 普通成员不可；自己的消息走既有“删除”。
        assertFalse(canRecallOthersMessage(GroupMemberRole.Member, ChatRoomType.Group, "u1", me, owner))
        assertFalse(canRecallOthersMessage(GroupMemberRole.Owner, ChatRoomType.Group, me, me, owner))
        // 私聊/收藏夹不可。
        assertFalse(canRecallOthersMessage(GroupMemberRole.Owner, ChatRoomType.Direct, "u1", me, owner))
        assertFalse(canRecallOthersMessage(GroupMemberRole.Owner, ChatRoomType.Favorite, "u1", me, owner))
    }

    @Test
    fun canCreatePolls_matrix() {
        for (memberCan in listOf(false, true)) {
            assertTrue(canCreatePolls(GroupMemberRole.Owner, ChatRoomType.Group, memberCan))
            assertTrue(canCreatePolls(GroupMemberRole.Admin, ChatRoomType.Group, memberCan))
        }
        assertFalse(canCreatePolls(GroupMemberRole.Member, ChatRoomType.Group, false))
        assertTrue(canCreatePolls(GroupMemberRole.Member, ChatRoomType.Group, true))
        assertFalse(canCreatePolls(GroupMemberRole.Owner, ChatRoomType.Direct, true))
    }

    // ── DTO ──

    @Test
    fun settingsDto_newFieldsDefaultFalseWhenMissing() {
        val missing = json.decodeFromString<GroupSettingsResponse>("""{"settings":{"room_id":"r1"}}""").settings.toDomain()
        assertFalse(missing.inviteRequiresApproval)
        assertFalse(missing.memberCanCreatePolls)
        val present =
            json.decodeFromString<BackendGroupSettings>(
                """{"room_id":"r1","invite_requires_approval":true,"member_can_create_polls":true}""",
            ).toDomain()
        assertTrue(present.inviteRequiresApproval)
        assertTrue(present.memberCanCreatePolls)
    }

    @Test
    fun updateRequest_encodesOnlyChangedNewFields() {
        val body = json.encodeToString(UpdateGroupSettingsRequest(inviteRequiresApproval = true, memberCanCreatePolls = false))
        assertEquals("""{"invite_requires_approval":true,"member_can_create_polls":false}""", body)
    }

    @Test
    fun createInvitationsResponse_oldAndNewShapes() {
        val old = json.decodeFromString<CreateGroupInvitationsResponse>("""{"invitations":[]}""").toDomain()
        assertTrue(old.pendingApprovals.isEmpty())
        assertTrue(old.skipped.isEmpty())
        val new =
            json.decodeFromString<CreateGroupInvitationsResponse>(
                """{"invitations":[],"pending_approvals":[{"id":"a1","room_id":"r1","inviter_id":"u1","inviter_username":"alice","invitee_id":"u2","invitee_nickname":"Bob","status":"pending","created_at":"2026-11-07T00:00:00Z"}],
                   "skipped":[{"user_id":"u3","reason":"already_pending"},{"user_id":"u4","reason":"brand_new_reason"},{"user_id":"u5","reason":"blocked"}]}""",
            ).toDomain()
        assertEquals("a1", new.pendingApprovals.single().id)
        // 019 T043/T045：任一方拉黑跳过为 blocked。
        assertEquals(listOf(InviteSkipReason.AlreadyPending, InviteSkipReason.Unknown, InviteSkipReason.Blocked), new.skipped.map { it.reason })
    }

    @Test
    fun inviteApprovalDto_mapsNamesAndStatus() {
        val list =
            json.decodeFromString<ListInviteApprovalsResponse>(
                """{"approvals":[{"id":"a1","room_id":"r1","inviter_id":"u1","inviter_username":"alice","inviter_nickname":"Alice","invitee_id":"u2","invitee_username":"bob","status":"rejected","reject_reason":"no"},
                   {"id":"a2","inviter_id":"u1","invitee_id":"u2","status":"weird"}]}""",
            ).approvals.map(BackendGroupInviteApproval::toDomain)
        assertEquals("Alice", list[0].inviterName)
        assertEquals("bob", list[0].inviteeName)
        assertEquals(InviteApprovalStatus.Rejected, list[0].status)
        assertEquals("no", list[0].rejectReason)
        assertEquals(InviteApprovalStatus.Pending, list[1].status)
        assertEquals("u2", list[1].inviteeName)
    }

    // ── 邀请提交反馈 ──

    @Test
    fun feedback_pendingApprovalsAndSkippedReasons() {
        val result =
            GroupInvitationSubmitResult(
                pendingApprovals = listOf(approval("a1")),
                skipped =
                    listOf(
                        SkippedInvitee("u1", InviteSkipReason.Self),
                        SkippedInvitee("u2", InviteSkipReason.AlreadyMember),
                        SkippedInvitee("u3", InviteSkipReason.AlreadyMember),
                        SkippedInvitee("u4", InviteSkipReason.UserNotFound),
                        SkippedInvitee("u5", InviteSkipReason.AlreadyPending),
                        SkippedInvitee("u6", InviteSkipReason.AlreadyInvited),
                        SkippedInvitee("u7", InviteSkipReason.Blocked),
                    ),
            )
        assertEquals(
            listOf(
                R.string.invite_submitted_pending_approval,
                R.string.invite_skipped_self,
                R.string.invite_skipped_already_member,
                R.string.invite_skipped_user_not_found,
                R.string.invite_skipped_already_pending,
                R.string.invite_skipped_already_invited,
                R.string.invite_skipped_blocked,
            ),
            inviteFeedbackResIds(result),
        )
        assertTrue(inviteFeedbackResIds(GroupInvitationSubmitResult()).isEmpty())
    }

    @Test
    fun approvalErrors_localizedFor403And404() {
        assertEquals("该记录不存在或已被处理", inviteApprovalErrorMessage(NetworkFailure(statusCode = 404, message = "Invite approval not found or already reviewed")))
        assertEquals("只有群主和管理员可以审核入群邀请", inviteApprovalErrorMessage(NetworkFailure(statusCode = 403, message = "只有群主和管理员可以审核入群邀请")))
        assertEquals("只有群主和管理员可以审核入群邀请", inviteApprovalErrorMessage(NetworkFailure(statusCode = 403, message = "forbidden")))
        assertEquals("Boom", inviteApprovalErrorMessage(RuntimeException("Boom")))
        assertEquals("处理失败，请重试", inviteApprovalErrorMessage(RuntimeException()))
    }

    // ── ViewModel：审核列表加载 / 批准 / 拒绝 / 失败 ──

    private class ApprovalRepo(base: RoomRepository) : RoomRepository by base {
        var approvals = mutableListOf<GroupInviteApproval>()
        var failWith: Throwable? = null
        val calls = mutableListOf<String>()

        override suspend fun listInviteApprovals(roomId: String, status: String): List<GroupInviteApproval> {
            calls += "list:$status"
            return approvals.toList()
        }

        override suspend fun approveInviteApproval(roomId: String, approvalId: String) {
            calls += "approve:$approvalId"
            failWith?.let { throw it }
            approvals = approvals.map { if (it.id == approvalId) it.copy(status = InviteApprovalStatus.Approved) else it }.toMutableList()
        }

        override suspend fun rejectInviteApproval(roomId: String, approvalId: String, reason: String?) {
            calls += "reject:$approvalId:${reason.orEmpty()}"
            failWith?.let { throw it }
            approvals = approvals.map { if (it.id == approvalId) it.copy(status = InviteApprovalStatus.Rejected, rejectReason = reason) else it }.toMutableList()
        }
    }

    @Test
    fun viewModel_loadsApproveRejectAndFailure() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Approvals", "", listOf("user-alice"))
        val repo = ApprovalRepo(base).apply { approvals = mutableListOf(approval("a1"), approval("a2")) }
        val vm = GroupManagementViewModel(repo, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        assertEquals(listOf("a1", "a2"), vm.uiState.value.inviteApprovals.map { it.id })
        assertTrue("list:all" in repo.calls)

        vm.reviewInviteApproval(vm.uiState.value.inviteApprovals[0], approve = true)
        advanceUntilIdle()
        assertEquals(InviteApprovalStatus.Approved, vm.uiState.value.inviteApprovals[0].status)
        assertEquals("已批准该邀请", vm.uiState.value.infoMessage)

        vm.reviewInviteApproval(vm.uiState.value.inviteApprovals[1], approve = false, reason = "  不合适  ")
        advanceUntilIdle()
        assertTrue("reject:a2:不合适" in repo.calls)
        assertEquals(InviteApprovalStatus.Rejected, vm.uiState.value.inviteApprovals[1].status)

        repo.approvals = mutableListOf(approval("a3"))
        repo.failWith = NetworkFailure(statusCode = 404, message = "Invite approval not found or already reviewed")
        vm.reviewInviteApproval(approval("a3"), approve = true)
        advanceUntilIdle()
        assertEquals("该记录不存在或已被处理", vm.uiState.value.errorMessage)
        assertFalse(vm.uiState.value.isSubmitting)
        // 失败后仍会刷新列表。
        assertEquals(listOf("a3"), vm.uiState.value.inviteApprovals.map { it.id })
    }

    @Test
    fun viewModel_rejectReasonTruncatedTo200AndBlankOmitted() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Approvals", "", listOf("user-alice"))
        val repo = ApprovalRepo(base).apply { approvals = mutableListOf(approval("a1")) }
        val vm = GroupManagementViewModel(repo, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        vm.reviewInviteApproval(approval("a1"), approve = false, reason = "x".repeat(300))
        advanceUntilIdle()
        assertTrue(repo.calls.any { it == "reject:a1:" + "x".repeat(200) })
        vm.reviewInviteApproval(approval("a1"), approve = false, reason = "   ")
        advanceUntilIdle()
        assertTrue("reject:a1:" in repo.calls)
    }

    private fun approval(id: String) =
        GroupInviteApproval(id = id, roomId = "r1", inviterId = "u1", inviterName = "Alice", inviteeId = "u2", inviteeName = "Bob")
}
