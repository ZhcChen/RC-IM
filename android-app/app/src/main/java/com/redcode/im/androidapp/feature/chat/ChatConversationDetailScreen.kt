package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.feature.roomprofile.V4RoomMuteSheet
import com.redcode.im.androidapp.feature.roomprofile.V4RoomTranslationSheets
import com.redcode.im.androidapp.ui.v4.V4ToastHost
import androidx.annotation.DrawableRes
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.chat.isEffectivelyMuted
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.feature.chat.v4.V4ChatInfoContactState
import com.redcode.im.androidapp.feature.chat.v4.V4ChatInfoItem
import com.redcode.im.androidapp.feature.chat.v4.V4ChatPageScaffold
import com.redcode.im.androidapp.feature.chat.v4.v4ChatInfoClearEnabled
import com.redcode.im.androidapp.feature.chat.v4.v4ChatInfoContactState
import com.redcode.im.androidapp.feature.chat.v4.v4ChatInfoDirectSubtitle
import com.redcode.im.androidapp.feature.chat.v4.v4ChatInfoSections
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconBlock
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Switch
import com.redcode.im.androidapp.ui.v4.V4Theme

/**
 * 聊天信息（v4，私聊顶栏进入；群聊顶栏已直接进群资料）：大头像 + 名称（点按进资料 / 群设置）、群公告（群聊）、
 * 免打扰 / 置顶会话、搜索聊天记录 / 聊天设置、清空聊天记录（无权限或收藏夹时不可用）。行为与 v3 相同。
 * 原型无对应设计，按 iOS `V4ChatInfoContent` 与 v4 设置子页版式绘制。
 */
@Composable
fun ChatConversationDetailScreen(
    summary: ChatSummary,
    onBack: () -> Unit,
    onOpenSearch: () -> Unit,
    onOpenChatSettings: () -> Unit,
    onClearHistory: () -> Unit,
    muted: Boolean = summary.isMuted,
    pinned: Boolean = summary.isPinned,
    onToggleMuted: (Boolean) -> Unit = {},
    onTogglePinned: (Boolean) -> Unit = {},
    contact: Contact? = null,
    onOpenContactProfile: (() -> Unit)? = null,
    onOpenGroupSettings: (() -> Unit)? = null,
    onOpenAnnouncement: (() -> Unit)? = null,
    currentUserId: String = "",
    accessToken: String? = null,
    avatarCacheRepository: AvatarCacheRepository? = null,
    groupMembers: List<RoomMember> = emptyList(),
    memberCount: Int? = null,
    canClearHistory: Boolean = false,
    contactLoading: Boolean = false,
    contactFailed: Boolean = false,
    onRetryContact: () -> Unit = {},
) {
    val colors = V4Theme.colors
    // 019 FR-020 / FR-021 / FR-030：定时静音（开启时选时长）、媒体分段、按会话翻译。
    val toast = com.redcode.im.androidapp.ui.v4.rememberV4ToastState()
    val muteController =
        com.redcode.im.androidapp.feature.roomprofile.rememberRoomMuteController(
            fallbackToggle = { chat -> onToggleMuted(!chat.isMuted) },
            onMessage = toast::show,
        )
    val translateController = com.redcode.im.androidapp.feature.roomprofile.rememberRoomTranslationController(onMessage = toast::show)
    val muteClock = com.redcode.im.androidapp.feature.roomprofile.rememberMuteClock()
    val effectiveMuted = muted && summary.isEffectivelyMuted(muteClock)
    V4ChatPageScaffold(
        title = appString(R.string.chat_information),
        onBack = onBack,
        backTag = "chat-info-back",
        modifier = Modifier.testTag("chat-conversation-detail"),
        overlay = {
            V4RoomMuteSheet(muteController)
            V4RoomTranslationSheets(translateController)
            V4ToastHost(toast)
        },
    ) {
        if (summary.roomType == ChatRoomType.Direct) {
            when (v4ChatInfoContactState(contactLoading, contactFailed)) {
                V4ChatInfoContactState.Loading ->
                    V4Loading(text = appString(R.string.loading), modifier = Modifier.testTag("chat-contact-load-state"))
                V4ChatInfoContactState.Failed ->
                    Row(
                        Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 6.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.Center,
                    ) {
                        Text(
                            appString(R.string.load_failed),
                            style = V4Theme.typography.sm,
                            color = colors.danger,
                            modifier = Modifier.testTag("chat-contact-load-state"),
                        )
                        Text(
                            appString(R.string.retry),
                            style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                            color = colors.accent,
                            modifier = Modifier
                                .padding(start = 12.dp)
                                .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onRetryContact)
                                .padding(vertical = 8.dp)
                                .testTag("chat-contact-retry"),
                        )
                    }
                V4ChatInfoContactState.Hidden -> Unit
            }
            val name = contact?.displayName ?: summary.title
            ChatInfoHero(
                title = name,
                subtitle = v4ChatInfoDirectSubtitle(contact?.accountName, contact?.signature) ?: appString(R.string.chat_user),
                testTag = "chat-detail-profile-open",
                onClick = onOpenContactProfile,
            ) {
                V4CachedAvatar(
                    kind = CachedAvatarKind.User,
                    entityId = contact?.userId ?: summary.friendUserId ?: summary.roomId,
                    objectKey = contact?.avatarObjectKey ?: summary.avatarObjectKey,
                    name = name,
                    token = accessToken.orEmpty(),
                    avatarCacheRepository = avatarCacheRepository,
                    size = 96.dp,
                )
            }
        }
        if (summary.roomType == ChatRoomType.Group) {
            ChatInfoHero(
                title = summary.title,
                subtitle = appString(R.string.chat_group_members, memberCount ?: groupMembers.size),
                testTag = "chat-detail-group-settings-open",
                onClick = onOpenGroupSettings,
            ) {
                if (groupMembers.isNotEmpty()) {
                    GroupAvatarGrid(
                        roomId = summary.roomId,
                        members = groupMembers,
                        currentUserId = currentUserId,
                        memberCount = memberCount,
                        accessToken = accessToken.orEmpty(),
                        avatarCacheRepository = avatarCacheRepository,
                        size = 96.dp,
                    )
                } else {
                    V4CachedAvatar(
                        kind = CachedAvatarKind.Room,
                        entityId = summary.roomId,
                        objectKey = summary.avatarObjectKey,
                        avatarUrl = summary.avatarUrl,
                        name = summary.title,
                        token = accessToken.orEmpty(),
                        avatarCacheRepository = avatarCacheRepository,
                        size = 96.dp,
                    )
                }
            }
        }
        Column(Modifier.fillMaxWidth().testTag("chat-info-settings-card")) {
            v4ChatInfoSections(summary.roomType).forEach { section ->
                V4Section {
                    section.forEachIndexed { index, item ->
                        val divider = index > 0
                        when (item) {
                            V4ChatInfoItem.Announcement ->
                                ChatInfoActionRow(
                                    icon = R.drawable.v4_ic_megaphone,
                                    tint = V4IconTint.Orange,
                                    label = appString(R.string.chat_group_announcement),
                                    testTag = "chat-detail-announcement-open",
                                    divider = divider,
                                    enabled = onOpenAnnouncement != null,
                                    onClick = onOpenAnnouncement ?: {},
                                )
                            V4ChatInfoItem.Muted ->
                                ChatInfoToggleRow(
                                    icon = R.drawable.v4_ic_mute,
                                    tint = V4IconTint.Red,
                                    label = appString(R.string.chat_do_not_disturb),
                                    subtitle =
                                        com.redcode.im.androidapp.feature.roomprofile.roomMutedUntilText(summary, muteClock)
                                            ?: appString(R.string.chat_do_not_disturb_description),
                                    checked = effectiveMuted,
                                    testTag = "chat-info-muted-toggle",
                                    divider = divider,
                                    onCheckedChange = { enabled -> if (enabled) muteController.openSheet(summary) else muteController.unmute(summary) },
                                )
                            V4ChatInfoItem.Pinned ->
                                ChatInfoToggleRow(
                                    icon = R.drawable.v4_ic_pin,
                                    tint = V4IconTint.Orange,
                                    label = appString(R.string.chat_pin_conversation),
                                    subtitle = appString(R.string.chat_pin_conversation_description),
                                    checked = pinned,
                                    testTag = "chat-info-pinned-toggle",
                                    divider = divider,
                                    onCheckedChange = onTogglePinned,
                                )
                            V4ChatInfoItem.Search ->
                                ChatInfoActionRow(
                                    icon = R.drawable.v4_ic_search,
                                    tint = V4IconTint.Blue,
                                    label = appString(R.string.chat_search_history),
                                    testTag = "chat-search-open",
                                    divider = divider,
                                    onClick = onOpenSearch,
                                )
                            V4ChatInfoItem.Settings ->
                                ChatInfoActionRow(
                                    icon = R.drawable.v4_ic_settings,
                                    tint = V4IconTint.Gray,
                                    label = appString(R.string.chat_settings),
                                    testTag = "chat-settings-open",
                                    divider = divider,
                                    onClick = onOpenChatSettings,
                                )
                            V4ChatInfoItem.ClearHistory -> {
                                val enabled = v4ChatInfoClearEnabled(canClearHistory, summary.roomType)
                                ChatInfoActionRow(
                                    icon = R.drawable.v4_ic_trash,
                                    tint = V4IconTint.Red,
                                    label = appString(R.string.chat_clear_history),
                                    testTag = "clear-history-action",
                                    divider = divider,
                                    danger = true,
                                    chevron = false,
                                    enabled = enabled,
                                    onClick = { if (canClearHistory) onClearHistory() },
                                )
                            }
                        }
                    }
                }
            }
        }
        if (summary.roomType != ChatRoomType.Favorite) {
            com.redcode.im.androidapp.feature.roomprofile.V4RoomTranslationSection(translateController, summary)
            com.redcode.im.androidapp.feature.roomprofile.V4RoomMediaSection(summary.roomId, onMessage = toast::show)
        }
    }
}

/** 资料头：96dp 头像 + 名称（xl 粗体）+ 副标题；可点时整块点按进入资料 / 群设置。 */
@Composable
private fun ChatInfoHero(
    title: String,
    subtitle: String,
    testTag: String,
    onClick: (() -> Unit)?,
    avatar: @Composable () -> Unit,
) {
    val colors = V4Theme.colors
    Column(
        Modifier
            .fillMaxWidth()
            .then(
                if (onClick != null) {
                    Modifier.clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick)
                } else {
                    Modifier
                },
            )
            .padding(start = 24.dp, end = 24.dp, top = 8.dp, bottom = 20.dp)
            .testTag(testTag),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        avatar()
        Text(
            title,
            style = V4Theme.typography.xl.copy(fontWeight = FontWeight.Bold),
            color = colors.text,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            textAlign = TextAlign.Center,
            modifier = Modifier.padding(top = 4.dp),
        )
        Text(
            subtitle,
            style = V4Theme.typography.sm,
            color = colors.textSecondary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            textAlign = TextAlign.Center,
        )
    }
}

@Composable
private fun ChatInfoRowFrame(
    @DrawableRes icon: Int,
    tint: V4IconTint,
    divider: Boolean,
    modifier: Modifier,
    content: @Composable androidx.compose.foundation.layout.RowScope.() -> Unit,
) {
    val colors = V4Theme.colors
    val separator = colors.separator
    Row(
        modifier
            .fillMaxWidth()
            .heightIn(min = 46.dp)
            .drawBehind {
                if (divider) drawLine(separator, Offset(56.dp.toPx(), 0f), Offset(size.width, 0f), 1.dp.toPx())
            }
            .padding(horizontal = 14.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        V4IconBlock(icon, tint)
        content()
    }
}

@Composable
private fun ChatInfoToggleRow(
    @DrawableRes icon: Int,
    tint: V4IconTint,
    label: String,
    subtitle: String,
    checked: Boolean,
    testTag: String,
    divider: Boolean,
    onCheckedChange: (Boolean) -> Unit,
) {
    val colors = V4Theme.colors
    ChatInfoRowFrame(icon, tint, divider, Modifier.testTag(testTag)) {
        Column(Modifier.weight(1f).padding(vertical = 10.dp)) {
            Text(label, style = V4Theme.typography.md, color = colors.text)
            Text(subtitle, style = V4Theme.typography.xs, color = colors.textSecondary)
        }
        V4Switch(checked = checked, onCheckedChange = onCheckedChange, modifier = Modifier.testTag("$testTag-switch"))
    }
}

@Composable
private fun ChatInfoActionRow(
    @DrawableRes icon: Int,
    tint: V4IconTint,
    label: String,
    testTag: String,
    divider: Boolean,
    onClick: () -> Unit,
    danger: Boolean = false,
    chevron: Boolean = true,
    enabled: Boolean = true,
) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    ChatInfoRowFrame(
        icon,
        tint,
        divider,
        Modifier
            .background(if (pressed) colors.bgHover else Color.Transparent)
            .clickable(interaction, indication = null, enabled = enabled, role = Role.Button, onClick = onClick)
            .alpha(if (enabled) 1f else 0.4f)
            .testTag(testTag),
    ) {
        Text(
            label,
            style = V4Theme.typography.md,
            color = if (danger) colors.danger else colors.text,
            modifier = Modifier.weight(1f).padding(vertical = 12.dp),
        )
        if (chevron) V4Icon(R.drawable.v4_ic_next, contentDescription = null, size = V4Theme.dimens.iconXs, tint = colors.textTertiary)
    }
}
