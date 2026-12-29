package com.redcode.im.androidapp.feature.rooms.v4

import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.GroupInvitation
import com.redcode.im.androidapp.core.model.GroupInvitationStatus
import com.redcode.im.androidapp.core.model.GroupInviteApproval
import com.redcode.im.androidapp.core.model.GroupJoinStatus
import com.redcode.im.androidapp.core.model.GroupMute
import com.redcode.im.androidapp.core.model.GroupOperationLog
import com.redcode.im.androidapp.core.model.InviteApprovalStatus
import com.redcode.im.androidapp.core.model.JoinRequestStatus
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.contacts.ReportUiState
import com.redcode.im.androidapp.feature.rooms.GroupJoinError
import com.redcode.im.androidapp.feature.rooms.GroupManagementUiState
import com.redcode.im.androidapp.feature.rooms.memberLabel
import com.redcode.im.androidapp.feature.rooms.GroupJoinState
import com.redcode.im.androidapp.feature.rooms.groupTime
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.v4.V4IconTint
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle
import java.util.Locale

// v4 群管理子页（011 T031 Android，口径与 iOS `V4GroupManageModels.swift` 一致）的纯逻辑：公告 / 规则页态、
// 管理员可操作项、禁言说明与候选、操作日志分类筛选与按天分组、邀请审批筛选、群邀请收件箱分栏、
// 举报原因校验、按群 ID 加群的状态与按钮、空 / 错 / 加载态选择。请求与权限判断仍走 GroupManagementViewModel。

// region 页态

/** 列表页态：首次加载、加载失败（无数据时整页错误）、已加载；已有数据时错误只在底部提示。 */
sealed interface V4GmPhase {
    data object Loading : V4GmPhase

    data class Failed(val message: String) : V4GmPhase

    data object Loaded : V4GmPhase

    companion object {
        fun resolve(isLoading: Boolean, error: String?, isEmpty: Boolean): V4GmPhase {
            if (!isEmpty) return Loaded
            if (isLoading) return Loading
            if (error != null) return Failed(error)
            return Loaded
        }
    }
}

/**
 * 群子页的整页加载态（v3 `GroupSubpageScaffold` 同口径）：选中群加载中 → 加载；群详情或本页分区出错 → 错误；
 * 否则显示内容。
 */
object V4GmPageGate {
    sealed interface State {
        data object Loading : State

        data class Error(val message: String) : State

        data object Content : State
    }

    fun resolve(isLoading: Boolean, sectionErrors: Map<String, String>, section: String?, hasRoom: Boolean): State =
        when {
            isLoading -> State.Loading
            sectionErrors["details"] != null -> State.Error(sectionErrors.getValue("details"))
            section != null && sectionErrors[section] != null -> State.Error(sectionErrors.getValue(section))
            !hasRoom -> State.Loading
            else -> State.Content
        }
}

// endregion

// region 成员名

/** 成员显示名（与 v3 `groupMemberName` 同口径）：群成员（备注优先）> 备注 > 联系人名 > “成员（id 后 8 位）”。 */
fun GroupManagementUiState.v4MemberName(userId: String): String =
    members.firstOrNull { it.userId == userId }?.let { memberLabel(it).primary }
        ?: memberRemarks[userId]
        ?: contacts.firstOrNull { it.userId == userId }?.displayName
        ?: AppText.string(R.string.group_member_unknown, userId.takeLast(8))

/** 群管理权限（v3 子页同口径）：群主或在管理员列表里。 */
fun GroupManagementUiState.v4CanManage(currentUserId: String): Boolean {
    val room = selectedRoom ?: return false
    return currentUserId == room.ownerId || admins.any { it.adminId == currentUserId }
}

// endregion

// region 操作日志

/** 操作日志筛选（原型 `viewLogs` 的分段：全部 / 成员 / 管理 / 设置）。 */
enum class V4GroupLogFilter(@param:StringRes val titleRes: Int) {
    All(R.string.v4_gm_logs_all),
    Member(R.string.v4_gm_logs_member),
    Admin(R.string.v4_gm_logs_admin),
    Settings(R.string.v4_gm_logs_settings),
}

/** 日志类型 → 分类、图标与色块（原型 `LOG_TYPES`）。未知类型归“设置”、灰色。 */
data class V4GroupLogKind(val category: V4GroupLogFilter, @param:DrawableRes val icon: Int, val tint: V4IconTint) {
    companion object {
        fun of(operation: String): V4GroupLogKind =
            when (operation) {
                "review_join_request", "respond_to_invitation" -> V4GroupLogKind(V4GroupLogFilter.Member, R.drawable.v4_ic_user_check, V4IconTint.Green)
                "add_members" -> V4GroupLogKind(V4GroupLogFilter.Member, R.drawable.v4_ic_user_plus, V4IconTint.Teal)
                "create_invitations" -> V4GroupLogKind(V4GroupLogFilter.Member, R.drawable.v4_ic_user_plus, V4IconTint.Blue)
                "remove_member" -> V4GroupLogKind(V4GroupLogFilter.Member, R.drawable.v4_ic_user_minus, V4IconTint.Red)
                "appoint_admin", "remove_admin", "transfer_group_owner" -> V4GroupLogKind(V4GroupLogFilter.Admin, R.drawable.v4_ic_crown, V4IconTint.Yellow)
                "mute_user", "unmute_user", "enable_global_mute", "disable_global_mute" -> V4GroupLogKind(V4GroupLogFilter.Admin, R.drawable.v4_ic_mic_off, V4IconTint.Orange)
                "create_rule", "update_rule", "delete_rule" -> V4GroupLogKind(V4GroupLogFilter.Settings, R.drawable.v4_ic_rules, V4IconTint.Indigo)
                else -> V4GroupLogKind(V4GroupLogFilter.Settings, R.drawable.v4_ic_settings, V4IconTint.Gray)
            }
    }
}

/** 操作类型的文案资源；未知类型返回 null（调用方用 `group_operation_unknown` 带原始类型）。 */
@StringRes
fun v4GroupOperationLabelRes(operation: String): Int? =
    when (operation) {
        "update_group_settings" -> R.string.group_log_settings
        "create_rule" -> R.string.group_log_rule_create
        "update_rule" -> R.string.group_log_rule_update
        "delete_rule" -> R.string.group_log_rule_delete
        "review_join_request" -> R.string.group_log_review
        "create_invitations" -> R.string.group_log_invite
        "respond_to_invitation" -> R.string.group_log_invite_response
        "add_members" -> R.string.group_log_add
        "remove_member" -> R.string.group_log_remove
        "appoint_admin" -> R.string.group_log_admin_add
        "remove_admin" -> R.string.group_log_admin_remove
        "mute_user" -> R.string.group_log_mute
        "unmute_user" -> R.string.group_log_unmute
        "enable_global_mute" -> R.string.group_log_mute_all
        "disable_global_mute" -> R.string.group_log_unmute_all
        "transfer_group_owner" -> R.string.group_log_transfer
        else -> null
    }

fun v4GroupOperationText(operation: String): String =
    v4GroupOperationLabelRes(operation)?.let { AppText.string(it) } ?: AppText.string(R.string.group_operation_unknown, operation)

data class V4GroupLogItem(
    val id: String,
    val kind: V4GroupLogKind,
    /** 操作人显示名（粗体）。 */
    val actor: String,
    val text: String,
    /** 对象成员 / 规则说明；没有时为 null。 */
    val note: String?,
    val time: String,
    /** 所在日期（本地时区）；没有时间的记录为 null，归到“无日期”一组。 */
    val day: LocalDate?,
)

data class V4GroupLogDay(val title: String, val items: List<V4GroupLogItem>)

object V4GroupLogPresentation {
    fun item(
        log: GroupOperationLog,
        actorName: String,
        targetName: (String) -> String,
        zone: ZoneId = ZoneId.systemDefault(),
        locale: Locale = Locale.getDefault(),
    ): V4GroupLogItem {
        val ruleLabel = log.ruleTitle?.takeIf { it.isNotBlank() } ?: log.ruleId?.let { AppText.string(R.string.group_rule_reference, it.take(8)) }
        val note =
            listOfNotNull(
                log.targetUserId?.takeIf { it.isNotBlank() }?.let { AppText.string(R.string.group_log_target, targetName(it)) },
                ruleLabel?.let { AppText.string(R.string.group_log_rule, it) },
            ).joinToString(" · ").takeIf { it.isNotEmpty() }
        return V4GroupLogItem(
            id = log.id,
            kind = V4GroupLogKind.of(log.operationType),
            actor = actorName,
            text = v4GroupOperationText(log.operationType),
            note = note,
            time = log.createdAt?.let { timeText(it, zone, locale) }.orEmpty(),
            day = log.createdAt?.atZone(zone)?.toLocalDate(),
        )
    }

    /** 按筛选过滤后按日期分组（保持服务端顺序，组按首次出现顺序；无日期的记录单独成组）。 */
    fun days(
        items: List<V4GroupLogItem>,
        filter: V4GroupLogFilter,
        locale: Locale = Locale.getDefault(),
    ): List<V4GroupLogDay> {
        val shown = items.filter { filter == V4GroupLogFilter.All || it.kind.category == filter }
        val grouped = LinkedHashMap<String, MutableList<V4GroupLogItem>>()
        shown.forEach { item ->
            val title = item.day?.let { dayText(it, locale) } ?: AppText.string(R.string.v4_gm_logs_undated)
            grouped.getOrPut(title) { mutableListOf() }.add(item)
        }
        return grouped.map { (title, list) -> V4GroupLogDay(title, list) }
    }

    fun dayText(date: LocalDate, locale: Locale = Locale.getDefault()): String =
        DateTimeFormatter.ofLocalizedDate(FormatStyle.MEDIUM).withLocale(locale).format(date)

    fun timeText(instant: Instant, zone: ZoneId = ZoneId.systemDefault(), locale: Locale = Locale.getDefault()): String =
        DateTimeFormatter.ofLocalizedTime(FormatStyle.SHORT).withLocale(locale).withZone(zone).format(instant)

    /** 空态文案：有记录但被筛掉 → “没有该类型的记录”；完全没有 → “暂无操作日志”。 */
    fun emptyTitleRes(hasAnyLogs: Boolean): Int = if (hasAnyLogs) R.string.v4_gm_logs_filter_empty else R.string.no_operation_logs

    fun emptyTextRes(hasAnyLogs: Boolean): Int = if (hasAnyLogs) R.string.v4_gm_logs_filter_empty_text else R.string.v4_gm_logs_empty_text

    /** “加载更多”按钮文案（与 v3 一致）：加载中 / 出错重试 / 加载更多。 */
    fun loadMoreLabelRes(isLoading: Boolean, error: String?): Int =
        when {
            isLoading -> R.string.loading
            error != null -> R.string.group_retry
            else -> R.string.group_load_more
        }
}

// endregion

// region 禁言

object V4GroupMutePresentation {
    /** v3 管理端写入的默认原因，不作为说明展示。 */
    const val LEGACY_DEFAULT_REASON = "Android 管理端操作"

    /** 被禁言成员说明：原因（无则“已禁言”）· 时长 · 截止时间；0 小时为永久。 */
    fun detail(mute: GroupMute): String =
        buildList {
            add(mute.reason?.trim()?.takeIf { it.isNotBlank() && it != LEGACY_DEFAULT_REASON } ?: AppText.string(R.string.muted))
            if (mute.muteDurationHours > 0) {
                add(AppText.string(R.string.group_mute_hours, mute.muteDurationHours))
                mute.mutedAt?.let { start -> add(AppText.string(R.string.group_mute_until, groupTime(start.plusSeconds(mute.muteDurationHours.toLong() * 3600)))) }
            } else {
                add(AppText.string(R.string.v4_gm_mute_forever_detail))
            }
        }.joinToString(" · ")

    /** 可禁言的成员（与 v3 一致）：排除已禁言、管理员、自己与群主。 */
    fun candidates(rows: List<V4GroupMemberRow>, mutedIds: Set<String>, adminIds: Set<String>, ownerId: String?): List<V4GroupMemberRow> =
        rows.filterNot { it.userId in mutedIds || it.userId in adminIds || it.isSelf || it.userId == ownerId || it.role != GroupMemberRole.Member }
}

// endregion

// region 群规则

object V4GroupRuleRules {
    /** 标题与内容都非空白才能提交（与 v3 一致）。 */
    fun canSubmit(title: String, content: String, isSubmitting: Boolean): Boolean = !isSubmitting && title.isNotBlank() && content.isNotBlank()

    fun canMoveUp(index: Int): Boolean = index > 0

    fun canMoveDown(index: Int, count: Int): Boolean = index in 0 until count - 1
}

/** 群规则 / 群公告页显示什么：空态、只读列表或编辑态（只有群主 / 管理员能进编辑态）。 */
enum class V4GmContentView { Empty, View, Edit }

object V4GmContentViews {
    fun rules(isEmpty: Boolean, canManage: Boolean, editing: Boolean): V4GmContentView =
        when {
            editing && canManage -> V4GmContentView.Edit
            isEmpty -> V4GmContentView.Empty
            else -> V4GmContentView.View
        }

    fun announcement(content: String?, canManage: Boolean, editing: Boolean): V4GmContentView = rules(content.isNullOrBlank(), canManage, editing)
}

// endregion

// region 公告

object V4GroupAnnouncementRules {
    /** v3 输入框下方的计数上限（服务端校验长度）。 */
    const val MAX_LENGTH = 500

    fun canPublish(draft: String, isSubmitting: Boolean): Boolean = draft.isNotBlank() && !isSubmitting

    fun counter(draft: String): String = "${draft.length}/$MAX_LENGTH"
}

// endregion

// region 管理员

enum class V4AdminAction { Transfer, RemoveAdmin }

enum class V4CandidateAction { Appoint, Transfer }

/** 管理员页：群主、管理员（不含群主本人）、可任命的候选人（非群主且非管理员）。 */
data class V4GroupAdminsModel(
    val owner: V4GroupMemberRow?,
    val admins: List<V4GroupMemberRow>,
    val candidates: List<V4GroupMemberRow>,
    val viewerIsOwner: Boolean,
) {
    /** 只有群主能对管理员转让 / 撤销（与 v3 一致）。 */
    fun adminActions(row: V4GroupMemberRow): List<V4AdminAction> =
        if (!viewerIsOwner || row.isSelf || row.role == GroupMemberRole.Owner) emptyList() else listOf(V4AdminAction.Transfer, V4AdminAction.RemoveAdmin)

    fun candidateActions(row: V4GroupMemberRow): List<V4CandidateAction> =
        if (!viewerIsOwner || row.isSelf) emptyList() else listOf(V4CandidateAction.Appoint, V4CandidateAction.Transfer)

    val canAppoint: Boolean get() = viewerIsOwner

    companion object {
        fun make(rows: List<V4GroupMemberRow>, ownerId: String?, adminIds: Set<String>, currentUserId: String): V4GroupAdminsModel {
            val owner = rows.firstOrNull { it.role == GroupMemberRole.Owner || it.userId == ownerId }
            val admins = rows.filter { it.userId in adminIds && it.userId != ownerId && it.userId != owner?.userId }
            val candidates = rows.filter { it.userId != owner?.userId && it.userId != ownerId && it.userId !in adminIds }
            return V4GroupAdminsModel(owner, admins, candidates, viewerIsOwner = currentUserId.isNotBlank() && currentUserId == ownerId)
        }
    }
}

// endregion

// region 邀请审批

/** 邀请审批筛选：待处理 / 已同意 / 已拒绝 / 全部（列表一次拉全量，客户端筛选）。 */
enum class V4GroupApprovalFilter(@param:StringRes val titleRes: Int) {
    Pending(R.string.group_request_pending),
    Approved(R.string.group_request_approved),
    Rejected(R.string.group_request_rejected),
    All(R.string.v4_gm_logs_all),
    ;

    fun apply(list: List<GroupInviteApproval>): List<GroupInviteApproval> =
        when (this) {
            Pending -> list.filter { it.status == InviteApprovalStatus.Pending }
            Approved -> list.filter { it.status == InviteApprovalStatus.Approved }
            Rejected -> list.filter { it.status == InviteApprovalStatus.Rejected }
            All -> list
        }

    fun count(list: List<GroupInviteApproval>): Int = apply(list).size
}

@StringRes
fun v4ApprovalStatusRes(status: InviteApprovalStatus): Int =
    when (status) {
        InviteApprovalStatus.Pending -> R.string.group_request_pending
        InviteApprovalStatus.Approved -> R.string.group_request_approved
        InviteApprovalStatus.Rejected -> R.string.group_request_rejected
    }

object V4GroupApprovalRules {
    /** 拒绝原因最多 200 字（v3 输入框同口径）。 */
    const val REJECT_REASON_MAX = 200

    fun clampReason(value: String): String = value.take(REJECT_REASON_MAX)

    /** 被拒绝的记录才显示拒绝原因。 */
    fun rejectReason(approval: GroupInviteApproval): String? =
        approval.rejectReason?.trim()?.takeIf { it.isNotEmpty() && approval.status == InviteApprovalStatus.Rejected }
}

// endregion

// region 群邀请收件箱

object V4GroupInvitationSections {
    /** 待处理在前、已处理在后（各自保持服务端顺序）。 */
    fun split(items: List<GroupInvitation>): Pair<List<GroupInvitation>, List<GroupInvitation>> =
        items.filter { it.status == GroupInvitationStatus.Pending } to items.filter { it.status != GroupInvitationStatus.Pending }

    fun roomName(invitation: GroupInvitation): String = invitation.roomName?.trim()?.takeIf { it.isNotEmpty() } ?: invitation.roomId

    fun inviterName(invitation: GroupInvitation): String = invitation.inviterName?.trim()?.takeIf { it.isNotEmpty() } ?: invitation.inviterId
}

@StringRes
fun v4InvitationStatusRes(status: GroupInvitationStatus): Int =
    when (status) {
        GroupInvitationStatus.Pending -> R.string.invitation_pending
        GroupInvitationStatus.Accepted -> R.string.invitation_accepted
        GroupInvitationStatus.Declined -> R.string.invitation_declined
        GroupInvitationStatus.Expired -> R.string.invitation_expired
    }

/** 状态标签色：待处理主色、已加入绿色、其余灰（原型 `INV_ST`）。 */
fun v4InvitationTagKind(status: GroupInvitationStatus): V4GxTagKind =
    when (status) {
        GroupInvitationStatus.Pending -> V4GxTagKind.Owner
        GroupInvitationStatus.Accepted -> V4GxTagKind.Admin
        else -> V4GxTagKind.Plain
    }

// endregion

// region 举报

object V4GroupReportForm {
    /** 原因（与 v3 相同的四项，提交值为 v3 的中文枚举值）。 */
    val REASONS: List<Pair<Int, String>> =
        listOf(
            R.string.report_reason_spam to "垃圾广告",
            R.string.report_reason_fraud to "欺诈风险",
            R.string.report_reason_illegal to "违法内容",
            R.string.report_reason_other to "其他",
        )

    const val DETAIL_MAX = 500
    const val MAX_SCREENSHOTS = 4

    /** 还缺什么（与 ReportViewModel.submit 的提示顺序一致）；可提交时为 null。 */
    @StringRes
    fun missingRes(state: ReportUiState): Int? =
        when {
            state.reason.isNullOrBlank() -> R.string.g2_report_pick_reason
            state.detail.isBlank() -> R.string.g2_report_fill_detail
            state.screenshots.isEmpty() && state.screenshotRequired -> R.string.g2_report_add_screenshot
            state.isUploading -> R.string.g2_report_wait_upload
            else -> null
        }

    fun canAddScreenshot(state: ReportUiState): Boolean = !state.isUploading && state.screenshots.size < MAX_SCREENSHOTS

    fun counter(detail: String): String = "${detail.length}/$DETAIL_MAX"
}

// endregion

// region 按群 ID 加群

enum class V4GroupJoinAction { OpenChat, Apply, Join }

/** 加群页（v3 `GroupJoinScreen` 同口径）的提示、主按钮与“暂不加入”。 */
object V4GroupJoinPresentation {
    @StringRes
    fun errorRes(error: GroupJoinError): Int =
        when (error) {
            GroupJoinError.InvalidId -> R.string.group_join_invalid_id
            GroupJoinError.Connection -> R.string.network_unstable
            GroupJoinError.Timeout -> R.string.network_request_timeout
            GroupJoinError.Unavailable -> R.string.service_unavailable
            GroupJoinError.Failed -> R.string.group_join_failed
        }

    @StringRes
    fun lookupLabelRes(state: GroupJoinState): Int =
        when {
            state.isLoading -> R.string.loading
            state.status == null -> R.string.group_join_lookup
            else -> R.string.group_join_refresh
        }

    @StringRes
    fun hintRes(status: GroupJoinStatus): Int? {
        val request = status.request
        return when {
            status.isMember -> R.string.group_join_member_hint
            !status.joinApprovalRequired -> R.string.group_join_direct_hint
            request?.status == JoinRequestStatus.Approved -> R.string.group_join_approved_hint
            request?.status == JoinRequestStatus.Pending -> R.string.group_join_pending_hint
            request?.status == JoinRequestStatus.Rejected -> R.string.group_request_rejected
            else -> null
        }
    }

    fun hintIsError(status: GroupJoinStatus): Boolean = !status.isMember && status.request?.status == JoinRequestStatus.Rejected

    fun canApply(status: GroupJoinStatus): Boolean =
        !status.isMember && status.joinApprovalRequired &&
            status.request?.status != JoinRequestStatus.Pending && status.request?.status != JoinRequestStatus.Approved

    /** 主按钮动作；等待审核时没有主按钮。 */
    fun action(status: GroupJoinStatus): V4GroupJoinAction? =
        when {
            status.isMember -> V4GroupJoinAction.OpenChat
            canApply(status) -> V4GroupJoinAction.Apply
            !status.joinApprovalRequired || status.request?.status == JoinRequestStatus.Approved -> V4GroupJoinAction.Join
            else -> null
        }

    @StringRes
    fun actionLabelRes(state: GroupJoinState, status: GroupJoinStatus): Int =
        when {
            state.isSubmitting -> R.string.submitting
            status.isMember -> R.string.group_join_open
            canApply(status) && status.request?.status == JoinRequestStatus.Rejected -> R.string.group_join_reapply
            canApply(status) -> R.string.group_join_apply
            else -> R.string.group_join_title
        }

    /** 审核通过但还没加入：可选择“暂不加入”返回。 */
    fun showLater(status: GroupJoinStatus): Boolean = status.request?.status == JoinRequestStatus.Approved && !status.isMember
}

// endregion

// region 改群名 / 简介

object V4GroupTextEditRules {
    fun canSave(value: String, allowBlank: Boolean, isSubmitting: Boolean): Boolean = (allowBlank || value.isNotBlank()) && !isSubmitting
}

// endregion
