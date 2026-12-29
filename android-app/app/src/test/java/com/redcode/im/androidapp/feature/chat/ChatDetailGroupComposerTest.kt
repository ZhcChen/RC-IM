package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.GroupSettingsInfo
import com.redcode.im.androidapp.core.model.GroupSettingsSnapshot
import com.redcode.im.androidapp.core.model.MyMuteInfo
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.realtime.GroupRealtimeSignal
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test

/** 011 审查 #6（被移出群锁定的置位 / 解除 / 进入时校验）与 #8（限时禁言到点自动恢复输入栏）。 */
@OptIn(ExperimentalCoroutinesApi::class)
class ChatDetailGroupComposerTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private class FakeRooms : RoomRepository by InMemoryRoomRepository() {
        val roomsState = MutableStateFlow(listOf(RoomInfo(id = ROOM, name = "Grupo", ownerId = "owner")))
        val membersState = MutableStateFlow(listOf(RoomMember(userId = ME, username = "me"), RoomMember(userId = "owner", username = "o", role = "owner")))
        val settingsState = MutableStateFlow<GroupSettingsSnapshot?>(GroupSettingsSnapshot(GroupSettingsInfo(roomId = ROOM)))

        /** 服务端“我是否还在群里”：false 时 getRoom / refreshMembers 返回 403 / 40301。 */
        var serverMember = true
        var getRoomCalls = 0

        override val rooms: Flow<List<RoomInfo>> = roomsState

        override fun members(roomId: String): Flow<List<RoomMember>> = membersState

        override fun settings(roomId: String): Flow<GroupSettingsSnapshot?> = settingsState

        override suspend fun getRoom(roomId: String): RoomInfo? {
            getRoomCalls++
            if (!serverMember) throw NetworkFailure(statusCode = 403, message = "You are not a member of this room", code = 40301)
            return roomsState.value.firstOrNull { it.id == roomId } ?: RoomInfo(id = roomId, name = "Grupo", ownerId = "owner")
        }

        override suspend fun refreshMembers(roomId: String): List<RoomMember> = membersState.value

        override suspend fun fetchGroupSettings(roomId: String): GroupSettingsSnapshot? = settingsState.value
    }

    private fun TestScope.viewModel(
        rooms: FakeRooms,
        signals: MutableSharedFlow<GroupRealtimeSignal> = MutableSharedFlow(extraBufferCapacity = 8),
        clock: () -> Instant = { BASE.plusMillis(testScheduler.currentTime) },
    ): ChatDetailViewModel {
        val viewModel =
            ChatDetailViewModel(
                InMemoryChatRepository(),
                ROOM,
                ME,
                "Me",
                roomRepository = rooms,
                groupSignals = signals,
                clock = clock,
            )
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
        runCurrent()
        return viewModel
    }

    /** #6：会话打开期间被移出 → 锁定；重新入群（成员变化 + 服务端确认）→ 解除。 */
    @Test
    fun removedSelf_locksAndRejoinUnlocks() =
        runTest {
            val rooms = FakeRooms()
            val signals = MutableSharedFlow<GroupRealtimeSignal>(extraBufferCapacity = 8)
            val viewModel = viewModel(rooms, signals)
            assertNull(viewModel.uiState.value.groupComposerBlock)

            rooms.serverMember = false
            signals.emit(GroupRealtimeSignal(ROOM, GroupRealtimeSignal.Kind.RemovedSelf))
            runCurrent()
            assertEquals(GroupComposerBlock.RemovedFromGroup, viewModel.uiState.value.groupComposerBlock)

            // 其它群的成员变化不影响；本群成员变化但服务端仍拒绝 → 保持锁定。
            signals.emit(GroupRealtimeSignal("other", GroupRealtimeSignal.Kind.Members))
            signals.emit(GroupRealtimeSignal(ROOM, GroupRealtimeSignal.Kind.Members))
            runCurrent()
            assertEquals(GroupComposerBlock.RemovedFromGroup, viewModel.uiState.value.groupComposerBlock)

            rooms.serverMember = true
            signals.emit(GroupRealtimeSignal(ROOM, GroupRealtimeSignal.Kind.Members))
            runCurrent()
            assertNull(viewModel.uiState.value.groupComposerBlock)
        }

    /** #6：被移出后群从列表消失，经邀请 / 链接重新入群后群重新出现在列表 → 校验后解除。 */
    @Test
    fun roomReappearingInList_unlocksAfterServerConfirms() =
        runTest {
            val rooms = FakeRooms()
            val signals = MutableSharedFlow<GroupRealtimeSignal>(extraBufferCapacity = 8)
            val viewModel = viewModel(rooms, signals)
            val listed = rooms.roomsState.value

            rooms.serverMember = false
            signals.emit(GroupRealtimeSignal(ROOM, GroupRealtimeSignal.Kind.RemovedSelf))
            rooms.roomsState.value = emptyList()
            runCurrent()
            assertEquals(GroupComposerBlock.RemovedFromGroup, viewModel.uiState.value.groupComposerBlock)

            rooms.serverMember = true
            rooms.roomsState.value = listed
            runCurrent()
            assertNull(viewModel.uiState.value.groupComposerBlock)
        }

    /** #6：离线期间被踢（没有收到信号），进入会话时服务端拒绝 → 直接进入锁定。 */
    @Test
    fun kickedWhileOffline_lockedOnEntry() =
        runTest {
            val rooms = FakeRooms().apply { serverMember = false }
            val viewModel = viewModel(rooms)
            assertEquals(GroupComposerBlock.RemovedFromGroup, viewModel.uiState.value.groupComposerBlock)
        }

    /** #6：服务端校验进行中收到移出信号，晚到的“仍是成员”结果不能把锁定解除。 */
    @Test
    fun removedSignalWinsOverInFlightVerification() =
        runTest {
            val gate = kotlinx.coroutines.CompletableDeferred<Unit>()
            val rooms =
                object : RoomRepository by FakeRooms() {
                    override suspend fun getRoom(roomId: String): RoomInfo? {
                        gate.await()
                        return RoomInfo(id = roomId, name = "Grupo")
                    }
                }
            val signals = MutableSharedFlow<GroupRealtimeSignal>(extraBufferCapacity = 8)
            val viewModel =
                ChatDetailViewModel(InMemoryChatRepository(), ROOM, ME, "Me", roomRepository = rooms, groupSignals = signals)
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            runCurrent()
            signals.emit(GroupRealtimeSignal(ROOM, GroupRealtimeSignal.Kind.RemovedSelf))
            gate.complete(Unit)
            advanceUntilIdle()
            assertEquals(GroupComposerBlock.RemovedFromGroup, viewModel.uiState.value.groupComposerBlock)
        }

    /** #8：限时单独禁言到期时没有任何事件，输入栏到点自动恢复。 */
    @Test
    fun selfMuteExpiry_unlocksComposerOnTime() =
        runTest {
            val rooms = FakeRooms()
            rooms.settingsState.value =
                GroupSettingsSnapshot(GroupSettingsInfo(roomId = ROOM), MyMuteInfo(isMuted = true, muteUntil = BASE.plusSeconds(60)))
            val viewModel = viewModel(rooms)
            assertEquals(GroupComposerBlock.SelfMuted, viewModel.uiState.value.groupComposerBlock)

            advanceTimeBy(59_000)
            runCurrent()
            assertEquals(GroupComposerBlock.SelfMuted, viewModel.uiState.value.groupComposerBlock)

            advanceTimeBy(1_001)
            runCurrent()
            assertNull(viewModel.uiState.value.groupComposerBlock)
        }

    /** #8：限时全员禁言与单独禁言并存，按最早截止时间逐个重算；永久禁言不安排定时器。 */
    @Test
    fun globalMuteExpiry_recomputesAtEachDeadline() =
        runTest {
            val rooms = FakeRooms()
            rooms.settingsState.value =
                GroupSettingsSnapshot(
                    GroupSettingsInfo(roomId = ROOM, globalMuteEnabled = true, globalMuteUntil = BASE.plusSeconds(120)),
                    MyMuteInfo(isMuted = true, muteUntil = BASE.plusSeconds(30)),
                )
            val viewModel = viewModel(rooms)
            assertEquals(GroupComposerBlock.SelfMuted, viewModel.uiState.value.groupComposerBlock)
            advanceTimeBy(31_000)
            runCurrent()
            assertEquals(GroupComposerBlock.GlobalMute, viewModel.uiState.value.groupComposerBlock)
            advanceTimeBy(90_000)
            runCurrent()
            assertNull(viewModel.uiState.value.groupComposerBlock)

            val now = BASE
            assertNull(GroupComposerBlock.nextExpiry(GroupSettingsSnapshot(GroupSettingsInfo(roomId = ROOM, globalMuteEnabled = true)), now))
            assertNull(
                GroupComposerBlock.nextExpiry(
                    GroupSettingsSnapshot(GroupSettingsInfo(roomId = ROOM, globalMuteEnabled = false, globalMuteUntil = now.plusSeconds(5))),
                    now,
                ),
            )
        }

    private companion object {
        const val ROOM = "room-g"
        const val ME = "user-me"
        val BASE: Instant = Instant.parse("2026-12-01T08:00:00Z")
    }
}
