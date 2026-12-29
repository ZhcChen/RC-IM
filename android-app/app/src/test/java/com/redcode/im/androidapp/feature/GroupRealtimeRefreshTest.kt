package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.GroupAnnouncement
import com.redcode.im.androidapp.core.model.GroupSettingsSnapshot
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.feature.chat.GroupComposerBlock
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.realtime.GroupRealtimeSignal
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test

/** 011 T044 / T045：全员禁言参数、群事件刷新打开中的群管理页、会话输入栏不可发送判定。 */
@OptIn(ExperimentalCoroutinesApi::class)
class GroupRealtimeRefreshTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private class RecordingRoomRepository(private val inner: InMemoryRoomRepository = InMemoryRoomRepository()) : RoomRepository by inner {
        val globalMuteCalls = mutableListOf<Triple<Boolean, String?, Int?>>()
        var announcementFetches = 0
        var announcement: GroupAnnouncement? = null

        override suspend fun updateGlobalMute(roomId: String, enabled: Boolean, reason: String?, durationMinutes: Int?): GroupSettingsSnapshot? {
            globalMuteCalls += Triple(enabled, reason, durationMinutes)
            return inner.updateGlobalMute(roomId, enabled, reason, durationMinutes)
        }

        override suspend fun fetchAnnouncement(roomId: String): GroupAnnouncement? {
            announcementFetches++
            return announcement
        }
    }

    /** 与 iOS / 服务端一致：开启全员禁言不带原因、不带时长（永久）；关闭同样不带。 */
    @Test
    fun toggleGlobalMute_sendsNoReasonAndNoDuration() =
        runTest {
            val repository = RecordingRoomRepository()
            val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository(), groupSignals = MutableSharedFlow())
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            viewModel.onGroupNameChange("Managed")
            viewModel.toggleCreateMember("user-alice")
            viewModel.createGroup()
            advanceUntilIdle()

            viewModel.toggleGlobalMute()
            advanceUntilIdle()
            viewModel.toggleGlobalMute()
            advanceUntilIdle()

            assertEquals(listOf(Triple(true, null, null), Triple(false, null, null)), repository.globalMuteCalls)
        }

    /** 打开中的群资料页：本群公告事件重读公告，其它群的事件不处理。 */
    @Test
    fun announcementSignal_reloadsSelectedRoomOnly() =
        runTest {
            val repository = RecordingRoomRepository()
            val signals = MutableSharedFlow<GroupRealtimeSignal>(extraBufferCapacity = 8)
            val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository(), groupSignals = signals)
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            viewModel.onGroupNameChange("Managed")
            viewModel.toggleCreateMember("user-alice")
            viewModel.createGroup()
            advanceUntilIdle()
            val roomId = viewModel.uiState.value.selectedRoom!!.id
            val before = repository.announcementFetches

            signals.emit(GroupRealtimeSignal("other-room", GroupRealtimeSignal.Kind.Announcement))
            advanceUntilIdle()
            assertEquals(before, repository.announcementFetches)

            repository.announcement = GroupAnnouncement(roomId = roomId, content = "nuevo aviso", createdBy = "user-b", updatedBy = "user-b", updatedAt = Instant.EPOCH)
            signals.emit(GroupRealtimeSignal(roomId, GroupRealtimeSignal.Kind.Announcement))
            advanceUntilIdle()
            assertEquals(before + 1, repository.announcementFetches)
            assertEquals("nuevo aviso", viewModel.uiState.value.announcement?.content)
        }

    @Test
    fun composerBlock_followsServerRules() {
        val now = Instant.parse("2026-12-01T00:00:00Z")
        // 未设截止为永久；已过截止不生效。
        assertEquals(true, GroupComposerBlock.isActive(true, null, now))
        assertEquals(false, GroupComposerBlock.isActive(true, now.minusSeconds(1), now))
        assertEquals(true, GroupComposerBlock.isActive(true, now.plusSeconds(60), now))
        assertEquals(false, GroupComposerBlock.isActive(false, null, now))

        assertEquals(GroupComposerBlock.GlobalMute, GroupComposerBlock.resolve(false, GroupMemberRole.Member, globalMuteActive = true, selfMuted = false))
        // 全员禁言豁免群主与管理员。
        assertNull(GroupComposerBlock.resolve(false, GroupMemberRole.Admin, globalMuteActive = true, selfMuted = false))
        assertNull(GroupComposerBlock.resolve(false, GroupMemberRole.Owner, globalMuteActive = true, selfMuted = false))
        // 单独禁言对所有人生效；被移出优先。
        assertEquals(GroupComposerBlock.SelfMuted, GroupComposerBlock.resolve(false, GroupMemberRole.Admin, globalMuteActive = false, selfMuted = true))
        assertEquals(GroupComposerBlock.RemovedFromGroup, GroupComposerBlock.resolve(true, GroupMemberRole.Owner, globalMuteActive = true, selfMuted = true))
        assertNull(GroupComposerBlock.resolve(false, GroupMemberRole.Member, globalMuteActive = false, selfMuted = false))
    }
}
