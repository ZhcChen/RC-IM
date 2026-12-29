package com.redcode.im.androidapp.feature.rooms

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.GroupMemberProfilePrivacy
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.rooms.v4.V4GmFormAlert
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4OverlayHost
import com.redcode.im.androidapp.ui.v4.V4Theme

/**
 * 群内「直接联系」判定（群设置 member_can_contact_admins）：
 * - 点自己恒不可；
 * - 群主/管理员不受开关限制，可联系任何其他成员；
 * - 普通成员仅在开关开启时可联系群主/管理员，普通成员之间不可。
 * 角色/设置未加载时按普通成员、开关关闭处理（保持无反应；服务端仍是最终裁决）。
 */
fun canContactGroupMember(
    viewerRole: GroupMemberRole,
    targetRole: GroupMemberRole,
    memberCanContactAdmins: Boolean,
    isSelf: Boolean,
): Boolean =
    when {
        isSelf -> false
        viewerRole.isManager -> true
        else -> memberCanContactAdmins && targetRole.isManager
    }

/** 资料卡展示对象。 */
data class GroupMemberContactTarget(
    val userId: String,
    val username: String,
    val displayName: String,
    val role: GroupMemberRole,
    val avatarUrl: String? = null,
    val avatarObjectKey: String? = null,
) {
    /** 交给私聊打开逻辑（POST /friends/{id}/chat）的联系人形态；服务端不校验好友关系。 */
    fun toContact(): Contact =
        Contact(
            userId = userId,
            accountName = username,
            displayName = displayName,
            avatarUrl = avatarUrl,
            avatarObjectKey = avatarObjectKey,
        )
}

/**
 * 成员在群内的角色：群主以 room.ownerId 为准（成员角色缺失时兜底），管理员以成员角色或管理员列表为准。
 */
fun groupMemberRoleOf(member: RoomMember, ownerId: String?, adminIds: Set<String> = emptySet()): GroupMemberRole =
    when {
        !ownerId.isNullOrBlank() && member.userId == ownerId -> GroupMemberRole.Owner
        member.userId in adminIds -> GroupMemberRole.Admin
        else -> GroupMemberRole.fromWire(member.role)
    }

/** 显示名：我方给对方的好友备注（本地联系人优先，无联系人时用服务端随成员返回的 friendRemark）优先，其次昵称、用户名（RoomMember.displayName）。 */
fun groupMemberContactName(member: RoomMember, friend: Contact?): String =
    groupMemberLabel(member, if (friend != null) friend.remark else member.friendRemark).primary

fun groupMemberContactTarget(member: RoomMember, role: GroupMemberRole, friend: Contact?): GroupMemberContactTarget =
    GroupMemberContactTarget(
        userId = member.userId,
        username = member.username,
        displayName = groupMemberContactName(member, friend),
        role = role,
        avatarUrl = member.avatarUrl ?: friend?.avatarUrl,
        avatarObjectKey = member.avatarObjectKey ?: friend?.avatarObjectKey,
    )

/**
 * 按目标用户解析可联系的资料卡对象；不可联系（本人、无权限、非群成员）返回 null，调用方保持无反应。
 */
fun resolveGroupMemberContact(
    targetUserId: String,
    currentUserId: String,
    viewerRole: GroupMemberRole,
    memberCanContactAdmins: Boolean,
    members: List<RoomMember>,
    ownerId: String?,
    adminIds: Set<String> = emptySet(),
    friends: List<Contact> = emptyList(),
): GroupMemberContactTarget? {
    if (targetUserId.isBlank()) return null
    val member = members.firstOrNull { it.userId == targetUserId } ?: return null
    val role = groupMemberRoleOf(member, ownerId, adminIds)
    val isSelf = currentUserId.isNotBlank() && targetUserId == currentUserId
    if (!canContactGroupMember(viewerRole, role, memberCanContactAdmins, isSelf)) return null
    return groupMemberContactTarget(member, role, friends.firstOrNull { it.userId == targetUserId })
}

/**
 * 「群成员资料仅群主/管理员可见」（后台 `group_member_profile_admin_only`）的客户端判定：
 * 开关开启 且 不是自己 且 不是好友 且 查看者不是群主/管理员 且 目标不是群主/管理员 → 受限。
 * 客户端只看当前群的角色；服务端按所有共同群裁决，客户端放行而服务端拒绝时由 40305 兜底提示。
 */
fun isGroupMemberProfileRestricted(
    adminOnly: Boolean,
    viewerRole: GroupMemberRole,
    targetRole: GroupMemberRole,
    isSelf: Boolean,
    isFriend: Boolean,
): Boolean = adminOnly && !isSelf && !isFriend && !viewerRole.isManager && !targetRole.isManager

/** 群内点击成员头像/名称/列表行的结果；调用方拿到 null 时保持无反应。 */
sealed interface GroupMemberTapAction {
    /** 弹资料卡。 */
    data class OpenCard(val target: GroupMemberContactTarget) : GroupMemberTapAction

    /** 受「群成员资料仅群主/管理员可见」限制：不打开资料，给出轻提示「无权查看该成员资料」。 */
    data object Restricted : GroupMemberTapAction
}

/**
 * 群内点成员：先按资料可见性开关判定受限（受限给轻提示），否则沿用「直接联系」判定弹资料卡或无反应。
 * 开关关闭时结果与 [resolveGroupMemberContact] 完全一致。
 */
fun resolveGroupMemberTap(
    targetUserId: String,
    currentUserId: String,
    viewerRole: GroupMemberRole,
    memberCanContactAdmins: Boolean,
    members: List<RoomMember>,
    ownerId: String?,
    adminIds: Set<String> = emptySet(),
    friends: List<Contact> = emptyList(),
    adminOnly: Boolean = GroupMemberProfilePrivacy.adminOnly,
): GroupMemberTapAction? {
    if (targetUserId.isBlank()) return null
    val member = members.firstOrNull { it.userId == targetUserId } ?: return null
    val isSelf = currentUserId.isNotBlank() && targetUserId == currentUserId
    val restricted =
        isGroupMemberProfileRestricted(
            adminOnly = adminOnly,
            viewerRole = viewerRole,
            targetRole = groupMemberRoleOf(member, ownerId, adminIds),
            isSelf = isSelf,
            isFriend = friends.any { it.userId == targetUserId },
        )
    if (restricted) return GroupMemberTapAction.Restricted
    return resolveGroupMemberContact(
        targetUserId = targetUserId,
        currentUserId = currentUserId,
        viewerRole = viewerRole,
        memberCanContactAdmins = memberCanContactAdmins,
        members = members,
        ownerId = ownerId,
        adminIds = adminIds,
        friends = friends,
    )?.let(GroupMemberTapAction::OpenCard)
}

/** 群管理页（设置宫格/成员列表）点击成员时的结果；viewer 角色以群主 id 与管理员列表为准。 */
fun GroupManagementUiState.memberTapAction(
    member: RoomMember,
    currentUserId: String,
    adminOnly: Boolean = GroupMemberProfilePrivacy.adminOnly,
): GroupMemberTapAction? {
    val room = selectedRoom ?: return null
    val adminIds = admins.map { it.adminId }.toSet()
    return resolveGroupMemberTap(
        targetUserId = member.userId,
        currentUserId = currentUserId,
        viewerRole = viewerRoleIn(room.ownerId, adminIds, currentUserId),
        memberCanContactAdmins = settings?.settings?.memberCanContactAdmins == true,
        members = members,
        ownerId = room.ownerId,
        adminIds = adminIds,
        friends = contacts,
        adminOnly = adminOnly,
    )
}

/** 群管理页点击成员时的资料卡对象（不含可见性开关判定）。 */
fun GroupManagementUiState.memberContactTarget(member: RoomMember, currentUserId: String): GroupMemberContactTarget? {
    val room = selectedRoom ?: return null
    val adminIds = admins.map { it.adminId }.toSet()
    return resolveGroupMemberContact(
        targetUserId = member.userId,
        currentUserId = currentUserId,
        viewerRole = viewerRoleIn(room.ownerId, adminIds, currentUserId),
        memberCanContactAdmins = settings?.settings?.memberCanContactAdmins == true,
        members = members,
        ownerId = room.ownerId,
        adminIds = adminIds,
        friends = contacts,
    )
}

private fun GroupManagementUiState.viewerRoleIn(ownerId: String?, adminIds: Set<String>, currentUserId: String): GroupMemberRole =
    when {
        currentUserId.isNotBlank() && currentUserId == ownerId -> GroupMemberRole.Owner
        currentUserId in adminIds -> GroupMemberRole.Admin
        else -> GroupMemberRole.fromWire(members.firstOrNull { it.userId == currentUserId }?.role)
    }

/** 打开与资料卡对象的私聊：成功回调 onOpened（调用方负责跳转），失败回调本地化错误文案。 */
typealias GroupMemberDirectChatOpener =
    (target: GroupMemberContactTarget, onOpened: () -> Unit, onFailed: (String) -> Unit) -> Unit

/**
 * 资料卡宿主（v4 外观，011 T031）：持有“打开中 / 错误”状态；target 为空不显示。弹窗放在独立窗口（V4OverlayHost），
 * 群资料页与聊天页都可直接调用。
 */
@Composable
fun GroupMemberContactHost(
    target: GroupMemberContactTarget?,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onOpenDirectChat: GroupMemberDirectChatOpener,
    onDismiss: () -> Unit,
) {
    if (target == null) return
    key(target.userId) {
        var opening by remember { mutableStateOf(false) }
        var error by remember { mutableStateOf<String?>(null) }
        V4OverlayHost(onDismissed = onDismiss) { visible, dismiss ->
            GroupMemberContactCard(
                visible = visible,
                target = target,
                accessToken = accessToken,
                avatarCacheRepository = avatarCacheRepository,
                isOpening = opening,
                errorMessage = error,
                onSendMessage = {
                    if (!opening) {
                        opening = true
                        error = null
                        onOpenDirectChat(
                            target,
                            {
                                opening = false
                                onDismiss()
                            },
                            { message ->
                                opening = false
                                error = message
                            },
                        )
                    }
                },
                onDismiss = { if (!opening) dismiss() },
            )
        }
    }
}

/** 简易资料卡：头像、显示名、角色标签与「发消息」按钮；不提供加好友。 */
@Composable
private fun androidx.compose.foundation.layout.BoxScope.GroupMemberContactCard(
    visible: Boolean,
    target: GroupMemberContactTarget,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    isOpening: Boolean,
    errorMessage: String?,
    onSendMessage: () -> Unit,
    onDismiss: () -> Unit,
) {
    val colors = V4Theme.colors
    V4GmFormAlert(
        visible = visible,
        title = "",
        confirmLabel = if (isOpening) appString(R.string.processing) else appString(R.string.send_message),
        onConfirm = onSendMessage,
        onDismiss = onDismiss,
        confirmEnabled = !isOpening,
        confirmTag = "group-member-contact-send",
        dismissEnabled = !isOpening,
        cancelLabel = appString(R.string.cancel),
    ) {
        Column(Modifier.fillMaxWidth().testTag("group-member-contact-card"), horizontalAlignment = Alignment.CenterHorizontally) {
            V4CachedAvatar(CachedAvatarKind.User, target.userId, target.avatarObjectKey, target.displayName, accessToken, avatarCacheRepository, size = 72.dp)
            Spacer(Modifier.height(12.dp))
            Text(
                target.displayName,
                style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold),
                color = colors.text,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                textAlign = TextAlign.Center,
                modifier = Modifier.testTag("group-member-contact-name"),
            )
            target.username.trim().takeIf { it.isNotEmpty() }?.let {
                Text("@$it", style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
            groupMemberRoleTag(target.role)?.let { tag ->
                val (fg, bg) = if (target.role == GroupMemberRole.Owner) colors.accent to colors.accentSoft else colors.success to colors.online.copy(alpha = 0.14f)
                Spacer(Modifier.height(8.dp))
                Text(
                    tag,
                    style = V4Theme.typography.xs.copy(fontWeight = FontWeight.SemiBold),
                    color = fg,
                    modifier = Modifier.background(bg, CircleShape).padding(horizontal = 10.dp, vertical = 3.dp).testTag("group-member-contact-role"),
                )
            }
            if (!errorMessage.isNullOrBlank()) {
                Spacer(Modifier.height(10.dp))
                Text(
                    errorMessage,
                    style = V4Theme.typography.sm,
                    color = colors.danger,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.testTag("group-member-contact-error"),
                )
            }
        }
    }
}

@Composable
private fun groupMemberRoleTag(role: GroupMemberRole): String? =
    when (role) {
        GroupMemberRole.Owner -> appString(R.string.group_role_owner_tag)
        GroupMemberRole.Admin -> appString(R.string.group_role_admin_tag)
        GroupMemberRole.Member -> null
    }
