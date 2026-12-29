package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.feature.rooms.GroupLandingPage
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.feature.rooms.v4.V4GroupInvitationDetailPage
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class GroupPermissionsUiTest {
    @get:Rule val compose = createComposeRule()

    @Test fun invitationDetailIgnoresPreviousRoomLoadingAndError() {
        val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())
        val state = com.redcode.im.androidapp.feature.rooms.GroupManagementUiState(
            isLoading = true,
            sectionErrors = mapOf("details" to "Previous room unavailable"),
        )
        val invitation = com.redcode.im.androidapp.core.model.GroupInvitation(
            "new-invitation", "other-room", roomName = "Other group", inviterId = "owner", inviteeId = "member",
        )
        compose.setContent {
            V4TestTheme { V4GroupInvitationDetailPage(state, viewModel, invitation, {}) }
        }
        compose.onNodeWithTag("group-invitation-detail-accept").assertIsDisplayed()
        compose.onNodeWithTag("group-page-loading").assertDoesNotExist()
        compose.onNodeWithTag("group-page-load-error").assertDoesNotExist()
        compose.onNodeWithTag("group-page-retry").assertDoesNotExist()
    }

    @Test fun ownerCanChangeActualJoinApprovalSetting() {
        val (repository, roomId) = showSettings("local-owner")
        compose.onNodeWithTag("groups-open-manage").performScrollTo().performClick()
        waitForTag("groups-manage")
        compose.onNodeWithTag("group-join-approval").performScrollTo().assertIsDisplayed().performClick()
        compose.waitUntil(10_000) {
            runBlocking { repository.fetchGroupSettings(roomId)?.settings?.joinApprovalRequired == true }
        }
        assertTrue(runBlocking { repository.fetchGroupSettings(roomId)!!.settings.joinApprovalRequired })
        compose.onNodeWithTag("group-member-invite").performScrollTo().assertIsDisplayed()
        compose.onNodeWithTag("group-member-add-friends").performScrollTo().assertIsDisplayed()
    }

    @Test fun ordinaryMemberCannotSeePermissionEditors() {
        showSettings("member")
        compose.onNodeWithTag("group-description-readonly").performScrollTo().assertIsDisplayed()
        compose.onNodeWithTag("groups-open-manage").assertDoesNotExist()
        compose.onNodeWithTag("group-join-approval").assertDoesNotExist()
        compose.onNodeWithTag("group-member-invite").assertDoesNotExist()
        compose.onNodeWithTag("group-member-add-friends").assertDoesNotExist()
    }

    private fun showSettings(currentUserId: String): Pair<InMemoryRoomRepository, String> {
        val repository = InMemoryRoomRepository()
        val room = runBlocking { repository.createGroup("Permissions", "Group description", listOf("member")) }
        val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository())
        compose.setContent {
            V4GroupsTestHost(viewModel, repository, currentUserId, GroupLandingPage.Settings, room.id)
        }
        compose.waitUntil(10_000) { viewModel.uiState.value.settings != null && !viewModel.uiState.value.isLoading }
        waitForTag("group-settings-screen")
        return repository to room.id
    }

    private fun waitForTag(tag: String) {
        compose.waitUntil(15_000) { runCatching { compose.onNodeWithTag(tag).assertIsDisplayed() }.isSuccess }
    }
}
