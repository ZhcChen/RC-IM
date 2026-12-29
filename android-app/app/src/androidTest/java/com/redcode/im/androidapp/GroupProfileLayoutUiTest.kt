package com.redcode.im.androidapp

import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.test.assertHeightIsAtLeast
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertTextEquals
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performSemanticsAction
import androidx.compose.ui.text.TextLayoutResult
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.feature.rooms.GroupLandingPage
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** v4 群资料页（011 T029 / T031）：普通成员只读完整简介、成员入口可点、群列表行进入聊天。 */
class GroupProfileLayoutUiTest {
    @get:Rule val compose = createComposeRule()

    @Test
    fun ordinaryMemberCanReadCompleteDescriptionWithoutEditableFields() {
        val description = "这是面向全体成员的群介绍，包含入群须知、讨论范围和协作方式。".repeat(4)
        showProfile(description = description, currentUserId = "member")

        compose.onNodeWithTag("group-description-readonly").performScrollTo().assertIsDisplayed()
        compose.onNodeWithTag("groups-profile-edit").assertDoesNotExist()
        compose.onNodeWithTag("groups-open-manage").assertDoesNotExist()
        compose.onNodeWithTag("group-settings-save").assertDoesNotExist()
        val layouts = mutableListOf<TextLayoutResult>()
        compose.onNodeWithText(description, useUnmergedTree = true)
            .assertTextEquals(description)
            .performSemanticsAction(SemanticsActions.GetTextLayoutResult) { it(layouts) }
        assertTrue("Description must produce a text layout", layouts.isNotEmpty())
        assertFalse("Members must be able to read the full description", layouts.single().hasVisualOverflow)
        captureUiAlignmentEvidence("group-member-profile-fixture")
    }

    @Test
    fun memberPreviewAndEntryAreShownAndEntryOpensMembers() {
        showProfile(currentUserId = "local-owner")

        compose.onNodeWithTag("group-member-preview").performScrollTo().assertIsDisplayed()
        val members = compose.onNodeWithTag("group-open-members")
        members.performScrollTo().assertIsDisplayed().assertHeightIsAtLeast(44.dp)
        captureUiAlignmentEvidence("group-owner-profile-fixture")
        members.performClick()
        waitForTag("group-members-screen")
    }

    @Test
    fun directoryRowOpensGroupChat() {
        val repository = InMemoryRoomRepository()
        val room = runBlocking {
            repository.createGroup("A long group name that should not push settings off screen", "Directory description", listOf("alice"))
        }
        val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository())
        var chatOpened: String? = null
        compose.setContent {
            V4GroupsTestHost(viewModel, repository, "local-owner", onOpenGroupChat = { chatOpened = it.id })
        }
        val row = compose.onNodeWithTag("open-group-chat-${room.id}")
        compose.waitUntil(15_000) { runCatching { row.assertIsDisplayed() }.isSuccess }
        row.assertHeightIsAtLeast(48.dp)
        captureUiAlignmentEvidence("group-directory-fixture")
        row.performClick()
        compose.runOnIdle { assertTrue("Directory row must open the group chat", chatOpened == room.id) }
    }

    private fun showProfile(description: String = "Group description", currentUserId: String) {
        val repository = InMemoryRoomRepository()
        val room = runBlocking { repository.createGroup("Profile", description, listOf("member")) }
        val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository())
        compose.setContent {
            V4GroupsTestHost(viewModel, repository, currentUserId, GroupLandingPage.Settings, room.id)
        }
        compose.waitUntil(15_000) { viewModel.uiState.value.selectedRoom != null && !viewModel.uiState.value.isLoading }
        waitForTag("group-settings-screen")
    }

    private fun waitForTag(tag: String) {
        compose.waitUntil(15_000) { runCatching { compose.onNodeWithTag(tag).assertIsDisplayed() }.isSuccess }
    }
}
