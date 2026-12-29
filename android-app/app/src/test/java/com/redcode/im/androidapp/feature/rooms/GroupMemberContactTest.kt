package com.redcode.im.androidapp.feature.rooms

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.GroupAdmin
import com.redcode.im.androidapp.core.model.GroupSettingsInfo
import com.redcode.im.androidapp.core.model.GroupSettingsSnapshot
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.GroupSettingsResponse
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.data.rooms.UpdateGroupSettingsRequest
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.chat.groupViewerRole
import com.redcode.im.androidapp.feature.chat.mergeAdminRoles
import com.redcode.im.androidapp.persistence.GroupSettingsEntity
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class GroupMemberContactTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val json = Json { ignoreUnknownKeys = true }

    // ── 可点击判定真值表：viewer 角色 × target 角色 × 开关 × 是否本人 ──

    @Test
    fun canContact_fullTruthTable() {
        val roles = GroupMemberRole.values()
        for (viewer in roles) {
            for (target in roles) {
                for (switchOn in listOf(false, true)) {
                    for (isSelf in listOf(false, true)) {
                        val expected =
                            when {
                                isSelf -> false
                                viewer == GroupMemberRole.Owner || viewer == GroupMemberRole.Admin -> true
                                else -> switchOn && (target == GroupMemberRole.Owner || target == GroupMemberRole.Admin)
                            }
                        assertEquals(
                            "viewer=$viewer target=$target switch=$switchOn self=$isSelf",
                            expected,
                            canContactGroupMember(viewer, target, switchOn, isSelf),
                        )
                    }
                }
            }
        }
    }

    @Test
    fun canContact_keyCases() {
        // 普通成员：开关关闭时谁都不能点；开启后只能点群主/管理员，普通成员之间不行。
        assertFalse(canContactGroupMember(GroupMemberRole.Member, GroupMemberRole.Owner, memberCanContactAdmins = false, isSelf = false))
        assertTrue(canContactGroupMember(GroupMemberRole.Member, GroupMemberRole.Admin, memberCanContactAdmins = true, isSelf = false))
        assertFalse(canContactGroupMember(GroupMemberRole.Member, GroupMemberRole.Member, memberCanContactAdmins = true, isSelf = false))
        // 群主/管理员不受开关限制。
        assertTrue(canContactGroupMember(GroupMemberRole.Admin, GroupMemberRole.Member, memberCanContactAdmins = false, isSelf = false))
        // 点自己恒无反应。
        assertFalse(canContactGroupMember(GroupMemberRole.Owner, GroupMemberRole.Owner, memberCanContactAdmins = true, isSelf = true))
    }

    @Test
    fun resolve_appliesRolesRemarkAndMembership() {
        val members =
            listOf(
                RoomMember("u-owner", "owner_name", nickname = "Owner Nick", role = "member"), // 角色缺失时以 ownerId 兜底
                RoomMember("u-admin", "admin_name", nickname = null, role = "admin", avatarObjectKey = "avatars/a.png"),
                RoomMember("u-bob", "bob", nickname = "Bob", role = "member"),
                RoomMember("u-me", "me", role = "member"),
            )
        val friends = listOf(Contact(userId = "u-admin", accountName = "admin_name", displayName = "Boss", remark = "Boss"))

        fun resolve(target: String, viewer: GroupMemberRole, switchOn: Boolean) =
            resolveGroupMemberContact(target, "u-me", viewer, switchOn, members, ownerId = "u-owner", friends = friends)

        val owner = resolve("u-owner", GroupMemberRole.Member, switchOn = true)
        assertEquals(GroupMemberRole.Owner, owner?.role)
        assertEquals("Owner Nick", owner?.displayName)

        val admin = resolve("u-admin", GroupMemberRole.Member, switchOn = true)
        assertEquals(GroupMemberRole.Admin, admin?.role)
        assertEquals("Boss", admin?.displayName) // 好友备注优先
        assertEquals("avatars/a.png", admin?.avatarObjectKey)
        assertEquals("u-admin", admin?.toContact()?.userId)

        assertNull(resolve("u-bob", GroupMemberRole.Member, switchOn = true))
        assertNull(resolve("u-owner", GroupMemberRole.Member, switchOn = false))
        assertNull(resolve("u-me", GroupMemberRole.Owner, switchOn = true))
        assertNull(resolve("u-left", GroupMemberRole.Owner, switchOn = true)) // 不在成员列表（已退群等）
        assertNull(resolve("", GroupMemberRole.Owner, switchOn = true))
        assertEquals("bob", resolve("u-bob", GroupMemberRole.Admin, switchOn = false)?.username)
        assertEquals("Bob", resolve("u-bob", GroupMemberRole.Admin, switchOn = false)?.displayName)
    }

    @Test
    fun managementState_usesOwnerIdAndAdminListForViewerAndTarget() {
        val members =
            listOf(
                RoomMember("u-owner", "owner", role = "owner"),
                RoomMember("u-admin", "admin", role = "member"), // 仅在管理员列表中
                RoomMember("u-bob", "bob", role = "member"),
            )
        fun state(switchOn: Boolean) =
            GroupManagementUiState(
                selectedRoom = RoomInfo(id = "room-1", name = "g", ownerId = "u-owner"),
                members = members,
                admins = listOf(GroupAdmin(id = "a1", roomId = "room-1", adminId = "u-admin", appointedBy = "u-owner")),
                settings = GroupSettingsSnapshot(GroupSettingsInfo(roomId = "room-1", memberCanContactAdmins = switchOn)),
            )

        assertEquals(GroupMemberRole.Admin, state(true).memberContactTarget(members[1], "u-bob")?.role)
        assertNull(state(false).memberContactTarget(members[1], "u-bob"))
        assertNull(state(true).memberContactTarget(members[2], "u-bob"))
        // 管理员（仅在管理员列表）不受开关限制可联系普通成员。
        assertNotNull(state(false).memberContactTarget(members[2], "u-admin"))
        assertNull(GroupManagementUiState().memberContactTarget(members[0], "u-bob"))
    }

    // ── 设置解析默认值与往返 ──

    @Test
    fun settings_parseDefaultsToFalseOnLegacyServerAndReadsField() {
        val legacy = json.decodeFromString<GroupSettingsResponse>("""{"settings":{"room_id":"r1","join_approval_required":true}}""")
        assertFalse(legacy.toDomain().settings.memberCanContactAdmins)
        assertFalse(GroupSettingsInfo(roomId = "r1").memberCanContactAdmins)

        val withField = json.decodeFromString<GroupSettingsResponse>("""{"settings":{"room_id":"r1","member_can_contact_admins":true}}""")
        assertTrue(withField.toDomain().settings.memberCanContactAdmins)
    }

    @Test
    fun settings_updateRequestEncodesFieldOnlyWhenSet() {
        val encoder = Json { encodeDefaults = false }
        assertEquals("""{"member_can_contact_admins":true}""", encoder.encodeToString(UpdateGroupSettingsRequest(memberCanContactAdmins = true)))
        assertEquals("""{"member_can_contact_admins":false}""", encoder.encodeToString(UpdateGroupSettingsRequest(memberCanContactAdmins = false)))
        assertEquals("{}", encoder.encodeToString(UpdateGroupSettingsRequest()))
    }

    @Test
    fun settings_cacheEntityRoundTripsField() {
        for (value in listOf(false, true)) {
            val snapshot = GroupSettingsSnapshot(GroupSettingsInfo(roomId = "r1", memberCanContactAdmins = value))
            assertEquals(snapshot, GroupSettingsEntity.fromDomain(snapshot).toDomain())
        }
    }

    @Test
    fun inMemoryRepository_updatesSwitchWithoutResettingOnOtherUpdates() =
        runTest {
            val repository = InMemoryRoomRepository()
            val room = repository.createGroup("g", memberIds = listOf("user-alice"))
            assertFalse(repository.fetchGroupSettings(room.id)!!.settings.memberCanContactAdmins)
            assertTrue(repository.updateGroupSettings(room.id, memberCanContactAdmins = true)!!.settings.memberCanContactAdmins)
            assertTrue(repository.updateGroupSettings(room.id, joinApprovalRequired = true)!!.settings.memberCanContactAdmins)
            assertFalse(repository.updateGroupSettings(room.id, memberCanContactAdmins = false)!!.settings.memberCanContactAdmins)
        }

    // ── ViewModel 开关保存 ──

    @Test
    fun managementViewModel_ownerTogglesSwitchAndNonManagerIsIgnored() =
        runTest {
            val repository = RecordingRoomRepository()
            val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository())
            val job = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            viewModel.onGroupNameChange("Group")
            viewModel.toggleCreateMember("user-alice")
            viewModel.createGroup()
            advanceUntilIdle()
            val room = viewModel.uiState.value.selectedRoom!!
            assertFalse(viewModel.uiState.value.settings!!.settings.memberCanContactAdmins)

            // 普通成员：前端直接忽略，不发请求。
            viewModel.updatePermissions("user-alice", memberCanContactAdmins = true)
            advanceUntilIdle()
            assertTrue(repository.contactAdminsWrites.isEmpty())

            viewModel.updatePermissions(room.ownerId!!, memberCanContactAdmins = true)
            advanceUntilIdle()
            assertEquals(listOf<Boolean?>(true), repository.contactAdminsWrites)
            assertTrue(viewModel.uiState.value.settings!!.settings.memberCanContactAdmins)

            // 其它开关保存不带该字段（null），也不会把它重置。
            viewModel.updatePermissions(room.ownerId!!, canInvite = false)
            advanceUntilIdle()
            assertEquals(listOf<Boolean?>(true, null), repository.contactAdminsWrites)
            assertTrue(viewModel.uiState.value.settings!!.settings.memberCanContactAdmins)

            viewModel.updatePermissions(room.ownerId!!, memberCanContactAdmins = false)
            advanceUntilIdle()
            assertFalse(viewModel.uiState.value.settings!!.settings.memberCanContactAdmins)
            job.cancel()
        }

    @Test
    fun chatDetailViewModel_exposesSwitchAndMembersForSenderLookup() =
        runTest {
            val rooms = FakeRoomRepository(memberCanContactAdmins = true)
            val viewModel =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = "user-bob",
                    currentUserName = "user-bob",
                    roomRepository = rooms,
                )
            val job = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertTrue(state.memberCanContactAdmins)
            assertEquals(GroupMemberRole.Member, state.myGroupRole)
            assertEquals(setOf("user-owner", "user-admin", "user-bob", "user-carol"), state.groupMembers.map { it.userId }.toSet())
            fun target(id: String) =
                resolveGroupMemberContact(id, "user-bob", state.myGroupRole, state.memberCanContactAdmins, state.groupMembers, state.groupOwnerId)
            assertEquals(GroupMemberRole.Owner, target("user-owner")?.role)
            assertEquals(GroupMemberRole.Admin, target("user-admin")?.role)
            assertNull(target("user-carol"))
            assertNull(target("user-bob"))
            job.cancel()
        }

    @Test
    fun chatDetailViewModel_mergesAdminListIntoViewerRoleAndTargetRole() =
        runTest {
            // 成员列表里没有标出 admin（role=member），只有 /admins 列表里有：聊天页要与管理页一致。
            val rooms = AdminListOnlyRoomRepository()
            fun vm(me: String) =
                ChatDetailViewModel(
                    chatRepository = InMemoryChatRepository(),
                    roomId = "room-general",
                    currentUserId = me,
                    currentUserName = me,
                    roomRepository = rooms,
                )
            val adminVm = vm("user-admin")
            val bobVm = vm("user-bob")
            val jobs = listOf(adminVm, bobVm).map { v -> backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { v.uiState.collect() } }
            advanceUntilIdle()

            assertEquals(GroupMemberRole.Admin, adminVm.uiState.value.myGroupRole)
            assertEquals(GroupMemberRole.Member, bobVm.uiState.value.myGroupRole)
            val state = bobVm.uiState.value
            val target =
                resolveGroupMemberContact("user-admin", "user-bob", state.myGroupRole, state.memberCanContactAdmins, state.groupMembers, state.groupOwnerId)
            assertEquals(GroupMemberRole.Admin, target?.role)
            jobs.forEach { it.cancel() }
        }

    @Test
    fun mergeAdminRoles_onlyPromotesPlainMembers() {
        val members = listOf(RoomMember("o", "o", role = "owner"), RoomMember("a", "a", role = "member"), RoomMember("b", "b", role = "member"))
        val merged = mergeAdminRoles(members, setOf("o", "a"))
        assertEquals(listOf("owner", "admin", "member"), merged.map { it.role })
        assertEquals(GroupMemberRole.Admin, groupViewerRole("a", "o", setOf("a"), members))
        assertEquals(GroupMemberRole.Member, groupViewerRole("a", "o", emptySet(), members))
        assertEquals(GroupMemberRole.Owner, groupViewerRole("o", "o", setOf("o"), members))
    }

    private class AdminListOnlyRoomRepository : RoomRepository by InMemoryRoomRepository() {
        private val room = RoomInfo(id = "room-general", name = "g", ownerId = "user-owner")
        override val rooms: Flow<List<RoomInfo>> = flowOf(listOf(room))

        override fun members(roomId: String): Flow<List<RoomMember>> =
            flowOf(
                listOf(
                    RoomMember("user-owner", "owner", role = "owner"),
                    RoomMember("user-admin", "admin", role = "member"),
                    RoomMember("user-bob", "bob", role = "member"),
                ),
            )

        override fun settings(roomId: String): Flow<GroupSettingsSnapshot?> =
            flowOf(GroupSettingsSnapshot(GroupSettingsInfo(roomId = roomId, memberCanContactAdmins = true)))

        override suspend fun getRoom(roomId: String): RoomInfo? = room

        override suspend fun listAdmins(roomId: String): List<GroupAdmin> =
            listOf(GroupAdmin(id = "adm-row", roomId = roomId, adminId = "user-admin", appointedBy = "user-owner"))
    }

    private class RecordingRoomRepository(
        private val delegate: InMemoryRoomRepository = InMemoryRoomRepository(),
    ) : RoomRepository by delegate {
        val contactAdminsWrites = mutableListOf<Boolean?>()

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
        ): GroupSettingsSnapshot? {
            contactAdminsWrites += memberCanContactAdmins
            return delegate.updateGroupSettings(
                roomId, joinApprovalRequired, memberCanInvite, memberCanAddFriends, memberCanPinMessages,
                inviteRequiresApproval, memberCanCreatePolls, requireAdminToAddFriends, maxMembers, memberCanContactAdmins,
            )
        }
    }

    private class FakeRoomRepository(
        private val memberCanContactAdmins: Boolean,
    ) : RoomRepository by InMemoryRoomRepository() {
        private val room = RoomInfo(id = "room-general", name = "g", ownerId = "user-owner")
        override val rooms: Flow<List<RoomInfo>> = flowOf(listOf(room))

        override fun members(roomId: String): Flow<List<RoomMember>> =
            flowOf(
                listOf(
                    RoomMember("user-owner", "owner", role = "owner"),
                    RoomMember("user-admin", "admin", role = "admin"),
                    RoomMember("user-bob", "bob", role = "member"),
                    RoomMember("user-carol", "carol", role = "member"),
                ),
            )

        override fun settings(roomId: String): Flow<GroupSettingsSnapshot?> =
            flowOf(GroupSettingsSnapshot(GroupSettingsInfo(roomId = roomId, memberCanContactAdmins = memberCanContactAdmins)))

        override suspend fun getRoom(roomId: String): RoomInfo? = room
    }
}
