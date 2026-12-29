package com.redcode.im.androidapp

import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.reports.InMemoryReportRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.core.model.GroupAdmin
import com.redcode.im.androidapp.core.model.GroupMute
import com.redcode.im.androidapp.core.model.GroupOperationLog
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.feature.contacts.ReportViewModel
import com.redcode.im.androidapp.feature.rooms.*
import com.redcode.im.androidapp.feature.rooms.v4.V4GroupAdminsPage
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

class GroupManagementActionsUiTest {
    @get:Rule val compose = createComposeRule()

    private fun show(repository: RoomRepository, roomId: String): GroupManagementViewModel {
        val vm = GroupManagementViewModel(repository, InMemoryContactsRepository())
        val report = ReportViewModel(InMemoryReportRepository())
        compose.setContent {
            V4GroupsTestHost(vm, repository, "local-owner", GroupLandingPage.Settings, roomId, reportViewModel = report)
        }
        compose.waitUntil(15_000) { runCatching { compose.onNodeWithTag("group-settings-screen").assertIsDisplayed() }.isSuccess }
        // v4：管理入口在群资料页的“群管理”里。
        compose.onNodeWithTag("groups-open-manage").performScrollTo().performClick()
        compose.waitUntil(15_000) { runCatching { compose.onNodeWithTag("groups-manage").assertIsDisplayed() }.isSuccess }
        return vm
    }

    private fun withAdmin(base: InMemoryRoomRepository, roomId: String): RoomRepository =
        object : RoomRepository by base {
            override suspend fun listAdmins(roomId: String) =
                listOf(GroupAdmin("admin", roomId, "user-alice", "local-owner"))
        }

    @Test fun administratorTransferRequiresConfirmationAndCancelDoesNotWrite() {
        val repo = InMemoryRoomRepository()
        val room = runBlocking {
            repo.createGroup("Transfer", "", listOf("user-alice")).also { repo.appointAdmin(it.id, "user-alice") }
        }
        show(withAdmin(repo, room.id), room.id)
        compose.onNodeWithTag("group-open-admins").performScrollTo().performClick()
        // v4：点管理员行弹出操作菜单（转让群主 / 撤销管理员），转让前仍需确认。
        compose.onNodeWithTag("group-admin-row-user-alice").performScrollTo().performClick()
        compose.onNodeWithText("转让群主").performClick()
        compose.onNodeWithText("确定将群主转让给 user-alice？你将失去群主权限。").assertIsDisplayed()
        compose.onNodeWithText("取消").performClick()
        assertEquals("local-owner", runBlocking { repo.getRoom(room.id) }?.ownerId)
        compose.onNodeWithTag("group-admin-row-user-alice").performClick()
        compose.onNodeWithText("转让群主").performClick()
        compose.onNodeWithTag("group-transfer-confirm").performClick()
        compose.waitUntil(15_000) { runBlocking { repo.getRoom(room.id) }?.ownerId == "user-alice" }
    }

    @Test fun currentOwnerIsNotShownAsRemovableAdministrator() {
        val roomId = "room-after-transfer"
        val state = GroupManagementUiState(
            selectedRoom = RoomInfo(roomId, "Transferred", ownerId = "user-alice"),
            members = listOf(RoomMember("user-alice", "Alice", role = "owner")),
            admins = listOf(GroupAdmin("admin-alice", roomId, "user-alice", "local-owner")),
        )
        val viewModel = GroupManagementViewModel(InMemoryRoomRepository(), InMemoryContactsRepository())

        compose.setContent {
            V4TestTheme {
                V4GroupAdminsPage(state, viewModel, "user-alice", "token", null, {})
            }
        }

        compose.onNodeWithTag("group-admins-screen").assertIsDisplayed()
        // 群主本人只作为群主列出，没有转让 / 撤销菜单。
        compose.onNodeWithTag("group-admin-row-user-alice").assertIsDisplayed().performClick()
        compose.onNodeWithText("撤销管理员").assertDoesNotExist()
        compose.onNodeWithTag("group-admins-empty").assertIsDisplayed()
    }

    @Test fun mutePickerUsesV4DurationsAndExcludesOwnerAndAdministrator() {
        val repo = InMemoryRoomRepository()
        val room = runBlocking {
            repo.createGroup("Mute", "", listOf("user-alice", "user-bob")).also { repo.appointAdmin(it.id, "user-alice") }
        }
        var selectedDuration: Int? = null
        val repository = object : RoomRepository by withAdmin(repo, room.id) {
            override suspend fun muteUser(roomId: String, userId: String, reason: String?, muteDurationHours: Int?): GroupMute {
                org.junit.Assert.assertNull(reason)
                selectedDuration = muteDurationHours
                return GroupMute("mute", roomId, userId, "local-owner", reason, muteDurationHours ?: 1)
            }
            override suspend fun listMutes(roomId: String) = emptyList<GroupMute>()
        }
        show(repository, room.id)
        compose.onNodeWithTag("group-open-mutes").performScrollTo().performClick()
        compose.onNodeWithTag("groups-mutes-add-open").performScrollTo().performClick()
        compose.onNodeWithTag("group-mute-member-local-owner").assertDoesNotExist()
        compose.onNodeWithTag("group-mute-member-user-alice").assertDoesNotExist()
        compose.onNodeWithTag("group-mute-member-user-bob").performScrollTo().performClick()
        // 与 T029 成员菜单一致：1 小时 / 1 天 / 7 天 / 30 天 / 永久。
        compose.onNodeWithText(com.redcode.im.androidapp.feature.rooms.v4.v4MuteDurationLabel(1)).assertIsDisplayed()
        compose.onNodeWithText(com.redcode.im.androidapp.feature.rooms.v4.v4MuteDurationLabel(24)).performClick()
        compose.waitUntil(15_000) { selectedDuration == 24 }
    }

    @Test fun rulesCanBeEditedAndPersistentlyReordered() {
        val repo = InMemoryRoomRepository()
        val room = runBlocking { repo.createGroup("Rules", "", listOf("user-alice")) }
        val first = runBlocking { repo.createRule(room.id, "First", "Original") }
        val second = runBlocking { repo.createRule(room.id, "Second", "Content") }
        show(repo, room.id)
        compose.onNodeWithTag("group-open-rules").performScrollTo().performClick()
        compose.onNodeWithTag("groups-rules-edit").performClick()
        compose.onNodeWithTag("group-rule-up-${first.id}").performScrollTo().assertIsNotEnabled()
        compose.onNodeWithTag("group-rule-edit-${first.id}").performScrollTo().performClick()
        compose.onNodeWithTag("group-rule-title-input").performScrollTo().performTextReplacement("Edited")
        compose.onNodeWithTag("group-rule-add").performScrollTo().performClick()
        compose.waitUntil(15_000) { runBlocking { repo.listRules(room.id) }.any { it.title == "Edited" } }
        compose.onNodeWithTag("group-rule-up-${second.id}").performScrollTo().performClick()
        compose.waitUntil(15_000) { runBlocking { repo.listRules(room.id) }.first().id == second.id }
        compose.onNodeWithTag("group-rule-toggle-${second.id}").performScrollTo().performClick()
        compose.waitUntil(15_000) { runBlocking { repo.listRules(room.id) }.first { it.id == second.id }.isActive.not() }
        compose.onNodeWithTag("group-rule-toggle-${second.id}").assertTextEquals("启用")
    }

    @Test fun reportUsesLoadedMemberCount() {
        val repo = InMemoryRoomRepository()
        val room = runBlocking { repo.createGroup("Count", "", listOf("user-alice")) }
        show(repo, room.id)
        compose.onNodeWithTag("group-open-report").performScrollTo().performClick()
        compose.onNodeWithTag("group-report-member-count").assertTextEquals("2 位成员")
    }

    @Test fun operationLogsRetryRecoversFromInitialLoadFailure() {
        val base = InMemoryRoomRepository()
        val room = runBlocking { base.createGroup("Logs", "", listOf("user-alice")) }
        val cursors = mutableListOf<String?>()
        var calls = 0
        val repository = object : RoomRepository by base {
            override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?): com.redcode.im.androidapp.core.model.GroupOperationLogPage {
                cursors += cursor
                calls++
                if (calls == 1) error("offline")
                val logs = (0 until limit).map { index ->
                    GroupOperationLog("recovered-log-$index", roomId, "local-owner", operationType = "create_rule")
                }
                return com.redcode.im.androidapp.core.model.GroupOperationLogPage(logs, "next-page", true)
            }
        }
        val vm = show(repository, room.id)
        compose.onNodeWithTag("group-open-logs").performScrollTo().performClick()
        compose.waitUntil(15_000) { vm.uiState.value.logsError == "offline" }
        // 列表为空时整页错误态，重试按钮沿用 group-logs-load-more。
        compose.onNodeWithTag("group-logs-load-more").assertIsDisplayed().performClick()
        compose.waitUntil(15_000) {
            vm.uiState.value.logsError == null && vm.uiState.value.logs.any { it.id == "recovered-log-0" }
        }
        assertEquals(listOf<String?>(null, null), cursors)
        assertEquals(20, vm.uiState.value.logs.size)
        assertEquals(true, vm.uiState.value.canLoadMoreLogs)
        compose.onNodeWithText("offline").assertDoesNotExist()
    }
}
