package com.redcode.im.androidapp

import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.*
import com.redcode.im.androidapp.data.auth.AndroidKeystoreKeyValueStore
import com.redcode.im.androidapp.data.auth.HttpAuthRemoteDataSource
import com.redcode.im.androidapp.data.auth.SerializedAuthSessionStore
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

/** Explicit opt-in: uses dedicated demo fixtures without replacing the persisted owner session. */
class GroupJoinDemoApiTest {
    @get:Rule val composeRule = createComposeRule()

    @Test fun applicantRejectReapplyApproveJoinUsesRealUiAndDemoApi() {
        val args = InstrumentationRegistry.getArguments()
        assumeTrue("Requires explicit demo write opt-in", args.getString("allowDemoWrites") == "true")
        val expectedOwner = requireNotNull(args.getString("expectedAccountName"))
        val expectedApplicant = requireNotNull(args.getString("expectedApplicantAccountName"))
        val password = requireNotNull(args.getString("fixturePassword"))
        require(expectedOwner.isNotBlank() && expectedApplicant.isNotBlank() && password.isNotBlank())
        require(expectedOwner.startsWith("a4gra", ignoreCase = true))
        require(expectedApplicant.startsWith("a4grb", ignoreCase = true))
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        fun persistedSession() = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value
        val original = requireNotNull(persistedSession())
        require(original.user.accountName.equals(expectedOwner, ignoreCase = true))
        val ownerToken = original.tokens.accessToken
        val api = APIClient(RedCodeEnvironment("https://demo-api.example.com", "wss://demo-api.example.com/ws"))
        val auth = HttpAuthRemoteDataSource(api, "dedicated applicant UI acceptance", "android")
        val remote = HttpRoomRemoteDataSource(api)
        val friend = http {
            val owner = auth.me(ownerToken)
            require(owner.id == original.user.id && owner.username.equals(expectedOwner, ignoreCase = true))
            HttpFriendRemoteDataSource(api).fetchFriends(ownerToken)
                .single { it.user.username.equals(expectedApplicant, ignoreCase = true) }
        }
        val applicant = http { auth.login(expectedApplicant, password) }
        try {
            require(applicant.user.id == friend.user.id && applicant.user.id != original.user.id)
            require(applicant.user.username.equals(expectedApplicant, ignoreCase = true))
            require(deviceId(applicant.token) != deviceId(ownerToken))
            val room = http {
                remote.createGroup("A4 申请人页面验收 ${System.currentTimeMillis()}", "仅本轮可清理验收群", listOf(applicant.user.id), ownerToken)
            }
            try {
                http {
                    remote.removeMember(room.id, applicant.user.id, ownerToken)
                    remote.updateGroupSettings(room.id, UpdateGroupSettingsRequest(joinApprovalRequired = true), ownerToken)
                    assertFalse(remote.listMembers(room.id, ownerToken).any { it.userId == applicant.user.id })
                }
                val viewModel = GroupManagementViewModel(ApplicantRepository(remote, applicant.token), EmptyContacts())
                var opened: RoomInfo? = null
                composeRule.setContent {
                    val state by viewModel.uiState.collectAsState()
                    V4TestTheme { V4GroupJoinByIdPage(state.join, viewModel, {}, { opened = it }) }
                }
                composeRule.onNodeWithTag("group-join-id").performTextInput(room.id)
                refresh()
                await { viewModel.uiState.value.join.status != null }
                composeRule.onNodeWithTag("group-join-message").performTextInput("首次申请：申请人真实页面提交")
                action()
                await { viewModel.uiState.value.join.status?.request?.status == JoinRequestStatus.Pending }
                val first = requireNotNull(viewModel.uiState.value.join.status?.request)
                http {
                    val request = remote.listJoinRequests(room.id, ownerToken).single()
                    assertEquals(first.id, request.id)
                    assertEquals("首次申请：申请人真实页面提交", request.message)
                    remote.reviewJoinRequest(room.id, first.id, "rejected", "阅读群规后可重申", ownerToken)
                }
                refresh()
                await { viewModel.uiState.value.join.status?.request?.status == JoinRequestStatus.Rejected }
                composeRule.onNodeWithTag("group-join-message").performTextReplacement("再次申请：已阅读群规")
                action()
                await { viewModel.uiState.value.join.status?.request?.status == JoinRequestStatus.Pending }
                val renewed = requireNotNull(viewModel.uiState.value.join.status?.request)
                assertEquals(first.id, renewed.id)
                http {
                    val request = remote.listJoinRequests(room.id, ownerToken).single()
                    assertEquals("再次申请：已阅读群规", request.message)
                    remote.reviewJoinRequest(room.id, renewed.id, "approved", null, ownerToken)
                    assertFalse(remote.listMembers(room.id, ownerToken).any { it.userId == applicant.user.id })
                }
                refresh()
                await { viewModel.uiState.value.join.status?.request?.status == JoinRequestStatus.Approved }
                composeRule.onNodeWithTag("group-join-action").performScrollTo().assertIsDisplayed()
                captureUiAlignmentEvidence("live-demo-applicant-approved")
                action()
                await { viewModel.uiState.value.join.status?.isMember == true }
                http {
                    val members = remote.listMembers(room.id, ownerToken)
                    assertEquals(2, members.size)
                    assertEquals(1, members.count { it.userId == applicant.user.id })
                    assertTrue(remote.fetchJoinStatus(room.id, applicant.token).isMember)
                }
                composeRule.onNodeWithTag("group-join-action").performScrollTo().assertIsDisplayed()
                captureUiAlignmentEvidence("live-demo-applicant-member")
                composeRule.runOnIdle { assertNull(opened) }
                action()
                composeRule.runOnIdle { assertEquals(room.id, opened?.id) }
            } finally {
                // The only remotely removed data is the group created above.
                http {
                    require(remote.getRoom(room.id, ownerToken).ownerId == original.user.id)
                    remote.dissolveRoom(room.id, ownerToken)
                    assertFalse(remote.listRooms(ownerToken).any { it.id == room.id })
                }
            }
        } finally {
            try {
                http {
                    val temporaryDevice = deviceId(applicant.token)
                    require(temporaryDevice != deviceId(ownerToken))
                    auth.revokeAuthDevice(applicant.token, temporaryDevice)
                }
            } finally {
                // Avoid data-class assertion messages that could print token fields.
                assertTrue("Persisted owner session changed", original == persistedSession())
            }
        }
    }

    private fun deviceId(token: String): String {
        val payload = android.util.Base64.decode(token.split('.')[1], android.util.Base64.URL_SAFE or android.util.Base64.NO_WRAP)
        return org.json.JSONObject(String(payload, Charsets.UTF_8)).getString("device_id").also { require(it.isNotBlank()) }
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
