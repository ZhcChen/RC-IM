package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.ui.i18n.localizeServerError
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.FriendRemarks
import com.redcode.im.androidapp.core.model.GroupMemberProfilePrivacy
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.MessageReadList
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.core.model.friendAwareSenderName
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.feature.chat.MessageForwardViewModel
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.i18n.localizeSystemMessage
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4Check
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4ErrorState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4SearchField
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4SegmentItem
import com.redcode.im.androidapp.ui.v4.V4SegmentedControl
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import java.time.Instant
import java.time.ZoneId

// v4 聊天子页（011 T027 第二部分 2a）：转发页（原型 `forwardView`）与已读详情（`readsView`）。
// 作为聊天页上的整页浮层显示，复用 `MessageForwardViewModel` 与聊天页 ViewModel 的已读 / 成员接口。

// region 转发页

/** 转发页里一个会话行的显示名（私聊好友备注优先、收藏夹固定名）。 */
@Composable
private fun forwardChatName(chat: ChatSummary, remarks: Map<String, String>): String =
    when (chat.roomType) {
        ChatRoomType.Favorite -> appString(R.string.favorite_chat)
        ChatRoomType.Direct -> friendAwareSenderName(chat.friendUserId, chat.title, remarks)
        ChatRoomType.Group -> chat.title
    }

/**
 * 转发页（原型 `forwardView`）：顶栏“取消 · 转发给…”、搜索、“最近聊天”（头像 42、私聊在线 / 群聊最新预览 / 收藏夹“仅自己可见”、
 * 复选圈）；选中后底部已选头像条 +“n 个聊天”+ 附言胶囊（仅明文模式）+ 带数量的发送键。
 */
@Composable
fun V4ForwardPage(
    viewModel: MessageForwardViewModel,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onlineUserIds: Set<String>,
    onCancel: () -> Unit,
    onCompleted: (count: Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    val remarks by FriendRemarks.flow.collectAsState()
    BackHandler(onBack = onCancel)
    LaunchedEffect(state.completed) {
        if (state.completed) onCompleted(state.forwardedCount)
    }
    Box(modifier.fillMaxSize().background(colors.bg).testTag("v4-forward-page")) {
        Column(Modifier.fillMaxSize()) {
            V4TopBar(
                title = appString(R.string.v4_forward_title),
                navigation = { V4RoundButton(onClick = onCancel, text = appString(R.string.cancel), modifier = Modifier.testTag("v4-forward-cancel")) },
            )
            V4SearchField(
                value = state.query,
                onValueChange = viewModel::onQueryChange,
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp).testTag("forward-search"),
            )
            when {
                state.isLoading && state.chats.isEmpty() -> V4Loading()
                state.loadError != null && state.chats.isEmpty() ->
                    V4ErrorState(
                        title = appString(R.string.load_failed),
                        text = state.loadError,
                        actionLabel = appString(R.string.retry),
                        onRetry = viewModel::loadTargets,
                    )
                else ->
                    LazyColumn(Modifier.weight(1f).testTag("forward-chat-list")) {
                        item(key = "recent-title") {
                            Text(
                                appString(R.string.v4_forward_recent),
                                style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                                color = colors.textSecondary,
                                modifier = Modifier.padding(start = 16.dp, top = 8.dp, bottom = 4.dp),
                            )
                        }
                        items(state.filteredChats, key = { it.roomId }) { chat ->
                            val selected = chat.roomId in state.selectedRoomIds
                            val name = forwardChatName(chat, remarks)
                            val subtitle =
                                when (chat.roomType) {
                                    ChatRoomType.Favorite -> appString(R.string.v4_forward_saved_hint)
                                    ChatRoomType.Direct -> if (chat.friendUserId in onlineUserIds) appString(R.string.presence_online) else ""
                                    ChatRoomType.Group -> localizeSystemMessage(chat.lastMessagePreview).orEmpty()
                                }
                            Row(
                                Modifier
                                    .fillMaxWidth()
                                    .heightIn(min = 58.dp)
                                    .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Checkbox) { viewModel.toggleTarget(chat.roomId) }
                                    .padding(horizontal = 14.dp)
                                    .testTag("forward-target-${chat.roomId}"),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(12.dp),
                            ) {
                                V4CachedAvatar(
                                    kind = if (chat.roomType == ChatRoomType.Direct) CachedAvatarKind.User else CachedAvatarKind.Room,
                                    entityId = if (chat.roomType == ChatRoomType.Direct) chat.friendUserId else chat.roomId,
                                    objectKey = chat.avatarObjectKey,
                                    avatarUrl = chat.avatarUrl,
                                    name = name,
                                    token = accessToken,
                                    avatarCacheRepository = avatarCacheRepository,
                                    size = 42.dp,
                                    saved = chat.roomType == ChatRoomType.Favorite,
                                )
                                Column(Modifier.weight(1f).padding(vertical = 8.dp)) {
                                    Text(name, style = V4Theme.typography.md, color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                    if (subtitle.isNotBlank()) {
                                        Text(
                                            subtitle,
                                            style = V4Theme.typography.sm,
                                            color = if (chat.roomType == ChatRoomType.Direct) colors.accent else colors.textSecondary,
                                            maxLines = 1,
                                            overflow = TextOverflow.Ellipsis,
                                        )
                                    }
                                }
                                V4Check(selected)
                            }
                        }
                        item(key = "bottom-space") { Spacer(Modifier.height(140.dp)) }
                    }
            }
        }
        if (state.selectedRoomIds.isNotEmpty()) {
            val selectedChats = state.chats.filter { it.roomId in state.selectedRoomIds }
            Column(
                Modifier
                    .align(Alignment.BottomCenter)
                    .fillMaxWidth()
                    .background(androidx.compose.ui.graphics.Brush.verticalGradient(0f to Color.Transparent, 0.18f to colors.bg, 1f to colors.bg))
                    .navigationBarsPadding()
                    .imePadding()
                    .padding(start = 10.dp, end = 10.dp, top = 26.dp, bottom = 16.dp)
                    .testTag("forward-dock"),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                state.errorMessage?.let {
                    Text(it, style = V4Theme.typography.sm, color = colors.danger, modifier = Modifier.padding(horizontal = 4.dp).testTag("forward-error"))
                }
                Row(
                    Modifier.padding(horizontal = 4.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    selectedChats.take(8).forEach { chat ->
                        V4CachedAvatar(
                            kind = if (chat.roomType == ChatRoomType.Direct) CachedAvatarKind.User else CachedAvatarKind.Room,
                            entityId = if (chat.roomType == ChatRoomType.Direct) chat.friendUserId else chat.roomId,
                            objectKey = chat.avatarObjectKey,
                            avatarUrl = chat.avatarUrl,
                            name = forwardChatName(chat, remarks),
                            token = accessToken,
                            avatarCacheRepository = avatarCacheRepository,
                            size = 28.dp,
                            saved = chat.roomType == ChatRoomType.Favorite,
                        )
                    }
                    Text(
                        appString(R.string.v4_forward_selected_chats, state.selectedRoomIds.size),
                        style = V4Theme.typography.sm,
                        color = colors.textSecondary,
                        modifier = Modifier.padding(start = 4.dp).testTag("forward-selected-count"),
                    )
                }
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    if (viewModel.supportsNote) {
                        Box(
                            Modifier
                                .weight(1f)
                                .heightIn(min = 44.dp)
                                .v4ComposerGlass(colors, RoundedCornerShape(22.dp))
                                .padding(horizontal = 16.dp, vertical = 10.dp),
                            contentAlignment = Alignment.CenterStart,
                        ) {
                            val style = V4Theme.typography.md.copy(color = colors.text)
                            if (state.note.isEmpty()) Text(appString(R.string.v4_forward_note_placeholder), style = style, color = colors.textSecondary, maxLines = 1)
                            BasicTextField(
                                value = state.note,
                                onValueChange = viewModel::onNoteChange,
                                textStyle = style,
                                maxLines = 4,
                                cursorBrush = SolidColor(colors.accent),
                                modifier = Modifier.fillMaxWidth().testTag("forward-note"),
                            )
                        }
                    } else {
                        Spacer(Modifier.weight(1f))
                    }
                    Box(
                        Modifier
                            .size(44.dp)
                            .background(if (state.isSubmitting) colors.accent.copy(alpha = 0.6f) else colors.accent, CircleShape)
                            .clickable(remember { MutableInteractionSource() }, indication = null, enabled = !state.isSubmitting, role = Role.Button, onClick = viewModel::submit)
                            .testTag("forward-submit"),
                        contentAlignment = Alignment.Center,
                    ) {
                        V4Icon(R.drawable.v4_ic_send, contentDescription = appString(R.string.v4_forward_send), tint = colors.accentText)
                        Box(
                            Modifier
                                .align(Alignment.TopEnd)
                                .offset(x = 4.dp, y = (-4).dp)
                                .size(18.dp)
                                .background(colors.bg, CircleShape)
                                .padding(1.5.dp)
                                .background(colors.accent, CircleShape),
                            contentAlignment = Alignment.Center,
                        ) {
                            Text(state.selectedRoomIds.size.toString(), style = V4Theme.typography.badgeSmall, color = colors.accentText)
                        }
                    }
                }
            }
        }
    }
}

// endregion

// region 已读详情

private sealed interface ReadsLoad {
    data object Loading : ReadsLoad

    data class Failed(val message: String?) : ReadsLoad

    data class Loaded(val readers: List<MessageReadInfo>, val members: List<RoomMember>, val restricted: Boolean = false) : ReadsLoad
}

/**
 * 已读详情（原型 `readsView`）：分组底色、壁纸卡片里显示这条消息。
 * 群聊：“已读 n / 未读 n”分段 + 成员行（名字备注优先、有备注时灰色原名、`@账号`（资料开关下为空时显示“成员”）、已读时间，先读的在前）；
 * 私聊：对方一行，已读显示时间，否则“已送达，对方尚未查看”。
 */
@Composable
fun V4ReadsPage(
    message: ChatMessage,
    roomType: ChatRoomType,
    peerId: String?,
    peerName: String,
    loadReaders: suspend () -> MessageReadList,
    loadMembers: suspend () -> List<RoomMember>,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
    modifier: Modifier = Modifier,
    messageContent: @Composable () -> Unit,
) {
    val colors = V4Theme.colors
    BackHandler(onBack = onBack)
    var reload by remember { mutableIntStateOf(0) }
    var load by remember { mutableStateOf<ReadsLoad>(ReadsLoad.Loading) }
    val loadFailed = appString(R.string.g1_read_status_load_failed)
    LaunchedEffect(message.id, reload) {
        load = ReadsLoad.Loading
        load =
            try {
                val list = loadReaders()
                val readers = v4ReadersExcludingSender(list.readers, message.senderId)
                val unavailable = list.restricted && readers.isEmpty()
                // 名单不可查看时不拉成员：未读分段没有意义（会把全部成员显示成未读）。
                val members = if (roomType == ChatRoomType.Group && !unavailable) loadMembers() else emptyList()
                ReadsLoad.Loaded(readers, members, restricted = unavailable)
            } catch (cancelled: kotlinx.coroutines.CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                ReadsLoad.Failed(com.redcode.im.androidapp.ui.i18n.localizeServerError(error) ?: loadFailed)
            }
    }
    val remarks by FriendRemarks.flow.collectAsState()
    val adminOnly by GroupMemberProfilePrivacy.adminOnlyFlow.collectAsState()
    var tab by remember { mutableIntStateOf(0) }
    Column(modifier.fillMaxSize().background(colors.groupedBackground).testTag("message-reads-screen")) {
        V4TopBar(
            title = appString(if (roomType == ChatRoomType.Group) R.string.chat_read_details else R.string.v4_chat_read_time),
            style = V4TopBarStyle.Grouped,
            navigation = { V4BackButton(onClick = onBack, modifier = Modifier.testTag("v4-reads-back")) },
        )
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
            Box(
                Modifier
                    .padding(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 14.dp)
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(18.dp))
                    .v4ChatWallpaper(colors, com.redcode.im.androidapp.ui.v4.V4Theme.appearance.wallpaperId)
                    .padding(start = 10.dp, end = 10.dp, top = 10.dp, bottom = 12.dp)
                    .testTag("v4-reads-message"),
            ) {
                messageContent()
            }
            when (val current = load) {
                ReadsLoad.Loading -> V4Loading(text = appString(R.string.chat_loading_read_status), modifier = Modifier.padding(top = 40.dp).testTag("reads-loading"))
                is ReadsLoad.Failed ->
                    V4ErrorState(
                        title = appString(R.string.load_failed),
                        text = current.message,
                        actionLabel = appString(R.string.retry),
                        onRetry = { reload++ },
                        modifier = Modifier.testTag("reads-error"),
                    )
                is ReadsLoad.Loaded ->
                    if (roomType == ChatRoomType.Group && current.restricted) {
                        V4EmptyState(
                            title = appString(R.string.v4_reads_list_unavailable_title),
                            text = appString(R.string.v4_reads_list_unavailable_text),
                            icon = R.drawable.v4_ic_checks,
                            modifier = Modifier.testTag("reads-list-unavailable"),
                        )
                    } else if (roomType == ChatRoomType.Group) {
                        val readRows = remember(current, remarks, adminOnly) { v4ReadRows(current.readers, current.members, remarks, adminOnly) }
                        val unreadRows = remember(current, remarks, adminOnly) { v4UnreadRows(current.members, current.readers, message.senderId, remarks, adminOnly) }
                        V4SegmentedControl(
                            items =
                                listOf(
                                    V4SegmentItem(appString(R.string.v4_reads_tab_read, readRows.size)),
                                    V4SegmentItem(appString(R.string.v4_reads_tab_unread, unreadRows.size)),
                                ),
                            selectedIndex = tab,
                            onSelect = { tab = it },
                            modifier = Modifier.padding(horizontal = 16.dp).padding(bottom = 8.dp).testTag("reads-tabs"),
                        )
                        val rows = if (tab == 0) readRows else unreadRows
                        if (rows.isEmpty()) {
                            V4EmptyState(
                                title = appString(if (tab == 0) R.string.v4_reads_empty_read_title else R.string.v4_reads_empty_unread_title),
                                text = appString(if (tab == 0) R.string.v4_reads_empty_read_text else R.string.v4_reads_empty_unread_text),
                                icon = if (tab == 0) R.drawable.v4_ic_clock else R.drawable.v4_ic_checks,
                                modifier = Modifier.testTag("reads-empty"),
                            )
                        } else {
                            V4Section {
                                rows.forEachIndexed { index, row ->
                                    ReadsMemberRow(row, showTime = tab == 0, divider = index > 0, accessToken = accessToken, avatarCacheRepository = avatarCacheRepository)
                                }
                            }
                        }
                    } else {
                        val status = v4PrivateReadStatus(message, current.readers, peerId)
                        val statusText =
                            when (status) {
                                is V4PrivateReadStatus.Read ->
                                    status.at?.let { appString(R.string.v4_reads_private_read, v4ReadTimeLabel(it, Instant.now(), ZoneId.systemDefault(), appString(R.string.yesterday))) }
                                        ?: appString(R.string.v4_reads_private_read_unknown)
                                V4PrivateReadStatus.Delivered -> appString(R.string.v4_reads_private_delivered)
                                V4PrivateReadStatus.Sending -> appString(R.string.v4_reads_private_sending)
                            }
                        V4Section {
                            Row(
                                Modifier.fillMaxWidth().heightIn(min = 58.dp).padding(horizontal = 14.dp).testTag("reads-private-row"),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(12.dp),
                            ) {
                                V4CachedAvatar(
                                    kind = CachedAvatarKind.User,
                                    entityId = peerId,
                                    objectKey = null,
                                    name = peerName,
                                    token = accessToken,
                                    avatarCacheRepository = avatarCacheRepository,
                                    size = 40.dp,
                                )
                                Column(Modifier.weight(1f).padding(vertical = 8.dp)) {
                                    Text(peerName, style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                    Text(
                                        statusText,
                                        style = V4Theme.typography.sm,
                                        color = if (status is V4PrivateReadStatus.Read) colors.accent else colors.textSecondary,
                                        modifier = Modifier.testTag("reads-private-status"),
                                    )
                                }
                            }
                        }
                    }
            }
            Spacer(Modifier.height(40.dp))
        }
    }
}

@Composable
private fun ReadsMemberRow(
    row: V4ReadsRow,
    showTime: Boolean,
    divider: Boolean,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
) {
    val colors = V4Theme.colors
    val separator = colors.separator
    val yesterday = appString(R.string.yesterday)
    Row(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 56.dp)
            .then(
                if (divider) {
                    Modifier.drawBehindSeparator(separator)
                } else {
                    Modifier
                },
            )
            .padding(horizontal = 14.dp)
            .testTag(if (showTime) "reads-member-${row.userId}" else "reads-unread-${row.userId}"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        V4CachedAvatar(
            kind = CachedAvatarKind.User,
            entityId = row.userId,
            objectKey = row.avatarObjectKey,
            name = row.name,
            token = accessToken,
            avatarCacheRepository = avatarCacheRepository,
            size = 40.dp,
        )
        Column(Modifier.weight(1f).padding(vertical = 8.dp)) {
            Row(verticalAlignment = Alignment.Bottom, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(
                    row.name,
                    style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                    color = colors.text,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f, fill = false),
                )
                row.originalName?.let { Text(it, style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1) }
            }
            Text(row.account ?: appString(R.string.v4_reads_member), style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1)
        }
        if (showTime && row.readAt != null) {
            Text(
                v4ReadTimeLabel(row.readAt, Instant.now(), ZoneId.systemDefault(), yesterday),
                style = V4Theme.typography.sm,
                color = colors.textSecondary,
            )
        }
    }
}

private fun Modifier.drawBehindSeparator(color: Color): Modifier =
    this.then(
        Modifier.drawBehind {
            val x = 66.dp.toPx()
            drawLine(color, androidx.compose.ui.geometry.Offset(x, 0f), androidx.compose.ui.geometry.Offset(size.width, 0f), 1.dp.toPx())
        },
    )

// endregion
