package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.*
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.*
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class GroupJoinRecoveryTest {
    @get:Rule val dispatcher = MainDispatcherRule()
    private val first = "00000000-0000-0000-0000-000000000001"
    private val second = "00000000-0000-0000-0000-000000000002"

    private class Fixture(val base: InMemoryRoomRepository = InMemoryRoomRepository()) : RoomRepository by base {
        var requestStatus: JoinRequestStatus? = JoinRequestStatus.Pending
        var posts = 0
        var joins = 0
        var directoryReads = 0
        var joined = false
        var failure: Throwable? = null
        var fetch: (suspend (String) -> GroupJoinStatus)? = null
        override suspend fun fetchJoinStatus(roomId: String): GroupJoinStatus {
            fetch?.let { return it(roomId) }
            failure?.let { throw it }
            return GroupJoinStatus(RoomInfo(roomId, "Test"), joined, true,
                requestStatus?.let { GroupJoinRequest("request", roomId, "applicant", status = it) })
        }
        override suspend fun createJoinRequest(roomId: String, message: String?): GroupJoinRequest {
            posts++
            failure?.let { throw it }
            return GroupJoinRequest("request", roomId, "applicant", message)
        }
        override suspend fun joinGroup(roomId: String) {
            joins++
            failure?.let { throw it }
            joined = true
        }
        override suspend fun refreshGroupDirectory(): List<RoomInfo> {
            directoryReads++
            return base.refreshGroupDirectory()
        }
    }

    private fun TestScope.model(repository: Fixture): GroupManagementViewModel {
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { vm.uiState.collect() }
        return vm
    }

    @Test fun pendingRefreshIsReadOnlyAndApprovedRequiresExplicitJoin() = runTest {
        val repository = Fixture()
        val vm = model(repository)
        advanceUntilIdle()
        vm.onJoinGroupIdChange(first)
        repeat(2) { vm.refreshJoinStatus(); advanceUntilIdle() }
        vm.submitJoinRequest()
        vm.joinApprovedGroup()
        advanceUntilIdle()
        assertEquals(0, repository.posts)
        assertEquals(0, repository.joins)
        repository.requestStatus = JoinRequestStatus.Approved
        vm.refreshJoinStatus()
        advanceUntilIdle()
        assertFalse(requireNotNull(vm.uiState.value.join.status).isMember)
        vm.submitJoinRequest()
        assertEquals(0, repository.posts)
        val readsBeforeJoin = repository.directoryReads
        vm.joinApprovedGroup()
        advanceUntilIdle()
        assertEquals(1, repository.joins)
        assertTrue(requireNotNull(vm.uiState.value.join.status).isMember)
        assertTrue(repository.directoryReads > readsBeforeJoin)
        vm.joinApprovedGroup()
        advanceUntilIdle()
        assertEquals(1, repository.joins)
    }

    @Test fun rejectedRequestFailureRetainsMessageAndCanRetry() = runTest {
        val repository = Fixture().apply { requestStatus = JoinRequestStatus.Rejected }
        val vm = model(repository)
        advanceUntilIdle()
        vm.onJoinGroupIdChange(first)
        vm.refreshJoinStatus()
        advanceUntilIdle()
        vm.onJoinMessageChange("Please reconsider")
        repository.failure = java.io.IOException("offline")
        vm.submitJoinRequest()
        advanceUntilIdle()
        assertEquals("Please reconsider", vm.uiState.value.join.message)
        assertFalse(vm.uiState.value.join.busy)
        assertNotNull(vm.uiState.value.join.error)
        repository.failure = null
        vm.submitJoinRequest()
        advanceUntilIdle()
        assertEquals(2, repository.posts)
        assertEquals(JoinRequestStatus.Pending, vm.uiState.value.join.status?.request?.status)
    }

    @Test fun lateLookupCannotReplaceNewGroup() = runTest {
        val gate = CompletableDeferred<GroupJoinStatus>()
        val repository = Fixture().apply {
            fetch = { id -> if (id == first) gate.await() else GroupJoinStatus(RoomInfo(id, "Second"), false, false) }
        }
        val vm = model(repository)
        advanceUntilIdle()
        vm.onJoinGroupIdChange(first)
        vm.refreshJoinStatus()
        runCurrent()
        vm.onJoinGroupIdChange(second)
        vm.refreshJoinStatus()
        advanceUntilIdle()
        gate.complete(GroupJoinStatus(RoomInfo(first, "First"), true, true))
        advanceUntilIdle()
        assertEquals(second, vm.uiState.value.join.status?.room?.id)
        assertFalse(requireNotNull(vm.uiState.value.join.status).isMember)
        assertFalse(vm.uiState.value.join.busy)
    }

    @Test fun cancellationClearsBusyWithoutUserErrorForLookupSubmitAndJoin() = runTest {
        for (operation in listOf("lookup", "submit", "join")) {
            val repository = Fixture().apply { requestStatus = if (operation == "join") JoinRequestStatus.Approved else JoinRequestStatus.Rejected }
            val vm = model(repository)
            advanceUntilIdle()
            vm.onJoinGroupIdChange(first)
            if (operation != "lookup") { vm.refreshJoinStatus(); advanceUntilIdle() }
            repository.failure = CancellationException("cancelled")
            when (operation) {
                "lookup" -> vm.refreshJoinStatus()
                "submit" -> vm.submitJoinRequest()
                else -> vm.joinApprovedGroup()
            }
            advanceUntilIdle()
            assertFalse("$operation stayed busy", vm.uiState.value.join.busy)
            assertNull(vm.uiState.value.join.error)
        }
    }
}
