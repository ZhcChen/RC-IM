package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.GroupSettingsInfo
import com.redcode.im.androidapp.core.model.GroupSettingsSnapshot
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.rooms.BackendGroupSettings
import com.redcode.im.androidapp.data.rooms.GroupSettingsResponse
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.data.rooms.UpdateGroupSettingsRequest
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.chat.canPinMessages
import com.redcode.im.androidapp.feature.chat.isPinPermissionDenied
import com.redcode.im.androidapp.network.NetworkFailure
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
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class MessagePinPermissionTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val json = Json { ignoreUnknownKeys = true }

    @Test
    fun permissionMatrix_groupRolesAndSwitch() {
        for (memberCanPin in listOf(false, true)) {
            assertTrue(canPinMessages(GroupMemberRole.Owner, ChatRoomType.Group, memberCanPin))
            assertTrue(canPinMessages(GroupMemberRole.Admin, ChatRoomType.Group, memberCanPin))
        }
        assertFalse(canPinMessages(GroupMemberRole.Member, ChatRoomType.Group, memberCanPin = false))
        assertTrue(canPinMessages(GroupMemberRole.Member, ChatRoomType.Group, memberCanPin = true))
    }

    @Test
    fun permissionMatrix_directAndFavoriteAlwaysAllowed() {
        for (role in GroupMemberRole.values()) {
            for (memberCanPin in listOf(false, true)) {
                assertTrue(canPinMessages(role, ChatRoomType.Direct, memberCanPin))
                assertTrue(canPinMessages(role, ChatRoomType.Favorite, memberCanPin))
            }
        }
    }

    @Test
    fun roleParsing_unknownAndNullFallBackToMember() {
        assertEquals(GroupMemberRole.Owner, GroupMemberRole.fromWire("owner"))
        assertEquals(GroupMemberRole.Admin, GroupMemberRole.fromWire("ADMIN"))
        assertEquals(GroupMemberRole.Member, GroupMemberRole.fromWire("member"))
        assertEquals(GroupMemberRole.Member, GroupMemberRole.fromWire("whatever"))
        assertEquals(GroupMemberRole.Member, GroupMemberRole.fromWire(null))
    }

    @Test
    fun permissionDenied_detectedFromHttp403OrBusinessCode() {
        assertTrue(NetworkFailure(statusCode = 403, message = "无权限").isPinPermissionDenied())
        assertTrue(RuntimeException("wrapper", NetworkFailure(statusCode = 403, message = "x")).isPinPermissionDenied())
        assertTrue(RuntimeException("40301 仅群主和管理员可置顶").isPinPermissionDenied())
        assertFalse(NetworkFailure(statusCode = 500, message = "boom").isPinPermissionDenied())
        assertFalse(RuntimeException("置顶失败").isPinPermissionDenied())
    }

    @Test
    fun settingsDto_parsesFieldAndDefaultsToFalseWhenMissing() {
        val withField =
            json.decodeFromString<GroupSettingsResponse>(
                """{"settings":{"room_id":"r1","member_can_pin_messages":true}}""",
            )
        assertTrue(withField.toDomain().settings.memberCanPinMessages)

        val legacy =
            json.decodeFromString<GroupSettingsResponse>(
                """{"settings":{"room_id":"r1","join_approval_required":true}}""",
            )
        assertFalse(legacy.toDomain().settings.memberCanPinMessages)
        assertTrue(legacy.toDomain().settings.joinApprovalRequired)
    }

    @Test
    fun updateRequest_encodesPinFieldOnlyWhenSet() {
        val encodeDefaults = Json { encodeDefaults = false }
        assertEquals("""{"member_can_pin_messages":true}""", encodeDefaults.encodeToString(UpdateGroupSettingsRequest(memberCanPinMessages = true)))
        assertEquals("{}", encodeDefaults.encodeToString(UpdateGroupSettingsRequest()))
    }

    @Test
    fun inMemoryRepository_updatesPinSwitch() =
        runTest {
            val repository = InMemoryRoomRepository()
            val room = repository.createGroup("g", memberIds = listOf("user-alice"))
            assertFalse(repository.fetchGroupSettings(room.id)!!.settings.memberCanPinMessages)
            val updated = repository.updateGroupSettings(room.id, memberCanPinMessages = true)
            assertTrue(updated!!.settings.memberCanPinMessages)
            // 其它字段更新不应重置该开关
            assertTrue(repository.updateGroupSettings(room.id, joinApprovalRequired = true)!!.settings.memberCanPinMessages)
        }

    @Test
    fun viewModel_exposesRoleAndSwitchForPermission() =
        runTest {
            val rooms = FakeRoomRepository(ownerId = "user-owner", memberRoles = mapOf("user-admin" to "admin", "user-bob" to "member"), memberCanPin = true)
            val owner = viewModel("user-owner", rooms)
            val admin = viewModel("user-admin", rooms)
            val member = viewModel("user-bob", rooms)
            val jobs = listOf(owner, admin, member).map { vm -> backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() } }
            advanceUntilIdle()

            assertEquals(GroupMemberRole.Owner, owner.uiState.value.myGroupRole)
            assertEquals(GroupMemberRole.Admin, admin.uiState.value.myGroupRole)
            assertEquals(GroupMemberRole.Member, member.uiState.value.myGroupRole)
            assertTrue(member.uiState.value.memberCanPinMessages)
            jobs.forEach { it.cancel() }
        }

    @Test
    fun viewModel_pin403ShowsLocalizedMessageAndClears() =
        runTest {
            val chat = ForbiddenPinChatRepository(InMemoryChatRepository())
            val viewModel = viewModel("user-bob", FakeRoomRepository("user-owner", mapOf("user-bob" to "member"), memberCanPin = false), chat)
            val job = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            val message = viewModel.uiState.value.messages.single()

            viewModel.toggleMessagePinned(message)
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertEquals(R.string.pin_permission_denied, state.errorMessageRes)
            assertTrue(state.errorMessage != null)
            assertFalse(state.messages.single().isPinned)

            viewModel.clearError()
            advanceUntilIdle()
            assertNull(viewModel.uiState.value.errorMessage)
            assertNull(viewModel.uiState.value.errorMessageRes)
            job.cancel()
        }

    @Test
    fun viewModel_otherPinFailureKeepsServerMessageWithoutLocalizedRes() =
        runTest {
            val chat = ForbiddenPinChatRepository(InMemoryChatRepository(), failure = NetworkFailure(statusCode = 400, message = "消息不存在"))
            val viewModel = viewModel("user-bob", FakeRoomRepository("user-owner", emptyMap(), memberCanPin = false), chat)
            val job = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.toggleMessagePinned(viewModel.uiState.value.messages.single())
            advanceUntilIdle()

            assertNull(viewModel.uiState.value.errorMessageRes)
            assertEquals("消息不存在", viewModel.uiState.value.errorMessage)
            job.cancel()
        }

    private fun viewModel(
        userId: String,
        rooms: RoomRepository,
        chat: ChatRepository = InMemoryChatRepository(),
    ) = ChatDetailViewModel(
        chatRepository = chat,
        roomId = "room-general",
        currentUserId = userId,
        currentUserName = userId,
        roomRepository = rooms,
    )

    private class ForbiddenPinChatRepository(
        private val delegate: InMemoryChatRepository,
        private val failure: Throwable = NetworkFailure(statusCode = 403, message = "仅群主和管理员可置顶消息"),
    ) : ChatRepository by delegate {
        override suspend fun setMessagePinned(roomId: String, messageId: String, pinned: Boolean): ChatMessage? = throw failure
    }

    private class FakeRoomRepository(
        private val ownerId: String,
        private val memberRoles: Map<String, String>,
        private val memberCanPin: Boolean,
    ) : RoomRepository by InMemoryRoomRepository() {
        private val room = RoomInfo(id = "room-general", name = "g", ownerId = ownerId)
        override val rooms: Flow<List<RoomInfo>> = flowOf(listOf(room))

        override fun members(roomId: String): Flow<List<RoomMember>> =
            flowOf(listOf(RoomMember(ownerId, ownerId, role = "owner")) + memberRoles.map { (id, role) -> RoomMember(id, id, role = role) })

        override fun settings(roomId: String): Flow<GroupSettingsSnapshot?> =
            flowOf(GroupSettingsSnapshot(GroupSettingsInfo(roomId = roomId, memberCanPinMessages = memberCanPin)))

        override suspend fun getRoom(roomId: String): RoomInfo? = room
    }
}
