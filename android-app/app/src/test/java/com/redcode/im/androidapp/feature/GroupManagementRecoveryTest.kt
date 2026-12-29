package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.GroupOperationLog
import com.redcode.im.androidapp.core.model.GroupOperationLogPage
import com.redcode.im.androidapp.core.model.GroupRule
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class GroupManagementRecoveryTest {
    @get:Rule val dispatcher = MainDispatcherRule()

    @Test fun repeatedContinuationCursorFailsWithoutAppendingAndRetriesSameBoundary() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Invalid cursor", "", listOf("user-alice"))
        val cursors = mutableListOf<String?>()
        var invalid = true
        val repository = object : RoomRepository by base {
            override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?): GroupOperationLogPage {
                cursors += cursor
                val log = GroupOperationLog(if (cursor == null) "first" else "second", roomId, "owner", operationType = "create_rule")
                return if (cursor == null || invalid) GroupOperationLogPage(listOf(log), "boundary", true)
                else GroupOperationLogPage(listOf(log), null, false)
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        vm.loadMoreLogs()
        advanceUntilIdle()
        assertEquals(listOf("first"), vm.uiState.value.logs.map { it.id })
        assertNotNull(vm.uiState.value.logsError)
        assertFalse(vm.uiState.value.isLogsLoading)
        invalid = false
        vm.loadMoreLogs()
        advanceUntilIdle()
        assertEquals(listOf(null, "boundary", "boundary"), cursors)
        assertEquals(listOf("first", "second"), vm.uiState.value.logs.map { it.id })
        assertNull(vm.uiState.value.logsError)
        assertFalse(vm.uiState.value.canLoadMoreLogs)
    }

    @Test fun cursorPaginationIgnoresConcurrentInsertAndUsesServerEndEvenForFullPage() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Concurrent logs", "", listOf("user-alice"))
        val timestamp = java.time.Instant.parse("2026-10-15T00:00:00Z")
        var records = (40 downTo 1).map {
            GroupOperationLog("log-${it.toString().padStart(3, '0')}", room.id, "owner", operationType = "create_rule", createdAt = timestamp)
        }
        val originalIds = records.map { it.id }
        val cursors = mutableListOf<String?>()
        val repository = object : RoomRepository by base {
            override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?): GroupOperationLogPage {
                cursors += cursor
                val eligible = records.filter { cursor == null || it.id < cursor }
                val logs = eligible.take(limit)
                val more = eligible.size > logs.size
                return GroupOperationLogPage(logs, if (more) logs.last().id else null, more)
            }
            override suspend fun listOperationLogs(roomId: String, limit: Int, offset: Int): List<GroupOperationLog> = error("Offset fallback is forbidden")
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        records = listOf(records.first().copy(id = "log-041")) + records
        vm.loadMoreLogs()
        advanceUntilIdle()
        assertEquals(originalIds, vm.uiState.value.logs.map { it.id })
        assertEquals(listOf(null, "log-021"), cursors)
        assertFalse(vm.uiState.value.canLoadMoreLogs)
        vm.loadMoreLogs()
        advanceUntilIdle()
        assertEquals(2, cursors.size)
    }

    @Test fun permissionWritesRejectMembersAndInvalidLimitAndRecoverAfterFailure() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Permissions", "", listOf("user-alice"))
        val owner = requireNotNull(room.ownerId)
        var calls = 0
        var fail = true
        val gate = CompletableDeferred<Unit>()
        val repository = object : RoomRepository by base {
            override suspend fun updateGroupSettings(roomId: String, joinApprovalRequired: Boolean?, memberCanInvite: Boolean?, memberCanAddFriends: Boolean?, memberCanPinMessages: Boolean?, inviteRequiresApproval: Boolean?, memberCanCreatePolls: Boolean?, requireAdminToAddFriends: Boolean?, maxMembers: Int?, memberCanContactAdmins: Boolean?): com.redcode.im.androidapp.core.model.GroupSettingsSnapshot? {
                calls++
                gate.await()
                if (fail) error("offline")
                return base.updateGroupSettings(roomId, joinApprovalRequired, memberCanInvite, memberCanAddFriends, memberCanPinMessages, inviteRequiresApproval, memberCanCreatePolls, requireAdminToAddFriends, maxMembers, memberCanContactAdmins)
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        vm.updatePermissions("not-owner", canInvite = false)
        vm.updatePermissions(owner, maxMembers = 0)
        advanceUntilIdle()
        assertEquals(0, calls)
        vm.updatePermissions(owner, canInvite = false)
        vm.updatePermissions(owner, canInvite = false)
        advanceUntilIdle()
        assertEquals(1, calls)
        assertTrue(vm.uiState.value.isSubmitting)
        gate.complete(Unit)
        advanceUntilIdle()
        assertEquals("offline", vm.uiState.value.errorMessage)
        assertFalse(vm.uiState.value.isSubmitting)
        fail = false
        vm.updatePermissions(owner, canInvite = false)
        advanceUntilIdle()
        assertFalse(requireNotNull(vm.uiState.value.settings).settings.memberCanInvite)
        assertNull(vm.uiState.value.errorMessage)
    }

    @Test fun sectionFailureDoesNotBecomeEmptySuccessAndRetryClearsIt() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Retry", "", listOf("user-alice"))
        var fail = true
        val repository = object : RoomRepository by base {
            override suspend fun listRules(roomId: String): List<GroupRule> {
                if (fail) error("offline")
                return base.listRules(roomId)
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        assertTrue(vm.uiState.value.sectionErrors.containsKey("rules"))
        assertFalse(vm.uiState.value.sectionErrors.containsKey("admins"))
        assertNull(vm.uiState.value.errorMessage)
        fail = false
        vm.retrySelectedRoom()
        advanceUntilIdle()
        assertTrue(vm.uiState.value.sectionErrors.isEmpty())
        assertFalse(vm.uiState.value.isLoading)
    }

    @Test fun pendingMutationFailureDoesNotLeakIntoNextSubpage() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Navigation", "", listOf("user-alice"))
        val gate = CompletableDeferred<Unit>()
        val repository = object : RoomRepository by base {
            override suspend fun removeMember(roomId: String, userId: String) {
                gate.await()
                error("old page error")
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        vm.removeMember(RoomMember("user-alice", "Alice"))
        advanceUntilIdle()
        assertTrue(vm.uiState.value.isSubmitting)
        vm.clearFeedback()
        gate.complete(Unit)
        advanceUntilIdle()
        assertNull(vm.uiState.value.errorMessage)
        assertFalse(vm.uiState.value.isSubmitting)
    }

    @Test fun oldInvitationFailureCannotUnlockNewRoomMutationOrLeakError() = runTest {
        val base = InMemoryRoomRepository()
        val first = base.createGroup("First", "", listOf("member"))
        val second = base.createGroup("Second", "", listOf("member"))
        val inviteGate = CompletableDeferred<Unit>()
        val settingsGate = CompletableDeferred<Unit>()
        val repository = object : RoomRepository by base {
            override suspend fun respondToInvitation(roomId: String, invitationId: String, accepted: Boolean) {
                inviteGate.await()
                error("old invitation failed")
            }
            override suspend fun updateGroupSettings(roomId: String, joinApprovalRequired: Boolean?, memberCanInvite: Boolean?, memberCanAddFriends: Boolean?, memberCanPinMessages: Boolean?, inviteRequiresApproval: Boolean?, memberCanCreatePolls: Boolean?, requireAdminToAddFriends: Boolean?, maxMembers: Int?, memberCanContactAdmins: Boolean?): com.redcode.im.androidapp.core.model.GroupSettingsSnapshot? {
                settingsGate.await()
                return base.updateGroupSettings(roomId, joinApprovalRequired, memberCanInvite, memberCanAddFriends, memberCanPinMessages, inviteRequiresApproval, memberCanCreatePolls, requireAdminToAddFriends, maxMembers, memberCanContactAdmins)
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(first)
        advanceUntilIdle()
        vm.respondInvitation(com.redcode.im.androidapp.core.model.GroupInvitation("invite", first.id, inviterId = "owner", inviteeId = "member"), true)
        advanceUntilIdle()
        vm.selectRoom(second)
        advanceUntilIdle()
        vm.updatePermissions(requireNotNull(second.ownerId), canInvite = false)
        advanceUntilIdle()
        assertTrue(vm.uiState.value.isSubmitting)
        inviteGate.complete(Unit)
        advanceUntilIdle()
        assertTrue(vm.uiState.value.isSubmitting)
        assertNull(vm.uiState.value.errorMessage)
        settingsGate.complete(Unit)
        advanceUntilIdle()
        assertFalse(vm.uiState.value.isSubmitting)
        assertFalse(requireNotNull(vm.uiState.value.settings).settings.memberCanInvite)
    }

    @Test fun editedRulePersistsAndFailedSaveRetainsDraft() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Rules", "", listOf("user-alice"))
        val original = base.createRule(room.id, "Before", "Original")
        var fail = true
        val repository = object : RoomRepository by base {
            override suspend fun updateRule(roomId: String, ruleId: String, title: String?, content: String?, isActive: Boolean?, orderIndex: Int?): GroupRule? {
                if (fail) error("save denied")
                return base.updateRule(roomId, ruleId, title, content, isActive, orderIndex)
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        vm.editRule(original)
        vm.onRuleTitleChange("After")
        vm.onRuleContentChange("Changed")
        vm.createRule()
        advanceUntilIdle()
        assertEquals("After", vm.uiState.value.ruleTitle)
        assertEquals("Before", base.listRules(room.id).single().title)
        assertFalse(vm.uiState.value.isSubmitting)
        fail = false
        vm.createRule()
        advanceUntilIdle()
        assertEquals("After", base.listRules(room.id).single().title)
        assertNull(vm.uiState.value.editingRuleId)
    }

    @Test fun failedReorderReloadsPartialServerStateAndCanRetry() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Order", "", listOf("user-alice"))
        val first = base.createRule(room.id, "First", "One")
        val second = base.createRule(room.id, "Second", "Two")
        base.updateRule(room.id, second.id, orderIndex = 1)
        var calls = 0
        var fail = true
        val repository = object : RoomRepository by base {
            override suspend fun updateRule(roomId: String, ruleId: String, title: String?, content: String?, isActive: Boolean?, orderIndex: Int?): GroupRule? {
                calls++
                if (fail && calls == 2) error("second write failed")
                return base.updateRule(roomId, ruleId, title, content, isActive, orderIndex)
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        vm.moveRule(second, -1)
        advanceUntilIdle()
        assertEquals(base.listRules(room.id), vm.uiState.value.rules)
        assertEquals("second write failed", vm.uiState.value.errorMessage)
        assertFalse(vm.uiState.value.isSubmitting)
        fail = false
        vm.moveRule(second, -1)
        advanceUntilIdle()
        assertEquals(listOf(second.id, first.id), vm.uiState.value.rules.map { it.id })
    }

    @Test fun logPaginationUsesCursorDeduplicatesAndRetainsPageOnFailure() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Logs", "", listOf("user-alice"))
        val cursors = mutableListOf<String?>()
        var fail = false
        val repository = object : RoomRepository by base {
            override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?): GroupOperationLogPage {
                cursors += cursor
                val offset = cursor?.toInt() ?: 0
                if (fail) error("offline")
                val logs = (offset until offset + if (offset < 40) 20 else 0).map {
                    GroupOperationLog("log-${if (offset == 20) it - 1 else it}", roomId, "user-alice", operationType = "create_rule")
                }
                return GroupOperationLogPage(logs, if (offset < 40) "${offset + 20}" else null, offset < 40)
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        assertEquals(20, vm.uiState.value.logs.size)
        fail = true
        vm.loadMoreLogs()
        advanceUntilIdle()
        assertEquals(20, vm.uiState.value.logs.size)
        assertTrue(vm.uiState.value.canLoadMoreLogs)
        assertEquals("offline", vm.uiState.value.logsError)
        fail = false
        vm.loadMoreLogs()
        advanceUntilIdle()
        assertEquals(39, vm.uiState.value.logs.size)
        assertNull(vm.uiState.value.logsError)
        vm.loadMoreLogs()
        advanceUntilIdle()
        assertEquals(listOf(null, "20", "20", "40"), cursors)
        assertFalse(vm.uiState.value.canLoadMoreLogs)
    }

    @Test fun delayedOldRoomResponseCannotOverwriteNewRoomAndCountUsesMembers() = runTest {
        val base = InMemoryRoomRepository()
        val old = base.createGroup("Old", "", listOf("user-alice"))
        val next = base.createGroup("New", "", listOf("user-alice", "user-bob"))
        base.createRule(old.id, "Old rule", "Old")
        base.createRule(next.id, "New rule", "New")
        val gate = CompletableDeferred<Unit>()
        val repository = object : RoomRepository by base {
            override suspend fun listRules(roomId: String): List<GroupRule> {
                if (roomId == old.id) gate.await()
                return base.listRules(roomId)
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(old)
        advanceUntilIdle()
        vm.selectRoom(next.copy(memberCount = 0))
        advanceUntilIdle()
        assertEquals(3, vm.uiState.value.selectedRoom?.memberCount)
        gate.complete(Unit)
        advanceUntilIdle()
        assertEquals("New rule", vm.uiState.value.rules.single().title)
        assertEquals(next.id, vm.uiState.value.selectedRoom?.id)
    }

    @Test fun deniedLogsDoNotHideRulesAndFailedMembersRemainUnknown() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Permission", "", listOf("user-alice"))
        base.createRule(room.id, "Visible", "Rule")
        var failMembers = false
        val repository = object : RoomRepository by base {
            override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?): GroupOperationLogPage = error("403")
            override suspend fun refreshMembers(roomId: String) =
                if (failMembers) error("members unavailable") else base.refreshMembers(roomId)
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        assertEquals("Visible", vm.uiState.value.rules.single().title)
        failMembers = true
        vm.selectRoom(room)
        advanceUntilIdle()
        assertNull(vm.uiState.value.selectedRoom?.memberCount)
    }

    @Test fun successfulCreateWithFailedRefreshDoesNotCreateAgain() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Refresh", "", listOf("user-alice"))
        var failRefresh = false
        val repository = object : RoomRepository by base {
            override suspend fun listRules(roomId: String): List<GroupRule> {
                if (failRefresh) error("offline after write")
                return base.listRules(roomId)
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        failRefresh = true
        vm.onRuleTitleChange("Unique")
        vm.onRuleContentChange("Once")
        vm.createRule()
        advanceUntilIdle()
        assertEquals("", vm.uiState.value.ruleTitle)
        assertTrue(vm.uiState.value.errorMessage!!.contains("已保存"))
        vm.createRule()
        advanceUntilIdle()
        assertEquals(1, base.listRules(room.id).size)
    }

    @Test fun returnToSameRoomRejectsPreviousSelectionResponse() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("A", "", listOf("user-alice"))
        val other = base.createGroup("B", "", listOf("user-bob"))
        val gate = CompletableDeferred<Unit>()
        var first = true
        val repository = object : RoomRepository by base {
            override suspend fun listRules(roomId: String): List<GroupRule> {
                if (roomId == room.id && first) {
                    first = false
                    gate.await()
                    return listOf(GroupRule("stale", roomId, "Stale", "", "owner"))
                }
                return listOf(GroupRule("fresh", roomId, "Fresh", "", "owner"))
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        vm.selectRoom(other)
        advanceUntilIdle()
        vm.selectRoom(room)
        advanceUntilIdle()
        gate.complete(Unit)
        advanceUntilIdle()
        assertEquals("fresh", vm.uiState.value.rules.single().id)
    }

    @Test fun refreshedFirstPageInvalidatesPendingNextPage() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Race", "", listOf("user-alice"))
        val gate = CompletableDeferred<Unit>()
        val repository = object : RoomRepository by base {
            override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?): GroupOperationLogPage {
                val offset = cursor?.toInt() ?: 0
                if (offset > 0) gate.await()
                val logs = (offset until offset + 20).map {
                    GroupOperationLog("log-$it", roomId, "owner", operationType = "create_rule")
                }
                return GroupOperationLogPage(logs, "${offset + 20}", true)
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        vm.loadMoreLogs()
        advanceUntilIdle()
        vm.appointAdmin(vm.uiState.value.members.first { it.userId == "user-alice" })
        advanceUntilIdle()
        gate.complete(Unit)
        advanceUntilIdle()
        assertEquals((0 until 20).map { "log-$it" }, vm.uiState.value.logs.map { it.id })
        assertFalse(vm.uiState.value.isLogsLoading)
    }

    @Test fun failedFirstPageRefreshRetriesWithoutCursorAndReplacesLoadedPages() = runTest {
        val base = InMemoryRoomRepository()
        val room = base.createGroup("Refresh logs", "", listOf("user-alice"))
        val cursors = mutableListOf<String?>()
        var call = 0
        val repository = object : RoomRepository by base {
            override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?): GroupOperationLogPage {
                cursors += cursor
                val offset = cursor?.toInt() ?: 0
                call++
                if (call == 3) error("refresh offline")
                val prefix = if (call == 4) "fresh" else "page-$call"
                val logs = (0 until limit).map { index ->
                    GroupOperationLog("$prefix-${offset + index}", roomId, "local-owner", operationType = "mute_user")
                }
                return GroupOperationLogPage(logs, "${offset + limit}", true)
            }
        }
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        vm.selectRoom(room)
        advanceUntilIdle()
        vm.loadMoreLogs()
        advanceUntilIdle()
        assertEquals(40, vm.uiState.value.logs.size)

        vm.muteMember(RoomMember("user-alice", "Alice"), durationHours = 2)
        advanceUntilIdle()
        assertEquals("refresh offline", vm.uiState.value.logsError)
        assertEquals(40, vm.uiState.value.logs.size)

        vm.loadMoreLogs()
        advanceUntilIdle()
        assertEquals(listOf(null, "20", null, null), cursors)
        assertEquals(20, vm.uiState.value.logs.size)
        assertTrue(vm.uiState.value.logs.all { it.id.startsWith("fresh-") })
        assertNull(vm.uiState.value.logsError)
    }

    @Test fun lateLogPagesFromPreviousRoomCannotChangeCurrentRoomState() = runTest {
        for (fail in listOf(false, true)) {
            val base = InMemoryRoomRepository()
            val old = base.createGroup("Old logs", "", listOf("user-alice"))
            val current = base.createGroup("Current logs", "", listOf("user-bob"))
            val gate = CompletableDeferred<Boolean>()
            val repository = object : RoomRepository by base {
                override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?): GroupOperationLogPage {
                    val offset = cursor?.toInt() ?: 0
                    if (roomId == old.id && offset > 0) {
                        if (gate.await()) error("old page failed")
                    }
                    val logs = (0 until limit).map { index ->
                        GroupOperationLog("$roomId-${offset + index}", roomId, "local-owner", operationType = "create_rule")
                    }
                    return GroupOperationLogPage(logs, "${offset + limit}", true)
                }
            }
            val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
            backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
            vm.selectRoom(old)
            advanceUntilIdle()
            vm.loadMoreLogs()
            advanceUntilIdle()
            vm.selectRoom(current)
            advanceUntilIdle()
            gate.complete(fail)
            advanceUntilIdle()

            assertEquals(current.id, vm.uiState.value.selectedRoom?.id)
            assertEquals((0 until 20).map { "${current.id}-$it" }, vm.uiState.value.logs.map { it.id })
            assertNull(vm.uiState.value.logsError)
            assertFalse(vm.uiState.value.isLogsLoading)
            assertTrue(vm.uiState.value.canLoadMoreLogs)
        }
    }
}
