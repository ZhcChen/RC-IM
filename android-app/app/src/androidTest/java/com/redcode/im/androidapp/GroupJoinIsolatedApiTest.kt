package com.redcode.im.androidapp

import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.*
import com.redcode.im.androidapp.data.auth.HttpAuthRemoteDataSource
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.contacts.HttpFriendRemoteDataSource
import com.redcode.im.androidapp.data.rooms.*
import com.redcode.im.androidapp.feature.rooms.v4.V4GroupJoinByIdPage
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.network.APIClient
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Rule
import org.junit.Test

/** Explicit opt-in integration test for an isolated database behind adb reverse tcp:8010. */
class GroupJoinIsolatedApiTest {
    @get:Rule val composeRule = createComposeRule()

    @Test fun applicantRejectReapplyApproveJoinUsesRealUiAndIsolatedApi() {
        val args = InstrumentationRegistry.getArguments()
        assumeTrue("Requires explicit isolated API write opt-in", args.getString("allowIsolatedApiWrites") == "true")
        val baseUrl = args.getString("isolatedApiBaseUrl")
        require(baseUrl == "http://127.0.0.1:8010") { "Only the explicit isolated loopback endpoint is supported" }
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        fun persistedSession() = com.redcode.im.androidapp.data.auth.SerializedAuthSessionStore(
            com.redcode.im.androidapp.data.auth.AndroidKeystoreKeyValueStore(context),
        ).session.value
        val originalSession = persistedSession()
        val api = APIClient(RedCodeEnvironment(baseUrl, "ws://127.0.0.1:8010/ws"))
        val auth = HttpAuthRemoteDataSource(api, "isolated join UI acceptance", "android")
        val remote = HttpRoomRemoteDataSource(api)
        val suffix = java.lang.Long.toString(System.currentTimeMillis(), 36)
        val password = "IsolatedUi1$suffix"
        val ownerName = "joinowner$suffix"
        val applicantName = "joinuser$suffix"
        val owner = http {
            auth.register(ownerName, password, "隔离群管理员")
            auth.login(ownerName, password)
        }
        val applicant = http {
            auth.register(applicantName, password, "隔离入群申请人")
            auth.login(applicantName, password)
        }
        val room = http {
            val friends = HttpFriendRemoteDataSource(api)
            val request = friends.sendFriendRequest(applicant.user.id, "隔离验收", owner.token)
            friends.respondFriendRequest(request.id, true, applicant.token)
            remote.createGroup("隔离申请流程 $suffix", "仅本轮隔离数据库验收", listOf(applicant.user.id), owner.token)
        }
        try {
            http {
                remote.removeMember(room.id, applicant.user.id, owner.token)
                remote.updateGroupSettings(room.id, UpdateGroupSettingsRequest(joinApprovalRequired = true), owner.token)
                assertFalse(remote.listMembers(room.id, owner.token).any { it.userId == applicant.user.id })
            }
            val repository = ApplicantRepository(remote, applicant.token)
            val viewModel = GroupManagementViewModel(repository, EmptyContacts())
            var opened: RoomInfo? = null
            composeRule.setContent {
                val state by viewModel.uiState.collectAsState()
                V4TestTheme { V4GroupJoinByIdPage(state.join, viewModel, {}, { opened = it }) }
            }
            composeRule.onNodeWithTag("group-join-id").performTextInput(room.id)
            refresh()
            await { viewModel.uiState.value.join.status != null }
            composeRule.onNodeWithTag("group-join-message").performTextInput("首次申请：真实页面提交")
            action()
            await { viewModel.uiState.value.join.status?.request?.status == JoinRequestStatus.Pending }
            val first = requireNotNull(viewModel.uiState.value.join.status?.request)
            http {
                assertEquals("首次申请：真实页面提交", remote.listJoinRequests(room.id, owner.token).single().message)
                remote.reviewJoinRequest(room.id, first.id, "rejected", "请阅读群规后重申", owner.token)
            }
            refresh()
            await { viewModel.uiState.value.join.status?.request?.status == JoinRequestStatus.Rejected }
            composeRule.onNodeWithTag("group-join-message").performTextReplacement("再次申请：已阅读群规")
            action()
            await { viewModel.uiState.value.join.status?.request?.status == JoinRequestStatus.Pending }
            val renewed = requireNotNull(viewModel.uiState.value.join.status?.request)
            assertEquals(first.id, renewed.id)
            http {
                val request = remote.listJoinRequests(room.id, owner.token).single()
                assertEquals("再次申请：已阅读群规", request.message)
                remote.reviewJoinRequest(room.id, renewed.id, "approved", null, owner.token)
                assertFalse(remote.listMembers(room.id, owner.token).any { it.userId == applicant.user.id })
            }
            refresh()
            await { viewModel.uiState.value.join.status?.request?.status == JoinRequestStatus.Approved }
            composeRule.onNodeWithTag("group-join-action").performScrollTo().assertIsDisplayed()
            captureUiAlignmentEvidence("isolated-api-group-join-approved")
            action()
            await { viewModel.uiState.value.join.status?.isMember == true }
            http {
                val members = remote.listMembers(room.id, owner.token)
                assertEquals(2, members.size)
                assertEquals(1, members.count { it.userId == applicant.user.id })
                assertTrue(remote.fetchJoinStatus(room.id, applicant.token).isMember)
            }
            composeRule.onNodeWithTag("group-join-action").performScrollTo().assertIsDisplayed()
            captureUiAlignmentEvidence("isolated-api-group-join-member")
            composeRule.runOnIdle { assertNull(opened) }
            action()
            composeRule.runOnIdle { assertEquals(room.id, opened?.id) }
        } finally {
            // Only the group returned by this test's create call may be removed.
            try {
                http { remote.dissolveRoom(room.id, owner.token) }
            } finally {
                assertTrue("Persisted session changed", originalSession == persistedSession())
            }
        }
    }

    private fun await(condition: () -> Boolean) = composeRule.waitUntil(30_000, condition)
    private fun refresh() = composeRule.onNodeWithTag("group-join-refresh").performScrollTo().performClick()
    private fun action() = composeRule.onNodeWithTag("group-join-action").performScrollTo().performClick()
    private fun <T> http(block: suspend () -> T): T = runBlocking { withTimeout(30_000) { block() } }

    private class EmptyContacts : ContactsRepository {
        override val contacts = flowOf(emptyList<Contact>())
        override suspend fun search(query: String) = emptyList<Contact>()
        override suspend fun addLocalContact(contact: Contact) = Unit
    }

    private class ApplicantRepository(private val remote: HttpRoomRemoteDataSource, private val token: String) : RoomRepository {
        override val rooms = flowOf(emptyList<RoomInfo>())
        override suspend fun fetchJoinStatus(roomId: String) = remote.fetchJoinStatus(roomId, token).toDomain()
        override suspend fun createJoinRequest(roomId: String, message: String?) = remote.createJoinRequest(roomId, message, token).toDomain()
        override suspend fun joinGroup(roomId: String) = remote.joinGroup(roomId, token)
        override suspend fun createGroup(name: String, description: String?, memberIds: List<String>) = error("unused")
        override suspend fun getRoom(roomId: String) = remote.getRoom(roomId, token).toDomain()
        override suspend fun updateRoom(roomId: String, name: String?, description: String?) = error("unused")
        override suspend fun dissolveRoom(roomId: String) = error("unused")
        override suspend fun leaveRoom(roomId: String) = error("unused")
    }
}
