package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.GroupInvitation
import com.redcode.im.androidapp.core.model.GroupInvitationStatus
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class GroupManagementViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun createsSelectsAndUpdatesGroup() =
        runTest {
            val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onGroupNameChange("Android Group")
            viewModel.onGroupDescriptionChange("desc")
            viewModel.toggleCreateMember("user-alice")
            viewModel.createGroup()
            advanceUntilIdle()

            val created = viewModel.uiState.value.selectedRoom
            assertNotNull(created)
            assertEquals("Android Group", created?.name)
            assertEquals(2, viewModel.uiState.value.members.size)

            viewModel.onEditNameChange("Renamed")
            viewModel.onEditDescriptionChange("updated")
            viewModel.updateSelectedRoom()
            advanceUntilIdle()

            assertEquals("Renamed", viewModel.uiState.value.selectedRoom?.name)
            collectJob.cancel()
        }

    @Test
    fun createGroupValidatesNameAndMembers() =
        runTest {
            val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.createGroup()
            advanceUntilIdle()
            assertEquals("请先输入群聊名称", viewModel.uiState.value.errorMessage)

            viewModel.onGroupNameChange("Group")
            viewModel.createGroup()
            advanceUntilIdle()
            assertEquals("至少选择 1 位好友", viewModel.uiState.value.errorMessage)
            collectJob.cancel()
        }

    @Test
    fun createGroupInvokesCallbackAndClearsDraft() =
        runTest {
            val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            var created: RoomInfo? = null
            viewModel.onGroupNameChange("Callback Group")
            viewModel.toggleCreateMember("user-alice")
            viewModel.onCreateMemberSearchChange("alice")
            viewModel.createGroup { room -> created = room }
            advanceUntilIdle()

            assertNotNull(created)
            assertEquals("Callback Group", created?.name)
            assertEquals("", viewModel.uiState.value.groupName)
            assertEquals(emptySet<String>(), viewModel.uiState.value.selectedMemberIds)
            assertEquals("", viewModel.uiState.value.createMemberSearch)
            collectJob.cancel()
        }

    @Test
    fun createMemberSearchFiltersContacts() =
        runTest {
            val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onCreateMemberSearchChange("alice")
            advanceUntilIdle()
            assertEquals(listOf("user-alice"), viewModel.uiState.value.createMemberContacts.map { it.userId })

            viewModel.onCreateMemberSearchChange("")
            advanceUntilIdle()
            assertTrue(viewModel.uiState.value.createMemberContacts.size >= 2)
            collectJob.cancel()
        }

    @Test
    fun managesSettingsRulesAndMembers() =
        runTest {
            val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            viewModel.onGroupNameChange("Managed")
            viewModel.toggleCreateMember("user-alice")
            viewModel.createGroup()
            advanceUntilIdle()

            viewModel.toggleJoinApproval()
            viewModel.toggleGlobalMute()
            viewModel.onRuleTitleChange("Rule")
            viewModel.onRuleContentChange("Content")
            viewModel.createRule()
            viewModel.toggleCreateMember("user-bob")
            viewModel.addSelectedContactsToRoom()
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertEquals(true, state.settings?.settings?.joinApprovalRequired)
            assertEquals(true, state.settings?.settings?.globalMuteEnabled)
            assertEquals("Rule", state.rules.single().title)
            assertEquals(true, state.members.any { it.userId == "user-bob" })
            assertEquals(true, state.logs.isNotEmpty())
            collectJob.cancel()
        }

    @Test
    fun directoryFavoriteInvitationsAndTransferOwner() =
        runTest {
            val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            viewModel.onGroupNameChange("Launch")
            viewModel.toggleCreateMember("user-alice")
            viewModel.createGroup()
            advanceUntilIdle()

            val room = viewModel.uiState.value.selectedRoom!!
            viewModel.toggleDirectoryFavorite(room.id)
            advanceUntilIdle()
            assertEquals(true, viewModel.uiState.value.directoryEntries.first { it.id == room.id }.isFavorited)

            viewModel.onTransferTargetChange("user-alice")
            viewModel.transferOwner()
            advanceUntilIdle()
            assertEquals("user-alice", viewModel.uiState.value.selectedRoom?.ownerId)

            viewModel.toggleInviteMember("user-bob")
            viewModel.onInviteMessageChange("一起联调")
            viewModel.createInvitations()
            advanceUntilIdle()
            assertEquals(1, viewModel.uiState.value.invitations.size)
            assertEquals("user-bob", viewModel.uiState.value.invitations.single().inviteeId)
            assertEquals("", viewModel.uiState.value.inviteMessage)

            val invitation = viewModel.uiState.value.invitations.single()
            viewModel.respondInvitation(invitation, true)
            advanceUntilIdle()
            assertEquals(
                GroupInvitationStatus.Accepted,
                viewModel.uiState.value.invitations.single().status,
            )
            collectJob.cancel()
        }

    @Test
    fun announcementPublishDeleteAndDraftLimit() =
        runTest {
            val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            viewModel.onGroupNameChange("Announce")
            viewModel.toggleCreateMember("user-alice")
            viewModel.createGroup()
            advanceUntilIdle()

            viewModel.onAnnouncementDraftChange("A".repeat(600))
            assertEquals(500, viewModel.uiState.value.announcementDraft.length)
            viewModel.saveAnnouncement()
            advanceUntilIdle()
            assertEquals("A".repeat(500), viewModel.uiState.value.announcement?.content)
            assertEquals("群公告已发布", viewModel.uiState.value.infoMessage)

            viewModel.deleteAnnouncement()
            advanceUntilIdle()
            assertEquals(null, viewModel.uiState.value.announcement)
            assertEquals("群公告已删除", viewModel.uiState.value.infoMessage)
            collectJob.cancel()
        }

    @Test
    fun avatarUploadUpdatesSelectedRoom() =
        runTest {
            val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            viewModel.onGroupNameChange("Avatar")
            viewModel.toggleCreateMember("user-alice")
            viewModel.createGroup()
            advanceUntilIdle()
            val room = viewModel.uiState.value.selectedRoom!!

            viewModel.uploadRoomAvatar(
                roomId = room.id,
                file =
                    AttachmentUploadPayload(
                        bytes = "avatar".encodeToByteArray(),
                        fileName = "group.png",
                        mime = "image/png",
                    ),
                onUpdated = {},
            )
            advanceUntilIdle()

            assertEquals("room_avatars/${room.id}/group.png", viewModel.uiState.value.selectedRoom?.avatarObjectKey)
            assertEquals("群头像已更新", viewModel.uiState.value.infoMessage)
            collectJob.cancel()
        }

    @Test
    fun invitationFailureKeepsSelectionAndMessage() =
        runTest {
            val viewModel = GroupManagementViewModel(FailingInvitationRoomRepository(), InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            viewModel.onGroupNameChange("Fail")
            viewModel.toggleCreateMember("user-alice")
            viewModel.createGroup()
            advanceUntilIdle()

            viewModel.toggleInviteMember("user-bob")
            viewModel.onInviteMessageChange("保留草稿")
            viewModel.createInvitations()
            advanceUntilIdle()

            assertEquals("创建群邀请失败", viewModel.uiState.value.errorMessage)
            assertEquals(setOf("user-bob"), viewModel.uiState.value.inviteSelection)
            assertEquals("保留草稿", viewModel.uiState.value.inviteMessage)
            assertEquals(false, viewModel.uiState.value.isSubmitting)
            collectJob.cancel()
        }

    private class FailingInvitationRoomRepository : RoomRepository {
        private val delegate = InMemoryRoomRepository()

        override val rooms: Flow<List<RoomInfo>> = delegate.rooms

        override fun members(roomId: String): Flow<List<RoomMember>> = delegate.members(roomId)

        override suspend fun refreshRooms() = delegate.refreshRooms()

        override suspend fun createGroup(name: String, description: String?, memberIds: List<String>): RoomInfo =
            delegate.createGroup(name, description, memberIds)

        override suspend fun getRoom(roomId: String): RoomInfo? = delegate.getRoom(roomId)

        override suspend fun updateRoom(roomId: String, name: String?, description: String?): RoomInfo =
            delegate.updateRoom(roomId, name, description)

        override suspend fun dissolveRoom(roomId: String) = delegate.dissolveRoom(roomId)

        override suspend fun leaveRoom(roomId: String) = delegate.leaveRoom(roomId)

        override suspend fun createInvitations(
            roomId: String,
            userIds: List<String>,
            message: String?,
        ): List<GroupInvitation> =
            throw IllegalStateException("创建群邀请失败")
    }

    @Test
    fun removeMembersRemovesAllSelectedInOneSubmission() =
        runTest {
            val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            viewModel.onGroupNameChange("Batch")
            viewModel.toggleCreateMember("user-alice")
            viewModel.toggleCreateMember("user-bob")
            viewModel.createGroup()
            advanceUntilIdle()
            val before = viewModel.uiState.value.members
            assertTrue(before.any { it.userId == "user-alice" } && before.any { it.userId == "user-bob" })

            viewModel.removeMembers(before.filter { it.userId == "user-alice" || it.userId == "user-bob" })
            advanceUntilIdle()

            val after = viewModel.uiState.value
            assertTrue(after.members.none { it.userId == "user-alice" || it.userId == "user-bob" })
            assertEquals(false, after.isSubmitting)
            assertEquals(null, after.errorMessage)
            collectJob.cancel()
        }

    @Test
    fun removeMembersWithEmptySelectionSendsNothing() =
        runTest {
            val base = InMemoryRoomRepository()
            var calls = 0
            val repository = object : RoomRepository by base {
                override suspend fun removeMember(roomId: String, userId: String) {
                    calls++
                    base.removeMember(roomId, userId)
                }
            }
            val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            viewModel.selectRoom(base.createGroup("Empty", "", listOf("user-alice")))
            advanceUntilIdle()

            viewModel.removeMembers(emptyList())
            advanceUntilIdle()

            assertEquals(0, calls)
            assertEquals(false, viewModel.uiState.value.isSubmitting)
            collectJob.cancel()
        }

    @Test
    fun removeMembersStopsAtFirstFailureAndReportsError() =
        runTest {
            val base = InMemoryRoomRepository()
            val removed = mutableListOf<String>()
            val repository = object : RoomRepository by base {
                override suspend fun removeMember(roomId: String, userId: String) {
                    if (userId == "user-bob") error("无权限移除")
                    removed += userId
                    base.removeMember(roomId, userId)
                }
            }
            val room = base.createGroup("Partial", "", listOf("user-alice", "user-bob", "user-carol"))
            val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            viewModel.selectRoom(room)
            advanceUntilIdle()

            viewModel.removeMembers(
                listOf(RoomMember("user-alice", "Alice"), RoomMember("user-bob", "Bob"), RoomMember("user-carol", "Carol")),
            )
            advanceUntilIdle()

            assertEquals(listOf("user-alice"), removed)
            assertEquals("无权限移除", viewModel.uiState.value.errorMessage)
            assertEquals(false, viewModel.uiState.value.isSubmitting)
            collectJob.cancel()
        }

    @Test
    fun removeMembersWithBanBansMembersAndRemovesAdmins() =
        runTest {
            val base = InMemoryRoomRepository()
            val banned = mutableListOf<String>()
            val removed = mutableListOf<String>()
            val repository = object : RoomRepository by base {
                override suspend fun banMember(roomId: String, userId: String, reason: String?, durationDays: Int?) {
                    banned += userId
                    base.banMember(roomId, userId, reason, durationDays)
                }

                override suspend fun removeMember(roomId: String, userId: String) {
                    removed += userId
                    base.removeMember(roomId, userId)
                }
            }
            val room = base.createGroup("BatchBan", "", listOf("user-alice", "user-bob"))
            val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            viewModel.selectRoom(room)
            advanceUntilIdle()

            viewModel.removeMembers(
                listOf(
                    RoomMember("user-alice", "Alice", role = "member"),
                    RoomMember("user-bob", "Bob", role = "admin"),
                ),
                ban = true,
            )
            advanceUntilIdle()

            assertEquals(listOf("user-alice"), banned)
            assertEquals(listOf("user-bob"), removed)
            assertEquals(null, viewModel.uiState.value.errorMessage)
            assertEquals(false, viewModel.uiState.value.isSubmitting)
            collectJob.cancel()
        }

    @Test
    fun addSelectedContactsShowsReaddedNoticeWhenPresent() =
        runTest {
            val base = InMemoryRoomRepository()
            val repository = object : RoomRepository by base {
                override suspend fun addMembers(roomId: String, userIds: List<String>): com.redcode.im.androidapp.core.model.AddMembersResult =
                    com.redcode.im.androidapp.core.model.AddMembersResult(
                        addedUserIds = listOf("user-alice"),
                        readdedUserIds = listOf("user-alice"),
                    )
            }
            val room = base.createGroup("Readd", "", listOf("user-bob"))
            val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            viewModel.selectRoom(room)
            viewModel.toggleCreateMember("user-alice")
            advanceUntilIdle()

            viewModel.addSelectedContactsToRoom()
            advanceUntilIdle()

            assertTrue(viewModel.uiState.value.infoMessage?.contains("其中 1 人曾被移出") == true)
            collectJob.cancel()
        }

    @Test
    fun banMemberRemovesFromListAndShowsInfo() =
        runTest {
            val base = InMemoryRoomRepository()
            val banned = mutableListOf<String>()
            val repository = object : RoomRepository by base {
                override suspend fun banMember(roomId: String, userId: String, reason: String?, durationDays: Int?) {
                    banned += userId
                    base.banMember(roomId, userId, reason, durationDays)
                }
            }
            val room = base.createGroup("Ban", "", listOf("user-alice", "user-bob"))
            val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            viewModel.selectRoom(room)
            advanceUntilIdle()

            viewModel.banMember(RoomMember("user-alice", "alice"))
            advanceUntilIdle()

            assertEquals(listOf("user-alice"), banned)
            val state = viewModel.uiState.value
            assertTrue(state.members.none { it.userId == "user-alice" })
            assertTrue(state.members.any { it.userId == "user-bob" })
            assertNotNull(state.infoMessage)
            assertEquals(null, state.errorMessage)
            assertEquals(false, state.isSubmitting)
            collectJob.cancel()
        }

    @Test
    fun banMemberFailureShowsReasonAndKeepsMember() =
        runTest {
            val base = InMemoryRoomRepository()
            val repository = object : RoomRepository by base {
                override suspend fun banMember(roomId: String, userId: String, reason: String?, durationDays: Int?) {
                    error("不能封禁群主或管理员")
                }
            }
            val room = base.createGroup("BanFail", "", listOf("user-alice"))
            val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            viewModel.selectRoom(room)
            advanceUntilIdle()

            viewModel.banMember(RoomMember("user-alice", "alice"))
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertEquals("不能封禁群主或管理员", state.errorMessage)
            assertEquals(null, state.infoMessage)
            assertTrue(state.members.any { it.userId == "user-alice" })
            assertEquals(false, state.isSubmitting)
            collectJob.cancel()
        }
}
