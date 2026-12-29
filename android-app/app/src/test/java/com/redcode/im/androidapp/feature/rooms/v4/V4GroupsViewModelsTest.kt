package com.redcode.im.androidapp.feature.rooms.v4

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.GroupAdmin
import com.redcode.im.androidapp.core.model.GroupJoinRequest
import com.redcode.im.androidapp.core.model.GroupJoinStatus
import com.redcode.im.androidapp.core.model.GroupMute
import com.redcode.im.androidapp.core.model.JoinRequestStatus
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.CreateGroupInviteLinkRequest
import com.redcode.im.androidapp.data.rooms.GroupInviteJoinResult
import com.redcode.im.androidapp.data.rooms.GroupInviteJoinResultKind
import com.redcode.im.androidapp.data.rooms.GroupInviteLink
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkList
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkPreview
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkRepository
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkReset
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkRoom
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkStatus
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.data.rooms.UnavailableGroupInviteLinkRepository
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.IOException
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class V4GroupsViewModelsTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val code = "Qm3n0b2tV1x7Yc9KpL4s_w"
    private val now = Instant.parse("2026-11-20T10:00:00Z")

    @Before
    fun setUp() = V4InviteLinkSupport.reset()

    @After
    fun tearDown() = V4InviteLinkSupport.reset()

    private fun link(id: String, status: GroupInviteLinkStatus = GroupInviteLinkStatus.Active, revokedAt: Instant? = null) =
        GroupInviteLink(id = id, roomId = "room-1", code = code, status = status, revokedAt = revokedAt, createdAt = now)

    private class FakeLinks : GroupInviteLinkRepository {
        var listResult: Result<GroupInviteLinkList> = Result.success(GroupInviteLinkList(emptyList()))
        var previewResult: Result<GroupInviteLinkPreview>? = null
        var joinResult: Result<GroupInviteJoinResult> = Result.success(GroupInviteJoinResult(GroupInviteJoinResultKind.Joined, "room-1"))
        var createFailure: Throwable? = null
        var listCalls = 0
        var joinCalls = 0
        val created = mutableListOf<CreateGroupInviteLinkRequest>()
        val deleted = mutableListOf<String>()

        override suspend fun list(roomId: String): GroupInviteLinkList {
            listCalls++
            return listResult.getOrThrow()
        }

        override suspend fun create(roomId: String, request: CreateGroupInviteLinkRequest): GroupInviteLink {
            createFailure?.let { throw it }
            created += request
            return GroupInviteLink(id = "new-${created.size}", roomId = roomId, code = "N".repeat(22), maxUses = request.maxUses, requireReview = request.requireReview)
        }

        override suspend fun reset(roomId: String, linkId: String): GroupInviteLinkReset =
            GroupInviteLinkReset(
                revoked = GroupInviteLink(id = linkId, roomId = roomId, code = "O".repeat(22), status = GroupInviteLinkStatus.Revoked, revokedAt = Instant.EPOCH),
                link = GroupInviteLink(id = "reset-$linkId", roomId = roomId, code = "R".repeat(22)),
            )

        override suspend fun delete(roomId: String, linkId: String) {
            deleted += linkId
        }

        override suspend fun preview(code: String): GroupInviteLinkPreview = previewResult!!.getOrThrow()

        override suspend fun join(code: String): GroupInviteJoinResult {
            joinCalls++
            return joinResult.getOrThrow()
        }
    }

    private class FakeRooms : RoomRepository {
        override val rooms = MutableStateFlow(listOf(RoomInfo(id = "room-1", name = "Grupo", ownerId = "owner")))
        var joinStatus: GroupJoinStatus? = null
        val joined = mutableListOf<String>()
        val reviewed = mutableListOf<Pair<String, String>>()
        val muted = mutableListOf<Pair<String, Int?>>()
        val unmuted = mutableListOf<String>()
        val removedAdmins = mutableListOf<String>()
        var requests =
            listOf(
                GroupJoinRequest(id = "j1", roomId = "room-1", applicantId = "a1"),
                GroupJoinRequest(id = "j2", roomId = "room-1", applicantId = "a2"),
                GroupJoinRequest(id = "j3", roomId = "room-1", applicantId = "a3", status = JoinRequestStatus.Rejected),
            )

        override suspend fun createGroup(name: String, description: String?, memberIds: List<String>): RoomInfo = RoomInfo(id = "new", name = name)

        override suspend fun getRoom(roomId: String): RoomInfo? = rooms.value.firstOrNull { it.id == roomId }

        override suspend fun updateRoom(roomId: String, name: String?, description: String?): RoomInfo = rooms.value.first()

        override suspend fun dissolveRoom(roomId: String) = Unit

        override suspend fun leaveRoom(roomId: String) = Unit

        override suspend fun fetchJoinStatus(roomId: String): GroupJoinStatus = joinStatus ?: error("no status")

        override suspend fun joinGroup(roomId: String) {
            joined += roomId
        }

        override suspend fun listJoinRequests(roomId: String): List<GroupJoinRequest> = requests

        override suspend fun reviewJoinRequest(roomId: String, requestId: String, status: String, reviewMessage: String?): GroupJoinRequest? {
            reviewed += requestId to status
            requests = requests.map { if (it.id == requestId) it.copy(status = JoinRequestStatus.Approved) else it }
            return null
        }

        override suspend fun listAdmins(roomId: String): List<GroupAdmin> = listOf(GroupAdmin(id = "adm-row", roomId = roomId, adminId = "u-adm", appointedBy = "owner"))

        override suspend fun removeAdmin(roomId: String, adminId: String) {
            removedAdmins += adminId
        }

        override suspend fun listMutes(roomId: String): List<GroupMute> = emptyList()

        override suspend fun muteUser(roomId: String, userId: String, reason: String?, muteDurationHours: Int?): GroupMute? {
            muted += userId to muteDurationHours
            return null
        }

        override suspend fun unmuteUser(roomId: String, userId: String) {
            unmuted += userId
        }
    }

    // region 邀请链接管理

    @Test
    fun links_loadPicksCurrentAndOthers() =
        runTest {
            val repo = FakeLinks().apply { listResult = Result.success(GroupInviteLinkList(listOf(link("a"), link("b", GroupInviteLinkStatus.Revoked, now), link("c")), 20)) }
            val vm = V4InviteLinksViewModel("room-1", repo) { now }
            vm.load()
            advanceUntilIdle()
            assertEquals(V4InviteLinksUiState.Phase.Loaded, vm.uiState.value.phase)
            assertEquals("a", vm.currentLink()?.id)
            assertEquals(listOf("b", "c"), vm.otherLinks().map { it.id })
            assertEquals(2, vm.activeCount())
            assertTrue(vm.canCreateMore())
        }

    @Test
    fun links_oldServer404Or405IsRememberedAndNotRequestedAgain() =
        runTest {
            listOf(404, 405).forEach { status ->
                V4InviteLinkSupport.reset()
                val repo = FakeLinks().apply { listResult = Result.failure(NetworkFailure(status, "HTTP $status")) }
                val vm = V4InviteLinksViewModel("room-1", repo) { now }
                vm.load()
                advanceUntilIdle()
                assertEquals(V4InviteLinksUiState.Phase.Unsupported, vm.uiState.value.phase)
                assertTrue(V4InviteLinkSupport.isMissing)
                val again = V4InviteLinksViewModel("room-2", repo) { now }
                again.load()
                advanceUntilIdle()
                assertEquals(1, repo.listCalls)
                assertEquals(V4InviteLinksUiState.Phase.Unsupported, again.uiState.value.phase)
            }
        }

    @Test
    fun links_codedNotFoundIsNotTreatedAsOldServer() =
        runTest {
            val repo = FakeLinks().apply { listResult = Result.failure(NetworkFailure(404, "房间不存在", code = 40401)) }
            val vm = V4InviteLinksViewModel("room-1", repo) { now }
            vm.load()
            advanceUntilIdle()
            assertTrue(vm.uiState.value.phase is V4InviteLinksUiState.Phase.Failed)
            assertFalse(V4InviteLinkSupport.isMissing)
        }

    @Test
    fun links_invalidDraftDoesNotRequest_validCreateResetDelete() =
        runTest {
            val repo = FakeLinks().apply { listResult = Result.success(GroupInviteLinkList(listOf(link("a")))) }
            val vm = V4InviteLinksViewModel("room-1", repo) { now }
            vm.load()
            advanceUntilIdle()
            assertFalse(vm.create(V4InviteLinkDraft(expiresInSeconds = 30)))
            assertEquals(AppText.string(R.string.v4_groups_link_error_expiry), vm.uiState.value.errorMessage)
            assertTrue(repo.created.isEmpty())

            assertTrue(vm.create(V4InviteLinkDraft(expiresInSeconds = null, maxUses = 5), forceReview = true))
            advanceUntilIdle()
            assertEquals(CreateGroupInviteLinkRequest(null, 5, true), repo.created.single())
            assertEquals("new-1", vm.currentLink()?.id)
            assertEquals(AppText.string(R.string.v4_groups_link_created), vm.uiState.value.toast)

            vm.reset(vm.uiState.value.links.first { it.id == "a" })
            advanceUntilIdle()
            val ids = vm.uiState.value.links.map { it.id }
            assertEquals("reset-a", ids.first())
            assertEquals(V4InviteLinkState.Revoked, vm.stateOf(vm.uiState.value.links.first { it.id == "a" }))

            vm.delete(vm.uiState.value.links.first { it.id == "new-1" })
            advanceUntilIdle()
            assertEquals(listOf("new-1"), repo.deleted)
            assertFalse(vm.uiState.value.links.any { it.id == "new-1" })
            assertNull(vm.uiState.value.busyLinkId)
        }

    @Test
    fun links_maxActiveLinksErrorIsLocalized() =
        runTest {
            val repo = FakeLinks().apply { createFailure = NetworkFailure(422, "每个群最多保留 20 个有效邀请链接", code = 50001) }
            val vm = V4InviteLinksViewModel("room-1", repo) { now }
            vm.load()
            advanceUntilIdle()
            vm.create(V4InviteLinkDraft())
            advanceUntilIdle()
            assertEquals(AppText.string(R.string.v4_groups_link_error_max), vm.uiState.value.errorMessage)
            assertFalse(vm.uiState.value.isCreating)
        }

    @Test
    fun links_failuresKeepListAndReleaseBusyState() =
        runTest {
            val repo = FakeLinks().apply { listResult = Result.success(GroupInviteLinkList(listOf(link("a")))) }
            val failing =
                object : GroupInviteLinkRepository by repo {
                    var fail = false

                    override suspend fun list(roomId: String): GroupInviteLinkList = if (fail) throw IOException("offline") else repo.list(roomId)

                    override suspend fun reset(roomId: String, linkId: String): GroupInviteLinkReset = throw NetworkFailure(410, "x", code = 41003)

                    override suspend fun delete(roomId: String, linkId: String) = throw IOException("offline")
                }
            val vm = V4InviteLinksViewModel("room-1", failing) { now }
            vm.load()
            advanceUntilIdle()
            failing.fail = true
            vm.load()
            advanceUntilIdle()
            // 已有链接时刷新失败：保留列表，只提示。
            assertEquals(V4InviteLinksUiState.Phase.Loaded, vm.uiState.value.phase)
            assertEquals(AppText.string(R.string.network_unstable), vm.uiState.value.errorMessage)
            vm.clearError()
            assertNull(vm.uiState.value.errorMessage)

            val first = vm.uiState.value.links.first()
            vm.reset(first)
            advanceUntilIdle()
            assertEquals(AppText.string(R.string.v4_groups_join_revoked_title), vm.uiState.value.errorMessage)
            assertNull(vm.uiState.value.busyLinkId)
            vm.delete(first)
            advanceUntilIdle()
            assertEquals(AppText.string(R.string.network_unstable), vm.uiState.value.errorMessage)
            assertEquals(1, vm.uiState.value.links.size)
            vm.consumeToast()
            assertNull(vm.uiState.value.toast)

            // 首次加载就失败：失败页可重试。
            val empty = V4InviteLinksViewModel("room-2", object : GroupInviteLinkRepository by repo {
                override suspend fun list(roomId: String): GroupInviteLinkList = throw NetworkFailure(503, "down")
            }) { now }
            empty.load()
            advanceUntilIdle()
            assertEquals(V4InviteLinksUiState.Phase.Failed(AppText.string(R.string.service_unavailable)), empty.uiState.value.phase)
        }

    @Test
    fun links_unavailableRepositoryBehavesAsOldServer() =
        runTest {
            val vm = V4InviteLinksViewModel("room-1", UnavailableGroupInviteLinkRepository) { now }
            vm.load()
            advanceUntilIdle()
            assertEquals(V4InviteLinksUiState.Phase.Unsupported, vm.uiState.value.phase)
        }

    // endregion

    // region 通过链接加群

    private fun preview(review: Boolean = false, pending: Boolean = false, member: Boolean = false, status: GroupInviteLinkStatus = GroupInviteLinkStatus.Active) =
        GroupInviteLinkPreview(code, status, review, GroupInviteLinkRoom("room-1", "Ofertas", null, 3), member, false, pending)

    @Test
    fun join_directJoinMarksMemberAndJustJoined() =
        runTest {
            val links = FakeLinks().apply { previewResult = Result.success(preview()) }
            val vm = V4GroupJoinByLinkViewModel(links, FakeRooms(), "https://www.imchatly.com/g/$code")
            assertEquals(code, vm.uiState.value.code)
            vm.load()
            advanceUntilIdle()
            assertEquals(V4InviteJoinState.CanJoin, vm.uiState.value.joinState)
            vm.performPrimary()
            advanceUntilIdle()
            assertEquals(V4InviteJoinState.Member, vm.uiState.value.joinState)
            assertEquals("room-1", vm.uiState.value.joinedRoomId)
            assertTrue(vm.uiState.value.justJoined)
            vm.consumeJustJoined()
            assertFalse(vm.uiState.value.justJoined)
        }

    @Test
    fun join_reviewSubmitsAndBecomesPending() =
        runTest {
            val links =
                FakeLinks().apply {
                    previewResult = Result.success(preview(review = true))
                    joinResult = Result.success(GroupInviteJoinResult(GroupInviteJoinResultKind.PendingReview, "room-1"))
                }
            val vm = V4GroupJoinByLinkViewModel(links, FakeRooms(), code)
            vm.load()
            advanceUntilIdle()
            assertEquals(V4InviteJoinState.NeedsReview, vm.uiState.value.joinState)
            vm.performPrimary()
            advanceUntilIdle()
            assertEquals(V4InviteJoinState.PendingReview, vm.uiState.value.joinState)
            // 待审核时按钮无动作，不再请求。
            vm.performPrimary()
            advanceUntilIdle()
            assertEquals(1, links.joinCalls)
        }

    @Test
    fun join_approvedRequestUsesRoomJoinNotLinkJoin() =
        runTest {
            val rooms =
                FakeRooms().apply {
                    joinStatus = GroupJoinStatus(RoomInfo(id = "room-1", name = "Ofertas"), isMember = false, joinApprovalRequired = true, request = GroupJoinRequest("j", "room-1", "me", status = JoinRequestStatus.Approved))
                }
            val links = FakeLinks().apply { previewResult = Result.success(preview(review = true)) }
            val vm = V4GroupJoinByLinkViewModel(links, rooms, code)
            vm.load()
            advanceUntilIdle()
            assertEquals(V4InviteJoinState.Approved, vm.uiState.value.joinState)
            vm.performPrimary()
            advanceUntilIdle()
            assertEquals(listOf("room-1"), rooms.joined)
            assertEquals(0, links.joinCalls)
            assertEquals(V4InviteJoinState.Member, vm.uiState.value.joinState)
        }

    @Test
    fun join_errorCodesSwitchStateAndNetworkKeepsStateWithNotice() =
        runTest {
            val links = FakeLinks().apply { previewResult = Result.success(preview()) }
            val vm = V4GroupJoinByLinkViewModel(links, FakeRooms(), code)
            vm.load()
            advanceUntilIdle()
            links.joinResult = Result.failure(IOException("offline"))
            vm.performPrimary()
            advanceUntilIdle()
            assertEquals(V4InviteJoinState.CanJoin, vm.uiState.value.joinState)
            assertEquals(AppText.string(R.string.network_unstable), vm.uiState.value.notice)
            assertFalse(vm.uiState.value.isSubmitting)

            links.joinResult = Result.failure(NetworkFailure(410, "x", code = 41002))
            vm.performPrimary()
            advanceUntilIdle()
            assertEquals(V4InviteJoinState.Full, vm.uiState.value.joinState)

            val vm2 = V4GroupJoinByLinkViewModel(FakeLinks().apply { previewResult = Result.success(preview()); joinResult = Result.failure(NetworkFailure(409, "x", code = 40903)) }, FakeRooms(), code)
            vm2.load()
            advanceUntilIdle()
            vm2.performPrimary()
            advanceUntilIdle()
            assertEquals(V4InviteJoinState.Member, vm2.uiState.value.joinState)
            assertEquals("room-1", vm2.uiState.value.joinedRoomId)
        }

    @Test
    fun join_previewNotFoundVersusOldServer() =
        runTest {
            val notFound = V4GroupJoinByLinkViewModel(FakeLinks().apply { previewResult = Result.failure(NetworkFailure(404, "邀请链接不存在", code = 40401)) }, FakeRooms(), code)
            notFound.load()
            advanceUntilIdle()
            assertEquals(V4JoinByLinkUiState.Phase.Failed(V4InviteJoinError.NotFound), notFound.uiState.value.phase)
            assertFalse(V4InviteLinkSupport.isMissing)

            val old = V4GroupJoinByLinkViewModel(FakeLinks().apply { previewResult = Result.failure(NetworkFailure(404, "HTTP 404")) }, FakeRooms(), code)
            old.load()
            advanceUntilIdle()
            assertEquals(V4JoinByLinkUiState.Phase.Failed(V4InviteJoinError.Unsupported), old.uiState.value.phase)
            assertTrue(V4InviteLinkSupport.isMissing)
        }

    @Test
    fun join_pasteInputRecognitionAndMemberPreview() =
        runTest {
            val links = FakeLinks().apply { previewResult = Result.success(preview(member = true)) }
            val vm = V4GroupJoinByLinkViewModel(links, FakeRooms(), null)
            assertEquals(V4JoinByLinkUiState.Phase.Idle, vm.uiState.value.phase)
            assertFalse(vm.submitInput("https://chatly.me/g/$code"))
            assertTrue(vm.uiState.value.inputInvalid)
            vm.clearInvalid()
            assertFalse(vm.uiState.value.inputInvalid)
            assertFalse(vm.submitInput("   "))
            assertFalse(vm.uiState.value.inputInvalid)
            assertTrue(vm.submitInput("a.imchatly.com/g/$code"))
            advanceUntilIdle()
            assertEquals(V4InviteJoinState.Member, vm.uiState.value.joinState)
            assertEquals("room-1", vm.uiState.value.roomId)
            vm.performPrimary()
            advanceUntilIdle()
            assertEquals(0, links.joinCalls)
        }

    // endregion

    // region GroupManagementViewModel 新增组合方法

    @Test
    fun groupViewModel_v4Helpers() =
        runTest {
            val rooms = FakeRooms()
            val vm = GroupManagementViewModel(rooms, InMemoryContactsRepository())
            val collect = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
            vm.selectRoom(RoomInfo(id = "room-1", name = "Grupo", ownerId = "owner"))
            advanceUntilIdle()
            assertEquals(3, vm.uiState.value.joinRequests.size)

            vm.approveAllJoinRequests()
            advanceUntilIdle()
            assertEquals(listOf("j1" to "approved", "j2" to "approved"), rooms.reviewed)
            assertFalse(vm.uiState.value.isSubmitting)

            vm.muteMemberFor(RoomMember("u1", "u1"), 168)
            advanceUntilIdle()
            vm.muteMemberFor(RoomMember("u2", "u2"), 0)
            advanceUntilIdle()
            assertEquals(listOf("u1" to 168, "u2" to 0), rooms.muted)

            vm.unmuteUser("u1")
            advanceUntilIdle()
            assertEquals(listOf("u1"), rooms.unmuted)

            vm.removeAdminByUserId("u-adm")
            advanceUntilIdle()
            assertEquals(listOf("u-adm"), rooms.removedAdmins)
            vm.removeAdminByUserId("not-admin")
            advanceUntilIdle()
            assertEquals(1, rooms.removedAdmins.size)

            var left: String? = null
            vm.leaveSelectedRoom { left = it }
            advanceUntilIdle()
            assertEquals("room-1", left)
            assertNull(vm.uiState.value.selectedRoom)
            collect.cancel()
        }

    // endregion
}
