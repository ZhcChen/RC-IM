package com.redcode.im.androidapp.feature.rooms.v4

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.GroupAdmin
import com.redcode.im.androidapp.core.model.GroupInvitation
import com.redcode.im.androidapp.core.model.GroupInvitationStatus
import com.redcode.im.androidapp.core.model.GroupInviteApproval
import com.redcode.im.androidapp.core.model.GroupJoinRequest
import com.redcode.im.androidapp.core.model.GroupJoinStatus
import com.redcode.im.androidapp.core.model.GroupMute
import com.redcode.im.androidapp.core.model.GroupOperationLog
import com.redcode.im.androidapp.core.model.InviteApprovalStatus
import com.redcode.im.androidapp.core.model.JoinRequestStatus
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.contacts.ReportScreenshot
import com.redcode.im.androidapp.feature.contacts.ReportUiState
import com.redcode.im.androidapp.feature.rooms.GroupJoinError
import com.redcode.im.androidapp.feature.rooms.GroupJoinState
import com.redcode.im.androidapp.feature.rooms.GroupManagementUiState
import com.redcode.im.androidapp.feature.rooms.groupTime
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.v4.V4IconTint
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.ZoneOffset
import java.util.Locale
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class V4GroupManageModelsTest {
    private val utc: ZoneId = ZoneOffset.UTC

    // region 页态

    @Test
    fun phase_errorOnlyTakesOverWhenListIsEmpty() {
        assertEquals(V4GmPhase.Loading, V4GmPhase.resolve(isLoading = true, error = null, isEmpty = true))
        assertEquals(V4GmPhase.Failed("offline"), V4GmPhase.resolve(isLoading = false, error = "offline", isEmpty = true))
        assertEquals(V4GmPhase.Loading, V4GmPhase.resolve(isLoading = true, error = "offline", isEmpty = true))
        assertEquals(V4GmPhase.Loaded, V4GmPhase.resolve(isLoading = true, error = "offline", isEmpty = false))
        assertEquals(V4GmPhase.Loaded, V4GmPhase.resolve(isLoading = false, error = null, isEmpty = true))
    }

    @Test
    fun pageGate_loadingThenDetailsErrorThenSectionError() {
        assertEquals(V4GmPageGate.State.Loading, V4GmPageGate.resolve(true, mapOf("details" to "x"), "rules", hasRoom = true))
        assertEquals(V4GmPageGate.State.Error("broken"), V4GmPageGate.resolve(false, mapOf("details" to "broken", "rules" to "r"), "rules", hasRoom = true))
        assertEquals(V4GmPageGate.State.Error("r"), V4GmPageGate.resolve(false, mapOf("rules" to "r"), "rules", hasRoom = true))
        assertEquals(V4GmPageGate.State.Content, V4GmPageGate.resolve(false, mapOf("mutes" to "m"), "rules", hasRoom = true))
        assertEquals(V4GmPageGate.State.Content, V4GmPageGate.resolve(false, mapOf("rules" to "r"), null, hasRoom = true))
        assertEquals(V4GmPageGate.State.Loading, V4GmPageGate.resolve(false, emptyMap(), "rules", hasRoom = false))
    }

    // endregion

    // region 操作日志

    @Test
    fun logKind_mapsOperationsToCategoriesAndUnknownToSettings() {
        assertEquals(V4GroupLogFilter.Member, V4GroupLogKind.of("review_join_request").category)
        assertEquals(V4GroupLogFilter.Member, V4GroupLogKind.of("remove_member").category)
        assertEquals(V4IconTint.Red, V4GroupLogKind.of("remove_member").tint)
        assertEquals(V4GroupLogFilter.Admin, V4GroupLogKind.of("transfer_group_owner").category)
        assertEquals(V4GroupLogFilter.Admin, V4GroupLogKind.of("enable_global_mute").category)
        assertEquals(R.drawable.v4_ic_mic_off, V4GroupLogKind.of("mute_user").icon)
        assertEquals(V4GroupLogFilter.Settings, V4GroupLogKind.of("delete_rule").category)
        assertEquals(V4GroupLogKind(V4GroupLogFilter.Settings, R.drawable.v4_ic_settings, V4IconTint.Gray), V4GroupLogKind.of("something_new"))
    }

    @Test
    fun operationText_unknownTypeKeepsRawType() {
        assertEquals(R.string.group_log_transfer, v4GroupOperationLabelRes("transfer_group_owner"))
        assertNull(v4GroupOperationLabelRes("x_future"))
        assertEquals(AppText.string(R.string.group_operation_unknown, "x_future"), v4GroupOperationText("x_future"))
        assertEquals(AppText.string(R.string.group_log_mute), v4GroupOperationText("mute_user"))
    }

    @Test
    fun logItem_buildsNoteFromTargetAndRule() {
        val log = GroupOperationLog("l1", "r", "op", targetUserId = "u-target", operationType = "update_rule", createdAt = Instant.parse("2026-11-20T08:30:00Z"), ruleId = "rule-123456789")
        val item = V4GroupLogPresentation.item(log, "Owner", { "Name-$it" }, utc, Locale.US)
        assertEquals("Owner", item.actor)
        assertEquals(LocalDate.of(2026, 11, 20), item.day)
        assertEquals(
            listOf(AppText.string(R.string.group_log_target, "Name-u-target"), AppText.string(R.string.group_log_rule, AppText.string(R.string.group_rule_reference, "rule-123"))).joinToString(" · "),
            item.note,
        )
        assertEquals(V4GroupLogPresentation.timeText(log.createdAt!!, utc, Locale.US), item.time)
        val titled = V4GroupLogPresentation.item(log.copy(targetUserId = " ", ruleTitle = "No spam"), "Owner", { it }, utc)
        assertEquals(AppText.string(R.string.group_log_rule, "No spam"), titled.note)
        assertNull(V4GroupLogPresentation.item(log.copy(targetUserId = null, ruleId = null), "Owner", { it }, utc).note)
    }

    @Test
    fun logDays_filterThenGroupByDayInServerOrderWithUndatedLast() {
        fun log(id: String, type: String, at: String?) = GroupOperationLog(id, "r", "op", operationType = type, createdAt = at?.let(Instant::parse))
        val items =
            listOf(
                log("a", "mute_user", "2026-11-20T10:00:00Z"),
                log("b", "add_members", "2026-11-20T09:00:00Z"),
                log("c", "create_rule", "2026-11-19T23:00:00Z"),
                log("d", "appoint_admin", null),
                log("e", "remove_member", "2026-11-20T01:00:00Z"),
            ).map { V4GroupLogPresentation.item(it, "op", { it }, utc, Locale.US) }
        val all = V4GroupLogPresentation.days(items, V4GroupLogFilter.All, Locale.US)
        assertEquals(3, all.size)
        assertEquals(listOf("a", "b", "e"), all[0].items.map { it.id })
        assertEquals(V4GroupLogPresentation.dayText(LocalDate.of(2026, 11, 20), Locale.US), all[0].title)
        assertEquals(listOf("c"), all[1].items.map { it.id })
        assertEquals(AppText.string(R.string.v4_gm_logs_undated), all[2].title)
        val admin = V4GroupLogPresentation.days(items, V4GroupLogFilter.Admin, Locale.US)
        assertEquals(listOf(listOf("a"), listOf("d")), admin.map { day -> day.items.map { it.id } })
        assertEquals(listOf("b", "e"), V4GroupLogPresentation.days(items, V4GroupLogFilter.Member, Locale.US).flatMap { it.items }.map { it.id })
        assertTrue(V4GroupLogPresentation.days(emptyList(), V4GroupLogFilter.All).isEmpty())
    }

    @Test
    fun logEmptyAndLoadMoreLabels() {
        assertEquals(R.string.no_operation_logs, V4GroupLogPresentation.emptyTitleRes(hasAnyLogs = false))
        assertEquals(R.string.v4_gm_logs_filter_empty, V4GroupLogPresentation.emptyTitleRes(hasAnyLogs = true))
        assertEquals(R.string.v4_gm_logs_filter_empty_text, V4GroupLogPresentation.emptyTextRes(hasAnyLogs = true))
        assertEquals(R.string.v4_gm_logs_empty_text, V4GroupLogPresentation.emptyTextRes(hasAnyLogs = false))
        assertEquals(R.string.loading, V4GroupLogPresentation.loadMoreLabelRes(isLoading = true, error = "x"))
        assertEquals(R.string.group_retry, V4GroupLogPresentation.loadMoreLabelRes(isLoading = false, error = "x"))
        assertEquals(R.string.group_load_more, V4GroupLogPresentation.loadMoreLabelRes(isLoading = false, error = null))
    }

    // endregion

    // region 成员名 / 管理权限

    @Test
    fun memberName_prefersRemarkedMemberThenContactsThenUnknown() {
        val state =
            GroupManagementUiState(
                members = listOf(RoomMember("u1", "alice", nickname = "Alice")),
                contacts = listOf(Contact(userId = "u1", accountName = "alice", displayName = "Alice", remark = "Boss"), Contact(userId = "u2", accountName = "bob", displayName = "Bob")),
            )
        assertEquals("Boss", state.v4MemberName("u1"))
        assertEquals("Bob", state.v4MemberName("u2"))
        assertEquals(AppText.string(R.string.group_member_unknown, "12345678"), state.v4MemberName("user-0012345678"))
    }

    @Test
    fun canManage_ownerOrListedAdminOnly() {
        val room = RoomInfo("r", "G", ownerId = "owner")
        val state = GroupManagementUiState(selectedRoom = room, admins = listOf(GroupAdmin("a", "r", "admin", "owner")))
        assertTrue(state.v4CanManage("owner"))
        assertTrue(state.v4CanManage("admin"))
        assertFalse(state.v4CanManage("member"))
        assertFalse(GroupManagementUiState().v4CanManage("owner"))
    }

    // endregion

    // region 禁言

    @Test
    fun muteDetail_reasonDurationUntilAndForever() {
        val start = Instant.parse("2026-11-20T10:00:00Z")
        assertEquals(
            listOf(AppText.string(R.string.muted), AppText.string(R.string.group_mute_hours, 2), AppText.string(R.string.group_mute_until, groupTime(start.plusSeconds(7200)))).joinToString(" · "),
            V4GroupMutePresentation.detail(GroupMute("m", "r", "u", "o", reason = V4GroupMutePresentation.LEGACY_DEFAULT_REASON, muteDurationHours = 2, mutedAt = start)),
        )
        assertEquals(
            listOf("刷屏", AppText.string(R.string.group_mute_hours, 24)).joinToString(" · "),
            V4GroupMutePresentation.detail(GroupMute("m", "r", "u", "o", reason = " 刷屏 ", muteDurationHours = 24, mutedAt = null)),
        )
        assertEquals(
            listOf(AppText.string(R.string.muted), AppText.string(R.string.v4_gm_mute_forever_detail)).joinToString(" · "),
            V4GroupMutePresentation.detail(GroupMute("m", "r", "u", "o", muteDurationHours = 0)),
        )
    }

    @Test
    fun muteCandidates_excludeMutedAdminsSelfAndOwner() {
        val members =
            listOf(
                RoomMember("owner", "owner", role = "owner"),
                RoomMember("admin", "admin", role = "admin"),
                RoomMember("me", "me"),
                RoomMember("muted", "muted"),
                RoomMember("free", "free"),
            )
        val rows = V4GroupMemberRow.rows(members, "owner", setOf("admin"), emptyMap(), setOf("muted"), "me", adminOnly = false)
        assertEquals(listOf("free"), V4GroupMutePresentation.candidates(rows, setOf("muted"), setOf("admin"), "owner").map { it.userId })
    }

    // endregion

    // region 规则 / 公告

    @Test
    fun ruleRules_submitAndMoveBounds() {
        assertTrue(V4GroupRuleRules.canSubmit("t", "c", isSubmitting = false))
        assertFalse(V4GroupRuleRules.canSubmit(" ", "c", isSubmitting = false))
        assertFalse(V4GroupRuleRules.canSubmit("t", "\n", isSubmitting = false))
        assertFalse(V4GroupRuleRules.canSubmit("t", "c", isSubmitting = true))
        assertFalse(V4GroupRuleRules.canMoveUp(0))
        assertTrue(V4GroupRuleRules.canMoveUp(1))
        assertTrue(V4GroupRuleRules.canMoveDown(0, 2))
        assertFalse(V4GroupRuleRules.canMoveDown(1, 2))
        assertFalse(V4GroupRuleRules.canMoveDown(0, 1))
    }

    @Test
    fun contentViews_editOnlyForManagers() {
        assertEquals(V4GmContentView.Empty, V4GmContentViews.rules(isEmpty = true, canManage = true, editing = false))
        assertEquals(V4GmContentView.Edit, V4GmContentViews.rules(isEmpty = true, canManage = true, editing = true))
        assertEquals(V4GmContentView.Empty, V4GmContentViews.rules(isEmpty = true, canManage = false, editing = true))
        assertEquals(V4GmContentView.View, V4GmContentViews.rules(isEmpty = false, canManage = false, editing = true))
        assertEquals(V4GmContentView.Empty, V4GmContentViews.announcement("  ", canManage = false, editing = false))
        assertEquals(V4GmContentView.View, V4GmContentViews.announcement("hi", canManage = true, editing = false))
        assertEquals(V4GmContentView.Edit, V4GmContentViews.announcement(null, canManage = true, editing = true))
    }

    @Test
    fun announcementRules_publishAndCounter() {
        assertTrue(V4GroupAnnouncementRules.canPublish("hello", isSubmitting = false))
        assertFalse(V4GroupAnnouncementRules.canPublish("   ", isSubmitting = false))
        assertFalse(V4GroupAnnouncementRules.canPublish("hello", isSubmitting = true))
        assertEquals("5/500", V4GroupAnnouncementRules.counter("hello"))
    }

    // endregion

    // region 管理员

    @Test
    fun admins_ownerCanActOnAdminsAndCandidatesButNotSelf() {
        val members =
            listOf(
                RoomMember("owner", "owner", role = "owner"),
                RoomMember("admin", "admin", role = "admin"),
                RoomMember("member", "member"),
            )
        val adminIds = setOf("owner", "admin")
        val rows = V4GroupMemberRow.rows(members, "owner", adminIds, emptyMap(), emptySet(), "owner", adminOnly = false)
        val model = V4GroupAdminsModel.make(rows, "owner", adminIds, "owner")
        assertEquals("owner", model.owner?.userId)
        assertEquals(listOf("admin"), model.admins.map { it.userId })
        assertEquals(listOf("member"), model.candidates.map { it.userId })
        assertTrue(model.canAppoint)
        assertEquals(listOf(V4AdminAction.Transfer, V4AdminAction.RemoveAdmin), model.adminActions(model.admins.single()))
        assertTrue(model.adminActions(model.owner!!).isEmpty())
        assertEquals(listOf(V4CandidateAction.Appoint, V4CandidateAction.Transfer), model.candidateActions(model.candidates.single()))
    }

    @Test
    fun admins_nonOwnerIsReadOnlyAndOwnerNeverListedAsAdmin() {
        val members = listOf(RoomMember("alice", "alice", role = "owner"), RoomMember("bob", "bob"))
        val rows = V4GroupMemberRow.rows(members, "alice", setOf("alice"), emptyMap(), emptySet(), "bob", adminOnly = false)
        val model = V4GroupAdminsModel.make(rows, "alice", setOf("alice"), "bob")
        assertTrue(model.admins.isEmpty())
        assertFalse(model.canAppoint)
        assertTrue(model.candidateActions(model.candidates.single()).isEmpty())
        assertEquals(GroupMemberRole.Owner, model.owner?.role)
    }

    // endregion

    // region 审批

    @Test
    fun approvalFilter_appliesStatusAndCounts() {
        fun approval(id: String, status: InviteApprovalStatus, reason: String? = null) =
            GroupInviteApproval(id, "r", "u1", "Alice", "u2", "Bob", status = status, rejectReason = reason)
        val list = listOf(approval("1", InviteApprovalStatus.Pending), approval("2", InviteApprovalStatus.Approved), approval("3", InviteApprovalStatus.Rejected, " spam "), approval("4", InviteApprovalStatus.Pending, "x"))
        assertEquals(listOf("1", "4"), V4GroupApprovalFilter.Pending.apply(list).map { it.id })
        assertEquals(listOf("2"), V4GroupApprovalFilter.Approved.apply(list).map { it.id })
        assertEquals(listOf("3"), V4GroupApprovalFilter.Rejected.apply(list).map { it.id })
        assertEquals(4, V4GroupApprovalFilter.All.count(list))
        assertEquals(2, V4GroupApprovalFilter.Pending.count(list))
        assertEquals("spam", V4GroupApprovalRules.rejectReason(list[2]))
        assertNull(V4GroupApprovalRules.rejectReason(list[3]))
        assertEquals(200, V4GroupApprovalRules.clampReason("a".repeat(250)).length)
        assertEquals(R.string.group_request_rejected, v4ApprovalStatusRes(InviteApprovalStatus.Rejected))
        assertEquals(R.string.v4_gm_logs_all, V4GroupApprovalFilter.All.titleRes)
    }

    // endregion

    // region 群邀请

    @Test
    fun invitations_splitPendingFirstAndFallbackNames() {
        fun invitation(id: String, status: GroupInvitationStatus, roomName: String? = "Room", inviter: String? = "Ana") =
            GroupInvitation(id = id, roomId = "room-$id", roomName = roomName, inviterId = "inviter-$id", inviterName = inviter, inviteeId = "me", status = status)
        val list = listOf(invitation("1", GroupInvitationStatus.Accepted), invitation("2", GroupInvitationStatus.Pending), invitation("3", GroupInvitationStatus.Expired), invitation("4", GroupInvitationStatus.Pending, roomName = " ", inviter = null))
        val (pending, done) = V4GroupInvitationSections.split(list)
        assertEquals(listOf("2", "4"), pending.map { it.id })
        assertEquals(listOf("1", "3"), done.map { it.id })
        assertEquals("room-4", V4GroupInvitationSections.roomName(list[3]))
        assertEquals("inviter-4", V4GroupInvitationSections.inviterName(list[3]))
        assertEquals("Room", V4GroupInvitationSections.roomName(list[0]))
        assertEquals(R.string.invitation_expired, v4InvitationStatusRes(GroupInvitationStatus.Expired))
        assertEquals(V4GxTagKind.Owner, v4InvitationTagKind(GroupInvitationStatus.Pending))
        assertEquals(V4GxTagKind.Admin, v4InvitationTagKind(GroupInvitationStatus.Accepted))
        assertEquals(V4GxTagKind.Plain, v4InvitationTagKind(GroupInvitationStatus.Declined))
    }

    // endregion

    // region 举报

    @Test
    fun reportForm_missingFieldsInViewModelOrder() {
        val shot = listOf(ReportScreenshot("k", "a.png"))
        assertEquals(R.string.g2_report_pick_reason, V4GroupReportForm.missingRes(ReportUiState()))
        assertEquals(R.string.g2_report_fill_detail, V4GroupReportForm.missingRes(ReportUiState(reason = "其他", detail = " ")))
        // 019 FR-033：不附带聊天记录时截图必填；默认附带记录时截图可选。
        assertEquals(R.string.g2_report_add_screenshot, V4GroupReportForm.missingRes(ReportUiState(reason = "其他", detail = "d", includeRecentMessages = false)))
        assertNull(V4GroupReportForm.missingRes(ReportUiState(reason = "其他", detail = "d")))
        assertTrue(ReportUiState(reason = "其他", detail = "d").canSubmit)
        assertFalse(ReportUiState(reason = "其他", detail = "d", includeRecentMessages = false).canSubmit)
        assertEquals(R.string.g2_report_wait_upload, V4GroupReportForm.missingRes(ReportUiState(reason = "其他", detail = "d", screenshots = shot, isUploading = true)))
        val ready = ReportUiState(reason = "其他", detail = "d", screenshots = shot)
        assertNull(V4GroupReportForm.missingRes(ready))
        assertTrue(ready.canSubmit)
        assertEquals(listOf("垃圾广告", "欺诈风险", "违法内容", "其他"), V4GroupReportForm.REASONS.map { it.second })
        assertTrue(V4GroupReportForm.canAddScreenshot(ready))
        assertFalse(V4GroupReportForm.canAddScreenshot(ready.copy(screenshots = List(4) { ReportScreenshot("$it", "$it") })))
        assertFalse(V4GroupReportForm.canAddScreenshot(ready.copy(isUploading = true)))
        assertEquals("1/500", V4GroupReportForm.counter("d"))
    }

    // endregion

    // region 按群 ID 加群

    private val room = RoomInfo("2f0c3c3e-3f19-4c7a-9a59-111111111111", "Mall")

    private fun request(status: JoinRequestStatus) = GroupJoinRequest("q", room.id, "me", status = status)

    @Test
    fun join_errorAndLookupLabels() {
        assertEquals(R.string.group_join_invalid_id, V4GroupJoinPresentation.errorRes(GroupJoinError.InvalidId))
        assertEquals(R.string.network_request_timeout, V4GroupJoinPresentation.errorRes(GroupJoinError.Timeout))
        assertEquals(R.string.service_unavailable, V4GroupJoinPresentation.errorRes(GroupJoinError.Unavailable))
        assertEquals(R.string.network_unstable, V4GroupJoinPresentation.errorRes(GroupJoinError.Connection))
        assertEquals(R.string.group_join_failed, V4GroupJoinPresentation.errorRes(GroupJoinError.Failed))
        assertEquals(R.string.group_join_lookup, V4GroupJoinPresentation.lookupLabelRes(GroupJoinState()))
        assertEquals(R.string.loading, V4GroupJoinPresentation.lookupLabelRes(GroupJoinState(isLoading = true)))
        assertEquals(R.string.group_join_refresh, V4GroupJoinPresentation.lookupLabelRes(GroupJoinState(status = GroupJoinStatus(room, isMember = false, joinApprovalRequired = false))))
    }

    @Test
    fun join_memberDirectAndReviewFlows() {
        val member = GroupJoinStatus(room, isMember = true, joinApprovalRequired = true)
        assertEquals(V4GroupJoinAction.OpenChat, V4GroupJoinPresentation.action(member))
        assertEquals(R.string.group_join_member_hint, V4GroupJoinPresentation.hintRes(member))
        assertEquals(R.string.group_join_open, V4GroupJoinPresentation.actionLabelRes(GroupJoinState(), member))

        val direct = GroupJoinStatus(room, isMember = false, joinApprovalRequired = false)
        assertEquals(V4GroupJoinAction.Join, V4GroupJoinPresentation.action(direct))
        assertEquals(R.string.group_join_direct_hint, V4GroupJoinPresentation.hintRes(direct))
        assertFalse(V4GroupJoinPresentation.canApply(direct))
        assertEquals(R.string.group_join_title, V4GroupJoinPresentation.actionLabelRes(GroupJoinState(), direct))

        val review = GroupJoinStatus(room, isMember = false, joinApprovalRequired = true)
        assertTrue(V4GroupJoinPresentation.canApply(review))
        assertNull(V4GroupJoinPresentation.hintRes(review))
        assertEquals(V4GroupJoinAction.Apply, V4GroupJoinPresentation.action(review))
        assertEquals(R.string.group_join_apply, V4GroupJoinPresentation.actionLabelRes(GroupJoinState(), review))
        assertEquals(R.string.submitting, V4GroupJoinPresentation.actionLabelRes(GroupJoinState(isSubmitting = true), review))
    }

    @Test
    fun join_pendingApprovedAndRejectedRequests() {
        val pending = GroupJoinStatus(room, isMember = false, joinApprovalRequired = true, request = request(JoinRequestStatus.Pending))
        assertNull(V4GroupJoinPresentation.action(pending))
        assertFalse(V4GroupJoinPresentation.canApply(pending))
        assertEquals(R.string.group_join_pending_hint, V4GroupJoinPresentation.hintRes(pending))

        val approved = pending.copy(request = request(JoinRequestStatus.Approved))
        assertEquals(V4GroupJoinAction.Join, V4GroupJoinPresentation.action(approved))
        assertTrue(V4GroupJoinPresentation.showLater(approved))
        assertFalse(V4GroupJoinPresentation.showLater(approved.copy(isMember = true)))
        assertEquals(R.string.group_join_approved_hint, V4GroupJoinPresentation.hintRes(approved))

        val rejected = pending.copy(request = request(JoinRequestStatus.Rejected))
        assertTrue(V4GroupJoinPresentation.canApply(rejected))
        assertTrue(V4GroupJoinPresentation.hintIsError(rejected))
        assertFalse(V4GroupJoinPresentation.hintIsError(rejected.copy(isMember = true)))
        assertEquals(R.string.group_join_reapply, V4GroupJoinPresentation.actionLabelRes(GroupJoinState(), rejected))
        assertEquals(R.string.group_request_rejected, V4GroupJoinPresentation.hintRes(rejected))
    }

    // endregion

    @Test
    fun textEdit_blankOnlyWhenAllowed() {
        assertTrue(V4GroupTextEditRules.canSave("", allowBlank = true, isSubmitting = false))
        assertFalse(V4GroupTextEditRules.canSave(" ", allowBlank = false, isSubmitting = false))
        assertTrue(V4GroupTextEditRules.canSave("Name", allowBlank = false, isSubmitting = false))
        assertFalse(V4GroupTextEditRules.canSave("Name", allowBlank = false, isSubmitting = true))
    }
}
