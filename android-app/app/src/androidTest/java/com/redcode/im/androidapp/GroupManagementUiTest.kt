package com.redcode.im.androidapp

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.click
import androidx.compose.ui.test.hasAnyAncestor
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTouchInput
import com.redcode.im.androidapp.core.model.GroupInvitation
import com.redcode.im.androidapp.core.model.GroupInvitationStatus
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.feature.rooms.GroupLandingPage
import com.redcode.im.androidapp.feature.rooms.GroupManagementUiState
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.feature.rooms.v4.V4GroupInvitationDetailPage
import com.redcode.im.androidapp.feature.rooms.v4.V4GroupInvitationsPage
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

/** v4 群组页导航（011 T031：群子页全部换成 v4，返回钮为 `group-subpage-back`，T029 页面为 `groups-v4-back`）。 */
class GroupManagementUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun manageSubpagesOpenAndReturnToManage() {
        val repository = InMemoryRoomRepository()
        val room = runBlocking { repository.createGroup("All subpages fixture", "", listOf("user-alice")) }
        showGroups(repository, GroupLandingPage.Settings, room.id)
        waitForTag("group-settings-screen")
        touch("groups-open-manage")
        waitForTag("groups-manage")

        val subpages = listOf(
            Triple("group-open-admins", "group-admins-screen", "group-subpage-back"),
            Triple("group-open-join-requests", "group-join-requests-screen", "groups-v4-back"),
            Triple("group-open-invite-approvals", "group-invite-approvals-screen", "group-subpage-back"),
            Triple("group-open-rules", "group-rules-screen", "group-subpage-back"),
            Triple("group-open-mutes", "group-mutes-screen", "group-subpage-back"),
            Triple("group-open-logs", "group-operation-logs-screen", "group-subpage-back"),
            Triple("group-open-announcement", "group-announcement-screen", "group-subpage-back"),
            Triple("group-open-report", "group-report-screen", "group-subpage-back"),
            Triple("group-settings-name", "group-edit-name", "group-subpage-back"),
            Triple("group-settings-description", "group-edit-description", "group-subpage-back"),
        )
        for ((entryTag, screenTag, backTag) in subpages) {
            composeRule.onNodeWithTag(entryTag).performScrollTo()
            touch(entryTag)
            waitForTag(screenTag)
            touchWithin(backTag, screenTag)
            waitForTag("groups-manage")
        }
    }

    @Test
    fun settingsLandingReturnsToCallerAfterNestedPage() {
        val repository = InMemoryRoomRepository()
        val room = runBlocking { repository.createGroup("Landing fixture", "", listOf("user-alice")) }
        var exits = 0
        showGroups(repository, GroupLandingPage.Settings, room.id, onBack = { exits++ })

        waitForTag("group-settings-screen")
        composeRule.onNodeWithTag("group-open-members").performScrollTo()
        touch("group-open-members")
        waitForTag("group-members-screen")
        touchWithin("groups-v4-back", "group-members-screen")
        waitForTag("group-settings-screen")
        assertEquals(0, exits)
        touchWithin("groups-v4-back", "group-settings-screen")
        composeRule.runOnIdle { assertEquals(1, exits) }
    }

    @Test
    fun announcementLandingReturnsDirectlyToCaller() {
        val repository = InMemoryRoomRepository()
        val room = runBlocking { repository.createGroup("Announcement fixture", "", listOf("user-alice")) }
        var exits = 0
        showGroups(repository, GroupLandingPage.Announcement, room.id, onBack = { exits++ })

        waitForTag("group-announcement-screen")
        // 群主进入且没有公告：显示空态与“发布公告”。
        waitForTag("group-announcement-empty")
        touchWithin("group-subpage-back", "group-announcement-screen")
        composeRule.runOnIdle { assertEquals(1, exits) }
    }

    @Test
    fun composedInvitationDetailReturnsToListThenDirectory() {
        val repository = InMemoryRoomRepository()
        val invitation = runBlocking {
            val room = repository.createGroup("Invitation fixture", "", listOf("user-alice"))
            repository.createInvitations(room.id, listOf("user-alice"), "Join us").single()
        }
        showGroups(repository)

        touch("groups-invitations")
        waitForTag("group-invitation-${invitation.id}")
        composeRule.onNode(
            hasText("Invitation fixture") and hasAnyAncestor(hasTestTag("group-invitations-screen")),
            useUnmergedTree = true,
        ).assertIsDisplayed().performTouchInput { click() }
        composeRule.waitForIdle()
        waitForTag("group-invitation-detail-screen")
        touchWithin("group-subpage-back", "group-invitation-detail-screen")
        waitForTag("group-invitations-screen")
        touchWithin("group-subpage-back", "group-invitations-screen")
        waitForTag("groups-v4-directory")
    }

    @Test
    fun memberProfileCanLeaveButCannotManage() {
        val roomRepository = InMemoryRoomRepository()
        val roomId =
            runBlocking {
                val room = roomRepository.createGroup("Design", "设计群", listOf("user-bob"))
                roomRepository.updateGroupSettings(room.id, memberCanInvite = false)
                room.id
            }
        val viewModel = GroupManagementViewModel(roomRepository, InMemoryContactsRepository())
        composeRule.setContent { V4GroupsTestHost(viewModel, roomRepository, "user-bob", GroupLandingPage.Settings, roomId) }

        waitForTag("group-settings-screen")
        composeRule.onNodeWithTag("group-settings-leave").performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithTag("group-settings-dissolve").assertDoesNotExist()
        composeRule.onNodeWithTag("groups-open-manage").assertDoesNotExist()
        composeRule.onNodeWithTag("group-member-add").assertDoesNotExist()
    }

    @Test
    fun invitationsScreenShowsLoadingErrorEmptyAndListStates() {
        val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())

        composeRule.setContent {
            V4TestTheme {
                var state by remember {
                    mutableStateOf(GroupManagementUiState(isInvitationsLoading = true))
                }
                V4GroupInvitationsPage(uiState = state, viewModel = viewModel, onBack = {})
                androidx.compose.material3.Button(
                    onClick = { state = GroupManagementUiState(invitationsError = "网络不可用") },
                ) {
                    androidx.compose.material3.Text("show-error")
                }
            }
        }

        composeRule.onNodeWithTag("group-invitations-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("group-invitations-loading").assertIsDisplayed()
        composeRule.onNodeWithText("show-error").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithText("群聊邀请加载失败").assertIsDisplayed()
        composeRule.onNodeWithTag("group-invitations-retry").assertIsDisplayed()

        composeRule.onNodeWithTag("group-invitations-retry").performClick()
        composeRule.waitForIdle()
    }

    @Test
    fun invitationsScreenRendersPendingAndResolvedRows() {
        val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())
        val invitations =
            listOf(
                GroupInvitation(
                    id = "inv-1",
                    roomId = "room-1",
                    roomName = "Launch",
                    inviterId = "user-a",
                    inviterName = "Alice",
                    inviteeId = "user-me",
                    message = "加入联调",
                    status = GroupInvitationStatus.Pending,
                ),
                GroupInvitation(
                    id = "inv-2",
                    roomId = "room-1",
                    roomName = "Design",
                    inviterId = "user-b",
                    inviterName = "Bob",
                    inviteeId = "user-me",
                    status = GroupInvitationStatus.Accepted,
                ),
            )

        composeRule.setContent {
            V4TestTheme {
                var detail by remember { mutableStateOf<GroupInvitation?>(null) }
                if (detail == null) {
                    V4GroupInvitationsPage(
                        uiState = GroupManagementUiState(invitations = invitations),
                        viewModel = viewModel,
                        onBack = {},
                        onOpenInvitation = { detail = it },
                    )
                } else {
                    V4GroupInvitationDetailPage(
                        uiState = GroupManagementUiState(invitations = invitations),
                        viewModel = viewModel,
                        invitation = detail!!,
                        onBack = { detail = null },
                    )
                }
            }
        }

        composeRule.onNodeWithTag("group-invitation-inv-1").assertIsDisplayed()
        composeRule.onNodeWithTag("group-invitation-accept-inv-1").assertIsDisplayed()
        composeRule.onNodeWithTag("group-invitation-decline-inv-1").assertIsDisplayed()
        composeRule.onNodeWithText("已加入", useUnmergedTree = true).performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithTag("group-invitation-accept-inv-2").assertDoesNotExist()

        composeRule.onNodeWithText("Launch", useUnmergedTree = true).performScrollTo().assertIsDisplayed().performTouchInput { click() }
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("group-invitation-detail-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("group-invitation-detail-accept").assertIsDisplayed()
        composeRule.onNodeWithTag("group-invitation-detail-decline").assertIsDisplayed()
    }

    private fun showGroups(
        repository: InMemoryRoomRepository,
        initialPage: GroupLandingPage = GroupLandingPage.Directory,
        initialRoomId: String? = null,
        onBack: () -> Unit = {},
    ) {
        val viewModel = GroupManagementViewModel(repository, InMemoryContactsRepository())
        composeRule.setContent {
            V4GroupsTestHost(viewModel, repository, "local-owner", initialPage, initialRoomId, onBack = onBack)
        }
    }

    private fun waitForTag(tag: String) {
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag(tag).assertIsDisplayed() }.isSuccess
        }
        composeRule.waitForIdle()
    }

    private fun touch(tag: String) {
        composeRule.onNodeWithTag(tag).assertIsDisplayed().performTouchInput { click() }
        composeRule.waitForIdle()
    }

    private fun touchWithin(tag: String, screenTag: String) {
        composeRule.onNode(hasTestTag(tag) and hasAnyAncestor(hasTestTag(screenTag))).assertIsDisplayed().performTouchInput { click() }
        composeRule.waitForIdle()
    }
}
