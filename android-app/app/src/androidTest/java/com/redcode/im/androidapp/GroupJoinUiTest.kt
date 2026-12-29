package com.redcode.im.androidapp

import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import com.redcode.im.androidapp.core.model.*
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.feature.rooms.v4.V4GroupJoinByIdPage
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import kotlinx.coroutines.flow.flowOf
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test

/** Isolated UI fixtures: never uses AppContainer, persistent sessions, or demo data. */
class GroupJoinUiTest {
    @get:Rule val composeRule = createComposeRule()
    private val room = RoomInfo("b663490e-156f-45a8-9cfa-8241ec7261b1", "申请流程测试群")
    private var opened: RoomInfo? = null

    @Test fun invalidIdShowsErrorWithoutRequest() {
        val repository = JoinRepository()
        show(repository)
        composeRule.onNodeWithTag("group-join-id").performTextInput("invalid")
        refresh()
        composeRule.onNodeWithTag("group-join-error").assertIsDisplayed()
        composeRule.runOnIdle { assertEquals(0, repository.reads) }
    }

    @Test fun pendingRefreshDoesNotResubmitApplication() {
        val repository = JoinRepository(JoinRequestStatus.Pending)
        show(repository)
        lookup()
        composeRule.onNodeWithTag("group-join-action").assertDoesNotExist()
        captureUiAlignmentEvidence("fixture-group-join-pending")
        refresh()
        composeRule.runOnIdle {
            assertEquals(2, repository.reads)
            assertEquals(0, repository.applications)
            assertEquals(0, repository.joins)
        }
    }

    @Test fun rejectedApplicationCanBeSubmittedAgain() {
        val repository = JoinRepository(JoinRequestStatus.Rejected)
        show(repository)
        lookup()
        captureUiAlignmentEvidence("fixture-group-join-rejected")
        composeRule.onNodeWithTag("group-join-message").performTextInput("请重新审核")
        action()
        composeRule.onNodeWithTag("group-join-action").assertDoesNotExist()
        composeRule.runOnIdle {
            assertEquals(1, repository.applications)
            assertEquals("请重新审核", repository.submittedMessage)
            assertEquals(JoinRequestStatus.Pending, repository.status.request?.status)
            assertEquals(0, repository.joins)
        }
    }

    @Test fun approvedApplicationRequiresJoinBeforeOpeningChat() {
        val repository = JoinRepository(JoinRequestStatus.Approved)
        show(repository)
        lookup()
        captureUiAlignmentEvidence("fixture-group-join-approved")
        composeRule.runOnIdle { assertNull(opened) }
        action()
        composeRule.runOnIdle {
            assertEquals(1, repository.joins)
            assertNull(opened)
        }
        captureUiAlignmentEvidence("fixture-group-join-member")
        action()
        composeRule.runOnIdle {
            assertEquals(room, opened)
            assertEquals(1, repository.joins)
            assertEquals(0, repository.applications)
        }
    }

    @Test fun failedApplicationRetainsMessageAndAllowsRetry() {
        val repository = JoinRepository().apply { failApplication = true }
        show(repository)
        lookup()
        composeRule.onNodeWithTag("group-join-message").performTextInput("保留这条附言")
        action()
        composeRule.onNodeWithTag("group-join-error").assertExists()
        composeRule.onNodeWithTag("group-join-message").assertTextContains("保留这条附言")
        composeRule.runOnIdle { repository.failApplication = false }
        action()
        composeRule.runOnIdle {
            assertEquals(2, repository.applications)
            assertEquals("保留这条附言", repository.submittedMessage)
            assertEquals(JoinRequestStatus.Pending, repository.status.request?.status)
        }
    }

    private fun show(repository: JoinRepository) {
        val contacts = object : ContactsRepository {
            override val contacts = flowOf(emptyList<Contact>())
            override suspend fun search(query: String) = emptyList<Contact>()
            override suspend fun addLocalContact(contact: Contact) = Unit
        }
        val viewModel = GroupManagementViewModel(repository, contacts)
        composeRule.setContent {
            val state by viewModel.uiState.collectAsState()
            V4TestTheme {
                V4GroupJoinByIdPage(state.join, viewModel, {}, { opened = it })
            }
        }
    }

    private fun lookup() {
        composeRule.onNodeWithTag("group-join-id").performTextInput(room.id)
        refresh()
        composeRule.onNodeWithText(room.name).assertExists()
    }

    private fun refresh() {
        composeRule.onNodeWithTag("group-join-refresh").performScrollTo().performClick()
        composeRule.waitForIdle()
    }

    private fun action() {
        composeRule.onNodeWithTag("group-join-action").performScrollTo().performClick()
        composeRule.waitForIdle()
    }

    private inner class JoinRepository(requestStatus: JoinRequestStatus? = null) : RoomRepository {
        override val rooms = flowOf(emptyList<RoomInfo>())
        var status = GroupJoinStatus(room, false, true, requestStatus?.let { request(it) })
        var reads = 0
        var applications = 0
        var joins = 0
        var failApplication = false
        var submittedMessage: String? = null
        override suspend fun fetchJoinStatus(roomId: String): GroupJoinStatus {
            assertEquals(room.id, roomId)
            reads++
            return status
        }
        override suspend fun createJoinRequest(roomId: String, message: String?): GroupJoinRequest {
            applications++
            submittedMessage = message
            if (failApplication) error("fixture submission failure")
            val pending = request(JoinRequestStatus.Pending).copy(message = message)
            status = status.copy(request = pending)
            return pending
        }
        override suspend fun joinGroup(roomId: String) {
            assertEquals(room.id, roomId)
            joins++
            status = status.copy(isMember = true)
        }
        override suspend fun createGroup(name: String, description: String?, memberIds: List<String>) = error("unused")
        override suspend fun getRoom(roomId: String) = room
        override suspend fun updateRoom(roomId: String, name: String?, description: String?) = error("unused")
        override suspend fun dissolveRoom(roomId: String) = error("unused")
        override suspend fun leaveRoom(roomId: String) = error("unused")
        private fun request(status: JoinRequestStatus) = GroupJoinRequest("fixture-request", room.id, "fixture-applicant", status = status)
    }
}
