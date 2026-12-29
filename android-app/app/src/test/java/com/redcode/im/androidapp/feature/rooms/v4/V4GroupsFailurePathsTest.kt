package com.redcode.im.androidapp.feature.rooms.v4

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.GroupAdmin
import com.redcode.im.androidapp.core.model.GroupAnnouncement
import com.redcode.im.androidapp.core.model.GroupInvitation
import com.redcode.im.androidapp.core.model.GroupInviteApproval
import com.redcode.im.androidapp.core.model.GroupJoinRequest
import com.redcode.im.androidapp.core.model.GroupJoinStatus
import com.redcode.im.androidapp.core.model.GroupMute
import com.redcode.im.androidapp.core.model.GroupRule
import com.redcode.im.androidapp.core.model.GroupSettingsInfo
import com.redcode.im.androidapp.core.model.GroupSettingsSnapshot
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.CreateGroupInviteLinkRequest
import com.redcode.im.androidapp.data.rooms.GroupInviteJoinResultKind
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkEndpoints
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkStatus
import com.redcode.im.androidapp.data.rooms.HttpGroupInviteLinkRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.NetworkFailure
import java.io.IOException
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/**
 * 群组 v4 页面依赖的 ViewModel 方法在失败路径上的行为：每个写操作失败都给出提示并解除提交锁，
 * 页面不会卡在“提交中”；邀请链接 HTTP 仓库按契约拼路径、省略不限字段、带登录令牌。
 */
@OptIn(ExperimentalCoroutinesApi::class)
class V4GroupsFailurePathsTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val room = RoomInfo(id = "room-1", name = "Grupo", ownerId = "owner")
    private val member = RoomMember("u1", "u1", nickname = "Uno")

    /** 只有读取群资料成功，其余接口一律失败。 */
    private class FailingRooms(private val room: RoomInfo) : RoomRepository {
        val error = IOException("offline")
        override val rooms = MutableStateFlow(listOf(room))

        override fun members(roomId: String): Flow<List<RoomMember>> = flowOf(listOf(RoomMember("owner", "o"), RoomMember("u1", "u1")))

        override fun settings(roomId: String): Flow<GroupSettingsSnapshot?> = flowOf(GroupSettingsSnapshot(GroupSettingsInfo(roomId = roomId)))

        override suspend fun refreshRooms() = throw error

        override suspend fun createGroup(name: String, description: String?, memberIds: List<String>): RoomInfo = throw error

        override suspend fun getRoom(roomId: String): RoomInfo = room

        override suspend fun updateRoom(roomId: String, name: String?, description: String?): RoomInfo = throw error

        override suspend fun dissolveRoom(roomId: String) = throw error

        override suspend fun leaveRoom(roomId: String) = throw error

        override suspend fun refreshMembers(roomId: String): List<RoomMember> = throw error

        override suspend fun removeMember(roomId: String, userId: String) = throw error

        override suspend fun fetchGroupSettings(roomId: String): GroupSettingsSnapshot = throw error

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
        ): GroupSettingsSnapshot = throw error

        override suspend fun updateGlobalMute(roomId: String, enabled: Boolean, reason: String?, durationMinutes: Int?): GroupSettingsSnapshot = throw error

        override suspend fun updateNotificationSettings(roomId: String, notificationSettings: Int) = throw error

        override suspend fun setRoomPinned(roomId: String, pinned: Boolean) = throw error

        override suspend fun listAdmins(roomId: String): List<GroupAdmin> = throw error

        override suspend fun appointAdmin(roomId: String, userId: String): GroupAdmin = throw error

        override suspend fun removeAdmin(roomId: String, adminId: String) = throw error

        override suspend fun listMutes(roomId: String): List<GroupMute> = throw error

        override suspend fun muteUser(roomId: String, userId: String, reason: String?, muteDurationHours: Int?): GroupMute = throw error

        override suspend fun unmuteUser(roomId: String, userId: String) = throw error

        override suspend fun listRules(roomId: String): List<GroupRule> = throw error

        override suspend fun createRule(roomId: String, title: String, content: String): GroupRule = throw error

        override suspend fun updateRule(roomId: String, ruleId: String, title: String?, content: String?, isActive: Boolean?, orderIndex: Int?): GroupRule = throw error

        override suspend fun deleteRule(roomId: String, ruleId: String) = throw error

        override suspend fun listJoinRequests(roomId: String): List<GroupJoinRequest> = throw error

        override suspend fun createJoinRequest(roomId: String, message: String?): GroupJoinRequest = throw error

        override suspend fun fetchJoinStatus(roomId: String): GroupJoinStatus = throw error

        override suspend fun joinGroup(roomId: String) = throw error

        override suspend fun reviewJoinRequest(roomId: String, requestId: String, status: String, reviewMessage: String?): GroupJoinRequest = throw error

        override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?) = throw error

        override suspend fun refreshGroupDirectory(): List<RoomInfo> = throw error

        override suspend fun listReceivedInvitations(status: String?): List<GroupInvitation> = throw error

        override suspend fun submitInvitations(roomId: String, userIds: List<String>, message: String?) = throw error

        override suspend fun listInviteApprovals(roomId: String, status: String): List<GroupInviteApproval> = throw error

        override suspend fun approveInviteApproval(roomId: String, approvalId: String) = throw error

        override suspend fun rejectInviteApproval(roomId: String, approvalId: String, reason: String?) = throw error

        override suspend fun respondToInvitation(roomId: String, invitationId: String, accepted: Boolean) = throw error

        override suspend fun fetchAnnouncement(roomId: String): GroupAnnouncement = throw error

        override suspend fun updateAnnouncement(roomId: String, content: String): GroupAnnouncement = throw error

        override suspend fun deleteAnnouncement(roomId: String) = throw error

        override suspend fun uploadRoomAvatar(roomId: String, file: AttachmentUploadPayload): RoomInfo = throw error

        override suspend fun setDirectoryFavorite(roomId: String, favorited: Boolean): Boolean = throw error

        override suspend fun transferOwner(roomId: String, newOwnerId: String): RoomInfo = throw error
    }

    @Test
    fun everyGroupMutation_reportsErrorAndReleasesSubmitLock() =
        runTest {
            val vm = GroupManagementViewModel(FailingRooms(room), InMemoryContactsRepository())
            val collect = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
            advanceUntilIdle()
            assertNotNull(vm.uiState.value.errorMessage)
            vm.selectRoom(room)
            advanceUntilIdle()
            assertNotNull(vm.uiState.value.sectionErrors["details"])
            vm.retrySelectedRoom()
            advanceUntilIdle()

            val actions: List<Pair<String, () -> Unit>> =
                listOf(
                    "rename" to { vm.onEditNameChange("Nuevo"); vm.updateSelectedRoom() },
                    "remove" to { vm.removeMember(member) },
                    "removeMany" to { vm.removeMembers(listOf(member, member)) },
                    "joinApproval" to { vm.toggleJoinApproval() },
                    "permissions" to { vm.updatePermissions("owner", canInvite = true) },
                    "globalMute" to { vm.toggleGlobalMute() },
                    "appoint" to { vm.appointAdmin(member) },
                    "mute" to { vm.muteMemberFor(member, 24) },
                    "unmute" to { vm.unmuteUser("u1") },
                    "transfer" to { vm.transferOwnerTo("u1") },
                    "leave" to { vm.leaveSelectedRoom() },
                    "dissolve" to { vm.dissolveSelectedRoom() },
                    "announcement" to { vm.onAnnouncementDraftChange("Hola"); vm.saveAnnouncement() },
                    "deleteAnnouncement" to { vm.deleteAnnouncement() },
                    "rule" to { vm.onRuleTitleChange("T"); vm.onRuleContentChange("C"); vm.createRule() },
                    "invite" to { vm.toggleInviteMember("u9"); vm.onInviteMessageChange("hola"); vm.createInvitations() },
                    "avatar" to { vm.uploadRoomAvatar("room-1", AttachmentUploadPayload(byteArrayOf(1), "a.png", "image/png", 1)) {} },
                )
            actions.forEach { (name, action) ->
                vm.clearFeedback()
                action()
                advanceUntilIdle()
                assertNotNull(name, vm.uiState.value.errorMessage)
                assertFalse(name, vm.uiState.value.isSubmitting)
                assertFalse(name, vm.uiState.value.isUploadingAvatar)
            }
            // 不改提交锁的操作：失败只给提示。
            vm.setRoomPinned(true)
            vm.setRoomMuted(true)
            vm.toggleDirectoryFavorite("room-1")
            vm.refreshJoinRequests()
            vm.refreshInviteApprovals()
            vm.loadMoreLogs()
            advanceUntilIdle()
            assertNotNull(vm.uiState.value.errorMessage)

            // 规则、邀请审批、收到的群邀请：失败给提示并解锁。
            val rule = GroupRule(id = "r1", roomId = "room-1", title = "T", content = "C", creatorId = "owner")
            val approval = GroupInviteApproval(id = "a1", roomId = "room-1", inviterId = "u1", inviterName = "Uno", inviteeId = "u9", inviteeName = "Nueve")
            val invitation = GroupInvitation(id = "i1", roomId = "room-1", inviterId = "u1", inviteeId = "me")
            listOf<() -> Unit>(
                { vm.editRule(rule); vm.cancelRuleEdit(); vm.setRuleActive(rule, false) },
                { vm.deleteRule(rule) },
                { vm.moveRule(rule, 1) },
                { vm.reviewInviteApproval(approval, approve = true) },
                { vm.reviewInviteApproval(approval, approve = false, reason = " no ") },
                { vm.reviewJoinRequest(GroupJoinRequest("j1", "room-1", "u9"), accepted = true) },
                { vm.respondInvitation(invitation, accepted = true) },
            ).forEach { action ->
                vm.clearFeedback()
                action()
                advanceUntilIdle()
                assertFalse(vm.uiState.value.isSubmitting)
            }
            vm.onMemberSearchChange("uno")
            vm.onTransferTargetChange("u1")
            vm.openRoomSettings("room-1")
            advanceUntilIdle()
            assertEquals("room-1", vm.uiState.value.selectedRoom?.id)
            vm.onJoinGroupIdChange("no-es-uuid")
            vm.onJoinMessageChange("hola")
            vm.submitJoinRequest()
            vm.joinApprovedGroup()
            vm.refreshJoinStatus()
            advanceUntilIdle()
            assertNotNull(vm.uiState.value.join.error)

            // 建群失败。
            vm.resetCreateDraft()
            vm.onGroupNameChange("Nuevo grupo")
            vm.toggleCreateMember("u2")
            vm.createGroup()
            advanceUntilIdle()
            assertNotNull(vm.uiState.value.errorMessage)
            assertFalse(vm.uiState.value.isSubmitting)

            // 按群 ID 加群失败。
            vm.onJoinGroupIdChange("2b6e0a0c-6b3e-4d77-9c1f-4f0a9f1d2e3a")
            vm.refreshJoinStatus()
            advanceUntilIdle()
            assertNotNull(vm.uiState.value.join.error)
            vm.loadGroupOwners(listOf("room-1"))
            advanceUntilIdle()
            assertEquals(mapOf("room-1" to "owner"), vm.groupOwners.value)
            collect.cancel()
        }

    @Test
    fun interfaceDefaults_areSafeNoOps() =
        runTest {
            val repo =
                object : RoomRepository {
                    override val rooms = MutableStateFlow(emptyList<RoomInfo>())

                    override suspend fun createGroup(name: String, description: String?, memberIds: List<String>) = RoomInfo("n", name)

                    override suspend fun getRoom(roomId: String): RoomInfo? = null

                    override suspend fun updateRoom(roomId: String, name: String?, description: String?) = RoomInfo(roomId, name.orEmpty())

                    override suspend fun dissolveRoom(roomId: String) = Unit

                    override suspend fun leaveRoom(roomId: String) = Unit
                }
            repo.refreshRooms()
            assertTrue(repo.refreshMembers("r").isEmpty())
            assertEquals(listOf("a"), repo.addMembers("r", listOf("a")).skippedUserIds)
            repo.removeMember("r", "a")
            assertNull(repo.fetchGroupSettings("r"))
            assertNull(repo.updateGroupSettings("r", joinApprovalRequired = true))
            assertNull(repo.updateGlobalMute("r", true))
            repo.updateNotificationSettings("r", 2)
            repo.setRoomPinned("r", true)
            assertTrue(repo.listAdmins("r").isEmpty())
            assertNull(repo.appointAdmin("r", "a"))
            repo.removeAdmin("r", "a")
            assertTrue(repo.listMutes("r").isEmpty())
            assertNull(repo.muteUser("r", "a"))
            repo.unmuteUser("r", "a")
            assertTrue(repo.listRules("r").isEmpty())
            assertNull(repo.createRule("r", "t", "c"))
            assertNull(repo.updateRule("r", "x"))
            repo.deleteRule("r", "x")
            assertTrue(repo.listJoinRequests("r").isEmpty())
            assertNull(repo.createJoinRequest("r"))
            assertNull(repo.reviewJoinRequest("r", "j", "approved"))
            assertTrue(repo.listOperationLogs("r").isEmpty())
            assertTrue(repo.refreshGroupDirectory().isEmpty())
            assertTrue(repo.listReceivedInvitations().isEmpty())
            assertTrue(repo.createInvitations("r", listOf("a")).isEmpty())
            repo.submitInvitations("r", listOf("a"))
            assertTrue(repo.listInviteApprovals("r").isEmpty())
            repo.approveInviteApproval("r", "x")
            repo.rejectInviteApproval("r", "x")
            repo.respondToInvitation("r", "i", true)
            assertNull(repo.fetchAnnouncement("r"))
            repo.deleteAnnouncement("r")
            assertFalse(repo.setDirectoryFavorite("r", true))
            repo.clearLocalState()
            listOf<suspend () -> Unit>(
                { repo.fetchJoinStatus("r") },
                { repo.listOperationLogsPage("r", cursor = "c") },
                { repo.joinGroup("r") },
                { repo.updateAnnouncement("r", "c") },
                { repo.uploadRoomAvatar("r", AttachmentUploadPayload(byteArrayOf(1), "a", "image/png", 1)) },
                { repo.transferOwner("r", "u") },
            ).forEach { call -> assertTrue(runCatching { call() }.isFailure) }
        }

    // region HTTP 仓库

    private class RecordingTransport(private val responses: ArrayDeque<HttpResponse>) : HttpTransport {
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }

    private val code = "Qm3n0b2tV1x7Yc9KpL4s_w"
    private val linkJson = """{"id":"l1","room_id":"room-1","code":"$code","used_count":0,"require_review":false,"status":"active"}"""

    @Test
    fun httpRepository_followsContractAndUsesSessionToken() =
        runTest {
            val transport =
                RecordingTransport(
                    ArrayDeque(
                        listOf(
                            HttpResponse(200, """{"links":[$linkJson],"max_active_links":20}"""),
                            HttpResponse(200, linkJson),
                            HttpResponse(200, """{"revoked":$linkJson,"link":$linkJson}"""),
                            HttpResponse(200, linkJson),
                            HttpResponse(200, """{"code":"$code","status":"full","require_review":true,"room":{"id":"room-1","name":"G","member_count":"5"},"is_member":false,"is_banned":false,"pending_review":false}"""),
                            HttpResponse(200, """{"result":"joined","room_id":"room-1"}"""),
                            HttpResponse(410, """{"code":41003,"message":"x"}"""),
                        ),
                    ),
                )
            val client = APIClient(RedCodeEnvironment("http://127.0.0.1:8010/", "ws://127.0.0.1:8010/ws"), transport = transport)
            val session = MutableStateFlow<AuthSession?>(AuthSession(AuthUser("me", "me", "Yo"), TokenPair("tok-1", "r")))
            val repo = HttpGroupInviteLinkRepository(client, session)

            assertEquals(1, repo.list("room-1").links.size)
            assertEquals("l1", repo.create("room-1", CreateGroupInviteLinkRequest(maxUses = 5)).id)
            assertEquals("l1", repo.reset("room-1", "l1").link.id)
            repo.delete("room-1", "l1")
            val preview = repo.preview(code)
            assertEquals(GroupInviteLinkStatus.Full, preview.status)
            assertEquals(5, preview.room?.memberCount)
            assertEquals(GroupInviteJoinResultKind.Joined, repo.join(code).result)
            val failure = runCatching { repo.join(code) }.exceptionOrNull() as NetworkFailure
            assertEquals(41003, failure.code)
            assertEquals(V4InviteJoinError.Revoked, V4InviteJoinError.classify(failure))

            val paths = transport.requests.map { it.method to it.url.removePrefix("http://127.0.0.1:8010") }
            assertEquals(
                listOf(
                    HTTPMethod.GET to "/rooms/room-1/invite-links",
                    HTTPMethod.POST to "/rooms/room-1/invite-links",
                    HTTPMethod.POST to "/rooms/room-1/invite-links/l1/reset",
                    HTTPMethod.DELETE to "/rooms/room-1/invite-links/l1",
                    HTTPMethod.GET to "/invite-links/$code",
                    HTTPMethod.POST to "/invite-links/$code/join",
                    HTTPMethod.POST to "/invite-links/$code/join",
                ),
                paths,
            )
            assertEquals("""{"max_uses":5,"require_review":false}""", transport.requests[1].body)
            assertTrue(transport.requests.all { it.headers["Authorization"] == "Bearer tok-1" })
            assertEquals(GroupInviteLinkEndpoints.preview(code).path, "/invite-links/$code")

            session.value = null
            assertEquals(401, (runCatching { repo.list("room-1") }.exceptionOrNull() as NetworkFailure).statusCode)
        }

    // endregion
}
