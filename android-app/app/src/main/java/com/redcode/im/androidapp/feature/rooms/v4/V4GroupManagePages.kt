package com.redcode.im.androidapp.feature.rooms.v4

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.GroupInvitation
import com.redcode.im.androidapp.core.model.GroupInvitationStatus
import com.redcode.im.androidapp.core.model.GroupInviteApproval
import com.redcode.im.androidapp.core.model.GroupMemberProfilePrivacy
import com.redcode.im.androidapp.core.model.GroupRule
import com.redcode.im.androidapp.core.model.InviteApprovalStatus
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.data.reports.ReportTargetType
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.contacts.ReportViewModel
import com.redcode.im.androidapp.feature.contacts.v4.V4Field
import com.redcode.im.androidapp.feature.contacts.v4.V4FormAlert
import com.redcode.im.androidapp.feature.contacts.v4.V4Pill
import com.redcode.im.androidapp.feature.rooms.GroupJoinState
import com.redcode.im.androidapp.feature.rooms.GroupManagementUiState
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.feature.rooms.groupTime
import com.redcode.im.androidapp.feature.rooms.readImage
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4ActionSheet
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4Avatar
import com.redcode.im.androidapp.ui.v4.V4Button
import com.redcode.im.androidapp.ui.v4.V4ButtonKind
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconBlock
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4RowTone
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4SegmentItem
import com.redcode.im.androidapp.ui.v4.V4SegmentedControl
import com.redcode.im.androidapp.ui.v4.V4SettingsRow
import com.redcode.im.androidapp.ui.v4.V4SheetAction
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4ToastHost
import com.redcode.im.androidapp.ui.v4.V4ToastState
import com.redcode.im.androidapp.ui.v4.rememberV4ToastState
import com.redcode.im.androidapp.ui.v4.v4AvatarColorIndex
import com.redcode.im.androidapp.ui.v4.v4BadgeText
import com.redcode.im.androidapp.ui.v4.v4Glass
import kotlinx.coroutines.launch

// v4 群管理子页（011 T031 Android，原型 `ui-v4/mobile/pages/groups.js`，iOS 对照 `V4GroupManagePages.swift`）：
// 公告、群规则、管理员、禁言、操作日志、邀请审批、群邀请收件箱与详情、改群名 / 简介、群举报、按群 ID 加群。
// 只换视图层：请求、校验与错误文案都沿用 GroupManagementViewModel / ReportViewModel。
// 每个页面可单独使用（插桩用例）：不传 [V4ToastState] 时页面自带轻提示。

// region 通用

@Composable
private fun V4GmFeedback(viewModel: GroupManagementViewModel, info: String?, error: String?, toast: V4ToastState) {
    LaunchedEffect(info, error) {
        val message = error ?: info
        if (message != null) {
            toast.show(message)
            viewModel.clearFeedback()
        }
    }
}

/** 子页骨架：v4 分组顶栏（返回钮沿用 v3 的 `group-subpage-back`）+ 自带或共享的轻提示。 */
@Composable
private fun V4GmScaffold(
    title: String,
    onBack: () -> Unit,
    tag: String,
    toast: V4ToastState,
    ownsToast: Boolean,
    subtitle: String? = null,
    backTag: String = "group-subpage-back",
    actions: (@Composable androidx.compose.foundation.layout.RowScope.() -> Unit)? = null,
    foot: (@Composable ColumnScope.() -> Unit)? = null,
    overlay: @Composable BoxScope.() -> Unit = {},
    content: @Composable ColumnScope.() -> Unit,
) {
    V4GxScaffold(
        title = title,
        onBack = onBack,
        modifier = Modifier.testTag(tag),
        subtitle = subtitle,
        actions = actions,
        foot = foot,
        backTag = backTag,
        overlay = {
            overlay()
            if (ownsToast) V4ToastHost(toast)
        },
        content = content,
    )
}

/** 选中群的整页加载 / 错误（v3 `GroupSubpageScaffold` 同口径），正常时显示 [content]。 */
@Composable
private fun V4GmGate(uiState: GroupManagementUiState, viewModel: GroupManagementViewModel, section: String?, content: @Composable () -> Unit) {
    when (val state = V4GmPageGate.resolve(uiState.isLoading, uiState.sectionErrors, section, uiState.selectedRoom != null)) {
        V4GmPageGate.State.Loading -> V4Loading(Modifier.fillMaxWidth().padding(top = 80.dp).testTag("group-page-loading"))
        is V4GmPageGate.State.Error ->
            V4GmErrorPanel(
                title = appString(R.string.v4_groups_load_failed),
                text = state.message,
                actionLabel = appString(R.string.retry),
                onRetry = viewModel::retrySelectedRoom,
                tag = "group-page-load-error",
                retryTag = "group-page-retry",
            )
        V4GmPageGate.State.Content -> content()
    }
}

/** 错误态（原型 `K.empty({ tone: "error" })`），重试按钮可带 testTag。 */
@Composable
private fun V4GmErrorPanel(title: String, text: String?, actionLabel: String, onRetry: () -> Unit, tag: String, retryTag: String) {
    val colors = V4Theme.colors
    Column(
        Modifier.fillMaxWidth().padding(horizontal = 40.dp, vertical = 60.dp).testTag(tag),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Box(Modifier.padding(bottom = 8.dp).size(84.dp).background(colors.dangerSoft, CircleShape), contentAlignment = Alignment.Center) {
            V4Icon(R.drawable.v4_ic_alert, contentDescription = null, size = 40.dp, tint = colors.danger)
        }
        Text(title, style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text, textAlign = TextAlign.Center)
        if (!text.isNullOrBlank()) {
            Text(text, style = V4Theme.typography.md, color = colors.textSecondary, textAlign = TextAlign.Center, modifier = Modifier.padding(bottom = 8.dp))
        }
        V4Button(actionLabel, onClick = onRetry, kind = V4ButtonKind.Primary, modifier = Modifier.testTag(retryTag))
    }
}

/** 提示条（原型 `.gx-note`）：主色或危险色浅底 + 图标 + 文字。 */
@Composable
private fun V4GmNote(text: String, modifier: Modifier = Modifier, danger: Boolean = false) {
    val colors = V4Theme.colors
    val tint = if (danger) colors.danger else colors.accent
    Row(
        modifier.padding(horizontal = 16.dp, vertical = 6.dp).fillMaxWidth().background(if (danger) colors.dangerSoft else colors.accentSoft, RoundedCornerShape(12.dp)).padding(horizontal = 14.dp, vertical = 10.dp),
        horizontalArrangement = Arrangement.spacedBy(10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        V4Icon(if (danger) R.drawable.v4_ic_alert else R.drawable.v4_ic_info, contentDescription = null, size = 18.dp, tint = tint)
        Text(text, style = V4Theme.typography.sm, color = if (danger) colors.danger else colors.text, modifier = Modifier.weight(1f))
    }
}

/** 留言气泡（原型 `.gx-req-msg`）。 */
@Composable
private fun V4GmBubble(text: String, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Text(
        text,
        style = V4Theme.typography.md,
        color = colors.text,
        modifier = modifier.background(colors.bgSecondary, RoundedCornerShape(topStart = 4.dp, topEnd = 14.dp, bottomStart = 14.dp, bottomEnd = 14.dp)).padding(horizontal = 12.dp, vertical = 8.dp),
    )
}

/** “头像 **名字** 动作 · 时间”一行（原型 `.gx-req-by`）。 */
@Composable
private fun V4GmByLine(name: String, seed: String, action: String, time: String?) {
    val colors = V4Theme.colors
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        V4Avatar(name, size = 20.dp, colorIndex = v4AvatarColorIndex(seed))
        Text(
            buildAnnotatedString {
                withStyle(SpanStyle(fontWeight = FontWeight.SemiBold, color = colors.text)) { append(name) }
                append(" ")
                append(action)
            },
            style = V4Theme.typography.sm,
            color = colors.textSecondary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f),
        )
        if (!time.isNullOrBlank()) Text(time, style = V4Theme.typography.xs, color = colors.textTertiary, maxLines = 1)
    }
}

/** 图标按钮（规则上移 / 下移）。 */
@Composable
private fun V4GmIconButton(icon: Int, label: String, enabled: Boolean, modifier: Modifier = Modifier, rotation: Float = 0f, onClick: () -> Unit) {
    val colors = V4Theme.colors
    Box(
        modifier.size(36.dp).clickable(remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        V4Icon(icon, contentDescription = label, size = 18.dp, tint = if (enabled) colors.accent else colors.textTertiary, modifier = Modifier.rotate(rotation))
    }
}

/**
 * 带表单的确认弹窗（与 [V4FormAlert] 同款玻璃卡片），确认钮可为危险色、可禁用。解散群、举报等用。
 */
@Composable
internal fun BoxScope.V4GmFormAlert(
    visible: Boolean,
    title: String,
    confirmLabel: String,
    onConfirm: () -> Unit,
    onDismiss: () -> Unit,
    text: String? = null,
    danger: Boolean = false,
    confirmEnabled: Boolean = true,
    confirmTag: String? = null,
    dismissEnabled: Boolean = true,
    cancelLabel: String? = null,
    content: @Composable ColumnScope.() -> Unit = {},
) {
    val colors = V4Theme.colors
    AnimatedVisibility(visible, Modifier.matchParentSize(), enter = fadeIn(tween(180)), exit = fadeOut(tween(240))) {
        Box(
            Modifier
                .fillMaxSize()
                .background(colors.overlay)
                .clickable(remember { MutableInteractionSource() }, indication = null) { if (dismissEnabled) onDismiss() },
        )
    }
    AnimatedVisibility(
        visible,
        Modifier.align(Alignment.Center),
        enter = scaleIn(tween(220, easing = CubicBezierEasing(0.34f, 1.4f, 0.64f, 1f)), initialScale = 0.88f) + fadeIn(tween(220)),
        exit = scaleOut(tween(200), targetScale = 0.94f) + fadeOut(tween(200)),
    ) {
        Column(
            Modifier
                .width(310.dp)
                .v4Glass(RoundedCornerShape(22.dp), opaqueWithoutSource = true)
                .clickable(remember { MutableInteractionSource() }, indication = null) {}
                .padding(start = 18.dp, end = 18.dp, top = 20.dp, bottom = 12.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            if (title.isNotEmpty()) {
                Text(title, style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text, textAlign = TextAlign.Center)
            }
            if (text != null) {
                Text(text, style = V4Theme.typography.sm, color = colors.textSecondary, textAlign = TextAlign.Center, modifier = Modifier.padding(top = 6.dp, bottom = 10.dp))
            }
            content()
            Row(Modifier.fillMaxWidth().padding(top = 14.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                V4GmAlertButton(cancelLabel ?: appString(R.string.v4_action_cancel), colors.neutralFill, colors.text, dismissEnabled, onDismiss, Modifier.weight(1f).testTag("group-dialog-cancel"))
                V4GmAlertButton(
                    confirmLabel,
                    if (danger) colors.danger else colors.accent,
                    Color.White,
                    confirmEnabled,
                    onConfirm,
                    Modifier.weight(1f).then(if (confirmTag != null) Modifier.testTag(confirmTag) else Modifier),
                )
            }
        }
    }
}

@Composable
private fun V4GmAlertButton(label: String, background: Color, foreground: Color, enabled: Boolean, onClick: () -> Unit, modifier: Modifier) {
    Box(
        modifier
            .height(44.dp)
            .background(background.copy(alpha = background.alpha * if (enabled) 1f else 0.5f), RoundedCornerShape(22.dp))
            .clickable(remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(label, style = V4Theme.typography.button, color = foreground, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.padding(horizontal = 8.dp))
    }
}

/** 群子页共用的成员行数据。 */
private data class V4GmFacts(
    val room: RoomInfo?,
    val canManage: Boolean,
    val adminIds: Set<String>,
    val mutedIds: Set<String>,
    val rows: List<V4GroupMemberRow>,
)

@Composable
private fun rememberV4GmFacts(uiState: GroupManagementUiState, currentUserId: String): V4GmFacts {
    val adminOnly by GroupMemberProfilePrivacy.adminOnlyFlow.collectAsState()
    val room = uiState.selectedRoom
    val adminIds = uiState.admins.map { it.adminId }.toSet()
    val mutedIds = uiState.mutes.filter { it.isActive }.map { it.userId }.toSet()
    return V4GmFacts(
        room = room,
        canManage = uiState.v4CanManage(currentUserId),
        adminIds = adminIds,
        mutedIds = mutedIds,
        rows = V4GroupMemberRow.rows(uiState.members, room?.ownerId, adminIds, uiState.memberRemarks, mutedIds, currentUserId, adminOnly),
    )
}

// endregion

// region 群公告

@Composable
internal fun V4GroupAnnouncementPage(
    uiState: GroupManagementUiState,
    viewModel: GroupManagementViewModel,
    currentUserId: String,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
    toast: V4ToastState? = null,
) {
    val colors = V4Theme.colors
    val toastState = toast ?: rememberV4ToastState()
    V4GmFeedback(viewModel, uiState.infoMessage, uiState.errorMessage, toastState)
    val canManage = uiState.v4CanManage(currentUserId)
    val announcement = uiState.announcement
    var editing by rememberSaveable { mutableStateOf(false) }
    var publishing by remember { mutableStateOf(false) }
    var deleteOpen by remember { mutableStateOf(false) }
    val view = V4GmContentViews.announcement(announcement?.content, canManage, editing)
    fun stopEditing() {
        editing = false
        viewModel.onAnnouncementDraftChange(announcement?.content.orEmpty())
    }
    LaunchedEffect(announcement) {
        // 发布 / 删除成功后公告对象变化：回到查看态。
        if (publishing) {
            publishing = false
            editing = false
        }
    }
    BackHandler(enabled = view == V4GmContentView.Edit) { stopEditing() }
    val title =
        when (view) {
            V4GmContentView.Edit -> appString(if (announcement == null) R.string.v4_gm_announcement_new_title else R.string.v4_gm_announcement_edit_title)
            else -> appString(R.string.group_announcement)
        }
    V4GmScaffold(
        title = title,
        onBack = { if (view == V4GmContentView.Edit) stopEditing() else onBack() },
        tag = "group-announcement-screen",
        toast = toastState,
        ownsToast = toast == null,
        actions =
            if (view == V4GmContentView.View && canManage) {
                { V4RoundButton(onClick = { editing = true }, text = appString(R.string.edit), modifier = Modifier.testTag("groups-announcement-edit")) }
            } else {
                null
            },
        foot =
            if (view == V4GmContentView.Edit) {
                {
                    V4GxButton(
                        appString(R.string.v4_gm_publish),
                        {
                            publishing = true
                            viewModel.saveAnnouncement()
                        },
                        Modifier.fillMaxWidth().testTag("group-announcement-save"),
                        enabled = V4GroupAnnouncementRules.canPublish(uiState.announcementDraft, uiState.isSubmitting),
                        large = true,
                        loading = uiState.isSubmitting,
                    )
                }
            } else {
                null
            },
        overlay = {
            V4Alert(
                visible = deleteOpen,
                title = appString(R.string.delete_announcement),
                confirmLabel = appString(R.string.delete),
                danger = true,
                confirmTestTag = "group-announcement-delete-confirm",
                onConfirm = {
                    publishing = true
                    viewModel.deleteAnnouncement()
                },
                onDismiss = { deleteOpen = false },
            )
        },
    ) {
        V4GmGate(uiState, viewModel, "announcement") {
            Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
                when (view) {
                    V4GmContentView.Edit -> {
                        Spacer(Modifier.height(8.dp))
                        V4Field(
                            value = uiState.announcementDraft,
                            onValueChange = viewModel::onAnnouncementDraftChange,
                            placeholder = appString(R.string.g2_enter_announcement),
                            hint = V4GroupAnnouncementRules.counter(uiState.announcementDraft),
                            singleLine = false,
                            minLines = 7,
                            fieldTag = "group-announcement-input",
                            modifier = Modifier.padding(horizontal = 16.dp),
                        )
                        if (announcement != null) {
                            Spacer(Modifier.height(18.dp))
                            V4Section {
                                V4ListRow(appString(R.string.delete_announcement), tone = V4RowTone.Danger, enabled = !uiState.isSubmitting, onClick = { deleteOpen = true }, modifier = Modifier.testTag("group-announcement-delete"))
                            }
                        }
                    }
                    V4GmContentView.Empty ->
                        V4EmptyState(
                            title = appString(R.string.no_group_announcement),
                            modifier = Modifier.testTag("group-announcement-empty"),
                            icon = R.drawable.v4_ic_megaphone,
                            text = appString(if (canManage) R.string.v4_gm_announcement_empty_admin else R.string.v4_gm_announcement_empty_member),
                            actionLabel = if (canManage) appString(R.string.v4_groups_publish_announcement) else null,
                            onAction = if (canManage) ({ editing = true }) else null,
                        )
                    V4GmContentView.View -> {
                        val current = announcement ?: return@Column
                        V4GxCard(Modifier.padding(top = 6.dp)) {
                            Row(Modifier.padding(start = 16.dp, end = 16.dp, top = 14.dp, bottom = 8.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                                V4Icon(R.drawable.v4_ic_megaphone, contentDescription = null, size = 18.dp, tint = colors.accent)
                                Text(appString(R.string.v4_gm_announcement_current), style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold), color = colors.accent)
                            }
                            Text(current.content, style = V4Theme.typography.md, color = colors.text, modifier = Modifier.padding(horizontal = 16.dp).fillMaxWidth().testTag("group-announcement-text"))
                            val author = current.updatedBy.ifBlank { current.createdBy }
                            val authorName = uiState.v4MemberName(author)
                            Row(Modifier.padding(start = 16.dp, end = 16.dp, top = 10.dp, bottom = 14.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                val member = uiState.members.firstOrNull { it.userId == author }
                                V4CachedAvatar(CachedAvatarKind.User, author, member?.avatarObjectKey, authorName, accessToken, avatarCacheRepository, size = 24.dp)
                                Text(
                                    listOf(authorName, groupTime(current.updatedAt ?: current.createdAt)).filter { it.isNotBlank() }.joinToString(" · "),
                                    style = V4Theme.typography.xs,
                                    color = colors.textSecondary,
                                )
                            }
                        }
                    }
                }
                V4GxBottomSpacer()
            }
        }
    }
}

// endregion

// region 群规则

@Composable
internal fun V4GroupRulesPage(
    uiState: GroupManagementUiState,
    viewModel: GroupManagementViewModel,
    currentUserId: String,
    onBack: () -> Unit,
    toast: V4ToastState? = null,
) {
    val colors = V4Theme.colors
    val toastState = toast ?: rememberV4ToastState()
    V4GmFeedback(viewModel, uiState.infoMessage, uiState.errorMessage, toastState)
    val canManage = uiState.v4CanManage(currentUserId)
    val rules = uiState.rules
    var editing by rememberSaveable { mutableStateOf(false) }
    var newFormOpen by rememberSaveable { mutableStateOf(false) }
    var submitted by remember { mutableStateOf(false) }
    var deleteTarget by remember { mutableStateOf<GroupRule?>(null) }
    val view = V4GmContentViews.rules(rules.isEmpty(), canManage, editing)
    val formOpen = newFormOpen || uiState.editingRuleId != null
    LaunchedEffect(uiState.isSubmitting) {
        // 新增 / 保存成功后 ViewModel 清空表单：收起表单。
        if (submitted && !uiState.isSubmitting) {
            submitted = false
            if (uiState.ruleTitle.isEmpty() && uiState.ruleContent.isEmpty() && uiState.editingRuleId == null) newFormOpen = false
        }
    }
    fun stopEditing() {
        editing = false
        newFormOpen = false
        viewModel.cancelRuleEdit()
    }
    fun openNewForm() {
        viewModel.cancelRuleEdit()
        editing = true
        newFormOpen = true
    }
    BackHandler(enabled = view == V4GmContentView.Edit) { stopEditing() }
    V4GmScaffold(
        title = appString(if (view == V4GmContentView.Edit) R.string.v4_gm_rules_edit_title else R.string.group_rules),
        subtitle = if (view == V4GmContentView.View) AppText.string(R.string.group_rule_count, rules.size) else null,
        onBack = { if (view == V4GmContentView.Edit) stopEditing() else onBack() },
        tag = "group-rules-screen",
        toast = toastState,
        ownsToast = toast == null,
        actions =
            if (view == V4GmContentView.View && canManage) {
                { V4RoundButton(onClick = { editing = true }, text = appString(R.string.edit), modifier = Modifier.testTag("groups-rules-edit")) }
            } else {
                null
            },
        overlay = {
            V4Alert(
                visible = deleteTarget != null,
                title = deleteTarget?.let { AppText.string(R.string.v4_gm_rule_delete_title, it.title) } ?: "",
                confirmLabel = appString(R.string.delete),
                danger = true,
                confirmTestTag = "group-rule-delete-confirm",
                onConfirm = { deleteTarget?.let(viewModel::deleteRule) },
                onDismiss = { deleteTarget = null },
            )
        },
    ) {
        V4GmGate(uiState, viewModel, "rules") {
            Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
                when (view) {
                    V4GmContentView.Empty ->
                        V4EmptyState(
                            title = appString(R.string.group_no_rules),
                            modifier = Modifier.testTag("group-rules-empty"),
                            icon = R.drawable.v4_ic_rules,
                            text = appString(if (canManage) R.string.v4_gm_rules_empty_admin else R.string.v4_gm_rules_empty_member),
                            actionLabel = if (canManage) appString(R.string.add_rule) else null,
                            onAction = if (canManage) ({ openNewForm() }) else null,
                        )
                    V4GmContentView.View ->
                        V4Section(Modifier.padding(top = 6.dp), footer = appString(if (canManage) R.string.v4_gm_rules_edit_foot else R.string.g2_rules_current_notice)) {
                            rules.forEachIndexed { index, rule -> V4GmRuleRow(rule, index, canManage, divider = index > 0) }
                        }
                    V4GmContentView.Edit -> {
                        if (formOpen) {
                            V4GxSectionTitle(appString(if (uiState.editingRuleId == null) R.string.v4_gm_rule_new else R.string.v4_gm_rule_editing))
                            V4Field(uiState.ruleTitle, viewModel::onRuleTitleChange, placeholder = appString(R.string.rule_title), fieldTag = "group-rule-title-input", modifier = Modifier.padding(horizontal = 16.dp))
                            Spacer(Modifier.height(10.dp))
                            V4Field(uiState.ruleContent, viewModel::onRuleContentChange, placeholder = appString(R.string.rule_content), singleLine = false, minLines = 3, fieldTag = "group-rule-content-input", modifier = Modifier.padding(horizontal = 16.dp))
                            Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 12.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                V4GxButton(
                                    appString(R.string.cancel),
                                    {
                                        newFormOpen = false
                                        viewModel.cancelRuleEdit()
                                    },
                                    Modifier.weight(1f).testTag("group-rule-cancel"),
                                    kind = V4GxButtonKind.Neutral,
                                    enabled = !uiState.isSubmitting,
                                )
                                V4GxButton(
                                    appString(if (uiState.editingRuleId == null) R.string.add_rule else R.string.save),
                                    {
                                        submitted = true
                                        viewModel.createRule()
                                    },
                                    Modifier.weight(1f).testTag("group-rule-add"),
                                    enabled = V4GroupRuleRules.canSubmit(uiState.ruleTitle, uiState.ruleContent, uiState.isSubmitting),
                                    loading = submitted && uiState.isSubmitting,
                                )
                            }
                        }
                        rules.forEachIndexed { index, rule ->
                            Row(Modifier.fillMaxWidth().padding(start = 32.dp, end = 24.dp, top = 14.dp, bottom = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                                Text(AppText.string(R.string.v4_gm_rule_number, index + 1).uppercase(), style = V4Theme.typography.sectionTitle, color = colors.textSecondary, modifier = Modifier.weight(1f))
                                Text(
                                    appString(R.string.delete),
                                    style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                                    color = if (uiState.isSubmitting) colors.textTertiary else colors.danger,
                                    modifier = Modifier.clickable(remember(rule.id) { MutableInteractionSource() }, indication = null, enabled = !uiState.isSubmitting, role = Role.Button) { deleteTarget = rule }.padding(horizontal = 8.dp, vertical = 4.dp).testTag("group-rule-delete-${rule.id}"),
                                )
                            }
                            V4GxCard {
                                V4GmRuleRow(rule, index, canManage = true, divider = false)
                                Box(Modifier.fillMaxWidth().padding(start = 14.dp).height(1.dp).background(colors.separator))
                                Row(Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                    V4Pill(appString(R.string.edit), { newFormOpen = false; viewModel.editRule(rule) }, Modifier.testTag("group-rule-edit-${rule.id}"), enabled = !uiState.isSubmitting)
                                    V4Pill(
                                        appString(if (rule.isActive) R.string.disable else R.string.group_rule_enable),
                                        { viewModel.setRuleActive(rule, !rule.isActive) },
                                        Modifier.testTag("group-rule-toggle-${rule.id}"),
                                        enabled = !uiState.isSubmitting,
                                    )
                                    Spacer(Modifier.weight(1f))
                                    V4GmIconButton(R.drawable.v4_ic_arrow_up, appString(R.string.group_rule_move_up), enabled = !uiState.isSubmitting && V4GroupRuleRules.canMoveUp(index), modifier = Modifier.testTag("group-rule-up-${rule.id}")) { viewModel.moveRule(rule, -1) }
                                    V4GmIconButton(R.drawable.v4_ic_arrow_up, appString(R.string.group_rule_move_down), enabled = !uiState.isSubmitting && V4GroupRuleRules.canMoveDown(index, rules.size), modifier = Modifier.testTag("group-rule-down-${rule.id}"), rotation = 180f) { viewModel.moveRule(rule, 1) }
                                }
                            }
                        }
                        if (!formOpen) {
                            Spacer(Modifier.height(14.dp))
                            V4Section(footer = appString(R.string.v4_gm_rules_edit_foot)) {
                                V4ListRow(appString(R.string.add_rule), tone = V4RowTone.Accent, leading = { V4Icon(R.drawable.v4_ic_plus, null, size = 20.dp, tint = colors.accent) }, enabled = !uiState.isSubmitting, onClick = ::openNewForm, modifier = Modifier.testTag("group-rule-new"))
                            }
                        }
                    }
                }
                V4GxBottomSpacer()
            }
        }
    }
}

@Composable
private fun V4GmRuleRow(rule: GroupRule, index: Int, canManage: Boolean, divider: Boolean) {
    val colors = V4Theme.colors
    Row(
        Modifier
            .fillMaxWidth()
            .v4GxDivider(divider, colors.separator, 52.dp)
            .padding(horizontal = 14.dp, vertical = 12.dp)
            .testTag("group-rule-${rule.id}"),
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        val alpha = if (rule.isActive) 1f else 0.6f
        Box(Modifier.size(26.dp).background(colors.accentSoft, CircleShape), contentAlignment = Alignment.Center) {
            Text("${index + 1}", style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Bold), color = colors.accent.copy(alpha = alpha))
        }
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(rule.title, style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text.copy(alpha = alpha), modifier = Modifier.weight(1f, fill = false))
                if (canManage && !rule.isActive) V4GxTag(appString(R.string.disabled), V4GxTagKind.Plain)
            }
            if (rule.content.isNotBlank()) Text(rule.content, style = V4Theme.typography.sm, color = colors.textSecondary.copy(alpha = alpha))
        }
    }
}

// endregion

// region 管理员

@Composable
internal fun V4GroupAdminsPage(
    uiState: GroupManagementUiState,
    viewModel: GroupManagementViewModel,
    currentUserId: String,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
    toast: V4ToastState? = null,
    picking: Boolean = false,
    onOpenPicker: () -> Unit = {},
) {
    val colors = V4Theme.colors
    val toastState = toast ?: rememberV4ToastState()
    V4GmFeedback(viewModel, uiState.infoMessage, uiState.errorMessage, toastState)
    val facts = rememberV4GmFacts(uiState, currentUserId)
    val model = V4GroupAdminsModel.make(facts.rows, facts.room?.ownerId, facts.adminIds, currentUserId)
    var adminMenu by remember { mutableStateOf<V4GroupMemberRow?>(null) }
    var candidateMenu by remember { mutableStateOf<V4GroupMemberRow?>(null) }
    var transferTarget by remember { mutableStateOf<V4GroupMemberRow?>(null) }
    val staff = listOfNotNull(model.owner) + model.admins
    V4GmScaffold(
        title = appString(if (picking) R.string.v4_gm_admins_add else R.string.v4_gm_admins_title),
        subtitle = if (picking) null else AppText.string(R.string.v4_gm_people_count, staff.size),
        onBack = onBack,
        tag = if (picking) "groups-admins-add" else "group-admins-screen",
        toast = toastState,
        ownsToast = toast == null,
        overlay = {
            V4ActionSheet(
                visible = adminMenu != null,
                title = adminMenu?.let { listOfNotNull(it.title, it.handle).joinToString(" · ") },
                cancelLabel = appString(R.string.v4_action_cancel),
                onDismiss = { adminMenu = null },
                actions =
                    adminMenu?.let { row ->
                        model.adminActions(row).map { action ->
                            when (action) {
                                V4AdminAction.Transfer -> V4SheetAction(appString(R.string.transfer_ownership), R.drawable.v4_ic_crown) { adminMenu = null; transferTarget = row }
                                V4AdminAction.RemoveAdmin -> V4SheetAction(appString(R.string.v4_groups_unset_admin), R.drawable.v4_ic_shield, danger = true) { adminMenu = null; viewModel.removeAdminByUserId(row.userId) }
                            }
                        }
                    }.orEmpty(),
            )
            V4ActionSheet(
                visible = candidateMenu != null,
                title = candidateMenu?.let { listOfNotNull(it.title, it.handle).joinToString(" · ") },
                cancelLabel = appString(R.string.v4_action_cancel),
                onDismiss = { candidateMenu = null },
                actions =
                    candidateMenu?.let { row ->
                        model.candidateActions(row).map { action ->
                            when (action) {
                                V4CandidateAction.Appoint -> V4SheetAction(appString(R.string.appoint_admin), R.drawable.v4_ic_shield) { candidateMenu = null; viewModel.appointAdmin(row.member) }
                                V4CandidateAction.Transfer -> V4SheetAction(appString(R.string.transfer_ownership), R.drawable.v4_ic_crown) { candidateMenu = null; transferTarget = row }
                            }
                        }
                    }.orEmpty(),
            )
            V4Alert(
                visible = transferTarget != null,
                title = appString(R.string.transfer_ownership),
                text = transferTarget?.let { AppText.string(R.string.group_transfer_warning, it.title) },
                confirmLabel = appString(R.string.group_confirm),
                danger = true,
                confirmTestTag = "group-transfer-confirm",
                onConfirm = {
                    transferTarget?.let {
                        viewModel.onTransferTargetChange(it.userId)
                        viewModel.transferOwner()
                    }
                },
                onDismiss = { transferTarget = null },
            )
        },
    ) {
        V4GmGate(uiState, viewModel, "admins") {
            Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
                if (picking) {
                    if (model.candidates.isEmpty()) {
                        V4EmptyState(title = appString(R.string.v4_gm_admins_no_candidates), icon = R.drawable.v4_ic_users)
                    } else {
                        V4Section(title = appString(R.string.v4_gm_pick_member), footer = appString(R.string.v4_gm_admins_pick_foot)) {
                            model.candidates.forEachIndexed { index, row ->
                                val actions = model.candidateActions(row)
                                V4GxMemberRow(
                                    row,
                                    accessToken,
                                    avatarCacheRepository,
                                    divider = index > 0,
                                    trailing =
                                        if (actions.isNotEmpty()) {
                                            { V4Pill(appString(R.string.appoint), { viewModel.appointAdmin(row.member) }, Modifier.testTag("group-appoint-admin-${row.userId}"), primary = true, enabled = !uiState.isSubmitting) }
                                        } else {
                                            null
                                        },
                                    onClick = if (actions.isNotEmpty()) ({ candidateMenu = row }) else null,
                                    modifier = Modifier.testTag("group-admin-candidate-${row.userId}"),
                                )
                            }
                        }
                    }
                } else {
                    V4Section(Modifier.padding(top = 6.dp), footer = appString(R.string.g2_admins_notice)) {
                        if (model.canAppoint) {
                            V4ListRow(appString(R.string.v4_gm_admins_add), tone = V4RowTone.Accent, leading = { V4Icon(R.drawable.v4_ic_user_plus, null, size = 22.dp, tint = colors.accent) }, onClick = onOpenPicker, modifier = Modifier.testTag("groups-admins-add-open"))
                        }
                        staff.forEachIndexed { index, row ->
                            val actions = model.adminActions(row)
                            V4GxMemberRow(
                                row,
                                accessToken,
                                avatarCacheRepository,
                                divider = model.canAppoint || index > 0,
                                trailing = if (actions.isNotEmpty()) ({ V4Icon(R.drawable.v4_ic_next, contentDescription = null, size = 14.dp, tint = colors.textTertiary) }) else null,
                                onClick = if (actions.isNotEmpty()) ({ adminMenu = row }) else null,
                                modifier = Modifier.testTag("group-admin-row-${row.userId}"),
                            )
                        }
                        if (model.admins.isEmpty()) {
                            V4ListRow(appString(R.string.no_group_admins), divider = staff.isNotEmpty() || model.canAppoint, modifier = Modifier.testTag("group-admins-empty"))
                        }
                    }
                }
                V4GxBottomSpacer()
            }
        }
    }
}

// endregion

// region 禁言

@Composable
internal fun V4GroupMutesPage(
    uiState: GroupManagementUiState,
    viewModel: GroupManagementViewModel,
    currentUserId: String,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
    toast: V4ToastState? = null,
    picking: Boolean = false,
    onOpenPicker: () -> Unit = {},
    onPicked: () -> Unit = {},
) {
    val colors = V4Theme.colors
    val toastState = toast ?: rememberV4ToastState()
    V4GmFeedback(viewModel, uiState.infoMessage, uiState.errorMessage, toastState)
    val facts = rememberV4GmFacts(uiState, currentUserId)
    val candidates = V4GroupMutePresentation.candidates(facts.rows, facts.mutedIds, facts.adminIds, facts.room?.ownerId)
    val activeMutes = uiState.mutes.filter { it.isActive }
    var muteTarget by remember { mutableStateOf<V4GroupMemberRow?>(null) }
    V4GmScaffold(
        title = appString(if (picking) R.string.v4_gm_mutes_add else R.string.v4_gm_mutes_title),
        onBack = onBack,
        tag = if (picking) "groups-mutes-add" else "group-mutes-screen",
        toast = toastState,
        ownsToast = toast == null,
        overlay = {
            // 禁言时长与 T029 成员菜单一致：1 小时 / 1 天 / 7 天 / 30 天 / 永久。
            V4ActionSheet(
                visible = muteTarget != null,
                title = muteTarget?.let { AppText.string(R.string.v4_groups_mute_title, it.title) },
                cancelLabel = appString(R.string.v4_action_cancel),
                onDismiss = { muteTarget = null },
                actions =
                    V4_MUTE_HOURS.map { hours ->
                        V4SheetAction(v4MuteDurationLabel(hours), if (hours == 0) R.drawable.v4_ic_dp_ban else R.drawable.v4_ic_clock, danger = hours == 0) {
                            muteTarget?.let { viewModel.muteMemberFor(it.member, hours) }
                            muteTarget = null
                            onPicked()
                        }
                    },
            )
        },
    ) {
        V4GmGate(uiState, viewModel, "mutes") {
            Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
                if (picking) {
                    if (candidates.isEmpty()) {
                        V4EmptyState(title = appString(R.string.v4_gm_mutes_no_candidates), icon = R.drawable.v4_ic_users)
                    } else {
                        V4Section(title = appString(R.string.v4_gm_pick_member), footer = appString(R.string.g2_mute_notice)) {
                            candidates.forEachIndexed { index, row ->
                                V4GxMemberRow(
                                    row,
                                    accessToken,
                                    avatarCacheRepository,
                                    divider = index > 0,
                                    trailing = { V4Pill(appString(R.string.v4_groups_mute), { muteTarget = row }, Modifier.testTag("group-mute-member-${row.userId}"), enabled = !uiState.isSubmitting) },
                                    onClick = { muteTarget = row },
                                    modifier = Modifier.testTag("group-mute-candidate-${row.userId}"),
                                )
                            }
                        }
                    }
                } else {
                    V4Section(Modifier.padding(top = 6.dp), footer = appString(R.string.mute_all_members_description)) {
                        V4SettingsRow(
                            R.drawable.v4_ic_mic_off,
                            V4IconTint.Red,
                            appString(R.string.mute_all_members),
                            trailing = V4RowTrailing.Switch(uiState.settings?.settings?.globalMuteEnabled == true) { if (facts.canManage) viewModel.toggleGlobalMute() },
                            enabled = facts.canManage && !uiState.isSubmitting,
                            modifier = Modifier.testTag("group-mute-all"),
                        )
                    }
                    V4GxSectionTitle(AppText.string(R.string.muted_member_count, activeMutes.size))
                    V4GxCard {
                        var divider = false
                        if (facts.canManage && candidates.isNotEmpty()) {
                            V4ListRow(appString(R.string.v4_gm_mutes_add), tone = V4RowTone.Accent, leading = { V4Icon(R.drawable.v4_ic_plus, null, size = 20.dp, tint = colors.accent) }, onClick = onOpenPicker, modifier = Modifier.testTag("groups-mutes-add-open"))
                            divider = true
                        }
                        activeMutes.forEach { mute ->
                            val row =
                                facts.rows.firstOrNull { it.userId == mute.userId }?.copy(isMuted = false)
                                    ?: V4GroupMemberRow.make(RoomMember(mute.userId, username = "", nickname = uiState.v4MemberName(mute.userId)), GroupMemberRole.Member, null, isMuted = false, currentUserId = currentUserId)
                            V4GxMemberRow(
                                row,
                                accessToken,
                                avatarCacheRepository,
                                divider = divider,
                                subtitle = V4GroupMutePresentation.detail(mute),
                                trailing = if (facts.canManage) ({ V4Pill(appString(R.string.v4_gm_unmute_short), { viewModel.unmute(mute) }, Modifier.testTag("group-unmute-${mute.userId}"), enabled = !uiState.isSubmitting) }) else null,
                                modifier = Modifier.testTag("group-muted-${mute.userId}"),
                            )
                            divider = true
                        }
                        if (activeMutes.isEmpty()) {
                            Row(Modifier.fillMaxWidth().v4GxDivider(divider, colors.separator, 14.dp).padding(horizontal = 14.dp, vertical = 16.dp).testTag("group-mutes-empty"), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                V4Icon(R.drawable.v4_ic_mic, contentDescription = null, size = 20.dp, tint = colors.textTertiary)
                                Text(appString(R.string.no_muted_members), style = V4Theme.typography.md, color = colors.textSecondary)
                            }
                        }
                    }
                    V4GxFooter(appString(R.string.g2_mute_notice))
                }
                V4GxBottomSpacer()
            }
        }
    }
}

// endregion

// region 操作日志

@Composable
internal fun V4GroupOperationLogsPage(
    uiState: GroupManagementUiState,
    viewModel: GroupManagementViewModel,
    onBack: () -> Unit,
    toast: V4ToastState? = null,
) {
    val colors = V4Theme.colors
    val toastState = toast ?: rememberV4ToastState()
    V4GmFeedback(viewModel, uiState.infoMessage, uiState.errorMessage, toastState)
    var filterIndex by rememberSaveable { mutableStateOf(0) }
    val filter = V4GroupLogFilter.entries[filterIndex.coerceIn(0, V4GroupLogFilter.entries.lastIndex)]
    val phase = V4GmPhase.resolve(uiState.isLogsLoading, uiState.logsError, uiState.logs.isEmpty())
    V4GmScaffold(
        title = appString(R.string.v4_gm_logs_title),
        onBack = onBack,
        tag = "group-operation-logs-screen",
        toast = toastState,
        ownsToast = toast == null,
        actions = {
            V4RoundButton(
                onClick = { if (!uiState.isLoading && !uiState.isSubmitting) viewModel.retrySelectedRoom() },
                icon = R.drawable.v4_ic_refresh,
                contentDescription = appString(R.string.reload),
                modifier = Modifier.testTag("group-page-refresh"),
            )
        },
    ) {
        V4SegmentedControl(
            items = V4GroupLogFilter.entries.map { V4SegmentItem(appString(it.titleRes)) },
            selectedIndex = filterIndex,
            onSelect = { filterIndex = it },
            modifier = Modifier.padding(horizontal = 16.dp, vertical = 4.dp).testTag("group-logs-filter"),
        )
        V4GmGate(uiState, viewModel, null) {
            val items = uiState.logs.map { log -> V4GroupLogPresentation.item(log, uiState.v4MemberName(log.operatorId), uiState::v4MemberName) }
            val days = V4GroupLogPresentation.days(items, filter)
            LazyColumn(Modifier.fillMaxSize().testTag("group-logs-list")) {
                when (phase) {
                    V4GmPhase.Loading -> item { V4Loading(Modifier.fillMaxWidth().padding(top = 60.dp).testTag("group-logs-loading")) }
                    is V4GmPhase.Failed ->
                        item { V4GmErrorPanel(AppText.string(R.string.v4_gm_logs_error), phase.message, AppText.string(R.string.group_retry), viewModel::loadMoreLogs, tag = "group-logs-error", retryTag = "group-logs-load-more") }
                    V4GmPhase.Loaded -> {
                        if (days.isEmpty()) {
                            item {
                                val hasAny = uiState.logs.isNotEmpty()
                                V4EmptyState(
                                    title = appString(V4GroupLogPresentation.emptyTitleRes(hasAny)),
                                    modifier = Modifier.testTag("group-logs-empty"),
                                    icon = R.drawable.v4_ic_history,
                                    text = appString(V4GroupLogPresentation.emptyTextRes(hasAny)),
                                )
                            }
                        }
                        days.forEach { day ->
                            item(key = "day:${day.title}") { V4GxSectionTitle(day.title) }
                            item(key = "card:${day.title}") {
                                V4GxCard {
                                    day.items.forEachIndexed { index, item -> V4GmLogRow(item, divider = index > 0) }
                                }
                            }
                        }
                        uiState.logsError?.let { error -> item { V4GmNote(error, Modifier.padding(top = 10.dp).testTag("group-logs-error"), danger = true) } }
                        if (uiState.canLoadMoreLogs) {
                            item {
                                V4GxButton(
                                    appString(V4GroupLogPresentation.loadMoreLabelRes(uiState.isLogsLoading, uiState.logsError)),
                                    viewModel::loadMoreLogs,
                                    Modifier.padding(horizontal = 16.dp, vertical = 12.dp).fillMaxWidth().testTag("group-logs-load-more"),
                                    kind = V4GxButtonKind.Soft,
                                    enabled = !uiState.isLogsLoading,
                                    loading = uiState.isLogsLoading,
                                )
                            }
                        }
                        if (uiState.logs.isNotEmpty()) item { V4GxFooter(appString(R.string.g2_audit_notice)) }
                    }
                }
                item { V4GxBottomSpacer() }
            }
        }
    }
}

@Composable
private fun V4GmLogRow(item: V4GroupLogItem, divider: Boolean) {
    val colors = V4Theme.colors
    Row(
        Modifier.fillMaxWidth().v4GxDivider(divider, colors.separator, 56.dp).padding(horizontal = 14.dp, vertical = 10.dp).testTag("group-log-${item.id}"),
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        V4IconBlock(item.kind.icon, item.kind.tint)
        Column(Modifier.weight(1f)) {
            Text(
                buildAnnotatedString {
                    withStyle(SpanStyle(fontWeight = FontWeight.SemiBold)) { append(item.actor) }
                    append(" ")
                    append(item.text)
                },
                style = V4Theme.typography.md,
                color = colors.text,
            )
            item.note?.let { Text(it, style = V4Theme.typography.sm, color = colors.textSecondary, modifier = Modifier.padding(top = 2.dp)) }
        }
        if (item.time.isNotEmpty()) Text(item.time, style = V4Theme.typography.xs, color = colors.textTertiary, maxLines = 1)
    }
}

// endregion

// region 邀请审批

@Composable
internal fun V4GroupInviteApprovalsPage(
    uiState: GroupManagementUiState,
    viewModel: GroupManagementViewModel,
    currentUserId: String,
    onBack: () -> Unit,
    toast: V4ToastState? = null,
) {
    val colors = V4Theme.colors
    val toastState = toast ?: rememberV4ToastState()
    V4GmFeedback(viewModel, uiState.infoMessage, uiState.errorMessage, toastState)
    val canManage = uiState.v4CanManage(currentUserId)
    var filterIndex by rememberSaveable { mutableStateOf(0) }
    val filter = V4GroupApprovalFilter.entries[filterIndex.coerceIn(0, V4GroupApprovalFilter.entries.lastIndex)]
    var rejectTarget by remember { mutableStateOf<GroupInviteApproval?>(null) }
    var rejectReason by remember { mutableStateOf("") }
    LaunchedEffect(Unit) { viewModel.refreshInviteApprovals() }
    val pendingCount = V4GroupApprovalFilter.Pending.count(uiState.inviteApprovals)
    V4GmScaffold(
        title = appString(R.string.v4_gm_approvals_title),
        subtitle = if (pendingCount > 0) AppText.string(R.string.invite_approval_pending_count, pendingCount) else null,
        onBack = onBack,
        tag = "group-invite-approvals-screen",
        toast = toastState,
        ownsToast = toast == null,
        overlay = {
            V4FormAlert(
                visible = rejectTarget != null,
                title = appString(R.string.invite_approval_reject_title),
                text = rejectTarget?.let { AppText.string(R.string.invite_approval_reject_body, it.inviteeName) },
                confirmLabel = appString(R.string.decline),
                confirmTag = "invite-approval-reject-confirm",
                onConfirm = {
                    rejectTarget?.let { viewModel.reviewInviteApproval(it, approve = false, reason = rejectReason) }
                    rejectTarget = null
                },
                onDismiss = { rejectTarget = null },
            ) {
                V4Field(rejectReason, { rejectReason = V4GroupApprovalRules.clampReason(it) }, placeholder = appString(R.string.invite_approval_reject_reason_hint), fieldTag = "invite-approval-reject-reason")
            }
        },
    ) {
        V4SegmentedControl(
            items =
                V4GroupApprovalFilter.entries.map { item ->
                    V4SegmentItem(appString(item.titleRes), badge = if (item == V4GroupApprovalFilter.Pending && pendingCount > 0) v4BadgeText(pendingCount) else null)
                },
            selectedIndex = filterIndex,
            onSelect = { filterIndex = it },
            modifier = Modifier.padding(horizontal = 16.dp, vertical = 4.dp).testTag("invite-approvals-filter"),
        )
        V4GxFooter(appString(R.string.v4_gm_approvals_head))
        V4GmGate(uiState, viewModel, "invite-approvals") {
            val list = filter.apply(uiState.inviteApprovals)
            Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                if (list.isEmpty()) {
                    V4GxEmpty(R.drawable.v4_ic_inbox, appString(R.string.no_invite_approvals), modifier = Modifier.testTag("invite-approvals-empty"))
                }
                list.forEach { approval ->
                    V4GxCard(Modifier.testTag("invite-approval-${approval.id}")) {
                        Column(Modifier.padding(14.dp)) {
                            V4GmByLine(approval.inviterName, approval.inviterId, appString(R.string.v4_gm_invited_to_join), groupTime(approval.createdAt))
                            Row(Modifier.padding(top = 10.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                                V4Avatar(approval.inviteeName, size = 42.dp, colorIndex = v4AvatarColorIndex(approval.inviteeId))
                                Text(approval.inviteeName, style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
                                if (!(canManage && approval.status == InviteApprovalStatus.Pending)) {
                                    V4GxTag(
                                        appString(v4ApprovalStatusRes(approval.status)),
                                        when (approval.status) {
                                            InviteApprovalStatus.Approved -> V4GxTagKind.Admin
                                            InviteApprovalStatus.Rejected -> V4GxTagKind.Muted
                                            InviteApprovalStatus.Pending -> V4GxTagKind.Owner
                                        },
                                    )
                                }
                            }
                            approval.message?.takeIf { it.isNotBlank() }?.let { V4GmBubble(it, Modifier.padding(top = 10.dp)) }
                            V4GroupApprovalRules.rejectReason(approval)?.let {
                                Text(AppText.string(R.string.invite_approval_reject_reason_line, it), style = V4Theme.typography.sm, color = colors.textSecondary, modifier = Modifier.padding(top = 8.dp))
                            }
                            if (canManage && approval.status == InviteApprovalStatus.Pending) {
                                Row(Modifier.fillMaxWidth().padding(top = 12.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                    V4GxButton(
                                        appString(R.string.decline),
                                        {
                                            rejectReason = ""
                                            rejectTarget = approval
                                        },
                                        Modifier.weight(1f).testTag("invite-approval-reject-${approval.id}"),
                                        kind = V4GxButtonKind.Neutral,
                                        enabled = !uiState.isSubmitting,
                                    )
                                    V4GxButton(appString(R.string.accept), { viewModel.reviewInviteApproval(approval, approve = true) }, Modifier.weight(1f).testTag("invite-approval-approve-${approval.id}"), enabled = !uiState.isSubmitting)
                                }
                            }
                        }
                    }
                }
                V4GxBottomSpacer()
            }
        }
    }
}

// endregion

// region 群邀请收件箱

@Composable
internal fun V4GroupInvitationsPage(
    uiState: GroupManagementUiState,
    viewModel: GroupManagementViewModel,
    onBack: () -> Unit,
    onOpenInvitation: (GroupInvitation) -> Unit = {},
    toast: V4ToastState? = null,
) {
    val toastState = toast ?: rememberV4ToastState()
    V4GmFeedback(viewModel, uiState.infoMessage, uiState.errorMessage, toastState)
    val phase = V4GmPhase.resolve(uiState.isInvitationsLoading, uiState.invitationsError, uiState.invitations.isEmpty())
    V4GmScaffold(
        title = appString(R.string.v4_gm_invitations_title),
        onBack = onBack,
        tag = "group-invitations-screen",
        toast = toastState,
        ownsToast = toast == null,
    ) {
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            when (phase) {
                V4GmPhase.Loading -> V4Loading(Modifier.fillMaxWidth().padding(top = 80.dp).testTag("group-invitations-loading"))
                is V4GmPhase.Failed ->
                    V4GmErrorPanel(appString(R.string.group_invitations_load_failed), phase.message, appString(R.string.reload), viewModel::refreshInvitations, tag = "group-invitations-error", retryTag = "group-invitations-retry")
                V4GmPhase.Loaded -> {
                    if (uiState.invitations.isEmpty()) {
                        V4EmptyState(title = appString(R.string.no_group_invitations), modifier = Modifier.testTag("group-invitations-empty"), icon = R.drawable.v4_ic_inbox, text = appString(R.string.v4_gm_invitations_empty_text))
                    }
                    uiState.invitationsError?.let { error ->
                        V4GmNote(error, danger = true)
                        V4GxButton(appString(R.string.retry), viewModel::refreshInvitations, Modifier.padding(horizontal = 16.dp).fillMaxWidth().testTag("group-invitations-retry"), kind = V4GxButtonKind.Soft, enabled = !uiState.isInvitationsLoading)
                    }
                    val (pending, done) = V4GroupInvitationSections.split(uiState.invitations)
                    if (pending.isNotEmpty()) {
                        V4GxSectionTitle(AppText.string(R.string.v4_gm_invitations_pending_section, pending.size))
                        pending.forEach { V4GmInvitationCard(it, uiState, viewModel, onOpenInvitation) }
                    }
                    if (done.isNotEmpty()) {
                        V4GxSectionTitle(appString(R.string.v4_gm_invitations_done_section))
                        done.forEach { V4GmInvitationCard(it, uiState, viewModel, onOpenInvitation) }
                    }
                }
            }
            V4GxBottomSpacer()
        }
    }
}

@Composable
private fun V4GmInvitationCard(invitation: GroupInvitation, uiState: GroupManagementUiState, viewModel: GroupManagementViewModel, onOpen: (GroupInvitation) -> Unit) {
    val colors = V4Theme.colors
    val roomName = V4GroupInvitationSections.roomName(invitation)
    V4GxCard(Modifier.clickable(remember(invitation.id) { MutableInteractionSource() }, indication = null, role = Role.Button) { onOpen(invitation) }.testTag("group-invitation-${invitation.id}")) {
        Column(Modifier.padding(14.dp)) {
            V4GmByLine(V4GroupInvitationSections.inviterName(invitation), invitation.inviterId, appString(R.string.v4_gm_invited_you), groupTime(invitation.invitedAt))
            Row(Modifier.padding(top = 10.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                V4GxRemoteAvatar(roomName, invitation.roomId, invitation.roomAvatarUrl, 44.dp)
                Text(roomName, style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
                V4GxTag(appString(v4InvitationStatusRes(invitation.status)), v4InvitationTagKind(invitation.status))
            }
            invitation.message?.takeIf { it.isNotBlank() }?.let { V4GmBubble(it, Modifier.padding(top = 10.dp)) }
            if (invitation.status == GroupInvitationStatus.Pending) {
                Row(Modifier.fillMaxWidth().padding(top = 12.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    V4GxButton(appString(R.string.decline), { viewModel.respondInvitation(invitation, false) }, Modifier.weight(1f).testTag("group-invitation-decline-${invitation.id}"), kind = V4GxButtonKind.Neutral, enabled = !uiState.isSubmitting)
                    V4GxButton(appString(R.string.join), { viewModel.respondInvitation(invitation, true) }, Modifier.weight(1f).testTag("group-invitation-accept-${invitation.id}"), enabled = !uiState.isSubmitting)
                }
            }
        }
    }
}

@Composable
internal fun V4GroupInvitationDetailPage(
    uiState: GroupManagementUiState,
    viewModel: GroupManagementViewModel,
    invitation: GroupInvitation,
    onBack: () -> Unit,
    toast: V4ToastState? = null,
) {
    val colors = V4Theme.colors
    val toastState = toast ?: rememberV4ToastState()
    V4GmFeedback(viewModel, uiState.infoMessage, uiState.errorMessage, toastState)
    val current = uiState.invitations.firstOrNull { it.id == invitation.id } ?: invitation
    val roomName = V4GroupInvitationSections.roomName(current)
    val inviterName = V4GroupInvitationSections.inviterName(current)
    val pending = current.status == GroupInvitationStatus.Pending
    V4GmScaffold(
        title = appString(R.string.v4_gm_invitation_detail_title),
        onBack = onBack,
        tag = "group-invitation-detail-screen",
        toast = toastState,
        ownsToast = toast == null,
        foot =
            if (pending) {
                {
                    V4GxButton(appString(R.string.v4_gm_accept_and_join), { viewModel.respondInvitation(current, true) }, Modifier.fillMaxWidth().testTag("group-invitation-detail-accept"), enabled = !uiState.isSubmitting, large = true, loading = uiState.isSubmitting)
                    Spacer(Modifier.height(8.dp))
                    V4GxButton(appString(R.string.decline), { viewModel.respondInvitation(current, false) }, Modifier.fillMaxWidth().testTag("group-invitation-detail-decline"), kind = V4GxButtonKind.Neutral, enabled = !uiState.isSubmitting, large = true)
                }
            } else {
                null
            },
    ) {
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
            Column(Modifier.fillMaxWidth().padding(top = 8.dp, bottom = 16.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                V4GxRemoteAvatar(roomName, current.roomId, current.roomAvatarUrl, 84.dp)
                Text(roomName, style = V4Theme.typography.xl.copy(fontWeight = FontWeight.SemiBold), color = colors.text, textAlign = TextAlign.Center, modifier = Modifier.padding(start = 24.dp, end = 24.dp, top = 12.dp))
                Text(AppText.string(R.string.invitation_join_prompt, inviterName), style = V4Theme.typography.sm, color = colors.textSecondary, textAlign = TextAlign.Center, modifier = Modifier.padding(start = 24.dp, end = 24.dp, top = 4.dp))
                if (!pending) V4GxTag(appString(v4InvitationStatusRes(current.status)), v4InvitationTagKind(current.status), Modifier.padding(top = 10.dp).testTag("group-invitation-detail-status"))
            }
            V4Section(title = appString(R.string.v4_gm_invited_by_section)) {
                Row(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 10.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    V4Avatar(inviterName, size = 36.dp, colorIndex = v4AvatarColorIndex(current.inviterId))
                    Text(inviterName, style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
                current.message?.takeIf { it.isNotBlank() }?.let { V4GmBubble(it, Modifier.padding(start = 14.dp, end = 14.dp, bottom = 12.dp)) }
            }
            val invited = groupTime(current.invitedAt)
            val expires = groupTime(current.expiresAt)
            if (invited.isNotEmpty() || expires.isNotEmpty()) {
                V4Section {
                    if (invited.isNotEmpty()) V4ListRow(appString(R.string.v4_gm_invitation_date), trailing = V4RowTrailing.Value(invited))
                    if (expires.isNotEmpty()) V4ListRow(appString(R.string.v4_gm_invitation_expires), trailing = V4RowTrailing.Value(expires), divider = invited.isNotEmpty())
                }
            }
            if (pending) V4GxFooter(appString(R.string.g2_invitation_notice))
            V4GxBottomSpacer()
        }
    }
}

// endregion

// region 改群名 / 简介

@Composable
internal fun V4GroupTextEditPage(
    uiState: GroupManagementUiState,
    viewModel: GroupManagementViewModel,
    title: String,
    placeholder: String,
    value: String,
    onValueChange: (String) -> Unit,
    allowBlank: Boolean,
    multiline: Boolean,
    tag: String,
    onBack: () -> Unit,
    accessToken: String = "",
    avatarCacheRepository: AvatarCacheRepository? = null,
    toast: V4ToastState? = null,
) {
    val toastState = toast ?: rememberV4ToastState()
    V4GmFeedback(viewModel, uiState.infoMessage, uiState.errorMessage, toastState)
    val room = uiState.selectedRoom
    V4GmScaffold(
        title = title,
        onBack = onBack,
        tag = tag,
        toast = toastState,
        ownsToast = toast == null,
        foot = {
            V4GxButton(
                appString(R.string.save),
                viewModel::updateSelectedRoom,
                Modifier.fillMaxWidth().testTag("group-settings-save"),
                enabled = V4GroupTextEditRules.canSave(value, allowBlank, uiState.isSubmitting),
                large = true,
                loading = uiState.isSubmitting,
            )
        },
    ) {
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
            if (!multiline && room != null) {
                Box(Modifier.fillMaxWidth().padding(vertical = 12.dp), contentAlignment = Alignment.Center) {
                    V4CachedAvatar(CachedAvatarKind.Room, room.id, room.avatarObjectKey, room.name, accessToken, avatarCacheRepository, size = 72.dp)
                }
            } else {
                Spacer(Modifier.height(8.dp))
            }
            V4Field(
                value = value,
                onValueChange = onValueChange,
                label = title,
                placeholder = placeholder,
                singleLine = !multiline,
                minLines = if (multiline) 6 else 1,
                fieldTag = "$tag-input",
                modifier = Modifier.padding(horizontal = 16.dp),
            )
            V4GxBottomSpacer()
        }
    }
}

// endregion

// region 群举报

@Composable
internal fun V4GroupReportPage(
    room: RoomInfo,
    viewModel: ReportViewModel,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
    toast: V4ToastState? = null,
) {
    val colors = V4Theme.colors
    val toastState = toast ?: rememberV4ToastState()
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val screenshotLauncher =
        rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris ->
            if (uris.isEmpty()) return@rememberLauncherForActivityResult
            scope.launch {
                runCatchingCancellable { uris.map { readImage(context, it) } }.onSuccess { files -> viewModel.uploadScreenshots(files) }
            }
        }
    V4GmScaffold(
        title = appString(R.string.report_group),
        onBack = onBack,
        tag = "group-report-screen",
        toast = toastState,
        ownsToast = toast == null,
        foot =
            if (uiState.success) {
                null
            } else {
                {
                    V4GxButton(
                        appString(if (uiState.isSubmitting) R.string.submitting else R.string.submit_report),
                        { viewModel.submit(ReportTargetType.Room, room.id) },
                        Modifier.fillMaxWidth().testTag("group-report-submit"),
                        kind = V4GxButtonKind.Danger,
                        enabled = uiState.canSubmit,
                        large = true,
                        loading = uiState.isSubmitting,
                    )
                }
            },
    ) {
        if (uiState.success) {
            Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 40.dp, vertical = 60.dp), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Box(Modifier.padding(bottom = 8.dp).size(84.dp).background(colors.online.copy(alpha = 0.14f), CircleShape), contentAlignment = Alignment.Center) {
                    V4Icon(R.drawable.v4_ic_check, contentDescription = null, size = 40.dp, tint = colors.success)
                }
                Text(appString(R.string.report_submitted), style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text, textAlign = TextAlign.Center, modifier = Modifier.testTag("group-report-success"))
                Text(appString(R.string.report_success_description), style = V4Theme.typography.md, color = colors.textSecondary, textAlign = TextAlign.Center, modifier = Modifier.padding(bottom = 8.dp))
                V4Button(appString(R.string.back_to_group_settings), onClick = onBack, modifier = Modifier.testTag("group-report-finish"))
            }
            return@V4GmScaffold
        }
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).testTag("group-report-form")) {
            Row(Modifier.fillMaxWidth().padding(horizontal = 32.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                V4CachedAvatar(CachedAvatarKind.Room, room.id, room.avatarObjectKey, room.name, accessToken, avatarCacheRepository, size = 48.dp)
                Column(Modifier.weight(1f)) {
                    Text(appString(R.string.report_target), style = V4Theme.typography.xs, color = colors.textSecondary)
                    Text(room.name, style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    Text(
                        room.memberCount?.let { AppText.plural(R.plurals.v4_t052_pl_members, it, it) } ?: appString(R.string.group_member_count_unknown),
                        style = V4Theme.typography.sm,
                        color = colors.textSecondary,
                        modifier = Modifier.testTag("group-report-member-count"),
                    )
                }
            }
            V4Section(title = appString(R.string.report_reason)) {
                V4GroupReportForm.REASONS.forEachIndexed { index, (labelRes, value) ->
                    val label = appString(labelRes)
                    V4ListRow(label, trailing = V4RowTrailing.Check(uiState.reason == value), divider = index > 0, onClick = { viewModel.onReasonChange(value) }, modifier = Modifier.semantics { selected = uiState.reason == value }.testTag("group-report-reason-$label"))
                }
            }
            Spacer(Modifier.height(14.dp))
            V4Field(
                value = uiState.detail,
                onValueChange = viewModel::onDetailChange,
                label = appString(R.string.report_detail),
                singleLine = false,
                minLines = 4,
                hint = V4GroupReportForm.counter(uiState.detail),
                fieldTag = "group-report-detail",
                modifier = Modifier.padding(horizontal = 16.dp),
            )
            Spacer(Modifier.height(14.dp))
            com.redcode.im.androidapp.feature.contacts.V4ReportIncludeRecentSection(uiState.includeRecentMessages, viewModel::onIncludeRecentMessagesChange)
            V4Section(footer = if (uiState.screenshotRequired) null else appString(R.string.v4_019p_report_screenshots_optional)) {
                V4ListRow(
                    appString(if (uiState.isUploading) R.string.uploading else R.string.add_screenshots),
                    tone = V4RowTone.Accent,
                    leading = { V4Icon(R.drawable.v4_ic_image_plus, null, size = 20.dp, tint = colors.accent) },
                    trailing = V4RowTrailing.Value("${uiState.screenshots.size}/${V4GroupReportForm.MAX_SCREENSHOTS}"),
                    enabled = V4GroupReportForm.canAddScreenshot(uiState),
                    onClick = { screenshotLauncher.launch(arrayOf("image/*")) },
                    modifier = Modifier.testTag("group-report-add-screenshots"),
                )
                uiState.screenshots.forEachIndexed { index, screenshot ->
                    Row(Modifier.fillMaxWidth().v4GxDivider(true, colors.separator, 14.dp).padding(start = 14.dp, end = 10.dp, top = 8.dp, bottom = 8.dp).testTag("group-report-file-$index"), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                        V4Icon(R.drawable.v4_ic_image, contentDescription = null, size = 18.dp, tint = colors.textSecondary)
                        Text(screenshot.name, style = V4Theme.typography.md, color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
                        V4Pill(appString(R.string.remove), { viewModel.removeScreenshot(index) }, enabled = !uiState.isUploading)
                    }
                }
            }
            uiState.errorMessage?.let { V4GmNote(it, Modifier.padding(top = 8.dp).testTag("group-report-error"), danger = true) }
            V4GroupReportForm.missingRes(uiState)?.takeIf { uiState.errorMessage == null }?.let { V4GxFooter(appString(it), Modifier.testTag("group-report-missing")) }
            V4GxBottomSpacer()
        }
    }
}

// endregion

// region 按群 ID 加群

@Composable
internal fun V4GroupJoinByIdPage(
    state: GroupJoinState,
    viewModel: GroupManagementViewModel,
    onBack: () -> Unit,
    onOpenGroupChat: (RoomInfo) -> Unit,
) {
    val colors = V4Theme.colors
    val toastState = rememberV4ToastState()
    val focusManager = LocalFocusManager.current
    val status = state.status
    val action = status?.let(V4GroupJoinPresentation::action)
    V4GmScaffold(
        title = appString(R.string.group_join_title),
        onBack = onBack,
        tag = "group-join-screen",
        toast = toastState,
        ownsToast = true,
        backTag = "group-join-back",
        foot =
            if (status != null && action != null) {
                {
                    V4GxButton(
                        appString(V4GroupJoinPresentation.actionLabelRes(state, status)),
                        {
                            when (action) {
                                V4GroupJoinAction.OpenChat -> onOpenGroupChat(status.room)
                                V4GroupJoinAction.Apply -> viewModel.submitJoinRequest()
                                V4GroupJoinAction.Join -> viewModel.joinApprovedGroup()
                            }
                        },
                        Modifier.fillMaxWidth().testTag("group-join-action"),
                        enabled = !state.busy,
                        large = true,
                        loading = state.isSubmitting,
                    )
                    if (V4GroupJoinPresentation.showLater(status)) {
                        Spacer(Modifier.height(8.dp))
                        V4GxButton(appString(R.string.g2_not_now_join), onBack, Modifier.fillMaxWidth().testTag("group-join-later"), kind = V4GxButtonKind.Neutral, large = true)
                    }
                }
            } else {
                null
            },
    ) {
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
            Spacer(Modifier.height(8.dp))
            V4Field(
                value = state.groupId,
                onValueChange = viewModel::onJoinGroupIdChange,
                label = appString(R.string.group_id),
                placeholder = appString(R.string.group_id),
                fieldTag = "group-join-id",
                onImeAction = {
                    focusManager.clearFocus()
                    viewModel.refreshJoinStatus()
                },
                modifier = Modifier.padding(horizontal = 16.dp),
            )
            V4GxButton(
                appString(V4GroupJoinPresentation.lookupLabelRes(state)),
                {
                    focusManager.clearFocus()
                    viewModel.refreshJoinStatus()
                },
                Modifier.padding(horizontal = 16.dp, vertical = 12.dp).fillMaxWidth().testTag("group-join-refresh"),
                kind = V4GxButtonKind.Soft,
                enabled = !state.busy,
                loading = state.isLoading,
            )
            state.error?.let { V4GmNote(appString(V4GroupJoinPresentation.errorRes(it)), Modifier.testTag("group-join-error"), danger = true) }
            if (status != null) {
                V4GxCard(Modifier.padding(top = 4.dp).testTag("group-join-card")) {
                    Column(Modifier.fillMaxWidth().padding(vertical = 18.dp, horizontal = 16.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                        V4GxRemoteAvatar(status.room.name, status.room.id, status.room.avatarUrl, 72.dp)
                        Text(status.room.name, style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text, textAlign = TextAlign.Center, modifier = Modifier.padding(top = 10.dp))
                        status.room.description?.takeIf { it.isNotBlank() }?.let {
                            Text(it, style = V4Theme.typography.sm, color = colors.textSecondary, textAlign = TextAlign.Center, modifier = Modifier.padding(top = 4.dp))
                        }
                    }
                }
                V4GroupJoinPresentation.hintRes(status)?.let { hint ->
                    V4GmNote(appString(hint), Modifier.padding(top = 6.dp).testTag("group-join-status"), danger = V4GroupJoinPresentation.hintIsError(status))
                }
                status.request?.reviewMessage?.takeIf { it.isNotBlank() }?.let { V4GmBubble(it, Modifier.padding(horizontal = 16.dp, vertical = 6.dp)) }
                if (V4GroupJoinPresentation.canApply(status)) {
                    Spacer(Modifier.height(8.dp))
                    V4Field(
                        value = state.message,
                        onValueChange = viewModel::onJoinMessageChange,
                        label = appString(R.string.request_message_label),
                        placeholder = appString(R.string.request_message_label),
                        singleLine = false,
                        minLines = 3,
                        fieldTag = "group-join-message",
                        modifier = Modifier.padding(horizontal = 16.dp),
                    )
                }
            }
            V4GxBottomSpacer()
        }
    }
}

// endregion
