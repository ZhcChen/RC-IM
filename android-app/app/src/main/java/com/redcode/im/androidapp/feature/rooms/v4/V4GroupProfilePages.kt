package com.redcode.im.androidapp.feature.rooms.v4

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import com.redcode.im.androidapp.feature.roomprofile.V4RoomMuteSheet
import com.redcode.im.androidapp.feature.roomprofile.V4RoomTranslationSheets
import com.redcode.im.androidapp.data.chat.isEffectivelyMuted
import android.content.ClipData
import androidx.activity.compose.rememberLauncherForActivityResult
import com.redcode.im.androidapp.core.lifecycle.rememberOwnedViewModel
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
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
import androidx.compose.ui.platform.ClipEntry
import androidx.compose.ui.platform.LocalClipboard
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.GroupMemberProfilePrivacy
import com.redcode.im.androidapp.core.model.JoinRequestStatus
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.data.rooms.GroupInviteLink
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.contacts.v4.V4Field
import com.redcode.im.androidapp.feature.contacts.v4.V4FormAlert
import com.redcode.im.androidapp.feature.rooms.GroupDissolveDialog
import com.redcode.im.androidapp.feature.rooms.GroupManagementUiState
import com.redcode.im.androidapp.feature.rooms.GroupMemberTapAction
import com.redcode.im.androidapp.feature.rooms.memberTapAction
import com.redcode.im.androidapp.feature.rooms.pendingCount
import com.redcode.im.androidapp.feature.rooms.readImage
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4ActionSheet
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4ErrorState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4RowTone
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4SearchField
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4SettingsRow
import com.redcode.im.androidapp.ui.v4.V4SheetAction
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.v4BadgeText
import kotlinx.coroutines.launch

/** 群资料 / 管理页共用的派生数据。 */
internal data class V4GroupFacts(
    val room: RoomInfo,
    val role: GroupMemberRole,
    val permissions: V4GroupPermissions,
    val adminIds: Set<String>,
    val mutedIds: Set<String>,
    val rows: List<V4GroupMemberRow>,
    val memberCount: Int?,
    val pendingRequests: Int,
    val pendingApprovals: Int,
)

@Composable
internal fun rememberV4GroupFacts(context: V4GxContext, uiState: GroupManagementUiState): V4GroupFacts? {
    val room = uiState.selectedRoom ?: return null
    val adminOnly by GroupMemberProfilePrivacy.adminOnlyFlow.collectAsState()
    val linkSupportMissing by V4InviteLinkSupport.isMissingFlow.collectAsState()
    val adminIds = uiState.admins.map { it.adminId }.toSet()
    val mutedIds = uiState.mutes.filter { it.isActive }.map { it.userId }.toSet()
    val role = V4GroupPermissions.viewerRole(context.currentUserId, room, adminIds, uiState.members)
    val permissions = V4GroupPermissions(role, uiState.settings?.settings?.memberCanInvite == true, inviteLinksSupported = !linkSupportMissing)
    val rows = V4GroupMemberRow.rows(uiState.members, room.ownerId, adminIds, uiState.memberRemarks, mutedIds, context.currentUserId, adminOnly)
    return V4GroupFacts(
        room = room,
        role = role,
        permissions = permissions,
        adminIds = adminIds,
        mutedIds = mutedIds,
        rows = rows,
        memberCount = room.memberCount ?: uiState.members.size.takeIf { it > 0 },
        pendingRequests = uiState.joinRequests.count { it.status == JoinRequestStatus.Pending },
        pendingApprovals = uiState.inviteApprovals.pendingCount(),
    )
}

/** 点成员：有管理操作时弹菜单（含“发消息”），否则按群内直接联系 / 资料可见性规则打开资料卡或提示受限。 */
internal class V4MemberTapState {
    var row by mutableStateOf<V4GroupMemberRow?>(null)
    var muteTarget by mutableStateOf<V4GroupMemberRow?>(null)
    var removeTarget by mutableStateOf<V4GroupMemberRow?>(null)
    var banTarget by mutableStateOf<V4GroupMemberRow?>(null)
}

@Composable
internal fun BoxScope.V4MemberActionLayer(context: V4GxContext, uiState: GroupManagementUiState, facts: V4GroupFacts, tap: V4MemberTapState) {
    val adminOnly by GroupMemberProfilePrivacy.adminOnlyFlow.collectAsState()
    val row = tap.row
    val actions = row?.let { facts.permissions.memberActions(it.role, it.isSelf, it.isMuted) }.orEmpty()
    val tapAction = row?.let { uiState.memberTapAction(it.member, context.currentUserId, adminOnly) }
    V4ActionSheet(
        visible = row != null,
        title = row?.let { listOfNotNull(it.title, it.handle).joinToString(" · ") },
        cancelLabel = appString(R.string.v4_action_cancel),
        onDismiss = { tap.row = null },
        actions =
            buildList {
                if (row != null && tapAction is GroupMemberTapAction.OpenCard && context.canOpenDirectChat) {
                    add(V4SheetAction(appString(R.string.send_message), R.drawable.v4_ic_chats) { tap.row = null; context.onOpenMemberCard(tapAction.target) })
                }
                actions.forEach { action ->
                    when (action) {
                        V4MemberAction.SetAdmin -> add(V4SheetAction(appString(R.string.appoint_admin), R.drawable.v4_ic_shield) { tap.row = null; row?.let { context.viewModel.appointAdmin(it.member) } })
                        V4MemberAction.UnsetAdmin -> add(V4SheetAction(appString(R.string.v4_groups_unset_admin), R.drawable.v4_ic_shield) { tap.row = null; row?.let { context.viewModel.removeAdminByUserId(it.userId) } })
                        V4MemberAction.Mute -> add(V4SheetAction(appString(R.string.v4_groups_mute), R.drawable.v4_ic_mic_off) { tap.muteTarget = row; tap.row = null })
                        V4MemberAction.Unmute -> add(V4SheetAction(appString(R.string.unmute), R.drawable.v4_ic_mic) { tap.row = null; row?.let { context.viewModel.unmuteUser(it.userId) } })
                        V4MemberAction.Remove -> add(V4SheetAction(appString(R.string.v4_groups_remove_from_group), R.drawable.v4_ic_user_minus, danger = true) { tap.removeTarget = row; tap.row = null })
                        V4MemberAction.Ban -> add(V4SheetAction(appString(R.string.v4_groups_ban_member), R.drawable.v4_ic_user_minus, danger = true) { tap.banTarget = row; tap.row = null })
                    }
                }
            },
    )
    V4ActionSheet(
        visible = tap.muteTarget != null,
        title = tap.muteTarget?.let { AppText.string(R.string.v4_groups_mute_title, it.title) },
        cancelLabel = appString(R.string.v4_action_cancel),
        onDismiss = { tap.muteTarget = null },
        actions =
            V4_MUTE_HOURS.map { hours ->
                V4SheetAction(v4MuteDurationLabel(hours), danger = hours == 0) {
                    tap.muteTarget?.let { context.viewModel.muteMemberFor(it.member, hours) }
                    tap.muteTarget = null
                }
            },
    )
    V4Alert(
        visible = tap.removeTarget != null,
        title = tap.removeTarget?.let { AppText.string(R.string.v4_groups_remove_confirm, it.title) } ?: "",
        text = appString(R.string.v4_groups_remove_body),
        confirmLabel = appString(R.string.remove),
        danger = true,
        confirmTestTag = "groups-remove-member-confirm",
        onConfirm = {
            tap.removeTarget?.let { context.viewModel.removeMember(it.member) }
            tap.removeTarget = null
        },
        onDismiss = { tap.removeTarget = null },
    )
    V4Alert(
        visible = tap.banTarget != null,
        title = tap.banTarget?.let { AppText.string(R.string.v4_groups_ban_title, it.title) } ?: "",
        text = appString(R.string.v4_groups_ban_body),
        confirmLabel = appString(R.string.v4_groups_ban_confirm),
        danger = true,
        confirmTestTag = "groups-ban-member-confirm",
        onConfirm = {
            tap.banTarget?.let { context.viewModel.banMember(it.member) }
            tap.banTarget = null
        },
        onDismiss = { tap.banTarget = null },
    )
}

/** 成员行点击。 */
internal fun V4GxContext.onMemberTapped(uiState: GroupManagementUiState, facts: V4GroupFacts, row: V4GroupMemberRow, tap: V4MemberTapState, adminOnly: Boolean) {
    val actions = facts.permissions.memberActions(row.role, row.isSelf, row.isMuted)
    if (actions.isNotEmpty()) {
        tap.row = row
        return
    }
    when (val action = uiState.memberTapAction(row.member, currentUserId, adminOnly)) {
        is GroupMemberTapAction.OpenCard -> if (canOpenDirectChat) onOpenMemberCard(action.target)
        GroupMemberTapAction.Restricted -> toast.show(AppText.string(R.string.group_member_profile_restricted))
        null -> Unit
    }
}

// region 群资料

@Composable
internal fun V4GroupProfilePage(context: V4GxContext, uiState: GroupManagementUiState) {
    val colors = V4Theme.colors
    val facts = rememberV4GroupFacts(context, uiState)
    V4GxFeedback(context, uiState.infoMessage, uiState.errorMessage)
    if (facts == null) {
        V4GxScaffold(title = null, onBack = context.nav::back) {
            if (uiState.sectionErrors["details"] != null) {
                V4ErrorState(appString(R.string.v4_groups_load_failed), text = uiState.sectionErrors["details"], actionLabel = appString(R.string.retry), onRetry = context.viewModel::retrySelectedRoom)
            } else {
                V4Loading(Modifier.fillMaxWidth().padding(top = 80.dp))
            }
        }
        return
    }
    val room = facts.room
    val perms = facts.permissions
    val adminOnly by GroupMemberProfilePrivacy.adminOnlyFlow.collectAsState()
    val chat = context.bridge.chatFor(room.id)
    val clipboard = LocalClipboard.current
    val androidContext = LocalContext.current
    val scope = rememberCoroutineScope()
    val tap = remember { V4MemberTapState() }
    var moreOpen by remember { mutableStateOf(false) }
    var leaveOpen by remember { mutableStateOf(false) }
    var ownerLeaveOpen by remember { mutableStateOf(false) }
    var dissolveOpen by remember { mutableStateOf(false) }
    val linksViewModel = rememberOwnedViewModel(room.id) { V4InviteLinksViewModel(room.id, context.inviteLinks) }
    val linksState by linksViewModel.uiState.collectAsStateWithLifecycle()
    LaunchedEffect(room.id, perms.canManageInviteLinks) { if (perms.canManageInviteLinks) linksViewModel.load() }
    val currentLink = if (perms.canManageInviteLinks && linksState.phase == V4InviteLinksUiState.Phase.Loaded) linksViewModel.currentLink(linksState.links) else null
    fun copyLink(link: GroupInviteLink) {
        scope.launch { clipboard.setClipEntry(ClipEntry(ClipData.newPlainText("invite link", V4InviteLinkCode.shareUrl(link.code)))) }
        context.toast.show(AppText.string(R.string.v4_groups_link_copied))
    }
    val favorited = uiState.directoryEntries.firstOrNull { it.id == room.id }?.isFavorited == true
    // 019 FR-020 / FR-021 / FR-030：定时静音、媒体分段、按会话翻译。
    val muteController = com.redcode.im.androidapp.feature.roomprofile.rememberRoomMuteController(fallbackToggle = context.bridge.onToggleMute, onMessage = context.toast::show)
    val translateController = com.redcode.im.androidapp.feature.roomprofile.rememberRoomTranslationController(onMessage = context.toast::show)
    val muteClock = com.redcode.im.androidapp.feature.roomprofile.rememberMuteClock()
    val chatMuted = chat?.isEffectivelyMuted(muteClock) == true
    V4GxScaffold(
        title = null,
        onBack = context.nav::back,
        modifier = Modifier.testTag("group-settings-screen"),
        actions = {
            if (perms.canEditInfo) V4RoundButton(onClick = { context.nav.push(V4GxRoute.Manage) }, text = appString(R.string.edit), modifier = Modifier.testTag("groups-profile-edit"))
        },
        overlay = {
            V4ActionSheet(
                visible = moreOpen,
                title = room.name,
                cancelLabel = appString(R.string.v4_action_cancel),
                onDismiss = { moreOpen = false },
                actions =
                    buildList {
                        if (perms.canManageInviteLinks) {
                            add(
                                V4SheetAction(appString(R.string.v4_groups_share_group), R.drawable.v4_ic_share) {
                                    moreOpen = false
                                    if (currentLink != null) androidContext.v4ShareText(V4InviteLinkCode.shareUrl(currentLink.code), room.name) else context.nav.push(V4GxRoute.InviteLinks)
                                },
                            )
                        }
                        if (chat != null) {
                            add(V4SheetAction(appString(if (chat.isPinned) R.string.v4_groups_unpin_chat else R.string.v4_groups_pin_chat), if (chat.isPinned) R.drawable.v4_ic_pin_off else R.drawable.v4_ic_pin) { moreOpen = false; context.bridge.onTogglePin(chat) })
                        }
                        add(V4SheetAction(appString(if (favorited) R.string.v4_groups_unfavorite else R.string.favorite), R.drawable.v4_ic_star) { moreOpen = false; context.viewModel.toggleDirectoryFavorite(room.id) })
                        // 011 T049（原型 groups.js openMore）：原聊天顶栏“⋯”里的会话操作并入群资料“更多”。
                        add(V4SheetAction(appString(R.string.v4_011m_view_pinned), R.drawable.v4_ic_pin) { moreOpen = false; context.bridge.onOpenPinnedMessages(room) })
                        if (perms.canClearHistory(context.bridge.serverStoresMessages())) {
                            add(V4SheetAction(appString(R.string.clear_chat_history), R.drawable.v4_ic_trash, danger = true) { moreOpen = false; context.bridge.onClearHistory(room) })
                        }
                        add(V4SheetAction(appString(R.string.report_group), R.drawable.v4_ic_flag_mobile, danger = true) { moreOpen = false; context.nav.push(V4GxRoute.Report) })
                        if (perms.canLeave) add(V4SheetAction(appString(R.string.v4_groups_leave), R.drawable.v4_ic_logout, danger = true) { moreOpen = false; leaveOpen = true })
                    },
            )
            V4Alert(
                visible = leaveOpen,
                title = AppText.string(R.string.g2_leave_group_title, room.name),
                text = appString(R.string.g2_leave_group_body),
                confirmLabel = appString(R.string.v4_groups_leave),
                danger = true,
                confirmTestTag = "group-leave-confirm",
                onConfirm = {
                    leaveOpen = false
                    context.viewModel.leaveSelectedRoom { roomId -> context.bridge.onLeftGroup(roomId); context.nav.exit() }
                },
                onDismiss = { leaveOpen = false },
            )
            V4Alert(
                visible = ownerLeaveOpen,
                title = appString(R.string.v4_groups_owner_leave_title),
                text = appString(R.string.v4_groups_owner_leave_text),
                confirmLabel = appString(R.string.v4_groups_go_manage),
                onConfirm = { ownerLeaveOpen = false; context.nav.push(V4GxRoute.Manage) },
                onDismiss = { ownerLeaveOpen = false },
            )
            V4MemberActionLayer(context, uiState, facts, tap)
            V4RoomMuteSheet(muteController)
            V4RoomTranslationSheets(translateController)
        },
    ) {
        if (dissolveOpen) {
            GroupDissolveDialog(
                roomName = room.name,
                onConfirm = {
                    dissolveOpen = false
                    context.viewModel.dissolveSelectedRoom { roomId -> context.bridge.onLeftGroup(roomId); context.nav.exit() }
                },
                onDismiss = { dissolveOpen = false },
            )
        }
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
            // 头部（原型 `.profile-hero`）
            Column(Modifier.fillMaxWidth().padding(top = 4.dp, bottom = 16.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                V4CachedAvatar(CachedAvatarKind.Room, room.id, room.avatarObjectKey, room.name, context.accessToken, context.avatarCacheRepository, size = 96.dp)
                Text(room.name, style = V4Theme.typography.xl.copy(fontWeight = FontWeight.SemiBold), color = colors.text, textAlign = TextAlign.Center, maxLines = 2, overflow = TextOverflow.Ellipsis, modifier = Modifier.padding(start = 24.dp, end = 24.dp, top = 12.dp).testTag("groups-profile-name"))
                Text(
                    facts.memberCount?.let { AppText.plural(R.plurals.v4_t052_pl_members, it, it) } ?: appString(R.string.group_member_count_unknown),
                    style = V4Theme.typography.sm,
                    color = colors.textSecondary,
                    modifier = Modifier.padding(top = 4.dp),
                )
            }
            // 快捷操作
            Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                if (chat != null) {
                    V4GxQuickAction(if (chatMuted) R.drawable.v4_ic_bell else R.drawable.v4_ic_mute, appString(if (chatMuted) R.string.v4_groups_unmute else R.string.v4_groups_mute), Modifier.weight(1f).testTag("groups-qa-mute")) { muteController.onQuickAction(chat) }
                }
                V4GxQuickAction(R.drawable.v4_ic_search, appString(R.string.search), Modifier.weight(1f).testTag("groups-qa-search")) { context.bridge.onOpenChatSearch(room) }
                if (perms.canAddMembers) {
                    V4GxQuickAction(R.drawable.v4_ic_user_plus, appString(R.string.add), Modifier.weight(1f).testTag("groups-qa-add")) { context.nav.push(V4GxRoute.AddMembers) }
                } else if (perms.canManageInviteLinks) {
                    V4GxQuickAction(R.drawable.v4_ic_link, appString(R.string.v4_groups_invite_link), Modifier.weight(1f).testTag("groups-qa-link")) { context.nav.push(V4GxRoute.InviteLinks) }
                }
                V4GxQuickAction(R.drawable.v4_ic_more_h, appString(R.string.v4_ct_more), Modifier.weight(1f).testTag("groups-qa-more")) { moreOpen = true }
            }
            Spacer(Modifier.height(16.dp))
            // 群公告
            val announcement = uiState.announcement?.content?.takeIf { it.isNotBlank() }
            if (announcement != null) {
                V4GxCard(Modifier.clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { context.nav.push(V4GxRoute.Announcement) }.testTag("group-open-announcement")) {
                    Column(Modifier.padding(14.dp)) {
                        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            V4Icon(R.drawable.v4_ic_megaphone, contentDescription = null, size = 20.dp, tint = colors.accent)
                            Text(appString(R.string.group_announcement), style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.accent, modifier = Modifier.weight(1f))
                            V4Icon(R.drawable.v4_ic_next, contentDescription = null, size = 14.dp, tint = colors.textTertiary)
                        }
                        Text(announcement, style = V4Theme.typography.md, color = colors.text, maxLines = 5, overflow = TextOverflow.Ellipsis, modifier = Modifier.padding(top = 8.dp))
                        uiState.announcement?.updatedAt?.let {
                            Text(com.redcode.im.androidapp.feature.rooms.groupTime(it), style = V4Theme.typography.xs, color = colors.textTertiary, modifier = Modifier.padding(top = 6.dp))
                        }
                    }
                }
                Spacer(Modifier.height(14.dp))
            } else if (perms.canManage) {
                V4Section {
                    V4ListRow(appString(R.string.v4_groups_publish_announcement), tone = V4RowTone.Accent, leading = { V4Icon(R.drawable.v4_ic_megaphone, null, size = 20.dp, tint = colors.accent) }, onClick = { context.nav.push(V4GxRoute.Announcement) }, modifier = Modifier.testTag("group-open-announcement"))
                }
            }
            // 简介 + 当前邀请链接
            val description = room.description?.takeIf { it.isNotBlank() }
            if (description != null || currentLink != null) {
                V4Section {
                    if (description != null) {
                        Column(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 10.dp).testTag("group-description-readonly")) {
                            Text(description, style = V4Theme.typography.md, color = colors.text)
                            Text(appString(R.string.v4_groups_description_caption), style = V4Theme.typography.xs, color = colors.textSecondary, modifier = Modifier.padding(top = 2.dp))
                        }
                    }
                    if (currentLink != null) {
                        Row(
                            Modifier.fillMaxWidth().v4GxDivider(description != null, colors.separator, 14.dp).clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { copyLink(currentLink) }.padding(start = 14.dp, end = 6.dp, top = 9.dp, bottom = 9.dp).testTag("groups-profile-invite-link"),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Column(Modifier.weight(1f)) {
                                Text(V4InviteLinkCode.displayUrl(currentLink.code), style = V4Theme.typography.md, color = colors.link, maxLines = 1, overflow = TextOverflow.MiddleEllipsis)
                                Text(appString(R.string.v4_groups_link_tap_copy), style = V4Theme.typography.xs, color = colors.textSecondary)
                            }
                            Box(Modifier.padding(4.dp).clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { context.nav.push(V4GxRoute.InviteLinks) }.padding(8.dp).testTag("groups-profile-invite-qr")) {
                                V4Icon(R.drawable.v4_ic_qr, contentDescription = appString(R.string.v4_groups_invite_link), size = 22.dp, tint = colors.accent)
                            }
                        }
                    }
                }
            }
            // 设置区
            V4Section {
                V4SettingsRow(R.drawable.v4_ic_rules, V4IconTint.Indigo, appString(R.string.group_rules), trailing = V4RowTrailing.Value(AppText.string(R.string.group_rule_count, uiState.rules.size), chevron = true), onClick = { context.nav.push(V4GxRoute.Rules) }, modifier = Modifier.testTag("group-open-rules"))
                if (chat != null) {
                    V4SettingsRow(
                        R.drawable.v4_ic_bell,
                        V4IconTint.Red,
                        appString(R.string.v4_groups_notifications),
                        subtitle = com.redcode.im.androidapp.feature.roomprofile.roomMutedUntilText(chat, muteClock),
                        divider = true,
                        trailing = V4RowTrailing.Switch(!chatMuted) { on -> if (on) muteController.unmute(chat) else muteController.openSheet(chat) },
                        modifier = Modifier.testTag("groups-profile-notifications"),
                    )
                }
                if (perms.canManage) {
                    val badge = facts.pendingRequests + facts.pendingApprovals
                    V4SettingsRow(R.drawable.v4_ic_shield, V4IconTint.Blue, appString(R.string.group_management), divider = true, trailing = if (badge > 0) V4RowTrailing.Badge(v4BadgeText(badge)) else V4RowTrailing.Chevron, onClick = { context.nav.push(V4GxRoute.Manage) }, modifier = Modifier.testTag("groups-open-manage"))
                }
            }
            if (chat != null) {
                com.redcode.im.androidapp.feature.roomprofile.V4RoomTranslationSection(translateController, chat)
                com.redcode.im.androidapp.feature.roomprofile.V4RoomMediaSection(room.id, onMessage = context.toast::show)
            }
            // 成员区
            V4GxSectionTitle(AppText.string(R.string.v4_groups_members_section, facts.memberCount ?: facts.rows.size))
            V4GxCard(Modifier.testTag("group-member-preview")) {
                var first = true
                if (perms.canAddMembers) {
                    V4ListRow(appString(R.string.v4_groups_add_members), tone = V4RowTone.Accent, leading = { V4Icon(R.drawable.v4_ic_user_plus, null, size = 22.dp, tint = colors.accent) }, onClick = { context.nav.push(V4GxRoute.AddMembers) }, modifier = Modifier.testTag("group-member-add"))
                    first = false
                }
                facts.rows.take(PROFILE_PREVIEW_MEMBERS).forEach { row ->
                    V4GxMemberRow(row, context.accessToken, context.avatarCacheRepository, divider = !first, onClick = { context.onMemberTapped(uiState, facts, row, tap, adminOnly) }, modifier = Modifier.testTag("group-member-preview-contact-${row.userId}"))
                    first = false
                }
                if (facts.rows.size > PROFILE_PREVIEW_MEMBERS || facts.rows.isEmpty()) {
                    V4ListRow(
                        (facts.memberCount ?: facts.rows.size).let { AppText.plural(R.plurals.v4_t052_pl_view_all_members, it, it) },
                        tone = V4RowTone.Accent,
                        divider = !first,
                        trailing = V4RowTrailing.Chevron,
                        onClick = { context.nav.push(V4GxRoute.Members) },
                        modifier = Modifier.testTag("group-open-members"),
                    )
                } else {
                    V4ListRow(appString(R.string.v4_groups_members_title), divider = !first, trailing = V4RowTrailing.Chevron, onClick = { context.nav.push(V4GxRoute.Members) }, modifier = Modifier.testTag("group-open-members"))
                }
            }
            Spacer(Modifier.height(16.dp))
            V4Section {
                if (perms.canLeave) {
                    V4ListRow(appString(R.string.v4_groups_leave), tone = V4RowTone.Danger, leading = { V4Icon(R.drawable.v4_ic_logout, null, size = 20.dp, tint = colors.danger) }, onClick = { leaveOpen = true }, modifier = Modifier.testTag("group-settings-leave"))
                } else {
                    V4ListRow(appString(R.string.dissolve_group), tone = V4RowTone.Danger, leading = { V4Icon(R.drawable.v4_ic_trash, null, size = 20.dp, tint = colors.danger) }, onClick = { dissolveOpen = true }, modifier = Modifier.testTag("group-settings-dissolve"))
                }
            }
            V4GxBottomSpacer()
        }
    }
}

private const val PROFILE_PREVIEW_MEMBERS = 10

// endregion

// region 群管理中心

@Composable
internal fun V4GroupManagePage(context: V4GxContext, uiState: GroupManagementUiState) {
    val colors = V4Theme.colors
    val facts = rememberV4GroupFacts(context, uiState) ?: return
    val room = facts.room
    val perms = facts.permissions
    val settings = uiState.settings?.settings
    val androidContext = LocalContext.current
    val scope = rememberCoroutineScope()
    var dissolveOpen by remember { mutableStateOf(false) }
    V4GxFeedback(context, uiState.infoMessage, uiState.errorMessage)
    LaunchedEffect(room.id) { context.viewModel.refreshJoinRequests() }
    val linksViewModel = rememberOwnedViewModel(room.id) { V4InviteLinksViewModel(room.id, context.inviteLinks) }
    val linksState by linksViewModel.uiState.collectAsStateWithLifecycle()
    LaunchedEffect(room.id, perms.canManageInviteLinks) { if (perms.canManageInviteLinks) linksViewModel.load() }
    val currentLink = if (linksState.phase == V4InviteLinksUiState.Phase.Loaded) linksViewModel.currentLink(linksState.links) else null
    val avatarPicker =
        rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
            if (uri != null) {
                scope.launch {
                    runCatchingCancellable { readImage(androidContext, uri) }
                        .onSuccess { file -> context.viewModel.uploadRoomAvatar(room.id, file) { } }
                        .onFailure { context.toast.show(AppText.string(R.string.scan_image_read_failed)) }
                }
            }
        }
    V4GxScaffold(title = appString(R.string.group_management), onBack = context.nav::back, modifier = Modifier.testTag("groups-manage")) {
        if (dissolveOpen) {
            GroupDissolveDialog(
                roomName = room.name,
                onConfirm = {
                    dissolveOpen = false
                    context.viewModel.dissolveSelectedRoom { roomId -> context.bridge.onLeftGroup(roomId); context.nav.exit() }
                },
                onDismiss = { dissolveOpen = false },
            )
        }
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
            Row(Modifier.fillMaxWidth().padding(horizontal = 32.dp, vertical = 8.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                V4CachedAvatar(CachedAvatarKind.Room, room.id, room.avatarObjectKey, room.name, context.accessToken, context.avatarCacheRepository, size = 56.dp)
                Column(Modifier.weight(1f)) {
                    Text(room.name, style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 2, overflow = TextOverflow.Ellipsis)
                    Text(
                        listOfNotNull(
                            facts.memberCount?.let { AppText.plural(R.plurals.v4_t052_pl_members, it, it) },
                            appString(if (facts.role == GroupMemberRole.Owner) R.string.v4_groups_you_are_owner else R.string.v4_groups_you_are_admin),
                        ).joinToString(" · "),
                        style = V4Theme.typography.sm,
                        color = colors.textSecondary,
                    )
                }
            }
            V4Section(title = appString(R.string.v4_groups_section_info)) {
                V4SettingsRow(R.drawable.v4_ic_pencil, V4IconTint.Blue, appString(R.string.group_name), trailing = V4RowTrailing.Value(room.name.take(18), chevron = true), onClick = { context.nav.push(V4GxRoute.EditName) }, modifier = Modifier.testTag("group-settings-name"))
                V4SettingsRow(R.drawable.v4_ic_image, V4IconTint.Purple, appString(R.string.update_group_avatar), divider = true, trailing = if (uiState.isUploadingAvatar) V4RowTrailing.Value(appString(R.string.uploading)) else V4RowTrailing.Chevron, onClick = { if (!uiState.isUploadingAvatar) avatarPicker.launch(arrayOf("image/*")) }, modifier = Modifier.testTag("group-avatar-picker"))
                V4SettingsRow(R.drawable.v4_ic_info, V4IconTint.Teal, appString(R.string.group_description), divider = true, trailing = V4RowTrailing.Value(appString(if (room.description.isNullOrBlank()) R.string.v4_groups_not_set else R.string.v4_groups_set), chevron = true), onClick = { context.nav.push(V4GxRoute.EditDescription) }, modifier = Modifier.testTag("group-settings-description"))
                V4SettingsRow(R.drawable.v4_ic_megaphone, V4IconTint.Orange, appString(R.string.group_announcement), divider = true, trailing = V4RowTrailing.Value(appString(if (uiState.announcement?.content.isNullOrBlank()) R.string.v4_groups_not_published else R.string.v4_groups_published), chevron = true), onClick = { context.nav.push(V4GxRoute.Announcement) }, modifier = Modifier.testTag("group-open-announcement"))
                V4SettingsRow(R.drawable.v4_ic_rules, V4IconTint.Indigo, appString(R.string.group_rules), divider = true, trailing = V4RowTrailing.Value(AppText.string(R.string.group_rule_count, uiState.rules.size), chevron = true), onClick = { context.nav.push(V4GxRoute.Rules) }, modifier = Modifier.testTag("group-open-rules"))
            }
            if (settings != null) {
                val review = settings.joinApprovalRequired
                V4Section(title = appString(R.string.v4_groups_section_join), footer = appString(if (review) R.string.v4_groups_join_mode_review_foot else R.string.v4_groups_join_mode_open_foot)) {
                    V4SettingsRow(R.drawable.v4_ic_globe, V4IconTint.Green, appString(R.string.v4_groups_join_mode_open), subtitle = appString(R.string.v4_groups_join_mode_open_sub), trailing = V4RowTrailing.Check(!review), enabled = !uiState.isSubmitting, onClick = { if (review) context.viewModel.updatePermissions(context.currentUserId, joinApproval = false) }, modifier = Modifier.testTag("groups-join-mode-open"))
                    V4SettingsRow(R.drawable.v4_ic_shield, V4IconTint.Orange, appString(R.string.v4_groups_join_mode_review), subtitle = appString(R.string.v4_groups_join_mode_review_sub), divider = true, trailing = V4RowTrailing.Check(review), enabled = !uiState.isSubmitting, onClick = { if (!review) context.viewModel.updatePermissions(context.currentUserId, joinApproval = true) }, modifier = Modifier.testTag("group-join-approval"))
                }
            }
            V4Section(title = appString(R.string.v4_groups_section_members)) {
                var divider = false
                if (perms.canManageInviteLinks) {
                    val summary =
                        when {
                            linksState.phase != V4InviteLinksUiState.Phase.Loaded -> ""
                            currentLink == null -> appString(R.string.v4_groups_not_created)
                            else -> V4InviteLinkFormat.expiryText(currentLink, linksViewModel.now())
                        }
                    V4SettingsRow(R.drawable.v4_ic_link, V4IconTint.Teal, appString(R.string.v4_groups_invite_link), trailing = V4RowTrailing.Value(summary, chevron = true), onClick = { context.nav.push(V4GxRoute.InviteLinks) }, modifier = Modifier.testTag("group-open-invite"))
                    divider = true
                }
                V4SettingsRow(R.drawable.v4_ic_user_check, V4IconTint.Green, appString(R.string.join_requests), divider = divider, trailing = if (facts.pendingRequests > 0) V4RowTrailing.Badge(v4BadgeText(facts.pendingRequests)) else V4RowTrailing.Chevron, onClick = { context.nav.push(V4GxRoute.Requests) }, modifier = Modifier.testTag("group-open-join-requests"))
                V4SettingsRow(R.drawable.v4_ic_inbox, V4IconTint.Purple, appString(R.string.invite_approvals), divider = true, trailing = if (facts.pendingApprovals > 0) V4RowTrailing.Badge(v4BadgeText(facts.pendingApprovals)) else V4RowTrailing.Chevron, onClick = { context.nav.push(V4GxRoute.InviteApprovals) }, modifier = Modifier.testTag("group-open-invite-approvals"))
                V4SettingsRow(R.drawable.v4_ic_users, V4IconTint.Blue, appString(R.string.v4_groups_member_management), divider = true, trailing = V4RowTrailing.Value((facts.memberCount ?: facts.rows.size).toString(), chevron = true), onClick = { context.nav.push(V4GxRoute.Members) }, modifier = Modifier.testTag("group-open-members"))
                V4SettingsRow(R.drawable.v4_ic_shield, V4IconTint.Indigo, appString(R.string.group_admins), divider = true, trailing = V4RowTrailing.Value(facts.adminIds.size.toString(), chevron = true), onClick = { context.nav.push(V4GxRoute.Admins) }, modifier = Modifier.testTag("group-open-admins"))
                val muteSummary = if (settings?.globalMuteEnabled == true) appString(R.string.v4_groups_mute_all_on) else if (facts.mutedIds.isEmpty()) appString(R.string.v4_groups_none) else AppText.string(R.string.v4_groups_people, facts.mutedIds.size)
                V4SettingsRow(R.drawable.v4_ic_mic_off, V4IconTint.Red, appString(R.string.mute_management), divider = true, trailing = V4RowTrailing.Value(muteSummary, chevron = true), onClick = { context.nav.push(V4GxRoute.Mutes) }, modifier = Modifier.testTag("group-open-mutes"))
                V4SettingsRow(R.drawable.v4_ic_user_minus, V4IconTint.Gray, appString(R.string.v4_groups_remove_members), divider = true, onClick = { context.nav.push(V4GxRoute.RemoveMembers) }, modifier = Modifier.testTag("group-member-remove"))
                if (perms.canManage) V4SettingsRow(R.drawable.v4_ic_dp_ban, V4IconTint.Red, appString(R.string.v4_groups_bans_title), divider = true, onClick = { context.nav.push(V4GxRoute.Bans) }, modifier = Modifier.testTag("group-open-bans"))
            }
            if (settings != null) {
                V4Section(title = appString(R.string.v4_groups_section_permissions), footer = appString(R.string.group_member_contact_admins_hint)) {
                    val enabled = !uiState.isSubmitting && !uiState.isLoading
                    fun update(block: () -> Unit) { if (enabled) block() }
                    V4ListRow(appString(R.string.group_member_invite), trailing = V4RowTrailing.Switch(settings.memberCanInvite) { v -> update { context.viewModel.updatePermissions(context.currentUserId, canInvite = v) } }, enabled = enabled, modifier = Modifier.testTag("group-member-invite"))
                    V4ListRow(appString(R.string.group_member_add_friends), divider = true, trailing = V4RowTrailing.Switch(settings.memberCanAddFriends) { v -> update { context.viewModel.updatePermissions(context.currentUserId, canAddFriends = v) } }, enabled = enabled, modifier = Modifier.testTag("group-member-add-friends"))
                    V4ListRow(appString(R.string.group_member_pin_messages), divider = true, trailing = V4RowTrailing.Switch(settings.memberCanPinMessages) { v -> update { context.viewModel.updatePermissions(context.currentUserId, canPinMessages = v) } }, enabled = enabled, modifier = Modifier.testTag("group-member-pin-messages"))
                    V4ListRow(appString(R.string.group_invite_requires_approval), divider = true, trailing = V4RowTrailing.Switch(settings.inviteRequiresApproval) { v -> update { context.viewModel.updatePermissions(context.currentUserId, inviteRequiresApproval = v) } }, enabled = enabled, modifier = Modifier.testTag("group-invite-requires-approval"))
                    V4ListRow(appString(R.string.group_member_create_polls), divider = true, trailing = V4RowTrailing.Switch(settings.memberCanCreatePolls) { v -> update { context.viewModel.updatePermissions(context.currentUserId, memberCanCreatePolls = v) } }, enabled = enabled, modifier = Modifier.testTag("group-member-create-polls"))
                    V4ListRow(appString(R.string.group_member_contact_admins), divider = true, trailing = V4RowTrailing.Switch(settings.memberCanContactAdmins) { v -> update { context.viewModel.updatePermissions(context.currentUserId, memberCanContactAdmins = v) } }, enabled = enabled, modifier = Modifier.testTag("group-member-contact-admins"))
                }
            }
            V4Section {
                V4SettingsRow(R.drawable.v4_ic_history, V4IconTint.Gray, appString(R.string.operation_logs), onClick = { context.nav.push(V4GxRoute.Logs) }, modifier = Modifier.testTag("group-open-logs"))
                V4SettingsRow(R.drawable.v4_ic_flag_mobile, V4IconTint.Red, appString(R.string.report_group), divider = true, onClick = { context.nav.push(V4GxRoute.Report) }, modifier = Modifier.testTag("group-open-report"))
            }
            V4Section(footer = appString(if (perms.canDissolve) R.string.v4_groups_dissolve_foot else R.string.v4_groups_owner_only_foot)) {
                V4ListRow(appString(R.string.transfer_ownership), leading = { V4Icon(R.drawable.v4_ic_crown, null, size = 20.dp, tint = if (perms.canTransfer) colors.accent else colors.textTertiary) }, tone = V4RowTone.Accent, enabled = perms.canTransfer, onClick = { context.nav.push(V4GxRoute.Transfer) }, modifier = Modifier.testTag("groups-transfer-open"))
                V4ListRow(appString(R.string.dissolve_group), leading = { V4Icon(R.drawable.v4_ic_trash, null, size = 20.dp, tint = colors.danger) }, tone = V4RowTone.Danger, divider = true, enabled = perms.canDissolve, onClick = { dissolveOpen = true }, modifier = Modifier.testTag("group-settings-dissolve"))
            }
            V4GxBottomSpacer()
        }
    }
}

// endregion

// region 成员列表 / 移出

@Composable
internal fun V4GroupMembersPage(context: V4GxContext, uiState: GroupManagementUiState, removal: Boolean) {
    val colors = V4Theme.colors
    val facts = rememberV4GroupFacts(context, uiState) ?: return
    val perms = facts.permissions
    val adminOnly by GroupMemberProfilePrivacy.adminOnlyFlow.collectAsState()
    var query by rememberSaveable { mutableStateOf("") }
    var selected by remember { mutableStateOf(setOf<String>()) }
    var banSelected by remember { mutableStateOf(false) }
    var confirmRemove by remember { mutableStateOf(false) }
    val tap = remember { V4MemberTapState() }
    V4GxFeedback(context, uiState.infoMessage, uiState.errorMessage)
    val rows = facts.rows.filter { V4GroupMemberRow.matches(it, query) }
    val staff = rows.filter { it.role != GroupMemberRole.Member }
    val members = rows.filter { it.role == GroupMemberRole.Member }
    val total = facts.memberCount ?: facts.rows.size
    fun removable(row: V4GroupMemberRow): Boolean = facts.permissions.memberActions(row.role, row.isSelf, row.isMuted).contains(V4MemberAction.Remove)
    V4GxScaffold(
        title = appString(if (removal) R.string.v4_groups_remove_members else R.string.v4_groups_members_title),
        subtitle = AppText.string(R.string.v4_groups_people, total),
        onBack = context.nav::back,
        modifier = Modifier.testTag(if (removal) "groups-remove-members" else "group-members-screen"),
        actions = {
            if (!removal && perms.canManage) {
                V4RoundButton(onClick = { context.nav.push(V4GxRoute.RemoveMembers) }, icon = R.drawable.v4_ic_user_minus, contentDescription = appString(R.string.v4_groups_remove_members), modifier = Modifier.testTag("groups-members-remove-mode"))
            }
        },
        foot =
            if (removal) {
                {
                    Column(Modifier.fillMaxWidth()) {
                        Row(
                            Modifier
                                .fillMaxWidth()
                                .clickable(enabled = !uiState.isSubmitting) { banSelected = !banSelected }
                                .padding(bottom = 10.dp)
                                .testTag("groups-remove-also-ban"),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            V4GxCheck(banSelected)
                            Spacer(Modifier.width(10.dp))
                            Column(Modifier.weight(1f)) {
                                Text(appString(R.string.v4_groups_remove_also_ban), style = V4Theme.typography.sm, color = colors.text)
                                Text(appString(R.string.v4_groups_remove_also_ban_hint), style = V4Theme.typography.xs, color = colors.textSecondary)
                            }
                        }
                        V4GxButton(
                            AppText.string(if (banSelected) R.string.v4_groups_remove_ban_count else R.string.v4_groups_remove_count, selected.size),
                            { confirmRemove = true },
                            Modifier.fillMaxWidth().testTag("groups-remove-submit"),
                            kind = V4GxButtonKind.Danger,
                            enabled = selected.isNotEmpty() && !uiState.isSubmitting,
                            large = true,
                            loading = uiState.isSubmitting,
                        )
                    }
                }
            } else {
                null
            },
        overlay = {
            V4MemberActionLayer(context, uiState, facts, tap)
            val targets = facts.rows.filter { it.userId in selected }
            val names = targets.joinToString("、") { it.title }
            val body =
                if (banSelected) {
                    val base = appString(R.string.v4_groups_ban_body)
                    if (targets.any { it.role != GroupMemberRole.Member }) "$base\n${appString(R.string.v4_groups_remove_also_ban_hint)}" else base
                } else {
                    appString(R.string.v4_groups_remove_body)
                }
            V4Alert(
                visible = confirmRemove,
                title = AppText.string(if (banSelected) R.string.v4_groups_ban_title else R.string.v4_groups_remove_confirm, names),
                text = body,
                confirmLabel = appString(if (banSelected) R.string.v4_groups_ban_confirm else R.string.remove),
                danger = true,
                confirmTestTag = "groups-remove-confirm",
                onConfirm = {
                    confirmRemove = false
                    context.viewModel.removeMembers(targets.map { it.member }, ban = banSelected)
                    selected = emptySet()
                    banSelected = false
                    context.nav.back()
                },
                onDismiss = { confirmRemove = false },
            )
        },
    ) {
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
            V4SearchField(query, { query = it }, background = V4Theme.colors.sectionBackground, placeholder = appString(R.string.v4_groups_search_members), modifier = Modifier.padding(horizontal = 16.dp).testTag("group-members-search"))
            Spacer(Modifier.height(10.dp))
            if (!removal && (perms.canAddMembers || perms.canManageInviteLinks)) {
                V4Section {
                    if (perms.canAddMembers) {
                        V4ListRow(appString(R.string.v4_groups_add_members), tone = V4RowTone.Accent, leading = { V4Icon(R.drawable.v4_ic_user_plus, null, size = 22.dp, tint = colors.accent) }, onClick = { context.nav.push(V4GxRoute.AddMembers) }, modifier = Modifier.testTag("groups-members-add"))
                    }
                    if (perms.canManageInviteLinks) {
                        V4ListRow(appString(R.string.v4_groups_invite_via_link), tone = V4RowTone.Accent, divider = perms.canAddMembers, leading = { V4Icon(R.drawable.v4_ic_link, null, size = 22.dp, tint = colors.accent) }, onClick = { context.nav.push(V4GxRoute.InviteLinks) }, modifier = Modifier.testTag("groups-members-invite-link"))
                    }
                }
            }
            if (rows.isEmpty()) {
                V4GxEmpty(R.drawable.v4_ic_search, appString(if (query.isBlank()) R.string.group_member_count_unknown else R.string.v4_groups_no_member_match))
            }
            listOf(staff to R.string.v4_groups_staff_section, members to R.string.v4_groups_members_section).forEach { (list, titleRes) ->
                if (list.isEmpty()) return@forEach
                V4GxSectionTitle(AppText.string(titleRes, list.size))
                V4GxCard {
                    list.forEachIndexed { index, row ->
                        if (removal) {
                            val canRemove = removable(row)
                            val checked = row.userId in selected
                            V4GxMemberRow(
                                row,
                                context.accessToken,
                                context.avatarCacheRepository,
                                divider = index > 0,
                                enabled = canRemove,
                                leading = { if (canRemove) V4GxCheck(checked) else Box(Modifier.padding(0.dp)) { V4GxCheck(false, enabled = false) } },
                                onClick = { selected = if (checked) selected - row.userId else selected + row.userId },
                                modifier = Modifier.testTag("groups-remove-row-${row.userId}"),
                            )
                        } else {
                            val hasActions = perms.memberActions(row.role, row.isSelf, row.isMuted).isNotEmpty()
                            V4GxMemberRow(
                                row,
                                context.accessToken,
                                context.avatarCacheRepository,
                                divider = index > 0,
                                trailing =
                                    if (hasActions) {
                                        {
                                            Box(Modifier.clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { tap.row = row }.padding(6.dp).testTag("groups-member-more-${row.userId}")) {
                                                V4Icon(R.drawable.v4_ic_more_h, contentDescription = appString(R.string.v4_ct_more), size = 20.dp, tint = colors.textSecondary)
                                            }
                                        }
                                    } else {
                                        null
                                    },
                                onClick = { context.onMemberTapped(uiState, facts, row, tap, adminOnly) },
                                modifier = Modifier.testTag("group-member-row-${row.userId}"),
                            )
                        }
                    }
                }
            }
            if (!removal && perms.canManage) V4GxFooter(appString(R.string.v4_groups_members_manage_foot))
            V4GxBottomSpacer()
        }
    }
}

// endregion

// region 邀请链接管理

@Composable
internal fun V4InviteLinksPage(context: V4GxContext, uiState: GroupManagementUiState) {
    val colors = V4Theme.colors
    val room = uiState.selectedRoom ?: return
    val linksViewModel = rememberOwnedViewModel(room.id) { V4InviteLinksViewModel(room.id, context.inviteLinks) }
    val state by linksViewModel.uiState.collectAsStateWithLifecycle()
    val clipboard = LocalClipboard.current
    val androidContext = LocalContext.current
    val scope = rememberCoroutineScope()
    val forcedReview = uiState.settings?.settings?.joinApprovalRequired == true
    val current = linksViewModel.currentLink(state.links)
    val others = linksViewModel.otherLinks(state.links)
    var draft by remember(room.id) { mutableStateOf<V4InviteLinkDraft?>(null) }
    val effectiveDraft = draft ?: current?.let(V4InviteLinkDraft::from) ?: V4InviteLinkDraft()
    var expiryOpen by remember { mutableStateOf(false) }
    var limitOpen by remember { mutableStateOf(false) }
    var customOpen by remember { mutableStateOf(false) }
    var customText by remember { mutableStateOf("") }
    var customError by remember { mutableStateOf<String?>(null) }
    var resetTarget by remember { mutableStateOf<GroupInviteLink?>(null) }
    var deleteTarget by remember { mutableStateOf<GroupInviteLink?>(null) }
    var otherMenu by remember { mutableStateOf<GroupInviteLink?>(null) }
    LaunchedEffect(room.id) { linksViewModel.load() }
    LaunchedEffect(state.toast) { state.toast?.let { context.toast.show(it); linksViewModel.consumeToast() } }
    LaunchedEffect(state.errorMessage) { state.errorMessage?.let { context.toast.show(it); linksViewModel.clearError() } }
    fun copy(link: GroupInviteLink) {
        scope.launch { clipboard.setClipEntry(ClipEntry(ClipData.newPlainText("invite link", V4InviteLinkCode.shareUrl(link.code)))) }
        context.toast.show(AppText.string(R.string.v4_groups_link_copied))
    }
    V4GxScaffold(
        title = appString(R.string.v4_groups_invite_link),
        onBack = context.nav::back,
        modifier = Modifier.testTag("groups-invite-links"),
        overlay = {
            V4ActionSheet(
                visible = expiryOpen,
                title = appString(R.string.v4_groups_link_expiry),
                cancelLabel = appString(R.string.v4_action_cancel),
                onDismiss = { expiryOpen = false },
                actions = V4InviteExpiryOption.entries.map { option -> V4SheetAction(appString(option.titleRes) + if (option.seconds == effectiveDraft.expiresInSeconds) "  ✓" else "") { expiryOpen = false; draft = effectiveDraft.copy(expiresInSeconds = option.seconds) } },
            )
            V4ActionSheet(
                visible = limitOpen,
                title = appString(R.string.v4_groups_link_limit),
                cancelLabel = appString(R.string.v4_action_cancel),
                onDismiss = { limitOpen = false },
                actions =
                    V4InviteLinkDraft.MAX_USES_PRESETS.map { preset ->
                        val label = preset?.let { AppText.string(R.string.v4_groups_limit_people, it) } ?: appString(R.string.v4_groups_limit_unlimited)
                        V4SheetAction(label + if (preset == effectiveDraft.maxUses) "  ✓" else "") { limitOpen = false; draft = effectiveDraft.copy(maxUses = preset) }
                    } + V4SheetAction(appString(R.string.v4_groups_limit_custom)) {
                        limitOpen = false
                        customText = effectiveDraft.maxUses?.toString().orEmpty()
                        customError = null
                        customOpen = true
                    },
            )
            V4FormAlert(
                visible = customOpen,
                title = appString(R.string.v4_groups_limit_custom),
                text = appString(R.string.v4_groups_limit_custom_hint),
                confirmLabel = appString(R.string.v4_groups_confirm),
                confirmTag = "groups-limit-custom-confirm",
                onConfirm = {
                    V4InviteLinkDraft.parseMaxUses(customText)
                        .onSuccess { value -> draft = effectiveDraft.copy(maxUses = value); customOpen = false }
                        .onFailure { error -> customError = AppText.string(((error as? V4DraftProblemException)?.problem ?: V4InviteLinkDraft.Problem.MaxUsesOutOfRange).messageRes) }
                },
                onDismiss = { customOpen = false },
            ) {
                V4Field(customText, { customText = it.take(7); customError = null }, placeholder = "100", keyboardType = KeyboardType.Number, error = customError, fieldTag = "groups-limit-custom-input")
            }
            V4Alert(
                visible = resetTarget != null,
                title = appString(R.string.v4_groups_link_reset_title),
                text = appString(R.string.v4_groups_link_reset_text),
                confirmLabel = appString(R.string.v4_groups_link_reset),
                danger = true,
                confirmTestTag = "groups-link-reset-confirm",
                onConfirm = { resetTarget?.let(linksViewModel::reset); resetTarget = null },
                onDismiss = { resetTarget = null },
            )
            V4Alert(
                visible = deleteTarget != null,
                title = appString(R.string.v4_groups_link_delete_title),
                text = appString(R.string.v4_groups_link_delete_text),
                confirmLabel = appString(R.string.v4_groups_link_delete),
                danger = true,
                confirmTestTag = "groups-link-delete-confirm",
                onConfirm = { deleteTarget?.let(linksViewModel::delete); deleteTarget = null },
                onDismiss = { deleteTarget = null },
            )
            V4ActionSheet(
                visible = otherMenu != null,
                title = otherMenu?.let { V4InviteLinkCode.displayUrl(it.code) },
                cancelLabel = appString(R.string.v4_action_cancel),
                onDismiss = { otherMenu = null },
                actions =
                    buildList {
                        val link = otherMenu ?: return@buildList
                        if (linksViewModel.stateOf(link).isUsable) {
                            add(V4SheetAction(appString(R.string.v4_groups_link_copy), R.drawable.v4_ic_copy) { otherMenu = null; copy(link) })
                            add(V4SheetAction(appString(R.string.v4_groups_link_reset), R.drawable.v4_ic_refresh) { otherMenu = null; resetTarget = link })
                        }
                        add(V4SheetAction(appString(R.string.v4_groups_link_delete), R.drawable.v4_ic_trash, danger = true) { otherMenu = null; deleteTarget = link })
                    },
            )
        },
    ) {
        when (val phase = state.phase) {
            V4InviteLinksUiState.Phase.Loading -> V4Loading(Modifier.fillMaxWidth().padding(top = 80.dp))
            V4InviteLinksUiState.Phase.Unsupported -> V4GxEmpty(R.drawable.v4_ic_link, appString(R.string.v4_groups_link_unsupported), modifier = Modifier.testTag("groups-links-unsupported"))
            is V4InviteLinksUiState.Phase.Failed -> V4ErrorState(appString(R.string.v4_groups_link_load_failed), text = phase.message, actionLabel = appString(R.string.retry), onRetry = linksViewModel::load, modifier = Modifier.fillMaxWidth().padding(top = 24.dp))
            V4InviteLinksUiState.Phase.Loaded ->
                Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
                    if (current != null) {
                        val linkState = linksViewModel.stateOf(current)
                        V4GxCard(Modifier.padding(top = 4.dp).testTag("groups-current-link")) {
                            Column(Modifier.padding(14.dp)) {
                                V4GxLinkBox(V4InviteLinkCode.displayUrl(current.code), onCopy = { copy(current) })
                                Row(Modifier.padding(top = 10.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                    V4GxTag(appString(linkState.titleRes), if (linkState.isUsable) V4GxTagKind.Admin else V4GxTagKind.Plain)
                                    Text(
                                        listOf(V4InviteLinkFormat.expiryText(current, linksViewModel.now()), V4InviteLinkFormat.usageText(current)).joinToString(" · ") +
                                            if (current.requireReview) " · " + appString(R.string.v4_groups_join_mode_review) else "",
                                        style = V4Theme.typography.sm,
                                        color = colors.textSecondary,
                                        maxLines = 2,
                                        modifier = Modifier.testTag("groups-current-link-meta"),
                                    )
                                }
                                Row(Modifier.fillMaxWidth().padding(top = 12.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                    V4GxButton(appString(R.string.v4_groups_link_copy), { copy(current) }, Modifier.weight(1f).testTag("groups-link-copy"), icon = R.drawable.v4_ic_copy)
                                    V4GxButton(appString(R.string.v4_groups_link_share), { androidContext.v4ShareText(V4InviteLinkCode.shareUrl(current.code), room.name) }, Modifier.weight(1f).testTag("groups-link-share"), kind = V4GxButtonKind.Soft, icon = R.drawable.v4_ic_share)
                                }
                                Row(Modifier.fillMaxWidth().padding(top = 10.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                    V4GxButton(appString(R.string.v4_groups_link_reset), { resetTarget = current }, Modifier.weight(1f).testTag("groups-link-reset"), kind = V4GxButtonKind.Neutral, icon = R.drawable.v4_ic_refresh, loading = state.busyLinkId == current.id)
                                    V4GxButton(appString(R.string.v4_groups_link_delete), { deleteTarget = current }, Modifier.weight(1f).testTag("groups-link-delete"), kind = V4GxButtonKind.Neutral, icon = R.drawable.v4_ic_trash)
                                }
                            }
                        }
                        Spacer(Modifier.height(18.dp))
                        V4GxQrCard(V4InviteLinkCode.shareUrl(current.code), room.name, room.id, room.avatarObjectKey, context.accessToken, context.avatarCacheRepository)
                        Spacer(Modifier.height(8.dp))
                    } else {
                        V4GxCard(Modifier.padding(top = 4.dp).testTag("groups-no-link")) {
                            Column(Modifier.fillMaxWidth().padding(20.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                                V4Icon(R.drawable.v4_ic_link, contentDescription = null, size = 30.dp, tint = colors.accent)
                                Text(appString(R.string.v4_groups_link_none_title), style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text, modifier = Modifier.padding(top = 10.dp))
                                Text(appString(R.string.v4_groups_link_none_text), style = V4Theme.typography.sm, color = colors.textSecondary, textAlign = TextAlign.Center, modifier = Modifier.padding(top = 4.dp))
                            }
                        }
                        Spacer(Modifier.height(8.dp))
                    }
                    V4Section(title = appString(R.string.v4_groups_link_settings), footer = appString(if (forcedReview) R.string.v4_groups_link_review_forced else R.string.v4_groups_link_settings_foot)) {
                        V4SettingsRow(R.drawable.v4_ic_clock, V4IconTint.Blue, appString(R.string.v4_groups_link_expiry), trailing = V4RowTrailing.Value(effectiveDraft.expiryTitle(), chevron = true), onClick = { expiryOpen = true }, modifier = Modifier.testTag("groups-link-expiry"))
                        V4SettingsRow(R.drawable.v4_ic_users, V4IconTint.Green, appString(R.string.v4_groups_link_limit), divider = true, trailing = V4RowTrailing.Value(effectiveDraft.limitTitle(), chevron = true), onClick = { limitOpen = true }, modifier = Modifier.testTag("groups-link-limit"))
                        V4SettingsRow(
                            R.drawable.v4_ic_shield,
                            V4IconTint.Orange,
                            appString(R.string.v4_groups_link_review),
                            divider = true,
                            trailing = V4RowTrailing.Switch(forcedReview || effectiveDraft.requireReview) { v -> if (!forcedReview) draft = effectiveDraft.copy(requireReview = v) },
                            enabled = !forcedReview,
                            modifier = Modifier.testTag("groups-link-review"),
                        )
                    }
                    val canCreate = linksViewModel.canCreateMore(state)
                    V4Section(footer = appString(if (canCreate) R.string.v4_groups_link_create_foot else R.string.v4_groups_link_error_max)) {
                        V4ListRow(
                            appString(if (current == null) R.string.v4_groups_link_create else R.string.v4_groups_link_create_new),
                            tone = V4RowTone.Accent,
                            enabled = canCreate && !state.isCreating,
                            leading = { V4Icon(R.drawable.v4_ic_plus, null, size = 20.dp, tint = colors.accent) },
                            onClick = { linksViewModel.create(effectiveDraft, forcedReview) },
                            modifier = Modifier.testTag("groups-link-create"),
                        )
                    }
                    if (others.isNotEmpty()) {
                        V4Section(title = appString(R.string.v4_groups_link_others), footer = appString(R.string.v4_groups_link_others_foot)) {
                            others.forEachIndexed { index, link ->
                                val linkState = linksViewModel.stateOf(link)
                                Row(
                                    Modifier
                                        .fillMaxWidth()
                                        .v4GxDivider(index > 0, colors.separator, 14.dp)
                                        .clickable(remember(link.id) { MutableInteractionSource() }, indication = null, role = Role.Button) { otherMenu = link }
                                        .padding(horizontal = 14.dp, vertical = 10.dp)
                                        .testTag("groups-other-link-${link.id}"),
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                                ) {
                                    Column(Modifier.weight(1f)) {
                                        Text(V4InviteLinkCode.displayUrl(link.code), style = V4Theme.typography.md, color = if (linkState.isUsable) colors.text else colors.textTertiary, maxLines = 1, overflow = TextOverflow.MiddleEllipsis)
                                        Text(
                                            listOf(V4InviteLinkFormat.expiryText(link, linksViewModel.now()), V4InviteLinkFormat.usageText(link)).joinToString(" · "),
                                            style = V4Theme.typography.xs,
                                            color = colors.textSecondary,
                                            maxLines = 1,
                                        )
                                    }
                                    V4GxTag(
                                        appString(linkState.titleRes),
                                        when (linkState) {
                                            V4InviteLinkState.Active -> V4GxTagKind.Admin
                                            V4InviteLinkState.Full, V4InviteLinkState.Expired -> V4GxTagKind.Plain
                                            else -> V4GxTagKind.Muted
                                        },
                                        modifier = Modifier.testTag("groups-other-link-state-${linkState.name.lowercase()}"),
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
